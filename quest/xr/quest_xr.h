// OpenXR presentation of the game's guest output (M2 "theater").
//
// The SDK creates its Vulkan instance and device through these calls, so the
// game and OpenXR share one VkDevice. The presenter hands every new guest
// output image to BeginGuestCopy/EndGuestCopy (a blit into a small ring); a
// private XR thread copies the newest finished ring image into an OpenXR quad
// layer swapchain. The XR thread never waits for the game.
#pragma once

#include <cstdint>

#include "quest_hud_clean.h"
#include "quest_pad.h"

// Same Vulkan configuration as the SDK (rex/ui/vulkan/api.h), so this header
// can be included before or after it.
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

namespace quest_xr {

// Android only; false everywhere else and whenever OpenXR is unavailable.
bool Active();

// Creates the instance through XR_KHR_vulkan_enable2. Returns false when
// OpenXR is unavailable or disabled: the caller then creates it itself.
// *result is the Vulkan result when true is returned.
bool CreateVulkanInstance(PFN_vkGetInstanceProcAddr get_instance_proc_addr,
                          const VkInstanceCreateInfo& info, VkInstance* out, VkResult* result);

// Creates the device through OpenXR, with one extra private queue in `family`
// (the SDK's graphics family) for the XR thread. Returns false when OpenXR did
// not create the instance or the physical device differs from OpenXR's.
// debug.gta4.xr_queue_prio 1/2/3 asks for the split layout instead (the XR queue in its own create-info at
// global priority HIGH, the game's create-info protected-capable; see GameQueue), with today's layout as the
// fallback of any failed precondition, split create or game queue resolve. SPLIT_HIGH (1/2) is a known
// deviation from VUID-VkDeviceCreateInfo-pQueueCreateInfos-06654 (two create-infos of one family with
// different global priorities; Adreno accepts it, as in RDR1 VulkanBootstrap.cpp:252-256); SPLIT_NORMAL (3)
// is spec-valid.
bool CreateVulkanDevice(VkInstance instance, VkPhysicalDevice physical,
                        const VkDeviceCreateInfo& info, uint32_t family, VkDevice* out,
                        VkResult* result);

// Stops the XR thread and releases every XR/Vulkan object made here.
void BeforeDestroyDevice(VkDevice device);

// M5 foveation: whether CreateVulkanDevice enabled VK_KHR_fragment_shading_rate
// (pipeline + attachment rates) and an R8_UINT linear rate attachment works;
// the attachment texel size (pixels per map texel) when it did.
bool FragmentShadingRate(uint32_t* texel_width, uint32_t* texel_height);
// R7 v2 A-full S5: CreateVulkanDevice enabled shaderSampledImageArrayNonUniformIndexing
// (gta4_quest_nd_nonuniform / debug.gta4.nd_nonuniform at launch, device support). False
// otherwise, also when the SDK created the device itself.
bool NonUniformSampledEnabled();
// Eye windows: the part of the shared symmetric stereo frame that eye `eye` (0
// left, 1 right) sees, widened by debug.gta4.eye_window_margin degrees (default
// 4) for reprojection on head turns. Fractions of the frame x0, y0, x1, y1 (y
// down). False when off (debug.gta4.eye_window 0) or the eye FOVs are not known
// yet.
bool EyeWindow(int eye, float out[4]);
// how the pause menu's frames are rendered (xr_theater_logic.h PauseFrame): 0 as the world, 1 without the foveation
// map, 2 also without the right eye's stereo offset.
int PauseFrameMode();
// CPU scheduling: called often (every frame / batch) by the thread that plays
// `role` ("render", "recorder", "worker", "retirer", "vkplay", ...). Once a
// second it reads debug.gta4.sched_<role> = "nice" or "nice:cpumask" (hex mask
// of CPUs, e.g. 3c = the big cores 2-5) and applies it to the calling thread;
// empty = the built-in default for the role (none yet).
void ThreadRole(const char* role);
// The title's debug.gta4.spin_title_us spin and debug.gta4.fps_cap wait, called by SubmitTitleCommand after
// a captured Present released its capture lock.
void TitleAfterPresent();
// A device function of the SDK's device (vkGetDeviceProcAddr), for calls the
// SDK's function table does not carry.
PFN_vkVoidFunction DeviceProc(const char* name);
// The SDK's graphics queue family (the one the frame command buffers use).
uint32_t GraphicsFamily();
// setprop debug.gta4.xr_queue_prio 1/2/3 at device creation; RDR1 split queue layout: the SDK's queue fetch
// after CreateVulkanDevice. True = `*out` is the game queue `index` of `family`: in the split layout the game's
// queues are protected-capable (vkGetDeviceQueue2 handles, cached at creation) and plain
// vkGetDeviceQueue(family, 0) would return the XR thread's queue. A VK_NULL_HANDLE `*out` with true is an error
// (never fall back to vkGetDeviceQueue then). False = use vkGetDeviceQueue (today's layout, another device or
// family; always false off Android).
bool GameQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* out);
// debug.gta4.xr_dtrace 1 only; else nothing: the SDK's device creation hands over its vkEndCommandBuffer /
// vkQueueSubmit slots; the delivery trace wraps them (a begun recorder frame's GPU end stamp before its
// vkEndCommandBuffer, its submit event + injection bit 1's empty signal batch after its vkQueueSubmit, under the
// caller's queue lock; every other command buffer / submit passes through). quest/xr/xr_dtrace_dev.inc.
// D0 crash fix: also the table's VkDevice and its vkCmdResetQueryPool / vkCmdWriteTimestamp as they are at the end of
// the device creation (cmd tap -> stereo tape -> driver): the recorder frame's stamps are recorded through them, never
// with the driver's own entries (the stereo tape defers a frame's recording to its GtaVkPlay worker), and only into a
// command buffer of that device, with a query pool of that device.
void DtWrapDevice(VkDevice device, PFN_vkEndCommandBuffer* end_command_buffer, PFN_vkQueueSubmit* queue_submit,
                  PFN_vkCmdResetQueryPool cmd_reset_query_pool, PFN_vkCmdWriteTimestamp cmd_write_timestamp);

