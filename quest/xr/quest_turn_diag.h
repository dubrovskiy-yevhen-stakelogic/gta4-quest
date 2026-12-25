// TDG (turn diagnosis): the exports of quest/xr/xr_tdg.inc (logic quest/xr/xr_tdg_logic.h). No Vulkan / OpenXR types:
// the title hooks (libmain) and the gta4_native recorder plugin include it. Every call is a relaxed load
// (debug.gta4.tdg 0 = off) plus one relaxed fetch_add into the counter of the class of the moment (set by
// TdgCameraFrame). Default ON (debug.gta4.tdg unset = 1): one GTA4XR line per class with frames every 5 s ("tdg w=
// cls=...").
#pragma once

#include <cstdint>

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {

// The camera hook's frame (sub_8223C288, main thread, screen camera only): classifies the frame and owns the window.
struct TdgCamIn {
  float turn_delta_rad = 0.0f;  // the right-stick turn applied this frame (0: none)
  float left_mag = 0.0f;        // |left stick|
  float hmd_q[4] = {0, 0, 0, 1};
  bool hmd_valid = false;
  float view_yaw = 0.0f;        // the rendered view basis' yaw (game world, radians; without the HMD)
  float game_cam_yaw = 0.0f;    // the game's own camera yaw
  float ped_heading = 0.0f;     // the player ped's heading (NaN: none)
  bool on_foot = false;         // gta4_quest_vr::g_on_foot (a phase with the player in a car is INVALID)
  bool in_vehicle = false;      // gta4_quest_vr::g_vehicle != 0
};
QUEST_XR_EXPORT void TdgCameraFrame(const TdgCamIn& in);
// Any thread: counter `ctr` (quest_tdg::Ctr) += n in the current class.
QUEST_XR_EXPORT void TdgAdd(uint32_t ctr, uint64_t n);
// Any thread: max counter `mx` (quest_tdg::Mx) = max(.., v) in the current class.
QUEST_XR_EXPORT void TdgMax(uint32_t mx, uint64_t v);
// The title's Present (render thread): the Present-to-Present interval in the current class.
QUEST_XR_EXPORT void TdgPresent();
QUEST_XR_EXPORT bool TdgOn();

// WATER REFL TURN (quest/vr/gta4_vr_refl_turn_logic.h): the recorder reports per recorded frame whether the scene drew
// water (its on-demand scan, graphics_system.cpp); the title's water-list builder forces a turn refresh only while
// water was seen within the last 500 ms (never reported, e.g. on-demand off: true).
QUEST_XR_EXPORT void WaterFrameSeen(bool has_water);
QUEST_XR_EXPORT bool WaterSeenRecently();
// WATER REFL WARP (quest/water/water_warp.inc; recorder thread, cached 500 ms): bit 0 = the warp is on (VR menu WATER
// REFL TURN rows WARP / WARP + REBUILD, or debug.gta4.water_warp 1; debug.gta4.water_warp 0 = off), bits 8..9 = the
// texture orientation (quest_water_warp::kShaderFlip = 2, u mirrored; debug.gta4.water_warp_flip 0..3 overrides).
QUEST_XR_EXPORT int WaterWarpMode();

}  // namespace quest_xr
