// TAA:
// an earlier port TAA v1 (pass T1 + optional SH; no jitter, no motion vectors) ported to both real eyes of the GTA IV
// stereo frame. Part of quest/deferred, included by graphics_system.cpp inside rex::graphics::gta4_native after
// xr/xr_appsw_rec.inc (it uses NdLog / NdNowNs, ImageLayoutSynchronization, AppswRecReadLayout, quest_stereo,
// quest_xr). Pure decisions, constants and the reprojection model: nd_taa_logic.h; host test
// quest/deferred/tests/run_taa_tests.sh; shaders quest/deferred/shaders/nd_taa_{resolve,sharpen}.comp (header
// nd_taa_spv.h, quest/tools/nd/build_taa_shaders.sh).
//
// gta4_quest_taa (hot reload; the VR menu GRAPHICS > TAA drives it; setprop debug.gta4.taa 0 / 1 / 2 overrides it,
// read every 64th frame; default 0 = today's path byte for byte: one cvar load per frame, taa_ stays null, no Vulkan
// object, no barrier, no scope split):
//   1 T1 on both eyes right after the frame's final composite (the composites F6AE / 7756 / 5D2A, the last such draw of
//      the frame) and before the first HUD draw: the HUD stays sharp and never enters the history (the earlier port's
//      pre-HUD snapshot, here for free: the HUD is drawn later into the same target);
//   2  1 + SH (the earlier port TAA SHARP, 0.5; display only). (The XR compositor's SHARPEN QUALITY is on by default anyway.)
//   3  TAA LITE (the full T1 measured ~6.3 ms GPU per frame on the headset): the RDR1 Quest TAA LITE port
//      (nd_taa_logic.h "TAA LITE", shader nd_taa_lite.comp): one R8G8B8A8_UNORM history per eye (rgb = the displayed
//      colour, a = weight / 16; no depth plane; an 8-bit apply image, not the RGBA16F display), the 5-tap cross YCoCg
//      clip, ONE depth gather, the Catmull-Rom history (gta4_quest_taa_lite_cubic 1, RDR's default; 0 = one bilinear tap), no one-sided depth test,
//      fp16 math (gta4_quest_taa_lite_fp16), only the centred area (gta4_quest_taa_lite_area 70 % of width / height)
//      INTERSECTED with each eye's window; apply = the blit of the APPLY image (an R8G8B8A8_UNORM eye image the resolve
//      stores alongside the history: the same rgb, the scene's alpha - a blit of the history itself wrote weight / 16
//      into the eye's alpha; gta4_quest_taa_debug bit 8 = that pre-fix blit, for A/B). The same hook, camera, eye
//      windows, resets, trip and accounting as 1 / 2. The menu row TAA is OFF / LITE / FULL (index
//      1 = LITE = 3, index 2 = FULL = 1; quest/xr/quest_taa_menu.h).
// LITE record (TaaAtCommand, lite): the eye barriers (target -> sampled, depth -> read-only, the history slot written
// this frame -> GENERAL, the apply image -> GENERAL (discarded); the LITE history and apply images are EYE images -
// created at the eye size through the wrapped vkCreateImage like the display - so the right dispatch writes their twins
// and the stereo layer mirrors their barriers and the blit), then a GLOBAL memory barrier (shared: the one right-eye flush, before anything is bound; T1 flushes on
// its non-eye history barrier), T0, the LITE dispatch per eye over the union of the two (window n area) rectangles,
// barriers, the blit apply image -> composite target over that union (skipped when every processed eye reset: RDR's
// "nothing to apply"; gta4_quest_taa_debug bit 4 = blit anyway; the resolve stores the apply image only on frames that
// blit it), back, T1.
//
// WHERE / HOW (one frame): the record loop ends the composite's scope at the first command after it (TaaAtCommand),
// then OUTSIDE every scope: barriers (composite target -> sampled, the eye depth -> depth read-only, the history slot
// written this frame -> GENERAL, the display image -> GENERAL), timestamp T0, T1 dispatch of the left eye and of the
// right eye (16x8 groups over the union of the two eyes' windows; the full T1 only inside each eye's own window, the
// rest of the union a cheap scene copy - nd_taa_resolve.comp (f)), optional SH, barriers, then ONE vkCmdBlitImage
// display -> composite target over that rectangle (1:1, NEAREST: an exact format conversion; RGBA16F holds every 8- /
// 10-
// bit UNORM code exactly, so b = 0 pixels come back bit for bit), back to the target's tracked layout, timestamp T1.
// Why it works for the right eye without touching the stereo layer: the display image is created through the wrapped
// vkCreateImage at the eye size, so it IS an eye image with a twin (stereo_tape.cpp EyeLocked); the right dispatch
// writes that twin (quest_stereo::NdTwinView) from the twins of the composite target and the depth; the stereo layer
// mirrors the barriers and the blit (TransferTwins: eye -> eye = twin -> twin, layered twins included). The history
// images have 2 array layers (layer = eye), so they are never eye images (no twins, no mirroring).
// ONE right-eye flush per frame, before anything is bound (the stereo layer's RightFlush = vkCmdExecuteCommands of the
// right eye's secondary, after which every primary binding is undefined): the eye-image barriers (target, depth,
// display) go first and queue their twin barriers; the next barrier holds only the non-eye history images, so the
// stereo layer flushes the queue there (WPipelineBarrier: shared) - the right composite and the twin barriers are then
// complete - and the pipeline / push / sets bound after it stay valid: no dispatch finds anything pending (WDispatch
// would flush again). The mid barrier (T1 -> SH) mirrors nothing: the display's write -> read-modify-write needs no
// layout change, so it is a global memory barrier. The CPU time of that flush (the recorder waits for the async
// right-eye worker) is logged as flush_us.
// Mono (stereo off): the left eye only.
//
// Camera and projection (camera fix; gta4_quest_taa_cam_src /
// setprop debug.gta4.taa_cam_src): 0 auto = (1) xr: the frame camera quest_xr bound to this frame's present id
// (quest_xr::TaaFrameView: FrameCamera's view inverse grcViewport+0x140 of the SceneToGBuffer phase through the F1
// camera FIFO - the record AppSW P2 uses on device - and the scene projection +0x1C0), then (2) comp: the composite
// command's EnvironmentalDataV2, then (3) frame: the recorded frame's; 1 = xr only; 2 = env only (the first port's
// rule).
// The right eye = the frame camera + ipd (quest_xr::StereoIpd(), this frame's, set by the stereo layer's BeginFrame)
// along its right vector. A frame without a usable camera is not processed and resets the history (reason proj); its
// sub-reason is counted (refused[cam_none / cam_fields / cam_vi / cam_proj]), every
// source's outcome per frame too (cam[xr=ok/none/fields/vi/proj ...]), and the first occurrence of each (source,
// outcome) logs its matrices once ("taa: cam detail ...").
// Each eye's history remembers its camera source (NdTaaView::src = the frame's `used`); a frame whose source differs
// (auto mode: xr missing on one present, env taking over, and back) resets that history (reason src, nd_taa_logic.h
// NdTaaSourceReset): the xr and env cameras are not proven to be the same camera, and a few cm / one frame between them
// is below the jump / turn limits.
// Depth: the depth attachment of the last eye-size depth scope begun before the composite (the AppSW P2 rule,
// AppswRecNoteScope; TaaNoteScope runs at the same scope-begin hook while taa_frame_) = d810 AFTER H3 (glass,
// headlights, particles: 0.35-0.9 m behind a windshield). Since TAA reads the game's X2 copy 822 instead (d810 resolved
// BEFORE H3: the world behind the glass), picked as AppSW P2 does (
// F2', quest_census::Depth2Pick fed by TaaNoteResolve / TaaNoteScope, Depth822Check / Depth822Decide, the right eye
// through NdTwinView), d810 for both eyes when a check fails; gta4_quest_taa_depth822 / setprop debug.gta4.taa_depth822;
// counted depth822=ok/fb[why] in the 5 s line (nd_taa_logic.h NdTaaDepthCounts).
// lite_stats (nd_taa_logic.h "lite_stats"): every 8th LITE frame the shader counts per eye (processed /
// history inside / clipped / near field / b > 0 / b >= 0.9 / mean n / cheap) into a host-visible SSBO (binding 5, one
// block per frame slot and eye); TaaOnSlotCompleted adds the slot's words up, the 5 s line prints lite_stats[L ... R ...].
//
// Refused frames (counted, logged every 5 s; nd_taa_logic.h kNdTaaR*): no composite, a composite target / depth not
// usable, no camera (4 sub-reasons), a twin missing for one input while the target has one, a composite target shared
// by both eyes, the composite target dead-skipped, the pipelines / the images not created, no BLIT_DST, an empty
// rectangle, the hook missed, the trip latch.
// A refused frame is untouched (exactly TAA off) and resets both eyes' history.
// Accounting (fix): every frame counted in `frames` ends in exactly one of `active` / one refusal - no return after the
// frame counter is silent; the 5 s line prints unacc = frames - active - refusals (0; a non-zero value also logs "taa:
// WARNING ...").
//
// Trip (GPU hang safety; a HANG guard, not a budget; nd_taa_logic.h NdTaaTrip): the pass's own timestamps; one sample >
// 20 ms -> off for this launch ("taa: TRIPPED (hard)"); 3 in a row > max(gta4_quest_taa_trip_ms
// (16 ms), 3 x the running median of the last 32 samples), capped at 20 ms, after a warm-up of 4 samples -> off until
// TAA is switched off and on again ("taa: TRIPPED (slow)", "taa: trip re-armed"); quest/tools/m35/taa_gate.py drops
// every A/B round whose TAA arm tripped / was inactive / unaccounted. Samples > 5 ms are counted (over5). Tripped
// frames: refused[tripped].
// the trip above is gta4_quest_taa_full_trip 1 (the default).
// 0 = nd_taa_logic.h NdTaaFullGuard: hard limit gta4_quest_taa_full_hard_ms (100, 20..200), warm-up / gap / new-image
// samples exempt from the slow rule, the learned slow limit capped at 33 ms, an automatic re-arm after
// gta4_quest_taa_full_cool_s (5; x1/x1/x6/x24 while trips repeat) with a history reset, at most 3 re-arms per 60 s
// (state parked), 3 hard trips in 120 s = fault (off until TAA is switched off and on; the hard trips' times survive
// that), one sample > 1 s = hang (off for the launch); only the FULL family. Logs "taa: TRIPPED (hard|slow): FULL NOT
// RUNNING: ..." at a trip (taa_gate.py's pattern), "taa: FULL NOT RUNNING: ..." every 5 s while FULL is selected but
// held off (either guard), "taa: FULL re-armed after the cool-off", the 5 s line's full_guard[...], and tripped= latched
// for any window with a trip. FULL counters (gta4_quest_taa_full_stats) and the CEILING arms (gta4_quest_taa_full_ceil:
// 1 no display + no blit, 2 no history-depth plane - the picture is WRONG, diagnostics only, "taa: CEILING ARM .. ACTIVE"
// every 5 s; 4 the control) run the separate diag module (shaders/nd_taa_full_diag_spv.h) - full_diag[...] /
// full_stats[...].
// Log (logcat GTA4ND, every 5 s while on): "taa mode=.. debug=.. tripped=0|hard|slow frames=.. active=.. eyes=..
// unacc=.. resets[L none/hist/age/proj/jump/turn/mode/debug/src] resets[R ...] refused[...] cam_src=.. cam[xr=ok/none/
// fields/vi/proj comp=.. frame=..] used[xr:..,comp:..,frame:..] near=..m hint=..dm (hint_prop=1: setprop
// debug.gta4.taa_near_dm) rect=.. win=L x0-x1/R x0-x1 fmt=..
// gpu_us=avg/max n=.. over5=.. ts_lost=.. flush_us=avg/max trip=kind/ms/limit ..ms (now)/at ..ms (when it tripped)/
// floor ..ms/med ..ms/rearms .. secs=.. gpu_by[..] lite[..] depth822=ok:N/fb:N[why:n,..] (or depth822=off:N)
// lite_stats[L n=.. px=.. in=..% clip=..% near=..% b>0=..% b>=.9=..% nmean=.. | R ..] ".
//
// HOOKS (graphics_system.cpp; each one line behind the cvar / taa_ / taa_frame_ / taa_due_):
//   * RecordNativeFrame, after BloomOffFrameStart: TaaFrameStart (mode, the composite index -> taa_due_);
//   * scope begin (next to AppswRecNoteScope): TaaNoteScope while taa_frame_;
//   * record loop, after the bloom-off hook: command_index >= taa_due_ -> end the scope, TaaAtCommand;
//   * CompleteNativeFrameSlot: TaaOnSlotCompleted (GPU time, trip); teardown: TaaRelease.
//
// LIMITS: no jitter (the earlier port v1): a perfectly still head converges to today's image (AA comes from head motion; RDR1
// vrh08 finding); jitter = phase 2 (nd_taa_logic.h, not wired). Transparent / particle / water pixels reproject with
// the opaque depth (only the clip box protects them). The cost is NOT free as in the earlier port (the earlier port hid
// 1.4 ms of mono T1 under its own 30 fps cap; GTA IV is GPU-bound with two 1440x1488 eyes).

#include "deferred/nd_taa_logic.h"
#include "deferred/nd_taa_direct_logic.h"  // TAA DIRECT (nd_taa_direct.inc, below the cvars)
#include "deferred/nd_taa_full_v_logic.h"  // Exact FULL variants + O-FULL (nd_taa_full_v.inc, below the cvars)
#include "deferred/nd_taa_fp16_logic.h"  // FP16 probe (nd_taa_fp16.inc, below nd_taa_full_v.inc; research only)
#include "deferred/nd_taa_lite2_logic.h"  // TAA LITE2 (gta4_quest_taa 4): the pure rules (nd_taa_lite2.inc below)
#include "nfg/nfg_phase.h"  // quest_nfg::CeilDirty (the clean t1 / p2only ceiling keeps TAA direct)
// (deferred/nd_taa_spv.h and deferred/shaders/nd_taa_direct_spv.h, namespace ::quest_nd, are included at the top of
// graphics_system.cpp)

REXCVAR_DEFINE_UINT32(gta4_quest_taa, 0, "GTA IV/Graphics/Native Renderer",
                      "TAA on both eyes before the HUD (no jitter, depth + camera reprojection, YCoCg clip). 0 = off "
                      "(today's path), 1 = FULL (an earlier port TAA v1 port), 2 = FULL + light sharpen, 3 = LITE (the "
                      "RDR1 Quest TAA LITE port: 8-bit history, centred area), 4 = LITE2 (RDR1's LITE math as a fragment "
                      "pass on the FULL-direct skeleton; the area never below 70 % per axis). The VR menu TAA row (OFF "
                      "/ LITE / FULL / LITE WIDE) sets it; setprop debug.gta4.taa overrides")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_lite_area, 70, "GTA IV/Graphics/Native Renderer",
                      "TAA LITE: the resolved centred area in % of the eye's width and height (RDR1 "
                      "debug.rdrvr.vr.taa.lite.area; 70 = ~51 % of the pixels; margins rounded down to 16 px), "
                      "intersected with each eye's window. setprop debug.gta4.taa_lite_area overrides")
    .range(30, 100)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_taa_lite_cubic, true, "GTA IV/Graphics/Native Renderer",
                    "TAA LITE: the 5-tap Catmull-Rom history (RDR1 default); false = one bilinear tap. setprop "
                    "debug.gta4.taa_lite_cubic overrides")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_taa_lite_depth, true, "GTA IV/Graphics/Native Renderer",
                    "TAA LITE: reproject with the eye depth (one gather); false = rotation-only, no near field "
                    "(RDR1 debug.rdrvr.vr.taa.lite.depth)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_taa_lite_fp16, true, "GTA IV/Graphics/Native Renderer",
                    "TAA LITE: the fp16 resolve (RDR1 default); false = the fp32 pipeline. setprop "
                    "debug.gta4.taa_lite_fp16 overrides")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_lite_sharp, 0, "GTA IV/Graphics/Native Renderer",
                      "TAA LITE sharpness (RDR1 TAA LITE NORMAL / SHARP / SHARPER = sub-pixel weight k 1 / 2 / 4). "
                      "The VR menu TAA LITE SHARPNESS sets it; setprop debug.gta4.taa_lite_subpx (k in %) overrides")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_lite_wide, 0, "GTA IV/Graphics/Native Renderer",
                      "TAA LITE WIDE (look option, default 0): 1 = LITE over the whole eye window (area 100 %) with "
                      "FULL's history weights (k 0), SHARPNESS ignored. The VR menu TAA row option LITE WIDE sets it; "
                      "setprop debug.gta4.taa_lite_area / taa_lite_subpx still override")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_2d, 1, "GTA IV/Graphics/Native Renderer",
                      "TAA while the game picture is on the flat screen (cutscenes on SCREEN): 1 = LITE WIDE over the "
                      "whole picture whatever gta4_quest_taa says, 0 = gta4_quest_taa as in VR. The VR menu TAA IN 2D "
                      "row sets it; setprop debug.gta4.taa_2d overrides, a set debug.gta4.taa wins over both")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_debug, 0, "GTA IV/Graphics/Native Renderer",
                      "TAA debug bits (taa_debug): 1 reset every frame (must equal TAA off bit for bit), 2 "
                      "display pure TAA (no confidence blend), 4 display the reprojected history unclipped (LITE: "
                      "apply on reset frames too), 8 (LITE only) blit the history itself (the pre-fix apply: eye alpha "
                      "= weight / 16; cost A/B, not for play), 16 (LITE only) no apply at all (A3 H0b cost ceiling, not for "
                      "play). setprop debug.gta4.taa_debug overrides")
    .range(0, 31)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_taa_cur_scene, true, "GTA IV/Graphics/Native Renderer",
                    "TAA: accumulate this frame's pixel (a still view then shows today's image) instead of the 3x3 "
                    "Gaussian (taa_fxaa_current)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_clip, 1.25, "GTA IV/Graphics/Native Renderer",
                      "TAA: YCoCg clip box half-width in standard deviations (taa_clip)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_nmax_still, 10.0, "GTA IV/Graphics/Native Renderer",
                      "TAA: maximum history weight without camera motion (taa_nmax_still)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_nmax_moving, 5.0, "GTA IV/Graphics/Native Renderer",
                      "TAA: maximum history weight at gta4_quest_taa_motion_px of reprojection")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_motion_px, 6.0, "GTA IV/Graphics/Native Renderer",
                      "TAA: reprojection distance (px) at which gta4_quest_taa_nmax_moving applies")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_near_m, 1.6, "GTA IV/Graphics/Native Renderer",
                      "TAA: near-field distance (m) shown without TAA (cockpit, hands) when the VR camera gives "
                      "none (theater, the game's camera; the first-person hint: 1.0 m on foot and in a vehicle as "
                      "RDR1, 0.1 m in a parked / slow car); 0 = no near field. setprop debug.gta4.taa_near_dm "
                      "(decimetres) overrides the hint")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(gta4_quest_taa_depth822, true, "GTA IV/Graphics/Native Renderer",
                    "TAA: reproject with the game's X2 depth copy 822 (d810 before H3: no glass / headlight / "
                    "particle depth; AppSW P2's picker and checks), else d810 after H3 (the windshield at 0.35-0.9 m "
                    "zeroed the in-car TAA). setprop debug.gta4.taa_depth822 overrides")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_depth_test_m, 60.0, "GTA IV/Graphics/Native Renderer",
                      "TAA: disocclusion depth test only where the point or the history is nearer than this (m); "
                      "0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_max_age, 4, "GTA IV/Graphics/Native Renderer",
                      "TAA: history older than this many frames is not used")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_max_turn_deg, 25.0, "GTA IV/Graphics/Native Renderer",
                      "TAA: history rotated more than this (degrees) is not used")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_max_speed, 2.5, "GTA IV/Graphics/Native Renderer",
                      "TAA: history farther than this (m) per frame of its age is not used (cuts, teleports)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_sharpen, 0.5, "GTA IV/Graphics/Native Renderer",
                      "TAA: light sharpen amount of the displayed TAA image in mode 2 (not fed back)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_cam_src, 0, "GTA IV/Graphics/Native Renderer",
                      "TAA camera source: 0 auto (the frame camera quest_xr bound to the present - the AppSW P2 "
                      "record - then the composite's / the frame's EnvironmentalDataV2), 1 quest_xr only, 2 "
                      "EnvironmentalDataV2 only. setprop debug.gta4.taa_cam_src overrides")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_trip_ms, 16.0, "GTA IV/Graphics/Native Renderer",
                      "TAA hang guard: 3 GPU samples in a row above max(this (ms, 1..20), 3 x the median of the "
                      "last 32 samples), capped at 20 ms, switch TAA off until it is switched off and on again (one "
                      "sample > 20 ms: off for the launch). Not a budget: samples > 5 ms are only counted (over5)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// ---- FULL TAA measurement build ----------------
// Every switch below defaults to today's behaviour; setprop debug.gta4.taa_full_trip / taa_full_stats / taa_full_ceil
// override the cvars (read every 64th frame, as debug.gta4.taa).
REXCVAR_DEFINE_UINT32(gta4_quest_taa_full_trip, 1, "GTA IV/Graphics/Native Renderer",
                      "FULL TAA guard: 1 = today's NdTaaTrip latch (one GPU sample > 20 ms = FULL off for the launch; "
                      "the default until proven on the headset), 0 = the guard (hard limit gta4_quest_taa_full_hard_ms, "
                      "warm-up / gap samples exempt, automatic re-arm after gta4_quest_taa_full_cool_s (x1/x1/x6/x24 while "
                      "trips repeat) with a history reset, at most 3 re-arms per 60 s; 3 hard trips in 120 s = off until "
                      "TAA is switched off and on; one sample > 1 s = a GPU hang, off for the launch). LITE has no trip "
                      "either way. setprop debug.gta4.taa_full_trip overrides")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_full_hard_ms, 100.0, "GTA IV/Graphics/Native Renderer",
                      "FULL TAA guard (gta4_quest_taa_full_trip 0): the hard limit, one GPU sample above it (ms, "
                      "20..200) trips the guard (the 100 ms rule); 3 in 120 s = off until TAA is switched off and on")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_taa_full_cool_s, 5.0, "GTA IV/Graphics/Native Renderer",
                      "FULL TAA guard (gta4_quest_taa_full_trip 0): seconds FULL stays off after a trip before the "
                      "automatic re-arm (1..600)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_full_stats, 0, "GTA IV/Graphics/Native Renderer",
                      "FULL TAA counters (diagnostics only; the same shader source, but bitwise equality of the diag "
                      "module with the default one is NOT verified - no oracle yet): every N-th processed FULL frame "
                      "runs the diag module with the lite_stats words per eye (0 = never, the default: today's module, no "
                      "atomics, no HOST barrier; the 5 s line's full_stats[] shows n=0). setprop debug.gta4.taa_full_stats")
    .range(0, 1024)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_taa_full_ceil, 0, "GTA IV/Graphics/Native Renderer",
                      "FULL TAA COST CEILING arms (DIAGNOSTICS, the picture is WRONG, never a mode; default 0 = off): "
                      "bit 1 = no display store and no display -> target blit (prices an apply pass / direct write; the "
                      "screen shows TAA off), bit 2 = no history-depth plane read / write (prices R16F / gather variants; "
                      "no disocclusion test), bit 4 = CONTROL (alone: the diag module with no arm, the blit kept - prices "
                      "the module switch; run one control-vs-default pair before the ceiling laps), bit 8 = DIRECT net "
                      "ceiling (bit 1's arm + a store of the resolved colour as unorm8 into a scratch RGBA8 image of the "
                      "eye size: arm 8 minus arm 1 = the price of a direct eye-sized write; refused -> today's path when "
                      "the scratch cannot be created). A change of bits 1 / 2 / 8 resets the history. The third ceiling "
                      "(history reset every frame) is gta4_quest_taa_debug 1. setprop debug.gta4.taa_full_ceil overrides")
    .range(0, 15)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#include "deferred/nd_taa_direct.inc"  // TAA DIRECT: gta4_quest_taa_direct, TaaDirectGpu
#include "deferred/nd_taa_full_v.inc"  // Exact FULL variants + O-FULL: TaaFullVGpu
#include "deferred/nd_taa_fp16.inc"  // FP16 probe: gta4_quest_fp16_probe, TaaFp16Gpu
// CXWIN-TRIM (GPU ideas item 4.1): TAA DIRECT's windowed pre-copy E -> P (cxwin, nd_taa_eye.inc TaaEyeStage) clipped to
// the texels FULL 259 reads. Read at each cropped stage and kept in the plan (its recoveries use the plan's box). 0 =
// today, byte for byte (the default; the players' path).
REXCVAR_DEFINE_UINT32(gta4_quest_cxwin_trim, 0, "GTA IV/Graphics/Native Renderer",
                      "CXWIN-TRIM (TAA DIRECT windowed pre-copy, exact): 0 = off (today: the whole complement of the eye "
                      "windows' intersection is copied E -> P); 1 = copy only FULL 259's read box (the TAA rect + 1 "
                      "texel) aligned to 16 x 8 - the top band shrinks to rows 160-163 in profile 0212 (-29 %); 2 = the "
                      "exact 1-texel halo (row 163 only); 3 = NEGATIVE CONTROL (P magenta, the halo row not copied: the "
                      "picture differs at the TAA rect's top row - oracle use only); 4 = POISONED POSITIVE (P magenta "
                      "outside the copy, halo copied: must be exact). Log line CXTRIM. Hot")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// CXWIN-TRIM O-CXT-R: the recovery oracle. Oracle use only, default 0.
REXCVAR_DEFINE_UINT32(gta4_quest_cxwin_trim_rc, 0, "GTA IV/Graphics/Native Renderer",
                      "CXWIN-TRIM O-CXT-R (oracle only): 0 = off; N = every N-th cropped TAA DIRECT stage with "
                      "gta4_quest_cxwin_trim 1-4 is a recovery sample: that frame takes TaaEyeRecover instead of the "
                      "direct FULL (as a Matches miss; the picture is the stock path's) and right before the recovery "
                      "P and E are read back outside the keep box (both eyes) and compared. Positive sample: Layout's "
                      "untrimmed plan (equal = a trimmed recovery gives today's bytes); with gta4_quest_cxwin_trim_rc_neg "
                      "1 a mode-4 poisoned plan (negative control: must differ). Lines cxtrim-rc, CXTRIM rc=. Hot")
    .range(0, 1024)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_cxwin_trim_rc_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "CXWIN-TRIM O-CXT-R negative control: 1 = gta4_quest_cxwin_trim_rc's samples take a mode-4 "
                      "(magenta-poisoned) trimmed plan, P vs E outside the keep box must DIFF on both eyes (oracle "
                      "only). Hot")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
#include "deferred/nd_taa_eye.inc"
#include "deferred/nd_taa_lite2.inc"  // TAA LITE2: TaaLite2Gpu, its pipelines / images / draw
#include "deferred/nd_taa_nf_args.inc"  // TAA non-finite diagnostics: TaaNfArgs, hooks

namespace {
// The FULL diag module (shaders/nd_taa_full_diag_spv.h, nd_taa_resolve.comp -DND_TAA_FULL_DIAG): its own set layout
// (the default module's 7 bindings + 7 = the stats words), pipeline layout (the same push block), descriptor sets per
// (frame slot, eye) and one pipeline per variant (nd_taa_logic.h NdTaaFullDiagVariant), created when first asked for.
// Any failure refuses the diag for the launch (or that variant): the frame runs today's module.
struct TaaFullDiagGpu {
  const ui::vulkan::VulkanDevice* device = nullptr;
  bool tried = false, ok = false;
  // binding 9 (nd_taa_resolve.comp xe_direct): the DIRECT arm's scratch (R8G8B8A8_UNORM, 2 layers = eyes, STORAGE, at
  // the eye size; created at the first DIRECT frame, never presented, freed with the module) and a 1x1 dummy bound on
  // every other diag frame (the binding is statically used; never written there). Both are non-eye images (2 layers /
  // 1x1: no stereo twin). dummy_general: the dummy was moved to GENERAL (once, at its first frame).
  VkImage direct_img = VK_NULL_HANDLE, dummy_img = VK_NULL_HANDLE;
  VkDeviceMemory direct_mem = VK_NULL_HANDLE, dummy_mem = VK_NULL_HANDLE;
  VkImageView direct_view[2] = {}, dummy_view = VK_NULL_HANDLE;
  uint32_t direct_w = 0, direct_h = 0;
  bool direct_failed = false, dummy_general = false;
  VkShaderModule cs = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2][2] = {};  // [frame slot][eye]
  VkPipeline pipe[kNdTaaFullDiagVariants] = {};
  bool pipe_failed[kNdTaaFullDiagVariants] = {};
};

bool TaaFullDiagEnsure(TaaFullDiagGpu& g, const ui::vulkan::VulkanDevice* vd, uint32_t variant) {
  if (!variant || variant >= kNdTaaFullDiagVariants) return false;
  if (!g.tried) {
    g.tried = true;
    g.device = vd;
    if (!vd || !::quest_nd::kNdTaaFullDiagSpvValid) return false;
    const auto& dfn = vd->functions();
    const VkDevice device = vd->device();
    const auto fail = [&](const char* why) {
      NdLog(fmt::format("taa: FULL diag refused: {} (counters / ceiling arms off; today's FULL runs)", why));
      return false;
    };
    g.cs = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaFullDiagCsSpv,
                                                sizeof(::quest_nd::kNdTaaFullDiagCsSpv));
    if (!g.cs) return fail("shader module");
    const VkDescriptorType types[kNdTaaFullDiagBindings] = {
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    static_assert(kNdTaaFullDiagBinding == 7 && kNdTaaFullZwBinding == 8 && kNdTaaFullDirectBinding == 9 &&
                      kNdTaaFullDiagBindings == 10,
                  "nd_taa_resolve.comp ND_TAA_FULL_DIAG bindings 7 / 8 / 9");
    std::array<VkDescriptorSetLayoutBinding, kNdTaaFullDiagBindings> b{};
    for (uint32_t i = 0; i < kNdTaaFullDiagBindings; ++i) {
      b[i].binding = i;
      b[i].descriptorType = types[i];
      b[i].descriptorCount = 1;
      b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = kNdTaaFullDiagBindings;
    set_info.pBindings = b.data();
    if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &g.set_layout) != VK_SUCCESS) {
      g.set_layout = VK_NULL_HANDLE;
      return fail("set layout");
    }
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(NdTaaResolvePush)};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &g.set_layout;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &g.layout) != VK_SUCCESS) {
      g.layout = VK_NULL_HANDLE;
      return fail("pipeline layout");
    }
    const std::array<VkDescriptorPoolSize, 4> sizes{{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4 * 3},
                                                     {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4},
                                                     {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * 4},
                                                     {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * 2}}};
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 4;
    pool_info.poolSizeCount = uint32_t(sizes.size());
    pool_info.pPoolSizes = sizes.data();
    if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &g.pool) != VK_SUCCESS) {
      g.pool = VK_NULL_HANDLE;
      return fail("descriptor pool");
    }
    const VkDescriptorSetLayout layouts[4] = {g.set_layout, g.set_layout, g.set_layout, g.set_layout};
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = g.pool;
    allocate.descriptorSetCount = 4;
    allocate.pSetLayouts = layouts;
    if (dfn.vkAllocateDescriptorSets(device, &allocate, &g.sets[0][0]) != VK_SUCCESS) return fail("descriptor sets");
    // the 1x1 dummy of binding 9 (R8G8B8A8_UNORM storage: a format every Vulkan device supports for storage images)
    {
      VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
      info.imageType = VK_IMAGE_TYPE_2D;
      info.format = VK_FORMAT_R8G8B8A8_UNORM;
      info.extent = {1, 1, 1};
      info.mipLevels = 1;
      info.arrayLayers = 1;
      info.samples = VK_SAMPLE_COUNT_1_BIT;
      info.tiling = VK_IMAGE_TILING_OPTIMAL;
      info.usage = VK_IMAGE_USAGE_STORAGE_BIT;
      info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
      info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      if (!ui::vulkan::util::CreateDedicatedAllocationImage(vd, info, ui::vulkan::util::MemoryPurpose::kDeviceLocal,
                                                            g.dummy_img, g.dummy_mem)) {
        g.dummy_img = VK_NULL_HANDLE;
        g.dummy_mem = VK_NULL_HANDLE;
        return fail("binding 9 dummy image");
      }
      VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      vi.image = g.dummy_img;
      vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
      vi.format = VK_FORMAT_R8G8B8A8_UNORM;
      vi.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
      if (dfn.vkCreateImageView(device, &vi, nullptr, &g.dummy_view) != VK_SUCCESS) {
        g.dummy_view = VK_NULL_HANDLE;
        return fail("binding 9 dummy view");
      }
    }
    g.ok = true;
    NdLog("taa: FULL diag module ready (counters / ceiling arms; diagnostics only)");
  }
  if (!g.ok) return false;
  if (g.pipe[variant]) return true;
  if (g.pipe_failed[variant]) return false;
  const uint32_t sb = NdTaaFullDiagSpec(variant);  // (the control variant: every constant false)
  const VkBool32 spec[4] = {(sb & 1u) ? VK_TRUE : VK_FALSE, (sb & 2u) ? VK_TRUE : VK_FALSE,
                            (sb & 4u) ? VK_TRUE : VK_FALSE, (sb & 8u) ? VK_TRUE : VK_FALSE};
  const VkSpecializationMapEntry entries[4] = {{kNdTaaFullSpecStats, 0, sizeof(VkBool32)},
                                               {kNdTaaFullSpecNoDisplay, sizeof(VkBool32), sizeof(VkBool32)},
                                               {kNdTaaFullSpecNoHistDepth, 2 * sizeof(VkBool32), sizeof(VkBool32)},
                                               {kNdTaaFullSpecDirect, 3 * sizeof(VkBool32), sizeof(VkBool32)}};
  const VkSpecializationInfo spec_info{4, entries, sizeof(spec), spec};
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = g.cs;
  info.stage.pName = "main";
  info.stage.pSpecializationInfo = &spec_info;
  info.layout = g.layout;
  const auto& dfn = g.device->functions();
  if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, g.device->device(), &info, &g.pipe[variant]) !=
      VK_SUCCESS) {
    g.pipe[variant] = VK_NULL_HANDLE;
    g.pipe_failed[variant] = true;
    NdLog(fmt::format("taa: FULL diag variant {} pipeline FAILED (today's FULL runs on those frames)", variant));
    return false;
  }
  NdLog(fmt::format("taa: FULL diag variant {} ready (stats {} ceiling {})", variant, (sb & 1u) ? 1 : 0,
                    NdTaaFullCeilName(NdTaaFullDiagCeil(variant))));
  return true;
}

// The DIRECT arm's scratch at the eye size (nd_taa_logic.h NdTaaFullDirectGate): created once, at the first DIRECT
// frame; a failure refuses the arm for the launch (those frames run today's path, counted). Never replaced at another
// size (the in-flight slot may still write it): a size mismatch refuses the frame.
uint32_t TaaFullDiagDirectEnsure(TaaFullDiagGpu& g, uint32_t width, uint32_t height) {
  if (!g.ok) return kNdTaaDirectNoImage;
  if (!g.direct_img && !g.direct_failed) {
    const ui::vulkan::VulkanDevice* const vd = g.device;
    const auto& dfn = vd->functions();
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 2;  // (one layer per eye: a non-eye image, no stereo twin)
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_STORAGE_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool ok = width && height &&
              ui::vulkan::util::CreateDedicatedAllocationImage(vd, info, ui::vulkan::util::MemoryPurpose::kDeviceLocal,
                                                               g.direct_img, g.direct_mem);
    if (!ok) {
      g.direct_img = VK_NULL_HANDLE;
      g.direct_mem = VK_NULL_HANDLE;
    }
    for (uint32_t e = 0; e < 2 && ok; ++e) {
      VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      vi.image = g.direct_img;
      vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
      vi.format = VK_FORMAT_R8G8B8A8_UNORM;
      vi.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, e, 1);
      if (dfn.vkCreateImageView(vd->device(), &vi, nullptr, &g.direct_view[e]) != VK_SUCCESS) {
        g.direct_view[e] = VK_NULL_HANDLE;
        ok = false;
      }
    }
    if (!ok) {
      for (VkImageView& v : g.direct_view) {
        if (v) dfn.vkDestroyImageView(vd->device(), v, nullptr);
        v = VK_NULL_HANDLE;
      }
      if (g.direct_img) dfn.vkDestroyImage(vd->device(), g.direct_img, nullptr);
      if (g.direct_mem) dfn.vkFreeMemory(vd->device(), g.direct_mem, nullptr);
      g.direct_img = VK_NULL_HANDLE;
      g.direct_mem = VK_NULL_HANDLE;
      g.direct_failed = true;
      NdLog(fmt::format("taa: FULL DIRECT arm scratch {}x{} FAILED (the arm is refused for this launch: today's path)",
                        width, height));
    } else {
      g.direct_w = width;
      g.direct_h = height;
      NdLog(fmt::format("taa: FULL DIRECT arm scratch {}x{} x 2 R8G8B8A8_UNORM ready ({} MB; diagnostics only, never "
                        "presented)",
                        width, height, (uint64_t(width) * height * 8) >> 20));
    }
  }
  return NdTaaFullDirectGate(g.direct_img != VK_NULL_HANDLE, g.direct_w, g.direct_h, width, height);
}

void TaaFullDiagRelease(TaaFullDiagGpu& g) {
  if (!g.device) return;
  const auto& dfn = g.device->functions();
  const VkDevice device = g.device->device();
  for (VkImageView v : g.direct_view)
    if (v) dfn.vkDestroyImageView(device, v, nullptr);
  if (g.dummy_view) dfn.vkDestroyImageView(device, g.dummy_view, nullptr);
  if (g.direct_img) dfn.vkDestroyImage(device, g.direct_img, nullptr);
  if (g.direct_mem) dfn.vkFreeMemory(device, g.direct_mem, nullptr);
  if (g.dummy_img) dfn.vkDestroyImage(device, g.dummy_img, nullptr);
  if (g.dummy_mem) dfn.vkFreeMemory(device, g.dummy_mem, nullptr);
  for (VkPipeline p : g.pipe)
    if (p) dfn.vkDestroyPipeline(device, p, nullptr);
  if (g.pool) dfn.vkDestroyDescriptorPool(device, g.pool, nullptr);  // (frees the sets)
  if (g.layout) dfn.vkDestroyPipelineLayout(device, g.layout, nullptr);
  if (g.set_layout) dfn.vkDestroyDescriptorSetLayout(device, g.set_layout, nullptr);
  if (g.cs) dfn.vkDestroyShaderModule(device, g.cs, nullptr);
  g = TaaFullDiagGpu{};
}
}  // namespace

