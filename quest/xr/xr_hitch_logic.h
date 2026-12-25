// HCH (hitch probe). It looks for one-off drops at a spot while driving (as if there was no cache for that point), a
// couple of seconds when a car explodes, the tutorial street cameras down to 24 fps, Roman's room, cutscene jerks. The
// archived TDG logs show cold pipeline creations of 30-150 ms blocking the recorder (warm ~1 ms) and title-thread
// streaming bursts; the first-mission scenes were never logged. This probe names the cause of every long frame on the
// device, always on and
// cheap: per-frame relaxed counters (count / microseconds pairs, clock reads only around rare calls), cut at each
// title Present; a frame over the threshold prints ONE logcat line (tag GTA4XR) with its causes, and every 5 s a
// summary line counts the long frames by side and by top cause.
//
// Std only; host test quest/xr/tests/xr_hitch_tests.cpp (bash quest/xr/tests/run_xr_hitch_tests.sh). Exports:
// quest/xr/quest_hitch.h, implementation quest/xr/xr_hitch.inc (quest_xr.cpp). Props (re-read once a second):
//   debug.gta4.hitch 0      = off (every site: one relaxed load)        unset / other = on
//   debug.gta4.hitch_ms N   = the threshold in ms (default 40, clamped 10..1000)
//   debug.gta4.pipe_keys 1  = also one line per pipeline creation over 5 ms with its shader hashes (prewarm list)
//
// The hitch line (one per long frame, at most 5 per second; the rest counted as dropped in the summary):
//   hitch f=<frame> span=<1|2> pres=<ms>/<prev ms> cam=<max ms> rec=<max ms> fence=<ms> gpu=<kgsl busy %>
//     side=<gpu|rec|title|unexpl> top=<cause> | pipe rec=<n>/<ms> wait=<n>/<ms> bg=<n>/<ms> cold=<n> max=<ms>
//     | shreg <n> <ms> | texcap <n> <MB> <ms> cv=<n> | teximg <n> <ms> reuse=<n> retry=<n> | upl grow=<n> <ms>
//     | dpool <n> | ckpt <n> <ms> | strm <n> io <n> <MB> <ms> | cs=<0|1> car=<0|1> cls=<tdg class> thr=<ms>
//     | tcpu rnd=<ms> upd=<ms>/<ms> reccpu=<ms>/<ms> hand=<n>/<ms> qfull=<n>/<ms> lock=<n>/<ms> oth=<n>/<ms>
//       (STEADY: THIS frame's thread CPU and title waits, CpuSuffix)
// span: the counters cover this frame and the previous one (render-side costs land a frame late), or only this frame
// when the previous one was already printed. pres = title Present-to-Present interval; cam = the camera hook's longest
// frame-to-frame interval (the game update thread); rec = the longest recorder frame (RecordNativeFrame wall time);
// fence = recorder waits on the GPU (frame-slot fences). pipe rec = pipeline creations ON the recorder thread (sync:
// the frame waits), wait = the recorder waiting on the background compiler, bg = creations on other threads, cold =
// creations over 5 ms (any thread), max = the longest one.
//
// Side (first match): gpu (fence >= thr/2) | rec (rec > thr) | title (cam > thr, or texcap >= thr/2: the title's
// render thread copying texture payloads) | unexpl. Top cause: the largest ms among the frame-blocking costs
// pipe (rec + wait) / shreg / texcap / teximg / upl / fence, "none" under 5 ms.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

