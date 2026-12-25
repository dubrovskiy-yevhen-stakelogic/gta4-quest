#pragma once
// Step 6 + the F1 fake pattern: the RDR1 VR "Derived" wrist target of a held firearm and the unattended wrist pattern
// that measures whether the weapon follows an IK-written wrist. Pure (no Android headers), host-tested
// (quest/vr/tests/vr_arm_ik_tests.cpp TestAim*, TestFake*, oracles O1-O4).
//
// RDR1 (native\src): B = vr/VrBody.h, H = vr/VrHolsters.h, W = vr/VrWeapon.h, T = engine/TrackedWeaponPose.h.
//  - DerivedWristFrom = wristFromAttachment (B:849-852) verbatim: the wrist -> attachment relation of this frame kept.
//  - AimPlacementRot  = the BARREL placement (T:31-38): the barrel along the aim forward, the up = the grip up
//    orthogonalised against it (refused below 0.01), right = forward x up. GTA IV has no authored muzzle locator: which
//    axes of the weapon matrix *(obj+32) are the barrel / up is a per-type table (debug.gta4.vr_arm_aim_axes, EMPTY in
//    code until the probe's `wax` / a person fills it: no guessed offsets).
//  - the wrist anchor (W:70-72, W:585-594, anchor WRIST): wrist = grip - wristM 0.055 * the RAW aim forward (W:568).
//  - pitch / roll corrections (W:566-569).
//  - LimitedArc = detail::limitedArc (H:461-469), the two-hand bend (H:1976).
// OURS (no RDR1 counterpart, see the design §1.3): the weapon is not a bone of the GTA IV skeleton, so the wrist ->
// weapon relation R is measured one update late (inverse(the right wrist's final global) * the weapon matrix at the start
// of the next update) and LATCHED (RelTracker: the mean of 16 stable samples, broken after 10 samples off by > 40 mm /
// 20 deg) - an instantaneous R in the formula would loop a one-frame weapon lag back into the target. The Free <-> Derived
// switch crossfades over 0.12 s (RDR1's riding crossfade B:1778-1786; on foot RDR1 switches instantly, B:1798).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "gta4_vr_arm_body.h"
#include "gta4_vr_arm_wprobe.h"  // Spread (log of the R samples)

