// DSYS: the pure part of the Direct trigger for the passes WITH depth that still bin - which scope takes the geom draw
// (stereo_tape.cpp ndsys, gta4_quest_dsys), and the per-frame GPU time trip of the taken scopes. Only std. Host test:
// quest/stereo/tests/dsys_tests.cpp (run_dsys_tests.sh).
//
// Why (trace, logs/gpu4/, docks / stop at night, FAR ON, players' base): in GMEM mode a pass pays LoadDepthStencil /
// LoadColor / Store for its WHOLE render area and a Binning stage for all its geometry, whatever it really touches.
// Per eye (trace ms, inflated ~1.3-1.5x):
//   H3 (forward-2, 22 draws, LOAD 813 + d810):  Binning 0.07-0.09, LoadColor 0.10, LoadDS 0.24-0.31, Store 0.06,
//                                               Render 0.54-0.68;
//   H4 (rmptfx / im, 2 draws, LOAD):            Binning 0.04, LoadDS 0.05-0.07, Render 0.04;
//   P11 (ps27 / ps28, 4 draws, RGBA8 + d810):   Binning 0.04, LoadDS 0.08-0.09, Render 0.12-0.15;
//   M1 (sun / moon + lamps + emissive, CLEAR):  Binning 0.46-0.68, LoadDS 0.30-0.43, Render 1.5-2.0;
//   water reflection 320x180 (shared, 1 bin, 139 draws, every ~4th frame): Binning 1.5-1.8 of 2.9-3.0.
// The geom draw (one no-op draw with a pass-through geometry shader) moves the Adreno 740 driver from HwBinning to
// Direct for the whole render pass: bench gbsys_bench `geom` bit-exact, G-buffer in the game O-G byte-exact both eyes.
// Direct = no Binning, no GMEM load / store; the pass reads / writes DRAM through the caches instead (more DRAM
// traffic for passes that touch many pixels: M1 is a measuring arm, not a candidate).
//
// Kinds (they continue quest_hudsys's 1 / 2; the shapes are disjoint: hudsys = 1 colour WITHOUT depth, the G-buffer =
// 3 colours, these = 1 colour WITH a D32S8 depth):
//   kind 3 (bit 2):  eye scope, 1 x R16G16B16A16_SFLOAT + D32S8, colour loadOp CLEAR  = M1 (measuring arm);
//   kind 4 (bit 1):  eye scope, 1 x R16G16B16A16_SFLOAT + D32S8, colour loadOp != CLEAR = H3 / H4 (forward, LOAD 813);
//   kind 5 (bit 4):  eye scope, 1 x R8G8B8A8_UNORM + D32S8                              = P11 (ps27 / ps28);
//   kind 6 (bit 8):  SHARED scope (no eye attachment), 1 x R16G16B16A16_SFLOAT + D32S8, extent <= 512 x 512
//                    = the water reflection 320x180 (and the env 256 cube face when it has depth); no right eye.
// Bit 16: left eye only (same-frame A/B in one trace; shared kind 6 is unaffected).
// Bit 32 (M1 AUTO; quest/stereo/dsys_auto_logic.h): with bit 2, M1's Direct trigger is decided online per M1 execution
// (explore / exploit on the M1 lane's timed samples of both modes) instead of always; without bit 2 it is ignored
// (KindOf never returns kKindM1 then).
// Only scopes with >= kMinDraws draws take the draw (the 0 / 1-draw clear and full-screen passes of these shapes stay
// stock: the radar with depth has 1 draw, the clear-only HDR scopes 0).
#pragma once

#include <cstdint>
#include <cstdio>

