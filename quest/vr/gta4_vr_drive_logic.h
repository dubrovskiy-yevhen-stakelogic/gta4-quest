// driving: pure math of the hands-on-wheel steering, shared by gta4_vr_drive.cpp and the host test
// quest/vr/tests/vr_drive_tests.cpp (no guest memory, no Android).
//
// Ported from an earlier port native/vrhands/Steering.h (GrabLatch :35-41, InRimBand :54, the 45 deg step guard
// :168, RimPoint :246-250, SyncTheta :76/:112), with the one-hand slip / two-hand wind-up rules of the VC Quest port
// (QuestDrivingVR.cpp :1838-1971, VC PC VrCarSteering.h :67-108) and the GT2 output curve (vr_driving.cpp :16, :121-128).
//
// Space: VEHICLE-LOCAL (x right, y forward, z up: the rows of *(veh+32)), metres. Angles: radians. The wheel angle
// theta > 0 = clockwise as the driver sees it = a right turn; s = theta / range in [-1, 1], s > 0 = right.
// GTA IV's steering (sub_82643870, design F3): +4208 > 0 = LEFT; the pad stick right gives n > 0, desired = -n.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

#include "gta4_vr_body_logic.h"

namespace gta4_vr_drive {

using gta4_vr_body::Cross;
using gta4_vr_body::Dot;
using gta4_vr_body::Length;
using gta4_vr_body::Normalize;
using gta4_vr_body::PerpNormalize;
using gta4_vr_body::V;

constexpr float kPi = 3.14159265f;
constexpr float kTwoPi = 6.28318531f;
constexpr float kDeg = kPi / 180.0f;

inline float WrapPi(float a) { return std::remainder(a, kTwoPi); }
// The value equal to `wrapped` modulo 2 pi that is nearest to `near` (continuous angle tracking).
inline float Unwrap(float wrapped, float near) { return wrapped + kTwoPi * std::round((near - wrapped) / kTwoPi); }

// ---- wheel geometry ---------------------------------------------------------------------------------------------------
// axis: unit, pointing from the hub TOWARDS the driver; right: in the wheel plane, the driver's right; up = axis x right
// (the wheel's 12 o'clock for an upright wheel).
struct Wheel {
  V c{0.0f, 0.5f, 0.0f};
  V axis{0.0f, -1.0f, 0.0f};
  V right{1.0f, 0.0f, 0.0f};
  V up{0.0f, 0.0f, 1.0f};
  float r = 0.18f;
  bool valid = false;
};
inline Wheel MakeWheel(V c, V axis, V right_hint, float r) {
  Wheel w;
  w.c = c;
  w.axis = Normalize(axis, {0.0f, -1.0f, 0.0f});
  w.right = PerpNormalize(right_hint, w.axis, PerpNormalize({1.0f, 0.0f, 0.0f}, w.axis, {0.0f, 0.0f, 1.0f}));
  w.up = Cross(w.axis, w.right);
  w.r = r;
  w.valid = true;
  return w;
}
// axis-sign rule: the frame is turned to face the eye (a fitted normal can come out flipped). Flipping
// axis and up together keeps right, so the clockwise angle below is the driver's clockwise again.
inline Wheel FacingEye(const Wheel& w, V eye, bool* flipped = nullptr) {
  Wheel o = w;
  const bool flip = Dot(w.axis, eye - w.c) < 0.0f;
  if (flip) {
    o.axis = w.axis * -1.0f;
    o.up = w.up * -1.0f;
  }
  if (flipped) *flipped = flip;
  return o;
}
// VR bug 2 round 3: the axis oriented by the VEHICLE frame, not by the
// eye. The axis points from the hub towards the driver = the vehicle's backward (-y), whatever the head does; WheelFit
// already forces axis.y < 0 for a plane fit and the neutral / seat axes are DefaultAxis (y < 0), so on a sane wheel this
// never flips. FacingEye flipped a near-horizontal (garbage PCA) normal whenever the eye ray grazed the plane (flip toggled with head motion),
// and GT2's DrivingWheelBasis takes right = (back.z, 0, -back.x) from the axis alone, so the flipped axis mirrored
// right: the left hand's rim point landed on the right. Flipping axis and up together keeps right (as FacingEye), so
// the clockwise angle stays the driver's. debug.gta4.vr_drive_axis_vehicle 0 = the eye.
inline Wheel FacingDriver(const Wheel& w, bool* flipped = nullptr) {
  Wheel o = w;
  const bool flip = w.axis.y > 0.0f;
  if (flip) {
    o.axis = w.axis * -1.0f;
    o.up = w.up * -1.0f;
  }
  if (flipped) *flipped = flip;
  return o;
}
inline Wheel OrientWheel(const Wheel& w, V eye, bool by_vehicle, bool* flipped = nullptr) {
  return by_vehicle ? FacingDriver(w, flipped) : FacingEye(w, eye, flipped);
}
inline float Axial(const Wheel& w, V p) { return Dot(p - w.c, w.axis); }
inline float Planar(const Wheel& w, V p) {
  const V d = p - w.c;
  return Length(d - w.axis * Dot(d, w.axis));
}
// Clockwise (driver's view) angle of the in-plane direction d: 0 = 3 o'clock, +pi/2 = 6 o'clock.
inline float CwAngle(const Wheel& w, V d) { return std::atan2(-Dot(d, w.up), Dot(d, w.right)); }
// Grab zone (the earlier port Steering.h:54): any clock position, |planar - R| < 0.10 m, |axial| < 0.12 m.
struct BandParams {
  float radial = 0.10f, axial = 0.12f;
};
inline bool InRimBand(const Wheel& w, V p, const BandParams& b = {}) {
  return std::fabs(Planar(w, p) - w.r) < b.radial && std::fabs(Axial(w, p)) < b.axial;
}
// Rim point of the grab angle `grab_cw` (clockwise, at wheel angle 0) after the wheel turned by theta (P3 IK seam: the
// hand orbits with the wheel, the earlier port RimPoint :246-250).
inline V RimPoint(const Wheel& w, float grab_cw, float theta) {
  const float a = grab_cw + theta;
  return w.c + w.right * (w.r * std::cos(a)) - w.up * (w.r * std::sin(a));
}
struct RimFrame {
  V pos, tangent, axis, outward;  // tangent: the clockwise direction; outward: hub -> rim
};
inline RimFrame RimFrameAt(const Wheel& w, float grab_cw, float theta) {
  const float a = grab_cw + theta;
  RimFrame f;
  f.pos = RimPoint(w, grab_cw, theta);
  f.outward = w.right * std::cos(a) - w.up * std::sin(a);
  f.tangent = w.right * -std::sin(a) - w.up * std::cos(a);
  f.axis = w.axis;
  return f;
}
// P3 IK target on the rim: 5 cm towards the driver (GT2 vr_driving_visuals.cpp:132-146), 2.5 cm out along the spoke (VC
// QuestWeaponVR.cpp:3386-3410).
inline V RimIkTarget(const RimFrame& f) { return f.pos + f.axis * 0.05f + f.outward * 0.025f; }

// ---- grab latch -------------------------------------------------------------------------------------------------------
// VC QuestDrivingVR.cpp:1838-1857 / the earlier port Steering.h:39: a grab needs a FRESH squeeze (grip >= 0.65 after it was <= 0.30)
// with the hand in the rim band; a grip already held when the hand arrives does not grab. Release at <= 0.30 or on a
// tracking loss. Toggle mode (debug.gta4.vr_drive_toggle_grip 1): a fresh squeeze in the band grabs, the next fresh
// squeeze anywhere releases (letting go of the grip does not).
// Leave-the-wheel release: a held hand that stays outside the WIDE band (LeaveBand: |planar - R| > 0.20 m or |axial| >
// 0.25 m) for leave_s is released, whatever the grip (a resting grip of 0.35-0.6 on Touch, or toggle mode with an open
// hand, must not keep steering from the lap or the stick). Hold mode then needs a fresh squeeze again.
struct GrabParams {
  float on = 0.65f, off = 0.30f;
  bool toggle = false;
  bool leave = true;
  float leave_s = 0.10f;
};
enum GrabEvent : int { kGrabNone = 0, kGrabbed = 1, kReleased = -1 };
struct GrabLatch {
  bool held = false;
  bool armed = false;  // the grip was <= off since the last squeeze
  float away = 0.0f;   // seconds the held hand has been outside the wide band
  uint32_t leaves = 0; // releases by the leave rule
  // far: the hand is outside the wide band (only read while held); dt: seconds since the last update.
  int Update(float grip, bool in_band, bool tracking, const GrabParams& p, bool far = false, float dt = 0.0f) {
    if (!tracking) {
      const bool was = held;
      held = false;
      armed = false;
      away = 0.0f;
      return was ? kReleased : kGrabNone;
    }
    if (held && p.leave) {
      away = far ? away + std::max(dt, 0.0f) : 0.0f;
      if (far && away >= p.leave_s) {
        held = false;
        away = 0.0f;
        ++leaves;
        if (!p.toggle) armed = grip <= p.off;  // hold mode: a fresh squeeze is needed to grab again
        return kReleased;
      }
    } else {
      away = 0.0f;
    }
    if (p.toggle) {
      if (grip <= p.off) {
        armed = true;
        return kGrabNone;
      }
      if (grip >= p.on && armed) {
        armed = false;
        if (held) {
          held = false;
          return kReleased;
        }
        if (in_band) {
          held = true;
          return kGrabbed;
        }
      }
      return kGrabNone;
    }
    if (held) {
      if (grip <= p.off) {
        held = false;
        armed = true;
        return kReleased;
      }
      return kGrabNone;
    }
    if (grip <= p.off) {
      armed = true;
      return kGrabNone;
    }
    if (grip >= p.on) {
      const bool grab = armed && in_band;
      armed = false;  // a squeeze outside the band is spent: it never grabs later
      if (grab) {
        held = true;
        return kGrabbed;
      }
    }
    return kGrabNone;
  }
  // Forced release (gate closed: menu, not the driver, vehicle change): a fresh squeeze is needed again.
  bool Release() {
    const bool was = held;
    held = false;
    armed = false;
    away = 0.0f;
    return was;
  }
  // The squeeze starting now could become a grab: the XR thread claims a squeeze for the wheel (masks its LB / RB)
  // only then; any other squeeze passes through as LB / RB.
  bool CanGrab(bool in_band) const { return in_band && armed && !held; }
};
// The wide band of the leave rule.
inline BandParams LeaveBand() { return BandParams{0.20f, 0.25f}; }

// ---- wheel angle solver -----------------------------------------------------------------------------------------------
// One hand: theta follows the hand's clockwise angle from its grab reference; past +-range the hand slips (theta clamped,
// the reference re-seated). Two hands: the chord L -> R; the continuous chord angle is NOT clamped (wind-up: past the lock
// the hands must come back before the wheel moves), only theta is. Per-hand references are refreshed while two hands
// hold, so dropping one is seamless. A step over 45 deg in one frame (tracking glitch) re-seats the reference without
// moving the wheel; a spoke shorter than 6 cm (one hand) / a chord shorter than 1 cm (two hands) holds the reading.
struct SolverParams {
  float range = 80.0f * kDeg;
  float max_step = 45.0f * kDeg;
  float min_spoke1 = 0.06f;
  float min_spoke2 = 0.01f;
};
struct CarWheelSolver {
  float theta = 0.0f;
  bool active[2] = {false, false};
  bool seeded[2] = {false, false};
  float ref[2] = {0.0f, 0.0f}, cont[2] = {0.0f, 0.0f};
  bool two_seeded = false;
  float ref2 = 0.0f, cont2 = 0.0f;
  uint32_t reseats = 0, slips = 0, holds = 0;

