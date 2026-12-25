// The pure part of "ring = XR swapchain".
// The presenter writes the guest frame straight into an OpenXR swapchain image that the XR thread acquired and
// waited ("armed target"); the XR thread releases it once the write's timeline value was reached. Everything here
// is std-only and host-tested (quest/xr/tests/xr_g3_tests.cpp, run_xr_g3_tests.sh); the Vulkan / OpenXR glue is
// quest/xr/xr_g3.inc + quest_xr.cpp.
//  * the target state machine (4.1): XrG3Target, XrG3TryClaim (presenter CAS), XrG3Decide (XR frame, 4.2 step 3),
//    XrG3ArmedState (kHeld rule), XrG3RetirePass (teardown 4.5), AtomicMaxU64 (4.3 step 5);
//  * the claim gates and miss reasons (4.3 step 1), the arm timeout (4.2 step 5), the stuck-signal fallback (12);
//  * the calibration of FP16 -> UNORM8 against the XR-1 blit on all 65 536 half patterns (5.3, 10.4);
//  * the oracle compare / verdicts and the negative-control validity (10.1, 10.2), serial order (10.3);
//  * the "g3 ..." tail of the 5 s "XR present" line.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

// ---------------------------------------------------------------------------------------------- targets ----
enum XrG3TargetState : uint32_t {
  kXrG3None = 0,  // XR thread: nothing acquired
  kXrG3Acquired,  // XR thread: acquired, xrWaitSwapchainImage timed out; retried next XR frame
  kXrG3Held,      // XR thread: waited, but the last XR-2 copy into this index is still on the XR queue
  kXrG3Armed,     // shared (CAS): waited, index known, contents undefined, no foreign-queue write pending
  kXrG3Claimed,   // presenter: recording / submitting the G3 write
  kXrG3Written,   // XR thread: submitted (g3_value, serial, pose, guest_key valid)
  kXrG3Retired,   // XR thread: teardown, no new claims
  kXrG3StateCount
};

inline const char* XrG3StateName(uint32_t state) {
  static const char* const kNames[kXrG3StateCount] = {"none",    "acquired", "held",   "armed",
                                                      "claimed", "written",  "retired"};
  return state < kXrG3StateCount ? kNames[state] : "?";
}

constexpr int kXrG3MaxTargets = 2;  // B1 = 1, B2 = 2 (one per swapchain, 3.B)
// S0 (3.B) has not chosen yet: B2 is the expected variant (qx:122-125, a copy finishes ~1 frame late).
// debug.gta4.xr_g3_targets 1 / 2 overrides at launch.
constexpr int kXrG3DefaultTargets = 2;

// One per swapchain. `state` is the only shared word; every other field is written by the owner of the state
// (XR thread: index / arm_seq before the release-store of kArmed; presenter: serial .. written_ns before the
// release-store of kWritten) and read by the other side only after an acquire of that state.
struct XrG3Target {
  std::atomic<uint32_t> state{kXrG3None};
  std::atomic<uint64_t> arm_seq{0};  // order of arming (the presenter tries the lowest first); relaxed
  uint32_t index = 0;                // swapchain image index from xrAcquireSwapchainImage
  // presenter -> XR thread (valid in kWritten)
  uint64_t serial = 0;      // ring serial space (State::next_serial); 0 = discard (neg 6 victim): never released
  uint64_t g3_value = 0;    // timeline value the write signals
  uint64_t guest_key = 0;   // VkImage of the guest output (pose oracle 10.3)
  uint64_t ticket = 0;      // copy ticket (GuestCopyDoneTicket)
  uint64_t written_ns = 0;  // steady clock of the submit (stuck detection, 12)
  bool has_pose = false;
  uint32_t oracle = 0;      // 0 none; else the oracle sample number taken with this write
  uint32_t neg = 0;         // the negative control applied to this write (10.2)
};

// atomic max (4.3 step 5): a load + store raise from two writers could lower the value.
inline void AtomicMaxU64(std::atomic<uint64_t>& target, uint64_t value) {
  uint64_t seen = target.load(std::memory_order_relaxed);
  while (seen < value &&
         !target.compare_exchange_weak(seen, value, std::memory_order_release, std::memory_order_relaxed)) {
  }
}

// Presenter: CAS kArmed -> kClaimed on the armed target with the lowest arm_seq first. Returns the target or -1.
inline int XrG3TryClaim(XrG3Target* targets, int count) {
  int order[kXrG3MaxTargets] = {-1, -1};
  uint64_t seqs[kXrG3MaxTargets] = {0, 0};
  int n = 0;
  for (int i = 0; i < count && i < kXrG3MaxTargets; ++i) {
    if (targets[i].state.load(std::memory_order_acquire) != kXrG3Armed) continue;
    const uint64_t seq = targets[i].arm_seq.load(std::memory_order_relaxed);
    int at = n++;
    while (at > 0 && seqs[at - 1] > seq) {
      seqs[at] = seqs[at - 1];
      order[at] = order[at - 1];
      --at;
    }
    seqs[at] = seq;
    order[at] = i;
  }
  for (int k = 0; k < n; ++k) {
    uint32_t expected = kXrG3Armed;
    if (targets[order[k]].state.compare_exchange_strong(expected, kXrG3Claimed, std::memory_order_acq_rel,
                                                        std::memory_order_acquire)) {
      return order[k];
    }
  }
  return -1;
}

// After a successful xrWaitSwapchainImage of `index` on swapchain `sc` (4.1): kHeld when the last XR-2 copy
// (xr_queue, fence_ still pending) wrote that very image, else kArmed.
inline uint32_t XrG3ArmedState(bool copy_pending, int last_copy_sc, int64_t last_copy_index, int sc,
                               uint32_t index) {
  return (copy_pending && last_copy_sc == sc && last_copy_index == int64_t(index)) ? kXrG3Held : kXrG3Armed;
}