namespace quest_hitch {

enum Ctr : uint32_t {
  kPipeRecN = 0,  // pipeline creations on the recorder thread (graphics: the stereo wrapper; compute: nd helper)
  kPipeRecUs,
  kPipeWaitN,     // recorder waits on an in-flight background compile (Take(key, true))
  kPipeWaitUs,
  kPipeBgN,       // creations on any other thread (compile thread, title, XR)
  kPipeBgUs,
  kPipeColdN,     // creations over kColdUs, any thread
  kShRegN,        // RegisterShader (SMOL-V decode, post passes, modules)
  kShRegUs,
  kTexCapN,       // texture payload captures (CaptureTextureResourceUncached past the resource cache)
  kTexCapBytes,
  kTexCapUs,
  kTexCapConv,    // ... with CPU conversion
  kTexImgN,       // AllocateNativeTextureImage (pool reuse or dedicated vkAllocateMemory + vkCreateImage)
  kTexImgUs,
  kTexImgReuse,
  kTexImgRetry,   // allocation retries (each waits for the GPU)
  kUplGrowN,      // upload buffer on-demand growth (a new 16 MB host-visible block mid-frame)
  kUplGrowUs,
  kDpoolN,        // descriptor pools created
  kFenceN,        // recorder waits on a frame-slot fence (the GPU)
  kFenceUs,
  kCkptN,         // pipeline cache checkpoints (vkGetPipelineCacheData + write, writer thread)
  kCkptUs,
  kStrmN,         // streaming requests of an unloaded entry (title)
  kIoN,           // host file reads (disc image / host path)
  kIoBytes,
  kIoUs,
  kRecN,          // recorder frames
  kRecUs,
  kCamN,          // camera hook frames
  // TEXB: parts of kTexCapUs (gta4_quest_texb_texcap_sub). grow = payload resize (zero fill + reallocation copies),
  // cvt = the CPU block conversion loops, raw = the GPU-detile raw span copies, hash = content + identity hashes. The
  // rest of kTexCapUs is setup, the lock, the compare and the resource.
  kTexCapGrowUs,
  kTexCapCvtUs,
  kTexCapRawUs,
  kTexCapHashUs,
  // STEADY: is the title busy or waiting? Thread CPU clocks (CLOCK_THREAD_CPUTIME_ID, as
  // quest/deferred/nd_af_cpu.inc) and the title's blocking waits on the recorder.
  kTitleCpuUs,    // the title render thread (the one that calls Present): CPU time since its previous Present
  kUpdCpuUs,      // the game update thread (the camera hook): CPU time over its camera frames of this frame
  kCamWallUs,     // ... and the wall time of those camera frames (sum of the intervals kMaxCamUs maxes)
  kRecCpuUs,      // the recorder thread: CPU time inside RecordNativeFrame (the same span as kRecUs wall)
  kWaitPresN,     // the title blocked: gta4_native_max_queued_frames presents ahead (the recorder hand-off)
  kWaitPresUs,
  kWaitQueueN,    // the title blocked: the command queue full (kMaximumQueuedCommands)
  kWaitQueueUs,
  kWaitLockN,     // the title blocked on a synchronous texture lock (queue + the worker running it)
  kWaitLockUs,
  // fixz F2: waits that ended on a thread other than the title render thread (the thread of the latest Present,
  // RouteWait): printed as oth=, never part of hand / qfull / lock (TitleWaitUs).
  kWaitOtherN,
  kWaitOtherUs,
  kTitleCpuSkipN,  // frames whose kTitleCpuUs was skipped (0): the Present caller thread changed (PresentCpu)
  kCtrCount
};
enum Mx : uint32_t { kMaxPipeUs = 0, kMaxRecUs, kMaxCamUs, kMxCount };

constexpr uint64_t kColdUs = 5000;        // a creation over 5 ms = cold (a driver cache hit is ~1 ms on the Quest)
constexpr uint64_t kDefaultThrMs = 40;
constexpr uint64_t kPauseUs = 5000000;    // a Present gap over 5 s = pause / loading stall: not a frame

inline uint64_t ClampThrMs(long v) {
  if (v <= 0) return kDefaultThrMs;
  return uint64_t(std::clamp<long>(v, 10, 1000));
}
// The prop text of debug.gta4.hitch_ms (len <= 0: unset) -> ms.
inline uint64_t ThrFromProp(int len, const char* text) {
  if (len <= 0 || !text) return kDefaultThrMs;
  long v = 0;
  bool digit = false;
  for (const char* p = text; *p; ++p) {
    if (*p < '0' || *p > '9') return kDefaultThrMs;  // junk: the default, not a partial number
    digit = true;
    v = v * 10 + (*p - '0');
    if (v > 100000) break;
  }
  return digit ? ClampThrMs(v) : kDefaultThrMs;
}
// debug.gta4.hitch: only "0" turns the probe off.
inline bool OnFromProp(int len, const char* text) { return !(len == 1 && text && text[0] == '0'); }
// the one-off startup lines of the pipeline cache and the shader precompile are logged (GTA4XR, the same 'hitch
// <text>' form) whatever debug.gta4.hitch says: the headset checks and the sweep read them on a player's launch
// too. Everything else stays behind the probe switch.
inline bool AlwaysNote(const char* text) {
  if (!text) return false;
  for (const char* p : {"cache start:", "cache recipes:", "cache seed blob:", "cache boot proven:",
                        "precomp:"}) {
    size_t n = 0;
    while (p[n]) ++n;
    size_t i = 0;
    while (i < n && text[i] == p[i]) ++i;
    if (i == n) return true;
  }
  return false;
}

struct Frame {
  std::array<uint64_t, kCtrCount> c{};
  std::array<uint64_t, kMxCount> m{};
  uint64_t index = 0;
  uint64_t pres_us = 0;  // this frame's Present-to-Present interval
  bool cutscene = false, car = false;
  uint32_t cls = 0;      // TDG class of the moment (quest_tdg::Cls)
};

// cur + prev (span 2): sums of the counters, max of the maxes.
inline Frame Combine(const Frame& cur, const Frame& prev) {
  Frame f = cur;
  for (uint32_t i = 0; i < kCtrCount; ++i) f.c[i] += prev.c[i];
  for (uint32_t i = 0; i < kMxCount; ++i) f.m[i] = std::max(f.m[i], prev.m[i]);
  return f;
}

enum Side : uint32_t { kSideGpu = 0, kSideRec, kSideTitle, kSideUnexpl, kSideCount };
inline const char* SideName(uint32_t s) {
  static const char* const k[kSideCount] = {"gpu", "rec", "title", "unexpl"};
  return s < kSideCount ? k[s] : "?";
}
enum Cause : uint32_t { kCausePipe = 0, kCauseShreg, kCauseTexcap, kCauseTeximg, kCauseUpl, kCauseFence, kCauseNone,
                        kCauseCount };
inline const char* CauseName(uint32_t c) {
  static const char* const k[kCauseCount] = {"pipe", "shreg", "texcap", "teximg", "upl", "fence", "none"};
  return c < kCauseCount ? k[c] : "?";
}

inline Side SideOf(const Frame& f, uint64_t thr_us) {
  if (f.c[kFenceUs] * 2 >= thr_us) return kSideGpu;
  if (f.m[kMaxRecUs] > thr_us) return kSideRec;
  if (f.m[kMaxCamUs] > thr_us || f.c[kTexCapUs] * 2 >= thr_us) return kSideTitle;
  return kSideUnexpl;
}
inline Cause TopOf(const Frame& f) {
  const uint64_t v[kCauseNone] = {f.c[kPipeRecUs] + f.c[kPipeWaitUs], f.c[kShRegUs], f.c[kTexCapUs], f.c[kTexImgUs],
                                  f.c[kUplGrowUs], f.c[kFenceUs]};
  uint32_t best = kCauseNone;
  uint64_t best_us = kColdUs - 1;  // under 5 ms: none
  for (uint32_t i = 0; i < kCauseNone; ++i)
    if (v[i] > best_us) {
      best_us = v[i];
      best = i;
    }
  return Cause(best);
}
// STEADY (findings 0, the half-excess rule; the SceneAcc top28 / exms28 path only, the hitch f= top= field keeps
// TopOf): the frame's excess over the lock (ex_us) is labelled with TopOf's cause only when that cost is at least half
// the excess, else none - a 6 ms texture upload no longer takes the whole 90 ms of a 120 ms frame.
inline Cause TopOfEx(const Frame& f, uint64_t ex_us) {
  const Cause top = TopOf(f);
  if (top == kCauseNone) return top;
  const uint64_t v[kCauseNone] = {f.c[kPipeRecUs] + f.c[kPipeWaitUs], f.c[kShRegUs], f.c[kTexCapUs], f.c[kTexImgUs],
                                  f.c[kUplGrowUs], f.c[kFenceUs]};
  return v[top] * 2 >= ex_us ? top : kCauseNone;
}
// The title's blocking waits on the recorder side (hand-off + full queue + synchronous texture lock), microseconds.
inline uint64_t TitleWaitUs(const Frame& f) { return f.c[kWaitPresUs] + f.c[kWaitQueueUs] + f.c[kWaitLockUs]; }

// ---- fixz F2: the Present-side accounting (xr_hitch.inc HitchPresent / HitchWaitAdd) ----------------------
// A title wait (kWait{Pres,Queue,Lock}{N,Us}) that ends on a thread other than the title render thread (present_tid =
// the thread of the latest Present; 0 = no Present yet) goes to kWaitOther{N,Us} instead: it never counts as the
// render thread's hand / qfull / lock. Other counters pass unchanged.
inline void RouteWait(uint64_t present_tid, uint64_t tid, uint32_t* n_ctr, uint32_t* us_ctr) {
  if (present_tid && present_tid == tid) return;
  if (*n_ctr == kWaitPresN || *n_ctr == kWaitQueueN || *n_ctr == kWaitLockN) *n_ctr = kWaitOtherN;
  if (*us_ctr == kWaitPresUs || *us_ctr == kWaitQueueUs || *us_ctr == kWaitLockUs) *us_ctr = kWaitOtherUs;
}
// The render thread's CPU clock per Present. One state (not thread_local): a Present from a different caller thread
// than the previous one gives no CPU delta (Cut returns false: the frame's rnd is skipped and marked), instead of the
// new thread's clock minus its own stale reading of many frames ago.
struct PresentCpu {
  uint64_t tid = 0, last_cpu_us = 0;
  bool have = false;
  // tid / cpu_us: the caller thread and its CPU clock now (0 = the clock failed). *out = the CPU since the previous
  // Present on the same thread (0 when either reading is 0). false = no previous Present or another thread.
  bool Cut(uint64_t now_tid, uint64_t cpu_us, uint64_t* out) {
    const bool same = have && now_tid == tid;
    *out = same && last_cpu_us && cpu_us > last_cpu_us ? cpu_us - last_cpu_us : 0;
    tid = now_tid;
    last_cpu_us = cpu_us;
    have = true;
    return same;
  }
};
// A counted frame (pres_us = d > 0): the render thread's CPU (clamped to the Present interval; cpu_ok false = skipped,
// kTitleCpuSkipN = 1) and the title waits each clamped to the Present interval (a wait that began in the previous frame
// ends in this one with its whole length: never more than the frame).
inline void FinishPresentFrame(Frame& f, bool cpu_ok, uint64_t cpu_us) {
  f.c[kTitleCpuUs] = cpu_ok ? std::min(cpu_us, f.pres_us) : 0;
  f.c[kTitleCpuSkipN] = cpu_ok ? 0 : 1;
  for (const uint32_t i : {uint32_t(kWaitPresUs), uint32_t(kWaitQueueUs), uint32_t(kWaitLockUs)})
    f.c[i] = std::min(f.c[i], f.pres_us);
}
// frames minus skipped ones (the rnd CPU's denominator; never below 0)
inline uint64_t RndFrames(uint64_t frames, uint64_t skipped) { return frames > skipped ? frames - skipped : 0; }
// Over the threshold: the Present interval, the longest recorder frame or the longest camera frame of this frame.
inline bool IsHitch(const Frame& f, uint64_t thr_us) {
  return f.pres_us > thr_us || f.m[kMaxRecUs] > thr_us || f.m[kMaxCamUs] > thr_us;
}

inline double Ms(uint64_t us) { return double(us) / 1000.0; }
inline double Mb(uint64_t bytes) { return double(bytes) / (1024.0 * 1024.0); }

// gpu_busy < 0: not read ("-").
inline std::string HitchLine(const Frame& span, uint32_t span_frames, uint64_t prev_pres_us, int gpu_busy,
                             uint64_t thr_us, const char* cls_name) {
  const auto& c = span.c;
  const auto& m = span.m;
  char gpu[16];
  if (gpu_busy >= 0)
    std::snprintf(gpu, sizeof(gpu), "%d%%", gpu_busy);
  else
    std::snprintf(gpu, sizeof(gpu), "-");
  char b[1000];
  std::snprintf(
      b, sizeof(b),
      "hitch f=%llu span=%u pres=%.1f/%.1f cam=%.1f rec=%.1f fence=%.1f gpu=%s side=%s top=%s | pipe rec=%llu/%.1f "
      "wait=%llu/%.1f bg=%llu/%.1f cold=%llu max=%.1f | shreg %llu %.1f | texcap %llu %.2fMB %.1f cv=%llu "
      "sub=%.1f/%.1f/%.1f/%.1f | teximg "
      "%llu %.1f reuse=%llu retry=%llu | upl grow=%llu %.1f | dpool %llu | ckpt %llu %.1f | strm %llu io %llu %.2fMB "
      "%.1f | cs=%d car=%d cls=%s thr=%llu",
      (unsigned long long)span.index, span_frames, Ms(span.pres_us), Ms(prev_pres_us), Ms(m[kMaxCamUs]),
      Ms(m[kMaxRecUs]), Ms(c[kFenceUs]), gpu, SideName(SideOf(span, thr_us)), CauseName(TopOf(span)),
      (unsigned long long)c[kPipeRecN], Ms(c[kPipeRecUs]), (unsigned long long)c[kPipeWaitN], Ms(c[kPipeWaitUs]),
      (unsigned long long)c[kPipeBgN], Ms(c[kPipeBgUs]), (unsigned long long)c[kPipeColdN], Ms(m[kMaxPipeUs]),
      (unsigned long long)c[kShRegN], Ms(c[kShRegUs]), (unsigned long long)c[kTexCapN], Mb(c[kTexCapBytes]),
      Ms(c[kTexCapUs]), (unsigned long long)c[kTexCapConv], Ms(c[kTexCapGrowUs]), Ms(c[kTexCapCvtUs]),
      Ms(c[kTexCapRawUs]), Ms(c[kTexCapHashUs]), (unsigned long long)c[kTexImgN], Ms(c[kTexImgUs]),
      (unsigned long long)c[kTexImgReuse], (unsigned long long)c[kTexImgRetry], (unsigned long long)c[kUplGrowN],
      Ms(c[kUplGrowUs]), (unsigned long long)c[kDpoolN], (unsigned long long)c[kCkptN], Ms(c[kCkptUs]),
      (unsigned long long)c[kStrmN], (unsigned long long)c[kIoN], Mb(c[kIoBytes]), Ms(c[kIoUs]),
      span.cutscene ? 1 : 0, span.car ? 1 : 0, cls_name ? cls_name : "?", (unsigned long long)(thr_us / 1000));
  return b;
}

// STEADY: the hitch f= tail of THIS frame (cur, never the span: the CPU clocks are per frame), appended after thr=
// (before the scene suffix):
//   | tcpu rnd=<ms> upd=<cpu ms>/<wall ms> reccpu=<ms>/<wall ms> hand=<n>/<ms> qfull=<n>/<ms> lock=<n>/<ms>
//     oth=<n>/<ms>
// rnd= is "-" when the frame's render CPU was skipped (the Present caller thread changed, PresentCpu); reccpu = the
// recorder frames that ended inside this title frame (0..2, usually 1; they record the previous title frame: one late);
// oth = title waits that ended on another thread than the render thread (RouteWait; not in hand / qfull / lock).
inline std::string CpuSuffix(const Frame& f) {
  const auto& c = f.c;
  char rnd[24];
  if (c[kTitleCpuSkipN])
    std::snprintf(rnd, sizeof(rnd), "-");
  else
    std::snprintf(rnd, sizeof(rnd), "%.1f", Ms(c[kTitleCpuUs]));
  char b[260];
  std::snprintf(b, sizeof(b),
                " | tcpu rnd=%s upd=%.1f/%.1f reccpu=%.1f/%.1f hand=%llu/%.1f qfull=%llu/%.1f lock=%llu/%.1f oth=%llu/%.1f",
                rnd, Ms(c[kUpdCpuUs]), Ms(c[kCamWallUs]), Ms(c[kRecCpuUs]), Ms(c[kRecUs]),
                (unsigned long long)c[kWaitPresN], Ms(c[kWaitPresUs]), (unsigned long long)c[kWaitQueueN],
                Ms(c[kWaitQueueUs]), (unsigned long long)c[kWaitLockN], Ms(c[kWaitLockUs]),
                (unsigned long long)c[kWaitOtherN], Ms(c[kWaitOtherUs]));
  return b;
}

// The per-Present state machine (title render thread only; no locks).
class Probe {
 public:
  struct Verdict {
    bool hitch = false;     // this frame is over the threshold (counted)
    bool print = false;     // ... and its line passes the rate limit
    uint32_t span_frames = 1;
    Frame span;             // the counters the line covers
    uint64_t prev_pres_us = 0;
  };

