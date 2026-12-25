// GHOST BENCH: record a worn session (car / ped pose, head pose, pad, game clock, weather and the real frame times) and
// replay it unattended - the same car driven along the recorded path frame by frame, the recorded head pose, the same
// time of day and weather, random traffic - with the SAME frame-time logging, so the recorded fps and the ghost's fps
// can be compared per route segment (and only a ghost that matches is used for A/B of settings). Pure logic and the
// byte layout: gta4_vr_ghost_logic.h (host-tested).
//
// No new guest-function overrides (the direct-call count is unchanged): it is called from the two existing hooks,
//   Gta4VrGhostScript - the IS_PLAYER_PLAYING post-hook (gta4_vr_cheats.cpp sub_825B4CF0), before the cheats' 50 ms
//                       throttle, gated to the first call of each game frame (frame counter 0x82C6C2B8): script phase,
//                       BEFORE physics: the replay sets the car pose / velocity here; S records (10 Hz); props (1 Hz);
//   Gta4VrGhostCamera - the camera hook (gta4_vr_camera.cpp sub_8223C288), every screen-camera frame, after the head
//                       pose is read: T records (the pose that goes to render), replay errors, the fallback apply point
//                       (debug.gta4.ghost_apply_at 1);
// and from the XR runtime through quest_xr::SetGhostHooks (quest/xr/quest_ghost.h): H (PublishHead; replaced during a
// replay), P (FramePresented, the menu GAME FPS event), X (XR frame, the menu XR NEW/S event), I (ReadPad; replaced),
// grip / trigger (GetGripTrigger; replaced). The hooks are installed only while recording or replaying.
//
// Files (<files> = /sdcard/Android/data/io.github.gta4.quest/files): <files>/ghost/rec_<YYYYmmdd_HHMMSS>.gh (recording),
// <files>/ghost/play_<YYYYmmdd_HHMMSS>[_<arm>].gh (one per replay start: the ghost measured by the same recorder).
// Only the writer thread touches the file: producers append into a byte buffer under a short mutex; the writer swaps it
// every 500 ms (fwrite + fflush: a crash loses <= 0.5 s), adds an M record each second and logs a GTA4Ghost line per
// second of recorded time (fps, frame period p90 / max, XR Hz / new/s, replay errors).
//
// Props (read once a second on the game thread):
//   debug.gta4.ghost_rec      1 = record (not during a replay; the replay records itself)
//   debug.gta4.ghost_play     <path>[:start_s,end_s][#nonce]: replay that recording (a new value restarts; empty stops)
//   debug.gta4.ghost_laps     laps per start (default 1)
//   debug.gta4.ghost_pad      0 live pad, 1 recorded sticks / triggers / grips (default), 2 also the buttons
//   debug.gta4.ghost_head     0 live head, 1 recorded head + hands (default)
//   debug.gta4.ghost_collide  0 = the ghost car has no collision (SET_CAR_COLLISION 0); default 1 (as recorded)
//   debug.gta4.ghost_angvel   1 = also set the angular velocity (sub_8247F998, inferred from its pair, NOT yet checked on
//                             the headset); default 0 (only the pose + linear velocity) until a run shows by err_ang /
//                             jitter that 1 is better
//   debug.gta4.ghost_apply_at 0 script phase (default, before physics), 1 camera hook (after physics; fallback)
//   debug.gta4.ghost_lead_ms pose lead for the script-phase apply (0 = none, default: physics does not advance the set
//                             pose, so the old -1 = one camera frame period left the car one frame
//                             behind: median 0.47 m at 11 m/s; 0 gave 0.009 m, m45)
//   debug.gta4.ghost_preroll_s preroll at each run start (frozen car, LOAD_SCENE), default 15
//   debug.gta4.ghost_create   1 = create a car of the recorded model when the player is not driving one (default)
//   debug.gta4.ghost_arm      label written into the play file name / header (A/B harness)
//   debug.gta4.ghost_harness  set by the scripts (lite / full): written into the header, the replay compares it
//   debug.gta4.ghost_clock    HH:MM = hold the REAL game clock at that time during the replay instead of the recorded
//                             S time (design notes 1, 2, 7: lamps / sun / atlas follow the real
//                             clock, force_hour only the override words); empty (default) = the recorded clock exactly
//                             as before. Read at each replay start; a bad value or force_hour set at the same time
//                             refuses the start (play_state not_started). gta4_vr_ghost_logic.h ClockPin.
// <files>/ghost/play_state.txt: one line when a replay ends ("done|ABORTED|not_started <ghost_play value>: why"), polled by
// quest/tools/m41/ghost_replay.sh with a cheap `cat` (instead of `logcat -d` every 10 s during the measurement).
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <android/log.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <time.h>
#include <unistd.h>

#include "gta4_init.h"
#include "gta4_vr_ghost_logic.h"
#include "gta4_vr_player.h"
#include "quest_ghost.h"
#include "quest_head.h"
#include "quest_menu.h"
#include "quest_pad.h"

#define GLOG(...) __android_log_print(ANDROID_LOG_WARN, "GTA4Ghost", __VA_ARGS__)
// The clock pin's lines: GTA4Ghost (the start logs) and GTA4XR (worn_logstream's stream.log always has GTA4XR:W,
// GTA4Ghost only when a driver adds the tag) - the pin's engagement is provable from either.
#define PINLOG(...)                                                \
  do {                                                             \
    GLOG(__VA_ARGS__);                                             \
    __android_log_print(ANDROID_LOG_WARN, "GTA4XR", __VA_ARGS__); \
  } while (0)

namespace {

using namespace gta4_ghost;
using GuestFn = void (*)(PPCContext&, uint8_t*);

// ---- guest memory / native calls (as gta4_vr_cheats.cpp) ------------------------------------------------------------
uint32_t Load32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
void Store32(uint8_t* p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
float LoadF(const uint8_t* p) {
  const uint32_t u = Load32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
void StoreF(uint8_t* p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  Store32(p, u);
}
uint32_t Bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
bool GuestPtr(uint32_t a) { return a >= 0x40000000u && a < 0xF0000000u; }

// Native call frame below the hook's stack pointer (gta4_vr_cheats.cpp): return slot s, context s+16, arguments
// s+32..s+95, our scratch from s+96 (out-parameters 0..63, the matrix at +64, vectors at +128 / +144).
uint32_t FrameBase(const PPCContext& ctx) { return (ctx.r1.u32 - 1024u) & ~15u; }
uint32_t Scratch(const PPCContext& ctx, uint32_t offset) { return FrameBase(ctx) + 96u + offset; }
uint32_t Native(PPCContext& ctx, uint8_t* base, GuestFn handler, std::initializer_list<uint32_t> args = {}) {
  const PPCContext saved = ctx;
  const uint32_t s = FrameBase(ctx);
  std::memset(base + s, 0, 96);
  uint32_t count = 0;
  for (uint32_t a : args)
    if (count < 16) Store32(base + s + 32 + 4 * count++, a);
  Store32(base + s + 16, s);
  Store32(base + s + 20, count);
  Store32(base + s + 24, s + 32);
  ctx.r1.u32 = s - 256;
  ctx.r3.u32 = s + 16;
  handler(ctx, base);
  const uint32_t result = Load32(base + s);
  ctx = saved;
  return result;
}
void GuestCall2(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t r3, uint32_t r4) {
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u32 = r3;
  ctx.r4.u32 = r4;
  fn(ctx, base);
  ctx = saved;
}

// Native handlers (TU8 handler addresses).
#define N_GET_PLAYER_ID sub_825B5910
#define N_CONVERT_INT_TO_PLAYERINDEX sub_825B5960
#define N_GET_CAR_CHAR_IS_USING sub_825CE2C0
#define N_CLEAR_WANTED_LEVEL sub_825B49E8
#define N_FORCE_WEATHER_NOW sub_825D3A98
#define N_RELEASE_WEATHER sub_825D3208
#define N_SET_TIME_OF_DAY sub_8257E6F0
#define N_REQUEST_MODEL sub_82586A30
#define N_HAS_MODEL_LOADED sub_82586AA0
#define N_CREATE_CAR sub_8259EE78
#define N_WARP_CHAR_INTO_CAR sub_825C3848
#define N_SET_CAR_CAN_BE_DAMAGED sub_82599918
#define N_SET_CAR_PROOFS sub_82599478
#define N_SET_CAR_COLLISION sub_8259BB20
#define N_FREEZE_CAR_POSITION sub_82599E20
#define N_LOAD_SCENE sub_825869A0
#define N_SET_CAR_COORDINATES sub_825988C8
#define N_GET_CAR_SPEED sub_8259F100
#define N_MARK_CAR_AS_NO_LONGER_NEEDED sub_8259EF70
#define N_DOES_VEHICLE_EXIST sub_82599FE0  // pool slot + generation check: 0 for a stale handle (gta4_recomp.41.cpp)

// Globals read straight from guest memory (the handlers' asm): GET_FRAME_COUNT sub_825DE6F8, GET_GAME_TIMER
// sub_825D50C0, GET_HOURS_OF_DAY sub_8257E6A0 / GET_MINUTES_OF_DAY sub_8257E6C8 (value, override -1 = none),
// GET_CURRENT_WEATHER_FULL sub_825D5088 (first / second out, blend).
constexpr uint32_t kFrameCount = 0x82C6C2B8u, kGameTimer = 0x82C6C2A4u;
constexpr uint32_t kHour = 0x82DF3924u, kHourOvr = 0x82DF3928u, kMinute = 0x82DF391Cu, kMinuteOvr = 0x82DF3920u;
constexpr uint32_t kWeatherPrev = 0x82FEFD6Cu, kWeatherNext = 0x82FEFD68u, kWeatherInterp = 0x82FEFD58u;
// The clock tick sub_8233CA00 (gta4_recomp.19.cpp:3): seconds = (timer - last advance) * 60 / ms per minute, derived every
// frame; the timer is the one SET_TIME_OF_DAY's sub_8233C8B8 copies into the last-advance word (debug.gta4.ghost_clock).
constexpr uint32_t kSecond = 0x82DF3918u, kClockLast = 0x82DF3910u, kClockTimer = 0x82C6C2BCu;

int64_t SteadyNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
std::string Prop(const char* name) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? std::string(text) : std::string();
}
int PropInt(const char* name, int fallback) {
  const std::string v = Prop(name);
  if (v.empty()) return fallback;
  char* end = nullptr;
  const long x = std::strtol(v.c_str(), &end, 10);
  return end == v.c_str() ? fallback : int(x);
}
std::string FilesDir() {
  if (const char* home = std::getenv("HOME"); home && *home) return home;
  return "/sdcard/Android/data/io.github.gta4.quest/files";
}
std::string ReadText(const std::string& path, size_t limit = 65536) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return {};
  std::string s(limit, '\0');
  s.resize(std::fread(s.data(), 1, limit, f));
  std::fclose(f);
  return s;
}
int ReadInt(const char* path) {
  FILE* f = std::fopen(path, "r");
  if (!f) return -1;
  int v = -1;
  if (std::fscanf(f, "%d", &v) != 1) v = -1;
  std::fclose(f);
  return v;
}
std::string Stamp() {
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
  localtime_r(&now, &tm);
  char text[32];
  std::strftime(text, sizeof(text), "%Y%m%d_%H%M%S", &tm);
  return text;
}
// Boot-clock seconds (-1 = none): CLOCK_BOOTTIME is the clock /proc/uptime prints and /proc/<pid>/stat starttime counts in
// (task start_boottime, kernel >= 3.17; Quest 3 runs 5.10).
double BootS() {
  timespec ts{};
  if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) return -1.0;
  return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
}
const double g_lib_load_boot_s = BootS();  // fallback anchor: the library is loaded at app start (System.loadLibrary)

