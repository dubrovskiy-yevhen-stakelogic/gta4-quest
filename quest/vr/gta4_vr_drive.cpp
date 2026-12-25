// Driving, phases P0 + P1: grab the car's steering wheel with the Touch grips and turn it.
//
//  - Wheel fit, no calibration (Gta4VrDriveSkeleton, sub_828D5060 post-hook BEFORE the arm IK): the game's driving clips
//    keep the animated hands (bones 1219 / 1232) on the wheel; steady frames are sampled in vehicle-local space and fitted
//    (gta4_vr_drive_logic.h WheelFit), cached per model in memory. Until the fit is ready: the cached fit of the model,
//    else the seat-relative preset from the head bone latched in the vehicle's frame.
//  - Steering (Gta4VrDriveCamera, camera hook sub_8223C288, every frame, hands converted to vehicle-local space with the
//    same frame's anchor): the GT2 steering (gta4_vr_drive_gt2.h, a verbatim copy of GT2 vr_driving's
//    DrivingController: grab / release, one- and two-hand angle, slip, guards, dead zone, sensitivity curve, smoothing;
//    fed through gta4_vr_drive_gt2_map.h) by default, or the grab latch + wheel angle solver
//    (debug.gta4.vr_drive_solver 1, for A/B); feed A only: quest_xr::SetDriveOverride replaces the pad's left stick X
//    with the precompensated wheel output while a hand holds the rim, and masks that grip's LB / RB. With no hand on
//    the rim nothing is overridden: the stick steers exactly as before. Throttle RT / brake LT are untouched.
//  - GAME wheel mode only: no geometry of our own. no IK change (the game's own arms keep the wheel and follow +4208
//    through steer_l / steer_r); (below): free hands + rim grab in the arm IK unless vr_drive_free_hands 0.
//  - P0 discovery log GTA4Wheel (debug.gta4.vr_drive_log): the steering fields (W3 / W5 / W8) and the fit stats (W2).
//  - both sides of the fit measure the WRIST (the controller grip pose is converted with GripToHand, as the arm IK
//    does); the neutral fit uses the hands' clock angle from the rim tangents (index - little finger base); the model
//    cache is never downgraded (ChooseWheelSource); a held hand far off the rim for 0.1 s is released (leave rule); the
//    BAND flag is only set when the latch could grab (a handbrake squeeze near the rim stays LB); A is the handbrake
//    while a hand holds the wheel; a feed A sign watchdog drops the override if +4208 answers inverted.
// the grab band is widened to 0.14 / 0.16 m (GrabBand), a hand entering it gets a haptic tick (0.20, 12 ms, once per
// entry: BandTick), and every camera frame the state the arm IK needs is published (FreeHandsIk: the controller poses
// and the latched wheel in the vehicle's frame, per hand held / grab clock angle ref + theta / grip): gta4_vr_ik.cpp
// then moves the arms with the controllers (free hands) and puts a holding hand on the rim. The game's animated arms
// stay with VR DRIVE OFF, VR HANDS OFF or debug.gta4.vr_drive_free_hands 0. With the GT2 solver (default) the held
// hand, its grab angle, the tick zone and BAND are GT2's (gta4_vr_drive_gt2_hands.h); the widened band belongs to the
// solver (vr_drive_solver 1).
// Later phases have seams here: feed B (a post-hook of sub_82643870 writing gta4_vr_drive::FeedB4208 / FeedB4216), horn,
// bikes (g_vehicle_kind), the VIRTUAL wheel.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include <android/log.h>
#include <sys/system_properties.h>

#include "gta4_init.h"
#include "gta4_vr_car_phone.h"
#include "gta4_vr_bike.h"
#include "gta4_vr_drive_gt2_hands.h"
#include "gta4_vr_drive_gt2_map.h"
#include "gta4_vr_drive_hands_logic.h"
#include "gta4_vr_drive_logic.h"
#include "gta4_vr_player.h"
#include "quest_drive_grip.h"
#include "quest_head.h"
#include "quest_hud.h"
#include "quest_menu.h"

