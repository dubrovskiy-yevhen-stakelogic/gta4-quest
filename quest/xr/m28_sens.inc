// The CPU arms of the sensitivity experiment. MEASUREMENT ONLY, every arm off by default (empty props). Included by
// quest_xr.cpp inside namespace quest_xr (Android only), right before ThreadRole, which drives everything here:
//   * debug.gta4.spin_<role>_us N  (role = title / worker / recorder / recpre / vkplay / retirer / render): once per title
//     frame the thread of that role spins N us of its OWN CPU time (CLOCK_THREAD_CPUTIME_ID; wall cap 2 N + 2 ms,
//     N <= 8000) at its next ThreadRole call: the title at its captured Present (TitleAfterPresent, after
//     command_capture_mutex_ is released), the worker at its next command, the recorder at RecordNativeFrame, recpre
//     (PP L0) on the recorder at M61Fence(0), right before its slot fence wait, vkplay at its next chunk, the retirer
//     at its next entry (after its queue lock is released), render at the guest Present hook. NOTE: "render" and
//     "title" are the SAME thread (the guest render thread submits its
//     Present synchronously): spin_render and spin_title both lengthen that thread (render before the capture,
//     title after it); ThreadRole keeps one state per (thread, role);
//   * debug.gta4.spin_burner_us N + debug.gta4.spin_burner_cpu C: a "burner" thread (started at the first non-zero
//     N, never stopped; idle at N = 0) pinned to core C (empty / -1: no pin) spins N us once per title frame (it
//     polls the title's frame counter every 0.25 ms while N != 0) -- the shared-CPU probe;
//   * debug.gta4.fps_cap F (10..120; empty / 0 off): the title thread waits after its Present (TitleAfterPresent,
//     outside command_capture_mutex_) so that frames start no
//     closer than 1/F s (deadline pacing; a frame late by more than one period re-anchors). Exp. 1b: CPU of the
//     game's PPC threads per second vs per frame at 24 / 30 fps.
// All props are read at the existing 1 s cadence of ThreadRole (a change takes effect within ~1 s). Off, ThreadRole
// costs the role-slot pick (one pointer compare for a one-role thread) and one thread-local test (spin); on the
// title's Present one relaxed increment, and in TitleAfterPresent one thread-local and two static tests.
// Logs (logcat GTA4XR, every ~5 s while an arm is on; once when a value changes):
//   m28 role <role> tid=..   (every 30 s per thread, arms on or off: the tids for sched_snapshot.py --labels)
//   m28 spin <role> tid=.. us=.. frames=.. cpu_ms/f=.. capped=.. s=..
//   m28 burner cpu=.. us=.. frames=.. cpu_ms/f=.. capped=.. s=..
//   m28 cap fps=.. frames=.. waits=.. wait_ms/f=.. s=..
// Note: the spin is real CPU work on that thread at that point of its loop: it lengthens that stage's critical path
// exactly like N us of extra work (the experiment's premise).
namespace {

std::atomic<uint64_t> g_m28_frame{0};  // title Presents (ThreadRole("title"))

int64_t M28MonoNs() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}
int64_t M28ThreadCpuNs() {
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}
long M28PropLong(const char* name, long fallback) {
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get(name, text) <= 0) return fallback;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  return end == text ? fallback : v;
}

// N us of this thread's CPU, or the wall cap. Returns the CPU ns spent.
int64_t M28Spin(int64_t us, bool* capped) {
  const int64_t want = us * 1000;
  const int64_t cpu0 = M28ThreadCpuNs(), wall0 = M28MonoNs(), cap = quest_m28::SpinWallCapNs(us);
  volatile uint64_t sink = 1;
  int64_t cpu = 0;
  for (;;) {
    uint64_t x = sink;
    for (int i = 0; i < 512; ++i) x = x * 6364136223846793005ull + 1442695040888963407ull;
    sink = x;
    cpu = M28ThreadCpuNs() - cpu0;
    if (cpu >= want) break;
    if (M28MonoNs() - wall0 >= cap) {
      *capped = true;
      break;
    }
  }
  return cpu;
}

