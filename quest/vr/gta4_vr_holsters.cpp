// WPN P1 HOLSTERS: RDR1 VR's body holsters on GTA IV. The brain (zones, HOLD, haptics, game-draw adoption) is
// quest/vr/gta4_vr_holsters_logic.h (host-tested); this file is the glue on the game's script thread (the
// IS_PLAYER_PLAYING post-hook in gta4_vr_cheats.cpp, as C8):
//  - input: ReadHeadPose() (head in OpenXR LOCAL, the Touch grip poses in its VIEW space -> LOCAL), GetGripTrigger, the
//    left stick (body yaw), the recenter epoch, the VR menu; once per VR camera frame (g_hands.serial);
//  - the inventory read from the player's CPed (verified in the generated code):
//      inventory = ped+640 (GET_CURRENT_CHAR_WEAPON sub_82581CB8 -> sub_82580748: r3 = ped+640, slot = *(inv), weapon =
//      *(inv + 36 + 8*slot)); the slot walk sub_823D52D0: 11 slots, type at inv+36+8*s (<= 0 = empty), u16 ammo at
//      inv+40+8*s, drawable when ammo != 0 or weapon info +12 == 1 (info = sub_82299AD0(type) = 0x82CB8AB0 + 272*type,
//      types >= 60 -> type 0's);
//  - the draw / put away: SET_CURRENT_CHAR_WEAPON(ped, type, 1) sub_82581390 (3 args, bool = arg != 0: cntlzw/xori;
//      -> sub_82580678: selects only when *(ped+676+8*slot(info)) == type, instant -> sub_823D7D10); unarmed = type 0
//      (WEAPON_UNARMED), as the game's scripts put a weapon away;
//  - the native switching block: BLOCK_PED_WEAPON_SWITCHING(ped, bool) sub_825C9080 (ped+564 bit 0 = arg != 0); set while
//    the holsters own the selection (on foot, control), released when they stop; a block we did not set (a mission
//    script's) is respected: the holsters refuse draws while it holds (reason SCRIPT_BLOCK in the stat line);
//  - the grip mask: quest_xr::SetHolsterGrip(3) while HOLSTERS is on and the player is on foot (no vehicle): the grips
//    are the holster grips, never LB / RB (quest_xr.cpp TouchPad);
//  - haptics: quest_xr::Pulse(hand, amp, ms).
// Which class hangs where: VR menu HOLSTERS (gta4_vr_holsters_layout.h; one row per body place), read once a second as the
// packed Setting("holster_layout"); the weapon types owned now go back to the menu (SetHolsterWeapons: the names in it).
// Switch: VR menu HOLSTERS > HOLSTERS (key holsters, OFF / ON, default ON = RDR1 VrSettings.h:85), WEAPON GRIP (weapon_grip,
// HOLD / TOGGLE, default HOLD = VrSettings.h:86). debug.gta4.vr_holsters 0/1 and debug.gta4.vr_holsters_grip 0/1 win.
// Unattended test: debug.gta4.vr_holsters_test "<SOCKET>[:L]" (HANDGUN, SMG, MELEE, THROWN, RIFLE, SHOTGUN, SNIPER, HEAVY;
// :L = the left hand) drives the brain's input for that hand only (the visible hand stays the controller): 0.4 s at the
// socket open, 1.2 s squeezed there (draw), 1.4 s squeezed 35 cm in front of the chest (held), 1.5 s open there (HOLD put
// away), then "WPN test ... done" with what the engine had in the hand at each step. A value set before the launch is
// ignored until it changes (quest_test_prop.h LaunchBaseline).
// Log (tag GTA4VR): "WPN holsters ..." every 5 s, "WPN draw / putaway / refuse / adopt ..." per engine command (at most 24
// per 5 s), "WPN test ..." phase lines.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>

#include <android/log.h>
#include <sys/system_properties.h>

#include "gta4_init.h"
#include "gta4_vr_arm_body.h"      // WPN P4: TwoHandedWeapon (the gate)
#include "gta4_vr_arm_wfollow.h"  // WPN P2: g_left_hold (the weapon placed on the left wrist)
#include "gta4_vr_hands_car.h"    // DoorClaim: a squeeze at a car door is not a draw
#include "gta4_vr_climb_grip.h"  // CLIMB BY HAND: ReservedHands
#include "gta4_vr_holsters_logic.h"
#include "quest_hud.h"
#include "gta4_vr_player.h"
#include "gta4_vr_weapon.h"  // WPN P2: g_shoot_hand (the never-from-the-centre hand ray)
#include "quest_hand_inject.h"  // HandInjectSeek (the scripted ground pickup)
#include "quest_head.h"
#include "quest_menu.h"
#include "quest_test_prop.h"

// gta4_vr_ik.cpp (render check for the probe): the weapon object and both wrist globals now.
bool Gta4VrWeaponWhere(const uint8_t* base, float obj[3], float rw[3], float lw[3]);
void Gta4VrWeaponScan(const uint8_t* base, char* out, size_t n);