// Process age in s (-1 = unknown) and where it came from (`*src`, written into the header as process_age_src).
// Every ghost header held process_age_s=-1.0. The starttime parse is right (field 22 after the comm); "now" came from
// fopen("/proc/uptime"), which the app's SELinux domain most likely may not read - the same app reads -1 from
// /sys/class/power_supply in every M record (not confirmed by an avc line: no logcat of it was kept). "Now" is now
// CLOCK_BOOTTIME (no file), /proc/uptime only as a fallback; when /proc/self/stat cannot be read or parsed the time
// since this library was loaded stands in (a slight under-estimate: marked "libload"); the reason of a failure is
// logged once (GTA4Ghost).
double ProcessAgeS(const char** src) {
  *src = "none";
  double now = BootS();
  const char* now_src = "boottime";
  if (now <= 0) {
    now_src = "uptime";
    if (FILE* f = std::fopen("/proc/uptime", "r")) {
      if (std::fscanf(f, "%lf", &now) != 1) now = -1.0;
      std::fclose(f);
    }
  }
  const long hz = sysconf(_SC_CLK_TCK);
  const std::string stat = ReadText("/proc/self/stat", 4096);
  const int stat_errno = stat.empty() ? errno : 0;
  bool parsed = false;
  unsigned long long start = 0;
  const size_t close = stat.rfind(')');
  if (close != std::string::npos && close + 2 < stat.size()) {
    // fields after the comm: state is field 3; starttime is field 22
    const char* p = stat.c_str() + close + 2;
    int field = 3;
    for (; field < 22 && p; ++field) {
      p = std::strchr(p, ' ');
      if (p) ++p;
    }
    if (p && field == 22) {
      char* end = nullptr;
      start = std::strtoull(p, &end, 10);
      parsed = end != p;
    }
  }
  if (parsed && now > 0 && hz > 0) {
    const double age = now - double(start) / double(hz);
    if (age >= 0) {
      *src = now_src[0] == 'b' ? "stat+boottime" : "stat+uptime";
      return age;
    }
  }
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true)) {
    GLOG("GTA4Ghost process age: /proc/self/stat %s (errno %d), now %.1f s (%s), CLK_TCK %ld, start %llu",
         stat.empty() ? "unreadable" : parsed ? "parsed" : "unparsed", stat_errno, now, now_src, hz, start);
  }
  if (g_lib_load_boot_s > 0 && now > 0 && now_src[0] == 'b') {
    *src = "libload";
    return now - g_lib_load_boot_s;
  }
  return -1.0;
}

// ---- recorder: producers -> byte buffer -> writer thread -> file --------------------------------------------------------
constexpr size_t kMaxPending = 16u << 20;  // a stalled writer drops records (counted) instead of growing without bound

// Per-second line (writer thread): fps / frame periods from P, XR from X, replay accuracy from T.
struct SecondStats {
  std::vector<int64_t> presents;
  std::vector<std::pair<int64_t, bool>> xr;
  struct TPoint {
    int64_t t, route;
    uint32_t flags;
    float err_pos, err_ang, err_head;
  };
  std::vector<TPoint> frames;
  int64_t win0 = -1, latest = 0;
  void Feed(const std::vector<uint8_t>& batch) {
    ForEachRecord(batch.data(), batch.size(), [&](uint8_t tag, const uint8_t* b, size_t n) {
      if (tag == kTagP) {
        PRec r;
        if (Decode(b, n, &r)) {
          presents.push_back(r.t_ns);
          latest = std::max(latest, r.t_ns);
        }
      } else if (tag == kTagX) {
        XRec r;
        if (Decode(b, n, &r)) xr.emplace_back(r.t_ns, r.new_image != 0);
      } else if (tag == kTagT) {
        TRec r;
        if (Decode(b, n, &r)) {
          frames.push_back({r.t_ns, r.route_ns, r.flags, r.err_pos, r.err_ang, r.err_head});
          latest = std::max(latest, r.t_ns);
        }
      }
    });
    std::sort(presents.begin(), presents.end());
  }
  void Log(const char* kind, int lap, int run) {
    if (win0 < 0) {
      if (presents.empty() && frames.empty()) return;
      win0 = std::min(presents.empty() ? latest : presents.front(), frames.empty() ? latest : frames.front().t);
      win0 -= win0 % kNsPerS;
    }
    while (win0 + kNsPerS + 300000000 <= latest) {
      const int64_t w1 = win0 + kNsPerS;
      const FrameStats fs = WindowStats(presents, win0, w1);
      int xr_all = 0, xr_new = 0;
      for (const auto& x : xr)
        if (x.first >= win0 && x.first < w1) {
          ++xr_all;
          xr_new += x.second;
        }
      int n = 0, drive = 0, run_frames = 0, applied = 0, ghost_head = 0, err_n = 0;
      double ep = 0, ea = 0, eh = 0, ep_max = 0;
      int64_t route = -1;
      for (const TPoint& f : frames) {
        if (f.t < win0 || f.t >= w1) continue;
        ++n;
        drive += (f.flags & (kTInVehicle | kTDriver)) == (kTInVehicle | kTDriver);
        if (f.flags & kTReplay) {
          ++run_frames;
          applied += (f.flags & kTApplied) != 0;
          ghost_head += (f.flags & kTHeadGhost) != 0;
          route = f.route;
        }
        if (f.err_pos >= 0.0f) {
          ++err_n;
          ep += f.err_pos;
          ea += f.err_ang;
          eh += f.err_head >= 0.0f ? f.err_head : 0.0f;
          ep_max = std::max(ep_max, double(f.err_pos));
        }
      }
      const int64_t seg_t = route >= 0 ? route : win0;
      GLOG("GTA4Ghost %s t %.0f s seg %lld route %.1f s | fps %.2f p90 %.1f max %.1f ms (n %d) | xr %d Hz new %d/s | "
           "frames %d drive %d run %d applied %d head %d | err pos %.3f max %.3f m ang %.2f head %.2f deg | lap %d run %d",
           kind, double(win0) * 1e-9, (long long)(seg_t / (10 * kNsPerS)), route >= 0 ? double(route) * 1e-9 : -1.0,
           fs.fps, fs.p90_ms, fs.max_ms, fs.n, xr_all, xr_new, n, drive, run_frames, applied, ghost_head,
           err_n ? ep / err_n : -1.0, ep_max, err_n ? ea / err_n : -1.0, err_n ? eh / err_n : -1.0, lap, run);
      win0 = w1;
    }
    const int64_t keep = win0 - 2 * kNsPerS;
    presents.erase(presents.begin(), std::lower_bound(presents.begin(), presents.end(), keep));
    xr.erase(std::remove_if(xr.begin(), xr.end(), [&](const auto& x) { return x.first < keep; }), xr.end());
    frames.erase(std::remove_if(frames.begin(), frames.end(), [&](const TPoint& f) { return f.t < keep; }), frames.end());
  }
};

std::atomic<int> g_lap{0}, g_run{0};

