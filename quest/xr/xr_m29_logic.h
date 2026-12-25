// The pure part of the measurements and of the AppSW probe (quest/xr/xr_m29.inc, xr_m29_presenter.inc). Only std; no
// OpenXR / Vulkan types (the Vulkan format numbers and the OpenXR counter flag bits are spelled out and
// static_assert-ed against the real headers in xr_m29.inc). Host test quest/xr/tests/xr_m29_tests.cpp
// (run_xr_m29_tests.sh).
//
//  * M29Window: a 5 s window of millisecond samples, nearest-rank p50 / p90 / p99 over a uniform reservoir of kCap
//    samples, mean and max over all of them (as xr_ts_logic.h, but p99, in ms and with a reservoir); M29WaitBudget:
//    one wait budget per XR frame for the AppSW prefetch.
//  * M29StageTrack: per game stage (update / title / recorder) the wall interval between two frame marks of the same
//    thread and that thread's CPU time over it (CLOCK_THREAD_CPUTIME_ID), plus the optional busy span begin mark ->
//    end mark (M29StageEnd); M29Hist: the present-interval histogram.
//  * M29PoseRing / M29Segments: a record per published head pose (keyed by HeadPose::serial) that the stage marks
//    fill on their first sight of that serial; at the XR frame that first shows the pose, the segments t_locate ->
//    ... -> PDT of the first show, all CLOCK_MONOTONIC ns.
//  * M29PerfDecode: one XR_META_performance_metrics counter value -> double.
//  * M29AppswConfig / M29AppswResolve (P0): the probe arms' launch props; M29PickDepthFormat; M29MvRect;
//    M29Decide (chain / FRAME_SKIP / write per XR frame); M29UseEyeColor (a6: eye swapchains only when they hold
//    the shown image); M29ChainState (the "one waited image per swapchain" rule
//    with the prefetch after xrEndFrame); M29CameraDelta (|delta| and |delta delta| of the game camera per frame).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// ----------------------------------------------------------------------------------------------- windows --

struct M29Window {
  static constexpr uint32_t kCap = 1024;  // reservoir size (5 s at <= 200 Hz fits whole)
  float v[kCap] = {};
  uint32_t kept = 0;  // samples in v[]
  uint32_t n = 0;     // all samples
  double sum = 0.0, max = 0.0;
  uint32_t rng = 0x9E3779B9u;  // xorshift32 state of the reservoir

  // Mean / max over all samples; v[] is a uniform sample of all of them (Algorithm R): the first kCap samples go in,
  // the i-th later one replaces a random slot with probability kCap / i. (Before: the first kCap only, so a window
  // with more than kCap samples in 5 s described only its first part.)
  void Add(double sample) {
    if (n == 0 || sample > max) max = sample;
    ++n;
    sum += sample;
    if (kept < kCap) {
      v[kept++] = float(sample);
      return;
    }
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    const uint32_t j = uint32_t((uint64_t(rng) * uint64_t(n)) >> 32);  // [0, n)
    if (j < kCap) v[j] = float(sample);
  }
  void Reset() {
    kept = n = 0;
    sum = max = 0.0;
    rng = 0x9E3779B9u;
  }
  double Mean() const { return n ? sum / double(n) : 0.0; }
  // Moves the window into `dst` (only the kept samples are copied) and resets this one: the report takes the
  // windows under the leaf lock this way and computes the percentiles outside it.
  void MoveTo(M29Window& dst) {
    std::memcpy(dst.v, v, size_t(kept) * sizeof(float));
    dst.kept = kept;
    dst.n = n;
    dst.sum = sum;
    dst.max = max;
    Reset();
  }
};

// Nearest rank (1..100) over v[0..kept): the ceil(pct / 100 * kept)-th smallest. Reorders v. 0 when empty.
inline double M29Percentile(M29Window& w, uint32_t pct) {
  if (w.kept == 0) return 0.0;
  pct = std::min<uint32_t>(std::max<uint32_t>(pct, 1u), 100u);
  uint32_t rank = uint32_t((uint64_t(w.kept) * pct + 99) / 100);
  if (rank < 1) rank = 1;
  float* nth = w.v + (rank - 1);
  std::nth_element(w.v, nth, w.v + w.kept);
  return *nth;
}

