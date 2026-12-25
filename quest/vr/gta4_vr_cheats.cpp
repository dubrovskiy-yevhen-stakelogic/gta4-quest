// VR menu cheats through the game's own script natives (after an earlier port's
// vr_cheats.h).
//
// Natives (TU8 360, from the registration calls sub_82845600(name, handler) in
// the generated code; table): handler(r3 = scrNativeCallContext*), context {+0
// return pointer, +4 argument count, +8 argument pointer}, 4-byte arguments
// (checked in GET_PLAYER_ID, GET_PLAYER_CHAR and ADD_ARMOUR_TO_CHAR).
//
// Where it runs: a post-hook of the IS_PLAYER_PLAYING native, which the story
// scripts call every frame, i.e. on the game thread inside a script update with
// that script as the active thread (the same place the game's own scripts call
// these natives). At most once per 50 ms.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>

#include <android/log.h>
#include <sys/system_properties.h>
#include <unistd.h>  // gettid (ACTIONS)

#include "gta4_init.h"
#include "gta4_vr_arm_state.h"  // g_arm_rdr_on / g_player_weapon
#include "gta4_vr_arm_fweapon.h"  // F1 fix: debug.gta4.vr_arm_fweapon (unattended test weapon)
#include "gta4_vr_body_logic.h"  // HEAD-HIDE H0: head::ResolveHeadSubtree (the neck subtree)
#include "gta4_vr_loco.h"
#include "gta4_vr_car_rigid.h"  // g_spine_index
#include "gta4_vr_player.h"
#include "gta4_vr_spawn.h"
#include "gta4_vr_swim.h"  // SWIM STROKES
#include "gta4_vr_time_logic.h"  // VR TIME CHEAT
#include "quest_hud.h"
#include "xr_theater_logic.h"  // VR-HUD2 A: quest_theater::PublishBase
#include "quest_menu.h"
#include "quest_test_prop.h"  // debug.gta4.cheat launch baseline (EdgeProp)

uint32_t Gta4VrIkHits(int hook);
// VR TIME CHEAT (gta4_native_hooks.cpp, the weather update hook sub_8244A660): for the GTA4Time lines.
uint32_t QuestWeatherFixFlips();
bool QuestForceHourOwned();
bool QuestTimeWeatherFixOn();
void Gta4VrIkLogWatch();
// gta4_vr_ghost.cpp (GHOST BENCH): props, S records and the replay's per-frame car pose (script phase, before
// physics); the first call of each game frame works, the rest return after one load.
void Gta4VrGhostScript(PPCContext& ctx, uint8_t* base);
// gta4_vr_sweep.cpp (CUTSWEEP, debug.gta4.cutsweep): the scene sweep driver; the first call of each game frame works
// (idle: one prop read a second), not throttled.
void Gta4VrSweepScript(PPCContext& ctx, uint8_t* base);
// gta4_vr_hands.cpp (C8 PHYSICAL HANDS, VR menu phys_hands, default OFF): every call; works once per VR hands frame.
void Gta4VrHandsScript(PPCContext& ctx, uint8_t* base);
// WPN P1 HOLSTERS (quest/vr/gta4_vr_holsters.cpp): RDR1 body holsters (VR menu holsters, default ON).
void Gta4VrHolstersScript(PPCContext& ctx, uint8_t* base);
// gta4_vr_bookmark.cpp (VR BOOKMARKS): props / restore state machine every tick; the two CHEATS rows.
void Gta4VrBookmarkTick(PPCContext& ctx, uint8_t* base);
std::string Gta4VrBookmarkAction(PPCContext& ctx, uint8_t* base, const std::string& key, int option);