class Recorder {
 public:
  bool Start(const std::string& path, const std::string& header, const char* kind) {
    Stop();
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
      GLOG("GTA4Ghost cannot open %s", path.c_str());
      return false;
    }
    std::vector<uint8_t> head;
    AppendHeader(&head, header);
    std::fwrite(head.data(), 1, head.size(), f);
    std::fflush(f);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      file_ = f;
      pending_.clear();
      pending_.reserve(1u << 20);
      dropped_ = 0;
      bytes_ = head.size();
      kind_ = kind;
      path_ = path;
      t0_.store(SteadyNs(), std::memory_order_relaxed);
      active_.store(true, std::memory_order_release);
    }
    stop_ = false;
    writer_ = std::thread([this] { Loop(); });
    GLOG("GTA4Ghost %s recording -> %s", kind, path.c_str());
    return true;
  }
  void Stop() {
    if (!writer_.joinable()) return;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      active_.store(false, std::memory_order_release);
      stop_ = true;
    }
    wake_.notify_all();
    writer_.join();
    GLOG("GTA4Ghost %s recording closed: %s (%zu bytes, %llu records dropped)", kind_, path_.c_str(), bytes_,
         (unsigned long long)dropped_);
  }
  bool Active() const { return active_.load(std::memory_order_acquire); }
  const char* Kind() const { return kind_; }
  int64_t Now() const { return SteadyNs() - t0_.load(std::memory_order_relaxed); }
  template <class Rec>
  void Emit(const Rec& r) {
    if (!Active()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.load(std::memory_order_relaxed)) return;
    if (pending_.size() > kMaxPending) {
      ++dropped_;
      return;
    }
    Append(&pending_, r);
  }

 private:
  static MRec Machine(int64_t t) {
    MRec m;
    m.t_ns = t;
    m.gpu_busy = ReadInt("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage");
    m.gpu_mhz = ReadInt("/sys/class/kgsl/kgsl-3d0/clock_mhz");
    m.cpu4_khz = ReadInt("/sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq");
    m.cpu0_khz = ReadInt("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq");
    m.battery = ReadInt("/sys/class/power_supply/battery/capacity");
    m.temp_dc = ReadInt("/sys/class/power_supply/battery/temp");
    m.ac = ReadInt("/sys/class/power_supply/ac/online");
    m.usb = ReadInt("/sys/class/power_supply/usb/online");
    return m;
  }
  void Loop() {
    std::vector<uint8_t> batch;
    batch.reserve(1u << 20);
    SecondStats stats;
    int64_t next_flush = 0, next_m = 0;
    for (;;) {
      bool stopping;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait_for(lock, std::chrono::milliseconds(100), [this] { return stop_; });
        stopping = stop_;
      }
      const int64_t now = Now();
      if (now >= next_m && !stopping) {
        const MRec m = Machine(now);  // sysfs reads outside the lock
        std::lock_guard<std::mutex> lock(mutex_);
        Append(&pending_, m);
        next_m = now + kNsPerS;
      }
      if (now >= next_flush || stopping) {
        {
          std::lock_guard<std::mutex> lock(mutex_);
          batch.swap(pending_);
        }
        if (!batch.empty()) {
          bytes_ += std::fwrite(batch.data(), 1, batch.size(), file_);
          std::fflush(file_);
          stats.Feed(batch);
          batch.clear();
        }
        stats.Log(kind_, g_lap.load(std::memory_order_relaxed), g_run.load(std::memory_order_relaxed));
        next_flush = now + 500000000;
      }
      if (stopping) break;
    }
    std::fclose(file_);
    file_ = nullptr;
  }

  std::mutex mutex_;
  std::condition_variable wake_;
  std::thread writer_;
  bool stop_ = false;
  FILE* file_ = nullptr;
  std::vector<uint8_t> pending_;
  std::atomic<bool> active_{false};
  std::atomic<int64_t> t0_{0};
  uint64_t dropped_ = 0;
  size_t bytes_ = 0;
  const char* kind_ = "rec";
  std::string path_;
};
Recorder g_rec;

// ---- a loaded recording (immutable once published; shared: readers hold a reference while they use it) -----------------
struct Recording {
  std::string path, header;
  std::vector<TRec> t;
  std::vector<HRec> head;
  std::vector<IRec> pads;
  std::vector<SRec> s;
  PoseTrack car;       // the vehicle pose of every in-vehicle camera frame
  PoseTrack head_cam;  // the head pose the recorded frames took (T head_q / head_p): the replay's head error
  std::vector<Run> runs;
};
// The recording the replay reads, one copy at a time (every #nonce start used to load a new copy and keep all of them,
// ~15-20 MB each for a 16-minute session: +100 MB over an A/B run, an LMK risk and more memory pressure on the later
// arms). A start with the same file (path, size, mtime) and span reuses it; another one replaces it and the old copy is
// freed when the last reader drops its reference (the XR / pad hooks copy the shared_ptr under a short mutex).
using RecordingPtr = std::shared_ptr<const Recording>;
std::mutex g_play_rec_mutex;
RecordingPtr g_play_rec_ptr;
std::string g_play_rec_key;  // the cache key of g_play_rec_ptr (under g_play_rec_mutex)
RecordingPtr PlayRec() {
  std::lock_guard<std::mutex> lock(g_play_rec_mutex);
  return g_play_rec_ptr;
}
std::string RecordingKey(const PlaySpec& spec) {
  struct stat st {};
  if (stat(spec.path.c_str(), &st) != 0) return {};
  char key[160];
  std::snprintf(key, sizeof(key), "|%lld|%lld.%09ld|%.3f|%.3f", (long long)st.st_size, (long long)st.st_mtim.tv_sec,
                long(st.st_mtim.tv_nsec), spec.start_s, spec.end_s);
  return spec.path + key;
}
std::atomic<int> g_load_state{0};  // 0 none, 1 loading, 2 ready, 3 failed

std::unique_ptr<Recording> LoadRecording(const PlaySpec& spec) {
  auto rec = std::make_unique<Recording>();
  rec->path = spec.path;
  FILE* f = std::fopen(spec.path.c_str(), "rb");
  if (!f) return nullptr;
  std::vector<uint8_t> bytes;
  uint8_t chunk[1 << 16];
  size_t got;
  while ((got = std::fread(chunk, 1, sizeof(chunk), f)) > 0) bytes.insert(bytes.end(), chunk, chunk + got);
  std::fclose(f);
  uint32_t version = 0;
  const size_t hs = ParseHeader(bytes.data(), bytes.size(), &version, &rec->header);
  if (!hs) return nullptr;
  ForEachRecord(bytes.data() + hs, bytes.size() - hs, [&](uint8_t tag, const uint8_t* b, size_t n) {
    switch (tag) {
      case kTagT: {
        TRec r;
        if (Decode(b, n, &r)) rec->t.push_back(r);
        break;
      }
      case kTagH: {
        HRec r;
        if (Decode(b, n, &r) && (rec->head.empty() || r.t_ns > rec->head.back().t_ns)) rec->head.push_back(r);
        break;
      }
      case kTagI: {
        IRec r;
        if (Decode(b, n, &r) && (rec->pads.empty() || r.t_ns >= rec->pads.back().t_ns)) rec->pads.push_back(r);
        break;
      }
      case kTagS: {
        SRec r;
        if (Decode(b, n, &r)) rec->s.push_back(r);
        break;
      }
      default:
        break;
    }
  });
  for (const TRec& r : rec->t) {
    if (r.flags & kTInVehicle) rec->car.Add(CarKey(r, r.t_ns));
    PoseKey hk;
    hk.t = r.t_ns;
    std::memcpy(hk.p, r.head_p, 12);
    hk.q = QFrom(r.head_q);
    rec->head_cam.Add(hk);
  }
  rec->runs = ClipRuns(DriveRuns(rec->t), int64_t(spec.start_s * 1e9),
                       spec.end_s > 0 ? int64_t(spec.end_s * 1e9) : 0, 10 * kNsPerS);
  GLOG("GTA4Ghost loaded %s: version %u, %zu T %zu H %zu I %zu S, %zu drive runs (span %.1f..%.1f s)",
       spec.path.c_str(), version, rec->t.size(), rec->head.size(), rec->pads.size(), rec->s.size(), rec->runs.size(),
       spec.start_s, spec.end_s);
  for (size_t i = 0; i < rec->runs.size(); ++i)
    GLOG("GTA4Ghost   run %zu: %.1f..%.1f s model %08X", i, rec->runs[i].start * 1e-9, rec->runs[i].end * 1e-9,
         rec->runs[i].model);
  return rec;
}

// ---- replay state shared with the XR / pad / camera threads -------------------------------------------------------------
enum Phase : int { kIdle = 0, kLoading, kSetup, kPreroll, kRun };
std::atomic<int> g_phase{kIdle};
std::atomic<int64_t> g_t0{0}, g_rec_start{0}, g_rec_end{0};
std::atomic<int> g_cfg_pad{1}, g_cfg_head{1}, g_cfg_apply_at{0}, g_cfg_angvel{0};
std::atomic<uint32_t> g_play_veh{0};
std::atomic<bool> g_applied{false};          // the ghost set the car since the last camera frame (T kTApplied)
std::atomic<int64_t> g_frame_period{33000000};  // camera frame period EMA (the default script-phase lead)
std::atomic<uint64_t> g_applies{0}, g_run_frames{0};

// The recording time the replay stands at now (-1: no replay; the start pose during setup / preroll).
int64_t RouteNow(int64_t now) {
  const int phase = g_phase.load(std::memory_order_acquire);
  if (phase == kRun) return g_rec_start.load(std::memory_order_relaxed) + (now - g_t0.load(std::memory_order_relaxed));
  if (phase == kSetup || phase == kPreroll) return g_rec_start.load(std::memory_order_relaxed);
  return -1;
}

