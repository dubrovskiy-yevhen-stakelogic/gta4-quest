// PRECOMP S5: the exports between the renderer's blocking precompile at start (graphics_system.cpp
// PrecompileAtStart, the native worker thread) and quest_xr's progress panel (XR thread, which never waits for the
// game). Relaxed atomics + a generation, like HitchNote / menu::SetSpaceWarpState. No Vulkan / OpenXR types. Logic
// and text: quest/xr/xr_precomp_logic.h.
#pragma once

#include <cstdint>

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {

// Render thread, every loop step: the panel state (quest_precomp::PanelState: 0 hidden, 1 compiling, 2 skipped) and
// the progress. The XR thread redraws only when a value changes.
QUEST_XR_EXPORT void PrecompPublish(int state, uint64_t done, uint64_t total, uint64_t eta_ms);
// Render thread: true once A was pressed on the panel (latched until the next PrecompPublish with state 0).
QUEST_XR_EXPORT bool PrecompSkipRequested();

}  // namespace quest_xr
