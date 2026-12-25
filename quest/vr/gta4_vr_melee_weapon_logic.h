// VR: a melee weapon (baseball bat, pool cue, knife) held in a VR hand as a physical body. Pure logic (std only),
// host-tested by quest/vr/tests/vr_melee_weapon_tests.cpp (bash quest/vr/tests/run_vr_melee_weapon_tests.sh).
//
// The weapon is a segment grip -> tip with a radius (RDR1 VrMeleeMath.h bladeStep). Each tick the segment of the previous
// tick is swept to the current one and tested against ped capsules and car hulls. The swing is measured in the tracking
// space: the previous segment is carried into the current world frame of the hand, so walking, a snap turn or a moving
// platform never add speed or length to the sweep. One strike per contact: the next one needs the weapon to leave the
// body that was hit or the tip to slow down; a contact that starts inside a body strikes only when moving into it (pulling
// the weapon out is no hit).
//
// The segment in the grip frame comes from the drawn weapon: the longest side of its model box (GET_MODEL_DIMENSIONS)
// placed by the weapon object's matrix, taken while the hand is still (Learner). Until then: along the grip's -Z axis
// (OpenXR: the axis of the closed fist, from the little finger to the thumb) with the length of the type.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "gta4_vr_hands_car_logic.h"
#include "gta4_vr_hands_logic.h"
#include "gta4_vr_melee_game_logic.h"