// "<name> n=N p50=.. p90=.. p99=.. max=.." (ms, two decimals); "<name> n=0" when empty. Reorders w.v.
inline int M29FormatPct(char* out, size_t size, const char* name, M29Window& w) {
  if (w.n == 0) return std::snprintf(out, size, "%s n=0", name);
  const double p50 = M29Percentile(w, 50), p90 = M29Percentile(w, 90), p99 = M29Percentile(w, 99);
  return std::snprintf(out, size, "%s n=%u p50=%.2f p90=%.2f p99=%.2f max=%.2f", name, w.n, p50, p90, p99, w.max);
}

// Histogram of intervals (ms) with fixed upper edges; the last bin is "above the last edge".
struct M29Hist {
  static constexpr uint32_t kEdges = 6;
  static constexpr double kEdge[kEdges] = {13.9, 27.8, 30.3, 33.4, 41.7, 55.6};
  uint32_t bins[kEdges + 1] = {};
  void Add(double ms) {
    uint32_t b = 0;
    while (b < kEdges && ms > kEdge[b]) ++b;
    ++bins[b];
  }
  void Reset() { std::memset(bins, 0, sizeof(bins)); }
};

// "hist <=13.9:a <=27.8:b <=30.3:c <=33.4:d <=41.7:e <=55.6:f >55.6:g"
inline int M29FormatHist(char* out, size_t size, const M29Hist& h) {
  return std::snprintf(out, size, "hist <=13.9:%u <=27.8:%u <=30.3:%u <=33.4:%u <=41.7:%u <=55.6:%u >55.6:%u",
                       h.bins[0], h.bins[1], h.bins[2], h.bins[3], h.bins[4], h.bins[5], h.bins[6]);
}

// ------------------------------------------------------------------------------------------ M0 stages --

enum M29Stage : int { kM29StageUpdate = 0, kM29StageTitle = 1, kM29StageRecorder = 2, kM29StageCount = 3 };
inline const char* M29StageName(int stage) {
  return stage == kM29StageUpdate ? "update" : stage == kM29StageTitle ? "title" : stage == kM29StageRecorder
                                                                                      ? "recorder"
                                                                                      : "?";
}

// One stage = one thread (the update thread at CommitCamera, the title at its captured Present, the recorder at
// RecordNativeFrame). A mark of another thread restarts the track (no sample across threads). Intervals above
// kMaxNs (a pause, a loading screen) are dropped and counted in `gaps`.
struct M29StageTrack {
  static constexpr int64_t kMaxNs = 2000000000;  // 2 s
  int tid = 0;
  int64_t last_wall = 0, last_cpu = 0;
  bool open = false;  // a frame mark without its end mark yet (End pairs with the last Mark only once)
  M29Window interval, cpu, busy;  // ms
  uint32_t gaps = 0, thread_changes = 0, merged = 0;

  // Frame mark (the stage's start of a frame): wall CLOCK_MONOTONIC ns, the thread's CPU ns.
  void Mark(int thread, int64_t wall_ns, int64_t cpu_ns) {
    if (last_wall != 0 && thread == tid) {
      const int64_t d = wall_ns - last_wall;
      if (d > 0 && d <= kMaxNs) {
        interval.Add(double(d) * 1e-6);
        cpu.Add(double(std::max<int64_t>(cpu_ns - last_cpu, 0)) * 1e-6);
      } else {
        ++gaps;
      }
    } else if (last_wall != 0) {
      ++thread_changes;
    }
    tid = thread;
    last_wall = wall_ns;
    last_cpu = cpu_ns;
    open = true;
  }
  // a frame mark of a hook that may run more than once per frame (CommitCamera). A mark of the same thread less than
  // `min_gap_ns` after the last one belongs to the same frame (counted in `merged`, no sample). Before, the update
  // stage was deduplicated by the pose serial, which merges two game frames whenever the poses are published slower
  // than the game runs (AppSW / P1: 36 Hz publications, 33-36 fps game).
  bool MarkMinGap(int thread, int64_t wall_ns, int64_t cpu_ns, int64_t min_gap_ns) {
    if (last_wall != 0 && thread == tid && wall_ns >= last_wall && wall_ns - last_wall < min_gap_ns) {
      ++merged;
      return false;
    }
    Mark(thread, wall_ns, cpu_ns);
    return true;
  }
  // Optional end mark of the same frame (M29StageEnd): busy = end - the last frame mark of this thread; once per mark.
  bool End(int thread, int64_t wall_ns) {
    if (!open || last_wall == 0 || thread != tid) return false;
    const int64_t d = wall_ns - last_wall;
    if (d < 0 || d > kMaxNs) return false;
    busy.Add(double(d) * 1e-6);
    open = false;
    return true;
  }
  void ResetWindows() {
    interval.Reset();
    cpu.Reset();
    busy.Reset();
    gaps = thread_changes = merged = 0;
  }
};

