// The exports the gta4_native recorder (graphics_system.cpp + quest/xr/xr_appsw_rec.inc, the shared
// rexgpu-gta4-native plugin) calls in quest_xr.cpp. No Vulkan / OpenXR types (handles travel as uint64_t, like
// TagGuestImage), so the plugin can include it anywhere. Everything is a no-op unless debug.gta4.xr_appsw 2 was set
// at launch and P2 set up (AppswRecOn() true).
#pragma once

#include <cstdint>

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {

// Recorder thread, once per RecordNativeFrame: P2's depth downsample is wanted this frame (relaxed load).
QUEST_XR_EXPORT bool AppswRecOn();

// The small depth target of guest output image `guest_output` (885, a VkImage): R32_SFLOAT, 2 layers (eye), the
// runtime's motion-vector size, STORAGE | TRANSFER_SRC, owned by quest_xr (created on first use with the device's own
// functions, unknown to the stereo layer); `view` = its R32F 2D_ARRAY storage view. The recorder writes it in any
// layout it likes from UNDEFINED and must leave it in TRANSFER_SRC_OPTIMAL (the XR-1 guest copy reads it from there
// into the ring slot's depth). false: none (P2 off, tripped, or a creation failure).
struct AppswRecTargetInfo {
  uint64_t image = 0;
  uint64_t view = 0;
  uint32_t width = 0, height = 0;
};
QUEST_XR_EXPORT bool AppswRecTarget(uint64_t guest_output, AppswRecTargetInfo* out);

// debug.gta4.xr_appsw_depth822 1 was set at launch (mode 2) and P2 is live: the downsample reads the game's X2 copy
// "822" (d810 blitted before H3's glass, quest_census::Depth2Pick; DEPTH view, same size and twin as d810) instead of
// d810, else d810 for both eyes (relaxed loads).
QUEST_XR_EXPORT bool AppswDepth822On();

// Recorder thread, after the downsample of the frame that writes `guest_output` was recorded (or skipped: flags 0).
// flags: 1 left eye written, 2 right eye (stereo twin) written, 4 the right layer holds the left eye (no twin);
// F2' (AppswDepth822On only): 8 (quest_census::kDepth822Flag) the eyes were read from 822, else bits 16..23 the why
// code of the d810 fallback (quest_census::Depth822Pack / Depth822WhyName).
// src_w / src_h / src_id: the depth surface read (census: which surface, its size).
QUEST_XR_EXPORT void TagGuestDepth(uint64_t guest_output, uint32_t flags, uint32_t src_w, uint32_t src_h,
                                   uint64_t src_id);

// APPSW_WIN: debug.gta4.xr_appsw_win as read by AppswReadLaunch (at launch, or at the SPACEWARP row's live arm) (0 off
// = today's whole downsample, 1 lever, 2 verify, 3 negative control, 4 negative control of the recorder window only;
// quest/xr/xr_appsw_win_logic.h), 0 unless P2 is live (relaxed loads).
QUEST_XR_EXPORT int AppswWinMode();

// Recorder thread, right before the downsample of the frame that writes `guest_output` (AppswWinMode() != 0 only): the
// target window per eye the dispatch writes, out[eye * 4 + 0..3] = x0, y0, x1, y1 (target texels, half-open). It is
// stored on the frame's record (the XR side checks every rect the runtime reads against it). false = write the whole
// target as today (the record is not found, whole writes are forced after a miss, or both windows are whole); nothing
// is stored then (an untagged record = a whole target).
QUEST_XR_EXPORT bool AppswRecWindow(uint64_t guest_output, int32_t out[8]);

// Recorder thread, after the frame slot's fence: the downsample's GPU time of one frame (timestamps). Over 2 ms trips
// P2 for the session (the recorder stops, XR falls back to the mode-1 probe).
QUEST_XR_EXPORT void AppswRecGpu(uint64_t ns);

}  // namespace quest_xr
