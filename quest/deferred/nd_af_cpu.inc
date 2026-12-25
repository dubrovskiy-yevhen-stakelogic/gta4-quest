// R7 v2 A-full earlier: CPU timers of the A-full path. Part of quest/deferred (included by
// nd_af_block.inc, inside rex::graphics::gta4_native, after nd_capture.inc's NdNowNs); the bucket
// table and the net-time arithmetic are std-only in nd_af_lean.h (host test nd_af_lean_tests.cpp).
//
// gta4_quest_nd_af_cpu (hot reload, latched per recorded frame in NdAfRunsLatch):
//   0 (default) per-frame THREAD CPU only: the recorder's CLOCK_THREAD_CPUTIME_ID at each latch
//     and the render worker's thread clock (pthread_getcpuclockid of the thread NdAfWorkerWrite
//     runs on), read once per frame by the recorder -- three clock reads a frame, in every arm
//     (gta4_quest_nd_runs 0 too: the A/B baseline);
//   1 + coarse buckets (RAII scopes, NdNowNs = cntvct_el0, 52 ns ticks: sums over thousands of
//     calls are unbiased; each log measures 1000 back-to-back clock pairs, timer_ns, and reports
//     net = sum - calls x timer_ns);
//   2 + sub-buckets.
// While off a scope is one predictable branch (a global compare). The worker's scopes read their
// own copy of the level (an atomic the latch publishes) and publish running sums with relaxed
// stores (single writer). The render worker is named GtaRenderWorker on first sight (simpleperf,
// os/android/scripts/cpu_frame.sh).
//
// Nesting (the log prints raw buckets): feed > feed_facts, feed_rest; flush > sim; pred >
// pred_facts > facts_bytes, pred > pred_lsh, pred_or; live (NdAfLiveDraw) > accept > acc_sh,
// acc_pos, acc_idb; live > issue (at a hook); latch_end = NdAfBlockLatch + NdAfRunsLatch (member
// latch included) + NdAfBlockEndFrame + NdAfRunsEndFrame; wwrite > w_lock, w_facts, w_place.
//
// Logcat GTA4ND, every 300 recorded frames (every arm):
//   af-cpu frames=300 lvl=<0..2> lean=<bits> runs=<nd_runs> timer_ns=<x> | rec_cpu_ms=<ms/frame>
//     wrk_cpu_ms=<ms/frame> | <bucket>=<us/frame>(<calls/frame>) ... | lean: deferred_pf=
//     restored_pf= reemit= push_pf= stencil_calls_pf= stencil_saved_pf= facts_hit_pf=
//     facts_miss_pf= issue_vk_pf= [ | lite: w_nolock_pf= w_core_hit_pf= w_core_miss_pf= r_core_hit_pf=
//     r_core_miss_pf= key_reuse_pf= key_fresh_pf= kchk= kd= koff= ]  (nd_af_lite.h)
REXCVAR_DEFINE_UINT32(gta4_quest_nd_af_cpu, 0, "GTA IV/Graphics/Native Renderer",
                      "R7 v2 A-full CPU timers: 0 = per-frame thread CPU of the recorder "
                      "and the render worker only (af-cpu line every 300 frames), 1 = + coarse "
                      "buckets of the A-full path, 2 = + sub-buckets")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#include "deferred/nd_af_lean.h"
#include "deferred/nd_af_head.h"  // The head issue (lean bit 64; the feed key NdAfMemberKeyOf)
#include "deferred/nd_due_pure.h"  // The pure due terms (NdR4Due / NdR3ChainDue)
#include "deferred/nd_af_lite.h"  // The lite path (lean bits 128 / 256; counters below)

namespace {
constexpr uint32_t kNdAfCpuLogFrames = 300;
uint32_t g_nd_af_cpu_level = 0;                 // recorder thread (latched)
std::atomic<uint32_t> g_nd_af_cpu_level_w{0};   // the render worker's copy
struct NdAfCpuRec {
  std::array<uint64_t, kAfcRecCount> ns{}, calls{};
} g_nd_af_cpu_rec;
// Worker buckets: the worker owns `local`, publishes each sum with a relaxed store.
struct NdAfCpuWorker {
  static constexpr uint32_t kCount = kAfcCount - kAfcRecCount;
  std::array<uint64_t, kCount> ns_local{}, calls_local{};
  std::array<std::atomic<uint64_t>, kCount> ns{}, calls{};
  std::array<uint64_t, kCount> ns_seen{}, calls_seen{};  // recorder: published values at the last log
} g_nd_af_cpu_w;
// The render worker's pthread (NdAfWorkerWrite stores it; 0 = not seen yet).
std::atomic<uint64_t> g_nd_af_worker_thread{0};
// Lean path counters (recorder thread, log window).
struct NdAfLeanCounts {
  uint64_t deferred = 0, restored = 0, reemit = 0, push = 0, stencil_calls = 0, stencil_saved = 0,
           facts_hit = 0, facts_miss = 0, issue_vk = 0;
} g_nd_af_lean_counts;
// Lite path counters (nd_af_lite.h; recorder fields plain, worker fields single-writer).
NdAfLiteCounts g_nd_af_lite_counts;
struct NdAfCpuFrames {
  uint64_t frames = 0;
  uint64_t rec_prev = 0, wrk_prev = 0, rec_ns = 0, wrk_ns = 0, rec_frames = 0, wrk_frames = 0;
  uint64_t wrk_thread = 0;  // the thread wrk_prev belongs to
} g_nd_af_cpu_frames;

// Recorder scope (bucket < kAfcRecCount).
class NdAfCpuScope {
 public:
  explicit NdAfCpuScope(uint8_t bucket) {  // kAfcCount: no bucket
    if (bucket < kAfcRecCount && g_nd_af_cpu_level >= kNdAfCpuLevel[bucket]) [[unlikely]] {
      bucket_ = bucket;
      t0_ = NdNowNs();
    }
  }
  ~NdAfCpuScope() { Stop(); }
  void Stop() {
    if (bucket_ == kAfcCount) [[likely]] return;
    g_nd_af_cpu_rec.ns[bucket_] += NdNowNs() - t0_;
    ++g_nd_af_cpu_rec.calls[bucket_];
    bucket_ = kAfcCount;
  }
  NdAfCpuScope(const NdAfCpuScope&) = delete;
  NdAfCpuScope& operator=(const NdAfCpuScope&) = delete;