namespace {
// (the refusals of a report window: nd_taa_logic.h kNdTaaR*, the frame accounting)
constexpr uint64_t kTaaReportNs = 5000000000ull;
constexpr uint32_t kTaaReleaseAfterOff = 4;  // recorded frames with TAA off before its images are destroyed
}  // namespace

struct Gta4NativeGraphicsSystem::TaaState {
  const ui::vulkan::VulkanDevice* device = nullptr;
  // pipelines (once per device)
  bool tried = false, ok = false;
  VkShaderModule cs[3] = {};                  // 0 resolve (T1), 1 sharpen (SH), 2 LITE
  VkDescriptorSetLayout set_layout[3] = {};
  VkPipelineLayout layout[3] = {};
  VkPipeline pipe[4] = {};  // 0 resolve (T1), 1 sharpen (SH), 2 LITE fp32, 3 LITE fp16 (kHalf; null: the fp32 one runs)
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2][2][3] = {};  // [frame slot][eye][pass: T1, SH, LITE]
  VkSampler sampler = VK_NULL_HANDLE;          // linear clamp (history)
  VkSampler sampler_nearest = VK_NULL_HANDLE;  // nearest clamp (LITE: the depth gather, the eye's texelFetch)
  VkQueryPool qp = VK_NULL_HANDLE;     // (T0, T1) x 2 frame slots
  double tick_ns = 0.0;
  uint64_t mask = ~0ull;
  // resources (lazily, at the eye size; destroyed kTaaReleaseAfterOff frames after TAA went off)
  uint32_t width = 0, height = 0;
  bool res_failed = false, cleared = false;
  VkImage hist[2] = {}, hdepth[2] = {}, display = VK_NULL_HANDLE;
  VkDeviceMemory hist_mem[2] = {}, hdepth_mem[2] = {}, display_mem = VK_NULL_HANDLE;
  VkImageView hist_view[2][2] = {}, hdepth_view[2][2] = {};  // [slot][eye]
  VkImageView display_view = VK_NULL_HANDLE;
  // TAA LITE resources: 2 slots of R8G8B8A8_UNORM at the eye size, each an EYE image (its twin = the right eye's
  // history); destroyed kTaaReleaseAfterOff recorded frames after LITE stopped running (as the T1 ones after T1)
  uint32_t lite_width = 0, lite_height = 0;
  bool lite_res_failed = false, lite_cleared = false;
  VkImage lite_hist[2] = {};
  VkDeviceMemory lite_mem[2] = {};
  VkImageView lite_view[2] = {};
  VkImage lite_apply = VK_NULL_HANDLE;  // the apply image (R8G8B8A8_UNORM eye image: history rgb + the scene's alpha)
  VkDeviceMemory lite_apply_mem = VK_NULL_HANDLE;
  VkImageView lite_apply_view = VK_NULL_HANDLE;
  uint32_t full_unused = 0, lite_unused = 0;  // recorded frames each family's images went unused
  NdTaaFlat flat;                             // TAA IN 2D: the flat screen's own TAA is in force
  int prop_2d = -1;                           // setprop debug.gta4.taa_2d (-1: the cvar)
  bool lite_wide = false;                     // this frame's WIDE (the row or the flat screen)
  uint32_t family_prev = 0;                   // NdTaaFamily of the last frame (a switch resets the history)
  NdTaaArea lite_area;                        // LITE's rectangle memory (window n area unions)
  // LITE levers this frame (cvars, setprop overrides; -1 unset)
  int prop_lite_area = -1, prop_lite_cubic = -1, prop_lite_fp16 = -1, prop_lite_subpx = -1;
  uint32_t lite_area_pct = kNdTaaLiteAreaDefault;
  bool lite_cubic = true, lite_depth = true, lite_fp16 = true, lite_half_used = false;
  float lite_k = 1.0f;
  uint64_t lite_noapply = 0;  // LITE frames whose blit was skipped (every processed eye reset), per window
  uint64_t lite_blit_hist = 0;  // LITE frames that blitted the history itself (debug bit 8), per window
  // per frame
  uint32_t mode = 0, debug = 0;
  uint32_t mode_prev = 0;  // the last frame's mode (an off -> on switch re-arms the trip: NdTaaTrip::Arm)
  int prop_mode = -1, prop_debug = -1, prop_cam_src = -1;  // setprop overrides (-1 unset)
  uint64_t present_id = 0;   // this frame's present id (taa_present_id_): the quest_xr camera's key
  bool cam_wanted = false;   // quest_xr::TaaCameraWanted(true) was sent
  uint32_t prop_tick = 0;
  uint64_t frame = 0;     // processed-frame counter (history age)
  size_t comp = SIZE_MAX;
  bool pending = false;   // TaaFrameStart armed taa_due_, TaaAtCommand not reached yet
  std::shared_ptr<const EnvironmentalDataV2> frame_env;
  NativeSurfaceImage* depth = nullptr;
  uint32_t frame_w = 0, frame_h = 0;
  // history
  NdTaaView view[2];
  NdTaaSlots slots;
  NdTaaArea area;
  NdTaaTrip trip;
  NdTaaWorking working;  // TAA changed the picture lately (quest_xr::SetTaaOn: SHARPEN AUTO; nd_taa_logic.h)
  uint8_t ts_ready[2] = {};
  uint8_t ts_family[2] = {};  // NdTaaFamily the slot's timestamps were recorded with (gpu_by[...] in the 5 s line)
  // log
  uint64_t t_report = 0, frames = 0, active = 0, eyes = 0, gpu_ns = 0, gpu_max_ns = 0, gpu_n = 0;
  uint64_t gpu_family_ns[kNdTaaFamilies] = {}, gpu_family_n[kNdTaaFamilies] = {};  // per family (an A/B LITE vs FULL in one window stays readable)
  uint64_t flush_ns = 0, flush_max_ns = 0;  // CPU: the shared barrier (the one right-eye flush), per active frame
  uint64_t over5 = 0;    // GPU samples > kNdTaaOverBudgetNs (5 ms: counted, not tripped)
  uint64_t ts_lost = 0;  // completed slots whose timestamps could not be read (no sample: neither gpu_us nor the trip)
  uint32_t unacc_logs = 0;
  std::array<uint64_t, kNdTaaResetCount> resets[2] = {};
  std::array<uint64_t, kNdTaaRCount> refused{};
  // the frame camera: every source's outcome per frame that reached the camera step (ok / none / fields / vi / proj),
  // the source used; detail lines already logged (bit src * kNdTaaCamCount + why: once per launch)
  std::array<uint64_t, kNdTaaCamCount> cam[kNdTaaSrcCount] = {};
  std::array<uint64_t, kNdTaaSrcCount> cam_used{};
  uint32_t cam_src = 0;
  uint32_t cam_detail_logged = 0;
  float near_m = 0.0f;
  uint32_t near_hint_dm = 0;
  NdTaaRect rect{}, win[2]{};
  VkFormat target_format = VK_FORMAT_UNDEFINED;
  uint32_t init_logs = 0;
  // the depth: the X2 copy 822 through AppSW P2's picker (TaaNoteResolve / TaaNoteScope), else d810
  quest_census::Depth2Pick pick;
  bool depth822 = true;
  int prop_depth822 = -1, prop_near_dm = -1;
  NdTaaDepthCounts d822;  // per 5 s window
  // lite_stats: one host-visible SSBO, block (slot * 2 + eye) * stats_stride of kNdTaaStWords words;
  // stats_pending[slot] = the eyes (bit mask) counted by that slot's frame, read at TaaOnSlotCompleted
  NativeUploadBuffer stats_buf;
  bool stats_coherent = false;
  uint32_t stats_stride = 0;
  uint8_t stats_pending[2] = {};
  NdTaaLiteStats lite_stats[2];  // per 5 s window
  uint64_t stats_empty = 0;      // sampled eye blocks that came back all zero (a slot that never executed)
  uint64_t stats_stale = 0;      // sampled slots never read (dropped at the slot's next record)
  TaaDirectGpu direct;           // TAA DIRECT (nd_taa_direct.inc): pipeline, trip, O-TD, the 5 s counters
  // The FULL guard selection, the guard, the diag module, the FULL counters
  int prop_full_trip = -1, prop_full_stats = -1, prop_full_ceil = -1;  // setprop overrides (-1 unset)
  bool full_legacy = true;        // gta4_quest_taa_full_trip 1: s.trip (NdTaaTrip) is the FULL guard (today)
  bool full_legacy_prev = true;   // (a switch 1 -> 0 arms the guard)
  bool blocked = false;           // this frame: a guard refuses TAA (NdTaaGuardBlocks)
  NdTaaFullGuard fguard;          // the guard (gta4_quest_taa_full_trip 0)
  uint32_t fg_logged_state = kNdTaaFgRun;  // (a state change logs once)
  uint8_t ts_exempt[2] = {};      // the slot's FULL sample kind (kNdTaaFgSample*: RecordFrame's exemption, O-FULL skip)
  uint32_t full_stats_every = 0, full_ceil = 0;  // this frame's gta4_quest_taa_full_stats / _ceil
  uint32_t full_ceil_prev = 0;    // (a change of the picture bits resets the history: NdTaaFullHistoryReset)
  uint32_t fg_window_kind = kNdTaaTripNone;  // a trip in this 5 s window (the line's tripped= column latches it)
  TaaFullDiagGpu fdiag;           // the diag module (counters / ceiling arms)
  uint8_t stats_family[2] = {};   // the family whose words a pending stats slot holds (1 FULL, 2 LITE)
  NdTaaLiteStats full_stats[2];   // per 5 s window (the FULL counters)
  uint64_t full_diag_frames = 0, full_ceil_frames = 0, full_diag_refused = 0;  // per 5 s window
  // zero-weight census: the zw blocks after the 4 stats blocks (NdTaaZwBase, zw_stride), read with the FULL counters'
  // words of the same slot; the DIRECT arm's frames / refusals per 5 s window (why: kNdTaaDirect*)
  uint32_t zw_stride = 0;
  uint32_t zw_dev_subgroup = 0;   // VkPhysicalDeviceSubgroupProperties::subgroupSize (the device's default; the shader
                                  // reports the waves' own gl_SubgroupSize in the sgsizes word)
  NdTaaZwStats full_zw[2];        // per 5 s window
  uint64_t direct_frames = 0, direct_refused = 0;
  std::array<uint64_t, kNdTaaDirectWhys> direct_why{};
  // Exact FULL variants + O-FULL (nd_taa_full_v.inc): the GPU objects, the oracle's result words (one host-visible
  // block of kNdTaaOwWords per (slot, eye) at oracle_stride; oracle_pending[slot] = the eyes compared by that slot's
  // frame, oracle_pending_key[slot] = the run in the shadow set), whether the slot's sample is an oracle frame
  TaaFullVGpu fv;
  TaaEyeGpu eye_fuse;
  TaaLite2Gpu l2;  // TAA LITE2 (gta4_quest_taa 4; nd_taa_lite2.inc)
  int taa_direct_logged = -1;  // -DEF: the last logged TAA DIRECT decision (the taa-direct: line on change)
  NativeUploadBuffer oracle_buf;
  bool oracle_buf_failed = false, oracle_coherent = false;
  uint32_t oracle_stride = 0;
  uint8_t oracle_pending[2] = {};
  uint32_t oracle_pending_key[2] = {};
  // what the slot's oracle frame exercised (the sample line / full_oracle[osc= owhole= oreset=]): the variant's push
  // flags, the eyes that reset (bit mask), a whole-eye frame (no eye windows), the texels each compare must cover
  uint32_t oracle_pending_vflags[2] = {};
  uint8_t oracle_pending_reset[2] = {};
  uint8_t oracle_pending_whole[2] = {};
  uint64_t oracle_pending_px[2] = {};
  uint8_t ts_oracle[2] = {};
  // .A S8 (nd_taa_full_v.inc): the probe's upload (its fp32 values + the blit table's half patterns) and readback
  // buffers (released when the probe finished), the half -> unorm8 table (binding 7; kept while S8 may run)
  NativeUploadBuffer s8_up, s8_rd, s8_lut;
  bool s8_bufs_failed = false, s8_rd_coherent = false;
};

namespace {
void TaaSetDefaults(NdTaaTune* t) {
  t->clip = float(REXCVAR_GET(gta4_quest_taa_clip));
  t->nmax_still = float(REXCVAR_GET(gta4_quest_taa_nmax_still));
  t->nmax_moving = float(REXCVAR_GET(gta4_quest_taa_nmax_moving));
  t->motion_px = REXCVAR_GET(gta4_quest_taa_motion_px);
  t->near_m = float(REXCVAR_GET(gta4_quest_taa_near_m));
  t->depth_test_m = REXCVAR_GET(gta4_quest_taa_depth_test_m);
  t->max_age = int32_t(REXCVAR_GET(gta4_quest_taa_max_age));
  t->max_turn_deg = REXCVAR_GET(gta4_quest_taa_max_turn_deg);
  t->max_speed = REXCVAR_GET(gta4_quest_taa_max_speed);
  t->sharpen = float(REXCVAR_GET(gta4_quest_taa_sharpen));
}
}  // namespace

// ------------------------------------------------------------------------------ pipelines ----
bool Gta4NativeGraphicsSystem::TaaInit() {
  TaaState& s = *taa_;
  s.tried = true;
  const ui::vulkan::VulkanDevice* const vd = s.device;
  if (!vd) return false;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto refuse = [&](const char* why) {
    NdLog(fmt::format("taa: init refused: {} (TAA stays off)", why));
    return false;
  };
  {  // timestamps (GPU hang safety: no new GPU pass without its trip)
    const auto& ifn = vd->vulkan_instance()->functions();
    VkPhysicalDeviceProperties props{};
    ifn.vkGetPhysicalDeviceProperties(vd->physical_device(), &props);
    uint32_t families = 0;
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, nullptr);
    std::vector<VkQueueFamilyProperties> family(families);
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(vd->physical_device(), &families, family.data());
    const uint32_t f = vd->queue_family_native_offscreen();
    const uint32_t bits = f < families ? family[f].timestampValidBits : 0;
    if (!bits || props.limits.timestampPeriod <= 0.0f) return refuse("no timestamps on the frame's queue family");
    if (props.limits.maxPushConstantsSize < std::max(sizeof(NdTaaResolvePush), sizeof(NdTaaLitePush)))
      return refuse("maxPushConstantsSize below the T1 / LITE push block");
    s.tick_ns = props.limits.timestampPeriod;
    s.mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = 4;
    if (dfn.vkCreateQueryPool(device, &info, nullptr, &s.qp) != VK_SUCCESS) {
      s.qp = VK_NULL_HANDLE;
      return refuse("query pool");
    }
    VkFormatProperties fp{};
    ifn.vkGetPhysicalDeviceFormatProperties(vd->physical_device(), VK_FORMAT_R16G16B16A16_SFLOAT, &fp);
    constexpr VkFormatFeatureFlags kNeed16 = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                             VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                             VK_FORMAT_FEATURE_BLIT_SRC_BIT;
    if ((fp.optimalTilingFeatures & kNeed16) != kNeed16) return refuse("RGBA16F storage / linear / blit-src support");
    ifn.vkGetPhysicalDeviceFormatProperties(vd->physical_device(), VK_FORMAT_R32_SFLOAT, &fp);
    constexpr VkFormatFeatureFlags kNeed32 = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((fp.optimalTilingFeatures & kNeed32) != kNeed32) return refuse("R32F storage support");
    // TAA LITE: the 8-bit history (storage write, linear-filtered taps, the blit source)
    ifn.vkGetPhysicalDeviceFormatProperties(vd->physical_device(), VK_FORMAT_R8G8B8A8_UNORM, &fp);
    constexpr VkFormatFeatureFlags kNeed8 = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                            VK_FORMAT_FEATURE_BLIT_SRC_BIT;
    if ((fp.optimalTilingFeatures & kNeed8) != kNeed8) return refuse("R8G8B8A8_UNORM storage / linear / blit-src support");
    // lite_stats (nd_taa_lite.comp: subgroupAdd / subgroupElect in compute; the module declares the capabilities)
    VkPhysicalDeviceSubgroupProperties sub{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props2.pNext = &sub;
    if (ifn.vkGetPhysicalDeviceProperties2) ifn.vkGetPhysicalDeviceProperties2(vd->physical_device(), &props2);
    constexpr VkSubgroupFeatureFlags kNeedSub = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT;
    if (!(sub.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) || (sub.supportedOperations & kNeedSub) != kNeedSub)
      return refuse("subgroup basic + arithmetic in compute (the LITE shader's lite_stats)");
    s.zw_dev_subgroup = sub.subgroupSize;  // (printed in full_zw[... sgdev=])
  }
  static_assert(VK_FORMAT_R8G8B8A8_UNORM == VkFormat(kNdTaaLiteHistoryVkFormat), "nd_taa_logic.h LITE history format");
  if (!::quest_nd::kNdTaaSpvValid) return refuse("no SPIR-V");
  s.cs[0] = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaResolveCsSpv, sizeof(::quest_nd::kNdTaaResolveCsSpv));
  s.cs[1] = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaSharpenCsSpv, sizeof(::quest_nd::kNdTaaSharpenCsSpv));
  s.cs[2] = ui::vulkan::util::CreateShaderModule(vd, ::quest_nd::kNdTaaLiteCsSpv, sizeof(::quest_nd::kNdTaaLiteCsSpv));
  if (!s.cs[0] || !s.cs[1] || !s.cs[2]) return refuse("shader modules");
  // set layouts: resolve (0 depth, 1 scene, 2 history + sampler, 3 history depth, 4 history out, 5 depth out,
  // 6 display), sharpen (0 new history, 1 scene, 2 display), LITE (0 depth + nearest sampler, 1 scene + nearest sampler,
  // 2 history + linear sampler, 3 history out, 4 apply out, 5 the lite_stats words of this slot / eye)
  const VkDescriptorType kResolve[7] = {
      VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
      VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
  const VkDescriptorType kSharpen[3] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
  const VkDescriptorType kLite[6] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
  const uint32_t push_size[3] = {sizeof(NdTaaResolvePush), sizeof(NdTaaSharpenPush), sizeof(NdTaaLitePush)};
  for (uint32_t pass = 0; pass < 3; ++pass) {
    const VkDescriptorType* types = pass == 2 ? kLite : pass ? kSharpen : kResolve;
    const uint32_t n = pass == 2 ? 6u : pass ? 3u : 7u;
    std::array<VkDescriptorSetLayoutBinding, 7> b{};
    for (uint32_t i = 0; i < n; ++i) {
      b[i].binding = i;
      b[i].descriptorType = types[i];
      b[i].descriptorCount = 1;
      b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_info.bindingCount = n;
    set_info.pBindings = b.data();
    if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &s.set_layout[pass]) != VK_SUCCESS) {
      s.set_layout[pass] = VK_NULL_HANDLE;
      return refuse("set layout");
    }
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size[pass]};
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &s.set_layout[pass];
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push;
    if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.layout[pass]) != VK_SUCCESS) {
      s.layout[pass] = VK_NULL_HANDLE;
      return refuse("pipeline layout");
    }
    VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline_info.stage.module = s.cs[pass];
    pipeline_info.stage.pName = "main";
    pipeline_info.layout = s.layout[pass];
    if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &s.pipe[pass]) != VK_SUCCESS) {
      s.pipe[pass] = VK_NULL_HANDLE;
      return refuse("compute pipeline");
    }
    if (pass == 2) {  // LITE fp16: the same module with kHalf = true (RDR liteHalfSpecId); a failure keeps fp32 only
      const VkBool32 half = VK_TRUE;
      const VkSpecializationMapEntry entry{kNdTaaLiteHalfSpecId, 0, sizeof(half)};
      VkSpecializationInfo spec{1, &entry, sizeof(half), &half};
      pipeline_info.stage.pSpecializationInfo = &spec;
      if (QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &s.pipe[3]) != VK_SUCCESS) {
        s.pipe[3] = VK_NULL_HANDLE;
        NdLog("taa: LITE fp16 pipeline FAILED; LITE runs the fp32 pipeline");
      }
    }
  }
  // per (frame slot, eye): T1 3 sampled + 1 combined + 3 storage, SH 2 sampled + 1 storage, LITE 3 combined + 2 storage
  // + 1 storage buffer (lite_stats)
  const std::array<VkDescriptorPoolSize, 4> sizes{{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4 * 3 + 4 * 2},
                                                   {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 + 4 * 3},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * 3 + 4 + 4 * 2},
                                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 12;
  pool_info.poolSizeCount = uint32_t(sizes.size());
  pool_info.pPoolSizes = sizes.data();
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &s.pool) != VK_SUCCESS) {
    s.pool = VK_NULL_HANDLE;
    return refuse("descriptor pool");
  }
  for (uint32_t slot = 0; slot < 2; ++slot)
    for (uint32_t eye = 0; eye < 2; ++eye) {
      VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
      allocate.descriptorPool = s.pool;
      allocate.descriptorSetCount = 3;
      allocate.pSetLayouts = s.set_layout;
      if (dfn.vkAllocateDescriptorSets(device, &allocate, s.sets[slot][eye]) != VK_SUCCESS)
        return refuse("descriptor sets");
    }
  VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_LINEAR;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = 0.0f;
  if (dfn.vkCreateSampler(device, &sampler_info, nullptr, &s.sampler) != VK_SUCCESS) {
    s.sampler = VK_NULL_HANDLE;
    return refuse("sampler");
  }
  sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_NEAREST;  // (the depth gather: no linear-filter need)
  if (dfn.vkCreateSampler(device, &sampler_info, nullptr, &s.sampler_nearest) != VK_SUCCESS) {
    s.sampler_nearest = VK_NULL_HANDLE;
    return refuse("sampler (nearest)");
  }
  // lite_stats: 2 frame slots x 2 eyes of kNdTaaStWords words, each block at a storage-buffer offset alignment; host
  // visible (coherent preferred), zeroed here and after every read.
  // (+ the 4 zero-weight census blocks after them; NdTaaStatsBufferBytes = 4096 as before for any alignment up to
  // 256)
  s.stats_stride = NdTaaLiteStatsStride(vd->properties().minStorageBufferOffsetAlignment);
  s.zw_stride = NdTaaZwStride(vd->properties().minStorageBufferOffsetAlignment);
  if (!CreateNativeUploadBuffer(VkDeviceSize(NdTaaStatsBufferBytes(s.stats_stride, s.zw_stride)), s.stats_buf, true) ||
      !s.stats_buf.mapping) {
    s.stats_buf = NativeUploadBuffer{};
    return refuse("lite_stats buffer");
  }
  s.stats_coherent = (vd->memory_types().host_coherent & (1u << s.stats_buf.memory_type)) != 0;
  std::memset(s.stats_buf.mapping, 0, size_t(NdTaaZwBase(s.stats_stride)) + size_t(s.zw_stride) * 4);
  if (!s.stats_coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = s.stats_buf.memory;
    range.size = VK_WHOLE_SIZE;
    dfn.vkFlushMappedMemoryRanges(device, 1, &range);
  }
  s.ok = true;
  NdLog(fmt::format("taa: ready (FULL = an earlier port TAA v1 port: T1 16x8 compute + SH, per-eye RGBA16F history; LITE = "
                    "RDR1 TAA LITE port: R8G8B8A8_UNORM eye-image history, fp16 pipeline {}; timestamps "
                    "{:.2f} ns, hang trip: one > {:.0f} ms = off for the launch, {} in a row > max({:.1f} ms, {} x the "
                    "median of the last {}) capped at {:.0f} ms after {} warm-up samples = off until switched on again)",
                    s.pipe[3] ? "ok" : "MISSING", s.tick_ns, double(kNdTaaTripHardNs) * 1e-6, kNdTaaTripSlowRun,
                    double(s.trip.slow_ns) * 1e-6, s.trip.med_mul, kNdTaaTripMedWindow, double(kNdTaaTripHardNs) * 1e-6,
                    s.trip.warmup));
  return true;
}

// The history (2 slots x 2-layer RGBA16F + R32F inverse depth) and the display image (RGBA16F at the eye size: an eye
// image with a twin) for a width x height eye.
bool Gta4NativeGraphicsSystem::TaaEnsureResources(uint32_t width, uint32_t height) {
  TaaState& s = *taa_;
  if (s.res_failed) return false;
  // (V6: images of another usage class than this frame needs are not used - TaaFrameStart releases them)
  if (s.display && s.width == width && s.height == height) return s.fv.img_have == s.fv.img_need;
  if (s.display) TaaDestroyResources();  // (a size change: the render size is fixed per launch; frames are serial)
  const ui::vulkan::VulkanDevice* const vd = s.device;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  const auto create = [&](VkFormat format, uint32_t layers, VkImageUsageFlags usage, VkImage& image,
                          VkDeviceMemory& memory) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!ui::vulkan::util::CreateDedicatedAllocationImage(vd, info, ui::vulkan::util::MemoryPurpose::kDeviceLocal, image,
                                                          memory)) {
      image = VK_NULL_HANDLE;
      memory = VK_NULL_HANDLE;
      return false;
    }
    return true;
  };
  const auto view = [&](VkImage image, VkFormat format, uint32_t layer, VkImageView& out) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = format;
    info.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1);
    if (dfn.vkCreateImageView(device, &info, nullptr, &out) != VK_SUCCESS) {
      out = VK_NULL_HANDLE;
      return false;
    }
    return true;
  };
  // V6 (nd_taa_full_v_logic.h NdTaaFullHistUsage / NdTaaFullDisplayUsage): class 0 = today's usage exactly (history
  // SAMPLED | STORAGE | TRANSFER_DST, display STORAGE | TRANSFER_SRC), 1 + COLOR_ATTACHMENT, 2 without STORAGE
  const uint32_t img_class = s.fv.img_need;
  const VkImageUsageFlags kHist = VkImageUsageFlags(NdTaaFullHistUsage(img_class));
  const VkImageUsageFlags kDisplay = VkImageUsageFlags(NdTaaFullDisplayUsage(img_class));
  bool ok = true;
  for (uint32_t slot = 0; slot < 2 && ok; ++slot) {
    ok = create(VK_FORMAT_R16G16B16A16_SFLOAT, 2, kHist, s.hist[slot], s.hist_mem[slot]) &&
         create(VK_FORMAT_R32_SFLOAT, 2, kHist, s.hdepth[slot], s.hdepth_mem[slot]);
    for (uint32_t eye = 0; eye < 2 && ok; ++eye)
      ok = view(s.hist[slot], VK_FORMAT_R16G16B16A16_SFLOAT, eye, s.hist_view[slot][eye]) &&
           view(s.hdepth[slot], VK_FORMAT_R32_SFLOAT, eye, s.hdepth_view[slot][eye]);
  }
  // The display: one layer at the eye size through the wrapped vkCreateImage -> an eye image (twin = the right eye).
  ok = ok &&
       create(VK_FORMAT_R16G16B16A16_SFLOAT, 1, kDisplay, s.display, s.display_mem) &&
       view(s.display, VK_FORMAT_R16G16B16A16_SFLOAT, 0, s.display_view);
  if (!ok) {
    TaaDestroyResources();
    if (img_class) {  // Not with COLOR_ATTACHMENT - V6 and the classes off for the launch, today's images next
      s.fv.img_failed = true;
      s.fv.frag_off = true;
      NdLog(fmt::format("taa: resources {}x{} of image class {} FAILED (V6 off for this launch; today's images)",
                        width, height, img_class));
      return false;
    }
    s.res_failed = true;
    NdLog(fmt::format("taa: resources {}x{} FAILED (TAA stays off)", width, height));
    return false;
  }
  s.width = width;
  s.height = height;
  s.cleared = false;
  s.fv.img_have = img_class;
  NdLog(fmt::format("taa: resources {}x{} ({} MB + the display's twin){}", width, height,
                    (uint64_t(width) * height * (2 * 2 * 8 + 2 * 2 * 4 + 8)) >> 20,
                    img_class ? fmt::format(" image class {}", img_class) : std::string()));
  return true;
}

void Gta4NativeGraphicsSystem::TaaDestroyResources() {
  TaaState& s = *taa_;
  if (!s.device) return;
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  const auto kill_view = [&](VkImageView& v) {
    if (v) dfn.vkDestroyImageView(device, v, nullptr);
    v = VK_NULL_HANDLE;
  };
  const auto kill_image = [&](VkImage& i, VkDeviceMemory& m) {
    if (i) dfn.vkDestroyImage(device, i, nullptr);
    if (m) dfn.vkFreeMemory(device, m, nullptr);
    i = VK_NULL_HANDLE;
    m = VK_NULL_HANDLE;
  };
  for (uint32_t slot = 0; slot < 2; ++slot) {
    for (uint32_t eye = 0; eye < 2; ++eye) {
      kill_view(s.hist_view[slot][eye]);
      kill_view(s.hdepth_view[slot][eye]);
    }
    kill_image(s.hist[slot], s.hist_mem[slot]);
    kill_image(s.hdepth[slot], s.hdepth_mem[slot]);
  }
  kill_view(s.display_view);
  kill_image(s.display, s.display_mem);  // (its twin: the stereo layer's doomed list)
  s.width = s.height = 0;
  s.cleared = false;  // (a later creation resets the history: reason mode on !cleared; the views are left to the
                      // caller - LITE may be running on its own images while these are released)
}

// TAA LITE: 2 history slots + 1 apply image of R8G8B8A8_UNORM at the eye size, created through the wrapped vkCreateImage
// -> eye images (the twin = the right eye's; the stereo layer mirrors their barriers, clears and the blit).
bool Gta4NativeGraphicsSystem::TaaEnsureLiteResources(uint32_t width, uint32_t height) {
  TaaState& s = *taa_;
  if (s.lite_res_failed) return false;
  if (s.lite_hist[0] && s.lite_width == width && s.lite_height == height) return true;
  if (s.lite_hist[0]) TaaDestroyLiteResources();
  const ui::vulkan::VulkanDevice* const vd = s.device;
  const auto& dfn = vd->functions();
  const VkDevice device = vd->device();
  bool ok = true;
  for (uint32_t slot = 0; slot < 3 && ok; ++slot) {  // (slot 2: the apply image - storage write, blit source)
    VkImage& image = slot < 2 ? s.lite_hist[slot] : s.lite_apply;
    VkDeviceMemory& memory = slot < 2 ? s.lite_mem[slot] : s.lite_apply_mem;
    VkImageView& image_view = slot < 2 ? s.lite_view[slot] : s.lite_apply_view;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;  // (an eye-size single-layer 2D image: the stereo layer's eye rule)
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = slot < 2 ? VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                VK_IMAGE_USAGE_TRANSFER_DST_BIT
                          : VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!ui::vulkan::util::CreateDedicatedAllocationImage(vd, info, ui::vulkan::util::MemoryPurpose::kDeviceLocal,
                                                          image, memory)) {
      image = VK_NULL_HANDLE;
      memory = VK_NULL_HANDLE;
      ok = false;
      break;
    }
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8G8B8A8_UNORM;
    view.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
    if (dfn.vkCreateImageView(device, &view, nullptr, &image_view) != VK_SUCCESS) {
      image_view = VK_NULL_HANDLE;
      ok = false;
    }
  }
  if (!ok) {
    TaaDestroyLiteResources();
    s.lite_res_failed = true;
    NdLog(fmt::format("taa: LITE resources {}x{} FAILED (LITE refused: res)", width, height));
    return false;
  }
  s.lite_width = width;
  s.lite_height = height;
  s.lite_cleared = false;
  NdLog(fmt::format("taa: LITE resources {}x{} ({} MB: 2 history + 1 apply, + the twins)", width, height,
                    (uint64_t(width) * height * 3 * 4) >> 20));
  return true;
}

void Gta4NativeGraphicsSystem::TaaDestroyLiteResources() {
  TaaState& s = *taa_;
  if (!s.device) return;
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  for (uint32_t slot = 0; slot < 2; ++slot) {
    if (s.lite_view[slot]) dfn.vkDestroyImageView(device, s.lite_view[slot], nullptr);
    if (s.lite_hist[slot]) dfn.vkDestroyImage(device, s.lite_hist[slot], nullptr);  // (its twin: the doomed list)
    if (s.lite_mem[slot]) dfn.vkFreeMemory(device, s.lite_mem[slot], nullptr);
    s.lite_view[slot] = VK_NULL_HANDLE;
    s.lite_hist[slot] = VK_NULL_HANDLE;
    s.lite_mem[slot] = VK_NULL_HANDLE;
  }
  if (s.lite_apply_view) dfn.vkDestroyImageView(device, s.lite_apply_view, nullptr);
  if (s.lite_apply) dfn.vkDestroyImage(device, s.lite_apply, nullptr);  // (its twin: the doomed list)
  if (s.lite_apply_mem) dfn.vkFreeMemory(device, s.lite_apply_mem, nullptr);
  s.lite_apply_view = VK_NULL_HANDLE;
  s.lite_apply = VK_NULL_HANDLE;
  s.lite_apply_mem = VK_NULL_HANDLE;
  s.lite_width = s.lite_height = 0;
  s.lite_cleared = false;
}

