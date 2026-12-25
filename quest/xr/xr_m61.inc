// instrumentation: the cross-thread state and the exported calls of quest/xr/quest_m61.h. Included by quest_xr.cpp
// inside namespace quest_xr (exported, after the anonymous namespace), so FramePresented / TagGuestImage /
// DtRecFrameBegin / ThreadRole / M29StageEnd / TitleAfterPresent below it can stamp with no renderer line (rexui: no
// -fprofile-use, no LTO; an inline gate here costs no profile).
//
// Switches (all default off): renderer cvar gta4_quest_m61 (bits of quest_m61::Bit, latched by the recorder and sent
// here by M61SetBits), gta4_quest_m61_probe (N round trips of one probe run), launch prop debug.gta4.m61_wrap (bit 1:
// wrap vkEndCommandBuffer / vkQueueSubmit for the timeline's end_cb / submit_ret; read once at device creation; unset:
// nothing wrapped), prop debug.gta4.m61_probe_sets (hex cpu masks, default "3,3c,0"; 0 = every core; read when a probe
// run starts, each worker re-pinned to its set's mask).
// With every bit 0 each call below is one relaxed load and a return; nothing here records a Vulkan command, takes a
// renderer lock or writes memory the earlier version does not own: the recorded command stream is unchanged by construction.
//
// Lines (logcat tag GTA4CPU, WARN), every 300 recorder frames, formatted by the recorder at its window end
// (quest/m61/m61_logic.h): m61-tl / m61-bound (bit 1), m61-play (8), m61-gw / m61-title / m61-sched (4), m61-fcmd (256),
// m61-self (any bit); m61-probe at the end of each probe phase (512). The renderer adds m61-cls (16) / m61-walk (32) and
// m61-clk (gta4_quest_cpu_buckets_clock switches; quest/m61/m61.inc). Report: quest/tools/m61/m61_report.py.
// The pacer gate (pace_point 0: the camera hook on the UPDATE thread) is paired with the guest Presents by game frame
// (m61::PgRing / m61::PgPair): quest/m61/README.md corrects the SPEC's gate model.
namespace {
namespace m61 = quest_m61;
std::atomic<uint32_t> g_m61_bits{0};
inline uint32_t M61B() { return g_m61_bits.load(std::memory_order_relaxed); }
constexpr uint32_t kM61Ring = 64;  // frames in flight are a handful; F-4 is finalised
constexpr uint32_t kM61Window = 300;

#if defined(__aarch64__)
uint64_t M61TickMulInit() {
  uint64_t frequency = 0;
  asm volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
  return frequency ? uint64_t(((unsigned __int128)1000000000u << 32) / frequency) : 0;
}
const uint64_t g_m61_tick_mul = M61TickMulInit();
#endif
// The same wall clock as the renderer's QcpuNowNs (cntvct_el0; monotonic across threads).
inline int64_t M61Now() {
#if defined(__aarch64__)
  if (g_m61_tick_mul) [[likely]] {
    uint64_t ticks;
    asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks) : : "memory");
    return int64_t(((unsigned __int128)ticks * g_m61_tick_mul) >> 32);
  }
