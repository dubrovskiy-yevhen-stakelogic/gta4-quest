// The lockstep pacer's gate for the game camera hook (quest/vr/gta4_vr_camera.cpp, sub_8223C288). No Vulkan / OpenXR
// types. Implementation quest/xr/quest_xr.cpp + xr_pace.inc.
//
// PaceReadHeadPose() replaces ReadHeadPose() in the camera hook. With debug.gta4.pace unset / 0 (or while the pacer is
// not live: AUTO closed, session not focused) it is one relaxed atomic load and then ReadHeadPose() into the same
// return object (nothing else is built or copied). While live:
//   pace_point 0 (default): waits for the next grid publication of the XR thread (at most one pair period + 4 ms on
//     CLOCK_MONOTONIC; a publication that came during the last frame starts the frame at once; REGRID after >= 2
//     orphan updates), then returns that publication's pose (located for its target display time PDT + A);
//   pace_point 1: no wait (the gate is after the title Present), the latest grid pose;
//   ReadHeadPose() (no paced pose) when the publications stopped (> 3 pair periods: XR stalled / not focused) or
//   another thread calls while the gate's thread is active.
#pragma once

#include "quest_head.h"  // HeadPose, QUEST_XR_EXPORT

namespace quest_xr {

// game_frame_be: the guest's big-endian GET_FRAME_COUNT word (base + 0x82C6C2B8), read only by the instrumentation
// (gta4_quest_m61 bits 1 / 4) to pair the gate pass with the Present of its game frame.
QUEST_XR_EXPORT HeadPose PaceReadHeadPose(const void* game_frame_be);

}  // namespace quest_xr
