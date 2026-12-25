// Pure on-foot locomotion logic, no guest memory.
// Host-tested by quest/vr/tests/vr_loco_tests.cpp (bash quest/vr/tests/run_vr_body_tests.sh).
//
//  - yaw conventions: the VR view yaw uses front (cos y, sin y); the ped heading (CPed+2544/+2548) front
//    (-sin h, cos h) (gta4_vr_camera.cpp Locomotion): h = y - pi/2;
//  - SpeedCurve: RDR1 VrLocomotion.h stick curve shape (walk 0.5 -> 1.6 m/s up to 0.65 deflection, run 1.6 -> 3.6
//    m/s, flat 5.5 m/s sprint while the game's own sprint is active), but with the GAME's dead zone 0.25
//    (sub_828CAD78) instead of RDR1's 0.15: StickMoving (H1 turn, H2 drive / release) and SpeedCurve > 0 use one
//    threshold, so a light touch never slides the ped in its idle pose;
//  - VelocityRamp: first-order approach (tau 0.045 s, the earlier port Locomotion.h), seeded from the game's velocity, snaps
//    to 0 under 0.01 m/s;
//  - ReleaseWindow: neutral stick keeps a zero target for 0.40 s (RDR1 releaseSeconds), then transparent;
//  - Gate: the H1 (heading) and H2 (velocity) gates with a reason bit per closing input; H1Allows (which bits still
//    allow the standing follow / the moving turn); H1Live (the camera hook leaves the body to H1 only while it runs);
//  - HeadFlatLocal / HeadLatch: the head's flat forward that survives looking straight down, latched for 1 s;
//  - AnimRotationRan / RotateXY: H1's restore after sub_822FAFA8's anim-rotation branch;
//  - BodyTurn: the body-heading rate limiter moved out of the camera hook (720 / 270 deg/s, 45 / 5 deg follow
//    hysteresis), identical arithmetic;
//  - GuestHeadingStep: sub_822FAFA8's sign-gated heading step (gen 16.cpp:40913-41086) replicated, to prove that
//    +2544 == +2548 gives a zero step (and when it does not: the mb+80 & 0x800 path);
//  - GuestClampDv / ClampDvXY: sub_824138D0's |dv| <= a*dt clamp (27.cpp:18044-18235) and the H3 XY-only form.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gta4_vr_loco {

constexpr float kPi = 3.14159265358979f;
inline float WrapPi(float a) { return std::remainder(a, 2.0f * kPi); }

struct V2 {
  float x = 0.0f, y = 0.0f;
};
struct V3 {
  float x = 0.0f, y = 0.0f, z = 0.0f;
};
inline float Len(V2 v) { return std::sqrt(v.x * v.x + v.y * v.y); }

// ---- yaw conventions --------------------------------------------------------------------------------
inline float ViewYawToPedHeading(float view_yaw) { return WrapPi(view_yaw - 0.5f * kPi); }
inline float PedHeadingToViewYaw(float heading) { return WrapPi(heading + 0.5f * kPi); }
inline V2 ViewFront(float view_yaw) { return {std::cos(view_yaw), std::sin(view_yaw)}; }
inline V2 PedFront(float heading) { return {-std::sin(heading), std::cos(heading)}; }
// The ped heading that faces world direction d (gta4_vr_camera.cpp: atan2(-dir.x, dir.y)).
inline float DirToPedHeading(V2 d) { return std::atan2(-d.x, d.y); }

// Head-relative stick in the world: forward = the head's flattened forward (view convention yaw), right =
// (f.y, -f.x) as in the camera hook. The result's length is the stick's (not normalised).
inline V2 StickToWorld(float head_yaw, float lx, float ly) {
  const V2 f = ViewFront(head_yaw);
  const V2 r{f.y, -f.x};
  return {r.x * lx + f.x * ly, r.y * lx + f.y * ly};
}