  void SetThr(uint64_t thr_us) { thr_us_ = thr_us; }
  uint64_t Thr() const { return thr_us_; }
  void SetMaxLinesPerSecond(uint32_t n) { max_lines_ = n; }

  // One finished frame (counters cut at its Present). now_us: monotonic.
  Verdict OnFrame(const Frame& cur, int64_t now_us) {
    Verdict v;
    if (!window_start_us_) window_start_us_ = now_us;
    ++w_frames_;
    for (uint32_t i = 0; i < kCtrCount; ++i) w_.c[i] += cur.c[i];
    for (uint32_t i = 0; i < kMxCount; ++i) w_.m[i] = std::max(w_.m[i], cur.m[i]);
    v.hitch = IsHitch(cur, thr_us_);
    v.prev_pres_us = have_prev_ ? prev_.pres_us : 0;
    if (v.hitch) {
      const bool span2 = have_prev_ && !prev_printed_;
      v.span = span2 ? Combine(cur, prev_) : cur;
      v.span.pres_us = cur.pres_us;
      v.span.index = cur.index;
      v.span.cutscene = cur.cutscene || (span2 && prev_.cutscene);
      v.span.car = cur.car;
      v.span.cls = cur.cls;
      v.span_frames = span2 ? 2 : 1;
      ++w_over_;
      const Side s = SideOf(v.span, thr_us_);
      ++w_side_[s];
      ++w_top_[TopOf(v.span)];
      w_worst_us_ = std::max(w_worst_us_, std::max(cur.pres_us, std::max(cur.m[kMaxRecUs], cur.m[kMaxCamUs])));
      // rate limit: at most max_lines_ per 1 s bucket
      if (now_us - bucket_start_us_ >= 1000000 || now_us < bucket_start_us_) {
        bucket_start_us_ = now_us;
        bucket_lines_ = 0;
      }
      if (bucket_lines_ < max_lines_) {
        ++bucket_lines_;
        v.print = true;
        ++w_lines_;
      } else {
        ++w_dropped_;
      }
    }
    prev_ = cur;
    have_prev_ = true;
    prev_printed_ = v.print;
    return v;
  }

