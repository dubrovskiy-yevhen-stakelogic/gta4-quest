#pragma once
// WP: the weapon / aim probe - LOG ONLY, nothing is written to the game. It collects the facts steps 6 (RDR1 derived
// aim pose) and 8 (support hand) need and the code does not give:
//  F5 type: the weapon type read from memory (W = ped+640, slot = *(W), type = *(W + slot*8 + 36): sub_82580748,
//     gta4_recomp.40.cpp:57697-57755) against GET_CURRENT_CHAR_WEAPON (the cheats tick, 20 Hz);
//  F2 obj / mtx: the weapon object *(ped+660) (sub_823D5650, gta4_recomp.25.cpp:13207) and whether *(obj+32) (the
//     entity matrix pointer of other entities, gta4_vr_player.h PlayerAnchor) holds an orthonormal matrix - NOT VERIFIED;
//  F1 w2o: the weapon matrix in the frame of the right wrist our IK wrote in the previous update, sampled at the start
//     of the next update (before the game's update): its spread while the written wrist moves (rigid and without lag
//     -> spread ~0);
//  F3 l2r: the animated left wrist in the animated right wrist's frame (two-handed weapons, before our write);
//  baxis: the weapon matrix axis closest to the right -> left wrist line of a long gun (a hint, not a proof);
//  F4 aim: LT (> 0.5) against task 6 in the task tree (sub_82158F28(*(ped+540)+68, 6), the TU8 free-aim precondition;
//     the cheats tick), the lock-on (IS_PLAYER_TARGETTING_ANYTHING) and *(ped+620) & 0x10 (sub_825C3530, shooting).
// WP2: w2o mean (the mean R and the wrist axis nearest to each weapon
// axis: the per-type R for step 6), wax (while task 6: the weapon axis nearest to the ped's horizontal heading and to
// the world Z: a hint for the axis table), l2w (the animated left wrist in the weapon matrix frame, two-handed), drift6
// (the right wrist's drift only in updates with task 6: does the game re-pose the arm after the hook while aiming).
// Pure (no Android headers), host-tested (quest/vr/tests/vr_arm_ik_tests.cpp TestWProbe*).
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "gta4_vr_arm_body.h"