// The oracle readback that timed out (G3Oracle state 3, its fence not signalled yet) still reads image (readback_sc,
// readback_index) on xr_queue: that image is held as well until the readback finished.
inline bool XrG3ReadbackHolds(bool readback_pending, int readback_sc, int64_t readback_index, int sc,
                              uint32_t index) {
  return readback_pending && readback_sc == sc && readback_index == int64_t(index);
}
inline uint32_t XrG3ArmedState(bool copy_pending, int last_copy_sc, int64_t last_copy_index, bool readback_pending,
                               int readback_sc, int64_t readback_index, int sc, uint32_t index) {
  if (XrG3ReadbackHolds(readback_pending, readback_sc, readback_index, sc, index)) return kXrG3Held;
  return XrG3ArmedState(copy_pending, last_copy_sc, last_copy_index, sc, index);
}
// kHeld becomes free (kXrG3HeldToArmed) when no XR-2 copy is in flight (as before) and no timed-out readback reads it.
inline bool XrG3HeldFree(bool copy_pending, bool readback_pending, int readback_sc, int64_t readback_index, int sc,
                         uint32_t index) {
  return !copy_pending && !XrG3ReadbackHolds(readback_pending, readback_sc, readback_index, sc, index);
}

// xrWaitSwapchainImage timeout after xrEndFrame (4.2 step 5): clamp(period - 4 ms - spent, 1 ms, 8 ms).
inline int64_t XrG3ArmTimeoutNs(int64_t period_ns, int64_t spent_ns) {
  const int64_t t = period_ns - 4000000 - spent_ns;
  return std::clamp<int64_t>(t, 1000000, 8000000);
}

// ---- XR frame decision (4.2 step 3) ---------------------------------------------------------------------------
struct XrG3View {  // the XR thread's snapshot of one target this frame
  uint32_t state = kXrG3None;
  bool signaled = false;   // kWritten: timeline >= g3_value
  uint64_t serial = 0;     // kWritten
  bool held_free = false;  // kHeld: fence_ of the last XR-2 copy into this index signalled
  uint64_t arm_seq = 0;    // kArmed
};

enum XrG3Action : uint32_t {
  kXrG3ActNone = 0,
  kXrG3ActRelease,   // kWritten, signalled, newest: release as written (g3_released)
  kXrG3ActOvertake,  // kWritten, signalled, a ring slot newer than its serial: XR-2 copy of it into the image
  kXrG3ActCopy,      // kArmed / kHeld(free) / stale: XR-2 copy of the newest ring slot, release (g3_copy)
};

enum XrG3SideMove : uint8_t {
  kXrG3KeepState = 0,
  kXrG3HeldToArmed,     // kHeld whose copy finished
  kXrG3WrittenToArmed,  // kWritten, signalled, serial <= shown (stale, B2) or 0 (discard): no release
};

struct XrG3Plan {
  int target = -1;
  XrG3Action action = kXrG3ActNone;
  uint64_t ring_min_serial = 0;  // the ring slot copied must be newer than this
  uint8_t side[kXrG3MaxTargets] = {kXrG3KeepState, kXrG3KeepState};
  uint32_t stale = 0, late = 0, defer = 0, wait_arm = 0, held_ready = 0;
};

// `ring_newest`: serial of the newest kReady ring slot (0 none). `copy_busy`: an XR-2 copy is still in flight
// (one copy at a time): no copy action this frame. At most one release per XR frame; written targets are taken
// in serial order (the newest ring slot is compared with target.serial).
inline XrG3Plan XrG3Decide(const XrG3View* v, int n, uint64_t shown_serial, uint64_t ring_newest, bool copy_busy) {
  XrG3Plan plan;
  n = std::min(n, kXrG3MaxTargets);
  bool xr_owned_free[kXrG3MaxTargets] = {};  // stale / held_free: the XR thread may copy into it this frame
  int release = -1;
  uint64_t max_written = 0;
  for (int i = 0; i < n; ++i) {
    switch (v[i].state) {
      case kXrG3Held:
        if (v[i].held_free) {
          plan.side[i] = kXrG3HeldToArmed;
          xr_owned_free[i] = true;
          ++plan.held_ready;
        }
        break;
      case kXrG3Written:
        if (!v[i].signaled) {
          ++plan.late;
          max_written = std::max(max_written, v[i].serial);
        } else if (v[i].serial == 0 || v[i].serial <= shown_serial) {
          plan.side[i] = kXrG3WrittenToArmed;
          xr_owned_free[i] = true;
          ++plan.stale;
        } else {
          max_written = std::max(max_written, v[i].serial);
          if (release < 0 || v[i].serial < v[release].serial) release = i;
        }
        break;
      case kXrG3Claimed:
        ++plan.defer;
        break;
      default:
        break;
    }
  }
  if (release >= 0) {
    plan.target = release;
    if (ring_newest > v[release].serial && !copy_busy) {
      plan.action = kXrG3ActOvertake;
      plan.ring_min_serial = v[release].serial;
    } else {
      plan.action = kXrG3ActRelease;
    }
    return plan;
  }
  const uint64_t threshold = std::max(shown_serial, max_written);
  if (ring_newest <= threshold || copy_busy) return plan;
  // XR-owned images first (no CAS), else the armed target with the highest arm_seq (the presenter takes the lowest).
  int pick = -1;
  for (int i = 0; i < n; ++i) {
    if (xr_owned_free[i]) {
      pick = i;
      break;
    }
  }
  if (pick < 0) {
    for (int i = 0; i < n; ++i) {
      if (v[i].state == kXrG3Armed && (pick < 0 || v[i].arm_seq > v[pick].arm_seq)) pick = i;
    }
  }
  if (pick < 0) {
    for (int i = 0; i < n; ++i) {
      if (v[i].state == kXrG3None || v[i].state == kXrG3Acquired) {
        ++plan.wait_arm;
        break;
      }
    }
    return plan;
  }
  plan.target = pick;
  plan.action = kXrG3ActCopy;
  plan.ring_min_serial = threshold;
  return plan;
}

// ---- teardown (4.5) -------------------------------------------------------------------------------------------
// XR thread, one pass after g3_retire was set: kArmed -> kRetired by CAS (it may have just become kClaimed), XR-owned
// states directly. True when every target is kRetired (the caller then waits the timeline for the last value).
inline bool XrG3RetirePass(XrG3Target* targets, int count) {
  bool all = true;
  for (int i = 0; i < count; ++i) {
    XrG3Target& t = targets[i];
    uint32_t s = t.state.load(std::memory_order_acquire);
    switch (s) {
      case kXrG3Retired:
        break;
      case kXrG3Armed:
        if (!t.state.compare_exchange_strong(s, kXrG3Retired, std::memory_order_acq_rel,
                                             std::memory_order_acquire)) {
          all = false;  // the presenter claimed it first: wait for kWritten / kArmed
        }
        break;
      case kXrG3Claimed:
        all = false;
        break;
      default:  // none / acquired / held / written: owned by the XR thread
        t.state.store(kXrG3Retired, std::memory_order_release);
        break;
    }
  }
  return all;
}