  // A pause (Present gap over kPauseUs) or a switch: the previous frame is no span partner any more.
  void Break() {
    have_prev_ = false;
    prev_printed_ = false;
  }

  bool SummaryDue(int64_t now_us) const { return window_start_us_ && now_us - window_start_us_ >= 5000000; }

  // The 5 s line; resets the window. Empty when the window had no frame.
  std::string TakeSummary(int64_t now_us) {
    std::string out;
    if (w_frames_) {
      ++window_;
      const auto& c = w_.c;
      char b[1200];
      std::snprintf(
          b, sizeof(b),
          "hitch sum w=%llu thr=%llu frames=%llu over=%llu gpu/rec/title/unexpl=%llu/%llu/%llu/%llu "
          "top pipe/shreg/texcap/teximg/upl/fence/none=%llu/%llu/%llu/%llu/%llu/%llu/%llu lines=%llu dropped=%llu "
          "worst=%.1f | all pipe rec=%llu/%.1f wait=%llu/%.1f bg=%llu/%.1f cold=%llu max=%.1f shreg=%llu/%.1f "
          "texcap=%llu/%.1fMB/%.1f teximg=%llu/%.1f retry=%llu upl=%llu dpool=%llu fence=%.1f ckpt=%llu/%.1f "
          "strm=%llu io=%.1fMB/%.1f rec=%.2f | tcpu rnd=%.2f upd=%.2f reccpu=%.2f hand=%.2f qfull=%.2f lock=%.2f "
          "oth=%.2f rskip=%llu",
          (unsigned long long)window_, (unsigned long long)(thr_us_ / 1000), (unsigned long long)w_frames_,
          (unsigned long long)w_over_, (unsigned long long)w_side_[kSideGpu], (unsigned long long)w_side_[kSideRec],
          (unsigned long long)w_side_[kSideTitle], (unsigned long long)w_side_[kSideUnexpl],
          (unsigned long long)w_top_[kCausePipe], (unsigned long long)w_top_[kCauseShreg],
          (unsigned long long)w_top_[kCauseTexcap], (unsigned long long)w_top_[kCauseTeximg],
          (unsigned long long)w_top_[kCauseUpl], (unsigned long long)w_top_[kCauseFence],
          (unsigned long long)w_top_[kCauseNone], (unsigned long long)w_lines_, (unsigned long long)w_dropped_,
          Ms(w_worst_us_), (unsigned long long)c[kPipeRecN], Ms(c[kPipeRecUs]), (unsigned long long)c[kPipeWaitN],
          Ms(c[kPipeWaitUs]), (unsigned long long)c[kPipeBgN], Ms(c[kPipeBgUs]), (unsigned long long)c[kPipeColdN],
          Ms(w_.m[kMaxPipeUs]), (unsigned long long)c[kShRegN], Ms(c[kShRegUs]), (unsigned long long)c[kTexCapN],
          Mb(c[kTexCapBytes]), Ms(c[kTexCapUs]), (unsigned long long)c[kTexImgN], Ms(c[kTexImgUs]),
          (unsigned long long)c[kTexImgRetry], (unsigned long long)c[kUplGrowN], (unsigned long long)c[kDpoolN],
          Ms(c[kFenceUs]), (unsigned long long)c[kCkptN], Ms(c[kCkptUs]), (unsigned long long)c[kStrmN],
          Mb(c[kIoBytes]), Ms(c[kIoUs]), c[kRecN] ? Ms(c[kRecUs]) / double(c[kRecN]) : 0.0,
          RndFrames(w_frames_, c[kTitleCpuSkipN]) ? Ms(c[kTitleCpuUs]) / double(RndFrames(w_frames_, c[kTitleCpuSkipN]))
                                                  : 0.0,
          Ms(c[kUpdCpuUs]) / double(w_frames_), c[kRecN] ? Ms(c[kRecCpuUs]) / double(c[kRecN]) : 0.0,
          Ms(c[kWaitPresUs]) / double(w_frames_), Ms(c[kWaitQueueUs]) / double(w_frames_),
          Ms(c[kWaitLockUs]) / double(w_frames_), Ms(c[kWaitOtherUs]) / double(w_frames_),
          (unsigned long long)c[kTitleCpuSkipN]);
      out = b;
    }
    ResetWindow(now_us);
    return out;
  }

  void ResetWindow(int64_t now_us) {
    window_start_us_ = now_us;
    w_ = Frame{};
    w_frames_ = w_over_ = w_lines_ = w_dropped_ = w_worst_us_ = 0;
    w_side_.fill(0);
    w_top_.fill(0);
  }

  // (tests)
  uint64_t WindowOver() const { return w_over_; }
  uint64_t WindowDropped() const { return w_dropped_; }
  uint64_t WindowSide(uint32_t s) const { return s < kSideCount ? w_side_[s] : 0; }
  uint64_t WindowTop(uint32_t c) const { return c < kCauseCount ? w_top_[c] : 0; }