// ----------------------------------------------------------------------------------------- M0 latency --

// Stage stamps of one published pose (CLOCK_MONOTONIC ns, 0 = not seen). t_locate: right before the
// xrLocateSpace / xrLocateViews pair of PublishHead that produced the pose; t_wait: the xrWaitFrame return of that
// XR frame; pdt_pub: its predicted display time (as CLOCK_MONOTONIC); target: the pose's own XrTime (PDT + lead).
enum M29StampId : int {
  kM29TCam = 0,      // CommitCamera (camera hook, update thread)
  kM29TTitle = 1,    // FrameCamera (guest render / title thread, SceneToGBuffer)
  kM29TPresent = 2,  // FramePresented (guest Present)
  kM29TTag = 3,      // TagGuestImage (renderer: the guest image now holds the frame)
  kM29TXr1 = 4,      // EndGuestCopy of a submitted XR-1 copy (the presenter's last submit of the frame)
  kM29TGpu = 5,      // UpdateFinishedWrites: the XR-1 fence seen signalled by the CPU
  kM29StampCount = 6,
};

struct M29PoseRec {
  uint32_t serial = 0;
  int64_t t_locate = 0, t_wait = 0, pdt_pub = 0, target = 0;
  int64_t t[kM29StampCount] = {};
};

struct M29PoseRing {
  static constexpr uint32_t kN = 512;  // ~7 s of publications at 72 Hz
  M29PoseRec rec[kN];
  void Publish(uint32_t serial, int64_t t_locate, int64_t t_wait, int64_t pdt_pub, int64_t target) {
    if (serial == 0) return;
    M29PoseRec& r = rec[serial % kN];
    r = M29PoseRec{};
    r.serial = serial;
    r.t_locate = t_locate;
    r.t_wait = t_wait;
    r.pdt_pub = pdt_pub;
    r.target = target;
  }
  M29PoseRec* Find(uint32_t serial) {
    if (serial == 0) return nullptr;
    M29PoseRec& r = rec[serial % kN];
    return r.serial == serial ? &r : nullptr;
  }
  // First sight wins (a pose read by several frames keeps the earliest stamp of each stage).
  bool Note(uint32_t serial, int stamp, int64_t t) {
    M29PoseRec* r = Find(serial);
    if (!r || stamp < 0 || stamp >= kM29StampCount || t == 0) return false;
    if (r->t[stamp] == 0) r->t[stamp] = t;
    return true;
  }
};