namespace gta4_vr_armaim {
namespace A = gta4_vr_armik;
namespace R = gta4_vr_armrdr;

constexpr float kWristM = 0.055f;                         // RDR1 W:87 Config::wristM{0.055f}
constexpr float kFadeS = 0.12f;                           // RDR1 B:156 mountFadeMs{120.f}
constexpr float kTwoHandMaxRad = 90.f * 3.14159265f / 180.f;  // RDR1 H:161 twoHandMaxAngle
constexpr float kUpMinLen = 0.01f;                        // RDR1 T:36 (up along the barrel)
constexpr float kReachMaxDeg = 75.f;                      // ours: Derived vs the free target (a wrong axis table)
// RelTracker (ours, design §1.3)
constexpr int kLatchN = 16, kBreakN = 10;
constexpr float kStableMm = 2.f, kStableDeg = 1.f, kBreakMm = 40.f, kBreakDeg = 20.f;
// SCOPE2: a period-2 alternation is stable too - each sample within kStableMm / kStableDeg of the one two back and
// within kAltMm of the previous one. The held sniper outside the game's aim task (LT withheld for the VR scope, t6 0)
// runs two player skeleton updates per game frame and the game re-places the hand 1.1 cm (0.00 deg) on one of them: R
// alternated by ~11 mm (pos_sd 5.6 mm, rot_sd 0.00 deg) and never latched (arefuse equip 400 / 5 s, Derived 0), so the
// rifle kept the game's grip offset ~20 deg off the aim. Motion at constant speed still never latches (the sample two
// back is twice as far as the previous one). The latched R = the mean of both phases (rotation exact; the Derived
// target uses only R's rotation, its position is the grip anchor RDR1 W:587).
constexpr float kAltMm = 15.f;

// GTA IV eWeapon (gta4_vr_cheats.cpp table): 7 pistol, 9 desert eagle, 10 / 11 shotguns, 12 micro SMG, 13 SMG, 14 AK-47,
// 15 M4, 16 / 17 snipers, 18 rocket launcher. The bat, knife, grenade, molotov stay on the free target (RDR1 B:1652:
// knife / throwables are free + Native fingers too). The split into "firearm" is ours.
inline bool Firearm(int type) { return type == 7 || type == 9 || (type >= 10 && type <= 18); }

// RDR1 wristFromAttachment (B:849-852) verbatim.
inline A::Mat34 DerivedWristFrom(const A::Mat34& attachment, const A::Mat34& wrist, const A::Mat34& attach) {
  const A::Mat34 rel = A::InverseAffine(wrist) * attach;  // attachment bone in the wrist frame
  return attachment * A::InverseAffine(rel);
}
// The same with the relation given (the latched R: the weapon matrix in the wrist frame).
inline A::Mat34 DerivedWrist(const A::Mat34& placement, const A::Mat34& rel) { return placement * A::InverseAffine(rel); }

// RDR1 H:461-469 detail::limitedArc in this file's vector type (same operations in the same order: bit for bit, O2):
// the shortest-arc rotation turning `from` towards `to`, limited to maxAngle. False when degenerate.
inline bool LimitedArc(A::Vec3 from, A::Vec3 to, float maxAngle, A::Quat* out) {
  const float lf = A::Length(from), lt = A::Length(to);
  if (!(lf > 1e-4f) || !(lt > 1e-4f)) return false;
  from = from * (1 / lf);
  to = to * (1 / lt);
  A::Vec3 axis = A::Cross(from, to);
  const float s = A::Length(axis), c = std::fmax(-1.f, std::fmin(1.f, A::Dot(from, to)));
  if (s < 1e-5f) return false;  // parallel (nothing to do) or antiparallel (axis undefined)
  axis = axis * (1 / s);
  const float angle = std::fmin(std::atan2(s, c), maxAngle);
  const float h = .5f * angle;
  *out = A::Quat{axis.x * std::sin(h), axis.y * std::sin(h), axis.z * std::sin(h), std::cos(h)};
  return true;
}
// RDR1 W:469-472 axisRotate (Rodrigues, unit axis).
inline A::Vec3 AxisRotate(A::Vec3 v, A::Vec3 axis, float radians) {
  const float c = std::cos(radians), s = std::sin(radians);
  const float d = A::Dot(axis, v);
  const A::Vec3 x = A::Cross(axis, v);
  return {v.x * c + x.x * s + axis.x * d * (1 - c), v.y * c + x.y * s + axis.y * d * (1 - c),
          v.z * c + x.z * s + axis.z * d * (1 - c)};
}

// ---- the per-type axis table (debug.gta4.vr_arm_aim_axes "<type>:<barrel>,<up>[;...]", e.g. "10:+x,+z") ----
// Axis codes: +1 / -1 = +x / -x of the weapon matrix, 2 = y, 3 = z, 0 = none.
inline int ParseAxis(const char* s, const char** end) {
  int sign = 0;
  if (*s == '+') sign = 1;
  else if (*s == '-') sign = -1;
  if (!sign) return 0;
  const int a = s[1] == 'x' ? 1 : s[1] == 'y' ? 2 : s[1] == 'z' ? 3 : 0;
  if (!a) return 0;
  *end = s + 2;
  return sign * a;
}
// Entries that do not parse are skipped. Returns the number of entries set.
inline int ParseAxisTable(const char* text, R::AimAxisTable* t) {
  *t = R::AimAxisTable{};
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
      b = ParseAxis(q + 1, &e);
      if (b && *e == ',') u = ParseAxis(e + 1, &e);
    }
    if (b && u && std::abs(b) != std::abs(u) && type >= 0 && type < R::AimAxisTable::kTypes && (*e == 0 || *e == ';')) {
      t->barrel[type] = int8_t(b);
      t->up[type] = int8_t(u);
      ++n;
    }
    while (*e && *e != ';') ++e;
    p = e;
  }
  return n;
}