 private:
  uint64_t thr_us_ = kDefaultThrMs * 1000;
  uint32_t max_lines_ = 5;
  Frame prev_{};
  bool have_prev_ = false, prev_printed_ = false;
  int64_t bucket_start_us_ = 0;
  uint32_t bucket_lines_ = 0;
  // the 5 s window
  int64_t window_start_us_ = 0;
  uint64_t window_ = 0;
  Frame w_{};
  uint64_t w_frames_ = 0, w_over_ = 0, w_lines_ = 0, w_dropped_ = 0, w_worst_us_ = 0;
  std::array<uint64_t, kSideCount> w_side_{};
  std::array<uint64_t, kCauseCount> w_top_{};
};

// debug.gta4.pipe_keys: one line per creation over kColdUs, at most `per_s` a second (the rest counted).
struct KeyLimiter {
  int64_t bucket_start_us = 0;
  uint32_t lines = 0;
  uint64_t dropped = 0;
  bool Allow(int64_t now_us, uint32_t per_s = 20) {
    if (now_us - bucket_start_us >= 1000000 || now_us < bucket_start_us) {
      bucket_start_us = now_us;
      lines = 0;
    }
    if (lines < per_s) {
      ++lines;
      return true;
    }
    ++dropped;
    return false;
  }
};

// ---- CUTSWEEP: per-scene attribution --------------------------------
// The sweep driver (quest/vr/gta4_vr_sweep.cpp, debug.gta4.cutsweep) tags the frames of the scene it plays. With no
// scene (seq 0, every player's game) nothing below runs: the hitch f= / hitch sum lines are byte-identical.
//   hitch f= ... | scn=<idx>.<c|w|n> q=<seq> ph=<gate|setup|load|play|settle|cam> ct=<ms> sec=<n> scr=<0|1> ld=<0|1>
//   hitch scene ...   one line per scene pass and phase (SceneAcc::Line), printed at the first Present after the phase;
//                     STEADY tails: | pair ex28p= o28p= pairs= alt= r1= camf= nocam= | tcpu (ms per counted frame) |
//                     tcpu28 (ms per over-27.8 frame, the frame alone); side28 has 8 entries (+hand/upd/rnd); top28 /
//                     exms28 follow the half-excess rule (TopOfEx). fixz F2: tcpu / tcpu28 end with oth= (waits on
//                     other threads, ms per frame) rskip= (frames whose render CPU was skipped; rnd= is averaged over
//                     the other frames). reccpu = per title frame, the recorder frames that ended inside it (0..2, one
//                     late), not per recorder frame
//   XR scene ...      one line per scene pass (XrSceneAcc::Line), XR thread
// Fixed 27.8 ms rule (the 36 fps lock), independent of debug.gta4.hitch_ms. Loading-screen frames (ld=1) are counted
// apart (ld_frames=) and never enter the histogram / percentiles / excess.
// kPhCam: a LIVE pass's own scripted camera segment inside its play state (the sweep driver's TagPhase); play and cam
// alternate within one pass and each keeps ONE accumulator for the pass (SceneAccSet).
enum ScenePhase : uint32_t { kPhNone = 0, kPhGate, kPhSetup, kPhLoad, kPhPlay, kPhSettle, kPhCam, kPhCount };
inline const char* PhaseName(uint32_t p) {
  static const char* const k[kPhCount] = {"-", "gate", "setup", "load", "play", "settle", "cam"};
  return p < kPhCount ? k[p] : "?";
}
// pass 1 = cold 'c', 2 = warm 'w', 3..9 = the digit.
inline char PassChar(uint32_t pass) {
  return pass == 1 ? 'c' : pass == 2 ? 'w' : (pass >= 3 && pass <= 9) ? char('0' + pass) : '?';
}

struct SceneTag {
  uint32_t seq = 0;  // the sweep's pass counter of this launch (1, 2, ...); 0 = no scene
  int32_t idx = -1;  // plan row index (-1: a direct trigger without a plan row)
  uint32_t pass = 0;
  uint32_t phase = kPhNone;
  int32_t ct_ms = -1;  // GET_CUTSCENE_TIME (f32 0x82B96F08) while a cutscene plays, else -1
  int32_t sec = -1;    // GET_CUTSCENE_SECTION_PLAYING (u32 0x82B96F14) while a cutscene plays, else -1
  bool scr = false;    // ACTIVATE_SCRIPTED_CAMS(1) last seen
  bool ld = false;     // the game's loading screen (u8 0x831D5335)
};
// The hitch f= suffix ("" without a scene).
inline std::string SceneSuffix(const SceneTag& t) {
  if (!t.seq) return {};
  char b[160];
  std::snprintf(b, sizeof(b), " | scn=%d.%c q=%u ph=%s ct=%d sec=%d scr=%d ld=%d", int(t.idx), PassChar(t.pass),
                unsigned(t.seq), PhaseName(t.phase), int(t.ct_ms), int(t.sec), t.scr ? 1 : 0, t.ld ? 1 : 0);
  return b;
}

constexpr uint64_t kLockUs = 27800;  // 36 fps
constexpr uint32_t kHistBuckets = 10;
// Bucket upper edges (inclusive): 13.9 / 16.7 / 20 / 27.8 / 33.3 / 40 / 50 / 100 / 250 ms, then > 250.
constexpr uint64_t kHistEdgesUs[kHistBuckets - 1] = {13900, 16700, 20000, 27800, 33300, 40000, 50000, 100000, 250000};
inline uint32_t HistBucket(uint64_t us) {
  for (uint32_t i = 0; i < kHistBuckets - 1; ++i)
    if (us <= kHistEdgesUs[i]) return i;
  return kHistBuckets - 1;
}

// The scene side split: gpu / rec / title / trd (the title's render thread: shader registration or texture payload
// copies >= thr/2, R3 b - the old SideOf calls these title or unexpl) / unexpl. The old SideOf is untouched.
// STEADY: three more sides, appended (the old five keep their index and stay first in the line; old 5-entry lines
// still parse), checked on `cur` = this frame alone (the CPU clocks and the waits are per frame; nullptr = f), after
// gpu / rec / trd and before title:
//   hand  the title render thread blocked on the recorder side (TitleWaitUs: hand-off + full queue + texture lock)
//         >= thr/2
//   upd   the update thread's camera frame was long (cam > thr) AND it was on CPU >= 3/4 of its camera wall (busy)
//   rnd   the title render thread was on CPU >= 3/4 of this Present interval (busy)
// so title now = a long camera frame with the update thread mostly OFF CPU (waiting or preempted), and unexpl = no
// side (neither thread busy, no wait over thr/2: small excess or preemption).
// fixz F1: upd and title look at the SAME camera frame. The span's longest camera frame (title's f.m[kMaxCamUs] = max
// of cur and prev) may have been hooked in the previous Present; upd is then judged on that frame's update CPU /
// camera wall (CamFrameOf: prev when its longest camera frame is longer, cur on a tie), so title only means a long
// camera frame with the update thread mostly off CPU. prev nullptr = cur alone. rnd is not judged on a frame whose
// render CPU was skipped (kTitleCpuSkipN, fixz F2).
enum SideExt : uint32_t { kSxGpu = 0, kSxRec, kSxTitle, kSxTrd, kSxUnexpl, kSxHand, kSxUpd, kSxRnd, kSxCount };
inline const char* SideExtName(uint32_t s) {
  static const char* const k[kSxCount] = {"gpu", "rec", "title", "trd", "unexpl", "hand", "upd", "rnd"};
  return s < kSxCount ? k[s] : "?";
}
inline const Frame& CamFrameOf(const Frame& cur, const Frame* prev) {
  return prev && prev->m[kMaxCamUs] > cur.m[kMaxCamUs] ? *prev : cur;
}
inline uint32_t SideOfExt(const Frame& f, uint64_t thr_us, const Frame* cur = nullptr, const Frame* prev = nullptr) {
  const Frame& u = cur ? *cur : f;
  const Frame& cf = CamFrameOf(u, cur ? prev : nullptr);
  if (f.c[kFenceUs] * 2 >= thr_us) return kSxGpu;
  if (f.m[kMaxRecUs] > thr_us) return kSxRec;
  if (f.c[kShRegUs] * 2 >= thr_us || f.c[kTexCapUs] * 2 >= thr_us) return kSxTrd;
  if (TitleWaitUs(u) * 2 >= thr_us) return kSxHand;
  if (cf.m[kMaxCamUs] > thr_us && cf.c[kCamWallUs] && cf.c[kUpdCpuUs] * 4 >= cf.c[kCamWallUs] * 3) return kSxUpd;
  if (!u.c[kTitleCpuSkipN] && u.pres_us && u.c[kTitleCpuUs] * 4 >= u.pres_us * 3) return kSxRnd;
  if (f.m[kMaxCamUs] > thr_us) return kSxTitle;
  return kSxUnexpl;
}

// Nearest-rank percentile of sorted values (0 when empty).
inline uint64_t PercentileUs(const std::vector<uint32_t>& sorted, uint32_t pct) {
  if (sorted.empty()) return 0;
  size_t rank = (sorted.size() * pct + 99) / 100;  // ceil(n * p / 100)
  if (rank < 1) rank = 1;
  if (rank > sorted.size()) rank = sorted.size();
  return sorted[rank - 1];
}

// One scene pass + phase (title render thread only).
class SceneAcc {
 public:
  static constexpr size_t kMaxSamples = 262144;  // ~2 h at 36 fps
  static constexpr uint32_t kMaxSections = 16;