// -------------------------------------------------------------------------------- frame ----
// RecordNativeFrame, after BloomOffFrameStart (inside the stereo frame, before the first command).
void Gta4NativeGraphicsSystem::TaaFrameStart(VkCommandBuffer command_buffer, uint32_t submitted_frame, uint32_t width,
                                             uint32_t height,
                                             const std::shared_ptr<const EnvironmentalDataV2>& environmental_data) {
  (void)command_buffer;
  (void)submitted_frame;
  taa_frame_ = false;
  taa_due_ = SIZE_MAX;
  uint32_t mode = REXCVAR_GET(gta4_quest_taa);
  const bool flat = ::quest_xr::FlatScreen();
  // (TAA IN 2D with the VR row on OFF: the state is made on the first flat frame, a loading screen at the start)
  if (!mode && !taa_ && !(flat && REXCVAR_GET(gta4_quest_taa_2d) != 0)) [[likely]] {
#if REX_PLATFORM_ANDROID
    // setprop debug.gta4.taa: read every 64th frame (unset: the cvar / the VR menu decide)
    static uint32_t prop_tick = 0;
    if ((prop_tick++ & 63u) != 0) return;
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.taa", text) <= 0 || std::atoi(text) <= 0) return;
#else
    return;
#endif
  }
  if (!taa_) taa_ = std::make_shared<TaaState>();
  TaaState& s = *taa_;
  s.device = static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device();
  s.l2.device = s.device;  // TAA LITE2 (nd_taa_lite2.inc): its objects use the TAA device and the pipeline cache
  s.l2.cache = native_pipeline_cache_;
  TaaFp16FrameStart(g_taa_fp16, s.device, s.view, s.resets);  // FP16 probe: its switch (unconditional noinline call: PGO)
#if REX_PLATFORM_ANDROID
  if ((s.prop_tick++ & 63u) == 0) {
    char text[PROP_VALUE_MAX] = {};
    const auto prop = [&](const char* name, int lo, int hi) {
      text[0] = 0;
      return __system_property_get(name, text) > 0 && text[0] ? std::clamp(std::atoi(text), lo, hi) : -1;
    };
    s.prop_mode = prop("debug.gta4.taa", 0, int(kNdTaaModeMax));
    s.prop_2d = prop("debug.gta4.taa_2d", 0, 1);
    s.prop_debug = prop("debug.gta4.taa_debug", 0, int(kNdTaaDebugMax));
    s.prop_cam_src = prop("debug.gta4.taa_cam_src", 0, 2);
    // TAA LITE levers (RDR1 debug.rdrvr.vr.taa.lite.*: live, every 64 frames; an area change resets: mode)
    s.prop_lite_area = prop("debug.gta4.taa_lite_area", 30, 100);
    s.prop_lite_cubic = prop("debug.gta4.taa_lite_cubic", 0, 1);
    s.prop_lite_fp16 = prop("debug.gta4.taa_lite_fp16", 0, 1);
    s.prop_lite_subpx = prop("debug.gta4.taa_lite_subpx", 0, 400);
    // the depth source A/B and the near-field hint override (dm)
    s.prop_depth822 = prop("debug.gta4.taa_depth822", 0, 1);
    s.prop_near_dm = prop("debug.gta4.taa_near_dm", 0, 100);
    s.direct.prop = prop("debug.gta4.taa_direct", 0, int(kNdTaaDirectMax));
    // The FULL guard selection, the FULL counters' rate and the ceiling arms
    s.prop_full_trip = prop("debug.gta4.taa_full_trip", 0, 1);
    s.prop_full_stats = prop("debug.gta4.taa_full_stats", 0, 1024);
    s.prop_full_ceil = prop("debug.gta4.taa_full_ceil", 0, int(kNdTaaFullCeilMax));
    // Exact FULL variants + O-FULL (nd_taa_full_v.inc)
    char win_probe[PROP_VALUE_MAX]={};
    s.eye_fuse.crop_probe=__system_property_get("debug.gta4.cxwin",win_probe)==1 && win_probe[0]=='1';
    s.eye_fuse.request = uint32_t(std::max(0, prop("debug.gta4.taa_eye", 0, 2)));
    const uint32_t q=uint32_t(std::max(0,prop("debug.gta4.cxq",0,2)));
    if (q!=s.fv.cxq) NdLog(fmt::format("CXQ switch {} -> {} [0 stock 1 O-FULL 2 live]",s.fv.cxq,q));
    s.fv.cxq=q;
    const int c9len=__system_property_get("debug.gta4.cx9",text);
    const uint32_t c9=(c9len==1 && (text[0]=='1' || text[0]=='2')) ? uint32_t(text[0]-'0') : 0u;
    if (s.fv.cx9!=c9) NdLog(fmt::format("CX9 switch {} -> {} [0 stock 1 O-FULL 259 2 direct only]",s.fv.cx9,c9));
    s.fv.cx9=c9;
    s.eye_fuse.nf = s.eye_fuse.request && prop("debug.gta4.taa_nf", 0, 255) > 0;
    s.fv.prop_mask = prop("debug.gta4.taa_full_v", 0, int(kNdTaaFvMax));
    s.fv.prop_every = prop("debug.gta4.taa_full_oracle", 0, 1024);
    s.fv.prop_neg = prop("debug.gta4.taa_full_oracle_neg", 0, 1);
    s.fv.prop_opt = prop("debug.gta4.taa_full_frag_opt", 0, int(kNdTaaFragOptMax));  // V6 levers
    s.fv.prop_img = prop("debug.gta4.taa_full_img", 0, int(kNdTaaFullImgMax));      // V6 image class
    // -DEF (quest/deferred/taa_direct_logic.h): the VR menu row GRAPHICS > TAA DIRECT (default ON) = the measured
    // taaeye arm B (taa_full_img 1 + cxwin 1 + taa_eye 1) while debug.gta4.taa_eye is EMPTY; a set taa_eye ("0" too)
    // leaves all three props their meaning above, a set cxwin / taa_full_img keeps its own value. Only these three
    // values; no oracle / debug / stats / NF / ceiling prop is touched (the direct path's own refusals still apply).
    // Not launch-latched: the three props are hot (this block, every 64th TAA frame), so is the row
    // (menu::TaaDirectRow, a relaxed atomic load); a row change that moves the image class re-creates the FULL images
    // (a few frames without TAA, as a taa_full_img change always did). The measured arm was launched with it set, so
    // the row is meant to be set before launch too.
    {
      char td_eye[PROP_VALUE_MAX] = {}, td_cx[PROP_VALUE_MAX] = {}, td_img[PROP_VALUE_MAX] = {};
      const int td_eye_len = __system_property_get("debug.gta4.taa_eye", td_eye);
      const int td_cx_len = __system_property_get("debug.gta4.cxwin", td_cx);
      const int td_img_len = __system_property_get("debug.gta4.taa_full_img", td_img);
      const int td_row = ::quest_xr::menu::TaaDirectRow();
      const quest_taa_direct::Pick td = quest_taa_direct::Decide(td_eye_len, td_eye, td_cx_len, td_cx, td_img_len, td_img,
                                                                 td_row, int(kNdTaaFullImgMax));
      s.eye_fuse.request = td.eye;
      s.eye_fuse.crop_probe = td.cxwin;
      s.eye_fuse.cx_window_allowed = td_cx_len == 0 || td.cxwin;
      s.fv.prop_img = td.img;
      s.eye_fuse.nf = s.eye_fuse.request && prop("debug.gta4.taa_nf", 0, 255) > 0;  // (the 3S profile's rule, on the final request)
      const int td_key = int(td.eye) | (td.cxwin ? 4 : 0) | ((td.img + 1) << 3) | (td.row_active ? 1 << 8 : 0) |
                         (td.from_prop ? 1 << 9 : 0) | ((td_row & 3) << 10);
      if (td_key != s.taa_direct_logged) {
        s.taa_direct_logged = td_key;
        NdLog(fmt::format("taa-direct: src={} row={} taa_eye={} cxwin={} taa_full_img={}", quest_taa_direct::SrcName(td),
                          td_row, td.eye, td.cxwin ? 1 : 0, td.img));
      }
    }
    // neg2 / s8_xfer are read only while the mask asks 512 / 1024 (neg2) or 512 (s8_xfer); else -1, as an unset prop
    // (the default path reads no extra property)
    const uint32_t xmask = NdTaaFullVNormalize(
        (s.fv.prop_mask >= 0 ? uint32_t(s.fv.prop_mask) : uint32_t(REXCVAR_GET(gta4_quest_taa_full_v))) & kNdTaaFvMax);
    s.fv.prop_neg2 = (xmask & kNdTaaFvNewBits) ? prop("debug.gta4.taa_full_oracle_neg2", 0, 1) : -1;
    s.fv.prop_xfer = (xmask & kNdTaaFvS8) ? prop("debug.gta4.taa_full_s8_xfer", 0, 1) : -1;
  }
#endif
  // TAA IN 2D (nd_taa_logic.h NdTaaFlat): the flat screen's own TAA, decided before the family rules below
  const bool want_2d = (s.prop_2d >= 0 ? s.prop_2d != 0 : REXCVAR_GET(gta4_quest_taa_2d) != 0) && s.prop_mode < 0;
  if (s.flat.Step(want_2d, flat, want_2d && flat && (s.flat.on || (::quest_xr::FlatPicture() && NdFinalCompositeIndex() != SIZE_MAX)))) {
    for (uint32_t e = 0; e < 2; ++e) {
      if (s.view[e].valid) ++s.resets[e][kNdTaaResetMode];
      s.view[e].valid = false;
    }
    NdLog(fmt::format("taa-2d: {} (the VR row's mode {} wide {}): history reset",
                      s.flat.on ? "ON, flat screen: LITE WIDE, the whole picture" : "OFF, back to the VR row", mode,
                      uint32_t(REXCVAR_GET(gta4_quest_taa_lite_wide))));
  }
  mode = NdTaaFlatMode(mode, s.prop_mode, s.flat.on, kNdTaaLite2);
  // TAA LITE2: the 192 B push block is checked once; below it mode 4 runs as mode 3 for the launch
  if (mode == kNdTaaLite2 && !s.l2.push_checked) {
    s.l2.push_checked = true;
    VkPhysicalDeviceProperties props{};
    s.device->vulkan_instance()->functions().vkGetPhysicalDeviceProperties(s.device->physical_device(), &props);
    s.l2.push_ok = NdTaaLite2PushFits(props.limits.maxPushConstantsSize);
    if (!s.l2.push_ok)
      NdLog(fmt::format("taa-lite2: maxPushConstantsSize {} < {} B: TAA LITE2 runs as LITE (mode 3) for this launch",
                        props.limits.maxPushConstantsSize, kNdTaaLite2PushBytes));
  }
#if REX_PLATFORM_ANDROID
  // xr_hgate read here once for the launch, whatever the mode (it was read only in FULL's V6 block and at the T4 hook;
  // a launch that starts in LITE2 must see it before the T4 stage and the direct decision). The same latch FULL / the
  // T4 hook use (s.fv.hgate).
  if (!s.fv.hgate_read) {
    char text[PROP_VALUE_MAX] = {};
    s.fv.hgate = (__system_property_get("debug.gta4.xr_hgate", text) > 0 && text[0]) || ::quest_xr::HostGateLatched();
    s.fv.hgate_read = true;
  }
#endif
  // (Q3S LITE2-CX) under CXFULL (the Quest 3S launch profile / debug.gta4.cxfull 1: the T4 hook's cx_prof)
  // the latch does not demote mode 4: each LITE2 scope then needs a CXFULL witness (TaaAtCommand).
  bool l2_cx = false;
#if REX_PLATFORM_ANDROID
  if (s.fv.hgate && mode == kNdTaaLite2) {
    char cx_text[PROP_VALUE_MAX] = {};
    // (N1State is incomplete here: a launch with only debug.gta4.cxf2 latched keeps the taa-lite2 rule = mode 3)
    l2_cx = quest_xr::menu::Quest3sProfile() ||
            (__system_property_get("debug.gta4.cxfull", cx_text) == 1 && cxfull_v1::On(cx_text));
    if (l2_cx && !s.l2.cx_logged) {
      s.l2.cx_logged = true;
      NdLog("taa-lite2: xr_hgate latched under the CXFULL profile: TAA LITE2 stays mode 4 - the direct form on FULL's "
            "CXFULL ticket, the fallback form only on a witness at the pass (else refused[lite2_fb]) (cx[...])");
    }
  }
#endif
  // (a parked mode 4 = no CXFULL profile for this frame's rule: mode 3 runs, TaaAtCommand probes the witness)
  const bool l2_hgate = NdTaaLite2HgateDown(s.fv.hgate, l2_cx && !s.l2.cx_park.parked);
  {
    const uint32_t down = NdTaaLite2DownWhy(mode, s.l2.push_ok, l2_hgate);
    if (down == kNdTaaL2DownHgate && l2_cx) {
      ++s.l2.cx_parked_frames;  // (parked: logged at the transition, not as "for this launch")
    } else if (down != kNdTaaL2DownNone && down != s.l2.down_logged) {
      s.l2.down_logged = down;
      if (down == kNdTaaL2DownHgate)
        NdLog("taa-lite2: xr_hgate latched (PAIR DELIVERY EARLY PAIR + GATE or debug.gta4.xr_hgate): TAA LITE2 runs as "
              "LITE (mode 3, the same math as a compute pass) for this launch (down[hgate])");
    }
  }
  mode = NdTaaLite2Mode(mode, s.l2.push_ok, l2_hgate);
  s.mode = mode;
  const bool lite_wide = s.flat.on || REXCVAR_GET(gta4_quest_taa_lite_wide) != 0;
  s.lite_wide = lite_wide;
  s.lite_area_pct = NdTaaLiteAreaPct(REXCVAR_GET(gta4_quest_taa_lite_area), s.prop_lite_area, lite_wide);
  s.lite_cubic = s.prop_lite_cubic >= 0 ? s.prop_lite_cubic != 0 : REXCVAR_GET(gta4_quest_taa_lite_cubic);
  s.lite_depth = REXCVAR_GET(gta4_quest_taa_lite_depth);
  s.lite_fp16 = s.prop_lite_fp16 >= 0 ? s.prop_lite_fp16 != 0 : REXCVAR_GET(gta4_quest_taa_lite_fp16);
  s.lite_k = NdTaaLiteK(REXCVAR_GET(gta4_quest_taa_lite_sharp), s.prop_lite_subpx, lite_wide);
  s.depth822 = s.prop_depth822 >= 0 ? s.prop_depth822 != 0 : REXCVAR_GET(gta4_quest_taa_depth822);
  // TAA LITE2: the area never below 70 % per axis (LITE WIDE = 100 %), counted when a smaller ask was clamped
  s.l2.area_pct = NdTaaLite2AreaPct(REXCVAR_GET(gta4_quest_taa_lite_area), s.prop_lite_area, lite_wide, &s.l2.area_clamped);
  // A switch between the FULL (T1) and LITE families: the other family's history is another image in another format.
  const uint32_t family = NdTaaFamily(mode);
  if (family != s.family_prev && family && s.family_prev) {
    for (uint32_t e = 0; e < 2; ++e) {
      if (s.view[e].valid) ++s.resets[e][kNdTaaResetMode];
      s.view[e].valid = false;
    }
    NdLog(fmt::format("taa: mode {} ({}): history reset", mode,
                      family == 3 ? "LITE2" : family == 2 ? "LITE" : "FULL"));
  }
  {  // TAA LITE2: the direct form's guard (armed on the switch to mode 4; a re-arm after a cool-off resets the history)
    const NdTaaL2GuardStep l2g = NdTaaLite2GuardFrameStart(s.l2.guard, family, s.family_prev, NdNowNs());
    if (l2g.armed) s.l2.guard_logged = s.l2.guard.state;
    if (l2g.rearmed) {
      for (uint32_t e = 0; e < 2; ++e) {
        if (s.view[e].valid) ++s.resets[e][kNdTaaResetMode];
        s.view[e].valid = false;
      }
      s.l2.guard_logged = kNdTaaFgRun;
      NdLog(fmt::format("taa-lite2: direct form re-armed after the cool-off (history reset; re-arm {} of this launch)",
                        s.l2.guard.rearms));
    }
  }
  s.family_prev = family;
  // Each family's images: released kTaaReleaseAfterOff recorded frames after that family stopped running (their last
  // reader has completed: the frame slots recycle every 2 recorded frames).
  if (s.display && family != 1) {
    if (++s.full_unused >= kTaaReleaseAfterOff) {
      TaaDestroyResources();
      NdLog("taa: FULL resources released");
    }
  } else {
    s.full_unused = 0;
  }
  if (s.lite_hist[0] && family != 2) {
    if (++s.lite_unused >= kTaaReleaseAfterOff) {
      TaaDestroyLiteResources();
      NdLog("taa: LITE resources released");
    }
  } else {
    s.lite_unused = 0;
  }
  if (s.l2.hist[0] && family != 3) {  // TAA LITE2: history + apply image together
    if (++s.l2.unused >= kTaaReleaseAfterOff) {
      TaaLite2DestroyResources(s.l2);
      NdLog("taa-lite2: resources released");
    }
  } else {
    s.l2.unused = 0;
  }
  // The trip (nd_taa_logic.h NdTaaTrip: a hang guard): its slow limit follows the cvar; switching TAA on (off -> on: the
  // menu, setprop, an A/B arm) starts a new warm-up and re-arms a slow trip (a hard trip, > 20 ms, stays).
  s.trip.slow_ns = uint64_t(std::clamp(REXCVAR_GET(gta4_quest_taa_trip_ms), 1.0, 20.0) * 1e6);
  if (mode && !s.mode_prev && s.trip.Arm())
    NdLog(fmt::format("taa: trip re-armed (TAA switched on again; re-arm {} of this launch)", s.trip.rearms));
  // (nd_taa_logic.h NdTaaFullGuard): gta4_quest_taa_full_trip 0 = the guard without a per-launch latch. Its limits
  // follow the cvars; switching TAA on (off -> on) or selecting the guard (1 -> 0) arms it (a hang stays for the
  // launch); a cool-off that ended re-arms it here (NdTaaFullGuardFrameStart); the guard blocks only the FULL family
  // (LITE has no trip). Both eyes' history is reset at a re-arm and when the picture-changing ceiling bits change
  // (NdTaaFullHistoryReset).
  const uint64_t now_guard = NdNowNs();
  s.full_legacy = (s.prop_full_trip >= 0 ? uint32_t(s.prop_full_trip) : REXCVAR_GET(gta4_quest_taa_full_trip)) != 0;
  s.full_stats_every = s.prop_full_stats >= 0 ? uint32_t(s.prop_full_stats) : REXCVAR_GET(gta4_quest_taa_full_stats);
  s.full_ceil = (s.prop_full_ceil >= 0 ? uint32_t(s.prop_full_ceil) : REXCVAR_GET(gta4_quest_taa_full_ceil)) &
                kNdTaaFullCeilMax;
  {  // Exact FULL variants + O-FULL (nd_taa_full_v.inc): this frame's switches; the oracle's shadow set is released
     // kTaaReleaseAfterOff recorded frames after the oracle (or FULL) went off (its last reader has completed)
    TaaFullVGpu& fv = s.fv;
    fv.mask = (fv.prop_mask >= 0 ? uint32_t(fv.prop_mask) : REXCVAR_GET(gta4_quest_taa_full_v)) & kNdTaaFvMax;
    fv.every = fv.prop_every >= 0 ? uint32_t(fv.prop_every) : REXCVAR_GET(gta4_quest_taa_full_oracle);
    fv.neg = fv.prop_neg >= 0 ? fv.prop_neg != 0 : REXCVAR_GET(gta4_quest_taa_full_oracle_neg);
    // .A: the second negative control and the S8 transfer (read only while 512 is in the mask: one load each); S (the
    // RGBA8 apply image) is released kTaaReleaseAfterOff recorded frames after S8 stopped running or the eye size
    // changed (its last reader has completed)
    const bool s8_asked = NdTaaFullVS8(NdTaaFullVNormalize(fv.mask));
    // (section 13.B: the second negative control also serves a ZW key - its fast side reads the scene one texel off)
    const bool zw_asked = NdTaaFullVZw(NdTaaFullVNormalize(fv.mask));
    fv.neg2 = (s8_asked || zw_asked) &&
              (fv.prop_neg2 >= 0 ? fv.prop_neg2 != 0 : REXCVAR_GET(gta4_quest_taa_full_oracle_neg2));
    fv.xfer = s8_asked ? (fv.prop_xfer >= 0 ? uint32_t(fv.prop_xfer) : REXCVAR_GET(gta4_quest_taa_full_s8_xfer)) & 1u
                       : 0u;
    if (fv.s8_img && (!s8_asked || family != 1 || fv.s8_w != s.width || fv.s8_h != s.height)) {
      if (++fv.s8_unused >= kTaaReleaseAfterOff) {
        TaaFullS8KillImage(fv.device, fv.s8_img, fv.s8_mem, &fv.s8_view, 1);
        fv.s8_w = fv.s8_h = 0;
        fv.s8_unused = 0;
        NdLog("taa: FULL S8 apply image released");
      }
    } else {
      fv.s8_unused = 0;
    }
    if (fv.mask != fv.mask_prev) {
      NdLog(fmt::format("taa: FULL variant mask {} -> {} ({} -> {})", fv.mask_prev, fv.mask,
                        NdTaaFullVName(NdTaaFullVNormalize(fv.mask_prev)), NdTaaFullVName(NdTaaFullVNormalize(fv.mask))));
      fv.mask_prev = fv.mask;
    }
    // V6 (bit 256): the levers and the FULL images' usage class (nd_taa_full_v_logic.h NdTaaFullImgClass). Images of
    // another class are not used (TaaEnsureResources refuses res) and released kTaaReleaseAfterOff frames later
    // (their last reader has completed); the next FULL frame creates them in the class it needs. Bit 256 clear and
    // gta4_quest_taa_full_img 0: class 0 = today's images (no format query, nothing else differs).
    fv.opt = (fv.prop_opt >= 0 ? uint32_t(fv.prop_opt) : REXCVAR_GET(gta4_quest_taa_full_frag_opt)) & kNdTaaFragOptMax;
    fv.img = std::min<uint32_t>(fv.prop_img >= 0 ? uint32_t(fv.prop_img) : REXCVAR_GET(gta4_quest_taa_full_img),
                                kNdTaaFullImgMax);
    const uint32_t vnorm = NdTaaFullVNormalize(fv.mask);
    const bool vfrag = NdTaaFullVFrag(vnorm);
    fv.img_held = false;
    if ((vfrag || fv.img) && !fv.img_failed) {
      NdTaaFullImgIn in;
      in.cvar = fv.img;
      in.frag = vfrag && !fv.frag_off;
      in.fmt_ok = TaaFullVFragFormats(fv, s.device);
      in.pipe_ready = fv.pipe[vnorm] != VK_NULL_HANDLE;
      in.sharpen = mode == kNdTaaSharp;
      in.stats_every = s.full_stats_every;
      in.ceil = s.full_ceil;
      in.oracle_every = fv.every;
      fv.img_need = NdTaaFullImgClass(in, &fv.img_held);
    } else {
      fv.img_need = 0;
    }
    if (s.display && fv.img_have != fv.img_need) {
      if (++fv.img_unused >= kTaaReleaseAfterOff) {
        NdLog(fmt::format("taa: FULL resources released for the image class {} -> {}", fv.img_have,
                          fv.img_need));
        TaaDestroyResources();
        fv.img_unused = 0;
      }
    } else {
      fv.img_unused = 0;
    }
    // (kept only while an oracle can run: not while the guard blocks FULL or the legacy latch refuses the oracle;
    // V6: a set of the other usage - with / without COLOR_ATTACHMENT - is released and re-created)
    if (fv.simg[0] && (!NdTaaFullOracleKeepShadow(fv.every, family == 1, s.full_legacy, s.fguard.Blocked()) ||
                       fv.sfrag != vfrag)) {
      if (++fv.shadow_unused >= kTaaReleaseAfterOff) {
        TaaFullVDestroyShadow(fv);
        NdLog("taa: FULL oracle shadow set released");
      }
    } else {
      fv.shadow_unused = 0;
    }
  }
  NdTaaFullGuardStep gstep;
  if (!s.full_legacy) {
    s.fguard.slow_ns = s.trip.slow_ns;
    s.fguard.hard_ns = uint64_t(std::clamp(REXCVAR_GET(gta4_quest_taa_full_hard_ms), NdTaaFullGuard::kHardMsMin,
                                           NdTaaFullGuard::kHardMsMax) *
                                1e6);
    s.fguard.cool_ns = uint64_t(std::clamp(REXCVAR_GET(gta4_quest_taa_full_cool_s), 1.0, 600.0) * 1e9);
    gstep = NdTaaFullGuardFrameStart(s.fguard, mode, s.mode_prev, s.full_legacy_prev, now_guard);
    if (gstep.armed) {
      if (s.fguard.state == kNdTaaFgHang)
        NdLog(fmt::format("taa: FULL NOT RUNNING: TAA switched on again, but the guard saw a GPU hang ({:.2f} ms > "
                          "{:.0f} ms): FULL stays off for this launch (restart the game)",
                          double(s.fguard.trip_ns) * 1e-6, double(s.fguard.hang_ns) * 1e-6));
      else
        s.fg_logged_state = kNdTaaFgRun;
      if (gstep.selected)
        NdLog(fmt::format("taa: FULL guard = adaptive (gta4_quest_taa_full_trip 0): hard limit {:.0f} ms ({} in {:.0f} s = "
                          "off until TAA is switched off and on), hang {:.0f} ms = off for the launch, cool-off {:.1f} s "
                          "(x1/x1/x6/x24 while trips repeat), at most {} re-arms per {:.0f} s, slow limit <= {:.0f} ms",
                          double(s.fguard.hard_ns) * 1e-6, s.fguard.fault_hard,
                          double(NdTaaFullGuard::kFaultWindowNs) * 1e-9, double(s.fguard.hang_ns) * 1e-6,
                          double(s.fguard.cool_ns) * 1e-9, s.fguard.rearm_max,
                          double(NdTaaFullGuard::kRearmWindowNs) * 1e-9, double(s.fguard.limit_cap_ns) * 1e-6));
      else if (gstep.was_blocked && s.fguard.state == kNdTaaFgRun)
        NdLog("taa: FULL guard re-armed (TAA switched on again)");
    }
    if (gstep.rearmed) {
      s.fg_logged_state = kNdTaaFgRun;
      NdLog(fmt::format("taa: FULL re-armed after the cool-off (history reset; automatic re-arm {} of this launch, {} "
                        "in the last {:.0f} s)",
                        s.fguard.rearms, s.fguard.RearmsInWindow(now_guard),
                        double(NdTaaFullGuard::kRearmWindowNs) * 1e-9));
    }
    if (s.fguard.state != s.fg_logged_state) {  // (parked / fault entered: once per state change)
      s.fg_logged_state = s.fguard.state;
      if (s.fguard.state == kNdTaaFgParked)
        NdLog(fmt::format("taa: FULL NOT RUNNING: re-arm cap ({} per {:.0f} s) reached; next re-arm in {:.1f} s",
                          s.fguard.rearm_max, double(NdTaaFullGuard::kRearmWindowNs) * 1e-9,
                          s.fguard.LeftS(now_guard)));
    }
  }
  if (NdTaaFullHistoryReset(gstep.rearmed, s.full_ceil_prev, s.full_ceil)) {
    for (uint32_t e = 0; e < 2; ++e) {
      if (s.view[e].valid) ++s.resets[e][kNdTaaResetMode];
      s.view[e].valid = false;
    }
    if (s.full_ceil != s.full_ceil_prev)
      NdLog(fmt::format("taa: FULL ceiling bits {} -> {} ({} -> {}): history reset", s.full_ceil_prev, s.full_ceil,
                        NdTaaFullCeilName(s.full_ceil_prev), NdTaaFullCeilName(s.full_ceil)));
  }
  s.full_ceil_prev = s.full_ceil;
  s.full_legacy_prev = s.full_legacy;
  s.blocked = NdTaaGuardBlocks(s.full_legacy, s.trip.tripped, mode, s.fguard.Blocked());
  {  // TAA LITE2: a hang (direct guard or fallback sample) / a guard fault = mode 4 OFF, as FULL
    const bool l2_off = NdTaaLite2Blocks(mode, s.l2.guard.state, s.l2.hang_off);
    if (l2_off && !s.l2.off_logged)
      NdLog(fmt::format("taa-lite2: TAA LITE2 NOT RUNNING ({}): TAA off {} (refused[tripped])",
                        s.l2.hang_off || s.l2.guard.state == kNdTaaFgHang ? "GPU hang" : "guard fault",
                        s.l2.hang_off || s.l2.guard.state == kNdTaaFgHang ? "for this launch (restart the game)"
                                                                          : "until TAA leaves LITE and comes back"));
    s.l2.off_logged = l2_off;
    s.blocked = s.blocked || l2_off;
  }
  s.mode_prev = mode;
  // The XR compositor's SHARPEN AUTO (the VR menu default, quest_taa_menu.h SharpenAutoMode): OFF while TAA WORKS
  // (RDR1's default; a sharpen after TAA re-sharpens its edges), QUALITY otherwise. Published from the NdTaaWorking
  // latch (applied frames, not the switch: an init refusal or a run of refused frames - theater, cutscenes - keeps
  // QUALITY); Off at once here for TAA off / tripped / init refused, again below after TaaInit and the frame gate, and
  // in TaaAtCommand per outcome. A relaxed store.
  if (NdTaaCannotWork(mode, s.blocked, s.tried, s.ok)) s.working.Off();
  quest_xr::SetTaaOn(s.working.On());
  s.debug = s.prop_debug >= 0 ? uint32_t(s.prop_debug) : REXCVAR_GET(gta4_quest_taa_debug);
  s.cam_src = s.prop_cam_src >= 0 ? uint32_t(s.prop_cam_src) : REXCVAR_GET(gta4_quest_taa_cam_src);
  s.present_id = taa_present_id_;
  // the quest_xr camera record (off: FrameCamera / FrameProjection / FramePresented store nothing)
  const bool want_cam = mode != 0 && !s.blocked && s.cam_src != kNdTaaCamSrcEnv;
  if (want_cam != s.cam_wanted) {
    quest_xr::TaaCameraWanted(want_cam);
    s.cam_wanted = want_cam;
  }
  if (s.pending) {  // the last frame's hook never ran (an aborted frame, or no command after the composite)
    s.pending = false;
    ++s.refused[kNdTaaRMissed];
    // fix: the history is kept (RDR TaaPass skip(): m.views stay valid; the age / gap rule decides)
    s.working.Idle();
  }
  s.comp = SIZE_MAX;
  s.depth = nullptr;
  s.frame_env = environmental_data;
  s.frame_w = width;
  s.frame_h = height;
  const uint64_t now = NdNowNs();
  // The 5 s summary.
  if (!s.t_report) {
    s.t_report = now;
  } else if (now - s.t_report >= kTaaReportNs) {
    if (s.frames) {
      // (the trip state and the accounting first: quest/tools/m35/taa_ab.sh keeps 260 columns of the line). tripped=:
      // the guard's refusal now, or a trip anywhere in this window - a trip and its re-arm between two lines still
      // marks the window (quest/tools/m35/taa_gate.py drops it).
      const int64_t unacc = NdTaaUnaccounted(s.frames, s.active, s.refused.data(), kNdTaaRCount);
      // (TAA: a blocked mode 4 shows its own guard's kind; a fallback hang latch = hard)
      const bool l2_blocked = NdTaaLite2Blocks(s.mode, s.l2.guard.state, s.l2.hang_off);
      const uint32_t tripped_kind = NdTaaTrippedKind(
          s.blocked, s.full_legacy && !l2_blocked, s.trip.kind,
          l2_blocked ? (s.l2.hang_off ? uint32_t(kNdTaaTripHard) : uint32_t(s.l2.guard.kind)) : uint32_t(s.fguard.kind),
          s.fg_window_kind);
      std::string line = fmt::format("taa mode={} debug={} tripped={} frames={} active={} eyes={} unacc={}", s.mode,
                                     s.debug, tripped_kind != kNdTaaTripNone ? kNdTaaTripNames[tripped_kind] : "0",
                                     s.frames, s.active,
                                     s.eyes, unacc);
      if (unacc != 0 && s.unacc_logs++ < 4)
        NdLog(fmt::format("taa: WARNING {} frame(s) of the window ended in neither active nor a refusal (a silent path "
                          "in quest/deferred/nd_taa.inc)", unacc));
      for (uint32_t e = 0; e < 2; ++e) {
        line += fmt::format(" resets{}[", e ? "R" : "L");
        for (uint32_t k = 0; k < kNdTaaResetCount; ++k) line += fmt::format("{}{}", k ? "/" : "", s.resets[e][k]);
        line += "]";
      }
      line += " refused[";
      for (uint32_t k = 0; k < kNdTaaRCount; ++k)
        if (s.refused[k]) line += fmt::format("{}{}:{}", line.back() == '[' ? "" : ",", kNdTaaRNames[k], s.refused[k]);
      line += "]";
      // the frame camera: per source ok/none/fields/vi/proj (every frame that reached the camera step), the source used
      line += fmt::format(" cam_src={} cam[", s.cam_src);
      for (uint32_t src = 0; src < kNdTaaSrcCount; ++src) {
        line += fmt::format("{}{}", src ? " " : "", kNdTaaSrcNames[src]);
        for (uint32_t k = 0; k < kNdTaaCamCount; ++k) line += fmt::format("{}{}", k ? "/" : "=", s.cam[src][k]);
      }
      line += "] used[";
      for (uint32_t src = 0; src < kNdTaaSrcCount; ++src)
        line += fmt::format("{}{}:{}", src ? "," : "", kNdTaaSrcNames[src], s.cam_used[src]);
      line += fmt::format("] near={:.1f}m hint={}dm rect={},{}-{},{} win=L{}-{}/R{}-{} fmt={} gpu_us={:.0f}/{:.0f} "
                          "n={} over5={} ts_lost={} flush_us={:.0f}/{:.0f} trip={}/{:.2f}ms/limit {:.1f}ms/at {:.1f}ms/"
                          "floor {:.1f}ms/med {:.2f}ms/rearms {} "
                          "secs={:.1f}",
                          s.near_m, s.near_hint_dm, s.rect.x0, s.rect.y0, s.rect.x1, s.rect.y1, s.win[0].x0,
                          s.win[0].x1, s.win[1].x0,
                          s.win[1].x1, uint32_t(s.target_format),
                          s.gpu_n ? double(s.gpu_ns) / double(s.gpu_n) / 1000.0 : 0.0,
                          double(s.gpu_max_ns) / 1000.0, s.gpu_n, s.over5, s.ts_lost,
                          s.active ? double(s.flush_ns) / double(s.active) / 1000.0 : 0.0,
                          double(s.flush_max_ns) / 1000.0, kNdTaaTripNames[s.trip.kind], double(s.trip.trip_ns) * 1e-6,
                          double(s.trip.Limit()) * 1e-6, double(s.trip.trip_limit_ns) * 1e-6,
                          double(s.trip.slow_ns) * 1e-6, double(s.trip.median_ns) * 1e-6, s.trip.rearms,
                          double(now - s.t_report) / 1e9);
      // per family GPU time (an A/B FULL vs LITE inside one window stays readable) and the LITE levers
      const auto avg_us = [&](uint32_t f) {
        return s.gpu_family_n[f] ? double(s.gpu_family_ns[f]) / double(s.gpu_family_n[f]) / 1000.0 : 0.0;
      };
      // (in mode 4 lite[area=] is the area LITE2 runs - never below 70, a prop asking 50 shows 70 - and LITE2's own
      // pass time is gpu_by_l2[..] after the lite group; gpu_by[full lite] keeps its format for the parsers, e.g.
      // taa_price.py RE_TAA_BY)
      line += fmt::format(" gpu_by[full={:.0f}/{} lite={:.0f}/{}] lite[area={} cubic={} depth={} fp16={} k={:.2f} "
                          "noapply={} blit_hist={}] gpu_by_l2[lite2={:.0f}/{}]",
                          avg_us(1), s.gpu_family_n[1], avg_us(2), s.gpu_family_n[2],
                          s.mode == kNdTaaLite2 ? s.l2.area_pct : s.lite_area_pct, s.lite_cubic ? 1 : 0,
                          s.lite_depth ? 1 : 0, s.lite_half_used ? 1 : 0, s.lite_k, s.lite_noapply, s.lite_blit_hist,
                          avg_us(3), s.gpu_family_n[3]);
      // the depth source (822 = the X2 copy, no glass) and LITE's history acceptance (nd_taa_logic.h)
      if (s.d822.ok || s.d822.fallback) {
        line += fmt::format(" depth822=ok:{}/fb:{}[", s.d822.ok, s.d822.fallback);
        for (uint32_t k = 0; k < kNdTaaDepthWhys; ++k)
          if (s.d822.why[k])
            line += fmt::format("{}{}:{}", line.back() == '[' ? "" : ",", quest_census::Depth822WhyName(k),
                                s.d822.why[k]);
        line += "]";
      } else {
        line += fmt::format(" depth822=off:{}", s.d822.off);
      }
      line += fmt::format(" lite_stats[");
      for (uint32_t e = 0; e < 2; ++e) {
        const NdTaaLiteStats& st = s.lite_stats[e];
        line += fmt::format("{}{} n={} px={:.0f} in={:.1f}% clip={:.1f}% near={:.1f}% b>0={:.1f}% b>=.9={:.1f}% "
                            "nmean={:.2f}",
                            e ? " | " : "", e ? "R" : "L", st.samples, st.PxPerFrame(),
                            st.Pct(kNdTaaStInside, kNdTaaStProcessed), st.Pct(kNdTaaStClipped, kNdTaaStInside),
                            st.Pct(kNdTaaStNear, kNdTaaStProcessed), st.Pct(kNdTaaStBPos, kNdTaaStProcessed),
                            st.Pct(kNdTaaStBHigh, kNdTaaStProcessed), st.MeanN());
      }
      line += fmt::format("] empty={} stale={} hint_prop={}", s.stats_empty, s.stats_stale, s.prop_near_dm >= 0 ? 1 : 0);
      // The FULL guard, the diag module (counters / CEILING arms), the FULL counters
      if (s.full_legacy)
        line += fmt::format(" full_guard[legacy st={} kind={}]", s.trip.tripped ? "latched" : "run",
                            kNdTaaTripNames[s.trip.kind]);
      else
        line += fmt::format(" full_guard[m57 st={} kind={} left={:.1f}s trips={}/{} hangs={} rearms={} win={}/{} "
                            "hardwin={}/{} lvl={} arms={} exempt={} counted={} ignored={} hard={:.0f}ms cool={:.1f}s "
                            "limit={:.1f}ms med={:.2f}ms]",
                            kNdTaaFgNames[s.fguard.state], kNdTaaTripNames[s.fguard.kind], s.fguard.LeftS(now),
                            s.fguard.trips_hard, s.fguard.trips_slow, s.fguard.hangs, s.fguard.rearms,
                            s.fguard.RearmsInWindow(now), s.fguard.rearm_max, s.fguard.HardInWindow(now),
                            s.fguard.fault_hard, s.fguard.cool_level, s.fguard.arms, s.fguard.exempt, s.fguard.counted,
                            s.fguard.ignored, double(s.fguard.hard_ns) * 1e-6, double(s.fguard.cool_ns) * 1e-9,
                            double(s.fguard.Limit()) * 1e-6, double(s.fguard.median_ns) * 1e-6);
      line += fmt::format(" full_diag[stats_every={} ceil={}({}) diag_frames={} ceil_frames={} refused={}] full_stats[",
                          s.full_stats_every, s.full_ceil, NdTaaFullCeilName(s.full_ceil), s.full_diag_frames,
                          s.full_ceil_frames, s.full_diag_refused);
      for (uint32_t e = 0; e < 2; ++e) {
        const NdTaaLiteStats& st = s.full_stats[e];
        line += fmt::format("{}{} n={} px={:.0f} in={:.1f}% clip={:.1f}% near={:.1f}% b>0={:.1f}% b>=.9={:.1f}% "
                            "nmean={:.2f} cheap={:.0f}",
                            e ? " | " : "", e ? "R" : "L", st.samples, st.PxPerFrame(),
                            st.Pct(kNdTaaStInside, kNdTaaStProcessed), st.Pct(kNdTaaStClipped, kNdTaaStInside),
                            st.Pct(kNdTaaStNear, kNdTaaStProcessed), st.Pct(kNdTaaStBPos, kNdTaaStProcessed),
                            st.Pct(kNdTaaStBHigh, kNdTaaStProcessed), st.MeanN(),
                            st.samples ? double(st.w[kNdTaaStCheap]) / double(st.samples) : 0.0);
      }
      line += "]";
      line += TaaFullVReport(s.fv);  // Exact variants: the active variant, O-FULL (nd_taa_full_v.inc)
      line += TaaFullFragReport(s.fv);  // V6 (empty unless V6 is in play)
      // (appended at the END of the line: the columns before it are unchanged for the old parsers): the zero-weight
      // census of the FULL counters frames (only while gta4_quest_taa_full_stats runs or words came back) and the
      // DIRECT arm (only while ceiling bit 8 is set or it ran / was refused in this window)
      if (s.full_stats_every || s.full_zw[0].samples || s.full_zw[1].samples) {
        line += " full_zw[";
        for (uint32_t e = 0; e < 2; ++e) {
          const NdTaaZwStats& z = s.full_zw[e];
          // (the tile / workgroup / subgroup columns count e0 = known zero BEFORE the clip; odd is the raw pixel
          // count any - (a0 + occl + clip0); sgsz = the waves' gl_SubgroupSize values, sgdev = the device's default
          // subgroupSize)
          line += fmt::format("{}{} n={} px={:.0f} a0={:.3f}% occl={:.3f}% clip0={:.3f}% any={:.3f}% h0={:.3f}% "
                              "nmaxlt1={:.3f}% t8={:.0f} t8all={:.3f}% t8any={:.3f}% wg={:.0f} wgall={:.3f}% "
                              "wgany={:.3f}% e0={:.3f}% sg={:.0f} sgall={:.3f}% sgany={:.3f}% sgsz={} sgdev={} odd={}",
                              e ? " | " : "", e ? "R" : "L", z.samples,
                              z.samples ? double(z.processed) / double(z.samples) : 0.0, z.PctPx(kNdTaaZwA0),
                              z.PctPx(kNdTaaZwOccl), z.PctPx(kNdTaaZwClip0), z.PctPx(kNdTaaZwAny),
                              z.PctPx(kNdTaaZwH0), z.PctPx(kNdTaaZwNmax), z.PerFrame(kNdTaaZwT8),
                              z.Pct(kNdTaaZwT8All, kNdTaaZwT8), z.Pct(kNdTaaZwT8Any, kNdTaaZwT8),
                              z.PerFrame(kNdTaaZwWg), z.Pct(kNdTaaZwWgAll, kNdTaaZwWg),
                              z.Pct(kNdTaaZwWgAny, kNdTaaZwWg), z.PctPx(kNdTaaZwE0), z.PerFrame(kNdTaaZwSg),
                              z.Pct(kNdTaaZwSgAll, kNdTaaZwSg), z.Pct(kNdTaaZwSgAny, kNdTaaZwSg),
                              NdTaaZwSizes(z.w[kNdTaaZwSgSizes]), s.zw_dev_subgroup, z.OddPx());
        }
        line += "]";
      }
      if ((s.full_ceil & kNdTaaFullCeilDirect) || s.direct_frames || s.direct_refused) {
        line += fmt::format(" full_direct[frames={} refused={}", s.direct_frames, s.direct_refused);
        for (uint32_t k = 1; k < kNdTaaDirectWhys; ++k)
          if (s.direct_why[k]) line += fmt::format(" {}={}", kNdTaaDirectWhyNames[k], s.direct_why[k]);
        line += fmt::format(" img={}x{}]", s.fdiag.direct_w, s.fdiag.direct_h);
      }
      line += TaaFullS8Report(s.fv);  // .A S8 + O-TGT (at the END; empty unless S8 is in play)
      line += TaaFullZwReport(s.fv);  // .B ZW (after it; empty unless ZW is in play)
      NdLog(line);
      if (s.fv.neg && s.fv.every)
        NdLog("taa: ORACLE NEGATIVE CONTROL ACTIVE (gta4_quest_taa_full_oracle_neg): the oracle's variant run reads one "
              "tap one texel off - every sample must FAIL (it writes only the shadow set; the picture is not affected)");
      if (s.fv.neg2 && s.fv.every)
        NdLog("taa: ORACLE SECOND NEGATIVE CONTROL ACTIVE (gta4_quest_taa_full_oracle_neg2): the S8 shadow run converts "
              "with the other half rounding - every non-reset O-TGT sample must FAIL by one code (the shadow image only); "
              "a ZW shadow run's fast-side pixels read the scene one texel off - O-FULL must FAIL on every sample whose "
              "waves took the fast side (full_wave wfast > 0)");
      // A distinct line while FULL is selected but a guard keeps it off (the menu still says FULL)
      if (NdTaaFamily(s.mode) == 1 && s.blocked) {
        if (s.full_legacy)
          NdLog(fmt::format("taa: FULL NOT RUNNING: the legacy trip latch ({}, {:.2f} ms) holds it off for this launch "
                            "(gta4_quest_taa_full_trip 1); the picture has no TAA",
                            kNdTaaTripNames[s.trip.kind], double(s.trip.trip_ns) * 1e-6));
        else if (s.fguard.state == kNdTaaFgHang)
          NdLog(fmt::format("taa: FULL NOT RUNNING: guard hang (one sample {:.2f} ms > {:.0f} ms); off for this launch "
                            "(TAA off -> on does not bring it back); the picture has no TAA",
                            double(s.fguard.trip_ns) * 1e-6, double(s.fguard.hang_ns) * 1e-6));
        else if (s.fguard.state == kNdTaaFgFault)
          NdLog(fmt::format("taa: FULL NOT RUNNING: guard fault ({} hard trips > {:.0f} ms in {:.0f} s, last {:.2f} ms); "
                            "off until TAA is switched off and on; the picture has no TAA",
                            s.fguard.HardInWindow(now), double(s.fguard.hard_ns) * 1e-6,
                            double(NdTaaFullGuard::kFaultWindowNs) * 1e-9, double(s.fguard.trip_ns) * 1e-6));
        else
          NdLog(fmt::format("taa: FULL NOT RUNNING: guard {} after a {} trip ({:.2f} ms > {:.1f} ms); re-arm in {:.1f} s; "
                            "the picture has no TAA",
                            kNdTaaFgNames[s.fguard.state], kNdTaaTripNames[s.fguard.kind],
                            double(s.fguard.trip_ns) * 1e-6, double(s.fguard.trip_limit_ns) * 1e-6,
                            s.fguard.LeftS(now)));
      }
      // A distinct line every 5 s while a CEILING arm is set (a prop left after an aborted chain must not pass for a
      // normal FULL session: the 5 s line alone shows it only at its very end)
      if (s.full_ceil & kNdTaaFullCeilPicture)
        NdLog(fmt::format("taa: CEILING ARM {} ACTIVE: the picture is WRONG (diagnostics only, never a mode; "
                          "gta4_quest_taa_full_ceil / setprop debug.gta4.taa_full_ceil \"\" ends it); {} ceiling frames",
                          NdTaaFullCeilName(s.full_ceil), s.full_ceil_frames));
      else if (s.full_ceil & kNdTaaFullCeilControl)
        NdLog(fmt::format("taa: CEILING CONTROL ARM ACTIVE: FULL through the diag module with no arm (diagnostics; "
                          "bitwise equality with the default module not verified); {} control frames",
                          s.full_ceil_frames));
      // TAA DIRECT: its own line (the "taa mode=" columns above stay as quest/tools/m35/taa_ab.sh reads them)
      TaaDirectReport(s.direct, s.direct.prop >= 0 ? uint32_t(s.direct.prop) : REXCVAR_GET(gta4_quest_taa_direct));
    }
    s.frames = s.active = s.eyes = s.gpu_ns = s.gpu_max_ns = s.gpu_n = s.flush_ns = s.flush_max_ns = 0;
    s.over5 = s.ts_lost = 0;
    s.lite_noapply = s.lite_blit_hist = 0;
    s.d822.Reset();
    s.lite_stats[0].Reset();
    s.lite_stats[1].Reset();
    s.stats_empty = s.stats_stale = 0;
    s.full_stats[0].Reset();
    s.full_stats[1].Reset();
    s.full_diag_frames = s.full_ceil_frames = s.full_diag_refused = 0;
    s.full_zw[0].Reset();
    s.full_zw[1].Reset();
    s.direct_frames = s.direct_refused = 0;
    s.direct_why = {};
    TaaEyeReport(s.eye_fuse, NdTaaFamily(s.mode) == 3 ? "lite2" : NdTaaFamily(s.mode) == 1 ? "full" : s.mode ? "lite" : "off");
    TaaLite2Report(s.l2, now, NdTaaFamily(s.mode) == 3,
                   fmt::format("src={} k={:.2f} wide={} props[area={} subpx={} cubic={} fp16={}]",
                               s.prop_mode >= 0 ? "prop" : s.flat.on ? "2d" : "cvar", s.lite_k, s.lite_wide ? 1 : 0,
                               s.prop_lite_area,
                               s.prop_lite_subpx, s.prop_lite_cubic, s.prop_lite_fp16));  // TAA LITE2: its own 5 s line (only while it ran)
    TaaFullVResetWindow(s.fv);
    TaaFp16Report(g_taa_fp16);  // FP16 probe: its own 5 s line (only while on / counting), the window reset
    s.fguard.exempt = s.fguard.counted = s.fguard.ignored = 0;
    s.fg_window_kind = kNdTaaTripNone;
    for (uint32_t f = 0; f < kNdTaaFamilies; ++f) s.gpu_family_ns[f] = s.gpu_family_n[f] = 0;
    s.resets[0] = {};
    s.resets[1] = {};
    s.refused = {};
    for (auto& c : s.cam) c = {};
    s.cam_used = {};
    s.t_report = now;
  }
  // TAA IN 2D: the pipelines are made on the first flat frame (the loading screen at the start), not on the first frame
  // of a cutscene. Each is tried once per launch.
  if (want_2d && flat && !s.blocked) {
    if (!s.tried) TaaInit();
    if (s.ok && !s.l2.tried && !s.fv.hgate) TaaLite2Init(s.l2);
  }
  if (!mode) {
    // Off: the history is gone; the images go kTaaReleaseAfterOff recorded frames later (the family rule above).
    s.view[0].valid = s.view[1].valid = false;
    return;
  }
  ++s.frames;
  ++s.frame;  // Fix (RDR TaaPass skip()): every render frame, so a refused frame is a gap, not a reset
  // (CXWIN-TRIM O-CXT-R) the slot / frame a recovery sample's readback completes with (TaaEyeRcOnSlotCompleted)
  s.eye_fuse.rc_slot = uint8_t(active_frame_slot_ & 1u);
  s.eye_fuse.rc_frame = s.frame;
  // From here every return ends the frame with a refusal (NdTaaFrameStartGate; nothing after the frame counter is
  // silent - the trip latch was) or arms the record loop's hook (TaaAtCommand: active or a refusal; a hook that never
  // runs is refused missed at the next frame start).
  if (!s.blocked && !s.tried) TaaInit();
  // The frame's final composite: the last composite draw (F6AE / 7756 / 5D2A; NdFinalCompositeIndex).
  if (!s.blocked && s.ok) s.comp = NdFinalCompositeIndex();
  const uint32_t gate = NdTaaFrameStartGate(s.blocked, s.ok, s.comp != SIZE_MAX);
  if (gate != kNdTaaRCount) {
    ++s.refused[gate];
    // SHARPEN AUTO: an init refusal (TaaInit just ran) is Off at once; no composite (theater, loading) idles the latch
    if (NdTaaCannotWork(mode, s.blocked, s.tried, s.ok)) s.working.Off();
    else s.working.Idle();
    quest_xr::SetTaaOn(s.working.On());
    // fix: a refused frame keeps the history (RDR skip(); was: every refusal wiped both eyes, about 3 frames without
    // AA per refusal). A tripped / failed TAA never reaches a resolve again, so nothing stale is read.
    return;
  }
  taa_frame_ = true;
  taa_due_ = s.comp + 1;
  s.pending = true;
  s.pick.Reset();  // (the X2 candidates of this frame: TaaNoteResolve / TaaNoteScope until TaaAtCommand)
}

