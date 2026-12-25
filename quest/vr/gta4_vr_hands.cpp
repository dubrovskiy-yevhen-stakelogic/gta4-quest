// PHYSICAL HANDS: the RDR1 VR mod's physical hands on GTA IV - a fist strike on a ped (RDR1 VrMelee: FistGate + Gothic
// stroke machine + swept fist rays against bone capsules), an open-hand slap / shove (RDR1 VrHandPhys TOUCH verdict), a
// car side window smashed by a fast hand (RDR1 GLASS, glassMps) and a small dynamic prop kicked by the hand (RDR1
// kickProp). Pure logic: gta4_vr_hands_logic.h (+ the verbatim RDR1 math gta4_vr_hands_rdr1.h).
//
// Nearby only, nothing is activated: the hands are NOT bodies in the game's physics (RDR1's hand rigid body is not
// ported). Each tick reads the hand poses and does geometry against the candidates of the last scan; the scan (pool
// walk of peds / vehicles / objects, positions only) runs every 3 game frames while a hand moves at 0.7 m/s or more and
// every 30 otherwise (RDR1 cadence). Engine calls happen only on a hit: DAMAGE_CHAR, SWITCH_PED_TO_RAGDOLL,
// APPLY_FORCE_TO_PED, SMASH_CAR_WINDOW, APPLY_FORCE_TO_OBJECT - through the game's own script natives, on the script
// thread (the IS_PLAYER_PLAYING post-hook, as the cheats), under the action budget (per target 150 ms, 6 / s, burst 4).
//
// Switch: VR menu WORLD > PHYSICAL HANDS (key phys_hands: OFF / RDR1, default OFF); debug.gta4.vr_hands 0/1 wins.
// OFF = one relaxed load per IS_PLAYER_PLAYING call and nothing else. Props (all optional):
//   debug.gta4.vr_hands_dry 1      detect and log, no engine action (RDR1 melee.dry)
//   debug.gta4.vr_hands_log 1|2    per-hit lines (1, default) / + touch and glass refusals (2)
//   debug.gta4.vr_hands_ftype N    APPLY_FORCE_* type (0..3, default 1)
//   debug.gta4.vr_hands_kick K     kick scale (0..5, default 1)
//   debug.gta4.vr_hands_parts P    bit 1 peds, 2 glass, 4 props (default 7)
//   debug.gta4.vr_hands_spawn ped|car|obj[:n]  (unattended test) a random ped 1.2 m ahead / an "admiral" on a clear spot
//                                  2 m beside the player, long side to him (H::PickCarSpot: no vehicle / ped near, level
//                                  ground; none = not spawned, logged) / a light prop (traffic cone, bin, gas can) 0.9 m
//                                  ahead on the ground (H::PickObjSpot); the test aims at the spawned car / prop first
//   debug.gta4.vr_hands_spawn mped[:n]  (unattended test) the same ped kept as a script's (mission) ped
//   debug.gta4.vr_hands_spawn away[:n]  (unattended test) move the player to a clear open spot 12-20 m away
//                                  (H::PickAwaySpot, SET_CHAR_COORDINATES) before the car / prop spawns
//   debug.gta4.vr_hands_test fist|slap|car|prop[:mps]  (unattended test) a synthetic right-hand swing at the nearest
//                                  target (overrides the right controller for about a second; a new value runs again)
//   (vr_hands_spawn / vr_hands_test: a value already set at the first read after the start is ignored until it changes -
//    quest_test_prop.h LaunchBaseline: a killed check's leftover never spawns / hits in a later session)
//   MELEE WEAPONS (menu hand_melee2 PHYSICS, default; gta4_vr_melee_weapon_logic.h): the bat / cue / knife in a hand is a
//   physical body: "weapon body" when its shaft is measured, one "weapon strike" line per hit, "weapon stat" every 5 s.
//   debug.gta4.vr_hands_test bat|cue|knife[_car][_left][:mps] swings a synthetic one there and back (no weapon needed);
//   debug.gta4.vr_melee_game 1 = the old route (the swing presses the game's attack); debug.gta4.vr_melee_wtype 0 = the
//   damage reported as unarmed.
// Log tag GTA4Hands: "stat" every 5 s (cost per tick, scans, candidates, closed-why = H::GateBit OR), "hit" / "glass" /
// "prop" / "kick" lines, "gate closed: why ..." / "gate open" on every gate change (with in-car / ragdoll / air / swim /
// dead of the player).
//
// HCAR (pure logic gta4_vr_hands_car_logic.h): hands vs cars like RDR1, under PHYSICAL HANDS RDR1 (rows WORLD > HAND
// STOP OFF / CARS / CARS + PEDS, CAR PUSH OFF / RDR1, CAR DOORS OFF / HANDLE; defaults CARS + PEDS / RDR1 / HANDLE;
// debug.gta4.vr_hand_stop 0..2 / vr_car_push 0|1 / vr_car_doors 0|1 win):
//  - the scan also reads each car's openings (door ratio +28 of the door array veh+3960, IS_VEH_WINDOW_INTACT) and
//    publishes the car hulls + the ped capsule bodies (HcarPublish); the RDR1 arm IK moves each free hand's grip target out
//    of them (ClipIkHands, called from gta4_vr_arm_rdr.inc: RDR1 visualPlane, the drawn hand stops on the car body / ped);
//  - CAR PUSH: the controller's grip inside a car hull moving into it -> APPLY_FORCE_TO_CAR at the contact (RDR1 2 kg hand
//    body: impulse 2 kg x min(approach, 1.5 m/s) x 60 / s; the contact edge 2 kg x approach);
//  - CAR DOORS: either empty hand near a door (hinge = the model's bone) takes its handle, or the leaf / edge of an
//    open one, and drives the engine's door joint every tick (sub_82458088, 6 rad/s cap); let go within ratio .05 it
//    latches, else it swings. Any hand against an open door's leaf pushes it, closing latches it. Lock 7 (parked cars):
//    a 10 cm pull forces it (lock 1 + the game's alarm chance sub_8237F1B8, as after its window break); 2 / 3 / 8 and a
//    living driver refuse (double buzz). Lines "door hover / grab / forced / latch shut / release / push / refused /
//    drop: reason". debug.gta4.vr_door_probe 1: "door probe" once a second (lock, alarm, every door's object and hinge,
//    nearest car <= 3 m). debug.gta4.vr_hcar_test place[:lock] puts the player beside the nearest car's front door (and
//    sets its lock); debug.gta4.xr_hand_script door then runs the whole grab / pull / wait / push shut through the real
//    input path;
//  - windscreen / rear glass: the tip through the cabin's slanted front / back face at 2 m/s -> the engine's own
//    sub_82595D10 with component 28 / 29 (smash queue) + the same glass verify;
//  - debug.gta4.vr_hcar_test stop[:cm]|door|push|screen (unattended): the player is put 0.6 m beside the nearest (the
//    spawned) car, facing its front door; stop: the IK's right hand on the door cm deep (default 15) for 8 s; door: the right
//    grip takes the near front door handle, swings it 45 deg, lets go, takes it again and shuts it; push: the right grip
//    pressed 10 cm into the door at 1 m/s; screen: a 4 m/s tip into the windscreen. Lines "hcar test ...".
//  - Lines: "hcar" every 5 s (stop frames / max depth per hand, peds, passes, push ticks / impulse, door events, screens),
//    "hcar tables" once, "push car", "door", "glass ... screen" per event.
#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <initializer_list>
#include <string>

#include <android/log.h>
#include <sys/system_properties.h>

#include <mutex>

#include "gta4_init.h"
#include "gta4_vr_arm_wfollow.h"  // g_left_hold: the weapon sits in the left hand (the right one is empty)
#include "gta4_vr_climb_grip.h"  // CLIMB BY HAND: ReservedHands
#include "gta4_vr_hands_car.h"
#include "gta4_vr_hands_car_logic.h"
#include "gta4_vr_hands_logic.h"
#include "gta4_vr_carshadow_logic.h"
#include "gta4_vr_loco.h"  // VR bug 3: GettingUp (the probe waits for the victim to be up)
#include "gta4_vr_melee_attacker_logic.h"
#include "gta4_vr_melee_game_logic.h"
#include "gta4_vr_melee_weapon_logic.h"
#include "gta4_vr_player.h"
#include "quest_hand_inject.h"  // HandInjectRightLocal (the "door" hand script)
#include "quest_head.h"
#include "quest_menu.h"
#include "quest_test_prop.h"

namespace {

namespace H = gta4_vr_hands;
namespace R = gta4_vr_hands::rdr;
namespace HC = gta4_vr_hcar;
namespace MG = gta4_vr_meleegame;
namespace MA = gta4_vr_meleeattacker;
namespace MW = gta4_vr_meleeweapon;
using R::Vec3;
HC::V3 A3(Vec3 v) { return {v.x, v.y, v.z}; }
Vec3 V3of(HC::V3 a) { return {a[0], a[1], a[2]}; }
using GuestFn = void (*)(PPCContext&, uint8_t*);

// Log: logcat GTA4Hands and, with debug.gta4.vr_hands_file 1, $HOME/hands_log.txt (one line per event, ms stamp; the
// headset check reads the file: logd's chatty filter drops lines of a busy app, the S / G1 lines among them).
FILE* g_log_file = nullptr;
size_t g_log_bytes = 0;
void HandsLogFile(bool on) {
  if (on && !g_log_file) {
    const char* home = std::getenv("HOME");
    if (home && *home) g_log_file = std::fopen((std::string(home) + "/hands_log.txt").c_str(), "a");
    g_log_bytes = 0;
  } else if (!on && g_log_file) {
    std::fclose(g_log_file);
    g_log_file = nullptr;
  }
}
__attribute__((format(printf, 1, 2))) void HandsLog(const char* fmt, ...) {
  char line[768];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  __android_log_write(ANDROID_LOG_WARN, "GTA4Hands", line);
  if (g_log_file && g_log_bytes < (8u << 20)) {
    const long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch()).count();
    const int n = std::fprintf(g_log_file, "%lld %s\n", ms, line);
    if (n > 0) g_log_bytes += size_t(n);
    std::fflush(g_log_file);
  }
}
#define HLOG(...) HandsLog(__VA_ARGS__)