  bool Holding() const { return active[0] || active[1]; }
  // No hand holds: theta follows the game's own steering (SyncTheta below), so a grab while the game re-centres the car
  // does not snap.
  void Sync(float theta_game, const SolverParams& p) {
    if (!Holding()) theta = std::clamp(theta_game, -p.range, p.range);
  }
  void Grab(int h) {
    active[h] = true;
    seeded[h] = false;  // seeded on the first frame with a valid spoke: ref = raw - theta, so the wheel never jumps
    two_seeded = false;
  }
  void Drop(int h) {
    active[h] = false;
    seeded[h] = false;
    two_seeded = false;
  }
  void DropAll() {
    Drop(0);
    Drop(1);
  }

  float Update(const Wheel& w, const V hand[2], const SolverParams& p) {
    V d[2];
    float spoke[2];
    for (int h = 0; h < 2; ++h) {
      const V v = hand[h] - w.c;
      d[h] = v - w.axis * Dot(v, w.axis);
      spoke[h] = Length(d[h]);
    }
    if (active[0] && active[1]) {
      const V chord = d[1] - d[0];
      if (Length(chord) >= p.min_spoke2) {
        const float raw = CwAngle(w, chord);
        if (!two_seeded) {
          ref2 = WrapPi(raw - theta);
          cont2 = theta;
          two_seeded = true;
        } else {
          const float cand = Unwrap(WrapPi(raw - ref2), cont2);
          if (std::fabs(cand - cont2) > p.max_step) {
            ref2 = WrapPi(raw - cont2);
            ++reseats;
          } else {
            cont2 = cand;
          }
        }
        theta = std::clamp(cont2, -p.range, p.range);
      } else {
        ++holds;
      }
      for (int h = 0; h < 2; ++h) {
        if (spoke[h] >= p.min_spoke1) {
          ref[h] = WrapPi(CwAngle(w, d[h]) - theta);
          cont[h] = theta;
          seeded[h] = true;
        } else {
          seeded[h] = false;
        }
      }
      return theta;
    }
    for (int h = 0; h < 2; ++h) {
      if (!active[h]) continue;
      if (spoke[h] < p.min_spoke1) {
        ++holds;
        continue;
      }
      const float raw = CwAngle(w, d[h]);
      if (!seeded[h]) {
        ref[h] = WrapPi(raw - theta);
        cont[h] = theta;
        seeded[h] = true;
        continue;
      }
      const float cand = Unwrap(WrapPi(raw - ref[h]), cont[h]);
      if (std::fabs(cand - cont[h]) > p.max_step) {
        ref[h] = WrapPi(raw - cont[h]);
        ++reseats;
        continue;
      }
      cont[h] = cand;
      if (std::fabs(cont[h]) > p.range) {
        theta = std::clamp(cont[h], -p.range, p.range);
        ref[h] = WrapPi(raw - theta);
        cont[h] = theta;
        ++slips;
      } else {
        theta = cont[h];
      }
    }
    return theta;
  }
};

// ---- output: wheel angle -> steering s --------------------------------------------------------------------------------
// s = clamp(theta / range); dead zone with rescale (VC :1965-1971); GT2 curve s = sign |s|^(100 / sens).
struct OutputParams {
  float range = 80.0f * kDeg;
  float deadzone = 0.03f;
  float sens = 100.0f;  // 50..200
};
inline float ShapeSteer(float theta, const OutputParams& p) {
  const float x = std::clamp(theta / p.range, -1.0f, 1.0f);
  const float a = std::fabs(x);
  if (a <= p.deadzone) return 0.0f;
  float y = (a - p.deadzone) / (1.0f - p.deadzone);
  if (p.sens != 100.0f && p.sens > 0.0f) y = std::pow(y, 100.0f / p.sens);
  return x < 0.0f ? -y : y;
}
// Inverse of ShapeSteer (for |s| > 0: the theta whose output is s).
inline float UnshapeSteer(float s, const OutputParams& p) {
  const float a = std::min(std::fabs(s), 1.0f);
  if (a <= 0.0f) return 0.0f;
  float y = a;
  if (p.sens != 100.0f && p.sens > 0.0f) y = std::pow(y, p.sens / 100.0f);
  const float x = p.deadzone + (1.0f - p.deadzone) * y;
  return (s < 0.0f ? -x : x) * p.range;
}
// SyncTheta: the wheel angle of the game's current steering +4208 (> 0 = left): s_game = -steer.
// With no dead zone / curve this is theta = -steer * range; with them it is the exact inverse, so the stick the solver
// sends right after a grab asks for the steering the car already has.
inline float SyncTheta(float steer_4208, const OutputParams& p) { return UnshapeSteer(-steer_4208, p); }
// GT2 smoothing below sens 100: tau = (100 - sens) * 3.6 ms, dt clamped to 0.05 s.
inline float SmoothTau(float sens) { return sens < 100.0f ? (100.0f - sens) * 0.0036f : 0.0f; }
struct Smoother {
  float y = 0.0f;
  float Step(float x, float dt, float sens) {
    const float tau = SmoothTau(sens);
    if (tau <= 0.0f) return y = x;
    const float k = 1.0f - std::exp(-std::clamp(dt, 0.0f, 0.05f) / tau);
    return y += (x - y) * k;
  }
};

// ---- feed A: pad precompensation -------------------------------------------------------------------------------------
// The game reads the stick as a byte and applies a 0.25 dead zone with rescale (sub_822B7A50 / sub_828CAD78, design F3):
// left_x = sign(s) (0.25 + 0.75 |s|) inverts it, so the game's desired steering is -s (stick right = right turn).
constexpr float kGameStickDeadzone = 0.25f;
inline float PadPrecomp(float s) {
  s = std::clamp(s, -1.0f, 1.0f);
  if (s == 0.0f) return 0.0f;
  const float x = kGameStickDeadzone + (1.0f - kGameStickDeadzone) * std::fabs(s);
  return s < 0.0f ? -x : x;
}
// Feed B (P4 seam, not wired in P1): the post-hook of sub_82643870 would write +4208 = -s and +4216 = -s * handling+132.
inline float FeedB4208(float s) { return -std::clamp(s, -1.0f, 1.0f); }
inline float FeedB4216(float s, float lock) { return FeedB4208(s) * lock; }

// ---- feed A sign watchdog (the pad path's sign is experiment W3, not checked on the device) ---------------
// While a hand holds the wheel with |s| > s_min in one direction for settle_s, the game's +4208 must answer with the
// OPPOSITE sign (+4208 > 0 = left, s > 0 = right). Inverted = +4208 has the SAME sign as s, above steer_min, and moved
// at least move_min towards it since the window started (a +4208 frozen by another state, or still unwinding from the
// previous turn, never counts), for bad_s in a row. Then `bad` latches: the caller drops the override for good (until
// VR DRIVE is switched off and on). The zero gate (task 709 / veh+3846 / veh+3844) suspends the check.
struct SignWatchParams {
  float s_min = 0.30f, settle_s = 0.30f, steer_min = 0.15f, move_min = 0.10f, bad_s = 0.30f;
};
struct SignWatch {
  int sign = 0;          // the direction of the current window (0: none)
  float same_t = 0.0f;   // seconds in this window
  float bad_t = 0.0f;    // seconds of inverted response in a row
  float steer0 = 0.0f;   // +4208 at the window start
  bool bad = false;
  uint32_t oks = 0, inverted = 0;  // frames with a checked correct / inverted response
  bool Update(bool holding, float s, float steer_4208, bool zero_gate, float dt, const SignWatchParams& p = {}) {
    if (bad) return true;
    const int sg = (holding && std::isfinite(s) && std::fabs(s) > p.s_min) ? (s > 0.0f ? 1 : -1) : 0;
    if (sg == 0 || zero_gate || !std::isfinite(steer_4208)) {
      sign = 0;
      same_t = bad_t = 0.0f;
      return false;
    }
    if (sg != sign) {
      sign = sg;
      same_t = bad_t = 0.0f;
      steer0 = steer_4208;
      return false;
    }
    same_t += std::max(dt, 0.0f);
    if (same_t < p.settle_s) return false;
    const float toward_s = steer_4208 * float(sg);  // > 0: +4208 has the sign of s (inverted)
    if (toward_s > p.steer_min && (steer_4208 - steer0) * float(sg) > p.move_min) {
      ++inverted;
      bad_t += std::max(dt, 0.0f);
      if (bad_t >= p.bad_s) bad = true;
    } else {
      if (-toward_s > p.steer_min) ++oks;
      bad_t = 0.0f;
    }
    return bad;
  }
};

// ---- automatic wheel fit ----------------------------------------------------------------------------------------------
// Design 2: the game's driving clips keep the animated hands (bones 1219 / 1232) on the wheel. Frames are sampled in
// vehicle-local space (sub_828D5060 post-hook, before the arm IK) and accepted only when steady: the player drives with
// control, at least 0.7 s after sitting, the hand span 0.25-0.55 m, each hand moved < 1 cm over the last 10 frames
// (rejects REVERSE / HORN / CHANGE_STATION / drive-by clips in motion). Neutral frames (|+4208| < 0.05) give the centre
// (median of the hand midpoints) and radius (median half span, clamped 0.13-0.24); lock frames (|+4208| > 0.9, the
// steer_l / steer_r poses) add rim points at other clock angles: with enough of both locks a least-squares plane and an
// in-plane circle give centre, radius and normal (points off the median wheel by > 6 cm radial / 8 cm axial are dropped
// first, then up to three passes each drop points more than 3 cm off the last fitted circle).
// Before that the normal is the vehicle forward tilted back 22 deg, made perpendicular to the hand chord.
// (neutral-only fit): the hands need not sit at 9 and 3. The rim tangent at each hand (the animated hand's index base -
// little finger base: the knuckle line runs along the rim in a grip) gives their clock angle phi above 9 / 3
// (HandClockAngle; median over the neutral frames); the centre is then h tan(phi) below the chord midpoint and the
// radius h / cos(phi) (h = half span). Without tangents phi = 0 (the old 9 / 3 rule; logged as nphi = 0). The pre-trim
// before the first plane pass is loose radially (0.12 m) and is skipped when it would leave too few points for a plane.
struct FitParams {
  int min_samples = 30;
  int min_lock = 12;  // per lock side, for the plane / circle fit
  float steer_neutral = 0.05f, steer_lock = 0.9f;
  float span_min = 0.25f, span_max = 0.55f;
  float stable_m = 0.01f;
  int stable_frames = 10;
  float settle_s = 0.7f;
  float r_min = 0.13f, r_max = 0.24f;
  float tilt_deg = 22.0f;
  float trim_m = 0.03f;          // plane / circle passes: points further off the fitted circle are dropped
  float pretrim_radial_m = 0.12f, pretrim_axial_m = 0.08f;  // before the first pass, against the neutral wheel
  bool pretrim_fallback = true;  // keep every point when the pre-trim would leave too few for a plane
  float phi_agree_deg = 25.0f;   // the two hands' clock angles must agree this well (symmetric grip)
  float phi_max_deg = 50.0f;     // |phi| clamp
  // VR bug 2 round 3 plane guard (PlaneGuard; debug.gta4.vr_drive_plane_guard 0 = off): a plane fit whose normal is more
  // than plane_max_dev_deg off the neutral axis, or whose tilt is outside [plane_tilt_min_deg, plane_tilt_max_deg], is
  // refused and the neutral fit kept (seen in a recorded ride: a lock-clip PCA plane 81 deg off the neutral, tilt -59).
  // The lower tilt bound is -15 deg, not 0: a legit plane fit can have a tilt of only 2.3-3.7 deg. With the fixed 22
  // deg neutral axis the 30 deg limit already refuses any plane below -8 deg.
  bool plane_guard = true;
  float plane_max_dev_deg = 30.0f;
  float plane_tilt_min_deg = -15.0f, plane_tilt_max_deg = 45.0f;
};
enum FitReject : int { kFitOk = 0, kFitNotDriver, kFitSettle, kFitWarmup, kFitUnstable, kFitSpan, kFitSteer, kFitRejectCount };
struct FitStats {
  int n = 0;                 // neutral frames
  int n_lock[2] = {0, 0};    // [0] left lock (+4208 > 0.9), [1] right lock
  int used = 0;              // points in the final fit
  float spread = 0.0f;       // RMS distance of the used points from the circle (radial + axial), metres
  bool plane = false;        // normal from the plane / circle fit (else the 22 deg default)
  float tilt_deg = 0.0f;     // axis tilt: angle of the axis above the vehicle's backward direction
  int n_phi = 0;             // neutral frames with a clock angle from the hand tangents
  float phi_deg = 0.0f;      // the neutral hands' clock angle above 9 / 3 used by the neutral fit (0: none)
  // VR bug 2 round 3: the plane guard's verdict on this fit's plane (kPlaneOk when no plane was fitted or it was kept);
  // refused_*: the refused plane's normal, its cosine to the neutral axis and its tilt (log).
  int plane_refused = 0;
  float refused_dot = 0.0f, refused_tilt_deg = 0.0f;
  V refused_nrm{};
};
// Default axis: towards the driver = vehicle backward, tilted up by `tilt` (the steering column rises towards the driver,
// so the wheel face looks back and up; UNVERIFIED for GTA IV's cabins, design 2).
inline V DefaultAxis(float tilt_deg) {
  const float t = tilt_deg * kDeg;
  return {0.0f, -std::cos(t), std::sin(t)};
}
inline float AxisTiltDeg(V axis) { return std::atan2(axis.z, -axis.y) / kDeg; }

// VR bug 2 round 3 plane guard: is the fitted normal `nrm` a steering wheel's? kPlaneOffNeutral: more than
// p.plane_max_dev_deg from the neutral axis (cosine below cos(dev); NaN fails); kPlaneTilt: tilt (AxisTiltDeg) outside
// [p.plane_tilt_min_deg, p.plane_tilt_max_deg]. *dot / *tilt_deg: the measured values (log).
enum PlaneRefuse : int { kPlaneOk = 0, kPlaneOffNeutral, kPlaneTilt, kPlaneRefuseCount };
inline constexpr const char* kPlaneRefuseNames[kPlaneRefuseCount] = {"ok", "normal off the neutral axis",
                                                                     "tilt out of range"};
inline int PlaneGuard(V nrm, V neutral_axis, const FitParams& p, float* dot = nullptr, float* tilt_deg = nullptr) {
  const float d = Dot(Normalize(nrm, {0.0f, 0.0f, 0.0f}), Normalize(neutral_axis, {0.0f, 0.0f, 0.0f}));
  const float t = AxisTiltDeg(nrm);
  if (dot) *dot = d;
  if (tilt_deg) *tilt_deg = t;
  if (!(d >= std::cos(p.plane_max_dev_deg * kDeg))) return kPlaneOffNeutral;
  if (!(t >= p.plane_tilt_min_deg && t <= p.plane_tilt_max_deg)) return kPlaneTilt;
  return kPlaneOk;
}
// (gta4_vr_drive.cpp PublishFit's REFUSED line): due once per refusal reason; a plane fit accepted (anim_ok, st.plane)
// re-arms it (-1), so a refusal after an accepted plane is logged even for the same reason. *logged: the reason last
// logged (-1 none; the glue also resets it on a vehicle change).
inline bool PlaneRefuseLogDue(int* logged, bool anim_ok, const FitStats& st) {
  if (anim_ok && st.plane_refused != kPlaneOk) {
    const bool due = st.plane_refused != *logged;
    *logged = st.plane_refused;
    return due;
  }
  if (anim_ok && st.plane) *logged = -1;
  return false;
}
// The same guard for a CACHED plane wheel (the cache keeps no neutral axis): the neutral axis rebuilt as the fit builds
// it, DefaultAxis made perpendicular to the wheel's right (the fit's chord direction).
inline int CachedPlaneGuard(const Wheel& w, const FitParams& p, float* dot = nullptr, float* tilt_deg = nullptr) {
  const V neutral = PerpNormalize(DefaultAxis(p.tilt_deg), w.right, DefaultAxis(p.tilt_deg));
  return PlaneGuard(w.axis, neutral, p, dot, tilt_deg);
}

// Clock angle phi (radians, + = above 9 / 3, i.e. 10 and 2; - = 8 and 4) of a symmetric two-hand grip from the rim
// tangents tl / tr at the hands l / r (any sign, e.g. index base - little finger base), in the plane of the default axis
// made perpendicular to the chord. False when a tangent is mostly out of that plane or the hands disagree by more than
// agree_deg.
inline bool HandClockAngle(V l, V r, V tl, V tr, float tilt_deg, float agree_deg, float* phi) {
  const V chord = Normalize(r - l, {1.0f, 0.0f, 0.0f});
  const V axis = PerpNormalize(DefaultAxis(tilt_deg), chord, DefaultAxis(tilt_deg));
  const V up = Cross(axis, chord);
  float a[2];
  const V t[2] = {tl, tr};
  for (int h = 0; h < 2; ++h) {
    float tx = Dot(t[h], chord), ty = Dot(t[h], up);
    const float len = Length(t[h]);
    if (!(len > 1e-4f) || std::sqrt(tx * tx + ty * ty) < 0.5f * len) return false;
    if (ty < 0.0f) tx = -tx, ty = -ty;  // the upward tangent
    a[h] = h == 0 ? std::atan2(tx, ty) : std::atan2(-tx, ty);
  }
  if (std::fabs(a[0] - a[1]) > agree_deg * kDeg) return false;
  *phi = 0.5f * (a[0] + a[1]);
  return std::isfinite(*phi);
}

namespace detail {
inline float Median(float* v, int n) {
  if (n <= 0) return 0.0f;
  std::nth_element(v, v + n / 2, v + n);
  const float hi = v[n / 2];
  if (n & 1) return hi;
  return 0.5f * (hi + *std::max_element(v, v + n / 2));
}
// Eigenvector of the smallest eigenvalue of a symmetric 3x3 (cyclic Jacobi).
inline V SmallestEigenvector(double a[3][3]) {
  double v[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  for (int sweep = 0; sweep < 32; ++sweep) {
    const double off = a[0][1] * a[0][1] + a[0][2] * a[0][2] + a[1][2] * a[1][2];
    if (off < 1e-24) break;
    for (int p = 0; p < 2; ++p) {
      for (int q = p + 1; q < 3; ++q) {
        if (std::fabs(a[p][q]) < 1e-30) continue;
        const double theta = (a[q][q] - a[p][p]) / (2.0 * a[p][q]);
        const double t = (theta >= 0 ? 1.0 : -1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1.0));
        const double c = 1.0 / std::sqrt(t * t + 1.0), s = t * c;
        for (int k = 0; k < 3; ++k) {  // A <- J^T A J
          const double akp = a[k][p], akq = a[k][q];
          a[k][p] = c * akp - s * akq;
          a[k][q] = s * akp + c * akq;
        }
        for (int k = 0; k < 3; ++k) {
          const double apk = a[p][k], aqk = a[q][k];
          a[p][k] = c * apk - s * aqk;
          a[q][k] = s * apk + c * aqk;
        }
        for (int k = 0; k < 3; ++k) {
          const double vkp = v[k][p], vkq = v[k][q];
          v[k][p] = c * vkp - s * vkq;
          v[k][q] = s * vkp + c * vkq;
        }
      }
    }
  }
  int m = 0;
  for (int i = 1; i < 3; ++i)
    if (a[i][i] < a[m][m]) m = i;
  return Normalize({float(v[0][m]), float(v[1][m]), float(v[2][m])});
}
// Algebraic (Kasa) circle fit of 2D points: false when degenerate.
inline bool FitCircle2D(const float* x, const float* y, int n, float* cx, float* cy, float* r) {
  if (n < 3) return false;
  double mx = 0, my = 0;
  for (int i = 0; i < n; ++i) mx += x[i], my += y[i];
  mx /= n, my /= n;
  double sxx = 0, sxy = 0, syy = 0, sxz = 0, syz = 0, sz = 0;
  for (int i = 0; i < n; ++i) {
    const double u = x[i] - mx, v = y[i] - my, z = u * u + v * v;
    sxx += u * u, sxy += u * v, syy += v * v, sxz += u * z, syz += v * z, sz += z;
  }
  // Centred: sum u = sum v = 0, so F = -sz / n and [sxx sxy; sxy syy] [D E] = -[sxz syz].
  const double det = sxx * syy - sxy * sxy;
  if (!(std::fabs(det) > 1e-18)) return false;
  const double d = (-sxz * syy + syz * sxy) / det, e = (-syz * sxx + sxz * sxy) / det, f = -sz / n;
  const double ucx = -d / 2, ucy = -e / 2, rr = ucx * ucx + ucy * ucy - f;
  if (!(rr > 0)) return false;
  *cx = float(ucx + mx);
  *cy = float(ucy + my);
  *r = float(std::sqrt(rr));
  return std::isfinite(*r);
}
}  // namespace detail

struct WheelFit {
  static constexpr int kCap = 256;      // neutral frames kept (ring)
  static constexpr int kLockCap = 96;   // lock frames kept per side (ring)
  static constexpr int kHist = 16;      // hand history for the stability test