// The first command after the final composite and TAA, outside any scope (graphics_system.h hud_clean_due_).
void Gta4NativeGraphicsSystem::HudCleanAtCommand(VkCommandBuffer command_buffer, uint32_t width, uint32_t height) {
  hud_clean_due_ = SIZE_MAX;
  if (hud_clean_comp_ >= current_frame_.size()) return;
  const NativeCommand& comp = Cmd(hud_clean_comp_);
  if (!comp.pipeline_state) return;
  NativeSurfaceImage* x =
      GetOrCreateSurfaceImage(comp.pipeline_state->render_targets[0], false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
  if (n1_frame_.tail) [[unlikely]] x = N1TailTaaTarget(x);
  if (!x || x->is_reflection || x->aspect != VK_IMAGE_ASPECT_COLOR_BIT || x->samples != VK_SAMPLE_COUNT_1_BIT ||
      !x->resource.image)
    return;
  const uint32_t w = x->logical_width && x->logical_width <= x->width ? x->logical_width : x->width;
  const uint32_t h = x->logical_height && x->logical_height <= x->height ? x->logical_height : x->height;
  if (w != width || h != height) return;
  quest_stereo::HudCleanRecord(command_buffer, x->resource.image, x->layout, width, height);
}

// The frame's final composite: the index of the last composite draw (F6AE / 7756 / 5D2A) in current_frame_, or
// SIZE_MAX (none, or that draw is a temporal composite). TAA's point (TaaFrameStart) and, whatever the TAA mode, the
// T4 scope of (quest/deferred/nd_vrs_post.inc, gta4_quest_vrs_post bit 1).
size_t Gta4NativeGraphicsSystem::NdFinalCompositeIndex() const {
  for (size_t i = current_frame_.size(); i-- > 0;) {
    const NativeCommand& c = View(i);
    if (!NdIsFinalCompositeDraw(c)) continue;
    return c.temporal_composite_mode ? SIZE_MAX : i;
  }
  return SIZE_MAX;
}
// A draw with a composite pixel shader (F6AE / 7756 / 5D2A), temporal or not: NdFinalCompositeIndex's test and the
// identity check of a T4 hint (nd_vrs_post.inc VrsPostHint).
bool Gta4NativeGraphicsSystem::NdIsFinalCompositeDraw(const NativeCommand& c) {
  if (c.type != CommandType::kDrawPrimitive && c.type != CommandType::kDrawIndexedPrimitive &&
      c.type != CommandType::kDrawPrimitiveUp)
    return false;
  if (!c.pipeline_state || !c.pipeline_state->pixel_shader_resource) return false;
  return NdTaaCompositePs(c.pipeline_state->pixel_shader_resource->hash);
}

// Scope begin (the final target of every scope) while taa_frame_: the last eye-size depth attachment (AppswRecNoteScope).
void Gta4NativeGraphicsSystem::TaaNoteScope(const NativeRenderingTarget& target) {
  NativeSurfaceImage* d = target.depth_surface;
  if (!d || !target.depth_stencil_attachment_active || target.is_reflection || target.uses_presenter ||
      d->is_reflection || d->samples != VK_SAMPLE_COUNT_1_BIT || !(d->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
      !d->sampled_view || !d->resource.image)
    return;
  TaaState& s = *taa_;
  if (uint64_t(d->width) * d->height * 2 < uint64_t(s.frame_w) * s.frame_h) return;  // shadow maps, mirrors, the phone
  s.depth = d;
  s.pick.ScopeMark();  // (AppSW P2's D2 rule: X2 is a d810 resolve noted before the last depth scope began - H3)
}

// RecordResolve's every outcome while taa_frame_ (as AppswRecNoteResolve): the eye-size depth resolves are the X2 (d810
// -> 822) candidates of this frame (quest_census::Depth2Pick).
void Gta4NativeGraphicsSystem::TaaNoteResolve(bool depth, bool ok, const void* source, const void* content_source,
                                              const NativeTextureImage* destination, uint64_t generation) {
  if (!taa_ || !destination) return;
  TaaState& s = *taa_;
  s.pick.Note(depth, ok, source, content_source, generation, destination->width, destination->height, s.frame_w,
              s.frame_h);
}

// The record loop, command_index >= taa_due_ (the first command after the composite), outside any scope (the caller
// ended it).
// lite_stats rate (night-code (iii)): read in TaaAtCommand. 8 = the fixed kNdTaaLiteStatsEvery rule before the switch
// exactly; 0 = never; N = every N-th processed LITE frame. The image never changes; the 5 s line's lite_stats[L n=..]
// shows how many frames were counted (n=0 at 0).
REXCVAR_DEFINE_UINT32(gta4_quest_taa_lite_stats, 0, "GTA IV/Graphics/Native Renderer",
                      "TAA LITE lite_stats (diagnostics only, the image is unchanged): count the shader's per-eye "
                      "stats every N-th processed LITE frame (0 = never, the default: no stats atomics, no HOST "
                      "barrier, no readback; the 5 s line's lite_stats[] shows n=0). Hot reload")
    .range(0, 1024)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

void Gta4NativeGraphicsSystem::TaaAtCommand(VkCommandBuffer command_buffer, size_t command_index,
                                            uint32_t submitted_frame) {
  (void)submitted_frame;
  taa_due_ = SIZE_MAX;
  taa_frame_ = false;
  TaaState& s = *taa_;
  TaaEyeGpu& ef = s.eye_fuse;
  if (ef.staged && !n1_frame_.t4_drawn) {  // N1 refuses this publication (arm[t4_skipped]).
    ef.staged = false;
    ++ef.dropped;
  }
  // All early returns leave E with the original pixel content before the first HUD command.
  const auto recover_eye = MakeScopeExit([&] {
    if (ef.staged) TaaEyeRecover(s.device, ef, command_buffer);
  });
  const auto refuse = [&](uint32_t why) {
    ++s.refused[why];
    // fix: the history is kept (RDR skip()); the gap / readable rules decide at the next resolve
    s.working.Idle();  // (SHARPEN AUTO: a refused frame did not change the picture)
    quest_xr::SetTaaOn(s.working.On());
  };
  s.pending = false;
  // The near field (the VR camera hook's hint, else the cvar): set before any refusal so the 5 s line shows it.
  s.near_hint_dm = s.prop_near_dm >= 0 ? uint32_t(s.prop_near_dm) : quest_xr::TaaNearDm();
  s.near_m = NdTaaNearMetres(s.near_hint_dm, float(REXCVAR_GET(gta4_quest_taa_near_m)));
  // (command_index > comp + 1: the commands between were not recorded - the loop's early continues come before this
  // hook - so the target still holds the composite's output with no HUD draw on it)
  if (s.comp >= current_frame_.size() || command_index <= s.comp) return refuse(kNdTaaRMissed);
  const NativeCommand& comp = Cmd(s.comp);
  if (!comp.pipeline_state) return refuse(kNdTaaRSurface);
  NativeSurfaceImage* x =
      GetOrCreateSurfaceImage(comp.pipeline_state->render_targets[0], false, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
  // N1 TAIL (quest/n1/n1_cvars.inc N1TailTaaTarget): while armed the composite went into E - TAA reads and writes E
  // through its shell (RGBA8; the apply blit is a same-format copy). Off: one byte test.
  if (n1_frame_.tail) [[unlikely]] x = N1TailTaaTarget(x);
  if (!x || x->is_reflection || x->aspect != VK_IMAGE_ASPECT_COLOR_BIT || x->samples != VK_SAMPLE_COUNT_1_BIT ||
      !x->resource.image || !x->resource.view || x->layout == VK_IMAGE_LAYOUT_UNDEFINED || x->width > 0xFFFFu ||
      x->height > 0xFFFFu)
    return refuse(kNdTaaRSurface);
  const uint32_t w = x->logical_width && x->logical_width <= x->width ? x->logical_width : x->width;
  const uint32_t h = x->logical_height && x->logical_height <= x->height ? x->logical_height : x->height;
  NativeSurfaceImage* d = s.depth;
  if (!d || d->layout == VK_IMAGE_LAYOUT_UNDEFINED || uint64_t(d->width) * d->height * 2 < uint64_t(w) * h ||
      d->width > 0xFFFFu || d->height > 0xFFFFu)
    return refuse(kNdTaaRDepth);
  const uint32_t dw = d->logical_width && d->logical_width <= d->width ? d->logical_width : d->width;
  const uint32_t dh = d->logical_height && d->logical_height <= d->height ? d->logical_height : d->height;
  // Camera and projection of the frame: every source is evaluated (counted per source in the 5 s line),
  // gta4_quest_taa_cam_src picks (nd_taa_logic.h NdTaaPickCamera).
  float xr_vi[16] = {}, xr_p[16] = {};
  uint32_t xr_flags = 0;
  const bool xr_present = s.cam_wanted && quest_xr::TaaFrameView(s.present_id, xr_vi, xr_p, &xr_flags);
  constexpr uint64_t kEnvVi = EnvironmentalFieldBit(EnvironmentalField::kViewInverseMatrix);
  constexpr uint64_t kEnvP = EnvironmentalFieldBit(EnvironmentalField::kProjectionMatrix);
  const auto env_input = [&](const EnvironmentalDataV2* e) {
    NdTaaCamInput in;
    in.present = e != nullptr;
    if (e) {
      in.has_vi = (e->valid_fields & kEnvVi) != 0;
      in.has_p = (e->valid_fields & kEnvP) != 0;
      in.vi = e->view_inverse_matrix.data();
      in.p = e->projection_matrix.data();
    }
    return in;
  };
  NdTaaCamInput inputs[kNdTaaSrcCount];
  inputs[kNdTaaSrcXr].present = xr_present;
  inputs[kNdTaaSrcXr].has_vi = (xr_flags & quest_xr::kTaaViewVi) != 0;
  inputs[kNdTaaSrcXr].has_p = (xr_flags & quest_xr::kTaaViewP) != 0;
  inputs[kNdTaaSrcXr].vi = xr_vi;
  inputs[kNdTaaSrcXr].p = xr_p;
  inputs[kNdTaaSrcComp] = env_input(comp.environmental_data.get());
  inputs[kNdTaaSrcFrame] = env_input(s.frame_env.get());
  NdTaaCamResult results[kNdTaaSrcCount];
  for (uint32_t src = 0; src < kNdTaaSrcCount; ++src) {
    results[src] = NdTaaEvalCamera(inputs[src]);
    const uint32_t why = results[src].why;
    ++s.cam[src][why];
    // once per launch per (source, outcome) with a matrix: the matrices themselves (the next run shows the real ones)
    const uint32_t bit = 1u << (src * kNdTaaCamCount + why);
    if (why != kNdTaaCamNone && !(s.cam_detail_logged & bit)) {
      s.cam_detail_logged |= bit;
      const NdTaaCamInput& in = inputs[src];
      const auto mat = [](bool has, const float* m) {
        if (!has || !m) return std::string("-");
        std::string t;
        for (int i = 0; i < 16; ++i) t += fmt::format("{}{:.6g}", i ? (i % 4 ? "," : " | ") : "", m[i]);
        return t;
      };
      const uint32_t k = results[src].detail;
      const char* detail = why == kNdTaaCamVi     ? kNdTaaViNames[k < kNdTaaViCount ? k : 0]
                           : why == kNdTaaCamProj ? kNdTaaPNames[k < kNdTaaPCount ? k : 0]
                                                  : "";
      const EnvironmentalDataV2* e = src == kNdTaaSrcComp ? comp.environmental_data.get() : s.frame_env.get();
      const uint64_t bits = src == kNdTaaSrcXr ? xr_flags : e ? e->valid_fields : 0;  // (xr: kTaaView*; env: fields)
      NdLog(fmt::format("taa: cam detail src={} why={}{}{}{} bits=0x{:X} present={} vi=[{}] P=[{}]",
                        kNdTaaSrcNames[src], kNdTaaCamNames[why], detail[0] ? "(" : "", detail, detail[0] ? ")" : "",
                        bits, s.present_id, mat(in.has_vi, in.vi), mat(in.has_p, in.p)));
    }
  }
  uint32_t used = kNdTaaSrcCount;
  const uint32_t cam_why = NdTaaPickCamera(s.cam_src, results, &used);
  if (cam_why != kNdTaaCamOk) {
    ++s.refused[kNdTaaRCamNone + (cam_why - kNdTaaCamNone)];
    // fix: an xr camera miss keeps the history (RDR skip()); the next frame reprojects over the gap
    s.working.Idle();
    quest_xr::SetTaaOn(s.working.On());
    return;
  }
  ++s.cam_used[used];
  const NdTaaCam cam = results[used].cam;
  const NdTaaFrustum frustum = results[used].f;
  // The eye windows of the composite target (the treatment its scope would get now) and the dead skip.
  VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  attachment.imageView = x->resource.view;
  attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = {{0, 0}, {w, h}};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &attachment;
  const quest_stereo::ScopeTreatment t = quest_stereo::GetScopeTreatment(command_buffer, info);
  if (t.dead_skip) return refuse(kNdTaaRDead);
  // (a recorded stereo frame whose composite target is not an eye image: shared by both eyes - never TAA'd per eye)
  if (t.kind == 2 || t.kind == 3) return refuse(kNdTaaRShared);
  const auto rect_of = [](const VkRect2D& r) {
    return NdTaaRect{r.offset.x, r.offset.y, r.offset.x + int32_t(r.extent.width), r.offset.y + int32_t(r.extent.height)};
  };
  const NdTaaRect full{0, 0, int32_t(w), int32_t(h)};
  const bool windowed = t.kind == 1 && (rect_of(t.left_area) != full || rect_of(t.right_area) != full);
  // The depth TAA reads (nd_taa_logic.h "the depth TAA reprojects with"): the game's X2 copy 822 (d810 before H3: the
  // world behind the glass) through AppSW P2's picker and checks (xr_appsw_rec.inc AppswRecRecord, F2'), else d810
  // for BOTH eyes. 822 is read in its tracked layout when a shader can already read it (the composite samples it),
  // else DEPTH_STENCIL_READ_ONLY, and restored (the tracker is never touched).
  static_assert(kNdTaaDepthWhys == quest_census::k822Whys, "nd_taa_logic.h depth why codes");
  VkImageView d_twin = VK_NULL_HANDLE;
#if REX_PLATFORM_ANDROID
  d_twin = quest_stereo::NdTwinView(d->sampled_view);
#endif
  NativeTextureImage* b822 = nullptr;
  VkImageView b822_twin = VK_NULL_HANDLE;
  uint32_t d822_why = quest_census::k822NoMatch;
  if (s.depth822) {
    quest_census::Depth822Check c;
    c.gen = s.pick.Pick(d);
    c.after_match = s.pick.after_match;
    c.src_w = dw;
    c.src_h = dh;
    c.d_twin = d_twin != VK_NULL_HANDLE;
    NativeTextureImage* tex = nullptr;
    if (c.gen) {
      auto it = native_texture_images_.find(c.gen);
      // (never d810's own image: its barriers would name one image in two layouts - reads as "gone")
      if (it != native_texture_images_.end() && it->second && it->second->resource.image && it->second->resource.view &&
          it->second->resource.image != d->resource.image)
        tex = it->second.get();
    }
    if (tex) {
      c.found = true;
      c.view_depth = tex->view_range.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT;
      c.view_2d = tex->view_type == VK_IMAGE_VIEW_TYPE_2D;
      c.single_sample = tex->samples == VK_SAMPLE_COUNT_1_BIT;
      c.layout_defined = tex->layout != VK_IMAGE_LAYOUT_UNDEFINED;
      c.b_w = tex->logical_width && tex->logical_width <= tex->width ? tex->logical_width : tex->width;
      c.b_h = tex->logical_height && tex->logical_height <= tex->height ? tex->logical_height : tex->height;
#if REX_PLATFORM_ANDROID
      b822_twin = quest_stereo::NdTwinView(tex->resource.view);
#endif
      c.b_twin = b822_twin != VK_NULL_HANDLE;
    }
    d822_why = quest_census::Depth822Decide(c);
    if (d822_why == quest_census::k822Ok) b822 = tex;
  }
  if (!s.d822.Note(s.depth822, d822_why)) {
    b822 = nullptr;
    b822_twin = VK_NULL_HANDLE;
  }
  const VkImage depth_image = b822 ? b822->resource.image : d->resource.image;
  const VkImageAspectFlags depth_aspect = b822 ? b822->aspect : d->aspect;
  const VkImageLayout depth_from = b822 ? b822->layout : d->layout;
  const VkImageLayout depth_read =
      b822 ? AppswRecReadLayout(depth_from, true) : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
  // (822: all mips / layers, as AppSW's F2' barrier; d810: the first mip and layer, as before)
  const VkImageSubresourceRange depth_range = b822 ? ui::vulkan::util::InitializeSubresourceRange(b822->aspect)
                                                   : ui::vulkan::util::InitializeSubresourceRange(d->aspect, 0, 1, 0, 1);
  const VkImageView depth_view = b822 ? b822->resource.view : d->sampled_view;
  const uint32_t depth_phys_w = b822 ? b822->width : d->width, depth_phys_h = b822 ? b822->height : d->height;
  // Twins (the right eye): all three or none.
  VkImageView right_scene = VK_NULL_HANDLE, right_depth = VK_NULL_HANDLE;
#if REX_PLATFORM_ANDROID
  right_scene = quest_stereo::NdTwinView(x->resource.view);
  right_depth = right_scene ? (b822 ? b822_twin : d_twin) : VK_NULL_HANDLE;
#endif
  if ((right_scene && !right_depth) || (t.kind == 1 && !right_scene)) return refuse(kNdTaaRTwin);
#if REX_PLATFORM_ANDROID
  // Probe only the unstaged path. This does not authorize a render
  // scope: if we stay in LITE2 it still needs its own check at issue.
  bool entered_compute = false;
  if (NdTaaIsLite2(s.mode) && s.fv.hgate && !ef.staged &&
      quest_sw_distance::percent.load(std::memory_order_relaxed) != 0) {
    uint32_t why = 0;
    if (!CxFullScopeNow(s.fv, command_buffer, &why) &&
        s.l2.cx_park.TryCompute(true, ef.staged, why == cxfull_v1::geometry || why == cxfull_v1::warm)) {
      entered_compute = true;
      // Match the family change at frame start. Both eyes start from
      // the current scene before the next compute frame accumulates.
      for (uint32_t e = 0; e < 2; ++e) {
        if (s.view[e].valid) ++s.resets[e][kNdTaaResetMode];
        s.view[e].valid = false;
      }
      s.mode = s.mode_prev = kNdTaaLite;
      s.family_prev = NdTaaFamily(s.mode);
      s.lite_unused = 0;
      s.lite_area_pct = s.l2.area_pct;
      ++s.l2.cx_parked_frames;
      NdLog(fmt::format("taa-lite2: AUTO SW compute at first geometry/warm refusal r{} (parks {})",
                        why, s.l2.cx_park.parks));
    }
  }
#endif
  const bool lite = NdTaaIsLite(s.mode);  // TAA LITE (nd_taa_logic.h "TAA LITE"): its own history images and pass
  // TAA LITE2 (nd_taa_lite2_logic.h / nd_taa_lite2.inc): LITE's math as a fragment pass, its own 2-layer history
  const bool lite2 = NdTaaIsLite2(s.mode);
#if REX_PLATFORM_ANDROID
  if (!entered_compute && s.l2.cx_park.parked && s.fv.hgate && !lite2) {  // (Q3S LITE2-CX) a parked mode 4: probe the witness (no scope)
    uint32_t cx_why = 0;
    if (s.l2.cx_park.Note(CxFullScopeNow(s.fv, command_buffer, &cx_why)))
      NdLog(fmt::format("taa-lite2: CXFULL witness back for {} frames: TAA LITE2 (mode 4) again (unparks {})",
                        kNdTaaLite2CxUnpark, s.l2.cx_park.unparks));
  }
#endif
  if (lite2) {
    ++s.l2.frames;
    if (s.l2.area_clamped) ++s.l2.clamped;
    if (!TaaLite2Init(s.l2) || !TaaLite2EnsureResources(s.l2, x->width, x->height)) return refuse(kNdTaaRRes);
  } else if (lite ? !TaaEnsureLiteResources(x->width, x->height) : !TaaEnsureResources(x->width, x->height)) {
    return refuse(kNdTaaRRes);
  }
  const uint32_t out = s.slots.Out(), read = s.slots.Read();
  VkImageView right_display = VK_NULL_HANDLE, right_hist_read = VK_NULL_HANDLE, right_hist_out = VK_NULL_HANDLE;
  VkImageView right_apply = VK_NULL_HANDLE;
#if REX_PLATFORM_ANDROID
  if (right_scene && !lite && !lite2) right_display = quest_stereo::NdTwinView(s.display_view);
  if (right_scene && lite2) right_apply = quest_stereo::NdTwinView(s.l2.apply_view);  // (LITE2: the apply eye image)
  if (right_scene && lite) {  // (the LITE history slots are eye images: their twins are the right eye's history)
    right_hist_read = quest_stereo::NdTwinView(s.lite_view[read]);
    right_hist_out = quest_stereo::NdTwinView(s.lite_view[out]);
    right_apply = quest_stereo::NdTwinView(s.lite_apply_view);
  }
#endif
  // (the display / the LITE history is not an eye image at this size)
  if (right_scene && (lite2  ? !right_apply
                      : lite ? !right_hist_read || !right_hist_out || !right_apply
                             : !right_display))
    return refuse(kNdTaaRTwin);
  const uint32_t eyes = right_scene ? 2u : 1u;
  {  // the blit needs BLIT_DST on the target's format
    VkFormatProperties fp{};
    s.device->vulkan_instance()->functions().vkGetPhysicalDeviceFormatProperties(s.device->physical_device(), x->format,
                                                                               &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) {
      if (s.init_logs++ < 4) NdLog(fmt::format("taa: composite target format {} has no BLIT_DST", uint32_t(x->format)));
      return refuse(kNdTaaRBlitDst);
    }
  }
  s.target_format = x->format;
  bool changed = false;
  // FULL: the union of the eye windows. LITE: the union of (eye window n the RDR centred area); each eye resolves its
  // own window n area (NdTaaEyeWindow below), the rest of the union takes the cheap path (nd_taa_logic.h NdTaaLitePick).
  // A cropped union is intentionally retained on the periodic whole-eye
  // refresh. On a real window whose margin grew to fill both attachments,
  // replace it instead. Require the current stereo record and a stable pair.
  bool remember_pair=windowed;
#if REX_PLATFORM_ANDROID
  if (NdTaaCxrectApplies(s.mode) && !windowed && s.eye_fuse.crop_probe && t.kind==1 && !t.dead_skip &&
      !t.nfg_skip && !t.multiview && eyes==2 && w==1440 && h==1488 &&
      !s.area.last_window.Empty() && s.area.last_window!=full &&
      s.eye_fuse.staged && !s.eye_fuse.crop.recorded && n1_frame_.t4_drawn &&
      n1_frame_.tail_redirects==1 && !n1_frame_.sample) {
    uint64_t serial=0;
    const uint32_t bits=quest_stereo::NdEyeWindowFrame(command_buffer,&serial);
    if (serial && (bits==1 || bits==5)) {
      remember_pair=true;
      NdLog(fmt::format("CXRECT full={} bits={} old={},{},{},{}",serial,bits,
          s.area.last_window.x0,s.area.last_window.y0,s.area.last_window.x1,s.area.last_window.y1));
    }
  }
#endif
  // (LITE2: its own memory and the 70 % floor - NdTaaLite2AreaRect; each eye resolves its window n that area)
  // (the flat screen, NdTaaFlat: every pixel of the picture is in view, not the eye windows' last union)
  const bool whole = s.flat.on && !windowed && (lite || lite2) && (lite2 ? s.l2.area_pct : s.lite_area_pct) >= 100;
  const NdTaaRect rect =
      whole  ? (lite2 ? s.l2.area : s.lite_area).PickWhole(w, h, &changed)
      : lite2  ? NdTaaLitePick(s.l2.area, windowed, rect_of(t.left_area), rect_of(t.right_area),
                             NdTaaLite2AreaRect(w, h, s.l2.area_pct), w, h, &changed)
      : lite ? NdTaaLitePick(s.lite_area, windowed, rect_of(t.left_area), rect_of(t.right_area),
                             NdTaaLiteAreaRect(w, h, s.lite_area_pct), w, h, &changed)
             : s.area.Pick(remember_pair, rect_of(t.left_area), rect_of(t.right_area), w, h, &changed);
  s.rect = rect;
  if (rect.Empty()) return refuse(kNdTaaRRect);

  // Per eye: the reset reason and the push constants (the earlier port RecordTaa).
  NdTaaTune tune;
  TaaSetDefaults(&tune);  // (s.near_m: set at the top of this hook from the same hint and cvar)
  if (lite || lite2) tune.max_age = std::min<int32_t>(tune.max_age, 2);  // RDR TaaMath maxGap{2} (frames now count refusals)
  const float ipd = eyes == 2 ? quest_xr::StereoIpd() : 0.0f;
  const uint64_t frame = s.frame;  // (advanced at the frame start: refused frames count as a gap, RDR maxGap)
  const bool sharpen = !lite && s.mode == kNdTaaSharp && tune.sharpen > 0.0f && !(s.debug & kNdTaaDebugRawHistory);
  const bool cleared = lite2 ? s.l2.cleared : lite ? s.lite_cleared : s.cleared;  // (new history images: reason mode)
  // LITE: the gather coordinate of the depth (RDR (p + 1) * rcp; the T1 port's depth-to-target mapping)
  const float depth_u = NdTaaLiteDepthUv(dw, x->width, depth_phys_w),
              depth_v = NdTaaLiteDepthUv(dh, x->height, depth_phys_h);
  NdTaaLitePush lite_push[2]{};
  uint32_t reasons[2] = {kNdTaaResetHist, kNdTaaResetHist};
  const uint32_t base_flags = (REXCVAR_GET(gta4_quest_taa_cur_scene) ? kNdTaaFlagCurScene : 0u) |
                              ((s.debug & kNdTaaDebugPure) ? kNdTaaFlagPure : 0u) |
                              ((s.debug & kNdTaaDebugRawHistory) ? kNdTaaFlagRawHistory : 0u) |
                              (sharpen ? kNdTaaFlagAlphaBlend : 0u);
  NdTaaResolvePush push[2]{};
  for (uint32_t e = 0; e < eyes; ++e) {
    double m[3][3], tr[3];
    NdTaaView& v = s.view[e];
    if (v.valid && !NdTaaViewReadable(v, s.slots)) v.valid = false;
    uint32_t reason = NdTaaResetReason(v, frame, cam, float(e) * ipd, frustum, tune, s.debug, m, tr);
    reason = NdTaaSourceReset(v, used, reason);  // (a history of another camera source is never reprojected)
    if (!reason && (changed || !cleared)) reason = kNdTaaResetMode;
    if (lite2) {  // the read slot must cover this eye's window (else it holds an older frame there)
      const uint32_t r2 = NdTaaLite2Reason(reason, s.l2.written[read],
                                           NdTaaEyeWindow(windowed, rect_of(e ? t.right_area : t.left_area), rect));
      if (r2 != reason) ++s.l2.cover_resets;
      reason = r2;
    }
    ++s.resets[e][reason];
    reasons[e] = reason;
    push[e] = NdTaaBuildPush(reason, frustum, v, m, tr, tune, x->width, x->height, dw, dh, base_flags, uint32_t(rect.x0),
                             uint32_t(rect.y0), s.near_m);
    // the full T1 only in this eye's own window; the rest of the union: the cheap scene copy (nd_taa_resolve.comp (f))
    // (LITE: the eye's window n area, the same cheap path in nd_taa_lite.comp)
    s.win[e] = NdTaaEyeWindow(windowed, rect_of(e ? t.right_area : t.left_area), rect);
    NdTaaSetWindow(&push[e], s.win[e]);
    if (lite || lite2)
      lite_push[e] = NdTaaBuildLitePush(push[e], s.lite_k, depth_u, depth_v, s.lite_cubic, s.lite_depth);
  }
  if (eyes == 1) s.view[1].valid = false;
  // LITE: the apply decision before the record (RDR: nothing to apply when every processed eye reset; debug bit 4 =
  // apply anyway) and its source (the apply image; debug bit 8 = the history itself). The resolve stores the apply image
  // only on frames that blit it (nd_taa_logic.h NdTaaLiteApplyOut): a reset frame costs no extra write.
  const bool lite_do_apply = lite && NdTaaLiteApply(reasons, eyes, s.debug);
  const bool lite_from_hist = NdTaaLiteApplyFromHistory(s.debug);
  if (lite && !NdTaaLiteApplyOut(lite_do_apply, s.debug))
    for (uint32_t e = 0; e < eyes; ++e) lite_push[e].flags &= ~kNdTaaLiteFlagApplyOut;
  // TAA DIRECT (nd_taa_direct.inc): the apply as one masked draw history -> target instead of the apply image + blit
  // (switch off: one cvar load per LITE frame, nothing else differs); every refusal keeps today's path for the frame.
  bool direct = false, direct_oracle = false, direct_ceiling = false;
  if (lite) {
    TaaDirectGpu& g = s.direct;
    const uint32_t on = g.prop >= 0 ? uint32_t(g.prop) : REXCVAR_GET(gta4_quest_taa_direct);
    if (on && !g.cvar_prev) g.trip.Arm();  // (switched on again: a tripped direct path gets another chance)
    g.cvar_prev = on;
    if (on) {
      ++g.frames;
      g.trip.hard_ns = uint64_t(std::clamp(REXCVAR_GET(gta4_quest_taa_direct_trip_ms), 20.0, 500.0) * 1e6);
#if REX_PLATFORM_ANDROID
      if (!g.hgate_read) {  // (the XR layer latches debug.gta4.xr_hgate at the device's creation: read once)
        char text[PROP_VALUE_MAX] = {};
        // (or latched from the VR menu's PAIR DELIVERY EARLY PAIR + GATE with the prop empty)
        g.hgate = (__system_property_get("debug.gta4.xr_hgate", text) > 0 && text[0]) || ::quest_xr::HostGateLatched();
        g.hgate_read = true;
      }
#endif
      NdTaaDirectIn in;
      in.cvar = on;
      in.lite = true;
      in.apply = lite_do_apply;
      in.debug = s.debug;
      in.tripped = g.trip.tripped;
      in.target_format = uint32_t(x->format);
      in.windowed = windowed;
      in.changed = changed;
      in.eyes = eyes;
      in.twin = eyes == 1 || right_hist_out != VK_NULL_HANDLE;
      // (follow-up) an N0 ceiling arm drops guarded scopes (a direct scope = no AA); xr_hgate cuts the tape at scope
      // ends; a pending one-shot post-fov hint (vrs_post_kind_: VrsPostHint set it, VrsPostBegun not yet run) would be
      // taken by the direct scope's begin - all decided HERE, before the apply image is dropped (a clean ceiling - t1
      // / p2only - arms its guards only around T1 / P2, never at TAA: the tape test below still sees an armed guard)
      in.nfg = quest_nfg::CeilDirty(nfg_ceiling_bits_) != 0 || nfg_tape_bits_ != 0;
      in.hgate = g.hgate;
      in.post_hint = vrs_post_kind_ != 0;
      // (the pipeline only when everything else holds: no Vulkan object while a cheaper refusal applies)
      NdTaaDirectIn probe = in;
      probe.pipe = true;
      if (!NdTaaDirectNeedsPipe(on))
        in.pipe = true;  // (the ceiling arm draws nothing)
      else if (NdTaaDirectDecide(probe) == kNdTaaDRNone)
        in.pipe = TaaDirectEnsure(g, s.device, native_pipeline_cache_) && g.sets[active_frame_slot_ & 1u];
      const uint32_t why = NdTaaDirectDecide(in);
      if (why < kNdTaaDRCount) ++g.refused[why];
      direct_ceiling = why == kNdTaaDRNone && on == kNdTaaDirectCeiling;
      direct = why == kNdTaaDRNone && !direct_ceiling;
      if (direct_ceiling) {  // the measurement arm: no apply image, no blit, no draw (the legacy "nothing to apply" path)
        ++g.ceiling;
        for (uint32_t e = 0; e < eyes; ++e) lite_push[e].flags &= ~kNdTaaLiteFlagApplyOut;
      }
      if (direct) {
        ++g.direct_total;
        direct_oracle = NdTaaDirectOracleFrame(g.direct_total, REXCVAR_GET(gta4_quest_taa_direct_oracle));
        if (direct_oracle) {  // (the last sample not read yet, or no readback buffer: this sample skipped)
          const VkDeviceSize part = (VkDeviceSize(rect.x1 - rect.x0) * VkDeviceSize(rect.y1 - rect.y0) * 4 + 255) &
                                    ~VkDeviceSize(255);
          if (g.oracle.pending || !TaaDirectOracleBuffer(g, part * 3 * eyes)) {
            direct_oracle = false;
            ++g.oracle_skips;
          } else {
            g.oracle.part = part;
          }
        }
        if (!NdTaaDirectStoreApply(NdTaaLiteApplyOut(lite_do_apply, s.debug), true, direct_oracle))
          for (uint32_t e = 0; e < eyes; ++e) lite_push[e].flags &= ~kNdTaaLiteFlagApplyOut;
      }
    }
  }

  // This frame becomes each processed eye's history (both paths end here after recording).
  bool direct_fov_skip = false;  // The direct scope took a post rate map and drew nothing (frame without AA)
  // a V6 scope of the real images drew nothing - the frame ends as refused[frag], not active
  bool frag_refused = false;
  bool l2fb_refused = false;  // TAA LITE2: its fallback scope drew nothing (refused[lite2_fb])
  bool l2_applied = false;    // TAA LITE2: E / the target got this frame's output (NdTaaLite2Applied)
  bool l2_keep = false;       // TAA LITE2: the frame commits nothing (NdTaaLite2End kNdTaaL2EndKeep): views + slots stay
  const auto finish = [&]() {
#if REX_PLATFORM_ANDROID
    if (quest_stereo::FlowActive())
      quest_stereo::NoteHostPass(command_buffer, lite2 ? "taa_lite2" : lite ? "taa_lite" : "taa");
#endif
    if (!l2_keep) [[likely]] {  // (taa-lite2c: a kept LITE2 frame leaves the last processed frame as the history)
      for (uint32_t e = 0; e < eyes; ++e) {
        NdTaaView& v = s.view[e];
        v.valid = true;
        v.frame = frame;
        v.cam = cam;
        v.baseline = float(e) * ipd;
        v.tan_h = frustum.tan_h;
        v.tan_v = frustum.tan_v;
        v.shear = frustum.shear;
        v.slot = out;
        v.src = used;
      }
      s.slots.Advance();
    }
    if (frag_refused) [[unlikely]] {
      ++s.refused[kNdTaaRFrag];
    } else if (l2fb_refused) [[unlikely]] {
      ++s.refused[kNdTaaRLite2Fb];
    } else {
      ++s.active;
      s.eyes += eyes;
    }
    // SHARPEN AUTO: applied only when TAA's output reached the target (a LITE frame with every eye reset blits nothing)
    const bool applied = lite2 ? l2_applied : NdTaaFrameApplied(lite, lite_do_apply);
    if (applied && !direct_fov_skip) s.working.Applied();
    else s.working.Idle();
    quest_xr::SetTaaOn(s.working.On());
    // f2e-fov-fix (quest/n1/n1_f2.inc N1F2NoteTaaWrite): the eyes of this frame's O-F2 sample whose E copy came before
    // TAA's write (f2efov vtaa[..,e_taa]); a counter only, nothing without gta4_quest_n1
    N1F2NoteTaaWrite(applied && !direct_fov_skip);
  };

  // ---- record ----
  const auto& dfn = s.device->functions();
  const VkDevice device = s.device->device();
  const uint32_t slot = active_frame_slot_ & 1u;
  const VkImageView scene_views[2] = {x->resource.view, right_scene};
  const VkImageView depth_views[2] = {depth_view, right_depth};
  const VkImageView display_views[2] = {s.display_view, right_display};
  const VkImageLayout scene_read = AppswRecReadLayout(x->layout, false);
  const auto barrier = [](VkImage image, VkImageAspectFlags aspect, uint32_t layers, VkImageLayout from,
                          VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.subresourceRange = ui::vulkan::util::InitializeSubresourceRange(aspect, 0, 1, 0, layers);
    return b;
  };
  // the depth's barrier (d810 or 822: its own aspect / range)
  const auto depth_barrier = [&](VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
    VkImageMemoryBarrier b = barrier(depth_image, depth_aspect, 1, from, to, src, dst);
    b.subresourceRange = depth_range;
    return b;
  };
  if (lite2) {
    // ---- TAA LITE2 (nd_taa_lite2_logic.h): RDR1's LITE math as ONE fragment pass per
    // eye. DIRECT form (T4 was staged into P): P -> E over the windows' union / the whole eye (LITE inside win[e], a
    // bit-exact passthrough elsewhere), as FULL's fused 259 path. FALLBACK form: the target -> the apply eye image over
    // the LITE rectangle, then a blit into the target (as FULL V6's display + blit). Both write the 2-layer history.
    TaaLite2Gpu& g = s.l2;
    bool direct2 = false;
    NdTaaRect pass = rect;  // (the fallback: the LITE rectangle; the direct form: its render area)
    if (ef.staged) {
      const NdTaaRect darea = NdTaaLite2DirectArea(windowed, rect_of(t.left_area), rect_of(t.right_area), w, h);
      bool crop_match = false;
#if REX_PLATFORM_ANDROID
      if (ef.crop.recorded) {  // (FULL's fused checks, with LITE2's area)
        // Both paths require the recorded views, serial, areas and unchanged tail.
        // Under CXFULL the second CxFullEyePermit and the F2 proof below
        // must additionally succeed before NdTaaL2DirectWhy permits a draw.
        const bool cx_crop = s.fv.hgate && ef.cx_prof && ef.cx_window_allowed &&
                             ef.cx_ticket && ef.cx_cb == command_buffer && !ef.crop.trim;
        crop_match = (cx_crop || (ef.crop_probe && N1TaaDirectOk() && !s.fv.hgate)) && n1_frame_.t4_drawn &&
                     uint32_t(n1_frame_.tail) == ef.crop_tail && n1_frame_.tail_redirects == 1 && !n1_frame_.sample &&
                     scene_views[0] == ef.crop.e[0] && scene_views[1] == ef.crop.e[1] && ef.view[0] == ef.crop.p[0] &&
                     ef.view[1] == ef.crop.p[1] && cxwin::Matches(ef.crop, command_buffer, ef.dest, ef.scene, t, darea);
        if (!crop_match) ++ef.crop_miss;
      }
#endif
      NdTaaL2DirectIn din;
      din.frag_off = g.frag_off;
      din.guard = g.guard.Blocked();
      din.ctrl = ef.request == 2;
      din.debug = s.debug != 0;
      // (Q3S LITE2-CX) the latch + this frame's T4 hook took the CX gate: FULL's own second check, term for term (its
      // n1 rule: S0 + TAIL, or CXF2 verified for this command buffer; then the staged ticket), else the players' rule
      // din.hgate = fv.hgate (taa-lite2)
      bool cx_checked = false;
      if (s.fv.hgate && ef.cx_prof) {
        const bool cx_n1 = n1_bits_ == 3 ||
                           (n1_bits_ == 7 && ef.cxf2_cb == command_buffer && ef.cxf2_verified && ef.staged &&
                            ef.request == 1 && ef.dest == n1_frame_.eye && n1_frame_.t4_drawn && !n1_frame_.sample &&
                            n1_frame_.tail_redirects == 1 && ef.width == 1440 && ef.height == 1488);
        const bool cx_safe = CxFullEyePermit(
            ef, s.fv, command_buffer, true,
            cx_n1 && n1_frame_.t4_drawn && !n1_frame_.sample && n1_frame_.tail_redirects == 1 &&
                uint32_t(n1_frame_.tail) == ef.cx_tail && ef.width == 1440 && ef.height == 1488,
            true);
        cx_checked = cx_safe && cx_n1;
      }
      din.hgate = NdTaaLite2DirectHgate(s.fv.hgate, ef.cx_prof, cx_checked);
      din.nfg = quest_nfg::CeilDirty(nfg_ceiling_bits_) != 0 || nfg_tape_bits_ != 0;
      din.post_hint = vrs_post_kind_ != 0;
      din.eyes2 = eyes == 2;
      din.target_ok = x->resource.image == ef.dest && x->format == VK_FORMAT_R8G8B8A8_UNORM &&
                      x->layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && x->width == ef.width &&
                      x->height == ef.height;
      din.area_ok = NdTaaLite2AreaOk(windowed, ef.crop.recorded, crop_match, darea, w, h);
      din.pipe_ok = g.ok && g.pipe[0] != VK_NULL_HANDLE;
      const uint32_t why = NdTaaL2DirectWhy(din);
      ++g.why[why];
      if (din.ctrl) ++ef.ctrl;
      if (why == kNdTaaL2DRNone) {
        direct2 = true;
        if (s.fv.hgate) g.cx_park.Note(true);  // (Q3S LITE2-CX: the ticket's second check = a witness)
        pass = darea;
        if (n1_frame_.f2_taa_p) ++ef.f2_direct;  // (F2C: an F2 frame resolved from P, band in P)
      } else {
        ++ef.rejected;
        TaaEyeRecover(s.device, ef, command_buffer);  // (E = T4's output again: the fallback reads it)
      }
    } else {
      ++g.unstaged;
    }
    // (Q3S LITE2-CX) the fallback form's scope under the latched xr_hgate: only on a CXFULL witness taken here.
    // Without one NOTHING is recorded: the frame is the generic refusal (refuse(): RDR skip()) - E keeps T4's output
    // (a frame without AA), the history, its slot and both eyes' views stay as the last processed frame left them, so
    // the next frame reprojects that frame (age 2 = LITE's maxGap) instead of starting from weight 0 (a reset would
    // show as a flash of aliasing for ~3 frames, this is 1 frame).
    if (!direct2 && s.fv.hgate) {
      uint32_t cx_why = 0;
      const bool witness = NdTaaLite2ScopeOk(true, CxFullScopeNow(s.fv, command_buffer, &cx_why));
      ++(witness ? g.cx_fb_ok : g.cx_fb_deny);
      if (g.cx_park.Note(witness))
        NdLog(fmt::format("taa-lite2: {} frames in a row without a CXFULL witness (last reason r{}): TAA LITE2 parked - "
                          "LITE (mode 3, the compute pass) runs until the witness is back for {} frames (parks {})",
                          kNdTaaLite2CxPark, cx_why, kNdTaaLite2CxUnpark, g.cx_park.parks));
      if (!witness) {
        if (cx_why < g.cx_fb_why.size()) ++g.cx_fb_why[cx_why];
        refuse(kNdTaaRLite2Fb);
        return;
      }
    }
    const bool half = s.lite_fp16 && g.pipe[1] != VK_NULL_HANDLE;  // (as LITE: fp16 when built; the same history)
    g.half_used = half;
    const VkPipeline l2pipe = half ? g.pipe[1] : g.pipe[0];
    NdTaaLite2Push p2[2]{};
    for (uint32_t e = 0; e < eyes; ++e) {
      p2[e] = NdTaaBuildLite2Push(lite_push[e]);
      TaaLite2WriteSet(g, g.sets[slot][e], s.sampler_nearest, s.sampler, depth_views[e], depth_read,
                       direct2 ? ef.view[e] : scene_views[e], scene_read, g.hist_view[read][e]);
    }
    const VkImageSubresourceRange all2 = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2);
    if (!g.cleared) {  // new history images (non-eye, both layers): weight 0 everywhere, SHADER_READ_ONLY
      std::array<VkImageMemoryBarrier, 2> b{};
      for (uint32_t i = 0; i < 2; ++i)
        b[i] = barrier(g.hist[i], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_UNDEFINED,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                               nullptr, 0, nullptr, 2, b.data());
      const VkClearColorValue zero{};
      for (uint32_t i = 0; i < 2; ++i)
        dfn.vkCmdClearColorImage(command_buffer, g.hist[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &all2);
      for (auto& x2 : b) {
        x2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        x2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        x2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        x2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      }
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                               0, nullptr, 0, nullptr, 2, b.data());
      g.cleared = true;
      g.written[0] = g.written[1] = NdTaaRect{0, 0, int32_t(x->width), int32_t(x->height)};  // (weight 0: safe to read)
    }
    const bool fresh = !cleared;  // (the guard: the sample of a frame that creates the history is exempt)
    // Before, in TWO barriers (the stereo layer's order, as FULL): (1) the eye images - the scene (P / the target) ->
    // sampled, the depth -> read-only, location 1 (E / the apply image) -> its attachment layout; their twins queued;
    // (2) the non-eye history slot written this frame -> COLOR_ATTACHMENT with a memory barrier: shared, so the right
    // eye's queue (its replay and (1)'s twins) is flushed BEFORE anything is bound.
    const NativeImageLayoutSynchronization xs = ImageLayoutSynchronization(x->layout, VK_IMAGE_ASPECT_COLOR_BIT);
    const NativeImageLayoutSynchronization ds = ImageLayoutSynchronization(depth_from, depth_aspect);
    constexpr VkAccessFlags kAttach = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    constexpr VkImageLayout kCa = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    constexpr VkPipelineStageFlags kFrag =
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    {
      const std::array<VkImageMemoryBarrier, 3> eye_before{
          barrier(direct2 ? ef.scene : x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, x->layout, scene_read,
                  xs.access, VK_ACCESS_SHADER_READ_BIT),
          depth_barrier(depth_from, depth_read, ds.access, VK_ACCESS_SHADER_READ_BIT),
          direct2 ? barrier(ef.dest, VK_IMAGE_ASPECT_COLOR_BIT, 1, x->layout, kCa, xs.access, kAttach)
                  : barrier(g.apply, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED, kCa, 0, kAttach)};
      dfn.vkCmdPipelineBarrier(command_buffer,
                               xs.stages | ds.stages | kFrag | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               kFrag, 0, 0, nullptr, 0, nullptr, uint32_t(eye_before.size()), eye_before.data());
      const VkImageMemoryBarrier hist_before =
          barrier(g.hist[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kCa,
                  VK_ACCESS_SHADER_READ_BIT, kAttach);
      VkMemoryBarrier mem{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      mem.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      mem.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | kAttach;
      const uint64_t flush_t0 = NdNowNs();
      dfn.vkCmdPipelineBarrier(command_buffer, kFrag | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, kFrag, 0, 1, &mem, 0,
                               nullptr, 1, &hist_before);
      const uint64_t flush_ns = NdNowNs() - flush_t0;
      s.flush_ns += flush_ns;
      s.flush_max_ns = std::max(s.flush_max_ns, flush_ns);
    }
    // (from here to the last draw nothing is queued for the right eye: each eye's scope is drawn explicitly)
    dfn.vkCmdResetQueryPool(command_buffer, s.qp, slot * 2, 2);
    dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2);
    const VkImageView loc1[2] = {direct2 ? scene_views[0] : g.apply_view, direct2 ? scene_views[1] : right_apply};
    bool drew = true;
    for (uint32_t e = 0; e < eyes && drew; ++e)
      drew = TaaLite2Draw(g, command_buffer, l2pipe, g.sets[slot][e], g.hist_view[out][e], kCa, loc1[e], kCa, pass,
                          x->width, x->height, p2[e]);
    // the next title draw binds everything again (as FULL V6 / after their own pipelines)
    native_draw_state_cache_.Reset();
    ubo_bound_layout_ = VK_NULL_HANDLE;
    {  // the new history -> read (the next frame's fragment stage); non-eye: nothing queued for the right eye
      const VkImageMemoryBarrier mid = barrier(g.hist[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, kCa,
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                               nullptr, 0, nullptr, 1, &mid);
    }
    const VkAccessFlags target_access = xs.access | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    const VkPipelineStageFlags target_stages = xs.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    bool fb_apply = false;
    if (direct2) {
      // after: the depth back; P -> COLOR_ATTACHMENT (N1's T4 pair); E -> its tracked layout (the HUD draws on it)
      const std::array<VkImageMemoryBarrier, 3> after{
          depth_barrier(depth_read, depth_from, VK_ACCESS_SHADER_READ_BIT, ds.access),
          barrier(ef.scene, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read, x->layout, VK_ACCESS_SHADER_READ_BIT, target_access),
          barrier(ef.dest, VK_IMAGE_ASPECT_COLOR_BIT, 1, kCa, x->layout, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  target_access)};
      dfn.vkCmdPipelineBarrier(command_buffer, kFrag, ds.stages | target_stages, 0, 0, nullptr, 0, nullptr,
                               uint32_t(after.size()), after.data());
      if (drew) {
        ef.staged = false;
        ++ef.direct;
        ++ef.direct_l2;
        if (ef.crop.recorded) ++ef.crop_direct;
        // (Q3S LITE2-CX: FULL's CXF2 / CXFULL notes after its direct resolve - the F2 side counts cxDirect by them)
        ef.cxf2_hit = n1_bits_ == 7 && ef.cxf2_verified && ef.cxf2_cb == command_buffer;
        if (ef.cx_ticket) ++ef.cx_real[cxfull_v1::Pair(ef.cx_ticket)];
      } else {
        TaaEyeRecover(s.device, ef, command_buffer);  // (E = T4's output: a frame without AA, never a broken one)
      }
    } else {
      // after: the depth back; the target -> the blit's destination (or straight back: nothing to apply / nothing drawn);
      // the apply image -> the blit's source (the next frame discards it: UNDEFINED -> attachment)
      fb_apply = drew && NdTaaLiteApply(reasons, eyes, s.debug);
      const std::array<VkImageMemoryBarrier, 3> after{
          depth_barrier(depth_read, depth_from, VK_ACCESS_SHADER_READ_BIT, ds.access),
          fb_apply ? barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT)
                   : barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read, x->layout,
                             VK_ACCESS_SHADER_READ_BIT, target_access),
          barrier(g.apply, VK_IMAGE_ASPECT_COLOR_BIT, 1, kCa, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT)};
      dfn.vkCmdPipelineBarrier(command_buffer, kFrag, ds.stages | target_stages, 0, 0, nullptr, 0, nullptr,
                               uint32_t(after.size()), after.data());
      if (fb_apply) {
        // the apply image (rgb = the history's, a = the scene's alpha; the passthrough = the scene's texel) -> the target
        // over the LITE rectangle (1:1, NEAREST; the stereo layer repeats it twin -> twin)
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstSubresource = blit.srcSubresource;
        blit.srcOffsets[0] = blit.dstOffsets[0] = {rect.x0, rect.y0, 0};
        blit.srcOffsets[1] = blit.dstOffsets[1] = {rect.x1, rect.y1, 1};
        dfn.vkCmdBlitImage(command_buffer, g.apply, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, x->resource.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
        const VkImageMemoryBarrier back =
            barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, x->layout,
                    VK_ACCESS_TRANSFER_WRITE_BIT, target_access);
        dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, target_stages, 0, 0, nullptr, 0,
                                 nullptr, 1, &back);
      }
    }
    dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
    s.ts_ready[slot] = 1;
    s.ts_family[slot] = 3;
    s.ts_exempt[slot] = 0;
    s.ts_oracle[slot] = 0;
    g.ts_kind[slot] =
        direct2 && drew
            ? uint8_t(1u + (g.guard.RecordFrame(frame, NdNowNs(), fresh) ? kNdTaaFgSampleExempt : kNdTaaFgSampleCounted))
            : uint8_t(0);
    g.written[out] = drew ? pass : NdTaaRect{};
    if (drew) {
      if (direct2) ++g.direct;
      else ++g.fallback;
      if (!direct2) ++(fb_apply ? g.fb_apply : g.fb_noapply);
      l2_applied = NdTaaLite2Applied(direct2, fb_apply);
      return finish();
    }
    // A scope that drew nothing (a post rate map / an eye scope: must never happen - the decision refused post hints):
    // no output reached the target (the direct form recovered E = T4's output); the history slot is incomplete.
    direct_fov_skip = true;
    if (direct2) {
      ++g.direct_failed;
      frag_refused = true;  // refused[frag]
      if (!g.frag_off) {
        g.frag_off = true;
        NdLog("taa-lite2: a direct scope drew nothing (a post rate map or an eye scope): the direct form OFF for this "
              "launch (the fallback form runs)");
      }
    } else {
      ++g.fb_failed;
      l2fb_refused = true;  // refused[lite2_fb] (never the old LITE pass)
    }
    // taa-lite2c (nd_taa_lite2_logic.h NdTaaLite2End): the fallback's failure keeps the history - no view update, no
    // slot Advance (written[out] is empty above), the next frame reprojects the last processed frame (age 2 = maxGap);
    // the direct form's failure and a history-creating frame still invalidate both eyes (as before)
    const uint32_t l2_end = NdTaaLite2End(drew, direct2, fresh);
    l2_keep = l2_end == kNdTaaL2EndKeep;
    finish();
    if (l2_end == kNdTaaL2EndInvalidate)
      for (uint32_t e = 0; e < eyes; ++e) s.view[e].valid = false;
    return;
  }
  if (lite) {
    // ---- TAA LITE (RDR1 taa_lite.frag; nd_taa_logic.h "TAA LITE"): every image here is an eye image ----
    const VkImageView hist_read[2] = {s.lite_view[read], right_hist_read};
    const VkImageView hist_out[2] = {s.lite_view[out], right_hist_out};
    const VkImageView apply_out[2] = {s.lite_apply_view, right_apply};
    // lite_stats this frame (every gta4_quest_taa_lite_stats-th processed frame, default 8; 0 never). A slot still
    // marked pending here was never
    // read (its completion did not reach TaaOnSlotCompleted; the slot itself has completed - frame slots are reused only
    // after CompleteNativeFrameSlot): its words are dropped (zeroed, counted stale), never added to a later sample.
    if (s.stats_pending[slot]) {
      std::memset(s.stats_buf.mapping + size_t(slot) * 2 * s.stats_stride, 0, size_t(s.stats_stride) * 2);
      if (!s.stats_coherent) {
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        range.memory = s.stats_buf.memory;
        range.size = VK_WHOLE_SIZE;
        dfn.vkFlushMappedMemoryRanges(device, 1, &range);
      }
      s.stats_pending[slot] = 0;
      ++s.stats_stale;
    }
    const bool stats = NdTaaLiteStatsFrame(frame, REXCVAR_GET(gta4_quest_taa_lite_stats));
    for (uint32_t e = 0; e < eyes; ++e) {
      const VkDescriptorImageInfo images[5] = {
          {s.sampler_nearest, depth_views[e], depth_read},
          {s.sampler_nearest, scene_views[e], scene_read},
          {s.sampler, hist_read[e], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
          {VK_NULL_HANDLE, hist_out[e], VK_IMAGE_LAYOUT_GENERAL},
          {VK_NULL_HANDLE, apply_out[e], VK_IMAGE_LAYOUT_GENERAL}};
      const VkDescriptorBufferInfo words{s.stats_buf.buffer, VkDeviceSize(slot * 2 + e) * s.stats_stride,
                                         VkDeviceSize(kNdTaaStWords) * 4};
      std::array<VkWriteDescriptorSet, 6> writes{};
      for (uint32_t i = 0; i < 6; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = s.sets[slot][e][2];
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = i < 3   ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                   : i < 5 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                           : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (i < 5)
          writes[i].pImageInfo = &images[i];
        else
          writes[i].pBufferInfo = &words;
      }
      dfn.vkUpdateDescriptorSets(device, 6, writes.data(), 0, nullptr);
      if (stats) lite_push[e].flags |= kNdTaaLiteFlagStats;
    }
    s.stats_pending[slot] = stats ? uint8_t((1u << eyes) - 1u) : uint8_t(0);
    s.stats_family[slot] = 2;  // (these words are LITE's; FULL sets 1 on its counters frames)
    const VkImage hist_image = s.lite_hist[out];
    const VkImageSubresourceRange one = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
    if (!s.lite_cleared) {  // new history images (the stereo layer clears the twins too): weight 0, SHADER_READ_ONLY
      std::array<VkImageMemoryBarrier, 2> b{};
      for (uint32_t i = 0; i < 2; ++i)
        b[i] = barrier(s.lite_hist[i], VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                               nullptr, 0, nullptr, 2, b.data());
      const VkClearColorValue zero{};
      for (uint32_t i = 0; i < 2; ++i)
        dfn.vkCmdClearColorImage(command_buffer, s.lite_hist[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &one);
      for (auto& x2 : b) {
        x2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        x2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        x2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        x2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      }
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                               0, nullptr, 0, nullptr, 2, b.data());
      s.lite_cleared = true;
    }
    // Before: (1) the eye images - the target -> sampled, the depth -> depth read-only, the history slot written this
    // frame -> GENERAL (its texels outside the rectangle are never read: the 2 px inset), the apply image -> GENERAL
    // (discarded: only the rectangle is written and blitted; as the T1 display) - queue their twin barriers;
    // (2) a GLOBAL memory barrier: "shared" for the stereo layer, which flushes the right eye's queue there (its
    // composite replay and (1)'s twins) BEFORE anything is bound (T1: its non-eye history barrier does it).
    const NativeImageLayoutSynchronization xs = ImageLayoutSynchronization(x->layout, VK_IMAGE_ASPECT_COLOR_BIT);
    const NativeImageLayoutSynchronization ds = ImageLayoutSynchronization(depth_from, depth_aspect);
    {
      const std::array<VkImageMemoryBarrier, 4> eye_before{
          barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, x->layout, scene_read, xs.access,
                  VK_ACCESS_SHADER_READ_BIT),
          depth_barrier(depth_from, depth_read, ds.access, VK_ACCESS_SHADER_READ_BIT),
          barrier(hist_image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
                  VK_ACCESS_SHADER_WRITE_BIT),
          barrier(s.lite_apply, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                  VK_ACCESS_SHADER_WRITE_BIT)};
      dfn.vkCmdPipelineBarrier(command_buffer,
                               xs.stages | ds.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                   VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                               uint32_t(eye_before.size()), eye_before.data());
      const VkMemoryBarrier shared{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, 0, 0};
      const uint64_t flush_t0 = NdNowNs();
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &shared, 0, nullptr, 0, nullptr);
      const uint64_t flush_ns = NdNowNs() - flush_t0;
      s.flush_ns += flush_ns;
      s.flush_max_ns = std::max(s.flush_max_ns, flush_ns);
    }
    // (from here to the last dispatch nothing is queued for the right eye: binds stay valid, WDispatch does not flush)
    dfn.vkCmdResetQueryPool(command_buffer, s.qp, slot * 2, 2);
    dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2);
    const uint32_t rw = uint32_t(rect.x1 - rect.x0), rh = uint32_t(rect.y1 - rect.y0);
    const bool half = s.lite_fp16 && s.pipe[3];  // (RDR: the fp16 pipeline when built, else fp32; same history)
    s.lite_half_used = half;
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, half ? s.pipe[3] : s.pipe[2]);
    for (uint32_t e = 0; e < eyes; ++e) {
      dfn.vkCmdPushConstants(command_buffer, s.layout[2], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(NdTaaLitePush),
                             &lite_push[e]);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout[2], 0, 1, &s.sets[slot][e][2],
                                  0, nullptr);
      dfn.vkCmdDispatch(command_buffer, (rw + 15) / 16, (rh + 7) / 8, 1);
    }
    // After: the depth back; the target and the apply source (the apply image; debug bit 8: the history) to the blit, the
    // history (when it is not the source) to sampled; or everything straight back when nothing is applied: every
    // processed eye reset = b 0 everywhere = the eye itself, RDR's rule; debug bit 4 applies anyway.
    const bool apply = lite_do_apply && !direct_ceiling;  // (ceiling arm: the "nothing to apply" barriers)
    const bool from_hist = apply && lite_from_hist;
    if (!apply) ++s.lite_noapply;
    if (from_hist) ++s.lite_blit_hist;
    const VkImage apply_src = from_hist ? hist_image : s.lite_apply;
    const VkAccessFlags target_access = xs.access | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    const VkPipelineStageFlags target_stages = xs.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if (direct) {
      // TAA DIRECT (nd_taa_direct.inc): the depth back; the target -> COLOR_ATTACHMENT (the direct scope loads it); the
      // history slot written this frame -> sampled (the draw's texelFetch); O-TD frames: the apply image (stored as the
      // reference) -> TRANSFER_SRC. Then the scope, the target back (O-TD: through TRANSFER_SRC and the readback).
      TaaDirectGpu& g = s.direct;
      std::array<VkImageMemoryBarrier, 4> after{
          depth_barrier(depth_read, depth_from, VK_ACCESS_SHADER_READ_BIT, ds.access),
          barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
          barrier(hist_image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_GENERAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
          barrier(s.lite_apply, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_GENERAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT)};
      VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               ds.stages | target_stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                   (stats ? VK_PIPELINE_STAGE_HOST_BIT : 0u),
                               0, stats ? 1u : 0u, &host, 0, nullptr, direct_oracle ? 4u : 3u, after.data());
      const bool drawn = TaaDirectDraw(g, command_buffer, slot, s.sampler_nearest, s.lite_view[out],
                                       x->resource.view, x->width, x->height, rect);
      // the next title draw binds everything again (as the car blob / N5 quads after their own pipelines)
      native_draw_state_cache_.Reset();
      ubo_bound_layout_ = VK_NULL_HANDLE;
      if (drawn) {
        ++g.direct;
        // the trip's sample of this slot: 2 = exempt from the slow rule (warm-up after the switch-on / a gap)
        g.ts_direct[slot] = g.trip.RecordFrame(frame, NdNowNs()) ? 2 : 1;
      } else {
        // A post rate map although no hint was pending (the pending hint is refused as refused[fov] in the decision,
        // with today's apply in the same frame): must never happen. Nothing drawn (a frame without AA: the apply image
        // was not stored), the direct path off from here on (an unknown source of rate maps).
        ++g.fov_late;
        direct_fov_skip = true;  // SHARPEN AUTO: this frame did not get TAA's output
        if (!g.trip.tripped) {
          g.trip.tripped = g.trip.hard = true;
          ++g.trip.trips;
          NdLog("taa-direct: the scope took a post rate map with no hint pending (fov_late) - direct path OFF until it "
                "is switched 0 -> 1");
        }
      }
      if (direct_oracle && drawn) {
        // O-TD: target, apply image, history -> TRANSFER_SRC; a GLOBAL barrier (shared: the stereo layer flushes the
        // right eye's queue - the direct scope's replay and the twins' barriers - before the twin copies)
        const std::array<VkImageMemoryBarrier, 2> to_src{
            barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT),
            barrier(hist_image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT)};
        dfn.vkCmdPipelineBarrier(command_buffer,
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, to_src.data());
        const VkMemoryBarrier shared{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, 0, 0};
        dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1,
                                 &shared, 0, nullptr, 0, nullptr);
        const VkImage images[3] = {x->resource.image, s.lite_apply, hist_image};
        TaaDirectOracleCopy(g, command_buffer, images, eyes, rect, slot, frame);
        const std::array<VkImageMemoryBarrier, 2> back{
            barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, x->layout,
                    VK_ACCESS_TRANSFER_READ_BIT, target_access),
            barrier(hist_image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT)};
        dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, target_stages, 0, 0, nullptr, 0,
                                 nullptr, 2, back.data());
      } else {
        if (direct_oracle) ++g.oracle_skips;
        const VkImageMemoryBarrier back =
            barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    x->layout, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, target_access);
        dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, target_stages, 0, 0,
                                 nullptr, 0, nullptr, 1, &back);
      }
      dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
      s.ts_ready[slot] = 1;
      s.ts_family[slot] = 2;
      return finish();
    }
    {
      std::array<VkImageMemoryBarrier, 4> after{
          depth_barrier(depth_read, depth_from, VK_ACCESS_SHADER_READ_BIT, ds.access),
          apply ? barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT)
                : barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read, x->layout,
                          VK_ACCESS_SHADER_READ_BIT, target_access),
          from_hist ? barrier(hist_image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_GENERAL,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
                              VK_ACCESS_TRANSFER_READ_BIT)
                    : barrier(hist_image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_GENERAL,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
                              VK_ACCESS_SHADER_READ_BIT),
          // (the apply image -> blit source; when it is not blitted it stays GENERAL: the next frame discards it)
          barrier(s.lite_apply, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_GENERAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT)};
      const uint32_t n_after = apply && !from_hist ? 4u : 3u;
      // lite_stats frames: the shader's atomics -> the host read at TaaOnSlotCompleted (a fence alone makes device writes
      // available, not host-visible: dstStage HOST / HOST_READ, as nd_af_refl.inc). A global memory barrier is
      // "shared" for the stereo layer, which flushes the right eye's queue first - empty here (nothing was queued since
      // the flush before the binds), so this costs no extra flush.
      VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               ds.stages | target_stages | (stats ? VK_PIPELINE_STAGE_HOST_BIT : 0u), 0, stats ? 1u : 0u,
                               &host, 0, nullptr, n_after, after.data());
    }
    if (apply) {
      // Pass A (RDR: a plain copy of the area into the eye, taa_apply.frag kLite): the apply image (rgb = the history's,
      // a = the scene's alpha; debug bit 8: the history itself, a = weight / 16) -> the composite target over the
      // rectangle (1:1, NEAREST: UNORM8 -> RGBA16F, exact codes; the stereo layer repeats it twin -> twin).
      VkImageBlit blit{};
      blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      blit.dstSubresource = blit.srcSubresource;
      blit.srcOffsets[0] = blit.dstOffsets[0] = {rect.x0, rect.y0, 0};
      blit.srcOffsets[1] = blit.dstOffsets[1] = {rect.x1, rect.y1, 1};
      dfn.vkCmdBlitImage(command_buffer, apply_src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, x->resource.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
      // back: the target; the history only when it was the source (the apply image stays TRANSFER_SRC: the next frame
      // discards it, its UNDEFINED -> GENERAL barrier waits for this blit through the TRANSFER source stage)
      const std::array<VkImageMemoryBarrier, 2> back{
          barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, x->layout,
                  VK_ACCESS_TRANSFER_WRITE_BIT, target_access),
          barrier(hist_image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT)};
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, target_stages, 0, 0, nullptr, 0, nullptr,
                               from_hist ? 2u : 1u, back.data());
    }
    dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
    s.ts_ready[slot] = 1;
    s.ts_family[slot] = 2;
    return finish();
  }
  // ---- FULL (T1) ----
  // (nd_taa_logic.h "FULL counters and cost-ceiling arms"): the diag module this frame - the counters every
  // gta4_quest_taa_full_stats-th processed FULL frame, the CEILING arms (gta4_quest_taa_full_ceil) on every frame. Any
  // refusal (no stats buffer, the module / variant not created) runs today's module, blit included (fail closed).
  bool full_stats = NdTaaLiteStatsFrame(frame, s.full_stats_every);
  uint32_t variant = NdTaaFullDiagVariant(full_stats, s.full_ceil);
  if (variant && !(s.stats_buf.buffer && s.stats_buf.mapping && TaaFullDiagEnsure(s.fdiag, s.device, variant))) {
    ++s.full_diag_refused;
    variant = 0;
    full_stats = false;
  }
  // The DIRECT arm (ceiling bit 8) needs its scratch at the eye size; refused -> today's path (blit included),
  // counted full_direct[refused=.. why]
  if (NdTaaFullDiagDirect(variant)) {
    const uint32_t why = TaaFullDiagDirectEnsure(s.fdiag, s.width, s.height);
    if (why != kNdTaaDirectOk) {
      ++s.direct_refused;
      ++s.direct_why[why < kNdTaaDirectWhys ? why : kNdTaaDirectNoImage];
      ++s.full_diag_refused;
      variant = 0;
      full_stats = false;
    } else {
      ++s.direct_frames;
    }
  }
  const bool direct_arm = NdTaaFullDiagDirect(variant);
  if (variant) {
    ++s.full_diag_frames;
    if (NdTaaFullDiagCeil(variant)) ++s.full_ceil_frames;  // (a ceiling arm or the control)
  }
  const bool skip_blit = NdTaaFullSkipBlit(variant);
  // Exact FULL variants + O-FULL (nd_taa_full_v.inc; nd_taa_full_v_logic.h NdTaaFullVPlanFrame): the pipeline the real
  // dispatch runs (a variant, or today's module) and whether the oracle runs this frame (then the real images get
  // today's module and the variant fills the shadow set). Every refusal runs today's module (fail closed).
  TaaFullVGpu& fv = s.fv;
  ++fv.frames;
  // .A: the S8 probe's record (nd_taa_full_v_logic.h "the S8 probe"; once per launch, on FULL frames while 512 is asked
  // and its other inputs hold). Recorded BEFORE the pass's T0 timestamp: outside TAA's GPU timer. Every image is a
  // non-eye image (not the eye size): nothing is mirrored for the right eye; its barriers are shared (the stereo layer
  // flushes the right eye's queue, as TAA's own shared barrier does). Read at TaaOnSlotCompleted.
  //   phase 1: (a) the 256 x 256 RGBA16F table of every half pattern blitted NEAREST at 4 offsets into a 516 x 516
  //            RGBA8 image with the target's usage; (b) the probe values imageStored into a 512 x 512 RGBA16F image;
  //            (c) that image blitted into a 512 x 512 RGBA8 image with the target's usage; all three read back;
  //   phase 2: the S8 conversion (the phase-1 rule) into an RGBA8 storage image, copied raw into one target-usage image
  //            and blitted same-format into another; both read back.
  const auto TaaS8ProbeRecord = [&](VkCommandBuffer cb, uint32_t pslot) {
    constexpr VkDeviceSize kValuesBytes = VkDeviceSize(kNdTaaS8ProbeN) * 4;
    constexpr VkDeviceSize kTableBytes = VkDeviceSize(kNdTaaS8TableW) * kNdTaaS8TableH * 8;
    constexpr VkDeviceSize kTileBytes = VkDeviceSize(kNdTaaS8TileW) * kNdTaaS8TileH * 4;
    constexpr VkDeviceSize kStoreBytes = VkDeviceSize(kNdTaaS8ProbeW) * kNdTaaS8ProbeH * 8;
    constexpr VkDeviceSize kCodesBytes = VkDeviceSize(kNdTaaS8ProbeW) * kNdTaaS8ProbeH * 4;
    const auto refuse_probe = [&](const char* why) {
      fv.s8_state = kNdTaaS8RuleNone;
      fv.probe_phase = 4;
      fv.probe_note = why;
      NdLog(fmt::format("taa-s8-probe REFUSED: {} (S8 refused s8_rule for this launch; the mask without 512 runs)", why));
    };
    if (fv.probe_phase == 0) {
      // the buffers: the values + the table patterns (upload), the readbacks, the table of codes (binding 7)
      if (!s.s8_bufs_failed && !s.s8_up.buffer) {
        const bool ok = CreateNativeUploadBuffer(kValuesBytes + kTableBytes, s.s8_up) && s.s8_up.mapping &&
                        CreateNativeUploadBuffer(kTileBytes + kStoreBytes + kCodesBytes, s.s8_rd, true) &&
                        s.s8_rd.mapping && CreateNativeUploadBuffer(kNdTaaS8LutBytes, s.s8_lut) && s.s8_lut.mapping;
        if (!ok) {
          for (NativeUploadBuffer* b : {&s.s8_up, &s.s8_rd, &s.s8_lut})
            if (b->buffer || b->memory) DestroyNativeUploadBuffer(*b);
          s.s8_bufs_failed = true;
        } else {
          uint32_t* values = reinterpret_cast<uint32_t*>(s.s8_up.mapping);
          for (uint32_t i = 0; i < kNdTaaS8ProbeN; ++i) values[i] = NdTaaS8ProbeValue(i);
          uint16_t* table = reinterpret_cast<uint16_t*>(s.s8_up.mapping + kValuesBytes);
          for (uint32_t t = 0; t < kNdTaaS8TableW * kNdTaaS8TableH; ++t)
            for (uint32_t c = 0; c < 4; ++c) table[t * 4 + c] = uint16_t(NdTaaS8TablePattern(t, c));
          std::memset(s.s8_lut.mapping, 0, size_t(kNdTaaS8LutBytes));
          s.s8_rd_coherent = (s.device->memory_types().host_coherent & (1u << s.s8_rd.memory_type)) != 0;
          for (NativeUploadBuffer* b : {&s.s8_up, &s.s8_lut}) {
            if (s.device->memory_types().host_coherent & (1u << b->memory_type)) continue;
            VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
            range.memory = b->memory;
            range.size = VK_WHOLE_SIZE;
            dfn.vkFlushMappedMemoryRanges(device, 1, &range);
          }
        }
      }
      if (s.s8_bufs_failed) return refuse_probe("buffers");
      if (!TaaFullS8ProbeImages(fv)) return refuse_probe("images");
      if (!TaaFullS8ProbePipeline(fv, 0)) return refuse_probe("pipeline");
    } else if (!TaaFullS8ProbePipeline(fv, 1)) {
      return refuse_probe("pipeline");
    }
    const VkImageSubresourceLayers layers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    const auto pb = [&](uint32_t k, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
      return barrier(fv.pimg[k], VK_IMAGE_ASPECT_COLOR_BIT, 1, from, to, src, dst);
    };
    // the set: 0 the values, 1 the RGBA16F store image, 2 the RGBA8 conversion image, 3 the table of codes
    const VkDescriptorBufferInfo vals{s.s8_up.buffer, 0, kValuesBytes};
    const VkDescriptorBufferInfo lut{s.s8_lut.buffer, 0, VkDeviceSize(kNdTaaS8LutBytes)};
    const VkDescriptorImageInfo pim[2] = {{VK_NULL_HANDLE, fv.pview[2], VK_IMAGE_LAYOUT_GENERAL},
                                          {VK_NULL_HANDLE, fv.pview[4], VK_IMAGE_LAYOUT_GENERAL}};
    std::array<VkWriteDescriptorSet, 4> pw{};
    for (uint32_t i = 0; i < 4; ++i) {
      pw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      pw[i].dstSet = fv.probe_set;
      pw[i].dstBinding = i;
      pw[i].descriptorCount = 1;
      pw[i].descriptorType = i == 0 || i == 3 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      if (i == 0) pw[i].pBufferInfo = &vals;
      if (i == 3) pw[i].pBufferInfo = &lut;
      if (i == 1 || i == 2) pw[i].pImageInfo = &pim[i - 1];
    }
    dfn.vkUpdateDescriptorSets(device, 4, pw.data(), 0, nullptr);
    VkMemoryBarrier host_in{VK_STRUCTURE_TYPE_MEMORY_BARRIER};  // (the host's writes: the values, the table, the codes)
    host_in.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    host_in.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    VkMemoryBarrier host_out{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host_out.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host_out.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    const uint32_t groups = kNdTaaS8ProbeW / 8;
    if (fv.probe_phase == 0) {
      const std::array<VkImageMemoryBarrier, 5> b0{
          pb(0, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT),
          pb(1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT),
          pb(3, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT),
          pb(2, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT),
          pb(4, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT)};
      dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                               VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &host_in, 0,
                               nullptr, uint32_t(b0.size()), b0.data());
      // (a) the table: the raw half patterns, then the blit at the 4 offsets
      VkBufferImageCopy up{};
      up.bufferOffset = kValuesBytes;
      up.imageSubresource = layers;
      up.imageExtent = {kNdTaaS8TableW, kNdTaaS8TableH, 1};
      dfn.vkCmdCopyBufferToImage(cb, s.s8_up.buffer, fv.pimg[0], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &up);
      const VkImageMemoryBarrier b1 = pb(0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                         VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                               nullptr, 1, &b1);
      VkImageBlit tb[4]{};
      for (uint32_t t = 0; t < 4; ++t) {
        tb[t].srcSubresource = tb[t].dstSubresource = layers;
        tb[t].srcOffsets[1] = {int32_t(kNdTaaS8TableW), int32_t(kNdTaaS8TableH), 1};
        tb[t].dstOffsets[0] = {kNdTaaS8TileX[t], kNdTaaS8TileY[t], 0};
        tb[t].dstOffsets[1] = {kNdTaaS8TileX[t] + int32_t(kNdTaaS8TableW), kNdTaaS8TileY[t] + int32_t(kNdTaaS8TableH), 1};
      }
      dfn.vkCmdBlitImage(cb, fv.pimg[0], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, fv.pimg[1],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 4, tb, VK_FILTER_NEAREST);
      // (b) the store rounding
      dfn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fv.probe_pipe[0]);
      dfn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fv.probe_layout, 0, 1, &fv.probe_set, 0, nullptr);
      dfn.vkCmdDispatch(cb, groups, groups, 1);
      const VkImageMemoryBarrier b2 = pb(2, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                         VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                               0, nullptr, 1, &b2);
      // (c) the chain: today's display -> target blit of the stored image
      VkImageBlit cbl{};
      cbl.srcSubresource = cbl.dstSubresource = layers;
      cbl.srcOffsets[1] = cbl.dstOffsets[1] = {int32_t(kNdTaaS8ProbeW), int32_t(kNdTaaS8ProbeH), 1};
      dfn.vkCmdBlitImage(cb, fv.pimg[2], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, fv.pimg[3],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cbl, VK_FILTER_NEAREST);
      const std::array<VkImageMemoryBarrier, 2> b3{
          pb(1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
             VK_ACCESS_TRANSFER_READ_BIT),
          pb(3, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
             VK_ACCESS_TRANSFER_READ_BIT)};
      dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                               nullptr, uint32_t(b3.size()), b3.data());
      const uint32_t src[3] = {1, 2, 3};
      const VkDeviceSize offs[3] = {0, kTileBytes, kTileBytes + kStoreBytes};
      for (uint32_t k = 0; k < 3; ++k) {
        VkBufferImageCopy down{};
        down.bufferOffset = offs[k];
        down.imageSubresource = layers;
        down.imageExtent = k == 0 ? VkExtent3D{kNdTaaS8TileW, kNdTaaS8TileH, 1}
                                  : VkExtent3D{kNdTaaS8ProbeW, kNdTaaS8ProbeH, 1};
        dfn.vkCmdCopyImageToBuffer(cb, fv.pimg[src[k]], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.s8_rd.buffer, 1, &down);
      }
      dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host_out, 0,
                               nullptr, 0, nullptr);
      fv.probe_phase = 1;
      fv.probe_wait = 0;
      fv.probe_note = "p1";
    } else {
      // phase 2: the S8 conversion with the phase-1 rule (the table, if any, is in binding 3 since the readback)
      const std::array<VkImageMemoryBarrier, 4> b0{
          pb(2, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT),
          pb(4, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT),
          pb(5, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT),
          pb(6, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT)};
      dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &host_in, 0,
                               nullptr, uint32_t(b0.size()), b0.data());
      dfn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fv.probe_pipe[1]);
      dfn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fv.probe_layout, 0, 1, &fv.probe_set, 0, nullptr);
      dfn.vkCmdDispatch(cb, groups, groups, 1);
      const VkImageMemoryBarrier b1 = pb(4, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                         VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                               0, nullptr, 1, &b1);
      VkImageCopy cp{};
      cp.srcSubresource = cp.dstSubresource = layers;
      cp.extent = {kNdTaaS8ProbeW, kNdTaaS8ProbeH, 1};
      dfn.vkCmdCopyImage(cb, fv.pimg[4], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, fv.pimg[5],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
      VkImageBlit bl{};
      bl.srcSubresource = bl.dstSubresource = layers;
      bl.srcOffsets[1] = bl.dstOffsets[1] = {int32_t(kNdTaaS8ProbeW), int32_t(kNdTaaS8ProbeH), 1};
      dfn.vkCmdBlitImage(cb, fv.pimg[4], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, fv.pimg[6],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
      const std::array<VkImageMemoryBarrier, 2> b2{
          pb(5, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
             VK_ACCESS_TRANSFER_READ_BIT),
          pb(6, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
             VK_ACCESS_TRANSFER_READ_BIT)};
      dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                               nullptr, uint32_t(b2.size()), b2.data());
      for (uint32_t k = 0; k < 2; ++k) {
        VkBufferImageCopy down{};
        down.bufferOffset = k * kCodesBytes;
        down.imageSubresource = layers;
        down.imageExtent = {kNdTaaS8ProbeW, kNdTaaS8ProbeH, 1};
        dfn.vkCmdCopyImageToBuffer(cb, fv.pimg[5 + k], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.s8_rd.buffer, 1, &down);
      }
      dfn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host_out, 0,
                               nullptr, 0, nullptr);
      fv.probe_phase = 3;
      fv.probe_wait = 0;
      fv.probe_note = "p2";
    }
    fv.probe_slot = uint8_t(pslot);
  };
  // .A S8 (bit 512; nd_taa_full_v_logic.h NdTaaFvXIn / NdTaaFullVPlanFrameX): its per-frame inputs, read only while 512
  // is in the mask (else the plan is NdTaaFullVPlanFrame's, bit for bit). The S8 probe (once per launch,
  // TaaS8ProbeRecord below) runs on a frame whose other S8 inputs hold (format / SH / debug view); a refused S8 bit
  // runs the same mask without 512 that frame (counted refused[s8_*]), and an oracle-due frame then has no oracle.
  NdTaaFvXIn xin;
  VkImageView right_s8 = VK_NULL_HANDLE;
  if (NdTaaFullVS8(NdTaaFullVNormalize(fv.mask))) {
    xin.target_rgba8 = x->format == VK_FORMAT_R8G8B8A8_UNORM;
    xin.sharpen = sharpen;
    xin.debug = (s.debug & (kNdTaaDebugPure | kNdTaaDebugRawHistory)) != 0;
    xin.neg2 = fv.neg2;
    if (xin.target_rgba8 && !xin.sharpen && !xin.debug && fv.s8_state == kNdTaaS8RulePending) {
      fv.cache = native_pipeline_cache_;
      if (!TaaFullVReady(fv, s.device, s.set_layout[0]) || !TaaFullS8Init(fv)) {
        fv.s8_state = kNdTaaS8RuleNone;
        fv.probe_note = "gpu";
      } else if (fv.probe_phase == 0 || fv.probe_phase == 2) {
        TaaS8ProbeRecord(command_buffer, slot);
      } else if (++fv.probe_wait == 1024) {
        // (a recorded phase whose readback never came - the 5 s line keeps s8state=pending; this line says why S8
        // never starts)
        NdLog(fmt::format("taa-s8-probe: phase {} recorded in slot {} not read back after 1024 FULL frames (S8 stays "
                          "pending: refused s8_rule)",
                          fv.probe_phase == 1 ? 1 : 2, fv.probe_slot));
      }
    }
    xin.s8_rule = fv.s8_state;
    xin.s8_img = false;
    if (fv.s8_state == kNdTaaS8RuleOk && xin.target_rgba8 && !xin.sharpen && !xin.debug) {
      xin.s8_img = TaaFullS8EnsureApply(fv, x->width, x->height);
#if REX_PLATFORM_ANDROID
      if (xin.s8_img && eyes == 2) {  // (the apply image is an eye image: its twin is the right eye's)
        right_s8 = quest_stereo::NdTwinView(fv.s8_view);
        xin.s8_img = right_s8 != VK_NULL_HANDLE;
      }
#endif
    }
  }
  // .B ZW (bit 1024): the launch's device check (subgroup vote / arithmetic in compute; once, on the first frame that
  // asks 1024) and the wave-size refusal found when a ZW pipeline was made; a refused ZW bit runs the same mask without
  // 1024 (counted refused[zw_*]), and an oracle-due frame then has no oracle (zw_refused). Follow-up: ZW is shadow-only
  // (nd_taa_full_v_logic.h kNdTaaFvShadowOnly) - the plan never puts 1024 in vplan.run (refused[zw_quality]); only an
  // oracle frame's shadow key carries it
  if (NdTaaFullVZw(NdTaaFullVNormalize(fv.mask))) {
    xin.neg2 = fv.neg2;
    fv.cache = native_pipeline_cache_;
    if (!fv.zchecked && TaaFullVReady(fv, s.device, s.set_layout[0])) TaaFullZwCheck(fv);
    xin.zw_refuse = fv.zw_refuse;
  }
  NdTaaFullVPlan vplan = NdTaaFullVPlanFrameX(fv.mask, fv.neg, variant != 0, (base_flags & kNdTaaFlagCurScene) != 0,
                                              NdTaaFullOracleFrame(frame, fv.every), s.full_legacy, xin);
  // Mode 1: compare original 35 or 259 to the same mode with CXQ (stock resolve remains live).
  // The shadow variant always writes an RGBA16F display. It does not exercise P -> E, tested separately.
  const uint32_t cxq=(g_taa_fp16.mode || variant || eyes!=2) ? 0u : fv.cxq;
  const uint32_t vflags =
      NdTaaFullVFlags(x->width, x->height, dw, dh, depth_phys_w, depth_phys_h, s.width, s.height);
  const bool c9eligible=!fv.cxq && !g_taa_fp16.mode && !variant && eyes==2 && !sharpen &&
      !s.debug && !fv.opt && vflags==448u && x->width==1440u && x->height==1488u &&
      (base_flags & kNdTaaFlagCurScene)!=0;
  const bool c9compare=fv.cx9==1u && vplan.oracle && c9eligible && !ef.request &&
      fv.mask==259u && TaaCx9Key(vplan.oracle_key,false);
  if (fv.cx9==1u && vplan.oracle) {
    ++fv.c9ask;
    if (c9compare) vplan.run=259u;
    else { ++fv.c9miss; vplan.oracle=false; vplan.oracle_refuse=kNdTaaFoRVariant; }
  }
  const bool qcompare=cxq==1u && !ef.request && vplan.oracle && TaaCxqKey(vplan.oracle_key);
  if (qcompare) vplan.run=vplan.oracle_key&kNdTaaFvMax;
  const auto oracle_buffer = [&]() {
    if (s.oracle_buf.buffer && s.oracle_buf.mapping) return true;
    if (s.oracle_buf_failed) return false;
    s.oracle_stride = NdTaaOracleStride(s.device->properties().minStorageBufferOffsetAlignment);
    // (blocks 0..3: O-FULL's compare words per (slot, eye); 4..7: V6's frag-out probe words - kNdTaaOracleBlocks)
    if (!CreateNativeUploadBuffer(
            std::max<VkDeviceSize>(4096, VkDeviceSize(s.oracle_stride) * kNdTaaOracleBlocks), s.oracle_buf, true) ||
        !s.oracle_buf.mapping) {
      s.oracle_buf = NativeUploadBuffer{};
      s.oracle_buf_failed = true;
      NdLog("taa: FULL oracle result buffer FAILED (the oracle stays off for this launch)");
      return false;
    }
    s.oracle_coherent = (s.device->memory_types().host_coherent & (1u << s.oracle_buf.memory_type)) != 0;
    std::memset(s.oracle_buf.mapping, 0, size_t(s.oracle_stride) * kNdTaaOracleBlocks);
    if (!s.oracle_coherent) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = s.oracle_buf.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
    return true;
  };
  VkPipeline vpipe = VK_NULL_HANDLE, opipe = VK_NULL_HANDLE;
  // V6 (bit 256; nd_taa_full_v_logic.h NdTaaFullFragRefuse): the scope rule, the formats, the image class and the
  // launch latch before any Vulkan object. A refused V6 run is today's module; a refused V6 oracle is no oracle
  // (refused variant: a PASS always means the requested key was compared).
  if (NdTaaFullVFrag(vplan.run) || (vplan.oracle && NdTaaFullVFrag(vplan.oracle_key & kNdTaaFvMax))) {
#if REX_PLATFORM_ANDROID
    if (!fv.hgate_read) {  // (the XR layer latches debug.gta4.xr_hgate at the device's creation: read once, as before)
      char text[PROP_VALUE_MAX] = {};
      // (or latched from the VR menu's PAIR DELIVERY EARLY PAIR + GATE with the prop empty)
      fv.hgate = (__system_property_get("debug.gta4.xr_hgate", text) > 0 && text[0]) || ::quest_xr::HostGateLatched();
      fv.hgate_read = true;
    }
#endif
    NdTaaFragIn fin;
    fin.fmt_ok = TaaFullVFragFormats(fv, s.device);
    fin.post_hint = vrs_post_kind_ != 0;
    fin.nfg = quest_nfg::CeilDirty(nfg_ceiling_bits_) != 0 || nfg_tape_bits_ != 0;
    fin.hgate = fv.hgate;
    fin.off = fv.frag_off;
    fin.img_ok = fv.img_have >= 1;
    fin.real = NdTaaFullVFrag(vplan.run);
    const uint32_t why = NdTaaFullFragRefuse(fin);
    if (why < kNdTaaFvRCount) {
      vplan.refuse = why;
      vplan.run = 0;
      if (vplan.oracle) {
        vplan.oracle = false;
        vplan.oracle_refuse = kNdTaaFoRVariant;
      }
    }
  }
  // (image class 2 has no STORAGE - a frame whose real resolve is not V6 is refused res here, before any pipeline,
  // shadow set or oracle buffer is made for it; the check after the pipelines stays for a V6 pipeline that failed to
  // build)
  if (fv.img_have >= 2 && !NdTaaFullVFrag(vplan.run)) [[unlikely]] {
    if (vplan.refuse < kNdTaaFvRCount) ++fv.refused[vplan.refuse];
    return refuse(kNdTaaRRes);
  }
  fv.cache = native_pipeline_cache_;
  if ((vplan.run || vplan.oracle) && !TaaFullVReady(fv, s.device, s.set_layout[0])) {
    if (vplan.run) vplan.refuse = kNdTaaFvRGpu;
    if (vplan.oracle) vplan.oracle_refuse = kNdTaaFoRGpu;
    vplan.run = 0;
    vplan.oracle = false;
  }
  if (vplan.run) {
    uint32_t why = kNdTaaFvRGpu;
    vpipe = TaaFullVPipeline(fv, vplan.run, &why);
    // (section 13.B: a ZW run binds its counter block - binding 8 is statically used - so it needs the oracle buffer)
    if (vpipe && NdTaaFullVZw(vplan.run) && !oracle_buffer()) vpipe = VK_NULL_HANDLE;
    if (!vpipe) {
      vplan.refuse = why;
      vplan.run = 0;
    }
  }
  if (c9compare && (!vplan.oracle || !vpipe)) {
    ++fv.c9miss;
    if (vplan.oracle) { vplan.oracle=false; vplan.oracle_refuse=kNdTaaFoRGpu; }
  }
  if (qcompare && vplan.oracle && !vpipe) {
    ++fv.qmiss;
    vplan.oracle=false;
    vplan.oracle_refuse=kNdTaaFoRGpu;
  }
  if (vplan.oracle) {
    uint32_t why = kNdTaaFvRGpu;
    opipe = vplan.oracle_key ? TaaFullVPipeline(fv,vplan.oracle_key,&why,qcompare) : s.pipe[0];
    if (c9compare) {
      if (opipe) opipe=TaaCx9Pipe(fv,vplan.oracle_key,false,vflags);
      if (!opipe || opipe==vpipe) { ++fv.c9miss; opipe=VK_NULL_HANDLE; }
    }
    if (qcompare && (!opipe || opipe==vpipe)) { ++fv.qmiss; opipe=VK_NULL_HANDLE; }
    // (section 13.B: the ZW key's pipeline revealed the wave-size refusal on this very frame)
    const bool ozw_refused = !opipe && (why == kNdTaaFvRZwWave || why == kNdTaaFvRZwSubgroup);
    // (V6: a V6 key's shadow set carries COLOR_ATTACHMENT; one of the other usage is released by TaaFrameStart)
    const bool ofrag_key = NdTaaFullVFrag(vplan.oracle_key & kNdTaaFvMax);
    // (section 13.A: an S8 key's shadow run writes S' - its display codes - and O-TGT compares the target with it)
    const bool os8_key = NdTaaFullVS8(vplan.oracle_key & kNdTaaFvMax);
    bool usage_mismatch = false;
    if (!opipe || !fv.cmp_pipe || (ofrag_key && !fv.fout_pipe) ||
        !TaaFullVEnsureShadow(fv, x->width, x->height, ofrag_key, &usage_mismatch) || !oracle_buffer() ||
        (os8_key && (!fv.tgt_pipe || !s.s8_lut.buffer || !TaaFullS8EnsureShadow(fv, x->width, x->height)))) {
      vplan.oracle = false;
      vplan.oracle_refuse = ozw_refused ? kNdTaaFoRZw : usage_mismatch ? kNdTaaFoRShadow : kNdTaaFoRGpu;
    }
  }
  if (vplan.refuse < kNdTaaFvRCount) ++fv.refused[vplan.refuse];
  if (vplan.oracle_refuse < kNdTaaFoRCount) ++fv.orefused[vplan.oracle_refuse];
  // Direct uses the already validated, same arithmetic V1+gather fragment module (259).
  // Staging is limited to N1 TAIL, source E, class-1 histories and the complete eye rectangle.
  bool fused_eye = false;
  if (ef.staged) {
    NdTaaFragIn fin;
    fin.fmt_ok = TaaFullVFragFormats(fv, s.device);
    fin.post_hint = vrs_post_kind_ != 0;
    fin.nfg = quest_nfg::CeilDirty(nfg_ceiling_bits_) != 0 || nfg_tape_bits_ != 0;
    // The CX rule only when this frame's T4 hook took the CX gate (ef.cx_prof: debug.gta4.cxf2 latched /
    // debug.gta4.cxfull 1); otherwise the players' rule fin.hgate = fv.hgate.
    bool cx_n1=true, cx_safe=true;
    if (ef.cx_prof) {
      cx_n1=n1_bits_==3 || (n1_bits_==7 && ef.cxf2_cb==command_buffer && ef.cxf2_verified &&
          ef.staged && ef.request==1 && ef.dest==n1_frame_.eye && n1_frame_.t4_drawn && !n1_frame_.sample &&
          n1_frame_.tail_redirects==1 && ef.width==1440 && ef.height==1488);
      cx_safe=CxFullEyePermit(ef,fv,command_buffer,true,
          cx_n1 && n1_frame_.t4_drawn && !n1_frame_.sample && n1_frame_.tail_redirects==1 &&
          uint32_t(n1_frame_.tail)==ef.cx_tail && ef.width==1440 && ef.height==1488);
    }
    fin.hgate = ef.cx_prof ? (!cx_safe || !cx_n1) : fv.hgate;
    fin.off = fv.frag_off;
    fin.img_ok = fv.img_have == 1;
    bool area_ok=!windowed && !ef.crop.recorded && rect.x0==0 && rect.y0==0 &&
        uint32_t(rect.x1)==ef.width && uint32_t(rect.y1)==ef.height;
#if REX_PLATFORM_ANDROID
    if (ef.crop.recorded) {
      area_ok=windowed && ef.crop_probe && N1TaaDirectOk() && !fv.hgate &&
          n1_frame_.t4_drawn &&
          uint32_t(n1_frame_.tail)==ef.crop_tail && n1_frame_.tail_redirects==1 && !n1_frame_.sample &&
          scene_views[0]==ef.crop.e[0] && scene_views[1]==ef.crop.e[1] &&
          ef.view[0]==ef.crop.p[0] && ef.view[1]==ef.crop.p[1] &&
          cxwin::Matches(ef.crop,command_buffer,ef.dest,ef.scene,t,rect);
      if (!area_ok) ++ef.crop_miss;
    }
#endif
    if (ef.request == 2) ++ef.ctrl;
    else if (ef.rc_arm) [[unlikely]] ++ef.rc_forced;  // (CXWIN-TRIM O-CXT-R sample: the recovery path)
    else if (vplan.run == 35 && vpipe && !vplan.oracle && !variant && !sharpen && !s.debug && area_ok &&
             eyes == 2 && x->resource.image == ef.dest && x->format == VK_FORMAT_R8G8B8A8_UNORM &&
             x->layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && x->width == ef.width && x->height == ef.height &&
             NdTaaFullFragRefuse(fin) == kNdTaaFvRCount && TaaEyeReady(ef, fv)) {
      fused_eye = true;
      vpipe = ef.pipe;
    } else ++ef.rejected;
    if (fused_eye && n1_frame_.f2_taa_p) ++ef.f2_direct;  // (F2C: an F2 frame resolved from P, band in P)
    if (!fused_eye) TaaEyeRecover(s.device, ef, command_buffer);
  }
  const uint32_t vrun = fused_eye ? 259u : vplan.run;
  // First resolve the entire ordinary pipeline including the direct-eye guard. When the eye path is
  // requested, frames that legitimately fall back to 35 keep that exact stock 35 as the negative control.
  bool qlive=false;
  if (cxq==2u && !fv.every && vpipe && (vrun==35u || vrun==259u) && (!ef.request || fused_eye)) {
    uint32_t why=kNdTaaFvRGpu;
    const VkPipeline p=TaaFullVPipeline(fv,vrun,&why,true,fused_eye);
    if (p && p!=vpipe) { vpipe=p; qlive=true; }
    else ++fv.qmiss;
  }
  bool c9live=false;
  if (fv.cx9==2u && fused_eye) {
    ++fv.c9ask;
    if (c9eligible && !fv.every && fv.mask==35u && !fv.neg && !vplan.oracle &&
        ef.request==1 && vrun==259u && vpipe && vpipe==ef.pipe && !qlive) {
      const VkPipeline p=TaaCx9Pipe(fv,vrun,true,vflags);
      if (p && p!=vpipe) { vpipe=p; c9live=true; }
    }
    if (!c9live) ++fv.c9miss;
  }
  bool oracle = vplan.oracle;
  const bool oracle_today = oracle && vplan.oracle_key == 0;  // (the self-check: today's module into the shadow set)
  // FP16 probe (nd_taa_fp16.inc; gta4_quest_fp16_probe, 0 = both return the pipeline given): mode 1 = B as the real
  // resolve of an eligible key, 2 / 4 = B as the oracle's shadow run (3 keeps A: the A/A control). Unconditional
  // noinline calls (PGO: no branch here); same layout, sets and groups as the key's A.
  vpipe = TaaFp16Real(g_taa_fp16, fv, vpipe, vrun);
  opipe = TaaFp16Shadow(g_taa_fp16, fv, opipe, oracle, vplan.oracle_key);
  // The real resolve is the fragment pass (vfrag), the oracle's shadow run is (ofrag); either reads the eye images in
  // the fragment stage (frag_any: the barriers' stages). Image class 2 (no STORAGE) runs nothing else: a frame that
  // would run a compute resolve into those images is refused res (TAA off for that frame).
  const bool vfrag = NdTaaFullVFrag(vrun);
  const bool ofrag = oracle && NdTaaFullVFrag(vplan.oracle_key & kNdTaaFvMax);
  const bool frag_any = vfrag || ofrag;
  // .A: the real resolve is S8 (the final codes into S, then the copy into the target; no display store, no converting
  // blit) / the oracle's shadow run is (its codes into S', then O-TGT after today's blit)
  const bool vs8 = NdTaaFullVS8(vrun);
  const bool os8 = oracle && NdTaaFullVS8(vplan.oracle_key & kNdTaaFvMax);
  const bool s8_blit = vs8 && fv.xfer && fv.s8_blit_ok;  // (gta4_quest_taa_full_s8_xfer 1, proven by the probe)
  // .B: the real resolve / the shadow run is a ZW key (module 7 / 8: the S8 objects' set layout, binding 8 = the wave
  // counters); vx / ox: either runs on the X sets (S8 and / or ZW)
  const bool vzw = NdTaaFullVZw(vrun);
  const bool ozw = oracle && NdTaaFullVZw(vplan.oracle_key & kNdTaaFvMax);
  const bool vx = vs8 || vzw, ox = os8 || ozw;
  if (fv.img_have >= 2 && !vfrag) return refuse(kNdTaaRRes);
  // (s8run / wrun count only frames that really record the variant - after the image class-2 refusal above, which
  // runs no TAA that frame)
  if (vs8) {
    ++fv.s8_frames;
    if (s8_blit) ++fv.s8_xfer_frames;
  }
  if (vzw) ++fv.zw_frames;
  // the transfer check - the frame after an oracle frame, when it is a real S8
  // frame: the target after the copy / blit vs S (nd_taa_tgt_oracle.comp on tgtsets, binding 1 = S / its twin). Never on
  // an oracle frame (run 0 there: vs8 false), so it never shares tgtsets or O-TGT's words with O-TGT in one frame.
  const bool xchk = vs8 && NdTaaFullXferFrame(frame, fv.every) && fv.tgt_pipe && oracle_buffer();
  const bool frag_prior = fv.frag_seen;  // (a V6 frame was recorded before: its fragment reads precede this frame)
  if (frag_any) fv.frag_seen = true;
  const bool frag_general = (fv.opt & kNdTaaFragOptGeneral) != 0;
  const VkImageLayout frag_hl = frag_general ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  // (the display: GENERAL with SH - its compute read-modify-write follows the draw)
  const VkImageLayout frag_dl = frag_general || sharpen ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  bool frag_failed = false;  // a V6 scope of the real images drew nothing (no blit; V6 off; the history reset)
  if (!oracle) fv.last_run = vrun;
  // the variant's push flags: the depth / history-depth sizes its exact shortcuts rely on (nd_taa_full_v_logic.h)
  fv.last_vflags = vflags;
  if (oracle && s.oracle_pending[slot]) {  // (a slot never read: its words dropped, counted stale)
    std::memset(s.oracle_buf.mapping + size_t(slot) * 2 * s.oracle_stride, 0, size_t(s.oracle_stride) * 2);
    if (!s.oracle_coherent) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = s.oracle_buf.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
    s.oracle_pending[slot] = 0;
    ++fv.stale;
  }
  if ((os8 || xchk) && fv.tgt_pending[slot]) {  // (.A: O-TGT's words of a slot never read: dropped, lost)
    std::memset(s.oracle_buf.mapping + size_t(kNdTaaTwBlockBase + slot * 2) * s.oracle_stride, 0,
                size_t(s.oracle_stride) * 2);
    if (!s.oracle_coherent) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = s.oracle_buf.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
    fv.tgt_pending[slot] = 0;
    if (fv.tgt_kind[slot]) {  // (13.C: the transfer check's words)
      ++fv.xfer_win.lost;
      ++fv.xfer_launch.lost;
    } else {
      ++fv.tgt_win.lost;
      ++fv.tgt_launch.lost;
    }
  }
  // (.B: the ZW counters of a slot never read: dropped, lost per eye; the shadow run adds onto zeroes)
  if (ozw && fv.zc_pending[slot]) {
    std::memset(s.oracle_buf.mapping + size_t(kNdTaaZcBlockBase + slot * 2) * s.oracle_stride, 0,
                size_t(s.oracle_stride) * 2);
    if (!s.oracle_coherent) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = s.oracle_buf.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
    for (uint32_t e = 0; e < 2; ++e) {
      if (!(fv.zc_pending[slot] & (1u << e))) continue;
      ++fv.zw_win.lost[e];
      ++fv.zw_launch.lost[e];
    }
    fv.zc_pending[slot] = 0;
  }
  if (oracle && fv.fout_pending[slot]) {  // (V6: the frag-out probe's words of a slot never read)
    std::memset(s.oracle_buf.mapping + size_t(kNdTaaFoWBlockBase + slot * 2) * s.oracle_stride, 0,
                size_t(s.oracle_stride) * 2);
    if (!s.oracle_coherent) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = s.oracle_buf.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
    fv.fout_pending[slot] = 0;
    ++fv.fout_lost;
  }
  if (full_stats && s.stats_pending[slot]) {  // (as LITE: a slot never read - its words dropped, counted stale)
    std::memset(s.stats_buf.mapping + size_t(slot) * 2 * s.stats_stride, 0, size_t(s.stats_stride) * 2);
    std::memset(s.stats_buf.mapping + size_t(NdTaaZwBase(s.stats_stride)) + size_t(slot) * 2 * s.zw_stride, 0,
                size_t(s.zw_stride) * 2);  // (the slot's zw blocks too)
    if (!s.stats_coherent) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = s.stats_buf.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
    s.stats_pending[slot] = 0;
    ++s.stats_stale;
  }
  for (uint32_t e = 0; e < eyes; ++e) {
    VkDescriptorImageInfo images[7] = {
        {VK_NULL_HANDLE, depth_views[e], depth_read},
        {VK_NULL_HANDLE, scene_views[e], scene_read},
        {s.sampler, s.hist_view[read][e], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE, s.hdepth_view[read][e], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE, s.hist_view[out][e], VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, s.hdepth_view[out][e], VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, display_views[e], VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorType types[7] = {
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    // Exact variants: the variant module's set layout has the depth (0) and the history depth (3) as combined
    // image samplers (nearest, clamp: texelFetch ignores the sampler; V2 gathers through it)
    const VkDescriptorImageInfo today_images[7] = {images[0], images[1], images[2], images[3],
                                                   images[4], images[5], images[6]};
    const auto to_variant = [&](VkDescriptorImageInfo* im, VkDescriptorType* ty) {
      im[0].sampler = im[3].sampler = s.sampler_nearest;
      ty[0] = ty[3] = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    };
    if (vrun) to_variant(images, types);
    // (.A: an S8 run stores the final codes into S - binding 6, the right eye's twin; binding 7 the table)
    if (vs8) images[6] = {VK_NULL_HANDLE, e ? right_s8 : fv.s8_view, VK_IMAGE_LAYOUT_GENERAL};
    std::array<VkWriteDescriptorSet, 10> writes{};
    for (uint32_t i = 0; i < 7; ++i) {
      writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      // (the diag module's set; exact: the variant's)
      writes[i].dstSet = variant ? s.fdiag.sets[slot][e] : vx ? fv.xsets[slot][e] : vrun ? fv.sets[slot][e] : s.sets[slot][e][0];
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = types[i];
      writes[i].pImageInfo = &images[i];
    }
    const VkDescriptorImageInfo sharp[3] = {
        {VK_NULL_HANDLE, s.hist_view[out][e], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE, scene_views[e], scene_read},
        {VK_NULL_HANDLE, display_views[e], VK_IMAGE_LAYOUT_GENERAL}};
    for (uint32_t i = 0; i < 3; ++i) {
      VkWriteDescriptorSet& wr = writes[7 + i];
      wr.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      wr.dstSet = s.sets[slot][e][1];
      wr.dstBinding = i;
      wr.descriptorCount = 1;
      wr.descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      wr.pImageInfo = &sharp[i];
    }
    // (V6: the real resolve is the draw - its set is fsets; the compute set is not written: with image class 2 the
    // display / history carry no STORAGE)
    if (!vfrag)
      dfn.vkUpdateDescriptorSets(device, sharpen ? 10u : 7u, writes.data(), 0, nullptr);
    else if (sharpen)
      dfn.vkUpdateDescriptorSets(device, 3, writes.data() + 7, 0, nullptr);
    // .A: binding 7 of the S8 sets = the half -> unorm8 table (always bound: statically used); O-TGT's set (the
    // target sampled after today's blit, S' layer e, its words at block 8 + slot * 2 + e)
    if (vs8 || os8) {
      // (13.C xchk: the same set, binding 1 = S itself - the right eye its twin; vs8 and os8 never meet in one frame)
      const VkImageView s_or_shadow = xchk ? (e ? right_s8 : fv.s8_view) : fv.s8_sview[e];
      const VkDescriptorBufferInfo lut{s.s8_lut.buffer, 0, VkDeviceSize(kNdTaaS8LutBytes)};
      std::array<VkWriteDescriptorSet, 5> xw{};
      uint32_t n = 0;
      for (uint32_t k = 0; k < 2; ++k) {
        if (!(k ? os8 : vs8)) continue;
        VkWriteDescriptorSet& w = xw[n++];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = k ? fv.xosets[slot][e] : fv.xsets[slot][e];
        w.dstBinding = 7;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &lut;
      }
      const VkDescriptorImageInfo timg[2] = {{VK_NULL_HANDLE, scene_views[e], scene_read},
                                             {VK_NULL_HANDLE, s_or_shadow, VK_IMAGE_LAYOUT_GENERAL}};
      const VkDescriptorBufferInfo twords{s.oracle_buf.buffer,
                                          VkDeviceSize(kNdTaaTwBlockBase + slot * 2 + e) * s.oracle_stride,
                                          VkDeviceSize(kNdTaaTwWords) * 4};
      if (os8 || xchk) {
        for (uint32_t i = 0; i < 3; ++i) {
          VkWriteDescriptorSet& w = xw[n++];
          w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
          w.dstSet = fv.tgtsets[slot][e];
          w.dstBinding = i;
          w.descriptorCount = 1;
          w.descriptorType = i == 0   ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                             : i == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                      : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
          if (i < 2)
            w.pImageInfo = &timg[i];
          else
            w.pBufferInfo = &twords;
        }
      }
      dfn.vkUpdateDescriptorSets(device, n, xw.data(), 0, nullptr);
    }
    // .B: binding 8 of the ZW sets = this (slot, eye)'s wave counters (block 12 + slot * 2 + e; always bound -
    // statically used; only the shadow run's push flag 512 writes it)
    if (vzw || ozw) {
      const VkDescriptorBufferInfo zwords{s.oracle_buf.buffer,
                                          VkDeviceSize(kNdTaaZcBlockBase + slot * 2 + e) * s.oracle_stride,
                                          VkDeviceSize(kNdTaaZcWords) * 4};
      std::array<VkWriteDescriptorSet, 2> zw{};
      uint32_t n = 0;
      for (uint32_t k = 0; k < 2; ++k) {
        if (!(k ? ozw : vzw)) continue;
        VkWriteDescriptorSet& w = zw[n++];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = k ? fv.xosets[slot][e] : fv.xsets[slot][e];
        w.dstBinding = 8;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &zwords;
      }
      dfn.vkUpdateDescriptorSets(device, n, zw.data(), 0, nullptr);
    }
    if (frag_any) {  // The fragment pass's inputs (the variant's bindings 0..3; the same for the shadow run)
      const VkDescriptorImageInfo fimg[4] = {
          {s.sampler_nearest, depth_views[e], depth_read},
          {VK_NULL_HANDLE, fused_eye ? ef.view[e] : scene_views[e], scene_read},
          {s.sampler, s.hist_view[read][e], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
          {s.sampler_nearest, s.hdepth_view[read][e], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
      std::array<VkWriteDescriptorSet, 4> fw{};
      for (uint32_t i = 0; i < 4; ++i) {
        fw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        fw[i].dstSet = fv.fsets[slot][e];
        fw[i].dstBinding = i;
        fw[i].descriptorCount = 1;
        fw[i].descriptorType =
            i == 1 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        fw[i].pImageInfo = &fimg[i];
      }
      dfn.vkUpdateDescriptorSets(device, 4, fw.data(), 0, nullptr);
    }
    if (ofrag) {  // The frag-out probe's set (the shadow layer e, its words at block 4 + slot * 2 + e)
      const VkDescriptorImageInfo pimg[3] = {{VK_NULL_HANDLE, fv.sview[0][e], VK_IMAGE_LAYOUT_GENERAL},
                                             {VK_NULL_HANDLE, fv.sview[1][e], VK_IMAGE_LAYOUT_GENERAL},
                                             {VK_NULL_HANDLE, fv.sview[2][e], VK_IMAGE_LAYOUT_GENERAL}};
      const VkDescriptorBufferInfo pwords{s.oracle_buf.buffer,
                                          VkDeviceSize(kNdTaaFoWBlockBase + slot * 2 + e) * s.oracle_stride,
                                          VkDeviceSize(kNdTaaFoWWords) * 4};
      std::array<VkWriteDescriptorSet, 4> pw{};
      for (uint32_t i = 0; i < 4; ++i) {
        pw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        pw[i].dstSet = fv.foutsets[slot][e];
        pw[i].dstBinding = i;
        pw[i].descriptorCount = 1;
        pw[i].descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (i < 3)
          pw[i].pImageInfo = &pimg[i];
        else
          pw[i].pBufferInfo = &pwords;
      }
      dfn.vkUpdateDescriptorSets(device, 4, pw.data(), 0, nullptr);
    }
    if (variant) {  // Binding 7 = this slot / eye's stats words (bound on every diag frame: statically used)
      const VkDescriptorBufferInfo words{s.stats_buf.buffer, VkDeviceSize(slot * 2 + e) * s.stats_stride,
                                         VkDeviceSize(kNdTaaStWords) * 4};
      VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
      wr.dstSet = s.fdiag.sets[slot][e];
      wr.dstBinding = kNdTaaFullDiagBinding;
      wr.descriptorCount = 1;
      wr.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      wr.pBufferInfo = &words;
      // Binding 8 = this slot / eye's zero-weight census words, binding 9 = the DIRECT arm's scratch (layer e) or
      // the 1x1 dummy (statically used, never written without kDirect)
      const VkDescriptorBufferInfo zw_words{
          s.stats_buf.buffer, VkDeviceSize(NdTaaZwBase(s.stats_stride)) + VkDeviceSize(slot * 2 + e) * s.zw_stride,
          VkDeviceSize(kNdTaaZwWords) * 4};
      const VkDescriptorImageInfo direct_img{VK_NULL_HANDLE, direct_arm ? s.fdiag.direct_view[e] : s.fdiag.dummy_view,
                                             VK_IMAGE_LAYOUT_GENERAL};
      std::array<VkWriteDescriptorSet, 3> zw_writes{wr, wr, wr};
      zw_writes[1].dstBinding = kNdTaaFullZwBinding;
      zw_writes[1].pBufferInfo = &zw_words;
      zw_writes[2].dstBinding = kNdTaaFullDirectBinding;
      zw_writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      zw_writes[2].pBufferInfo = nullptr;
      zw_writes[2].pImageInfo = &direct_img;
      dfn.vkUpdateDescriptorSets(device, uint32_t(zw_writes.size()), zw_writes.data(), 0, nullptr);
    }
    if (oracle) {  // O-FULL: the shadow run (its outputs = layer e of the shadow set) and the compare pass's set
      VkDescriptorImageInfo oimg[7] = {today_images[0], today_images[1], today_images[2], today_images[3],
                                       {VK_NULL_HANDLE, fv.sview[1][e], VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, fv.sview[2][e], VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, fv.sview[0][e], VK_IMAGE_LAYOUT_GENERAL}};
      VkDescriptorType otypes[7] = {
          VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
          VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
          VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
      if (!oracle_today) to_variant(oimg, otypes);
      if (os8) oimg[6] = {VK_NULL_HANDLE, fv.s8_sview[e], VK_IMAGE_LAYOUT_GENERAL};  // (13.A: the codes into S')
      // (13.A: an S8 key has no display plane - O-FULL compares the display with itself, O-TGT judges the codes)
      const VkDescriptorImageInfo cimg[6] = {{VK_NULL_HANDLE, display_views[e], VK_IMAGE_LAYOUT_GENERAL},
                                             {VK_NULL_HANDLE, s.hist_view[out][e], VK_IMAGE_LAYOUT_GENERAL},
                                             {VK_NULL_HANDLE, s.hdepth_view[out][e], VK_IMAGE_LAYOUT_GENERAL},
                                             {VK_NULL_HANDLE, os8 ? display_views[e] : fv.sview[0][e],
                                              VK_IMAGE_LAYOUT_GENERAL},
                                             {VK_NULL_HANDLE, fv.sview[1][e], VK_IMAGE_LAYOUT_GENERAL},
                                             {VK_NULL_HANDLE, fv.sview[2][e], VK_IMAGE_LAYOUT_GENERAL}};
      const VkDescriptorBufferInfo words{s.oracle_buf.buffer, VkDeviceSize(slot * 2 + e) * s.oracle_stride,
                                         VkDeviceSize(kNdTaaOwWords) * 4};
      std::array<VkWriteDescriptorSet, 14> ow{};
      const uint32_t ow_first = ofrag ? 7u : 0u;  // (V6: the shadow run is the draw - only the compare's set here)
      for (uint32_t i = ow_first; i < 14; ++i) {
        VkWriteDescriptorSet& w = ow[i];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.descriptorCount = 1;
        if (i < 7) {
          w.dstSet = oracle_today ? fv.tsets[slot][e] : ox ? fv.xosets[slot][e] : fv.osets[slot][e];
          w.dstBinding = i;
          w.descriptorType = otypes[i];
          w.pImageInfo = &oimg[i];
        } else {
          w.dstSet = fv.csets[slot][e];
          w.dstBinding = i - 7;
          if (i < 13) {
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w.pImageInfo = &cimg[i - 7];
          } else {
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.pBufferInfo = &words;
          }
        }
      }
      dfn.vkUpdateDescriptorSets(device, uint32_t(ow.size()) - ow_first, ow.data() + ow_first, 0, nullptr);
    }
  }
  if (full_stats) {
    s.stats_pending[slot] = uint8_t((1u << eyes) - 1u);
    s.stats_family[slot] = 1;
  }
  const VkImageSubresourceRange all2 = ui::vulkan::util::InitializeSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2);
  const bool fresh_images = !s.cleared;  // (the sample of a frame that creates the history is exempt)
  if (!s.cleared) {  // new history images: zero (finite) everywhere, then the steady state SHADER_READ_ONLY
    std::array<VkImageMemoryBarrier, 4> b{};
    for (uint32_t i = 0; i < 4; ++i)
      b[i] = barrier(i < 2 ? s.hist[i] : s.hdepth[i - 2], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 4, b.data());
    const VkClearColorValue zero{};
    for (uint32_t i = 0; i < 4; ++i)
      dfn.vkCmdClearColorImage(command_buffer, b[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &all2);
    for (auto& x4 : b) {
      x4.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      x4.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      x4.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      x4.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 4, b.data());
    s.cleared = true;
  }
  // Before, in TWO barriers (the order is the point - see the header: one right-eye flush, before any binding):
  // (1) the eye images: the target -> sampled, the depth -> depth read-only, the display -> GENERAL (discarded); the
  //     stereo layer queues their twin barriers for the right eye (no flush: nothing shared);
  // (2) the non-eye history slot written this frame -> GENERAL (kept: its texels outside the rectangle stay finite):
  //     shared, so the stereo layer first flushes the right eye's queue (its composite replay and (1)'s twins).
  const NativeImageLayoutSynchronization xs = ImageLayoutSynchronization(x->layout, VK_IMAGE_ASPECT_COLOR_BIT);
  const NativeImageLayoutSynchronization ds = ImageLayoutSynchronization(depth_from, depth_aspect);
  const VkPipelineStageFlags before_src = xs.stages | ds.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                          VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  // The stages of the fragment pass (the eye images read in the fragment stage, the attachments written at colour
  // output); a frame after a V6 frame waits for that frame's fragment-stage reads too (frag_prior)
  const VkPipelineStageFlags frag_stages =
      frag_any ? VkPipelineStageFlags(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT)
               : VkPipelineStageFlags(0);
  const VkPipelineStageFlags frag_prior_stages =
      frag_any || frag_prior
          ? VkPipelineStageFlags(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT)
          : VkPipelineStageFlags(0);
  constexpr VkAccessFlags kAttach = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  {
    const std::array<VkImageMemoryBarrier, 3> eye_before{
        barrier(fused_eye ? ef.scene : x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, x->layout, scene_read, xs.access,
                VK_ACCESS_SHADER_READ_BIT),
        depth_barrier(depth_from, depth_read, ds.access, VK_ACCESS_SHADER_READ_BIT),
        // (V6: the display is the draw's location 2 - discarded -> its attachment layout)
        fused_eye ? barrier(ef.dest, VK_IMAGE_ASPECT_COLOR_BIT, 1, x->layout, frag_dl, xs.access, kAttach)
        : vfrag ? barrier(s.display, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED, frag_dl, 0,
                        kAttach | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT)
        // (.A: S - the RGBA8 apply image, an eye image: its twin barrier is queued - discarded -> GENERAL; the display
        // is not touched on an S8 frame; its last reader was the previous frame's copy)
        : vs8 ? barrier(fv.s8_img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                        VK_ACCESS_SHADER_WRITE_BIT)
              : barrier(s.display, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                        VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT)};
    dfn.vkCmdPipelineBarrier(command_buffer, before_src | frag_prior_stages,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | frag_stages, 0, 0, nullptr, 0, nullptr,
                             uint32_t(eye_before.size()), eye_before.data());
    // (O-FULL: the shadow set joins this non-eye barrier, discarded -> GENERAL; its last reader was a compare pass.
    // V6: a V6 key's shadow set is cleared to the frag-out markers below instead; the history slot written this frame
    // -> its attachment layout; a global memory barrier makes the last frame's compute / colour writes visible to this
    // frame's fragment-stage reads)
    const std::array<VkImageMemoryBarrier, 6> hist_before{
        vfrag ? barrier(s.hist[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, frag_hl,
                        VK_ACCESS_SHADER_READ_BIT, kAttach)
              : barrier(s.hist[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT),
        vfrag ? barrier(s.hdepth[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, frag_hl,
                        VK_ACCESS_SHADER_READ_BIT, kAttach)
              : barrier(s.hdepth[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT),
        barrier(fv.simg[0], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                VK_ACCESS_SHADER_WRITE_BIT),
        barrier(fv.simg[1], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                VK_ACCESS_SHADER_WRITE_BIT),
        barrier(fv.simg[2], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                VK_ACCESS_SHADER_WRITE_BIT),
        // (.A: S' of an S8 key's oracle, discarded -> GENERAL; its last reader was an O-TGT pass)
        barrier(fv.s8_simg, VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                VK_ACCESS_SHADER_WRITE_BIT)};
    VkMemoryBarrier frag_mem{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    frag_mem.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    frag_mem.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | kAttach;
    const uint64_t flush_t0 = NdNowNs();
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | frag_prior_stages,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | frag_stages, 0, frag_any ? 1u : 0u,
                             frag_any ? &frag_mem : nullptr, 0, nullptr, oracle && !ofrag ? (os8 ? 6u : 5u) : 2u,
                             hist_before.data());
    const uint64_t flush_ns = NdNowNs() - flush_t0;
    s.flush_ns += flush_ns;
    s.flush_max_ns = std::max(s.flush_max_ns, flush_ns);
    // (diag frames only): binding 9's image -> GENERAL after the right-eye flush above (non-eye images: nothing is
    // queued for the right eye). The DIRECT arm's scratch every DIRECT frame (discarded: every texel the dispatch
    // covers is rewritten; the last frame's stores are its previous writer); the 1x1 dummy once.
    if (variant && (direct_arm || !s.fdiag.dummy_general)) {
      const VkImageMemoryBarrier b9 =
          direct_arm ? barrier(s.fdiag.direct_img, VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT)
                     : barrier(s.fdiag.dummy_img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT);
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b9);
      if (!direct_arm) s.fdiag.dummy_general = true;
    }
    if (ofrag) {
      // V6 O-FULL: the shadow set (both layers) cleared to the frag-out markers (nd_taa_full_v_logic.h
      // kNdTaaFragMark*; negative: no resolve output takes them), then -> the draw's attachment layout. Its last
      // readers were the compare / frag-out passes (compute). Non-eye images: nothing queued for the right eye.
      std::array<VkImageMemoryBarrier, 3> sb{};
      for (uint32_t k = 0; k < 3; ++k)
        sb[k] = barrier(fv.simg[k], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
      dfn.vkCmdPipelineBarrier(command_buffer,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 3, sb.data());
      VkClearColorValue mark{};
      for (uint32_t c = 0; c < 4; ++c) mark.float32[c] = kNdTaaFragMarkRgba[c];
      VkClearColorValue mark_depth{};
      mark_depth.float32[0] = kNdTaaFragMarkDepth;
      dfn.vkCmdClearColorImage(command_buffer, fv.simg[0], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &mark, 1, &all2);
      dfn.vkCmdClearColorImage(command_buffer, fv.simg[1], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &mark, 1, &all2);
      dfn.vkCmdClearColorImage(command_buffer, fv.simg[2], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &mark_depth, 1, &all2);
      for (auto& b : sb) {
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = frag_hl;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = kAttach;
      }
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 3, sb.data());
    }
  }
  // (from here to the last dispatch nothing is queued for the right eye: binds stay valid, WDispatch does not flush)
  dfn.vkCmdResetQueryPool(command_buffer, s.qp, slot * 2, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2);
  const uint32_t rw = uint32_t(rect.x1 - rect.x0), rh = uint32_t(rect.y1 - rect.y0);
  // The render area = the texels today's dispatch writes (the rectangle rounded up to 16 x 8, clipped to the
  // image: NdTaaOracleExtent); the history / history-depth loadOp (NdTaaFullFragHistDontCare); one scope per eye -
  // the attachments: location 0 history, 1 history depth (layer e of the 2-layer slot), 2 display (the eye image, the
  // right eye's twin). The scope refuses to draw when it took a post rate map or is an eye scope (NdVrsPostScope /
  // NdHostScopeNoTaint): must never happen - the caller turns V6 off for the launch.
  const NdTaaOracleExt fext = NdTaaOracleExtent(uint32_t(rect.x0), uint32_t(rect.y0), rw, rh, x->width, x->height);
  const bool frag_hist_dc =
      NdTaaFullFragHistDontCare(uint32_t(rect.x0), uint32_t(rect.y0), fext, x->width, x->height, fv.opt);
  const auto frag_draw = [&](VkPipeline pipe, uint32_t e, VkImageView hv, VkImageView hdv, VkImageView disp,
                             VkImageLayout hl, VkImageLayout dl) {
    const VkImageView views[3] = {hv, hdv, disp};
    VkRenderingAttachmentInfo col[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
      col[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
      col[i].imageView = views[i];
      col[i].imageLayout = i < 2 ? hl : dl;
      col[i].loadOp = i == 2 || frag_hist_dc ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
      col[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    const VkRect2D area{{rect.x0, rect.y0}, {fext.w, fext.h}};
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
    info.renderArea = area;
    info.layerCount = 1;
    info.colorAttachmentCount = 3;
    info.pColorAttachments = col;
    dfn.vkCmdBeginRendering(command_buffer, &info);
    bool ok = true;
#if REX_PLATFORM_ANDROID
    float inner = 0.0f;
    uint32_t texel = 0;
    ok = quest_stereo::NdVrsPostScope(command_buffer, &inner, &texel) <= 0 &&
         quest_stereo::NdHostScopeNoTaint(command_buffer);
#endif
    if (ok) {
      NdTaaResolvePush pe = push[e];
      pe.flags |= vflags;
      dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, fv.flayout, 0, 1, &fv.fsets[slot][e],
                                  0, nullptr);
      dfn.vkCmdPushConstants(command_buffer, fv.flayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(NdTaaResolvePush), &pe);
      const VkViewport vp{0.0f, 0.0f, float(x->width), float(x->height), 0.0f, 1.0f};
      dfn.vkCmdSetViewport(command_buffer, 0, 1, &vp);
      dfn.vkCmdSetScissor(command_buffer, 0, 1, &area);
      dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
    }
    dfn.vkCmdEndRendering(command_buffer);
    return ok;
  };
  const auto frag_fail = [&](const char* what) {
    if (!fv.frag_off) {
      fv.frag_off = true;
      NdLog(fmt::format("taa: FULL V6 scope ({}) drew nothing: a post rate map or an eye scope - V6 OFF for this launch "
                        "(frag_off; today's module from the next frame)",
                        what));
    }
  };
  if (vfrag) {
    // The real resolve as the fragment pass (today's pixel set and arithmetic; the oracle proves the values)
    for (uint32_t e = 0; e < eyes && !frag_failed; ++e)
      frag_failed = !frag_draw(vpipe, e, s.hist_view[out][e], s.hdepth_view[out][e],
                               fused_eye ? scene_views[e] : display_views[e], frag_hl, frag_dl);
    // the next title draw binds everything again (as the direct scope)
    native_draw_state_cache_.Reset();
    ubo_bound_layout_ = VK_NULL_HANDLE;
    if (frag_failed) {
      frag_fail("real");
    } else {
      ++fv.frag_frames;
      fv.last_load_dc = frag_hist_dc;
      fv.last_general = frag_general;
    }
  } else {
    // (the diag module's pipeline / layout / set on a diag frame; exact: the variant's, with its push flags and
    // workgroup; the push block is the same)
    const VkPipelineLayout t1_layout = variant ? s.fdiag.layout : vx ? fv.xlayout : vrun ? fv.layout : s.layout[0];
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                          variant ? s.fdiag.pipe[variant] : vrun ? vpipe : s.pipe[0]);
    // (the groups: today's (rw + 15) / 16 x (rh + 7) / 8 for mask 0 and the diag module; a variant covers exactly
    // today's pixel set with its own group size - NdTaaFullVGroupsX / Y)
    const uint32_t groups_x = NdTaaFullVGroupsX(rw, vrun), groups_y = NdTaaFullVGroupsY(rh, vrun);
    for (uint32_t e = 0; e < eyes; ++e) {
      NdTaaResolvePush pe = push[e];
      if (vrun) pe.flags |= vflags;
      dfn.vkCmdPushConstants(command_buffer, t1_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(NdTaaResolvePush), &pe);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, t1_layout, 0, 1,
                                  variant ? &s.fdiag.sets[slot][e]
                                  : vx    ? &fv.xsets[slot][e]
                                  : vrun  ? &fv.sets[slot][e]
                                          : &s.sets[slot][e][0],
                                  0, nullptr);
      dfn.vkCmdDispatch(command_buffer, groups_x, groups_y, 1);
    }
  }
  if (c9live) {
    if (frag_failed || vpipe!=fv.c9pipe[2]) ++fv.c9miss;
    else ++fv.c9eye;
  } else if (fused_eye && !frag_failed && !qlive) ++fv.c9base;
  if (c9live) {
    // Not a stock eye in the CXQ counters.
  } else if (qlive) {
    if (frag_failed || vpipe!=fv.pipe[TaaCxqSlot(vrun,fused_eye)]) ++fv.qmiss;
    else if (fused_eye) ++fv.qeye;
    else if (vfrag) ++fv.qfs;
    else ++fv.qcs;
  } else if (fused_eye && !frag_failed) ++fv.qstock_eye;
  else if (TaaCxqKey(vrun) && !frag_failed) ++fv.qstock;
  if (oracle) {
    // O-FULL: the variant (or today's module, the self-check) from the same inputs into the shadow set, then the
    // compare pass per eye over the texels today's dispatch writes (the rectangle rounded up to 16 x 8, clipped to the
    // image: NdTaaOracleExtent - a variant that wrote another set outside the rectangle is caught), own window / strip.
    // A global memory barrier between them (shared for the stereo layer: its right-eye queue is empty here, nothing was
    // queued since the flush before the binds).
    const uint32_t okey = vplan.oracle_key;
    const VkPipelineLayout ol = oracle_today ? s.layout[0] : ox ? fv.xlayout : fv.layout;
    const uint32_t omask = oracle_today ? 0u : (okey & kNdTaaFvMax);
    const NdTaaOracleExt oext = NdTaaOracleExtent(uint32_t(rect.x0), uint32_t(rect.y0), rw, rh, x->width, x->height);
    bool ofrag_ok = true;
    if (ofrag) {
      // The V6 draw into the shadow set (layer e; the markers outside the render area must survive)
      for (uint32_t e = 0; e < eyes && ofrag_ok; ++e)
        ofrag_ok = frag_draw(opipe, e, fv.sview[1][e], fv.sview[2][e], fv.sview[0][e], frag_hl, frag_hl);
      native_draw_state_cache_.Reset();
      ubo_bound_layout_ = VK_NULL_HANDLE;
      if (!ofrag_ok) frag_fail("oracle");
    } else {
      dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, opipe);
      for (uint32_t e = 0; e < eyes; ++e) {
        NdTaaResolvePush pe = push[e];
        if (!oracle_today) pe.flags |= vflags;
        // (section 13.B: the ZW shadow run counts its waves into binding 8 - the same pipeline the real frames run)
        if (ozw) pe.flags |= kNdTaaFlagVZwCount;
        dfn.vkCmdPushConstants(command_buffer, ol, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(NdTaaResolvePush), &pe);
        dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, ol, 0, 1,
                                    oracle_today ? &fv.tsets[slot][e]
                                    : ox         ? &fv.xosets[slot][e]
                                                 : &fv.osets[slot][e],
                                    0, nullptr);
        dfn.vkCmdDispatch(command_buffer, NdTaaFullVGroupsX(rw, omask), NdTaaFullVGroupsY(rh, omask), 1);
      }
      if (ozw) {  // (read at TaaOnSlotCompleted)
        fv.zc_pending[slot] = uint8_t((1u << eyes) - 1u);
        fv.zc_key[slot] = okey;
      }
    }
    if (c9compare) {
      if (ofrag_ok && opipe==fv.c9pipe[TaaCx9Slot(okey,false)]) {
        ++fv.c9shadow;
        if (okey & kNdTaaFvNeg) ++fv.c9neg;
      } else ++fv.c9miss;
    }
    if (qcompare) {
      if (ofrag_ok && opipe==fv.pipe[TaaCxqSlot(okey,false)]) {
        ++fv.qshadow;
        if (okey & kNdTaaFvNeg) ++fv.qneg;
      } else ++fv.qmiss;
    }
    VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    written.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    written.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    if (ofrag) {
      // (V6: the shadow set's colour writes -> the compare / frag-out passes' storage reads, in GENERAL)
      std::array<VkImageMemoryBarrier, 3> sb{};
      for (uint32_t k = 0; k < 3; ++k)
        sb[k] = barrier(fv.simg[k], VK_IMAGE_ASPECT_COLOR_BIT, 2, frag_hl, VK_IMAGE_LAYOUT_GENERAL,
                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
      dfn.vkCmdPipelineBarrier(command_buffer,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &written, 0, nullptr, 3, sb.data());
    } else {
      dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &written, 0, nullptr, 0, nullptr);
    }
    if (!ofrag_ok) {
      // (a V6 shadow scope drew nothing: no compare - its markers would read as a FAIL of the variant)
      ++fv.orefused[kNdTaaFoRVariant];
    } else {
      dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, fv.cmp_pipe);
      for (uint32_t e = 0; e < eyes; ++e) {
        const uint32_t cp[4] = {NdTaaPack(uint32_t(rect.x0), uint32_t(rect.y0)), NdTaaPack(oext.w, oext.h),
                                push[e].win_min, push[e].win_max};
        dfn.vkCmdPushConstants(command_buffer, fv.cmp_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(cp), cp);
        dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, fv.cmp_layout, 0, 1,
                                    &fv.csets[slot][e], 0, nullptr);
        dfn.vkCmdDispatch(command_buffer, (oext.w + 7) / 8, (oext.h + 7) / 8, 1);
      }
      if (ofrag) {
        // V6 frag-out probe (nd_taa_full_frag_out.comp): every texel of the layer outside the render area must still
        // hold the marker, none inside may (the words at block 4 + slot * 2 + e; read at TaaOnSlotCompleted)
        dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, fv.fout_pipe);
        uint32_t pp[8] = {NdTaaPack(uint32_t(rect.x0), uint32_t(rect.y0)), NdTaaPack(oext.w, oext.h),
                          NdTaaPack(x->width, x->height), 0, 0, 0, 0, 0};
        std::memcpy(&pp[3], &kNdTaaFragMarkDepth, 4);
        std::memcpy(&pp[4], kNdTaaFragMarkRgba, 16);
        for (uint32_t e = 0; e < eyes; ++e) {
          dfn.vkCmdPushConstants(command_buffer, fv.fout_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pp), pp);
          dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, fv.fout_layout, 0, 1,
                                      &fv.foutsets[slot][e], 0, nullptr);
          dfn.vkCmdDispatch(command_buffer, (x->width + 7) / 8, (x->height + 7) / 8, 1);
        }
        fv.fout_pending[slot] = uint8_t((1u << eyes) - 1u);
        fv.fout_expect[slot] = NdTaaFragOutExpect(x->width, x->height, oext);
      }
      s.oracle_pending[slot] = uint8_t((1u << eyes) - 1u);
      s.oracle_pending_key[slot] = okey;
      s.oracle_pending_vflags[slot] = vflags;
      s.oracle_pending_reset[slot] = uint8_t(((push[0].flags & kNdTaaFlagReset) ? 1u : 0u) |
                                             (eyes > 1 && (push[1].flags & kNdTaaFlagReset) ? 2u : 0u));
      s.oracle_pending_whole[slot] = windowed ? 0 : 1;
      s.oracle_pending_px[slot] = oext.Texels();
      fv.last_oracle_key = okey;
      ++fv.oracle_frames;
    }
  }
  // FP16 probe: the comparator of an armed oracle frame (nd_taa_fp16_cmp.comp; returns at once unless armed)
  TaaFp16Compare(g_taa_fp16, fv, command_buffer, oracle, slot, eyes, push, rect.x0, rect.y0, rw, rh, x->width,
                 x->height);
  // TAA non-finite diagnostics (nd_taa_nf.inc; gta4_quest_taa_nf, 0 = returns at once): this frame's attribution and,
  // bit 2, the GPU scan of the resolve's inputs / outputs (reads only; before the history transition and the blit).
  // An unconditional noinline call (PGO: no branch here).
  const TaaNfArgs nf_args{submitted_frame, s.comp, x, scene_views, depth_views, display_views, scene_read, depth_read,
                          read, out, eyes, slot, push, vflags, rect.x0, rect.y0, rw, rh, oracle, windowed, reasons,
                          vrun, vplan.oracle_key, vfrag, vs8, variant};
  if (!fused_eye) TaaNfAtResolve(command_buffer, &nf_args);  // NF expects the normal display.
  // The new history -> read (SH and the next frame's T1); with SH: the display write -> its read-modify-write as a
  // GLOBAL memory barrier (no layout change; it covers the display and its twin, both written on this command buffer,
  // and queues nothing for the right eye - an image barrier on the display would queue its twin and make the SH
  // dispatch flush the right eye after the SH binds).
  // (V6: after the draw the history slot leaves its attachment layout, the colour writes -> the reads of SH (the
  // display) and of the next frame - compute or fragment stage)
  {
    const std::array<VkImageMemoryBarrier, 2> mid{
        vfrag ? barrier(s.hist[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, frag_hl, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)
              : barrier(s.hist[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_GENERAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
        vfrag ? barrier(s.hdepth[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, frag_hl, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)
              : barrier(s.hdepth[out], VK_IMAGE_ASPECT_COLOR_BIT, 2, VK_IMAGE_LAYOUT_GENERAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)};
    VkMemoryBarrier display_rmw{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    display_rmw.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | (vfrag ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : 0u);
    display_rmw.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    dfn.vkCmdPipelineBarrier(
        command_buffer,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | (vfrag ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : 0u),
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | (vfrag ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : 0u), 0,
        sharpen ? 1u : 0u, &display_rmw, 0, nullptr, uint32_t(mid.size()), mid.data());
  }
  if (sharpen) {
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipe[1]);
    const NdTaaSharpenPush sp{NdTaaPack(x->width, x->height), std::min(tune.sharpen, 2.0f),
                              NdTaaPack(uint32_t(rect.x0), uint32_t(rect.y0)), 0};
    for (uint32_t e = 0; e < eyes; ++e) {
      dfn.vkCmdPushConstants(command_buffer, s.layout[1], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(sp), &sp);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout[1], 0, 1, &s.sets[slot][e][1],
                                  0, nullptr);
      dfn.vkCmdDispatch(command_buffer, (rw + 15) / 16, (rh + 7) / 8, 1);
    }
  }
  // CEILING (a) (gta4_quest_taa_full_ceil bit 1; the diag module stored no display): no blit - the depth back, the
  // target straight back to its tracked layout (LITE's "nothing to apply" barriers); the picture is TAA off, BY DESIGN.
  // A counters frame adds the HOST barrier (the words -> TaaOnSlotCompleted's read, as LITE).
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  // (V6: a V6 scope of the real images that drew nothing takes this path too - no blit of a display nothing wrote, a
  // frame without TAA's output; the history this frame was to write is not used: every eye resets next frame)
  if (skip_blit || frag_failed || fused_eye) {
    std::array<VkImageMemoryBarrier, 3> after{
        depth_barrier(depth_read, depth_from, VK_ACCESS_SHADER_READ_BIT, ds.access),
        barrier(fused_eye ? ef.scene : x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read, x->layout, VK_ACCESS_SHADER_READ_BIT,
                xs.access | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_SHADER_READ_BIT)};
    if (fused_eye) {
      // P returns to COLOR_ATTACHMENT. E is now ready for ordinary HUD drawing and the unmodified A11 debt.
      after[2] = barrier(ef.dest, VK_IMAGE_ASPECT_COLOR_BIT, 1, frag_dl, x->layout,
                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, xs.access | kAttach | VK_ACCESS_SHADER_READ_BIT);
    }
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | frag_stages,
                             ds.stages | xs.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | (full_stats ? VK_PIPELINE_STAGE_HOST_BIT : 0u),
                             0, full_stats ? 1u : 0u, &host, 0, nullptr, fused_eye ? 3u : 2u, after.data());
    if (fused_eye) {
      if (frag_failed) TaaEyeRecover(s.device, ef, command_buffer);
      else {
        ef.staged = false;
        ++ef.direct;
        if (ef.crop.recorded) ++ef.crop_direct;
        ef.cxf2_hit=n1_bits_==7 && ef.cxf2_verified && ef.cxf2_cb==command_buffer;
        if (ef.cx_ticket) ++ef.cx_real[cxfull_v1::Pair(ef.cx_ticket)];
      }
    }
    dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
    s.ts_ready[slot] = 1;
    s.ts_family[slot] = 1;
    s.ts_exempt[slot] = s.full_legacy ? 0 : uint8_t(s.fguard.RecordFrame(frame, NdNowNs(), fresh_images));
    s.ts_oracle[slot] = 0;  // (a diag frame never runs the oracle; a failed V6 frame never has one: oracle frames run
                            // today's module into the real images)
    if (!frag_failed) return finish();
    direct_fov_skip = true;  // (SHARPEN AUTO: this frame did not get TAA's output)
    frag_refused = true;     // (refused[frag], not active - TAA's output never reached the target)
    finish();
    for (uint32_t e = 0; e < eyes; ++e) s.view[e].valid = false;  // (the history slot holds no complete resolve)
    return;
  }
  // After: the depth back to its tracked layout, the target -> transfer dst, the display -> transfer src.
  {
    // (V6: the display written as location 2 - from its attachment layout; with SH it is GENERAL, SH's write last)
    const bool disp_attach = vfrag && frag_dl != VK_IMAGE_LAYOUT_GENERAL;
    std::array<VkImageMemoryBarrier, 3> after{
        depth_barrier(depth_read, depth_from, VK_ACCESS_SHADER_READ_BIT, ds.access),
        barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT),
        // (.A: an S8 frame's source is S - an eye image, its twin barrier queued)
        vs8 ? barrier(fv.s8_img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_GENERAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT)
            : barrier(s.display, VK_IMAGE_ASPECT_COLOR_BIT, 1, disp_attach ? frag_dl : VK_IMAGE_LAYOUT_GENERAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_ACCESS_SHADER_WRITE_BIT | (vfrag ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : 0u),
                      VK_ACCESS_TRANSFER_READ_BIT)};
    // (the counters' words and O-FULL's result words -> the host read at TaaOnSlotCompleted)
    const bool host_read = full_stats || oracle;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | frag_stages,
                             ds.stages | VK_PIPELINE_STAGE_TRANSFER_BIT | (host_read ? VK_PIPELINE_STAGE_HOST_BIT : 0u),
                             0, host_read ? 1u : 0u, &host, 0, nullptr, uint32_t(after.size()), after.data());
  }
  // The display -> the composite target over the rectangle (the stereo layer repeats it twin -> twin).
  VkImageBlit blit{};
  blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  blit.dstSubresource = blit.srcSubresource;
  blit.srcOffsets[0] = blit.dstOffsets[0] = {rect.x0, rect.y0, 0};
  blit.srcOffsets[1] = blit.dstOffsets[1] = {rect.x1, rect.y1, 1};
  if (!vs8) {
    dfn.vkCmdBlitImage(command_buffer, s.display, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, x->resource.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
  } else if (s8_blit) {
    // .A, gta4_quest_taa_full_s8_xfer 1: S -> the target by a same-format NEAREST blit (the probe proved it an
    // identity on this device; the stereo layer repeats it twin -> twin)
    dfn.vkCmdBlitImage(command_buffer, fv.s8_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, x->resource.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
  } else {
    // .A S8: S holds the final RGBA8 codes - one raw copy of the rectangle (the stereo layer's WCopyImage repeats it
    // twin -> twin)
    VkImageCopy copy{};
    copy.srcSubresource = blit.srcSubresource;
    copy.dstSubresource = blit.srcSubresource;
    copy.srcOffset = copy.dstOffset = {rect.x0, rect.y0, 0};
    copy.extent = {uint32_t(rect.x1 - rect.x0), uint32_t(rect.y1 - rect.y0), 1};
    dfn.vkCmdCopyImage(command_buffer, fv.s8_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, x->resource.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  }
  if (os8) {
    // .A O-TGT (an S8 key's oracle frame): the target after today's blit -> sampled (an eye image: the twin barrier is
    // queued), then a GLOBAL barrier - shared, so the stereo layer flushes the right eye's queue (the twin blit and
    // that barrier) before the compare reads the twin; per eye nd_taa_tgt_oracle.comp compares the codes with S' layer
    // e over the rectangle (own window / strip); then the target back to its tracked layout and the words -> the host
    // (TaaOnSlotCompleted).
    const VkImageMemoryBarrier to_read =
        barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, scene_read,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &to_read);
    VkMemoryBarrier tgt_mem{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    tgt_mem.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    tgt_mem.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &tgt_mem, 0, nullptr, 0, nullptr);
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, fv.tgt_pipe);
    for (uint32_t e = 0; e < eyes; ++e) {
      const uint32_t tp[4] = {NdTaaPack(uint32_t(rect.x0), uint32_t(rect.y0)), NdTaaPack(rw, rh), push[e].win_min,
                              push[e].win_max};
      dfn.vkCmdPushConstants(command_buffer, fv.tgt_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(tp), tp);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, fv.tgt_layout, 0, 1,
                                  &fv.tgtsets[slot][e], 0, nullptr);
      dfn.vkCmdDispatch(command_buffer, (rw + 7) / 8, (rh + 7) / 8, 1);
    }
    const VkImageMemoryBarrier back =
        barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read, x->layout, VK_ACCESS_SHADER_READ_BIT,
                xs.access | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_SHADER_READ_BIT);
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             xs.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &back);
    VkMemoryBarrier tgt_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    tgt_host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    tgt_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                             &tgt_host, 0, nullptr, 0, nullptr);
    fv.tgt_pending[slot] = uint8_t((1u << eyes) - 1u);
    fv.tgt_key[slot] = vplan.oracle_key;
    fv.tgt_expect[slot] = uint64_t(rw) * rh;
    fv.tgt_kind[slot] = 0;
  } else if (xchk) {
    // the transfer check of this real S8 frame: the target after the copy / blit -> sampled and S -> GENERAL (both eye
    // images: their twin barriers are queued), then the shared GLOBAL barrier (the stereo layer flushes the right eye's
    // queue - the twin copy / blit and those barriers - before the compare reads the twins); per eye the target vs S
    // over the rectangle (the same pass and words as O-TGT); the target back to its tracked layout (S is discarded at
    // the next frame's barrier, UNDEFINED -> GENERAL).
    const std::array<VkImageMemoryBarrier, 2> to_read{
        barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, scene_read,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
        barrier(fv.s8_img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT)};
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, uint32_t(to_read.size()), to_read.data());
    VkMemoryBarrier x_mem{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    x_mem.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    x_mem.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &x_mem, 0, nullptr, 0, nullptr);
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, fv.tgt_pipe);
    for (uint32_t e = 0; e < eyes; ++e) {
      const uint32_t tp[4] = {NdTaaPack(uint32_t(rect.x0), uint32_t(rect.y0)), NdTaaPack(rw, rh), push[e].win_min,
                              push[e].win_max};
      dfn.vkCmdPushConstants(command_buffer, fv.tgt_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(tp), tp);
      dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, fv.tgt_layout, 0, 1,
                                  &fv.tgtsets[slot][e], 0, nullptr);
      dfn.vkCmdDispatch(command_buffer, (rw + 7) / 8, (rh + 7) / 8, 1);
    }
    const VkImageMemoryBarrier back =
        barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, scene_read, x->layout, VK_ACCESS_SHADER_READ_BIT,
                xs.access | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_SHADER_READ_BIT);
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             xs.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &back);
    VkMemoryBarrier x_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    x_host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    x_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                             &x_host, 0, nullptr, 0, nullptr);
    fv.tgt_pending[slot] = uint8_t((1u << eyes) - 1u);
    fv.tgt_key[slot] = vrun;
    fv.tgt_expect[slot] = uint64_t(rw) * rh;
    fv.tgt_kind[slot] = 1;
    fv.xfer_via[slot] = s8_blit ? 1 : 0;
    fv.xfer_reset[slot] = uint8_t(((push[0].flags & kNdTaaFlagReset) ? 1u : 0u) |
                                  (eyes > 1 && (push[1].flags & kNdTaaFlagReset) ? 2u : 0u));
    fv.xfer_whole[slot] = windowed ? 0 : 1;
  } else {
    const VkImageMemoryBarrier back =
        barrier(x->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, x->layout,
                VK_ACCESS_TRANSFER_WRITE_BIT, xs.access | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             xs.stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &back);
  }
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.qp, slot * 2 + 1);
  s.ts_ready[slot] = 1;
  s.ts_family[slot] = 1;
  // The guard's warm-up / gap / new-images exemption is decided at the record (the legacy NdTaaTrip has its own). An
  // O-FULL frame (two resolves + the compare) is skipped by the slow rule and the median (kNdTaaFgSampleSkip: it
  // neither counts nor restarts the slow run) - never by the hard limit or the hang rule (NdTaaFullGuard::Note checks
  // those on every sample); its time stays out of gpu_by[full].
  s.ts_exempt[slot] =
      s.full_legacy ? 0 : NdTaaFullSampleKind(s.fguard.RecordFrame(frame, NdNowNs(), fresh_images), oracle || xchk);
  // (13.C: a transfer-check frame - the S8 frame + the compare pass - is skipped by the slow rule like an oracle frame
  // and its time stays out of gpu_by[full] AND out of full_oracle[gpu_us]: ts_oracle 2)
  s.ts_oracle[slot] = oracle ? 1 : xchk ? 2 : 0;
  finish();
}