// ---- claim gates (4.3 step 1) ---------------------------------------------------------------------------------
enum XrG3Miss : uint32_t {
  kXrG3Hit = 0,
  kXrG3MissOff,      // gta4_quest_xr_g3 0 (the live copy path)
  kXrG3MissFailed,   // g3_failed for the session (calibration, pipeline, records, stuck > 2 s)
  kXrG3MissNoSwap,   // swapchain / G3 objects not ready yet
  kXrG3MissCalib,    // calibration pending
  kXrG3MissRetired,  // teardown
  kXrG3MissExtent,   // guest extent != swapchain extent (XR-1 would blit LINEAR)
  kXrG3MissShape,    // stereo without a right eye
  kXrG3MissHold,     // capture / check / R10-post oracle / guest_check / xr2_skip
  kXrG3MissSuspend,  // stuck signal: claims suspended (12)
  kXrG3MissEpoch,    // a watched guest image was destroyed and the cache is still in use
  kXrG3MissBusy,     // no armed target (CAS failed on every one)
  kXrG3MissCount
};

inline const char* XrG3MissName(uint32_t miss) {
  static const char* const kNames[kXrG3MissCount] = {"hit",   "off",   "failed", "noswap",  "calib", "retired",
                                                     "extent", "shape", "hold",   "suspend", "epoch", "busy"};
  return miss < kXrG3MissCount ? kNames[miss] : "?";
}

struct XrG3Gate {
  bool cvar_on = false, failed = false, ready = false, calibrated = false, retired = false;
  bool extent_ok = false, shape_ok = false, hold = false, suspended = false;
};

// The first failing gate (kXrG3Hit = all pass; the epoch and CAS come after).
inline XrG3Miss XrG3GateMiss(const XrG3Gate& g) {
  if (!g.cvar_on) return kXrG3MissOff;
  if (g.failed) return kXrG3MissFailed;
  if (g.retired) return kXrG3MissRetired;
  if (!g.ready) return kXrG3MissNoSwap;
  if (!g.calibrated) return kXrG3MissCalib;
  if (!g.extent_ok) return kXrG3MissExtent;
  if (!g.shape_ok) return kXrG3MissShape;
  if (g.hold) return kXrG3MissHold;
  if (g.suspended) return kXrG3MissSuspend;
  return kXrG3Hit;
}

// ---- stuck signal (12) ----------------------------------------------------------------------------------------
// XR thread, once per frame: `oldest_unsignaled_ns` = submit time of the oldest written target whose value was not
// reached (0 = none). > 250 ms: claims suspended until the signal and 1 s after it (one episode = one g3_stuck);
// g3_failed for the session when an age passes 2 s or 3 episodes fall in one 5 s window.
struct XrG3Stuck {
  static constexpr uint64_t kStuckNs = 250000000ull, kFailNs = 2000000000ull, kAfterNs = 1000000000ull,
                            kWindowNs = 5000000000ull;
  bool in_episode = false, failed = false;
  uint64_t suspend_until_ns = 0, window_start_ns = 0;
  uint32_t window_episodes = 0, total = 0;
  struct Event {
    bool new_stuck = false, failed_now = false;
    uint64_t age_ns = 0;
  };
  Event Observe(uint64_t now_ns, uint64_t oldest_unsignaled_ns) {
    Event e;
    if (window_start_ns == 0 || now_ns - window_start_ns >= kWindowNs) {
      window_start_ns = now_ns;
      window_episodes = 0;
    }
    const uint64_t age = (oldest_unsignaled_ns && now_ns > oldest_unsignaled_ns) ? now_ns - oldest_unsignaled_ns : 0;
    e.age_ns = age;
    if (oldest_unsignaled_ns && age >= kStuckNs) {
      if (!in_episode) {
        in_episode = true;
        ++total;
        ++window_episodes;
        e.new_stuck = true;
      }
      if (!failed && (age >= kFailNs || window_episodes >= 3)) {
        failed = true;
        e.failed_now = true;
      }
    } else if (in_episode) {
      in_episode = false;
      suspend_until_ns = now_ns + kAfterNs;
    }
    return e;
  }
  bool Suspended(uint64_t now_ns) const { return in_episode || now_ns < suspend_until_ns; }
};

// ---- calibration (5.3, 10.4) ----------------------------------------------------------------------------------
constexpr uint32_t kXrG3HalfCount = 65536;

// Texel (x, y) of layer `layer`, channel c of the RGBA16F calibration source: every bit pattern (NaN, Inf,
// denormals, negatives) at many positions in both layers, the channels shifted against each other.
inline uint16_t XrG3CalibPattern(uint32_t x, uint32_t y, uint32_t layer, uint32_t c, uint32_t w) {
  return uint16_t((uint64_t(y) * w + x + uint64_t(layer) * 7919u + uint64_t(c) * 257u) & 0xFFFFu);
}

inline bool XrG3HalfIsNan(uint16_t h) { return (h & 0x7C00u) == 0x7C00u && (h & 0x03FFu) != 0; }

inline float XrG3HalfToFloat(uint16_t h) {
  const uint32_t sign = (h >> 15) & 1u, exp = (h >> 10) & 0x1Fu, mant = h & 0x3FFu;
  float v;
  if (exp == 0) {
    v = std::ldexp(float(mant), -24);
  } else if (exp == 31) {
    v = mant ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
  } else {
    v = std::ldexp(float(mant | 0x400u), int(exp) - 25);
  }
  return sign ? -v : v;
}

// Host model of a round-to-nearest-even UNORM8 conversion (tests only; the device decides, the calibration measures).
inline uint8_t XrG3FloatToUnorm8Rne(float v) {
  if (!(v == v)) return 0;
  v = std::clamp(v, 0.0f, 1.0f);
  return uint8_t(std::nearbyint(double(v) * 255.0));
}

// LUT mode output (5.4): byte -> the float the FS writes; any sane rounding of it * 255 gives `byte` back.
inline float XrG3LutValue(uint8_t byte) { return (float(byte) + 0.25f) / 255.0f; }

struct XrG3Calib {
  uint8_t lut[4][kXrG3HalfCount];   // blit byte per channel and half pattern
  uint8_t seen[4][kXrG3HalfCount];  // occurrences (saturating)
  uint8_t bad[4][kXrG3HalfCount];   // compare scratch: pattern mismatched somewhere
  uint32_t conflicts[4];            // build: (pattern, position) whose blit byte differs from the first one
  uint32_t first_conflict[8];       // build: first conflicting patterns | channel << 16
  uint32_t first_conflict_count;
  uint32_t min_seen;                // build: fewest occurrences of a pattern over the 4 channels
};

