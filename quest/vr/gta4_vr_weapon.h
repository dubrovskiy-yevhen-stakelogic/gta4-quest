#pragma once
// WEAPON AIM: the state shared by the shot pre-hooks (gta4_vr_weapon.cpp), the RDR1 arm IK (gta4_vr_arm_rdr.inc:
// step 6 + AIM ARM under WEAPON AIM RDR1, the measured barrel axis) and the camera hook (the cameras for the shot
// log). Std only.
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

#include "gta4_vr_weapon_aim.h"

namespace gta4_vr_weapon {

// Resolved by Refresh() (every 500 ms; VR menu WEAPON AIM / debug.gta4.vr_weapon_aim): 0 GAME (default), 1 RDR1.
inline std::atomic<int> g_mode{kGame};
// debug.gta4.vr_weapon_log: 1 = the shot lines + 5 s summary also in GAME (the muzzle is then read for the log only).
inline std::atomic<int> g_log{0};
// The measured barrel axis per weapon type (AxisLatch, axis code; 0 = none): step 6's auto placement (RDR1 only).
inline std::atomic<int> g_auto_axis[kTypes] = {};
// The muzzle locator in the weapon frame per type (MeasureBore, WEAPON AIM RDR1, 4 Hz): the bore line of the
// gun-anchored support hand (gta4_vr_arm_support.h GunSupportTarget, RDR1 VrBody.h supportTarget). Under g_muzzle_mu.
struct MuzzleLocal {
  bool ok = false;
  float p[3] = {0.f, 0.f, 0.f};
};
inline std::mutex g_muzzle_mu;
inline MuzzleLocal g_muzzle[kTypes];

// WPN: the hand that holds the engine weapon (0 left, 1 right; the holsters publish it, gta4_vr_holsters.cpp): the shot's
// independent hand ray (NeverCentre / CheckShot) is read from this hand's VR pose.
inline std::atomic<int> g_shoot_hand{1};
// WPN: the shot check's 5 s summary (ShotPre / the rocket spawn; the camera hook prints it).
// WPN P4: the two-hand bend direction of the right (holding) hand, game world (gta4_vr_arm_rdr.inc ArmRdrFoot,
// BendStep); ShootHandRay turns the right hand's ray by it while fresh (kBendFreshMs).
struct BendPub {
  bool on = false;
  V3 to;
  bool calibrated = false;  // the arc starts at `from` (the controller's own aim) and turns the ray about `pivot`
  V3 from, pivot;
  int64_t ms = 0;
};
constexpr int64_t kBendFreshMs = 150;
inline std::mutex g_bend_mu;
inline BendPub g_bend;
inline std::atomic<uint32_t> g_bent_shots{0};
// WPN P3: the player's last shot (steady ms, any WEAPON AIM mode; the holsters' toss guard H:835). g_shoot_hand -1 = no
// hand holds the weapon (the thrown pistol flies): every RDR1-aim shot is REFUSED (no hand ray).
inline std::atomic<int64_t> g_last_shot_ms{0};
// The XR-rate hand tape for the holsters' release estimate (RDR1 VrThrow.h:271-320: the toss reads the XR-rate grip
// history, 2-3x the game rate). ThrowHandsLocal (XR thread, WEAPON AIM RDR1) pushes both grips (LOCAL) stamped with the
// steady clock; the holsters (script thread) read the entries after the last one they took. Under g_hand_tape_mu.
struct HandTapeEntry {
  uint64_t ns = 0;  // steady_clock ns at the XR frame
  float p[2][3] = {};
  float q[2][4] = {};
  bool valid[2] = {};
};
inline std::mutex g_hand_tape_mu;
inline std::array<HandTapeEntry, 64> g_hand_tape{};
inline uint64_t g_hand_tape_head = 0;
inline std::mutex g_chk_mu;
inline ChkStats g_chk;

// The cameras of the last frame (camera hook, only while g_mode or g_log): the game's own (its aim) and the VR eye.
struct CamSnap {
  bool valid = false;
  int64_t ms = 0;
  V3 game_pos, game_fwd, eye_pos, eye_fwd;
};
inline std::mutex g_cam_mu;
inline CamSnap g_cam;

}  // namespace gta4_vr_weapon