// ---- speed --------------------------------------------------------------------------------------------
struct SpeedParams {
  float deadzone = 0.25f;  // = the game's own stick dead zone (sub_828CAD78) and the camera hook's moving test
  float walk_min = 0.5f, walk_max = 1.6f, walk_edge = 0.65f;
  float run_max = 3.6f;
  float sprint = 5.5f;
};
// m/s for a stick magnitude (clamped to 1); `scale` = MOVE SPEED (1.0 = 100 %).
inline float SpeedCurve(float magnitude, bool sprint, float scale = 1.0f, const SpeedParams& p = SpeedParams{}) {
  const float m = std::clamp(magnitude, 0.0f, 1.0f);
  if (!(m >= p.deadzone)) return 0.0f;
  float v;
  if (sprint) {
    v = p.sprint;
  } else if (m <= p.walk_edge) {
    v = p.walk_min + (m - p.deadzone) / (p.walk_edge - p.deadzone) * (p.walk_max - p.walk_min);
  } else {
    v = p.walk_max + (m - p.walk_edge) / (1.0f - p.walk_edge) * (p.run_max - p.walk_max);
  }
  return v * scale;
}

// GTA IV gait (headset E5, drive_loco_check: full stick without A = the game's walk, native +2528 = 1.74 m/s; the
// RDR1 run band 3.6 m/s at full stick slid the feet of a walking animation 2x): the stick spans the walk only (0.5
// m/s at the dead zone -> 1.75 m/s at full deflection); the game's own run / sprint (A) is taken from its +2528
// (GaitSpeed), so the animation always matches the speed. Direction and start / stop stay ours.
inline SpeedParams Gta4Gait() {
  SpeedParams p;
  p.walk_min = 0.5f;
  p.walk_max = 1.75f;
  p.walk_edge = 1.0f;
  p.run_max = 1.75f;
  return p;
}
// The speed to drive: the stick's (`curve`), or the game's own when its animation runs faster than a walk
// (native > walk_max * 1.25: A-run / sprint), whichever is larger.
inline float GaitSpeed(float curve, float native, const SpeedParams& p = Gta4Gait()) {
  if (!std::isfinite(native)) return curve;
  return native > p.walk_max * 1.25f ? std::max(curve, native) : curve;
}

