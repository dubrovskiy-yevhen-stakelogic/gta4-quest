// Renderer glue of the CPU bucket timers (quest/cpu/cpu_buckets.h) and of the O5 cmd_tap renderer
// hookup. Included by graphics_system.cpp inside rex::graphics::gta4_native, before the lean includes.
//
// gta4_quest_cpu_buckets (hot reload; 0 = off: every timer is one byte compare, nothing is logged):
//   1  coarse buckets of the three threads: recorder per frame (wait, release effects, FinishPresent
//      > PublishFrame > ClearGuestOutput > callback > cb_setup / prep_tex / stereo_begin / record
//      (rec_pre, loop by command type, rec_post) / cb_final / stereo_end / submit, fp_tail >
//      clear_cmds, job_release, timeline), worker per command (wait, lean, pending, state, draw >
//      const_delta / snapshot / draw_consts, present), title thread per SubmitTitleCommand
//      (cap_lock, copy, queue > backpressure) + counters; per-frame thread CPU of the recorder
//      (and of the worker, the title thread and GtaVkPlay read on the recorder's window), the
//      GtaVkPlay end wait / syncs (quest_stereo::DeferTotals);
//   2  + per-draw / per-stage buckets: PrepareFrameTextures stages, scope open / close, target
//      memo, RecordIndexedPrimitive stages, BindCommonDrawState stages, worker lean records,
//      constant ring, retain, ND hooks, title coalesce / lean capture / protection.
//      Level 2 costs ~0.3-0.6 ms recorder before the net correction: never measure fps with it.
//      Level 1 is not free either -- the per-command loop scopes are ~3500 x 2 reads/frame (~0.2-0.3 ms
//      gross with isb + cntvct_el0): fps only at level 0. The net correction removes the reads (t_ns
//      each) but not the timers' bookkeeping between them (a few ns per inner read): a parent is
//      inflated by ~(inner reads x 3-5 ns), at level 2 ~0.1-0.2 ms in c_idx / loop / record and up the
//      chain; leaves are exact.
// One line per thread every 300 of ITS frames (recorder: recorded frames; worker / title:
// Presents), logcat tag GTA4CPU, message "GTA4CPU <rec|wrk|title> ...", ms per frame, net of the
// timers' own clock reads (quest_cpu::NetMs); long lines continue as "GTA4CPU <thread>+ ...".
// Head fields: tid (simpleperf --tids), t_ns / tc_ns (one wall / thread-CPU clock read), cpu_ms
// (thread CPU per frame, CLOCK_THREAD_CPUTIME_ID), cpu_net_ms (minus timer_ms, the timers' reads),
// busy_ms (root minus its waits), unattr_ms / unattr_pct (the root's self = reconciliation error).
//
// gta4_quest_r11_tap (hot reload; the tap itself must be installed at launch: gta4_quest_cmd_tap /
// debug.gta4.cmd_tap >= 1):
//   0  off;
//   1  renderer hookup while quest_oracle::CmdTapLive(): NoteBank (worker ring banks in
//      BindCommonDrawState, the frame constant arena, AllocateUpload constant kinds),
//      RegisterBankIndexFields of the draw layouts (read at layout creation: set at launch),
//      NameImage of texture (handle, generation) and surface (handle, 1<<63 | address) images,
//      NoteDrawTag (frame << 32 | command index) before each indexed draw;
//   2  + the R11 dual-run on every plain indexed draw: a detached stream inherits the real
//      stream's bound state and gets the same vkCmdDrawIndexed (old vs old in one frame), the
//      real draw is a slice too; quest_oracle::TapCompare; plain pairs also go to the tap's
//      CountSliceCompare (tap5s cmp=); line "GTA4CPU tap-or ..." every 300 frames;
//      The dry stream's segment is reset once per frame (vkBeginCommandBuffer on a detached stream is
//      the tap's ResetSegment, not forwarded): otherwise its per-draw hash list grows for the whole run.
//   3  + negative controls every gta4_quest_r11_tap_period-th compared draw: A = the dry draw's
//      vertexOffset + 1 (L1 must differ), B = a redundant vkCmdSetViewport of the cached viewport
//      on the dry side (L1 must differ ONLY in kind "dynamic", L2 / L2s equal: the R11 pattern).
//   Verdict per window (quest_oracle::TapOracleTally): PASS / FAIL / INCONCLUSIVE.
REXCVAR_DEFINE_UINT32(gta4_quest_cpu_buckets, 0, "GTA IV/Graphics/Native Renderer",
                      "R11 CPU bucket timers (GTA4CPU lines every 300 frames per thread): 0 = off, "
                      "1 = coarse buckets of the recorder / render worker / title thread + counters, "
                      "2 = + per-draw stages")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_r11_tap, 0, "GTA IV/Graphics/Native Renderer",
                      "R11 cmd_tap renderer hookup (needs the tap installed: gta4_quest_cmd_tap >= 1 "
                      "at launch): 0 = off, 1 = NoteBank / index fields / NameImage / draw tags, 2 = + old-vs-old "
                      "dual-run of every plain indexed draw (GTA4CPU tap-or line), 3 = + negative controls")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// quest/cpu/atlas_split.h: the recorder's and the title D3D thread's CPU per title frame split by the frame's sun-atlas
