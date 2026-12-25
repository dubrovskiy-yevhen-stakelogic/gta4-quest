// On-foot VR locomotion hooks (gta4_vr_loco.cpp) as the camera hook sees them. debug.gta4.vr_loco 0
// (default; VR menu LOCOMOTION GAME) leaves the camera hook's body-heading code running unchanged; 1 / 2
// move the heading into the sub_822FAFA8 pre-hook (H1) and the camera hook only publishes the view / head
// yaw here.
#pragma once

#include <atomic>
#include <cstdint>

#include "gta4_vr_body_logic.h"  // BodyYawConfig

namespace gta4_vr_loco {

// TDG A/B: the steady-clock ns of the camera hook's last frame with a right-stick turn (0: never). H1 reads it for
// the diagnostic arm debug.gta4.tdg_ab_hold_ped 1 (no body heading set while the stick
// turns: separates "the ped / game camera turn" from "the view turns").
inline std::atomic<int64_t> g_stick_turn_ns{0};

// The cached debug.gta4.vr_loco (or the menu LOCOMOTION value when the prop is unset): 0, 1 or 2.
int Mode();
// Camera hook, once per screen-camera frame (E2: camera frames per second and thread id in the GTA4Loco line). Also
// refreshes the settings (every 500 ms), so Mode() does not freeze while the player's ped update is not running.
void NoteCameraFrame();
// Camera hook, vr_loco != 0: true while H1 (sub_822FAFA8) ran for the player within the last 100 ms, i.e. H1 owns
// the body heading. False: the camera hook's own heading code runs (sub_822FB648 skips sub_822FAFA8 for a ped at
// rest; BODY FOLLOWS HEAD must not stop then).
bool HeadingByH1();
// Camera hook (Locomotion, vr_loco != 0): whether the head-relative on-foot view is live, its view yaw and the
// head's flattened forward yaw in the world (both view convention: front = (cos, sin)), and whether the head has a
// flat forward at all. The last valid head yaw is latched: it stays published as valid for 1 s (HeadLatch).
void PublishView(bool on, float view_yaw, float head_yaw, bool head_valid);
// IS_CHAR_GETTING_IN_TO_A_CAR's task 734 is in the ped's task list (read-only walk, the same test as the H1 gate;
// from the walk to the door on). The camera hook takes no head latch while it runs.
bool EnteringCar(const uint8_t* base, uint32_t ped);
// SWIM STROKES: the head's flattened world yaw of the live head-relative view (PublishView, < 250 ms old). Any thread.
bool HeadYaw(float* yaw);
// IS_PED_CLIMBING's tasks (254 / 287) or the climb bit of the move blender (read-only walk).
bool Climbing(const uint8_t* base, uint32_t ped);
// the get-out task 738 (IS_CHAR_SITTING_IN_ANY_CAR's second test, sub_825BC980) is in the ped's task list.
bool LeavingCar(const uint8_t* base, uint32_t ped);
// VR bug 1: IS_CHAR_GETTING_UP (sub_825A3E20: a task of gta4_vr_loco_logic.h kGetUpTasks in the ped's task list;
// read-only walk, any thread).
bool GettingUp(const uint8_t* base, uint32_t ped);

// ---- LOCO-BACKWARD: the visible body yaw (applied by gta4_vr_ik.cpp) ----------
// debug.gta4.vr_body_* / vr_head_frame, cached (refreshed with the other settings every 500 ms).
gta4_vr_body::BodyYawConfig BodyYawSettings();
// Camera hook, every screen-camera frame: the body yaw gate (gta4_vr_loco_logic.h GateBodyYaw bits, 0 = open) from the
// source flags of THIS frame (read-only memory walks; ped = CPed*, 0 = none).
uint32_t BodyYawGate(const uint8_t* base, uint32_t ped, bool first_person);
// Camera hook, next to PublishView: the HMD forward in game world space (Z-up, unit), its pitch (deg, looking down < 0)
// and the gate; valid = first person with a head pose. The skeleton hook reads it (ReadHead): the sample time is the
// steady clock in ns.
void PublishHead(bool valid, const float world_fwd[3], float pitch_deg, uint32_t gate);
struct HeadSample {
  bool valid = false;
  float fwd[3] = {0.0f, 1.0f, 0.0f};
  float pitch_deg = 0.0f;
  uint32_t gate = ~0u;
  int64_t ns = 0;  // 0: never published
};
HeadSample ReadHead();

}  // namespace gta4_vr_loco