// ---- guest memory and native calls (gta4_vr_cheats.cpp pattern) ----
uint32_t L32(const uint8_t* base, uint32_t a) {
  if (a < 0x10000u || a >= 0xFFFF0000u) return 0;
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}
void S32(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
}
float LF(const uint8_t* base, uint32_t a) {
  const uint32_t u = L32(base, a);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
Vec3 LV(const uint8_t* base, uint32_t a) { return {LF(base, a), LF(base, a + 4), LF(base, a + 8)}; }
uint32_t Bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
// Native call frame on guest scratch below the hook's stack pointer (as gta4_vr_cheats.cpp): s = (r1 - 1024) & ~15:
// return slot s, the context at s+16 (+12 = vector-out count, 0), arguments s+32.., out-parameters from s+96 (ours from
// s+160). Vector out-parameters (scrVector*) are copied by the native's unpacker into the context's temporaries at
// ctx+32+16*i (sub_825D5760 / sub_825CE8E0) and only the script VM copies them back: NativeVecOut reads them there.
uint32_t FrameBase(const PPCContext& ctx) { return (ctx.r1.u32 - 1024u) & ~15u; }
uint32_t Scratch(const PPCContext& ctx, uint32_t offset) { return FrameBase(ctx) + 160u + offset; }
uint32_t Native(PPCContext& ctx, uint8_t* base, GuestFn handler, std::initializer_list<uint32_t> args = {}) {
  const PPCContext saved = ctx;
  const uint32_t s = FrameBase(ctx);
  std::memset(base + s, 0, 160);
  uint32_t count = 0;
  for (uint32_t a : args)
    if (count < 16) S32(base, s + 32 + 4 * count++, a);
  S32(base, s + 16, s);
  S32(base, s + 20, count);
  S32(base, s + 24, s + 32);
  ctx.r1.u32 = s - 256;
  ctx.r3.u32 = s + 16;
  handler(ctx, base);
  const uint32_t result = L32(base, s);
  ctx = saved;
  return result;
}
Vec3 NativeVecOut(const PPCContext& ctx, const uint8_t* base, int i) { return LV(base, FrameBase(ctx) + 16 + 32 + 16 * uint32_t(i)); }
// sub_822FC408(ped, out 4x4, bone id): the bone's world matrix (rows right / up / front / position), as BoneScan
// (gta4_vr_cheats.cpp) and GET_PED_BONE_POSITION's implementation 0x825C0D40 call it.
bool BoneWorld(PPCContext& ctx, uint8_t* base, uint32_t ped, uint32_t id, Vec3* out) {
  const uint32_t m = Scratch(ctx, 512);
  std::memset(base + m, 0, 64);
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u32 = ped;
  ctx.r4.u32 = m;
  ctx.r5.u32 = id;
  sub_822FC408(ctx, base);
  ctx = saved;
  *out = LV(base, m + 48);
  return R::finite(*out) && !(out->x == 0.f && out->y == 0.f && out->z == 0.f);
}

// Handlers (TU8 handler addresses name -> address; argument layouts read from the handlers, C8 doc table).
#define N_DAMAGE_CHAR sub_825CD078             // (ped, int, bool armour first) -> sub_825CB510
#define N_APPLY_FORCE_TO_PED sub_825CD140      // 12 args -> sub_825BFC10
#define N_SWITCH_PED_TO_RAGDOLL sub_825CD150   // (ped, min ms, max ms, type, bool, bool, bool) -> sub_825CC168
#define N_SMASH_CAR_WINDOW sub_8259A310        // (car, index 0..3) -> sub_82595D10
#define N_IS_VEH_WINDOW_INTACT sub_8259CE00    // (car, index) -> bool
#define N_APPLY_FORCE_TO_OBJECT sub_82591648   // 12 args (as the ped one) -> sub_8258CEC8
#define N_GET_CAR_MODEL sub_8259F4A8           // (car, int*)
#define N_GET_MODEL_DIMENSIONS sub_825D5820    // (model, vec* min, vec* max)
#define N_IS_CHAR_DEAD sub_825C2EE8
#define N_IS_CHAR_INJURED sub_825C2F28
#define N_TASK_COMBAT sub_825AF418
#define N_DAMAGE_CAR sub_8259C7C0
#define N_GET_ENGINE_HEALTH sub_8259C7F8       // (car) -> float bits
#define N_SET_ENGINE_HEALTH sub_8259C880       // (car, float)
#define N_GET_PETROL_TANK_HEALTH sub_8259C890  // (car) -> float bits
#define N_SET_PETROL_TANK_HEALTH sub_8259C8F8  // (car, float)
#define N_IS_CAR_A_MISSION_CAR sub_8259C908
#define N_IS_CHAR_IN_ANY_CAR sub_825C2528
#define N_IS_PED_A_MISSION_PED sub_825C7E38
#define N_IS_CAR_DEAD sub_82598A58
#define N_GET_CHAR_HEALTH sub_825CDB50         // (ped, int*)
#define N_GET_OBJECT_MASS sub_82591D10         // (obj, float*)
#define N_GET_OBJECT_MODEL sub_82591D30        // (obj, int*)
#define N_DOES_OBJECT_HAVE_PHYSICS sub_8258FB30
#define N_GET_WEAPONTYPE_MODEL sub_82581C38     // (weapon, int* model hash): weapon info +36
#define N_GET_CURRENT_CHAR_WEAPON sub_82581CB8  // (ped, int*)
#define N_CREATE_RANDOM_CHAR sub_825CDBC0      // (x, y, z, ped*)
#define N_CREATE_CAR sub_8259EE78              // (model, x, y, z, car*, bool)
#define N_REQUEST_MODEL sub_82586A30
#define N_HAS_MODEL_LOADED sub_82586AA0
#define N_GET_HASH_KEY sub_825D5440            // (char*)
#define N_MARK_CHAR_AS_NO_LONGER_NEEDED sub_825CDB20  // (ped*)
#define N_MARK_CAR_AS_NO_LONGER_NEEDED sub_8259EF70   // (car*)
// the gate diagnosis (as gta4_vr_cheats.cpp) and the unattended test spawns (layouts read in the generated handlers)
#define N_IS_PED_RAGDOLL sub_825C72C8
#define N_IS_CHAR_IN_AIR sub_825C5C30
#define N_IS_CHAR_SWIMMING sub_825C62A0
#define N_GET_GROUND_Z_FOR_3D_COORD sub_825D51D0  // (x, y, z, float* z) -> bool (sub_82363158)
#define N_SET_CAR_HEADING sub_82598BF8            // (car, float deg) -> sub_82594390
#define N_SET_CAR_ON_GROUND_PROPERLY sub_82598C08 // (car) -> bool (sub_82594430)
#define N_IS_MODEL_IN_CDIMAGE sub_82586B48        // (model) -> bool
#define N_CREATE_OBJECT sub_82591778              // (model, x, y, z, obj*, bool) -> sub_8258FF68
#define N_SET_OBJECT_DYNAMIC sub_8258E2D0         // (obj, bool) -> sub_8258AAE8
#define N_MARK_OBJECT_AS_NO_LONGER_NEEDED sub_825918D8  // (obj*)
// VR FIX item 2 (gta4_vr_melee_game_logic.h): the game melee press is confirmed by the game's own damage record
#define N_CLEAR_CHAR_LAST_DAMAGE_ENTITY sub_825C49D0  // (ped) -> sub_8247E8B8(ped, 0)
#define N_HAS_CHAR_BEEN_DAMAGED_BY_CHAR sub_825C47F8  // (ped, by ped, bool) -> sub_825BCEA8, bool
#define N_SET_CHAR_COORDINATES sub_825C22F8       // (ped, x, y, z) -> sub_822028C0 (test-only "away" move)
// VR MELEE AI (gta4_vr_melee_attacker_logic.h): the fist's damage through the game's own ped damage entry
// sub_8226C9A8 with the player as the attacker (called directly: no script native carries an attacker); the reaction
// probe reads the victim's AI flags and the player's wanted level (handlers read: arg 0 = the ped -> bool)
#define N_IS_PED_IN_COMBAT sub_825C50D0           // (ped) -> bool (sub_825BE130)
#define N_IS_PED_FLEEING sub_825C52A0             // (ped) -> bool (sub_825BE320)
#define N_IS_CHAR_IN_MELEE_COMBAT sub_825C3120    // (ped) -> bool (sub_825BB458)
#define N_GET_PLAYER_ID sub_825B5910              // () -> int
#define N_STORE_WANTED_LEVEL sub_825B6D58         // (player index, int*): player info +1400 -> +544 -> +200
#define N_CONVERT_INT_TO_PLAYERINDEX sub_825B5960  // (int) -> player index (as gta4_vr_cheats.cpp)
// HCAR (layouts read in the generated handlers)
#define N_APPLY_FORCE_TO_CAR sub_8259ECF0         // 12 args, the same unpacker sub_8258FE20 as the ped / object ones -> sub_82596698
#define N_IS_THIS_MODEL_A_CAR sub_8259B140        // (model) -> bool (sub_82593350)
#define N_SET_CHAR_HEADING sub_825C2FF0           // (ped, float deg) -> sub_825BB0E8 (test-only)
// Direct guest calls (no native): SMASH_CAR_WINDOW's sub_82595D10(car handle, index) reads the window component as
// *(0x82AA409C + 4 x index) (32-bit) and handles 28 (windscreen, +forward) / 29 (rear glass, -forward) itself; the
// IS_VEH_WINDOW_INTACT core sub_82389BE8(vehicle, component) answers nonzero = intact (0 also for a model without that bone).
// The door table 0x82AA4084 (6 words: door index -> component) precedes the window table; the door object = the 52-byte
// entry of veh+3960 (count veh+3964) with that component (sub_82378D08), its +28 = the open ratio (GET_DOOR_ANGLE_RATIO).
constexpr uint32_t kDoorTable = 0x82AA4084u;

// ---- entity pools (rage pool: +0 storage, +4 flag bytes (0x80 = free), +8 count, +12 size; handle = index << 8 |
// flag byte; walked by sub_8225D2B8, looked up by every handle native) ----
constexpr uint32_t kPedPool = 0x831D5388u;  // the char natives (gta4_vr_player.h PedPointer)
constexpr uint32_t kVehPool = 0x82FB0700u;  // SMASH_CAR_WINDOW / IS_VEH_WINDOW_INTACT (sub_82595D10, sub_82598498)
constexpr uint32_t kObjPool = 0x82DE5A50u;  // GET_OBJECT_COORDINATES / GET_OBJECT_MODEL (0x82591848, 0x82591D30)
struct Pool {
  uint32_t storage = 0, flags = 0, count = 0, size = 0;
  bool ok = false;
};
Pool ReadPool(const uint8_t* base, uint32_t global, uint32_t maxCount) {
  Pool p;
  const uint32_t a = L32(base, global);
  if (!a) return p;
  p.storage = L32(base, a);
  p.flags = L32(base, a + 4);
  p.count = L32(base, a + 8);
  p.size = L32(base, a + 12);
  p.ok = p.storage && p.flags && p.count && p.count <= maxCount && p.size >= 64 && p.size <= 0x4000;
  return p;
}
// The entity's matrix (*(entity + 32), rows right / forward / up / position), checked.
struct Mat {
  Vec3 r{}, f{}, u{}, p{};
  bool ok = false;
};
Mat EntityMatrix(const uint8_t* base, uint32_t e) {
  Mat m;
  const uint32_t a = L32(base, e + 32);
  if (!a) return m;
  m.r = LV(base, a);
  m.f = LV(base, a + 16);
  m.u = LV(base, a + 32);
  m.p = LV(base, a + 48);
  m.ok = R::finite(m.r) && R::finite(m.f) && R::finite(m.u) && R::finite(m.p) && std::fabs(m.p.x) < 1e5f &&
         std::fabs(m.p.y) < 1e5f && std::fabs(m.p.z) < 1e4f;
  return m;
}

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
uint64_t NowUs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
double ThreadCpuUs() {
  timespec t{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return double(t.tv_sec) * 1e6 + double(t.tv_nsec) * 1e-3;
}
std::string Prop(const char* name) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? std::string(text) : std::string();
}
int PropInt(const char* name, int fallback, int lo, int hi) {
  const std::string v = Prop(name);
  if (v.empty()) return fallback;
  char* end = nullptr;
  const long x = std::strtol(v.c_str(), &end, 10);
  return end != v.c_str() && x >= lo && x <= hi ? int(x) : fallback;
}
float PropFloat(const char* name, float fallback, float lo, float hi) {
  const std::string v = Prop(name);
  if (v.empty()) return fallback;
  char* end = nullptr;
  const float x = std::strtof(v.c_str(), &end);
  return end != v.c_str() && std::isfinite(x) && x >= lo && x <= hi ? x : fallback;
}

// ---- settings (1 Hz) ----
struct Settings {
  int mode = 0;  // 0 OFF, 1 RDR1
  bool dry = false;
  int log = 1, ftype = 1, parts = 7;
  float kick = 1.f;
  std::string spawn, test;
  // HCAR: HAND STOP 0 OFF / 1 CARS / 2 CARS + PEDS, CAR PUSH, CAR DOORS (menu rows; props win), push gain, force type
  int stop = 2, carFtype = 1;
  bool push = true, doors = true;
  bool doorProbe = false;  // debug.gta4.vr_door_probe
  float pushGain = 1.f;
  std::string hcarTest;
  // MELEE WEAPONS route (menu hand_melee2 GAME / PHYSICS; debug.gta4.vr_melee_game wins), the physics
  // fallback of a missed game press (debug.gta4.vr_melee_fallback), the open-hand press push (debug.gta4.vr_press_push),
  // the pressed action (debug.gta4.vr_melee_action, 59 MeleeAttack1)
  int melee = MG::kRoutePhysics, meleeAction = MG::kActionMeleeAttack1;
  bool meleeFallback = true, pressPush = true;
  bool weaponType = true;  // debug.gta4.vr_melee_wtype: the damage carries the weapon id
  // VR MELEE AI: a fist hit's damage - the game's damage with the player as the attacker (1, default) or the old
  // DAMAGE_CHAR without an attacker (0, control); debug.gta4.vr_melee_attacker
  MA::DamageRoute attacker = MA::kDamagePlayer;
  // VR bug 3: debug.gta4.vr_melee_rag 0 = the engine picks the reaction after the game damage (round 1), 1 = the
  // old SWITCH_PED_TO_RAGDOLL on every plan with a ragdoll, 2 (round 2) = the scripted ragdoll + the player's
  // damage event sent again when the ped is up (MA::Resends)
  // Unset = engine reaction for an upright pedestrian, retain recovery after interrupted attacks.
  MA::RagRule rag = MA::kRagNatural;
};
std::atomic<int> g_mode{0};
Settings g_set;
int64_t g_next_settings = 0;
quest_test_prop::LaunchBaseline g_base_spawn, g_base_test;  // launch leftovers of the test props
quest_test_prop::LaunchBaseline g_base_hcar;                // HCAR: debug.gta4.vr_hcar_test (the same rule)
void RefreshSettings(int64_t now) {
  if (now < g_next_settings) return;
  g_next_settings = now + 1000;
  const int p = PropInt("debug.gta4.vr_hands", -1, 0, 1);
  g_set.mode = p >= 0 ? p : std::clamp(quest_xr::menu::Setting("phys_hands", 0), 0, 1);
  g_set.dry = PropInt("debug.gta4.vr_hands_dry", 0, 0, 1) != 0;
  g_set.log = PropInt("debug.gta4.vr_hands_log", 1, 0, 2);
  g_set.ftype = PropInt("debug.gta4.vr_hands_ftype", 1, 0, 3);
  g_set.parts = PropInt("debug.gta4.vr_hands_parts", 7, 0, 7);
  g_set.kick = PropFloat("debug.gta4.vr_hands_kick", 1.f, 0.f, 5.f);
  g_set.spawn = g_base_spawn.Filter(Prop("debug.gta4.vr_hands_spawn"));
  g_set.test = g_base_test.Filter(Prop("debug.gta4.vr_hands_test"));
  if (g_base_spawn.IgnoredNow() || g_base_test.IgnoredNow())
    HLOG("baseline: vr_hands_spawn '%s' vr_hands_test '%s' were set before this launch - ignored (set a NEW value to act)",
         g_base_spawn.Base().c_str(), g_base_test.Base().c_str());
  {  // HCAR rows (quest_menu.cpp: the defaults there are the ONLY defaults; these fallbacks repeat them)
    const int ps = PropInt("debug.gta4.vr_hand_stop", -1, 0, 2);
    g_set.stop = ps >= 0 ? ps : std::clamp(quest_xr::menu::Setting("hand_stop", 2), 0, 2);
    const int pp = PropInt("debug.gta4.vr_car_push", -1, 0, 1);
    g_set.push = (pp >= 0 ? pp : std::clamp(quest_xr::menu::Setting("car_push", 1), 0, 1)) != 0;
    const int pd = PropInt("debug.gta4.vr_car_doors", -1, 0, 1);
    g_set.doors = (pd >= 0 ? pd : std::clamp(quest_xr::menu::Setting("car_doors", 1), 0, 1)) != 0;
    g_set.doorProbe = PropInt("debug.gta4.vr_door_probe", 0, 0, 1) != 0;
    g_set.pushGain = PropFloat("debug.gta4.vr_car_push_gain", 1.f, 0.f, 50.f);
    g_set.carFtype = PropInt("debug.gta4.vr_car_ftype", 1, 0, 3);
    g_set.hcarTest = g_base_hcar.Filter(Prop("debug.gta4.vr_hcar_test"));
    if (g_base_hcar.IgnoredNow())
      HLOG("baseline: vr_hcar_test '%s' was set before this launch - ignored (set a NEW value to act)", g_base_hcar.Base().c_str());
  }
  {  // quest_menu.cpp hand_melee2: the default there is the ONLY default; row 0 = GAME, 1 = PHYSICS
    const int pm = PropInt("debug.gta4.vr_melee_game", -1, 0, 1);
    g_set.melee = MG::ResolveRoute(pm >= 0, pm, std::clamp(quest_xr::menu::Setting("hand_melee2", 1), 0, 1));
    g_set.meleeFallback = PropInt("debug.gta4.vr_melee_fallback", 1, 0, 1) != 0;
    g_set.pressPush = PropInt("debug.gta4.vr_press_push", 1, 0, 1) != 0;
    g_set.meleeAction = PropInt("debug.gta4.vr_melee_action", MG::kActionMeleeAttack1, 0, MG::kActionMax - 1);
    g_set.weaponType = PropInt("debug.gta4.vr_melee_wtype", 1, 0, 1) != 0;
    const int pa = PropInt("debug.gta4.vr_melee_attacker", -1, 0, 1);
    g_set.attacker = MA::ResolveDamageRoute(pa >= 0, pa);
    const int pr = PropInt("debug.gta4.vr_melee_rag", -1, 0, 2);
    g_set.rag = MA::ResolveRagRule(pr >= 0, pr);
  }
  HandsLogFile(PropInt("debug.gta4.vr_hands_file", 0, 0, 1) != 0);
  g_mode.store(g_set.mode, std::memory_order_relaxed);
}

H::Config g_cfg;

// ---- candidates ----
struct PedCand {
  uint32_t vehicle = 0;
  uint32_t handle = 0, ptr = 0;
  Vec3 pos{}, prevPos{}, vel{}, right{1, 0, 0};
  bool body = false;
  R::Body b{};
  std::array<int, 2> inside{{-1, -1}};  // per hand: the capsule the tip was in last tick (open-hand edge)
  std::array<int64_t, 2> insideSince{}, pushNext{};  // VR FIX item 2: per hand the entry time, the press push cool-down
  bool havePrev = false;
  bool dead = false, mission = false;  // a body / a script's ped: a candidate only for the held weapon
  bool WeaponOnly() const { return dead || mission; }
};
struct CarCand {
  uint32_t handle = 0, ptr = 0, model = 0;
  H::Box box{};
  bool boxOk = false;
  Mat m{};
  // HCAR: a car model (IS_THIS_MODEL_A_CAR: hull / doors / screens only for cars), its hull, openings, door ratios, the
  // velocity from the matrix (per tick), the push contact per hand (edge) and the push episode for the "push car" line.
  bool isCar = false;
  HC::Hull hull{};
  HC::Openings open{};
  std::array<float, 4> ratio{};
  Vec3 prevPos{}, vel{};
  bool prevPosOk = false;
  std::array<bool, 2> contact{};
  int64_t dentAfter = 0;
  int64_t pushSince = 0, pushLast = 0;
  Vec3 pushStartPos{};
  float pushNs = 0;
  int pushTicks = 0, pushEdges = 0;
  std::array<HC::DoorGeom, 4> dg{};  // the doors' geometry (EnsureDoors, once per car, only when a hand comes near)
  bool dgOk = false;
};
struct ObjCand {
  uint32_t handle = 0, ptr = 0, model = 0;
  H::Box box{};
  float mass = 0;
  Mat m{};
};
constexpr unsigned kMaxPeds = 8, kMaxCars = 4, kMaxObjs = 6;
std::array<PedCand, kMaxPeds> g_peds{};
unsigned g_ped_n = 0;
std::array<CarCand, kMaxCars> g_cars{};
unsigned g_car_n = 0;
std::array<ObjCand, kMaxObjs> g_objs{};
unsigned g_obj_n = 0;
// model -> box cache (GET_MODEL_DIMENSIONS)
struct BoxCache {
  uint32_t model = 0;
  H::Box box{};
  bool ok = false;
};
std::array<BoxCache, 32> g_boxes{};
unsigned g_box_next = 0;
bool ModelBox(PPCContext& ctx, uint8_t* base, uint32_t model, H::Box* out) {
  for (const auto& c : g_boxes)
    if (c.model == model && model) {
      *out = c.box;
      return c.ok;
    }
  const uint32_t a = Scratch(ctx, 0), b = Scratch(ctx, 16);
  std::memset(base + a, 0, 32);
  Native(ctx, base, N_GET_MODEL_DIMENSIONS, {model, a, b});
  H::Box box{NativeVecOut(ctx, base, 0), NativeVecOut(ctx, base, 1)};
  auto& slot = g_boxes[g_box_next++ % g_boxes.size()];
  slot = {model, box, box.Valid() || (R::finite(box.mn) && R::finite(box.mx) && box.mx.x > box.mn.x)};
  *out = box;
  return slot.ok;
}

// ---- HCAR helpers ----
HC::Box HBox(const H::Box& b) { return {A3(b.mn), A3(b.mx)}; }
HC::Frame HFrame(const Mat& m) {
  HC::Frame f;
  f.r = A3(m.r);
  f.f = A3(m.f);
  f.u = A3(m.u);
  f.p = A3(m.p);
  f.ok = m.ok;
  return f;
}
HC::Levers g_hcl;
// IS_THIS_MODEL_A_CAR per model (cached; bikes / boats / helis / planes get no hull)
struct ModelKind {
  uint32_t model = 0;
  bool car = false;
};
std::array<ModelKind, 32> g_kinds{};
unsigned g_kind_next = 0;
bool ModelIsCar(PPCContext& ctx, uint8_t* base, uint32_t model) {
  for (const auto& k : g_kinds)
    if (k.model == model && model) return k.car;
  const bool car = model && (Native(ctx, base, N_IS_THIS_MODEL_A_CAR, {model}) & 0xFF) != 0;
  g_kinds[g_kind_next++ % g_kinds.size()] = {model, car};
  return car;
}
// The vehicle of a handle (the pool lookup of every vehicle native, sub_82595D10's prologue), 0 = gone.
uint32_t VehPtr(const uint8_t* base, uint32_t handle) {
  const Pool p = ReadPool(base, kVehPool, 4096);
  const uint32_t i = handle >> 8;
  return handle && p.ok && i < p.count && base[p.flags + i] == (handle & 0xFF) ? p.storage + p.size * i : 0u;
}
// The door object of door index 0..5 (sub_82378D08 over veh+3960 / +3964), 0 = none (a two-door car's rear doors).
uint32_t DoorObj(const uint8_t* base, uint32_t veh, int door) {
  if (!veh || door < 0 || door > 5) return 0;
  const uint32_t comp = L32(base, kDoorTable + 4u * uint32_t(door));
  const int32_t n = int32_t(L32(base, veh + 3964));
  const uint32_t arr = L32(base, veh + 3960);
  if (n <= 0 || n > 16 || !arr) return 0;
  for (int32_t i = 0; i < n; ++i)
    if (L32(base, arr + 52u * uint32_t(i)) == comp) return arr + 52u * uint32_t(i);
  return 0;
}
float DoorRatioAt(const uint8_t* base, uint32_t obj) {  // the door object's +28
  const float r = LF(base, obj + 28);
  return std::isfinite(r) ? r : 0.f;
}
float DoorRatio(const uint8_t* base, uint32_t veh, int door) {  // = GET_DOOR_ANGLE_RATIO (sub_82596CD8: door +28)
  const uint32_t d = DoorObj(base, veh, door);
  return d ? DoorRatioAt(base, d) : 0.f;
}
// sub_82389BE8(vehicle, component 28 / 29): the windscreen / rear glass intact (nonzero), as IS_VEH_WINDOW_INTACT's core.
bool ScreenIntact(PPCContext& ctx, uint8_t* base, uint32_t veh, int screen) {
  if (!veh || screen < 0 || screen > 1) return false;
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u32 = veh;
  ctx.r4.u32 = HC::kScreenComponent[size_t(screen)];
  sub_82389BE8(ctx, base);
  const bool intact = (ctx.r3.u32 & 0xFF) != 0;
  ctx = saved;
  return intact;
}
// SMASH_CAR_WINDOW's core sub_82595D10(car handle, index) with the index that makes its *(0x82AA409C + 4 x index) read
// land on a scratch word holding component 28 / 29 (HC::IndexForWord): the engine's own smash request for the screen.
void SmashScreen(PPCContext& ctx, uint8_t* base, uint32_t car, int screen) {
  if (screen < 0 || screen > 1) return;
  const uint32_t word = Scratch(ctx, 300) & ~3u;
  S32(base, word, HC::kScreenComponent[size_t(screen)]);
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u32 = car;
  ctx.r4.u32 = HC::IndexForWord(word);
  sub_82595D10(ctx, base);
  ctx = saved;
}

// ---- car doors by hand: direct engine calls on a door object (addresses and argument registers read in the
// generated code; the door object: +0 component, +8 / +12 open / closed angle (rad), +16 flags, +28 ratio) ----
constexpr uint32_t kDoorLatched = 0x100u, kDoorDriven = 0x200u, kDoorDrivenHold = 0x400u;
constexpr uint32_t kVehLock = 4784, kVehAlarm = 3896, kVehSeats = 3904, kModelTable = 0x82B3A1A0u;
uint32_t DoorFlags(const uint8_t* base, uint32_t door) { return L32(base, door + 16); }
// sub_82458088(door, f1 ratio, r5 flags): the target ratio (no lock check). 0x200 drives for one frame, then the door swings.
void DoorSet(PPCContext& ctx, uint8_t* base, uint32_t door, float ratio, uint32_t flags) {
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u32 = door;
  ctx.r5.u32 = flags;
  ctx.f1.f64 = double(ratio);
  sub_82458088(ctx, base);
  ctx = saved;
}
uint32_t Call2(PPCContext& ctx, uint8_t* base, GuestFn fn, uint32_t r3, uint32_t r4) {
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u32 = r3;
  ctx.r4.u32 = r4;
  fn(ctx, base);
  const uint32_t r = ctx.r3.u32;
  ctx = saved;
  return r;
}
void DoorLatch(PPCContext& ctx, uint8_t* base, uint32_t door, uint32_t veh) { Call2(ctx, base, sub_82459580, door, veh); }
// The player's enter-car task runs (from the walk to the door on): sub_82159078(*(ped+540) + 736, task 734, 0) as
// IS_CHAR_GETTING_IN_TO_A_CAR (sub_825BF0C8), without its "stage >= 15" - the game animates the door from here.
bool EnteringCar(PPCContext& ctx, uint8_t* base, uint32_t ped) {
  const uint32_t ai = ped ? L32(base, ped + 540) : 0;
  if (!ai) return false;
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u32 = ai + 736;
  ctx.r4.u32 = 734;
  ctx.r5.u32 = 0;
  sub_82159078(ctx, base);
  const bool on = (ctx.r3.u32 & 0xFF) != 0;
  ctx = saved;
  return on;
}
bool DoorAttached(PPCContext& ctx, uint8_t* base, uint32_t door, uint32_t veh) {
  return (Call2(ctx, base, sub_82458748, door, veh) & 0xFF) != 0;
}
// The living driver (seat 0, health over the game's dead threshold 100: the enter task's lock 5 rule).
bool LivingDriver(const uint8_t* base, uint32_t veh) {
  const uint32_t ped = L32(base, veh + kVehSeats);
  return ped && LF(base, ped + 484) > 100.f;
}
// The bone index of a vehicle component (sub_82458250: model info +196), -1 = the model has none.
int CompBone(const uint8_t* base, uint32_t veh, uint32_t comp) {
  const int16_t id = int16_t(L32(base, veh + 44) & 0xFFFF);
  if (id < 0) return -1;
  const uint32_t info = L32(base, kModelTable + 4u * uint32_t(id)), map = info ? L32(base, info + 196) : 0;
  const int32_t bone = map ? int32_t(L32(base, map + 4u * comp)) : -1;
  return bone >= 0 && bone < 256 ? bone : -1;
}
// sub_822832E8(vehicle, bone): the bone's matrix in vehicle space (position +48).
bool BoneLocal(PPCContext& ctx, uint8_t* base, uint32_t veh, uint32_t comp, Vec3* out) {
  const int bone = CompBone(base, veh, comp);
  if (bone < 0) return false;
  const uint32_t m = Call2(ctx, base, sub_822832E8, veh, uint32_t(bone));
  if (!m) return false;
  *out = LV(base, m + 48);
  return R::finite(*out);
}
// The four doors' geometry of a car (once per car: the hinge bones and the open angles do not change), one line per model.
void EnsureDoors(PPCContext& ctx, uint8_t* base, CarCand& c) {
  if (c.dgOk) return;
  c.dgOk = true;
  std::array<HC::DoorBones, 4> b{};
  for (int d = 0; d < 4; ++d) {
    const uint32_t obj = DoorObj(base, c.ptr, d);
    if (!obj) continue;
    Vec3 h{};
    HC::DoorBones& bd = b[size_t(d)];
    bd.hingeOk = BoneLocal(ctx, base, c.ptr, L32(base, obj), &h);
    bd.hinge = A3(h);
    bd.openRad = LF(base, obj + 8);
    bd.closedRad = LF(base, obj + 12);
  }
  for (int d = 0; d < 4; ++d) {
    if (d < 2) {
      b[size_t(d)].rearOk = b[size_t(d + 2)].hingeOk;
      b[size_t(d)].rearHingeY = b[size_t(d + 2)].hinge[1];
    }
    c.dg[size_t(d)] = HC::DoorFromBones(HBox(c.box), d, c.open.twoDoor, b[size_t(d)], g_hcl);
  }
  static std::array<uint32_t, 16> seen{};
  static unsigned next = 0;
  if (std::find(seen.begin(), seen.end(), c.model) != seen.end()) return;
  seen[next++ % seen.size()] = c.model;
  char t[4][96] = {};
  for (int d = 0; d < 4; ++d) {
    const HC::DoorGeom &g = c.dg[size_t(d)], e = HC::DoorAt(HBox(c.box), d, c.open.twoDoor, g_hcl);
    if (g.ok && DoorObj(base, c.ptr, d))
      std::snprintf(t[d], sizeof t[d], "%s (%.2f %.2f) len %.2f %.0f deg, box (%.2f %.2f) len %.2f", g.real ? "bone" : "BOX", g.hinge[0],
                    g.hinge[1], g.len, g.maxDeg, e.hinge[0], e.hinge[1], e.len);
    else
      std::snprintf(t[d], sizeof t[d], "none");
  }
  HLOG("door model %08X hinges FL %s | FR %s | RL %s | RR %s", c.model, t[0], t[1], t[2], t[3]);
}
// The doors now (<= 4 objects): the engine's ratio and latch.
struct LiveDoors {
  HC::CarDoors c{};
  std::array<uint32_t, 4> obj{};
};
LiveDoors ReadDoors(const uint8_t* base, const CarCand& c) {
  LiveDoors l{};
  l.c.g = c.dg;
  for (int d = 0; d < 4; ++d) {
    const size_t i = size_t(d);
    l.obj[i] = DoorObj(base, c.ptr, d);
    if (!l.obj[i]) continue;
    const float r = LF(base, l.obj[i] + 28);
    l.c.ratio[i] = std::isfinite(r) ? r : 0.f;
    const uint32_t fl = DoorFlags(base, l.obj[i]);
    l.c.latched[i] = (fl & kDoorLatched) != 0;
    l.c.ok[i] = (fl & 0x80000u) == 0;  // 0x80000: seen broken off
  }
  return l;
}

// ---- hands ----
struct Hand {
  R::FistGate gate{};
  R::FistHold fist{};
  R::Swing arm{};  // the arm's local speed for the open hand (never strikes: threshold 99)
  Vec3 prevTip{};
  Vec3 prevTipL{};  // the tip in OpenXR LOCAL at the last tick (glass / props: the swing without locomotion / turns)
  uint64_t prevUs = 0;
  bool prevOk = false;
  // HCAR: the grip (world) of the last tick (push velocity)
  Vec3 prevGripW{};
  bool prevGripOk = false;
  std::array<HC::PassMem, kMaxCars> pushPass{};  // the push clip's opening memory per car slot
  MG::SwingEdge mEdge{};  // VR FIX item 2: one game melee press per fist swing
};
std::array<Hand, 2> g_hand{};
uint64_t g_tick = 0, g_last_scan = 0, g_last_serial = 0;
int64_t g_last_display = 0;
int g_weapon = 0;
uint32_t g_player_ped_ptr = 0;
H::Budget g_budget;
// VR FIX item 2: the game melee press (one at a time) and its pending confirmation
MG::Tuning g_mt;
MG::PushTuning g_pt;
MG::Press g_press;
MG::Pending g_pend;
Vec3 g_pend_dir{};
float g_pend_speed = 0;
int g_pend_zone = 0;
int g_pend_wanted = -1;  // VR MELEE AI: the player's wanted level at the press (the reaction probe's "before")
// VR MELEE AI: the player (handle, pointer, origin) of this tick for the game damage (attacker / source), and the
// reaction probes of the hits applied with the player as the attacker (or landed by the game's melee)
uint32_t g_me = 0, g_me_ptr = 0;
Vec3 g_me_pos{};
MA::Probes g_probes;
// Verify the reverse damage direction independently of melee/combat state.
// Sample only the most recently struck ped, with a fresh baseline on each hit.
struct CounterWatch {
  uint32_t ped = 0, player = 0;
  int64_t start = 0, next = 0;
  bool baseline = false;
} g_counter;
// The melee weapon in a hand (gta4_vr_melee_weapon_logic.h): one body, the shaft learned per type, the 5 s counters.
struct WeaponHold {
  MW::Body body{};
  int hand = -1, type = 0;
  std::array<std::array<MW::Learner, 4>, 2> learn{};  // [hand][weapon]
  std::array<H::Box, 4> box{};
  std::array<bool, 4> boxOk{};
  int64_t nextBox = 0;
  Vec3 prevGripL{}, prevPlayer{};
  uint32_t strikes = 0, cars = 0, slow = 0, refused = 0;
  float maxMps = 0;
};
WeaponHold g_wh;
MW::Tuning g_wt;
MA::Resends g_resends;  // VR bug 3 round 2 (F3b): the player's damage event re-sent when a scripted-NM ped is up

struct Kick {
  uint32_t handle = 0;
  Vec3 impulse{};
  int64_t until = 0, measureAt = 0;
  Vec3 startPos{};
  bool applied = false, object = false;
  int hand = 0;
};
std::array<Kick, 6> g_kicks{};

struct Stats {
  uint64_t ticks = 0, active = 0, scans = 0, pedsSeen = 0, carsSeen = 0, objsSeen = 0, bodies = 0, strikes = 0, touches = 0,
           glass = 0, props = 0, refused = 0, kicks = 0, kicksDropped = 0, dry = 0;
  double cpuUs = 0, cpuMax = 0, scanUs = 0;
  uint32_t poolPeds = 0, poolCars = 0, poolObjs = 0;
  unsigned closedWhy = 0, gateLogs = 0;  // H::GateBit OR over the window; gate change lines in the window
  // HCAR (script side): push ticks / edges / impulse, door events, screens, published cars / ped bodies
  uint64_t pushTicks = 0, pushEdges = 0, doorGrabs = 0, doorMoves = 0, doorRel = 0, doorShut = 0, doorLocked = 0, doorLost = 0,
           doorHover = 0, doorForced = 0, doorPush = 0,
           screens = 0, screenRefused = 0, pubCars = 0, pubPeds = 0, pubs = 0;
  double pushNs = 0;
  // VR FIX item 2: fist swings (game route), presses, swings without a target, refused (cool-down / pending), verdicts,
  // touches of the pending target by the VR fist, open-hand press pushes
  uint64_t mSwings = 0, mPresses = 0, mNoTarget = 0, mRefused = 0, mGameHits = 0, mFallbacks = 0, mMisses = 0, mTouched = 0,
           pressPushes = 0;
  // VR MELEE AI: fist damage per path (MA::Path), the player recorded as the attacker afterwards
  // (HAS_CHAR_BEEN_DAMAGED_BY_CHAR), refused game-damage calls, the probes' AI reactions (MA::React)
  std::array<uint64_t, MA::kPathCount> dmgPath{};
  std::array<uint64_t, MA::kReactCount> react{};
  uint64_t byPlayer = 0, dmgRefused = 0, dmgDeadSkip = 0;
  uint64_t rag[MA::kRagDecisionCount] = {};  // VR bug 3: the ragdoll decision of each plan with a ragdoll (5 s line)
  // VR bug 3 round 2: resends armed per reason (new arms), re-arms, and the outcome of each due resend
  std::array<uint64_t, MA::kResendWhyCount> resendArmed{};
  std::array<uint64_t, MA::kResendOutcomeCount> resendOut{};
  uint64_t resendRearmed = 0;
  uint64_t resendHeld = 0;  // round 3: due slots held for want of a valid attacker (gate closed / stale / dead)
};
Stats g_st;
// HCAR (IK side, skeleton thread -> the 5 s "hcar" line): per hand the updates clipped (|offset| > 2 mm) / seen, the
// deepest raw clip (mm), ped clips, opening passes, grab draws; refused (no fresh scene) updates.
struct HcarIkStats {
  std::atomic<uint32_t> seen[2], clipped[2], peds[2], passes[2], grabs[2], maxMm[2], noScene;
};
HcarIkStats g_hik{};
int64_t g_next_log = 0;

// ---- the synthetic test (debug.gta4.vr_hands_test): a right-hand swing at the nearest target ----
struct Test {
  std::string last;
  int kind = 0;  // 1 fist, 2 slap, 3 car, 4 prop, 5 a melee weapon at a ped, 6 at a car
  MW::TestSpec spec{};
  float mps = 4.f;
  int64_t start = 0;
  bool active = false, aimed = false;
  Vec3 from{}, dir{}, target{};
  float dist = 0;
  uint32_t targetHandle = 0, targetBone = 0;
  // diagnostics for the test summary line
  int ticks = 0, fistTicks = 0, windows = 0, strokes = 0, sweeps = 0, struck = 0, acted = 0, followed = 0;
  float maxSpeed = 0, minDist = 1e9f;
  std::array<int, H::kGlassFailCount> glassFail{};
};
Test g_test;
void TestSummary(const char* how) {
  const Test& t = g_test;
  HLOG("test %s: kind %d target %08X ticks %d fist-gate %d stroke-opened %d window-ticks %d sweeps %d struck %d acted %d "
       "max swing %.2f m/s min tip-capsule %.3f m followed %d | glass fails hit %d box %d side %d band %d edge %d speed %d",
       how, t.kind, t.targetHandle, t.ticks, t.fistTicks, t.strokes, t.windows, t.sweeps, t.struck, t.acted, t.maxSpeed,
       t.minDist > 1e8f ? -1.f : t.minDist, t.followed, t.glassFail[0], t.glassFail[1], t.glassFail[2], t.glassFail[3],
       t.glassFail[4], t.glassFail[5]);
}
struct Spawn {
  std::string last;
  int kind = 0;  // 1 ped, 2 car, 3 object
  uint32_t model = 0;
  unsigned objModel = 0;  // index into kObjModels being tried
  int64_t until = 0;
  uint32_t car = 0, obj = 0;  // the last spawned car / object (the synthetic test aims at them first)
};
Spawn g_spawn;
// Light dynamic props of the game's own map images (xbox360/data/maps/props/roadside/works.ide BM_CONE_1, bins.ide
// CJ_BIN_1, rubbish.ide BM_GasCan_Mid), tried in order (IS_MODEL_IN_CDIMAGE); the hands still check physics and mass.
constexpr const char* kObjModels[] = {"bm_cone_1", "cj_bin_1", "bm_gascan_mid"};
// SMASH_CAR_WINDOW is queued (H::GlassVerify): the window is read again 300 / 1500 ms later.
std::array<H::GlassVerify, 4> g_glass_verify{};
// The gate state for the change log.
unsigned g_gate_why = 0;
int64_t g_gate_since = 0;

// ---- HCAR: the scene published for the IK (ClipIkHands, skeleton thread) ----
struct HcarPub {
  std::mutex mu;
  bool live = false;
  int64_t ms = 0;
  HC::Scene scene{};
  std::array<uint32_t, HC::kMaxCars> ptr{};
  unsigned freeMask = 0;
  std::array<bool, 2> grabOn{};
  std::array<HC::V3, 2> grab{};
  // the unattended test's right hand for the IK (stop / door / push): grip pose + grip value
  bool testOn = false;
  HC::V3 testGrip{};
  HC::Rows testRows{};
  float testGripValue = 0;
};
HcarPub g_pub;
void HcarUnpublish() {
  std::lock_guard<std::mutex> lock(g_pub.mu);
  g_pub.live = false;
  g_pub.testOn = false;
}

// ---- HCAR unattended test (debug.gta4.vr_hcar_test stop[:cm] | door | push | screen | place[:lock]) ----
struct HcarTest {
  std::string last;
  int kind = 0;  // 1 stop, 2 door, 3 push, 4 screen, 5 place (the player beside the front door, its car's lock set; ends)
  int lock = -1;
  float cm = 15.f;
  int64_t t0 = 0;
  int phase = 0;  // 0 find the car and place the player, 1 settle, 2 run
  uint32_t car = 0;
  int side = -1, door = 0;
  int64_t nextLog = 0;
  // the synthetic right hand of this tick (world grip, palm rows, grip value, tip in world / LOCAL)
  bool hand = false;
  Vec3 grip{}, tipW{}, tipL{};
  HC::Rows rows{};
  float gripValue = 0;
  // results
  float maxRatio = 0, pushNs = 0;
  int pushTicks = 0, screenHit = -1, grabs = 0, shuts = 0, releases = 0, locked = 0;
  Vec3 carStart{};
};
HcarTest g_ht;

void ResetAll() {
  g_wh = {};
  g_pend = {};
  g_hand = {};
  g_peds = {};
  g_ped_n = g_car_n = g_obj_n = 0;
  g_kicks = {};
  g_probes = {};
  g_counter = {};
  g_resends = {};
}

// ---------------------------------------------------------------------------------------------------------------------
void Pulse(int hand, float amp, int ms) {
  if (amp > 0.f && ms > 0) quest_xr::Pulse(hand, amp, ms);
}

// ---- car doors by hand (HCAR; pure rules gta4_vr_hands_car_logic.h) ----
// Its own per-hand state: a hand may open a door while the C8 hand body is not free (the weapon in the other hand).
struct DoorHand {
  HC::DoorHold hold{};
  uint32_t car = 0;       // the held door's car handle
  bool primed = false;    // the setter's previous target is the live ratio (0x400 once, then 0x200 every tick)
  bool opened = false;    // our drive unlatched it: latched again = the engine's own latch
  HC::PushMem push{};
  bool pushing = false, pushPrimed = false;
  uint32_t hoverCar = 0;
  int hoverDoor = -1;
  int64_t hoverNext = 0, buzz2 = 0;
  bool claim = false;
  float prevGrip = 0;
  bool prevOk = false;
  int pullStep = 0;
  unsigned ticks = 0, still = 0, stillAll = 0;  // held ticks; ticks in a row / in all with a still hand
  float lagMax = 0, stillErr = 0;  // the engine's ratio off the target: at all / past 10 still ticks (0 = the door is kept)
  bool grabOn = false;  // the IK draws the hand at the held point (RDR1 grabVisual)
  HC::V3 grabW{};
};
std::array<DoorHand, 2> g_dh{};
bool g_door_near = false;  // a car within doorCarM of a hand (this tick)

// The engine's door to `want` for this frame. A latched door stays latched until the hand has it past the latch band.
void DoorDrive(PPCContext& ctx, uint8_t* base, uint32_t obj, float want, bool* primed) {
  if (g_set.dry) return;
  if (!*primed) {
    DoorSet(ctx, base, obj, DoorRatioAt(base, obj), kDoorDrivenHold);  // no false speed from a stale previous target
    *primed = true;
  }
  DoorSet(ctx, base, obj, want, kDoorDriven);
}
// The drive lives one frame: a script tick without a new hand pose (the same serial, no new display time) keeps a held door.
void DoorKeep(PPCContext& ctx, uint8_t* base) {
  for (auto& d : g_dh) {
    if (!d.hold.on || !d.primed || d.hold.locked || g_set.dry) continue;
    const uint32_t veh = VehPtr(base, d.car), obj = veh ? DoorObj(base, veh, d.hold.door) : 0;
    if (!obj || (DoorFlags(base, obj) & (kDoorDriven | kDoorLatched))) continue;
    DoorSet(ctx, base, obj, d.hold.ratio, kDoorDriven);
  }
}
// Lets a held door go for a reason other than the hand opening it: nearly closed = latched, else it swings.
void DoorDrop(PPCContext& ctx, uint8_t* base, int h, HC::DropWhy why) {
  DoorHand& d = g_dh[size_t(h)];
  if (d.hold.on) {
    const uint32_t veh = VehPtr(base, d.car), obj = veh ? DoorObj(base, veh, d.hold.door) : 0;
    const float r = obj ? DoorRatioAt(base, obj) : -1.f;
    const bool latch = obj && why != HC::kDropDoor && !d.hold.locked && !(DoorFlags(base, obj) & kDoorLatched) &&
                       std::max(r, d.hold.ratio) <= g_hcl.latchRatio;
    if (latch && !g_set.dry) DoorLatch(ctx, base, obj, veh);
    HLOG("door drop hand %d car %08X door %d: %s | ratio %.2f (engine %.2f)%s", h, d.car, d.hold.door, HC::kDropWhyNames[why],
         d.hold.ratio, r, latch ? " -> latched shut" : "");
    ++g_st.doorLost;
  }
  d = DoorHand{};
}
void DoorDropAll(PPCContext& ctx, uint8_t* base, HC::DropWhy why) {
  for (int h = 0; h < 2; ++h) DoorDrop(ctx, base, h, why);
  g_door_near = false;
  gta4_vr_hcar_link::g_door_claim.store(0, std::memory_order_relaxed);
}

struct DoorIn {
  bool ok = false;
  Vec3 grip{};
  float squeeze = 0;
};
// One tick of both hands against the doors of ONE car (the held door's, else the nearest one within doorCarM of a hand).
// Returns the mask of hands the doors own this tick (no fist / touch / glass / prop / push for them).
unsigned DoorTick(PPCContext& ctx, uint8_t* base, const std::array<DoorIn, 2>& in, unsigned hands, float dtS, int64_t now) {
  unsigned acted = 0;
  for (int h = 0; h < 2; ++h) {
    DoorHand& d = g_dh[size_t(h)];
    d.grabOn = false;
    if (d.buzz2 && now >= d.buzz2) {
      d.buzz2 = 0;
      Pulse(h, .8f, 60);
    }
    if (!(hands >> h & 1u) && (d.hold.on || d.prevOk)) DoorDrop(ctx, base, h, HC::kDropHand);
  }
  const bool held = g_dh[0].hold.on || g_dh[1].hold.on;
  CarCand* car = nullptr;
  float best = g_hcl.doorCarM;
  for (unsigned i = 0; i < g_car_n; ++i) {
    CarCand& c = g_cars[i];
    if (!c.isCar || !c.m.ok || !c.boxOk) continue;
    if (held) {
      if (c.handle == g_dh[0].car || c.handle == g_dh[1].car) car = &c;
      continue;
    }
    const HC::Frame f = HFrame(c.m);
    for (int h = 0; h < 2; ++h) {
      if (!(hands >> h & 1u)) continue;
      const float dist = HC::BoxDist(HBox(c.box), HC::ToLocal(f, A3(in[size_t(h)].grip)));
      if (dist < best) best = dist, car = &c;
    }
  }
  g_door_near = car != nullptr;
  if (!car) {
    for (int h = 0; h < 2; ++h) {
      DoorDrop(ctx, base, h, HC::kDropCar);
      if (hands >> h & 1u) g_dh[size_t(h)].prevGrip = in[size_t(h)].squeeze, g_dh[size_t(h)].prevOk = true;
    }
    gta4_vr_hcar_link::g_door_claim.store(0, std::memory_order_relaxed);
    return 0;
  }
  EnsureDoors(ctx, base, *car);
  LiveDoors ld = ReadDoors(base, *car);
  const HC::Frame f = HFrame(car->m);
  HC::DropIn di{};
  di.row = g_set.doors;
  di.carMps = car->vel.length();
  di.driver = LivingDriver(base, car->ptr);
  di.entering = (held || g_dh[0].pushing || g_dh[1].pushing) && EnteringCar(ctx, base, g_me_ptr);
  HC::DropIn ci = di;
  ci.driver = false;  // a car with a living driver still answers the squeeze (JudgeLock refuses, with the buzz)
  const HC::DropWhy carWhy = HC::DropCheck(ci, g_hcl);
  unsigned claims = 0;
  for (int h = 0; h < 2; ++h) {
    if (!(hands >> h & 1u)) continue;
    DoorHand& d = g_dh[size_t(h)];
    DoorHand& o = g_dh[size_t(1 - h)];
    const float squeeze = in[size_t(h)].squeeze;
    const HC::V3 p = HC::ToLocal(f, A3(in[size_t(h)].grip));
    bool hover = false;
    if (d.hold.on) {
      const int door = d.hold.door;
      const size_t i = size_t(door);
      HC::DropIn dh = di;
      dh.car = car->handle == d.car;
      dh.door = ld.obj[i] && ld.c.ok[i] && DoorAttached(ctx, base, ld.obj[i], car->ptr);
      const HC::DropWhy why = HC::DropCheck(dh, g_hcl);
      if (why != HC::kDropNone) {
        DoorDrop(ctx, base, h, why);
      } else {
        const HC::DoorGeom& g = ld.c.g[i];
        ++d.ticks;
        if (d.primed) {
          const float off = std::fabs(ld.c.ratio[i] - d.hold.ratio);
          d.lagMax = std::max(d.lagMax, off);
          if (d.still > 10) d.stillErr = std::max(d.stillErr, off), ++d.stillAll;
        }
        if (d.opened && ld.c.latched[i]) {  // the engine latched it under the hand (closing faster than 1 ratio/s)
          d.opened = d.primed = false;
          d.hold.ratio = 0.f;
          ++g_st.doorShut;
          if (h == 1 && g_ht.kind) ++g_ht.shuts;
          Pulse(h, .5f, 35);
          HLOG("door latch shut hand %d car %08X door %d: by the engine under the hand", h, d.car, door);
        }
        const HC::DoorHold was = d.hold;
        const HC::DoorStep ds = HC::HoldTick(d.hold, g, p, squeeze, dtS, ld.c.ratio[i], g_hcl);
        d.still = ds.ev == HC::kDoorNone ? d.still + 1 : 0;
        if (was.locked && d.hold.on && d.hold.locked && int(d.hold.pull / .025f) > d.pullStep) {
          d.pullStep = int(d.hold.pull / .025f);
          Pulse(h, std::min(.25f + .15f * float(d.pullStep), .8f), 25);  // the pull grows
        }
        if (ds.ev == HC::kDoorForced) {
          const uint32_t alarm0 = L32(base, car->ptr + kVehAlarm) >> 16;
          uint32_t rang = 0;
          if (!g_set.dry) {
            S32(base, car->ptr + kVehLock, 1u);
            rang = Call2(ctx, base, sub_8237F1B8, car->ptr, 0u);
          }
          ++g_st.doorForced;
          Pulse(h, 1.f, 140);
          HLOG("door forced hand %d car %08X door %d: pull %.2f m, lock %d -> %u, alarm %u -> %u (%s)%s", h, d.car, door, d.hold.pull, 7,
               L32(base, car->ptr + kVehLock), alarm0, L32(base, car->ptr + kVehAlarm) >> 16, rang & 0xFF ? "started" : "not armed",
               g_set.dry ? " (DRY)" : "");
        }
        if (d.hold.on) {
          if (!d.hold.locked && HC::DriveNow(ld.c.latched[i], d.hold.ratio, g_hcl)) {
            DoorDrive(ctx, base, ld.obj[i], d.hold.ratio, &d.primed);
            d.opened = !g_set.dry;
          }
          d.grabOn = true;
          d.grabW = HC::ToWorld(f, HC::HeldAt(d.hold, g));
          car->ratio[i] = d.hold.ratio;
          g_st.doorMoves += ds.ev == HC::kDoorMove;
        } else {
          const bool shut = ds.ev == HC::kDoorShut;
          if (shut && !ld.c.latched[i] && !g_set.dry) DoorLatch(ctx, base, ld.obj[i], car->ptr);
          if (ds.ev == HC::kDoorRelease) ++g_st.doorRel;
          if (shut) ++g_st.doorShut;
          if (h == 1 && g_ht.kind) {
            g_ht.releases += ds.ev == HC::kDoorRelease;
            g_ht.shuts += shut;
          }
          if (shut && !ld.c.latched[i]) Pulse(h, .5f, 35);
          HLOG("door %s hand %d car %08X door %d ratio %.2f (engine %.2f) held %u ticks, lag max %.2f, still %u ticks off %.3f, pull %.2f%s",
               shut ? "latch shut" : HC::kDoorEventNames[ds.ev], h, d.car, door, was.ratio, ld.c.ratio[i], d.ticks, d.lagMax,
               d.stillAll, d.stillErr, was.pull, g_set.dry ? " (DRY)" : "");
          d.hold = HC::DoorHold{};
          d.car = 0;
          d.primed = d.opened = false;
          d.push = HC::PushMem{};  // the hand is on the leaf: no push until it was clear of it
        }
        acted |= 1u << h;
        hover = true;
      }
    } else if (carWhy == HC::kDropNone && !(o.hold.on && o.car != car->handle)) {
      const HC::LeafPick pk = HC::PickLeaf(ld.c, p, g_hcl);
      const bool other = pk.door >= 0 && o.hold.on && o.hold.door == pk.door;
      hover = pk.door >= 0 && !other;
      if (hover && (d.hoverCar != car->handle || d.hoverDoor != pk.door)) {
        d.hoverCar = car->handle;
        d.hoverDoor = pk.door;
        if (now >= d.hoverNext) {
          d.hoverNext = now + 700;
          Pulse(h, .15f, 15);
          ++g_st.doorHover;
          HLOG("door hover hand %d car %08X door %d at %.2f m from the leaf, ratio %.2f lock %u", h, car->handle, pk.door, pk.dist,
               ld.c.ratio[size_t(pk.door)], L32(base, car->ptr + kVehLock));
        }
      } else if (!hover) {
        d.hoverCar = 0;
        d.hoverDoor = -1;
      }
      if (hover && d.prevOk && HC::GripClosed(d.prevGrip, squeeze, g_hcl)) {
        const size_t i = size_t(pk.door);
        const int lock = int(L32(base, car->ptr + kVehLock));
        const uint32_t pane = L32(base, kDoorTable + 24u + 4u * uint32_t(pk.door));  // the window component of the door
        const bool intact = (Call2(ctx, base, sub_82389BE8, car->ptr, pane) & 0xFF) != 0;
        const bool attached = DoorAttached(ctx, base, ld.obj[i], car->ptr);
        const HC::LockVerdict v = HC::JudgeLock(lock, intact, di.driver);
        if (!attached || v == HC::kLockRefuse) {
          ++g_st.doorLocked;
          if (h == 1 && g_ht.kind) ++g_ht.locked;
          Pulse(h, .8f, 60);  // the clear refusal: two strokes
          d.buzz2 = now + 150;
          HLOG("door refused hand %d car %08X door %d: %s, lock %d window %s", h, car->handle, pk.door,
               !attached ? "broken off" : di.driver ? "living driver" : "locked", lock, intact ? "intact" : "broken / none");
        } else {
          if (v == HC::kLockUnlock && !g_set.dry) {
            S32(base, car->ptr + kVehLock, 1u);
            if (HC::LockAlarms(lock)) Call2(ctx, base, sub_8237F1B8, car->ptr, 0u);
          }
          d.hold = HC::BeginHold(car->handle, pk.door, ld.c.g[i], ld.c.ratio[i], p, pk, v == HC::kLockForce);
          d.car = car->handle;
          d.primed = d.opened = false;
          d.pullStep = 0;
          d.ticks = d.still = d.stillAll = 0;
          d.lagMax = d.stillErr = 0;
          d.pushing = false;
          d.grabOn = true;
          d.grabW = HC::ToWorld(f, HC::HeldAt(d.hold, ld.c.g[i]));
          ++g_st.doorGrabs;
          if (h == 1 && g_ht.kind) ++g_ht.grabs;
          Pulse(h, v == HC::kLockForce ? .5f : .35f, v == HC::kLockForce ? 40 : 25);
          HLOG("door grab hand %d car %08X model %08X door %d at %.2f m, ratio %.2f lock %d window %s -> %s", h, car->handle, car->model,
               pk.door, pk.dist, ld.c.ratio[i], lock, intact ? "intact" : "broken / none", HC::kLockVerdictNames[v]);
          acted |= 1u << h;
        }
      }
      if (!d.hold.on && !di.driver) {  // the hand against an open door's leaf (the nearest contact)
        bool push = false;
        for (int door = 0; door < 4 && !push; ++door) {
          const size_t i = size_t(door);
          if (!ld.obj[i] || !ld.c.ok[i] || (o.hold.on && o.hold.door == door)) continue;
          if (d.push.door >= 0 && d.push.side && d.push.door != door && d.push.car == car->handle) continue;
          const HC::LeafPush lp = HC::PushLeaf(d.push, car->handle, door, ld.c.g[i], ld.c.ratio[i], ld.c.latched[i], p, dtS, g_hcl);
          if (!lp.contact) continue;
          push = true;
          if (!d.pushing) {
            d.pushPrimed = false;
            ++g_st.doorPush;
            Pulse(h, .2f, 20);
            HLOG("door push hand %d car %08X door %d from ratio %.2f to %.2f", h, car->handle, door, ld.c.ratio[i], lp.want);
          }
          if (lp.shut) {
            if (!g_set.dry) DoorLatch(ctx, base, ld.obj[i], car->ptr);
            ++g_st.doorShut;
            if (h == 1 && g_ht.kind) ++g_ht.shuts;
            Pulse(h, .5f, 35);
            HLOG("door latch shut hand %d car %08X door %d by the push (ratio %.2f)", h, car->handle, door, ld.c.ratio[i]);
          } else {
            DoorDrive(ctx, base, ld.obj[i], lp.want, &d.pushPrimed);
          }
        }
        d.pushing = push;
        if (push) acted |= 1u << h;
      }
    } else {
      d.hoverCar = 0;
      d.hoverDoor = -1;
      d.push = HC::PushMem{};
      d.pushing = false;
    }
    d.claim = HC::ClaimStep(d.claim, hover, squeeze, g_hcl);
    claims |= unsigned(d.claim || d.hold.on) << h;
    d.prevGrip = squeeze;
    d.prevOk = true;
  }
  gta4_vr_hcar_link::g_door_claim_ms.store(now, std::memory_order_relaxed);
  gta4_vr_hcar_link::g_door_claim.store(claims, std::memory_order_release);
  return acted;
}

// debug.gta4.vr_door_probe 1: once a second the live values of the nearest car within 3 m of the player (no change to it).
void DoorProbe(PPCContext& ctx, uint8_t* base, const Vec3& player, int64_t now) {
  static int64_t next = 0;
  if (!g_set.doorProbe || now < next) return;
  next = now + 1000;
  CarCand* c = nullptr;
  float best = 3.f;
  for (unsigned i = 0; i < g_car_n; ++i) {
    if (!g_cars[i].isCar || !g_cars[i].m.ok) continue;
    const float d = HC::BoxDist(HBox(g_cars[i].box), HC::ToLocal(HFrame(g_cars[i].m), A3(player)));
    if (d < best) best = d, c = &g_cars[i];
  }
  if (!c) {
    HLOG("door probe: no car within 3 m (candidates %u)", g_car_n);
    return;
  }
  EnsureDoors(ctx, base, *c);
  const uint32_t ped = L32(base, c->ptr + kVehSeats);
  HLOG("door probe car %08X model %08X %.2f m: lock %u alarm %u driver %08X health %.0f type %u speed %.2f doors %u at %08X", c->handle,
       c->model, best, L32(base, c->ptr + kVehLock), L32(base, c->ptr + kVehAlarm) >> 16, ped, ped ? LF(base, ped + 484) : 0.f,
       L32(base, c->ptr + 4836), c->vel.length(), L32(base, c->ptr + 3964), L32(base, c->ptr + 3960));
  for (int d = 0; d < 4; ++d) {
    const uint32_t obj = DoorObj(base, c->ptr, d);
    if (!obj) continue;
    Vec3 b{};
    const bool bone = BoneLocal(ctx, base, c->ptr, L32(base, obj), &b);
    const HC::DoorGeom& g = c->dg[size_t(d)];
    const HC::V3 hw = HC::ToWorld(HFrame(c->m), HC::HandleAt(g, DoorRatioAt(base, obj)));
    HLOG("door probe door %d comp %u open %.3f closed %.3f flags %08X target %.3f ratio %.3f attached %d | bone %d (%.2f %.2f %.2f) "
         "used %s hinge (%.2f %.2f) len %.2f | handle world %.2f %.2f %.2f",
         d, L32(base, obj), LF(base, obj + 8), LF(base, obj + 12), DoorFlags(base, obj), LF(base, obj + 20), DoorRatioAt(base, obj),
         int(DoorAttached(ctx, base, obj, c->ptr)), bone ? CompBone(base, c->ptr, L32(base, obj)) : -1, b.x, b.y, b.z,
         g.real ? "bone" : "box", g.hinge[0], g.hinge[1], g.len, hw[0], hw[1], hw[2]);
  }
}

// The hand script "door" (debug.gta4.xr_hand_script, quest_hand_inject.h): the right grip's target for its "door_*" phases,
// from the real handle of the nearest front door; the XR layer puts the scripted right controller there.
void DoorScript(PPCContext& ctx, uint8_t* base, const gta4_quest_vr::VrHands& hands, const quest_xr::HeadPose& head, const Vec3& player,
                int64_t now) {
  static char last[48] = {};
  static int64_t t0 = 0;
  static float a0 = 0;
  static uint32_t car = 0;
  static int door = 0;
  char phase[48] = {};
  if (!quest_xr::HandInjectPhase(phase, sizeof phase) || std::strncmp(phase, "door:", 5) != 0) {
    last[0] = 0;
    car = 0;
    return;
  }
  CarCand* c = nullptr;
  float best = 3.f;
  for (unsigned i = 0; i < g_car_n; ++i) {
    if (!g_cars[i].isCar || !g_cars[i].m.ok) continue;
    if (car) {
      if (g_cars[i].handle == car) c = &g_cars[i];
      continue;
    }
    const float d = HC::BoxDist(HBox(g_cars[i].box), HC::ToLocal(HFrame(g_cars[i].m), A3(player)));
    if (d < best) best = d, c = &g_cars[i];
  }
  const bool fresh = std::strcmp(phase, last) != 0;
  if (fresh) {
    std::snprintf(last, sizeof last, "%s", phase);
    t0 = now;
  }
  if (!c) {
    if (fresh) HLOG("door script %s: no car within 3 m of the player (debug.gta4.vr_hcar_test place first)", phase);
    return;
  }
  EnsureDoors(ctx, base, *c);
  const HC::Frame f = HFrame(c->m);
  if (!car) {
    car = c->handle;
    door = HC::ToLocal(f, A3(player))[0] < .5f * (c->box.mn.x + c->box.mx.x) ? 0 : 1;
  }
  const uint32_t obj = DoorObj(base, c->ptr, door);
  const HC::DoorGeom& g = c->dg[size_t(door)];
  const float ratio = obj ? DoorRatioAt(base, obj) : 0.f;
  if (fresh) {
    a0 = HC::RatioRad(g, ratio);
    HLOG("door script %s car %08X door %d ratio %.2f lock %u held %d", phase, car, door, ratio, L32(base, c->ptr + kVehLock),
         int(g_dh[1].hold.on));
  }
  HC::V3 tl{};
  if (!hands.valid[1] || !head.valid || !head.hand_valid[1] || !HC::DoorScriptAt(phase + 5, float(now - t0) * 1e-3f, g, a0, &tl)) return;
  // world -> OpenXR LOCAL through the right grip, known in both: the offset in the grip's axes
  const HC::V3 w = HC::ToWorld(f, tl);
  const auto dot = [&](const float* ax) {
    return (w[0] - hands.pos[1][0]) * ax[0] + (w[1] - hands.pos[1][1]) * ax[1] + (w[2] - hands.pos[1][2]) * ax[2];
  };
  const auto rot = [](const float* q, Vec3 v) {
    const Vec3 u{q[0], q[1], q[2]}, t = R::cross(u, v) * 2.f;
    return v + t * q[3] + R::cross(u, t);
  };
  const Vec3 inHead = rot(head.hand_orientation[1], Vec3(dot(hands.x[1]), dot(hands.y[1]), dot(hands.z[1]))) +
                      Vec3(head.hand_position[1][0], head.hand_position[1][1], head.hand_position[1][2]);
  const Vec3 l = rot(head.orientation, inHead) + Vec3(head.position[0], head.position[1], head.position[2]);
  if (R::finite(l)) quest_xr::HandInjectRightLocal(l.x, l.y, l.z);
}

bool Ragdoll(const uint8_t* base, uint32_t ped) { return L32(base, ped + 1800) == 6u; }  // as gta4_vr_car_rigid.cpp

void QueueKick(uint32_t handle, Vec3 impulse, Vec3 pos, int64_t now, bool object, int hand) {
  if (!(impulse.length() > 0.f)) return;
  auto* slot = &g_kicks[0];
  for (auto& k : g_kicks)
    if (!k.handle) {
      slot = &k;
      break;
    }
  *slot = {handle, impulse, now + 300, 0, pos, false, object, hand};
}

void ApplyForce(PPCContext& ctx, uint8_t* base, bool object, uint32_t handle, Vec3 f) {
  Native(ctx, base, object ? N_APPLY_FORCE_TO_OBJECT : N_APPLY_FORCE_TO_PED,
         {handle, uint32_t(g_set.ftype), Bits(f.x), Bits(f.y), Bits(f.z), Bits(0.f), Bits(0.f), Bits(0.f), 0u, 0u, 0u, 0u});
}

void RunKicks(PPCContext& ctx, uint8_t* base, int64_t now) {
  for (auto& k : g_kicks) {
    if (!k.handle) continue;
    if (k.object) {
      const Pool p = ReadPool(base, kObjPool, 8192);
      const uint32_t i = k.handle >> 8;
      const uint32_t e = p.ok && i < p.count && base[p.flags + i] == (k.handle & 0xFF) ? p.storage + p.size * i : 0;
      const Mat m = e ? EntityMatrix(base, e) : Mat{};
      if (!m.ok) { k = {}; continue; }
      if (!k.applied) {
        ApplyForce(ctx, base, true, k.handle, k.impulse);
        k.applied = true;
        k.startPos = m.p;
        k.measureAt = now + 250;
        ++g_st.kicks;
      } else if (now >= k.measureAt) {
        HLOG("kick obj %08X impulse %.1f N s type %d moved %.3f m in 250 ms", k.handle, k.impulse.length(), g_set.ftype,
             (m.p - k.startPos).length());
        k = {};
      }
      continue;
    }
    const uint32_t ped = gta4_quest_vr::PedPointer(base, k.handle);
    const Mat m = ped ? EntityMatrix(base, ped) : Mat{};
    if (!ped || !m.ok) { k = {}; continue; }
    if (!k.applied) {
      if (Ragdoll(base, ped) && L32(base, ped + 56)) {  // the force needs the ragdoll phInst (sub_825BFC10 reads ped+56)
        ApplyForce(ctx, base, false, k.handle, k.impulse);
        k.applied = true;
        k.startPos = m.p;
        k.measureAt = now + 250;
        ++g_st.kicks;
      } else if (now > k.until) {
        ++g_st.kicksDropped;
        if (g_set.log) HLOG("kick ped %08X dropped: not ragdoll within 300 ms", k.handle);
        k = {};
      }
    } else if (now >= k.measureAt) {
      HLOG("kick ped %08X impulse %.1f N s type %d moved %.3f m in 250 ms ragdoll %d", k.handle, k.impulse.length(),
           g_set.ftype, (m.p - k.startPos).length(), int(Ragdoll(base, ped)));
      k = {};
    }
  }
}

// VR MELEE AI (gta4_vr_melee_attacker_logic.h): the fist's damage through the game's own ped damage entry sub_8226C9A8
// (attacker = the player ped, weapon 0 unarmed, the hit record SET_CHAR_HEALTH builds) - the damage event with the
// player as the source reaches the victim's AI and its last-damage entity becomes the player. The record and the source
// vector live in the hook's scratch (16-aligned, above the callee's stack: r1 = frame base - 256, as BoneWorld).
MA::Refuse EngineDamage(PPCContext& ctx, uint8_t* base, uint32_t attacker, uint32_t victim, float damage, Vec3 pedPos, Vec3 dir,
                        int weapon = 0) {
  const uint32_t vec = Scratch(ctx, 320), rec = Scratch(ctx, 352);
  const MA::Call c = MA::PlanCall(attacker, victim, damage, vec, rec, weapon);
  if (c.why != MA::kCallOk) return c.why;
  const float pp[3] = {pedPos.x, pedPos.y, pedPos.z}, d[3] = {dir.x, dir.y, dir.z};
  float hit[3];
  MA::HitPoint(pp, d, g_mt.chestUp, .2f, hit);
  uint8_t row[16];
  std::memcpy(row, base + MA::kRecordRowConst, 16);
  MA::BuildRecord(base + rec, hit, row);
  const float src[3] = {g_me_pos.x, g_me_pos.y, g_me_pos.z};
  MA::BuildVec(base + vec, src);
  const PPCContext saved = ctx;
  ctx.r1.u32 = FrameBase(ctx) - 256;
  ctx.r3.u64 = c.r3;
  ctx.r4.u64 = c.r4;
  ctx.r5.u64 = c.r5;
  ctx.r6.u64 = 0;
  ctx.r7.u64 = c.r7;
  ctx.r8.u64 = c.r8;
  ctx.r9.u64 = c.r9;
  ctx.r10.u64 = 0;
  ctx.f1.f64 = c.f1;
  ctx.f2.f64 = c.f2;
  sub_8226C9A8(ctx, base);
  ctx = saved;
  return MA::kCallOk;
}
int WantedLevel(PPCContext& ctx, uint8_t* base) {
  const uint32_t id = Native(ctx, base, N_GET_PLAYER_ID);
  const uint32_t index = Native(ctx, base, N_CONVERT_INT_TO_PLAYERINDEX, {id});
  const uint32_t out = Scratch(ctx, 64);
  S32(base, out, 0);
  Native(ctx, base, N_STORE_WANTED_LEVEL, {index, out});
  return int(L32(base, out));
}

// One ped plan through the engine (or the dry log). Returns true if acted.
bool ApplyPedPlan(PPCContext& ctx, uint8_t* base, int hand, PedCand& v, const H::PedPlan& plan, Vec3 dir, float speed,
                  int zone, const char* how, int64_t now) {
  if (plan.kind == H::kPlanNone) return false;
  if (!g_budget.Allow(v.handle, now, g_cfg.victimCooldownMs, g_cfg.actionsPerSec, g_cfg.burst)) {
    ++g_st.refused;
    if (g_set.log >= 2) HLOG("refused %s ped %08X (budget / cool-down)", how, v.handle);
    return false;
  }
  const uint32_t hp = Scratch(ctx, 64);
  S32(base, hp, 0);
  Native(ctx, base, N_GET_CHAR_HEALTH, {v.handle, hp});
  const int before = int(L32(base, hp));
  // VR MELEE AI: a fist's damage goes through the game's damage with the player as the attacker (open hands carry no
  // damage: no attacker); debug.gta4.vr_melee_attacker 0 = the old DAMAGE_CHAR (no attacker)
  int path = -1, byPlayer = -1, wanted0 = -1;
  MA::Refuse refused = MA::kCallOk;
  MA::RagDecision ragWhy = MA::kRagNone;
  MA::ResendWhy rsWhy = MA::kResendNone;
  bool rsNew = false;
  const MA::RagRule rule = MA::RuleFor(g_set.rag, plan.forceRagdoll);
  if (g_set.dry) {
    ++g_st.dry;
  } else {
    if (plan.damage > 0) {
      const uint32_t vp = gta4_quest_vr::PedPointer(base, v.handle);  // the scan's pointer may be frames old
      const bool deadBefore = (Native(ctx, base, N_IS_CHAR_DEAD, {v.handle}) & 0xFF) != 0;
      if (MA::UsePlayerDamage(g_set.attacker, plan.damage, g_me_ptr, vp) && vp == v.ptr) {
        if (deadBefore) {
          ++g_st.dmgDeadSkip;  // a corpse: no second death through the game's damage (ragdoll / kick below as before)
        } else {
          wanted0 = WantedLevel(ctx, base);
          Native(ctx, base, N_CLEAR_CHAR_LAST_DAMAGE_ENTITY, {v.handle});
          refused = EngineDamage(ctx, base, g_me_ptr, vp, float(plan.damage), v.pos, dir,
                                 g_set.weaponType ? plan.weapon : 0);
          if (refused == MA::kCallOk) {
            path = MA::kPathPlayer;
            byPlayer = (Native(ctx, base, N_HAS_CHAR_BEEN_DAMAGED_BY_CHAR, {v.handle, g_me, 0u}) & 0xFF) != 0;
            g_st.byPlayer += byPlayer > 0;
          } else {
            ++g_st.dmgRefused;
          }
        }
      }
      if (path < 0 && !(deadBefore && g_set.attacker == MA::kDamagePlayer)) {
        Native(ctx, base, N_DAMAGE_CHAR, {v.handle, uint32_t(plan.damage), 0u});
        path = MA::kPathScript;
      }
      if (path >= 0) ++g_st.dmgPath[size_t(path)];
    }
    // VR bug 3 round 2: an open hand's scripted NM on a ped the player damaged (its last damage entity, read before the
    // NM) would eat the response to that punch: the resend below brings the event back once the ped is up
    const bool lastByPlayer = plan.damage <= 0 && MA::CanResend(g_set.rag) && g_me &&
                              (Native(ctx, base, N_HAS_CHAR_BEEN_DAMAGED_BY_CHAR, {v.handle, g_me, 0u}) & 0xFF) != 0;
    // VR bug 3: rule 0 = no scripted NM over the game damage (path player); 1 / 2 = the scripted ragdoll (knock-back)
    ragWhy = v.vehicle ? MA::kRagNone : MA::DecideRagdoll(rule, path, plan.ragMaxMs, Ragdoll(base, v.ptr));
    ++g_st.rag[size_t(ragWhy)];
    if (ragWhy == MA::kRagForced)
      Native(ctx, base, N_SWITCH_PED_TO_RAGDOLL, {v.handle, uint32_t(plan.ragMinMs), uint32_t(plan.ragMaxMs), 0u, 1u, 1u, 0u});
    // VR bug 3 round 2 (F3b): the player's damage event again when the ped is up
    rsWhy = MA::NeedResend(rule, g_set.attacker, ragWhy, path, lastByPlayer);
    if (rsWhy != MA::kResendNone) {
      rsNew = g_resends.Arm(now, v.handle, rsWhy);
      if (rsNew) ++g_st.resendArmed[size_t(rsWhy)];
      else ++g_st.resendRearmed;
    }
    const float k = v.vehicle || (path == MA::kPathPlayer && ragWhy == MA::kRagLeftToEngine) ? 0.f : plan.kickNs * g_set.kick;
    if (k > 0.f) QueueKick(v.handle, R::normalized(dir, {0, 0, 0}) * k, v.pos, now, false, hand);
  }
  S32(base, hp, 0);
  Native(ctx, base, N_GET_CHAR_HEALTH, {v.handle, hp});
  const int after = int(L32(base, hp));
  const bool dead = (Native(ctx, base, N_IS_CHAR_DEAD, {v.handle}) & 0xFF) != 0;
  Pulse(hand, dead ? 1.f : plan.hapticAmp, dead ? 90 : plan.hapticMs);  // RDR1 VrMelee.h:1277 (kill 1.0 / 90 ms)
  if (g_set.log) {
    char note[80] = "";
    if (refused != MA::kCallOk) std::snprintf(note, sizeof note, " (game damage refused: %s)", MA::kRefuseNames[refused]);
    else if (g_set.dry) std::snprintf(note, sizeof note, " (DRY)");
    HLOG("hit %s hand %d ped %08X plan %s speed %.2f zone %d reaction %d dmg %d hp %d -> %d dead %d ragdoll %d-%d ms "
         "kick %.0f N s | damage %s attacker %s by-player %d%s | rag %s",
         how, hand, v.handle, H::kPlanNames[plan.kind], speed, zone, plan.reaction, plan.damage, before, after, int(dead),
         plan.ragMinMs, plan.ragMaxMs, plan.kickNs * g_set.kick, path >= 0 ? MA::kPathNames[path] : "none",
         path == MA::kPathPlayer ? "player" : "none", byPlayer, note, MA::kRagNames[ragWhy]);
    // VR bug 3 round 2: one line per hit (a fist, or a scripted NM that arms a resend): route, damage event, resend
    if (plan.damage > 0 || rsWhy != MA::kResendNone)
      HLOG("VR bug 3 hit ped %08X: route %s (%s, hand %d) | damage event %s | by-player %d | rag %s (rule %s) | resend %s%s",
           v.handle, std::strcmp(how, "fist fallback") == 0 ? "PHYS (GAME route fallback: the game missed)"
                     : g_set.melee == MG::kRouteGame && plan.damage > 0 ? "PHYS (GAME route: no game attack owned this strike)"
                                                                         : "PHYS",
           how, hand,
           path == MA::kPathPlayer ? "SENT attacker player (engine damage sub_8226C9A8)"
           : path == MA::kPathScript ? "NONE (DAMAGE_CHAR, no attacker)"
                                     : "none (open hand: no damage)",
           byPlayer, MA::kRagNames[ragWhy], MA::kRagRuleNames[rule],
           rsWhy == MA::kResendNone ? "no" : rsNew ? "ARMED: " : "RE-ARMED: ",
           rsWhy == MA::kResendNone ? "" : MA::kResendWhyNames[rsWhy]);
  }
  if (path == MA::kPathPlayer) {
    g_probes.Schedule(now, v.handle, MA::kPathPlayer, wanted0, after);
    if (g_set.log && g_me) g_counter = {v.handle, g_me, now, now,
        (Native(ctx, base, N_HAS_CHAR_BEEN_DAMAGED_BY_CHAR, {g_me, v.handle, 0u}) & 0xFF) != 0};
  }
  return true;
}

// ---- the scan: peds / vehicles / objects near the free hands (positions only; natives only for the few kept) ----
void Scan(PPCContext& ctx, uint8_t* base, const Vec3 tips[2], unsigned freeMask, uint32_t playerHandle, uint32_t playerVeh,
          const Vec3& playerPos, bool weapon) {
  const double t0 = ThreadCpuUs();
  ++g_st.scans;
  // peds
  {
    std::array<PedCand, kMaxPeds> next{};
    unsigned nn = 0;
    const Pool p = ReadPool(base, kPedPool, 4096);
    g_st.poolPeds = p.ok ? p.count : 0;
    if (p.ok && (g_set.parts & 1)) {
      std::array<Vec3, 256> pos{};
      std::array<bool, 256> ok{};
      std::array<uint32_t, 256> idx{};
      unsigned n = 0;
      for (uint32_t i = 0; i < p.count && n < pos.size(); ++i) {
        const uint8_t fl = base[p.flags + i];
        if (fl & 0x80) continue;
        const uint32_t e = p.storage + p.size * i;
        const uint32_t handle = (i << 8) | fl;
        if (handle == playerHandle) continue;
        const Mat m = EntityMatrix(base, e);
        if (!m.ok) continue;
        pos[n] = m.p;
        ok[n] = true;
        idx[n++] = i;
      }
      g_st.pedsSeen += n;
      std::array<H::Near, kMaxPeds> near{};
      const unsigned k = H::SelectNear(pos.data(), ok.data(), n, tips, freeMask, g_cfg.reach, g_cfg.maxCandidates, near.data());
      for (unsigned j = 0; j < k && nn < kMaxPeds; ++j) {
        const uint32_t i = idx[near[j].index];
        const uint32_t handle = (i << 8) | base[p.flags + i];
        const bool dead = (Native(ctx, base, N_IS_CHAR_DEAD, {handle}) & 0xFF) != 0;
        if (dead && !weapon) continue;
        // a script's ped (mission enemies too): only the held weapon hits it, the empty hands leave it alone
        const bool mission = (Native(ctx, base, N_IS_PED_A_MISSION_PED, {handle}) & 0xFF) != 0;
        if (mission && !weapon) continue;
        PedCand c{};
        c.dead = dead;
        c.mission = mission;
        c.handle = handle;
        c.ptr = p.storage + p.size * i;
        if (Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {handle}) & 0xFF) {
          c.vehicle = gta4_vr_carshadow::OccupiedVehicle(L32(base, c.ptr + 572), L32(base, c.ptr + 2688));
          if (!c.vehicle) continue;
        }
        c.pos = pos[near[j].index];
        for (unsigned o = 0; o < g_ped_n; ++o)
          if (g_peds[o].handle == handle) {  // keep the edge state and the previous position
            c.inside = g_peds[o].inside;
            c.pos = g_peds[o].pos;  // Bodies() moves it on (the velocity spans one tick)
            c.havePrev = g_peds[o].havePrev;
          }
        next[nn++] = c;
      }
    }
    g_peds = next;
    g_ped_n = nn;
  }
  // vehicles (glass; HCAR: hulls, openings, push, doors)
  {
    const std::array<CarCand, kMaxCars> old = g_cars;  // HCAR: per-car state carried over by handle
    const unsigned oldN = g_car_n;
    g_car_n = 0;
    const Pool p = ReadPool(base, kVehPool, 4096);
    g_st.poolCars = p.ok ? p.count : 0;
    if (p.ok && ((g_set.parts & 2) || g_set.stop || g_set.push || g_set.doors)) {
      struct C { uint32_t i; float d; };
      std::array<C, 16> near{};
      unsigned nn = 0;
      for (uint32_t i = 0; i < p.count; ++i) {
        const uint8_t fl = base[p.flags + i];
        if (fl & 0x80) continue;
        const uint32_t e = p.storage + p.size * i;
        if (e == playerVeh) continue;
        const Mat m = EntityMatrix(base, e);
        if (!m.ok) continue;
        float d = 1e9f;
        for (int h = 0; h < 2; ++h)
          if (freeMask >> h & 1u) d = std::min(d, (m.p - tips[h]).length());
        if (!(d <= g_cfg.carReach + (weapon ? 1.5f : 0.f))) continue;
        ++g_st.carsSeen;
        if (nn < near.size()) near[nn++] = {i, d};
      }
      std::sort(near.begin(), near.begin() + nn, [](const C& a, const C& b) { return a.d < b.d; });
      for (unsigned j = 0; j < nn && g_car_n < kMaxCars; ++j) {
        const uint32_t i = near[j].i;
        const uint32_t handle = (i << 8) | base[p.flags + i];
        if (Native(ctx, base, N_IS_CAR_DEAD, {handle}) & 0xFF) continue;
        CarCand c{};
        c.handle = handle;
        c.ptr = p.storage + p.size * i;
        const uint32_t out = Scratch(ctx, 64);
        S32(base, out, 0);
        Native(ctx, base, N_GET_CAR_MODEL, {handle, out});
        c.model = L32(base, out);
        c.boxOk = c.model && ModelBox(ctx, base, c.model, &c.box) && c.box.Valid();
        c.m = EntityMatrix(base, c.ptr);
        if (!(c.boxOk && c.m.ok)) continue;
        // HCAR: the state of the same car from the last scan, the hull (cars only) and its openings now
        for (unsigned o = 0; o < oldN; ++o)
          if (old[o].handle == handle && old[o].ptr == c.ptr) {
            c.prevPos = old[o].prevPos;
            c.prevPosOk = old[o].prevPosOk;
            c.vel = old[o].vel;
            c.contact = old[o].contact;
            c.dentAfter = old[o].dentAfter;
            c.pushSince = old[o].pushSince;
            c.pushLast = old[o].pushLast;
            c.pushStartPos = old[o].pushStartPos;
            c.pushNs = old[o].pushNs;
            c.pushTicks = old[o].pushTicks;
            c.pushEdges = old[o].pushEdges;
            c.dg = old[o].dg;
            c.dgOk = old[o].dgOk;
          }
        c.isCar = ModelIsCar(ctx, base, c.model);
        if (c.isCar) {
          c.hull = HC::MakeHull(HBox(c.box), g_hcl);
          c.open.twoDoor = DoorObj(base, c.ptr, 0) && !DoorObj(base, c.ptr, 2) && !DoorObj(base, c.ptr, 3);
          for (int d = 0; d < 4; ++d) {
            c.ratio[size_t(d)] = DoorRatio(base, c.ptr, d);
            c.open.doorOpen[size_t(d)] = DoorObj(base, c.ptr, d) && c.ratio[size_t(d)] > g_hcl.doorOpenRatio;
            c.open.windowOpen[size_t(d)] = (Native(ctx, base, N_IS_VEH_WINDOW_INTACT, {handle, uint32_t(d)}) & 0xFF) == 0;
          }
        }
        g_cars[g_car_n++] = c;
      }
    }
  }
  // objects (props)
  {
    g_obj_n = 0;
    const Pool p = ReadPool(base, kObjPool, 8192);
    g_st.poolObjs = p.ok ? p.count : 0;
    const uint32_t me = gta4_quest_vr::PedPointer(base, playerHandle);
    const uint32_t held = me ? L32(base, me + gta4_vr_wfollow::kPedWeaponObject) : 0;  // the weapon in the hand is no prop
    if (p.ok && (g_set.parts & 4)) {
      struct C { uint32_t i; float d; };
      std::array<C, 32> near{};
      unsigned nn = 0;
      for (uint32_t i = 0; i < p.count; ++i) {
        const uint8_t fl = base[p.flags + i];
        if (fl & 0x80) continue;
        const uint32_t e = p.storage + p.size * i;
        if (e == held) continue;
        bool pedHeld = false;  // nor is the one in the hand of a ped near by
        for (unsigned o = 0; o < g_ped_n && !pedHeld; ++o) pedHeld = L32(base, g_peds[o].ptr + gta4_vr_wfollow::kPedWeaponObject) == e;
        if (pedHeld) continue;
        const uint32_t ma = L32(base, e + 32);
        if (!ma) continue;
        const Vec3 pos = LV(base, ma + 48);
        if (!R::finite(pos) || (pos - playerPos).length() > g_cfg.propReach + 1.2f) continue;  // cheap pre-cut
        float d = 1e9f;
        for (int h = 0; h < 2; ++h)
          if (freeMask >> h & 1u) d = std::min(d, (pos - tips[h]).length());
        if (!(d <= g_cfg.propReach + .5f)) continue;
        ++g_st.objsSeen;
        if (nn < near.size()) near[nn++] = {i, d};
      }
      std::sort(near.begin(), near.begin() + nn, [](const C& a, const C& b) { return a.d < b.d; });
      for (unsigned j = 0; j < nn && g_obj_n < kMaxObjs; ++j) {
        const uint32_t i = near[j].i;
        const uint32_t handle = (i << 8) | base[p.flags + i];
        if (!(Native(ctx, base, N_DOES_OBJECT_HAVE_PHYSICS, {handle}) & 0xFF)) continue;
        ObjCand c{};
        c.handle = handle;
        c.ptr = p.storage + p.size * i;
        const uint32_t out = Scratch(ctx, 64);
        S32(base, out, 0);
        Native(ctx, base, N_GET_OBJECT_MASS, {handle, out});
        c.mass = LF(base, out);
        if (!(c.mass > 0.f) || c.mass > g_cfg.propMaxKg) continue;
        S32(base, out, 0);
        Native(ctx, base, N_GET_OBJECT_MODEL, {handle, out});
        c.model = L32(base, out);
        if (!c.model || !ModelBox(ctx, base, c.model, &c.box)) continue;
        c.m = EntityMatrix(base, c.ptr);
        if (c.m.ok) g_objs[g_obj_n++] = c;
      }
    }
  }
  g_st.scanUs += ThreadCpuUs() - t0;
}