namespace {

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

// Native call frame on guest scratch below the hook's stack pointer (the earlier port
// port): s = (r1 - 1024) & ~15: return slot s..s+15, the context at s+16,
// arguments s+32..s+95, out-parameters from s+96; the handler runs with
// r1 = s - 256.
uint32_t FrameBase(const PPCContext& ctx) { return (ctx.r1.u32 - 1024u) & ~15u; }
uint32_t Scratch(const PPCContext& ctx, uint32_t offset) { return FrameBase(ctx) + 96u + offset; }
uint32_t Native(PPCContext& ctx, uint8_t* base, GuestFn handler,
                std::initializer_list<uint32_t> args = {}) {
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

// Handlers (name -> sub_ address).
#define N_GET_PLAYER_ID sub_825B5910
#define N_IS_PLAYER_CONTROL_ON sub_825B56B0
#define N_CONVERT_INT_TO_PLAYERINDEX sub_825B5960
#define N_GET_PLAYER_CHAR sub_825B6C38
#define N_GET_CURRENT_CHAR_WEAPON sub_82581CB8  // (ped, int* weapon) -> sub_82580748 (gta4_recomp.40.cpp:60981)
#define N_DOES_CHAR_EXIST sub_825C4B28
#define N_IS_CHAR_DEAD sub_825C2EE8
#define N_SET_CHAR_HEALTH sub_825C3230
#define N_GET_CHAR_HEALTH sub_825CDB50
#define N_ADD_ARMOUR_TO_CHAR sub_825C37D8
#define N_GIVE_WEAPON_TO_CHAR sub_825814B8
// F1 fix (gta4_vr_arm_fweapon.h): HAS_CHAR_GOT_WEAPON(ped, weapon) 0x82581400, SET_CURRENT_CHAR_WEAPON(ped, weapon,
// bool) 0x82581390 (TU8 handler addresses; 3 arguments: gta4_recomp.40.cpp:59560 reads +0 / +4 / +8).
#define N_HAS_CHAR_GOT_WEAPON sub_82581400
// quest/xr/quest_hud.h AMMO ON GUN: GET_AMMO_IN_CLIP(ped, weapon, int*) 0x82581D80 and
// GET_AMMO_IN_CHAR_WEAPON(ped, weapon, int*) 0x82581D00 (TU8 handler addresses; 3 arguments:
// gta4_recomp.40.cpp:61024 / :61106 read +0 / +4 / +8).
#define N_GET_AMMO_IN_CLIP sub_82581D80
#define N_GET_AMMO_IN_CHAR_WEAPON sub_82581D00
#define N_SET_CURRENT_CHAR_WEAPON sub_82581390
#define N_ADD_SCORE sub_825B4620
#define N_CLEAR_WANTED_LEVEL sub_825B49E8
#define N_ALTER_WANTED_LEVEL sub_825B4690
#define N_APPLY_WANTED_LEVEL_CHANGE_NOW sub_825B46E8
#define N_SET_CHAR_INVINCIBLE sub_825C85E8
#define N_SET_PLAYER_INVINCIBLE sub_825B5E80
#define N_FORCE_WEATHER_NOW sub_825D3A98
#define N_RELEASE_WEATHER sub_825D3208
#define N_SET_TIME_OF_DAY sub_8257E6F0  // (hour, minute) on the real clock (as gta4_vr_ghost.cpp)
#define N_IS_CHAR_IN_ANY_CAR sub_825C2528
#define N_IS_PED_RAGDOLL sub_825C72C8
#define N_IS_CHAR_IN_AIR sub_825C5C30
#define N_IS_CHAR_SWIMMING sub_825C62A0
#define N_GET_CAR_CHAR_IS_USING sub_825CE2C0
#define N_IS_PLAYER_TARGETTING_ANYTHING sub_825B52A8
#define N_FIX_CAR sub_8259C3A8
#define N_SET_CAR_HEALTH sub_82599240
#define N_SET_ENGINE_HEALTH sub_8259C880
#define N_SET_PETROL_TANK_HEALTH sub_8259C8F8
// C9 / C2 follow-up unattended check only (setprop debug.gta4.cheat cheat_test_ped; no menu row): a standing ped ahead.
#define N_GET_CHAR_COORDINATES sub_825CDA98  // (ped, float* x, float* y, float* z)
#define N_GET_CHAR_HEADING sub_825CDB10      // (ped, float* heading deg)
#define N_CREATE_RANDOM_CHAR sub_825CDBC0    // (float x, float y, float z, Ped* out)
#define N_TASK_STAND_STILL sub_825AE3C8      // (ped, int ms)
#define N_SET_BLOCKING_OF_NON_TEMPORARY_EVENTS sub_825C6F00  // (ped, bool)
// VR bug 1 unattended check only (setprop debug.gta4.cheat cheat_ragdoll_self[:ms]; no menu row): the player knocked down by
// SWITCH_PED_TO_RAGDOLL (gta4_vr_hands.cpp uses the same native on peds; -> sub_825CC168).
#define N_SWITCH_PED_TO_RAGDOLL sub_825CD150  // (ped, min ms, max ms, type, bool, bool, bool)

float LoadF(const uint8_t* p);  // below (big-endian float)

struct Player {
  uint32_t index = 0, ped = 0;
  bool valid = false;
};
Player CurrentPlayer(PPCContext& ctx, uint8_t* base) {
  Player p;
  const uint32_t id = Native(ctx, base, N_GET_PLAYER_ID);
  p.index = Native(ctx, base, N_CONVERT_INT_TO_PLAYERINDEX, {id});
  const uint32_t out = Scratch(ctx, 0);
  Store32(base + out, 0);
  Native(ctx, base, N_GET_PLAYER_CHAR, {p.index, out});
  p.ped = Load32(base + out);
  p.valid = p.ped && (Native(ctx, base, N_DOES_CHAR_EXIST, {p.ped}) & 0xFF) &&
            !(Native(ctx, base, N_IS_CHAR_DEAD, {p.ped}) & 0xFF);
  return p;
}

// eWeapon (GTA IV): 1 bat, 3 knife, 4 grenade, 5 molotov, 7 pistol, 9 desert
// eagle, 10 pump shotgun, 11 combat shotgun, 12 micro SMG, 13 SMG, 14 AK-47,
// 15 M4, 16 sniper rifle, 17 combat sniper, 18 rocket launcher.
struct WeaponGift {
  uint32_t weapon, ammo;
};
const WeaponGift kWeapons1[] = {{1, 1},  {7, 300},  {10, 100}, {12, 600},
                                {14, 600}, {16, 100}, {4, 25},  {18, 10}};
const WeaponGift kWeapons2[] = {{3, 1},  {9, 300},  {11, 100}, {13, 600},
                                {15, 600}, {17, 100}, {5, 25},  {18, 10}};

// ---- VR TIME CHEAT ----------------------
// The game words (CClock / CWeather, see gta4_vr_time_logic.h); GET_CURRENT_WEATHER for the dominant weather.
#define N_GET_CURRENT_WEATHER sub_825D5048
constexpr uint32_t kClockSecond = 0x82DF3918u, kClockMinute = 0x82DF391Cu, kClockMinuteOvr = 0x82DF3920u;
constexpr uint32_t kClockHour = 0x82DF3924u, kClockHourOvr = 0x82DF3928u;
constexpr uint32_t kWeatherInterp = 0x82FEFD58u, kWeatherListIndex = 0x82FEFD5Cu, kWeatherForced = 0x82FEFD64u;
constexpr uint32_t kWeatherNext = 0x82FEFD68u, kWeatherPrev = 0x82FEFD6Cu;
std::string PropText(const char* name) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? std::string(text) : std::string();
}
int DominantWeather(PPCContext& ctx, uint8_t* base) {
  const uint32_t o = Scratch(ctx, 40);
  Store32(base + o, 0xFFFFFFFFu);
  Native(ctx, base, N_GET_CURRENT_WEATHER, {o});
  return int32_t(Load32(base + o));
}
void StoreFloat(uint8_t* p, float f) { Store32(p, Bits(f)); }

// SET GAME TIME: SET_TIME_OF_DAY(h, 0) once on the real clock (lamps, sun, sky, timecycle together; the clock runs on),
// the weather of the moment kept (no step now; the next one at the next full game hour), the TIME OF DAY row back to
// GAME CLOCK so it does not hold the sky against the new clock.
std::string SetGameTime(PPCContext& ctx, uint8_t* base, int option) {
  const int was_h = int32_t(Load32(base + kClockHour)), was_m = int32_t(Load32(base + kClockMinute));
  const int dominant = DominantWeather(ctx, base);
  const int forced = int32_t(Load32(base + kWeatherForced));
  const std::string prop_fh = PropText("debug.gta4.force_hour");
  const int menu_fh = quest_xr::menu::Setting("force_hour", -1);
  const gta4_vr_time::TimePlan plan = gta4_vr_time::PlanSetTime(option, menu_fh, !prop_fh.empty(), quest_xr::menu::Setting("weather", -1),
                                            forced, dominant);
  Native(ctx, base, N_SET_TIME_OF_DAY, {uint32_t(plan.hour), uint32_t(plan.minute)});
  if (plan.keep_weather) {
    Native(ctx, base, N_FORCE_WEATHER_NOW, {uint32_t(plan.keep_id)});
    Native(ctx, base, N_RELEASE_WEATHER);
    StoreFloat(base + kWeatherInterp, plan.interp_after);
  }
  bool reset_ok = false;
  if (plan.reset_force_hour_row) reset_ok = quest_xr::menu::SetAndSave("force_hour", 0, "SET GAME TIME");
  char text[96];
  std::snprintf(text, sizeof(text), "GAME TIME %02d:%02d: SET%s%s", plan.hour, plan.minute,
                plan.keep_weather ? ", WEATHER KEPT" : "", reset_ok ? ", TIME OF DAY = GAME CLOCK" : "");
  std::string done = text;
  if (plan.prop_holds_sky) done += " (debug.gta4.force_hour HOLDS THE SKY)";
  __android_log_print(ANDROID_LOG_WARN, "GTA4Time",
                      "SET GAME TIME option %d -> %02d:%02d (was %02d:%02d) weather dominant %d forced %d menu %d -> "
                      "%s (interp %.3f) force_hour menu %d prop '%s' -> %s",
                      option, plan.hour, plan.minute, was_h, was_m, dominant, forced,
                      quest_xr::menu::Setting("weather", -1), plan.keep_weather ? "KEPT" : "left (forced / unknown)",
                      plan.interp_after, menu_fh, prop_fh.c_str(),
                      plan.reset_force_hour_row ? (reset_ok ? "row GAME CLOCK" : "row reset FAILED") : "row untouched");
  return done;
}

// GTA4Time diagnostics (20 Hz sampling at the cheats tick, game thread): a line every 10 s with the clock, the overrides,
// the weather words and the weather steps / dominant changes of the last 60 s, and a line at every weather step. The
// headset check judges "the weather does not jump" from them (gta4_vr_time_logic.h WeatherCalm).
void TimeDiag(uint8_t* base, bool player_valid, int64_t now) {
  static gta4_vr_time::WeatherWatch watch;
  static int64_t next_line = 0, last_step_line = 0;
  if (!player_valid) return;
  const int prev = int32_t(Load32(base + kWeatherPrev)), nxt = int32_t(Load32(base + kWeatherNext));
  const float interp = LoadF(base + kWeatherInterp);
  const int dominant = interp < 0.5f ? prev : nxt;  // GET_CURRENT_WEATHER's rule, no native call at 20 Hz
  const int h = int32_t(Load32(base + kClockHour)), m = int32_t(Load32(base + kClockMinute));
  const int sec = int32_t(Load32(base + kClockSecond));
  const int ho = int32_t(Load32(base + kClockHourOvr)), mo = int32_t(Load32(base + kClockMinuteOvr));
  quest_xr::menu::SetGameClock(h * 60 + m);
  const bool step = watch.Observe(now, prev, nxt, interp, dominant);
  const int steps60 = watch.StepsLastMinute(now), changes60 = watch.ChangesLastMinute(now);
  if (step && now - last_step_line >= 500) {
    last_step_line = now;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Time", "weather step at %02d:%02d:%02d ovr %d:%d: prev %d next %d interp %.3f "
                        "list %d (steps60 %d)", h, m, sec, ho, mo, prev, nxt, interp,
                        int32_t(Load32(base + kWeatherListIndex)), steps60);
  }
  if (now < next_line) return;
  next_line = now + 10000;
  __android_log_print(ANDROID_LOG_WARN, "GTA4Time",
                      "clock %02d:%02d:%02d ovr %d:%d | weather prev %d next %d interp %.3f dom %d forced %d list %d | "
                      "steps60 %d changes60 %d total %d/%d %s | force_hour menu %d prop '%s' owned %d wfix %d flips %u | "
                      "weather menu %d",
                      h, m, sec, ho, mo, prev, nxt, interp, dominant, int32_t(Load32(base + kWeatherForced)),
                      int32_t(Load32(base + kWeatherListIndex)), steps60, changes60, watch.total_steps(),
                      watch.total_changes(), gta4_vr_time::WeatherCalm(steps60) ? "CALM" : "JUMPING",
                      quest_xr::menu::Setting("force_hour", -1), PropText("debug.gta4.force_hour").c_str(),
                      int(QuestForceHourOwned()), int(QuestTimeWeatherFixOn()), QuestWeatherFixFlips(),
                      quest_xr::menu::Setting("weather", -1));
}