namespace {

using namespace gta4_vr_drive;
using Clock = std::chrono::steady_clock;

uint32_t LoadU32(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}
float LoadF32(const uint8_t* base, uint32_t address) {
  const uint32_t bits = LoadU32(base, address);
  float value;
  std::memcpy(&value, &bits, 4);
  return value;
}
bool GuestPointer(uint32_t p) { return p >= 0x10000u && p < 0xF0000000u; }

// ---- settings (read every 500 ms, shared by the skeleton and camera threads) -------------------------------------------
//   debug.gta4.vr_drive          1 WHEEL (default; menu WORLD AND HUD > VR DRIVE, the prop wins when set) | 0 OFF
//   debug.gta4.vr_drive_solver   0 the GT2 steering (default, gta4_vr_drive_gt2.h) | 1 the solver
//                                (GrabLatch + CarWheelSolver + ShapeSteer / Smoother + SyncTheta), for A/B
//   debug.gta4.vr_drive_range_deg wheel rotation for full lock (80; 30..450; solver only: GT2's lock is its fixed
//                                maxWheelAngle 80 deg)
//   debug.gta4.vr_drive_deadzone   output dead zone with rescale (0.03; 0..0.3; GT2: deadZonePercent = lround(x * 100))
//   debug.gta4.vr_drive_sens       GT2 curve / smoothing (100; 50..200; GT2: sensitivity = lround(x))
//   debug.gta4.vr_drive_toggle_grip 0 hold (default) | 1 toggle
//   debug.gta4.vr_drive_fit      0 auto (default: anim fit, else the model's cached fit, else the seat preset)
//                                | 1 seat preset only | 2 auto without the cache (force refit)
//   debug.gta4.vr_drive_preset   0 SA (default) | 1 GT2 seat preset (experiment W2)
//   debug.gta4.vr_drive_fit_point 2 the RAW controller grip pose (default, as GT2 / VC / SA feed their wheel) against the
//                                wrist-fitted wheel moved onto the grip's rim (gta4_vr_drive_gt2_map.h RimGripWheel)
//                                | 0 hand bone (the GripToHand wrist against the wrist fit) | 1 middle finger base (closer
//                                to the rim; W2): the controller side uses wrist + knuckles * the animated wrist-knuckle length
//   debug.gta4.vr_drive_gate_hold  seconds a closed gate freezes a held GT2 wheel before GT2's Reset (0.5; 0..2; 0 = Reset
//                                on every closed frame); after a Reset a grip still held needs a fresh squeeze
//   debug.gta4.vr_drive_log      1 GTA4Wheel once a second (default) | 2 also GTA4WheelF every camera frame (W3) | 0 off
//   debug.gta4.vr_drive_hb       2 A = RB while a hand holds the wheel (default: RB is GTA IV's in-car handbrake, LB is
//                                drive-by FIRE - upstream context_touch_layout.cpp vehicle layout and its test; was 1 =
//                                LB from a wrong CONTROLS.md row) | 1 A = LB | 0 A unchanged
//   debug.gta4.vr_drive_leave    1 release a held hand 0.1 s outside the wide band (default) | 0 off (solver only:
//                                GT2 releases on the grip / tracking alone)
//   debug.gta4.vr_drive_sign_check 1 feed A sign watchdog (default) | 0 off
//   debug.gta4.vr_drive_sign_rearm 1 (default, VR bug 2) a watchdog trip lasts until both grips open | 0 latched until VR
//                                DRIVE is switched off and on (the old rule: no grab for the rest of the session)
//   debug.gta4.vr_drive_test      <run id> (VR bug 2 unattended check, GT2 solver, seated driver): the controllers replaced
//                                by DriveTestScript for 9 s (grab, both locks, release, back, re-grab); one GTA4Wheel
//                                "VR bug 2 drive test" verdict line per new id
//   debug.gta4.vr_drive_ride_pin  1 (default, VR bug 2) the first grab's wheel stays the ride's wheel (no re-latch from
//                                the fit publish, no grip-vs-wrist sampling after it) | 0 re-latched on every free frame
//   debug.gta4.vr_drive_ride_upgrade 1 (default, VR bug 2) while no hand holds, a strictly higher fit source rank (seat
//                                < cache neutral < anim neutral < cache plane < anim plane) re-pins the ride's wheel; a
//                                same-rank refit stays pinned | 0 the strict pin (the first grab's wheel for the ride)
// VR bug 2 round 3 (a garbage lock-clip plane fit, flipped by the eye, GT2-mirrored and pinned for the ride):
//   debug.gta4.vr_drive_plane_guard 1 (default) WheelFit refuses a plane fit > 30 deg off the neutral axis or with a tilt
//                                outside -15..45 deg (the neutral fit is kept, so never cached); a cached plane failing the
//                                same test is dropped on load | 0 off (any plane)
//   debug.gta4.vr_drive_axis_vehicle 1 (default) the wheel axis oriented by the vehicle frame (towards the driver = -y,
//                                FacingDriver) | 0 by the eye (FacingEye, flips with head motion on a near-horizontal normal)
//   debug.gta4.vr_drive_pin_guard 1 (default) the ride's wheel is never pinned / re-pinned / latched GT2-mirrored and a
//                                re-pin never changes its flip (RideWheel::Refuse) | 0 off
//   debug.gta4.vr_grip           the arm IK's grip -> wrist convention (gta4_vr_ik.cpp, default 1): the same one here
// free hands in the car:
//   debug.gta4.vr_drive_free_hands 1 (default) the arms follow the controllers in the car, a holding hand on the rim
//                                | 0 the game's animated arms on the wheel (look)
//   debug.gta4.vr_drive_band_r_cm / _band_a_cm  grab band half widths (14 / 16; the earlier port / earlier: 10 / 12)
//   debug.gta4.vr_drive_tick     1 (default) haptic tick 0.20 / 12 ms when a hand enters the grab band | 0 off
//   debug.gta4.vr_drive_rim_pose 3 (default) the literal SA / GT2 anatomical socket frame (RimSocketHand)
//                                | 4 the model's cached NEUTRAL clip hand turned onto the angle (A/B, our adaptation)
//                                | 0 (default) the animated hand turned onto the grab angle (synthetic when the clip's
//                                hand is off the rim) | 1 synthetic (RimGripAxes) | 2 the design's literal RimIkTarget
//   debug.gta4.vr_drive_rim_axial_cm / _rim_out_cm / _rim_pitch_deg  rim hand tuning offsets (0 / 0 / 0)
//   debug.gta4.vr_drive_open_hand  how far a free hand opens from the clip's fist, percent (70; 0 = the fist)
//   debug.gta4.vr_drive_hand_ramp_ms  controller <-> rim blend on grab / release (80);
//   debug.gta4.vr_drive_arm_ramp_ms   animated arm <-> IK arm blend (120; ArmWeight)
//   debug.gta4.vr_drive_arm_grace_ms  hold the last IK pose this long before blending back to the clip (100)
//   debug.gta4.vr_drive_clip_gate     (unset: the VR menu row WORLD AND HUD > CAR HANDS, C1: FREE = 0, the
//                                     default; CLIP GATE = 1, the default before) | 1 an arm whose clip hand left the
//                                     wheel stays the clip's, except a HELD arm | 2 the gate (a held arm too)
//                                     | 0 off: a free hand follows its controller whatever the steer clips do with the
//                                     animated hand (seated, not in a drive-by: FreeHandsActive still hands both arms to
//                                     the clip for the door / exit / seat shuffle / drive-by)
// C1:
//   debug.gta4.vr_drive_car_grips     1 (default) as in the San Andreas VR port: as the driver of a car with VR DRIVE = WHEEL the
//                                     grips are never LB / RB (only the wheel), A = the handbrake (vr_drive_hb) with or
//                                     without a hand on the wheel, B + one grip = drive-by FIRE (LB) | 0 the rule
//                                     (GripOwner: a squeeze that cannot grab is LB / RB)
//   debug.gta4.vr_drive_grab_seed     1 (default) GT2 grabs from the car's current steering +4208 (SeedIdle: no jump to
//                                     0 when the stick was steering) | 0 GT2 verbatim (a grab starts at 0)
//   debug.gta4.vr_drive_rim_follow    0 (default) | 1 (default) with rim_socket 1: a held hand turns with the
//                                     clip hands' turn (RimFollow)
// WHEEL-HANDS:
//   debug.gta4.vr_drive_rim_socket    0 (default) a held hand at the GT2 / VC / SA socket: 9 / 3 o'clock turned by the
//                                     solver's wheel angle, one angle for both hands | 1 the own clock angle
//   debug.gta4.vr_drive_rim_roll      percent of the hand's turn from its 9 / 3 rest applied to the socket frame (100;
//                                     0..100; A/B knob, not from a mod)
//   debug.gta4.vr_drive_ik_solver     car-only arm IK upper-arm swing: 1 (default) RDR1 FrameXY hinge | 0 minimal
//   debug.gta4.vr_drive_ik_roll       car-only forearm roll share, percent (50 = RDR1 rollShare; 0..100)
//   debug.gta4.vr_drive_pole_target   car-only elbow pole hand back: 1 (default) the drawn hand's (RDR1 -palmOut of the
//                                     target) | 0 the controller's (cx * side)
//   The widened band and the tick apply only with free hands on (vr_drive_free_hands 1 and VR HANDS not OFF); otherwise
//   the band 0.10 / 0.12 and no tick (GrabBandFor / TickEnabled).
//   GT2 solver (vr_drive_solver 0, default): the grab is GT2's (its 0.23 m zone, not the widened band, which stays the
//   solver's), the tick fires on entering GT2's grab zone (exit 0.25 m), the held hand = GT2's Grabbed(h), its rim
//   angle = its grab reference + GT2's Angle() (Gt2HandRim).
struct DriveSettings {
  int mode = 1;
  int solver = 0;
  float range_deg = 80.0f, deadzone = 0.03f, sens = 100.0f;
  int toggle = 0, fit = 0, preset = 0, fit_point = 2, log = 1;
  int hb = 2, leave = 1, sign_check = 1, grip = 1;  // hb 2 = RB handbrake
  float gate_hold = 0.5f;
  int free_hands = 1, tick = 1, rim_pose = kRimAnim;
  float band_r = 0.14f, band_a = 0.16f;
  float rim_axial = 0.0f, rim_out = 0.0f, rim_pitch = 0.0f, open = 0.7f, ramp_s = 0.08f;
  float arm_ramp_s = 0.12f, arm_grace_s = 0.10f;
  int clip_gate = 0, rim_follow = 0;  // C1: 0 = menu CAR HANDS FREE (default)
  int car_grips = 1, grab_seed = 1;    // C1
  int sign_rearm = 1, ride_pin = 1;    // VR bug 2
  int ride_upgrade = 1;                // VR bug 2: a source-rank upgrade re-pins the ride's wheel
  int test = 0;                        // VR bug 2: debug.gta4.vr_drive_test run id (0 = none)
  int plane_guard = 1, axis_vehicle = 1, pin_guard = 1;  // VR bug 2 round 3
  int rim_socket = kSocketShared, ik_solver = 1, pole_target = 1;
  float rim_roll = 1.0f, ik_roll = 0.5f;
};
bool Prop(const char* name, float* value) {
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get(name, text) <= 0) return false;
  char* end = nullptr;
  const float v = std::strtof(text, &end);
  if (end == text || !std::isfinite(v)) return false;
  *value = v;
  return true;
}
float PropOr(const char* name, float fallback) {
  float v = fallback;
  return Prop(name, &v) ? v : fallback;
}
DriveSettings ReadDriveSettings() {
  static std::atomic<int64_t> next{0};
  static std::atomic<int> mode_prop{-1}, solver{0}, toggle{0}, fit{0}, preset{0}, fit_point{2}, log{1};
  static std::atomic<int> hb{2}, leave{1}, sign_check{1}, grip{1};
  static std::atomic<float> range{80.0f}, deadzone{0.03f}, sens{100.0f}, gate_hold{0.5f};
  static std::atomic<int> free_hands{1}, tick{1}, rim_pose{kRimSocket};
  static std::atomic<float> band_r{0.14f}, band_a{0.16f}, rim_axial{0.0f}, rim_out{0.0f}, rim_pitch{0.0f}, open{0.7f},
      ramp_s{0.08f}, arm_ramp_s{0.12f}, arm_grace_s{0.10f};
  static std::atomic<int> clip_gate{-1}, rim_follow{0};  // clip_gate -1: the prop is unset (the menu row decides)
  static std::atomic<int> car_grips{1}, grab_seed{1};
  static std::atomic<int> sign_rearm{1}, ride_pin{1}, test{0};  // VR bug 2
  static std::atomic<int> ride_upgrade{1};                        // VR bug 2
  static std::atomic<int> plane_guard{1}, axis_vehicle{1}, pin_guard{1};  // VR bug 2 round 3
  static std::atomic<int> rim_socket{kSocketShared}, ik_solver{1}, pole_target{1};
  static std::atomic<float> rim_roll{1.0f}, ik_roll{0.5f};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
  if (now >= next.load(std::memory_order_relaxed)) {
    next.store(now + 500, std::memory_order_relaxed);
    float v = 0.0f;
    mode_prop.store(Prop("debug.gta4.vr_drive", &v) ? (v != 0.0f ? 1 : 0) : -1, std::memory_order_relaxed);
    solver.store(int(PropOr("debug.gta4.vr_drive_solver", 0.0f)) == 1 ? 1 : 0, std::memory_order_relaxed);
    range.store(std::clamp(PropOr("debug.gta4.vr_drive_range_deg", 80.0f), 30.0f, 450.0f), std::memory_order_relaxed);
    deadzone.store(std::clamp(PropOr("debug.gta4.vr_drive_deadzone", 0.03f), 0.0f, 0.3f), std::memory_order_relaxed);
    sens.store(std::clamp(PropOr("debug.gta4.vr_drive_sens", 100.0f), 50.0f, 200.0f), std::memory_order_relaxed);
    toggle.store(int(PropOr("debug.gta4.vr_drive_toggle_grip", 0.0f)), std::memory_order_relaxed);
    fit.store(std::clamp(int(PropOr("debug.gta4.vr_drive_fit", 0.0f)), 0, 2), std::memory_order_relaxed);
    preset.store(int(PropOr("debug.gta4.vr_drive_preset", 0.0f)) == 1 ? kPresetGT2 : kPresetSA, std::memory_order_relaxed);
    fit_point.store(std::clamp(int(PropOr("debug.gta4.vr_drive_fit_point", 2.0f)), 0, 2), std::memory_order_relaxed);
    gate_hold.store(std::clamp(PropOr("debug.gta4.vr_drive_gate_hold", 0.5f), 0.0f, 2.0f), std::memory_order_relaxed);
    log.store(int(PropOr("debug.gta4.vr_drive_log", 1.0f)), std::memory_order_relaxed);
    hb.store(std::clamp(int(PropOr("debug.gta4.vr_drive_hb", 2.0f)), 0, 2), std::memory_order_relaxed);
    leave.store(PropOr("debug.gta4.vr_drive_leave", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    sign_check.store(PropOr("debug.gta4.vr_drive_sign_check", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    grip.store(int(PropOr("debug.gta4.vr_grip", 1.0f)), std::memory_order_relaxed);
    free_hands.store(PropOr("debug.gta4.vr_drive_free_hands", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    tick.store(PropOr("debug.gta4.vr_drive_tick", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    rim_pose.store(std::clamp(int(PropOr("debug.gta4.vr_drive_rim_pose", float(kRimSocket))), 0, 4),
                   std::memory_order_relaxed);
    band_r.store(std::clamp(PropOr("debug.gta4.vr_drive_band_r_cm", 14.0f), 2.0f, 19.0f) * 0.01f, std::memory_order_relaxed);
    band_a.store(std::clamp(PropOr("debug.gta4.vr_drive_band_a_cm", 16.0f), 2.0f, 24.0f) * 0.01f, std::memory_order_relaxed);
    rim_axial.store(std::clamp(PropOr("debug.gta4.vr_drive_rim_axial_cm", 0.0f), -10.0f, 10.0f) * 0.01f,
                    std::memory_order_relaxed);
    rim_out.store(std::clamp(PropOr("debug.gta4.vr_drive_rim_out_cm", 0.0f), -10.0f, 10.0f) * 0.01f,
                  std::memory_order_relaxed);
    rim_pitch.store(std::clamp(PropOr("debug.gta4.vr_drive_rim_pitch_deg", 0.0f), -90.0f, 90.0f) * kDeg,
                    std::memory_order_relaxed);
    open.store(std::clamp(PropOr("debug.gta4.vr_drive_open_hand", 70.0f), 0.0f, 100.0f) * 0.01f, std::memory_order_relaxed);
    ramp_s.store(std::clamp(PropOr("debug.gta4.vr_drive_hand_ramp_ms", 80.0f), 0.0f, 500.0f) * 0.001f,
                 std::memory_order_relaxed);
    arm_ramp_s.store(std::clamp(PropOr("debug.gta4.vr_drive_arm_ramp_ms", 120.0f), 0.0f, 1000.0f) * 0.001f,
                     std::memory_order_relaxed);
    arm_grace_s.store(std::clamp(PropOr("debug.gta4.vr_drive_arm_grace_ms", 100.0f), 0.0f, 1000.0f) * 0.001f,
                      std::memory_order_relaxed);
    clip_gate.store(Prop("debug.gta4.vr_drive_clip_gate", &v) ? std::clamp(int(v), 0, 2) : -1, std::memory_order_relaxed);
    car_grips.store(PropOr("debug.gta4.vr_drive_car_grips", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    grab_seed.store(PropOr("debug.gta4.vr_drive_grab_seed", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    sign_rearm.store(PropOr("debug.gta4.vr_drive_sign_rearm", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    ride_pin.store(PropOr("debug.gta4.vr_drive_ride_pin", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    ride_upgrade.store(PropOr("debug.gta4.vr_drive_ride_upgrade", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    test.store(int(PropOr("debug.gta4.vr_drive_test", 0.0f)), std::memory_order_relaxed);
    plane_guard.store(PropOr("debug.gta4.vr_drive_plane_guard", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    axis_vehicle.store(PropOr("debug.gta4.vr_drive_axis_vehicle", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    pin_guard.store(PropOr("debug.gta4.vr_drive_pin_guard", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    rim_follow.store(PropOr("debug.gta4.vr_drive_rim_follow", 0.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    rim_socket.store(int(PropOr("debug.gta4.vr_drive_rim_socket", 0.0f)) == 1 ? kSocketOwn : kSocketShared,
                     std::memory_order_relaxed);
    rim_roll.store(std::clamp(PropOr("debug.gta4.vr_drive_rim_roll", 100.0f), 0.0f, 100.0f) * 0.01f,
                   std::memory_order_relaxed);
    ik_solver.store(PropOr("debug.gta4.vr_drive_ik_solver", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
    ik_roll.store(std::clamp(PropOr("debug.gta4.vr_drive_ik_roll", 50.0f), 0.0f, 100.0f) * 0.01f,
                  std::memory_order_relaxed);
    pole_target.store(PropOr("debug.gta4.vr_drive_pole_target", 1.0f) != 0.0f ? 1 : 0, std::memory_order_relaxed);
  }
  DriveSettings s;
  const int mp = mode_prop.load(std::memory_order_relaxed);
  s.mode = mp >= 0 ? mp : (quest_xr::menu::Setting("vr_drive", 1) != 0 ? 1 : 0);
  s.solver = solver.load(std::memory_order_relaxed);
  s.range_deg = range.load(std::memory_order_relaxed);
  s.deadzone = deadzone.load(std::memory_order_relaxed);
  s.sens = sens.load(std::memory_order_relaxed);
  s.toggle = toggle.load(std::memory_order_relaxed);
  s.fit = fit.load(std::memory_order_relaxed);
  s.preset = preset.load(std::memory_order_relaxed);
  s.fit_point = fit_point.load(std::memory_order_relaxed);
  s.log = log.load(std::memory_order_relaxed);
  s.hb = hb.load(std::memory_order_relaxed);
  s.leave = leave.load(std::memory_order_relaxed);
  s.sign_check = sign_check.load(std::memory_order_relaxed);
  s.grip = grip.load(std::memory_order_relaxed);
  s.gate_hold = gate_hold.load(std::memory_order_relaxed);
  s.free_hands = free_hands.load(std::memory_order_relaxed);
  s.tick = tick.load(std::memory_order_relaxed);
  s.rim_pose = rim_pose.load(std::memory_order_relaxed);
  s.band_r = band_r.load(std::memory_order_relaxed);
  s.band_a = band_a.load(std::memory_order_relaxed);
  s.rim_axial = rim_axial.load(std::memory_order_relaxed);
  s.rim_out = rim_out.load(std::memory_order_relaxed);
  s.rim_pitch = rim_pitch.load(std::memory_order_relaxed);
  s.open = open.load(std::memory_order_relaxed);
  s.ramp_s = ramp_s.load(std::memory_order_relaxed);
  s.arm_ramp_s = arm_ramp_s.load(std::memory_order_relaxed);
  s.arm_grace_s = arm_grace_s.load(std::memory_order_relaxed);
  s.clip_gate = ClipGateSetting(clip_gate.load(std::memory_order_relaxed), quest_xr::menu::Setting("car_hands", 0));
  s.car_grips = car_grips.load(std::memory_order_relaxed);
  s.grab_seed = grab_seed.load(std::memory_order_relaxed);
  s.sign_rearm = sign_rearm.load(std::memory_order_relaxed);
  s.ride_pin = ride_pin.load(std::memory_order_relaxed);
  s.ride_upgrade = ride_upgrade.load(std::memory_order_relaxed);
  s.test = test.load(std::memory_order_relaxed);
  s.plane_guard = plane_guard.load(std::memory_order_relaxed);
  s.axis_vehicle = axis_vehicle.load(std::memory_order_relaxed);
  s.pin_guard = pin_guard.load(std::memory_order_relaxed);
  s.rim_follow = rim_follow.load(std::memory_order_relaxed);
  s.rim_socket = rim_socket.load(std::memory_order_relaxed);
  s.rim_roll = rim_roll.load(std::memory_order_relaxed);
  s.ik_solver = ik_solver.load(std::memory_order_relaxed);
  s.ik_roll = ik_roll.load(std::memory_order_relaxed);
  s.pole_target = pole_target.load(std::memory_order_relaxed);
  return s;
}

V ToLocal(const gta4_quest_vr::Anchor& a, V w) {
  const V d{w.x - a.p[0], w.y - a.p[1], w.z - a.p[2]};
  return {d.x * a.r[0] + d.y * a.r[1] + d.z * a.r[2], d.x * a.f[0] + d.y * a.f[1] + d.z * a.f[2],
          d.x * a.u[0] + d.y * a.u[1] + d.z * a.u[2]};
}
bool SaneLocal(V v) { return std::fabs(v.x) < 5.0f && std::fabs(v.y) < 5.0f && std::fabs(v.z) < 5.0f; }
V ToLocalDir(const gta4_quest_vr::Anchor& a, V d) {
  return {d.x * a.r[0] + d.y * a.r[1] + d.z * a.r[2], d.x * a.f[0] + d.y * a.f[1] + d.z * a.f[2],
          d.x * a.u[0] + d.y * a.u[1] + d.z * a.u[2]};
}

// ---- camera hook -> arm IK (gta4_vr_ik.cpp, skeleton post-hook of the same frame) ---------------------------------
std::mutex g_hands_ik_mutex;
FreeHandsIk g_hands_ik;
int64_t SteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

// ---- published wheel (skeleton thread -> camera thread) ---------------------------------------------------------------
// (WheelSource / ChooseWheelSource: gta4_vr_drive_logic.h.)
const char* SourceName(int s) {
  return s == kSrcAnim ? "anim" : s == kSrcCache ? "cache" : s == kSrcSeat ? "seat" : "none";
}
struct Published {
  int64_t bike_ms = 0;
  Wheel wheel;
  FitStats stats;
  int src = kSrcNone;
  uint32_t vehicle = 0, model = 0;
  bool head_ok = false;
  V head{};            // the latched head bone (vehicle-local): the seat presets' reference
  V hand[2] = {};      // the last sampled animated hands (vehicle-local)
  float knuckle_len = 0.08f;  // animated wrist -> middle finger base (fit_point 1's controller-side offset)
  float since_seat = 0.0f;
  uint32_t seen = 0, rejects[kFitRejectCount] = {};
  size_t cached_models = 0;
  NeutralClipHand neutral;  // rim_pose 4: the model's neutral clip hands (vehicle-local)
  // VR bug 2 round 3 (log): the last refused plane of this ride's fit (stats.plane_refused / refused_*), the refusals of
  // this vehicle's fits and the cached planes dropped on load.
  uint32_t plane_refusals = 0, cache_refusals = 0;
};
std::mutex g_pub_mutex;
Published g_pub;

// ---- fit (skeleton update thread; the mutex only guards against two skeleton updates of the player at once) ----------
struct FitState {
  uint32_t vehicle = 0, model = 0;
  Clock::time_point seated{};
  WheelFit fit;
  bool head_ok = false;
  V head{};
  V hand[2] = {};
  float knuckle_len = 0.08f;
  Clock::time_point next_publish{};
  uint32_t plane_refusals = 0, cache_refusals = 0;  // VR bug 2 round 3 (this vehicle)
  int refuse_logged = -1;  // the refusal reason last logged for this vehicle (-1: none since a plane was accepted)
};
std::mutex g_fit_mutex;
FitState g_fit;
std::unordered_map<uint32_t, Published> g_cache;  // model -> the last good anim fit (g_fit_mutex)
std::unordered_map<uint32_t, NeutralClipHand> g_neutral;  // Model -> its neutral clip hands (g_fit_mutex)

void PublishFit(const DriveSettings& cfg, const FitParams& fp, float since) {
  Published p;
  p.vehicle = g_fit.vehicle;
  p.model = g_fit.model;
  p.head_ok = g_fit.head_ok;
  p.head = g_fit.head;
  p.hand[0] = g_fit.hand[0];
  p.hand[1] = g_fit.hand[1];
  p.knuckle_len = g_fit.knuckle_len;
  p.since_seat = since;
  p.seen = g_fit.fit.seen;
  std::memcpy(p.rejects, g_fit.fit.rejects, sizeof(p.rejects));
  Wheel w;
  FitStats st;
  const bool anim_ok = cfg.fit != 1 && g_fit.fit.Fit(&w, &st, fp);
  // VR bug 2 round 3 plane guard: a refused plane leaves the neutral fit (st.plane false: ranked and cached as neutral).
  // (PlaneRefuseLogDue): once per reason until a plane is accepted again.
  const bool refuse_log = PlaneRefuseLogDue(&g_fit.refuse_logged, anim_ok, st);
  if (anim_ok && st.plane_refused != kPlaneOk) {
    ++g_fit.plane_refusals;
    if (cfg.log > 0 && refuse_log)
      __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                          "VR bug 2 r3: plane fit REFUSED (%s) model=%08X nrm=(%.3f,%.3f,%.3f) dot=%.3f (min %.3f) "
                          "tilt=%.1f (%.0f..%.0f) lockn=%d/%d -> neutral fit kept c=(%.3f,%.3f,%.3f) r=%.3f "
                          "nrm=(%.3f,%.3f,%.3f) refusals=%u",
                          kPlaneRefuseNames[st.plane_refused], g_fit.model, st.refused_nrm.x, st.refused_nrm.y,
                          st.refused_nrm.z, st.refused_dot, std::cos(fp.plane_max_dev_deg * kDeg), st.refused_tilt_deg,
                          fp.plane_tilt_min_deg, fp.plane_tilt_max_deg, st.n_lock[0], st.n_lock[1], w.c.x, w.c.y,
                          w.c.z, w.r, w.axis.x, w.axis.y, w.axis.z, g_fit.plane_refusals);
  }
  auto cached = g_fit.model ? g_cache.find(g_fit.model) : g_cache.end();
  // ... and a cached plane failing the same test (cached before the guard, or with the guard off) is dropped on load.
  if (fp.plane_guard && cached != g_cache.end() && cached->second.stats.plane) {
    float d = 0.0f, t = 0.0f;
    const int why = CachedPlaneGuard(cached->second.wheel, fp, &d, &t);
    if (why != kPlaneOk) {
      ++g_fit.cache_refusals;
      if (cfg.log > 0)
        __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                            "VR bug 2 r3: cached plane DROPPED (%s) model=%08X nrm=(%.3f,%.3f,%.3f) dot=%.3f tilt=%.1f "
                            "c=(%.3f,%.3f,%.3f) r=%.3f",
                            kPlaneRefuseNames[why], g_fit.model, cached->second.wheel.axis.x,
                            cached->second.wheel.axis.y, cached->second.wheel.axis.z, d, t, cached->second.wheel.c.x,
                            cached->second.wheel.c.y, cached->second.wheel.c.z, cached->second.wheel.r);
      g_cache.erase(cached);
      cached = g_cache.end();
    }
  }
  const bool cache_ok = cached != g_cache.end();
  // Ranked (no downgrade): anim plane > cache plane > anim neutral > cache neutral > seat preset.
  const SourceChoice choice = ChooseWheelSource(cfg.fit, anim_ok, anim_ok && st.plane, cache_ok,
                                                cache_ok && cached->second.stats.plane, g_fit.head_ok);
  p.stats = st;  // this ride's sampler counts in the log whatever is used
  if (choice.src == kSrcAnim) {
    p.wheel = w;
    p.src = kSrcAnim;
  } else if (choice.src == kSrcCache) {
    p.wheel = cached->second.wheel;
    p.stats.plane = cached->second.stats.plane;
    p.stats.tilt_deg = cached->second.stats.tilt_deg;
    p.stats.spread = cached->second.stats.spread;
    p.stats.phi_deg = cached->second.stats.phi_deg;
    p.src = kSrcCache;
  } else if (choice.src == kSrcSeat) {
    p.wheel = SeatPreset(g_fit.head, cfg.preset);
    p.src = kSrcSeat;
  }
  if (choice.write_cache && g_fit.model) {
    Published c = p;
    c.wheel = w;
    c.stats = st;
    c.src = kSrcAnim;
    g_cache[g_fit.model] = c;
  }
  p.cached_models = g_cache.size();
  p.plane_refusals = g_fit.plane_refusals;
  p.cache_refusals = g_fit.cache_refusals;
  if (g_fit.model) {
    const auto n = g_neutral.find(g_fit.model);
    if (n != g_neutral.end()) p.neutral = n->second;
  }
  std::lock_guard<std::mutex> lock(g_pub_mutex);
  g_pub = p;
}

}  // namespace

void Gta4VrIkCarStats(gta4_vr_drive::CarIkStats* out);  // gta4_vr_ik.cpp

// The free hands state of the last camera frame for the arm IK (skeleton post-hook): false when not active or older
// than 250 ms (the camera hook stopped calling). *handover: fresh, and the free hands are off only because the driver
// is not seated or does a drive-by (the clip takes the arms: no hold, fade at once).
bool Gta4VrDriveFreeHands(gta4_vr_drive::FreeHandsIk* out, bool* handover) {
  std::lock_guard<std::mutex> lock(g_hands_ik_mutex);
  const bool fresh = SteadyMs() - g_hands_ik.ms <= 250;
  *handover = fresh && g_hands_ik.handover;
  if (!g_hands_ik.active || !fresh) return false;
  *out = g_hands_ik;
  return true;
}

// sub_828D5060 post-hook (gta4_vr_ik.cpp), after StoreHeadLocal and BEFORE ApplyArmIk: sample the animated hands.
void Gta4VrDriveSkeleton(uint8_t* base, uint32_t skeleton) {
  using namespace gta4_quest_vr;
  const DriveSettings cfg = ReadDriveSettings();
  const uint32_t veh = g_vehicle.load(std::memory_order_relaxed);
  const int kind = g_vehicle_kind.load(std::memory_order_relaxed);
  const bool car = kind == kVehCar || kind == kVehBike;
  std::unique_lock<std::mutex> lock(g_fit_mutex, std::try_to_lock);
  if (!lock.owns_lock()) return;
  if ((!cfg.mode && cfg.log <= 0) || !veh || !car) {
    if (g_fit.vehicle) {
      g_fit.vehicle = 0;
      g_fit.fit.Reset();
      std::lock_guard<std::mutex> plock(g_pub_mutex);
      g_pub = Published{};
    }
    return;
  }
  Anchor anchor;
  if (!PlayerAnchor(base, PedPointer(base, g_player_ped.load(std::memory_order_relaxed)), &anchor) || !anchor.vehicle ||
      anchor.entity != veh)
    return;
  const auto now = Clock::now();
  if (veh != g_fit.vehicle) {
    g_fit.vehicle = veh;
    g_fit.model = g_vehicle_model.load(std::memory_order_relaxed);
    g_fit.seated = now;
    g_fit.fit.Reset();
    g_fit.head_ok = false;
    g_fit.next_publish = now;
    g_fit.plane_refusals = g_fit.cache_refusals = 0;  // VR bug 2 round 3 (log, per vehicle)
    g_fit.refuse_logged = -1;
  }
  const float since = std::chrono::duration<float>(now - g_fit.seated).count();
  const uint32_t globals = LoadU32(base, skeleton + 20);
  if (!GuestPointer(globals)) return;
  // Hand bone (wrist), and the index / middle / little finger bases (fingers 3, 6, 12: thumb 0-2, then 3 bones each,
  // as gta4_vr_ik.cpp MeasureHand reads them).
  auto bone = [&](int32_t index) {
    const uint32_t m = globals + uint32_t(index) * 64u;
    return ToLocal(anchor, {LoadF32(base, m + 48), LoadF32(base, m + 52), LoadF32(base, m + 56)});
  };
  V local[2], tangent[2], wrist_local[2];
  gta4_vr_body::HandFrame frame[2];
  bool tangents = true;
  for (int arm = 0; arm < 2; ++arm) {
    const int32_t hand = g_ik_index[kIkArm0 + 6 * arm + 3].load(std::memory_order_relaxed);
    const int32_t thumb_base = g_ik_index[kIkFingers0 + 17 * arm + 0].load(std::memory_order_relaxed);
    const int32_t index_base = g_ik_index[kIkFingers0 + 17 * arm + 3].load(std::memory_order_relaxed);
    const int32_t middle_base = g_ik_index[kIkFingers0 + 17 * arm + 6].load(std::memory_order_relaxed);
    const int32_t little_base = g_ik_index[kIkFingers0 + 17 * arm + 12].load(std::memory_order_relaxed);
    if (hand < 0 || (cfg.fit_point == 1 && middle_base < 0)) return;
    const V wrist = bone(hand);
    if (!SaneLocal(wrist)) return;
    local[arm] = wrist;
    wrist_local[arm] = wrist;
    // rim_pose 4: the clip hand's frame in the vehicle's frame (as gta4_vr_ik.cpp MeasureHand reads it in world).
    if (thumb_base >= 0 && index_base >= 0 && middle_base >= 0 && little_base >= 0)
      frame[arm] = gta4_vr_body::MeasureHand(wrist, bone(thumb_base), bone(index_base), bone(middle_base),
                                             bone(little_base), arm == 1);
    if (middle_base >= 0) {
      const V middle = bone(middle_base);
      const float len = Length(middle - wrist);
      if (SaneLocal(middle) && len > 0.03f && len < 0.20f) {
        g_fit.knuckle_len += (len - g_fit.knuckle_len) * 0.05f;
        if (cfg.fit_point == 1) local[arm] = middle;
      } else if (cfg.fit_point == 1) {
        return;
      }
    }
    if (index_base >= 0 && little_base >= 0) {
      tangent[arm] = bone(index_base) - bone(little_base);
      tangents = tangents && SaneLocal(tangent[arm]) && Length(tangent[arm]) > 0.01f;
    } else {
      tangents = false;
    }
  }
  if (kind == kVehBike) {
    // Wrist centres on the animated bars before IK. Never fit a car rim to them.
    if (since < .25f || local[1].x - local[0].x < .23f || Length(local[1]-local[0]) > 1.15f) return;
    std::lock_guard<std::mutex> plock(g_pub_mutex);
    g_pub = {};
    g_pub.vehicle = veh;
    g_pub.hand[0] = local[0];
    g_pub.hand[1] = local[1];
    g_pub.bike_ms = SteadyMs();
    return;
  }
  g_fit.hand[0] = local[0];
  g_fit.hand[1] = local[1];
  // The seat preset's reference: the head bone in the vehicle's frame, latched once seated (StoreHeadLocal ran just before).
  FitParams fp;
  fp.plane_guard = cfg.plane_guard != 0;  // VR bug 2 round 3
  if (!g_fit.head_ok && since >= fp.settle_s && g_head_local_valid.load(std::memory_order_relaxed) &&
      g_head_local_anchor.load(std::memory_order_relaxed) == veh) {
    g_fit.head = {g_head_local[0].load(std::memory_order_relaxed), g_head_local[1].load(std::memory_order_relaxed),
                  g_head_local[2].load(std::memory_order_relaxed)};
    g_fit.head_ok = SaneLocal(g_fit.head);
  }
  const float steer = LoadF32(base, veh + 4208);
  const bool driver_ok = g_is_driver.load(std::memory_order_relaxed) &&
                         g_player_control.load(std::memory_order_relaxed) && std::isfinite(steer);
  g_fit.fit.Add(local[0], local[1], std::isfinite(steer) ? steer : 1.0f, since, driver_ok, fp,
                tangents ? &tangent[0] : nullptr, tangents ? &tangent[1] : nullptr);
  // rim_pose 4: the model's neutral clip hands, once per model: the wheel fit's frames (driver, control, settled)
  // with +4208 near 0 and both clip wrists on this ride's fitted wheel (anim or the model's cache, as published).
  NeutralClipHand* neutral = g_fit.model ? &g_neutral[g_fit.model] : nullptr;
  if (neutral && !neutral->ok && driver_ok && since >= fp.settle_s) {
    Wheel fitted;
    bool fitted_ok = false;
    {
      std::lock_guard<std::mutex> plock(g_pub_mutex);
      fitted_ok = g_pub.vehicle == veh && (g_pub.src == kSrcAnim || g_pub.src == kSrcCache) && g_pub.wheel.valid;
      if (fitted_ok) fitted = g_pub.wheel;
    }
    NeutralClipHand& n = *neutral;
    RimHandParams rp;
    rp.fit_point = cfg.fit_point;
    rp.knuckle_len = g_fit.knuckle_len;
    if (n.Offer(fitted_ok, fitted, steer, wrist_local, frame, rp))
      __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                          "neutral clip hands captured model=%08X steer=%.3f L=(%.3f,%.3f,%.3f) R=(%.3f,%.3f,%.3f) "
                          "offers=%u rejects=%u",
                          g_fit.model, steer, n.wrist[0].x, n.wrist[0].y, n.wrist[0].z, n.wrist[1].x, n.wrist[1].y,
                          n.wrist[1].z, n.offers, n.rejects);
  }
  if (now >= g_fit.next_publish) {
    g_fit.next_publish = now + std::chrono::milliseconds(500);
    PublishFit(cfg, fp, since);
  }
}

// How far the fingers close around the phone, percent of the steering fist (debug.gta4.vr_car_phone_grip, default 60).
static float PhoneGrip() {
  static Clock::time_point next{};
  static float grip = 0.6f;
  const auto now = Clock::now();
  if (now >= next) {
    next = now + std::chrono::milliseconds(500);
    char text[PROP_VALUE_MAX] = {};
    const int pct = __system_property_get("debug.gta4.vr_car_phone_grip", text) > 0 ? std::atoi(text) : 60;
    grip = float(std::clamp(pct, 0, 100)) * 0.01f;
  }
  return grip;
}

// Camera hook (gta4_vr_camera.cpp), every frame after the VR hands were published: the steering solver (GT2's
// DrivingController by default, the grab latch + wheel solver with debug.gta4.vr_drive_solver 1) and feed A.
// `head` = the first-person head point (world), the axis-sign reference.
void Gta4VrDriveCamera(uint8_t* base, const gta4_quest_vr::VrHands& hands, bool first_person, const float head[3]) {
  using namespace gta4_quest_vr;
  struct CamState {
    GrabLatch latch[2];
    CarWheelSolver solver;
    Smoother smooth;
    gta4_gt2::vr::DrivingController gt2;  // solver 0: the GT2 steering (gta4_vr_drive_gt2.h)
    Gt2Feed feed;                         // GT2 behind our gate (freeze / Reset + fresh squeeze)
    GripRimOffset rim_off;                // fit_point 2: grip-vs-wrist offset at the rim
    int solver_mode = -1;
    bool gt2_held[2] = {false, false};
    float gt2_theta = 0.0f;  // GT2's wheel angle as our clockwise theta (log)
    bool holding = false;    // a hand held the wheel after the last frame (either solver)
    Wheel latched;  // the fitted wheel facing the eye (the fitted joint's circle), latched while held
    Wheel use;      // the wheel the hands are fed against (fit_point 2: latched moved onto the grip's rim)
    bool flipped = false;
    uint32_t vehicle = 0;
    Clock::time_point last{};
    Clock::time_point next_log{};
    uint32_t grabs = 0;
    float s = 0.0f, left_x = 0.0f;
    bool band[2] = {false, false};
    float grip[2] = {0.0f, 0.0f};
    SignWatch watch;
    // VR bug 2: the ride's wheel (pinned at its first grab) and the watchdog's trips / re-arms (log)
    RideWheel ride;
    uint32_t sign_trips = 0, sign_rearms = 0;
    // VR bug 2 round 3 (log): what FacingEye would say on the fresh wheel (eye_flip), the GT2 zone distance of each hand
    // to its rim point (m, -1 untracked), the ride guard's refusals already logged and the next refusal line's time.
    bool eye_flip = false;
    float zone_d[2] = {-1.0f, -1.0f};
    uint32_t refused_logged = 0;
    Clock::time_point next_refuse_log{};
    struct {  // VR bug 2 unattended check (debug.gta4.vr_drive_test)
      int run = 0;  // the last run id seen
      bool active = false;
      Clock::time_point t0{};
      Wheel w0, w_re;  // w_re = the re-grab's wheel (w0, or the wheel re-pinned by a source-rank upgrade)
      int phase = -1;
      uint32_t grabs0 = 0, trips0 = 0, rearms0 = 0, upgrades0 = 0;
      DriveTestTally tally;
    } test;
    // Log (W2: the controller-side wrist vs the raw grip point against the wheel in use): radial (planar - R), axial.
    float dev_wrist[2][2] = {}, dev_grip[2][2] = {};
    // Band tick latch per hand, the held hands' clock angles (the last good one is kept for a short spoke).
    BandTick tick[2];
    bool rim_ok[2] = {false, false};
    float rim_cw[2] = {0.0f, 0.0f};
    Gt2HandRim gt2_rim[2];  // solver 0: the held hand's grab reference against GT2's Angle() (gta4_vr_drive_gt2_hands.h)
    // (log): camera frames where free hands would be on but the driver is not seated (enter / exit / seat shuffle) or
    // does a drive-by.
    uint32_t unseated = 0, driveby = 0;
  };
  static CamState st;
  const DriveSettings cfg = ReadDriveSettings();
  if (cfg.solver != st.solver_mode) {  // A/B switch (debug.gta4.vr_drive_solver): both solvers start clean
    st.solver_mode = cfg.solver;
    for (int h = 0; h < 2; ++h) st.latch[h].Release();
    st.solver = CarWheelSolver{};
    st.smooth = Smoother{};
    st.feed.Reset(st.gt2);
    st.gt2_held[0] = st.gt2_held[1] = false;
    st.holding = false;
    for (int h = 0; h < 2; ++h) {
      st.tick[h].Reset();
      st.rim_ok[h] = false;
      st.gt2_rim[h].Reset();
    }
    // VR bug 2: a new ride (another vehicle / solver); the fed wheels dropped too
    NewRide(st.ride, &st.latched, &st.use, &st.flipped);
  }
  const bool gt2_solver = cfg.solver == 0;
  const auto now = Clock::now();
  const float dt = std::clamp(std::chrono::duration<float>(now - st.last).count(), 0.0f, 0.1f);
  st.last = now;
  const uint32_t veh = g_vehicle.load(std::memory_order_relaxed);
  const bool driver = g_is_driver.load(std::memory_order_relaxed);
  const bool control = g_player_control.load(std::memory_order_relaxed);
  const int kind = g_vehicle_kind.load(std::memory_order_relaxed);
  const bool menu = quest_xr::menu::Visible();
  Published pub;
  {
    std::lock_guard<std::mutex> lock(g_pub_mutex);
    pub = g_pub;
  }
  Anchor anchor;
  const uint32_t ped = PedPointer(base, g_player_ped.load(std::memory_order_relaxed));
  const bool anchored = veh && PlayerAnchor(base, ped, &anchor) && anchor.vehicle && anchor.entity == veh;
  // quest/xr/quest_hud.h; HUD MODE RDR1 only: the vehicle's axes for the seat-relative minimap quad.
  if (anchored && quest_hud::On()) quest_hud::NoteVehicleAxes(anchor.f, anchor.u);
  // Gate bits (log): 1 off, 2 not first person, 4 no control, 8 no vehicle / anchor, 16 not the driver, 32 not a car,
  // 64 menu open, 128 no wheel yet.
  uint32_t gate = 0;
  if (!cfg.mode) gate |= 1;
  if (!first_person) gate |= 2;
  if (!control) gate |= 4;
  if (!anchored) gate |= 8;
  if (!driver) gate |= 16;
  if (kind != kVehCar) gate |= 32;
  if (menu) gate |= 64;
  if (pub.src == kSrcNone || pub.vehicle != veh || !pub.wheel.valid) gate |= 128;
  // C1: the driver's seat of a car with VR DRIVE = WHEEL owns both grips (never LB / RB; A = handbrake; B + one grip =
  // drive-by), whatever the rest of the gate (first person, control, menu, wheel fit) says.
  const bool own_grips = quest_drive_grip::CarOwnsGrips(cfg.mode != 0, cfg.car_grips != 0, veh != 0, driver,
                                                        kind == kVehCar);
  // The grips every frame (the free hands close with the grip even when the wheel gate is shut; the GT2 feed's mask).
  // (VR bug 2: read before the sign watchdog, whose re-arm waits for both grips open.)
  for (int h = 0; h < 2; ++h) quest_xr::GetGripTrigger(h, &st.grip[h], nullptr);
  // The phone in the hand (gta4_vr_car_phone.h): that hand is off the wheel / the handlebar whatever its grip does.
  const bool phone_hand = gta4_vr_carphone::InHand();
  if (phone_hand) st.grip[gta4_vr_carphone::kHand] = 0.0f;
  // Feed A sign watchdog (gta4_vr_drive_logic.h SignWatch): runs on the previous frame's output against this frame's
  // +4208; bad = gate bit 256 (the override is dropped, GT2 reset). VR bug 2: both grips open re-arm it
  // (gta4_vr_drive_gt2_map.h SignWatchRearm; vr_drive_sign_rearm 0: only VR DRIVE off and on, the old latch); a
  // vehicle change re-arms it too.
  if (!cfg.mode) {
    st.watch = SignWatch{};
    NewRide(st.ride, &st.latched, &st.use, &st.flipped);  // VR bug 2: VR DRIVE off ends the ride
  }
  const float steer = anchored ? LoadF32(base, veh + 4208) : 0.0f;
  // sub_82643870 zeroes the desired steering when (task 709 passed || veh+3846 & 0x20) && !(veh+3844 & 0x10).
  const int t709 = g_drive_task709.load(std::memory_order_relaxed);
  const uint8_t f3844 = anchored ? base[veh + 3844] : 0, f3846 = anchored ? base[veh + 3846] : 0;
  const bool zero = ((t709 == 2) || (f3846 & 0x20)) && !(f3844 & 0x10);
  if (cfg.sign_check && anchored && !st.watch.bad &&
      st.watch.Update(st.holding, st.s, steer, zero, dt)) {
    quest_xr::Pulse(0, 0.8f, 300);  // tell the wearer: the wheel stopped steering
    quest_xr::Pulse(1, 0.8f, 300);
    ++st.sign_trips;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel", "SIGN BAD: +4208 answered the wheel inverted (s=%.3f steer=%.3f): "
                        "feed A dropped until %s (trip %u)", st.s, steer,
                        cfg.sign_rearm ? "both grips open" : "VR DRIVE is switched off and on", st.sign_trips);
  }
  if (cfg.sign_check && st.watch.bad &&
      SignWatchRearm(st.watch, cfg.sign_rearm != 0, st.grip[0], st.grip[1], &st.sign_rearms))
    __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                        "VR bug 2: sign watchdog re-armed (both grips open: %.2f / %.2f), trips %u re-arms %u",
                        st.grip[0], st.grip[1], st.sign_trips, st.sign_rearms);
  if (cfg.sign_check && st.watch.bad) gate |= 256;
  if (veh != st.vehicle) {  // another vehicle (or none): drop the grabs and the latched wheel
    st.vehicle = veh;
    if (cfg.sign_rearm) {  // VR bug 2: a new vehicle re-arms the sign watchdog (its counters kept for the log)
      const uint32_t oks = st.watch.oks, inverted = st.watch.inverted;
      st.watch = SignWatch{};
      st.watch.oks = oks;
      st.watch.inverted = inverted;
    }
    st.rim_off = GripRimOffset{};
    for (int h = 0; h < 2; ++h) st.latch[h].Release();
    st.solver = CarWheelSolver{};
    st.smooth = Smoother{};
    st.feed.Reset(st.gt2);
    st.gt2_held[0] = st.gt2_held[1] = false;
    st.holding = false;
    for (int h = 0; h < 2; ++h) {
      st.tick[h].Reset();
      st.rim_ok[h] = false;
      st.gt2_rim[h].Reset();
    }
    // VR bug 2: a new ride (another vehicle / solver); the fed wheels dropped too
    NewRide(st.ride, &st.latched, &st.use, &st.flipped);
  }
  const SolverParams sp{cfg.range_deg * kDeg};
  OutputParams op;
  op.range = sp.range;
  op.deadzone = cfg.deadzone;
  op.sens = cfg.sens;
  GrabParams gp;
  gp.toggle = cfg.toggle == 1;
  gp.leave = cfg.leave != 0;
  // GrabBand() 0.14 / 0.16 by default, and the tick, only with free hands on; else the band, no tick.
  const int hands_menu = quest_xr::menu::Setting("vr_hands", 1);
  const bool free_on = cfg.free_hands != 0 && hands_menu != 0;
  const BandParams band = GrabBandFor(free_on, cfg.band_r, cfg.band_a);
  const BandParams tick_exit = TickExitBand(band);
  const bool tick_on = TickEnabled(free_on, cfg.tick);
  V local[2] = {};
  bool valid[2] = {false, false};
  V eye{};
  if (gate == 0) {
    eye = ToLocal(anchor, {head[0], head[1], head[2]});
    const bool held_any = gt2_solver ? (st.gt2.Grabbed(0) || st.gt2.Grabbed(1)) : st.solver.Holding();
    st.ride.guard = cfg.pin_guard != 0;  // VR bug 2 round 3: never a GT2-mirrored / flip-changed ride wheel
    if (!held_any) {  // latched while held; VR bug 2: pinned for the ride after its first grab (RideWheel)
      bool flipped = false;
      // VR bug 2 round 3: the axis by the vehicle frame (towards the driver), not by the eye (vr_drive_axis_vehicle 0)
      FacingEye(pub.wheel, eye, &st.eye_flip);
      const Wheel fresh = OrientWheel(pub.wheel, eye, cfg.axis_vehicle != 0, &flipped);
      // a strictly higher source rank re-pins (seat / neutral -> plane / cache), a same-rank refit does not
      const int rank = WheelSourceRank(pub.src, pub.stats.plane);
      const int rank_before = st.ride.rank;
      const Wheel use_before = st.use;
      if (st.ride.Latch(cfg.ride_pin != 0, cfg.ride_upgrade != 0, fresh,
                        cfg.fit_point == 2 ? RimGripWheel(fresh, st.rim_off) : fresh, flipped, rank, &st.latched,
                        &st.use, &st.flipped) &&
          cfg.log > 0)
        __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                            "VR bug 2 F1: ride wheel re-pinned on a source upgrade (rank %d -> %d, src=%s plane=%d) veh=%08X "
                            "use_c=(%.3f,%.3f,%.3f)->(%.3f,%.3f,%.3f) use_r=%.3f->%.3f moved=%.1f cm upgrades=%u",
                            rank_before, rank, SourceName(pub.src), int(pub.stats.plane), veh, use_before.c.x,
                            use_before.c.y, use_before.c.z, st.use.c.x, st.use.c.y, st.use.c.z, use_before.r, st.use.r,
                            Length(st.use.c - use_before.c) * 100.0f, st.ride.upgrades);
      if (st.ride.refused != st.refused_logged && now >= st.next_refuse_log && cfg.log > 0) {
        st.next_refuse_log = now + std::chrono::seconds(5);
        const V rf = Gt2RightLocal(fresh);
        __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                            "VR bug 2 r3: ride wheel REFUSED (%s) x%u: fresh src=%s plane=%d rank %d flip=%d eyeflip=%d "
                            "gt2_right=(%.2f,%.2f,%.2f) nrm=(%.3f,%.3f,%.3f) | kept pinned=%d rank=%d flip=%d "
                            "use_c=(%.3f,%.3f,%.3f) use_r=%.3f",
                            kRideRefuseNames[st.ride.last_refuse], st.ride.refused - st.refused_logged,
                            SourceName(pub.src), int(pub.stats.plane), rank, int(flipped), int(st.eye_flip), rf.x, rf.y,
                            rf.z, fresh.axis.x, fresh.axis.y, fresh.axis.z, int(st.ride.pinned), st.ride.rank,
                            int(st.flipped), st.use.c.x, st.use.c.y, st.use.c.z, st.use.r);
        st.refused_logged = st.ride.refused;
      }
      // no wheel accepted yet on this ride (the new vehicle's fresh wheel refused): the gate stays shut.
      if (!st.use.valid) gate |= 128;
    }
    if (quest_hud::On() && st.latched.valid) {  // The wheel in world for the minimap quad beside it
      const auto world_point = [&](V v, float out[3]) {
        for (int i = 0; i < 3; ++i) out[i] = anchor.p[i] + anchor.r[i] * v.x + anchor.f[i] * v.y + anchor.u[i] * v.z;
      };
      const auto world_dir = [&](V v, float out[3]) {
        for (int i = 0; i < 3; ++i) out[i] = anchor.r[i] * v.x + anchor.f[i] * v.y + anchor.u[i] * v.z;
      };
      float c[3], r[3], u[3], a[3];
      world_point(st.latched.c, c);
      world_dir(st.latched.right, r);
      world_dir(st.latched.up, u);
      world_dir(st.latched.axis, a);
      quest_hud::NoteWheelWorld(c, r, u, a, st.latched.r);
    }
    for (int h = 0; h < 2; ++h) {
      bool tracking = hands.valid[h];
      if (tracking) {
        // The wheel was fitted from the animated WRIST (hand bone). fit_point 2 (default): the RAW grip pose, as the
        // GT2 / VC / SA ports feed it, against that wheel moved onto the grip's rim (st.use). fit_point 0: the
        // controller grip pose converted to the wrist as the arm IK does (GripToHand), the joint the wheel was fitted
        // from; fit_point 1: the middle finger base, wrist + knuckles * the animated wrist-knuckle length.
        const V grip{hands.pos[h][0], hands.pos[h][1], hands.pos[h][2]};
        const gta4_vr_body::GripHand g = gta4_vr_body::GripToHand(
            cfg.grip, grip, {hands.x[h][0], hands.x[h][1], hands.x[h][2]}, {hands.y[h][0], hands.y[h][1], hands.y[h][2]},
            {hands.z[h][0], hands.z[h][1], hands.z[h][2]}, h == 1);
        const V fitted = ToLocal(anchor, cfg.fit_point == 1 ? g.wrist + g.knuckle * pub.knuckle_len : g.wrist);
        const V raw = ToLocal(anchor, grip);
        local[h] = cfg.fit_point == 2 ? raw : fitted;
        tracking = SaneLocal(local[h]) && SaneLocal(fitted);
        st.dev_wrist[h][0] = Planar(st.latched, fitted) - st.latched.r;
        st.dev_wrist[h][1] = Axial(st.latched, fitted);
        st.dev_grip[h][0] = Planar(st.latched, raw) - st.latched.r;
        st.dev_grip[h][1] = Axial(st.latched, raw);
        // The grip-vs-wrist offset of a hand at the rim (for the next latch of st.use), never during a hold.
        if (tracking && !held_any && st.ride.SampleRimOffset(cfg.ride_pin != 0) && InRimBand(st.latched, fitted))
          st.rim_off.Add(Planar(st.latched, raw) - Planar(st.latched, fitted),
                         Axial(st.latched, raw) - Axial(st.latched, fitted));
      }
      valid[h] = tracking;
      if (gt2_solver) continue;  // GT2 grabs / releases inside DrivingController::Update below (tick / BAND there too)
      // Solver (debug.gta4.vr_drive_solver 1): the widened band (free hands on) or the band.
      const bool in_band = tracking && st.use.valid && InRimBand(st.use, local[h], band);  // nit 4: no wheel
      const bool far = tracking && !InRimBand(st.use, local[h], LeaveBand());
      const int ev = st.latch[h].Update(st.grip[h], in_band, tracking, gp, far, dt);
      // Haptic tick on entering the grab band (design 1.5: 0.20, 12 ms), once per entry, not while holding.
      if (!tick_on)
        st.tick[h].Reset();
      else if (st.tick[h].Update(tracking, in_band, tracking && InRimBand(st.use, local[h], tick_exit),
                                 st.latch[h].held))
        quest_xr::Pulse(h, 0.20f, 12);
      // BAND for the XR thread only when this latch could grab a squeeze starting now (else the squeeze is LB / RB).
      st.band[h] = st.latch[h].CanGrab(in_band);
      if (ev == kGrabbed) {
        st.ride.OnGrab(st.latched, st.use, st.flipped);  // VR bug 2: the ride's wheel
        st.solver.Grab(h);
        quest_xr::Pulse(h, 0.35f, 25);  // grab pulse
        ++st.grabs;
      } else if (ev == kReleased) {
        st.solver.Drop(h);
      }
    }
  } else {
    for (int h = 0; h < 2; ++h) {
      st.latch[h].Release();
      st.band[h] = false;
    }
    st.solver.DropAll();
  }
  // VR bug 2 unattended check: a new debug.gta4.vr_drive_test id starts a 9 s script (DriveTestScript) against the wheel
  // in use now; the controllers (positions, tracking, grips) are replaced for the GT2 feed only.
  if (cfg.test != st.test.run && cfg.test != 0) {
    st.test.run = cfg.test;
    const bool can = gate == 0 && gt2_solver && st.use.valid;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel", "VR bug 2 drive test %d: %s (gate %X solver %s wheel %d pinned %d)",
                        cfg.test, can ? "START" : "REFUSED", gate, gt2_solver ? "gt2" : "m32", int(st.use.valid),
                        int(st.ride.pinned));
    if (can) {
      st.test.active = true;
      st.test.t0 = now;
      st.test.w0 = st.test.w_re = st.use;
      st.test.phase = -1;
      st.test.upgrades0 = st.ride.upgrades;
      st.test.grabs0 = st.grabs;
      st.test.trips0 = st.sign_trips;
      st.test.rearms0 = st.sign_rearms;
      st.test.tally = DriveTestTally{};
    }
  }
  if (st.test.active && (gate != 0 || !gt2_solver)) {
    st.test.active = false;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel", "VR bug 2 drive test %d: ABORTED in phase %d (gate %X)", st.test.run,
                        st.test.phase, gate);
  }
  if (st.test.active) {
    const float tt = std::chrono::duration<float>(now - st.test.t0).count();
    // a source-rank re-pin during the run moves the re-grab to the upgraded wheel (where a person's hands go: the
    // visible wheel); without one the re-grab goes to w0 (the round-1 check of a moved zone)
    if (DriveTestScript(tt, st.test.w0).phase == kDtReturn && st.test.phase != kDtReturn) {
      st.test.tally.upgraded = st.ride.upgrades != st.test.upgrades0;
      st.test.w_re = st.test.tally.upgraded ? st.use : st.test.w0;
    }
    const DriveTestHands th = DriveTestScript(tt, st.test.w0, st.test.w_re);
    for (int h = 0; h < 2; ++h) {
      local[h] = th.pos[h];
      valid[h] = true;
      st.grip[h] = th.grip[h];
    }
    if (th.phase == kDtHold2 && st.test.phase != kDtHold2) {  // where the wheel in use is when the re-grab starts
      st.test.tally.moved_cm = Length(st.use.c - st.test.w0.c) * 100.0f;
      st.test.tally.dr_cm = (st.use.r - st.test.w0.r) * 100.0f;
    }
    st.test.phase = th.phase;
  }
  if (phone_hand) valid[gta4_vr_carphone::kHand] = false;  // GT2 lets go at once (TOGGLE grip mode too)
  if (gt2_solver) {
    // The GT2 steering, fed as GT2 feeds it (gta4_vr_drive_gt2_map.h): the latched wheel as GT2's authored cockpit
    // wheel, the hands in GT2's frame, the grip analogs, dt. Gate (Gt2Feed): open = GT2's Update; a short closed gate
    // while a hand holds freezes it (no Update, no override); longer, VR DRIVE off or the sign watchdog = GT2's Reset,
    // then a grip still held needs a fresh squeeze. Its output (> 0 = right, 0 with no hand on the wheel) goes to the
    // pad as GT2 sends its analogue axis: linear, through feed A's precompensation of the game's 0.25 stick dead zone.
    const gta4_gt2::vr::DrivingSettings gs =
        Gt2Settings(st.use, Gt2ParamsFromProps(cfg.sens, cfg.deadzone, cfg.toggle == 1));
    gta4_gt2::vr::TrackedControllers tc = Gt2Tracking(local, valid, st.grip);
    st.feed.Mask(&tc);
    for (int h = 0; h < 2; ++h)  // VR bug 2 round 3 (log): each hand's distance to its GT2 rim point (zone 0.23 m)
      st.zone_d[h] = valid[h] && gate == 0 ? std::sqrt(Gt2GrabZoneDist2(gs, tc, h)) : -1.0f;
    // C1: while no hand holds, GT2's idle wheel = the car's current steering (+4208 through the inverse of GT2's
    // output curve), so a grab after driving by stick starts there: no jump to 0 (SeedIdle no-ops while a hand holds;
    // an Update without a grab puts the angle back to 0 as GT2 does).
    if (cfg.grab_seed && gate == 0 && std::isfinite(steer))
      st.gt2.SeedIdle(Gt2SeedAngle(steer, gs), Gt2SeedSteering(steer));
    float out = 0.0f;
    const bool ran = st.feed.Step(st.gt2, tc, gs, gate == 0, (gate & (1u | 256u)) != 0, dt, cfg.gate_hold, &out) ==
                     kGt2Ran;
    if (phone_hand) st.feed.rearm[gta4_vr_carphone::kHand] = true;  // a grip still squeezed when it closes grabs nothing
    bool any = false;
    for (int h = 0; h < 2; ++h) {
      const bool held = st.gt2.Grabbed(h);
      if (held && !st.gt2_held[h]) {
        quest_xr::Pulse(h, 0.35f, 25);  // grab pulse (GT2 has no grab haptic)
        ++st.grabs;
        const bool first = !st.ride.pinned;
        st.ride.OnGrab(st.latched, st.use, st.flipped);  // VR bug 2: the first grab pins the ride's wheel
        if (first && st.ride.pinned && cfg.log > 0)
          __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                              "VR bug 2: ride wheel pinned (pin %d) veh=%08X c=(%.3f,%.3f,%.3f) r=%.3f use_c=(%.3f,%.3f,%.3f) "
                              "use_r=%.3f src=%s rimoff=%.3f/%.3f n=%u flip=%d mirrored=%d",
                              cfg.ride_pin, veh, st.latched.c.x, st.latched.c.y, st.latched.c.z, st.latched.r,
                              st.use.c.x, st.use.c.y, st.use.c.z, st.use.r, SourceName(pub.src), st.rim_off.radial,
                              st.rim_off.axial, st.rim_off.n, int(st.flipped), int(Gt2Mirrored(st.use)));
        // C1: one line per grab: the car's steering before it, GT2's angle / output on the grab frame (continuity).
        if (cfg.log > 0)
          __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                              "C1 grab h=%d steer=%.3f th=%.1f out=%.3f seed=%d own=%d thr=%.2f brk=%.2f", h, steer,
                              Gt2ThetaCw(st.gt2) / kDeg, out, cfg.grab_seed, int(own_grips),
                              anchored ? LoadF32(base, veh + 4200) : 0.0f, anchored ? LoadF32(base, veh + 4204) : 0.0f);
      }
      st.gt2_held[h] = held;  // kept through a freeze: the held grip stays masked from LB / RB
      any = any || held;
    }
    // Free hands with GT2 (gta4_vr_drive_gt2_hands.h): BAND = Gt2CanGrab; the haptic tick on entering GT2's grab
    // zone (0.23 m around the hand's 9 / 3 o'clock rim point; exit 0.25 m), once per entry, not while held; the held
    // hand's rim angle = its grab reference + GT2's Angle(), kept while GT2 is frozen behind the gate.
    bool tick_pulse[2] = {false, false};
    Gt2HandsStep(st.gt2, st.feed, gs, tc, ran, tick_on, st.use, local, valid, st.tick, st.gt2_rim, st.band, st.rim_ok,
                 st.rim_cw, tick_pulse);
    for (int h = 0; h < 2; ++h)
      if (tick_pulse[h]) quest_xr::Pulse(h, 0.20f, 12);
    any = any && ran;  // no override while the gate is closed (frozen or reset)
    if (st.test.active) {  // VR bug 2 drive test: who holds in each hold phase; the verdict at the end
      for (int h = 0; h < 2; ++h) {
        if (st.test.phase == kDtHold1 && st.gt2.Grabbed(h)) st.test.tally.grabbed1[h] = true;
        if (st.test.phase == kDtHold2 && st.gt2.Grabbed(h)) st.test.tally.grabbed2[h] = true;
      }
      if (st.test.phase == kDtDone) {
        const DriveTestTally& ta = st.test.tally;
        __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                            "VR bug 2 drive test %d: %s | first grab L%d R%d, re-grab L%d R%d | wheel moved %.1f cm, "
                            "radius %+.1f cm by the re-grab | grabs %u sign trips %u re-arms %u bad %d | ride_pin %d "
                            "sign_rearm %d pinned %d | upgrade %d re-pinned %d (re-grab at %s)",
                            st.test.run, ta.Pass() ? "PASS" : "FAIL", int(ta.grabbed1[0]), int(ta.grabbed1[1]),
                            int(ta.grabbed2[0]), int(ta.grabbed2[1]), ta.moved_cm, ta.dr_cm, st.grabs - st.test.grabs0,
                            st.sign_trips - st.test.trips0, st.sign_rearms - st.test.rearms0, int(st.watch.bad),
                            cfg.ride_pin, cfg.sign_rearm, int(st.ride.pinned), cfg.ride_upgrade,
                            int(ta.upgraded), ta.upgraded ? "the upgraded wheel" : "w0");
        st.test.active = false;
      }
    }
    st.holding = any;
    st.gt2_theta = Gt2ThetaCw(st.gt2);
    st.s = any ? out : 0.0f;
    st.left_x = any ? PadPrecomp(out) : 0.0f;
  } else if (!st.solver.Holding()) {
    // SyncTheta: the wheel follows the game's steering, so a grab while the car re-centres does not snap.
    if (std::isfinite(steer)) st.solver.Sync(SyncTheta(steer, op), sp);
    st.smooth.y = std::isfinite(steer) ? std::clamp(-steer, -1.0f, 1.0f) : 0.0f;
    st.s = 0.0f;
    st.left_x = 0.0f;
    st.holding = false;
  } else {
    st.solver.Update(st.use, local, sp);
    st.s = st.smooth.Step(ShapeSteer(st.solver.theta, op), dt, op.sens);
    st.left_x = PadPrecomp(st.s);
    st.holding = true;
  }
  // The held hands' clock angles on the rim after this frame's solve (ref + theta; a short spoke keeps the last).
  // solver only: with GT2 (solver 0) Gt2HandsStep above set them (grab reference + GT2's Angle()).
  for (int h = 0; h < 2 && !gt2_solver; ++h) {
    if (gate != 0 || !st.latch[h].held) {
      st.rim_ok[h] = false;
      continue;
    }
    float cw = 0.0f;
    if (HandRimAngle(st.solver, h, st.use, local[h], &cw, sp)) {
      st.rim_cw[h] = cw;
      st.rim_ok[h] = true;
    }
  }
  const bool grab_l = gt2_solver ? st.gt2_held[0] : st.latch[0].held;
  const bool grab_r = gt2_solver ? st.gt2_held[1] : st.latch[1].held;
  const float theta = gt2_solver ? st.gt2_theta : st.solver.theta;
  const uint32_t flags = (grab_l ? quest_xr::kDriveGrabL : 0u) | (grab_r ? quest_xr::kDriveGrabR : 0u) |
                         (st.band[0] ? quest_xr::kDriveBandL : 0u) | (st.band[1] ? quest_xr::kDriveBandR : 0u) |
                         (cfg.hb == 1 ? quest_xr::kDriveHandbrakeLB : cfg.hb == 2 ? quest_xr::kDriveHandbrakeRB : 0u) |
                         (own_grips ? quest_xr::kDriveOwnGrips : 0u) |
                         (!gta4_vr_carphone::ButtonsToPhone() ? 0u
                          : quest_xr::kDrivePhone | (gta4_vr_carphone::g_call.load(std::memory_order_relaxed) ? quest_xr::kDrivePhoneCall : 0u));
  static BikeBars bars;
  if (kind == kVehBike && cfg.mode && first_person && control && driver && anchored && !menu &&
      pub.vehicle == veh && pub.bike_ms && SteadyMs() - pub.bike_ms < 200 &&
      g_driver_seated.load(std::memory_order_relaxed) && !g_driver_driveby.load(std::memory_order_relaxed)) {
    V p[2]{}, rx{}, ry{};
    unsigned valid = 0;
    for (int h=0; h<2; ++h) if (hands.valid[h]) {
      p[h] = ToLocal(anchor,{hands.pos[h][0],hands.pos[h][1],hands.pos[h][2]});
      if (SaneLocal(p[h])) valid |= 1u << h;
      if (h) {
        rx = ToLocalDir(anchor,{hands.x[h][0],hands.x[h][1],hands.x[h][2]});
        ry = ToLocalDir(anchor,{hands.y[h][0],hands.y[h][1],hands.y[h][2]});
      }
    }
    const unsigned old = bars.vehicle == veh ? bars.band : 0;
    const float bike = bars.Step(veh,pub.hand,p,st.grip,valid,rx,ry,quest_xr::menu::Setting("bike_gas",0) == 1);
    for (int h=0; h<2; ++h) if (bars.band & ~old & (1u<<h)) quest_xr::Pulse(h,.2f,12);
    const uint32_t bike_flags = bars.held | (bars.band << 2) | quest_xr::kDriveOwnGrips | (flags & (quest_xr::kDrivePhone | quest_xr::kDrivePhoneCall)) |
        (bars.lean < 0 ? quest_xr::kBikeLeanBack : bars.lean > 0 ? quest_xr::kBikeLeanForward : 0u) |
        (uint32_t(bars.throttle*255.f+.5f) << quest_xr::kBikeGasShift);
    quest_xr::SetDriveOverride(bars.held != 0, PadPrecomp(bike), bike_flags);
  } else {
    bars = {};
    quest_xr::SetDriveOverride(st.holding, st.left_x, flags);
  }

  // ---- free hands state for the arm IK (gta4_vr_ik.cpp) -------------------------------------------------------------
  {
    FreeHandsIk ik;
    // only seated (no enter / exit task: the door, exit and seat-shuffle clips keep their arms) and not in a drive-by
    // (the weapon hand). Per arm, gta4_vr_ik.cpp also leaves an arm to the clip when the clip's hand is off the wheel
    // (phone, look-back): ClipGate.
    const bool want = cfg.mode && free_on && first_person && control && anchored && driver && kind == kVehCar;
    const bool seated = g_driver_seated.load(std::memory_order_relaxed);
    const bool driveby = g_driver_driveby.load(std::memory_order_relaxed);
    if (want && !seated) ++st.unseated;
    if (want && driveby) ++st.driveby;
    ik.active = FreeHandsActive(want, seated, driveby, &ik.handover);
    // The phone in the hand where the free hands are off (passenger, bike, boat, helicopter, VR DRIVE OFF): only that arm
    // follows its controller, the other stays the clip's. (g_prop is set only while seated.)
    const bool phone_arm = phone_hand && !want && hands_menu != 0 && first_person && control && anchored;
    if (phone_arm) {
      ik.active = true;
      ik.handover = false;
    }
    if (ik.active) {
      ik.vehicle = veh;
      ik.wheel_ok = !(gate & (128u | 256u)) && st.latched.valid;
      ik.wheel = st.latched;
      ik.rim.axial_m = cfg.rim_axial;
      ik.rim.outward_m = cfg.rim_out;
      ik.rim.pitch = cfg.rim_pitch;
      ik.rim.fit_point = cfg.fit_point;
      ik.rim.knuckle_len = pub.knuckle_len;
      ik.rim_pose = cfg.rim_pose;
      ik.open = cfg.open;
      ik.ramp_s = cfg.ramp_s;
      ik.arm_ramp_s = cfg.arm_ramp_s;
      ik.arm_grace_s = cfg.arm_grace_s;
      ik.clip_gate = cfg.clip_gate;
      ik.rim_follow = cfg.rim_follow;
      // The socket's wheel angle (GT2: Gt2ThetaCw after this frame's Update, kept through a freeze; solver: its theta),
      // the socket / roll / car-only IK switches, the model's neutral clip hands.
      ik.rim_socket = cfg.rim_socket;
      ik.rim_roll = cfg.rim_roll;
      ik.theta_cw = theta;
      ik.ik_solver = cfg.ik_solver;
      ik.ik_roll = cfg.ik_roll;
      ik.pole_target = cfg.pole_target;
      if (pub.vehicle == veh) ik.neutral = pub.neutral;
      for (int h = 0; h < 2; ++h) {
        ik.held[h] = gt2_solver ? st.gt2.Grabbed(h) : st.latch[h].held;  // GT2: its Grabbed(h) (kept through a freeze)
        ik.rim_ok[h] = st.rim_ok[h];
        ik.rim_cw[h] = st.rim_cw[h];
        ik.grip[h] = st.grip[h];
        if (phone_hand && h == gta4_vr_carphone::kHand) ik.grip[h] = PhoneGrip();  // fingers around it, not the open hand
        if (!hands.valid[h] || (phone_arm && h != gta4_vr_carphone::kHand)) continue;
        ik.pos[h] = ToLocal(anchor, {hands.pos[h][0], hands.pos[h][1], hands.pos[h][2]});
        ik.x[h] = ToLocalDir(anchor, {hands.x[h][0], hands.x[h][1], hands.x[h][2]});
        ik.y[h] = ToLocalDir(anchor, {hands.y[h][0], hands.y[h][1], hands.y[h][2]});
        ik.z[h] = ToLocalDir(anchor, {hands.z[h][0], hands.z[h][1], hands.z[h][2]});
        ik.pose_ok[h] = SaneLocal(ik.pos[h]);
      }
    }
    ik.ms = SteadyMs();
    std::lock_guard<std::mutex> lock(g_hands_ik_mutex);
    g_hands_ik = ik;
  }

  // ---- P0 discovery log (W2 fit, W3 steer response, W5 handling+132 / +4220, W8 zeroing gates) --------------------------
  if (cfg.log <= 0 || !veh || !anchored) return;
  const uint32_t handling = LoadU32(base, veh + 3512);
  const bool hok = GuestPointer(handling);
  const float bias = LoadF32(base, veh + 4212), s4216 = LoadF32(base, veh + 4216), r4220 = LoadF32(base, veh + 4220);
  const float thr = LoadF32(base, veh + 4200), brk = LoadF32(base, veh + 4204);
  if (cfg.log >= 2) {
    __android_log_print(ANDROID_LOG_WARN, "GTA4WheelF",
                        "t=%.3f lx=%.3f s=%.3f th=%.2f steer=%.4f bias=%.4f s4216=%.4f thr=%.3f brk=%.3f grab=%d%d",
                        std::chrono::duration<double>(now.time_since_epoch()).count(), st.left_x, st.s,
                        theta / kDeg, steer, bias, s4216, thr, brk, int(grab_l), int(grab_r));
  }
  if (now < st.next_log) return;
  st.next_log = now + std::chrono::seconds(1);
  const Wheel& w = pub.wheel;
  const FitStats& fs = pub.stats;
  // What the arm IK did with each arm (0 animated, 1 controller, 2 rim from the clip's hand, 3 rim synthetic, 4 rim
  // design) and how open the hand was.
  CarIkStats ik_st;
  Gta4VrIkCarStats(&ik_st);
  bool free_active = false;
  {
    std::lock_guard<std::mutex> lock(g_hands_ik_mutex);
    free_active = g_hands_ik.active;
  }
  __android_log_print(
      ANDROID_LOG_WARN, "GTA4Wheel",
      "model=%08X src=%s n=%d lockn=%d/%d used=%d c=(%.3f,%.3f,%.3f) r=%.3f nrm=(%.3f,%.3f,%.3f) tilt=%.1f spread=%.4f "
      "plane=%d phi=%.1f nphi=%d klen=%.3f flip=%d head=(%.3f,%.3f,%.3f) hL=(%.3f,%.3f,%.3f) hR=(%.3f,%.3f,%.3f) "
      "seat=%.1fs | wristL=%.3f/%.3f wristR=%.3f/%.3f rawL=%.3f/%.3f rawR=%.3f/%.3f grip_mode=%d | steer=%.3f "
      "bias=%.3f s4216=%.3f lock=%.3f hflag=%X r4220=%.3f thr=%.2f brk=%.2f f3844=%02X f3846=%02X t709=%d zero=%d "
      "pc=%u/%u | s=%.3f th=%.1f grabL=%d grabR=%d bandL=%d bandR=%d gripL=%.2f gripR=%.2f lx=%.3f feed=A solver=%s | "
      "gate=%X "
      "drv=%d ctl=%d kind=%d fp=%d | fit seen=%u ok=%u notdrv=%u settle=%u warm=%u unstable=%u span=%u steer=%u "
      "cached=%zu | grabs=%u reseats=%u slips=%u holds=%u leaves=%u/%u hb=%d | sign_bad=%d ok=%u inv=%u | "
      "fit_point=%d rimoff=%.3f/%.3f n=%u use_r=%.3f gfrz=%d freezes=%u resumes=%u resets=%u hold=%.2f | free=%d "
      "arms=%d%d open=%.2f/%.2f rim=%d%d cw=%.0f/%.0f ticks=%u/%u band=%.2f/%.2f | armw=%.2f/%.2f clip=%d%d "
      "clipoff=%u/%u armhold=%u div=%.0f/%.0f unseated=%u dby=%u follow=%d | sock=%.0f/%.0f sockdev=%.0f/%.0f "
      "twist=%.0f/%.0f nrmhand=%d socket=%d pose=%d roll=%.2f iksolver=%d ikroll=%.2f pole=%d cgate=%d | own=%d seed=%d",
      pub.model, SourceName(pub.src), fs.n, fs.n_lock[0], fs.n_lock[1], fs.used, w.c.x, w.c.y, w.c.z, w.r, w.axis.x,
      w.axis.y, w.axis.z, fs.tilt_deg, fs.spread, int(fs.plane), fs.phi_deg, fs.n_phi, pub.knuckle_len, int(st.flipped),
      pub.head.x, pub.head.y, pub.head.z, pub.hand[0].x, pub.hand[0].y, pub.hand[0].z, pub.hand[1].x, pub.hand[1].y,
      pub.hand[1].z, pub.since_seat, st.dev_wrist[0][0], st.dev_wrist[0][1], st.dev_wrist[1][0], st.dev_wrist[1][1],
      st.dev_grip[0][0], st.dev_grip[0][1], st.dev_grip[1][0], st.dev_grip[1][1], cfg.grip, steer,
      bias, s4216, hok ? LoadF32(base, handling + 132) : 0.0f, hok ? LoadU32(base, handling + 240) : 0u, r4220, thr,
      brk, f3844, f3846, t709, zero, ped ? unsigned(base[ped + 528]) : 0u, ped ? unsigned(base[ped + 529]) : 0u, st.s,
      theta / kDeg, int(grab_l), int(grab_r), int(st.band[0]), int(st.band[1]), st.grip[0], st.grip[1], st.left_x,
      gt2_solver ? "gt2" : "m32", gate, int(driver), int(control), kind, int(first_person), pub.seen,
      pub.rejects[kFitOk], pub.rejects[kFitNotDriver], pub.rejects[kFitSettle], pub.rejects[kFitWarmup],
      pub.rejects[kFitUnstable], pub.rejects[kFitSpan], pub.rejects[kFitSteer], pub.cached_models, st.grabs,
      st.solver.reseats, st.solver.slips, st.solver.holds, st.latch[0].leaves, st.latch[1].leaves, cfg.hb,
      int(st.watch.bad), st.watch.oks, st.watch.inverted, cfg.fit_point, st.rim_off.radial, st.rim_off.axial,
      st.rim_off.n, st.use.r, int(st.feed.frozen), st.feed.freezes, st.feed.resumes, st.feed.resets, cfg.gate_hold,
      int(free_active), ik_st.mode[0], ik_st.mode[1], ik_st.open[0], ik_st.open[1], int(st.rim_ok[0]), int(st.rim_ok[1]),
      st.rim_cw[0] / kDeg, st.rim_cw[1] / kDeg, st.tick[0].ticks, st.tick[1].ticks, gt2_solver ? kGt2GrabZone : band.radial,
      gt2_solver ? kGt2GrabZone : band.axial, ik_st.w[0], ik_st.w[1], ik_st.clip[0], ik_st.clip[1], ik_st.clip_off[0],
      ik_st.clip_off[1], ik_st.hold_frames, ik_st.div_deg[0], ik_st.div_deg[1], st.unseated, st.driveby, cfg.rim_follow,
      ik_st.sock_deg[0], ik_st.sock_deg[1], ik_st.sockdev_deg[0], ik_st.sockdev_deg[1], ik_st.twist_deg[0],
      ik_st.twist_deg[1], int(pub.neutral.ok), cfg.rim_socket, cfg.rim_pose, cfg.rim_roll, cfg.ik_solver, cfg.ik_roll,
      cfg.pole_target, cfg.clip_gate, int(own_grips), cfg.grab_seed);
  // VR bug 2: its own line (__android_log_print formats into 1024 bytes; the line above is longer): the ride's pinned
  // wheel vs this second's fit publish, the grab count and the watchdog's trips / re-arms.
  __android_log_print(ANDROID_LOG_WARN, "GTA4Wheel",
                      "ride pin=%d pinned=%d pins=%u kept=%u up=%d rank=%d/%d upgrades=%u use_c=(%.3f,%.3f,%.3f) "
                      "use_r=%.3f pub_c=(%.3f,%.3f,%.3f) pub_r=%.3f src=%s | grabs=%u gL=%d gR=%d gripL=%.2f gripR=%.2f | sign rearm=%d bad=%d trips=%u "
                      "rearms=%u gate=%X | r3 guard=%d/%d/%d flip=%d eyeflip=%d mirrored=%d zone=%.3f/%.3f plane_ref=%d "
                      "dot=%.3f tilt=%.1f refusals=%u cache_drop=%u pin_refused=%u (%s)",
                      cfg.ride_pin, int(st.ride.pinned), st.ride.pins, st.ride.kept, cfg.ride_upgrade, st.ride.rank,
                      WheelSourceRank(pub.src, pub.stats.plane), st.ride.upgrades, st.use.c.x, st.use.c.y, st.use.c.z,
                      st.use.r, w.c.x, w.c.y, w.c.z, w.r, SourceName(pub.src), st.grabs, int(grab_l), int(grab_r),
                      st.grip[0], st.grip[1], cfg.sign_rearm, int(st.watch.bad), st.sign_trips, st.sign_rearms, gate,
                      cfg.plane_guard, cfg.axis_vehicle, cfg.pin_guard, int(st.flipped), int(st.eye_flip),
                      int(st.use.valid && Gt2Mirrored(st.use)), st.zone_d[0], st.zone_d[1], pub.stats.plane_refused,
                      pub.stats.refused_dot, pub.stats.refused_tilt_deg, pub.plane_refusals, pub.cache_refusals,
                      st.ride.refused, kRideRefuseNames[st.ride.last_refuse]);
}
