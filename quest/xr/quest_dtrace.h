// The delivery trace's one renderer hook, called by the gta4_native recorder (graphics_system.cpp, ClearGuestOutput's
// refresh lambda) right after vkBeginCommandBuffer of the frame's command buffer. No Vulkan types: handles travel as
// uint64_t (like quest_appsw.h). Implementation quest/xr/xr_dtrace_dev.inc + xr_dtrace_exports.inc. Reached through
// quest_m29.h (graphics_system.cpp's TSV-pinned lines do not move: quest/ndp/tests/c0_rebase_check.py m51x).
// PGO-neutral: the renderer is built with -fprofile-use, and a changed CFG hash drops a function's profile even with
// the trace off. Measured with quest/ndp/tests/c0_pgo_check.py --mode gen: a branch around a hook, a QuestM1Tail field
// (the refresh lambda) and a call right after the M1 tail's submit or at the end of its queue-lock scope
// (QuestM1RunTail: its own block kept the result branch from being threaded) each changed a hash. So the renderer keeps
// ONE unconditional noexcept call here (every test inside; the frame keyed by its command buffer, no token travels),
// and the frame's end stamp and submit are seen at the device level: with debug.gta4.xr_dtrace 1 the trace wraps
// vkEndCommandBuffer / vkQueueSubmit (quest_xr::DtWrapDevice, vulkan_device.cpp), off nothing is wrapped. With
// debug.gta4.xr_dtrace unset the call is one load and a return per recorder frame.
#pragma once

#include <cstdint>

#include "q3s_ab.h"  // q3s A/B inside one lap (the phase of a pair from its REC token below)

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {

// Recorder thread, right after vkBeginCommandBuffer of the frame's command buffer (nothing recorded into it yet): the
// frame's token is noted against `command_buffer` (the device wrappers find it by the handle: its vkEndCommandBuffer
// gets the BOTTOM_OF_PIPE end stamp first, its vkQueueSubmit - under the caller's queue lock - the submit event and,
// under injection bit 1, the empty signal batch), and - when the trace's query pool is available - a query reset + a
// TOP_OF_PIPE timestamp is recorded into it (the frame's GPU begin). The frame is keyed by the pose of its
// TagGuestImage.
QUEST_XR_EXPORT void DtRecFrameBegin(uint64_t command_buffer) noexcept;

// q3s A/B (q3s_ab.h): the REC token DtRecFrameBegin gave the frame this thread is recording now - the `a` field of its D0
// kEvRecBegin / kEvRecSubmit events -, 0 when D0 is off (debug.gta4.xr_dtrace unset) or no frame was begun. Recorder thread.
QUEST_XR_EXPORT uint32_t DtRecToken() noexcept;

}  // namespace quest_xr