// class (T-hold redraw / hold / other), p50 / p90 per class every ~5 s ("GTA4CPU atlas-split rec|title ..."; parser
// quest/tools/m49/atlas_split.py). Also on while gta4_quest_cpu_buckets >= 1. Off: one cvar read per recorder job, two
// cvar reads and one atomic exchange per title Present, a byte store per T-hold record (title) / part (recorder). Cost
// when on:
// two CLOCK_THREAD_CPUTIME_ID reads per recorder job, one per title Present, a line per thread every 5 s.
REXCVAR_DEFINE_UINT32(gta4_quest_atlas_split, 0, "GTA IV/Graphics/Native Renderer",
                      "recorder / title (D3D thread) CPU per frame split by sun-atlas redraw / hold / "
                      "other frames, p50 / p90 per class every ~5 s (GTA4CPU atlas-split); also on with "
                      "gta4_quest_cpu_buckets >= 1")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_r11_tap_period, 64, "GTA IV/Graphics/Native Renderer",
                      "R11 gta4_quest_r11_tap 3: one control A and one control B per this many "
                      "compared draws")
    .range(4, 1000000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint64_t kQcpuLogFrames = 300;

// ---- clocks ------------------------------------------------------------------------------
#if defined(__aarch64__)
uint64_t QcpuTickMulInit() {
  uint64_t frequency = 0;
  asm volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
  return frequency ? uint64_t(((unsigned __int128)1000000000u << 32) / frequency) : 0;
}
const uint64_t g_qcpu_tick_mul = QcpuTickMulInit();
#endif
inline uint64_t QcpuNowNs() {  // as NdNowNs (nd_capture.inc): cntvct_el0, else steady_clock
#if defined(__aarch64__)
  if (g_qcpu_tick_mul) [[likely]] {
    uint64_t ticks;
    asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks) : : "memory");
    return uint64_t(((unsigned __int128)ticks * g_qcpu_tick_mul) >> 32);
  }
#endif
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}
inline uint64_t QcpuThreadCpuNs() {
#if REX_PLATFORM_ANDROID
  timespec ts{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0;
  return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
#else
  return 0;
#endif
}
// Another thread's CPU clock as its clockid (bionic aborts on a pthread_t of a thread that has
// exited -- "invalid pthread_t passed to pthread_getcpuclockid" -- so the clockid is taken while the
// thread is known alive: by the thread itself (worker, title) or from GtaVkPlay's never-joined
// pthread_t; clock_gettime on the clockid of an exited thread only fails with EINVAL).
constexpr int64_t kQcpuNoClock = INT64_MIN;
inline int64_t QcpuClockOf(uint64_t thread) {
#if REX_PLATFORM_ANDROID
  if (!thread) return kQcpuNoClock;
  clockid_t id{};
  if (pthread_getcpuclockid(pthread_t(thread), &id) != 0) return kQcpuNoClock;
  return int64_t(id);
#else
  (void)thread;
  return kQcpuNoClock;
#endif
}
inline uint64_t QcpuClockCpuNs(int64_t clock) {
#if REX_PLATFORM_ANDROID
  if (clock == kQcpuNoClock) return 0;
  timespec ts{};
  if (clock_gettime(clockid_t(clock), &ts) != 0) return 0;
  return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
#else
  (void)clock;
  return 0;
#endif
}
inline uint64_t QcpuSelf() {
#if REX_PLATFORM_ANDROID
  return uint64_t(pthread_self());
#else
  return 1;
#endif
}
inline int32_t QcpuTid() {
#if REX_PLATFORM_ANDROID
  return int32_t(pthread_gettid_np(pthread_self()));
#else
  return 0;
#endif
}
inline int32_t QcpuTidOf(uint64_t thread) {
#if REX_PLATFORM_ANDROID
  return thread ? int32_t(pthread_gettid_np(pthread_t(thread))) : 0;
#else
  (void)thread;
  return 0;
#endif
}
// gta4_quest_cpu_buckets_clock, latched by quest/m61/m61.inc QuestM61RecStart: the scopes' clock. Clock 0:
// QcpuScopeNowNs is QcpuNowNs with its own copy of the multiplier (the same instructions; the scope sites' CFG
// unchanged). Clock != 0: the multiplier copy is 0, every scope read takes QcpuScopeSlowNs = this thread's CPU clock
// when its role bit is set (recorder 1, worker 2; the title never), else QcpuNowNs. QcpuNowNs itself (~190 other
// callers: M1 lag, barriers, sampled timers) stays wall.
// R5 (c0_pgo_check gen): QcpuClock::Now -> QcpuScopeNowNs changed the PGO hash of RecordNativeFrame,
// BindCommonDrawState, RecordIndexedPrimitive and PrepareFrameTextures (+ its ScopeExit), so the switch is the spec's
// fallback: only a diagnostic build with -DGTA4_QCPU_SCOPE_CPU=1 (never a build of record) routes the scopes through
// QcpuScopeNowNs; the default build keeps QcpuNowNs and gta4_quest_cpu_buckets_clock only logs "m61-clk ... build=0".
#ifndef GTA4_QCPU_SCOPE_CPU
#define GTA4_QCPU_SCOPE_CPU 0
#endif
// (atomics, relaxed: written by the recorder at a clock switch, read by the worker's scopes)
#if defined(__aarch64__)
std::atomic<uint64_t> g_qcpu_scope_mul{g_qcpu_tick_mul};
#endif
std::atomic<uint32_t> g_qcpu_scope_bits{0};
thread_local uint8_t t_qcpu_scope_role = 0;  // 1 recorder (QuestM61RecStart), 2 worker (QcpuWrkStart)
[[gnu::noinline]] uint64_t QcpuScopeSlowNs() noexcept {
  if (quest_m61::ScopeClockCpu(t_qcpu_scope_role, g_qcpu_scope_bits.load(std::memory_order_relaxed)))
    return QcpuThreadCpuNs();
  return QcpuNowNs();
}
inline uint64_t QcpuScopeNowNs() {
#if defined(__aarch64__)
  if (const uint64_t mul = g_qcpu_scope_mul.load(std::memory_order_relaxed)) [[likely]] {
    uint64_t ticks;
    asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks) : : "memory");
    return uint64_t(((unsigned __int128)ticks * mul) >> 32);
  }
#endif
  return QcpuScopeSlowNs();
}
struct QcpuClock {
#if GTA4_QCPU_SCOPE_CPU
  static uint64_t Now() { return QcpuScopeNowNs(); }
#else
  static uint64_t Now() { return QcpuNowNs(); }
#endif
  static uint64_t CpuNow() { return QcpuThreadCpuNs(); }
};
// Mean back-to-back delta of two reads (the cost of one read inside an interval; the scopes' clock).
inline double QcpuTimerNs() {
  uint64_t sum = 0;
  for (uint32_t i = 0; i < 1000; ++i) {
    const uint64_t a = QcpuClock::Now();
    sum += QcpuClock::Now() - a;
  }
  return double(sum) / 1000.0;
}
inline double QcpuCpuTimerNs() {
  const uint64_t w0 = QcpuNowNs();
  for (uint32_t i = 0; i < 64; ++i) (void)QcpuThreadCpuNs();
  return double(QcpuNowNs() - w0) / 64.0;
}
inline void QcpuLogLines(const std::vector<std::string>& lines) {
  for (const std::string& line : lines) {
#if REX_PLATFORM_ANDROID
    __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line.c_str());
#else
    REXLOG_INFO("{}", line);
#endif
  }
}