// `layers[l]` = the blit result of layer l (RGBA8, tightly packed w x h). Fills lut / seen / conflicts.
inline void XrG3CalibBuild(const uint8_t* const layers[2], uint32_t w, uint32_t h, XrG3Calib* c) {
  std::memset(c->seen, 0, sizeof(c->seen));
  std::memset(c->lut, 0, sizeof(c->lut));
  std::memset(c->conflicts, 0, sizeof(c->conflicts));
  c->first_conflict_count = 0;
  for (uint32_t l = 0; l < 2; ++l) {
    const uint8_t* p = layers[l];
    for (uint32_t y = 0; y < h; ++y) {
      for (uint32_t x = 0; x < w; ++x, p += 4) {
        for (uint32_t ch = 0; ch < 4; ++ch) {
          const uint16_t half = XrG3CalibPattern(x, y, l, ch, w);
          uint8_t& seen = c->seen[ch][half];
          if (seen == 0) {
            c->lut[ch][half] = p[ch];
          } else if (c->lut[ch][half] != p[ch]) {
            ++c->conflicts[ch];
            if (c->first_conflict_count < 8) c->first_conflict[c->first_conflict_count++] = half | (ch << 16);
          }
          if (seen < 255) ++seen;
        }
      }
    }
  }
  uint32_t min_seen = 255;
  for (uint32_t ch = 0; ch < 4; ++ch) {
    for (uint32_t half = 0; half < kXrG3HalfCount; ++half) min_seen = std::min<uint32_t>(min_seen, c->seen[ch][half]);
  }
  c->min_seen = min_seen;
}

inline bool XrG3CalibPositionIndependent(const XrG3Calib& c) {
  return c.conflicts[0] == 0 && c.conflicts[1] == 0 && c.conflicts[2] == 0 && c.conflicts[3] == 0;
}

inline bool XrG3CalibChannelsEqual(const XrG3Calib& c) {
  return std::memcmp(c.lut[0], c.lut[1], kXrG3HalfCount) == 0 &&
         std::memcmp(c.lut[0], c.lut[2], kXrG3HalfCount) == 0 &&
         std::memcmp(c.lut[0], c.lut[3], kXrG3HalfCount) == 0;
}

struct XrG3CalibMatch {
  uint32_t matched[4] = {};    // patterns equal to the blit at every position
  uint32_t nan_only[4] = {};   // mismatching patterns that are all NaN (logged apart, 5.4)
  uint32_t first[8] = {};      // first mismatching patterns | channel << 16
  uint32_t first_x[8] = {}, first_y[8] = {}, first_layer[8] = {};
  uint32_t first_count = 0;
  bool all() const {
    return matched[0] == kXrG3HalfCount && matched[1] == kXrG3HalfCount && matched[2] == kXrG3HalfCount &&
           matched[3] == kXrG3HalfCount;
  }
  bool all_but_nan() const {
    for (int ch = 0; ch < 4; ++ch) {
      if (matched[ch] + nan_only[ch] != kXrG3HalfCount) return false;
    }
    return true;
  }
};

// `layers[l]` = the G3 pass result of layer l through the UNORM view; compared with the blit LUT per position.
inline XrG3CalibMatch XrG3CalibCompare(const uint8_t* const layers[2], uint32_t w, uint32_t h, XrG3Calib* c) {
  XrG3CalibMatch m;
  std::memset(c->bad, 0, sizeof(c->bad));
  for (uint32_t l = 0; l < 2; ++l) {
    const uint8_t* p = layers[l];
    for (uint32_t y = 0; y < h; ++y) {
      for (uint32_t x = 0; x < w; ++x, p += 4) {
        for (uint32_t ch = 0; ch < 4; ++ch) {
          const uint16_t half = XrG3CalibPattern(x, y, l, ch, w);
          if (p[ch] != c->lut[ch][half]) {
            if (!c->bad[ch][half] && m.first_count < 8) {
              m.first[m.first_count] = half | (ch << 16);
              m.first_x[m.first_count] = x;
              m.first_y[m.first_count] = y;
              m.first_layer[m.first_count] = l;
              ++m.first_count;
            }
            c->bad[ch][half] = 1;
          }
        }
      }
    }
  }
  for (uint32_t ch = 0; ch < 4; ++ch) {
    for (uint32_t half = 0; half < kXrG3HalfCount; ++half) {
      if (!c->seen[ch][half]) continue;  // (never: the pattern covers every half)
      if (!c->bad[ch][half]) {
        ++m.matched[ch];
      } else if (XrG3HalfIsNan(uint16_t(half))) {
        ++m.nan_only[ch];
      }
    }
  }
  return m;
}

// gta4_quest_xr_g3_conv: 0 auto (hw when it matched, else lut when it matched), 1 hw, 2 lut. A manual mode that did
// not pass the calibration is ignored (auto), `ignored` set. conv 0 = none: G3 off (g3_failed calib).
enum XrG3Conv : uint32_t { kXrG3ConvNone = 0, kXrG3ConvHw = 1, kXrG3ConvLut = 2 };
struct XrG3ConvChoice {
  uint32_t conv = kXrG3ConvNone;
  bool ignored = false;
};
inline XrG3ConvChoice XrG3ChooseConv(uint32_t requested, bool hw_ok, bool lut_ok) {
  XrG3ConvChoice r;
  if (requested == kXrG3ConvHw && hw_ok) {
    r.conv = kXrG3ConvHw;
    return r;
  }
  if (requested == kXrG3ConvLut && lut_ok) {
    r.conv = kXrG3ConvLut;
    return r;
  }
  r.ignored = requested == kXrG3ConvHw || requested == kXrG3ConvLut;
  r.conv = hw_ok ? kXrG3ConvHw : (lut_ok ? kXrG3ConvLut : kXrG3ConvNone);
  return r;
}
inline const char* XrG3ConvName(uint32_t conv) {
  return conv == kXrG3ConvHw ? "hw" : (conv == kXrG3ConvLut ? "lut" : "none");
}