void RunAction(PPCContext& ctx, uint8_t* base, const Player& p, const std::string& key,
               int option) {
  std::string done;
  if (!p.valid) {
    quest_xr::menu::CheatDone("NO PLAYER NOW");
    return;
  }
  if (key == "cheat_heal") {
    Native(ctx, base, N_SET_CHAR_HEALTH, {p.ped, 200});
    Native(ctx, base, N_ADD_ARMOUR_TO_CHAR, {p.ped, 100});
    done = "HEALTH AND ARMOR: DONE";
  } else if (key == "cheat_weapons") {
    const WeaponGift* set = option == 0 ? kWeapons1 : kWeapons2;
    for (int i = 0; i < 8; ++i)
      Native(ctx, base, N_GIVE_WEAPON_TO_CHAR, {p.ped, set[i].weapon, set[i].ammo, 0});
    done = option == 0 ? "WEAPONS SET 1: DONE" : "WEAPONS SET 2: DONE";
  } else if (key == "cheat_money") {
    Native(ctx, base, N_ADD_SCORE, {p.index, 10000});
    done = "MONEY +10000: DONE";
  } else if (key == "cheat_wanted") {
    if (option == 0) {
      Native(ctx, base, N_CLEAR_WANTED_LEVEL, {p.index});
      done = "WANTED LEVEL CLEARED";
    } else {
      // HUD-STARS 1220 unattended check only (setprop debug.gta4.cheat cheat_wanted:1N, N 1..6; no menu row): level N.
      // The menu's option 1 (and anything else) stays the old 6 stars.
      const uint32_t level = option >= 11 && option <= 16 ? uint32_t(option - 10) : 6u;
      Native(ctx, base, N_ALTER_WANTED_LEVEL, {p.index, level});
      Native(ctx, base, N_APPLY_WANTED_LEVEL_CHANGE_NOW, {p.index});
      done = "WANTED LEVEL RAISED";
    }
  } else if (key == "cheat_fix_car") {
    if (Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {p.ped}) & 0xFF) {
      const uint32_t out = Scratch(ctx, 4);
      Store32(base + out, 0);
      Native(ctx, base, N_GET_CAR_CHAR_IS_USING, {p.ped, out});
      const uint32_t car = Load32(base + out);
      if (car) {
        Native(ctx, base, N_FIX_CAR, {car});
        Native(ctx, base, N_SET_CAR_HEALTH, {car, 1000});
        Native(ctx, base, N_SET_ENGINE_HEALTH, {car, Bits(1000.0f)});
        Native(ctx, base, N_SET_PETROL_TANK_HEALTH, {car, Bits(1000.0f)});
        done = "VEHICLE FIXED";
      }
    }
    if (done.empty()) done = "NOT IN A VEHICLE";
  }
  // C9 check (vrc9_check.sh LT phase): a ped 5 m ahead, 25 deg right, standing 60 s. VR bug 3: cheat_test_ped_free =
  // the same ped WITHOUT SET_BLOCKING_OF_NON_TEMPORARY_EVENTS / TASK_STAND_STILL (that ped can never fight back: the
  // fist's fight / flee check needs a free one).
  else if (key == "cheat_test_ped" || key == "cheat_test_ped_free") {
    const bool free_ped = key == "cheat_test_ped_free";
    const uint32_t xyz = Scratch(ctx, 16), hd = Scratch(ctx, 28), out = Scratch(ctx, 32);
    std::memset(base + xyz, 0, 24);
    Native(ctx, base, N_GET_CHAR_COORDINATES, {p.ped, xyz, xyz + 4, xyz + 8});
    Native(ctx, base, N_GET_CHAR_HEADING, {p.ped, hd});
    const float x = LoadF(base + xyz), y = LoadF(base + xyz + 4), z = LoadF(base + xyz + 8), h = LoadF(base + hd);
    const float a = (h - 25.0f) * 0.01745329f;  // GTA IV heading: 0 = +y, counter-clockwise; forward (-sin, cos)
    const float px = x - std::sin(a) * 5.0f, py = y + std::cos(a) * 5.0f;
    uint32_t ped = 0;
    if (std::isfinite(px) && std::isfinite(py) && std::isfinite(z)) {
      Native(ctx, base, N_CREATE_RANDOM_CHAR, {Bits(px), Bits(py), Bits(z), out});
      ped = Load32(base + out);
    }
    if (ped && !free_ped) {
      Native(ctx, base, N_SET_BLOCKING_OF_NON_TEMPORARY_EVENTS, {ped, 1});
      Native(ctx, base, N_TASK_STAND_STILL, {ped, 60000});
    }
    char text[160];
    std::snprintf(text, sizeof(text), "TEST PED%s %u AT %.1f %.1f %.1f (PLAYER %.1f %.1f HEADING %.0f)",
                  free_ped ? " (FREE)" : "", unsigned(ped), px, py, z, x, y, h);
    done = text;
  }
  else if (key == "cheat_ragdoll_self") {  // VR bug 1 check: the player ragdolls 2..3 s
    const uint32_t min_ms = option > 0 ? uint32_t(std::clamp(option, 500, 10000)) : 2000u;
    Native(ctx, base, N_SWITCH_PED_TO_RAGDOLL, {p.ped, min_ms, min_ms + 1000u, 0u, 1u, 1u, 0u});
    char text[96];
    std::snprintf(text, sizeof(text), "PLAYER RAGDOLL %u..%u MS", unsigned(min_ms), unsigned(min_ms + 1000u));
    done = text;
  }
  else if (key == "cheat_time") {  // VR TIME CHEAT (gta4_vr_time_logic.h): SET GAME TIME, 1-hour steps
    done = SetGameTime(ctx, base, option);
  }
  else if (key == "cheat_bookmark_save" || key == "cheat_bookmark_goto" ||
           key == "cheat_teleport") {  // VR BOOKMARKS; TELEPORT to a known place (same machine)
    done = Gta4VrBookmarkAction(ctx, base, key, option);
  }
  if (!done.empty()) quest_xr::menu::CheatDone(done);
  Store32(base + Scratch(ctx, 8), 0);
  Native(ctx, base, N_GET_CHAR_HEALTH, {p.ped, Scratch(ctx, 8)});
  __android_log_print(ANDROID_LOG_WARN, "GTA4Cheats", "%s:%d -> %s (player %u ped %u health %u)",
                      key.c_str(), option, done.c_str(), p.index, p.ped,
                      Load32(base + Scratch(ctx, 8)));
}

