// CUTSWEEP: the in-game sweep driver (plays ALL cutscenes and ALL tutorial cutscenes, to check them).
// Trigger, plan file, state machine and line formats: gta4_vr_sweep_logic.h (host-tested). Everything here is idle
// until a prop gets a NEW value after the start (the value at the first poll is only a baseline):
//   setprop debug.gta4.sweep <from>:<to>:<run>       the design / runner form (quest/tools/vrcheck/cutscene_sweep.sh):
//plan rows from..to, 2 passes
//   setprop debug.gta4.cutsweep <KIND>:<name>[:<passes>[:<run>]]   direct: CUT / EXPL / PLACE / PLAN / LIVE (SCAM refused)
//   either prop: off | 0 | stop | (empty) aborts; a new value replaces the batch in flight (undo first)
// Idle cost: one frame-count load per IS_PLAYER_PLAYING call, one clock read + two property reads per second, one relaxed
// load per camera frame, one relaxed load per XR frame and Present (the hitch tag, xr_hitch.inc).
//
// Where it runs:
//   Gta4VrSweepScript  the IS_PLAYER_PLAYING post-hook (gta4_vr_cheats.cpp sub_825B4CF0), first call of each game frame,
//                      NOT throttled: the prop poll, the state machine and every native call (the safe native-call
//                      context of the cheats: the game thread inside a script update, Native() frame on guest scratch)
//   Gta4VrSweepCamera  the camera hook (gta4_vr_camera.cpp sub_8223C288), every screen-camera frame while a scene runs:
//                      guest-memory reads only (cutscene state / time / section, loading), the PLAY monitor (end seen,
//                      the cap / timeout skip pulse = SweepPadPulse, no native) and the hitch scene tag
//   sub_825D32F0 / sub_825D3210  DO_AUTO_SAVE / ACTIVATE_SAVE_MENU: no-ops only while THIS session's sweep is engaged
//                      (gta4_vr_sweep_logic.h SaveGate): a batch runs, or a prop got a NEW accepted value in this
//                      session and has not gone back to empty / off since, or (unify-1220) the launch value is the
//                      runner's fresh 'hold:<device epoch s>' (stamped <= 120 s before this process started). Any other
//                      launch leftover (the baseline) never blocks: props live until a headset reboot.
//   sub_825DF928       ACTIVATE_SCRIPTED_CAMS: records arg 0 for the tag's scr= (a store; always passes through)
//   LIVE (S4): the row's script is started with START_NEW_SCRIPT (sub_82845E40) on an IS_PLAYER_PLAYING call made by
//     the thread 'main' (the design: never from another thread; the native copies the caller's thread words 48..60 into
//     the new thread), stopped with TERMINATE_ALL_SCRIPTS_WITH_ THIS_NAME on a call made by any OTHER thread (never
//     from inside the thread it kills). While a LIVE row plays, the wraps of LOCATE_CHAR_* / LOCATE_CAR_* (2D, 3D, and
//     the _CHAR_2D / _CAR_2D entity forms), IS_CHAR_IN_CAR, IS_CHAR_SITTING_IN_CAR and ADD_BLIP_FOR_COORD, and the
//     observer Gta4VrSweepControlPoll that the existing strong hooks of IS_CONTROL_PRESSED / IS_CONTROL_JUST_PRESSED /
//     IS_BUTTON_PRESSED / IS_BUTTON_JUST_PRESSED (glue/.../gta4_input_hooks.cpp; no second definition here: it would
//     not link) call after their own forcing, report the row's own thread's calls about the player to the assist
//     (gta4_vr_sweep_logic.h LiveAssist); every other call:
//     one relaxed load, then the game's handler unchanged. Link proof: quest/tools/nd/link_check.py.
//   (tut2-1220, the help scripts carfoodrunjack / romanblips) PRINT_HELP / PRINT_HELP_FOREVER and SET_CAM_POS of the
//     LIVE thread are logged (the judge's proof: the row's own camera at its position, its help keys in order);
//     IS_THIS_HELP_MESSAGE_BEING_DISPLAYED holds a row's endhelp key (answers true once that help is gone) so the pass
//     ends before the script's own end code runs; a 'hold' row has the control off from the setup; the stop also clears
//     the player's head look-at. The hold is keyed to the held thread (g_hold_tid), not to g_live_tid: it outlives the
//     stop until the settle sees the instance count 0.
// Never: STOP_CUTSCENE / CLEAR_CUTSCENE, quest_xr::menu::SetAndSave (vr_settings.txt), bookmark_goto, the CUTSCENES row.
//
// Log (tag GTA4Sweep, WARN; key=value, the judge reads them by key; pass = cold | warm | p<n>):
//   sweep armed props=debug.gta4.cutsweep,debug.gta4.sweep plan=<rows|-> plan_bad=<n> md5=<md5|-> places=<n>
//     mode=<screen|cinematic|first_person> built=<date>                                (once, at the first poll)
//   sweep baseline <prop>='<v>' ignored (set a NEW value)
//   sweep ready plan=<rows> plan_bad=<n> md5=<plan md5|-> from=<a|-1> to=<b|-1> run=<r> kind=<K> name=<n> passes=<p>
//     scenes=<n> skipped=<idx:KIND-not-built|idx:bad-place,...|->                    (every accepted trigger)
//   sweep trigger <prop>='<v>' [run=<r>] REFUSED (<why>)
//   sweep abort <prop>='<v>' q=<seq> state=<s> run=<r>                                (a new value while a batch runs)
//   sweep scene i=<idx> pass=<p> q=<seq> kind=<K> name=<n> run=<r> begin t=0 passes=<p> mode=<m> cutscenes=<row>
//     setup=<row|row-nopos|default-spot|place|none> cap_s=<s> timeout_s=<s>
//   sweep scene ... <gate|setup|load|play|settle> t=<ms since begin>                   (every transition)
//   sweep scene ... end t=<ms> reason=<finished|skipped|cap|timeout|gate|load-timeout|refused|stuck|death|abort>
//     [why=... | end_lag_ms=... | undo=...] gate_ms= setup_ms= load_ms= play_ms= settle_ms= ct_end= sec_max= skipped=
//     pulses= expl=                                                                   (-1 = phase not entered)
//   sweep setup i=<idx> q=<seq> run=<r> teleported=<0|1> pos=<x,y,z|-> room= ipl= xroom=<0|1> text=<name:slot|-> hour=
//     weather= ls=<0|1> from=<x,y,z> interior=<n> room_key=<k> control=<0|1>
//   sweep pulse i=<idx> pass=<p> q=<seq> run=<r> n=<k> why=<cap|timeout> ct=<ms> t=<ms>
//   sweep expl i=<idx> pass=<p> q=<seq> run=<r> n=<k> t=<ms> car=<handle> model=<hash> at=<x,y,z>
//   sweep place q=<seq> n=<index|-1> label='<name>' at=<x,y,z> (no LOAD_SCENE)
//   sweep restore q=<seq> run=<r> teleported=<0|1> faded=<0|1> control=<0|1> hour=<h:m|-> weather=<released|menu|->
//   sweep batch done from=<a|-1> to=<b|-1> run=<r> reason=<done|abort|empty> kind=<K> name=<n> passes=<n> t=<ms>
//   sweep live request|start|stop ... (LIVE; script=<name> thread=<id> by=<thread name> stack=<n> instances=<n>)
//   sweep live brain ... instances>0 (adopt due) | sweep live adopt ... thread=<id> by=<name> brain=1   (brain rows:
//     ambtv / ambwardrobe / carwash are never started, the engine's own instance is adopted)
//   the hitch tag's ph=cam: a LIVE pass's own camera segment (Driver::TagPhase), its own hitch / XR lines
//   sweep live cam i= pass= q= run= n=<segment> on t=<ms> pos=<x,y,z|-> | off ms=<ms>   sweep live assist ... did=<what>
//   sweep live help ... n= key= forever= cam= t= | sweep live campos ... n= seg= on= at=x,y,z t= | sweep live hold ...
//     key= t=   (tut2-1220: the LIVE thread's PRINT_HELP[_FOREVER] / SET_CAM_POS; the endhelp hold)
//   sweep live unhold i= q= run= script= thread=   (the held script's instance count 0 in the settle; the
//     stop line's held=<thread id|0>)
//   sweep tick hz=<script ticks/s> cam_hz=<camera frames/s> state=<s> q=<seq>        (every 5 s while active; Q1)
//   sweep save blocked <DO_AUTO_SAVE|ACTIVATE_SAVE_MENU> reason=<active|launch-hold|session-trigger> (debug.gta4.cutsweep='<v>'
//     debug.gta4.sweep='<v>')                                                         (every blocked call)
//   sweep save allowed: leftover <prop>='<v>' ignored (set before this launch) by <native>   (once per launch)
// State file <files>/sweep_state.txt (one line, rewritten at every transition; chmod 666):
//   seq=<q> idx=<i> pass=<p> kind=<K> name=<n> state=<s|end:reason> run=<r> t=<ms> wall=<stamp>
// The hitch probe lines carry the scene tag (quest/xr/xr_hitch_logic.h SceneTag / SceneAcc / XrSceneAcc; pass c|w|n).
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <initializer_list>
#include <mutex>
#include <string>
#include <vector>

#include <android/log.h>
#include <sys/stat.h>
#include <sys/system_properties.h>

#include "gta4_init.h"
#include "gta4_vr_places.h"
#include "gta4_vr_player.h"
#include "gta4_vr_sweep_logic.h"
#include "quest_hitch.h"
#include "quest_menu.h"
#include "xr_theater_logic.h"
#include "xr_sw_script.h"
#include "quest_hud.h"

