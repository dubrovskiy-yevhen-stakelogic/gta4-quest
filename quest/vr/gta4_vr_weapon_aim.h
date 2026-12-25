#pragma once
// WEAPON AIM RDR1 - the player's shot leaves the muzzle of the weapon in the hand along its barrel, not the game
// camera's aim (RDR1 VR vr/VrWeapon.h :11-12, :46-56, :85, :1155-1188). Pure (std only), host-tested in
// quest/vr/tests/vr_weapon_aim_tests.cpp; the guest glue is quest/vr/gta4_vr_weapon.cpp (pre-hooks of the three
// fire-type functions sub_8226EFD8 / sub_8226D9B8 / sub_8226DA80).
//
// RDR1 (native\src\vr\VrWeapon.h):
//  - :47-56  the engine passes a camera launch override every frame, so ComputeMainMuzzlePosition returns the CAMERA:
//            the mod clears it -> the bullet starts at the muzzle. Here: start = the game's own muzzle (locator 3 of the
//            weapon model under the matrix of the weapon object in the hand, sub_8226A0E0(&out, CWeapon, matrix, 3)).
//  - :1155-1188 forceBarrelAim: target = muzzle + barrel * aimDistance (aimPoint :612-614), vector mode (no lock-on, no
//            aim-to-miss), spread 0. Here: end = muzzle + barrel * L after the game's lock-on target. The game
//            scatters its own copy of the end afterwards (sub_8226ACC8): undone for a shot along the scope line only.
//  - the barrel = -Z of the authored muzzle locator (TrackedWeaponPose). GTA IV: the barrel is the axis of the weapon
//    object matrix along which the muzzle lies (the dominant signed axis of inverse(W) * muzzle; an explicit barrel axis
//    from debug.gta4.vr_arm_aim_axes wins). Weapon models are authored axis-aligned; an ambiguous offset refuses.
// Every refusal leaves the game's start / end as they are (fail closed).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gta4_vr_weapon {

// ---- the VR menu row WORLD > WEAPON AIM (quest/xr/quest_menu.cpp key "weapon_aim") and its debug prop ----
enum Mode : int { kGame = 0, kRdr1 = 1 };
enum ModeSrc : int { kSrcDefault = 0, kSrcProp = 1, kSrcMenu = 2 };
struct ModeResolved {
  int mode = kGame;
  int src = kSrcDefault;
};
// prop_text: debug.gta4.vr_weapon_aim ("" = not set; set wins, "0" too); row: the menu row (0 GAME, 1 RDR1).
inline ModeResolved ResolveMode(const char* prop_text, int row) {
  ModeResolved r;
  if (prop_text && prop_text[0]) {
    r.src = kSrcProp;
    r.mode = std::atoi(prop_text) != 0 ? kRdr1 : kGame;
    return r;
  }
  if (row == kRdr1) {
    r.src = kSrcMenu;
    r.mode = kRdr1;
  }
  return r;
}
inline const char* ModeName(int mode) { return mode == kRdr1 ? "RDR1" : "GAME"; }

// What WEAPON AIM RDR1 turns on in the RDR1 arm IK (gta4_vr_arm_rdr.inc ReadArmRdrSettings; only while ARM IK RDR1):
// step 6 (vr_arm_aim) = 1 unless its prop is set; AIM ARM row GAME -> HAND (1) unless one of the AIM ARM props is set.
inline int ArmAim(int mode, bool aim_prop_set, int aim_value) {
  if (aim_prop_set || mode != kRdr1) return aim_value;
  return std::max(aim_value, 1);
}
inline int AimArmRow(int mode, int row) { return mode == kRdr1 && row == 0 ? 1 : row; }

// ---- guest facts (G11 / G10 / G21 / G25, docs C2) ----
constexpr uint32_t kInfoBase = 0x82CB8AB0u;  // sub_82299AD0: 0x82CC0000 - 30032 + type * 272 (type < 60, else type 0)
constexpr uint32_t kInfoStride = 272;
constexpr int kInfoTypes = 60;
constexpr uint32_t kInfoFireType = 8;   // sub_8226F428: lwz r11,8(r23) -> 1 instant, 2, 3 projectile
constexpr uint32_t kInfoRange = 24;     // sub_8226A7F0: lfs f0,24(r3)
constexpr uint32_t kWeaponType = 20;    // CWeapon+20 (sub_8226F428 lwz r3,20(r27))
constexpr uint32_t kPedWeaponObject = 660;  // *(ped+660) = the weapon object (sub_824B42F0 lwz r11,660(r31))
constexpr uint32_t kObjMatrix = 32;     // *(obj+32) = its matrix (64 bytes: rows x y z pos, big-endian floats)
constexpr uint32_t kObjWeapon = 600;    // *(obj+600) = its CWeapon (sub_823D4D60)
constexpr uint32_t kObjOwner = 444;     // *(obj+444) = the owner ped
constexpr int kMuzzleLocator = 3;       // sub_8226A7F0: li r6,3 before sub_8226A0E0
constexpr uint32_t kRetMuzzle = 0x8226A824u;  // the game's return address after its sub_8226A0E0 call (lr for ours)
inline uint32_t InfoAddr(int type) {
  return kInfoBase + uint32_t(type >= 0 && type < kInfoTypes ? type : 0) * kInfoStride;
}
enum Fire : int { kFireInstant = 1, kFireType2 = 2, kFireProjectile = 3 };
// GTA IV eWeapon (gta4_vr_cheats.cpp table): 7 pistol, 9 desert eagle, 10 / 11 shotguns, 12 micro SMG, 13 SMG, 14 AK-47,
// 15 M4, 16 / 17 snipers, 18 rocket launcher (= gta4_vr_arm_aim.h Firearm). Grenade 4 / molotov 5: the game's throw.
inline bool Firearm(int type) { return type == 7 || type == 9 || (type >= 10 && type <= 18); }