enum M29Segment : int {
  kM29SegTotal = 0,        // t_locate -> PDT of the first show (the gate metric, 5.2)
  kM29SegLocatePdt = 1,    // t_locate -> PDT of the publication (the 17-21 ms of RDR1)
  kM29SegLead = 2,         // PDT of the publication -> PDT of the first show (today's "lead")
  kM29SegTargetErr = 3,    // PDT of the first show - the pose's own XrTime (signed: > 0 = the pose is older)
  kM29SegLocateCam = 4,    // t_locate -> camera hook
  kM29SegCamTitle = 5,     // camera hook -> FrameCamera
  kM29SegTitlePresent = 6, // FrameCamera -> FramePresented
  kM29SegPresentTag = 7,   // FramePresented -> TagGuestImage
  kM29SegTagXr1 = 8,       // TagGuestImage -> XR-1 submit
  kM29SegXr1Gpu = 9,       // XR-1 submit -> XR-1 fence seen
  kM29SegGpuLatch = 10,    // XR-1 fence seen -> the XR frame that takes it (latch)
  kM29SegLatchShow = 11,   // latch -> PDT of that XR frame (the first show)
  kM29SegCount = 12,
};
inline const char* M29SegmentName(int seg) {
  static const char* const kNames[kM29SegCount] = {"total",     "loc>pdt_pub", "lead",     "show-target",
                                                   "loc>cam",   "cam>title",   "title>present", "present>tag",
                                                   "tag>xr1",   "xr1>gpu",     "gpu>latch", "latch>show"};
  return seg >= 0 && seg < kM29SegCount ? kNames[seg] : "?";
}

// Segments of one shown pose. `t_latch`: CLOCK_MONOTONIC of the XR frame that took the image (after its
// xrWaitFrame); `pdt_show`: that frame's predicted display time as CLOCK_MONOTONIC. ok[i] = both ends known and the
// span within +-2 s (signed spans stay signed). Returns the number of valid segments.
inline int M29Segments(const M29PoseRec& r, int64_t t_latch, int64_t pdt_show, double ms[kM29SegCount],
                       bool ok[kM29SegCount]) {
  constexpr int64_t kLimit = 2000000000;
  int valid = 0;
  const auto span = [&](int seg, int64_t a, int64_t b) {
    ok[seg] = a != 0 && b != 0 && b - a <= kLimit && a - b <= kLimit;
    ms[seg] = ok[seg] ? double(b - a) * 1e-6 : 0.0;
    valid += ok[seg] ? 1 : 0;
  };
  span(kM29SegTotal, r.t_locate, pdt_show);
  span(kM29SegLocatePdt, r.t_locate, r.pdt_pub);
  span(kM29SegLead, r.pdt_pub, pdt_show);
  span(kM29SegTargetErr, r.target, pdt_show);
  span(kM29SegLocateCam, r.t_locate, r.t[kM29TCam]);
  span(kM29SegCamTitle, r.t[kM29TCam], r.t[kM29TTitle]);
  span(kM29SegTitlePresent, r.t[kM29TTitle], r.t[kM29TPresent]);
  span(kM29SegPresentTag, r.t[kM29TPresent], r.t[kM29TTag]);
  span(kM29SegTagXr1, r.t[kM29TTag], r.t[kM29TXr1]);
  span(kM29SegXr1Gpu, r.t[kM29TXr1], r.t[kM29TGpu]);
  span(kM29SegGpuLatch, r.t[kM29TGpu], t_latch);
  span(kM29SegLatchShow, t_latch, pdt_show);
  return valid;
}

// ------------------------------------------------------------------------------- M0 perf metrics (META) --

// XrPerformanceMetricsCounterFlagsMETA bits (static_assert-ed in xr_m29.inc).
constexpr uint64_t kM29PerfAnyValid = 0x1, kM29PerfUintValid = 0x2, kM29PerfFloatValid = 0x4;
// Float wins when both are valid (RDR1 XrPerformance.h). NaN / inf are invalid.
inline bool M29PerfDecode(uint64_t flags, float float_value, uint32_t uint_value, double* out) {
  double v = 0.0;
  if (flags & kM29PerfFloatValid) {
    v = double(float_value);
  } else if (flags & kM29PerfUintValid) {
    v = double(uint_value);
  } else {
    return false;
  }
  if (!std::isfinite(v)) return false;
  if (out) *out = v;
  return true;
}