#endif
  return int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                     std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline int64_t M61ThreadCpu() {
  timespec ts{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return -1;
  return int64_t(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

// ---- the frame ring (item 1) ----------------------------------------------------------------------------------------
struct M61Slot {
  std::atomic<uint32_t> frame{0};
  std::atomic<int64_t> t[m61::kStages] = {};
  std::atomic<int64_t> fence_ns{0}, prev_rec_end{0}, g_wait{-1};
  std::atomic<int64_t> pace_gate{-1};  // camera-hook pacer gate waits charged at this guest Present (round 2)
  std::atomic<uint32_t> flags{0};
  // title (item 4b), written by the title thread
  std::atomic<int64_t> title_wall{0}, title_cpu{0}, title_fwait{0}, title_pgate{0}, title_fwait_off{0};
  std::atomic<int64_t> title_blk[m61::kWaitKinds] = {};
  std::atomic<uint32_t> title_calls[m61::kWaitKinds] = {};
  // the recorder only
  uint32_t rec_tag = 0;  // the frame these recorder fields belong to
  uint8_t cls = 0;
  bool play_set = false;
  m61::PlayAcc play;
};
M61Slot g_m61_ring[kM61Ring];
std::atomic<uint32_t> g_m61_lost{0};
enum M61Thread { kM61TRec, kM61TWrk, kM61TTitle, kM61TPlay };
std::atomic<uint64_t> g_m61_stamps[4] = {};
// first write wins (begin-type stamps) / last wins (end-type)
inline bool M61LastWins(uint32_t stage) {
  return stage == m61::kSFencePass || stage == m61::kSHandoff || stage == m61::kSRecEnd || stage == m61::kSEndCb ||
         stage == m61::kSSubmitRet;
}
// Claims the ring slot of `frame` (guest_present / rec_start): a slot of another frame is cleared.
M61Slot* M61Claim(uint32_t frame) {
  if (!frame) return nullptr;
  M61Slot& s = g_m61_ring[frame & (kM61Ring - 1)];
  uint32_t cur = s.frame.load(std::memory_order_acquire);
  if (cur == frame) return &s;
  if (!s.frame.compare_exchange_strong(cur, frame, std::memory_order_acq_rel)) return cur == frame ? &s : nullptr;
  for (auto& t : s.t) t.store(0, std::memory_order_relaxed);
  s.fence_ns.store(0, std::memory_order_relaxed);
  s.prev_rec_end.store(0, std::memory_order_relaxed);
  s.g_wait.store(-1, std::memory_order_relaxed);
  s.pace_gate.store(-1, std::memory_order_relaxed);
  s.flags.store(0, std::memory_order_relaxed);
  s.title_wall.store(0, std::memory_order_relaxed);
  s.title_cpu.store(0, std::memory_order_relaxed);
  s.title_fwait.store(0, std::memory_order_relaxed);
  s.title_pgate.store(0, std::memory_order_relaxed);
  s.title_fwait_off.store(0, std::memory_order_relaxed);
  for (auto& b : s.title_blk) b.store(0, std::memory_order_relaxed);
  for (auto& c : s.title_calls) c.store(0, std::memory_order_relaxed);
  return &s;
}
M61Slot* M61Find(uint32_t frame) {
  if (!frame) return nullptr;
  M61Slot& s = g_m61_ring[frame & (kM61Ring - 1)];
  if (s.frame.load(std::memory_order_acquire) == frame) return &s;
  g_m61_lost.fetch_add(1, std::memory_order_relaxed);
  return nullptr;
}
inline void M61Put(M61Slot* s, uint32_t stage, int64_t now) {
  if (!s || stage >= m61::kStages) return;
  if (M61LastWins(stage)) {
    s->t[stage].store(now, std::memory_order_relaxed);
  } else {
    int64_t zero = 0;
    s->t[stage].compare_exchange_strong(zero, now, std::memory_order_relaxed);
  }
}
thread_local uint32_t t_m61_rec_frame = 0;    // the recorder's current frame (M61RecStart .. M61RecEnd)
thread_local bool t_m61_in_rec = false;       // inside a recorder job (M61RecStart .. M61RecEnd; also a job without a frame)
thread_local uint32_t t_m61_title_frame = 0;  // the title thread's last guest Present
std::atomic<int64_t> g_m61_last_signal{0};    // the newest guest_signal stamp (item 4a sig_to_seen)
std::atomic<int64_t> g_m61_pending_gwait{0};  // closed poll episodes not yet charged to a frame (item 4a)
// the lockstep pacer's camera-hook gate (pace_point 0, the UPDATE thread) -> guest Present (the title thread) pairing:
// every gate pass is one ring entry tagged with its game frame; every Present drains the ring and takes the pass of the
// frame it shows (m61::PgRing / m61::PgPair; round 3, N1: round 2's "waits since the last Present" aliased in the
// update / title pipeline; round 4, MINOR-1: round 3's call order bound one frame early for a whole regime after a
// frame without a pass). g_m61_pair: the title thread's only. Pairing counters: cumulative.
m61::PgRing g_m61_pg;
m61::PgPair g_m61_pair;
std::atomic<uint32_t> g_m61_pg_empty{0}, g_m61_pg_stale{0}, g_m61_pg_unpin{0}, g_m61_pg_repin{0}, g_m61_pg_dup{0};
thread_local bool t_m61_presenter = false;  // this thread presents (a gate pass made here trails its own Present)
// this thread's own running total of camera-hook gate waits (the title reads its own in M61TitleExit: 0 on the device,
// the hook gates on the update thread; the title line prints the paired per-Present value as ugate)
thread_local int64_t t_m61_pgate_ns = 0;

// slot fence ownership (gpu_done): the frame that last passed the fence of a slot (m61::FenceOwnerPass; the recorder,
// and the render worker's texture-lock flush present while the recorder is idle: atomics, round 2)
std::atomic<uint32_t> g_m61_slot_owner[4] = {};
thread_local int64_t t_m61_fence_t0 = 0;  // (per thread: the worker's flush present passes a slot fence too)
std::atomic<uint32_t> g_m61_fence_outside{0};  // (CompleteNativeFrameSlot may run outside a recorder frame)
// the command buffer -> frame map of the device wrappers (written by the recorder, read by the wrappers' thread; one
// entry per command buffer: m61::CbMap)
m61::CbMap g_m61_cbs;
inline uint32_t M61FrameOfCb(uint64_t cb) { return g_m61_cbs.FrameOf(cb); }

// ---- sched (item 4c) ------------------------------------------------------------------------------------------------
std::atomic<int32_t> g_m61_tids[m61::kSchedRoles] = {};
inline void M61NoteTid(int role) {
  if (g_m61_tids[role].load(std::memory_order_relaxed) == 0)
    g_m61_tids[role].store(int32_t(gettid()), std::memory_order_relaxed);
}
bool M61ReadSched(int32_t tid, m61::SchedStat* out) {
  if (tid <= 0) return false;
  char path[64];
  std::snprintf(path, sizeof(path), "/proc/self/task/%d/schedstat", int(tid));
  FILE* f = std::fopen(path, "re");
  if (!f) return false;
  char buf[128] = {};
  const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
  std::fclose(f);
  buf[n] = 0;
  return m61::ParseSchedStat(buf, out);
}

// ---- guest poll (item 4a) -------------------------------------------------------------------------------------------
std::mutex g_m61_gw_m;
m61::GwWindow g_m61_gw;  // (under g_m61_gw_m: written by the polling thread, read + cleared by the recorder)
thread_local int64_t t_m61_fwait_ns = 0;  // closed episodes of this thread (the title reads its own)
thread_local int64_t t_m61_fwait_off_ns = 0;  // ... their off-CPU time outside rex waits (round 2)

// ---- play (item 3) --------------------------------------------------------------------------------------------------
std::mutex g_m61_play_m;
std::deque<m61::PlayAcc> g_m61_play_q;  // closed frames, each tagged with its recorder frame (under g_m61_play_m)

// ---- windows (the recorder only) ------------------------------------------------------------------------------------
struct M61Win {
  uint32_t bits = 0, w = 0, frames = 0;
  uint32_t last_final = 0;
  uint32_t first_valid = 0;  // frames before it were (partly) recorded under the previous bits: never finalised (round 2)
  int64_t last_rec_end = 0;
  m61::TlWindow tl;
  m61::PlayWindow play;
  m61::TitleWindow title;
  m61::FcmdWindow fcmd;
  m61::SchedStat sched0[m61::kSchedRoles];
  bool sched_have[m61::kSchedRoles] = {};
  uint64_t stamps0[4] = {};
  uint32_t lost0 = 0;
  uint32_t pg_empty0 = 0, pg_stale0 = 0, pg_over0 = 0;  // (round 3) the pairing counters at the window start
  uint32_t pg_unpin0 = 0, pg_repin0 = 0, pg_dup0 = 0;    // (round 4)
  double now_ns = 0, cpu_ns = 0, fin_ns = 0, log_us = 0;
  bool probe_in_window = false;
  bool wrap = false;
  bool after_log = false;  // a window was logged at the end of the last job: the next job is kFlAfterLog (MINOR 4)
  uint32_t jobs0 = 0;      // jobs of the window without a timeline frame (MINOR 9)
};
std::atomic<uint32_t> g_m61_clock{0};  // gta4_quest_cpu_buckets_clock as latched (m61-self clk=; M61SetBits)
M61Win* g_m61_win = nullptr;  // allocated at the first enable (recorder)
std::atomic<bool> g_m61_reset{false};  // bits changed: the recorder restarts its windows
std::atomic<bool> g_m61_wrapped{false};

void M61Log(const std::string& line) { __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line.c_str()); }
void M61LogAll(const std::vector<std::string>& lines) {
  for (const std::string& l : lines) M61Log(l);
}

// ---- the probe (item 8) ---------------------------------------------------------------------------------------------
inline long M61Futex(std::atomic<uint32_t>* a, int op, uint32_t val, const timespec* timeout) {
  return syscall(SYS_futex, reinterpret_cast<uint32_t*>(a), op, val, timeout, nullptr, 0);
}
struct M61ProbeWorker {
  std::atomic<uint32_t> seq{0}, ack{0};
  std::atomic<int64_t> t1{0}, t2{0};
  std::atomic<int32_t> cpu{-1};
  // the wanted cpu mask (0 = every core: m61::ProbeCpuBits) and its generation; the worker re-pins itself at its next
  // wake when the generation moved (debug.gta4.m61_probe_sets changed between runs)
  std::atomic<uint32_t> mask{0}, mask_gen{1};
  uint32_t applied_gen = 0;  // (the worker only)
};
void M61ProbePin(M61ProbeWorker* w) {
  const uint32_t gen = w->mask_gen.load(std::memory_order_acquire);
  if (gen == w->applied_gen) return;
  w->applied_gen = gen;
  const uint32_t bits = m61::ProbeCpuBits(w->mask.load(std::memory_order_relaxed));
  cpu_set_t set;
  CPU_ZERO(&set);
  for (int c = 0; c < 32; ++c)
    if ((bits >> c) & 1) CPU_SET(c, &set);
  sched_setaffinity(gettid(), sizeof(set), &set);  // (cores beyond the device's are ignored by the kernel)
}
void M61ProbeLoop(M61ProbeWorker* w) {
  pthread_setname_np(pthread_self(), "M61Probe");
  setpriority(PRIO_PROCESS, gettid(), -4);
  M61ProbePin(w);  // (mask 0 too: the thread inherited the recorder's ThreadRole pin)
  uint32_t last = 0;
  for (;;) {
    uint32_t s;
    while ((s = w->seq.load(std::memory_order_acquire)) == last) M61Futex(&w->seq, FUTEX_WAIT_PRIVATE, last, nullptr);
    last = s;
    M61ProbePin(w);  // (a re-pin happens on the untimed warm-up trip of a set: M61ProbeTick)
    w->t1.store(M61Now(), std::memory_order_relaxed);
    w->cpu.store(sched_getcpu(), std::memory_order_relaxed);
    w->t2.store(M61Now(), std::memory_order_relaxed);
    w->ack.store(s, std::memory_order_release);
    M61Futex(&w->ack, FUTEX_WAKE_PRIVATE, 1, nullptr);
  }
}
struct M61Probe {
  std::vector<uint32_t> sets;
  std::vector<std::string> set_names;
  std::vector<M61ProbeWorker*> workers;  // (parked for the process lifetime once created)
  uint32_t n = 0, set = 0, phase = 0, k = 0;
  bool running = false, failed = false;
  m61::ProbeStats stats;
};
M61Probe g_m61_probe;  // the recorder only
std::atomic<uint32_t> g_m61_probe_req{0};
uint32_t g_m61_probe_last = 0;  // (M61SetBits: a change to a non-zero value starts a run)
// One round trip from the recorder; false: the worker did not answer within 1 s (the run is abandoned).
bool M61ProbeTrip(M61ProbeWorker& w, bool spin, m61::ProbeTrip* out) {
  const uint32_t s = w.seq.load(std::memory_order_relaxed) + 1;
  const int64_t t0 = M61Now();
  w.seq.store(s, std::memory_order_release);
  M61Futex(&w.seq, FUTEX_WAKE_PRIVATE, 1, nullptr);
  if (spin) {
    while (w.ack.load(std::memory_order_acquire) != s && M61Now() - t0 < 50000) {
    }
  }
  const timespec slice{0, 100 * 1000 * 1000};
  for (uint32_t a; (a = w.ack.load(std::memory_order_acquire)) != s;) {
    if (M61Now() - t0 > 1000000000LL) return false;
    M61Futex(&w.ack, FUTEX_WAIT_PRIVATE, a, &slice);
  }
  const int64_t t3 = M61Now();
  out->wake = w.t1.load(std::memory_order_relaxed) - t0;
  out->back = t3 - w.t2.load(std::memory_order_relaxed);
  out->rt = t3 - t0;
  out->cpu = w.cpu.load(std::memory_order_relaxed);
  return true;
}
// Recorder, M29StageEnd("recorder"): one step of a probe run (phase frame: one trip per frame; burst: N trips now,
// joined by blocking, then by spinning up to 50 us first).
void M61ProbeTick() {
  M61Probe& p = g_m61_probe;
  if (!p.running) {
    const uint32_t n = g_m61_probe_req.exchange(0, std::memory_order_relaxed);
    if (!n) return;
    char text[PROP_VALUE_MAX] = {};
    __system_property_get("debug.gta4.m61_probe_sets", text);
    p.sets = m61::ParseProbeSets(text);
    p.set_names.clear();
    for (uint32_t m : p.sets) {
      char b[16];
      std::snprintf(b, sizeof(b), "%x", m);
      p.set_names.push_back(b);
    }
    p.n = std::min<uint32_t>(n, 4096);
    p.set = p.phase = p.k = 0;
    p.stats = m61::ProbeStats{};
    p.running = !p.sets.empty();
    p.failed = false;
    if (!p.running) return;
  }
  if (g_m61_win) g_m61_win->probe_in_window = true;
  while (p.workers.size() <= p.set) {
    auto* w = new M61ProbeWorker;
    w->mask.store(p.sets[p.workers.size()], std::memory_order_relaxed);
    std::thread(M61ProbeLoop, w).detach();
    p.workers.push_back(w);
  }
  M61ProbeWorker& w = *p.workers[p.set];
  const char* phases[3] = {"frame", "burst", "burst"};
  const char* joins[3] = {"block", "block", "spin"};
  if (p.phase == 0 && p.k == 0) {  // a set starts: the worker takes this run's mask (label = mask), one untimed trip
    if (w.mask.load(std::memory_order_relaxed) != p.sets[p.set]) {
      w.mask.store(p.sets[p.set], std::memory_order_relaxed);
      w.mask_gen.fetch_add(1, std::memory_order_release);
    }
    m61::ProbeTrip warm;
    if (!M61ProbeTrip(w, false, &warm)) {
      M61Log("GTA4CPU m61-probe set=" + p.set_names[p.set] + " phase=warm FAILED: no answer within 1 s (run abandoned)");
      p.running = false;
      return;
    }
  }
  const uint32_t trips = p.phase == 0 ? 1 : p.n;
  const int64_t c0 = M61ThreadCpu();
  for (uint32_t i = 0; i < trips; ++i) {
    m61::ProbeTrip t;
    if (!M61ProbeTrip(w, p.phase == 2, &t)) {
      M61Log("GTA4CPU m61-probe set=" + p.set_names[p.set] + " phase=" + phases[p.phase] +
             " FAILED: no answer within 1 s (run abandoned)");
      p.running = false;
      return;
    }
    p.stats.Add(t);
  }
  const int64_t c1 = M61ThreadCpu();
  if (c0 >= 0 && c1 >= c0) p.stats.disp_cpu_ns += c1 - c0;
  p.k += trips;
  if (p.k < p.n) return;
  M61Log(p.stats.Line(p.set_names[p.set].c_str(), phases[p.phase], joins[p.phase]));
  p.stats = m61::ProbeStats{};
  p.k = 0;
  if (++p.phase < 3) return;
  p.phase = 0;
  if (++p.set >= p.sets.size()) p.running = false;
}

// ---- the device wrappers (debug.gta4.m61_wrap bit 1) ----------------------------------------------------------------
PFN_vkEndCommandBuffer g_m61_real_end = nullptr;
PFN_vkQueueSubmit g_m61_real_submit = nullptr;
VKAPI_ATTR VkResult VKAPI_CALL M61EndHook(VkCommandBuffer cb) {
  const VkResult r = g_m61_real_end(cb);
  if (M61B() & m61::kBitTl) [[unlikely]] {
    if (const uint32_t frame = M61FrameOfCb(uint64_t(reinterpret_cast<uintptr_t>(cb))))
      M61Put(M61Find(frame), m61::kSEndCb, M61Now());
  }
  return r;
}
VKAPI_ATTR VkResult VKAPI_CALL M61SubmitHook(VkQueue queue, uint32_t count, const VkSubmitInfo* infos, VkFence fence) {
  const VkResult r = g_m61_real_submit(queue, count, infos, fence);
  if (M61B() & m61::kBitTl) [[unlikely]] {
    const int64_t now = M61Now();
    for (uint32_t i = 0; infos && i < count; ++i)
      for (uint32_t j = 0; j < infos[i].commandBufferCount; ++j)
        if (const uint32_t frame =
                M61FrameOfCb(uint64_t(reinterpret_cast<uintptr_t>(infos[i].pCommandBuffers[j]))))
          M61Put(M61Find(frame), m61::kSSubmitRet, now);
  }
  return r;
}
// DtWrapDevice (xr_dtrace_exports.inc), after the trace's own wrappers (the earlier version is the outermost layer).
void M61WrapDevice(PFN_vkEndCommandBuffer* end_command_buffer, PFN_vkQueueSubmit* queue_submit) {
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.m61_wrap", text) <= 0) return;
  const unsigned long bits = std::strtoul(text, nullptr, 10);
  if (!(bits & 1) || !end_command_buffer || !queue_submit || !*end_command_buffer || !*queue_submit) return;
  if (*end_command_buffer == M61EndHook || *queue_submit == M61SubmitHook) return;
  g_m61_real_end = *end_command_buffer;
  g_m61_real_submit = *queue_submit;
  *end_command_buffer = M61EndHook;
  *queue_submit = M61SubmitHook;
  g_m61_wrapped.store(true, std::memory_order_relaxed);
  QLOG(ANDROID_LOG_WARN, "vkEndCommandBuffer / vkQueueSubmit wrapped (debug.gta4.m61_wrap %lu; timeline end_cb / "
       "submit_ret; forwarded unchanged)", bits);
}
// DtRecFrameBegin: the frame's command buffer (stage 10 + the wrappers' map).
void M61CmdBegin(uint64_t command_buffer) {
  const uint32_t frame = t_m61_rec_frame;
  M61Put(M61Find(frame), m61::kSCmdBegin, M61Now());
  g_m61_stamps[kM61TRec].fetch_add(1, std::memory_order_relaxed);
  // (a job without a frame maps its buffer to 0: its End / Submit stamp nothing, not the buffer's previous frame)
  g_m61_cbs.Note(command_buffer, frame);
}

// ---- title (TitleAfterPresent) --------------------------------------------------------------------------------------
thread_local int64_t t_m61_title_prev_exit = 0, t_m61_title_prev_cpu = -1, t_m61_title_prev_fwait = 0;
thread_local int64_t t_m61_title_prev_pgate = 0, t_m61_title_prev_fwait_off = 0;
thread_local uint32_t t_m61_title_acct_frame = 0;
// (round 2) the bits epoch of the title's previous account: after a bits change (e.g. bit 4 off and on again) the first
// exit only re-bases, so no title_wall / cpu / blk spans the off period
std::atomic<uint32_t> g_m61_epoch{0};
thread_local uint32_t t_m61_title_epoch = 0;
thread_local rex::thread::WaitAccounting t_m61_title_prev_blk{};
void M61TitleEntry() {
  M61Put(M61Find(t_m61_title_frame), m61::kSCaptureEnd, M61Now());
  g_m61_stamps[kM61TTitle].fetch_add(1, std::memory_order_relaxed);
}
void M61TitleExit() {
  const int64_t now = M61Now();
  const uint32_t frame = t_m61_title_frame;
  M61Slot* s = M61Find(frame);
  M61Put(s, m61::kSTitleReleased, now);
  g_m61_stamps[kM61TTitle].fetch_add(1, std::memory_order_relaxed);
  if (!(M61B() & m61::kBitGw) || frame == t_m61_title_acct_frame) return;  // (one account per guest frame)
  t_m61_title_acct_frame = frame;
  const int64_t cpu = M61ThreadCpu();
  const rex::thread::WaitAccounting& blk = rex::thread::ThisThreadWaitAccounting();
  const uint32_t epoch = g_m61_epoch.load(std::memory_order_relaxed);
  const bool same_epoch = epoch == t_m61_title_epoch;
  t_m61_title_epoch = epoch;
  if (s && same_epoch && t_m61_title_prev_exit && t_m61_title_prev_cpu >= 0 && cpu >= t_m61_title_prev_cpu) {
    s->title_wall.store(now - t_m61_title_prev_exit, std::memory_order_relaxed);
    s->title_cpu.store(cpu - t_m61_title_prev_cpu, std::memory_order_relaxed);
    s->title_fwait.store(t_m61_fwait_ns - t_m61_title_prev_fwait, std::memory_order_relaxed);
    s->title_pgate.store(t_m61_pgate_ns - t_m61_title_prev_pgate, std::memory_order_relaxed);
    s->title_fwait_off.store(t_m61_fwait_off_ns - t_m61_title_prev_fwait_off, std::memory_order_relaxed);
    for (int k = 0; k < m61::kWaitKinds; ++k) {
      s->title_blk[k].store(int64_t(blk.ns[k] - t_m61_title_prev_blk.ns[k]), std::memory_order_relaxed);
      s->title_calls[k].store(blk.calls[k] - t_m61_title_prev_blk.calls[k], std::memory_order_relaxed);
    }
    s->flags.fetch_or(m61::kFlTitle, std::memory_order_relaxed);
  }
  t_m61_title_prev_exit = now;
  t_m61_title_prev_cpu = cpu;
  t_m61_title_prev_fwait = t_m61_fwait_ns;
  t_m61_title_prev_pgate = t_m61_pgate_ns;
  t_m61_title_prev_fwait_off = t_m61_fwait_off_ns;
  t_m61_title_prev_blk = blk;
}
struct M61TitleScope {
  M61TitleScope() {
    if (M61B() & (m61::kBitTl | m61::kBitGw)) [[unlikely]] M61TitleEntry();
  }
  ~M61TitleScope() {
    if (M61B() & (m61::kBitTl | m61::kBitGw)) [[unlikely]] M61TitleExit();
  }
};
// ThreadRole: the sched tids of GtaVkPlay and the retirer (bit 4).
inline void M61NoteRole(const char* role) {
  if (!(M61B() & m61::kBitGw) || !role) [[likely]] return;
  if (std::strcmp(role, "vkplay") == 0) M61NoteTid(m61::kRoleVkplay);
  else if (std::strcmp(role, "retirer") == 0) M61NoteTid(m61::kRoleRetirer);
}

// ---- the recorder's window ------------------------------------------------------------------------------------------
double M61ClockNs() {
  int64_t sum = 0;
  for (int i = 0; i < 1000; ++i) {
    const int64_t a = M61Now();
    sum += M61Now() - a;
  }
  return double(sum) / 1000.0;
}
double M61CpuClockNs() {
  const int64_t w0 = M61Now();
  for (int i = 0; i < 64; ++i) (void)M61ThreadCpu();
  return double(M61Now() - w0) / 64.0;
}
void M61WindowStart(M61Win& v) {
  v.frames = 0;
  v.tl.Clear();
  v.play.Clear();
  v.title.Clear();
  v.fcmd.Clear();
  v.title.tid = g_m61_tids[m61::kRoleTitle].load(std::memory_order_relaxed);
  for (int r = 0; r < m61::kSchedRoles; ++r)
    v.sched_have[r] = M61ReadSched(g_m61_tids[r].load(std::memory_order_relaxed), &v.sched0[r]);
  for (int i = 0; i < 4; ++i) v.stamps0[i] = g_m61_stamps[i].load(std::memory_order_relaxed);
  v.lost0 = g_m61_lost.load(std::memory_order_relaxed);
  v.pg_empty0 = g_m61_pg_empty.load(std::memory_order_relaxed);
  v.pg_stale0 = g_m61_pg_stale.load(std::memory_order_relaxed);
  v.pg_over0 = g_m61_pg.over.load(std::memory_order_relaxed);
  v.pg_unpin0 = g_m61_pg_unpin.load(std::memory_order_relaxed);
  v.pg_repin0 = g_m61_pg_repin.load(std::memory_order_relaxed);
  v.pg_dup0 = g_m61_pg_dup.load(std::memory_order_relaxed);
  v.fin_ns = 0;
  v.probe_in_window = false;
  v.jobs0 = 0;
  g_m61_fence_outside.store(0, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_m61_gw_m);
  g_m61_gw.Clear();
}
void M61Finalise(M61Win& v, uint32_t frame) {
  M61Slot& s = g_m61_ring[frame & (kM61Ring - 1)];
  if (s.frame.load(std::memory_order_acquire) != frame || s.rec_tag != frame) {
    ++v.tl.missing;
    return;
  }
  m61::Frame f;
  f.frame = frame;
  for (int i = 0; i < m61::kStages; ++i) f.t[i] = s.t[i].load(std::memory_order_relaxed);
  f.fence_ns = s.fence_ns.load(std::memory_order_relaxed);
  f.prev_rec_end = s.prev_rec_end.load(std::memory_order_relaxed);
  f.g_wait_ns = s.g_wait.load(std::memory_order_relaxed);
  f.pace_gate_ns = s.pace_gate.load(std::memory_order_relaxed);
  f.flags = s.flags.load(std::memory_order_relaxed) | (s.play_set ? m61::kFlPlay : 0u);
  f.cls = s.cls;
  f.replay_tail_ns = s.play_set ? s.play.replay_ns + s.play.tail_ns : -1;
  f.play_wait_ns = s.play_set ? s.play.PlayWait() : -1;
  // the previous recorder frame's slot fence (the bound rule's w_hand net of it; round 2)
  const M61Slot& q = g_m61_ring[(frame - 1) & (kM61Ring - 1)];
  if (q.frame.load(std::memory_order_acquire) == frame - 1 && q.rec_tag == frame - 1)
    f.prev_fence_ns = (q.flags.load(std::memory_order_relaxed) & m61::kFlFenceSeen)
                          ? q.fence_ns.load(std::memory_order_relaxed) : 0;
  f.title_wall = s.title_wall.load(std::memory_order_relaxed);
  f.title_cpu = s.title_cpu.load(std::memory_order_relaxed);
  f.title_fwait = s.title_fwait.load(std::memory_order_relaxed);
  f.title_pgate = s.title_pgate.load(std::memory_order_relaxed);
  f.title_fwait_off = s.title_fwait_off.load(std::memory_order_relaxed);
  for (int k = 0; k < m61::kWaitKinds; ++k) {
    f.title_blk[k] = s.title_blk[k].load(std::memory_order_relaxed);
    f.title_calls[k] = s.title_calls[k].load(std::memory_order_relaxed);
  }
  const uint32_t bits = v.bits;
  if (bits & m61::kBitTl) v.tl.Add(f);
  if (bits & m61::kBitGw) {
    v.title.Add(f);
    if (f.g_wait_ns >= 0) {
      std::lock_guard<std::mutex> lock(g_m61_gw_m);
      g_m61_gw.wait_cls[f.cls < 3 ? f.cls : 0] += double(f.g_wait_ns);
      ++g_m61_gw.n_cls[f.cls < 3 ? f.cls : 0];
    }
  }
  if ((bits & m61::kBitPlay) && s.play_set) v.play.Add(f.cls, s.play);
}
void M61WindowLog(M61Win& v) {
  const int64_t t0 = M61Now();
  const uint32_t w = ++v.w;
  const double frames = v.frames;
  if (v.bits & m61::kBitTl) {
    v.tl.pg_empty = g_m61_pg_empty.load(std::memory_order_relaxed) - v.pg_empty0;
    v.tl.pg_stale = g_m61_pg_stale.load(std::memory_order_relaxed) - v.pg_stale0;
    v.tl.pg_over = g_m61_pg.over.load(std::memory_order_relaxed) - v.pg_over0;
    v.tl.pg_unpin = g_m61_pg_unpin.load(std::memory_order_relaxed) - v.pg_unpin0;
    v.tl.pg_repin = g_m61_pg_repin.load(std::memory_order_relaxed) - v.pg_repin0;
    v.tl.pg_dup = g_m61_pg_dup.load(std::memory_order_relaxed) - v.pg_dup0;
    M61LogAll(v.tl.Lines(w));
  }
  if (v.bits & m61::kBitPlay) M61LogAll(v.play.Lines(w));
  if (v.bits & m61::kBitGw) {
    {
      std::lock_guard<std::mutex> lock(g_m61_gw_m);
      g_m61_gw.tid = g_m61_tids[m61::kRoleGpoll].load(std::memory_order_relaxed);
      g_m61_gw.same_as_title = g_m61_gw.tid && g_m61_gw.tid == g_m61_tids[m61::kRoleTitle].load(std::memory_order_relaxed);
      char path[64];
      std::snprintf(path, sizeof(path), "/proc/self/task/%d/comm", int(g_m61_gw.tid));
      if (FILE* f = g_m61_gw.tid ? std::fopen(path, "re") : nullptr) {
        const size_t n = std::fread(g_m61_gw.comm, 1, sizeof(g_m61_gw.comm) - 1, f);
        g_m61_gw.comm[n] = 0;
        for (char& c : g_m61_gw.comm)
          if (c == '\n' || c == ' ') c = 0;
        std::fclose(f);
      }
      M61Log(g_m61_gw.Line(w, frames));
    }
    M61LogAll(v.title.Lines(w));
    std::string sched = "GTA4CPU m61-sched w=" + std::to_string(w);
    for (int r = 0; r < m61::kSchedRoles; ++r) {
      m61::SchedStat now;
      const bool have = v.sched_have[r] && M61ReadSched(g_m61_tids[r].load(std::memory_order_relaxed), &now);
      sched += " | " + m61::SchedPart(r, have, v.sched0[r], now, frames);
    }
    M61Log(sched);
  }
  if (v.bits & m61::kBitFcmd) M61Log(v.fcmd.Line(w));
  m61::SelfInfo si;
  si.bits = v.bits;
  si.wrap = g_m61_wrapped.load(std::memory_order_relaxed) ? 1 : 0;
  si.clk = m61::ClockName(g_m61_clock.load(std::memory_order_relaxed), 1, false);  // (the recorder's scope clock)
  si.jobs0 = v.jobs0;
  si.now_ns = v.now_ns;
  si.cpu_ns = v.cpu_ns;
  for (int i = 0; i < 4; ++i) si.stamps[i] = g_m61_stamps[i].load(std::memory_order_relaxed) - v.stamps0[i];
  si.frames = frames;
  si.fin_us = v.fin_ns / 1e3;
  si.log_us = v.log_us;
  si.fence_outside = g_m61_fence_outside.load(std::memory_order_relaxed);
  si.lost = g_m61_lost.load(std::memory_order_relaxed) - v.lost0;
  si.probe = v.probe_in_window ? 1 : 0;
  M61Log(si.Line(w));
  v.log_us = double(M61Now() - t0) / 1e3;  // (printed with the next window)
}
}  // namespace

// ---- exports (quest_m61.h) ------------------------------------------------------------------------------------------
void M61SetBits(uint32_t bits, uint32_t probe_n, uint32_t clock) noexcept {
  g_m61_clock.store(clock, std::memory_order_relaxed);
  const uint32_t old = g_m61_bits.exchange(bits, std::memory_order_relaxed);
  if (old != bits) {
    g_m61_reset.store(true, std::memory_order_relaxed);
    g_m61_epoch.fetch_add(1, std::memory_order_relaxed);
    rex::thread::SetWaitAccounting((bits & m61::kBitGw) != 0);
    // (round 2: a probe run cut by an arm switch without bit 512 is abandoned, not resumed with its old statistics and
    // a second run queued behind it at the next switch back; M61SetBits runs on the recorder, as M61ProbeTick)
    if (!(bits & m61::kBitProbe)) {
      g_m61_probe.running = false;
      g_m61_probe_req.store(0, std::memory_order_relaxed);
    }
  }
  if ((bits & m61::kBitProbe) && probe_n && probe_n != g_m61_probe_last)
    g_m61_probe_req.store(probe_n, std::memory_order_relaxed);
  g_m61_probe_last = (bits & m61::kBitProbe) ? probe_n : 0;
}
uint32_t M61BitsNow() noexcept { return M61B(); }

void M61GuestPresent(uint32_t frame) noexcept {
  if (!(M61B() & (m61::kBitTl | m61::kBitGw))) [[likely]] return;
  // (round 4, MINOR-1) this Present's camera-hook gate pass, by game frame: EVERY Present drains the ring (also one
  // without a ring slot: the drain order is the pairing's clock); none (pace off / not live / pace_point 1 / no camera)
  // = 0, counted; a result resting on a guessed frame offset (PgPop::unproven) is counted (pg_unpin) and its frame
  // flagged
  t_m61_presenter = true;
  const m61::PgPop pg = g_m61_pair.Present(g_m61_pg, frame);
  if (!pg.have) g_m61_pg_empty.fetch_add(1, std::memory_order_relaxed);
  if (pg.stale) g_m61_pg_stale.fetch_add(pg.stale, std::memory_order_relaxed);
  if (pg.over) g_m61_pg.over.fetch_add(pg.over, std::memory_order_relaxed);
  if (pg.dup) g_m61_pg_dup.fetch_add(pg.dup, std::memory_order_relaxed);
  if (pg.repin) g_m61_pg_repin.fetch_add(1, std::memory_order_relaxed);
  const bool guess = pg.unproven;
  if (guess) g_m61_pg_unpin.fetch_add(1, std::memory_order_relaxed);
  M61Slot* s = M61Claim(frame);
  t_m61_title_frame = frame;
  if (!s) return;
  M61Put(s, m61::kSGuestPresent, M61Now());
  s->g_wait.store(g_m61_pending_gwait.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
  s->pace_gate.store(pg.ns, std::memory_order_relaxed);
  if (guess) s->flags.fetch_or(m61::kFlPgGuess, std::memory_order_relaxed);
  g_m61_stamps[kM61TTitle].fetch_add(1, std::memory_order_relaxed);
  M61NoteTid(m61::kRoleTitle);
}

void M61Stamp(uint32_t stage, uint32_t frame) noexcept {
  if (!(M61B() & m61::kBitTl)) [[likely]] return;
  const int64_t now = M61Now();
  M61Put(M61Find(frame), stage, now);
  if (stage == m61::kSGuestSignal) {
    g_m61_last_signal.store(now, std::memory_order_relaxed);
    g_m61_stamps[kM61TPlay].fetch_add(1, std::memory_order_relaxed);
  } else {
    g_m61_stamps[kM61TWrk].fetch_add(1, std::memory_order_relaxed);
    if (stage == m61::kSWrkPresent && (M61B() & m61::kBitGw)) M61NoteTid(m61::kRoleWrk);
  }
}

void M61RecStart(uint32_t frame) noexcept {
  const uint32_t bits = M61B();
  if (!bits) [[likely]] return;
  t_m61_rec_frame = frame;
  t_m61_in_rec = true;
  if (!g_m61_win) g_m61_win = new M61Win;
  M61Win& v = *g_m61_win;
  M61Slot* s = M61Claim(frame);
  if (!s) {
    v.after_log = false;  // (the job right after the log carries no frame: nothing to mark)
    return;
  }
  if (s->rec_tag != frame) {
    s->rec_tag = frame;
    s->cls = 0;
    s->play_set = false;
    s->play = m61::PlayAcc{};
    s->prev_rec_end.store(v.last_rec_end, std::memory_order_relaxed);
  } else {
    s->flags.fetch_or(m61::kFlParts, std::memory_order_relaxed);
  }
  if (v.after_log) s->flags.fetch_or(m61::kFlAfterLog, std::memory_order_relaxed);  // (MINOR 4)
  v.after_log = false;
  M61Put(s, m61::kSRecStart, M61Now());
  g_m61_stamps[kM61TRec].fetch_add(1, std::memory_order_relaxed);
  if (bits & m61::kBitGw) M61NoteTid(m61::kRoleRec);
}

uint32_t M61RecStamp(uint32_t stage) noexcept {
  // The earlier version is independent of TL/Play. Keep the stock return contract.
  if (stage==quest_m61::kSHandoff && DtOn() && Cm341Mode()==2u) [[unlikely]] Cm349Handoff();
  const uint32_t bits = M61B();
  if (!(bits & (m61::kBitTl | m61::kBitPlay))) [[likely]] return 0;
  const uint32_t frame = t_m61_rec_frame;
  if (bits & m61::kBitTl) {
    M61Put(M61Find(frame), stage, M61Now());
    g_m61_stamps[kM61TRec].fetch_add(1, std::memory_order_relaxed);
  }
  return frame;
}

// PP L0: set by ThreadRole("recorder") on the recorder thread. M61Fence(0) is the recorder's last call before its
// slot fence wait (the place of the PP-1 pass), so the role "recpre" (debug.gta4.spin_recpre_us) ticks here: no edit
// of graphics_system.cpp (a call there changed PGO CFG hashes, c0_pgo_check). Other threads (the worker's
// texture-lock flush present) never spin here.
thread_local bool t_pp_recorder = false;

// PP-1: the renderer's pre-fence pass (quest/pp/pp.inc NdpP1::PpHook), recorder thread only
std::atomic<void (*)(void*, uint32_t, uint32_t) noexcept> g_pp_fn{nullptr};
std::atomic<void*> g_pp_ctx{nullptr};
void M61SetPrePass(void (*fn)(void* ctx, uint32_t phase, uint32_t slot) noexcept, void* ctx) noexcept {
  g_pp_ctx.store(ctx, std::memory_order_relaxed);
  g_pp_fn.store(fn, std::memory_order_release);
}

void M61Fence(uint32_t phase, uint32_t slot) noexcept {
  if (phase == 0 && t_pp_recorder) ThreadRole("recpre");
  // PP-1: the pre-fence pass (phase 0) / its fence_left (phase 1), recorder thread only
  if (t_pp_recorder) {
    if (auto* const fn = g_pp_fn.load(std::memory_order_acquire)) fn(g_pp_ctx.load(std::memory_order_relaxed), phase, slot);
  }
  if (!(M61B() & m61::kBitTl)) [[likely]] return;
  const int64_t now = M61Now();
  // (round 2) a caller outside a recorder job = the render worker's texture-lock flush present (the recorder idle:
  // WaitForFrameRecorderIdle): it owns its slot as a frame-0 job, so the next wait on the slot marks nobody, and it
  // stamps the slot's previous owner, as a recorder job would (before, gpu_done of that frame came one use late)
  const bool in_rec = t_m61_in_rec;
  const uint32_t frame = in_rec ? t_m61_rec_frame : 0u;  // (0: a recorder job without a timeline frame, or outside)
  M61Slot* s = frame ? M61Find(frame) : nullptr;
  if (in_rec) g_m61_stamps[kM61TRec].fetch_add(1, std::memory_order_relaxed);
  if (phase == 0) {
    t_m61_fence_t0 = now;
    M61Put(s, m61::kSFenceBegin, now);
    return;
  }
  const int64_t waited = t_m61_fence_t0 ? now - t_m61_fence_t0 : 0;
  t_m61_fence_t0 = 0;
  if (!in_rec) g_m61_fence_outside.fetch_add(1, std::memory_order_relaxed);
  if (s) {
    s->fence_ns.fetch_add(waited, std::memory_order_relaxed);
    s->flags.fetch_or(m61::kFlFenceSeen, std::memory_order_relaxed);
  }
  M61Put(s, m61::kSFencePass, now);
  // gpu_done of the frame that last used this slot: its submission is what this wait waited for; the slot's owner is
  // now this job (0 for a job without a frame: the next wait on the slot waits for it, MINOR 9)
  if (const uint32_t owner = m61::FenceOwnerPass(g_m61_slot_owner, slot, frame)) {
    M61Slot& p = g_m61_ring[owner & (kM61Ring - 1)];
    if (p.frame.load(std::memory_order_acquire) == owner) {
      int64_t zero = 0;
      if (p.t[m61::kSGpuDone].compare_exchange_strong(zero, now, std::memory_order_relaxed) &&
          waited > m61::kExactWaitNs)
        p.flags.fetch_or(m61::kFlGpuExact, std::memory_order_relaxed);
    }
  }
}

uint32_t M61RecEnd(uint8_t cls) noexcept {
  const uint32_t bits = M61B();
  if (!bits) [[likely]] return 0;
  if (!g_m61_win) g_m61_win = new M61Win;
  M61Win& v = *g_m61_win;
  const int64_t now = M61Now();
  const uint32_t frame = t_m61_rec_frame;
  t_m61_rec_frame = 0;
  t_m61_in_rec = false;
  if (!frame) ++v.jobs0;
  if (g_m61_reset.exchange(false, std::memory_order_relaxed) || v.bits != bits) {
    v.bits = bits;
    v.now_ns = M61ClockNs();
    v.cpu_ns = M61CpuClockNs();
    v.last_final = frame > 4 ? frame - 4 : 0;
    v.first_valid = frame + 1;  // (round 2: frames F-3 .. F ran partly under the old bits: none is finalised)
    {
      std::lock_guard<std::mutex> lock(g_m61_play_m);
      g_m61_play_q.clear();
    }
    M61WindowStart(v);
  }
  if (M61Slot* s = M61Find(frame)) {
    M61Put(s, m61::kSRecEnd, now);
    s->cls = cls;
  }
  v.last_rec_end = now;
  g_m61_stamps[kM61TRec].fetch_add(1, std::memory_order_relaxed);
  // play frames, joined by their frame (a frame of several recorder parts: the accumulators are summed)
  if (bits & m61::kBitPlay) {
    std::lock_guard<std::mutex> lock(g_m61_play_m);
    for (const m61::PlayAcc& a : g_m61_play_q) {
      M61Slot& s = g_m61_ring[a.frame & (kM61Ring - 1)];
      if (!a.frame || s.frame.load(std::memory_order_acquire) != a.frame || s.rec_tag != a.frame) continue;
      if (!s.play_set) {
        s.play = a;
        s.play_set = true;
      } else {
        m61::AddPlay(&s.play, a);
      }
    }
    g_m61_play_q.clear();
  }
  // finalise up to F-4
  if (frame > 4) {
    const uint32_t upto = frame - 4;
    if (upto < v.last_final || upto - v.last_final > kM61Ring) v.last_final = upto - 1;  // (resync)
    for (uint32_t f = v.last_final + 1; f <= upto; ++f)
      if (f >= v.first_valid) M61Finalise(v, f);
    v.last_final = upto;
  }
  v.fin_ns += double(M61Now() - now);
  if (++v.frames < kM61Window) return 0;
  M61WindowLog(v);
  const uint32_t w = v.w;
  M61WindowStart(v);
  // the log above and the renderer's m61-cls / m61-walk lines after this return delay the next job: it is left out of
  // m61-tl (kFlAfterLog, counted as logskip)
  v.after_log = true;
  return w;
}

void M61GuestFramePoll(uint32_t pending) noexcept {
  if (!(M61B() & m61::kBitGw)) [[likely]] return;
  thread_local m61::PollEp ep;
  const int64_t now = M61Now();
  M61NoteTid(m61::kRoleGpoll);
  const uint64_t polls0 = ep.polls, cut0 = ep.cut;
  // (round 2) the thread CPU and the rex wait-accounting sum at every poll: a closed episode's off-CPU time outside
  // rex waits (the hook's raw nanosleep) is ep.last_off (one CLOCK_THREAD_CPUTIME_ID read per poll, bit 4 only)
  int64_t blk = 0;
  {
    const rex::thread::WaitAccounting& wa = rex::thread::ThisThreadWaitAccounting();
    for (int k = 0; k < m61::kWaitKinds; ++k) blk += int64_t(wa.ns[k]);
  }
  const int64_t d = ep.Poll(now, pending, M61ThreadCpu(), blk);
  std::lock_guard<std::mutex> lock(g_m61_gw_m);
  g_m61_gw.polls += ep.polls - polls0;
  g_m61_gw.cut += ep.cut - cut0;
  if (d <= 0) return;
  ++g_m61_gw.episodes;
  g_m61_gw.wait_ns += d;
  g_m61_gw.ep.Add(m61::ToTicks(d));
  const int64_t sig = g_m61_last_signal.load(std::memory_order_relaxed);
  if (sig && now >= sig && !ep.last_cut) g_m61_gw.sig_to_seen.Add(m61::ToTicks(now - sig));
  g_m61_pending_gwait.fetch_add(d, std::memory_order_relaxed);
  t_m61_fwait_ns += d;
  t_m61_fwait_off_ns += ep.last_off;
}

void M61PaceWait(int64_t ns, const void* game_frame_be) noexcept {
  if (!(M61B() & (m61::kBitTl | m61::kBitGw))) [[likely]] return;
  // (round 3, N1) every pass, a no-wait pass too (0): one ring entry per pass; never blocks (full: dropped, counted in
  // pg_over). The caller holds the pace mutex: one producer at a time. (round 4) tagged with the pass's game frame
  // (the guest's big-endian GET_FRAME_COUNT word; none: not paired) and whether this thread presents.
  if (ns < 0) ns = 0;
  t_m61_pgate_ns += ns;
  if (!game_frame_be) return;
  uint32_t u;
  std::memcpy(&u, game_frame_be, sizeof(u));
  g_m61_pg.Push(ns, __builtin_bswap32(u), t_m61_presenter);
}

void M61PlayFrame(const m61::PlayAcc& acc) noexcept {
  if (!(M61B() & m61::kBitPlay) || acc.partial) return;  // (round 2: the first frame after bit 8 came on is partial)
  g_m61_stamps[kM61TPlay].fetch_add(1, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_m61_play_m);
  g_m61_play_q.push_back(acc);
  while (g_m61_play_q.size() > 64) g_m61_play_q.pop_front();  // (the recorder joins them every frame)
}

void M61FcmdFrame(uint64_t fcmd, uint64_t blob, uint64_t calls, uint64_t tape, uint64_t tape_bytes) noexcept {
  if (!(M61B() & m61::kBitFcmd) || !g_m61_win) return;
  m61::FcmdWindow& w = g_m61_win->fcmd;
  ++w.frames;
  w.fcmd += fcmd;
  w.blob += blob;
  w.calls += calls;
  w.tape += tape;
  w.tape_bytes += tape_bytes;
}
