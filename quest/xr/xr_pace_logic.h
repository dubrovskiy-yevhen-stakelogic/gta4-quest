// The pure part of the lockstep pacer. Only std (+ xr_m29_logic.h for M29Window / M29Percentile); no OpenXR / Vulkan.
// Used by quest/xr/xr_pace.inc (the game-thread gate) and quest/xr/xr_pace_presenter.inc (the XR thread). Host test
// quest/xr/tests/xr_pace_tests.cpp (run_xr_pace_tests.sh), which also drives a deterministic simulation of the whole
// loop (publications, stages, mailbox, AUTO) for the 5.1 oracles.
//
// Times: CLOCK_MONOTONIC ns for the game side (gate, stage feeds, AUTO), XrTime ns for display times (grid,
// targets, mailbox). The two never mix inside one function.
//
//  * PaceConfig / PaceParse: debug.gta4.pace (0 off, 1 AUTO, 2 lockstep), pace_point (0 camera hook, 1 after the
//    title Present), pace_ahead_ms (empty = auto), pace_regrid (0 off, 1 on, 2 count only); PaceParseQueue /
//    PaceQueueWant: debug.gta4.pace_queue (empty = cap 1 while live as before, 0 keep, 1..4 the cap).
//  * PaceLockGate: the 5.1 LOCK gate (pairs 36.0 +- 0.1, repeats <= 0.1/s, hit >= 99 %) of a window.
//  * PaceBasePeriodNs / PaceRoundAheadNs: the base display period (72 Hz) and the view-ahead A, a whole number of PAIR
//    periods (2 base periods), so the 13.9 <-> 27.8 ms runtime switch (AppSW) never changes A.
//  * PaceGrid: which XR frames publish poses for a pair: at half rate every frame, at full rate the frames an even
//    number of base periods after the anchor (the first live frame): the parity is fixed at the gate start and kept
//    across dropped frames; 72 -> 36 does not halve twice, 36 -> 72 keeps the phase (no 3:1).
//  * PaceGateCore: the RDR1 LOCKSTEP decision (FramePacing.h:1051-1058): wait for the next publication, or start at
//    once when one came during this frame (late), or REGRID after >= 2 orphan updates (PaceOrphans: guest presents
//    of the pass interval beyond one); merged / stale / foreign. PaceGateShared: the decide / pass steps with their
//    stats, used by the production gate and the host simulation alike.
//  * PaceRegridFuse: 4 regrids within 1 s -> REGRID off for 3 s.
//  * PaceStageFeed / PaceGpuCost / PaceCost / PaceAuto: the AUTO gate of pace 1 (cost = max of the GPU per pair and
//    each CPU stage's max(EMA, p90 over 2 s); open below T - 2.8 ms, close above T - 1.8 ms or on a miss share above 2 %
//    over 2 s).
//  * PaceAheadAuto: A from the measured chain (pose locate -> XR-1 fence seen) p95, rounded up to whole pairs.
//  * PacePubRing / PaceChooseSlot: the mailbox: the newest ready slot whose target XR frame is not in the future.
//    PaceParseTake / PaceTakePeriodNs: debug.gta4.xr_pace_take, the early rescue of a ready pair; pace-rules: take 6 /
//    7 FIFO (PaceChooseSlotFifo), debug.gta4.xr_pace_half (PaceXrPeriodNs) and debug.gta4.pace_gate_hold
//    (PaceGateShared::WaitDeadlineNs / Finish).
//  * PaceStats / PaceMissRun / PaceAccount / PaceGateStats / PaceFormatLine: the 5 s "xr-pace" line and the AUTO
//    miss events.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "xr_m29_logic.h"  // M29Window, M29Percentile

constexpr int64_t kPaceMsNs = 1000000;
constexpr int64_t kPaceSecNs = 1000000000;
constexpr int64_t kPaceDefaultBaseNs = 13888889;  // 72 Hz

// ------------------------------------------------------------------------------------------------- config --

enum PaceMode : int { kPaceOff = 0, kPaceAuto = 1, kPaceLock = 2 };
enum PacePoint : int { kPacePointCamera = 0, kPacePointTitle = 1 };
enum PaceRegridMode : int { kPaceRegridOff = 0, kPaceRegridOn = 1, kPaceRegridCount = 2 };

struct PaceConfig {
  int mode = kPaceOff;
  int point = kPacePointCamera;
  double ahead_ms = -1.0;  // < 0: auto
  bool ahead_menu = false;  // ahead_ms came from the VR menu (PaceResolveAheadMs), not the prop
  int regrid = kPaceRegridOn;
  int queue = 0;  // debug.gta4.pace_queue (PaceParseQueue): 0 keep (default), 1..4 the cap while live
  bool refused_mode = false, refused_point = false, refused_ahead = false, refused_regrid = false,
       refused_queue = false;
};

// "" / "-1" / "auto" -> -1 (auto); 1..400 ms -> the value; anything else -> -1 and *refused.
inline double PaceParseAheadMs(const char* text, bool* refused) {
  if (refused) *refused = false;
  if (!text || !text[0] || std::strcmp(text, "auto") == 0) return -1.0;
  char* end = nullptr;
  const double v = std::strtod(text, &end);
  if (end == text) {
    if (refused) *refused = true;
    return -1.0;
  }
  if (v < 0.0) return -1.0;  // -1: auto
  if (!(v >= 1.0 && v <= 400.0)) {
    if (refused) *refused = true;
    return -1.0;
  }
  return v;
}

// The view-ahead A while lockstep is live defaults to 5 pairs (138.9 ms at 72 Hz) instead of AUTO. The repeats
// roughly halve; pose-to-show grows by 27-28 ms (one pair). In S AUTO already sits at the 5-pair cap
// (kPaceMaxAheadPairs) ~94 % of the time. The VR menu row GRAPHICS > LOCK PREDICTION: 0 = 139 MS (this default), 1
// = AUTO. debug.gta4.pace_ahead_ms still wins when set: "auto" (or "-1") = AUTO, 1..400 = that A; only the EMPTY
// prop falls back to the menu. Bench AUTO arms must therefore set "auto" explicitly (d1_ab.sh does).
constexpr double kPaceAheadMenuMs = 138.9;
constexpr int kPaceAheadMenuFixed = 0, kPaceAheadMenuAuto = 1;
// The A the pacer uses: the prop when set, else the menu row. *from_menu: the value came from the menu (A source
// "menu" in the xr-pace line, so a bench can tell a menu A from a prop A).
inline double PaceResolveAheadMs(const char* prop, int menu_row, bool* refused, bool* from_menu) {
  if (refused) *refused = false;
  if (from_menu) *from_menu = false;
  if (prop && prop[0]) return PaceParseAheadMs(prop, refused);
  if (menu_row != kPaceAheadMenuFixed) return -1.0;  // AUTO (and any unknown row: the old behaviour)
  if (from_menu) *from_menu = true;
  return kPaceAheadMenuMs;
}

// One digit each; empty = default. A value outside the set is refused (logged by the caller) and the default kept.
inline PaceConfig PaceParse(const char* mode, const char* point, const char* ahead, const char* regrid) {
  PaceConfig c;
  const auto digit = [](const char* t, int lo, int hi, int def, bool* refused) {
    *refused = false;
    if (!t || !t[0]) return def;
    if (t[1] == 0 && t[0] >= char('0' + lo) && t[0] <= char('0' + hi)) return int(t[0] - '0');
    *refused = true;
    return def;
  };
  c.mode = digit(mode, 0, 2, kPaceOff, &c.refused_mode);
  c.point = digit(point, 0, 1, kPacePointCamera, &c.refused_point);
  c.regrid = digit(regrid, 0, 2, kPaceRegridOn, &c.refused_regrid);
  c.ahead_ms = PaceParseAheadMs(ahead, &c.refused_ahead);
  return c;
}
// debug.gta4.pace_queue -- what the pacer does with the renderer's gta4_native_max_queued_frames while live. Read at
// launch and hot (1 Hz, XR thread, after xrEndFrame).
//   "" (unset; the default) 1: today's behaviour (cap 1 while live). Measured (2.): the title's first flush of frame
//                              N+1 then waits for the recorder's FinishPresent of N (End + Submit inline), so title and
//                              recorder run in series and the GPU idles ~21 % (lock 29 fps).
//   "0"                      keep: the pacer never writes the cvar (RDR1's scheme: the full pipeline under lockstep,
//                              the latency covered by the view-ahead A, FramePacing.h:3-10).
//   "1".."4"                 that cap while live (2 = today's free default, written explicitly; 3 = one more frame).
// Anything else: refused (the caller logs it), the default kept. Leaving live always restores the value found.
constexpr int kPaceQueueKeep = 0;
// Default 0 = keep the renderer queue (2) under lockstep. 1 = the old cap 1.
constexpr int kPaceQueueDefault = 0;
inline int PaceParseQueue(const char* text, bool* refused) {
  if (refused) *refused = false;
  if (!text || !text[0]) return kPaceQueueDefault;
  if (text[1] == 0 && text[0] >= '0' && text[0] <= '4') return int(text[0] - '0');
  if (refused) *refused = true;
  return kPaceQueueDefault;
}
// The cap the pacer must hold now: 0 = none (the cvar is the game's: restored when it was held), N = hold N.
inline int PaceQueueWant(int cfg, bool live) { return live && cfg >= 1 && cfg <= 4 ? cfg : 0; }
inline const char* PaceQueueName(int cfg) {
  static const char* const kNames[] = {"keep", "1", "2", "3", "4"};
  return cfg >= 0 && cfg <= 4 ? kNames[cfg] : "?";
}

inline const char* PaceModeName(int mode) {
  return mode == kPaceAuto ? "auto" : mode == kPaceLock ? "lockstep" : "off";
}

// The base display period: 1e9 / refresh rate (xrGetDisplayRefreshRateFB); else the smallest predictedDisplayPeriod
// seen when it is below 20 ms (a full-rate period); else 72 Hz.
inline int64_t PaceBasePeriodNs(double refresh_hz, int64_t min_pdp_seen) {
  if (refresh_hz >= 30.0 && refresh_hz <= 200.0) return int64_t(std::llround(1e9 / refresh_hz));
  if (min_pdp_seen > 0 && min_pdp_seen < 20 * kPaceMsNs) return min_pdp_seen;
  return kPaceDefaultBaseNs;
}

// A as whole pair periods, >= 1 and <= 5 pairs. round_up: ceil (the auto values: A must cover the chain);
// otherwise nearest (a value from the prop). At most 5 pairs (138.9 ms): every pair beyond the chain holds one more
// early slot in the 6-slot ring (the writer overwrites the oldest ready slot but the newest, so held not-yet-due
// pairs would be lost as "notready" repeats), and the pose extrapolation stays below the integrator's 150 ms clamp.
constexpr int kPaceMaxAheadPairs = 5;
inline int64_t PaceRoundAheadNs(int64_t req_ns, int64_t pair_ns, bool round_up) {
  if (pair_ns <= 0) return 0;
  int64_t n = 1;
  if (req_ns > 0) n = round_up ? (req_ns + pair_ns - 1) / pair_ns : (req_ns + pair_ns / 2) / pair_ns;
  n = std::clamp<int64_t>(n, 1, kPaceMaxAheadPairs);
  return n * pair_ns;
}

