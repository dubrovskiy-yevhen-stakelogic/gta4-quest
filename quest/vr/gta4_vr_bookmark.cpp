// VR BOOKMARKS. A record of the current coordinates from the VR menu, as in RDR1 VR: I find a heavy scene I'll make
// that record and you can then compare it yourself." RDR1 original: native/src/stereo/Teleport.h (GRAPHICS > TELEPORT:
// SAVE SPOT / SPOT k, <files>/rdrvr/teleport-spots.txt, debug.rdrvr.teleport <n>[:tag] | x,y,z[,h],
// debug.rdrvr.teleport. save, the first value after start = a baseline, tp03 closed-loop view restore).
//
//   VR menu CHEATS > SAVE POSITION (A)      -> one line appended to <files>/bookmarks.txt, "POSITION N SAVED"
//   VR menu CHEATS > GO TO POSITION (LAST / the 10 newest numbers, A) -> teleport + heading + clock + weather (+ the car
//                                              when the record was in one; the game camera behind the player), once
//   setprop debug.gta4.bookmark_save <any new value>          save (label PROP-...)
//   setprop debug.gta4.bookmark_goto N[:tag] | LAST[:tag]     restore N once per new value, then HOLD it while the prop
//                                              keeps that value: the rendered view direction (closed loop on the camera,
//                                              gta4_vr_bookmark_logic.h ViewHold), the game clock (the real clock words
//                                              every tick, as the ghost's pin), the weather, the car frozen
//   setprop debug.gta4.bookmark_goto @x,y,z[,h][,foot][:tag]  coordinates (moves the player's vehicle unless ",foot")
//   setprop debug.gta4.bookmark_goto 0                        release the hold
//   debug.gta4.bookmark_view 0 / debug.gta4.bookmark_hold 0   no view hold / no clock-weather-freeze hold (default 1)
// The value of a prop seen at the first poll after the start is only a baseline (RDR1): set it after the start.
// Result: <files>/bookmark_state.txt (one line, rewritten) and logcat tag GTA4Bookmark.
//
// Where it runs: the cheats tick (gta4_vr_cheats.cpp Tick, IS_PLAYER_PLAYING post-hook, game thread, 20 Hz) for the
// script natives; the camera hook (gta4_vr_camera.cpp sub_8223C288) for the view publish / hold.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <initializer_list>
#include <string>
#include <vector>

#include <android/log.h>
#include <sys/stat.h>
#include <sys/system_properties.h>

#include "gta4_init.h"
#include "gta4_vr_bookmark_logic.h"
#include "gta4_vr_places.h"  // TELEPORT to known places
#include "gta4_vr_player.h"
#include "quest_menu.h"
#include "quest_taa_menu.h"  // TAA LITE2: the taa2 row index -> the legacy "taa" bookmark field