// ---- VR parity C5 (A3): LOCOMOTION FREE RDR1 (debug.gta4.vr_loco 3) ------------------------------------------------
// RDR1 vr/VrLocomotion.h:126-139 (native/src), ported verbatim: radial dead zone 0.15 renormalised m = (|stick| - 0.15)
// / 0.85 (clamped to 1); walk band m <= 0.65: 0.5 -> 1.6 m/s; run band 1.6 -> 3.6 m/s; the game's sprint in the run
// band = 5.5 m/s; instant start / stop (no ramp: VelocityRamp tau 0).
// GTA IV glue (E5 lesson: 3.6 m/s over a WALK animation slid the feet 2x): the stick's run band asks the game for its
// run (pad A held: RunHold, gta4_vr_actions_logic.h; under CONTROLS GAME GameRunHold), and Rdr1GaitSpeed keeps the
// speed under the game's walk while its animation still walks, and never below the game's own speed once it runs /
// sprints. The game's own stick dead zone (0.25 per axis, sub_822B7958 / sub_828CAD78) is lifted to RDR1's radial 0.15
// on the stick the game sees (quest_stick_lift.h, larger axis to 0.27), so the walk animation starts where we start
// moving.
constexpr float kRdr1DeadZone = 0.15f, kRdr1WalkBandEnd = 0.65f;
constexpr float kRdr1WalkMin = 0.5f, kRdr1Walk = 1.6f, kRdr1Run = 3.6f, kRdr1Sprint = 5.5f;
inline float Rdr1StickSpeed(float magnitude, bool sprint) {
  if (!std::isfinite(magnitude) || magnitude < kRdr1DeadZone) return 0.f;
  float m = (magnitude - kRdr1DeadZone) / (1.f - kRdr1DeadZone);
  if (m > 1.f) m = 1.f;
  if (m <= kRdr1WalkBandEnd) return kRdr1WalkMin + (kRdr1Walk - kRdr1WalkMin) * (m / kRdr1WalkBandEnd);
  if (sprint) return kRdr1Sprint;
  return kRdr1Walk + (kRdr1Run - kRdr1Walk) * ((m - kRdr1WalkBandEnd) / (1.f - kRdr1WalkBandEnd));
}
// The raw stick magnitude where RDR1's walk band ends (m = 0.65): 0.15 + 0.65 * 0.85 = 0.7025.
constexpr float kRdr1WalkEdgeRaw = kRdr1DeadZone + kRdr1WalkBandEnd * (1.f - kRdr1DeadZone);
// StickMoving / the release window at RDR1's dead zone (one threshold with Rdr1StickSpeed > 0).
inline SpeedParams Rdr1MoveParams() {
  SpeedParams p;
  p.deadzone = kRdr1DeadZone;
  return p;
}
// `curve` = Rdr1StickSpeed * MOVE SPEED; `native` = the game's own |+2528| at substep 0; `walk_cap` = the game's walk
// (Gta4Gait().walk_max = 1.75 m/s, E5) * MOVE SPEED. The game runs / sprints (native > 1.25 * its walk, as GaitSpeed):
// max(curve, native). Otherwise its animation walks: min(curve, walk_cap) (no 2x slide while the run starts).
inline float Rdr1GaitSpeed(float curve, float native, float walk_cap) {
  const float run_seen = Gta4Gait().walk_max * 1.25f;
  if (std::isfinite(native) && native > run_seen) return std::max(curve, native);
  return std::min(curve, walk_cap);
}
// Ramp time constant per mode: FREE 0.045 s (the earlier port Locomotion.h), FREE RDR1 0 (RDR1: instant start / stop).
inline float RampTau(int mode) { return mode == 3 ? 0.0f : 0.045f; }

// The one "is the stick moving" test: H1's moving turn, H2's drive / release and SpeedCurve > 0 all agree.
inline bool StickMoving(float lx, float ly, const SpeedParams& p = SpeedParams{}) {
  const float m = std::min(std::sqrt(lx * lx + ly * ly), 1.0f);
  return m >= p.deadzone;
}

// The game's sprint, seen in its own +2528 at the first substep (E5 measures the real signature): on above
// `on_ms`, off below 0.85 of it.
inline bool SprintLatch(bool was, float native_speed, float on_ms) {
  return was ? native_speed >= 0.85f * on_ms : native_speed >= on_ms;
}

// ---- velocity ramp ---------------------------------------------------------------------------------------
struct VelocityRamp {
  bool seeded = false;
  V2 v;
  void Reset() { seeded = false, v = {}; }
  void Seed(V2 game_velocity) {
    v = game_velocity;
    if (!std::isfinite(v.x) || !std::isfinite(v.y)) v = {};
    seeded = true;
  }
  V2 Update(V2 target, float dt, float tau = 0.045f) {
    if (!seeded) Seed({});
    const float k = tau > 0.0f ? 1.0f - std::exp(-std::max(dt, 0.0f) / tau) : 1.0f;
    v.x += (target.x - v.x) * k;
    v.y += (target.y - v.y) * k;
    if (target.x == 0.0f && target.y == 0.0f && Len(v) < 0.01f) v = {};
    return v;
  }
};