struct M28SpinStats {
  uint64_t frames = 0, cpu_ns = 0, capped = 0;
  int64_t window_ns = 0;
  void Reset(int64_t now) { *this = {}; window_ns = now; }
};

// Per thread (ThreadRole's thread_local Applied).
struct M28RoleSpin {
  int64_t us = 0;            // latched at the 1 s read
  uint64_t seen_frame = 0;   // the title frame of the last spin
  int64_t announced_ns = 0;  // "m28 role <role> tid=" logged (every 30 s per thread: sched_snapshot.py --labels)
  M28SpinStats st;
};
void M28RoleRead(M28RoleSpin& r, const char* role) {
  const int64_t now = M28MonoNs();
  if (r.announced_ns == 0 || now - r.announced_ns >= 30000000000ll) {
    r.announced_ns = now;
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "m28 role %s tid=%d", role, int(gettid()));
  }
  char name[PROP_NAME_MAX] = {};
  std::snprintf(name, sizeof(name), "debug.gta4.spin_%s_us", role);
  const int64_t us = quest_m28::SpinClampUs(M28PropLong(name, 0));
  if (us != r.us) {
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "m28 spin %s tid=%d us=%lld (was %lld)", role, int(gettid()),
                        (long long)us, (long long)r.us);
    r.us = us;
    r.seen_frame = g_m28_frame.load(std::memory_order_relaxed);  // the next title frame spins first
    r.st.Reset(now);
    return;
  }
  if (r.us && now - r.st.window_ns >= 5000000000ll) {
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "m28 spin %s tid=%d us=%lld frames=%llu cpu_ms/f=%.3f capped=%llu s=%.1f",
                        role, int(gettid()), (long long)r.us, (unsigned long long)r.st.frames,
                        r.st.frames ? double(r.st.cpu_ns) / double(r.st.frames) * 1e-6 : 0.0,
                        (unsigned long long)r.st.capped, double(now - r.st.window_ns) * 1e-9);
    r.st.Reset(now);
  }
}
// The title role's spin state on this thread (ThreadRole sets it at the thread's first "title" call; the title spins
// in TitleAfterPresent, outside command_capture_mutex_).
thread_local M28RoleSpin* t_m28_title_spin = nullptr;
// Every ThreadRole call while r.us != 0: one spin per title frame.
void M28RoleTick(M28RoleSpin& r) {
  const uint64_t f = g_m28_frame.load(std::memory_order_relaxed);
  if (f == r.seen_frame) return;
  r.seen_frame = f;
  bool capped = false;
  r.st.cpu_ns += uint64_t(M28Spin(r.us, &capped));
  ++r.st.frames;
  r.st.capped += capped ? 1 : 0;
}

// ---- burner thread ----
std::atomic<int64_t> g_m28_burner_us{0};
std::atomic<int> g_m28_burner_cpu{-1};
std::atomic<bool> g_m28_burner_started{false};
void M28BurnerMain() {
  pthread_setname_np(pthread_self(), "GtaM28Burner");
  int applied_cpu = -2;
  uint64_t seen = g_m28_frame.load(std::memory_order_relaxed);
  M28SpinStats st;
  st.Reset(M28MonoNs());
  int64_t last_us = -1;
  for (;;) {
    const int64_t us = g_m28_burner_us.load(std::memory_order_relaxed);
    const int cpu = g_m28_burner_cpu.load(std::memory_order_relaxed);
    if (cpu != applied_cpu) {
      cpu_set_t set;
      CPU_ZERO(&set);
      for (int c = 0; c < 32; ++c)
        if (cpu < 0 || c == cpu) CPU_SET(c, &set);
      const int result = sched_setaffinity(0, sizeof(set), &set);
      __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "m28 burner tid=%d cpu=%d%s", int(gettid()), cpu,
                          result == 0 ? "" : " FAILED");
      applied_cpu = cpu;
    }
    if (us != last_us) {
      st.Reset(M28MonoNs());
      last_us = us;
      seen = g_m28_frame.load(std::memory_order_relaxed);
    }
    if (!us) {
      usleep(200000);
      continue;
    }
    const uint64_t f = g_m28_frame.load(std::memory_order_relaxed);
    if (f == seen) {
      usleep(250);
      continue;
    }
    seen = f;
    bool capped = false;
    st.cpu_ns += uint64_t(M28Spin(us, &capped));
    ++st.frames;
    st.capped += capped ? 1 : 0;
    const int64_t now = M28MonoNs();
    if (now - st.window_ns >= 5000000000ll) {
      __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "m28 burner cpu=%d us=%lld frames=%llu cpu_ms/f=%.3f capped=%llu s=%.1f",
                          applied_cpu, (long long)us, (unsigned long long)st.frames,
                          st.frames ? double(st.cpu_ns) / double(st.frames) * 1e-6 : 0.0,
                          (unsigned long long)st.capped, double(now - st.window_ns) * 1e-9);
      st.Reset(now);
    }
  }
}