namespace {

namespace bm = gta4_bookmark;
#define BLOG(...) __android_log_print(ANDROID_LOG_WARN, "GTA4Bookmark", __VA_ARGS__)

using GuestFn = void (*)(PPCContext&, uint8_t*);
uint32_t Load32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
void Store32(uint8_t* p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
uint32_t Bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
float LoadF(const uint8_t* p) {
  const uint32_t u = Load32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
// The native call frame of gta4_vr_cheats.cpp (guest scratch below the hook's r1).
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

// Natives (TU8 handler addresses; argument layouts read from the handlers in the generated code).
#define N_GET_CHAR_COORDINATES sub_825CDA98            // (ped, &x, &y, &z): the vehicle's position in a vehicle
#define N_GET_CHAR_HEADING sub_825CDB10                // (ped, &deg)
#define N_SET_CHAR_COORDINATES_NO_OFFSET sub_825C6330  // (ped, x, y, z): the matrix position as GET returns it
#define N_SET_CHAR_HEADING sub_825C2FF0                // (ped, deg)
#define N_IS_CHAR_IN_ANY_CAR sub_825C2528
#define N_GET_CAR_CHAR_IS_USING sub_825CE2C0           // (ped, &car)
#define N_GET_CAR_COORDINATES sub_8259EEB8             // (car, &x, &y, &z)
#define N_GET_CAR_HEADING sub_8259EF60                 // (car, &deg)
#define N_SET_CAR_COORDINATES sub_825988C8             // (car, x, y, z)
#define N_SET_CAR_HEADING sub_82598BF8                 // (car, deg)
#define N_SET_CAR_ON_GROUND_PROPERLY sub_82598C08      // (car)
#define N_GET_CAR_MODEL sub_8259F4A8                   // (car, &model)
#define N_GET_CAR_SPEED sub_8259F100                   // (car, &m/s)
#define N_GET_DRIVER_OF_CAR sub_8259F4B8               // (car, &ped)
#define N_REQUEST_MODEL sub_82586A30
#define N_HAS_MODEL_LOADED sub_82586AA0
#define N_CREATE_CAR sub_8259EE78                      // (model, x, y, z, &car, 1) as gta4_vr_ghost.cpp
#define N_WARP_CHAR_INTO_CAR sub_825C3848              // (ped, car)
#define N_WARP_CHAR_FROM_CAR_TO_COORD sub_825C37E8     // (ped, x, y, z)
#define N_MARK_CAR_AS_NO_LONGER_NEEDED sub_8259EF70    // (&car)
#define N_FREEZE_CAR_POSITION sub_82599E20             // (car, bool)
#define N_DOES_VEHICLE_EXIST sub_82599FE0              // (car)
#define N_REQUEST_COLLISION_AT_POSN sub_82586CA8       // (x, y, z)
#define N_LOAD_SCENE sub_825869A0                      // (x, y, z), blocking
#define N_SET_CAM_BEHIND_PED sub_825E1148              // (ped)
#define N_GET_INTERIOR_FROM_CHAR sub_825CE578          // (ped, &interior)
#define N_GET_KEY_FOR_CHAR_IN_ROOM sub_825CE568        // (ped, &room key)
#define N_SET_ROOM_FOR_CHAR_BY_KEY sub_825C70E8        // (ped, room key)
#define N_GET_CURRENT_WEATHER sub_825D5048             // (&weather): the dominant one of the blend
#define N_FORCE_WEATHER_NOW sub_825D3A98
#define N_RELEASE_WEATHER sub_825D3208
#define N_SET_TIME_OF_DAY sub_8257E6F0                 // (hour, minute) on the real clock
// TELEPORT places: the map ground (as gta4_vr_hands.cpp / holsters), the water surface (handler sub_82574C40: args 0..2
// = x y z floats, arg 3 = the out pointer, result = the bool), the interior left behind (handler sub_825C7130: arg 0 =
// the ped)
#define N_GET_GROUND_Z_FOR_3D_COORD sub_825D51D0       // (x, y, z, float* z) -> bool
#define N_GET_WATER_HEIGHT sub_82574C40                // (x, y, z, float* h) -> bool
#define N_CLEAR_ROOM_FOR_CHAR sub_825C7130             // (ped)

// Globals (gta4_vr_ghost.cpp): frame / timer, the real clock (value + override), the weather blend, the clock tick words.
constexpr uint32_t kFrameCount = 0x82C6C2B8u, kGameTimer = 0x82C6C2A4u;
constexpr uint32_t kHour = 0x82DF3924u, kHourOvr = 0x82DF3928u, kMinute = 0x82DF391Cu, kMinuteOvr = 0x82DF3920u;
constexpr uint32_t kWeatherPrev = 0x82FEFD6Cu, kWeatherNext = 0x82FEFD68u, kWeatherInterp = 0x82FEFD58u;
constexpr uint32_t kSecond = 0x82DF3918u, kClockLast = 0x82DF3910u, kClockTimer = 0x82C6C2BCu;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
std::string Prop(const char* name) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? std::string(text) : std::string();
}
std::string FilesDir() {
  if (const char* home = std::getenv("HOME"); home && *home) return home;
  return "/sdcard/Android/data/io.github.gta4.quest/files";
}
std::string ReadText(const std::string& path, size_t limit = 1 << 20) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return {};
  std::string s(limit, '\0');
  s.resize(std::fread(s.data(), 1, limit, f));
  std::fclose(f);
  return s;
}
std::string Stamp() {
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
  localtime_r(&now, &tm);
  char text[32];
  std::strftime(text, sizeof(text), "%Y%m%d_%H%M%S", &tm);
  return text;
}
std::string Fmt(const char* f, double v) {
  char t[48];
  std::snprintf(t, sizeof(t), f, v);
  return t;
}
std::string FileId(const std::string& path) {  // "<fnv32 hex>:<lines>" or "-"
  const std::string t = ReadText(path);
  if (t.empty()) return "-";
  int lines = 0;
  for (char c : t) lines += c == '\n';
  char s[32];
  std::snprintf(s, sizeof(s), "%08x:%d", bm::Fnv1a(t), lines);
  return s;
}
// The running library: "<size>@<mtime>" of the libmain.so (or base.apk) mapped into this process.
std::string LibraryId() {
  static std::string cached;
  if (!cached.empty()) return cached;
  FILE* f = std::fopen("/proc/self/maps", "r");
  std::string path;
  if (f) {
    char line[1024];
    while (std::fgets(line, sizeof(line), f)) {
      const char* p = std::strchr(line, '/');
      if (!p) continue;
      if (std::strstr(p, "libmain.so") || (path.empty() && std::strstr(p, "base.apk"))) {
        path = p;
        while (!path.empty() && (path.back() == '\n' || path.back() == ' ')) path.pop_back();
        if (path.find("libmain.so") != std::string::npos) break;
      }
    }
    std::fclose(f);
  }
  struct stat st{};
  if (path.empty() || stat(path.c_str(), &st) != 0) return cached = "-";
  char s[64];
  std::snprintf(s, sizeof(s), "%lld@%lld", (long long)st.st_size, (long long)st.st_mtime);
  return cached = s;
}
// Every non-empty debug.gta4.* property as "name:value,..." (prefix dropped, ',' in values -> ';').
std::string DebugProps() {
  std::string out;
  __system_property_foreach(
      [](const prop_info* pi, void* cookie) {
        __system_property_read_callback(
            pi,
            [](void* c, const char* name, const char* value, uint32_t) {
              if (std::strncmp(name, "debug.gta4.", 11) != 0 || !value || !*value) return;
              std::string v = value;
              for (char& ch : v)
                if (ch == ',') ch = ';';
              std::string& o = *static_cast<std::string*>(c);
              if (!o.empty()) o += ",";
              o += std::string(name + 11) + ":" + v;
            },
            cookie);
      },
      &out);
  return out.empty() ? std::string("-") : out;
}
// One menu row's saved index from the SettingsSnapshot token ("key:index,..."); -1 = missing.
int SnapshotValue(const std::string& snap, const char* key) {
  const std::string k = std::string(key) + ":";
  size_t at = 0;
  while (at < snap.size()) {
    const size_t e = snap.find(',', at);
    const std::string item = snap.substr(at, e == std::string::npos ? std::string::npos : e - at);
    if (item.rfind(k, 0) == 0) return std::atoi(item.c_str() + k.size());
    if (e == std::string::npos) break;
    at = e + 1;
  }
  return -1;
}

// ---- camera side (title thread) <-> game thread ----------------------------------------------------------------------
std::atomic<float> g_view_yaw{0.0f}, g_view_pitch{0.0f}, g_eye[3], g_hmd_yaw{0.0f}, g_hmd_pitch{0.0f};
std::atomic<bool> g_view_fp{false};
std::atomic<int64_t> g_view_ms{0};
// hold command (game thread -> camera): a new sequence engages (on) or releases (off)
std::atomic<uint32_t> g_hold_seq{0};
std::atomic<bool> g_hold_on{false}, g_hold_pitch_on{true};
std::atomic<float> g_hold_yaw{0.0f}, g_hold_pitch{0.0f};
// hold status (camera -> game thread)
std::atomic<float> g_hold_err_yaw{0.0f}, g_hold_err_pitch{0.0f}, g_hold_off_yaw{0.0f}, g_hold_off_pitch{0.0f};
std::atomic<uint32_t> g_hold_steps{0}, g_hold_settled{0}, g_hold_flips{0};
std::atomic<bool> g_hold_active{false};
bm::ViewHold g_hold;  // camera thread only
uint32_t g_hold_seen = 0;

void CommandHold(bool on, double yaw, double pitch, bool hold_pitch) {
  g_hold_yaw.store(float(yaw), std::memory_order_relaxed);
  g_hold_pitch.store(float(pitch), std::memory_order_relaxed);
  g_hold_pitch_on.store(hold_pitch, std::memory_order_relaxed);
  g_hold_on.store(on, std::memory_order_relaxed);
  g_hold_seq.fetch_add(1, std::memory_order_release);
}

// ---- game thread -------------------------------------------------------------------------------------------------------
enum Stage { kIdle = 0, kStart, kModel, kInCar, kWorld, kSettle, kHold };
struct Job {
  int stage = kIdle;
  std::string source, value;  // MENU / PROP / CHEAT; the prop value
  bool hold = false, view = true, coords = false, foot = false;
  bm::GotoRequest req;
  bm::Bookmark b;
  bool want_car = false;
  uint32_t model = 0;
  double car_pos[3] = {}, car_h = 0, tx = 0, ty = 0, tz = 0, th = 0;
  bool has_h = true;
  int hour = -1, minute = -1, weather = -1, room = 0;
  bool weather_forced = false, has_view = false;
  double view_yaw = 0, view_pitch = 0;
  uint32_t created_car = 0, frozen_car = 0;
  int64_t t0 = 0, deadline = 0, settle_at = 0, next_weather = 0, next_state = 0;
  double err_m = -1, dz = 0;
  std::string last_view_state;
  // TELEPORT places: the place (nullptr = a bookmark / coordinates job), the ground probe and water verdict
  const gta4_vr_places::Place* place = nullptr;
  int ground = -1;  // -1 not probed, 0 none, 1 found (snapped), 2 found outside the window (hint kept)
  double ground_z = 0, hint_z = 0, water_z = 0;
  int water = -1;   // -1 not probed, 0 none, 1 found
  std::string verdict = "-";
} g_job;
uint32_t g_state_seq = 0;
std::vector<int> g_newest;  // GO TO POSITION's numbers (newest first)
bool g_loaded = false;

std::string BookmarkPath() { return FilesDir() + "/bookmarks.txt"; }

void PublishNumbers(const bm::ParsedFile& f) {
  g_newest = bm::Newest(f.items, 10);
  quest_xr::menu::SetBookmarkNumbers(g_newest);
}
bm::ParsedFile LoadFile() {
  const bm::ParsedFile f = bm::ParseText(ReadText(BookmarkPath()));
  if (f.bad)
    BLOG("bookmarks.txt: %d malformed lines skipped (first: line %d, %s)", f.bad, f.first_bad_line,
         f.first_bad_why.c_str());
  PublishNumbers(f);
  return f;
}

void WriteState(const char* result, const std::string& reason) {
  const Job& j = g_job;
  char line[768];
  std::snprintf(line, sizeof(line),
                "seq=%u n=%d source=%s value=%s result=%s reason=%s err_m=%.2f dz_m=%.2f car=%s model=0x%08X hold=%d "
                "view=%s view_err=%.2f pitch_err=%.2f view_off=%.2f,%.2f steps=%u settled=%u flips=%u clock=%02d:%02d "
                "weather=%d ms=%lld wall=%s place=%s ground=%s water=%s verdict=%s\n",
                ++g_state_seq, j.b.n, j.source.c_str(), bm::Sanitize(j.value).c_str(), result,
                bm::Sanitize(reason).c_str(), j.err_m, j.dz,
                !j.want_car ? "no" : j.created_car ? "created" : "moved", j.model, int(j.hold && j.stage == kHold),
                !g_hold_active.load() ? "off" : g_hold_settled.load() >= 10 ? "settled" : "converging",
                g_hold_err_yaw.load(), g_hold_err_pitch.load(), g_hold_off_yaw.load(), g_hold_off_pitch.load(),
                g_hold_steps.load(), g_hold_settled.load(), g_hold_flips.load(), j.hour, j.minute, j.weather,
                (long long)(NowMs() - j.t0), Stamp().c_str(), j.place ? bm::Sanitize(j.place->label).c_str() : "-",
                j.ground < 0 ? "-" : j.ground == 0 ? "none" : Fmt(j.ground == 1 ? "%.2f" : "%.2f!", j.ground_z).c_str(),
                j.water < 0 ? "-" : j.water == 0 ? "none" : Fmt("%.2f", j.water_z).c_str(), j.verdict.c_str());
  const std::string path = FilesDir() + "/bookmark_state.txt";
  if (FILE* f = std::fopen((path + ".tmp").c_str(), "w")) {
    std::fputs(line, f);
    std::fclose(f);
    std::rename((path + ".tmp").c_str(), path.c_str());
    chmod(path.c_str(), 0666);
  }
  BLOG("state %s", line);
}

uint32_t CarHandle(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  if (!(Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {ped}) & 0xFF)) return 0;
  const uint32_t out = Scratch(ctx, 0);
  Store32(base + out, 0);
  Native(ctx, base, N_GET_CAR_CHAR_IS_USING, {ped, out});
  return Load32(base + out);
}
bool CarExists(PPCContext& ctx, uint8_t* base, uint32_t car) {
  return car && (Native(ctx, base, N_DOES_VEHICLE_EXIST, {car}) & 0xFF);
}
void Coords(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t handle, double out[3]) {
  const uint32_t c = Scratch(ctx, 16);
  std::memset(base + c, 0, 12);
  Native(ctx, base, fn, {handle, c, c + 4, c + 8});
  for (int i = 0; i < 3; ++i) out[i] = LoadF(base + c + 4 * uint32_t(i));
}
double Heading(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t handle) {
  const uint32_t o = Scratch(ctx, 32);
  Store32(base + o, 0);
  Native(ctx, base, fn, {handle, o});
  return LoadF(base + o);
}
uint32_t OutU32(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t handle) {
  const uint32_t o = Scratch(ctx, 40);
  Store32(base + o, 0);
  Native(ctx, base, fn, {handle, o});
  return Load32(base + o);
}