// RDR1 T:31-38 with the weapon matrix axes of the table: column |barrel| = the aim forward (signed), column |up| = the
// grip up orthogonalised against it (signed), the third column completes a right-handed frame. False = degenerate
// (no / same axes, up along the barrel: RDR1's length < 0.01 refusal).
inline bool AimPlacementRot(A::Vec3 fwd, A::Vec3 up, int barrel, int up_axis, A::Mat33* out) {
  const int bi = std::abs(barrel) - 1, ui = std::abs(up_axis) - 1;
  if (bi < 0 || bi > 2 || ui < 0 || ui > 2 || bi == ui) return false;
  if (!A::Finite(fwd) || !A::Finite(up)) return false;
  const float fl = A::Length(fwd);
  if (!(fl > 1e-6f)) return false;
  const A::Vec3 f = fwd * (1.f / fl);
  A::Vec3 u = up - f * A::Dot(up, f);
  const float ul = A::Length(u);
  if (!std::isfinite(ul) || ul < kUpMinLen) return false;
  u = u * (1.f / ul);
  A::Vec3 ax[3];
  ax[bi] = barrel > 0 ? f : -f;
  ax[ui] = up_axis > 0 ? u : -u;
  const int k = 3 - bi - ui;
  ax[k] = A::Cross(ax[(k + 1) % 3], ax[(k + 2) % 3]);
  *out = A::Mat33{ax[0], ax[1], ax[2]};
  return true;
}
// C2 WEAPON AIM RDR1 (ours): a type with only the MEASURED barrel axis (gta4_vr_weapon_aim.h BoreFromLocal, no up
// axis): the weapon of the free hand hold (free_wrist * rel) turned by the shortest arc that puts its barrel on the aim
// forward - the barrel exactly as RDR1's BARREL placement (T:31-38), the roll from the hand (the controller grip
// through the hand rig) instead of an authored up axis. False = degenerate (no / bad axis, the barrel opposite the
// aim).
inline bool AutoPlacementRot(A::Vec3 fwd, const A::Mat34& free_wrist, const A::Mat34& rel, int barrel, A::Mat33* out) {
  const int bi = std::abs(barrel);
  if (bi < 1 || bi > 3 || !A::Finite(fwd) || !A::Finite(free_wrist) || !A::Finite(rel)) return false;
  const float fl = A::Length(fwd);
  if (!(fl > 1e-6f)) return false;
  const A::Vec3 f = fwd * (1.f / fl);
  const A::Mat33 w = A::Orthonormalize((free_wrist * rel).Rot());
  const A::Vec3 col = bi == 1 ? w.a : bi == 2 ? w.b : w.c;
  const A::Vec3 b = A::Normalize(barrel > 0 ? col : -col, {0, 0, 0});
  if (!(A::Length(b) > .5f)) return false;
  const float c = A::Dot(b, f);
  if (c < -0.9999f) return false;  // the barrel points back: the axis is undefined (and the hold is not this weapon's)
  A::Quat q;
  if (!LimitedArc(b, f, 3.14159265f, &q)) q = A::Quat{};  // parallel already
  *out = A::FromQuat(q) * w;
  return true;
}
// RDR1 W:566-569: pitch turns the aim forward and up about the aim right (+ = muzzle up); roll turns the up about the
// forward by -roll.
inline void PitchRoll(A::Vec3* fwd, A::Vec3* up, float pitch_deg, float roll_deg) {
  constexpr float deg = 3.14159265f / 180.f;
  if (pitch_deg != 0.f) {
    const A::Vec3 right = A::Normalize(A::Cross(*fwd, *up), {1, 0, 0});
    *fwd = A::Normalize(AxisRotate(*fwd, right, pitch_deg * deg));
    *up = A::Normalize(AxisRotate(*up, right, pitch_deg * deg));
  }
  if (roll_deg != 0.f) *up = A::Normalize(AxisRotate(*up, A::Normalize(*fwd), -roll_deg * deg));
}
// The aim forward of a grip in the world: the grip axes times the aim direction in the grip frame (A.h HandInGrip's
// convention; today DefaultAimInGrip, after step 6a the measured constant).
inline A::Vec3 AimForward(const R::HandInput& h, A::Vec3 aim_in_grip) {
  return A::Normalize(h.x * aim_in_grip.x + h.y * aim_in_grip.y + h.z * aim_in_grip.z, {0, 0, 0});
}