namespace {

namespace sw = gta4_sweep;
#define SLOG(...) __android_log_print(ANDROID_LOG_WARN, "GTA4Sweep", __VA_ARGS__)
constexpr const char* kProp = "debug.gta4.cutsweep";  // <KIND>:<name>[:<passes>[:<run>]] (direct)
constexpr const char* kPropPlan = "debug.gta4.sweep";  // <from>:<to>:<run> (the design / runner prop: PLAN, 2 passes)

static_assert(uint32_t(quest_hitch::kPhGate) == 1 && uint32_t(quest_hitch::kPhSettle) == 5,
              "gta4_vr_sweep_logic.h PhaseOf must match xr_hitch_logic.h ScenePhase");
static_assert(uint32_t(quest_hitch::kPhCam) == sw::kPhaseCam,
              "gta4_vr_sweep_logic.h kPhaseCam (TagPhase) must match xr_hitch_logic.h kPhCam");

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
// The native call frame of gta4_vr_cheats.cpp (guest scratch below the hook's r1): return slot s..s+15, the context at
// s+16, arguments s+32..s+95, out-parameters from s+96; the handler runs with r1 = s - 256.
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
// A C string on native scratch (slot 0 / 1: 32 bytes each at +160 / +192, above every out-parameter used here).
uint32_t GuestString(PPCContext& ctx, uint8_t* base, const std::string& s, int slot) {
  const uint32_t at = Scratch(ctx, 160u + 32u * uint32_t(slot & 1));
  const size_t n = std::min<size_t>(s.size(), 31);
  std::memcpy(base + at, s.data(), n);
  base[at + n] = 0;
  return at;
}

// Natives (TU8 handler addresses; argument layouts read from the handlers in the generated code).
#define N_START_CUTSCENE_NOW sub_8257EB88         // (name): sub_821EC3F0(name, now = 1, 0)
#define N_CLEAR_NAMED_CUTSCENE sub_8257EBB8       // (name): sub_821EA9E0(name)
#define N_SET_CUTSCENE_EXTRA_ROOM_POS sub_8257EAB8  // (x, y, z) floats
#define N_GET_PLAYER_ID sub_825B5910
#define N_CONVERT_INT_TO_PLAYERINDEX sub_825B5960
#define N_SET_PLAYER_CONTROL sub_825B4B18         // (player, bool)
#define N_CLEAR_WANTED_LEVEL sub_825B49E8         // (player)
#define N_IS_CHAR_DEAD sub_825C2EE8
#define N_DOES_CHAR_EXIST sub_825C4B28
#define N_IS_CHAR_IN_ANY_CAR sub_825C2528
#define N_GET_CHAR_COORDINATES sub_825CDA98        // (ped, &x, &y, &z)
#define N_GET_CHAR_HEADING sub_825CDB10            // (ped, &deg)
#define N_SET_CHAR_COORDINATES sub_825C22F8        // (ped, x, y, z): the scripts' teleport (the start sites')
#define N_SET_CHAR_COORDINATES_NO_OFFSET sub_825C6330  // (ped, x, y, z): the matrix position as GET returns it
#define N_SET_CHAR_HEADING sub_825C2FF0            // (ped, deg)
#define N_WARP_CHAR_FROM_CAR_TO_COORD sub_825C37E8  // (ped, x, y, z)
#define N_FREEZE_CHAR_POSITION sub_825C4630        // (ped, bool)
#define N_GET_INTERIOR_FROM_CHAR sub_825CE578      // (ped, &interior)
#define N_GET_KEY_FOR_CHAR_IN_ROOM sub_825CE568    // (ped, &room key)
#define N_SET_ROOM_FOR_CHAR_BY_KEY sub_825C70E8    // (ped, room key)
#define N_SET_ROOM_FOR_CHAR_BY_NAME sub_825CE558   // (ped, name)
#define N_CLEAR_ROOM_FOR_CHAR sub_825C7130         // (ped)
#define N_REQUEST_COLLISION_AT_POSN sub_82586CA8   // (x, y, z)
#define N_LOAD_SCENE sub_825869A0                  // (x, y, z), blocking
#define N_REQUEST_IPL sub_825872D0                 // (name)
#define N_LOAD_ADDITIONAL_TEXT sub_825DC448        // (name, slot)
#define N_SET_TIME_OF_DAY sub_8257E6F0             // (hour, minute)
#define N_FORCE_WEATHER_NOW sub_825D3A98           // (weather)
#define N_RELEASE_WEATHER sub_825D3208
#define N_GET_MISSION_FLAG sub_825D39F0            // () -> bool
#define N_IS_SCREEN_FADED_OUT sub_825E0E10         // () -> bool
#define N_DO_SCREEN_FADE_IN sub_825E1028           // (ms)
#define N_SET_CAM_BEHIND_PED sub_825E1148          // (ped)
#define N_REQUEST_MODEL sub_82586A30               // (model)
#define N_HAS_MODEL_LOADED sub_82586AA0            // (model) -> bool
#define N_MARK_MODEL_AS_NO_LONGER_NEEDED sub_82586AE0  // (model)
#define N_CREATE_CAR sub_8259EE78                  // (model, x, y, z, &car, 1) as gta4_vr_ghost.cpp
#define N_EXPLODE_CAR sub_82599028                 // (car, bool, bool): 3 arguments (the handler reads +0 / +4 / +8)
#define N_DELETE_CAR sub_8259EEA8                  // (&car)
#define N_DOES_VEHICLE_EXIST sub_82599FE0          // (car)
// LIVE (S4)
#define N_REQUEST_SCRIPT sub_825885E8              // (name)
#define N_HAS_SCRIPT_LOADED sub_82588688           // (name) -> bool
#define N_MARK_SCRIPT_AS_NO_LONGER_NEEDED sub_82588650  // (name)
#define N_GET_NUMBER_OF_INSTANCES_OF_STREAMED_SCRIPT sub_82588730  // (name) -> n
#define N_TERMINATE_ALL_SCRIPTS_WITH_THIS_NAME sub_825D5238  // (name)
#define N_START_NEW_SCRIPT sub_82845E40            // (name, stack; 0 = 512) -> thread id (0 = refused, see the .h)
#define N_SET_MISSION_FLAG sub_825D3998            // (bool)
#define N_ACTIVATE_SCRIPTED_CAMS sub_825DF928      // (bool, bool): our wrap below (clears the scr= flag too)
#define N_SET_WIDESCREEN_BORDERS sub_825E0CE0      // (bool)
#define N_DISPLAY_HUD sub_825DA858                 // (bool)
#define N_DISPLAY_RADAR sub_825DA888               // (bool)
#define N_CLEAR_HELP sub_825DA108
#define N_CLEAR_PRINTS sub_825DA0B8
#define N_WARP_CHAR_INTO_CAR sub_825C3848          // (ped, car)
#define N_SET_CAR_COORDINATES sub_825988C8         // (car, x, y, z)
#define N_GET_CAR_CHAR_IS_USING sub_825CE2C0       // (ped, &car)
#define N_GET_GROUND_Z_FOR_3D_COORD sub_825D51D0   // (x, y, z, &z) -> bool
#define N_GET_CAR_COORDINATES sub_8259EEB8         // (car, &x, &y, &z)
#define N_TASK_CLEAR_LOOK_AT sub_825AE9C0         // (ped): the help scripts' TASK_LOOK_AT_COORD (tut2-1220)
#define G_THREAD_NAME sub_82844068                 // (thread*) -> char* (a guest function, not a native)

// Guest words (TU8).
constexpr uint32_t kFrameCount = 0x82C6C2B8u;
constexpr uint32_t kCutState = 0x82B977F0u, kCutPrep = 0x82B977FCu;  // u32
constexpr uint32_t kCutInit = 0x82B95EE7u, kCutSkipped = 0x82B95EE6u;  // u8
constexpr uint32_t kCutTime = 0x82B96F08u;     // f32 (GET_CUTSCENE_TIME truncates it to int ms)
constexpr uint32_t kCutSection = 0x82B96F14u;  // u32
constexpr uint32_t kHour = 0x82DF3924u, kMinute = 0x82DF391Cu;
constexpr uint16_t kPadA = 0x1000;  // XInput A: the game's cutscene skip
constexpr uint32_t kCurThread = 0x8319277Cu;  // the running script thread* (START_NEW_SCRIPT's own read); +4 = thread id

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
std::string PropValue(const char* name) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? std::string(text) : std::string();
}
std::string FilesDir() {
  if (const char* home = std::getenv("HOME"); home && *home) return home;
  return "/sdcard/Android/data/io.github.gta4.quest/files";
}
std::string ReadText(const std::string& path, size_t limit = 4 << 20) {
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

// ---- shared state --------------------------------------------------------------------------------------------------------
std::mutex g_mu;                        // the driver (script tick + camera hook)
std::atomic<bool> g_active{false};      // a batch runs (the camera hook's one load)
std::atomic<bool> g_scripted_cams{false};
std::atomic<float> g_pan_rate{0.0f};    // PLACE: the head-yaw pan (gta4_vr_camera.cpp fake-yaw sweep)
std::atomic<uint32_t> g_script_ticks{0}, g_cam_frames{0};
// K2a save gate: written by PollProp (the script thread), read by the save hooks (any guest thread). g_save_base[i] is
// written once, before the release store of g_save_polled[i]; never written again.
std::atomic<bool> g_save_engaged[2] = {false, false};  // [0] cutsweep, [1] sweep (g_props order)
std::atomic<bool> g_save_polled[2] = {false, false};
std::atomic<bool> g_save_hold[2] = {false, false};     // engaged by this launch's fresh 'hold:<epoch>' baseline
// This process's start (device epoch s), taken at library load (static init, the game process start): the launch hold's
// freshness reference (sw::LaunchHoldFresh).
const int64_t g_proc_start_s = static_cast<int64_t>(std::time(nullptr));
std::string g_save_base[2];
std::atomic<bool> g_save_leftover_logged{false};
sw::Driver g_drv;                       // (under g_mu)
std::string g_run = "-";  // (under g_mu)
sw::Trigger g_trigger;    // (under g_mu) the batch in flight, for the batch-done line

// LIVE (S4): the started thread (the wraps' one relaxed load), the start / stop due on a hook call by the right thread
std::atomic<uint32_t> g_live_tid{0};     // != 0: a LIVE row's script runs (its thread id)
std::atomic<bool> g_live_start_due{false}, g_live_stop_due{false};
std::atomic<uint32_t> g_force_control{0};  // kControl assist: (pad << 16 | control) + 1, the next poll answers true
std::atomic<int64_t> g_force_until{0};
std::atomic<bool> g_cams_by_live{false};   // the last ACTIVATE_SCRIPTED_CAMS(1) came from the LIVE thread
// the endhelp hold, keyed to the held thread itself (not to g_live_tid, which DoLiveStop clears right after its
// TERMINATE): that thread's polls of g_hold_key answer "displayed" until its instance count is seen 0 in the pass's
// settle (the script tick clears it then); a thread whose kill failed stays held for good. g_hold_key is written under
// g_mu before the release store of g_hold_tid (one hold per pass).
std::atomic<uint32_t> g_hold_tid{0};
char g_hold_key[sw::kMaxHelpKey + 1] = {};
struct LiveJob {                           // (under g_mu)
  std::string name;                        // the script
  uint32_t stack = 0;
  uint32_t seq = 0;
  int idx = -1;
  std::string run;
  bool brain = false;                      // an engine brain instance (adopted): never marked unneeded
} g_live_start, g_live_stop, g_live_adopt;
std::atomic<bool> g_live_adopt_due{false};  // brain: adopt the thread named g_live_adopt.name on a hook call

// What one pass changed (game thread; restored by kCmdRestore only when saved).
struct Undo {
  bool saved = false;
  double x = 0, y = 0, z = 0, h = 0;
  int32_t interior = 0, room_key = 0;
  bool control = true;
  bool teleported = false;
  int hour = -1, minute = -1;  // the clock before a SET_TIME_OF_DAY (-1: not set)
  bool weather = false;        // FORCE_WEATHER_NOW done
  uint32_t car = 0, model = 0;
  bool model_requested = false, frozen = false;
} g_undo;

// A plain guest function (not a native) with one argument, on the native scratch frame; -> r3.
uint32_t GuestCall1(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t a0) {
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u32 = a0;
  fn(ctx, base);
  const uint32_t r = ctx.r3.u32;
  ctx = saved;
  return r;
}
// The running script thread: id (0 = none) and name ("" = none / unreadable).
uint32_t CurThreadId(const uint8_t* base) {
  const uint32_t t = Load32(base + kCurThread);
  return t ? Load32(base + t + 4) : 0;
}
std::string CurThreadName(PPCContext& ctx, uint8_t* base) {
  const uint32_t t = Load32(base + kCurThread);
  if (!t) return {};
  const uint32_t p = GuestCall1(ctx, base, G_THREAD_NAME, t);
  if (!p || p < 0x80000000u) return {};
  std::string n;
  for (uint32_t i = 0; i < 32 && base[p + i]; ++i) n.push_back(char(base[p + i]));
  return n;
}

uint32_t PlayerIndex(PPCContext& ctx, uint8_t* base) {
  return Native(ctx, base, N_CONVERT_INT_TO_PLAYERINDEX, {Native(ctx, base, N_GET_PLAYER_ID)});
}
void Coords(PPCContext& ctx, uint8_t* base, uint32_t ped, double out[3]) {
  const uint32_t c = Scratch(ctx, 16);
  std::memset(base + c, 0, 12);
  Native(ctx, base, N_GET_CHAR_COORDINATES, {ped, c, c + 4, c + 8});
  for (int i = 0; i < 3; ++i) out[i] = LoadF(base + c + 4 * uint32_t(i));
}
void CarCoords(PPCContext& ctx, uint8_t* base, uint32_t car, double out[3]) {
  const uint32_t c = Scratch(ctx, 16);
  std::memset(base + c, 0, 12);
  Native(ctx, base, N_GET_CAR_COORDINATES, {car, c, c + 4, c + 8});
  for (int i = 0; i < 3; ++i) out[i] = LoadF(base + c + 4 * uint32_t(i));
}
double Heading(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  const uint32_t o = Scratch(ctx, 32);
  Store32(base + o, 0);
  Native(ctx, base, N_GET_CHAR_HEADING, {ped, o});
  return LoadF(base + o);
}
uint32_t OutU32(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t handle) {
  const uint32_t o = Scratch(ctx, 40);
  Store32(base + o, 0);
  Native(ctx, base, fn, {handle, o});
  return Load32(base + o);
}
bool CarExists(PPCContext& ctx, uint8_t* base, uint32_t car) {
  return car && (Native(ctx, base, N_DOES_VEHICLE_EXIST, {car}) & 0xFF);
}

sw::Obs ReadGuest(const uint8_t* base, int64_t now) {
  sw::Obs o;
  o.now_ms = now;
  o.state = Load32(base + kCutState);
  o.prep = Load32(base + kCutPrep);
  o.init = base[kCutInit] != 0;
  o.skipped = base[kCutSkipped] != 0;
  if (o.state) {
    const float t = LoadF(base + kCutTime);
    o.ct_ms = std::isfinite(t) && t >= 0.0f && t < 1e9f ? int32_t(t) : -1;
    o.sec = int32_t(Load32(base + kCutSection));
  }
  const quest_theater::GuestFlags f = quest_theater::ReadFlags(base);
  o.loading = f.loading;
  o.paused = quest_theater::PauseActive(f.pause_visible, f.transition);
  o.scripted_cams = g_scripted_cams.load(std::memory_order_relaxed);
  o.cams_by_live = g_cams_by_live.load(std::memory_order_relaxed);
  return o;
}

const sw::Scene* SceneAt(size_t i) {
  const sw::Batch& b = g_drv.CurrentBatch();
  return i < b.scenes.size() ? &b.scenes[i] : nullptr;
}

void PublishTag(const sw::Obs& o) {
  quest_hitch::SceneTag t;
  const sw::Scene* s = g_drv.Current();
  if (g_drv.Active() && !g_drv.Stuck() && s) {
    t.seq = g_drv.Seq();
    t.idx = s->idx;
    t.pass = uint32_t(g_drv.Pass());
    t.phase = g_drv.TagPhase(o.now_ms);  // (ph=cam = a LIVE pass's own camera segment)
    t.ct_ms = o.ct_ms;
    // (findings 0: an EXPL row has no cutscene section; its sec = the explosions done so far)
    t.sec = sw::TagSec(s->kind, o.sec, g_drv.ExplDone());
    t.scr = g_scripted_cams.load(std::memory_order_relaxed);
    t.ld = o.loading;
  }
  quest_xr::HitchSceneTag(t, s ? s->name.c_str() : nullptr);
}

void WriteState(const sw::Event& e, const sw::Scene& s) {
  char line[320];
  std::snprintf(line, sizeof(line), "seq=%u idx=%d pass=%s kind=%s name=%s state=%s run=%s t=%lld wall=%s\n",
                unsigned(e.seq), s.idx, sw::PassName(e.pass).c_str(), sw::KindName(s.kind), s.name.c_str(),
                e.type == sw::EvType::kEnd ? (std::string("end:") + e.reason).c_str() : sw::StName(e.state),
                g_run.c_str(), (long long)(e.now_ms - e.times.begin), Stamp().c_str());
  const std::string path = FilesDir() + "/sweep_state.txt";
  if (FILE* f = std::fopen((path + ".tmp").c_str(), "w")) {
    std::fputs(line, f);
    std::fclose(f);
    std::rename((path + ".tmp").c_str(), path.c_str());
    chmod(path.c_str(), 0666);
  }
}

void LogEvents(const std::vector<sw::Event>& ev) {
  for (const sw::Event& e : ev) {
    const sw::Scene* s = SceneAt(e.scene);
    switch (e.type) {
      case sw::EvType::kBegin: {
        if (!s) break;
        const char* setup = s->kind == sw::Kind::kPlace ? "place"
                            : s->has_row && s->row.has_pos ? "row"
                            : s->kind == sw::Kind::kExpl ? "default-spot"
                            : s->has_row ? "row-nopos"
                                         : "none";
        SLOG("%s", sw::BeginLine(*s, e.pass, g_drv.Passes(), e.seq, g_run,
                                 quest_xr::menu::Setting("cutscenes", -1), setup).c_str());
        break;
      }
      case sw::EvType::kState:
        if (!s) break;
        SLOG("%s", sw::StateLine(*s, e.pass, e.seq, g_run, e.state, e.now_ms - e.times.begin).c_str());
        WriteState(e, *s);
        break;
      case sw::EvType::kEnd:
        if (!s) break;
        SLOG("%s", sw::EndLine(*s, e.pass, e.seq, g_run, e.reason, e.detail, e.times, e.now_ms, e.ct, e.sec_max,
                               e.skipped, e.pulses, e.expl).c_str());
        WriteState(e, *s);
        break;
      case sw::EvType::kPulse:
        SLOG("sweep pulse i=%d pass=%s q=%u run=%s n=%d why=%s ct=%d t=%lld", s ? s->idx : -1,
             sw::PassName(e.pass).c_str(), unsigned(e.seq), g_run.c_str(), e.n, e.detail.c_str(), int(e.ct),
             (long long)(e.now_ms - e.times.begin));
        break;
      case sw::EvType::kExpl:
        break;  // printed by the boom command (car handle, position)
      case sw::EvType::kLiveCam:
        if (s)
          SLOG("%s by_live=%d", sw::LiveCamLine(*s, e.pass, e.seq, g_run, e.n, e.reason == "on", e.detail).c_str(),
               int(g_cams_by_live.load(std::memory_order_relaxed)));
        break;
      case sw::EvType::kAssist:
        break;  // printed by the assist command (what it did)
      case sw::EvType::kBatchDone:
        SLOG("%s", sw::BatchDoneLine(g_trigger, e.reason, e.n, e.now_ms - g_drv.BatchT0()).c_str());
        break;
      default:
        break;
    }
  }
}

// ---- commands (script tick only) -----------------------------------------------------------------------------------------
void SaveStart(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  Undo& u = g_undo;
  u = Undo{};
  double p[3];
  Coords(ctx, base, ped, p);
  u.x = p[0];
  u.y = p[1];
  u.z = p[2];
  u.h = Heading(ctx, base, ped);
  u.interior = int32_t(OutU32(ctx, base, N_GET_INTERIOR_FROM_CHAR, ped));
  u.room_key = int32_t(OutU32(ctx, base, N_GET_KEY_FOR_CHAR_IN_ROOM, ped));
  u.control = gta4_quest_vr::g_player_control.load(std::memory_order_relaxed);
  u.saved = std::isfinite(u.x) && std::isfinite(u.y) && std::isfinite(u.z);
}

void MoveTo(PPCContext& ctx, uint8_t* base, uint32_t ped, double x, double y, double z, bool script_semantics) {
  const bool in_car = Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {ped}) & 0xFF;
  if (in_car)
    Native(ctx, base, N_WARP_CHAR_FROM_CAR_TO_COORD, {ped, Bits(float(x)), Bits(float(y)), Bits(float(z))});
  else
    Native(ctx, base, script_semantics ? N_SET_CHAR_COORDINATES : N_SET_CHAR_COORDINATES_NO_OFFSET,
           {ped, Bits(float(x)), Bits(float(y)), Bits(float(z))});
}

