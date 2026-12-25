// The player as the VR hooks see it (published by the cheats tick on the script
// thread, gta4_vr_cheats.cpp; read by the camera hook).
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace gta4_quest_vr {

// Player ped handle (0: none) and whether the player has control (false in
// cutscenes and scripted scenes: the game camera is kept there).
inline std::atomic<uint32_t> g_player_ped{0};
inline std::atomic<bool> g_player_control{false};
// The player's crSkeleton (sub_8217DB60(ped); +4 crSkeletonData, +20 world
// matrices, 64 bytes per bone, final after sub_828D5060 = crSkeleton update)
// and the bone indices of kIkIds (-1: unknown), published by the cheats tick.
inline std::atomic<uint32_t> g_player_skeleton{0};
// The camera hook ran in first person this frame (IK and the hidden head apply
// only then). The head is hidden by collapsing the neck subtree in the world
// matrices after the skeleton update; the uncollapsed head bone position is
// kept here for the next camera frame (which reads the bone before the skeleton
// is updated again).
inline std::atomic<bool> g_first_person{false};
// Locomotion gate (cheats tick): the player is on foot and free to walk (not in
// a vehicle, ragdoll, the air or water).
inline std::atomic<bool> g_on_foot{false};
// LOCO-BACKWARD (cheats tick, 20 Hz): IS_CHAR_SWIMMING alone, for the body yaw gate (g_on_foot is also false in the
// air, which must not close it).
inline std::atomic<bool> g_player_swimming{false};
// SWIM STROKES (cheats tick): the player swims, upright (no ragdoll), and the VR menu row is on: the hands are his, the
// view turns and the left stick steers as on foot (gta4_vr_swim.cpp).
inline std::atomic<bool> g_swim_vr{false};
inline bool FootOrSwimVr() {
  return g_on_foot.load(std::memory_order_relaxed) || g_swim_vr.load(std::memory_order_relaxed);
}
// Driving (cheats tick, gta4_vr_cheats.cpp; read by gta4_vr_drive.cpp): the vehicle the player sits in (the CVehicle*
// of CPed+2688 while CPed+572 & 0x20000000; 0: none), whether he drives it (GET_DRIVER_OF_CAR == the player), its kind
// (IS_CHAR_ON_ANY_BIKE / IN_ANY_BOAT / IN_ANY_HELI / IN_ANY_PLANE) and model (GET_CAR_MODEL), and the W8 discovery
// gate: the driver's task 709 (sub_82158F28(*(ped+540)+68, 709), then sub_823E8A18 as sub_82643870 checks it): -1 not
// checked, 0 none, 1 present, 2 present and passed (the game then zeroes the desired steering unless veh+3844 & 0x10).
enum VehicleKind : int { kVehNone = -1, kVehCar = 0, kVehBike = 1, kVehBoat = 2, kVehHeli = 3, kVehPlane = 4 };
inline std::atomic<uint32_t> g_vehicle{0};
inline std::atomic<bool> g_is_driver{false};
inline std::atomic<int> g_vehicle_kind{kVehNone};
inline std::atomic<uint32_t> g_vehicle_model{0};
inline std::atomic<int> g_drive_task709{-1};
// (cheats tick, 20 Hz, only while the player drives): IS_CHAR_SITTING_IN_ANY_CAR (CPed+572 & 0x20000000 and neither
// task 734 (enter) nor 738 (exit) in the ped's task list: sub_825BC980) and IS_PED_DOING_DRIVEBY (sub_825BE1A8). The
// free hands in the car need seated && !driveby (door / exit / seat-shuffle / drive-by clips keep their arms).
inline std::atomic<bool> g_driver_seated{false};
inline std::atomic<bool> g_driver_driveby{false};
// P2 locomotion gate (cheats tick, only while debug.gta4.vr_loco != 0): IS_PLAYER_TARGETTING_ANYTHING (the
// game turns the ped to the target and strafes; TU8 has no IS_PLAYER_FREE_AIMING native).
inline std::atomic<bool> g_player_targetting{false};
inline std::atomic<bool> g_head_collapsed{false};
inline std::atomic<float> g_head_world[3];
// HEAD-HIDE H0 (cheats tick on a skeleton change): the neck's subtree [first, end) from the crSkeletonData parent table
// (u32 per bone at *(data + 4), the table sub_828D5060 / sub_828D5248 read) through the RDR1 SubtreeEnd / contiguity
// test (gta4_vr_body_logic.h head::ResolveHeadSubtree). Published for the follow-up consumer hook (vr_head_root), NOT
// used for collapsing yet (HideHead keeps [neck, clavicle)). -1 / -1: fail closed (bad parent table, not contiguous,
// more than 64 bones, no skeleton).
inline std::atomic<int32_t> g_collapse_first{-1};
inline std::atomic<int32_t> g_collapse_end{-1};
// The head bone (before the collapse) in the frame of the player's anchor
// entity (the vehicle he sits in, else the ped) at the skeleton update: the
// camera hook puts it on the anchor's CURRENT matrix. The bone itself is one
// update old there (the skeleton is updated after the camera), which made the
// camera trail the car by speed x frame time and shake with frame times.
inline std::atomic<float> g_head_local[3];
inline std::atomic<bool> g_head_local_valid{false};
inline std::atomic<uint32_t> g_head_local_anchor{0};  // entity the offset is relative to
// CAR-CAMERA (SA g_cameraResetSerial, VrCamera.cpp:2446 / :29851): bumping it re-opens the car seat's 2 s capture
// window (gta4_vr_car_seat_logic.h SeatLatch::Begin). Bumped by the camera hook's recenter jump (lean kJump) and, from
// BODY-SCALE on, by the XR reference-space change event and the VR menu RECENTER.
inline std::atomic<uint64_t> g_car_reset_serial{0};
// LOCO-BACKWARD (vr_head_frame 1, our adaptation): on foot with the visible body yaw on, g_head_local is the head
// minus the ped position in WORLD axes (gta4_vr_body_logic.h HeadToLocal), not in the ped's turning axes.
inline std::atomic<bool> g_head_local_world{false};
// LOCO-BACKWARD: the visible body yaw of the last skeleton update (gta4_vr_ik.cpp ApplyBodyYaw) for the camera hook's
// GTA4Loco line: the applied yaw (deg, RDR1 yawLastDeg = acc), the weight, the visible body forward yaw (view
// convention: front = (cos, sin); NaN = unknown), flags (1 frozen, 2 breakaway, 4 pitch latched, 8 gate open, 16 head
// recent, 32 rotated this update), the bone count rotated, the gate bits (gta4_vr_loco_logic.h BodyGateBit).
inline std::atomic<float> g_body_yaw_deg{0.0f};
inline std::atomic<float> g_body_yaw_weight{0.0f};
inline std::atomic<float> g_body_vis_yaw{NAN};
inline std::atomic<uint32_t> g_body_yaw_flags{0};
inline std::atomic<uint32_t> g_body_yaw_bones{0};
inline std::atomic<uint32_t> g_body_yaw_gate{~0u};
// Bone ids (bone_scan): head, neck; per arm (left, right): clavicle, upper arm,
// forearm, hand, upper-arm roll, forearm roll, then the 17 finger bones
// (thumb first: 3 bones).
constexpr uint32_t kIkIds[] = {
    1205, 1204,
    1216, 1217, 1218, 1219, 15857, 14497,
    1223, 1224, 1225, 1232, 15873, 14753,
    13776, 13777, 13778, 13779, 13780, 13781, 13782, 13783, 13784, 13785,
    13792, 13793, 13794, 13795, 13796, 14240, 14240,  // left fingers (+2 padding)
    13744, 13745, 13746, 13747, 13748, 13749, 13750, 13751, 13752, 13753,
    13760, 13761, 13762, 13763, 13764, 14240, 14240};  // right fingers (+2 padding)
enum IkBone { kIkHead, kIkNeck, kIkArm0 = 2 };  // arm a: kIkArm0 + 6a + (0 clav .. 5 fore roll)
constexpr int kIkFingers0 = 14;  // arm a fingers: kIkFingers0 + 17a, 15 real + 2 padding
constexpr int kIkFingerCount = 15;
constexpr int kIkIdCount = int(sizeof(kIkIds) / sizeof(kIkIds[0]));
inline std::atomic<int32_t> g_ik_index[kIkIdCount];
// Compatibility names used by the probes.
constexpr int kIkRHand = kIkArm0 + 6 + 3;

// VR hands in game world space (camera hook, from the Touch grip poses in the
// head frame): position and controller axes (OpenXR grip, spec: -z along the
// handle, little finger -> thumb; +x into the right palm / out of the left
// one; +y = z x x; the knuckles point along (0,-1,-1)/sqrt2:
// gta4_vr_body_logic.h GripToHand).
struct VrHands {
  bool valid[2] = {false, false};
  float pos[2][3] = {};
  float x[2][3] = {}, y[2][3] = {}, z[2][3] = {};
  float body_right[3] = {1, 0, 0};  // level camera right (elbow pole)
  uint64_t serial = 0;
  // WEAPON CALIBRATION: the hand whose pose above is calibrated (-1 none), its own grip point and aim before that
  int calib_hand = -1;
  float calib_pos[3] = {}, calib_aim[3] = {};
  uint32_t pose_serial = 0;  // quest_xr::HeadPose::serial of the sample these hands come from
};
inline std::mutex g_hands_mutex;
inline VrHands g_hands;

inline uint32_t GuestLoad32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}

