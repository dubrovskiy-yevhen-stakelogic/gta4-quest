// HEAD SHOW / HEAD SHADOW: shared state between the camera hook (writer of the HEAD SHOW verdict) and the head hiding
// (HideHead in gta4_vr_ik.cpp, hook C in gta4_vr_head_hide.cpp). Logic: gta4_vr_head_show_logic.h,
// gta4_vr_head_shadow_logic.h.
#pragma once

#include <atomic>
#include <cstdint>

#include "gta4_vr_view_mode.h"

namespace gta4_vr {
// 1 = the RDR1 distance rule shows the head this frame (VR menu HEAD SHOW = RDR1 only; 0 otherwise).
inline std::atomic<int> g_head_show{0};
inline bool HeadShown() { return g_head_show.load(std::memory_order_relaxed) != 0; }
// The head is drawn: the external (knock-down / ejection) view or the HEAD SHOW rule. With HEAD SHOW = KNOCK-DOWN ONLY
// (the default) this is ExternalView() exactly.
inline bool HeadDrawn() { return ExternalView() || HeadShown(); }
}  // namespace gta4_vr

// Camera hook (gta4_vr_camera.cpp), first-person frames, after the final eye: one HEAD SHOW step (RDR1 VrHeadShow.h).
// eye = this frame's eye (world), head = the uncollapsed head joint (world), in_vehicle = RDR1 seatOff.
void Gta4VrHeadShowStep(const float eye[3], bool eye_ok, const float head[3], bool head_ok, bool in_vehicle);
// Not a first-person frame: the machine resets, nothing shown.
void Gta4VrHeadShowOff();

// HideHead (gta4_vr_ik.cpp), around its skeleton collapse: the bytes of [first, end) before / after (HEAD SHADOW
// re-expands them for the player's matrix-set build only). No-ops (one relaxed load) unless HEAD SHADOW is live.
void Gta4VrHeadShadowBefore(const uint8_t* base, uint32_t skeleton, uint32_t globals, int first, int end);
void Gta4VrHeadShadowAfter(const uint8_t* base);