// ---- RelTracker: the latched wrist -> weapon relation R (ours, design §1.3) ----
struct RelDiffV {
  float mm = 0, deg = 0;
};
inline RelDiffV RelDiff(const A::Mat34& a, const A::Mat34& b) {
  RelDiffV d;
  d.mm = A::Length(a.d - b.d) * 1000.f;
  const A::Mat33 r = A::Transpose(A::Orthonormalize(a.Rot())) * A::Orthonormalize(b.Rot());
  d.deg = std::acos(std::clamp((r.a.x + r.b.y + r.c.z - 1.f) * .5f, -1.f, 1.f)) / A::kDegToRad;
  if (!std::isfinite(d.mm) || !std::isfinite(d.deg)) d.mm = d.deg = 1e9f;
  return d;
}
struct RelTracker {
  enum : uint8_t { kEmpty = 0, kCollect = 1, kLatched = 2, kBroken = 3 };
  uint8_t state = kEmpty;
  int type = -1;
  uint32_t obj = 0;
  int run = 0, bad = 0;
  bool have_prev = false, have_prev2 = false;
  A::Mat34 prev{}, prev2{}, latched{};
  A::Vec3 sum_d{}, sum_a{}, sum_b{};
  uint32_t latches = 0, breaks = 0;  // since the last reset of the counters (5 s log window)
};
inline void RelNoWeapon(RelTracker& t) {
  const uint32_t l = t.latches, b = t.breaks;
  t = RelTracker{};
  t.latches = l;
  t.breaks = b;
}
// One sample of R this update: `rel` = inverse(right wrist final global of the last update) * weapon matrix now.
inline void RelSample(RelTracker& t, int type, uint32_t obj, const A::Mat34& rel) {
  if (t.state == RelTracker::kEmpty || type != t.type || obj != t.obj) {  // a weapon change: collect again
    RelNoWeapon(t);
    t.type = type;
    t.obj = obj;
    t.state = RelTracker::kCollect;
  }
  if (!A::Finite(rel)) {
    t.run = 0;
    t.have_prev = t.have_prev2 = false;
    return;
  }
  if (t.state == RelTracker::kLatched) {  // check only: R is never re-learned while latched
    const RelDiffV d = RelDiff(rel, t.latched);
    if (d.mm > kBreakMm || d.deg > kBreakDeg) {
      if (++t.bad >= kBreakN) {
        t.state = RelTracker::kBroken;
        ++t.breaks;
        t.bad = 0;
        t.run = 0;
        t.have_prev = t.have_prev2 = false;
      }
    } else {
      t.bad = 0;
    }
    return;
  }
  bool stable = false;
  if (t.have_prev) {
    const RelDiffV d = RelDiff(rel, t.prev);
    stable = d.mm <= kStableMm && d.deg <= kStableDeg;
    if (!stable && t.have_prev2 && d.mm <= kAltMm && d.deg <= kStableDeg) {  // SCOPE2 period-2 alternation
      const RelDiffV d2 = RelDiff(rel, t.prev2);
      stable = d2.mm <= kStableMm && d2.deg <= kStableDeg;
    }
  }
  if (!stable) {
    t.run = 1;
    t.sum_d = rel.d;
    t.sum_a = rel.a;
    t.sum_b = rel.b;
  } else {
    ++t.run;
    t.sum_d = t.sum_d + rel.d;
    t.sum_a = t.sum_a + rel.a;
    t.sum_b = t.sum_b + rel.b;
  }
  t.prev2 = t.prev;
  t.have_prev2 = t.have_prev;
  t.prev = rel;
  t.have_prev = true;
  if (t.run >= kLatchN) {
    const float inv = 1.f / float(t.run);
    t.latched = A::MakeMat34(A::FrameXY(t.sum_a * inv, t.sum_b * inv), t.sum_d * inv);
    t.state = RelTracker::kLatched;
    t.bad = 0;
    ++t.latches;
  }
}
// The relation is the game's constant grip of a weapon type: a weapon of a type latched before starts latched, so it comes
// into the hand along the barrel instead of turning there half a second later. A wrong one breaks like any other.
struct RelCache {
  bool ok[R::AimAxisTable::kTypes] = {};
  A::Mat34 rel[R::AimAxisTable::kTypes];
};
inline void RelSample(RelTracker& t, RelCache& c, int type, uint32_t obj, const A::Mat34& rel) {
  const bool known = type >= 0 && type < R::AimAxisTable::kTypes;
  if (known && c.ok[type] && (t.state == RelTracker::kEmpty || type != t.type || obj != t.obj)) {
    RelNoWeapon(t);
    t.type = type;
    t.obj = obj;
    t.latched = c.rel[type];
    t.state = RelTracker::kLatched;
  }
  const uint8_t was = t.state;
  RelSample(t, type, obj, rel);
  if (!known || t.state == was) return;
  if (t.state == RelTracker::kBroken) c.ok[type] = false;
  if (t.state == RelTracker::kLatched) c.ok[type] = true, c.rel[type] = t.latched;
}
// One update. `in_right`: the weapon sits in the right hand. In the left hand or in flight its place says nothing about the
// right grip: nothing is learned and nothing is forgotten, so it follows at once when it comes back to the right hand.
// `rel` = nullptr: no firearm in the hand.
inline void RelUpdate(RelTracker& t, RelCache& c, bool in_right, int type, uint32_t obj, const A::Mat34* rel) {
  if (!in_right) return;
  if (rel) RelSample(t, c, type, obj, *rel);
  else RelNoWeapon(t);
}
inline bool RelFollows(const RelTracker& t, int type, uint32_t obj) {
  return t.state == RelTracker::kLatched && t.type == type && t.obj == obj;
}