// The candidates' bodies this tick (RDR1 nearBodies: up to bodyMax within bodyRange of a palm).
void Bodies(PPCContext& ctx, uint8_t* base, const Vec3 tips[2], unsigned freeMask, float dtS) {
  unsigned built = 0;
  for (unsigned i = 0; i < g_ped_n; ++i) {
    PedCand& c = g_peds[i];
    c.body = false;
    if (gta4_quest_vr::PedPointer(base, c.handle) != c.ptr) continue;  // despawned
    if (c.vehicle != gta4_vr_carshadow::OccupiedVehicle(L32(base, c.ptr + 572), L32(base, c.ptr + 2688))) continue;
    const Mat m = EntityMatrix(base, c.ptr);
    if (!m.ok) continue;
    c.prevPos = c.havePrev ? c.pos : m.p;
    c.pos = m.p;
    c.vel = c.havePrev && dtS > 1e-3f ? (c.pos - c.prevPos) / dtS : Vec3{};
    if (c.vel.length() > 15.f) c.vel = {};
    c.havePrev = true;
    c.right = m.r;
    if (built >= g_cfg.bodyMax + (g_wh.hand >= 0 ? 2u : 0u)) continue;
    float d = 1e9f;
    for (int h = 0; h < 2; ++h)
      if (freeMask >> h & 1u) d = std::min(d, (c.pos - tips[h]).length());
    if (!(d <= g_cfg.bodyRange)) continue;
    H::PedBones b{};
    b.root = m.p;
    b.rootOk = true;
    b.headOk = BoneWorld(ctx, base, c.ptr, 1205, &b.head);
    b.neckOk = BoneWorld(ctx, base, c.ptr, 1204, &b.neck);
    static constexpr uint32_t spine[4] = {1202, 1203, 13984, 13985};
    for (int s = 0; s < 4; ++s) b.spineOk[size_t(s)] = BoneWorld(ctx, base, c.ptr, spine[s], &b.spine[size_t(s)]);
    static constexpr uint32_t arm[2][4] = {{1216, 1217, 1218, 1219}, {1223, 1224, 1225, 1232}};
    for (int a = 0; a < 2; ++a)
      for (int k = 0; k < 4; ++k) b.armOk[size_t(a)][size_t(k)] = BoneWorld(ctx, base, c.ptr, arm[a][k], &b.arm[size_t(a)][size_t(k)]);
    // a bone more than 3 m from the root is not this ped's (stale / wrong skeleton): dropped
    const auto near = [&](bool& ok, Vec3 v) { if (ok && (v - m.p).length() > 3.f) ok = false; };
    near(b.headOk, b.head);
    near(b.neckOk, b.neck);
    for (int s = 0; s < 4; ++s) near(b.spineOk[size_t(s)], b.spine[size_t(s)]);
    for (int a = 0; a < 2; ++a)
      for (int k = 0; k < 4; ++k) near(b.armOk[size_t(a)][size_t(k)], b.arm[size_t(a)][size_t(k)]);
    c.body = H::BuildPedBody(b, c.b) > 0;
    if (c.body) {
      ++built;
      ++g_st.bodies;
    }
  }
}

