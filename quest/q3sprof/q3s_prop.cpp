// Q3S PROFILE: the device part of the property shim (q3s_prop.h) and of the profile state (q3s_profile.h). Target
// rexui -> librexruntime.so, which librexgpu-gta4-native.so and libmain.so both link, so the three libraries share
// ONE state.
//
// No dynamic initialization and no dependency on another object's: the state is constant-initialized (constinit), the
// decision is taken once (pthread_once) at the first property read of the process - a static initializer of any
// library may be that first read ("static const bool arm = []{ ... }()" latches). HOME is the app's files directory
// (QuestActivity.prepareEnvironment sets it before the libraries load), so the menu row is read from
// $HOME/vr_settings.txt directly, as quest_menu.cpp SavedAtLaunch does.
#include "q3s_prop.h"

#if defined(__ANDROID__) || defined(Q3S_PROP_HOST_TEST)

#undef __system_property_get  // this unit calls the real function

#if defined(__ANDROID__)
#include <android/log.h>
#include <sys/system_properties.h>
#else
// The host test (quest/q3sprof/tests/q3s_prop_host_tests.cpp) compiles THIS file against a fake property store and a
// log capture: PROP_VALUE_MAX, __system_property_get, __android_log_print, ANDROID_LOG_WARN.
#include "tests/q3s_prop_host_stubs.h"
#endif
#include <pthread.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "q3s_profile.h"

namespace {

using namespace q3s_profile;

#define Q3SLOG(...) __android_log_print(ANDROID_LOG_WARN, "GTA4XR", __VA_ARGS__)

struct Shared {
  std::atomic<int> ready{0};  // 1 = decided (everything below up to `flag` is then read-only)
  bool on = false;
  bool full = false;   // (q3prof-def-1220) on and whole (kCvars / kRows too); on && !full = a Quest 3's property part
  bool is_3s = false;
  bool is_q3 = false;  // (q3prof-def-1220) ro.product.device "eureka"
  bool dump = false;  // debug.gta4.q3s_profile_dump "1" at the decision: every pair is logged at its first hand-out
  int src = kSrcDevice;
  int live_s = 0;
  int64_t t0_ns = 0;
  char device[PROP_VALUE_MAX] = "";
  std::atomic<bool> live_open{true};
  std::atomic<uint8_t> flag[kPropCount]{};  // kUsed | kOverridden
  // kHeld: the text a VR menu row put in place of the table's value (static storage; nullptr = the table's)
  std::atomic<const char*> row[kPropCount]{};
  std::atomic<int> cvars_applied{0};
};
constinit Shared g;
pthread_once_t g_once = PTHREAD_ONCE_INIT;

int64_t NowNs() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t(ts.tv_sec) * 1000000000ll + ts.tv_nsec;
}

void LogLine(const char* at) {
  uint8_t flags[kPropCount];
  for (int i = 0; i < kPropCount; ++i) flags[i] = g.flag[i].load(std::memory_order_relaxed);
  char line[2048];
  FormatLine(line, sizeof(line), g.on, g.device, g.src, flags, g.cvars_applied.load(std::memory_order_relaxed), g.live_s, at,
             g.full);
  Q3SLOG("%s", line);
}

void DecideOnce() {
  char sw[PROP_VALUE_MAX] = "", dump[PROP_VALUE_MAX] = "", delay[PROP_VALUE_MAX] = "";
  __system_property_get(kDeviceProp, g.device);
  __system_property_get(kSwitchProp, sw);
  __system_property_get(kDumpProp, dump);
  __system_property_get(kLiveDelayProp, delay);
  bool row_present = false;
  int row = kRowDefault;
  if (const char* home = std::getenv("HOME"); home && *home) {
    char path[512];
    std::snprintf(path, sizeof(path), "%s/vr_settings.txt", home);
    if (FILE* f = std::fopen(path, "r")) {
      char text[256];
      while (!row_present && std::fgets(text, sizeof(text), f)) row_present = RowLine(text, kRowKey, &row);
      std::fclose(f);
    }
  }
  const Decision d = q3s_profile::Decide(g.device, sw, row_present, row);
  g.on = d.on;
  g.full = d.full;
  g.src = d.src;
  g.is_3s = Is3S(g.device);
  g.is_q3 = IsQ3(g.device);
  g.dump = dump[0] == '1' && !dump[1];
  g.live_s = d.on ? LiveDelay(delay) : 0;
  g.t0_ns = NowNs();
  g.live_open.store(g.live_s == 0, std::memory_order_relaxed);
  g.ready.store(1, std::memory_order_release);
  LogLine("init");
}

inline void Ensure() {
  if (!g.ready.load(std::memory_order_acquire)) [[unlikely]] pthread_once(&g_once, DecideOnce);
}

bool LiveOpen() {
  if (g.live_open.load(std::memory_order_relaxed)) return true;
  if (NowNs() - g.t0_ns < int64_t(g.live_s) * 1000000000ll) return false;
  if (!g.live_open.exchange(true, std::memory_order_relaxed))
    Q3SLOG("Q3SPROFILE live part open after %d s (debug.gta4.q3s_profile_live_s)", g.live_s);
  return true;
}