// ---- small math (float, std only) ----
struct V3 {
  float x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float Len(V3 a) { return std::sqrt(Dot(a, a)); }
inline bool Finite(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
inline float AngleDeg(V3 a, V3 b) {
  const float la = Len(a), lb = Len(b);
  if (!(la > 1e-6f) || !(lb > 1e-6f)) return -1.f;
  return std::acos(std::clamp(Dot(a, b) / (la * lb), -1.f, 1.f)) * 57.2957795f;
}
// A guest matrix: x / y / z = the world directions of the local axes (rows 0..2), d = the position (row 3).
struct Frame {
  V3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, d{};
};
inline bool Finite(const Frame& f) { return Finite(f.x) && Finite(f.y) && Finite(f.z) && Finite(f.d); }
// Unit, orthogonal axes (tol on |len - 1| and the dot products): a weapon object matrix is rigid.
inline bool Rigid(const Frame& f, float tol = 1e-2f) {
  if (!Finite(f)) return false;
  return std::fabs(Len(f.x) - 1.f) <= tol && std::fabs(Len(f.y) - 1.f) <= tol && std::fabs(Len(f.z) - 1.f) <= tol &&
         std::fabs(Dot(f.x, f.y)) <= tol && std::fabs(Dot(f.x, f.z)) <= tol && std::fabs(Dot(f.y, f.z)) <= tol;
}
// The local coordinates of a world point (rigid frame).
inline V3 LocalOf(const Frame& f, V3 p) {
  const V3 v = p - f.d;
  return {Dot(v, f.x), Dot(v, f.y), Dot(v, f.z)};
}
// Axis code: +1 / -1 = +x / -x, 2 = y, 3 = z (gta4_vr_arm_body.h AimAxisTable convention), 0 = none.
inline V3 AxisDir(const Frame& f, int axis) {
  const int a = std::abs(axis);
  const V3 v = a == 1 ? f.x : a == 2 ? f.y : a == 3 ? f.z : V3{};
  const float l = Len(v);
  if (!(l > 1e-6f)) return {};
  return v * ((axis < 0 ? -1.f : 1.f) / l);
}
inline const char* AxisName(int axis) {
  static const char* const k[7] = {"-z", "-y", "-x", "?", "+x", "+y", "+z"};
  return axis >= -3 && axis <= 3 ? k[axis + 3] : "?";
}

// ---- the barrel axis from the muzzle locator (ours: GTA IV has no authored barrel axis) ----
constexpr float kBoreMinM = 0.03f;   // the muzzle at least 3 cm along the barrel from the model origin
constexpr float kBoreRatio = 1.5f;   // ... and 1.5 x the rest of its offset (an axis-aligned model)
constexpr float kMuzzleMaxM = 2.0f;  // a muzzle farther than 2 m from the model origin: not this weapon's
enum BoreWhy : int { kBoreOk = 0, kBoreNan = 1, kBoreShort = 2, kBoreFar = 3, kBoreAmbiguous = 4 };
struct Bore {
  int axis = 0;          // axis code, 0 = refused
  float along = 0.f;     // |the dominant component| (m)
  float off = 0.f;       // the rest of the offset (m)
};
inline BoreWhy BoreFromLocal(V3 local, Bore* out) {
  *out = Bore{};
  if (!Finite(local)) return kBoreNan;
  const float c[3] = {local.x, local.y, local.z};
  int k = 0;
  for (int i = 1; i < 3; ++i)
    if (std::fabs(c[i]) > std::fabs(c[k])) k = i;
  const float along = std::fabs(c[k]);
  float rest2 = 0.f;
  for (int i = 0; i < 3; ++i)
    if (i != k) rest2 += c[i] * c[i];
  const float off = std::sqrt(rest2);
  out->along = along;
  out->off = off;
  if (Len(local) > kMuzzleMaxM) return kBoreFar;
  if (along < kBoreMinM) return kBoreShort;
  if (along < kBoreRatio * off) return kBoreAmbiguous;
  out->axis = (k + 1) * (c[k] < 0.f ? -1 : 1);
  return kBoreOk;
}

// "<type>:<barrel>,<up>[;...]" (debug.gta4.vr_arm_aim_axes, the step 6 format): the BARREL axis per type (the up is
// step 6's business). Entries that do not parse are skipped (as gta4_vr_arm_aim.h ParseAxisTable).
constexpr int kTypes = 32;
inline int ParseOneAxis(const char* s, const char** end) {
  const int sign = *s == '+' ? 1 : *s == '-' ? -1 : 0;
  if (!sign) return 0;
  const int a = s[1] == 'x' ? 1 : s[1] == 'y' ? 2 : s[1] == 'z' ? 3 : 0;
  if (!a) return 0;
  *end = s + 2;
  return sign * a;
}
inline int ParseBarrelAxes(const char* text, int8_t (&barrel)[kTypes]) {
  std::memset(barrel, 0, sizeof barrel);
  int n = 0;
  const char* p = text;
  while (p && *p) {
    while (*p == ' ' || *p == ';') ++p;
    if (!*p) break;
    char* q = nullptr;
    const long type = std::strtol(p, &q, 10);
    const char* e = q;
    int b = 0, u = 0;
    if (q != p && *q == ':') {
      b = ParseOneAxis(q + 1, &e);
      if (b && *e == ',') u = ParseOneAxis(e + 1, &e);
    }
    if (b && u && std::abs(b) != std::abs(u) && type >= 0 && type < kTypes && (*e == 0 || *e == ';')) {
      barrel[type] = int8_t(b);
      ++n;
    }
    while (*e && *e != ';') ++e;
    p = e;
  }
  return n;
}

// ---- the shot decision (a pre-hook of a fire-type function, the player's own weapon) ----
constexpr float kMinProjectileM = 1.0f;  // a projectile keeps the game's distance (thrown lob), at least 1 m
constexpr float kFarM = 10.0f;           // the muzzle farther than 10 m from the game's start: refuse (stale matrix)
enum Why : int {
  kOk = 0,
  kOff,          // WEAPON AIM GAME
  kNotPlayer,    // not the player's ped
  kNotFirearm,   // weapon type not a firearm (the game's throw / melee)
  kFireType,     // fire type not 1 / 2 / 3
  kNoObject,     // *(ped+660) == 0 / owner != ped
  kMismatch,     // the fired CWeapon != *(obj+600)
  kMatrix,       // *(obj+32) unreadable / not rigid
  kMuzzle,       // the locator call failed / not finite
  kBore,         // the barrel axis refused (BoreWhy)
  kGameRay,      // the game's start / end not finite
  kFar,          // the muzzle > 10 m from the game's start
  kWhyCount
};
inline const char* WhyName(int w) {
  static const char* const k[kWhyCount] = {"ok",     "off",    "notplayer", "notfirearm", "firetype", "noobj",
                                           "mismatch", "matrix", "muzzle",    "bore",       "gameray",  "far"};
  return w >= 0 && w < kWhyCount ? k[w] : "?";
}
struct ShotIn {
  int mode = kGame;
  bool player = false;       // r4 == the player's ped
  int type = -1;             // *(CWeapon+20)
  int fire = 0;              // info+8 (the function hooked: 1 / 2 / 3)
  bool object = false;       // the weapon object exists and its owner is the player
  bool match = false;        // CWeapon == *(obj+600)
  bool matrix = false;       // *(obj+32) read
  Frame w;                   // the weapon object matrix
  bool muzzle_ok = false;    // sub_8226A0E0 returned
  V3 muzzle;                 // its result (world)
  V3 game_start, game_end;   // *r6 / *r7 (the dispatcher's copies, before the game's scatter)
  float range = 0.f;         // info+24
  int barrel_override = 0;   // vr_arm_aim_axes barrel for this type (0 = auto)
};
struct ShotOut {
  int why = kOff;
  Bore bore;
  int bore_why = kBoreOk;
  V3 start, end, dir;
  float len = 0.f;
};
inline ShotOut DecideShot(const ShotIn& in) {
  ShotOut o;
  const auto refuse = [&o](int w) {
    o.why = w;
    return o;
  };
  if (in.mode != kRdr1) return refuse(kOff);
  if (!in.player) return refuse(kNotPlayer);
  if (!Firearm(in.type)) return refuse(kNotFirearm);
  if (in.fire < kFireInstant || in.fire > kFireProjectile) return refuse(kFireType);
  if (!in.object) return refuse(kNoObject);
  if (!in.match) return refuse(kMismatch);
  if (!in.matrix || !Rigid(in.w)) return refuse(kMatrix);
  if (!in.muzzle_ok || !Finite(in.muzzle)) return refuse(kMuzzle);
  const V3 local = LocalOf(in.w, in.muzzle);
  o.bore_why = BoreFromLocal(local, &o.bore);
  if (o.bore_why == kBoreNan || o.bore_why == kBoreFar || Len(local) < kBoreMinM) return refuse(kMuzzle);
  int axis = o.bore.axis;
  if (in.barrel_override) {
    axis = in.barrel_override;
    o.bore.axis = axis;
    o.bore_why = kBoreOk;
  }
  if (!axis) return refuse(kBore);
  if (!Finite(in.game_start) || !Finite(in.game_end)) return refuse(kGameRay);
  if (Len(in.muzzle - in.game_start) > kFarM) return refuse(kFar);
  const V3 dir = AxisDir(in.w, axis);
  if (!(Len(dir) > .5f)) return refuse(kMatrix);
  const float game_len = Len(in.game_end - in.game_start);
  float len;
  if (in.fire == kFireProjectile) {
    len = std::isfinite(game_len) ? std::max(game_len, kMinProjectileM) : kMinProjectileM;
  } else {
    const float r = std::isfinite(in.range) && in.range > 0.f ? in.range : 0.f;
    len = std::max(std::isfinite(game_len) ? game_len : 0.f, r);
    if (!(len > 0.f)) return refuse(kGameRay);
  }
  o.why = kOk;
  o.dir = dir;
  o.len = len;
  o.start = in.muzzle;
  o.end = in.muzzle + dir * len;
  return o;
}

// ---- WPN: WEAPON AIM RDR1 never fires from the centre ----
// Two ways a WEAPON AIM RDR1 shot came from the centre: (1) DecideShot refused (no weapon object, ambiguous bore, ...)
// and the game's own camera ray was fired (fail closed = the centre); (2) the RDR1 arm path was off (ARM IK CLASSIC,
// AIM ARM ignored), so the weapon object sat in the animated hand that points at the screen centre and its muzzle /
// barrel WERE the centre. RDR1 has neither: its weapon is the tracked controller (VrWeapon.h:47-56 muzzle, :1155-1188
// the barrel). The rule here: WEAPON AIM RDR1 switches the RDR1 arm IK on (ArmIkOn, unless debug.gta4.vr_arm_rdr is
// set), and every player firearm shot is checked against the VR hand's aim ray from the independent pose (g_hands: the
// controller in game world, not the weapon object): the muzzle path is kept only when its start lies on the hand's ray
// (<= 30 cm off it, -20..150 cm along) and its barrel within 20 deg of the hand's aim; otherwise the shot leaves the
// HAND RAY (start 30 cm ahead of the grip, along the controller's aim = the Touch aim pose, gta4_vr_arm_ik.h
// DefaultAimInGrip (0, -.7071, -.7071) in the grip frame). No hand pose at all -> the shot is REFUSED (the game's fire
// function is not called), never the camera ray.
inline bool ArmIkOn(int arm_prop, int arm_row, int weapon_mode) {
  if (arm_prop >= 0) return arm_prop != 0;
  return arm_row != 0 || weapon_mode == kRdr1;
}
struct HandRay {
  bool ok = false;
  V3 pos, fwd;  // the grip position and the unit aim direction (game world)
};
// The aim ray of a grip from its world axes (gta4_vr_player.h VrHands y / z rows).
inline HandRay HandRayFrom(bool valid, V3 pos, V3 y, V3 z) {
  HandRay h;
  const V3 f = y * -.70710678f + z * -.70710678f;
  const float l = Len(f);
  if (!valid || !Finite(pos) || !Finite(f) || !(l > .5f)) return h;
  h.ok = true;
  h.pos = pos;
  h.fwd = f * (1.f / l);
  return h;
}
// WPN P4 two-hand grip (RDR1 H:461-469 limitedArc, H:1976): while the support hand holds the foregrip the holding
// hand's aim turns toward it (to = support grip - holding grip, low-passed: gta4_vr_arm_support.h BendStep), at most
// 90 deg (H:161 twoHandMaxAngle); the shot goes along the turned barrel. The ray start stays at the grip (RDR1 turns the
// aim pose's orientation only). Parallel / antiparallel / degenerate: unchanged (limitedArc false).
constexpr float kTwoHandMaxRad = 90.f * 3.14159265f / 180.f;
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline HandRay BendRay(const HandRay& h, V3 to, bool* bent = nullptr, float max_rad = kTwoHandMaxRad) {
  if (bent) *bent = false;
  if (!h.ok || !Finite(to)) return h;
  const float lt = Len(to);
  if (!(lt > 1e-4f)) return h;
  const V3 t = to * (1.f / lt);
  V3 axis = Cross(h.fwd, t);
  const float s = Len(axis), c = std::clamp(Dot(h.fwd, t), -1.f, 1.f);
  if (s < 1e-5f) return h;
  axis = axis * (1.f / s);
  const float a = std::fmin(std::atan2(s, c), max_rad);
  const V3 f = h.fwd * std::cos(a) + Cross(axis, h.fwd) * std::sin(a);  // Rodrigues, axis perpendicular to fwd
  const float lf = Len(f);
  if (!Finite(f) || !(lf > .5f)) return h;
  HandRay o = h;
  o.fwd = f * (1.f / lf);
  if (bent) *bent = true;
  return o;
}
// The same for a calibrated weapon: the arc is the one that turns the controller's own aim `from`, and the calibrated ray
// goes with it as one piece about the controller's grip point.
inline HandRay BendRayAbout(const HandRay& h, V3 from, V3 pivot, V3 to, bool* bent = nullptr) {
  if (bent) *bent = false;
  const float lf = Len(from), lt = Len(to);
  if (!h.ok || !Finite(from) || !Finite(to) || !Finite(pivot) || !(lf > .5f) || !(lt > 1e-4f)) return h;
  const V3 f = from * (1.f / lf), t = to * (1.f / lt);
  V3 axis = Cross(f, t);
  const float s = Len(axis), c = std::clamp(Dot(f, t), -1.f, 1.f);
  if (s < 1e-5f) return h;
  axis = axis * (1.f / s);
  const float a = std::fmin(std::atan2(s, c), kTwoHandMaxRad);
  const auto turn = [&](V3 v) {
    return v * std::cos(a) + Cross(axis, v) * std::sin(a) + axis * (Dot(axis, v) * (1.f - std::cos(a)));
  };
  HandRay o = h;
  o.fwd = turn(h.fwd);
  o.pos = pivot + turn(h.pos - pivot);
  if (!Finite(o.fwd) || !Finite(o.pos)) return h;
  if (bent) *bent = true;
  return o;
}
struct RayRel {
  float perp = -1.f, along = 0.f, deg = -1.f;  // perp < 0: no ray
};
inline RayRel Relate(const HandRay& h, V3 p, V3 dir) {
  RayRel r;
  if (!h.ok || !Finite(p)) return r;
  const V3 d = p - h.pos;
  r.along = Dot(d, h.fwd);
  r.perp = Len(d - h.fwd * r.along);
  r.deg = AngleDeg(dir, h.fwd);
  return r;
}
constexpr float kHandMuzzleM = 0.30f;  // the hand-ray start: 30 cm ahead of the grip
constexpr float kTrustPerpM = 0.30f, kTrustAlongMinM = -0.20f, kTrustAlongMaxM = 1.50f, kTrustDeg = 20.f;
enum ShotSrc : int { kSrcGameShot = 0, kSrcMuzzle = 1, kSrcHandRay = 2, kSrcRefused = 3, kSrcCount };
inline const char* SrcName(int s) {
  static const char* const k[kSrcCount] = {"GAME", "MUZZLE", "HANDRAY", "REFUSED"};
  return s >= 0 && s < kSrcCount ? k[s] : "?";
}
struct CentreOut {
  int src = kSrcGameShot;
  bool muzzle_off_hand = false;  // the muzzle path was ready but off the hand's ray
  V3 start, end, dir;
  float len = 0.f;
};
inline bool OurShot(const ShotIn& in) {
  return in.mode == kRdr1 && in.player && Firearm(in.type) && in.fire >= kFireInstant && in.fire <= kFireProjectile;
}
inline CentreOut NeverCentre(const ShotIn& in, const ShotOut& o, const HandRay& h) {
  CentreOut c;
  if (!OurShot(in)) return c;  // GAME / not the player / not a firearm: the game's shot, as before
  if (o.why == kOk) {
    const RayRel r = Relate(h, o.start, o.dir);
    const bool on = !h.ok || (r.perp <= kTrustPerpM && r.along >= kTrustAlongMinM && r.along <= kTrustAlongMaxM &&
                              r.deg >= 0.f && r.deg <= kTrustDeg);
    if (on) {
      c.src = kSrcMuzzle;
      c.start = o.start;
      c.end = o.end;
      c.dir = o.dir;
      c.len = o.len;
      return c;
    }
    c.muzzle_off_hand = true;
  }
  if (!h.ok) {
    c.src = kSrcRefused;
    return c;
  }
  const float game_len = Len(in.game_end - in.game_start);
  float len;
  if (in.fire == kFireProjectile) {
    len = std::isfinite(game_len) ? std::max(game_len, kMinProjectileM) : kMinProjectileM;
  } else {
    const float rr = std::isfinite(in.range) && in.range > 0.f ? in.range : 0.f;
    len = std::max(std::isfinite(game_len) ? game_len : 0.f, rr);
    if (!(len > 0.f)) len = 100.f;
  }
  c.src = kSrcHandRay;
  c.start = h.pos + h.fwd * kHandMuzzleM;
  c.dir = h.fwd;
  c.len = len;
  c.end = c.start + h.fwd * len;
  return c;
}
// The sniper scope's line of sight (xr_scope_logic.h SightOf) in the game world: a shot of a sniper aimed through the
// scope starts on that line, abreast of the muzzle, and goes along it, so it passes through the reticle's centre at every
// range. Farther than kSightMaxDeg from the barrel (the lens and the weapon disagree): the barrel's own shot stays.
constexpr float kSightMaxDeg = 45.f, kSightMaxEyeM = 1.2f;
struct SightRay {
  bool ok = false;
  V3 eye, dir;
};
struct SightOut {
  bool used = false;
  float deg = -1.f;  // the barrel's shot against the sight line
  float cm = -1.f;   // the muzzle's distance from it: the miss the barrel's own shot would have
};
inline SightOut AimThroughScope(const ShotIn& in, const SightRay& s, V3 grip, CentreOut& c) {
  SightOut o;
  if (!s.ok || !OurShot(in) || (in.type != 16 && in.type != 17) || (c.src != kSrcMuzzle && c.src != kSrcHandRay)) return o;
  const float l = Len(s.dir);
  if (!Finite(s.eye) || !Finite(s.dir) || !(std::fabs(l - 1.f) < .01f) || Len(s.eye - grip) > kSightMaxEyeM) return o;
  const V3 to = c.start - s.eye;
  const float along = std::max(Dot(to, s.dir), 0.f);
  const V3 start = s.eye + s.dir * along;
  o.deg = AngleDeg(c.dir, s.dir);
  o.cm = Len(c.start - start) * 100.f;
  if (!(o.deg >= 0.f && o.deg <= kSightMaxDeg)) return o;
  c.start = start;
  c.dir = s.dir;
  c.end = start + s.dir * c.len;
  o.used = true;
  return o;
}
// The independent check of one shot (the "shotchk" line): where the shot / rocket actually started and went vs the VR
// hand's ray (g_hands, never the weapon object) and vs the game's own aim camera (the centre).
enum ChkVerdict : int { kChkHand = 0, kChkCentre = 1, kChkAmbig = 2, kChkNoHand = 3, kChkCount };
inline const char* ChkName(int v) {
  static const char* const k[kChkCount] = {"HAND", "CENTRE", "AMBIG", "NOHAND"};
  return v >= 0 && v < kChkCount ? k[v] : "?";
}
constexpr float kChkHandPerpM = 0.35f, kChkHandDeg = 15.f, kChkCamPerpM = 0.15f, kChkCamDeg = 3.f;
struct Chk {
  int verdict = kChkNoHand;
  RayRel hand;               // start vs the hand ray
  float cam_perp = -1.f;     // start's distance from the game camera's ray (m)
  float cam_deg = -1.f;      // dir vs the game camera forward
};
inline Chk CheckShot(const HandRay& h, bool cam_ok, V3 cam_pos, V3 cam_fwd, V3 start, V3 dir) {
  Chk k;
  k.hand = Relate(h, start, dir);
  if (cam_ok) {
    HandRay cam;
    cam.ok = Len(cam_fwd) > .5f && Finite(cam_pos);
    cam.pos = cam_pos;
    cam.fwd = cam.ok ? cam_fwd * (1.f / Len(cam_fwd)) : V3{};
    const RayRel cr = Relate(cam, start, dir);
    k.cam_perp = cr.perp;
    k.cam_deg = cr.deg;
  }
  if (!h.ok) return k;
  const bool hand = k.hand.perp >= 0.f && k.hand.perp <= kChkHandPerpM && k.hand.deg >= 0.f && k.hand.deg <= kChkHandDeg;
  const bool centre = k.cam_perp >= 0.f && k.cam_perp <= kChkCamPerpM && k.cam_deg >= 0.f && k.cam_deg <= kChkCamDeg;
  k.verdict = hand && !centre ? kChkHand : centre && !hand ? kChkCentre : kChkAmbig;
  return k;
}
struct ChkStats {
  uint32_t n = 0, src[kSrcCount] = {}, verdict[kChkCount] = {}, off_hand = 0, rockets = 0;
  float hand_perp_cm_max = 0.f, hand_deg_max = 0.f;
};
inline void ChkNote(ChkStats& s, int src, const Chk& k, bool off_hand) {
  ++s.n;
  if (src >= 0 && src < kSrcCount) ++s.src[src];
  if (k.verdict >= 0 && k.verdict < kChkCount) ++s.verdict[k.verdict];
  if (off_hand) ++s.off_hand;
  if (k.hand.perp >= 0.f) s.hand_perp_cm_max = std::max(s.hand_perp_cm_max, k.hand.perp * 100.f);
  if (k.hand.deg >= 0.f) s.hand_deg_max = std::max(s.hand_deg_max, k.hand.deg);
}
inline int FormatChk(char* out, size_t n, uint32_t i, const char* what, int type, int src, const Chk& k, V3 start,
                     V3 dir) {
  return std::snprintf(out, n,
                       "shotchk %u %s w %d src %s start %.2f %.2f %.2f dir %.3f %.3f %.3f | vs hand ray: perp %.1f cm "
                       "along %.1f cm %.1f deg | vs game cam: perp %.1f cm %.1f deg -> %s",
                       i, what, type, SrcName(src), start.x, start.y, start.z, dir.x, dir.y, dir.z, k.hand.perp * 100.f,
                       k.hand.along * 100.f, k.hand.deg, k.cam_perp * 100.f, k.cam_deg, ChkName(k.verdict));
}
inline int FormatChkStats(char* out, size_t n, const ChkStats& s) {
  return std::snprintf(out, n,
                       "shotchk summary n %u src muzzle %u handray %u refused %u game %u (muzzle off hand %u) | verdict "
                       "HAND %u CENTRE %u AMBIG %u NOHAND %u | rockets %u | max vs hand %.1f cm %.1f deg",
                       s.n, s.src[kSrcMuzzle], s.src[kSrcHandRay], s.src[kSrcRefused], s.src[kSrcGameShot], s.off_hand,
                       s.verdict[kChkHand], s.verdict[kChkCentre], s.verdict[kChkAmbig], s.verdict[kChkNoHand], s.rockets,
                       s.hand_perp_cm_max, s.hand_deg_max);
}

// ---- C2 follow-up: the rocket leaves the muzzle (docs C2 "follow-up") ----
// sub_8226DA80 hands its matrix (r5) to sub_8236DE70, which spawns the projectile at that matrix's POSITION (the weapon
// object = the start of the RPG model in the hand; G21:16662 loc_8236DFC4 copies rows 0..3, the rocket case keeps row 3).
// The muzzle flash is already at the muzzle: sub_8226C308 -> sub_8226AF58 / sub_82269988 place it by locator 3 under the
// same matrix. So only the spawn moves: sub_8236DE70 gets a copy of the matrix whose position is the muzzle.
inline bool RocketFromMuzzle(const ShotIn& in, const ShotOut& o) {
  return o.why == kOk && in.fire == kFireProjectile && Firearm(in.type) && Finite(in.muzzle);
}
constexpr float kRocketMaxMoveM = 2.0f;  // the matrix position farther than 2 m from the muzzle: not this weapon's, refuse
inline bool RocketMoveOk(V3 game_pos, V3 muzzle) {
  return Finite(game_pos) && Finite(muzzle) && Len(muzzle - game_pos) <= kRocketMaxMoveM;
}

// ---- C2 follow-up: NO AUTO AIM (RDR1 vr/VrNoAutoAim.h: the stock hard lock never turns the camera or the body while a
// VR weapon is in hand; RDR1 clears its reticle's lock target / candidate after the stock update). GTA IV's own switch for
// it: DISABLE_PLAYER_LOCKON (sub_825B6148) = ped+564 bit 0x100; the lock-on gate sub_823C40E8 refuses a lock while it is
// set, so LT never acquires ped+824 (the target IS_PLAYER_TARGETTING_ANYTHING reads, sub_825B52A8; the throw task aims at
// it, sub_82687A78 lwz r31,824(r30)). We set the bit while WEAPON AIM RDR1 + a firearm / throwable in the hand and put the
// previous value back when we stop (only if we set it); a new player ped (death) is not touched back.
constexpr uint32_t kPedFlags564 = 564;
constexpr uint32_t kLockOffBit = 0x100u;
constexpr uint32_t kPedTarget = 824;
constexpr uint32_t kInfoFlags = 32;      // info+32 bit 0x40: thrown (sub_82687A78 head: rlwinm r11,r11,26,31,31)
constexpr uint32_t kInfoProjType = 168;  // info+168: the projectile's type (0 = the weapon's own; sub_8226DA80)
constexpr uint32_t kInfoProjKind = 160;  // info(projectile type)+160: kind 0..4 (sub_8236DE70 switch)
inline bool NoAimWant(int mode, bool player, int type, bool throwable) {
  return mode == kRdr1 && player && (Firearm(type) || throwable);
}
struct NoAim {
  uint32_t ped = 0;
  bool owned = false, prior = false;
};
enum NoAimAct : int { kNoAimKeep = 0, kNoAimSet = 1, kNoAimClear = 2 };
// bit = ped+564 & 0x100 now. Returns what to write this frame.
inline int NoAimStep(NoAim& s, uint32_t ped, bool want, bool bit) {
  if (s.owned && s.ped != ped) s.owned = false;  // another ped: the old one is gone, nothing put back
  if (want && ped) {
    if (!s.owned) {
      s.owned = true;
      s.ped = ped;
      s.prior = bit;
    }
    return bit ? kNoAimKeep : kNoAimSet;
  }
  if (s.owned) {
    s.owned = false;
    if (!s.prior && bit) return kNoAimClear;
  }
  return kNoAimKeep;
}
struct NoAimStats {
  uint32_t frames = 0, want = 0, set = 0, cleared = 0, target_frames = 0, target_want = 0;
  float yaw_travel_deg = 0.f;  // sum |player heading step| over the window
};
inline int FormatNoAim(char* out, size_t n, const NoAimStats& s, int mode) {
  return std::snprintf(out, n,
                       "noaim mode %s frames %u want %u set %u cleared %u | lock target frames %u (while want %u) | "
                       "player yaw travel %.1f deg",
                       ModeName(mode), s.frames, s.want, s.set, s.cleared, s.target_frames, s.target_want,
                       s.yaw_travel_deg);
}
// The player's heading (deg) from his matrix forward (row 1 x / y; GTA IV world z up). NaN for a degenerate row.
inline float HeadingDeg(V3 fwd) {
  if (!Finite(fwd) || !(std::fabs(fwd.x) + std::fabs(fwd.y) > 1e-4f)) return NAN;
  return std::atan2(-fwd.x, fwd.y) * 57.2957795f;
}
inline float HeadingStep(float a, float b) {  // |b - a| wrapped to 0..180
  if (!std::isfinite(a) || !std::isfinite(b)) return 0.f;
  float d = std::fmod(std::fabs(b - a), 360.f);
  return d > 180.f ? 360.f - d : d;
}

// ---- the per-type measured barrel axis (published for step 6's auto placement; gta4_vr_arm_aim.h AimSource) ----
// A measured axis is published after kAgreeN agreeing measurements of the same type; a disagreeing one resets it.
constexpr int kAgreeN = 3;
struct AxisLatch {
  int8_t axis[kTypes] = {};
  int8_t cand[kTypes] = {};
  uint8_t agree[kTypes] = {};
};
// Returns the published axis for the type after this measurement (0 = none yet / refused).
inline int AxisMeasure(AxisLatch& l, int type, int axis) {
  if (type < 0 || type >= kTypes) return 0;
  if (!axis) return l.axis[type];
  if (l.cand[type] != axis) {
    l.cand[type] = int8_t(axis);
    l.agree[type] = 1;
  } else if (l.agree[type] < 255) {
    ++l.agree[type];
  }
  if (l.agree[type] >= kAgreeN) l.axis[type] = int8_t(axis);
  else if (l.axis[type] && l.axis[type] != axis) l.axis[type] = 0;  // a different axis: unpublished until it agrees
  return l.axis[type];
}

// ---- the GTA4Weapon log ----
struct Stats {
  uint32_t calls = 0, player = 0, override_n = 0;
  uint32_t why[kWhyCount] = {};
  uint32_t fire[4] = {};
  float d_start_cm_max = 0.f, d_dir_deg_max = 0.f;  // game start vs muzzle, game dir vs barrel (player shots, measured)
};
// One shot line: what the game would have done vs the muzzle / barrel vs the cameras (game's own and the VR eye).
struct ShotLog {
  uint32_t n = 0;
  int mode = kGame, type = -1, fire = 0, why = kOff, axis = 0, bore_why = 0;
  bool measured = false;  // muzzle + matrix read (the comparisons below are valid)
  V3 game_start, game_dir, muzzle, barrel, out_start, out_dir;
  float game_len = 0.f, out_len = 0.f, along = 0.f, off = 0.f;
  bool cam_ok = false, eye_ok = false;
  V3 cam_pos, cam_fwd, eye_pos, eye_fwd;
};
inline int FormatShot(char* out, size_t n, const ShotLog& s) {
  const auto cm = [](V3 a, V3 b) { return Len(a - b) * 100.f; };
  int k = std::snprintf(out, n, "shot %u w %d ft %d mode %s %s | game s %.2f %.2f %.2f dir %.3f %.3f %.3f len %.1f",
                        s.n, s.type, s.fire, ModeName(s.mode), s.why == kOk ? "OVERRIDE" : WhyName(s.why),
                        s.game_start.x, s.game_start.y, s.game_start.z, s.game_dir.x, s.game_dir.y, s.game_dir.z,
                        s.game_len);
  if (k < 0 || size_t(k) >= n) return k;
  if (s.measured) {
    k += std::snprintf(out + k, n - size_t(k),
                       " | muzzle %.2f %.2f %.2f bore %s (%s along %.1f off %.1f cm) barrel %.3f %.3f %.3f | "
                       "game-vs-muzzle %.1f cm %.2f deg",
                       s.muzzle.x, s.muzzle.y, s.muzzle.z, AxisName(s.axis), s.bore_why == kBoreOk ? "ok" : "refused",
                       s.along * 100.f, s.off * 100.f, s.barrel.x, s.barrel.y, s.barrel.z, cm(s.game_start, s.muzzle),
                       AngleDeg(s.game_dir, s.barrel));
  }
  if (k < 0 || size_t(k) >= n) return k;
  if (s.why == kOk)
    k += std::snprintf(out + k, n - size_t(k), " | out s %.2f %.2f %.2f dir %.3f %.3f %.3f len %.1f", s.out_start.x,
                       s.out_start.y, s.out_start.z, s.out_dir.x, s.out_dir.y, s.out_dir.z, s.out_len);
  if (k < 0 || size_t(k) >= n) return k;
  if (s.cam_ok)
    k += std::snprintf(out + k, n - size_t(k), " | gamecam %.2f %.2f %.2f game-vs-cam %.1f cm %.2f deg", s.cam_pos.x,
                       s.cam_pos.y, s.cam_pos.z, cm(s.game_start, s.cam_pos), AngleDeg(s.game_dir, s.cam_fwd));
  if (k < 0 || size_t(k) >= n) return k;
  if (s.eye_ok) {
    k += std::snprintf(out + k, n - size_t(k), " | eye %.2f %.2f %.2f game-vs-eye %.1f cm %.2f deg", s.eye_pos.x,
                       s.eye_pos.y, s.eye_pos.z, cm(s.game_start, s.eye_pos), AngleDeg(s.game_dir, s.eye_fwd));
    if (k >= 0 && size_t(k) < n && s.measured)
      k += std::snprintf(out + k, n - size_t(k), " barrel-vs-eye %.2f deg", AngleDeg(s.barrel, s.eye_fwd));
  }
  return k;
}
inline int FormatStats(char* out, size_t n, const Stats& s, int mode) {
  int k = std::snprintf(out, n, "sum mode %s calls %u player %u override %u ft1 %u ft2 %u ft3 %u | refuse", ModeName(mode),
                        s.calls, s.player, s.override_n, s.fire[1], s.fire[2], s.fire[3]);
  for (int w = kNotPlayer; w < kWhyCount && k >= 0 && size_t(k) < n; ++w)
    k += std::snprintf(out + k, n - size_t(k), " %s %u", WhyName(w), s.why[w]);
  if (k >= 0 && size_t(k) < n)
    k += std::snprintf(out + k, n - size_t(k), " | game-vs-muzzle max %.1f cm %.2f deg", s.d_start_cm_max,
                       s.d_dir_deg_max);
  return k;
}
// The shot lines: at most kShotLinesPerS per second (a full-auto burst is summarised by the 5 s line).
constexpr int kShotLinesPerS = 4;
inline bool ShotLineAllowed(int64_t now_ms, int64_t* window_ms, int* used) {
  if (now_ms - *window_ms >= 1000 || now_ms < *window_ms) {
    *window_ms = now_ms;
    *used = 0;
  }
  if (*used >= kShotLinesPerS) return false;
  ++*used;
  return true;
}

}  // namespace gta4_vr_weapon