using QcpuRecAcc = quest_cpu::Acc<quest_cpu::kRecCount, quest_cpu::kRcCount>;
using QcpuWrkAcc = quest_cpu::Acc<quest_cpu::kWrkCount, quest_cpu::kWcCount>;
using QcpuTitleAcc = quest_cpu::Acc<quest_cpu::kTitleCount, quest_cpu::kTcCount>;
using QcpuRecScope = quest_cpu::Scope<QcpuClock, QcpuRecAcc>;
using QcpuRecSeq = quest_cpu::Seq<QcpuClock, QcpuRecAcc>;
using QcpuWrkScope = quest_cpu::Scope<QcpuClock, QcpuWrkAcc>;
using QcpuTitleScope = quest_cpu::Scope<QcpuClock, QcpuTitleAcc>;

// Per-thread state. Recorder and worker: single writer (their own level byte). Title: the level
// is read by any thread that calls SubmitTitleCommand (atomic byte), its scopes run only on the
// thread that submits Presents.
QcpuRecAcc g_qcpu_rec;
uint8_t g_qcpu_rec_level = 0;
QcpuWrkAcc g_qcpu_wrk;
uint8_t g_qcpu_wrk_level = 0;
QcpuTitleAcc g_qcpu_title;
std::atomic<uint8_t> g_qcpu_title_level{0};
std::atomic<uint64_t> g_qcpu_title_thread{0};
std::atomic<int32_t> g_qcpu_title_tid{0}, g_qcpu_wrk_tid{0};
std::atomic<int64_t> g_qcpu_title_clock{kQcpuNoClock}, g_qcpu_wrk_clock{kQcpuNoClock};  // set by the threads
// The command retirer's clock (set by the recorder from the retirer's live pthread_t, R113AFrame in
// quest/cpu/r113_a.inc; the retirer is joined only when the renderer is destroyed).
std::atomic<int64_t> g_qcpu_ret_clock{kQcpuNoClock};

// A thread's CPU clock over the recorder's window (another thread, by its clockid).
struct QcpuExtThread {
  int64_t clock = kQcpuNoClock;
  uint64_t cpu0 = 0;
  void Start(int64_t c) {
    clock = c;
    cpu0 = QcpuClockCpuNs(c);
  }
  double MsPerFrame(int64_t c, double frames) const {  // -1: unknown / the thread changed or exited
    if (c == kQcpuNoClock || c != clock || !cpu0 || frames <= 0) return -1;
    const uint64_t now = QcpuClockCpuNs(c);
    return now >= cpu0 ? double(now - cpu0) / 1e6 / frames : -1;
  }
};
struct QcpuWindow {  // a thread's own window
  uint64_t frames = 0, cpu0 = 0, wall0 = 0;
  void Start() {
    frames = 0;
    cpu0 = QcpuThreadCpuNs();
    wall0 = QcpuNowNs();
  }
};
struct QcpuRecState {
  QcpuWindow window;
  QcpuExtThread wrk, title, vkplay, ret;  // (ret: R11, the command retirer)
  uint64_t def_wait0 = 0, def_syncs0 = 0, def_frames0 = 0;
  // ib_same (frame-local: the previous IB bind of RecordIndexedPrimitive)
  uint64_t ib_buffer = 0, ib_offset = 0;
  uint32_t ib_type = 0;
  bool ib_valid = false;
} g_qcpu_rec_state;
QcpuWindow g_qcpu_wrk_window;
bool g_qcpu_wrk_present_pending = false;
QcpuWindow g_qcpu_title_window;

// Formatting of an "other thread" value (-1 = unknown).
inline std::string QcpuMs(double ms) { return ms < 0 ? std::string("na") : fmt::format("{:.2f}", ms); }

// Head of a thread's line: level, tid, timers, thread CPU, busy, reconciliation.
template <size_t N, size_t C>
std::string QcpuHead(uint32_t level, int32_t tid, double t_ns, double tc_ns, const QcpuWindow& w,
                     const quest_cpu::Acc<N, C>& a, const quest_cpu::BucketDef (&defs)[N],
                     const std::array<quest_cpu::Row, N>& rows, uint8_t root) {
  const double frames = double(w.frames);
  const uint64_t cpu_now = QcpuThreadCpuNs();
  const double cpu_ms = cpu_now >= w.cpu0 && w.cpu0 ? double(cpu_now - w.cpu0) / 1e6 / frames : -1;
  const double timer_ms = (double(a.reads - a.reads_base) * t_ns + double(a.cpu_reads - a.cpu_reads_base) * tc_ns) /
                          1e6 / frames;
  const double period_ms = double(QcpuNowNs() - w.wall0) / 1e6 / frames;
  const quest_cpu::Row& r = rows[root];
  return fmt::format(
      "lvl={} tid={} t_ns={:.1f} tc_ns={:.0f} | cpu_ms={} cpu_net_ms={} timer_ms={:.3f} period_ms={:.2f} "
      "{}_ms={:.3f} busy_ms={:.3f} unattr_ms={:.3f} unattr_pct={:.1f}",
      level, tid, t_ns, tc_ns, QcpuMs(cpu_ms), QcpuMs(cpu_ms < 0 ? -1 : std::max(0.0, cpu_ms - timer_ms)), timer_ms,
      period_ms, defs[root].name, r.wall_ms, quest_cpu::BusyMs(defs, rows, root), r.has_children ? r.self_ms : 0.0,
      r.has_children && r.wall_ms > 0 ? 100.0 * r.self_ms / r.wall_ms : 0.0);
}

