// Right eye by replaying the gta4_native frame's eye render scopes.
//
// The SDK device's function table is wrapped once. While the native recorder
// records a frame (BeginFrame/EndFrame around RecordNativeFrame + release):
// - "eye" images are 2D images of the frame's output size (G-buffer, light,
//   post, the guest output) and anything copied/resolved/blitted from them;
//   each gets a lazily created twin (same create info);
// - every dynamic-rendering scope with an eye attachment is recorded and,
//   right after its vkCmdEndRendering, replayed into the twins: twin views,
//   descriptor sets cloned with eye views replaced by twin views, the bound
//   state at scope begin re-issued, queries skipped; afterwards the left
//   stream's bound state is restored;
// - barriers, clears, copies, blits and resolves on eye images outside
//   scopes are repeated on the twins immediately.
// M4a: both eyes use the same camera (no shader patch): the right eye must
// equal the left one. The twin of the guest output image is the right eye.
//
// Off unless `setprop debug.gta4.stereo 1` (read when a frame begins).
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "stereo_api.h"

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif
#if defined(__ANDROID__) && !defined(VK_USE_PLATFORM_ANDROID_KHR)
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#include <vulkan/vulkan.h>

namespace quest_occ {
struct Draw;       // quest/occ/occ_truth_logic.h
struct SplitInfo;  // quest/occ/occ_split_types.h
struct CtlRec;     // quest/occ/occ_ctl_logic.h
}  // namespace quest_occ