// ---- XR-side hooks ------------------------------------------------------------------------------------------------------
void HookHead(quest_xr::HeadPose* head, int64_t xr_time) {
  const int64_t now = SteadyNs();
  bool ghost = false;
  // Counters: live + the recorded increments since the run start, never decreasing across runs / laps.
  static uint32_t extra_epoch = 0, extra_recenter = 0, last_epoch = 0, last_recenter = 0;
  static int64_t last_run_start = -1;
  if (g_cfg_head.load(std::memory_order_relaxed)) {
    const int64_t route = RouteNow(now);
    const RecordingPtr rec = route >= 0 ? PlayRec() : nullptr;
    if (rec && route >= 0 && !rec->head.empty()) {
      const HeadSample s = SampleHead(rec->head, route);
      const HRec& h = s.h;
      head->valid = h.flags & kHValid;
      head->position_valid = h.flags & kHPosValid;
      head->position_tracked = h.flags & kHPosTracked;
      std::memcpy(head->orientation, h.q, sizeof(head->orientation));
      std::memcpy(head->position, h.p, sizeof(head->position));
      head->calib_hand = -1;
      for (int hand = 0; hand < 2; ++hand) {
        head->hand_valid[hand] = h.flags & (hand ? kHHand1 : kHHand0);
        std::memcpy(head->hand_position[hand], h.hand_p[hand], 12);
        std::memcpy(head->hand_orientation[hand], h.hand_q[hand], 16);
      }
      const int64_t run_start = g_rec_start.load(std::memory_order_relaxed);
      if (run_start != last_run_start) {
        last_run_start = run_start;
        last_epoch = h.space_epoch;
        last_recenter = h.recenter;
      }
      if (h.space_epoch > last_epoch) extra_epoch += h.space_epoch - last_epoch;
      if (h.recenter > last_recenter) extra_recenter += h.recenter - last_recenter;
      last_epoch = h.space_epoch;
      last_recenter = h.recenter;
      ghost = true;
    }
  }
  head->space_epoch += extra_epoch;
  head->recenter_requests += extra_recenter;
  if (!g_rec.Active()) return;
  HRec r;
  r.t_ns = g_rec.Now();
  r.display_time = xr_time;
  r.serial = head->serial;
  r.flags = (head->valid ? kHValid : 0u) | (head->position_valid ? kHPosValid : 0u) |
            (head->position_tracked ? kHPosTracked : 0u) | (head->hand_valid[0] ? kHHand0 : 0u) |
            (head->hand_valid[1] ? kHHand1 : 0u) | (ghost ? kHGhost : 0u);
  std::memcpy(r.q, head->orientation, 16);
  std::memcpy(r.p, head->position, 12);
  for (int hand = 0; hand < 2; ++hand) {
    std::memcpy(r.hand_p[hand], head->hand_position[hand], 12);
    std::memcpy(r.hand_q[hand], head->hand_orientation[hand], 16);
  }
  r.space_epoch = head->space_epoch;
  r.recenter = head->recenter_requests;
  r.session_state = head->session_state;
  r.ipd = head->ipd;
  g_rec.Emit(r);
}
void HookPresent(uint64_t id) { g_rec.Emit(PRec{g_rec.Now(), id}); }
void HookXrFrame(bool new_image) { g_rec.Emit(XRec{g_rec.Now(), uint8_t(new_image ? 1 : 0)}); }
void HookCapture(uint32_t count) { g_rec.Emit(CRec{g_rec.Now(), count}); }
bool ReplayPad(int64_t* route_out, IRec* out) {
  if (!g_cfg_pad.load(std::memory_order_relaxed)) return false;
  const int64_t route = RouteNow(SteadyNs());
  if (route < 0) return false;
  const RecordingPtr rec = PlayRec();
  if (!rec) return false;
  const IRec* r = StepAt(rec->pads, route);
  if (!r) return false;
  *route_out = route;
  *out = *r;  // a copy: the recording may be replaced once the reference is dropped
  return true;
}
void HookPad(quest_xr::PadState* pad) {
  int64_t route = -1;
  bool ghost = false;
  IRec replay;
  if (ReplayPad(&route, &replay)) {
    const IRec* r = &replay;
    const bool run = g_phase.load(std::memory_order_relaxed) == kRun;
    pad->connected = true;
    pad->left_x = run ? r->lx : 0;
    pad->left_y = run ? r->ly : 0;
    pad->right_x = run ? r->rx : 0;
    pad->right_y = run ? r->ry : 0;
    pad->left_trigger = run ? r->lt : 0;
    pad->right_trigger = run ? r->rt : 0;
    if (g_cfg_pad.load(std::memory_order_relaxed) >= 2) pad->buttons = run ? r->buttons : 0;
    pad->packet += uint32_t(route / 1000000);  // a new packet as the recorded state moves on
    ghost = true;
  }
  if (!g_rec.Active()) return;
  IRec r;
  r.t_ns = g_rec.Now();
  r.connected = pad->connected;
  r.flags = ghost ? 1 : 0;
  r.buttons = pad->buttons;
  r.lt = pad->left_trigger;
  r.rt = pad->right_trigger;
  r.lx = pad->left_x;
  r.ly = pad->left_y;
  r.rx = pad->right_x;
  r.ry = pad->right_y;
  for (int hand = 0; hand < 2; ++hand) quest_xr::GetGripTrigger(hand, &r.grip[hand], &r.trigger[hand]);
  // only changes (and one record per 100 ms): ReadPad may run more often than the game frame
  const auto same = [](const IRec& a, const IRec& b) {
    return a.connected == b.connected && a.flags == b.flags && a.buttons == b.buttons && a.lt == b.lt &&
           a.rt == b.rt && a.lx == b.lx && a.ly == b.ly && a.rx == b.rx && a.ry == b.ry && a.grip[0] == b.grip[0] &&
           a.grip[1] == b.grip[1] && a.trigger[0] == b.trigger[0] && a.trigger[1] == b.trigger[1];
  };
  static std::mutex mutex;
  static IRec last;
  static int64_t last_t = -kNsPerS;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (same(r, last) && r.t_ns - last_t < 100000000) return;
    last = r;
    last_t = r.t_ns;
  }
  g_rec.Emit(r);
}
void HookGrip(int hand, float* grip, float* trigger) {
  int64_t route = -1;
  IRec replay;
  if (ReplayPad(&route, &replay)) {
    const IRec* r = &replay;
    const bool run = g_phase.load(std::memory_order_relaxed) == kRun;
    if (grip) *grip = run ? r->grip[hand & 1] : 0.0f;
    if (trigger) *trigger = run ? r->trigger[hand & 1] : 0.0f;
  }
}
quest_xr::GhostHooks g_hooks;
void SyncHooks() {
  static bool installed = false;
  const bool want = g_rec.Active() || g_phase.load(std::memory_order_relaxed) != kIdle;
  if (want == installed) return;
  if (want) {
    g_hooks.head = HookHead;
    g_hooks.present = HookPresent;
    g_hooks.xr_frame = HookXrFrame;
    g_hooks.pad = HookPad;
    g_hooks.grip = HookGrip;
    g_hooks.capture = HookCapture;
  }
  quest_xr::SetGhostHooks(want ? &g_hooks : nullptr);
  installed = want;
  GLOG("GTA4Ghost XR hooks %s", want ? "installed" : "removed");
}

// ---- header -------------------------------------------------------------------------------------------------------------
std::string HeaderText(const char* kind, const std::string& extra) {
  std::string h;
  char line[256];
  const char* age_src = "none";
  const double age = ProcessAgeS(&age_src);
  // process_age_src: stat+boottime / stat+uptime / libload / none (process_age_s = -1)
  std::snprintf(line, sizeof(line), "kind=%s\nversion=%u\nstamp=%s\nprocess_age_s=%.1f\nprocess_age_src=%s\n", kind,
                kVersion, Stamp().c_str(), age, age_src);
  h += line;
  static const char* kProps[] = {
      "debug.gta4.force_hour",   "debug.gta4.xr_cam_fifo", "debug.gta4.pace",          "debug.gta4.xr_appsw",
      "debug.gta4.xr_head_sweep", "debug.gta4.vr_fake_yaw", "debug.gta4.vr_fake_pitch", "debug.gta4.vr_cam",
      "debug.gta4.vr_eye_center", "debug.gta4.vr_loco",     "debug.gta4.vr_lean_y",     "debug.gta4.vr_car_seat",
      "debug.gta4.eye_window_margin", "debug.gta4.gpu_scopes", "debug.gta4.xr_pose_census", "debug.gta4.xr_perfmetrics",
      "debug.gta4.ghost_play",   "debug.gta4.ghost_laps",  "debug.gta4.ghost_pad",     "debug.gta4.ghost_head",
      "debug.gta4.ghost_collide", "debug.gta4.ghost_angvel", "debug.gta4.ghost_apply_at", "debug.gta4.ghost_lead_ms",
      "debug.gta4.ghost_arm",    "debug.gta4.ghost_harness", "debug.gta4.ghost_clock",
      // BOOST (quest/tools/gta4_boost.sh holds these levels and beats debug.gta4.boostd): the replay must run on the same
      "debug.oculus.gpuLevel",   "debug.oculus.cpuLevel",  "debug.gta4.boostd"};
  for (const char* p : kProps) h += std::string("prop.") + p + "=" + Prop(p) + "\n";
  {  // the boost helper's heartbeat age (it writes the epoch second every 2 s): < 30 s = the helper runs
    const std::string beat = Prop("debug.gta4.boostd");
    const long long b = beat.empty() ? -1 : std::strtoll(beat.c_str(), nullptr, 10);
    std::snprintf(line, sizeof(line), "boost.helper_age_s=%lld\n", b > 0 ? (long long)std::time(nullptr) - b : -1LL);
    h += line;
  }
  std::snprintf(line, sizeof(line), "menu.force_hour=%d\nmenu.weather=%d\nmenu.fps=%d\nmenu.view=%d\n",
                quest_xr::menu::Setting("force_hour", -1), quest_xr::menu::Setting("weather", -1),
                int(quest_xr::menu::FpsVisible()), quest_xr::menu::Setting("view", 1));
  h += line;
  h += extra;
  h += "[live_cvars]\n" + ReadText(FilesDir() + "/live_cvars.txt") + "\n";
  h += "[vr_settings]\n" + ReadText(FilesDir() + "/vr_settings.txt") + "\n";
  return h;
}
std::string GhostDir() {
  const std::string dir = FilesDir() + "/ghost";
  mkdir(dir.c_str(), 0777);
  return dir;
}