// ---- recorder ------------------------------------------------------------------------------
inline void QcpuRecWindowStart() {
  QcpuRecState& s = g_qcpu_rec_state;
  g_qcpu_rec.ResetWindow();
  s.window.Start();
  s.wrk.Start(g_qcpu_wrk_clock.load(std::memory_order_relaxed));
  s.title.Start(g_qcpu_title_clock.load(std::memory_order_relaxed));
  s.ret.Start(g_qcpu_ret_clock.load(std::memory_order_relaxed));
#if REX_PLATFORM_ANDROID
  s.vkplay.Start(QcpuClockOf(quest_stereo::VkPlayThread()));  // (GtaVkPlay is detached, never exits)
  quest_stereo::DeferTotals(&s.def_wait0, &s.def_syncs0, &s.def_frames0);
#endif
}
inline void QcpuRecLog() {
  QcpuRecState& s = g_qcpu_rec_state;
  const double frames = double(s.window.frames);
  const double t_ns = QcpuTimerNs(), tc_ns = QcpuCpuTimerNs();
  const auto rows = quest_cpu::Compute(quest_cpu::kRecDefs, g_qcpu_rec, frames, t_ns, tc_ns);
  std::string head = QcpuHead(g_qcpu_rec_level, QcpuTid(), t_ns, tc_ns, s.window, g_qcpu_rec, quest_cpu::kRecDefs, rows,
                              quest_cpu::kRFrame);
  uint64_t vk_thread = 0, wait_ns = 0, syncs = 0, def_frames = 0;
#if REX_PLATFORM_ANDROID
  vk_thread = quest_stereo::VkPlayThread();
  quest_stereo::DeferTotals(&wait_ns, &syncs, &def_frames);
#endif
  const double dframes = double(def_frames - s.def_frames0);
  head += fmt::format(
      " | wrk_cpu_ms={} title_cpu_ms={} vkplay_cpu_ms={} wrk_tid={} title_tid={} vkplay_tid={} end_wait_ms={} "
      "syncs_pf={}",
      QcpuMs(s.wrk.MsPerFrame(g_qcpu_wrk_clock.load(std::memory_order_relaxed), frames)),
      QcpuMs(s.title.MsPerFrame(g_qcpu_title_clock.load(std::memory_order_relaxed), frames)),
      QcpuMs(s.vkplay.MsPerFrame(QcpuClockOf(vk_thread), frames)), g_qcpu_wrk_tid.load(std::memory_order_relaxed),
      g_qcpu_title_tid.load(std::memory_order_relaxed), QcpuTidOf(vk_thread),
      QcpuMs(dframes > 0 ? double(wait_ns - s.def_wait0) / 1e6 / dframes : -1),
      dframes > 0 ? fmt::format("{:.2f}", double(syncs - s.def_syncs0) / dframes) : std::string("na"));
  // The command retirer's CPU (RecycleInPlace of every retired command).
  head += fmt::format(" ret_cpu_ms={}", QcpuMs(s.ret.MsPerFrame(g_qcpu_ret_clock.load(std::memory_order_relaxed),
                                                               frames)));
  QcpuLogLines(quest_cpu::FormatLines("rec", quest_cpu::kRecDefs, rows, g_qcpu_rec, quest_cpu::kRecCounterNames,
                                      frames, head));
}
void QcpuTapLatch();  // below
void QcpuTapEndFrame();
void R11Latch();  // quest/cpu/r11_cuts.inc
void R11EndFrame();
void R112Latch();  // quest/cpu/r112_cuts.inc
void R112EndFrame();
void R113Latch();  // quest/cpu/r113_cuts.inc
void R113EndFrame();
void E4Latch();  // quest/cpu/e4_templates.inc (S3 E4, log only)
void UcpRecLatch();  // quest/cpu/ucp_canon.inc (S3 UCP canonicalization: the recorder's mode 2 check gate)
void P5RecLatch();  // quest/cpu/p5_side.inc (S3 P5-0/P5-1 side records)
void P5RecEndFrame();
void E4EndFrame();