// Presenter thread. BeginGuestCopy records (and ends) a command buffer that
// blits the guest output image (R16G16B16A16_SFLOAT holding sRGB-encoded
// values, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, left in that layout) into
// a free ring slot. The caller submits it on the SDK graphics queue with
// `fence`, then calls EndGuestCopy with whether the submission was accepted.
// K5-b: with debug.gta4.guest_prerec 1 `command` is a pre-recorded buffer
// (no ONE_TIME_SUBMIT; resubmitted while the slot's fence guards it). `check`,
// when set (guest_check, debug only), must follow `command` in the SAME
// vkQueueSubmit. `submit_ms` (caller, optional): CPU of that vkQueueSubmit.
// R10-post: `publication` = the Presenter publication serial of the consumed mailbox image (0 = unknown). With
// gta4_quest_nd_post bit 2 a call for the publication the ring already holds returns false (nothing to submit) or, for
// an oracle sample (o2), true with post_check set: `command` is then the sample alone (no ring slot written, slot -1),
// submitted the same way (same access ticket, `fence`), then EndGuestCopy as usual.
// G3 (only with setprop debug.gta4.xr_g3 2 at launch): g3_target >= 0 means `command` writes the frame straight into
// an XR swapchain image (slot -1, fence VK_NULL_HANDLE, `check` = the oracle reference when sampled). The caller adds
// the timeline signal (g3_semaphore = g3_value) to that submit (ImageAccessSubmit::Attach's extra signal); only when
// the submit was not made or failed, it calls SignalGuestCopy on the SAME queue. It stores "the value is signalled" in
// g3_signaled and calls EndGuestCopy as usual. g3_target -1 (always without G3): the struct and the calls are exactly
// as before (g3_semaphore VK_NULL_HANDLE: no extra signal).
struct GuestCopy {
  VkCommandBuffer command = VK_NULL_HANDLE;
  VkCommandBuffer check = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  int slot = -1;
  double submit_ms = 0.0;
  bool post_check = false;
  int g3_target = -1;  // The target written (-1: a ring copy)
  int g3_victim = -1;  // G3 oracle neg 6: the other target whose image the write went to
  VkSemaphore g3_semaphore = VK_NULL_HANDLE;  // Timeline signalled with g3_value by SignalGuestCopy
  uint64_t g3_value = 0;
  bool g3_signaled = false;  // SignalGuestCopy's result (set by the caller)
  uint64_t queue = 0;  // The VkQueue XR-1 went to (set by the caller before EndGuestCopy; the trace's)
  // quest/xr/xr_dl.inc; debug.gta4.xr_latch_submit only, VK_NULL_HANDLE otherwise: the ring copy's submit also signals
  // this timeline semaphore = xr1_value (the slot's serial) as ImageAccessSubmit::Attach's extra signal (never together
  // with a G3 write: exclusive). Nothing else for the caller: a value that was not submitted is never waited for, and
  // it is never host-signalled. `queue` above is D1's single-queue check too.
  VkSemaphore xr1_tl = VK_NULL_HANDLE;
  uint64_t xr1_value = 0;
};
// quest/n1/n1_logic.h: a publication T7 wrote into the mailbox image's RGBA8 eye companion E. `guest` (BeginGuestCopy's
// first argument) is then the image the slot gets (E, or 885 on a control sample); the pose tags, the AppSW depth plan,
// the XRW pose and the G3 lookup key on pose_key (885), never on the source. copy = vkCmdCopyImage (E, RGBA8, same
// extent as the ring: a raw copy) in place of the blit. sample (O-S0, bit 16; bits 0-2 = kind, bit 3 = the S0x module):
// 1 the oracle (the slot shows E, the check blits pose_key), 2 / 3 / 4 the controls c1 shift / c2 dither x4 / c3 stale
// E (the slot shows pose_key blitted, the check copies check_src = E; c1 shifted by check_shift texels); compared on
// the CPU after the fence (NdN1DiffStats), tallied for the GTA4NFG n1 line (N1OracleTotals). nullptr = today's copy.
struct N1GuestCopy {
  VkImage pose_key = VK_NULL_HANDLE;
  bool copy = false;
  uint8_t sample = 0;
  // the publication's class (quest_n1::kN1TagShowE | kN1TagTail | kN1TagWhole): written next to an xr_capture of this
  // slot as xr_capture_N.txt "n1_tag=<n>" (n1_tailcap.sh proves TAIL took the captured frame)
  uint8_t tag = 0;
  VkImage check_src = VK_NULL_HANDLE;
  bool check_copy = false;
  int32_t check_shift = 0;
};
bool BeginGuestCopy(VkImage guest, uint32_t width, uint32_t height, GuestCopy* out,
                    uint64_t publication = 0, const N1GuestCopy* n1 = nullptr);