  bool IsOpen() const { return open_; }
  uint32_t Seq() const { return tag_.seq; }
  uint32_t Phase() const { return tag_.phase; }
  // A tag (seq, phase) change closes the open phase (the caller prints Line first) and opens the next one.
  bool Matches(const SceneTag& t) const { return open_ && t.seq == tag_.seq && t.phase == tag_.phase; }

  void Open(const SceneTag& t, const std::string& name, int64_t now_us) {
    *this = SceneAcc{};
    open_ = true;
    tag_ = t;
    name_ = name;
    open_us_ = now_us;
  }
  void Close() { *this = SceneAcc{}; }
  // (live-1220) SceneAccSet: the play / cam accumulators of one LIVE pass take turns. A paused one gets no frame and its
  // ms= (the wall time) leaves the paused time out. Never paused (every other phase): the line is unchanged.
  void Pause(int64_t now_us) {
    if (!open_ || paused_) return;
    paused_ = true;
    pause_t0_us_ = now_us;
  }
  void Resume(int64_t now_us) {
    if (!paused_) return;
    paused_ = false;
    paused_us_ += uint64_t(now_us > pause_t0_us_ ? now_us - pause_t0_us_ : 0);
  }
  bool Paused() const { return paused_; }

  // One counted frame (the caller's Frame, cut at its Present). prev: the previous counted frame or nullptr (render-side
  // costs land a frame late: an over-27.8 frame is classified on cur + prev). dropped: its hitch f= line hit the limit.
  void OnFrame(const Frame& cur, const Frame* prev, bool ld, int32_t ct_ms, int32_t sec, bool dropped) {
    if (!open_) return;
    if (dropped) ++dropped_;
    if (ld) {
      ++ld_frames_;
      pair_prev_us_ = 0;  // (a loading frame breaks the pair chain)
      return;
    }
    ++frames_;
    const uint64_t us = cur.pres_us;
    span_us_ += us;
    if (!cur.c[kCamN]) ++nocam_;
    // STEADY pair metric (36 on 72 Hz: a long frame paid back by its neighbour keeps the XR grid): sliding pairs of
    // adjacent counted frames (prev != nullptr and no loading frame between them).
    if (!prev) pair_prev_us_ = 0;
    if (pair_prev_us_) {
      const uint64_t a = pair_prev_us_, pr = a + us;
      ++pairs_;
      if (pr > 2 * kLockUs) {
        ++o28p_;
        ex28p_us_ += pr - 2 * kLockUs;
      }
      if ((a > kLockUs) != (us > kLockUs) && pr <= 2 * kLockUs) ++alt_;
      const double x = Ms(a), y = Ms(us);
      sa_ += x;
      sb_ += y;
      saa_ += x * x;
      sbb_ += y * y;
      sab_ += x * y;
    }
    pair_prev_us_ = us ? us : 1;
    ++hist_[HistBucket(us)];
    if (samples_.size() < kMaxSamples) samples_.push_back(uint32_t(std::min<uint64_t>(us, 0xFFFFFFFFu)));
    if (us > worst_us_) {
      worst_us_ = us;
      worst_ct_ = ct_ms;
    }
    for (uint32_t i = 0; i < kCtrCount; ++i) all_.c[i] += cur.c[i];
    for (uint32_t i = 0; i < kMxCount; ++i) all_.m[i] = std::max(all_.m[i], cur.m[i]);
    if (sec >= 0) NoteSection(sec, us);
    if (us > kLockUs) {
      ++o28_;
      if (us > 40000) ++o40_;
      if (us > 100000) ++o100_;
      const uint64_t ex = us - kLockUs;
      ex28_us_ += ex;
      const Frame span = prev ? Combine(cur, *prev) : cur;
      ++side_[SideOfExt(span, kLockUs, &cur, prev)];
      const Cause top = TopOfEx(span, ex);  // the half-excess rule (findings 0)
      ++top_[top];
      exms_[top] += ex;
      for (uint32_t i = 0; i < kCtrCount; ++i) over_.c[i] += cur.c[i];  // this frame alone (tcpu28)
      over_.pres_us += us;
    }
  }

  uint64_t Frames() const { return frames_; }
  uint64_t LdFrames() const { return ld_frames_; }
  uint64_t Over28() const { return o28_; }
  uint64_t Ex28Us() const { return ex28_us_; }
  uint64_t Hist(uint32_t b) const { return b < kHistBuckets ? hist_[b] : 0; }
  uint64_t Side(uint32_t s) const { return s < kSxCount ? side_[s] : 0; }
  uint64_t TopCount(uint32_t c) const { return c < kCauseCount ? top_[c] : 0; }
  uint64_t TopExUs(uint32_t c) const { return c < kCauseCount ? exms_[c] : 0; }
  uint64_t Pairs() const { return pairs_; }
  uint64_t Over28Pairs() const { return o28p_; }
  uint64_t Ex28PairUs() const { return ex28p_us_ / 2; }  // halved: the per-frame ex28 scale
  uint64_t Alt() const { return alt_; }
  uint64_t NoCam() const { return nocam_; }
  // Pearson lag-1 correlation of adjacent frame times over the pairs (0: under 3 pairs or no variance).
  double R1() const {
    if (pairs_ < 3) return 0.0;
    const double n = double(pairs_);
    const double cov = sab_ - sa_ * sb_ / n, va = saa_ - sa_ * sa_ / n, vb = sbb_ - sb_ * sb_ / n;
    if (va <= 1e-9 || vb <= 1e-9) return 0.0;
    return cov / std::sqrt(va * vb);
  }