// ---- save ----------------------------------------------------------------------------------------------------------
std::string Save(PPCContext& ctx, uint8_t* base, const char* source) {
  const uint32_t ped = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
  if (!ped) return "SAVE POSITION: NO PLAYER NOW";
  bm::ParsedFile f = bm::ParseText(ReadText(BookmarkPath()));
  bm::Bookmark b;
  b.n = bm::NextNumber(f.items);
  b.label = std::string(source) + "-" + Stamp();
  double p[3];
  Coords(ctx, base, N_GET_CHAR_COORDINATES, ped, p);
  b.x = p[0];
  b.y = p[1];
  b.z = p[2];
  b.heading = Heading(ctx, base, N_GET_CHAR_HEADING, ped);
  b.Set("v", std::to_string(bm::kFormatVersion));
  const uint32_t car = CarHandle(ctx, base, ped);
  b.Set("foot", gta4_quest_vr::g_on_foot.load(std::memory_order_relaxed) ? "1" : "0");
  b.Set("car", car ? "1" : "0");
  if (car) {
    char t[32];
    std::snprintf(t, sizeof(t), "0x%08X", OutU32(ctx, base, N_GET_CAR_MODEL, car));
    b.Set("model", t);
    double c[3];
    Coords(ctx, base, N_GET_CAR_COORDINATES, car, c);
    b.Set("car_pos", bm::FormatVec(c, 3, 3));
    b.Set("car_h", Fmt("%.2f", Heading(ctx, base, N_GET_CAR_HEADING, car)));
    b.Set("driver", OutU32(ctx, base, N_GET_DRIVER_OF_CAR, car) == ped ? "1" : "0");
    b.Set("speed", Fmt("%.2f", Heading(ctx, base, N_GET_CAR_SPEED, car)));
    b.Set("kind", std::to_string(gta4_quest_vr::g_vehicle_kind.load(std::memory_order_relaxed)));
  }
  b.Set("interior", std::to_string(int32_t(OutU32(ctx, base, N_GET_INTERIOR_FROM_CHAR, ped))));
  b.Set("room", std::to_string(int32_t(OutU32(ctx, base, N_GET_KEY_FOR_CHAR_IN_ROOM, ped))));
  b.Set("hour", std::to_string(int32_t(Load32(base + kHour))));
  b.Set("minute", std::to_string(int32_t(Load32(base + kMinute))));
  b.Set("ovr", std::to_string(int32_t(Load32(base + kHourOvr))) + ":" + std::to_string(int32_t(Load32(base + kMinuteOvr))));
  b.Set("fhour", std::to_string(quest_xr::menu::Setting("force_hour", -1)));
  const std::string fh = Prop("debug.gta4.force_hour");
  b.Set("fhour_prop", fh.empty() ? "-" : fh);
  {
    const uint32_t o = Scratch(ctx, 48);
    Store32(base + o, 0xFFFFFFFFu);
    Native(ctx, base, N_GET_CURRENT_WEATHER, {o});
    b.Set("weather", std::to_string(int32_t(Load32(base + o))));
  }
  b.Set("wraw", std::to_string(Load32(base + kWeatherPrev)) + "," + std::to_string(Load32(base + kWeatherNext)) + "," +
                    Fmt("%.3f", LoadF(base + kWeatherInterp)));
  b.Set("wforce", std::to_string(quest_xr::menu::Setting("weather", -1)));
  const int64_t view_age = NowMs() - g_view_ms.load(std::memory_order_relaxed);
  if (g_view_ms.load() && view_age < 2000) {
    b.Set("view", Fmt("%.2f", g_view_yaw.load()));
    b.Set("pitch", Fmt("%.2f", g_view_pitch.load()));
    const double e[3] = {g_eye[0].load(), g_eye[1].load(), g_eye[2].load()};
    b.Set("eye", bm::FormatVec(e, 3, 3));
    const double h[2] = {g_hmd_yaw.load(), g_hmd_pitch.load()};
    b.Set("hmd", bm::FormatVec(h, 2, 2));
    b.Set("fp", g_view_fp.load() ? "1" : "0");
  }
  const quest_xr::menu::Perf perf = quest_xr::menu::PerfNow();
  b.Set("fps", Fmt("%.1f", perf.fps));
  b.Set("ms", Fmt("%.1f", perf.frame_ms));
  b.Set("max_ms", Fmt("%.0f", perf.worst_ms));
  b.Set("xr_hz", Fmt("%.0f", perf.xr_hz));
  b.Set("xr_new", Fmt("%.1f", perf.xr_new));
  b.Set("gpu_busy", std::to_string(perf.gpu_busy));
  b.Set("gpu_mhz", std::to_string(perf.gpu_mhz));
  b.Set("cpu_mhz", std::to_string(perf.cpu_mhz));
  b.Set("battery", std::to_string(perf.battery));
  const std::string snap = quest_xr::menu::SettingsSnapshot();
  b.Set("far", std::to_string(SnapshotValue(snap, "far_lamps")));
  // (TAA) the TAA row is key "taa2" (no Def has "taa" any more): taa2 = its index, taa = the legacy index older
  // builds read (quest_taa_menu.h Taa2LegacyIndex; -1 when the snapshot has neither)
  const int taa2 = SnapshotValue(snap, quest_xr::menu::kTaa2MenuKey);
  b.Set("taa", std::to_string(taa2 >= 0 ? quest_xr::menu::Taa2LegacyIndex(taa2) : SnapshotValue(snap, "taa")));
  b.Set("taa2", std::to_string(taa2));
  b.Set("sdc", std::to_string(SnapshotValue(snap, "static_cache")));
  b.Set("frame", std::to_string(Load32(base + kFrameCount)));
  b.Set("timer", std::to_string(Load32(base + kGameTimer)));
  b.Set("lib", LibraryId());
  b.Set("built", std::string(__DATE__ "_" __TIME__));
  b.Set("args", FileId(FilesDir() + "/args.txt"));
  b.Set("live", FileId(FilesDir() + "/live_cvars.txt"));
  b.Set("menu", snap.empty() ? std::string("-") : snap);
  b.Set("props", DebugProps());
  const std::string path = BookmarkPath();
  struct stat st{};
  const bool fresh = stat(path.c_str(), &st) != 0 || st.st_size == 0;
  FILE* out = std::fopen(path.c_str(), "a");
  if (!out) {
    BLOG("save FAILED: cannot open %s", path.c_str());
    return "SAVE POSITION: FILE ERROR";
  }
  const std::string line = bm::FormatLine(b);
  bool ok = !fresh || std::fprintf(out, "%s\n", bm::kFileHeader) > 0;
  ok = std::fprintf(out, "%s\n", line.c_str()) > 0 && ok;
  ok = std::fclose(out) == 0 && ok;
  chmod(path.c_str(), 0666);
  if (!ok) return "SAVE POSITION: WRITE ERROR";
  f.items.push_back(b);
  PublishNumbers(f);
  BLOG("saved %d: %s", b.n, line.c_str());
  char text[48];
  std::snprintf(text, sizeof(text), "POSITION %d SAVED", b.n);
  return text;
}