enum M29PerfCounter : int {
  kM29PerfAppGpu = 0,
  kM29PerfCompGpu = 1,
  kM29PerfMtp = 2,
  kM29PerfSwMode = 3,
  kM29PerfDropped = 4,
  kM29PerfGpuUtil = 5,
  kM29PerfAppCpu = 6,
  kM29PerfCount = 7,
};
inline const char* M29PerfPath(int c) {
  static const char* const kPaths[kM29PerfCount] = {
      "/perfmetrics_meta/app/gpu_frametime",           "/perfmetrics_meta/compositor/gpu_frametime",
      "/perfmetrics_meta/app/motion_to_photon_latency", "/perfmetrics_meta/compositor/spacewarp_mode",
      "/perfmetrics_meta/compositor/dropped_frame_count", "/perfmetrics_meta/device/gpu_utilization",
      "/perfmetrics_meta/app/cpu_frametime"};
  return c >= 0 && c < kM29PerfCount ? kPaths[c] : "";
}
inline const char* M29PerfKey(int c) {
  static const char* const kKeys[kM29PerfCount] = {"app_gpu", "comp_gpu", "mtp",    "sw_mode",
                                                   "dropped", "gpu_util", "app_cpu"};
  return c >= 0 && c < kM29PerfCount ? kKeys[c] : "?";
}

// ------------------------------------------------------------------------------------------ M0 refresh --

// "rates 72.0 80.0 90.0 120.0 (current 72.0, 60 Hz offered: 0)" from the xrEnumerateDisplayRefreshRatesFB list.
inline int M29FormatRates(char* out, size_t size, const float* rates, uint32_t count, float current) {
  int written = std::snprintf(out, size, "rates");
  bool has60 = false;
  for (uint32_t i = 0; i < count && written > 0 && size_t(written) < size; ++i) {
    written += std::snprintf(out + written, size - size_t(written), " %.1f", double(rates[i]));
    if (std::fabs(rates[i] - 60.0f) < 0.5f) has60 = true;
  }
  if (written > 0 && size_t(written) < size)
    written += std::snprintf(out + written, size - size_t(written), " (current %.1f, 60 Hz offered: %d)",
                             double(current), has60 ? 1 : 0);
  return written;
}

// ------------------------------------------------------------------------------------------ P0 AppSW probe --

// The launch props (4.2). mode: debug.gta4.xr_appsw 0 off / 1 probe (zero MV, far depth) / 2 P2 camera motion
// vectors + depth (xr_appsw_logic.h); 3 (P3, not implemented) is refused to 2. skip: debug.gta4.xr_appsw_skip 1
// (default in mode 1) FRAME_SKIP on a repeat; 0 never (default in mode 2: P0 a1 vs a4, ASW 32 vs 57); 2 on every
// frame (negative control); 3 (mode 2 only) the bit / MV rule of P2 (xr_appsw_logic.h AppswReasonBit).
// topo: debug.gta4.xr_appsw_topo 0 (default) MV / depth arraySize 2 with the eye window; 1 a swapchain per eye,
// arraySize 1, rect from 0 (RDR1 / Meta); 2 = 1 + the colour per eye too (arm a6, copy path only). warpsets:
// debug.gta4.xr_appsw_warpsets 1 (default) / 2 alternating MV / depth sets (control a7).
struct M29AppswConfig {
  int mode = 0, skip = 1, topo = 0, warpsets = 1;
  bool refused_mode = false, refused_topo = false;  // a value was changed by the parser / resolver
  bool skip_set = false;  // xr_appsw_skip was given (unset: 1 in mode 1, 0 in mode 2)
};

// nullptr / "" = the prop is unset. Unknown values fall back to the default (and set refused_*).
inline M29AppswConfig M29AppswParse(const char* mode, const char* skip, const char* topo, const char* sets) {
  M29AppswConfig c;
  const auto value = [](const char* text, long fallback, bool* bad) {
    if (!text || !text[0]) return fallback;
    char* end = nullptr;
    const long v = std::strtol(text, &end, 10);
    if (end == text) {
      if (bad) *bad = true;
      return fallback;
    }
    return v;
  };
  bool bad_mode = false, bad_topo = false, bad_other = false;
  const long m = value(mode, 0, &bad_mode);
  c.mode = m == 1 ? 1 : m >= 2 ? 2 : 0;  // 2 is P2; 3 (P3) is refused to 2
  c.refused_mode = bad_mode || m >= 3 || m < 0;
  c.skip_set = skip && skip[0];
  const long k = value(skip, c.mode == 2 ? 0 : 1, &bad_other);
  // 3 = strict (xr_appsw_logic.h AppswReasonBit) only in mode 2; elsewhere 1 as before
  c.skip = (k == 0 || k == 2 || (k == 3 && c.mode == 2)) ? int(k) : 1;
  const long t = value(topo, 0, &bad_topo);
  c.topo = (t == 1 || t == 2) ? int(t) : 0;
  c.refused_topo = bad_topo || t < 0 || t > 2;
  const long w = value(sets, 1, &bad_other);
  c.warpsets = w == 2 ? 2 : 1;
  return c;
}

