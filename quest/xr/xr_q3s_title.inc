// Q3S TITLE (q3s_title_logic.h has the contract and the log format): the device side of debug.gta4.q3s_sched_update
// (nice / affinity of the title's main thread) and debug.gta4.q3s_corelog (which cores the two game threads run on,
// the main thread's CPU between the camera and the G-buffer phase). Included by quest_xr.cpp before CommitCamera. Both
// props unset: Q3sTitleCommit costs a thread-local counter and, every 64th camera commit, two property reads;
// FrameCamera / FramePresented one relaxed load each. No lock anywhere: every state below is thread-local, the two
// globals are atomics.
namespace {
namespace q3t = quest_q3s_title;

std::atomic<bool> g_q3s_corelog{false};
std::atomic<int> g_q3s_cam_tid{0};            // the thread of the last camera mark
std::atomic<uint32_t> g_q3s_title_other{0};   // title marks made on another thread than the camera's (expected 0)
std::atomic<int> g_q3s_rnd_tid{0};            // the thread of the last Present mark

struct Q3sCsw {
  long vol = 0, invol = 0;
};
Q3sCsw Q3sThreadCsw() {
  rusage ru{};
  Q3sCsw out;
  if (getrusage(RUSAGE_THREAD, &ru) == 0) out.vol = ru.ru_nvcsw, out.invol = ru.ru_nivcsw;
  return out;
}

struct Q3sUpd {
  uint32_t calls = 0;
  q3t::Applied applied;
  // corelog
  int last_cpu = -1;
  q3t::MarkTrack cam, title;
  q3t::Quant ct_wall, ct_cpu, tc_wall, tc_cpu;
  int64_t cam_wall = 0, cam_cpu = 0, title_wall = 0, title_cpu = 0;
  bool cam_open = false;  // a camera mark waits for its title mark
  int64_t report_at = 0;
  uint32_t frames = 0;
  Q3sCsw csw0;
  void ResetWindow(int64_t now) {
    cam = q3t::MarkTrack{};
    title = q3t::MarkTrack{};
    ct_wall.Reset(), ct_cpu.Reset(), tc_wall.Reset(), tc_cpu.Reset();
    frames = 0;
    csw0 = Q3sThreadCsw();
    report_at = now + q3t::kReportNs;
  }
};
thread_local Q3sUpd t_q3s_upd;

// The hot threads' census (q3s_title_logic.h "q3s-core thr"): only the update thread's 5 s report touches it.
struct Q3sCensus {
  struct Entry {
    int tid = 0;
    char comm[20] = {};
    q3t::ThreadStat last;
    bool have = false;
  };
  Entry e[q3t::kCensusMax];
  int count = 0;
  uint32_t reports = 0;
};
bool Q3sReadFile(const char* path, char* out, size_t size) {
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  const ssize_t n = read(fd, out, size - 1);
  close(fd);
  if (n <= 0) return false;
  out[n] = 0;
  return true;
}
void Q3sCensusAdd(Q3sCensus& next, const Q3sCensus& old, int tid, const char* comm) {
  if (tid <= 0 || next.count >= q3t::kCensusMax) return;
  for (int i = 0; i < next.count; ++i)
    if (next.e[i].tid == tid) return;
  Q3sCensus::Entry& e = next.e[next.count++];
  e = Q3sCensus::Entry{};
  e.tid = tid;
  std::snprintf(e.comm, sizeof(e.comm), "%s", comm);
  for (int i = 0; i < old.count; ++i)
    if (old.e[i].tid == tid) e.last = old.e[i].last, e.have = old.e[i].have;
}
void Q3sCensusScan(Q3sCensus& c) {
  Q3sCensus next;
  next.reports = c.reports;
  Q3sCensusAdd(next, c, int(gettid()), "update");
  Q3sCensusAdd(next, c, g_q3s_rnd_tid.load(std::memory_order_relaxed), "render");
  if (DIR* dir = opendir("/proc/self/task")) {
    while (dirent* entry = readdir(dir)) {
      const int tid = std::atoi(entry->d_name);
      if (tid <= 0) continue;
      char path[64], comm[32];
      std::snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
      if (!Q3sReadFile(path, comm, sizeof(comm))) continue;
      comm[std::strcspn(comm, "\n")] = 0;
      if (q3t::CensusName(comm)) Q3sCensusAdd(next, c, tid, comm);
    }
    closedir(dir);
  }
  c = next;
}
void Q3sCensusReport(Q3sCensus& c, double frames) {
  if (c.reports++ % q3t::kCensusRescan == 0) Q3sCensusScan(c);
  for (int i = 0; i < c.count; ++i) {
    Q3sCensus::Entry& e = c.e[i];
    char path[64], text[1024];
    q3t::ThreadStat now;
    std::snprintf(path, sizeof(path), "/proc/self/task/%d/schedstat", e.tid);
    if (Q3sReadFile(path, text, sizeof(text))) q3t::ParseSchedstat(text, &now);
    std::snprintf(path, sizeof(path), "/proc/self/task/%d/status", e.tid);
    if (Q3sReadFile(path, text, sizeof(text))) q3t::ParseStatusCsw(text, &now);
    std::snprintf(path, sizeof(path), "/proc/self/task/%d/stat", e.tid);
    if (Q3sReadFile(path, text, sizeof(text))) now.cpu = q3t::ParseStatCpu(text);
    if (e.have && now.ok_sched && now.ok_csw && e.last.ok_sched && e.last.ok_csw)
      __android_log_print(ANDROID_LOG_WARN, "GTA4XR",
                          "q3s-core thr %s tid %d run %.2f delay %.2f slices %.1f vol %.1f invol %.1f cpu %d", e.comm, e.tid,
                          double(now.run_ns - e.last.run_ns) * 1e-6 / frames,
                          double(now.delay_ns - e.last.delay_ns) * 1e-6 / frames,
                          double(now.slices - e.last.slices) / frames, double(now.vol - e.last.vol) / frames,
                          double(now.invol - e.last.invol) / frames, now.cpu);
    e.last = now;
    e.have = now.ok_sched && now.ok_csw;
  }
}
thread_local Q3sCensus t_q3s_census;

void Q3sSetMask(pid_t tid, uint32_t mask, const char* what) {
  cpu_set_t set;
  CPU_ZERO(&set);
  for (int cpu = 0; cpu < q3t::kCpus; ++cpu)
    if ((mask >> cpu) & 1u) CPU_SET(cpu, &set);
  const int result = sched_setaffinity(tid, sizeof(set), &set);
  __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "q3s-sched update tid %d cpus %x%s%s", int(tid), mask, what,
                      result == 0 ? "" : " FAILED");
}

