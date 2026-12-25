#include <algorithm>
#if defined(__ANDROID__)
// Frame -> head pose pairing (quest/xr).
#include "quest_head.h"
#include "quest_census.h"  // P2 diagnostics D1 (quest/xr/quest_census.h): FrameCameraTag
#include "quest_appsw_actors.h"  // AppSW actor / vehicle motion vectors (sub_8267D528 below)
#include "vr/gta4_water_rings.h"  // WATER RINGS 1224 (sub_8234A600 below)
#include "fade/fade_lut.h"  // SHORT FADE 1224 (QuestFadeOnPresent below)
#include "vr/gta4_vr_car_phone.h"
#include "vr/gta4_vr_player.h"   // ... PLAYER RIG: g_player_ped / PedPointer (which ped of the set is the player's)
#include "quest_m61.h"  // instrumentation: the timeline's guest_present stamp (quest/xr/xr_m61.inc)
#include "quest_menu.h"
#include "xr_sw_distance.h"
#include "xr_sw_script.h"
#include "xr_cutscene_logic.h"
#include "quest_hud.h"
#include "quest_hud_clean.h"
#include "quest_turn_diag.h"  // TDG turn diagnosis (quest/xr/xr_tdg.inc)
#include "xr_tdg_logic.h"
#include "quest_hitch.h"  // HCH hitch probe (quest/xr/xr_hitch.inc): the frame cut at the title Present
#include "vr/gta4_vr_refl_turn_logic.h"  // WATER REFL TURN (QuestSkipReflectionBuild below)
#include "cab256/cab256_logic.h"  // CAB256: INTERIOR REFL REUSE (phase 20 builder sub_82522FE0 below)
#include "stereo_api.h"
// gta4_quest_lean_state (quest/lean).
#include "lean_state_shared.h"
// CPU ceiling arm 1 (gta4_quest_m28_title_shskip): std-only logic, by the quest root include directory
// (gta4-recomp/CMakeLists.txt GTA4_QUEST_ROOT), as graphics_system.cpp includes it.
#include "m28/m28_ceiling.h"
#include "m28/m28_thold.h"  // T-hold slice 1 (title side below; renderer quest/m28/m28_thold.inc)
#include "m28/m28_thold_t3.h"  // T-hold T3 (the sun casters skip, section 13; TH shares it)
#include "vr/gta4_vr_carshadow_logic.h"  // gta4_quest_shadow_moving
#include "vr/gta4_vr_carblob_logic.h"  // gta4_quest_car_blob; gta4_sun_stagger_log.inc
#include "vr/gta4_vr_time_logic.h"  // VR TIME CHEAT (the weather update hook sub_8244A660 below)
#include "m28/sst_spread.h"  // The atlas redraw spread planner (gta4_sun_stagger.inc)
#include "deferred/nd_c1_live.h"  // C1 Sh2-Sh4 (title side: QuestC1Draw below; nd_c1_live.inc)
#include "title/nd_lum_decim.h"  // Lum-decim: DropResolve (SubmitNativeResolve below)
#include "title/nd_lum_native.h"  // Lum native: DropResolve / Tag (SubmitNativeResolve below)
#include "sdc/sdc_census.h"  // SDC stage 0: static model command census / ceiling (sub_821BB6D8 below)
#include "sdc/sdc_prog.h"        // SDC stage 1: the program of a static model's geometry (design W)
#include "sdc/sdc_sr0.h"         // SDC SR0: the census before the retained path (structure, live)
#include "sdc/sdc_item.h"        // SDC SR1 step 1: kModeItem (the shadow item table's switch)
#include "sdc/sdc_memo.h"        // SDC SR1 step 2a: the member proof memo's bits
#include "sdc/sdc_vis.h"         // SDC visibility census: the box-against-old-depth test
#include "sdc/sdc_vis_shared.h"  // ... and the renderer -> title depth channel (librexruntime)
#include "hiz/hiz_shared.h"      // HIZ CENSUS: the depth channel (quest/hiz/hiz_title.inc below)
#include "occl/occl_shared.h"    // OCCL 1224: the occluder tiles' channel (quest/occl/occl_title.inc below)
#include "rage/rage_static_shadow.h"  // The native static-draw reader in the shadow (sub_821BB6D8 below)
#include "rage/rage_static_fast.h"    // The fast reader (a cache per drawable), checked here
#include "m53/m53_exact.h"           // M53X exact split: g_on, the executor scope (TH shares it)
#include "cabin/q3s_cabin_exec.h"   // Q3S CABIN census (debug.gta4.q3s_cabin): mode, the G-list flag
#include "cabin/q3s_cabin_logic.h"  // ... and its pure logic (quest/cabin/q3s_cabin_title.inc below)
#include "sr3/sr3_template.h"         // The record template of a static draw, in the shadow
#include "sr3/sr3_consts.h"           // The constant banks of a static draw, in the shadow
#include "sr3/sr3_native.h"           // The native material path of a static drawable
#include "bake/bake_manifest.h"        // BAKE pilot step 2: the producer side of the lamp manifest
#include "bake/bake_producer.h"
#include <android/log.h>
#include <unistd.h>  // gettid (C1: the lean slots' owner thread)
#endif
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <xxhash.h>

#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

#include <rex/cvar.h>
#include <rex/diagnostics/policy.h>
#include <rex/graphics/gta4_native/anti_aliasing_policy.h>
#include <rex/graphics/gta4_native/supersampling_policy.h>
#include <rex/graphics/gta4_native/upscaling_policy.h>
#include <rex/graphics/video_mode_util.h>
#include <rex/graphics/gta4_native/light_trace_context.h>
#include "rex/graphics/gta4_native/phone_trace.h"
#include <rex/graphics/gta4_native/tv_trace.h>
#include <rex/graphics/gta4_native/fire_escape_trace.h>
#include <rex/graphics/gta4_native/shadow_distance_util.h>
#include <rex/graphics/gta4_native/surface_view.h>
#include <rex/graphics/gta4_native/title_commands.h>
#include <rex/graphics/gta4_native/temporal_commands.h>
#include "../../src/graphics/gta4_metal/temporal/projection.h"
#include "../../src/graphics/gta4_metal/temporal/history.h"
#include <rex/graphics/gta4_native/fusion_timecycle.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/ui/flags.h>
#include <rex/ui/window.h>

#include "gta4_init.h"
#include "gta4_gpu_pass_context.h"
#include "gta4_aspect_hooks.h"
#include "gta4_aspect_resolution.h"
#include "gta4_help_trace.h"
#include "gta4_font_selection_trace.h"
#include "gta4_draw_distance_policy.h"
namespace quest_xr { void ThreadRole(const char* role); }  // quest/xr/quest_xr.h

REXCVAR_DECLARE(uint32_t, gta4_shadow_map_base_size);
REXCVAR_DEFINE_UINT32(gta4_shadow_cascade_count, 0, "GTA IV/Graphics/Shadows",
                      "Directional shadow cascades (0 keeps the stock 5)")
    .range(0, 5)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DECLARE(double, gta4_shadow_distance_scale);
REXCVAR_DECLARE(double, gta4_shadow_distance_guard_factor);
REXCVAR_DECLARE(std::string, gta4_reflection_resolution);
REXCVAR_DECLARE(std::string, gta4_reflection_resolution_cap);
REXCVAR_DECLARE(std::string, gta4_mirror_reflection_resolution);
REXCVAR_DECLARE(std::string, gta4_water_reflection_resolution);
REXCVAR_DECLARE(std::string, gta4_environment_reflection_resolution);
REXCVAR_DECLARE(std::string, gta4_reflection_aa);
REXCVAR_DECLARE(std::string, gta4_reflection_capture_distance);
REXCVAR_DECLARE(std::string, gta4_native_upscaler);
REXCVAR_DECLARE(std::string, gta4_fsr1_quality);
REXCVAR_DEFINE_UINT32(gta4_output_height_cap, 0, "GTA IV/Graphics/Upscaling",
                      "Cap the game's output height (e.g. 720); the presenter scales that image "
                      "to the display. 0 keeps the display resolution")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DECLARE(std::string, gta4_aspect_ratio);
REXCVAR_DECLARE(bool, gta4_force_highest_lod);
REXCVAR_DECLARE(double, gta4_draw_distance_scale);
REXCVAR_DECLARE(double, gta4_draw_distance_dynamic_factor);
REXCVAR_DECLARE(double, gta4_quest_draw_distance);
REXCVAR_DECLARE(bool, gta4_dynamic_draw_distance);
REXCVAR_DECLARE(bool, gta4_modern_shaders);
REXCVAR_DECLARE(uint32_t, gta4_drawable_reference_limit);
REXCVAR_DEFINE_BOOL(gta4_native_pixel_snap_fonts, true, "GTA IV/Graphics/Text",
                    "Snap GTA IV font quads to native framebuffer pixels");
REXCVAR_DEFINE_BOOL(
    gta4_native_light_clear_x890_filler_flag, false, "GTA IV/Diagnostics",
    "Diagnostic-only removal of the authored filler-light flag from apartment bulb x890")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
// The render-thread hook fast path. Bits 0-5 only change how the hooks find out
// that a host-side predicate is false (cached or latched values, inline gates,
// global live counters in front of thread_local reads); guest memory and the
// submitted command stream are unchanged, and so are the diagnostics logs
// except the ungated "shadow-trace: heartbeat value=0" line (bit 2, sanctioned
// by the doc). Latched at every present (QuestHookFastpathOnPresent); 0 until
// the first present.
//   bit 0  IsNativeMode(): cache "native ABI confirmed"; the submit paths skip
//          only the constant ABI re-check (the graphics system pointer itself
//          is still loaded live and null-checked: Runtime::Shutdown resets it)
//   bit 1  diagnostics categories: latched mask instead of IsEnabled() calls
//   bit 2  inline probe gates (shadow-target trace, radar statistics,
//          temporal Draw, help-trace submissions) with out-of-line bodies
//   bit 3  global live counters in front of the cached-list capture and the
//          help execution thread_locals; selector trace scope order
//   bit 4  lazy fire-material snapshot
//   bit 5  reserved: the vector-font binding grouping (one TLS record, read
//          once per SetTexture) is structural and needs no gate
//   bit 6  (opt-in, not in the default) temporal Scope skipped while temporal
//          inputs were never enabled. Not a pure predicate change: a model
//          scope entered just before the first temporal Begin on another
//          thread would emit {0,0,0} instance fields in that frame. Safe where
//          temporal inputs are never requested (Quest: no TAA/FSR3/DLSS).
REXCVAR_DEFINE_UINT32(gta4_quest_hook_fastpath, 0x3F, "GTA IV/Graphics/Native Renderer",
                      "Render-thread hook fast path bits (0 native-mode cache, 1 diagnostics "
                      "mask, 2 inline probe gates, 3 capture/help live counters, 4 lazy fire "
                      "snapshot, 5 reserved, 6 opt-in temporal Scope skip while temporal inputs "
                      "were never enabled: only where TAA/upscalers are off); bits 0-5 keep "
                      "guest memory, commands and logs; 0 = old path")
    .range(0, 0x7F)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#if defined(__clang__) || defined(__GNUC__)
#define GTA4_HOOK_COLD __attribute__((noinline, cold))
#define GTA4_HOOK_NOINLINE __attribute__((noinline))
#else
#define GTA4_HOOK_COLD
#define GTA4_HOOK_NOINLINE
#endif

namespace {

using namespace rex::graphics::gta4_native;
using GuestFunction = void (*)(PPCContext&, uint8_t*);

// gta4_quest_hook_fastpath: see the cvar above.
enum : uint32_t {
  kHookFastNativeMode = 1u << 0,
  kHookFastDiagnostics = 1u << 1,
  kHookFastProbes = 1u << 2,
  kHookFastCaptureGates = 1u << 3,
  kHookFastLazyScopes = 1u << 4,
  kHookFastReserved5 = 1u << 5,  // vector-font grouping is structural
  kHookFastTemporalScope = 1u << 6,
  kHookFastAll = 0x7Fu,
};
// The cvar latched at present (relaxed loads compile to a plain ldr).
std::atomic<uint32_t> g_quest_hook_fastpath{0};
inline bool QuestHookFast(uint32_t bit) {
  return (g_quest_hook_fastpath.load(std::memory_order_relaxed) & bit) != 0;
}

// Bit 1: libmain's copy of the renderer's CachedDiagnosticsEnabled. The policy
// is configured once (rex::diagnostics::Configure rejects a different second
// policy), so the mask is latched at the first present after IsConfigured();
// until then (bit 31 clear) the policy is asked as before.
// g_quest_hook_diagnostics_effective is that mask while bit 1 is on, else 0
// (published together at present), so the hot gate is one load.
std::atomic<uint32_t> g_quest_hook_diagnostics_mask{0};
std::atomic<uint32_t> g_quest_hook_diagnostics_effective{0};
constexpr uint32_t kQuestHookDiagnosticsLatched = 0x80000000u;
static_assert(static_cast<std::size_t>(rex::diagnostics::Category::kCount) <= 31,
              "gta4_quest_hook_fastpath bit 1: the latched mask holds 31 categories");
inline bool QuestHookDiagnosticsEnabled(rex::diagnostics::Category category) {
  const uint32_t mask = g_quest_hook_diagnostics_effective.load(std::memory_order_relaxed);
  if (mask & kQuestHookDiagnosticsLatched) [[likely]]
    return ((mask >> uint32_t(category)) & 1u) != 0;
  return rex::diagnostics::IsEnabled(category);
}

// Bits 2/3, help trace (gta4_help_trace_hooks.inc). g_help_trace_raised is
// set (and never cleared) everywhere g_help_call, g_help_dcs or
// g_help_execution can become non-null/non-empty; g_help_execution_live counts
// the HelpExecute/HelpImmediate frames that currently hold a non-null
// g_help_execution (any thread). A thread always sees its own increments, so
// while either is zero this thread's g_help_execution is null.
std::atomic<bool> g_help_trace_raised{false};
std::atomic<uint32_t> g_help_execution_live{0};

constexpr uint32_t kOutOfMemory = 0x8007000E;
constexpr uint32_t kAlignedAllocationFreeFlags = 0x24800000;
constexpr uint32_t kFallbackAllocationFreeFlags = 0xB1800000;
constexpr uint32_t kVdGlobalDeviceImport = 0x8200078C;
constexpr uint32_t kStreamBufferBase = 12452;
constexpr uint32_t kStreamSizeBase = 1916;
constexpr uint32_t kStreamFetchBase = 1912;
constexpr uint32_t kIndexBufferOffset = 12428;
constexpr uint32_t kDepthStencilOffset = 12448;
constexpr uint32_t kRenderTargetBase = 3108;
constexpr uint32_t kTextureHandleBase = 12536;
constexpr uint32_t kTextureFetchBase = 1152;
constexpr uint32_t kResourceFenceOffset = 8;
constexpr uint32_t kResourceSizeMask = 0x0FFFFFFF;
constexpr uint32_t kLiveResourceFenceOffset = 10908;
constexpr uint32_t kPendingResourceMaskOffset = 10912;
constexpr uint32_t kCommandScratchSize = 4800;
constexpr uint32_t kCommandScratchHeadOffset = 13504;
constexpr uint32_t kCommandScratchWriteOffset = 13508;
constexpr uint32_t kCommandScratchEndOffset = 13512;
constexpr uint32_t kVertexDeclarationOffset = 11812;
constexpr uint32_t kLegacyVertexDeclarationOffset = 10456;
constexpr uint32_t kVertexDeclarationElementCountOffset = 0x18;
constexpr uint32_t kVertexDeclarationMaximumStreamOffset = 0x1C;
constexpr uint32_t kVertexDeclarationElementsOffset = 0x34;
constexpr uint32_t kVertexDeclarationMagic = 0x00100005;
constexpr size_t kVertexDeclarationDiagnosticLimit = 256;
constexpr uint32_t kUpCommandWriteOffset = 13428;
constexpr uint32_t kUpVertexDataOffset = 13432;
constexpr uint32_t kUpVertexWordCountOffset = 13440;
constexpr uint32_t kSubmittedFrameOffset = 16544;
// Derived from generated retail code and /tmp/calc_tv_trace_addresses.py.
// sub_82A467D8 copies the incoming 52-byte display descriptor into the device
// slot; sub_82A4F0E0 later presents that persisted slot from its worker path.
constexpr uint32_t kPersistedPresentTextureOffset = 14828;
constexpr uint32_t kPresentDescriptorSize = 52;
constexpr uint32_t kPresentFlag10941Offset = 10941;
constexpr uint32_t kPresentFlag10942Offset = 10942;
constexpr uint32_t kMainPresentCaller = 0x828BF4B0;
constexpr uint32_t kWorkerPresentCaller = 0x82A4F178;
constexpr uint32_t kTvMuteGlobal = 0x82CB27E5;
constexpr uint32_t kTvTracePresentBudget = 480;
// Four bounded game-side join records per traced Present. The budget was
// calculated by /tmp/calc_tv_trace_event_budget.py.
constexpr uint32_t kTvTraceEventBudget = 1920;
constexpr uint32_t kScriptRtResolveCaller = 0x828DA8E0;
constexpr uint32_t kDrawParameterVertexRangeOffset = 36;
constexpr uint32_t kDrawParameterStreamFlagsOffset = 40;
constexpr uint32_t kDrawParameterTileFlagsOffset = 48;
constexpr uint64_t kNativeDirtyMask16 = 0x000013A0001809E8;
constexpr uint64_t kNativeDirtyMask24 = 0x0040000880000000;
constexpr uint64_t kNativeDirtyMask32 = 0x0000000800080000;
constexpr uint32_t kReplayFetchStateOffset = 0x480;
// All 26 Xenos texture-fetch slots are six dwords each. Cached draw replay
// must restore the same stage span consumed by the native renderer.
constexpr uint32_t kReplayFetchStateSize = 0x270;
constexpr uint32_t kReplayShaderConstantsOffset = 0x780;
constexpr uint32_t kReplayShaderConstantsSize = 0x1E00;
// c8-c11, derived from kReplayShaderConstantsOffset + register * 16.
constexpr uint32_t kReplayVertexTransformConstantsOffset = 0x800;
constexpr uint32_t kReplayVertexTransformConstantsSize = 0x40;
// Offsets within CapturedDrawSnapshot::shader_constants. Calculated by
// /tmp/calc_cached_snapshot_offsets.py rather than by hand.
constexpr uint32_t kReplayVertexTransformSnapshotOffset = 0x80;
constexpr uint32_t kReplayVertexBooleansOffset = 0x2780;
constexpr uint32_t kReplayPixelBooleansOffset = 0x2790;
constexpr uint32_t kReplayFixedStateOffset = 0x28A0;
constexpr uint32_t kReplayFixedStateSize = 0x8FC;
constexpr uint32_t kDeferredWidthGlobal = 0x83016B1C;
constexpr uint32_t kDeferredHeightGlobal = 0x83016B20;
constexpr uint32_t kDeferredOutputsGlobal = 0x83016B24;
constexpr uint32_t kDeferredAliasGlobal = 0x83016B44;
constexpr uint32_t kDeferredDeviceGlobal = 0x831C22A4;
// Created by sub_828BF280 and bound by sub_828BF8A8 for the forward path.
constexpr uint32_t kPrimaryDepthSurfaceGlobal = 0x831C23B0;
constexpr uint32_t kDeferredPhaseMarkerEndGlobal = 0x82AA858C;
constexpr uint32_t kDeferredPhaseMarkerBeginGlobal = 0x82AA8588;
constexpr uint32_t kDeferredPhaseTailGlobal = 0x82D475D0;
constexpr uint32_t kDeferredPhaseBeginReturnAddress = 0x824F51C0;
constexpr uint32_t kEaaParameterUploadReturnAddress = 0x822D07E0;
constexpr uint32_t kDeferredResolutionSetupReturnAddress = 0x824F8028;
constexpr uint32_t kVideoGlobalsReadyReturnAddress = 0x828C0C70;
constexpr uint32_t kPrimaryVideoWidthGlobal = 0x82B0B454;
constexpr uint32_t kPrimaryVideoHeightGlobal = 0x82B0B458;
constexpr uint32_t kSecondaryVideoWidthGlobal = 0x82B0B45C;
constexpr uint32_t kSecondaryVideoHeightGlobal = 0x82B0B460;
constexpr uint32_t kHighestLodDrawableOffset = 0x40;
constexpr uint32_t kDefaultLodBlendGlobal = 0x82000A34;
constexpr uint32_t kDistanceScaleOutputGlobal = 0x82A931B4;
constexpr uint32_t kDistanceScaleInputGlobal = 0x82A931BC;
constexpr uint32_t kGuestTimeStepGlobal = 0x82B06FF8;
constexpr uint32_t kCurrentViewportGlobal = 0x831C2200;
constexpr uint32_t kPostFxTimecycleIndexGlobal = 0x82B307A4;
constexpr uint32_t kPostFxTimecycleStride = 0xF0;
constexpr uint32_t kPostFxDirectionalMotionBlurLengthOffset = 0x168;
// Verified in the generated sub_8266F7D8 and sub_821B5B20 implementations.
// The worker flips the index after a submitted command batch, and the cloud
// callback reads the selected 528-byte slot at the offsets below.
constexpr uint32_t kCloudDoubleBufferIndexGlobal = 0x82B307A4;
constexpr uint32_t kCloudDoubleBufferProducerIndexGlobal = 0x82B307A0;
constexpr uint32_t kCloudDoubleBufferBase = 0x82D41C40;
constexpr uint32_t kCloudDoubleBufferStride = 528;
// sub_8266F7D8 loads the global sky pointer from 0x830BB03C. The embedded
// procedural-cloud object starts at sky+0x240 and holds its SkyhatPerlinNoise
// backing pointer at +0x44 (constructed by sub_827D4268).
constexpr uint32_t kCloudSkyObjectGlobal = 0x830BB03C;
constexpr uint32_t kCloudProceduralObjectOffset = 0x240;
constexpr uint32_t kCloudProceduralBackingPointerOffset = 0x44;
constexpr uint32_t kCloudProceduralBackingVtable = 0x8207B630;
constexpr std::array<uint32_t, 8> kCloudSkyProceduralFieldOffsets = {0x40,  0x50,  0x54,  0xB4,
                                                                     0x194, 0x1E4, 0x268, 0x26C};
constexpr std::array<uint32_t, 2> kCloudProceduralFieldOffsets = {0x28, 0x2C};
constexpr std::array<uint32_t, 7> kCloudProceduralBackingFieldOffsets = {0x10, 0x14, 0x18, 0x1C,
                                                                         0x20, 0x24, 0x28};
// Xbox generated code proves these float reads. FusionFix's named PC layout
// cross-reference identifies them as SkyLightMultiplier, CloudWarp,
// DetailNoiseOffset, unknown_200, and SkyBrightness respectively.
constexpr std::array<uint32_t, 5> kCloudConsumedFieldOffsets = {36, 356, 436, 512, 516};
constexpr std::array<uint32_t, 6> kCloudClockGlobals = {0x82DF3918, 0x82DF391C, 0x82DF3924,
                                                        0x82DF3928, 0x82DF392C, 0x82DF3930};
constexpr uint32_t kMaximumEnvironmentalContextIndex = 8;
constexpr uint32_t kViewportCameraPositionOffset = 0x70;
constexpr uint32_t kViewportViewProjectionOffset = 0x100;
constexpr uint32_t kViewportViewInverseOffset = 0x140;
constexpr uint32_t kViewportViewOffset = 0x180;
constexpr uint32_t kViewportProjectionOffset = 0x1C0;
// sub_82670840 uploads the sky shader's SunDirection handle (constructed by
// sub_8266FD88 at shader-parameter object +0x14) from sky state +0x90, and its
// SunColor handle (+0x24) from sky state +0x1C0.
constexpr uint32_t kSkySunDirectionOffset = 0x90;
constexpr uint32_t kSkySunColorOffset = 0x1C0;
constexpr uint32_t kOriginalShadowMapBaseSize = 256;
constexpr uint32_t kOriginalDrawableReferenceLimit = 13000;
constexpr uint32_t kPointShadowCacheBaseMultiplier = 8;
constexpr uint32_t kShadowQualityTable = 0x82C595C0;
constexpr uint32_t kShadowQualityContextStride = 0x100;
constexpr uint32_t kShadowQualityRangeOffset = 0x14;
// Directional cascade count (stock 5) in each shadow quality context.
constexpr uint32_t kShadowQualityCascadeOffset = 0x08;
// Native rendering consumes the resource descriptors, not their Xbox GPU
// backing allocation. Keep the guest allocation at the API-valid minimum and
// patch only the descriptor extents after the trusted D3D constructor returns.
// This prevents host-resolution display resources from exhausting the guest
// physical heap without introducing an EDRAM buffer or tile emulation.
constexpr uint32_t kNativeBackingWidth = 1;
constexpr uint32_t kNativeBackingHeight = 1;
constexpr uint32_t kOriginalRenderTargetWidth = 1280;
constexpr uint32_t kOriginalRenderTargetHeight = 720;
constexpr uint32_t kResourcePackedDimensionsOffset = 0x24;
constexpr uint32_t kResourceNonDimensionMask = 0x00000007;
constexpr uint32_t kTextureDimensionFieldMask = 0x00001FFF;
constexpr uint32_t kTextureNonDimensionMask = 0xFC000000;
constexpr uint32_t kDeferredWrapperPhysicalWidthOffset = 44;
constexpr uint32_t kDeferredWrapperPhysicalHeightOffset = 46;
constexpr uint32_t kDeferredWrapperLogicalWidthOffset = 52;
constexpr uint32_t kDeferredWrapperLogicalHeightOffset = 54;
constexpr uint32_t kDeferredWrapperSurfaceOffset = 64;
constexpr uint32_t kDeferredWrapperTextureOffset = 72;
constexpr std::array<uint32_t, 9> kDeferredFullSizeWrapperGlobals = {
    0x83016B24, 0x83016B28, 0x83016B2C, 0x83016B30, 0x83016B34,
    0x83016B38, 0x83016B3C, 0x83016B40, 0x83016B48,
};
// The deferred phase renders depth into the title-owned multisampled
// gbuffer-z-aa wrapper. outputs[3] is its resolved sampled-depth wrapper, not
// the attachment that carries the current depth state.
constexpr uint32_t kDeferredDepthAaWrapperGlobal = 0x83016B40;
constexpr uint32_t kDeferredHizRestoreWrapperGlobal = 0x83016B4C;
// sub_824F4730 constructs these with sub_828D9620 / sub_828D9768.
// They use the packed-depth alias layout, not the render-target layout above.
constexpr uint32_t kDeferredGbufferZWrapperGlobal = 0x83016B30;
constexpr std::array<uint32_t, 2> kDeferredPackedDepthAliasGlobals = {0x83016B50,
                                                                   0x83016B54};
constexpr uint32_t kDeferredPackedDepthAliasVtable = 0x8209612C;
constexpr uint32_t kDeferredPackedDepthAliasTextureOffset = 24;
constexpr uint32_t kDeferredPackedDepthAliasWidthOffset = 28;
constexpr uint32_t kDeferredPackedDepthAliasHeightOffset = 30;
constexpr uint64_t kDeferredPackedDepthAliasTraceSetupLimit = 16;
constexpr uint32_t kDeferredOriginalRectangleCount = 3;
constexpr uint32_t kDeferredNativeRectangleCount = 1;
constexpr uint32_t kDeferredPhaseMarkerLimit = 128;
constexpr uint32_t kExteriorReflectionProjectionReturnAddress = 0x82522644;

struct PendingDrawPrimitiveUp {
  uint32_t device = 0;
  uint32_t primitive_type = 0;
  uint32_t vertex_count = 0;
  uint32_t stride = 0;
  uint32_t vertex_data = 0;
  uint32_t vertex_data_size = 0;
  NativeDirtyState dirty_state{};
  bool quest_source_skipped = false;  // Not captured at commit
};

struct CapturedSunPayload {
  std::array<float, 4> direction{};
  std::array<float, 4> color{};
  std::array<float, 4> azimuth_color_height{};
  std::array<float, 4> azimuth_east_strength{};
  std::array<float, 4> sky_color_exposure{};
  bool sky_valid = false;
  bool direction_valid = false;
  bool color_valid = false;
};

thread_local CapturedSunPayload g_captured_sun_payload;
// At night (the sky's sun below the horizon) the title's directional shadow
// range is cut to almost nothing, so the title culls every sun-shadow caster
// itself and submits no shadow draws (they cost the game thread ~1100-2150
// command captures a frame at the docks). The renderer only clears the map at
// night (gta4_quest_shadow_update / _night_sun_z), and night captures with and
// without the map showed no difference.
std::atomic<float> g_quest_sun_height{2.0f};  // z of the unit sun direction, 2 = unknown
std::atomic<bool> g_quest_shadow_night{false};
constexpr float kQuestNightShadowRange = 0.5f;
// gta4_quest_shadow_stats, measurement only: refreshed from the cvar once per
// present. While on, the sky hook also publishes the world-space (Z-up) sun
// direction for the shadow-caster statistics.
std::atomic<bool> g_quest_shadow_stats{false};
std::array<std::atomic<float>, 3> g_quest_shadow_sun{};
std::atomic<bool> g_quest_shadow_sun_valid{false};
// Radar (retail phase 2) draws replayed from cached command lists (radar-stats).
std::atomic<uint32_t> g_quest_radar_replayed{0};

// Extended values follow the same per-view modifier calls and publication slots
// as the retail 528-byte timecycle records. Never extend guest allocations.
struct FusionCycleCapture {
  uint32_t destination = 0;
  FusionTimecycle values{};
  bool valid = false;
  std::unordered_map<uint32_t, FusionTimecycle> temporary_modifiers;
};
thread_local FusionCycleCapture* g_fusion_cycle_capture = nullptr;
struct PublishedFusionCycle { FusionTimecycle values{}; bool valid = false; };
std::mutex g_fusion_cycle_mutex;
std::array<PublishedFusionCycle, 2> g_fusion_cycles{};


thread_local PendingDrawPrimitiveUp g_pending_draw_primitive_up;
thread_local uint32_t g_native_deferred_target_width = 0;
thread_local uint32_t g_native_deferred_target_height = 0;
struct NativePublishedResolution {
  uint32_t render_width = kOriginalRenderTargetWidth;
  uint32_t render_height = kOriginalRenderTargetHeight;
  uint32_t display_width = kOriginalRenderTargetWidth;
  uint32_t display_height = kOriginalRenderTargetHeight;
};

// Video graph setup and presentation may execute on different guest threads.
// Publish their shared resolution as one coherent record rather than keeping
// independent thread-local copies that leave the presentation thread at the
// original 1280x720 defaults.
std::mutex g_native_resolution_mutex;
NativePublishedResolution g_native_resolution;
std::atomic<uint32_t> g_native_supersampling_effective_factor{1u};
thread_local uint32_t g_last_title_depth_wrapper = std::numeric_limits<uint32_t>::max();
thread_local uint32_t g_last_title_depth_surface = std::numeric_limits<uint32_t>::max();
// structural, not gated; gta4_quest_hook_fastpath bit 5 is reserved: the
// vector-font binding is one trivial thread_local record (was three
// thread_locals, one dynamic TLS resolution each per access); its values and
// scoping are unchanged.
struct VectorFontBindingState {
  uint32_t id = 0;
  uint32_t owner = 0;
  uint32_t outer_stage = 0;
};
thread_local VectorFontBindingState g_vector_font;
std::atomic<uint32_t> g_last_present_frontbuffer{0};
std::atomic<uint64_t> g_indexed_draw_invocation_id{0};
std::atomic<uint64_t> g_vector_font_owner_trace_count{0};
std::atomic<uint64_t> g_vector_font_texture_trace_count{0};
std::atomic<uint64_t> g_vector_font_rectangle_trace_count{0};
std::atomic<bool> g_tv_watching{false};
std::atomic<uint64_t> g_tv_session_id{0};
std::atomic<uint64_t> g_tv_present_id{0};
std::atomic<uint32_t> g_tv_trace_present_remaining{0};
std::atomic<uint32_t> g_tv_trace_event_remaining{0};
std::atomic<uint64_t> g_tv_script_event_sequence{0};
std::atomic<uint64_t> g_tv_last_movie_sequence{0};
std::atomic<uint64_t> g_tv_last_rect_sequence{0};
std::atomic<uint64_t> g_tv_last_bink_sequence{0};
std::atomic<uint32_t> g_tv_last_bink_result{0};
thread_local bool g_tv_final_path_active = false;
thread_local uint32_t g_tv_final_resolve_count = 0;
thread_local uint64_t g_tv_final_sequence = 0;

bool ConsumeTvPresentTraceBudget() {
  uint32_t remaining = g_tv_trace_present_remaining.load(std::memory_order_relaxed);
  while (remaining &&
         !g_tv_trace_present_remaining.compare_exchange_weak(
             remaining, remaining - 1, std::memory_order_relaxed, std::memory_order_relaxed)) {}
  return remaining != 0;
}

bool ConsumeTvEventTraceBudget() {
  uint32_t remaining = g_tv_trace_event_remaining.load(std::memory_order_relaxed);
  while (remaining &&
         !g_tv_trace_event_remaining.compare_exchange_weak(
             remaining, remaining - 1, std::memory_order_relaxed, std::memory_order_relaxed)) {}
  return remaining != 0;
}

const char* TvPresentOriginName(uint32_t origin) {
  switch (origin) {
    case 1:
      return "main";
    case 2:
      return "worker";
    default:
      return "other";
  }
}



struct VectorFontOwnerBinding {
  uint32_t owner_slot;
  uint32_t logical_font_id;
};

// sub_821F6098 initializes these owners in the retail order font1, font3,
// then the conditionally loaded font2. The owner is not itself the D3D texture
// handle: sub_828E0048 obtains that handle through the owner's virtual method.
constexpr std::array<VectorFontOwnerBinding, 3> kVectorFontOwnerBindings = {{
    {0x82B99B9C, 1},
    {0x82B99D90, 3},
    {0x82B99F84, 2},
}};

uint32_t LoadU32(uint8_t* base, uint32_t address);

uint32_t IdentifyVectorFontOwner(uint8_t* base, uint32_t owner) {
  if (!owner) {
    return 0;
  }
  for (const auto& binding : kVectorFontOwnerBindings) {
    if (LoadU32(base, binding.owner_slot) == owner) {
      return binding.logical_font_id;
    }
  }
  return 0;
}

class ScopedVectorFontBinding final {
 public:
  ScopedVectorFontBinding(uint32_t logical_font_id, uint32_t owner, uint32_t outer_stage) {
    VectorFontBindingState& binding = g_vector_font;
    previous_ = binding;
    binding = {logical_font_id, owner, outer_stage};
  }

  ~ScopedVectorFontBinding() { g_vector_font = previous_; }

 private:
  VectorFontBindingState previous_;
};

struct CapturedDrawSnapshot {
  std::array<uint8_t, kReplayFetchStateSize> fetch_state{};
  std::array<uint8_t, kReplayShaderConstantsSize> shader_constants{};
  std::array<uint8_t, sizeof(uint32_t)> vertex_booleans{};
  std::array<uint8_t, sizeof(uint32_t)> pixel_booleans{};
  std::array<uint8_t, kReplayFixedStateSize> fixed_state{};
  bool valid = false;
};

struct CapturedNativeCommand {
  std::shared_ptr<FireTraceContext> fire_capture;
  CommandType type = CommandType::kPresent;
  uint32_t selector_mask = 0;
  std::vector<uint8_t> bytes;
  std::vector<uint8_t> payload;
  CapturedDrawSnapshot draw_snapshot;
  std::shared_ptr<PhoneTraceContext> phone_capture;
  bool draw_diagnostic_valid = false;
  uint32_t capture_frame = 0;
  uint32_t capture_device = 0;
  uint32_t capture_build_object = 0;
  uint32_t capture_command_ordinal = 0;
  uint32_t capture_vertex_shader = 0;
  uint32_t capture_pixel_shader = 0;
  uint32_t capture_vertex_declaration = 0;
  uint32_t capture_index_buffer = 0;
  uint64_t capture_constants_hash = 0;
  uint64_t capture_transform_hash = 0;
  std::array<uint32_t, 16> capture_transform{};
};

struct CachedNativeCommandList {
  std::vector<CapturedNativeCommand> commands;
};

struct ActiveNativeCommandCapture {
  uint8_t* base = nullptr;
  uint32_t build_object = 0;
  uint32_t selector_mask = 0;
  std::vector<CapturedNativeCommand> commands;
};

thread_local ActiveNativeCommandCapture g_active_native_capture;
// gta4_quest_hook_fastpath bit 3: "a cached command list is being built on this
// thread" lives in its own trivial thread_local (no dynamic-initialization
// guard, unlike the record with the vector above), and g_native_capture_live
// counts the threads where it is true: sub_828C01E0 adds one only on this
// thread's inactive->active transition, sub_828C0338 removes
// it. A thread always sees its own increment, so while the counter is zero no
// capture is active on the calling thread; a non-zero counter (any thread)
// just takes the thread_local read.
thread_local bool t_native_capture_active = false;
std::atomic<uint32_t> g_native_capture_live{0};
inline bool NativeCaptureActive() {
  if (QuestHookFast(kHookFastCaptureGates) &&
      !g_native_capture_live.load(std::memory_order_relaxed)) [[likely]] {
    return false;
  }
  return t_native_capture_active;
}
// Count-gate self-check, called where this thread's capture is active: the
// counter must then be non-zero (it includes this thread's own increment).
GTA4_HOOK_COLD void QuestCaptureCountCheck(const char* where) {
  if (g_native_capture_live.load(std::memory_order_relaxed)) return;
  static std::atomic<bool> reported{false};
  if (!reported.exchange(true, std::memory_order_relaxed))
    REXLOG_WARN("gta4-hook-fastpath: capture active with a zero live counter at {} "
                "(count gate broken)", where);
}
std::mutex g_cached_native_command_lists_mutex;
std::unordered_map<uint32_t, std::shared_ptr<const CachedNativeCommandList>>
    g_cached_native_command_lists;

// plan step 1, reflections: skip the water/environment reflection phases at the
// source on the frames the reflection interval keeps the previous reflection. The
// game still runs the phases (guest state, dirty bits and resolve side effects
// stay as they are), but their draws, clears and resolves are not captured, so
// capture, worker and recorder do no work for them. The decision is made once per
// frame at present (QuestSourceSkipOnPresent) and travels to the recorder in the
// PresentCommand. Off: nothing changes.
REXCVAR_DEFINE_BOOL(gta4_quest_phase_skip_source, false, "GTA IV/Graphics/Reflections",
                    "Skip the water/environment reflection phases at the source (not captured) on "
                    "the frames gta4_native_water/environment_reflection_interval keep the "
                    "previous reflection, instead of dropping them in the recorder")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// game_side#1: the game does not build the water (17) and environment (19)
// reflection draw lists at all on the frames the reflection interval keeps the
// previous reflection, so the render thread executes nothing for them (no DCs,
// no D3D calls, no capture). The decision is made where the lists are built
// (sub_8244E688 / sub_82522DB8 hooks), one per frame per family by the
// recorder's rule frame % interval != 0, on the game's own build-frame count.
// The recorder does not decide again: each present is tagged with the families
// whose list did not execute in that frame (kept frames), so it drops exactly
// what it drops today on a kept frame (reflection-target stragglers outside
// lists 17/19) and nothing on a refresh frame; the source skip stays idle, so
// this supersedes gta4_quest_phase_skip_source. Unlike the recorder's own skip,
// diagnostic or capture frames are not exempt (they may show a kept
// reflection). Off: nothing changes.
REXCVAR_DEFINE_BOOL(gta4_quest_phase_skip_build, false, "GTA IV/Graphics/Reflections",
                    "Do not build the water/environment reflection draw lists in the game on the "
                    "frames gta4_native_water/environment_reflection_interval keep the previous "
                    "reflection (supersedes gta4_quest_phase_skip_source; diagnostic frames are "
                    "not exempt); logcat phase-skip-build:")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// Validation counters for gta4_quest_phase_skip_build, count
// only: reflection-target draws/clears/resolves outside lists 17/19 on kept
// frames ("outside="), and which phase emits the one-shot lighting DC of
// sub_822AFBB0 (works with the build skip on or off, for the comparison).
REXCVAR_DEFINE_BOOL(gta4_quest_phase_skip_build_check, false, "GTA IV/Graphics/Reflections",
                    "Count-only checks for gta4_quest_phase_skip_build: reflection-target commands "
                    "outside the reflection lists on kept frames, and the phase that emits the "
                    "one-shot lighting DC; logcat phase-skip-build-check:")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// With gta4_quest_phase_skip_build, refresh the environment reflection on the frames the water reflection is
// kept (its build-frame count starts one later), so the heavy refresh frames alternate instead of aligning.
// Changes which frames refresh (not the reference pattern). Default off.
// RDR1-level default:
REXCVAR_DEFINE_BOOL(gta4_quest_phase_skip_build_stagger, true, "GTA IV/Graphics/Reflections",
                    "With gta4_quest_phase_skip_build: offset the environment reflection refresh "
                    "by one frame from the water reflection refresh")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// CAB256 (quest/cab256/cab256_logic.h): INTERIOR REFL REUSE. With
// gta4_quest_phase_skip_build: phase 20 (interior reflection, builder sub_82522FE0) is not built on the frames phase 19
// (environment reflection) was not built - both draw into REFLECTION_MAP, whose draws / clears / resolves the recorder
// drops on such a kept frame anyway. Plus a fresh refresh on an interior start / camera cut / new phase object.
// VR menu GRAPHICS > INTERIOR REFL REUSE (key interior_refl, default ON) writes it at startup either way. Off: today.
REXCVAR_DEFINE_BOOL(gta4_quest_interior_refl_reuse, false, "GTA IV/Graphics/Reflections",
                    "With gta4_quest_phase_skip_build: do not build the interior reflection (phase 20) on the frames "
                    "the environment reflection (phase 19) keeps the previous map; logcat interior-refl-reuse:")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// CAB256: the cvar (refreshed at every present), the fault latch (render thread sets, cleared when the cvar goes off),
// the phase-19 decision of this build frame for phase 20 (quest_cab256::MakeToken: the Token + the frame's view serial,
// main thread), counters since the last 5 s line: phase 20 calls [built, reused, gate off, other id], forced refreshes
// [cut, gate, object], stale phase-19 skips (a skip token from an earlier frame: built), the reuse counter (pending).
std::atomic<bool> g_cab_on{false}, g_cab_fault{false};
std::atomic<uint64_t> g_cab_token{0};
std::atomic<uint32_t> g_cab_pending{0}, g_cab_stale{0};
std::array<std::atomic<uint32_t>, 4> g_cab_calls{};
std::array<std::atomic<uint32_t>, 3> g_cab_forced{};
// Refreshed at every present from the cvars (QuestBuildSkipOnPresent); read
// where the lists are built. Intervals: water in bits 0..15, environment 16..31.
std::atomic<bool> g_quest_build_skip_on{false};
std::atomic<bool> g_quest_build_skip_stagger{false};
std::atomic<uint32_t> g_quest_build_skip_intervals{0};
// Build-frame count per family (0 water, 1 environment), lists built/skipped.
std::array<std::atomic<uint32_t>, 2> g_quest_build_skip_frames{};
std::array<std::array<std::atomic<uint32_t>, 2>, 2> g_quest_build_skip_counts{};
// Lists skipped by the build side and not yet matched to a present (main
// thread adds, the present consumes one per kept frame).
std::array<std::atomic<uint32_t>, 2> g_quest_build_skip_pending{};
// WATER REFL TURN (quest/vr/gta4_vr_refl_turn_logic.h): water lists built only because the rendered view turned more
// than the threshold since the last water refresh (counted in built too); the turn of the last kept list.
std::atomic<uint32_t> g_quest_build_turn_forced{0}, g_quest_build_turn_nowater{0};
// FREEZE (tests only): debug.gta4.water_freeze 1 = keep the water reflection on every frame (no interval
// refresh, no turn rebuild) - the warp's device oracle (a kept capture shown at a known turn).
std::atomic<bool> g_quest_water_freeze{false};
// gta4_quest_phase_skip_build_check: g_quest_build_check = the cvar (lighting
// DC hook), g_quest_build_check_outside = cvar && build skip on (draw hooks).
std::atomic<bool> g_quest_build_check{false}, g_quest_build_check_outside{false};
// Reflection-target commands outside lists 17/19 since the last present,
// [family][draw, clear, resolve].
std::array<std::array<std::atomic<uint32_t>, 3>, 2> g_quest_build_outside_pending{};
// One-shot lighting DC emissions since the last present, by build phase slot.
std::array<std::atomic<uint32_t>, gta4::gpu_pass::kQuestPhaseSlots> g_quest_lighting_dc_phase{};
bool QuestBuildSkipOnPresent(uint32_t& build_tag);
// T3, gta4_quest_fast_submit: every captured-or-not title command used to walk
// four wrappers (fire -> TV -> phone trace -> gpu_pass) before reaching
// SubmitTitleCommand, each re-testing its own config. While none of them can
// change the command (g_native_trace_armed == 0) the command goes straight to
// SubmitTitleCommand with the same ABI, bytes and size, which is exactly where
// the wrappers end up when they are inactive. The fire, TV and phone traces
// only exist when their REX_GTA4_* environment switch is set (static configs),
// so any trace switch keeps the flag armed for the whole run: every trace
// window, its first and last frame included, takes the old path. The dynamic
// gpu_pass inputs (temporal inputs, phase statistics, profiler diagnostics) are
// re-read at every present; temporal inputs also arm the flag the moment they
// turn on. Off: the old chain, unchanged.
REXCVAR_DEFINE_BOOL(gta4_quest_fast_submit, false, "GTA IV/Graphics/Native Renderer",
                    "Submit title commands straight to the renderer while no diagnostic trace "
                    "or gpu-pass envelope is active (same commands, fewer wrapper layers)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// Non-zero: take the full submit chain. Bits: 1 cvar off / not refreshed yet,
// 2 fire/TV/phone trace switch set, 4 phase statistics, 8 gpu_pass envelopes
// (temporal inputs, REX_GTA4_GPU_PASS_MARKERS, profiler diagnostics). Starts
// armed until the first present refresh (QuestRefreshNativeTraceArmed).
enum : uint32_t {
  kNativeTraceArmedOff = 1,
  kNativeTraceArmedTraces = 2,
  kNativeTraceArmedPhaseStats = 4,
  kNativeTraceArmedGpuPass = 8,
};
std::atomic<uint32_t> g_native_trace_armed{kNativeTraceArmedOff};
// Commands that took the direct path / the full chain while the cvar was on
// (logged every ~5 s by QuestStatsOnPresent as "fast-submit:"). Per thread, so
// counting costs no shared atomic RMW per command; only the Present thread's
// counts are logged (it submits nearly all commands; QuestRefreshNativeTraceArmed
// runs there), the few submitted from other threads are not counted.
thread_local uint64_t t_quest_fast_submits = 0, t_quest_slow_submits = 0;
// Reflection targets by family (0 water, 1 environment): color surface, depth
// surface, color texture. Written when the title creates them (sub_828DC7F0).
enum QuestReflectionTargetSlot : uint32_t {
  kQuestReflectionColorSurface,
  kQuestReflectionDepthSurface,
  kQuestReflectionColorTexture,
  kQuestReflectionTargetSlots,
};
std::array<std::array<std::atomic<uint32_t>, kQuestReflectionTargetSlots>, 2>
    g_quest_reflection_targets{};
// Commands not captured since the last present, as in PresentCommand::quest_source_dropped.
std::array<std::atomic<uint32_t>, 4> g_quest_source_dropped{};
// kQuestSourceSkip* family bits the source actually dropped since the last present.
std::atomic<uint32_t> g_quest_source_applied{0};

const std::array<std::atomic<uint32_t>, kQuestReflectionTargetSlots>* QuestSourceSkipTargets() {
  const uint32_t bit = gta4::gpu_pass::quest_source_skip;
  // A cached command list being built must keep every command: its replays
  // run in other frames.
  if (!bit || NativeCaptureActive()) return nullptr;
  return &g_quest_reflection_targets[bit == kQuestSourceSkipWater ? 0 : 1];
}

// gta4_quest_phase_skip_build_check, count only: a draw, clear (kind 1) or
// resolve (kind 2) outside lists 17/19 that hits a reflection family's targets
// (the same tests as below). Kept per family until the present, which keeps the
// count only for the families it tags as kept.
void QuestBuildCheckOutside(uint32_t kind, uint32_t color_or_source, uint32_t depth,
                            uint32_t destination_texture) {
  const uint32_t phase = gta4::gpu_pass::quest_phase;
  if (phase == 17 || phase == 19) return;
  for (uint32_t family = 0; family < 2; ++family) {
    const auto& targets = g_quest_reflection_targets[family];
    if ((color_or_source &&
         color_or_source == targets[kQuestReflectionColorSurface].load(std::memory_order_relaxed)) ||
        (depth && depth == targets[kQuestReflectionDepthSurface].load(std::memory_order_relaxed)) ||
        (destination_texture &&
         destination_texture == targets[kQuestReflectionColorTexture].load(std::memory_order_relaxed))) {
      g_quest_build_outside_pending[family][kind].fetch_add(1, std::memory_order_relaxed);
    }
  }
}

// Draw or clear: dropped when it renders into the skipped family's color or
// depth target, the same test the recorder's skip applies to the snapshot of
// the bound targets (reflection_for_command).
bool QuestSourceSkipDraw(uint8_t* base, uint32_t device, bool clear = false) {
  if (g_quest_build_check_outside.load(std::memory_order_relaxed) && device) {
    QuestBuildCheckOutside(clear ? 1 : 0, LoadU32(base, device + kRenderTargetBase * sizeof(uint32_t)),
                           LoadU32(base, device + kDepthStencilOffset), 0);
  }
  const auto* targets = QuestSourceSkipTargets();
  if (!targets || !device) return false;
  const uint32_t color = LoadU32(base, device + kRenderTargetBase * sizeof(uint32_t));
  const uint32_t depth = LoadU32(base, device + kDepthStencilOffset);
  if (!((color && color == (*targets)[kQuestReflectionColorSurface].load(std::memory_order_relaxed)) ||
        (depth && depth == (*targets)[kQuestReflectionDepthSurface].load(std::memory_order_relaxed)))) {
    return false;
  }
  const uint32_t slot = clear ? 2 : gta4::gpu_pass::quest_source_skip == kQuestSourceSkipWater ? 0 : 1;
  g_quest_source_dropped[slot].fetch_add(1, std::memory_order_relaxed);
  g_quest_source_applied.fetch_or(gta4::gpu_pass::quest_source_skip, std::memory_order_relaxed);
  return true;
}

// Resolve: dropped when its source is the family's color surface or its
// destination the family's color texture (the recorder's resolve test).
bool QuestSourceSkipResolve(uint32_t source_surface, uint32_t destination_texture) {
  if (g_quest_build_check_outside.load(std::memory_order_relaxed))
    QuestBuildCheckOutside(2, source_surface, 0, destination_texture);
  const auto* targets = QuestSourceSkipTargets();
  if (!targets) return false;
  if (!((source_surface &&
         source_surface == (*targets)[kQuestReflectionColorSurface].load(std::memory_order_relaxed)) ||
        (destination_texture &&
         destination_texture == (*targets)[kQuestReflectionColorTexture].load(std::memory_order_relaxed)))) {
    return false;
  }
  g_quest_source_dropped[2].fetch_add(1, std::memory_order_relaxed);
  g_quest_source_applied.fetch_or(gta4::gpu_pass::quest_source_skip, std::memory_order_relaxed);
  return true;
}

// Once per present: tag the frame with the decision its commands ran with,
// then decide the next frame. Same rule and frame number as the recorder's own
// interval skip (present.submitted_frame % interval != 0), so the pattern of
// kept and refreshed reflections is unchanged.
void QuestSourceSkipOnPresent(PresentCommand& command, uint32_t submitted_frame) {
  namespace gp = gta4::gpu_pass;
  // The tag is the decision OR what the source actually dropped this frame, so
  // the recorder always drops the rest of a reflection the source partly dropped
  // (a list that started under a previous decision).
  uint32_t tag = gp::quest_source_skip_frame.load(std::memory_order_relaxed);
  tag |= g_quest_source_applied.exchange(0, std::memory_order_relaxed);
  if (tag) {
    tag |= kQuestSourceSkipValid;
    for (uint32_t i = 0; i < g_quest_source_dropped.size(); ++i)
      tag |= QuestSourcePackDropped(i, g_quest_source_dropped[i].exchange(0, std::memory_order_relaxed));
  }
  // gta4_quest_phase_skip_build: the game already left out the kept frames'
  // lists. This frame is tagged with the families whose list did not execute
  // (build_tag = Valid | those bits; 0 on the first present after enabling), so
  // the recorder drops the reflection-target stragglers of a kept frame as
  // today and nothing on a refresh frame, without deciding.
  uint32_t build_tag = 0;
  const bool build_skip = QuestBuildSkipOnPresent(build_tag);
  command.quest_source_skip = tag | build_tag;
  uint32_t next = 0;
  if (build_skip) {
    // The source drops nothing (decided, no family bits).
    next = kQuestSourceSkipValid;
  } else if (REXCVAR_GET(gta4_quest_phase_skip_source)) {
    // The intervals live in the renderer plugin: read them through the registry.
    const uint32_t frame = submitted_frame + 1;
    const uint32_t water = rex::cvar::Query<uint32_t>("gta4_native_water_reflection_interval");
    const uint32_t environment =
        rex::cvar::Query<uint32_t>("gta4_native_environment_reflection_interval");
    next = kQuestSourceSkipValid;
    if (water > 1 && frame % water != 0) next |= kQuestSourceSkipWater;
    if (environment > 1 && frame % environment != 0) next |= kQuestSourceSkipEnvironment;
  }
  gp::quest_source_skip_frame.store(next, std::memory_order_relaxed);
}

// CPU ceiling arm 1 (gta4_quest_m28_title_shskip, defined in the renderer plugin: quest/m28/m28_ceiling.inc).
// MEASUREMENT ONLY.
// At each Present the title predicts whether the NEXT frame keeps the sun shadow map (the recorder's rule,
// quest_m28c::M12Decide, on the environment of the frame that ends: one frame old, inexact by design) and, on a
// predicted hold, does not capture that frame's shadow-map draws nor the clears / resolves of the shadow window (the
// recorder's own drop rule on the guest device's RT0 / depth-stencil, quest_m28c::ShadowTargets / TitleDrop), exactly
// like the source skip: before the dirty state is consumed, so the next captured command carries it. The frame's
// Present carries kQuestSourceSkipM28ShadowHold; the recorder obeys it and counts the disagreements with its rule.
// The cvar is read through the registry every 8 presents. Off: one relaxed bool per draw / clear / resolve, a counter
// and every 8th present one registry read at the Present. Line (logcat GTA4CPU, every 150 frames while on):
//   m28-shskip-title w= mode= frames= hold= hold_share= draws/hold_f= clears/hold_f= resolves/hold_f= draws/f= noenv=
//     night= m12off=
inline constexpr uint32_t kM28ShDraw = 0, kM28ShClear = 1, kM28ShResolve = 2;
#if defined(__ANDROID__)
struct M28ShskipTitleState {
  uint32_t mode = 0, latch_countdown = 0;
  bool m12_on = false;  // gta4_quest_shadow_update == 1 && gta4_native_shadow_interval == 1 (the recorder's gate)
  quest_m28c::M12Params params;
  quest_m28c::M12State m12;
  bool hold_this_frame = false;
  uint64_t window = 0;
  quest_m28c::ShskipTitle stats;
};
M28ShskipTitleState g_m28_shskip_title;      // the Present thread
std::atomic<uint32_t> g_m28_shskip_mode{0};   // SubmitEnvironmentalData notes the environment while on
// T-hold slice 1: ONE gate word for the shadow work of the draw / clear / resolve hooks (off: one relaxed load, as
// the shskip arm's bool was). kGateShskip: the shskip arm holds this frame (its drop, any thread);
// kGateThold: the title owns this frame's T-hold decision and has not decided yet, or holds / is at night (the
// Present thread tests the shadow targets, decides at the first shadow command, drops); kGateProbe: P-T0 waits for
// the first shadow command. Written by the Present thread at the Present (TholdOnPresent) and at the decision.
// kGatePostPass (T3 O-T3b, gta4_quest_thold_t3_post only): set at the last sun cascade end, the first non-shadow draw
// of the Present thread hashes the guest draw state and clears it (T3PostHash).
inline constexpr uint32_t kGateShskip = 1u, kGateThold = 2u, kGateProbe = 4u, kGatePostPass = 8u;
std::atomic<uint32_t> g_m28_sh_gate{0};
thread_local bool t_m28_present_thread = false;  // set by the Present hook (sub_82A467D8) on its thread
GTA4_HOOK_COLD bool TholdGateSlow(uint32_t gate, uint8_t* base, uint32_t device, uint32_t kind);  // (below)
GTA4_HOOK_COLD void TholdProbeGate(uint8_t* base, uint32_t device);  // (below: P-T0 bits 2 / 4 on a shskip frame)
GTA4_HOOK_COLD void T3PostHash(uint8_t* base, uint32_t device);  // (T3 O-T3b, below)
std::atomic<uint32_t> g_m28_shskip_gen{0};    // Present count: a thread's shadow window restarts with each frame
std::array<std::atomic<uint32_t>, quest_m28c::kKinds> g_m28_shskip_dropped{};
std::mutex g_m28_shskip_env_mutex;
quest_m28c::M12Inputs g_m28_shskip_env;       // the latest complete environment (g_m28_shskip_env_mutex)
thread_local quest_m28c::TitleWindow t_m28_shskip_window;
thread_local uint32_t t_m28_shskip_window_gen = 0;

GTA4_HOOK_COLD bool M28ShskipDropSlow(uint8_t* base, uint32_t device, uint32_t kind) {
  // A cached command list being built must keep every command (its replays run in other frames).
  if (!device || NativeCaptureActive()) return false;
  const uint32_t gen = g_m28_shskip_gen.load(std::memory_order_relaxed);
  if (t_m28_shskip_window_gen != gen) {
    t_m28_shskip_window = {};
    t_m28_shskip_window_gen = gen;
  }
  const uint32_t rt0 = LoadU32(base, device + kRenderTargetBase * sizeof(uint32_t));
  const uint32_t ds = LoadU32(base, device + kDepthStencilOffset);
  const bool shadow = quest_m28c::ShadowTargets(rt0, ds, ds ? LoadU32(base, ds + 36) : 0);
  if (!quest_m28c::TitleDrop(t_m28_shskip_window, quest_m28c::Kind(kind), shadow)) return false;
  g_m28_shskip_dropped[kind].fetch_add(1, std::memory_order_relaxed);
  return true;
}
// The draw / clear / resolve hooks (the shskip arm and T-hold). Off: one relaxed load.
inline bool M28ShskipDrop(uint8_t* base, uint32_t device, uint32_t kind) {
  const uint32_t gate = g_m28_sh_gate.load(std::memory_order_relaxed);
  if (!gate) [[likely]] return false;
  if (gate & kGateShskip) {
    // (P-T0 bits 2 / 4 see the arm's hold frames too: the first shadow command is the probe's)
    if (gate & kGateProbe) TholdProbeGate(base, device);
    return M28ShskipDropSlow(base, device, kind);
  }
  return TholdGateSlow(gate, base, device, kind);
}
bool TholdTitleOwns();  // (below: gta4_quest_thold supersedes the shskip arm)
// SubmitEnvironmentalData while the arm is on: keep the latest snapshot with both fields the rule needs (the
// recorder falls back to its latest environment the same way).
GTA4_HOOK_COLD void M28ShskipNoteEnv(const EnvironmentalDataV2& data) {
  constexpr uint64_t kNeeded = EnvironmentalFieldBit(EnvironmentalField::kSunDirection) |
                               EnvironmentalFieldBit(EnvironmentalField::kViewInverseMatrix);
  if ((data.valid_fields & kNeeded) != kNeeded) return;
  // (the env sequence for the drive cap's speed-sample dedupe)
  const quest_m28c::M12Inputs in = quest_m28c::M12InputsFrom(true, data.view_inverse_matrix.data(),
                                                             data.sun_direction.data(), data.source_sequence);
  std::lock_guard lock(g_m28_shskip_env_mutex);
  g_m28_shskip_env = in;
}
void M28ShskipLog(M28ShskipTitleState& s) {
  const std::string line = quest_m28c::ShskipTitleLine(++s.window, s.mode, s.stats);
  __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line.c_str());
  s.stats = {};
}
// The Present (after QuestSourceSkipOnPresent): tag the frame that ends, then decide the next one.
void M28ShskipOnPresent(PresentCommand& command) {
  auto& s = g_m28_shskip_title;
  if (s.mode || s.hold_this_frame) [[unlikely]] {
    if (s.hold_this_frame) command.quest_source_skip |= kQuestSourceSkipM28ShadowHold;
    ++s.stats.frames;
    if (s.hold_this_frame) ++s.stats.hold;
    for (uint32_t k = 0; k < quest_m28c::kKinds; ++k) {
      const uint32_t n = g_m28_shskip_dropped[k].exchange(0, std::memory_order_relaxed);
      s.stats.dropped[k] += n;
      if (s.hold_this_frame) s.stats.dropped_hold[k] += n;
    }
    g_m28_shskip_gen.fetch_add(1, std::memory_order_relaxed);
  }
  if (s.latch_countdown == 0) {
    s.latch_countdown = 8;
    uint32_t mode = rex::cvar::Query<uint32_t>("gta4_quest_m28_title_shskip");
    if (mode && TholdTitleOwns()) {  // T-hold supersedes the arm
      static bool said = false;
      if (!said) {
        said = true;
        __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", "m28-shskip-title superseded by gta4_quest_thold");
      }
      mode = 0;
    }
    if (mode != s.mode) {
      if (s.stats.frames) M28ShskipLog(s);
      s.stats = {};
      s.m12 = {};
    }
    s.mode = mode;
    g_m28_shskip_mode.store(mode, std::memory_order_relaxed);
    if (mode) {
      s.m12_on = rex::cvar::Query<uint32_t>("gta4_quest_shadow_update") == 1 &&
                 rex::cvar::Query<uint32_t>("gta4_native_shadow_interval") == 1;
      s.params.adaptive = rex::cvar::Query<bool>("gta4_quest_shadow_adaptive");
      s.params.move_m = rex::cvar::Query<double>("gta4_quest_shadow_move_m");
      s.params.turn_deg = rex::cvar::Query<double>("gta4_quest_shadow_turn_deg");
      s.params.max_ms = rex::cvar::Query<uint32_t>("gta4_quest_shadow_max_ms");
      s.params.night_sun_z = rex::cvar::Query<double>("gta4_quest_shadow_night_sun_z");
      // (T-hold slice 1 bug fix: the arm used a 0.25f literal while the recorder reads the cvar)
      s.params.sun_deg = rex::cvar::Query<double>("gta4_quest_shadow_sun_deg");
      // The recorder's own rule applies the drive cap too
      s.params.drive_interval = rex::cvar::Query<uint32_t>("gta4_quest_shadow_drive_interval");
      s.params.drive_mps = rex::cvar::Query<double>("gta4_quest_shadow_drive_mps");
      // (drive mode only while S1 substitutes held maps' matrices)
      s.params.drive_held = rex::cvar::Query<uint32_t>("gta4_quest_shadow_held") == 2;
    }
  }
  --s.latch_countdown;
  bool hold = false;
  if (s.mode) [[unlikely]] {
    if (!s.m12_on) {
      ++s.stats.m12off;
      s.m12.have_map = false;
    } else {
      quest_m28c::M12Inputs env;
      {
        std::lock_guard lock(g_m28_shskip_env_mutex);
        env = g_m28_shskip_env;
      }
      const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
      const quest_m28c::M12 verdict = quest_m28c::M12Decide(s.m12, env, s.params, now_ns);
      hold = verdict == quest_m28c::M12::kHold;
      if (verdict == quest_m28c::M12::kNoData) ++s.stats.noenv;
      if (verdict == quest_m28c::M12::kNight) ++s.stats.night;
    }
    if (s.stats.frames >= quest_m28c::kLineFrames) M28ShskipLog(s);
  }
  s.hold_this_frame = hold;  // (the gate word is stored by TholdOnPresent, right after this)
}
#else
inline bool M28ShskipDrop(uint8_t*, uint32_t, uint32_t) { return false; }
inline void M28ShskipOnPresent(PresentCommand&) {}
#endif
// S0 bit 8 (gta4_quest_shadow_census & 8, defined in the renderer plugin: quest/deferred/ nd_sh_held.inc).
// MEASUREMENT ONLY: the title's constant setters (VS sub_82A42168, PS sub_82A42250) whose range touches c56..c63
// (gShadowParam0123 c57, gShadowMatrix c60..c63), per caller LR: calls per frame and how many of them write c60..c63
// -- the input of the S1-W variant (the matrix decided at the title). The cvar is read through the registry every 8
// presents. Off: one relaxed bool per setter call. Line (logcat GTA4ND, every 150 frames while on): sh-title frames=
// over= vs:<LR>=<calls/f>(c60 <n/f>) ps:...
std::atomic<bool> g_sh_title_on{false};
// T-hold C0b: the render thread is inside the shadow pass (from the first cascade begin sub_82272428 to the finale
// sub_82272240's exit; hooks below, with T-hold's C0c). Each row also keeps the two callers above LR (LR1 =
// Load(Load(r1) - 8), LR2 one frame further), the executing phase (gta4::gpu_pass::quest_phase, valid with
// gta4_quest_phase_stats) and whether the call came inside the pass (marked with an asterisk).
std::atomic<bool> g_thold_pass_open{false};
// gta4_quest_sun_stagger_log, gta4_sun_stagger_log.inc: the log-only gate of the sun stagger census (latched every
// 8th Present; off: one relaxed load per hooked call) and its c60..c63 note in the constant setters below (U4: the
// receivers' matrix against the basis slots' +128).
std::atomic<bool> g_sst_on{false};
// gta4_quest_sun_stagger, gta4_sun_stagger.inc: the latched hold mode (0 off, 1 hold only), read by the basis hook
// sub_82273280 (main thread) and T-hold's decision TholdDecide (render thread). Phase 2a (the c0 stall split,
// gta4_sun_stagger_log.inc): SubmitNativeCommand times itself on the render thread while t_sst_time_submit (cascade 0
// of the sun pass while gta4_quest_sun_stagger_log is on).
std::atomic<uint32_t> g_sstg_mode{0};
// (gta4_sun_stagger.inc) the mode's off edge: T-hold's next owned decisions at a shadow command that still redraw (the
// kept atlas was drawn with a held basis); TholdDecide calls SstgT1Before while it is non-zero
std::atomic<uint32_t> g_sstg_off_redraws{0};
// gta4_sun_stagger.inc, quest/m28/sst_spread.h: the latched atlas redraw spread mode (0 off, 1 dry run: the per-cascade
// caster count and the planner, count only), read by the draw / cascade hooks and the decision.
std::atomic<uint32_t> g_ssp_mode{0};
thread_local bool t_sst_time_submit = false;
thread_local bool t_sst_first_pending = false;  // the first caster of c0 was noted; its submit is the next one
thread_local uint64_t t_sst_submit_ns = 0, t_sst_submit_n = 0, t_sst_submit_max = 0, t_sst_submit_first = 0;
#if defined(__ANDROID__)
GTA4_HOOK_COLD void SstNoteSetter(uint8_t stage, uint32_t first, uint32_t count, uint32_t source, uint32_t device,
                                  uint32_t lr, uint8_t* base);  // (gta4_sun_stagger_log.inc)
// (gta4_sun_stagger.inc) T-hold's decision with the held basis: (c) the consumer slot hash against the last drawn
// atlas's, (d) the negative control's declared hash, (e) the relaxed triggers; After: the drawn atlas's hash.
void SstgT1Before(quest_thold::DecideIn& in);
void SstgT1After(const quest_thold::DecideIn& in, const quest_thold::Decision& d);
// gta4_sun_stagger_log.inc: the car shadow flicker log's line of the decided frame
void CarShadowLogDecision(const quest_thold::Decision& d, bool late, int64_t now_ns);
// Split (quest/m53/m53_split_title.inc; gta4_quest_m53_split, default 0): the latched mode (0 off, 1 plan only, 2
// live) and its hooks in the basis hook, the sun scan, the size cull, TholdDecide, SstgT1After and the T-hold
// feedback (off: one relaxed load each).
std::atomic<uint32_t> g_m53_split{0};
void M53SplitAtBasis(uint8_t* base, uint32_t p, uint32_t view, uint32_t lr);
bool M53SplitScan(PPCContext& ctx, uint8_t* base, uint32_t mode);
bool M53SplitS1Ok(uint8_t* base);
uint8_t M53SplitDecide(quest_thold::DecideIn& in, bool late);
void M53SplitApply(quest_thold::Decision& d);
bool M53SplitT1After(bool& have_drawn);
void M53SplitAfter();
void M53SplitNoteFeedback(uint8_t byte);
#else
inline void SstNoteSetter(uint8_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint8_t*) {}
#endif
#if defined(__ANDROID__)
struct ShTitleRow {
  uint32_t lr = 0, calls = 0, c60 = 0;
  uint8_t stage = 0;  // 0 VS, 1 PS
  uint32_t lr1 = 0, lr2 = 0, phase = 0;
  uint8_t pass = 0;
};
std::mutex g_sh_title_mutex;
std::array<ShTitleRow, 64> g_sh_title_rows{};
uint32_t g_sh_title_over = 0;
uint32_t g_sh_title_countdown = 0, g_sh_title_frames = 0;  // the Present thread
GTA4_HOOK_COLD void ShTitleNote(uint8_t stage, uint32_t first, uint32_t count, uint32_t lr, uint8_t* base,
                                uint32_t sp) {
  const uint64_t end = uint64_t(first) + count;
  if (!count || first >= 64 || end <= 56) return;
  const uint32_t c60 = end > 60 ? 1u : 0u;
  // C0b: the back chain (r1 -> the caller's frame -> its caller's), saved LR at -8 of each frame. Only frames inside
  // the guest stack heap (0x70000000..0x7F000000, kernel/crt/threading.cpp) are followed.
  const auto on_stack = [](uint32_t a) { return a >= 0x70000008u && a < 0x7F000000u && (a & 3u) == 0; };
  const uint32_t f1 = on_stack(sp) ? LoadU32(base, sp) : 0;
  const uint32_t lr1 = on_stack(f1) ? LoadU32(base, f1 - 8) : 0;
  const uint32_t f2 = on_stack(f1) ? LoadU32(base, f1) : 0;
  const uint32_t lr2 = on_stack(f2) ? LoadU32(base, f2 - 8) : 0;
  const uint32_t phase = gta4::gpu_pass::quest_phase;
  const uint8_t pass = g_thold_pass_open.load(std::memory_order_relaxed) ? 1 : 0;
  std::lock_guard lock(g_sh_title_mutex);
  for (ShTitleRow& r : g_sh_title_rows) {
    if (r.calls && r.lr == lr && r.stage == stage && r.lr1 == lr1 && r.lr2 == lr2 && r.phase == phase &&
        r.pass == pass) {
      ++r.calls;
      r.c60 += c60;
      return;
    }
    if (!r.calls) {
      r = {lr, 1, c60, stage, lr1, lr2, phase, pass};
      return;
    }
  }
  ++g_sh_title_over;
}
void ShTitleOnPresent() {
  if (g_sh_title_countdown == 0) {
    g_sh_title_countdown = 8;
    g_sh_title_on.store((rex::cvar::Query<uint32_t>("gta4_quest_shadow_census") & 8u) != 0,
                        std::memory_order_relaxed);
  }
  --g_sh_title_countdown;
  if (!g_sh_title_on.load(std::memory_order_relaxed)) [[likely]] {
    g_sh_title_frames = 0;
    return;
  }
  if (++g_sh_title_frames < 150) return;
  const double per = 1.0 / double(g_sh_title_frames);
  std::string line;
  {
    std::lock_guard lock(g_sh_title_mutex);
    line = fmt::format("sh-title frames={} over={}", g_sh_title_frames, g_sh_title_over);
    for (ShTitleRow& r : g_sh_title_rows) {
      if (!r.calls) break;
      line += fmt::format(" {}:{:08X}/{:08X}/{:08X}@{}{}={:.2f}(c60 {:.2f})", r.stage ? "ps" : "vs", r.lr, r.lr1,
                          r.lr2, int(r.phase), r.pass ? "*" : "", double(r.calls) * per, double(r.c60) * per);
      r = {};
    }
    g_sh_title_over = 0;
  }
  __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  g_sh_title_frames = 0;
}
#else
inline void ShTitleNote(uint8_t, uint32_t, uint32_t, uint32_t, uint8_t*, uint32_t) {}
inline void ShTitleOnPresent() {}
#endif
std::mutex g_vertex_declaration_diagnostic_mutex;
std::unordered_map<uint32_t, bool> g_logged_vertex_declarations;

struct NativeShaderBindingDiagnosticState {
  uint32_t vertex_shader = 0;
  uint32_t pixel_shader = 0;
};

std::mutex g_shader_binding_diagnostic_mutex;
std::unordered_map<uint32_t, NativeShaderBindingDiagnosticState> g_shader_bindings_by_device;

uint8_t* GuestPointer(uint8_t* base, uint32_t address) {
  return base + address + REX_PHYS_HOST_OFFSET(address);
}

void TrackNativeShaderBinding(uint32_t device, ShaderStage stage, uint32_t shader) {
  if (!QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace)) {
    return;
  }
  std::lock_guard lock(g_shader_binding_diagnostic_mutex);
  NativeShaderBindingDiagnosticState& state = g_shader_bindings_by_device[device];
  if (stage == ShaderStage::kVertex) {
    state.vertex_shader = shader;
  } else {
    state.pixel_shader = shader;
  }
}

NativeShaderBindingDiagnosticState CaptureNativeShaderBindings(uint32_t device) {
  std::lock_guard lock(g_shader_binding_diagnostic_mutex);
  const auto found = g_shader_bindings_by_device.find(device);
  return found != g_shader_bindings_by_device.end() ? found->second
                                                    : NativeShaderBindingDiagnosticState{};
}

void CaptureDrawState(uint8_t* base, uint32_t device, CapturedDrawSnapshot& snapshot) {
  if (!base || !device) {
    return;
  }

  std::memcpy(snapshot.fetch_state.data(), GuestPointer(base, device + kReplayFetchStateOffset),
              snapshot.fetch_state.size());
  std::memcpy(snapshot.shader_constants.data(),
              GuestPointer(base, device + kReplayShaderConstantsOffset),
              snapshot.shader_constants.size());
  std::memcpy(snapshot.vertex_booleans.data(),
              GuestPointer(base, device + kReplayVertexBooleansOffset),
              snapshot.vertex_booleans.size());
  std::memcpy(snapshot.pixel_booleans.data(),
              GuestPointer(base, device + kReplayPixelBooleansOffset),
              snapshot.pixel_booleans.size());
  std::memcpy(snapshot.fixed_state.data(), GuestPointer(base, device + kReplayFixedStateOffset),
              snapshot.fixed_state.size());
  snapshot.valid = true;
}

class ScopedReplayDrawState {
 public:
  ScopedReplayDrawState(uint8_t* base, uint32_t device, const CapturedDrawSnapshot& snapshot)
      : base_(base), device_(device), active_(base && device && snapshot.valid) {
    if (!active_) {
      return;
    }

    std::memcpy(backup_.fetch_state.data(), GuestPointer(base_, device_ + kReplayFetchStateOffset),
                backup_.fetch_state.size());
    std::memcpy(backup_.shader_constants.data(),
                GuestPointer(base_, device_ + kReplayShaderConstantsOffset),
                backup_.shader_constants.size());
    std::memcpy(backup_.vertex_booleans.data(),
                GuestPointer(base_, device_ + kReplayVertexBooleansOffset),
                backup_.vertex_booleans.size());
    std::memcpy(backup_.pixel_booleans.data(),
                GuestPointer(base_, device_ + kReplayPixelBooleansOffset),
                backup_.pixel_booleans.size());
    std::memcpy(backup_.fixed_state.data(), GuestPointer(base_, device_ + kReplayFixedStateOffset),
                backup_.fixed_state.size());

    std::memcpy(GuestPointer(base_, device_ + kReplayFetchStateOffset), snapshot.fetch_state.data(),
                snapshot.fetch_state.size());
    std::memcpy(GuestPointer(base_, device_ + kReplayShaderConstantsOffset),
                snapshot.shader_constants.data(), snapshot.shader_constants.size());
    std::memcpy(GuestPointer(base_, device_ + kReplayVertexBooleansOffset),
                snapshot.vertex_booleans.data(), snapshot.vertex_booleans.size());
    std::memcpy(GuestPointer(base_, device_ + kReplayPixelBooleansOffset),
                snapshot.pixel_booleans.data(), snapshot.pixel_booleans.size());
    std::memcpy(GuestPointer(base_, device_ + kReplayFixedStateOffset), snapshot.fixed_state.data(),
                snapshot.fixed_state.size());
  }

  ~ScopedReplayDrawState() {
    if (!active_) {
      return;
    }

    // Replay publishes the temporary constants to the renderer. Restoring the
    // CPU bytes alone leaves its delta state at the replay value. Mark exactly
    // the restored float groups and booleans for the next ordinary submission.
    // These are the same MSB-first, four-register groups as NativeConstantDirtyLayout.
    constexpr size_t kVertexBytes = 0x1000;
    constexpr size_t kPixelBytes = 0xE00;
    constexpr size_t kGroupBytes = 64;
    static_assert(kReplayShaderConstantsSize == kVertexBytes + kPixelBytes);
    std::array<uint64_t, 5> restored_dirty{};
    const uint8_t* applied = GuestPointer(base_, device_ + kReplayShaderConstantsOffset);
    const auto changed_groups = [&](size_t start, size_t size) {
      const uint8_t* before = applied + start;
      const uint8_t* after = backup_.shader_constants.data() + start;
      uint64_t mask = 0;
      if (std::memcmp(before, after, size) != 0) {
        for (size_t offset = 0; offset < size; offset += kGroupBytes) {
          if (std::memcmp(before + offset, after + offset, kGroupBytes) != 0) {
            mask |= (uint64_t{1} << 63) >> (offset / kGroupBytes);
          }
        }
      }
      return mask;
    };
    restored_dirty[0] = changed_groups(0, kVertexBytes);
    restored_dirty[1] = changed_groups(kVertexBytes, kPixelBytes);
    if (std::memcmp(GuestPointer(base_, device_ + kReplayVertexBooleansOffset),
                    backup_.vertex_booleans.data(), backup_.vertex_booleans.size()) != 0 ||
        std::memcmp(GuestPointer(base_, device_ + kReplayPixelBooleansOffset),
                    backup_.pixel_booleans.data(), backup_.pixel_booleans.size()) != 0) {
      restored_dirty[4] = uint64_t{1} << 56;
    }

    std::memcpy(GuestPointer(base_, device_ + kReplayFetchStateOffset), backup_.fetch_state.data(),
                backup_.fetch_state.size());
    std::memcpy(GuestPointer(base_, device_ + kReplayShaderConstantsOffset),
                backup_.shader_constants.data(), backup_.shader_constants.size());
    std::memcpy(GuestPointer(base_, device_ + kReplayVertexBooleansOffset),
                backup_.vertex_booleans.data(), backup_.vertex_booleans.size());
    std::memcpy(GuestPointer(base_, device_ + kReplayPixelBooleansOffset),
                backup_.pixel_booleans.data(), backup_.pixel_booleans.size());
    std::memcpy(GuestPointer(base_, device_ + kReplayFixedStateOffset), backup_.fixed_state.data(),
                backup_.fixed_state.size());

    // Keep pre-existing dirty work. The packed guest words are big-endian;
    // memcpy avoids adding alignment assumptions to the restoration scope.
    for (size_t word = 0; word < restored_dirty.size(); ++word) {
      if (!restored_dirty[word]) continue;
      uint8_t* destination = GuestPointer(base_, device_ + uint32_t(word * sizeof(uint64_t)));
      uint64_t guest_word;
      std::memcpy(&guest_word, destination, sizeof(guest_word));
      guest_word |= __builtin_bswap64(restored_dirty[word]);
      std::memcpy(destination, &guest_word, sizeof(guest_word));
    }
  }

  ScopedReplayDrawState(const ScopedReplayDrawState&) = delete;
  ScopedReplayDrawState& operator=(const ScopedReplayDrawState&) = delete;

 private:
  uint8_t* base_ = nullptr;
  uint32_t device_ = 0;
  bool active_ = false;
  CapturedDrawSnapshot backup_;
};

uint8_t LoadU8(uint8_t* base, uint32_t address) {
  return *reinterpret_cast<volatile uint8_t*>(GuestPointer(base, address));
}

uint16_t LoadU16(uint8_t* base, uint32_t address) {
  return __builtin_bswap16(*reinterpret_cast<volatile uint16_t*>(GuestPointer(base, address)));
}

uint32_t LoadU32(uint8_t* base, uint32_t address) {
  return __builtin_bswap32(*reinterpret_cast<volatile uint32_t*>(GuestPointer(base, address)));
}

float LoadF32(uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(LoadU32(base, address));
}

struct NativeTitleLightSetupSnapshot {
  uint32_t technique = 0;
  uint32_t flags = 0;
  uint32_t radius_bits = 0;
  uint32_t intensity_bits = 0;
  uint32_t auxiliary_bits = 0;

  bool operator==(const NativeTitleLightSetupSnapshot& other) const {
    return technique == other.technique && flags == other.flags;
  }
};

struct NativeTitleLightDrawSnapshot {
  uint32_t setup = 0;
  uint32_t technique = 0;
  std::array<uint32_t, 4> data{};

  bool operator==(const NativeTitleLightDrawSnapshot& other) const {
    return setup == other.setup && technique == other.technique;
  }
};

template <typename Snapshot>
struct NativeTitleLightTraceState {
  Snapshot snapshot{};
  uint64_t observations = 0;
};

std::mutex g_native_title_light_trace_mutex;
std::unordered_map<uint32_t, NativeTitleLightTraceState<NativeTitleLightSetupSnapshot>>
    g_native_title_light_setup_states;
std::unordered_map<uint32_t, NativeTitleLightTraceState<NativeTitleLightDrawSnapshot>>
    g_native_title_light_draw_states;
std::atomic<uint64_t> g_native_title_light_event_sequence{0};

void TraceNativeTitleLightSetup(uint8_t* base, uint32_t object, uint32_t caller, uint32_t device) {
  if (!IsNativeLightLoopTraceEnabled() || !object) {
    return;
  }
  const uint32_t instance = object;
  const NativeTitleLightSetupSnapshot snapshot{
      LoadU32(base, object + 80), LoadU32(base, object + 96), LoadU32(base, object + 84),
      LoadU32(base, object + 88), LoadU32(base, object + 92)};
  bool first = false;
  bool changed = false;
  uint64_t observations = 0;
  {
    std::lock_guard lock(g_native_title_light_trace_mutex);
    auto [entry, inserted] = g_native_title_light_setup_states.try_emplace(instance);
    first = inserted;
    changed = inserted || !(entry->second.snapshot == snapshot);
    observations = ++entry->second.observations;
    if (changed) {
      entry->second.snapshot = snapshot;
    }
  }
  if (!changed) {
    return;
  }
  const uint64_t sequence =
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1;
  REXLOG_INFO(
      "gta4-native-light-event: layer=title point=setup event={} sequence={} observation={} "
      "instance={:08X} object={:08X} caller={:08X} device={:08X} technique={:08X} "
      "flags={:08X} radius-bits={:08X} intensity-bits={:08X} auxiliary-bits={:08X}",
      first ? "first" : "changed", sequence, observations, instance, object, caller, device,
      snapshot.technique, snapshot.flags, snapshot.radius_bits, snapshot.intensity_bits,
      snapshot.auxiliary_bits);
}

void TraceNativeTitleLightDraw(uint8_t* base, uint32_t object, uint32_t caller, uint32_t device) {
  if (!IsNativeLightLoopTraceEnabled() || !object) {
    return;
  }
  const uint32_t instance = object;
  NativeTitleLightDrawSnapshot snapshot{};
  snapshot.setup = LoadU32(base, object + 24);
  snapshot.technique = LoadU32(base, object + 28);
  snapshot.data = {LoadU32(base, object + 8), LoadU32(base, object + 12),
                   LoadU32(base, object + 16), LoadU32(base, object + 20)};
  bool first = false;
  bool changed = false;
  uint64_t observations = 0;
  {
    std::lock_guard lock(g_native_title_light_trace_mutex);
    auto [entry, inserted] = g_native_title_light_draw_states.try_emplace(instance);
    first = inserted;
    changed = inserted || !(entry->second.snapshot == snapshot);
    observations = ++entry->second.observations;
    if (changed) {
      entry->second.snapshot = snapshot;
    }
  }
  if (!changed) {
    return;
  }
  const uint64_t sequence =
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1;
  REXLOG_INFO(
      "gta4-native-light-event: layer=title point=draw event={} sequence={} observation={} "
      "instance={:08X} object={:08X} caller={:08X} device={:08X} setup={:08X} "
      "technique={:08X} data={:08X},{:08X},{:08X},{:08X}",
      first ? "first" : "changed", sequence, observations, instance, object, caller, device,
      snapshot.setup, snapshot.technique, snapshot.data[0], snapshot.data[1], snapshot.data[2],
      snapshot.data[3]);
}

constexpr std::array<uint32_t, 4> kDeferredLocalLightSelectorCallers = {
    0x822B13A4,  // Stencil volume, camera inside.
    0x822B13C0,  // Stencil volume, camera outside.
    0x822B142C,  // Accumulation, camera inside.
    0x822B1448,  // Accumulation, camera outside.
};

bool IsDeferredLocalLightSelectorCaller(uint32_t caller) {
  return std::find(kDeferredLocalLightSelectorCallers.begin(),
                   kDeferredLocalLightSelectorCallers.end(),
                   caller) != kDeferredLocalLightSelectorCallers.end();
}

const char* DeferredLightTechniqueName(uint32_t technique) {
  switch (technique) {
    case 0:
      return "lightNoDirectional";
    case 1:
      return "lightShadowDirectional";
    case 2:
      return "default-technique-fallback";
    case 3:
      return "stencilVolumePoint";
    case 4:
    case 5:
    case 6:
    case 7:
      return "lightVolumePoint";
    case 8:
      return "lightVolumeShadowPoint";
    case 9:
      return "fillerVolumeShadowPoint";
    case 10:
    case 11:
    case 12:
      return "fillerVolumePoint";
    case 13:
      return "lightShafts";
    case 14:
      return "corona";
    case 15:
      return "paraboloid_corona";
    case 16:
      return "brightlight";
    case 17:
      return "smokeBoard";
    case 18:
      return "ambientScaleVolume";
    case 19:
      return "lightVolumeTexPoint";
    case 20:
      return "lightVolumeShadowTexPoint";
    case 21:
    case 22:
      return "gbufferDepthCopy";
    case 23:
      return "refMipBlur";
    case 24:
      return "waterFx";
    default:
      return "out-of-range";
  }
}

struct NativeLocalLightSelectionSnapshot {
  uint32_t technique = 0;
  uint32_t variant = 0;
  uint32_t caller = 0;
  uint32_t type = 0;
  uint32_t flags = 0;
  uint32_t radius_bits = 0;
  uint32_t parameter0_bits = 0;
  uint32_t parameter1_bits = 0;
  uint32_t texture0 = 0;
  uint32_t texture1 = 0;

  bool operator==(const NativeLocalLightSelectionSnapshot&) const = default;
};

struct NativeLocalLightSelectionState {
  NativeLocalLightSelectionSnapshot snapshot{};
  uint64_t observations = 0;
};

struct ActiveNativeLocalLightSelection {
  uint32_t light = 0;
  uint32_t previous_context = 0;
  uint32_t technique = 0;
  uint32_t variant = 0;
  uint32_t caller = 0;
};

std::mutex g_native_local_light_selection_mutex;
std::unordered_map<uint32_t, NativeLocalLightSelectionState> g_native_local_light_selection_states;
thread_local ActiveNativeLocalLightSelection g_active_native_local_light_selection;
std::atomic<uint64_t> g_native_local_light_selection_sequence{0};

bool BeginNativeLocalLightSelection(PPCContext& ctx, uint8_t* base) {
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t light = ctx.r30.u32;
  if (!IsNativeLightLoopTraceEnabled() || !IsDeferredLocalLightSelectorCaller(caller) ||
      light < 80) {
    return false;
  }

  if (g_active_native_local_light_selection.light) {
    REXLOG_WARN(
        "gta4-native-local-light: event=replaced light={:08X} technique={} variant={} "
        "caller={:08X} next-light={:08X}",
        g_active_native_local_light_selection.light,
        g_active_native_local_light_selection.technique,
        g_active_native_local_light_selection.variant, g_active_native_local_light_selection.caller,
        light);
    SetNativeLightTraceContext(g_active_native_local_light_selection.previous_context);
    g_active_native_local_light_selection = {};
  }

  const uint32_t technique = ctx.r3.u32;
  const uint32_t variant = ctx.r4.u32;
  const NativeLocalLightSelectionSnapshot snapshot{
      technique,
      variant,
      caller,
      LoadU32(base, light - 12),
      LoadU32(base, light - 8),
      LoadU32(base, light + 4),
      LoadU32(base, light + 8),
      LoadU32(base, light + 12),
      LoadU32(base, light + 16),
      LoadU32(base, light + 20),
  };

  bool first = false;
  bool changed = false;
  uint64_t observations = 0;
  {
    std::lock_guard lock(g_native_local_light_selection_mutex);
    auto [entry, inserted] = g_native_local_light_selection_states.try_emplace(light);
    first = inserted;
    changed = inserted || !(entry->second.snapshot == snapshot);
    observations = ++entry->second.observations;
    if (changed) {
      entry->second.snapshot = snapshot;
    }
  }

  const uint32_t previous_context = GetNativeLightTraceContext();
  g_active_native_local_light_selection = {light, previous_context, technique, variant, caller};
  SetNativeLightTraceContext(light);

  if (changed) {
    const uint64_t sequence =
        g_native_local_light_selection_sequence.fetch_add(1, std::memory_order_relaxed) + 1;
    REXLOG_INFO(
        "gta4-native-local-light: event={} sequence={} observation={} light={:08X} "
        "record={:08X} technique={}:{} variant={} caller={:08X} type={} flags={:08X} "
        "radius-bits={:08X} parameter-bits={:08X},{:08X} textures={:08X},{:08X}",
        first ? "first" : "changed", sequence, observations, light, light - 80, technique,
        DeferredLightTechniqueName(technique), variant, caller, snapshot.type, snapshot.flags,
        snapshot.radius_bits, snapshot.parameter0_bits, snapshot.parameter1_bits, snapshot.texture0,
        snapshot.texture1);
  }
  return true;
}

void EndNativeLocalLightSelection() {
  if (!g_active_native_local_light_selection.light) {
    return;
  }
  SetNativeLightTraceContext(g_active_native_local_light_selection.previous_context);
  g_active_native_local_light_selection = {};
}

bool IsNativeMode();

constexpr uint32_t kPrimaryDeferredLightListPointerGlobal = 0x82A99784;
constexpr uint32_t kSecondaryDeferredLightListPointerGlobal = 0x82A9978C;
constexpr uint32_t kPrimaryDeferredLightCountGlobal = 0x82CF2604;
constexpr uint32_t kSecondaryDeferredLightCountGlobal = 0x82CF2618;
constexpr uint32_t kPrimaryDeferredLightStride = 128;
constexpr uint32_t kSecondaryDeferredLightStride = 80;
constexpr uint32_t kNativeLocalLightCandidateLimit = 2048;

// Verified by sub_828C6568/sub_828C64C8 in generated/gta4_recomp.65.cpp.
constexpr uint32_t kActiveDeferredTechniqueGlobal = 0x831C3DE0;
constexpr uint32_t kDeferredTechniquePassTableOffset = 8;
constexpr uint32_t kDeferredTechniquePassStride = 32;
constexpr uint32_t kRetailNullClearColorGlobal = 0x82000A34;

struct NativeLightingExecutionFrame {
  uint32_t source_function = 0;
  LocalLightOccurrenceTracker local_occurrences;
};

thread_local std::vector<NativeLightingExecutionFrame> g_native_lighting_execution_stack;

class ScopedNativeLightingExecution {
 public:
  ScopedNativeLightingExecution(uint8_t* base, uint32_t source_function,
                               RenderExecutionStage stage, LightPassRole role,
                               LightSourceKind source = LightSourceKind::kUnknown,
                               uint32_t record_address = 0)
      : active_(IsNativeMode()) {
    if (!active_) {
      return;
    }
    LightingContext context{};
    context.occurrence_id = AcquireNativeLightingOccurrence();
    context.view_id = AcquireNativeLightingOccurrence();
    context.stage = stage;
    context.role = role;
    context.source = source;
    context.source_function = source_function;
    context.record_address = record_address;
    // sub_828BD648 publishes the viewport consumed by these execution paths.
    context.view_address = LoadU32(base, kCurrentViewportGlobal);
    scope_.emplace(context);
    g_native_lighting_execution_stack.push_back({source_function, {}});
  }

  ~ScopedNativeLightingExecution() {
    if (active_) {
      g_native_lighting_execution_stack.pop_back();
    }
  }

  ScopedNativeLightingExecution(const ScopedNativeLightingExecution&) = delete;
  ScopedNativeLightingExecution& operator=(const ScopedNativeLightingExecution&) = delete;

 private:
  bool active_ = false;
  std::optional<ScopedNativeLightingContext> scope_;
};

LightingContext CaptureNativeLightingSelection(uint8_t* base, PPCContext& ctx) {
  LightingContext context = GetNativeLightingContext();
  context.stage = RenderExecutionStage::kDeferredLighting;
  context.role = DeferredLightPassRole(ctx.r3.u32);
  context.requested_selector = ctx.r3.u32;
  context.requested_mode = ctx.r4.u32;
  context.selector_caller = uint32_t(ctx.lr);
  context.effective_technique = 0;
  context.effective_mode = kUnknownLightSelection;
  context.pass = 0;
  context.stencil_setup_expected = 0;
  context.record_address = 0;
  context.source = LightSourceKind::kUnknown;
  context.source_function = 0;
  context.view_address = LoadU32(base, kCurrentViewportGlobal);
  if (!context.view_id) {
    context.view_id = AcquireNativeLightingOccurrence();
  }
  context.occurrence_id = AcquireNativeLightingOccurrence();

  switch (context.selector_caller) {
    case 0x821BC5D0:
      // CDrawDefLight retains its command object in r31 (generated .4).
      context.source = LightSourceKind::kGlobalCommand;
      context.source_function = 0x821BC5B0;
      context.record_address = ctx.r31.u32;
      break;
    case 0x822B13A4:
    case 0x822B13C0:
      context.role = LightPassRole::kLocalStencilSetup;
      [[fallthrough]];
    case 0x822B142C:
    case 0x822B1448:
      // sub_822B0F08 adds 80 to the list base, then advances by 128.
      context.source = LightSourceKind::kPrimaryRecord;
      context.source_function = 0x822B0F08;
      context.record_address = ctx.r30.u32 >= 80 ? ctx.r30.u32 - 80 : 0;
      if (!g_native_lighting_execution_stack.empty() &&
          g_native_lighting_execution_stack.back().source_function == 0x822B0F08) {
        auto& occurrences = g_native_lighting_execution_stack.back().local_occurrences;
        context.stencil_setup_expected =
            context.role == LightPassRole::kLocalStencilSetup ||
            (context.role == LightPassRole::kLocalContribution &&
             occurrences.HasPending(context.record_address, context.view_address));
        context.occurrence_id = occurrences.Select(context.role, context.record_address,
                                                    context.view_address, context.occurrence_id);
      }
      break;
    case 0x822B0E50:
    case 0x822B0ECC:
    case 0x822B4C58:
    case 0x822B4C74:
    case 0x822B4C90:
    case 0x822B4CAC: {
      const uint32_t records = LoadU32(base, kPrimaryDeferredLightListPointerGlobal);
      context.source = LightSourceKind::kPrimaryRecord;
      context.source_function = context.role == LightPassRole::kAmbientVolume ? 0x822B0B90
                                                                            : 0x822B4640;
      context.record_address = records ? records + ctx.r29.u32 : 0;
      break;
    }
    case 0x822B49D0:
    case 0x822B49E8:
    case 0x822B4A08:
    case 0x822B4A20: {
      const uint32_t records = LoadU32(base, kSecondaryDeferredLightListPointerGlobal);
      context.source = LightSourceKind::kSecondaryRecord;
      context.source_function = 0x822B4640;
      context.record_address = records ? records + ctx.r28.u32 : 0;
      break;
    }
    case 0x82207454:
      context.source = LightSourceKind::kEffectBatch;
      context.source_function = 0x822072D0;
      break;
    case 0x8234A734:
      context.source = LightSourceKind::kEffectBatch;
      context.source_function = 0x8234A600;
      break;
    case 0x824F7614:
      context.source_function = 0x824F7328;
      context.role = LightPassRole::kGlobalStencil;
      break;
  }
  return context;
}

// Call-site return addresses are taken from the compiled PPC translation units,
// not the non-authoritative decompiler pseudocode. They identify the exact
// per-light loop and pass that selected a deferred technique.
enum class NativeLocalLightLoopKind : uint8_t {
  kNone,
  kCorona,
  kTypeThree,
  kPointSpot,
  kShaft,
  kWaterFx,
  kGlobalStencil,
};

enum class NativeLocalLightSource : uint8_t {
  kNone,
  kPrimary,
  kSecondary,
  kBucket,
  kSynthetic,
};

enum class NativeLocalLightOutcome : uint8_t {
  kUnknown,
  kSelected,
  kTypeFiltered,
  kDeferredFlagClear,
  kZeroExtent,
  kVisibilityRejected,
  kNoTechniqueSelection,
};

const char* NativeLocalLightLoopName(NativeLocalLightLoopKind kind) {
  switch (kind) {
    case NativeLocalLightLoopKind::kCorona:
      return "sub_822072D0";
    case NativeLocalLightLoopKind::kTypeThree:
      return "sub_822B0B90";
    case NativeLocalLightLoopKind::kPointSpot:
      return "sub_822B0F08";
    case NativeLocalLightLoopKind::kShaft:
      return "sub_822B4640";
    case NativeLocalLightLoopKind::kWaterFx:
      return "sub_8234A600";
    case NativeLocalLightLoopKind::kGlobalStencil:
      return "sub_824F7328";
    case NativeLocalLightLoopKind::kNone:
      break;
  }
  return "none";
}

const char* NativeLocalLightSourceName(NativeLocalLightSource source) {
  switch (source) {
    case NativeLocalLightSource::kPrimary:
      return "primary";
    case NativeLocalLightSource::kSecondary:
      return "secondary";
    case NativeLocalLightSource::kBucket:
      return "bucket";
    case NativeLocalLightSource::kSynthetic:
      return "synthetic";
    case NativeLocalLightSource::kNone:
      break;
  }
  return "none";
}

const char* NativeLocalLightOutcomeName(NativeLocalLightOutcome outcome) {
  switch (outcome) {
    case NativeLocalLightOutcome::kSelected:
      return "selected";
    case NativeLocalLightOutcome::kTypeFiltered:
      return "type-filtered";
    case NativeLocalLightOutcome::kDeferredFlagClear:
      return "deferred-flag-clear";
    case NativeLocalLightOutcome::kZeroExtent:
      return "zero-extent";
    case NativeLocalLightOutcome::kVisibilityRejected:
      return "visibility-rejected";
    case NativeLocalLightOutcome::kNoTechniqueSelection:
      return "no-technique-selection";
    case NativeLocalLightOutcome::kUnknown:
      break;
  }
  return "unknown";
}

struct NativeLocalLightCandidateSnapshot {
  NativeLocalLightSource source = NativeLocalLightSource::kNone;
  uint32_t instance = 0;
  uint32_t ordinal = 0;
  uint32_t type = 0;
  uint32_t flags = 0;
  uint32_t index = 0;
  uint32_t object = 0;
  std::array<uint32_t, 3> position_bits{};
  std::array<uint32_t, 3> extent_bits{};
  uint32_t auxiliary0 = 0;
  uint32_t auxiliary1 = 0;

  bool operator==(const NativeLocalLightCandidateSnapshot&) const = default;
};

struct NativeLocalLightLoopFrame {
  NativeLocalLightLoopKind kind = NativeLocalLightLoopKind::kNone;
  uint32_t caller = 0;
  uint32_t submitted_frame = 0;
  std::array<uint32_t, 4> arguments{};
  uint32_t primary_base = 0;
  uint32_t primary_count = 0;
  uint32_t secondary_base = 0;
  uint32_t secondary_count = 0;
  uint32_t bucket_count = 0;
  size_t context_depth = 0;
  uint32_t technique_calls = 0;
  uint32_t cookie_fallbacks = 0;
  uint32_t visibility_rejections = 0;
  uint32_t shadow_unavailable = 0;
  std::vector<NativeLocalLightCandidateSnapshot> candidates;
  std::unordered_set<uint32_t> selected_instances;
  std::unordered_map<uint32_t, NativeLocalLightOutcome> dynamic_outcomes;
};

struct NativeLocalLightTechniqueContext {
  uint32_t previous_context = 0;
  uint32_t previous_technique = 0xFFFFFFFFu;
  uint32_t previous_mode = 0;
  uint32_t instance = 0;
  uint32_t caller = 0;
};

struct NativeLocalLightCandidateEventState {
  NativeLocalLightCandidateSnapshot snapshot{};
  NativeLocalLightOutcome outcome = NativeLocalLightOutcome::kUnknown;
  uint32_t technique = 0;
  uint32_t mode = 0;
};

struct NativeLocalLightLoopEventState {
  uint32_t primary_base = 0;
  uint32_t primary_count = 0;
  uint32_t secondary_base = 0;
  uint32_t secondary_count = 0;
  uint32_t bucket_count = 0;
  uint32_t selected_count = 0;
  uint32_t technique_calls = 0;
  uint32_t cookie_fallbacks = 0;
  uint32_t visibility_rejections = 0;
  uint32_t shadow_unavailable = 0;

  bool operator==(const NativeLocalLightLoopEventState&) const = default;
};

thread_local std::vector<NativeLocalLightLoopFrame> g_native_local_light_loop_stack;
thread_local std::vector<NativeLocalLightTechniqueContext> g_native_local_light_context_stack;
std::mutex g_native_local_light_event_mutex;
std::unordered_map<uint64_t, NativeLocalLightCandidateEventState>
    g_native_local_light_candidate_event_states;
std::unordered_map<uint32_t, NativeLocalLightLoopEventState> g_native_local_light_loop_event_states;
std::unordered_map<uint64_t, std::pair<uint32_t, uint32_t>>
    g_native_local_light_technique_event_states;

struct NativeApartmentBulbClassifierSnapshot {
  uint32_t caller = 0;
  uint32_t technique = 0;
  uint32_t mode = 0;
  uint32_t flags = 0;
  uint32_t predicate_gate = 0;
  uint32_t predicate_result = 0;
  uint32_t selected_technique = 0;
  uint32_t light_type = 0;
  std::array<uint32_t, 3> position_bits{};

  bool operator==(const NativeApartmentBulbClassifierSnapshot&) const = default;
};

struct NativeApartmentBulbSourceSnapshot {
  uint32_t caller = 0;
  uint32_t owner = 0;
  uint32_t owner_vtable = 0;
  uint32_t owner_flags = 0;
  uint32_t light_type = 0;
  uint32_t flags = 0;
  std::array<uint32_t, 4> vector_pointers{};
  std::array<uint32_t, 3> position_bits{};
  std::array<uint32_t, 6> float_argument_bits{};

  bool operator==(const NativeApartmentBulbSourceSnapshot&) const = default;
};

struct NativeApartmentBulbConstructionSnapshot {
  uint32_t caller = 0;
  uint32_t destination = 0;
  uint32_t light_type = 0;
  uint32_t flags = 0;
  uint32_t position_pointer = 0;
  uint32_t direction_pointer = 0;
  uint32_t tangent_pointer = 0;
  uint32_t color_pointer = 0;
  std::array<uint32_t, 3> position_bits{};
  std::array<uint32_t, 10> preserved_registers{};

  bool operator==(const NativeApartmentBulbConstructionSnapshot&) const = default;
};

std::unordered_map<uint64_t, NativeApartmentBulbClassifierSnapshot>
    g_native_apartment_bulb_classifier_states;
std::unordered_map<uint64_t, NativeApartmentBulbConstructionSnapshot>
    g_native_apartment_bulb_construction_states;
std::unordered_map<uint64_t, NativeApartmentBulbSourceSnapshot>
    g_native_apartment_bulb_source_states;

uint32_t GetNativeLightSubmittedFrame(uint8_t* base) {
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  return device ? LoadU32(base, device + kSubmittedFrameOffset) : 0;
}

// The environment part of IsNativeLightProvenanceTraceEnabled (fixed for the
// run). False: no ScopedNativeDeferredSelectorTrace ever publishes a trace, so
// g_native_deferred_selector_trace stays null on every thread.
bool NativeLightProvenanceTraceSetting() {
  static const bool enabled =
      IsNativeLightTraceEnabled() &&
      ReadNativeLightTraceSetting("REX_GTA4_NATIVE_LIGHT_TRACE_PROVENANCE");
  return enabled;
}

bool IsNativeLightProvenanceTraceEnabled() {
  return IsNativeMode() && NativeLightProvenanceTraceSetting();
}

// gta4_quest_hook_fastpath bit 3: latched at present from
// NativeLightProvenanceTraceSetting(); read in front of the selector-trace
// thread_local by the hot material hooks.
std::atomic<bool> g_native_selector_trace_possible{true};
inline bool NativeSelectorTracePossible() {
  return !QuestHookFast(kHookFastCaptureGates) ||
         g_native_selector_trace_possible.load(std::memory_order_relaxed);
}

// These scopes only add diagnostic provenance. They neither replace guest
// selection/admission logic nor extend the lifetime of a guest object/record.
struct NativeDeferredSelectorTrace {
  bool resolution_observed = false;
  bool resolution_succeeded = false;
  uint32_t explicit_handle = 0;
  uint32_t resolved_technique = 0;
  uint32_t return_pass_count = 0;
};

thread_local NativeDeferredSelectorTrace* g_native_deferred_selector_trace = nullptr;

class ScopedNativeDeferredSelectorTrace {
 public:
  // gta4_quest_hook_fastpath bit 3: decide first, then read the thread_local
  // only when the scope is active (previous_ is used only then;
  // IsNativeLightProvenanceTraceEnabled does not touch it).
  // NativeSelectorTracePossible() is true until the first present and then the
  // latched setting, so the && does not change active_ (it only keeps the
  // out-of-line setting call off the path while the trace is off).
  ScopedNativeDeferredSelectorTrace()
      : active_(NativeSelectorTracePossible() && IsNativeLightProvenanceTraceEnabled()) {
    if (active_ || !QuestHookFast(kHookFastCaptureGates)) {
      previous_ = g_native_deferred_selector_trace;
    }
    if (active_) {
      g_native_deferred_selector_trace = &trace_;
    }
  }

  ~ScopedNativeDeferredSelectorTrace() {
    if (active_) {
      g_native_deferred_selector_trace = previous_;
    }
  }

  ScopedNativeDeferredSelectorTrace(const ScopedNativeDeferredSelectorTrace&) = delete;
  ScopedNativeDeferredSelectorTrace& operator=(const ScopedNativeDeferredSelectorTrace&) = delete;

 private:
  NativeDeferredSelectorTrace trace_{};
  NativeDeferredSelectorTrace* previous_ = nullptr;
  bool active_ = false;
};

void TraceNativeDeferredSelectorResolution(uint8_t* base, const PPCContext& ctx, uint32_t caller,
                                           uint32_t effect, uint32_t material_index,
                                           uint32_t explicit_handle, uint32_t active_before) {
  auto* trace = g_native_deferred_selector_trace;
  if (!trace || caller != 0x824F6464) {
    return;
  }

  // generated .65:44726-44762: the null-handle branch leaves r11 == 0;
  // success leaves the newly stored technique in r11 and returns its pass
  // count in r3. __restgprlr_28 (.78:26528) preserves both registers. A
  // zero pass count alone is therefore not a reliable resolution result.
  trace->resolution_observed = true;
  trace->resolution_succeeded = ctx.r11.u32 != 0;
  trace->explicit_handle = explicit_handle;
  trace->resolved_technique = ctx.r11.u32;
  trace->return_pass_count = ctx.r3.u32;
  const LightingContext& lighting = GetNativeLightingContext();
  REXLOG_INFO(
      "gta4-native-light-selector: point=resolution sequence={} frame={} occurrence={} "
      "record={:08X} source-function={:08X} selector-caller={:08X} caller={:08X} "
      "requested-selector={} requested-mode={} effect={:08X} material-index={} "
      "handle-in-r6={:08X} handle-source={} resolution-success={} resolution-result={} "
      "return-r3={} return-r11={:08X} return-pass-count={} resolved-technique={:08X} "
      "active-before={:08X} active-after={:08X}",
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
      GetNativeLightSubmittedFrame(base), lighting.occurrence_id, lighting.record_address,
      lighting.source_function, lighting.selector_caller, caller, lighting.requested_selector,
      lighting.requested_mode, effect, material_index, explicit_handle,
      explicit_handle ? "explicit" : "fallback", trace->resolution_succeeded,
      trace->resolution_succeeded
          ? (trace->return_pass_count ? "resolved-with-passes" : "resolved-zero-passes")
          : "unresolved",
      ctx.r3.u32, ctx.r11.u32,
      trace->return_pass_count, trace->resolved_technique, active_before,
      LoadU32(base, kActiveDeferredTechniqueGlobal));
}

void TraceNativeDeferredSelectorPass(uint8_t* base, uint32_t caller) {
  const auto* trace = g_native_deferred_selector_trace;
  if (!trace || caller != 0x824F6470) {
    return;
  }
  const LightingContext& lighting = GetNativeLightingContext();
  REXLOG_INFO(
      "gta4-native-light-selector: point=pass-apply sequence={} frame={} occurrence={} "
      "record={:08X} source-function={:08X} selector-caller={:08X} caller={:08X} "
      "requested-selector={} requested-mode={} effective-mode={} effective-technique={:08X} "
      "pass={:08X} resolution-observed={} resolution-success={} handle-source={} "
      "return-pass-count={} mode-in-range={} technique-matches-resolution={}",
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
      GetNativeLightSubmittedFrame(base), lighting.occurrence_id, lighting.record_address,
      lighting.source_function, lighting.selector_caller, caller, lighting.requested_selector,
      lighting.requested_mode, lighting.effective_mode, lighting.effective_technique, lighting.pass,
      trace->resolution_observed, trace->resolution_succeeded,
      trace->resolution_observed ? (trace->explicit_handle ? "explicit" : "fallback") : "unknown",
      trace->return_pass_count,
      trace->resolution_observed && trace->resolution_succeeded &&
          lighting.effective_mode < trace->return_pass_count,
      trace->resolution_observed && trace->resolution_succeeded &&
          lighting.effective_technique == trace->resolved_technique);
}

struct NativeWorldLightProducerTrace {
  bool known = false;
  uint32_t caller = 0;
  uint32_t entity = 0;
  uint32_t model = 0;
  uint32_t ordinal = 0;
  uint32_t wrapper = 0;
  uint32_t attribute = 0;
  uint32_t attribute_flags = 0;
  uint32_t token = 0;
  uint32_t source_seed = 0;
  uint32_t room_handle = 0;
};

thread_local const NativeWorldLightProducerTrace* g_native_world_light_producer_trace = nullptr;

class ScopedNativeWorldLightProducerTrace {
 public:
  explicit ScopedNativeWorldLightProducerTrace(const PPCContext& ctx)
      : previous_(g_native_world_light_producer_trace) {
    // sub_82208408 keeps entity/model/ordinal in r30/r23/r25. Its call at
    // 0x822089C0 passes the attribute wrapper in r3 and entity+ordinal in r9.
    // This retail token is not an allocation generation or a global object ID.
    trace_.caller = uint32_t(ctx.lr);
    if (trace_.caller == 0x822089C4) {
      trace_.known = true;
      trace_.entity = ctx.r30.u32;
      trace_.model = ctx.r23.u32;
      trace_.ordinal = ctx.r25.u32;
      trace_.wrapper = ctx.r3.u32;
      trace_.token = ctx.r9.u32;
      trace_.source_seed = ctx.r8.u32;
      trace_.room_handle = ctx.r10.u32;
    }
    g_native_world_light_producer_trace = &trace_;
  }

  ~ScopedNativeWorldLightProducerTrace() { g_native_world_light_producer_trace = previous_; }

  ScopedNativeWorldLightProducerTrace(const ScopedNativeWorldLightProducerTrace&) = delete;
  ScopedNativeWorldLightProducerTrace& operator=(const ScopedNativeWorldLightProducerTrace&) = delete;

 private:
  NativeWorldLightProducerTrace trace_{};
  const NativeWorldLightProducerTrace* previous_ = nullptr;
};

struct NativeLightSubmissionTrace {
  uint64_t submission = 0;
  uint32_t caller = 0;
  uint32_t source_r3 = 0;
  uint32_t type = 0;
  uint32_t flags = 0;
  uint32_t primary_copies = 0;
  NativeWorldLightProducerTrace world{};
};

thread_local NativeLightSubmissionTrace* g_native_light_submission_trace = nullptr;

class ScopedNativeLightSubmissionTrace {
 public:
  ScopedNativeLightSubmissionTrace(uint8_t* base, const PPCContext& ctx)
      : previous_(g_native_light_submission_trace),
        active_(IsNativeLightProvenanceTraceEnabled()) {
    if (!active_) {
      return;
    }
    trace_.submission =
        g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1;
    trace_.caller = uint32_t(ctx.lr);
    trace_.source_r3 = ctx.r3.u32;
    trace_.type = ctx.r4.u32;
    trace_.flags = ctx.r5.u32;
    const auto* world = g_native_world_light_producer_trace;
    if (world && world->known && world->wrapper == trace_.source_r3 &&
        (trace_.caller == 0x82208328 || trace_.caller == 0x822083F8 ||
         trace_.caller == 0x822B32B0)) {
      trace_.world = *world;
      // sub_822077D8 receives the actual attribute from wrapper vtable+12
      // at 0x82207848 and retains it in r31 through these registrar calls.
      // The intermediate sub_822B3268 does not change r31.
      trace_.world.attribute = ctx.r31.u32;
      trace_.world.attribute_flags =
          trace_.world.attribute ? LoadU32(base, trace_.world.attribute + 76) : 0;
    }
    g_native_light_submission_trace = &trace_;
  }

  ~ScopedNativeLightSubmissionTrace() {
    if (active_) {
      g_native_light_submission_trace = previous_;
    }
  }

  void TraceNoPrimaryCopy(uint8_t* base) const {
    if (!active_ || trace_.primary_copies) {
      return;
    }
    REXLOG_INFO(
        "gta4-native-light-producer: point=submit-no-primary-copy submission={} frame={} "
        "caller={:08X} source-r3={:08X} type={} flags-in={:08X} world-source-known={} "
        "entity={:08X} model={:08X} ordinal={} wrapper={:08X} attribute={:08X} "
        "token={:08X} allocation-generation=unknown",
        trace_.submission, GetNativeLightSubmittedFrame(base), trace_.caller, trace_.source_r3,
        trace_.type, trace_.flags, trace_.world.known, trace_.world.entity, trace_.world.model,
        trace_.world.ordinal, trace_.world.wrapper, trace_.world.attribute, trace_.world.token);
  }

  ScopedNativeLightSubmissionTrace(const ScopedNativeLightSubmissionTrace&) = delete;
  ScopedNativeLightSubmissionTrace& operator=(const ScopedNativeLightSubmissionTrace&) = delete;

 private:
  NativeLightSubmissionTrace trace_{};
  NativeLightSubmissionTrace* previous_ = nullptr;
  bool active_ = false;
};

void TraceNativePrimaryLightAdmission(uint8_t* base, uint32_t caller, uint32_t destination,
                                      uint32_t candidate) {
  if (!destination || (caller != 0x822B278C && caller != 0x822B27E8)) {
    return;
  }
  NativeLightSubmissionTrace submission{};
  if (g_native_light_submission_trace) {
    ++g_native_light_submission_trace->primary_copies;
    submission = *g_native_light_submission_trace;
  }
  // sub_822B2748 reaches these copies only after append/replacement admission.
  // sub_822B25A0 rotates the producer arena; a destination address is a reused
  // slot, not a persistent identity. Log the observed arena, never a fabricated
  // generation. Publication to the consumer occurs separately in sub_822B3698.
  const auto& world = submission.world;
  REXLOG_INFO(
      "gta4-native-light-producer: point=primary-admit sequence={} submission={} frame={} "
      "caller={:08X} admission={} record={:08X} candidate={:08X} producer-base={:08X} "
      "producer-arena={} source-caller={:08X} source-r3={:08X} type={} flags-in={:08X} "
      "record-type={} record-flags={:08X} record-token={:08X} record-shadow-index={:08X} "
      "world-source-known={} world-caller={:08X} entity={:08X} model={:08X} ordinal={} "
      "wrapper={:08X} attribute={:08X} attribute-flags={:08X} token={:08X} "
      "source-seed={:08X} room-handle={:08X} source-lifetime=live-call "
      "record-lifetime=arena-slot allocation-generation=unknown",
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
      submission.submission, GetNativeLightSubmittedFrame(base), caller,
      caller == 0x822B278C ? "append" : "replace", destination, candidate,
      LoadU32(base, 0x82A99780), LoadU32(base, 0x82CF2610), submission.caller,
      submission.source_r3, submission.type, submission.flags, LoadU32(base, destination + 68),
      LoadU32(base, destination + 72), LoadU32(base, destination + 96),
      LoadU32(base, destination + 100), world.known, world.caller, world.entity, world.model,
      world.ordinal, world.wrapper, world.attribute, world.attribute_flags, world.token,
      world.source_seed, world.room_handle);
}

uint64_t MakeNativeLocalLightCandidateKey(NativeLocalLightLoopKind kind,
                                          NativeLocalLightSource source, uint32_t instance) {
  return (uint64_t(uint8_t(kind)) << 56) | (uint64_t(uint8_t(source)) << 48) | instance;
}

NativeLocalLightCandidateSnapshot CapturePrimaryDeferredLight(uint8_t* base, uint32_t instance,
                                                              uint32_t ordinal) {
  NativeLocalLightCandidateSnapshot snapshot{};
  snapshot.source = NativeLocalLightSource::kPrimary;
  snapshot.instance = instance;
  snapshot.ordinal = ordinal;
  snapshot.type = LoadU32(base, instance + 68);
  snapshot.flags = LoadU32(base, instance + 72);
  snapshot.index = LoadU32(base, instance + 76);
  snapshot.object = LoadU32(base, instance + 80);
  snapshot.position_bits = {LoadU32(base, instance + 32), LoadU32(base, instance + 36),
                            LoadU32(base, instance + 40)};
  snapshot.extent_bits = {LoadU32(base, instance + 84), LoadU32(base, instance + 112),
                          LoadU32(base, instance + 116)};
  snapshot.auxiliary0 = LoadU32(base, instance + 96);
  snapshot.auxiliary1 = LoadU32(base, instance + 100);
  return snapshot;
}

NativeLocalLightCandidateSnapshot CaptureSecondaryDeferredLight(uint8_t* base, uint32_t instance,
                                                                uint32_t ordinal) {
  NativeLocalLightCandidateSnapshot snapshot{};
  snapshot.source = NativeLocalLightSource::kSecondary;
  snapshot.instance = instance;
  snapshot.ordinal = ordinal;
  snapshot.type = LoadU32(base, instance + 68);
  snapshot.flags = LoadU32(base, instance + 72);
  snapshot.index = LoadU32(base, instance + 76);
  snapshot.object = LoadU32(base, instance + 60);
  snapshot.position_bits = {LoadU32(base, instance), LoadU32(base, instance + 4),
                            LoadU32(base, instance + 8)};
  snapshot.extent_bits = {LoadU32(base, instance + 48), LoadU32(base, instance + 52),
                          LoadU32(base, instance + 56)};
  snapshot.auxiliary0 = LoadU32(base, instance + 64);
  snapshot.auxiliary1 = LoadU32(base, instance + 12);
  return snapshot;
}

void CaptureNativeLocalLightList(uint8_t* base, NativeLocalLightSource source, uint32_t list_base,
                                 uint32_t count, uint32_t stride,
                                 std::vector<NativeLocalLightCandidateSnapshot>& candidates) {
  if (!list_base || !count || !stride) {
    return;
  }
  const uint32_t captured_count = std::min(count, kNativeLocalLightCandidateLimit);
  candidates.reserve(candidates.size() + captured_count);
  for (uint32_t ordinal = 0; ordinal < captured_count; ++ordinal) {
    const uint32_t instance = list_base + ordinal * stride;
    candidates.push_back(source == NativeLocalLightSource::kSecondary
                             ? CaptureSecondaryDeferredLight(base, instance, ordinal)
                             : CapturePrimaryDeferredLight(base, instance, ordinal));
  }
}

NativeLocalLightLoopFrame BeginNativeLocalLightLoop(NativeLocalLightLoopKind kind, PPCContext& ctx,
                                                    uint8_t* base) {
  NativeLocalLightLoopFrame frame{};
  frame.kind = kind;
  frame.caller = uint32_t(ctx.lr);
  frame.submitted_frame = GetNativeLightSubmittedFrame(base);
  frame.arguments = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32};
  frame.context_depth = g_native_local_light_context_stack.size();

  if (kind == NativeLocalLightLoopKind::kTypeThree ||
      kind == NativeLocalLightLoopKind::kPointSpot || kind == NativeLocalLightLoopKind::kShaft) {
    frame.primary_base = LoadU32(base, kPrimaryDeferredLightListPointerGlobal);
    frame.primary_count = LoadU32(base, kPrimaryDeferredLightCountGlobal);
  }
  if (kind == NativeLocalLightLoopKind::kShaft) {
    frame.secondary_base = LoadU32(base, kSecondaryDeferredLightListPointerGlobal);
    frame.secondary_count = LoadU32(base, kSecondaryDeferredLightCountGlobal);
  }
  if (kind == NativeLocalLightLoopKind::kTypeThree ||
      kind == NativeLocalLightLoopKind::kPointSpot || kind == NativeLocalLightLoopKind::kShaft) {
    CaptureNativeLocalLightList(base, NativeLocalLightSource::kPrimary, frame.primary_base,
                                frame.primary_count, kPrimaryDeferredLightStride, frame.candidates);
  }
  if (kind == NativeLocalLightLoopKind::kShaft) {
    CaptureNativeLocalLightList(base, NativeLocalLightSource::kSecondary, frame.secondary_base,
                                frame.secondary_count, kSecondaryDeferredLightStride,
                                frame.candidates);
  }
  if (kind == NativeLocalLightLoopKind::kWaterFx && frame.arguments[2]) {
    for (uint32_t bucket = 0; bucket < 4; ++bucket) {
      frame.bucket_count += LoadU32(base, frame.arguments[2] + bucket * 12);
    }
  }
  return frame;
}

NativeLocalLightOutcome DetermineNativeLocalLightOutcome(
    const NativeLocalLightLoopFrame& frame, const NativeLocalLightCandidateSnapshot& candidate) {
  if (frame.selected_instances.contains(candidate.instance)) {
    return NativeLocalLightOutcome::kSelected;
  }
  if (const auto dynamic = frame.dynamic_outcomes.find(candidate.instance);
      dynamic != frame.dynamic_outcomes.end()) {
    return dynamic->second;
  }
  if (frame.kind == NativeLocalLightLoopKind::kTypeThree && candidate.type != 3) {
    return NativeLocalLightOutcome::kTypeFiltered;
  }
  if (frame.kind == NativeLocalLightLoopKind::kPointSpot && candidate.type != 0 &&
      candidate.type != 2) {
    return NativeLocalLightOutcome::kTypeFiltered;
  }
  if (frame.kind == NativeLocalLightLoopKind::kShaft &&
      candidate.source == NativeLocalLightSource::kPrimary) {
    if (!(candidate.flags & 0x8)) {
      return NativeLocalLightOutcome::kDeferredFlagClear;
    }
    if (candidate.type != 0 && candidate.type != 2) {
      return NativeLocalLightOutcome::kTypeFiltered;
    }
    if (!candidate.extent_bits[1] || !candidate.extent_bits[2]) {
      return NativeLocalLightOutcome::kZeroExtent;
    }
  }
  return NativeLocalLightOutcome::kNoTechniqueSelection;
}

void LogNativeLocalLightCandidateTransition(const NativeLocalLightLoopFrame& frame,
                                            const NativeLocalLightCandidateSnapshot& candidate,
                                            NativeLocalLightOutcome outcome) {
  const uint64_t key =
      MakeNativeLocalLightCandidateKey(frame.kind, candidate.source, candidate.instance);
  bool first = false;
  bool changed = false;
  NativeLocalLightCandidateEventState previous{};
  {
    std::lock_guard lock(g_native_local_light_event_mutex);
    auto [entry, inserted] = g_native_local_light_candidate_event_states.try_emplace(key);
    first = inserted;
    previous = entry->second;
    changed =
        inserted || !(entry->second.snapshot == candidate) || entry->second.outcome != outcome;
    if (changed) {
      entry->second.snapshot = candidate;
      entry->second.outcome = outcome;
    }
  }
  if (!changed) {
    return;
  }
  REXLOG_INFO(
      "gta4-native-local-light: point=candidate event={} sequence={} frame={} loop={} "
      "source={} instance={:08X} ordinal={} outcome={}:previous={} type={} flags={:08X} "
      "index={:08X} object={:08X} position={:08X},{:08X},{:08X} "
      "extent={:08X},{:08X},{:08X} auxiliary={:08X},{:08X}",
      first ? "first" : "changed",
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
      frame.submitted_frame, NativeLocalLightLoopName(frame.kind),
      NativeLocalLightSourceName(candidate.source), candidate.instance, candidate.ordinal,
      NativeLocalLightOutcomeName(outcome),
      first ? "none" : NativeLocalLightOutcomeName(previous.outcome), candidate.type,
      candidate.flags, candidate.index, candidate.object, candidate.position_bits[0],
      candidate.position_bits[1], candidate.position_bits[2], candidate.extent_bits[0],
      candidate.extent_bits[1], candidate.extent_bits[2], candidate.auxiliary0,
      candidate.auxiliary1);
}

void FinishNativeLocalLightLoop(NativeLocalLightLoopFrame& frame) {
  while (g_native_local_light_context_stack.size() > frame.context_depth) {
    const NativeLocalLightTechniqueContext context = g_native_local_light_context_stack.back();
    g_native_local_light_context_stack.pop_back();
    SetNativeLightTraceContext(context.previous_context);
    SetNativeLightTraceTechnique(context.previous_technique);
    SetNativeLightTraceMode(context.previous_mode);
    REXLOG_WARN(
        "gta4-native-local-light: point=context-recovery sequence={} frame={} loop={} "
        "instance={:08X} begin-caller={:08X}",
        g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
        frame.submitted_frame, NativeLocalLightLoopName(frame.kind), context.instance,
        context.caller);
  }

  for (const NativeLocalLightCandidateSnapshot& candidate : frame.candidates) {
    LogNativeLocalLightCandidateTransition(frame, candidate,
                                           DetermineNativeLocalLightOutcome(frame, candidate));
  }

  const NativeLocalLightLoopEventState current{
      frame.primary_base,       frame.primary_count,     frame.secondary_base,
      frame.secondary_count,    frame.bucket_count,      uint32_t(frame.selected_instances.size()),
      frame.technique_calls,    frame.cookie_fallbacks, frame.visibility_rejections,
      frame.shadow_unavailable,
  };
  bool first = false;
  bool changed = false;
  NativeLocalLightLoopEventState previous{};
  {
    std::lock_guard lock(g_native_local_light_event_mutex);
    auto [entry, inserted] =
        g_native_local_light_loop_event_states.try_emplace(uint32_t(frame.kind));
    first = inserted;
    previous = entry->second;
    changed = inserted || !(entry->second == current);
    if (changed) {
      entry->second = current;
    }
  }
  if (changed) {
    REXLOG_INFO(
        "gta4-native-local-light: point=loop-summary event={} sequence={} frame={} loop={} "
        "caller={:08X} args={:08X},{:08X},{:08X},{:08X} "
        "primary={:08X}:{} secondary={:08X}:{} buckets={} candidates={} selected={} "
        "technique-calls={} cookie-fallbacks={} visibility-rejected={} shadow-unavailable={} "
        "previous-primary={} previous-secondary={} previous-selected={} previous-techniques={}",
        first ? "first" : "changed",
        g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
        frame.submitted_frame, NativeLocalLightLoopName(frame.kind), frame.caller,
        frame.arguments[0], frame.arguments[1], frame.arguments[2], frame.arguments[3],
        frame.primary_base, frame.primary_count, frame.secondary_base, frame.secondary_count,
        frame.bucket_count, frame.candidates.size(), frame.selected_instances.size(),
        frame.technique_calls, frame.cookie_fallbacks, frame.visibility_rejections,
        frame.shadow_unavailable, previous.primary_count, previous.secondary_count,
        previous.selected_count, previous.technique_calls);
  }
}

class ScopedNativeLocalLightLoop {
 public:
  ScopedNativeLocalLightLoop(NativeLocalLightLoopKind kind, PPCContext& ctx, uint8_t* base)
      : active_(IsNativeMode() && IsNativeLightLoopTraceEnabled()) {
    if (active_) {
      g_native_local_light_loop_stack.push_back(BeginNativeLocalLightLoop(kind, ctx, base));
    }
  }

  ScopedNativeLocalLightLoop(const ScopedNativeLocalLightLoop&) = delete;
  ScopedNativeLocalLightLoop& operator=(const ScopedNativeLocalLightLoop&) = delete;

  ~ScopedNativeLocalLightLoop() {
    if (!active_ || g_native_local_light_loop_stack.empty()) {
      return;
    }
    FinishNativeLocalLightLoop(g_native_local_light_loop_stack.back());
    g_native_local_light_loop_stack.pop_back();
  }

 private:
  bool active_ = false;
};

struct NativeLocalLightTechniqueSite {
  NativeLocalLightLoopKind kind = NativeLocalLightLoopKind::kNone;
  NativeLocalLightSource source = NativeLocalLightSource::kNone;
  uint32_t instance = 0;
  const char* label = "unknown";
};

NativeLocalLightTechniqueSite ResolveNativeLocalLightTechniqueSite(uint8_t* base, PPCContext& ctx,
                                                                   uint32_t caller) {
  const uint32_t primary_base = LoadU32(base, kPrimaryDeferredLightListPointerGlobal);
  const uint32_t secondary_base = LoadU32(base, kSecondaryDeferredLightListPointerGlobal);
  switch (caller) {
    case 0x82207454:
      return {NativeLocalLightLoopKind::kCorona, NativeLocalLightSource::kSynthetic,
              0x822072D0, "corona-batch"};
    case 0x822B0E50:
    case 0x822B0ECC:
      return {NativeLocalLightLoopKind::kTypeThree, NativeLocalLightSource::kPrimary,
              primary_base ? primary_base + ctx.r29.u32 : 0, "type-three"};
    case 0x822B13A4:
    case 0x822B13C0:
    case 0x822B142C:
    case 0x822B1448:
      return {NativeLocalLightLoopKind::kPointSpot, NativeLocalLightSource::kPrimary,
              ctx.r30.u32 >= 80 ? ctx.r30.u32 - 80 : 0, "point-spot"};
    case 0x822B49D0:
    case 0x822B49E8:
    case 0x822B4A08:
    case 0x822B4A20:
      return {NativeLocalLightLoopKind::kShaft, NativeLocalLightSource::kSecondary,
              secondary_base ? secondary_base + ctx.r28.u32 : 0, "shaft-secondary"};
    case 0x822B4C58:
    case 0x822B4C74:
    case 0x822B4C90:
    case 0x822B4CAC:
      return {NativeLocalLightLoopKind::kShaft, NativeLocalLightSource::kPrimary,
              primary_base ? primary_base + ctx.r29.u32 : 0, "shaft-primary"};
    case 0x8234A734:
      return {NativeLocalLightLoopKind::kWaterFx, NativeLocalLightSource::kBucket,
              ctx.r19.u32 ? LoadU32(base, ctx.r19.u32) : 0, "waterFx-batch"};
    case 0x824F7614:
      return {NativeLocalLightLoopKind::kGlobalStencil, NativeLocalLightSource::kSynthetic,
              0x824F7328, "global-stencil"};
    default:
      break;
  }
  return {};
}

NativeLocalLightTechniqueSite ResolveNativeLocalLightBranchSite(uint8_t* base, PPCContext& ctx,
                                                                uint32_t caller) {
  const uint32_t primary_base = LoadU32(base, kPrimaryDeferredLightListPointerGlobal);
  switch (caller) {
    case 0x822B0C8C:
    case 0x822B0D5C:
      return {NativeLocalLightLoopKind::kTypeThree, NativeLocalLightSource::kPrimary,
              primary_base ? primary_base + ctx.r29.u32 : 0, "type-three"};
    case 0x822B104C:
    case 0x822B1120:
    case 0x822B1144:
      return {NativeLocalLightLoopKind::kPointSpot, NativeLocalLightSource::kPrimary,
              ctx.r30.u32 >= 80 ? ctx.r30.u32 - 80 : 0, "point-spot"};
    case 0x822B4B04:
    case 0x822B4B30:
      return {NativeLocalLightLoopKind::kShaft, NativeLocalLightSource::kPrimary,
              primary_base ? primary_base + ctx.r29.u32 : 0, "shaft-primary"};
    default:
      break;
  }
  return {};
}

NativeLocalLightLoopFrame* FindNativeLocalLightLoopFrame(NativeLocalLightLoopKind kind) {
  for (auto frame = g_native_local_light_loop_stack.rbegin();
       frame != g_native_local_light_loop_stack.rend(); ++frame) {
    if (frame->kind == kind) {
      return &*frame;
    }
  }
  return nullptr;
}

void TraceNativeApartmentBulbClassifier(uint8_t* base, PPCContext& ctx) {
  const uint32_t caller = uint32_t(ctx.lr);
  if (caller != 0x822B13A4 && caller != 0x822B13C0 && caller != 0x822B142C &&
      caller != 0x822B1448) {
    return;
  }

  const NativeLocalLightTechniqueSite site =
      ResolveNativeLocalLightTechniqueSite(base, ctx, caller);
  if (!site.instance) {
    return;
  }
  const std::array<uint32_t, 3> position_bits = {LoadU32(base, site.instance + 32),
                                                 LoadU32(base, site.instance + 36),
                                                 LoadU32(base, site.instance + 40)};
  if (position_bits[1] != 0xC3F92482u || position_bits[2] != 0x41A8A5E7u ||
      (position_bits[0] != 0x445F214Au && position_bits[0] != 0x445EA085u)) {
    return;
  }

  const uint32_t flags = LoadU32(base, site.instance + 72);
  const uint32_t stack = ctx.r1.u32;
  const std::array<uint32_t, 3> delta_bits = {
      LoadU32(base, stack + 144), LoadU32(base, stack + 148), LoadU32(base, stack + 152)};
  const uint32_t classifier_data = LoadU32(base, stack + 96);
  const uint32_t threshold_radius_bits = classifier_data ? LoadU32(base, classifier_data + 716) : 0;
  const uint32_t threshold_scale_bits = LoadU32(base, ctx.r16.u32 - 25992);
  const uint32_t numerator_bits = std::bit_cast<uint32_t>(float(ctx.f31.f64));

  const NativeApartmentBulbClassifierSnapshot snapshot{
      caller,      ctx.r3.u32,  ctx.r4.u32,  flags,         ctx.r26.u32,
      ctx.r29.u32, ctx.r28.u32, ctx.r31.u32, position_bits,
  };
  const uint64_t key = (uint64_t(position_bits[0]) << 32) | caller;
  bool first = false;
  bool changed = false;
  {
    std::lock_guard lock(g_native_local_light_event_mutex);
    auto [entry, inserted] = g_native_apartment_bulb_classifier_states.try_emplace(key);
    first = inserted;
    changed = inserted || !(entry->second == snapshot);
    if (changed) {
      entry->second = snapshot;
    }
  }
  if (!changed) {
    return;
  }

  const std::array<float, 3> delta = {std::bit_cast<float>(delta_bits[0]),
                                      std::bit_cast<float>(delta_bits[1]),
                                      std::bit_cast<float>(delta_bits[2])};
  const double delta_length_squared =
      std::fma(double(delta[0]), double(delta[0]),
               std::fma(double(delta[1]), double(delta[1]), double(delta[2]) * double(delta[2])));
  const double delta_length = delta_length_squared >= 0.0
                                  ? std::sqrt(delta_length_squared)
                                  : std::numeric_limits<double>::quiet_NaN();
  const double numerator = double(std::bit_cast<float>(numerator_bits));
  const double ratio =
      delta_length > 0.0 ? numerator / delta_length : std::numeric_limits<double>::infinity();
  const double threshold = double(std::bit_cast<float>(threshold_radius_bits)) *
                           double(std::bit_cast<float>(threshold_scale_bits));
  const bool predicate = ctx.r26.u32 == 1 && (ctx.r29.u32 & 0xFFu) == 1;
  const bool true_branch = caller == 0x822B13A4 || caller == 0x822B142C;
  const char* const stage =
      caller == 0x822B13A4 || caller == 0x822B13C0 ? "stencil" : "accumulation";

  REXLOG_INFO(
      "gta4-native-light-classifier: event={} sequence={} frame={} bulb={} "
      "instance={:08X} stage={} branch={} caller={:08X} technique={}:{} mode={} "
      "flags={:08X} bits=10:{},20:{},40:{},80:{},100:{},200:{},400:{} "
      "predicate={} consistent={} gate-r26={} result-r29={} selected-r28={} type-r31={} "
      "position={:.9g},{:.9g},{:.9g} delta={:.9g},{:.9g},{:.9g} "
      "delta-length={:.9g} numerator={:.9g} ratio={:.9g} threshold={:.9g} "
      "ratio-ge-threshold={} raw-delta={:08X},{:08X},{:08X} "
      "raw-radius={:08X} raw-scale={:08X} raw-numerator={:08X}",
      first ? "first" : "changed",
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
      GetNativeLightSubmittedFrame(base),
      position_bits[0] == 0x445F214Au ? "bulb-x892" : "bulb-x890", position_bits[0], stage,
      true_branch ? "predicate-true" : "predicate-false", caller, ctx.r3.u32,
      DeferredLightTechniqueName(ctx.r3.u32), ctx.r4.u32, flags, bool(flags & 0x10u),
      bool(flags & 0x20u), bool(flags & 0x40u), bool(flags & 0x80u), bool(flags & 0x100u),
      bool(flags & 0x200u), bool(flags & 0x400u), predicate, predicate == true_branch, ctx.r26.u32,
      ctx.r29.u32, ctx.r28.u32, ctx.r31.u32, std::bit_cast<float>(position_bits[0]),
      std::bit_cast<float>(position_bits[1]), std::bit_cast<float>(position_bits[2]), delta[0],
      delta[1], delta[2], delta_length, numerator, ratio, threshold, ratio >= threshold,
      delta_bits[0], delta_bits[1], delta_bits[2], threshold_radius_bits, threshold_scale_bits,
      numerator_bits);
}

void TraceNativeApartmentBulbSource(uint8_t* base, PPCContext& ctx) {
  const uint32_t position_pointer = ctx.r8.u32;
  if (!position_pointer) {
    return;
  }
  const std::array<uint32_t, 3> position_bits = {LoadU32(base, position_pointer),
                                                 LoadU32(base, position_pointer + 4),
                                                 LoadU32(base, position_pointer + 8)};
  if (position_bits[1] != 0xC3F92482u || position_bits[2] != 0x41A8A5E7u ||
      (position_bits[0] != 0x445F214Au && position_bits[0] != 0x445EA085u)) {
    return;
  }

  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t owner = ctx.r3.u32;
  const NativeApartmentBulbSourceSnapshot snapshot{
      caller,
      owner,
      owner ? LoadU32(base, owner) : 0,
      owner ? LoadU32(base, owner + 76) : 0,
      ctx.r4.u32,
      ctx.r5.u32,
      {ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32},
      position_bits,
      {std::bit_cast<uint32_t>(float(ctx.f1.f64)), std::bit_cast<uint32_t>(float(ctx.f2.f64)),
       std::bit_cast<uint32_t>(float(ctx.f3.f64)), std::bit_cast<uint32_t>(float(ctx.f4.f64)),
       std::bit_cast<uint32_t>(float(ctx.f5.f64)), std::bit_cast<uint32_t>(float(ctx.f6.f64))},
  };
  const uint64_t key = (uint64_t(position_bits[0]) << 32) | caller;
  bool first = false;
  bool changed = false;
  {
    std::lock_guard lock(g_native_local_light_event_mutex);
    auto [entry, inserted] = g_native_apartment_bulb_source_states.try_emplace(key);
    first = inserted;
    changed = inserted || !(entry->second == snapshot);
    if (changed) {
      entry->second = snapshot;
    }
  }
  if (!changed) {
    return;
  }

  REXLOG_INFO(
      "gta4-native-light-source: event={} sequence={} frame={} bulb={} instance={:08X} "
      "caller={:08X} owner-r3={:08X} owner-vtable={:08X} owner-flags={:08X} "
      "owner-bit-00100000={} type-r4={} flags-in-r5={:08X} "
      "bits=10:{},20:{},40:{},80:{},100:{},200:{},400:{} "
      "vectors-r6-r9={:08X},{:08X},{:08X},{:08X} "
      "f1-f6={:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g} "
      "raw-f1-f6={:08X},{:08X},{:08X},{:08X},{:08X},{:08X}",
      first ? "first" : "changed",
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
      GetNativeLightSubmittedFrame(base),
      position_bits[0] == 0x445F214Au ? "bulb-x892" : "bulb-x890", position_bits[0], caller,
      snapshot.owner, snapshot.owner_vtable, snapshot.owner_flags,
      bool(snapshot.owner_flags & 0x00100000u), snapshot.light_type, snapshot.flags,
      bool(snapshot.flags & 0x10u), bool(snapshot.flags & 0x20u), bool(snapshot.flags & 0x40u),
      bool(snapshot.flags & 0x80u), bool(snapshot.flags & 0x100u), bool(snapshot.flags & 0x200u),
      bool(snapshot.flags & 0x400u), snapshot.vector_pointers[0], snapshot.vector_pointers[1],
      snapshot.vector_pointers[2], snapshot.vector_pointers[3],
      std::bit_cast<float>(snapshot.float_argument_bits[0]),
      std::bit_cast<float>(snapshot.float_argument_bits[1]),
      std::bit_cast<float>(snapshot.float_argument_bits[2]),
      std::bit_cast<float>(snapshot.float_argument_bits[3]),
      std::bit_cast<float>(snapshot.float_argument_bits[4]),
      std::bit_cast<float>(snapshot.float_argument_bits[5]), snapshot.float_argument_bits[0],
      snapshot.float_argument_bits[1], snapshot.float_argument_bits[2],
      snapshot.float_argument_bits[3], snapshot.float_argument_bits[4],
      snapshot.float_argument_bits[5]);
}

void TraceNativeApartmentBulbConstruction(uint8_t* base, uint32_t caller, uint32_t destination,
                                          uint32_t light_type, uint32_t flags,
                                          uint32_t position_pointer, uint32_t direction_pointer,
                                          uint32_t tangent_pointer, uint32_t color_pointer,
                                          const std::array<uint32_t, 10>& preserved_registers) {
  if (!position_pointer) {
    return;
  }
  const std::array<uint32_t, 3> position_bits = {LoadU32(base, position_pointer),
                                                 LoadU32(base, position_pointer + 4),
                                                 LoadU32(base, position_pointer + 8)};
  if (position_bits[1] != 0xC3F92482u || position_bits[2] != 0x41A8A5E7u ||
      (position_bits[0] != 0x445F214Au && position_bits[0] != 0x445EA085u)) {
    return;
  }

  const NativeApartmentBulbConstructionSnapshot snapshot{
      caller,           destination,         light_type,      flags,
      position_pointer, direction_pointer,   tangent_pointer, color_pointer,
      position_bits,    preserved_registers,
  };
  const uint64_t key = (uint64_t(position_bits[0]) << 32) | caller;
  bool first = false;
  bool changed = false;
  {
    std::lock_guard lock(g_native_local_light_event_mutex);
    auto [entry, inserted] = g_native_apartment_bulb_construction_states.try_emplace(key);
    first = inserted;
    changed = inserted || !(entry->second == snapshot);
    if (changed) {
      entry->second = snapshot;
    }
  }
  if (!changed) {
    return;
  }

  const uint32_t written_type = destination ? LoadU32(base, destination + 68) : 0;
  const uint32_t written_flags = destination ? LoadU32(base, destination + 72) : 0;
  // sub_821677B8 walks a source array with r31 as its byte offset and
  // *(r30) as the current array base. Reconstruct that pointer at the constructor
  // boundary so the asset/list flag can be compared with the constructed record.
  const uint32_t source_record =
      caller == 0x8216798C && preserved_registers[8]
          ? preserved_registers[9] + LoadU32(base, preserved_registers[8])
          : 0;
  const uint32_t source_word0 = source_record ? LoadU32(base, source_record) : 0;
  const uint32_t source_word1 = source_record ? LoadU32(base, source_record + 4) : 0;
  REXLOG_INFO(
      "gta4-native-light-construction: event={} sequence={} frame={} bulb={} "
      "instance={:08X} caller={:08X} destination={:08X} type={}:written={} "
      "flags={:08X}:written={:08X} bits=10:{},20:{},40:{},80:{},100:{},200:{},400:{} "
      "position-pointer={:08X} direction-pointer={:08X} tangent-pointer={:08X} "
      "color-pointer={:08X} source-record={:08X} source-words={:08X},{:08X} "
      "registers-r22-r31={:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X},{:08X}",
      first ? "first" : "changed",
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
      GetNativeLightSubmittedFrame(base),
      position_bits[0] == 0x445F214Au ? "bulb-x892" : "bulb-x890", position_bits[0], caller,
      destination, light_type, written_type, flags, written_flags, bool(flags & 0x10u),
      bool(flags & 0x20u), bool(flags & 0x40u), bool(flags & 0x80u), bool(flags & 0x100u),
      bool(flags & 0x200u), bool(flags & 0x400u), position_pointer, direction_pointer,
      tangent_pointer, color_pointer, source_record, source_word0, source_word1,
      preserved_registers[0], preserved_registers[1], preserved_registers[2],
      preserved_registers[3], preserved_registers[4], preserved_registers[5],
      preserved_registers[6], preserved_registers[7], preserved_registers[8],
      preserved_registers[9]);
}

void TraceNativeLocalLightTechniqueBegin(uint8_t* base, PPCContext& ctx) {
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t technique = ctx.r3.u32;
  const uint32_t mode = ctx.r4.u32;
  const NativeLocalLightTechniqueSite site =
      ResolveNativeLocalLightTechniqueSite(base, ctx, caller);
  if (site.kind == NativeLocalLightLoopKind::kNone || !site.instance) {
    return;
  }

  const bool verbose_loop_trace = IsNativeLightLoopTraceEnabled();
  if (verbose_loop_trace) {
    NativeLocalLightLoopFrame* frame = FindNativeLocalLightLoopFrame(site.kind);
    if (frame) {
      ++frame->technique_calls;
      frame->selected_instances.insert(site.instance);
    }
  }

  // Cached technique command lists are built before a physical light selects
  // them, so replay-time provenance comes from this thread-local scope. Keep
  // the scope active for the base light trace even when the high-volume loop
  // inventory is disabled; otherwise cached VS1/PS5/PS9 draws lose their light
  // and technique identity and cannot be targeted safely by diagnostics.
  g_native_local_light_context_stack.push_back({GetNativeLightTraceContext(),
                                                GetNativeLightTraceTechnique(),
                                                GetNativeLightTraceMode(), site.instance, caller});
  SetNativeLightTraceContext(site.instance);
  SetNativeLightTraceTechnique(technique);
  SetNativeLightTraceMode(mode);

  if (verbose_loop_trace) {
    const uint64_t key = (uint64_t(site.instance) << 32) | caller;
    bool first = false;
    bool changed = false;
    std::pair<uint32_t, uint32_t> previous{};
    {
      std::lock_guard lock(g_native_local_light_event_mutex);
      auto [entry, inserted] = g_native_local_light_technique_event_states.try_emplace(key);
      first = inserted;
      previous = entry->second;
      changed = inserted || entry->second.first != technique || entry->second.second != mode;
      if (changed) {
        entry->second = {technique, mode};
      }
    }
    if (changed) {
      REXLOG_INFO(
          "gta4-native-local-light: point=technique-begin event={} sequence={} frame={} "
          "loop={} source={} label={} instance={:08X} caller={:08X} "
          "technique={}:{} mode={} previous-technique={} previous-mode={} context-depth={}",
          first ? "first" : "changed",
          g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
          GetNativeLightSubmittedFrame(base), NativeLocalLightLoopName(site.kind),
          NativeLocalLightSourceName(site.source), site.label, site.instance, caller, technique,
          DeferredLightTechniqueName(technique), mode, previous.first, previous.second,
          g_native_local_light_context_stack.size());
    }
  }
}

bool IsNativeLocalLightTechniqueEndCaller(uint32_t caller) {
  switch (caller) {
    case 0x822077A0:
    case 0x822B0EDC:
    case 0x822B13D0:
    case 0x822B1458:
    case 0x822B49DC:
    case 0x822B4A14:
    case 0x822B4A2C:
    case 0x822B4C68:
    case 0x822B4CA0:
    case 0x822B4CBC:
    case 0x8234AA38:
    case 0x824F767C:
      return true;
    default:
      return false;
  }
}

void TraceNativeLocalLightTechniqueEnd(uint8_t* base, uint32_t caller) {
  if (!IsNativeLocalLightTechniqueEndCaller(caller) || g_native_local_light_context_stack.empty()) {
    return;
  }
  const NativeLocalLightTechniqueContext context = g_native_local_light_context_stack.back();
  g_native_local_light_context_stack.pop_back();
  SetNativeLightTraceContext(context.previous_context);
  SetNativeLightTraceTechnique(context.previous_technique);
  SetNativeLightTraceMode(context.previous_mode);
  if (IsNativeLightTraceDetailEnabled()) {
    REXLOG_INFO(
        "gta4-native-local-light: point=technique-end sequence={} frame={} instance={:08X} "
        "begin-caller={:08X} end-caller={:08X} context-depth={}",
        g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
        GetNativeLightSubmittedFrame(base), context.instance, context.caller, caller,
        g_native_local_light_context_stack.size());
  }
}

void MarkNativeLocalLightBranch(uint8_t* base, PPCContext& ctx, uint32_t caller,
                                NativeLocalLightOutcome outcome, const char* reason) {
  const NativeLocalLightTechniqueSite site = ResolveNativeLocalLightBranchSite(base, ctx, caller);
  if (site.kind == NativeLocalLightLoopKind::kNone || !site.instance) {
    return;
  }
  if (NativeLocalLightLoopFrame* frame = FindNativeLocalLightLoopFrame(site.kind)) {
    frame->dynamic_outcomes[site.instance] = outcome;
    if (outcome == NativeLocalLightOutcome::kVisibilityRejected) {
      ++frame->visibility_rejections;
    }
  }
  REXLOG_INFO(
      "gta4-native-local-light: point=skip-branch sequence={} frame={} loop={} source={} "
      "instance={:08X} caller={:08X} reason={}",
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
      GetNativeLightSubmittedFrame(base), NativeLocalLightLoopName(site.kind),
      NativeLocalLightSourceName(site.source), site.instance, caller, reason);
}

void TraceNativeLocalLightShadowUnavailable(uint8_t* base, PPCContext& ctx, uint32_t caller) {
  const NativeLocalLightTechniqueSite site = ResolveNativeLocalLightBranchSite(base, ctx, caller);
  if (site.kind == NativeLocalLightLoopKind::kNone || !site.instance) {
    return;
  }
  if (NativeLocalLightLoopFrame* frame = FindNativeLocalLightLoopFrame(site.kind)) {
    ++frame->shadow_unavailable;
  }
  REXLOG_INFO(
      "gta4-native-local-light: point=branch sequence={} frame={} loop={} source={} "
      "instance={:08X} caller={:08X} result=shadow-unavailable-fallback",
      g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
      GetNativeLightSubmittedFrame(base), NativeLocalLightLoopName(site.kind),
      NativeLocalLightSourceName(site.source), site.instance, caller);
}

struct CloudGuestStateSnapshot {
  uint32_t selected_slot = 0;
  uint32_t producer_slot = 0;
  std::array<uint64_t, 2> slot_hashes{};
  std::array<std::array<uint32_t, kCloudConsumedFieldOffsets.size()>, 2> consumed_fields{};
};

struct CloudProceduralSnapshot {
  uint32_t sky = 0;
  uint32_t procedural = 0;
  uint32_t backing = 0;
  uint32_t backing_vtable = 0;
  bool sky_valid = false;
  bool backing_valid = false;
  std::array<uint32_t, kCloudSkyProceduralFieldOffsets.size()> sky_fields{};
  std::array<uint32_t, kCloudProceduralFieldOffsets.size()> procedural_fields{};
  std::array<uint32_t, kCloudProceduralBackingFieldOffsets.size()> backing_fields{};
};

CloudGuestStateSnapshot CaptureCloudGuestState(uint8_t* base) {
  CloudGuestStateSnapshot snapshot{};
  snapshot.selected_slot = LoadU32(base, kCloudDoubleBufferIndexGlobal);
  snapshot.producer_slot = LoadU32(base, kCloudDoubleBufferProducerIndexGlobal);
  for (uint32_t slot = 0; slot < snapshot.slot_hashes.size(); ++slot) {
    const uint32_t slot_address = kCloudDoubleBufferBase + slot * kCloudDoubleBufferStride;
    snapshot.slot_hashes[slot] =
        XXH3_64bits(GuestPointer(base, slot_address), kCloudDoubleBufferStride);
    for (uint32_t field = 0; field < kCloudConsumedFieldOffsets.size(); ++field) {
      snapshot.consumed_fields[slot][field] =
          LoadU32(base, slot_address + kCloudConsumedFieldOffsets[field]);
    }
  }
  return snapshot;
}

CloudProceduralSnapshot CaptureCloudProceduralState(uint8_t* base) {
  CloudProceduralSnapshot snapshot{};
  snapshot.sky = LoadU32(base, kCloudSkyObjectGlobal);
  if (!snapshot.sky) {
    return snapshot;
  }
  snapshot.sky_valid = true;
  snapshot.procedural = snapshot.sky + kCloudProceduralObjectOffset;
  for (uint32_t field = 0; field < snapshot.sky_fields.size(); ++field) {
    snapshot.sky_fields[field] =
        LoadU32(base, snapshot.sky + kCloudSkyProceduralFieldOffsets[field]);
  }
  for (uint32_t field = 0; field < snapshot.procedural_fields.size(); ++field) {
    snapshot.procedural_fields[field] =
        LoadU32(base, snapshot.procedural + kCloudProceduralFieldOffsets[field]);
  }
  snapshot.backing = LoadU32(base, snapshot.procedural + kCloudProceduralBackingPointerOffset);
  if (!snapshot.backing) {
    return snapshot;
  }
  snapshot.backing_vtable = LoadU32(base, snapshot.backing);
  if (snapshot.backing_vtable != kCloudProceduralBackingVtable) {
    return snapshot;
  }
  snapshot.backing_valid = true;
  for (uint32_t field = 0; field < snapshot.backing_fields.size(); ++field) {
    snapshot.backing_fields[field] =
        LoadU32(base, snapshot.backing + kCloudProceduralBackingFieldOffsets[field]);
  }
  return snapshot;
}

std::string FormatCloudGuestState(const CloudGuestStateSnapshot& snapshot) {
  std::string result =
      fmt::format("producer={} consumer={} hashes={:016X}/{:016X}", snapshot.producer_slot,
                  snapshot.selected_slot, snapshot.slot_hashes[0], snapshot.slot_hashes[1]);
  for (uint32_t slot = 0; slot < snapshot.consumed_fields.size(); ++slot) {
    result += fmt::format(" slot{}=[", slot);
    for (uint32_t field = 0; field < kCloudConsumedFieldOffsets.size(); ++field) {
      const uint32_t word = snapshot.consumed_fields[slot][field];
      result += fmt::format("{}+{}:{:08X}:{:.9g}", field ? "," : "",
                            kCloudConsumedFieldOffsets[field], word, std::bit_cast<float>(word));
    }
    result += "]";
  }
  return result;
}

std::string FormatCloudProceduralState(const CloudProceduralSnapshot& snapshot) {
  std::string result = fmt::format(
      "sky={:08X}:{} proc={:08X} backing={:08X} vtable={:08X}:{}", snapshot.sky, snapshot.sky_valid,
      snapshot.procedural, snapshot.backing, snapshot.backing_vtable, snapshot.backing_valid);
  if (!snapshot.sky_valid) {
    return result;
  }
  result += " sky-fields=[";
  for (uint32_t field = 0; field < snapshot.sky_fields.size(); ++field) {
    const uint32_t word = snapshot.sky_fields[field];
    result += fmt::format("{}+{:X}:{:08X}:{:.9g}", field ? "," : "",
                          kCloudSkyProceduralFieldOffsets[field], word, std::bit_cast<float>(word));
  }
  result += "] proc-fields=[";
  for (uint32_t field = 0; field < snapshot.procedural_fields.size(); ++field) {
    const uint32_t word = snapshot.procedural_fields[field];
    result += fmt::format("{}+{:X}:{:08X}:{:.9g}", field ? "," : "",
                          kCloudProceduralFieldOffsets[field], word, std::bit_cast<float>(word));
  }
  result += "] backing-fields=[";
  if (snapshot.backing_valid) {
    for (uint32_t field = 0; field < snapshot.backing_fields.size(); ++field) {
      const uint32_t word = snapshot.backing_fields[field];
      result +=
          fmt::format("{}+{:X}:{:08X}:{:.9g}", field ? "," : "",
                      kCloudProceduralBackingFieldOffsets[field], word, std::bit_cast<float>(word));
    }
  }
  result += "]";
  return result;
}

uint32_t BeginCloudGuestTrace(std::atomic<uint32_t>& counter) {
  const uint32_t limit = REXCVAR_QUERY(uint32_t, gta4_trace_cloud_frames);
  if (!limit) {
    return 0;
  }
  const uint32_t ordinal = counter.fetch_add(1, std::memory_order_relaxed) + 1;
  return ordinal <= limit ? ordinal : 0;
}

const char* IdentifyDeferredWrapperRole(uint8_t* base, uint32_t wrapper) {
  if (!wrapper) {
    return "none";
  }
  constexpr std::array<const char*, 9> roles = {"gbuffer-0",    "gbuffer-1",    "gbuffer-2",
                                                "gbuffer-z",    "gbuffer-0-aa", "gbuffer-1-aa",
                                                "gbuffer-2-aa", "gbuffer-z-aa", "depth-alias"};
  for (size_t index = 0; index < kDeferredFullSizeWrapperGlobals.size(); ++index) {
    if (LoadU32(base, kDeferredFullSizeWrapperGlobals[index]) == wrapper) {
      return roles[index];
    }
  }
  if (LoadU32(base, kDeferredAliasGlobal) == wrapper) {
    return "gbuffer-2-alias";
  }
  return "other";
}

uint64_t LoadU64(uint8_t* base, uint32_t address) {
  return __builtin_bswap64(*reinterpret_cast<volatile uint64_t*>(GuestPointer(base, address)));
}

void StoreU8(uint8_t* base, uint32_t address, uint8_t value) {
  *reinterpret_cast<volatile uint8_t*>(GuestPointer(base, address)) = value;
}

void StoreU16(uint8_t* base, uint32_t address, uint16_t value) {
  *reinterpret_cast<volatile uint16_t*>(GuestPointer(base, address)) = __builtin_bswap16(value);
}

void StoreU32(uint8_t* base, uint32_t address, uint32_t value) {
  *reinterpret_cast<volatile uint32_t*>(GuestPointer(base, address)) = __builtin_bswap32(value);
}

void StoreU64(uint8_t* base, uint32_t address, uint64_t value) {
  *reinterpret_cast<volatile uint64_t*>(GuestPointer(base, address)) = __builtin_bswap64(value);
}

void StoreF32(uint8_t* base, uint32_t address, float value) {
  StoreU32(base, address, std::bit_cast<uint32_t>(value));
}

std::array<uint32_t, 16> CaptureLiveVertexTransform(uint8_t* base, uint32_t device) {
  std::array<uint32_t, 16> transform{};
  if (!base || !device) {
    return transform;
  }
  for (uint32_t index = 0; index < transform.size(); ++index) {
    transform[index] =
        LoadU32(base, device + kReplayVertexTransformConstantsOffset + index * sizeof(uint32_t));
  }
  return transform;
}

std::array<uint32_t, 16> CaptureSnapshotVertexTransform(const CapturedDrawSnapshot& snapshot) {
  std::array<uint32_t, 16> transform{};
  if (!snapshot.valid) {
    return transform;
  }
  for (uint32_t index = 0; index < transform.size(); ++index) {
    uint32_t raw = 0;
    std::memcpy(&raw,
                snapshot.shader_constants.data() + kReplayVertexTransformSnapshotOffset +
                    index * sizeof(uint32_t),
                sizeof(raw));
    transform[index] = __builtin_bswap32(raw);
  }
  return transform;
}

bool IsKnownOffscreenVertexTransform(const std::array<uint32_t, 16>& transform) {
  return transform[12] == 0x431B959E && transform[13] == 0x4311C5BE &&
         transform[14] == 0x3C7DD5B0 && transform[15] == 0x415D1833;
}

float SnapFontCoordinate(float coordinate, uint32_t extent) {
  if (!extent || !std::isfinite(coordinate)) {
    return coordinate;
  }
  const float extent_float = float(extent);
  return std::round(coordinate * extent_float) / extent_float;
}

template <size_t Size>
bool GuestStringEquals(uint8_t* base, uint32_t address, const char (&expected)[Size]) {
  if (!address) {
    return false;
  }
  for (size_t index = 0; index < Size; ++index) {
    if (LoadU8(base, address + uint32_t(index)) != uint8_t(expected[index])) {
      return false;
    }
  }
  return true;
}

bool IsDeferredAaResourceName(uint8_t* base, uint32_t address) {
  return GuestStringEquals(base, address, "_DEFERRED_GBUFFER_Z_AA_") ||
         GuestStringEquals(base, address, "_DEFERRED_GBUFFER_0_AA_") ||
         GuestStringEquals(base, address, "_DEFERRED_GBUFFER_1_AA_") ||
         GuestStringEquals(base, address, "_DEFERRED_GBUFFER_2_AA_");
}

struct ReflectionResourceName {
  ReflectionFamily family;
  ReflectionRole role;
  uint32_t logical_width;
  uint32_t logical_height;
  const char* name;
};

bool GetReflectionResourceName(uint8_t* base, uint32_t address, ReflectionResourceName& result) {
  if (GuestStringEquals(base, address, "MIRROR_RT")) {
    result = {ReflectionFamily::kMirror, ReflectionRole::kColor, 320, 180, "MIRROR_RT"};
  } else if (GuestStringEquals(base, address, "MIRROR_DT")) {
    result = {ReflectionFamily::kMirror, ReflectionRole::kDepth, 320, 180, "MIRROR_DT"};
  } else if (GuestStringEquals(base, address, "WATER_REFLECTION_COLOUR")) {
    result = {ReflectionFamily::kWater, ReflectionRole::kColor, 320, 180,
              "WATER_REFLECTION_COLOUR"};
  } else if (GuestStringEquals(base, address, "WATER_REFLECTION_DEPTH")) {
    result = {ReflectionFamily::kWater, ReflectionRole::kDepth, 320, 180, "WATER_REFLECTION_DEPTH"};
  } else if (GuestStringEquals(base, address, "REFLECTION_MAP_COLOUR")) {
    result = {ReflectionFamily::kEnvironment, ReflectionRole::kColor, 256, 256,
              "REFLECTION_MAP_COLOUR"};
  } else if (GuestStringEquals(base, address, "REFLECTION_MAP_DEPTH")) {
    result = {ReflectionFamily::kEnvironment, ReflectionRole::kDepth, 256, 256,
              "REFLECTION_MAP_DEPTH"};
  } else {
    return false;
  }
  return true;
}

std::string_view GetReflectionResolutionSelection(ReflectionFamily family) {
  const std::string* override_value = nullptr;
  switch (family) {
    case ReflectionFamily::kMirror:
      override_value = &REXCVAR_GET(gta4_mirror_reflection_resolution);
      break;
    case ReflectionFamily::kWater:
      override_value = &REXCVAR_GET(gta4_water_reflection_resolution);
      break;
    case ReflectionFamily::kEnvironment:
      override_value = &REXCVAR_GET(gta4_environment_reflection_resolution);
      break;
  }
  if (override_value && *override_value != "inherit") {
    return *override_value;
  }
  return REXCVAR_GET(gta4_reflection_resolution);
}

std::pair<uint32_t, uint32_t> GetReflectionPhysicalExtent(const ReflectionResourceName& resource) {
  const std::string_view selection = GetReflectionResolutionSelection(resource.family);
  if (selection == "original") {
    return {resource.logical_width, resource.logical_height};
  }
  // The wall mirror of a flat in between (the stock image is 320x180)
  if (selection == "360p") return {resource.logical_width * 2, resource.logical_height * 2};
  if (selection == "540p") return {resource.logical_width * 3, resource.logical_height * 3};
  if (selection == "1080p") {
    return resource.family == ReflectionFamily::kEnvironment
               ? std::pair<uint32_t, uint32_t>{1024, 1024}
               : std::pair<uint32_t, uint32_t>{1920, 1080};
  }

  uint32_t target_height = 1440;
  const std::string_view cap = REXCVAR_GET(gta4_reflection_resolution_cap);
  if (cap == "1080p") {
    target_height = 1080;
  } else if (cap == "display") {
    auto* runtime = rex::Runtime::instance();
    auto* window = runtime ? runtime->display_window() : nullptr;
    if (window && window->GetActualPhysicalHeight()) {
      target_height = window->GetActualPhysicalHeight();
    }
  }

  if (resource.family == ReflectionFamily::kEnvironment) {
    const uint32_t square_extent = target_height <= 1080   ? 1024
                                   : target_height <= 2160 ? 2048
                                                           : 4096;
    return {square_extent, square_extent};
  }
  const uint64_t scaled_width = uint64_t(target_height) * 16 + 4;
  return {uint32_t(scaled_width / 9), target_height};
}

uint32_t GetReflectionSampleCountOverride() {
  const std::string_view selection = REXCVAR_GET(gta4_reflection_aa);
  if (selection == "off") {
    return 1;
  }
  if (selection == "2x") {
    return 2;
  }
  if (selection == "4x") {
    return 4;
  }
  return 0;
}

double GetExteriorReflectionCaptureDistance() {
  const std::string_view selection = REXCVAR_GET(gta4_reflection_capture_distance);
  if (selection == "extended") {
    return 60.0;
  }
  if (selection == "far") {
    return 80.0;
  }
  if (selection == "near") {
    return 20.0;
  }
  return 40.0;
}

rex::system::IGraphicsSystem* GetNativeGraphicsSystem() {
  auto* runtime = rex::Runtime::instance();
  if (!runtime) {
    return nullptr;
  }
  auto* graphics = runtime->graphics_system();
  if (!graphics || graphics->GetTitleCommandAbi(kTitleId) != kTitleCommandAbi) {
    return nullptr;
  }
  return graphics;
}

// gta4_quest_hook_fastpath bit 0: only the bool "native ABI confirmed" is
// cached, after the first non-null result of the slow path: GetTitleCommandAbi
// is a constant and Runtime sets graphics_system_ once. Nothing dereferences
// through this cache: SubmitNativeCommand and the other users of the graphics
// system still load the pointer live (GetNativeGraphicsSystem /
// GetNativeGraphicsSystemLive below), since Runtime::Shutdown resets it.
std::atomic<bool> g_native_mode_confirmed{false};

GTA4_HOOK_NOINLINE bool IsNativeModeSlow() {
  const bool native = GetNativeGraphicsSystem() != nullptr;
  if (native) g_native_mode_confirmed.store(true, std::memory_order_relaxed);
  return native;
}

bool IsNativeMode() {
  if (QuestHookFast(kHookFastNativeMode) &&
      g_native_mode_confirmed.load(std::memory_order_relaxed)) [[likely]] {
    return true;
  }
  return IsNativeModeSlow();
}

// Bit 0, submit paths: GetNativeGraphicsSystem() without the constant ABI
// re-check (the virtual GetTitleCommandAbi) once it was confirmed. The pointer
// is still loaded live from the Runtime and null-checked by every caller, so
// a Runtime::Shutdown in between is seen exactly as before.
inline rex::system::IGraphicsSystem* GetNativeGraphicsSystemLive() {
  if (QuestHookFast(kHookFastNativeMode) &&
      g_native_mode_confirmed.load(std::memory_order_relaxed)) [[likely]] {
    auto* runtime = rex::Runtime::instance();
    return runtime ? runtime->graphics_system() : nullptr;
  }
  return GetNativeGraphicsSystem();
}

bool ShouldLogNativeHookCall(uint64_t call_count);

template <typename Command>
bool SubmitNativeCommand(const Command& command);

void RegisterNativeVirtualResource(uint32_t resource, VirtualResourceKind kind, uint32_t wrapper,
                                   uint32_t companion, uint32_t backing_width,
                                   uint32_t backing_height, uint32_t logical_width,
                                   uint32_t logical_height, uint32_t physical_width,
                                   uint32_t physical_height,
                                   VirtualResourceScaleDomain scale_domain,
                                   uint32_t constructor_caller) {
  if (!resource) {
    return;
  }
  RegisterVirtualResourceCommand command{};
  command.resource = resource;
  command.kind = kind;
  command.wrapper = wrapper;
  command.companion = companion;
  command.guest_backing_width = backing_width;
  command.guest_backing_height = backing_height;
  command.logical_width = logical_width;
  command.logical_height = logical_height;
  command.physical_width = physical_width;
  command.physical_height = physical_height;
  command.scale_domain = scale_domain;
  command.constructor_caller = constructor_caller;
  SubmitNativeCommand(command);
}
uint64_t NextNativeHookDiagnosticCall(std::atomic<uint64_t>& counter);

bool QueryNativeDeviceCapabilities(DeviceCapabilitiesResult& result) {
  QueryDeviceCapabilitiesCommand command{};
  if (auto* graphics = GetNativeGraphicsSystem()) {
    return graphics->ExecuteTitleCommand(kTitleId, kTitleCommandAbi, &command, sizeof(command),
                                         &result, sizeof(result));
  }
  return false;
}

bool QueryNativeTemporalUpscaler(uint32_t output_width, uint32_t output_height,
                                uint64_t sequence, TemporalUpscalerResult& result) {
  const auto requested = rex::cvar::GetFlagByName("gta4_native_upscaler");
  if (requested != "fsr3" && requested != "dlss") return false;
  QueryTemporalUpscalerCommand command;
  command.provider = requested == "fsr3" ? TemporalUpscalerProvider::kFsr3
                                        : TemporalUpscalerProvider::kDlss;
  const auto quality = rex::cvar::GetFlagByName("gta4_temporal_upscaler_quality");
  if (quality == "native") command.quality = TemporalUpscalerQuality::kNative;
  else if (quality == "quality") command.quality = TemporalUpscalerQuality::kQuality;
  else if (quality == "balanced") command.quality = TemporalUpscalerQuality::kBalanced;
  else if (quality == "performance") command.quality = TemporalUpscalerQuality::kPerformance;
  else if (quality == "ultra_performance") command.quality = TemporalUpscalerQuality::kUltraPerformance;
  else return false;
  command.output_width = output_width;
  command.output_height = output_height;
  command.sequence = sequence;
  if (auto* graphics = GetNativeGraphicsSystem()) {
    return graphics->ExecuteTitleCommand(kTitleId, kTitleCommandAbi, &command, sizeof(command),
                                         &result, sizeof(result));
  }
  return false;
}

SupersampledExtent GetNativePrimaryPhysicalExtent(uint32_t logical_width, uint32_t logical_height) {
  const uint32_t pixel_factor =
      g_native_supersampling_effective_factor.load(std::memory_order_acquire);
  if (pixel_factor == 1u) {
    return {logical_width, logical_height};
  }

  const auto physical = CalculateSupersampledExtent(logical_width, logical_height, pixel_factor);
  if (physical) {
    return *physical;
  }

  REXLOG_ERROR(
      "GTA4SSAA event=reject-resource factor={} logical={}x{} "
      "reason=physical-extent-overflow",
      pixel_factor, logical_width, logical_height);
  return {logical_width, logical_height};
}

void ApplyShadowDistanceScale(uint8_t* base) {
  // Below the stock range the shadow volume no longer contains tall nearby
  // casters: vehicle and ped shadows sink into the ground, leaving a sliver
  // under the body. Only longer ranges are allowed.
  const double configured_scale = std::max(
      1.0, REXCVAR_GET(gta4_shadow_distance_scale) * REXCVAR_GET(gta4_shadow_distance_guard_factor));
  static std::mutex shadow_range_mutex;
  static bool originals_captured = false;
  static std::array<float, kNativeShadowContextCount> original_ranges{};

  std::lock_guard lock(shadow_range_mutex);
  // Fewer directional shadow cascades for CPU-bound hosts (0 keeps stock).
  if (const uint32_t cascades = REXCVAR_GET(gta4_shadow_cascade_count); cascades != 0) {
    for (uint32_t context = 0; context < kNativeShadowContextCount; ++context) {
      const uint32_t address =
          kShadowQualityTable + context * kShadowQualityContextStride + kShadowQualityCascadeOffset;
      const uint32_t stock = LoadU32(base, address);
      if (cascades < stock) {
        StoreU32(base, address, cascades);
      }
    }
  }
  if (!originals_captured) {
    std::array<float, kNativeShadowContextCount> candidate_ranges{};
    for (uint32_t context = 0; context < kNativeShadowContextCount; ++context) {
      const uint32_t address =
          kShadowQualityTable + context * kShadowQualityContextStride + kShadowQualityRangeOffset;
      const float range = std::bit_cast<float>(LoadU32(base, address));
      if (!std::isfinite(range) || range <= 0.0f) {
        REXLOG_WARN(
            "gta4-native-quality: shadow context is not initialized context={} "
            "address={:08X} value={}; leaving ranges unchanged",
            context, address, range);
        return;
      }
      candidate_ranges[context] = range;
    }
    original_ranges = candidate_ranges;
    originals_captured = true;
  }

  std::array<float, kNativeShadowContextCount> scaled_ranges{};
  if (!CalculateNativeShadowRanges(original_ranges, configured_scale, scaled_ranges)) {
    REXLOG_WARN(
        "gta4-native-quality: invalid shadow distance multiplier={} or scaled range; "
        "leaving both contexts unchanged",
        configured_scale);
    return;
  }
  for (uint32_t context = 0; context < kNativeShadowContextCount; ++context) {
    const uint32_t address =
        kShadowQualityTable + context * kShadowQualityContextStride + kShadowQualityRangeOffset;
    StoreF32(base, address,
             g_quest_shadow_night.load(std::memory_order_relaxed) ? kQuestNightShadowRange
                                                                  : scaled_ranges[context]);
  }

  static std::atomic<uint64_t> override_count{0};
  const uint64_t override = NextNativeHookDiagnosticCall(override_count);
  if (ShouldLogNativeHookCall(override)) {
    REXLOG_INFO(
        "gta4-native-quality: shadow distance #{} multiplier={} context0={} -> {} "
        "context1={} -> {}",
        override, configured_scale, original_ranges.front(), scaled_ranges.front(),
        original_ranges.back(), scaled_ranges.back());
  }
}

struct NativeResolutionOverride {
  uint32_t width;
  uint32_t height;
  uint32_t display_width;
  uint32_t display_height;
  bool override_width;
  bool override_height;
  bool automatic_display;
  bool fsr1_active;

  bool active() const { return override_width || override_height; }
};

// The display window's physical size. On Android the game activity is locked
// to landscape, but on phones whose natural orientation is portrait the window
// can still be portrait when the title picks its resolution, before the
// rotation lands. That baked a portrait-shaped output (a 1440x3120 phone got a
// narrow strip in the middle of the landscape screen), so take the landscape
// shape of whatever size the window has right now.
std::pair<uint32_t, uint32_t> LandscapeDrawableSize() {
  auto* runtime = rex::Runtime::instance();
  auto* window = runtime ? runtime->display_window() : nullptr;
  uint32_t width = window ? window->GetActualPhysicalWidth() : 0;
  uint32_t height = window ? window->GetActualPhysicalHeight() : 0;
#if REX_PLATFORM_ANDROID
  // The VR eye frame is slightly taller than wide (the eye FOV is ~0.96:1); a
  // phone held in portrait is the only reason to swap.
  if (height > width && height > width + width / 4) std::swap(width, height);
#endif
  return {width, height};
}

NativeResolutionOverride GetNativeResolutionOverride(uint32_t requested_width,
                                                     uint32_t requested_height) {
  int32_t configured_width = REXCVAR_GET(video_mode_width);
  int32_t configured_height = REXCVAR_GET(video_mode_height);
  bool override_width = rex::cvar::HasNonDefaultValue("video_mode_width");
  bool override_height = rex::cvar::HasNonDefaultValue("video_mode_height");
  bool automatic_display = false;

  if (!override_width && !override_height) {
    int32_t preset_width = 0;
    int32_t preset_height = 0;
    if (rex::graphics::video_mode_util::TryGetResolutionPresetFromCVar(preset_width,
                                                                       preset_height)) {
      configured_width = preset_width;
      configured_height = preset_height;
      override_width = true;
      override_height = true;
    }
  }

  // Presentation is initialized before the runtime and the guest thread. If
  // no video mode was explicitly selected, use the finalized drawable size
  // so GTA IV constructs its render graph and projection for the display's
  // physical pixel resolution and aspect ratio from the first frame.
  if (!override_width && !override_height) {
    const auto [display_width, display_height] = LandscapeDrawableSize();
    if (display_width && display_height) {
      configured_width = int32_t(display_width);
      configured_height = int32_t(display_height);
      override_width = true;
      override_height = true;
      automatic_display = true;
    }
  }

  NativeResolutionOverride result{
      requested_width, requested_height, requested_width,   requested_height,
      override_width,  override_height,  automatic_display, false};
  if (override_width) {
    result.display_width = uint32_t(std::max(configured_width, 640));
  }
  if (override_height) {
    result.display_height = uint32_t(std::max(configured_height, 480));
  }
  result.width = result.display_width;
  result.height = result.display_height;

  // Resolution selects a pixel budget; aspect selects a shape within it. Auto
  // follows the drawable even with an explicit resolution preset. Limit both
  // dimensions uniformly before fitting, avoiding independent 4095px clamps.
  const auto [drawable_width, drawable_height] = LandscapeDrawableSize();
  const gta4::aspect::Extent drawable{drawable_width, drawable_height};
  const auto selected = gta4::aspect::resolution::Select(
      gta4::aspect::resolution::Limit({result.display_width, result.display_height}, 0x0FFF),
      REXCVAR_GET(gta4_aspect_ratio), drawable);
  result.display_width = result.width = selected.width;
  result.display_height = result.height = selected.height;
  if (const uint32_t cap = REXCVAR_GET(gta4_output_height_cap);
      cap >= 360 && result.display_height > cap) {
    // Same shape, fewer output pixels: FSR upscales to this size and the
    // presenter stretches the result to the display.
    result.display_width = result.width =
        std::max(2u, uint32_t(uint64_t(result.display_width) * cap / result.display_height) & ~1u);
    result.display_height = result.height = cap;
  }
  result.override_width |= result.display_width != requested_width;
  result.override_height |= result.display_height != requested_height;

  const uint32_t requested_ssaa_factor =
      GetAntiAliasingRoute(GetActiveAntiAliasingMode()).supersampling_pixel_factor;
  uint32_t effective_ssaa_factor = 1u;
  if (requested_ssaa_factor > 1u) {
    DeviceCapabilitiesResult capabilities{};
    const uint32_t maximum_dimension = QueryNativeDeviceCapabilities(capabilities)
                                           ? capabilities.max_image_dimension_2d
                                           : UINT32_MAX;
    const auto physical = CalculateSupersampledExtent(result.display_width, result.display_height,
                                                      requested_ssaa_factor, maximum_dimension);
    if (physical) {
      effective_ssaa_factor = requested_ssaa_factor;
      static std::atomic<bool> logged_ssaa_activation{false};
      if (!logged_ssaa_activation.exchange(true)) {
        REXLOG_INFO(
            "GTA4SSAA event=activate factor={} logical={}x{} physical={}x{} "
            "max-dimension={}",
            requested_ssaa_factor, result.display_width, result.display_height, physical->width,
            physical->height, maximum_dimension);
      }
    } else {
      static std::atomic<bool> logged_ssaa_rejection{false};
      if (!logged_ssaa_rejection.exchange(true)) {
        REXLOG_ERROR(
            "GTA4SSAA event=reject-runtime factor={} logical={}x{} max-dimension={} "
            "reason=physical-extent-unsupported",
            requested_ssaa_factor, result.display_width, result.display_height, maximum_dimension);
      }
    }
  }
  g_native_supersampling_effective_factor.store(effective_ssaa_factor, std::memory_order_release);

  const bool ssaa_active = requested_ssaa_factor > 1u;
  const bool fsr1_requested = REXCVAR_GET(gta4_native_upscaler) == "fsr1";
  const bool metalfx_requested=REXCVAR_GET(gta4_native_upscaler)=="metalfx";
  const bool hdr_requested = rex::cvar::Query<bool>("vulkan_hdr");
  DeviceCapabilitiesResult upscaling_capabilities{};
  const bool perceptual_before_hdr = fsr1_requested && hdr_requested &&
      QueryNativeDeviceCapabilities(upscaling_capabilities) &&
      (upscaling_capabilities.capabilities & kCapabilityPerceptualPresentationBeforeHdr);
  const auto upscaling = metalfx_requested
      ? SelectMetalFxRenderExtent(result.display_width,result.display_height,true,REXCVAR_GET(gta4_fsr1_quality),ssaa_active)
      : SelectFsr1RenderExtent(result.display_width, result.display_height,
          fsr1_requested, REXCVAR_GET(gta4_fsr1_quality), ssaa_active, hdr_requested, perceptual_before_hdr);
  result.width = upscaling.width; result.height = upscaling.height;
  result.fsr1_active = fsr1_requested&&upscaling.active();
  const auto selected_upscaler = REXCVAR_GET(gta4_native_upscaler);
  if (selected_upscaler == "fsr3" || selected_upscaler == "dlss") {
    TemporalUpscalerResult temporal;
    const bool ready = !ssaa_active &&
        QueryNativeTemporalUpscaler(result.display_width, result.display_height, 0, temporal) &&
        temporal.status == TemporalUpscalerStatus::kReady &&
        temporal.render_width >= 640 && temporal.render_height >= 360 &&
        temporal.render_width <= result.display_width && temporal.render_height <= result.display_height;
    if (ready) {
      result.width = temporal.render_width;
      result.height = temporal.render_height;
    }
    static std::atomic<uint32_t> temporal_extent_logs{0};
    if (temporal_extent_logs.fetch_add(1, std::memory_order_relaxed) < 8) {
      REXLOG_INFO("gta4-temporal-upscaler: requested={} quality={} ready={} status={} render={}x{} output={}x{}",
          selected_upscaler, rex::cvar::GetFlagByName("gta4_temporal_upscaler_quality"), ready,
          uint32_t(temporal.status), result.width, result.height, result.display_width, result.display_height);
      if (!ready) REXLOG_WARN("{} is unavailable for this scene/backend; rendering at native resolution", selected_upscaler);
    }
  }
  if(metalfx_requested){
    static std::atomic<uint32_t> metalfx_extent_logs{0};
    if(metalfx_extent_logs.fetch_add(1)<8)REXLOG_INFO("gta4-metalfx-upscaler: quality={} selection={} input={}x{} output={}x{}",REXCVAR_GET(gta4_fsr1_quality),uint32_t(upscaling.selection),result.width,result.height,result.display_width,result.display_height);
  }
  if (fsr1_requested) {
    static std::atomic<uint32_t> logged_upscaling{0};
    if (logged_upscaling.fetch_add(1, std::memory_order_relaxed) < 8) {
      REXLOG_INFO("gta4-native-upscaler: quality={} selection={} render={}x{} display={}x{} hdr={} perceptual-before-hdr={}",
          REXCVAR_GET(gta4_fsr1_quality), uint32_t(upscaling.selection), result.width, result.height,
          result.display_width, result.display_height, hdr_requested, perceptual_before_hdr);
      if (upscaling.selection == Fsr1Selection::kHdrInputUnsupported)
        REXLOG_WARN("gta4-native-upscaler: active backend converts to HDR before upscaling; using native resolution");
      else if (upscaling.selection == Fsr1Selection::kBelowRenderFloor)
        REXLOG_WARN("gta4-native-upscaler: FSR1 input would fall below the validated 640x360 scene floor; using native resolution");
    }
  }
  {
    std::lock_guard lock(g_native_resolution_mutex);
    g_native_resolution.render_width = result.width;
    g_native_resolution.render_height = result.height;
    g_native_resolution.display_width = result.display_width;
    g_native_resolution.display_height = result.display_height;
  }
  gta4::aspect::Publish({result.width, result.height},
                             {result.display_width, result.display_height});
  return result;
}

bool ShouldLogNativeHookCall(uint64_t call_count);

bool IsNativeDisplayResourceConstructorCaller(uint32_t return_address) {
  switch (return_address) {
    case 0x828BF2C0:
    case 0x828BF2F0:
    case 0x828BF318:
    case 0x828BF334:
    case 0x828BF354:
    case 0x828DBFE0:
    case 0x828DC2A8:
    case 0x82A504F4:
    case 0x82A5052C:
    case 0x82A50568:
      return true;
    default:
      return false;
  }
}

bool IsRageRenderTargetTextureConstructorCaller(uint32_t return_address) {
  switch (return_address) {
    // sub_828BEC78 creates the texture half of a RAGE render target through
    // one of these three D3D texture paths (2D, cube, or the default type).
    case 0x828BEFA8:
    case 0x828BEFEC:
    case 0x828BF014:
      return true;
    default:
      return false;
  }
}

bool ShouldUseNativeDisplayBacking(const PPCContext& ctx, uint32_t width, uint32_t height) {
  if (!IsNativeMode()) {
    return false;
  }
  if (IsNativeDisplayResourceConstructorCaller(ctx.lr)) {
    return width > kNativeBackingWidth || height > kNativeBackingHeight;
  }

  // The generic RAGE render-target factory also creates CPU-lockable textures
  // such as PHONE_SCREEN and PHOTO. Keep those smaller resources concretely
  // backed, and virtualize only targets exceeding the Xbox 360 render envelope.
  return IsRageRenderTargetTextureConstructorCaller(ctx.lr) &&
         (width > kOriginalRenderTargetWidth || height > kOriginalRenderTargetHeight);
}

uint32_t EncodeSurfaceResourceDimensions(uint32_t original, uint32_t width, uint32_t height) {
  return (original & kResourceNonDimensionMask) | ((width - 1) << 18) | ((height - 1) << 3);
}

uint32_t EncodeTextureResourceDimensions(uint32_t original, uint32_t width, uint32_t height) {
  return (original & kTextureNonDimensionMask) | ((width - 1) & kTextureDimensionFieldMask) |
         (((height - 1) & kTextureDimensionFieldMask) << 13);
}

void PatchNativeDisplayResourceDimensions(uint8_t* base, uint32_t resource, uint32_t width,
                                          uint32_t height, uint32_t return_address,
                                          const char* resource_kind, bool texture_layout) {
  if (!resource) {
    REXLOG_ERROR("gta4-native-resolution: {} construction failed caller={:08X} requested={}x{}",
                 resource_kind, return_address, width, height);
    return;
  }

  const uint32_t dimensions_address = resource + kResourcePackedDimensionsOffset;
  const uint32_t original_dimensions = LoadU32(base, dimensions_address);
  const uint32_t native_dimensions =
      texture_layout ? EncodeTextureResourceDimensions(original_dimensions, width, height)
                     : EncodeSurfaceResourceDimensions(original_dimensions, width, height);
  StoreU32(base, dimensions_address, native_dimensions);
  const SupersampledExtent physical = GetNativePrimaryPhysicalExtent(width, height);
  RegisterNativeVirtualResource(
      resource, texture_layout ? VirtualResourceKind::kTexture : VirtualResourceKind::kSurface, 0,
      0, std::min(width, kNativeBackingWidth), std::min(height, kNativeBackingHeight), width,
      height, physical.width, physical.height, VirtualResourceScaleDomain::kPrimaryScene,
      return_address);

  static std::atomic<uint64_t> patch_count{0};
  const uint64_t patch = NextNativeHookDiagnosticCall(patch_count);
  if (ShouldLogNativeHookCall(patch)) {
    REXLOG_INFO(
        "gta4-native-resolution: {} descriptor #{} caller={:08X} resource={:08X} "
        "requested={}x{} backing={}x{} packed={:08X}->{:08X}",
        resource_kind, patch, return_address, resource, width, height,
        std::min(width, kNativeBackingWidth), std::min(height, kNativeBackingHeight),
        original_dimensions, native_dimensions);
  }
}

bool PatchDeferredWrapperDimensions(uint8_t* base, uint32_t wrapper, uint32_t width,
                                    uint32_t height, uint32_t constructor_caller) {
  if (!wrapper || !width || !height || width > UINT16_MAX || height > UINT16_MAX) {
    return false;
  }

  StoreU16(base, wrapper + kDeferredWrapperPhysicalWidthOffset, uint16_t(width));
  StoreU16(base, wrapper + kDeferredWrapperPhysicalHeightOffset, uint16_t(height));
  StoreU16(base, wrapper + kDeferredWrapperLogicalWidthOffset, uint16_t(width));
  StoreU16(base, wrapper + kDeferredWrapperLogicalHeightOffset, uint16_t(height));

  const uint32_t surface = LoadU32(base, wrapper + kDeferredWrapperSurfaceOffset);
  if (surface) {
    const uint32_t dimensions_address = surface + kResourcePackedDimensionsOffset;
    StoreU32(base, dimensions_address,
             EncodeSurfaceResourceDimensions(LoadU32(base, dimensions_address), width, height));
  }

  const uint32_t texture = LoadU32(base, wrapper + kDeferredWrapperTextureOffset);
  if (texture) {
    const uint32_t dimensions_address = texture + kResourcePackedDimensionsOffset;
    StoreU32(base, dimensions_address,
             EncodeTextureResourceDimensions(LoadU32(base, dimensions_address), width, height));
  }

  const SupersampledExtent physical = GetNativePrimaryPhysicalExtent(width, height);

  RegisterNativeVirtualResource(surface, VirtualResourceKind::kSurface, wrapper, texture,
                                kNativeBackingWidth, kNativeBackingHeight, width, height,
                                physical.width, physical.height,
                                VirtualResourceScaleDomain::kPrimaryScene, constructor_caller);
  RegisterNativeVirtualResource(texture, VirtualResourceKind::kTexture, wrapper, surface,
                                kNativeBackingWidth, kNativeBackingHeight, width, height,
                                physical.width, physical.height,
                                VirtualResourceScaleDomain::kPrimaryScene, constructor_caller);

  return surface || texture;
}

bool PatchNativePackedDepthAlias(uint8_t* base, uint32_t alias_global,
                                 uint32_t source_wrapper, uint32_t constructor_caller) {
  // Compiled sub_828D9768 uses the alternate wrapper layout (+24/+28/+30).
  // sub_828D9608 returns the source wrapper's sampled texture at +72.
  const uint32_t wrapper = LoadU32(base, alias_global);
  if (!wrapper || !source_wrapper ||
      LoadU32(base, wrapper) != kDeferredPackedDepthAliasVtable ||
      LoadU32(base, LoadU32(base, source_wrapper) + 64) != 0x828D9608) {
    return false;
  }
  const uint32_t texture = LoadU32(base, wrapper + kDeferredPackedDepthAliasTextureOffset);
  const uint32_t source = LoadU32(base, source_wrapper + kDeferredWrapperTextureOffset);
  const uint32_t width = LoadU16(base, source_wrapper + kDeferredWrapperLogicalWidthOffset);
  const uint32_t height = LoadU16(base, source_wrapper + kDeferredWrapperLogicalHeightOffset);
  if (!texture || !source || !width || !height || width > 8192 || height > 8192) {
    return false;
  }
  StoreU16(base, wrapper + kDeferredPackedDepthAliasWidthOffset, uint16_t(width));
  StoreU16(base, wrapper + kDeferredPackedDepthAliasHeightOffset, uint16_t(height));
  StoreU32(base, texture + kResourcePackedDimensionsOffset,
           EncodeTextureResourceDimensions(
               LoadU32(base, texture + kResourcePackedDimensionsOffset), width, height));
  const auto physical = GetNativePrimaryPhysicalExtent(width, height);
  RegisterVirtualResourceCommand registration{};
  registration.resource = texture;
  registration.wrapper = wrapper;
  registration.companion = source;
  registration.guest_backing_width = kNativeBackingWidth;
  registration.guest_backing_height = kNativeBackingHeight;
  registration.logical_width = width;
  registration.logical_height = height;
  registration.physical_width = physical.width;
  registration.physical_height = physical.height;
  registration.scale_domain = VirtualResourceScaleDomain::kPrimaryScene;
  registration.constructor_caller = constructor_caller;
  registration.packed_depth_source = source;
  return SubmitNativeCommand(registration);
}

// sub_828D9768 allocates a 52-byte D3D texture header, then binds the source
// resource's word at +32 masked by 0xFFFFF000 (returns 0x828D97C4 / 0x828D9834).
// Capture that exact header without reading backing pixels or resolving guest
// virtual methods. The address is an observation, not an allocation generation.
struct NativePackedDepthAliasHeaderTrace {
  bool read = false;
  std::array<uint32_t, 13> words{};
};

NativePackedDepthAliasHeaderTrace ReadNativePackedDepthAliasHeader(uint8_t* base,
                                                                 uint32_t texture) {
  NativePackedDepthAliasHeaderTrace result;
  // Last start address that contains the complete header in the guest range.
  if (!texture || texture > 0xFFFFFFCC) {
    return result;
  }
  constexpr std::array<uint32_t, 13> offsets = {0, 4, 8, 12, 16, 20, 24,
                                               28, 32, 36, 40, 44, 48};
  for (size_t word = 0; word < offsets.size(); ++word) {
    result.words[word] = LoadU32(base, texture + offsets[word]);
  }
  result.read = true;
  return result;
}

std::string FormatNativePackedDepthAliasHeader(const NativePackedDepthAliasHeaderTrace& header) {
  std::string result = "[";
  for (size_t word = 0; word < header.words.size(); ++word) {
    result += fmt::format("{}{:08X}", word ? "," : "", header.words[word]);
  }
  result += "]";
  return result;
}

std::string FormatNativePackedDepthAliasFetch(const NativePackedDepthAliasHeaderTrace& header) {
  // The six fetch words occupy header byte offsets 28, 32, 36, 40, 44, 48.
  return fmt::format("[{:08X},{:08X},{:08X},{:08X},{:08X},{:08X}]", header.words[7],
                     header.words[8], header.words[9], header.words[10], header.words[11],
                     header.words[12]);
}

void TraceNativePackedDepthAliasSetup(uint8_t* base, uint64_t setup, const char* phase,
                                    uint32_t caller, uint32_t mode, uint32_t target_width,
                                    uint32_t target_height) {
  if (!setup || setup > kDeferredPackedDepthAliasTraceSetupLimit ||
      !IsNativeLightProvenanceTraceEnabled()) {
    return;
  }

  const uint32_t source_wrapper = LoadU32(base, kDeferredGbufferZWrapperGlobal);
  const uint32_t source_surface =
      source_wrapper ? LoadU32(base, source_wrapper + kDeferredWrapperSurfaceOffset) : 0;
  const uint32_t source_texture =
      source_wrapper ? LoadU32(base, source_wrapper + kDeferredWrapperTextureOffset) : 0;
  const auto source_header = ReadNativePackedDepthAliasHeader(base, source_texture);
  const uint32_t source_surface_word32 = source_surface ? LoadU32(base, source_surface + 32) : 0;
  const uint32_t source_physical_width =
      source_wrapper ? LoadU16(base, source_wrapper + kDeferredWrapperPhysicalWidthOffset) : 0;
  const uint32_t source_physical_height =
      source_wrapper ? LoadU16(base, source_wrapper + kDeferredWrapperPhysicalHeightOffset) : 0;
  const uint32_t source_logical_width =
      source_wrapper ? LoadU16(base, source_wrapper + kDeferredWrapperLogicalWidthOffset) : 0;
  const uint32_t source_logical_height =
      source_wrapper ? LoadU16(base, source_wrapper + kDeferredWrapperLogicalHeightOffset) : 0;

  for (uint32_t alias_global : kDeferredPackedDepthAliasGlobals) {
    const uint32_t wrapper = LoadU32(base, alias_global);
    const uint32_t vtable = wrapper ? LoadU32(base, wrapper) : 0;
    const bool layout_matches = vtable == kDeferredPackedDepthAliasVtable;
    const uint32_t texture =
        layout_matches ? LoadU32(base, wrapper + kDeferredPackedDepthAliasTextureOffset) : 0;
    const uint32_t width =
        layout_matches ? LoadU16(base, wrapper + kDeferredPackedDepthAliasWidthOffset) : 0;
    const uint32_t height =
        layout_matches ? LoadU16(base, wrapper + kDeferredPackedDepthAliasHeightOffset) : 0;
    const auto header = ReadNativePackedDepthAliasHeader(base, texture);
    // The first alias is built from GBufferZ (return 0x824F497C). The second
    // uses the factory's slot +40 with r4=0 (return 0x824F49D4); the GBufferZ
    // fields below are only a comparison for that alias, not a source claim.
    const bool source_is_gbuffer_z = alias_global == kDeferredPackedDepthAliasGlobals.front();
    REXLOG_INFO(
        "gta4-native-light-producer: point=packed-depth-alias phase={} event={} setup={} "
        "submitted-frame={} source-pc=824F4730 caller={:08X} alias-constructor-return={:08X} "
        "mode={} target={}x{} alias-global={:08X} wrapper={:08X} vtable={:08X} "
        "layout-matches={} alias-size={}x{} texture={:08X} header-read={} header-bytes=52 "
        "header={} fetch={} physical-base-field={:08X} source-is-gbuffer-z={} "
        "gbuffer-z-global={:08X} gbuffer-z-wrapper={:08X} gbuffer-z-physical={}x{} "
        "gbuffer-z-logical={}x{} gbuffer-z-surface={:08X} gbuffer-z-surface-word32={:08X} "
        "gbuffer-z-surface-physical-base-field={:08X} gbuffer-z-texture={:08X} "
        "gbuffer-z-header-read={} gbuffer-z-header={} gbuffer-z-fetch={} "
        "gbuffer-z-texture-physical-base-field={:08X}",
        phase, g_native_title_light_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1,
        setup, GetNativeLightSubmittedFrame(base), caller,
        source_is_gbuffer_z ? 0x824F497C : 0x824F49D4, mode, target_width, target_height,
        alias_global, wrapper, vtable, layout_matches, width, height, texture, header.read,
        FormatNativePackedDepthAliasHeader(header), FormatNativePackedDepthAliasFetch(header),
        header.words[8] & 0xFFFFF000, source_is_gbuffer_z, kDeferredGbufferZWrapperGlobal,
        source_wrapper, source_physical_width, source_physical_height, source_logical_width,
        source_logical_height, source_surface, source_surface_word32,
        source_surface_word32 & 0xFFFFF000, source_texture, source_header.read,
        FormatNativePackedDepthAliasHeader(source_header),
        FormatNativePackedDepthAliasFetch(source_header), source_header.words[8] & 0xFFFFF000);
  }
}

bool RegisterNativeRenderTargetWrapper(uint8_t* base, uint32_t wrapper, uint32_t width,
                                       uint32_t height, uint32_t constructor_caller) {
  if (!wrapper || !width || !height) {
    return false;
  }

  const uint32_t surface = LoadU32(base, wrapper + kDeferredWrapperSurfaceOffset);
  const uint32_t texture = LoadU32(base, wrapper + kDeferredWrapperTextureOffset);
  if (!surface && !texture) {
    return false;
  }

  // The surface factory is host-virtualized for every non-trivial render
  // target. The texture factory intentionally keeps Xbox-envelope targets
  // concretely backed because some of them are CPU-lockable (PHONE_SCREEN and
  // PHOTO are examples). Pair both objects under one wrapper lifetime while
  // retaining their independently correct guest-backing extents.
  const bool texture_uses_placeholder =
      width > kOriginalRenderTargetWidth || height > kOriginalRenderTargetHeight;
  const uint32_t surface_backing_width = std::min(width, kNativeBackingWidth);
  const uint32_t surface_backing_height = std::min(height, kNativeBackingHeight);
  const uint32_t texture_backing_width =
      texture_uses_placeholder ? std::min(width, kNativeBackingWidth) : width;
  const uint32_t texture_backing_height =
      texture_uses_placeholder ? std::min(height, kNativeBackingHeight) : height;
  RegisterNativeVirtualResource(surface, VirtualResourceKind::kSurface, wrapper, texture,
                                surface_backing_width, surface_backing_height, width, height, width,
                                height, VirtualResourceScaleDomain::kLogical, constructor_caller);
  RegisterNativeVirtualResource(texture, VirtualResourceKind::kTexture, wrapper, surface,
                                texture_backing_width, texture_backing_height, width, height, width,
                                height, VirtualResourceScaleDomain::kLogical, constructor_caller);
  return true;
}

bool IsCachedListCommandType(CommandType type) {
  switch (type) {
    case CommandType::kSetRenderState:
    case CommandType::kSetPixelShader:
    case CommandType::kSetVertexShader:
    case CommandType::kSetVertexDeclaration:
    case CommandType::kSetTexture:
    case CommandType::kSetDepthStencil:
    case CommandType::kSetRenderTarget:
    case CommandType::kSetVertexStream:
    case CommandType::kSetIndexBuffer:
    case CommandType::kDrawPrimitive:
    case CommandType::kDrawPrimitiveUp:
    case CommandType::kDrawIndexedPrimitive:
    case CommandType::kResolve:
    case CommandType::kClear:
      return true;
    case CommandType::kDeviceCreated:
    case CommandType::kDeviceDestroyed:
    case CommandType::kRegisterShader:
    case CommandType::kRegisterVertexDeclaration:
    case CommandType::kResourceUnlock:
    case CommandType::kTextureLock:
    case CommandType::kRenderPhaseMarker:
    case CommandType::kPresent:
    case CommandType::kQueryDeviceCapabilities:
    case CommandType::kRegisterReflectionTarget:
    case CommandType::kReleaseResource:
    case CommandType::kUpdateEnvironmentalData:
    case CommandType::kDepthSurfaceHandoff:
    case CommandType::kRegisterVirtualResource:
      return false;
    case CommandType::kQuestShadowDecision:  // T-hold: never cached (a replay would decide other frames)
      return false;
    default:
      return false;
  }
}

#include "gta4_phone_trace.inc"
#include "gta4_tv_trace.inc"
#include "gta4_fire_escape_trace.inc"

template <typename Command>
bool CaptureNativeCommand(const Command& command) {
  if (!NativeCaptureActive() || !IsCachedListCommandType(command.header.type)) {
    return false;
  }

  CapturedNativeCommand captured{};
  captured.type = command.header.type;
  captured.selector_mask = g_active_native_capture.selector_mask;
  captured.bytes.resize(sizeof(command));
  std::memcpy(captured.bytes.data(), &command, sizeof(command));

  if constexpr (std::is_same_v<Command, DrawPrimitiveCommand> ||
                std::is_same_v<Command, DrawPrimitiveUpCommand> ||
                std::is_same_v<Command, DrawIndexedPrimitiveCommand>) {
    CaptureDrawState(g_active_native_capture.base, command.device, captured.draw_snapshot);
  }

  if constexpr (std::is_same_v<Command, DrawIndexedPrimitiveCommand>) {
    const bool trace_gbuffer_snapshot =
        QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) &&
        (command.index_count == 5961 || command.index_count == 1056);
    if (trace_gbuffer_snapshot) {
      captured.draw_diagnostic_valid = true;
      captured.capture_frame =
          LoadU32(g_active_native_capture.base, command.device + kSubmittedFrameOffset);
      captured.capture_device = command.device;
      captured.capture_build_object = g_active_native_capture.build_object;
      captured.capture_command_ordinal = uint32_t(g_active_native_capture.commands.size() + 1);
      const NativeShaderBindingDiagnosticState bindings =
          CaptureNativeShaderBindings(command.device);
      captured.capture_vertex_shader = bindings.vertex_shader;
      captured.capture_pixel_shader = bindings.pixel_shader;
      captured.capture_vertex_declaration =
          LoadU32(g_active_native_capture.base, command.device + kVertexDeclarationOffset);
      captured.capture_index_buffer =
          LoadU32(g_active_native_capture.base, command.device + kIndexBufferOffset);
      captured.capture_constants_hash = XXH3_64bits(captured.draw_snapshot.shader_constants.data(),
                                                    captured.draw_snapshot.shader_constants.size());
      captured.capture_transform_hash = XXH3_64bits(
          captured.draw_snapshot.shader_constants.data() + kReplayVertexTransformSnapshotOffset,
          kReplayVertexTransformConstantsSize);
      captured.capture_transform = CaptureSnapshotVertexTransform(captured.draw_snapshot);
      REXLOG_INFO(
          "gta4-native-cause: point=cached-draw-capture frame={} build={:08X} "
          "ordinal={} selector={:08X} device={:08X} caller={:08X} draw={} "
          "primitive={} base={} start={} indices={} vs-handle={:08X} "
          "ps-handle={:08X} vdecl={:08X} ib={:08X} constants={:016X} "
          "transform={:016X} known-offscreen={} "
          "c8={:08X},{:08X},{:08X},{:08X} "
          "c9={:08X},{:08X},{:08X},{:08X} "
          "c10={:08X},{:08X},{:08X},{:08X} "
          "c11={:08X},{:08X},{:08X},{:08X}",
          captured.capture_frame, captured.capture_build_object, captured.capture_command_ordinal,
          captured.selector_mask, captured.capture_device, command.caller, command.draw_id,
          command.primitive_type, command.base_vertex, command.start_index, command.index_count,
          captured.capture_vertex_shader, captured.capture_pixel_shader,
          captured.capture_vertex_declaration, captured.capture_index_buffer,
          captured.capture_constants_hash, captured.capture_transform_hash,
          IsKnownOffscreenVertexTransform(captured.capture_transform),
          captured.capture_transform[0], captured.capture_transform[1],
          captured.capture_transform[2], captured.capture_transform[3],
          captured.capture_transform[4], captured.capture_transform[5],
          captured.capture_transform[6], captured.capture_transform[7],
          captured.capture_transform[8], captured.capture_transform[9],
          captured.capture_transform[10], captured.capture_transform[11],
          captured.capture_transform[12], captured.capture_transform[13],
          captured.capture_transform[14], captured.capture_transform[15]);
    }
  }

  if constexpr (std::is_same_v<Command, DrawPrimitiveUpCommand>) {
    if (command.vertex_data && command.vertex_data_size) {
      captured.payload.resize(command.vertex_data_size);
      std::memcpy(captured.payload.data(),
                  GuestPointer(g_active_native_capture.base, command.vertex_data),
                  captured.payload.size());
    }
  }

  if (PhoneTraceConfig().enabled) {
    captured.phone_capture = std::make_shared<PhoneTraceContext>();
    auto& phone = *captured.phone_capture;
    phone.event = NextPhoneEvent();
    phone.capture_object = g_active_native_capture.build_object;
    phone.capture_ordinal = uint32_t(g_active_native_capture.commands.size());
    phone.snapshot_valid = captured.draw_snapshot.valid;
    if constexpr (requires { command.device; }) {
      phone.device = command.device;
      phone.guest_frame = command.device ? LoadU32(g_active_native_capture.base, command.device + kSubmittedFrameOffset) : 0;
      phone.applied = CapturePhoneGuestState(g_active_native_capture.base, command.device);
    }
  }
  if (g_fire_context.occurrence) captured.fire_capture = std::make_shared<FireTraceContext>(g_fire_context);
  g_active_native_capture.commands.push_back(std::move(captured));
  return true;
}

// gta4_quest_hook_fastpath bits 2/3: GTA4_HelpTraceNativeSubmission returns at once
// unless this thread's g_help_execution is non-null, which needs g_help_trace_raised
// (bit 2) and a non-zero g_help_execution_live (bit 3); test them inline so the
// out-of-line call (and its TLS read) is skipped.
inline void QuestHelpTraceNativeSubmission(uint32_t type, uint32_t device, bool accepted,
                                           bool captured) {
  const uint32_t fast = g_quest_hook_fastpath.load(std::memory_order_relaxed);
  if ((fast & kHookFastProbes) && !g_help_trace_raised.load(std::memory_order_relaxed)) [[likely]]
    return;
  if ((fast & kHookFastCaptureGates) && !g_help_execution_live.load(std::memory_order_relaxed))
    return;
  GTA4_HelpTraceNativeSubmission(type, device, accepted, captured);
}

template <typename Command>
bool SubmitNativeCommandBody(const Command& command);
// gta4_quest_sun_stagger_log, read only: inside cascade 0 of the sun pass the render thread times each submission
// (the c0 stall split: where the redraw frames' 10-24 ms go). Off: one relaxed load.
template <typename Command>
GTA4_HOOK_COLD bool SstTimedSubmit(const Command& command) {
  const auto t0 = std::chrono::steady_clock::now();
  const bool accepted = SubmitNativeCommandBody(command);
  const uint64_t ns = uint64_t(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
  t_sst_submit_ns += ns;
  ++t_sst_submit_n;
  t_sst_submit_max = std::max(t_sst_submit_max, ns);
  if (t_sst_first_pending) {
    t_sst_first_pending = false;
    t_sst_submit_first = ns;
  }
  return accepted;
}
template <typename Command>
bool SubmitNativeCommand(const Command& command) {
  if (g_sst_on.load(std::memory_order_relaxed) && t_sst_time_submit) [[unlikely]]
    return SstTimedSubmit(command);
  return SubmitNativeCommandBody(command);
}
template <typename Command>
bool SubmitNativeCommandBody(const Command& command) {
  uint32_t help_device = 0;
  if constexpr (requires { command.device; }) help_device = command.device;
  if (CaptureNativeCommand(command)) {
    QuestHelpTraceNativeSubmission(uint32_t(command.header.type), help_device, true, true);
    return true;
  }
  if (auto* graphics = GetNativeGraphicsSystemLive()) {
    uint32_t phone_device = 0;
    if constexpr (requires { command.device; }) phone_device = command.device;
    // gta4_quest_fast_submit: where the inactive wrapper chain ends up anyway
    // (gpu_pass::Submit with no envelope).
    const uint32_t armed = g_native_trace_armed.load(std::memory_order_relaxed);
    bool accepted;
    if (!armed) {
      ++t_quest_fast_submits;
      accepted = graphics->SubmitTitleCommand(kTitleId, kTitleCommandAbi, &command, sizeof(command));
    } else {
      if (!(armed & kNativeTraceArmedOff)) ++t_quest_slow_submits;
      accepted = SubmitFireTracedCommand(&command, sizeof(command), phone_device);
    }
    QuestHelpTraceNativeSubmission(uint32_t(command.header.type), help_device, accepted, false);
    if (!accepted && QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kGuestHooks)) {
      static std::atomic<uint64_t> rejection_count{0};
      const uint64_t count = NextNativeHookDiagnosticCall(rejection_count);
      if (ShouldLogNativeHookCall(count)) {
        REXLOG_WARN("gta4-native-hook: rejected command #{} type={} size={}", count,
                    uint32_t(command.header.type), sizeof(command));
      }
    }
    return accepted;
  }
  QuestHelpTraceNativeSubmission(uint32_t(command.header.type), help_device, false, false);
  return false;
}

// gta4_quest_lean_state, quest/lean/lean_state.inc: the mode the Set* hooks run
// in. 0 (submit every Set* as before) while a cached command list is being
// built (its Set* must be captured, not applied) and while a fire/TV/phone
// trace, the phase statistics or a gpu-pass envelope is armed (they see the
// submitted commands); else the renderer's mode, latched at a captured Present:
// 1 note + submit (oracle O2), 2 note only. count: a Set* hook, which counts
// why it forced 0 while the renderer's mode is on (the renderer prints it and
// calls oracle O2 VACUOUS when such Set* dominate).
uint32_t QuestLeanHookStateMode(bool count = false) {
#if defined(__ANDROID__)
  const uint32_t mode = quest_lean::StateHookMode();
  if (!mode) [[likely]] return 0;
  uint32_t forced = quest_lean::kHookCountCount;
  if (NativeCaptureActive()) {
    forced = quest_lean::kHookForcedCapture;
  } else if (const uint32_t armed = g_native_trace_armed.load(std::memory_order_relaxed);
             armed & (kNativeTraceArmedTraces | kNativeTraceArmedPhaseStats |
                      kNativeTraceArmedGpuPass)) {
    forced = (armed & kNativeTraceArmedTraces)       ? quest_lean::kHookForcedTraces
             : (armed & kNativeTraceArmedPhaseStats) ? quest_lean::kHookForcedPhaseStats
                                                     : quest_lean::kHookForcedGpuPass;
  }
  if (forced == quest_lean::kHookCountCount) return mode;
  if (count) quest_lean::CountHook(forced);
  return 0;
#else
  (void)count;
  return 0;
#endif
}

// The Set* pass-throughs the hooks always make while the renderer's mode is on
// (the vector-font SetTexture, a cached-list replay's Set*), counted so oracle
// O2 can tell them from forced ones.
void QuestLeanCountFontPassthrough() {
#if defined(__ANDROID__)
  if (quest_lean::StateHookMode()) [[unlikely]] quest_lean::CountHook(quest_lean::kHookFont);
#endif
}

void QuestLeanCountReplayPassthrough(CommandType type) {
#if defined(__ANDROID__)
  if (quest_lean::StateHookMode() && quest_lean::IsSetType(type)) [[unlikely]]
    quest_lean::CountHook(quest_lean::kHookReplay);
#else
  (void)type;
#endif
}

// C1 Sh2-Sh4 (QuestC1Draw below). g_c1_on: the title-side cull latch (QuestC1OnPresent). g_c1_unsynced: the lean slots
// (quest_lean slot numbers) whose noted command may differ from what the worker got: set by every Set* the hooks submit
// while their lean mode is not 2 (it reaches the renderer around the notes: the producer's "last" moves, the noted slot
// does not) and -- every bit -- by each cached-list replay (its Set* go to the renderer directly) and by the switch-on;
// cleared by the slot's next mode-2 note (the producer emits it before the next queued command). g_c1_note_tid: the
// thread of the last mode-2 note (the noted slots are owner-only: QuestC1Draw keeps every draw of another thread).
// Updated only while g_c1_on (one relaxed load per Set* while off); std-only model nd_c1_live.h C1UnsyncedModel (host
// test MIRROR).
std::atomic<bool> g_c1_on{false};
std::atomic<uint64_t> g_c1_unsynced{~0ull};
std::atomic<int32_t> g_c1_note_tid{0};
inline void QuestC1NoteSlot(int slot, bool mode2) {
#if defined(__ANDROID__)
  if (slot < 0 || slot >= 64) return;
  const uint64_t bit = uint64_t{1} << slot;
  const uint64_t cur = g_c1_unsynced.load(std::memory_order_relaxed);
  if (mode2) {
    // The owner first (QuestC1Draw re-reads it after its slot reads), then the bit.
    const int32_t tid = int32_t(gettid());
    if (g_c1_note_tid.load(std::memory_order_relaxed) != tid) g_c1_note_tid.store(tid, std::memory_order_seq_cst);
    if (cur & bit) g_c1_unsynced.fetch_and(~bit, std::memory_order_relaxed);
  } else if (!(cur & bit)) {
    g_c1_unsynced.fetch_or(bit, std::memory_order_relaxed);
  }
#else
  (void)slot;
  (void)mode2;
#endif
}
// ReplayCachedNativeCommandList (not while building a list): its Set* bypass the hooks.
inline void QuestC1NoteReplay() {
  if (g_c1_on.load(std::memory_order_relaxed)) [[unlikely]] g_c1_unsynced.store(~0ull, std::memory_order_relaxed);
}

// SDC stage 1 (quest/sdc/sdc_prog.h; the hooks are with sub_828C4338 below): the static model call in progress on
// this thread (null: none) and the tap of the Set* notes made while its geometries are recorded.
struct SdcProgModel;
thread_local SdcProgModel* t_sdc_model = nullptr;
void SdcProgNoteSlot(SdcProgModel& model, int slot);

// A Set* hook's submission: mode 0 exactly SubmitNativeCommand; mode 1 the
// renderer also notes the command (its producer re-synthesizes it for the O2
// shadow state); mode 2 only the note (no SubmitTitleCommand, no capture lock):
// the producer emits the changed slots before the next queued command.
template <typename Command>
void SubmitNativeStateCommand(const Command& command, bool force = false) {
#if defined(__ANDROID__)
  if (t_sdc_model) [[unlikely]]  // SDC stage 1: the slots a recorded model's code notes
    SdcProgNoteSlot(*t_sdc_model, quest_lean::SlotOf(&command, sizeof(command)));
  const uint32_t lean_mode = QuestLeanHookStateMode(true);
  if (g_c1_on.load(std::memory_order_relaxed)) [[unlikely]]  // the mirror's unsynced bits
    QuestC1NoteSlot(quest_lean::SlotOf(&command, sizeof(command)), lean_mode == 2);
  if (const uint32_t lean = lean_mode) {
    quest_lean::StateNoteSet(&command, sizeof(command), force, lean);
    if (lean == 2) return;
    SubmitNativeCommand(command);
    quest_lean::StateTakeNoted();  // Not consumed when the renderer refused it early.
    return;
  }
#else
  (void)force;
#endif
  SubmitNativeCommand(command);
}

bool ShouldLogNativeHookCall(uint64_t call_count);

template <size_t Count>
bool LoadFiniteGuestFloats(uint8_t* base, uint32_t address, std::array<float, Count>& values) {
  uint32_t cursor = address;
  for (float& value : values) {
    value = std::bit_cast<float>(LoadU32(base, cursor));
    if (!std::isfinite(value)) {
      values = {};
      return false;
    }
    cursor += sizeof(uint32_t);
  }
  return true;
}

const FusionTimecycle* CapturedFusionModifier(uint8_t* base, uint32_t address) {
  if (!g_fusion_cycle_capture) return nullptr;
  auto it = g_fusion_cycle_capture->temporary_modifiers.find(address);
  if (it != g_fusion_cycle_capture->temporary_modifiers.end()) return &it->second;
  // Retail modifier table: 200 records, 188 bytes each, name hash at offset zero.
  if (address >= 0x82D2BD18 && address < 0x82D34FF8 &&
      (address - 0x82D2BD18) % 188 == 0)
    return FindFusionModifier(LoadU32(base, address));
  return nullptr;
}

EnvironmentalDataV2 CaptureEnvironmentalData(uint8_t* base, uint32_t postfx) {
  static std::atomic<uint64_t> source_sequence{0};
  EnvironmentalDataV2 data{};
  data.byte_size = sizeof(data);
  data.source_sequence = source_sequence.fetch_add(1, std::memory_order_relaxed) + 1;

  const uint32_t render_index = LoadU32(base, kPostFxTimecycleIndexGlobal);
  if (render_index < g_fusion_cycles.size()) {
    std::lock_guard lock(g_fusion_cycle_mutex);
    const auto& cycle = g_fusion_cycles[render_index];
    data.fog_far_clip = std::bit_cast<float>(LoadU32(base,
        kCloudDoubleBufferBase + render_index * kCloudDoubleBufferStride + 68));
    if (std::isfinite(data.fog_far_clip) && data.fog_far_clip > 0)
      data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kFogFarClip);
    if (cycle.valid) {
      data.fog_density = cycle.values.values[0];
      data.fog_height_falloff = cycle.values.values[1];
      data.fog_altitude_tweak = cycle.values.values[2];
      data.fog_power = cycle.values.values[3];
      data.sun_shafts_intensity = cycle.values.values[4];
      data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kFogDensity) |
          EnvironmentalFieldBit(EnvironmentalField::kFogHeightFalloff) |
          EnvironmentalFieldBit(EnvironmentalField::kFogAltitudeTweak) |
          EnvironmentalFieldBit(EnvironmentalField::kFogPower) |
          EnvironmentalFieldBit(EnvironmentalField::kSunShaftIntensity);
    }
  }
  if (g_captured_sun_payload.sky_valid) {
    data.azimuth_color_height = g_captured_sun_payload.azimuth_color_height;
    data.azimuth_east_strength = g_captured_sun_payload.azimuth_east_strength;
    data.sky_color_exposure = g_captured_sun_payload.sky_color_exposure;
    data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kAzimuthColorHeight) |
        EnvironmentalFieldBit(EnvironmentalField::kAzimuthEastStrength) |
        EnvironmentalFieldBit(EnvironmentalField::kSkyColorExposure);
  }

  if (g_captured_sun_payload.direction_valid) {
    data.sun_direction = g_captured_sun_payload.direction;
    data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kSunDirection);
  }
  if (g_captured_sun_payload.color_valid) {
    data.sun_color = g_captured_sun_payload.color;
    data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kSunColor);
  }

  data.time_step_seconds = std::bit_cast<float>(LoadU32(base, kGuestTimeStepGlobal));
  if (std::isfinite(data.time_step_seconds) && data.time_step_seconds >= 0.0f) {
    data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kTimeStepSeconds);
  } else {
    data.time_step_seconds = 0.0f;
  }

  // sub_822CFC00 uploads postfx[timecycle_index].field_168 through the
  // PPPDirectionalMotionBlurLength handle stored at postfx+0x2D8. Preserve the
  // uploaded scalar independently from the currently unavailable user scale.
  const uint32_t timecycle_index = LoadU32(base, kPostFxTimecycleIndexGlobal);
  if (postfx && timecycle_index <= kMaximumEnvironmentalContextIndex) {
    const uint32_t record = postfx + timecycle_index * kPostFxTimecycleStride;
    data.directional_motion_blur_length =
        std::bit_cast<float>(LoadU32(base, record + kPostFxDirectionalMotionBlurLengthOffset));
    if (std::isfinite(data.directional_motion_blur_length)) {
      data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kDirectionalMotionBlurLength);
    } else {
      data.directional_motion_blur_length = 0.0f;
    }
  }

  // sub_828BD648 publishes the active grcViewport through this guest global.
  // FusionFix's validated grcViewport layout names these raw float[4][4]
  // regions and the camera row consumed for altitude-dependent effects.
  const uint32_t viewport = LoadU32(base, kCurrentViewportGlobal);
  if (viewport) {
    if (LoadFiniteGuestFloats(base, viewport + kViewportViewOffset, data.view_matrix)) {
      data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kViewMatrix);
    }
    if (LoadFiniteGuestFloats(base, viewport + kViewportViewInverseOffset,
                              data.view_inverse_matrix)) {
      data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kViewInverseMatrix);
    }
    if (LoadFiniteGuestFloats(base, viewport + kViewportProjectionOffset, data.projection_matrix)) {
      data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kProjectionMatrix);
    }
    if (LoadFiniteGuestFloats(base, viewport + kViewportViewProjectionOffset,
                              data.view_projection_matrix)) {
      data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kViewProjectionMatrix);
      if (InvertEnvironmentalMatrix(data.view_projection_matrix, data.inverse_view_projection_matrix))
        data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kInverseViewProjectionMatrix);
    }
    if (LoadFiniteGuestFloats(base, viewport + kViewportCameraPositionOffset,
                              data.camera_position)) {
      data.camera_altitude = data.camera_position[2];
      data.valid_fields |= EnvironmentalFieldBit(EnvironmentalField::kCameraPosition) |
                           EnvironmentalFieldBit(EnvironmentalField::kCameraAltitude);
    }
  }

  return data;
}

// T-hold, title side (logic quest/m28/m28_thold.h, renderer quest/m28/m28_thold.inc, which defines the cvars
// gta4_quest_thold / _probe / _verify / _sbr / _phase / _neg). The title owns the sun-shadow hold decision: exactly
// once per title frame, on the Present thread (t_m28_present_thread), at the first draw / clear / resolve into the
// shadow targets (quest_m28c::ShadowTargets on the guest device), before that command is captured -- or at the Present
// when no shadow command reached the hooks this frame (a pass replayed from a cached list or no pass: `late`). Input
// I0: the last complete environment of the postfx submission (sub_822D1710; the sky's submission may carry another
// camera, P-T0 tells). The rule is the recorder's (quest_m28c::M12Decide) with the parameters the renderer's feedback
// reported at the previous Present. hold: the shadow window is not captured (quest_m28c::TitleDrop, as the shskip arm),
// the Present carries kQuestSourceSkipM28ShadowHold; night: the shadow draws are not captured. The decision is sent as
// kQuestShadowDecision (op 1) right away (the record also marks the window's place for S1). Not while a cached command
// list is being built (NativeCaptureActive: its replays run in other frames; counted capture_skips), not for commands
// of other threads (cross_thread). A cached-list replay closes the title's window (replay_in_window).
// Feedback: ExecuteTitleCommand(op 2) once per Present while any switch is on (switches, parameters, diag, killed,
// force serial); while all are off, every 8th Present reads gta4_quest_thold / _probe / _phase through the registry.
// The title does not own (records verdict notowned, the recorder's own rule) when the earlier version is not the plain
// rule (gta4_quest_shadow_update != 1 or gta4_native_shadow_interval != 1), diagnostic categories are on, the session
// fuse tripped, or the feedback query failed. A new force serial makes the next decision redraw (kFlagForce).
// Lines (logcat GTA4CPU every 150 frames while on): m28-thold-title ..., m28-thold-pt0 ... (probe bits 1/2/4);
// GTA4ND m28-thold-phase ... (gta4_quest_thold_phase, the C0a / C0c census hooks further below).
#if defined(__ANDROID__)
struct TholdEnvState {  // g_thold_env_mutex: the env submissions (render thread) and the probes
  bool valid = false;   // I0: the last complete postfx env
  float vi[16] = {};
  float sun[4] = {};
  uint64_t seq = 0;
  uint32_t this_frame = 0;  // submissions since the last Present
  uint8_t latest_src = 0;   // 0 none, 1 sky, 2 postfx
  uint64_t latest_seq = 0, postfx_seq = 0;
  bool gbuf_seen = false;   // SceneToGBuffer ran this frame (probe bit 4)
  float gbuf_vi[16] = {};
  quest_thold::Pt0Title pt0;
};
std::mutex g_thold_env_mutex;
TholdEnvState g_thold_env;
std::atomic<bool> g_thold_env_on{false};    // SubmitEnvironmentalData notes (thold or probe on)
std::atomic<bool> g_thold_probe_gbuf{false};  // SceneToGBuffer notes its camera (probe bit 4)
std::atomic<uint32_t> g_thold_probe_bits{0};  // the latched probe bits for other threads
std::atomic<uint64_t> g_thold_cross_thread{0};
std::atomic<uint32_t> g_thold_cross_frame{0};  // this frame's cross-thread shadow commands (the next record's cross_prev)

struct TholdTitleState {  // the Present thread
  uint32_t mode = 0, probe = 0, phase = 0, neg = 0, countdown = 0;
  bool fb_ok = false;
  quest_thold::Feedback fb;
  quest_thold::Owner owner;
  bool owned = false;       // this frame: the title decides
  uint8_t why = quest_thold::kReasonM12Off;
  bool decided = false;
  uint32_t cross_prev = 0;  // the previous frame's cross-thread shadow commands (Record::cross_prev)
  quest_thold::FrameState state = quest_thold::FrameState::kOff;
  quest_thold::Verdict verdict = quest_thold::Verdict::kNone;
  bool tag_hold = false;
  uint32_t pre_cmds = 0, device = 0;
  bool probe_first = false;  // P-T0 waits for the first shadow command
  quest_m28c::TitleWindow window;
  quest_thold::TitleStats stats;
  uint64_t window_n = 0, pt0_window = 0, pt0_frames = 0;
  uint32_t present_device = 0;  // the last Present's device (T3 decides at the pass entry, no command at hand)
};
TholdTitleState g_thold_title;

bool TholdTitleOwns() { return g_thold_title.mode != 0; }

int64_t TholdTitleNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

quest_m28c::M12Params TholdParams(const quest_thold::Feedback& fb) {
  quest_m28c::M12Params p;
  p.adaptive = fb.adaptive != 0;
  p.move_m = fb.move_m;
  p.turn_deg = fb.turn_deg;
  p.sun_deg = fb.sun_deg;
  p.max_ms = fb.max_ms;
  p.night_sun_z = fb.night_sun_z;
  p.drive_interval = fb.drive_interval;  // gta4_quest_shadow_drive_interval / _mps
  p.drive_mps = fb.drive_mps;
  p.drive_held = fb.drive_held != 0;  // (gta4_quest_shadow_held == 2 on the renderer)
  return p;
}

uint32_t T3RecordNeg(uint32_t neg);  // (T3, below: the neg value T1's record carries)

// One decision (owned: the rule; else a notowned record). Sends the record unless N1.
void TholdDecide(bool late) {
  auto& t = g_thold_title;
  quest_thold::DecideIn in;
  TholdEnvState env;
  {
    std::lock_guard lock(g_thold_env_mutex);
    env.valid = g_thold_env.valid;
    std::memcpy(env.vi, g_thold_env.vi, sizeof(env.vi));
    std::memcpy(env.sun, g_thold_env.sun, sizeof(env.sun));
    env.seq = g_thold_env.seq;
  }
  in.owned = t.owned;
  in.not_owned_reason = t.why;
  in.env_valid = env.valid;
  in.vi = env.vi;
  in.sun = env.sun;
  in.env_seq = env.seq;
  in.now_ns = TholdTitleNowNs();
  in.late = late;
  in.force_serial = t.fb.force_serial;
  in.neg = T3RecordNeg(t.neg);  // (T1's controls as they are; T3's 7 / 9 -> 0, 8 only on an N8 frame)
  in.pre_shadow_cmds = t.pre_cmds;
  in.cross_prev = t.cross_prev;
  in.params = TholdParams(t.fb);
  // gta4_quest_sun_stagger; off: one relaxed load: (c) redraw when the consumer basis differs from the drawn
  // atlas's, (e) the relaxed triggers while gta4_quest_sun_stagger_t1; the off edge's redraws
  if (g_sstg_mode.load(std::memory_order_relaxed) || g_sstg_off_redraws.load(std::memory_order_relaxed)) [[unlikely]]
    SstgT1Before(in);
  // Split (quest/m53/m53_split_title.inc; off: one relaxed load): this frame's plan word, its pairing and row (mode 2
  // may force the redraw), then the kind bits on the record and the static layer's bookkeeping
  const uint8_t m53_tok = g_m53_split.load(std::memory_order_relaxed) ? M53SplitDecide(in, late) : uint8_t(0);
  quest_thold::Decision d = quest_thold::Decide(t.owner, in);
  if (m53_tok) [[unlikely]] M53SplitApply(d);
  SstgT1After(in, d);  // (the drawn atlas's hash; off: one relaxed load)
  CarShadowLogDecision(d, late, in.now_ns);  // debug.gta4.car_shadow_log; off: one relaxed load
  if (m53_tok) [[unlikely]] M53SplitAfter();
  t.decided = true;
  t.state = d.drop;
  t.verdict = quest_thold::Verdict(d.rec.verdict);
  t.tag_hold = d.tag_hold;
  t.window = {};
  auto& s = t.stats;
  if (t.owned) {
    ++(late ? s.at_present : s.at_cmd);
    if (d.rec.flags & quest_thold::kFlagInverted) ++s.inverted;
    if (d.rec.flags & quest_thold::kFlagNoDrop) ++s.no_drop;
    if (d.rec.flags & quest_thold::kFlagForceIgnored) ++s.ignored;
    // The drive cap (the line prints it while the interval is non-zero)
    s.drive_interval = in.params.drive_interval;
    if (d.rec.flags & quest_thold::kFlagDrive) ++s.drive;
    if (d.rec.flags & quest_thold::kFlagDriveCap) ++s.drive_capped;
    s.drive_held = in.params.drive_held ? 1u : 0u;  // (drive_s1 / drive_dup on the line)
    if (d.rec.drive_bits & quest_thold::kDriveBitDup) ++s.drive_dup;
  }
  s.force_seen = d.rec.force_seen;
  s.force_applied = d.rec.force_applied;
  if (d.submit) {
    QuestShadowDecisionCommand c{};
    c.device = t.device;
    c.op = quest_thold::kOpRecord;
    std::memcpy(c.record, &d.rec, sizeof(d.rec));
    SubmitNativeCommand(c);
  } else {
    ++s.unsent;
  }
  // the hooks keep testing only while this frame drops (hold / night)
  if (t.state != quest_thold::FrameState::kHold && t.state != quest_thold::FrameState::kNight)
    g_m28_sh_gate.fetch_and(~kGateThold, std::memory_order_relaxed);
}

// P-T0 bits 2 / 4 at the first shadow command of the frame (the Present thread).
GTA4_HOOK_COLD void TholdProbeFirstShadow(uint8_t* base) {
  auto& t = g_thold_title;
  std::array<float, 16> vp{};
  bool vp_ok = false;
  if (t.probe & quest_thold::kProbeViewport) {
    const uint32_t viewport = LoadU32(base, kCurrentViewportGlobal);
    vp_ok = viewport && LoadFiniteGuestFloats(base, viewport + kViewportViewInverseOffset, vp);
  }
  std::lock_guard lock(g_thold_env_mutex);
  auto& e = g_thold_env;
  auto& p = e.pt0;
  ++p.first_shadow;
  if (t.probe & quest_thold::kProbeSeq) {
    ++p.env_before[std::min<uint32_t>(e.this_frame, 3)];
    ++p.latest_src[std::min<uint32_t>(e.latest_src, 2)];
    if (e.latest_seq >= e.postfx_seq && e.postfx_seq) {
      p.seq_lag_sum += e.latest_seq - e.postfx_seq;
      ++p.seq_lag_n;
    }
  }
  if (t.probe & quest_thold::kProbeViewport) {
    ++(e.gbuf_seen ? p.gbuf_first : p.shadow_first);
    if (!vp_ok) {
      ++p.vp_none;
      return;
    }
    double d_gbuf = 0, d_env = 0;
    const bool eq_gbuf = e.gbuf_seen && quest_thold::Pt0Same(vp.data(), e.gbuf_vi, d_gbuf);
    const bool eq_env = e.valid && quest_thold::Pt0Same(vp.data(), e.vi, d_env);
    if (e.gbuf_seen) {
      p.d_gbuf_sum += d_gbuf;
      ++p.d_gbuf_n;
    }
    if (e.valid) {
      p.d_env_sum += d_env;
      ++p.d_env_n;
    }
    if (eq_gbuf) ++p.vp_eq_gbuf;
    if (eq_env) ++p.vp_eq_env;
    if (!eq_gbuf && !eq_env) ++p.vp_other;
  }
}

// P-T0 bits 2 / 4 on a frame the shskip arm holds (M28ShskipDrop takes the arm's path).
GTA4_HOOK_COLD void TholdProbeGate(uint8_t* base, uint32_t device) {
  auto& t = g_thold_title;
  if (!device || !t_m28_present_thread || !t.probe_first || NativeCaptureActive()) return;
  const uint32_t rt0 = LoadU32(base, device + kRenderTargetBase * sizeof(uint32_t));
  const uint32_t ds = LoadU32(base, device + kDepthStencilOffset);
  if (!quest_m28c::ShadowTargets(rt0, ds, ds ? LoadU32(base, ds + 36) : 0)) return;
  t.probe_first = false;
  g_m28_sh_gate.fetch_and(~kGateProbe, std::memory_order_relaxed);
  TholdProbeFirstShadow(base);
}

// The hooks' slow path (gate != 0, not the shskip arm).
GTA4_HOOK_COLD bool TholdGateSlow(uint32_t gate, uint8_t* base, uint32_t device, uint32_t kind) {
  if (!device) return false;
  const uint32_t rt0 = LoadU32(base, device + kRenderTargetBase * sizeof(uint32_t));
  const uint32_t ds = LoadU32(base, device + kDepthStencilOffset);
  const bool shadow = quest_m28c::ShadowTargets(rt0, ds, ds ? LoadU32(base, ds + 36) : 0);
  // T3 O-T3b: the first non-shadow draw after the sun pass (before its dirty state is consumed)
  if ((gate & kGatePostPass) && t_m28_present_thread && kind == kM28ShDraw && !shadow && !NativeCaptureActive()) {
    g_m28_sh_gate.fetch_and(~kGatePostPass, std::memory_order_relaxed);
    T3PostHash(base, device);
  }
  if (!t_m28_present_thread) {  // only the Present thread decides and drops (its frame boundary)
    if (shadow && (gate & kGateThold)) {
      g_thold_cross_thread.fetch_add(1, std::memory_order_relaxed);
      g_thold_cross_frame.fetch_add(1, std::memory_order_relaxed);
    }
    return false;
  }
  auto& t = g_thold_title;
  // a cached command list being built keeps every command (its replays run in other frames); no decision there
  if (NativeCaptureActive()) {
    if (shadow) ++t.stats.capture_skips;
    return false;
  }
  if ((gate & kGateProbe) && shadow && t.probe_first) {
    t.probe_first = false;
    g_m28_sh_gate.fetch_and(~kGateProbe, std::memory_order_relaxed);
    TholdProbeFirstShadow(base);
  }
  if (!(gate & kGateThold)) return false;
  if (!t.decided) {
    if (!shadow) {
      ++t.pre_cmds;
      return false;
    }
    t.device = device;
    TholdDecide(false);
  }
  if (!quest_thold::DropFor(t.state, t.window, quest_m28c::Kind(kind), shadow)) return false;
  ++t.stats.dropped[kind];
  if (t.state == quest_thold::FrameState::kHold) ++t.stats.dropped_hold[kind];
  return true;
}

// ReplayCachedNativeCommandList (not while building a list): the replayed commands bypass the hooks; the title's
// hold window closes (an open title window must imply an open recorder window).
inline void TholdNoteReplay() {
  if (!(g_m28_sh_gate.load(std::memory_order_relaxed) & kGateThold) || !t_m28_present_thread) [[likely]] return;
  auto& t = g_thold_title;
  if (t.window.open) ++t.stats.replay_in_window;
  t.window = {};
}

// SubmitEnvironmentalData while T-hold or its probe is on. src 0 sky (sub_82670840), 1 postfx (sub_822D1710).
GTA4_HOOK_COLD void TholdNoteEnv(const EnvironmentalDataV2& data, uint32_t src, uint32_t lr) {
  constexpr uint64_t kSun = EnvironmentalFieldBit(EnvironmentalField::kSunDirection);
  constexpr uint64_t kVi = EnvironmentalFieldBit(EnvironmentalField::kViewInverseMatrix);
  const bool complete = (data.valid_fields & (kSun | kVi)) == (kSun | kVi);
  std::lock_guard lock(g_thold_env_mutex);
  auto& e = g_thold_env;
  ++e.this_frame;
  e.latest_src = uint8_t(src + 1);
  e.latest_seq = data.source_sequence;
  if (src == 1) {
    e.postfx_seq = data.source_sequence;
    if (complete) {  // I0
      e.valid = true;
      std::memcpy(e.vi, data.view_inverse_matrix.data(), sizeof(e.vi));
      std::memcpy(e.sun, data.sun_direction.data(), sizeof(e.sun));
      e.seq = data.source_sequence;
    }
  }
  if (g_thold_probe_bits.load(std::memory_order_relaxed) & quest_thold::kProbeNoData) {
    auto& p = e.pt0;
    ++p.env[src];
    if (!(data.valid_fields & kSun)) ++p.miss_sun[src];
    if (!(data.valid_fields & kVi)) ++p.miss_vi[src];
    quest_thold::Pt0NoteLr(p, src, lr);
  }
}

// SceneToGBuffer (probe bit 4): this frame's scene camera.
GTA4_HOOK_COLD void TholdNoteGbuf(const float* view_inverse) {
  std::lock_guard lock(g_thold_env_mutex);
  g_thold_env.gbuf_seen = true;
  std::memcpy(g_thold_env.gbuf_vi, view_inverse, sizeof(g_thold_env.gbuf_vi));
}

bool TholdQueryFeedback(uint32_t device, quest_thold::Feedback& fb) {
  auto* graphics = GetNativeGraphicsSystem();
  if (!graphics) return false;
  QuestShadowDecisionCommand query{};
  query.device = device;
  query.op = quest_thold::kOpFeedback;
  query.record[0] = g_m53_split.load(std::memory_order_relaxed);  // split: the mode to the recorder
  QuestShadowFeedbackResult result{};
  if (!graphics->ExecuteTitleCommand(kTitleId, kTitleCommandAbi, &query, sizeof(query), &result, sizeof(result)))
    return false;
  std::memcpy(&fb, result.feedback, sizeof(fb));
  return fb.magic == quest_thold::kFeedbackMagic;
}

void TholdPhasePresent(quest_thold::Verdict verdict, bool census);  // (the census hooks, below)
void T3FrameEnd(uint8_t* base);                              // (T3, below)
void T3Latch(uint32_t mode, uint32_t neg);                   // (T3, below)
std::atomic<bool> g_thold_phase_on{false};
inline bool TholdPassHooksOn() {  // C0c (phase) or C0b (gta4_quest_shadow_census bit 8): the pass hooks run
  return g_thold_phase_on.load(std::memory_order_relaxed) || g_sh_title_on.load(std::memory_order_relaxed);
}

// The Present (after M28ShskipOnPresent): finish this frame (a late decision, the tag, statistics), then latch the
// switches and set up the next frame. Off: every 8th Present one registry read of three cvars, the gate store.
void TholdOnPresent(PresentCommand& command) {
  auto& t = g_thold_title;
  if (t.mode) [[unlikely]] {
    if (!t.decided) {  // owned: no shadow command reached the hooks this frame; not owned: the notowned record
      t.device = command.device;
      TholdDecide(true);
    }
    // bit 3 is T-hold's while it runs: the shskip arm's tag of a switch-over frame goes
    command.quest_source_skip &= ~kQuestSourceSkipM28ShadowHold;
    if (t.tag_hold) command.quest_source_skip |= kQuestSourceSkipM28ShadowHold;
    auto& s = t.stats;
    ++s.frames;
    if (t.owned) ++s.owned;
    else ++s.not_owned_why[std::min<uint32_t>(t.why, quest_thold::kReasons - 1)];
    switch (t.verdict) {
      case quest_thold::Verdict::kHold: ++s.hold; quest_xr::TdgAdd(quest_tdg::kShHold, 1); break;
      case quest_thold::Verdict::kRedraw: ++s.redraw; quest_xr::TdgAdd(quest_tdg::kShRedraw, 1); break;
      case quest_thold::Verdict::kNight: ++s.night; break;
      case quest_thold::Verdict::kNoData: ++s.nodata; break;
      default: ++s.notowned; break;
    }
    s.pre_shadow_cmds += t.pre_cmds;
    if (s.frames >= quest_m28c::kLineFrames) {
      s.cross_thread = g_thold_cross_thread.exchange(0, std::memory_order_relaxed);
      const std::string line = quest_thold::TitleLine(++t.window_n, t.mode, t.neg, s);
      __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line.c_str());
      s = {};
    }
  }
  T3FrameEnd(nullptr);  // This frame's counters, leftover patches, the fuse (off: one load)
  t.present_device = command.device;
  // C0c: the frame's pass time (phase on), or only the reset of the pass accumulators while C0b's pass hooks run
  // without it
  if (t.phase || TholdPassHooksOn()) [[unlikely]]
    TholdPhasePresent(t.decided ? t.verdict : quest_thold::Verdict::kNone, t.phase != 0);
  if (t.probe) [[unlikely]] {
    std::lock_guard lock(g_thold_env_mutex);
    auto& p = g_thold_env.pt0;
    ++p.frames;
    ++p.env_frame[std::min<uint32_t>(g_thold_env.this_frame, 3)];
    if (t.probe_first) ++p.no_shadow;
    if (p.frames >= quest_m28c::kLineFrames) {
      const std::string line = quest_thold::Pt0TitleLine(++t.pt0_window, t.probe, p);
      __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line.c_str());
      p = {};
    }
  }
  // latch: the feedback every Present while on; the registry every 8th Present while off
  bool any = t.mode || t.probe || t.phase;
  if (!any && t.countdown == 0) {
    t.countdown = 8;
    any = rex::cvar::Query<uint32_t>("gta4_quest_thold") || rex::cvar::Query<uint32_t>("gta4_quest_thold_probe") ||
          rex::cvar::Query<uint32_t>("gta4_quest_thold_phase");
  }
  if (t.countdown) --t.countdown;
  uint32_t mode = 0, probe = 0, phase = 0;
  t.fb_ok = false;
  if (any) {
    t.fb_ok = TholdQueryFeedback(command.device, t.fb);
    if (t.fb_ok) {
      // split: the recorder's byte (snapshot id / valid, faults, trip; quest/m53/m53_split_rec.inc)
      if (g_m53_split.load(std::memory_order_relaxed)) [[unlikely]] M53SplitNoteFeedback(t.fb.drive_pad);
      mode = t.fb.thold;
      probe = t.fb.probe;
      phase = t.fb.phase;
    } else {
      mode = rex::cvar::Query<uint32_t>("gta4_quest_thold");  // (owned = false below: reason feedback)
      ++t.stats.fb_fail;
    }
  }
  if (mode != t.mode) {
    if (t.stats.frames) {
      t.stats.cross_thread = g_thold_cross_thread.exchange(0, std::memory_order_relaxed);
      const std::string line = quest_thold::TitleLine(++t.window_n, t.mode, t.neg, t.stats);
      __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line.c_str());
    }
    t.stats = {};
    t.owner.fresh = true;
  }
  t.mode = mode;
  t.probe = probe;
  t.phase = phase;
  t.neg = t.fb_ok ? t.fb.neg : 0;
  T3Latch(mode, t.neg);  // gta4_quest_thold_t3 / _audit / _post (read only while mode != 0)
  t.cross_prev = mode ? g_thold_cross_frame.exchange(0, std::memory_order_relaxed) : 0u;  // (off: no RMW)
  g_thold_probe_bits.store(probe, std::memory_order_relaxed);
  g_thold_phase_on.store(phase != 0, std::memory_order_relaxed);
  g_thold_env_on.store(mode || probe, std::memory_order_relaxed);
  g_thold_probe_gbuf.store((probe & quest_thold::kProbeViewport) != 0, std::memory_order_relaxed);
  // the next frame
  t.why = !t.fb_ok ? quest_thold::kReasonFeedback
          : t.fb.killed ? quest_thold::kReasonKilled
          : !t.fb.m12_on ? quest_thold::kReasonM12Off
          : t.fb.diag ? quest_thold::kReasonDiag
                      : quest_thold::kReasonM12;
  t.owned = mode && t.why == quest_thold::kReasonM12;
  t.decided = false;
  t.state = !mode ? quest_thold::FrameState::kOff
            : t.owned ? quest_thold::FrameState::kUndecided
                      : quest_thold::FrameState::kNotOwned;
  t.verdict = quest_thold::Verdict::kNone;
  t.tag_hold = false;
  t.pre_cmds = 0;
  t.window = {};
  t.probe_first = (probe & (quest_thold::kProbeSeq | quest_thold::kProbeViewport)) != 0;
  if (probe || mode) {
    std::lock_guard lock(g_thold_env_mutex);
    g_thold_env.this_frame = 0;
    g_thold_env.gbuf_seen = false;
  }
  // T-hold supersedes the shskip arm at once (its own latch may lag up to 8 presents): no arm drop, no arm tag on a
  // frame T-hold runs
  if (mode) g_m28_shskip_title.hold_this_frame = false;
  const bool shskip_hold = g_m28_shskip_title.hold_this_frame;
  g_m28_sh_gate.store((shskip_hold ? kGateShskip : 0u) | (t.owned ? kGateThold : 0u) |
                          (t.probe_first ? kGateProbe : 0u),
                      std::memory_order_relaxed);
}
#else
inline void TholdOnPresent(PresentCommand&) {}
inline void TholdNoteReplay() {}
#endif

// ============================================================================================================
// C1 steps Sh2-Sh4, title side (std-only logic quest/deferred/nd_c1_live.h, renderer quest/deferred/nd_c1_live.inc).
// gta4_quest_cull_sh (renderer cvar, read through the registry every 8th Present): 2 = MARK the shadowzdir_vs0
// occluders proved outside the atlas clip volume (kDrawCommandOriginC1Marked; nothing dropped), 3 = DROP them in the
// DrawIndexedPrimitive hook before the dirty state is consumed (with gta4_quest_cull_sh_check 1 a hash- and
// frame-dependent 1 / _check_n of the would-be drops is sent marked instead, C1CheckPick). DrawPrimitive is not touched
// (Sh1: no vs0 occluder came through DP; DrawPrimitiveCommand has no origin_flags).
// QuestC1Draw, cheapest tests first; the first "no" leaves the draw as it is:
//   1. g_c1_on (the latch: value >= 2 and the shared block known), no cached list being built (its replays run in
//      other frames);
//   2. depth-stencil == the atlas the worker published (d0) and RT0 == 0 -- the whole cost for a non-shadow draw;
//   3. the device VS register (12688) is a shadowzdir_vs0 object (g_c1_vs0: RegisterNativeShader's created object of
//      hash 606CAAE14A8D7016, removed on another registration at that address and on D3DResource_Release) -> a
//      CANDIDATE (cand=); then: atlas size known, no stagger veto (the renderer ran an S2-A build frame in the last 16
//      title frames: it substitutes the casters' constants), watch trusted (the producer's latch) with its epoch arrays
//      published, gta4_quest_lean_state 2 live for this hook (QuestLeanHookStateMode: no capture, no trace) and the
//      MIRROR: this thread made the last mode-2 note (g_c1_note_tid: the noted slots are owner-only) and no slot the
//      draw depends on is in g_c1_unsynced (a replay or a non-mode-2 Set* reached the renderer around the notes); then
//      the lean-noted slots -- what the renderer emits right before this very command, i.e. the worker's state for it
//      (design 7.2's "producer mirror") -- cross-checked against the device
//      registers: noted VS == device VS, noted PS == 0 == device PS (12684), noted depth == the device depth, noted
//      RT0 == 0;
//   4. primitive a triangle list / fan / strip;
//   5. the key (nd_c1_live.h C1MakeKey): the noted declaration (== a device declaration word) and its interned
//      content (StateShared::declarations, valid while its epoch is the global one) -> POSITION stream / offset /
//      type; the stream's VB handle (device slot == noted slot, the stream slot synced) and the noted offset / stride;
//      the IB (device word == noted slot); both buffer objects decoded as the renderer does (unlocked); the draw
//      arguments and the restart words as the hook's own command takes them;
//   6. the bounds table (seqlock read): hit (positive, this epoch) with BOTH buffers clean since the fill's proof
//      (C1WatchCleanAt); else kDrawCommandOriginC1Req (the worker fills: miss, stale, an expired negative slot);
//   7. the test: c0..c3, c56, c57, c60..c63, c[208 + a0] from the device bank (big-endian; the forms memoized on those
//      registers, C1FormsMemo), far z per PA_CL_CLIP_CNTL (10564) and gta4_quest_cull_sh_z, o_max = 1 / min(atlas
//      side) (nd_c1_live.h C1DecideForms).
// Every Req / Marked draw carries the low 8 bits of the title's table epoch (origin bits 8..15, C1OriginEpoch): the
// worker's key check looks up its own key in that epoch.
// Negative controls (gta4_quest_cull_sh_neg; their marks carry kDrawCommandOriginC1Neg and are never dropped):
//   1 the first inside draw of each a0 value with >= 300 indices per frame; 2 the draws outside only with the inward
//   epsilon (-5 % max|Wc|); 3 (value 3) the device's VS-constant dirty word (word 0) cleared at each drop (lost_dirty
//   must count it); 4 the draws whose box replaced by a point beyond +x tests outside; 5 the key looked up (and, on
//   the worker, filled) one vertex later (C1NegKeyShift: every mark a worker neg_key_miss); 6 the unsynced mirror
//   guard ignored (marked when outside; owner is never ignored); 7 stale slots used as clean (marked when outside).
// lost_dirty (value 3, check 1): the dirty words at each drop must all come back in the next consume.
// Off: one relaxed load per DrawIndexedPrimitive; every 8th Present one registry read; per Set* one relaxed load
// (g_c1_on); per shader registration / resource release 8 relaxed loads (g_c1_vs0).
#if defined(__ANDROID__)
struct C1TitleState {
  quest_nd::C1Shared* shared = nullptr;
  uint32_t countdown = 0, query_tries = 0;
  uint32_t mode = 0, check = 0, check_n = 16, neg = 0;
  bool z = true;
  bool cmp = false;  // C1 W COMPARE (gta4_quest_cull_sh_lite 2): the keep class of every candidate in origin bits 5..7
  // Latched at the Present for the next frame.
  bool trusted = false, veto = false;
  uint64_t atlas = 0;
  const std::atomic<uint64_t>* pages = nullptr;
  const std::atomic<uint64_t>* blocks = nullptr;
  uint32_t epoch = 0, frame = 0;
  quest_nd::C1NegInner neg_inner;
  quest_nd::C1FormsMemo forms;
  std::array<uint64_t, quest_nd::kC1TCount> counts{};
};
C1TitleState g_c1_title;               // the device thread (the draw hooks and the Present)
quest_nd::C1DirtyWatch g_c1_dirty;     // the device thread
std::atomic<bool> g_c1_lost_on{false};  // value 3 and check 1: ConsumeNativeDrawDirtyState checks lost bits
std::array<std::atomic<uint32_t>, 8> g_c1_vs0{};  // shadowzdir_vs0 shader objects (any registering thread)

// A guest object that is no vs0 shader any more (released, or registered again with another hash / no hash).
void QuestC1ForgetShader(uint32_t object) {
  if (!object) return;
  for (auto& s : g_c1_vs0) {
    if (s.load(std::memory_order_relaxed) != object) continue;
    uint32_t same = object;
    s.compare_exchange_strong(same, 0u, std::memory_order_relaxed);
  }
}
// RegisterNativeShader (native mode, every registration): the created object of the vs0 hash is a vs0 object; any
// other registration at the same address removes it.
void QuestC1NoteShader(uint32_t shader, uint64_t hash, ShaderStage stage) {
  if (!shader) return;
  if (stage == ShaderStage::kVertex && hash == quest_nd::kC1Vs0Hash) {
    for (auto& s : g_c1_vs0)
      if (s.load(std::memory_order_relaxed) == shader) return;
    for (auto& s : g_c1_vs0) {
      uint32_t empty = 0;
      if (s.compare_exchange_strong(empty, shader, std::memory_order_relaxed)) return;
    }
    return;  // (more than 8 vs0 objects: the rest are never cut)
  }
  QuestC1ForgetShader(shader);
}
inline bool QuestC1IsVs0(uint32_t shader) {
  if (!shader) return false;
  for (const auto& s : g_c1_vs0)
    if (s.load(std::memory_order_relaxed) == shader) return true;
  return false;
}

// ConsumeNativeDrawDirtyState while g_c1_lost_on: a dropped draw's dirty bits must all be consumed.
GTA4_HOOK_COLD void QuestC1NoteConsume(const NativeDirtyState& consumed) {
  if (!g_c1_dirty.pending) return;
  auto& t = g_c1_title;
  ++t.counts[quest_nd::kC1TLostChecked];
  if (g_c1_dirty.NoteConsume(consumed.words.data())) ++t.counts[quest_nd::kC1TLostDirty];
}

// The DrawIndexedPrimitive hook while g_c1_on: true = drop the draw (value 3); origin: bits to OR into the command.
GTA4_HOOK_COLD bool QuestC1Draw(uint8_t* base, uint32_t device, uint32_t prim, int32_t base_vertex, uint32_t start,
                                uint32_t count, uint32_t& origin) {
  auto& t = g_c1_title;
  if (!device || !t.shared || NativeCaptureActive()) return false;
  const uint32_t ds = LoadU32(base, device + kDepthStencilOffset);
  const uint32_t d0 = uint32_t(t.atlas);
  if (!ds || ds != d0) return false;
  if (LoadU32(base, device + kRenderTargetBase * uint32_t(sizeof(uint32_t)))) return false;
  const uint32_t vs = LoadU32(base, device + 12688);  // SetVertexShader sub_82A42760 `stw r29,12688(r30)`
  if (!QuestC1IsVs0(vs)) return false;
  auto& c = t.counts;
  ++c[quest_nd::kC1TCand];
  const auto keep = [&](uint8_t why) {
    ++c[quest_nd::kC1TKeep + why];
    if (t.cmp) [[unlikely]] origin |= quest_nd::C1TKeepTag(why);  // (W COMPARE: more_hard)
    return false;
  };
  const auto tag = [&](uint32_t bits) { origin |= bits | quest_nd::C1OriginEpoch(t.epoch); };
  const uint32_t width = uint32_t(t.atlas >> 32) & 0xFFFFu, height = uint32_t(t.atlas >> 48) & 0xFFFFu;
  if (!width || !height) return keep(quest_nd::kC1KeepAtlas);
  if (t.veto) return keep(quest_nd::kC1KeepVeto);
  if (!t.trusted || !t.pages || !t.blocks) return keep(quest_nd::kC1KeepTrust);
  if (QuestLeanHookStateMode(false) != 2) return keep(quest_nd::kC1KeepVs);
  // The mirror: the owner thread, the synced slots (neg 6 ignores the latter only).
  const int32_t self = int32_t(gettid());
  if (g_c1_note_tid.load(std::memory_order_seq_cst) != self) return keep(quest_nd::kC1KeepOwner);
  constexpr uint64_t kNeedFixed =
      uint64_t{1} << quest_lean::kSlotPixelShader | uint64_t{1} << quest_lean::kSlotVertexShader |
      uint64_t{1} << quest_lean::kSlotDeclaration | uint64_t{1} << quest_lean::kSlotIndexBuffer |
      uint64_t{1} << quest_lean::kSlotRenderTargets | uint64_t{1} << quest_lean::kSlotDepthStencil;
  const uint64_t unsynced = g_c1_unsynced.load(std::memory_order_relaxed);
  bool mirror_ok = (unsynced & kNeedFixed) == 0;
  if (!mirror_ok && t.neg != 6) return keep(quest_nd::kC1KeepUnsynced);
  quest_lean::StateShared& lean = quest_lean::State();
  const quest_lean::StateSlots& slots = lean.slots;
  if (slots.vertex_shader.shader != vs || slots.vertex_shader.device != device || slots.pixel_shader.shader != 0 ||
      LoadU32(base, device + 12684) != 0 ||  // SetPixelShader sub_82A424A8 `stw r29,12684(r30)`
      slots.depth_stencil.device != device || slots.depth_stencil.surface.handle != ds ||
      slots.render_targets[0].surface.handle != 0)
    return keep(quest_nd::kC1KeepVs);
  if (!quest_nd::C1PrimCuttable(prim)) return keep(quest_nd::kC1KeepPrim);
  // The declaration the worker resolves: the noted handle, its interned content.
  const uint32_t decl = slots.declaration.declaration;
  if (!decl || slots.declaration.device != device ||
      (decl != LoadU32(base, device + kVertexDeclarationOffset) &&
       decl != LoadU32(base, device + kLegacyVertexDeclarationOffset)) ||
      lean.declarations_epoch != lean.declarations_epoch_global.load(std::memory_order_acquire))
    return keep(quest_nd::kC1KeepDecl);
  const auto found = lean.declarations.find(decl);
  if (found == lean.declarations.end()) return keep(quest_nd::kC1KeepDecl);
  const quest_nd::C1DeclPos pos =
      quest_nd::C1FindPosition(found->second.elements.data(), found->second.elements.size());
  if (!pos.found || pos.skinned || (pos.type != quest_nd::kC1Float3 && pos.type != quest_nd::kC1Float4) ||
      pos.stream >= kVertexStreamCount)
    return keep(quest_nd::kC1KeepDecl);
  if (unsynced & (uint64_t{1} << (quest_lean::kSlotStreams + pos.stream))) {
    if (t.neg != 6) return keep(quest_nd::kC1KeepUnsynced);
    mirror_ok = false;
  }
  // The POSITION stream and the IB: device words == the noted slots; the objects as the renderer decodes them.
  const uint32_t vb = LoadU32(base, device + kStreamBufferBase + pos.stream * 4);
  const auto& stream = slots.streams[pos.stream];
  const uint32_t ib = LoadU32(base, device + kIndexBufferOffset);
  if (!vb || stream.buffer != vb || stream.device != device || !stream.stride || !ib ||
      slots.index_buffer.buffer != ib)
    return keep(quest_nd::kC1KeepPosStream);
  const auto view = [&](uint32_t handle, quest_nd::C1BufView& v) {
    const uint32_t flags = LoadU32(base, handle);
    const quest_nd::C1BufferMeta m =
        quest_nd::C1DecodeBuffer(flags, LoadU32(base, handle + 24), LoadU32(base, handle + 28));
    if (!m.ok || m.locked || !m.address || !m.size) return false;
    v = {handle, m.address, m.size, flags};
    return true;
  };
  quest_nd::C1BufView vbv, ibv;
  if (!view(vb, vbv) || !view(ib, ibv)) return keep(quest_nd::kC1KeepPosStream);
  quest_nd::C1DrawArgs a;
  a.prim = prim;
  a.start = start;
  a.count = count;
  a.base_vertex = base_vertex;
  a.restart = (LoadU32(base, device + 10568) & uint32_t(1u << 21)) != 0;  // as the hook's command
  a.restart_index = LoadU32(base, device + 10444) & 0x00FFFFFFu;
  quest_nd::C1BoundsKey key;
  quest_nd::C1PackedKey packed;
  if (quest_nd::C1MakeKey(a, decl, pos, stream.offset, stream.stride, vbv, ibv, key) != quest_nd::kC1KeyOk)
    return keep(quest_nd::kC1KeepDecl);
  if (t.neg == 5) quest_nd::C1NegKeyShift(key);  // NEGATIVE CONTROL 5: the key one vertex later
  if (!quest_nd::C1PackKey(key, packed)) return keep(quest_nd::kC1KeepDecl);
  // (defect 14) The slots were read on the owner thread only if no other thread noted meanwhile.
  if (g_c1_note_tid.load(std::memory_order_seq_cst) != self) return keep(quest_nd::kC1KeepOwner);
  const uint32_t hash = quest_nd::C1PackedHash(packed);
  quest_nd::C1Entry e;
  uint32_t slot = 0;
  const quest_nd::C1FindResult r = quest_nd::C1Find(t.shared->table, packed, hash, t.epoch, e, slot);
  const auto request = [&] {
    tag(quest_nd::kC1OriginReq);
    ++c[quest_nd::kC1TReq];
  };
  if (r == quest_nd::kC1FindTorn) {
    ++c[quest_nd::kC1TTorn];
    return keep(quest_nd::kC1KeepBounds);
  }
  if (r == quest_nd::kC1FindMiss) {
    ++c[quest_nd::kC1TMiss];
    request();
    return keep(quest_nd::kC1KeepBounds);
  }
  if (e.state != quest_nd::kC1SlotPos) {
    ++c[quest_nd::kC1TNegSlot];
    if (t.frame >= e.retry) request();
    return keep(quest_nd::kC1KeepBounds);
  }
  bool stale_used = false;
  if (!quest_nd::C1WatchCleanAt(t.pages, t.blocks, e.vb_serial, e.vb_phys, key.vb_size) ||
      !quest_nd::C1WatchCleanAt(t.pages, t.blocks, e.ib_serial, e.ib_phys, key.ib_size)) {
    ++c[quest_nd::kC1TStale];
    request();
    if (t.neg != 7) return keep(quest_nd::kC1KeepDirtyBuf);
    stale_used = true;  // NEGATIVE CONTROL 7: the stale box is tested as if clean (marks only)
  } else {
    ++c[quest_nd::kC1THit];
  }
  t.shared->table.hit_frame[slot].store(t.frame, std::memory_order_relaxed);
  // The constants the position reads, host floats (the rest of regs is never read).
  float regs[256 * 4];
  const uint32_t bank = device + kReplayShaderConstantsOffset;
  const auto reg = [&](uint32_t n) {
    for (uint32_t i = 0; i < 4; ++i) regs[n * 4 + i] = std::bit_cast<float>(LoadU32(base, bank + n * 16 + i * 4));
  };
  for (const uint32_t n : {0u, 1u, 2u, 3u, 56u, 57u, 60u, 61u, 62u, 63u}) reg(n);
  const uint32_t need = quest_nd::C1Vs0RegsNeeded(regs[56 * 4 + 1]);
  if (need > 64) reg(need - 1);
  quest_nd::C1Params prm;
  prm.z_test = quest_nd::C1ZTest(LoadU32(base, device + quest_nd::kC1ClipControlOffset), t.z);
  prm.o_max = 1.0 / double(std::min(width, height));
  const uint64_t memo_misses = t.forms.misses;
  const quest_nd::C1Forms& forms = t.forms.Get(regs);
  if (t.forms.misses == memo_misses) ++c[quest_nd::kC1TFormsMemo];
  const quest_nd::C1Decision dec = quest_nd::C1DecideForms(forms, e.mn, e.mx, prm, t.neg);
  if (dec.keep == quest_nd::kC1KeepCount) {
    // Negative controls 5 / 6 / 7: an outside verdict from a deliberately wrong key / mirror / slot: marked, never
    // dropped (the worker must see neg_key_miss / neg_bad / neg_bad_geom on them).
    if (t.neg == 5 || !mirror_ok || stale_used) {
      tag(quest_nd::kC1OriginMarked | quest_nd::kC1OriginNeg);
      ++c[t.neg == 5 ? quest_nd::kC1TNegKey : !mirror_ok ? quest_nd::kC1TNegUnsync : quest_nd::kC1TNegStale];
      return false;
    }
    if (t.mode >= 3) {
      if (t.check && quest_nd::C1CheckPick(hash, t.frame, t.check_n)) {  // checked in the cull arm too (7.5)
        tag(quest_nd::kC1OriginMarked);
        ++c[quest_nd::kC1TMarked];
        ++c[quest_nd::kC1TCheckPass];
        return false;
      }
      ++c[quest_nd::kC1TDropped];
      if (t.check || t.neg == 3) {
        uint64_t words[5];
        for (uint32_t i = 0; i < 5; ++i) words[i] = LoadU64(base, device + i * uint32_t(sizeof(uint64_t)));
        if (t.check) g_c1_dirty.NoteDrop(words);
        // NEGATIVE CONTROL 3: the dropped draw's VS-constant dirty bits (word 0, graphics_system.cpp
        // kVertexConstantDirtySpans) are lost (lost_dirty and the bank audit must see it).
        if (t.neg == 3) StoreU64(base, device, 0);
      }
      return true;
    }
    tag(quest_nd::kC1OriginMarked);
    ++c[quest_nd::kC1TMarked];
    return false;
  }
  const uint8_t kept = stale_used ? quest_nd::kC1KeepDirtyBuf : !mirror_ok ? quest_nd::kC1KeepUnsynced : dec.keep;
  ++c[quest_nd::kC1TKeep + kept];
  if (t.cmp) [[unlikely]] origin |= quest_nd::C1TKeepTag(kept);  // (W COMPARE, 7.17)
  // Negative controls 1 / 2 / 4: marked, never dropped.
  const float c56y = regs[56 * 4 + 1];
  if (t.neg == 1 && dec.keep == quest_nd::kC1KeepInside &&
      t.neg_inner.Pick(std::isfinite(c56y) ? quest_nd::C1Vs0A0(c56y) : -1, count)) {
    tag(quest_nd::kC1OriginMarked | quest_nd::kC1OriginNeg);
    ++c[quest_nd::kC1TNegInner];
  } else if (t.neg == 2 && dec.neg_cross) {
    tag(quest_nd::kC1OriginMarked | quest_nd::kC1OriginNeg);
    ++c[quest_nd::kC1TNegCross];
  } else if (t.neg == 4 && dec.neg_fake) {
    tag(quest_nd::kC1OriginMarked | quest_nd::kC1OriginNeg);
    ++c[quest_nd::kC1TNegFake];
  }
  return false;
}

quest_nd::C1Shared* QuestC1QueryShared(uint32_t device) {
  auto* graphics = GetNativeGraphicsSystem();
  if (!graphics) return nullptr;
  QuestShadowDecisionCommand query{};
  query.device = device;
  query.op = quest_nd::kC1OpShared;
  QuestShadowFeedbackResult result{};
  if (!graphics->ExecuteTitleCommand(kTitleId, kTitleCommandAbi, &query, sizeof(query), &result, sizeof(result)))
    return nullptr;
  if (result.feedback[2] != quest_nd::kC1SharedMagic || result.feedback[3] != quest_nd::kC1SharedVersion ||
      result.feedback[4] != uint32_t(sizeof(quest_nd::C1Shared)))
    return nullptr;
  auto* s = reinterpret_cast<quest_nd::C1Shared*>(uintptr_t(uint64_t(result.feedback[1]) << 32 | result.feedback[0]));
  return s && s->magic == quest_nd::kC1SharedMagic ? s : nullptr;
}

// The Present, after its SubmitNativeCommand (the producer's trust latch for this Present has run): this frame's
// counters into the block, the frame count (every Present once the block is known: the renderer's stagger refusal
// measures the gap since the last drop frame in it), the cvars (every 8th Present), the next frame's latch.
void QuestC1OnPresent(uint32_t device) {
  auto& t = g_c1_title;
  if (t.shared) [[unlikely]] {
    if (t.mode >= 2) {
      ++t.counts[quest_nd::kC1TFrames];
      if (!t.trusted) ++t.counts[quest_nd::kC1TNotTrusted];
      if (t.veto) ++t.counts[quest_nd::kC1TVetoFrames];
      for (uint32_t i = 0; i < quest_nd::kC1TCount; ++i)
        if (t.counts[i]) t.shared->title_counts[i].fetch_add(t.counts[i], std::memory_order_relaxed);
    }
    t.counts = {};
    t.shared->frame.fetch_add(1, std::memory_order_relaxed);
  }
  t.neg_inner.Reset();
  if (t.countdown == 0) {
    t.countdown = 8;
    uint32_t mode = std::min<uint32_t>(rex::cvar::Query<uint32_t>("gta4_quest_cull_sh"), 3);
    // C1 W (gta4_quest_cull_sh_lite 1, nd_c1_live.inc C1wFilter): the worker decides; the title path is the one of
    // value 0 (no latch, no Set* note, no test). Value 2 (COMPARE) keeps it and writes the keep class of every
    // candidate into origin bits 5..7 (the worker's more_hard).
    const uint32_t lite = mode >= 2 ? rex::cvar::Query<uint32_t>("gta4_quest_cull_sh_lite") : 0u;
    if (lite == 1) mode = 0;
    t.cmp = mode >= 2 && lite == 2;
    uint32_t check = 0, check_n = 16, neg = 0;
    bool z = true;
    if (mode >= 2) {
      check = rex::cvar::Query<uint32_t>("gta4_quest_cull_sh_check");
      check_n = std::max<uint32_t>(rex::cvar::Query<uint32_t>("gta4_quest_cull_sh_check_n"), 1);
      neg = rex::cvar::Query<uint32_t>("gta4_quest_cull_sh_neg");
      z = rex::cvar::Query<uint32_t>("gta4_quest_cull_sh_z") != 0;
      if (!t.shared && t.query_tries < 64) {
        ++t.query_tries;
        t.shared = QuestC1QueryShared(device);
        if (t.shared)
          __android_log_print(ANDROID_LOG_WARN, "GTA4CPU", "c1-title: shared block %p (gta4_quest_cull_sh %u)",
                              static_cast<void*>(t.shared), mode);
      }
    }
    // A new negative control or a switch-on starts a new table epoch (7.3: the epoch also moves with neg changes);
    // a switch-on also marks every slot unsynced (the Set* while off were not tracked).
    if (t.shared && mode >= 2 && (neg != t.neg || t.mode < 2)) {
      t.shared->epoch.fetch_add(1, std::memory_order_acq_rel);
      if (t.mode < 2) g_c1_unsynced.store(~0ull, std::memory_order_relaxed);
    }
    t.mode = mode;
    t.check = check;
    t.check_n = check_n;
    t.neg = neg;
    t.z = z;
  }
  --t.countdown;
  const bool on = t.mode >= 2 && t.shared;
  if (on) {
    quest_nd::C1Shared& s = *t.shared;
    t.trusted = s.trusted.load(std::memory_order_acquire) != 0;
    t.atlas = s.atlas.load(std::memory_order_relaxed);
    t.pages = s.page_epochs.load(std::memory_order_acquire);
    t.blocks = s.block_epochs.load(std::memory_order_acquire);
    t.epoch = s.epoch.load(std::memory_order_acquire);
    t.frame = s.frame.load(std::memory_order_relaxed);
    t.veto = quest_nd::C1RecentFrame(t.frame, s.stagger_frame.load(std::memory_order_acquire));
    if (t.mode >= 3) s.drop_frame.store(t.frame, std::memory_order_release);  // the renderer refuses the stagger
  }
  g_c1_on.store(on, std::memory_order_relaxed);
  const bool lost_on = on && t.mode >= 3 && t.check;
  if (!lost_on) g_c1_dirty = quest_nd::C1DirtyWatch{};
  g_c1_lost_on.store(lost_on, std::memory_order_relaxed);
}
#else
std::atomic<bool> g_c1_lost_on{false};
inline void QuestC1NoteShader(uint32_t, uint64_t, ShaderStage) {}
inline void QuestC1ForgetShader(uint32_t) {}
inline void QuestC1NoteConsume(const NativeDirtyState&) {}
inline bool QuestC1Draw(uint8_t*, uint32_t, uint32_t, int32_t, uint32_t, uint32_t, uint32_t&) { return false; }
inline void QuestC1OnPresent(uint32_t) {}
#endif

// src (T-hold): 0 the sky (sub_82670840), 1 the postfx (sub_822D1710); lr: the hook's caller.
void SubmitEnvironmentalData(uint8_t* base, uint32_t device, uint32_t postfx, uint32_t src, uint32_t lr) {
  if (!device) {
    return;
  }
  UpdateEnvironmentalDataCommand command{};
  command.device = device;
  command.data = CaptureEnvironmentalData(base, postfx);
#if defined(__ANDROID__)
  // Ceiling arm 1: the environment the next shadow-hold prediction uses.
  if (g_m28_shskip_mode.load(std::memory_order_relaxed)) [[unlikely]] M28ShskipNoteEnv(command.data);
  // T-hold: input I0 (postfx) and the P-T0 env census (off: one relaxed load).
  if (g_thold_env_on.load(std::memory_order_relaxed)) [[unlikely]] TholdNoteEnv(command.data, src, lr);
#else
  (void)src;
  (void)lr;
#endif
  if (!SubmitNativeCommand(command)) {
    static std::atomic<uint64_t> rejection_count{0};
    const uint64_t count = NextNativeHookDiagnosticCall(rejection_count);
    if (ShouldLogNativeHookCall(count)) {
      REXLOG_WARN("gta4-native-environment: rejected snapshot #{} sequence={} valid={:016X}", count,
                  command.data.source_sequence, command.data.valid_fields);
    }
  }
}

#include "gta4_temporal_hooks.inc"

bool ShouldLogNativeHookCall(uint64_t call_count) {
  return call_count != 0 && QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kGuestHooks) &&
         (call_count <= 32 || !(call_count % 4096));
}

uint64_t NextNativeHookDiagnosticCall(std::atomic<uint64_t>& counter) {
  if (!QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kGuestHooks)) {
    return 0;
  }
  return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

void SubmitRenderPhaseMarker(uint32_t device, RenderPhase phase, RenderPhaseEvent event,
                             uint32_t object, uint32_t caller, uint32_t half_scene_texture = 0) {
  if (!device) {
    return;
  }
  RenderPhaseMarkerCommand marker{};
  marker.device = device;
  marker.phase = phase;
  marker.event = event;
  marker.object = object;
  marker.caller = caller;
  marker.half_scene_texture = half_scene_texture;
  SubmitNativeCommand(marker);
}

class ScopedRenderPhaseMarker {
 public:
  ScopedRenderPhaseMarker(uint32_t device, RenderPhase phase, uint32_t object, uint32_t caller,
                          uint32_t half_scene_texture = 0)
      : device_(device), phase_(phase), object_(object), caller_(caller) {
    SubmitRenderPhaseMarker(device_, phase_, RenderPhaseEvent::kBegin, object_, caller_, half_scene_texture);
  }

  ~ScopedRenderPhaseMarker() {
    SubmitRenderPhaseMarker(device_, phase_, RenderPhaseEvent::kEnd, object_, caller_);
  }

  ScopedRenderPhaseMarker(const ScopedRenderPhaseMarker&) = delete;
  ScopedRenderPhaseMarker& operator=(const ScopedRenderPhaseMarker&) = delete;

 private:
  uint32_t device_;
  RenderPhase phase_;
  uint32_t object_;
  uint32_t caller_;
};

template <typename Command, typename Result>
bool ExecuteNativeCommand(const Command& command, Result& result) {
  if (auto* graphics = GetNativeGraphicsSystem()) {
    if constexpr (std::is_same_v<Command, TextureLockCommand>) {
      if (TvDetailActive()) {
        auto* base = g_tv_detail_base.load(std::memory_order_relaxed);
        const auto context = NewTvTraceContext(base ? LoadU32(base, kDeferredDeviceGlobal) : 0);
        const auto bytes = PackTvTraceEnvelope(&command,sizeof(command),kTitleCommandAbi,context);
        TvTraceLog("sync-lock",fmt::format("run={} event={} texture={:08X}",context.run,context.event,command.texture));
        return graphics->ExecuteTitleCommand(kTitleId,kTvTraceEnvelopeAbi,bytes.data(),bytes.size(),&result,sizeof(result));
      }
      if (PhoneCaptureActive()) {
        uint8_t* base = g_phone_guest_base.load(std::memory_order_relaxed);
        const auto context = NewPhoneContext(base ? LoadU32(base, kDeferredDeviceGlobal) : 0);
        PhoneTraceLog("guest-sync-submit", fmt::format(
            "run={} event={} texture={:08X} frame={}", context.run, context.event,
            command.texture, context.guest_frame));
        const auto envelope = PackPhoneTraceEnvelope(&command, sizeof(command), kTitleCommandAbi, context);
        const bool accepted = graphics->ExecuteTitleCommand(kTitleId, kPhoneTraceEnvelopeAbi,
            envelope.data(), envelope.size(), &result, sizeof(result));
        PhoneTraceLog("guest-sync-result", fmt::format(
            "run={} event={} accepted={}", context.run, context.event, accepted));
        return accepted;
      }
    }
    return graphics->ExecuteTitleCommand(kTitleId, kTitleCommandAbi, &command, sizeof(command),
                                         &result, sizeof(result));
  }
  return false;
}

void DumpXenosShaderContainer(uint8_t* base, uint32_t shader_container, uint32_t total_size,
                              uint64_t hash, ShaderStage stage,
                              const std::filesystem::path& dump_root) {
  static std::mutex dump_mutex;
  std::lock_guard lock(dump_mutex);

  const std::filesystem::path target_directory = dump_root / "gta4_containers";
  std::error_code error;
  std::filesystem::create_directories(target_directory, error);
  if (error) {
    REXLOG_ERROR("GTA IV shader dump: failed to create '{}': {}", target_directory.string(),
                 error.message());
    return;
  }

  const char* stage_extension = stage == ShaderStage::kVertex ? "vert" : "frag";
  const std::filesystem::path output_path =
      target_directory / fmt::format("gta4_{:016X}.container.{}", hash, stage_extension);
  if (std::filesystem::exists(output_path, error) && !error) {
    return;
  }

  std::filesystem::path temporary_path = output_path;
  temporary_path += ".tmp";
  FILE* output = std::fopen(temporary_path.string().c_str(), "wb");
  if (!output) {
    REXLOG_ERROR("GTA IV shader dump: failed to open '{}'", temporary_path.string());
    return;
  }

  const size_t bytes_written =
      std::fwrite(GuestPointer(base, shader_container), 1, total_size, output);
  const bool close_succeeded = std::fclose(output) == 0;
  if (bytes_written != total_size || !close_succeeded) {
    std::filesystem::remove(temporary_path, error);
    REXLOG_ERROR("GTA IV shader dump: incomplete write for {:016X}", hash);
    return;
  }

  std::filesystem::rename(temporary_path, output_path, error);
  if (error) {
    std::filesystem::remove(temporary_path, error);
    REXLOG_ERROR("GTA IV shader dump: failed to publish '{}'", output_path.string());
  }
}

uint32_t UpdateResourceLockCount(uint8_t* base, uint32_t resource, int32_t delta) {
  auto* raw_value = reinterpret_cast<uint32_t*>(GuestPointer(base, resource));
  uint32_t expected_raw = __atomic_load_n(raw_value, __ATOMIC_SEQ_CST);
  while (true) {
    const uint32_t previous = __builtin_bswap32(expected_raw);
    const uint32_t updated = previous + uint32_t(delta);
    const uint32_t desired_raw = __builtin_bswap32(updated);
    if (__atomic_compare_exchange_n(raw_value, &expected_raw, desired_raw, false, __ATOMIC_SEQ_CST,
                                    __ATOMIC_SEQ_CST)) {
      return previous;
    }
  }
}

struct NativeResourceLockState {
  uint32_t nesting = 0;
  uint32_t flags = 0;
  uint32_t minimum_offset = UINT32_MAX;
  uint32_t maximum_end = 0;
  uint32_t lock_caller = 0;
  bool guest_write = false;
};

std::mutex g_native_resource_lock_mutex;
std::unordered_map<uint32_t, NativeResourceLockState> g_native_resource_locks;

void UpdateGuestDirtyRange(uint8_t* base, uint32_t resource, uint32_t secondary_selector,
                           uint32_t primary_base, uint32_t secondary_base, uint32_t pointer,
                           uint32_t size, uint32_t flags) {
  // The retail lock routine uses bit zero as the no-dirty-update contract.
  // The DMA/cache-maintenance branches around this range bookkeeping target
  // the Xbox GPU and intentionally remain stubbed in the native renderer.
  if (flags & 1u) {
    return;
  }

  const bool secondary_range = secondary_selector && secondary_base;
  const uint32_t range_base = secondary_range ? secondary_base : primary_base;
  const uint32_t range_field = resource + (secondary_range ? 24u : 20u);
  const uint32_t offset = pointer - range_base;
  const uint32_t end = offset + size;
  const uint32_t first_block = offset >> 7;
  const uint32_t end_block = (end + 127u) >> 7;
  const uint32_t previous = LoadU32(base, range_field);
  const uint32_t previous_first = previous >> 16;
  const uint32_t previous_end = previous & 0xFFFFu;
  StoreU32(base, range_field,
           (std::min(first_block, previous_first) << 16) | std::max(end_block, previous_end));
}

void RecordNativeResourceLock(uint32_t resource, uint32_t base_pointer, uint32_t pointer,
                              uint32_t size, uint32_t flags, uint32_t caller) {
  std::lock_guard lock(g_native_resource_lock_mutex);
  NativeResourceLockState& state = g_native_resource_locks[resource];
  ++state.nesting;
  state.flags |= flags;
  if (!state.lock_caller) {
    state.lock_caller = caller;
  }
  if (!(flags & 1u)) {
    const uint32_t offset = pointer - base_pointer;
    state.minimum_offset = std::min(state.minimum_offset, offset);
    state.maximum_end = std::max(state.maximum_end, offset + size);
    state.guest_write = true;
  }
}

NativeResourceLockState ConsumeNativeResourceLock(uint32_t resource, bool outermost) {
  std::lock_guard lock(g_native_resource_lock_mutex);
  const auto existing = g_native_resource_locks.find(resource);
  if (existing == g_native_resource_locks.end()) {
    NativeResourceLockState conservative;
    conservative.guest_write = true;
    return conservative;
  }

  if (existing->second.nesting) {
    --existing->second.nesting;
  }
  NativeResourceLockState state = existing->second;
  if (outermost || !existing->second.nesting) {
    g_native_resource_locks.erase(existing);
  }
  return state;
}

void RegisterNativeShader(PPCContext& ctx, uint8_t* base, GuestFunction implementation,
                          ShaderStage stage) {
  const bool native_mode = IsNativeMode();
  const std::string dump_path =
      native_mode ? std::string() : rex::cvar::Query<std::string>("dump_shaders");
  if (!native_mode && dump_path.empty()) {
    implementation(ctx, base);
    return;
  }

  const uint32_t shader_container = ctx.r3.u32;
  const uint32_t virtual_size = shader_container ? LoadU32(base, shader_container + 4) : 0;
  const uint32_t physical_size = shader_container ? LoadU32(base, shader_container + 8) : 0;
  const bool size_valid = virtual_size <= UINT32_MAX - physical_size;
  const uint32_t total_size = size_valid ? virtual_size + physical_size : 0;
  const uint64_t hash =
      total_size ? XXH3_64bits(GuestPointer(base, shader_container), total_size) : 0;

  implementation(ctx, base);

  if (ctx.r3.u32 && hash) {
    if (native_mode) {
      RegisterShaderCommand command;
      command.shader = ctx.r3.u32;
      command.stage = stage;
      command.hash = hash;
      SubmitNativeCommand(command);
      QuestC1NoteShader(command.shader, hash, stage);  // The shadowzdir_vs0 objects
    } else {
      DumpXenosShaderContainer(base, shader_container, total_size, hash, stage, dump_path);
    }
  } else if (native_mode && ctx.r3.u32) {
    QuestC1ForgetShader(ctx.r3.u32);  // A registration without a hash is no vs0 object
  }
}

// The registration a SetVertexDeclaration hook submits (false: none, as for
// the default-state 0xFFFF placeholder). Reads the guest declaration only.
bool BuildNativeVertexDeclaration(uint8_t* base, uint32_t device, uint32_t declaration,
                                  RegisterVertexDeclarationCommand& command) {
  // The GTA IV default-state table binds 0xFFFF before any declaration object
  // exists. The generated setter stores this value but never dereferences it.
  if (declaration <= UINT16_MAX || declaration == UINT32_MAX ||
      LoadU32(base, declaration) != kVertexDeclarationMagic) {
    return false;
  }

  const uint32_t element_count = LoadU32(base, declaration + kVertexDeclarationElementCountOffset);
  const uint32_t maximum_stream =
      LoadU32(base, declaration + kVertexDeclarationMaximumStreamOffset);
  if (!element_count || element_count > kMaximumVertexElementCount ||
      maximum_stream >= kVertexStreamCount) {
    return false;
  }

  command.device = device;
  command.declaration = declaration;
  command.element_count = element_count;
  command.maximum_stream = maximum_stream;
  const uint32_t elements = declaration + kVertexDeclarationElementsOffset;
  for (uint32_t index = 0; index < element_count; ++index) {
    const uint32_t element = elements + index * sizeof(VertexElement);
    VertexElement& output = command.elements[index];
    output.stream =
        __builtin_bswap16(*reinterpret_cast<volatile uint16_t*>(GuestPointer(base, element)));
    output.offset =
        __builtin_bswap16(*reinterpret_cast<volatile uint16_t*>(GuestPointer(base, element + 2)));
    output.type = LoadU32(base, element + 4);
    output.method = LoadU8(base, element + 8);
    output.usage = LoadU8(base, element + 9);
    output.usage_index = LoadU8(base, element + 10);
    output.padding = 0;
  }
  return true;
}

// Diagnostic: the first kVertexDeclarationDiagnosticLimit declarations, once.
void LogNativeVertexDeclaration(const RegisterVertexDeclarationCommand& command) {
  const uint32_t declaration = command.declaration;
  const uint32_t element_count = command.element_count;
  const uint32_t maximum_stream = command.maximum_stream;
  bool log_declaration = false;
  {
    std::lock_guard lock(g_vertex_declaration_diagnostic_mutex);
    if (g_logged_vertex_declarations.size() < kVertexDeclarationDiagnosticLimit) {
      log_declaration = g_logged_vertex_declarations.emplace(declaration, true).second;
    }
  }
  if (log_declaration) {
    std::string elements_summary;
    for (uint32_t index = 0; index < element_count; ++index) {
      const VertexElement& element = command.elements[index];
      elements_summary += fmt::format(
          "{}s{}+{} type={:08X} method={} usage={}/{}", index ? ", " : "", element.stream,
          element.offset, element.type, element.method, element.usage, element.usage_index);
    }
    REXLOG_INFO("gta4-native-vertex-declaration: handle={:08X} elements={} maximum-stream={} [{}]",
                declaration, element_count, maximum_stream, elements_summary);
  }
}

bool SubmitNativeVertexDeclaration(uint8_t* base, uint32_t device, uint32_t declaration) {
  RegisterVertexDeclarationCommand command{};
  if (!BuildNativeVertexDeclaration(base, device, declaration, command)) {
    return false;
  }
  LogNativeVertexDeclaration(command);
  SubmitNativeCommand(command);
  return true;
}

// the mirror's unsynced bits: a SetVertexDeclaration hook's slot, as its lean note would take it.
inline void QuestC1NoteDeclaration(uint32_t device, uint32_t declaration, uint32_t lean) {
#if defined(__ANDROID__)
  SetVertexDeclarationCommand probe{};
  probe.device = device;
  probe.declaration = declaration;
  QuestC1NoteSlot(quest_lean::SlotOf(&probe, sizeof(probe)), lean == 2);
#else
  (void)device;
  (void)declaration;
  (void)lean;
#endif
}

// gta4_quest_lean_state 1/2: a SetVertexDeclaration hook after its guest
// effects. The registration is interned per handle by content in the renderer
// (mode 2: only new content travels, ahead of the Set* bytes; no queued
// command, no diagnostic mutex); mode 1 still logs and submits it (after
// interning, so the renderer recognizes it as the hook's). The Set is then
// noted, forced when the content was new (its resolution must follow).
void SubmitNativeVertexDeclarationLean(uint8_t* base, uint32_t device, uint32_t declaration,
                                       uint32_t lean) {
#if defined(__ANDROID__)
  if (t_sdc_model) [[unlikely]] SdcProgNoteSlot(*t_sdc_model, int(quest_lean::kSlotDeclaration));  // SDC stage 1
  bool force = false;
  RegisterVertexDeclarationCommand registration{};
  if (BuildNativeVertexDeclaration(base, device, declaration, registration)) {
    force = quest_lean::StateNoteDeclaration(&registration, sizeof(registration), lean);
    if (lean == 1) {
      LogNativeVertexDeclaration(registration);
      SubmitNativeCommand(registration);
      quest_lean::StateTakeNoted();  // Not consumed when the renderer refused it early.
    }
  }
  SetVertexDeclarationCommand command{};
  command.device = device;
  command.declaration = declaration;
  quest_lean::StateNoteSet(&command, sizeof(command), force, lean);
  if (lean == 1) {
    SubmitNativeCommand(command);
    quest_lean::StateTakeNoted();
  }
#else
  (void)base;
  (void)device;
  (void)declaration;
  (void)lean;
#endif
}

PPCContext InvokeGuest(PPCContext& parent, uint8_t* base, GuestFunction function, uint64_t r3 = 0,
                       uint64_t r4 = 0, uint64_t r5 = 0, uint64_t r6 = 0, uint64_t r7 = 0) {
  PPCContext nested = parent;
  nested.r3.u64 = r3;
  nested.r4.u64 = r4;
  nested.r5.u64 = r5;
  nested.r6.u64 = r6;
  nested.r7.u64 = r7;
  function(nested, base);
  return nested;
}

void FreeAlignedGuestAllocation(PPCContext& ctx, uint8_t* base, uint32_t address) {
  if (!address) {
    return;
  }
  const uint32_t allocation = LoadU32(base, address - 4);
  if (allocation) {
    InvokeGuest(ctx, base, sub_821B3700, allocation, kAlignedAllocationFreeFlags);
  }
}

bool CachedSelectorMatches(uint32_t command_mask, uint32_t replay_mask) {
  return !command_mask || !replay_mask || (command_mask & replay_mask) != 0;
}

bool IsDrawCommandType(CommandType type) {
  return type == CommandType::kDrawPrimitive || type == CommandType::kDrawPrimitiveUp ||
         type == CommandType::kDrawIndexedPrimitive;
}

void PatchCommandDevice(std::vector<uint8_t>& bytes, uint32_t device) {
  if (bytes.size() < sizeof(CommandHeader) + sizeof(device)) {
    return;
  }
  std::memcpy(bytes.data() + sizeof(CommandHeader), &device, sizeof(device));
}

void PatchCachedDrawExecutionState(std::vector<uint8_t>& bytes, CommandType type,
                                   const LightingContext& lighting) {
  const auto patch = [&bytes, &lighting]<typename DrawCommand>() {
    if (bytes.size() != sizeof(DrawCommand)) {
      return;
    }
    DrawCommand draw{};
    std::memcpy(&draw, bytes.data(), sizeof(draw));
    ApplyDrawLightingContext(draw, lighting);
    draw.dirty_state.words.fill(UINT64_MAX);
    std::memcpy(bytes.data(), &draw, sizeof(draw));
  };
  switch (type) {
    case CommandType::kDrawPrimitive:
      patch.template operator()<DrawPrimitiveCommand>();
      break;
    case CommandType::kDrawPrimitiveUp:
      patch.template operator()<DrawPrimitiveUpCommand>();
      break;
    case CommandType::kDrawIndexedPrimitive:
      patch.template operator()<DrawIndexedPrimitiveCommand>();
      break;
    default:
      break;
  }
}

bool SubmitCapturedNativeCommand(PPCContext& ctx, uint8_t* base, uint32_t device,
                                 uint32_t command_list, uint32_t replay_mask,
                                 uint32_t replay_command_ordinal,
                                 const CapturedNativeCommand& captured) {
  auto* graphics = GetNativeGraphicsSystemLive();
  if (!graphics || captured.bytes.empty()) {
    return false;
  }

  std::vector<uint8_t> bytes = captured.bytes;
  PatchCommandDevice(bytes, device);
  // Selector-filtered cached lists do not preserve a trustworthy predecessor
  // dirty-mask chain. The scoped replay snapshot is authoritative, so force a
  // conservative semantic refresh for every replayed draw. The local-light ID
  // must also be applied at replay time because command lists are built before
  // a particular light instance selects them.
  PatchCachedDrawExecutionState(bytes, captured.type, GetNativeLightingContext());

  // A cached command may execute many times. Give each execution unique
  // provenance at submission rather than reusing the ID and LR from the list
  // build, otherwise transition events from distinct frames collide.
  DrawIndexedPrimitiveCommand indexed_draw{};
  if (captured.type == CommandType::kDrawIndexedPrimitive) {
    if (bytes.size() != sizeof(DrawIndexedPrimitiveCommand)) {
      return false;
    }
    DrawIndexedPrimitiveCommand draw;
    std::memcpy(&draw, bytes.data(), sizeof(draw));
    draw.caller = static_cast<uint32_t>(ctx.lr);
    draw.origin_flags = kDrawCommandOriginCachedReplay;
    draw.command_list = command_list;
    draw.draw_id = g_indexed_draw_invocation_id.fetch_add(1, std::memory_order_relaxed) + 1;
    indexed_draw = draw;
    std::memcpy(bytes.data(), &draw, sizeof(draw));
  }

  uint32_t replay_vertex_data = 0;
  if (captured.type == CommandType::kDrawPrimitiveUp) {
    if (bytes.size() != sizeof(DrawPrimitiveUpCommand)) {
      return false;
    }
    DrawPrimitiveUpCommand draw;
    std::memcpy(&draw, bytes.data(), sizeof(draw));
    if (!captured.payload.empty()) {
      replay_vertex_data =
          InvokeGuest(ctx, base, D3D_MemAllocAligned, captured.payload.size(), 16).r3.u32;
      if (!replay_vertex_data) {
        return false;
      }
      std::memcpy(GuestPointer(base, replay_vertex_data), captured.payload.data(),
                  captured.payload.size());
      draw.vertex_data = replay_vertex_data;
      draw.vertex_data_size = uint32_t(captured.payload.size());
      std::memcpy(bytes.data(), &draw, sizeof(draw));
    }
  }

  const bool trace_gbuffer_replay =
      captured.draw_diagnostic_valid &&
      QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace);
  const uint32_t replay_frame =
      trace_gbuffer_replay ? LoadU32(base, device + kSubmittedFrameOffset) : 0;
  auto log_replay_state = [&](std::string_view point, const std::array<uint32_t, 16>& transform,
                              uint64_t constants_hash, uint64_t transform_hash, bool accepted) {
    if (!trace_gbuffer_replay) {
      return;
    }
    REXLOG_INFO(
        "gta4-native-cause: point={} frame={} capture-frame={} "
        "build={:08X} command-list={:08X} capture-ordinal={} "
        "replay-ordinal={} selector={:08X} replay-mask={:08X} "
        "capture-device={:08X} replay-device={:08X} caller={:08X} "
        "draw={} indices={} accepted={} capture-constants={:016X} "
        "capture-transform={:016X} constants={:016X} "
        "transform={:016X} capture-known-offscreen={} "
        "known-offscreen={} vs-handle={:08X} ps-handle={:08X} "
        "capture-vdecl={:08X} live-vdecl={:08X} capture-ib={:08X} "
        "live-ib={:08X} c8={:08X},{:08X},{:08X},{:08X} "
        "c9={:08X},{:08X},{:08X},{:08X} "
        "c10={:08X},{:08X},{:08X},{:08X} "
        "c11={:08X},{:08X},{:08X},{:08X}",
        point, replay_frame, captured.capture_frame, captured.capture_build_object, command_list,
        captured.capture_command_ordinal, replay_command_ordinal, captured.selector_mask,
        replay_mask, captured.capture_device, device, indexed_draw.caller, indexed_draw.draw_id,
        indexed_draw.index_count, accepted, captured.capture_constants_hash,
        captured.capture_transform_hash, constants_hash, transform_hash,
        IsKnownOffscreenVertexTransform(captured.capture_transform),
        IsKnownOffscreenVertexTransform(transform), captured.capture_vertex_shader,
        captured.capture_pixel_shader, captured.capture_vertex_declaration,
        LoadU32(base, device + kVertexDeclarationOffset), captured.capture_index_buffer,
        LoadU32(base, device + kIndexBufferOffset), transform[0], transform[1], transform[2],
        transform[3], transform[4], transform[5], transform[6], transform[7], transform[8],
        transform[9], transform[10], transform[11], transform[12], transform[13], transform[14],
        transform[15]);
  };
  auto capture_live_hashes = [&]() {
    return std::pair<uint64_t, uint64_t>{
        XXH3_64bits(GuestPointer(base, device + kReplayShaderConstantsOffset),
                    kReplayShaderConstantsSize),
        XXH3_64bits(GuestPointer(base, device + kReplayVertexTransformConstantsOffset),
                    kReplayVertexTransformConstantsSize)};
  };

  if (trace_gbuffer_replay) {
    const auto [constants_hash, transform_hash] = capture_live_hashes();
    log_replay_state("cached-draw-replay-before", CaptureLiveVertexTransform(base, device),
                     constants_hash, transform_hash, false);
  }

  const bool trace_phone_replay = PhoneCaptureActive();
  PhoneTraceContext phone_replay{};
  if (trace_phone_replay) {
    phone_replay = NewPhoneContext(device);
    phone_replay.replay = 1;
    phone_replay.command_list = command_list;
    phone_replay.caller = uint32_t(ctx.lr);
    phone_replay.live = phone_replay.applied;
    phone_replay.snapshot_valid = captured.draw_snapshot.valid;
    if (captured.phone_capture) {
      phone_replay.captured_event = captured.phone_capture->event;
      phone_replay.capture_object = captured.phone_capture->capture_object;
      phone_replay.capture_ordinal = captured.phone_capture->capture_ordinal;
      PhoneTraceLog("cache-captured", fmt::format("run={} event={} captured={} build={:08X} ordinal={} frame={} snapshot={} {}",
          phone_replay.run, phone_replay.event, phone_replay.captured_event, phone_replay.capture_object,
          phone_replay.capture_ordinal, captured.phone_capture->guest_frame, phone_replay.snapshot_valid,
          PhoneGuestStateText(captured.phone_capture->applied)));
    }
    PhoneTraceLog("replay-live", fmt::format("run={} event={} list={:08X} ordinal={} mask={:08X} {}",
        phone_replay.run, phone_replay.event, command_list, replay_command_ordinal, replay_mask,
        PhoneGuestStateText(phone_replay.live)));
  }
  bool accepted = false;
  QuestLeanCountReplayPassthrough(captured.type);  // gta4_quest_lean_state
  const bool trace_fire_replay = FireTraceConfig().enabled &&
      (g_fire_context.occurrence || captured.fire_capture);
  const auto fire_live = trace_fire_replay ? CaptureFireReplayState(base, device) : FireReplayState{};
  {
    ScopedReplayDrawState replay_state(base, device, captured.draw_snapshot);
    const auto fire_applied = trace_fire_replay ? CaptureFireReplayState(base, device) : FireReplayState{};
    if (trace_gbuffer_replay) {
      const auto [constants_hash, transform_hash] = capture_live_hashes();
      log_replay_state("cached-draw-replay-applied", CaptureLiveVertexTransform(base, device),
                       constants_hash, transform_hash, false);
    }
    if(IsDrawCommandType(captured.type))temporal_host::Draw(base,device);
    // gta4_quest_fast_submit: disarmed means no fire trace (so no fire context
    // or capture), no TV window and no phone window (trace_phone_replay is
    // false), so the chain below would reach gpu_pass::Submit without an
    // envelope; go there directly.
    const uint32_t armed = g_native_trace_armed.load(std::memory_order_relaxed);
    if (!armed) {
      ++t_quest_fast_submits;
      auto* graphics = GetNativeGraphicsSystemLive();
      accepted = graphics && graphics->SubmitTitleCommand(kTitleId, kTitleCommandAbi, bytes.data(),
                                                          bytes.size());
    } else {
    if (!(armed & kNativeTraceArmedOff)) ++t_quest_slow_submits;  // Counted as in SubmitNativeCommand.
    accepted = (g_fire_context.occurrence || captured.fire_capture)
        ? SubmitFireTracedCommand(bytes.data(), bytes.size(), device, captured.fire_capture.get(), command_list, replay_command_ordinal, &fire_live, &fire_applied)
        : TvDetailActive() ? SubmitTvTracedCommand(bytes.data(), bytes.size(), device)
        : SubmitPhoneTracedCommand(bytes.data(), bytes.size(), device,
                                   trace_phone_replay ? &phone_replay : nullptr);
    }
  }
  if (trace_gbuffer_replay) {
    const auto [constants_hash, transform_hash] = capture_live_hashes();
    log_replay_state("cached-draw-replay-restored", CaptureLiveVertexTransform(base, device),
                     constants_hash, transform_hash, accepted);
  }
  if (trace_phone_replay) {
    const auto restored = CapturePhoneGuestState(base, device);
    PhoneTraceLog("replay-restored", fmt::format("run={} event={} matches-live={} {}",
        phone_replay.run, phone_replay.event, restored == phone_replay.live, PhoneGuestStateText(restored)));
  }
  FreeAlignedGuestAllocation(ctx, base, replay_vertex_data);
  return accepted;
}

std::shared_ptr<const CachedNativeCommandList> FindCachedNativeCommandList(uint32_t command_list) {
  std::lock_guard lock(g_cached_native_command_lists_mutex);
  const auto found = g_cached_native_command_lists.find(command_list);
  return found != g_cached_native_command_lists.end() ? found->second : nullptr;
}

void PublishCachedNativeCommandList(uint32_t command_list,
                                    std::vector<CapturedNativeCommand> commands) {
  if (!command_list) {
    return;
  }
  auto cached = std::make_shared<CachedNativeCommandList>();
  cached->commands = std::move(commands);
  std::lock_guard lock(g_cached_native_command_lists_mutex);
  g_cached_native_command_lists[command_list] = std::move(cached);
}

void EraseCachedNativeCommandList(uint32_t command_list) {
  if (!command_list) {
    return;
  }
  std::lock_guard lock(g_cached_native_command_lists_mutex);
  g_cached_native_command_lists.erase(command_list);
}

bool ReplayCachedNativeCommandList(PPCContext& ctx, uint8_t* base, uint32_t device,
                                   uint32_t command_list, uint32_t replay_mask,
                                   uint64_t& selected_count, uint64_t& submitted_count) {
  const auto cached = FindCachedNativeCommandList(command_list);
  if (!cached) {
    return false;
  }

  selected_count = 0;
  submitted_count = 0;
  if (NativeCaptureActive()) {
    for (const auto& command : cached->commands) {
      if (!CachedSelectorMatches(command.selector_mask, replay_mask)) {
        continue;
      }
      CapturedNativeCommand flattened = command;
      flattened.selector_mask = g_active_native_capture.selector_mask;
      g_active_native_capture.commands.push_back(std::move(flattened));
      ++selected_count;
      ++submitted_count;
    }
    return true;
  }

  TholdNoteReplay();  // T-hold: the replay bypasses the hooks (the title's hold window closes)
  QuestC1NoteReplay();  // Its Set* reach the worker around the lean notes (every slot unsynced)
  for (size_t command_index = 0; command_index < cached->commands.size(); ++command_index) {
    const auto& command = cached->commands[command_index];
    if (!CachedSelectorMatches(command.selector_mask, replay_mask)) {
      continue;
    }
    ++selected_count;
    // Cached-list commands in a source-skipped phase are still captured (the
    // guest device does not hold the targets their replayed state sets); the
    // recorder's skip drops them. Counted to see whether it matters.
    if (gta4::gpu_pass::quest_source_skip &&
        (IsDrawCommandType(command.type) || command.type == CommandType::kClear ||
         command.type == CommandType::kResolve)) {
      g_quest_source_dropped[3].fetch_add(1, std::memory_order_relaxed);
    }
    // Count only.
    if (gta4::gpu_pass::quest_phase == 2 && IsDrawCommandType(command.type) &&
        g_quest_shadow_stats.load(std::memory_order_relaxed)) {
      g_quest_radar_replayed.fetch_add(1, std::memory_order_relaxed);
    }
    if (command.type == CommandType::kResolve && command.bytes.size() == sizeof(ResolveCommand)) {
      ResolveCommand resolve{};
      std::memcpy(&resolve, command.bytes.data(), sizeof(resolve));
      const uint32_t known_frontbuffer = g_last_present_frontbuffer.load(std::memory_order_relaxed);
      if (QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kGuestHooks) &&
          ((known_frontbuffer && resolve.destination_texture == known_frontbuffer) ||
           (resolve.flags & 0x04000000u))) {
        std::fprintf(stderr,
                     "[ResolveOriginTrace] origin=replay caller=%08X command-list=%08X "
                     "replay-mask=%08X selector=%08X "
                     "source=%08X/%08X destination=%08X flags=%08X\n",
                     uint32_t(ctx.lr), command_list, replay_mask, command.selector_mask,
                     resolve.source.handle, resolve.source.address, resolve.destination_texture,
                     resolve.flags);
        std::fflush(stderr);
      }
    }
    if (SubmitCapturedNativeCommand(ctx, base, device, command_list, replay_mask,
                                    uint32_t(command_index + 1), command)) {
      ++submitted_count;
    }
  }
  return true;
}

void StoreAllDirty(uint8_t* base, uint32_t device) {
  StoreU64(base, device, UINT64_MAX);
  StoreU64(base, device + 8, UINT64_MAX);
  StoreU64(base, device + 16, UINT64_MAX);
  StoreU64(base, device + 24, UINT64_MAX);
  StoreU64(base, device + 32, UINT64_MAX);
}

void ApplyNativeDirtyDefaults(uint8_t* base, uint32_t device) {
  StoreU64(base, device + 16, LoadU64(base, device + 16) | kNativeDirtyMask16);
  StoreU64(base, device + 24, LoadU64(base, device + 24) | kNativeDirtyMask24);
  StoreU64(base, device + 32, LoadU64(base, device + 32) | kNativeDirtyMask32);
}

void ApplyDeviceCpuPrefix(uint8_t* base, uint32_t device) {
  StoreU64(base, device + 11816, UINT32_MAX);
  for (uint32_t index = 0; index < 26; ++index) {
    const uint32_t address = device + 1152 + index * 24;
    StoreU32(base, address, LoadU32(base, address) & ~uint32_t(3));
  }
  for (uint32_t index = 0; index < 18; ++index) {
    const uint32_t address = device + 1776 + index * 8;
    StoreU32(base, address, (LoadU32(base, address) & ~uint32_t(3)) | 1);
  }

  StoreU32(base, device + 10428, 0x20002000);
  StoreU32(base, device + 10604, 8);
  StoreU32(base, device + 10708, 0x000FF000);
  StoreU32(base, device + 10712, 0x000FF100);
  StoreU32(base, device + 10564, LoadU32(base, device + 10564) | 0x00080000);
  StoreU32(base, device + 10628, 14);
  StoreU32(base, device + 10580, 4);
  StoreU32(base, device + 10688, 4);
  StoreU32(base, device + 10768, 14);
  StoreU32(base, device + 10772, 16);
  StoreU32(base, device + 10568, LoadU32(base, device + 10568) | 0x00010000);
  StoreU32(base, device + 10444, 0x00FFFFFF);
  StoreU32(base, device + 10824, 2);
  StoreU32(base, device + 10916, 14);
  StoreAllDirty(base, device);
}

void PublishGlobalDevice(uint8_t* base, uint32_t device) {
  const uint32_t global_device = LoadU32(base, kVdGlobalDeviceImport);
  if (global_device) {
    StoreU32(base, global_device, device);
  }
}

void FreeNativeDeviceAllocation(PPCContext& ctx, uint8_t* base, uint32_t device) {
  const uint32_t fallback = LoadU32(base, device + 16712);
  if (fallback) {
    InvokeGuest(ctx, base, sub_821B3700, fallback, kFallbackAllocationFreeFlags);
  }
  FreeAlignedGuestAllocation(ctx, base, device);
}

void InitializeNativeCommandScratch(uint8_t* base, uint32_t device) {
  const uint32_t scratch = LoadU32(base, device + 16712);
  StoreU32(base, device + kCommandScratchHeadOffset, 0);
  StoreU32(base, device + kCommandScratchWriteOffset, scratch);
  StoreU32(base, device + kCommandScratchEndOffset, scratch ? scratch + kCommandScratchSize : 0);
}

NativeDirtyState ConsumeNativeDrawDirtyState(uint8_t* base, uint32_t device) {
  NativeDirtyState dirty_state{};
  for (uint32_t index = 0; index < dirty_state.words.size(); ++index) {
    dirty_state.words[index] = LoadU64(base, device + index * sizeof(uint64_t));
    StoreU64(base, device + index * sizeof(uint64_t), 0);
  }
  // value 3, check 1: lost_dirty (off: one relaxed load).
  if (g_c1_lost_on.load(std::memory_order_relaxed)) [[unlikely]] QuestC1NoteConsume(dirty_state);
  return dirty_state;
}

bool InitializePrimaryCpuState(PPCContext& ctx, uint8_t* base, uint32_t device,
                               uint32_t presentation) {
  InvokeGuest(ctx, base, __imp__RtlInitializeCriticalSection, device + 14928);
  InvokeGuest(ctx, base, __imp__RtlInitializeCriticalSection, device + 14956);
  StoreU8(base, device + 10942, LoadU8(base, device + 10942) | 4);
  PublishGlobalDevice(base, device);

  const uint32_t scratch = LoadU32(base, device + 16712);
  if (!scratch) {
    return false;
  }
  StoreU16(base, scratch, 0);
  PPCContext config_result =
      InvokeGuest(ctx, base, __imp__ExGetXConfigSetting, 3, 10, device + 16700, 4, scratch);
  if (config_result.r3.s32 < 0) {
    return false;
  }

  StoreU32(base, device + 21540, UINT32_MAX);
  StoreU32(base, device + 21544, UINT32_MAX);
  ApplyDeviceCpuPrefix(base, device);

  PPCContext display_result = InvokeGuest(ctx, base, sub_82A503C8, device, presentation);
  if (!display_result.r3.u32) {
    return false;
  }
  InvokeGuest(ctx, base, sub_82A50160, device);

  PPCContext frequency_result = InvokeGuest(ctx, base, sub_82A153C0, scratch);
  (void)frequency_result;
  const int64_t frequency = int64_t(LoadU64(base, scratch));
  if (frequency > 0) {
    const float frequency_float = float(frequency);
    StoreU32(base, device + 21568, std::bit_cast<uint32_t>(frequency_float));
    StoreU32(base, device + 21572, std::bit_cast<uint32_t>(1.0f / frequency_float));
  }

  InvokeGuest(ctx, base, sub_82A4DAB0, device);
  InvokeGuest(ctx, base, sub_82A3BAA8, device, 0);
  return InvokeGuest(ctx, base, sub_82A53058, device).r3.u32 != 0;
}

bool InitializeSecondaryCpuState(PPCContext& ctx, uint8_t* base, uint32_t device) {
  StoreU8(base, device + 10940, LoadU8(base, device + 10940) | 0x80);
  StoreU32(base, device + 14920, UINT32_MAX);
  StoreU32(base, device + 21540, UINT32_MAX);
  StoreU32(base, device + 21544, UINT32_MAX);
  ApplyDeviceCpuPrefix(base, device);
  InvokeGuest(ctx, base, sub_82A50160, device);
  return true;
}

void RetireNativeBoundResource(uint8_t* base, uint32_t device, uint32_t resource) {
  if (!resource) {
    return;
  }
  const uint32_t live_fence = LoadU32(base, device + kLiveResourceFenceOffset);
  if (live_fence) {
    StoreU32(base, resource + kResourceFenceOffset, live_fence);
  }
}

void ApplyNativeShaderState(PPCContext& ctx, uint8_t* base, GuestFunction implementation) {
  const uint32_t device = ctx.r3.u32;
  const uint32_t pending_resource_mask = LoadU32(base, device + kPendingResourceMaskOffset);

  // The generated shader setters combine CPU-visible shader state expansion with an
  // eight-byte PM4 resource-retirement packet. Native mode retains the former, while
  // making the packet predicate false for this synchronous call.
  StoreU32(base, device + kPendingResourceMaskOffset, 0);
  implementation(ctx, base);
  StoreU32(base, device + kPendingResourceMaskOffset, pending_resource_mask);
}

// No title depth of field. The post-FX composite blends every pixel with four
// neighbours 1.5 texels away, weighted by a blur amount that grows with
// distance between dofBlur.y and dofBlur.z (pixel c211, with dofProj c209 and
// dofDist c210). On a 1280x960 eye spread over ~100 degrees (~12 pixels per
// degree) that turns everything past a few metres to mush. Zero min and max
// blur in the device's pixel constants after the title sets them; the
// composite's edge filter (same taps) keeps working.
REXCVAR_DEFINE_BOOL(gta4_quest_dof, false, "GTA IV/Graphics/Post-Processing",
                    "Keep the title's depth-of-field blur (off: sharp at every distance)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

extern "C" void sub_82A42250(PPCContext& ctx, uint8_t* base) {
  // S0 bit 8 (measurement only; off: one relaxed bool)
  if (g_sh_title_on.load(std::memory_order_relaxed)) [[unlikely]]
    ShTitleNote(1, ctx.r4.u32, ctx.r6.u32, uint32_t(ctx.lr), base, ctx.r1.u32);
  // gta4_quest_sun_stagger_log, read only; off: one relaxed bool
  if (g_sst_on.load(std::memory_order_relaxed)) [[unlikely]]
    SstNoteSetter(1, ctx.r4.u32, ctx.r6.u32, ctx.r5.u32, ctx.r3.u32, uint32_t(ctx.lr), base);
  constexpr uint32_t kDofBlurRegister = 211;
  const uint32_t device = ctx.r3.u32;
  const uint32_t first_register = ctx.r4.u32;
  const uint32_t register_count = ctx.r6.u32;
  __imp__sub_82A42250(ctx, base);
  if (first_register > kDofBlurRegister ||
      uint64_t(first_register) + register_count <= kDofBlurRegister ||
      REXCVAR_GET(gta4_quest_dof)) {
    return;
  }
  const uint32_t blur = device + 0x1780 + kDofBlurRegister * 16;
  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
    REXLOG_WARN("gta4-quest-dof: c211 set by {:08X} first={} count={} blur=({}, {}, {}, {}) -> y=z=0",
                uint32_t(ctx.lr), first_register, register_count,
                std::bit_cast<float>(LoadU32(base, blur)), std::bit_cast<float>(LoadU32(base, blur + 4)),
                std::bit_cast<float>(LoadU32(base, blur + 8)),
                std::bit_cast<float>(LoadU32(base, blur + 12)));
  }
  StoreU32(base, blur + 4, 0);
  StoreU32(base, blur + 8, 0);
}

extern "C" void sub_82A42168(PPCContext& ctx, uint8_t* base) {
  // S0 bit 8 (measurement only; off: one relaxed bool)
  if (g_sh_title_on.load(std::memory_order_relaxed)) [[unlikely]]
    ShTitleNote(0, ctx.r4.u32, ctx.r6.u32, uint32_t(ctx.lr), base, ctx.r1.u32);
  // gta4_quest_sun_stagger_log, read only; off: one relaxed bool
  if (g_sst_on.load(std::memory_order_relaxed)) [[unlikely]]
    SstNoteSetter(0, ctx.r4.u32, ctx.r6.u32, ctx.r5.u32, ctx.r3.u32, uint32_t(ctx.lr), base);
  if (!QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) || !IsNativeMode()) {
    __imp__sub_82A42168(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  const uint32_t first_register = ctx.r4.u32;
  const uint32_t source = ctx.r5.u32;
  const uint32_t register_count = ctx.r6.u32;
  const uint32_t caller = uint32_t(ctx.lr);
  const uint64_t register_end = uint64_t(first_register) + uint64_t(register_count);
  const bool touches_gbuffer_transform = register_count && first_register < 12 && register_end > 8;

  std::array<uint32_t, 16> transform_before{};
  if (touches_gbuffer_transform) {
    for (uint32_t index = 0; index < transform_before.size(); ++index) {
      transform_before[index] =
          LoadU32(base, device + kReplayVertexTransformConstantsOffset + index * sizeof(uint32_t));
    }
  }

  __imp__sub_82A42168(ctx, base);

  if (!touches_gbuffer_transform) {
    return;
  }

  std::array<uint32_t, 16> transform_after{};
  for (uint32_t index = 0; index < transform_after.size(); ++index) {
    transform_after[index] =
        LoadU32(base, device + kReplayVertexTransformConstantsOffset + index * sizeof(uint32_t));
  }
  static std::atomic<uint64_t> transform_upload_count{0};
  static std::atomic<uint64_t> bad_transform_upload_count{0};
  const uint64_t ordinal = transform_upload_count.fetch_add(1, std::memory_order_relaxed) + 1;
  const bool known_offscreen_transform =
      transform_after[12] == 0x431B959E && transform_after[13] == 0x4311C5BE &&
      transform_after[14] == 0x3C7DD5B0 && transform_after[15] == 0x415D1833;
  const uint64_t bad_ordinal =
      known_offscreen_transform
          ? bad_transform_upload_count.fetch_add(1, std::memory_order_relaxed) + 1
          : 0;
  if (ordinal > 64 && (!bad_ordinal || bad_ordinal > 32)) {
    return;
  }

  uint64_t source_hash = 0;
  if (source && register_count <= 256) {
    source_hash = XXH3_64bits(GuestPointer(base, source), size_t(register_count) * 16);
  }
  const uint32_t submitted_frame = LoadU32(base, device + kSubmittedFrameOffset);
  REXLOG_INFO(
      "gta4-native-cause: point=vertex-constant-producer frame={} ordinal={} "
      "bad-ordinal={} caller={:08X} device={:08X} first={} count={} "
      "source={:08X} source-hash={:016X} known-offscreen={} "
      "before-c11={:08X},{:08X},{:08X},{:08X} "
      "after-c8={:08X},{:08X},{:08X},{:08X} "
      "after-c9={:08X},{:08X},{:08X},{:08X} "
      "after-c10={:08X},{:08X},{:08X},{:08X} "
      "after-c11={:08X},{:08X},{:08X},{:08X}",
      submitted_frame, ordinal, bad_ordinal, caller, device, first_register, register_count, source,
      source_hash, known_offscreen_transform, transform_before[12], transform_before[13],
      transform_before[14], transform_before[15], transform_after[0], transform_after[1],
      transform_after[2], transform_after[3], transform_after[4], transform_after[5],
      transform_after[6], transform_after[7], transform_after[8], transform_after[9],
      transform_after[10], transform_after[11], transform_after[12], transform_after[13],
      transform_after[14], transform_after[15]);
}

void LogKnownOffscreenTransformBoundary(std::string_view point, const PPCContext& ctx,
                                        uint8_t* base, uint32_t object,
                                        uint32_t explicit_device = 0) {
  if (!QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) || !IsNativeMode()) {
    return;
  }
  const uint32_t device = explicit_device ? explicit_device : LoadU32(base, kDeferredDeviceGlobal);
  if (!device) {
    return;
  }
  const std::array<uint32_t, 16> transform = CaptureLiveVertexTransform(base, device);
  if (!IsKnownOffscreenVertexTransform(transform)) {
    return;
  }
  const uint64_t constants_hash = XXH3_64bits(
      GuestPointer(base, device + kReplayShaderConstantsOffset), kReplayShaderConstantsSize);
  const uint64_t transform_hash =
      XXH3_64bits(GuestPointer(base, device + kReplayVertexTransformConstantsOffset),
                  kReplayVertexTransformConstantsSize);
  const NativeShaderBindingDiagnosticState bindings = CaptureNativeShaderBindings(device);
  REXLOG_INFO(
      "gta4-native-cause: point={} frame={} caller={:08X} object={:08X} "
      "device={:08X} args={:08X},{:08X},{:08X},{:08X},{:08X} "
      "vs-handle={:08X} ps-handle={:08X} vdecl={:08X} ib={:08X} "
      "constants={:016X} transform={:016X} "
      "c8={:08X},{:08X},{:08X},{:08X} "
      "c9={:08X},{:08X},{:08X},{:08X} "
      "c10={:08X},{:08X},{:08X},{:08X} "
      "c11={:08X},{:08X},{:08X},{:08X}",
      point, LoadU32(base, device + kSubmittedFrameOffset), uint32_t(ctx.lr), object, device,
      ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, bindings.vertex_shader,
      bindings.pixel_shader, LoadU32(base, device + kVertexDeclarationOffset),
      LoadU32(base, device + kIndexBufferOffset), constants_hash, transform_hash, transform[0],
      transform[1], transform[2], transform[3], transform[4], transform[5], transform[6],
      transform[7], transform[8], transform[9], transform[10], transform[11], transform[12],
      transform[13], transform[14], transform[15]);
}

void LogKnownOffscreenTransformTransition(std::string_view point, uint8_t* base, uint32_t device,
                                          uint32_t caller, uint32_t object,
                                          const std::array<uint32_t, 5>& args,
                                          const std::array<uint32_t, 16>& before,
                                          const std::array<uint32_t, 16>& after) {
  if (!QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) || !IsNativeMode() ||
      !device) {
    return;
  }
  const bool before_known = IsKnownOffscreenVertexTransform(before);
  const bool after_known = IsKnownOffscreenVertexTransform(after);
  if (!before_known && !after_known) {
    return;
  }
  const uint64_t before_hash = XXH3_64bits(before.data(), sizeof(before));
  const uint64_t after_hash = XXH3_64bits(after.data(), sizeof(after));
  REXLOG_INFO(
      "gta4-native-cause: point={} frame={} caller={:08X} object={:08X} "
      "device={:08X} args={:08X},{:08X},{:08X},{:08X},{:08X} "
      "before-known={} after-known={} changed={} "
      "before-transform={:016X} after-transform={:016X} "
      "before-c8={:08X},{:08X},{:08X},{:08X} "
      "before-c9={:08X},{:08X},{:08X},{:08X} "
      "before-c10={:08X},{:08X},{:08X},{:08X} "
      "before-c11={:08X},{:08X},{:08X},{:08X} "
      "after-c8={:08X},{:08X},{:08X},{:08X} "
      "after-c9={:08X},{:08X},{:08X},{:08X} "
      "after-c10={:08X},{:08X},{:08X},{:08X} "
      "after-c11={:08X},{:08X},{:08X},{:08X}",
      point, LoadU32(base, device + kSubmittedFrameOffset), caller, object, device, args[0],
      args[1], args[2], args[3], args[4], before_known, after_known, before != after, before_hash,
      after_hash, before[0], before[1], before[2], before[3], before[4], before[5], before[6],
      before[7], before[8], before[9], before[10], before[11], before[12], before[13], before[14],
      before[15], after[0], after[1], after[2], after[3], after[4], after[5], after[6], after[7],
      after[8], after[9], after[10], after[11], after[12], after[13], after[14], after[15]);
}

template <typename Function>
void TraceKnownOffscreenTransformTransition(std::string_view point, PPCContext& ctx, uint8_t* base,
                                            Function function) {
  if (!QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) || !IsNativeMode()) {
    function(ctx, base);
    return;
  }
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  if (!device) {
    function(ctx, base);
    return;
  }
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t object = ctx.r3.u32;
  const std::array<uint32_t, 5> args = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32};
  const std::array<uint32_t, 16> before = CaptureLiveVertexTransform(base, device);
  function(ctx, base);
  const std::array<uint32_t, 16> after = CaptureLiveVertexTransform(base, device);
  LogKnownOffscreenTransformTransition(point, base, device, caller, object, args, before, after);
}

extern "C" void sub_828C6568(PPCContext& ctx, uint8_t* base) {
  if (PhoneCaptureActive()) {
    g_phone_context.material = ctx.r3.u32;
    PhoneTraceLog("material-select", fmt::format("run={} occurrence={} material={:08X} selector={} explicit={} caller={:08X}",
        g_phone_run.load(), g_phone_context.occurrence, ctx.r3.u32, ctx.r4.u32, ctx.r6.u32, uint32_t(ctx.lr)));
  }
  // gta4_quest_hook_fastpath bit 3: the thread_local can only be non-null when
  // the provenance trace is configured for the run.
  const bool trace = NativeSelectorTracePossible() && g_native_deferred_selector_trace != nullptr;
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t effect = ctx.r3.u32;
  const uint32_t material_index = ctx.r4.u32;
  const uint32_t explicit_handle = ctx.r6.u32;
  const uint32_t active_before = trace ? LoadU32(base, kActiveDeferredTechniqueGlobal) : 0;
  TraceKnownOffscreenTransformTransition("offscreen-transition-material-list-select", ctx, base,
                                         __imp__sub_828C6568);
  if (trace) {
    TraceNativeDeferredSelectorResolution(base, ctx, caller, effect, material_index, explicit_handle,
                                           active_before);
  }
}

extern "C" void sub_828C64C8(PPCContext& ctx, uint8_t* base) {
  if (PhoneCaptureActive()) {
    g_phone_context.material = ctx.r3.u32;
    g_phone_context.mode = ctx.r4.u32;
    g_phone_context.technique = LoadU32(base, kActiveDeferredTechniqueGlobal);
    PhoneTraceLog("material-pass", fmt::format("run={} occurrence={} material={:08X} technique={:08X} mode={} caller={:08X}",
        g_phone_run.load(), g_phone_context.occurrence, ctx.r3.u32, g_phone_context.technique,
        ctx.r4.u32, uint32_t(ctx.lr)));
  }
  if (IsNativeMode() && RequiresFullLightingConstants(GetNativeLightingContext())) {
    // The selector has already applied mode overrides and any null-handle
    // fallback. Record the exact pass BEFORE sub_828C8F38 can replay draws.
    // generated .65:44567 computes pass = technique->passes + mode * 32.
    LightingContext& lighting = g_native_lighting_context;
    lighting.effective_technique = LoadU32(base, kActiveDeferredTechniqueGlobal);
    lighting.effective_mode = ctx.r4.u32;
    lighting.pass = lighting.effective_technique
                        ? LoadU32(base, lighting.effective_technique +
                                           kDeferredTechniquePassTableOffset) +
                              lighting.effective_mode * kDeferredTechniquePassStride
                        : 0;
    if (NativeSelectorTracePossible()) TraceNativeDeferredSelectorPass(base, uint32_t(ctx.lr));
  }
  __imp__sub_828C64C8(ctx, base);
}

#if defined(__ANDROID__)
// ---- SDC stage 1, design W (quest/sdc/sdc_prog.h) -----------
// A static model (a sub_828C4338 call inside a static sub_821BB6D8 command) has one PROGRAM per geometry: the draws
// its sub_828C6620 issued, each with the device regions the model's code changed since the model's entry and the
// state slots the hooks hold at the draw. gta4_quest_sdc bit 32: record + compare with the previous recording (the
// guest runs everything: a census of how repeatable the programs are). Bit 64: a model whose programs were confirmed
// twice is replayed - sub_828C6620 is not called; per recorded draw the slots are noted, the regions written, the
// host draw hook called, and everything is put back (regions flagged dirty again, slots re-noted). Verified again
// (a recording call) every `period` uses and after any guest D3D resource was released.
// Rules that keep it exact (docs section 10): a model call is replay or record as a whole; once one geometry of a
// call ran in the guest the rest of that call does too; the live transform groups (c0..c15) are never written and a
// geometry that changes them, changes the lighting context, or draws through another hook is refused for good.
std::atomic<uint32_t> g_sdc_prog_mode{0};      // gta4_quest_sdc & (32 | 64), latched at the Present
std::atomic<uint32_t> g_sdc_release_epoch{1};  // + 1 when a guest D3D resource dies (D3DResource_Release)
std::atomic<uint32_t> g_sdc_frame_early{1};    // the present serial (SdcOnPresent), for the pauses
thread_local bool t_sdc_tagged = false;        // inside a tagged static command (SR0 / SR1 item ids)
thread_local bool t_sdc_static_cmd = false;    // inside a static sub_821BB6D8 command (SdcCommand)

// ---- SDC SR0 (quest/sdc/sdc_sr0.h part B) -------------------
// gta4_quest_sdc bit 512, count only. (1) The prologue of a static model command: the device regions that differ
// between the command's entry and its first model (sub_828C4338). (2) Inheritance: what a block of static commands
// leaves in the device block for the first draw outside it.
thread_local bool t_sdc_in_static = false;      // a static command runs (its draws are not "outside")
thread_local bool t_sdc_live_prologue = false;  // ... and has not reached its first model yet
thread_local bool t_sdc_live_open = false;      // a block of static commands is open on this thread
struct SdcLiveThread {
  quest_sdc_prog::Baseline s0, s1, entry, now;
  quest_sdc_sr0::Regions touched;
  uint32_t device = 0;
  quest_sdc_sr0::LiveCounters c;
};
thread_local std::unique_ptr<SdcLiveThread> t_sdc_live;

bool SdcLiveCommandBegin(uint8_t* base) {
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  if (!device) return false;
  if (!t_sdc_live) t_sdc_live = std::make_unique<SdcLiveThread>();
  SdcLiveThread& l = *t_sdc_live;
  if (l.device != device) t_sdc_live_open = false;
  l.device = device;
  quest_sdc_prog::TakeBaseline(GuestPointer(base, device), l.entry);
  if (t_sdc_live_open) {
    quest_sdc_sr0::AndNot(l.touched, quest_sdc_sr0::Diff(l.s1, l.entry));  // rewritten by other code in between
  } else {
    l.s0 = l.entry;
    l.touched = {};
  }
  t_sdc_in_static = true;
  t_sdc_live_prologue = true;
  return true;
}
void SdcLiveCommandEnd(uint8_t* base) {
  SdcLiveThread& l = *t_sdc_live;
  t_sdc_in_static = false;
  t_sdc_live_prologue = false;
  quest_sdc_prog::TakeBaseline(GuestPointer(base, l.device), l.s1);
  quest_sdc_sr0::Or(l.touched, quest_sdc_sr0::Diff(l.entry, l.s1));
  t_sdc_live_open = true;
}
void SdcLivePrologue(uint8_t* base) {  // the command's first sub_828C4338
  t_sdc_live_prologue = false;
  SdcLiveThread& l = *t_sdc_live;
  quest_sdc_prog::TakeBaseline(GuestPointer(base, l.device), l.now);
  quest_sdc_sr0::NotePrologue(l.c, quest_sdc_sr0::Diff(l.entry, l.now));
}
// A draw hook's head (0 DrawIndexedPrimitive, 1 DrawPrimitive, 2 DrawPrimitiveUP) outside a static command while a
// block is open: the block ends here.
void SdcLiveForeign(uint8_t* base, uint32_t device, uint32_t hook) {
  t_sdc_live_open = false;
  SdcLiveThread& l = *t_sdc_live;
  if (device != l.device) return;
  quest_sdc_prog::TakeBaseline(GuestPointer(base, device), l.now);
  quest_sdc_sr0::NoteInherit(l.c, quest_sdc_sr0::Inherit(l.touched, l.s0, l.s1, l.now), hook);
}

// ---- SR0: which resource releases hit a static program (bit 32 on: the programs are the index) ----------------------
std::atomic<bool> g_sdc_inv_on{false};
std::mutex g_sdc_inv_mutex;
std::vector<uint32_t> g_sdc_inv_released;  // guest resources that died since the last drain (any thread)

struct SdcProgDraw {
  quest_sdc_prog::Draw device;
  uint64_t slot_mask = 0;           // the slots stored (bit = quest_lean slot), absolute
  std::vector<uint8_t> slot_bytes;  // their commands in slot order
  bool Equals(const SdcProgDraw& o) const {
    return slot_mask == o.slot_mask && slot_bytes == o.slot_bytes && device.Equals(o.device);
  }
};
struct SdcProgGeometry {
  std::vector<SdcProgDraw> draws;
  uint32_t shader = 0;
  uint8_t confirmed = 0;  // recordings in a row equal to the stored one (1 = stored once)
  uint8_t strikes = 0;    // times a confirmed program changed (a time-varying constant): 2 = volatile, refused
  bool seen = false, refused = false, is_volatile = false;
  uint32_t object = 0;    // the guest geometry object the program was recorded from, and a hash of its first
  uint64_t object_hash = 0;  // 76 bytes (its buffer / declaration pointers): a reloaded model is recorded again
};
struct SdcProgKey {
  uint32_t model, group, bucket, lod, phase, device, forced, tech0, tech1, tech2, tech3;
  bool operator==(const SdcProgKey&) const = default;
};
struct SdcProgKeyHash {
  size_t operator()(const SdcProgKey& key) const { return size_t(XXH3_64bits(&key, sizeof(key))); }
};
struct SdcProgEntry {
  std::vector<SdcProgGeometry> geometry;  // by geometry index
  uint32_t period = 0, countdown = 0, release_epoch = 0;
  // A model that cannot be replayed now (a refused / volatile geometry, a changed program) is left to the guest
  // WITHOUT recording until this frame (g_sdc_frame; the recording itself costs more than the guest routine), the
  // pause doubling up to ~1 min; then its volatile programs get another chance.
  uint32_t skip_until = 0, backoff = 0;
  uint32_t verified_frame = 0;  // the last clean verification (a release-epoch change re-verifies at most every 64)
};
struct SdcProgCounters {
  uint64_t models_record = 0, models_replay = 0, models_clean = 0;
  uint64_t geoms_new = 0, geoms_same = 0, geoms_diff = 0, geoms_refused = 0, geoms_replayed = 0, geoms_fallback = 0;
  uint64_t geoms_volatile = 0, models_paused = 0, geoms_object = 0;
  uint64_t diff_count = 0, diff_args = 0, diff_device = 0, diff_slots = 0, diff_shader = 0;
  uint64_t draws_recorded = 0, draws_replayed = 0, slot_notes = 0, bytes_written = 0, cleared = 0;
  // where a device mismatch sits (every differing 64-byte group / region of the first differing draw)
  std::array<uint32_t, quest_sdc_prog::kVsGroups> diff_vs{};
  std::array<uint32_t, quest_sdc_prog::kPsGroups> diff_ps{};
  uint32_t diff_fetch = 0, diff_fixed = 0, diff_bool = 0, diff_rows = 0, diff_layout = 0, diff_dirty = 0;
  // the oracle (bit 128): draws of confirmed programs checked on record calls / with a device or a slot difference
  uint64_t oracle_draws = 0, oracle_device_bad = 0, oracle_device_words = 0, oracle_slots_bad = 0;
  // SR0: guest resources released / of them referenced by a stored program / programs referencing those
  uint64_t inv_released = 0, inv_hit = 0, inv_items = 0, inv_frames_hit = 0;
};

// A device mismatch between two recordings of one draw: which regions differ.
void SdcProgDiffWhere(SdcProgCounters& c, const quest_sdc_prog::Draw& a, const quest_sdc_prog::Draw& b) {
  namespace sp = quest_sdc_prog;
  bool layout = a.writes.size() != b.writes.size() || a.bytes.size() != b.bytes.size();
  for (size_t i = 0; !layout && i < a.writes.size(); ++i)
    layout = a.writes[i].offset != b.writes[i].offset || a.writes[i].size != b.writes[i].size;
  if (layout) {
    ++c.diff_layout;
    return;
  }
  if (a.dirty != b.dirty) ++c.diff_dirty;
  for (const sp::Write& w : a.writes)
    for (uint32_t at = 0; at < w.size; at += 4) {
      if (std::memcmp(a.bytes.data() + w.at + at, b.bytes.data() + w.at + at, 4) == 0) continue;
      const uint32_t offset = w.offset + at;
      if (offset >= sp::kVsBase && offset < sp::kVsBase + sp::kVsGroups * sp::kGroupBytes) {
        ++c.diff_vs[(offset - sp::kVsBase) / sp::kGroupBytes];
        at = ((offset - sp::kVsBase) / sp::kGroupBytes + 1) * sp::kGroupBytes + sp::kVsBase - w.offset - 4;
      } else if (offset >= sp::kPsBase && offset < sp::kPsBase + sp::kPsGroups * sp::kGroupBytes) {
        ++c.diff_ps[(offset - sp::kPsBase) / sp::kGroupBytes];
        at = ((offset - sp::kPsBase) / sp::kGroupBytes + 1) * sp::kGroupBytes + sp::kPsBase - w.offset - 4;
      } else if (offset >= sp::kFetchBase && offset < sp::kFetchBase + sp::kStages * sp::kFetchBytes) {
        ++c.diff_fetch;
      } else if (offset == sp::kBoolVs || offset == sp::kBoolPs) {
        ++c.diff_bool;
      } else if (offset >= sp::kIndexBuffer && offset < sp::kTexHandleBase + sp::kStages * 4 &&
                 !(offset >= 12640)) {
        ++c.diff_rows;
      } else {
        ++c.diff_fixed;
      }
    }
}
struct SdcProgThread {
  std::unordered_map<SdcProgKey, SdcProgEntry, SdcProgKeyHash> entries;
  SdcProgCounters c;
  std::vector<uint8_t> saved, pre_bytes, scratch;
  std::vector<std::pair<uint32_t, uint32_t>> pre;  // (slot, offset into pre_bytes): the slots' pre-values of the call
  uint64_t pre_slots = 0;                          // ... and which slots have one
  quest_sdc_prog::Pending pending;                 // the device words' pre-values of the call
  // SR0: guest resource (texture / vertex buffer / index buffer) -> stored programs that bind it
  std::unordered_map<uint32_t, uint32_t> refs;
  std::vector<uint32_t> released;
};
thread_local std::unique_ptr<SdcProgThread> t_sdc_prog;

struct SdcProgModel {
  SdcProgThread* thread = nullptr;
  SdcProgEntry* entry = nullptr;
  uint32_t device = 0, model = 0;
  bool replay = false, guest_ran = false, mismatch = false, recorded_any = false;
  // record mode
  quest_sdc_prog::Baseline baseline;
  quest_sdc_prog::Accum accum;
  quest_lean::StateSlots slots_base;
  uint64_t noted = 0;
  SdcProgGeometry* recording = nullptr;
  std::vector<SdcProgDraw> fresh;
  bool unsupported = false;
  uint32_t shader = 0, object = 0;
  uint64_t object_hash = 0;
  LightingContext lighting{};
};
thread_local std::unique_ptr<SdcProgModel> t_sdc_model_storage;

void SdcProgNoteSlot(SdcProgModel& model, int slot) {
  if (slot < 0 || slot >= int(quest_lean::kSlotCount)) return;
  model.noted |= uint64_t{1} << slot;
  if (slot >= int(quest_lean::kSlotTextures) && slot < int(quest_lean::kSlotStreams))
    model.accum.noted_stages |= 1u << (slot - quest_lean::kSlotTextures);
  else if (slot >= int(quest_lean::kSlotStreams) && slot < int(quest_lean::kSlotIndexBuffer))
    model.accum.noted_streams |= 1u << (slot - quest_lean::kSlotStreams);
  else if (slot == int(quest_lean::kSlotIndexBuffer))
    model.accum.noted_index = true;
}

inline bool SdcProgAllZero(const uint8_t* bytes, size_t size) {
  for (size_t i = 0; i < size; ++i)
    if (bytes[i]) return false;
  return true;
}

// One Set* note of the replay (the host half of the Set* hooks, mode 2).
void SdcProgNote(uint8_t* base, uint32_t device, uint32_t slot, const uint8_t* bytes, size_t size) {
  if (slot == quest_lean::kSlotDeclaration) {
    SetVertexDeclarationCommand command;
    std::memcpy(&command, bytes, sizeof(command));
    if (command.declaration) SubmitNativeVertexDeclarationLean(base, device, command.declaration, 2);
    return;
  }
  quest_lean::StateNoteSet(bytes, size, false, 2);
  if (g_c1_on.load(std::memory_order_relaxed)) [[unlikely]] QuestC1NoteSlot(int(slot), true);
}

// The model call's scope (the sub_828C4338 hook): arms t_sdc_model for a static model, record or replay.
void SdcProgFlushRestore(uint8_t* base, SdcProgModel& m);

struct SdcProgScope {
  bool armed = false;
  uint8_t* base_ = nullptr;
  uint32_t frame_ = 0;
  SdcProgScope(PPCContext& ctx, uint8_t* base) : base_(base) {
    const uint32_t mode = g_sdc_prog_mode.load(std::memory_order_relaxed);
    if (!mode || !t_sdc_static_cmd || t_sdc_model) [[likely]] return;
    if (!IsNativeMode() || NativeCaptureActive() || QuestLeanHookStateMode() != 2) return;
    const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
    if (!device) return;
    if (!t_sdc_prog) t_sdc_prog = std::make_unique<SdcProgThread>();
    if (!t_sdc_model_storage) t_sdc_model_storage = std::make_unique<SdcProgModel>();
    SdcProgThread& thread = *t_sdc_prog;
    if (thread.entries.size() > 24000) [[unlikely]] {  // (never trimmed otherwise: everything is learnt again)
      thread.entries.clear();
      ++thread.c.cleared;
    }
    const SdcProgKey key{ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, gta4::gpu_pass::quest_phase, device,
                         LoadU32(base, 0x831C2F54), LoadU32(base, 0x82B0D1F8), LoadU32(base, 0x831C2744),
                         LoadU32(base, 0x82B0D1FC), LoadU32(base, 0x82B0D200)};
    SdcProgEntry& entry = thread.entries[key];
    const uint32_t frame = g_sdc_frame_early.load(std::memory_order_relaxed);
    if (entry.skip_until) {
      if (int32_t(frame - entry.skip_until) < 0) {
        ++thread.c.models_paused;
        return;  // paused: the plain guest path, nothing recorded
      }
      entry.skip_until = 0;
      for (SdcProgGeometry& g : entry.geometry)
        if (g.is_volatile) g = SdcProgGeometry{};  // another chance: learnt from scratch
    }
    SdcProgModel& m = *t_sdc_model_storage;
    frame_ = frame;
    m.thread = &thread;
    m.entry = &entry;
    m.device = device;
    m.model = ctx.r3.u32;
    m.guest_ran = m.mismatch = m.recorded_any = m.unsupported = false;
    m.recording = nullptr;
    m.noted = 0;
    // (a resource release anywhere asks for a new verification, but not more often than every 64 frames per model:
    // while driving something is released every few frames, and the replay itself checks the geometry object)
    bool ready = (mode & quest_sdc::kModeReplay) != 0 && !entry.geometry.empty() && entry.countdown != 0 &&
                 (entry.release_epoch == g_sdc_release_epoch.load(std::memory_order_relaxed) ||
                  frame - entry.verified_frame < 64);
    if (ready)
      for (const SdcProgGeometry& g : entry.geometry)
        if (g.seen && (g.refused || g.confirmed < 2)) ready = false;
    m.replay = ready;
    if (ready) {
      --entry.countdown;
      ++thread.c.models_replay;
    } else {
      quest_sdc_prog::TakeBaseline(GuestPointer(base, device), m.baseline);
      m.accum = {};
      m.slots_base = quest_lean::State().slots;
      ++thread.c.models_record;
    }
    t_sdc_model = &m;
    armed = true;
  }
  ~SdcProgScope() {
    if (!armed) return;
    SdcProgModel& m = *t_sdc_model;
    SdcProgEntry& entry = *m.entry;
    if (!m.replay) {
      // a clean verification: everything recorded in this call equalled the stored programs
      if (m.recorded_any && !m.mismatch) {
        entry.period = entry.period ? std::min<uint32_t>(entry.period * 2, 256) : 4;
        entry.countdown = entry.period;
        entry.release_epoch = g_sdc_release_epoch.load(std::memory_order_relaxed);
        entry.verified_frame = frame_;
        entry.backoff = 0;
        ++m.thread->c.models_clean;
      } else if (m.mismatch) {
        entry.period = 0;
        entry.countdown = 0;
        bool blocked = false;  // a geometry that will not replay: pause the whole model (no recording meanwhile)
        for (const SdcProgGeometry& g : entry.geometry) blocked = blocked || (g.seen && g.refused);
        if (blocked) {
          entry.backoff = entry.backoff ? std::min<uint32_t>(entry.backoff * 2, 2048) : 128;
          entry.skip_until = (frame_ + entry.backoff) | 1u;
        }
      }
    } else {
      SdcProgFlushRestore(base_, m);  // the call's replayed draws: everything back to the pre-values
      if (m.guest_ran) entry.countdown = 0;  // a geometry without a program appeared: the next call records
    }
    t_sdc_model = nullptr;
  }
};

// The replay of one geometry's program (instead of sub_828C6620).
void SdcProgReplay(PPCContext& ctx, uint8_t* base, SdcProgModel& m, const SdcProgGeometry& geometry) {
  SdcProgThread& thread = *m.thread;
  quest_lean::StateSlots& slots = quest_lean::State().slots;
  uint8_t* const device = GuestPointer(base, m.device);
  const PPCRegister r3 = ctx.r3, r4 = ctx.r4, r5 = ctx.r5, r6 = ctx.r6, r7 = ctx.r7;
  const uint64_t lr = ctx.lr;
  for (const SdcProgDraw& draw : geometry.draws) {
    size_t at = 0;
    for (uint32_t slot = 0; slot < quest_lean::kSlotRenderTargets; ++slot) {
      if (!((draw.slot_mask >> slot) & 1u)) continue;
      const auto [current, size] = quest_lean::SlotBytes(slots, slot);
      const uint8_t* const want = draw.slot_bytes.data() + at;
      at += size;
      if (std::memcmp(current, want, size) == 0) continue;
      if (!((thread.pre_slots >> slot) & 1u)) {  // the slot's pre-value of this model call, once
        thread.pre_slots |= uint64_t{1} << slot;
        thread.pre.emplace_back(slot, uint32_t(thread.pre_bytes.size()));
        thread.pre_bytes.insert(thread.pre_bytes.end(), current, current + size);
      }
      SdcProgNote(base, m.device, slot, want, size);
      ++thread.c.slot_notes;
    }
    quest_sdc_prog::ApplyLazy(device, draw.device, thread.pending);
    thread.c.bytes_written += draw.device.bytes.size();
    ctx.r3.u64 = m.device;
    ctx.r4.u64 = draw.device.args[0];
    ctx.r5.s64 = int32_t(draw.device.args[1]);
    ctx.r6.u64 = draw.device.args[2];
    ctx.r7.u64 = draw.device.args[3];
    ctx.lr = draw.device.args[4];
    sub_82A3E348(ctx, base);  // the DrawIndexedPrimitive hook: gates, dirty consume, capture - as for the guest
    ++thread.c.draws_replayed;
  }
  ctx.r3 = r3, ctx.r4 = r4, ctx.r5 = r5, ctx.r6 = r6, ctx.r7 = r7;
  ctx.lr = lr;
  ++thread.c.geoms_replayed;
}

// The end of a replay call (or the moment one of its geometries goes to the guest after all): the device words and
// the slots the replayed draws changed go back to their pre-values; the regions are flagged dirty and the slots noted
// again, so the next real draw's capture re-reads them.
void SdcProgFlushRestore(uint8_t* base, SdcProgModel& m) {
  SdcProgThread& thread = *m.thread;
  if (thread.pending.any) quest_sdc_prog::RestoreLazy(GuestPointer(base, m.device), thread.pending);
  if (!thread.pre_slots) return;
  quest_lean::StateSlots& slots = quest_lean::State().slots;
  for (size_t i = thread.pre.size(); i-- > 0;) {
    const uint32_t slot = thread.pre[i].first;
    const uint8_t* const before = thread.pre_bytes.data() + thread.pre[i].second;
    const auto [current, size] = quest_lean::SlotBytes(slots, slot);
    if (!SdcProgAllZero(before, size) && std::memcmp(current, before, size) != 0)
      SdcProgNote(base, m.device, slot, before, size);
  }
  thread.pre.clear();
  thread.pre_bytes.clear();
  thread.pre_slots = 0;
}

// The guest geometry object of (model, index) - load32(load32(model + 4) + 4 * index), as sub_828C42F0 resolves it -
// and a hash of its first 76 bytes (the declaration / vertex / index source pointers, counts): 0 when absent.
uint64_t SdcProgObject(uint8_t* base, uint32_t model, uint32_t index, uint32_t* object_out) {
  const uint32_t table = LoadU32(base, model + 4);
  const uint32_t object = table ? LoadU32(base, table + 4 * index) : 0;
  if (object_out) *object_out = object;
  if (!object) return 0;
  return XXH3_64bits(GuestPointer(base, object), 76) ^ object;  // (the fields sub_828E7000 reads end at +75)
}

// sub_828C6620(shader r3, model r4, geometry index r5, lod r6, end r7) inside an armed model call. True: replayed
// (the guest routine must not run).
bool SdcProgBeginGeometry(PPCContext& ctx, uint8_t* base, SdcProgModel& m) {
  const uint32_t index = ctx.r5.u32;
  if (ctx.r4.u32 != m.model || index >= 256) {  // not this model's geometry: the guest, and no more replay here
    m.guest_ran = true;
    if (m.replay) SdcProgFlushRestore(base, m);
    return false;
  }
  SdcProgEntry& entry = *m.entry;
  if (entry.geometry.size() <= index) entry.geometry.resize(index + 1);
  SdcProgGeometry& geometry = entry.geometry[index];
  if (m.replay) {
    if (!m.guest_ran && geometry.seen && !geometry.refused && geometry.confirmed >= 2 &&
        geometry.shader == ctx.r3.u32) {
      if (SdcProgObject(base, m.model, index, nullptr) == geometry.object_hash) {
        SdcProgReplay(ctx, base, m, geometry);
        return true;
      }
      ++m.thread->c.geoms_object;  // the model was reloaded: its buffers are other objects now
      geometry = SdcProgGeometry{};
    }
    m.guest_ran = true;  // (no baseline in a replay call: this one is not recorded; the next call is a record call)
    SdcProgFlushRestore(base, m);  // the guest must find the pre-values
    ++m.thread->c.geoms_fallback;
    return false;
  }
  m.recording = &geometry;
  m.fresh.clear();
  m.unsupported = false;
  m.shader = ctx.r3.u32;
  m.object_hash = SdcProgObject(base, m.model, index, &m.object);
  m.lighting = GetNativeLightingContext();
  return false;
}

// The DrawIndexedPrimitive hook's head while a geometry is recorded (the dirty words not yet consumed).
void SdcProgRecordDraw(PPCContext& ctx, uint8_t* base, uint32_t device) {
  SdcProgModel& m = *t_sdc_model;
  if (!m.recording) return;
  if (device != m.device || std::memcmp(&m.lighting, &GetNativeLightingContext(), sizeof(LightingContext)) != 0) {
    m.unsupported = true;
    return;
  }
  SdcProgDraw& draw = m.fresh.emplace_back();
  quest_sdc_prog::RecordDraw(GuestPointer(base, device), m.baseline, m.accum,
                             {ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, uint32_t(ctx.lr)}, draw.device);
  // The slots, absolute: the shaders, the declaration, the index buffer and stream 0 always (the guest skips a
  // redundant set, so "not noted" does not mean "not needed"); every other slot the hooks noted since the model's
  // entry or that differs from the entry's value. Render targets / depth-stencil belong to the pass: never.
  quest_lean::StateSlots& slots = quest_lean::State().slots;
  const uint64_t always = (uint64_t{1} << quest_lean::kSlotPixelShader) | (uint64_t{1} << quest_lean::kSlotVertexShader) |
                          (uint64_t{1} << quest_lean::kSlotDeclaration) | (uint64_t{1} << quest_lean::kSlotIndexBuffer) |
                          (uint64_t{1} << quest_lean::kSlotStreams);
  for (uint32_t slot = 0; slot < quest_lean::kSlotRenderTargets; ++slot) {
    const auto [current, size] = quest_lean::SlotBytes(slots, slot);
    const uint64_t bit = uint64_t{1} << slot;
    if (!((always | m.noted) & bit) &&
        std::memcmp(current, quest_lean::SlotBytes(m.slots_base, slot).first, size) == 0)
      continue;
    if (SdcProgAllZero(current, size)) continue;  // never noted: nothing to restore to it either
    draw.slot_mask |= bit;
    draw.slot_bytes.insert(draw.slot_bytes.end(), current, current + size);
  }
  ++m.thread->c.draws_recorded;
  // The oracle (bit 128): had the stored program of this draw been replayed over this call's baseline, would the
  // capture have read the same device and slots as it reads now from the guest?
  if ((g_sdc_prog_mode.load(std::memory_order_relaxed) & quest_sdc::kModeOracle) && m.recording->seen &&
      !m.recording->refused && m.recording->confirmed >= 2 && m.recording->draws.size() >= m.fresh.size())
      [[unlikely]] {
    SdcProgThread& thread = *m.thread;
    const SdcProgDraw& stored = m.recording->draws[m.fresh.size() - 1];
    ++thread.c.oracle_draws;
    const uint32_t words =
        quest_sdc_prog::OracleDiff(GuestPointer(base, device), m.baseline, stored.device, thread.scratch);
    if (words) ++thread.c.oracle_device_bad, thread.c.oracle_device_words += words;
    bool slots_bad = false;
    size_t at = 0;
    for (uint32_t slot = 0; slot < quest_lean::kSlotRenderTargets && !slots_bad; ++slot) {
      const auto [current, size] = quest_lean::SlotBytes(slots, slot);
      const uint8_t* expected = quest_lean::SlotBytes(m.slots_base, slot).first;
      if ((stored.slot_mask >> slot) & 1u) expected = stored.slot_bytes.data() + at, at += size;
      // (a slot nobody ever noted stays all-zero on both sides; a stored slot always wins)
      slots_bad = std::memcmp(current, expected, size) != 0;
    }
    if (slots_bad) ++thread.c.oracle_slots_bad;
  }
}

// Another draw hook (DrawPrimitive / DrawPrimitiveUP) inside a recorded geometry: not replayable.
inline void SdcProgForeignDraw() {
  if (SdcProgModel* const m = t_sdc_model) [[unlikely]]
    if (m->recording) m->unsupported = true;
}

// After the guest's sub_828C6620 of a recorded geometry: the fresh program against the stored one.
void SdcProgEndGeometry(SdcProgModel& m) {
  SdcProgGeometry& geometry = *m.recording;
  SdcProgCounters& c = m.thread->c;
  m.recording = nullptr;
  m.recorded_any = true;
  m.guest_ran = true;
  bool refused = m.unsupported;
  for (const SdcProgDraw& draw : m.fresh) refused = refused || draw.device.refused;
  if (refused) {
    if (!geometry.refused) ++c.geoms_refused;
    geometry.refused = true;
    geometry.seen = true;
    geometry.draws.clear();
    m.mismatch = true;
    return;
  }
  if (geometry.refused) {  // (refused once: stays refused)
    m.mismatch = true;
    return;
  }
  bool same = geometry.seen && geometry.shader == m.shader && geometry.object_hash == m.object_hash &&
              geometry.draws.size() == m.fresh.size();
  if (geometry.seen && !same) {
    if (geometry.shader != m.shader) ++c.diff_shader;
    else ++c.diff_count;
  }
  if (same) {
    for (size_t i = 0; i < m.fresh.size(); ++i) {
      const SdcProgDraw& a = geometry.draws[i];
      const SdcProgDraw& b = m.fresh[i];
      if (a.Equals(b)) continue;
      same = false;
      if (a.device.args != b.device.args) ++c.diff_args;
      else if (!a.device.Equals(b.device)) ++c.diff_device, SdcProgDiffWhere(c, a.device, b.device);
      else ++c.diff_slots;
      break;
    }
  }
  if (same) {
    for (size_t i = 0; i < m.fresh.size(); ++i) geometry.draws[i].device.MergeDirty(m.fresh[i].device);
    if (geometry.confirmed < 255) ++geometry.confirmed;
    ++c.geoms_same;
    return;
  }
  // A program that was confirmed and then changed carries a value that moves in time (seen: a pixel constant in
  // c208..c211 of a few models): the second time it is refused for good - a replay would show it late.
  if (geometry.seen && geometry.confirmed >= 2 && ++geometry.strikes >= 2) {
    geometry.refused = true;
    geometry.is_volatile = true;
    geometry.draws.clear();
    m.mismatch = true;
    ++c.geoms_volatile;
    return;
  }
  if (geometry.seen) {
    ++c.geoms_diff;
    m.mismatch = true;
  } else {
    ++c.geoms_new;
    m.mismatch = true;  // (a first recording is not a verification)
  }
  geometry.draws = m.fresh;
  geometry.shader = m.shader;
  geometry.object = m.object;
  geometry.object_hash = m.object_hash;
  geometry.confirmed = 1;
  geometry.seen = true;
  // SR0: the resources this program binds (the handle words among its device writes; big-endian guest pointers)
  for (const SdcProgDraw& draw : geometry.draws)
    for (const quest_sdc_prog::Write& w : draw.device.writes)
      for (uint32_t at = 0; at + 4 <= w.size; at += 4) {
        const uint32_t offset = w.offset + at;
        const bool handle = offset == quest_sdc_prog::kIndexBuffer ||
                            (offset >= quest_sdc_prog::kStreamRow &&
                             offset < quest_sdc_prog::kStreamRow + quest_sdc_prog::kStreams * 4) ||
                            (offset >= quest_sdc_prog::kTexHandleBase &&
                             offset < quest_sdc_prog::kTexHandleBase + quest_sdc_prog::kStages * 4);
        if (!handle) continue;
        const uint8_t* const b = draw.device.bytes.data() + w.at + at;
        const uint32_t resource = uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
        if (resource) ++m.thread->refs[resource];
      }
}

// "sdc-prog mode=96 models record/f=.. replay/f=.. clean/f=.. geoms same=.. new=.. diff=.. (count .. args .. device ..
//  slots .. shader ..) refused=.. replayed/f=.. fallback=.. draws recorded/f=.. replayed/f=.. notes/draw=..
//  bytes/draw=.. entries=.. cleared=.. release_epoch=.."
std::string SdcProgLine(SdcProgThread& thread, uint64_t frames) {
  const SdcProgCounters& c = thread.c;
  const double per = frames ? 1.0 / double(frames) : 0.0;
  char buf[720];
  std::snprintf(buf, sizeof(buf),
                "sdc-prog mode=%u frames=%llu models record/f=%.1f replay/f=%.1f clean/f=%.1f geoms same=%llu new=%llu "
                "diff=%llu (count %llu args %llu device %llu slots %llu shader %llu) refused=%llu volatile=%llu replayed/f=%.1f "
                "fallback=%llu draws recorded/f=%.1f replayed/f=%.1f notes/draw=%.2f bytes/draw=%.0f entries=%zu "
                "cleared=%llu release_epoch=%u paused/f=%.1f reloaded=%llu",
                g_sdc_prog_mode.load(std::memory_order_relaxed), (unsigned long long)frames,
                double(c.models_record) * per, double(c.models_replay) * per, double(c.models_clean) * per,
                (unsigned long long)c.geoms_same, (unsigned long long)c.geoms_new, (unsigned long long)c.geoms_diff,
                (unsigned long long)c.diff_count, (unsigned long long)c.diff_args, (unsigned long long)c.diff_device,
                (unsigned long long)c.diff_slots, (unsigned long long)c.diff_shader,
                (unsigned long long)c.geoms_refused, (unsigned long long)c.geoms_volatile,
                double(c.geoms_replayed) * per,
                (unsigned long long)c.geoms_fallback, double(c.draws_recorded) * per, double(c.draws_replayed) * per,
                c.draws_replayed ? double(c.slot_notes) / double(c.draws_replayed) : 0.0,
                c.draws_replayed ? double(c.bytes_written) / double(c.draws_replayed) : 0.0, thread.entries.size(),
                (unsigned long long)c.cleared, g_sdc_release_epoch.load(std::memory_order_relaxed),
                double(c.models_paused) * per, (unsigned long long)c.geoms_object);
  std::string out = buf;
  std::snprintf(buf, sizeof(buf), " | inv released=%llu hit=%llu programs=%llu frames_hit=%llu refs=%zu",
                (unsigned long long)c.inv_released, (unsigned long long)c.inv_hit,
                (unsigned long long)c.inv_items, (unsigned long long)c.inv_frames_hit, thread.refs.size());
  out += buf;
  if (c.oracle_draws) {
    std::snprintf(buf, sizeof(buf), " | oracle draws=%llu device_bad=%llu (words %llu) slots_bad=%llu",
                  (unsigned long long)c.oracle_draws, (unsigned long long)c.oracle_device_bad,
                  (unsigned long long)c.oracle_device_words, (unsigned long long)c.oracle_slots_bad);
    out += buf;
  }
  if (c.diff_device) {
    std::snprintf(buf, sizeof(buf), " | where: layout=%u dirty=%u fetch=%u fixed=%u bool=%u rows=%u vs", c.diff_layout,
                  c.diff_dirty, c.diff_fetch, c.diff_fixed, c.diff_bool, c.diff_rows);
    out += buf;
    for (uint32_t g = 0; g < quest_sdc_prog::kVsGroups; ++g)
      if (c.diff_vs[g]) std::snprintf(buf, sizeof(buf), " g%u:%u", g, c.diff_vs[g]), out += buf;
    out += " ps";
    for (uint32_t g = 0; g < quest_sdc_prog::kPsGroups; ++g)
      if (c.diff_ps[g]) std::snprintf(buf, sizeof(buf), " g%u:%u", g, c.diff_ps[g]), out += buf;
  }
  thread.c = {};
  return out;
}
#endif  // __ANDROID__ (SDC stage 1)

#if defined(__ANDROID__)
// ---- quest/sr3/sr3_native.h; gta4_quest_sr3: the native material path of a static
// drawable. Here: the state shared by the leaf wrappers below and the drawable hook; the body is further down
// (after the reader's shadow, whose guest-memory source and frame serial it uses).
namespace {
std::atomic<uint32_t> g_sr3_mode{0};       // gta4_quest_sr3 as latched at the Present
thread_local uint32_t t_sr3_cmd = 0;       // the static model command being executed (its drawable call takes it)
thread_local std::vector<quest_sr3::Call>* t_sr3_trace = nullptr;  // the guest's leaf calls of a drawable are recorded
thread_local uint32_t t_sr3_trace_mute = 0;                        // ... but not those made inside a recorded leaf
thread_local bool t_sr3_drop_dip = false;  // ceiling bit 32 (measurement only): the draw hook returns at its entry
inline void Sr3Trace(quest_sr3::CallKind kind, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0,
                     uint32_t a4 = 0) {
  if (!t_sr3_trace_mute) t_sr3_trace->push_back(quest_sr3::Call{uint8_t(kind), {a0, a1, a2, a3, a4}});
}
// The drawable hook: 0 = the guest runs as always, 1 = the guest runs and Sr3DrawableEnd compares its calls,
// 2 = done natively (the guest's routine must not run).
int Sr3DrawableBegin(PPCContext& ctx, uint8_t* base);
void Sr3DrawableEnd(uint8_t* base);
}  // namespace
#define QUEST_SR3_TRACE(...) \
  do { \
    if (t_sr3_trace) [[unlikely]] Sr3Trace(__VA_ARGS__); \
  } while (0)
#else
#define QUEST_SR3_TRACE(...) ((void)0)
#endif

// The leaf setters of the material path (quest/sr3/sr3_native.h lists them): untouched, recorded while a static
// drawable's guest walk is being compared with the native sequence.
extern "C" void sub_828E02E8(PPCContext& ctx, uint8_t* base) {
  QUEST_SR3_TRACE(quest_sr3::kCallState, ctx.r3.u32, ctx.r4.u32);
  __imp__sub_828E02E8(ctx, base);
}
extern "C" void sub_828DFF28(PPCContext& ctx, uint8_t* base) {
  QUEST_SR3_TRACE(quest_sr3::kCallPs, ctx.r3.u32);
  __imp__sub_828DFF28(ctx, base);
}
extern "C" void sub_828E01B8(PPCContext& ctx, uint8_t* base) {
  QUEST_SR3_TRACE(quest_sr3::kCallVsTexture, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  __imp__sub_828E01B8(ctx, base);
}
extern "C" void sub_828E02B0(PPCContext& ctx, uint8_t* base) {
  QUEST_SR3_TRACE(quest_sr3::kCallPsTexture, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  __imp__sub_828E02B0(ctx, base);
}
extern "C" void sub_828E0348(PPCContext& ctx, uint8_t* base) {
  QUEST_SR3_TRACE(quest_sr3::kCallVsConstants, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  __imp__sub_828E0348(ctx, base);
}
extern "C" void sub_828E0360(PPCContext& ctx, uint8_t* base) {
  QUEST_SR3_TRACE(quest_sr3::kCallPsConstants, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  __imp__sub_828E0360(ctx, base);
}
extern "C" void sub_828C42F0(PPCContext& ctx, uint8_t* base) {
  QUEST_SR3_TRACE(quest_sr3::kCallDraw, ctx.r3.u32, ctx.r4.u32);
  __imp__sub_828C42F0(ctx, base);
}
extern "C" void sub_827BAEE0(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (t_sr3_trace) [[unlikely]] {
    Sr3Trace(quest_sr3::kCallReset, ctx.r3.u32);
    ++t_sr3_trace_mute;  // (its own sub_828E02E8 calls belong to it)
    __imp__sub_827BAEE0(ctx, base);
    --t_sr3_trace_mute;
    return;
  }
#endif
  __imp__sub_827BAEE0(ctx, base);
}

extern "C" void sub_828C6620(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (t_sdc_tagged) [[unlikely]] quest_xr::SdcTagGeometry(ctx.r5.u32);  // SDC SR1: item ids per geometry
  // SDC stage 1: inside a static model call - replay this geometry's program, or record it.
  SdcProgModel* const sdc = t_sdc_model;
  if (sdc && SdcProgBeginGeometry(ctx, base, *sdc)) [[unlikely]] return;
#endif
  {
    ScopedFireMaterial fire_scope(ctx, base);
    TraceKnownOffscreenTransformTransition("offscreen-transition-material-list-render", ctx, base,
                                           __imp__sub_828C6620);
  }
#if defined(__ANDROID__)
  if (sdc && sdc->recording) [[unlikely]] SdcProgEndGeometry(*sdc);
#endif
}

extern "C" void sub_828C4338(PPCContext& ctx, uint8_t* base) {
  // The executed model, not its outer model-list, distinguishes rigid submodels
  // that share a vertex stream. r5 is a material bucket in this entry point.
  temporal_host::Scope temporal_scope(temporal_host::kKeepMatrixPose, ctx.r3.u32);
  FireModelEntry(ctx, base);
#if defined(__ANDROID__)
  if (t_sdc_live_prologue) [[unlikely]] SdcLivePrologue(base);  // SDC SR0 (bit 512, count only)
  if (t_sdc_tagged) [[unlikely]] quest_xr::SdcTagModel();       // SDC SR1: item ids per model walk
  const SdcProgScope sdc_scope(ctx, base);  // SDC stage 1 (off: one relaxed load)
#endif
  TraceKnownOffscreenTransformTransition("offscreen-transition-model-materials", ctx, base,
                                         __imp__sub_828C4338);
}

extern "C" void sub_828C4578(PPCContext& ctx, uint8_t* base) {
  // Skinned submodels retain the owning transform/skeleton from D4268 while
  // capturing the model actually being executed in this nested call.
  temporal_host::Scope temporal_scope(temporal_host::kKeepMatrixPose, ctx.r3.u32);
  __imp__sub_828C4578(ctx, base);
}

extern "C" void sub_821BE8A0(PPCContext& ctx, uint8_t* base) {
  TraceKnownOffscreenTransformTransition("offscreen-transition-model-materials-legacy-caller", ctx,
                                         base, __imp__sub_821BE8A0);
}

extern "C" void sub_828D41A8(PPCContext& ctx, uint8_t* base) {
  // This rigid-model entry passes r6 through as the material bucket, not a pose.
  temporal_host::Scope temporal_scope(ctx.r5.u32, ctx.r3.u32, 0);
#if defined(__ANDROID__)
  // gta4_quest_sr3: the drawable of a static model command - natively, or traced
  if (t_sr3_cmd) [[unlikely]] {
    const int sr3 = Sr3DrawableBegin(ctx, base);
    if (sr3 == 2) return;
    if (sr3 == 1) {
      TraceKnownOffscreenTransformTransition("offscreen-transition-model-list-caller", ctx, base,
                                             __imp__sub_828D41A8);
      Sr3DrawableEnd(base);
      return;
    }
  }
#endif
  TraceKnownOffscreenTransformTransition("offscreen-transition-model-list-caller", ctx, base,
                                         __imp__sub_828D41A8);
}

extern "C" void sub_828D4268(PPCContext& ctx, uint8_t* base) {
  temporal_host::Scope temporal_scope(ctx.r5.u32?ctx.r5.u32:ctx.r6.u32,ctx.r3.u32,ctx.r6.u32);
  TraceKnownOffscreenTransformTransition("offscreen-transition-model-transform-caller", ctx, base,
                                         __imp__sub_828D4268);
}

extern "C" void sub_828BD250(PPCContext& ctx, uint8_t* base) {
  QUEST_SR3_TRACE(quest_sr3::kCallMatrix, ctx.r3.u32, ctx.r4.u32);
  if (!QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) || !IsNativeMode()) {
    __imp__sub_828BD250(ctx, base);
    return;
  }
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t state = ctx.r3.u32;
  const uint32_t source = ctx.r4.u32;
  const std::array<uint32_t, 16> before =
      device ? CaptureLiveVertexTransform(base, device) : std::array<uint32_t, 16>{};
  std::array<uint32_t, 16> source_matrix{};
  if (source) {
    for (uint32_t index = 0; index < source_matrix.size(); ++index) {
      source_matrix[index] = LoadU32(base, source + index * sizeof(uint32_t));
    }
  }
  __imp__sub_828BD250(ctx, base);
  const std::array<uint32_t, 16> after =
      device ? CaptureLiveVertexTransform(base, device) : std::array<uint32_t, 16>{};
  if (!device ||
      (!IsKnownOffscreenVertexTransform(before) && !IsKnownOffscreenVertexTransform(after))) {
    return;
  }
  const uint64_t source_hash = XXH3_64bits(source_matrix.data(), sizeof(source_matrix));
  REXLOG_INFO(
      "gta4-native-cause: point=offscreen-transition-matrix-setter-source "
      "frame={} caller={:08X} state={:08X} source={:08X} "
      "source-transform={:016X} "
      "source-r0={:08X},{:08X},{:08X},{:08X} "
      "source-r1={:08X},{:08X},{:08X},{:08X} "
      "source-r2={:08X},{:08X},{:08X},{:08X} "
      "source-r3={:08X},{:08X},{:08X},{:08X}",
      LoadU32(base, device + kSubmittedFrameOffset), caller, state, source, source_hash,
      source_matrix[0], source_matrix[1], source_matrix[2], source_matrix[3], source_matrix[4],
      source_matrix[5], source_matrix[6], source_matrix[7], source_matrix[8], source_matrix[9],
      source_matrix[10], source_matrix[11], source_matrix[12], source_matrix[13], source_matrix[14],
      source_matrix[15]);
  const std::array<uint32_t, 5> args = {state, source, 0, 0, 0};
  LogKnownOffscreenTransformTransition("offscreen-transition-matrix-setter", base, device, caller,
                                       state, args, before, after);
}

extern "C" void sub_828E7000(PPCContext& ctx, uint8_t* base) {
  LogKnownOffscreenTransformBoundary("offscreen-boundary-render-entry", ctx, base, ctx.r3.u32);
  __imp__sub_828E7000(ctx, base);
}

extern "C" void sub_828BFC00(PPCContext& ctx, uint8_t* base) {
  LogKnownOffscreenTransformBoundary("offscreen-boundary-indexed-entry", ctx, base, ctx.r3.u32);
  __imp__sub_828BFC00(ctx, base);
}

extern "C" void sub_828C8DB0(PPCContext& ctx, uint8_t* base) {
  LogKnownOffscreenTransformBoundary("offscreen-boundary-material-vertex", ctx, base, ctx.r3.u32);
  __imp__sub_828C8DB0(ctx, base);
}

extern "C" void sub_828C8E80(PPCContext& ctx, uint8_t* base) {
  LogKnownOffscreenTransformBoundary("offscreen-boundary-material-pixel", ctx, base, ctx.r3.u32);
  __imp__sub_828C8E80(ctx, base);
}

extern "C" void sub_828C8F38(PPCContext& ctx, uint8_t* base) {
  FireMaterialPass(ctx, base, false);
  LogKnownOffscreenTransformBoundary("offscreen-boundary-material-apply", ctx, base, ctx.r3.u32);
  __imp__sub_828C8F38(ctx, base);
  FireMaterialPass(ctx, base, true);
}

extern "C" void sub_828DFF00(PPCContext& ctx, uint8_t* base) {
  QUEST_SR3_TRACE(quest_sr3::kCallVs, ctx.r3.u32);
  LogKnownOffscreenTransformBoundary("offscreen-boundary-shader-select", ctx, base, ctx.r3.u32);
  __imp__sub_828DFF00(ctx, base);
}

SurfaceDescriptor CaptureSurfaceDescriptor(uint8_t* base, uint32_t surface) {
  SurfaceDescriptor descriptor;
  descriptor.handle = surface;
  if (!surface) {
    return descriptor;
  }

  descriptor.flags = LoadU32(base, surface);
  descriptor.base = LoadU32(base, surface + 24);
  descriptor.address = LoadU32(base, surface + 28);
  descriptor.packed_dimensions = LoadU32(base, surface + 36);
  descriptor.format = LoadU32(base, surface + 40);
  descriptor.width = (std::rotl(descriptor.packed_dimensions, 14) & 0x3FFF) + 1;
  descriptor.height = (std::rotl(descriptor.packed_dimensions, 29) & 0x7FFF) + 1;
  descriptor.sample_type = DecodeSurfaceSampleType(descriptor.base);
  return descriptor;
}

uint32_t EncodeNativeFetchAddress(uint32_t address) {
  const uint32_t page = std::rotl(address, 12) & 0xFFF;
  const uint32_t bank = (page + 512) & 0x1000;
  return bank + (address & 0x1FFFFFFF);
}

int32_t TruncateViewportCoordinate(float value) {
  if (std::isnan(value) || value <= float(std::numeric_limits<int32_t>::min())) {
    return std::numeric_limits<int32_t>::min();
  }
  if (value >= float(std::numeric_limits<int32_t>::max())) {
    return std::numeric_limits<int32_t>::max();
  }
  return int32_t(value);
}

}  // namespace

extern "C" void sub_822CD0E0(PPCContext& ctx, uint8_t* base) {
  static std::atomic<uint32_t> trace_counter{0};
  const uint32_t trace = BeginCloudGuestTrace(trace_counter);
  CloudGuestStateSnapshot before{};
  if (trace) {
    before = CaptureCloudGuestState(base);
  }
  __imp__sub_822CD0E0(ctx, base);
  if (trace) {
    const CloudGuestStateSnapshot after = CaptureCloudGuestState(base);
    REXLOG_WARN("gta4-native-cloud: point=guest-publish seq={} before=[{}] after=[{}]", trace,
                FormatCloudGuestState(before), FormatCloudGuestState(after));
  }
}

extern "C" void sub_82521D10(PPCContext& ctx, uint8_t* base) {
  static std::atomic<uint32_t> trace_counter{0};
  const uint32_t trace = BeginCloudGuestTrace(trace_counter);
  CloudGuestStateSnapshot before{};
  std::array<uint32_t, kCloudClockGlobals.size()> clock{};
  if (trace) {
    before = CaptureCloudGuestState(base);
    for (uint32_t index = 0; index < clock.size(); ++index) {
      clock[index] = LoadU32(base, kCloudClockGlobals[index]);
    }
  }
  __imp__sub_82521D10(ctx, base);
  if (trace) {
    const CloudGuestStateSnapshot after = CaptureCloudGuestState(base);
    REXLOG_WARN(
        "gta4-native-cloud: point=guest-phase seq={} "
        "clock={:08X},{:08X},{:08X},{:08X},{:08X},{:08X} "
        "before=[{}] after=[{}]",
        trace, clock[0], clock[1], clock[2], clock[3], clock[4], clock[5],
        FormatCloudGuestState(before), FormatCloudGuestState(after));
  }
}

extern "C" void sub_8266F7D8(PPCContext& ctx, uint8_t* base) {
  static std::atomic<uint32_t> trace_counter{0};
  const uint32_t trace = BeginCloudGuestTrace(trace_counter);
  const float time_of_day = float(ctx.f1.f64);
  const uint32_t argument_4 = ctx.r4.u32;
  const uint32_t argument_5 = ctx.r5.u32;
  const uint32_t argument_6 = ctx.r6.u32;
  CloudGuestStateSnapshot before{};
  CloudProceduralSnapshot procedural_before{};
  if (trace) {
    before = CaptureCloudGuestState(base);
    procedural_before = CaptureCloudProceduralState(base);
  }
  __imp__sub_8266F7D8(ctx, base);
  if (trace) {
    const CloudGuestStateSnapshot after = CaptureCloudGuestState(base);
    const CloudProceduralSnapshot procedural_after = CaptureCloudProceduralState(base);
    REXLOG_WARN(
        "gta4-native-cloud: point=guest-exec seq={} tod={:.9g} args={},{},{} "
        "before=[{}] after=[{}] proc-before=[{}] proc-after=[{}]",
        trace, time_of_day, argument_4, argument_5, argument_6, FormatCloudGuestState(before),
        FormatCloudGuestState(after), FormatCloudProceduralState(procedural_before),
        FormatCloudProceduralState(procedural_after));
  }
}

extern "C" void sub_82670840(PPCContext& ctx, uint8_t* base) {
  const uint32_t sky = ctx.r3.u32;
  const uint32_t render_context = ctx.r4.u32;
  __imp__sub_82670840(ctx, base);
  if (!IsNativeMode() || !sky) return;
  CapturedSunPayload captured{};
  captured.direction_valid =
      LoadFiniteGuestFloats(base, sky + kSkySunDirectionOffset, captured.direction);
  captured.color_valid =
      LoadFiniteGuestFloats(base, sky + kSkySunColorOffset, captured.color);
  if (captured.direction_valid) {
    // Sky shader coordinates are Y-up; viewport/world coordinates are Z-up.
    captured.direction = {captured.direction[0], -captured.direction[2],
                          captured.direction[1], 0.0f};
    const float length = std::sqrt(captured.direction[0] * captured.direction[0] +
                                   captured.direction[1] * captured.direction[1] +
                                   captured.direction[2] * captured.direction[2]);
    if (length > 1e-6f) {
      g_quest_sun_height.store(captured.direction[2] / length, std::memory_order_relaxed);
      // Statistics only (shadow-stats), nothing reads it otherwise.
      if (g_quest_shadow_stats.load(std::memory_order_relaxed)) {
        for (uint32_t i = 0; i < 3; ++i)
          g_quest_shadow_sun[i].store(captured.direction[i] / length, std::memory_order_relaxed);
        g_quest_shadow_sun_valid.store(true, std::memory_order_relaxed);
      }
    }
  }
  captured.color[3] = std::bit_cast<float>(LoadU32(base, sky + 0x40));
  captured.color_valid &= std::isfinite(captured.color[3]);
  captured.sky_valid =
      LoadFiniteGuestFloats(base, sky + 0x110, captured.azimuth_color_height) &&
      LoadFiniteGuestFloats(base, sky + 0x120, captured.azimuth_east_strength) &&
      LoadFiniteGuestFloats(base, sky + 0x100, captured.sky_color_exposure);
  captured.azimuth_color_height[3] = std::bit_cast<float>(LoadU32(base, sky + 0x140));
  captured.azimuth_east_strength[3] = std::bit_cast<float>(LoadU32(base, sky + 0x144));
  captured.sky_color_exposure[3] = std::bit_cast<float>(LoadU32(base, sky + 0x30));
  captured.sky_valid &= std::isfinite(captured.azimuth_color_height[3]) &&
      std::isfinite(captured.azimuth_east_strength[3]) &&
      std::isfinite(captured.sky_color_exposure[3]);
  g_captured_sun_payload = captured;
  // Publish before deferred fog, rather than waiting until the final composite.
  if (render_context) SubmitEnvironmentalData(base, LoadU32(base, render_context + 24), 0, 0, uint32_t(ctx.lr));
}

// sub_822CC388 interpolates the base cycle; sub_822CC940 then applies the
// title's per-view far-clip modifiers. FusionFix's default baseline is 4500.
extern "C" void sub_822CC388(PPCContext& ctx, uint8_t* base) {
  const uint32_t cycle = ctx.r3.u32;
  __imp__sub_822CC388(ctx, base);
  if (IsNativeMode() && cycle && REXCVAR_GET(gta4_modern_shaders))
    StoreU32(base, cycle + 68, std::bit_cast<uint32_t>(4500.0f));
}

// setprop debug.gta4.force_hour <0..23> pins the game clock through the title's own hour/minute overrides (the script
// clock-override globals); an empty value or -1 releases them. Tests reach daylight at once.
// VR TIME CHEAT (quest/vr/gta4_vr_time_logic.h): the pinned minute override 0 made CWeather::Update (sub_8244A660,
// hooked below) step the weather every game minute (2 s real): the weather kept changing. The weather update now sees
// the real minute while this pin owns the overrides (debug.gta4.time_wfix 0 = the old cascade).
std::atomic<bool> g_quest_force_hour_owned{false};
std::atomic<bool> g_quest_time_wfix{true};
std::atomic<bool> g_quest_clock_words_busy{false};  // the override words: QuestForceHour's writes vs the weather flip
std::atomic<uint32_t> g_quest_weather_flips{0};
constexpr uint32_t kQuestHourOverride = 0x82DF3928, kQuestMinuteOverride = 0x82DF3920;
void QuestForceHour(uint8_t* base) {
#if defined(__ANDROID__)
  static std::atomic<int64_t> next{0};
  static std::atomic<int> forced{-1};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now >= next.load(std::memory_order_relaxed)) {
    next.store(now + 1000, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    forced.store(__system_property_get("debug.gta4.force_hour", text) > 0
                     ? std::atoi(text)
                     : quest_xr::menu::Setting("force_hour", -1),  // VR menu TIME OF DAY
                 std::memory_order_relaxed);
    char fix[PROP_VALUE_MAX] = {};
    g_quest_time_wfix.store(!(__system_property_get("debug.gta4.time_wfix", fix) > 0 && fix[0] == '0'),
                            std::memory_order_relaxed);
  }
  const int hour = forced.load(std::memory_order_relaxed);
  const bool owned = g_quest_force_hour_owned.load(std::memory_order_relaxed);
  if (!(hour >= 0 && hour <= 23) && !owned) return;
  // The weather update (any thread) flips the minute override for its own call: never write in between (a skipped
  // write is redone at the next call; the words already hold the pin).
  if (g_quest_clock_words_busy.exchange(true, std::memory_order_acquire)) return;
  if (hour >= 0 && hour <= 23) {
    StoreU32(base, kQuestHourOverride, uint32_t(hour));
    StoreU32(base, kQuestMinuteOverride, 0);
    g_quest_force_hour_owned.store(true, std::memory_order_relaxed);
  } else {
    StoreU32(base, kQuestHourOverride, 0xFFFFFFFFu);
    StoreU32(base, kQuestMinuteOverride, 0xFFFFFFFFu);
    g_quest_force_hour_owned.store(false, std::memory_order_relaxed);
  }
  g_quest_clock_words_busy.store(false, std::memory_order_release);
#else
  (void)base;
#endif
}

// VR TIME CHEAT: CWeather::Update (sub_8244A660: interp = (second / 60 + minute) / 60 with minute = the minute
// override when set; interp falling back = one weather step). While our force_hour pin owns the overrides it runs
// with the minute override -1 (= the real minute: the game's hourly weather schedule), restored right after.
extern "C" void sub_8244A660(PPCContext& ctx, uint8_t* base) {
  if (!g_quest_force_hour_owned.load(std::memory_order_relaxed) || !g_quest_time_wfix.load(std::memory_order_relaxed)) {
    __imp__sub_8244A660(ctx, base);
    return;
  }
  while (g_quest_clock_words_busy.exchange(true, std::memory_order_acquire)) std::this_thread::yield();
  const uint32_t saved = LoadU32(base, kQuestMinuteOverride);
  StoreU32(base, kQuestMinuteOverride, uint32_t(gta4_vr_time::MinuteOverrideForWeather(int32_t(saved), true, true)));
  g_quest_weather_flips.fetch_add(1, std::memory_order_relaxed);
  __imp__sub_8244A660(ctx, base);
  StoreU32(base, kQuestMinuteOverride, saved);
  g_quest_clock_words_busy.store(false, std::memory_order_release);
}
// For the GTA4Time diagnostics (quest/vr/gta4_vr_cheats.cpp): weather updates run with the real minute so far, and
// whether the force_hour pin owns the overrides / the fix is on.
uint32_t QuestWeatherFixFlips() { return g_quest_weather_flips.load(std::memory_order_relaxed); }
bool QuestForceHourOwned() { return g_quest_force_hour_owned.load(std::memory_order_relaxed); }
bool QuestTimeWeatherFixOn() { return g_quest_time_wfix.load(std::memory_order_relaxed); }

// setprop debug.gta4.dump_image 1 writes the guest image 0x82000000..0x84000000
// once to <files>/guest_image.bin.
void QuestDumpImage(uint8_t* base) {
#if defined(__ANDROID__)
  static std::atomic<int64_t> next{0};
  static bool done = false;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (done || now < next.load(std::memory_order_relaxed)) return;
  next.store(now + 2000, std::memory_order_relaxed);
  char text[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.dump_image", text) <= 0 || text[0] != '1') return;
  done = true;
  if (FILE* f = std::fopen("/sdcard/Android/data/io.github.gta4.quest/files/guest_image.bin", "wb")) {
    std::fwrite(base + 0x82000000u, 1, 0x02000000u, f);
    std::fclose(f);
  }
#else
  (void)base;
#endif
}

extern "C" void sub_822CC940(PPCContext& ctx, uint8_t* base) {
  QuestForceHour(base);
  QuestDumpImage(base);
  if (!IsNativeMode()) { __imp__sub_822CC940(ctx, base); return; }
  FusionCycleCapture capture;
  capture.destination = ctx.r5.u32;
  const int32_t hour_override = int32_t(LoadU32(base, 0x82DF3928));
  const int32_t minute_override = int32_t(LoadU32(base, 0x82DF3920));
  const float hour = float(hour_override == -1 ? LoadU32(base, 0x82DF3924) : hour_override);
  const float minute = float(minute_override == -1 ? LoadU32(base, 0x82DF391C) : minute_override);
  const float second = float(LoadU32(base, 0x82DF3918));
  capture.valid = SampleFusionTimecycle(hour + minute / 60.0f + second / 3600.0f,
      LoadU32(base, 0x82FEFD6C), LoadU32(base, 0x82FEFD68),
      std::bit_cast<float>(LoadU32(base, 0x82FEFD58)), capture.values);
  auto* previous = g_fusion_cycle_capture;
  g_fusion_cycle_capture = &capture;
  __imp__sub_822CC940(ctx, base);
  g_fusion_cycle_capture = previous;
  if (capture.destination >= kCloudDoubleBufferBase) {
    const uint32_t relative = capture.destination - kCloudDoubleBufferBase;
    const uint32_t index = relative / kCloudDoubleBufferStride;
    if (relative % kCloudDoubleBufferStride == 0 && index < g_fusion_cycles.size()) {
      std::lock_guard lock(g_fusion_cycle_mutex);
      g_fusion_cycles[index] = {capture.values, capture.valid};
    }
  }
}

extern "C" void sub_822C7A08(PPCContext& ctx, uint8_t* base) {
  if (g_fusion_cycle_capture && g_fusion_cycle_capture->valid)
    g_fusion_cycle_capture->temporary_modifiers[ctx.r3.u32] = g_fusion_cycle_capture->values;
  __imp__sub_822C7A08(ctx, base);
}

extern "C" void sub_822C7C00(PPCContext& ctx, uint8_t* base) {
  if (g_fusion_cycle_capture && g_fusion_cycle_capture->valid) {
    const auto* modifier = CapturedFusionModifier(base, ctx.r4.u32);
    auto it = g_fusion_cycle_capture->temporary_modifiers.find(ctx.r3.u32);
    if (modifier && it != g_fusion_cycle_capture->temporary_modifiers.end())
      ApplyFusionModifier(it->second, *modifier, float(ctx.f1.f64));
  }
  __imp__sub_822C7C00(ctx, base);
}

extern "C" void sub_822C89D0(PPCContext& ctx, uint8_t* base) {
  if (g_fusion_cycle_capture && g_fusion_cycle_capture->valid &&
      ctx.r3.u32 == g_fusion_cycle_capture->destination) {
    if (const auto* modifier = CapturedFusionModifier(base, ctx.r4.u32))
      ApplyFusionModifier(g_fusion_cycle_capture->values, *modifier, float(ctx.f1.f64));
  }
  __imp__sub_822C89D0(ctx, base);
}

extern "C" void sub_821F1670(PPCContext& ctx, uint8_t* base) {
  const uint32_t rectangle = ctx.r3.u32;
  if (!IsNativeMode() || !REXCVAR_GET(gta4_native_pixel_snap_fonts) || !rectangle) {
    __imp__sub_821F1670(ctx, base);
    return;
  }

  uint32_t width = LoadU32(base, kPrimaryVideoWidthGlobal);
  uint32_t height = LoadU32(base, kPrimaryVideoHeightGlobal);
  if (!width || !height) {
    width = LoadU32(base, kSecondaryVideoWidthGlobal);
    height = LoadU32(base, kSecondaryVideoHeightGlobal);
  }
  if (!width || !height) {
    __imp__sub_821F1670(ctx, base);
    return;
  }

  constexpr std::array<uint32_t, 4> kCoordinateOffsets = {0, 4, 8, 12};
  std::array<uint32_t, 4> original{};
  std::array<uint32_t, 4> snapped{};
  for (size_t index = 0; index < kCoordinateOffsets.size(); ++index) {
    const uint32_t offset = kCoordinateOffsets[index];
    original[index] = LoadU32(base, rectangle + offset);
    const uint32_t extent = (index & 1) == 0 ? width : height;
    StoreF32(base, rectangle + offset,
             SnapFontCoordinate(std::bit_cast<float>(original[index]), extent));
    snapped[index] = LoadU32(base, rectangle + offset);
  }

  __imp__sub_821F1670(ctx, base);

  if (QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) &&
      g_vector_font_rectangle_trace_count.load(std::memory_order_relaxed) < 32 &&
      REXCVAR_QUERY(bool, gta4_trace_vector_fonts)) {
    const uint64_t trace = ++g_vector_font_rectangle_trace_count;
    if (trace <= 32) {
      REXLOG_INFO(
          "gta4-native-font-debug: rectangle #{} object={:08X} lr={:08X} extent={}x{} "
          "input={:08X},{:08X},{:08X},{:08X} snapped={:08X},{:08X},{:08X},{:08X} "
          "retail-output={:08X},{:08X},{:08X},{:08X}",
          trace, rectangle, uint32_t(ctx.lr), width, height, original[0], original[1], original[2],
          original[3], snapped[0], snapped[1], snapped[2], snapped[3], LoadU32(base, rectangle),
          LoadU32(base, rectangle + 4), LoadU32(base, rectangle + 8),
          LoadU32(base, rectangle + 12));
    }
  }

  for (size_t index = 0; index < kCoordinateOffsets.size(); ++index) {
    StoreU32(base, rectangle + kCoordinateOffsets[index], original[index]);
  }
}

extern "C" void sub_82270A08(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode() || ctx.r3.u32 != kOriginalShadowMapBaseSize) {
    __imp__sub_82270A08(ctx, base);
    return;
  }

  const uint32_t configured_base_size = REXCVAR_GET(gta4_shadow_map_base_size);
  uint32_t effective_base_size = configured_base_size;
  DeviceCapabilitiesResult capabilities{};
  if (QueryNativeDeviceCapabilities(capabilities)) {
    const uint32_t maximum_base_size =
        capabilities.max_image_dimension_2d / kPointShadowCacheBaseMultiplier;
    effective_base_size = std::min(effective_base_size, maximum_base_size);
    effective_base_size = std::max(effective_base_size, kOriginalShadowMapBaseSize);
  } else {
    effective_base_size = kOriginalShadowMapBaseSize;
    REXLOG_WARN(
        "gta4-native-quality: unable to query Vulkan image limits; using stock shadow base {}",
        effective_base_size);
  }
  ctx.r3.u32 = effective_base_size;

  static std::atomic<uint64_t> override_count{0};
  const uint64_t override = NextNativeHookDiagnosticCall(override_count);
  if (ShouldLogNativeHookCall(override)) {
    REXLOG_INFO(
        "gta4-native-quality: shadow map base #{} stock={} configured={} effective={} "
        "maxImageDimension2D={}",
        override, kOriginalShadowMapBaseSize, configured_base_size, effective_base_size,
        capabilities.max_image_dimension_2d);
  }

  __imp__sub_82270A08(ctx, base);
  ApplyShadowDistanceScale(base);
}

#if defined(__ANDROID__)
#include <android/log.h>
#endif
// Diagnostic statistics (all off by default, measurement only; they never change
// what the game draws).
// - gta4_quest_phase_stats: captured draws/clears/resolves per retail render
//   phase per frame, counted where the title submits them (gpu_pass::Submit,
//   cached-list replays included; the right eye's tape replay is not counted).
// - gta4_quest_size_stats: projected-diameter histogram of the entities the
//   visibility test sub_821D6DD0 accepts (phases 31/17/19, other perspective
//   phases pooled), by entity type; and the LOD level sub_824F34F0 draws
//   (selected by sub_824F3418), per retail phase of the executing draw list
//   (fallback: the last visibility phase on the thread). It makes a guest
//   vcall and context copies per accepted entity: no fps/CPU readings with it.
REXCVAR_DEFINE_BOOL(gta4_quest_phase_stats, false, "GTA IV/Diagnostics",
                    "Log captured draws/clears/resolves per retail render phase per frame "
                    "(every ~5 s, logcat phase-stats:)");
REXCVAR_DEFINE_BOOL(gta4_quest_size_stats, false, "GTA IV/Diagnostics",
                    "Log a projected-size histogram of visible entities per phase and type and the "
                    "selected drawable LOD per phase (every ~5 s, logcat size-stats:/lod-stats:)");
// - gta4_quest_shadow_stats (plan: "what else is needed", game_side#4 and #8):
//   (1) how many sun-shadow casters (phase 21) the title accepts that a
//   conservative test against the phase-31 (VR union) frustum, swept along the
//   sun direction, would cull ("shadow-stats:"); (2) the viewport/scissor tiles
//   of the sun shadow-map draws, counted on the recorder ("shadow-tiles:",
//   graphics_system.cpp); (3) the render targets radar (phase 2) draws write
//   ("radar-stats:"). Counts only: no visibility result, command or target is
//   changed. Like size_stats it makes guest vcalls per accepted entity, so no
//   fps/CPU readings with it on.
REXCVAR_DEFINE_BOOL(gta4_quest_shadow_stats, false, "GTA IV/Diagnostics",
                    "Log shadow-caster would-cull counts (union eye frustum swept along the sun), "
                    "shadow-map tiles and radar targets (every ~5 s, logcat shadow-stats:/"
                    "shadow-tiles:/radar-stats:); measurement only")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
#if defined(__ANDROID__)
#define GTA4_QUEST_STATS_LOG(text) \
  __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "%s", (text).c_str())
#else
#define GTA4_QUEST_STATS_LOG(text) REXLOG_WARN("{}", text)
#endif

std::atomic<bool> g_quest_size_stats{false};
// Size histogram: [phase group][entity type (entity+40 bits 22..25)][bucket].
// Phase groups: 0 = 31 scene-to-gbuffer, 1 = 17 water reflection,
// 2 = 19 environment reflection, 3 = any other perspective phase.
constexpr uint32_t kQuestSizePhaseGroups = 4, kQuestSizeTypes = 16, kQuestSizeBuckets = 6;
constexpr const char* kQuestSizePhaseNames[kQuestSizePhaseGroups] = {"31", "17", "19", "other"};
std::array<std::array<std::array<std::atomic<uint32_t>, kQuestSizeBuckets>, kQuestSizeTypes>,
           kQuestSizePhaseGroups>
    g_quest_size_counts{};
std::array<std::atomic<uint32_t>, kQuestSizePhaseGroups> g_quest_size_focal_bits{};
std::atomic<uint32_t> g_quest_size_failures{0};
// LOD selection: [attribution][retail phase slot][column]. Columns: 0..2 =
// level the caller sub_824F34F0 draws (*r5 of sub_824F3418, the distance
// selection, after the caller's debug forced level 0x83016A24), 3 = other,
// 4 = fade level *r6 set (pairs with the *r7 blend), 5 = debug forced level
// changed the selection, 6 = drawn slot null (nothing drawn), 7 = null LOD1
// (+0x44), 8 = null LOD2 (+0x48).
// Attribution 0 = phase of the draw list executing on this thread (ScopedExecutedList);
// 1 = fallback when no list executes here: the phase of the last visibility
// test (sub_821D6DD0) on this thread, logged as "v<id>" (build-side guess);
// both unknown land in slot p?.
constexpr uint32_t kQuestLodColumns = 9;
constexpr uint32_t kQuestLodForcedLevelGlobal = 0x83016A24;
std::array<std::array<std::array<std::atomic<uint32_t>, kQuestLodColumns>,
                      gta4::gpu_pass::kQuestPhaseSlots>,
           2>
    g_quest_lod_counts{};
// Retail phase id of this thread's last visibility test (only while size_stats is on).
thread_local uint32_t t_quest_visibility_phase = UINT32_MAX;

uint32_t QuestSizePhaseGroup(uint32_t phase_id) {
  switch (phase_id) {
    case 31: return 0;
    case 17: return 1;
    case 19: return 2;
    default: return 3;
  }
}

// Projected diameter, in pixels at the centre of the phase's own viewport:
// 2 * r * focal / d, focal = |projection[1][1]| * height / 2 of grcViewport
// (phase+176: projection +0x1C0, size +688/+692, camera position +0x70).
// For the VR scene camera that viewport is the shared union frustum of both
// eyes at the eye render size, so focal is its centre density (~px/rad);
// off-centre pixels are denser under the perspective projection, so this
// slightly underestimates sizes near the edges. d is the distance from the
// camera position to the bound-sphere centre; inside the sphere = largest bucket.
// Restores the caller's context after a statistics-only guest call. The FPSCR
// field caches the host flush-to-zero state; the guest call may have changed the
// host FPCR, so the host is set back to the cached value too (otherwise the
// caller's next disableFlushMode() would be skipped).
void QuestRestoreContext(PPCContext& ctx, const PPCContext& saved) {
  ctx = saved;
  ctx.fpscr.setcsr(ctx.fpscr.csr);
}

// Retail phase id of a CRenderPhase (vcall slot 9, +36), cached per thread for
// the last phase object (phase objects live for the whole session; a reused
// address with another id would only misattribute statistics).
uint32_t QuestRenderPhaseId(PPCContext& ctx, uint8_t* base, uint32_t phase) {
  thread_local uint32_t cached_phase = 0, cached_id = UINT32_MAX;
  if (phase == cached_phase) return cached_id;
  // One scan interleaves several phases (21 and 31 at least), so keep a few
  // more objects than the last one.
  thread_local std::array<std::pair<uint32_t, uint32_t>, 4> recent{};
  thread_local uint32_t recent_next = 0;
  for (const auto& [recent_phase, recent_id] : recent) {
    if (recent_phase && recent_phase == phase) {
      cached_phase = phase;
      cached_id = recent_id;
      return recent_id;
    }
  }
  const uint32_t phase_vtable = phase ? LoadU32(base, phase) : 0;
  const uint32_t getter = phase_vtable ? LoadU32(base, phase_vtable + 36) : 0;
  uint32_t id = UINT32_MAX;
  if (getter) {
    const PPCContext saved = ctx;
    ctx.r3.u64 = phase;
    REX_CALL_INDIRECT_FUNC(getter);
    id = ctx.r3.u32;
    QuestRestoreContext(ctx, saved);
  }
  cached_phase = phase;
  cached_id = id;
  recent[recent_next++ & 3] = {phase, id};
  return id;
}

void QuestCountAcceptedEntity(PPCContext& ctx, uint8_t* base, uint32_t entity, uint32_t phase,
                              uint32_t phase_id) {
  if (!entity || !phase || LoadU32(base, phase + 60) == 1) return;  // ortho (shadow) path
  const uint32_t entity_vtable = LoadU32(base, entity);
  const uint32_t sphere_getter = entity_vtable ? LoadU32(base, entity_vtable + 88) : 0;
  if (phase_id == UINT32_MAX || !sphere_getter) {
    g_quest_size_failures.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const PPCContext saved = ctx;
  // vcall +88 writes the bound-sphere centre to r4 and returns the radius in f1.
  // Scratch frame below the caller's stack pointer, 16-byte aligned.
  const uint32_t frame = (saved.r1.u32 - 256) & ~15u;
  const uint32_t centre = frame + 160;
  StoreU32(base, frame, saved.r1.u32);  // back chain
  ctx.r1.u64 = frame;
  ctx.r3.u64 = entity;
  ctx.r4.u64 = centre;
  REX_CALL_INDIRECT_FUNC(sphere_getter);
  const double radius = ctx.f1.f64;
  QuestRestoreContext(ctx, saved);
  const uint32_t viewport = phase + 176;
  const auto load_float = [base](uint32_t address) {
    return double(std::bit_cast<float>(LoadU32(base, address)));
  };
  const double dx = load_float(centre) - load_float(viewport + 0x70);
  const double dy = load_float(centre + 4) - load_float(viewport + 0x74);
  const double dz = load_float(centre + 8) - load_float(viewport + 0x78);
  const double height = double(LoadU32(base, viewport + 692));
  const double focal = std::abs(load_float(viewport + 0x1C0 + 20)) * height * 0.5;
  const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
  if (!std::isfinite(radius) || !std::isfinite(distance) || !std::isfinite(focal) || focal <= 0 ||
      radius < 0) {
    g_quest_size_failures.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const double pixels = distance > radius ? 2.0 * radius * focal / distance : 1e9;
  const uint32_t bucket = pixels < 2    ? 0
                          : pixels < 4  ? 1
                          : pixels < 8  ? 2
                          : pixels < 16 ? 3
                          : pixels < 32 ? 4
                                        : 5;
  const uint32_t group = QuestSizePhaseGroup(phase_id);
  const uint32_t type = (LoadU32(base, entity + 40) >> 22) & 0xF;
  g_quest_size_counts[group][type][bucket].fetch_add(1, std::memory_order_relaxed);
  g_quest_size_focal_bits[group].store(std::bit_cast<uint32_t>(float(focal)),
                                       std::memory_order_relaxed);
}

// ---- gta4_quest_shadow_stats (measurement only) ----
// (1) Sun-shadow casters (phase 21, the ortho branch of sub_821D6DD0) the title
// accepts, tested against the phase-31 frustum swept along the sun direction.
//
// Plane layout, read from the PPC of sub_828BD310 (IsSphereVisible,
// gta4_recomp.70.cpp): grcViewport +864..+991 holds 8 planes as two SoA groups
// of 4. Group g starts at +864 + 64*g: nx[4] at +0, ny[4] +16, nz[4] +32,
// d[4] +48 (big-endian floats, lane i at +4*i of every row). A sphere (c, r) is
// visible iff n.c + d + r >= 0 for all 8 planes, so inside is positive and the
// normals are meant to be unit length (r is added unscaled). The self-checks
// count non-unit normals per plane index (a padding lane would show up as one
// index non-unit every frame, a bad layout as all of them) and a camera
// position outside a plane (|near| allowed only on the plane facing forward).
//
// Assumptions (each one keeps the test conservative or is checked):
// - The phase-31 viewport (phase+176) is the frustum the title culls the main
//   view with (the shared VR union frustum of both eyes, eye windows included),
//   so nothing outside it is drawn in either eye. "p31-check" (phase-31
//   entities the title accepts must lie inside these planes) is close to
//   circular: the title culls phase 31 with these same planes, so it validates
//   only the layout and sign convention we read, NOT that the planes are the
//   union of both eyes. That rests on both eyes drawing the same phase-31
//   entity list (both eyes render correctly today). "p31-objects" / "switches"
//   count the distinct phase-31 objects per window: anything but 1 / 0 means
//   several phase-31 views (e.g. one per eye) and would-cull would be measured
//   against whichever was seen last, i.e. overstated.
// - OPEN for a real cull: receivers outside the phase-31 frustum. The water
//   reflection (17), environment reflection (19) or any mirror/secondary view
//   that samples the sun shadow map has receivers outside it; a would-cull
//   caster could still shadow reflected geometry. Check whether phases 17/19
//   bind the shadow map before turning this measurement into a cull.
// - The planes are read live when a phase-21 caster is tested, i.e. the newest
//   phase-31 camera (this frame's if the phase-31 viewport is updated before
//   the scan, else the previous one): covered by the head-motion margin.
// - Light direction L (travel direction, sun to ground) from two sources,
//   counted separately: the sky's sun direction (sky state +0x90, Y-up turned
//   Z-up as in sub_82670840, negated) and the view axis of the phase-21 ortho
//   camera (-(grcViewport +0x60), the camera's back row). "sun-dot" logs how
//   well they agree; a mismatch means one of them is not the light direction.
// - Receivers: shadows are only sampled within the shadow range R of the camera
//   (largest context range at 0x82C595C0 + ctx*0x100 + 0x14); 4R is taken as a
//   generous radial bound (R may be a view depth; cascades are fitted boxes).
//   A receiver within 4R of the camera can be reached by the swept sphere only
//   at t <= |c - cam| + 4R + r (Tmax), and only if the swept segment passes
//   within 4R + r of the camera ("range" cull).
// - Margins: r + 2 m (filter kernel / cascade blend band of the far cascade,
//   the 0.25 m keep threshold, a frame of head translation, eye offsets) plus 2
//   degrees times the end point's distance from the camera (head rotation since
//   the planes were built, the 1-degree keep threshold). The reuse thresholds
//   are cvars, so the margins scale with them: max(2 m,
//   gta4_quest_shadow_move_m + 2 m) and max(2 deg, 2 x
//   gta4_quest_shadow_turn_deg), refreshed every log window and printed.
//   gta4_quest_shadow_max_ms (age limit) is printed only: a long age limit
//   while the head moves is bounded by the move/turn thresholds.
//   n.p + d + margin(p) is convex along the segment, so testing both end
//   points covers all of it.
// Draw weight: the draws a culled entity would emit are not known at the
// visibility test (its drawables are walked later), so the counts are split
// by entity type instead (type = entity+40 bits 22..25, as in size-stats).
void QuestLogLong(const char* prefix, const std::string& body);  // below

constexpr uint32_t kQuestViewportPlanes = 864;
constexpr uint32_t kQuestViewportPlaneCount = 8;
// Floors of the margins; the live values (scaled from the reuse cvars) are
// g_quest_shadow_margin_m / _rad below.
constexpr double kQuestShadowMarginM = 2.0;
constexpr double kQuestShadowMarginRad = 2.0 * 3.14159265358979 / 180.0;
constexpr double kQuestShadowRangeFactor = 4.0;
constexpr double kQuestShadowUnknownRange = 1000.0;
// The title's own caster plane sets tested by sub_82271E48 / sub_82271EC8
// (counts at these globals; planes at 0x82C5D480 / 0x82C5D500), logged for context.
constexpr uint32_t kQuestGameCasterPlaneCountA = 0x82C58D68;
constexpr uint32_t kQuestGameCasterPlaneCountB = 0x82C58D70;
constexpr uint32_t kQuestShadowStateMatrixOffset = 128;

struct QuestUnionFrustum {
  std::array<std::array<double, 4>, kQuestViewportPlaneCount> plane{};
  std::array<double, 3> camera{};
  std::array<double, 3> back{};  // camera matrix back row (+0x60); forward = -back
  double near_plane = 0, far_plane = 0;  // +704 / +708 (unverified, logged)
};

enum QuestShadowCounter : uint32_t {
  kQuestShadowAccepted,       // phase-21 casters accepted by the title and measured
  kQuestShadowCullSky,        // would cull (planes or range), L from the sky
  kQuestShadowCullSkyPlanes,  //   of these: some union plane rejects the swept capsule
  kQuestShadowCullSkyRange,   //   of these: the capsule stays beyond 4R + r of the camera
  kQuestShadowTestedCam,      // casters tested with L from the phase-21 camera
  kQuestShadowCullCam,        // would cull, L from the phase-21 camera
  kQuestShadowCullBoth,       // both sources would cull
  kQuestShadowNoSphere,       // no bound-sphere getter / non-finite sphere
  kQuestShadowNoFrustum,      // no phase-31 object seen yet / non-finite planes
  kQuestShadowNoSun,          // no sky sun direction published yet
  kQuestShadowOtherOrtho,     // accepted on the ortho branch of a phase other than 21
  kQuestShadowP31Checked,     // self-check: phase-31 entities the title accepted
  kQuestShadowP31Outside,     //   of these: outside our planes by more than r + 1 cm
  kQuestShadowCounters,
};
std::array<std::atomic<uint32_t>, kQuestShadowCounters> g_quest_shadow_counts{};
// [entity type][0 accepted, 1 would cull with the sky direction]
std::array<std::array<std::atomic<uint32_t>, 2>, kQuestSizeTypes> g_quest_shadow_type_counts{};
std::atomic<uint32_t> g_quest_shadow_p31_phase{0}, g_quest_shadow_p21_phase{0};
std::atomic<float> g_quest_shadow_range{float(kQuestShadowUnknownRange)};
std::atomic<float> g_quest_shadow_margin_m{float(kQuestShadowMarginM)};
std::atomic<float> g_quest_shadow_margin_rad{float(kQuestShadowMarginRad)};
// Distinct phase-31 objects seen this window and how often the cached one
// changed (expected 1 / 0; see p31-check above).
constexpr uint32_t kQuestShadowP31Slots = 4;
std::array<std::atomic<uint32_t>, kQuestShadowP31Slots> g_quest_shadow_p31_seen{};
std::atomic<uint32_t> g_quest_shadow_p31_switches{0}, g_quest_shadow_p31_overflow{0};

void QuestShadowNoteP31(uint32_t phase) {
  for (auto& slot : g_quest_shadow_p31_seen) {
    uint32_t expected = 0;
    if (slot.load(std::memory_order_relaxed) == phase ||
        slot.compare_exchange_strong(expected, phase, std::memory_order_relaxed) ||
        expected == phase)
      return;
  }
  g_quest_shadow_p31_overflow.fetch_add(1, std::memory_order_relaxed);
}

double QuestLoadF32(uint8_t* base, uint32_t address) {
  return double(std::bit_cast<float>(LoadU32(base, address)));
}

bool QuestLoadUnionFrustum(uint8_t* base, uint32_t phase, QuestUnionFrustum& out) {
  if (!phase) return false;
  const uint32_t viewport = phase + 176;
  for (uint32_t k = 0; k < kQuestViewportPlaneCount; ++k) {
    const uint32_t lane = viewport + kQuestViewportPlanes + 64 * (k / 4) + 4 * (k % 4);
    for (uint32_t component = 0; component < 4; ++component) {
      out.plane[k][component] = QuestLoadF32(base, lane + 16 * component);
      if (!std::isfinite(out.plane[k][component])) return false;
    }
  }
  for (uint32_t i = 0; i < 3; ++i) {
    out.camera[i] = QuestLoadF32(base, viewport + 0x70 + 4 * i);
    out.back[i] = QuestLoadF32(base, viewport + 0x60 + 4 * i);
  }
  out.near_plane = QuestLoadF32(base, viewport + 704);
  out.far_plane = QuestLoadF32(base, viewport + 708);
  return std::isfinite(out.camera[0]) && std::isfinite(out.camera[1]) &&
         std::isfinite(out.camera[2]);
}

// Bound sphere (centre xyz, radius) through vcall +88, as QuestCountAcceptedEntity
// does; the caller's context is restored.
bool QuestEntityBoundSphere(PPCContext& ctx, uint8_t* base, uint32_t entity,
                            std::array<double, 4>& sphere) {
  const uint32_t entity_vtable = entity ? LoadU32(base, entity) : 0;
  const uint32_t getter = entity_vtable ? LoadU32(base, entity_vtable + 88) : 0;
  if (!getter) return false;
  const PPCContext saved = ctx;
  const uint32_t frame = (saved.r1.u32 - 256) & ~15u;
  const uint32_t centre = frame + 160;
  StoreU32(base, frame, saved.r1.u32);  // back chain
  ctx.r1.u64 = frame;
  ctx.r3.u64 = entity;
  ctx.r4.u64 = centre;
  REX_CALL_INDIRECT_FUNC(getter);
  sphere[3] = ctx.f1.f64;
  QuestRestoreContext(ctx, saved);
  for (uint32_t i = 0; i < 3; ++i) sphere[i] = QuestLoadF32(base, centre + 4 * i);
  return std::isfinite(sphere[0]) && std::isfinite(sphere[1]) && std::isfinite(sphere[2]) &&
         std::isfinite(sphere[3]) && sphere[3] >= 0;
}

bool QuestNormalize(std::array<double, 3>& v) {
  const double length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (!std::isfinite(length) || length < 1e-3) return false;
  for (double& value : v) value /= length;
  return true;
}

// Bit 0: a union plane rejects the swept capsule; bit 1: range cull.
uint32_t QuestSweptCasterOutside(const QuestUnionFrustum& frustum, const std::array<double, 4>& sphere,
                                 const std::array<double, 3>& light, double range) {
  const double r = sphere[3];
  const auto distance = [&](const std::array<double, 3>& p) {
    const double dx = p[0] - frustum.camera[0], dy = p[1] - frustum.camera[1],
                 dz = p[2] - frustum.camera[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
  };
  const std::array<double, 3> c{sphere[0], sphere[1], sphere[2]};
  const double dc = distance(c);
  const double reach = kQuestShadowRangeFactor * range;
  const double tmax = dc + reach + r;
  const std::array<double, 3> e{c[0] + tmax * light[0], c[1] + tmax * light[1],
                                c[2] + tmax * light[2]};
  const double de = distance(e);
  const double margin_m = g_quest_shadow_margin_m.load(std::memory_order_relaxed);
  const double margin_rad = g_quest_shadow_margin_rad.load(std::memory_order_relaxed);
  const double margin_c = r + margin_m + margin_rad * dc;
  const double margin_e = r + margin_m + margin_rad * de;
  uint32_t outside = 0;
  for (const auto& p : frustum.plane) {
    const double sc = p[0] * c[0] + p[1] * c[1] + p[2] * c[2] + p[3];
    const double se = p[0] * e[0] + p[1] * e[1] + p[2] * e[2] + p[3];
    if (sc < -margin_c && se < -margin_e) {
      outside |= 1;
      break;
    }
  }
  const double t = std::clamp((frustum.camera[0] - c[0]) * light[0] +
                                  (frustum.camera[1] - c[1]) * light[1] +
                                  (frustum.camera[2] - c[2]) * light[2],
                              0.0, tmax);
  const std::array<double, 3> q{c[0] + t * light[0], c[1] + t * light[1], c[2] + t * light[2]};
  if (distance(q) > reach + r + margin_m) outside |= 2;
  return outside;
}

// Light travel direction from the phase-21 ortho camera: minus its back row.
bool QuestShadowCameraLight(uint8_t* base, uint32_t phase, std::array<double, 3>& light) {
  if (!phase) return false;
  for (uint32_t i = 0; i < 3; ++i) light[i] = -QuestLoadF32(base, phase + 176 + 0x60 + 4 * i);
  return QuestNormalize(light);
}

bool QuestShadowSkyLight(std::array<double, 3>& light) {
  if (!g_quest_shadow_sun_valid.load(std::memory_order_relaxed)) return false;
  for (uint32_t i = 0; i < 3; ++i)
    light[i] = -double(g_quest_shadow_sun[i].load(std::memory_order_relaxed));
  return QuestNormalize(light);
}

void QuestCountShadowCaster(PPCContext& ctx, uint8_t* base, uint32_t entity, uint32_t phase) {
  auto& n = g_quest_shadow_counts;
  std::array<double, 4> sphere{};
  if (!QuestEntityBoundSphere(ctx, base, entity, sphere)) {
    n[kQuestShadowNoSphere].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  QuestUnionFrustum frustum;
  if (!QuestLoadUnionFrustum(base, g_quest_shadow_p31_phase.load(std::memory_order_relaxed),
                             frustum)) {
    n[kQuestShadowNoFrustum].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t type = (LoadU32(base, entity + 40) >> 22) & 0xF;
  n[kQuestShadowAccepted].fetch_add(1, std::memory_order_relaxed);
  g_quest_shadow_type_counts[type][0].fetch_add(1, std::memory_order_relaxed);
  const double range = g_quest_shadow_range.load(std::memory_order_relaxed);
  std::array<double, 3> light{};
  uint32_t sky_outside = 0, camera_outside = 0;
  if (QuestShadowSkyLight(light)) {
    sky_outside = QuestSweptCasterOutside(frustum, sphere, light, range);
    if (sky_outside) {
      n[kQuestShadowCullSky].fetch_add(1, std::memory_order_relaxed);
      g_quest_shadow_type_counts[type][1].fetch_add(1, std::memory_order_relaxed);
    }
    if (sky_outside & 1) n[kQuestShadowCullSkyPlanes].fetch_add(1, std::memory_order_relaxed);
    if (sky_outside & 2) n[kQuestShadowCullSkyRange].fetch_add(1, std::memory_order_relaxed);
  } else {
    n[kQuestShadowNoSun].fetch_add(1, std::memory_order_relaxed);
  }
  if (QuestShadowCameraLight(base, phase, light)) {
    n[kQuestShadowTestedCam].fetch_add(1, std::memory_order_relaxed);
    camera_outside = QuestSweptCasterOutside(frustum, sphere, light, range);
    if (camera_outside) n[kQuestShadowCullCam].fetch_add(1, std::memory_order_relaxed);
  }
  if (sky_outside && camera_outside) n[kQuestShadowCullBoth].fetch_add(1, std::memory_order_relaxed);
}

// Self-check: a phase-31 entity the title accepted must not lie outside the
// planes this measurement uses (else they are not the planes the title culls with).
void QuestCheckMainViewEntity(PPCContext& ctx, uint8_t* base, uint32_t entity, uint32_t phase) {
  std::array<double, 4> sphere{};
  QuestUnionFrustum frustum;
  if (!QuestEntityBoundSphere(ctx, base, entity, sphere) ||
      !QuestLoadUnionFrustum(base, phase, frustum)) {
    return;
  }
  g_quest_shadow_counts[kQuestShadowP31Checked].fetch_add(1, std::memory_order_relaxed);
  for (const auto& p : frustum.plane) {
    if (p[0] * sphere[0] + p[1] * sphere[1] + p[2] * sphere[2] + p[3] < -(sphere[3] + 0.01)) {
      g_quest_shadow_counts[kQuestShadowP31Outside].fetch_add(1, std::memory_order_relaxed);
      return;
    }
  }
}

// (3) Radar (retail phase 2): the color/depth surfaces its draws write, and
// how many draws of other phases write the same color surface (0 = own target,
// otherwise shared, e.g. the HUD/back buffer). Render thread, guest device state
// at the draw call. Draws replayed from cached command lists in phase 2 carry
// no guest target and are only counted.
constexpr uint32_t kQuestRadarSlots = 6;
struct QuestRadarSlot {
  std::atomic<bool> used{false};
  std::atomic<uint32_t> color{0}, depth{0}, draws{0}, other_draws{0};
  std::atomic<uint64_t> other_phases{0};  // bit = retail phase id (63 = unknown/other)
  // Decoded at insertion while the surfaces are bound (never re-read from guest
  // memory at log time: the headers may be freed by then). width << 16 | height.
  std::atomic<uint32_t> color_size{0}, color_format{0}, depth_size{0};
};
std::array<QuestRadarSlot, kQuestRadarSlots> g_quest_radar_slots{};
std::mutex g_quest_radar_mutex;  // slot insertion only
std::atomic<uint32_t> g_quest_radar_overflow{0};

GTA4_HOOK_COLD void QuestRadarStatsDrawBody(uint8_t* base, uint32_t device);

// gta4_quest_hook_fastpath bit 2: the body's first test, inline at the draw
// hooks.
inline void QuestRadarStatsDraw(uint8_t* base, uint32_t device) {
  if (QuestHookFast(kHookFastProbes) && !g_quest_shadow_stats.load(std::memory_order_relaxed))
      [[likely]] {
    return;
  }
  QuestRadarStatsDrawBody(base, device);
}

GTA4_HOOK_COLD void QuestRadarStatsDrawBody(uint8_t* base, uint32_t device) {
  if (!g_quest_shadow_stats.load(std::memory_order_relaxed) || !device) return;
  const uint32_t phase = gta4::gpu_pass::quest_phase;
  const uint32_t color = LoadU32(base, device + kRenderTargetBase * sizeof(uint32_t));
  if (phase != 2) {
    if (!color) return;
    for (auto& slot : g_quest_radar_slots) {
      if (slot.used.load(std::memory_order_acquire) &&
          slot.color.load(std::memory_order_relaxed) == color) {
        slot.other_draws.fetch_add(1, std::memory_order_relaxed);
        slot.other_phases.fetch_or(uint64_t(1) << std::min<uint32_t>(phase, 63),
                                   std::memory_order_relaxed);
      }
    }
    return;
  }
  const uint32_t depth = LoadU32(base, device + kDepthStencilOffset);
  const auto find = [&]() -> QuestRadarSlot* {
    for (auto& slot : g_quest_radar_slots) {
      if (slot.used.load(std::memory_order_acquire) &&
          slot.color.load(std::memory_order_relaxed) == color &&
          slot.depth.load(std::memory_order_relaxed) == depth)
        return &slot;
    }
    return nullptr;
  };
  QuestRadarSlot* slot = find();
  if (!slot) {
    std::lock_guard lock(g_quest_radar_mutex);
    slot = find();
    for (auto& candidate : g_quest_radar_slots) {
      if (slot) break;
      if (candidate.used.load(std::memory_order_relaxed)) continue;
      const SurfaceDescriptor color_surface = CaptureSurfaceDescriptor(base, color);
      const SurfaceDescriptor depth_surface = CaptureSurfaceDescriptor(base, depth);
      candidate.color_size.store(color ? (color_surface.width << 16 | color_surface.height) : 0,
                                 std::memory_order_relaxed);
      candidate.color_format.store(color ? color_surface.format : 0, std::memory_order_relaxed);
      candidate.depth_size.store(depth ? (depth_surface.width << 16 | depth_surface.height) : 0,
                                 std::memory_order_relaxed);
      candidate.color.store(color, std::memory_order_relaxed);
      candidate.depth.store(depth, std::memory_order_relaxed);
      candidate.used.store(true, std::memory_order_release);
      slot = &candidate;
    }
  }
  if (slot) {
    slot->draws.fetch_add(1, std::memory_order_relaxed);
  } else {
    g_quest_radar_overflow.fetch_add(1, std::memory_order_relaxed);
  }
}

// Per present while shadow-stats is on: the shadow range for the test, the
// per-frame self-checks and context values for the log. Present (render)
// thread; the window statics are only touched under QuestStatsOnPresent's lock.
struct QuestShadowFrameStats {
  uint32_t frames = 0, frustum_frames = 0, camera_violation_frames = 0;
  std::array<uint32_t, kQuestViewportPlaneCount> non_unit_frames{};  // per plane index
  std::array<double, kQuestViewportPlaneCount> camera_margin_min{};
  uint32_t near_index = UINT32_MAX;  // plane most aligned with camera forward (last frame)
  double p31_near = 0, p31_far = 0;  // viewport +704 / +708 (last frame)
  uint32_t sun_frames = 0;
  double sun_dot_sum = 0, sun_dot_min = 2;
};
QuestShadowFrameStats g_quest_shadow_frame;
// Reuse thresholds the margins were scaled from (present thread only).
struct QuestShadowReuseCvars {
  bool adaptive = false;
  double move_m = 0, turn_deg = 0;
  uint32_t max_ms = 0;
};
QuestShadowReuseCvars g_quest_shadow_reuse;

// Present thread, while shadow-stats is on: once per window, so the registry
// lookups stay off the hot path.
void QuestShadowRefreshMargins() {
  auto& c = g_quest_shadow_reuse;
  c.adaptive = rex::cvar::Query<bool>("gta4_quest_shadow_adaptive");
  c.move_m = rex::cvar::Query<double>("gta4_quest_shadow_move_m");
  c.turn_deg = rex::cvar::Query<double>("gta4_quest_shadow_turn_deg");
  c.max_ms = rex::cvar::Query<uint32_t>("gta4_quest_shadow_max_ms");
  const double move = std::isfinite(c.move_m) ? std::max(c.move_m, 0.0) : 0.0;
  const double turn = std::isfinite(c.turn_deg) ? std::max(c.turn_deg, 0.0) : 0.0;
  g_quest_shadow_margin_m.store(float(std::max(kQuestShadowMarginM, move + 2.0)),
                                std::memory_order_relaxed);
  g_quest_shadow_margin_rad.store(
      float(std::max(kQuestShadowMarginRad, 2.0 * turn * 3.14159265358979 / 180.0)),
      std::memory_order_relaxed);
}

void QuestShadowResetP31Seen() {
  for (auto& slot : g_quest_shadow_p31_seen) slot.store(0, std::memory_order_relaxed);
  g_quest_shadow_p31_switches.store(0, std::memory_order_relaxed);
  g_quest_shadow_p31_overflow.store(0, std::memory_order_relaxed);
  // The cached object counts as seen in the new window (no switch needed).
  if (const uint32_t phase = g_quest_shadow_p31_phase.load(std::memory_order_relaxed))
    g_quest_shadow_p31_seen[0].store(phase, std::memory_order_relaxed);
}

void QuestShadowStatsReset() {
  for (auto& value : g_quest_shadow_counts) value.store(0, std::memory_order_relaxed);
  for (auto& type : g_quest_shadow_type_counts)
    for (auto& value : type) value.store(0, std::memory_order_relaxed);
  {
    // Fresh window: empty slots (insertion takes the same mutex). A draw racing
    // this on another thread can land in a cleared slot: stats only.
    std::lock_guard lock(g_quest_radar_mutex);
    for (auto& slot : g_quest_radar_slots) {
      slot.used.store(false, std::memory_order_release);
      slot.color.store(0, std::memory_order_relaxed);
      slot.depth.store(0, std::memory_order_relaxed);
      slot.draws.store(0, std::memory_order_relaxed);
      slot.other_draws.store(0, std::memory_order_relaxed);
      slot.other_phases.store(0, std::memory_order_relaxed);
    }
  }
  g_quest_radar_overflow.store(0, std::memory_order_relaxed);
  g_quest_radar_replayed.store(0, std::memory_order_relaxed);
  QuestShadowResetP31Seen();
  g_quest_shadow_frame = {};
  g_quest_shadow_frame.camera_margin_min.fill(1e30);
}

void QuestShadowStatsFrame(uint8_t* base) {
  double range = 0;
  for (uint32_t context = 0; context < kNativeShadowContextCount; ++context) {
    const double value = QuestLoadF32(base, kShadowQualityTable +
                                                context * kShadowQualityContextStride +
                                                kShadowQualityRangeOffset);
    if (std::isfinite(value)) range = std::max(range, value);
  }
  // Night (0.5 m) or unknown: no range cull from a bogus R.
  g_quest_shadow_range.store(float(range >= 1.0 ? range : kQuestShadowUnknownRange),
                             std::memory_order_relaxed);
  auto& s = g_quest_shadow_frame;
  ++s.frames;
  QuestUnionFrustum frustum;
  if (QuestLoadUnionFrustum(base, g_quest_shadow_p31_phase.load(std::memory_order_relaxed),
                            frustum)) {
    ++s.frustum_frames;
    s.p31_near = frustum.near_plane;
    s.p31_far = frustum.far_plane;
    // The near plane is the one whose (inward) normal is most aligned with the
    // camera forward axis -(viewport +0x60); only it gets the |near| allowance.
    std::array<double, 3> forward{-frustum.back[0], -frustum.back[1], -frustum.back[2]};
    uint32_t near_index = UINT32_MAX;
    if (QuestNormalize(forward)) {
      double best = -2;
      for (uint32_t k = 0; k < kQuestViewportPlaneCount; ++k) {
        const auto& p = frustum.plane[k];
        const double dot = p[0] * forward[0] + p[1] * forward[1] + p[2] * forward[2];
        if (dot > best) {
          best = dot;
          near_index = k;
        }
      }
    }
    s.near_index = near_index;
    const double near_allowance =
        std::isfinite(frustum.near_plane) ? std::abs(frustum.near_plane) : 0;
    bool violation = false;
    for (uint32_t k = 0; k < kQuestViewportPlaneCount; ++k) {
      const auto& p = frustum.plane[k];
      const double length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
      if (std::abs(length - 1.0) > 0.01) ++s.non_unit_frames[k];
      const double margin = p[0] * frustum.camera[0] + p[1] * frustum.camera[1] +
                            p[2] * frustum.camera[2] + p[3];
      s.camera_margin_min[k] = std::min(s.camera_margin_min[k], margin);
      // The near plane lies `near` in front of the camera: allow that, + 5 cm;
      // every other plane passes through (or behind) the camera: 5 cm.
      violation |= margin < -((k == near_index ? near_allowance : 0.0) + 0.05);
    }
    if (violation) ++s.camera_violation_frames;
  }
  std::array<double, 3> sky{}, camera{};
  if (QuestShadowSkyLight(sky) &&
      QuestShadowCameraLight(base, g_quest_shadow_p21_phase.load(std::memory_order_relaxed), camera)) {
    const double dot = sky[0] * camera[0] + sky[1] * camera[1] + sky[2] * camera[2];
    ++s.sun_frames;
    s.sun_dot_sum += dot;
    s.sun_dot_min = std::min(s.sun_dot_min, dot);
  }
}

void QuestShadowStatsLog(uint8_t* base, uint32_t frames) {
  const double per = 1.0 / std::max<uint32_t>(frames, 1);
  auto& n = g_quest_shadow_counts;
  const auto take = [&](QuestShadowCounter counter) { return n[counter].exchange(0); };
  const uint32_t accepted = take(kQuestShadowAccepted), cull_sky = take(kQuestShadowCullSky),
                 cull_planes = take(kQuestShadowCullSkyPlanes),
                 cull_range = take(kQuestShadowCullSkyRange), tested_cam = take(kQuestShadowTestedCam),
                 cull_cam = take(kQuestShadowCullCam), cull_both = take(kQuestShadowCullBoth),
                 no_sphere = take(kQuestShadowNoSphere), no_frustum = take(kQuestShadowNoFrustum),
                 no_sun = take(kQuestShadowNoSun), other_ortho = take(kQuestShadowOtherOrtho),
                 p31_checked = take(kQuestShadowP31Checked), p31_outside = take(kQuestShadowP31Outside);
  const auto pct = [](uint32_t part, uint32_t whole) {
    return whole ? 100.0 * double(part) / double(whole) : 0.0;
  };
  const uint32_t sky_tested = accepted - std::min(accepted, no_sun);
  const auto& reuse = g_quest_shadow_reuse;
  GTA4_QUEST_STATS_LOG(fmt::format(
      "shadow-stats: frames={} accepted={:.1f} would-cull={:.1f} ({:.1f}%) [planes {:.1f}% "
      "range {:.1f}%] cam-dir would-cull={:.1f}% both={:.1f}% (per frame; sky L, margin "
      "r+{:.2f}m+{:.2f}deg from reuse adaptive={} move={:.2f}m turn={:.2f}deg max={}ms, "
      "R={:.0f}m; draw-weighted would-cull ~ would-cull x p21 draws/frame (phase-stats) / accepted)",
      frames, accepted * per, cull_sky * per, pct(cull_sky, sky_tested), pct(cull_planes, sky_tested),
      pct(cull_range, sky_tested), pct(cull_cam, tested_cam), pct(cull_both, accepted),
      g_quest_shadow_margin_m.load(std::memory_order_relaxed),
      g_quest_shadow_margin_rad.load(std::memory_order_relaxed) * 180.0 / 3.14159265358979,
      reuse.adaptive ? 1 : 0, reuse.move_m, reuse.turn_deg, reuse.max_ms,
      g_quest_shadow_range.load(std::memory_order_relaxed)));
  std::string types;
  for (uint32_t type = 0; type < kQuestSizeTypes; ++type) {
    const uint32_t a = g_quest_shadow_type_counts[type][0].exchange(0);
    const uint32_t c = g_quest_shadow_type_counts[type][1].exchange(0);
    if (a) types += fmt::format(" t{}={:.1f}/{:.1f}", type, a * per, c * per);
  }
  if (!types.empty()) QuestLogLong("shadow-stats types (accepted/would-cull per frame):", types);
  const auto& s = g_quest_shadow_frame;
  std::string margins;
  for (double margin : s.camera_margin_min)
    margins += fmt::format("{}{:.2f}", margins.empty() ? "" : "/", margin > 1e29 ? 0.0 : margin);
  // The title's own caster planes and the shadow state matrix (+128) rows
  // against the sky L, per context (dot of the normalized row with L).
  std::string matrix;
  std::array<double, 3> sky{};
  const bool have_sky = QuestShadowSkyLight(sky);
  for (uint32_t context = 0; context < kNativeShadowContextCount && have_sky; ++context) {
    matrix += fmt::format(" c{}=", context);
    for (uint32_t row = 0; row < 4; ++row) {
      const uint32_t address = kShadowQualityTable + context * kShadowQualityContextStride +
                               kQuestShadowStateMatrixOffset + 16 * row;
      std::array<double, 3> v{QuestLoadF32(base, address), QuestLoadF32(base, address + 4),
                              QuestLoadF32(base, address + 8)};
      const double dot = QuestNormalize(v) ? v[0] * sky[0] + v[1] * sky[1] + v[2] * sky[2] : 0.0;
      matrix += fmt::format("{}{:.3f}", row ? "/" : "", dot);
    }
  }
  const uint32_t p21 = g_quest_shadow_p21_phase.load(std::memory_order_relaxed);
  std::string box = "-";
  if (p21) {
    const uint32_t viewport = p21 + 176;
    box = fmt::format("lrbt={:.0f}/{:.0f}/{:.0f}/{:.0f} near/far={:.0f}/{:.0f} persp={}",
                      QuestLoadF32(base, viewport + 736), QuestLoadF32(base, viewport + 740),
                      QuestLoadF32(base, viewport + 744), QuestLoadF32(base, viewport + 748),
                      QuestLoadF32(base, viewport + 704), QuestLoadF32(base, viewport + 708),
                      LoadU32(base, viewport + 752));
  }
  // Non-unit normals in frames per plane index (a padding lane = one index at
  // frustum-frames every window; a bad layout = all of them).
  std::string non_unit;
  for (uint32_t count : s.non_unit_frames)
    non_unit += fmt::format("{}{}", non_unit.empty() ? "" : "/", count);
  uint32_t p31_objects = 0;
  for (const auto& slot : g_quest_shadow_p31_seen)
    if (slot.load(std::memory_order_relaxed)) ++p31_objects;
  const uint32_t p31_switches = g_quest_shadow_p31_switches.load(std::memory_order_relaxed);
  const uint32_t p31_overflow = g_quest_shadow_p31_overflow.load(std::memory_order_relaxed);
  QuestShadowResetP31Seen();
  GTA4_QUEST_STATS_LOG(fmt::format(
      "shadow-stats check: p31-check={}/{} outside ({:.2f}%, layout/sign only) "
      "p31-objects={}{} switches={} cam-violation-frames={}/{} non-unit-planes(frames per idx)={} "
      "cam-margin-min={} near-idx={} p31 near/far={:.3f}/{:.1f} sun-dot(sky,p21cam) mean={:.4f} "
      "min={:.4f} n={} | p21 {} game-planes={}/{} m128-dot{} | unmeasured: no-sphere={} "
      "no-frustum={} no-sun={} other-ortho={}",
      p31_outside, p31_checked, pct(p31_outside, p31_checked), p31_objects,
      p31_overflow ? "+" : "", p31_switches, s.camera_violation_frames, s.frustum_frames, non_unit,
      margins, s.near_index == UINT32_MAX ? -1 : int32_t(s.near_index), s.p31_near, s.p31_far,
      s.sun_frames ? s.sun_dot_sum / s.sun_frames : 0.0, s.sun_frames ? s.sun_dot_min : 0.0,
      s.sun_frames, box, int32_t(LoadU32(base, kQuestGameCasterPlaneCountA)),
      int32_t(LoadU32(base, kQuestGameCasterPlaneCountB)), matrix, no_sphere, no_frustum, no_sun,
      other_ortho));
  // (3) radar
  std::string radar;
  uint32_t radar_draws = 0;
  for (auto& slot : g_quest_radar_slots) {
    if (!slot.used.load(std::memory_order_acquire)) continue;
    const uint32_t draws = slot.draws.exchange(0), other = slot.other_draws.exchange(0);
    const uint64_t phases = slot.other_phases.exchange(0);
    radar_draws += draws;
    if (!draws && !other) continue;  // stale slot (surface not used this window)
    // Size/format decoded at insertion (QuestRadarStatsDraw); guest memory is
    // not re-read here.
    const uint32_t color_size = slot.color_size.load(std::memory_order_relaxed);
    const uint32_t depth_size = slot.depth_size.load(std::memory_order_relaxed);
    std::string phase_list;
    for (uint32_t bit = 0; bit < 64; ++bit)
      if (phases & (uint64_t(1) << bit)) phase_list += fmt::format("{}{}", phase_list.empty() ? "" : ",", bit);
    radar += fmt::format(" [color={:08X} {}x{} fmt={:08X} depth={:08X} {}x{}] p2-draws={:.1f} "
                         "other-phase-draws={:.1f} phases={}",
                         slot.color.load(std::memory_order_relaxed), color_size >> 16,
                         color_size & 0xFFFF, slot.color_format.load(std::memory_order_relaxed),
                         slot.depth.load(std::memory_order_relaxed), depth_size >> 16,
                         depth_size & 0xFFFF, draws * per, other * per,
                         phase_list.empty() ? "-" : phase_list);
  }
  QuestLogLong(fmt::format("radar-stats: frames={} p2-draws={:.1f} replayed={:.1f} overflow={:.1f} "
                           "(per frame; other-phase-draws=0: own target):",
                           frames, radar_draws * per, g_quest_radar_replayed.exchange(0) * per,
                           g_quest_radar_overflow.exchange(0) * per)
                   .c_str(),
               radar.empty() ? std::string(" none") : radar);
  g_quest_shadow_frame = {};
  g_quest_shadow_frame.camera_margin_min.fill(1e30);
}

// sub_824F3418 (gta4_recomp.35.cpp): *r5 = distance-selected level 0..2,
// *r6 = fade level (0, or 1 when LOD2 is missing), *r7 = blend. Its only
// caller sub_824F34F0 draws lod[*r5] (+0x40 + 4 * level) after applying the
// debug forced level at 0x83016A24, replicated here read-only.
void QuestCountSelectedLod(uint8_t* base, uint32_t drawable, uint32_t level_out,
                           uint32_t fade_out) {
  if (!drawable || !level_out || !fade_out) return;
  const uint32_t selected = LoadU32(base, level_out);
  const uint32_t fade = LoadU32(base, fade_out);
  uint32_t level = selected;
  const int32_t forced = int32_t(LoadU32(base, kQuestLodForcedLevelGlobal));
  if (forced != 0 && (forced > int32_t(selected) || forced > int32_t(fade))) {
    level = forced == 2 && LoadU32(base, drawable + 0x48) ? 2
                                                           : (LoadU32(base, drawable + 0x44) ? 1 : 0);
  }
  uint32_t attribution = 0, phase = gta4::gpu_pass::quest_phase;
  if (phase == UINT32_MAX && t_quest_visibility_phase != UINT32_MAX) {
    attribution = 1;
    phase = t_quest_visibility_phase;
  }
  auto& row = g_quest_lod_counts[attribution][gta4::gpu_pass::QuestPhaseSlot(phase)];
  row[level < 3 ? level : 3].fetch_add(1, std::memory_order_relaxed);
  if (fade) row[4].fetch_add(1, std::memory_order_relaxed);
  if (level != selected) row[5].fetch_add(1, std::memory_order_relaxed);
  if (level < 3 && !LoadU32(base, drawable + 0x40 + 4 * level))
    row[6].fetch_add(1, std::memory_order_relaxed);
  if (!LoadU32(base, drawable + 0x44)) row[7].fetch_add(1, std::memory_order_relaxed);
  if (!LoadU32(base, drawable + 0x48)) row[8].fetch_add(1, std::memory_order_relaxed);
}

std::string QuestPhaseLabel(uint32_t slot) {
  return slot == gta4::gpu_pass::kQuestPhaseSlots - 1 ? std::string("p?")
                                                       : fmt::format("p{}", slot);
}

void QuestLogLong(const char* prefix, const std::string& body) {
  // logcat truncates long lines: split at ~900 characters on spaces.
  size_t begin = 0;
  do {
    size_t end = std::min(body.size(), begin + 900);
    if (end < body.size()) {
      const size_t space = body.rfind(' ', end);
      if (space != std::string::npos && space > begin) end = space;
    }
    GTA4_QUEST_STATS_LOG(std::string(prefix) + body.substr(begin, end - begin));
    begin = end;
  } while (begin < body.size());
}

void QuestShadowTraceOnPresent(uint32_t fastpath);  // with gta4_trace_shadow_targets below

// gta4_quest_hook_fastpath: latch the cvar and the inputs of its gates once per
// present, on the present thread (QuestRefreshNativeTraceArmed).
void QuestHookFastpathOnPresent() {
  const uint32_t fastpath = REXCVAR_GET(gta4_quest_hook_fastpath) & kHookFastAll;
  // Bit 1: the diagnostics policy never changes once configured.
  uint32_t mask = g_quest_hook_diagnostics_mask.load(std::memory_order_relaxed);
  if (!(mask & kQuestHookDiagnosticsLatched) && rex::diagnostics::IsConfigured()) {
    mask = kQuestHookDiagnosticsLatched;
    for (uint32_t i = 0; i < uint32_t(rex::diagnostics::Category::kCount); ++i)
      if (rex::diagnostics::IsEnabled(rex::diagnostics::Category(i))) mask |= 1u << i;
    g_quest_hook_diagnostics_mask.store(mask, std::memory_order_relaxed);
  }
  // Without bit 31 (not latched, or bit 1 off) every gate asks the policy.
  g_quest_hook_diagnostics_effective.store((fastpath & kHookFastDiagnostics) ? mask : 0u,
                                           std::memory_order_relaxed);
  // Bit 2: the shadow-target trace cvar (and its reset while it is 0).
  QuestShadowTraceOnPresent(fastpath);
  // Bit 3: the selector-trace thread_local can only be set with this setting.
  g_native_selector_trace_possible.store(NativeLightProvenanceTraceSetting(),
                                         std::memory_order_relaxed);
  // The latches above are published with relaxed stores, so another thread
  // may see the new bits before them; each latch starts at its conservative
  // value (slow path), and after that a stale latch is at most one present
  // old. The count-gate self-check is in sub_828C01E0 / sub_828C0338.
  g_quest_hook_fastpath.store(fastpath, std::memory_order_relaxed);
}

// gta4_quest_fast_submit: recompute g_native_trace_armed once per present and
// log the direct/full submit split every ~5 s while the cvar is on. The
// exchange (acquire) pairs with the temporal hook's fetch_or: if that ran
// first, its temporal_inputs store is visible to Enabled() below, so the bit is
// restored; if it runs later, it sets the bit itself.
void QuestRefreshNativeTraceArmed(bool phase_stats) {
  QuestHookFastpathOnPresent();  // gta4_quest_hook_fastpath
  namespace gp = gta4::gpu_pass;
  const bool on = REXCVAR_GET(gta4_quest_fast_submit);
  uint32_t armed = on ? 0u : kNativeTraceArmedOff;
  if (FireTraceConfig().enabled || TvTraceConfig().enabled || PhoneTraceConfig().enabled)
    armed |= kNativeTraceArmedTraces;
  if (phase_stats) armed |= kNativeTraceArmedPhaseStats;
  g_native_trace_armed.exchange(armed);
  if (gp::Enabled()) g_native_trace_armed.fetch_or(kNativeTraceArmedGpuPass);
#if defined(__ANDROID__)
  // gta4_quest_lean_state: the reasons that force the Set* hooks to mode 0, for
  // the renderer's latch (it forces 0 too).
  {
    const uint32_t now_armed = g_native_trace_armed.load(std::memory_order_relaxed);
    quest_lean::State().hook_armed.store(
        ((now_armed & kNativeTraceArmedTraces) ? quest_lean::kHookArmedTraces : 0u) |
            ((now_armed & kNativeTraceArmedPhaseStats) ? quest_lean::kHookArmedPhaseStats : 0u) |
            ((now_armed & kNativeTraceArmedGpuPass) ? quest_lean::kHookArmedGpuPass : 0u),
        std::memory_order_relaxed);
  }
#endif
  static std::chrono::steady_clock::time_point window_start{};
  static uint32_t frames = 0;
  if (!on) {
    frames = 0;
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (!frames++) {
    window_start = now;
    t_quest_fast_submits = 0;
    t_quest_slow_submits = 0;
    return;
  }
  if (now - window_start < std::chrono::seconds(5)) return;
  const double per = 1.0 / double(frames - 1);
  GTA4_QUEST_STATS_LOG(fmt::format(
      "fast-submit/frame: frames={} direct={:.1f} full-chain={:.1f} armed={:#x}", frames - 1,
      double(std::exchange(t_quest_fast_submits, 0)) * per,
      double(std::exchange(t_quest_slow_submits, 0)) * per,
      g_native_trace_armed.load(std::memory_order_relaxed)));
  frames = 1;
  window_start = now;
}

// ---- SDC stage 0 (quest/sdc/sdc_census.h) -----------------------------
// The census and the ceiling of a static-object cache, on the draw-list command "draw this model with this pose"
// (sub_821BB6D8). Off (gta4_quest_sdc 0, default): one relaxed load in the hook, the original routine. The hook
// itself un-inlines the routine from the executor (PGO ICP in __imp__sub_821BB2D0), so compare modes of THIS build
// with each other, not this build at 0 with a build without the hook.
REXCVAR_DEFINE_UINT32(gta4_quest_sdc, 0, "GTA IV/Diagnostics",
                      "SDC stage 0 (bits): 1 census of static model commands per phase (GTA4ND 'sdc' line every "
                      "~5 s), 2 CEILING: static model commands are not executed (the static world disappears; "
                      "measurement only), 4 time each command, 8 CEILING-ALL: no model command is executed, 16 "
                      "VISIBILITY census of the main phase against the previous frames' depth (needs "
                      "debug.gta4.xr_appsw_depth2 1 with pace 2 / xr_appsw 2 at launch; nothing skipped), 32 stage 1 "
                      "PROGRAMS of static models recorded and verified (the guest runs), 64 ... and REPLAYED "
                      "without the guest material / geometry routine, 128 oracle of the programs, 256 SR0 STRUCTURE census "
                      "of static draws at the lean capture (GTA4ND 'sdc-struct'), 512 SR0 LIVE census: the "
                      "command prologue's writes and what static blocks leave to the next draw ('sdc-live'), 1024 SR1 "
                      "SHADOW ITEM table: static records carry an item id to the recorder, which compares what it "
                      "derived for each with the item's previous frame ('sdc-item'; nothing drawn differently), "
                      "2048 SR1 MEMBER PROOF MEMO in the shadow (needs the G walk: gta4_quest_c with 1024 | 8192 | "
                      "16384; the memo's decision is compared with the full proof, 'sdc-memo'; nothing drawn "
                      "differently), 4096 ... LIVE (a hit skips the record view and the proof), 8192 the memo's "
                      "negative control (with 2048), 16384 the memo without item tags (every native keyed by its "
                      "fingerprint), 32768 SR1 step 2b SOLO ISSUE in the shadow (needs gta4_quest_c_rc 32 | 64 | 128: "
                      "the worker places each solo native in a record window of its own, blocks are built for runs of "
                      "one, the recorder compares its decision with the old body's draw; 'sdc-solo'), 65536 ... LIVE "
                      "(the solo is drawn from its item, no RecordIndexedPrimitive), 131072 GFAST is not refused on S1 "
                      "frames, 262144 ROLE SPLIT: a solo of another role opens a new carrier of its group instead of "
                      "being expanded, 524288 NATIVE HEAD (with 65536): a run head stays a native and its run is "
                      "issued inside its carrier, 1048576 ITEM FIRST (with 65536): a solo drawn from its item is not "
                      "fed to the A-full block feed, 2097152 LEAN SOLO (with 65536): a solo whose key went through the "
                      "fast single path in this render scope is drawn from its item before its view is filled, 4194304 RUN "
                      "ITEM (with 524288): a native head's run proven before is appended whole from its entry. 0 = off");
REXCVAR_DEFINE_UINT32(gta4_quest_rage_shadow, 0, "GTA IV/Diagnostics",
                      "Native static-draw reader in the SHADOW (quest/rage; "
                      "bits): 1 = for every model command (sub_821BB6D8) the native reader builds the draw list "
                      "before the guest routine runs and each draw the routine issues is compared with it (count, "
                      "order, index range, buffers, shaders, c0..c11, material registers and textures; GTA4ND "
                      "'rage-shadow' every ~5 s; nothing drawn differently), 2 = the negative control (1 command in "
                      "16 gets one predicted field spoiled: 'ctl caught/injected'), 4 = SR3 slice 1, the RECORD "
                      "TEMPLATE in the shadow (with 1; quest/sr3/sr3_template.h): per static draw a key of the "
                      "device's non-constant state before it and of what the reader says the guest will write; the "
                      "device state at the draw and what the lean capture interned are compared with the table's "
                      "entry (GTA4ND 'sr3-shadow'; count only), 8 (alone) = READER COST: the reader builds every "
                      "command's list and nothing is compared (GTA4ND 'rage-cost': thread CPU ns per frame / per "
                      "command), 16 (with 1) = FAST CHECK: the fast reader (quest/rage/rage_static_fast.h, a cache "
                      "per drawable) answers every command too and is compared with the full reader's list (GTA4ND "
                      "'rage-fast': bad must be 0), 32 (alone) = FAST COST: the fast reader alone, timed like 8, "
                      "64 (with 1) = CONSTANTS: the two constant banks at each static draw against the banks at "
                      "the command's entry with the reader's predicted writes applied (GTA4ND 'sr3-const': any other "
                      "change of a bank inside the command is a difference, named by register). 0 = off");
REXCVAR_DEFINE_UINT32(gta4_quest_sdc_phase, 0, "GTA IV/Diagnostics",
                      "SDC stage 0: 0 = the ceiling bits act in every retail phase, N = only in phase N - 1");
REXCVAR_DEFINE_UINT32(gta4_quest_sdc_streak, 2, "GTA IV/Diagnostics",
                      "SDC stage 0: frames a command must have been seen bit-identical before it counts as static");
#if defined(__ANDROID__)
namespace {
std::atomic<uint32_t> g_sdc_mode{0}, g_sdc_phase{0}, g_sdc_streak{2}, g_sdc_frame{1};
std::atomic<uint32_t> g_sdc_item_raw{0};  // the item / memo bits of the cvar as set (SdcOnPresent)

// ---- the visibility census (gta4_quest_sdc bit 16; quest/sdc/sdc_vis.h, sdc_vis_shared.h) ---------------------------
struct SdcVisCamera {
  uint32_t key = 0;            // guest submitted-frame key of the frame this camera drew
  quest_sdc_vis::Mat4 vp;      // world -> clip of the guest camera (the LEFT eye)
  float right_x = 0.0f;        // the right eye: clip x + this (-ipd * P[0][0], quest/stereo UpdateRightMatrix)
};
struct SdcVisThread {
  quest_xr::SdcVisFrame frame;          // the newest published depth (copied once per new serial)
  quest_sdc_vis::Pyramid eyes[2];
  quest_sdc_vis::Mat4 w2c[2];           // the depth frame's own cameras, z column negated (keys: larger = farther)
  std::array<SdcVisCamera, 16> cameras{};
  quest_sdc_vis::Counters c;
  uint32_t have_seq = 0, cam_frame = 0;
  bool usable = false;
};

// The first main-phase command of a frame: this frame's camera into the ring; the newest depth and ITS camera out.
void SdcVisBeginFrame(uint8_t* base, SdcVisThread& v) {
  ++v.c.frames;
  v.usable = false;
  const uint32_t viewport = LoadU32(base, kCurrentViewportGlobal);
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  const uint32_t key_now = device ? LoadU32(base, device + kSubmittedFrameOffset) + 1 : 0;
  std::array<float, 16> view{}, projection{};
  if (viewport && key_now && LoadFiniteGuestFloats(base, viewport + kViewportViewOffset, view) &&
      LoadFiniteGuestFloats(base, viewport + kViewportProjectionOffset, projection)) {
    SdcVisCamera camera;
    camera.key = key_now;
    for (int row = 0; row < 4; ++row)
      for (int column = 0; column < 4; ++column) {
        float sum = 0.0f;
        for (int k = 0; k < 4; ++k) sum += view[size_t(row * 4 + k)] * projection[size_t(k * 4 + column)];
        camera.vp.m[row][column] = sum;
      }
    camera.right_x = -quest_xr::StereoIpd() * projection[0];
    v.cameras[key_now & 15] = camera;
  }
  if (quest_xr::SdcVisSeq() != v.have_seq && quest_xr::SdcVisCopy(&v.frame)) {
    v.have_seq = v.frame.seq;
    for (int eye = 0; eye < 2; ++eye) v.eyes[eye].Build(v.frame.far_key[eye]);
  }
  const SdcVisCamera& old = v.cameras[v.frame.tag & 15];
  const uint32_t lag = key_now - v.frame.tag;
  if (!v.have_seq || !key_now || old.key != v.frame.tag || lag == 0 || lag > 8) {
    ++v.c.frames_no_depth;
    return;
  }
  for (int eye = 0; eye < 2; ++eye) {
    v.w2c[eye] = old.vp;
    for (int row = 0; row < 4; ++row) v.w2c[eye].m[row][2] = -v.w2c[eye].m[row][2];
  }
  v.w2c[1].m[3][0] += old.right_x;
  v.usable = true;
  v.c.lag_sum += lag;
  v.c.lag_max = std::max<uint64_t>(v.c.lag_max, lag);
}

// One command: the drawable's LOD 0 model spheres (model space; the loads the routine and sub_828D41A8 / sub_828C4338
// make themselves a moment later) -> a box -> the verdict against the old depth.
quest_sdc_vis::Verdict SdcVisTest(uint8_t* base, uint32_t command, SdcVisThread& v, bool* optimistic_hidden,
                                  bool* tight_hidden, bool* aabb_ok) {
  namespace vis = quest_sdc_vis;
  const uint32_t model_info = REX_LOAD_U32(0x82B3A1A0u + 4u * uint32_t(REX_LOAD_U16(command + 48)));
  if (!model_info) return vis::Verdict::kBadBound;
  uint32_t drawable = 0;
  if (const uint32_t holder = REX_LOAD_U32(model_info + 8)) {
    drawable = REX_LOAD_U32(holder + 180);
  } else if (const uint32_t pointer = REX_LOAD_U32(model_info + 12)) {
    drawable = REX_LOAD_U32(pointer);
  }
  const uint32_t lod = drawable ? REX_LOAD_U32(drawable + 64) : 0;
  if (!lod) return vis::Verdict::kBadBound;
  const uint32_t models = REX_LOAD_U32(lod), count = REX_LOAD_U16(lod + 4);
  if (!models || !count || count > 32) return vis::Verdict::kBadBound;
  vis::Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t model = REX_LOAD_U32(models + 4 * i);
    if (!model) continue;
    const uint32_t sphere = REX_LOAD_U32(model + 12);
    if (!sphere) return vis::Verdict::kBadBound;
    const float x = LoadF32(base, sphere), y = LoadF32(base, sphere + 4), z = LoadF32(base, sphere + 8);
    const float r = LoadF32(base, sphere + 12);
    if (!(r > 0.0f) || !std::isfinite(x + y + z + r)) return vis::Verdict::kBadBound;
    lo = {std::min(lo.x, x - r), std::min(lo.y, y - r), std::min(lo.z, z - r)};
    hi = {std::max(hi.x, x + r), std::max(hi.y, y + r), std::max(hi.z, z + r)};
  }
  vis::Pose pose;
  pose.qx = LoadF32(base, command + 16), pose.qy = LoadF32(base, command + 20);
  pose.qz = LoadF32(base, command + 24), pose.qw = LoadF32(base, command + 28);
  const float norm = std::sqrt(pose.qx * pose.qx + pose.qy * pose.qy + pose.qz * pose.qz + pose.qw * pose.qw);
  if (!(norm > 1e-6f)) return vis::Verdict::kBadBound;  // (the routine normalises in place before it builds the 3x4)
  pose.qx /= norm, pose.qy /= norm, pose.qz /= norm, pose.qw /= norm;
  pose.pos = {LoadF32(base, command + 32), LoadF32(base, command + 36), LoadF32(base, command + 40)};
  *optimistic_hidden = vis::TestOptimistic(v.eyes, v.w2c, pose, lo, hi) == vis::Verdict::kHidden;
  // The drawable's own box (RAGE rmcLodGroup: centre +16, min +32, max +48 - NOT verified against a reader, so it is
  // used only when it is a sane box inside the sphere box; aabb_ok reports how often that holds).
  vis::Vec3 box_lo = {LoadF32(base, drawable + 32), LoadF32(base, drawable + 36), LoadF32(base, drawable + 40)};
  vis::Vec3 box_hi = {LoadF32(base, drawable + 48), LoadF32(base, drawable + 52), LoadF32(base, drawable + 56)};
  const float slack = 0.05f * (hi.x - lo.x + hi.y - lo.y + hi.z - lo.z) + 0.05f;
  *aabb_ok = std::isfinite(box_lo.x + box_lo.y + box_lo.z + box_hi.x + box_hi.y + box_hi.z) && box_lo.x < box_hi.x &&
             box_lo.y < box_hi.y && box_lo.z < box_hi.z && box_lo.x >= lo.x - slack && box_lo.y >= lo.y - slack &&
             box_lo.z >= lo.z - slack && box_hi.x <= hi.x + slack && box_hi.y <= hi.y + slack &&
             box_hi.z <= hi.z + slack;
  if (!*aabb_ok) box_lo = lo, box_hi = hi;
  *tight_hidden = vis::TestTight(v.eyes, v.w2c, pose, box_lo, box_hi) == vis::Verdict::kHidden;
  return vis::Test(v.eyes, v.w2c, pose, lo, hi);
}

struct SdcThread {
  quest_sdc::Table table;
  quest_sdc::Window window;
  uint32_t frame = 0, mode = 0;
  std::chrono::steady_clock::time_point window_start{};
  std::unique_ptr<SdcVisThread> vis;  // (bit 16 only)
};

void SdcFlush(SdcThread& s, const char* why) {
  if (s.window.frames) {
    std::string line = quest_sdc::Line(s.window, s.table, s.mode, g_sdc_phase.load(std::memory_order_relaxed),
                                       g_sdc_streak.load(std::memory_order_relaxed));
    line += " why=";
    line += why;
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  }
  if (s.vis && s.vis->c.frames) {
    uint32_t published = 0, unusable = 0;
    quest_xr::SdcVisStats(&published, &unusable);
    char tail[200];
    std::snprintf(tail, sizeof(tail), " | depth published=%u unusable=%u seq=%u tag=%u src=%ux%u twin=%u ipd_x=%.5f",
                  published, unusable, s.vis->frame.seq, s.vis->frame.tag, s.vis->frame.src_w, s.vis->frame.src_h,
                  s.vis->frame.flags & 1u, double(s.vis->cameras[s.vis->frame.tag & 15].right_x));
    const std::string line = quest_sdc_vis::Line(s.vis->c) + tail;
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
    s.vis->c = {};
  }
  if (t_sdc_live && t_sdc_live->c.commands) {
    const std::string line = quest_sdc_sr0::LiveLine(t_sdc_live->c, s.window.frames);
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  }
  if (t_sdc_prog && (t_sdc_prog->c.models_record || t_sdc_prog->c.models_replay || t_sdc_prog->c.models_paused)) {
    const std::string line = SdcProgLine(*t_sdc_prog, s.window.frames);
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  }
  s.window = {};
  s.table.inserts = s.table.replaced = s.table.full = 0;
}

// Once per present (QuestStatsOnPresent): latch the cvars, advance the frame serial. Returns "any SDC bit on".
bool SdcOnPresent() {
  static uint32_t countdown = 0;
  if (countdown == 0) {
    countdown = quest_sdc::kQueryEvery;
    // (SR1 step 2a: with 16384 the memo's bits need nothing of the title -- the hooks see the cvar without them, so
    // gta4_quest_sdc 4096 + 16384 leaves the model command hook off; the renderer gets the bits through g_sdc_item_raw)
    const uint32_t sdc_raw = REXCVAR_GET(gta4_quest_sdc);
    g_sdc_item_raw.store(sdc_raw & (quest_sdc_item::kModeItem | quest_sdc_memo::kModeAll), std::memory_order_relaxed);
    g_sdc_mode.store((sdc_raw & quest_sdc_memo::kModeNoTag) ? sdc_raw & ~quest_sdc_memo::kModeAll
                                                            : sdc_raw & ~(quest_sdc_memo::kModeGfastS1 |
                                                                          quest_sdc_memo::kModeRoleSplit |
                                                                          quest_sdc_memo::kModeHead |
                                                                          quest_sdc_memo::kModeItemFirst |
                                                                          quest_sdc_memo::kModeLean |
                                                                          quest_sdc_memo::kModeRun |
                                                                          quest_sdc_memo::kModeBfast),
                     std::memory_order_relaxed);
    g_sdc_phase.store(REXCVAR_GET(gta4_quest_sdc_phase), std::memory_order_relaxed);
    g_sdc_streak.store(REXCVAR_GET(gta4_quest_sdc_streak), std::memory_order_relaxed);
    g_sdc_prog_mode.store(REXCVAR_GET(gta4_quest_sdc) &
                              (quest_sdc::kModeProg | quest_sdc::kModeReplay | quest_sdc::kModeOracle),
                          std::memory_order_relaxed);
  }
  --countdown;
  const bool on = g_sdc_mode.load(std::memory_order_relaxed) != 0;
  if (on) g_sdc_frame.fetch_add(1, std::memory_order_relaxed);
  g_sdc_frame_early.store(g_sdc_frame.load(std::memory_order_relaxed), std::memory_order_relaxed);
  static bool struct_was = false;  // SR0: the lean capture feeds the structure census while bit 256 is on
  const bool structure = (g_sdc_mode.load(std::memory_order_relaxed) & quest_sdc_sr0::kModeStruct) != 0;
  if (structure != struct_was) quest_xr::SdcStructWant(struct_was = structure);
  // SR1: the capture carries item ids to the recorder (bit 1024 the shadow table, 2048 / 4096 / 8192 the proof memo)
  static uint32_t item_was = 0;
  const uint32_t item = g_sdc_item_raw.load(std::memory_order_relaxed);
  if (item != item_was) quest_xr::SdcItemSetBits(item_was = item);
  g_sdc_inv_on.store((g_sdc_mode.load(std::memory_order_relaxed) & quest_sdc::kModeProg) != 0,
                     std::memory_order_relaxed);
  static bool vis_was = false;  // (the D2 readback runs every frame only while the visibility census wants it)
  const bool vis = (g_sdc_mode.load(std::memory_order_relaxed) & quest_sdc::kModeVis) != 0;
  if (vis != vis_was) quest_xr::SdcVisWant(vis_was = vis);
  return on;
}

void SdcCommand(PPCContext& ctx, uint8_t* base, uint32_t mode) {
  namespace gp = gta4::gpu_pass;
  static thread_local std::unique_ptr<SdcThread> t_state;
  if (!t_state) t_state = std::make_unique<SdcThread>();
  SdcThread& s = *t_state;
  const uint32_t frame = g_sdc_frame.load(std::memory_order_relaxed);
  if (frame != s.frame) [[unlikely]] {  // the first command of a frame on this thread: window bookkeeping
    const auto now = std::chrono::steady_clock::now();
    if (s.mode != mode) {
      SdcFlush(s, "mode");
      s.mode = mode;
      s.window_start = now;
    } else if (now - s.window_start >= std::chrono::seconds(5)) {
      SdcFlush(s, "window");
      s.window_start = now;
    }
    s.window.frames += s.frame ? frame - s.frame : 1;
    s.frame = frame;
    // SR0: the resources released since the last frame against the stored programs' bindings
    if (t_sdc_prog && g_sdc_inv_on.load(std::memory_order_relaxed)) {
      SdcProgThread& thread = *t_sdc_prog;
      {
        std::lock_guard lock(g_sdc_inv_mutex);
        thread.released.swap(g_sdc_inv_released);
      }
      bool any = false;
      for (const uint32_t resource : thread.released) {
        ++thread.c.inv_released;
        const auto it = thread.refs.find(resource);
        if (it == thread.refs.end()) continue;
        ++thread.c.inv_hit, thread.c.inv_items += it->second, any = true;
        thread.refs.erase(it);
      }
      thread.c.inv_frames_hit += any;
      thread.released.clear();
    }
  }
  const uint32_t phase = gp::quest_phase, slot = quest_sdc::PhaseSlot(phase);
  const uint32_t command = ctx.r3.u32;
  const uint64_t key = quest_sdc::KeyOf(GuestPointer(base, command + quest_sdc::kKeyOffset), slot);
  const uint32_t streak_before = s.table.Touch(key, frame);
  const quest_sdc::Decision d =
      quest_sdc::Decide(mode, g_sdc_phase.load(std::memory_order_relaxed),
                        g_sdc_streak.load(std::memory_order_relaxed), phase, streak_before);
  quest_sdc::PhaseCounters& pc = s.window.phase[slot];
  ++pc.cmds;
  pc.stat += d.is_static ? 1u : 0u;
  if (d.skip) {  // the routine's own "model not loaded" path (loc_821BB888): nothing is set, nothing is drawn
    ++pc.skipped;
    return;
  }
  // The visibility census (bit 16): the static commands of the main scene phase against the previous frames' depth.
  quest_sdc_vis::Verdict verdict = quest_sdc_vis::Verdict::kCount;
  bool optimistic_hidden = false, tight_hidden = false, aabb_ok = false;
  if ((mode & quest_sdc::kModeVis) && phase == quest_sdc::kMainPhase) [[unlikely]] {
    if (!s.vis) s.vis = std::make_unique<SdcVisThread>();
    SdcVisThread& v = *s.vis;
    if (v.cam_frame != frame) {
      v.cam_frame = frame;
      SdcVisBeginFrame(base, v);
    }
    if (v.usable && d.is_static) {
      const auto t0 = std::chrono::steady_clock::now();
      verdict = SdcVisTest(base, command, v, &optimistic_hidden, &tight_hidden, &aabb_ok);
      v.c.test_ns += uint64_t(
          std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
      ++v.c.tested;
      ++v.c.by[size_t(verdict)];
      v.c.opt_hidden += optimistic_hidden ? 1u : 0u;
      v.c.tight_hidden += tight_hidden ? 1u : 0u;
      v.c.aabb_ok += aabb_ok ? 1u : 0u;
    }
  }
  // Title commands (Set* + draws) this command submits: the fast-submit counter of this thread (every command of an
  // unarmed session goes through it, SubmitNativeCommandBody).
  // SDC stage 1 (bits 32 / 64): the models of a static command may be recorded / replayed (sub_828C4338 hook)
  t_sdc_static_cmd = d.is_static && (mode & (quest_sdc::kModeProg | quest_sdc::kModeReplay)) != 0;
  // SR0 (bits 256 / 512, count only): the lean capture tags this command's records; the device block around it
  // (with 16384 the memo's bits never reach `mode`: SdcOnPresent)
  const bool tagged = d.is_static && (mode & (quest_sdc_sr0::kModeStruct | quest_sdc_item::kModeItem |
                                              quest_sdc_memo::kModeWork)) != 0;
  if (tagged) quest_xr::SdcTagBegin(key, slot);
  t_sdc_tagged = tagged;  // SR1: the model / geometry hooks keep the item ids stable under culling
  const bool live = d.is_static && (mode & quest_sdc_sr0::kModeLive) != 0 && SdcLiveCommandBegin(base);
  const auto submits_before = t_quest_fast_submits;
  if (mode & quest_sdc::kModeTime) {
    timespec c0{}, c1{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c0);
    const auto t0 = std::chrono::steady_clock::now();
    __imp__sub_821BB6D8(ctx, base);
    const uint64_t ns = uint64_t(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c1);
    const uint64_t cpu = uint64_t((c1.tv_sec - c0.tv_sec) * 1000000000ll + (c1.tv_nsec - c0.tv_nsec));
    pc.ns += ns;
    pc.cpu += cpu;
    if (d.is_static) pc.ns_stat += ns, pc.cpu_stat += cpu;
  } else {
    __imp__sub_821BB6D8(ctx, base);
  }
  t_sdc_static_cmd = false;
  t_sdc_tagged = false;
  if (tagged) quest_xr::SdcTagEnd();
  if (live) SdcLiveCommandEnd(base);
  const uint64_t submits = uint64_t(t_quest_fast_submits - submits_before);
  if (submits < 65536u) {  // (the fast-submit window reset in between shows as a huge delta and is dropped)
    pc.subs += submits;
    if (d.is_static) pc.subs_stat += submits;
    if (verdict != quest_sdc_vis::Verdict::kCount) {
      s.vis->c.subs += submits;
      s.vis->c.subs_by[size_t(verdict)] += submits;
      if (optimistic_hidden) s.vis->c.opt_subs_hidden += submits;
      if (tight_hidden) s.vis->c.tight_subs_hidden += submits;
    }
  }
}
}  // namespace

// ---- the native static-draw reader in the SHADOW (quest/rage/rage_static.h, rage_static_shadow.h)
// --------------------------------------------------------------------------------
// With gta4_quest_rage_shadow != 0 the reader builds the draw list of every model command BEFORE the guest routine
// runs; the routine then runs as usual, and every DrawIndexedVertices it issues (the sub_82A3E348 hook) is compared
// with the list: count, order, index range, buffers, declaration, shaders, c0..c11, the material's registers and
// textures. Nothing is written to the guest and nothing is drawn differently. Off (default): one relaxed load here
// and one thread-local test in the draw hook. Log: GTA4ND 'rage-shadow', every ~5 s.
std::atomic<uint32_t> g_rage_shadow_mode{0}, g_rage_shadow_frame{1};
namespace {
struct RageGuestMem {
  uint8_t* base;
  const uint8_t* At(uint32_t address, uint32_t bytes) const {
    return address >= 0x10000u && address <= 0xFFFFFFFFu - bytes ? GuestPointer(base, address) : nullptr;
  }
};
struct RageShadowThread {
  quest_rage::ShadowState state;
  uint32_t frame = 0, frames = 0, mode = 0;
  std::chrono::steady_clock::time_point window_start{};
  // SR3 slice 1 (bit 4): the record template shadow of this thread; armed while a command it keys runs
  std::unique_ptr<quest_sr3::Shadow> sr3;
  std::unique_ptr<quest_sr3::ConstShadow> consts;  // bit 64
  bool consts_armed = false;
  bool sr3_armed = false;
  uint32_t sr3_calls = 0;
  // mode 8 (reader cost): thread CPU time of BuildDrawList, commands, draws predicted, sig hashing time
  uint64_t cost_ns = 0, cost_cmds = 0, cost_draws = 0, cost_sig_ns = 0;
  // modes 16 / 32: the fast reader's cache of this thread, its result, the check's sums
  std::unique_ptr<quest_rage::FastCache> fast;
  quest_rage::FastOut fast_out;
  uint64_t fast_checked = 0, fast_bad = 0, fast_bad_by[8] = {}, fast_skipped = 0;
};
// (The monotonic clock, read in user space: the per-thread CPU clock is a system call of ~0.47 us on the Quest, a
// good part of which landed inside the measured interval - profile, 5.5 % of the title thread.)
inline uint64_t RageThreadCpuNs() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
}
// The device's non-constant state for the template keys, in parts (quest_sr3::DeviceParts): the device regions, with
// the hooks' Set* slots mixed into the matching part (the capture reads them next to the device) and the
// render-target slots and the render phase into `fixed`. Every 64th call is timed (x64 in `ns`).
quest_sr3::Parts Sr3State(uint8_t* base, uint32_t device, RageShadowThread& t) {
  static_assert(kTextureStageCount == quest_sr3::kStages);
  const bool timed = (++t.sr3_calls & 63u) == 0;
  const auto t0 = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  quest_sr3::Parts parts;
  quest_sr3::DeviceParts(GuestPointer(base, device), &parts);
  parts.fixed = quest_sr3::Mix(parts.fixed, uint32_t(gta4::gpu_pass::quest_phase));
  parts.part[quest_sr3::kCtxPhase] = uint32_t(gta4::gpu_pass::quest_phase);
  if (QuestLeanHookStateMode() == 2) {
    const quest_lean::StateSlots& slots = quest_lean::State().slots;
    using quest_sr3::HashBytes;
    using quest_sr3::Mix;
    parts.part[quest_sr3::kCtxTargets] = HashBytes(&slots.render_targets, sizeof(slots.render_targets), 21);
    parts.part[quest_sr3::kCtxDepthStencil] = HashBytes(&slots.depth_stencil, sizeof(slots.depth_stencil), 22);
    parts.fixed = Mix(parts.fixed, parts.part[quest_sr3::kCtxTargets]);
    parts.fixed = Mix(parts.fixed, parts.part[quest_sr3::kCtxDepthStencil]);
    for (uint32_t s = 0; s < quest_sr3::kStages; ++s)
      parts.stage[s] = Mix(parts.stage[s], HashBytes(&slots.textures[s], sizeof(slots.textures[s]), 23));
    parts.geom = Mix(parts.geom, HashBytes(&slots.streams[0], sizeof(slots.streams[0]), 24));
    parts.geom = Mix(parts.geom, HashBytes(&slots.index_buffer, sizeof(slots.index_buffer), 25));
    parts.geom = Mix(parts.geom, HashBytes(&slots.declaration, sizeof(slots.declaration), 26));
    parts.shaders = Mix(HashBytes(&slots.vertex_shader, sizeof(slots.vertex_shader), 27),
                        HashBytes(&slots.pixel_shader, sizeof(slots.pixel_shader), 28));
    parts.streams = Mix(parts.streams, HashBytes(&slots.streams[1], sizeof(slots.streams[0]) * (slots.streams.size() - 1), 29));
  }
  parts.part[quest_sr3::kCtxStreams] = parts.streams, parts.part[quest_sr3::kCtxShaders] = parts.shaders;
  if (timed)
    t.sr3->c.ns += 64 * uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now() - t0).count());
  return parts;
}
thread_local RageShadowThread* t_rage_shadow = nullptr;  // non-null while a command runs under the shadow

void RageShadowFlush(RageShadowThread& t) {
  if (t.state.counters.commands) {
    const std::string line = quest_rage::ShadowLine(t.state.counters, t.frames);
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  }
  if (t.fast && t.fast->c.commands) {
    const quest_rage::FastCounters& c = t.fast->c;
    char line[512];
    const double f = t.frames ? double(t.frames) : 1.0;
    std::snprintf(line, sizeof(line),
                  "rage-fast frames=%u cmds=%llu fast=%llu fallback=%llu built=%llu rebuilt_id=%llu rebuilt_vol=%llu "
                  "rebuilt_hot=%llu full_checks=%llu "
                  "slot_hits=%llu cleared=%llu vol_words/f=%.0f entries=%zu checked=%llu skipped=%llu bad=%llu by: status=%llu "
                  "head=%llu count=%llu geometry=%llu material=%llu regs=%llu textures=%llu states=%llu",
                  t.frames, (unsigned long long)c.commands, (unsigned long long)c.fast,
                  (unsigned long long)c.fallback, (unsigned long long)c.built, (unsigned long long)c.rebuilt_identity,
                  (unsigned long long)c.rebuilt_volatile, (unsigned long long)c.rebuilt_hot,
                  (unsigned long long)c.full_checks, (unsigned long long)c.slot_hits,
                  (unsigned long long)c.cleared, double(c.vol_words) / f,
                  t.fast->entries.size(), (unsigned long long)t.fast_checked, (unsigned long long)t.fast_skipped,
                  (unsigned long long)t.fast_bad, (unsigned long long)t.fast_bad_by[0],
                  (unsigned long long)t.fast_bad_by[1], (unsigned long long)t.fast_bad_by[2],
                  (unsigned long long)t.fast_bad_by[3], (unsigned long long)t.fast_bad_by[4],
                  (unsigned long long)t.fast_bad_by[5], (unsigned long long)t.fast_bad_by[6],
                  (unsigned long long)t.fast_bad_by[7]);
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line);
    t.fast->c = {};
    t.fast_checked = t.fast_bad = t.fast_skipped = 0;
    for (uint64_t& v : t.fast_bad_by) v = 0;
  }
  if (t.cost_cmds) {
    char line[256];
    const double f = t.frames ? double(t.frames) : 1.0;
    std::snprintf(line, sizeof(line),
                  "rage-cost frames=%u cmds/f=%.1f draws/f=%.1f reader_ns/f=%.0f reader_ns/cmd=%.0f sig_ns/f=%.0f",
                  t.frames, double(t.cost_cmds) / f, double(t.cost_draws) / f, double(t.cost_ns) / f,
                  double(t.cost_ns) / double(t.cost_cmds), double(t.cost_sig_ns) / f);
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line);
    t.cost_ns = t.cost_cmds = t.cost_draws = t.cost_sig_ns = 0;
  }
  if (t.consts && t.consts->c.commands) {
    const std::string line = quest_sr3::ConstLine(t.consts->c, t.frames);
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
    t.consts->c = {};
  }
  if (t.sr3) {
    const quest_sr3::Counters& c = t.sr3->c;
    if (c.draws[0] + c.draws[1] + c.commands_refused) {
      const std::string line = quest_sr3::Line(c, t.frames, *t.sr3);
      __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
    }
    t.sr3->c = {};
  }
  t.state.counters = {};
  t.frames = 0;
}

// Once per present (QuestStatsOnPresent): latch the cvar, advance the frame serial.
void RageShadowOnPresent() {
  static uint32_t countdown = 0;
  if (countdown == 0) {
    countdown = 8;
    g_rage_shadow_mode.store(REXCVAR_GET(gta4_quest_rage_shadow), std::memory_order_relaxed);
  }
  --countdown;
  if (g_rage_shadow_mode.load(std::memory_order_relaxed)) g_rage_shadow_frame.fetch_add(1, std::memory_order_relaxed);
}

void RageShadowCommand(PPCContext& ctx, uint8_t* base, uint32_t shadow_mode, uint32_t sdc_mode) {
  static thread_local std::unique_ptr<RageShadowThread> t_state;
  if (!t_state) t_state = std::make_unique<RageShadowThread>();
  RageShadowThread& t = *t_state;
  const uint32_t frame = g_rage_shadow_frame.load(std::memory_order_relaxed);
  if (frame != t.frame) [[unlikely]] {  // the first command of a frame on this thread: window bookkeeping
    const auto now = std::chrono::steady_clock::now();
    if (t.mode != shadow_mode || now - t.window_start >= std::chrono::seconds(5)) {
      RageShadowFlush(t);
      t.mode = shadow_mode;
      t.window_start = now;
    }
    t.frames += t.frame ? frame - t.frame : 1;
    t.frame = frame;
  }
  const RageGuestMem mem{base};
  if (shadow_mode == 32u) [[unlikely]] {
    // FAST COST: the fast reader alone (the list's place in the cost line: draws answered from the cache).
    if (!t.fast) t.fast = std::make_unique<quest_rage::FastCache>();
    t.fast->frame = frame;
    const uint64_t c0 = RageThreadCpuNs();
    quest_rage::FastBuild(mem, ctx.r3.u32, t.fast.get(), &t.fast_out);
    if (t.fast_out.fallback) quest_rage::BuildDrawList(mem, ctx.r3.u32, &t.state.list);
    const uint64_t c1 = RageThreadCpuNs();
    t.cost_ns += c1 - c0, ++t.cost_cmds;
    t.cost_draws += t.fast_out.fallback ? t.state.list.draws.size() : t.fast_out.draws.size();
    if (sdc_mode) {
      SdcCommand(ctx, base, sdc_mode);
    } else {
      __imp__sub_821BB6D8(ctx, base);
    }
    return;
  }
  if (shadow_mode == 8u) [[unlikely]] {
    // READER COST: what a native path would pay per command - the list, and the draw signatures of the template key.
    // (The per-thread CPU clock costs a syscall per read: ~0.3 us x 3 a command, inside the measured title time
    // of this arm but outside the two sums.)
    const uint64_t c0 = RageThreadCpuNs();
    quest_rage::BuildDrawList(mem, ctx.r3.u32, &t.state.list);
    const uint64_t c1 = RageThreadCpuNs();
    uint64_t fold = 0;
    if (t.state.list.status == quest_rage::Status::kOk)
      for (size_t j = 0; j < t.state.list.draws.size(); ++j) fold ^= quest_sr3::DrawSig(t.state.list, j);
    const uint64_t c2 = RageThreadCpuNs();
    t.cost_ns += c1 - c0, t.cost_sig_ns += c2 - c1 + (fold & 0), ++t.cost_cmds;
    t.cost_draws += t.state.list.draws.size();
    if (sdc_mode) {
      SdcCommand(ctx, base, sdc_mode);
    } else {
      __imp__sub_821BB6D8(ctx, base);
    }
    return;
  }
  quest_rage::ShadowBegin(mem, ctx.r3.u32, shadow_mode, t.state);
  // FAST CHECK (bit 16): the fast reader's answer for the same command against the full list (never a control
  // command: its list is spoiled on purpose)
  if ((shadow_mode & 16u) && !t.state.control) [[unlikely]] {
    if (!t.fast) t.fast = std::make_unique<quest_rage::FastCache>();
    t.fast->frame = frame;
    quest_rage::FastBuild(mem, ctx.r3.u32, t.fast.get(), &t.fast_out);
    if (t.fast_out.fallback) {
      ++t.fast_skipped;
    } else {
      ++t.fast_checked;
      if (const uint32_t diff = quest_rage::FastEqual(t.fast_out, t.state.list)) {
        ++t.fast_bad;
        for (uint32_t b = 0; b < 8; ++b)
          if ((diff >> b) & 1u) ++t.fast_bad_by[b];
      }
    }
  }
  // CONSTANTS (bit 64): the banks at the command's entry (never a control command)
  t.consts_armed = false;
  if ((shadow_mode & 64u) && !t.state.control && t.state.list.status == quest_rage::Status::kOk &&
      t.state.list.empty == quest_rage::Empty::kNo) [[unlikely]] {
    if (const uint32_t device = LoadU32(base, kDeferredDeviceGlobal)) {
      if (!t.consts) t.consts = std::make_unique<quest_sr3::ConstShadow>();
      quest_sr3::ConstBegin(*t.consts, mem, GuestPointer(base, device));
      t.consts_armed = t.consts->active;
    }
  }
  // SR3 slice 1 (bit 4): key this command's draws (never a negative-control command: its list is spoiled)
  t.sr3_armed = false;
  if ((shadow_mode & 4u) && !t.state.control) [[unlikely]] {
    if (!t.sr3) t.sr3 = std::make_unique<quest_sr3::Shadow>();
    const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
    if (t.state.list.status != quest_rage::Status::kOk || !device) {
      ++t.sr3->c.commands_refused;
    } else if (t.state.list.empty == quest_rage::Empty::kNo) {
      quest_sr3::CommandBegin(*t.sr3, t.state.list, Sr3State(base, device, t));
      quest_xr::Sr3TapArm(t.sr3->tap.v);
      t.sr3_armed = true;
    }
  }
  t_rage_shadow = &t;
  if (sdc_mode) {
    SdcCommand(ctx, base, sdc_mode);
  } else {
    __imp__sub_821BB6D8(ctx, base);
  }
  t_rage_shadow = nullptr;
  if (t.sr3_armed) [[unlikely]] {
    quest_xr::Sr3TapArm(nullptr);
    quest_sr3::CommandEnd(*t.sr3);
    t.sr3_armed = false;
  }
  quest_rage::ShadowEnd(mem, t.state);
}

// The DrawIndexedVertices hook (sub_82A3E348), inside a shadowed command, before any gate of the hook.
void RageShadowDraw(PPCContext& ctx, uint8_t* base, uint32_t device) {
  quest_rage::DrawArgs args;
  args.primitive = ctx.r4.u32, args.base_vertex = ctx.r5.s32, args.start_index = ctx.r6.u32;
  args.index_count = ctx.r7.u32;
  RageShadowThread& t = *t_rage_shadow;
  const uint32_t index = t.state.seen;  // (ShadowDraw advances it)
  quest_rage::ShadowDraw(RageGuestMem{base}, device, args, t.state);
  // SR3 slice 1: the device state at this draw (after the guest's Apply and bind, before the capture) under the key
  // of the state before it; the previous draw's capture is read from the tap first.
  if (t.sr3_armed) [[unlikely]] quest_sr3::Draw(*t.sr3, t.state.list, index, Sr3State(base, device, t));
  if (t.consts_armed) [[unlikely]]
    quest_sr3::ConstDraw(*t.consts, RageGuestMem{base}, GuestPointer(base, device), t.state.list, index);
}
}  // namespace

// ---- the native material path of a static drawable (quest/sr3/sr3_native.h) ----------
// gta4_quest_sr3 (hot reload, latched at the Present): bit 1 = TRACE - every static drawable the native path would
// take is still run by the guest, its leaf calls are recorded and compared with the sequence the native path would
// issue (GTA4ND 'sr3-native': different must be 0; nothing is drawn differently). Bit 2 = LIVE - such a drawable is
// run natively: the fast reader's walk, the guest's leaf setters called in the guest's order; every
// gta4_quest_sr3_check-th one is run by the guest and compared as under bit 1.
REXCVAR_DEFINE_UINT32(gta4_quest_sr3, 0, "GTA IV/Graphics/Native Renderer",
                      "SR3 native material path of a static drawable (quest/sr3/sr3_native.h; bits): 1 = TRACE: the "
                      "guest runs, its leaf calls are compared with the native sequence (GTA4ND 'sr3-native', count "
                      "only), 2 = LIVE: the drawable is run natively (fast reader + the guest's leaf setters), every "
                      "gta4_quest_sr3_check-th one by the guest with the comparison. CEILING arms, with 2, "
                      "MEASUREMENT ONLY (static objects with materials vanish): 8 = the native path makes every "
                      "leaf call but the geometry's draw (no bind, no DrawIndexedVertices, no capture), 16 = no "
                      "leaf call at all but the matrix upload (what stays is the reader and the command's own "
                      "code), 32 = the geometry is bound by the guest but its DrawIndexedVertices hook returns at "
                      "once (no capture). 0 = off");
REXCVAR_DEFINE_UINT32(gta4_quest_sr3_check, 64, "GTA IV/Graphics/Native Renderer",
                      "gta4_quest_sr3 bit 2: one eligible static drawable in this many is run by the guest and its "
                      "calls compared with the native sequence (0: never)");
namespace {
struct Sr3Counters {
  uint64_t drawables = 0;    // static commands that reached the drawable hook
  uint64_t eligible = 0;     // ... that the native path covers
  uint64_t native = 0;       // run natively
  uint64_t native_calls = 0, native_draws = 0;
  uint64_t no_args = 0;      // a model mask or a lod other than 0
  uint64_t no_modes = 0;     // another mode owns the command (W replay, SR0 census)
  uint64_t no_fast = 0;      // the reader refused, fell back, or the command is not what the hook sees
  quest_sr3::TraceCounters trace;
};
struct Sr3Thread {
  quest_rage::FastCache fast;
  quest_rage::FastOut out;
  std::vector<quest_sr3::Call> guest, native;
  Sr3Counters c;
  uint32_t frame = 0, frames = 0, check_phase = 0;
  uint32_t entry_view = 0, entry_matrix = 0;
  std::chrono::steady_clock::time_point window_start{};
};
thread_local std::unique_ptr<Sr3Thread> t_sr3_thread;
std::atomic<uint32_t> g_sr3_frame{1}, g_sr3_check{64};

void Sr3OnPresent() {
  static uint32_t countdown = 0;
  if (countdown == 0) {
    countdown = 8;
    g_sr3_mode.store(REXCVAR_GET(gta4_quest_sr3), std::memory_order_relaxed);
    g_sr3_check.store(REXCVAR_GET(gta4_quest_sr3_check), std::memory_order_relaxed);
  }
  --countdown;
  if (g_sr3_mode.load(std::memory_order_relaxed)) g_sr3_frame.fetch_add(1, std::memory_order_relaxed);
}

void Sr3Flush(Sr3Thread& t) {
  const Sr3Counters& c = t.c;
  if (c.drawables) {
    char line[640];
    int n = std::snprintf(line, sizeof(line),
                          "sr3-native frames=%u drawables=%llu eligible=%llu native=%llu native_draws=%llu "
                          "native_calls=%llu no_args=%llu no_modes=%llu no_fast=%llu | traced=%llu same=%llu "
                          "different=%llu calls=%llu first_bad:",
                          t.frames, (unsigned long long)c.drawables, (unsigned long long)c.eligible,
                          (unsigned long long)c.native, (unsigned long long)c.native_draws,
                          (unsigned long long)c.native_calls, (unsigned long long)c.no_args,
                          (unsigned long long)c.no_modes, (unsigned long long)c.no_fast,
                          (unsigned long long)c.trace.commands, (unsigned long long)c.trace.same,
                          (unsigned long long)c.trace.different, (unsigned long long)c.trace.calls);
    for (uint32_t k = 0; k <= quest_sr3::kCallKinds && n > 0 && size_t(n) < sizeof(line) - 32; ++k)
      if (c.trace.first_bad[k])
        n += std::snprintf(line + n, sizeof(line) - size_t(n), " %s=%llu",
                           k < quest_sr3::kCallKinds ? quest_sr3::CallName(k) : "length",
                           (unsigned long long)c.trace.first_bad[k]);
    const quest_rage::FastCounters& f = t.fast.c;
    if (n > 0 && size_t(n) < sizeof(line) - 96)
      std::snprintf(line + n, sizeof(line) - size_t(n), " | fast built=%llu rebuilt=%llu fallback=%llu entries=%zu",
                    (unsigned long long)f.built,
                    (unsigned long long)(f.rebuilt_identity + f.rebuilt_volatile + f.rebuilt_hot),
                    (unsigned long long)f.fallback, t.fast.entries.size());
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line);
  }
  t.c = {};
  t.fast.c = {};
  t.frames = 0;
}

// The live sink: the guest's own routines, with the registers the guest would pass.
struct Sr3ExecSink {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t ceiling = 0;  // gta4_quest_sr3 bits 8 / 16 (measurement only)
  uint64_t calls = 0;
  void Store8(uint32_t address, uint8_t value) { *GuestPointer(base, address) = value; }
  void Store32(uint32_t address, uint32_t value) { StoreU32(base, address, value); }
  void Call(quest_sr3::CallKind kind, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0,
            uint32_t a4 = 0) {
    if (ceiling) [[unlikely]] {
      if ((ceiling & 16u) && kind != quest_sr3::kCallMatrix) return;
      if ((ceiling & 8u) && kind == quest_sr3::kCallDraw) return;
    }
    ctx.r3.u64 = a0, ctx.r4.u64 = a1, ctx.r5.u64 = a2, ctx.r6.u64 = a3, ctx.r7.u64 = a4;
    ++calls;
    switch (kind) {
      case quest_sr3::kCallMatrix: sub_828BD250(ctx, base); break;
      case quest_sr3::kCallState: sub_828E02E8(ctx, base); break;
      case quest_sr3::kCallVs: sub_828DFF00(ctx, base); break;
      case quest_sr3::kCallPs: sub_828DFF28(ctx, base); break;
      case quest_sr3::kCallVsTexture: sub_828E01B8(ctx, base); break;
      case quest_sr3::kCallPsTexture: sub_828E02B0(ctx, base); break;
      case quest_sr3::kCallVsConstants: sub_828E0348(ctx, base); break;
      case quest_sr3::kCallPsConstants: sub_828E0360(ctx, base); break;
      case quest_sr3::kCallDraw:
        t_sr3_drop_dip = (ceiling & 32u) != 0;
        sub_828C42F0(ctx, base);
        t_sr3_drop_dip = false;
        break;
      case quest_sr3::kCallReset: sub_827BAEE0(ctx, base); break;
      default: break;
    }
  }
};

int Sr3DrawableBegin(PPCContext& ctx, uint8_t* base) {
  const uint32_t command = std::exchange(t_sr3_cmd, 0u);  // (the command calls its drawable once)
  const uint32_t mode = g_sr3_mode.load(std::memory_order_relaxed);
  if (!mode) return 0;
  if (!t_sr3_thread) t_sr3_thread = std::make_unique<Sr3Thread>();
  Sr3Thread& t = *t_sr3_thread;
  const uint32_t frame = g_sr3_frame.load(std::memory_order_relaxed);
  if (frame != t.frame) [[unlikely]] {
    const auto now = std::chrono::steady_clock::now();
    if (now - t.window_start >= std::chrono::seconds(5)) {
      Sr3Flush(t);
      t.window_start = now;
    }
    t.frames += t.frame ? frame - t.frame : 1;
    t.frame = frame;
  }
  Sr3Counters& c = t.c;
  ++c.drawables;
  // what the native path does not cover: a model mask, another lod; commands another mode owns; fire tracing
  if (ctx.r8.u32 != 0 || ctx.r7.u32 != 0) return ++c.no_args, 0;
  if (t_sdc_static_cmd || t_sdc_live_prologue || t_sdc_model || t_rage_shadow || FireTraceConfig().enabled ||
      !IsNativeMode())
    return ++c.no_modes, 0;
  t.fast.frame = frame;
  const RageGuestMem mem{base};
  quest_rage::FastBuild(mem, command, &t.fast, &t.out);
  const quest_rage::DrawList& head = t.out.head;
  if (t.out.fallback || !t.out.entry || head.status != quest_rage::Status::kOk ||
      head.empty != quest_rage::Empty::kNo || head.path != quest_rage::Path::kMaterial ||
      ctx.r3.u32 != head.drawable + quest_rage::off::kDrawableLodGroup || ctx.r4.u32 != head.shader_group ||
      ctx.r6.u32 != head.command.bucket)
    return ++c.no_fast, 0;
  ++c.eligible;
  t.entry_view = LoadU32(base, quest_rage::kCurrentView), t.entry_matrix = ctx.r5.u32;
  const uint32_t check = g_sr3_check.load(std::memory_order_relaxed);
  const bool live = (mode & 2u) != 0 && !(check && ++t.check_phase % check == 0);
  if (!live) {  // the guest runs; its leaf calls are recorded for Sr3DrawableEnd
    t.guest.clear();
    t_sr3_trace = &t.guest, t_sr3_trace_mute = 0;
    return 1;
  }
  // ---- natively: sub_828D41A8's body
  const PPCRegister r3 = ctx.r3, r4 = ctx.r4, r5 = ctx.r5, r6 = ctx.r6, r7 = ctx.r7, r8 = ctx.r8;
  const uint64_t lr = ctx.lr;
  Sr3ExecSink sink{ctx, base, mode & 56u};
  sink.Call(quest_sr3::kCallMatrix, t.entry_view, t.entry_matrix);
  const quest_rage::FastEntry& entry = *t.out.entry;
  const quest_rage::DrawList& proto = entry.proto;
  // The model hook's host scopes (sub_828C4338): the temporal instance of the model; the SDC item tags count
  // every model call, drawn or not.
  std::optional<temporal_host::Scope> model_scope;
  uint32_t next_model = 0;
  quest_sr3::DrawableCalls(t.out, sink, [&](uint32_t first, uint32_t) {
    const quest_rage::Draw& d = proto.draws[first];
    for (; next_model <= d.model_i && next_model < entry.model.size(); ++next_model) {
      if (!entry.model[next_model].model) continue;
      model_scope.reset();
      model_scope.emplace(temporal_host::kKeepMatrixPose, uint64_t(entry.model[next_model].model));
      if (t_sdc_tagged) quest_xr::SdcTagModel();
    }
    if (t_sdc_tagged) quest_xr::SdcTagGeometry(d.geometry_i);  // (the geometry hook's: sub_828C6620)
  });
  model_scope.reset();
  ++c.native, c.native_calls += sink.calls, c.native_draws += t.out.draws.size();
  ctx.r3 = r3, ctx.r4 = r4, ctx.r5 = r5, ctx.r6 = r6, ctx.r7 = r7, ctx.r8 = r8;
  ctx.lr = lr;
  return 2;
}

void Sr3DrawableEnd(uint8_t*) {
  t_sr3_trace = nullptr, t_sr3_trace_mute = 0;
  Sr3Thread& t = *t_sr3_thread;
  t.native.clear();
  quest_sr3::TraceSink sink{&t.native};
  sink.Call(quest_sr3::kCallMatrix, t.entry_view, t.entry_matrix);
  quest_sr3::DrawableCalls(t.out, sink, [](uint32_t, uint32_t) {});
  quest_sr3::TraceEqual(t.guest, t.native, &t.c.trace);
}
}  // namespace

void M53StaticNote(uint8_t* base);  // S1 census (quest/m53/m53_title.inc; off: one relaxed load)
void SmcOnPresent();  // SMALL OBJECTS (quest/smc/smc_title.inc): cvar / prop latch, small-cull line
void M53xStatic(uint8_t* base, uint32_t cmd);  // M53X observe (quest/m53/m53_exact_title.inc)
#include "hiz/hiz_title.inc"  // HIZ CENSUS (gta4_quest_hiz_census): HizCommand / HizDip / HizOnPresent
#include "hiz/hiz_cull_title.inc"  // HIZ CULL (gta4_quest_hiz_cull): HizCullCommand / Dip / OnPresent
#include "occl/occl_title.inc"     // OCCL 1224 (gta4_quest_occl): OcclCommand / NoteActors / OnPresent
#include "cabin/q3s_cabin_title.inc"  // Q3S CABIN census (debug.gta4.q3s_cabin; off: see q3s_cabin_exec.h)

// Q3S CABIN modes 4 / 5 (quest/cabin; off: one thread-local test per call): the render list's pass walk
// sub_821DAC40(r3 list, r4 pass, r5 bucket). Inside the G-buffer content builder (sub_8267D528) its first pass-0 walk
// runs once truncated to the own vehicle, then whole - the title builds the vehicle's commands twice (Q3sCabinWalk).
extern "C" void sub_821DAC40(PPCContext& ctx, uint8_t* base) {
  if (t_q3s_cabin_build.armed) [[unlikely]] {
    Q3sCabinWalk(ctx, base);
    return;
  }
  __imp__sub_821DAC40(ctx, base);
}

extern "C" void sub_821BB6D8(PPCContext& ctx, uint8_t* base) {
  M53StaticNote(base);
  // M53X (quest/m53/m53_exact_title.inc; gta4_quest_m53x, default 0 = one relaxed load): mode 1 observes the command
  // (dry late check / post list) and never skips it
  if (quest_m53x::g_on.load(std::memory_order_relaxed)) [[unlikely]] M53xStatic(base, ctx.r3.u32);
  // gta4_quest_sr3: the drawable hook inside this command takes the command's address from here
  struct Sr3CommandScope {
    Sr3CommandScope(uint32_t command) {
      if (g_sr3_mode.load(std::memory_order_relaxed)) [[unlikely]] t_sr3_cmd = command;
    }
    ~Sr3CommandScope() { t_sr3_cmd = 0; }
  } const sr3_scope(ctx.r3.u32);
  const uint32_t mode = g_sdc_mode.load(std::memory_order_relaxed);
  // (the SDC ceiling bits do not execute commands: nothing to compare with)
  const uint32_t rage_shadow = g_rage_shadow_mode.load(std::memory_order_relaxed);
  if (rage_shadow && !(mode & (quest_sdc::kModeSkipStatic | quest_sdc::kModeSkipAll))) [[unlikely]] {
    RageShadowCommand(ctx, base, rage_shadow, mode);
    return;
  }
  if (!mode) [[likely]] {
    // HIZ CULL (quest/hiz/hiz_cull_title.inc): decides; runs the guest call or (mode 2/3) skips it
    if (const uint32_t cull = g_hiz_cull.load(std::memory_order_relaxed); cull && !rage_shadow) [[unlikely]] {
      HizCullCommand(ctx, base, cull);
      return;
    }
    // OCCL 1224 (quest/occl/occl_title.inc): decides; runs the guest call or (mode 2) skips it
    if (const uint32_t occl = g_occl.load(std::memory_order_relaxed); occl && !rage_shadow) [[unlikely]] {
      OcclCommand(ctx, base, occl);
      return;
    }
    // HIZ CENSUS (quest/hiz/hiz_title.inc): records around the unchanged guest call
    if (const uint32_t hiz = g_hiz_period.load(std::memory_order_relaxed); hiz && !rage_shadow) [[unlikely]] {
      HizCommand(ctx, base, hiz);
      return;
    }
    __imp__sub_821BB6D8(ctx, base);
    return;
  }
  SdcCommand(ctx, base, mode);
}
#endif  // __ANDROID__

// Once per present: refresh the flags from the hot-reload cvars and log the
// statistics every ~5 s while they are on.
// SHORT FADE (quest/fade/fade_lut.h): the table the generated draw calls read; debug.gta4.fade_k is read about once a
// second.
extern "C" {
uint8_t gta4_quest_fade_lut[32][256];
uint32_t gta4_quest_fade_skipped;
}
static const bool g_quest_fade_filled = (quest_fade::Fill(gta4_quest_fade_lut, quest_fade::kDefault), true);
static void QuestFadeOnPresent() {
#if defined(__ANDROID__)
  static uint32_t n = 0;
  static int now = quest_fade::kDefault;
  if (n++ % 40) return;
  if (n % 400 == 1) {
    static uint32_t last = 0;
    const uint32_t sum = __atomic_load_n(&gta4_quest_fade_skipped, __ATOMIC_RELAXED);
    __android_log_print(ANDROID_LOG_INFO, "GTA4C", "short-fade: k %d, draw calls skipped %.1f/frame", now,
                        (sum - last) / 400.0);
    last = sum;
  }
  char text[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.fade_k", text);
  if (const int k = quest_fade::FromProp(text); k != now) quest_fade::Fill(gta4_quest_fade_lut, now = k);
#endif
}
void QuestStatsOnPresent(uint8_t* base) {
  QuestFadeOnPresent();
  namespace gp = gta4::gpu_pass;
#if defined(__ANDROID__)
  SmcOnPresent();  // SMALL OBJECTS (RDR1 port): latch, hysteresis clock, 5 s line (off: two cvar reads)
  const bool sdc_on = SdcOnPresent();  // SDC stage 0: needs the executing phase and the draw counters
  RageShadowOnPresent();               // The native static-draw reader's shadow (cvar latch, frame serial)
  Sr3OnPresent();                      // The native material path (cvar latch, frame serial)
  const bool hiz_cull_on = HizCullOnPresent();  // HIZ CULL: latch first (the census yields to it)
  bool hiz_on = HizOnPresent() || hiz_cull_on;  // HIZ CENSUS: cvar latch; needs the phase
  hiz_on |= OcclOnPresent();  // OCCL 1224: after both (it yields to them); needs the phase
  const bool q3s_cabin_on = Q3sCabinOnPresent();  // Q3S CABIN census: prop latch, line; needs the phase
#else
  const bool sdc_on = false;
  const bool hiz_on = false;
  const bool q3s_cabin_on = false;
#endif
  const bool phase_stats = REXCVAR_GET(gta4_quest_phase_stats);
  const bool size_stats = REXCVAR_GET(gta4_quest_size_stats);
  const bool shadow_stats = REXCVAR_GET(gta4_quest_shadow_stats);
  gp::quest_phase_stats.store(phase_stats || sdc_on, std::memory_order_relaxed);
  g_quest_size_stats.store(size_stats, std::memory_order_relaxed);
  g_quest_shadow_stats.store(shadow_stats, std::memory_order_relaxed);
  // The reflection source skip needs the executing list's phase too (and the radar
  // statistics, which only observe it).
  gp::quest_observe_phases.store(phase_stats || size_stats || shadow_stats || sdc_on || hiz_on || q3s_cabin_on ||
                                     REXCVAR_GET(gta4_quest_phase_skip_source) ||
                                     g_quest_build_skip_on.load(std::memory_order_relaxed) ||
                                     gp::quest_observe_extra.load(std::memory_order_relaxed),  // C3 HEAD SHADOW
                                 std::memory_order_relaxed);
  QuestRefreshNativeTraceArmed(phase_stats);
  static std::mutex mutex;
  static bool was_on = false, shadow_was_on = false;
  static uint32_t frames = 0;
  static std::chrono::steady_clock::time_point window_start{};
  if (!phase_stats && !size_stats && !shadow_stats) {
    if (was_on) {
      std::lock_guard lock(mutex);
      was_on = false;
      shadow_was_on = false;
    }
    return;
  }
  std::unique_lock lock(mutex, std::try_to_lock);
  if (!lock.owns_lock()) return;
  const auto now = std::chrono::steady_clock::now();
  if (!was_on || shadow_stats != shadow_was_on) {  // Fresh window: drop counts left from an earlier run.
    was_on = true;
    shadow_was_on = shadow_stats;
    QuestShadowStatsReset();
    if (shadow_stats) QuestShadowRefreshMargins();
    frames = 0;
    window_start = now;
    for (auto& row : gp::quest_phase_counts)
      for (auto& value : row) value.store(0, std::memory_order_relaxed);
    for (auto& group : g_quest_size_counts)
      for (auto& type : group)
        for (auto& value : type) value.store(0, std::memory_order_relaxed);
    for (auto& attribution : g_quest_lod_counts)
      for (auto& row : attribution)
        for (auto& value : row) value.store(0, std::memory_order_relaxed);
    g_quest_size_failures.store(0, std::memory_order_relaxed);
    return;
  }
  ++frames;
  if (shadow_stats) QuestShadowStatsFrame(base);
  if (now - window_start < std::chrono::seconds(5)) return;
  const double per = 1.0 / std::max<uint32_t>(frames, 1);
  if (shadow_stats) {
    QuestShadowStatsLog(base, frames);
    QuestShadowRefreshMargins();  // next window uses the current reuse cvars
  }
  if (phase_stats) {
    std::string body;
    double draws = 0, clears = 0, resolves = 0;
    for (uint32_t slot = 0; slot < gp::kQuestPhaseSlots; ++slot) {
      const uint32_t d = gp::quest_phase_counts[slot][gp::kQuestDraws].exchange(0);
      const uint32_t c = gp::quest_phase_counts[slot][gp::kQuestClears].exchange(0);
      const uint32_t r = gp::quest_phase_counts[slot][gp::kQuestResolves].exchange(0);
      if (!d && !c && !r) continue;
      draws += d;
      clears += c;
      resolves += r;
      body += fmt::format(" {}={:.1f}/{:.1f}/{:.1f}", QuestPhaseLabel(slot), d * per, c * per,
                          r * per);
    }
    QuestLogLong(fmt::format("phase-stats: frames={} total={:.1f}/{:.1f}/{:.1f} (draws/clears/"
                             "resolves per frame):",
                             frames, draws * per, clears * per, resolves * per)
                     .c_str(),
                 body);
  }
  if (size_stats) {
    for (uint32_t group = 0; group < kQuestSizePhaseGroups; ++group) {
      std::string body;
      std::array<double, kQuestSizeBuckets> totals{};
      for (uint32_t type = 0; type < kQuestSizeTypes; ++type) {
        std::array<uint32_t, kQuestSizeBuckets> n{};
        uint32_t sum = 0;
        for (uint32_t bucket = 0; bucket < kQuestSizeBuckets; ++bucket) {
          n[bucket] = g_quest_size_counts[group][type][bucket].exchange(0);
          sum += n[bucket];
          totals[bucket] += n[bucket];
        }
        if (!sum) continue;
        body += fmt::format(" t{}={:.1f}/{:.1f}/{:.1f}/{:.1f}/{:.1f}/{:.1f}", type, n[0] * per,
                            n[1] * per, n[2] * per, n[3] * per, n[4] * per, n[5] * per);
      }
      double all = 0;
      for (double value : totals) all += value;
      if (all <= 0) continue;
      const double focal =
          std::bit_cast<float>(g_quest_size_focal_bits[group].load(std::memory_order_relaxed));
      QuestLogLong(
          fmt::format("size-stats p{} frames={} focal={:.0f}px/rad={:.2f}px/deg accepted={:.1f} "
                      "below-4px={:.1f}% (per frame, buckets <2/2-4/4-8/8-16/16-32/>32 px):",
                      kQuestSizePhaseNames[group], frames, focal, focal * 3.14159265358979 / 180.0,
                      all * per, 100.0 * (totals[0] + totals[1]) / all)
              .c_str(),
          body);
    }
    if (const uint32_t failures = g_quest_size_failures.exchange(0))
      GTA4_QUEST_STATS_LOG(fmt::format("size-stats: unmeasured entities={:.1f}/frame", failures * per));
    std::string body;
    for (uint32_t attribution = 0; attribution < g_quest_lod_counts.size(); ++attribution) {
      for (uint32_t slot = 0; slot < gp::kQuestPhaseSlots; ++slot) {
        std::array<uint32_t, kQuestLodColumns> n{};
        uint32_t sum = 0;
        for (uint32_t column = 0; column < kQuestLodColumns; ++column) {
          n[column] = g_quest_lod_counts[attribution][slot][column].exchange(0);
          if (column < 4) sum += n[column];
        }
        if (!sum) continue;
        std::string label = QuestPhaseLabel(slot);
        if (attribution == 1 && slot != gp::kQuestPhaseSlots - 1) label[0] = 'v';
        body += fmt::format(
            " {}={:.1f}/{:.1f}/{:.1f}/{:.1f} fade={:.1f} forced={:.1f} nodraw={:.1f} "
            "null44={:.1f} null48={:.1f}",
            label, n[0] * per, n[1] * per, n[2] * per, n[3] * per, n[4] * per, n[5] * per,
            n[6] * per, n[7] * per, n[8] * per);
      }
    }
    QuestLogLong(fmt::format("lod-stats: frames={} (per frame, drawn LOD0/LOD1/LOD2/other; "
                             "p<id> executing list, v<id> last visibility phase on the thread):",
                             frames)
                     .c_str(),
                 body);
  }
  frames = 0;
  window_start = now;
}
}  // namespace

// T-hold slice 1, C0a / C0c (gta4_quest_thold_phase 1). COUNT ONLY, the T3 skip is not in slice 1. Hooks: sub_82524320
// (the BuildDrawList candidate of the shadow phase class, vtable 0x82023814, called only through the vtable),
// sub_82272428 / sub_822728D8 (a cascade's begin / end callbacks, called through pointers) and sub_82272240 (the
// finale candidate: a helper with three direct callers -- sub_82272F70 / sub_82272F88 / sub_82274708,
// gta4_recomp.11.cpp:22846 / 23086 / 26583 -- besides the pointer the pass hands to sub_825244F0; its calls are only
// counted by (LR, r6, r7), the pass is NOT closed by it). The pass time of a frame runs from its first cascade begin
// to its last cascade end; the ortho visibility tests in sub_821D6DD0 above. The cascade hooks also run for
// gta4_quest_shadow_census bit 8 (C0b: setter calls inside a cascade, g_thold_pass_open). Off: one relaxed load per
// call (two for the pass hooks). Guest code (the id getter) never runs under g_thold_phase_mutex. Line (logcat GTA4ND,
// every 150 frames):
//   m28-thold-phase w= frames= build_calls/f= build_us/f= cam= eq_global= eq_env= cam_none= pass_ms hold=..(n)
//   redraw=..(n) other=..(n) cascades/f= ortho_tests/f= cascade_ends= unmatched_end= rows_over= fin=LR:r6:r7:n/f,..
//   [phase vt=..(* = 0x82023814) s28= s32= s36= id= o60= ctx= calls/f= us= thr=present/other] ...
namespace {  // (the same unnamed namespace as TholdPhasePresent's declaration next to TholdOnPresent)
#if defined(__ANDROID__)
std::mutex g_thold_phase_mutex;
quest_thold::PhaseCensus g_thold_phase;
uint64_t g_thold_phase_window = 0;
int64_t g_thold_pass_t0 = 0, g_thold_pass_t1 = 0;  // this frame's first cascade begin / last cascade end
uint64_t g_thold_cascades_frame = 0;
GTA4_HOOK_COLD void TholdPhaseNoteBuild(PPCContext& ctx, uint8_t* base, uint32_t phase, uint64_t ns) {
  if (!phase) return;
  const uint32_t vtable = LoadU32(base, phase);
  const uint32_t v60 = LoadU32(base, phase + 60), context = LoadU32(base, phase + 2352);
  // the sun instance's camera: phase + 176 (the builder's viewport) vs kCurrentViewportGlobal vs the postfx env
  std::array<float, 16> cam{}, global{};
  bool cam_ok = false, global_ok = false;
  const bool sun = vtable == quest_thold::kSunVtable && v60 == 1 && context == 0xFFFFFFFFu;
  if (sun) {
    cam_ok = LoadFiniteGuestFloats(base, phase + 176 + kViewportViewInverseOffset, cam);
    const uint32_t viewport = LoadU32(base, kCurrentViewportGlobal);
    global_ok = viewport && LoadFiniteGuestFloats(base, viewport + kViewportViewInverseOffset, global);
  }
  float env_vi[16] = {};
  bool env_ok = false;
  if (sun && cam_ok) {
    std::lock_guard lock(g_thold_env_mutex);
    env_ok = g_thold_env.valid;
    std::memcpy(env_vi, g_thold_env.vi, sizeof(env_vi));
  }
  // a new instance: its slots and id first, outside the lock (the id getter is guest code)
  bool known = false;
  {
    std::lock_guard lock(g_thold_phase_mutex);
    for (const quest_thold::PhaseRow& r : g_thold_phase.rows) {
      if (!r.calls) break;
      if (r.phase == phase) {
        known = true;
        break;
      }
    }
  }
  quest_thold::PhaseRow fill;
  if (!known) {
    fill.vtable = vtable;
    fill.s28 = vtable ? LoadU32(base, vtable + 28) : 0;
    fill.s32 = vtable ? LoadU32(base, vtable + 32) : 0;
    fill.s36 = vtable ? LoadU32(base, vtable + 36) : 0;
    fill.id = QuestRenderPhaseId(ctx, base, phase);  // (saves and restores the context)
    fill.v60 = v60;
    fill.ctx = context;
  }
  std::lock_guard lock(g_thold_phase_mutex);
  auto& c = g_thold_phase;
  ++c.calls;
  c.build_ns += ns;
  bool fresh = false;
  quest_thold::PhaseRow& r = quest_thold::PhaseRowFor(c, phase, fresh);
  if (fresh) {
    // (known but evicted meanwhile by a window reset: the slots are re-read next call)
    r.vtable = fill.vtable;
    r.s28 = fill.s28;
    r.s32 = fill.s32;
    r.s36 = fill.s36;
    r.id = fill.id;
    r.v60 = fill.v60;
    r.ctx = fill.ctx;
  }
  ++r.calls;
  r.ns += ns;
  ++(t_m28_present_thread ? r.thread_present : r.thread_other);
  if (sun) {
    double d = 0;
    if (!cam_ok) {
      ++c.cam_none;
    } else {
      ++c.cam_n;
      if (global_ok && quest_thold::Pt0Same(cam.data(), global.data(), d)) ++c.cam_eq_global;
      if (env_ok && quest_thold::Pt0Same(cam.data(), env_vi, d)) ++c.cam_eq_env;
    }
  }
}
GTA4_HOOK_COLD void TholdPassBegin() {
  std::lock_guard lock(g_thold_phase_mutex);
  const int64_t now = TholdTitleNowNs();
  if (!g_thold_pass_t0) g_thold_pass_t0 = now;
  g_thold_pass_open.store(true, std::memory_order_relaxed);
  ++g_thold_cascades_frame;
}
GTA4_HOOK_COLD void TholdPassEnd() {
  std::lock_guard lock(g_thold_phase_mutex);
  if (g_thold_pass_open.load(std::memory_order_relaxed)) {
    g_thold_pass_open.store(false, std::memory_order_relaxed);
    g_thold_pass_t1 = TholdTitleNowNs();
    ++g_thold_phase.cascade_ends;
  } else {
    ++g_thold_phase.unmatched_end;
  }
}
GTA4_HOOK_COLD void TholdPhaseNoteFinale(uint32_t lr, uint32_t r6, uint32_t r7) {
  std::lock_guard lock(g_thold_phase_mutex);
  quest_thold::PhaseNoteFinale(g_thold_phase, lr, r6, r7);
}
GTA4_HOOK_COLD void TholdPhaseNoteOrtho() {
  std::lock_guard lock(g_thold_phase_mutex);
  ++g_thold_phase.ortho_tests;
}
// TholdOnPresent while the pass hooks run: census (gta4_quest_thold_phase) = the frame's pass time by the frame's
// T-hold verdict; always the reset of the frame's pass accumulators (C0b alone ran them up, and the first census
// window after it got a huge pass_ms).
void TholdPhasePresent(quest_thold::Verdict verdict, bool census) {
  std::string line;
  {
    std::lock_guard lock(g_thold_phase_mutex);
    auto& c = g_thold_phase;
    if (census) {
      ++c.frames;
      const int i = verdict == quest_thold::Verdict::kHold ? 0 : verdict == quest_thold::Verdict::kRedraw ? 1 : 2;
      if (g_thold_cascades_frame) {
        ++c.pass_frames[i];
        if (g_thold_pass_t1 > g_thold_pass_t0) c.pass_ns[i] += uint64_t(g_thold_pass_t1 - g_thold_pass_t0);
        c.cascades[i] += g_thold_cascades_frame;
      }
      if (c.frames >= quest_m28c::kLineFrames) {
        line = quest_thold::PhaseLine(++g_thold_phase_window, c);
        c = {};
      }
    }
    g_thold_pass_t0 = g_thold_pass_t1 = 0;
    g_thold_cascades_frame = 0;
  }
  if (!line.empty()) __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
}
#endif
}  // namespace

// T-hold T3 (pure logic quest/m28/m28_thold_t3.h, host test quest/m28/tests/m28_thold_t3_tests.cpp). On a frame the
// title HOLDS (gta4_quest_thold 1, t.state == kHold: exactly the frames T1 drops), the casters of the four sun
// cascades are not executed on the render (Present)
// thread: the draw-list items the entity virtual calls of sub_821DC630 allocated are hopped over by the unchanged
// executor sub_821BB2D0 (their head DLCs become call-DLCs 0x82001348 to the pure-blr stub sub_821BCF78 whose size
// covers the span). Everything else of the pass runs in its order: the phase begin, viewport, fill clears, the cascade
// begin / end callbacks sub_82272428 / sub_822728D8, the 'pre' / 'post' DLCs, sub_821DC630's own framing DLCs, the
// finale -- the render thread sees what it sees on a NIGHT frame (M9 culls every caster) today.
//   main thread  sub_82524320 (the sun instance: vtable 0x82023814, +60 == 1, +2352 == -1) -> t_t3_sun (saved and
//                restored around nested instances); sub_821DC630 (the cascade's render-list walk, r4 = the cascade)
//                records every sub_821BB3D8 allocation (TH -> QuestT3NoteAlloc) with a class: framing = LR inside
//                sub_821DC630, under its direct callees sub_821D7B58 / sub_821D9948 / sub_821D9B18 / sub_821DBA28
//                (scope hooks), or before its direct call of sub_821BCCB0 (the phase vfunc window); entity = the rest
//                (the entity virtual calls). The guest back chain is NOT used: the generated code drops the savegprlr
//                LR stores (`bl 0x829ff7xx` emits only ctx.lr). The record (with the fill's cascade bound) goes to
//                g_t3_ring.
//   decision     requirement 1: at the frame's first cascade begin AFTER its callback, when T1 has not
//                decided yet (its first shadow command, usually the callback's own clear, decides as without T3),
//                T1's TholdDecide runs there: the same function on the same thread with the same inputs, before any
//                caster. T3 never decides: it acts iff t.state == kHold (the T1 drop state).
//   render       after the begin callback's __imp__: the record of this cascade is matched (page, cursor <= 0x1000
//                bytes ahead, the DLC id distance to the executing begin DLC), the executor's stop id must lie past
//                the record (seg_split), every head and every landing header is re-validated against the record
//                (vtable, id, size: hdr_bad), then the hop heads are patched (all or nothing per cascade). The stub
//                accepts a token only when the executing DLC is that patch (address = page + cursor - size, our words)
//                and the hop's landing header is the expected one (land_bad: the immediate kill); on a hold frame with
//                shadow targets bound it opens T1's title window as the first skipped draw would. At the cascade end:
//                every hop must have run the stub (nop_missed), the heads are restored when still patched
//                (compare-and-restore); patches left by a cascade whose end never came = end_missing.
//   O-T3a        gta4_quest_thold_t3_audit K: every K-th hold frame is audited instead of skipped (1 = every hold
//                frame, nothing skipped): each span's head and the DLC after it become stub markers; the stub
//                snapshots W (VS / PS c56..c63, RT0..3 + DS, 0x831C2F54; info: the grc writer block), restores and
//                runs the original DLC. A hard W change across a span = audit_bad = the immediate session kill.
//                N7 (gta4_quest_thold_neg 7): the first span's begin snapshot is taken at the begin hook's ENTRY (the
//                callback's RT and the 'pre' write fall inside): neg_hit, audit_bad > 0, only that kill suppressed.
//                Audit frames also feed the vtable census (m28-thold-t3-vt) and, with _post, the leak tracker.
//   O-T3b        gta4_quest_thold_t3_post 1: kGatePostPass at the last cascade end (the record's cascade bound); the
//                first non-shadow draw of the Present thread hashes R (fixed state), S (fetch), P (decl / IB /
//                streams), C (constants) keyed by RT0 per frame kind: sa = skip vs the latest audit-hold frame (the
//                verdict), aa = audit vs audit (noise), ss, ns (N8 vs skip), rr. On audit frames the bytes the casters
//                left that are still there at that draw are counted (leak/f). N8 (neg 8): every 8th T3 hold frame, at
//                most 32 per latch, the last cascade's end callback (render-state reset) is not run.
//   fuse         hdr_bad after a match, nop_missed, hop_twice, end_missing, a marker never reached, skip_not_hold: 3
//                in 600 frames; audit_bad, land_bad, capture_in_hop: at once. Only the faults a negative control
//                caused itself are suppressed (N7's span, N9's injections). Killed: T3 is off at once for the rest of
//                the frame and the session (T1 untouched); line "m28-thold-t3 fuse: ...". N9 (neg 9): every 8th skip
//                cascade alternately a record id (hdr_bad) or a hop's expected landing (land_bad) corrupted in T3's
//                own copy (the guest stream is patched correctly or not at all).
// Off (gta4_quest_thold_t3 0, the default; read only while gta4_quest_thold != 0): nothing is recorded or written to
// guest memory; one relaxed load per call in sub_82524320 / sub_821DC630 / the scope hooks / the cascade callbacks /
// the stub, one in TH per allocation and per executor segment. Lines (GTA4CPU every 150 frames while armed):
// quest_t3::T3Line "m28-thold-t3 w= t3= audit= post= neg= frames= ... t3_killed= vt1=" and, after audit frames,
// quest_t3::CensusLine "m28-thold-t3-vt w= records= span= heads= framing= overlap= over=".
REXCVAR_DEFINE_UINT32(gta4_quest_thold_t3, 0, "GTA IV/Graphics/Shadows",
                      "T-hold T3: 1 = on frames the title holds (needs gta4_quest_thold 1) the sun cascades' "
                      "casters are not executed (their draw-list items are hopped over; framing, callbacks and state "
                      "resets run).")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_thold_t3_audit, 0, "GTA IV/Graphics/Shadows",
                      "T-hold T3 O-T3a: K = every K-th hold frame is audited (casters run, W compared across each "
                      "span) instead of skipped; 1 = every hold frame (nothing skipped); 0 = off")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_thold_t3_post, 0, "GTA IV/Graphics/Shadows",
                      "T-hold T3 O-T3b: 1 = hash the guest draw state at the first draw after the sun pass "
                      "(skip vs audit vs redraw match rates, the leak count on audit frames; works without T3 as the "
                      "control)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
#if defined(__ANDROID__)
std::atomic<uint32_t> g_t3_armed{0};    // quest_t3::Armed bits (latched at the Present; the cascade hooks)
std::atomic<bool> g_t3_stub_on{false};  // the stub hook counts hops / runs audit markers
std::atomic<uint64_t> g_t3_not_present{0}, g_t3_nop_natural{0};
uint8_t* g_t3_base = nullptr;  // (the Present thread: the leftover restore at the Present)
// main thread (the builder)
thread_local quest_t3::Collector t_t3c;
thread_local bool t_t3_sun = false;
std::mutex g_t3_ring_mutex;
quest_t3::Ring g_t3_ring;  // (g_t3_ring_mutex)
struct T3BuildCounters {
  std::atomic<uint64_t> lists{0}, list_ns{0}, unacc{0}, page{0}, overflow{0}, other{0}, odd{0};
  std::array<std::atomic<uint64_t>, quest_t3::kClasses> cls{};
};
T3BuildCounters g_t3_build;

// The post-pass draw state O-T3b hashes and the leak tracker follows: R | S | P | C, concatenated.
constexpr size_t kT3PostP = 4 + 4 + 4 + 64;  // vertex declaration, legacy declaration, index buffer, streams
constexpr std::array<size_t, quest_t3::kPClasses> kT3PostSize = {kReplayFixedStateSize, kReplayFetchStateSize,
                                                                 kT3PostP, kReplayShaderConstantsSize};
constexpr std::array<size_t, quest_t3::kPClasses> kT3PostOff = {
    0, kReplayFixedStateSize, kReplayFixedStateSize + kReplayFetchStateSize,
    kReplayFixedStateSize + kReplayFetchStateSize + kT3PostP};
constexpr size_t kT3PostTotal = kT3PostOff[quest_t3::kPC] + kReplayShaderConstantsSize;

struct T3Cascade {  // the Present thread: the patches of the cascade being executed
  int32_t cascade = -1;
  bool audit = false;
  bool last = false, last_known = false;  // the record's cascade bound says this is the frame's last cascade
  int32_t n9_land = -1;                   // N9: the patch whose expected landing T3 corrupted
  std::vector<quest_t3::Patch> patches;   // skip: one per hop; audit: span i = [2i] head marker, [2i + 1] end marker
  std::vector<uint8_t> done;              // 1 restored by the stub (audit), 2 hop executed
  std::vector<quest_t3::WSnap> span_w;
  std::vector<uint8_t> span_n7;
  uint32_t hops = 0, nop_seen = 0;
  void Clear() {
    cascade = -1;
    audit = last = last_known = false;
    n9_land = -1;
    patches.clear();
    done.clear();
    span_w.clear();
    span_n7.clear();
    hops = nop_seen = 0;
  }
};
struct T3State {  // the Present thread
  uint32_t t3 = 0, audit = 0, post = 0, neg = 0, armed = 0;
  quest_t3::Stats stats;
  quest_t3::Fuse fuse;
  bool fuse_said = false;
  uint64_t window = 0, frame_no = 0, hold_seq = 0, skip_seq = 0, n8_count = 0, n9_tick = 0, n9_mode = 0;
  uint32_t frame_cascades = 0, frame_skipped = 0;
  bool frame_first_seen = false, frame_decided = false, frame_patched = false, frame_audit = false;
  bool frame_neg8 = false, frame_n8_done = false;
  quest_t3::WSnap entry_w;  // N7
  bool entry_w_ok = false;
  T3Cascade cur;
  quest_t3::LeakTracker leak;
  std::vector<uint8_t> post_snap;
  quest_t3::Census census;
};
T3State g_t3;

inline bool T3SunPhase(uint8_t* base, uint32_t phase) {
  return phase && LoadU32(base, phase) == quest_thold::kSunVtable && LoadU32(base, phase + 60) == 1 &&
         LoadU32(base, phase + 2352) == 0xFFFFFFFFu;
}
uint32_t T3Device(uint8_t* base) {
  if (g_thold_title.present_device) return g_thold_title.present_device;
  const uint32_t slot = LoadU32(base, kVdGlobalDeviceImport);
  return slot ? LoadU32(base, slot) : 0;
}
void T3Bytes(uint8_t* base, uint32_t address, uint32_t size, std::vector<uint8_t>& out) {
  out.resize(size);
  if (address) std::memcpy(out.data(), GuestPointer(base, address), size);
  else std::fill(out.begin(), out.end(), uint8_t(0));
}
// W: the render-thread state casters must not change (hard), plus the grc writer block (info).
void T3ReadW(uint8_t* base, quest_t3::WSnap& w) {
  const uint32_t device = T3Device(base);
  constexpr uint32_t kC56 = 56 * 16, kEight = 8 * 16;
  T3Bytes(base, device ? device + kReplayShaderConstantsOffset + kC56 : 0, kEight, w.bytes[quest_t3::kWVs]);
  T3Bytes(base, device ? device + kReplayShaderConstantsOffset + 0x1000 + kC56 : 0, kEight, w.bytes[quest_t3::kWPs]);
  auto& rt = w.bytes[quest_t3::kWTargets];
  T3Bytes(base, device ? device + kRenderTargetBase * uint32_t(sizeof(uint32_t)) : 0, 16, rt);
  std::vector<uint8_t> ds;
  T3Bytes(base, device ? device + kDepthStencilOffset : 0, 4, ds);
  rt.insert(rt.end(), ds.begin(), ds.end());
  T3Bytes(base, quest_t3::kPreGlobal, 4, w.bytes[quest_t3::kWPre]);
  T3Bytes(base, 0x831C2D28u, 0x24, w.bytes[quest_t3::kWInfo]);  // sub_828C21D0 / 2290 / 2300's writer state
}
// The post-pass draw state (kT3PostOff / kT3PostSize; zeros without a device).
void T3PostState(uint8_t* base, uint32_t device, std::vector<uint8_t>& out) {
  out.assign(kT3PostTotal, 0);
  if (!device) return;
  uint8_t* o = out.data();
  std::memcpy(o + kT3PostOff[quest_t3::kPR], GuestPointer(base, device + kReplayFixedStateOffset),
              kReplayFixedStateSize);
  std::memcpy(o + kT3PostOff[quest_t3::kPS], GuestPointer(base, device + kReplayFetchStateOffset),
              kReplayFetchStateSize);
  uint8_t* p = o + kT3PostOff[quest_t3::kPP];
  std::memcpy(p, GuestPointer(base, device + kVertexDeclarationOffset), 4);
  std::memcpy(p + 4, GuestPointer(base, device + kLegacyVertexDeclarationOffset), 4);
  std::memcpy(p + 8, GuestPointer(base, device + kIndexBufferOffset), 4);
  std::memcpy(p + 12, GuestPointer(base, device + kStreamBufferBase), 64);
  std::memcpy(o + kT3PostOff[quest_t3::kPC], GuestPointer(base, device + kReplayShaderConstantsOffset),
              kReplayShaderConstantsSize);
}
// A T3 fault (3 in 600 frames). Never suppressed by a negative control's cvar alone: the faults a control injects
// itself go straight to fuse.Fault(frame, true) where they are made.
void T3Fault() { g_t3.fuse.Fault(g_t3.frame_no, false); }
std::array<uint32_t, 4> T3Read4(uint8_t* base, uint32_t a) {
  return {LoadU32(base, a), LoadU32(base, a + 4), LoadU32(base, a + 8), LoadU32(base, a + 12)};
}
void T3Write4(uint8_t* base, uint32_t a, const std::array<uint32_t, 4>& w) {
  for (uint32_t k = 0; k < 4; ++k) StoreU32(base, a + 4 * k, w[k]);
}
// Compare-and-restore: a head still carrying our words gets its original words back (never a reused page).
void T3Restore(uint8_t* base) {
  auto& c = g_t3.cur;
  for (size_t i = 0; i < c.patches.size(); ++i) {
    if (c.done[i] == 1) continue;
    const quest_t3::Patch& p = c.patches[i];
    if (base && T3Read4(base, p.addr) == p.now) T3Write4(base, p.addr, p.orig);
    else ++g_t3.stats.restore_stale;
  }
  c.Clear();
}
// Leftover patches (a cascade whose end never came): restored and counted as a fault.
void T3RestoreLeftover(uint8_t* base) {
  ++g_t3.stats.end_missing;
  T3Fault();
  T3Restore(base);
}
void T3Log() {
  auto& s = g_t3;
  s.stats.faults = s.fuse.faults;
  s.stats.suppressed = s.fuse.suppressed;
  s.stats.killed = s.fuse.killed;
  const std::string line = quest_t3::T3Line(++s.window, s.t3, s.audit, s.post, s.neg, s.stats);
  __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line.c_str());
  if (s.census.records) {
    const std::string vt = quest_t3::CensusLine(s.window, s.census);
    __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", vt.c_str());
    s.census.Clear();
  }
  const uint32_t vt1 = s.stats.vt1;
  s.stats = {};
  s.stats.vt1 = vt1;
}
// The next hold frame's O-T3a / N8 roles (the same expressions T3FrameDecide applies; T3RecordNeg predicts with them).
inline bool T3AuditNext(const T3State& s) {
  return (s.armed & quest_t3::kArmAudit) && s.audit && s.hold_seq % s.audit == 0;
}
inline bool T3N8Next(const T3State& s) {
  return (s.armed & quest_t3::kArmSkip) && s.neg == quest_t3::kNegLeak && !T3AuditNext(s) &&
         s.skip_seq % quest_t3::kNegLeakEvery == 0 && s.n8_count < quest_t3::kNegLeakMax;
}

// sub_821DC630 of a sun cascade on the builder thread: the record.
GTA4_HOOK_COLD void T3CollectList(PPCContext& ctx, uint8_t* base) {
  auto& c = t_t3c;
  const int32_t cascade = ctx.r4.s32;
  if (c.on || cascade < 0 || cascade > quest_t3::kMaxCascade) {
    __imp__sub_821DC630(ctx, base);
    return;
  }
  const int64_t t0 = TholdTitleNowNs();
  const uint32_t sel = LoadU32(base, quest_t3::kArena + quest_t3::kProdSel);
  const uint32_t page = sel < 2 ? LoadU32(base, quest_t3::kArena + sel * 4) : 0;
  c.Begin(cascade, page, sel, LoadU32(base, quest_t3::kArena + quest_t3::kProdCur),
          LoadU32(base, quest_t3::kIdCounter));
  c.rec.casc_end = LoadU32(base, quest_t3::kCascadeEndGlobal);  // (this thread's fill loop bound)
  __imp__sub_821DC630(ctx, base);
  c.Finish(LoadU32(base, quest_t3::kArena + quest_t3::kProdSel), LoadU32(base, quest_t3::kArena + quest_t3::kProdCur),
           LoadU32(base, quest_t3::kIdCounter), [base](uint32_t a) { return LoadU32(base, a); });
  const quest_t3::Record& r = c.rec;
  auto& b = g_t3_build;
  b.lists.fetch_add(1, std::memory_order_relaxed);
  if (r.flags & quest_t3::kRecUnaccounted) b.unacc.fetch_add(1, std::memory_order_relaxed);
  if (r.flags & quest_t3::kRecPage) b.page.fetch_add(1, std::memory_order_relaxed);
  if (r.flags & quest_t3::kRecOverflow) b.overflow.fetch_add(1, std::memory_order_relaxed);
  if (r.flags & (quest_t3::kRecEmpty | quest_t3::kRecCascade)) b.other.fetch_add(1, std::memory_order_relaxed);
  b.odd.fetch_add(r.n_odd, std::memory_order_relaxed);
  for (uint32_t k = 0; k < quest_t3::kClasses; ++k) b.cls[k].fetch_add(r.n_cls[k], std::memory_order_relaxed);
  std::unique_ptr<quest_t3::Record> out;
  {
    std::lock_guard lock(g_t3_ring_mutex);
    out = g_t3_ring.Fresh();
  }
  std::swap(*out, c.rec);  // (c.rec keeps a pooled record's capacity for the next list)
  {
    std::lock_guard lock(g_t3_ring_mutex);
    g_t3_ring.Push(std::move(out));
  }
  b.list_ns.fetch_add(uint64_t(TholdTitleNowNs() - t0), std::memory_order_relaxed);
}
// A direct callee of sub_821DC630 (LR inside it): its allocations are framing.
template <void (*Imp)(PPCContext&, uint8_t*)>
GTA4_HOOK_COLD void T3Scoped(PPCContext& ctx, uint8_t* base) {
  auto& c = t_t3c;
  if (!c.on || !quest_t3::InList(uint32_t(ctx.lr))) {
    Imp(ctx, base);
    return;
  }
  ++c.depth;
  Imp(ctx, base);
  --c.depth;
}

// The first cascade begin of the frame, before the callback: only N7's entry snapshot (the decision is after the
// callback, T3FrameDecide).
GTA4_HOOK_COLD void T3BeginEntry(uint8_t* base) {
  if (!t_m28_present_thread) {
    g_t3_not_present.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  auto& s = g_t3;
  if (!(s.armed & quest_t3::kArmSkip) || s.frame_first_seen) return;
  s.frame_first_seen = true;
  g_t3_base = base;
  // N7: W at the pass entry (the callback's RT and the 'pre' write fall inside), used if this frame is audited
  if ((s.armed & quest_t3::kArmAudit) && s.neg == quest_t3::kNegAudit && !NativeCaptureActive()) {
    T3ReadW(base, s.entry_w);
    s.entry_w_ok = true;
  }
}
// The frame's first cascade begin after its callback (requirement 1): T1's decision when T1 has not decided at
// a command of the callback; then the frame's O-T3a / N8 roles and the audit-frame trackers.
void T3FrameDecide() {
  auto& s = g_t3;
  s.frame_decided = true;
  auto& t = g_thold_title;
  if (t.decided) {
    ++s.stats.decided_before;
  } else if (t.owned) {
    t.device = t.present_device;
    TholdDecide(false);  // (the same call as TholdGateSlow's at the first shadow command)
    ++s.stats.decided_t3;
  }
  if (t.state != quest_thold::FrameState::kHold) {
    s.entry_w_ok = false;
    return;
  }
  s.frame_audit = T3AuditNext(s);
  s.frame_neg8 = T3N8Next(s);
  ++s.hold_seq;
  if (!s.frame_audit) ++s.skip_seq;
  if (!s.frame_audit) s.entry_w_ok = false;
  if (s.frame_audit && (s.armed & quest_t3::kArmPost)) s.leak.Start(kT3PostTotal);
}
// N9 / T1's record: the neg value the record carries (quest_t3::RecordNeg; TholdDecide).
uint32_t T3RecordNeg(uint32_t neg) { return quest_t3::RecordNeg(neg, T3N8Next(g_t3)); }

// After the begin callback: match the record, check the segment and the headers, patch (all or nothing).
GTA4_HOOK_COLD void T3BeginApply(uint8_t* base, int32_t cascade) {
  if (!t_m28_present_thread) return;
  auto& s = g_t3;
  if (!(s.armed & quest_t3::kArmSkip)) return;
  if (s.fuse.killed) {  // a kill inside the frame stops the next cascades at once
    ++s.stats.killed_skip;
    return;
  }
  if (NativeCaptureActive()) {
    ++s.stats.capture_active;
    return;
  }
  const int64_t t0 = TholdTitleNowNs();
  g_t3_base = base;
  if (!s.cur.patches.empty()) T3RestoreLeftover(base);
  s.cur.Clear();
  s.cur.cascade = cascade;
  if (!s.frame_decided) T3FrameDecide();
  ++s.frame_cascades;
  ++s.stats.cascades;
  if (!s.stats.vt1) s.stats.vt1 = LoadU32(base, quest_t3::kCallDlcVt + 4);
  // the executing begin call-DLC: the consumer cursor is already past it (16 bytes)
  quest_t3::BeginView v;
  v.cascade = cascade;
  const uint32_t sel = LoadU32(base, quest_t3::kArena + quest_t3::kConsSel);
  bool ok = sel < 2;
  if (ok) {
    v.page = LoadU32(base, quest_t3::kArena + sel * 4);
    v.cursor = LoadU32(base, quest_t3::kArena + quest_t3::kConsCur);
    const uint32_t b = v.page + v.cursor - 16;
    ok = v.page && v.cursor >= 16 && LoadU32(base, b) == quest_t3::kCallDlcVt &&
         LoadU32(base, b + 8) == quest_t3::kBeginFn && LoadU32(base, b + 12) == uint32_t(cascade);
    if (ok) v.begin_id = quest_t3::DlcId(LoadU32(base, b + 4));
  }
  if (!ok) {
    ++s.stats.begin_bad;
    return;
  }
  std::unique_ptr<quest_t3::Record> rec;
  uint32_t lead_over = UINT32_MAX;
  {
    std::lock_guard lock(g_t3_ring_mutex);
    rec = g_t3_ring.Take(v);  // (on redraw frames too: the ring stays in step)
    if (!rec) lead_over = g_t3_ring.LeadOver(v);
  }
  struct Recycle {
    std::unique_ptr<quest_t3::Record>& r;
    ~Recycle() {
      if (!r) return;
      std::lock_guard lock(g_t3_ring_mutex);
      g_t3_ring.Recycle(std::move(r));
    }
  } recycle{rec};
  auto& c = s.cur;
  if (rec) {
    ++s.stats.rec_take;
    s.stats.lead_max = std::max<uint64_t>(s.stats.lead_max, rec->cur_in - v.cursor);
    c.last_known = rec->casc_end != 0;
    c.last = c.last_known && cascade == int32_t(rec->casc_end) - 1;
  } else if (lead_over != UINT32_MAX) {
    ++s.stats.lead_over;
  }
  const bool hold = g_thold_title.state == quest_thold::FrameState::kHold;
  quest_t3::Plan plan;
  quest_t3::Seg seg = quest_t3::kSegUnknown;
  if (hold && rec && quest_t3::RecordUsable(*rec)) {
    plan = quest_t3::PlanHops(*rec);
    for (uint32_t k = 0; k < quest_t3::kAborts; ++k) s.stats.aborts[k] += plan.aborts[k];
    seg = quest_t3::SegmentCheck(quest_t3::t_exec.valid, quest_t3::t_exec.stop, v.begin_id, rec->c_out);
  }
  switch (quest_t3::ApplyVerdict(hold, rec.get(), seg, plan)) {
    case quest_t3::kApGo: break;
    case quest_t3::kApSyncMiss: ++s.stats.sync_miss; return;
    case quest_t3::kApSeg: ++(seg == quest_t3::kSegSplit ? s.stats.seg_split : s.stats.seg_unknown); return;
    default: return;  // not a hold frame; an unusable record (the builder counted why); no hops
  }
  c.audit = s.frame_audit;
  if (c.audit) s.census.Note(*rec, plan);
  // N9: every 8th skip cascade, alternately a record id (hdr_bad must fire, nothing patched) or one hop's expected
  // landing (land_bad must fire in the stub; the hop itself is correct) in T3's own copy
  bool n9_hdr = false, n9_land = false;
  if (!c.audit && s.neg == quest_t3::kNegInject && (s.n9_tick++ % quest_t3::kNegLeakEvery) == 0)
    ((s.n9_mode++ & 1u) ? n9_land : n9_hdr) = true;
  if (n9_hdr) {
    rec->allocs[plan.hops[0].head].id ^= 1u;
    ++s.stats.n9_hdr;
  }
  uint32_t spans = 0;
  if (!quest_t3::BuildPatches(*rec, plan, c.audit, [base](uint32_t a) { return T3Read4(base, a); }, c.patches,
                              &spans)) {
    ++s.stats.hdr_bad;
    if (n9_hdr) {
      ++s.stats.n9_hdr_hit;
      s.fuse.Fault(s.frame_no, true);  // (the control's own fault)
    } else {
      T3Fault();
    }
    return;
  }
  if (n9_land) {
    for (size_t i = 0; i < c.patches.size(); ++i) {
      if (!c.patches[i].land) continue;
      c.patches[i].land_w[1] ^= 1u << 18;
      c.n9_land = int32_t(i);
      ++s.stats.n9_land;
      break;
    }
  }
  c.done.assign(c.patches.size(), 0);
  for (const quest_t3::Patch& p : c.patches) T3Write4(base, p.addr, p.now);
  s.frame_patched = true;
  if (c.audit) {
    c.span_w.resize(spans);
    c.span_n7.assign(spans, 0);
    s.stats.audit_spans += spans;
  } else {
    c.hops = uint32_t(c.patches.size());
    ++s.frame_skipped;
    ++s.stats.casc_skip;
    s.stats.spans += plan.spans_ok;
    s.stats.hops += plan.hops.size();
    s.stats.ent_allocs += plan.ent_allocs;
    s.stats.ent_bytes += plan.ent_bytes;
  }
  s.stats.apply_ns += uint64_t(TholdTitleNowNs() - t0);
}

// A hop on a hold frame: the skipped casters' draws would have opened T1's title window when the shadow targets are
// bound (quest_m28c::TitleDrop: a draw sets open = shadow targets); a following clear / resolve is then dropped
// exactly as without T3.
void T3HopWindow(uint8_t* base) {
  auto& t = g_thold_title;
  if (t.state != quest_thold::FrameState::kHold || t.window.open) return;
  const uint32_t device = T3Device(base);
  if (!device) return;
  const uint32_t rt0 = LoadU32(base, device + kRenderTargetBase * uint32_t(sizeof(uint32_t)));
  const uint32_t ds = LoadU32(base, device + kDepthStencilOffset);
  if (!quest_m28c::ShadowTargets(rt0, ds, ds ? LoadU32(base, ds + 36) : 0)) return;
  t.window.open = true;
  ++g_t3.stats.win_open;
}
// The stub sub_821BCF78 reached with a token: a hop (nothing to do: it is a blr) or an audit marker (snapshot W,
// restore the DLC, run its original vt[1]; the executor already advanced past it). Only OUR patch executing now is
// accepted (quest_t3::CheckStub); anything else is a natural call of the blr (false: __imp__).
GTA4_HOOK_COLD bool T3Stub(PPCContext& ctx, uint8_t* base) {
  const uint32_t r3 = ctx.r3.u32;
  if (!t_m28_present_thread || !quest_t3::IsToken(r3)) {
    g_t3_nop_natural.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  auto& s = g_t3;
  auto& c = s.cur;
  const uint32_t i = quest_t3::TokIndex(r3);
  const quest_t3::TokenKind kind = quest_t3::TokKind(r3);
  const bool hop = kind == quest_t3::kTokHop;
  const bool begin = kind == quest_t3::kTokSpanBegin;
  const size_t pi = hop ? size_t(i) : 2 * size_t(i) + (begin ? 0 : 1);
  if (hop == c.audit || pi >= c.patches.size()) {
    ++s.stats.tok_foreign;
    return false;
  }
  quest_t3::Patch& p = c.patches[pi];
  const uint32_t sel = LoadU32(base, quest_t3::kArena + quest_t3::kConsSel);
  const uint32_t page = sel < 2 ? LoadU32(base, quest_t3::kArena + sel * 4) : 0;
  const quest_t3::StubSeen seen = quest_t3::CheckStub(p, page, LoadU32(base, quest_t3::kArena + quest_t3::kConsCur),
                                                      [base](uint32_t a) { return T3Read4(base, a); });
  if (seen == quest_t3::kStubForeign) {
    ++s.stats.tok_foreign;
    return false;
  }
  if (hop) {
    if (c.done[pi]) {  // the same hop executed twice: a re-run segment
      ++s.stats.hop_twice;
      T3Fault();
      return true;
    }
    c.done[pi] = 2;
    ++c.nop_seen;
    ++s.stats.nop_calls;
    if (seen == quest_t3::kStubLandBad) {
      ++s.stats.land_bad;
      if (c.n9_land == int32_t(pi)) {
        ++s.stats.n9_land_hit;
        s.fuse.Fault(s.frame_no, true);  // (the control's own fault)
      } else {
        s.fuse.Immediate(false);
      }
    }
    if (NativeCaptureActive()) {  // a cached list started inside the cascade would keep the hop
      ++s.stats.capture_in_hop;
      s.fuse.Immediate(false);
    }
    T3HopWindow(base);
    return true;
  }
  quest_t3::WSnap w;
  if (begin && s.entry_w_ok) {  // N7: the first span's begin W from the begin hook's entry
    w = std::move(s.entry_w);
    s.entry_w_ok = false;
    c.span_n7[i] = 1;
  } else {
    T3ReadW(base, w);
  }
  if (s.leak.on) {
    T3PostState(base, T3Device(base), s.post_snap);
    if (begin) s.leak.SpanBegin(s.post_snap);
    else s.leak.SpanEnd(s.post_snap);
  }
  if (begin) {
    c.span_w[i] = std::move(w);
  } else {
    const uint32_t diff = quest_t3::AuditDiff(c.span_w[i], w);
    if (diff >> quest_t3::kWInfo & 1u) ++s.stats.audit_info;
    for (uint32_t k = 0; k < quest_t3::kWClasses; ++k)
      if ((diff >> k & 1u) && quest_t3::kWHard[k]) ++s.stats.audit_bad[k];
    if (c.span_n7[i]) {
      ++(quest_t3::AuditHard(diff) ? s.stats.neg_hit : s.stats.neg_vacuous);
      if (quest_t3::AuditHard(diff)) s.fuse.Immediate(true);  // (the negative control's own fault: suppressed)
    } else if (quest_t3::AuditHard(diff)) {
      s.fuse.Immediate(false);
    }
  }
  T3Write4(base, p.addr, p.orig);
  c.done[pi] = 1;
  const uint32_t execute = LoadU32(base, p.orig[0] + 4);
  ctx.r3.u32 = p.addr;
  REX_CALL_INDIRECT_FUNC(execute);
  return true;
}

// Is this the frame's last sun cascade? The record's cascade bound (taken on the builder thread with this
// list); without a record (the O-T3b control arm, a sync miss) the live loop bound.
bool T3LastCascade(uint8_t* base, int32_t cascade) {
  const auto& c = g_t3.cur;
  if (c.cascade == cascade && c.last_known) return c.last;
  return cascade == int32_t(LoadU32(base, quest_t3::kCascadeEndGlobal)) - 1;
}
// N8: on every 8th T3 hold frame (at most kNegLeakMax per latch) the last cascade's end callback (the
// render-state reset) is not run.
GTA4_HOOK_COLD bool T3EndSkipN8(uint8_t* base, int32_t cascade) {
  auto& s = g_t3;
  if (!t_m28_present_thread || !s.frame_neg8 || !s.frame_skipped || s.frame_n8_done) return false;
  if (!(s.cur.cascade == cascade && s.cur.last_known && s.cur.last)) return false;
  (void)base;
  s.frame_n8_done = true;
  ++s.n8_count;
  ++s.stats.neg8_frames;
  return true;
}
// After the end callback: every hop ran, every audit marker was reached; restore; O-T3b's post-pass bit.
GTA4_HOOK_COLD void T3End(uint8_t* base, int32_t cascade) {
  if (!t_m28_present_thread) return;
  auto& s = g_t3;
  auto& c = s.cur;
  const bool last = T3LastCascade(base, cascade);
  if (c.cascade == cascade && !c.patches.empty()) {
    if (!c.audit && c.nop_seen != c.hops) {
      ++s.stats.nop_missed;
      T3Fault();
    }
    if (c.audit) {
      uint32_t miss = 0;
      for (uint8_t d : c.done) miss += d != 1;
      if (miss) {
        s.stats.audit_miss += miss;
        T3Fault();
      }
    }
    T3Restore(base);
  }
  if ((s.armed & quest_t3::kArmPost) && last) g_m28_sh_gate.fetch_or(kGatePostPass, std::memory_order_relaxed);
}
// O-T3b: the first non-shadow draw of the Present thread after the last sun cascade end (TholdGateSlow).
GTA4_HOOK_COLD void T3PostHash(uint8_t* base, uint32_t device) {
  auto& s = g_t3;
  T3PostState(base, device, s.post_snap);
  quest_t3::PostHash p;
  p.key = LoadU32(base, device + kRenderTargetBase * uint32_t(sizeof(uint32_t)));
  for (uint32_t k = 0; k < quest_t3::kPClasses; ++k)
    p.h[k] = quest_t3::Fnv(s.post_snap.data() + kT3PostOff[k], kT3PostSize[k]);
  const bool hold = g_thold_title.state == quest_thold::FrameState::kHold;
  const quest_t3::PostKind kind = !hold             ? quest_t3::kPkRedraw
                                  : s.frame_skipped ? (s.frame_n8_done ? quest_t3::kPkN8 : quest_t3::kPkSkip)
                                                    : quest_t3::kPkAudit;
  s.stats.post.Note(kind, p);
  if (s.leak.on && hold && s.frame_audit) {
    ++s.stats.leak_frames;
    for (uint32_t k = 0; k < quest_t3::kPClasses; ++k) {
      int64_t first = -1;
      s.stats.leak[k] += s.leak.Leaked(s.post_snap, kT3PostOff[k], kT3PostOff[k] + kT3PostSize[k], &first);
      if (k == quest_t3::kPR && first >= 0 && s.stats.leak_first_r < 0) s.stats.leak_first_r = first;
    }
  }
  s.leak.Stop();
}
// The Present, after the T-hold frame bookkeeping: this frame's counters, leftover patches, the fuse, the line.
void T3FrameEnd(uint8_t*) {
  auto& s = g_t3;
  if (!s.armed && s.cur.patches.empty()) [[likely]] return;
  if (!s.cur.patches.empty()) T3RestoreLeftover(g_t3_base);
  auto& st = s.stats;
  const bool hold = g_thold_title.state == quest_thold::FrameState::kHold;
  ++st.frames;
  if (s.armed) ++st.armed;
  if (hold) {
    ++st.hold;
    if (s.frame_skipped) ++st.hold_t3;
    if (s.frame_skipped && s.frame_skipped == s.frame_cascades) ++st.hold_full;
  }
  if (s.frame_patched && !hold) {
    ++st.skip_not_hold;
    T3Fault();
  }
  if (s.frame_audit && s.frame_patched) ++st.audit_frames;
  st.not_present += g_t3_not_present.exchange(0, std::memory_order_relaxed);
  st.nop_natural += g_t3_nop_natural.exchange(0, std::memory_order_relaxed);
  auto& b = g_t3_build;
  st.lists += b.lists.exchange(0, std::memory_order_relaxed);
  st.list_ns += b.list_ns.exchange(0, std::memory_order_relaxed);
  st.rec_unaccounted += b.unacc.exchange(0, std::memory_order_relaxed);
  st.rec_page += b.page.exchange(0, std::memory_order_relaxed);
  st.rec_overflow += b.overflow.exchange(0, std::memory_order_relaxed);
  st.rec_other += b.other.exchange(0, std::memory_order_relaxed);
  st.odd += b.odd.exchange(0, std::memory_order_relaxed);
  for (uint32_t k = 0; k < quest_t3::kClasses; ++k) st.alloc_cls[k] += b.cls[k].exchange(0, std::memory_order_relaxed);
  {
    std::lock_guard lock(g_t3_ring_mutex);
    st.rec_push += g_t3_ring.pushed;
    st.rec_over += g_t3_ring.over;
    g_t3_ring.pushed = g_t3_ring.over = 0;
  }
  ++s.frame_no;
  s.frame_cascades = s.frame_skipped = 0;
  s.frame_first_seen = s.frame_decided = s.frame_patched = s.frame_audit = false;
  s.frame_neg8 = s.frame_n8_done = false;
  s.entry_w_ok = false;
  s.leak.Stop();
  if (s.fuse.killed && !s.fuse_said) {
    s.fuse_said = true;
    char line[384];
    std::snprintf(line, sizeof(line),
                  "m28-thold-t3 fuse: faults=%llu suppressed=%llu hdr_bad=%llu nop_missed=%llu audit_miss=%llu "
                  "skip_not_hold=%llu audit_bad=%llu land_bad=%llu capture_in_hop=%llu end_missing=%llu "
                  "hop_twice=%llu t3_killed=1",
                  (unsigned long long)s.fuse.faults, (unsigned long long)s.fuse.suppressed,
                  (unsigned long long)st.hdr_bad, (unsigned long long)st.nop_missed,
                  (unsigned long long)st.audit_miss, (unsigned long long)st.skip_not_hold,
                  (unsigned long long)(st.audit_bad[0] + st.audit_bad[1] + st.audit_bad[2] + st.audit_bad[3]),
                  (unsigned long long)st.land_bad, (unsigned long long)st.capture_in_hop,
                  (unsigned long long)st.end_missing, (unsigned long long)st.hop_twice);
    __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line);
  }
  if (st.frames >= quest_m28c::kLineFrames) T3Log();
}
// The Present, after the T-hold switches: gta4_quest_thold_t3 / _audit / _post (read only while gta4_quest_thold is
// on); the fuse keeps T3 (not O-T3b) off for the session.
void T3Latch(uint32_t mode, uint32_t neg) {
  auto& s = g_t3;
  uint32_t t3 = 0, audit = 0, post = 0;
  if (mode) [[unlikely]] {
    t3 = REXCVAR_GET(gta4_quest_thold_t3);
    audit = REXCVAR_GET(gta4_quest_thold_t3_audit);
    post = REXCVAR_GET(gta4_quest_thold_t3_post);
  }
  if (s.fuse.killed) t3 = 0;
  const uint32_t armed = (t3 ? uint32_t(quest_t3::kArmSkip) : 0u) |
                         (t3 && audit ? uint32_t(quest_t3::kArmAudit) : 0u) |
                         (post ? uint32_t(quest_t3::kArmPost) : 0u);
  if (armed != s.armed || t3 != s.t3 || audit != s.audit || post != s.post || neg != s.neg) [[unlikely]] {
    if (s.stats.frames) T3Log();
    s.hold_seq = s.skip_seq = s.n8_count = s.n9_tick = s.n9_mode = 0;
    if (!(armed & quest_t3::kArmSkip)) {
      std::lock_guard lock(g_t3_ring_mutex);
      g_t3_ring.Drain();
    }
  }
  s.t3 = t3;
  s.audit = audit;
  s.post = post;
  s.neg = neg;
  s.armed = armed;
  g_t3_armed.store(armed, std::memory_order_relaxed);
  g_t3_stub_on.store((armed & quest_t3::kArmSkip) != 0, std::memory_order_relaxed);
  quest_t3::g_build_on.store((armed & quest_t3::kArmSkip) != 0, std::memory_order_relaxed);
}
#endif
}  // namespace

// The sun stagger phase 1 log-only census (gta4_quest_sun_stagger_log; its new hooks sub_82273280 /
// sub_821BED98 / sub_821D6A68 / sub_82271DE0 and the notes used by the hooks below).
#include "gta4_sun_stagger_log.inc"
// The held sun basis (gta4_quest_sun_stagger, default 0) and T-hold's side of it.
#include "gta4_sun_stagger.inc"
// Static / dynamic sun shadow layers - S1 census, arms, dumps (gta4_quest_m53_*, default 0).
#include "m53/m53_title.inc"
// split: static / dynamic sun atlas layers wired (gta4_quest_m53_split, default 0).
#include "m53/m53_split_title.inc"
#include "m53/m53_exact_title.inc"  // M53X exact split, observe (gta4_quest_m53x, default 0)
// SMALL OBJECTS: the RDR1 small-object cull in the visibility scan (gta4_quest_small_cull_px, default 0; the VR menu
// row SMALL OBJECTS sets it). Arm in sub_821D6DD0 below, act in sub_828BD310.
#include "smc/smc_title.inc"

// One sub_821BB3D8 call while quest_t3::g_build_on (TH): the builder thread's collector, if it is recording.
void QuestT3NoteAlloc(uint32_t lr, uint32_t req, uint32_t addr, uint32_t sel0, uint32_t cur0, uint32_t sel1,
                      uint32_t cur1, uint32_t counter0) {
#if defined(__ANDROID__)
  auto& c = t_t3c;
  if (!c.on) return;
  c.Note(quest_t3::Classify(lr, c.depth, c.in_head), req, addr, sel0, cur0, sel1, cur1, counter0);
#else
  (void)lr, (void)req, (void)addr, (void)sel0, (void)cur0, (void)sel1, (void)cur1, (void)counter0;
#endif
}

extern "C" void sub_82524320(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  // The sun instance's build records its cascades' render lists (sub_821DC630 below); a nested instance's flag is
  // restored on return
  const bool t3 = quest_t3::g_build_on.load(std::memory_order_relaxed);
  bool t3_sun_saved = false;
  if (t3) [[unlikely]] {
    t3_sun_saved = t_t3_sun;
    t_t3_sun = T3SunPhase(base, ctx.r3.u32);
  }
  if (g_thold_phase_on.load(std::memory_order_relaxed)) [[unlikely]] {
    const uint32_t phase = ctx.r3.u32;
    const int64_t t0 = TholdTitleNowNs();
    __imp__sub_82524320(ctx, base);
    TholdPhaseNoteBuild(ctx, base, phase, uint64_t(TholdTitleNowNs() - t0));
    if (t3) t_t3_sun = t3_sun_saved;
    return;
  }
  __imp__sub_82524320(ctx, base);
  if (t3) [[unlikely]] t_t3_sun = t3_sun_saved;
#else
  __imp__sub_82524320(ctx, base);
#endif
}

// The cascade's render-list walk (called by `bl` from sub_821FC538 only; this hook keeps the generated call on
// sub_821DC630, see tools/direct_calls.py).
extern "C" void sub_821DC630(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (quest_t3::g_build_on.load(std::memory_order_relaxed) && t_t3_sun) [[unlikely]] {
    T3CollectList(ctx, base);
    return;
  }
#endif
  __imp__sub_821DC630(ctx, base);
}
// T3 scope hooks: sub_821DC630's direct `bl` callees that allocate (framing when called from it).
extern "C" void sub_821D7B58(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (quest_t3::g_build_on.load(std::memory_order_relaxed)) [[unlikely]] {
    T3Scoped<__imp__sub_821D7B58>(ctx, base);
    return;
  }
#endif
  __imp__sub_821D7B58(ctx, base);
}
extern "C" void sub_821D9948(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (quest_t3::g_build_on.load(std::memory_order_relaxed)) [[unlikely]] {
    T3Scoped<__imp__sub_821D9948>(ctx, base);
    return;
  }
#endif
  __imp__sub_821D9948(ctx, base);
}
extern "C" void sub_821D9B18(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (quest_t3::g_build_on.load(std::memory_order_relaxed)) [[unlikely]] {
    T3Scoped<__imp__sub_821D9B18>(ctx, base);
    return;
  }
#endif
  __imp__sub_821D9B18(ctx, base);
}
extern "C" void sub_821DBA28(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (quest_t3::g_build_on.load(std::memory_order_relaxed)) [[unlikely]] {
    T3Scoped<__imp__sub_821DBA28>(ctx, base);
    return;
  }
#endif
  __imp__sub_821DBA28(ctx, base);
}
// sub_821DC630's direct call of sub_821BCCB0 closes the phase vfunc window (in_head).
extern "C" void sub_821BCCB0(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (quest_t3::g_build_on.load(std::memory_order_relaxed)) [[unlikely]] {
    if (t_t3c.on && quest_t3::InList(uint32_t(ctx.lr))) t_t3c.in_head = false;
  }
#endif
  __imp__sub_821BCCB0(ctx, base);
}
// The hop / audit stub (a pure blr, reached only through T3's patched call-DLCs; natural calls are counted,
// nop_natural / tok_foreign).
extern "C" void sub_821BCF78(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (g_t3_stub_on.load(std::memory_order_relaxed)) [[unlikely]] {
    if (T3Stub(ctx, base)) return;
  }
#endif
  __imp__sub_821BCF78(ctx, base);
}

extern "C" void sub_82272428(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  const uint32_t t3 = g_t3_armed.load(std::memory_order_relaxed);
  if (t3) [[unlikely]] T3BeginEntry(base);  // T3: N7's entry snapshot, BEFORE the callback
  if (TholdPassHooksOn()) [[unlikely]] TholdPassBegin();
  const int32_t cascade = ctx.r3.s32;
  const bool sst = g_sst_on.load(std::memory_order_relaxed);  // log only: U1 marks, U7
  if (sst) [[unlikely]] SstBeginEnter(cascade);
  // M53X observe (quest/m53/m53_exact_title.inc; off: one relaxed load): the walk at the frame's first begin
  // (before the callback), the view after it
  const bool m53x = quest_m53x::g_on.load(std::memory_order_relaxed) != 0;
  if (m53x) [[unlikely]] M53xBeginEntry(base, cascade);
  __imp__sub_82272428(ctx, base);
  if (m53x) [[unlikely]] M53xBeginExit(base, cascade);
  M53CascadeBegin(cascade);  // S1 census window, after the marks (off: one relaxed load)
  if (sst) [[unlikely]] SstBeginExit();
  if (t3) [[unlikely]] T3BeginApply(base, cascade);  // T3: the decision (req. 1) and the hops, AFTER the callback
  // The spread dry run counts this cascade's casters from here (after the marks)
  if (g_ssp_mode.load(std::memory_order_relaxed)) [[unlikely]] SspBegin(cascade);
  // The consumer basis still the one T-hold decided on (off: one relaxed load). After T3: T3FrameDecide may make
  // T-hold's decision here, and cascade 0 must be checked then too
  if (g_sstg_mode.load(std::memory_order_relaxed)) [[unlikely]] SstgPassCheck(base);
  // gta4_quest_car_blob, gta4_sun_stagger_log.inc: the frame's dropped casters go to the renderer at the first
  // cascade begin of the render frame (off: one relaxed load)
  if (g_cb_on.load(std::memory_order_relaxed) && !g_cb_emitted.load(std::memory_order_relaxed)) [[unlikely]]
    CarBlobEmit(base);
#else
  __imp__sub_82272428(ctx, base);
#endif
}

extern "C" void sub_822728D8(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  const uint32_t t3 = g_t3_armed.load(std::memory_order_relaxed);
  const int32_t cascade = ctx.r3.s32;
  const bool sst = g_sst_on.load(std::memory_order_relaxed);  // log only: U1, U7
  if (sst) [[unlikely]] SstEndEnter(cascade);
  if (g_ssp_mode.load(std::memory_order_relaxed)) [[unlikely]] SspEnd();
  if (M53HooksOn()) [[unlikely]] M53CascadeEnd(base);  // S1 census / dump basis (off: two loads)
  if (!(t3 && T3EndSkipN8(base, cascade))) __imp__sub_822728D8(ctx, base);  // (N8: the reset is not run)
  // M53X observe (quest/m53/m53_exact_title.inc; off: one relaxed load): the segment's last end closes it
  if (quest_m53x::g_on.load(std::memory_order_relaxed)) [[unlikely]] M53xEndExit(base, cascade);
  if (sst) [[unlikely]] SstEndExit();
  if (t3) [[unlikely]] T3End(base, cascade);
  if (TholdPassHooksOn()) [[unlikely]] TholdPassEnd();
#else
  __imp__sub_822728D8(ctx, base);
#endif
}

extern "C" void sub_82272240(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  if (g_thold_phase_on.load(std::memory_order_relaxed)) [[unlikely]]
    TholdPhaseNoteFinale(uint32_t(ctx.lr), ctx.r6.u32, ctx.r7.u32);
#endif
  __imp__sub_82272240(ctx, base);
}

// Post-hook of the visibility test (returns 0 = visible) for
// gta4_quest_size_stats and gta4_quest_shadow_stats; the result is never
// changed (every statistics call restores the context, r3 included).
extern "C" void sub_821D6DD0(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  // SMALL OBJECTS (quest/smc/smc_title.inc): armed for the exterior scan's per-phase test (sub_821D7DE0) and
  // sub_821D8848's two calls (interiors) in an enabled perspective phase; sub_828BD310 below acts on it. Disarmed on
  // every exit (scope guard). Off: one relaxed load (two with the call census switch).
  if (g_smc_lrc.load(std::memory_order_relaxed)) [[unlikely]] SmcLrcTest(ctx, base);
  const SmcArmGuard smc_arm(ctx);
  // T-hold C0c (gta4_quest_thold_phase): ortho (shadow) visibility tests per frame, count only.
  if (g_thold_phase_on.load(std::memory_order_relaxed)) [[unlikely]] {
    if (ctx.r4.u32 && LoadU32(base, ctx.r4.u32 + 60) == 1) TholdPhaseNoteOrtho();
  }
  // The entity whose bound the sun size cull sub_82271DE0 tests (U10 by class)
  const bool scs = g_scs_level.load(std::memory_order_relaxed) != 0 ||  // gta4_quest_shadow_moving
                   g_scs_flog.load(std::memory_order_relaxed);          // (or its log)
  t_scs_phase = scs ? ctx.r4.u32 : 0u;
  t_sst_entity = g_sst_on.load(std::memory_order_relaxed) || g_sfc_factor.load(std::memory_order_relaxed) > 0.0f || scs
                     ? ctx.r3.u32
                     : 0u;  // (hardening: never stale; A4 far-caster cull reads the entity type too)
  // Measurement arms (quest/m53/m53_title.inc; gta4_quest_m53_arm, default 0): the scan with the class filter; the size
  // / shadow statistics below do not run while an arm is on.
  if (const uint32_t m53_arm = M53Arm()) [[unlikely]] {
    M53Scan(ctx, base, m53_arm);
    return;
  } else if (const uint32_t m53_split = g_m53_split.load(std::memory_order_relaxed)) [[unlikely]] {
    // Split (quest/m53/m53_split_title.inc): the order count; mode 2 with a filtered plan word runs the scan with
    // the filter (refused at the planner while the size / shadow statistics are on)
    if (M53SplitScan(ctx, base, m53_split)) return;
  }
#endif
  const bool size_stats = g_quest_size_stats.load(std::memory_order_relaxed);
  const bool shadow_stats = g_quest_shadow_stats.load(std::memory_order_relaxed);
  if (!size_stats && !shadow_stats) {
    __imp__sub_821D6DD0(ctx, base);
    return;
  }
  const uint32_t entity = ctx.r3.u32;
  const uint32_t phase = ctx.r4.u32;
  __imp__sub_821D6DD0(ctx, base);
  const uint32_t phase_id = phase ? QuestRenderPhaseId(ctx, base, phase) : UINT32_MAX;
  const bool accepted = (ctx.r3.u32 & 0xFF) == 0;
  if (size_stats) {
    t_quest_visibility_phase = phase_id;  // LOD fallback attribution
    if (accepted) QuestCountAcceptedEntity(ctx, base, entity, phase, phase_id);
  }
  if (shadow_stats && phase && entity) {
    const bool ortho = LoadU32(base, phase + 60) == 1;  // the title's own branch test
    if (phase_id == 31 && !ortho) {
      if (const uint32_t previous = g_quest_shadow_p31_phase.load(std::memory_order_relaxed);
          previous != phase) {
        g_quest_shadow_p31_phase.store(phase, std::memory_order_relaxed);
        if (previous) g_quest_shadow_p31_switches.fetch_add(1, std::memory_order_relaxed);
        QuestShadowNoteP31(phase);
      }
      if (accepted) QuestCheckMainViewEntity(ctx, base, entity, phase);
    } else if (ortho && accepted) {
      if (phase_id == 21) {
        if (g_quest_shadow_p21_phase.load(std::memory_order_relaxed) != phase)
          g_quest_shadow_p21_phase.store(phase, std::memory_order_relaxed);
        QuestCountShadowCaster(ctx, base, entity, phase);
      } else {
        g_quest_shadow_counts[kQuestShadowOtherOrtho].fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
}

// ---- gta4_quest_phase_skip_build (game_side#1) ----
// Render-phase vtables (guest image, slot +28 BuildDrawList, +36 id getter):
//   0x820234AC id 17 water reflection: +28 sub_8244E688 (the generic builder
//     shared by phases 0-3, 6, 9, 10, 14, 15, 17, 23, 24, 34, 36), +32 sub_825210F0;
//   0x8202365C id 19 environment reflection: +28 sub_82522DB8, +32 sub_825225E8.
//   (sub_82522FE0 is phase 20, interior reflection: CAB256 below, gta4_quest_interior_refl_reuse.)
// A builder opens the list (CNewDrawListDC), sets the phase's targets and
// viewport, calls +32 (the reflection content: state DCs, clip plane, sky
// callbacks, the scanned render list via sub_821FC870, the mip/blur DC
// sub_82522C50 for 19), adds the resolves and closes the list. Nothing in it
// has to run on a frame that keeps the previous reflection:
// - the render list (phase+2344) is an index from a bump counter (sub_824F0C20)
//   that the scan fills; nothing requires the builder to consume it;
// - build-time globals are balanced inside the call (current phase -540, the
//   0x830329B0 flag and the entity +99 overrides of sub_82522160 for 19);
// - the 19 projection set at build (sub_828BE580, constant 90-degree fov) is
//   set again every frame by its other virtual sub_82522280 (projection and
//   camera), and its viewport DC is copied before +32 runs;
// - the executed DCs only write the phase's own targets (resolves, mips) and
//   draw state every list sets for itself (targets, viewport, clip plane on/off
//   pair, cached shader globals set to the same per-frame values by other phases);
// - the game itself omits such content on some frames (sub_825210F0 returns
//   without a render list or on its own global conditions, sub_82522FE0
//   returns before opening phase 20's list).
// The texture keeps the last refresh, as with the recorder interval today.
// Not proven (check on the headset, see the notes): the one-shot DC of sub_822AFBB0 (lighting
// restore, flag 0x82CF2621) moves to the next list that asks for it, and the sky callbacks
// sub_8229FBD0/sub_8229FC38 run once less (gta4_quest_phase_skip_build_check logs which phase
// emits that DC).
namespace {
constexpr uint32_t kQuestPhaseIdGetterWater = 0x821C6C28;        // li r3,17; blr
constexpr uint32_t kQuestPhaseIdGetterEnvironment = 0x821C6C38;  // li r3,19; blr

// CAB256 (quest/cab256/cab256_logic.h): phase 19's builder, only while INTERIOR REFL REUSE is on (main thread). A frame
// the interval keeps is refreshed anyway on an interior start (gate 0x830329B2 0 -> 1, the byte the builder itself
// reads), a new phase 20 object or a camera cut while the interior pass is on (the phase viewport's camera position,
// phase+176+0x70 as QuestLoadUnionFrustum reads it); the decision goes to phase 20's builder (the next call in this
// build frame: phase 19 is registered before phase 20 in sub_822D93E8, the render-side check below proves it). The
// token carries the frame's view serial (the camera hook, once per frame outside the build loop): phase 20 takes it
// only in the same frame (a stale token, or a reversed build order, makes phase 20 build: today's behaviour).
// The cut threshold scales with the measured time between two phase-19 calls (cb::CutThreshold: 2.5 m at >= 36 fps,
// 90 m/s * dt below), so a fast camera at 20-28 fps does not force a refresh on every frame.
quest_cab256::CutState g_cab_cut;  // main thread (the phase builders)
std::chrono::steady_clock::time_point g_cab_last_call{};  // main thread: the previous phase-19 decision
bool CabEnvironmentDecision(uint8_t* base, uint32_t phase, bool skip) {
  namespace cb = quest_cab256;
  const uint32_t camera = phase + cb::kViewport + cb::kViewportCamera;
  const float pos[3] = {float(QuestLoadF32(base, camera)), float(QuestLoadF32(base, camera + 4)),
                        float(QuestLoadF32(base, camera + 8))};
  const bool gate = LoadU8(base, cb::kInteriorGate) != 0;
  const auto now = std::chrono::steady_clock::now();
  const float dt = g_cab_last_call.time_since_epoch().count() == 0
                       ? 0.0f
                       : std::chrono::duration<float>(now - g_cab_last_call).count();
  g_cab_last_call = now;
  const uint32_t force = cb::ForceRefresh(g_cab_cut, true, pos, gate, cb::CutThreshold(dt));
  const bool kept = cb::SkipAfterForce(skip, force, g_cab_fault.load(std::memory_order_relaxed));
  if (skip && !kept) {
    for (uint32_t i = 0; i < 3; ++i)
      if (force & (1u << i)) g_cab_forced[i].fetch_add(1, std::memory_order_relaxed);
  }
  skip = kept;
  g_cab_token.store(cb::MakeToken(skip ? cb::kSkipped19 : cb::kBuilt19,
                                  gta4_vr_reflturn::g_view_serial.load(std::memory_order_relaxed)),
                    std::memory_order_relaxed);
  return skip;
}

// Phase builder entry (r3 = phase): true when this family's list is not built
// this frame. One relaxed load while the cvar is off.
bool QuestSkipReflectionBuild(PPCContext& ctx, uint8_t* base, uint32_t family) {
  if (!g_quest_build_skip_on.load(std::memory_order_relaxed)) return false;
  const uint32_t phase = ctx.r3.u32;
  const uint32_t vtable = phase ? LoadU32(base, phase) : 0;
  // The id getter at vtable+36 (QuestRenderPhaseId's slot) identifies the phase;
  // these getters return a constant, so the address is the id.
  if (!vtable || LoadU32(base, vtable + 36) != (family ? kQuestPhaseIdGetterEnvironment
                                                       : kQuestPhaseIdGetterWater)) {
    return false;
  }
  const uint32_t intervals = g_quest_build_skip_intervals.load(std::memory_order_relaxed);
  const uint32_t interval = family ? intervals >> 16 : intervals & 0xFFFF;
  // The recorder's rule (frame % interval != 0) on this family's build frames
  // (environment one frame later with gta4_quest_phase_skip_build_stagger).
  const uint32_t frame = g_quest_build_skip_frames[family].fetch_add(1, std::memory_order_relaxed) +
                         uint32_t(family && g_quest_build_skip_stagger.load(std::memory_order_relaxed));
  bool skip = interval > 1 && frame % interval != 0;
  if (!family && interval > 1 && g_quest_water_freeze.load(std::memory_order_relaxed)) [[unlikely]] {
    skip = true;
  } else if (!family && interval > 1) {
    // WATER REFL TURN (gta4_vr_refl_turn_logic.h): the water shader samples the capture at the pixel's CURRENT screen
    // position, so a kept capture turns with the head; build anyway once the rendered view turned more than the
    // threshold since the last water refresh (main thread: the camera hook published this frame's view). Only while
    // the recorder saw scene water lately (it drops the reflection of a frame without water anyway).
    static gta4_vr_reflturn::State turn_state;
    float f[3], u[3];
    const bool view = gta4_vr_reflturn::ReadView(f, u);
    float threshold = gta4_vr_reflturn::g_threshold_deg.load(std::memory_order_relaxed);
    if (skip && threshold > 0.0f && !quest_xr::WaterSeenRecently()) {
      threshold = 0.0f;
      g_quest_build_turn_nowater.fetch_add(1, std::memory_order_relaxed);
    }
    gta4_vr_reflturn::Why why;
    const bool keep = gta4_vr_reflturn::Keep(turn_state, skip, threshold, view, f, u, &why);
    if (skip && !keep) {
      skip = false;
      g_quest_build_turn_forced.fetch_add(1, std::memory_order_relaxed);
      quest_xr::TdgAdd(quest_tdg::kWaterForced, 1);
    }
  }
  // CAB256: INTERIOR REFL REUSE (off: one relaxed load; forced refreshes count as built)
  if (family && g_cab_on.load(std::memory_order_relaxed)) [[unlikely]] skip = CabEnvironmentDecision(base, phase, skip);
  g_quest_build_skip_counts[family][skip].fetch_add(1, std::memory_order_relaxed);
  if (skip) g_quest_build_skip_pending[family].fetch_add(1, std::memory_order_relaxed);
  quest_xr::TdgAdd(family ? (skip ? quest_tdg::kEnvSkipped : quest_tdg::kEnvBuilt)
                          : (skip ? quest_tdg::kWaterSkipped : quest_tdg::kWaterBuilt),
                   1);
  return skip;
}

// gta4_quest_phase_skip_build_check: which build phase emitted the one-shot
// lighting DC of sub_822AFBB0, logged every ~5 s (render thread, at present).
void QuestLightingDcOnPresent(bool check) {
  static bool was_on = false;
  static uint32_t frames = 0, emitted_frames = 0;
  static std::array<uint32_t, gta4::gpu_pass::kQuestPhaseSlots> by_phase{};
  static std::chrono::steady_clock::time_point window_start{};
  if (!check) {
    was_on = false;
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (!was_on) {
    was_on = true;
    frames = emitted_frames = 0;
    by_phase = {};
    window_start = now;
    for (auto& value : g_quest_lighting_dc_phase) value.store(0, std::memory_order_relaxed);
    return;
  }
  ++frames;
  uint32_t emitted = 0;
  for (uint32_t slot = 0; slot < by_phase.size(); ++slot) {
    const uint32_t n = g_quest_lighting_dc_phase[slot].exchange(0, std::memory_order_relaxed);
    by_phase[slot] += n;
    emitted += n;
  }
  emitted_frames += emitted != 0;
  if (now - window_start < std::chrono::seconds(5)) return;
  std::string body;
  for (uint32_t slot = 0; slot < by_phase.size(); ++slot) {
    if (!by_phase[slot]) continue;
    body += slot == by_phase.size() - 1 ? fmt::format(" p?={}", by_phase[slot])
                                         : fmt::format(" p{}={}", slot, by_phase[slot]);
  }
  GTA4_QUEST_STATS_LOG(fmt::format(
      "phase-skip-build-check: lighting-dc frames={} emitted-frames={} build={} by phase:{}", frames,
      emitted_frames, g_quest_build_skip_on.load(std::memory_order_relaxed) ? "skip" : "full", body));
  frames = emitted_frames = 0;
  by_phase = {};
  window_start = now;
}

// CAB256 (quest/cab256/cab256_logic.h): once per present while the build skip is on (render thread). Pairs the phase 20
// lists that executed with the frame's environment tag; every ~5 s (with the phase-skip-build line) one line, ON or
// OFF (OFF = the A/B base: there kept frames still carry phase 20's list, which the recorder drops):
//   interior-refl-reuse: on= fault= frames= calls built= reused= gate-off= other-id= forced cut= gate= object=
//     stale-token= kept= kept-with-p20= refresh= refresh-with-p20= lone-p20= pending= pending-min=
// ON: kept-with-p20 must stay 0 and pending must come down to <= 2 within every window (cb::Judge; a judged window
// failing either = the pairing failed: the lever latches itself off, line "interior-refl-reuse: FALLBACK", until the
// cvar goes off and on again). pending = phase 20 reuses (main thread, +1) not absorbed by a kept present (-1 here): a
// reuse whose present was not kept (a stale token, a misaligned / replayed phase 19 list) never comes down.
struct CabPresentState {
  quest_cab256::Window window;
  bool was_on = false, first_window = true;
};
CabPresentState g_cab_present;  // render thread
// A fresh, unjudged window: on every switch of g_cab_on seen here, and whenever QuestBuildSkipOnPresent starts a fresh
// build-skip window (CabNotePresent is not called while the build skip is off; lists of the other state in flight).
void CabResetWindow(bool on) {
  g_cab_present.was_on = on;
  g_cab_present.first_window = true;
  g_cab_present.window = {};
  for (auto& value : g_cab_calls) value.store(0, std::memory_order_relaxed);
  for (auto& value : g_cab_forced) value.store(0, std::memory_order_relaxed);
  g_cab_stale.store(0, std::memory_order_relaxed);
  g_cab_pending.store(0, std::memory_order_relaxed);
}
void CabNotePresent(uint32_t build_tag, uint32_t seen, bool line) {
  namespace cb = quest_cab256;
  const bool on = g_cab_on.load(std::memory_order_relaxed);
  if (on != g_cab_present.was_on) CabResetWindow(on);
  const bool kept = (build_tag & kQuestSourceSkipEnvironment) != 0;
  if (kept && g_cab_pending.load(std::memory_order_relaxed))
    g_cab_pending.fetch_sub(1, std::memory_order_relaxed);
  cb::NotePresent(g_cab_present.window, (build_tag & kQuestSourceSkipValid) != 0, kept, cb::Seen19(seen),
                  cb::Seen20(seen), g_cab_pending.load(std::memory_order_relaxed));
  if (!line) return;
  auto& window = g_cab_present.window;
  const uint32_t why = cb::Judge(window, on, g_cab_present.first_window);
  if (why && !g_cab_fault.exchange(true, std::memory_order_relaxed)) {
    GTA4_QUEST_STATS_LOG(fmt::format(
        "interior-refl-reuse: FALLBACK why={}{} kept-with-p20={} in {} kept frames, pending-min={} in {} frames: the "
        "lever stays off until gta4_quest_interior_refl_reuse goes off and on again",
        (why & cb::kWhyKept) ? " p20-on-kept" : "", (why & cb::kWhyPending) ? " reuse-not-kept" : "",
        window.kept_with_p20, window.kept, window.pending_min, window.frames));
  }
  std::array<uint32_t, 4> calls{};
  std::array<uint32_t, 3> forced{};
  for (size_t i = 0; i < calls.size(); ++i) calls[i] = g_cab_calls[i].exchange(0, std::memory_order_relaxed);
  for (size_t i = 0; i < forced.size(); ++i) forced[i] = g_cab_forced[i].exchange(0, std::memory_order_relaxed);
  GTA4_QUEST_STATS_LOG(fmt::format(
      "interior-refl-reuse: on={} fault={} frames={}{} calls built={} reused={} gate-off={} other-id={} forced cut={} "
      "gate={} object={} stale-token={} kept={} kept-with-p20={} refresh={} refresh-with-p20={} lone-p20={} pending={} "
      "pending-min={}",
      on ? 1 : 0, g_cab_fault.load(std::memory_order_relaxed) ? 1 : 0, window.frames,
      g_cab_present.first_window ? " (first window, not judged)" : "", calls[0], calls[1], calls[2], calls[3],
      forced[0], forced[1], forced[2], g_cab_stale.exchange(0, std::memory_order_relaxed), window.kept,
      window.kept_with_p20, window.refresh, window.refresh_with_p20, window.lone_p20,
      g_cab_pending.load(std::memory_order_relaxed), window.pending_min));
  window = {};
  g_cab_present.first_window = false;
}

// Once per present (render thread, from QuestSourceSkipOnPresent): refresh the
// build-side flags and intervals, tag the frame, check the cadence of the
// executed lists and log every ~5 s while on. Returns whether the build skip
// is on. build_tag: kQuestSourceSkipValid plus the bit of each family with
// interval > 1 that executed nothing this frame (a kept frame); 0 on the first
// present after enabling (observation starts at the end of that present).
// Validation ("mismatches"): a window whose built and executed list counts
// differ by more than the pipeline depth (2), not judged in the first window
// after enabling. "doubles" (two lists of a family in one present: two
// refreshes, or a cached/replayed list) are shown apart, informational.
bool QuestBuildSkipOnPresent(uint32_t& build_tag) {
  namespace gp = gta4::gpu_pass;
  const bool on = REXCVAR_GET(gta4_quest_phase_skip_build);
  const bool check = REXCVAR_GET(gta4_quest_phase_skip_build_check);
  g_quest_build_check.store(check, std::memory_order_relaxed);
  g_quest_build_check_outside.store(check && on, std::memory_order_relaxed);
  QuestLightingDcOnPresent(check);
  static bool was_on = false, first_window = false;
  static uint32_t frames = 0;
  static std::array<uint32_t, 2> executed{}, doubles{}, kept{}, absent{};
  static std::array<std::array<uint32_t, 3>, 2> outside{};
  static std::chrono::steady_clock::time_point window_start{};
  build_tag = 0;
  if (on) {
    const uint32_t water = rex::cvar::Query<uint32_t>("gta4_native_water_reflection_interval");
    const uint32_t environment =
        rex::cvar::Query<uint32_t>("gta4_native_environment_reflection_interval");
    // The menu's interval as chosen: no slower refresh under load.
    const auto cadence = [](uint32_t interval) { return std::min<uint32_t>(interval, 0xFFFF); };
    g_quest_build_skip_intervals.store(
        cadence(water) | (cadence(environment) << 16),
        std::memory_order_relaxed);
    g_quest_build_skip_stagger.store(REXCVAR_GET(gta4_quest_phase_skip_build_stagger),
                                     std::memory_order_relaxed);
    // WATER REFL TURN v2: VR menu GRAPHICS > WATER REFL TURN (water_turn2: the rebuild threshold of the row, default
    // WARP+REBUILD = 10 deg; WARP = none) or the prop debug.gta4.water_refl_turn <deg> (0 = off; wins when set),
    // re-read every 500 ms. (The warp itself: the recorder, quest/water/water_warp.inc.)
    static auto next_turn_read = std::chrono::steady_clock::time_point{};
    const auto turn_now = std::chrono::steady_clock::now();
    if (turn_now >= next_turn_read) {
      next_turn_read = turn_now + std::chrono::milliseconds(500);
      const float menu = gta4_vr_reflturn::ThresholdFromRow(
          quest_xr::menu::Setting(gta4_vr_reflturn::kMenuKey, gta4_vr_reflturn::kRowDefault));
      char text[PROP_VALUE_MAX] = {};
      const bool have = __system_property_get("debug.gta4.water_refl_turn", text) > 0;
      gta4_vr_reflturn::g_threshold_deg.store(
          gta4_vr_reflturn::ThresholdFromProp(have, have ? std::strtof(text, nullptr) : 0.0f,
              menu),
          std::memory_order_relaxed);
      char freeze[PROP_VALUE_MAX] = {};
      g_quest_water_freeze.store(__system_property_get("debug.gta4.water_freeze", freeze) > 0 && std::atoi(freeze) == 1,
                                 std::memory_order_relaxed);
    }
  }
  g_quest_build_skip_on.store(on, std::memory_order_relaxed);
  gp::quest_count_reflection_lists.store(on, std::memory_order_relaxed);
  // CAB256: INTERIOR REFL REUSE needs the build skip (phase 19's decision). Off: the fault latch and the token clear (a
  // token is written only while on, so a switch on never meets a stale phase-19 decision).
  const bool cab = REXCVAR_GET(gta4_quest_interior_refl_reuse);
  if (!cab) g_cab_fault.store(false, std::memory_order_relaxed);
  if (!cab || !on) g_cab_token.store(quest_cab256::kNoToken, std::memory_order_relaxed);
  g_cab_on.store(cab && on, std::memory_order_relaxed);
  if (!on) {
    was_on = false;
    for (auto& value : g_quest_build_skip_pending) value.store(0, std::memory_order_relaxed);
    return false;
  }
  const auto now = std::chrono::steady_clock::now();
  if (!was_on) {  // Fresh window: drop counts left from an earlier run.
    was_on = true;
    first_window = true;
    frames = 0;
    executed = {};
    doubles = {};
    kept = {};
    absent = {};
    outside = {};
    window_start = now;
    gp::quest_reflection_lists_seen.store(0, std::memory_order_relaxed);
    for (auto& value : gp::quest_reflection_lists_executed) value.store(0, std::memory_order_relaxed);
    for (auto& family : g_quest_build_skip_counts)
      for (auto& value : family) value.store(0, std::memory_order_relaxed);
    for (auto& family : g_quest_build_outside_pending)
      for (auto& value : family) value.store(0, std::memory_order_relaxed);
    // CAB256: its window restarts with the build skip's (a skip-off / skip-on with the cvar on is no switch of g_cab_on
    // that CabNotePresent could see; the phase-19 skips of this present's store race with g_cab_on's: not judged)
    CabResetWindow(g_cab_on.load(std::memory_order_relaxed));
    return true;
  }
  ++frames;
  const uint32_t intervals = g_quest_build_skip_intervals.load(std::memory_order_relaxed);
  const uint32_t seen = gp::quest_reflection_lists_seen.exchange(0, std::memory_order_relaxed);
  build_tag = kQuestSourceSkipValid;
  for (uint32_t family = 0; family < 2; ++family) {
    const uint32_t n = gp::quest_reflection_lists_executed[family].exchange(0, std::memory_order_relaxed);
    executed[family] += n;
    if (n > 1) ++doubles[family];
    // Kept frame: this family executed nothing and the build side skipped a
    // list not yet matched to a present. A frame without the list that the
    // game itself left out ("absent") is not tagged (nothing dropped).
    bool kept_frame = false;
    if (!(seen & (1u << family))) {
      if (g_quest_build_skip_pending[family].load(std::memory_order_relaxed)) {
        g_quest_build_skip_pending[family].fetch_sub(1, std::memory_order_relaxed);
        kept_frame = true;
        build_tag |= family ? kQuestSourceSkipEnvironment : kQuestSourceSkipWater;
        ++kept[family];
      } else {
        ++absent[family];
      }
    }
    for (uint32_t kind = 0; kind < 3; ++kind) {
      const uint32_t hits = g_quest_build_outside_pending[family][kind].exchange(0, std::memory_order_relaxed);
      if (kept_frame) outside[family][kind] += hits;
    }
  }
  CabNotePresent(build_tag, seen, now - window_start >= std::chrono::seconds(5));  // CAB256 (its own line)
  if (now - window_start < std::chrono::seconds(5)) return true;
  const double per = 1.0 / std::max<uint32_t>(frames, 1);
  std::string body;
  uint32_t mismatches = 0;
  for (uint32_t family = 0; family < 2; ++family) {
    const uint32_t built = g_quest_build_skip_counts[family][0].exchange(0, std::memory_order_relaxed);
    const uint32_t skipped = g_quest_build_skip_counts[family][1].exchange(0, std::memory_order_relaxed);
    // Within the pipeline depth (2 lists in flight); skips never matched to a
    // kept present also count.
    const uint32_t pending = g_quest_build_skip_pending[family].load(std::memory_order_relaxed);
    const uint32_t lost = uint32_t(!first_window && (built > executed[family] + 2 ||
                                                     executed[family] > built + 2 || pending > 2));
    mismatches += lost;
    body += fmt::format(" {}(interval {}) built={:.2f} skipped={:.2f} executed={:.2f} kept={:.2f} "
                        "absent={} pending={} doubles={} built!=executed={}",
                        family ? "environment" : "water",
                        family ? intervals >> 16 : intervals & 0xFFFF, built * per, skipped * per,
                        executed[family] * per, kept[family] * per, absent[family], pending,
                        doubles[family], lost);
    if (!family) {  // WATER REFL TURN: forced builds (in built) and keeps without scene water lately
      body += fmt::format(" turn-forced={:.2f} turn-nowater={:.2f} turn-deg={:.1f}",
                          g_quest_build_turn_forced.exchange(0, std::memory_order_relaxed) * per,
                          g_quest_build_turn_nowater.exchange(0, std::memory_order_relaxed) * per,
                          gta4_vr_reflturn::g_threshold_deg.load(std::memory_order_relaxed));
    }
    if (g_quest_build_check_outside.load(std::memory_order_relaxed)) {
      body += fmt::format(" outside={}/{}/{}", outside[family][0], outside[family][1],
                          outside[family][2]);
    }
  }
  GTA4_QUEST_STATS_LOG(fmt::format("phase-skip-build: frames={} mismatches={}{} (lists per frame; "
                                   "outside=draws/clears/resolves on kept frames):{}",
                                   frames, mismatches, first_window ? " (first window, not judged)" : "",
                                   body));
  first_window = false;
  frames = 0;
  executed = {};
  doubles = {};
  kept = {};
  absent = {};
  outside = {};
  window_start = now;
  return true;
}
}  // namespace

// The two reflection BuildDrawList virtuals (see above). Off, or any other
// phase: the original builder, unchanged.
extern "C" void sub_8244E688(PPCContext& ctx, uint8_t* base) {
  if (QuestSkipReflectionBuild(ctx, base, 0)) return;
  __imp__sub_8244E688(ctx, base);
}

extern "C" void sub_82522DB8(PPCContext& ctx, uint8_t* base) {
  if (QuestSkipReflectionBuild(ctx, base, 1)) return;
  __imp__sub_82522DB8(ctx, base);
}

// CAB256 (quest/cab256/cab256_logic.h): phase 20's BuildDrawList (interior reflection, vtable 0x820236A4 +28; it
// returns at once while the gate byte 0x830329B2 is 0). While INTERIOR REFL REUSE is on it is not run on a frame whose
// phase 19 list was not built (this build frame's token): the same REFLECTION_MAP whose draws / clears / resolves the
// recorder drops on that kept frame today. Everything the builder does is local to its list (-540(0x82FF0000) set and
// restored, the list's own targets / viewport, +32's 0x830329B0/B1 set and cleared, the scanned render list phase+2344
// is refilled by the scan sub_82521FF0 every frame whether consumed or not), as for phase 19 above. Off / fault / not
// phase 20 / gate off / a new object / no fresh phase-19 skip: the original.
namespace {
uint32_t g_cab_last_phase = 0;  // main thread
bool CabSkipInterior(PPCContext& ctx, uint8_t* base) {
  namespace cb = quest_cab256;
  const uint64_t raw = g_cab_token.exchange(cb::kNoToken, std::memory_order_relaxed);
  const uint32_t token = cb::TokenDecision(raw, gta4_vr_reflturn::g_view_serial.load(std::memory_order_relaxed));
  if (uint32_t(raw & 3u) == cb::kSkipped19 && token != cb::kSkipped19)
    g_cab_stale.fetch_add(1, std::memory_order_relaxed);  // a skip of an earlier frame: phase 20 builds
  const uint32_t phase = ctx.r3.u32;
  const uint32_t id = phase ? QuestRenderPhaseId(ctx, base, phase) : UINT32_MAX;
  if (id != cb::kPhaseId) {
    g_cab_calls[3].fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  const bool gate = LoadU8(base, cb::kInteriorGate) != 0;
  if (!gate) {
    g_cab_calls[2].fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  const bool object_changed = phase != g_cab_last_phase;
  if (object_changed) {
    g_cab_last_phase = phase;
    g_cab_cut.object_changed = true;  // the next phase-19 decision refreshes
  }
  const bool skip = cb::Skip20(true, g_cab_fault.load(std::memory_order_relaxed),
                               g_quest_build_skip_on.load(std::memory_order_relaxed), id, gate, object_changed, token);
  g_cab_calls[skip ? 1 : 0].fetch_add(1, std::memory_order_relaxed);
  if (skip) g_cab_pending.fetch_add(1, std::memory_order_relaxed);
  return skip;
}
}  // namespace

extern "C" void sub_82522FE0(PPCContext& ctx, uint8_t* base) {
  if (g_cab_on.load(std::memory_order_relaxed)) [[unlikely]] {
    if (CabSkipInterior(ctx, base)) return;
  }
  __imp__sub_82522FE0(ctx, base);
}

// gta4_quest_phase_skip_build_check, count only: the one-shot lighting DC.
// sub_822AFBB0 emits it when its flag byte 0x82CF2621 is 0 (and sets it to 1);
// the build phase is the title's current-phase global -540(0x82FF0000) that the
// phase builders set. Nothing is changed.
extern "C" void sub_822AFBB0(PPCContext& ctx, uint8_t* base) {
  if (g_quest_build_check.load(std::memory_order_relaxed) && LoadU8(base, 0x82CF2621) == 0) {
    const uint32_t phase = LoadU32(base, 0x82FEFDE4);
    const uint32_t phase_id = phase ? QuestRenderPhaseId(ctx, base, phase) : UINT32_MAX;
    g_quest_lighting_dc_phase[gta4::gpu_pass::QuestPhaseSlot(phase_id)].fetch_add(
        1, std::memory_order_relaxed);
  }
  __imp__sub_822AFBB0(ctx, base);
}

namespace {
void SelectDrawableLod(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode() || !REXCVAR_GET(gta4_force_highest_lod) || !ctx.r4.u32) {
    __imp__sub_824F3418(ctx, base);
    return;
  }

  const bool highest_lod_resident = LoadU32(base, ctx.r4.u32 + kHighestLodDrawableOffset) != 0;
  if (!highest_lod_resident) {
    __imp__sub_824F3418(ctx, base);
    static std::atomic<uint64_t> fallback_count{0};
    const uint64_t fallback = NextNativeHookDiagnosticCall(fallback_count);
    if (ShouldLogNativeHookCall(fallback)) {
      REXLOG_INFO(
          "gta4-native-quality: highest LOD unavailable #{} drawable={:08X}; "
          "preserving the game's resident fallback",
          fallback, ctx.r4.u32);
    }
    return;
  }

  // Retail's FORCE_HIGH_LOD branch writes this exact result, but the original
  // selector checks the middle-LOD pointer before it consults that flag. Write
  // the forced result directly so a resident LOD0 is selected even when the
  // middle slot is absent, without mutating the script-owned global.
  StoreU32(base, ctx.r5.u32, 0);
  StoreU32(base, ctx.r6.u32, 0);
  StoreU32(base, ctx.r7.u32, LoadU32(base, kDefaultLodBlendGlobal));

  static std::atomic<uint64_t> forced_count{0};
  const uint64_t forced = NextNativeHookDiagnosticCall(forced_count);
  if (ShouldLogNativeHookCall(forced)) {
    REXLOG_INFO("gta4-native-quality: selected highest resident LOD #{} drawable={:08X}", forced,
                ctx.r4.u32);
  }
}
}  // namespace

extern "C" void sub_824F3418(PPCContext& ctx, uint8_t* base) {
  if (!g_quest_size_stats.load(std::memory_order_relaxed)) {
    SelectDrawableLod(ctx, base);
    return;
  }
  // gta4_quest_size_stats LOD histogram (r4 drawable LOD group, r5 selected level
  // out, r6 fade level out); the selection is unchanged.
  const uint32_t drawable = ctx.r4.u32, level_out = ctx.r5.u32, fade_out = ctx.r6.u32;
  SelectDrawableLod(ctx, base);
  QuestCountSelectedLod(base, drawable, level_out, fade_out);
}

// Complete local lifts keep the stock 300-unit remapping boundary in step
// with the distance input. No shared guest constant is modified.
#include "gta4_draw_distance_guest.inc"

extern "C" void sub_821DFFE8(PPCContext& ctx, uint8_t* base) {
  // The VR menu's fixed DRAW DISTANCE wins over the frame-rate regulator (0 = the regulator).
  const double fixed = REXCVAR_GET(gta4_quest_draw_distance);
  const double factor = fixed > 0.0 ? fixed
                        : REXCVAR_GET(gta4_dynamic_draw_distance)
                            ? REXCVAR_GET(gta4_draw_distance_dynamic_factor)
                            : 1.0;
  const double configured_scale = REXCVAR_GET(gta4_draw_distance_scale) * factor;
  if (!IsNativeMode()) {
    __imp__sub_821DFFE8(ctx, base);
    return;
  }

  const float effective_scale = gta4::draw_distance::ResolveEngineScale(configured_scale);
  StoreU32(base, kDistanceScaleInputGlobal, std::bit_cast<uint32_t>(effective_scale));
  {
    // The 30 FPS guard changes the shadow range at run time; the quality
    // table is otherwise written only when the shadow map is sized.
    static double applied_guard = 1.0;
    const double guard = REXCVAR_GET(gta4_shadow_distance_guard_factor);
    if (guard != applied_guard) {
      applied_guard = guard;
      ApplyShadowDistanceScale(base);
    }
    // Night cuts the title's sun-shadow range (see g_quest_shadow_night). The
    // renderer's settings are read by name.
    static uint32_t quest_calls = 0;
    static uint32_t quest_update = 0;
    static double quest_night_z = -0.05;
    if ((quest_calls++ % 30) == 0) {
      quest_update = REXCVAR_QUERY(uint32_t, gta4_quest_shadow_update);
      quest_night_z = REXCVAR_QUERY(double, gta4_quest_shadow_night_sun_z);
    }
    const float sun_height = g_quest_sun_height.load(std::memory_order_relaxed);
    const bool night = quest_update == 1 && sun_height <= 1.0f && sun_height < quest_night_z;
    if (night != g_quest_shadow_night.load(std::memory_order_relaxed)) {
      g_quest_shadow_night.store(night, std::memory_order_relaxed);
      ApplyShadowDistanceScale(base);
      REXLOG_WARN("gta4-quest-shadows: night={} sun-height={:.3f}: title sun-shadow range {}",
                  night, sun_height, night ? "cut" : "restored");
    }
  }
  __imp__sub_821DFFE8(ctx, base);

  static std::atomic<uint64_t> override_count{0};
  const uint64_t override = NextNativeHookDiagnosticCall(override_count);
  if (ShouldLogNativeHookCall(override)) {
    REXLOG_INFO("gta4-native-quality: draw distance #{} configured={} engine-input={} published={}",
                override, configured_scale, effective_scale,
                std::bit_cast<float>(LoadU32(base, kDistanceScaleOutputGlobal)));
  }
}

extern "C" void sub_8247E4C0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_8247E4C0(ctx, base);
    return;
  }

  const uint32_t configured_limit = REXCVAR_GET(gta4_drawable_reference_limit);
  ctx.r4.u32 = configured_limit;

  static std::atomic<uint64_t> override_count{0};
  const uint64_t override = NextNativeHookDiagnosticCall(override_count);
  if (ShouldLogNativeHookCall(override)) {
    REXLOG_INFO("gta4-native-quality: drawable reference limit #{} {} -> {}", override,
                kOriginalDrawableReferenceLimit, configured_limit);
  }

  __imp__sub_8247E3B8(ctx, base);
}

extern "C" void sub_828C01E0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_828C01E0(ctx, base);
    return;
  }

  if (t_native_capture_active) {
    QuestCaptureCountCheck("replace");
    REXLOG_WARN("gta4-native-cache: replacing unfinished build object={:08X} commands={}",
                g_active_native_capture.build_object, g_active_native_capture.commands.size());
  } else {
    // gta4_quest_hook_fastpath bit 3: only a real inactive->active transition
    // counts (replacing an unfinished build does not).
    g_native_capture_live.fetch_add(1, std::memory_order_relaxed);
  }
  g_active_native_capture = {};
  t_native_capture_active = true;
  g_active_native_capture.base = base;
  g_active_native_capture.build_object = ctx.r3.u32;
  __imp__sub_828C01E0(ctx, base);
}

extern "C" void sub_828BF880(PPCContext& ctx, uint8_t* base) {
  if (IsNativeMode() && NativeCaptureActive()) {
    g_active_native_capture.selector_mask = ctx.r4.u32;
  }
  __imp__sub_828BF880(ctx, base);
}

extern "C" void sub_828C0338(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode() || !NativeCaptureActive()) {
    // gta4_quest_hook_fastpath bit 3: count-gate self-check on 1 of 64
    // counter-gated early-outs (only then is the thread_local read).
    if (QuestHookFast(kHookFastCaptureGates) &&
        !g_native_capture_live.load(std::memory_order_relaxed)) {
      static std::atomic<uint32_t> sample{0};
      const uint32_t n = sample.load(std::memory_order_relaxed) + 1;  // lossy is fine
      sample.store(n, std::memory_order_relaxed);
      if (!(n & 63) && t_native_capture_active) QuestCaptureCountCheck("end");
    }
    __imp__sub_828C0338(ctx, base);
    return;
  }

  const uint32_t output = ctx.r3.u32;
  const uint32_t build_object = g_active_native_capture.build_object;
  __imp__sub_828C0338(ctx, base);

  const uint32_t command_list = output ? LoadU32(base, output) : 0;
  std::vector<CapturedNativeCommand> commands = std::move(g_active_native_capture.commands);
  g_active_native_capture = {};
  // As before, the capture ends here (the line above). A nested
  // sub_828C0338 inside the guest call may already have ended it, so count
  // only the real active->inactive transition.
  if (t_native_capture_active) {
    t_native_capture_active = false;
    g_native_capture_live.fetch_sub(1, std::memory_order_relaxed);
  }

  if (command_list) {
    const size_t command_count = commands.size();
    PublishCachedNativeCommandList(command_list, std::move(commands));
    static std::atomic<uint64_t> publish_count{0};
    const uint64_t publish = NextNativeHookDiagnosticCall(publish_count);
    if (ShouldLogNativeHookCall(publish)) {
      REXLOG_INFO("gta4-native-cache: publish #{} build={:08X} command-list={:08X} commands={}",
                  publish, build_object, command_list, command_count);
    }
  } else {
    REXLOG_WARN("gta4-native-cache: build={:08X} finalized without command-list; commands={}",
                build_object, commands.size());
  }
}

extern "C" void sub_82A47E28(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A47E28(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  const uint32_t command_list = ctx.r4.u32;
  const uint32_t replay_mask = ctx.r5.u32;
  if (!device || !command_list) {
    return;
  }

  const uint32_t live_fence = LoadU32(base, device + kLiveResourceFenceOffset);
  StoreU32(base, command_list + kResourceFenceOffset, live_fence);
  const uint32_t selector_tree = LoadU32(base, command_list + 112);
  if (selector_tree) {
    InvokeGuest(ctx, base, __imp__sub_82A46EA8, live_fence, selector_tree, replay_mask);
  }

  // Unlike the original GPU-list prefix, native replay has not consumed the
  // inherited CPU changes here. Keep them pending, including restoration from
  // a previous replay. An empty or selector-filtered list must not erase them.
  for (uint32_t word = 0; word < NativeDirtyState{}.words.size(); ++word) {
    const uint32_t dirty_address = device + word * sizeof(uint64_t);
    StoreU64(base, dirty_address,
             LoadU64(base, dirty_address) |
                 ~LoadU64(base, command_list + 64 + word * sizeof(uint64_t)));
  }

  uint64_t selected_count = 0;
  uint64_t submitted_count = 0;
  const bool found = ReplayCachedNativeCommandList(ctx, base, device, command_list, replay_mask,
                                                   selected_count, submitted_count);
  static std::atomic<uint64_t> replay_count{0};
  const uint64_t replay = NextNativeHookDiagnosticCall(replay_count);
  if (ShouldLogNativeHookCall(replay) || !found || selected_count != submitted_count) {
    REXLOG_INFO(
        "gta4-native-cache: replay #{} command-list={:08X} device={:08X} mask={:08X} "
        "found={} selected={} submitted={} capture={}",
        replay, command_list, device, replay_mask, found, selected_count, submitted_count,
        t_native_capture_active);
  }
}

extern "C" void CCommandBuffer_Destroy(PPCContext& ctx, uint8_t* base) {
  if (IsNativeMode()) {
    EraseCachedNativeCommandList(ctx.r3.u32);
  }
  __imp__CCommandBuffer_Destroy(ctx, base);
}

extern "C" void sub_82A41520(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A41520(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  StoreU8(base, device + 10941, LoadU8(base, device + 10941) & uint8_t(0xFB));
}

extern "C" void sub_82A416B8(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A416B8(ctx, base);
    return;
  }

  const uint32_t mode = ctx.r4.u32;
  uint32_t behavior = ctx.r6.u32;
  const uint32_t presentation = ctx.r7.u32;
  const uint32_t output = ctx.r8.u32;
  if (output) {
    StoreU32(base, output, 0);
  }

  const uint32_t device = InvokeGuest(ctx, base, D3D_MemAllocAligned, kGuestDeviceSize, 128).r3.u32;
  if (!device) {
    ctx.r3.u32 = kOutOfMemory;
    return;
  }

  if (!InvokeGuest(ctx, base, sub_82A50820, device).r3.u32) {
    FreeNativeDeviceAllocation(ctx, base, device);
    ctx.r3.u32 = kOutOfMemory;
    return;
  }
  InitializeNativeCommandScratch(base, device);

  bool initialized = false;
  if (mode == 2) {
    initialized = InitializeSecondaryCpuState(ctx, base, device);
  } else {
    if (!(behavior & 0x100) && !(behavior & 0x3F000000)) {
      behavior |= 0x0C000000;
    }
    StoreU32(base, device + 22280, behavior);
    initialized = presentation && InitializePrimaryCpuState(ctx, base, device, presentation);
  }

  if (!initialized) {
    FreeNativeDeviceAllocation(ctx, base, device);
    ctx.r3.u32 = kOutOfMemory;
    return;
  }

  if (output) {
    StoreU32(base, output, device);
  }
  DeviceCommand command{{sizeof(DeviceCommand), CommandType::kDeviceCreated}, device, mode};
  SubmitNativeCommand(command);
  ctx.r3.u32 = 0;
}

extern "C" void sub_82A4F7E0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A4F7E0(ctx, base);
    return;
  }
  ApplyDeviceCpuPrefix(base, ctx.r3.u32);
}

extern "C" void sub_82A3BAA8(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3BAA8(ctx, base);
    return;
  }
  StoreAllDirty(base, ctx.r3.u32);
}

extern "C" void sub_82A3F268(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3F268(ctx, base);
    return;
  }
  const uint32_t device = ctx.r3.u32;
  uint32_t value = LoadU32(base, device + 10916);
  value = (value & ~uint32_t(0x3000)) | (std::rotl(ctx.r4.u32, 12) & 0x3000);
  StoreU32(base, device + 10916, value);
}

extern "C" void sub_82A42AC0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A42AC0(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  uint32_t first = ctx.r5.u32;
  uint32_t second = ctx.r6.u32;
  if (!first && !second) {
    first = 64;
    second = 64;
  }

  uint32_t value = 0;
  if (!(ctx.r4.u32 & 1)) {
    second = (second & ~uint32_t(0x7F00)) | (std::rotl(first, 8) & 0x7F00);
    value = LoadU32(base, device + 10920);
    value = (value & ~uint32_t(0x7F0)) | (std::rotl(second, 4) & 0x7F0);
    value = (value & ~uint32_t(0x7F000)) | (std::rotl(second, 4) & 0x7F000);
  }
  StoreU32(base, device + 10920, value);
  ApplyNativeDirtyDefaults(base, device);
}

extern "C" void sub_82A3B540(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3B540(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  const uint32_t rectangle = ctx.r4.u32;
  const int32_t viewport_x =
      TruncateViewportCoordinate(std::bit_cast<float>(LoadU32(base, device + 12640)));
  const int32_t viewport_y =
      TruncateViewportCoordinate(std::bit_cast<float>(LoadU32(base, device + 12644)));
  const int32_t viewport_width =
      TruncateViewportCoordinate(std::bit_cast<float>(LoadU32(base, device + 12648)));
  const int32_t viewport_height =
      TruncateViewportCoordinate(std::bit_cast<float>(LoadU32(base, device + 12652)));

  const int32_t left = int32_t(LoadU32(base, rectangle));
  const int32_t top = int32_t(LoadU32(base, rectangle + 4));
  const int32_t right = int32_t(LoadU32(base, rectangle + 8));
  const int32_t bottom = int32_t(LoadU32(base, rectangle + 12));
  StoreU32(base, device + 12668, uint32_t(left));
  StoreU32(base, device + 12672, uint32_t(top));
  StoreU32(base, device + 12676, uint32_t(right));
  StoreU32(base, device + 12680, uint32_t(bottom));

  int32_t clipped_left = viewport_x;
  int32_t clipped_top = viewport_y;
  int32_t clipped_right = std::bit_cast<int32_t>(uint32_t(viewport_x) + uint32_t(viewport_width));
  int32_t clipped_bottom = std::bit_cast<int32_t>(uint32_t(viewport_y) + uint32_t(viewport_height));
  if (int32_t(LoadU32(base, device + 11848))) {
    clipped_left = std::max(clipped_left, left);
    clipped_top = std::max(clipped_top, top);
    clipped_right = std::min(clipped_right, right);
    clipped_bottom = std::min(clipped_bottom, bottom);
  }

  uint32_t packed_top_left = LoadU32(base, device + 10436);
  packed_top_left = (packed_top_left & 0x8000FFFF) | ((uint32_t(clipped_top) << 16) & 0x7FFF0000);
  packed_top_left = (packed_top_left & 0xFFFF8000) | (uint32_t(clipped_left) & 0x00007FFF);
  uint32_t packed_bottom_right = LoadU32(base, device + 10440);
  packed_bottom_right =
      (packed_bottom_right & 0x8000FFFF) | ((uint32_t(clipped_bottom) << 16) & 0x7FFF0000);
  packed_bottom_right = (packed_bottom_right & 0xFFFF8000) | (uint32_t(clipped_right) & 0x00007FFF);
  StoreU32(base, device + 10436, packed_top_left);
  StoreU32(base, device + 10440, packed_bottom_right);
}

#if defined(__ANDROID__)
#include <android/log.h>
#define SHADOW_TRACE(...)   __android_log_print(ANDROID_LOG_WARN, "gta4-quest", "%s", fmt::format(__VA_ARGS__).c_str())
#else
#define SHADOW_TRACE(...) REXLOG_WARN(__VA_ARGS__)
#endif
// Diagnostics: how the six render targets made by the shadow initializer
// (sub_82270A08) are bound, cleared, resolved and sampled, for N frames.
REXCVAR_DEFINE_UINT32(gta4_trace_shadow_targets, 0, "GTA IV/Diagnostics",
                      "Log binds, clears, resolves and samples of the shadow render targets "
                      "for this many frames (change the value to trace again)")
    .range(0, 8);

namespace {
// Globals written by sub_82270A08 with each created render target (8Bx8B
// color, 4BxB color, 5Bx5B depth, 5Bx5B color, BxB depth, BxB color).
constexpr std::array<uint32_t, 6> kShadowTargetGlobals = {0x82C58D48, 0x82C58D44, 0x82C58D5C,
                                                          0x82C58D60, 0x82C58D58, 0x82C58D54};
constexpr std::array<const char*, 6> kShadowTargetNames = {"8Bx8B", "4BxB", "5B-depth",
                                                           "5B-color", "B-depth", "B-color"};
// gta4_quest_hook_fastpath bit 2: atomics (relaxed), since
// QuestShadowTraceOnPresent writes g_shadow_trace_value from the present thread
// besides the SetTexture/draw hooks.
std::atomic<uint32_t> g_shadow_trace_value{0};
std::atomic<uint32_t> g_shadow_trace_start{0};

int ShadowTargetIndex(uint8_t* base, uint32_t handle, bool texture) {
  if (!handle) return -1;
  for (size_t i = 0; i < kShadowTargetGlobals.size(); ++i) {
    const uint32_t wrapper = LoadU32(base, kShadowTargetGlobals[i]);
    if (!wrapper) continue;
    const uint32_t object = LoadU32(base, wrapper + (texture ? 72 : 64));
    if (object == handle) return int(i);
  }
  return -1;
}

std::string ShadowTargetFetch(uint8_t* base, uint32_t texture) {
  if (!texture) return "-";
  return fmt::format("{:08X},{:08X},{:08X},{:08X},{:08X},{:08X}", LoadU32(base, texture + 28),
                     LoadU32(base, texture + 32), LoadU32(base, texture + 36),
                     LoadU32(base, texture + 40), LoadU32(base, texture + 44),
                     LoadU32(base, texture + 48));
}

GTA4_HOOK_COLD bool ShadowTraceActiveBody(uint8_t* base) {
  const uint32_t frames = REXCVAR_GET(gta4_trace_shadow_targets);
  static std::atomic<uint32_t> heartbeat{0};
  if ((heartbeat.fetch_add(1, std::memory_order_relaxed) & 0x3FFF) == 0) {
    SHADOW_TRACE("shadow-trace: heartbeat value={} frame={}", frames,
                 GetNativeLightSubmittedFrame(base));
  }
  if (!frames) {
    g_shadow_trace_value.store(0, std::memory_order_relaxed);
    return false;
  }
  const uint32_t frame = GetNativeLightSubmittedFrame(base);
  if (g_shadow_trace_value.load(std::memory_order_relaxed) != frames) {
    g_shadow_trace_value.store(frames, std::memory_order_relaxed);
    g_shadow_trace_start.store(frame, std::memory_order_relaxed);
    for (size_t i = 0; i < kShadowTargetGlobals.size(); ++i) {
      const uint32_t wrapper = LoadU32(base, kShadowTargetGlobals[i]);
      const uint32_t surface = wrapper ? LoadU32(base, wrapper + 64) : 0;
      const uint32_t texture = wrapper ? LoadU32(base, wrapper + 72) : 0;
      const SurfaceDescriptor d = CaptureSurfaceDescriptor(base, surface);
      SHADOW_TRACE(
          "shadow-trace: target={} {} wrapper={:08X} surface={:08X} flags={:08X} base={:08X} "
          "address={:08X} format={:08X} size={}x{} samples={} texture={:08X} fetch={}",
          i, kShadowTargetNames[i], wrapper, surface, d.flags, d.base, d.address, d.format,
          d.width, d.height, d.sample_type, texture, ShadowTargetFetch(base, texture));
    }
  }
  return frame - g_shadow_trace_start.load(std::memory_order_relaxed) < frames;
}

// gta4_quest_hook_fastpath bit 2: gta4_trace_shadow_targets latched at present
// (QuestShadowTraceOnPresent). While it is 0 the body above only returns false
// (and resets g_shadow_trace_value, done at the present instead, so 0 -> N with
// the old N still restarts the trace window); the heartbeat line then appears
// only while the trace is on. A value set mid-frame takes effect from the next
// present. Initially UINT32_MAX: a hook that sees the fastpath bits before the
// first latched value (relaxed publication) takes the body, which reads the
// live cvar as before.
std::atomic<uint32_t> g_shadow_trace_latched{UINT32_MAX};

inline bool ShadowTraceActive(uint8_t* base) {
  if (QuestHookFast(kHookFastProbes) && !g_shadow_trace_latched.load(std::memory_order_relaxed))
      [[likely]] {
    return false;
  }
  return ShadowTraceActiveBody(base);
}

void QuestShadowTraceOnPresent(uint32_t fastpath) {
  const uint32_t frames = REXCVAR_GET(gta4_trace_shadow_targets);
  g_shadow_trace_latched.store(frames, std::memory_order_relaxed);
  if ((fastpath & kHookFastProbes) && !frames)
    g_shadow_trace_value.store(0, std::memory_order_relaxed);
}

int ShadowBoundTarget(uint8_t* base, uint32_t device, uint32_t* slot = nullptr) {
  for (uint32_t index = 0; index < 4; ++index) {
    const int target =
        ShadowTargetIndex(base, LoadU32(base, device + (kRenderTargetBase + index) * 4), false);
    if (target >= 0) {
      if (slot) *slot = index;
      return target;
    }
  }
  const int depth = ShadowTargetIndex(base, LoadU32(base, device + kDepthStencilOffset), false);
  if (depth >= 0 && slot) *slot = 4;
  return depth;
}
}  // namespace

extern "C" void sub_82A3BF50(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3BF50(ctx, base);
    return;
  }
  const uint32_t device = ctx.r3.u32;
  const uint32_t index = ctx.r4.u32;
  const uint32_t surface = ctx.r5.u32;
  __imp__sub_82A3BF50(ctx, base);
  SetRenderTargetCommand command{};
  command.device = device;
  command.index = index;
  command.surface = CaptureSurfaceDescriptor(base, surface);
  if (ShadowTraceActive(base)) {
    const int target = ShadowTargetIndex(base, surface, false);
    if (target >= 0 || index == 0) {
      SHADOW_TRACE("shadow-trace: frame={} bind-rt index={} surface={:08X} target={} base={:08X} "
                  "size={}x{} format={:08X} caller={:08X}",
                  GetNativeLightSubmittedFrame(base), index, surface, target, command.surface.base,
                  command.surface.width, command.surface.height, command.surface.format,
                  uint32_t(ctx.lr));
    }
  }
  SubmitNativeStateCommand(command);  // gta4_quest_lean_state
}

extern "C" void sub_828DA250(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_828DA250(ctx, base);
    return;
  }

  const uint32_t owner = ctx.r3.u32;
  const uint32_t slot = ctx.r4.u32;
  const uint32_t color_wrapper = ctx.r5.u32;
  const uint32_t depth_wrapper = ctx.r6.u32;
  const uint32_t subresource = ctx.r7.u32;
  const bool depth_enabled = ctx.r8.u8 != 0;
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t color_surface =
      color_wrapper ? LoadU32(base, color_wrapper + kDeferredWrapperSurfaceOffset) : 0;
  const uint32_t depth_surface = depth_wrapper && depth_enabled
                                     ? LoadU32(base, depth_wrapper + kDeferredWrapperSurfaceOffset)
                                     : 0;

  __imp__sub_828DA250(ctx, base);

  if (QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kGuestHooks) && slot == 0 &&
      (depth_wrapper != g_last_title_depth_wrapper ||
       depth_surface != g_last_title_depth_surface)) {
    static std::atomic<uint64_t> transition_count{0};
    const uint64_t transition = NextNativeHookDiagnosticCall(transition_count);
    REXLOG_INFO(
        "gta4-native-architecture: point=title-target-bind transition={} caller={:08X} "
        "owner={:08X} slot={} color-wrapper={:08X} color-role={} color-surface={:08X} "
        "depth-enabled={} depth-wrapper={:08X} depth-role={} depth-surface={:08X} "
        "subresource={} retained-depth-wrapper={:08X}",
        transition, caller, owner, slot, color_wrapper,
        IdentifyDeferredWrapperRole(base, color_wrapper), color_surface, depth_enabled,
        depth_wrapper, IdentifyDeferredWrapperRole(base, depth_wrapper), depth_surface, subresource,
        LoadU32(base, owner + 56));
    g_last_title_depth_wrapper = depth_wrapper;
    g_last_title_depth_surface = depth_surface;
  }
}

extern "C" void sub_82A3C2B8(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3C2B8(ctx, base);
    return;
  }
  const uint32_t device = ctx.r3.u32;
  const uint32_t surface = ctx.r4.u32;
  __imp__sub_82A3C2B8(ctx, base);
  SetDepthStencilCommand command{};
  command.device = device;
  command.surface = CaptureSurfaceDescriptor(base, surface);
  command.trace_wrapper = surface;
  command.trace_caller = uint32_t(ctx.lr);
  if (ShadowTraceActive(base)) {
    SHADOW_TRACE("shadow-trace: frame={} bind-depth surface={:08X} target={} base={:08X} "
                "size={}x{} caller={:08X}",
                GetNativeLightSubmittedFrame(base), surface, ShadowTargetIndex(base, surface, false),
                command.surface.base, command.surface.width, command.surface.height,
                uint32_t(ctx.lr));
  }
  SubmitNativeStateCommand(command);  // gta4_quest_lean_state
}

extern "C" void sub_82A3B690(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3B690(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  LogKnownOffscreenTransformBoundary("offscreen-boundary-vertex-stream", ctx, base, ctx.r5.u32,
                                     device);
  const uint32_t stream = ctx.r4.u32;
  const uint32_t buffer = ctx.r5.u32;
  const uint32_t offset = ctx.r6.u32;
  const uint32_t stride = ctx.r7.u32;
  const uint64_t dirty_mask = ctx.r8.u64;
  if (stream >= kVertexStreamCount) {
    return;
  }

  if (buffer) {
    const uint32_t resource_address = LoadU32(base, buffer + 24) + offset;
    const uint32_t full_resource_size = LoadU32(base, buffer + 28) & kResourceSizeMask;
    const uint32_t resource_size = offset < full_resource_size ? full_resource_size - offset : 0;
    StoreU32(base, device + kStreamSizeBase - stream * 8, resource_size);
    StoreU32(base, device + kStreamFetchBase - stream * 8,
             EncodeNativeFetchAddress(resource_address));
    StoreU64(base, device + 24, LoadU64(base, device + 24) | dirty_mask);
  }

  const uint32_t slot = device + kStreamBufferBase + stream * 4;
  RetireNativeBoundResource(base, device, LoadU32(base, slot));
  StoreU32(base, slot, buffer);
  const uint32_t stride_words = (stride >> 2) & 0xFF;
  StoreU8(base, device + 12520 + stream, uint8_t(stride_words));
  if (stride_words && stride_words != LoadU8(base, device + 11824 + stream)) {
    StoreU64(base, device + 16, LoadU64(base, device + 16) | uint64_t(0x00080000));
  }

  SetVertexStreamCommand command{};
  command.device = device;
  command.stream = stream;
  command.buffer = buffer;
  command.offset = offset;
  command.stride = stride;
  command.stride_words = stride_words;
  SubmitNativeStateCommand(command);  // gta4_quest_lean_state
}

extern "C" void sub_82A3B7B0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3B7B0(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  LogKnownOffscreenTransformBoundary("offscreen-boundary-index-buffer", ctx, base, ctx.r4.u32,
                                     device);
  const uint32_t buffer = ctx.r4.u32;
  const uint32_t slot = device + kIndexBufferOffset;
  RetireNativeBoundResource(base, device, LoadU32(base, slot));
  StoreU32(base, slot, buffer);

  SetIndexBufferCommand command{};
  command.device = device;
  command.buffer = buffer;
  SubmitNativeStateCommand(command);  // gta4_quest_lean_state
}

extern "C" void sub_82A44168(PPCContext& ctx, uint8_t* base) {
  const uint32_t texture = ctx.r3.u32;
  if (IsNativeMode() && texture && ctx.r8.u32 == 0) {
    TextureLockCommand command;
    command.texture = texture;
    command.array_index = ctx.r4.u32;
    command.level = ctx.r5.u32;
    command.flags = ctx.r8.u32;
    command.dimension = TextureLockDimension::k2D;
    TextureLockResult result{};
    ExecuteNativeCommand(command, result);
  }
  __imp__sub_82A44168(ctx, base);
}

extern "C" void sub_82A441F8(PPCContext& ctx, uint8_t* base) {
  const uint32_t texture = ctx.r3.u32;
  if (IsNativeMode() && texture && ctx.r7.u32 == 0) {
    TextureLockCommand command;
    command.texture = texture;
    command.array_index = 0;
    command.level = ctx.r4.u32;
    command.flags = ctx.r7.u32;
    command.dimension = TextureLockDimension::k3D;
    TextureLockResult result{};
    ExecuteNativeCommand(command, result);
  }
  __imp__sub_82A441F8(ctx, base);
}

extern "C" void D3DResource_Release(PPCContext& ctx, uint8_t* base) {
  const bool native_mode = IsNativeMode();
  const uint32_t resource = ctx.r3.u32;
  __imp__D3DResource_Release(ctx, base);

  // The generated implementation returns zero only after the guest reference
  // count reaches zero and the resource destructor has run. Notify the native
  // renderer at that exact ownership boundary. Previously its handle caches
  // retained the final shared_ptr forever, which also kept the corresponding
  // MoltenVK image and device memory alive.
  if (native_mode && resource && ctx.r3.u32 == 0) {
    {
      std::lock_guard lock(g_native_resource_lock_mutex);
      g_native_resource_locks.erase(resource);
    }
    ReleaseResourceCommand command;
    command.resource = resource;
    SubmitNativeCommand(command);
#if defined(__ANDROID__)
    g_sdc_release_epoch.fetch_add(1, std::memory_order_relaxed);  // SDC stage 1: programs verify again
    // M53X (quest/m53/m53_exact_title.inc; off: one relaxed load): the layer's VB / IB probe
    if (quest_m53x::g_on.load(std::memory_order_relaxed)) [[unlikely]] M53xNoteRelease(resource);
    if (g_sdc_inv_on.load(std::memory_order_relaxed)) [[unlikely]] {  // SR0: which releases hit a program
      std::lock_guard lock(g_sdc_inv_mutex);
      g_sdc_inv_released.push_back(resource);
    }
#endif
    QuestC1ForgetShader(resource);  // A released vs0 shader object leaves the list
  }
}

extern "C" void sub_82A4A3C8(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A4A3C8(ctx, base);
    return;
  }

  const uint32_t resource = ctx.r3.u32;
  if (!resource) {
    ctx.r3.u32 = 0;
    return;
  }
  const uint32_t secondary_selector = ctx.r5.u32;
  const uint32_t primary_base = ctx.r6.u32;
  const uint32_t secondary_base = ctx.r7.u32;
  const uint32_t pointer = ctx.r8.u32;
  const uint32_t size = ctx.r9.u32;
  const uint32_t flags = ctx.r10.u32;
  const uint32_t range_base = secondary_selector && secondary_base ? secondary_base : primary_base;

  UpdateGuestDirtyRange(base, resource, secondary_selector, primary_base, secondary_base, pointer,
                        size, flags);
  RecordNativeResourceLock(resource, range_base, pointer, size, flags, ctx.lr);
  UpdateResourceLockCount(base, resource, 256);

  if (flags & 0x10u) {
    const uint32_t page = std::rotl(pointer, 12) & 0xFFFu;
    const uint32_t bank = (page + 512u) & 0x1000u;
    ctx.r3.u32 = bank + (pointer & 0x1FFFFFFFu) - 0x40000000u;
  } else {
    ctx.r3.u32 = pointer;
  }
}

extern "C" void sub_82A4A600(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A4A600(ctx, base);
    return;
  }

  const uint32_t resource = ctx.r3.u32;
  if (!resource) {
    return;
  }
  const uint32_t previous = UpdateResourceLockCount(base, resource, -256);
  const bool outermost = (previous & 0xF00) == 0x100;
  const NativeResourceLockState lock_state = ConsumeNativeResourceLock(resource, outermost);
  if (outermost) {
    if (LoadU32(base, resource + 20) != 0xFFFF0000) {
      StoreU32(base, resource + 20, 0xFFFF0000);
    }
    if (ctx.r5.u32 && LoadU32(base, resource + 24) != 0xFFFF0000) {
      StoreU32(base, resource + 24, 0xFFFF0000);
    }
  }

  if (outermost) {
    ResourceUnlockCommand command;
    command.resource = resource;
    command.access = lock_state.guest_write ? ResourceUnlockAccess::kGuestWrite
                                            : ResourceUnlockAccess::kNoDirtyUpdate;
    command.flags = lock_state.flags;
    command.range_offset = lock_state.minimum_offset == UINT32_MAX ? 0 : lock_state.minimum_offset;
    command.range_length = lock_state.maximum_end >= command.range_offset
                               ? lock_state.maximum_end - command.range_offset
                               : 0;
    command.lock_caller = lock_state.lock_caller;
    command.unlock_caller = ctx.lr;
    SubmitNativeCommand(command);
  }
}

extern "C" void sub_828E0048(PPCContext& ctx, uint8_t* base) {
  const uint32_t resource_owner = ctx.r4.u32;
  const uint32_t logical_font_id =
      IsNativeMode() ? IdentifyVectorFontOwner(base, resource_owner) : 0;
  ScopedVectorFontBinding binding(logical_font_id, resource_owner, ctx.r3.u32);

  if (QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) && logical_font_id &&
      g_vector_font_owner_trace_count.load(std::memory_order_relaxed) < 64 &&
      REXCVAR_QUERY(bool, gta4_trace_vector_fonts)) {
    const uint64_t trace = ++g_vector_font_owner_trace_count;
    if (trace <= 64) {
      REXLOG_INFO(
          "gta4-native-font-debug: owner-bind #{} font={} outer-stage={} owner={:08X} "
          "lr={:08X} live-slots=font1:{:08X},font3:{:08X},font2:{:08X}",
          trace, logical_font_id, ctx.r3.u32, resource_owner, uint32_t(ctx.lr),
          LoadU32(base, kVectorFontOwnerBindings[0].owner_slot),
          LoadU32(base, kVectorFontOwnerBindings[1].owner_slot),
          LoadU32(base, kVectorFontOwnerBindings[2].owner_slot));
    }
  }

  // Preserve the complete retail binding path, including the virtual resource
  // accessor that converts the owner into the inner D3D texture handle.
  __imp__sub_828E0048(ctx, base);
}

extern "C" void sub_82A44B78(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A44B78(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  const uint32_t stage = ctx.r4.u32;
  const uint32_t texture = ctx.r5.u32;
  const uint64_t dirty_mask = ctx.r6.u64;
  if (stage >= kTextureStageCount) {
    return;
  }
  // structural, was gta4_quest_hook_fastpath bit 5: one read of the vector-font
  // binding record. Only sub_828E0048's RAII ScopedVectorFontBinding writes it
  // and restores it before returning, so anything called below leaves it as it
  // was: the per-use reads saw the same.
  const VectorFontBindingState font = g_vector_font;

  const uint32_t slot = device + kTextureHandleBase + stage * 4;
  const uint32_t previous = LoadU32(base, slot);
  std::array<uint32_t, 6> source_descriptor{};
  std::array<uint32_t, 6> final_fetch{};
  if (texture) {
    const uint32_t fetch = device + kTextureFetchBase + stage * 24;
    for (size_t index = 0; index < source_descriptor.size(); ++index) {
      source_descriptor[index] = LoadU32(base, texture + 28 + uint32_t(index) * 4);
    }
    uint32_t word0 = source_descriptor[0];
    uint32_t word4 = EncodeNativeFetchAddress(source_descriptor[1]);
    const uint32_t word8 = source_descriptor[2];
    uint32_t word12 = source_descriptor[3];
    uint32_t word16 = source_descriptor[4];
    uint32_t word20 = EncodeNativeFetchAddress(source_descriptor[5]);
    word0 = (word0 & 0xFFC003FF) | (LoadU32(base, fetch) & 0x003FFC00);
    word4 = (word4 & 0xFFFFF7FF) | (LoadU32(base, fetch + 4) & 0x00000800);
    word12 = (word12 & 0x8007FFFF) | (LoadU32(base, fetch + 12) & 0x7FF80000);
    word16 = (word16 & 0x000003FC) | (LoadU32(base, fetch + 16) & 0xFFFFFC03);

    uint32_t lower_mip = std::rotl(LoadU32(base, texture + 44), 30) & 0xF;
    lower_mip = std::max<uint32_t>(lower_mip, LoadU8(base, device + 11942 + stage));
    word16 = (word16 & 0xFFFFFFC3) | ((lower_mip << 2) & 0x3C);
    uint32_t upper_mip = std::rotl(LoadU32(base, texture + 44), 26) & 0xF;
    upper_mip = std::min<uint32_t>(upper_mip, LoadU8(base, device + 11968 + stage));
    word16 = (word16 & 0xFFFFFC3F) | ((upper_mip << 6) & 0x3C0);
    word20 = (word20 & 0xFFFFFE00) | (LoadU32(base, fetch + 20) & 0x000001FF);

    StoreU32(base, fetch, word0);
    StoreU32(base, fetch + 4, word4);
    StoreU32(base, fetch + 8, word8);
    StoreU32(base, fetch + 12, word12);
    StoreU32(base, fetch + 16, word16);
    StoreU32(base, fetch + 20, word20);
    final_fetch = {word0, word4, word8, word12, word16, word20};
    StoreU64(base, device + 24, LoadU64(base, device + 24) | dirty_mask);
  }

  if (QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) && font.id &&
      g_vector_font_texture_trace_count.load(std::memory_order_relaxed) < 64 &&
      REXCVAR_QUERY(bool, gta4_trace_vector_fonts)) {
    const uint64_t trace = ++g_vector_font_texture_trace_count;
    if (trace <= 64) {
      REXLOG_INFO(
          "gta4-native-font-debug: texture-bind #{} font={} owner={:08X} "
          "outer-stage={} device={:08X} stage={} texture={:08X} previous={:08X} "
          "descriptor={:08X},{:08X},{:08X},{:08X},{:08X},{:08X} "
          "fetch={:08X},{:08X},{:08X},{:08X},{:08X},{:08X} dirty={:016X}",
          trace, font.id, font.owner, font.outer_stage, device, stage,
          texture, previous, source_descriptor[0], source_descriptor[1], source_descriptor[2],
          source_descriptor[3], source_descriptor[4], source_descriptor[5], final_fetch[0],
          final_fetch[1], final_fetch[2], final_fetch[3], final_fetch[4], final_fetch[5],
          dirty_mask);
    }
  }

  StoreU32(base, slot, texture);
  RetireNativeBoundResource(base, device, previous);
  SetTextureCommand command{};
  command.device = device;
  command.stage = stage;
  command.texture = texture;
  command.vector_font_id = font.id;
  if (ShadowTraceActive(base)) {
    const int target = ShadowTargetIndex(base, texture, true);
    if (target >= 0) {
      SHADOW_TRACE("shadow-trace: frame={} sample stage={} texture={:08X} target={} fetch={} "
                  "rt0={:08X}",
                  GetNativeLightSubmittedFrame(base), stage, texture, target,
                  ShadowTargetFetch(base, texture), LoadU32(base, device + kRenderTargetBase * 4));
    }
  }
  GTA4_FontSelectionTraceBinding(font.id, font.owner, texture, stage);
  // gta4_quest_lean_state: a vector-font binding is always submitted (the
  // renderer registers the font texture at Set time).
  if (command.vector_font_id) {
    QuestLeanCountFontPassthrough();
    SubmitNativeCommand(command);
  } else {
    SubmitNativeStateCommand(command);
  }
}

extern "C" void sub_82A46FB0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A46FB0(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  const uint32_t scratch = LoadU32(base, device + 16712);
  if (!scratch) {
    ctx.r3.u32 = 0;
    return;
  }
  StoreU32(base, device + kCommandScratchWriteOffset, scratch);
  StoreU32(base, device + kCommandScratchEndOffset, scratch + kCommandScratchSize);
  ctx.r3.u32 = scratch;
}

extern "C" void sub_82A424A8(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A424A8(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  const uint32_t shader = ctx.r4.u32;
  ApplyNativeShaderState(ctx, base, __imp__sub_82A424A8);
  TrackNativeShaderBinding(device, ShaderStage::kPixel, shader);
  SetShaderCommand command{
      {sizeof(SetShaderCommand), CommandType::kSetPixelShader}, device, shader};
  SubmitNativeStateCommand(command);  // gta4_quest_lean_state
}

extern "C" void sub_82A42BA8(PPCContext& ctx, uint8_t* base) {
  RegisterNativeShader(ctx, base, __imp__sub_82A42BA8, ShaderStage::kPixel);
}

extern "C" void sub_82A42CB8(PPCContext& ctx, uint8_t* base) {
  RegisterNativeShader(ctx, base, __imp__sub_82A42CB8, ShaderStage::kVertex);
}

extern "C" void sub_82A42760(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A42760(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  LogKnownOffscreenTransformBoundary("offscreen-boundary-vertex-shader", ctx, base, ctx.r4.u32,
                                     device);
  const uint32_t shader = ctx.r4.u32;
  ApplyNativeShaderState(ctx, base, __imp__sub_82A42760);
  TrackNativeShaderBinding(device, ShaderStage::kVertex, shader);
  SetShaderCommand command{
      {sizeof(SetShaderCommand), CommandType::kSetVertexShader}, device, shader};
  SubmitNativeStateCommand(command);  // gta4_quest_lean_state
}

extern "C" void sub_82A42930(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A42930(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  LogKnownOffscreenTransformBoundary("offscreen-boundary-vertex-declaration", ctx, base, ctx.r4.u32,
                                     device);
  const uint32_t declaration = ctx.r4.u32;
  StoreU32(base, device + kVertexDeclarationOffset, declaration);
  StoreU64(base, device + 16, LoadU64(base, device + 16) | uint64_t(0x00080000));

  // gta4_quest_lean_state: interned registration + note.
  const uint32_t lean_mode = QuestLeanHookStateMode(true);
  if (g_c1_on.load(std::memory_order_relaxed)) [[unlikely]] QuestC1NoteDeclaration(device, declaration, lean_mode);
  if (const uint32_t lean = lean_mode) {
    SubmitNativeVertexDeclarationLean(base, device, declaration, lean);
    return;
  }
  SubmitNativeVertexDeclaration(base, device, declaration);

  SetVertexDeclarationCommand command{};
  command.device = device;
  command.declaration = declaration;
  SubmitNativeCommand(command);
}

extern "C" void sub_82A3A890(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3A890(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  const uint32_t declaration = ctx.r4.u32;
  StoreU32(base, device + kLegacyVertexDeclarationOffset, declaration);
  StoreU64(base, device + 16, LoadU64(base, device + 16) | uint64_t(0x4000000000));

  // gta4_quest_lean_state: interned registration + note.
  const uint32_t lean_mode = QuestLeanHookStateMode(true);
  if (g_c1_on.load(std::memory_order_relaxed)) [[unlikely]] QuestC1NoteDeclaration(device, declaration, lean_mode);
  if (const uint32_t lean = lean_mode) {
    SubmitNativeVertexDeclarationLean(base, device, declaration, lean);
    return;
  }
  SubmitNativeVertexDeclaration(base, device, declaration);
  SetVertexDeclarationCommand command{};
  command.device = device;
  command.declaration = declaration;
  SubmitNativeCommand(command);
}

extern "C" void sub_82A3DAB0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3DAB0(ctx, base);
    return;
  }
#if defined(__ANDROID__)
  SdcProgForeignDraw();  // SDC stage 1: a recorded geometry that draws here is refused
  if (t_sdc_live_open && !t_sdc_in_static) [[unlikely]] SdcLiveForeign(base, ctx.r3.u32, 2);  // SR0 (count only)
#endif

  const uint64_t call = g_indexed_draw_invocation_id.fetch_add(1, std::memory_order_relaxed) + 1;
  if (ShouldLogNativeHookCall(call)) {
    REXLOG_INFO(
        "gta4-native-hook: DrawPrimitiveUPBegin #{} lr={:08X} device={:08X} primitive={} "
        "vertices={} stride={}",
        call, ctx.lr, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  }

  if (g_pending_draw_primitive_up.vertex_data) {
    FreeAlignedGuestAllocation(ctx, base, g_pending_draw_primitive_up.vertex_data);
    g_pending_draw_primitive_up = {};
  }

  const uint32_t device = ctx.r3.u32;
  const uint32_t primitive_type = ctx.r4.u32;
  const uint32_t vertex_count = ctx.r5.u32;
  const uint32_t stride = ctx.r6.u32;
  const uint64_t vertex_data_size_64 = uint64_t(vertex_count) * uint64_t(stride);
  if (!vertex_data_size_64 || vertex_data_size_64 > UINT32_MAX) {
    ctx.r3.u32 = 0;
    return;
  }
  const uint32_t vertex_data_size = uint32_t(vertex_data_size_64);
  const uint32_t vertex_data =
      InvokeGuest(ctx, base, D3D_MemAllocAligned, vertex_data_size, 16).r3.u32;
  if (!vertex_data) {
    ctx.r3.u32 = 0;
    return;
  }

  // A draw skipped at the source leaves the dirty bits pending for the next
  // captured command.
  QuestRadarStatsDraw(base, device);  // Shadow-stats, count only
  // Ceiling arm 1: a held frame's shadow draw is skipped the same way.
  bool quest_source_skipped = QuestSourceSkipDraw(base, device) || M28ShskipDrop(base, device, kM28ShDraw);
#if defined(__ANDROID__)
  // Q3S CABIN modes 4 / 5: a pre-pass copy adds depth only - its UP draw is skipped the same way
  if (quest_q3s_cabin::t_pass == 1) [[unlikely]] quest_source_skipped = Q3sCabinPreUp() || quest_source_skipped;
#endif
  const NativeDirtyState dirty_state =
      quest_source_skipped ? NativeDirtyState{} : ConsumeNativeDrawDirtyState(base, device);
  StoreU32(base, device + kUpCommandWriteOffset, LoadU32(base, device + 48));
  StoreU32(base, device + kUpVertexDataOffset, vertex_data);
  StoreU32(base, device + kUpVertexWordCountOffset, vertex_data_size >> 2);
  g_pending_draw_primitive_up.device = device;
  g_pending_draw_primitive_up.primitive_type = primitive_type;
  g_pending_draw_primitive_up.vertex_count = vertex_count;
  g_pending_draw_primitive_up.stride = stride;
  g_pending_draw_primitive_up.vertex_data = vertex_data;
  g_pending_draw_primitive_up.vertex_data_size = vertex_data_size;
  g_pending_draw_primitive_up.dirty_state = dirty_state;
  g_pending_draw_primitive_up.quest_source_skipped = quest_source_skipped;
  ctx.r3.u32 = vertex_data;
}

extern "C" void sub_82A3DF50(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3DF50(ctx, base);
    return;
  }

  static std::atomic<uint64_t> call_count{0};
  const uint64_t call = NextNativeHookDiagnosticCall(call_count);
  if (ShouldLogNativeHookCall(call)) {
    REXLOG_INFO(
        "gta4-native-hook: DrawPrimitiveUPCommit #{} lr={:08X} device={:08X} "
        "pending-device={:08X} pending-data={:08X}",
        call, ctx.lr, ctx.r3.u32, g_pending_draw_primitive_up.device,
        g_pending_draw_primitive_up.vertex_data);
  }

  const uint32_t device = ctx.r3.u32;
  StoreU32(base, device + 48, LoadU32(base, device + kUpCommandWriteOffset));
  if (g_pending_draw_primitive_up.device != device || !g_pending_draw_primitive_up.vertex_data) {
    return;
  }
  // A draw inside a sun cascade, with its vertices (the stencil marks, U1 / U7)
  SstDrawNote(base, device, 0, g_pending_draw_primitive_up.primitive_type, g_pending_draw_primitive_up.vertex_count,
              g_pending_draw_primitive_up.vertex_data, g_pending_draw_primitive_up.stride);
  if (g_pending_draw_primitive_up.quest_source_skipped) {
    // Skipped at the source in the begin call (counted there).
    FreeAlignedGuestAllocation(ctx, base, g_pending_draw_primitive_up.vertex_data);
    g_pending_draw_primitive_up = {};
    return;
  }

  DrawPrimitiveUpCommand command{};
  command.device = device;
  ApplyDrawLightingContext(command, GetNativeLightingContext());
  command.primitive_type = g_pending_draw_primitive_up.primitive_type;
  command.vertex_count = g_pending_draw_primitive_up.vertex_count;
  command.stride = g_pending_draw_primitive_up.stride;
  command.vertex_data = g_pending_draw_primitive_up.vertex_data;
  command.vertex_data_size = g_pending_draw_primitive_up.vertex_data_size;
  command.dirty_state = g_pending_draw_primitive_up.dirty_state;
  const NativeDirtyState commit_dirty_state = ConsumeNativeDrawDirtyState(base, device);
  for (size_t index = 0; index < command.dirty_state.words.size(); ++index) {
    command.dirty_state.words[index] |= commit_dirty_state.words[index];
  }
  temporal_host::Draw(base,command.device);
  SubmitNativeCommand(command);
  FreeAlignedGuestAllocation(ctx, base, g_pending_draw_primitive_up.vertex_data);
  g_pending_draw_primitive_up = {};
}

extern "C" void sub_82A3DF60(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3DF60(ctx, base);
    return;
  }
#if defined(__ANDROID__)
  SdcProgForeignDraw();  // SDC stage 1: a recorded geometry that draws here is refused
  if (t_sdc_live_open && !t_sdc_in_static) [[unlikely]] SdcLiveForeign(base, ctx.r3.u32, 1);  // SR0 (count only)
#endif

  static std::atomic<uint64_t> call_count{0};
  const uint64_t call = NextNativeHookDiagnosticCall(call_count);
  if (ShouldLogNativeHookCall(call)) {
    REXLOG_INFO(
        "gta4-native-hook: DrawPrimitive #{} lr={:08X} device={:08X} primitive={} "
        "start={} vertices={}",
        call, ctx.lr, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  }

  const uint32_t device = ctx.r3.u32;
  QuestRadarStatsDraw(base, device);  // Shadow-stats, count only
  SstDrawNote(base, device, 1, ctx.r4.u32, ctx.r6.u32);  // Log only (U1 / U7)
#if defined(__ANDROID__)
  // Q3S CABIN modes 4 / 5: a pre-pass copy adds depth only - its non-indexed draw is not captured
  if (quest_q3s_cabin::t_pass == 1) [[unlikely]] {
    if (Q3sCabinPreNonIndexed()) return;
  }
#endif
  if (QuestSourceSkipDraw(base, device)) return;  // Not captured
  if (M28ShskipDrop(base, device, kM28ShDraw)) return;  // Ceiling arm 1: a held frame's shadow draw
  DrawPrimitiveCommand command{};
  command.device = device;
  ApplyDrawLightingContext(command, GetNativeLightingContext());
  command.primitive_type = ctx.r4.u32;
  command.start_vertex = ctx.r5.u32;
  command.vertex_count = ctx.r6.u32;
  command.dirty_state = ConsumeNativeDrawDirtyState(base, device);
  temporal_host::Draw(base,command.device);
  SubmitNativeCommand(command);
}

// Lum-decim (quest/title/nd_lum_decim.h, gta4_quest_lum_every > 1): while a skip frame's post-fx routine runs on
// this thread, the resolves into its 3 luminance-chain targets (postfx+12 / +28 / +40: T2 849, 854, 858) are
// dropped. A destination match, so T1 and every other resolve run. Null outside such a call.
inline bool QuestLumDropResolve(uint32_t destination_texture) {
#if defined(__ANDROID__)
  return quest_lum_decim::DropResolve(destination_texture);
#else
  (void)destination_texture;
  return false;
#endif
}

// Lum native (quest/title/nd_lum_native.h, gta4_quest_lum_native != 0): on a replace / ceiling frame the resolves into
// postfx+28 / +40 (854, 858) are dropped; on every tagged frame T2 (destination postfx+12's texture) carries the tag
// and the 5x5 texture to the renderer. quest_lum_native::t_frame is null outside such a routine call.
inline bool QuestLumNativeDropResolve(uint32_t destination_texture) {
#if defined(__ANDROID__)
  return quest_lum_native::DropResolve(destination_texture);
#else
  (void)destination_texture;
  return false;
#endif
}
inline void QuestLumNativeTag(uint32_t destination_texture, ResolveCommand& command) {
#if defined(__ANDROID__)
  if (quest_lum_native::t_frame) [[unlikely]]
    quest_lum_native::Tag(destination_texture, &command.quest_lum_tag, &command.quest_lum_texture);
#else
  (void)destination_texture;
  (void)command;
#endif
}

void SubmitNativeResolve(uint8_t* base, uint32_t device, uint32_t flags,
                         const ResolveRectangle* source_rectangle, uint32_t destination_texture,
                         const ResolvePoint* destination_point, uint32_t destination_level,
                         uint32_t destination_slice_or_face, const uint32_t* clear_color_bits,
                         double clear_depth, uint32_t clear_stencil, uint32_t parameters,
                         uint32_t trace_origin, uint32_t trace_caller, uint32_t trace_owner,
                         uint32_t trace_source_wrapper = 0) {
  if (!device || !destination_texture) {
    return;
  }

  ResolveCommand command{};
  command.device = device;
  command.flags = flags;
  const uint32_t source_index = flags & 7;
  uint32_t source_surface = 0;
  if (source_index == 4) {
    source_surface = LoadU32(base, device + kDepthStencilOffset);
  } else if (source_index < kRenderTargetCount) {
    source_surface = LoadU32(base, device + (kRenderTargetBase + source_index) * sizeof(uint32_t));
  }
  // Ceiling arm 1: a held frame's shadow-window resolve likewise (the destination keeps the map).
  if (QuestSourceSkipResolve(source_surface, destination_texture) || M28ShskipDrop(base, device, kM28ShResolve) ||
      QuestLumDropResolve(destination_texture) || QuestLumNativeDropResolve(destination_texture)) {
    // Not captured; the destination keeps the previous reflection (lum-decim: the previous
    // luminance level). The guest-visible fence write stays.
    RetireNativeBoundResource(base, device, destination_texture);
    return;
  }
  command.source = CaptureSurfaceDescriptor(base, source_surface);
  command.flags = NormalizeResolveSampleFlags(command.flags, command.source.sample_type);

  command.source_rectangle_valid = source_rectangle != nullptr;
  if (source_rectangle) {
    command.source_rectangle = *source_rectangle;
  }

  command.destination_texture = destination_texture;
  command.trace_origin = trace_origin;
  command.trace_caller = trace_caller;
  command.trace_owner = trace_owner;
  command.trace_source_wrapper = trace_source_wrapper;
  QuestLumNativeTag(destination_texture, command);  // Lum native: T2's tag (null outside its frames)
  for (uint32_t index = 0; index < 6; ++index) {
    command.destination_fetch[index] =
        LoadU32(base, destination_texture + 28 + index * sizeof(uint32_t));
  }
  if (QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kGuestHooks) &&
      (flags & 0x04000000u)) {
    std::fprintf(
        stderr,
        "[ResolveOriginTrace] origin=%s caller=%08X device=%08X flags=%08X "
        "source=%08X/%08X source-size=%ux%u destination=%08X "
        "fetch=%08X,%08X,%08X,%08X,%08X,%08X rect=%u:%d,%d,%d,%d "
        "point=%u:%d,%d level=%u slice=%u\n",
        trace_origin == 1   ? "direct"
        : trace_origin == 2 ? "batch"
        : trace_origin == 3 ? "deferred-full-frame"
                            : "unknown",
        trace_caller, device, flags, command.source.handle, command.source.address,
        command.source.width, command.source.height, destination_texture,
        command.destination_fetch[0], command.destination_fetch[1], command.destination_fetch[2],
        command.destination_fetch[3], command.destination_fetch[4], command.destination_fetch[5],
        unsigned(source_rectangle != nullptr), source_rectangle ? source_rectangle->left : 0,
        source_rectangle ? source_rectangle->top : 0,
        source_rectangle ? source_rectangle->right : 0,
        source_rectangle ? source_rectangle->bottom : 0, unsigned(destination_point != nullptr),
        destination_point ? destination_point->x : 0, destination_point ? destination_point->y : 0,
        destination_level, destination_slice_or_face);
    std::fflush(stderr);
  }
  command.destination_point_valid = destination_point != nullptr;
  if (destination_point) {
    command.destination_point = *destination_point;
  }
  command.destination_level = destination_level;
  command.destination_slice_or_face = destination_slice_or_face;
  if (clear_color_bits) {
    for (uint32_t index = 0; index < 4; ++index) {
      command.clear_color_bits[index] = clear_color_bits[index];
    }
  } else {
    // sub_82A3CC68 loads the same float into all four lanes at 0x82A3CCF8.
    std::fill(std::begin(command.clear_color_bits), std::end(command.clear_color_bits),
              LoadU32(base, kRetailNullClearColorGlobal));
  }
  command.clear_depth_bits = std::bit_cast<uint64_t>(clear_depth);
  command.clear_stencil = clear_stencil;
  command.parameters_valid = parameters != 0;
  if (parameters) {
    command.color_format = LoadU32(base, parameters);
    command.color_exp_bias = int32_t(LoadU32(base, parameters + 4));
    command.depth_format = LoadU32(base, parameters + 8);
  }
  if (ShadowTraceActive(base)) {
    const int source_target = ShadowTargetIndex(base, source_surface, false);
    const int destination_target = ShadowTargetIndex(base, destination_texture, true);
    if (source_target >= 0 || destination_target >= 0) {
      SHADOW_TRACE(
          "shadow-trace: frame={} resolve flags={:08X} source={:08X} source-target={} "
          "source-base={:08X} source-size={}x{} rect={}:{},{},{},{} destination={:08X} "
          "destination-target={} point={}:{},{} level={} slice={} fetch={} params={} caller={:08X}",
          GetNativeLightSubmittedFrame(base), flags, source_surface, source_target,
          command.source.base, command.source.width, command.source.height,
          unsigned(command.source_rectangle_valid), command.source_rectangle.left,
          command.source_rectangle.top, command.source_rectangle.right,
          command.source_rectangle.bottom, destination_texture, destination_target,
          unsigned(command.destination_point_valid), command.destination_point.x,
          command.destination_point.y, destination_level, destination_slice_or_face,
          ShadowTargetFetch(base, destination_texture), unsigned(command.parameters_valid),
          trace_caller);
    }
  }
  temporal_host::Draw(base,command.device);
  SubmitNativeCommand(command);
  RetireNativeBoundResource(base, device, destination_texture);
}

ResolveRectangle LoadResolveRectangle(uint8_t* base, uint32_t address) {
  return {int32_t(LoadU32(base, address)), int32_t(LoadU32(base, address + 4)),
          int32_t(LoadU32(base, address + 8)), int32_t(LoadU32(base, address + 12))};
}

ResolvePoint LoadResolvePoint(uint8_t* base, uint32_t address) {
  return {int32_t(LoadU32(base, address)), int32_t(LoadU32(base, address + 4))};
}

void FinalizeNativeResolveBatchState(uint8_t* base, uint32_t device) {
  uint8_t control_flags = LoadU8(base, device + 10940) & uint8_t(0xDF);
  StoreU8(base, device + 10943, LoadU8(base, device + 10943) & uint8_t(0xCF));

  bool render_targets_compatible = false;
  if (!(control_flags & uint8_t(0x0C)) && !LoadU8(base, device + 12179)) {
    if (control_flags & uint8_t(0x10)) {
      render_targets_compatible = true;
    } else if (control_flags & uint8_t(0x20)) {
      render_targets_compatible = true;
      for (uint32_t index = 0; index < 5; ++index) {
        const uint32_t current = LoadU32(base, device + 12432 + index * sizeof(uint32_t));
        const uint32_t cached = LoadU32(base, device + 12720 + index * sizeof(uint32_t));
        if (current && current != cached) {
          render_targets_compatible = false;
          break;
        }
      }
    }
  }

  control_flags =
      uint8_t((control_flags & uint8_t(0xFE)) | uint8_t(render_targets_compatible ? 1 : 0));
  StoreU8(base, device + 10940, control_flags);
  StoreU32(base, device + 12716, 0);
  StoreU32(base, device + 12708, 0);
  StoreU32(base, device + 12704, 0);
  StoreU32(base, device + 10932, 0);
  StoreU32(base, device + 10936, 0);
  StoreU32(base, device + 12700, UINT32_MAX);
}

extern "C" void sub_82A44850(PPCContext& ctx, uint8_t* base) {
  const uint32_t requested_width = ctx.r3.u32;
  const uint32_t requested_height = ctx.r4.u32;
  const uint32_t return_address = ctx.lr;
  if (!ShouldUseNativeDisplayBacking(ctx, requested_width, requested_height)) {
    __imp__sub_82A44850(ctx, base);
    return;
  }

  ctx.r3.u32 = std::min(requested_width, kNativeBackingWidth);
  ctx.r4.u32 = std::min(requested_height, kNativeBackingHeight);
  __imp__sub_82A44850(ctx, base);
  PatchNativeDisplayResourceDimensions(base, ctx.r3.u32, requested_width, requested_height,
                                       return_address, "texture", true);
}

extern "C" void sub_82A44970(PPCContext& ctx, uint8_t* base) {
  const uint32_t requested_width = ctx.r3.u32;
  const uint32_t requested_height = ctx.r4.u32;
  const uint32_t return_address = ctx.lr;
  if (!ShouldUseNativeDisplayBacking(ctx, requested_width, requested_height)) {
    __imp__sub_82A44970(ctx, base);
    return;
  }

  ctx.r3.u32 = std::min(requested_width, kNativeBackingWidth);
  ctx.r4.u32 = std::min(requested_height, kNativeBackingHeight);
  __imp__sub_82A44970(ctx, base);
  PatchNativeDisplayResourceDimensions(base, ctx.r3.u32, requested_width, requested_height,
                                       return_address, "surface", false);
}

extern "C" void sub_828C0160(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode() || ctx.lr != kVideoGlobalsReadyReturnAddress) {
    __imp__sub_828C0160(ctx, base);
    return;
  }

  const uint32_t requested_width = LoadU32(base, kPrimaryVideoWidthGlobal);
  const uint32_t requested_height = LoadU32(base, kPrimaryVideoHeightGlobal);
  const NativeResolutionOverride resolution =
      GetNativeResolutionOverride(requested_width, requested_height);
  if (resolution.active()) {
    StoreU32(base, kPrimaryVideoWidthGlobal, resolution.width);
    StoreU32(base, kPrimaryVideoHeightGlobal, resolution.height);
    StoreU32(base, kSecondaryVideoWidthGlobal, resolution.width);
    StoreU32(base, kSecondaryVideoHeightGlobal, resolution.height);

    static std::atomic<uint64_t> override_count{0};
    const uint64_t override = NextNativeHookDiagnosticCall(override_count);
    if (ShouldLogNativeHookCall(override)) {
      REXLOG_INFO(
          "gta4-native-resolution: video globals #{} requested={}x{} configured={}x{} "
          "display={}x{} fsr1={} explicit-width={} explicit-height={} automatic-display={}",
          override, requested_width, requested_height, resolution.width, resolution.height,
          resolution.display_width, resolution.display_height, resolution.fsr1_active,
          resolution.override_width && !resolution.automatic_display,
          resolution.override_height && !resolution.automatic_display,
          resolution.automatic_display);
    }
  }

  __imp__sub_828C0160(ctx, base);
}

extern "C" void sub_824F4730(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode() || !ctx.r3.u32 || ctx.lr != kDeferredResolutionSetupReturnAddress) {
    __imp__sub_824F4730(ctx, base);
    return;
  }

  const uint32_t mode = ctx.r3.u32;
  const uint32_t setup_caller = ctx.lr;
  static std::atomic<uint64_t> alias_trace_setup_count{0};
  const uint64_t alias_trace_setup =
      IsNativeLightProvenanceTraceEnabled()
          ? alias_trace_setup_count.fetch_add(1, std::memory_order_relaxed) + 1
          : 0;
  const uint32_t requested_width = ctx.r4.u32;
  const uint32_t requested_height = ctx.r5.u32;
  const NativeResolutionOverride resolution =
      GetNativeResolutionOverride(requested_width, requested_height);

  // Build the guest-owned wrappers and allocation identities at the API-valid
  // minimum. The generated setup otherwise allocates a page for every 32x32
  // block of the host resolution (30,081,024 bytes at 3456x2160) from the
  // 512 MiB physical heap. No deferred backing pixels are read in native mode;
  // the host Vulkan images are sized from the descriptors patched below.
  const uint32_t construction_width = kNativeBackingWidth;
  const uint32_t construction_height = kNativeBackingHeight;
  const uint32_t previous_target_width = g_native_deferred_target_width;
  const uint32_t previous_target_height = g_native_deferred_target_height;
  g_native_deferred_target_width = resolution.width;
  g_native_deferred_target_height = resolution.height;
  ctx.r4.u32 = construction_width;
  ctx.r5.u32 = construction_height;
  __imp__sub_824F4730(ctx, base);
  g_native_deferred_target_width = previous_target_width;
  g_native_deferred_target_height = previous_target_height;

  TraceNativePackedDepthAliasSetup(base, alias_trace_setup, "before-native-resize", setup_caller,
                                  mode, resolution.width, resolution.height);
  StoreU32(base, kDeferredWidthGlobal, resolution.width);
  StoreU32(base, kDeferredHeightGlobal, resolution.height);

  uint32_t patched_full_size_wrappers = 0;
  for (uint32_t wrapper_global : kDeferredFullSizeWrapperGlobals) {
    const uint32_t wrapper = LoadU32(base, wrapper_global);
    if (PatchDeferredWrapperDimensions(base, wrapper, resolution.width, resolution.height,
                                       ctx.lr)) {
      ++patched_full_size_wrappers;
    }
  }

  const uint32_t hiz_width = (resolution.width + 1) / 2;
  const uint32_t hiz_height = (resolution.height + 1) / 2;
  const uint32_t hiz_wrapper = LoadU32(base, kDeferredHizRestoreWrapperGlobal);
  const bool patched_hiz =
      PatchDeferredWrapperDimensions(base, hiz_wrapper, hiz_width, hiz_height, ctx.lr);

  const bool patched_gbuffer_alias = PatchNativePackedDepthAlias(
      base, 0x83016B50, LoadU32(base, 0x83016B30), setup_caller);
  // sub_828D9260(0) returns factory+64: a different RT wrapper from GBufferZ.
  const uint32_t target_factory = LoadU32(base, 0x831C2DA8);
  const bool patched_custom_alias = target_factory && PatchNativePackedDepthAlias(
      base, 0x83016B54, LoadU32(base, target_factory + 64), setup_caller);
  REXLOG_INFO("gta4-native-resolution: packed-depth-aliases gbuffer={} custom={}",
              patched_gbuffer_alias, patched_custom_alias);

  TraceNativePackedDepthAliasSetup(base, alias_trace_setup, "after-native-resize", setup_caller,
                                  mode, resolution.width, resolution.height);
  static std::atomic<uint64_t> override_count{0};
  const uint64_t override_index = NextNativeHookDiagnosticCall(override_count);
  if (ShouldLogNativeHookCall(override_index)) {
    REXLOG_INFO(
        "gta4-native-resolution: graph setup #{} mode={} requested={}x{} construction={}x{} "
        "target={}x{} display={}x{} fsr1={} full-wrappers={}/{} hiz={}x{} "
        "hiz-patched={} explicit-width={} "
        "explicit-height={} automatic-display={}",
        override_index, mode, requested_width, requested_height, construction_width,
        construction_height, resolution.width, resolution.height, resolution.display_width,
        resolution.display_height, resolution.fsr1_active, patched_full_size_wrappers,
        kDeferredFullSizeWrapperGlobals.size(), hiz_width, hiz_height, patched_hiz,
        resolution.override_width && !resolution.automatic_display,
        resolution.override_height && !resolution.automatic_display, resolution.automatic_display);
  }
  if (patched_full_size_wrappers != kDeferredFullSizeWrapperGlobals.size() || !patched_hiz) {
    REXLOG_ERROR(
        "gta4-native-resolution: incomplete deferred descriptor normalization "
        "full-wrappers={}/{} hiz-wrapper={:08X} hiz-patched={}",
        patched_full_size_wrappers, kDeferredFullSizeWrapperGlobals.size(), hiz_wrapper,
        patched_hiz);
  }
}

extern "C" void sub_828DC7F0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_828DC7F0(ctx, base);
    return;
  }

  const uint32_t name = ctx.r4.u32;
  const uint32_t requested_width = ctx.r6.u32;
  const uint32_t requested_height = ctx.r7.u32;
  ReflectionResourceName reflection{};
  if (GetReflectionResourceName(base, name, reflection)) {
    if (requested_width != reflection.logical_width ||
        requested_height != reflection.logical_height) {
      REXLOG_ERROR(
          "gta4-native-reflection: rejected unexpected logical size name={} requested={}x{} "
          "expected={}x{}",
          reflection.name, requested_width, requested_height, reflection.logical_width,
          reflection.logical_height);
      __imp__sub_828DC7F0(ctx, base);
      return;
    }

    __imp__sub_828DC7F0(ctx, base);
    const uint32_t wrapper = ctx.r3.u32;
    if (!wrapper) {
      REXLOG_ERROR("gta4-native-reflection: allocation failed name={}", reflection.name);
      return;
    }

    const auto [physical_width, physical_height] = GetReflectionPhysicalExtent(reflection);
    RegisterReflectionTargetCommand command{};
    command.family = reflection.family;
    command.role = reflection.role;
    command.wrapper = wrapper;
    command.surface = LoadU32(base, wrapper + kDeferredWrapperSurfaceOffset);
    command.texture = LoadU32(base, wrapper + kDeferredWrapperTextureOffset);
    command.logical_width = requested_width;
    command.logical_height = requested_height;
    command.physical_width = physical_width;
    command.physical_height = physical_height;
    command.sample_count_override = GetReflectionSampleCountOverride();
    const bool texture_required = reflection.role == ReflectionRole::kColor;
    if (!command.surface || (texture_required && !command.texture) ||
        !SubmitNativeCommand(command)) {
      REXLOG_ERROR(
          "gta4-native-reflection: registration failed name={} wrapper={:08X} surface={:08X} "
          "texture={:08X}",
          reflection.name, wrapper, command.surface, command.texture);
      return;
    }
    // The source skip tests draws against these targets.
    if (reflection.family != ReflectionFamily::kMirror) {
      auto& targets =
          g_quest_reflection_targets[reflection.family == ReflectionFamily::kWater ? 0 : 1];
      if (reflection.role == ReflectionRole::kColor) {
        targets[kQuestReflectionColorSurface].store(command.surface, std::memory_order_relaxed);
        targets[kQuestReflectionColorTexture].store(command.texture, std::memory_order_relaxed);
      } else {
        targets[kQuestReflectionDepthSurface].store(command.surface, std::memory_order_relaxed);
      }
    }

    REXLOG_INFO(
        "gta4-native-reflection: registered name={} family={} role={} logical={}x{} "
        "physical={}x{} sample-override={} wrapper={:08X} surface={:08X} texture={:08X}",
        reflection.name, uint32_t(reflection.family), uint32_t(reflection.role), requested_width,
        requested_height, physical_width, physical_height, command.sample_count_override, wrapper,
        command.surface, command.texture);
    return;
  }

  if (!IsDeferredAaResourceName(base, name)) {
    __imp__sub_828DC7F0(ctx, base);
    const uint32_t wrapper = ctx.r3.u32;
    if (wrapper) {
      const bool registered = RegisterNativeRenderTargetWrapper(base, wrapper, requested_width,
                                                                requested_height, ctx.lr);
      IdentifyTvTarget(base, name, wrapper);
      REXLOG_INFO(
          "gta4-native-architecture: point=title-target-created name={:08X} "
          "wrapper={:08X} surface={:08X} texture={:08X} requested={}x{} "
          "physical={}x{} domain=logical registered={}",
          name, wrapper, LoadU32(base, wrapper + kDeferredWrapperSurfaceOffset),
          LoadU32(base, wrapper + kDeferredWrapperTextureOffset), requested_width, requested_height,
          requested_width, requested_height, registered);
    }
    return;
  }

  const uint32_t target_width =
      g_native_deferred_target_width ? g_native_deferred_target_width : requested_width;
  const uint32_t target_height = g_native_deferred_target_height
                                     ? g_native_deferred_target_height
                                     : LoadU32(base, kDeferredHeightGlobal);

  ctx.r6.u32 = kNativeBackingWidth;
  ctx.r7.u32 = kNativeBackingHeight;
  __imp__sub_828DC7F0(ctx, base);
  const uint32_t wrapper = ctx.r3.u32;

  static std::atomic<uint64_t> override_count{0};
  const uint64_t override_index = NextNativeHookDiagnosticCall(override_count);
  if (ShouldLogNativeHookCall(override_index)) {
    REXLOG_INFO(
        "gta4-native-notile: deferred AA allocation #{} name={:08X} requested={}x{} "
        "backing={}x{} target={}x{} wrapper={:08X} normalization=deferred",
        override_index, name, requested_width, requested_height, kNativeBackingWidth,
        kNativeBackingHeight, target_width, target_height, wrapper);
  }
  if (!wrapper) {
    REXLOG_ERROR(
        "gta4-native-notile: deferred AA backing construction failed name={:08X} "
        "wrapper={:08X} target={}x{}",
        name, wrapper, target_width, target_height);
  }
}

extern "C" void sub_828BE580(PPCContext& ctx, uint8_t* base) {
  if (IsNativeMode() && ctx.lr == kExteriorReflectionProjectionReturnAddress) {
    const double distance = GetExteriorReflectionCaptureDistance();
    ctx.f4.f64 = distance;
    static std::atomic<uint64_t> capture_count{0};
    const uint64_t count = NextNativeHookDiagnosticCall(capture_count);
    if (ShouldLogNativeHookCall(count)) {
      REXLOG_INFO("gta4-native-reflection: exterior capture #{} fov={} near={} far={}", count,
                  ctx.f1.f64, ctx.f3.f64, distance);
    }
  }
  __imp__sub_828BE580(ctx, base);
}

extern "C" void sub_828C8A50(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode() || ctx.lr != kEaaParameterUploadReturnAddress || ctx.r7.u32 != 16 ||
      ctx.r8.u32 != 1 || !ctx.r6.u32) {
    __imp__sub_828C8A50(ctx, base);
    return;
  }

  // sub_822CFC00 uploads EAA_PARAMS2 at this unique call site. Preserve the
  // shader parameter handle and replace only its value, so the remainder of
  // GTACompositePostFx (tone mapping, DOF, bloom and motion blur) remains
  // structurally intact. The native presentation shader performs AA instead.
  const uint32_t parameter_data = ctx.r6.u32;
  std::array<uint32_t, 4> saved{};
  for (size_t index = 0; index < saved.size(); ++index) {
    saved[index] = LoadU32(base, parameter_data + uint32_t(index * sizeof(uint32_t)));
    StoreU32(base, parameter_data + uint32_t(index * sizeof(uint32_t)), 0);
  }
  __imp__sub_828C8A50(ctx, base);
  for (size_t index = 0; index < saved.size(); ++index) {
    StoreU32(base, parameter_data + uint32_t(index * sizeof(uint32_t)), saved[index]);
  }

  static std::atomic<uint64_t> disabled_upload_count{0};
  const uint64_t count = NextNativeHookDiagnosticCall(disabled_upload_count);
  if (ShouldLogNativeHookCall(count)) {
    REXLOG_INFO("gta4-native-aa: neutralized EAA_PARAMS2 upload #{} handle={} source={:08X}", count,
                ctx.r5.u32, parameter_data);
  }
}

extern "C" void sub_822D1710(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_822D1710(ctx, base);
    return;
  }

  // GTACompositePostFx clears its private texture stages and executes the
  // complete stock tone-map/DOF/bloom/motion-blur draw inside this wrapper.
  // Resolve the active device through the same postfx+108 link consumed by
  // sub_822CFC00, and keep the typed phase balanced across the original call.
  const uint32_t postfx = ctx.r3.u32;
  const uint32_t postfx_device_link = postfx ? LoadU32(base, postfx + 108) : 0;
  const uint32_t device = postfx_device_link ? LoadU32(base, postfx_device_link + 24) : 0;
  const uint32_t caller = ctx.lr;

  SubmitEnvironmentalData(base, device, postfx, 1, caller);
  ScopedNativeLightingExecution lighting_scope(
      base, 0x822D1710, RenderExecutionStage::kCompositePostFx, LightPassRole::kNone);
  // sub_822D10C0 allocates postfx+12 at width/2 and height/2. Retail
  // sub_828E0048 obtains its D3D handle through grcTexture's vtable+60.
  uint32_t half_scene_texture = 0;
  const uint32_t half_scene = postfx ? LoadU32(base, postfx + 12) : 0;
  if (half_scene) {
    const uint32_t vtable = LoadU32(base, half_scene);
    const uint32_t accessor = vtable ? LoadU32(base, vtable + 60) : 0;
    if (accessor) {
      const PPCContext saved = ctx;
      ctx.r3.u64 = half_scene;
      REX_CALL_INDIRECT_FUNC(accessor);
      half_scene_texture = ctx.r3.u32;
      ctx = saved;
    }
  }
  ScopedRenderPhaseMarker phase_scope(device, RenderPhase::kCompositePostFx, postfx, caller,
                                     half_scene_texture);

  temporal_host::Event(TemporalEvent::kBeforePostFx);
  __imp__sub_822D1710(ctx, base);
  temporal_host::Event(TemporalEvent::kAfterPostFx);
}

extern "C" void sub_821BD0A0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_821BD0A0(ctx, base);
    return;
  }

  const uint32_t radar_map_section = ctx.r3.u32;
  const uint32_t caller = ctx.lr;
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  ScopedNativeLightingExecution lighting_scope(
      base, 0x821BD0A0, RenderExecutionStage::kRadarMap, LightPassRole::kNone);
  ScopedRenderPhaseMarker phase_scope(device, RenderPhase::kRadarMap, radar_map_section, caller);
  gta4::aspect::DrawRadarSection(ctx, base, __imp__sub_821BD0A0);
}

#if defined(__ANDROID__)
// quest/xr/quest_appsw_actors.h, quest_actors::ScanPools: big-endian guest loads for the pool scan.
struct QuestActorGuestMem {
  uint8_t* base;
  uint8_t U8(uint32_t a) const { return LoadU8(base, a); }
  uint16_t U16(uint32_t a) const { return LoadU16(base, a); }
  uint32_t U32(uint32_t a) const { return LoadU32(base, a); }
  float F32(uint32_t a) const { return LoadF32(base, a); }
};
uint32_t g_cast_scene = 0;  // title main thread: cutscenes started (sub_8267D528)
// A cutscene's own objects (quest/xr/xr_appsw_cast_logic.h); the title hides the pools' peds while they play.
void QuestScanCast(PPCContext& ctx, uint8_t* base, const float cam[3], quest_actors::ActorSet* set,
                   quest_actors::ScanStats* st) {
  const uint32_t stack = (ctx.r1.u32 - 256u) & ~15u;
  const auto call = [&](void (*fn)(PPCContext&, uint8_t*), uint32_t r3, uint32_t r4) {
    PPCContext c = ctx;
    c.r1.u32 = stack;
    c.r3.u64 = r3;
    c.r4.u64 = r4;
    fn(c, base);
    return c.r3.u32;
  };
  struct Entry {
    uint32_t data = 0;
    uint16_t bones = 0;
    quest_actors::JointMap map{};
  };
  static Entry cache[32];  // title main thread; by skeleton data
  static uint32_t turn = 0;
  static uint32_t cuts = 0, scene = 0;
  const uint32_t now = quest_cutscene::g_cuts.load(std::memory_order_relaxed);
  if (now != cuts || scene != g_cast_scene) {  // another scene may load other data at the same address
    cuts = now;
    scene = g_cast_scene;
    for (Entry& e : cache) e.data = 0;
  }
  const auto joints = [&](uint32_t data) -> const quest_actors::JointMap& {
    const uint16_t bones = LoadU16(base, data + 20);
    for (Entry& e : cache)
      if (e.data == data && e.bones == bones) return e.map;
    Entry& e = cache[turn++ % std::size(cache)];
    e.data = data;
    e.bones = bones;
    for (uint32_t j = 0; j < quest_actors::kJointCount; ++j) {
      const uint32_t i = call(sub_8247DD10, data, quest_actors::kJointIds[j]) & 0xFFFFu;
      e.map[j] = i < bones ? int16_t(i) : int16_t(-1);
    }
    return e.map;
  };
  quest_actors::ScanCast(QuestActorGuestMem{base}, cam, [&](uint32_t object) { return call(sub_8217DB60, object, 0); },
                         joints, set, st);
}
#endif

extern "C" void sub_8267D528(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_8267D528(ctx, base);
    return;
  }

  const uint32_t phase_object = ctx.r3.u32;
  const uint32_t caller = ctx.lr;
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  temporal_host::Begin(base,device,phase_object+176);
  // P2 diagnostics D1 (debug.gta4.xr_appsw_census 1): this call's camera tag rides in the scene marker's
  // half_scene_texture (read for kCompositePostFx only); 0 with the census off = the stream as before.
  uint32_t quest_camera_tag = 0;
#if defined(__ANDROID__)
  {  // The camera this frame's scene is rendered with.
    std::array<float, 16> view_inverse;
    if (LoadFiniteGuestFloats(base, phase_object + 176 + kViewportViewInverseOffset, view_inverse)) {
      // P2 diagnostics D1 / D3 (either census prop; off: one relaxed load): the guest frame counter at this camera call
      // (re-entries of the same phase, the sf key; quest/xr/quest_census.h)
      if (quest_xr::CensusOn() && device) [[unlikely]]
        quest_xr::CensusCameraFrame(LoadU32(base, device + kSubmittedFrameOffset));
      quest_xr::FrameCamera(view_inverse.data());
      quest_camera_tag = quest_xr::FrameCameraTag();  // (one relaxed load when off)
      // T-hold P-T0 bit 4: the scene camera of this frame (count only; off: one relaxed load)
      if (g_thold_probe_gbuf.load(std::memory_order_relaxed)) [[unlikely]] TholdNoteGbuf(view_inverse.data());
    }
    std::array<float, 16> projection;  // M4b: right-eye clip correction
    if (LoadFiniteGuestFloats(base, phase_object + 176 + kViewportProjectionOffset, projection)) {
      quest_stereo::SetSceneProjection(projection.data());
      quest_xr::FrameProjection(projection.data());  // P of this frame (off: one relaxed load)
    }
    // SPACEWARP ON RDR1 / debug.gta4.xr_appsw_actors 1, P2 + camera FIFO live; off: one relaxed load: the
    // vehicles / peds near this camera, keyed by the FrameCamera call above (its camera FIFO seq).
    {
      static bool playing = false;
      const bool now_playing = LoadU32(base, quest_cutscene::kCutsceneState) != 0;
      g_cast_scene += now_playing && !playing;
      playing = now_playing;
    }
    if (quest_xr::AppswActorsWanted()) [[unlikely]] {
      std::array<float, 16> vi;
      if (LoadFiniteGuestFloats(base, phase_object + 176 + kViewportViewInverseOffset, vi)) {
        static quest_actors::ActorSet set;  // (title main thread only; ~10 KB)
        quest_actors::ScanStats st;
        const float cam[3] = {vi[12], vi[13], vi[14]};
        const auto t0 = std::chrono::steady_clock::now();
        const bool cutscene = LoadU32(base, quest_cutscene::kCutsceneState) != 0;
        quest_actors::ScanPools(QuestActorGuestMem{base}, cam, &set, &st, cutscene);
        if (cutscene) {
          set.player = 0;
          set.scene = 2u * quest_cutscene::g_cuts.load(std::memory_order_relaxed) + 1u;
          QuestScanCast(ctx, base, cam, &set, &st);
        } else {
          // PLAYER RIG (xr_appsw_actors_logic.h): which ped of the set is the player's (0: none / not valid)
          set.player = gta4_quest_vr::PedPointer(base, gta4_quest_vr::g_player_ped.load(std::memory_order_relaxed));
          set.scene = 0;
          quest_actors::AddHeldWeapon(QuestActorGuestMem{base}, cam, &set);
        }
        st.us = uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
        quest_xr::FrameActors(set, st);
        if (g_occl.load(std::memory_order_relaxed)) [[unlikely]] OcclNoteActors(set, cam);  // OCCL 1224
      }
    } else if (g_occl.load(std::memory_order_relaxed)) [[unlikely]] {
      // OCCL 1224 (quest/occl/occl_title.inc): the same scan when AppSW's actor vectors do not run it
      std::array<float, 16> vi;
      if (LoadFiniteGuestFloats(base, phase_object + 176 + kViewportViewInverseOffset, vi)) {
        static quest_actors::ActorSet set;  // (title main thread only)
        quest_actors::ScanStats st;
        const float cam[3] = {vi[12], vi[13], vi[14]};
        quest_actors::ScanPools(QuestActorGuestMem{base}, cam, &set, &st);
        quest_actors::AddHeldWeapon(QuestActorGuestMem{base}, cam, &set);
        OcclNoteActors(set, cam);
      }
    }
    // Q3S CABIN census (debug.gta4.q3s_cabin; off: one relaxed load): the render list this call walks
    // (sub_821FC870), read only - where the player's vehicle sits in it.
    if (quest_q3s_cabin::g_mode.load(std::memory_order_relaxed)) [[unlikely]] Q3sCabinList(base, phase_object);
  }
  // Q3S CABIN modes 4 / 5 (off: one relaxed load): arms the sub_821DAC40 hook for this build
  const Q3sCabinBuildScope q3s_cabin_build(phase_object);
#endif
  ScopedNativeLightingExecution lighting_scope(
      base, 0x8267D528, RenderExecutionStage::kSceneToGBuffer, LightPassRole::kNone);
  ScopedRenderPhaseMarker phase_scope(device, RenderPhase::kSceneToGBuffer, phase_object, caller, quest_camera_tag);
  __imp__sub_8267D528(ctx, base);
}

extern "C" void sub_8267D750(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_8267D750(ctx, base);
    return;
  }

  const uint32_t phase_object = ctx.r3.u32;
  const uint32_t caller = ctx.lr;
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  ScopedNativeLightingExecution lighting_scope(
      base, 0x8267D750, RenderExecutionStage::kDeferredLighting, LightPassRole::kNone);
  ScopedRenderPhaseMarker phase_scope(device, RenderPhase::kLightsToScreen, phase_object, caller);
  __imp__sub_8267D750(ctx, base);
}

// Shared original-call path: the bulb observer wraps this without duplicating
// the existing world-light provenance scope or invoking the game twice.
void CallBulbSourceOriginalWithProvenance(PPCContext& ctx, uint8_t* base) {
  // (BAKE pilot step 2) the producer scope also while gta4_quest_bake_producer collects (its registrar note reads it)
  if (!IsNativeLightProvenanceTraceEnabled() && !quest_bake::ProducerSeconds()) {
    __imp__sub_822077D8(ctx, base);
    return;
  }
  ScopedNativeWorldLightProducerTrace producer_scope(ctx);
  __imp__sub_822077D8(ctx, base);
}

extern "C" void sub_822AC8D0(PPCContext& ctx, uint8_t* base) {
  const bool trace = IsNativeLightProvenanceTraceEnabled();
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t destination = ctx.r3.u32;
  const uint32_t candidate = ctx.r4.u32;
  __imp__sub_822AC8D0(ctx, base);
  if (trace) {
    TraceNativePrimaryLightAdmission(base, caller, destination, candidate);
  }
}

extern "C" void sub_822B2B50(PPCContext& ctx, uint8_t* base) {
  ScopedNativeLightSubmissionTrace submission_scope(base, ctx);
  if (quest_bake::ProducerSeconds() && ctx.r8.u32) [[unlikely]] {
    // (BAKE pilot step 2, quest/bake/bake_producer.cpp) the world light as the registrar receives it: r8 position,
    // r6 direction, r9 RGB (vec4 pointers, as sub_821671F8 copies them), f1 intensity, f2..f4 radius / cone, r4 type,
    // r5 flags; the sub_82208408 provenance only when that producer called this registrar (the submission trace's rule).
    quest_bake::ProducerEntry e;
    for (int i = 0; i < 3; ++i) {
      e.pos[i] = LoadF32(base, ctx.r8.u32 + 4 * i);
      e.dir[i] = ctx.r6.u32 ? LoadF32(base, ctx.r6.u32 + 4 * i) : 0.0f;
      e.rgb[i] = ctx.r9.u32 ? LoadF32(base, ctx.r9.u32 + 4 * i) : 0.0f;
    }
    e.intensity = float(ctx.f1.f64);
    e.f2 = float(ctx.f2.f64);
    e.f3 = float(ctx.f3.f64);
    e.f4 = float(ctx.f4.f64);
    e.type = ctx.r4.u32;
    e.flags = ctx.r5.u32;
    e.caller = uint32_t(ctx.lr);
    e.entity = ctx.r3.u32;
    const auto* world = g_native_world_light_producer_trace;
    if (world && world->known && world->wrapper == ctx.r3.u32 &&
        (e.caller == 0x82208328 || e.caller == 0x822083F8 || e.caller == 0x822B32B0)) {
      e.world_known = true;
      e.model = world->model;
      e.ordinal = world->ordinal;
      e.entity = world->entity;
      e.attribute_flags = ctx.r31.u32 ? LoadU32(base, ctx.r31.u32 + 76) : 0;
    }
    quest_bake::ProducerNote(GetNativeLightSubmittedFrame(base), e);
  }
  bool apartment_bulb_x890 = false;
  const uint32_t position_pointer = ctx.r8.u32;
  if (IsNativeMode() && position_pointer) {
    const std::array<uint32_t, 3> position_bits = {LoadU32(base, position_pointer),
                                                   LoadU32(base, position_pointer + 4),
                                                   LoadU32(base, position_pointer + 8)};
    apartment_bulb_x890 = position_bits[0] == 0x445EA085u && position_bits[1] == 0xC3F92482u &&
                          position_bits[2] == 0x41A8A5E7u;
  }
  if (IsNativeMode() && IsNativeLightTraceEnabled()) {
    TraceNativeApartmentBulbSource(base, ctx);
  }
  if (apartment_bulb_x890 && REXCVAR_GET(gta4_native_light_clear_x890_filler_flag) &&
      (ctx.r5.u32 & 0x10u)) {
    const uint32_t original_flags = ctx.r5.u32;
    ctx.r5.u32 &= ~0x10u;
    REXLOG_INFO(
        "gta4-native-light-source: point=filler-flag-override bulb=bulb-x890 "
        "instance=445EA085 owner={:08X} original={:08X} effective={:08X}",
        ctx.r3.u32, original_flags, ctx.r5.u32);
  }
  __imp__sub_822B2B50(ctx, base);
  submission_scope.TraceNoPrimaryCopy(base);
}

extern "C" void sub_821671F8(PPCContext& ctx, uint8_t* base) {
  const bool trace = IsNativeMode() && IsNativeLightTraceEnabled();
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t destination = ctx.r3.u32;
  const uint32_t light_type = ctx.r4.u32;
  const uint32_t flags = ctx.r5.u32;
  // sub_821671F8 copies r6/r7/r8/r9 to record offsets 0/16/32/48.
  // sub_822AF3D0/sub_824F5D60 consume those slots as direction, tangent,
  // world position, and RGB respectively; intensity is the separate f1 value.
  const uint32_t direction_pointer = ctx.r6.u32;
  const uint32_t tangent_pointer = ctx.r7.u32;
  const uint32_t position_pointer = ctx.r8.u32;
  const uint32_t color_pointer = ctx.r9.u32;
  const std::array<uint32_t, 10> preserved_registers = {
      ctx.r22.u32, ctx.r23.u32, ctx.r24.u32, ctx.r25.u32, ctx.r26.u32,
      ctx.r27.u32, ctx.r28.u32, ctx.r29.u32, ctx.r30.u32, ctx.r31.u32,
  };
  __imp__sub_821671F8(ctx, base);
  if (trace) {
    TraceNativeApartmentBulbConstruction(base, caller, destination, light_type, flags,
                                         position_pointer, direction_pointer, tangent_pointer,
                                         color_pointer, preserved_registers);
  }
}

#include "gta4_bulb_source_trace.inc"

extern "C" void sub_822072D0(PPCContext& ctx, uint8_t* base) {
  ScopedNativeLightingExecution lighting_scope(
      base, 0x822072D0, RenderExecutionStage::kDeferredLighting, LightPassRole::kCorona,
      LightSourceKind::kEffectBatch);
  ScopedNativeLocalLightLoop trace(NativeLocalLightLoopKind::kCorona, ctx, base);
  const auto bulb_corona_event = BeginBulbCoronaBatch(base);
  __imp__sub_822072D0(ctx, base);
  TraceBulbCoronaBatch(base, "after-original", bulb_corona_event);
}

extern "C" void sub_822B0B90(PPCContext& ctx, uint8_t* base) {
  ScopedNativeLightingExecution lighting_scope(
      base, 0x822B0B90, RenderExecutionStage::kDeferredLighting, LightPassRole::kNone);
  ScopedNativeLocalLightLoop trace(NativeLocalLightLoopKind::kTypeThree, ctx, base);
  __imp__sub_822B0B90(ctx, base);
}

extern "C" void sub_822B0F08(PPCContext& ctx, uint8_t* base) {
  ScopedNativeLightingExecution lighting_scope(
      base, 0x822B0F08, RenderExecutionStage::kDeferredLighting, LightPassRole::kNone);
  ScopedNativeLocalLightLoop trace(NativeLocalLightLoopKind::kPointSpot, ctx, base);
  __imp__sub_822B0F08(ctx, base);
}

extern "C" void sub_822B4640(PPCContext& ctx, uint8_t* base) {
  ScopedNativeLightingExecution lighting_scope(
      base, 0x822B4640, RenderExecutionStage::kDeferredLighting, LightPassRole::kNone);
  ScopedNativeLocalLightLoop trace(NativeLocalLightLoopKind::kShaft, ctx, base);
  __imp__sub_822B4640(ctx, base);
}

extern "C" void sub_8234A600(PPCContext& ctx, uint8_t* base) {
  ScopedNativeLightingExecution lighting_scope(
      base, 0x8234A600, RenderExecutionStage::kDeferredLighting, LightPassRole::kWaterFx,
      LightSourceKind::kEffectBatch);
  ScopedNativeLocalLightLoop trace(NativeLocalLightLoopKind::kWaterFx, ctx, base);
#if defined(__ANDROID__)
  // WATER RINGS: the vertex emitter edits this batch (quest/vr/gta4_water_rings.h).
  static thread_local gta4_water_rings::Config config;
  static thread_local int64_t next_read = 0, next_log = 0;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (now >= next_read) {
    next_read = now + 1000;
    char text[PROP_VALUE_MAX] = {};
    config = gta4_water_rings::Parse(__system_property_get("debug.gta4.water_rings", text) > 0 ? text : "");
  }
  auto& rings = gta4_water_rings::t_scope;
  rings.active = config.On();
  rings.config = config;
  rings.vertices = rings.left_out = 0;
  if (rings.active) {  // the 12 lists {count, first} at +20492 in drawing order
    rings.plan = {};
    const uint32_t pool = ctx.r3.u32;
    for (uint32_t list = pool + 20492; list < pool + 20492 + 12 * 12; list += 12) {
      uint32_t ring = LoadU32(base, list + 4);
      for (uint32_t n = LoadU32(base, list); n && ring >= pool && ring < pool + 20492; --n) {
        const auto f = [&](uint32_t offset) { return std::bit_cast<float>(LoadU32(base, ring + offset)); };
        rings.plan.Add(config, {f(16), f(20), f(24), f(44), f(48), f(52), f(56)});
        ring = LoadU32(base, ring);
      }
    }
  }
  __imp__sub_8234A600(ctx, base);
  if (rings.vertices && now >= next_log) {
    next_log = now + 5000;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Rings", "rings %u left out %u (alpha <= %d, slab +%.2f -%.2f m, pairs %d)",
                        rings.vertices / 20, rings.left_out / 20, config.min_alpha, config.up, config.down, config.pairs);
  }
  rings.active = false;
#else
  __imp__sub_8234A600(ctx, base);
#endif
}

extern "C" void sub_824F7328(PPCContext& ctx, uint8_t* base) {
  ScopedNativeLightingExecution lighting_scope(
      base, 0x824F7328, RenderExecutionStage::kDeferredLighting, LightPassRole::kDepthCopy);
  ScopedNativeLocalLightLoop trace(NativeLocalLightLoopKind::kGlobalStencil, ctx, base);
  __imp__sub_824F7328(ctx, base);
}

extern "C" void sub_827A9A20(PPCContext& ctx, uint8_t* base) {
  const bool trace = IsNativeMode() && IsNativeLightLoopTraceEnabled();
  const uint32_t caller = uint32_t(ctx.lr);
  __imp__sub_827A9A20(ctx, base);
  if (trace && !ctx.r3.u32) {
    // 0x822B104C stores the optional cookie in r18 and continues at 0x822B1058.
    // This result does not reject the local-light record.
    const NativeLocalLightTechniqueSite site = ResolveNativeLocalLightBranchSite(base, ctx, caller);
    if (site.kind != NativeLocalLightLoopKind::kNone && site.instance) {
      if (auto* frame = FindNativeLocalLightLoopFrame(site.kind)) {
        ++frame->cookie_fallbacks;
      }
      REXLOG_INFO(
          "gta4-native-local-light: point=branch frame={} loop={} instance={:08X} "
          "caller={:08X} result=cookie-unavailable-fallback",
          GetNativeLightSubmittedFrame(base), NativeLocalLightLoopName(site.kind), site.instance,
          caller);
    }
  }
}

extern "C" void sub_828BD310(PPCContext& ctx, uint8_t* base) {
  const bool trace = IsNativeMode() && IsNativeLightLoopTraceEnabled();
  const uint32_t caller = uint32_t(ctx.lr);
#if defined(__ANDROID__)
  // SMALL OBJECTS (quest/smc/smc_title.inc): the armed entity's sphere test from sub_823B20B0 (lr 0x823B2118, r3 =
  // the armed phase's viewport, r8 = 0). The leaf runs first; a visible result under the threshold becomes r3 = 0 =
  // the title's own frustum reject.
  if (g_smc_lrc.load(std::memory_order_relaxed)) [[unlikely]] SmcLrcLeaf(caller, ctx.r3.u32);
  if (caller == kSmcActLr && g_smc_active.load(std::memory_order_relaxed)) [[unlikely]] {
    SmcTls& smc = t_smc;
    if (smc.entity && ctx.r3.u32 == smc.phase + 176) {
      const float centre[3] = {float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64)};
      const float radius = float(ctx.f4.f64);
      __imp__sub_828BD310(ctx, base);
      if (ctx.r3.u32) {
        if (SmcAct(ctx, base, smc, centre, radius)) ctx.r3.u64 = 0;
      } else {
        smc.entity = 0;  // not visible: no act (B2)
      }
      return;  // (trace: the light loops call from other lr values)
    }
  }
#endif
  __imp__sub_828BD310(ctx, base);
  if (trace && !ctx.r3.u32) {
    MarkNativeLocalLightBranch(base, ctx, caller, NativeLocalLightOutcome::kVisibilityRejected,
                               "visibility-rejected");
  }
}

extern "C" void sub_82271FF8(PPCContext& ctx, uint8_t* base) {
  const bool trace = IsNativeMode() && IsNativeLightLoopTraceEnabled();
  const uint32_t caller = uint32_t(ctx.lr);
  __imp__sub_82271FF8(ctx, base);
  if (trace && ctx.r3.s32 == -1) {
    TraceNativeLocalLightShadowUnavailable(base, ctx, caller);
  }
}

// Q3S LAMPSH (quest/lampsh/lampsh_policy.h; debug.gta4.lampsh > cvar gta4_quest_lamp_dynsh > 0, VR menu GRAPHICS >
// LAMP DYN SHADOWS): a lamp shadow record of type 4 gets no dynamic casters - the builder sub_82524810 arms a thread
// flag for its own call, and its one call of the caster count sub_821D9030 (lr 0x82524C04) returns 0, so the title
// takes its own "no casters" branch (static blit or the (1,1,0,1) fill, then the atlas publication). Mode 0
// (default): both hooks only call the originals (the builder hook reads the frame id for the latch, nothing else; no
// write to guest memory). The mode, the property and gta4_quest_dof are latched per submitted frame. LAMPSH line
// (GTA4CPU, every 120 latched frames while on + at every switch): rec4 = type 4 records drawn by the builder, zeroed
// = records whose non-zero caster count was replaced by 0, casters = the counts removed, nostatic = zeroed records
// without a static cache (slot -1: the title's (1,1,0,1) fill is published; not refused, see policy).
REXCVAR_DEFINE_INT32(gta4_quest_lamp_dynsh, 0, "GTA IV/Graphics/Shadows",
                     "Q3S LAMPSH: lamp local shadows without dynamic casters (0 off, 1 only while gta4_quest_dof is "
                     "off = picture unchanged, 2 always = look lever). debug.gta4.lampsh wins when set");
#if defined(__ANDROID__)
#include "lampsh/lampsh_policy.h"
namespace {
struct LampShLatch {
  std::atomic<uint32_t> frame{0xFFFFFFFFu};
  std::atomic<int> mode{0};
  std::atomic<bool> dof{false};
  std::atomic<int64_t> next_prop_ms{0};
  std::atomic<int> prop_mode{0};
  std::atomic<bool> prop_set{false};
  std::atomic<bool> prop_ab{false};          // Q3SAB (time form): "ab:<d>"
  std::atomic<uint32_t> ab_period_ms{0};     // debug.gta4.q3s_abt
  std::atomic<uint32_t> ab_on{0}, ab_off{0};  // latched frames per phase (LAMPSH line)
  std::atomic<uint32_t> frames{0};
  // the period's counters (LAMPSH line)
  std::atomic<uint32_t> rec4{0}, zeroed{0}, casters{0}, nostatic{0};
};
LampShLatch g_lampsh;
thread_local bool t_lampsh_zero = false;   // armed by the builder for its own call only
thread_local uint32_t t_lampsh_cut = 0;    // the count the leaf replaced (for the counter)

void LampShRelatch(uint8_t* base, uint32_t frame) {
  LampShLatch& l = g_lampsh;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now >= l.next_prop_ms.load(std::memory_order_relaxed)) {
    l.next_prop_ms.store(now + 750, std::memory_order_relaxed);
    char text[PROP_VALUE_MAX] = {};
    const int len = __system_property_get(quest_lampsh::kProp, text);
    const quest_lampsh::Parsed p = quest_lampsh::ParseProp(len, text);
    l.prop_set.store(p.set, std::memory_order_relaxed);
    l.prop_mode.store(p.mode, std::memory_order_relaxed);
    l.prop_ab.store(p.ab, std::memory_order_relaxed);
    uint32_t period = 0;
    if (p.ab) {
      char pt[PROP_VALUE_MAX] = {};
      const int pl = __system_property_get("debug.gta4.q3s_abt", pt);
      period = quest_lampsh::ParseAbPeriod(pl, pt);
    }
    l.ab_period_ms.store(period, std::memory_order_relaxed);
  }
  // Q3SAB (time form): an "ab:<d>" property alternates the mode by the CLOCK_MONOTONIC phase (no switch lines then)
  const bool ab = l.prop_set.load(std::memory_order_relaxed) && l.prop_ab.load(std::memory_order_relaxed);
  const int mode = l.prop_set.load(std::memory_order_relaxed)
                       ? quest_lampsh::AbMode(l.prop_mode.load(std::memory_order_relaxed), ab, now,
                                              l.ab_period_ms.load(std::memory_order_relaxed))
                       : quest_lampsh::CvarMode(REXCVAR_GET(gta4_quest_lamp_dynsh));
  const int old = ab ? mode : l.mode.load(std::memory_order_relaxed);
  l.mode.store(mode, std::memory_order_relaxed);
  if (ab) (mode ? l.ab_on : l.ab_off).fetch_add(1, std::memory_order_relaxed);
  const bool dof = REXCVAR_GET(gta4_quest_dof);
  l.dof.store(dof, std::memory_order_relaxed);
  const uint32_t n = l.frames.fetch_add(1, std::memory_order_relaxed) + 1;
  // The line: every 120 latched frames while a mode is on, and once at every mode change (the off period too).
  if (((mode || ab) && n % 120 == 0) || old != mode) {
    char line[240];
    std::snprintf(line, sizeof line,
                  "LAMPSH m=%d rec4=%u zeroed=%u casters=%u nostatic=%u dof=%d src=%s frame=%u ab=%d abt=%u on=%u off=%u%s",
                  old != mode ? old : (ab ? l.prop_mode.load(std::memory_order_relaxed) : mode),
                  l.rec4.exchange(0, std::memory_order_relaxed),
                  l.zeroed.exchange(0, std::memory_order_relaxed), l.casters.exchange(0, std::memory_order_relaxed),
                  l.nostatic.exchange(0, std::memory_order_relaxed), dof ? 1 : 0,
                  l.prop_set.load(std::memory_order_relaxed) ? "prop" : "cvar", frame, ab ? 1 : 0,
                  l.ab_period_ms.load(std::memory_order_relaxed), l.ab_on.exchange(0, std::memory_order_relaxed),
                  l.ab_off.exchange(0, std::memory_order_relaxed),
                  old != mode ? " (switch: counters of the old mode)" : "");
    __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line);
    if (old != mode) {
      std::snprintf(line, sizeof line, "LAMPSH switch m=%d -> %d", old, mode);
      __android_log_write(ANDROID_LOG_WARN, "GTA4CPU", line);
    }
  }
  (void)base;
}
}  // namespace
#endif

extern "C" void sub_82524810(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  LampShLatch& l = g_lampsh;
  uint32_t frame = GetNativeLightSubmittedFrame(base);
  if (!frame) [[unlikely]]  // (no device yet / not native: a 1 s key instead of the frame)
    frame = 0x80000000u | uint32_t(std::chrono::duration_cast<std::chrono::seconds>(
                                       std::chrono::steady_clock::now().time_since_epoch()).count());
  if (frame != l.frame.load(std::memory_order_relaxed)) {
    l.frame.store(frame, std::memory_order_relaxed);
    LampShRelatch(base, frame);
  }
  const int mode = l.mode.load(std::memory_order_relaxed);
  if (mode == 0) [[likely]] {
    __imp__sub_82524810(ctx, base);
    return;
  }
  bool zero = false;
  bool has_static = true;
  const uint32_t phase = ctx.r3.u32;
  const int32_t index = int32_t(LoadU32(base, phase + quest_lampsh::kPhaseRecordIndex));
  if (int32_t(LoadU32(base, phase + 2344)) != -1 && quest_lampsh::RecordIndexOk(index)) {
    const uint32_t rec = quest_lampsh::kRecordBase + uint32_t(index) * quest_lampsh::kRecordStride;
    const uint32_t type = LoadU32(base, rec + quest_lampsh::kRecordType);
    const uint32_t draw = LoadU8(base, rec + quest_lampsh::kRecordDraw);
    has_static = int32_t(LoadU32(base, rec + quest_lampsh::kRecordSlot)) != -1;
    if (type == quest_lampsh::kTypeDynamic && draw == 1) l.rec4.fetch_add(1, std::memory_order_relaxed);
    zero = quest_lampsh::LampShZero(mode, type, draw, l.dof.load(std::memory_order_relaxed), has_static);
  }
  const bool outer = t_lampsh_zero;  // (re-entry: restore the caller's flag)
  t_lampsh_zero = zero;
  t_lampsh_cut = 0xFFFFFFFFu;
  __imp__sub_82524810(ctx, base);
  t_lampsh_zero = outer;
  if (zero && t_lampsh_cut != 0xFFFFFFFFu && t_lampsh_cut != 0) {
    l.zeroed.fetch_add(1, std::memory_order_relaxed);
    l.casters.fetch_add(t_lampsh_cut, std::memory_order_relaxed);
    if (!has_static) l.nostatic.fetch_add(1, std::memory_order_relaxed);
  }
#else
  __imp__sub_82524810(ctx, base);
#endif
}

extern "C" void sub_821D9030(PPCContext& ctx, uint8_t* base) {
#if defined(__ANDROID__)
  const bool cut = t_lampsh_zero && uint32_t(ctx.lr) == quest_lampsh::kCountCallLr;
  __imp__sub_821D9030(ctx, base);
  if (cut) [[unlikely]] {
    t_lampsh_zero = false;  // one call per builder run
    t_lampsh_cut = ctx.r3.u32;
    ctx.r3.u64 = 0;
  }
#else
  __imp__sub_821D9030(ctx, base);
#endif
}

extern "C" void sub_824F6208(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_824F6208(ctx, base);
    return;
  }
  if (IsNativeLightTraceEnabled()) {
    TraceNativeApartmentBulbClassifier(base, ctx);
    TraceNativeLocalLightTechniqueBegin(base, ctx);
  }
  BeginNativeLightingSelector(CaptureNativeLightingSelection(base, ctx));
  ScopedNativeDeferredSelectorTrace selector_trace;
  __imp__sub_824F6208(ctx, base);
}

extern "C" void sub_824F6478(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_824F6478(ctx, base);
    return;
  }

  const uint32_t caller = uint32_t(ctx.lr);
  __imp__sub_824F6478(ctx, base);
  EndNativeLightingSelector();
  if (IsNativeLightTraceEnabled()) {
    TraceNativeLocalLightTechniqueEnd(base, caller);
  }
}

extern "C" void sub_821BC690(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_821BC690(ctx, base);
    return;
  }

  const uint32_t light = ctx.r3.u32;
  const uint32_t instance = light;
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  ScopedNativeLightingExecution lighting_scope(
      base, 0x821BC690, RenderExecutionStage::kDeferredLighting,
      LightPassRole::kGlobalParameterUpload, LightSourceKind::kGlobalCommand, light);
  TraceNativeTitleLightSetup(base, light, caller, device);
  if (const uint64_t record = AcquireNativeLightTraceRecord(); record) {
    REXLOG_INFO(
        "gta4-native-light-trace: record={} point=title-setup instance={:08X} object={:08X} "
        "caller={:08X} device={:08X} technique={:08X} flags={:08X} radius-bits={:08X} "
        "intensity-bits={:08X} data0={:08X} data1={:08X} data2={:08X} data3={:08X}",
        record, instance, light, caller, device, LoadU32(base, light + 80),
        LoadU32(base, light + 96), LoadU32(base, light + 84), LoadU32(base, light + 88),
        LoadU32(base, light + 16), LoadU32(base, light + 32), LoadU32(base, light + 48),
        LoadU32(base, light + 64));
  }
  __imp__sub_821BC690(ctx, base);
}

extern "C" void sub_821BC5B0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_821BC5B0(ctx, base);
    return;
  }

  const uint32_t light = ctx.r3.u32;
  const uint32_t instance = light;
  const uint32_t caller = uint32_t(ctx.lr);
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  ScopedNativeLightingExecution lighting_scope(
      base, 0x821BC5B0, RenderExecutionStage::kDeferredLighting,
      LightPassRole::kGlobalContribution, LightSourceKind::kGlobalCommand, light);
  TraceNativeTitleLightDraw(base, light, caller, device);
  if (const uint64_t record = AcquireNativeLightTraceRecord(); record) {
    REXLOG_INFO(
        "gta4-native-light-trace: record={} point=title-draw instance={:08X} object={:08X} "
        "caller={:08X} device={:08X} setup={:08X} technique={:08X} data0={:08X} "
        "data1={:08X} data2={:08X} data3={:08X}",
        record, instance, light, caller, device, LoadU32(base, light + 24),
        LoadU32(base, light + 28), LoadU32(base, light + 8), LoadU32(base, light + 12),
        LoadU32(base, light + 16), LoadU32(base, light + 20));
  }
  __imp__sub_821BC5B0(ctx, base);
}

extern "C" void sub_82A3E910(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode() || ctx.lr != kDeferredPhaseBeginReturnAddress) {
    __imp__sub_82A3E910(ctx, base);
    return;
  }

  const uint32_t rectangles = ctx.r6.u32;
  const uint32_t width = LoadU32(base, kDeferredWidthGlobal);
  const uint32_t height = LoadU32(base, kDeferredHeightGlobal);
  const bool expected = ctx.r5.u32 == kDeferredOriginalRectangleCount && rectangles && width &&
                        height && LoadU32(base, rectangles) == 0 &&
                        LoadU32(base, rectangles + 4) == 0 &&
                        LoadU32(base, rectangles + 8) == width;
  if (!expected) {
    static std::atomic<uint64_t> mismatch_count{0};
    const uint64_t mismatch = NextNativeHookDiagnosticCall(mismatch_count);
    if (ShouldLogNativeHookCall(mismatch)) {
      REXLOG_ERROR(
          "gta4-native-notile: deferred phase begin invariant mismatch lr={:08X} count={} "
          "rectangles={:08X} size={}x{}",
          ctx.lr, ctx.r5.u32, rectangles, width, height);
    }
    __imp__sub_82A3E910(ctx, base);
    return;
  }

  const std::array<uint32_t, 4> saved_rectangle = {
      LoadU32(base, rectangles), LoadU32(base, rectangles + 4), LoadU32(base, rectangles + 8),
      LoadU32(base, rectangles + 12)};
  StoreU32(base, rectangles, 0);
  StoreU32(base, rectangles + 4, 0);
  StoreU32(base, rectangles + 8, width);
  StoreU32(base, rectangles + 12, height);
  ctx.r5.u32 = kDeferredNativeRectangleCount;

  static std::atomic<uint64_t> begin_count{0};
  const uint64_t begin = NextNativeHookDiagnosticCall(begin_count);
  if (ShouldLogNativeHookCall(begin)) {
    REXLOG_INFO("gta4-native-notile: deferred phase begin #{} rectangles={}->{} size={}x{}", begin,
                kDeferredOriginalRectangleCount, kDeferredNativeRectangleCount, width, height);
  }

  __imp__sub_82A3E910(ctx, base);
  StoreU32(base, rectangles, saved_rectangle[0]);
  StoreU32(base, rectangles + 4, saved_rectangle[1]);
  StoreU32(base, rectangles + 8, saved_rectangle[2]);
  StoreU32(base, rectangles + 12, saved_rectangle[3]);
}

extern "C" void sub_824F6AF0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_824F6AF0(ctx, base);
    return;
  }

  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  const uint32_t width = LoadU32(base, kDeferredWidthGlobal);
  const uint32_t height = LoadU32(base, kDeferredHeightGlobal);
  std::array<uint32_t, 4> outputs{};
  for (size_t index = 0; index < outputs.size(); ++index) {
    outputs[index] = LoadU32(base, kDeferredOutputsGlobal + uint32_t(index * sizeof(uint32_t)));
  }
  const uint32_t alias = LoadU32(base, kDeferredAliasGlobal);
  const uint32_t primary_depth_surface = LoadU32(base, kPrimaryDepthSurfaceGlobal);
  const uint32_t deferred_depth_wrapper = LoadU32(base, kDeferredDepthAaWrapperGlobal);
  const uint32_t deferred_depth_surface =
      deferred_depth_wrapper ? LoadU32(base, deferred_depth_wrapper + kDeferredWrapperSurfaceOffset)
                             : 0;

  bool resources_valid =
      device && width && height && alias && primary_depth_surface && deferred_depth_surface;
  for (uint32_t output : outputs) {
    resources_valid = resources_valid && output;
  }
  if (!resources_valid) {
    static std::atomic<uint64_t> fallback_count{0};
    const uint64_t fallback = NextNativeHookDiagnosticCall(fallback_count);
    if (ShouldLogNativeHookCall(fallback)) {
      REXLOG_ERROR(
          "gta4-native-notile: deferred phase end invariant mismatch device={:08X} size={}x{} "
          "outputs={:08X},{:08X},{:08X},{:08X} alias={:08X} "
          "deferred-depth={:08X} primary-depth={:08X}; "
          "using generated path",
          device, width, height, outputs[0], outputs[1], outputs[2], outputs[3], alias,
          deferred_depth_surface, primary_depth_surface);
    }
    __imp__sub_824F6AF0(ctx, base);
    return;
  }

  static std::atomic<uint64_t> object_snapshot_count{0};
  const uint64_t object_snapshot = NextNativeHookDiagnosticCall(object_snapshot_count);
  if (ShouldLogNativeHookCall(object_snapshot)) {
    std::array<uint32_t, 10> wrappers{};
    for (size_t index = 0; index < kDeferredFullSizeWrapperGlobals.size(); ++index) {
      wrappers[index] = LoadU32(base, kDeferredFullSizeWrapperGlobals[index]);
    }
    wrappers.back() = alias;
    constexpr std::array<const char*, 10> roles = {
        "gbuffer-0",    "gbuffer-1",    "gbuffer-2",    "gbuffer-z",   "gbuffer-0-aa",
        "gbuffer-1-aa", "gbuffer-2-aa", "gbuffer-z-aa", "depth-alias", "gbuffer-2-alias"};
    for (size_t index = 0; index < wrappers.size(); ++index) {
      const uint32_t wrapper = wrappers[index];
      REXLOG_INFO(
          "gta4-native-architecture: point=deferred-wrapper-pair snapshot={} "
          "role={} wrapper={:08X} surface={:08X} texture={:08X} "
          "physical={}x{} logical={}x{}",
          object_snapshot, roles[index], wrapper,
          LoadU32(base, wrapper + kDeferredWrapperSurfaceOffset),
          LoadU32(base, wrapper + kDeferredWrapperTextureOffset),
          LoadU16(base, wrapper + kDeferredWrapperPhysicalWidthOffset),
          LoadU16(base, wrapper + kDeferredWrapperPhysicalHeightOffset),
          LoadU16(base, wrapper + kDeferredWrapperLogicalWidthOffset),
          LoadU16(base, wrapper + kDeferredWrapperLogicalHeightOffset));
    }
  }

  InvokeGuest(ctx, base, sub_824F5230);
  const auto invoke_phase_marker = [&](uint32_t marker_global) {
    const uint32_t marker = LoadU32(base, marker_global);
    InvokeGuest(ctx, base, sub_828BFBE8, marker, kDeferredPhaseMarkerLimit - marker);
  };
  invoke_phase_marker(kDeferredPhaseMarkerEndGlobal);

  const ResolveRectangle full_rectangle{0, 0, int32_t(width), int32_t(height)};
  const ResolvePoint origin{0, 0};
  const uint32_t clear_color_bits[4]{};
  const auto get_surface = [&](uint32_t resource) {
    return InvokeGuest(ctx, base, sub_828D9608, resource).r3.u32;
  };

  const uint32_t depth_output = get_surface(outputs[3]);
  if (IsNativeLightProvenanceTraceEnabled()) {
  REXLOG_WARN(
      "gta4-native-cause: point=deferred-depth-lifecycle-submit "
      "attachment-wrapper={:08X} attachment-surface={:08X} "
      "resolved-wrapper={:08X} resolved-texture={:08X} "
      "forward-wrapper={:08X} forward-surface={:08X} caller={:08X}",
      deferred_depth_wrapper, deferred_depth_surface, outputs[3], depth_output,
      primary_depth_surface, primary_depth_surface, uint32_t(ctx.lr));
  }
  SubmitNativeResolve(base, device, 20, &full_rectangle, depth_output, &origin, 0, 0,
                      clear_color_bits, 0.0, 0, 0, 3, uint32_t(ctx.lr), outputs[3],
                      deferred_depth_wrapper);
  const uint32_t color_output = get_surface(outputs[0]);
  SubmitNativeResolve(base, device, 16, &full_rectangle, color_output, &origin, 0, 0,
                      clear_color_bits, 0.0, 0, 0, 3, uint32_t(ctx.lr), outputs[0]);
  const uint32_t alias_output = get_surface(alias);
  SubmitNativeResolve(base, device, 768, &full_rectangle, alias_output, &origin, 0, 0,
                      clear_color_bits, 0.0, 0, 0, 3, uint32_t(ctx.lr), alias);
  InvokeGuest(ctx, base, sub_824F56F8, outputs[0], alias);
  const uint32_t second_output = get_surface(outputs[1]);
  SubmitNativeResolve(base, device, 273, &full_rectangle, second_output, &origin, 0, 0,
                      clear_color_bits, 0.0, 0, 0, 3, uint32_t(ctx.lr), outputs[1]);
  const uint32_t third_output = get_surface(outputs[2]);
  SubmitNativeResolve(base, device, 274, &full_rectangle, third_output, &origin, 0, 0,
                      clear_color_bits, 0.0, 0, 0, 3, uint32_t(ctx.lr), outputs[2]);

  DepthSurfaceHandoffCommand depth_handoff{};
  depth_handoff.device = device;
  depth_handoff.source = CaptureSurfaceDescriptor(base, deferred_depth_surface);
  depth_handoff.destination = CaptureSurfaceDescriptor(base, primary_depth_surface);
  depth_handoff.source_wrapper = deferred_depth_wrapper;
  depth_handoff.destination_wrapper = primary_depth_surface;
  depth_handoff.source_texture = depth_output;
  depth_handoff.trace_caller = uint32_t(ctx.lr);
  // Replace the scene depth-copy alias contract explicitly: PS_depthCopy0
  // generates forward coverage from packed depth, never last frame's UI mask.
  depth_handoff.stencil_policy = ForwardStencilHandoffPolicy::kRebuildSceneCoverage;
  if (!SubmitNativeCommand(depth_handoff)) {
    REXLOG_ERROR(
        "gta4-native-cause: point=explicit-depth-handoff-submit result=rejected "
        "source-wrapper={:08X} source={:08X} destination-wrapper={:08X} "
        "destination={:08X}",
        depth_handoff.source_wrapper, depth_handoff.source.handle,
        depth_handoff.destination_wrapper, depth_handoff.destination.handle);
  }

  invoke_phase_marker(kDeferredPhaseMarkerBeginGlobal);
  PPCContext finalizer = ctx;
  finalizer.r3.u32 = device;
  finalizer.r4.u32 = 0;
  finalizer.r5.u32 = 0;
  finalizer.r6.u32 = 0;
  finalizer.r7.u32 = 0;
  finalizer.r8.u32 = 0;
  finalizer.r9.u32 = 0;
  finalizer.r10.u32 = 0;
  finalizer.f1.f64 = 1.0;
  sub_82A3EDA8(finalizer, base);
  InvokeGuest(ctx, base, sub_824F4E88);
  const PPCContext tail =
      InvokeGuest(ctx, base, sub_822CF200, LoadU32(base, kDeferredPhaseTailGlobal));
  ctx.r3 = tail.r3;

  static std::atomic<uint64_t> phase_count{0};
  const uint64_t phase = NextNativeHookDiagnosticCall(phase_count);
  if (ShouldLogNativeHookCall(phase)) {
    REXLOG_INFO("gta4-native-notile: deferred phase end #{} size={}x{} resolves=5 predicates=0",
                phase, width, height);
  }
}

extern "C" void sub_82A3CC68(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3CC68(ctx, base);
    return;
  }

  if (g_tv_final_path_active) {
    ++g_tv_final_resolve_count;
  }
  if (g_tv_watching.load(std::memory_order_relaxed) && ctx.lr == kScriptRtResolveCaller &&
      (!TvTraceConfig().enabled || ctx.r6.u32 == TvDetailScriptTexture()) &&
      ConsumeTvEventTraceBudget()) {
    REXLOG_INFO(
        "gta4-tv-script-rt-resolve: session={} final={} movie={} rect={} bink={}:{} "
        "caller={:08X} device={:08X} flags={:08X} source-rect={:08X} "
        "destination={:08X} point={:08X} level={} slice={}",
        g_tv_session_id.load(std::memory_order_relaxed), g_tv_final_sequence,
        g_tv_last_movie_sequence.load(std::memory_order_relaxed),
        g_tv_last_rect_sequence.load(std::memory_order_relaxed),
        g_tv_last_bink_sequence.load(std::memory_order_relaxed),
        g_tv_last_bink_result.load(std::memory_order_relaxed), uint32_t(ctx.lr), ctx.r3.u32,
        ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32);
  }

  static std::atomic<uint64_t> call_count{0};
  const uint64_t call = NextNativeHookDiagnosticCall(call_count);
  if (ShouldLogNativeHookCall(call)) {
    REXLOG_INFO(
        "gta4-native-hook: Resolve #{} lr={:08X} device={:08X} flags={:08X} "
        "source-rect={:08X} destination={:08X}",
        call, ctx.lr, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  }

  ResolveRectangle source_rectangle{};
  ResolvePoint destination_point{};
  uint32_t clear_color_bits[4]{};
  const ResolveRectangle* source_rectangle_pointer = nullptr;
  const ResolvePoint* destination_point_pointer = nullptr;
  const uint32_t* clear_color_pointer = nullptr;
  if (ctx.r5.u32) {
    source_rectangle = LoadResolveRectangle(base, ctx.r5.u32);
    source_rectangle_pointer = &source_rectangle;
  }
  if (ctx.r7.u32) {
    destination_point = LoadResolvePoint(base, ctx.r7.u32);
    destination_point_pointer = &destination_point;
  }
  if (ctx.r10.u32) {
    for (uint32_t index = 0; index < 4; ++index) {
      clear_color_bits[index] = LoadU32(base, ctx.r10.u32 + index * sizeof(uint32_t));
    }
    clear_color_pointer = clear_color_bits;
  }

  const uint32_t known_frontbuffer = g_last_present_frontbuffer.load(std::memory_order_relaxed);
  if (QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kGuestHooks) && known_frontbuffer &&
      ctx.r6.u32 == known_frontbuffer) {
    std::array<uint32_t, kRenderTargetCount> render_targets{};
    for (uint32_t index = 0; index < kRenderTargetCount; ++index) {
      render_targets[index] =
          LoadU32(base, ctx.r3.u32 + (kRenderTargetBase + index) * sizeof(uint32_t));
    }
    std::fprintf(stderr,
                 "[GuestResolveTrace] origin=direct caller=%08X device=%08X flags=%08X "
                 "destination=%08X rt=%08X,%08X,%08X,%08X depth=%08X\n",
                 uint32_t(ctx.lr), ctx.r3.u32, ctx.r4.u32, ctx.r6.u32, render_targets[0],
                 render_targets[1], render_targets[2], render_targets[3],
                 LoadU32(base, ctx.r3.u32 + kDepthStencilOffset));
    std::fflush(stderr);
  }

  SubmitNativeResolve(base, ctx.r3.u32, ctx.r4.u32, source_rectangle_pointer, ctx.r6.u32,
                      destination_point_pointer, ctx.r8.u32, ctx.r9.u32, clear_color_pointer,
                      ctx.f1.f64, LoadU32(base, ctx.r1.u32 + 92), LoadU32(base, ctx.r1.u32 + 100),
                      1, uint32_t(ctx.lr), 0);
}

extern "C" void sub_82A3EDA8(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3EDA8(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  const uint32_t base_flags = ctx.r4.u32;
  uint32_t resolve_records = ctx.r5.u32;
  const uint32_t destination_texture = ctx.r6.u32;
  const uint32_t final_clear_color = ctx.r7.u32;
  const double final_clear_depth = ctx.f1.f64;
  const uint32_t final_clear_stencil = ctx.r9.u32;
  const uint32_t final_parameters = ctx.r10.u32;
  const uint32_t resolve_count = device ? LoadU32(base, device + 12740) : 0;

  if (!device) {
    ctx.r3.u32 = 0;
    return;
  }

  static std::atomic<uint64_t> call_count{0};
  const uint64_t call = NextNativeHookDiagnosticCall(call_count);
  if (ShouldLogNativeHookCall(call)) {
    REXLOG_INFO(
        "gta4-native-hook: ResolveBatch #{} lr={:08X} device={:08X} flags={:08X} "
        "records={:08X} count={} destination={:08X}",
        call, ctx.lr, device, base_flags, resolve_records, resolve_count, destination_texture);
  }

  if (!resolve_records && destination_texture) {
    resolve_records = device + 12744;
  }

  const uint32_t source_surface = device ? LoadU32(base, device + 12716) : 0;
  const uint32_t known_frontbuffer = g_last_present_frontbuffer.load(std::memory_order_relaxed);
  if (QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kGuestHooks) && known_frontbuffer &&
      destination_texture == known_frontbuffer) {
    std::fprintf(stderr,
                 "[GuestResolveTrace] origin=batch caller=%08X device=%08X flags=%08X "
                 "destination=%08X source=%08X records=%08X count=%u\n",
                 uint32_t(ctx.lr), device, base_flags, destination_texture, source_surface,
                 resolve_records, resolve_count);
    std::fflush(stderr);
  }
  if (destination_texture && resolve_count && source_surface) {
    const uint32_t packed_dimensions = LoadU32(base, source_surface + 36);
    const uint32_t surface_width = (std::rotl(packed_dimensions, 14) & 0x3FFF) + 1;
    const uint32_t surface_height = (std::rotl(packed_dimensions, 29) & 0x7FFF) + 1;

    for (uint32_t index = 0; index < resolve_count; ++index) {
      const uint32_t record = resolve_records + index * 16;
      ResolveRectangle source_rectangle = LoadResolveRectangle(base, record);
      const ResolvePoint destination_point = LoadResolvePoint(base, record);
      if (uint32_t(source_rectangle.right) == surface_width) {
        source_rectangle.right = int32_t((uint32_t(source_rectangle.right) + 7) & ~uint32_t(7));
      }
      if (uint32_t(source_rectangle.bottom) == surface_height) {
        source_rectangle.bottom = int32_t((uint32_t(source_rectangle.bottom) + 7) & ~uint32_t(7));
      }

      uint32_t flags = base_flags;
      uint32_t clear_color_bits[4]{};
      const uint32_t* clear_color_pointer = nullptr;
      double clear_depth = final_clear_depth;
      uint32_t clear_stencil = final_clear_stencil;
      uint32_t parameters = final_parameters;
      if (index + 1 < resolve_count) {
        if (LoadU32(base, device + 12432)) {
          flags |= 0x100;
        }
        if (LoadU32(base, device + 12448)) {
          flags |= 0x200;
        }
        for (uint32_t color_index = 0; color_index < 4; ++color_index) {
          clear_color_bits[color_index] =
              LoadU32(base, device + 13184 + color_index * sizeof(uint32_t));
        }
        clear_color_pointer = clear_color_bits;
        clear_depth = double(std::bit_cast<float>(LoadU32(base, device + 13200)));
        clear_stencil = LoadU32(base, device + 13204);
        parameters = 0;
      } else if (final_clear_color) {
        for (uint32_t color_index = 0; color_index < 4; ++color_index) {
          clear_color_bits[color_index] =
              LoadU32(base, final_clear_color + color_index * sizeof(uint32_t));
        }
        clear_color_pointer = clear_color_bits;
      }

      SubmitNativeResolve(base, device, flags, &source_rectangle, destination_texture,
                          &destination_point, 0, 0, clear_color_pointer, clear_depth, clear_stencil,
                          parameters, 2, uint32_t(ctx.lr), 0);
    }
  } else if (destination_texture && resolve_count) {
    REXLOG_ERROR(
        "gta4-native-hook: ResolveBatch #{} missing source surface device={:08X} count={} "
        "destination={:08X}",
        call, device, resolve_count, destination_texture);
  }

  InvokeGuest(ctx, base, sub_82A3AA08, device, 2);
  FinalizeNativeResolveBatchState(base, device);
  InvokeGuest(ctx, base, sub_82A3BE18, device, 0x820B0314);
  ctx.r3.u32 = 0;
}

extern "C" void sub_82A3E348(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A3E348(ctx, base);
    return;
  }

  static std::atomic<uint64_t> call_count{0};
  const uint64_t call = NextNativeHookDiagnosticCall(call_count);
  if (ShouldLogNativeHookCall(call)) {
    REXLOG_INFO(
        "gta4-native-hook: DrawIndexedPrimitive #{} lr={:08X} device={:08X} primitive={} "
        "base={} start={} indices={}",
        call, ctx.lr, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32, ctx.r6.u32, ctx.r7.u32);
  }

  const uint32_t device = ctx.r3.u32;
#if defined(__ANDROID__)
  if (t_sr3_drop_dip) [[unlikely]] return;  // SR3 ceiling (gta4_quest_sr3 bit 32, measurement only)
  if (t_hiz_dip) [[unlikely]] HizDip(base, ctx.r7.u32);  // HIZ CENSUS (count only)
  if (t_hiz_cull_dip) [[unlikely]] HizCullDip(base, ctx.r7.u32);  // HIZ CULL (count only)
  if (quest_q3s_cabin::t_g_scope) [[unlikely]] Q3sCabinDip(base, ctx.r7.u32);  // Q3S CABIN (count only)
  // Q3S CABIN modes 4 / 5 (off: one thread-local test)
  const Q3sCabinPassGuard q3s_cabin_pass(base, device, ctx.r7.u32, ctx.r6.u32, ctx.r5.u32);
  if (q3s_cabin_pass.drop()) [[unlikely]] return;  // ... a pre-pass copy's draw that is not pre-passable: not captured
  if (t_sdc_model) [[unlikely]] SdcProgRecordDraw(ctx, base, device);  // SDC stage 1 (before any gate)
  if (t_rage_shadow) [[unlikely]] RageShadowDraw(ctx, base, device);   // Static-draw reader's shadow
  if (t_sdc_live_open && !t_sdc_in_static) [[unlikely]] SdcLiveForeign(base, device, 0);  // SR0 (count only)
#endif
  QuestRadarStatsDraw(base, device);  // Shadow-stats, count only
  SstDrawNote(base, device, 2, ctx.r4.u32, ctx.r7.u32);  // Log only (U1 / U7)
  // Not captured; its dirty bits stay for the next command.
  if (QuestSourceSkipDraw(base, device)) return;
  if (M28ShskipDrop(base, device, kM28ShDraw)) return;  // Ceiling arm 1: a held frame's shadow draw
  // C1 Sh2-Sh4 (QuestC1Draw above): marks / Req bits, or (value 3) the drop of a vs0 occluder proved outside the
  // atlas clip volume -- after the radar statistics, with temporal_host::Draw, before the consume.
  uint32_t c1_origin = 0;
  if (g_c1_on.load(std::memory_order_relaxed)) [[unlikely]] {
    if (QuestC1Draw(base, device, ctx.r4.u32, ctx.r5.s32, ctx.r6.u32, ctx.r7.u32, c1_origin)) {
      temporal_host::Draw(base, device);
      return;
    }
  }
  DrawIndexedPrimitiveCommand command{};
  command.device = device;
  ApplyDrawLightingContext(command, GetNativeLightingContext());
  command.primitive_type = ctx.r4.u32;
  command.base_vertex = ctx.r5.s32;
  command.start_index = ctx.r6.u32;
  command.index_count = ctx.r7.u32;
  command.primitive_restart_enabled = (LoadU32(base, device + 10568) & uint32_t(1u << 21)) != 0;
  command.primitive_restart_index = LoadU32(base, device + 10444) & 0x00FFFFFF;
  command.caller = static_cast<uint32_t>(ctx.lr);
  command.origin_flags = kDrawCommandOriginDirect | c1_origin;
  command.command_list = 0;
  command.draw_id = call;

  const bool trace_gbuffer_submission =
      QuestHookDiagnosticsEnabled(rex::diagnostics::Category::kNativeTrace) &&
      (command.index_count == 5961 || command.index_count == 1056);
  uint64_t constants_hash_before = 0;
  uint64_t transform_hash_before = 0;
  std::array<uint64_t, 5> dirty_before{};
  std::array<uint32_t, 16> transform_before{};
  NativeShaderBindingDiagnosticState shader_bindings{};
  if (trace_gbuffer_submission) {
    constants_hash_before = XXH3_64bits(GuestPointer(base, device + kReplayShaderConstantsOffset),
                                        kReplayShaderConstantsSize);
    transform_hash_before =
        XXH3_64bits(GuestPointer(base, device + kReplayVertexTransformConstantsOffset),
                    kReplayVertexTransformConstantsSize);
    for (uint32_t index = 0; index < dirty_before.size(); ++index) {
      dirty_before[index] = LoadU64(base, device + index * sizeof(uint64_t));
    }
    for (uint32_t index = 0; index < transform_before.size(); ++index) {
      transform_before[index] =
          LoadU32(base, device + kReplayVertexTransformConstantsOffset + index * sizeof(uint32_t));
    }
    shader_bindings = CaptureNativeShaderBindings(device);
  }
  command.dirty_state = ConsumeNativeDrawDirtyState(base, device);

  if (trace_gbuffer_submission) {
    const uint64_t constants_hash_after = XXH3_64bits(
        GuestPointer(base, device + kReplayShaderConstantsOffset), kReplayShaderConstantsSize);
    const uint64_t transform_hash_after =
        XXH3_64bits(GuestPointer(base, device + kReplayVertexTransformConstantsOffset),
                    kReplayVertexTransformConstantsSize);
    std::array<uint64_t, 5> dirty_after{};
    for (uint32_t index = 0; index < dirty_after.size(); ++index) {
      dirty_after[index] = LoadU64(base, device + index * sizeof(uint64_t));
    }
    const uint32_t submitted_frame = LoadU32(base, device + kSubmittedFrameOffset);
    REXLOG_INFO(
        "gta4-native-cause: point=gbuffer-title-submit frame={} draw={} "
        "caller={:08X} device={:08X} primitive={} base={} start={} indices={} "
        "vs-handle={:08X} ps-handle={:08X} vdecl={:08X} ib={:08X} "
        "constants={:016X}->{:016X}:{} transform={:016X}->{:016X}:{} "
        "dirty={:016X},{:016X},{:016X},{:016X},{:016X}->"
        "{:016X},{:016X},{:016X},{:016X},{:016X} "
        "c8={:08X},{:08X},{:08X},{:08X} "
        "c9={:08X},{:08X},{:08X},{:08X} "
        "c10={:08X},{:08X},{:08X},{:08X} "
        "c11={:08X},{:08X},{:08X},{:08X}",
        submitted_frame, call, command.caller, device, command.primitive_type, command.base_vertex,
        command.start_index, command.index_count, shader_bindings.vertex_shader,
        shader_bindings.pixel_shader, LoadU32(base, device + kVertexDeclarationOffset),
        LoadU32(base, device + kIndexBufferOffset), constants_hash_before, constants_hash_after,
        constants_hash_before == constants_hash_after, transform_hash_before, transform_hash_after,
        transform_hash_before == transform_hash_after, dirty_before[0], dirty_before[1],
        dirty_before[2], dirty_before[3], dirty_before[4], dirty_after[0], dirty_after[1],
        dirty_after[2], dirty_after[3], dirty_after[4], transform_before[0], transform_before[1],
        transform_before[2], transform_before[3], transform_before[4], transform_before[5],
        transform_before[6], transform_before[7], transform_before[8], transform_before[9],
        transform_before[10], transform_before[11], transform_before[12], transform_before[13],
        transform_before[14], transform_before[15]);
  }
  temporal_host::Draw(base,command.device);
  SubmitNativeCommand(command);
}

extern "C" void sub_82A457B0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A457B0(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  uint32_t flags = ctx.r4.u32;
  const uint32_t rectangle = ctx.r5.u32;
  const uint32_t color = ctx.r6.u32;
  if (!device || !rectangle) {
    return;
  }

  if (!LoadU32(base, device + 12448)) {
    flags &= ~uint32_t(0x30);
  }
  if (!flags) {
    return;
  }

  const int32_t viewport_x =
      TruncateViewportCoordinate(std::bit_cast<float>(LoadU32(base, device + 12640)));
  const int32_t viewport_y =
      TruncateViewportCoordinate(std::bit_cast<float>(LoadU32(base, device + 12644)));
  const int32_t viewport_width =
      TruncateViewportCoordinate(std::bit_cast<float>(LoadU32(base, device + 12648)));
  const int32_t viewport_height =
      TruncateViewportCoordinate(std::bit_cast<float>(LoadU32(base, device + 12652)));

  int32_t left = std::max(int32_t(LoadU32(base, rectangle)), viewport_x);
  int32_t top = std::max(int32_t(LoadU32(base, rectangle + 4)), viewport_y);
  int32_t right = std::min(int32_t(LoadU32(base, rectangle + 8)),
                           std::bit_cast<int32_t>(uint32_t(viewport_x) + uint32_t(viewport_width)));
  int32_t bottom =
      std::min(int32_t(LoadU32(base, rectangle + 12)),
               std::bit_cast<int32_t>(uint32_t(viewport_y) + uint32_t(viewport_height)));
  if (int32_t(LoadU32(base, device + 11848))) {
    left = std::max(left, int32_t(LoadU32(base, device + 12668)));
    top = std::max(top, int32_t(LoadU32(base, device + 12672)));
    right = std::min(right, int32_t(LoadU32(base, device + 12676)));
    bottom = std::min(bottom, int32_t(LoadU32(base, device + 12680)));
  }
  if (right <= left || bottom <= top) {
    return;
  }

  ClearCommand command{};
  command.device = device;
  command.flags = flags;
  command.left = left;
  command.top = top;
  command.right = right;
  command.bottom = bottom;
  if (ShadowTraceActive(base)) {
    uint32_t slot = 0;
    const int target = ShadowBoundTarget(base, device, &slot);
    if (target >= 0) {
      SHADOW_TRACE("shadow-trace: frame={} clear flags={:08X} rect={},{},{},{} bound-target={} "
                  "slot={}",
                  GetNativeLightSubmittedFrame(base), flags, left, top, right, bottom, target, slot);
    }
  }
  if (color) {
    for (uint32_t index = 0; index < 4; ++index) {
      command.color_bits[index] = LoadU32(base, color + index * sizeof(uint32_t));
    }
  } else {
    // generated .81:16055 loads 0x82000A34 into every lane; retail is +0.0.
    std::fill(std::begin(command.color_bits), std::end(command.color_bits),
              LoadU32(base, kRetailNullClearColorGlobal));
  }
  command.depth_bits = std::bit_cast<uint64_t>(ctx.f1.f64);
  command.stencil = ctx.r8.u32;

  // A clear skipped at the source is not captured and keeps the dirty bits
  // pending; its guest-visible flags below are still set. Ceiling arm 1: a held
  // frame's shadow-window clear likewise.
  const bool submit = !QuestSourceSkipDraw(base, device, true) && !M28ShskipDrop(base, device, kM28ShClear);
  if (submit) {
    command.dirty_state = ConsumeNativeDrawDirtyState(base, device);
    SubmitNativeCommand(command);
  }
  // log only; off: one relaxed load: the host clear of the sun's two D+S clear DLCs
  SstNoteHostClear(base, device, command.flags, command.depth_bits, command.stencil, submit);
  StoreU8(base, device + 10941, LoadU8(base, device + 10941) | uint8_t(4));
  StoreU64(base, device + 16, LoadU64(base, device + 16) | uint64_t(0x00020000));
}

extern "C" void sub_82A46DA0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A46DA0(ctx, base);
    return;
  }

  const uint32_t device = ctx.r3.u32;
  uint32_t behavior = LoadU32(base, device + 22280);
  if (ctx.r4.u32) {
    behavior |= 4;
  } else {
    behavior &= ~uint32_t(4);
  }
  StoreU32(base, device + 22280, behavior);
}

extern "C" void sub_8247BD88(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_8247BD88(ctx, base);
    return;
  }

  const bool watching = g_tv_watching.load(std::memory_order_relaxed);
  const uint32_t script_context = ctx.r3.u32;
  const uint32_t arguments = script_context ? LoadU32(base, script_context + 8) : 0;
  std::array<uint32_t, 8> raw{};
  if (arguments) {
    for (uint32_t index = 0; index < raw.size(); ++index) {
      raw[index] = LoadU32(base, arguments + index * sizeof(uint32_t));
    }
  }
  const uint64_t sequence =
      watching ? g_tv_script_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1 : 0;
  if (watching) {
    g_tv_last_rect_sequence.store(sequence, std::memory_order_relaxed);
  }

  __imp__sub_8247BD88(ctx, base);

  if (watching && ConsumeTvEventTraceBudget()) {
    REXLOG_INFO(
        "gta4-tv-script-background: session={} sequence={} caller={:08X} "
        "context={:08X} arguments={:08X} rect-bits={:08X},{:08X},{:08X},{:08X} "
        "rgba={:08X},{:08X},{:08X},{:08X}",
        g_tv_session_id.load(std::memory_order_relaxed), sequence, uint32_t(ctx.lr), script_context,
        arguments, raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7]);
  }
}

extern "C" void sub_8247BED8(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_8247BED8(ctx, base);
    return;
  }

  const bool watching = g_tv_watching.load(std::memory_order_relaxed);
  const uint32_t script_context = ctx.r3.u32;
  const uint32_t arguments = script_context ? LoadU32(base, script_context + 8) : 0;
  std::array<uint32_t, 9> raw{};
  if (arguments) {
    for (uint32_t index = 0; index < raw.size(); ++index) {
      raw[index] = LoadU32(base, arguments + index * sizeof(uint32_t));
    }
  }
  const uint64_t sequence =
      watching ? g_tv_script_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1 : 0;
  if (watching) {
    g_tv_last_movie_sequence.store(sequence, std::memory_order_relaxed);
  }

  __imp__sub_8247BED8(ctx, base);

  if (watching && ConsumeTvEventTraceBudget()) {
    REXLOG_INFO(
        "gta4-tv-script-draw: session={} sequence={} caller={:08X} context={:08X} "
        "arguments={:08X} rect-rotation-bits={:08X},{:08X},{:08X},{:08X},{:08X} "
        "rgba={:08X},{:08X},{:08X},{:08X}",
        g_tv_session_id.load(std::memory_order_relaxed), sequence, uint32_t(ctx.lr), script_context,
        arguments, raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7], raw[8]);
  }
}

extern "C" void sub_827BB138(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_827BB138(ctx, base);
    return;
  }

  const bool watching = g_tv_watching.load(std::memory_order_relaxed);
  const uint32_t player = ctx.r3.u32;
  const uint32_t binding_caller = uint32_t(ctx.lr);
  ObserveTvBinding(base, player, binding_caller, false, 0);
  const uint32_t decoder = player ? LoadU32(base, player) : 0;
  const uint32_t frame_table = player ? LoadU32(base, player + 8) : 0;
  const uint32_t draw_parameters = player ? LoadU32(base, player + 104) : 0;
  const uint32_t plane_y = player ? LoadU32(base, player + 108) : 0;
  const uint32_t plane_cr = player ? LoadU32(base, player + 112) : 0;
  const uint32_t plane_cb = player ? LoadU32(base, player + 116) : 0;
  const uint32_t plane_a = player ? LoadU32(base, player + 120) : 0;
  const uint32_t state_96 = player ? LoadU8(base, player + 96) : 0;
  const uint32_t state_97 = player ? LoadU8(base, player + 97) : 0;
  const uint32_t state_98 = player ? LoadU8(base, player + 98) : 0;
  const uint32_t state_99 = player ? LoadU8(base, player + 99) : 0;
  const uint32_t state_100 = player ? LoadU8(base, player + 100) : 0;
  const uint64_t sequence =
      watching ? g_tv_script_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1 : 0;

  __imp__sub_827BB138(ctx, base);

  const uint32_t result = ctx.r3.u32;
  ObserveTvBinding(base, player, binding_caller, true, result);
  if (watching) {
    g_tv_last_bink_sequence.store(sequence, std::memory_order_relaxed);
    g_tv_last_bink_result.store(result, std::memory_order_relaxed);
  }
  if (watching && ConsumeTvEventTraceBudget()) {
    const char* reason = result       ? "effect-binding-applied"
                         : !player    ? "no-player"
                         : !decoder   ? "no-decoder"
                         : !state_100 ? "not-ready"
                                      : "resource-unavailable";
    REXLOG_INFO(
        "gta4-tv-bink-draw-result: session={} sequence={} movie={} caller={:08X} "
        "player={:08X} decoder={:08X} frame-table={:08X} parameters={:08X} "
        "state={},{},{},{},{} parameter-ids={:08X},{:08X},{:08X},{:08X} "
        "result={} reason={}",
        g_tv_session_id.load(std::memory_order_relaxed), sequence,
        g_tv_last_movie_sequence.load(std::memory_order_relaxed), uint32_t(ctx.lr), player, decoder,
        frame_table, draw_parameters, state_96, state_97, state_98, state_99, state_100, plane_y,
        plane_cr, plane_cb, plane_a, result, reason);
  }
}

extern "C" void sub_828C15C8(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_828C15C8(ctx, base);
    return;
  }

  const bool watching = g_tv_watching.load(std::memory_order_relaxed);
  const uint32_t fade = ctx.r3.u32;
  const uint32_t fade_amount_bits = fade ? LoadU32(base, fade) : 0;
  const uint32_t fade_color = fade ? LoadU32(base, fade + 8) : 0;
  const uint32_t fade_flags = fade ? LoadU32(base, fade + 12) : 0;
  const bool previous_active = g_tv_final_path_active;
  const uint32_t previous_resolve_count = g_tv_final_resolve_count;
  const uint64_t previous_sequence = g_tv_final_sequence;
  const uint64_t sequence =
      watching ? g_tv_script_event_sequence.fetch_add(1, std::memory_order_relaxed) + 1 : 0;
  g_tv_final_path_active = watching;
  g_tv_final_resolve_count = 0;
  g_tv_final_sequence = sequence;

  __imp__sub_828C15C8(ctx, base);

  const uint32_t resolve_count = g_tv_final_resolve_count;
  if (watching && ConsumeTvEventTraceBudget()) {
    const char* path = !resolve_count ? "direct-present"
                       : fade         ? "fade-resolve"
                                      : "ordinary-resolve";
    REXLOG_INFO(
        "gta4-tv-final-path: session={} sequence={} movie={} rect={} bink={}:{} "
        "caller={:08X} fade={:08X} fade-amount-bits={:08X} "
        "fade-color={:08X} fade-flags={:08X} resolves={} path={}",
        g_tv_session_id.load(std::memory_order_relaxed), sequence,
        g_tv_last_movie_sequence.load(std::memory_order_relaxed),
        g_tv_last_rect_sequence.load(std::memory_order_relaxed),
        g_tv_last_bink_sequence.load(std::memory_order_relaxed),
        g_tv_last_bink_result.load(std::memory_order_relaxed), uint32_t(ctx.lr), fade,
        fade_amount_bits, fade_color, fade_flags, resolve_count, path);
  }

  g_tv_final_path_active = previous_active;
  g_tv_final_resolve_count = previous_resolve_count;
  g_tv_final_sequence = previous_sequence;
}

extern "C" void sub_826273A0(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_826273A0(ctx, base);
    return;
  }

  // Complete retail behavior: this function is exactly the one-byte commit
  // used by MUTE_GAMEWORLD_AND_POSITIONED_RADIO_FOR_TV.
  const bool watching = ctx.r4.u8 != 0;
  StoreU8(base, kTvMuteGlobal, ctx.r4.u8);

  const bool was_watching = g_tv_watching.exchange(watching, std::memory_order_relaxed);
  if (watching == was_watching) {
    return;
  }
  if (watching) {
    const uint64_t session = g_tv_session_id.fetch_add(1, std::memory_order_relaxed) + 1;
    g_tv_trace_present_remaining.store(kTvTracePresentBudget, std::memory_order_relaxed);
    g_tv_trace_event_remaining.store(kTvTraceEventBudget, std::memory_order_relaxed);
    g_tv_last_movie_sequence.store(0, std::memory_order_relaxed);
    g_tv_last_rect_sequence.store(0, std::memory_order_relaxed);
    g_tv_last_bink_sequence.store(0, std::memory_order_relaxed);
    g_tv_last_bink_result.store(0, std::memory_order_relaxed);
    REXLOG_INFO(
        "gta4-tv-session: event=begin session={} guest-global={:08X} "
        "present-budget={} event-budget={}",
        session, kTvMuteGlobal, kTvTracePresentBudget, kTvTraceEventBudget);
  } else {
    const uint64_t session = g_tv_session_id.load(std::memory_order_relaxed);
    g_tv_trace_present_remaining.store(0, std::memory_order_relaxed);
    g_tv_trace_event_remaining.store(0, std::memory_order_relaxed);
    REXLOG_INFO("gta4-tv-session: event=end session={} guest-global={:08X}", session,
                kTvMuteGlobal);
  }
}

extern "C" void sub_82A467D8(PPCContext& ctx, uint8_t* base) {
  if (!IsNativeMode()) {
    __imp__sub_82A467D8(ctx, base);
    return;
  }

  quest_xr::ThreadRole("render");  // The game render thread
#if defined(__ANDROID__)
  t_m28_present_thread = true;  // T-hold: only this thread decides and drops
#endif
  const uint32_t device = ctx.r3.u32;
  const uint32_t submitted_frame = LoadU32(base, device + kSubmittedFrameOffset) + 1;
  StoreU32(base, device + kSubmittedFrameOffset, submitted_frame);
  StoreU8(base, device + 10941, LoadU8(base, device + 10941) & uint8_t(0xEF));
  StoreAllDirty(base, device);

  PresentCommand command{};
  command.device = device;
  command.frontbuffer_texture = ctx.r4.u32;
  if (command.frontbuffer_texture) {
    for (uint32_t index = 0; index < std::size(command.frontbuffer_fetch); ++index) {
      command.frontbuffer_fetch[index] =
          LoadU32(base, command.frontbuffer_texture + 28 + index * sizeof(uint32_t));
    }
  }
  command.diagnostic_present_id = g_tv_present_id.fetch_add(1, std::memory_order_relaxed) + 1;
#if defined(__ANDROID__)
  quest_xr::FramePresented(command.diagnostic_present_id);  // Frame -> pose
  quest_xr::M61GuestPresent(submitted_frame);  // gta4_quest_m61 bits 1 / 4; else one load
#endif
  command.diagnostic_tv_session_id = g_tv_session_id.load(std::memory_order_relaxed);
  command.diagnostic_tv_final_sequence = g_tv_final_sequence;
  command.diagnostic_tv_movie_sequence = g_tv_last_movie_sequence.load(std::memory_order_relaxed);
  command.diagnostic_tv_rect_sequence = g_tv_last_rect_sequence.load(std::memory_order_relaxed);
  command.diagnostic_tv_bink_sequence = g_tv_last_bink_sequence.load(std::memory_order_relaxed);
  command.diagnostic_tv_bink_result = g_tv_last_bink_result.load(std::memory_order_relaxed);
  command.diagnostic_guest_caller = ctx.lr;
  command.diagnostic_origin = ctx.lr == kMainPresentCaller     ? 1
                              : ctx.lr == kWorkerPresentCaller ? 2
                                                               : 0;
  command.diagnostic_persisted_texture = device + kPersistedPresentTextureOffset;
  for (uint32_t index = 0; index < std::size(command.diagnostic_persisted_fetch); ++index) {
    command.diagnostic_persisted_fetch[index] =
        LoadU32(base, command.diagnostic_persisted_texture + 28 + index * sizeof(uint32_t));
  }
  command.diagnostic_trace =
      g_tv_watching.load(std::memory_order_relaxed) && ConsumeTvPresentTraceBudget();
  // The descriptor hashes feed only the TV present-source logs of a traced
  // present; gta4_quest_lean_state 2 skips them otherwise.
  if (command.diagnostic_trace || QuestLeanHookStateMode() != 2) {
  if (command.frontbuffer_texture) {
    command.diagnostic_requested_descriptor_hash =
        XXH3_64bits(GuestPointer(base, command.frontbuffer_texture), kPresentDescriptorSize);
  }
  command.diagnostic_persisted_descriptor_hash =
      XXH3_64bits(GuestPointer(base, command.diagnostic_persisted_texture), kPresentDescriptorSize);
  command.diagnostic_descriptor_equal =
      command.frontbuffer_texture != 0 &&
      std::memcmp(GuestPointer(base, command.frontbuffer_texture),
                  GuestPointer(base, command.diagnostic_persisted_texture),
                  kPresentDescriptorSize) == 0;
  }
  command.diagnostic_device_flag_10941 = LoadU8(base, device + kPresentFlag10941Offset);
  command.diagnostic_device_flag_10942 = LoadU8(base, device + kPresentFlag10942Offset);
  command.diagnostic_force_content_probe = command.diagnostic_trace;
  {
    std::lock_guard lock(g_native_resolution_mutex);
    command.width = g_native_resolution.render_width;
    command.height = g_native_resolution.render_height;
    command.display_width = g_native_resolution.display_width;
    command.display_height = g_native_resolution.display_height;
  }
  command.submitted_frame = submitted_frame;
  if (const uint64_t dropped = GetNativeLightTraceDroppedRecords(); dropped) {
    static std::atomic<uint64_t> last_reported_drops{0};
    if (last_reported_drops.exchange(dropped, std::memory_order_relaxed) != dropped) {
      REXLOG_WARN(
          "gta4-native-light-trace: point=frame-completion frame={} dropped={} "
          "capture-complete=0",
          submitted_frame, dropped);
    }
  }
  if (command.diagnostic_trace) {
    const uint64_t requested_fetch_hash =
        XXH3_64bits(command.frontbuffer_fetch, sizeof(command.frontbuffer_fetch));
    const uint64_t persisted_fetch_hash =
        XXH3_64bits(command.diagnostic_persisted_fetch, sizeof(command.diagnostic_persisted_fetch));
    REXLOG_INFO(
        "gta4-tv-present-title: session={} present={} frame={} final={} movie={} "
        "rect={} bink={}:{} origin={} caller={:08X} "
        "device={:08X} requested={:08X} persisted={:08X} descriptor-equal={} "
        "descriptor-hash={:016X}/{:016X} fetch-hash={:016X}/{:016X} "
        "flags={:02X}/{:02X} force-probe={}",
        command.diagnostic_tv_session_id, command.diagnostic_present_id, command.submitted_frame,
        command.diagnostic_tv_final_sequence, command.diagnostic_tv_movie_sequence,
        command.diagnostic_tv_rect_sequence, command.diagnostic_tv_bink_sequence,
        command.diagnostic_tv_bink_result, TvPresentOriginName(command.diagnostic_origin),
        command.diagnostic_guest_caller, command.device, command.frontbuffer_texture,
        command.diagnostic_persisted_texture, command.diagnostic_descriptor_equal,
        command.diagnostic_requested_descriptor_hash, command.diagnostic_persisted_descriptor_hash,
        requested_fetch_hash, persisted_fetch_hash, command.diagnostic_device_flag_10941,
        command.diagnostic_device_flag_10942, command.diagnostic_force_content_probe);
  }
  g_last_present_frontbuffer.store(command.frontbuffer_texture, std::memory_order_relaxed);
  quest_xr::TdgPresent();  // TDG: the Present-to-Present interval in the class of the moment
  quest_xr::HitchPresent();  // HCH: cut the frame's counters, the hitch line / the 5 s summary
  QuestSourceSkipOnPresent(command, submitted_frame);  // Reflection source skip
  M28ShskipOnPresent(command);  // Ceiling arm 1: shadow-hold tag of this frame, decision for the next
  TholdOnPresent(command);  // T-hold: this frame's record / tag, the switches, the next frame's gate
  ShTitleOnPresent();  // S0 bit 8: the c56..c63 setter census (measurement only)
  SstOnPresent(base);  // The sun stagger log (cvar latch, frame, sst-* lines; log only)
  M53OnPresent(base);  // Cvar latch, m53-census / m53-arm lines, title dumps (quest/m53/m53_title.inc)
  SubmitNativeCommand(command);
  QuestC1OnPresent(device);  // C1 Sh2-Sh4: counters, cvars (every 8th), the next frame's latch
  QuestStatsOnPresent(base);  // phase/size/shadow statistics
  ctx.r3.u32 = device;
}

#include "gta4_help_trace_hooks.inc"
#include "gta4_fade_trace_hooks.inc"
#include "gta4_phone_trace_hooks.inc"