// Task 6 (g_player_task6) is published by the cheats tick only while it is wanted (vr_arm_wprobe / vr_arm_aim 2) and
// keeps its last value after the publisher stops. ReadArmRdrSettings stores -1 (unknown) on a rising edge of "wanted",
// before it publishes the flags, so a stale 1 from an earlier window never reads as aiming. True = store -1 now.
inline bool Task6WantRises(bool& was, bool want) {
  const bool rise = want && !was;
  was = want;
  return rise;
}

// ---- the source of the right wrist target (step 6) ----
enum AimRefuse : uint32_t {
  kRefType = 1u,    // weapon type unreadable (-1) / not a firearm
  kRefObj = 2u,     // no weapon object *(ped+660)
  kRefMtx = 4u,     // *(obj+32) unreadable / not orthonormal (1e-2)
  kRefRel = 8u,     // no latch of R (or the check broke it)
  kRefCalib = 16u,  // no axes for this type in vr_arm_aim_axes
  kRefAimv = 32u,   // grip forward not finite / up along the barrel (T:36)
  kRefReach = 64u,  // Derived turned > 75 deg from the free target (ours)
  kRefEquip = 128u, // the latch is still collecting after a weapon change
  kRefT6 = 256u,    // mode 2 without task 6
};
constexpr int kAimRefuseBits = 9;
struct AimIn {
  int mode = 0;          // 0 off, 1 RDR1 (Derived while a firearm is in the hand), 2 only while task 6 == 1
  int type = -1;         // the weapon type this update (memory, F5)
  uint32_t obj = 0;      // the weapon object (0 = none)
  bool mtx = false;      // its matrix is readable and orthonormal
  int task6 = -1;        // 1 / 0, -1 unknown
  const RelTracker* rel = nullptr;
  const R::AimAxisTable* axes = nullptr;
  float pitch_deg = 0, roll_deg = 0;
  A::Vec3 aim_in_grip = A::DefaultAimInGrip();
  const A::Vec3* bend_to = nullptr;  // step 8 two-hand aim (support - holding grip, filtered) or nullptr
  // WEAPON CALIBRATION: the holding controller's own aim and grip point (h is the calibrated pose). The bend is found from
  // them and turns the calibrated weapon as one piece about that point: the calibration stays on top. nullptr: from h.
  const A::Vec3 *bend_from = nullptr, *bend_pivot = nullptr;
};
struct AimOut {
  bool derived = false;
  bool bent = false;
  uint32_t refuse = 0;  // AimRefuse bit (the first refusal), 0 = derived / off
  A::Mat34 target{};
  float reach_deg = -1.f;  // vr-fixw item 3: the guard's angle (un-bent derived vs free), -1 = not reached
};
// h: the holding (right) controller, valid. free_target: FreeHandTarget of it (the reach guard's reference).
inline AimOut AimSource(const AimIn& in, const R::HandInput& h, const A::Mat34& free_target) {
  AimOut o;
  const auto refuse = [&o](uint32_t bit) {
    o.refuse = bit;
    return o;
  };
  if (in.mode <= 0) return o;
  if (!Firearm(in.type)) return refuse(kRefType);
  if (in.mode == 2 && in.task6 != 1) return refuse(kRefT6);
  if (!in.obj) return refuse(kRefObj);
  if (!in.mtx) return refuse(kRefMtx);
  if (!in.rel) return refuse(kRefRel);
  if (!RelFollows(*in.rel, in.type, in.obj))
    return refuse(in.rel->state == RelTracker::kCollect && in.rel->type == in.type && in.rel->obj == in.obj ? kRefEquip
                                                                                                          : kRefRel);
  if (!in.axes || in.type < 0 || in.type >= R::AimAxisTable::kTypes) return refuse(kRefCalib);
  const bool table = in.axes->barrel[in.type] && in.axes->up[in.type];
  const int auto_barrel = in.axes->auto_barrel[in.type];  // C2 WEAPON AIM RDR1 (0 otherwise)
  if (!table && !auto_barrel) return refuse(kRefCalib);
  const A::Vec3 raw = AimForward(h, in.aim_in_grip);
  if (!A::Finite(raw) || !(A::Length(raw) > .5f) || !A::Finite(h.pos)) return refuse(kRefAimv);
  A::Vec3 fwd = raw, up = h.y, pos = h.pos;
  A::Mat33 straight;  // the weapon before the bend
  bool rigid = false;
  A::Quat bend_q{};
  // A long gun brought close to the face to aim must not turn vertical: the reach guard (ours; RDR1 has none) is there
  // for a WRONG AXIS TABLE - a constant offset of the hold. It used to measure the BENT target: the two-hand bend (RDR1
  // H:1976, up to 90 deg toward the support hand) adds the angle between the holding controller's forward and the line
  // to the support hand, which is largest exactly at the face (the right wrist bent at the cheek, the left hand on the
  // fore-end ahead): base + bend > 75 deg -> refused -> the Free source -> the AK hung in its animation hold (barrel
  // up) for as long as the hand stayed at the face. The guard now judges the un-bent placement (the hold itself); the
  // bend is applied after it, as in RDR1.
  {
    A::Vec3 f0 = raw, u0 = h.y;
    PitchRoll(&f0, &u0, in.pitch_deg, in.roll_deg);
    A::Mat33 p0;
    if (table ? !AimPlacementRot(f0, u0, in.axes->barrel[in.type], in.axes->up[in.type], &p0)
              : !AutoPlacementRot(f0, free_target, in.rel->latched, auto_barrel, &p0))
      return refuse(kRefAimv);
    straight = p0;
    const A::Mat34 t0 = DerivedWrist(A::MakeMat34(p0, {}), in.rel->latched);
    if (!A::Finite(t0)) return refuse(kRefAimv);
    o.reach_deg = RelDiff(t0, free_target).deg;
    if (o.reach_deg > kReachMaxDeg) return refuse(kRefReach);
  }
  if (in.bend_to) {  // RDR1 H:1976: the arc turns both the aim and the grip (its up)
    A::Quat q;
    if (LimitedArc(in.bend_from ? *in.bend_from : fwd, *in.bend_to, kTwoHandMaxRad, &q)) {
      fwd = A::Rotate(q, fwd);
      up = A::Rotate(q, up);
      o.bent = true;
      if (in.bend_from && in.bend_pivot) {
        rigid = true;
        bend_q = q;
        pos = *in.bend_pivot + A::Rotate(q, pos - *in.bend_pivot);
      }
    }
  }
  PitchRoll(&fwd, &up, in.pitch_deg, in.roll_deg);
  A::Mat33 p;
  if (rigid) p = A::FromQuat(bend_q) * straight;
  else if (table ? !AimPlacementRot(fwd, up, in.axes->barrel[in.type], in.axes->up[in.type], &p)
            : !AutoPlacementRot(fwd, free_target, in.rel->latched, auto_barrel, &p))
    return refuse(kRefAimv);
  A::Mat34 t = DerivedWrist(A::MakeMat34(p, {}), in.rel->latched);
  t.d = pos - raw * kWristM;  // RDR1 W:587: the RAW forward (W:568), not the pitched / bent one
  if (!A::Finite(t)) return refuse(kRefAimv);
  o.derived = true;
  o.target = t;
  return o;
}