// ---- goto ----------------------------------------------------------------------------------------------------------
void ReleaseJob(PPCContext& ctx, uint8_t* base, const char* why) {
  Job& j = g_job;
  if (CarExists(ctx, base, j.frozen_car)) Native(ctx, base, N_FREEZE_CAR_POSITION, {j.frozen_car, 0});
  if (CarExists(ctx, base, j.created_car)) {
    const uint32_t slot = Scratch(ctx, 56);
    Store32(base + slot, j.created_car);
    Native(ctx, base, N_MARK_CAR_AS_NO_LONGER_NEEDED, {slot});
  }
  j.frozen_car = j.created_car = 0;
  if (g_hold_on.load()) CommandHold(false, 0, 0, true);
  if (j.weather_forced && j.hold && quest_xr::menu::Setting("weather", -1) < 0) Native(ctx, base, N_RELEASE_WEATHER);
  j.weather_forced = false;
  if (j.stage != kIdle) BLOG("release (%s): position %d source %s", why, j.b.n, j.source.c_str());
  j.stage = kIdle;
}

void Finish(PPCContext& ctx, uint8_t* base, bool ok, const std::string& reason) {
  Job& j = g_job;
  char text[96];
  if (j.place)
    std::snprintf(text, sizeof(text), "TELEPORT %s: %s%s", j.place->label, ok ? "DONE" : reason.c_str(),
                  ok && j.verdict == "WATER" ? " (WATER?)" : ok && j.verdict == "NO GROUND" ? " (NO GROUND)" : "");
  else if (j.coords) std::snprintf(text, sizeof(text), "COORDINATES: %s", ok ? "DONE" : reason.c_str());
  else std::snprintf(text, sizeof(text), "POSITION %d: %s", j.b.n, ok ? "DONE" : reason.c_str());
  quest_xr::menu::CheatDone(text);
  BLOG("%s (source %s value '%s', err %.2f m dz %.2f m, %lld ms)", text, j.source.c_str(), j.value.c_str(), j.err_m,
       j.dz, (long long)(NowMs() - j.t0));
  if (ok && j.hold && !j.coords) {
    j.stage = kHold;
    WriteState("DONE", "holding");
    return;
  }
  WriteState(ok ? "DONE" : "FAILED", reason);
  if (!j.hold || !ok) {
    // menu / cheat goto (or a failure): nothing held; a created car is left to the game once the player sits in it
    const bool keep_weather = ok;  // the restored weather stays forced (menu WEATHER row: change it to release)
    j.weather_forced = j.weather_forced && !keep_weather;
    ReleaseJob(ctx, base, ok ? "done" : "failed");
  }
}