// --------------------------------------------------------------------------------------------------- grid --

// Grid frames (XrTime of the predicted display time). The parity is FIXED at the gate start (the first live frame is
// the anchor) and kept across dropped XR frames: at full rate a frame is a grid frame when round((pdt - anchor) / base)
// is even, so one dropped XR frame (even a grid one) does not shift the pairs' targets. Half rate (the runtime's
// predictedDisplayPeriod > 1.5 base, or two PDT steps >= 1.5 base in a row: AppSW when the period stays 13.9 ms) makes
// every frame a grid frame and re-anchors there, so 72 -> 36 on the odd phase does not halve twice and 36 -> 72 keeps
// the phase of the last 36 Hz frame (no 3:1). A single long step (a dropped frame) is not half rate. Time going
// backwards (a new session) re-anchors.
struct PaceGrid {
  int64_t anchor = 0;    // PDT of the last grid frame (the parity reference)
  int64_t last_pdt = 0;  // PDT of the previous frame (step detection)
  int long_run = 0;      // PDT steps >= 1.5 base in a row
  bool Step(int64_t pdt, int64_t base_ns, int64_t pdp_ns) {
    const int64_t step = last_pdt && pdt > last_pdt ? pdt - last_pdt : 0;
    last_pdt = pdt;
    long_run = step >= base_ns + base_ns / 2 ? long_run + 1 : 0;
    const bool half = pdp_ns >= base_ns + base_ns / 2 || long_run >= 2;
    if (anchor == 0 || pdt < anchor || half) {
      anchor = pdt;
      return true;
    }
    if (pdt == anchor || base_ns <= 0) return false;
    const int64_t k = (pdt - anchor + base_ns / 2) / base_ns;
    if ((k & 1) != 0) return false;
    anchor = pdt;
    return true;
  }
  void Reset() { *this = PaceGrid{}; }
};

// ------------------------------------------------------------------------------------------------- gate --

enum PaceGateAction : int {
  kPaceGateWait = 0,    // wait for the next publication (up to T + 4 ms), then take its pose
  kPaceGateLate = 1,    // a publication came during this frame: start now with it
  kPaceGateRegrid = 2,  // late, but >= 2 orphan updates since the last pass: wait for the next publication
  kPaceGateMerged = 3,  // a second call of the same thread within 3 ms: the same frame, no wait, the same pose
  kPaceGateStale = 4,   // no publication for > 3 pair periods (XR stalled / not focused): no wait, no paced pose
  kPaceGateForeign = 5, // another thread while the gate's thread is active: no wait, no paced pose
};
inline const char* PaceGateActionName(int a) {
  static const char* const kNames[] = {"wait", "late", "regrid", "merged", "stale", "foreign"};
  return a >= 0 && a <= 5 ? kNames[a] : "?";
}

// The orphan updates of one pass interval: guest presents since the last pass beyond one. Every guest frame presents
// once; a frame that ran without the gate (it never reached the paced camera: another camera, a stale / foreign call)
// is one more present in the interval. Per interval (not a running total of per-present deltas), so the pipelining
// jitter of the title's presents against the update's passes (1 +- 1 per interval) neither accumulates nor reaches 2;
// merged second calls of the hook commit but do not present, so they are no orphans.
inline uint64_t PaceOrphans(uint64_t presents, uint64_t present_mark) {
  return presents > present_mark + 1 ? presents - present_mark - 1 : 0;
}

// One per gate point (update thread / title thread). The caller holds the pace mutex around Decide and Passed.
struct PaceGateCore {
  static constexpr int64_t kMergeNs = 3 * kPaceMsNs;
  // re-entry (consumed reset: publications from before are not a late frame) only on a new live epoch (Reset), on
  // stale, or after a pause longer than 1 s -- not after a slow frame (RDR1 tightWas = the previous frame went
  // through the gate). A 60 ms hitch starts late with the publication that came during it instead of waiting one more
  // pair. The same window decides "another thread while the gate's thread is active" (foreign).
  static constexpr int64_t kReentryNs = kPaceSecNs;
  uint64_t consumed = 0;      // the publication seq this gate last passed with (0: re-entry, wait for the next)
  bool was = false;           // passed before (and not reset by stale / leaving live)
  int64_t last_pass = 0;      // CLOCK_MONOTONIC of the last pass
  int tid = 0;                // the thread that passes
  uint64_t present_mark = 0;  // guest presents at the last pass

  // seq / pub_ns: the latest publication (0 = none yet). presents: the running count of guest presents.
  // *regrid_event: a REGRID condition was met (counted also in mode 2 = count only, which then returns late).
  PaceGateAction Decide(uint64_t seq, int64_t pub_ns, int64_t now, int thread, uint64_t presents, int regrid_mode,
                        bool fuse_quiet, int64_t t_pair, bool* regrid_event, uint64_t* orphans_out = nullptr) {
    if (regrid_event) *regrid_event = false;
    if (orphans_out) *orphans_out = 0;
    if (pub_ns == 0 || seq == 0 || now - pub_ns > 3 * t_pair) {
      was = false;
      consumed = 0;
      return kPaceGateStale;
    }
    const bool recent = was && now >= last_pass && now - last_pass <= kReentryNs;
    if (recent && thread != tid) return kPaceGateForeign;
    if (recent && now - last_pass < kMergeNs) return kPaceGateMerged;
    if (!recent) consumed = 0;
    if (consumed != 0 && seq != consumed) {
      const uint64_t orphans = PaceOrphans(presents, present_mark);
      if (orphans_out) *orphans_out = orphans;
      if (regrid_mode != kPaceRegridOff && orphans >= 2 && orphans <= 8 && !fuse_quiet) {
        if (regrid_event) *regrid_event = true;
        if (regrid_mode == kPaceRegridOn) return kPaceGateRegrid;
      }
      return kPaceGateLate;
    }
    return kPaceGateWait;
  }
  void Passed(uint64_t seq, int64_t now, int thread, uint64_t presents) {
    consumed = seq;
    was = true;
    last_pass = now;
    tid = thread;
    present_mark = presents;
  }
  void Reset() { *this = PaceGateCore{}; }
};

// 4 regrids within 1 s -> quiet (no regrid) for 3 s (FramePacing.h:1060-1062).
struct PaceRegridFuse {
  int64_t recent[4] = {};
  uint32_t next = 0;
  int64_t quiet_until = 0;
  bool Quiet(int64_t now) const { return now < quiet_until; }
  // A regrid at `now`; true when the fuse trips.
  bool Note(int64_t now) {
    recent[next & 3u] = now;
    ++next;
    const int64_t oldest = recent[next & 3u];
    if (oldest && now - oldest < kPaceSecNs) {
      quiet_until = now + 3 * kPaceSecNs;
      std::memset(recent, 0, sizeof(recent));
      return true;
    }
    return false;
  }
};

// ------------------------------------------------------------------------------------------------- AUTO --

// One CPU stage's frame costs (ms): a ring of the last kN samples with their time and an EMA (1/16).
struct PaceStageFeed {
  static constexpr uint32_t kN = 128;
  int64_t t[kN] = {};
  float ms[kN] = {};
  uint32_t count = 0;  // all samples (ring index = count % kN)
  double ema = 0.0;
  void Add(int64_t now, double sample_ms) {
    if (!(sample_ms >= 0.0) || sample_ms > 1000.0) return;
    t[count % kN] = now;
    ms[count % kN] = float(sample_ms);
    ema = count == 0 ? sample_ms : ema + (sample_ms - ema) / 16.0;
    ++count;
  }
  // max(EMA, p90 of the samples of the last 2 s) when there are >= 8 of them, else the EMA; *n = that sample count.
  double Cost(int64_t now, uint32_t* n) const {
    float v[kN];
    uint32_t k = 0;
    const uint32_t have = std::min(count, kN);
    for (uint32_t i = 0; i < have; ++i)
      if (t[i] && now - t[i] <= 2 * kPaceSecNs && t[i] <= now) v[k++] = ms[i];
    if (n) *n = k;
    if (k < 8) return ema;
    const uint32_t rank = uint32_t((uint64_t(k) * 90 + 99) / 100);
    std::nth_element(v, v + (rank - 1), v + k);
    return std::max(ema, double(v[rank - 1]));
  }
};

// GPU per pair = kgsl busy fraction x (wall / new pairs) over the last ~1 s (4 samples of 250 ms), EMA 1/2.
// busy x interval contains the XR-1 / XR-2 copies and the compositor (all GPU work of the frame interval). A sample
// without a new pair (loading, a stall) is skipped: it would put the wall of an empty window on the next pairs (the
// simulation's start-up: the first sample said ~80 ms per pair and the EMA held the gate closed for 5 s).
struct PaceGpuCost {
  double wall_ms[4] = {}, pairs[4] = {};
  uint32_t n = 0;
  double ema = 0.0;
  bool have = false;
  void Add(double busy_fraction, double wall, uint32_t new_pairs) {
    if (!(busy_fraction >= 0.0) || busy_fraction > 1.0 || !(wall > 0.0) || new_pairs == 0) return;
    wall_ms[n & 3u] = wall;
    pairs[n & 3u] = double(new_pairs);
    ++n;
    double w = 0.0, p = 0.0;
    for (int i = 0; i < 4; ++i) {
      w += wall_ms[i];
      p += pairs[i];
    }
    const double v = busy_fraction * w / p;
    ema = have ? ema + (v - ema) / 2.0 : v;
    have = true;
  }
};

enum PaceCostBy : int { kPaceByGpu = 0, kPaceByUpdate = 1, kPaceByTitle = 2, kPaceByRecorder = 3 };
inline const char* PaceCostByName(int by) {
  static const char* const kNames[] = {"gpu", "upd", "title", "rec"};
  return by >= 0 && by <= 3 ? kNames[by] : "?";
}
struct PaceCost {
  double part[4] = {};    // gpu, update, title, recorder (ms)
  uint32_t n[4] = {};     // samples behind each (gpu: 1 when it has a value)
  double max = 0.0;
  int by = kPaceByGpu;
  bool Complete() const { return n[0] >= 1 && n[1] >= 8 && n[2] >= 8 && n[3] >= 8; }
};
inline PaceCost PaceMakeCost(const PaceGpuCost& gpu, const PaceStageFeed& upd, const PaceStageFeed& title,
                             const PaceStageFeed& rec, int64_t now) {
  PaceCost c;
  c.part[0] = gpu.have ? gpu.ema : 0.0;
  c.n[0] = gpu.have ? 1u : 0u;
  c.part[1] = upd.Cost(now, &c.n[1]);
  c.part[2] = title.Cost(now, &c.n[2]);
  c.part[3] = rec.Cost(now, &c.n[3]);
  c.max = c.part[0];
  c.by = kPaceByGpu;
  for (int i = 1; i < 4; ++i)
    if (c.part[i] > c.max) {
      c.max = c.part[i];
      c.by = i;
    }
  return c;
}