  V hist[2][kHist] = {};
  int hist_n = 0, hist_i = 0;
  std::array<V, kCap> mid{}, left{}, right{};
  std::array<float, kCap> half{};
  std::array<float, kCap> phi{};  // HandClockAngle of the neutral frame (NaN: none)
  int n = 0, ni = 0;
  std::array<V, kLockCap> lock_pts[2][2] = {};  // [side][hand]
  int nl[2] = {0, 0}, li[2] = {0, 0};
  uint32_t seen = 0;
  uint32_t rejects[kFitRejectCount] = {};
  // Fit() scratch (kept here, not on the stack: the skeleton update may run on a job thread with a small stack).
  static constexpr int kMaxPts = 2 * kCap + 4 * kLockCap;
  struct Scratch {
    float buf[kCap];
    float buf2[kCap];
    V pts[kMaxPts];
    bool keep[kMaxPts];
    float xs[kMaxPts], ys[kMaxPts];
  };
  mutable Scratch scratch{};

  // Drops every sample (no large temporary: see Scratch).
  void Reset() {
    hist_n = hist_i = 0;
    n = ni = 0;
    nl[0] = nl[1] = li[0] = li[1] = 0;
    seen = 0;
    for (uint32_t& r : rejects) r = 0;
  }
  int Count() const { return n; }