void DoSetup(PPCContext& ctx, uint8_t* base, const sw::Scene& s, uint32_t ped, uint32_t seq) {
  SaveStart(ctx, base, ped);
  Undo& u = g_undo;
  const uint32_t player = PlayerIndex(ctx, base);
  // (LIVE: the script takes the control itself; a mission that finds it off may wait for it. tut2-1220: a 'hold' row
  // - carfoodrunjack / romanblips, which never wait for the control - keeps the player still at its placement until
  // the script takes over; the restore puts the control back as it was)
  if (s.kind != sw::Kind::kLive || s.hold) Native(ctx, base, N_SET_PLAYER_CONTROL, {player, 0});
  const sw::PlanRow* r = s.has_row ? &s.row : nullptr;
  bool has_pos = false;
  double x = 0, y = 0, z = 0, h = 0;
  bool has_h = false;
  if (s.kind != sw::Kind::kPlace) {
    if (r && r->has_pos) {
      has_pos = true;
      x = r->x;
      y = r->y;
      z = r->z;
      has_h = r->has_heading;
      h = r->heading;
    } else if (s.kind == sw::Kind::kExpl) {
      has_pos = true;
      x = sw::kExplSpot[0];
      y = sw::kExplSpot[1];
      z = sw::kExplSpot[2];
      has_h = true;
      h = sw::kExplSpot[3];
    }
  }
  const bool ls = has_pos && ((r && r->load_scene) || s.kind == sw::Kind::kExpl);
  const bool live_room = has_pos && s.kind == sw::Kind::kLive && r && !r->room.empty();
  if (has_pos) {
    Native(ctx, base, N_REQUEST_COLLISION_AT_POSN, {Bits(float(x)), Bits(float(y)), Bits(float(z))});
    MoveTo(ctx, base, ped, x, y, z, true);
    if (has_h) Native(ctx, base, N_SET_CHAR_HEADING, {ped, Bits(float(h))});
    if ((!r || r->room.empty()) && u.interior != 0) Native(ctx, base, N_CLEAR_ROOM_FOR_CHAR, {ped});
    // a LIVE row's room before its LOAD_SCENE, as the scripts do (romanblips at Roman's apartment: the blocking load
    // then streams the interior it stands in); CUT rows keep their order (headset-run 12-19)
    if (live_room) Native(ctx, base, N_SET_ROOM_FOR_CHAR_BY_NAME, {ped, GuestString(ctx, base, r->room, 0)});
    if (ls) Native(ctx, base, N_LOAD_SCENE, {Bits(float(x)), Bits(float(y)), Bits(float(z))});
    u.teleported = true;
  }
  // LIVE: no plan position, but the assist (SET_CHAR / CAR_COORDINATES, WARP_CHAR_INTO_CAR, the car teleport) and the
  // mission's own setup / cutscenes move the player: the restore must always bring him back to the saved start spot
  // (WARP_CHAR_FROM_CAR_TO_COORD + LOAD_SCENE), so the warm pass starts where the cold one did. (The setup settle stays
  // has_pos-only: nothing was moved yet.)
  if (s.kind == sw::Kind::kLive) u.teleported = true;
  if (r) {
    if (!r->room.empty() && !live_room)
      Native(ctx, base, N_SET_ROOM_FOR_CHAR_BY_NAME, {ped, GuestString(ctx, base, r->room, 0)});
    if (!r->ipl.empty()) Native(ctx, base, N_REQUEST_IPL, {GuestString(ctx, base, r->ipl, 0)});
    if (r->has_xroom)
      Native(ctx, base, N_SET_CUTSCENE_EXTRA_ROOM_POS,
             {Bits(float(r->xroom[0])), Bits(float(r->xroom[1])), Bits(float(r->xroom[2]))});
    if (!r->text.empty() && r->text_slot >= 0)
      Native(ctx, base, N_LOAD_ADDITIONAL_TEXT, {GuestString(ctx, base, r->text, 0), uint32_t(r->text_slot)});
    if (r->hour >= 0) {
      u.hour = int32_t(Load32(base + kHour));
      u.minute = int32_t(Load32(base + kMinute));
      Native(ctx, base, N_SET_TIME_OF_DAY, {uint32_t(r->hour), 0});
    }
    if (r->weather >= 0) {
      Native(ctx, base, N_FORCE_WEATHER_NOW, {uint32_t(r->weather)});
      u.weather = true;
    }
  }
  if (s.kind == sw::Kind::kExpl) {
    u.model = sw::Joaat(s.name);
    Native(ctx, base, N_REQUEST_MODEL, {u.model});
    u.model_requested = true;
  }
  char pos[64] = "-";
  if (has_pos) std::snprintf(pos, sizeof(pos), "%.2f,%.2f,%.2f", x, y, z);
  char text[32] = "-";
  if (r && !r->text.empty()) std::snprintf(text, sizeof(text), "%s:%d", r->text.c_str(), r->text_slot);
  SLOG("sweep setup i=%d q=%u run=%s teleported=%d pos=%s room=%s ipl=%s xroom=%d text=%s hour=%s weather=%s ls=%d "
       "from=%.2f,%.2f,%.2f interior=%d room_key=%d control=%d hold=%d",
       s.idx, unsigned(seq), g_run.c_str(), int(u.teleported), pos, r && !r->room.empty() ? r->room.c_str() : "-",
       r && !r->ipl.empty() ? r->ipl.c_str() : "-", int(r && r->has_xroom), text,
       r && r->hour >= 0 ? std::to_string(r->hour).c_str() : "-",
       r && r->weather >= 0 ? std::to_string(r->weather).c_str() : "-", int(ls), u.x, u.y, u.z, int(u.interior),
       int(u.room_key), int(u.control), int(s.kind == sw::Kind::kLive && s.hold));
  g_drv.SetupDone(has_pos);
}