bool StartJob(PPCContext& ctx, uint8_t* base, const bm::GotoRequest& req, const std::string& source,
              const std::string& value, bool hold, const gta4_vr_places::Place* place = nullptr) {
  ReleaseJob(ctx, base, "new request");
  Job j;
  j.source = source;
  j.value = value;
  j.hold = hold;
  j.view = Prop("debug.gta4.bookmark_view") != "0";
  j.req = req;
  j.t0 = NowMs();
  j.deadline = j.t0 + 15000;
  if (req.kind == bm::GotoRequest::kCoords) {
    j.coords = true;
    j.foot = req.foot;
    j.tx = req.x;
    j.ty = req.y;
    j.tz = req.z;
    j.th = req.heading;
    j.has_h = req.has_heading;
    j.hold = false;
    j.place = place;  // TELEPORT: the ground snap + water verdict below (a plain @x,y,z job: nullptr, unchanged)
    j.hint_z = req.z;
  } else {
    const bm::ParsedFile f = LoadFile();
    const int n = req.kind == bm::GotoRequest::kLastOne ? bm::kLast : req.n;
    const int at = bm::FindIndex(f.items, n);
    if (at < 0) {
      g_job = j;
      g_job.b.n = n;
      g_job.stage = kIdle;
      Finish(ctx, base, false, "NO SUCH POSITION");
      return false;
    }
    j.b = f.items[size_t(at)];
    j.tx = j.b.x;
    j.ty = j.b.y;
    j.tz = j.b.z;
    j.th = j.b.heading;
    long v = 0;
    j.want_car = bm::GetInt(j.b, "car", &v) && v == 1 && bm::GetInt(j.b, "model", &v) && v != 0 &&
                 bm::GetVec(j.b, "car_pos", j.car_pos, 3) && bm::GetDouble(j.b, "car_h", &j.car_h);
    if (j.want_car) {
      bm::GetInt(j.b, "model", &v);
      j.model = uint32_t(v);
    }
    if (bm::GetInt(j.b, "hour", &v) && v >= 0 && v < 24) j.hour = int(v);
    if (bm::GetInt(j.b, "minute", &v) && v >= 0 && v < 60) j.minute = int(v);
    if (bm::GetInt(j.b, "weather", &v) && v >= 0 && v < 64) j.weather = int(v);
    if (bm::GetInt(j.b, "room", &v)) j.room = int(v);
    j.has_view = bm::GetDouble(j.b, "view", &j.view_yaw) && bm::GetDouble(j.b, "pitch", &j.view_pitch);
  }
  j.stage = kStart;
  g_job = j;
  BLOG("goto %s source %s value '%s': %.2f %.2f %.2f h %.1f car %d model %08X clock %02d:%02d weather %d room %d view "
       "%d (%.1f %.1f) hold %d",
       j.coords ? "coordinates" : ("position " + std::to_string(j.b.n)).c_str(), source.c_str(), value.c_str(), j.tx,
       j.ty, j.tz, j.th, int(j.want_car), j.model, j.hour, j.minute, j.weather, j.room, int(j.has_view), j.view_yaw,
       j.view_pitch, int(j.hold));
  WriteState("PENDING", "-");
  return true;
}

// ---- TELEPORT places: the ground under the place and the land / water verdict ---------------------------
// The map ground from kProbeUpM above the hint (GET_GROUND_Z_FOR_3D_COORD, as gta4_vr_hands.cpp GroundZ). False = none.
bool ProbeGround(PPCContext& ctx, uint8_t* base, double x, double y, double z_from, double* z) {
  const uint32_t out = Scratch(ctx, 64);
  Store32(base + out, Bits(-1e4f));
  const bool ok = (Native(ctx, base, N_GET_GROUND_Z_FOR_3D_COORD,
                          {Bits(float(x)), Bits(float(y)), Bits(float(z_from)), out}) & 0xFF) != 0;
  *z = LoadF(base + out);
  return ok && std::isfinite(*z) && *z > -1e3;
}
bool ProbeWater(PPCContext& ctx, uint8_t* base, double x, double y, double z, double* h) {
  const uint32_t out = Scratch(ctx, 68);
  Store32(base + out, Bits(-1e4f));
  const bool ok =
      (Native(ctx, base, N_GET_WATER_HEIGHT, {Bits(float(x)), Bits(float(y)), Bits(float(z)), out}) & 0xFF) != 0;
  *h = LoadF(base + out);
  return ok && std::isfinite(*h) && *h > -1e3;
}
// After LOAD_SCENE (collision streamed, blocking): snap the ped onto the ground under the place (PickZ), then judge
// land / water. The ped is not moved when the probe finds nothing usable (the hint stays) or he still sits in a car.
void PlaceGround(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  namespace pl = gta4_vr_places;
  Job& j = g_job;
  double g = 0;
  const bool found = ProbeGround(ctx, base, j.tx, j.ty, j.hint_z + pl::kProbeUpM, &g);
  const pl::ZPick pick = pl::PickZ(j.hint_z, found, g);
  j.ground = !found ? 0 : pick.snapped ? 1 : 2;
  j.ground_z = found ? g : 0;
  if (pick.snapped && std::fabs(pick.z - j.tz) > 0.05) {
    if (CarHandle(ctx, base, ped)) {
      BLOG("teleport %s: still in a vehicle, ground snap skipped", j.place->label);
    } else {
      Native(ctx, base, N_SET_CHAR_COORDINATES_NO_OFFSET, {ped, Bits(float(j.tx)), Bits(float(j.ty)), Bits(float(pick.z))});
      if (j.has_h) Native(ctx, base, N_SET_CHAR_HEADING, {ped, Bits(float(j.th))});
      j.tz = pick.z;
    }
  }
  double w = 0;
  const bool water = ProbeWater(ctx, base, j.tx, j.ty, j.tz, &w);
  j.water = water ? 1 : 0;
  j.water_z = water ? w : 0;
  j.verdict = pl::VerdictName(pl::Judge(found, g, water, w));
  Native(ctx, base, N_SET_CAM_BEHIND_PED, {ped});
  BLOG("teleport %s: hint z %.2f, ground %s %.2f (%s), z now %.2f, water %s %.2f -> %s", j.place->label, j.hint_z,
       found ? "found" : "none", g, pick.snapped ? "snapped" : "hint kept", j.tz, water ? "found" : "none", w,
       j.verdict.c_str());
}