  // One skeleton frame: l, r = the animated hand bones (vehicle-local), steer = +4208, since_seat_s = time in the seat;
  // tl / tr (optional): the rim tangents at the hands (index base - little finger base, vehicle-local) for the neutral
  // frames' clock angle.
  FitReject Add(V l, V r, float steer, float since_seat_s, bool driver_ok, const FitParams& p, const V* tl = nullptr,
                const V* tr = nullptr) {
    ++seen;
    FitReject why = kFitOk;
    if (!driver_ok) {
      why = kFitNotDriver;
      hist_n = 0;
    } else {
      hist[0][hist_i] = l;
      hist[1][hist_i] = r;
      hist_i = (hist_i + 1) % kHist;
      hist_n = std::min(hist_n + 1, kHist);
      const int window = std::clamp(p.stable_frames, 1, kHist - 1);
      if (since_seat_s < p.settle_s) {
        why = kFitSettle;
      } else if (hist_n <= window) {
        why = kFitWarmup;
      } else {
        bool stable = true;
        for (int k = 1; k <= window && stable; ++k) {
          const int j = (hist_i - 1 - k + 2 * kHist) % kHist;
          stable = Length(hist[0][j] - l) < p.stable_m && Length(hist[1][j] - r) < p.stable_m;
        }
        const float span = Length(r - l);
        if (!stable) {
          why = kFitUnstable;
        } else if (span < p.span_min || span > p.span_max) {
          why = kFitSpan;
        } else if (std::fabs(steer) < p.steer_neutral) {
          mid[ni] = (l + r) * 0.5f;
          half[ni] = 0.5f * span;
          left[ni] = l;
          right[ni] = r;
          float a = 0.0f;
          phi[ni] = (tl && tr && HandClockAngle(l, r, *tl, *tr, p.tilt_deg, p.phi_agree_deg, &a))
                        ? std::clamp(a, -p.phi_max_deg * kDeg, p.phi_max_deg * kDeg)
                        : std::numeric_limits<float>::quiet_NaN();
          ni = (ni + 1) % kCap;
          n = std::min(n + 1, kCap);
        } else if (std::fabs(steer) > p.steer_lock) {
          const int side = steer > 0.0f ? 0 : 1;
          lock_pts[side][0][li[side]] = l;
          lock_pts[side][1][li[side]] = r;
          li[side] = (li[side] + 1) % kLockCap;
          nl[side] = std::min(nl[side] + 1, kLockCap);
        } else {
          why = kFitSteer;
        }
      }
    }
    ++rejects[why];
    return why;
  }