namespace {

namespace HS = gta4_vr_holsters;
using GuestFn = void (*)(PPCContext&, uint8_t*);

#define WLOG(...) __android_log_print(ANDROID_LOG_WARN, "GTA4VR", __VA_ARGS__)

// ---- guest memory and native calls (gta4_vr_hands.cpp / gta4_vr_cheats.cpp pattern) ----
uint32_t L32(const uint8_t* base, uint32_t a) {
  if (a < 0x10000u || a >= 0xFFFF0000u) return 0;
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}
uint32_t L16(const uint8_t* base, uint32_t a) {
  if (a < 0x10000u || a >= 0xFFFF0000u) return 0;
  uint16_t v;
  std::memcpy(&v, base + a, 2);
  return __builtin_bswap16(v);
}
void S32(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
}
uint32_t FrameBase(const PPCContext& ctx) { return (ctx.r1.u32 - 1024u) & ~15u; }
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
#define N_SET_CURRENT_CHAR_WEAPON sub_82581390     // (ped, weapon, bool instant) -> sub_82580678
#define N_BLOCK_PED_WEAPON_SWITCHING sub_825C9080  // (ped, bool) -> ped+564 bit 0
// WPN P3: (x, y, z, float* z) -> bool: lfs f1/f2/f3 = args 0..2, arg 3 the out pointer, bl sub_82363158, stfs f1 -> *out,
// the result word = r10 (generated sub_825D51D0; GET_GROUND_Z_FOR_3D_COORD as gta4_vr_hands.cpp names it)
#define N_GET_GROUND_Z_FOR_3D_COORD sub_825D51D0

constexpr uint32_t kInv = 640, kInvSlots = 36, kSlotCount = 11, kBlockWord = 564;
constexpr uint32_t kWeaponInfo = 0x82CB8AB0u, kWeaponInfoSize = 272;

int64_t g_next_probe = 0;
char g_probe_script[48] = {};  // The script the probe saw last (a new one unarms the player first)  // earlier: the WPN probe line (only while debug.gta4.xr_hand_script runs)
int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
uint64_t NowNs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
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

// ---- state (script thread only) ----
HS::Brain g_brain;
HS::Engine g_eng;
HS::Config g_cfg;
bool g_was_on = false;
bool g_dual = true;  // WPN P2 DUAL WIELD (hand-to-hand transfer)
bool g_two = true;   // WPN P4 TWO HAND AIM (the foregrip beats a transfer; the earlier version reads the same row / prop)
// WPN P3 THROW WEAPON (gta4_vr_holsters_toss.h): the flight, the LOCAL -> world map of the last frame, the mover velocity
gta4_vr_toss::Machine g_toss;
bool g_map_ok = false;
gta4_vr_toss::M3 g_map{};
gta4_vr_toss::V3 g_origin{}, g_mover{};
uint64_t g_origin_ns = 0;
gta4_vr_toss::V3 g_hand_world[2]{};  // The hands this frame (world), for Launch::grip
bool g_hand_world_ok[2]{};
uint32_t g_toss_logs = 0;
uint64_t g_tape_read = 0, g_tape_fed = 0;  // The XR-rate tape (gta4_vr_weapon::g_hand_tape) taken / fed
int64_t g_next_settings = 0, g_next_stat = 0;
uint64_t g_last_serial = 0;
bool g_our_block = false;  // BLOCK_PED_WEAPON_SWITCHING(ped, 1) is ours
uint32_t g_block_ped = 0;
unsigned g_grip_mask = 0;
bool g_left_was = false;
int g_cmd_logs = 0;
quest_test_prop::LaunchBaseline g_base_test;
std::string g_test_value;

struct Inventory {
  uint32_t owned = 0, grabbable = 0;
  std::array<int, HS::kSockets> type{};  // weapon type per socket (0 = none)
  int currentType = 0, currentSocket = -1;
  bool armed = false;
  bool scriptBlock = false, blockBit = false;
};

std::array<int, HS::kSockets> g_menu_types{{-1, -1, -1, -1, -1, -1, -1, -1}};  // the types the menu shows (-1 = not sent)

Inventory ReadInventory(const uint8_t* base, uint32_t ped) {
  Inventory v;
  if (!ped) return v;
  const uint32_t inv = ped + kInv;
  for (uint32_t s = 0; s < kSlotCount; ++s) {
    const int type = int(L32(base, inv + kInvSlots + 8 * s));
    if (type <= 0) continue;
    const int k = HS::TypeSocket(type);
    if (k < 0) continue;
    const uint32_t ammo = L16(base, inv + kInvSlots + 8 * s + 4);
    const uint32_t info = kWeaponInfo + kWeaponInfoSize * uint32_t(type < 60 ? type : 0);
    v.owned |= 1u << unsigned(k);
    v.type[size_t(k)] = type;
    if (ammo != 0 || L32(base, info + 12) == 1) v.grabbable |= 1u << unsigned(k);
  }
  const uint32_t cur = L32(base, inv);
  v.currentType = cur < kSlotCount ? int(L32(base, inv + kInvSlots + 8 * cur)) : 0;
  v.armed = v.currentType > 0;
  v.currentSocket = v.armed ? HS::TypeSocket(v.currentType) : -1;
  v.blockBit = (L32(base, ped + kBlockWord) & 1u) != 0;
  return v;
}

// ---- the unattended test (debug.gta4.vr_holsters_test) ----
struct Test {
  bool active = false;
  int socket = -1, hand = 1, phase = -1;
  int expect = -1;  // the socket the hand at `socket`'s centre draws (HS::CrossDrawSocket, fixed at the end of phase 0)
  bool two = false;     //  ":2H": while held in front the LEFT hand squeezes 40 cm along the barrel (foregrip)
  uint64_t supports0 = 0;
  int supportAt2 = -2;
  int64_t start = 0;
  int typeAt[4] = {-1, -1, -1, -1};
  bool armedAt[4] = {};
} g_test;
constexpr int64_t kTestPhaseEnd[4] = {400, 1600, 3000, 4500};
const char* const kTestPhase[4] = {"at socket open", "squeezed at socket", "held in front", "opened in front"};

int SocketByName(const std::string& n) {
  for (int k = 0; k < HS::kSockets; ++k)
    if (n == HS::kSpecs[size_t(k)].name) return k;
  return -1;
}

void Settings(int64_t now) {
  if (now < g_next_settings) return;
  g_next_settings = now + 1000;
  const int p = PropInt("debug.gta4.vr_holsters", -1, 0, 1);
  g_cfg.enabled = (p >= 0 ? p : std::clamp(quest_xr::menu::Setting("holsters", 1), 0, 1)) != 0;
  const int g = PropInt("debug.gta4.vr_holsters_grip", -1, 0, 1);
  g_cfg.grip = (g >= 0 ? g : std::clamp(quest_xr::menu::Setting("weapon_grip", 0), 0, 1)) ? HS::GripMode::Toggle
                                                                                         : HS::GripMode::Hold;
  const int d = PropInt("debug.gta4.vr_holsters_dual", -1, 0, 1);
  g_dual = (d >= 0 ? d : std::clamp(quest_xr::menu::Setting("dual_wield", 1), 0, 1)) != 0;
  const int tw = PropInt("debug.gta4.vr_holsters_toss", -1, 0, 1);  // WPN P3 THROW WEAPON (RDR1 VrSettings.h:113 ON)
  g_cfg.toss = (tw >= 0 ? tw : std::clamp(quest_xr::menu::Setting("throw_weapon", 1), 0, 1)) != 0;
  {  // HOLSTERS page: the class at each body place (AUTO resolved by the menu from the owned weapons)
    const HS::Layout l = HS::Unpack(quest_xr::menu::Setting("holster_layout", HS::Pack(HS::kNoLayout)));
    if (!(l == g_cfg.layout)) {
      g_cfg.layout = l;
      std::string text;
      for (const HS::PlaceRow& r : HS::kPlaceRows)
        text += std::string(text.empty() ? "" : ", ") + r.label + " " + HS::kOptionNames[size_t(HS::OptionOf(l.classAt(r.place)))];
      for (int k = 0; k < HS::kSockets; ++k)
        if (g_menu_types[size_t(k)] > 0 && l.placeOf(k) < 0) text += std::string(", no place: ") + HS::SocketName(k);
      WLOG("WPN holsters layout: %s", text.c_str());
    }
  }
  // A deviation from RDR1: every held weapon is thrown / dropped on release (not only the pistol); 0 = RDR1 (long
  // guns back to the holster)
  g_cfg.throwAll = PropInt("debug.gta4.vr_throw_all", 1, 0, 1) != 0;
  // 0 = BACK LAST (one back zone = the last long gun held; open-close at the back flips to the other), 1 (default) = the
  // left / right back by side
  {
    const bool last = PropInt("debug.gta4.vr_holsters_back", 1, 0, 1) == 0;
    if (last != g_cfg.backLast) WLOG("WPN holsters back: %s", last ? "LAST (one zone: the last long gun, open-close = next)"
                                                                  : "SHOULDER (left / right)");
    g_cfg.backLast = last;
  }
  const int th = PropInt("debug.gta4.vr_arm_2h", -1, 0, 1000000);  // = gta4_vr_arm_rdr.inc ArmRdrProp: the prop wins
  g_two = (th >= 0 ? th : std::clamp(quest_xr::menu::Setting("two_hand", 1), 0, 1)) != 0;
  const std::string t = g_base_test.Filter(Prop("debug.gta4.vr_holsters_test"));
  if (g_base_test.IgnoredNow())
    WLOG("WPN baseline: vr_holsters_test '%s' was set before this launch - ignored (set a NEW value)",
         g_base_test.Base().c_str());
  if (t != g_test_value) {
    g_test_value = t;
    const size_t c = t.find(':');
    const int k = SocketByName(t.substr(0, c));
    g_test = Test{};
    if (k >= 0) {
      g_test.active = true;
      g_test.socket = k;
      // the hand: :L / :R; none = the left one for a weapon at the left hip, else the right one
      const std::string hs = c != std::string::npos ? t.substr(c + 1) : std::string();
      g_test.two = hs == "2H";
      g_test.hand = hs == "L" ? 0 : hs == "R" || g_test.two ? 1 : g_cfg.layout.placeOf(k) == HS::kPlaceLeftHip ? 0 : 1;
      g_test.expect = k;
      g_test.start = now;
      if (g_cfg.layout.placeOf(k) < 0) {
        g_test.active = false;
        WLOG("WPN test %s: this weapon has no place now - not started", HS::SocketName(k));
      } else {
        WLOG("WPN test %s hand %c start", HS::SocketName(k), g_test.hand ? 'R' : 'L');
      }
    } else if (!t.empty()) {
      WLOG("WPN test '%s': unknown socket (HANDGUN SMG MELEE THROWN RIFLE SHOTGUN SNIPER HEAVY [:L|:R|:2H])", t.c_str());
    }
  }
}

HS::V3 V(const float* p) { return {p[0], p[1], p[2]}; }
HS::Q Qv(const float* q) { return {q[0], q[1], q[2], q[3]}; }

void SetBlock(PPCContext& ctx, uint8_t* base, uint32_t me, bool on) {
  Native(ctx, base, N_BLOCK_PED_WEAPON_SWITCHING, {me, on ? 1u : 0u});
}

// ---- WPN P3 THROW WEAPON (the engine side of gta4_vr_holsters_toss.h) ----
uint32_t Bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
float LF(const uint8_t* base, uint32_t a) {
  const uint32_t u = L32(base, a);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
// The map ground under (x, y) from zFrom (GET_GROUND_Z_FOR_3D_COORD). False = none.
bool GroundZ(PPCContext& ctx, uint8_t* base, float x, float y, float zFrom, float* z) {
  const uint32_t out = FrameBase(ctx) + 160u + 200u;
  S32(base, out, Bits(-1e4f));
  const bool ok = (Native(ctx, base, N_GET_GROUND_Z_FOR_3D_COORD, {Bits(x), Bits(y), Bits(zFrom), out}) & 0xFF) != 0;
  *z = LF(base, out);
  return ok && std::isfinite(*z) && *z > -1e3f;
}
struct ProbeUser {
  PPCContext* ctx;
  uint8_t* base;
};
// The flight's probe over a -> b: the ground under b (from above both points). Blocked = b under it (the hit where the
// path crosses that height, the normal up). No ground found = false (the machine uses the feet plane).
bool GroundProbe(void* u, const gta4_vr_toss::V3& a, const gta4_vr_toss::V3& b, bool& blocked, gta4_vr_toss::Hit& out) {
  ProbeUser* pu = static_cast<ProbeUser*>(u);
  float gz = 0.f;
  blocked = false;
  if (!GroundZ(*pu->ctx, pu->base, b[0], b[1], std::fmax(a[2], b[2]) + .5f, &gz)) return false;
  if (!(b[2] < gz)) return true;
  blocked = true;
  const float k = a[2] > b[2] ? std::clamp((a[2] - gz) / (a[2] - b[2]), 0.f, 1.f) : 1.f;
  out.point = {a[0] + (b[0] - a[0]) * k, a[1] + (b[1] - a[1]) * k, gz};
  out.normal = {0.f, 0.f, 1.f};
  out.normalValid = true;
  return true;
}
// The LOCAL -> world map of this frame from a tracked grip (g_hands world axes vs the brain's LOCAL grip) and the mover
// velocity (the LOCAL origin's world motion, low-passed 50 ms: locomotion / the car).
void TossMap(const HS::FrameIn& in, const gta4_quest_vr::VrHands& hw, uint64_t nowNs) {
  namespace T = gta4_vr_toss;
  for (int h = 0; h < 2; ++h) {  // The hands (world) for the launch's grip point (Launch::grip)
    g_hand_world_ok[h] = hw.valid[h];
    if (hw.valid[h]) g_hand_world[h] = {hw.pos[h][0], hw.pos[h][1], hw.pos[h][2]};
  }
  for (int h : {1, 0}) {
    if (!hw.valid[h] || !in.grip[h].ok) continue;
    const auto v3 = [](const float* p) { return T::V3{p[0], p[1], p[2]}; };
    T::M3 map;
    T::V3 origin;
    if (!T::MapFromGrip(v3(hw.x[h]), v3(hw.y[h]), v3(hw.z[h]), T::math::matrix(in.grip[h].q), v3(hw.pos[h]), in.grip[h].p,
                        map, origin))
      continue;
    if (g_map_ok && g_origin_ns && nowNs > g_origin_ns) {
      const float dt = float(double(nowNs - g_origin_ns) * 1e-9);
      if (dt > 0.f && dt < .2f) {
        const T::V3 v = T::math::mul(T::math::sub(origin, g_origin), 1.f / dt);
        const float k = 1.f - std::exp(-dt / .050f);
        if (T::math::finite(v) && T::math::length(v) < 30.f) g_mover = T::math::add(g_mover, T::math::mul(T::math::sub(v, g_mover), k));
      } else {
        g_mover = {};
      }
    }
    g_map = map;
    g_origin = origin;
    g_origin_ns = nowNs;
    g_map_ok = true;
    return;
  }
  g_map_ok = false;
  g_mover = {};
}
// The flight ends (any reason but a catch): stop posing it; the pistol goes to its holster (unarmed), as RDR1's end.
void TossEnd(PPCContext& ctx, uint8_t* base, uint32_t me, unsigned why, bool putAway, const Inventory& inv) {
  const int socket = g_eng.tossSocket >= 0 ? g_eng.tossSocket : g_toss.socket();
  if (g_toss.busy()) g_toss.end(gta4_vr_toss::End(why), NowNs());
  g_eng.tossSocket = -1;
  bool unarmed = false;
  if (putAway && inv.armed && inv.currentSocket == socket) {
    if (g_our_block) SetBlock(ctx, base, me, false);
    Native(ctx, base, N_SET_CURRENT_CHAR_WEAPON, {me, 0u, 1u});
    if (g_our_block) SetBlock(ctx, base, me, true);
    unarmed = true;
  }
  if (++g_toss_logs <= 40)
    WLOG("WPN toss end %s -> %s", gta4_vr_toss::EndName(why), unarmed ? "put away (holster)" : putAway ? "already gone" : "kept");
}

// One engine command (the executor), on the script thread.
void Run(PPCContext& ctx, uint8_t* base, uint32_t me, const HS::Command& c, const Inventory& inv, bool allowed,
         uint64_t nowNs) {
  HS::ExecIn x;
  x.allowed = allowed;
  x.grabbable = inv.grabbable;
  x.current = inv.currentSocket;
  x.armed = inv.armed;
  x.now = nowNs;
  // WPN P3: the launch's start pose = the shown weapon matrix (recorded by sub_823270D0, <= 150 ms old; RDR1
  // placementMaxAgeNs) and the map of this frame
  gta4_vr_wfollow::TossShown shown;
  {
    std::lock_guard<std::mutex> lock(gta4_vr_wfollow::g_toss_mu);
    shown = gta4_vr_wfollow::g_toss_shown;
  }
  const int64_t shownAge = NowMs() - shown.ms;
  x.tossReady = shown.ok && shownAge >= 0 && shownAge <= 150 && g_map_ok;
  x.tossGeneration = g_toss.generation();
  HS::Pulse buzz;
  const HS::ExecOut o = HS::Execute(g_eng, c, x, &buzz);
  if (buzz.hand == 0 || buzz.hand == 1)
    quest_xr::Pulse(buzz.hand, buzz.b.amp, std::max(1, int(buzz.b.us / 1000)));
  int want = -1;
  if (o.act == HS::ActSelect) want = inv.type[size_t(c.socket)];
  else if (o.act == HS::ActUnarm) want = 0;
  if (o.act == HS::ActToss) {  // WPN P3: launch the flight from the shown pose with the brain's release
    namespace T = gta4_vr_toss;
    const HS::TossRelease& r = g_brain.tossRelease;
    T::Launch L;
    gta4_vr_wfollow::TossFromMat(shown.m, &L.r, &L.p);
    L.t0 = nowNs;
    L.vLocal = r.v;
    L.wLocal = r.w;
    L.map = g_map;
    L.mover = g_mover;
    L.hand = c.hand;
    L.socket = c.socket;
    if (c.hand >= 0 && c.hand < 2 && g_hand_world_ok[c.hand])  // The catch point = where this hand held it
      L.grip = T::math::applyT(L.r, T::math::sub(g_hand_world[c.hand], L.p));
    if (r.seq != c.sequence || !g_toss.launch(L, nowNs)) {  // never: undo -> the holster intent puts it away
      g_eng.tossSocket = -1;
      g_eng.setHold(c.hand, true, c.sequence);
      if (++g_toss_logs <= 40) WLOG("WPN toss launch refused (release seq %u / command %u)", r.seq, c.sequence);
    } else if (++g_toss_logs <= 40) {
      const T::Arc& a = g_toss.arc();
      WLOG("WPN %s launch hand %c: release v LOCAL (%.2f %.2f %.2f) %.2f m/s peak %.2f samples %u%s -> world v (%.2f "
           "%.2f %.2f) spin %.1f rad/s from (%.2f %.2f %.2f) grip %.2f m, mover %.2f m/s, shown %lld ms old",
           r.drop ? "DROP" : "toss", c.hand ? 'R' : 'L', double(r.v[0]), double(r.v[1]), double(r.v[2]), double(T::math::length(r.v)),
           double(r.speedPeak), r.samples, r.redirected ? " (redirected)" : "", double(a.seg[0].v[0]),
           double(a.seg[0].v[1]), double(a.seg[0].v[2]), double(T::math::length(a.seg[0].w)), double(a.seg[0].p[0]),
           double(a.seg[0].p[1]), double(a.seg[0].p[2]), double(T::math::length(L.grip)),
           double(T::math::length(g_mover)), (long long)shownAge);
    }
  } else if (o.act == HS::ActCatch) {  // WPN P3: caught - the pistol is in the catching hand again
    if (++g_toss_logs <= 40)
      WLOG("WPN toss CAUGHT by hand %c (%s, %.2f s after the launch)", c.hand ? 'R' : 'L',
           c.reason == 1 ? "closed hand" : c.reason == 2 ? "ground" : "air",
           double(nowNs - g_toss.throwNs()) * 1e-9);
    g_toss.end(gta4_vr_toss::EndCaught, nowNs);
  }
  if (want >= 0) {
    if (g_our_block) SetBlock(ctx, base, me, false);
    Native(ctx, base, N_SET_CURRENT_CHAR_WEAPON, {me, uint32_t(want), 1u});
    if (g_our_block) SetBlock(ctx, base, me, true);
    if (o.act == HS::ActSelect) ++g_brain.st.draws;
    else ++g_brain.st.putAways;
  } else if (o.act == HS::ActRefuse) {
    ++g_brain.st.refusals;
  } else if (o.act == HS::ActHoldOnly) {
    ++g_brain.st.alreadyInHand;
  }
  if (o.act != HS::ActRetry && o.act != HS::ActNone && ++g_cmd_logs <= 24) {
    const uint32_t mePtr = gta4_quest_vr::PedPointer(base, me);
    const Inventory after = ReadInventory(base, mePtr);
    static const char* const kOp[] = {"none", "draw", "putaway", "transfer", "?", "?", "?", "throw", "catch"};
    static const char* const kAct[] = {"-", "SELECT", "UNARM", "HOLD_ONLY", "RETRY", "REFUSE", "TOSS", "CATCH"};
    // A refused throw says why the launch had no start pose (the shown matrix, its age, the map)
    char tw[96] = {};
    if (c.op == HS::OpThrow && o.act == HS::ActRefuse)
      std::snprintf(tw, sizeof tw, " (shown %d age %lld ms, map %d)", int(shown.ok), (long long)shownAge, int(g_map_ok));
    WLOG("WPN %s %s hand %c reason %d seq %u -> %s%s%s%s type %d | now in hand type %d (%s)", kOp[c.op <= 8 ? c.op : 0],
         HS::SocketName(c.socket), c.hand ? 'R' : 'L', c.reason, c.sequence, kAct[o.act],
         o.act == HS::ActRefuse ? " " : "", o.act == HS::ActRefuse ? HS::RefusalName(o.refusal) : "", tw, want,
         after.currentType, HS::SocketName(after.currentSocket));
  }
}

}  // namespace

// The IS_PLAYER_PLAYING post-hook (gta4_vr_cheats.cpp) calls this on every invocation; the work runs once per new VR
// camera frame (g_hands.serial).
void Gta4VrHolstersScript(PPCContext& ctx, uint8_t* base) {
  const int64_t nowMs = NowMs();
  Settings(nowMs);
  const uint32_t me = gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed);
  if (!g_cfg.enabled) {
    quest_hud::g_ammo_hold.store(-1, std::memory_order_release);
    if (g_was_on) {
      if (g_our_block && me && gta4_quest_vr::PedPointer(base, me) == g_block_ped) SetBlock(ctx, base, me, false);
      g_our_block = false;
      g_brain = HS::Brain{};
      g_eng = HS::Engine{};
      g_was_on = false;
      gta4_vr_wfollow::g_left_hold.store(false, std::memory_order_relaxed);
      gta4_vr_weapon::g_shoot_hand.store(1, std::memory_order_relaxed);
      if (g_toss.busy()) {  // WPN P3: HOLSTERS OFF mid-flight: the pistol to its holster
        const Inventory inv = ReadInventory(base, gta4_quest_vr::PedPointer(base, me));
        TossEnd(ctx, base, me, gta4_vr_toss::EndMenuOff, true, inv);
      }
      gta4_vr_wfollow::g_toss_fly.store(false, std::memory_order_relaxed);
      gta4_vr_wfollow::g_toss_watch.store(false, std::memory_order_relaxed);
      WLOG("WPN holsters off");
    }
    return;  // OFF: no grip mask (SetHolsterGrip ages out in 250 ms), no block, no native call
  }
  uint64_t serial = 0;
  {
    std::lock_guard<std::mutex> lock(gta4_quest_vr::g_hands_mutex);
    serial = gta4_quest_vr::g_hands.serial;
  }
  if (serial == g_last_serial) return;
  g_last_serial = serial;
  if (!g_was_on) {
    g_was_on = true;
    WLOG("WPN holsters on: grip %s, five places: right / left hip, left chest, left / right back ('layout' line)",
         g_cfg.grip == HS::GripMode::Hold ? "HOLD" : "TOGGLE");
  }
  const uint64_t nowNs = NowNs();
  const uint32_t mePtr = gta4_quest_vr::PedPointer(base, me);
  const bool onFoot = gta4_quest_vr::g_on_foot.load(std::memory_order_relaxed);
  const bool control = gta4_quest_vr::g_player_control.load(std::memory_order_relaxed);
  const bool firstPerson = gta4_quest_vr::g_first_person.load(std::memory_order_relaxed);
  const bool swimming = gta4_quest_vr::g_player_swimming.load(std::memory_order_relaxed);
  const bool inVehicle = gta4_quest_vr::g_vehicle.load(std::memory_order_relaxed) != 0;
  const bool menuOpen = quest_xr::menu::Visible();
  Inventory inv = ReadInventory(base, mePtr);
  if (mePtr && inv.type != g_menu_types) {  // HOLSTERS page: the names beside the classes
    g_menu_types = inv.type;
    quest_xr::menu::SetHolsterWeapons(inv.type.data());
    g_next_settings = 0;  // the layout may have changed with them
  }