void DoRestore(PPCContext& ctx, uint8_t* base, uint32_t ped, uint32_t seq, bool clear_wanted) {
  Undo& u = g_undo;
  if (!u.saved || !ped) {
    if (u.saved) SLOG("sweep restore q=%u skipped (no player)", unsigned(seq));
    u.saved = false;
    return;
  }
  const bool faded = Native(ctx, base, N_IS_SCREEN_FADED_OUT) & 0xFF;
  if (faded) Native(ctx, base, N_DO_SCREEN_FADE_IN, {500});
  if (u.teleported) {
    Native(ctx, base, N_REQUEST_COLLISION_AT_POSN, {Bits(float(u.x)), Bits(float(u.y)), Bits(float(u.z))});
    MoveTo(ctx, base, ped, u.x, u.y, u.z, false);
    Native(ctx, base, N_SET_CHAR_HEADING, {ped, Bits(float(u.h))});
    Native(ctx, base, N_LOAD_SCENE, {Bits(float(u.x)), Bits(float(u.y)), Bits(float(u.z))});
    if (u.room_key) Native(ctx, base, N_SET_ROOM_FOR_CHAR_BY_KEY, {ped, uint32_t(u.room_key)});
    else Native(ctx, base, N_CLEAR_ROOM_FOR_CHAR, {ped});
  }
  const uint32_t player = PlayerIndex(ctx, base);
  Native(ctx, base, N_SET_PLAYER_CONTROL, {player, u.control ? 1u : 0u});
  if (clear_wanted) Native(ctx, base, N_CLEAR_WANTED_LEVEL, {player});
  if (u.hour >= 0) Native(ctx, base, N_SET_TIME_OF_DAY, {uint32_t(u.hour), uint32_t(u.minute)});
  const char* weather = "-";
  if (u.weather) {
    const int menu_weather = quest_xr::menu::Setting("weather", -1);
    if (menu_weather >= 0) {
      Native(ctx, base, N_FORCE_WEATHER_NOW, {uint32_t(menu_weather)});
      weather = "menu";
    } else {
      Native(ctx, base, N_RELEASE_WEATHER);
      weather = "released";
    }
  }
  Native(ctx, base, N_SET_CAM_BEHIND_PED, {ped});
  char hm[16] = "-";
  if (u.hour >= 0) std::snprintf(hm, sizeof(hm), "%d:%02d", u.hour, u.minute);
  SLOG("sweep restore q=%u run=%s teleported=%d faded=%d control=%d hour=%s weather=%s", unsigned(seq), g_run.c_str(),
       int(u.teleported),
       int(faded), int(u.control), hm, weather);
  u.saved = false;
  u.teleported = false;
}

void ExplCreate(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  Undo& u = g_undo;
  double p[3];
  Coords(ctx, base, ped, p);
  const double a = Heading(ctx, base, ped) * 0.017453292519943295;  // GTA IV: 0 = +y, counter-clockwise
  const float cx = float(p[0] - std::sin(a) * 8.0), cy = float(p[1] + std::cos(a) * 8.0), cz = float(p[2]);
  const uint32_t out = Scratch(ctx, 48);
  Store32(base + out, 0);
  if (std::isfinite(cx) && std::isfinite(cy) && std::isfinite(cz))
    Native(ctx, base, N_CREATE_CAR, {u.model, Bits(cx), Bits(cy), Bits(cz), out, 1});
  u.car = Load32(base + out);
}
void ExplDelete(PPCContext& ctx, uint8_t* base) {
  Undo& u = g_undo;
  if (CarExists(ctx, base, u.car)) {
    const uint32_t slot = Scratch(ctx, 56);
    Store32(base + slot, u.car);
    Native(ctx, base, N_DELETE_CAR, {slot});
  }
  u.car = 0;
}

// ---- LIVE (S4) ----------------------------------------------------------------------------------------------------------
// The stop: TERMINATE_ALL_SCRIPTS_WITH_THIS_NAME (never from inside the thread it kills: the caller checks cur != tid),
// MARK_SCRIPT_AS_NO_LONGER_NEEDED, then what a killed mission leaves (it never ran its own cleanup; the gate of the next
// pass needs the mission flag 0). No lock taken (RunCmds holds g_mu; LiveDue does not).
void DoLiveStop(PPCContext& ctx, uint8_t* base, const LiveJob& j, uint32_t tid, uint32_t cur) {
  const uint32_t name = GuestString(ctx, base, j.name, 1);
  const int before = int(Native(ctx, base, N_GET_NUMBER_OF_INSTANCES_OF_STREAMED_SCRIPT, {name}));
  if (tid) Native(ctx, base, N_TERMINATE_ALL_SCRIPTS_WITH_THIS_NAME, {GuestString(ctx, base, j.name, 1)});
  g_live_tid.store(0, std::memory_order_relaxed);
  g_force_control.store(0, std::memory_order_relaxed);
  // (a brain row never requested the script: the engine's brain owns its streaming reference)
  if (!j.brain) Native(ctx, base, N_MARK_SCRIPT_AS_NO_LONGER_NEEDED, {GuestString(ctx, base, j.name, 1)});
  // what a killed mission leaves (it never ran its own cleanup): the gate of the next pass needs the flag 0
  const bool mission = Native(ctx, base, N_GET_MISSION_FLAG) & 0xFF;
  if (tid) {
    Native(ctx, base, N_ACTIVATE_SCRIPTED_CAMS, {0, 0});
    Native(ctx, base, N_SET_WIDESCREEN_BORDERS, {0});
    Native(ctx, base, N_DISPLAY_HUD, {1});
    Native(ctx, base, N_DISPLAY_RADAR, {1});
    Native(ctx, base, N_CLEAR_HELP);
    Native(ctx, base, N_CLEAR_PRINTS);
    if (mission) Native(ctx, base, N_SET_MISSION_FLAG, {0});
    const uint32_t ped = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
    if (ped && (Native(ctx, base, N_DOES_CHAR_EXIST, {ped}) & 0xFF)) {
      // (tut2-1220) the help scripts' head look-at (TASK_LOOK_AT_COORD) outlives a killed script
      Native(ctx, base, N_TASK_CLEAR_LOOK_AT, {ped});
      Native(ctx, base, N_SET_CAM_BEHIND_PED, {ped});
    }
  }
  const int after = int(Native(ctx, base, N_GET_NUMBER_OF_INSTANCES_OF_STREAMED_SCRIPT, {GuestString(ctx, base, j.name, 1)}));
  SLOG("sweep live stop i=%d q=%u run=%s script=%s thread=%u by=%u instances=%d->%d mission_flag_reset=%d brain=%d "
       "held=%u",
       j.idx, unsigned(j.seq), j.run.c_str(), j.name.c_str(), unsigned(tid), unsigned(cur), before, after,
       int(tid && mission), int(j.brain), unsigned(g_hold_tid.load(std::memory_order_relaxed)));
}

// kCmdLiveStop (under g_mu): at once when this hook call is not the LIVE thread's own, else on the next call by
// another thread (LiveDue). A start still due is cancelled.
void LiveStop(PPCContext& ctx, uint8_t* base, const sw::Scene& s, uint32_t seq) {
  g_live_start_due.store(false, std::memory_order_relaxed);
  g_live_adopt_due.store(false, std::memory_order_relaxed);
  const LiveJob j{s.name, 0, seq, s.idx, g_run, s.brain};
  const uint32_t tid = g_live_tid.load(std::memory_order_relaxed);
  const uint32_t cur = CurThreadId(base);
  if (!tid || cur != tid) {
    g_live_stop_due.store(false, std::memory_order_relaxed);
    DoLiveStop(ctx, base, j, tid, cur);
    return;
  }
  g_live_stop = j;
  g_live_stop_due.store(true, std::memory_order_relaxed);
}