  bool Fit(Wheel* out, FitStats* stats, const FitParams& p) const {
    FitStats st;
    st.n = n;
    st.n_lock[0] = nl[0];
    st.n_lock[1] = nl[1];
    if (stats) *stats = st;
    if (n < p.min_samples) return false;
    float* buf = scratch.buf;
    V c{};
    for (int axis = 0; axis < 3; ++axis) {
      for (int i = 0; i < n; ++i) buf[i] = axis == 0 ? mid[i].x : axis == 1 ? mid[i].y : mid[i].z;
      const float m = detail::Median(buf, n);
      (axis == 0 ? c.x : axis == 1 ? c.y : c.z) = m;
    }
    for (int i = 0; i < n; ++i) buf[i] = half[i];
    float radius = detail::Median(buf, n);
    V chord{};
    for (int i = 0; i < n; ++i) chord = chord + Normalize(right[i] - left[i], {1.0f, 0.0f, 0.0f});
    chord = Normalize(chord, {1.0f, 0.0f, 0.0f});
    V axis = PerpNormalize(DefaultAxis(p.tilt_deg), chord, DefaultAxis(p.tilt_deg));
    {  // The neutral hands' clock angle: the centre lies h tan(phi) below the chord midpoint, r = h / cos(phi).
      int k = 0;
      for (int i = 0; i < n; ++i)
        if (std::isfinite(phi[i])) scratch.buf2[k++] = phi[i];
      st.n_phi = k;
      if (k >= std::max(1, p.min_samples / 2)) {
        const float a = detail::Median(scratch.buf2, k);
        const V up = Cross(axis, PerpNormalize(chord, axis, {1.0f, 0.0f, 0.0f}));
        c = c - up * (radius * std::tan(a));
        radius = radius / std::cos(a);
        st.phi_deg = a / kDeg;
      }
    }
    bool plane = false;
    // VR bug 2 round 3: the neutral fit, kept when the plane guard refuses the plane below.
    const V c_neutral = c, axis_neutral = axis;
    const float radius_neutral = radius;
    // All rim points: neutral hands + both locks.
    V* pts = scratch.pts;
    int np = 0;
    for (int i = 0; i < n; ++i) {
      pts[np++] = left[i];
      pts[np++] = right[i];
    }
    if (nl[0] >= p.min_lock && nl[1] >= p.min_lock) {
      for (int side = 0; side < 2; ++side)
        for (int i = 0; i < nl[side]; ++i) {
          pts[np++] = lock_pts[side][0][i];
          pts[np++] = lock_pts[side][1][i];
        }
      bool* keep = scratch.keep;
      {  // Pre-trim against the neutral (median) wheel with loose bounds: a hand resting off the rim (radio, drive-by)
         // must not tilt the first plane.
        const Wheel w0 = MakeWheel(c, axis, chord, std::clamp(radius, p.r_min, p.r_max));
        int kept = 0;
        for (int i = 0; i < np; ++i) {
          keep[i] = std::fabs(Planar(w0, pts[i]) - w0.r) < p.pretrim_radial_m && std::fabs(Axial(w0, pts[i])) < p.pretrim_axial_m;
          kept += keep[i] ? 1 : 0;
        }
        if (p.pretrim_fallback && kept < 3 * p.min_lock)  // the neutral wheel is too far off to judge: let the plane
                                                          // passes trim instead
          for (int i = 0; i < np; ++i) keep[i] = true;
      }
      for (int pass = 0; pass < 3; ++pass) {
        V centroid{};
        int k = 0;
        for (int i = 0; i < np; ++i)
          if (keep[i]) centroid = centroid + pts[i], ++k;
        if (k < 3 * p.min_lock) break;
        centroid = centroid * (1.0f / float(k));
        double cov[3][3] = {};
        for (int i = 0; i < np; ++i) {
          if (!keep[i]) continue;
          const V d = pts[i] - centroid;
          const double dv[3] = {d.x, d.y, d.z};
          for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b) cov[a][b] += dv[a] * dv[b];
        }
        V nrm = detail::SmallestEigenvector(cov);
        if (Dot(nrm, {0.0f, -1.0f, 0.0f}) < 0.0f) nrm = nrm * -1.0f;  // towards the driver (vehicle backward)
        const V ex = PerpNormalize(chord, nrm, PerpNormalize({1.0f, 0.0f, 0.0f}, nrm, {0.0f, 0.0f, 1.0f}));
        const V ey = Cross(nrm, ex);
        float* xs = scratch.xs;
        float* ys = scratch.ys;
        int m = 0;
        for (int i = 0; i < np; ++i) {
          if (!keep[i]) continue;
          xs[m] = Dot(pts[i] - centroid, ex);
          ys[m] = Dot(pts[i] - centroid, ey);
          ++m;
        }
        float cx = 0, cy = 0, rr = 0;
        if (!detail::FitCircle2D(xs, ys, m, &cx, &cy, &rr) || rr > 0.45f || rr < 0.05f) break;
        c = centroid + ex * cx + ey * cy;
        radius = rr;
        axis = nrm;
        plane = true;
        // Trim points off the fitted circle for the second pass.
        for (int i = 0; i < np; ++i) {
          const V d = pts[i] - c;
          const float ax = Dot(d, nrm);
          const float pl = Length(d - nrm * ax);
          keep[i] = std::fabs(pl - rr) < p.trim_m && std::fabs(ax) < p.trim_m;
        }
      }
    }
    // VR bug 2 round 3 plane guard: a plane far off the neutral axis or tilted out of range is a PCA of a few lock-clip
    // clusters, not the wheel: refused, the neutral fit kept (and so never cached).
    if (plane && p.plane_guard) {
      float d = 0.0f, t = 0.0f;
      const int why = PlaneGuard(axis, axis_neutral, p, &d, &t);
      if (why != kPlaneOk) {
        st.plane_refused = why;
        st.refused_dot = d;
        st.refused_tilt_deg = t;
        st.refused_nrm = axis;
        c = c_neutral;
        axis = axis_neutral;
        radius = radius_neutral;
        plane = false;
      }
    }
    radius = std::clamp(radius, p.r_min, p.r_max);
    Wheel w = MakeWheel(c, axis, chord, radius);
    double se = 0;
    int used = 0;
    for (int i = 0; i < np; ++i) {
      const float ax = Axial(w, pts[i]);
      const float rad = Planar(w, pts[i]) - w.r;
      if (plane && !(std::fabs(rad) < p.trim_m && std::fabs(ax) < p.trim_m)) continue;
      se += double(ax) * ax + double(rad) * rad;
      ++used;
    }
    st.used = used;
    st.spread = used ? float(std::sqrt(se / used)) : 0.0f;
    st.plane = plane;
    st.tilt_deg = AxisTiltDeg(w.axis);
    if (stats) *stats = st;
    if (out) *out = w;
    return true;
  }
};