// N1 S0 (recorder thread, once per present): 0 = the XR-1 copy of a guest image of this extent can be a raw
// vkCmdCopyImage into the ring; 1 = no ring yet or another extent (the LINEAR blit path); 2 = G3 direct writes on.
uint32_t N1RingCheck(uint32_t width, uint32_t height);
// N1 O-S0 tallies (cumulative; any thread) as raw words in quest/n1/n1_logic.h's kXw* layout (count words).
void N1OracleTotals(uint64_t* words, uint32_t count);
// Returns the copy ticket of an accepted submit (0 when not submitted). GuestCopyDoneTicket (any
// thread): every submit with a ticket <= it has finished on the GPU (R10-post: the XR-only paint
// keeps its guest image alive until then; the window paint does it with its own later submission).
uint64_t EndGuestCopy(const GuestCopy& copy, bool submitted);
uint64_t GuestCopyDoneTicket();
// For a G3 write whose own submit was not made or failed: an empty submit on `queue` (the queue of the write's submit,
// its queue lock held) that signals copy.g3_semaphore = copy.g3_value; when that submit fails too, the value is
// signalled from the host after every earlier value was reached (bounded 1 s). False = the value stays unsignalled (or
// copy is no G3 write).
bool SignalGuestCopy(const GuestCopy& copy, VkQueue queue);

// The clean picture under the panels (quest_hud_clean.h). Recorder thread, once per recorded frame before its first
// interface draw: false = nothing to save. `patch` (rests in TRANSFER_SRC once written) gets the boxes, `black` holds
// zeros for at least one atlas cell. HudCleanCommit after the commands were recorded: the frame's tag names its patch.
struct HudCleanJob {
  quest_hud_clean::Frame frame;
  VkImage patch = VK_NULL_HANDLE;
  VkBuffer black = VK_NULL_HANDLE;
};
bool HudCleanBegin(uint32_t width, uint32_t height, HudCleanJob* job);
void HudCleanCommit(const HudCleanJob& job);

// gta4_quest_nd_post & the known bits (1 P1 no window paint while XR is active, 2 P2 one guest
// copy per publication); any thread, live. NotePostPaint: presenter thread, the paint decision
// of each PaintAndPresentImpl call (NdPostPaintReason), the "XR post" log line.
uint32_t PostBits();
// gta4_quest_nd_post_ui_ms (bit 4: minimum ms between full UI-drawer window paints while XR runs).
uint32_t PostUiTickMs();
void NotePostPaint(uint32_t reason);

// The stereo layer's vkDestroyImage hook (any thread, after the image left its
// own tables) and the stereo twin teardown report every image destruction here:
// pre-recorded guest copies naming a destroyed image are dropped before a
// reused handle can match them. ImageDestroyWatchInstalled is called once by
// the stereo layer when its vkDestroyImage hook is in place; without it
// guest_prerec stays on the old path.
void ImageDestroyed(VkImage image);
void ImageDestroyWatchInstalled();

// Presenter thread, per window paint (PaintAndPresentImpl): CPU of
// vkResetCommandPool + vkBeginCommandBuffer, of vkEndCommandBuffer, and of the
// recording span between them without the swapchain acquire and the XR guest
// copy. Logged in the "XR guest prerec" line (5 s means).
void NoteWindowPaint(double reset_begin_ms, double end_ms, double record_ms);

// quest/nfg/nfg_ceiling.inc: the renderer's latched debug.gta4.nfg_ceiling bits (once per present); bit 1 drops the
// XR-1 colour blits (both eyes; barriers and the AppSW depth copy stay; pre-recorded guest copies fall back to
// per-copy recording while it is on). NfgXr1Skipped: copies whose colour blits were dropped.
void NfgSetCeiling(uint32_t bits);
uint64_t NfgXr1Skipped();
// Ceiling 8192 "xr1" drops the XR-1 colour blits alone (T7 stays); NfgXr1OnlySkipped counts the copies it dropped
// while bit 1 was clear (bit 1's are NfgXr1Skipped).
uint64_t NfgXr1OnlySkipped();

// Touch controllers as a pad: quest_pad.h.

}  // namespace quest_xr