// The assist's action (gta4_vr_sweep_logic.h LiveAssist): the player into the car / to the locate / one press.
// No LOAD_SCENE (its blocking stall would be a hitch the game never has); the streaming after the move is real.
void DoAssist(PPCContext& ctx, uint8_t* base, const sw::Scene& s, uint32_t seq, uint32_t ped) {
  const sw::AssistAction& a = g_drv.Assist();
  std::string did = "none";
  if (!ped) {
    did = "none(no-player)";
  } else if (a.kind == sw::GateKind::kInCar) {
    if (CarExists(ctx, base, a.handle)) {
      Native(ctx, base, N_WARP_CHAR_INTO_CAR, {ped, a.handle});
      did = "warp-into-car";
    } else {
      did = "none(no-car)";
    }
  } else if (a.kind == sw::GateKind::kLocate && a.target != sw::EntityTarget::kCoords) {
    // LOCATE_CHAR_*_CHAR_2D / _CAR_2D: next to that entity (2 m east of it, its own height + 0.5)
    const bool is_char = a.target == sw::EntityTarget::kChar;
    const bool exists = is_char ? (Native(ctx, base, N_DOES_CHAR_EXIST, {a.handle}) & 0xFF) != 0 : CarExists(ctx, base, a.handle);
    double p[3] = {0, 0, 0};
    if (exists) is_char ? Coords(ctx, base, a.handle, p) : CarCoords(ctx, base, a.handle, p);
    if (!exists || !std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) {
      did = is_char ? "none(no-char)" : "none(no-car)";
    } else {
      Native(ctx, base, N_REQUEST_COLLISION_AT_POSN, {Bits(float(p[0])), Bits(float(p[1])), Bits(float(p[2]))});
      MoveTo(ctx, base, ped, p[0] + 2.0, p[1], p[2] + 0.5, true);
      char b[80];
      std::snprintf(b, sizeof(b), "teleport-to-%s at=%.2f,%.2f,%.2f", is_char ? "char" : "car", p[0], p[1], p[2]);
      did = b;
    }
  } else if (a.kind == sw::GateKind::kLocate) {
    double z = a.z;
    bool z_ok = a.has_z;
    Native(ctx, base, N_REQUEST_COLLISION_AT_POSN, {Bits(float(a.x)), Bits(float(a.y)), Bits(float(z_ok ? z : 0.0))});
    if (!z_ok) {  // a 2D locate: the ground, else the player's own height
      const uint32_t o = Scratch(ctx, 64);
      Store32(base + o, 0);
      if (Native(ctx, base, N_GET_GROUND_Z_FOR_3D_COORD, {Bits(float(a.x)), Bits(float(a.y)), Bits(1000.0f), o}) & 0xFF) {
        z = double(LoadF(base + o)) + 1.0;
        z_ok = std::isfinite(z);
      }
      if (!z_ok) {
        double p[3];
        Coords(ctx, base, ped, p);
        z = p[2];
      }
    }
    uint32_t car = a.car_subject ? a.handle : 0;
    if (!car && (Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {ped}) & 0xFF)) car = OutU32(ctx, base, N_GET_CAR_CHAR_IS_USING, ped);
    if (car && CarExists(ctx, base, car)) {
      Native(ctx, base, N_SET_CAR_COORDINATES, {car, Bits(float(a.x)), Bits(float(a.y)), Bits(float(z))});
      did = a.car_subject ? "teleport-car" : "teleport-player-car";
    } else {
      Native(ctx, base, N_SET_CHAR_COORDINATES, {ped, Bits(float(a.x)), Bits(float(a.y)), Bits(float(z))});
      did = "teleport-ped";
    }
    char zb[48];
    std::snprintf(zb, sizeof(zb), " z=%.2f%s", z, a.has_z ? "" : z_ok ? "(ground)" : "(player)");
    did += zb;
  } else if (a.kind == sw::GateKind::kControl) {
    g_force_until.store(NowMs() + 1000, std::memory_order_relaxed);
    g_force_control.store(a.handle + 1, std::memory_order_relaxed);
    did = "press-once";
  }
  SLOG("%s did=%s", sw::AssistLine(s, g_drv.Pass(), seq, g_run, g_drv.LiveAssists(), a).c_str(), did.c_str());
}

// Every IS_PLAYER_PLAYING call while a LIVE start / stop is due (two relaxed loads otherwise): the start on a call
// by 'main', the stop on a call by any thread but the one it kills.
void LiveDue(PPCContext& ctx, uint8_t* base) {
  if (g_live_stop_due.load(std::memory_order_relaxed)) {
    const uint32_t tid = g_live_tid.load(std::memory_order_relaxed);
    const uint32_t cur = CurThreadId(base);
    if (!tid || cur != tid) {
      LiveJob j;
      {
        std::lock_guard<std::mutex> lock(g_mu);
        j = g_live_stop;
        g_live_stop_due.store(false, std::memory_order_relaxed);
      }
      DoLiveStop(ctx, base, j, tid, cur);
    }
  }
  if (g_live_adopt_due.load(std::memory_order_relaxed)) {
    // brain: the engine started the script itself; its thread is the one that makes this call under the script's
    // name (the name read costs a guest call: only while the adopt is due, at most kLiveAdoptTimeoutMs)
    const std::string by = CurThreadName(ctx, base);
    LiveJob j;
    bool adopted = false;
    uint32_t tid = 0;
    {
      std::lock_guard<std::mutex> lock(g_mu);
      if (!g_live_adopt_due.load(std::memory_order_relaxed) || !g_drv.LiveAdoptDue()) {
        g_live_adopt_due.store(false, std::memory_order_relaxed);
      } else if (!by.empty() && sw::Lower(by) == sw::Lower(g_live_adopt.name)) {
        j = g_live_adopt;
        tid = CurThreadId(base);
        if (tid) {
          g_live_adopt_due.store(false, std::memory_order_relaxed);
          g_live_tid.store(tid, std::memory_order_relaxed);
          g_drv.LiveAdopted(tid, NowMs());
          adopted = true;
        }
      }
    }
    if (adopted)
      SLOG("sweep live adopt i=%d q=%u run=%s script=%s thread=%u by=%s brain=1", j.idx, unsigned(j.seq), j.run.c_str(),
           j.name.c_str(), unsigned(tid), by.c_str());
  }
  if (g_live_start_due.load(std::memory_order_relaxed)) {
    const std::string by = CurThreadName(ctx, base);
    if (sw::Lower(by) != "main") return;
    LiveJob j;
    {
      std::lock_guard<std::mutex> lock(g_mu);
      if (!g_live_start_due.load(std::memory_order_relaxed) || !g_drv.LiveStartDue()) {
        g_live_start_due.store(false, std::memory_order_relaxed);
        return;
      }
      j = g_live_start;
      g_live_start_due.store(false, std::memory_order_relaxed);
    }
    // (HAS_SCRIPT_LOADED was true at the tick that asked: START_NEW_SCRIPT on an unloaded script would stall 'main',
    // so it is checked again here, on this very call)
    const bool loaded = Native(ctx, base, N_HAS_SCRIPT_LOADED, {GuestString(ctx, base, j.name, 1)}) & 0xFF;
    uint32_t tid = 0;
    bool state_restored = false;
    if (loaded) {
      // (the handler, on a refusal - no free thread / stack of that size: it sets the CALLER's thread state +12 = 1,
      // 'main' blocked by our call. Put back what it was: the refusal is ours, not main's)
      const uint32_t t = Load32(base + kCurThread);
      const uint32_t state0 = t ? Load32(base + t + 12) : 0;
      tid = Native(ctx, base, N_START_NEW_SCRIPT, {GuestString(ctx, base, j.name, 1), j.stack});
      if (!tid && t && Load32(base + t + 12) != state0) {
        Store32(base + t + 12, state0);
        state_restored = true;
      }
    }
    if (tid) g_live_tid.store(tid, std::memory_order_relaxed);
    int tries = 0;
    {
      std::lock_guard<std::mutex> lock(g_mu);
      tries = g_drv.LiveStartTries();
      if (g_drv.LiveStartDue()) g_drv.LiveStarted(tid, NowMs());
    }
    SLOG("sweep live start i=%d q=%u run=%s script=%s thread=%u by=%s stack=%u try=%d loaded=%d%s%s", j.idx,
         unsigned(j.seq), j.run.c_str(), j.name.c_str(), unsigned(tid), by.c_str(), unsigned(j.stack), tries,
         int(loaded), tid ? "" : " REFUSED (no thread)", state_restored ? " main_state_restored=1" : "");
  }
}

void RunCmds(PPCContext& ctx, uint8_t* base, uint32_t cmds, const sw::Scene* s, uint32_t seq, uint32_t ped) {
  if (!cmds) return;
  Undo& u = g_undo;
  // undo first (a tick can end one pass and begin the next)
  if ((cmds & sw::kCmdClearCut) && s && s->kind == sw::Kind::kCut)
    Native(ctx, base, N_CLEAR_NAMED_CUTSCENE, {GuestString(ctx, base, s->name, 1)});
  if (cmds & sw::kCmdExplDelete) ExplDelete(ctx, base);
  if ((cmds & sw::kCmdModelFree) && u.model_requested) {
    Native(ctx, base, N_MARK_MODEL_AS_NO_LONGER_NEEDED, {u.model});
    u.model_requested = false;
  }
  if (cmds & sw::kCmdPanOff) g_pan_rate.store(0.0f, std::memory_order_relaxed);
  if ((cmds & sw::kCmdUnfreeze) && u.frozen && ped) {
    Native(ctx, base, N_FREEZE_CHAR_POSITION, {ped, 0});
    u.frozen = false;
  }
  if ((cmds & sw::kCmdLiveStop) && s) LiveStop(ctx, base, *s, seq);
  if (cmds & sw::kCmdRestore) DoRestore(ctx, base, ped, seq, s && s->kind == sw::Kind::kExpl);
  if (!ped) return;
  // then the new work
  if ((cmds & sw::kCmdSetup) && s) DoSetup(ctx, base, *s, ped, seq);
  if ((cmds & sw::kCmdStartCut) && s) Native(ctx, base, N_START_CUTSCENE_NOW, {GuestString(ctx, base, s->name, 1)});
  if (cmds & sw::kCmdExplCreate) ExplCreate(ctx, base, ped);
  if (cmds & sw::kCmdExplBoom) {
    if (CarExists(ctx, base, u.car)) Native(ctx, base, N_EXPLODE_CAR, {u.car, 1, 0});
    double p[3];
    Coords(ctx, base, ped, p);
    SLOG("sweep expl i=%d pass=%s q=%u run=%s n=%d t=%lld car=%u model=%08X at=%.1f,%.1f,%.1f", s ? s->idx : -1,
         sw::PassName(g_drv.Pass()).c_str(), unsigned(seq), g_run.c_str(), g_drv.ExplDone(),
         (long long)(NowMs() - g_drv.PassBegin()), unsigned(u.car), u.model, p[0], p[1], p[2]);
    Native(ctx, base, N_CLEAR_WANTED_LEVEL, {PlayerIndex(ctx, base)});
  }
  if ((cmds & sw::kCmdPlaceGo) && s) {
    // a plan row stands at its own x y z heading (sweep_plan.py copies gta4_vr_places.h), else the place index
    const gta4_vr_places::Place* pl = gta4_vr_places::PlaceAt(s->place);
    const bool row = s->has_row && s->row.has_pos;
    if (row || pl) {
      const double x = row ? s->row.x : pl->x, y = row ? s->row.y : pl->y, z = row ? s->row.z : pl->z;
      const double h = row ? (s->row.has_heading ? s->row.heading : 0.0) : pl->heading;
      if (u.interior != 0) Native(ctx, base, N_CLEAR_ROOM_FOR_CHAR, {ped});
      Native(ctx, base, N_REQUEST_COLLISION_AT_POSN, {Bits(float(x)), Bits(float(y)), Bits(float(z))});
      MoveTo(ctx, base, ped, x, y, z, false);
      Native(ctx, base, N_SET_CHAR_HEADING, {ped, Bits(float(h))});
      Native(ctx, base, N_FREEZE_CHAR_POSITION, {ped, 1});
      Native(ctx, base, N_SET_CAM_BEHIND_PED, {ped});
      u.frozen = true;
      u.teleported = true;
      SLOG("sweep place q=%u n=%d label='%s' at=%.2f,%.2f,%.2f (no LOAD_SCENE)", unsigned(seq), s->place,
           row ? s->name.c_str() : pl->label, x, y, z);
    }
  }
  if ((cmds & sw::kCmdLiveRequest) && s) {
    Native(ctx, base, N_REQUEST_SCRIPT, {GuestString(ctx, base, s->name, 1)});
    static uint32_t logged_seq = 0;  // once per pass (the request repeats every tick while it loads)
    if (logged_seq != seq) {
      logged_seq = seq;
      SLOG("sweep live request i=%d q=%u run=%s script=%s stack=%u assist=%d playcut=%d", s->idx, unsigned(seq),
           g_run.c_str(), s->name.c_str(), unsigned(sw::LiveStackSize(s->name)), int(s->assist), int(s->playcut));
    }
  }
  if ((cmds & sw::kCmdLiveStart) && s) {
    // (tut2-1220) the driver's stack: LiveStackSize, after a refusal its LiveStackFallback (a second try)
    g_live_start = LiveJob{s->name, g_drv.LiveStack() ? g_drv.LiveStack() : sw::LiveStackSize(s->name), seq, s->idx,
                           g_run, false};
    g_live_start_due.store(true, std::memory_order_relaxed);
  }
  if ((cmds & sw::kCmdLiveAdopt) && s) {
    g_live_adopt = LiveJob{s->name, 0, seq, s->idx, g_run, true};
    g_live_adopt_due.store(true, std::memory_order_relaxed);
    SLOG("sweep live brain i=%d q=%u run=%s script=%s instances>0 (adopt due)", s->idx, unsigned(seq), g_run.c_str(),
         s->name.c_str());
  }
  if ((cmds & sw::kCmdAssist) && s) DoAssist(ctx, base, *s, seq, ped);
  if (cmds & sw::kCmdPanOn) g_pan_rate.store(sw::kPlacePanDegPerS, std::memory_order_relaxed);
  if (cmds & sw::kCmdPulse) quest_xr::SweepPadPulse(kPadA, uint32_t(sw::kPulseMs));
}

