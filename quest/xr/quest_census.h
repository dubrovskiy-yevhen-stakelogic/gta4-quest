// P2 diagnostics : the exports of the camera / pose censuses (quest/xr/xr_census.inc, pure logic
// quest/xr/xr_census_logic.h) and of the dual depth capture (D2: quest/xr/xr_appsw_depth2.inc). No Vulkan / OpenXR
// types (handles travel as uint64_t), so the title hooks (libmain) and the gta4_native recorder plugin can include it.
//   debug.gta4.xr_appsw_census 1   D1: camera census in command-stream order (recorder) + wall order + image key
//   debug.gta4.xr_pose_census 1    D3: base timewarp pose pairing race census (all XR modes)
//   debug.gta4.xr_appsw_depth2 1   D2: with P2 live and a capture requested, the X2 copy "822" next to d810
// All read once at XR launch; unset / 0: every export returns at once after one relaxed load (FrameCameraTag 0, so
// the scene marker keeps half_scene_texture 0 and the command stream is unchanged), nothing is created or logged.
#pragma once

#include <cstdint>

#ifndef QUEST_XR_EXPORT
#define QUEST_XR_EXPORT __attribute__((visibility("default")))
#endif

namespace quest_xr {

// Title camera hook thread (sub_8267D528): D1 or D3 is on, or the F1 camera FIFO (debug.gta4.xr_cam_fifo: its re-entry
// rule needs the same counter; relaxed loads). Only then the hook reads the guest submitted-frame counter for
// CensusCameraFrame.
QUEST_XR_EXPORT bool CensusOn();
// Title camera hook thread, right BEFORE FrameCamera of the same call: the guest submitted-frame counter (device +
// 16544, bumped by the guest Present on the render thread just before FramePresented) at this camera call. Re-entry
// rule (as temporal_host's SameTemporalScene): the same counter and a bitwise-equal view inverse as the previous
// camera call = the scheduler re-entering the same primary phase (counted apart, never a camera of its own). The
// counter + 1 is the present the guest bumps next ("sf key"); it follows wall order up to the bump -> FramePresented
// gap, so it is NOT an image-bound key (the decisive check stays the oracle's offline re-key).
QUEST_XR_EXPORT void CensusCameraFrame(uint32_t submitted_frame);

// Title camera hook thread (sub_8267D528), right after FrameCamera: the camera tag of that call
// (quest_census::TagMake: valid bit, paired bit, re-entry bit, 24-bit camera sequence) for the kSceneToGBuffer kBegin
// marker's half_scene_texture; 0 with the D1 census off or when this thread's FrameCamera did not run this call.
QUEST_XR_EXPORT uint32_t FrameCameraTag();

// Recorder thread, once per recorded frame: the D1 census wants CamCensusFrame (relaxed load).
QUEST_XR_EXPORT bool CamCensusOn();

// Recorder thread, per recorded frame (after TagGuestImage): the frame's stream events and image key.
struct CamCensusFrameInfo {
  uint64_t present_id = 0;      // PresentCommand::diagnostic_present_id
  uint32_t submitted_frame = 0; // PresentCommand::submitted_frame (guest device + 16544, bumped by the guest Present)
  uint32_t frontbuffer = 0;     // PresentCommand::frontbuffer_texture (guest texture presented)
  uint64_t image_gen = 0;       // generation of the native texture presented (present_source), 0: none
  uint64_t fb_resolve_seq = 0;  // producer submit sequence of the last resolve into the frontbuffer (0: none)
  uint32_t fb_resolves = 0;     // resolves into the frontbuffer in this frame
  uint32_t markers = 0;         // kSceneToGBuffer kBegin markers in this frame (re-entries not counted)
  uint32_t reentry = 0;         // markers of a re-entered phase (tag re-entry bit)
  uint32_t dropped = 0;         // events not listed (more than 16)
  uint32_t n = 0;               // events listed (<= 16)
  uint32_t ev[16] = {};         // stream order: marker tags (0 untagged) and quest_census::kEvFbResolve
};
QUEST_XR_EXPORT void CamCensusFrame(const CamCensusFrameInfo& info);

// ---- D2 (debug.gta4.xr_appsw_depth2 1, P2 live, a capture requested) ----
// Recorder thread, per frame (relaxed load + the XR thread's request flag): the D2 depth candidates are noted.
QUEST_XR_EXPORT bool AppswDepth2On();
// Recorder thread, at Present while D2 is wanted: two quest_xr-owned R32F 2-layer (eye) targets of the motion-vector
// size (a: d810 = the surface P2 reads, b: the X2 copy 822), STORAGE | TRANSFER_SRC, 2D_ARRAY views, and a readback
// buffer (4 layers: a L, a R, b L, b R; w * h floats each) for frame slot `slot` (0 / 1). The recorder writes the
// targets from UNDEFINED, copies them into the buffer and leaves them in TRANSFER_SRC_OPTIMAL. false: not wanted now
// (no request), no record of `guest_output`'s present id, or a creation failure.
struct AppswDepth2Targets {
  uint64_t image[2] = {}, view[2] = {};
  uint64_t buffer = 0;
  uint32_t width = 0, height = 0;
};
QUEST_XR_EXPORT bool AppswDepth2Begin(uint64_t guest_output, uint32_t slot, AppswDepth2Targets* out);
// What the recorder wrote into slot `slot` (after AppswDepth2Begin returned true).
struct AppswDepth2Meta {
  uint32_t flags_a = 0, flags_b = 0;   // TagGuestDepth flags of each (1 left, 2 right twin, 4 mono)
  uint32_t src_w = 0, src_h = 0;       // d810's logical size
  uint32_t b_w = 0, b_h = 0;           // 822's logical size
  uint32_t b_format = 0;               // 822's VkFormat
  uint32_t b_aspect = 0;               // its image aspect mask; b_view_aspect: the sampled view's
  uint32_t b_view_aspect = 0;
  uint32_t b_layout = 0;               // its tracked layout at Present
  uint64_t b_gen = 0;                  // its native texture generation
  uint32_t why_not_b = 0;              // 0 ok; 1 no X2 candidate matched d810; 2 texture gone; 3 view not samplable
                                       // (two aspects / not 2D / multisampled); 4 layout undefined; 5 a matching
                                       // resolve only AFTER the last depth scope began (post-H3: never taken)
  uint32_t candidates = 0, depth_resolves = 0;  // the frame's census
  uint32_t at_scope = 0;               // eye-size candidates noted before the last depth scope began
  uint32_t pick_index = 0;             // 1-based index (of the frame's eye-size candidates) of the one picked, 0 none
  uint32_t after_match = 0;            // candidates with d810 as source noted after the last depth scope began
  // APPSW_WIN (debug.gta4.xr_appsw_win 1..4 = this value): view b is the windowed P2 shader over d810 (not 822)
  // with the recorder window; win_rect = that window per eye (x0, y0, x1, y1). 0 = today's D2.
  uint32_t win_verify = 0;
  int32_t win_rect[8] = {};
};
QUEST_XR_EXPORT void AppswDepth2Recorded(uint32_t slot, const AppswDepth2Meta& meta);
// Recorder thread, the frame slot's fence signalled (CompleteNativeFrameSlot): quest_xr reads the slot's buffer.
// gpu_ns: D2's own timestamp pair (outside P2's T0..T1; 0 = unknown).
QUEST_XR_EXPORT void AppswDepth2Done(uint32_t slot, uint64_t gpu_ns);
// Recorder thread, per frame with D2 on (wanted or not): the candidate census of the frame.
QUEST_XR_EXPORT void AppswDepth2Census(uint32_t depth_resolves, uint32_t eye_size, uint32_t picked, uint32_t twin);

}  // namespace quest_xr