  // the native switching block (RDR1: the holsters own the selection): ours while on foot with control
  const bool wantBlock = mePtr && onFoot && control && !inVehicle;
  if (mePtr != g_block_ped) {  // a new player ped (death / respawn / switch): the old block went with the old ped
    g_our_block = false;
    g_block_ped = mePtr;
  }
  if (g_our_block && !inv.blockBit) g_our_block = false;  // cleared by someone else: not ours any more
  inv.scriptBlock = inv.blockBit && !g_our_block;
  if (wantBlock && !g_our_block && !inv.blockBit) {
    SetBlock(ctx, base, me, true);
    g_our_block = (L32(base, mePtr + kBlockWord) & 1u) != 0;
  } else if (!wantBlock && g_our_block) {
    SetBlock(ctx, base, me, false);
    g_our_block = false;
  }
  // the grip mask: every on-foot grip is the holsters' (RDR1: no LB in gameplay, no cover on a grip)
  g_grip_mask = mePtr && !inVehicle ? 3u : 0u;  // published with the left-hold bit after the commands (below)

  const unsigned why = (mePtr ? 0u : 1u) | (control ? 0u : 2u) | (onFoot ? 0u : 4u) | (firstPerson ? 0u : 8u) |
                       (swimming ? 16u : 0u) | (inVehicle ? 32u : 0u) | (inv.scriptBlock ? 64u : 0u) |
                       (menuOpen ? HS::kWhyMenu : 0u);
  const bool allowed = why == 0;