// ---- the prop ------------------------------------------------------------------------------------------------------------
struct PropState {
  const char* name;
  bool polled = false;
  std::string last;
};
PropState g_props[2] = {{kProp}, {kPropPlan}};
int64_t g_prop_next_ms = 0;

void HandleTrigger(PPCContext& ctx, uint8_t* base, uint32_t ped, const char* prop, const std::string& v,
                   const sw::Trigger& t) {
  std::vector<sw::Event> ev;
  std::lock_guard<std::mutex> lock(g_mu);
  if ((t.abort || t.ok) && g_drv.Active()) {  // a new value replaces what runs: undo it first
    const sw::Scene* s = g_drv.Current();
    const sw::Scene copy = s ? *s : sw::Scene{};
    const uint32_t seq = g_drv.Seq();
    SLOG("sweep abort %s='%s' q=%u state=%s run=%s", prop, v.c_str(), unsigned(seq), sw::StName(g_drv.State()),
         g_run.c_str());
    const uint32_t cmds = g_drv.Abort(NowMs(), &ev);
    LogEvents(ev);
    ev.clear();
    RunCmds(ctx, base, cmds, s ? &copy : nullptr, seq, ped);
    g_pan_rate.store(0.0f, std::memory_order_relaxed);
  }
  if (t.abort) {
    g_pan_rate.store(0.0f, std::memory_order_relaxed);
  } else if (!t.ok) {
    SLOG("sweep trigger %s='%s' REFUSED (%s)", prop, v.c_str(), t.err.c_str());
  } else {
    const std::string text = ReadText(FilesDir() + "/sweep_plan.tsv");
    const sw::Plan plan = sw::ParsePlan(text);
    const std::string md5 = text.empty() ? std::string() : sw::Md5Hex(text);
    if (t.kind == sw::Kind::kPlan && plan.rows.empty()) {
      SLOG("sweep trigger %s='%s' run=%s REFUSED (PLAN without a readable %s/sweep_plan.tsv: rows 0 bad %d line %d %s)",
           prop, v.c_str(), t.run.c_str(), FilesDir().c_str(), plan.bad, plan.first_bad_line,
           plan.first_bad_why.c_str());
    } else {
      const sw::Batch b = sw::BuildBatch(t, plan, gta4_vr_places::PlaceCount());
      std::string skipped;
      for (const std::string& k : b.skipped) skipped += (skipped.empty() ? "" : ",") + k;
      g_run = t.run;
      g_trigger = t;
      SLOG("%s", sw::ReadyLine(t, b.scenes.size(), plan.rows.size(), plan.bad, md5, skipped).c_str());
      g_drv.Start(b, t.passes, NowMs(), &ev);
      LogEvents(ev);
    }
  }
  g_active.store(g_drv.Active(), std::memory_order_relaxed);
  if (!g_drv.Active()) quest_xr::HitchSceneTag(quest_hitch::SceneTag{}, nullptr);
}

// Both props once a second (two property reads). The value at the first poll is only a baseline.
void PollProp(PPCContext& ctx, uint8_t* base, int64_t now, uint32_t ped) {
  if (now < g_prop_next_ms) return;
  g_prop_next_ms = now + 1000;
  for (int i = 0; i < 2; ++i) {
    PropState& ps = g_props[i];
    const std::string v = PropValue(ps.name);
    if (!ps.polled) {
      ps.polled = true;
      ps.last = v;
      g_save_base[i] = v;  // K2a: the launch value never blocks saves - except this launch's fresh hold (unify-1220)
      const bool fresh = sw::LaunchHoldFresh(v, g_proc_start_s);
      g_save_hold[i].store(fresh, std::memory_order_relaxed);
      g_save_engaged[i].store(sw::SaveEngagedAfterPoll(false, true, false, sw::Trigger{}, fresh), std::memory_order_release);
      g_save_polled[i].store(true, std::memory_order_release);
      if (fresh) {
        int64_t st = 0;
        sw::ParseLaunchHold(v, &st);
        SLOG("sweep baseline %s='%s' = this launch's hold (stamped %lld s before the process start): saves blocked "
             "until it changes", ps.name, v.c_str(), (long long)(g_proc_start_s - st));
      } else if (!v.empty()) {
        SLOG("sweep baseline %s='%s' ignored (set a NEW value)", ps.name, v.c_str());
      }
      if (i == 1) {
        const std::string text = ReadText(FilesDir() + "/sweep_plan.tsv");
        const sw::Plan plan = sw::ParsePlan(text);
        SLOG("sweep armed props=%s,%s plan=%s plan_bad=%d md5=%s places=%d mode=%s built=%s", kProp, kPropPlan,
             text.empty() ? "-" : std::to_string(plan.rows.size()).c_str(), plan.bad,
             text.empty() ? "-" : sw::Md5Hex(text).c_str(), gta4_vr_places::PlaceCount(),
             sw::CutsceneModeName(quest_xr::menu::Setting("cutscenes", -1)), __DATE__ "_" __TIME__);
      }
      continue;
    }
    if (v == ps.last) continue;
    ps.last = v;
    const sw::Trigger t = i == 0 ? sw::ParseTrigger(v, gta4_vr_places::PlaceCount()) : sw::ParseSweepProp(v);
    g_save_hold[i].store(false, std::memory_order_relaxed);  // changed: no longer the launch hold
    g_save_engaged[i].store(
        sw::SaveEngagedAfterPoll(g_save_engaged[i].load(std::memory_order_relaxed), false, true, t),
        std::memory_order_release);
    HandleTrigger(ctx, base, ped, ps.name, v, t);
  }
}

}  // namespace

// IS_PLAYER_PLAYING post-hook (gta4_vr_cheats.cpp sub_825B4CF0), every call; the first call of each game frame works.
void Gta4VrSweepScript(PPCContext& ctx, uint8_t* base) {
  // LIVE (S4): a start / stop due runs on the first call by the right thread, whatever the frame
  if (g_live_start_due.load(std::memory_order_relaxed) || g_live_stop_due.load(std::memory_order_relaxed) ||
      g_live_adopt_due.load(std::memory_order_relaxed)) [[unlikely]] {
    const PPCContext keep = ctx;
    LiveDue(ctx, base);
    ctx = keep;
  }
  static uint32_t last_frame = ~0u;
  const uint32_t frame = Load32(base + kFrameCount);
  if (frame == last_frame) return;
  last_frame = frame;
  const int64_t now = NowMs();
  const uint32_t ped = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
  PollProp(ctx, base, now, ped);
  if (!g_active.load(std::memory_order_relaxed)) return;
  g_script_ticks.fetch_add(1, std::memory_order_relaxed);
  std::vector<sw::Event> ev;
  std::lock_guard<std::mutex> lock(g_mu);
  sw::Obs o = ReadGuest(base, now);
  o.player_valid = ped && (Native(ctx, base, N_DOES_CHAR_EXIST, {ped}) & 0xFF);
  if (o.player_valid) o.player_dead = Native(ctx, base, N_IS_CHAR_DEAD, {ped}) & 0xFF;
  if (g_drv.State() == sw::St::kGate) o.mission = Native(ctx, base, N_GET_MISSION_FLAG) & 0xFF;
  if (g_drv.State() == sw::St::kSetup && g_undo.model_requested)
    o.model_loaded = Native(ctx, base, N_HAS_MODEL_LOADED, {g_undo.model}) & 0xFF;
  if (const sw::Scene* cs = g_drv.Current(); cs && cs->kind == sw::Kind::kLive) {
    if (g_drv.State() == sw::St::kLoad && !cs->brain)
      o.script_loaded = Native(ctx, base, N_HAS_SCRIPT_LOADED, {GuestString(ctx, base, cs->name, 1)}) & 0xFF;
    if (g_drv.State() == sw::St::kPlay || (g_drv.State() == sw::St::kLoad && cs->brain)) {
      o.live_instances =
          int(Native(ctx, base, N_GET_NUMBER_OF_INSTANCES_OF_STREAMED_SCRIPT, {GuestString(ctx, base, cs->name, 1)}));
      if (cs->assist) o.faded = Native(ctx, base, N_IS_SCREEN_FADED_OUT) & 0xFF;
    } else if (g_drv.State() == sw::St::kSettle && g_drv.HelpHold()) {
      // the held script must be gone after the stop: the driver refuses the pass otherwise, and the hold of its
      // thread is released only then
      o.live_instances =
          int(Native(ctx, base, N_GET_NUMBER_OF_INSTANCES_OF_STREAMED_SCRIPT, {GuestString(ctx, base, cs->name, 1)}));
      if (o.live_instances == 0 && g_hold_tid.load(std::memory_order_relaxed)) {
        SLOG("sweep live unhold i=%d q=%u run=%s script=%s thread=%u", cs->idx, unsigned(g_drv.Seq()), g_run.c_str(),
             cs->name.c_str(), unsigned(g_hold_tid.load(std::memory_order_relaxed)));
        g_hold_tid.store(0, std::memory_order_relaxed);
      }
    }
  }
  const sw::Scene* before = g_drv.Current();
  const sw::Scene scene_copy = before ? *before : sw::Scene{};
  const uint32_t seq_before = g_drv.Seq();
  const uint32_t cmds = g_drv.Tick(o, true, &ev);
  LogEvents(ev);
  // (findings 0) The tag of the state this tick reached, before the undo commands: the blocking restore
  // (N_LOAD_SCENE) of a pass that just ended must not be counted as its play phase.
  PublishTag(o);
  // The commands of this tick: the undo part belongs to the pass that just ended (scene_copy / seq_before), the new
  // work to the pass now current (the same one unless the tick moved on).
  const uint32_t undo = cmds & (sw::kCmdClearCut | sw::kCmdExplDelete | sw::kCmdModelFree | sw::kCmdPanOff |
                                sw::kCmdUnfreeze | sw::kCmdLiveStop | sw::kCmdRestore);
  RunCmds(ctx, base, undo, before ? &scene_copy : nullptr, seq_before, ped);
  RunCmds(ctx, base, cmds & ~undo, g_drv.Current(), g_drv.Seq(), ped);
  PublishTag(o);
  {  // Q1: does this hook tick during cutscenes (script ticks vs camera frames)
    static int64_t next = 0;
    static uint32_t ticks0 = 0, cams0 = 0;
    if (!next) next = now + 5000;
    if (now >= next) {
      const uint32_t t = g_script_ticks.load(), c = g_cam_frames.load();
      SLOG("sweep tick hz=%.1f cam_hz=%.1f state=%s q=%u", (t - ticks0) / 5.0, (c - cams0) / 5.0,
           sw::StName(g_drv.State()), unsigned(g_drv.Seq()));
      ticks0 = t;
      cams0 = c;
      next = now + 5000;
    }
  }
  if (!g_drv.Active()) {
    g_active.store(false, std::memory_order_relaxed);
    g_pan_rate.store(0.0f, std::memory_order_relaxed);
    quest_xr::HitchSceneTag(quest_hitch::SceneTag{}, nullptr);
  }
}

