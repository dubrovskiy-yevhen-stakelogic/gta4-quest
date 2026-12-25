// CAR BODY RIGID + KNOCK-DOWN VIEW glue (gta4_vr_car_rigid.cpp).
#pragma once

#include <atomic>
#include <cstdint>

namespace gta4_quest_vr {
// Spine bone indices of the player's skeleton (ids 1202, 1203, 13984, 13985; -1 unknown), resolved by the cheats tick
// with the kIkIds (gta4_vr_cheats.cpp); the CAR BODY RIGID chain walks up from the head through these and the neck.
constexpr uint32_t kSpineIds[4] = {1202, 1203, 13984, 13985};
inline std::atomic<int32_t> g_spine_index[4] = {-1, -1, -1, -1};
}  // namespace gta4_quest_vr

// Skeleton post-hook (gta4_vr_ik.cpp sub_828D5060), after the wheel fit, before the arm IK: VR menu CAR BODY RIGID.
void Gta4VrCarRigid(uint8_t* base, uint32_t skeleton);

// Camera hook (gta4_vr_camera.cpp), car path after the SeatStep: the seat latch for the CAR BODY RIGID reference
// check. state 0 none (no valid seat: SA fallback eye), 1 capture window open, 2 frozen; local = the seat (head joint,
// vehicle frame). Does nothing while car_rigid is OFF.
void Gta4VrCarRigidSeat(uint32_t vehicle, uint64_t serial, int state, const float local[3]);

// C4: camera hook, first-person frames, after the final eye: the eye (world), the HMD forward (world) and the eye's
// forward offset (m, RDR1 BODY BACK) for the CAR BODY RIGID follow and the stump report. Does nothing while car_rigid
// is OFF and debug.gta4.vr_stump_log is not 1.
void Gta4VrCarRigidHead(const float eye[3], const float fwd[3], float eye_back, bool ok);

// Camera hook (gta4_vr_camera.cpp), first-person frames: VR menu KNOCK-DOWN VIEW.
// Before the eye offset: may replace the head point (returns true); raw_head = the uncollapsed head joint this frame.
bool Gta4VrKnockHead(uint8_t* base, uint32_t ped, bool on_foot_anchor, const float raw_head[3], bool raw_ok,
                     const float eye_head[3], const float view_fwd[3], float out_head[3]);
// After the eye offset: the head show -> gta4_vr::g_view_mode.
void Gta4VrKnockView(const float eye[3], bool eye_ok);
// Not a first-person frame: view mode 0, episode reset.
void Gta4VrKnockOff();