// The colour per eye (topo 2) needs today's copy path: with G3 (xr_g3 >= 1, its own swapchain flags) it is
// refused to topo 1.
// P2 (mode 2): refused to mode 1 under G3 mode 2 or 3 (G3 "srgb": P2 needs the copy path; skip back to mode 1's
// default 1 when unset); only topo 0 and one set: topo 1 / 2 -> 0 and warpsets 2 -> 1 (refused_topo).
inline M29AppswConfig M29AppswResolve(M29AppswConfig c, int g3_mode) {
  if (c.mode == 2 && (g3_mode == 2 || g3_mode == 3)) {
    c.mode = 1;
    c.refused_mode = true;
    if (!c.skip_set || c.skip == 3) c.skip = 1;
  }
  if (c.mode == 2) {
    if (c.topo != 0 || c.warpsets != 1) c.refused_topo = true;
    c.topo = 0;
    c.warpsets = 1;
    return c;
  }
  if (c.topo == 2 && g3_mode != 0) {
    c.topo = 1;
    c.refused_topo = true;
  }
  return c;
}

// G3 mode 3: the G3 mode the arm name reflects -- mode 3 names a2 / a3 only while it is live (its calibration
// passed); before that / after "not chosen" the session runs today's copy path (mode 0's name).
inline int M29G3ArmMode(int g3_mode, bool g3_live) { return (g3_mode == 3 && !g3_live) ? 0 : g3_mode; }

// Arm name of a config (4.2 table): a1 / a4 (skip 0) / s2 (skip 2) / a5 (topo 1) / a6 (topo 2) / a7 (2 sets);
// g3 1 = B1 (a2), 2 = B2 (a3) when G3 mode 2 or 3 is on. "a0" when AppSW is off.
inline const char* M29ArmName(const M29AppswConfig& c, int g3_mode, int g3_targets) {
  if (c.mode == 0) return "a0";
  if (c.mode == 2) return "p2";  // P2 (never with G3 mode 2 after M29AppswResolve)
  if (g3_mode == 2 || g3_mode == 3) return g3_targets == 1 ? "a2" : "a3";
  if (c.warpsets == 2) return "a7";
  if (c.topo == 2) return "a6";
  if (c.topo == 1) return "a5";
  if (c.skip == 0) return "a4";
  if (c.skip == 2) return "s2";
  return "a1";
}

// VkFormat numbers (vulkan_core.h; static_assert-ed in xr_m29.inc).
constexpr int64_t kM29FmtD16 = 124, kM29FmtX8D24 = 125, kM29FmtD32F = 126, kM29FmtD24S8 = 129,
                  kM29FmtD32FS8 = 130, kM29FmtRgba16F = 97;
// The depth swapchain format: the first of D24_UNORM_S8 -> X8_D24 -> D32F -> D16 -> D32F_S8 the runtime offers
// (4.1); 0 = none.
inline int64_t M29PickDepthFormat(const int64_t* offered, size_t count) {
  static const int64_t kOrder[] = {kM29FmtD24S8, kM29FmtX8D24, kM29FmtD32F, kM29FmtD16, kM29FmtD32FS8};
  for (int64_t want : kOrder)
    for (size_t i = 0; i < count; ++i)
      if (offered[i] == want) return want;
  return 0;
}
inline bool M29DepthHasStencil(int64_t format) { return format == kM29FmtD24S8 || format == kM29FmtD32FS8; }
inline bool M29Offered(const int64_t* offered, size_t count, int64_t format) {
  for (size_t i = 0; i < count; ++i)
    if (offered[i] == format) return true;
  return false;
}