void StepJob(PPCContext& ctx, uint8_t* base, int64_t now) {
  Job& j = g_job;
  const uint32_t ped = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
  if (j.stage == kStart) {
    if (!ped || !gta4_quest_vr::g_player_control.load(std::memory_order_relaxed)) {
      if (now > j.deadline) Finish(ctx, base, false, "NO PLAYER CONTROL");
      return;
    }
    const uint32_t car = CarHandle(ctx, base, ped);
    Native(ctx, base, N_REQUEST_COLLISION_AT_POSN, {Bits(float(j.tx)), Bits(float(j.ty)), Bits(float(j.tz))});
    if (j.coords) {
      if (car && !j.foot) {
        Native(ctx, base, N_SET_CAR_COORDINATES, {car, Bits(float(j.tx)), Bits(float(j.ty)), Bits(float(j.tz))});
        if (j.has_h) Native(ctx, base, N_SET_CAR_HEADING, {car, Bits(float(j.th))});
      } else if (car) {
        Native(ctx, base, N_WARP_CHAR_FROM_CAR_TO_COORD, {ped, Bits(float(j.tx)), Bits(float(j.ty)), Bits(float(j.tz))});
      } else {
        Native(ctx, base, N_SET_CHAR_COORDINATES_NO_OFFSET, {ped, Bits(float(j.tx)), Bits(float(j.ty)), Bits(float(j.tz))});
      }
      if (j.has_h && (!car || j.foot)) Native(ctx, base, N_SET_CHAR_HEADING, {ped, Bits(float(j.th))});
      if (j.place) {  // TELEPORT: every place is outdoors - leave an interior's room (only when the ped was in one)
        const int32_t interior = int32_t(OutU32(ctx, base, N_GET_INTERIOR_FROM_CHAR, ped));
        if (interior != 0) {
          Native(ctx, base, N_CLEAR_ROOM_FOR_CHAR, {ped});
          BLOG("teleport: left interior %d", interior);
        }
      }
      Native(ctx, base, N_LOAD_SCENE, {Bits(float(j.tx)), Bits(float(j.ty)), Bits(float(j.tz))});
      if (j.place) PlaceGround(ctx, base, ped);
      j.settle_at = now + 3000;
      j.stage = kSettle;
      return;
    }
    if (j.want_car) {
      const bool same = car && gta4_quest_vr::g_is_driver.load(std::memory_order_relaxed) &&
                        gta4_quest_vr::g_vehicle_model.load(std::memory_order_relaxed) == j.model;
      if (same) {
        Native(ctx, base, N_SET_CAR_COORDINATES,
               {car, Bits(float(j.car_pos[0])), Bits(float(j.car_pos[1])), Bits(float(j.car_pos[2]))});
        Native(ctx, base, N_SET_CAR_HEADING, {car, Bits(float(j.car_h))});
        BLOG("moved the player's car %u (model %08X)", car, j.model);
        j.stage = kWorld;
        return;
      }
      // out of any other vehicle and onto the spot (the streaming there), then the recorded model
      const float lift = 2.0f;
      if (car)
        Native(ctx, base, N_WARP_CHAR_FROM_CAR_TO_COORD,
               {ped, Bits(float(j.car_pos[0])), Bits(float(j.car_pos[1])), Bits(float(j.car_pos[2]) + lift)});
      else
        Native(ctx, base, N_SET_CHAR_COORDINATES_NO_OFFSET,
               {ped, Bits(float(j.car_pos[0])), Bits(float(j.car_pos[1])), Bits(float(j.car_pos[2]) + lift)});
      Native(ctx, base, N_LOAD_SCENE, {Bits(float(j.car_pos[0])), Bits(float(j.car_pos[1])), Bits(float(j.car_pos[2]))});
      Native(ctx, base, N_REQUEST_MODEL, {j.model});
      j.deadline = now + 15000;
      j.stage = kModel;
      BLOG("requesting model %08X (in car %u, model now %08X)", j.model, car,
           gta4_quest_vr::g_vehicle_model.load(std::memory_order_relaxed));
      return;
    }
    if (car) Native(ctx, base, N_WARP_CHAR_FROM_CAR_TO_COORD, {ped, Bits(float(j.tx)), Bits(float(j.ty)), Bits(float(j.tz))});
    else Native(ctx, base, N_SET_CHAR_COORDINATES_NO_OFFSET, {ped, Bits(float(j.tx)), Bits(float(j.ty)), Bits(float(j.tz))});
    Native(ctx, base, N_SET_CHAR_HEADING, {ped, Bits(float(j.th))});
    j.stage = kWorld;
    return;
  }
  if (j.stage == kModel) {
    if (!ped) return;
    if (Native(ctx, base, N_HAS_MODEL_LOADED, {j.model}) & 0xFF) {
      const uint32_t out = Scratch(ctx, 0);
      Store32(base + out, 0);
      Native(ctx, base, N_CREATE_CAR,
             {j.model, Bits(float(j.car_pos[0])), Bits(float(j.car_pos[1])), Bits(float(j.car_pos[2]) + 0.5f), out, 1});
      const uint32_t car = Load32(base + out);
      if (!car) {
        Finish(ctx, base, false, "CREATE CAR FAILED");
        return;
      }
      Native(ctx, base, N_WARP_CHAR_INTO_CAR, {ped, car});
      Native(ctx, base, N_SET_CAR_HEADING, {car, Bits(float(j.car_h))});
      j.created_car = car;
      j.deadline = now + 5000;
      j.stage = kInCar;
      BLOG("created car %u model %08X, warped the player in", car, j.model);
    } else if (now > j.deadline) {
      Finish(ctx, base, false, "MODEL DID NOT LOAD");
    }
    return;
  }
  if (j.stage == kInCar) {
    const uint32_t car = ped ? CarHandle(ctx, base, ped) : 0;
    if (car && gta4_quest_vr::g_vehicle_model.load(std::memory_order_relaxed) == j.model) {
      Native(ctx, base, N_SET_CAR_COORDINATES,
             {car, Bits(float(j.car_pos[0])), Bits(float(j.car_pos[1])), Bits(float(j.car_pos[2]))});
      Native(ctx, base, N_SET_CAR_HEADING, {car, Bits(float(j.car_h))});
      Native(ctx, base, N_SET_CAR_ON_GROUND_PROPERLY, {car});
      j.stage = kWorld;
    } else if (now > j.deadline) {
      Finish(ctx, base, false, "NOT IN THE CREATED CAR");
    }
    return;
  }
  if (j.stage == kWorld) {
    if (!ped) return;
    Native(ctx, base, N_LOAD_SCENE, {Bits(float(j.tx)), Bits(float(j.ty)), Bits(float(j.tz))});  // blocking, once
    if (j.hour >= 0 && j.minute >= 0) Native(ctx, base, N_SET_TIME_OF_DAY, {uint32_t(j.hour), uint32_t(j.minute)});
    if (j.weather >= 0) {
      Native(ctx, base, N_FORCE_WEATHER_NOW, {uint32_t(j.weather)});
      j.weather_forced = true;
      if (quest_xr::menu::Setting("weather", -1) >= 0)
        BLOG("WARNING: menu WEATHER is forced (%d): the recorded weather %d may be overridden",
             quest_xr::menu::Setting("weather", -1), j.weather);
    }
    if (j.room) Native(ctx, base, N_SET_ROOM_FOR_CHAR_BY_KEY, {ped, uint32_t(j.room)});
    if (!j.want_car) Native(ctx, base, N_SET_CHAR_HEADING, {ped, Bits(float(j.th))});
    Native(ctx, base, N_SET_CAM_BEHIND_PED, {ped});
    if (j.hold) {
      const uint32_t car = CarHandle(ctx, base, ped);
      if (car && Prop("debug.gta4.bookmark_hold") != "0") {
        Native(ctx, base, N_FREEZE_CAR_POSITION, {car, 1});
        j.frozen_car = car;
      }
      if (j.has_view && j.view) CommandHold(true, j.view_yaw, j.view_pitch, true);
    }
    {
      long fh = -2;
      if (bm::GetInt(j.b, "fhour", &fh) && fh != quest_xr::menu::Setting("force_hour", -1))
        BLOG("WARNING: TIME OF DAY row now %d, recorded %ld (the sky follows the row)",
             quest_xr::menu::Setting("force_hour", -1), fh);
    }
    j.settle_at = now + 3000;
    j.stage = kSettle;
    return;
  }
  if (j.stage == kSettle) {
    if (now < j.settle_at || !ped) return;
    double p[3];
    Coords(ctx, base, N_GET_CHAR_COORDINATES, ped, p);
    const double tx = j.want_car ? j.car_pos[0] : j.tx, ty = j.want_car ? j.car_pos[1] : j.ty,
                 tz = j.want_car ? j.car_pos[2] : j.tz;
    j.err_m = bm::HorizontalError(p[0], p[1], tx, ty);
    j.dz = p[2] - tz;
    if (!j.coords && !j.want_car) {  // the game turned the camera / ped while streaming: once more
      Native(ctx, base, N_SET_CHAR_HEADING, {ped, Bits(float(j.th))});
      Native(ctx, base, N_SET_CAM_BEHIND_PED, {ped});
    }
    const bool in_car = CarHandle(ctx, base, ped) != 0;
    if (j.err_m >= bm::kDoneHorizontalM) Finish(ctx, base, false, "NOT AT TARGET");
    else if (j.want_car && !in_car) Finish(ctx, base, false, "NOT IN A CAR");
    else Finish(ctx, base, true, "-");
    return;
  }
  if (j.stage == kHold) {
    if (j.hour >= 0 && j.minute >= 0 && Prop("debug.gta4.bookmark_hold") != "0") {
      // the real clock held at the recorded minute (gta4_vr_ghost_logic.h HoldWords: hour, minute, seconds 0, last
      // advance = the timer now; no SET_TIME_OF_DAY time-jump flag every frame)
      Store32(base + kHour, uint32_t(j.hour));
      Store32(base + kMinute, uint32_t(j.minute));
      Store32(base + kSecond, 0);
      Store32(base + kClockLast, Load32(base + kClockTimer));
    }
    if (j.weather >= 0 && now >= j.next_weather) {
      j.next_weather = now + 2000;
      const uint32_t o = Scratch(ctx, 48);
      Store32(base + o, 0xFFFFFFFFu);
      Native(ctx, base, N_GET_CURRENT_WEATHER, {o});
      if (int32_t(Load32(base + o)) != j.weather) {
        Native(ctx, base, N_FORCE_WEATHER_NOW, {uint32_t(j.weather)});
        BLOG("hold: weather %d -> %d again", int32_t(Load32(base + o)), j.weather);
      }
    }
    if (now >= j.next_state) {
      j.next_state = now + 1000;
      const std::string vs = !g_hold_active.load() ? "off" : g_hold_settled.load() >= 10 ? "settled" : "converging";
      if (vs != j.last_view_state) {
        j.last_view_state = vs;
        WriteState("DONE", "holding");
      }
    }
  }
}

