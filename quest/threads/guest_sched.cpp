// Nice / CPU mask of the title's helper threads (guest_sched_logic.h says why). Each entry function is the start of its
// thread; it notes the thread once, and a small thread reads the properties once a second and applies a change.
// Scheduling only: no guest state is touched.
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <sched.h>
#include <sys/resource.h>
#include <sys/system_properties.h>
#include <thread>
#include <unistd.h>
#include <android/log.h>
#include "gta4_init.h"
#include "guest_sched_logic.h"

namespace {
namespace gs = quest_guest_sched;

struct Entry {
  std::atomic<int> tid{0};  // published last
  int role = 0;
  int had_nice = 0, nice = 0;
  uint32_t had_mask = 0, mask = 0;
  bool failed = false;
};
constexpr int kMax = 32;
Entry g_entries[kMax];
std::atomic<int> g_count{0};

void SetMask(cpu_set_t& set, uint32_t mask) {
  CPU_ZERO(&set);
  for (int c = 0; c < 32; ++c)
    if ((mask >> c) & 1) CPU_SET(c, &set);
}

void Loop() {
  for (;;) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    char text[gs::kRoles][PROP_VALUE_MAX] = {};
    int len[gs::kRoles] = {};
    for (int r = 0; r < gs::kRoles; ++r) len[r] = __system_property_get(gs::kInfo[r].prop, text[r]);
    const int count = std::min(g_count.load(std::memory_order_acquire), kMax);
    for (int i = 0; i < count; ++i) {
      Entry& e = g_entries[i];
      const int tid = e.tid.load(std::memory_order_acquire);
      if (tid <= 0 || e.failed) continue;
      const gs::Plan p = gs::Decide(e.role, text[e.role], len[e.role], e.had_nice, e.had_mask);
      if (!p.act || (p.nice == e.nice && p.mask == e.mask)) continue;
      cpu_set_t set;
      SetMask(set, p.mask);
      const int rn = p.nice == e.nice ? 0 : setpriority(PRIO_PROCESS, id_t(tid), p.nice);
      const int rm = p.mask == e.mask ? 0 : sched_setaffinity(tid, sizeof(set), &set);
      __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "guest-sched %s tid %d nice %d -> %d cpus %x -> %x%s",
                          gs::kInfo[e.role].prop + 11, tid, e.nice, p.nice, e.mask, p.mask, rn || rm ? " FAILED" : "");
      e.failed = rn || rm;  // (a finished thread: its tid must not be tried again)
      e.nice = p.nice;
      e.mask = p.mask;
    }
  }
}

void Note(int role) {
  thread_local bool noted = false;
  if (noted) return;
  noted = true;
  const int i = g_count.fetch_add(1, std::memory_order_relaxed);
  if (i >= kMax) return;
  Entry& e = g_entries[i];
  e.role = role;
  errno = 0;
  e.had_nice = e.nice = getpriority(PRIO_PROCESS, 0);
  cpu_set_t set;
  CPU_ZERO(&set);
  if (sched_getaffinity(0, sizeof(set), &set) != 0) return;
  for (int c = 0; c < 32; ++c)
    if (CPU_ISSET(c, &set)) e.had_mask |= 1u << c;
  e.mask = e.had_mask;
  e.tid.store(int(gettid()), std::memory_order_release);
  static std::atomic<bool> started{false};
  if (!started.exchange(true)) std::thread(Loop).detach();
}
}  // namespace

#define QUEST_GUEST_THREAD(address, role)                  \
  extern "C" void sub_##address(PPCContext& ctx, uint8_t* base) { \
    Note(role);                                            \
    __imp__sub_##address(ctx, base);                       \
  }
QUEST_GUEST_THREAD(8285D368, gs::kJob)
QUEST_GUEST_THREAD(821909D0, gs::kMix)
QUEST_GUEST_THREAD(82902728, gs::kSynth)
QUEST_GUEST_THREAD(82555FF8, gs::kPath)
QUEST_GUEST_THREAD(8284C5E8, gs::kStream)