// ---- the car pose ---------------------------------------------------------------------------------------------------------
// The vehicle the player is in (CPed+572 & 0x20000000 -> CPed+2688), 0 otherwise.
uint32_t PlayerVehicle(const uint8_t* base, uint32_t ped) {
  if (!ped || !(Load32(base + ped + 572) & 0x20000000u)) return 0;
  const uint32_t veh = Load32(base + ped + 2688);
  return GuestPtr(veh) ? veh : 0;
}
bool ReadMatrix(const uint8_t* base, uint32_t entity, float r[3], float f[3], float u[3], float p[3]) {
  const uint32_t m = Load32(base + entity + 32);
  if (!GuestPtr(m)) return false;
  for (int i = 0; i < 3; ++i) {
    r[i] = LoadF(base + m + 4 * i);
    f[i] = LoadF(base + m + 16 + 4 * i);
    u[i] = LoadF(base + m + 32 + 4 * i);
    p[i] = LoadF(base + m + 48 + 4 * i);
  }
  return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) && std::isfinite(f[0]);
}
// The SET_VEHICLE_QUATERNION path (sub_825965B8, gta4_recomp.41.cpp:33649): copy *(veh+32) to an aligned 64-byte scratch
// matrix, set its rows, vtable[+4](veh, mat, 0, 0) (SetMatrix), sub_8244D3D8(veh). Ours sets the full matrix (rotation and
// position) instead of sub_82860058's quaternion rotation.
bool SetVehicleMatrix(PPCContext& ctx, uint8_t* base, uint32_t veh, const float r[3], const float f[3], const float u[3],
                      const float p[3]) {
  const uint32_t old = Load32(base + veh + 32);
  const uint32_t vtable = Load32(base + veh);
  if (!GuestPtr(old) || !GuestPtr(vtable)) return false;
  const uint32_t fn = Load32(base + vtable + 4);
  if (!GuestPtr(fn)) return false;
  const uint32_t mat = Scratch(ctx, 64);
  std::memcpy(base + mat, base + old, 64);  // keeps the w lanes
  for (int i = 0; i < 3; ++i) {
    StoreF(base + mat + 4 * i, r[i]);
    StoreF(base + mat + 16 + 4 * i, f[i]);
    StoreF(base + mat + 32 + 4 * i, u[i]);
    StoreF(base + mat + 48 + 4 * i, p[i]);
  }
  {
    const PPCContext saved = ctx;
    ctx.r1.u32 = FrameBase(ctx) - 256;
    ctx.r3.u32 = veh;
    ctx.r4.u32 = mat;
    ctx.r5.u32 = 0;
    ctx.r6.u32 = 0;
    REX_CALL_INDIRECT_FUNC(fn);
    ctx = saved;
  }
  GuestCall2(ctx, base, sub_8244D3D8, veh, 0);
  return true;
}
// CPhysical velocity setters (SET_CHAR_VELOCITY 0x825C5CF0 -> sub_825BEA80 -> sub_8247F840: collider vtable+168, getter
// sub_8247F920 reads collider+272); sub_8247F998 is its twin (collider vtable+176, getter sub_8247FA78 reads +288): the
// angular velocity (inferred from the pair, not checked on the headset: off by default, debug.gta4.ghost_angvel 1 turns
// it on; check it first with one diagnostic run - err_ang and jitter with 0 vs 1 - before making it the default).
void SetVelocities(PPCContext& ctx, uint8_t* base, uint32_t veh, const float v[3], const float w[3], bool angular) {
  const uint32_t lin = Scratch(ctx, 128), ang = Scratch(ctx, 144);
  for (int i = 0; i < 3; ++i) {
    StoreF(base + lin + 4 * i, v[i]);
    StoreF(base + ang + 4 * i, w[i]);
  }
  StoreF(base + lin + 12, 0.0f);
  StoreF(base + ang + 12, 0.0f);
  GuestCall2(ctx, base, sub_8247F840, veh, lin);
  if (angular) GuestCall2(ctx, base, sub_8247F998, veh, ang);
}

// ---- replay (game thread) ---------------------------------------------------------------------------------------------------
struct Play {
  PlaySpec spec;
  std::string value;  // the prop value that started it
  int laps = 1, collide = 1, angvel = 0, create = 1, lead_ms = -1;
  int64_t preroll_ns = 15 * kNsPerS;
  std::string arm;
  RecordingPtr rec;  // a reference for the whole start (the shared copy may be replaced by the next start)
  // setup
  int step = 0;
  int64_t step_deadline = 0, preroll_end = 0, next_tick = 0, next_wanted = 0, next_resync = 0, lost_since = 0;
  uint32_t car = 0, created_car = 0, model = 0, weather = ~0u;
  uint32_t player_index = 0;
  // debug.gta4.ghost_clock: the pin read at the start, engaged at the first run start (step 10), then held
  ClockPin pin;
  ClockPinStats pin_stats;
  bool pin_engaged = false;
  int pin_engaged_h = -1, pin_engaged_m = -1;  // the real clock found at the engagement (for the self-contained end line)
  bool pin_engaged_jump = false;               // ... and whether that engagement needed SET_TIME_OF_DAY
};
Play g_play;
std::thread g_loader;

const SRec* WorldAt(const Recording* rec, int64_t t) { return StepAt(rec->s, t); }

void EmitR(int32_t event, int64_t route) {
  RRec r;
  r.t_ns = g_rec.Now();
  r.route_ns = route;
  r.lap = g_lap.load(std::memory_order_relaxed);
  r.run = g_run.load(std::memory_order_relaxed);
  r.event = event;
  r.model = g_play.model;
  g_rec.Emit(r);
}

uint32_t PlayerIndex(PPCContext& ctx, uint8_t* base) {
  const uint32_t id = Native(ctx, base, N_GET_PLAYER_ID);
  return Native(ctx, base, N_CONVERT_INT_TO_PLAYERINDEX, {id});
}
uint32_t CarHandle(PPCContext& ctx, uint8_t* base, uint32_t ped_handle) {
  const uint32_t out = Scratch(ctx, 0);
  Store32(base + out, 0);
  Native(ctx, base, N_GET_CAR_CHAR_IS_USING, {ped_handle, out});
  return Load32(base + out);
}

void ApplyWorld(PPCContext& ctx, uint8_t* base, const SRec* w, bool force_time) {
  if (!w) return;
  if (force_time && w->hour >= 0 && w->minute >= 0) {
    Native(ctx, base, N_SET_TIME_OF_DAY, {uint32_t(w->hour), uint32_t(w->minute)});
  }
  const uint32_t weather = DominantWeather(w->weather_prev, w->weather_next, w->weather_interp);
  if (weather != g_play.weather && weather < 64) {
    Native(ctx, base, N_FORCE_WEATHER_NOW, {weather});
    g_play.weather = weather;
    GLOG("GTA4Ghost weather -> %u (recorded %u/%u blend %.2f)", weather, w->weather_prev, w->weather_next,
         w->weather_interp);
  }
}

// debug.gta4.ghost_clock (design notes 7): hold the REAL clock at the pin. Every game frame of a
// start once engaged (script phase, before the frame's clock tick reads the words): hour, minute, seconds 0 and the
// last-advance word = the timer now, so the tick derives seconds ~0 and never reaches the next minute (one game minute
// = 2000 ms of timer); the override words are not touched. No SET_TIME_OF_DAY here (its time-jump flag every frame).
void HoldPinnedClock(uint8_t* base) {
  g_play.pin_stats.HoldAt(Load32(base + kFrameCount), g_play.pin, int32_t(Load32(base + kHour)),
                          int32_t(Load32(base + kMinute)));  // counted once per game frame
  const ClockWords w = HoldWords(g_play.pin, Load32(base + kClockTimer));
  Store32(base + kHour, uint32_t(w.hour));
  Store32(base + kMinute, uint32_t(w.minute));
  Store32(base + kSecond, uint32_t(w.seconds));
  Store32(base + kClockLast, w.last_tick);
}
// The pin at a run start (step 10): one SET_TIME_OF_DAY when the live clock is > 1 game minute off (the first start;
// the held clock of a later lap / run needs none), then the hold.
void EngagePinnedClock(PPCContext& ctx, uint8_t* base) {
  const int h = int32_t(Load32(base + kHour)), m = int32_t(Load32(base + kMinute));
  const bool jump = PinNeedsJump(g_play.pin, h, m);
  if (jump) {
    Native(ctx, base, N_SET_TIME_OF_DAY, {uint32_t(g_play.pin.hour), uint32_t(g_play.pin.minute)});
    ++g_play.pin_stats.jumps;
  }
  if (!g_play.pin_engaged || jump)
    PINLOG("GTA4Ghost clock pin %02d:%02d %s: real clock was %02d:%02d%s, override words %d:%d (lap %d run %d)",
           g_play.pin.hour, g_play.pin.minute, g_play.pin_engaged ? "re-set" : "engaged", h, m,
           jump ? " -> SET_TIME_OF_DAY" : " (within 1 min: held, no jump)", int32_t(Load32(base + kHourOvr)),
           int32_t(Load32(base + kMinuteOvr)), g_lap.load(), g_run.load());
  if (!g_play.pin_engaged) {
    g_play.pin_engaged_h = h;
    g_play.pin_engaged_m = m;
    g_play.pin_engaged_jump = jump;
  }
  g_play.pin_engaged = true;
  HoldPinnedClock(base);  // a later run start: the frame's hold already counted (HoldAt), the words written again
}
// The pin's counters. The end line (with_engage) is self-contained: it also names the engagement (the real clock found
// then and whether it jumped), because a start log keeps only the last ~30 s and the 'engaged:' line of a long start is
// gone from it (ghost_replay.sh proves the engagement from this line alone).
void LogPinnedClock(const uint8_t* base, const char* what, bool with_engage = false) {
  const ClockPinStats& s = g_play.pin_stats;
  char engage[64] = "";
  if (with_engage) {
    if (g_play.pin_engaged)
      std::snprintf(engage, sizeof(engage), " | engaged at %02d:%02d (jump %d)", g_play.pin_engaged_h,
                    g_play.pin_engaged_m, g_play.pin_engaged_jump ? 1 : 0);
    else
      std::snprintf(engage, sizeof(engage), " | never engaged");
  }
  PINLOG("GTA4Ghost clock pin %02d:%02d %s: held %llu frames (drifted %llu, max %d min), jumps %d | live %02d:%02d:%02d "
         "override %d:%d | lap %d run %d%s",
         g_play.pin.hour, g_play.pin.minute, what, (unsigned long long)s.held, (unsigned long long)s.drifted,
         s.max_drift, s.jumps, int32_t(Load32(base + kHour)), int32_t(Load32(base + kMinute)),
         int32_t(Load32(base + kSecond)), int32_t(Load32(base + kHourOvr)), int32_t(Load32(base + kMinuteOvr)),
         g_lap.load(), g_run.load(), engage);
}