// ---- mode 3 "srgb" ----------------------------------------------------------------
// debug.gta4.xr_g3: 0 today, 1 mutable swapchain only, 2 G3 through a UNORM view of a MUTABLE swapchain (needs
// XR_KHR_vulkan_swapchain_format_list), 3 G3 through an SRGB view of today's swapchain (no MUTABLE, no list): the
// write pass outputs f = T[c][b] so that the attachment's sRGB encode stores exactly the byte b the XR-1 blit gives.
constexpr int kXrG3ModeSrgb = 3;
inline int XrG3ParseMode(long value) { return (value >= 1 && value <= 3) ? int(value) : 0; }
inline bool XrG3Writes(int mode) { return mode == 2 || mode == kXrG3ModeSrgb; }  // the presenter writes targets
inline bool XrG3Mutable(int mode) { return mode == 1 || mode == 2; }            // MUTABLE + format list

// The sRGB transfer functions (IEC 61966-2-1, as the Vulkan spec states them), double precision.
inline double XrG3SrgbDecode(double u) { return u <= 0.04045 ? u / 12.92 : std::pow((u + 0.055) / 1.055, 2.4); }
inline double XrG3SrgbOetf(double l) {
  return l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1.0 / 2.4) - 0.055;
}
// 255 * OETF(clamp(f)) (the exact code position; NaN -> 0) and its exact rounding (the host model of the encode).
inline double XrG3SrgbCode(float f) {
  if (!(f == f)) return 0.0;
  return 255.0 * XrG3SrgbOetf(std::clamp(double(f), 0.0, 1.0));
}
inline uint8_t XrG3SrgbEncodeExact(float f) { return uint8_t(std::floor(XrG3SrgbCode(f) + 0.5)); }
// Alpha is linear in an SRGB format (UNORM rounding, RNE in the host model).
inline uint8_t XrG3SrgbEncodeExactChannel(float f, uint32_t c) {
  return c < 3 ? XrG3SrgbEncodeExact(f) : XrG3FloatToUnorm8Rne(f);
}

// The value the write pass outputs for byte b before any fix: decode(b / 255) (c < 3), (b + 0.25) / 255 for alpha
// (stored linearly: 0.25 code of margin under RNE / half-up / RTZ, as the mode-2 lut).
inline float XrG3SrgbF0(uint32_t c, uint32_t b) {
  return c < 3 ? float(XrG3SrgbDecode(double(b) / 255.0)) : XrG3LutValue(uint8_t(b));
}

// Probe candidates per (channel, byte): k 0 = f0; k 1..8 = f0 +1, -1, +2, -2, .. +4, -4 ULP; k 9..32 = the value of
// the code position b + j / 32 (alpha: b + 0.25 + j / 32) for j = +1, -1, .. +12, -12.
constexpr uint32_t kXrG3SrgbCand = 33;
constexpr uint32_t kXrG3SrgbProbeTexels = 256 * kXrG3SrgbCand;  // 8448: the probe table is RGBA32F 256 x 33
constexpr uint32_t kXrG3SrgbTableRows = 257;  // the table image: rows 0..255 composite (half pattern), 256 byte -> T
inline int XrG3SrgbCandStep(uint32_t k) {
  if (k == 0) return 0;
  const uint32_t i = k <= 8 ? k - 1 : k - 9;
  const int mag = int(i / 2) + 1;
  return (i & 1u) ? -mag : mag;
}
inline bool XrG3SrgbCandIsUlp(uint32_t k) { return k >= 1 && k <= 8; }
inline float XrG3SrgbCandidate(uint32_t c, uint32_t b, uint32_t k) {
  const float f0 = XrG3SrgbF0(c, b);
  if (k == 0) return f0;
  const int step = XrG3SrgbCandStep(k);
  if (XrG3SrgbCandIsUlp(k)) {
    float f = f0;
    for (int i = 0; i < std::abs(step); ++i) f = std::nextafter(f, step > 0 ? 2.0f : -2.0f);
    return f;
  }
  const double code = double(b) + (c < 3 ? 0.0 : 0.25) + double(step) / 32.0;
  return c < 3 ? float(XrG3SrgbDecode(code / 255.0)) : float(code / 255.0);
}
// The exact (host-model) code offset of a candidate from b: where inside the byte's bucket it sits.
inline double XrG3SrgbCandOffset(uint32_t c, uint32_t b, float f) {
  return (c < 3 ? XrG3SrgbCode(f) : double(f) * 255.0) - double(b);
}

// Probe texel index of (x, y, layer, channel) at width w (xr_g3_srgb_probe.frag computes the same in uint32):
// b = index & 255, k = index >> 8. The probe table texel (b, k) holds candidate k of byte b in component c.
inline uint32_t XrG3SrgbProbeIndex(uint32_t x, uint32_t y, uint32_t layer, uint32_t c, uint32_t w) {
  return uint32_t((uint64_t(y) * w + x + uint64_t(layer) * 7919u + uint64_t(c) * 257u) % kXrG3SrgbProbeTexels);
}
// The probe table upload: RGBA32F, texel (b, k) at (k * 256 + b) * 4.
inline void XrG3SrgbProbeTable(float* out) {
  for (uint32_t k = 0; k < kXrG3SrgbCand; ++k)
    for (uint32_t b = 0; b < 256; ++b)
      for (uint32_t c = 0; c < 4; ++c) out[(size_t(k) * 256 + b) * 4 + c] = XrG3SrgbCandidate(c, b, k);
}

struct XrG3SrgbNote {  // a fixed or unreachable byte (log lines)
  uint8_t c = 0, b = 0, k = 0, hw = 0;  // hw: the byte f0 gave
  bool unreachable = false;
  float f = 0.0f, f0 = 0.0f;
};

struct XrG3SrgbProbe {
  float cand[4][256][kXrG3SrgbCand];
  uint8_t obs[4][256][kXrG3SrgbCand];    // the byte the hardware stored (first occurrence)
  uint16_t seen[4][256][kXrG3SrgbCand];  // occurrences (saturating)
  uint8_t bad[4][256][kXrG3SrgbCand];    // another position stored a different byte (position-dependent encode)
  float table[4][256];                   // the result: T[c][b]
  uint8_t pick[4][256];                  // the candidate taken (0 = f0)
  uint32_t fixes[4] = {}, unreachable = 0, conflicts = 0, tight = 0, min_seen = 0;
  int run_lo = -12, run_hi = 12;         // worst lower / upper end of the matching 1/32-code run over all bytes
  bool monotone = true;
  XrG3SrgbNote notes[8];
  uint32_t note_count = 0;
  uint32_t total_fixes() const { return fixes[0] + fixes[1] + fixes[2] + fixes[3]; }
  bool ok() const { return unreachable == 0 && conflicts == 0 && min_seen > 0 && monotone; }
};