inline void Mark(int index, unsigned bit) {
  std::atomic<uint8_t>& f = g.flag[index];
  if (f.load(std::memory_order_relaxed) & bit) return;
  const uint8_t before = f.fetch_or(uint8_t(bit), std::memory_order_relaxed);
  if (g.dump && !(before & bit) && bit == kUsed)
    Q3SLOG("Q3SPROFILE give %s%s=%s", kPrefix, kProps[index].name, kProps[index].value);
}

}  // namespace

extern "C" int q3s_prop_get(const char* name, char* value) {
  Ensure();
  const int n = __system_property_get(name, value);
  if (!g.on) return n;  // (off: the real call and nothing else)
  const int index = Find(name);
  if (index < 0) return n;
  if (n > 0) {  // a set system property always wins
    Mark(index, kOverridden);
    return n;
  }
  if (kProps[index].kind == 'V' && !LiveOpen()) return n;
  Mark(index, kUsed);
  if (const char* text = g.row[index].load(std::memory_order_relaxed)) {  // (kHeld: the menu row's value)
    const int len = Length(text);
    std::memcpy(value, text, size_t(len) + 1);
    return len;
  }
  return Copy(index, value);
}

// kHeld (q3s_profile_table.h): the VR menu changed a row that stands for the table's property `name` (without the
// prefix). `text` has static storage and is a valid property value; nullptr = the table's value again. Nothing while the
// profile is off or for a name that is not in the table. Returns 1 when taken.
extern "C" int q3s_prop_row_override(const char* name, const char* text) {
  Ensure();
  if (!g.on || !name) return 0;
  char full[kPrefixLen + kNameMax + 2];
  if (Length(name) > kNameMax) return 0;
  std::snprintf(full, sizeof(full), "%s%s", kPrefix, name);
  const int index = Find(full);
  if (index < 0 || (text && (!ValidValue(text) || Length(text) >= kValueMax))) return 0;
  g.row[index].store(text, std::memory_order_relaxed);
  Q3SLOG("Q3SPROFILE row override %s=%s (VR menu; until the process ends)", full, text ? text : "(table)");
  return 1;
}

extern "C" int q3s_profile_state(void) {
  Ensure();
  return (g.on ? kStateOn : 0) | (g.is_3s ? kState3S : 0) | (g.on && !g.full ? kStatePart : 0) | (g.is_q3 ? kStateQ3 : 0) |
         (g.src << 8);
}

extern "C" void q3s_profile_note_cvars(int applied) {
  Ensure();
  g.cvars_applied.store(applied, std::memory_order_relaxed);
}

extern "C" void q3s_profile_log(const char* at) {
  Ensure();
  LogLine(at);
  if (!g.on) return;
  uint8_t flags[kPropCount];
  for (int i = 0; i < kPropCount; ++i) flags[i] = g.flag[i].load(std::memory_order_relaxed);
  char unread[1024];
  FormatUnread(unread, sizeof(unread), flags);
  Q3SLOG("Q3SPROFILE unread=%s at=%s", unread, at ? at : "?");
  char dump[PROP_VALUE_MAX] = "";
  __system_property_get(kDumpProp, dump);
  if (!(dump[0] == '1' && !dump[1])) return;
  for (int i = 0; i < kPropCount; ++i) {
    char name[64], sys[PROP_VALUE_MAX] = "";
    std::snprintf(name, sizeof(name), "%s%s", kPrefix, kProps[i].name);
    __system_property_get(name, sys);
    Q3SLOG("Q3SPROFILE pair %s=%s kind=%c %s%s%s", name, kProps[i].value, kProps[i].kind,
           (flags[i] & kUsed) ? "given" : (flags[i] & kOverridden) ? "overridden" : "unread", sys[0] ? " sys=" : "", sys);
  }
  if (!g.full) {  // (q3prof-def-1220) a Quest 3's property part: the table's cvars and row defaults are not taken
    Q3SLOG("Q3SPROFILE part=props: %d cvars and %d row defaults of the table not taken (debug.gta4.q3s_profile 2 = whole)",
           kCvarCount, kRowCount);
    return;
  }
  for (int i = 0; i < kCvarCount; ++i) Q3SLOG("Q3SPROFILE pair cvar %s=%s", kCvars[i].name, kCvars[i].value);
  for (int i = 0; i < kRowCount; ++i) Q3SLOG("Q3SPROFILE pair row %s=%d (default)", kRows[i].key, kRows[i].value);
}

#if defined(Q3S_PROP_HOST_TEST)
// Host test only: a new "process" (the decision is taken again at the next call). Not thread-safe.
extern "C" void q3s_prop_reset_for_test(void) {
  g.ready.store(0, std::memory_order_relaxed);
  g.on = g.full = g.is_3s = g.is_q3 = g.dump = false;
  g.src = kSrcDevice;
  g.live_s = 0;
  g.device[0] = 0;
  g.live_open.store(true, std::memory_order_relaxed);
  for (auto& f : g.flag) f.store(0, std::memory_order_relaxed);
  for (auto& r : g.row) r.store(nullptr, std::memory_order_relaxed);
  g.cvars_applied.store(0, std::memory_order_relaxed);
  g_once = PTHREAD_ONCE_INIT;
}
#endif

#endif  // __ANDROID__ || Q3S_PROP_HOST_TEST