// CPed* of a ped handle (the pool lookup of the char natives, e.g. 0x825C0D40):
// pool at *0x831D5388: +0 storage, +4 generation bytes, +12 object size.
inline uint32_t PedPointer(const uint8_t* base, uint32_t handle) {
  if (!handle) return 0;
  const uint32_t pool = GuestLoad32(base + 0x831D5388u);
  if (!pool) return 0;
  const uint32_t index = handle >> 8;
  if (base[GuestLoad32(base + pool + 4) + index] != (handle & 0xFF)) return 0;
  return GuestLoad32(base + pool) + GuestLoad32(base + pool + 12) * index;
}

inline float GuestLoadF(const uint8_t* p) {
  const uint32_t v = GuestLoad32(p);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

// The entity the first-person camera rides on and its matrix (rows right,
// forward, up, position; Z-up world). GET_CHAR_COORDINATES (sub_825BA9C8):
// CPed+572 bit 0x20000000 = in a vehicle, CPed+2688 = the vehicle; an entity's
// matrix is at *(entity+32).
struct Anchor {
  uint32_t entity = 0;
  bool vehicle = false;
  float r[3] = {}, f[3] = {}, u[3] = {}, p[3] = {};
};
inline bool PlayerAnchor(const uint8_t* base, uint32_t ped, Anchor* out) {
  if (!ped) return false;
  uint32_t entity = ped;
  bool vehicle = false;
  if ((GuestLoad32(base + ped + 572) & 0x20000000u) && GuestLoad32(base + ped + 2688)) {
    entity = GuestLoad32(base + ped + 2688);
    vehicle = true;
  }
  const uint32_t m = GuestLoad32(base + entity + 32);
  if (!m || m >= 0xF0000000u) return false;
  out->entity = entity;
  out->vehicle = vehicle;
  for (int i = 0; i < 3; ++i) {
    out->r[i] = GuestLoadF(base + m + 4 * i);
    out->f[i] = GuestLoadF(base + m + 16 + 4 * i);
    out->u[i] = GuestLoadF(base + m + 32 + 4 * i);
    out->p[i] = GuestLoadF(base + m + 48 + 4 * i);
  }
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(out->p[i]) || !std::isfinite(out->f[i])) return false;
  }
  return true;
}

// Ped skeleton bone ids (bone_scan, TU8): head 1205, neck 1204, spine 1202,
// 1203, 13984, 13985; left arm 1216 clavicle, 1217 upper arm, 1218 forearm,
// 1219 hand; right arm 1223, 1224, 1225, 1232.
constexpr uint32_t kBoneHead = 1205;

// ACTIONS (cheats tick, after its 50 ms throttle): steady-clock ms of the last tick and its thread id (the script /
// game thread). gta4_vr_actions.cpp steps its pad mapper and makes its guest call only on that thread while the stamp
// is fresh (no scripts = loading / no game frame = the stock pad). Host-only, nothing game-visible.
inline std::atomic<int64_t> g_tick_ms{0};
inline std::atomic<int> g_tick_tid{0};

}  // namespace gta4_quest_vr