// ---- CPU per title frame by sun-atlas class (quest/cpu/atlas_split.h) ----------
// Recorder: the job's thread CPU (QcpuRecFrameBegin .. QcpuRecFrameEnd, the wait excluded), summed over a title
// frame's flush parts, classed by the verdict TholdFrameBegin (quest/m28/m28_thold.inc) noted for the part (no note:
// T-hold off -> one job = one frame, class other).
struct QasRec {  // the recorder thread only
  bool on = false;
  uint64_t cpu0 = 0;
  bool noted = false, title_present = true;
  quest_atlas_split::Class cls = quest_atlas_split::kOther;
  quest_atlas_split::Window w;
  quest_atlas_split::RecFrames frames;
} g_qas_rec;
// TholdFrameBegin (the recorder, every part T-hold runs on): the part ends a title frame; that frame's verdict.
inline void QasRecNote(bool title_present, uint8_t verdict) {
  QasRec& q = g_qas_rec;
  q.noted = true;
  q.title_present = title_present;
  q.cls = quest_atlas_split::ClassOfVerdict(verdict);
}
inline void QasRecBegin(uint8_t level) {
  QasRec& q = g_qas_rec;
  const bool on = level != 0 || REXCVAR_GET(gta4_quest_atlas_split) != 0;
  if (on != q.on) [[unlikely]] {
    q.on = on;
    q.w = {};
    q.frames = {};
    if (on) q.w.Start(int64_t(QcpuNowNs()));
  }
  q.noted = false;
  if (on) [[unlikely]] q.cpu0 = QcpuThreadCpuNs();
}
inline void QasRecEnd() {
  QasRec& q = g_qas_rec;
  if (!q.on) [[likely]] return;
  const uint64_t cpu = QcpuThreadCpuNs();
  if (!q.cpu0 || cpu < q.cpu0) return;
  double ms = 0.0;
  if (q.frames.Job(double(cpu - q.cpu0) / 1e6, !q.noted || q.title_present, &ms))
    q.w.Add(q.noted ? q.cls : quest_atlas_split::kOther, ms);
  const int64_t now = int64_t(QcpuNowNs());
  if (q.w.Due(now)) [[unlikely]] {
    QcpuLogLines({q.w.Line("rec", now)});
    q.w.Start(now);
  }
}
// Title (the D3D thread): Present to Present CPU, classed by the T-hold record that thread submitted in the frame.
struct QasTitle {
  bool on = false;
  uint64_t thread = 0, last_cpu = 0;
  std::atomic<uint8_t> verdict{0};  // the frame's record (ValidateAndCopyCommand, the submitting thread)
  quest_atlas_split::Window w;
} g_qas_title;
// ValidateAndCopyCommand, a T-hold decision record (op 1): this title frame's verdict (one byte store).
inline void QasTitleNoteRecord(const QuestShadowDecisionCommand& decision) {
  uint8_t verdict = 0;
  std::memcpy(&verdict, reinterpret_cast<const uint8_t*>(decision.record) + offsetof(quest_thold::Record, verdict), 1);
  g_qas_title.verdict.store(verdict, std::memory_order_relaxed);
}
// SubmitTitleCommand, a captured Present. title_present = device != 0 (a texture lock's device-0 Present flushes a part
// of the same title frame: no sample there).
inline void QasTitlePresent(bool title_present) {
  if (!title_present) return;
  QasTitle& q = g_qas_title;
  const bool on = REXCVAR_GET(gta4_quest_cpu_buckets) != 0 || REXCVAR_GET(gta4_quest_atlas_split) != 0;
  const uint8_t verdict = q.verdict.exchange(0, std::memory_order_relaxed);
  if (!on && !q.on) [[likely]] return;
  const uint64_t self = QcpuSelf();
  if (on != q.on || self != q.thread) [[unlikely]] {  // switched, or another thread presents: start over
    q.on = on;
    q.thread = self;
    q.w = {};
    q.last_cpu = on ? QcpuThreadCpuNs() : 0;
    if (on) q.w.Start(int64_t(QcpuNowNs()));
    return;
  }
  const uint64_t cpu = QcpuThreadCpuNs();
  if (q.last_cpu && cpu >= q.last_cpu)
    q.w.Add(quest_atlas_split::ClassOfVerdict(verdict), double(cpu - q.last_cpu) / 1e6);
  q.last_cpu = cpu;
  const int64_t now = int64_t(QcpuNowNs());
  if (q.w.Due(now)) [[unlikely]] {
    QcpuLogLines({q.w.Line("title", now)});
    q.w.Start(now);
  }
}

// FrameRecorderMain, the job taken (every frame): the level; a level change restarts the window.
inline void QcpuRecFrameBegin() {
  const uint8_t level = uint8_t(REXCVAR_GET(gta4_quest_cpu_buckets));
  if (level != g_qcpu_rec_level) [[unlikely]] {
    g_qcpu_rec_level = level;
    if (level) QcpuRecWindowStart();
  }
  QasRecBegin(level);
  g_qcpu_rec_state.ib_valid = false;
  QcpuTapLatch();
  R11Latch();
  R112Latch();
  R113Latch();
  E4Latch();
  UcpRecLatch();
  P5RecLatch();
}
// FrameRecorderMain, end of the iteration (every frame).
[[gnu::noinline]] void QuestM61RecEnd() noexcept;  // quest/m61/m61.inc (off: one byte load)
inline void QcpuRecFrameEnd() {
  QuestM61RecEnd();  // before the cpu_buckets window may reset below
  QcpuTapEndFrame();
  R11EndFrame();
  R112EndFrame();
  R113EndFrame();
  E4EndFrame();
  P5RecEndFrame();
  QasRecEnd();
  if (!g_qcpu_rec_level) [[likely]] return;
  if (++g_qcpu_rec_state.window.frames < kQcpuLogFrames) return;
  QcpuRecLog();
  QcpuRecWindowStart();
}
// RecordIndexedPrimitive's IB bind (level >= 1). `exact`: a plain bind of this command buffer (else
// the bound IB is unknown afterwards: ND cull / deferring / A-full live or replay frames, whose
// IB binds in quest/deferred/*.inc are not tracked).
inline void QcpuRecNoteIb(VkBuffer buffer, VkDeviceSize offset, VkIndexType type, bool exact) {
  QcpuRecState& s = g_qcpu_rec_state;
  ++g_qcpu_rec.counts[quest_cpu::kRcIb];
  if (!exact) {
    s.ib_valid = false;
    return;
  }
  const uint64_t b = uint64_t(reinterpret_cast<uintptr_t>(buffer));
  if (s.ib_valid) {
    ++g_qcpu_rec.counts[quest_cpu::kRcIbChecked];
    if (s.ib_buffer == b && s.ib_offset == uint64_t(offset) && s.ib_type == uint32_t(type))
      ++g_qcpu_rec.counts[quest_cpu::kRcIbSame];
  }
  s.ib_buffer = b;
  s.ib_offset = uint64_t(offset);
  s.ib_type = uint32_t(type);
  s.ib_valid = true;
}
inline uint8_t QcpuRecCmdBucket(CommandType type) {
  switch (type) {
    case CommandType::kDrawIndexedPrimitive: return quest_cpu::kRCIdx;
    case CommandType::kDrawPrimitive: return quest_cpu::kRCDraw;
    case CommandType::kDrawPrimitiveUp: return quest_cpu::kRCUp;
    case CommandType::kResolve: return quest_cpu::kRCResolve;
    case CommandType::kClear: return quest_cpu::kRCClear;
    case CommandType::kDepthSurfaceHandoff: return quest_cpu::kRCHandoff;
    default: return quest_cpu::kRCOther;
  }
}