// q3s_prop_get combines the menu profile and real adb settings.
// A real override takes precedence even if identical to the preset.
bool Q3sRealSchedOverride(const char* name) {
  bool pinned = false;
  if (const prop_info* info = __system_property_find(name)) {
    __system_property_read_callback(info,
        [](void* out, const char*, const char* value, uint32_t) {
          *static_cast<bool*>(out) = value && *value;
        }, &pinned);
  }
  return pinned;
}

// Every kPollEvery-th camera commit of this thread (the first one included).
void Q3sTitlePoll(Q3sUpd& u) {
  g_q3s_thr_tid[quest_q3s_thr::kUpdate].store(int(gettid()), std::memory_order_relaxed);  // Q3S THR
  char text[PROP_VALUE_MAX] = {};
  const int len = __system_property_get(q3t::kPropSched, text);
  const bool auto_sw = quest_sw_distance::percent.load(std::memory_order_relaxed) != 0;
  const bool pinned = auto_sw && len > 0 && Q3sRealSchedOverride(q3t::kPropSched);
  const q3t::Sched want = q3t::UpdatePriority(q3t::ParseSched(text, len), auto_sw, pinned);
  const q3t::Plan plan = q3t::Decide(u.applied, want);
  if (plan.set_nice || plan.set_mask) [[unlikely]] {
    const pid_t tid = gettid();
    if (plan.need_orig) {
      errno = 0;
      const int nice = getpriority(PRIO_PROCESS, id_t(tid));
      u.applied.orig_nice = (nice == -1 && errno != 0) ? 0 : nice;
      cpu_set_t set;
      CPU_ZERO(&set);
      uint32_t mask = 0;
      if (sched_getaffinity(tid, sizeof(set), &set) == 0)
        for (int cpu = 0; cpu < q3t::kCpus; ++cpu)
          if (CPU_ISSET(cpu, &set)) mask |= 1u << cpu;
      u.applied.orig_mask = mask ? mask : q3t::kCpuMaskAll;
      u.applied.have_orig = true;
      __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "q3s-sched update tid %d had nice %d cpus %x", int(tid),
                          u.applied.orig_nice, u.applied.orig_mask);
    }
    const char* what = plan.restored ? " restored" : "";
    if (plan.set_nice) {
      const int result = setpriority(PRIO_PROCESS, id_t(tid), plan.nice);
      __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "q3s-sched update tid %d nice %d%s%s", int(tid), plan.nice, what,
                          result == 0 ? "" : " FAILED");
    }
    if (plan.set_mask) Q3sSetMask(tid, plan.mask, (plan.restored || !want.has_mask) ? " restored" : "");
    q3t::Commit(&u.applied, want, plan);
  }
  char on_text[PROP_VALUE_MAX] = {};
  const int on_len = __system_property_get(q3t::kPropCore, on_text);
  const bool on = q3t::ParseOn(on_text, on_len);
  if (on != g_q3s_corelog.load(std::memory_order_relaxed)) [[unlikely]] {
    g_q3s_corelog.store(on, std::memory_order_relaxed);
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "q3s-core %s", on ? "on" : "off");
  }
}

