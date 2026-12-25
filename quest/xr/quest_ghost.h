// GHOST BENCH: the XR runtime's side of the ghost recorder / replayer. libmain's quest/vr/gta4_vr_ghost.cpp owns the
// files, the clock and the replay; it installs these hooks once (SetGhostHooks) and quest_xr.cpp calls them at the
// places the FPS counter and the camera already read: nullptr (the default, and every hook field may be nullptr) = one
// acquire load per call site, nothing else. The hooks run on the threads named below and must only copy into memory (no
// file I/O, no blocking).
#pragma once

#include <cstdint>

#include "quest_head.h"  // HeadPose, QUEST_XR_EXPORT
#include "quest_pad.h"   // PadState

namespace quest_xr {

struct GhostHooks {
  // XR thread, PublishHead: the located pose (after the debug HeadSweep, with space_epoch / recenter_requests /
  // session fields set), right before it is published under head_mutex. The hook may record it and, during a replay,
  // replace orientation / position / validity / hands / space_epoch / recenter_requests (eye FOVs, ipd and eye
  // positions stay live). `xr_time` = the time the pose was located for (display time + pose lead).
  void (*head)(HeadPose* head, int64_t xr_time) = nullptr;
  // Guest render thread, FramePresented (every game Present; the VR menu GAME FPS counter's event).
  void (*present)(uint64_t present_id) = nullptr;
  // XR thread, every submitted XR frame (the VR menu "XR NEW/S" event).
  void (*xr_frame)(bool new_image) = nullptr;
  // ReadPad caller: the final pad the game will see (after pad_inject); may be replaced during a replay.
  void (*pad)(PadState* pad) = nullptr;
  // GetGripTrigger caller (game thread, VR DRIVE): the analog grip / trigger of a hand; may be replaced.
  void (*grip)(int hand, float* grip, float* trigger) = nullptr;
  // XR thread, WriteCapture: an xr_capture image was just written (`count` = its number). The PPM write is file I/O on
  // the XR thread (a frame hitch): the ghost tags the moment and ghost_compare.py leaves the segments around it out.
  void (*capture)(uint32_t count) = nullptr;
};

// Any thread; `hooks` must stay alive for the process (a static object). nullptr removes them.
QUEST_XR_EXPORT void SetGhostHooks(const GhostHooks* hooks);

}  // namespace quest_xr