// ---- render worker -------------------------------------------------------------------------
// RenderWorkerMain, first thing.
inline void QcpuWrkStart() {
  t_qcpu_scope_role = 2;  // The worker's scope-clock role
  g_qcpu_wrk_clock.store(QcpuClockOf(QcpuSelf()), std::memory_order_relaxed);
  g_qcpu_wrk_tid.store(QcpuTid(), std::memory_order_relaxed);
}
inline void QcpuWrkLog() {
  const double frames = double(g_qcpu_wrk_window.frames);
  const double t_ns = QcpuTimerNs(), tc_ns = QcpuCpuTimerNs();
  const auto rows = quest_cpu::Compute(quest_cpu::kWrkDefs, g_qcpu_wrk, frames, t_ns, tc_ns);
  const std::string head = QcpuHead(g_qcpu_wrk_level, QcpuTid(), t_ns, tc_ns, g_qcpu_wrk_window, g_qcpu_wrk,
                                    quest_cpu::kWrkDefs, rows, quest_cpu::kWLoop);
  QcpuLogLines(quest_cpu::FormatLines("wrk", quest_cpu::kWrkDefs, rows, g_qcpu_wrk, quest_cpu::kWrkCounterNames,
                                      frames, head));
}
// Top of every worker iteration (before its loop scope): a Present handled by the previous
// iteration closes the worker's frame here (latch, window, line).
inline void QcpuWrkLoopTop() {
  if (!g_qcpu_wrk_present_pending) [[likely]] return;
  g_qcpu_wrk_present_pending = false;
  const uint8_t level = uint8_t(REXCVAR_GET(gta4_quest_cpu_buckets));
  if (level != g_qcpu_wrk_level) [[unlikely]] {
    g_qcpu_wrk_level = level;
    if (level) {
      g_qcpu_wrk.ResetWindow();
      g_qcpu_wrk_window.Start();
    }
    return;
  }
  if (!level) return;
  if (++g_qcpu_wrk_window.frames < kQcpuLogFrames) return;
  QcpuWrkLog();
  g_qcpu_wrk.ResetWindow();
  g_qcpu_wrk_window.Start();
}

// ---- title thread ------------------------------------------------------------------------------
inline bool QcpuTitleOn(uint8_t min_level) {
  return g_qcpu_title_level.load(std::memory_order_relaxed) >= min_level &&
         QcpuSelf() == g_qcpu_title_thread.load(std::memory_order_relaxed);
}
inline void QcpuTitleLog(uint8_t level) {
  const double frames = double(g_qcpu_title_window.frames);
  const double t_ns = QcpuTimerNs(), tc_ns = QcpuCpuTimerNs();
  const auto rows = quest_cpu::Compute(quest_cpu::kTitleDefs, g_qcpu_title, frames, t_ns, tc_ns);
  std::string head = QcpuHead(level, QcpuTid(), t_ns, tc_ns, g_qcpu_title_window, g_qcpu_title,
                              quest_cpu::kTitleDefs, rows, quest_cpu::kTCapture);
  // The title's own (game + recompiled D3D) CPU: thread CPU minus the capture's busy wall
  // (waits excluded); an estimate, the capture is timed by wall.
  const uint64_t cpu_now = QcpuThreadCpuNs();
  const double cpu_ms = g_qcpu_title_window.cpu0 && cpu_now >= g_qcpu_title_window.cpu0
                            ? double(cpu_now - g_qcpu_title_window.cpu0) / 1e6 / frames
                            : -1;
  head += fmt::format(" | game_est_ms={}",
                      QcpuMs(cpu_ms < 0 ? -1 : std::max(0.0, cpu_ms - quest_cpu::BusyMs(quest_cpu::kTitleDefs, rows,
                                                                                         quest_cpu::kTCapture))));
  QcpuLogLines(quest_cpu::FormatLines("title", quest_cpu::kTitleDefs, rows, g_qcpu_title,
                                      quest_cpu::kTitleCounterNames, frames, head));
}
// SubmitTitleCommand, a Present captured (the title thread; every frame).
inline void QcpuTitlePresent() {
  const uint64_t self = QcpuSelf();
  if (g_qcpu_title_thread.load(std::memory_order_relaxed) != self) [[unlikely]] {
    g_qcpu_title_thread.store(self, std::memory_order_relaxed);
    g_qcpu_title_tid.store(QcpuTid(), std::memory_order_relaxed);
    g_qcpu_title_clock.store(QcpuClockOf(self), std::memory_order_relaxed);
  }
  const uint8_t level = uint8_t(REXCVAR_GET(gta4_quest_cpu_buckets));
  const uint8_t old = g_qcpu_title_level.load(std::memory_order_relaxed);
  if (level != old) [[unlikely]] {
    g_qcpu_title_level.store(level, std::memory_order_relaxed);
    if (level) {
      g_qcpu_title.ResetWindow();
      g_qcpu_title_window.Start();
    }
    return;
  }
  if (!level) return;
  if (++g_qcpu_title_window.frames < kQcpuLogFrames) return;
  QcpuTitleLog(level);
  g_qcpu_title.ResetWindow();
  g_qcpu_title_window.Start();
}

// ---- cmd_tap hookup and the R11 dual-run (gta4_quest_r11_tap) ----------------------------
uint8_t g_qcpu_tap_mode = 0;              // recorder latch
std::atomic<bool> g_qcpu_tap_on{false};   // mode >= 1 and the tap digests (read off the recorder too)
uint32_t g_qcpu_tap_period = 64;
VkCommandBuffer g_qcpu_tap_dry = VK_NULL_HANDLE;
bool g_qcpu_tap_dry_fresh = false;  // the dry stream's segment was reset this frame (see QcpuTapBeforeDraw)
quest_oracle::TapOracleTally g_qcpu_tap_tally;
uint64_t g_qcpu_tap_frames = 0;
uint64_t g_qcpu_tap_draws = 0;
uint32_t g_qcpu_tap_dumps = 0;
struct QcpuTapPending {
  quest_oracle::TapDigest dry;
  quest_oracle::TapExpect expect = quest_oracle::TapExpect::kEqual;
  uint64_t tag = 0;
} g_qcpu_tap_pending;