// ---- title: frame counter, cap, burner props ----
quest_m28::CapState g_m28_cap;   // title thread only
uint32_t g_m28_cap_fps = 0;      // latched at the title's 1 s read
struct M28CapStats {
  uint64_t frames = 0, waits = 0, wait_ns = 0;
  int64_t window_ns = 0;
} g_m28_cap_st;

void M28TitleRead() {
  const long fps_raw = M28PropLong("debug.gta4.fps_cap", 0);
  const uint32_t fps = fps_raw > 0 && quest_m28::CapValid(uint32_t(fps_raw)) ? uint32_t(fps_raw) : 0;
  const int64_t now = M28MonoNs();
  if (fps != g_m28_cap_fps) {
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "m28 cap fps=%u (was %u; prop %ld)", fps, g_m28_cap_fps, fps_raw);
    g_m28_cap_fps = fps;
    g_m28_cap_st = {};
    g_m28_cap_st.window_ns = now;
  } else if (fps && now - g_m28_cap_st.window_ns >= 5000000000ll) {
    const M28CapStats& c = g_m28_cap_st;
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "m28 cap fps=%u frames=%llu waits=%llu wait_ms/f=%.2f s=%.1f", fps,
                        (unsigned long long)c.frames, (unsigned long long)c.waits,
                        c.frames ? double(c.wait_ns) / double(c.frames) * 1e-6 : 0.0, double(now - c.window_ns) * 1e-9);
    g_m28_cap_st = {};
    g_m28_cap_st.window_ns = now;
  }
  const int64_t burner_us = quest_m28::SpinClampUs(M28PropLong("debug.gta4.spin_burner_us", 0));
  const long burner_cpu = M28PropLong("debug.gta4.spin_burner_cpu", -1);
  g_m28_burner_cpu.store(burner_cpu >= 0 && burner_cpu < 32 ? int(burner_cpu) : -1, std::memory_order_relaxed);
  if (burner_us != g_m28_burner_us.load(std::memory_order_relaxed)) {
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "m28 burner us=%lld cpu=%ld", (long long)burner_us, burner_cpu);
    g_m28_burner_us.store(burner_us, std::memory_order_relaxed);
  }
  if (burner_us && !g_m28_burner_started.exchange(true)) std::thread(M28BurnerMain).detach();
}
// Title Present: the frame counter (every spin keys on it).
inline void M28TitleFrame() { g_m28_frame.fetch_add(1, std::memory_order_relaxed); }
// After the title Present (TitleAfterPresent, capture lock released), after its own spin: the cap's wait.
inline void M28TitleCap() {
  if (!g_m28_cap_fps) [[likely]] {
    if (g_m28_cap.fps) g_m28_cap = {};
    return;
  }
  const int64_t now = M28MonoNs();
  const int64_t until = quest_m28::CapPlan(g_m28_cap, g_m28_cap_fps, now);
  ++g_m28_cap_st.frames;
  if (until > now) {
    timespec ts{};
    ts.tv_sec = time_t(until / 1000000000);
    ts.tv_nsec = long(until % 1000000000);
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR) {
    }
    ++g_m28_cap_st.waits;
    g_m28_cap_st.wait_ns += uint64_t(M28MonoNs() - now);
  }
}

}  // namespace
