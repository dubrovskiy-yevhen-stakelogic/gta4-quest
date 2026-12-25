// XR-1 GPU timestamps, the presenter side. (A header of its own so quest_xr.h stays unchanged;
// implementation quest/xr/quest_xr.cpp + xr_ts.inc.)
#pragma once

#include "quest_xr.h"

namespace quest_xr {

// Presenter thread, after a BeginGuestCopy that returned true and before its vkQueueSubmit. With
// gta4_quest_xr_ts on (and the timestamp objects available) returns true and two pre-recorded command
// buffers: `begin` goes right before `copy.command`, `end` right after it (before `copy.check`), all in the
// SAME vkQueueSubmit; EndGuestCopy then records whether they were submitted. Off (cvar 0, an o2 oracle sample,
// no slot): false, both VK_NULL_HANDLE, and the submit stays exactly as before.
bool GuestCopyTimestamps(const GuestCopy& copy, VkCommandBuffer* begin, VkCommandBuffer* end);

}  // namespace quest_xr