// A car handle that still names a live vehicle. The car natives (FREEZE_CAR_POSITION sub_82599E20 & co.) resolve the
// handle without a null check (a stale generation gives r3 = 0, then lwz 4836(r3)): a created car cleaned up by another
// script, or one that blew up and vanished, must not reach them.
bool CarExists(PPCContext& ctx, uint8_t* base, uint32_t car) {
  return car && (Native(ctx, base, N_DOES_VEHICLE_EXIST, {car}) & 0xFF) != 0;
}

// <files>/ghost/play_state.txt: how the last start ended, for ghost_replay.sh (one small write when a start ends).
void WritePlayState(const char* state, const std::string& value, const char* why) {
  const std::string path = GhostDir() + "/play_state.txt";
  if (FILE* f = std::fopen(path.c_str(), "w")) {
    std::fprintf(f, "%s %s: %s\n", state, value.c_str(), why);
    std::fclose(f);
  }
}

void FinishPlay(PPCContext& ctx, uint8_t* base, const char* why, bool abort) {
  const int phase = g_phase.load(std::memory_order_relaxed);
  if (phase == kIdle) return;
  if (CarExists(ctx, base, g_play.car)) {
    Native(ctx, base, N_FREEZE_CAR_POSITION, {g_play.car, 0});
    Native(ctx, base, N_SET_CAR_CAN_BE_DAMAGED, {g_play.car, 1});
    Native(ctx, base, N_SET_CAR_PROOFS, {g_play.car, 0, 0, 0, 0, 0});
    if (!g_play.collide) Native(ctx, base, N_SET_CAR_COLLISION, {g_play.car, 1});
  } else if (g_play.car) {
    GLOG("GTA4Ghost car handle %u no longer exists: its flags are not restored", g_play.car);
  }
  if (CarExists(ctx, base, g_play.created_car)) {  // the game may clean it up once the player leaves it
    const uint32_t slot = Scratch(ctx, 0);
    Store32(base + slot, g_play.created_car);
    Native(ctx, base, N_MARK_CAR_AS_NO_LONGER_NEEDED, {slot});
  }
  if (g_play.weather != ~0u && quest_xr::menu::Setting("weather", -1) < 0) Native(ctx, base, N_RELEASE_WEATHER);
  EmitR(abort ? kRAbort : kRReplayEnd, -1);
  g_phase.store(kIdle, std::memory_order_release);
  g_play_veh.store(0, std::memory_order_relaxed);
  const uint64_t frames = g_run_frames.load(), applies = g_applies.load();
  GLOG("GTA4Ghost replay %s: %s (laps %d, applies %llu / run camera frames %llu = %.1f %%)", abort ? "ABORTED" : "done",
       why, g_lap.load(), (unsigned long long)applies, (unsigned long long)frames,
       frames ? 100.0 * double(applies) / double(frames) : 0.0);
  if (g_play.pin.on) LogPinnedClock(base, abort ? "end (ABORTED)" : "end", true);  // before play_state.txt: in the log
  g_rec.Stop();
  WritePlayState(abort ? "ABORTED" : "done", g_play.value, why);
  g_play.rec.reset();
  SyncHooks();
}

void StartPlayRecorder() {
  char extra[512];
  std::snprintf(extra, sizeof(extra), "play.source=%s\nplay.spec=%s\nplay.laps=%d\nplay.arm=%s\nplay.runs=%zu\n",
                g_play.spec.path.c_str(), g_play.value.c_str(), g_play.laps, g_play.arm.c_str(),
                g_play.rec ? g_play.rec->runs.size() : size_t(0));
  std::string extra_runs;
  if (g_play.pin.on) {  // the pin as parsed; prop.debug.gta4.ghost_clock above is the raw value
    char line[64];
    std::snprintf(line, sizeof(line), "play.clock_pin=%02d:%02d\n", g_play.pin.hour, g_play.pin.minute);
    extra_runs += line;
  }
  if (g_play.rec)
    for (size_t i = 0; i < g_play.rec->runs.size(); ++i) {
      char line[128];
      std::snprintf(line, sizeof(line), "play.run%zu=%lld,%lld,%08X\n", i, (long long)g_play.rec->runs[i].start,
                    (long long)g_play.rec->runs[i].end, g_play.rec->runs[i].model);
      extra_runs += line;
    }
  const std::string name =
      GhostDir() + "/play_" + Stamp() + (g_play.arm.empty() ? std::string() : "_" + g_play.arm) + ".gh";
  g_rec.Start(name, HeaderText("play", std::string(extra) + extra_runs), "play");
}