void PollProps(PPCContext& ctx, uint8_t* base, int64_t now) {
  static int64_t next = 0;
  static bool baseline = true;
  static std::string last_goto, last_save;
  if (now < next) return;
  next = now + 1000;
  const std::string go = Prop("debug.gta4.bookmark_goto"), save = Prop("debug.gta4.bookmark_save");
  if (baseline) {  // RDR1: the values found at the first poll after the start are only a baseline
    baseline = false;
    last_goto = go;
    last_save = save;
    if (!go.empty() || !save.empty())
      BLOG("baseline: bookmark_goto '%s' bookmark_save '%s' (set a NEW value to act)", go.c_str(), save.c_str());
    return;
  }
  if (save != last_save) {
    last_save = save;
    if (!save.empty() && save != "0") quest_xr::menu::CheatDone(Save(ctx, base, "PROP"));
  }
  if (go != last_goto) {
    last_goto = go;
    bm::GotoRequest req;
    if (!bm::ParseGoto(go, &req)) {
      BLOG("bad debug.gta4.bookmark_goto '%s' (N[:tag] | LAST[:tag] | @x,y,z[,h][,foot][:tag] | 0)", go.c_str());
      g_job.value = go;
      g_job.source = "PROP";
      WriteState("FAILED", "BAD PROPERTY");
      return;
    }
    if (req.kind == bm::GotoRequest::kRelease) {
      const bool was = g_job.stage != kIdle;
      ReleaseJob(ctx, base, "prop");
      if (was) WriteState("RELEASED", "-");
      return;
    }
    StartJob(ctx, base, req, "PROP", go, true);
  }
}

}  // namespace