struct Toggles {
  int god = 0, weather = -1;
  bool initialized = false;
} g_applied;
int64_t g_next_never_wanted = 0;

using gta4_quest_vr::PedPointer;
uint32_t GuestCall(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t r3, uint32_t r4 = 0) {
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u32 = r3;
  ctx.r4.u32 = r4;
  fn(ctx, base);
  const uint32_t result = ctx.r3.u32;
  ctx = saved;
  return result;
}
float LoadF(const uint8_t* p) {
  const uint32_t u = Load32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
// ---- driving: the player's vehicle state -------------------
// Natives (TU8 handler addresses): GET_DRIVER_OF_CAR(car, &ped), GET_CAR_MODEL(car, &model), the vehicle kind tests
// IS_CHAR_ON_ANY_BIKE / IN_ANY_BOAT / IN_ANY_HELI / IN_ANY_PLANE(ped).
#define N_GET_DRIVER_OF_CAR sub_8259F4B8
#define N_GET_CAR_MODEL sub_8259F4A8
#define N_IS_CHAR_ON_ANY_BIKE sub_825C42C0
#define N_IS_CHAR_IN_ANY_BOAT sub_825C4388
#define N_IS_CHAR_IN_ANY_HELI sub_825C4400
#define N_IS_CHAR_IN_ANY_PLANE sub_825C4478
#define N_IS_CHAR_SITTING_IN_ANY_CAR sub_825C4240
#define N_IS_PED_DOING_DRIVEBY sub_825C5110
void PublishVehicle(PPCContext& ctx, uint8_t* base, const Player& p) {
  using namespace gta4_quest_vr;
  static uint32_t last_car = 0;
  const uint32_t ped = p.valid ? PedPointer(base, p.ped) : 0;
  const uint32_t veh = (ped && (Load32(base + ped + 572) & 0x20000000u)) ? Load32(base + ped + 2688) : 0;
  if (!veh) {
    g_vehicle.store(0, std::memory_order_relaxed);
    g_is_driver.store(false, std::memory_order_relaxed);
    g_vehicle_kind.store(kVehNone, std::memory_order_relaxed);
    g_vehicle_model.store(0, std::memory_order_relaxed);
    g_drive_task709.store(-1, std::memory_order_relaxed);
    g_driver_seated.store(false, std::memory_order_relaxed);
    g_driver_driveby.store(false, std::memory_order_relaxed);
    last_car = 0;
    return;
  }
  const uint32_t out = Scratch(ctx, 0);
  Store32(base + out, 0);
  Native(ctx, base, N_GET_CAR_CHAR_IS_USING, {p.ped, out});
  const uint32_t car = Load32(base + out);
  bool driver = false;
  if (car) {
    Store32(base + out, 0);
    Native(ctx, base, N_GET_DRIVER_OF_CAR, {car, out});
    driver = Load32(base + out) == p.ped;
  }
  if (car != last_car) {
    last_car = car;
    uint32_t model = 0;
    int kind = kVehNone;
    if (car) {
      Store32(base + out, 0);
      Native(ctx, base, N_GET_CAR_MODEL, {car, out});
      model = Load32(base + out);
      kind = (Native(ctx, base, N_IS_CHAR_ON_ANY_BIKE, {p.ped}) & 0xFF)    ? kVehBike
             : (Native(ctx, base, N_IS_CHAR_IN_ANY_BOAT, {p.ped}) & 0xFF)  ? kVehBoat
             : (Native(ctx, base, N_IS_CHAR_IN_ANY_HELI, {p.ped}) & 0xFF)  ? kVehHeli
             : (Native(ctx, base, N_IS_CHAR_IN_ANY_PLANE, {p.ped}) & 0xFF) ? kVehPlane
                                                                            : kVehCar;
    }
    g_vehicle_model.store(model, std::memory_order_relaxed);
    g_vehicle_kind.store(kind, std::memory_order_relaxed);
    __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel", "vehicle %08X car handle %u model %08X kind %d driver %d", veh,
                        car, model, kind, int(driver));
  }
  // W8: the driver's task 709 as sub_82643870 tests it (r27 = the driver: sub_82158F28(*(ped+540)+68, 709), then
  // sub_823E8A18(task)); read-only queries on the game thread, 20 Hz, only while the player drives.
  int task709 = -1;
  if (driver) {
    const uint32_t intel = Load32(base + ped + 540);
    if (intel && intel < 0xF0000000u) {
      const uint32_t task = GuestCall(ctx, base, sub_82158F28, intel + 68, 709);
      task709 = task ? ((GuestCall(ctx, base, sub_823E8A18, task) & 0xFF) ? 2 : 1) : 0;
    }
  }
  // seated (no enter / exit task) and not doing a drive-by: the free hands in the car leave the door, exit,
  // seat-shuffle and drive-by clips their arms. Read-only natives, 20 Hz, only while the player drives.
  bool seated = false, driveby = false;
  if (driver) {
    seated = Native(ctx, base, N_IS_CHAR_SITTING_IN_ANY_CAR, {p.ped}) & 0xFF;
    driveby = Native(ctx, base, N_IS_PED_DOING_DRIVEBY, {p.ped}) & 0xFF;
  }
  g_driver_seated.store(seated, std::memory_order_relaxed);
  g_driver_driveby.store(driveby, std::memory_order_relaxed);
  g_drive_task709.store(task709, std::memory_order_relaxed);
  g_is_driver.store(driver, std::memory_order_relaxed);
  g_vehicle.store(veh, std::memory_order_relaxed);
}