  // the brain's input (OpenXR LOCAL)
  const quest_xr::HeadPose head = quest_xr::ReadHeadPose();
  HS::FrameIn in;
  in.now = nowNs;
  in.menu = menuOpen;
  in.head.ok = head.valid && head.position_valid;
  in.head.p = V(head.position);
  in.head.q = Qv(head.orientation);
  bool anyHand = false;
  const unsigned doorClaim = gta4_vr_hcar_link::DoorClaim(nowMs);
  const uint32_t climbing = gta4_vr_climb::ReservedHands();
  for (int h = 0; h < 2; ++h) {
    in.grip[h].ok = head.valid && head.hand_valid[h];
    if (in.grip[h].ok) {
      in.grip[h].p = HS::detail::add(in.head.p, HS::detail::rotate(in.head.q, V(head.hand_position[h])));
      in.grip[h].q = HS::detail::normalized(HS::detail::product(in.head.q, Qv(head.hand_orientation[h])));
      anyHand = true;
    }
    quest_xr::GetGripTrigger(h, &in.grips[h], &in.triggers[h]);
    // a hand at a car door squeezes the door (never one that holds or supports the weapon)
    if ((doorClaim >> h & 1u) && g_eng.hold.hand != h && g_brain.support != h) in.grips[h] = 0.f;
    if (climbing >> h & 1u) in.grips[h] = 0.f;  // CLIMB BY HAND: this squeeze belongs to an edge / a ladder
  }
  float sticks[4] = {};
  quest_xr::Sticks(sticks);
  in.stick[0] = sticks[0];
  in.stick[1] = sticks[1];
  in.epoch = head.space_epoch + head.recenter_requests;
  // the unattended test drives one hand's input
  if (g_test.active) {
    const int64_t t = nowMs - g_test.start;
    int phase = 0;
    while (phase < 4 && t >= kTestPhaseEnd[phase]) ++phase;
    if (phase != g_test.phase) {
      if (g_test.phase == 0) {
        g_test.expect = g_test.socket;
        // vr-fixw item 2: BACK LAST - every back socket draws the brain's back pick (the last long gun)
        if (g_cfg.backLast && g_brain.backClass(g_test.socket)) {
          g_test.expect = g_brain.backPickNow(g_test.hand, inv.grabbable);
          WLOG("WPN test %s hand %c: BACK LAST - a hand at any back socket takes the last long gun %s (expected)",
               HS::SocketName(g_test.socket), g_test.hand ? 'R' : 'L', HS::SocketName(g_test.expect));
        }
      }
      if (g_test.phase == 1) g_test.supports0 = g_brain.st.supports;
      if (g_test.phase == 2) g_test.supportAt2 = g_brain.support;
      if (g_test.phase >= 0 && g_test.phase < 4) {
        g_test.typeAt[g_test.phase] = inv.currentType;
        g_test.armedAt[g_test.phase] = inv.armed;
        WLOG("WPN test %s: end of '%s' - in hand type %d (%s) hold %d inside %d gate 0x%02X", HS::SocketName(g_test.socket),
             kTestPhase[g_test.phase], inv.currentType, HS::SocketName(inv.currentSocket), g_eng.hold.hand,
             g_brain.inside[size_t(g_test.hand)], why);
      }
      g_test.phase = phase;
    }
    if (phase >= 4) {
      const bool drew = g_test.typeAt[1] > 0 && HS::TypeSocket(g_test.typeAt[1]) == g_test.expect;
      const bool held = g_test.typeAt[2] == g_test.typeAt[1] && drew;
      const bool away = !g_test.armedAt[3];
      WLOG("WPN test %s hand %c done: expected %s drawn %d (type %d) held %d put away %d -> %s", HS::SocketName(g_test.socket),
           g_test.hand ? 'R' : 'L', HS::SocketName(g_test.expect), int(drew), g_test.typeAt[1], int(held), int(away),
           drew && held && (away || g_cfg.grip == HS::GripMode::Toggle) ? "PASS" : "FAIL");
      if (g_test.two) {
        const bool fg = g_brain.st.supports > g_test.supports0 && g_test.supportAt2 == 0;
        WLOG("WPN test %s:2H: the left hand on the barrel (40 cm) -> support %d foregrips +%llu transfers %llu -> %s "
             "(TWO HAND AIM %d, two-handed type %d)", HS::SocketName(g_test.socket), g_test.supportAt2,
             (unsigned long long)(g_brain.st.supports - g_test.supports0), (unsigned long long)g_brain.st.transfers,
             fg ? "PASS" : "FAIL", int(g_two), int(gta4_vr_armrdr::TwoHandedWeapon(g_test.typeAt[1])));
      }
      g_test.active = false;
    } else {
      in.head.ok = head.valid;  // the headset may lie on the charger (position not tracked)
      const int h = g_test.hand;
      const HS::V3 target = phase < 2 ? g_brain.sockets[size_t(g_test.socket)]
                                      : HS::detail::add(in.head.p, HS::detail::yawRotate(g_brain.bodyYaw,
                                                                                       {h ? .15f : -.15f, -.35f, -.35f}));
      in.grip[h].ok = true;
      in.grip[h].p = target;
      in.grip[h].q = in.head.q;
      in.grips[h] = phase == 1 || phase == 2 ? 1.f : 0.f;
      in.triggers[h] = 0.f;
      anyHand = true;
      if (g_test.two && phase == 2) {  // the left hand 40 cm along the right grip's barrel, squeezed after 400 ms
        const HS::V3 barrel = HS::detail::rotate(in.grip[h].q, {0.f, -.70710678f, -.70710678f});  // Brain::aimForward
        in.grip[0].ok = true;
        in.grip[0].p = HS::detail::add(target, HS::detail::mul(barrel, .40f));
        in.grip[0].q = in.head.q;
        in.grips[0] = t >= kTestPhaseEnd[1] + 400 ? 1.f : 0.f;
        in.triggers[0] = 0.f;
      }
    }
  }
  in.usable = in.head.ok && anyHand;
  in.allowed = allowed;
  in.owned = inv.owned;
  in.grabbable = inv.grabbable;
  in.current = inv.currentSocket;
  in.armed = inv.armed;
  in.twoHandedHeld = inv.armed ? (gta4_vr_armrdr::TwoHandedWeapon(inv.currentType) ? 1 : 0) : 0;
  g_cfg.closeDraw = true;
  g_cfg.reach = 1.f + .25f * float(std::clamp(quest_xr::menu::Setting("holst_size", 0), 0, 2));  // HOLSTER SIZE
  g_cfg.leftHand = true;  // P2: either hand holds the engine weapon (the left one: placed on the left wrist)
  g_brain.setTransfer(g_dual);
  g_brain.setTwoHand(g_two);
  // WPN P3: the map of this frame, the flight in LOCAL for the catch zones, the last shot
  gta4_quest_vr::VrHands hw;
  {
    std::lock_guard<std::mutex> lock(gta4_quest_vr::g_hands_mutex);
    hw = gta4_quest_vr::g_hands;
  }
  TossMap(in, hw, nowNs);
  {  // The XR-rate grips since the last frame (RDR1 VrThrow.h:271-320 tape) for the release estimate
    std::lock_guard<std::mutex> lock(gta4_vr_weapon::g_hand_tape_mu);
    const uint64_t head = gta4_vr_weapon::g_hand_tape_head, n = gta4_vr_weapon::g_hand_tape.size();
    if (g_tape_read + n < head) g_tape_read = head - n;
    for (; g_tape_read < head; ++g_tape_read) {
      const gta4_vr_weapon::HandTapeEntry& e = gta4_vr_weapon::g_hand_tape[size_t(g_tape_read % n)];
      for (int h = 0; h < 2; ++h)
        if (e.valid[h] && !g_test.active) {
          g_brain.feedTape(unsigned(h), e.ns, {e.p[h][0], e.p[h][1], e.p[h][2]}, {e.q[h][0], e.q[h][1], e.q[h][2], e.q[h][3]});
          ++g_tape_fed;
        }
    }
  }
  if (g_toss.busy() && g_map_ok) {
    namespace T = gta4_vr_toss;
    const T::Target& tg = g_toss.target();
    in.tossState = tg.state;
    in.tossPos = T::math::applyT(g_map, T::math::sub(tg.pos, g_origin));
    in.tossVel = T::math::applyT(g_map, tg.vel);
    in.tossHand = tg.hand;
    in.tossSocket = tg.socket;
    in.tossThrowNs = tg.throwNs;
    in.tossNs = tg.ns;
    in.tossGeneration = tg.generation;
  }
  {
    const int64_t shot = gta4_vr_weapon::g_last_shot_ms.load(std::memory_order_relaxed);
    in.lastShotNs = shot > 0 ? uint64_t(shot) * 1000000ull : 0;
  }