namespace gta4_vr_meleeweapon {

namespace R = gta4_vr_hands::rdr;
namespace H = gta4_vr_hands;
namespace HC = gta4_vr_hcar;
namespace MG = gta4_vr_meleegame;
using R::Vec3;

enum Type : int { kBat = 1, kCue = 2, kKnife = 3 };  // GTA IV weapon ids
inline bool IsMelee(int weapon) { return weapon >= kBat && weapon <= kKnife; }
inline const char* Name(int weapon) { return weapon == kBat ? "bat" : weapon == kCue ? "cue" : weapon == kKnife ? "knife" : "-"; }

// ---- per type ----
struct Profile {
  float length, radius;     // m, used until the drawn weapon is measured (radius: always)
  float minMps, heavyMps;   // speed at the contact point: the least that strikes, a heavy hit
  float maxMps;             // full damage from here on
  int damageMin, damageMax; // health units (a ped has 100 to lose; a fist takes 11 / 16)
  float kick;               // x KickImpulse
  bool blunt;               // knocks down (scripted ragdoll); a knife leaves the reaction to the engine
  float carKg;              // the impulse on a car per m/s
  float carHp, dentScale;   // DAMAGE_CAR: health per m/s; the dent's depth is damage x scale (its last number)
};
inline const Profile& ProfileOf(int weapon) {
  static constexpr Profile p[3] = {
      {.80f, .035f, 2.5f, 6.f, 11.f, 20, 55, 1.f, true, 4.f, 6.f, 2.f},
      {1.30f, .025f, 2.5f, 6.f, 11.f, 17, 40, .7f, true, 2.5f, 4.f, 1.4f},
      {.24f, .02f, 1.4f, 3.5f, 6.f, 22, 45, .2f, false, .5f, 1.f, .95f}};
  return p[size_t(std::clamp(weapon, int(kBat), int(kKnife)) - 1)];
}

// ---- which hand ----
// The hand that holds the melee weapon (0 left, 1 right), -1 = none or not tracked.
inline int WeaponHand(int weapon, bool leftHold, bool leftOk, bool rightOk) {
  if (!IsMelee(weapon)) return -1;
  const int h = leftHold ? 0 : 1;
  return (h ? rightOk : leftOk) ? h : -1;
}
// With the physical weapon no swing presses the game's melee; the other hand is an empty physical hand.
inline MG::HandMasks PhysicalMasks(int weaponHeldIn, bool leftOk, bool rightOk) {
  MG::HandMasks m;
  if (leftOk && weaponHeldIn != 0) m.physical |= 1u;
  if (rightOk && weaponHeldIn != 1) m.physical |= 2u;
  return m;
}

// ---- the segment in the grip frame ----
struct Shaft {
  Vec3 base{}, tip{};
  bool ok = false;
  float Length() const { return (tip - base).length(); }
};
inline Shaft DefaultShaft(int weapon, float length = 0.f) {
  Shaft s;
  s.tip = Vec3(0, 0, -1) * (length > .1f && length < 2.f ? length : ProfileOf(weapon).length);
  s.ok = true;
  return s;
}
// The segment of a model box in the model frame: along the longest side through the middle of the other two, from the
// point nearest the hand to the end farther from it.
inline Shaft ShaftOfBox(Vec3 mn, Vec3 mx, Vec3 handLocal) {
  Shaft s;
  if (!R::finite(mn) || !R::finite(mx) || !R::finite(handLocal)) return s;
  const float d[3] = {mx.x - mn.x, mx.y - mn.y, mx.z - mn.z}, lo[3] = {mn.x, mn.y, mn.z}, hi[3] = {mx.x, mx.y, mx.z},
              hand[3] = {handLocal.x, handLocal.y, handLocal.z};
  const int k = d[0] >= d[1] && d[0] >= d[2] ? 0 : d[1] >= d[2] ? 1 : 2;
  const float side = std::max(d[(k + 1) % 3], d[(k + 2) % 3]);
  if (!(d[k] > .12f) || d[k] > 2.5f || !(side >= 0.f) || side > d[k]) return s;
  float b[3], t[3];
  for (int i = 0; i < 3; ++i) b[i] = t[i] = .5f * (lo[i] + hi[i]);
  b[k] = std::clamp(hand[k], lo[k], hi[k]);
  t[k] = hi[k] - hand[k] >= hand[k] - lo[k] ? hi[k] : lo[k];
  s.base = {b[0], b[1], b[2]};
  s.tip = {t[0], t[1], t[2]};
  s.ok = s.Length() > .08f;
  return s;
}
// Takes the measured segment once it repeats while the hand is still (the drawn weapon lags the controller by a frame).
struct Learner {
  Shaft cand{}, shaft{};
  int same = 0;
  static constexpr int kRepeat = 4;
  static constexpr float kNear = .025f, kGripMax = .20f;
  // True when `shaft` was (re)taken from this sample.
  bool Feed(const Shaft& now, bool still) {
    if (!still || !now.ok || !R::finite(now.base) || !R::finite(now.tip) || now.base.length() > kGripMax || now.Length() > 2.f) {
      same = 0;
      return false;
    }
    const bool rep = same > 0 && (now.base - cand.base).length() < kNear && (now.tip - cand.tip).length() < kNear;
    same = rep ? same + 1 : 1;
    if (!rep) cand = now;
    if (same < kRepeat) return false;
    if (shaft.ok && (shaft.base - now.base).length() < kNear && (shaft.tip - now.tip).length() < kNear) return false;
    shaft = now;
    return true;
  }
};

// ---- frames ----
// A rigid frame: axes and origin. The hand's grip in the tracking space and in the world.
struct Frame {
  Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, p{};
};
inline Vec3 Out(const Frame& f, Vec3 l) { return f.p + f.x * l.x + f.y * l.y + f.z * l.z; }
inline Vec3 In(const Frame& f, Vec3 w) {
  const Vec3 d = w - f.p;
  return {R::dot(d, f.x), R::dot(d, f.y), R::dot(d, f.z)};
}

// ---- the sweep ----
struct Sweep {
  bool ok = false;           // a continuous step from the previous tick
  Vec3 b0{}, t0{}, b1{}, t1{};  // the previous and the current segment, both in the CURRENT world frame
  float dt = 0, tipMps = 0;
  float Reach() const { return std::max((b1 - b0).length(), (t1 - t0).length()); }
  // A point of the segment (u 0 base .. 1 tip) at the time t 0..1; the length is kept while it turns.
  Vec3 At(float u, float t) const {
    const Vec3 b = b0 + (b1 - b0) * t, d = (t0 - b0) * (1.f - t) + (t1 - b1) * t;
    const float len = (t0 - b0).length() * (1.f - t) + (t1 - b1).length() * t;
    return b + R::normalized(d, {0, 0, 1}) * (len * u);
  }
  Vec3 Velocity(float u) const { return dt > 0.f ? (At(u, 1.f) - At(u, 0.f)) / dt : Vec3{}; }
};
struct Tuning {
  float stepM = .03f;      // the largest move of the tip between two tests
  int stepMax = 64;
  float rearmMps = 1.f;    // the tip below this re-arms
  float exitM = .05f;      // outside the body by this re-arms
  float inwardCos = .3f;   // a contact that starts inside strikes only when moving inward
  float maxTipMps = 60.f, maxTravelM = 2.f, maxDt = .1f;
};
struct Body {
  bool valid = false;
  Vec3 baseL{}, tipL{};
  uint64_t us = 0;
  uint32_t latch = 0;      // the target of the last strike until re-armed (0 = armed)
  void Reset() { *this = Body{}; }
};
// One tick: the segment in the grip frame, the grip in the tracking space and in the world.
inline Sweep Advance(Body& b, const Shaft& s, const Frame& local, const Frame& world, uint64_t us, const Tuning& t) {
  Sweep w;
  const Vec3 baseL = Out(local, s.base), tipL = Out(local, s.tip);
  if (!s.ok || !R::finite(baseL) || !R::finite(tipL) || !R::finite(world.p)) {
    b.valid = false;
    return w;
  }
  w.b1 = Out(world, s.base);
  w.t1 = Out(world, s.tip);
  w.b0 = w.b1;
  w.t0 = w.t1;
  if (b.valid && us > b.us) {
    w.dt = float(us - b.us) * 1e-6f;
    const float travel = (tipL - b.tipL).length();
    if (w.dt >= .001f && w.dt <= t.maxDt && travel < t.maxTravelM && travel / w.dt < t.maxTipMps) {
      w.ok = true;
      w.b0 = Out(world, In(local, b.baseL));
      w.t0 = Out(world, In(local, b.tipL));
      w.tipMps = travel / w.dt;
    }
  }
  b.valid = true;
  b.baseL = baseL;
  b.tipL = tipL;
  b.us = us;
  if (w.ok && w.tipMps < t.rearmMps) b.latch = 0;
  return w;
}

struct Contact {
  bool hit = false, inside = false;  // inside: already in contact at the start of the step
  float t = 0, u = 0;                // time in the step, place on the segment
  int part = -1;                     // capsule index / hull face
  Vec3 point{}, n{};                 // world point on the weapon, outward normal
  Vec3 v{};                          // the weapon's own velocity there (world axes)
  float mps = 0;
};
inline bool Strikes(const Contact& c, float minMps, const Tuning& t) {
  return c.hit && std::isfinite(c.mps) && c.mps >= minMps && (!c.inside || -R::dot(c.v, c.n) >= t.inwardCos * c.mps);
}
inline int Steps(const Sweep& w, const Tuning& t) { return std::clamp(int(std::ceil(w.Reach() / t.stepM)), 1, t.stepMax); }

// The first contact with a ped body.
inline Contact HitBody(const Sweep& w, const R::Body& body, float radius, const Tuning& t) {
  Contact c;
  if (!w.ok) return c;
  // a cheap refusal: the whole sweep far from every capsule
  const Vec3 mid = (w.b0 + w.t0 + w.b1 + w.t1) * .25f;
  float span = 0;
  for (const Vec3 p : {w.b0, w.t0, w.b1, w.t1}) span = std::max(span, (p - mid).length());
  bool near = false;
  for (unsigned i = 0; i < body.count && !near; ++i) {
    const auto& k = body.capsules[i];
    near = std::sqrt(R::pointSegmentDistance2(mid, k.a, k.b)) <= span + .1f + k.radius + radius;
  }
  if (!near) return c;
  const int n = Steps(w, t);
  for (int i = 0; i <= n; ++i) {
    const float f = float(i) / float(n);
    const Vec3 a = w.At(0.f, f), e = w.At(1.f, f);
    float deepest = 0.f;
    for (unsigned k = 0; k < body.count; ++k) {
      const auto& cap = body.capsules[k];
      float s{}, q{};
      const float gap = std::sqrt(R::segmentSegmentDistance2(a, e, cap.a, cap.b, s, q)) - cap.radius - radius;
      if (!(gap < deepest)) continue;
      deepest = gap;
      c.hit = true;
      c.part = int(k);
      c.u = s;
      c.point = a + (e - a) * s;
      c.n = c.point - (cap.a + (cap.b - cap.a) * q);
    }
    if (!c.hit) continue;
    c.inside = i == 0;
    c.t = f;
    c.v = w.Velocity(c.u);
    c.mps = c.v.length();
    c.n = R::normalized(c.n, R::normalized(-c.v, {0, 0, 1}));
    return c;
  }
  return c;
}
inline bool TouchesBody(const Sweep& w, const R::Body& body, float radius) {
  for (unsigned k = 0; k < body.count; ++k) {
    float s{}, q{};
    const auto& cap = body.capsules[k];
    const float r = cap.radius + radius;
    if (R::segmentSegmentDistance2(w.b1, w.t1, cap.a, cap.b, s, q) <= r * r) return true;
  }
  return false;
}

// The first contact with a car: points along the weapon against the hull pieces (car.m = the car now). An open door or a
// missing window lets the weapon through that side.
constexpr float kPointGapM = .08f;
inline HC::V3 Arr(Vec3 v) { return {v.x, v.y, v.z}; }
inline Contact HitCar(const Sweep& w, const HC::CarIn& car, float radius, const HC::Levers& l, const Tuning& t) {
  Contact c;
  if (!w.ok || !car.hull.ok) return c;
  const float len = (w.t1 - w.b1).length();
  const HC::V3 mid = HC::ToLocal(car.m, Arr((w.b1 + w.t1) * .5f));
  if (HC::BoxDist(car.box, mid) > len + w.Reach() + .1f) return c;
  const int n = Steps(w, t), m = std::clamp(int(std::ceil(len / kPointGapM)), 2, 24);
  std::array<HC::V3, 25> prev{};
  for (int j = 0; j <= m; ++j) prev[size_t(j)] = HC::ToLocal(car.m, Arr(w.At(float(j) / float(m), 0.f)));
  for (int i = 0; i <= n; ++i) {
    const float f = float(i) / float(n);
    float deepest = -1.f;
    for (int j = 0; j <= m; ++j) {
      const float u = float(j) / float(m);
      const HC::V3 p = HC::ToLocal(car.m, Arr(w.At(u, f)));
      for (int k = 0; k < HC::kPieceCount; ++k) {
        const HC::ProbeHit h = HC::ProbePiece(car.hull.piece[size_t(k)], p, prev[size_t(j)], radius);
        if (!h.hit || !(h.depth > deepest)) continue;
        // through an open side: that side does not stop it, nor do the other faces from within
        const bool side = h.face == HC::kFaceRight || h.face == HC::kFaceLeft;
        if ((side || HC::InsidePiece(car.hull.piece[size_t(k)], prev[size_t(j)], radius)) &&
            HC::BandOpen(car.open, HC::SideBand(car.box, car.open.twoDoor, p, l), HC::PieceId(k)))
          continue;
        deepest = h.depth;
        c.hit = true;
        c.part = h.face;
        c.u = u;
        const HC::V3 nw = HC::DirToWorld(car.m, h.n);
        c.n = {nw[0], nw[1], nw[2]};
      }
      prev[size_t(j)] = p;
    }
    if (!c.hit) continue;
    c.inside = i == 0;
    c.t = f;
    c.point = w.At(c.u, f);
    c.v = w.Velocity(c.u);
    c.mps = c.v.length();
    return c;
  }
  return c;
}
inline bool TouchesCar(const Sweep& w, const HC::CarIn& car, float radius) {
  const int m = std::clamp(int(std::ceil((w.t1 - w.b1).length() / kPointGapM)), 2, 24);
  for (int j = 0; j <= m; ++j) {
    const HC::V3 p = HC::ToLocal(car.m, Arr(w.At(float(j) / float(m), 1.f)));
    for (const auto& pc : car.hull.piece)
      if (HC::InsidePiece(pc, p, radius)) return true;
  }
  return false;
}

// What one step of the sweep strikes (contacts that pass Strikes): the first body or hull in its way; broken glass lets the
// weapon through the hull, nothing hides a ped.
enum Target : int { kHitNone = 0, kHitPed, kHitCar };
inline Target FirstHit(const Contact& ped, const Contact& car, bool glass) {
  if (ped.hit && !(car.hit && car.t < ped.t)) return kHitPed;
  return car.hit && !glass ? kHitCar : kHitNone;
}

// ---- what a strike does ----
inline float Power(const Profile& p, float mps) {
  return std::isfinite(mps) ? std::clamp((mps - p.minMps) / (p.maxMps - p.minMps), 0.f, 1.f) : 0.f;
}
// zone: gta4_vr_hands_logic.h BuildPedBody (0 head / neck, 5..8 limbs). script: a mission ped takes the damage, its fall is
// the engine's (a scripted ragdoll would break into the task its script gave it).
inline H::PedPlan PlanPed(const H::Config& c, int weapon, float mps, int zone, bool script = false) {
  H::PedPlan r{};
  const Profile& p = ProfileOf(weapon);
  if (!IsMelee(weapon) || !std::isfinite(mps) || mps < p.minMps) return r;
  const bool heavy = mps >= p.heavyMps;
  const float part = zone == 0 ? 1.5f : R::limbZone(zone) ? .8f : 1.f;
  r.kind = heavy ? H::kPlanWeaponHeavy : H::kPlanWeapon;
  r.weapon = weapon;
  r.damage = int(std::lround((float(p.damageMin) + float(p.damageMax - p.damageMin) * Power(p, mps)) * part));
  r.forceRagdoll = p.blunt && !script;
  r.ragMinMs = heavy ? c.knockMinMs : c.staggerMinMs;
  r.ragMaxMs = heavy ? c.knockMaxMs : c.staggerMaxMs;
  r.kickNs = p.kick * H::KickImpulse(c, mps);
  r.hapticAmp = heavy ? 1.f : .75f;
  r.hapticMs = heavy ? 80 : 55;
  return r;
}
struct CarPlan {
  float damage = 0, dentScale = 0, impulseNs = 0;
  bool heavy = false;
};
inline CarPlan PlanCar(int weapon, float mps) {
  const Profile& p = ProfileOf(weapon);
  CarPlan r;
  if (!IsMelee(weapon) || !std::isfinite(mps) || mps < p.minMps) return r;
  const float v = std::min(mps, p.maxMps);
  r.damage = p.carHp * v;
  r.dentScale = p.dentScale;
  r.impulseNs = p.carKg * v;
  r.heavy = mps >= p.heavyMps;
  return r;
}

// The engine / petrol tank health to leave after a strike: strikes stop at the floor (0 and below = fire); a car already
// under it keeps what it had, one that burns is left alone.
constexpr float kCarHealthFloor = 300.f;
inline float KeptHealth(float before, float after) {
  if (!std::isfinite(before) || !std::isfinite(after) || before <= 0.f) return after;
  return std::max(after, std::min(before, kCarHealthFloor));
}

// ---- the synthetic swing (debug.gta4.vr_hands_test "bat[_car][_left][:mps]", also cue / knife) ----
struct TestSpec {
  int weapon = 0;  // 0 = not a weapon test
  bool car = false, left = false;
};
inline TestSpec ParseTest(const char* text) {
  TestSpec s;
  if (!text) return s;
  char w[24] = {};
  size_t n = 0;
  while (text[n] && text[n] != ':' && n + 1 < sizeof w) {
    w[n] = text[n];
    ++n;
  }
  const auto eat = [&](const char* part) {
    size_t k = 0;
    while (part[k]) ++k;
    if (n < k) return false;
    for (size_t i = 0; i < k; ++i)
      if (w[n - k + i] != part[i]) return false;
    n -= k;
    return true;
  };
  const bool left = eat("_left"), car = eat("_car");
  int type = 0;
  for (int t = kBat; t <= kKnife; ++t) {
    const char* nm = Name(t);
    size_t k = 0;
    while (nm[k] && k < n && w[k] == nm[k]) ++k;
    if (!nm[k] && k == n) type = t;
  }
  if (!type) return s;
  s.weapon = type;
  s.car = car;
  s.left = left;
  return s;
}
// A flat swing round the grip, which stands off the target so that 3/4 of the weapon's length reaches it: still, through,
// still, back. The frame's -Z is the weapon (DefaultShaft), the origin the target. False = the test is over.
constexpr float kTestArc = 1.2f, kTestStill = .3f, kTestPause = .8f;  // rad to each side, s, s
inline float TestSeconds(float length, float mps) { return kTestStill + 2.f * (2.f * kTestArc * length / mps) + kTestPause + .4f; }
inline bool TestFrame(float t, Vec3 dir, float length, float mps, Frame* out) {
  if (!(mps > .1f) || !(length > .05f) || !std::isfinite(t) || t < 0.f || t > TestSeconds(length, mps)) return false;
  const float w = mps / length, T = 2.f * kTestArc / w;
  float a = kTestArc;
  if (t < kTestStill) a = -kTestArc;
  else if (t < kTestStill + T) a = -kTestArc + (t - kTestStill) * w;
  else if (t > kTestStill + T + kTestPause) a = std::max(-kTestArc, kTestArc - (t - kTestStill - T - kTestPause) * w);
  const Vec3 f = R::normalized(Vec3(dir.x, dir.y, 0.f), {1, 0, 0}), side{-f.y, f.x, 0.f};
  const Vec3 s = f * std::cos(a) + side * std::sin(a);
  out->z = -s;
  out->y = {0, 0, 1};
  out->x = R::cross(out->y, out->z);
  out->p = f * (-.75f * length);
  return true;
}

}  // namespace gta4_vr_meleeweapon