// CompleteNativeFrameSlot (the slot's fence signalled): the pass's GPU time -> trip, log.
void Gta4NativeGraphicsSystem::TaaOnSlotCompleted(uint32_t slot) {
  if (!taa_ || slot >= 2) [[likely]] return;
  TaaNfOnSlotCompleted(slot);  // TAA non-finite diagnostics: its attr / scan lines first (returns unless pending)
  TaaState& s = *taa_;
  if (s.stats_pending[slot] && s.stats_buf.mapping && s.device) {  // lite_stats: this slot's words, then zero them
    const auto& dfn = s.device->functions();
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = s.stats_buf.memory;
    range.size = VK_WHOLE_SIZE;
    if (!s.stats_coherent) dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    for (uint32_t e = 0; e < 2; ++e) {
      if (!(s.stats_pending[slot] & (1u << e))) continue;
      uint8_t* block = s.stats_buf.mapping + size_t(slot * 2 + e) * s.stats_stride;
      uint32_t words[kNdTaaStWords] = {};
      std::memcpy(words, block, sizeof(words));
      bool any = false;
      for (uint32_t w : words) any = any || w != 0;
      if (any)
        (s.stats_family[slot] == 1 ? s.full_stats[e] : s.lite_stats[e]).Add(words);  // (FULL's own sums)
      else
        ++s.stats_empty;
      std::memset(block, 0, sizeof(words));
      // A FULL counters frame's zero-weight census words (the same frame, the same eye), then zero them (LITE never
      // writes these blocks)
      if (s.stats_family[slot] == 1 && s.zw_stride) {
        uint8_t* zblock =
            s.stats_buf.mapping + size_t(NdTaaZwBase(s.stats_stride)) + size_t(slot * 2 + e) * s.zw_stride;
        uint32_t zwords[kNdTaaZwWords] = {};
        std::memcpy(zwords, zblock, sizeof(zwords));
        if (any) s.full_zw[e].Add(zwords, words[kNdTaaStProcessed]);
        std::memset(zblock, 0, sizeof(zwords));
      }
    }
    if (!s.stats_coherent) dfn.vkFlushMappedMemoryRanges(s.device->device(), 1, &range);
    s.stats_pending[slot] = 0;
  }
  // O-FULL: this slot's compare words per eye (nd_taa_full_oracle.comp), one line per eye sample, then zero them
  if (s.oracle_pending[slot] && s.oracle_buf.mapping && s.device) {
    const auto& dfn = s.device->functions();
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = s.oracle_buf.memory;
    range.size = VK_WHOLE_SIZE;
    if (!s.oracle_coherent) dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    for (uint32_t e = 0; e < 2; ++e) {
      if (!(s.oracle_pending[slot] & (1u << e))) continue;
      uint8_t* block = s.oracle_buf.mapping + size_t(slot * 2 + e) * s.oracle_stride;
      uint32_t words[kNdTaaOwWords] = {};
      std::memcpy(words, block, sizeof(words));
      NdTaaOracleSample o = NdTaaOracleParse(words, s.oracle_pending_px[slot]);
      o.vflags = s.oracle_pending_vflags[slot];
      o.reset = ((s.oracle_pending_reset[slot] >> e) & 1u) != 0;
      o.whole = s.oracle_pending_whole[slot] != 0;
      s.fv.win.Add(o);
      s.fv.launch.Add(o);
      // (px = own/strip of the texels the compare must cover - fewer is a FAIL; flags = the variant's push flags of
      // that frame, 448 = every exact shortcut ran; reset / whole = what the eye exercised)
      NdLog(fmt::format("taa-oracle variant={} eye={} diff_disp={}/{} diff_hist={}/{} diff_hdepth={}/{} max={:g} "
                        "px={}/{} of {} flags={} reset={} whole={} first={} {}",
                        NdTaaFullVName(s.oracle_pending_key[slot]), e ? "R" : "L", o.diff[0][0], o.diff[1][0],
                        o.diff[0][1], o.diff[1][1], o.diff[0][2], o.diff[1][2], double(o.MaxAll()), o.px[0], o.px[1],
                        o.expect_px, o.vflags, o.reset ? 1 : 0, o.whole ? 1 : 0,
                        o.has_first ? fmt::format("{},{}", o.first_x, o.first_y) : std::string("-"),
                        !o.ran ? "LOST" : o.Pass() ? "PASS" : "FAIL"));
      std::memset(block, 0, sizeof(words));
    }
    if (!s.oracle_coherent) dfn.vkFlushMappedMemoryRanges(s.device->device(), 1, &range);
    s.oracle_pending[slot] = 0;
  }
  TaaFp16OnSlotCompleted(g_taa_fp16, slot);  // FP16 probe: the comparator's words of this slot (returns unless pending)
  // The frag-out probe of this slot's V6 oracle frame (nd_taa_full_frag_out.comp; blocks 4 + slot * 2 + e)
  if (s.fv.fout_pending[slot] && s.oracle_buf.mapping && s.device) {
    const auto& dfn = s.device->functions();
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = s.oracle_buf.memory;
    range.size = VK_WHOLE_SIZE;
    if (!s.oracle_coherent) dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    for (uint32_t e = 0; e < 2; ++e) {
      if (!(s.fv.fout_pending[slot] & (1u << e))) continue;
      uint8_t* block = s.oracle_buf.mapping + size_t(kNdTaaFoWBlockBase + slot * 2 + e) * s.oracle_stride;
      uint32_t words[kNdTaaFoWWords] = {};
      std::memcpy(words, block, sizeof(words));
      const NdTaaFragOutSample o = NdTaaFragOutParse(words, s.fv.fout_expect[slot]);
      if (!o.ran) {
        ++s.fv.fout_lost;
      } else {
        const bool pass = o.Pass();
        ++s.fv.fout_probes;
        ++s.fv.fout_launch;
        if (!pass) {
          ++s.fv.fout_fail;
          ++s.fv.fout_launch_fail;
        }
      }
      // (out = texels outside the render area that lost the marker, per plane; outpx = texels outside checked of the
      // expected; inmark = texels inside the area the draw left at the marker)
      NdLog(fmt::format("taa-frag-out variant={} eye={} out_disp={} out_hist={} out_hdepth={} outpx={} of {} inmark={} {}",
                        NdTaaFullVName(s.oracle_pending_key[slot]), e ? "R" : "L", o.out[0], o.out[1], o.out[2],
                        o.out_px, o.expect_out_px, o.in_mark, !o.ran ? "LOST" : o.Pass() ? "PASS" : "FAIL"));
      std::memset(block, 0, sizeof(words));
    }
    if (!s.oracle_coherent) dfn.vkFlushMappedMemoryRanges(s.device->device(), 1, &range);
    s.fv.fout_pending[slot] = 0;
  }
  // .A O-TGT: this slot's words per eye (nd_taa_tgt_oracle.comp; blocks 8 + slot * 2 + e), one line per eye sample,
  // then zero them
  if (s.fv.tgt_pending[slot] && s.oracle_buf.mapping && s.device) {
    TaaFullVGpu& fv = s.fv;
    const auto& dfn = s.device->functions();
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = s.oracle_buf.memory;
    range.size = VK_WHOLE_SIZE;
    if (!s.oracle_coherent) dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    for (uint32_t e = 0; e < 2; ++e) {
      if (!(fv.tgt_pending[slot] & (1u << e))) continue;
      uint8_t* block = s.oracle_buf.mapping + size_t(kNdTaaTwBlockBase + slot * 2 + e) * s.oracle_stride;
      uint32_t words[kNdTaaTwWords] = {};
      std::memcpy(words, block, sizeof(words));
      NdTaaTgtSample t = NdTaaTgtParse(words, fv.tgt_expect[slot]);
      if (fv.tgt_kind[slot]) {
        // the transfer check of a real S8 frame - the target after the copy / blit vs S (diff = texels with another
        // code, own window / strip; px = texels compared own / strip of the rectangle's; via = the transfer; reset
        // = the eye reset; whole = the eye window refresh frame)
        t.reset = ((fv.xfer_reset[slot] >> e) & 1u) != 0;
        fv.xfer_win.Add(t);
        fv.xfer_launch.Add(t);
        if (t.Pass() || fv.tgt_fail_logs < 4096)
          NdLog(fmt::format("taa-xfer variant={} eye={} via={} diff={}/{} max={} chan={} px={}/{} of {} reset={} "
                            "whole={} first={} {}",
                            NdTaaFullVName(fv.tgt_key[slot]), e ? "R" : "L", fv.xfer_via[slot] ? "blit" : "copy",
                            t.diff[0], t.diff[1], t.max, t.chan, t.px[0], t.px[1], t.expect_px, t.reset ? 1 : 0,
                            fv.xfer_whole[slot], t.has_first ? fmt::format("{},{}", t.first_x, t.first_y)
                                                             : std::string("-"),
                            !t.ran ? "LOST" : t.Pass() ? "PASS" : "FAIL"));
        if (!t.Pass()) ++fv.tgt_fail_logs;
        std::memset(block, 0, sizeof(words));
        continue;
      }
      t.reset = ((s.oracle_pending_reset[slot] >> e) & 1u) != 0;
      fv.tgt_win.Add(t);
      fv.tgt_launch.Add(t);
      // (diff = texels with any channel's code different, own window / strip; max = the largest code difference;
      // chan = differing channels; px = texels compared own / strip of the rectangle's; reset = the eye reset)
      if (t.Pass() || fv.tgt_fail_logs < 4096)
        NdLog(fmt::format("taa-tgt variant={} eye={} diff={}/{} max={} chan={} px={}/{} of {} reset={} first={} {}",
                          NdTaaFullVName(fv.tgt_key[slot]), e ? "R" : "L", t.diff[0], t.diff[1], t.max, t.chan,
                          t.px[0], t.px[1], t.expect_px, t.reset ? 1 : 0,
                          t.has_first ? fmt::format("{},{}", t.first_x, t.first_y) : std::string("-"),
                          !t.ran ? "LOST" : t.Pass() ? "PASS" : "FAIL"));
      if (!t.Pass()) ++fv.tgt_fail_logs;
      std::memset(block, 0, sizeof(words));
    }
    if (!s.oracle_coherent) dfn.vkFlushMappedMemoryRanges(s.device->device(), 1, &range);
    fv.tgt_pending[slot] = 0;
  }
  // .B: the ZW wave counters of the slot's shadow run (block 12 + slot * 2 + e), per eye; the block is zeroed for
  // the next shadow run (its atomics add onto it)
  if (s.fv.zc_pending[slot] && s.oracle_buf.mapping && s.device) {
    TaaFullVGpu& fv = s.fv;
    const auto& dfn = s.device->functions();
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = s.oracle_buf.memory;
    range.size = VK_WHOLE_SIZE;
    if (!s.oracle_coherent) dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    for (uint32_t e = 0; e < 2; ++e) {
      if (!(fv.zc_pending[slot] & (1u << e))) continue;
      uint8_t* block = s.oracle_buf.mapping + size_t(kNdTaaZcBlockBase + slot * 2 + e) * s.oracle_stride;
      uint32_t words[kNdTaaZcWords] = {};
      std::memcpy(words, block, sizeof(words));
      const NdTaaZwSample z = NdTaaZwParse(words);
      fv.zw_win.Add(e, z);
      fv.zw_launch.Add(e, z);
      // (waves / fast waves / pixels that voted / zw pixels / fast pixels / mixed waves; sz = OR of the wave sizes;
      // fastzin = fast pixels that had a history tap (the class the exactness argument covers), chk / mis / nmis = the
      // fp32 census of the slow side's zw pixels with a tap - checked / the fast formula differs / of them with another
      // n_new; reset / whole = the eye reset / the eye window refresh frame (the oracle's))
      NdLog(fmt::format("taa-wave variant={} eye={} waves={} fast={} px={} zw={} fastpx={} mixed={} sz={:x} fastzin={} "
                        "chk={} mis={} nmis={} reset={} whole={} {}",
                        NdTaaFullVName(fv.zc_key[slot]), e ? "R" : "L", z.waves, z.fast_waves, z.lanes, z.zw_lanes,
                        z.fast_lanes, z.mixed, z.sizes, z.fast_zin, z.chk, z.mis, z.nmis,
                        (s.oracle_pending_reset[slot] >> e) & 1u, s.oracle_pending_whole[slot] ? 1 : 0,
                        !z.ran ? "LOST" : !z.Sane() ? "INSANE" : z.mis ? "CENSUS" : "OK"));
      std::memset(block, 0, sizeof(words));
    }
    if (!s.oracle_coherent) dfn.vkFlushMappedMemoryRanges(s.device->device(), 1, &range);
    fv.zc_pending[slot] = 0;
  }
  // .A: the S8 probe's readback (the slot that recorded a phase): classify / compare, then the next phase or the
  // verdict. Phase 1's classification runs here once per launch (~2^20 values x 3 rules + the 4 x 65536 x 4 table codes
  // on this thread: a one-time CPU cost of tens of ms).
  if ((s.fv.probe_phase == 1 || s.fv.probe_phase == 3) && s.fv.probe_slot == slot && s.s8_rd.mapping && s.device) {
    TaaFullVGpu& fv = s.fv;
    const auto& dfn = s.device->functions();
    if (!s.s8_rd_coherent) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = s.s8_rd.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkInvalidateMappedMemoryRanges(s.device->device(), 1, &range);
    }
    constexpr size_t kTile = size_t(kNdTaaS8TileW) * kNdTaaS8TileH * 4;
    constexpr size_t kStore = size_t(kNdTaaS8ProbeN) * 2;
    const auto finish_probe = [&]() {  // (the probe's images and its upload / readback buffers; the table stays)
      TaaFullS8ProbeRelease(fv);
      if (s.s8_up.buffer || s.s8_up.memory) DestroyNativeUploadBuffer(s.s8_up);
      if (s.s8_rd.buffer || s.s8_rd.memory) DestroyNativeUploadBuffer(s.s8_rd);
      fv.probe_chain.clear();
      fv.probe_chain.shrink_to_fit();
    };
    if (fv.probe_phase == 1) {
      auto v = std::make_unique<NdTaaS8Verdict>();
      NdTaaS8ProbeIn in;
      in.table = s.s8_rd.mapping;
      in.store = reinterpret_cast<const uint16_t*>(s.s8_rd.mapping + kTile);
      in.chain = s.s8_rd.mapping + kTile + kStore;
      NdTaaS8Classify(in, v.get());
      NdLog(fmt::format("taa-s8-probe phase=1 chan_eq={} pos_eq={} mono={} codes={} half_mis=rtz/rne/rna {}/{}/{} "
                        "e2e={}/{}/{} idk={} -> half={} unorm={} {}",
                        v->chan_eq ? 1 : 0, v->pos_eq ? 1 : 0, v->mono ? 1 : 0, v->codes, v->half_mis[0],
                        v->half_mis[1], v->half_mis[2], v->e2e_mis[0], v->e2e_mis[1], v->e2e_mis[2], v->idk,
                        v->half >= 0 ? kNdTaaS8HalfNames[v->half] : "-", v->unorm >= 0 ? kNdTaaS8UNames[v->unorm] : "-",
                        v->ok ? "OK" : "REFUSED"));
      if (!v->ok) {
        // the table's thresholds for the record: per code k the first non-negative half pattern whose code is >= k
        for (uint32_t row = 0; row < 8; ++row) {
          std::string line = fmt::format("taa-s8-thr k={}..{}:", row * 32, row * 32 + 31);
          uint32_t h = 0;
          for (uint32_t k = row * 32; k < row * 32 + 32; ++k) {
            h = 0;
            while (h <= 0x3C00u && v->lut[h] < k) ++h;
            line += fmt::format(" {:04x}", h);
          }
          NdLog(line);
        }
        fv.s8_state = kNdTaaS8RuleNone;
        fv.probe_phase = 4;
        fv.probe_note = !v->chan_eq ? "chan" : !v->pos_eq ? "pos" : "half";
        finish_probe();
      } else {
        fv.s8_half = v->half;
        fv.s8_unorm = v->unorm;
        fv.probe_chain.assign(in.chain, in.chain + kNdTaaS8ProbeN);
        NdTaaS8PackLut(v->lut, reinterpret_cast<uint32_t*>(s.s8_lut.mapping));
        if (!(s.device->memory_types().host_coherent & (1u << s.s8_lut.memory_type))) {
          VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
          range.memory = s.s8_lut.memory;
          range.size = VK_WHOLE_SIZE;
          dfn.vkFlushMappedMemoryRanges(s.device->device(), 1, &range);
        }
        fv.probe_phase = 2;
        fv.probe_note = "p1ok";
      }
    } else {
      const NdTaaS8Phase2 p2 =
          NdTaaS8Compare(fv.probe_chain.data(), s.s8_rd.mapping, s.s8_rd.mapping + size_t(kNdTaaS8ProbeN));
      fv.s8_state = p2.Ok() ? kNdTaaS8RuleOk : kNdTaaS8RuleNone;
      fv.s8_blit_ok = p2.Ok() && p2.BlitOk();
      fv.probe_phase = 4;
      fv.probe_note = p2.Ok() ? "ok" : "p2";
      NdLog(fmt::format("taa-s8-probe phase=2 copy_mis={} blit_mis={} rule={}/{} -> {}", p2.copy_mis, p2.blit_mis,
                        kNdTaaS8HalfNames[std::max(fv.s8_half, 0)], kNdTaaS8UNames[std::max(fv.s8_unorm, 0)],
                        p2.Ok() ? (p2.BlitOk() ? "S8 ON (copy; s8_xfer 1 allowed)" : "S8 ON (copy only)")
                                : "REFUSED (S8 refused s8_rule for this launch)"));
      finish_probe();
    }
  }
  const uint8_t oracle_sample = s.ts_oracle[slot];  // (an O-FULL frame: its time goes to full_oracle[gpu_us])
  s.ts_oracle[slot] = 0;
  // TAA DIRECT: O-TD's compare (its readback completed with this slot) and whether this slot's sample held a draw
  TaaDirectOnSlotCompleted(s.direct, slot, s.frame);
  if (s.eye_fuse.rc.pending) [[unlikely]] TaaEyeRcOnSlotCompleted(s.eye_fuse, slot, s.frame);  // CXWIN-TRIM O-CXT-R
  const uint8_t direct_sample = s.direct.ts_direct[slot];  // (0 none, 1 counted, 2 exempt: warm-up / after a gap)
  s.direct.ts_direct[slot] = 0;
  if (!s.ts_ready[slot] || !s.qp || !s.device) return;
  s.ts_ready[slot] = 0;
  uint64_t ts[2] = {};
  if (s.device->functions().vkGetQueryPoolResults(s.device->device(), s.qp, slot * 2, 2, sizeof(ts), ts,
                                                  sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    ++s.ts_lost;  // (no sample: counted, ts_lost in the 5 s line)
    return;
  }
  const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.mask) * s.tick_ns);
  s.gpu_ns += ns;
  s.gpu_max_ns = std::max(s.gpu_max_ns, ns);
  ++s.gpu_n;
  const uint32_t family = s.ts_family[slot] < kNdTaaFamilies ? s.ts_family[slot] : 0u;
  if (oracle_sample == 1) {  // (O-FULL: two resolves + the compare - not FULL's cost)
    s.fv.gpu_ns += ns;
    ++s.fv.gpu_n;
    s.fv.gpu_max_ns = std::max(s.fv.gpu_max_ns, ns);
  } else if (oracle_sample == 2) {
    // (13.C: a transfer-check frame - neither FULL's cost nor the oracle's)
  } else {
    s.gpu_family_ns[family] += ns;
    ++s.gpu_family_n[family];
  }
  if (ns > kNdTaaOverBudgetNs) ++s.over5;
  // TAA DIRECT hang guard (nd_taa_direct_logic.h NdTaaDirectTrip): the legacy apply back, TAA stays on
  if (direct_sample && s.direct.trip.Note(ns, direct_sample == 2)) {
    const NdTaaDirectTrip& t = s.direct.trip;
    if (t.hard)
      NdLog(fmt::format("taa-direct: TRIPPED (hard): one sample {:.2f} ms > {:.0f} ms; legacy apply until "
                        "gta4_quest_taa_direct goes 0 -> 1",
                        double(ns) * 1e-6, double(t.hard_ns) * 1e-6));
    else
      NdLog(fmt::format("taa-direct: TRIPPED (slow): samples {:.2f} / {:.2f} / {:.2f} ms in a row > {:.2f} ms (floor {:.0f} "
                        "ms, median {:.2f} ms); legacy apply until gta4_quest_taa_direct goes 0 -> 1",
                        double(t.run_ns[0]) * 1e-6, double(t.run_ns[1]) * 1e-6, double(t.run_ns[2]) * 1e-6,
                        double(t.trip_limit_ns) * 1e-6, double(NdTaaDirectTrip::kSlowFloorNs) * 1e-6,
                        double(t.median_ns) * 1e-6));
  }
  // TAA LITE2: its pass time (the taa-lite2 line) and the direct form's guard (NdTaaFullGuard's policy - a trip moves
  // the frames to the fallback form for the cool-off, a 1 s hang for the launch; TAA stays on)
  if (family == 3) {
    TaaLite2Gpu& g = s.l2;
    g.gpu_ns += ns;
    ++g.gpu_n;
    g.gpu_max_ns = std::max(g.gpu_max_ns, ns);
    const uint8_t kind = g.ts_kind[slot];
    g.ts_kind[slot] = 0;
    if (NdTaaLite2GuardFeeds(family, kind != 0)) {
      g.dgpu_ns += ns;
      ++g.dgpu_n;
      const uint64_t now_note = NdNowNs();
      g.guard.slow_ns = s.trip.slow_ns;
      const bool was_blocked = g.guard.Blocked();  // (Note ignores a sample that completes while blocked)
      if (g.guard.Note(ns, uint8_t(kind - 1) == kNdTaaFgSampleExempt, now_note)) {
        if (g.guard.state == kNdTaaFgHang)
          NdLog(fmt::format("taa-lite2: TRIPPED (hard): {:.2f} ms > {:.0f} ms in one frame = a GPU hang: TAA LITE2 OFF "
                            "for this launch (TAA off, refused[tripped])",
                            double(ns) * 1e-6, double(g.guard.hang_ns) * 1e-6));
        else if (g.guard.state == kNdTaaFgFault)
          NdLog(fmt::format("taa-lite2: TRIPPED (hard): {:.2f} ms, repeated hard trips = guard fault: TAA LITE2 OFF "
                            "until TAA leaves LITE and comes back (TAA off, refused[tripped])",
                            double(ns) * 1e-6));
        else
          NdLog(fmt::format("taa-lite2: TRIPPED ({}): {:.2f} ms (limit {:.2f} ms): the direct form {} ({:.1f} s); the "
                            "fallback form runs meanwhile",
                            kNdTaaTripNames[g.guard.kind], double(ns) * 1e-6, double(g.guard.trip_limit_ns) * 1e-6,
                            kNdTaaFgNames[g.guard.state], g.guard.LeftS(now_note)));
      } else if (was_blocked &&
                 NdTaaLite2HardNote(g.guard, g.hang_off, false, ns, now_note) == kNdTaaL2HardHang) {
        // a > 1 s direct sample during the cool-off is still a hang
        NdLog(fmt::format("taa-lite2: TRIPPED (hard): a direct-form sample {:.2f} ms > {:.0f} ms completed during the "
                          "guard's {} = a GPU hang: TAA LITE2 OFF for this launch (TAA off, refused[tripped])",
                          double(ns) * 1e-6, double(g.guard.hang_ns) * 1e-6, kNdTaaFgNames[g.guard.state]));
      }
    } else {
      // the fallback form runs the same shader with no guard of its
      // own: > 1 s = the hang latch; > 100 ms = a hard trip of the LITE2 guard (3 in 120 s = fault: LITE2 off)
      const uint64_t now_fb = NdNowNs();
      const uint32_t hard = NdTaaLite2HardNote(g.guard, g.hang_off, true, ns, now_fb);
      if (hard == kNdTaaL2HardHang)
        NdLog(fmt::format("taa-lite2: TRIPPED (hard): a fallback-form sample {:.2f} ms > {:.0f} ms = a GPU hang: TAA "
                          "LITE2 OFF for this launch (TAA off, refused[tripped])",
                          double(ns) * 1e-6, double(g.guard.hang_ns) * 1e-6));
      else if (hard == kNdTaaL2HardFault)
        NdLog(fmt::format("taa-lite2: TRIPPED (hard): a fallback-form sample {:.2f} ms > {:.0f} ms, {} hard trips in "
                          "{:.0f} s = guard fault: TAA LITE2 OFF until TAA leaves LITE and comes back (TAA off, "
                          "refused[tripped])",
                          double(ns) * 1e-6, double(g.guard.hard_ns) * 1e-6, g.guard.HardInWindow(now_fb),
                          double(g.guard.fault_window_ns) * 1e-9));
      else if (hard == kNdTaaL2HardTrip)
        NdLog(fmt::format("taa-lite2: TRIPPED (hard): a fallback-form sample {:.2f} ms > {:.0f} ms (hard trip {} of {} "
                          "in {:.0f} s before a fault); the direct form {} ({:.1f} s)",
                          double(ns) * 1e-6, double(g.guard.hard_ns) * 1e-6, g.guard.HardInWindow(now_fb),
                          g.guard.fault_hard, double(g.guard.fault_window_ns) * 1e-9, kNdTaaFgNames[g.guard.state],
                          g.guard.LeftS(now_fb)));
    }
  } else {
    s.l2.ts_kind[slot] = 0;
  }
  // The guard without a per-launch latch (gta4_quest_taa_full_trip 0) takes the FULL family's samples only
  if (!s.full_legacy) {
    const uint8_t kind = s.ts_exempt[slot];
    const bool exempt = kind != kNdTaaFgSampleCounted;
    s.ts_exempt[slot] = 0;
    const uint64_t now_note = NdNowNs();
    if (family == 1 && s.fguard.Note(ns, kind == kNdTaaFgSampleExempt, now_note, kind == kNdTaaFgSampleSkip)) {
      // (the event lines start with "taa: TRIPPED (hard|slow)" as the legacy ones: quest/tools/m35/taa_gate.py drops a
      // window that has one; the 5 s line's tripped= column latches the trip for its window as well)
      const NdTaaFullGuard& g = s.fguard;
      s.fg_window_kind = g.kind;
      const double left = g.LeftS(now_note);
      if (g.state == kNdTaaFgHang)
        NdLog(fmt::format("taa: TRIPPED (hard): FULL NOT RUNNING: {:.2f} ms > {:.0f} ms in one frame = a GPU hang: FULL "
                          "off for this launch, TAA off -> on does not bring it back (refused[tripped])",
                          double(ns) * 1e-6, double(g.hang_ns) * 1e-6));
      else if (g.state == kNdTaaFgFault)
        NdLog(fmt::format("taa: TRIPPED (hard): FULL NOT RUNNING: {:.2f} ms > {:.0f} ms, {} hard trips in {:.0f} s = guard "
                          "fault: off until TAA is switched off and on (refused[tripped])",
                          double(ns) * 1e-6, double(g.hard_ns) * 1e-6, g.HardInWindow(now_note),
                          double(NdTaaFullGuard::kFaultWindowNs) * 1e-9));
      else if (g.kind == kNdTaaTripHard)
        NdLog(fmt::format("taa: TRIPPED (hard): FULL NOT RUNNING: {:.2f} ms > {:.0f} ms{} (hard trip {} of {} in {:.0f} s "
                          "before a fault); re-arm in {:.1f} s (refused[tripped])",
                          double(ns) * 1e-6, double(g.hard_ns) * 1e-6, exempt ? " on an exempt sample" : "",
                          g.HardInWindow(now_note), g.fault_hard, double(NdTaaFullGuard::kFaultWindowNs) * 1e-9, left));
      else
        NdLog(fmt::format("taa: TRIPPED (slow): FULL NOT RUNNING: samples {:.2f} / {:.2f} / {:.2f} ms in a row > {:.2f} "
                          "ms (floor {:.1f} ms, median {:.2f} ms, cap {:.0f} ms); re-arm in {:.1f} s (refused[tripped])",
                          double(g.run_ns[0]) * 1e-6, double(g.run_ns[1]) * 1e-6, double(g.run_ns[2]) * 1e-6,
                          double(g.trip_limit_ns) * 1e-6, double(g.slow_ns) * 1e-6, double(g.median_ns) * 1e-6,
                          double(g.limit_cap_ns) * 1e-6, left));
    }
  }
  // fix: LITE has no trip (RDR TaaPass has none; a single > 20 ms sample at loading / Guardian / focus loss latched
  // LITE off for the launch and brought QUALITY sharpening back while the menu said LITE).
  if (s.full_legacy && NdTaaLegacyTripFeeds(s.mode) && s.trip.Note(ns)) {
    if (s.trip.kind == kNdTaaTripHard)
      NdLog(fmt::format("taa: TRIPPED (hard): {:.2f} ms > {:.0f} ms in one frame (sample {} since TAA went on); TAA off "
                        "for this launch (refused[tripped])",
                        double(ns) * 1e-6, double(kNdTaaTripHardNs) * 1e-6, s.trip.samples));
    else
      NdLog(fmt::format("taa: TRIPPED (slow): {:.2f} ms, {} samples in a row > {:.1f} ms (floor {:.1f} ms, median "
                        "{:.2f} ms; sample {} since TAA went on); TAA off until it is switched off and on again "
                        "(refused[tripped])",
                        double(ns) * 1e-6, s.trip.slow, double(s.trip.trip_limit_ns) * 1e-6,
                        double(s.trip.slow_ns) * 1e-6, double(s.trip.median_ns) * 1e-6, s.trip.samples));
  }
}