// ---- the target source crossfade (RDR1 B:1778-1786 riding crossfade, used on foot here: ours) ----
enum Source : int { kSrcNone = 0, kSrcFree = 1, kSrcDerived = 2, kSrcSupport = 3, kSrcFake = 4 };
struct TargetFade {
  int src = kSrcNone;
  float t = 1.f;
  A::Mat34 from{}, last{};
  bool have = false;
};
// fading: set when this step blended (counter `fade`).
inline A::Mat34 FadeStep(TargetFade& f, int src, const A::Mat34& target, float dt, bool* fading = nullptr,
                         float seconds = kFadeS) {
  if (f.have && f.src != kSrcNone && src != f.src && seconds > 0.f) {
    f.from = f.last;
    f.t = 0.f;
  }
  f.src = src;
  A::Mat34 out = target;
  if (fading) *fading = false;
  if (f.t < 1.f) {
    f.t = seconds > 0.f ? std::min(1.f, f.t + std::max(dt, 0.f) / seconds) : 1.f;
    const float s = f.t * f.t * (3.f - 2.f * f.t);
    out = R::BlendTarget(f.from, target, s);
    if (fading) *fading = true;
  }
  f.last = out;
  f.have = true;
  return out;
}

// ---- F1: the unattended wrist pattern (debug.gta4.vr_arm_fake "<mm>[,<hz>[,<deg>]]", design §3.2) ----
struct FakeCfg {
  float mm = 0.f, hz = 0.5f, deg = 15.f;
  bool On() const { return mm > 0.f; }
};
// "" / "0" = off. mm 0..150, hz 0.1..2 (0.5), deg 0..45 (15).
inline FakeCfg ParseFake(const char* text) {
  FakeCfg c;
  if (!text || !*text) return c;
  float v[3] = {0.f, 0.5f, 15.f};
  const int n = std::sscanf(text, "%f,%f,%f", &v[0], &v[1], &v[2]);
  if (n < 1 || !std::isfinite(v[0]) || !(v[0] > 0.f)) return c;
  c.mm = std::clamp(v[0], 0.f, 150.f);
  c.hz = n >= 2 && std::isfinite(v[1]) ? std::clamp(v[1], 0.1f, 2.f) : 0.5f;
  c.deg = n >= 3 && std::isfinite(v[2]) ? std::clamp(v[2], 0.f, 45.f) : 15.f;
  return c;
}
// The right wrist target: the animated wrist pushed `mm` forward and circling with radius `mm` in the body's right / up
// plane, turned about the body up by deg * sin(wt). No controller, no head pose: works with nobody in the headset.
inline A::Mat34 FakeWristTarget(const A::Mat34& anim_wrist, const R::Basis& b, float t, const FakeCfg& c) {
  const float a = c.mm * .001f, w = 2.f * 3.14159265f * c.hz * t;
  const A::Vec3 d = anim_wrist.d + b.forward * a + b.right * (a * std::sin(w)) + b.up * (a * std::cos(w));
  const A::Mat33 rot = A::FromQuat(A::AxisAngle(b.up, c.deg * A::kDegToRad * std::sin(w))) * A::Orthonormalize(anim_wrist.Rot());
  return A::MakeMat34(rot, d);
}

