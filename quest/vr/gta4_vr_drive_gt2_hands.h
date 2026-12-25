// Free VR hands in the car with the GT2 steering (debug.gta4.vr_drive_solver 0, default):
// how gta4_vr_drive.cpp drives the free hands (gta4_vr_drive_hands_logic.h, the arm IK in gta4_vr_ik.cpp) from GT2's
// DrivingController (gta4_vr_drive_gt2.h, verbatim; fed through gta4_vr_drive_gt2_map.h) instead of the grab latch +
// CarWheelSolver. Pure (no guest memory, no Android): host-tested by quest/vr/tests/vr_drive_gt2_hands_tests.cpp.
//
//  - Which hand holds the rim: GT2's Grabbed(h) (its grab rule: grip >= 0.65 after <= 0.30, within 0.23 m of the hand's
//    9 / 3 o'clock rim point, Gt2CanGrab).
//  - The held hand's clock angle on the rim (FreeHandsIk::rim_cw, the arm IK's grab angle / RimFollow's grab_cw):
//    Gt2HandRim = the hand's grab reference + GT2's wheel angle (Angle(), as our clockwise theta: Gt2ThetaCw). GT2's own
//    per-hand reference (reference_) is private and the port stays verbatim, so it is mirrored here with GT2's rule: set
//    at the grab to (the hand's angle - the wheel angle), re-based every frame the spoke is usable (GT2 re-bases it with
//    two hands every frame, on a reseat and at the lock; with one hand and no reseat / lock it is constant and ref + angle
//    already equals the hand's angle). So ref + Angle() is the hand's own clock angle while its spoke is >= 6 cm (GT2's
//    `usable`), and a hand near the hub keeps its last reference turned by Angle(). While GT2 is frozen behind our gate
//    (Gt2Feed kGt2Frozen) the reference and Angle() are kept: the hand stays on the rim.
//  - The band-enter haptic tick and the BAND flag (grip ownership) use GT2's grab zone (Gt2InGrabZone 0.23 m; BAND =
//    Gt2CanGrab), not the widened band (that one stays the solver's, debug.gta4.vr_drive_solver 1). The tick's exit
//    zone is 2 cm wider (Gt2TickExitZone), as the band tick's.
#pragma once

#include <cmath>

#include "gta4_vr_drive_gt2_map.h"
#include "gta4_vr_drive_hands_logic.h"

namespace gta4_vr_drive {

// WHEEL-HANDS: what GT2 DRAWS for a held hand (vr_driving_visuals.cpp:69-72, :132-134): the 9 / 3 o'clock socket turned
// by its Angle(), one angle for both hands (RimSocketCw, the arm IK's default with debug.gta4.vr_drive_rim_socket 0).
// Gt2HandRim below is the hand's OWN clock angle (GT2's reference_ + Angle(), used inside GT2 only): kept for
// rim_socket 1 and as the player-hand side of the sockdev log metric.
inline float Gt2SocketCw(const gt2p::DrivingController& c, int h) { return RimSocketCw(h, Gt2ThetaCw(c)); }

// The tick's exit zone around GT2's 0.23 m grab sphere (TickExitBand's 2 cm, no chatter at the edge).
inline float Gt2TickExitZone() { return kGt2GrabZone + 0.02f; }

// The held hand's clock angle on the rim with the GT2 solver (see the header comment). w: the wheel GT2 is fed against
// (st.use: concentric with the latched wheel, so the clock angle is the same on both); hand: vehicle-local (the point fed
// to GT2); theta_cw: Gt2ThetaCw after this frame's Update; ran: GT2 ran this frame (false = frozen behind the gate).
struct Gt2HandRim {
  bool ok = false;
  float ref = 0.0f;  // clockwise grab reference at wheel angle 0 (GT2's reference_, in our clock convention)
  void Reset() { ok = false; }
  bool Step(bool held, bool ran, const Wheel& w, bool tracking, V hand, float theta_cw, float* cw,
            float min_spoke = 0.06f) {
    if (!held) {
      ok = false;
      return false;
    }
    if (ran && tracking) {
      const V d = hand - w.c;
      const V pl = d - w.axis * Dot(d, w.axis);
      if (Length(pl) >= min_spoke) {
        ref = WrapPi(CwAngle(w, pl) - theta_cw);
        ok = true;
      }
    }
    if (!ok) return false;
    *cw = WrapPi(ref + theta_cw);
    return true;
  }
};

// What gta4_vr_drive.cpp does per hand with the GT2 solver after this frame's Gt2Feed::Step (ran = kGt2Ran) and before
// the arm IK publish: BAND for the XR grip ownership (Gt2CanGrab, never while a fresh squeeze is still owed), the
// band-enter tick in GT2's grab zone (pulse[h] = fire the 0.20 / 12 ms haptic; ticks only while GT2 runs, as the
// earlier path ticks only with the gate open), and the held hand's rim angle (Gt2HandRim; rim_ok false once GT2 lets
// go).
// use: the wheel GT2 is fed against; local / valid: the points fed to GT2 (vehicle-local) and their tracking.
inline void Gt2HandsStep(const gt2p::DrivingController& c, const Gt2Feed& feed, const gt2p::DrivingSettings& s,
                         const gt2p::TrackedControllers& t, bool ran, bool tick_on, const Wheel& use, const V local[2],
                         const bool valid[2], BandTick tick[2], Gt2HandRim rim[2], bool band[2], bool rim_ok[2],
                         float rim_cw[2], bool pulse[2]) {
  const float theta = Gt2ThetaCw(c);
  for (int h = 0; h < 2; ++h) {
    const bool held = c.Grabbed(h);
    band[h] = ran && !feed.rearm[h] && Gt2CanGrab(c, s, t, h);
    pulse[h] = false;
    if (!tick_on)
      tick[h].Reset();
    else if (ran)
      pulse[h] = tick[h].Update(valid[h], valid[h] && Gt2InGrabZone(s, t, h),
                                valid[h] && Gt2InGrabZone(s, t, h, Gt2TickExitZone()), held);
    float cw = 0.0f;
    if (!held) {
      rim[h].Reset();
      rim_ok[h] = false;
    } else if (rim[h].Step(true, ran, use, valid[h], local[h], theta, &cw)) {
      rim_cw[h] = cw;
      rim_ok[h] = true;
    }
  }
}

}  // namespace gta4_vr_drive