 private:
  uint8_t bucket_ = kAfcCount;
  uint64_t t0_ = 0;
};

// Worker scope (bucket >= kAfcRecCount); `level` = g_nd_af_cpu_level_w read once by the caller.
class NdAfCpuWScope {
 public:
  NdAfCpuWScope(uint8_t bucket, uint32_t level) {
    if (bucket >= kAfcRecCount && bucket < kAfcCount && level >= kNdAfCpuLevel[bucket]) [[unlikely]] {
      bucket_ = bucket;
      t0_ = NdNowNs();
    }
  }
  ~NdAfCpuWScope() { Stop(); }
  void Stop() {
    if (bucket_ == kAfcCount) [[likely]] return;
    const uint32_t i = bucket_ - kAfcRecCount;
    NdAfCpuWorker& w = g_nd_af_cpu_w;
    w.ns[i].store(w.ns_local[i] += NdNowNs() - t0_, std::memory_order_relaxed);
    w.calls[i].store(++w.calls_local[i], std::memory_order_relaxed);
    bucket_ = kAfcCount;
  }
  NdAfCpuWScope(const NdAfCpuWScope&) = delete;
  NdAfCpuWScope& operator=(const NdAfCpuWScope&) = delete;

 private:
  uint8_t bucket_ = kAfcCount;
  uint64_t t0_ = 0;
};

// The render worker, first line of NdAfWorkerWrite (every arm): remember the thread, name it.
inline void NdAfCpuNoteWorkerThread() {
#if REX_PLATFORM_ANDROID
  const uint64_t self = uint64_t(pthread_self());
  if (g_nd_af_worker_thread.load(std::memory_order_relaxed) != self) [[unlikely]] {
    pthread_setname_np(pthread_self(), "GtaRenderWorker");
    g_nd_af_worker_thread.store(self, std::memory_order_relaxed);
  }
#endif
}

// CPU time of the calling thread / of the render worker (ns; 0 = unknown).
inline uint64_t NdAfThreadCpuNs() {
#if REX_PLATFORM_ANDROID
  timespec ts{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0;
  return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
#else
  return 0;
#endif
}
inline uint64_t NdAfWorkerCpuNs(uint64_t thread) {
#if REX_PLATFORM_ANDROID
  if (!thread) return 0;
  clockid_t id{};
  if (pthread_getcpuclockid(pthread_t(thread), &id) != 0) return 0;
  timespec ts{};
  if (clock_gettime(id, &ts) != 0) return 0;
  return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
#else
  (void)thread;
  return 0;
#endif
}

// NdAfRunsLatch, first thing (every recorded frame): the level, the per-frame thread CPU.
inline void NdAfCpuLatch() {
  g_nd_af_cpu_level = REXCVAR_GET(gta4_quest_nd_af_cpu);
  g_nd_af_cpu_level_w.store(g_nd_af_cpu_level, std::memory_order_relaxed);
  NdAfCpuFrames& c = g_nd_af_cpu_frames;
  if (const uint64_t now = NdAfThreadCpuNs()) {
    if (c.rec_prev && now >= c.rec_prev) {
      c.rec_ns += now - c.rec_prev;
      ++c.rec_frames;
    }
    c.rec_prev = now;
  }
  const uint64_t thread = g_nd_af_worker_thread.load(std::memory_order_relaxed);
  if (thread != c.wrk_thread) {  // first sight / a new worker thread: start over
    c.wrk_thread = thread;
    c.wrk_prev = 0;
  }
  if (const uint64_t now = NdAfWorkerCpuNs(thread)) {
    if (c.wrk_prev && now >= c.wrk_prev) {
      c.wrk_ns += now - c.wrk_prev;
      ++c.wrk_frames;
    }
    c.wrk_prev = now;
  }
}

// The mean back-to-back delta of two NdNowNs reads (ns, fractional).
inline double NdAfCpuTimerNs() {
  uint64_t sum = 0;
  for (uint32_t i = 0; i < 1000; ++i) {
    const uint64_t a = NdNowNs();
    sum += NdNowNs() - a;
  }
  return double(sum) / 1000.0;
}

// NdAfRunsEndFrame, first thing (every recorded frame): the af-cpu line every 300 frames.
inline void NdAfCpuEndFrame(uint32_t lean, uint32_t runs) {
  NdAfCpuFrames& c = g_nd_af_cpu_frames;
  if (++c.frames % kNdAfCpuLogFrames) return;
  const double frames = kNdAfCpuLogFrames;
  const double timer_ns = g_nd_af_cpu_level ? NdAfCpuTimerNs() : 0.0;
  std::string buckets;
  NdAfCpuRec& r = g_nd_af_cpu_rec;
  for (uint32_t b = 0; b < kAfcRecCount; ++b) {
    if (!r.calls[b]) continue;
    buckets += fmt::format(" {}={:.1f}({:.1f})", kNdAfCpuNames[b], NdAfCpuNetUs(r.ns[b], r.calls[b], timer_ns, frames),
                           double(r.calls[b]) / frames);
  }
  r = {};
  std::string worker;
  NdAfCpuWorker& w = g_nd_af_cpu_w;
  for (uint32_t i = 0; i < NdAfCpuWorker::kCount; ++i) {
    const uint64_t ns = w.ns[i].load(std::memory_order_relaxed), calls = w.calls[i].load(std::memory_order_relaxed);
    const uint64_t dns = ns - w.ns_seen[i], dcalls = calls - w.calls_seen[i];
    w.ns_seen[i] = ns;
    w.calls_seen[i] = calls;
    if (!dcalls) continue;
    worker += fmt::format(" {}={:.1f}({:.1f})", kNdAfCpuNames[kAfcRecCount + i],
                          NdAfCpuNetUs(dns, dcalls, timer_ns, frames), double(dcalls) / frames);
  }
  NdAfLeanCounts& l = g_nd_af_lean_counts;
  // The lite path (lean bits 128 / 256), only while a lite bit is set or a counter moved.
  std::string lite;
  {
    NdAfLiteCounts& t = g_nd_af_lite_counts;
    const uint64_t nolock = t.w_nolock.load(std::memory_order_relaxed),
                   whit = t.w_core_hit.load(std::memory_order_relaxed),
                   wmiss = t.w_core_miss.load(std::memory_order_relaxed);
    const uint64_t d_nolock = nolock - t.w_nolock_seen, d_whit = whit - t.w_core_hit_seen,
                   d_wmiss = wmiss - t.w_core_miss_seen;
    t.w_nolock_seen = nolock;
    t.w_core_hit_seen = whit;
    t.w_core_miss_seen = wmiss;
    if ((lean & (kNdAfLeanWLite | kNdAfLeanRLite)) || d_nolock || d_whit || d_wmiss || t.r_core_hit ||
        t.r_core_miss || t.key_reuse || t.key_fresh)
      lite = fmt::format(
          " | lite: w_nolock_pf={:.1f} w_core_hit_pf={:.1f} w_core_miss_pf={:.1f} r_core_hit_pf={:.1f} "
          "r_core_miss_pf={:.1f} key_reuse_pf={:.1f} key_fresh_pf={:.1f} kchk={} kd={} koff={}",
          double(d_nolock) / frames, double(d_whit) / frames, double(d_wmiss) / frames,
          double(t.r_core_hit) / frames, double(t.r_core_miss) / frames, double(t.key_reuse) / frames,
          double(t.key_fresh) / frames, t.key_checks, t.key_diffs, t.key_off ? 1 : 0);
    t.r_core_hit = t.r_core_miss = t.key_reuse = t.key_fresh = t.key_checks = 0;  // key_diffs / key_off: session
  }
  NdLog(fmt::format(
      "af-cpu frames={} lvl={} lean={} runs={} timer_ns={:.1f} | rec_cpu_ms={:.2f} wrk_cpu_ms={:.2f} |{} |{} | "
      "lean: deferred_pf={:.1f} restored_pf={:.1f} reemit={} push_pf={:.1f} stencil_calls_pf={:.1f} "
      "stencil_saved_pf={:.1f} facts_hit_pf={:.1f} facts_miss_pf={:.1f} issue_vk_pf={:.1f}{}",
      c.frames, g_nd_af_cpu_level, lean, runs, timer_ns, NdAfCpuMsPerFrame(c.rec_ns, c.rec_frames),
      NdAfCpuMsPerFrame(c.wrk_ns, c.wrk_frames), buckets.empty() ? " -" : buckets, worker.empty() ? " -" : worker,
      double(l.deferred) / frames, double(l.restored) / frames, l.reemit, double(l.push) / frames,
      double(l.stencil_calls) / frames, double(l.stencil_saved) / frames, double(l.facts_hit) / frames,
      double(l.facts_miss) / frames, double(l.issue_vk) / frames, lite));
  l = {};
  c.rec_ns = c.wrk_ns = c.rec_frames = c.wrk_frames = 0;
}
}  // namespace