// One state-machine step (setup / preroll at 20 Hz; the run apply every frame).
void StepPlay(PPCContext& ctx, uint8_t* base, int64_t now) {
  const int phase = g_phase.load(std::memory_order_relaxed);
  if (phase == kLoading) {
    const int st = g_load_state.load(std::memory_order_acquire);
    if (st == 1) return;
    if (g_loader.joinable()) g_loader.join();
    RecordingPtr rec = PlayRec();
    if (st != 2 || !rec || rec->runs.empty() || rec->car.size() < 2) {
      const char* why = st != 2 || !rec ? "cannot read the recording" : "no drive run in it";
      GLOG("GTA4Ghost replay not started: %s", why);
      WritePlayState("not_started", g_play.value, why);
      g_phase.store(kIdle, std::memory_order_release);
      SyncHooks();
      return;
    }
    g_play.rec = rec;
    g_lap.store(0);
    g_run.store(0);
    g_applies.store(0);
    g_run_frames.store(0);
    StartPlayRecorder();
    g_play.step = 0;
    g_phase.store(kSetup, std::memory_order_release);
    return;
  }
  const Recording* rec = g_play.rec.get();  // g_play.rec keeps it alive for this start
  if (!rec) return;
  const Run& run = rec->runs[size_t(g_run.load()) % rec->runs.size()];
  const uint32_t ped_handle = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
  const uint32_t ped = gta4_quest_vr::PedPointer(base, ped_handle);
  if (g_play.pin_engaged) HoldPinnedClock(base);  // (debug.gta4.ghost_clock) every game frame of setup / preroll / run
  if (phase == kRun) {
    const int64_t route = g_rec_start.load(std::memory_order_relaxed) + (now - g_t0.load(std::memory_order_relaxed));
    if (route >= g_rec_end.load(std::memory_order_relaxed)) {
      EmitR(kRRunEnd, route);
      int next = g_run.load() + 1;
      if (size_t(next) >= rec->runs.size()) {
        EmitR(kRLapEnd, route);
        next = 0;
        const int lap = g_lap.load() + 1;
        g_lap.store(lap);
        if (lap >= g_play.laps) {
          FinishPlay(ctx, base, "all laps", false);
          return;
        }
      }
      g_run.store(next);
      g_play.step = 0;
      g_phase.store(kSetup, std::memory_order_release);
      return;
    }
    const uint32_t veh = PlayerVehicle(base, ped);
    if (veh != g_play_veh.load(std::memory_order_relaxed)) {
      if (!g_play.lost_since) g_play.lost_since = now;
      if (now - g_play.lost_since > 2 * kNsPerS) FinishPlay(ctx, base, "the player left the ghost car", true);
      return;
    }
    g_play.lost_since = 0;
    if (g_cfg_apply_at.load(std::memory_order_relaxed) == 0) {
      const int64_t lead = g_play.lead_ms >= 0 ? int64_t(g_play.lead_ms) * 1000000
                                               : g_frame_period.load(std::memory_order_relaxed);
      const PoseSample s = rec->car.Sample(ApplyTime(route, lead, g_rec_start.load(std::memory_order_relaxed)));
      float r[3], f[3], u[3];
      BasisFromQuat(s.q, r, f, u);
      if (SetVehicleMatrix(ctx, base, veh, r, f, u, s.p)) {
        SetVelocities(ctx, base, veh, s.v, s.w, g_cfg_angvel.load(std::memory_order_relaxed) != 0);
        g_applied.store(true, std::memory_order_relaxed);
        g_applies.fetch_add(1, std::memory_order_relaxed);
      }
    }
    if (now >= g_play.next_tick) {  // 20 Hz: wanted level, clock and weather
      g_play.next_tick = now + 50000000;
      if (now >= g_play.next_wanted) {
        Native(ctx, base, N_CLEAR_WANTED_LEVEL, {g_play.player_index});
        g_play.next_wanted = now + 500000000;
      }
      const SRec* w = WorldAt(rec, route);
      if (g_play.pin.on) {  // (debug.gta4.ghost_clock) the held pin, not the S record's time; weather as recorded
        if (now >= g_play.next_resync) {
          g_play.next_resync = now + 10 * kNsPerS;
          LogPinnedClock(base, "run");
        }
        ApplyWorld(ctx, base, w, false);
        return;
      }
      bool resync = false;
      if (w && now >= g_play.next_resync) {
        g_play.next_resync = now + 10 * kNsPerS;
        const int h = int32_t(Load32(base + kHour)), m = int32_t(Load32(base + kMinute));
        resync = NeedTimeResync(w->hour, w->minute, h, m);
        if (resync) GLOG("GTA4Ghost clock resync %02d:%02d -> %02d:%02d", h, m, w->hour, w->minute);
      }
      ApplyWorld(ctx, base, w, resync);
    }
    return;
  }
  if (now < g_play.next_tick) return;
  g_play.next_tick = now + 50000000;  // setup and preroll: 20 Hz
  const int64_t route0 = run.start;
  if (phase == kSetup) {
    g_rec_start.store(route0, std::memory_order_relaxed);
    g_rec_end.store(run.end, std::memory_order_relaxed);
    g_play.model = run.model;
    if (!ped) {
      if (g_play.step == 0) g_play.step_deadline = now + 30 * kNsPerS;
      g_play.step = std::max(g_play.step, 1);
      if (now > g_play.step_deadline) FinishPlay(ctx, base, "no player ped", true);
      return;
    }
    const PoseSample start = rec->car.Sample(route0);
    const bool driving = gta4_quest_vr::g_is_driver.load(std::memory_order_relaxed) && PlayerVehicle(base, ped);
    const bool same_model = gta4_quest_vr::g_vehicle_model.load(std::memory_order_relaxed) == run.model;
    if (g_play.step <= 1) {
      g_play.player_index = PlayerIndex(ctx, base);
      if (quest_xr::menu::Setting("force_hour", -1) >= 0 || !Prop("debug.gta4.force_hour").empty())
        GLOG("GTA4Ghost WARNING: force_hour is set (menu %d, prop '%s'): the timecycle will not follow the clock",
             quest_xr::menu::Setting("force_hour", -1), Prop("debug.gta4.force_hour").c_str());
      if (quest_xr::menu::Setting("weather", -1) >= 0)
        GLOG("GTA4Ghost WARNING: menu WEATHER is forced (%d): set it to GAME", quest_xr::menu::Setting("weather", -1));
      if (driving && same_model) {
        g_play.step = 10;
      } else if (!g_play.create) {
        FinishPlay(ctx, base, "the player does not drive the recorded model (ghost_create 0)", true);
        return;
      } else {
        Native(ctx, base, N_REQUEST_MODEL, {run.model});
        g_play.step = 2;
        g_play.step_deadline = now + 15 * kNsPerS;
        GLOG("GTA4Ghost requesting model %08X (driving %d, model now %08X)", run.model, int(driving),
             gta4_quest_vr::g_vehicle_model.load());
      }
    }
    if (g_play.step == 2) {
      if (Native(ctx, base, N_HAS_MODEL_LOADED, {run.model}) & 0xFF) {
        const uint32_t out = Scratch(ctx, 0);
        Store32(base + out, 0);
        Native(ctx, base, N_CREATE_CAR,
               {run.model, Bits(start.p[0]), Bits(start.p[1]), Bits(start.p[2] + 0.5f), out, 1});
        const uint32_t car = Load32(base + out);
        if (!car) {
          FinishPlay(ctx, base, "CREATE_CAR failed", true);
          return;
        }
        Native(ctx, base, N_WARP_CHAR_INTO_CAR, {ped_handle, car});
        g_play.created_car = car;
        g_play.step = 3;
        g_play.step_deadline = now + 5 * kNsPerS;
        GLOG("GTA4Ghost created car %u model %08X, warped the player in", car, run.model);
      } else if (now > g_play.step_deadline) {
        FinishPlay(ctx, base, "model did not load", true);
      }
      return;
    }
    if (g_play.step == 3) {
      if (driving && same_model) g_play.step = 10;
      else if (now > g_play.step_deadline) FinishPlay(ctx, base, "the player is not in the created car", true);
      if (g_play.step != 10) return;
    }
    if (g_play.step == 10) {  // teleport to the run start, freeze, load the scene, then preroll
      const uint32_t car = CarHandle(ctx, base, ped_handle);
      const uint32_t veh = PlayerVehicle(base, ped);
      if (!car || !veh) {
        FinishPlay(ctx, base, "no car handle", true);
        return;
      }
      g_play.car = car;
      g_play_veh.store(veh, std::memory_order_relaxed);
      float r[3], f[3], u[3];
      BasisFromQuat(start.q, r, f, u);
      Native(ctx, base, N_SET_CAR_COORDINATES, {car, Bits(start.p[0]), Bits(start.p[1]), Bits(start.p[2])});
      SetVehicleMatrix(ctx, base, veh, r, f, u, start.p);
      Native(ctx, base, N_FREEZE_CAR_POSITION, {car, 1});
      Native(ctx, base, N_SET_CAR_CAN_BE_DAMAGED, {car, 0});
      Native(ctx, base, N_SET_CAR_PROOFS, {car, 1, 1, 1, 1, 1});
      if (!g_play.collide) Native(ctx, base, N_SET_CAR_COLLISION, {car, 0});
      Native(ctx, base, N_LOAD_SCENE, {Bits(start.p[0]), Bits(start.p[1]), Bits(start.p[2])});  // blocking, here only
      g_play.weather = ~0u;
      ApplyWorld(ctx, base, WorldAt(rec, route0), !g_play.pin.on);
      if (g_play.pin.on) EngagePinnedClock(ctx, base);  // (debug.gta4.ghost_clock) instead of the recorded time
      g_play.preroll_end = SteadyNs() + g_play.preroll_ns;
      g_phase.store(kPreroll, std::memory_order_release);
      EmitR(kRPrerollStart, route0);
      GLOG("GTA4Ghost lap %d run %d: preroll at %.1f %.1f %.1f (route %.1f..%.1f s, model %08X)", g_lap.load(),
           g_run.load(), start.p[0], start.p[1], start.p[2], run.start * 1e-9, run.end * 1e-9, run.model);
    }
    return;
  }
  if (phase == kPreroll) {
    const uint32_t veh = PlayerVehicle(base, ped);
    if (!veh) {
      FinishPlay(ctx, base, "the player left the car in the preroll", true);
      return;
    }
    g_play_veh.store(veh, std::memory_order_relaxed);
    const PoseSample start = rec->car.Sample(route0);
    float r[3], f[3], u[3];
    BasisFromQuat(start.q, r, f, u);
    SetVehicleMatrix(ctx, base, veh, r, f, u, start.p);
    if (now >= g_play.preroll_end) {
      if (CarExists(ctx, base, g_play.car)) Native(ctx, base, N_FREEZE_CAR_POSITION, {g_play.car, 0});
      ApplyWorld(ctx, base, WorldAt(rec, route0), !g_play.pin.on);  // (a pin is held every frame: no time set here)
      g_play.next_resync = now + 10 * kNsPerS;
      g_play.next_wanted = 0;
      g_play.lost_since = 0;
      g_t0.store(now, std::memory_order_relaxed);
      g_phase.store(kRun, std::memory_order_release);
      EmitR(kRRunStart, route0);
      GLOG("GTA4Ghost lap %d run %d: GO (route %.1f s)", g_lap.load(), g_run.load(), route0 * 1e-9);
    }
  }
}