namespace quest_stereo {

// OCCLUSION TRUTH (quest/occ/occ_stereo.inc; diagnostic census, gta4_quest_occ_truth, default 0). Recorder thread.
// OccArm: after BeginFrame and the renderer's reset of `pool` (outside every scope): the census frame's draw /
// end-rendering / query slots point at the census wrappers until OccDisarm (0 = armed, else a refusal code). OccMark:
// the class of the next draws (quest_occ::kCls*, 0 = not G).
// OccDisarm: the slots back; the frame's draws (valid until the next OccArm), quest_occ::kScCount counters and the
// frame's window bits; returns the query pairs used.
// quest/occ/occ_ctl_logic.h; gta4_quest_occ_truth_ctl / _precise, default 0: `ctl` (null = none, the census exactly as
// before) names the controls' own pool (reset by the renderer, `cap` pairs), their bits and the flags of every bracket
// (VK_QUERY_CONTROL_PRECISE_BIT or 0). OccCtlTake (after OccDisarm): the frame's control records (valid until the next
// OccArm), their refusals [quest_occ::kCrCount]; returns the control pairs used.
struct OccCtlArm {
  VkQueryPool pool = VK_NULL_HANDLE;
  uint32_t cap = 0, bits = 0, flags = 0;
};
uint32_t OccArm(VkCommandBuffer command_buffer, VkQueryPool pool, uint32_t cap_pairs, const OccCtlArm* ctl = nullptr);
uint32_t OccCtlTake(const quest_occ::CtlRec** recs, uint64_t* refusals);
// Plan 4 (quest/occ/occ_ps_logic.h; gta4_quest_occ_truth_ps, default 0 = never called with a mode): OccPsNext
// (recorder thread, right before OccArm): a one-shot the NEXT OccArm takes at its entry (armed or refused) - the
// census frame's brackets go to the PIPELINE_STATISTICS pools `census` / `ctl` (the renderer reset them; no PRECISE
// flag), mode 1 every census draw / 2 the picked ones (quest_occ::PsPick), at most `cap` bracketed draws; or `refuse`:
// OccArm refuses the frame (code 9) so no occlusion data enters a PS lap. OccPsTake (after OccDisarm): the mode the
// disarmed frame ran (0 = occlusion) and its unbracketed draws (skip: not picked, over: past `cap`).
void OccPsNext(VkQueryPool census, VkQueryPool ctl, uint32_t mode, uint32_t cap, bool refuse);
uint32_t OccPsTake(uint64_t* skip, uint64_t* over);
void OccMark(VkCommandBuffer command_buffer, uint16_t cls);
// OccLoopTop: the record loop reached a later command (not a carrier): the mark goes stale. OccIssue: the A-full run
// issue's start (true) / end (false): its draws keep the last member's mark (quest_occ::MarkState).
void OccLoopTop(VkCommandBuffer command_buffer);
void OccIssue(VkCommandBuffer command_buffer, bool begin);
// quest/occ/occ_split_rec.inc; gta4_quest_occ_split, default 0: the split census' note of the marked command (stored
// for its first Vulkan draw; nothing is recorded).
void OccSplitNote(VkCommandBuffer command_buffer, const quest_occ::SplitInfo& sp);
uint32_t OccDisarm(VkCommandBuffer command_buffer, const quest_occ::Draw** draws, uint64_t* counts,
                   uint32_t* window_bits);

// The device function table entries the stereo layer wraps (filled by the
// SDK's VulkanDevice right after loading its functions; the wrappers are
// written back into the same slots).
struct DeviceSlots {
  VkDevice device = VK_NULL_HANDLE;
  VkPhysicalDeviceMemoryProperties memory{};
  PFN_vkCmdBeginRendering* CmdBeginRendering = nullptr;
  PFN_vkCmdEndRendering* CmdEndRendering = nullptr;
  PFN_vkCmdBindPipeline* CmdBindPipeline = nullptr;
  PFN_vkCmdBindDescriptorSets* CmdBindDescriptorSets = nullptr;
  PFN_vkCmdBindVertexBuffers* CmdBindVertexBuffers = nullptr;
  PFN_vkCmdBindIndexBuffer* CmdBindIndexBuffer = nullptr;
  PFN_vkCmdPushConstants* CmdPushConstants = nullptr;
  PFN_vkCmdSetViewport* CmdSetViewport = nullptr;
  PFN_vkCmdSetScissor* CmdSetScissor = nullptr;
  PFN_vkCmdSetStencilCompareMask* CmdSetStencilCompareMask = nullptr;
  PFN_vkCmdSetStencilWriteMask* CmdSetStencilWriteMask = nullptr;
  PFN_vkCmdSetStencilReference* CmdSetStencilReference = nullptr;
  PFN_vkCmdSetDepthBias* CmdSetDepthBias = nullptr;
  PFN_vkCmdSetBlendConstants* CmdSetBlendConstants = nullptr;
  PFN_vkCmdDraw* CmdDraw = nullptr;
  PFN_vkCmdDrawIndexed* CmdDrawIndexed = nullptr;
  PFN_vkCmdClearAttachments* CmdClearAttachments = nullptr;
  PFN_vkCmdPipelineBarrier* CmdPipelineBarrier = nullptr;
  PFN_vkCmdCopyImage* CmdCopyImage = nullptr;
  PFN_vkCmdBlitImage* CmdBlitImage = nullptr;
  PFN_vkCmdResolveImage* CmdResolveImage = nullptr;
  PFN_vkCmdClearColorImage* CmdClearColorImage = nullptr;
  PFN_vkCmdClearDepthStencilImage* CmdClearDepthStencilImage = nullptr;
  PFN_vkCmdCopyBufferToImage* CmdCopyBufferToImage = nullptr;
  PFN_vkCreateImage* CreateImage = nullptr;
  PFN_vkDestroyImage* DestroyImage = nullptr;
  PFN_vkCreateImageView* CreateImageView = nullptr;
  PFN_vkDestroyImageView* DestroyImageView = nullptr;
  PFN_vkCreateDescriptorSetLayout* CreateDescriptorSetLayout = nullptr;
  PFN_vkAllocateDescriptorSets* AllocateDescriptorSets = nullptr;
  PFN_vkUpdateDescriptorSets* UpdateDescriptorSets = nullptr;
  PFN_vkResetDescriptorPool* ResetDescriptorPool = nullptr;
  PFN_vkDestroyDescriptorPool* DestroyDescriptorPool = nullptr;
  PFN_vkFreeDescriptorSets* FreeDescriptorSets = nullptr;
  PFN_vkCreateGraphicsPipelines* CreateGraphicsPipelines = nullptr;  // M5 foveation
  // multiview: shader module and pipeline variants with viewMask 0b11.
  PFN_vkCreateShaderModule* CreateShaderModule = nullptr;
  PFN_vkDestroyShaderModule* DestroyShaderModule = nullptr;
  PFN_vkDestroyPipeline* DestroyPipeline = nullptr;
  // M5 async right eye: commands that may write what a deferred right-eye
  // command reads (flush points).
  PFN_vkCmdCopyBuffer* CmdCopyBuffer = nullptr;
  PFN_vkCmdFillBuffer* CmdFillBuffer = nullptr;
  PFN_vkCmdCopyImageToBuffer* CmdCopyImageToBuffer = nullptr;
  PFN_vkCmdDispatch* CmdDispatch = nullptr;
  // M6: push constants are undefined after these (eye block bookkeeping).
  PFN_vkBeginCommandBuffer* BeginCommandBuffer = nullptr;
  PFN_vkCmdExecuteCommands* CmdExecuteCommands = nullptr;
  // M7: diagnostics-only commands, routed through the deferred recording.
  PFN_vkCmdResetQueryPool* CmdResetQueryPool = nullptr;
  PFN_vkCmdBeginQuery* CmdBeginQuery = nullptr;
  PFN_vkCmdEndQuery* CmdEndQuery = nullptr;
  PFN_vkCmdWriteTimestamp* CmdWriteTimestamp = nullptr;
  // M9: the frame pool reset and begin go through the deferred recording.
  PFN_vkAllocateCommandBuffers* AllocateCommandBuffers = nullptr;
  PFN_vkResetCommandPool* ResetCommandPool = nullptr;
  // Used unwrapped by the stereo layer itself.
  PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements = nullptr;
  PFN_vkAllocateMemory AllocateMemory = nullptr;
  PFN_vkFreeMemory FreeMemory = nullptr;
  PFN_vkBindImageMemory BindImageMemory = nullptr;
  PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
  PFN_vkMapMemory MapMemory = nullptr;
};

// SDK device creation (Android). Wraps the slots in place.
void InstallDeviceHooks(const DeviceSlots& slots);

// Native recorder thread, around one frame's recording into `command_buffer`
// (BeginFrame before RecordNativeFrame, EndFrame after the guest output
// release barrier, before vkEndCommandBuffer). `output` is the guest output
// image of this frame (width x height).
void BeginFrame(VkCommandBuffer command_buffer, VkImage output, uint32_t width, uint32_t height);
void EndFrame(VkCommandBuffer command_buffer);
// = M1 async submit (quest/stereo/m1_async_submit.h).
// SetM1Armed: the renderer's gta4_quest_m1_async_submit != 0 (latched per frame before BeginFrame). While armed,
// every deferred frame carries its own copy of the right-eye block to GtaVkPlay (read there at play time), so the
// next frame's BeginFrame may change it while this one still plays; off: nothing changes.
// trip_ms / abort_ms: the renderer's gta4_quest_m1_async_submit_trip_ms / _abort_ms for W3 (BeginFrame's wait before
// an eye-size change while a tail is outstanding: slow waits are counted, GtaVkPlay without progress for abort_ms
// aborts the process after the fatal hook).
void SetM1Armed(bool armed, uint32_t trip_ms, uint32_t abort_ms);
using M1FatalHook = void (*)(const char* site, uint64_t a, uint64_t b);
void SetM1FatalHook(M1FatalHook hook);
// GtaVkPlay's progress counter: chunks played, plus NotePlayProgress calls (the renderer's tail steps). The M1 waits
// abort only when it stops moving (a heavy frame still playing never trips them).
uint64_t PlayProgress();
void NotePlayProgress();
// True when the recorder thread's frame on `command_buffer` is deferred to GtaVkPlay and nothing needs it drained at
// its end (gpu scopes, flow dump, the O-GM oracle, an M5 right-eye secondary): EndFrameAsync may end it.
bool AsyncEndAllowed(VkCommandBuffer command_buffer);
// EndFrame without the drain: everything EndFrame does, except that instead of waiting for GtaVkPlay, `tail` is
// queued as the frame's LAST deferred call (GtaVkPlay runs it after every command of this frame and before any
// command of the next; its argument is the frame's command buffer) and the worker is woken. Returns false, doing
// nothing, when AsyncEndAllowed is false (the caller then uses EndFrame).
bool EndFrameAsync(VkCommandBuffer command_buffer, std::function<void(VkCommandBuffer)> tail);
// Any thread: waits (at most timeout_ns) until GtaVkPlay has played everything published. true = idle.
bool WaitPlayIdle(uint64_t timeout_ns);
// GtaVkPlay's backlog: chunks published and not yet played (+1 while one plays).
uint32_t DeferBacklog();
// Tails queued by EndFrameAsync and not yet run; BeginFrame's waits for an eye-size change (W3) since start.
uint64_t AsyncTailsOutstanding();
uint64_t AsyncW3Drains();
uint64_t AsyncW3Slow();  // ... of which waited longer than trip_ms

// The right-eye twin of `image` when the last frame that wrote it was
// rendered in stereo; VK_NULL_HANDLE otherwise. (XR ring copy.)
// earlier: *layer = the array layer of the right eye in the returned image (1
// when the twin is layer 1 of `image` itself, debug.gta4.layered_twins).
VkImage RightEye(VkImage image, uint32_t* layer = nullptr);
// The XR guest copy reads `image` (the presenter's guest output, 885) and its right-eye twin
// with raw device functions, past the stereo hooks; this marks both consumed for the dead skip
// (as the window paint's descriptor bind does). Without it, with gta4_quest_nd_post bit 1 (no
// window paint) a mailbox image unread by a window paint for kIdle frames would have its T7
// scope skipped while the XR copy still shows it. Any thread.
void ConsumeOutput(VkImage image);
// The RGBA8 eye companion E of this frame's guest output (T7 writes it, the XR copy reads it): its eye flag recomputed
// now (RightEye reads it) and E plus its twin marked consumed for good (ConsumeOutput), so the dead skip never idles E.
// Recorder thread, after BeginFrame.
void NoteOutputImage(VkImage image);
// quest/present/present_fb_dead_logic.h, gta4_quest_present_fb_consume: whether `image` is idle for the dead skip
// now (an eye image nobody consumed for kIdle frames: a scope writing only it or a transfer into it would be
// skipped), and with `consume` marks it (and its right-eye twin) consumed in this frame - a one-shot consumption,
// unlike ConsumeOutput's lasting one - so the writes recorded after the call in this frame
// run. The renderer calls it right before writing the frontbuffer texture a texture-path present samples later in
// the same frame. False when the dead skip is off (debug.gta4.dead_skip 0) or `image` is no eye image. Recorder
// thread.
bool FrameRead(VkImage image, bool consume);
// c3 (quest/n1/n1_f2.inc N1F2Neg813): after the renderer's own vkCmdClearColorImage of `image` outside a scope
// (recorder thread), the same clear queued for the right-eye twin (layer 1 of a layered twin), in order with the
// twinned barriers around it. The tape's clear hook does not twin out-of-scope clears (TransferTwins needs a source).
// False: no recorder / inside a scope / `image` is no eye image / no twin (nothing queued).
bool NdTwinClearColor(VkCommandBuffer cb, VkImage image, VkImageLayout layout, const VkClearColorValue& color,
                      const VkImageSubresourceRange& range);
// The clean picture under the panels (quest/xr/quest_hud_clean.h). Recorder thread, outside a scope, between the frame's
// finished picture `image` (in `layout`, width x height) and its first interface draw: the right eye's panel boxes are
// saved into a patch image and painted black. False: nothing recorded.
bool HudCleanRecord(VkCommandBuffer cb, VkImage image, VkImageLayout layout, uint32_t width, uint32_t height);
// O-G oracle (quest/deferred/nd_og_oracle.inc), recorder thread inside a
// frame: the right-eye twin of `view`, a view of an eye image (the view the right-eye replay
// substitutes for it; layer 1 of the image itself with layered twins). Created on first use,
// owned by the stereo layer and destroyed with `view`. VK_NULL_HANDLE when stereo is off or
// `view` is not a view of an eye image.
VkImageView NdTwinView(VkImageView view);
// R3 D4 (quest/deferred/nd_r3_chain.inc), recorder thread inside a frame: true when the NEXT
// frame is predicted to clamp eye scopes exactly like this one (both whole eyes, or both
// windowed: debug.gta4.eye_window_refresh schedule of the earlier version). A window rectangle
// change (eye_window_margin, runtime FOV) is not predicted: the caller re-checks the treatment
// (SameScopeTreatment) when it pays a debt in the next frame. False when stereo is off.
bool NdNextFrameWindowSame();
// Q3S PHASE A (quest/stereo/q3s_phase_logic.h, debug.gta4.q3s_whole), any thread: a consumer whose state only a REAL
// whole-eye frame advances asks for one on every frame it waits - N1's E after a legacy T7 ("periphery_init"), N1's
// F2-E window history (f2ewin[ref]), N2's MAT (warming / twin). The next scheduled refresh
// (debug.gta4.eye_window_refresh) is then not routed through the window path. Without the lever every scheduled
// refresh is real anyway: the call only counts (the Q3SPH line's debt= / ask=). who: quest_q3sph::WholeAsk.
inline constexpr int kQ3sAskPeriphery = 0, kQ3sAskF2Win = 1, kQ3sAskMat = 2;
void Q3sWholeAsk(int who) noexcept;
// R3 D2 (quest/deferred/nd_r3_chain.inc), any thread: true when an eye scope with a depth
// attachment may be foveated at the current VRS setting (level 4, or levels 1-3 with
// debug.gta4.vrs_mode != 0): D1a then keeps P4 / ps41 (nd_r3_plan.inc), so D2 does not plan
// past them. False when foveation is off or unavailable.
bool NdDepthScopesMayFoveate();
// 3.1 (quest/hiz/hiz_rec.inc HizZsrcFold; the census' VRS zone breakdown), any thread: the rate map of a foveated depth
// eye scope - debug.gta4.vrs level, map texel (pixels), level 4's inner radius, the eye image size. Returns
// NdDepthScopesMayFoveate() (false: no map; the outputs are still written). False when stereo is off.
bool NdVrsInfo(int* level, uint32_t* texel, float* periph_inner, uint32_t* eye_w, uint32_t* eye_h);
// R3 r3e D3 (quest/deferred/nd_r3_chain.inc), any thread: true when the right eye's replay takes
// the rate map its left scope began with (R0 RightFsrFromLeft: gta4_quest_right_fsr_from_left /
// debug.gta4.right_fsr_from_left). False (the default): the replay calls FoveationFor on the
// scope's stored VkRenderingInfo, whose attachment pointers are stale for scopes begun by the
// draw path and ended later (P11) - their right eye's rate is then undefined (r3e: P11's right
// eye evidently ran 1x1 at VRS 4).
bool NdRightFsrFromLeft();
// quest/deferred/nd_r3_plan.inc; decisions in quest/deferred/nd_r3_plan_logic.h: Recorder
// thread.
// NdEyeWindowFrame: this recorded frame's window bits (NdR3WindowFrameBits: 1 windows on, 2
// whole eyes, 4 previous frame whole / unknown, 8 windows changed, 16 previous frame changed)
// and its stereo frame serial; 0 when cb is not a recorded stereo frame.
uint32_t NdEyeWindowFrame(VkCommandBuffer command_buffer, uint64_t* serial);
// (WX0 x) true when cb is the recorded stereo frame whose window serial is `serial` (from NdEyeWindowFrame) and that
// frame is a whole frame by the eye_window_refresh period with both eye windows known - not a theater / eye_window 0
// whole frame (those can carry the same bits 2 on their first frame). Recorder thread, right after NdEyeWindowFrame.
// Host / non-recorder builds: false (WX0 then never skips).
bool NdWx0Scheduled(VkCommandBuffer cb, uint64_t serial);
// quest/nfg/nfg_ceiling.inc: the ceiling guard. While `bits` != 0 on this (the recorder's) thread, every
// dynamic-rendering scope begun and every image transfer (copy / blit / resolve / clear image) recorded on a
// recorded stereo frame is dropped for BOTH eyes through the dead-skip path (no begin, no draws, no end, no
// right-eye replay); barriers are recorded as usual, the dropped scope's inputs still count as consumed and its
// attachments are W1-stamped as on the base arm. GetScopeTreatment does not call such a scope a dead skip
// (ScopeTreatment::nfg_skip says it; no optimizer reads that). Outside a recorded frame nothing is dropped (counted
// as norec). Each drop is counted once, under `attr` (the innermost section's bit; 0 = bits). 0 = off.
void NfgSkip(VkCommandBuffer command_buffer, uint32_t bits, uint32_t attr);
// Cumulative counters of ceiling bit index `index` (0..kNfgCounterBits-1): dropped scopes, dropped transfers, armed
// outside a frame. (32, the whole ceiling word; quest/nfg/nfg_ceiling.inc static_asserts kCeilBitCount <= it.)
inline constexpr uint32_t kNfgCounterBits = 32;
void NfgTotals(uint32_t index, uint64_t* scopes, uint64_t* xfers, uint64_t* norec);
// The eye window rects (XRW) of the last windowed scope of command_buffer's frame; false: none / not taped.
bool NfgEyeWindow(VkCommandBuffer command_buffer, VkRect2D* left, VkRect2D* right);
// Cumulative eye scopes (each replayed for the right eye) and recorded frames: the tape's own proof that an arm's
// passes left both eyes (eye scopes per frame drop by the arm's scope count).
void NfgTapeScopes(uint64_t* eye_scopes, uint64_t* frames);
// W1 write tracking (the stamps NdR3W1Decide reads: unwindowed writes of eye images, other
// writes, executed copies). On while gta4_quest_nd_loads & 8; off forgets every stamp.
void NdSetW1Tracking(bool on);
// Arms the next vkCmdCopyImage recorded on cb (outside a scope): copied over each eye's window
// only (left image: left window; right twin: right window) when NdR3W1Decide says so, else as
// recorded. False: nothing armed (not a recorded stereo frame / inside a scope / tracking off).
bool NdClampNextCopy(VkCommandBuffer command_buffer);
// The NdR3W1Outcome of the last armed copy on cb (0 none), cleared by the call.
uint32_t NdTakeCopyClamp(VkCommandBuffer command_buffer);
// Clears `aspects` of the eye image of `view` to (depth, stencil) over `left` (the image) and
// its right twin over `right` (skipped when empty or `right_eye` is false): explicit areas, no
// window clamp, no dead skip; outside a scope of a recorded frame; the image (and twin, by the
// mirrored barriers) in DEPTH_STENCIL_ATTACHMENT_OPTIMAL. The image counts as written
// unwindowed for W1. False: nothing recorded (no recorded frame, in a scope, not an eye image).
bool NdClearEyeDepthStencil(VkCommandBuffer command_buffer, VkImageView view,
                            VkImageAspectFlags aspects, float depth, uint32_t stencil,
                            const VkRect2D& left, const VkRect2D& right, bool right_eye);

// M4b/M4c. The renderer's draw pipeline layouts (push range widened to 176
// bytes): every push on them is followed by the eye block at offset 64 -- the
// clip correction (mat4 m, vec4 o) and the camera shifts for VS (144) and PS (160);
// identity / zero on the left, the right eye's values in the replay.
// R7 v2 A-full S7: `c` is the nd layout (graphics_system nd_pipeline_layout_: the same sets
// 0..1 and push range, set 2 = the record window set); its binds and pushes are draw binds
// (EnsureEye, no host-set taint scan).
void SetDrawLayouts(VkPipelineLayout a, VkPipelineLayout b, VkPipelineLayout c = VK_NULL_HANDLE);
// BAKE pilot (quest/bake/bake_draw.inc): one more draw layout - the field draw's (the draw layout's sets 0..1 and
// push range, its own set 2): its binds and pushes are draw binds as `c`'s; VK_NULL_HANDLE to drop it.
void SetExtraDrawLayout(VkPipelineLayout d);
// Patches a guest shader (stereo_spirv.h): VS clip correction, VS/PS camera
// position; counts the results. `name` is for logs and dumps. affine_tail (K1-S,
// gta4_quest_k1_eye_affine latched by the renderer): the VS tail p + o instead of m * p + o
// (stereo_spirv.h PatchVertexEyeMatrix, exactness in k1_spirv.h); false: as before.
void PatchGuestShader(std::vector<uint32_t>& spirv, bool vertex, const char* name,
                      bool affine_tail = false);
// M4c read taint. The views the next draw samples: a shared pass that samples
// an eye image makes its attachments eye images (rendered per eye from the
// next frame on), e.g. the bloom / depth-of-field downsample chain.
void NoteSampledViews(VkCommandBuffer command_buffer, const VkImageView* views, uint32_t count);
// The pixel shader (file name, a stable pointer) of the next draw: names the
// scope in the debug.gta4.gpu_scopes table. Free unless the table is on.
void NoteDrawShader(VkCommandBuffer command_buffer, const char* pixel_shader);
// Flow dump: true while this frame is being dumped; a renderer host pass
// (resolve conversion, materialization, depth handoff) describes itself.
bool FlowActive();
// quest/cpu/cpu_buckets.inc, gta4_quest_cpu_buckets: the GtaVkPlay worker's pthread_t as an
// integer (0 = not started; its CPU clock: pthread_getcpuclockid), and the deferral's running
// totals since start: the recorder's wall wait in EndFrame's Drain (ns), the syncs (a
// recorder-side wait for the worker mid-frame) and the deferred frames.
uint64_t VkPlayThread();
void DeferTotals(uint64_t* end_wait_ns, uint64_t* syncs, uint64_t* frames);
void NoteHostPass(VkCommandBuffer command_buffer, const char* text);
// quest/cpu/r11_cuts.inc: the renderer's gta4_quest_r11 / gta4_quest_r11_check bits, once per
// recorded frame (bit 8: the de-duplicated dead-image consumption of NoteSampledViews,
// r11_view_dedup.h); the running totals of that path (quest_r11::ViewTotal order, 6 values; read on
// the recording thread); and the live dynamic state of `command_buffer` as the stereo layer tracked
// it from the calls that really went into it (false: no stereo recorder for it). Stencil values -1 =
// never set; `valid` bits: 1 viewport, 2 scissor (as passed, before the eye-window clamp), 4 depth
// bias, 8 blend constants.
void SetR11Flags(uint32_t bits, uint32_t check);
void R11ViewTotals(uint64_t* out);
// quest/cpu/r112_cuts.inc: the renderer's gta4_quest_r112 / _check bits of the stereo layer (4:
// slim W-hooks, 256: ndtile::Probe early-out; check bits act only with their bit), once per
// recorded frame; and the layer's running totals in quest_r112::Counter order (kCount values; only
// kHk* / kTp* are its own, the rest 0).
void SetR112Flags(uint32_t bits, uint32_t check);
void R112Totals(uint64_t* out);
// quest/cpu/r113_cuts.inc: the renderer's gta4_quest_r113 / _check bits of the stereo layer (8: draw
// packets; check bits act only with their bit), once per recorded frame between frames; and the layer's
// running totals in quest_r113::Counter order (kCount values; only kPk* are its own, the rest 0).
void SetR113Flags(uint32_t bits, uint32_t check);
void R113Totals(uint64_t* out);
// quest/gbar/gbar.inc: the renderer's gta4_quest_bar_narrow (effective mode, quest_gbar::GbarEffectiveMode: 0
// today, 2 the DIAGNOSTIC ceiling)
// | 0x100 when gta4_quest_bar_census is on, once per recorded frame (0: WPipelineBarrier does one relaxed load);
// the layer's running census totals in quest_gbar::Count order (kCCount values); GbarSite: the site of the NEXT
// vkCmdPipelineBarrier on this thread (quest_gbar::Site, one-shot; the renderer calls it only with the census on).
void SetGbarFlags(uint32_t bits);
void GbarTotals(uint64_t* out);
void GbarSite(uint8_t site);
// Cxmark (debug.gta4.cxmark, graphics_system.cpp cxmark:): true only when `image` / `view` are known to the layer as
// one shared 2048x2048 R16G16_SFLOAT 2D image (one mip / layer) with no right-eye twin, not eye-locked, not tainted,
// not multiview, and the barrier ceiling (gta4_quest_bar_narrow) is off. Any thread.
bool CxAtlasShared(VkImage image, VkImageView view);
// quest/gbar/gds_logic.h: gta4_quest_ds_store_none (effective mode: 0 today, 1 stage R: STORE_OP_NONE for a depth
// / stencil aspect a right-eye replay provably never writes) | 0x100 when gta4_quest_ds_store_census is on, once
// per recorded frame (0: ReplayScope does one relaxed load); the running totals in quest_gbar::GdsCount order
// (kGdsCountN values).
void SetGdsFlags(uint32_t bits);
void GdsTotals(uint64_t* out);
struct LiveDynamic {
  uint64_t pipeline = 0;  // the renderer's handle (not a multiview / RP2 / U3 variant)
  uint32_t valid = 0;
  float viewport[6] = {};
  int64_t scissor[4] = {};
  float bias[3] = {};
  float blend[4] = {};
  int64_t stencil_compare[2] = {-1, -1}, stencil_write[2] = {-1, -1}, stencil_ref[2] = {-1, -1};
};
bool GetLiveDynamic(VkCommandBuffer command_buffer, LiveDynamic* out);
// M4c. False in VR (XR device hooks installed) unless debug.gta4.vr_motion_blur
// is 1: the game's motion blur reprojects with the centre camera's previous
// frame, which drags a ghost of every object towards the left eye's position
// in the right eye, and camera motion blur is uncomfortable in a headset.
bool MotionBlurAllowed();

// GPU (T4): how vkCmdBeginRendering with `info` on `command_buffer` would be
// treated by the stereo layer right now (mirrors WBeginRendering; only the
// attachment views and renderArea are read). The renderer moves a deferred
// clear scope's load-op clears into the next scope only when both get the same
// treatment, so the clears land on the same pixels of both eyes.
struct ScopeTreatment {
  uint8_t kind = 0;            // 0 not recorded (pass-through), 1 eye, 2 mixed, 3 shared
  bool dead_skip = false;      // Skipped (every attachment an idle eye image)
  bool multiview = false;      // May render as one multiview pass
  VkRect2D left_area{};        // the render area the scope begins with (window)
  VkRect2D right_area{};       // eye scopes: the right eye's replay render area
  // The left scope would begin with the M5 rate map (FoveationFor: eye scope with a depth
  // attachment, VRS level / mode). Not compared by SameScopeTreatment (load-op clears and
  // copies do not depend on it); compared by D1a (a scope without its depth attachment is
  // never foveated, so D1a is refused when the attached one would be).
  bool foveated = false;
  // A ceiling arm (NfgSkip) is armed: the real begin drops this scope. Informational only: NOT compared by
  // SameScopeTreatment and read by no optimizer (they decide as on the base arm; dead_skip stays 's).
  bool nfg_skip = false;
};
ScopeTreatment GetScopeTreatment(VkCommandBuffer command_buffer, const VkRenderingInfo& info);
// Same treatment (a multiview candidate never matches: its area depends on
// view creation and blocked scope keys, decided only at the real begin).
bool SameScopeTreatment(const ScopeTreatment& a, const ScopeTreatment& b);

}  // namespace quest_stereo