// The drawn weapon's shaft in the grip frame: its model box (longest side) through the weapon object's matrix, taken while
// the hand and the player stand still.
void LearnShaft(PPCContext& ctx, uint8_t* base, uint32_t ped, int type, const MW::Frame& local, const MW::Frame& world,
                const Vec3& player, int64_t now) {
  const size_t k = size_t(type);
  const bool still = (local.p - g_wh.prevGripL).length() < .006f && (player - g_wh.prevPlayer).length() < .006f;
  g_wh.prevGripL = local.p;
  g_wh.prevPlayer = player;
  const auto ptr = [](uint32_t p) { return p != 0 && p < 0xF0000000u; };
  const uint32_t obj = L32(base, ped + gta4_vr_wfollow::kPedWeaponObject);
  if (!ptr(obj) || L32(base, obj + gta4_vr_wfollow::kObjOwner) != ped) return;
  const uint32_t weapon = L32(base, obj + gta4_vr_wfollow::kObjModel);  // its CWeapon, +20 the weapon id
  if (!ptr(weapon) || int(L32(base, weapon + 20)) != type) return;
  const Mat m = EntityMatrix(base, obj);
  if (!m.ok) return;
  if (!g_wh.boxOk[k]) {
    if (now < g_wh.nextBox) return;
    g_wh.nextBox = now + 1000;
    const uint32_t out = Scratch(ctx, 64);
    S32(base, out, 0);
    Native(ctx, base, N_GET_WEAPONTYPE_MODEL, {uint32_t(type), out});
    const uint32_t model = L32(base, out);
    if (!model) return;
    const uint32_t a = Scratch(ctx, 0), b = Scratch(ctx, 16);
    std::memset(base + a, 0, 32);
    Native(ctx, base, N_GET_MODEL_DIMENSIONS, {model, a, b});
    const H::Box box{NativeVecOut(ctx, base, 0), NativeVecOut(ctx, base, 1)};
    g_wh.boxOk[k] = MW::ShaftOfBox(box.mn, box.mx, {}).ok;
    g_wh.box[k] = box;
    HLOG("weapon box %s model %08X min %.3f %.3f %.3f max %.3f %.3f %.3f%s", MW::Name(type), model, box.mn.x, box.mn.y,
         box.mn.z, box.mx.x, box.mx.y, box.mx.z, g_wh.boxOk[k] ? "" : " (refused)");
    if (!g_wh.boxOk[k]) return;
  }
  const MW::Shaft s = MW::ShaftOfBox(g_wh.box[k].mn, g_wh.box[k].mx, H::ToLocal(world.p, m.r, m.f, m.u, m.p));
  const auto toGrip = [&](Vec3 l) { return MW::In(world, m.p + m.r * l.x + m.f * l.y + m.u * l.z); };
  MW::Shaft g{toGrip(s.base), toGrip(s.tip), s.ok};
  if (g_wh.learn[size_t(g_wh.hand == 0 ? 0 : 1)][k].Feed(g, still)) {
    g_wh.body.Reset();  // the new segment is no swing
    HLOG("weapon body %s hand %d measured: grip frame base %.3f %.3f %.3f tip %.3f %.3f %.3f length %.2f m", MW::Name(type), g_wh.hand, g.base.x,
         g.base.y, g.base.z, g.tip.x, g.tip.y, g.tip.z, g.Length());
  }
}

// ---- the synthetic test ----
bool TestTarget(PPCContext& ctx, uint8_t* base, const Vec3& playerPos, Test& t) {
  if (t.kind == 1 || t.kind == 2 || t.kind == 5) {
    const Pool p = ReadPool(base, kPedPool, 4096);
    float best = 6.f;
    uint32_t bi = 0, bp = 0;
    const uint32_t me = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
    for (uint32_t i = 0; p.ok && i < p.count; ++i) {
      const uint8_t fl = base[p.flags + i];
      if (fl & 0x80) continue;
      const uint32_t h = (i << 8) | fl;
      if (h == me) continue;
      const uint32_t e = p.storage + p.size * i;
      const Mat m = EntityMatrix(base, e);
      if (!m.ok) continue;
      const float d = (m.p - playerPos).length();
      if (d < best && !(Native(ctx, base, N_IS_CHAR_DEAD, {h}) & 0xFF) && !(Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {h}) & 0xFF)) {
        best = d;
        bi = h;
        bp = e;
      }
    }
    if (!bi) return false;
    Vec3 aim{};
    t.targetBone = t.kind == 2 ? 1205u : 13985u;
    if (!BoneWorld(ctx, base, bp, t.targetBone, &aim)) {
      t.targetBone = 1203u;
      if (!BoneWorld(ctx, base, bp, 1203u, &aim)) {
        t.targetBone = 0;
        aim = EntityMatrix(base, bp).p + Vec3(0, 0, .3f);
      }
    }
    Vec3 d = aim - playerPos;
    d.z = 0;
    t.dir = R::normalized(d, {1, 0, 0});
    if (t.kind == 2) {  // a slap comes from the side of the face
      const Vec3 side = R::normalized(R::cross(Vec3(0, 0, 1), t.dir), {1, 0, 0});
      t.dir = R::normalized(t.dir * .5f + side * .87f, t.dir);
    }
    t.target = aim;
    t.targetHandle = bi;
    return true;
  }
  if (t.kind == 3 || t.kind == 6) {
    if (!g_car_n) return false;
    unsigned ci = 0;  // the spawned car first (run 2: the nearest car may be the docks car)
    for (unsigned i = 0; i < g_car_n; ++i)
      if (g_spawn.car && g_cars[i].handle == g_spawn.car) ci = i;
    const CarCand& c = g_cars[ci];
    Vec3 l = H::WindowPoint(c.box, 0, g_cfg);
    if (t.kind == 6) l.z = c.box.mn.z + .4f * (c.box.mx.z - c.box.mn.z);  // the door below the window
    // left side of the car (window 0 front left): from outside (-x) inward (+x)
    const Vec3 w = c.m.p + c.m.r * l.x + c.m.f * l.y + c.m.u * l.z;
    t.dir = R::normalized(c.m.r, {1, 0, 0});
    t.target = w;
    t.targetHandle = c.handle;
    return true;
  }
  if (t.kind == 4) {
    if (!g_obj_n) return false;
    unsigned oi = 0;
    for (unsigned i = 0; i < g_obj_n; ++i)
      if (g_spawn.obj && g_objs[i].handle == g_spawn.obj) oi = i;
    const ObjCand& o = g_objs[oi];
    const Vec3 mid = (o.box.mn + o.box.mx) * .5f;
    t.target = o.m.p + o.m.r * mid.x + o.m.f * mid.y + o.m.u * mid.z;
    Vec3 d = t.target - playerPos;
    d.z = 0;
    t.dir = R::normalized(d, {1, 0, 0});
    t.targetHandle = o.handle;
    return true;
  }
  return false;
}

// ---- unattended test spawns (debug.gta4.vr_hands_spawn ped|car|obj[:n]; a new value spawns again) ----
// The map ground under (x, y) from just above z (GET_GROUND_Z_FOR_3D_COORD). The spot probes start 3 m above the
// player's ground: a probe from inside a 2.6 m container would find the ground under it and pass the level check.
bool GroundZ(PPCContext& ctx, uint8_t* base, float x, float y, float zFrom, float* z) {
  const uint32_t out = Scratch(ctx, 200);
  S32(base, out, Bits(-1e4f));
  const bool ok = (Native(ctx, base, N_GET_GROUND_Z_FOR_3D_COORD, {Bits(x), Bits(y), Bits(zFrom), out}) & 0xFF) != 0;
  *z = LF(base, out);
  return ok && std::isfinite(*z) && *z > -1e3f;
}
// Centres of the live entities of a pool within radius of c (positions only), the player's handle skipped.
unsigned PoolNear(const uint8_t* base, uint32_t global, uint32_t maxCount, Vec3 c, float radius, uint32_t skip, Vec3* out,
                  unsigned cap) {
  const Pool p = ReadPool(base, global, maxCount);
  unsigned n = 0;
  for (uint32_t i = 0; p.ok && i < p.count && n < cap; ++i) {
    const uint8_t fl = base[p.flags + i];
    if (fl & 0x80) continue;
    if (((i << 8) | fl) == skip) continue;
    const Mat m = EntityMatrix(base, p.storage + p.size * i);
    if (m.ok && (m.p - c).length() <= radius) out[n++] = m.p;
  }
  return n;
}
struct SpawnScene {
  std::array<Vec3, 48> cars{}, peds{};
  unsigned nCars = 0, nPeds = 0;
  float ground = 0;
  bool groundOk = false;
};
SpawnScene ReadScene(PPCContext& ctx, uint8_t* base, Vec3 p, uint32_t me) {
  SpawnScene s;
  s.nCars = PoolNear(base, kVehPool, 4096, p, 14.f, 0u, s.cars.data(), unsigned(s.cars.size()));
  s.nPeds = PoolNear(base, kPedPool, 4096, p, 10.f, me, s.peds.data(), unsigned(s.peds.size()));
  // the player's own ground: from 0.5 m above his root (the root is about the pelvis)
  s.groundOk = GroundZ(ctx, base, p.x, p.y, p.z + .5f, &s.ground) && s.ground <= p.z + .2f && s.ground >= p.z - 2.5f;
  return s;
}