// Props, once a second (game thread).
void PollProps(PPCContext& ctx, uint8_t* base, int64_t now) {
  static int64_t next = 0;
  if (now < next) return;
  next = now + kNsPerS;
  g_cfg_pad.store(std::clamp(PropInt("debug.gta4.ghost_pad", 1), 0, 2), std::memory_order_relaxed);
  g_cfg_head.store(PropInt("debug.gta4.ghost_head", 1) != 0, std::memory_order_relaxed);
  g_cfg_apply_at.store(PropInt("debug.gta4.ghost_apply_at", 0) == 1, std::memory_order_relaxed);
  // replay
  static std::string last_play;
  const std::string play = Prop("debug.gta4.ghost_play");
  if (play != last_play) {
    last_play = play;
    if (g_phase.load() != kIdle) FinishPlay(ctx, base, "debug.gta4.ghost_play changed", true);
    PlaySpec spec;
    // debug.gta4.ghost_clock, read with the start: a bad value or a pin with force_hour refuses the start
    ClockPin pin;
    const char* pin_refusal = nullptr;
    std::string pin_text;
    if (!play.empty()) {
      pin_text = Prop("debug.gta4.ghost_clock");
      const bool pin_ok = ParseClockPin(pin_text, &pin);
      const bool force_hour_set =
          quest_xr::menu::Setting("force_hour", -1) >= 0 || !Prop("debug.gta4.force_hour").empty();
      pin_refusal = ClockPinRefusal(pin_ok, pin, force_hour_set);
    }
    if (pin_refusal) {
      GLOG("GTA4Ghost replay not started: %s (ghost_clock '%s', force_hour prop '%s' menu %d)", pin_refusal,
           pin_text.c_str(), Prop("debug.gta4.force_hour").c_str(), quest_xr::menu::Setting("force_hour", -1));
      WritePlayState("not_started", play, pin_refusal);
    } else if (!play.empty() && ParsePlaySpec(play, &spec) && g_load_state.load() != 1) {
      if (g_rec.Active()) {
        GLOG("GTA4Ghost stopping the recording for the replay");
        g_rec.Stop();
      }
      g_play = Play();
      g_play.spec = spec;
      g_play.value = play;
      g_play.laps = std::max(1, PropInt("debug.gta4.ghost_laps", 1));
      g_play.collide = PropInt("debug.gta4.ghost_collide", 1);
      g_play.angvel = PropInt("debug.gta4.ghost_angvel", 0);
      g_cfg_angvel.store(g_play.angvel != 0, std::memory_order_relaxed);
      g_play.create = PropInt("debug.gta4.ghost_create", 1);
      g_play.lead_ms = PropInt("debug.gta4.ghost_lead_ms", 0);  // 0 (was -1 = one frame): the car path error 0.47 -> 0.009 m
      g_play.preroll_ns = int64_t(std::clamp(PropInt("debug.gta4.ghost_preroll_s", 15), 1, 120)) * kNsPerS;
      g_play.arm = Prop("debug.gta4.ghost_arm");
      for (char& c : g_play.arm)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_') c = '_';
      g_play.pin = pin;
      if (pin.on)
        PINLOG("GTA4Ghost clock pin %02d:%02d requested: the real clock is held from the first run start on (recorded "
               "S time not applied; weather as recorded)",
               pin.hour, pin.minute);
      if (g_loader.joinable()) g_loader.join();
      g_load_state.store(1, std::memory_order_release);
      g_phase.store(kLoading, std::memory_order_release);
      GLOG("GTA4Ghost replay requested: %s (laps %d pad %d head %d collide %d angvel %d apply_at %d lead %d ms "
           "preroll %lld s arm '%s')",
           play.c_str(), g_play.laps, g_cfg_pad.load(), g_cfg_head.load(), g_play.collide, g_play.angvel,
           g_cfg_apply_at.load(), g_play.lead_ms, (long long)(g_play.preroll_ns / kNsPerS), g_play.arm.c_str());
      g_loader = std::thread([spec] {
        const std::string key = RecordingKey(spec);
        RecordingPtr old;  // released outside the lock; nothing reads it while loading (RouteNow is -1 in kLoading)
        {
          std::lock_guard<std::mutex> lock(g_play_rec_mutex);
          if (!key.empty() && key == g_play_rec_key && g_play_rec_ptr) {
            GLOG("GTA4Ghost reusing the loaded recording %s (same size / mtime / span)", spec.path.c_str());
            g_load_state.store(2, std::memory_order_release);
            return;
          }
          old = std::move(g_play_rec_ptr);  // never two copies, never an older recording under a new request
          g_play_rec_ptr.reset();
          g_play_rec_key.clear();
        }
        old.reset();
        std::unique_ptr<Recording> rec = LoadRecording(spec);
        if (!rec) {
          GLOG("GTA4Ghost cannot load %s", spec.path.c_str());
          g_load_state.store(3, std::memory_order_release);
          return;
        }
        {
          std::lock_guard<std::mutex> lock(g_play_rec_mutex);
          g_play_rec_ptr = RecordingPtr(std::move(rec));
          g_play_rec_key = key;
        }
        g_load_state.store(2, std::memory_order_release);
      });
      SyncHooks();
    } else if (!play.empty() && g_load_state.load() == 1) {
      GLOG("GTA4Ghost a recording is still loading: '%s' ignored (set it again with a new #nonce)", play.c_str());
      WritePlayState("not_started", play, "a recording is still loading");
    } else if (!play.empty()) {
      GLOG("GTA4Ghost bad debug.gta4.ghost_play '%s' (path[:start_s,end_s][#nonce])", play.c_str());
      WritePlayState("not_started", play, "bad debug.gta4.ghost_play");
    }
  }
  // recording (not while a replay runs: the replay records itself)
  const bool want_rec = PropInt("debug.gta4.ghost_rec", 0) == 1;
  if (g_phase.load() == kIdle) {
    if (want_rec && !g_rec.Active()) {
      g_rec.Start(GhostDir() + "/rec_" + Stamp() + ".gh", HeaderText("rec", ""), "rec");
    } else if (!want_rec && g_rec.Active()) {
      g_rec.Stop();
    }
  }
  SyncHooks();
}

}  // namespace

// IS_PLAYER_PLAYING post-hook (gta4_vr_cheats.cpp sub_825B4CF0), every call; the first call of each game frame works.
void Gta4VrGhostScript(PPCContext& ctx, uint8_t* base) {
  static uint32_t last_frame = ~0u;
  const uint32_t frame = Load32(base + kFrameCount);
  if (frame == last_frame) return;
  last_frame = frame;
  const int64_t now = SteadyNs();
  PollProps(ctx, base, now);
  if (g_phase.load(std::memory_order_relaxed) != kIdle) StepPlay(ctx, base, now);
  if (!g_rec.Active()) return;
  static int64_t next_s = 0;
  if (now < next_s) return;
  next_s = now + 100000000;  // S at 10 Hz
  SRec s;
  s.t_ns = g_rec.Now();
  s.hour = int32_t(Load32(base + kHour));
  s.minute = int32_t(Load32(base + kMinute));
  s.ovr_hour = int32_t(Load32(base + kHourOvr));
  s.ovr_minute = int32_t(Load32(base + kMinuteOvr));
  s.weather_prev = Load32(base + kWeatherPrev);
  s.weather_next = Load32(base + kWeatherNext);
  s.weather_interp = LoadF(base + kWeatherInterp);
  s.model = gta4_quest_vr::g_vehicle_model.load(std::memory_order_relaxed);
  const uint32_t ped_handle = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
  if (ped_handle && PlayerVehicle(base, gta4_quest_vr::PedPointer(base, ped_handle))) {
    s.car = CarHandle(ctx, base, ped_handle);
    if (s.car) {
      const uint32_t out = Scratch(ctx, 8);
      StoreF(base + out, -1.0f);
      Native(ctx, base, N_GET_CAR_SPEED, {s.car, out});
      s.speed = LoadF(base + out);
    }
  }
  g_rec.Emit(s);
}

// Camera hook (gta4_vr_camera.cpp sub_8223C288), every screen-camera frame, with the head pose this frame took.
void Gta4VrGhostCamera(PPCContext& ctx, uint8_t* base, const quest_xr::HeadPose& head) {
  const int64_t now = SteadyNs();
  {  // camera frame period EMA (the default script-phase lead)
    static int64_t last = 0;
    if (last) {
      const int64_t dt = now - last;
      if (dt > 5000000 && dt < 200000000) {
        const int64_t p = g_frame_period.load(std::memory_order_relaxed);
        g_frame_period.store(p + (dt - p) / 8, std::memory_order_relaxed);
      }
    }
    last = now;
  }
  const int phase = g_phase.load(std::memory_order_acquire);
  if (phase == kIdle && !g_rec.Active()) return;
  const RecordingPtr rec = phase == kRun ? PlayRec() : nullptr;
  const uint32_t ped_handle = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
  const uint32_t ped = gta4_quest_vr::PedPointer(base, ped_handle);
  const uint32_t veh = PlayerVehicle(base, ped);
  const int64_t route = RouteNow(now);
  if (phase == kRun && rec) {
    g_run_frames.fetch_add(1, std::memory_order_relaxed);
    // fallback apply point (debug.gta4.ghost_apply_at 1): after physics, exactly the route pose for this frame
    if (g_cfg_apply_at.load(std::memory_order_relaxed) == 1 && veh && veh == g_play_veh.load(std::memory_order_relaxed)) {
      const PoseSample s = rec->car.Sample(route);
      float r[3], f[3], u[3];
      BasisFromQuat(s.q, r, f, u);
      if (SetVehicleMatrix(ctx, base, veh, r, f, u, s.p)) {
        SetVelocities(ctx, base, veh, s.v, s.w, g_cfg_angvel.load(std::memory_order_relaxed) != 0);
        g_applied.store(true, std::memory_order_relaxed);
        g_applies.fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
  if (!g_rec.Active()) return;
  TRec t;
  t.t_ns = g_rec.Now();
  t.frame = Load32(base + kFrameCount);
  t.game_timer = Load32(base + kGameTimer);
  uint32_t flags = 0;
  if (ped) {
    flags |= kTPed;
    float r[3], f[3], u[3], p[3];
    if (ReadMatrix(base, ped, r, f, u, p)) {
      std::memcpy(t.ped_pos, p, 12);
      std::memcpy(t.ped_fwd, f, 12);
    }
  }
  if (veh) {
    flags |= kTInVehicle;
    t.veh = veh;
    t.model = gta4_quest_vr::g_vehicle_model.load(std::memory_order_relaxed);
    t.kind = gta4_quest_vr::g_vehicle_kind.load(std::memory_order_relaxed);
    ReadMatrix(base, veh, t.veh_r, t.veh_f, t.veh_u, t.veh_p);
    if (gta4_quest_vr::g_is_driver.load(std::memory_order_relaxed)) flags |= kTDriver;
  }
  if (gta4_quest_vr::g_first_person.load(std::memory_order_relaxed)) flags |= kTFirstPerson;
  if (gta4_quest_vr::g_player_control.load(std::memory_order_relaxed)) flags |= kTControl;
  if (gta4_quest_vr::g_on_foot.load(std::memory_order_relaxed)) flags |= kTOnFoot;
  if (quest_xr::menu::Visible()) flags |= kTMenu;
  if (head.session_state == 4) flags |= kTSessionVisible;
  if (g_applied.exchange(false, std::memory_order_relaxed)) flags |= kTApplied;
  t.head_serial = head.serial;
  std::memcpy(t.head_q, head.orientation, 16);
  std::memcpy(t.head_p, head.position, 12);
  t.eye_shift = head.eye_shift;
  if (phase == kSetup || phase == kPreroll) flags |= kTPreroll;
  if (phase == kRun && rec && route >= 0) {
    flags |= kTReplay;
    t.route_ns = route;
    if (g_cfg_head.load(std::memory_order_relaxed)) flags |= kTHeadGhost;
    if (veh) {
      const PoseSample s = rec->car.Sample(route);
      t.err_pos = Dist3(t.veh_p, s.p);
      t.err_ang = QAngleDeg(QuatFromBasis(t.veh_r, t.veh_f, t.veh_u), s.q);
    }
    const PoseSample hs = rec->head_cam.Sample(route);
    if (hs.valid) t.err_head = QAngleDeg(QFrom(t.head_q), hs.q);
  }
  t.flags = flags;
  g_rec.Emit(t);
}