// ---- release window --------------------------------------------------------------------------------------
enum class Drive { kTransparent = 0, kDrive = 1, kRelease = 2 };
struct ReleaseWindow {
  bool engaged = false;
  float left = 0.0f;
  void Reset() { engaged = false, left = 0.0f; }
  Drive Update(bool neutral, float dt, float window_s) {
    if (!neutral) {
      engaged = true;
      left = window_s;
      return Drive::kDrive;
    }
    if (!engaged) return Drive::kTransparent;
    left -= std::max(dt, 0.0f);
    if (left > 0.0f) return Drive::kRelease;
    Reset();
    return Drive::kTransparent;
  }
};

// ---- gate ----------------------------------------------------------------------------------------------------
enum GateBit : uint32_t {
  kGateOff = 1u << 0,           // debug.gta4.vr_loco 0
  kGateCamera = 1u << 1,        // camera hook not publishing a fresh on-foot head-relative view
  kGateFirstPerson = 1u << 2,   // not first person
  kGateOnFoot = 1u << 3,        // in a vehicle / ragdoll / air / water (cheats tick g_on_foot)
  kGateControl = 1u << 4,       // no player control (cutscene, script)
  kGateMenu = 1u << 5,          // VR menu open
  kGateNativeHold = 1u << 6,    // sub_822FAFA8 would hold the heading itself (tasks 241/254/210, ped+104 path)
  kGateClimb = 1u << 7,         // mb+80 & 0x02000000 (dv.z kept: climb / ladder / vault, E3)
  kGateHeadInvalid = 1u << 8,   // head looking straight up / down (no flat forward)
  kGateH1Only = 1u << 9,        // H2: vr_loco 1
  kGateGroundVehicle = 1u << 10,  // H2: standing on a vehicle (ped+2560 type 2)
  kGateStale = 1u << 11,        // H2: sub_822FAFA8 did not run for the player in this update
  // player states whose movement belongs to a task (the TU8 natives' own tests, read in H1).
  kGateClimbing = 1u << 12,     // IS_PED_CLIMBING: task 254 or 287 (sub_825C1C18)
  kGateCover = 1u << 13,        // IS_PED_IN_COVER: task 1054 (sub_825BE450)
  kGateEnterCar = 1u << 14,     // IS_CHAR_GETTING_IN_TO_A_CAR's task 734 (sub_825BF0C8), from the walk to the door
  kGateDucking = 1u << 15,      // IS_CHAR_DUCKING: *(mb+60) in 53/54/55/57 (sub_822F03C0 -> sub_82413640)
  kGateTargetting = 1u << 16,   // IS_PLAYER_TARGETTING_ANYTHING (cheats tick, 20 Hz)
};
// Bits that still allow H1's standing body-follow (crouched: the game moves, the body may still follow the head),
// and bits that still allow H1's moving turn and H2 (the head looks straight down: the latched head yaw steers).
constexpr uint32_t kGateStandingOk = kGateDucking;
constexpr uint32_t kGateMovingOk = kGateHeadInvalid;
struct GateIn {
  int mode = 0;
  bool camera_on = false, first_person = false, on_foot = false, player_control = false, menu_open = false;
  bool native_hold = false, climb = false, head_valid = false;
  bool ground_vehicle = false, h1_fresh = false;
  bool climbing = false, cover = false, entering_car = false, ducking = false, targetting = false;
  bool leaving_car = false;  // task 738 (read by TaskStates; the body yaw gate only, H1 / H2 unchanged)
};
inline uint32_t GateH1(const GateIn& g) {
  uint32_t m = 0;
  if (g.mode < 1) m |= kGateOff;
  if (!g.camera_on) m |= kGateCamera;
  if (!g.first_person) m |= kGateFirstPerson;
  if (!g.on_foot) m |= kGateOnFoot;
  if (!g.player_control) m |= kGateControl;
  if (g.menu_open) m |= kGateMenu;
  if (g.native_hold) m |= kGateNativeHold;
  if (g.climb) m |= kGateClimb;
  if (!g.head_valid) m |= kGateHeadInvalid;
  if (g.climbing) m |= kGateClimbing;
  if (g.cover) m |= kGateCover;
  if (g.entering_car) m |= kGateEnterCar;
  if (g.ducking) m |= kGateDucking;
  if (g.targetting) m |= kGateTargetting;
  return m;
}
// H1 writes the heading when nothing closes it, except the bits the current case tolerates.
inline bool H1Allows(uint32_t h1_mask, bool moving) {
  return (h1_mask & ~(moving ? kGateMovingOk : kGateStandingOk)) == 0;
}
// H2 = the moving case of H1 (head-invalid tolerated: the latched yaw steers) plus its own inputs.
inline uint32_t GateH2(const GateIn& g) {
  uint32_t m = GateH1(g) & ~kGateMovingOk;
  if (g.mode == 1) m |= kGateH1Only;
  if (g.ground_vehicle) m |= kGateGroundVehicle;
  if (!g.h1_fresh) m |= kGateStale;
  return m;
}
// The runtime form: H2 (every substep) takes H1's mask from substep 0 and re-checks what can change between
// substeps (the mode, the climb bit, the ground entity, the update stamp). Equal to GateH2 for the same inputs.
inline uint32_t GateH2FromH1(uint32_t h1_mask, int mode, bool climb_now, bool ground_vehicle, bool h1_fresh) {
  uint32_t m = h1_mask & ~kGateMovingOk;
  if (mode < 1) m |= kGateOff;
  if (mode == 1) m |= kGateH1Only;
  if (climb_now) m |= kGateClimb;
  if (ground_vehicle) m |= kGateGroundVehicle;
  if (!h1_fresh) m |= kGateStale;
  return m;
}
// sub_822FB648 runs per physics substep (r6 = substep index; 16.cpp:41682-41688 calls sub_822FAFA8 only at index
// 0, and sub_824138D0 via sub_822F1288 at every index): H2 call `index_since_h1` (0 = the call right after H1)
// belongs to the same update while it is below the substep count (*(0x82AA4578), clamped 1..16).
inline bool H1Fresh(bool h1_seen, uint32_t index_since_h1, uint32_t substeps) {
  const uint32_t n = std::clamp<uint32_t>(substeps, 1u, 16u);
  return h1_seen && index_since_h1 < n;
}
// The camera hook hands the body heading to H1 only while H1 runs for the player: sub_822FB648 skips
// sub_822FAFA8 for a ped at rest (ped+572 bit 31, ped+2560, r5; 16.cpp:41650-41668), and then the camera hook's
// own heading code must keep BODY FOLLOWS HEAD working. `last_ms` 0 = never.
inline bool H1Live(int64_t now_ms, int64_t last_ms, int64_t window_ms = 100) {
  return last_ms > 0 && now_ms >= last_ms && now_ms - last_ms < window_ms;
}
// IS_CHAR_DUCKING (sub_822F03C0 -> sub_82413640 on *(mb+60)).
inline bool IsDuckingState(int32_t state) { return state == 53 || state == 54 || state == 55 || state == 57; }