namespace quest_dsys {

// gta4_quest_dsys bits.
enum : uint32_t {
  kBitFwd = 1u, kBitM1 = 2u, kBitP11 = 4u, kBitRefl = 8u, kBitLeftOnly = 16u, kBitAuto = 32u, kKnown = 63u
};
// Kinds (quest_hudsys owns 1 / 2).
enum : uint32_t { kKindM1 = 3u, kKindFwd = 4u, kKindP11 = 5u, kKindRefl = 6u, kKindFirst = 3u, kKindLast = 6u };
// Vulkan formats / ops (vulkan_core.h values; the header stays Vulkan-free for the host test).
constexpr uint32_t kFmtRgba8Unorm = 37u;    // VK_FORMAT_R8G8B8A8_UNORM
constexpr uint32_t kFmtRgba16Sfloat = 97u;  // VK_FORMAT_R16G16B16A16_SFLOAT
constexpr uint32_t kFmtD32S8 = 130u;        // VK_FORMAT_D32_SFLOAT_S8_UINT
constexpr uint32_t kLoadOpClear = 1u;       // VK_ATTACHMENT_LOAD_OP_CLEAR
// A taken scope gets the draw only with at least this many draws of its own (H4 has 2).
constexpr uint32_t kMinDraws = 2;
// The largest shared (reflection) target that kind 6 takes.
constexpr uint32_t kReflMaxDim = 512;

// The begin facts of one scope (WBeginRendering; the view / image part under the stereo layer's g_mutex).
struct ScopeFacts {
  bool eye = false;              // eye scope (an eye attachment, no shared one)
  bool shared = false;           // shared scope (no eye attachment)
  uint32_t color_count = 0;
  bool color_view = false;       // pColorAttachments[0].imageView != null
  bool color_resolve = false;    // a resolve on attachment 0
  uint32_t color_load_op = 0;    // pColorAttachments[0].loadOp
  bool depth_view = false;       // pDepthAttachment && pDepthAttachment->imageView
  bool depth_resolve = false;    // a resolve on the depth attachment
  bool stencil_view = false;     // pStencilAttachment && pStencilAttachment->imageView
  bool stencil_same = true;      // the stencil view (when any) is the depth view
  uint32_t view_mask = 0;        // VkRenderingInfo::viewMask
  uint32_t layer_count = 1;      // VkRenderingInfo::layerCount
  bool view_known = false;       // the colour view and its image are in the layer's maps
  uint32_t color_format = 0;     // the colour VIEW format
  uint32_t width = 0, height = 0;  // the colour image extent
  bool layered = false;          // the colour image is a layered (multiview) image
  bool depth_known = false;      // the depth view is in the layer's maps
  uint32_t depth_format = 0;     // the depth VIEW format
};

// Cheap pre-filter without the lock: one colour attachment and a depth view, no resolves, single view.
inline bool PreShape(const ScopeFacts& f) {
  return (f.eye != f.shared) && f.color_count == 1 && f.color_view && !f.color_resolve && f.depth_view &&
         !f.depth_resolve && f.stencil_same && f.view_mask == 0 && f.layer_count == 1;
}

// The kind of the scope under `bits` (0: not a scope of an enabled kind -> the stock path).
inline uint32_t KindOf(const ScopeFacts& f, uint32_t bits) {
  if (!(bits & (kBitFwd | kBitM1 | kBitP11 | kBitRefl)) || !PreShape(f)) return 0;
  if (!f.view_known || f.layered || !f.depth_known || f.depth_format != kFmtD32S8) return 0;
  if (f.shared) {
    if (!(bits & kBitRefl) || f.color_format != kFmtRgba16Sfloat) return 0;
    if (!f.width || !f.height || f.width > kReflMaxDim || f.height > kReflMaxDim) return 0;
    return kKindRefl;
  }
  if (f.color_format == kFmtRgba16Sfloat) {
    if (f.color_load_op == kLoadOpClear) return (bits & kBitM1) ? kKindM1 : 0u;
    return (bits & kBitFwd) ? kKindFwd : 0u;
  }
  if (f.color_format == kFmtRgba8Unorm) return (bits & kBitP11) ? kKindP11 : 0u;
  return 0;
}

inline bool IsKind(uint32_t kind) { return kind >= kKindFirst && kind <= kKindLast; }
inline bool IsShared(uint32_t kind) { return kind == kKindRefl; }
// At the scope's end (GeomLeft): the draw goes in only above the floor.
inline bool DrawsOk(uint32_t kind, uint32_t scope_draws) { return IsKind(kind) && scope_draws >= kMinDraws; }
// The right eye repeats the left decision unless left-only (never for a shared scope: it has no right replay).
inline bool RightToo(uint32_t kind, uint32_t bits) { return !IsShared(kind) && !(bits & kBitLeftOnly); }

// The per-frame GPU time trip : the left-eye GPU time of the scopes the begin gate took (BOTTOM_OF_PIPE timestamps
// right before the begin and right after the end; the right eye is a replay of the same draws), summed per recorded
// frame - per LANE (Guard below: one Trip per lane, a "frame" is one sample of that lane). One frame over hard_ns,
// or `strikes` frames in a row over soft_ns, trips: the trigger stays off for the session until gta4_quest_dsys goes
// 0 and back (Rearm). Normal sums (trace, docks night, all four kinds): M1 ~2.0-2.5 + H3 ~0.5-0.7 + H4 ~0.1 + P11
// ~0.2 + the reflection every ~4th frame ~2 ms.
struct Trip {
  uint64_t soft_ns = 12000000;  // 12 ms
  uint64_t hard_ns = 40000000;  // 40 ms
  uint32_t strikes = 3;
  uint32_t run = 0;             // frames in a row over soft_ns
  bool tripped = false;
  uint64_t trip_ns = 0;         // the frame that tripped
  uint64_t frames = 0, over = 0, max_ns = 0;
  // One collected frame (frame_ns: the summed left-eye intervals of the taken scopes; 0 intervals: not called).
  // True when this frame trips.
  bool Frame(uint64_t frame_ns) {
    ++frames;
    if (frame_ns > max_ns) max_ns = frame_ns;
    if (tripped) return false;
    if (frame_ns > soft_ns) {
      ++over;
      ++run;
    } else {
      run = 0;
    }
    if (frame_ns > hard_ns || run >= strikes) {
      tripped = true;
      trip_ns = frame_ns;
      return true;
    }
    return false;
  }
  // An INCOMPLETE frame (DSYS item: the timestamp-pair pool ran out, lower_ns sums only the scopes that got a pair).
  // It is never judged as a frame: `frames`, `max_ns` and a normal reset of the run are for complete sums only. Only
  // what a lower bound proves counts: lower_ns over hard_ns trips, over soft_ns is a strike (the real sum is larger
  // still); at or below soft_ns it proves nothing - the run is KEPT (an unknown frame neither breaks nor extends a
  // strike sequence). True when this lower bound trips.
  bool Lower(uint64_t lower_ns) {
    if (tripped) return false;
    if (lower_ns > soft_ns) {
      ++over;
      ++run;
    }
    if (lower_ns > hard_ns || run >= strikes) {
      tripped = true;
      trip_ns = lower_ns;
      return true;
    }
    return false;
  }
  void Rearm() {
    tripped = false;
    run = 0;
    trip_ns = 0;
  }
};

// The interval sum of one frame's timestamp pairs (begin, end) in ticks; a pair with end < begin (wrap / not
// written) makes the frame invalid (returns false: the frame is not judged).
inline bool SumPairs(const uint64_t* ts, uint32_t count, double tick_ns, uint64_t& out_ns) {
  out_ns = 0;
  if (count % 2 != 0) return false;
  double sum = 0;
  for (uint32_t i = 0; i + 1 < count; i += 2) {
    if (ts[i + 1] < ts[i]) return false;
    sum += double(ts[i + 1] - ts[i]) * tick_ns;
  }
  out_ns = uint64_t(sum);
  return true;
}


// ---- Per-lane sampling of the trip ----
// Before: one frame counter, every `every`-th recorded frame timed (f % 8 == 0), the counter not reset when
// gta4_quest_dsys went 0, a sampled frame without a taken scope spent the sample as "normal". The reflections refresh
// on their own mod-4 cycle (the environment one frame later: gta4_native_hooks.cpp QuestSkipReflectionBuild), so with
// an unlucky phase mode 8 ran every water reflection in Direct and timed none (256 frames, 64 refreshes per phase
// offset: 32 / 0 / 0 / 0 timed over the four offsets); mode 13 saw only the other kinds.
// Now:
//  * a LANE per pass family: M1, fwd (H3 / H4), P11, and the shared kind 6 split into water (not square, 320x180) and
//    env (square, the 256 cube face) - they alternate frames, one counter for both would lock on one of them again;
//  * every lane counts its own EXECUTIONS (a recorded frame with >= 1 taken scope of the lane; all its scopes of that
//    frame are timed together, so H3 / H4 cannot alias either), times its first execution after a reset and then the
//    execution `every` / `every` + 1 later in turn (the alternating gap breaks a lock with a period inside the lane,
//    e.g. cube faces in turn): a lane executed n times is timed >= ceil(n / (every + 1)) times, whatever the phase;
//  * each lane judges its own samples (its own Trip: soft strikes in a row / one hard, on the lane's summed scopes of
//    the sampled frame): an over on ANY lane trips the trigger;
//  * a sampled lane whose slot comes back not ready, with an invalid pair or without a pair (no free query) is LOST,
//    never 0 ms; a lane that executed without a judged sample is PENDING (not ok); more than StallLimit executions
//    since its last judged sample trips (fail closed: the guard would be blind on that lane);
//  * Reset at gta4_quest_dsys 0 -> on and on -> 0 (re-arms the trip, drops the pending slots).
// Evening: until then a lane whose scopes outran the kMaxPairs pool was judged on the sum of the scopes that DID get a
// pair - an incomplete sum counted as a judged sample (judged / last_judged_exec / the soft run reset by a small lower
// bound), so a hang in an untimed scope (after pair 32) passed as "ok" and fed the stall check as covered. Now
// (dsys-default):
//  * a lane with a scope that found no free pair is PARTIAL on that sample: never judged (judged, last_judged_exec,
//    peak, Trip::frames untouched; Status stays PENDING if it never had a complete sample, the stall count keeps
//    running), counted in `partial`;
//  * what its lower bound proves still counts (Trip::Lower: over hard trips, over soft is a strike; at or below soft
//    the run is kept, neither reset nor extended);
//  * kPartialRunLimit partial samples of one lane in a row trip the trigger (why "partial", its own log line): the
//    lane would be judged on incomplete sums from then on, so the trigger goes stock (fail closed) instead;
//  * a complete judged sample resets the lane's partial run; a lost sample (not ready / invalid) leaves it.
// The pool is NOT sized for a worst case: the number of taken scopes of one frame is the title's (H3 / H4 / P11 per
// frame, cube faces), with no bound this code can prove. A night frame of all kinds needs ~6 pairs (M1 1, H3 + H4 2,
// P11 + radar 2, water or env 1); the high-water mark is in the cover line (pairs_max) so a device run shows the
// margin.
enum : uint32_t { kLaneM1 = 0, kLaneFwd = 1, kLaneP11 = 2, kLaneWater = 3, kLaneEnv = 4, kLanes = 5, kLaneNone = 5 };
// One sampled frame holds at most this many timestamp pairs (stereo_tape.cpp dst::kMax = 2 * kMaxPairs queries).
constexpr uint32_t kMaxPairs = 32;
// Partial (incomplete) samples of one lane in a row that trip the trigger (one is tolerated: a single odd frame).
constexpr uint32_t kPartialRunLimit = 2;
// The ring depth: a sampled frame is judged this many recorded frames later (stereo_tape.cpp dst::kSlots).
constexpr uint32_t kLag = 8;

inline uint32_t LaneOf(uint32_t kind, uint32_t width, uint32_t height) {
  switch (kind) {
    case kKindM1: return kLaneM1;
    case kKindFwd: return kLaneFwd;
    case kKindP11: return kLaneP11;
    case kKindRefl: return width == height ? kLaneEnv : kLaneWater;
    default: return kLaneNone;
  }
}
inline const char* LaneName(uint32_t lane) {
  static const char* const kNames[kLanes] = {"m1", "fwd", "p11", "water", "env"};
  return lane < kLanes ? kNames[lane] : "?";
}
// The gta4_quest_dsys bit that enables the lane.
inline uint32_t LaneBit(uint32_t lane) {
  switch (lane) {
    case kLaneM1: return kBitM1;
    case kLaneFwd: return kBitFwd;
    case kLaneP11: return kBitP11;
    case kLaneWater:
    case kLaneEnv: return kBitRefl;
    default: return 0;
  }
}
// Executions of a lane without a judged sample before the guard calls it blind: the regular worst case is
// (every + 1) + lag; this allows two lost samples in a row on top.
inline uint64_t StallLimit(uint32_t every, uint32_t lag) { return 3ull * (uint64_t(every) + 1) + 2ull * lag; }

// One sampled frame's record (stereo_tape.cpp: one dst slot; pair i = queries 2i / 2i + 1).
struct Sample {
  uint32_t mask = 0;     // lanes sampled on the frame (bit = 1 << lane)
  uint32_t partial = 0;  // lanes with a scope that found no free pair (its sum is a lower bound)
  uint32_t pairs = 0;
  uint8_t lane[kMaxPairs] = {};
  uint64_t exec[kLanes] = {};  // the sampled execution (1-based) of each lane in mask
  // M1 AUTO (dsys_auto_logic.h): per lane, how its timed scopes of the frame ran (set at each closing stamp):
  // direct = the left geom draw recorded; binned = binning BY THE PICK (M1 AUTO chose binning, no draw asked);
  // refused = a draw was asked but GeomLeft refused it (< kMinDraws draws, no viewport, unbound, held: reasons
  // independent of the pick - such a scope runs binning in either mode, so it is neutral for the comparison).
  uint32_t direct = 0, binned = 0, refused = 0;
  uint64_t frame = 0;  // the guard frame of the sampled lanes (OnScope; 0: none)
  void Clear() { *this = Sample{}; }
};

enum class Cover : uint32_t { kIdle, kPending, kOk };  // idle: no execution since the reset (nothing to guard)

struct Guard {
  uint32_t every = 8;
  uint32_t lag = kLag;
  uint64_t frame = 0;  // recorded frames since the reset (BeginFrame)
  struct Lane {
    uint64_t seen = 0;       // 1 + frame of the last counted execution (0: none since the reset)
    bool now = false;        // this frame's decision for the lane
    uint32_t countdown = 0;  // executions to skip before the next sample (0: time the next one)
    uint32_t taken = 0;      // samples taken (the gap alternates every / every + 1)
    uint64_t execs = 0, sampled = 0, judged = 0, lost = 0;
    uint64_t partial = 0;           // samples with an incomplete sum (pool out): never judged
    uint32_t partial_run = 0;       // partial samples in a row (reset by a complete judged sample only)
    uint64_t last_judged_exec = 0;  // the execution of the latest judged sample (0: none)
    uint64_t peak_ns = 0;           // the largest judged sample since the reset
    Trip trip;
    // M1 AUTO: the same soft / hard rules per MODE for the lanes in mode_lanes, fed only by judged samples of one
    // mode (direct-only [1] / binned-only [0]). Alternating probes interleave the modes, so `trip` alone (whose
    // run any under-soft sample resets) would never see 3 soft strikes of the probed mode in a row; a mode's run
    // is reset only by that mode's own under-soft samples. Any of the three trips.
    Trip mode_trip[2];
  } lane[kLanes];
  // M1 AUTO: the lanes whose single-mode samples also feed mode_trip (stereo_tape.cpp: the M1 lane while bits 2 and
  // 0x20 are set; 0 = the old guard exactly).
  uint32_t mode_lanes = 0;
  uint32_t trip_mode = 2;  // the mode whose per-mode Trip tripped the guard (0 binning, 1 Direct; 2: not a mode trip)
  bool tripped = false;
  uint32_t trip_lane = kLaneNone;
  enum Why : uint32_t { kNone = 0, kHard, kSoft, kStall, kPartial } why = kNone;
  uint64_t trip_ns = 0;
  bool trip_lower = false;  // the hard / soft trip came from a partial sample's lower bound
  uint64_t not_ready = 0, invalid = 0;
  uint64_t partial_samples = 0;  // all lanes' partial samples since the reset (stereo_tape.cpp logs on a change)
  uint32_t pairs_max = 0;        // the most pairs one collected slot held since the reset (the pool margin)
  // M1 AUTO: the lanes the latest Judge call judged (a complete valid sum; not partial, not lost) and their sums.
  uint32_t judged_mask = 0;
  uint64_t judged_ns[kLanes] = {};