enum PaceWhy : int {
  kPaceWhyNone = 0,
  kPaceWhyCost = 1,     // AUTO closed by the cost
  kPaceWhyLate = 2,     // AUTO closed by the miss share
  kPaceWhyStale = 3,    // (gate) publications stopped
  kPaceWhySession = 4,  // session not FOCUSED / !shouldRender / failed
  kPaceWhyG3 = 5,       // G3 mode 2 (refused)
  kPaceWhySwOff = 6,    // vr-sw-live: the VR menu SPACEWARP row is OFF now (the lock came from the row)
  kPaceWhyCount = 7,
};
inline const char* PaceWhyName(int w) {
  static const char* const kNames[] = {"-", "cost", "late", "stale", "session", "g3", "sw-off"};
  return w >= 0 && w < kPaceWhyCount ? kNames[w] : "?";
}

// The AUTO gate (pace 1). Step() once per XR frame with the latest cost; NoteGrid() for every grid frame PaceAccount
// counted while live (miss = the first frame of a run of frames that did not show their own pair on time, or a frame
// of a run longer than PaceMissRun::kFree: one hiccup is one miss).
struct PaceAuto {
  static constexpr int64_t kOpenMarginNs = 2800000;   // open below T - 2.8 ms
  static constexpr int64_t kCloseMarginNs = 1800000;  // close above T - 1.8 ms
  static constexpr int64_t kDwellNs = kPaceSecNs;     // at most one state change per second
  static constexpr int64_t kHoldNs = 2 * kPaceSecNs;  // closed by the miss share: closed for 2 s
  static constexpr int64_t kWindowNs = 2 * kPaceSecNs;
  static constexpr uint32_t kMinGrid = 18;
  static constexpr double kMaxMissShare = 0.02;
  static constexpr uint32_t kRing = 256;
  bool open = false;
  int64_t last_change = 0, hold_until = 0;
  uint32_t opens = 0, closes = 0;
  int last_close = kPaceWhyNone;
  int64_t ev_t[kRing] = {};
  bool ev_miss[kRing] = {};
  uint32_t ev_n = 0;

  void NoteGrid(int64_t now, bool miss) {
    ev_t[ev_n % kRing] = now;
    ev_miss[ev_n % kRing] = miss;
    ++ev_n;
  }
  double MissShare(int64_t now, uint32_t* count) const {
    uint32_t c = 0, m = 0;
    const uint32_t have = std::min(ev_n, kRing);
    for (uint32_t i = 0; i < have; ++i)
      if (ev_t[i] && ev_t[i] <= now && now - ev_t[i] <= kWindowNs) {
        ++c;
        m += ev_miss[i] ? 1u : 0u;
      }
    if (count) *count = c;
    return c ? double(m) / double(c) : 0.0;
  }
  void ClearEvents() {
    ev_n = 0;
    std::memset(ev_t, 0, sizeof(ev_t));
  }
  // Returns true when the state changed.
  bool Step(int64_t now, const PaceCost& cost, int64_t t_pair_ns) {
    if (last_change && now - last_change < kDwellNs) return false;
    const double t_ms = double(t_pair_ns) * 1e-6;
    if (open) {
      uint32_t n = 0;
      const double share = MissShare(now, &n);
      int why = kPaceWhyNone;
      if (n >= kMinGrid && share > kMaxMissShare) {
        why = kPaceWhyLate;
        hold_until = now + kHoldNs;
      } else if (cost.max > t_ms - double(kCloseMarginNs) * 1e-6) {
        why = kPaceWhyCost;
      }
      if (why == kPaceWhyNone) return false;
      open = false;
      last_close = why;
      ++closes;
      last_change = now;
      return true;
    }
    if (now < hold_until) return false;
    if (!cost.Complete() || !(cost.max < t_ms - double(kOpenMarginNs) * 1e-6)) return false;
    open = true;
    ++opens;
    last_change = now;
    ClearEvents();
    return true;
  }
};

// A from the chain "pose locate -> XR-1 fence seen" (ms) of the shown pairs: p95 of a 5 s window (>= 30 samples)
// rounded UP to whole pairs; at most one pair up or down per window; down only when p95 < A - pair - 1 ms in two
// windows in a row.
// D1 [CHG 3,10]: round_up false = the submit-chain A (locate -> XR-1 SUBMIT p95 + the GPU allowance) rounded to the
// NEAREST pair (min 1); down when the nearest pair is below A in two windows in a row. round_up true (default) = the
// rule above exactly.
struct PaceAheadAuto {
  static constexpr uint32_t kMinSamples = 30;
  M29Window chain;
  int64_t a_ns = 0;  // 0: no value yet
  int down_votes = 0;
  bool shot_vote = false;
  // In a car, a single busy block can push one submit window
  // above 4.5 pairs. A lead change itself puts the next pair ahead
  // of the current rescue deadline. Confirm this last step only.
  bool pending_fifth = false;
  bool pending_fourth = false;
  double last_p95 = 0.0;
  bool round_up = true;
  void Add(double ms) {
    if (ms > 0.0 && ms < 2000.0) chain.Add(ms);
  }
  // The A to start with: the current window's p95 when it has enough samples, else `lead_ns` (the pose integrator's
  // lead at that moment), both rounded up; an existing value is kept.
  int64_t Seed(int64_t lead_ns, int64_t pair_ns) {
    if (a_ns) return a_ns;
    if (chain.kept >= kMinSamples) {
      M29Window copy = chain;
      last_p95 = M29Percentile(copy, 95);
      a_ns = PaceRoundAheadNs(int64_t(last_p95 * 1e6), pair_ns, round_up);
    } else {
      a_ns = PaceRoundAheadNs(lead_ns, pair_ns, round_up);
    }
    return a_ns;
  }
  // Every 5 s: returns true when A changed. Resets the window.
  bool Window(int64_t pair_ns, bool driving = false, bool supplied = false, bool scripted = false,
              bool guided_ready = false) {
    const bool car = driving && !round_up && pair_ns > 0;
    const bool shot = scripted && !round_up && pair_ns > 0 && a_ns == pair_ns * 3;
    // Do not inherit an ordinary vote from before the shot or across a partial window.
    if (shot && (!shot_vote || chain.kept < kMinSamples)) down_votes = 0;
    shot_vote = false;
    const bool confirm = (car || (guided_ready && !round_up && pair_ns > 0)) && a_ns == pair_ns * 4;
    const bool fourth = car && supplied && a_ns == pair_ns * 3;
    const bool previous = pending_fifth, voted_fourth = pending_fourth;
    pending_fifth = pending_fourth = false;
    bool changed = false;
    if (chain.kept >= kMinSamples && pair_ns > 0) {
      last_p95 = M29Percentile(chain, 95);
      const int64_t want = PaceRoundAheadNs(int64_t(last_p95 * 1e6), pair_ns, round_up);
      if (a_ns == 0) {
        a_ns = want;
        changed = true;
        down_votes = 0;
      } else if (fourth && want == pair_ns*4 && !voted_fourth) {
        // A single expensive block can leave a fourth pair latched
        // for the rest of the trip. Only defer a one-step request
        // after a full, supplied window. Never wait on a shortage.
        pending_fourth = true;
        down_votes = 0;
      } else if (want > a_ns && confirm && !previous) {
        pending_fifth = true;
        down_votes = 0;
      } else if (want > a_ns) {
        a_ns = std::min<int64_t>(a_ns + pair_ns, int64_t(kPaceMaxAheadPairs) * pair_ns);
        changed = true;
        down_votes = 0;
      } else if (shot && want < a_ns &&
                 (!supplied || last_p95 >= double(2 * pair_ns - kPaceMsNs) * 1e-6)) {
        // Rounding to nearest can turn 66 ms into a 55.6 ms horizon.
        // In a moving shot require two supplied windows that actually
        // fit the shorter horizon, with the usual 1 ms margin.
        down_votes = 0;
      } else if (driving && !round_up && a_ns == pair_ns * 3 && want < a_ns) {
        // A short low-cost approach to a junction should not step
        // down to two pairs. Never force a step up on a quiet road.
        down_votes = 0;
      } else if ((round_up ? last_p95 < double(a_ns - pair_ns - kPaceMsNs) * 1e-6 : want < a_ns) && a_ns > pair_ns) {
        if (++down_votes >= 2) {
          a_ns -= pair_ns;
          changed = true;
          down_votes = 0;
        }
      } else {
        down_votes = 0;
      }
    }
    shot_vote = shot && down_votes > 0;
    chain.Reset();
    return changed;
  }
};