// ---- LOCO-BACKWARD: the visible body yaw gate ------------------------------
// RDR1 VrBody.h:19-20 gates the body (native pose, weights ramp 0.2 s): ragdoll / NM, mounted / attached, ledge /
// ladder, cover, cutscene, dead, not on foot, vehicle. GTA IV's sources, read by the camera hook EVERY frame (never
// g_h1_mask: H1 is not called for a ped at rest, sub_822FB648, and kGateStale is H2's): IS_PLAYER_TARGETTING_ANYTHING
// (cheats tick), IS_PED_IN_COVER (task 1054), IS_PED_CLIMBING (task 254 / 287) and the climb / ladder / vault bit
// (mb+80 & 0x02000000), IS_CHAR_GETTING_IN_TO_A_CAR (task 734) and the get-out task 738, IS_PLAYER_CONTROL_ON
// (cutscenes, scripts), the VR menu,
// IS_PED_RAGDOLL (*(ped+1800) == 6, sub_825C72C8), GET_CHAR_HEALTH (*(ped+484) <= 0, sub_825CDB50) and IS_CHAR_DEAD (the
// cheats tick publishes no ped then), IS_CHAR_SWIMMING (cheats tick, 20 Hz), the vehicle bit CPed+572 & 0x20000000 (this
// frame), first person. Ducking and the air (a jump) do NOT close it (g_on_foot, which also drops in the air, is not used).
enum BodyGateBit : uint32_t {
  kBodyGateOff = 1u << 0,          // debug.gta4.vr_body_yaw 0
  kBodyGateNoPed = 1u << 1,        // no player ped (IS_CHAR_DEAD in the cheats tick, or none)
  kBodyGateFirstPerson = 1u << 2,  // not first person
  kBodyGateSwimming = 1u << 3,     // IS_CHAR_SWIMMING (cheats tick, 20 Hz)
  kBodyGateVehicle = 1u << 4,      // CPed+572 & 0x20000000 (in a vehicle now)
  kBodyGateControl = 1u << 5,      // no player control (cutscene, script)
  kBodyGateMenu = 1u << 6,         // VR menu open
  kBodyGateTargetting = 1u << 7,   // IS_PLAYER_TARGETTING_ANYTHING (aiming: the game turns the ped to the target)
  kBodyGateCover = 1u << 8,        // task 1054
  kBodyGateClimbing = 1u << 9,     // task 254 / 287
  kBodyGateClimb = 1u << 10,       // mb+80 & 0x02000000 (climb / ladder / vault)
  kBodyGateEnterCar = 1u << 11,    // task 734
  kBodyGateRagdoll = 1u << 12,     // *(ped+1800) == 6 (natural motion)
  kBodyGateDead = 1u << 13,        // health <= 0
  // the get-out task 738 (IS_CHAR_SITTING_IN_ANY_CAR's second test, sub_825BC980). CPed+572 & 0x20000000 can clear
  // while the exit clip still plays; without this bit the yaw ramped in (0.2 s) over the native get-out pose.
  kBodyGateLeaveCar = 1u << 14,
  // VR bug 1: IS_CHAR_GETTING_UP (sub_825A3E20, gta4_recomp.41.cpp:67466-67606: tasks 2117, 207, 205, 208, 206). After
  // a knock-down *(ped+1800) clears while the get-up clip still plays; without this bit the arms (kArmGateMask) and the
  // body yaw opened over the get-up (RDR1 VrBody.h:488-503: the ragdoll / NM gate covers the recovery).
  // debug.gta4.vr_arm_knock 0 = the old gate (no bit).
  kBodyGateGetUp = 1u << 15,
};
// IS_CHAR_GETTING_UP's task ids (sub_825A3E20; the same list as gta4_vr_car_rigid.cpp GettingUp).
constexpr int32_t kGetUpTasks[5] = {2117, 207, 205, 208, 206};
inline bool IsGetUpTask(int32_t id) {
  for (int32_t t : kGetUpTasks)
    if (t == id) return true;
  return false;
}
struct BodyGateIn {
  bool yaw_on = false, have_ped = false, first_person = false, swimming = false, in_vehicle = false;
  bool player_control = false, menu_open = false, targetting = false, cover = false, climbing = false, climb = false;
  bool entering_car = false, ragdoll = false, ducking = false;
  bool leaving_car = false;  // task 738
  bool getting_up = false;   // VR bug 1: IS_CHAR_GETTING_UP (kGetUpTasks)
  float health = 0.0f;
};
inline uint32_t GateBodyYaw(const BodyGateIn& g) {
  uint32_t m = 0;
  if (!g.yaw_on) m |= kBodyGateOff;
  if (!g.have_ped) m |= kBodyGateNoPed;
  if (!g.first_person) m |= kBodyGateFirstPerson;
  if (g.swimming) m |= kBodyGateSwimming;
  if (g.in_vehicle) m |= kBodyGateVehicle;
  if (!g.player_control) m |= kBodyGateControl;
  if (g.menu_open) m |= kBodyGateMenu;
  if (g.targetting) m |= kBodyGateTargetting;
  if (g.cover) m |= kBodyGateCover;
  if (g.climbing) m |= kBodyGateClimbing;
  if (g.climb) m |= kBodyGateClimb;
  if (g.entering_car) m |= kBodyGateEnterCar;
  if (g.ragdoll) m |= kBodyGateRagdoll;
  if (!(g.health > 0.0f)) m |= kBodyGateDead;
  if (g.leaving_car) m |= kBodyGateLeaveCar;
  if (g.getting_up) m |= kBodyGateGetUp;
  return m;  // g.ducking: never closes
}