// Device teardown (next to AppswRecRelease).
void Gta4NativeGraphicsSystem::TaaRelease() {
  taa_frame_ = false;
  taa_due_ = SIZE_MAX;
  if (!taa_) return;
  TaaState& s = *taa_;
  if (s.cam_wanted) quest_xr::TaaCameraWanted(false);
  quest_xr::SetTaaOn(false);
  if (s.stats_buf.buffer || s.stats_buf.memory) DestroyNativeUploadBuffer(s.stats_buf);
  TaaDirectRelease(s.direct);  // TAA DIRECT (the device idle)
  TaaFullDiagRelease(s.fdiag);  // FULL diag module
  TaaNfRelease();                   // TAA non-finite diagnostics (its own objects)
  TaaFp16Release(g_taa_fp16);       // FP16 probe (before the FULL objects whose layouts it used)
  TaaEyeRelease(s.device, s.eye_fuse);
  TaaLite2Release(s.l2);  // TAA LITE2 (its pipelines, history, apply image)
  TaaFullVRelease(s.fv);        // Exact variants + O-FULL (the shadow set too)
  if (s.oracle_buf.buffer || s.oracle_buf.memory) DestroyNativeUploadBuffer(s.oracle_buf);
  for (NativeUploadBuffer* b : {&s.s8_up, &s.s8_rd, &s.s8_lut})
    if (b->buffer || b->memory) DestroyNativeUploadBuffer(*b);
  if (s.device) {
    TaaDestroyResources();
    TaaDestroyLiteResources();
    const auto& dfn = s.device->functions();
    const VkDevice device = s.device->device();
    if (s.pool) dfn.vkDestroyDescriptorPool(device, s.pool, nullptr);  // (frees the sets)
    for (VkPipeline p : s.pipe)
      if (p) dfn.vkDestroyPipeline(device, p, nullptr);
    for (uint32_t pass = 0; pass < 3; ++pass) {
      if (s.layout[pass]) dfn.vkDestroyPipelineLayout(device, s.layout[pass], nullptr);
      if (s.set_layout[pass]) dfn.vkDestroyDescriptorSetLayout(device, s.set_layout[pass], nullptr);
      if (s.cs[pass]) dfn.vkDestroyShaderModule(device, s.cs[pass], nullptr);
    }
    if (s.sampler) dfn.vkDestroySampler(device, s.sampler, nullptr);
    if (s.sampler_nearest) dfn.vkDestroySampler(device, s.sampler_nearest, nullptr);
    if (s.qp) dfn.vkDestroyQueryPool(device, s.qp, nullptr);
  }
  taa_.reset();
}