// ---- entry points ----------------------------------------------------------------------------------------------------
// Cheats tick (game thread, 20 Hz, gta4_vr_cheats.cpp), after the player / vehicle globals were published.
void Gta4VrBookmarkTick(PPCContext& ctx, uint8_t* base) {
  const int64_t now = NowMs();
  if (!g_loaded) {
    g_loaded = true;
    const bm::ParsedFile f = LoadFile();
    BLOG("%zu bookmarks in %s (newest %d), library %s", f.items.size(), BookmarkPath().c_str(),
         g_newest.empty() ? 0 : g_newest[0], LibraryId().c_str());
  }
  PollProps(ctx, base, now);
  if (g_job.stage != kIdle) StepJob(ctx, base, now);
}

// CHEATS rows (RunAction): "cheat_bookmark_save" / "cheat_bookmark_goto" (option 0 = LAST, k = the k-th newest).
// Returns the menu status text.
std::string Gta4VrBookmarkAction(PPCContext& ctx, uint8_t* base, const std::string& key, int option) {
  if (key == "cheat_bookmark_save") return Save(ctx, base, "MENU");
  if (key == "cheat_bookmark_goto") {
    const int n = bm::OptionToNumber(option, g_newest);
    if (n == 0) return "GO TO POSITION: NONE THERE";
    bm::GotoRequest req;
    req.kind = n == bm::kLast ? bm::GotoRequest::kLastOne : bm::GotoRequest::kNumber;
    req.n = n;
    if (!StartJob(ctx, base, req, "MENU", n == bm::kLast ? "LAST" : std::to_string(n), false))
      return "GO TO POSITION: NO SUCH POSITION";
    char text[48];
    std::snprintf(text, sizeof(text), "POSITION %d: GOING", g_job.b.n);
    return text;
  }
  if (key == "cheat_teleport") {  // TELEPORT to a known place: the coordinates path on foot, once
    const gta4_vr_places::Place* place = gta4_vr_places::PlaceAt(option);
    if (!place) return "TELEPORT: NO SUCH PLACE";
    bm::GotoRequest req;
    req.kind = bm::GotoRequest::kCoords;
    req.x = place->x;
    req.y = place->y;
    req.z = place->z;
    req.heading = place->heading;
    req.has_heading = true;
    req.foot = true;  // in a vehicle: out of it onto the place (WARP_CHAR_FROM_CAR_TO_COORD), as a foot bookmark
    StartJob(ctx, base, req, "MENU", "PLACE:" + std::to_string(option), false, place);
    return std::string("TELEPORT ") + place->label + ": GOING";
  }
  return {};
}

// Camera hook (title thread), before the view vectors: the held view offsets (deg) to post-multiply on the head
// rotation (yaw about +Y, then pitch about +X). False: no hold.
bool Gta4VrBookmarkCameraHold(float* yaw_deg, float* pitch_deg) {
  const uint32_t seq = g_hold_seq.load(std::memory_order_acquire);
  if (seq != g_hold_seen) {
    g_hold_seen = seq;
    if (g_hold_on.load(std::memory_order_relaxed))
      bm::Engage(g_hold, g_hold_yaw.load(), g_hold_pitch.load(), g_hold_pitch_on.load());
    else
      bm::Release(g_hold);
    g_hold_active.store(g_hold.active, std::memory_order_relaxed);
    BLOG("view hold %s (target %.1f / %.1f)", g_hold.active ? "engaged" : "released", g_hold.target_yaw,
         g_hold.target_pitch);
  }
  if (!g_hold.active) return false;
  *yaw_deg = float(g_hold.off_yaw);
  *pitch_deg = float(g_hold.off_pitch);
  return true;
}
// Camera hook, after the view vectors: this frame's rendered world forward (Z up), the eye point, the raw HMD rotation.
void Gta4VrBookmarkCameraView(const float fwd[3], const float eye[3], const float hmd_q[4], bool head_valid,
                              bool first_person) {
  if (!std::isfinite(fwd[0] + fwd[1] + fwd[2])) return;
  const double yaw = bm::YawFromForward(fwd[0], fwd[1]), pitch = bm::PitchFromForward(fwd[0], fwd[1], fwd[2]);
  g_view_yaw.store(float(yaw), std::memory_order_relaxed);
  g_view_pitch.store(float(pitch), std::memory_order_relaxed);
  for (int i = 0; i < 3; ++i) g_eye[i].store(eye[i], std::memory_order_relaxed);
  if (head_valid) {
    double hy = 0, hp = 0;
    bm::HmdYawPitch(hmd_q, &hy, &hp);
    g_hmd_yaw.store(float(hy), std::memory_order_relaxed);
    g_hmd_pitch.store(float(hp), std::memory_order_relaxed);
  }
  g_view_fp.store(first_person, std::memory_order_relaxed);
  g_view_ms.store(NowMs(), std::memory_order_relaxed);
  if (!g_hold.active || !head_valid) return;
  bm::Step(g_hold, yaw, pitch);
  g_hold_err_yaw.store(float(g_hold.err_yaw), std::memory_order_relaxed);
  g_hold_err_pitch.store(float(g_hold.err_pitch), std::memory_order_relaxed);
  g_hold_off_yaw.store(float(g_hold.off_yaw), std::memory_order_relaxed);
  g_hold_off_pitch.store(float(g_hold.off_pitch), std::memory_order_relaxed);
  g_hold_steps.store(g_hold.steps, std::memory_order_relaxed);
  g_hold_settled.store(g_hold.settled, std::memory_order_relaxed);
  g_hold_flips.store(uint32_t(g_hold.flips_yaw + g_hold.flips_pitch), std::memory_order_relaxed);
  if (g_hold.steps % 360 == 1)
    BLOG("view hold: err %.2f / %.2f deg, offset %.1f / %.1f, settled %u, flips %d / %d", g_hold.err_yaw,
         g_hold.err_pitch, g_hold.off_yaw, g_hold.off_pitch, g_hold.settled, g_hold.flips_yaw, g_hold.flips_pitch);
}