// Every channel of the table strictly increasing in b (the lut converter's neg-2 byte search needs it). Belt and
// braces: the candidates of b lie strictly inside (b - 0.375, b + 0.625) code positions, so a table built only from
// matching candidates of a monotone encoder is always increasing; the gate catches a non-monotone encoder / a bug.
inline bool XrG3SrgbTableIncreasing(const float table[4][256]) {
  for (uint32_t c = 0; c < 4; ++c)
    for (uint32_t b = 1; b < 256; ++b)
      if (!(table[c][b] > table[c][b - 1])) return false;
  return true;
}

// The table from the probe pass readback (`layers[l]` = RGBA8 w x h of layer l, the bytes the SRGB attachment
// stored). Per (c, b): f0 when it gave b everywhere; else the candidate that gave b everywhere whose exact code
// offset lies nearest the middle of the matching ones (a fix); none = unreachable (mode 3 not chosen). A candidate
// stored differently at two positions is a conflict (mode 3 not chosen).
inline void XrG3SrgbProbeBuild(const uint8_t* const layers[2], uint32_t w, uint32_t h, XrG3SrgbProbe* p) {
  std::memset(p->obs, 0, sizeof(p->obs));
  std::memset(p->seen, 0, sizeof(p->seen));
  std::memset(p->bad, 0, sizeof(p->bad));
  std::memset(p->pick, 0, sizeof(p->pick));
  std::memset(p->fixes, 0, sizeof(p->fixes));
  p->unreachable = p->conflicts = p->tight = 0;
  p->run_lo = -12;
  p->run_hi = 12;
  p->monotone = true;
  p->note_count = 0;
  for (uint32_t c = 0; c < 4; ++c)
    for (uint32_t b = 0; b < 256; ++b)
      for (uint32_t k = 0; k < kXrG3SrgbCand; ++k) p->cand[c][b][k] = XrG3SrgbCandidate(c, b, k);
  for (uint32_t l = 0; l < 2; ++l) {
    const uint8_t* px = layers[l];
    for (uint32_t y = 0; y < h; ++y) {
      for (uint32_t x = 0; x < w; ++x, px += 4) {
        for (uint32_t c = 0; c < 4; ++c) {
          const uint32_t idx = XrG3SrgbProbeIndex(x, y, l, c, w);
          const uint32_t b = idx & 255u, k = idx >> 8;
          uint16_t& seen = p->seen[c][b][k];
          if (seen == 0) {
            p->obs[c][b][k] = px[c];
          } else if (p->obs[c][b][k] != px[c] && !p->bad[c][b][k]) {
            p->bad[c][b][k] = 1;
            ++p->conflicts;
          }
          if (seen < 0xFFFFu) ++seen;
        }
      }
    }
  }
  uint32_t min_seen = 0xFFFFu;
  for (uint32_t c = 0; c < 4; ++c)
    for (uint32_t b = 0; b < 256; ++b)
      for (uint32_t k = 0; k < kXrG3SrgbCand; ++k) min_seen = std::min<uint32_t>(min_seen, p->seen[c][b][k]);
  p->min_seen = min_seen;
  for (uint32_t c = 0; c < 4; ++c) {
    for (uint32_t b = 0; b < 256; ++b) {
      const auto match = [&](uint32_t k) { return p->seen[c][b][k] && !p->bad[c][b][k] && p->obs[c][b][k] == b; };
      const float f0 = p->cand[c][b][0];
      uint32_t sel = 0;
      bool found = match(0);
      if (!found) {
        double lo = 0.0, hi = 0.0;
        bool any = false;
        for (uint32_t k = 1; k < kXrG3SrgbCand; ++k) {
          if (!match(k)) continue;
          const double off = XrG3SrgbCandOffset(c, b, p->cand[c][b][k]);
          lo = any ? std::min(lo, off) : off;
          hi = any ? std::max(hi, off) : off;
          any = true;
        }
        if (any) {
          const double mid = 0.5 * (lo + hi);
          double best = 0.0;
          for (uint32_t k = 1; k < kXrG3SrgbCand; ++k) {
            if (!match(k)) continue;
            const double d = std::fabs(XrG3SrgbCandOffset(c, b, p->cand[c][b][k]) - mid);
            if (!found || d < best) {
              best = d;
              sel = k;
              found = true;
            }
          }
          ++p->fixes[c];
        }
        if (p->note_count < 8) {
          XrG3SrgbNote& n = p->notes[p->note_count++];
          n.c = uint8_t(c);
          n.b = uint8_t(b);
          n.k = uint8_t(sel);
          n.hw = p->obs[c][b][0];
          n.unreachable = !found;
          n.f = found ? p->cand[c][b][sel] : f0;
          n.f0 = f0;
        }
        if (!found) ++p->unreachable;
      }
      p->pick[c][b] = uint8_t(sel);
      p->table[c][b] = found ? p->cand[c][b][sel] : f0;
      if (!found) continue;
      // The run of matching code fractions (1/32 code) around the pick (f0 and the ULP candidates count as j = 0).
      bool m[25] = {};
      m[12] = match(0);
      for (uint32_t k = 1; k <= 8; ++k) m[12] = m[12] || match(k);
      for (uint32_t k = 9; k < kXrG3SrgbCand; ++k) m[12 + XrG3SrgbCandStep(k)] = match(k);
      int j = XrG3SrgbCandIsUlp(sel) || sel == 0 ? 0 : XrG3SrgbCandStep(sel);
      int lo = j, hi = j;
      while (lo > -12 && m[12 + lo - 1]) --lo;
      while (hi < 12 && m[12 + hi + 1]) ++hi;
      if (lo > -4 || hi < 4) ++p->tight;
      p->run_lo = std::max(p->run_lo, lo);
      p->run_hi = std::min(p->run_hi, hi);
    }
  }
  p->monotone = XrG3SrgbTableIncreasing(p->table);
}