void SpawnCar(PPCContext& ctx, uint8_t* base, const gta4_quest_vr::Anchor& a, uint32_t me) {
  const Vec3 f{a.f[0], a.f[1], a.f[2]}, p{a.p[0], a.p[1], a.p[2]};
  H::Box box{};
  if (!ModelBox(ctx, base, g_spawn.model, &box) || !box.Valid()) {
    HLOG("spawn car: model %08X has no box - not spawned", g_spawn.model);
    return;
  }
  const SpawnScene sc = ReadScene(ctx, base, p, me);
  if (!sc.groundOk) {
    HLOG("spawn car: no ground under the player at %.1f %.1f %.1f - not spawned", p.x, p.y, p.z);
    return;
  }
  const float halfW = .5f * (box.mx.x - box.mn.x), halfL = .5f * (box.mx.y - box.mn.y);
  const H::Spot spot = H::PickCarSpot(p, f, sc.ground, halfW, halfL, sc.cars.data(), sc.nCars, sc.peds.data(), sc.nPeds,
                                      [&](float x, float y, float* z) { return GroundZ(ctx, base, x, y, sc.ground + 3.f, z); });
  if (!spot.ok) {
    HLOG("spawn car: no clear spot (cars %u peds %u near; refused car %u ped %u ground %u) - not spawned", sc.nCars, sc.nPeds,
         spot.fails[H::kSpotCar], spot.fails[H::kSpotPed], spot.fails[H::kSpotGround]);
    return;
  }
  // the model box bottom on the ground (+10 cm), then the game's own settle
  const Vec3 at{spot.at.x, spot.at.y, spot.at.z - box.mn.z + .1f};
  const uint32_t out = Scratch(ctx, 96);
  S32(base, out, 0);
  Native(ctx, base, N_CREATE_CAR, {g_spawn.model, Bits(at.x), Bits(at.y), Bits(at.z), out, 1u});
  const uint32_t car = L32(base, out);
  float rightDot = -2.f;
  if (car) {
    Native(ctx, base, N_SET_CAR_HEADING, {car, Bits(spot.headingDeg)});
    Native(ctx, base, N_SET_CAR_ON_GROUND_PROPERLY, {car});
    const Pool vp = ReadPool(base, kVehPool, 4096);
    const uint32_t i = car >> 8;
    if (vp.ok && i < vp.count && base[vp.flags + i] == (car & 0xFF)) {
      const Mat m = EntityMatrix(base, vp.storage + vp.size * i);
      const Vec3 u = H::DirFromForward(f, H::kSpotDirs[size_t(spot.dir)]);
      if (m.ok) rightDot = R::dot(R::normalized(Vec3(m.r.x, m.r.y, 0.f), {0, 0, 0}), u);
    }
  }
  HLOG("spawn car model %08X at %.1f %.1f %.1f dir %.0f deg heading %.0f (right.away %.2f; cars %u peds %u near, refused "
       "car %u ped %u ground %u, player ground %.2f) -> %08X",
       g_spawn.model, at.x, at.y, at.z, H::kSpotDirs[size_t(spot.dir)], spot.headingDeg, rightDot, sc.nCars, sc.nPeds,
       spot.fails[H::kSpotCar], spot.fails[H::kSpotPed], spot.fails[H::kSpotGround], sc.ground, car);
  g_spawn.car = car;
  if (car) Native(ctx, base, N_MARK_CAR_AS_NO_LONGER_NEEDED, {out});
}

void SpawnObj(PPCContext& ctx, uint8_t* base, const gta4_quest_vr::Anchor& a, uint32_t me) {
  const Vec3 f{a.f[0], a.f[1], a.f[2]}, p{a.p[0], a.p[1], a.p[2]};
  const SpawnScene sc = ReadScene(ctx, base, p, me);
  if (!sc.groundOk) {
    HLOG("spawn obj: no ground under the player at %.1f %.1f %.1f - not spawned", p.x, p.y, p.z);
    return;
  }
  const H::Spot spot = H::PickObjSpot(p, f, sc.ground, sc.cars.data(), sc.nCars, sc.peds.data(), sc.nPeds,
                                      [&](float x, float y, float* z) { return GroundZ(ctx, base, x, y, sc.ground + 3.f, z); });
  if (!spot.ok) {
    HLOG("spawn obj: no clear spot (refused car %u ped %u ground %u) - not spawned", spot.fails[H::kSpotCar],
         spot.fails[H::kSpotPed], spot.fails[H::kSpotGround]);
    return;
  }
  const Vec3 at{spot.at.x, spot.at.y, spot.at.z + .05f};
  const uint32_t out = Scratch(ctx, 96);
  S32(base, out, 0);
  Native(ctx, base, N_CREATE_OBJECT, {g_spawn.model, Bits(at.x), Bits(at.y), Bits(at.z), out, 1u});
  const uint32_t obj = L32(base, out);
  int physics = -1;
  float mass = -1.f;
  if (obj) {
    Native(ctx, base, N_SET_OBJECT_DYNAMIC, {obj, 1u});
    physics = int(Native(ctx, base, N_DOES_OBJECT_HAVE_PHYSICS, {obj}) & 0xFF);
    const uint32_t m = Scratch(ctx, 64);
    S32(base, m, 0);
    Native(ctx, base, N_GET_OBJECT_MASS, {obj, m});
    mass = LF(base, m);
  }
  HLOG("spawn obj %s model %08X at %.1f %.1f %.2f (player ground %.2f) -> %08X physics %d mass %.1f kg",
       kObjModels[g_spawn.objModel], g_spawn.model, at.x, at.y, at.z, sc.ground, obj, physics, mass);
  g_spawn.obj = obj;
  if (obj) Native(ctx, base, N_MARK_OBJECT_AS_NO_LONGER_NEEDED, {out});
}

// Requests the object model kObjModels[g_spawn.objModel] (the next one if not in the image). False = none left.
bool RequestObjModel(PPCContext& ctx, uint8_t* base) {
  const uint32_t str = Scratch(ctx, 128);
  for (; g_spawn.objModel < std::size(kObjModels); ++g_spawn.objModel) {
    const char* name = kObjModels[g_spawn.objModel];
    std::memset(base + str, 0, 32);
    std::memcpy(base + str, name, std::strlen(name));
    g_spawn.model = Native(ctx, base, N_GET_HASH_KEY, {str});
    if (g_spawn.model && (Native(ctx, base, N_IS_MODEL_IN_CDIMAGE, {g_spawn.model}) & 0xFF)) {
      Native(ctx, base, N_REQUEST_MODEL, {g_spawn.model});
      HLOG("spawn obj: requested %s model %08X", name, g_spawn.model);
      return true;
    }
    HLOG("spawn obj: %s (%08X) not in the image", name, g_spawn.model);
  }
  g_spawn.model = 0;
  return false;
}

void Spawner(PPCContext& ctx, uint8_t* base, const gta4_quest_vr::Anchor& a, uint32_t me, int64_t now) {
  if (g_set.spawn == g_spawn.last) {
    if ((g_spawn.kind == 2 || g_spawn.kind == 3) && g_spawn.model) {
      if (now >= g_spawn.until) {
        HLOG("spawn %s: model %08X not loaded in 8 s - not spawned", g_spawn.kind == 2 ? "car" : "obj", g_spawn.model);
        g_spawn.model = 0;
      } else if (Native(ctx, base, N_HAS_MODEL_LOADED, {g_spawn.model}) & 0xFF) {
        if (g_spawn.kind == 2) SpawnCar(ctx, base, a, me);
        else SpawnObj(ctx, base, a, me);
        g_spawn.model = 0;
      }
    }
    return;
  }
  g_spawn.last = g_set.spawn;
  g_spawn.model = 0;
  const std::string k = g_set.spawn.substr(0, g_set.spawn.find(':'));
  const Vec3 f{a.f[0], a.f[1], a.f[2]}, p{a.p[0], a.p[1], a.p[2]};
  if (k == "ped" || k == "mped") {
    const Vec3 at = p + f * 1.2f;
    const uint32_t out = Scratch(ctx, 96);
    S32(base, out, 0);
    Native(ctx, base, N_CREATE_RANDOM_CHAR, {Bits(at.x), Bits(at.y), Bits(at.z), out});
    const uint32_t ped = L32(base, out);
    HLOG("spawn %s at %.1f %.1f %.1f -> %08X mission %d", k.c_str(), at.x, at.y, at.z, ped,
         ped ? int(Native(ctx, base, N_IS_PED_A_MISSION_PED, {ped}) & 0xFF) : -1);
    if (ped && k == "ped") Native(ctx, base, N_MARK_CHAR_AS_NO_LONGER_NEEDED, {out});
  } else if (k == "car") {
    const uint32_t str = Scratch(ctx, 128);
    std::memcpy(base + str, "admiral", 8);
    g_spawn.model = Native(ctx, base, N_GET_HASH_KEY, {str});
    g_spawn.kind = 2;
    g_spawn.until = now + 8000;
    g_spawn.car = 0;
    Native(ctx, base, N_REQUEST_MODEL, {g_spawn.model});
    HLOG("spawn car: requested model %08X", g_spawn.model);
  } else if (k == "away") {
    // test-only: move the player to a clear open spot (H::PickAwaySpot) before the car / prop tests
    const SpawnScene sc = ReadScene(ctx, base, p, me);
    if (!sc.groundOk) {
      HLOG("spawn away: no ground under the player at %.1f %.1f %.1f - not moved", p.x, p.y, p.z);
      return;
    }
    std::array<Vec3, 64> cars{};
    const unsigned nc = PoolNear(base, kVehPool, 4096, p, 40.f, 0u, cars.data(), unsigned(cars.size()));
    std::array<Vec3, 64> peds{};
    const unsigned np = PoolNear(base, kPedPool, 4096, p, 30.f, me, peds.data(), unsigned(peds.size()));
    const H::AwaySpot w = H::PickAwaySpot(p, f, sc.ground, cars.data(), nc, peds.data(), np,
                                          [&](float x, float y, float zFrom, float* z) { return GroundZ(ctx, base, x, y, zFrom, z); });
    if (!w.ok) {
      HLOG("spawn away: no clear spot (cars %u peds %u within 40 / 30 m; refused car %u ped %u sky %u ring %u) - not moved", nc,
           np, w.fails[H::kAwayCar], w.fails[H::kAwayPed], w.fails[H::kAwaySky], w.fails[H::kAwayRing]);
      return;
    }
    Native(ctx, base, N_SET_CHAR_COORDINATES, {me, Bits(w.at.x), Bits(w.at.y), Bits(w.at.z)});
    gta4_quest_vr::Anchor after{};
    const uint32_t mePtr = gta4_quest_vr::PedPointer(base, me);
    const bool ok = mePtr && gta4_quest_vr::PlayerAnchor(base, mePtr, &after);
    HLOG("spawn away: player %.1f %.1f %.1f -> %.1f %.1f ground %.2f (dir %.0f deg, %.0f m; cars %u peds %u near; refused car %u "
         "ped %u sky %u ring %u) now %.1f %.1f %.1f",
         p.x, p.y, p.z, w.at.x, w.at.y, w.at.z, H::kSpotDirs[size_t(w.dir)], H::kAwayDist[size_t(w.dist)], nc, np,
         w.fails[H::kAwayCar], w.fails[H::kAwayPed], w.fails[H::kAwaySky], w.fails[H::kAwayRing], ok ? after.p[0] : 0.f,
         ok ? after.p[1] : 0.f, ok ? after.p[2] : 0.f);
  } else if (k == "obj") {
    g_spawn.kind = 3;
    g_spawn.objModel = 0;
    g_spawn.until = now + 8000;
    g_spawn.obj = 0;
    if (!RequestObjModel(ctx, base)) HLOG("spawn obj: no prop model in the image - not spawned");
  }
}

// ---- HCAR: the scene for the IK (published once per hands tick; ClipIkHands reads it on the skeleton thread) ----
void HcarPublish(int64_t now) {
  std::lock_guard<std::mutex> lock(g_pub.mu);
  HC::Scene& sc = g_pub.scene;
  sc = HC::Scene{};
  sc.stopCars = g_set.stop >= 1;
  sc.stopPeds = g_set.stop >= 2;
  if (g_set.stop >= 1)
    for (unsigned i = 0; i < g_car_n && sc.nCars < HC::kMaxCars; ++i) {
      const CarCand& c = g_cars[i];
      if (!c.isCar || !c.hull.ok || !c.m.ok) continue;
      sc.cars[sc.nCars] = {c.handle, HBox(c.box), c.hull, HFrame(c.m), c.open};
      g_pub.ptr[sc.nCars] = c.ptr;
      ++sc.nCars;
    }
  if (g_set.stop >= 2)  // RDR1 VBodies: up to vbodyMax bodies of the peds the hands module built this tick
    for (unsigned i = 0; i < g_ped_n && sc.peds.count < HC::hp::vbodyMax; ++i) {
      const PedCand& p = g_peds[i];
      if (!p.body || !p.b.count || p.WeaponOnly()) continue;
      HC::hp::VBody vb{};
      vb.actor = p.handle;
      vb.vel = A3(p.vel);
      const unsigned n = std::min<unsigned>(p.b.count, unsigned(HC::hp::vbodyCaps));
      for (unsigned k = 0; k < n; ++k) {
        const R::Capsule& cp = p.b.capsules[k];
        vb.c[k] = {A3(cp.a), A3(cp.b), cp.radius, uint8_t(cp.zone), cp.kind};
      }
      vb.count = uint8_t(n);
      HC::hp::finishBody(vb);
      if (vb.count) sc.peds.b[sc.peds.count++] = vb;
    }
  for (int h = 0; h < 2; ++h) {
    g_pub.grabOn[size_t(h)] = g_dh[size_t(h)].grabOn;
    g_pub.grab[size_t(h)] = g_dh[size_t(h)].grabW;
  }
  g_pub.testOn = g_ht.kind && g_ht.phase == 2 && g_ht.hand;
  g_pub.testGrip = A3(g_ht.grip);
  g_pub.testRows = g_ht.rows;
  g_pub.testGripValue = g_ht.gripValue;
  g_pub.live = true;
  g_pub.ms = now;
  ++g_st.pubs;
  g_st.pubCars += sc.nCars;
  g_st.pubPeds += sc.peds.count;
}

// ---- HCAR unattended test (debug.gta4.vr_hcar_test stop[:cm] | door | push | screen | place[:lock]) ----
const char* const kHcarTestNames[] = {"none", "stop", "door", "push", "screen", "place"};
void HcarTestEnd(const uint8_t* base, const char* how) {
  HcarTest& t = g_ht;
  const uint32_t veh = VehPtr(base, t.car);
  const Mat m = veh ? EntityMatrix(base, veh) : Mat{};
  HLOG("hcar test %s %s: car %08X moved %.3f m | push ticks %d %.1f N s | door grabs %d max ratio %.2f releases %d shuts %d "
       "locked %d | screen %d",
       kHcarTestNames[t.kind], how, t.car, m.ok ? (m.p - t.carStart).length() : -1.f, t.pushTicks, t.pushNs, t.grabs,
       t.maxRatio, t.releases, t.shuts, t.locked, t.screenHit);
  t.kind = 0;
  t.hand = false;
}
// Each tick while a test runs: phase 0 finds the car (the spawned one, else the nearest car within 25 m) and puts the
// player beside its left front door (stop / door / push, facing it) or before its nose (screen); phase 1 settles 1 s;
// phase 2 drives the synthetic right hand (g_ht.hand / grip / rows / tip): the script side and the IK (published) use it.
void HcarTestTick(PPCContext& ctx, uint8_t* base, uint32_t me, const Vec3& playerPos, int64_t now) {
  HcarTest& t = g_ht;
  if (g_set.hcarTest != t.last) {
    if (t.kind) HcarTestEnd(base, "replaced");
    const std::string v = g_set.hcarTest;
    t = HcarTest{};
    t.last = v;
    const std::string k = v.substr(0, v.find(':'));
    t.kind = k == "stop" ? 1 : k == "door" ? 2 : k == "push" ? 3 : k == "screen" ? 4 : k == "place" ? 5 : 0;
    if (t.kind == 5 && v.find(':') != std::string::npos) t.lock = std::clamp(std::atoi(v.c_str() + v.find(':') + 1), 0, 8);
    if (v.find(':') != std::string::npos) {
      const float cm = std::strtof(v.c_str() + v.find(':') + 1, nullptr);
      if (std::isfinite(cm) && cm >= 1.f && cm <= 40.f) t.cm = cm;
    }
    t.t0 = now;
    for (auto& h : g_hand) h = Hand{};
    if (t.kind) HLOG("hcar test %s start (stop depth %.0f cm; HAND STOP %d CAR PUSH %d CAR DOORS %d)", k.c_str(), t.cm, g_set.stop,
                     int(g_set.push), int(g_set.doors));
  }
  t.hand = false;
  if (!t.kind) return;
  const float ts = float(now - t.t0) * 1e-3f;
  if (t.phase == 0) {
    uint32_t car = 0, ptr = 0, model = 0;
    float best = 25.f;
    const Pool p = ReadPool(base, kVehPool, 4096);
    for (uint32_t i = 0; p.ok && i < p.count; ++i) {
      const uint8_t fl = base[p.flags + i];
      if (fl & 0x80) continue;
      const uint32_t e = p.storage + p.size * i, handle = (i << 8) | fl;
      const Mat m = EntityMatrix(base, e);
      if (!m.ok) continue;
      const float d = handle == g_spawn.car ? 0.f : (m.p - playerPos).length();
      if (!(d < best) || (Native(ctx, base, N_IS_CAR_DEAD, {handle}) & 0xFF)) continue;
      const uint32_t out = Scratch(ctx, 64);
      S32(base, out, 0);
      Native(ctx, base, N_GET_CAR_MODEL, {handle, out});
      const uint32_t mdl = L32(base, out);
      if (!ModelIsCar(ctx, base, mdl)) continue;
      best = d;
      car = handle;
      ptr = e;
      model = mdl;
    }
    H::Box box{};
    const Mat m = ptr ? EntityMatrix(base, ptr) : Mat{};
    if (!car || !ModelBox(ctx, base, model, &box) || !box.Valid() || !m.ok) {
      if (ts > 3.f) {
        HLOG("hcar test %s: no car within 25 m - spawn one (debug.gta4.vr_hands_spawn car)", kHcarTestNames[t.kind]);
        t.kind = 0;
      }
      return;
    }
    // the player's spot (local): 0.45 m outside the left side at the front door band (facing +x), or 0.9 m before the
    // nose (facing -y)
    const bool two = DoorObj(base, ptr, 0) && !DoorObj(base, ptr, 2) && !DoorObj(base, ptr, 3);
    const HC::DoorGeom g = HC::DoorAt(HBox(box), 0, two, g_hcl);
    const HC::Frame f = HFrame(m);
    const HC::V3 at = t.kind == 4 ? HC::V3{.5f * (box.mn.x + box.mx.x), box.mx.y + .9f, 0.f}
                    : t.kind == 5 ? HC::V3{box.mn.x - .5f, g.ok ? g.y0 - .2f : .5f * (box.mn.y + box.mx.y), 0.f}  // clear of the swing
                                  : HC::V3{box.mn.x - .45f, g.ok ? .5f * (g.y0 + g.y1) : .5f * (box.mn.y + box.mx.y), 0.f};
    const Vec3 w = V3of(HC::ToWorld(f, at));
    const Vec3 face = V3of(HC::DirToWorld(f, t.kind == 4 ? HC::V3{0, -1, 0} : HC::V3{1, 0, 0}));
    float gz = 0;
    if (!GroundZ(ctx, base, w.x, w.y, m.p.z + 2.f, &gz) || std::fabs(gz - (m.p.z + box.mn.z)) > 1.5f) gz = m.p.z + box.mn.z;
    float hd = std::atan2(-face.x, face.y) * 57.29578f;  // GTA IV heading: forward = (-sin h, cos h)
    if (hd < 0.f) hd += 360.f;
    Native(ctx, base, N_SET_CHAR_COORDINATES, {me, Bits(w.x), Bits(w.y), Bits(gz)});
    Native(ctx, base, N_SET_CHAR_HEADING, {me, Bits(hd)});
    t.car = car;
    t.carStart = m.p;
    t.phase = 1;
    t.t0 = now;
    HLOG("hcar test %s: car %08X model %08X box %.2f x %.2f x %.2f two-door %d -> player at %.2f %.2f %.2f heading %.0f",
         kHcarTestNames[t.kind], car, model, box.mx.x - box.mn.x, box.mx.y - box.mn.y, box.mx.z - box.mn.z, int(two), w.x, w.y,
         gz, hd);
    if (t.kind == 5) {
      const uint32_t was = L32(base, ptr + kVehLock);
      if (t.lock >= 0) S32(base, ptr + kVehLock, uint32_t(t.lock));
      HLOG("hcar test place: lock %u -> %u", was, L32(base, ptr + kVehLock));
      t.kind = 0;
    }
    return;
  }
  // the car among the scanned candidates (the scan runs from the player's chest while it is missing)
  CarCand* c = nullptr;
  for (unsigned i = 0; i < g_car_n; ++i)
    if (g_cars[i].handle == t.car) c = &g_cars[i];
  if (!c || !c->isCar) {
    const Vec3 probe[2] = {playerPos + Vec3(0, 0, .3f), playerPos + Vec3(0, 0, .3f)};
    Scan(ctx, base, probe, 3u, me, 0u, playerPos, false);
    g_last_scan = g_tick;
    for (unsigned i = 0; i < g_car_n; ++i)
      if (g_cars[i].handle == t.car) c = &g_cars[i];
  }
  if (!c || !c->isCar || !c->hull.ok || VehPtr(base, t.car) != c->ptr) {
    if (ts > 4.f) HcarTestEnd(base, "lost the car (not in the scan / gone)");
    return;
  }
  c->m = EntityMatrix(base, c->ptr);
  if (!c->m.ok) return;
  if (t.phase == 1) {
    if (ts < 1.f) return;
    t.phase = 2;
    t.t0 = now;
    return;
  }
  const HC::Frame f = HFrame(c->m);
  const HC::Box hb = HBox(c->box);
  const HC::CarIn ci{c->handle, hb, c->hull, f, c->open};
  const Vec3 tipL0{.25f, -.3f, -.25f};
  t.hand = true;
  t.gripValue = 0.f;
  float end = 10.f;
  if (t.kind == 1) {  // stop: the open right hand cm inside the side glass at chest height, held 10 s (the IK only)
    const HC::StopPose sp = HC::StopTestPose(ci, A3(playerPos), t.cm * .01f, g_hcl, true);
    if (!sp.ok) return HcarTestEnd(base, "no stop pose");
    t.grip = V3of(sp.grip);
    t.tipW = t.grip;
    t.tipL = tipL0;
    t.rows = sp.rows;
    if (now >= t.nextLog) {
      t.nextLog = now + 1000;
      HLOG("hcar test stop t %.1f: raw grip %.2f %.2f %.2f (%.0f cm inside) surface %.2f %.2f %.2f side %d", ts, t.grip.x,
           t.grip.y, t.grip.z, t.cm, sp.surface[0], sp.surface[1], sp.surface[2], sp.side);
    }
  } else if (t.kind == 2) {  // door: at the front door's handle, squeeze at 0.6 s, swing to +45 deg (1.0-3.0 s), hold, back
    const int door = 0;
    EnsureDoors(ctx, base, *c);
    const HC::DoorGeom g = c->dg[size_t(door)];
    if (!g.ok || !DoorObj(base, c->ptr, door)) return HcarTestEnd(base, "no front left door");
    const float r0 = 0.f, r1 = 45.f / g.maxDeg;
    const float r = ts < 1.f ? r0 : ts < 3.f ? r0 + (r1 - r0) * (ts - 1.f) / 2.f : ts < 4.f ? r1 : ts < 6.f ? r1 - (r1 - r0) * (ts - 4.f) / 2.f : r0;
    const HC::V3 hl = HC::HandleAt(g, r);
    t.grip = V3of(HC::ToWorld(f, hl));
    t.tipW = t.grip;
    t.tipL = tipL0;
    t.gripValue = ts >= .6f && ts < 6.3f ? 1.f : 0.f;
    const float a = HC::RatioRad(g, r);
    const HC::V3 nL{-g.out[0] * std::cos(a), -std::sin(a), 0.f};  // the palm into the door (its outer face at angle a)
    const HC::V3 N = HC::v::normalized(HC::DirToWorld(f, nL)), F = HC::DirToWorld(f, HC::V3{0, 0, 1});
    t.rows = {HC::v::normalized(HC::v::cross(F, N)), F, N};
    t.maxRatio = std::max(t.maxRatio, DoorRatio(base, c->ptr, door));
    end = 7.f;
    if (now >= t.nextLog) {
      t.nextLog = now + 500;
      HLOG("hcar test door t %.1f: grip %.0f hand ratio %.2f door ratio %.2f held %d", ts, t.gripValue, r,
           DoorRatio(base, c->ptr, door), int(g_dh[1].hold.on));
    }
  } else if (t.kind == 3) {  // push: 3 shoves of the open hand into the side glass at 1 m/s (0.25 m out -> 0.25 m in)
    const HC::StopPose sp = HC::StopTestPose(ci, A3(playerPos), 0.f, g_hcl, true);
    if (!sp.ok) return HcarTestEnd(base, "no push pose");
    const float cyc = std::fmod(ts, 1.6f);
    const float s = cyc < .5f ? cyc : cyc < .8f ? .5f : cyc < 1.3f ? .5f - (cyc - .8f) : 0.f;  // metres along the shove
    const Vec3 in = V3of(sp.rows[2]);
    t.grip = V3of(sp.surface) - in * (.25f - .04f) + in * s;
    t.tipW = t.grip;
    t.tipL = tipL0 + Vec3(0, 0, -1) * s;
    t.rows = sp.rows;
    end = 4.8f;
  } else {  // screen: the hand through the windscreen's middle at 4 m/s from 0.4 m before it
    const HC::Piece& cb = c->hull.piece[HC::kCabin];
    const HC::Plane& q = cb.p[HC::kFaceFront];
    const float z = .5f * (c->hull.beltZ + c->hull.topZ);
    if (!cb.ok || !(std::fabs(q.n[1]) > .1f)) return HcarTestEnd(base, "no windscreen face");
    const HC::V3 onL{0.f, (q.d - q.n[2] * z) / q.n[1], z};
    const float s = std::clamp((ts - .3f) * 4.f, 0.f, .8f);
    const HC::V3 pL = HC::Add(onL, HC::Mul(q.n, .4f - s));
    t.grip = V3of(HC::ToWorld(f, pL));
    t.tipW = t.grip;
    t.tipL = tipL0 + Vec3(0, 0, -1) * s;
    const Vec3 N = V3of(HC::DirToWorld(f, HC::Mul(q.n, -1.f))), F = V3of(HC::DirToWorld(f, HC::V3{0, 0, 1}));
    t.rows = {A3(R::normalized(R::cross(F, N), {1, 0, 0})), A3(F), A3(N)};
    t.gripValue = 1.f;  // a fist
    end = 2.f;
  }
  if (t.kind != 1 && now >= t.nextLog && t.kind != 2) {
    t.nextLog = now + 1000;
    HLOG("hcar test %s t %.1f: hand %.2f %.2f %.2f car moved %.3f m", kHcarTestNames[t.kind], ts, t.grip.x, t.grip.y, t.grip.z,
         (c->m.p - t.carStart).length());
  }
  if (ts > end) HcarTestEnd(base, "end");
}

}  // namespace