struct M29Rect {
  int32_t x = 0, y = 0, w = 0, h = 0;
};
// The MV / depth sub-image of an eye. topo 0: the colour rect (eye window, colour swapchain px) scaled into the MV
// extent (outward rounding, clamped); topo 1: the whole MV image; topo 2: from 0 with the colour rect's extent
// scaled (the colour is copied to 0 as well). An empty / degenerate colour rect gives the whole MV image.
inline M29Rect M29MvRect(int topo, M29Rect color, uint32_t sw_w, uint32_t sw_h, uint32_t mv_w, uint32_t mv_h) {
  M29Rect full{0, 0, int32_t(mv_w), int32_t(mv_h)};
  if (topo == 1 || sw_w == 0 || sw_h == 0 || mv_w == 0 || mv_h == 0 || color.w <= 0 || color.h <= 0) return full;
  const double sx = double(mv_w) / double(sw_w), sy = double(mv_h) / double(sw_h);
  if (topo == 2) {
    const int32_t w = std::clamp(int32_t(std::ceil(double(color.w) * sx - 1e-9)), 1, int32_t(mv_w));
    const int32_t h = std::clamp(int32_t(std::ceil(double(color.h) * sy - 1e-9)), 1, int32_t(mv_h));
    return {0, 0, w, h};
  }
  const int32_t x0 = std::clamp(int32_t(std::floor(double(color.x) * sx + 1e-9)), 0, int32_t(mv_w) - 1);
  const int32_t y0 = std::clamp(int32_t(std::floor(double(color.y) * sy + 1e-9)), 0, int32_t(mv_h) - 1);
  const int32_t x1 = std::clamp(int32_t(std::ceil(double(color.x + color.w) * sx - 1e-9)), x0 + 1, int32_t(mv_w));
  const int32_t y1 = std::clamp(int32_t(std::ceil(double(color.y + color.h) * sy - 1e-9)), y0 + 1, int32_t(mv_h));
  return {x0, y0, x1 - x0, y1 - y0};
}

// FRAME_SKIP reasons (the "skip" counters of the XR present tail; 9.2: "repeat" = an XR frame without a new serial).
enum M29SkipReason : int {
  kM29SkipNone = 0,
  kM29SkipRepeat = 1,  // no new pair this XR frame
  kM29SkipWait = 2,    // a new pair but the next MV / depth set was not waited yet (prefetch timed out)
  kM29SkipMenu = 3,    // the VR menu is open (no scene to warp)
  kM29SkipAll = 4,     // skip 2: the bit on every frame (negative control)
  kM29SkipReasonCount = 5,
};
inline const char* M29SkipName(int reason) {
  static const char* const kNames[kM29SkipReasonCount] = {"none", "repeat", "wait", "menu", "all"};
  return reason >= 0 && reason < kM29SkipReasonCount ? kNames[reason] : "?";
}

struct M29FrameDecision {
  bool write = false;    // clear + release the waited set this frame (a new pair and the set is ready)
  bool chain = false;    // XrCompositionLayerSpaceWarpInfoFB on both projection views
  bool skip_bit = false; // XR_COMPOSITION_LAYER_SPACE_WARP_INFO_FRAME_SKIP_BIT_FB
  int reason = kM29SkipNone;
};

// One XR frame with a projection layer. `released`: some set was released before (the info can point at it).
inline M29FrameDecision M29Decide(int skip_mode, bool new_pair, bool set_ready, bool released, bool menu) {
  M29FrameDecision d;
  d.write = new_pair && set_ready;
  d.chain = released || d.write;
  if (!d.chain) return d;
  if (skip_mode == 2) {
    d.skip_bit = true;
    d.reason = kM29SkipAll;
  } else if (menu) {
    d.skip_bit = skip_mode == 1;
    d.reason = kM29SkipMenu;
  } else if (!new_pair) {
    d.skip_bit = skip_mode == 1;
    d.reason = kM29SkipRepeat;
  } else if (!d.write) {
    d.skip_bit = skip_mode == 1;
    d.reason = kM29SkipWait;
  }
  return d;
}