  // "" when the phase had no frame at all (counted or loading).
  std::string Line(int64_t now_us) const {
    if (!open_ || (!frames_ && !ld_frames_)) return {};
    std::vector<uint32_t> s = samples_;
    std::sort(s.begin(), s.end());
    std::string sec;
    for (uint32_t i = 0; i < nsec_; ++i) {
      char t[32];
      std::snprintf(t, sizeof(t), "%s%d:%.1f", i ? "," : "", int(sec_[i].sec), Ms(sec_[i].worst_us));
      sec += t;
    }
    if (sec.empty()) sec = "-";
    const auto& c = all_.c;
    const auto& o = over_;
    char b[2400];
    std::snprintf(
        b, sizeof(b),
        "hitch scene i=%d pass=%c q=%u ph=%s name=%s frames=%llu ld_frames=%llu ms=%.0f span=%.0f "
        "hist=%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu o28=%llu o40=%llu o100=%llu p50=%.1f p90=%.1f p99=%.1f "
        "worst=%.1f@ct%d ex28=%.1f side28 gpu/rec/title/trd/unexpl/hand/upd/rnd=%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu "
        "top28 pipe/shreg/texcap/teximg/upl/fence/none=%llu/%llu/%llu/%llu/%llu/%llu/%llu "
        "exms28 pipe/shreg/texcap/teximg/upl/fence/none=%.1f/%.1f/%.1f/%.1f/%.1f/%.1f/%.1f | all pipe rec=%llu/%.1f "
        "wait=%llu/%.1f bg=%llu/%.1f cold=%llu max=%.1f shreg=%llu/%.1f texcap=%llu/%.2f/%.1f/cv%llu "
        "texsub=%.1f/%.1f/%.1f/%.1f teximg=%llu/%.1f "
        "upl=%llu/%.1f dpool=%llu ckpt=%llu/%.1f strm=%llu io=%.2f/%.1f fence=%.1f | sec_worst=%s | dropped_lines=%llu"
        " | pair ex28p=%.1f o28p=%llu pairs=%llu alt=%llu r1=%.2f camf=%llu nocam=%llu"
        " | tcpu rnd=%.2f upd=%.2f/%.2f reccpu=%.2f/%.2f hand=%.2f qfull=%.2f lock=%.2f oth=%.2f rskip=%llu"
        " | tcpu28 n=%llu pres=%.2f rnd=%.2f upd=%.2f/%.2f reccpu=%.2f/%.2f hand=%.2f qfull=%.2f lock=%.2f oth=%.2f"
        " rskip=%llu",
        int(tag_.idx), PassChar(tag_.pass), unsigned(tag_.seq), PhaseName(tag_.phase), name_.empty() ? "-" : name_.c_str(),
        U(frames_), U(ld_frames_), Ms(WallUs(now_us)), Ms(span_us_), U(hist_[0]),
        U(hist_[1]), U(hist_[2]), U(hist_[3]), U(hist_[4]), U(hist_[5]), U(hist_[6]), U(hist_[7]), U(hist_[8]),
        U(hist_[9]), U(o28_), U(o40_), U(o100_), Ms(PercentileUs(s, 50)), Ms(PercentileUs(s, 90)),
        Ms(PercentileUs(s, 99)), Ms(worst_us_), int(worst_ct_), Ms(ex28_us_), U(side_[kSxGpu]), U(side_[kSxRec]),
        U(side_[kSxTitle]), U(side_[kSxTrd]), U(side_[kSxUnexpl]), U(side_[kSxHand]), U(side_[kSxUpd]),
        U(side_[kSxRnd]), U(top_[kCausePipe]), U(top_[kCauseShreg]),
        U(top_[kCauseTexcap]), U(top_[kCauseTeximg]), U(top_[kCauseUpl]), U(top_[kCauseFence]), U(top_[kCauseNone]),
        Ms(exms_[kCausePipe]), Ms(exms_[kCauseShreg]), Ms(exms_[kCauseTexcap]), Ms(exms_[kCauseTeximg]),
        Ms(exms_[kCauseUpl]), Ms(exms_[kCauseFence]), Ms(exms_[kCauseNone]), U(c[kPipeRecN]), Ms(c[kPipeRecUs]),
        U(c[kPipeWaitN]), Ms(c[kPipeWaitUs]), U(c[kPipeBgN]), Ms(c[kPipeBgUs]), U(c[kPipeColdN]),
        Ms(all_.m[kMaxPipeUs]), U(c[kShRegN]), Ms(c[kShRegUs]), U(c[kTexCapN]), Mb(c[kTexCapBytes]), Ms(c[kTexCapUs]),
        U(c[kTexCapConv]), Ms(c[kTexCapGrowUs]), Ms(c[kTexCapCvtUs]), Ms(c[kTexCapRawUs]), Ms(c[kTexCapHashUs]),
        U(c[kTexImgN]), Ms(c[kTexImgUs]), U(c[kUplGrowN]), Ms(c[kUplGrowUs]), U(c[kDpoolN]),
        U(c[kCkptN]), Ms(c[kCkptUs]), U(c[kStrmN]), Mb(c[kIoBytes]), Ms(c[kIoUs]), Ms(c[kFenceUs]), sec.c_str(),
        U(dropped_), Ms(Ex28PairUs()), U(o28p_), U(pairs_), U(alt_), R1(), U(c[kCamN]), U(nocam_),
        Per(c[kTitleCpuUs], RndFrames(frames_, c[kTitleCpuSkipN])), Per(c[kUpdCpuUs], frames_),
        Per(c[kCamWallUs], frames_), Per(c[kRecCpuUs], frames_), Per(c[kRecUs], frames_), Per(c[kWaitPresUs], frames_),
        Per(c[kWaitQueueUs], frames_), Per(c[kWaitLockUs], frames_), Per(c[kWaitOtherUs], frames_), U(c[kTitleCpuSkipN]),
        U(o28_), Per(over_.pres_us, o28_), Per(o.c[kTitleCpuUs], RndFrames(o28_, o.c[kTitleCpuSkipN])),
        Per(o.c[kUpdCpuUs], o28_), Per(o.c[kCamWallUs], o28_), Per(o.c[kRecCpuUs], o28_), Per(o.c[kRecUs], o28_),
        Per(o.c[kWaitPresUs], o28_), Per(o.c[kWaitQueueUs], o28_), Per(o.c[kWaitLockUs], o28_),
        Per(o.c[kWaitOtherUs], o28_), U(o.c[kTitleCpuSkipN]));
    return b;
  }