namespace gta4_vr_wprobe {
namespace A = gta4_vr_armik;
namespace R = gta4_vr_armrdr;

constexpr uint32_t kPedWeapons = 640, kPedWeaponObject = 660, kSlotStride = 8, kSlotType = 36, kMaxSlot = 31;
constexpr uint32_t kObjMatrix = 32, kPedFlags620 = 620, kShootBit = 0x10;
constexpr float kMoveM = .005f;  // w2o: a sample counts only after the written wrist moved 5 mm since the last one

// A finite rigid frame: unit axes (tol), orthogonal (tol), right-handed.
inline bool Orthonormal(const A::Mat34& m, float tol = 1e-2f) {
  if (!A::Finite(m)) return false;
  const auto unit = [tol](A::Vec3 v) { return std::fabs(A::Length(v) - 1.f) <= tol; };
  if (!unit(m.a) || !unit(m.b) || !unit(m.c)) return false;
  if (std::fabs(A::Dot(m.a, m.b)) > tol || std::fabs(A::Dot(m.a, m.c)) > tol || std::fabs(A::Dot(m.b, m.c)) > tol)
    return false;
  return A::Dot(A::Cross(m.a, m.b), m.c) > 0.f;
}
// m in the frame of `frame` (inverse(frame) * m, the gta4_vr_armik column convention: world = frame * rel).
inline A::Mat34 Rel(const A::Mat34& frame, const A::Mat34& m) { return A::InverseAffine(frame) * m; }
// The rotation angle (deg) between two rotations: the angle of a^T b.
inline float RotAngleDeg(const A::Mat33& a, const A::Mat33& b) {
  const A::Mat33 r = A::Transpose(a) * b;
  const float c = std::clamp((r.a.x + r.b.y + r.c.z - 1.f) * .5f, -1.f, 1.f);
  return std::acos(c) / A::kDegToRad;
}

// The spread of a relative transform over a window: position sd (mm, Welford per axis, summed) and the rms rotation
// angle (deg) from the window's first sample.
struct Spread {
  uint32_t n = 0;
  A::Vec3 mean{}, m2{};
  A::Mat33 ref;
  double ang2 = 0.0;
  void Add(const A::Mat34& rel) {
    if (!A::Finite(rel)) return;
    ++n;
    const A::Vec3 d = rel.d - mean;
    mean = mean + d * (1.f / float(n));
    const A::Vec3 d2 = rel.d - mean;
    m2 = m2 + A::Vec3{d.x * d2.x, d.y * d2.y, d.z * d2.z};
    if (n == 1) ref = rel.Rot();
    const double a = RotAngleDeg(ref, rel.Rot());
    ang2 += a * a;
  }
  float PosSdMm() const { return n ? std::sqrt(std::max(0.f, (m2.x + m2.y + m2.z) / float(n))) * 1000.f : 0.f; }
  float RotSdDeg() const { return n ? float(std::sqrt(ang2 / double(n))) : 0.f; }
};
// min / max / sd of a distance (metres in, mm out).
struct Range {
  uint32_t n = 0;
  float lo = 0.f, hi = 0.f;
  double mean = 0.0, m2 = 0.0;
  void Add(float v) {
    if (!std::isfinite(v)) return;
    lo = n ? std::min(lo, v) : v;
    hi = n ? std::max(hi, v) : v;
    ++n;
    const double d = v - mean;
    mean += d / double(n);
    m2 += d * (v - mean);
  }
  float SdMm() const { return n ? float(std::sqrt(std::max(0.0, m2 / double(n)))) * 1000.f : 0.f; }
};
// Which weapon axis is most parallel to a direction: the signed mean of each axis' dot with the (unit) direction.
struct AxisTally {
  uint32_t n = 0;
  double sum[3] = {0.0, 0.0, 0.0};
  void Add(const A::Mat34& w, A::Vec3 dir) {
    const float l = A::Length(dir);
    if (!(l > 1e-3f) || !A::Finite(w)) return;
    const A::Vec3 u = dir * (1.f / l);
    const A::Vec3 ax[3] = {A::Normalize(w.a), A::Normalize(w.b), A::Normalize(w.c)};
    for (int i = 0; i < 3; ++i) sum[i] += A::Dot(ax[i], u);
    ++n;
  }
  // 1..3 = x / y / z, negative = the axis points the other way; 0 = no sample. *dot = its mean |dot|.
  int Best(float* dot) const {
    *dot = 0.f;
    if (!n) return 0;
    int best = 0;
    for (int i = 1; i < 3; ++i)
      if (std::fabs(sum[i]) > std::fabs(sum[best])) best = i;
    *dot = float(std::fabs(sum[best]) / double(n));
    return sum[best] < 0.0 ? -(best + 1) : best + 1;
  }
};
inline const char* AxisName(int axis) {
  switch (axis) {
    case 1: return "+x";
    case -1: return "-x";
    case 2: return "+y";
    case -2: return "-y";
    case 3: return "+z";
    case -3: return "-z";
    default: return "none";
  }
}
// LT against task 6 (t6: 1 / 0, -1 unknown) and the lock-on / shooting bits, per update.
struct AimTally {
  uint32_t n = 0, lt = 0, t6 = 0, both = 0, t6only = 0, ltonly = 0, tgt = 0, shoot = 0, unknown = 0;
  void Add(bool lt_down, int task6, bool target, bool shooting) {
    ++n;
    if (lt_down) ++lt;
    if (target) ++tgt;
    if (shooting) ++shoot;
    if (task6 < 0) {
      ++unknown;
      return;
    }
    const bool t = task6 > 0;
    if (t) ++t6;
    if (t && lt_down) ++both;
    else if (t) ++t6only;
    else if (lt_down) ++ltonly;
  }
};

// Guest reads (read-only; false = not readable).
inline bool MemWeaponType(const uint8_t* base, uint32_t ped, int* type) {
  if (!R::GuestPtr(ped)) return false;
  const uint32_t w = ped + kPedWeapons;
  const uint32_t slot = R::Be32(base + w);
  if (slot > kMaxSlot) return false;
  *type = int32_t(R::Be32(base + w + slot * kSlotStride + kSlotType));
  return true;
}
inline uint32_t WeaponObject(const uint8_t* base, uint32_t ped) {
  if (!R::GuestPtr(ped)) return 0;
  const uint32_t obj = R::Be32(base + ped + kPedWeaponObject);
  return R::GuestPtr(obj) ? obj : 0;
}
inline bool WeaponMatrix(const uint8_t* base, uint32_t obj, A::Mat34* m) {
  if (!R::GuestPtr(obj)) return false;
  const uint32_t p = R::Be32(base + obj + kObjMatrix);
  if (!R::GuestPtr(p)) return false;
  *m = R::LoadMat34BE(base + p);
  return true;
}
inline bool TwoHanded(int type) { return R::TwoHandedWeapon(type); }

struct Probe {
  uint32_t samples = 0;
  int type_nat = -1, type_mem = -1;
  uint32_t type_n = 0, type_agree = 0;
  uint32_t obj = 0, mtx = 0, mtx_n = 0;  // obj: updates with a weapon object; mtx: of those, an orthonormal *(obj+32)
  Spread w2o;
  bool have_last_wrist = false;
  A::Vec3 last_wrist{};
  Spread l2r;
  Range l2r_dist;
  AxisTally baxis;
  AimTally aim;
  uint32_t refuse_ptr = 0;  // 'wprefuse tick' prints aim.unknown (task 6 not published)
  // WP2
  AxisTally wax_fwd, wax_up;
  Spread l2w;
  uint32_t drift6 = 0;
  float drift6_cm = 0.f, drift6_deg = 0.f;
  // IK4 hook B (the probe fix): w2o split by "the first player skeleton update after a weapon placement" (paired: the
  // weapon matrix against the wrist it was placed from) and every other update (other: the SAME weapon matrix against a
  // newer wrist), each with its own 5 mm movement gate. w2o above stays as it was (old logs, old parsers).
  Spread w2o_p, w2o_o;
  bool have_last_p = false, have_last_o = false;
  A::Vec3 last_p{}, last_o{};
};
// The pairing of one player skeleton update: true = the first update since the last placement (the placement counter
// moved since the previous update); *seen keeps the counter value of the previous update (skeleton hook only).
inline bool PairedUpdate(uint32_t place_count_now, uint32_t* seen) {
  const bool paired = place_count_now != *seen;
  *seen = place_count_now;
  return paired;
}
// The wrist axis (+-x / y / z, AxisName codes) nearest to a direction given in the wrist frame.
inline int NearestAxis(A::Vec3 v) {
  const float c[3] = {v.x, v.y, v.z};
  int best = 0;
  for (int i = 1; i < 3; ++i)
    if (std::fabs(c[i]) > std::fabs(c[best])) best = i;
  if (!(std::fabs(c[best]) > 0.f)) return 0;
  return c[best] < 0.f ? -(best + 1) : best + 1;
}

// F1: the weapon matrix against the right wrist our IK wrote (start of the next update). Counted only while that wrist
// moves (>= kMoveM since the last counted sample): a resting hand says nothing about lag.
// paired: 1 = the first update after a placement, 0 = another update, -1 = unknown (only w2o, as before the split).
inline bool AddW2o(Probe& p, const A::Mat34& written_wrist, const A::Mat34& weapon, int paired = -1) {
  if (!A::Finite(written_wrist) || !Orthonormal(weapon)) return false;
  if (paired >= 0) {  // the split (own gates: the old w2o below is unchanged)
    Spread& s = paired ? p.w2o_p : p.w2o_o;
    bool& have = paired ? p.have_last_p : p.have_last_o;
    A::Vec3& last = paired ? p.last_p : p.last_o;
    if (!have || A::Length(written_wrist.d - last) >= kMoveM) {
      have = true;
      last = written_wrist.d;
      s.Add(Rel(written_wrist, weapon));
    }
  }
  if (p.have_last_wrist && A::Length(written_wrist.d - p.last_wrist) < kMoveM) return false;
  p.have_last_wrist = true;
  p.last_wrist = written_wrist.d;
  p.w2o.Add(Rel(written_wrist, weapon));
  return true;
}
// The distance between the mean weapon positions in the wrist frame of the two classes (mm; 0 without both).
inline float W2oSplitMm(const Probe& p) {
  if (!p.w2o_p.n || !p.w2o_o.n) return 0.f;
  return A::Length(p.w2o_p.mean - p.w2o_o.mean) * 1000.f;
}
// F3 / baxis: the animated wrists of a two-handed weapon (before our write), the weapon matrix when there is one.
inline void AddWrists(Probe& p, int type, const A::Mat34& anim_right, const A::Mat34& anim_left, const A::Mat34* weapon) {
  if (!TwoHanded(type) || !A::Finite(anim_right) || !A::Finite(anim_left)) return;
  p.l2r.Add(Rel(anim_right, anim_left));
  p.l2r_dist.Add(A::Length(anim_left.d - anim_right.d));
  if (weapon && Orthonormal(*weapon)) {
    p.baxis.Add(*weapon, anim_left.d - anim_right.d);
    p.l2w.Add(Rel(*weapon, anim_left));  // WP2 l2w: is the left wrist fixed on the weapon
  }
}
// WP2 wax (only updates with task 6 == 1): the weapon axis nearest to the ped's horizontal heading and to the world up.
inline void AddAimAxes(Probe& p, int task6, const A::Mat34& weapon, A::Vec3 heading) {
  if (task6 != 1 || !Orthonormal(weapon) || !A::Finite(heading)) return;
  const A::Vec3 h{heading.x, heading.y, 0.f};
  if (!(A::Length(h) > 1e-3f)) return;
  p.wax_fwd.Add(weapon, h);
  p.wax_up.Add(weapon, {0.f, 0.f, 1.f});
}
// WP2 drift6: the right wrist drift (gta4_vr_arm_body.h WristDrift of our last write) only in updates with task 6.
inline void AddDrift6(Probe& p, int task6, bool moved, float cm, float deg) {
  if (task6 != 1 || !moved) return;
  ++p.drift6;
  p.drift6_cm = std::max(p.drift6_cm, cm);
  p.drift6_deg = std::max(p.drift6_deg, deg);
}
// F5 / F2: the types and the object / matrix candidate.
inline void AddType(Probe& p, int nat, bool mem_ok, int mem) {
  ++p.samples;
  p.type_nat = nat;
  p.type_mem = mem_ok ? mem : -1;
  if (nat >= 0 && mem_ok) {
    ++p.type_n;
    if (nat == mem) ++p.type_agree;
  }
}
inline void AddObject(Probe& p, uint32_t obj, bool matrix_read, const A::Mat34& m) {
  if (!obj) return;
  ++p.obj;
  if (!matrix_read) return;
  ++p.mtx_n;
  if (Orthonormal(m)) ++p.mtx;
}

// The GTA4Arm group (5 s). Empty when the switch is off and nothing was counted (the line is then the previous one).
inline void Format(char* out, size_t n, const Probe& p, bool on) {
  out[0] = 0;
  if (!on && p.samples == 0 && p.w2o.n == 0 && p.refuse_ptr == 0) return;
  float dot = 0.f, dfwd = 0.f, dup = 0.f;
  const int axis = p.baxis.Best(&dot);
  const int afwd = p.wax_fwd.Best(&dfwd), aup = p.wax_up.Best(&dup);
  // w2o mean: the weapon origin in the wrist frame (mm) and, per weapon axis x / y / z, the nearest wrist axis (the
  // window's first sample: Spread::ref).
  const A::Vec3 m = p.w2o.mean * 1000.f;
  const bool have = p.w2o.n > 0;
  std::snprintf(out, n,
                " | wprobe type nat %d mem %d agree %u/%u | obj %u/%u mtx %u/%u | w2o pos_sd %.1f mm rot_sd %.2f deg n %u "
                "mean %.0f %.0f %.0f mm ax %s %s %s "
                "| l2r dist %.0f..%.0f mm sd %.1f mm pos_sd %.1f mm rot_sd %.2f deg n %u | baxis %s dot %.2f | aim n %u "
                "lt %u t6 %u both %u t6only %u ltonly %u tgt %u shoot %u | wax fwd %s %.2f up %s %.2f n %u | l2w pos_sd "
                "%.1f mm rot_sd %.2f deg n %u | drift6 frames %u max %.2f cm %.2f deg | wprefuse ptr %u tick %u"
                " | w2o_p pos_sd %.1f mm rot_sd %.2f deg n %u | w2o_o pos_sd %.1f mm rot_sd %.2f deg n %u | w2o_d %.1f mm",
                p.type_nat, p.type_mem, p.type_agree, p.type_n, p.obj, p.samples, p.mtx, p.mtx_n, p.w2o.PosSdMm(),
                p.w2o.RotSdDeg(), p.w2o.n, have ? m.x : 0.f, have ? m.y : 0.f, have ? m.z : 0.f,
                AxisName(have ? NearestAxis(p.w2o.ref.a) : 0), AxisName(have ? NearestAxis(p.w2o.ref.b) : 0),
                AxisName(have ? NearestAxis(p.w2o.ref.c) : 0), p.l2r_dist.n ? p.l2r_dist.lo * 1000.f : 0.f,
                p.l2r_dist.n ? p.l2r_dist.hi * 1000.f : 0.f, p.l2r_dist.SdMm(), p.l2r.PosSdMm(), p.l2r.RotSdDeg(), p.l2r.n,
                AxisName(axis), dot, p.aim.n, p.aim.lt, p.aim.t6, p.aim.both, p.aim.t6only, p.aim.ltonly, p.aim.tgt,
                p.aim.shoot, AxisName(afwd), dfwd, AxisName(aup), dup, p.wax_fwd.n, p.l2w.PosSdMm(), p.l2w.RotSdDeg(),
                p.l2w.n, p.drift6, p.drift6_cm, p.drift6_deg, p.refuse_ptr, p.aim.unknown, p.w2o_p.PosSdMm(),
                p.w2o_p.RotSdDeg(), p.w2o_p.n, p.w2o_o.PosSdMm(), p.w2o_o.RotSdDeg(), p.w2o_o.n, W2oSplitMm(p));
}
// After printing: a new window (the w2o "last wrist" too).
inline void ResetWindow(Probe& p) { p = Probe{}; }

}  // namespace gta4_vr_wprobe