#define N_GET_PED_BONE_POSITION sub_825CE998
#define N_GET_CHAR_COORDINATES sub_825CDA98

// HEAD-HIDE H0: the crSkeletonData parent table. sub_828D5060 (gta4_recomp.71.cpp :31382-31580) reads r30 = *(data +
// 4), count = u16 data + 20, and for every bone i >= 1 multiplies the local by the world matrix of bone *(u32*)(r30 + 4
// i) (rlwinm <<6 + globals); sub_828D5248 reads the same table. The bone count and the table pointer are checked; -2 =
// unreadable (fail closed).
struct ParentTable {
  uint32_t table = 0;
  int32_t count = 0;
};
ParentTable ReadParentTable(const uint8_t* base, uint32_t data) {
  ParentTable t;
  if (!data || data >= 0xF0000000u) return t;
  const uint32_t table = Load32(base + data + 4);
  uint16_t raw;
  std::memcpy(&raw, base + data + 20, 2);
  raw = __builtin_bswap16(raw);
  if (!table || table >= 0xF0000000u || raw < 1 || raw > 256) return t;
  t.table = table;
  t.count = raw;
  return t;
}
int32_t BoneParent(const uint8_t* base, const ParentTable& t, int32_t index) {
  if (!t.table || index < 0 || index >= t.count) return -2;
  return int32_t(Load32(base + t.table + uint32_t(index) * 4u));
}

// setprop debug.gta4.bone_scan 1: logs every bone id of the player's skeleton
// (crSkeletonData id -> index, sub_8247DD10 = -1 for unknown ids) with its
// position relative to the char coordinates (once per new prop value).
void BoneScan(PPCContext& ctx, uint8_t* base, const Player& p) {
  const uint32_t ped = PedPointer(base, p.ped);
  if (!ped) return;
  const uint32_t holder = GuestCall(ctx, base, sub_8217DB60, ped);
  if (!holder) return;
  const uint32_t skeleton = Load32(base + holder + 4);
  const uint32_t c = Scratch(ctx, 16);
  Native(ctx, base, N_GET_CHAR_COORDINATES, {p.ped, c, c + 4, c + 8});
  const float cx = LoadF(base + c), cy = LoadF(base + c + 4), cz = LoadF(base + c + 8);
  int found = 0;
  // The parent index of every bone (`skeleton` here is the crSkeletonData, *(crSkeleton + 4)).
  const ParentTable parents = ReadParentTable(base, skeleton);
  for (uint32_t id = 0; id < 65536; ++id) {
    const int32_t index = int32_t(GuestCall(ctx, base, sub_8247DD10, skeleton, id));
    if (index < 0 || (index & 0xFFFF) == 0xFFFF) continue;
    // Bone matrix (sub_822FC408(ped, out 4x4, id)): rows right/up/front/pos.
    const uint32_t m = Scratch(ctx, 64);
    std::memset(base + m, 0, 64);
    {
      const PPCContext saved = ctx;
      ctx.r1.u32 = FrameBase(ctx) - 256;
      ctx.r3.u32 = ped;
      ctx.r4.u32 = m;
      ctx.r5.u32 = id;
      sub_822FC408(ctx, base);
      ctx = saved;
    }
    __android_log_print(ANDROID_LOG_WARN, "GTA4Bones",
                        "bone id %u index %d parent %d pos %.3f %.3f %.3f (rel %.3f %.3f %.3f)", id, index,
                        BoneParent(base, parents, index),
                        LoadF(base + m + 48), LoadF(base + m + 52), LoadF(base + m + 56),
                        LoadF(base + m + 48) - cx, LoadF(base + m + 52) - cy,
                        LoadF(base + m + 56) - cz);
    ++found;
  }
  __android_log_print(ANDROID_LOG_WARN, "GTA4Bones", "%d bones (ped %08X skeleton %08X)", found, ped,
                      skeleton);
}