// Camera hook (gta4_vr_camera.cpp sub_8223C288), every screen-camera frame: one relaxed load unless a scene runs.
void Gta4VrSweepCamera(uint8_t* base) {
  if (!g_active.load(std::memory_order_relaxed)) [[likely]]
    return;
  g_cam_frames.fetch_add(1, std::memory_order_relaxed);
  std::unique_lock<std::mutex> lock(g_mu, std::try_to_lock);
  if (!lock.owns_lock()) return;  // the script tick holds it (another thread): next frame
  const sw::Obs o = ReadGuest(base, NowMs());
  std::vector<sw::Event> ev;
  const uint32_t cmds = g_drv.Tick(o, false, &ev);  // no native: only kCmdPulse
  LogEvents(ev);
  if (cmds & sw::kCmdPulse) quest_xr::SweepPadPulse(kPadA, uint32_t(sw::kPulseMs));
  PublishTag(o);
}

// PLACE: the head-yaw pan rate (deg/s, 0 = none) for the camera's fake-yaw sweep.
float Gta4VrSweepPanRate() { return g_pan_rate.load(std::memory_order_relaxed); }

// ---- save no-ops while this session's sweep is engaged -------------------------------------------
namespace {
bool SaveBlocked(const char* what) {
  sw::SaveGateIn in;
  in.driver_active = g_active.load(std::memory_order_acquire);
  in.proc_start_s = g_proc_start_s;
  for (int i = 0; i < 2; ++i) {
    in.engaged[i] = g_save_engaged[i].load(std::memory_order_acquire);
    in.hold[i] = g_save_hold[i].load(std::memory_order_relaxed);
    in.polled[i] = g_save_polled[i].load(std::memory_order_acquire);
    if (in.polled[i]) in.baseline[i] = g_save_base[i];
    in.live[i] = PropValue(g_props[i].name);
  }
  const sw::SaveGateOut o = sw::SaveGate(in);
  if (o.blocked) {
    SLOG("sweep save blocked %s reason=%s (%s='%s' %s='%s')", what, o.reason, kProp, in.live[0].c_str(), kPropPlan,
         in.live[1].c_str());
    return true;
  }
  if (o.prop >= 0 && !g_save_leftover_logged.exchange(true, std::memory_order_relaxed))
    SLOG("sweep save allowed: leftover %s='%s' ignored (set before this launch) by %s", g_props[o.prop].name,
         in.live[o.prop].c_str(), what);
  return false;
}
}  // namespace

// DO_AUTO_SAVE (main.sco): li r3,-1; b sub_82242218.
extern "C" void sub_825D32F0(PPCContext& ctx, uint8_t* base) {
  if (SaveBlocked("DO_AUTO_SAVE")) return;
  __imp__sub_825D32F0(ctx, base);
}
// ACTIVATE_SAVE_MENU (ambsavebed.sco): b sub_825D28A8.
extern "C" void sub_825D3210(PPCContext& ctx, uint8_t* base) {
  if (SaveBlocked("ACTIVATE_SAVE_MENU")) return;
  __imp__sub_825D3210(ctx, base);
}
// ACTIVATE_SCRIPTED_CAMS(bool, bool): arg 0 for the scene tag's scr= (a store; the call passes through unchanged).
extern "C" void sub_825DF928(PPCContext& ctx, uint8_t* base) {
  const uint32_t args = Load32(base + ctx.r3.u32 + 8);
  if (args) {
    const bool on = Load32(base + args) != 0;
    g_scripted_cams.store(on, std::memory_order_relaxed);
    quest_sw_script::activated_ms.store(on ? quest_hud::SteadyMs() : 0, std::memory_order_relaxed);
    if (on) {
      const uint32_t tid = g_live_tid.load(std::memory_order_relaxed);
      g_cams_by_live.store(tid && CurThreadId(base) == tid, std::memory_order_relaxed);
    }
  }
  __imp__sub_825DF928(ctx, base);
}

// ---- LIVE (S4) gate wraps: the LIVE row's own thread's polls about the player, for the assist --------------------------
// Off (no LIVE script running): one relaxed load, then the game's handler. On: the handler runs unchanged, then the
// arguments and the answer are reported (try_lock: a poll is dropped rather than waited for). A kControl assist makes
// the next IS_CONTROL_PRESSED / _JUST_PRESSED poll of that (pad, control) by the LIVE thread answer true, once.
namespace {
bool LiveCaller(const uint8_t* base) {
  const uint32_t tid = g_live_tid.load(std::memory_order_relaxed);
  return tid && CurThreadId(base) == tid;
}
uint32_t ResultSlot(const uint8_t* base, uint32_t call_ctx) { return Load32(base + call_ctx); }
bool Answer(const uint8_t* base, uint32_t call_ctx) {
  const uint32_t r = ResultSlot(base, call_ctx);
  return r && (Load32(base + r) & 0xFF) != 0;
}
void Report(const sw::Poll& p) {
  std::unique_lock<std::mutex> lock(g_mu, std::try_to_lock);
  if (lock.owns_lock()) g_drv.OnPoll(p);
}
// LOCATE_CHAR_* (ped, x, y, [z,] rx, ry, [rz,] marker) / LOCATE_CAR_* (car, ...)
void LocateWrap(PPCContext& ctx, uint8_t* base, GuestFn imp, const char* native, bool three_d, bool car_subject) {
  if (!g_live_tid.load(std::memory_order_relaxed)) [[likely]] {
    imp(ctx, base);
    return;
  }
  const uint32_t cc = ctx.r3.u32;
  const bool live = LiveCaller(base);
  imp(ctx, base);
  if (!live) return;
  const uint32_t a = Load32(base + cc + 8);
  const uint32_t subject = Load32(base + a);
  if (!car_subject && subject != gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed)) return;
  sw::Poll p;
  p.kind = sw::GateKind::kLocate;
  p.native = native;
  p.x = LoadF(base + a + 4);
  p.y = LoadF(base + a + 8);
  p.has_z = three_d;
  p.z = three_d ? LoadF(base + a + 12) : 0.0;
  p.car_subject = car_subject;
  p.handle = car_subject ? subject : 0;
  p.result = Answer(base, cc);
  p.now_ms = NowMs();
  if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)) Report(p);
}
// LOCATE_CHAR_*_CHAR_2D / LOCATE_CHAR_*_CAR_2D (ped, other char / car, rx, ry, marker)
void EntityLocateWrap(PPCContext& ctx, uint8_t* base, GuestFn imp, const char* native, sw::EntityTarget target) {
  if (!g_live_tid.load(std::memory_order_relaxed)) [[likely]] {
    imp(ctx, base);
    return;
  }
  const uint32_t cc = ctx.r3.u32;
  const bool live = LiveCaller(base);
  imp(ctx, base);
  if (!live) return;
  const uint32_t a = Load32(base + cc + 8);
  if (Load32(base + a) != gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed)) return;
  sw::Poll p;
  p.kind = sw::GateKind::kLocate;
  p.native = native;
  p.target = target;
  p.handle = Load32(base + a + 4);
  p.result = Answer(base, cc);
  p.now_ms = NowMs();
  if (p.handle) Report(p);
}
// IS_CHAR_IN_CAR / IS_CHAR_SITTING_IN_CAR (ped, car)
void InCarWrap(PPCContext& ctx, uint8_t* base, GuestFn imp, const char* native) {
  if (!g_live_tid.load(std::memory_order_relaxed)) [[likely]] {
    imp(ctx, base);
    return;
  }
  const uint32_t cc = ctx.r3.u32;
  const bool live = LiveCaller(base);
  imp(ctx, base);
  if (!live) return;
  const uint32_t a = Load32(base + cc + 8);
  if (Load32(base + a) != gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed)) return;
  sw::Poll p;
  p.kind = sw::GateKind::kInCar;
  p.native = native;
  p.handle = Load32(base + a + 4);
  p.result = Answer(base, cc);
  p.now_ms = NowMs();
  if (p.handle) Report(p);
}
}  // namespace