inline bool QcpuTapOn() { return g_qcpu_tap_on.load(std::memory_order_relaxed); }
// Recorder frame begin (QcpuRecFrameBegin).
void QcpuTapLatch() {
  const uint32_t mode = REXCVAR_GET(gta4_quest_r11_tap);
  g_qcpu_tap_mode = uint8_t(mode);
  if (mode < 2 && g_qcpu_tap_dry) [[unlikely]] {
    quest_oracle::DestroyDetachedStream(g_qcpu_tap_dry);  // CmdTapLive() follows the tap mode again
    g_qcpu_tap_dry = VK_NULL_HANDLE;
  }
  const bool on = mode >= 1 && quest_oracle::CmdTapLive();
  g_qcpu_tap_on.store(on, std::memory_order_relaxed);
  if (mode >= 2 && on && !g_qcpu_tap_dry) [[unlikely]] g_qcpu_tap_dry = quest_oracle::CreateDetachedStream();
  if (mode >= 2) g_qcpu_tap_period = std::max<uint32_t>(4, REXCVAR_GET(gta4_quest_r11_tap_period));
  g_qcpu_tap_dry_fresh = false;
}
// Recorder frame end (QcpuRecFrameEnd): the tap-or line every 300 frames of mode >= 2.
void QcpuTapEndFrame() {
  if (g_qcpu_tap_mode < 2) [[likely]] {
    if (g_qcpu_tap_frames) [[unlikely]] {  // a partial window: its counts must not leak into the next one
      g_qcpu_tap_tally = {};
      g_qcpu_tap_frames = 0;
    }
    return;
  }
  if (++g_qcpu_tap_frames < kQcpuLogFrames) return;
  QcpuLogLines({fmt::format("GTA4CPU tap-or frames={} mode={} period={} dry={} {}", g_qcpu_tap_frames,
                            g_qcpu_tap_mode, g_qcpu_tap_period, g_qcpu_tap_dry ? 1 : 0, g_qcpu_tap_tally.Line())});
  g_qcpu_tap_tally = {};
  g_qcpu_tap_frames = 0;
}
// RecordIndexedPrimitive, right before the plain vkCmdDrawIndexed (mode >= 1). Mode >= 2: the
// dry side of the pair (state inherited from the real stream, the same draw or a control), then
// the real slice is opened. True when QcpuTapAfterDraw must close the pair.
// R11 (gta4_quest_r11 bit 1, quest/cpu/r11_cuts.inc): `reemit` (the state cache, given when this
// draw's pipeline changed with the dynamic trackers kept): the dry side first emits every dynamic
// state the cache holds -- what the old path emitted after a pipeline change -- and the pair is a
// real old-vs-new pair (kL1Dyn: L1 may differ only in kind "dynamic", L2 / L2s must not).
template <class Dfn, class Cache>
bool QcpuTapBeforeDraw(const Dfn& dfn, VkCommandBuffer command_buffer, uint32_t index_count, uint32_t first_index,
                       int32_t vertex_offset, uint64_t tag, const std::optional<std::array<uint32_t, 6>>& viewport,
                       const Cache* reemit) {
  quest_oracle::NoteDrawTag(command_buffer, tag);
  if (g_qcpu_tap_mode < 2 || !g_qcpu_tap_dry) return false;
  const VkCommandBuffer dry = g_qcpu_tap_dry;
  if (!g_qcpu_tap_dry_fresh) [[unlikely]] {
    // nothing begins the detached stream, so its segment (per-draw hash list, counters) grew with
    // every dual-run draw of the process. vkBeginCommandBuffer on a detached stream is the tap's
    // ResetSegment, never forwarded to the driver (cmd_tap.cpp TBeginCommandBuffer); once per frame.
    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    dfn.vkBeginCommandBuffer(dry, &begin_info);
    g_qcpu_tap_dry_fresh = true;
  }
  QcpuTapPending& p = g_qcpu_tap_pending;
  const uint64_t n = g_qcpu_tap_draws++;
  p.expect = quest_oracle::TapExpect::kEqual;
  if (g_qcpu_tap_mode >= 3) {
    const uint64_t phase = n % g_qcpu_tap_period;
    if (phase == g_qcpu_tap_period / 4) p.expect = quest_oracle::TapExpect::kL1Diff;
    else if (phase == (3 * g_qcpu_tap_period) / 4 && viewport) p.expect = quest_oracle::TapExpect::kL1Only;
  }
  p.tag = tag;
  quest_oracle::SliceBegin(dry, command_buffer);
  if (reemit) {  // The old path's emission after a pipeline change, on the dry side
    const Cache& c = *reemit;
    uint32_t reemitted = 0;  // a cache Reset inside the bind (temporal draws) leaves nothing
    if (const auto& v = c.last_viewport()) {
      ++reemitted;
      const VkViewport vp{std::bit_cast<float>((*v)[0]), std::bit_cast<float>((*v)[1]), std::bit_cast<float>((*v)[2]),
                          std::bit_cast<float>((*v)[3]), std::bit_cast<float>((*v)[4]), std::bit_cast<float>((*v)[5])};
      dfn.vkCmdSetViewport(dry, 0, 1, &vp);
    }
    if (const auto& r = c.last_scissor()) {
      ++reemitted;
      const VkRect2D sc{{int32_t((*r)[0]), int32_t((*r)[1])}, {uint32_t((*r)[2]), uint32_t((*r)[3])}};
      dfn.vkCmdSetScissor(dry, 0, 1, &sc);
    }
    if (const auto& b = c.last_depth_bias()) {
      ++reemitted;
      dfn.vkCmdSetDepthBias(dry, std::bit_cast<float>((*b)[0]), std::bit_cast<float>((*b)[1]),
                            std::bit_cast<float>((*b)[2]));
    }
    if (const auto& st = c.last_stencil()) {
      ++reemitted;
      for (uint32_t face = 0; face < 2; ++face) {
        const VkStencilFaceFlags flag = face ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
        dfn.vkCmdSetStencilReference(dry, flag, (*st)[face * 3 + 0]);
        dfn.vkCmdSetStencilCompareMask(dry, flag, (*st)[face * 3 + 1]);
        dfn.vkCmdSetStencilWriteMask(dry, flag, (*st)[face * 3 + 2]);
      }
    }
    if (const auto& b = c.last_blend_constants()) {
      ++reemitted;
      const float k[4] = {std::bit_cast<float>((*b)[0]), std::bit_cast<float>((*b)[1]), std::bit_cast<float>((*b)[2]),
                          std::bit_cast<float>((*b)[3])};
      dfn.vkCmdSetBlendConstants(dry, k);
    }
    // nothing re-emitted (the bind reset the cache afterwards): the sides are identical -- a plain
    // kEqual pair, not a kL1Dyn one (which needs an L1 difference and would fail falsely).
    if (reemitted && p.expect == quest_oracle::TapExpect::kEqual) p.expect = quest_oracle::TapExpect::kL1Dyn;
  }
  if (p.expect == quest_oracle::TapExpect::kL1Only) {
    // Control B: the viewport the state cache says is bound, again (a no-op for the GPU).
    const auto& v = *viewport;
    const VkViewport vp{std::bit_cast<float>(v[0]), std::bit_cast<float>(v[1]), std::bit_cast<float>(v[2]),
                        std::bit_cast<float>(v[3]), std::bit_cast<float>(v[4]), std::bit_cast<float>(v[5])};
    dfn.vkCmdSetViewport(dry, 0, 1, &vp);
  }
  // Control A: a different vertexOffset (L1 carries first* / vertexOffset raw).
  dfn.vkCmdDrawIndexed(dry, index_count, 1, first_index,
                       vertex_offset + (p.expect == quest_oracle::TapExpect::kL1Diff ? 1 : 0), 0);
  p.dry = quest_oracle::SliceEnd(dry);
  quest_oracle::SliceBegin(command_buffer);
  return true;
}
inline void QcpuTapAfterDraw(VkCommandBuffer command_buffer) {
  QcpuTapPending& p = g_qcpu_tap_pending;
  const quest_oracle::TapDigest real = quest_oracle::SliceEnd(command_buffer);
  const quest_oracle::TapCompareResult r = quest_oracle::TapCompare(real, p.dry);
  const bool failed =
      g_qcpu_tap_tally.Add(r, p.expect, quest_oracle::TapKindBit(quest_oracle::kTapKindDynamic));
  if (p.expect == quest_oracle::TapExpect::kEqual) quest_oracle::CountSliceCompare(real, p.dry);
  if (failed && g_qcpu_tap_dumps < 8) {
    ++g_qcpu_tap_dumps;
    QcpuLogLines({fmt::format(
        "GTA4CPU tap-or FAIL frame={} cmd={} expect={} l1={} l2={} l2s={} kinds={} events={}/{} draws={}/{} "
        "degraded={}/{}",
        p.tag >> 32, uint32_t(p.tag), uint32_t(p.expect), r.l1, r.l2, r.l2s, quest_oracle::TapKindList(r.l1_kinds),
        real.events, p.dry.events, real.draws, p.dry.draws, real.degraded, p.dry.degraded)});
  }
}
// NoteBank of a constant bank (mode >= 1 while the tap digests).
inline void QcpuTapNoteBank(VkDeviceAddress address, size_t bytes) {
  if (QcpuTapOn()) [[unlikely]] quest_oracle::NoteBank(address, uint32_t(bytes));
}
}  // namespace