// The table image of mode 3 (RGBA32F 256 x 257, `out` = 256 * 257 * 4 floats): rows 0..255 the composite for the lut
// converter (texel = half pattern h, component c = T[c][blit[c][h]]), row 256 the byte table (texel b = T[.][b])
// for the hw converter (and the neg-2 byte search of the lut converter).
inline void XrG3SrgbCompose(const XrG3Calib& calib, const float table[4][256], float* out) {
  for (uint32_t h = 0; h < kXrG3HalfCount; ++h)
    for (uint32_t c = 0; c < 4; ++c) out[size_t(h) * 4 + c] = table[c][calib.lut[c][h]];
  for (uint32_t b = 0; b < 256; ++b)
    for (uint32_t c = 0; c < 4; ++c) out[(size_t(kXrG3HalfCount) + b) * 4 + c] = table[c][b];
}

// xr_g3_srgb_hw.frag on the host: the blit byte by round-to-nearest-even of clamp(v) * 255 (NaN -> 0).
inline uint32_t XrG3SrgbHwByte(float v) {
  if (!(v == v)) return 0;
  return uint32_t(std::nearbyint(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}
// Neg 2 of xr_g3_srgb_lut.frag: the byte of an output value by a binary search of the (strictly increasing) row 256.
inline uint32_t XrG3SrgbFindByte(const float* row, uint32_t stride, float v) {
  uint32_t lo = 0, hi = 255;
  for (int i = 0; i < 8; ++i) {
    const uint32_t mid = (lo + hi) >> 1;
    if (row[size_t(mid) * stride] < v) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

// ---- oracle (10.1, 10.2) --------------------------------------------------------------------------------------
enum XrG3Verdict : uint32_t {
  kXrG3Exact = 0,
  kXrG3Diff,
  kXrG3Timeout,       // the readback before the release did not finish in 50 ms
  kXrG3NoRef,         // the sampled write was not released as written (overtaken / stale)
  kXrG3ControlOk,     // a negative control was caught
  kXrG3ControlMissed, // a valid negative control was NOT caught (the oracle is blind: a failure)
  kXrG3ControlBlind,  // the control cannot be seen on this frame (identical data): not counted
  kXrG3VerdictCount
};
inline const char* XrG3VerdictName(uint32_t v) {
  static const char* const kNames[kXrG3VerdictCount] = {"EXACT",      "DIFF",           "TIMEOUT",      "NOREF",
                                                        "CONTROL_OK", "CONTROL_MISSED", "CONTROL_BLIND"};
  return v < kXrG3VerdictCount ? kNames[v] : "?";
}

enum XrG3Neg : uint32_t {
  kXrG3NegNone = 0,
  kXrG3NegShift = 1,      // FS reads x + 1 (clamped)
  kXrG3NegValue = 2,      // one value +-1 in channel R at the poke texel
  kXrG3NegSwapEyes = 3,   // left source into layer 1, right into layer 0
  kXrG3NegPose = 4,       // the pose handed with the write has one bit flipped (orientation x, lowest bit)
  kXrG3NegSkipped = 5,    // the write's draw skipped: the image cleared to kXrG3Fill, target goes kWritten as usual
  kXrG3NegWrongIndex = 6, // B2 only: the pass writes the OTHER target's image, the own one is cleared to kXrG3Fill
  kXrG3NegCount
};

// Controls 5 / 6: the image released instead of the frame holds this known pattern (a CLEAR of the UNORM view
// with {1, 0, 1, 1}: exactly these bytes), so the control is valid whenever the reference is not this pattern
// everywhere, and a blind compare (or a readback of the wrong image) shows as CONTROL_MISSED.
constexpr uint8_t kXrG3Fill[4] = {255, 0, 255, 255};
// Mode 3: the clear value of controls 5 / 6 through the SRGB attachment = the calibrated table's value of each fill
// byte (so a measured fix at b 0 / 255 applies to the clear too; the exact model gives {1, 0, 1, 1}).
inline void XrG3SrgbFillValue(const float table[4][256], float out[4]) {
  for (uint32_t c = 0; c < 4; ++c) out[c] = table[c][kXrG3Fill[c]];
}
inline bool XrG3FillVisible(const uint8_t* ref, uint32_t w, uint32_t h) {
  const size_t texels = size_t(w) * h;
  for (size_t i = 0; i < texels; ++i) {
    if (std::memcmp(ref + i * 4, kXrG3Fill, 4) != 0) return true;
  }
  return false;
}

struct XrG3EyeDiff {
  size_t bytes = 0;  // differing bytes
  uint32_t first_x = 0, first_y = 0, first_c = 0;
  int first_delta = 0;
  int max_abs_delta = 0;
};

// One eye: `sw` (released swapchain layer) against `ref` (the XR-1 blit of the same serial), RGBA8 w x h.
inline XrG3EyeDiff XrG3CompareEye(const uint8_t* sw, const uint8_t* ref, uint32_t w, uint32_t h) {
  XrG3EyeDiff d;
  const size_t size = size_t(w) * h * 4;
  if (std::memcmp(sw, ref, size) == 0) return d;
  for (size_t i = 0; i < size; ++i) {
    if (sw[i] == ref[i]) continue;
    const int delta = int(sw[i]) - int(ref[i]);
    if (d.bytes == 0) {
      d.first_x = uint32_t((i / 4) % w);
      d.first_y = uint32_t((i / 4) / w);
      d.first_c = uint32_t(i % 4);
      d.first_delta = delta;
    }
    ++d.bytes;
    d.max_abs_delta = std::max(d.max_abs_delta, std::abs(delta));
  }
  return d;
}

// Control 1 validity: the reference differs from itself shifted by one texel in x (clamped at the right edge).
inline bool XrG3ShiftVisible(const uint8_t* ref, uint32_t w, uint32_t h) {
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t* row = ref + size_t(y) * w * 4;
    for (uint32_t x = 0; x + 1 < w; ++x) {
      if (std::memcmp(row + size_t(x) * 4, row + size_t(x + 1) * 4, 4) != 0) return true;
    }
  }
  return false;
}

// Control 2: the poke texel (the image centre; neg 2 shifts its R by one step towards the middle of 0..255).
inline void XrG3PokeTexel(uint32_t w, uint32_t h, uint32_t* x, uint32_t* y) {
  *x = w / 2;
  *y = h / 2;
}

struct XrG3JudgeIn {
  uint32_t neg = 0;
  uint32_t eyes = 2;          // eyes compared (always both layers; mono: layer 1 against the left reference)
  XrG3EyeDiff diff[2];
  bool valid = true;          // control validity: 1 shift visible, 3 references differ, 5 / 6 reference != fill
  uint32_t poke_x = 0, poke_y = 0;
};

inline XrG3Verdict XrG3Judge(const XrG3JudgeIn& in) {
  const size_t total = in.diff[0].bytes + (in.eyes > 1 ? in.diff[1].bytes : 0);
  switch (in.neg) {
    case kXrG3NegNone:
    case kXrG3NegPose:  // the bytes must be exact; the pose control is judged by XrG3JudgePose
      return total == 0 ? kXrG3Exact : kXrG3Diff;
    case kXrG3NegShift:
    case kXrG3NegSwapEyes:
    case kXrG3NegSkipped:     // the image holds kXrG3Fill; valid when the reference is not the fill
    case kXrG3NegWrongIndex:
      if (!in.valid) return total == 0 ? kXrG3ControlBlind : kXrG3Diff;
      return total ? kXrG3ControlOk : kXrG3ControlMissed;
    case kXrG3NegValue: {
      bool all_one = true, any_zero = false;
      for (uint32_t e = 0; e < in.eyes && e < 2; ++e) {
        const XrG3EyeDiff& d = in.diff[e];
        if (d.bytes == 0) {
          any_zero = true;
          continue;
        }
        if (!(d.bytes == 1 && d.first_x == in.poke_x && d.first_y == in.poke_y && d.first_c == 0 &&
              std::abs(d.first_delta) == 1)) {
          all_one = false;
        }
      }
      if (!all_one) return kXrG3Diff;  // differences beyond the control: the write itself is wrong
      return any_zero ? kXrG3ControlMissed : kXrG3ControlOk;
    }
    default:
      return total == 0 ? kXrG3Exact : kXrG3Diff;
  }
}

// Control 4 (the pose handed with the write is corrupted at claim, one bit): valid when the independent source (the
// tag of the guest image, looked up at release) still exists and is the one the claim saw; then both the source check
// (pose_src_bad) and the layer check (pose_bad: the projection layer against the source pose) must fire.
inline XrG3Verdict XrG3JudgePose(bool valid, bool caught) {
  if (!valid) return kXrG3ControlBlind;
  return caught ? kXrG3ControlOk : kXrG3ControlMissed;
}

// Control 4's corruption: the lowest mantissa bit of orientation x (invisible on screen, a different pose bit for bit).
inline float XrG3FlipLowBit(float v) {
  uint32_t bits = 0;
  std::memcpy(&bits, &v, sizeof(bits));
  bits ^= 1u;
  std::memcpy(&v, &bits, sizeof(bits));
  return v;
}

// Serial order of releases (10.3): every release must show a newer serial.
struct XrG3Order {
  uint64_t last = 0;
  bool Released(uint64_t serial) {
    const bool ok = serial > last;
    if (ok) last = serial;
    return ok;
  }
};

// ---- the 5 s line ---------------------------------------------------------------------------------------------
struct XrG3Counters {
  // presenter side (BeginGuestCopy / EndGuestCopy)
  uint32_t applied = 0;                 // G3 writes submitted (hits)
  uint32_t miss[kXrG3MissCount] = {};   // ring path per reason (miss[0] unused)
  uint32_t submit_failed = 0, signal_failed = 0, records = 0, cache_resets = 0;
  // XR thread
  uint32_t released = 0, copies = 0, overtaken = 0, stale = 0, late = 0, defer = 0, ring_skipped = 0;
  uint32_t wait_arm = 0, armed = 0, arm_timeout = 0, held = 0, stuck = 0, pose_bad = 0, pose_src_bad = 0;
  uint32_t pose_src_gone = 0, poseless = 0, order_bad = 0, xr_frames = 0;
  double arm_ms = 0.0;
  uint32_t verdicts[kXrG3VerdictCount] = {};
  uint32_t fallback() const {
    uint32_t f = 0;
    for (uint32_t i = 1; i < kXrG3MissCount; ++i) f += miss[i];
    return f;
  }
};

// "g3 mode M targets T conv C cvar V applied A fallback F hit P% (busy .. ) rel .. copy .. ... oracle exact .. diff
// .. timeout .. noref .. ctrl_ok .. ctrl_missed .. ctrl_blind .." (no leading separator). Returns snprintf's value.
inline int XrG3Format(char* out, size_t size, int mode, int targets, uint32_t conv, uint32_t cvar, bool failed,
                      const XrG3Counters& c) {
  const uint32_t fallback = c.fallback();
  const uint32_t total = c.applied + fallback;
  const double hit = total ? 100.0 * double(c.applied) / double(total) : 0.0;
  return std::snprintf(
      out, size,
      "g3 mode %d targets %d conv %s cvar %u%s applied %u fallback %u hit %.1f%% (off %u failed %u noswap %u "
      "calib %u retired %u extent %u shape %u hold %u suspend %u epoch %u busy %u) submit_fail %u signal_fail %u "
      "records %u resets %u; rel %u copy %u overtaken %u stale %u late %u defer %u ring_skipped %u wait_arm %u "
      "armed %u arm_timeout %u held %u arm_ms %.3f stuck %u pose_bad %u pose_src_bad %u pose_src_gone %u "
      "poseless %u order_bad %u; oracle exact %u diff %u timeout %u noref %u ctrl_ok %u ctrl_missed %u "
      "ctrl_blind %u",
      mode, targets, XrG3ConvName(conv), cvar, failed ? " FAILED" : "", c.applied, fallback, hit,
      c.miss[kXrG3MissOff], c.miss[kXrG3MissFailed], c.miss[kXrG3MissNoSwap], c.miss[kXrG3MissCalib],
      c.miss[kXrG3MissRetired], c.miss[kXrG3MissExtent], c.miss[kXrG3MissShape], c.miss[kXrG3MissHold],
      c.miss[kXrG3MissSuspend], c.miss[kXrG3MissEpoch], c.miss[kXrG3MissBusy], c.submit_failed, c.signal_failed,
      c.records, c.cache_resets, c.released, c.copies, c.overtaken, c.stale, c.late, c.defer, c.ring_skipped,
      c.wait_arm, c.armed, c.arm_timeout, c.held, c.xr_frames ? c.arm_ms / c.xr_frames : 0.0, c.stuck, c.pose_bad,
      c.pose_src_bad, c.pose_src_gone, c.poseless, c.order_bad, c.verdicts[kXrG3Exact], c.verdicts[kXrG3Diff],
      c.verdicts[kXrG3Timeout], c.verdicts[kXrG3NoRef], c.verdicts[kXrG3ControlOk], c.verdicts[kXrG3ControlMissed],
      c.verdicts[kXrG3ControlBlind]);
}