  g_brain.frame(in, g_cfg, g_eng);
  for (int i = 0; i < g_brain.npulse; ++i) {
    const HS::Pulse& p = g_brain.pulses[size_t(i)];
    if (p.hand == 0 || p.hand == 1) quest_xr::Pulse(p.hand, p.b.amp, std::max(1, int(p.b.us / 1000)));
  }
  for (int i = 0; i < g_brain.ncmd; ++i) {
    Run(ctx, base, me, g_brain.cmds[size_t(i)], inv, allowed, nowNs);
    inv = ReadInventory(base, mePtr);  // the next command sees this one's result
    inv.scriptBlock = inv.blockBit && !g_our_block;
  }
  const int observed = HS::Observe(g_eng, inv.currentSocket, inv.armed, nowNs);
  if (observed == 1) {
    ++g_brain.st.gameDraws;
    if (++g_cmd_logs <= 24)
      WLOG("WPN adopt game draw type %d (%s) into hand %c", inv.currentType, HS::SocketName(inv.currentSocket),
           g_eng.hold.hand ? 'R' : 'L');
  } else if (observed == 2) {
    ++g_brain.st.gone;
  } else if (observed == 3) {  // WPN P3: the thrown pistol left the selection (the game switched / lost it)
    TossEnd(ctx, base, me, gta4_vr_toss::EndSlotChanged, false, inv);
  }
  // WPN P3: the flight (RDR1 tick: the nets, the magnet, the ground probe, bounce / rest) and its context
  if (g_toss.busy()) {
    namespace T = gta4_vr_toss;
    if (!allowed) {
      TossEnd(ctx, base, me, T::EndReturnContext, true, inv);
    } else if (!g_cfg.toss) {
      TossEnd(ctx, base, me, T::EndMenuOff, true, inv);
    } else {
      T::TickIn ti;
      ti.now = NowNs();
      // the feet: the ground under the player's root (the root is about the pelvis), else 1 m under it
      const uint32_t mtx = L32(base, mePtr + 32);
      if (mtx) {
        const T::V3 root{LF(base, mtx + 48), LF(base, mtx + 52), LF(base, mtx + 56)};
        float gz = 0.f;
        if (T::math::finite(root)) {
          ti.haveFeet = true;
          ti.feet = root;
          ti.feet[2] = GroundZ(ctx, base, root[0], root[1], root[2] + .5f, &gz) && gz <= root[2] + .2f && gz >= root[2] - 2.5f
                           ? gz
                           : root[2] - 1.f;
        }
      }
      ti.haveHands = true;
      for (int h = 0; h < 2; ++h) {
        if (!hw.valid[h] || g_eng.hold.hand == h || g_brain.support == h) continue;
        ti.hands.mask |= 1u << h;
        ti.hands.pos[size_t(h)] = {hw.pos[h][0], hw.pos[h][1], hw.pos[h][2]};
        ti.hands.grip[size_t(h)] = in.grips[h];
      }
      ProbeUser pu{&ctx, base};
      ti.probe = GroundProbe;
      ti.user = &pu;
      const int before = g_toss.state();
      if (!g_toss.tick(ti)) {
        TossEnd(ctx, base, me, g_toss.lastEnd(), true, inv);
      } else if (before != g_toss.state() && ++g_toss_logs <= 40) {
        const T::Target& tg = g_toss.target();
        WLOG("WPN toss %s at (%.2f %.2f %.2f), %.2f s after the launch, bounces %llu", T::StateName(g_toss.state()),
             double(tg.pos[0]), double(tg.pos[1]), double(tg.pos[2]), double(ti.now - g_toss.throwNs()) * 1e-9,
             (unsigned long long)g_toss.n.bounces);
      }
    }
  }
  {  // the hooks: the flight to pose, the shown matrix to record (a tossable pistol in a hand)
    std::lock_guard<std::mutex> lock(gta4_vr_wfollow::g_toss_mu);
    gta4_vr_wfollow::g_toss_arc = g_toss.arc();
    if (!g_toss.busy()) gta4_vr_wfollow::g_toss_arc.state = gta4_vr_toss::StateIdle;
  }
  gta4_vr_wfollow::g_toss_fly.store(g_toss.busy(), std::memory_order_relaxed);
  gta4_vr_wfollow::g_toss_watch.store(
      g_toss.busy() || (g_cfg.toss && allowed && inv.armed && HS::Throwable(inv.currentSocket, g_cfg.throwAll) &&
                              g_eng.hold.hand >= 0),
      std::memory_order_relaxed);