// The camera mark (update thread). The hook may run more than once per game frame: the first commit after the last
// title mark is the frame's camera (the D0 cam stamp is first-sight too).
void Q3sCoreCam(Q3sUpd& u) {
  if (u.cam_open) return;
  const int cpu = sched_getcpu();
  const int64_t wall = M29MonoNs(), cpu_ns = M29ThreadCpuNs();
  g_q3s_cam_tid.store(int(gettid()), std::memory_order_relaxed);
  if (u.report_at == 0 || wall > u.report_at + q3t::kReportNs) u.ResetWindow(wall);  // first frame / after a pause
  q3t::NoteCore(&u.cam, cpu, &u.last_cpu);
  if (q3t::SegOk(u.title_wall, wall, u.title_cpu, cpu_ns)) {
    u.tc_wall.Add(double(wall - u.title_wall) * 1e-6);
    u.tc_cpu.Add(double(cpu_ns - u.title_cpu) * 1e-6);
  }
  u.cam_wall = wall, u.cam_cpu = cpu_ns, u.cam_open = true;
  ++u.frames;
  if (wall < u.report_at) return;
  const Q3sCsw csw = Q3sThreadCsw();
  const double frames = double(std::max<uint32_t>(u.frames, 1));
  char cam_text[96], title_text[96];
  u.cam.hist.Format(cam_text, int(sizeof(cam_text)), q3t::kCpus);
  u.title.hist.Format(title_text, int(sizeof(title_text)), q3t::kCpus);
  __android_log_print(ANDROID_LOG_WARN, "GTA4XR",
                      "q3s-core upd tid %d n %u cam cpu %s little %.1f | title cpu %s little %.1f mig %u other %u | "
                      "cam_title wall %.2f/%.2f cpu %.2f/%.2f | title_cam wall %.2f/%.2f cpu %.2f/%.2f | "
                      "csw vol %.2f invol %.2f",
                      int(gettid()), u.frames, cam_text, u.cam.hist.LittlePct(), title_text, u.title.hist.LittlePct(),
                      u.cam.migrations + u.title.migrations,
                      g_q3s_title_other.exchange(0, std::memory_order_relaxed), u.ct_wall.At(0.5), u.ct_wall.At(0.9),
                      u.ct_cpu.At(0.5), u.ct_cpu.At(0.9), u.tc_wall.At(0.5), u.tc_wall.At(0.9), u.tc_cpu.At(0.5),
                      u.tc_cpu.At(0.9), double(csw.vol - u.csw0.vol) / frames, double(csw.invol - u.csw0.invol) / frames);
  Q3sCensusReport(t_q3s_census, frames);
  u.ResetWindow(wall);
}

