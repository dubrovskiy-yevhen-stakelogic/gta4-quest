// Free VR hands in the car + rim grab: pure math shared by gta4_vr_drive.cpp (camera hook: band tick, rim angles),
// gta4_vr_ik.cpp (skeleton post-hook: the arm targets, the open hand) and the host test
// quest/vr/tests/vr_drive_hands_tests.cpp (no guest memory, no Android).
//
// What the player sees (VR DRIVE WHEEL, the player drives a car in first person): the arms follow the Touch controllers
// (not the game's animated arms on the wheel); a hand that holds the rim (grip squeezed in the grab band) sits on the
// rim at its grab clock angle, turned with the wheel, closed; a free hand is relaxed open (closing with the grip).
//
// The fitted wheel (gta4_vr_drive_logic.h WheelFit) is fitted to the ANIMATED WRISTS (hand bones) of the driving clip,
// so its circle is the wrist circle, not the visible rim: a wrist target on that circle is exactly where the game puts
// the wrist. The design's +5 cm towards the driver / +2.5 cm outward (GT2 / VC) turn a physical rim point into a wrist
// point; on the wrist circle they are already contained (kept as named options, RimHandParams below).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "gta4_vr_body_logic.h"
#include "gta4_vr_drive_logic.h"

namespace gta4_vr_drive {

using gta4_vr_body::AxisAngleM;
using gta4_vr_body::GripHand;
using gta4_vr_body::GripToHand;
using gta4_vr_body::M;
using gta4_vr_body::RotationBetween;

// ---- grab band (widened) -----------------------------------------------------------------------------------------
// Measured with the headset worn: the player's wrists were ~0.15 m off the fitted circle. The grab band is widened from
// the earlier port's 0.10 radial / 0.12 axial (BandParams defaults, kept for the solver tests) to 0.14 / 0.16; the leave band (0.20
// / 0.25) stays wider.
inline BandParams GrabBand() { return BandParams{0.14f, 0.16f}; }
// The band tick's exit band: 2 cm wider than the grab band (no chatter at the edge).
inline BandParams TickExitBand(const BandParams& grab) { return BandParams{grab.radial + 0.02f, grab.axial + 0.02f}; }
// the widened band and the tick belong to the free hands feature. With free hands off (debug.gta4.vr_drive_free_hands
// 0) or VR HANDS OFF the grab latch, the BAND flag (LB / RB mask) and the haptics are the ones: BandParams{} 0.10 /
// 0.12 and no tick.
inline BandParams GrabBandFor(bool free_hands, float radial, float axial) {
  return free_hands ? BandParams{radial, axial} : BandParams{};
}
inline bool TickEnabled(bool free_hands, int tick) { return free_hands && tick != 0; }

// ---- haptic tick on entering the grab band (design 1.5: 0.20 amplitude, 12 ms) ----------------------------------------
// Once per entry: fires when a tracked, not holding hand enters the grab band; re-armed only after the hand left the
// wider exit band (or tracking was lost). A hand that holds the rim counts as inside: releasing on the rim and squeezing
// again does not tick.
struct BandTick {
  bool inside = false;
  uint32_t ticks = 0;
  bool Update(bool tracking, bool in_band, bool in_exit_band, bool held) {
    if (!tracking) {
      inside = false;
      return false;
    }
    if (held) {
      inside = true;
      return false;
    }
    if (inside) {
      if (!in_exit_band) inside = false;
      return false;
    }
    if (!in_band) return false;
    inside = true;
    ++ticks;
    return true;
  }
  void Reset() { inside = false; }
};

// ---- the held hand's clock angle ---------------------------------------------------------------------------------------
// The solver's per-hand grab reference turned by the wheel angle: ref + theta (RimPoint's grab_cw + theta). With one hand
// this is the hand's own clock angle (held at the lock when the hand slips past it: the hand slides on the rim); with two
// hands each reference is refreshed every frame, so each hand stays at its own clock angle on the rim. Not seeded yet (the
// first frame after a grab, or a spoke under min_spoke1): the hand's planar angle; false for a spoke under min_spoke1 (the
// caller keeps the last angle).
inline bool HandRimAngle(const CarWheelSolver& s, int h, const Wheel& w, V hand, float* cw,
                         const SolverParams& p = {}) {
  const V d = hand - w.c;
  const V pl = d - w.axis * Dot(d, w.axis);
  if (s.active[h] && s.seeded[h]) {
    *cw = WrapPi(s.ref[h] + s.theta);
    return true;
  }
  if (Length(pl) < p.min_spoke1) return false;
  *cw = CwAngle(w, pl);
  return true;
}

// ---- rim hand pose ------------------------------------------------------------------------------------------------------
// OpenXR grip axes (GripToHand conventions, gta4_vr_body_logic.h) of a hand closed around the rim at the rim frame f: the
// rim runs through the fist as the controller handle does: -Z (little finger -> thumb) points to 12 o'clock at 9 and 3
// (right: -Z = -tangent, left: -Z = +tangent; tangent = clockwise), +X into the right palm / out of the left one with
// both palms facing the hub (right: +X = outward, left: -outward), +Y = Z x X = the wheel axis (towards the driver).
// The design's "x = rim tangent, z = wheel axis" hand frame is this one: the knuckle line (index -> little base) runs
// along the rim, the back of the grip faces the driver. pitch (radians) turns the grip about the handle (tuning).
struct GripAxes {
  V x, y, z;
};
inline GripAxes RimGripAxes(const RimFrame& f, bool right, float pitch = 0.0f) {
  const float s = right ? 1.0f : -1.0f;
  GripAxes g{f.outward * s, f.axis, f.tangent * s};
  if (pitch != 0.0f) {
    const M r = AxisAngleM(g.z, pitch);
    g.x = r * g.x;
    g.y = r * g.y;
  }
  return g;
}

// rim_pose (debug.gta4.vr_drive_rim_pose):
//   kRimAnim (default): the game's own animated hand (wrist, knuckles, palm) turned about the wheel axis from its own
//     clock angle to the grab angle: the driving clip's grip exactly, on the rim (RimHandFromAnim); when the animated
//     wrist is not on the circle (radio / drive-by clip) the synthetic pose below.
//   kRimSynth: the wrist on the circle point (+ the tuning offsets), the hand frame from RimGripAxes through GripToHand.
//   kRimDesign: the design's literal target: grip = RimIkTarget (+5 cm towards the driver, +2.5 cm outward) through
//     GripToHand (the wrist lands another ~5 cm towards the driver and 5 cm down the rim: ~10 cm off the wrist circle).
//   kRimSocket (default): the literal SA / GT2 anatomical socket frame built directly (RimSocketHand below): knuckles
//     into the dash, palm facing the hub, the frame turned rigidly with the wheel.
//   kRimNeutral (A/B only, OUR adaptation, not from a mod): the driving clip's NEUTRAL hand (captured once per model at
//     +4208 ~ 0 with both wrists on the circle: NeutralClipHand) turned from its own clock angle to the socket angle;
//     the literal socket frame until it is captured.
enum RimPose : int { kRimAnim = 0, kRimSynth = 1, kRimDesign = 2, kRimSocket = 3, kRimNeutral = 4 };
struct RimHandParams {
  float axial_m = 0.0f;    // extra wrist offset towards the driver (debug.gta4.vr_drive_rim_axial_cm)
  float outward_m = 0.0f;  // extra wrist offset along the spoke (debug.gta4.vr_drive_rim_out_cm)
  float pitch = 0.0f;      // grip turned about the handle (debug.gta4.vr_drive_rim_pitch_deg)
  int fit_point = 0;       // the circle is the wrist (0) or the middle finger base (1) circle (debug.gta4.vr_drive_fit_point)
  float knuckle_len = 0.08f;  // animated wrist -> middle finger base
  float anim_tol_m = 0.06f;   // kRimAnim: the animated wrist must be this close to the circle (radial and axial)
};
inline GripHand RimHandSynth(const Wheel& w, float cw, bool right, const RimHandParams& p) {
  const RimFrame f = RimFrameAt(w, cw, 0.0f);
  const GripAxes a = RimGripAxes(f, right, p.pitch);
  GripHand g = GripToHand(1, f.pos, a.x, a.y, a.z, right);
  const V point = f.pos + f.axis * p.axial_m + f.outward * p.outward_m;
  g.wrist = p.fit_point == 1 ? point - g.knuckle * p.knuckle_len : point;
  return g;
}
inline GripHand RimHandDesign(const Wheel& w, float cw, bool right, const RimHandParams& p) {
  const RimFrame f = RimFrameAt(w, cw, 0.0f);
  const GripAxes a = RimGripAxes(f, right, p.pitch);
  return GripToHand(1, RimIkTarget(f), a.x, a.y, a.z, right);
}
// The animated hand (wrist point, knuckle and palm-out directions) turned about the wheel axis through the hub from its
// own clock angle to cw (clockwise as the driver sees it = a negative turn about the axis towards the driver). False when
// the animated wrist is off the circle by more than anim_tol_m (radially or axially) or at the hub.
inline bool RimHandFromAnim(const Wheel& w, V wrist, V knuckle, V palm, float cw, const RimHandParams& p, GripHand* out) {
  V point = wrist;
  if (p.fit_point == 1) point = wrist + Normalize(knuckle) * p.knuckle_len;
  const V d = point - w.c;
  const float ax = Dot(d, w.axis);
  const V pl = d - w.axis * ax;
  const float pr = Length(pl);
  if (pr < 0.02f || std::fabs(pr - w.r) > p.anim_tol_m || std::fabs(ax) > p.anim_tol_m) return false;
  const M r = AxisAngleM(w.axis, -WrapPi(cw - CwAngle(w, pl)));
  out->knuckle = Normalize(r * knuckle);
  out->second = Normalize(r * palm);
  out->wrist = w.c + r * (wrist - w.c);
  return true;
}

// ---- WHEEL-HANDS: the GT2 / VC / SA rim socket ---------------------------------
// The GT2 / VC / SA VR ports never draw a held hand at the player's own clock angle: GT2 (vr_driving_visuals.cpp:69-72,
// :132-134) puts the held hand at centre -+ rimRight * radius (9 / 3 o'clock) with rimRight = wheelRight turned by the
// wheel's Angle(), the same angle the drawn wheel turns by (123); VC (QuestDrivingVR.cpp BuildCarWheelMatrix
// :1443-1469) and SA (Driving.cpp FillHandleVisuals :1517-1535) do the same with their physical angle. ONE angle for
// both hands: GT2's wheel angle (clamped by its +-80 deg maxWheelAngle), as our clockwise theta (Gt2ThetaCw: 0 = 3
// o'clock, clockwise > 0). rim_socket (debug.gta4.vr_drive_rim_socket): 0 (default) this socket; 1 the own clock angle
// (ref + theta or RimFollow, A/B).
enum RimSocket : int { kSocketShared = 0, kSocketOwn = 1 };
// The socket's clock angle of hand h (0 left, 1 right): the left hand at 9 o'clock (pi), the right at 3 (0), turned by the
// wheel angle.
inline float RimSocketCw(int h, float theta_cw) { return WrapPi((h == 1 ? 0.0f : kPi) + theta_cw); }
// The drawn clock angle of a held hand (gta4_vr_ik.cpp): rim_socket 0 the socket; 1 the hand's own clock angle own_cw
// (GT2's reference + Angle(), Gt2HandRim).
inline float HeldHandCw(int rim_socket, int h, float theta_cw, float own_cw) {
  return rim_socket == kSocketShared ? RimSocketCw(h, theta_cw) : own_cw;
}
// The literal SA / GT2 anatomical socket frame, built DIRECTLY as a GripHand (not through GripToHand, whose knuckle line
// is 45 deg below the handle). SA Xr.cpp:8694-8731 ("rather than forcing a controller quaternion onto a synthetic
// socket"): forward = the wheel normal (fingers into the dash), the hand's side axis = +-socketRight; GT2 :132-134 the
// same (forward = -wheelBack, gripRight = rimRight). Here: knuckle = -axis (into the dash), out of the palm = -rimRight
// for the right hand / +rimRight for the left (both palms face the hub), the whole frame turned rigidly about the axis
// with the wheel. The SA / GT2 rim -> wrist offsets (+2.5 cm out, 5 cm towards the driver) are already in the fitted
// WRIST circle (the wheel is fitted to the animated wrists), so the wrist sits on the circle point (+ the tuning
// offsets, 0 by default; fit_point 1: the middle finger base circle, the wrist knuckle_len behind it).
// cw: the drawn clock angle (RimSocketCw with rim_socket 0); roll (0..1, debug.gta4.vr_drive_rim_roll / 100, A/B knob,
// NOT from a mod): the share of the hand's turn from its 9 / 3 rest applied to the frame (1 = rigid, the mods).
inline GripHand RimSocketHand(const Wheel& w, float cw, bool right, const RimHandParams& p, float roll = 1.0f) {
  const RimFrame f = RimFrameAt(w, cw, 0.0f);
  const float turn = WrapPi(cw - (right ? 0.0f : kPi)) * std::clamp(roll, 0.0f, 1.0f);
  const M r = AxisAngleM(w.axis, -turn);  // clockwise as the driver sees it = a negative turn about the axis
  GripHand g;
  g.knuckle = w.axis * -1.0f;
  g.second = Normalize(r * (right ? w.right * -1.0f : w.right));
  const V point = f.pos + f.axis * p.axial_m + f.outward * p.outward_m;
  g.wrist = p.fit_point == 1 ? point - g.knuckle * p.knuckle_len : point;
  return g;
}

// rim_pose 4 (A/B, OUR adaptation): the driving clip's NEUTRAL hand, captured once per model from the frames the wheel
// fit samples (gta4_vr_drive.cpp Gta4VrDriveSkeleton) when the game's steering +4208 is near 0 and both clip wrists are on
// the fitted circle (within anim_tol_m), in the vehicle's frame. Never re-captured (a live clip hand turns with the
// steer clips: ~100 deg at theta 63, plan topic 1). The neutral hands sit at ~10:15 and ~1:30, so turning them to the 9
// / 3 socket is a constant ~40 deg re-rotation (+ theta).
struct NeutralClipHand {
  bool ok = false;
  V wrist[2], knuckle[2], palm[2];  // vehicle-local
  uint32_t offers = 0, rejects = 0;
  // wheel_ok: w is the fitted wheel (anim / model cache source) of this vehicle; steer: +4208; hf / wrist: the clip
  // hands (vehicle-local); p: fit_point / knuckle_len / anim_tol_m as the IK uses them.
  bool Offer(bool wheel_ok, const Wheel& w, float steer, const V wrist_in[2], const gta4_vr_body::HandFrame hf[2],
             const RimHandParams& p, float steer_max = 0.05f) {
    if (ok) return false;
    ++offers;
    bool pass = wheel_ok && w.valid && std::isfinite(steer) && std::fabs(steer) < steer_max;
    for (int h = 0; h < 2 && pass; ++h) {
      const V point = p.fit_point == 1 ? wrist_in[h] + Normalize(hf[h].knuckle) * p.knuckle_len : wrist_in[h];
      pass = hf[h].ok && std::fabs(Planar(w, point) - w.r) < p.anim_tol_m && std::fabs(Axial(w, point)) < p.anim_tol_m;
    }
    if (!pass) {
      ++rejects;
      return false;
    }
    for (int h = 0; h < 2; ++h) {
      wrist[h] = wrist_in[h];
      knuckle[h] = hf[h].knuckle;
      palm[h] = hf[h].palm;
    }
    ok = true;
    return true;
  }
};
// The cached neutral hand h turned onto clock angle cw (w and the result in the frame the cache is in: vehicle-local).
inline bool RimHandNeutral(const Wheel& w, const NeutralClipHand& n, int h, float cw, const RimHandParams& p,
                           GripHand* out) {
  if (!n.ok) return false;
  return RimHandFromAnim(w, n.wrist[h], n.knuckle[h], n.palm[h], cw, p, out);
}

// ---- the held hand is exempt from ClipGate ---------------------------------------------------------------------------
// clip_gate (debug.gta4.vr_drive_clip_gate): 0 off; 1 (default) on, but an arm whose hand HOLDS the rim (GT2's Grabbed)
// stays the IK's (the steer clips swing the clip wrists off the circle while the player steers); 2 the gate (a held arm
// handed to the clip too). on_wheel: the ClipGate result (always true with clip_gate 0). Free hands (not held) keep the
// clip hand-over; not seated / drive-by still give both arms to the clip (FreeHandsActive: no publish).
inline bool ClipGateKeeps(int clip_gate, bool on_wheel, bool held) { return on_wheel || (clip_gate == 1 && held); }
// C1 ("driving by stick, Niko's hands keep going onto the wheel"): with clip_gate 1 a hand that does not hold the rim
// was handed to the clip whenever the steer clips swung the animated wrist > 9 cm off the fitted circle, i.e. all the
// time while the stick steers. The VR menu row WORLD AND HUD > CAR HANDS: FREE (index 0, default) = clip_gate 0 (a free
// hand follows its controller; it goes onto the rim only when it grips the wheel, GT2's Grabbed), CLIP GATE (1) = the
// earlier behaviour. debug.gta4.vr_drive_clip_gate, when set (prop >= 0), wins (0..2).
inline int ClipGateSetting(int prop, int menu_row) { return prop >= 0 ? std::clamp(prop, 0, 2) : (menu_row == 1 ? 1 : 0); }

// ---- car-only RDR1 arm IK switches -----------------------------------------------------------------------------------
// RDR1 VrArmIk.h PoseArm :491 handBack = -palmOut of the TARGET hand (192 the pole's wrist term rotated by the target),
// SolveArm's FrameXY hinge (203-215, our HingeSwing, vr_ik_solver 1) and rollShare 0.5 (244-254, :495-498, our
// vr_ik_roll 50). In the car only (debug.gta4.vr_drive_ik_solver 1 / vr_drive_ik_roll 50 / vr_drive_pole_target 1); on
// foot the vr_ik_* defaults stay. pole_target 1: the back of the hand = -g.second (the drawn hand: on the rim the
// socket's back of the hand); 0: the controller's (cx * side). With vr_grip 1 (the car path always) -g.second == cx *
// side for a hand that follows the controller, so only the held hand changes.
inline V CarHandBack(int pole_target, V second, V cx, float side) {
  return pole_target == 1 ? second * -1.0f : cx * side;
}

// ---- grab / release blend -----------------------------------------------------------------------------------------------
// The hand slides between the controller pose and the rim pose over ramp_s (no snap of up to the band width on a grab).
struct HandBlend {
  float w = 0.0f;
  float Step(bool on, float dt, float ramp_s) {
    const float k = ramp_s > 0.0f ? std::max(dt, 0.0f) / ramp_s : 1.0f;
    w = on ? std::min(1.0f, w + k) : std::max(0.0f, w - k);
    return w;
  }
};
inline GripHand BlendHand(const GripHand& a, const GripHand& b, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  if (t <= 0.0f) return a;
  if (t >= 1.0f) return b;
  GripHand g;
  g.wrist = a.wrist + (b.wrist - a.wrist) * t;
  g.knuckle = Normalize(a.knuckle * (1.0f - t) + b.knuckle * t, b.knuckle);
  g.second = PerpNormalize(a.second * (1.0f - t) + b.second * t, g.knuckle, b.second);
  return g;
}

// ---- open hand ----------------------------------------------------------------------------------------------------------
// The driving clip keeps a closed fist (design F2). A free hand is opened by straightening each finger joint part of the
// way: joint k turns its segment (and everything distal) towards the previous segment's direction (joint 0 of a finger:
// towards the straight direction `ref` = wrist -> finger base) by the fraction t (0 keeps the clip's fist, 1 straight).
// p0..p2: the finger's three bone positions (proximal -> distal), tip: the distal bone's long direction (TipDir). first:
// the first joint to relax (1 for the thumb: its base joint is not a hinge). Returns per joint the rotation and the pivot
// (already moved by the joints before it): applied in order, joint k's rotation turns bones k..2 about pivot[k].
struct FingerRelax {
  M r[3];
  V pivot[3];
};
inline FingerRelax RelaxFinger(V ref, V p0, V p1, V p2, V tip, float t, int first = 0) {
  FingerRelax o;
  V seg[3] = {p1 - p0, p2 - p1, tip};
  V piv[3] = {p0, p1, p2};
  t = std::clamp(t, 0.0f, 1.0f);
  V prev = Normalize(ref, Normalize(seg[0]));
  for (int k = 0; k < 3; ++k) {
    o.pivot[k] = piv[k];
    const V cur = Normalize(seg[k], prev);
    M r{};
    if (k >= first && t > 0.0f && Dot(cur, prev) > -0.5f) r = RotationBetween(cur, Normalize(cur * (1.0f - t) + prev * t, cur));
    o.r[k] = r;
    for (int j = k + 1; j < 3; ++j) {
      seg[j] = r * seg[j];
      piv[j] = piv[k] + r * (piv[j] - piv[k]);
    }
    prev = Normalize(r * cur, cur);
  }
  return o;
}
// The distal bone's long direction: the middle bone's long axis (seg1 = distal pos - middle pos) in the middle bone's
// frame (rows = its world matrix rows), carried over to the distal bone's frame (the phalanges share the long axis).
inline V TipDir(V seg1, const V rows1[3], const V rows2[3]) {
  const V l = Normalize(V{Dot(seg1, rows1[0]), Dot(seg1, rows1[1]), Dot(seg1, rows1[2])}, {1.0f, 0.0f, 0.0f});
  return Normalize(rows2[0] * l.x + rows2[1] * l.y + rows2[2] * l.z, Normalize(seg1));
}
// How open a hand is: open (0..1, debug.gta4.vr_drive_open_hand) while free, closing with the grip squeeze; 0 (the clip's
// fist) when on the rim (rim_w = the HandBlend weight).
inline float HandOpen(float open, float grip, float rim_w) {
  return std::clamp(open, 0.0f, 1.0f) * (1.0f - std::clamp(grip, 0.0f, 1.0f)) * (1.0f - std::clamp(rim_w, 0.0f, 1.0f));
}

// ---- seated and driving ----------------------------------------------------------------------------------
// CPed+572 & 0x20000000 and GET_DRIVER_OF_CAR stay set through the enter / exit / door / seat-shuffle clips and drive-by
// aiming. Free hands only when also SEATED (IS_CHAR_SITTING_IN_ANY_CAR: no enter task 734 / exit task 738) and not
// IS_PED_DOING_DRIVEBY. want = the rest of the gate (VR DRIVE WHEEL, free hands on, first person, control, anchored, the
// driver of a car). *handover: wanted but the clip owns the arms (the IK fades to the clip at once, no hold).
inline bool FreeHandsActive(bool want, bool seated, bool driveby, bool* handover) {
  const bool on = want && seated && !driveby;
  *handover = want && !on;
  return on;
}

// ---- is the clip's hand on the wheel? -----------------------------------------------------------------------
// The driving clip's hands sit on the fitted circle (the fit is made from them, lock poses included). A clip that takes a
// hand off the wheel (door, exit, phone, drive-by weapon, look-back) moves that ANIMATED wrist off the circle: that arm is
// left to the clip (its attachment follows the clip's hand, not the controller). The point is the one the wheel was fitted
// to (fit_point 0 the wrist, 1 the middle finger base). Hysteresis: on while within exit_m, back on within enter_m.
// Without a wheel the test cannot run and passes (the seated / drive-by natives still gate).
inline V ClipPoint(V wrist, V knuckle, int fit_point, float knuckle_len) {
  return fit_point == 1 ? wrist + Normalize(knuckle) * knuckle_len : wrist;
}
inline float CircleDev(const Wheel& w, V p) { return std::max(std::fabs(Planar(w, p) - w.r), std::fabs(Axial(w, p))); }
struct ClipGate {
  bool on = true;
  uint32_t off_frames = 0;
  bool Update(bool have_wheel, const Wheel& w, V point, float enter_m = 0.06f, float exit_m = 0.09f) {
    if (!have_wheel) {
      on = true;
      return on;
    }
    const float dev = CircleDev(w, point);
    on = dev < (on ? exit_m : enter_m);
    if (!on) ++off_frames;
    return on;
  }
};

// ---- animated arm <-> IK arm weight ------------------------------------------------------------------------
// Per arm: ramps 0 -> 1 over ramp_s while the free hand is wanted; when it stops being wanted (car_hands lost for an update,
// controller tracking lost, the clip took the hand) it first HOLDS for grace_s (the caller keeps the last solved pose, moved
// with the car, as the fp hold does for the camera), then ramps 1 -> 0 over ramp_s back to the clip's arm. No snap either
// way; a dropout shorter than grace_s is invisible.
struct ArmWeight {
  float w = 0.0f, off_s = 0.0f;
  float Step(bool on, float dt, float ramp_s, float grace_s) {
    dt = std::max(dt, 0.0f);
    const float k = ramp_s > 0.0f ? dt / ramp_s : 1.0f;
    if (on) {
      off_s = 0.0f;
      w = std::min(1.0f, w + k);
      return w;
    }
    off_s += dt;
    if (off_s > grace_s) w = std::max(0.0f, w - k);
    return w;
  }
  bool Holding() const { return w > 0.0f && off_s > 0.0f; }  // not wanted now: the last pose (grace / fade)
  void Reset() {
    w = 0.0f;
    off_s = 0.0f;
  }
};
// The elbow of the two-bone solve (gta4_vr_ik.cpp): shoulder s, unit dir to the (clamped) wrist target at dist, upper arm
// a, forearm b, unit pole perpendicular to dir.
inline V ElbowPoint(V s, V dir, float a, float b, float dist, V pole) {
  const float cos_a = std::clamp((a * a + dist * dist - b * b) / (2.0f * a * dist), -1.0f, 1.0f);
  const float sin_a = std::sqrt(std::max(0.0f, 1.0f - cos_a * cos_a));
  return s + dir * (a * cos_a) + pole * (a * sin_a);
}
// The pole at weight w: the clip's own elbow direction (anim_pole = the animated elbow perpendicular to dir) at 0, the IK
// pole at 1, turned about dir in between (no flip through zero when the two poles are nearly opposite). With the wrist
// target and the hand frame blended the same way, weight 0 reproduces the animated arm (elbow included) and weight 1 the
// IK arm exactly.
inline V ArmPoleBlend(V anim_pole, V ik_pole, V dir, float w) {
  w = std::clamp(w, 0.0f, 1.0f);
  if (w >= 1.0f) return ik_pole;
  const V a = PerpNormalize(anim_pole, dir, ik_pole);
  const V b = PerpNormalize(ik_pole, dir, a);
  const float ang = std::atan2(Dot(Cross(a, b), dir), Dot(a, b));
  return Normalize(AxisAngleM(dir, ang * w) * a, b);
}

// ---- the held hand follows the VISIBLE wheel ---------------------------------------------------------------
// The visible wheel mesh turns with the game's +4208 (rate limited, smoothed, speed scaled: lock 0.611 at speed), not with
// the solver's theta (the controllers). The driving clip's hands are glued to that visible wheel, so the clip wrists' turn
// about the wheel axis since the grab IS the visible wheel's turn. that premise is wrong (GTA IV cars have no steering
// wheel bone; the steer clips swing both clip hands rigidly off the rim and the delta freezes while they are off: the
// drawn left fist drifted to the right side). Default now 0, and with the socket (rim_socket 0) RimFollow is not used
// at all; kept for A/B with rim_socket 1. follow 1 (debug.gta4.vr_drive_rim_follow, default):
// the drawn hand = its grab angle + that turn (the hand holds the rim and spokes it grabbed); follow 0: ref + theta (the
// first commit: the hand slides over the rim while the game's steering lags). `div` = (visible - solver) for the log.
// Each clip arm is a sample of the turn: an arm whose clip hand leaves the circle drops out; one that comes back is
// re-based at the current turn (no jump). No arm on the circle: the turn is held.
struct RimFollow {
  bool on = false;
  float grab_cw = 0.0f, delta = 0.0f, div = 0.0f;
  bool base_ok[2] = {false, false};
  float base[2] = {0.0f, 0.0f};
  float Step(bool held, float solver_cw, const bool clip_ok[2], const float clip_cw[2], bool visible) {
    if (!held) {
      on = false;
      base_ok[0] = base_ok[1] = false;
      delta = div = 0.0f;
      return solver_cw;
    }
    if (!on) {
      on = true;
      grab_cw = solver_cw;
      delta = 0.0f;
      base_ok[0] = base_ok[1] = false;
    }
    // The turn from the arms already based; an arm (re)joining is based afterwards at the updated turn.
    float sum = 0.0f;
    int n = 0;
    for (int a = 0; a < 2; ++a) {
      if (!clip_ok[a]) {
        base_ok[a] = false;
        continue;
      }
      if (!base_ok[a]) continue;
      sum += WrapPi(clip_cw[a] - base[a] - delta);
      ++n;
    }
    if (n) delta += sum / float(n);
    for (int a = 0; a < 2; ++a) {
      if (clip_ok[a] && !base_ok[a]) {
        base[a] = clip_cw[a] - delta;
        base_ok[a] = true;
      }
    }
    const float vis = WrapPi(grab_cw + delta);
    div = WrapPi(vis - solver_cw);
    return visible ? vis : solver_cw;
  }
};

// ---- arm IK -> GTA4Wheel log (gta4_vr_ik.cpp Gta4VrIkCarStats) -----------------------------------------------------------
struct CarIkStats {
  int mode[2] = {0, 0};          // 0 animated, 1 controller, 2 rim clip hand, 3 rim synthetic, 4 rim design,
                                 // 5 rim socket literal, 6 rim neutral clip hand
  float open[2] = {0.0f, 0.0f};  // hand opening
  float w[2] = {0.0f, 0.0f};     // ArmWeight (0 the clip's arm, 1 the IK arm)
  int clip[2] = {1, 1};          // ClipGate: the clip's hand on the wheel
  float div_deg[2] = {0.0f, 0.0f};  // held hand: visible wheel turn - solver (max |.| since the last read)
  uint32_t hold_frames = 0;      // arm updates on the held / fading last pose (grace + ramp out)
  uint32_t clip_off[2] = {0, 0}; // updates handed to the clip because the clip's hand is off the wheel
  // (GTA4Wheel sock= / sockdev= / twist=): a held hand's drawn clock angle (deg; NAN when no hand was drawn on the rim
  // since the last read), drawn - the player's own hand clock angle (deg, max |.| since the last read; a separate
  // metric from div), the hand's twist about the forearm the IK applied (deg, max |.| since the last read).
  float sock_deg[2] = {NAN, NAN};
  float sockdev_deg[2] = {0.0f, 0.0f};
  float twist_deg[2] = {0.0f, 0.0f};
};

// ---- camera hook -> skeleton post-hook ------------------------------------------------------------------------------------
// Published by gta4_vr_drive.cpp every camera frame, read by the arm IK (gta4_vr_ik.cpp) in the same frame's skeleton
// update. Poses are VEHICLE-LOCAL: the IK puts them on the vehicle matrix of the skeleton update (no lag at speed).
struct FreeHandsIk {
  // free hands: VR DRIVE WHEEL, vr_drive_free_hands 1, VR HANDS not OFF, first person, the driver of a car, control, and
  // SEATED: IS_CHAR_SITTING_IN_ANY_CAR (in the vehicle, no enter task 734 / exit task 738) and not IS_PED_DOING_DRIVEBY
  // (20 Hz, gta4_vr_cheats.cpp).
  bool active = false;
  bool handover = false;  // free hands wanted but the driver is not seated / does a drive-by (the clip takes the arms)
  uint32_t vehicle = 0;
  bool wheel_ok = false;
  Wheel wheel;  // the latched wheel (axis towards the driver)
  RimHandParams rim;
  int rim_pose = kRimSocket;  // Default (kRimAnim)
  float open = 0.7f;
  float ramp_s = 0.08f;
  float arm_ramp_s = 0.12f, arm_grace_s = 0.10f;  // ArmWeight (debug.gta4.vr_drive_arm_ramp_ms / _arm_grace_ms)
  int clip_gate = 1;                               // ClipGate (debug.gta4.vr_drive_clip_gate: 0 off, 1 held exempt, 2)
  int rim_follow = 0;                              // RimFollow visible (debug.gta4.vr_drive_rim_follow; default 0)
  int rim_socket = kSocketShared;  // debug.gta4.vr_drive_rim_socket (0 GT2 / VC / SA socket, 1 own angle)
  float rim_roll = 1.0f;           // debug.gta4.vr_drive_rim_roll / 100 (RimSocketHand roll)
  float theta_cw = 0.0f;           // the solver's wheel angle (GT2: Gt2ThetaCw after this frame's Update)
  int ik_solver = 1;               // car-only arm IK: 1 RDR1 FrameXY hinge (HingeSwing), 0 minimal rotation
  float ik_roll = 0.5f;            // car-only forearm roll share (RDR1 rollShare)
  int pole_target = 1;             // car-only pole hand back: 1 -g.second (RDR1 target hand), 0 cx * side
  NeutralClipHand neutral;         // rim_pose 4: the model's neutral clip hands (vehicle-local)
  bool held[2] = {false, false};
  bool rim_ok[2] = {false, false};
  float rim_cw[2] = {0.0f, 0.0f};
  float grip[2] = {0.0f, 0.0f};
  bool pose_ok[2] = {false, false};
  V pos[2], x[2], y[2], z[2];  // controller grip poses (OpenXR grip axes)
  int64_t ms = 0;              // steady clock of the publish
};

}  // namespace gta4_vr_drive