// ---- the GTA4Arm summary groups (5 s): "" while the switch is off and nothing was counted ----
struct AimLog {
  uint32_t derived = 0, free = 0, fade = 0, t6 = 0;
  uint32_t refuse[kAimRefuseBits] = {};
  void Refuse(uint32_t bit) {
    for (int i = 0; i < kAimRefuseBits; ++i)
      if (bit == (1u << i)) ++refuse[i];
  }
  gta4_vr_wprobe::Spread rel;  // the R samples of the window
};
inline void FormatAim(char* out, size_t n, const AimLog& l, int mode, const RelTracker& t, bool on) {
  out[0] = 0;
  uint32_t any = l.derived | l.free | l.fade | l.t6 | l.rel.n | t.latches | t.breaks;
  for (uint32_t r : l.refuse) any |= r;
  if (!on && !any) return;
  // arefuse order: type obj mtx rel calib aimv reach equip t6
  std::snprintf(out, n,
                " | aim %d src D %u F %u fade %u t6 %u | rel %s latch %u brk %u pos_sd %.1f mm rot_sd %.2f deg n %u | "
                "arefuse type %u obj %u mtx %u rel %u calib %u aimv %u reach %u equip %u t6 %u",
                mode, l.derived, l.free, l.fade, l.t6,
                t.state == RelTracker::kLatched ? "LATCHED" : t.state == RelTracker::kCollect ? "COLLECT"
                                                    : t.state == RelTracker::kBroken            ? "BROKEN"
                                                                                                : "NONE",
                t.latches, t.breaks, l.rel.PosSdMm(), l.rel.RotSdDeg(), l.rel.n, l.refuse[0], l.refuse[1], l.refuse[2],
                l.refuse[3], l.refuse[4], l.refuse[5], l.refuse[6], l.refuse[7], l.refuse[8]);
}
inline void FormatFake(char* out, size_t n, const FakeCfg& c, uint32_t frames) {
  out[0] = 0;
  if (!c.On() && !frames) return;
  std::snprintf(out, n, " | wfake %.0f mm %.2f hz %.0f deg n %u", c.mm, c.hz, c.deg, frames);
}

}  // namespace gta4_vr_armaim