// Fallback 1 (design 2): seat-relative preset from the head bone latched in vehicle-local space.
//  kPresetSA: seat = head - 0.60 m up (SA head-bone rule, Driving.cpp:1260); centre = seat + 0.48 forward + 0.43 up, R 0.18
//    (SA kDefaults, Driving.cpp:99-104).
//  kPresetGT2: centre = head + 0.38 forward - 0.28 up, R 0.18 (GT2 vr_driving.h:13-24).
// Which one matches GTA IV's cabins is experiment W2 (debug.gta4.vr_drive_preset).
enum Preset : int { kPresetSA = 0, kPresetGT2 = 1 };
inline Wheel SeatPreset(V head_local, int preset, float tilt_deg = 22.0f) {
  const V c = preset == kPresetGT2 ? head_local + V{0.0f, 0.38f, -0.28f} : head_local + V{0.0f, 0.48f, 0.43f - 0.60f};
  return MakeWheel(c, DefaultAxis(tilt_deg), {1.0f, 0.0f, 0.0f}, 0.18f);
}

// ---- which wheel is used (no cache downgrade) -------------------------------------------------------------
// Rank: this ride's plane fit > the model's cached plane fit > this ride's neutral-only fit > the cached neutral-only fit
// > the seat preset. The cache (per model) is written with this ride's fit unless that would replace a plane entry with a
// neutral-only one. fit_mode (debug.gta4.vr_drive_fit): 0 auto, 1 seat preset only, 2 auto without READING the cache.
enum WheelSource : int { kSrcNone = 0, kSrcAnim, kSrcCache, kSrcSeat };
struct SourceChoice {
  int src = kSrcNone;
  bool write_cache = false;
};
inline SourceChoice ChooseWheelSource(int fit_mode, bool anim_ok, bool anim_plane, bool cache_ok, bool cache_plane,
                                      bool seat_ok) {
  SourceChoice c;
  if (fit_mode == 1) {
    c.src = seat_ok ? kSrcSeat : kSrcNone;
    return c;
  }
  c.write_cache = anim_ok && (anim_plane || !(cache_ok && cache_plane));
  const bool use_cache = fit_mode == 0 && cache_ok;
  if (anim_ok && anim_plane) c.src = kSrcAnim;
  else if (use_cache && cache_plane) c.src = kSrcCache;
  else if (anim_ok) c.src = kSrcAnim;
  else if (use_cache) c.src = kSrcCache;
  else if (seat_ok) c.src = kSrcSeat;
  return c;
}
// VR bug 2: the rank above as a number (the published source + its plane flag): anim plane 4 > cache plane 3 > anim
// neutral 2 > cache neutral 1 > seat preset 0; no wheel -1. RideWheel re-pins only to a strictly higher rank (a
// same-rank refit stays pinned).
inline int WheelSourceRank(int src, bool plane) {
  if (src == kSrcAnim) return plane ? 4 : 2;
  if (src == kSrcCache) return plane ? 3 : 1;
  if (src == kSrcSeat) return 0;
  return -1;
}

}  // namespace gta4_vr_drive