// IS_CONTROL_PRESSED / IS_CONTROL_JUST_PRESSED (pad, control), IS_BUTTON_PRESSED / IS_BUTTON_JUST_PRESSED (pad, button;
// handle bit 15 set: a button, never the same gate as the control of that number). NOT a hook of its own: the strong
// hooks sub_825D1B88 / sub_825D1BD0 / sub_825D1AF8 / sub_825D1B40 live in glue/.../gta4_input_hooks.cpp (Touch pad /
// parachute forcing, same LibertyRecomp target: a second definition here does not link). They call this observer at
// their end, after the game's handler and their own forcing (kind 0..3 = the order above), on the caller's thread: the
// answer seen here is what the script will read; a forced assist press only fills a still-false result.
void Gta4VrSweepControlPoll(uint8_t* base, uint32_t call_context, int kind) {
  if (!g_live_tid.load(std::memory_order_relaxed)) [[likely]] return;
  if (kind < 0 || kind > 3 || !LiveCaller(base)) return;
  static const char* const kNative[4] = {"IS_CONTROL_PRESSED", "IS_CONTROL_JUST_PRESSED", "IS_BUTTON_PRESSED",
                                         "IS_BUTTON_JUST_PRESSED"};
  const bool button = kind >= 2;
  const char* native = kNative[kind];
  const uint32_t cc = call_context;
  const uint32_t a = Load32(base + cc + 8);
  const uint32_t handle = (Load32(base + a) & 0xFFFFu) << 16 | (Load32(base + a + 4) & 0x7FFFu) | (button ? 0x8000u : 0u);
  sw::Poll p;
  p.kind = sw::GateKind::kControl;
  p.native = native;
  p.handle = handle;
  p.result = Answer(base, cc);
  p.now_ms = NowMs();
  if (!p.result && g_force_control.load(std::memory_order_relaxed) == handle + 1 &&
      p.now_ms < g_force_until.load(std::memory_order_relaxed)) {
    if (const uint32_t r = ResultSlot(base, cc)) Store32(base + r, 1);  // the assist's one press
    g_force_control.store(0, std::memory_order_relaxed);
    p.result = true;
    SLOG("sweep live press %s pad=%u %s=%u", native, unsigned(handle >> 16), button ? "button" : "control",
         unsigned(handle & 0x7FFFu));
  }
  Report(p);
}

#define SWEEP_LOCATE(fn, name, d3, car)                                                       \
  extern "C" void fn(PPCContext& ctx, uint8_t* base) { LocateWrap(ctx, base, __imp__##fn, name, d3, car); }
SWEEP_LOCATE(sub_825C2B10, "LOCATE_CHAR_ANY_MEANS_3D", true, false)
SWEEP_LOCATE(sub_825C25B8, "LOCATE_CHAR_ANY_MEANS_2D", false, false)
SWEEP_LOCATE(sub_825C2B20, "LOCATE_CHAR_ON_FOOT_3D", true, false)
SWEEP_LOCATE(sub_825C2630, "LOCATE_CHAR_ON_FOOT_2D", false, false)
SWEEP_LOCATE(sub_825C2B30, "LOCATE_CHAR_IN_CAR_3D", true, false)
SWEEP_LOCATE(sub_825C26A8, "LOCATE_CHAR_IN_CAR_2D", false, false)
SWEEP_LOCATE(sub_82598E50, "LOCATE_CAR_3D", true, true)
SWEEP_LOCATE(sub_82598DD8, "LOCATE_CAR_2D", false, true)
#undef SWEEP_LOCATE
#define SWEEP_ENTITY_LOCATE(fn, name, target)                                                  \
  extern "C" void fn(PPCContext& ctx, uint8_t* base) {                                         \
    EntityLocateWrap(ctx, base, __imp__##fn, name, sw::EntityTarget::target);                  \
  }
SWEEP_ENTITY_LOCATE(sub_825C2720, "LOCATE_CHAR_ANY_MEANS_CHAR_2D", kChar)
SWEEP_ENTITY_LOCATE(sub_825C2790, "LOCATE_CHAR_ON_FOOT_CHAR_2D", kChar)
SWEEP_ENTITY_LOCATE(sub_825C2800, "LOCATE_CHAR_IN_CAR_CHAR_2D", kChar)
SWEEP_ENTITY_LOCATE(sub_825C2870, "LOCATE_CHAR_ANY_MEANS_CAR_2D", kCar)
SWEEP_ENTITY_LOCATE(sub_825C28E0, "LOCATE_CHAR_ON_FOOT_CAR_2D", kCar)
SWEEP_ENTITY_LOCATE(sub_825C2950, "LOCATE_CHAR_IN_CAR_CAR_2D", kCar)
#undef SWEEP_ENTITY_LOCATE
extern "C" void sub_825C24A0(PPCContext& ctx, uint8_t* base) {
  InCarWrap(ctx, base, __imp__sub_825C24A0, "IS_CHAR_IN_CAR");
}
extern "C" void sub_825C41F8(PPCContext& ctx, uint8_t* base) {
  InCarWrap(ctx, base, __imp__sub_825C41F8, "IS_CHAR_SITTING_IN_CAR");
}
// ADD_BLIP_FOR_COORD (x, y, z, &blip): the LIVE thread's objective markers
extern "C" void sub_825DCDF8(PPCContext& ctx, uint8_t* base) {
  if (!g_live_tid.load(std::memory_order_relaxed)) [[likely]] {
    __imp__sub_825DCDF8(ctx, base);
    return;
  }
  const uint32_t cc = ctx.r3.u32;
  const bool live = LiveCaller(base);
  __imp__sub_825DCDF8(ctx, base);
  if (!live) return;
  const uint32_t a = Load32(base + cc + 8);
  const double x = LoadF(base + a), y = LoadF(base + a + 4), z = LoadF(base + a + 8);
  std::unique_lock<std::mutex> lock(g_mu, std::try_to_lock);
  if (lock.owns_lock()) g_drv.OnBlip(x, y, z, NowMs());
}

// ---- (tut2-1220) the LIVE proof wraps: the row's own help keys and camera positions; the endhelp hold -----------------
// PRINT_HELP / PRINT_HELP_FOREVER (key), SET_CAM_POS (cam, x, y, z) and IS_THIS_HELP_MESSAGE_BEING_DISPLAYED (key) have
// no other definition in the tree (source scan; quest/tools/nd/link_check.py). Off (no LIVE script running): one
// relaxed load, then the game's handler. On: only the LIVE thread's own calls are reported, under g_mu (blocking: these
// are rare and the proof needs every one; none of these four natives is ever called by this file, so the lock is never
// taken twice by one thread). The help key is read where the handler reads it (arg 0, a guest C string).
namespace {
std::string GuestKey(const uint8_t* base, uint32_t p) {
  if (!p) return {};
  return sw::HelpKeyFrom(reinterpret_cast<const char*>(base + p), sw::kMaxHelpKey + 1);
}
void HelpWrap(PPCContext& ctx, uint8_t* base, GuestFn imp, bool forever) {
  if (!g_live_tid.load(std::memory_order_relaxed)) [[likely]] {
    imp(ctx, base);
    return;
  }
  const uint32_t cc = ctx.r3.u32;
  const bool live = LiveCaller(base);
  const std::string key = live ? GuestKey(base, Load32(base + Load32(base + cc + 8))) : std::string();
  imp(ctx, base);
  if (!live) return;
  const int64_t now = NowMs();
  std::lock_guard<std::mutex> lock(g_mu);
  const std::string k = key.empty() ? std::string("?") : key;
  const int n = g_drv.OnHelp(k, now);
  const sw::Scene* s = g_drv.Current();
  if (n && s)
    SLOG("%s", sw::LiveHelpLine(*s, g_drv.Pass(), g_drv.Seq(), g_run, n, k, forever, g_drv.LiveCamOn(),
                                now - g_drv.Times().play).c_str());
}
}  // namespace

// PRINT_HELP(key) / PRINT_HELP_FOREVER(key)
extern "C" void sub_825DC9D8(PPCContext& ctx, uint8_t* base) { HelpWrap(ctx, base, __imp__sub_825DC9D8, false); }
extern "C" void sub_825DCA68(PPCContext& ctx, uint8_t* base) { HelpWrap(ctx, base, __imp__sub_825DCA68, true); }

// SET_CAM_POS(cam, x, y, z): the LIVE thread's camera positions (the camera-on line's pos=, campos lines)
extern "C" void sub_825DFA58(PPCContext& ctx, uint8_t* base) {
  if (!g_live_tid.load(std::memory_order_relaxed)) [[likely]] {
    __imp__sub_825DFA58(ctx, base);
    return;
  }
  const uint32_t cc = ctx.r3.u32;
  const bool live = LiveCaller(base);
  double p[3] = {0, 0, 0};
  if (live) {
    const uint32_t a = Load32(base + cc + 8);
    for (int i = 0; i < 3; ++i) p[i] = LoadF(base + a + 4 + 4 * uint32_t(i));
  }
  __imp__sub_825DFA58(ctx, base);
  if (!live) return;
  const int64_t now = NowMs();
  std::lock_guard<std::mutex> lock(g_mu);
  const int n = g_drv.OnCamPos(p[0], p[1], p[2], now);
  const sw::Scene* s = g_drv.Current();
  if (n && s)
    SLOG("%s", sw::LiveCamPosLine(*s, g_drv.Pass(), g_drv.Seq(), g_run, n, g_drv.LiveCams(), g_drv.LiveCamOn(), p[0],
                                  p[1], p[2], now - g_drv.Times().play).c_str());
}

// IS_THIS_HELP_MESSAGE_BEING_DISPLAYED(key): the endhelp hold (Driver::OnHelpPoll). A row with endhelp=<KEY> ends when
// that help of its thread is gone; from then on the thread's polls of that key answer true until it is terminated, so
// the script never reaches the code after the wait (romanblips: cameras off, then its friend-mission pass + autosave
// request in the same frame).
extern "C" void sub_825DCB08(PPCContext& ctx, uint8_t* base) {
  const uint32_t hold_tid = g_hold_tid.load(std::memory_order_acquire);
  if (!g_live_tid.load(std::memory_order_relaxed) && !hold_tid) [[likely]] {
    __imp__sub_825DCB08(ctx, base);
    return;
  }
  const uint32_t cc = ctx.r3.u32;
  if (hold_tid && CurThreadId(base) == hold_tid) {  // the held thread: no driver call, no lock
    const std::string key = GuestKey(base, Load32(base + Load32(base + cc + 8)));
    __imp__sub_825DCB08(ctx, base);
    if (!key.empty() && sw::SameKey(key, g_hold_key))
      if (const uint32_t r = ResultSlot(base, cc)) Store32(base + r, 1);
    return;
  }
  const bool live = LiveCaller(base);
  const std::string key = live ? GuestKey(base, Load32(base + Load32(base + cc + 8))) : std::string();
  __imp__sub_825DCB08(ctx, base);
  if (!live || key.empty()) return;
  const bool shown = Answer(base, cc);
  const int64_t now = NowMs();
  int h = 0;
  {
    std::lock_guard<std::mutex> lock(g_mu);
    h = g_drv.OnHelpPoll(key, shown, now);
    if (h == 2) {  // the hold's start: keyed to this thread from now on (DoLiveStop clears g_live_tid)
      std::snprintf(g_hold_key, sizeof(g_hold_key), "%s", key.c_str());
      g_hold_tid.store(CurThreadId(base), std::memory_order_release);
    }
    const sw::Scene* s = g_drv.Current();
    if (h == 2 && s)
      SLOG("%s", sw::LiveHoldLine(*s, g_drv.Pass(), g_drv.Seq(), g_run, key, now - g_drv.Times().play).c_str());
  }
  if (h && !shown)
    if (const uint32_t r = ResultSlot(base, cc)) Store32(base + r, 1);
}
