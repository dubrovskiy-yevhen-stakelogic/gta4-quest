// Pure math of the first-person eye point and the arm IK, shared by gta4_vr_camera.cpp / gta4_vr_ik.cpp and the host
// test quest/vr/tests/vr_body_tests.cpp (no guest memory, no Android).
//
// Axes: the camera works in OpenXR view-basis axes (x right, y up, -z forward); the IK in game world space (Z up,
// right-handed). Every switch keeps its earlier behaviour under a named value (see the props in the doc).
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gta4_vr_body {

struct V {
  float x = 0, y = 0, z = 0;
};
inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V operator*(V a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V Cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Length(V a) { return std::sqrt(Dot(a, a)); }
inline V Normalize(V a, V fallback = {0, 0, 1}) {
  const float l = Length(a);
  return l > 1e-6f && std::isfinite(l) ? a * (1.0f / l) : fallback;
}
// Component of a perpendicular to the unit vector n, normalized (fallback when a is (anti)parallel to n).
inline V PerpNormalize(V a, V n, V fallback) { return Normalize(a - n * Dot(a, n), fallback); }

struct M {  // rotation, columns c0..c2 (R v = c0 v.x + c1 v.y + c2 v.z)
  V c0{1, 0, 0}, c1{0, 1, 0}, c2{0, 0, 1};
  V operator*(V v) const { return c0 * v.x + c1 * v.y + c2 * v.z; }
};
inline M operator*(const M& a, const M& b) { return {a * b.c0, a * b.c1, a * b.c2}; }

// Minimal rotation taking direction u onto direction v (solver).
inline M RotationBetween(V u, V v) {
  u = Normalize(u);
  v = Normalize(v);
  const V axis = Cross(u, v);
  const float c = Dot(u, v), s = Length(axis);
  if (s < 1e-6f) return {};
  const V k = axis * (1.0f / s);
  const float t = 1.0f - c;
  auto column = [&](V e) { return e * c + Cross(k, e) * s + k * (Dot(k, e) * t); };
  return {column({1, 0, 0}), column({0, 1, 0}), column({0, 0, 1})};
}
// Rotation mapping the orthonormal frame (a0, a1, a2) onto (b0, b1, b2).
inline M FrameToFrame(V a0, V a1, V a2, V b0, V b1, V b2) {
  auto column = [&](V e) { return b0 * Dot(a0, e) + b1 * Dot(a1, e) + b2 * Dot(a2, e); };
  return {column({1, 0, 0}), column({0, 1, 0}), column({0, 0, 1})};
}
inline M AxisAngleM(V axis, float radians) {
  const V k = Normalize(axis);
  const float c = std::cos(radians), s = std::sin(radians), t = 1.0f - c;
  auto column = [&](V e) { return e * c + Cross(k, e) * s + k * (Dot(k, e) * t); };
  return {column({1, 0, 0}), column({0, 1, 0}), column({0, 0, 1})};
}

struct Q {
  float x = 0, y = 0, z = 0, w = 1;
};
inline V Rotate(Q q, V v) {  // v + 2w(q x v) + 2 q x (q x v)
  const V u{q.x, q.y, q.z};
  const V t = Cross(u, v) * 2.0f;
  return v + t * q.w + Cross(u, t);
}
inline Q QuatFromM(const M& m) {  // m orthonormal
  const float m00 = m.c0.x, m11 = m.c1.y, m22 = m.c2.z;
  const float tr = m00 + m11 + m22;
  Q q;
  if (tr > 0.0f) {
    const float s = std::sqrt(tr + 1.0f) * 2.0f;
    q = {(m.c1.z - m.c2.y) / s, (m.c2.x - m.c0.z) / s, (m.c0.y - m.c1.x) / s, 0.25f * s};
  } else if (m00 > m11 && m00 > m22) {
    const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
    q = {0.25f * s, (m.c1.x + m.c0.y) / s, (m.c2.x + m.c0.z) / s, (m.c1.z - m.c2.y) / s};
  } else if (m11 > m22) {
    const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
    q = {(m.c1.x + m.c0.y) / s, 0.25f * s, (m.c2.y + m.c1.z) / s, (m.c2.x - m.c0.z) / s};
  } else {
    const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
    q = {(m.c2.x + m.c0.z) / s, (m.c2.y + m.c1.z) / s, 0.25f * s, (m.c0.y - m.c1.x) / s};
  }
  return q;
}
// Twist angle (radians, (-pi, pi]) of the rotation m about the unit axis (swing-twist decomposition).
inline float TwistAbout(const M& m, V axis) {
  const V a = Normalize(axis);
  Q q = QuatFromM(m);
  if (q.w < 0.0f) q = {-q.x, -q.y, -q.z, -q.w};
  const float p = q.x * a.x + q.y * a.y + q.z * a.z;
  if (std::fabs(p) < 1e-9f && std::fabs(q.w) < 1e-9f) return 0.0f;
  const float angle = 2.0f * std::atan2(p, q.w);
  return std::isfinite(angle) ? std::remainder(angle, 6.28318531f) : 0.0f;
}

// ---- camera: eye point ----------------------------------------------------------------------------------------------
// Eye offset from the head bone in OpenXR view-basis axes, metres (up, forward > 0).
//  neck 1: the offset turns with the headset (rotational neck model) AND the tracked HMD translation is added on top
//    (Lean below): the real neck swing, already in the tracked position, is counted twice (looking down 60 deg moved
//    the eye ~9 cm lower than the head did; every head turn gave ~2x the parallax of near things).
//  neck 0 (default): level offset while the HMD position is tracked: the neck swing comes only from the tracked
//    translation (an earlier port vr_camera.h anchored = head + front*0.08 + up*0.05; RDR1 eye = P + R(psi)(hmd - O)).
//    Without position tracking the rotational model is the only neck there is (as in neck 1).
inline V EyeOffset(int neck, Q q, float up_m, float fwd_m, bool position_valid) {
  const V e{0.0f, up_m, -fwd_m};
  if (neck == 1 || !position_valid) return Rotate(q, e);
  return e;
}

// 6DoF lean: the tracked HMD translation since a reference point (LOCAL space, metres), kept within a radius (the
// reference follows beyond it, so walking around the room does not leave the body).
struct LeanParams {
  float free_m = 0.3f;     // radius (30 cm)
  int relatch = 1;         // 1 (default): re-latch the reference on an anchor change (entering / leaving a vehicle) and
                           // on a LOCAL jump (recenter); 0: only when first person starts
  float jump_m = 0.2f;     // HMD moved more than this between two camera frames: a recenter (no head moves 20 cm in 1 frame)
  float jump_speed = 2.0f; // m/s: after a long frame (a stall) the jump threshold is max(jump_m, jump_speed * dt), so a
                           // 0.3 s hitch while the player walks is not taken for a recenter (a spurious re-latch pops
                           // the camera by the lean)
  float dt = 0.0f;         // seconds since the previous camera frame (0: unknown, jump_m only)
  bool vertical = true;    // false: no vertical lean (eye height = the body's; the reference height follows the HMD)
  float vertical_tau_s = 0.0f;  // > 0 (vr_lean_y 3 in a vehicle): the reference height follows the HMD with this time
                                // constant: nods / looking down keep their vertical swing, a lasting offset (the player
                                // sat down after getting in) fades instead of staying at the radius for good
  // BODY-SCALE (vr_lean_y 4, port of RDR1 VrCamera.h:215-221 / :492-505): the reference height is the HMD's at the
  // (re)latch and is never pulled; the radius limits the horizontal (LOCAL x / z) lean only, the vertical offset
  // passes 1:1. RDR1 / SA / VC limit nothing vertically and re-latch only on events (below). `vertical` /
  // `vertical_tau_s` are not used in this mode.
  bool vertical_free = false;
  // BODY-SCALE re-latch events (RDR1 VrCamera.h:440-454). epoch: the recenter epoch (XR reference-space change + VR
  // menu RECENTER; RecenterEpoch below); a NEWER value than the state's re-latches (RDR1 Relatch::Recenter, in every
  // relatch mode). loss: the HMD position was not tracked for longer than the hold before this frame (RDR1
  // Relatch::Loss, holdNs 0.5 s; TrackLoss below). Both stay 0 / false: LeanUpdate is the earlier code.
  uint32_t epoch = 0;
  bool loss = false;
  // Safety net (OUR adaptation, NOT in RDR1 / SA / VC; debug.gta4.vr_lean_y_cap_cm, default 0 = off): > 0 in the
  // vertical_free mode, the vertical lean is capped at this many metres and the reference height is pulled beyond it (a
  // bad head-down latch then wears off after the cap instead of staying until a RECENTER). 0: mode 4 is RDR1's.
  float vertical_cap_m = 0.0f;
};
enum class Relatch : int { kNone = 0, kStart, kAnchor, kJump, kRecenter, kLoss };
inline const char* RelatchName(Relatch r) {
  switch (r) {
    case Relatch::kStart: return "start";
    case Relatch::kAnchor: return "anchor";
    case Relatch::kJump: return "jump";
    case Relatch::kRecenter: return "recenter";
    case Relatch::kLoss: return "loss";
    default: return "none";
  }
}
struct LeanState {
  bool had_ref = false;
  float ref[3] = {};
  bool had_last = false;
  float last[3] = {};
  uint32_t entity = 0;
  uint32_t relatches = 0;  // kAnchor + kJump (+ kRecenter + kLoss) re-latches
  uint32_t clamped = 0;    // frames with the lean at the radius (the reference was pulled)
  Relatch last_reason = Relatch::kNone;
  uint32_t epoch = 0;      // The recenter epoch of the last call
};
struct LeanOut {
  float d[3] = {};
  float raw = 0.0f;  // |hmd - ref| before the radius pull
  Relatch reason = Relatch::kNone;
  // BODY-SCALE (log bug "lean relatch (...), was 0.0 cm": raw is measured after the re-latch): the lean |hmd - old ref|
  // right before a re-latch (0 without a previous reference), and its vertical part (hmd y - old ref y).
  float was = 0.0f, was_y = 0.0f;
};
// fp_was_on: the camera ran in first person on the previous frame. entity: the anchor (vehicle, else the ped; 0 unknown:
// no anchor comparison this frame).
inline LeanOut LeanUpdate(LeanState& s, const float hmd[3], bool fp_was_on, uint32_t entity, const LeanParams& p) {
  LeanOut out;
  if (!s.had_ref || !fp_was_on) {
    out.reason = Relatch::kStart;
  } else if (int32_t(p.epoch - s.epoch) > 0) {
    out.reason = Relatch::kRecenter;
  } else if (p.loss) {
    out.reason = Relatch::kLoss;
  } else if (p.relatch == 1 && entity != 0 && s.entity != 0 && entity != s.entity) {
    out.reason = Relatch::kAnchor;
  } else if (p.relatch == 1 && s.had_last) {
    const float j[3] = {hmd[0] - s.last[0], hmd[1] - s.last[1], hmd[2] - s.last[2]};
    const float limit = std::max(p.jump_m, p.jump_speed * std::max(p.dt, 0.0f));
    if (j[0] * j[0] + j[1] * j[1] + j[2] * j[2] > limit * limit) out.reason = Relatch::kJump;
  }
  if (out.reason != Relatch::kNone) {
    if (s.had_ref) {
      const float w[3] = {hmd[0] - s.ref[0], hmd[1] - s.ref[1], hmd[2] - s.ref[2]};
      out.was = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
      out.was_y = w[1];
    }
    for (int i = 0; i < 3; ++i) s.ref[i] = hmd[i];
    s.had_ref = true;
    if (out.reason != Relatch::kStart) ++s.relatches;
    s.last_reason = out.reason;
  }
  if (int32_t(p.epoch - s.epoch) > 0) s.epoch = p.epoch;
  if (entity != 0) s.entity = entity;
  for (int i = 0; i < 3; ++i) s.last[i] = hmd[i];
  s.had_last = true;
  if (p.vertical_free) {
    // vr_lean_y 4 (RDR1 VrCamera.h:492-505 with ROOMSCALE off: maxLeanOff, XZ only; origin Y = the eye at the
    // latch, :215-221): ref y is never touched here.
    float d[3];
    for (int i = 0; i < 3; ++i) d[i] = hmd[i] - s.ref[i];
    out.raw = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const float free_m = std::max(p.free_m, 0.0f);
    const float h = std::hypot(d[0], d[2]);
    if (std::isfinite(h) && h > free_m) {
      const float k = 1.0f - free_m / h;
      s.ref[0] += d[0] * k;
      s.ref[2] += d[2] * k;
      d[0] *= 1.0f - k;
      d[2] *= 1.0f - k;
      ++s.clamped;
    }
    if (p.vertical_cap_m > 0.0f && std::isfinite(d[1]) && std::fabs(d[1]) > p.vertical_cap_m) {
      const float excess = d[1] - std::copysign(p.vertical_cap_m, d[1]);
      s.ref[1] += excess;
      d[1] -= excess;
      ++s.clamped;
    }
    for (int i = 0; i < 3; ++i) out.d[i] = d[i];
    return out;
  }
  if (!p.vertical) {
    s.ref[1] = hmd[1];
  } else if (p.vertical_tau_s > 0.0f && p.dt > 0.0f) {
    s.ref[1] += (hmd[1] - s.ref[1]) * (1.0f - std::exp(-std::min(p.dt, 0.5f) / p.vertical_tau_s));
  }
  float d[3];
  for (int i = 0; i < 3; ++i) d[i] = hmd[i] - s.ref[i];
  const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  out.raw = len;
  const float free_m = std::max(p.free_m, 0.0f);
  if (len > free_m) {
    const float pull = (len - free_m) / len;
    for (int i = 0; i < 3; ++i) {
      s.ref[i] += d[i] * pull;
      d[i] -= d[i] * pull;
    }
    ++s.clamped;
  }
  for (int i = 0; i < 3; ++i) out.d[i] = d[i];
  return out;
}

// ---- BODY-SCALE: lean mode, recenter epoch, tracking loss ---------------------
// debug.gta4.vr_lean_y -> LeanParams (the camera hook's rule, unchanged for 0..3; other values: no vertical lean): 0
//   none | 1 vertical | 2 none in a vehicle | 3 in a vehicle the reference height follows (tau 2 s)
//   4 (default) vertical free, horizontal radius only (RDR1)
constexpr int kLeanYDefault = 4;
inline void LeanModeParams(LeanParams& lp, int lean_y, bool in_car) {
  lp.vertical = lean_y == 1 || lean_y == 3 || (lean_y == 2 && !in_car);
  lp.vertical_tau_s = lean_y == 3 && in_car ? 2.0f : 0.0f;
  lp.vertical_free = lean_y == 4;
}
// debug.gta4.vr_lean_free_cm when unset: 60 cm in mode 4 (RDR1 maxLeanOff 0.60 without ROOMSCALE; the 0.30 of RDR1 is
// its ROOMSCALE cage), 30 cm otherwise.
inline float LeanFreeDefaultCm(int lean_y) { return lean_y == 4 ? 60.0f : 30.0f; }

// The recenter epoch the lean re-latches on: the XR reference-space change count (HeadPose::space_epoch, counted by the
// XR thread on the first pose located at or after the event's changeTime, RDR1 XrHarness pendingSpaceChange_) and the VR
// menu RECENTER count (HeadPose::recenter_requests, SA RequestRecenter). Counters only grow; a paced (older) pose may
// carry smaller values, which are not a change. use_space false (debug.gta4.vr_recenter_event 0): the XR events are
// followed silently (no event when switched back on). Step returns kRecenterSpace / kRecenterMenu bits.
constexpr int kRecenterSpace = 1, kRecenterMenu = 2;
struct RecenterEpoch {
  bool init = false;
  uint32_t space = 0, menu = 0;
  uint32_t epoch = 0;  // LeanParams::epoch
  uint32_t space_events = 0, menu_events = 0;
  int Step(uint32_t space_epoch, uint32_t menu_requests, bool use_space) {
    if (!init) {
      init = true;
      space = space_epoch;
      menu = menu_requests;
      return 0;
    }
    int bits = 0;
    if (int32_t(space_epoch - space) > 0) {
      space = space_epoch;
      if (use_space) {
        bits |= kRecenterSpace;
        ++space_events;
      }
    }
    if (int32_t(menu_requests - menu) > 0) {
      menu = menu_requests;
      bits |= kRecenterMenu;
      ++menu_events;
    }
    if (bits) ++epoch;
    return bits;
  }
};

// RDR1 Relatch::Loss (VrCamera.h:121 holdNs 0.5 s, :444-447): true once, on the first tracked frame after the HMD
// position was untracked for longer than hold_ms.
struct TrackLoss {
  double since_ms = -1.0;
  bool Step(bool position_valid, double now_ms, double hold_ms = 500.0) {
    if (!position_valid) {
      if (since_ms < 0.0) since_ms = now_ms;
      return false;
    }
    const bool lost = since_ms >= 0.0 && now_ms - since_ms > hold_ms;
    since_ms = -1.0;
    return lost;
  }
};

// ---- IK: controller grip -> wrist target -----------------------------------------------------------------------------
// OpenXR grip: origin in the curled fingers; -Z along the handle (little finger -> thumb, i.e. up and forward when the
// arm points ahead); +X normal to the palm (into the right palm, out of the left one: world right for both in a neutral
// grip); +Y = Z x X (up and back). The knuckles point along the aim, ~45 deg below the handle:
// (0, -1, -1)/sqrt2 in grip axes (RDR1 VrArmIk.h DefaultAimInGrip, an earlier port HandRig.h).
struct GripHand {
  V wrist;    // hand bone (wrist) target, world
  V knuckle;  // wrist -> knuckles target direction, world
  V second;   // grip 0: thumb side (+Y); grip 1: out of the palm
};
// hx, hy, hz: world directions of the grip's +X, +Y, +Z.
//  grip 0: knuckles along -Z (the handle: the hand pitched up ~45 deg), thumb side +Y, wrist 7 cm along +Z (down and
//    back).
//  grip 1 (default): knuckles along (0,-1,-1)/sqrt2, palm out along -X (right) / +X (left), wrist 7 cm behind the grip
//    along the knuckles and 3 cm towards the back of the hand (RDR1 HandInGrip, kWristBack / kWristDepth).
inline GripHand GripToHand(int mode, V grip, V hx, V hy, V hz, bool right) {
  GripHand g;
  if (mode != 1) {
    g.wrist = grip + hz * 0.07f;
    g.knuckle = Normalize(hz * -1.0f);
    g.second = hy;
    return g;
  }
  constexpr float kS = 0.70710678f;
  g.knuckle = Normalize(hy * -kS + hz * -kS);
  g.second = Normalize(hx * (right ? -1.0f : 1.0f));
  g.wrist = grip - g.knuckle * 0.07f - g.second * 0.03f;
  return g;
}

// Measured hand frame (world) of the animated hand: knuckle = wrist -> middle finger base, palm = out of the palm
// (RDR1 MeasureHandFrame: side = index base - little finger base, made perpendicular; palm = -(k x side) for the right hand,
// +(k x side) for the left). The side is flipped to the thumb's side if the finger order disagrees.
struct HandFrame {
  V knuckle{0, 1, 0}, palm{-1, 0, 0};
  bool ok = false;
};
inline HandFrame MeasureHand(V wrist, V thumb, V index, V middle, V pinky, bool right) {
  HandFrame f;
  const V k0 = middle - wrist;
  if (Length(k0) < 0.01f) return f;
  const V k = Normalize(k0);
  V side = index - pinky;
  const V t = (thumb - wrist) - k * Dot(thumb - wrist, k);
  if (Length(side - k * Dot(side, k)) < 0.005f) side = t;
  side = side - k * Dot(side, k);
  if (Length(side) < 0.005f) return f;
  if (Length(t) > 0.005f && Dot(side, t) < 0.0f) side = side * -1.0f;
  side = Normalize(side);
  const V c = Cross(k, side);
  f.knuckle = k;
  f.palm = Normalize(right ? c * -1.0f : c);
  f.ok = true;
  return f;
}
// Rotation taking the measured (a0, a1) frame onto the target (b0, b1) frame (a1 / b1 made perpendicular).
inline M HandAlign(V a0, V a1, V b0, V b1) {
  a0 = Normalize(a0);
  b0 = Normalize(b0);
  a1 = PerpNormalize(a1, a0, {0, 0, 1});
  b1 = PerpNormalize(b1, b0, {0, 0, 1});
  return FrameToFrame(a0, a1, Cross(a0, a1), b0, b1, Cross(b0, b1));
}

// ---- IK: elbow pole ---------------------------------------------------------------------------------------------------
// Unit pole perpendicular to dir (shoulder -> wrist target), the elbow bends towards it. side +1 right arm, -1 left.
//  pole 0: down + 0.6 * out along `right` (the level view right: the stick / vehicle yaw, not the body's).
//  pole 1 (default): RDR1 ArmIkParams weights in the body basis: out 0.35, down 1, back 0.3, back of the hand 0.4
//    (`right` = the ped's shoulder line, the elbow follows wrist roll).
inline V ArmPole(int mode, V dir, V right, float side, V hand_back, V fallback) {
  const V up{0, 0, 1};
  V pole;
  if (mode != 1) {
    pole = V{0, 0, -1} + right * (0.6f * side);
  } else {
    const V r = PerpNormalize(right, up, {1, 0, 0});
    const V fwd = Cross(up, r);
    pole = r * (0.35f * side) - up - fwd * 0.3f + Normalize(hand_back, {0, 0, 0}) * 0.4f;
  }
  return PerpNormalize(pole, dir, fallback);
}

// ---- IK: hinge-frame upper arm swing (vr_ik_solver 1) -----------------------------------------------------------------
// RDR1 VrArmIk.h SolveArm FrameXY: the upper arm turns so that (animated upper arm direction u0, animated elbow hinge n0 =
// u0 x v0) lands on (solved direction u1, solved hinge n1 = pole x dir): the forearm then bends about its own hinge axis
// (the minimal rotation left the hinge anywhere about the upper arm: the elbow bent sideways). Too straight an animated
// arm (|u0 x v0| < 0.1) uses `remembered` (the last good hinge, world; null: none) or fails (caller keeps).
inline bool HingeSwing(V u0, V v0, V u1, V pole, V dir, const V* remembered, M* out, V* n0_used) {
  u0 = Normalize(u0);
  v0 = Normalize(v0);
  u1 = Normalize(u1);
  V n0 = Cross(u0, v0);
  if (Length(n0) >= 0.1f) {
    n0 = Normalize(n0);
  } else if (remembered && Length(*remembered) > 0.5f) {
    n0 = *remembered - u0 * Dot(*remembered, u0);
    if (Length(n0) < 0.3f) return false;
    n0 = Normalize(n0);
  } else {
    return false;
  }
  V n1 = Cross(pole, dir);
  if (Length(n1) < 0.5f) return false;
  n1 = PerpNormalize(n1, u1, n1);
  *out = FrameToFrame(u0, n0, Cross(u0, n0), u1, n1, Cross(u1, n1));
  if (n0_used) *n0_used = n0;
  return true;
}

// ---- LOCO-BACKWARD: the visible body yaw ---------------------------------------
// Port of the RDR1 VR body yaw (native/src/vr): VrArmIk.h WrapAngle / SmoothFactor / Clamp01 / SignedAngleAbout /
// Normalize / Lerp (31-38, :103-108, :123-130), VrBody.h bodyBasis (782-789), applyYaw (791-810), stepWeight (879-880),
// the hook-A yaw block (1389-1465: head recency, the look-down freeze with its hysteresis / hold, the breakaway, the
// 0.2 s weight ramp, the smoothed head forward) and the freeze bookkeeping of its head-lock block (1473-1501: frozen /
// unfreezeT / haveTarget). Arithmetic and constants are RDR1's; adaptations (glue):
//  - world Z-up instead of Y-up: the Basis defaults are right X, forward Y, up Z (RDR1: X, Z, Y); forward = up x right
//    in both (right-handed);
//  - applyYaw returns the angle only: the caller rotates every bone global about Z through the ped position (RDR1
//    rotates the globals and re-derives L0). GTA IV rebuilds the globals from the locals in every sub_828D5060, so the
//    rotation is never baked into the incoming pose: the caller passes sticky = false (acc = 0, documented deviation);
//  - the head lock itself (RDR1 :1466-1520) is not part of this yaw port: it lives in gta4_vr_head_lock.h (step 7W,
//    debug.gta4.vr_head_lock, 0 default), which also adds the lock-distance breakaway (lockBreakCm) through
//    BodyYawState::breakaway. Here only the parts of its block that drive the yaw freeze (frozen, unfreezeT,
//    haveTarget, the headRecent reset); the belt-holster hand freeze (freezeHands) is left out (no holsters);
//  - the TELEPORT warp snap (1395-1411): WarpSnap below, called only with the head lock on (the lean re-latch plays the
//    warp's role, gta4_vr_head_lock.inc HeadLockYawSnap); no warp in GTA IV otherwise.
namespace yaw {
constexpr float kPi = 3.14159265358979f;  // VrArmIk.h kPi
constexpr float kDegToRad = kPi / 180.0f;
inline float WrapAngle(float a) {
  if (!std::isfinite(a)) return a;
  if (a > 4 * kPi || a < -4 * kPi) a = std::remainder(a, 2 * kPi);
  while (a > kPi) a -= 2 * kPi;
  while (a < -kPi) a += 2 * kPi;
  return a;
}
inline float SmoothFactor(float dt, float tau) { return tau <= 0 ? 1.0f : 1.0f - std::exp(-std::max(dt, 0.0f) / tau); }
inline float Clamp01(float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }
inline V Normalize(V a, V fallback = {0, 0, 1}) {
  const float l = Length(a);
  return l > 1e-8f ? a * (1.0f / l) : fallback;
}
inline V Lerp(V a, V b, float t) { return a + (b - a) * t; }
// Yaw (radians, right-hand about up) of a horizontal direction relative to another, both projected on the plane normal
// to up.
inline float SignedAngleAbout(V from, V to, V up) {
  const V u = yaw::Normalize(up, {0, 0, 1});
  V f = from - u * Dot(from, u), t = to - u * Dot(to, u);
  if (Length(f) < 1e-5f || Length(t) < 1e-5f) return 0.f;
  f = yaw::Normalize(f);
  t = yaw::Normalize(t);
  return std::atan2(Dot(Cross(f, t), u), Dot(f, t));
}
}  // namespace yaw

// The body basis (world): up, the character's right from the clavicles, forward = up x right. clav_r / clav_l: the
// right / left clavicle bone positions (RDR1 arm[0] / arm[1] clavicle; GTA IV bones 1223 / 1216).
struct BodyBasis {
  V right{1, 0, 0}, forward{0, 1, 0}, up{0, 0, 1};
  bool valid = false;
};
inline BodyBasis BodyBasisFromClavicles(V clav_r, V clav_l, V up) {
  BodyBasis b{};
  b.up = yaw::Normalize(up, {0, 0, 1});
  V rt = clav_r - clav_l;
  rt = rt - b.up * Dot(rt, b.up);
  if (Length(rt) < 1e-3f) return b;
  b.right = yaw::Normalize(rt);
  b.forward = yaw::Normalize(Cross(b.up, b.right));
  b.valid = true;
  return b;
}
// RDR1 applyYaw's angle: the rotation (radians, right-hand about b.up) that turns the body towards target_fwd, clamped
// to max_radians and scaled by weight. acc = the rotation baked into the incoming pose (sticky; GTA IV: never, see
// above). The caller rotates every bone by the returned angle about b.up through the ped position.
inline float ApplyYawAngle(const BodyBasis& b, V target_fwd, float weight, float max_radians, bool sticky, float& acc) {
  if (!b.valid) {
    acc = sticky ? acc : 0.f;
    return 0.f;
  }
  const float body_to_target = yaw::SignedAngleAbout(b.forward, target_fwd, b.up);  // current (incl. baked acc) -> target
  const float anim = sticky ? acc : 0.f;                                           // rotation already in the incoming pose
  float want = yaw::WrapAngle(body_to_target + anim);                              // animation pose -> target
  want = std::clamp(want, -max_radians, max_radians) * yaw::Clamp01(weight);
  const float delta = yaw::WrapAngle(want - anim);
  acc = want;
  if (!(std::fabs(delta) > 1e-6f) || !std::isfinite(delta)) return 0.f;
  return delta;
}
// RDR1 stepWeight: a 0..1 weight towards 1 (wanted) or 0 over `seconds`.
inline float StepWeight(float w, bool wanted, float dt, float seconds) {
  const float step = seconds > 0.f ? std::max(dt, 0.f) / seconds : 1.f;
  return yaw::Clamp01(wanted ? w + step : w - step);
}

// debug.gta4.vr_body_* (mirroring debug.rdrvr.vr.body.*, RDR1 VrBody.h:174-215); defaults = RDR1 Config.
struct BodyYawConfig {
  bool yaw = true;                // vr_body_yaw (RDR1 .yaw)
  float yaw_tau_ms = 80.f;        // vr_body_yawtau 0..2000 (RDR1 yawTauMs)
  float yaw_max_deg = 180.f;      // vr_body_yawmax 0..180 (RDR1 yawMaxDeg)
  bool freeze = true;             // vr_body_freeze (RDR1 .freeze)
  float freeze_pitch_deg = -50.f, unfreeze_pitch_deg = -42.f;  // vr_body_freezepitch -80..-10 (release = +8)
  float freeze_hold_s = .3f, unfreeze_s = .35f;                // RDR1 freezeHoldS / unfreezeS
  float break_deg = 40.f, reengage_deg = 8.f;  // vr_body_freezebreak 10..120 (RDR1 breakDeg; reengage = min(8, break/2))
  float ramp_s = .2f;             // vr_body_ramp_s (RDR1 rampS; no RDR1 prop: 0..2 s here)
  float hold_s = .5f;             // RDR1 holdS: a head sample older than this is no head
  bool head_frame = true;         // vr_head_frame (OUR adaptation, see HeadToLocal): on foot with the yaw on
  // (plan risk 11; vr_head_frame 2, A/B only, default off): world axes AND only the VERTICAL part of the head offset
  // (the eye = ped position + head height, RDR1's capsule + eye height without its head lock): a head-only turn no
  // longer swings the eye around the ped on the turned head bone (the "double arc", HeadArcCm); the horizontal stays
  // the tracked lean's. Cost: the visible neck sits ~8 cm ahead of that eye (RDR1 moves the body under the eye: head
  // lock).
  bool head_vertical_only = false;
};
// get(name, &value) -> bool (the property is set). Out-of-range values are ignored (RDR1 parseFloat), flags are != 0.
template <class Get>
inline BodyYawConfig ReadBodyYawConfig(Get get) {
  BodyYawConfig c{};
  float v = 0.f;
  const auto in = [&](const char* name, float lo, float hi, float& out) {
    float x = 0.f;
    if (!get(name, &x) || !std::isfinite(x) || x < lo || x > hi) return false;
    out = x;
    return true;
  };
  if (get("debug.gta4.vr_body_yaw", &v)) c.yaw = v != 0.f;
  if (get("debug.gta4.vr_body_freeze", &v)) c.freeze = v != 0.f;
  if (in("debug.gta4.vr_body_freezepitch", -80.f, -10.f, c.freeze_pitch_deg)) c.unfreeze_pitch_deg = c.freeze_pitch_deg + 8.f;
  in("debug.gta4.vr_body_freezebreak", 10.f, 120.f, c.break_deg);
  c.reengage_deg = std::min(c.reengage_deg, c.break_deg * .5f);
  in("debug.gta4.vr_body_yawtau", 0.f, 2000.f, c.yaw_tau_ms);
  in("debug.gta4.vr_body_yawmax", 0.f, 180.f, c.yaw_max_deg);
  in("debug.gta4.vr_body_ramp_s", 0.f, 2.f, c.ramp_s);
  if (get("debug.gta4.vr_head_frame", &v)) {
    c.head_frame = v != 0.f;
    c.head_vertical_only = v == 2.f;
  }
  return c;
}

// One skeleton update's input: the gate (computed from the source flags every camera frame, see gta4_vr_loco_logic.h
// GateBodyYaw), whether this frame has a head sample, the HMD forward in the world (any length), the world up, the
// steady clock (ns; 0 is never used as a time stamp).
struct BodyYawFrame {
  bool gate_open = false, head_now = false;
  V head_fwd{0, 1, 0}, up{0, 0, 1};
  uint64_t now_ns = 0;
};
struct BodyYawState {
  uint64_t last_ns = 0;
  float yaw_weight = 0.f;
  bool have_yaw = false;
  V smooth_fwd{};
  float acc = 0.f;
  uint64_t last_head_ns = 0, freeze_want_ns = 0;
  bool have_target = false, frozen = false, pitch_latched = false;
  float unfreeze_t = 1.f;
  bool breakaway = false;
  // statistics (RDR1 stats.*)
  float last_pitch_deg = 0.f, head_vs_body_deg = 0.f;
  uint32_t freeze_enters = 0, freeze_breaks = 0, latch_clears = 0, freeze_frames = 0;
};
struct BodyYawStep {
  float dt = 0.f;
  bool head_recent = false, frozen_now = false, frozen_yaw = false;
  bool apply = false;  // rotate the body this update: ApplyYawAngle(basis, state.smooth_fwd, state.yaw_weight, max)
};
// RDR1 applyBody's yaw block (VrBody.h:1366, :1412-1465) and the freeze bookkeeping of its lock block (:1473-1501),
// in RDR1's order. The angle itself is ApplyYawAngle (the caller has the skeleton).
inline BodyYawStep BodyYawUpdate(BodyYawState& ik, const BodyYawFrame& f, const BodyYawConfig& c) {
  BodyYawStep out;
  const uint64_t now = f.now_ns;
  const float dt = ik.last_ns && now > ik.last_ns ? std::min(float(double(now - ik.last_ns) / 1e9), .1f) : 0.f;
  ik.last_ns = now;
  out.dt = dt;
  const V upv = yaw::Normalize(f.up, {0, 0, 1});
  const bool gate_open = f.gate_open;
  // the head (plan) of this frame, or a recent one (a hitch / a stale controller sample must not ramp the body out and back)
  const bool head_now = f.head_now;
  if (head_now) ik.last_head_ns = now;
  const bool head_recent =
      head_now || (ik.last_head_ns && now >= ik.last_head_ns && now - ik.last_head_ns < uint64_t(double(c.hold_s) * 1e9));
  // freeze yaw while looking down (hysteresis); held freezeHoldS
  bool by_pitch = false;
  // pitch = elevation of the HMD forward above the horizontal plane of the world up (looking down = negative)
  if (head_now) {
    const V hf3 = yaw::Normalize(f.head_fwd, {0, 1, 0});
    const float pitch = std::asin(std::clamp(Dot(hf3, upv), -1.f, 1.f)) / yaw::kDegToRad;
    if (std::isfinite(pitch)) {
      ik.last_pitch_deg = pitch;
      if (!gate_open) {
      }  // the latch is only earned while the body is driven
      else if (ik.pitch_latched) {
        if (pitch > c.unfreeze_pitch_deg) ik.pitch_latched = false;
      } else if (pitch < c.freeze_pitch_deg) {
        ik.pitch_latched = true;
      }
    }
  }
  // a latch never survives a gap (gate closed / no head for holdS): it is re-earned by looking down again
  if ((!gate_open || !head_recent) && ik.pitch_latched) {
    ik.pitch_latched = false;
    ++ik.latch_clears;
  }
  if (c.freeze && gate_open) by_pitch = ik.pitch_latched;
  if (by_pitch) ik.freeze_want_ns = now;
  const bool frozen_now = by_pitch || (ik.frozen && ik.freeze_want_ns && now >= ik.freeze_want_ns &&
                                       now - ik.freeze_want_ns < uint64_t(double(c.freeze_hold_s) * 1e9));
  if (frozen_now) ++ik.freeze_frames;
  // breakaway - the head heading vs the body yaw target. A freeze only damps small corrections: past breakDeg the body
  // turns anyway (re-engage smoothing) until it is back within reengageDeg and the blend finished. Evaluated only while
  // the forward has a usable horizontal part; looking straight down keeps the previous decision.
  if (head_now && ik.have_yaw) {
    const V hf = f.head_fwd - upv * Dot(f.head_fwd, upv), bf = ik.smooth_fwd - upv * Dot(ik.smooth_fwd, upv);
    if (Length(hf) >= .35f && Length(bf) >= .1f) {
      const float diff = std::fabs(yaw::SignedAngleAbout(bf, hf, upv)) / yaw::kDegToRad;
      if (std::isfinite(diff)) {
        ik.head_vs_body_deg = diff;
        if (ik.breakaway) {
          if (diff < c.reengage_deg && ik.unfreeze_t >= 1.f) ik.breakaway = false;
        } else if (frozen_now && diff > c.break_deg) {
          ik.breakaway = true;
          ++ik.freeze_breaks;
        }
      }
    }
  }
  if (!head_recent || !gate_open) ik.breakaway = false;
  if (!frozen_now && ik.unfreeze_t >= 1.f) ik.breakaway = false;  // nothing to override any more
  const bool frozen_yaw = frozen_now && !ik.breakaway;
  const bool want = gate_open && head_recent && c.yaw;
  ik.yaw_weight = StepWeight(ik.yaw_weight, want, dt, c.ramp_s);
  ik.acc = 0.f;  // GTA IV: never sticky (the globals are rebuilt from the locals every update)
  if (head_now) {
    // looking (nearly) straight down the horizontal part of the view direction is noise -> the target freezes
    // frozen = no update at all; after a freeze the yaw re-engages slowly (unfreezeS) instead of snapping in 80 ms
    const V hf = f.head_fwd - upv * Dot(f.head_fwd, upv);
    const float hl = Length(hf);
    const float tau = ik.unfreeze_t < 1.f ? std::max(c.yaw_tau_ms * .001f, c.unfreeze_s) : c.yaw_tau_ms * .001f;
    const float k = frozen_yaw ? 0.f : yaw::SmoothFactor(dt, tau) * yaw::Clamp01((hl - .15f) / .35f);
    ik.smooth_fwd = ik.have_yaw ? yaw::Normalize(yaw::Lerp(ik.smooth_fwd, f.head_fwd, k), ik.smooth_fwd) : f.head_fwd;
    ik.have_yaw = true;
  }
  out.apply = (ik.yaw_weight > 0.f || ik.acc != 0.f) && ik.have_yaw;
  // ---- the freeze bookkeeping of RDR1's head-lock block (haveLive = this frame's head; the lock target itself is not
  // ported) ----
  {
    const bool have_live = head_now;
    bool have_target = false;
    if (frozen_now && !ik.breakaway && (have_live || ik.have_target)) {
      if (!ik.frozen) {
        ik.frozen = true;
        ++ik.freeze_enters;
      }
      ik.unfreeze_t = 0.f;
      have_target = true;
    } else {
      ik.frozen = false;
      if (have_live) {
        if (ik.unfreeze_t < 1.f)
          ik.unfreeze_t = c.unfreeze_s > 0.f ? std::min(1.f, ik.unfreeze_t + dt / c.unfreeze_s) : 1.f;  // blend back
        have_target = true;
      } else if (ik.have_target && head_recent) {
        have_target = true;  // drop-out: hold
      }
    }
    if (have_target) ik.have_target = true;
    if (!head_recent) {
      ik.have_target = false;
      ik.frozen = false;
      ik.unfreeze_t = 1.f;
      ik.breakaway = false;
    }
  }
  out.head_recent = head_recent;
  out.frozen_now = frozen_now;
  out.frozen_yaw = frozen_yaw;
  return out;
}
// Step 7W: RDR1's TELEPORT warp snap (VrBody.h:1395-1415) on the yaw block's state, for the lean re-latch (GTA IV
// has no warp; the eye jumps back to the head by the old lean). Only with debug.gta4.vr_head_lock 1 (ApplyBodyYaw,
// before BodyYawUpdate: RDR1's order). pitch_latched is untouched (RDR1).
inline void WarpSnap(BodyYawState& ik) {
  ik.frozen = false;
  ik.unfreeze_t = 1.f;
  ik.breakaway = false;
  ik.have_target = false;
  ik.freeze_want_ns = 0;
}

// ---- Head frame (vr_head_frame 1; OUR adaptation, not from a mod) -------------------------------------------------
// StoreHeadLocal keeps the head bone relative to the player's anchor and the camera puts it back on the anchor's CURRENT
// matrix. On foot the capsule turns 28-48 deg per update (BodyTurn at 15-26 Hz) between the skeleton update and the
// camera: in the anchor's axes the head offset (head ~8 cm off the ped origin) swings with it although the visible body
// (body yaw) stays turned to the head. world = true: the offset is kept in WORLD axes about the anchor's position (the
// ped walks, the eye follows its translation only). RDR1 uses capsule + eye height + head lock instead (follow-up). d =
// head - anchor.p (world); r / f / u = the anchor's axes.
inline V HeadToLocal(V d, V r, V f, V u, bool world) {
  return world ? d : V{Dot(d, r), Dot(d, f), Dot(d, u)};
}
inline V HeadFromLocal(V l, V p, V r, V f, V u, bool world) {
  return world ? p + l : p + r * l.x + f * l.y + u * l.z;
}
// vr_head_frame 2: the world-axes offset with the horizontal dropped (Z up).
inline V HeadToLocalVerticalOnly(V d) { return V{0.0f, 0.0f, d.z}; }
// Plan risk 11: with the visible body turned to the head (body yaw, no deadband) the head bone, `r` metres ahead of the
// ped's vertical axis, swings around it on every head-only turn: the eye (frame 1) moves by the chord 2 r sin(turn / 2)
// ON TOP of the tracked neck arc, which already carries the real head motion. Frame 2 / yaw off: 0.
inline float HeadArcChord(float r, float turn_radians) { return 2.0f * r * std::fabs(std::sin(0.5f * turn_radians)); }

// ---- HEAD-HIDE H0 ----------------------------------------------------------------------
// Verbatim ports of the RDR1 head-collapse helpers (native/src/vr): SubtreeEnd / IsAncestor (VrArmIk.h:540-552), the
// subtree contiguity test (ResolveBones' `contiguous` lambda, VrArmIk.h:576-580), CollapseAbout (VrArmIk.h:637, eps
// 1e-3 = VrBody.h Config collapseEps) and hook C's collapseAround (VrBody.h:2029-2041, maxCollapse 64 = VrBody.h:130).
// Only the matrix memory differs: RDR1 globals are host floats (16 per bone, the w lanes never written); GTA IV's are
// big-endian guest floats with the same 64-byte layout, so CollapseAround takes the row load / store as functors and
// saves / restores raw bytes (the restore is bit-exact either way). Not wired to a consumer yet (H0: the game-thread
// reader of the collapsed head is unknown); the GTA IV HideHead keeps its world-matrix collapse.
namespace head {
constexpr int kMaxBones = 256, kMaxCollapse = 64;  // VrBody.h:130
constexpr float kCollapseEps = 1e-3f;               // VrBody.h Config collapseEps
constexpr size_t kBoneBytes = 64;                   // one world matrix (4 float4 rows)
struct Mat34 {  // VrArmIk.h:82: rows a, b, c (axes), d (position)
  V a{1, 0, 0}, b{0, 1, 0}, c{0, 0, 1}, d{0, 0, 0};
};
// Bones are depth-first: the subtree of b is [b, SubtreeEnd(b)).
template <class ParentAt>
inline int SubtreeEnd(int b, int count, ParentAt&& parentAt) {
  if (b < 0 || b >= count) return b;
  int j = b + 1;
  for (; j < count; ++j) {
    int p = parentAt(j);
    int guard = 0;
    bool inside = false;
    while (p >= 0 && guard++ < 256) {
      if (p == b) {
        inside = true;
        break;
      }
      if (p < b) break;
      p = parentAt(p);
    }
    if (!inside) break;
  }
  return j;
}
template <class ParentAt>
inline bool IsAncestor(int ancestor, int bone, ParentAt&& parentAt) {
  int p = bone;
  for (int guard = 0; p >= 0 && guard < 256; ++guard) {
    if (p == ancestor) return true;
    p = parentAt(p);
  }
  return false;
}
// [start,end) holds exactly the descendants of start, each with its parent inside the range before it.
template <class ParentAt>
inline bool Contiguous(int start, int end, int count, ParentAt&& parentAt) {
  if (start < 0 || end <= start || end > count) return false;
  for (int j = start + 1; j < end; ++j) {
    const int p = parentAt(j);
    if (p < start || p >= j) return false;
  }
  for (int j = 0; j < count; ++j) {
    if (j >= start && j < end) continue;
    if (IsAncestor(start, j, parentAt)) return false;
  }
  return true;
}
// G' = S_P(eps) * G: the axes scaled by eps, the origin pulled to P (skinned verts of the range collapse onto P).
inline Mat34 CollapseAbout(const Mat34& g, V pivot, float eps) {
  return {g.a * eps, g.b * eps, g.c * eps, pivot + (g.d - pivot) * eps};
}
// Hook C core: collapse [first, end) about the pivot joint, run `call`, restore the exact bytes. load(const uint8_t*) ->
// Mat34 and store(uint8_t*, Mat34) read / write one bone's rows (the w lanes are not written).
template <class Load, class Store, class Call>
inline bool CollapseAround(uint8_t* globals, int first, int end, int pivot, float eps, Load&& load, Store&& store,
                           Call&& call) noexcept {
  const int n = end - first;
  if (n <= 0 || n > kMaxCollapse || pivot < first || pivot >= end) {
    call();
    return false;
  }
  alignas(16) static thread_local uint8_t saved[kMaxCollapse][kBoneBytes];
  std::memcpy(saved, globals + size_t(first) * kBoneBytes, kBoneBytes * size_t(n));
  const V p = load(globals + size_t(pivot) * kBoneBytes).d;
  for (int i = 0; i < n; ++i) {
    uint8_t* m = globals + size_t(first + i) * kBoneBytes;
    store(m, CollapseAbout(load(m), p, eps));
  }
  call();
  std::memcpy(globals + size_t(first) * kBoneBytes, saved, kBoneBytes * size_t(n));
  return true;
}

// The player's head subtree from the crSkeletonData parent table (GTA IV: u32 parent index per bone at *(data + 4), read
// by sub_828D5060 / sub_828D5248 as global[i] = local[i] * global[parent[i]] for i >= 1, so parent[i] < i is what the
// engine needs). Fail closed: any bad parent, or a subtree that is not contiguous, gives first = end = -1.
// The root: the engine never reads parent[0] (its loops start at i = 1), and GTA IV stores 0 there (the root is its own
// parent; logged on the player skeleton, m42 full_switch_1516.log: "parents BAD (first bad 0 parent 0)", which disabled
// the subtree). parent[0] = 0 (self) or negative (0xFFFFFFFF read as int) is a root; the walkers (SubtreeEnd /
// Contiguous -> IsAncestor) see the root as -1 so a self-parented root does not spin to the guard.
struct HeadSubtree {
  int first = -1, end = -1;       // [first, end): the neck's subtree when valid (else -1, -1)
  bool parents_ok = false;        // every parent[i] (i >= 1) in [0, i) and parent[0] == 0 (self) or < 0 (0xFFFFFFFF)
  int first_bad = -1, first_bad_parent = -2;
  int raw_end = -1;               // SubtreeEnd(neck) before the contiguity test
  bool contiguous = false;
};
template <class ParentAt>
inline HeadSubtree ResolveHeadSubtree(int neck, int count, ParentAt&& parentAt) {
  HeadSubtree h;
  if (count <= 0 || count > kMaxBones) return h;
  const int root_parent = parentAt(0);
  h.parents_ok = root_parent < 0 || root_parent == 0;  // GTA IV root = parent 0 (self)
  if (!h.parents_ok) {
    h.first_bad = 0;
    h.first_bad_parent = root_parent;
  }
  for (int i = 1; i < count && h.parents_ok; ++i) {
    const int p = parentAt(i);
    if (p < 0 || p >= i) {
      h.parents_ok = false;
      h.first_bad = i;
      h.first_bad_parent = p;
    }
  }
  if (!h.parents_ok || neck < 0 || neck >= count) return h;
  auto parent = [&](int i) { return i == 0 ? -1 : int(parentAt(i)); };  // the root as -1 for the walkers
  h.raw_end = SubtreeEnd(neck, count, parent);
  h.contiguous = Contiguous(neck, h.raw_end, count, parent);
  if (h.contiguous && h.raw_end - neck <= kMaxCollapse) {
    h.first = neck;
    h.end = h.raw_end;
  }
  return h;
}

// ---- HideHead's published range (the eye look-at hook sub_82225208 rescales a write into it) --------------------------
// Guest addresses [lo, hi) of the collapsed world matrices, packed into ONE 64-bit word (0 = none) so a reader on another
// thread never sees a half-published range. The HideHead stored hi = 0 at its start and lo / hi at its end: an eye
// write in between (other thread) was not rescaled (plan: "possible race"). PublishCollapse keeps the previous range
// published while the bones are collapsed and replaces it with one store.
inline uint64_t PackCollapseRange(uint32_t lo, uint32_t hi) {
  return hi > lo ? (uint64_t(lo) << 32) | uint64_t(hi) : 0u;
}
inline uint32_t CollapseLo(uint64_t r) { return uint32_t(r >> 32); }
inline uint32_t CollapseHi(uint64_t r) { return uint32_t(r); }
// sub_82225208's test: out is the first byte of a bone matrix inside the range.
inline bool InCollapseRange(uint64_t r, uint32_t out) {
  const uint32_t hi = CollapseHi(r), lo = CollapseLo(r);
  return hi != 0 && out >= lo && out < hi && ((out - lo) & 63u) == 0;
}
// valid: this frame's range is known (the head is collapsed); collapse() runs with the PREVIOUS range still published.
template <class Atomic64, class Collapse>
inline uint64_t PublishCollapse(Atomic64& range, bool valid, uint32_t lo, uint32_t hi, Collapse&& collapse) {
  const uint64_t next = valid ? PackCollapseRange(lo, hi) : 0u;
  if (next) collapse();
  range.store(next, std::memory_order_release);
  return next;
}

// ---- H0 audit: bones of the published range that are NOT collapsed (a later writer / copy restored them) ----------------
// A collapsed bone has axes of length ~1e-3 and its origin within (|p - pivot| * 1e-3) of the neck pivot; escaped = an axis
// longer than axis_max (1 cm) or an origin farther than dist_max (1 cm) from the pivot. Bones HideHead skips (farther than
// 0.4 m from the pivot when it ran) are counted as `far`, not escaped. idx: the first 8 escaped bones relative to `first`.
struct AuditCount {
  int checked = 0, escaped = 0, far = 0;
  int idx[8] = {};
  int listed = 0;
  float max_axis = 0.0f, max_dist = 0.0f;  // metres, over the escaped bones
};
template <class Load>
inline AuditCount AuditCollapsed(const uint8_t* globals, int first, int end, int pivot_bone, Load&& load,
                                 float axis_max = 0.01f, float dist_max = 0.01f, float far_m = 0.4f) {
  AuditCount a;
  if (!globals || first < 0 || end <= first || end - first > kMaxCollapse || pivot_bone < first || pivot_bone >= end)
    return a;
  const V pivot = load(globals + size_t(pivot_bone) * kBoneBytes).d;
  for (int i = first; i < end; ++i) {
    const Mat34 m = load(globals + size_t(i) * kBoneBytes);
    ++a.checked;
    const float dist = Length(m.d - pivot);
    if (!(dist <= far_m)) {  // also NaN
      ++a.far;
      continue;
    }
    const float axis = std::max(Length(m.a), std::max(Length(m.b), Length(m.c)));
    if (axis > axis_max || dist > dist_max) {
      if (a.listed < 8) a.idx[a.listed++] = i - first;
      ++a.escaped;
      a.max_axis = std::max(a.max_axis, axis);
      a.max_dist = std::max(a.max_dist, dist);
    }
  }
  return a;
}

// ---- H0 audit burst triggers (plan: stick release after walking back, H1 turn > 90 deg/s, XR focus-state change) -------
// The audit logs every check for burst_ms after a trigger (a new trigger extends it). Stick: the left stick held back
// (y < back_y; OpenXR thumbstick +y = forward, gta4_vr_loco_logic.h StickToWorld) and then released (|stick| < release)
// within back_window_ms of the last back sample. Turn: the on-foot ped heading (the capsule H1 turns) changing faster than
// turn_dps between two camera frames (dt 5..200 ms; heading_valid false = in a vehicle / no ped: no sample). Focus: the
// XR session-state change counter (HeadPose::session_changes) moved (the first value is only remembered).
constexpr uint32_t kTrigStickRelease = 1u, kTrigTurn = 2u, kTrigFocus = 4u;
struct AuditTriggerConfig {
  float back_y = -0.5f, release = 0.2f, turn_dps = 90.0f;
  double back_window_ms = 500.0, burst_ms = 3000.0;
};
struct AuditTriggers {
  double last_back_ms = -1.0;
  bool heading_init = false;
  float last_heading = 0.0f;
  double last_heading_ms = 0.0;
  bool session_init = false;
  uint32_t last_session_changes = 0;
  double burst_until = -1.0;
  uint32_t last_bits = 0;  // the bits that opened / extended the current burst
  float last_turn_dps = 0.0f;
  bool Bursting(double now_ms) const { return now_ms < burst_until; }
  uint32_t Step(double now_ms, float stick_x, float stick_y, bool heading_valid, float heading_rad,
                uint32_t session_changes, const AuditTriggerConfig& c = {}) {
    uint32_t bits = 0;
    if (stick_y < c.back_y) {
      last_back_ms = now_ms;
    } else if (last_back_ms >= 0.0 && std::hypot(stick_x, stick_y) < c.release) {
      if (now_ms - last_back_ms <= c.back_window_ms) bits |= kTrigStickRelease;
      last_back_ms = -1.0;
    }
    if (heading_valid && std::isfinite(heading_rad)) {
      if (heading_init) {
        const double dt = now_ms - last_heading_ms;
        if (dt >= 5.0 && dt <= 200.0) {
          const float d = yaw::WrapAngle(heading_rad - last_heading);
          last_turn_dps = std::fabs(d) / yaw::kDegToRad / float(dt * 1e-3);
          if (last_turn_dps > c.turn_dps) bits |= kTrigTurn;
        }
      }
      heading_init = true;
      last_heading = heading_rad;
      last_heading_ms = now_ms;
    } else {
      heading_init = false;
    }
    if (!session_init) {
      session_init = true;
      last_session_changes = session_changes;
    } else if (session_changes != last_session_changes) {
      last_session_changes = session_changes;
      bits |= kTrigFocus;
    }
    if (bits) {
      if (!Bursting(now_ms)) last_bits = 0;
      last_bits |= bits;
      burst_until = now_ms + c.burst_ms;
    }
    return bits;
  }
};
}  // namespace head

}  // namespace gta4_vr_body
