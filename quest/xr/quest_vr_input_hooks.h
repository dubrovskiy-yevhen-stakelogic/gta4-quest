// THROWABLES like RDR1: the XR runtime's side of the VR throw. libmain's quest/vr/gta4_vr_weapon.cpp owns the logic and
// installs these hooks once (SetVrInputHooks, the first camera frame); quest_xr.cpp calls them where the hands and the
// pad are already read: nullptr (the default, and each field may be nullptr) = one acquire load per call site, nothing
// else. Hooks only copy / compute (no I/O, no blocking).
#pragma once

#include <cstdint>

#include "quest_head.h"  // HeadPose, QUEST_XR_EXPORT
#include "quest_pad.h"   // PadState

namespace quest_xr {

struct VrInputHooks {
  // XR thread, PublishHead, every XR frame after the hands were located: both grip poses located in the LOCAL space at
  // t_ns (XrTime; valid[h] false = not located), the analog triggers of this frame (0 left, 1 right) and the head pose
  // of this publication (LOCAL). The RDR1 XR-rate grip tape (VrThrow.h:271-309) for the throw's release estimate.
  void (*hands_local)(int64_t t_ns, const float (*position)[3], const float (*orientation)[4], const bool* valid,
                      const float* trigger, const HeadPose& head) = nullptr;
  // ReadPad caller (the game's pad read), last (after pad_inject and the ghost): may change the pad (the RT gate).
  void (*pad)(PadState* pad) = nullptr;
};

// Any thread; `hooks` must stay alive for the process (a static object). nullptr removes them.
QUEST_XR_EXPORT void SetVrInputHooks(const VrInputHooks* hooks);

}  // namespace quest_xr