// F1 fix (gta4_vr_arm_fweapon.h): debug.gta4.vr_arm_fweapon <type> puts that weapon in the player's hand by type (give
// when missing, then select). Called only while g_arm_wprobe_on (ARM IK = RDR1 and vr_arm_wprobe 1); with the property
// unset no native call is made. Log tag GTA4Arm "fweapon ...".
void ArmTestWeapon(PPCContext& ctx, uint8_t* base, const Player& p, int64_t now) {
  namespace fw = gta4_vr_fweapon;
  static fw::State st;
  static int64_t next_prop = 0;
  static int want = -1;
  if (now >= next_prop) {
    next_prop = now + 500;
    char text[PROP_VALUE_MAX] = {};
    want = fw::ParseWant(__system_property_get("debug.gta4.vr_arm_fweapon", text) > 0 ? text : "");
  }
  if (want < 0 && st.want < 0) return;
  const int current = gta4_quest_vr::g_player_weapon.load(std::memory_order_relaxed);
  if (!p.valid) return;
  static bool has = true;  // the last answer (the GAVE UP line); asked only on a give / select tick (NeedsHas)
  if (fw::NeedsHas(st, want, current, now))
    has = (Native(ctx, base, N_HAS_CHAR_GOT_WEAPON, {p.ped, uint32_t(want)}) & 0xFF) != 0;
  fw::Event ev = fw::kEvNone;
  const fw::Action a = fw::Step(st, want, current, has, now, &ev);
  if (a == fw::kGive) Native(ctx, base, N_GIVE_WEAPON_TO_CHAR, {p.ped, uint32_t(want), fw::AmmoFor(want), 0});
  if (a != fw::kNone) {
    Native(ctx, base, N_SET_CURRENT_CHAR_WEAPON, {p.ped, uint32_t(want), 1});
    __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "fweapon want %d cur %d has %d -> %s (try %d)", want, current,
                        int(has), a == fw::kGive ? "give+select" : "select", st.tries);
  }
  if (ev == fw::kEvHeld)
    __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "fweapon want %d held (gives %u selects %u)", want, st.gives,
                        st.selects);
  else if (ev == fw::kEvLost)
    __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "fweapon want %d lost (cur %d)", want, current);
  else if (ev == fw::kEvGaveUp)
    __android_log_print(ANDROID_LOG_WARN, "GTA4Arm", "fweapon want %d GAVE UP after %d tries (cur %d has %d)", want,
                        fw::kMaxTries, current, int(has));
}

#include "gta4_vr_spawn.inc"