 private:
  static unsigned long long U(uint64_t v) { return (unsigned long long)v; }
  // the open wall time without the paused time (SceneAccSet)
  uint64_t WallUs(int64_t now_us) const {
    const uint64_t wall = uint64_t(now_us > open_us_ ? now_us - open_us_ : 0);
    const uint64_t paused = paused_us_ + (paused_ && now_us > pause_t0_us_ ? uint64_t(now_us - pause_t0_us_) : 0);
    return wall > paused ? wall - paused : 0;
  }
  static double Per(uint64_t us, uint64_t n) { return n ? Ms(us) / double(n) : 0.0; }  // ms per frame
  void NoteSection(int32_t sec, uint64_t us) {
    for (uint32_t i = 0; i < nsec_; ++i)
      if (sec_[i].sec == sec) {
        sec_[i].worst_us = std::max(sec_[i].worst_us, us);
        return;
      }
    if (nsec_ < kMaxSections) sec_[nsec_++] = {sec, us};
  }
  struct Sec {
    int32_t sec = -1;
    uint64_t worst_us = 0;
  };
  bool open_ = false;
  SceneTag tag_{};
  std::string name_;
  int64_t open_us_ = 0;
  bool paused_ = false;  // (SceneAccSet)
  int64_t pause_t0_us_ = 0;
  uint64_t paused_us_ = 0;
  uint64_t frames_ = 0, ld_frames_ = 0, span_us_ = 0, worst_us_ = 0, o28_ = 0, o40_ = 0, o100_ = 0, ex28_us_ = 0,
           dropped_ = 0;
  // STEADY: pairs (sliding, adjacent counted frames), cameraless frames, the over-27.8 frames' own counters
  uint64_t pair_prev_us_ = 0, pairs_ = 0, o28p_ = 0, ex28p_us_ = 0, alt_ = 0, nocam_ = 0;
  double sa_ = 0, sb_ = 0, saa_ = 0, sbb_ = 0, sab_ = 0;
  Frame over_{};
  int32_t worst_ct_ = -1;
  std::array<uint64_t, kHistBuckets> hist_{};
  std::array<uint64_t, kSxCount> side_{};
  std::array<uint64_t, kCauseCount> top_{}, exms_{};
  Frame all_{};
  std::vector<uint32_t> samples_;
  std::array<Sec, kMaxSections> sec_{};
  uint32_t nsec_ = 0;
};

// The title Present's scene accumulators. A tag change closes the open phase (its line) and opens the next one, as
// SceneAcc alone did - except between play and cam of the SAME pass (a LIVE row: the assist's part and the script's own
// camera segments alternate): there the current one only pauses and the other resumes, so a pass prints one ph=play and
// one ph=cam line (the cam one only when it had frames), both when the tag leaves {play, cam} (the settle) or the seq
// changes. Without a cam phase (every CUT / EXPL / PLACE pass) the lines and their order are the old ones. Title render
// thread only.
class SceneAccSet {
 public:
  bool AnyOpen() const { return main_.IsOpen() || cam_.IsOpen(); }
  bool Matches(const SceneTag& t) const { return cur_ && cur_->Matches(t) && !cur_->Paused(); }
  SceneAcc* Current() { return cur_; }
  // The tag of this Present: lines to print (in order) go to out; returns true when the tag changed (the caller breaks
  // the pair chain).
  bool Retag(const SceneTag& t, const std::string& name, int64_t now_us, std::vector<std::string>* out) {
    if (Matches(t) || (!t.seq && !AnyOpen())) return false;
    const auto pc = [](uint32_t ph) { return ph == kPhPlay || ph == kPhCam; };
    if (t.seq && pc(t.phase) && cur_ && cur_->Seq() == t.seq && pc(cur_->Phase())) {
      cur_->Pause(now_us);
      SceneAcc& dst = t.phase == kPhCam ? cam_ : main_;
      if (dst.IsOpen() && dst.Seq() == t.seq && dst.Phase() == t.phase) {
        dst.Resume(now_us);
      } else {
        Flush(dst, now_us, out);
        dst.Open(t, name, now_us);
      }
      cur_ = &dst;
      return true;
    }
    Flush(main_, now_us, out);
    Flush(cam_, now_us, out);
    cur_ = nullptr;
    if (t.seq) {
      SceneAcc& dst = t.phase == kPhCam ? cam_ : main_;
      dst.Open(t, name, now_us);
      cur_ = &dst;
    }
    return true;
  }

 private:
  static void Flush(SceneAcc& a, int64_t now_us, std::vector<std::string>* out) {
    if (!a.IsOpen()) return;
    const std::string line = a.Line(now_us);
    if (!line.empty()) out->push_back(line);
    a.Close();
  }
  SceneAcc main_, cam_;
  SceneAcc* cur_ = nullptr;
};

// One scene pass on the XR thread: new title images vs repeated XR frames (R3 g: Roman's room = 72 Hz XR with 57-60
// new images/s and no frame over 40 ms). Only the PLAY phase is counted (xr / new / rep / rep_max_run / appsw /
// theater and ms = the first to the last play frame): the gate, setup (LOAD_SCENE on ls=1 rows), load and settle (the
// restore's LOAD_SCENE back to the start spot) are the sweep's own stalls, not the scene's; all= keeps the XR frames
// of the whole pass for the record. No play frame = no line.
// ph: the phase counted (kPhPlay; the XR thread's second accumulator counts kPhCam, the LIVE camera segments). ms =
// the counted time: the sum of the steps between two adjacent counted XR frames (one block of play frames, every CUT /
// EXPL / PLACE pass: = last - first, as before; interleaved cam segments: without the gaps).
struct XrSceneAcc {
  uint32_t seq = 0;
  int32_t idx = -1;
  uint32_t pass = 0;
  uint32_t ph = kPhPlay;
  int64_t t0_us = 0, t1_us = 0;  // the first / the last counted frame
  int64_t active_us = 0;         // the counted time (adjacent counted frames)
  bool last_counted = false;
  uint64_t frames = 0, new_images = 0, repeats = 0, run = 0, run_max = 0, appsw = 0, theater = 0, all = 0;
  void Open(uint32_t s, int32_t i, uint32_t p, int64_t /*now_us*/, uint32_t phase = kPhPlay) {
    *this = XrSceneAcc{};
    seq = s;
    idx = i;
    pass = p;
    ph = phase;
  }
  void OnXr(bool new_image, bool appsw_live, bool theater_on, bool play, int64_t now_us) {
    ++all;
    const bool adjacent = last_counted;
    last_counted = play;
    if (!play) return;
    if (!frames) t0_us = now_us;
    if (adjacent && now_us > t1_us) active_us += now_us - t1_us;
    t1_us = now_us;
    ++frames;
    if (new_image) {
      ++new_images;
      run = 0;
    } else {
      ++repeats;
      run_max = std::max(run_max, ++run);
    }
    if (appsw_live) ++appsw;
    if (theater_on) ++theater;
  }
  std::string Line() const {
    if (!seq || !frames) return {};
    const double s = double(active_us) / 1e6;
    char b[352];
    std::snprintf(b, sizeof(b),
                  "XR scene i=%d pass=%c q=%u ph=%s xr=%llu new=%llu rep=%llu new_hz=%.1f xr_hz=%.1f "
                  "rep_max_run=%llu appsw=%llu theater=%llu ms=%.0f all=%llu",
                  int(idx), PassChar(pass), unsigned(seq), PhaseName(ph), (unsigned long long)frames,
                  (unsigned long long)new_images,
                  (unsigned long long)repeats, s > 0 ? double(new_images) / s : 0.0, s > 0 ? double(frames) / s : 0.0,
                  (unsigned long long)run_max, (unsigned long long)appsw, (unsigned long long)theater, s * 1000.0,
                  (unsigned long long)all);
    return b;
  }
};

}  // namespace quest_hitch