// Timer macros (one per source line). QCPU_*_NAMED gives the scope a name for an explicit Stop().
#define QCPU_CAT_(a, b) a##b
#define QCPU_CAT(a, b) QCPU_CAT_(a, b)
#define QCPU_REC_NAMED(name, b)                                                                    \
  QcpuRecScope name(g_qcpu_rec, (b), g_qcpu_rec_level >= quest_cpu::kRecDefs[(b)].level,           \
                    (quest_cpu::kRecDefs[(b)].flags & quest_cpu::kCpu) != 0)
#define QCPU_REC(b) QCPU_REC_NAMED(QCPU_CAT(qcpu_rec_, __LINE__), b)
#define QCPU_REC_SEQ(name, first, min_level) QcpuRecSeq name(g_qcpu_rec, (first), g_qcpu_rec_level >= (min_level))
#define QCPU_REC_COUNT(counter, n)                                         \
  do {                                                                     \
    if (g_qcpu_rec_level) [[unlikely]] g_qcpu_rec.counts[(counter)] += (n); \
  } while (0)
// An IB bind outside RecordIndexedPrimitive's plain path (primitive / UP index buffers): the next
// plain bind has no known predecessor (ib_checked / ib_same).
#define QCPU_REC_IB_OTHER()                                                 \
  do {                                                                      \
    if (g_qcpu_rec_level) [[unlikely]] g_qcpu_rec_state.ib_valid = false;   \
  } while (0)
// A dynamic-state emission of `n` calls; `pipe_changed`: this draw's pipeline bind reset the cache.
#define QCPU_REC_DYN(pipe_changed, n)                                       \
  do {                                                                      \
    if (g_qcpu_rec_level) [[unlikely]] {                                    \
      g_qcpu_rec.counts[quest_cpu::kRcDyn] += (n);                          \
      if (pipe_changed) g_qcpu_rec.counts[quest_cpu::kRcDynAfterPipe] += (n); \
    }                                                                       \
  } while (0)
#define QCPU_WRK_NAMED(name, b) \
  QcpuWrkScope name(g_qcpu_wrk, (b), g_qcpu_wrk_level >= quest_cpu::kWrkDefs[(b)].level, false)
#define QCPU_WRK(b) QCPU_WRK_NAMED(QCPU_CAT(qcpu_wrk_, __LINE__), b)
#define QCPU_WRK_COUNT(counter, n)                                         \
  do {                                                                     \
    if (g_qcpu_wrk_level) [[unlikely]] g_qcpu_wrk.counts[(counter)] += (n); \
  } while (0)
#define QCPU_TITLE_NAMED(name, b) \
  QcpuTitleScope name(g_qcpu_title, (b), QcpuTitleOn(quest_cpu::kTitleDefs[(b)].level), false)
#define QCPU_TITLE(b) QCPU_TITLE_NAMED(QCPU_CAT(qcpu_title_, __LINE__), b)

// instrumentation: the renderer side (cvars, the recorder latch, the noinline callees of the sites).
#include "../m61/m61.inc"