// the layer may name the colour swapchains per eye only when both hold the copy of the image the shared swapchain
// shows now (copy sequence numbers; 0 = none / failed). Otherwise the frame goes with the shared swapchain and
// the pose / rect / fov Frame built for it.
inline bool M29UseEyeColor(uint64_t eye0_seq, uint64_t eye1_seq, uint64_t shared_seq) {
  return shared_seq != 0 && eye0_seq == shared_seq && eye1_seq == shared_seq;
}

// The set the next new pair writes: sets alternate per written pair (warpsets 2 = control a7).
inline int M29NextSet(uint64_t written, int sets) { return sets == 2 ? int(written & 1u) : 0; }

// ONE wait budget per XR frame for every xrWaitSwapchainImage of the AppSW prefetch (after xrEndFrame). Timeout(now,
// cap): min(cap, what is left), 0 when nothing is left (a wait with timeout 0 only polls). `cut` counts the waits
// that got less than their cap.
struct M29WaitBudget {
  int64_t end_ns = 0;
  uint32_t cut = 0;
  void Start(int64_t now_ns, int64_t budget_ns) { end_ns = now_ns + std::max<int64_t>(budget_ns, 0); }
  int64_t Timeout(int64_t now_ns, int64_t cap_ns) {
    const int64_t left = end_ns - now_ns;
    const int64_t t = left <= 0 ? 0 : std::min(cap_ns, left);
    if (t < cap_ns) ++cut;
    return t;
  }
};

// One MV / depth swapchain's image: none -> acquired -> ready (waited) -> released (= none). Exactly one image is
// acquired at a time (an image whose wait timed out stays acquired and is waited again: releasing an unwaited image
// is XR_ERROR_CALL_ORDER_INVALID).
enum M29ImageState : int { kM29ImgNone = 0, kM29ImgAcquired = 1, kM29ImgReady = 2 };
struct M29ChainState {
  int state = kM29ImgNone;
  uint32_t index = 0;
  uint32_t acquire_fail = 0, wait_timeout = 0, released = 0;
  // Prefetch step (after xrEndFrame): what to call next. 0 nothing (ready), 1 acquire, 2 wait.
  int NextCall() const { return state == kM29ImgNone ? 1 : state == kM29ImgAcquired ? 2 : 0; }
  void Acquired(bool ok, uint32_t image) {
    if (state != kM29ImgNone) return;
    if (ok) {
      state = kM29ImgAcquired;
      index = image;
    } else {
      ++acquire_fail;
    }
  }
  void Waited(bool ok) {
    if (state != kM29ImgAcquired) return;
    if (ok) {
      state = kM29ImgReady;
    } else {
      ++wait_timeout;
    }
  }
  bool Ready() const { return state == kM29ImgReady; }
  // After the write's submit: release (only a ready image).
  bool Release() {
    if (state != kM29ImgReady) return false;
    state = kM29ImgNone;
    ++released;
    return true;
  }
};

// The game camera's change between two frames (view inverse rows: right, up, -front, position; row-major 4x4 as
// grcViewport+0x140). dp_m: |p_b - p_a| (game units = metres); da_deg: rotation angle of R_b R_a^T; out_dp: the
// translation vector (for |delta delta|).
inline void M29CameraDelta(const float a[16], const float b[16], double* dp_m, double* da_deg, double out_dp[3]) {
  const double dx = double(b[12]) - a[12], dy = double(b[13]) - a[13], dz = double(b[14]) - a[14];
  if (out_dp) {
    out_dp[0] = dx;
    out_dp[1] = dy;
    out_dp[2] = dz;
  }
  if (dp_m) *dp_m = std::sqrt(dx * dx + dy * dy + dz * dz);
  // trace(R_b R_a^T) = sum over the three basis rows of dot(row_i(b), row_i(a)).
  double trace = 0.0;
  for (int row = 0; row < 3; ++row)
    for (int k = 0; k < 3; ++k) trace += double(a[row * 4 + k]) * double(b[row * 4 + k]);
  const double c = std::clamp((trace - 1.0) * 0.5, -1.0, 1.0);
  if (da_deg) *da_deg = std::acos(c) * 57.29577951308232;
}