void Tick(PPCContext& ctx, uint8_t* base) {
  quest_theater::PublishBase(base);  // VR-HUD2 A: the guest base for the XR thread's pause / loading read
  static std::atomic<int64_t> next{0};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (now < next.load(std::memory_order_relaxed)) return;
  next.store(now + 50, std::memory_order_relaxed);
  gta4_quest_vr::g_tick_ms.store(now, std::memory_order_relaxed);  // ACTIONS (gta4_vr_player.h)
  gta4_quest_vr::g_tick_tid.store(int(gettid()), std::memory_order_relaxed);
  std::string key;
  int option = 0;
  bool queued = quest_xr::menu::TakeCheat(&key, &option);
  {
    // Unattended tests: setprop debug.gta4.cheat <key>[:option] runs it once
    // (a new value runs again). The value seen at the first read after the start is only a baseline (quest_test_prop.h
    // LaunchBaseline via EdgeProp): a killed check's leftover never runs in a later session.
    static int64_t next_prop = 0;
    static quest_test_prop::EdgeProp cheat_prop;
    if (!queued && now >= next_prop) {
      next_prop = now + 1000;
      char text[PROP_VALUE_MAX] = {};
      const std::string value = __system_property_get("debug.gta4.cheat", text) > 0 ? text : "";
      std::string act;
      if (cheat_prop.Take(value, &act)) {
        const size_t colon = act.find(':');
        key = act.substr(0, colon);
        option = colon == std::string::npos ? 0 : std::atoi(act.c_str() + colon + 1);
        queued = true;
      }
      if (cheat_prop.Baseline().IgnoredNow())
        __android_log_print(ANDROID_LOG_WARN, "GTA4Cheats",
                            "baseline: debug.gta4.cheat '%s' was set before this launch - ignored (set a NEW value to act)",
                            cheat_prop.Baseline().Base().c_str());
    }
  }
  const int god = quest_xr::menu::Setting("god", 0);
  const int never_wanted = quest_xr::menu::Setting("never_wanted", 0);
  const int weather = quest_xr::menu::Setting("weather", -1);
  const bool toggles_changed = !g_applied.initialized || god != g_applied.god ||
                               weather != g_applied.weather;
  // The player for the camera hook (every tick).
  const Player p = CurrentPlayer(ctx, base);
  gta4_quest_vr::g_player_ped.store(p.valid ? p.ped : 0, std::memory_order_relaxed);
  {  // The player's skeleton and the IK bone indices.
    static uint32_t last_skeleton = 0;
    const uint32_t ped = p.valid ? PedPointer(base, p.ped) : 0;
    const uint32_t skeleton = ped ? GuestCall(ctx, base, sub_8217DB60, ped) : 0;
    if (skeleton != last_skeleton) {
      last_skeleton = skeleton;
      for (int i = 0; i < gta4_quest_vr::kIkIdCount; ++i) {
        int32_t index = -1;
        if (skeleton) {
          index = int32_t(GuestCall(ctx, base, sub_8247DD10, Load32(base + skeleton + 4),
                                    gta4_quest_vr::kIkIds[i]));
          if ((index & 0xFFFF) == 0xFFFF) index = -1;
        }
        gta4_quest_vr::g_ik_index[i].store(index, std::memory_order_relaxed);
      }
      for (int i = 0; i < 4; ++i) {  // CAR BODY RIGID: the spine chain (gta4_vr_car_rigid.h)
        int32_t index = -1;
        if (skeleton) {
          index = int32_t(GuestCall(ctx, base, sub_8247DD10, Load32(base + skeleton + 4), gta4_quest_vr::kSpineIds[i]));
          if ((index & 0xFFFF) == 0xFFFF) index = -1;
        }
        gta4_quest_vr::g_spine_index[i].store(index, std::memory_order_relaxed);
      }
      // HEAD-HIDE H0: the neck's subtree from the parent table (RDR1 SubtreeEnd + contiguity), published for the
      // follow-up consumer hook only; compared once with HideHead's [neck, clavicle).
      const ParentTable parents = ReadParentTable(base, skeleton ? Load32(base + skeleton + 4) : 0u);
      const int32_t neck = gta4_quest_vr::g_ik_index[gta4_quest_vr::kIkNeck].load(std::memory_order_relaxed);
      const int32_t head = gta4_quest_vr::g_ik_index[gta4_quest_vr::kIkHead].load(std::memory_order_relaxed);
      const int32_t clavicle = gta4_quest_vr::g_ik_index[gta4_quest_vr::kIkArm0].load(std::memory_order_relaxed);
      const gta4_vr_body::head::HeadSubtree sub = gta4_vr_body::head::ResolveHeadSubtree(
          neck, parents.count, [&](int i) { return int(BoneParent(base, parents, i)); });
      gta4_quest_vr::g_collapse_first.store(sub.first, std::memory_order_relaxed);
      gta4_quest_vr::g_collapse_end.store(sub.end, std::memory_order_relaxed);
      if (skeleton) {
        __android_log_print(ANDROID_LOG_WARN, "GTA4Head",
                            "head subtree: skeleton %08X bones %d parents %s (first bad %d parent %d) | neck %d "
                            "subtree end %d contiguous %d -> [%d, %d) | HideHead [neck, clavicle) = [%d, %d) %s | head %d "
                            "parent %d, clavicle parent %d",
                            skeleton, parents.count, sub.parents_ok ? "ok" : "BAD", sub.first_bad, sub.first_bad_parent,
                            neck, sub.raw_end, int(sub.contiguous), sub.first, sub.end, neck, clavicle,
                            sub.first >= 0 && sub.end == clavicle ? "SAME" : "DIFFERENT", head,
                            BoneParent(base, parents, head), BoneParent(base, parents, clavicle));
      }
    }
    gta4_quest_vr::g_player_skeleton.store(skeleton, std::memory_order_relaxed);
  }
  gta4_quest_vr::g_player_control.store(
      p.valid && (Native(ctx, base, N_IS_PLAYER_CONTROL_ON, {p.index}) & 0xFF),
      std::memory_order_relaxed);
  // LOCO-BACKWARD: IS_CHAR_SWIMMING on its own for the body yaw gate (g_on_foot also closes in the air: a jump must not
  // ramp the visible body out); g_on_foot is the same value as before.
  const bool swimming = p.valid && (Native(ctx, base, N_IS_CHAR_SWIMMING, {p.ped}) & 0xFF);
  gta4_quest_vr::g_player_swimming.store(swimming, std::memory_order_relaxed);
  gta4_quest_vr::g_swim_vr.store(
      swimming && gta4_vr_swim::Enabled() && !(Native(ctx, base, N_IS_PED_RAGDOLL, {p.ped}) & 0xFF),
      std::memory_order_relaxed);
  gta4_quest_vr::g_on_foot.store(
      p.valid && !(Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {p.ped}) & 0xFF) &&
          !(Native(ctx, base, N_IS_PED_RAGDOLL, {p.ped}) & 0xFF) &&
          !(Native(ctx, base, N_IS_CHAR_IN_AIR, {p.ped}) & 0xFF) && !swimming,
      std::memory_order_relaxed);
  // (gta4_vr_arm_rdr.inc): GET_CURRENT_CHAR_WEAPON(ped, &weapon) for the RDR1 finger rule (a held item keeps the
  // animation's fingers), only while ARM IK = RDR1 (OFF: no extra native call). -1 = unknown.
  if (gta4_quest_vr::g_arm_rdr_on.load(std::memory_order_relaxed)) {
    int32_t weapon = -1;
    if (p.valid) {
      const uint32_t out = Scratch(ctx, 0);
      Store32(base + out, 0xFFFFFFFFu);
      Native(ctx, base, N_GET_CURRENT_CHAR_WEAPON, {p.ped, out});
      weapon = int32_t(Load32(base + out));
    }
    gta4_quest_vr::g_player_weapon.store(weapon < -1 ? -1 : weapon, std::memory_order_relaxed);
  } else {
    gta4_quest_vr::g_player_weapon.store(-1, std::memory_order_relaxed);
  }
  // quest/xr/quest_hud.h AMMO ON GUN; HUD MODE RDR1 only, CLASSIC: no extra native call: the held weapon and its
  // ammo (clip, total) for the digits on the gun. -1 = unknown.
  if (quest_hud::On()) {
    int32_t weapon = -1, clip = -1, total = -1;
    if (p.valid) {
      const uint32_t out = Scratch(ctx, 0);
      Store32(base + out, 0xFFFFFFFFu);
      Native(ctx, base, N_GET_CURRENT_CHAR_WEAPON, {p.ped, out});
      weapon = int32_t(Load32(base + out));
      if (quest_hud::AmmoWeapon(weapon)) {
        Store32(base + out, 0xFFFFFFFFu);
        Native(ctx, base, N_GET_AMMO_IN_CLIP, {p.ped, uint32_t(weapon), out});
        clip = int32_t(Load32(base + out));
        Store32(base + out, 0xFFFFFFFFu);
        Native(ctx, base, N_GET_AMMO_IN_CHAR_WEAPON, {p.ped, uint32_t(weapon), out});
        total = int32_t(Load32(base + out));
      }
    }
    quest_hud::g_weapon.store(weapon < -1 ? -1 : weapon, std::memory_order_relaxed);
    quest_hud::g_clip.store(clip < -1 ? -1 : clip, std::memory_order_relaxed);
    quest_hud::g_total.store(total < -1 ? -1 : total, std::memory_order_relaxed);
    quest_hud::g_ammo_ms.store(quest_hud::SteadyMs(), std::memory_order_relaxed);
  }
  // WP (gta4_vr_arm_wprobe.h, debug.gta4.vr_arm_wprobe 1 with ARM IK = RDR1; log only): task 6 in the player's task
  // tree, the TU8 free-aim precondition (IS_PLAYER_FREE_AIMING_AT_CHAR sub_825B4FE0 -> sub_825B41B8 ->
  // sub_82158F28(*(ped+540)+68, 6), gta4_recomp.42.cpp:34885-35011). Read-only query with virtual calls: on this (tick)
  // thread only, 20 Hz, only while the probe is on (OFF: nothing here).
  // (vr_arm_aim 2, gta4_vr_arm_aim.h): the same query for "Derived only while aiming" (g_arm_task6_want).
  if (gta4_quest_vr::g_arm_wprobe_on.load(std::memory_order_relaxed) ||
      gta4_quest_vr::g_arm_task6_want.load(std::memory_order_relaxed)) {
    int task6 = -1;
    const uint32_t wped = p.valid ? PedPointer(base, p.ped) : 0;
    if (wped) {
      const uint32_t intel = Load32(base + wped + 540);
      if (intel && intel < 0xF0000000u) task6 = GuestCall(ctx, base, sub_82158F28, intel + 68, 6) ? 1 : 0;
    }
    gta4_quest_vr::g_player_task6.store(task6, std::memory_order_relaxed);
  }
  // F1 fix: the unattended test weapon (debug.gta4.vr_arm_fweapon), only while the probe is on (OFF: nothing here).
  if (gta4_quest_vr::g_arm_wprobe_on.load(std::memory_order_relaxed)) ArmTestWeapon(ctx, base, p, now);
  PublishVehicle(ctx, base, p);  // driving
  Gta4VrBookmarkTick(ctx, base);  // VR BOOKMARKS (after the player / vehicle globals; 20 Hz)
  TimeDiag(base, p.valid, now);  // VR TIME CHEAT: GTA4Time clock / weather lines
  // P2 locomotion gate (gta4_vr_loco.cpp H1 / H2): only with debug.gta4.vr_loco != 0, so the default build makes no
  // extra native call. Read-only: player info (sub_8225CF68) +1400 -> +824 != 0.
  // LOCO-BACKWARD: also while the visible body yaw is on (its gate closes while aiming, gta4_vr_loco_logic.h
  // GateBodyYaw), whatever vr_loco is.
  gta4_quest_vr::g_player_targetting.store(
      p.valid && (gta4_vr_loco::Mode() != 0 || gta4_vr_loco::BodyYawSettings().yaw) &&
          (Native(ctx, base, N_IS_PLAYER_TARGETTING_ANYTHING, {p.index}) & 0xFF),
      std::memory_order_relaxed);
  Gta4VrIkLogWatch();
  {  // IK hook hits on the player's skeleton, every 5 s
    static int64_t next_log = 0;
    if (now >= next_log) {
      next_log = now + 5000;
      __android_log_print(ANDROID_LOG_WARN, "GTA4Ik", "skeleton %08X hits transform %u d90 %u 6028 %u update %u ik arms %u eyes %u",
                          gta4_quest_vr::g_player_skeleton.load(), Gta4VrIkHits(1), Gta4VrIkHits(2),
                          Gta4VrIkHits(3), Gta4VrIkHits(4), Gta4VrIkHits(5),
                          Gta4VrIkHits(6));
    }
  }
  const bool spawn = queued && key.rfind("spawn_", 0) == 0;
  if (spawn || g_spawn_vehicle.model)
    SpawnVehicleTick(ctx, base, p, now, spawn ? key.c_str() : nullptr, option);
  if (spawn) queued = false;
  if (!queued && !toggles_changed && !(never_wanted && now >= g_next_never_wanted)) return;
  if (queued && key == "bone_scan") {
    if (p.valid) BoneScan(ctx, base, p);
    queued = false;
  }
  if (queued) RunAction(ctx, base, p, key, option);
  if (!p.valid) return;
  // At startup only a saved ON is applied: the scripts own the flags otherwise.
  if (g_applied.initialized ? god != g_applied.god : god != 0) {
    Native(ctx, base, N_SET_CHAR_INVINCIBLE, {p.ped, uint32_t(god)});
    Native(ctx, base, N_SET_PLAYER_INVINCIBLE, {p.index, uint32_t(god)});
    if (g_applied.initialized) quest_xr::menu::CheatDone(god ? "GOD MODE ON" : "GOD MODE OFF");
  }
  if (g_applied.initialized ? weather != g_applied.weather : weather >= 0) {
    if (weather >= 0) Native(ctx, base, N_FORCE_WEATHER_NOW, {uint32_t(weather)});
    else if (g_applied.initialized) Native(ctx, base, N_RELEASE_WEATHER);
  }
  if (never_wanted && now >= g_next_never_wanted) {
    Native(ctx, base, N_CLEAR_WANTED_LEVEL, {p.index});
    g_next_never_wanted = now + 500;
  }
  g_applied = {god, weather, true};
}

}  // namespace

// IS_PLAYER_PLAYING(player) -> bool: the story scripts' per-frame check.
extern "C" void sub_825B4CF0(PPCContext& ctx, uint8_t* base) {
  __imp__sub_825B4CF0(ctx, base);
  const PPCContext after = ctx;
  Gta4VrGhostScript(ctx, base);  // Before the 50 ms throttle of Tick (the ghost car moves every frame)
  ctx = after;
  Gta4VrSweepScript(ctx, base);  // CUTSWEEP (idle: one frame-count load, a prop read per second)
  ctx = after;
  Gta4VrHandsScript(ctx, base);  // C8 PHYSICAL HANDS (OFF: one settings check)
  ctx = after;
  Gta4VrHolstersScript(ctx, base);  // WPN HOLSTERS (once per VR camera frame; OFF: one settings check per second)
  ctx = after;
  Tick(ctx, base);
  ctx = after;
}