// The view-ahead A's source across HOT D1 toggles (the presenter keeps the state: xr_pace_presenter.inc pace_a_src_ /
// pace_ahead_ns_ / pace_st_.a_changes, today's AUTO pace_ahead_auto_ and D1's submit-chain AUTO dl_ahead_ (round_up
// false); these are its pure rules, host-tested in xr_dl_tests.cpp).
//  * D1 owns A while it is on (dl_a = DlASubmit()): today's AUTO neither samples (PaceAChainSample) nor windows
//    (PaceAWindow) then, so no chain of the D1 era ever reaches it.
//  * Every DlASubmit() edge (a hot mode change, D1 off for the session, the session's setup / teardown): PaceADlEdge.
//    Both AUTO windows lose their partial samples (they straddle the edge); an edge to ON restarts the submit-chain
//    AUTO (no A carried from a previous D1 start: per-start ABBA arms stay independent); with the prop unset (AUTO) the
//    source drops to "lead" and A is re-derived at once (PaceWantedA): src 3 seeded from the lead (= today's live A) on
//    ON, today's AUTO (its pre-D1 value) on OFF; ++a_changes while live. A prop A (>= 0) is untouched by an edge.
//  * The A prop and the latch prop are read at 1 Hz by different hooks, so a per-start switch may see them in either
//    order; both orders end in the same A and source (xr_dl_tests TestAheadAbba).
inline int64_t PaceWantedA(double prop_ms, bool dl_a, PaceAheadAuto& today, PaceAheadAuto& submit, int64_t lead_ns,
                           int64_t pair_ns, int* src, bool from_menu = false) {
  if (prop_ms >= 0.0) {
    *src = from_menu ? 4 : 0;  // 4: the VR menu's fixed A (PaceResolveAheadMs)
    return PaceRoundAheadNs(int64_t(prop_ms * 1e6), pair_ns, false);
  }
  if (dl_a) {
    *src = 3;
    return submit.Seed(lead_ns, pair_ns);
  }
  const bool from_chain = today.a_ns != 0 || today.chain.kept >= PaceAheadAuto::kMinSamples;
  const int64_t a = today.Seed(lead_ns, pair_ns);
  if (*src != 1) *src = from_chain ? 1 : 2;
  return a;
}
// M29AfterImages' chain samples: today's "locate -> XR-1 fence seen" (skipped while D1 owns A).
inline void PaceAChainSample(bool dl_a, PaceAheadAuto& today, double chain_ms) {
  if (!dl_a) today.Add(chain_ms);
}
// PaceReport's 5 s window of the AUTO that owns A. The source label follows a FULL window too (>= kMinSamples), not
// only a changed value: a seed that the chain then confirms (Window() false: same value) is the chain's A ("auto" /
// "submit"), no longer "lead" for the rest of the session (the per-start proof of d1_summary.py reads the label).
inline void PaceAWindow(bool live, double prop_ms, bool dl_a, PaceAheadAuto& today, PaceAheadAuto& submit,
                        int64_t pair_ns, int* src, int64_t* ahead_ns, uint32_t* changes, bool driving = false,
                        bool supplied = false, bool scripted = false, bool guided_ready = false) {
  PaceAheadAuto& own = dl_a ? submit : today;
  const bool full = own.chain.kept >= PaceAheadAuto::kMinSamples && pair_ns > 0;
  const bool auto_submit = dl_a && live && prop_ms < 0;
  const bool changed = own.Window(pair_ns, driving && auto_submit, supplied, scripted && auto_submit,
                                  guided_ready && auto_submit);
  if (prop_ms >= 0.0 || !(changed || full)) return;
  *src = dl_a ? 3 : 1;
  if (live && own.a_ns != *ahead_ns) {
    *ahead_ns = own.a_ns;
    ++*changes;
  }
}
// A DlASubmit() edge (dl_a: the new state). true: A was re-derived (prop unset).
inline bool PaceADlEdge(bool pace_on, bool live, double prop_ms, bool dl_a, PaceAheadAuto& today,
                        PaceAheadAuto& submit, int64_t lead_ns, int64_t pair_ns, int* src, int64_t* ahead_ns,
                        uint32_t* changes) {
  today.chain.Reset();
  if (dl_a) {
    submit = PaceAheadAuto{};
    submit.round_up = false;
  } else {
    submit.chain.Reset();
  }
  if (!pace_on || prop_ms >= 0.0) return false;
  *src = 2;
  const int64_t a = PaceWantedA(prop_ms, dl_a, today, submit, lead_ns, pair_ns, src);
  if (live) {
    *ahead_ns = a;
    ++*changes;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------- mailbox --

// The serials of the grid publications (XR thread only): a slot whose pose has one of them is "paced". The serial
// advances every XR frame, so the ring must outlive the slowest in-flight pair: 1024 serials = 14 s at 72 Hz (64 was
// 0.9 s: a pair held through a stall came back "unpaced" and was shown off-grid).
struct PacePubRing {
  static constexpr uint32_t kN = 1024;
  uint32_t serial[kN] = {};
  int64_t target[kN] = {};
  void Add(uint32_t s, int64_t t) {
    if (!s) return;
    serial[s % kN] = s;
    target[s % kN] = t;
  }
  bool Has(uint32_t s) const { return s && serial[s % kN] == s; }
  void Clear() {
    std::memset(serial, 0, sizeof(serial));
    std::memset(target, 0, sizeof(target));
  }
};

struct PaceSlotView {
  int state = 0;  // the ring's SlotState
  uint64_t serial = 0;
  bool paced = false;
  int64_t target = 0;  // XrTime the pose was located for (PDT of the publication + A)
  // xr_dl_logic.h DlEligible: XR-1 submitted, not finished, the XR-2 may wait it on the GPU: a candidate like a
  // ready slot (never set with debug.gta4.xr_latch_submit unset / 0: the rules below are today's).
  bool inflight = false;
};
struct PaceTake {
  int index = -1;
  bool paced = false, late = false;
  int64_t target = 0;
  int late_frames = 0;         // round((pdt - target) / p_xr) when late
  uint32_t dropped = 0;        // older ready paced slots skipped (never shown)
  uint32_t early_held = 0;     // ready paced slots whose target is a later XR frame (not shown: a rescued one is not)
  uint32_t off_grid_held = 0;  // ready paced slots held because this is not a grid frame (72 Hz)
  // Diagnostics and the early rescue of debug.gta4.xr_pace_take (PaceChooseSlot). ready_newer: every kReady slot
  // newer than the shown one, whatever the rule did with it (0 on a repeat = nothing was ready; > 0 = a ready pair
  // was refused).
  uint32_t ready_newer = 0;
  bool rescued = false;        // take mode >= 1: no eligible slot, the oldest early ready one shown instead
  int64_t rescue_early_ns = 0; // its target - pdt (> 0: shown that much before its target)
  // In-flight candidates newer than the shown one (PaceSlotView::inflight), and whether the taken slot was one
  // (its XR-2 waits xr1_tl). 0 / false without D1.
  uint32_t inflight_newer = 0;
  bool inflight = false;
  // Pace-rules (a) (debug.gta4.xr_pace_take 6 / 7, PaceChooseSlotFifo): fifo = a PACED slot was taken by the FIFO
  // rule; fifo_older = it is older than the newest eligible paced one (a pick today's newest rule would not make);
  // fifo_skip = the backlog rule (newest - oldest >= 2) jumped to newest - 1 / newest. 0 / false otherwise.
  bool fifo = false;
  uint32_t fifo_older = 0, fifo_skip = 0;
  // Pace-rules (c) (debug.gta4.pace_gate_hold 1, CRITIC item 2): ready UNPACED slots held because this is not a
  // grid frame (an expired hold's frame is unpaced: under lockstep it waits for the grid like a paced one). 0 with
  // the hold unset.
  uint32_t unpaced_held = 0;
};

// design notes 2.5-2.8, 5.A.2-3; design notes: debug.gta4.xr_pace_take, the take rule of the
// lockstep mailbox. Measured (12 447 live lock windows): at full game rate repeats ~= dropped (3.4-3.8/s) with xr2busy
// 0, and >= 37 % of the repeats (63 % in the low-lead windows) had a ready NEWER pair refused as "early": every PDT
// step that is off the 27.78 ms grid by more than half a period costs one repeat + one dropped ready pair. RDR1
// (StereoMailbox.cpp :570-660) has no exact-target refusal: with AppSW on it shows the finished pair.
//   "" / "0" (default)  today exactly: eligible = target < pdt + p_xr / 2, p_xr = max(predictedDisplayPeriod,
//                       PDT step).
//   "1"  early rescue: on a grid frame with NO eligible slot, the OLDEST ready paced slot whose target is early by less
//        than one period beyond the eligibility edge (target < pdt + p_xr * 3 / 2) is shown instead of repeating.
//   "2"  the rescue of 1 + p_xr from the runtime's nominal period (PaceTakePeriodNs), not from the irregular PDT step.
//   "5" D1 [ADD 3] "newest" (RDR1 StereoMailbox.cpp:569-588 with the in-flight latch): on a grid frame the NEWEST
//        candidate (ready, or in flight with debug.gta4.xr_latch_submit) newer than the shown one, with NO target rule;
//        off-grid frames hold paced candidates (unpaced ones are taken as by every mode); never older than the shown
//        one. Without D1 it is the newest READY pair on the grid.
//   "3" / "4"  as 1 / 2 with the near window: only a pair early by less than HALF a period beyond the edge
//        (target < pdt + p_xr) is rescued. The host simulation (xr_pace_tests.cpp) shows why both exist: the 1.5-period
//        window also takes a pair that is exactly one frame early, and once one is shown the following ready pairs stay
//        one frame early (FIFO-like, RDR1's behaviour); the near window only absorbs a phase shift (a pair half a
//        period off the grid) and falls back on target by itself.
//   "6" pace-rules (a) "fifo" (RDR1 StereoMailbox.cpp:646-656, its kReady-only path debug.rdrvr.latchfifo, which runs
//        only when !inflight): on a grid frame the OLDEST ready paced slot newer than the shown one, NO target rule;
//        when newest - oldest >= 2 (ring serials) newest - 1 if it is a candidate, else newest (the skipped ones are
//        dropped). In-flight candidates (D1) are never taken. Off-grid frames hold paced slots; unpaced slots follow
//        today's rule (the newest unpaced one is taken when it is newer than the FIFO pick). p_xr from PaceTakePeriodNs
//        as 2 / 4.
//   "7"  "fifo+cap": as 6, but a paced slot early by more than one frame (target >= pdt + p_xr + p_xr / 2) is held.
//   "8" Q3S "inorder" (PaceChooseSlotInOrder): the oldest ready paced pair whose target is inside (pdt - 1.5 p_xr, pdt
//        + 1.5 p_xr); a pair is dropped only when it is staler than that and a newer one can be shown. Unlike 6 it
//        keeps the target rule (a pair early by 1.5 periods or more waits), so the pacer's lead A stays a buffer of
//        ready pairs; unlike 0..4 it never shows a newer pair over an older ready one.
// Anything else: refused (the caller logs it), 0 kept. Latency trade: a rescued pair is shown up to one period before
// its target; it carries its own pose (located for the target), so AppSW / the compositor reproject it to the shown
// time (at most one pair period of pose error, gap 7.5; RDR1 ships the same with its FIFO latch).
enum PaceTakeMode : int {
  kPaceTakeExact = 0,
  kPaceTakeRescue = 1,
  kPaceTakeRescuePdp = 2,
  kPaceTakeNear = 3,
  kPaceTakeNearPdp = 4,
  kPaceTakeNewest = 5,
  kPaceTakeFifo = 6,     // Pace-rules (a)
  kPaceTakeFifoCap = 7,  // Pace-rules (a)
  // Q3S "inorder" (PaceChooseSlotInOrder): the pairs in the order they were made, inside a window of +-1.5 pair
  // periods around the target. Measured on the 3S: of the 37..70 repeated ticks a minute only 2..13 had no pair made
  // for them; every other repeat came with a READY pair thrown away (the exact rule shows the NEWEST eligible pair,
  // so one PDT step off the grid by half a period costs a repeat plus a dropped pair, and the PDT step of the runtime
  // wanders: 22..34 ms around 27.78).
  kPaceTakeInOrder = 8,
};
inline int PaceParseTake(const char* text, bool* refused) {
  if (refused) *refused = false;
  if (!text || !text[0]) return kPaceTakeExact;
  if (text[1] == 0 && text[0] >= '0' && text[0] <= '8') return int(text[0] - '0');
  if (refused) *refused = true;
  return kPaceTakeExact;
}
inline const char* PaceTakeName(int mode) {
  static const char* const kNames[] = {"exact", "rescue", "rescue+pdp", "near", "near+pdp", "newest", "fifo",
                                       "fifo+cap", "inorder"};
  return mode >= 0 && mode <= 8 ? kNames[mode] : "?";
}
// The rescue modes (1..4): modes 5..7 have no exact target rule, so nothing to rescue.
inline bool PaceTakeRescues(int mode) { return mode >= kPaceTakeRescue && mode <= kPaceTakeNearPdp; }
// The FIFO modes (6 / 7; PaceChooseSlotFifo).
inline bool PaceTakeFifo(int mode) { return mode == kPaceTakeFifo || mode == kPaceTakeFifoCap; }
// p_xr from PaceTakePeriodNs (modes 2 / 4 / 6 / 7) instead of max(predictedDisplayPeriod, PDT step).
inline bool PaceTakeUsesPdp(int mode) {
  return mode == kPaceTakeRescuePdp || mode == kPaceTakeNearPdp || PaceTakeFifo(mode) || mode == kPaceTakeInOrder;
}
// The modes that never take an in-flight (D1) candidate: FIFO (RDR1's FIFO runs only when !inflight) and inorder.
inline bool PaceTakeReadyOnly(int mode) { return PaceTakeFifo(mode) || mode == kPaceTakeInOrder; }
// Pace-rules (b) / (c): debug.gta4.xr_pace_half (1 = p_xr from PaceTakePeriodNs in EVERY take mode: "take 0 + half"
// is the exact rule with the nominal period) and debug.gta4.pace_gate_hold (1 = the gate waits up to the stale limit
// instead of passing with the old pose at T + 4 ms). One digit: "" / "0" = off (today), "1" = on; anything else
// refused (the caller logs it), 0 kept.
inline int PaceParseOnOff(const char* text, bool* refused) {
  if (refused) *refused = false;
  if (!text || !text[0]) return 0;
  if (text[1] == 0 && (text[0] == '0' || text[0] == '1')) return int(text[0] - '0');
  if (refused) *refused = true;
  return 0;
}
// The rescue window's end (exclusive) for XR frame pdt; pdt itself (= no rescue: every early target is >= pdt + half)
// for mode 0 / unknown modes.
inline int64_t PaceTakeRescueEnd(int mode, int64_t pdt, int64_t p_xr) {
  if (mode == kPaceTakeRescue || mode == kPaceTakeRescuePdp) return pdt + p_xr + p_xr / 2;
  if (mode == kPaceTakeNear || mode == kPaceTakeNearPdp) return pdt + p_xr;
  return pdt;
}
// Take modes 2 / 4's period: the runtime's predictedDisplayPeriod, not max(it, this frame's PDT step) (gap 5.A.3: after
// a 41.7 ms step the half window is 20.8 ms and the NEXT frame's pair becomes eligible, the due one is dropped).
// Floor: the EMA of the PDT step rounded to whole base periods (1..2), so a runtime that keeps reporting 13.9 ms at
// half rate (AppSW; the PaceGrid two-long-steps case) still gets the 27.8 ms pair period; one odd step moves the EMA
// (1/8) by at most 1.7 ms and does not change the rounding; a stall in the EMA is clamped to the pair period (AppSW
// half rate is the longest nominal period). 0 / missing inputs fall back to the base period.
inline int64_t PaceTakePeriodNs(int64_t pdp_ns, int64_t base_ns, double interval_ema_ns) {
  int64_t p = pdp_ns > 0 ? pdp_ns : 0;
  if (base_ns > 0 && interval_ema_ns > 0.0) {
    const int64_t n = std::clamp<int64_t>(int64_t(std::llround(interval_ema_ns / double(base_ns))), 1, 2);
    p = std::max(p, n * base_ns);
  }
  return p > 0 ? p : (base_ns > 0 ? base_ns : kPaceDefaultBaseNs);
}
// The presenter's take / hit period of one XR frame (xr_pace_presenter.inc PaceBeforePublish; factored for the host
// tests, the same arithmetic): max(predictedDisplayPeriod, this frame's PDT step when 0 < step < 200 ms), the base
// period when that is 0; PaceTakePeriodNs instead for the pdp take modes (2 / 4 / 6 / 7) or with `half` 1
// (debug.gta4.xr_pace_half, pace-rules (b)). half 0 = the rule before it exactly.
inline int64_t PaceXrPeriodNs(int64_t pdp_ns, int64_t step_ns, int64_t base_ns, double interval_ema_ns, int take_mode,
                              int half) {
  int64_t p = std::max<int64_t>(pdp_ns, step_ns > 0 && step_ns < 200 * kPaceMsNs ? step_ns : 0);
  if (p <= 0) p = base_ns;
  if (PaceTakeUsesPdp(take_mode) || half == 1) p = PaceTakePeriodNs(pdp_ns, base_ns, interval_ema_ns);
  return p;
}

// Pace-rules (a): take modes 6 / 7 (see PaceTakeMode). Candidates are kReady slots newer than min_serial only (an
// in-flight one is counted in inflight_newer, never taken: RDR1's FIFO runs only when !inflight). Grid frame: the
// eligible paced set E = the ready paced candidates (mode 7: minus those with target >= pdt + p_xr + p_xr / 2,
// early_held); the pick is E's oldest, or when newest(E) - oldest(E) >= 2 the member with serial newest - 1, else
// newest(E) (fifo_skip); the newest ready unpaced candidate wins when it is newer (today's newest-eligible rule for
// unpaced slots). dropped = E's members older than the pick (never shown). Off-grid frames: paced candidates are held
// (off_grid_held), unpaced ones as today (hold_unpaced: held too, unpaced_held). late / late_frames as today.
inline int PaceChooseSlotFifo(const PaceSlotView* v, int n, uint64_t min_serial, int64_t pdt, int64_t p_xr,
                              PaceTake* out, int ready_state, bool grid_frame, int take_mode, bool hold_unpaced) {
  PaceTake t;
  const int64_t half = p_xr / 2;
  const bool cap = take_mode == kPaceTakeFifoCap;
  const auto elig = [&](const PaceSlotView& x) {  // a member of E (grid frames only)
    return x.state == ready_state && x.serial > min_serial && x.paced && grid_frame &&
           !(cap && x.target >= pdt + p_xr + half);
  };
  int oldest = -1, newest = -1, unp = -1;
  for (int i = 0; i < n; ++i) {
    if (v[i].serial <= min_serial) continue;
    if (v[i].state != ready_state) {
      if (v[i].inflight) ++t.inflight_newer;
      continue;
    }
    ++t.ready_newer;
    if (!v[i].paced) {
      if (!grid_frame && hold_unpaced) {
        ++t.unpaced_held;
        continue;
      }
      if (unp < 0 || v[i].serial > v[unp].serial) unp = i;
      continue;
    }
    if (!grid_frame) {
      ++t.off_grid_held;
      continue;
    }
    if (!elig(v[i])) {
      ++t.early_held;
      continue;
    }
    if (oldest < 0 || v[i].serial < v[oldest].serial) oldest = i;
    if (newest < 0 || v[i].serial > v[newest].serial) newest = i;
  }
  int pick = oldest;
  if (oldest >= 0 && v[newest].serial - v[oldest].serial >= 2) {
    pick = newest;
    for (int i = 0; i < n; ++i)
      if (elig(v[i]) && v[i].serial + 1 == v[newest].serial) pick = i;
    t.fifo_skip = 1;
  }
  if (unp >= 0 && (pick < 0 || v[unp].serial > v[pick].serial)) pick = unp;
  t.index = pick;
  if (pick >= 0) {
    const PaceSlotView& s = v[pick];
    t.paced = s.paced;
    t.target = s.target;
    if (s.paced) {
      t.fifo = true;
      t.fifo_older = s.serial < v[newest].serial ? 1u : 0u;
      if (s.target < pdt - half) {
        t.late = true;
        t.late_frames = p_xr > 0 ? int((pdt - s.target + half) / p_xr) : 1;
      }
    } else {
      t.fifo_skip = 0;
    }
    for (int i = 0; i < n; ++i)
      if (i != pick && elig(v[i]) && v[i].serial < s.serial) ++t.dropped;
  } else {
    t.fifo_skip = 0;
  }
  if (out) *out = t;
  return t.index;
}

// Q3S: take mode 8 "inorder" (see PaceTakeMode). Candidates are kReady slots newer than min_serial only (an in-flight
// one is counted, never taken). Grid frame: the paced candidates in serial order; the pick is the OLDEST one, with
// two limits:
//   * too early: target >= pdt + 1.5 p_xr. Then every newer one is too early as well: nothing paced is shown
//     (early_held), the tick repeats.
//   * stale: target < pdt - 1.5 p_xr while a newer candidate that is not too early exists: dropped, the next one is
//     looked at (the only way this mode drops a pair).
// So a pair is shown at the first grid frame after it is ready and its predecessor was shown, from 1.5 periods before
// its target to 1.5 periods after it; the phase between the targets and the runtime's PDT may move by a whole pair
// period either way without a repeat or a dropped pair (the exact rule gives +-0.5). rescued / rescue_early_ns mark a
// pick the exact rule would have held as early (target >= pdt + p_xr / 2), late / late_frames one shown after its
// frame, fifo_older a pick older than the newest pair the exact rule would have shown. The pair carries its own pose
// (located for the target): the compositor reprojects it to the shown time, as for every late or rescued pair.
// Unpaced slots and off-grid frames: as PaceChooseSlotFifo.
inline int PaceChooseSlotInOrder(const PaceSlotView* v, int n, uint64_t min_serial, int64_t pdt, int64_t p_xr,
                                 PaceTake* out, int ready_state, bool grid_frame, bool hold_unpaced) {
  PaceTake t;
  const int64_t half = p_xr / 2;
  const int64_t early_end = pdt + p_xr + half;  // exclusive
  const int64_t stale_end = pdt - p_xr - half;  // exclusive
  const auto cand = [&](const PaceSlotView& x) {
    return x.state == ready_state && x.serial > min_serial && x.paced && grid_frame && x.target < early_end;
  };
  int unp = -1, newest_exact = -1;
  for (int i = 0; i < n; ++i) {
    if (v[i].serial <= min_serial) continue;
    if (v[i].state != ready_state) {
      if (v[i].inflight) ++t.inflight_newer;
      continue;
    }
    ++t.ready_newer;
    if (!v[i].paced) {
      if (!grid_frame && hold_unpaced) {
        ++t.unpaced_held;
        continue;
      }
      if (unp < 0 || v[i].serial > v[unp].serial) unp = i;
      continue;
    }
    if (!grid_frame) {
      ++t.off_grid_held;
      continue;
    }
    if (v[i].target >= early_end) {
      ++t.early_held;
      continue;
    }
    if (v[i].target < pdt + half && (newest_exact < 0 || v[i].serial > v[newest_exact].serial)) newest_exact = i;
  }
  // the oldest candidate that is not stale, or the newest stale one when every candidate is stale
  int pick = -1;
  uint64_t after = min_serial;
  for (;;) {
    int next = -1;
    for (int i = 0; i < n; ++i)
      if (cand(v[i]) && v[i].serial > after && (next < 0 || v[i].serial < v[next].serial)) next = i;
    if (next < 0) break;
    if (pick >= 0) ++t.dropped;  // the stale one before it
    pick = next;
    if (v[pick].target >= stale_end) break;
    after = v[pick].serial;
  }
  if (unp >= 0 && (pick < 0 || v[unp].serial > v[pick].serial)) {
    if (pick >= 0) ++t.dropped;
    pick = unp;
  }
  t.index = pick;
  if (pick >= 0) {
    const PaceSlotView& s = v[pick];
    t.paced = s.paced;
    t.target = s.target;
    if (s.paced) {
      t.fifo_older = newest_exact >= 0 && s.serial < v[newest_exact].serial ? 1u : 0u;
      if (s.target >= pdt + half) {
        t.rescued = true;
        t.rescue_early_ns = s.target - pdt;
      } else if (s.target < pdt - half) {
        t.late = true;
        t.late_frames = p_xr > 0 ? int((pdt - s.target + half) / p_xr) : 1;
      }
    }
  }
  if (out) *out = t;
  return t.index;
}

// The slot for XR frame `pdt` (XrTime; `p_xr` its period): among the slots in `ready_state` with serial >
// `min_serial`, eligible = unpaced, or paced with target < pdt + p_xr / 2 (the target is this frame or an earlier
// one; exactly half a period ahead counts as the next frame); the newest eligible one. With no paced
// slot this is TakeNewestSlot's rule. Returns its index (-1: none).
// `grid_frame` false (72 Hz: the XR frame between two grid frames): paced slots are not taken at all -- a late pair
// waits for the next grid frame, so the pairs keep the 2-frame cadence (one repeat, then on the grid) instead of a
// 1 / 3 cadence that also turns the next on-time grid frame into a repeat (the host simulation showed both).
// `take_mode` (debug.gta4.xr_pace_take; PaceTakeMode): >= 1 and nothing eligible on a grid frame -> the OLDEST ready
// paced slot with pdt + p_xr / 2 <= target < PaceTakeRescueEnd (pdt + p_xr * 3 / 2 for modes 1 / 2, pdt + p_xr for 3 /
// 4) is taken (rescued) instead of a repeat.
// It is never older than the shown one (min_serial) and always kReady; with an eligible slot nothing changes. 0 = the
// rule above exactly (ready_newer is only counted).
// take_mode 5 (D1 "newest"): no target rule and no rescue: the newest candidate on a grid frame (paced ones held off
// the grid, as above); `dropped` = the older paced candidates it jumps over.
// take_mode 6 / 7 (pace-rules (a)): PaceChooseSlotFifo. `hold_unpaced` (pace-rules (c), debug.gta4.pace_gate_hold 1;
// CRITIC item 2): unpaced slots are held off the grid too (unpaced_held), so an expired hold's unpaced frame is not
// shown between two grid frames. false (default) = the rules above exactly.
inline int PaceChooseSlot(const PaceSlotView* v, int n, uint64_t min_serial, int64_t pdt, int64_t p_xr, PaceTake* out,
                          int ready_state, bool grid_frame = true, int take_mode = kPaceTakeExact,
                          bool hold_unpaced = false, bool probe_edge = false) {
  if (PaceTakeFifo(take_mode))
    return PaceChooseSlotFifo(v, n, min_serial, pdt, p_xr, out, ready_state, grid_frame, take_mode, hold_unpaced);
  if (take_mode == kPaceTakeInOrder)
    return PaceChooseSlotInOrder(v, n, min_serial, pdt, p_xr, out, ready_state, grid_frame, hold_unpaced);
  PaceTake t;
  const int64_t half = p_xr / 2;
  // A candidate is a ready slot or an in-flight eligible one (inflight is never set without D1, so every rule below is
  // today's then).
  const auto cand = [&](const PaceSlotView& x) { return x.state == ready_state || x.inflight; };
  const bool newest = take_mode == kPaceTakeNewest;
  for (int i = 0; i < n; ++i) {
    if (!cand(v[i]) || v[i].serial <= min_serial) continue;
    if (v[i].state == ready_state) {
      ++t.ready_newer;
    } else {
      ++t.inflight_newer;
    }
    if (!newest && v[i].paced && v[i].target >= pdt + half) {
      ++t.early_held;
      continue;
    }
    if (v[i].paced && !grid_frame) {
      ++t.off_grid_held;
      continue;
    }
    if (hold_unpaced && !v[i].paced && !grid_frame) {
      ++t.unpaced_held;
      continue;
    }
    if (t.index < 0 || v[i].serial > v[t.index].serial) t.index = i;
  }
  if (t.index < 0 && PaceTakeRescues(take_mode) && grid_frame && t.early_held > 0) {
    // A probe only, with a mandatory separate serial and pose check
    // in the caller. Never include an unfinished write in this scan.
    const int64_t edge = PaceTakeRescueEnd(take_mode, pdt, p_xr) +
        (probe_edge && take_mode == kPaceTakeRescuePdp ? (p_xr - p_xr/2) + 1 : 0);
    int r = -1;
    for (int i = 0; i < n; ++i)
      if (v[i].state == ready_state && v[i].serial > min_serial && v[i].paced && v[i].target >= pdt + half &&
          v[i].target < edge &&
          (!probe_edge || v[i].target < pdt + p_xr + half + p_xr/4 ||
           (t.ready_newer >= 2 && v[i].serial-min_serial == 1)) &&
          (r < 0 || v[i].serial < v[r].serial))
        r = i;
    if (r >= 0) {
      t.index = r;
      t.rescued = true;
      t.rescue_early_ns = v[r].target - pdt;
      --t.early_held;  // shown: not held
    }
  }
  if (t.index >= 0) {
    const PaceSlotView& s = v[t.index];
    t.paced = s.paced;
    t.target = s.target;
    t.inflight = s.state != ready_state && s.inflight;
    if (s.paced && s.target < pdt - half) {
      t.late = true;
      t.late_frames = p_xr > 0 ? int((pdt - s.target + half) / p_xr) : 1;
    }
    for (int i = 0; i < n; ++i)
      if (i != t.index && grid_frame && cand(v[i]) && v[i].serial > min_serial && v[i].serial < s.serial &&
          v[i].paced && (newest || v[i].target < pdt + half))
        ++t.dropped;
  }
  if (out) *out = t;
  return t.index;
}

// --------------------------------------------------------------------------------------------- stats --

// The gate threads' counters (under the pace mutex; moved out by the XR thread's report).
struct PaceGateStats {
  uint32_t passes = 0, waits = 0, timeouts = 0, late_starts = 0, regrids = 0, regrid_counted = 0, fuse_trips = 0,
           stale = 0, merged = 0, foreign = 0, title_gates = 0;
  M29Window wait_ms;  // time spent in the wait (wait / regrid)
  M29Window wake_us;  // pass - publication (waited passes that did not time out)
  // Pace-rules (c) (debug.gta4.pace_gate_hold 1; 0 with it unset): hold_waits = waits that ran past T + 4 ms (each a
  // timeout today), hold_ms = how far past it; hold_expired = those that saw no publication up to the stale limit
  // (no paced pose: the frame ran unpaced, its gate's consumed unchanged).
  uint32_t hold_waits = 0, hold_expired = 0;
  M29Window hold_ms;
  void MoveTo(PaceGateStats& dst) {
    dst.hold_waits = hold_waits;
    dst.hold_expired = hold_expired;
    hold_ms.MoveTo(dst.hold_ms);
    hold_waits = hold_expired = 0;
    dst.passes = passes;
    dst.waits = waits;
    dst.timeouts = timeouts;
    dst.late_starts = late_starts;
    dst.regrids = regrids;
    dst.regrid_counted = regrid_counted;
    dst.fuse_trips = fuse_trips;
    dst.stale = stale;
    dst.merged = merged;
    dst.foreign = foreign;
    dst.title_gates = title_gates;
    wait_ms.MoveTo(dst.wait_ms);
    wake_us.MoveTo(dst.wake_us);
    passes = waits = timeouts = late_starts = regrids = regrid_counted = fuse_trips = stale = merged = foreign =
        title_gates = 0;
  }
};

// The gate's shared state (under the pace mutex). The decide / pass steps live here and are used by BOTH the
// production gate (xr_pace.inc PaceGate: Begin, a CLOCK_MONOTONIC condvar wait, Finish) and the host simulation,
// so the simulation runs the production glue (stats, fuse, live epochs with pub_ns reset), not a copy.
struct PaceGateShared {
  bool live = false;
  uint64_t seq = 0;    // grid publications
  int64_t pub_ns = 0;  // CLOCK_MONOTONIC of the last one (0: none since the last live change: the gate is stale)
  int64_t t_pair_ns = 2 * kPaceDefaultBaseNs;
  int regrid = kPaceRegridOn;
  PaceGateCore gate[2];
  PaceRegridFuse fuse;
  PaceGateStats st;
  // Pace-rules (c): debug.gta4.pace_gate_hold (the XR thread writes it at 1 Hz under the pace mutex; 0 = today).
  // hold_used: the value each gate's current wait was armed with (WaitDeadlineNs), read by its Finish, so a hot change
  // during a wait never mixes the two rules.
  int hold = 0;
  int hold_used[2] = {0, 0};

  // Every live change starts a new epoch: both gates re-enter, the first call is stale until the first publication.
  void SetLive(bool on, int64_t t_pair) {
    live = on;
    if (t_pair > 0) t_pair_ns = t_pair;
    gate[0].Reset();
    gate[1].Reset();
    pub_ns = 0;
    hold_used[0] = hold_used[1] = 0;
  }
  void Publish(int64_t now) {
    ++seq;
    pub_ns = now;
  }
  int64_t WaitNs() const { return t_pair_ns + 4 * kPaceMsNs; }
  // The end of a Wait / Regrid that Begin returned at `begin` (CLOCK_MONOTONIC; call it right after Begin, under the
  // same lock): hold 0 = begin + WaitNs() (today); hold 1 = max(that, pub_ns + 3 T): the wait goes on up to
  // PaceGateCore::Decide's stale limit, so a publication gap of up to 3 pair periods is waited out instead of passing
  // with the old pose (a duplicate-target game frame). Arms Finish's rule for this gate.
  int64_t WaitDeadlineNs(int who, int64_t begin) {
    const int h = hold == 1 ? 1 : 0;
    hold_used[who & 1] = h;
    const int64_t base = begin + WaitNs();
    return h == 1 && pub_ns > 0 ? std::max(base, pub_ns + 3 * t_pair_ns) : base;
  }
  // Step 1 (only while live). Wait / Regrid: the caller waits until seq != *seen or !live, at most WaitNs(), then calls
  // Finish(waited = true). Late: Finish(waited = false) at once. Merged: the caller reuses this gate's last pose.
  // Stale / Foreign: no paced pose (the caller reads ReadHeadPose).
  PaceGateAction Begin(int who, int64_t now, int tid, uint64_t presents, uint64_t* seen) {
    PaceGateCore& g = gate[who & 1];
    bool regrid_event = false;
    const PaceGateAction a =
        g.Decide(seq, pub_ns, now, tid, presents, regrid, fuse.Quiet(now), t_pair_ns, &regrid_event);
    if (regrid_event) ++st.regrid_counted;
    if (who == 1) ++st.title_gates;
    switch (a) {
      case kPaceGateStale: ++st.stale; break;
      case kPaceGateForeign: ++st.foreign; break;
      case kPaceGateMerged: ++st.merged; break;
      case kPaceGateLate: ++st.late_starts; break;
      case kPaceGateRegrid:
        ++st.regrids;
        if (fuse.Note(now)) ++st.fuse_trips;
        break;
      default: break;
    }
    if (seen) *seen = seq;
    return a;
  }
  static bool Waits(PaceGateAction a) { return a == kPaceGateWait || a == kPaceGateRegrid; }
  // Step 2: the pass. waited: after Wait / Regrid (begin_ns: when Begin ran; woke: a publication ended the wait).
  // false: the gate left live during the wait (no paced pose).
  // pace-rules (c): a wait armed with hold 1 (WaitDeadlineNs) that saw no publication is an EXPIRED hold: false (no
  // paced pose: the caller reads ReadHeadPose, the frame is unpaced) and no Passed() (consumed unchanged; the next
  // Begin is past the stale limit). Not a timeout. A wait armed with hold 0 is today's rule exactly.
  bool Finish(int who, bool waited, bool woke, int64_t begin_ns, int64_t now, int tid, uint64_t presents) {
    const int hold_mode = hold_used[who & 1];
    hold_used[who & 1] = 0;
    if (waited) {
      ++st.waits;
      st.wait_ms.Add(double(now - begin_ns) * 1e-6);
      if (!live) return false;
      if (hold_mode == 1) {
        const int64_t base_end = begin_ns + WaitNs();
        if (!woke || now > base_end) {
          ++st.hold_waits;
          st.hold_ms.Add(double(std::max<int64_t>(now - base_end, 0)) * 1e-6);
        }
        if (!woke) {
          ++st.hold_expired;
          return false;
        }
        if (pub_ns && now >= pub_ns) st.wake_us.Add(double(now - pub_ns) * 1e-3);
      } else if (!woke) {
        ++st.timeouts;
      } else if (pub_ns && now >= pub_ns) {
        st.wake_us.Add(double(now - pub_ns) * 1e-3);
      }
    }
    if (!live) return false;
    ++st.passes;
    gate[who & 1].Passed(seq, now, tid, presents);
    return true;
  }
};

// The XR thread's 5 s window.
struct PaceStats {
  uint32_t xr_frames = 0, live_frames = 0, grid = 0, pairs = 0, paced_shown = 0, unpaced_shown = 0, repeats = 0,
           late = 0, dropped = 0, early_held = 0, early_max = 0, off_grid_held = 0, transition = 0, why_notready = 0,
           why_xr2busy = 0, a_changes = 0, misses = 0, miss_events = 0;
  // design notes 1, 5.A.5: why_notready split by what the mailbox saw on that repeat:
  // nothing_ready (no kReady slot newer than the shown one) / ready_refused (one or more were ready but the take rule
  // held them: early, or a taken slot whose copy failed); nothing_ready + ready_refused = why_notready.
  // rescued: pairs shown by the early rescue (debug.gta4.xr_pace_take >= 1); rescued_counted: those once counting
  // (they are in hit[0], "< 0": shown before their target frame).
  uint32_t nothing_ready = 0, ready_refused = 0, rescued = 0, rescued_counted = 0;
  // D1 [ADD 7j]: in-flight picks whose XR-2 GPU end came after PDT - the compositor margin (read at the record's
  // reap, a frame or more later): each one is a MISS (PaceNoteGpuLate). 0 without D1.
  uint32_t gpu_late = 0;
  // Pace-rules (a) (take 6 / 7; 0 otherwise): shown pairs older than the newest eligible one (fifo_older), backlog
  // jumps (fifo_skip), and the counted FIFO shows in hit "<0" (fifo_early: counted on target by hit_r / verdict_r, as
  // rescued_counted) and in "+1" or later (fifo_late). (c) (pace_gate_hold 1): unpaced_held = frames that held a
  // ready unpaced slot off the grid.
  uint32_t fifo_older = 0, fifo_skip = 0, fifo_early = 0, fifo_late = 0, unpaced_held = 0;
  uint32_t hit[5] = {};  // shown - target in XR frames: < 0, 0, 1, 2, > 2
  M29Window pdt_wait;    // PDT - xrWaitFrame return (ms), grid frames while live
  void Reset() { *this = PaceStats{}; }
};

// When the transition from the free mode is over (grid frames before it do not count as hits / misses): at the first
// paced pair shown, or 1 s + A after the gate went live if none came (so a pacer that never delivers still counts its
// misses). The pairs queued in the free mode (queue 2) can make the first one or two publications' pairs late; that
// is the switch, not the steady state (the host simulation's start-up).
inline bool PaceCountingStarts(bool paced_shown_now, int64_t since_live_ns, int64_t a_ns) {
  return paced_shown_now || since_live_ns >= kPaceSecNs + a_ns;
}

// One XR frame while live. `counting`: PaceCountingStarts said so (on this frame or before). Returns -1 (not counted
// for AUTO), 0 (hit) or 1 (miss).
struct PaceFrameIn {
  bool grid = false, new_image = false, copy_busy = false, counting = true;
  PaceTake take;
  int64_t pdt = 0, p_xr = 0;
};

// misses for the AUTO late share are EVENTS, not frames. A run of bad counted grid frames (a repeat, or a late paced
// pair) is one miss at its first frame -- one hiccup makes a repeat on its target frame AND late pairs after it, which
// counted 2-3 times closed AUTO on every hitch (3 / 72 grid frames > 2 %). The other frames of the run are not counted
// (neither hit nor miss) up to kFree frames; from then on every frame of the run is a miss (a lost phase / a pacer
// that never delivers on time must still close AUTO). A run that starts with a repeat because the XR-2 copy was still
// busy (late_why xr2busy) is excused (not a pacing miss; the in-flight latch is not in
// P1a) unless it lasts beyond kFree. The run survives the 5 s windows (it is not in PaceStats).
struct PaceMissRun {
  static constexpr uint32_t kFree = 3;
  uint32_t run = 0;
  bool excused = false;
  void Reset() { *this = PaceMissRun{}; }
};

// The hit[] bucket of a pair with `target` shown at XR frame `pdt` (round((pdt - target) / p_xr): < 0, 0, 1, 2, > 2).
inline int PaceHitBucket(int64_t pdt, int64_t target, int64_t p_xr) {
  const int64_t d = pdt - target;
  const int64_t frames = p_xr > 0 ? (d >= 0 ? (d + p_xr / 2) / p_xr : -((-d + p_xr / 2) / p_xr)) : 0;
  return frames < 0 ? 0 : frames > 2 ? 4 : int(frames) + 1;
}

// D1 [ADD 7j]: an in-flight pick's XR-2 ended on the GPU after PDT - the compositor margin. The image reached the
// display a frame late at best: it counts as a MISS (the metric must not be gamed by the change itself): misses /
// miss_events + 1, gpu_late + 1, and when the pair was counted in hit[bucket] (`counted`, the take's PaceHitBucket,
// bucket 0 = "<0" or 1 = "0"; `counted` is false when the take was counted in an earlier 5 s window - the caller
// compares the window's id, xr_dl_presenter.inc dl_pace_window_ - and hit[bucket] > 0 only guards the underflow) it
// moves to hit[2] ("+1": shown one frame after its target), so hit % and the LOCK verdict see it. A reap after the
// window's reset only adds the miss (the hit was already reported in the earlier window's line).
inline void PaceNoteGpuLate(PaceStats& st, bool counted, int bucket) {
  ++st.gpu_late;
  ++st.misses;
  ++st.miss_events;
  if (counted && bucket >= 0 && bucket <= 1 && st.hit[bucket] > 0) {
    --st.hit[bucket];
    ++st.hit[2];
  }
}

inline int PaceAccount(PaceStats& st, PaceMissRun& mr, const PaceFrameIn& f) {
  ++st.live_frames;
  if (f.grid) ++st.grid;
  if (f.new_image) {
    ++st.pairs;
    if (f.take.paced) {
      ++st.paced_shown;
    } else {
      ++st.unpaced_shown;
    }
    if (f.take.rescued) ++st.rescued;
    // the target-hit histogram, late and dropped only once counting (no transition frames).
    if (f.counting) {
      if (f.take.paced) {
        const int bucket = PaceHitBucket(f.pdt, f.take.target, f.p_xr);  // (D1: factored, same arithmetic)
        ++st.hit[bucket];
        const bool early = bucket == 0;  // frames < 0
        if (f.take.late) ++st.late;
        // (a8-pacetake): only a rescued pair that landed in hit[0] ("< 0") is moved to on target by hit_r; one that
        // rounded to 0 (p_xr of the account != the take's, a target on the edge) is already in hit[1] and counting it
        // again would double count it.
        if (f.take.rescued && early) ++st.rescued_counted;
        if (f.take.fifo) {  // pace-rules (a): take 6 / 7 only
          if (early) ++st.fifo_early;
          if (bucket >= 2) ++st.fifo_late;
        }
      }
      st.dropped += f.take.dropped;
      st.fifo_older += f.take.fifo_older;
      st.fifo_skip += f.take.fifo_skip;
    }
  }
  if (f.take.early_held) ++st.early_held;
  st.early_max = std::max(st.early_max, f.take.early_held);
  if (f.take.off_grid_held) ++st.off_grid_held;
  if (f.take.unpaced_held) ++st.unpaced_held;
  if (!f.grid) return -1;
  if (!f.counting) {
    ++st.transition;
    return -1;
  }
  const bool repeat = !f.new_image;
  if (repeat) {
    ++st.repeats;
    if (f.copy_busy) {
      ++st.why_xr2busy;
    } else {
      ++st.why_notready;
      if (f.take.ready_newer + f.take.inflight_newer > 0) {  // (D1: an in-flight candidate held counts too)
        ++st.ready_refused;
      } else {
        ++st.nothing_ready;
      }
    }
  }
  const bool bad = repeat || (f.take.paced && f.take.late);
  if (!bad) {
    mr.Reset();
    return 0;
  }
  ++mr.run;
  if (mr.run == 1) mr.excused = repeat && f.copy_busy;
  int r = -1;
  if (mr.run > PaceMissRun::kFree) {
    r = 1;
  } else if (mr.run == 1 && !mr.excused) {
    r = 1;
    ++st.miss_events;
  }
  if (r == 1) ++st.misses;
  return r;
}

struct PaceLineIn {
  int mode = 0, point = 0, regrid = 1;
  bool open = false, live = false;
  int why_not_live = kPaceWhyNone;
  uint32_t opens = 0, closes = 0;
  int last_close = kPaceWhyNone;
  PaceCost cost;
  double t_pair_ms = 27.78, open_thr_ms = 0.0, close_thr_ms = 0.0;
  double a_ms = 0.0, pair_ms = 27.78, chain_p95 = 0.0;
  int a_src = 0;  // 0 prop, 1 auto, 2 lead (seed)
  double xr_period_ms = 0.0;
  bool half = false;
  double seconds = 5.0;
  int queue_cap = 0;  // the cap the pacer holds now (0: none)
  std::string queue_prev;
  int queue_cfg = kPaceQueueDefault;  // debug.gta4.pace_queue
  bool fuse_quiet = false;
  double game_fps = -1.0;  // Guest presents / s of the window (< 0: unknown)
  double busy_pct = -1.0;  // Mean kgsl busy % of the window's samples (< 0: none)
  int take_mode = kPaceTakeExact;  // debug.gta4.xr_pace_take now
  // (a8-pacetake): the mode at the window's start when debug.gta4.xr_pace_take changed (hot) inside the window,
  // else -1. The window mixes two take rules: the line says "take A->B" (a parser reading "take (\d) " does not
  // match it, so a mixed window never passes for one mode; n0_summary marks it).
  int take_from = -1;
  bool dl = false;  // D1 launched (debug.gta4.xr_latch_submit set): the line ends with "; dl gpu_late N"
  // Pace-rules (b) / (c): debug.gta4.xr_pace_half / pace_gate_hold now, and the value at the window's start when the
  // prop changed inside it (-1: no change; the tail then says "A->B" like take). Both 0 / -1 (unset): no tail, the
  // line is today's byte for byte.
  int pace_half = 0, pace_half_from = -1;
  int gate_hold = 0, gate_hold_from = -1;
};

// The LOCK gate of 5.1 on one window: pairs = the pair rate (1000 / pair ms, 36.0 at 72 Hz) +- 0.1, repeats <= 0.1/s,
// hit (shown on the target frame) >= 99 % of the counted pairs. No counted pair = no verdict.
struct PaceLockVerdict {
  bool have = false, pairs_ok = false, repeats_ok = false, hit_ok = false, held = false;
  double want_pairs = 36.0, hit_pct = 0.0;
};
inline PaceLockVerdict PaceLockGate(double pairs_per_s, double repeats_per_s, uint32_t counted, uint32_t hit0,
                                    double pair_ms) {
  PaceLockVerdict v;
  v.want_pairs = pair_ms > 0.0 ? 1000.0 / pair_ms : 36.0;
  if (counted == 0) return v;
  v.have = true;
  v.hit_pct = 100.0 * double(hit0) / double(counted);
  v.pairs_ok = std::fabs(pairs_per_s - v.want_pairs) <= 0.1;
  v.repeats_ok = repeats_per_s <= 0.1;
  v.hit_ok = v.hit_pct >= 99.0;
  v.held = v.pairs_ok && v.repeats_ok && v.hit_ok;
  return v;
}
// 3: the submit-chain AUTO (locate -> XR-1 submit p95 + the GPU allowance, nearest pair).
inline const char* PaceAheadSrcName(int s) {
  return s == 0 ? "prop" : s == 1 ? "auto" : s == 3 ? "submit" : s == 4 ? "menu" : "lead";
}

// The "xr-pace: ..." line (without the tag). Reorders the windows' samples.
inline std::string PaceFormatLine(const PaceLineIn& in, PaceStats& st, PaceGateStats& g) {
  const double s = in.seconds > 0.0 ? in.seconds : 1.0;
  char b[768];
  std::string out;
  const std::string state = in.live ? std::string(" live") : std::string(" idle:") + PaceWhyName(in.why_not_live);
  std::snprintf(b, sizeof(b),
                "xr-pace: mode %d %s point %s gate %s%s (opens %u closes %u last_close %s; cost gpu %.2f upd %.2f "
                "title %.2f rec %.2f max %.2f by %s n %u/%u/%u thr open<%.2f close>%.2f); ",
                in.mode, PaceModeName(in.mode), in.point ? "title" : "cam",
                in.open || in.mode == kPaceLock ? "open" : "closed",
                state.c_str(), in.opens, in.closes,
                PaceWhyName(in.last_close), in.cost.part[0], in.cost.part[1], in.cost.part[2], in.cost.part[3],
                in.cost.max, PaceCostByName(in.cost.by), in.cost.n[1], in.cost.n[2], in.cost.n[3], in.open_thr_ms,
                in.close_thr_ms);
  out += b;
  std::snprintf(b, sizeof(b),
                "A %.1f ms (%.0f x pair, src %s; chain p95 %.1f; changes %u); xr period %.2f half %d grid/s %.1f; ",
                in.a_ms, in.pair_ms > 0.0 ? in.a_ms / in.pair_ms : 0.0, PaceAheadSrcName(in.a_src), in.chain_p95,
                st.a_changes, in.xr_period_ms, in.half ? 1 : 0, st.grid / s);
  out += b;
  const uint32_t counted = st.hit[0] + st.hit[1] + st.hit[2] + st.hit[3] + st.hit[4];
  std::snprintf(b, sizeof(b),
                "pairs %.1f/s (paced %u unpaced %u) repeats %.2f/s late %.2f/s dropped %u early_held %u (max %u) "
                "off_grid_held %u transition %u; "
                "hit %.1f%% [<0 %u, 0 %u, +1 %u, +2 %u, >2 %u] late_why notready %u xr2busy %u misses %u (events %u); ",
                st.pairs / s, st.paced_shown, st.unpaced_shown, st.repeats / s, st.late / s, st.dropped, st.early_held,
                st.early_max, st.off_grid_held, st.transition, counted ? 100.0 * st.hit[1] / counted : 0.0, st.hit[0],
                st.hit[1], st.hit[2], st.hit[3], st.hit[4], st.why_notready, st.why_xr2busy, st.misses,
                st.miss_events);
  out += b;
  const double w50 = M29Percentile(g.wait_ms, 50), w90 = M29Percentile(g.wait_ms, 90);
  const double k50 = M29Percentile(g.wake_us, 50), k90 = M29Percentile(g.wake_us, 90);
  std::snprintf(b, sizeof(b),
                "gate passes %u waits %u p50 %.2f p90 %.2f ms timeouts %u late_starts %u regrid %u counted %u (fuse %u "
                "quiet %d) stale %u merged %u foreign %u title %u wake_us p50 %.0f p90 %.0f; ",
                g.passes, g.waits, w50, w90, g.timeouts, g.late_starts, g.regrids, g.regrid_counted, g.fuse_trips,
                in.fuse_quiet ? 1 : 0, g.stale, g.merged, g.foreign, g.title_gates, k50, k90);
  out += b;
  const double p50 = M29Percentile(st.pdt_wait, 50), p90 = M29Percentile(st.pdt_wait, 90);
  char cap[8] = "-";
  if (in.queue_cap > 0) std::snprintf(cap, sizeof(cap), "%d", in.queue_cap);
  std::snprintf(b, sizeof(b), "pdt-wait p50 %.2f p90 %.2f n %u; queue cap %s (was %s) pace_queue %s", p50, p90,
                st.pdt_wait.n, cap, in.queue_prev.empty() ? "-" : in.queue_prev.c_str(), PaceQueueName(in.queue_cfg));
  out += b;
  // The lock counters in one place.
  char fps[16] = "na", busy[16] = "na";
  if (in.game_fps >= 0.0) std::snprintf(fps, sizeof(fps), "%.2f", in.game_fps);
  if (in.busy_pct >= 0.0) std::snprintf(busy, sizeof(busy), "%.1f", in.busy_pct);
  const PaceLockVerdict v = PaceLockGate(st.pairs / s, st.repeats / s, counted, st.hit[1], in.pair_ms);
  if (!v.have) {
    std::snprintf(b, sizeof(b), "; game %s fps busy %s%%; lock%.0f na", fps, busy, v.want_pairs);
  } else {
    std::snprintf(b, sizeof(b), "; game %s fps busy %s%%; lock%.0f %s [pairs %s repeats %s hit %s]", fps, busy,
                  v.want_pairs, v.held ? "HELD" : "FAIL", v.pairs_ok ? "ok" : "no", v.repeats_ok ? "ok" : "no",
                  v.hit_ok ? "ok" : "no");
  }
  out += b;
  // The take rule's fields, APPENDED at the end so every parser of the fields above (quest/tools/m29/p1a_report.py,
  // p2_report.py, m30/probe_lines.py, m49/n0_summary.py: re.search of fixed phrases)
  // reads the line as before; none of these words matches their phrases. take = debug.gta4.xr_pace_take; rescued
  // (counted) = pairs the early rescue showed (counted = those in hit "<0"); nothing_ready + ready_refused =
  // late_why notready; hit_r / verdict_r = the LOCK gate with the rescued pairs counted as on target (the gate above counts them as "<0").
  // (pace-rules (a): + the counted FIFO shows in "<0", fifo_early; 0 outside take 6 / 7)
  const PaceLockVerdict vr =
      PaceLockGate(st.pairs / s, st.repeats / s, counted, st.hit[1] + st.rescued_counted + st.fifo_early, in.pair_ms);
  // (a8-pacetake): a mode change inside the window -> "take A->B" (A = the window's first mode).
  char take[24];
  if (in.take_from >= 0) {
    std::snprintf(take, sizeof(take), "%d->%d", in.take_from, in.take_mode);
  } else {
    std::snprintf(take, sizeof(take), "%d", in.take_mode);
  }
  std::snprintf(b, sizeof(b),
                "; take %s %s rescued %u (counted %u) nothing_ready %u ready_refused %u; hit_r %.1f%% verdict_r %s",
                take, PaceTakeName(in.take_mode), st.rescued, st.rescued_counted, st.nothing_ready,
                st.ready_refused, vr.hit_pct, !vr.have ? "na" : vr.held ? "HELD" : "FAIL");
  out += b;
  if (in.dl) {  // appended last: no parser of the fields above changes
    std::snprintf(b, sizeof(b), "; dl gpu_late %u", st.gpu_late);
    out += b;
  }
  // Pace-rules (a) / (b) / (c): appended after everything above, each only while its prop is set (or changed inside
  // the window), so with the props unset the line is today's byte for byte. None of their words is a phrase the
  // parsers search before these tails (re.search finds the earlier "half %d grid", "waits", "unpaced").
  const auto from_to = [](char* dst, size_t n, int from, int now) {
    if (from >= 0) {
      std::snprintf(dst, n, "%d->%d", from, now);
    } else {
      std::snprintf(dst, n, "%d", now);
    }
  };
  if (PaceTakeFifo(in.take_mode) || PaceTakeFifo(in.take_from)) {
    std::snprintf(b, sizeof(b), "; fifo older %u skip %u shown_early %u shown_late %u", st.fifo_older, st.fifo_skip,
                  st.fifo_early, st.fifo_late);
    out += b;
  }
  if (in.pace_half == 1 || in.pace_half_from >= 0) {
    char h[16];
    if (in.pace_half_from >= 0) {
      from_to(h, sizeof(h), in.pace_half_from, in.pace_half);
    } else {
      std::snprintf(h, sizeof(h), "pdp");
    }
    std::snprintf(b, sizeof(b), "; half %s", h);
    out += b;
  }
  if (in.gate_hold == 1 || in.gate_hold_from >= 0) {
    char h[16];
    from_to(h, sizeof(h), in.gate_hold_from, in.gate_hold);
    std::snprintf(b, sizeof(b), "; gate_hold %s waits %u p50 %.2f p90 %.2f ms expired %u unpaced %u held %u", h,
                  g.hold_waits, M29Percentile(g.hold_ms, 50), M29Percentile(g.hold_ms, 90), g.hold_expired,
                  st.unpaced_shown, st.unpaced_held);
    out += b;
  }
  return out;
}
