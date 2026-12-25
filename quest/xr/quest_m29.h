// The optional end mark of a game stage's frame work, for the renderer / hooks (no Vulkan / OpenXR types).
// Implementation quest/xr/quest_xr.cpp + xr_m29.inc. With debug.gta4.m29_stages unset it is one relaxed atomic load.
//
// The stage START marks need no hook outside quest/xr: the update stage is CommitCamera, the title its captured
// Present (ThreadRole("title")), the recorder RecordNativeFrame (ThreadRole("recorder")). A call of
// M29StageEnd("recorder") on the recorder thread after the frame's vkQueueSubmit (the caller of RecordNativeFrame,
// right after its "native.queue-submit-end" record) adds the "busy" column (start of recording -> submit returned,
// wall time) to the "m29 stage recorder" line; without it the line has the interval and the thread's CPU per frame
// only. (A scope guard inside RecordNativeFrame would measure the recording alone: the submit follows in the caller.)
// One end mark per frame mark: a second call, or one on another thread, is ignored.
#pragma once

#include "quest_head.h"  // QUEST_XR_EXPORT
#include "quest_dtrace.h"  // The recorder's trace hook (here: no graphics_system.cpp line moves)

namespace quest_xr {

// role: "update", "title" or "recorder" (the same string literals as ThreadRole); other strings are ignored.
QUEST_XR_EXPORT void M29StageEnd(const char* role);

}  // namespace quest_xr
