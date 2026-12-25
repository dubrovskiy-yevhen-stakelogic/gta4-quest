// driving: how gta4_vr_drive.cpp feeds the GT2 steering (gta4_vr_drive_gt2.h, a verbatim copy of GT2 vr_driving) - the
// inputs GT2 itself gives DrivingController::Update, in GT2's frame, and the BAND query of the XR grip ownership. Pure
// (no guest memory, no Android): host-tested by quest/vr/tests/vr_drive_tests.cpp and vr_drive_gt2_oracle_tests.cpp.
//
// Frames. Ours: VEHICLE-LOCAL, x right, y forward, z up (metres). GT2's tracking frame: OpenXR, x right, y up, z back
// (towards the player), the player looks along -z (vr_rig.h). ToGt2 is the proper rotation (x, y, z) -> (x, z, -y); in it
// GT2's wheel angle atan2(y, x) is counter-clockwise as the driver sees it, and DrivingController::Update returns
// steering > 0 = RIGHT (vr_driving.cpp: "Wheel angle is counter-clockwise (left); the PS1 analogue axis is positive
// right"), the sign feed A wants (s > 0 = right: PadPrecomp, stick right -> +4208 < 0 = right turn).
//
// Wheel. GT2 sets an authored (the car model's own) wheel like this (tools/gt2game/game_window.h EffectiveDrivingSettings):
// cockpitWheelCenter = the hub, authoredWheel = true, cockpitWheelAxis = the wheel axis towards the player, wheelRadiusCm
// = lround(radius * 100). Our automatically fitted wheel (WheelFit / cache / seat preset, turned to face the eye with
// FacingEye: the axis MUST point at the driver, GT2's basis takes right = (axis.z, 0, -axis.x)) is that authored wheel.
// Hands: GT2 feeds the RAW controller grip-pose position against its wheel (game_window_xr.cpp UpdateDriving:
// tracking_.gripPose, recentred only), as VC (GetRawHandPosition) and SA (poses[hand].gripPos) do. Our wheel is fitted
// from the animated WRISTS, so with fit_point 2 (default) the raw grip is fed against that wheel moved onto the rim the
// grip pose holds (RimGripWheel: the hub shifted along the axis, the radius corrected, by the measured grip-vs-wrist
// offset of the hands at the rim, GripRimOffset). The circles are concentric, so this only places GT2's grab spheres /
// 6 cm spoke guard; the wheel angle is atan2 of the raw grip about the fitted hub, the quantity the mods measure.
// fit_point 0 / 1 (A/B): the GripToHand wrist / the middle finger base against the wheel fitted from that joint.
//
// Gate (Gt2Feed): GT2 resets only for its menu / the race end; our gate also drops for a control loss, a first-person
// dropout, a publish mismatch. A short drop while a hand holds freezes the controller (no Update, no override) and
// resumes it; a longer one (or VR DRIVE off / the sign watchdog / a vehicle change) is GT2's Reset, after which a grip
// still held needs a fresh squeeze (grip fed as 0 until the real grip drops to <= 0.30: GT2's own fresh-press rule, as
// its toggle mode applies it to a grip held across a menu).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "gta4_vr_drive_gt2.h"
#include "gta4_vr_drive_logic.h"