  // WPN P2: the hand that holds the engine weapon (the left one: the weapon on the left wrist, its trigger fires)
  const bool leftHold = HS::LeftHold(why, inv.armed, g_eng.hold.hand);
  const bool flying = g_toss.busy();  // WPN P3: no hand holds the thrown pistol: no shot, no trigger
  const bool shown = allowed && !flying && inv.armed && inv.currentSocket >= 0 &&
                     g_eng.hold.hand >= 0 && g_eng.expected < 0;
  quest_hud::g_ammo_hold.store(shown ? 2 * inv.currentType + int(!leftHold) : 0, std::memory_order_release);
  gta4_vr_wfollow::g_left_hold.store(leftHold, std::memory_order_relaxed);
  gta4_vr_weapon::g_shoot_hand.store(flying ? -1 : leftHold ? 0 : 1, std::memory_order_relaxed);
  quest_xr::SetHolsterGrip(g_grip_mask | (leftHold ? 4u : 0u) | (flying ? 8u : 0u));
  if (leftHold != g_left_was && ++g_cmd_logs <= 24)
    WLOG("WPN weapon type %d now in the %s hand", inv.currentType, leftHold ? "LEFT" : "RIGHT");
  g_left_was = leftHold;

  // The probe while a scripted hand path runs (debug.gta4.xr_hand_script): 4 Hz, the phase of the script, who holds
  // what, the weapon shown vs both hands (which hand the gun really sits at), the toss / mirror state.
  {
    char phase[48] = {};
    const bool scripted = quest_xr::HandInjectPhase(phase, sizeof phase);
    if (scripted) {  // a NEW script starts from a known state: unarmed (the weapons cheat leaves the RPG selected)
      char name[48] = {};
      std::snprintf(name, sizeof name, "%s", phase);
      if (char* colon = std::strchr(name, ':')) *colon = 0;
      if (std::strcmp(name, g_probe_script) != 0) {
        std::snprintf(g_probe_script, sizeof g_probe_script, "%s", name);
        const int was = inv.currentType;
        if (inv.armed && allowed && !g_toss.busy()) {
          if (g_our_block) SetBlock(ctx, base, me, false);
          Native(ctx, base, N_SET_CURRENT_CHAR_WEAPON, {me, 0u, 1u});
          if (g_our_block) SetBlock(ctx, base, me, true);
        }
        WLOG("WPN probe script %s start: %s (type %d, allowed %d gate 0x%02X)", name,
             inv.armed && allowed ? "unarmed" : inv.armed ? "NOT unarmed (not allowed)" : "already unarmed", was, int(allowed),
             why);
      }
    } else {
      g_probe_script[0] = 0;
    }
    if (scripted && nowMs >= g_next_probe) {
      g_next_probe = nowMs + 250;
      gta4_vr_wfollow::TossShown sh;
      {
        std::lock_guard<std::mutex> lock(gta4_vr_wfollow::g_toss_mu);
        sh = gta4_vr_wfollow::g_toss_shown;
      }
      const int64_t age = nowMs - sh.ms;
      float d[2] = {-1.f, -1.f};
      for (int h = 0; h < 2; ++h)
        if (sh.ok && age <= 300 && hw.valid[h]) {
          const float dx = sh.m.d.x - hw.pos[h][0], dy = sh.m.d.y - hw.pos[h][1], dz = sh.m.d.z - hw.pos[h][2];
          d[h] = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
      const char at = d[0] < 0.f && d[1] < 0.f ? '-' : d[1] < 0.f || (d[0] >= 0.f && d[0] < d[1]) ? 'L' : 'R';
      WLOG("WPN probe %s | cur %d(%s) armed %d holdhand %d support %d inside %d/%d grips %.2f/%.2f | gun at %c dist L %.3f R "
           "%.3f shown age %lld | toss %s map %d thrown %llu caught %llu drops %llu | lefthold %d mirror measured %u "
           "assumed %u | draws %llu putaways %llu transfers %llu yields %llu handoffs %llu all %d",
           phase, inv.currentType, HS::SocketName(inv.currentSocket), int(inv.armed), g_eng.hold.hand, g_brain.support,
           g_brain.inside[0], g_brain.inside[1], double(in.grips[0]), double(in.grips[1]), at, double(d[0]), double(d[1]),
           (long long)(sh.ok ? age : -1), gta4_vr_toss::StateName(g_toss.state()), int(g_map_ok),
           (unsigned long long)g_toss.n.started, (unsigned long long)g_toss.n.ends[gta4_vr_toss::EndCaught],
           (unsigned long long)g_brain.st.drops, int(leftHold),
           gta4_vr_wfollow::g_left_measured.load(std::memory_order_relaxed),
           gta4_vr_wfollow::g_left_assumed.load(std::memory_order_relaxed), (unsigned long long)g_brain.st.draws,
           (unsigned long long)g_brain.st.putAways, (unsigned long long)g_brain.st.transfers,
           (unsigned long long)g_brain.st.socketYields, (unsigned long long)g_brain.st.handoffs, int(g_cfg.throwAll));
      {  // Render check: the weapon object NOW (this hook, not the update site) vs both wrists and controllers
        float o[3], rw[3], lw[3];
        if (Gta4VrWeaponWhere(base, o, rw, lw)) {
          const auto dist = [](const float* a, const float* b) {
            return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
          };
          WLOG("WPN probe obj %s | obj (%.2f %.2f %.2f) to wrist L %.3f R %.3f to ctrl L %.3f R %.3f | wrists L-R %.3f | "
               "next-entry keep %u moved %u max %u mm | 1232 users f30 %u e4a0 %u c22 %u 259e %u | render %d 480 %u native %u drawfix %u",
               phase, double(o[0]), double(o[1]), double(o[2]), double(dist(o, lw)), double(dist(o, rw)),
               hw.valid[0] ? double(dist(o, hw.pos[0])) : -1.0, hw.valid[1] ? double(dist(o, hw.pos[1])) : -1.0,
               double(dist(lw, rw)), gta4_vr_wfollow::g_left_keep.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_left_moved.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_left_moved_max_mm.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_diag_f30.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_diag_e4a0.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_diag_c22.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_diag_259e.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_left_render.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_left_480.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_left_native.load(std::memory_order_relaxed),
               gta4_vr_wfollow::g_draw_fixed.load(std::memory_order_relaxed));
        }
      }
      if (leftHold || g_toss.busy()) {  // Render check: what sits at the RIGHT wrist (once a second)
        static int64_t next_scan = 0;
        if (nowMs >= next_scan) {
          next_scan = nowMs + 1000;
          char scan[640];
          Gta4VrWeaponScan(base, scan, sizeof scan);
          WLOG("WPN probe scan %s | %s", phase, scan);
        }
      }
      // the geometry in the script's body frame (right, up, -forward from the neck; quest_hand_inject.h): each hand and
      // its nearest socket centre - a script that misses the zones shows here (inside -1/-1)
      char geo[2][120] = {};
      for (int h = 0; h < 2; ++h) {
        if (!in.grip[h].ok) {
          std::snprintf(geo[h], sizeof geo[h], "-");
          continue;
        }
        const HS::V3 neck =
            HS::detail::add(in.head.p, HS::detail::rotate(in.head.q, {0.f, -HS::kNeckDown, HS::kNeckBack}));
        const HS::V3 v = HS::detail::yawRotate(-g_brain.bodyYaw, HS::detail::sub(in.grip[h].p, neck));
        int best = -1;
        float bd = 1e9f;
        for (int k = 0; k < HS::kSockets; ++k) {
          const float d = HS::detail::distance(in.grip[h].p, g_brain.sockets[size_t(k)]);
          if (d < bd) bd = d, best = k;
        }
        const HS::V3 sv = best >= 0 ? HS::detail::yawRotate(-g_brain.bodyYaw, HS::detail::sub(g_brain.sockets[size_t(best)], neck))
                                    : HS::V3{};
        std::snprintf(geo[h], sizeof geo[h], "(%.2f %.2f %.2f) near %s (%.2f %.2f %.2f) d %.2f", double(v[0]),
                      double(v[1] - HS::kNeckDown), double(v[2] + HS::kNeckBack), HS::SocketName(best), double(sv[0]),
                      double(sv[1] - HS::kNeckDown), double(sv[2] + HS::kNeckBack), double(bd));
      }
      char tgt[120] = "-";  // the toss target (the grip point) in the same frame + each hand's ground-zone terms
      if (g_toss.busy() && g_map_ok && in.tossNs) {
        const HS::V3 neck =
            HS::detail::add(in.head.p, HS::detail::rotate(in.head.q, {0.f, -HS::kNeckDown, HS::kNeckBack}));
        const HS::V3 v = HS::detail::yawRotate(-g_brain.bodyYaw, HS::detail::sub(in.tossPos, neck));
        float r[2] = {-1.f, -1.f}, dy[2] = {0.f, 0.f};
        for (int h = 0; h < 2; ++h)
          if (in.grip[h].ok) {
            const float dx = in.grip[h].p[0] - in.tossPos[0], dz = in.grip[h].p[2] - in.tossPos[2];
            r[h] = std::sqrt(dx * dx + dz * dz);
            dy[h] = in.grip[h].p[1] - in.tossPos[1];
          }
        if (in.tossState == gta4_vr_toss::StateResting)  // the scripted pickup reaches for it (quest_xr.cpp)
          quest_xr::HandInjectSeek(v[0], v[1] - HS::kNeckDown, v[2] + HS::kNeckBack);
        std::snprintf(tgt, sizeof tgt, "(%.2f %.2f %.2f) hand L r %.2f dy %.2f R r %.2f dy %.2f", double(v[0]),
                      double(v[1] - HS::kNeckDown), double(v[2] + HS::kNeckBack), double(r[0]), double(dy[0]),
                      double(r[1]), double(dy[1]));
      }
      WLOG("WPN probe geo %s | L %s | R %s | toss target %s | body yaw %.0f head yaw %.0f", phase, geo[0], geo[1], tgt,
           double(g_brain.bodyYaw * 57.29578f),
           double(std::atan2(-HS::detail::rotate(in.head.q, {0.f, 0.f, -1.f})[0], -HS::detail::rotate(in.head.q, {0.f, 0.f, -1.f})[2]) * 57.29578f));
    }
  }
  if (nowMs >= g_next_stat) {
    g_next_stat = nowMs + 5000;
    char lw[96] = {};  // The left placement refusals by reason (this window)
    {
      size_t m = 0;
      for (int w = 0; w < gta4_vr_wfollow::kLWhyN && m < sizeof lw - 16; ++w) {
        const uint32_t c = gta4_vr_wfollow::g_left_why[w].exchange(0, std::memory_order_relaxed);
        if (c) m += size_t(std::snprintf(lw + m, sizeof lw - m, "%s%s %u", m ? "," : "", gta4_vr_wfollow::LeftWhyName(w), c));
      }
      if (!m) std::snprintf(lw, sizeof lw, "-");
    }
    const HS::Stats& s = g_brain.st;
    char ev[160] = {};
    size_t n = 0;
    for (uint32_t i = g_brain.eventCount > 3 ? g_brain.eventCount - 3 : 0; i < g_brain.eventCount && n < sizeof ev - 40;
         ++i) {
      const HS::EventRec& r = g_brain.events[i % g_brain.events.size()];
      n += size_t(std::snprintf(ev + n, sizeof ev - n, " %s/%s/%c/%s", HS::EventName(r.ev), HS::SocketName(r.socket),
                                r.hand == 1 ? 'R' : r.hand == 0 ? 'L' : '-', r.why));
    }
    WLOG("WPN holsters: grip %s gate 0x%02X owned 0x%02X grab 0x%02X cur %d(%s) hold %d%s inside %d/%d body %.0f "
         "susp %d | frames %llu draws %llu putaways %llu holdrel %llu retries %llu refusals %llu leftref %llu backmask "
         "%llu gamedraws %llu adopt %llu/%llu openhand %llu deferred %llu zones %llu transfers %llu | block ours %d bit %d "
         "mask %u | left hold %d placed %u refused %u dual %d | two %d support %d foregrips %llu bent shots %u | toss %d %s "
         "thrown %llu/%llu caught %llu (closed %llu) posted %llu magnet %llu bounces %llu ends %s placed %u refused %u "
         "guards slow %llu down %llu trig %llu shot %llu sock %llu | drops %llu zone %llu tape %llu/%llu fed %llu last v %.2f/%.2f | "
         "left from solve %u bone %u otherbone %u why %s | back %s last %s next %d/%d holstered %llu | last:%s",
         g_cfg.grip == HS::GripMode::Hold ? "HOLD" : "TOGGLE", why, inv.owned, inv.grabbable, inv.currentType,
         HS::SocketName(inv.currentSocket), g_eng.hold.hand, g_eng.hold.ours ? "" : "?", g_brain.inside[0],
         g_brain.inside[1], double(g_brain.bodyYaw * 57.29578f), int(g_brain.suspended), (unsigned long long)s.frames,
         (unsigned long long)s.draws, (unsigned long long)s.putAways, (unsigned long long)s.holdReleases,
         (unsigned long long)s.holsterRetries, (unsigned long long)s.refusals, (unsigned long long)s.leftRefused,
         (unsigned long long)s.backMasked, (unsigned long long)s.gameDraws, (unsigned long long)s.adoptClosed,
         (unsigned long long)s.adoptOpen, (unsigned long long)s.openHandHolsters, (unsigned long long)s.releaseDeferred,
         (unsigned long long)s.zoneEnters, (unsigned long long)s.transfers, int(g_our_block), int(inv.blockBit),
         g_grip_mask, int(g_left_was), gta4_vr_wfollow::g_left_placed.exchange(0, std::memory_order_relaxed),
         gta4_vr_wfollow::g_left_refused.exchange(0, std::memory_order_relaxed), int(g_dual), int(g_two),
         g_brain.support, (unsigned long long)s.supports,
         gta4_vr_weapon::g_bent_shots.exchange(0, std::memory_order_relaxed), int(g_cfg.toss),
         gta4_vr_toss::StateName(g_toss.state()), (unsigned long long)g_toss.n.started, (unsigned long long)s.throwsPosted,
         (unsigned long long)g_toss.n.ends[gta4_vr_toss::EndCaught], (unsigned long long)s.catchesClosed,
         (unsigned long long)s.catchesPosted, (unsigned long long)g_toss.n.magnetPulls,
         (unsigned long long)g_toss.n.bounces, g_toss.lastEnd() < gta4_vr_toss::EndCount ? gta4_vr_toss::EndName(g_toss.lastEnd()) : "-",
         gta4_vr_wfollow::g_toss_placed.exchange(0, std::memory_order_relaxed),
         gta4_vr_wfollow::g_toss_refused.exchange(0, std::memory_order_relaxed),
         (unsigned long long)s.guards[HS::GuardSlow], (unsigned long long)s.guards[HS::GuardDown],
         (unsigned long long)s.guards[HS::GuardTrigger], (unsigned long long)s.guards[HS::GuardRecentShot],
         (unsigned long long)s.guards[HS::GuardSocket], (unsigned long long)s.drops, (unsigned long long)s.dropsZone,
         (unsigned long long)s.tapeUsed, (unsigned long long)s.tapeFallback, (unsigned long long)g_tape_fed,
         double(s.lastPeak), double(s.lastRelease), gta4_vr_wfollow::g_left_from_solve.exchange(0, std::memory_order_relaxed),
         gta4_vr_wfollow::g_left_from_bone.exchange(0, std::memory_order_relaxed),
         gta4_vr_wfollow::g_left_other_bone.exchange(0, std::memory_order_relaxed), lw,
         g_cfg.backLast ? "LAST" : "SHOULDER", HS::SocketName(g_brain.lastLong()), int(g_brain.backNext(0)),
         int(g_brain.backNext(1)), (unsigned long long)s.backHolsters, ev);
    if (s.backEarly || s.backLate || s.backKept)
      WLOG("WPN back reach: squeezed before the hand arrived %llu, after it left %llu, frames on a kept pose %llu | size x%.2f",
           (unsigned long long)s.backEarly, (unsigned long long)s.backLate, (unsigned long long)s.backKept, double(g_cfg.reach));
    g_cmd_logs = 0;
  }
}