// ---- head yaw ------------------------------------------------------------------------------------------------
// The head's flat forward from its OpenXR basis (x right, y up, -z forward): f = forward, u = up, both unit.
// f alone vanishes when looking straight up / down; f - f.y * u does not (|.| = cos p + sin^2 p >= 1 for any
// pitch p without roll; u carries the facing when f points at the floor). Returns (right, forward) components.
inline V2 HeadFlatLocal(V3 f, V3 u) {
  const V3 c{f.x - f.y * u.x, f.y - f.y * u.y, f.z - f.y * u.z};
  return {c.x, -c.z};
}
// Latch of the last valid head yaw: published as valid for `hold_ms` after the last valid sample (looking at the feet must not switch the velocity to native mid-stride).
//  Before any valid sample: `fallback`.
struct HeadLatch {
  bool have = false;
  float yaw = 0.0f;
  int64_t ms = 0;
  bool Update(bool valid, float head_yaw, float fallback, int64_t now_ms, float* out_yaw, int64_t hold_ms = 1000) {
    if (valid && std::isfinite(head_yaw)) {
      have = true;
      yaw = head_yaw;
      ms = now_ms;
    }
    *out_yaw = have ? yaw : fallback;
    return have && now_ms - ms < hold_ms;
  }
};

// ---- H1 restore ---------------------------------------------------------------------------------------------
// sub_822FAFA8's anim-rotation branch (16.cpp:40885-40911): +2544 = +2548 = +2544 + +240 (fadds) and the
// accumulator 0x82D55340 += +240. Recognised after the original from H1's own written heading.
inline bool AnimRotationRan(float written, float r240, float h2544_after, float h2548_after) {
  if (!(r240 != 0.0f) || !std::isfinite(r240)) return false;
  const float expect = written + r240;
  return h2544_after == h2548_after && std::fabs(h2544_after - expect) <= 1e-6f * std::max(1.0f, std::fabs(expect));
}
// +2528 is the move blender's root-motion velocity put through sub_822FAFA8's local heading matrix (z rotation by
// +2544; 16.cpp:41106-41200): when H1 puts +2544 back by `angle`, the XY velocity turns by the same angle.
inline V2 RotateXY(V2 v, float angle) {
  const float c = std::cos(angle), s = std::sin(angle);
  return {v.x * c - v.y * s, v.x * s + v.y * c};
}