// CommitCamera's entry: the 64-commit poll of both props, then the camera mark when the core log is on.
void Q3sTitleCommit() {
  Q3sUpd& u = t_q3s_upd;
  if ((u.calls++ % q3t::kPollEvery) == 0) [[unlikely]] Q3sTitlePoll(u);
  if (g_q3s_corelog.load(std::memory_order_relaxed)) [[unlikely]] Q3sCoreCam(u);
}

// FrameCamera (the title mark; the caller tested g_q3s_corelog). A call on another thread than the camera's is only
// counted: the line's "other" then says the title mark is not the update thread's.
void Q3sCoreTitle() {
  if (int(gettid()) != g_q3s_cam_tid.load(std::memory_order_relaxed)) [[unlikely]] {
    g_q3s_title_other.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Q3sUpd& u = t_q3s_upd;
  if (!u.cam_open) return;  // a second G-buffer phase of the same camera
  const int cpu = sched_getcpu();
  const int64_t wall = M29MonoNs(), cpu_ns = M29ThreadCpuNs();
  q3t::NoteCore(&u.title, cpu, &u.last_cpu);
  if (q3t::SegOk(u.cam_wall, wall, u.cam_cpu, cpu_ns)) {
    u.ct_wall.Add(double(wall - u.cam_wall) * 1e-6);
    u.ct_cpu.Add(double(cpu_ns - u.cam_cpu) * 1e-6);
  }
  u.title_wall = wall, u.title_cpu = cpu_ns, u.cam_open = false;
}

// FramePresented (guest render thread; the caller tested g_q3s_corelog).
void Q3sCorePresent() {
  struct Rnd {
    int last_cpu = -1;
    q3t::MarkTrack pres;
    q3t::Quant wall, cpu;
    int64_t last_wall = 0, last_cpu_ns = 0, report_at = 0;
    uint32_t frames = 0;
    Q3sCsw csw0;
  };
  thread_local Rnd r;
  const int cpu = sched_getcpu();
  const int64_t wall = M29MonoNs(), cpu_ns = M29ThreadCpuNs();
  g_q3s_rnd_tid.store(int(gettid()), std::memory_order_relaxed);
  const auto reset = [&] {
    r.pres = q3t::MarkTrack{};
    r.wall.Reset(), r.cpu.Reset();
    r.frames = 0;
    r.csw0 = Q3sThreadCsw();
    r.report_at = wall + q3t::kReportNs;
  };
  if (r.report_at == 0 || wall > r.report_at + q3t::kReportNs) reset();
  q3t::NoteCore(&r.pres, cpu, &r.last_cpu);
  if (q3t::SegOk(r.last_wall, wall, r.last_cpu_ns, cpu_ns)) {
    r.wall.Add(double(wall - r.last_wall) * 1e-6);
    r.cpu.Add(double(cpu_ns - r.last_cpu_ns) * 1e-6);
  }
  r.last_wall = wall, r.last_cpu_ns = cpu_ns;
  ++r.frames;
  if (wall < r.report_at) return;
  const Q3sCsw csw = Q3sThreadCsw();
  const double frames = double(std::max<uint32_t>(r.frames, 1));
  char text[96];
  r.pres.hist.Format(text, int(sizeof(text)), q3t::kCpus);
  __android_log_print(ANDROID_LOG_WARN, "GTA4XR",
                      "q3s-core rnd tid %d n %u pres cpu %s little %.1f mig %u | frame wall %.2f/%.2f cpu %.2f/%.2f | "
                      "csw vol %.2f invol %.2f",
                      int(gettid()), r.frames, text, r.pres.hist.LittlePct(), r.pres.migrations, r.wall.At(0.5),
                      r.wall.At(0.9), r.cpu.At(0.5), r.cpu.At(0.9), double(csw.vol - r.csw0.vol) / frames,
                      double(csw.invol - r.csw0.invol) / frames);
  reset();
}
}  // namespace