namespace gta4_vr_drive {

namespace gt2p = gta4_gt2::vr;  // the port (not ::gt2::vr, the original the oracle test compiles)

inline std::array<float, 3> ToGt2(V v) { return {v.x, v.z, -v.y}; }

struct Gt2Params {
  int sensitivity = 100;     // GT2 menu "Steering sensitivity" (50..200; GT2 default 100)
  int dead_zone_percent = 3; // GT2 menu "Steering dead zone" (0..10; GT2 default 3)
  bool toggle_grip = false;  // GT2 menu "Wheel grip: Hold / Toggle" (default Hold)
};
// From our props (debug.gta4.vr_drive_sens 50..200, vr_drive_deadzone 0..0.3 as a fraction, vr_drive_toggle_grip): GT2
// stores both as integers and clamps them itself (vr_driving.cpp Steering / responseSeconds).
inline Gt2Params Gt2ParamsFromProps(float sens, float deadzone, bool toggle) {
  Gt2Params p;
  p.sensitivity = int(std::lround(sens));
  p.dead_zone_percent = int(std::lround(deadzone * 100.0f));
  p.toggle_grip = toggle;
  return p;
}

// The settings GT2 passes for a virtual wheel (mode 1) on an authored cockpit wheel.
inline gt2p::DrivingSettings Gt2Settings(const Wheel& w, const Gt2Params& p) {
  gt2p::DrivingSettings s;
  s.mode = 1;
  s.sensitivity = p.sensitivity;
  s.deadZonePercent = p.dead_zone_percent;
  s.toggleGrip = p.toggle_grip;
  s.cockpitWheelCenter = ToGt2(w.c);
  s.authoredWheel = true;
  s.cockpitWheelAxis = ToGt2(w.axis);
  if (w.r > 0.0f) s.wheelRadiusCm = int(std::lround(w.r * 100.0f));
  return s;
}

// The controllers as GT2 reads them for the wheel (grip pose position, gripValid, grip analog); orientations, aim poses
// and triggers are only read by GT2's motion mode (2), which is not used here.
inline gt2p::TrackedControllers Gt2Tracking(const V hand[2], const bool valid[2], const float grip[2]) {
  gt2p::TrackedControllers t;
  for (int h = 0; h < 2; ++h) {
    t.gripValid[h] = valid[h];
    t.grip[h] = grip[h];
    if (valid[h]) {
      const std::array<float, 3> p = ToGt2(hand[h]);
      for (int k = 0; k < 3; ++k) t.gripPose[h].position[k] = p[k];
    }
  }
  return t;
}

// GT2's grab zone alone (the position half of its grab test, vr_driving.cpp `dx*dx+dy*dy+dz*dz <= .23f*.23f`): the hand
// within zone_m of its rim point (left: centre - radius, right: centre + radius along the wheel basis' right). Also the
// band-enter haptic tick's zone with the GT2 solver (gta4_vr_drive_gt2_hands.h).
constexpr float kGt2GrabZone = .23f;
// The squared distance GT2's grab test compares (VR bug 2 round 3: also the log's zone distance).
inline float Gt2GrabZoneDist2(const gt2p::DrivingSettings& s, const gt2p::TrackedControllers& t, int h) {
  const auto center = gt2p::DrivingWheelCenter(s);
  float p[3];
  for (int k = 0; k < 3; ++k) p[k] = t.gripPose[h].position[k];
  if (s.authoredWheel) {
    const auto basis = gt2p::DrivingWheelBasis(s);
    for (int k = 0; k < 3; ++k) {
      p[k] = center[k];
      for (int j = 0; j < 3; ++j) p[k] += (t.gripPose[h].position[j] - center[j]) * basis[k][j];
    }
  }
  const float radius = s.wheelRadiusCm * .01f;
  const float dx = p[0] - center[0] - (h == 0 ? -radius : radius), dy = p[1] - center[1], dz = p[2] - center[2];
  return dx * dx + dy * dy + dz * dz;
}
inline bool Gt2InGrabZone(const gt2p::DrivingSettings& s, const gt2p::TrackedControllers& t, int h,
                          float zone_m = kGt2GrabZone) {
  return Gt2GrabZoneDist2(s, t, h) <= zone_m * zone_m;
}
// VR bug 2 round 3: GT2's wheel right (DrivingWheelBasis row 0, which GT2 derives from the axis alone) back in our
// vehicle-local frame (ToGt2 inverse: (x, y, z) -> (x, -z, y)). Mirrored = it does not point to the vehicle's +x: the
// left hand's rim point (centre - radius * right) lies on the driver's right (the flip=1 case).
inline V Gt2RightLocal(const Wheel& w) {
  const auto b = gt2p::DrivingWheelBasis(Gt2Settings(w, Gt2Params{}));
  return {b[0][0], -b[0][2], b[0][1]};
}
inline bool Gt2Mirrored(const Wheel& w) { return !(Gt2RightLocal(w).x > 0.0f); }
// BAND for the XR grip ownership (quest_drive_grip.h GripOwner): would a squeeze starting now grab this hand? GT2's grab
// condition (vr_driving.cpp: gripValid, a fresh press = !gripDown_, not held, within 0.23 m of the hand's rim point
// centre -+ radius in the wheel basis), evaluated after this frame's Update. It only decides who owns the grip's LB / RB;
// the grab itself is GT2's.
inline bool Gt2CanGrab(const gt2p::DrivingController& c, const gt2p::DrivingSettings& s, const gt2p::TrackedControllers& t,
                       int h) {
  if (s.mode != 1 || !t.gripValid[h] || c.Grabbed(h) || c.GripDown(h)) return false;
  return Gt2InGrabZone(s, t, h);
}

// GT2's wheel angle (counter-clockwise) as our clockwise theta (log / IK seams: theta > 0 = right).
inline float Gt2ThetaCw(const gt2p::DrivingController& c) { return -c.Angle(); }

// ---- C1: a grab starts from the car's current steering -----------
// GT2 has no stick: its idle wheel is 0 and a grab measures from there. In GTA IV the stick steers until the grab, so
// GT2's grab jumped the steering to 0 ("the car blocks"). The glue seeds GT2's idle angle (DrivingController::SeedIdle)
// with the angle whose GT2 output is the game's current steering: +4208 > 0 = left, GT2's output > 0 = right, so the
// output wanted is -steer; the angle is the exact inverse of GT2's Steering() (dead zone + curve, its own clamps) =
// the SyncTheta in GT2's counter-clockwise sign. Feed A then asks the game for the steering it already has.
inline float Gt2SeedAngle(float steer_4208, const gt2p::DrivingSettings& s) {
  OutputParams p;
  p.range = gt2p::DrivingController::maxWheelAngle;
  p.deadzone = float(std::clamp(s.deadZonePercent, 0, 10)) * .01f;
  p.sens = float(std::clamp(s.sensitivity, 50, 200));
  return -SyncTheta(std::clamp(steer_4208, -1.0f, 1.0f), p);
}
// GT2's smoothed output (sens < 100) starts from the same value, not from 0.
inline float Gt2SeedSteering(float steer_4208) { return -std::clamp(steer_4208, -1.0f, 1.0f); }

// ---- GT2 behind our gate ---------------------------------------------------------------------------------
enum Gt2StepResult : int { kGt2Ran = 0, kGt2Frozen = 1, kGt2Closed = 2 };
struct Gt2Feed {
  bool rearm[2] = {true, true};  // fresh squeeze needed: the grip is fed as 0 until the real grip is <= 0.30
  bool frozen = false;
  float closed_s = 0.0f;         // seconds the gate has been closed during this freeze
  uint32_t freezes = 0, resumes = 0, resets = 0;  // log: freezes started / resumed / ended by a Reset while held
  // GT2's Reset (vehicle / solver change) + the fresh-squeeze rule.
  void Reset(gt2p::DrivingController& c) {
    c.Reset();
    rearm[0] = rearm[1] = true;
    frozen = false;
    closed_s = 0.0f;
  }
  // Before Step, on this frame's tracking (also what BAND reads): the fresh-squeeze mask.
  void Mask(gt2p::TrackedControllers* t) {
    for (int h = 0; h < 2; ++h) {
      if (t->grip[h] <= .30f) rearm[h] = false;
      if (rearm[h]) t->grip[h] = 0.0f;
    }
  }
  // open: our gate; hard: drop now whatever the hold (VR DRIVE off, sign watchdog); hold_s: the longest freeze (0 = none,
  // every closed frame is GT2's Reset). *out = GT2's output when it ran, else 0 (no override while the gate is closed).
  int Step(gt2p::DrivingController& c, const gt2p::TrackedControllers& t, const gt2p::DrivingSettings& s, bool open,
           bool hard, float dt, float hold_s, float* out) {
    *out = 0.0f;
    if (open && !hard) {
      if (frozen) ++resumes;
      frozen = false;
      closed_s = 0.0f;
      *out = c.Update(t, s, true, dt);
      return kGt2Ran;
    }
    const bool held = c.Grabbed(0) || c.Grabbed(1);
    if (!hard && held && hold_s > 0.0f && closed_s + std::max(dt, 0.0f) <= hold_s) {
      if (!frozen) ++freezes;
      frozen = true;
      closed_s += std::max(dt, 0.0f);
      return kGt2Frozen;
    }
    if (held) ++resets;
    c.Update(t, s, false, dt);  // GT2's own inactive path: Reset(), 0
    rearm[0] = rearm[1] = true;
    frozen = false;
    closed_s = 0.0f;
    return kGt2Closed;
  }
};

// ---- the raw grip against the rim ------------------------------------------------------------------------
// Grip-vs-wrist offset of the hands at the rim, in the wheel's terms: radial = planar(grip) - planar(wrist), axial =
// axial(grip) - axial(wrist). Measured only while no hand holds (the wheel in use is latched during a hold), from tracked
// hands whose wrist is in the rim band of the wrist wheel; exponential mean.
struct GripRimOffset {
  float radial = 0.0f, axial = 0.0f;
  uint32_t n = 0;
  void Add(float d_radial, float d_axial, float alpha = 0.10f) {
    if (!std::isfinite(d_radial) || !std::isfinite(d_axial)) return;
    const float a = n == 0 ? 1.0f : alpha;
    radial += (d_radial - radial) * a;
    axial += (d_axial - axial) * a;
    ++n;
  }
};
// The wrist wheel moved onto the rim the grip pose holds: hub along the axis, radius corrected (kept 0.08..0.30 m).
inline Wheel RimGripWheel(const Wheel& w, const GripRimOffset& o) {
  Wheel g = w;
  if (o.n == 0) return g;
  g.c = w.c + w.axis * std::clamp(o.axial, -0.15f, 0.15f);
  g.r = std::clamp(w.r + std::clamp(o.radial, -0.15f, 0.15f), 0.08f, 0.30f);
  return g;
}

// ---- VR bug 2: "after the first drive and release, taking the wheel again is almost
// impossible - the hands grab in the air" ------------------------------------------------------------------------------
// F2a RideWheel: the wheel the FIRST grab of this vehicle used stays the ride's wheel. Before, every frame without a hand
// on the wheel re-latched st.latched / st.use from the 500 ms fit publish (WheelFit upgrades a neutral fit to a plane fit
// once both lock sides have 12 frames, i.e. only AFTER driving into lock: the first grab used the parked fit, the re-grab
// another one) and kept feeding the grip-vs-wrist EMA from the release motion (RimGripWheel moves the hub up to 15 cm
// along the axis and the radius up to 15 cm). None of the other VR ports refits mid-ride: GT2 uses its authored wheel,
// VC / SA a seat preset. Reset on a vehicle change / VR DRIVE off / solver switch. debug.gta4.vr_drive_ride_pin 0 = the
// old re-latch.
//
// A first grab made before the anim fit was ready pinned a low-rank wheel (the SEAT preset / an anim neutral fit) for
// the whole ride. Now, while no hand holds, a strictly higher source rank (WheelSourceRank: seat 0 < cache neutral 1 <
// anim neutral 2 < cache plane 3 < anim plane 4) re-pins the fresh wheel (the next grab uses it); a same-rank refit
// (the fit moving within its rank, the EMA) stays pinned. debug.gta4.vr_drive_ride_upgrade 0 = the strict pin of round
// 1.
//
// Seen in a recorded ride: the plane upgrade re-pinned a garbage plane fit (rank 4) FLIPPED by FacingEye, i.e.
// GT2-mirrored, at the first free frame, for the whole ride. guard (default on, debug.gta4.vr_drive_pin_guard 0 = off):
// a mirrored wheel (Gt2Mirrored) is never pinned, never re-pinned and never handed out fresh (the last wheel stays),
// and a re-pin never changes the flip of the pinned wheel.
enum RideRefuse : int { kRideOk = 0, kRideMirrored, kRideFlipChanged, kRideRefuseCount };
inline constexpr const char* kRideRefuseNames[kRideRefuseCount] = {"ok", "mirrored", "flip changed"};
struct RideWheel {
  bool pinned = false;
  Wheel latched, use;
  bool flipped = false;
  int rank = -1;        // the pinned wheel's source rank
  int fresh_rank = -1;  // the rank of the last fresh latch handed out (what a grab now pins)
  uint32_t pins = 0;   // log: rides pinned
  uint32_t kept = 0;   // log: frames a re-latch from the publish was skipped (pinned, no hand on the wheel)
  uint32_t upgrades = 0;  // log: re-pins to a higher source rank (F1)
  bool guard = true;      // round 3 (set by the glue every frame)
  uint32_t refused = 0;   // log: refusal EVENTS (a refusal repeated every free frame counts once)
  int last_refuse = kRideOk;
  int refusing = kRideOk;  // the refusal in progress (kRideOk: none); a new event = a refusal after an accept / another reason
  void Reset() {
    pinned = false;
    latched = use = Wheel{};
    flipped = false;
    rank = fresh_rank = -1;
    refusing = kRideOk;
  }
  // the guard's verdict of this call; refused counts the transitions into a refusal (or to another reason).
  void Note(int why) {
    if (why != kRideOk && why != refusing) {
      ++refused;
      last_refuse = why;
    }
    refusing = why;
  }
  // Round 3: why the guard refuses this wheel (kRideOk = accepted). flip_ref: the flip it must keep (< 0: any).
  int Refuse(const Wheel& l, const Wheel& u, bool f, int flip_ref) const {
    if (!guard) return kRideOk;
    if (Gt2Mirrored(l) || Gt2Mirrored(u)) return kRideMirrored;
    if (flip_ref >= 0 && f != (flip_ref != 0)) return kRideFlipChanged;
    return kRideOk;
  }
  // The frame of a grab: the first grab of the ride pins the wheel it used (an invalid wheel is never pinned).
  void OnGrab(const Wheel& l, const Wheel& u, bool f) {
    if (pinned || !l.valid || !u.valid) return;
    if (const int why = Refuse(l, u, f, -1)) {
      Note(why);
      return;
    }
    Note(kRideOk);
    pinned = true;
    latched = l;
    use = u;
    flipped = f;
    rank = fresh_rank;
    ++pins;
  }
  // No hand on the wheel: the wheels to feed this frame. pin false or not pinned yet = the fresh latch (the old rule).
  // upgrade (F1): pinned and the fresh wheel's rank is strictly higher = re-pin it. Returns true on such a re-pin.
  bool Latch(bool pin, bool upgrade, const Wheel& fresh_latched, const Wheel& fresh_use, bool fresh_flipped, int fresh_src_rank,
             Wheel* out_latched, Wheel* out_use, bool* out_flipped) {
    if (pin && pinned) {
      if (upgrade && fresh_src_rank > rank && fresh_latched.valid && fresh_use.valid) {
        const int why = Refuse(fresh_latched, fresh_use, fresh_flipped, flipped ? 1 : 0);
        Note(why);  // round 3: a mirrored / flip-changed upgrade is refused: stay pinned
        if (why == kRideOk) {
          latched = fresh_latched;
          use = fresh_use;
          flipped = fresh_flipped;
          rank = fresh_rank = fresh_src_rank;
          ++upgrades;
          *out_latched = latched;
          *out_use = use;
          *out_flipped = flipped;
          return true;
        }
      } else {
        Note(kRideOk);  // no upgrade to judge: a refusal in progress ends
      }
      *out_latched = latched;
      *out_use = use;
      *out_flipped = flipped;
      ++kept;
      return false;
    }
    if (const int why = Refuse(fresh_latched, fresh_use, fresh_flipped, -1)) {
      Note(why);  // round 3: a mirrored fresh wheel is never handed out (the outputs keep the last wheel)
      return false;
    }
    Note(kRideOk);
    fresh_rank = fresh_src_rank;
    *out_latched = fresh_latched;
    *out_use = fresh_use;
    *out_flipped = fresh_flipped;
    return false;
  }
  // The grip-vs-wrist EMA (st.rim_off) samples only while the ride's wheel is not pinned.
  bool SampleRimOffset(bool pin) const { return !(pin && pinned); }
};
// nit 4: a new ride (vehicle change, VR DRIVE off, solver switch) also drops the wheels the glue feeds (latched / use /
// flipped = st.latched / st.use / st.flipped). Latch leaves its outputs untouched when it refuses a fresh wheel while
// not pinned, so before this a mirrored first wheel of the next vehicle kept the previous vehicle's wheel. With them
// invalid the glue keeps the wheel gate shut (bit 128) until a fresh wheel is accepted.
inline void NewRide(RideWheel& r, Wheel* latched, Wheel* use, bool* flipped) {
  r.Reset();
  *latched = *use = Wheel{};
  *flipped = false;
}

// F2b SignWatchRearm: the feed A sign watchdog per HOLD, not per session. SignWatch latched `bad` until VR DRIVE was
// switched off and on (not even a vehicle change reset it); while bad the gate bit 256 reset GT2 every frame (`hard`):
// no grab ever again, the free hands kept following the controllers and closed in the air (false trips on reverse / in
// the air / against a wall were never checked, doc open item 12). Now a trip drops the override and resets GT2 as
// before, and both grips open (<= 0.30, GT2's release threshold) re-arm the watchdog: the next fresh squeeze grabs.
// debug.gta4.vr_drive_sign_rearm 0 = the old latch.
constexpr float kSignRearmGrip = 0.30f;
inline bool SignWatchRearm(SignWatch& w, bool rearm_on, float grip_l, float grip_r, uint32_t* rearms) {
  if (!w.bad || !rearm_on) return false;
  if (!(grip_l <= kSignRearmGrip) || !(grip_r <= kSignRearmGrip)) return false;
  const uint32_t oks = w.oks, inverted = w.inverted;
  w = SignWatch{};
  w.oks = oks;
  w.inverted = inverted;
  if (rearms) ++*rearms;
  return true;
}

// VR bug 2 unattended check (debug.gta4.vr_drive_test <run id>; nobody in the headset): the controllers replaced by a
// script against the wheel latched at the run's start (w0 = where a person's hands would go: the visible wheel does not
// move). Rest 0.3 m towards the seat, grips open -> onto the rims (9 / 3 o'clock) -> both grips closed, one full turn to
// both locks (+-85 deg, the fit's lock frames) -> open, 0.3 m back -> onto the rims again, grips open -> both grips closed
// (the re-grab that used to fail) -> done. Pure (vehicle-local positions, grips, phase).
enum DriveTestPhase : int {
  kDtRest = 0, kDtApproach, kDtHold1, kDtRelease, kDtReturn, kDtHold2, kDtDone
};
constexpr float kDtT[kDtDone] = {0.0f, 1.0f, 1.5f, 4.5f, 6.5f, 7.0f};  // phase starts (s); kDtDone at 9.0 s
constexpr float kDtEnd = 9.0f, kDtAway = 0.30f, kDtLockDeg = 85.0f, kDtHold2Deg = 20.0f;
struct DriveTestHands {
  V pos[2];
  float grip[2] = {0.0f, 0.0f};
  int phase = kDtRest;
};
// w_re: the wheel the return / re-grab phases go to (a person grabs the visible wheel: after a source-rank re-pin that
// is the upgraded wheel); the 2-argument form = w0 throughout.
inline DriveTestHands DriveTestScript(float t, const Wheel& w0, const Wheel& w_re) {
  DriveTestHands o;
  int ph = kDtDone;
  if (!(t >= kDtEnd))
    for (int k = kDtDone - 1; k >= 0; --k)
      if (t >= kDtT[k]) {
        ph = k;
        break;
      }
  if (!(t >= 0.0f)) ph = kDtRest;
  o.phase = ph;
  constexpr float kPi = 3.14159265f, kDegR = kPi / 180.0f;
  const auto lerp = [](V a, V b, float u) { return a + (b - a) * std::clamp(u, 0.0f, 1.0f); };
  for (int h = 0; h < 2; ++h) {
    const float grab_cw = h == 1 ? 0.0f : kPi;  // right hand 3 o'clock, left 9 o'clock
    const V rim0 = RimPoint(w0, grab_cw, 0.0f);
    const V away = rim0 + w0.axis * kDtAway;  // the axis points from the hub towards the driver
    switch (ph) {
      case kDtRest: o.pos[h] = away; break;
      case kDtApproach: o.pos[h] = lerp(away, rim0, (t - kDtT[kDtApproach]) / 0.5f); break;
      case kDtHold1: {
        const float u = (t - kDtT[kDtHold1]) / (kDtT[kDtRelease] - kDtT[kDtHold1]);
        o.pos[h] = RimPoint(w0, grab_cw, kDtLockDeg * kDegR * std::sin(2.0f * kPi * u));
        o.grip[h] = 1.0f;
        break;
      }
      case kDtRelease: o.pos[h] = lerp(rim0, away, (t - kDtT[kDtRelease]) / 0.5f); break;
      case kDtReturn: o.pos[h] = lerp(away, RimPoint(w_re, grab_cw, 0.0f), (t - kDtT[kDtReturn]) / 0.5f); break;
      case kDtHold2: {
        const float u = (t - kDtT[kDtHold2]) / (kDtEnd - kDtT[kDtHold2]);
        o.pos[h] = RimPoint(w_re, grab_cw, kDtHold2Deg * kDegR * std::sin(2.0f * kPi * u));
        o.grip[h] = 1.0f;
        break;
      }
      default: o.pos[h] = away; break;
    }
  }
  return o;
}
inline DriveTestHands DriveTestScript(float t, const Wheel& w0) { return DriveTestScript(t, w0, w0); }
// The run's verdict: both hands grabbed in hold 1 AND in hold 2 = PASS (the re-grab works).
struct DriveTestTally {
  bool grabbed1[2] = {false, false}, grabbed2[2] = {false, false};
  float moved_cm = 0.0f, dr_cm = 0.0f;  // st.use at the start of hold 2 vs w0
  bool upgraded = false;                 // a source-rank re-pin before the return (re-grab at the upgraded wheel)
  bool Pass() const { return grabbed1[0] && grabbed1[1] && grabbed2[0] && grabbed2[1]; }
};

}  // namespace gta4_vr_drive