// Ground entity type (CEntity+40 bits 22-25; sub_824138D0 27.cpp:17520-17530, 17660-17680): 2 = vehicle (has the
// vehicle type at +4836), 3 = ped.
inline uint32_t EntityType(uint32_t flags40) { return (flags40 >> 22) & 0xFu; }
inline bool IsVehicleEntity(uint32_t flags40) { return EntityType(flags40) == 2u; }

// ---- body turn (moved out of the camera hook, gta4_vr_camera.cpp:300-343) ----------------------------
struct BodyTurnState {
  bool following = false;
};
struct BodyTurnOut {
  bool write = false;    // the heading is ours this frame
  float heading = 0.0f;  // rate-limited heading (radians, ped convention)
  float target = 0.0f;   // where the body should end up
  float diff = 0.0f;     // applied step
};
// `target`: the ped heading of the movement direction (moving) or of the head (standing). Same arithmetic as the
// camera hook: 720 deg/s moving, 270 deg/s standing once the head is > 45 deg away, until within 5 deg.
inline BodyTurnOut BodyTurn(BodyTurnState& s, bool moving, bool fast_turn, bool follow, float current, float target,
                            float dt) {
  BodyTurnOut out;
  if (moving) s.following = false;
  if (moving ? !fast_turn : !follow) return out;
  if (!std::isfinite(current) || !std::isfinite(target)) return out;
  float diff = WrapPi(target - current);
  if (!moving) {
    if (!s.following && std::fabs(diff) > 45.0f * (kPi / 180.0f)) s.following = true;
    if (s.following && std::fabs(diff) < 5.0f * (kPi / 180.0f)) s.following = false;
    if (!s.following) return out;
  }
  const float step = (moving ? 4.0f : 1.5f) * kPi * dt;
  diff = std::clamp(diff, -step, step);
  out.write = true;
  out.diff = diff;
  out.heading = WrapPi(current + diff);
  out.target = target;
  return out;
}