// VR FIX item 2: called by the replay boundary hook sub_822B7DD0 (gta4_input_hooks.cpp, after the Sony replay) for
// every replayed control object: while the game melee press is held (MG::g_press_*), the press action of the gameplay
// control is merged as fully pressed - the PC port's MergeButton (rex::input::mnk::MergeActionMagnitude).
void Gta4VrMeleeReplay(uint8_t* base, uint32_t control, uint32_t activeControl, bool nativeUser) {
  if (!control) return;
  const int64_t until = MG::g_press_until.load(std::memory_order_acquire);
  const int64_t now = NowMs();
  if (now >= until) return;
  const int64_t start = MG::g_press_start.load(std::memory_order_relaxed);
  if (!(control == activeControl || nativeUser)) return;
  const uint32_t user = L32(base, control + MG::kControlUserIndexOffset);
  if (!MG::ReplayMerges(now, start, until, nativeUser, user)) {
    MG::g_skipped_user.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t a = MG::ActionAddress(control, MG::g_press_action.load(std::memory_order_relaxed));
  const uint8_t merged = MG::MergePressed(base[a], base[a + MG::kActionCurrentOffset]);
  if (merged != base[a + MG::kActionCurrentOffset]) base[a + MG::kActionCurrentOffset] = merged;
  MG::g_merges.fetch_add(1, std::memory_order_relaxed);
}

// The IS_PLAYER_PLAYING post-hook (gta4_vr_cheats.cpp) calls this on every invocation; the work runs once per new VR
// hands frame (g_hands.serial).
void Gta4VrHandsScript(PPCContext& ctx, uint8_t* base) {
  const int64_t now = NowMs();
  RefreshSettings(now);
  if (g_set.mode == 0) {
    if (g_tick) {
      DoorDropAll(ctx, base, HC::kDropRow);
      HcarUnpublish();
      ResetAll();
      g_tick = 0;
      g_gate_why = 0;
      HLOG("PHYSICAL HANDS off");
    }
    return;
  }
  gta4_quest_vr::VrHands hands;
  {
    std::lock_guard<std::mutex> lock(gta4_quest_vr::g_hands_mutex);
    hands = gta4_quest_vr::g_hands;
  }
  if (hands.serial == g_last_serial) {
    DoorKeep(ctx, base);
    return;
  }
  g_last_serial = hands.serial;
  const double c0 = ThreadCpuUs();
  if (!g_tick) HLOG("PHYSICAL HANDS on (RDR1): reach %.1f m, bodies %u within %.1f m, budget %.0f/s", g_cfg.reach,
                    g_cfg.bodyMax, g_cfg.bodyRange, g_cfg.actionsPerSec);
  ++g_tick;
  ++g_st.ticks;
  const uint32_t me = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
  const uint32_t mePtr = gta4_quest_vr::PedPointer(base, me);
  gta4_quest_vr::Anchor anchor{};
  const bool anchored = mePtr && gta4_quest_vr::PlayerAnchor(base, mePtr, &anchor);
  const unsigned why = H::GateWhy(me && mePtr, gta4_quest_vr::g_first_person.load(std::memory_order_relaxed),
                                  gta4_quest_vr::g_on_foot.load(std::memory_order_relaxed),
                                  gta4_quest_vr::g_player_control.load(std::memory_order_relaxed), quest_xr::menu::Visible(),
                                  anchored, anchor.vehicle);
  const bool gate = why == 0;
  g_st.closedWhy |= why;
  if (why != g_gate_why || g_tick == 1) {  // the change log (at most 12 lines per 5 s stat window)
    if (++g_st.gateLogs <= 12) {
      if (why) {
        // the on-foot parts of g_on_foot (cheats tick) and the player's state, read only on a change
        const bool ok = me && mePtr;
        const int inCar = ok ? int(Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {me}) & 0xFF) : -1;
        const int rag = ok ? int(Native(ctx, base, N_IS_PED_RAGDOLL, {me}) & 0xFF) : -1;
        const int air = ok ? int(Native(ctx, base, N_IS_CHAR_IN_AIR, {me}) & 0xFF) : -1;
        const int swim = ok ? int(Native(ctx, base, N_IS_CHAR_SWIMMING, {me}) & 0xFF) : -1;
        const int dead = ok ? int(Native(ctx, base, N_IS_CHAR_DEAD, {me}) & 0xFF) : -1;
        HLOG("gate closed: why 0x%02X (player %d first-person %d on-foot %d control %d menu %d anchor %d vehicle %d) | "
             "in-car %d ragdoll %d air %d swim %d dead %d | player %.1f %.1f %.1f",
             why, int(!(why & H::kGateNoPlayer)), int(!(why & H::kGateNotFirstPerson)), int(!(why & H::kGateNotOnFoot)),
             int(!(why & H::kGateNoControl)), int(!!(why & H::kGateMenu)), int(anchored), int(anchor.vehicle), inCar, rag, air,
             swim, dead, anchor.p[0], anchor.p[1], anchor.p[2]);
      } else if (g_gate_why) {
        HLOG("gate open (closed %lld ms, was 0x%02X) | player %.1f %.1f %.1f", (long long)(now - g_gate_since), g_gate_why,
             anchor.p[0], anchor.p[1], anchor.p[2]);
      } else {
        HLOG("gate open (start) | player %.1f %.1f %.1f", anchor.p[0], anchor.p[1], anchor.p[2]);
      }
    }
    if ((why == 0) != (g_gate_why == 0)) g_gate_since = now;
    g_gate_why = why;
  }
  if (gate) Spawner(ctx, base, anchor, me, now);
  if (!gate) {
    for (auto& h : g_hand) h = Hand{};
    DoorDropAll(ctx, base, HC::kDropGate);
    HcarUnpublish();
    if (g_test.active) TestSummary("aborted");
    if (g_test.active) HLOG("test aborted: gate closed (first person %d on foot %d control %d menu %d)",
                            int(gta4_quest_vr::g_first_person.load()), int(gta4_quest_vr::g_on_foot.load()),
                            int(gta4_quest_vr::g_player_control.load()), int(quest_xr::menu::Visible()));
    g_test.active = false;
  } else {
    ++g_st.active;
    const Vec3 playerPos{anchor.p[0], anchor.p[1], anchor.p[2]};
    g_me = me;  // VR MELEE AI: the attacker / source of this tick's fist damage (ApplyPedPlan -> EngineDamage)
    g_me_ptr = mePtr;
    g_me_pos = playerPos;
    // the synthetic test (a new prop value starts one)
    if (g_set.test != g_test.last) {
      g_test.last = g_set.test;
      const std::string k = g_set.test.substr(0, g_set.test.find(':'));
      g_test.kind = k == "fist" ? 1 : k == "slap" ? 2 : k == "car" ? 3 : k == "prop" ? 4 : 0;
      g_test.spec = MW::ParseTest(g_set.test.c_str());
      if (g_test.spec.weapon) g_test.kind = g_test.spec.car ? 6 : 5;
      g_test.mps = 4.f;
      if (g_set.test.find(':') != std::string::npos) {
        const float v = std::strtof(g_set.test.c_str() + g_set.test.find(':') + 1, nullptr);
        if (std::isfinite(v) && v >= .5f && v <= 10.f) g_test.mps = v;
      }
      g_test.active = g_test.kind != 0;
      g_test.aimed = false;
      g_test.start = now;
      g_test.ticks = g_test.fistTicks = g_test.windows = g_test.strokes = g_test.sweeps = g_test.struck = g_test.acted = 0;
      g_test.followed = 0;
      g_test.maxSpeed = 0;
      g_test.minDist = 1e9f;
      g_test.glassFail = {};
      g_test.targetBone = 0;
      g_hand[1] = Hand{};
      g_wh.body.Reset();
      if (g_test.active) HLOG("test %s start (%.1f m/s)", k.c_str(), g_test.mps);
    }
    // the head pose for the local (tracking) samples: RDR1 measures the swing in OpenXR LOCAL
    const quest_xr::HeadPose head = quest_xr::ReadHeadPose();
    const bool newPose = head.valid && head.display_time != g_last_display;
    g_last_display = head.display_time;
    struct Sample {
      bool ok = false;
      Vec3 tipW{}, tipL{}, palm{};
      float grip = 0;
      Vec3 gripW{};     // HCAR: the grip (world: push, door handle)
      HC::Rows rows{};  // HCAR: the palm rows (RDR1 S, F, N: the push probes)
      MW::Frame local{}, world{};  // the grip frame in OpenXR LOCAL and in the world (the held weapon)
    };
    std::array<Sample, 2> smp{};
    for (int h = 0; h < 2; ++h) {
      if (!hands.valid[h] || !head.valid || !head.hand_valid[h]) continue;
      Sample& s = smp[size_t(h)];
      const Vec3 gp{hands.pos[h][0], hands.pos[h][1], hands.pos[h][2]};
      const Vec3 ax{hands.x[h][0], hands.x[h][1], hands.x[h][2]}, ay{hands.y[h][0], hands.y[h][1], hands.y[h][2]},
          az{hands.z[h][0], hands.z[h][1], hands.z[h][2]};
      s.tipW = H::GripTip(gp, ay, az, g_cfg.fistTip);
      s.palm = H::PalmOut(ax, h == 1);
      s.gripW = gp;
      s.rows = HC::PalmRows(A3(ax), A3(ay), A3(az), h == 1);
      // LOCAL: head position + head rotation * (hand in head frame + hand rotation * tip)
      const float* q = head.orientation;
      const float* hq = head.hand_orientation[h];
      const auto rot = [](const float* qq, Vec3 v) {
        const Vec3 u{qq[0], qq[1], qq[2]};
        const Vec3 t = R::cross(u, v) * 2.f;
        return v + t * qq[3] + R::cross(u, t);
      };
      constexpr float k = .70710678f;
      const Vec3 tipGrip = rot(hq, Vec3(0, -k, -k) * g_cfg.fistTip);
      const Vec3 inHead{head.hand_position[h][0] + tipGrip.x, head.hand_position[h][1] + tipGrip.y, head.hand_position[h][2] + tipGrip.z};
      const Vec3 hp{head.position[0], head.position[1], head.position[2]};
      s.tipL = hp + rot(q, inHead);
      s.local = {rot(q, rot(hq, {1, 0, 0})), rot(q, rot(hq, {0, 1, 0})), rot(q, rot(hq, {0, 0, 1})),
                 hp + rot(q, {head.hand_position[h][0], head.hand_position[h][1], head.hand_position[h][2]})};
      s.world = {ax, ay, az, gp};
      float grip = 0, trig = 0;
      quest_xr::GetGripTrigger(h, &grip, &trig);
      s.grip = grip;
      s.ok = R::finite(s.tipW) && R::finite(s.tipL) && R::finite(s.gripW);
    }
    Vec3 headL{head.position[0], head.position[1], head.position[2]};
    Vec3 headFwd{0, 0, -1};
    {
      const float* q = head.orientation;
      const Vec3 u{q[0], q[1], q[2]}, v{0, 0, -1};
      const Vec3 t = R::cross(u, v) * 2.f;
      headFwd = v + t * q[3] + R::cross(u, t);
    }
    uint64_t nowUs = newPose ? uint64_t(head.display_time / 1000) : 0;
    // synthetic right hand (the test owns it while active)
    if (g_test.active) {
      const float t = float(now - g_test.start) * 1e-3f;
      if (!g_test.aimed) {
        // car / prop targets come from the hand scan; on the charger the controllers are untracked (no hand, no scan):
        // probe the scan from the player's chest and from knee height (a prop on the ground 0.9 m ahead is 1.6 m from the
        // chest: beyond the prop reach) while the test waits for its target
        if (g_test.kind == 3 || g_test.kind == 4 || g_test.kind == 6) {
          const Vec3 probe[2] = {playerPos + Vec3(0, 0, .3f), playerPos - Vec3(0, 0, .6f)};
          Scan(ctx, base, probe, 3u, me, 0u, playerPos, g_test.kind >= 5);
          g_last_scan = g_tick;
        }
        g_test.aimed = TestTarget(ctx, base, playerPos, g_test);
        if (g_test.aimed) {
          g_test.from = g_test.target - g_test.dir * .45f;
          g_test.start = now;
          HLOG("test aimed at %08X dist %.2f m", g_test.targetHandle, (g_test.target - playerPos).length());
        } else if (t > 3.f) {
          HLOG("test: no target (peds %u cars %u objs %u) - spawn one (debug.gta4.vr_hands_spawn ped|car)", g_ped_n, g_car_n, g_obj_n);
          g_test.active = false;
        }
      }
      if (g_test.aimed && (g_test.kind == 1 || g_test.kind == 2 || g_test.kind == 5)) {
        // a walking ped moves ~0.5 m during the 300 ms hold + the swing the synthetic hand follows the target bone, the
        // swing runs relative to it
        const uint32_t tp = gta4_quest_vr::PedPointer(base, g_test.targetHandle);
        Vec3 aim{};
        if (tp && (g_test.targetBone ? BoneWorld(ctx, base, tp, g_test.targetBone, &aim)
                                     : (aim = EntityMatrix(base, tp).p + Vec3(0, 0, .3f), EntityMatrix(base, tp).ok)) &&
            (aim - g_test.target).length() < 3.f) {
          g_test.from += aim - g_test.target;
          g_test.target = aim;
          ++g_test.followed;
        }
      }
      if (g_test.aimed && g_test.spec.weapon) {
        ++g_test.ticks;
        const MW::Learner& ln = g_wh.learn[size_t(g_test.spec.left ? 0 : 1)][size_t(g_test.spec.weapon)];
        const float len = ln.shaft.ok ? ln.shaft.Length() : MW::ProfileOf(g_test.spec.weapon).length;
        Sample& r = smp[size_t(g_test.spec.left ? 0 : 1)];
        smp[0].ok = smp[1].ok = false;
        MW::Frame f{};
        if (MW::TestFrame(t, g_test.dir, len, g_test.mps, &f)) {
          r.ok = true;
          r.local = r.world = f;
          r.world.p = f.p + g_test.target;
          r.tipW = r.gripW = r.world.p;
          r.tipL = f.p;
          r.grip = 1.f;
          nowUs = NowUs();
        } else {
          TestSummary("end");
          g_test.active = false;
          HLOG("test end");
        }
      } else if (g_test.aimed) {
        ++g_test.ticks;
        // 300 ms still (the fist gate closes slow: a fist), then the swing at mps for up to 0.6 m
        const float hold = .3f, s = std::clamp((t - hold) * g_test.mps, 0.f, .6f);
        Sample& r = smp[1];
        r.ok = true;
        r.tipW = g_test.from + g_test.dir * s;
        r.tipL = Vec3(.25f, -.3f, -.25f) + Vec3(0, 0, -1) * s;
        r.grip = g_test.kind == 2 ? 0.f : 1.f;
        r.palm = -g_test.dir;
        headL = {0, 0, 0};
        headFwd = {0, 0, -1};
        nowUs = NowUs();
        if (t > hold + .6f / g_test.mps + .5f) {
          TestSummary("end");
          g_test.active = false;
          HLOG("test end");
        }
      }
    }
    // HCAR unattended test: the synthetic right hand (stop / door / push / screen) while it runs (the left one rests)
    HcarTestTick(ctx, base, me, playerPos, now);
    if (g_ht.hand && !g_test.active) {
      Sample& r = smp[1];
      r.ok = true;
      r.tipW = g_ht.tipW;
      r.tipL = g_ht.tipL;
      r.gripW = g_ht.grip;
      r.rows = g_ht.rows;
      r.grip = g_ht.gripValue;
      r.palm = V3of(g_ht.rows[2]);
      headL = {0, 0, 0};
      headFwd = {0, 0, -1};
      nowUs = NowUs();
    }
    // free hands: the left always, the right only unarmed (RDR1: a hand body only for an empty free hand)
    static uint64_t weaponTick = 0;
    if (g_tick - weaponTick >= 10 || g_tick < 3) {
      weaponTick = g_tick;
      const uint32_t out = Scratch(ctx, 64);
      S32(base, out, 0);
      Native(ctx, base, N_GET_CURRENT_CHAR_WEAPON, {me, out});
      g_weapon = int(L32(base, out));
    }
    // (MG::ResolveHandMasks): PHYSICAL hands (a hand body) apart from GAME melee hands - the right hand holding a bat /
    // cue / knife is not physical but its swing presses the game's melee; peds are scanned near both A real fist must
    // touch a capsule. A second scripted pad attack can
    // auto-target someone else or finish a ped before their AI can react.
    const int route = g_weapon == 0 ? MG::kRoutePhysics : g_set.melee;
    const bool testWeapon = g_test.active && g_test.spec.weapon;
    const bool leftHold = gta4_vr_wfollow::g_left_hold.load(std::memory_order_relaxed);
    // PHYSICS: the bat / cue / knife is a body of its own in the hand that holds it, the other hand is an empty one
    const int weaponType = testWeapon ? g_test.spec.weapon : g_weapon;
    const int weaponHand = testWeapon ? (g_test.aimed ? int(!g_test.spec.left) : -1)
                           : g_test.active || g_ht.hand || g_set.melee != MG::kRoutePhysics
                               ? -1
                               : MW::WeaponHand(g_weapon, leftHold, smp[0].ok, smp[1].ok);
    MG::HandMasks masks = MG::ResolveHandMasks(smp[0].ok, smp[1].ok, g_weapon, route, g_test.active || g_ht.hand,
                                               (g_test.active && g_test.aimed) || g_ht.hand);
    if (testWeapon) masks = {};
    else if (weaponHand >= 0) masks = MW::PhysicalMasks(weaponHand, smp[0].ok, smp[1].ok);
    // the doors' hands: an empty hand, also the right one while the weapon sits in the left (the synthetic tests: the right)
    const unsigned doorHands = !g_set.doors                      ? 0u
                               : g_test.active || g_ht.hand ? masks.physical & 2u
                                                            : HC::DoorHands(smp[0].ok, smp[1].ok, g_weapon, leftHold);
    const unsigned freeMask = masks.physical, weaponMask = weaponHand >= 0 ? 1u << weaponHand : 0u,
                   scanMask = masks.Scan() | doorHands | weaponMask, handMask = (masks.physical | masks.game) &
                                      ~gta4_vr_climb::ReservedHands();  // a hand on an edge / a rung does not push
    Vec3 tips[2] = {smp[0].tipW, smp[1].tipW};
    bool moving = false;
    MW::Shaft shaft{};
    MW::Sweep sweepW{};
    if (weaponHand >= 0 && nowUs) {
      if (g_wh.hand != weaponHand || g_wh.type != weaponType) {
        g_wh.body.Reset();
        g_wh.hand = weaponHand;
        g_wh.type = weaponType;
      }
      const Sample& ws = smp[size_t(weaponHand)];
      if (!testWeapon) LearnShaft(ctx, base, mePtr, weaponType, ws.local, ws.world, playerPos, now);
      const MW::Learner& ln = g_wh.learn[size_t(weaponHand)][size_t(weaponType)];
      shaft = ln.shaft.ok && !testWeapon ? ln.shaft : MW::DefaultShaft(weaponType, ln.shaft.ok ? ln.shaft.Length() : 0.f);
      sweepW = MW::Advance(g_wh.body, shaft, ws.local, ws.world, nowUs, g_wt);
      tips[weaponHand] = (sweepW.b1 + sweepW.t1) * .5f;  // the candidates around the whole weapon
      g_wh.maxMps = std::max(g_wh.maxMps, sweepW.tipMps);
      moving = sweepW.tipMps >= .7f;
    } else if (weaponHand < 0) {
      g_wh.body.Reset();
      g_wh.hand = -1;
    }
    for (int h = 0; h < 2; ++h)
      if (g_hand[size_t(h)].fist.swing.speed >= .7f || g_hand[size_t(h)].arm.speed >= .7f) moving = true;
    // the synthetic swing scans every scanArmed ticks from its first tick (its hold is still: not "armed" yet)
    const bool testScan = g_test.active && g_test.aimed && g_tick - g_last_scan >= g_cfg.scanArmed;
    // a player who walked 0.8 m since the last scan (hands still) scans again: a car he comes up to is there in time
    static Vec3 scanPos{};
    const bool walkScan = doorHands && g_tick - g_last_scan >= g_cfg.scanArmed && (playerPos - scanPos).length() > .8f;
    if ((H::ScanDue(g_tick, g_last_scan, moving, g_ped_n + g_car_n + g_obj_n, g_cfg) || testScan || walkScan) && scanMask) {
      g_last_scan = g_tick;
      scanPos = playerPos;
      Scan(ctx, base, tips, scanMask, me, anchor.vehicle ? anchor.entity : 0u, playerPos, weaponHand >= 0);
    }
    R::BodyFrame body{};
    body.update(headL, headFwd);
    float dtS = 0;
    {
      static int64_t lastMs = 0;
      dtS = lastMs ? float(now - lastMs) * 1e-3f : 0.f;
      lastMs = now;
    }
    if ((freeMask | weaponMask) && g_ped_n) Bodies(ctx, base, tips, freeMask | weaponMask, dtS);
    // HCAR: the candidate cars' matrices and velocities this tick (the push is relative to the car; the hull follows it)
    for (unsigned i = 0; i < g_car_n; ++i) {
      CarCand& c = g_cars[i];
      c.m = VehPtr(base, c.handle) == c.ptr ? EntityMatrix(base, c.ptr) : Mat{};
      if (!c.m.ok) {
        c.prevPosOk = false;
        continue;
      }
      if (c.prevPosOk && dtS > 1e-3f && dtS < .2f) {
        const Vec3 v = (c.m.p - c.prevPos) / dtS;
        c.vel = v.length() < 60.f ? v : Vec3{};
      }
      c.prevPos = c.m.p;
      c.prevPosOk = true;
    }
    // HCAR DOORS: with no candidate car and nothing held this is two compares
    unsigned doorActed = 0;
    if (g_set.doors && (g_car_n || g_door_near || g_dh[0].hold.on || g_dh[1].hold.on)) {
      const std::array<DoorIn, 2> din{DoorIn{smp[0].ok, smp[0].gripW, smp[0].grip}, DoorIn{smp[1].ok, smp[1].gripW, smp[1].grip}};
      doorActed = DoorTick(ctx, base, din, doorHands, dtS, now);
    } else if (!g_set.doors && (g_dh[0].hold.on || g_dh[1].hold.on || g_door_near)) {
      DoorDropAll(ctx, base, HC::kDropRow);
    } else {
      g_dh[0].prevOk = g_dh[1].prevOk = false;  // a squeeze begun away from any car is not a grab at the next one
    }
    DoorScript(ctx, base, hands, head, playerPos, now);
    DoorProbe(ctx, base, playerPos, now);
    std::array<R::BodyRef, kMaxPeds> refs{};
    for (unsigned i = 0; i < g_ped_n; ++i) refs[i] = {&g_peds[i].b, !g_peds[i].body || g_peds[i].WeaponOnly()};
    // VR FIX item 2 (gta4_vr_melee_game_logic.h): HAND MELEE GAME - the swing edge (1.6 m/s) at a ped in front of the
    // hand presses the game's melee attack; the game hits and the ped reacts. A physical hand swings its fist stroke,
    // the melee weapon's hand (E5) its arm (MG::HandSwing).
    const auto GameSwing = [&](int h, Hand& hs, const Sample& s, const Vec3& vW, const MG::SwingIn& in) {
      if (hs.mEdge.Step(in.speed, in.closed, g_mt)) {
        ++g_st.mSwings;
        std::array<MG::Target, kMaxPeds> tg{};
        for (unsigned i = 0; i < g_ped_n; ++i) {
          tg[i].p[0] = g_peds[i].pos.x;
          tg[i].p[1] = g_peds[i].pos.y;
          tg[i].p[2] = g_peds[i].pos.z;
          tg[i].player_dist = (g_peds[i].pos - playerPos).length();
          tg[i].ok = g_peds[i].handle != 0 && !g_peds[i].vehicle && !g_peds[i].mission;
        }
        const float tip3[3] = {s.tipW.x, s.tipW.y, s.tipW.z}, dir3[3] = {vW.x, vW.y, vW.z};
        const MG::Pick pk = MG::PickTarget(tip3, dir3, tg.data(), g_ped_n, g_mt);
        const float speed = in.speed;
        if (pk.index < 0) {
          ++g_st.mNoTarget;
          if (g_set.log >= 2 || (g_set.log && pk.why != MG::kNoTarget))
            HLOG("melee hand %d swing %.2f m/s: no game attack (%s, %.2f m, cos %.2f, peds %u)", h, speed, MG::kWhyNames[pk.why],
                 pk.dist, pk.cos, g_ped_n);
        } else if (g_pend.on) {
          ++g_st.mRefused;
          if (g_set.log >= 2) HLOG("melee hand %d swing %.2f m/s: the previous attack is unresolved (ped %08X)", h, speed, g_pend.target);
        } else if (!g_press.Request(now, g_mt)) {
          ++g_st.mRefused;
          if (g_set.log >= 2) HLOG("melee hand %d swing %.2f m/s: refused (cool-down %lld ms / gap)", h, speed, (long long)g_mt.cooldownMs);
        } else {
          PedCand& v = g_peds[size_t(pk.index)];
          const uint32_t hpw = Scratch(ctx, 64);
          S32(base, hpw, 0);
          Native(ctx, base, N_GET_CHAR_HEALTH, {v.handle, hpw});
          const int hp0 = int(L32(base, hpw));
          g_pend_wanted = WantedLevel(ctx, base);
          if (!g_set.dry) {
            Native(ctx, base, N_CLEAR_CHAR_LAST_DAMAGE_ENTITY, {v.handle});
            MG::g_press_action.store(g_set.meleeAction, std::memory_order_relaxed);
            MG::g_press_start.store(g_press.start, std::memory_order_relaxed);
            MG::g_press_until.store(g_press.until, std::memory_order_release);
          }
          g_pend = MG::Pending{};
          g_pend.on = true;
          g_pend.target = v.handle;
          g_pend.t0 = now;
          g_pend.hpBefore = hp0;
          g_pend.hand = h;
          g_pend_dir = R::normalized(vW - v.vel, R::normalized(v.pos - s.tipW, {1, 0, 0}));
          g_pend_speed = speed;
          g_pend_zone = 0;
          ++g_st.mPresses;
          if (g_set.log)
            HLOG("melee hand %d swing %.2f m/s -> game attack (action %d, %lld ms) at ped %08X: %.2f m from the fist, cos %.2f, "
                 "%.2f m from the player, weapon %d hp %d%s",
                 h, speed, g_set.meleeAction, (long long)g_mt.pressMs, v.handle, pk.dist, pk.cos, tg[size_t(pk.index)].player_dist,
                 g_weapon, hp0, g_set.dry ? " (DRY)" : "");
        }
      }
    };
    // GLASS and PROPS for one point moving from -> to in the world this tick (a hand's tip, a point of the held weapon)
    const auto GlassAt = [&](int h, Vec3 from, Vec3 to, float hdt, float swingL) {
      bool acted = false;
      for (unsigned i = 0; i < g_car_n && !acted; ++i) {
        CarCand& c = g_cars[i];
        c.m = EntityMatrix(base, c.ptr);
        if (!c.m.ok) continue;
        const Vec3 a = H::ToLocal(from, c.m.r, c.m.f, c.m.u, c.m.p), b = H::ToLocal(to, c.m.r, c.m.f, c.m.u, c.m.p);
        const H::GlassHit g = H::GlassStep(c.box, a, b, hdt, g_cfg, swingL);
        if (g_test.active && h == 1 && g.fail < H::kGlassFailCount) ++g_test.glassFail[g.fail];
        if (g.window < 0) {
          if (g_set.log >= 2 && g.fail == H::kGlassSpeed)
            HLOG("glass hand %d car %08X refused: %s (approach %.2f swing %.2f)", h, c.handle, H::kGlassFailNames[g.fail],
                 g.approach, g.local);
          // HCAR: the windscreen / rear glass (the cabin's slanted faces; SMASH_CAR_WINDOW has no index for them: its
          // core sub_82595D10 with the index of a scratch word holding component 28 / 29)
          if (!c.isCar || !c.hull.ok) continue;
          const HC::ScreenHit sh = HC::ScreenStep(c.hull, A3(a), A3(b), hdt, g_cfg.glassMps, swingL);
          if (sh.screen < 0) {
            if (g_set.log >= 2 && sh.fail == HC::kScreenSpeed)
              HLOG("glass hand %d car %08X screen refused: %s (approach %.2f swing %.2f)", h, c.handle,
                   HC::kScreenFailNames[sh.fail], sh.approach, swingL);
            continue;
          }
          ++g_st.screens;
          if (!g_budget.Allow(c.handle ^ 0x80000000u, now, g_cfg.victimCooldownMs, g_cfg.actionsPerSec, g_cfg.burst)) {
            ++g_st.refused;
            ++g_st.screenRefused;
            continue;
          }
          const bool sIntact = ScreenIntact(ctx, base, c.ptr, sh.screen);
          if (sIntact && !g_set.dry) SmashScreen(ctx, base, c.handle, sh.screen);
          const bool sAfter = sIntact && !g_set.dry ? ScreenIntact(ctx, base, c.ptr, sh.screen) : sIntact;
          if (sIntact) Pulse(h, .6f, 40);
          if (h == 1 && g_ht.kind) g_ht.screenHit = sh.screen;
          HLOG("glass hand %d car %08X model %08X screen %s (component %u) approach %.2f m/s intact %d -> %d%s", h, c.handle,
               c.model, sh.screen ? "rear" : "windscreen", HC::kScreenComponent[size_t(sh.screen)], sh.approach, int(sIntact),
               int(sAfter), g_set.dry ? " (DRY)" : !sIntact ? " (no intact glass / no bone: nothing to break)"
                                       : sAfter ? " (smash queued: glass verify follows)" : "");
          if (sIntact && sAfter && !g_set.dry) {
            auto* slot = &g_glass_verify[0];
            for (auto& gv : g_glass_verify)
              if (!gv.car) {
                slot = &gv;
                break;
              }
            *slot = {c.handle, 4 + sh.screen, 0, now};  // window 4 / 5 = the windscreen / rear glass (read by ScreenIntact)
          }
          acted = true;
          continue;
        }
        ++g_st.glass;
        if (!g_budget.Allow(c.handle ^ 0x80000000u, now, g_cfg.victimCooldownMs, g_cfg.actionsPerSec, g_cfg.burst)) {
          ++g_st.refused;
          continue;
        }
        const bool intact = (Native(ctx, base, N_IS_VEH_WINDOW_INTACT, {c.handle, uint32_t(g.window)}) & 0xFF) != 0;
        if (intact && !g_set.dry) Native(ctx, base, N_SMASH_CAR_WINDOW, {c.handle, uint32_t(g.window)});
        const bool after = intact && !g_set.dry ? (Native(ctx, base, N_IS_VEH_WINDOW_INTACT, {c.handle, uint32_t(g.window)}) & 0xFF) != 0 : intact;
        if (intact) Pulse(h, .6f, 40);  // RDR1 VrHandPhys.h:3436 (.6 / 40 ms)
        HLOG("glass hand %d car %08X model %08X window %d approach %.2f m/s intact %d -> %d%s", h, c.handle, c.model, g.window,
             g.approach, int(intact), int(after),
             g_set.dry ? " (DRY)" : intact && after ? " (smash queued: glass verify follows)" : "");
        if (intact && after && !g_set.dry) {  // queued, not broken yet: read it again later
          auto* slot = &g_glass_verify[0];
          for (auto& gv : g_glass_verify)
            if (!gv.car) {
              slot = &gv;
              break;
            }
          *slot = {c.handle, g.window, 0, now};
        }
        acted = true;
      }
      return acted;
    };
    const auto PropAt = [&](int h, Vec3 from, Vec3 to, Vec3 vel, float swingL) {
      bool acted = false;
      for (unsigned i = 0; i < g_obj_n && !acted; ++i) {
        ObjCand& o = g_objs[i];
        o.m = EntityMatrix(base, o.ptr);
        if (!o.m.ok) continue;
        const Vec3 a = H::ToLocal(from, o.m.r, o.m.f, o.m.u, o.m.p), b = H::ToLocal(to, o.m.r, o.m.f, o.m.u, o.m.p);
        const H::PropHit ph = H::PropStep(o.box, a, b, vel, o.mass, g_cfg, swingL);
        if (!ph.hit) continue;
        ++g_st.props;
        if (!g_budget.Allow(o.handle ^ 0x40000000u, now, g_cfg.propCooldownMs, g_cfg.actionsPerSec, g_cfg.burst)) {
          ++g_st.refused;
          continue;
        }
        if (!g_set.dry) QueueKick(o.handle, R::normalized(vel, {0, 0, 0}) * (ph.impulseNs * g_set.kick), o.m.p, now, true, h);
        Pulse(h, .35f, 30);
        HLOG("prop hand %d obj %08X model %08X mass %.1f kg speed %.2f impulse %.1f N s%s", h, o.handle, o.model, o.mass,
             ph.speed, ph.impulseNs * g_set.kick, g_set.dry ? " (DRY)" : "");
        acted = true;
      }
      return acted;
    };
    // The held bat / cue / knife (gta4_vr_melee_weapon_logic.h): its swept segment against peds, glass, props and cars; at
    // most one strike per contact. A ped in the way of the sweep comes first: this step is not tested again.
    if (weaponMask && sweepW.ok && !(gta4_vr_climb::ReservedHands() & weaponMask)) {
      const int h = weaponHand;
      const MW::Profile& prof = MW::ProfileOf(weaponType);
      const auto carIn = [](const CarCand& c) { return HC::CarIn{c.handle, HBox(c.box), c.hull, HFrame(c.m), c.open}; };
      const auto pedAt = [&](uint32_t key) -> const PedCand* {
        for (unsigned i = 0; i < g_ped_n; ++i)
          if (g_peds[i].handle == key && g_peds[i].body) return &g_peds[i];
        return nullptr;
      };
      // a rider on a bike can be hit, people inside a car are behind its hull
      const auto reachable = [&](const PedCand& p) {
        if (!p.body) return false;
        if (!p.vehicle) return true;
        for (unsigned i = 0; i < g_car_n; ++i)
          if (g_cars[i].ptr == p.vehicle) return !g_cars[i].isCar;
        return false;
      };
      MW::Contact pedC{}, carC{};
      PedCand* ped = nullptr;
      CarCand* car = nullptr;
      if (!g_wh.body.latch) {
        bool slow = false;
        const auto take = [&](const MW::Contact& c, MW::Contact& best) {
          if (!c.hit) return false;
          if (!MW::Strikes(c, prof.minMps, g_wt)) {
            slow = true;
            return false;
          }
          if (best.hit && !(c.t < best.t)) return false;
          best = c;
          return true;
        };
        if (g_set.parts & 1)
          for (unsigned i = 0; i < g_ped_n; ++i)
            if (reachable(g_peds[i]) && take(MW::HitBody(sweepW, g_peds[i].b, prof.radius, g_wt), pedC)) ped = &g_peds[i];
        for (unsigned i = 0; i < g_car_n; ++i) {
          CarCand& k = g_cars[i];
          if (k.isCar && k.hull.ok && k.m.ok && take(MW::HitCar(sweepW, carIn(k), prof.radius, g_hcl, g_wt), carC)) car = &k;
        }
        if (slow && !pedC.hit && !carC.hit) ++g_wh.slow;
      }
      bool glass = false, prop = false;
      if (MW::FirstHit(pedC, carC, false) != MW::kHitPed && sweepW.tipMps >= g_cfg.glassMps && (g_car_n || g_obj_n)) {
        const int n = std::clamp(int(std::ceil(sweepW.Reach() / .12f)), 1, 12);
        for (const float u : {1.f, .7f, .4f}) {
          const Vec3 vel = sweepW.Velocity(u);
          for (int i = 0; i < n && !glass; ++i) {
            const Vec3 a = sweepW.At(u, float(i) / float(n)), b = sweepW.At(u, float(i + 1) / float(n));
            if (g_set.parts & 2) glass = GlassAt(h, a, b, sweepW.dt / float(n), vel.length());
            if (!glass && !prop && (g_set.parts & 4)) prop = PropAt(h, a, b, vel, vel.length());
          }
          if (glass) break;
        }
      }
      if (const MW::Target target = MW::FirstHit(pedC, carC, glass); target != MW::kHitNone) {
        const MW::Contact& best = target == MW::kHitPed ? pedC : carC;
        bool acted = false;
        if (target == MW::kHitPed) {
          const int zone = ped->b.capsules[size_t(std::max(best.part, 0))].zone;
          const H::PedPlan plan = MW::PlanPed(g_cfg, weaponType, best.mps, zone, ped->mission);
          const Vec3 dir = R::normalized(best.v, R::normalized(ped->pos - best.point, {1, 0, 0}));
          acted = ApplyPedPlan(ctx, base, h, *ped, plan, dir, best.mps, zone, MW::Name(weaponType), now);
          if (acted) {
            g_wh.body.latch = ped->handle;
            ++g_wh.strikes;
          } else {
            ++g_wh.refused;
          }
          HLOG("weapon strike %s hand %d ped %08X%s zone %d speed %.2f m/s at %.0f%% of the shaft damage %d%s", MW::Name(weaponType),
               h, ped->handle, ped->dead ? " (dead)" : ped->mission ? " (mission)" : "", zone, best.mps, best.u * 100.f, plan.damage,
               acted ? "" : " (refused: cool-down)");
        } else {
          g_wh.body.latch = car->handle ^ 0x80000000u;
          const MW::CarPlan cp = MW::PlanCar(weaponType, best.mps);
          const bool mission = (Native(ctx, base, N_IS_CAR_A_MISSION_CAR, {car->handle}) & 0xFF) != 0;
          const bool dent = !mission && now >= car->dentAfter;
          const Vec3 at = best.point, f = R::normalized(best.v, {0, 0, 0}) * cp.impulseNs, off = at - car->m.p;
          if (dent) car->dentAfter = now + 200;
          // engine, petrol tank: a beaten car is dented, it does not burn or blow up beside the player
          const auto health = [&](int part) {
            const uint32_t bits = part ? uint32_t(Native(ctx, base, N_GET_PETROL_TANK_HEALTH, {car->handle}))
                                       : uint32_t(Native(ctx, base, N_GET_ENGINE_HEALTH, {car->handle}));
            return std::bit_cast<float>(bits);
          };
          float hp0[2] = {}, hp1[2] = {};
          if (!g_set.dry) {
            if (dent) {
              for (int k = 0; k < 2; ++k) hp0[k] = health(k);
              Native(ctx, base, N_DAMAGE_CAR, {car->handle, Bits(at.x), Bits(at.y), Bits(at.z), Bits(cp.damage), Bits(cp.dentScale), 1u});
              for (int k = 0; k < 2; ++k) {
                const float now1 = health(k);
                hp1[k] = MW::KeptHealth(hp0[k], now1);
                if (hp1[k] == now1) continue;
                if (k) Native(ctx, base, N_SET_PETROL_TANK_HEALTH, {car->handle, Bits(hp1[k])});
                else Native(ctx, base, N_SET_ENGINE_HEALTH, {car->handle, Bits(hp1[k])});
              }
            }
            Native(ctx, base, N_APPLY_FORCE_TO_CAR, {car->handle, uint32_t(g_set.carFtype), Bits(f.x), Bits(f.y), Bits(f.z), Bits(off.x),
                                                     Bits(off.y), Bits(off.z), 0u, 0u, 0u, 0u});
          }
          Pulse(h, cp.heavy ? 1.f : .7f, cp.heavy ? 70 : 45);
          ++g_wh.cars;
          acted = true;
          HLOG("weapon strike %s hand %d car %08X model %08X face %d speed %.2f m/s at %.0f%% of the shaft damage %.0f dent x%.2f "
               "impulse %.1f N s engine %.0f -> %.0f tank %.0f -> %.0f%s%s",
               MW::Name(weaponType), h, car->handle, car->model, best.part, best.mps, best.u * 100.f, dent ? cp.damage : 0.f,
               cp.dentScale, cp.impulseNs, hp0[0], hp1[0], hp0[1], hp1[1], mission ? " (mission car: no damage)" : "", g_set.dry ? " (DRY)" : "");
        }
        if (acted && testWeapon) ++g_test.acted;
      }
      if (testWeapon) g_test.maxSpeed = std::max(g_test.maxSpeed, sweepW.tipMps);
      // re-armed for the next tick once the weapon is out of what it hit (a slow tip re-arms in Advance)
      if (const uint32_t key = g_wh.body.latch) {
        bool touching = false;
        if (const PedCand* p = pedAt(key)) touching = MW::TouchesBody(sweepW, p->b, prof.radius + g_wt.exitM);
        for (unsigned i = 0; i < g_car_n && !touching; ++i)
          if ((g_cars[i].handle ^ 0x80000000u) == key && g_cars[i].m.ok)
            touching = MW::TouchesCar(sweepW, carIn(g_cars[i]), prof.radius + g_wt.exitM);
        if (!touching) g_wh.body.latch = 0;
      }
    }
    for (int h = 0; h < 2; ++h) {
      Hand& hs = g_hand[size_t(h)];
      const Sample& s = smp[size_t(h)];
      if (!(handMask >> h & 1u) || !nowUs) {
        if (!(handMask >> h & 1u)) hs = Hand{};
        continue;
      }
      const bool fist = hs.gate.step(s.grip, s.tipL, true, nowUs * 1000ull);
      bool acted = false;
      const float hdt = hs.prevOk && nowUs > hs.prevUs ? float(nowUs - hs.prevUs) * 1e-6f : 0.f;
      const Vec3 vW = hdt > 1e-3f ? (s.tipW - hs.prevTip) / hdt : Vec3{};
      // the hand's own swing (tracking space, as the fist's local stroke): glass and props are judged by it too - the world
      // tip also moves with the locomotion and the snap / smooth turn
      const float swingL = hdt > 1e-3f ? (s.tipL - hs.prevTipL).length() / hdt : 0.f;
      // the arm's own local speed (open hand)
      hs.arm.update(s.tipL, body, 1.f, nowUs, true, 99.f, &s.tipL);
      if (!(freeMask >> h & 1u)) {
        // E5: the melee weapon's hand (not physical): only the GAME swing edge, no hand body (fist / touch / glass / doors)
        GameSwing(h, hs, s, vW, MG::HandSwing(false, fist, hs.fist.swing.speed, hs.arm.speed));
        hs.prevTip = s.tipW;
        hs.prevTipL = s.tipL;
        hs.prevUs = nowUs;
        hs.prevOk = true;
        continue;
      }
      // HCAR DOORS (DoorTick above): a hand on a door owns it - no fist / touch / glass / prop / push this tick
      if (doorActed >> h & 1u) acted = true;
      // HCAR PUSH (RDR1: the 2 kg hand body driven into a dynamic body pushes it): the raw grip's clip into a car hull ->
      // APPLY_FORCE_TO_CAR at the contact, impulse = 2 kg x the approach (edge: at most 6 m/s; held: at most 1.5 m/s x 60 / s)
      if (!acted && g_set.push && hs.prevGripOk && hdt > 1e-3f)
        for (unsigned i = 0; i < g_car_n; ++i) {
          CarCand& c = g_cars[i];
          if (!c.isCar || !c.hull.ok || !c.m.ok) continue;
          const HC::CarIn ci{c.handle, HBox(c.box), c.hull, HFrame(c.m), c.open};
          HC::V3 cp = A3(s.gripW);
          const HC::CarClip cc = HC::ClipCar(cp, A3(hs.prevGripW), HC::HandProbes(s.rows, s.grip >= .5f), ci, hs.pushPass[i], g_hcl);
          if (!cc.hit) {
            c.contact[size_t(h)] = false;
            continue;
          }
          const Vec3 vRel = (s.gripW - hs.prevGripW) / hdt - c.vel;
          const HC::PushPlan pp = HC::PlanPush(cc.depth, cc.n, A3(vRel), swingL, hdt, !c.contact[size_t(h)], g_hcl);
          if (!pp.push) continue;
          c.contact[size_t(h)] = true;
          const bool punch = fist && pp.edge && pp.approach >= 1.65f && now >= c.dentAfter;
          if (punch) {
            c.dentAfter = now + 325;
            // TU8 DAMAGE_CAR takes world coordinates with its last argument true.
            if (!g_set.dry && !(Native(ctx, base, N_IS_CAR_A_MISSION_CAR, {c.handle}) & 0xff)) {
              const Vec3 at = V3of(cp);
              const float dent = std::min(100.f, pp.approach * 20.f);
              Native(ctx, base, N_DAMAGE_CAR, {c.handle, Bits(at.x), Bits(at.y), Bits(at.z), Bits(dent), Bits(.22f), 1u});
            }
          }
          const float ns = pp.impulseNs * g_set.pushGain;
          const Vec3 f = V3of(cc.n) * -ns;
          const Vec3 off = V3of(cp) - c.m.p;  // the contact (the clipped grip) from the car's origin, world axes
          if (!g_set.dry)
            Native(ctx, base, N_APPLY_FORCE_TO_CAR, {c.handle, uint32_t(g_set.carFtype), Bits(f.x), Bits(f.y), Bits(f.z), Bits(off.x),
                                                     Bits(off.y), Bits(off.z), 0u, 0u, 0u, 0u});
          if (!c.pushSince) {
            c.pushSince = now;
            c.pushStartPos = c.m.p;
          }
          c.pushLast = now;
          c.pushNs += ns;
          ++c.pushTicks;
          ++g_st.pushTicks;
          g_st.pushNs += ns;
          if (pp.edge) {
            ++c.pushEdges;
            ++g_st.pushEdges;
            Pulse(h, punch ? .72f : .25f, punch ? 50 : 25);
          }
          if (h == 1 && g_ht.kind) {
            ++g_ht.pushTicks;
            g_ht.pushNs += ns;
          }
          if (g_set.log >= 2)
            HLOG("push hand %d car %08X depth %.3f approach %.2f edge %d impulse %.2f N s face %d piece %d", h, c.handle, cc.depth,
                 pp.approach, int(pp.edge), ns, cc.face, cc.piece);
        }
      // FIST: RDR1 fistStep (1.6 m/s stroke, 180 ms window, 4 rays of 4 cm) on the bodies
      if (!acted && (g_set.parts & 1)) {
        R::WorldPose w{};
        w.tip = s.tipW;
        w.head = s.tipW;
        for (unsigned j = 0; j < g_ped_n; ++j) {
          const PedCand& p = g_peds[j];
          if (!p.vehicle) continue;
          bool reach = false;
          for (unsigned i = 0; fist && p.body && i < g_car_n; ++i) {
            const CarCand& c = g_cars[i];
            if (c.ptr != p.vehicle || !c.m.ok || !c.isCar) continue;
            const HC::Frame m = HFrame(c.m);
            reach = HC::ReachSeat(HBox(c.box), c.hull, c.open, HC::ToLocal(m, A3(playerPos)),
                                  HC::ToLocal(m, A3(s.tipW)), g_hcl);
            break;
          }
          refs[j] = {&p.b, !reach || p.WeaponOnly()};
        }
        const auto sweep = [&](Vec3 a, Vec3 b, float r) { return R::firstEntry(a, b, r, refs.data(), g_ped_n); };
        const auto clear = [](Vec3, Vec3) { return true; };  // no world ray in GTA IV yet (RDR1 clearPath): see C8 doc
        const R::FistResult fr = R::fistStep(hs.fist, w, s.tipL, body, 1.f, 1.f, nowUs, fist, s.tipL, g_cfg.fistOffset,
                                             g_cfg.fistRadius, sweep, clear);
        if (g_test.active && g_test.aimed && h == 1) {
          g_test.fistTicks += fist ? 1 : 0;
          g_test.strokes += fr.strokeOpened ? 1 : 0;
          g_test.windows += fr.windowOpen ? 1 : 0;
          g_test.struck += fr.struck ? 1 : 0;
          g_test.maxSpeed = std::max(g_test.maxSpeed, hs.fist.swing.speed);
          for (unsigned i = 0; i < g_ped_n; ++i) {
            if (g_peds[i].handle != g_test.targetHandle || !g_peds[i].body) continue;
            ++g_test.sweeps;
            for (unsigned c = 0; c < g_peds[i].b.count; ++c) {
              const R::Capsule& cap = g_peds[i].b.capsules[c];
              g_test.minDist = std::min(g_test.minDist, std::sqrt(R::pointSegmentDistance2(s.tipW, cap.a, cap.b)) - cap.radius);
            }
          }
        }
        // VR FIX item 2 (gta4_vr_melee_game_logic.h): HAND MELEE GAME - the fist swing edge (1.6 m/s, the stroke's
        // speed) at a ped in front of the fist presses the game's melee attack; the game hits and the ped reacts.
        const bool gameRoute = (masks.game >> h & 1u) != 0;
        if (gameRoute) GameSwing(h, hs, s, vW, MG::HandSwing(true, fist, hs.fist.swing.speed, hs.arm.speed));
        if (fr.struck && fr.hit.target >= 0 && unsigned(fr.hit.target) < g_ped_n) {
          ++g_st.strikes;
          PedCand& v = g_peds[size_t(fr.hit.target)];
          const Vec3 dir = R::normalized(vW - v.vel, R::normalized(s.tipW - v.pos, {1, 0, 0}));
          const float speed = hs.fist.swing.speed;
          const int zone = v.b.capsules[size_t(std::max(fr.hit.part, 0))].zone;
          if (gameRoute && g_pend.on && g_pend.target == v.handle) {
            // the game's attack owns this punch: the VR fist's touch is remembered for the fallback (no script hit now)
            g_pend.touched = true;
            g_pend_dir = dir;
            g_pend_speed = speed;
            g_pend_zone = zone;
            ++g_st.mTouched;
            Pulse(h, .3f, 25);
            acted = true;
            if (g_set.log >= 2) HLOG("melee hand %d touched the pending ped %08X zone %d speed %.2f", h, v.handle, zone, speed);
          } else {
            acted = ApplyPedPlan(ctx, base, h, v, H::PlanFist(g_cfg, speed, dir, v.right), dir, speed, zone, "fist", now);
          }
        }
      }
      // OPEN HAND: the touch edge on a body (RDR1 touchVerdict, graded)
      if (!fist && !acted && (g_set.parts & 1) && hdt > 1e-3f) {
        for (unsigned i = 0; i < g_ped_n && !acted; ++i) {
          PedCand& v = g_peds[i];
          if (!v.body || v.vehicle || v.WeaponOnly()) { v.inside[size_t(h)] = -1; continue; }
          const int part = H::InsideBody(s.tipW, v.b, g_cfg.fistRadius);
          const bool edge = part >= 0 && v.inside[size_t(h)] < 0;
          if (edge) v.insideSince[size_t(h)] = now;
          v.inside[size_t(h)] = part;
          if (part < 0) continue;
          const R::Capsule& cap = v.b.capsules[size_t(part)];
          const Vec3 vRel = vW - v.vel;
          const R::TouchIn ti = H::MakeTouch(cap, s.tipW, vRel, s.palm, v.right, hs.arm.speed);
          const float depth = cap.radius + g_cfg.fistRadius - std::sqrt(R::pointSegmentDistance2(s.tipW, cap.a, cap.b));
          if (edge) {
            ++g_st.touches;
            const R::TouchVerdict tv = R::touchVerdict(ti, g_cfg.slapMps, g_cfg.shoveMps, true, true, true, true);
            const H::PedPlan plan = H::PlanTouch(g_cfg, tv.kind, ti.a, depth, hs.arm.speed);
            if (plan.kind != H::kPlanNone) {
              acted = ApplyPedPlan(ctx, base, h, v, plan, vRel, ti.a, cap.zone, tv.kind == R::TouchSlap ? "slap" : "shove", now);
              if (acted) v.pushNext[size_t(h)] = now + g_pt.cooldownMs;
              continue;
            }
            if (g_set.log >= 2)
              HLOG("touch hand %d ped %08X cap %d kind %d a %.2f speed %.2f facing %.2f arm %.2f -> none (slap %s shove %s)", h,
                   v.handle, part, ti.capKind, ti.a, ti.speed, ti.facing, ti.arm, R::slapFailNames[tv.slapFail],
                   R::shoveFailNames[tv.shoveFail]);
          }
          // VR FIX item 2 (MG::PressPush): an open hand pressed into the ped (moving in, or held deep) pushes it
          // - the medium shove alone did nothing
          if (g_set.pressPush && now >= v.pushNext[size_t(h)] &&
              MG::PressPush(depth, ti.a, now - v.insideSince[size_t(h)], g_pt)) {
            v.pushNext[size_t(h)] = now + g_pt.cooldownMs;
            ++g_st.pressPushes;
            Vec3 away = v.pos - s.tipW;
            away.z = 0.f;
            const Vec3 dir = R::normalized(away, R::normalized(Vec3(vRel.x, vRel.y, 0.f), {1, 0, 0}));
            acted = ApplyPedPlan(ctx, base, h, v, H::PlanPressPush(g_cfg, ti.a, g_pt.impulseScale), dir, ti.a, cap.zone,
                                 "press push", now);
            if (g_set.log)
              HLOG("press push hand %d ped %08X cap %d depth %.3f m approach %.2f m/s inside %lld ms%s", h, v.handle, part, depth,
                   ti.a, (long long)(now - v.insideSince[size_t(h)]), acted ? "" : " (refused: budget)");
          }
        }
      }
      // GLASS (RDR1 GLASS): a side window crossed inward at glassMps or more
      if (!acted && (g_set.parts & 2) && hs.prevOk && hdt > 1e-3f) {
        acted = GlassAt(h, hs.prevTip, s.tipW, hdt, swingL);
      }
      // PROPS: a small dynamic object entered at propMps or more gets the hand's contact speed (RDR1 kickProp)
      if (!acted && (g_set.parts & 4) && hs.prevOk && hdt > 1e-3f) {
        acted = PropAt(h, hs.prevTip, s.tipW, vW, swingL);
      }
      if (acted && g_test.active && h == 1) ++g_test.acted;
      hs.prevTip = s.tipW;
      hs.prevTipL = s.tipL;
      hs.prevUs = nowUs;
      hs.prevOk = true;
      hs.prevGripW = s.gripW;
      hs.prevGripOk = true;
    }
    // VR FIX item 2: the pending game melee press - the game's hit (damaged by the player / health down), or past
    // confirmMs the C8 physics fallback (the VR fist really touched the ped) / a miss
    if (g_pend.on) {
      const uint32_t tp = gta4_quest_vr::PedPointer(base, g_pend.target);
      if (!tp) {
        HLOG("melee ped %08X gone before the verdict (%lld ms)", g_pend.target, (long long)(now - g_pend.t0));
        g_pend = MG::Pending{};
      } else {
        const bool by = (Native(ctx, base, N_HAS_CHAR_BEEN_DAMAGED_BY_CHAR, {g_pend.target, me, 0u}) & 0xFF) != 0;
        const uint32_t hpw = Scratch(ctx, 64);
        S32(base, hpw, 0);
        Native(ctx, base, N_GET_CHAR_HEALTH, {g_pend.target, hpw});
        const int hpNow = int(L32(base, hpw));
        const MG::Verdict vd = MG::Confirm(now, g_pend, by, hpNow, g_set.meleeFallback, g_mt);
        if (vd != MG::kWait) {
          const long long after = (long long)(now - g_pend.t0);
          if (vd == MG::kGameHit) {
            ++g_st.mGameHits;
            Pulse(g_pend.hand, .45f, 35);
            ++g_st.dmgPath[MA::kPathGame];
            g_st.byPlayer += by;
            if (g_set.log)
              HLOG("melee game hit ped %08X after %lld ms: by-player %d hp %d -> %d ragdoll %d vr-touch %d | damage %s", g_pend.target,
                   after, int(by), g_pend.hpBefore, hpNow, int(Ragdoll(base, tp)), int(g_pend.touched), MA::kPathNames[MA::kPathGame]);
            g_probes.Schedule(now, g_pend.target, MA::kPathGame, g_pend_wanted, hpNow);
            if (g_set.log && me) g_counter = {g_pend.target, me, now, now,
                (Native(ctx, base, N_HAS_CHAR_BEEN_DAMAGED_BY_CHAR, {me, g_pend.target, 0u}) & 0xFF) != 0};
            // VR bug 3 round 2: the game's own melee applied this hit (Niko's attack from the pressed action, as the pad's
            // punch); by-player 0 = the health fell without the player as the last damage entity -> the resend
            const MA::ResendWhy rw = MA::NeedResendGameHit(g_set.rag, g_set.attacker, by);
            const bool rn = rw != MA::kResendNone && g_resends.Arm(now, g_pend.target, rw);
            if (rw != MA::kResendNone) {
              if (rn) ++g_st.resendArmed[size_t(rw)];
              else ++g_st.resendRearmed;
            }
            if (g_set.log)
              HLOG("VR bug 3 hit ped %08X: route GAME (the game's melee, action %d, hand %d) | damage event GAME MELEE %s | "
                   "by-player %d | hp %d -> %d ragdoll %d | resend %s%s",
                   g_pend.target, g_set.meleeAction, g_pend.hand,
                   by ? "attacker player" : "attacker NOT the player (health fell only)", int(by), g_pend.hpBefore, hpNow,
                   int(Ragdoll(base, tp)), rw == MA::kResendNone ? "no" : rn ? "ARMED: " : "RE-ARMED: ",
                   rw == MA::kResendNone ? "" : MA::kResendWhyNames[rw]);
          } else if (vd == MG::kFallback) {
            ++g_st.mFallbacks;
            PedCand* v = nullptr;
            for (unsigned i = 0; i < g_ped_n; ++i)
              if (g_peds[i].handle == g_pend.target) v = &g_peds[i];
            HLOG("melee game missed ped %08X in %lld ms (hp %d -> %d): physics fallback%s", g_pend.target, after, g_pend.hpBefore,
                 hpNow, v ? "" : " impossible (not a candidate now)");
            if (v)
              ApplyPedPlan(ctx, base, g_pend.hand, *v, H::PlanFist(g_cfg, g_pend_speed, g_pend_dir, v->right), g_pend_dir,
                           g_pend_speed, g_pend_zone, "fist fallback", now);
          } else {
            ++g_st.mMisses;
            if (g_set.log) HLOG("melee miss ped %08X: no game hit in %lld ms, the VR fist did not touch it", g_pend.target, after);
          }
          g_pend = MG::Pending{};
        }
      }
    }
    RunKicks(ctx, base, now);
    // HCAR: a push episode ends 400 ms after its last push tick (one "push car" line: what the car did)
    for (unsigned i = 0; i < g_car_n; ++i) {
      CarCand& c = g_cars[i];
      if (!c.pushSince || now - c.pushLast < 400) continue;
      HLOG("push car %08X model %08X ticks %d edges %d impulse %.1f N s (gain %.1f type %d) moved %.3f m in %lld ms%s", c.handle,
           c.model, c.pushTicks, c.pushEdges, c.pushNs, g_set.pushGain, g_set.carFtype,
           c.m.ok ? (c.m.p - c.pushStartPos).length() : -1.f, (long long)(now - c.pushSince), g_set.dry ? " (DRY)" : "");
      c.pushSince = c.pushLast = 0;
      c.pushNs = 0;
      c.pushTicks = c.pushEdges = 0;
    }
    if (g_set.stop || g_set.doors || g_ht.kind) HcarPublish(now);
    else HcarUnpublish();
  }
  // VR bug 3 round 2 (F3b): an armed resend waits until its ped is up (no ragdoll / NM, no get-up task) for 250 ms (or 1 s
  // never down, 8 s cap), then the damage event with the player as the attacker is sent again through the game's damage
  // entry (EngineDamage, 1 hp; on this script-thread hook as every fist hit); the reaction probe restarts from it.
  for (size_t i = 0; i < g_resends.s.size(); ++i) {
    MA::ResendSlot& rs = g_resends.s[i];
    if (!rs.on) continue;
    const uint32_t pp = gta4_quest_vr::PedPointer(base, rs.ped);
    if (!pp) {
      ++g_st.resendOut[MA::kResendGone];
      HLOG("VR bug 3 resend ped %08X: gone %lld ms after the arm (%s)", rs.ped, (long long)(now - rs.t0),
           MA::kResendWhyNames[rs.why]);
      rs.on = false;
      continue;
    }
    g_resends.Step(int(i), now, Ragdoll(base, pp) || gta4_vr_loco::GettingUp(base, pp));
  }
  {
    MA::ResendDue dw = MA::kDueNot;
    // round 3: the attacker is the player ped resolved THIS tick (mePtr above). g_me / g_me_ptr / g_me_pos are written
    // only while the gate is open; with it closed (car, menu, not first person, ragdolled, dead, respawning) they are
    // the last open tick's and a recreated player leaves g_me_ptr dangling. Not valid: nothing is sent, a due slot is
    // kept (one "refused" line) and dropped at the 8 s cap.
    MA::ResendAttacker att = MA::kAttackerOk;
    if (g_resends.Due(now, &dw) >= 0) {
      const bool meDead = mePtr && (Native(ctx, base, N_IS_CHAR_DEAD, {me}) & 0xFF) != 0;
      att = MA::CheckResendAttacker(mePtr, g_me_ptr, gate, meDead);
    }
    if (att != MA::kAttackerOk) {
      for (int i = 0; i < int(g_resends.s.size()); ++i) {
        const MA::ResendSlot rs = g_resends.s[size_t(i)];
        const MA::ResendDue d = g_resends.DueOf(i, now);
        const MA::ResendHold h = g_resends.Hold(i, now);
        if (h == MA::kHoldFirst) ++g_st.resendHeld;
        else if (h == MA::kHoldDropped) ++g_st.resendOut[MA::kResendNoAttacker];
        if (h == MA::kHoldFirst || h == MA::kHoldDropped)
          HLOG("VR bug 3 resend ped %08X: refused: %s | %s %lld ms after the arm (%s) | player %08X ptr %08X stored %08X gate "
               "0x%02X | %s",
               rs.ped, MA::kResendAttackerNames[att], MA::kResendDueNames[d], (long long)(now - rs.t0),
               MA::kResendWhyNames[rs.why], me, mePtr, g_me_ptr, why,
               h == MA::kHoldDropped ? "dropped at the cap, not sent" : "held, not sent");
      }
    }
    for (int ri; att == MA::kAttackerOk && (ri = g_resends.Due(now, &dw)) >= 0;) {
      const MA::ResendSlot rs = g_resends.s[size_t(ri)];
      g_resends.s[size_t(ri)].on = false;
      const uint32_t pp = gta4_quest_vr::PedPointer(base, rs.ped);
      const bool dead = !pp || (Native(ctx, base, N_IS_CHAR_DEAD, {rs.ped}) & 0xFF) != 0;
      const uint32_t hpw = Scratch(ctx, 64);
      S32(base, hpw, 0);
      if (pp) Native(ctx, base, N_GET_CHAR_HEALTH, {rs.ped, hpw});
      const int hp0 = int(L32(base, hpw));
      MA::ResendOutcome out = g_set.dry ? MA::kResendDry : g_resends.Decide(now, rs.ped, dead, hp0, dw);
      int by = -1, hp1 = hp0;
      const int wanted = out == MA::kResendSent ? WantedLevel(ctx, base) : -1;
      if (out == MA::kResendSent) {
        const Mat m = EntityMatrix(base, pp);
        const Vec3 pos = m.ok ? m.p : g_me_pos;
        const Vec3 dir = R::normalized(pos - g_me_pos, {1, 0, 0});
        if (EngineDamage(ctx, base, mePtr, pp, MA::kResendDamage, pos, dir) != MA::kCallOk) {  // = g_me_ptr (att ok)
          out = MA::kResendRefused;
        } else {
          by = (Native(ctx, base, N_HAS_CHAR_BEEN_DAMAGED_BY_CHAR, {rs.ped, me, 0u}) & 0xFF) != 0;
          S32(base, hpw, 0);
          Native(ctx, base, N_GET_CHAR_HEALTH, {rs.ped, hpw});
          hp1 = int(L32(base, hpw));
          ++g_st.dmgPath[MA::kPathResend];
          g_probes.Schedule(now, rs.ped, MA::kPathResend, wanted, hp1);
        }
      }
      ++g_st.resendOut[size_t(out)];
      // round 3: basis = the decision's health rule (>= 100 hp any due; below only when seen up)
      HLOG("VR bug 3 resend ped %08X: %s | %s %lld ms after the arm (%s), last down %lld ms after it | basis=%s | "
           "damage event %s | by-player %d hp %d -> %d",
           rs.ped, MA::kResendOutcomeNames[out], MA::kResendDueNames[dw], (long long)(now - rs.t0),
           MA::kResendWhyNames[rs.why], (long long)(rs.down_ms ? rs.down_ms - rs.t0 : -1),
           (dead || !(hp0 > MA::kResendMinHp)) ? "-" : MA::kResendBasisNames[MA::ResendBasisOf(hp0, dw)],
           out == MA::kResendSent ? "SENT attacker player (engine damage, 1 hp)" : "not sent", by, hp0, hp1);
    }
  }
  if (g_counter.ped && now >= g_counter.next) {
    auto& w = g_counter;
    if (!mePtr || w.player != me || !gta4_quest_vr::PedPointer(base, w.ped)) {
      w = {};
    } else {
      const bool from = (Native(ctx, base, N_HAS_CHAR_BEEN_DAMAGED_BY_CHAR, {me, w.ped, 0u}) & 0xFF) != 0;
      if ((from && !w.baseline) || now - w.start >= 10000) {
        HLOG("melee counter ped %08X player %08X after %lld ms: new damage source %d baseline %d",
             w.ped, me, (long long)(now - w.start), int(from && !w.baseline), int(w.baseline));
        w = {};
      } else {
        w.next = now + 200;
        w.baseline = from;
      }
    }
  }
  // VR MELEE AI: the reaction probe 1.5 s after a hit with the player as the attacker (or a game melee hit) - what the
  // victim's AI did (fight / flee / melee / none) and the player's wanted level, for the headset check VR bug 3: a
  // probe waits until its victim is back on its feet (no ragdoll / NM, no get-up task), max 8 s after the hit
  for (size_t i = 0; i < g_probes.p.size(); ++i) {
    const MA::Probe& pr = g_probes.p[i];
    if (!pr.on) continue;
    const uint32_t pp = gta4_quest_vr::PedPointer(base, pr.ped);
    if (pp && (Ragdoll(base, pp) || gta4_vr_loco::GettingUp(base, pp))) g_probes.Hold(int(i), now, true);
  }
  for (int pi; (pi = g_probes.Due(now)) >= 0;) {
    MA::Probe& pr = g_probes.p[size_t(pi)];
    pr.on = false;
    if (!gta4_quest_vr::PedPointer(base, pr.ped)) {
      HLOG("melee react ped %08X: gone %lld ms after the hit (%s)", pr.ped, (long long)(now - pr.t0), MA::kPathNames[pr.path]);
      continue;
    }
    const bool dead = (Native(ctx, base, N_IS_CHAR_DEAD, {pr.ped}) & 0xFF) != 0;
    const bool melee = !dead && (Native(ctx, base, N_IS_CHAR_IN_MELEE_COMBAT, {pr.ped}) & 0xFF) != 0;
    const bool combat = !dead && (Native(ctx, base, N_IS_PED_IN_COMBAT, {pr.ped}) & 0xFF) != 0;
    const bool flee = !dead && (Native(ctx, base, N_IS_PED_FLEEING, {pr.ped}) & 0xFF) != 0;
    const bool by = me && (Native(ctx, base, N_HAS_CHAR_BEEN_DAMAGED_BY_CHAR, {pr.ped, me, 0u}) & 0xFF) != 0;
    const uint32_t hpw = Scratch(ctx, 64);
    S32(base, hpw, 0);
    Native(ctx, base, N_GET_CHAR_HEALTH, {pr.ped, hpw});
    const int hpNow = int(L32(base, hpw));
    const int wanted = WantedLevel(ctx, base);
    const MA::React r = MA::ReactOf(dead, melee, combat, flee);
    ++g_st.react[size_t(r)];
    // Give the normal fight / flee decision priority. Only an idle,
    // uninjured ambient pedestrian struck by this player may retaliate.
    if (r == MA::kReactNone && pr.path == MA::kPathPlayer && by && gate && me && mePtr && mePtr == g_me_ptr &&
        !g_set.dry && hpNow > 0 && now - pr.t0 <= MA::kProbeMaxMs) {
      const uint32_t ped = gta4_quest_vr::PedPointer(base, pr.ped);
      const Mat m = ped ? EntityMatrix(base, ped) : Mat{};
      if (m.ok && (m.p - g_me_pos).length() <= 4.f && !Ragdoll(base, ped) && !gta4_vr_loco::GettingUp(base, ped) &&
          !(Native(ctx, base, N_IS_PED_A_MISSION_PED, {pr.ped}) & 0xff) &&
          !(Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {pr.ped}) & 0xff) &&
          !(Native(ctx, base, N_IS_CHAR_INJURED, {pr.ped}) & 0xff)) {
        Native(ctx, base, N_TASK_COMBAT, {pr.ped, me});
        HLOG("melee react ped %08X idle after player damage: TASK_COMBAT", pr.ped);
      }
    }
    HLOG("melee react ped %08X %lld ms after the hit (%s): %s | combat %d flee %d melee %d dead %d ragdoll %d hp %d -> %d "
         "by-player %d | wanted %d -> %d | up %lld ms after the hit (rag rule %s)",
         pr.ped, (long long)(now - pr.t0), MA::kPathNames[pr.path], MA::kReactNames[r], int(combat), int(flee), int(melee),
         int(dead), int(Ragdoll(base, gta4_quest_vr::PedPointer(base, pr.ped))), pr.hp, hpNow, int(by), pr.wanted, wanted,
         (long long)(pr.down_ms ? pr.down_ms - pr.t0 : 0), MA::kRagRuleNames[g_set.rag]);
  }
  for (auto& gv : g_glass_verify) {
    const int st = gv.Due(now);
    if (st < 0) continue;
    const Pool vp = ReadPool(base, kVehPool, 4096);
    const uint32_t vi = gv.car >> 8;
    const bool live = vp.ok && vi < vp.count && base[vp.flags + vi] == (gv.car & 0xFF);  // the handle still names the car
    const bool dead = !live || (Native(ctx, base, N_IS_CAR_DEAD, {gv.car}) & 0xFF) != 0;
    const int in = dead ? -1
                   : gv.window >= 4 ? int(ScreenIntact(ctx, base, VehPtr(base, gv.car), gv.window - 4))  // HCAR screens
                                    : int(Native(ctx, base, N_IS_VEH_WINDOW_INTACT, {gv.car, uint32_t(gv.window)}) & 0xFF);
    HLOG("glass verify car %08X window %d after %d ms intact %d%s", gv.car, gv.window, H::kGlassVerifyMs[size_t(st)], in,
         dead ? " (car dead / gone)" : "");
    if (in == 0) gv = {};
    else gv.Advance();
  }
  const double cost = ThreadCpuUs() - c0;
  g_st.cpuUs += cost;
  g_st.cpuMax = std::max(g_st.cpuMax, cost);
  static bool tablesLogged = false;
  if (!tablesLogged && (g_set.stop || g_set.push || g_set.doors)) {  // once: the engine tables the HCAR glue relies on
    tablesLogged = true;
    HLOG("hcar tables: door->component %u %u %u %u %u %u | window->component %u %u %u %u %u %u %u %u", L32(base, kDoorTable),
         L32(base, kDoorTable + 4), L32(base, kDoorTable + 8), L32(base, kDoorTable + 12), L32(base, kDoorTable + 16),
         L32(base, kDoorTable + 20), L32(base, HC::kWindowTable), L32(base, HC::kWindowTable + 4), L32(base, HC::kWindowTable + 8),
         L32(base, HC::kWindowTable + 12), L32(base, HC::kWindowTable + 16), L32(base, HC::kWindowTable + 20),
         L32(base, HC::kWindowTable + 24), L32(base, HC::kWindowTable + 28));
  }
  if (now >= g_next_log) {
    g_next_log = now + 5000;
    {  // HCAR 5 s line: the script side (published scenes, push, doors, screens) and the IK side (ClipIkHands counters)
      const auto ld = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
      uint32_t ik[2][6];
      for (int h = 0; h < 2; ++h) {
        ik[h][0] = ld(g_hik.seen[h]);
        ik[h][1] = ld(g_hik.clipped[h]);
        ik[h][2] = ld(g_hik.maxMm[h]);
        ik[h][3] = ld(g_hik.peds[h]);
        ik[h][4] = ld(g_hik.passes[h]);
        ik[h][5] = ld(g_hik.grabs[h]);
      }
      HLOG("hcar stop %d push %d doors %d | pub %llu cars %llu peds %llu | ik L seen %u clipped %u max %u mm peds %u passes %u "
           "grabs %u | R seen %u clipped %u max %u mm peds %u passes %u grabs %u | no-scene %u | push ticks %llu edges %llu "
           "%.1f N s | door grab %llu move %llu release %llu shut %llu locked %llu lost %llu hover %llu forced %llu push %llu | screens %llu refused %llu",
           g_set.stop, int(g_set.push), int(g_set.doors), (unsigned long long)g_st.pubs, (unsigned long long)g_st.pubCars,
           (unsigned long long)g_st.pubPeds, ik[0][0], ik[0][1], ik[0][2], ik[0][3], ik[0][4], ik[0][5], ik[1][0], ik[1][1],
           ik[1][2], ik[1][3], ik[1][4], ik[1][5], ld(g_hik.noScene), (unsigned long long)g_st.pushTicks,
           (unsigned long long)g_st.pushEdges, g_st.pushNs, (unsigned long long)g_st.doorGrabs, (unsigned long long)g_st.doorMoves,
           (unsigned long long)g_st.doorRel, (unsigned long long)g_st.doorShut, (unsigned long long)g_st.doorLocked,
           (unsigned long long)g_st.doorLost, (unsigned long long)g_st.doorHover, (unsigned long long)g_st.doorForced,
           (unsigned long long)g_st.doorPush, (unsigned long long)g_st.screens, (unsigned long long)g_st.screenRefused);
    }
    if (g_wh.hand >= 0 || g_wh.strikes || g_wh.cars) {
      const MW::Learner& ln = g_wh.learn[size_t(g_wh.hand == 0 ? 0 : 1)][size_t(std::clamp(g_wh.type, 0, 3))];
      HLOG("weapon stat %s hand %d shaft %s %.2f m | max tip %.1f m/s | ped strikes %u car %u too slow %u refused %u",
           MW::Name(g_wh.type), g_wh.hand, ln.shaft.ok ? "measured" : "default",
           ln.shaft.ok ? ln.shaft.Length() : MW::ProfileOf(g_wh.type).length, g_wh.maxMps, g_wh.strikes, g_wh.cars, g_wh.slow,
           g_wh.refused);
      g_wh.strikes = g_wh.cars = g_wh.slow = g_wh.refused = 0;
      g_wh.maxMps = 0;
    }
    HLOG("melee route %s action %d fallback %d press-push %d weapon %d | swings %llu presses %llu no-target %llu refused %llu "
         "vr-touched %llu | game hits %llu fallbacks %llu misses %llu | press pushes %llu | replay merges %llu skipped %llu",
         g_set.melee == MG::kRouteGame ? "GAME" : "PHYSICS", g_set.meleeAction, int(g_set.meleeFallback), int(g_set.pressPush),
         g_weapon, (unsigned long long)g_st.mSwings, (unsigned long long)g_st.mPresses, (unsigned long long)g_st.mNoTarget,
         (unsigned long long)g_st.mRefused, (unsigned long long)g_st.mTouched, (unsigned long long)g_st.mGameHits,
         (unsigned long long)g_st.mFallbacks, (unsigned long long)g_st.mMisses, (unsigned long long)g_st.pressPushes,
         (unsigned long long)MG::g_merges.exchange(0, std::memory_order_relaxed),
         (unsigned long long)MG::g_skipped_user.exchange(0, std::memory_order_relaxed));
    // VR MELEE AI: how the fist damage was applied and what the AI did (react = the 1.5 s probes)
    HLOG("melee damage attacker %s | game-melee %llu player-damage %llu script-no-attacker %llu refused %llu corpse %llu | "
         "by-player %llu | react fight %llu flee %llu melee %llu dead %llu none %llu | rag rule %s scripted %llu engine %llu "
         "already %llu | resend armed punch %llu open-hand %llu game %llu re-armed %llu: sent %llu dead %llu low-hp %llu "
         "hurt-not-up %llu gap %llu gone %llu refused %llu dry %llu | attacker held %llu dropped %llu",
         g_set.attacker == MA::kDamagePlayer ? "PLAYER" : "NONE (DAMAGE_CHAR)", (unsigned long long)g_st.dmgPath[MA::kPathGame],
         (unsigned long long)g_st.dmgPath[MA::kPathPlayer], (unsigned long long)g_st.dmgPath[MA::kPathScript],
         (unsigned long long)g_st.dmgRefused, (unsigned long long)g_st.dmgDeadSkip, (unsigned long long)g_st.byPlayer,
         (unsigned long long)g_st.react[MA::kReactFight], (unsigned long long)g_st.react[MA::kReactFlee],
         (unsigned long long)g_st.react[MA::kReactMelee], (unsigned long long)g_st.react[MA::kReactDead],
         (unsigned long long)g_st.react[MA::kReactNone], MA::kRagRuleNames[g_set.rag],
         (unsigned long long)g_st.rag[MA::kRagForced], (unsigned long long)g_st.rag[MA::kRagLeftToEngine],
         (unsigned long long)g_st.rag[MA::kRagAlready], (unsigned long long)g_st.resendArmed[MA::kResendPunch],
         (unsigned long long)g_st.resendArmed[MA::kResendOpenHand], (unsigned long long)g_st.resendArmed[MA::kResendGameNoAttacker],
         (unsigned long long)g_st.resendRearmed, (unsigned long long)g_st.resendOut[MA::kResendSent],
         (unsigned long long)g_st.resendOut[MA::kResendDead], (unsigned long long)g_st.resendOut[MA::kResendLowHp],
         (unsigned long long)g_st.resendOut[MA::kResendHurtNotUp], (unsigned long long)g_st.resendOut[MA::kResendGap], (unsigned long long)g_st.resendOut[MA::kResendGone],
         (unsigned long long)g_st.resendOut[MA::kResendRefused], (unsigned long long)g_st.resendOut[MA::kResendDry],
         (unsigned long long)g_st.resendHeld, (unsigned long long)g_st.resendOut[MA::kResendNoAttacker]);
    const double n = double(std::max<uint64_t>(g_st.ticks, 1));
    HLOG("stat mode %d dry %d gate-ticks %llu/%llu cpu avg %.1f us max %.1f us (scan %.1f us total) scans %llu pools %u/%u/%u "
         "seen peds %llu cars %llu objs %llu | cand %u/%u/%u bodies %llu strikes %llu touches %llu glass %llu props %llu "
         "kicks %llu dropped %llu refused %llu weapon %d closed-why 0x%02X",
         g_set.mode, int(g_set.dry), (unsigned long long)g_st.active, (unsigned long long)g_st.ticks, g_st.cpuUs / n, g_st.cpuMax,
         g_st.scanUs, (unsigned long long)g_st.scans, g_st.poolPeds, g_st.poolCars, g_st.poolObjs,
         (unsigned long long)g_st.pedsSeen, (unsigned long long)g_st.carsSeen, (unsigned long long)g_st.objsSeen, g_ped_n,
         g_car_n, g_obj_n, (unsigned long long)g_st.bodies, (unsigned long long)g_st.strikes, (unsigned long long)g_st.touches,
         (unsigned long long)g_st.glass, (unsigned long long)g_st.props, (unsigned long long)g_st.kicks,
         (unsigned long long)g_st.kicksDropped, (unsigned long long)g_st.refused, g_weapon, g_st.closedWhy);
    g_st = Stats{};
  }
}