  // The cvar limits (every frame; kept by Reset).
  void SetLimits(uint64_t soft_ns, uint64_t hard_ns) {
    for (Lane& l : lane) {
      l.trip.soft_ns = soft_ns;
      l.trip.hard_ns = hard_ns;
      for (Trip& t : l.mode_trip) {
        t.soft_ns = soft_ns;
        t.hard_ns = hard_ns;
      }
    }
  }
  // gta4_quest_dsys 0 -> on / on -> 0: every count, phase and trip back to the start (limits and every kept).
  void Reset() {
    Guard fresh;
    fresh.every = every;
    fresh.lag = lag;
    for (uint32_t i = 0; i < kLanes; ++i) {
      fresh.lane[i].trip.soft_ns = lane[i].trip.soft_ns;
      fresh.lane[i].trip.hard_ns = lane[i].trip.hard_ns;
      fresh.lane[i].trip.strikes = lane[i].trip.strikes;
      for (uint32_t m = 0; m < 2; ++m) {
        fresh.lane[i].mode_trip[m].soft_ns = lane[i].mode_trip[m].soft_ns;
        fresh.lane[i].mode_trip[m].hard_ns = lane[i].mode_trip[m].hard_ns;
        fresh.lane[i].mode_trip[m].strikes = lane[i].mode_trip[m].strikes;
      }
    }
    *this = fresh;
  }
  void BeginFrame(uint32_t every_cvar) {
    every = every_cvar ? every_cvar : 1;
    ++frame;
  }
  // A taken scope of `l` is about to begin on this frame. Counts the lane's execution on its first scope of the frame
  // and decides for all its scopes of the frame; true: time this scope (then AddPair).
  bool OnScope(uint32_t l, Sample& s) {
    if (l >= kLanes) return false;
    Lane& x = lane[l];
    if (x.seen != frame + 1) {
      x.seen = frame + 1;
      ++x.execs;
      x.now = x.countdown == 0;
      if (x.now) {
        x.countdown = every - 1 + (every > 1 ? (x.taken & 1u) : 0u);
        ++x.taken;
        ++x.sampled;
        s.mask |= 1u << l;
        s.exec[l] = x.execs;
        s.frame = frame;
      } else {
        --x.countdown;
      }
    }
    return x.now;
  }
  // M1 AUTO: whether OnScope would time lane `l` on this frame (no state change): the decision already taken on
  // this frame, else the next execution's (countdown 0). The begin gate asks it before TimeBegin's OnScope.
  bool WouldSample(uint32_t l) const {
    if (l >= kLanes) return false;
    const Lane& x = lane[l];
    return x.seen == frame + 1 ? x.now : x.countdown == 0;
  }
  // The pair for a timed scope of `l`; false: no free pair (the lane's sample is PARTIAL: never judged, never 0 ms).
  bool AddPair(uint32_t l, Sample& s) {
    if (s.pairs >= kMaxPairs) {
      s.partial |= 1u << l;
      return false;
    }
    s.lane[s.pairs++] = uint8_t(l);
    return true;
  }
  // The sampled lanes of `s` without results (slot not ready / frame never ended): lost, not normal.
  void Lose(const Sample& s) {
    for (uint32_t l = 0; l < kLanes; ++l)
      if (s.mask & (1u << l)) ++lane[l].lost;
  }
  // One collected slot: `ts` its 2 * s.pairs timestamps in ticks, nullptr when not ready. True: it trips now.
  // Per sampled lane: PARTIAL (a scope found no free pair) -> never judged, only its lower bound's proof counts and
  // kPartialRunLimit in a row trip; else no valid pair (not ready / end < begin / none) -> lost; else judged.
  bool Judge(const Sample& s, const uint64_t* ts, double tick_ns) {
    judged_mask = 0;
    if (!s.mask) return false;
    if (s.pairs > pairs_max) pairs_max = s.pairs;
    const bool ready = ts || !s.pairs;
    if (!ready) ++not_ready;
    double sum[kLanes] = {};
    uint32_t got = 0, bad = 0;
    for (uint32_t i = 0; ready && i < s.pairs; ++i) {
      const uint32_t l = s.lane[i];
      if (l >= kLanes) continue;
      if (ts[2 * i + 1] < ts[2 * i]) {
        bad |= 1u << l;
        continue;
      }
      got |= 1u << l;
      sum[l] += double(ts[2 * i + 1] - ts[2 * i]) * tick_ns;
    }
    if (bad) ++invalid;
    bool now = false;
    for (uint32_t l = 0; l < kLanes; ++l) {
      const uint32_t bit = 1u << l;
      if (!(s.mask & bit)) continue;
      Lane& x = lane[l];
      const bool valid = !(bad & bit) && (got & bit);  // (got is empty when not ready)
      const uint64_t ns = uint64_t(sum[l]);
      if (s.partial & bit) {  // an incomplete sum: never judged as complete
        ++x.partial;
        ++x.partial_run;
        ++partial_samples;
        if (valid && x.trip.Lower(ns)) {
          now |= TripOn(l, ns > x.trip.hard_ns ? kHard : kSoft, ns, true);
        } else if (x.partial_run >= kPartialRunLimit) {
          x.trip.tripped = true;  // (the lane's own trip too: nothing judged after it)
          now |= TripOn(l, kPartial, valid ? ns : 0, false);
        }
        continue;
      }
      if (!valid) {  // no valid pair: lost (never judged as 0 ms)
        ++x.lost;
        continue;
      }
      x.partial_run = 0;
      ++x.judged;
      judged_mask |= bit;
      judged_ns[l] = ns;
      if (s.exec[l] > x.last_judged_exec) x.last_judged_exec = s.exec[l];
      if (ns > x.peak_ns) x.peak_ns = ns;
      if (x.trip.Frame(ns)) now |= TripOn(l, ns > x.trip.hard_ns ? kHard : kSoft, ns, false);
      if ((mode_lanes & bit) && ((s.direct & bit) != 0) != ((s.binned & bit) != 0)) {  // M1 AUTO: one mode only
        const uint32_t m = (s.direct & bit) ? 1u : 0u;
        if (x.mode_trip[m].Frame(ns) && TripOn(l, ns > x.mode_trip[m].hard_ns ? kHard : kSoft, ns, false)) {
          trip_mode = m;
          now = true;
        }
      }
    }
    return now;
  }
  // The guard's first trip (later ones only keep their lane's Trip state). True when this call tripped the guard.
  bool TripOn(uint32_t l, Why w, uint64_t ns, bool lower) {
    if (tripped) return false;
    tripped = true;
    trip_lane = l;
    why = w;
    trip_ns = ns;
    trip_lower = lower;
    return true;
  }
  uint64_t Unjudged(uint32_t l) const { return lane[l].execs - lane[l].last_judged_exec; }
  // Every frame after the collect: a lane blind for more than StallLimit executions trips. True: it trips now.
  bool CheckStall() {
    if (tripped) return false;
    for (uint32_t l = 0; l < kLanes; ++l)
      if (Unjudged(l) > StallLimit(every, lag)) {
        return TripOn(l, kStall, 0, false);
      }
    return false;
  }
  Cover LaneCover(uint32_t l) const {
    if (!lane[l].execs) return Cover::kIdle;
    return lane[l].last_judged_exec ? Cover::kOk : Cover::kPending;
  }
  // TRIPPED / PENDING (an executed lane without a judged sample) / ok (>= 1 lane judged, none pending) / idle.
  const char* Status() const {
    if (tripped) return "TRIPPED";
    bool ok = false;
    for (uint32_t l = 0; l < kLanes; ++l) {
      const Cover c = LaneCover(l);
      if (c == Cover::kPending) return "PENDING";
      ok |= c == Cover::kOk;
    }
    return ok ? "ok" : "idle";
  }
  static const char* WhyName(uint32_t w) {
    return w == kHard ? "hard" : w == kSoft ? "soft" : w == kStall ? "stall" : w == kPartial ? "partial" : "none";
  }
  // The coverage line body (GTA4ND "nd-dsys cover ..."): per lane state:execs/sampled/judged/lost/partial/unjudged/
  // peak ms (partial = samples with an incomplete sum, never in judged; the format is the one read by
  // gpu4_dsys_verdict.py RE_LANE), then the guard, and at the end pairs_max=<most pairs one slot held>/ <pool>
  // (appended after lane=, which RE_COVER does not anchor). Returns the snprintf length.
  int FormatCover(char* buf, unsigned long n) const {
    static const char* const kCover[] = {"idle", "PENDING", "ok"};
    int k = std::snprintf(buf, n, "every=%u stall=%llu", every, (unsigned long long)StallLimit(every, lag));
    for (uint32_t l = 0; l < kLanes && k >= 0 && (unsigned long)k < n; ++l) {
      const Lane& x = lane[l];
      k += std::snprintf(buf + k, n - k, " %s=%s:%llu/%llu/%llu/%llu/%llu/%llu/%.2f", LaneName(l),
                         kCover[uint32_t(LaneCover(l))], (unsigned long long)x.execs, (unsigned long long)x.sampled,
                         (unsigned long long)x.judged, (unsigned long long)x.lost, (unsigned long long)x.partial,
                         (unsigned long long)Unjudged(l), x.peak_ns * 1e-6);
    }
    if (k >= 0 && (unsigned long)k < n)
      k += std::snprintf(buf + k, n - k, " not_ready=%llu invalid=%llu guard=%s why=%s lane=%s pairs_max=%u/%u",
                         (unsigned long long)not_ready, (unsigned long long)invalid, Status(), WhyName(why),
                         trip_lane < kLanes ? LaneName(trip_lane) : "-", pairs_max, kMaxPairs);
    return k;
  }
};

}  // namespace quest_dsys