// ---- the game's heading step (sub_822FAFA8, replicated) ------------------------------------------------
// After wrapping both angles: error e = wrap(+2548 - +2544); step s = mb+76 (+ mb+48) or anim +240. With s == 0 or
// e == 0 nothing moves unless mb+80 & 0x800. sign() is the guest's fsel chain (0 -> 0, rdata 0x820BED10/18,
// 0x82009460 = 0 / 1 / -1). Same signs: s = sgn(s) * min(|s|, |e|); different: s = 0 unless 0x800. Then |s - e| <
// 0.01 (0x820BECD8) snaps +2544 = +2548, else +2544 = wrap(+2544 + s).
inline float GuestSign(float x) { return x > 0.0f ? 1.0f : x < 0.0f ? -1.0f : 0.0f; }
inline float GuestHeadingStep(float h2544, float h2548, float step, bool flag800) {
  const float cur = WrapPi(h2544), des = WrapPi(h2548);
  if ((step == 0.0f || cur == des) && !flag800) return cur;
  const float e = WrapPi(des - cur);
  float s = step;
  if (GuestSign(s) == GuestSign(e)) {
    s = GuestSign(s) * std::min(std::fabs(s), std::fabs(e));
  } else if (!flag800) {
    s = 0.0f;
  }
  if (std::fabs(s - e) < 0.01f) return des;
  return WrapPi(cur + s);
}

// ---- dv clamp ---------------------------------------------------------------------------------------------------
// sub_824138D0: dv = v - vel; dv.z = 0 unless mb+80 & 0x02000000; |dv| (3D) <= a * dt.
inline V3 GuestClampDv(V3 v, V3 vel, bool keep_z, float a, float dt) {
  V3 dv{v.x - vel.x, v.y - vel.y, keep_z ? v.z - vel.z : 0.0f};
  const float cap = a * dt;
  const float l2 = dv.x * dv.x + dv.y * dv.y + dv.z * dv.z;
  if (l2 > cap * cap) {
    const float k = cap / std::sqrt(l2);
    dv = {dv.x * k, dv.y * k, dv.z * k};
  }
  return dv;
}
// H3 (not wired in P2): the XY part capped at a * dt, z untouched.
inline V3 ClampDvXY(V3 dv, float a, float dt) {
  const float cap = std::max(a * dt, 0.0f);
  const float l = std::sqrt(dv.x * dv.x + dv.y * dv.y);
  if (l > cap && l > 0.0f) {
    const float k = cap / l;
    dv.x *= k;
    dv.y *= k;
  }
  return dv;
}

}  // namespace gta4_vr_loco