// HCAR on the skeleton thread (gta4_vr_arm_rdr.inc ArmRdrFoot, before sup::RunArms): each free hand's grip target is
// clipped against the published cars (oriented hull) and ped bodies (RDR1 pushOut), then drawn through RDR1 visualPlane
// (leash .40 m, 30 ms, lift 6 mm). The car matrices are re-read here (the car moved since the script tick), kept only if
// orthonormal and within 3 m of the published one. A held door draws the hand at its handle (RDR1 grabVisual).
namespace gta4_vr_hcar_link {
unsigned ClipIkHands(const uint8_t* base, const bool freeHand[2], const float chest[3], IkHand hands[2]) {
  static std::array<HC::HandMem, 2> mem{};
  static int64_t lastMs = 0, nextTestLog = 0;
  HC::Scene sc;
  std::array<uint32_t, HC::kMaxCars> ptr{};
  std::array<bool, 2> grabOn{};
  std::array<HC::V3, 2> grab{};
  bool live = false, testOn = false;
  int64_t ms = 0;
  HC::V3 testGrip{};
  HC::Rows testRows{};
  float testGripValue = 0;
  {
    std::lock_guard<std::mutex> lock(g_pub.mu);
    live = g_pub.live;
    if (live) {
      sc = g_pub.scene;
      ptr = g_pub.ptr;
      grabOn = g_pub.grabOn;
      grab = g_pub.grab;
      ms = g_pub.ms;
      testOn = g_pub.testOn;
      testGrip = g_pub.testGrip;
      testRows = g_pub.testRows;
      testGripValue = g_pub.testGripValue;
    }
  }
  const int64_t now = NowMs();
  const float dtS = lastMs ? std::clamp(float(now - lastMs) * 1e-3f, 0.f, .2f) : 0.f;
  lastMs = now;
  if (!live || now - ms > 300) {
    if (g_mode.load(std::memory_order_relaxed)) g_hik.noScene.fetch_add(1, std::memory_order_relaxed);
    mem = {};
    return 0;
  }
  if (testOn) {  // the unattended test's right hand (the controllers lie untracked on the charger)
    const HC::GripAxes ax = HC::AxesFromRows(testRows, true);
    IkHand& r = hands[1];
    r.valid = true;
    for (int k = 0; k < 3; ++k) {
      r.pos[k] = testGrip[size_t(k)];
      r.x[k] = ax.x[size_t(k)];
      r.y[k] = ax.y[size_t(k)];
      r.z[k] = ax.z[size_t(k)];
    }
    r.grip = testGripValue;
  }
  for (unsigned i = 0; i < sc.nCars; ++i) {
    const Mat m = EntityMatrix(base, ptr[i]);
    const HC::Frame f = HFrame(m);
    if (f.ok && HC::Orthonormal(f) && HC::v::length(HC::Sub(f.p, sc.cars[i].m.p)) < 3.f) sc.cars[i].m = f;
  }
  sc.pedAgeS = float(now - ms) * 1e-3f;
  const HC::V3 ch{chest[0], chest[1], chest[2]};
  unsigned changed = testOn ? 2u : 0u;
  for (int h = 0; h < 2; ++h) {
    IkHand& hd = hands[h];
    if (!hd.valid || !(freeHand[h] || (h == 1 && testOn))) {
      mem[size_t(h)] = HC::HandMem{};
      continue;
    }
    g_hik.seen[h].fetch_add(1, std::memory_order_relaxed);
    const HC::V3 raw{hd.pos[0], hd.pos[1], hd.pos[2]};
    const HC::Rows rows = HC::PalmRows({hd.x[0], hd.x[1], hd.x[2]}, {hd.y[0], hd.y[1], hd.y[2]}, {hd.z[0], hd.z[1], hd.z[2]}, h == 1);
    const HC::ClipOut o = HC::ClipHand(sc, mem[size_t(h)], raw, rows, hd.grip >= .5f, ch, dtS, grabOn[size_t(h)] ? &grab[size_t(h)] : nullptr,
                                       g_hcl);
    if (o.grab) g_hik.grabs[h].fetch_add(1, std::memory_order_relaxed);
    if (o.passed) g_hik.passes[h].fetch_add(1, std::memory_order_relaxed);
    if (o.ped >= 0) g_hik.peds[h].fetch_add(1, std::memory_order_relaxed);
    const uint32_t mm = uint32_t(std::min(o.rawDepth, 10.f) * 1000.f);
    if (mm > g_hik.maxMm[h].load(std::memory_order_relaxed)) g_hik.maxMm[h].store(mm, std::memory_order_relaxed);
    if (HC::v::length(o.offset) > 0.f) changed |= 1u << h;
    if (HC::v::length(o.offset) > .002f) {
      g_hik.clipped[h].fetch_add(1, std::memory_order_relaxed);
    }
    for (int k = 0; k < 3; ++k) hd.pos[k] += o.offset[size_t(k)];
    if (testOn && h == 1 && now >= nextTestLog) {
      nextTestLog = now + 1000;
      HLOG("hcar test ik: right raw %.2f %.2f %.2f depth %.3f m (car %d face %d piece %d / ped %d %.3f m) offset %.3f m -> "
           "drawn %.2f %.2f %.2f passed %u grab %d",
           raw[0], raw[1], raw[2], o.rawDepth, o.car, o.face, o.piece, o.ped, o.pedDepth, HC::v::length(o.offset), hd.pos[0],
           hd.pos[1], hd.pos[2], o.passed, int(o.grab));
    }
  }
  return changed;
}
}  // namespace gta4_vr_hcar_link
