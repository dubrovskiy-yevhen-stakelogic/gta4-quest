// R1, the O-V validator (amendments A-F). Part of quest/deferred, included by graphics_system.cpp
// after nd_capture.inc (member definitions of Gta4NativeGraphicsSystem inside
// rex::graphics::gta4_native). Recorder thread only.
//
// What it does. While gta4_quest_nd_light is non-zero (nd_capture.inc captures every
// recorded frame), every gta4_quest_nd_validate_period-th recorded frame takes one
// sample of the LEFT eye's light block (the first run of sun / mark / contribution
// draws into an eye-size RGBA16F HDR target, c813):
//  * chain sample: window copies of the HDR at S0 (before the first light-role
//    draw; plus the depth target's stencil), S1 (before the first mark or
//    contribution) and S2 (at V, the block's end). At V a compute pass
//    (nd_ov.comp, the transliterated light shaders of nd_light.glsl) replays
//    part P0 = the globals S0 -> S1 (base W0, real W1, the globals' stencil test
//    against ST) and part P1 = the locals S1 -> S2 (base W1, real W2) in title
//    order on the real G-buffer images, with the exact constant memory each draw
//    read (its three device addresses, D3) and the fp16 running sum in all six
//    rounding models (D2), then compares with the real HDR;
//  * step sample (gta4_quest_nd_validate_step 1, every second sample): the HDR is
//    copied right before (B_k) and after (A_k, at the next draw or V) the k-th
//    supported contribution of the block, and part P1 replays that single light
//    (mode 1, with the change classes cls[]): exact per-light ground truth. R1 fix D9:
//    the light is chosen at latch from the plan of the last block seen (built at V of
//    every sample, NdOvBuildStepPlan): the next family in rotation ps14, ps4, ps5, ps6,
//    ps9 that has a supported local whose sphere rect meets the left-eye window, and the
//    next such light of that family (its family ordinal); without a plan, the k-th of all.
//    R1b (D9 rest): candidates are first the lights with touched > 0 in the last chain
//    sample read back (most touched px first; the window plan only when no rotation family
//    has one), see ov-step-plan.
//    A step in which neither the replay nor the real HDR changed an RGB value of the
//    window (px_active 0) is ov-skip reason=step-empty, not summed (D8).
// R1 fix D1: the readback buffer starts with a fixed header (tag, the 4 stats blocks, the
// lights; nd_ov_host.h NdOvPlanLayout) that no window copy of any layout can reach; a
// window copy larger than its region is refused (region-size); the host zeroes the stats
// and plants a canary the GPU zero fill must clear, and the GPU writes the tag into
// canary[1] after the dispatch; after the fence every block passes NdOvStatsCheck
// (px + excl == rect px, every counter a subset of px, histograms partition px) or the
// sample is ov-skip reason=stats-corrupt (+ an ov-corrupt line) and not summed.
// Each copy point ends the open scope first (as the R0 ps41 probe does); the image is unchanged
// (STORE / LOAD). Nothing is drawn differently.
//
// Block membership (amendments A3, B4): sun and contribution draws by colour
// target 0 == the block's HDR, marks by depth target == the block's depth (a
// mark whose light-pass reuse failed has no colour target). A deferred_lighting
// draw with another role into the block's HDR / depth (role mismatch) does not end
// the block: the part it falls in is skipped (unsupported-role). Any other draw
// not in the block, and any non-draw command that may change GPU content
// (resolve, clear, handoff, present, texture lock / unlock, temporal update,
// post-fx, release; NdOvEndsBlock), ends it: V.
//
// Light selection at V (records of nd_capture.inc, NdLightFrameSlot(), committed
// = recorded draws only): command index in the part's range, colour target ==
// the HDR. Globals: P0 is skipped when any global is unsupported (family, VS,
// blend, texture, A2C, MRT, depth test; unsupported-global). Locals (P1 chain):
// unsupported ones (family, VS, blend, texture, A2C, MRT; NOT the depth test:
// amendment A1, it is coverage like the marks) are excluded by their sphere's
// screen rect (NdSphereRect; radius 1 / sqrt(c[b+5].x), else c[b+4].x, else the
// whole rect); a local without a VS base (unknown VS kind) skips P1. A global
// among the locals skips P1 (unsupported-global). More than 256 lights skips P1.
// Alpha of P1 is informational when any applied local writes it (8.3a).
//
// Inputs (D4): every stage of a light's family (NdFamilyTextureMask) as the draw
// sampled it (view, the title's own VkSampler, the layout) in one 64-entry
// combined-image-sampler table, re-validated at V against native_texture_images_
// (view and layout unchanged, amendment D4); the host's implicit LOD per stage
// (NdImplicitLod, amendment C4).
//
// Readback after the slot fence (NdOvOnSlotCompleted): a tag word the GPU writes
// (vkCmdFillBuffer after the dispatches) proves the recording ran; otherwise the
// sample is dropped (not-executed). A sample pending for more than 8 latched
// frames is dropped (lost; amendment D2).
//
// Refused environments (logged once, skip reason=objects): the SPIR-V header is a
// placeholder, no compute on the native queue, shaderSampledImageArrayDynamicIndexing
// unsupported, debug.gta4.layered_twins / debug.gta4.multiview (layered eye images)
// or debug.gta4.fast_mul (rewrites our module) set at launch.
//
// Cvars (hot reload, default off; validate_period defaults to 30 but does nothing
// while gta4_quest_nd_light is 0, amendment E-d):
//  * gta4_quest_nd_validate_period N  validate every N-th recorded frame (0 = capture only)
//  * gta4_quest_nd_validate_step 1     every second sample is a step sample
//  * gta4_quest_nd_validate_dump K     edge: each new non-zero value dumps the next sample
//  * gta4_quest_nd_validate_flags      bits 0-2 primary model (D7: 0 = model 2, the default;
//                                      1..5 = that model, 7 = model 0), 3 flip NDC y, 4 invert
//                                      the half-pixel convention, 5 GPU selftest (edge 0->1;
//                                      runs as a frame of its own), 6 log every light line,
//                                      7 no attenuation early-out, 8-11 bracket test k (fp32
//                                      ULP of P; 0 = the default 1, 15 = off; amendment C1),
//                                      16 dump P0 (not P1) of a chain sample (D3; R1b D19: a
//                                      sample without P0, e.g. a step sample, then dumps
//                                      nothing and the dump waits for the next chain sample
//                                      with P0, ov-dump-wait), 17-20 shadow-edge margin e of
//                                      the ps0 / ps1 PCF (2^-e texels; 0 = the default 1/32,
//                                      15 = off; D18). R1c follow-ups (D19): 13 the bracket also
//                                      moves the analytic ray (ndRayAt) k ULP, 14 (with 13) the
//                                      ray only, P stays (nd_ov_host.h NdOvBracketPushFlags);
//                                      21-24 env-edge margin e of the stage-6 reflection lookups
//                                      (2^-e texels of the sampled mip; 0 = the default 12,
//                                      15 = off; NdOvEnvMarginCode)
// R1c:
//  * G5 crit. 3: a P1 dump is chosen at readback: when the P1 block (variant 0) has fewer than
//    5 px with primary ULP > 2 (nd_ov_host.h NdOvP1DumpChoice) no file is written and the
//    request stays armed for the next sample (ov-dump-defer); after 100 deferrals the next P1 is
//    written anyway (forced=1). A sample dropped after its dump was recorded (not-executed,
//    stats-corrupt, step-empty, lost) re-arms the request too.
//  * dump directory: every written dump first removes the <digits>_P0_* / _P1_* files there
//    (was: only the first dump of the process), so a pulled folder holds one dump.
//  * the two compute pipelines are created on a background thread (was: 13 s on the frame
//    thread at the first enable); samples (and the selftest, which stays armed) wait as
//    ov-skip reason=objects-building (counted in ov-sum only) until they are ready.
//
// Logs (GTA4ND; field order fixed; fields after the spec's are additions, appended):
//   nd-light ov-skip n=<sample> f=<frame> reason=<...> part=<P0|P1|->
//   nd-light ov n=.. f=.. submitted=.. part=.. type=<chain|step> k=<ordinal|-> lights=..
//     excluded_lights=.. rect=x,y,wxh win=.. vrs=.. fov=.. px=.. excl=.. touched=..
//     stencil_pass=<n|-> exact=m0/../m5 exact_rgb=.. max_rgb=.. max_a=.. best=.. primary=..
//     hist_rgb=12 hist_a=12 signed_mean=%.4f max_at=x,y echo_bad=.. alpha=<cmp|info>
//     provisional=<0/1> cmds=<contribution commands in range> recs=<records> late=<light
//     draws into the HDR after V> end=<what ended the block> filter=<lights with a
//     min != mag / aniso stage> variant=<0; the module variant, 1 reserved for the
//     precise build (amendment C2)> bracket_k=<k, 0 off> bracket=<NdOvStats::bracket[0..6]:
//     bracketed/consistent/outside/max ULP outside/variant/variant inexact/fp16-subnormal>
//     gloss=<NdOvStats::gloss[0..7]> ray_cached=<0/1: P0's sun ray map is the last local
//     map of an earlier sample with bitwise the same camera, projection and viewport>
//     step_fam=<family|-> step_j=<family ordinal|-> (D9; k= is the global ordinal stepped)
//     active=<px a light applied to RGB or the real RGB changed> exact_active=6
//     exact_rgb_active=6 (D8) best_hist_rgb=12 best_hist_a=12 best_signed_mean=%.4f
//     best_max_at=x,y (D7: the best model's) fill=<ok|fill-lost: the D1 canary>
//     (D10: with alpha=info hist_a / max_a count the active px only)
//     base=<current|owner|clear|detached: what the part's base copy holds, R1b D2,
//     nd_ov_host.h NdOvBaseMode> shadow_edge=<edge px, D18> shadow=<NdOvStats::shadow[0..7]:
//     PCF px/edge/edge mismatch/edge gt2/non-edge gt2/non-edge max ULP/non-edge outside/
//     edge outside> shadow_margin=<e: 2^-e texels, 0 off>
//     (R1c D19) bracket_ray=<p|p+ray|ray> env=<env-edge px/env-edge non-shadow-edge gt2 px/max ULP
//     off both edges> env_margin=<e, 0 off> off_edges_gt2=<shadow[4] - env[1]>
//     (G5 crit. 3) gt2=<px with primary ULP > 2>
//   nd-light ov-corrupt n=.. f=.. part=.. variant=.. type=.. check=<NdOvStatsCheck> canary=..
//     canary0=.. canary1=.. rect_px=.. px=.. excl=.. touched=.. active=.. win=..  (D1)
//   nd-light ov-step-empty n=.. k=.. step_fam=.. step_j=.. px=.. touched=.. win=..  (D8)
//   nd-light ov-fam n=.. part=.. fam=.. lights=.. touched=.. mismatch=.. gt2=.. max=..
//     signed_mean=%.4f outside=<px outside the bracket> variant=.. px=.. sole_px=..
//     sole_mismatch=.. sole_gt2=.. sole_max=.. sole_signed_mean=%.4f sole_outside=..
//     (D6: touched = (pixel, light) pairs; mismatch .. outside count every px a light of the
//     family changed, px= those px, signed_mean = signed / (3 * px); sole_* the px that only
//     this family changed: the unambiguous attribution. Per-light lines stay last toucher.)
//   nd-light ov-light n=.. i=.. fam=.. rec=.. occ=.. seq=.. touched=.. mismatch=.. gt2=..
//     max=.. [cls=c0,c1,c2,c3] outside=<px>
//   nd-light ov-sum samples=.. skipped=reason:n,.. model_exact=6 ratios best=..
//     fam=f:touched/mismatch/gt2/max/signed_mean/outside,.. step_lights=..
//     worst=rec:gt2/touched,.. p0_exact=6 ratios step_exact=6 ratios (D8: over the active px
//     of step samples) precise_exact=.. precise_outside=.. pending=.. busy=.. fill_lost=..
//     step_px=<active px summed> fam_px=f:px,.. fam_sole=f:px/mismatch/gt2/max/signed/outside
//     (D10: a ratio with nothing compared prints "-")
//   (G4 / G5 gate on bracket outside / fam outside; G6: P0 picks the source rounding,
//   step samples the sum rounding: p0_exact / step_exact.)
//   nd-light selftest vectors=.. ok=.. bad=.. first_bad=<i>:<kind>:<in>-><got> expected <exp>
//     [contracted=<default-build fused vlen2 vectors>] [precise_ok=.. precise_bad=..
//     precise_first_bad=..]  (D15 / D17: the same vectors on the
//     precise build, when it exists)
//   nd-light ov-sun n=.. i=<order> fam=.. vs=<vs0|..> vs_hash=.. ps_hash=.. exact_vs=<0/1: the
//     hashed vs0, maps from VS c12-c14 / c208-c209 (D4)> vs_c208=x,y,z,w vs_c209=x,y,z,w
//     ps_c208=.. ps_c209=.. st=en,func,ref,mask,wmask,pass,fail,zfail two=<0/1>
//     ccw=func,ref,mask,wmask,pass,fail,zfail depth=en,func,write cull=.. uv_map=4 ray0=3
//     (one per global of a chain sample at V; D2 / D4: the captured state the draw used)
//   nd-light ov-stencil n=.. px=.. sun_written=<px whose real RGB differs from the base RGB
//     (R1b D2: RGB as `touched` compares; was RGBA)> pass=<px the first global's captured
//     stencil test passes on ST> written_fail=<written px that test rejects>
//     test=en,func,ref,mask hist=byte:px/written/pass,..  (P0 of a chain sample, after the
//     fence, from the ST / base / real window copies; D2) base=<NdOvBaseMode of W0>
//     st_base=<current|clear: the S0 stencil, clear = the scope's load-op clear 0>
//     p0_unwritten=<px the test passes whose real RGB equals the base RGB>
//     fail_real=<RRRRGGGGBBBBAAAA:n,..: the most frequent real RGBA16 of the px the test
//     rejects, up to 3> fail_eq_base=<rejected px whose real RGBA equals the base>
//     fail_other=<rejected px with other values> sun_written_rgba=<the old RGBA count>
//   nd-light ov-dump-wait n=.. reason=<step|no-p0>  (flags bit 16: the dump waits for P0)
//   nd-light ov-dump n=.. -> <user folder>/nd_validate/<n>_*   (P0 adds <n>_P0_stencil.pgm,
//     the ST byte, and <n>_P0_written.pgm, 255 where the real HDR RGB differs from the base;
//     R1b D18: <n>_P0_pcf.pgm (0 no PCF, else 40 + 50 * lit taps), <n>_P0_shadow_edge.pgm
//     (255 edge) and <n>_P0_shadowmap.pfm, the stage-15 shadow map of the first ps0 / ps1
//     global as sampled (R32F / D32F; other formats .raw), its size / format in meta.txt)
//     R1b G5 crit. 3: every dump adds <n>_<part>_ulp16.pgm (exact primary max RGB ULP, 16-bit
//     big-endian; excluded px 65535) and <n>_<part>_depth.pfm (the block depth target's depth
//     in the window at V, "Pf" bottom to top, UNORM normalized; meta.txt line 1 ends
//     "depth_format <VkFormat|0>"): quest/tools/nd/r1_dump_view.py maps depth discontinuities
//     and counts the gt2 px on them.
//   nd-light ov-dump-clear dir=.. removed=<n>/<found>  (R1b: the first dump of the session
//     removes the <digits>_P0_* / <digits>_P1_* files of earlier runs; R1c: every dump does)
//   nd-light ov-dump-defer n=.. part=P1 gt2=<px> min=5 deferred=<n>  (R1c G5 crit. 3: no files,
//     the request stays armed); ov-dump adds gt2=.. forced=<0|1> request=<edge count>
//     P0 dumps add <n>_P0_env_edge.pgm (255 env edge, D19)
//   nd-light ov objects building / ov objects ready ... build_ms=..  (R1c: background thread)
//   nd-light ov-step-plan n=<step sample> src=<touched|window|ordinal> fam=.. j=<ordinal|k<global>>
//     chain=<chain sample of the touched data|-> cands=fam:<touched>/<window>/<supported>:<why>,..
//     (R1b D9 rest, at each step latch; why = touched / window / untouched / no-window / absent /
//     no-plan, nd_ov_host.h NdOvStepWhyText)
// signed_mean of the ov line = signed_rgb[primary] / (3 * touched).

REXCVAR_DEFINE_UINT32(gta4_quest_nd_validate_period, 30, "GTA IV/Graphics/Native Renderer",
                      "R1 O-V: validate every N-th recorded frame while gta4_quest_nd_light is "
                      "non-zero (0 = capture only); logcat GTA4ND 'nd-light ov'")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_validate_step, 0, "GTA IV/Graphics/Native Renderer",
                      "R1 O-V: 1 = every second sample is a step sample (one light, exact "
                      "before/after ground truth)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_validate_dump, 0, "GTA IV/Graphics/Native Renderer",
                      "R1 O-V: edge triggered; each new non-zero value makes the next sample "
                      "write images to <user folder>/nd_validate")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_validate_flags, 0, "GTA IV/Graphics/Native Renderer",
                      "R1 O-V debug flags: bits 0-2 primary blend model (0 = model 2, 7 = "
                      "model 0), 3 flip NDC y, 4 "
                      "invert the half-pixel convention, 5 GPU selftest (edge), 6 log every light, "
                      "7 no attenuation early-out, 8-11 bracket k ULP (0 = 1, 15 = off), 16 dump "
                      "P0 instead of P1, 17-20 shadow-edge margin 2^-e texels (0 = 1/32, 15 = off), "
                      "13 bracket also moves the ray, 14 (with 13) ray only, 21-24 env-edge margin "
                      "2^-e texels (0 = 2^-12, 15 = off)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// The compute module (offline glslc, quest/tools/nd/build_nd_shaders.sh) at global
// scope like the other ND headers (a nested quest_nd would hide ::quest_nd here).
}  // namespace rex::graphics::gta4_native
#include <atomic>  // R1c: background pipeline creation
#include <thread>
#include "deferred/shaders/nd_ov_comp_spv.h"
#include "deferred/nd_ov_host.h"  // R1 fixes D1 / D7 / D8 / D9 / D10: host-side logic (tested)
namespace rex::graphics::gta4_native {

namespace {

// Due bits (NdOvCheck -> NdOvRecord).
constexpr uint32_t kNdOvDueS0 = 1u << 0;   // chain: HDR -> W0, stencil -> ST
constexpr uint32_t kNdOvDueS1 = 1u << 1;   // chain: HDR -> W1
constexpr uint32_t kNdOvDueB = 1u << 2;    // step: HDR -> W0 (before light k)
constexpr uint32_t kNdOvDueA = 1u << 3;    // step: HDR -> W1 (after light k)
constexpr uint32_t kNdOvDueV = 1u << 4;    // end of block: S2 (chain), dispatch
constexpr uint32_t kNdOvDueSelftest = 1u << 5;

// Buffer regions (one host-visible buffer, 256-byte aligned regions).
enum NdOvRegion : uint32_t {
  kNdOvW0,
  kNdOvW1,
  kNdOvW2,
  kNdOvSt,
  kNdOvNative,
  kNdOvAux,
  kNdOvLights,
  kNdOvStats,
  kNdOvSelfIn,
  kNdOvSelfOut,
  kNdOvTag,
  kNdOvDepth,  // R1b G5 crit. 3: dump samples, the depth target's depth aspect at V
  kNdOvRegionCount,
};
// D1: the layout comes from ::quest_nd::NdOvPlanLayout (nd_ov_host.h), same region order.
static_assert(uint32_t(kNdOvW0) == uint32_t(::quest_nd::kNdOvLayW0) &&
                  uint32_t(kNdOvW1) == uint32_t(::quest_nd::kNdOvLayW1) &&
                  uint32_t(kNdOvW2) == uint32_t(::quest_nd::kNdOvLayW2) &&
                  uint32_t(kNdOvSt) == uint32_t(::quest_nd::kNdOvLaySt) &&
                  uint32_t(kNdOvNative) == uint32_t(::quest_nd::kNdOvLayNative) &&
                  uint32_t(kNdOvAux) == uint32_t(::quest_nd::kNdOvLayAux) &&
                  uint32_t(kNdOvLights) == uint32_t(::quest_nd::kNdOvLayLights) &&
                  uint32_t(kNdOvStats) == uint32_t(::quest_nd::kNdOvLayStats) &&
                  uint32_t(kNdOvSelfIn) == uint32_t(::quest_nd::kNdOvLaySelfIn) &&
                  uint32_t(kNdOvSelfOut) == uint32_t(::quest_nd::kNdOvLaySelfOut) &&
                  uint32_t(kNdOvTag) == uint32_t(::quest_nd::kNdOvLayTag) &&
                  uint32_t(kNdOvDepth) == uint32_t(::quest_nd::kNdOvLayDepth) &&
                  uint32_t(kNdOvRegionCount) == uint32_t(::quest_nd::kNdOvLayCount),
              "NdOvRegion order");

constexpr uint32_t kNdOvMaxLights = ::quest_nd::kNdOvMaxLights;
constexpr uint32_t kNdOvMaxImages = ::quest_nd::kNdOvImageCount;
constexpr uint32_t kNdOvModels = ::quest_nd::kNdOvModelCount;
constexpr uint32_t kNdOvBins = ::quest_nd::kNdOvBinCount;
constexpr uint32_t kNdOvPendingTimeout = 8;  // latched frames
// Selftest input: NdSelftestVector::in per vector, 16-byte aligned (the shader reads uvec4s).
constexpr uint64_t kNdOvSelfInStride = (sizeof(::quest_nd::NdSelftestVector::in) + 15) / 16 * 16;

constexpr uint64_t NdOvAlign(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

// Vulkan handles from the uint64_t identities the capture stores (NativeVulkanHandleIdentity).
template <typename T>
T NdOvHandle(uint64_t value) {
  if constexpr (std::is_pointer_v<T>) {
    return reinterpret_cast<T>(static_cast<uintptr_t>(value));
  } else {
    return T(value);
  }
}

void NdOvSplit(uint64_t value, uint32_t out[2]) {
  out[0] = uint32_t(value);
  out[1] = uint32_t(value >> 32);
}

// Non-draw commands that cannot change what the light block reads or writes.
bool NdOvHarmlessCommand(CommandType type) {
  switch (type) {
    case CommandType::kRegisterShader:
    case CommandType::kRegisterVertexDeclaration:
    case CommandType::kSetRenderState:
    case CommandType::kSetPixelShader:
    case CommandType::kSetVertexShader:
    case CommandType::kSetVertexDeclaration:
    case CommandType::kSetTexture:
    case CommandType::kSetDepthStencil:
    case CommandType::kSetRenderTarget:
    case CommandType::kSetVertexStream:
    case CommandType::kSetIndexBuffer:
    case CommandType::kRenderPhaseMarker:
    case CommandType::kQueryDeviceCapabilities:
    case CommandType::kRegisterReflectionTarget:
    case CommandType::kRegisterVirtualResource:
    case CommandType::kQueryTemporalUpscaler:
    case CommandType::kUpdateEnvironmentalData:
    case CommandType::kQuestShadowDecision:  // T-hold (never retained; listed for completeness)
      return true;
    default:
      return false;
  }
}

const char* NdOvCommandName(CommandType type) {
  switch (type) {
    case CommandType::kResolve: return "resolve";
    case CommandType::kClear: return "clear";
    case CommandType::kDepthSurfaceHandoff: return "handoff";
    case CommandType::kPresent: return "present";
    case CommandType::kTextureLock: return "texture-lock";
    case CommandType::kResourceUnlock: return "unlock";
    case CommandType::kTemporalUpdate: return "temporal";
    case CommandType::kReleaseResource: return "release";
    default: return "command";
  }
}

bool NdOvIsLightRole(LightPassRole role) {
  return role == LightPassRole::kGlobalContribution ||
         role == LightPassRole::kLocalStencilSetup ||
         role == LightPassRole::kLocalContribution;
}

// Templates: NativeCommand is a private member type of the renderer (deduced here).
template <typename Command>
bool NdOvDeferredLightingDraw(const Command& command) {
  const auto* state = command.pipeline_state.get();
  if (!state) return false;
  for (const auto* shader : {state->vertex_shader_resource, state->pixel_shader_resource})
    if (shader && NdShortName(shader->filename).starts_with("deferred_lighting")) return true;
  return false;
}

template <typename Command>
uint64_t NdOvPsHash(const Command& command) {
  const auto* state = command.pipeline_state.get();
  return state && state->pixel_shader_resource ? state->pixel_shader_resource->hash : 0;
}
template <typename Command>
uint64_t NdOvVsHash(const Command& command) {
  const auto* state = command.pipeline_state.get();
  return state && state->vertex_shader_resource ? state->vertex_shader_resource->hash : 0;
}

std::string NdOvJoin(const uint32_t* values, size_t count, char separator) {
  std::string text;
  for (size_t i = 0; i < count; ++i) text += fmt::format("{}{}", i ? std::string(1, separator) : "", values[i]);
  return text;
}

// The left eye window of this frame in image pixels of a w x h eye image (the R0
// probe's rounding); the whole image when the frame has no windows.
bool NdOvLeftWindow(uint32_t w, uint32_t h, VkRect2D& rect) {
  rect = {{0, 0}, {w, h}};
#if REX_PLATFORM_ANDROID
  float offset[4], left[4], right[4];
  if (quest_stereo::NdEyeClipInfo(offset, left, right)) {
    const int32_t x0 = std::max(0, int32_t(std::floor(left[0] * float(w))));
    const int32_t y0 = std::max(0, int32_t(std::floor(left[1] * float(h))));
    const int32_t x1 = std::min(int32_t(w), int32_t(std::ceil(left[2] * float(w))));
    const int32_t y1 = std::min(int32_t(h), int32_t(std::ceil(left[3] * float(h))));
    if (x1 > x0 && y1 > y0) {
      rect = {{x0, y0}, {uint32_t(x1 - x0), uint32_t(y1 - y0)}};
      return true;
    }
  }
#endif
  return false;
}

std::string NdOvJoinU64(const uint64_t* values, size_t count, char separator) {
  std::string text;
  for (size_t i = 0; i < count; ++i) text += fmt::format("{}{}", i ? std::string(1, separator) : "", values[i]);
  return text;
}

// R1b G5 crit. 3: bytes per texel of a depth-aspect buffer copy (Vulkan "copies of the depth
// aspect": D24 as X8_D24_UNORM_PACK32, D32 as D32_SFLOAT, D16 as D16_UNORM); 0 unsupported.
uint32_t NdOvDepthTexelBytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_D16_UNORM_S8_UINT: return 2;
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT: return 4;
    default: return 0;
  }
}
// One copied depth texel as the float the depth test compares (UNORM normalized).
float NdOvDepthValue(VkFormat format, const uint8_t* texel) {
  switch (NdOvDepthTexelBytes(format)) {
    case 2: {
      uint16_t v;
      std::memcpy(&v, texel, 2);
      return float(v) / 65535.0f;
    }
    case 4: {
      uint32_t v;
      std::memcpy(&v, texel, 4);
      if (format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_D32_SFLOAT_S8_UINT)
        return std::bit_cast<float>(v);
      return float(double(v & 0xFFFFFFu) / 16777215.0);
    }
    default: return 0.0f;
  }
}

// The dump folder's own files (<digits>_P0_* / <digits>_P1_*), the only ones R1b clears.
bool NdOvIsDumpFile(const std::string& name) {
  size_t i = 0;
  while (i < name.size() && name[i] >= '0' && name[i] <= '9') ++i;
  return i > 0 && name.size() > i + 4 && name[i] == '_' && name[i + 1] == 'P' &&
         (name[i + 2] == '0' || name[i + 2] == '1') && name[i + 3] == '_';
}

// ---- adapters to B's nd_raymap.h (amendments C4, C5, C6) ----
// Screen transform of one captured draw: its effective VkViewport (physical px;
// the requested one scaled by physical / logical when the capture has none) and
// the half-pixel offsets of its logical size.
::quest_nd::NdScreenXform NdOvXform(const ::quest_nd::NdDrawCapture& d, uint32_t conv) {
  float viewport[4];
  if (!d.viewport_empty && d.vk_viewport[2] != 0.0f && d.vk_viewport[3] != 0.0f) {
    std::memcpy(viewport, d.vk_viewport, sizeof(viewport));
  } else {
    ::quest_nd::NdVkViewportFromRequested(d.viewport, d.logical_width, d.logical_height, d.width,
                                          d.height, viewport);
  }
  return ::quest_nd::NdMakeScreenXform(viewport, d.logical_width ? d.logical_width : d.width,
                                       d.logical_height ? d.logical_height : d.height, conv);
}

// VS bank register r component c of a light draw (c208..c226), 0 outside.
float NdOvVsLight(const ::quest_nd::NdDrawCapture& d, uint32_t r, uint32_t c) {
  if (r < 208) return 0.0f;
  const uint32_t index = (r - 208) * 4 + c;
  return index < 76 ? d.vs_light[index] : 0.0f;
}

// VS c8..c11 (rows) and c15 (camera) of the draw's bank. A local light's map is based
// at the float matrix's projection centre plus (c15 - C) * inv_ws, with inv_ws estimated
// from the light volume (centre c[b+1], radius 1 / sqrt(c[b+5].x), else c[b+4].x;
// nd_raymap.h NdLightInvWsEstimate): without it the residual is (c15 - C) / ws.
::quest_nd::NdRayMap NdOvRayMap(const ::quest_nd::NdDrawCapture& d, uint32_t conv) {
  double inv_ws = 0.0;
  if (const uint32_t b = ::quest_nd::NdVsBase(::quest_nd::NdVsKind(d.vs_kind))) {
    const float centre[3] = {NdOvVsLight(d, b + 1, 0), NdOvVsLight(d, b + 1, 1),
                             NdOvVsLight(d, b + 1, 2)};
    const float inv_sq = NdOvVsLight(d, b + 5, 0);
    const float plain = NdOvVsLight(d, b + 4, 0);
    float radius = 0.0f;
    if (inv_sq > 0.0f && std::isfinite(inv_sq)) radius = 1.0f / std::sqrt(inv_sq);
    else if (plain > 0.0f && std::isfinite(plain)) radius = plain;
    inv_ws = ::quest_nd::NdLightInvWsEstimate(d.vs_c8_15, centre, radius);
  }
  return ::quest_nd::NdRayMapFromWvp(d.vs_c8_15, &d.vs_c8_15[(15 - 8) * 4], NdOvXform(d, conv),
                                     inv_ws);
}

// Global maps: from vs0 itself when the draw's VS is the hashed vs0 (D4: VS c12..c14 =
// vs_c8_15[16..27], c208..c209 = vs_light[0..7]; exact = true); otherwise provisional, the
// ray borrowed from a local light's map.
bool NdOvSunMaps(const ::quest_nd::NdDrawCapture& d, uint32_t conv,
                 const ::quest_nd::NdRayMap* local, float uv_map[4], ::quest_nd::NdRayMap* ray,
                 bool& borrowed, bool& exact) {
  exact = ::quest_nd::NdSunVsSupported(d.vs_hash);
  if (exact) {
    borrowed = false;
    return ::quest_nd::NdSunMapsVs0(&d.vs_c8_15[(12 - 8) * 4], d.vs_light, NdOvXform(d, conv),
                                    uv_map, ray);
  }
  const bool ok = ::quest_nd::NdSunMaps(&d.vs_c8_15[(12 - 8) * 4], d.vs_light, NdOvXform(d, conv),
                                        local, uv_map, ray);
  borrowed = ok && local != nullptr;
  return ok;
}

// gDeferredProjParams of a family's PS bank (ps0 c208, ps4/5/6/9 c209, ps14 c213);
// null for other families.
const float* NdOvProjParams(const ::quest_nd::NdDrawCapture& d) {
  switch (d.family) {
    case ::quest_nd::kNdFamPs0:
    case ::quest_nd::kNdFamPs1:
    case ::quest_nd::kNdFamPs2:
    case ::quest_nd::kNdFamPs3: return &d.ps_c208_213[0];
    case ::quest_nd::kNdFamPs4:
    case ::quest_nd::kNdFamPs5:
    case ::quest_nd::kNdFamPs6:
    case ::quest_nd::kNdFamPs9: return &d.ps_c208_213[4];
    case ::quest_nd::kNdFamPs14: return &d.ps_c208_213[(213 - 208) * 4];
    default: return nullptr;
  }
}

// What makes a local light's ray map the sun's map as well (NdOvState::RayCache).
template <typename Cache>
void NdOvRayCacheStore(Cache& cache, const ::quest_nd::NdDrawCapture& d, uint32_t conv,
                       const ::quest_nd::NdRayMap& map) {
  const float* proj = NdOvProjParams(d);
  cache.ok = map.ok && proj;
  if (!cache.ok) return;
  cache.map = map;
  std::memcpy(cache.view_inverse, d.ps_c12_15, sizeof(cache.view_inverse));
  std::memcpy(cache.proj, proj, sizeof(cache.proj));
  std::memcpy(cache.vk_viewport, d.vk_viewport, sizeof(cache.vk_viewport));
  std::memcpy(cache.viewport, d.viewport, sizeof(cache.viewport));
  std::memcpy(cache.frag_scale, d.frag_scale, sizeof(cache.frag_scale));
  cache.logical_width = d.logical_width;
  cache.logical_height = d.logical_height;
  cache.width = d.width;
  cache.height = d.height;
  cache.viewport_empty = d.viewport_empty;
  cache.conv = conv;
}
template <typename Cache>
bool NdOvRayCacheMatches(const Cache& cache, const ::quest_nd::NdDrawCapture& sun, uint32_t conv) {
  const float* proj = NdOvProjParams(sun);
  return cache.ok && proj && cache.conv == conv &&
         std::memcmp(cache.view_inverse, sun.ps_c12_15, sizeof(cache.view_inverse)) == 0 &&
         std::memcmp(cache.proj, proj, sizeof(cache.proj)) == 0 &&
         std::memcmp(cache.vk_viewport, sun.vk_viewport, sizeof(cache.vk_viewport)) == 0 &&
         std::memcmp(cache.viewport, sun.viewport, sizeof(cache.viewport)) == 0 &&
         std::memcmp(cache.frag_scale, sun.frag_scale, sizeof(cache.frag_scale)) == 0 &&
         cache.logical_width == sun.logical_width && cache.logical_height == sun.logical_height &&
         cache.width == sun.width && cache.height == sun.height &&
         cache.viewport_empty == sun.viewport_empty;
}

void NdOvSphereRect(const ::quest_nd::NdDrawCapture& d, uint32_t conv, const float centre[3],
                    float radius, float rect[4]) {
  ::quest_nd::NdSphereRect(d.vs_c8_15, centre, radius, NdOvXform(d, conv), rect);
}

// Host implicit LOD of a stage the family samples with an implicit LOD (0 for the
// others): locals uv = (|pix| + 0.51) * cScreen.zw (cScreen = PS c208, ps14 c212);
// the sun uv = (gid + 0.5) * uv_map.xy + uv_map.zw.
float NdOvImplicitLod(const ::quest_nd::NdDrawCapture& d, uint32_t stage, const float uv_map[4]) {
  if (!(::quest_nd::NdFamilyImplicitLodMask(d.family) & (1u << stage))) return 0.0f;
  const ::quest_nd::NdTexCapture& t = d.tex[stage];
  if (::quest_nd::NdFamilyIsGlobal(d.family))
    return ::quest_nd::NdSunStageLod(uv_map, t.width, t.height);
  const uint32_t reg = d.family == ::quest_nd::kNdFamPs14 ? 212 : 208;
  const float* cscreen = &d.ps_c208_213[(reg - 208) * 4];
  return ::quest_nd::NdLocalStageLod(d.frag_scale, cscreen[2], cscreen[3], t.width, t.height);
}

// D9: the step plan of one block: its supported locals (the records NdOvCheck's
// supported_contribution() counts: a local family, a supported VS kind, no A2C; committed
// recorded draws into `hdr_handle` with command index in [first_cmd, end_cmd)) in command
// order, numbered per family; the family ordinals whose conservative sphere rect
// (NdSphereRect; radius 1 / sqrt(c[b+5].x), else c[b+4].x, else the whole image) meets the
// window are the candidates. A local without a usable sphere is a candidate (conservative).
::quest_nd::NdOvStepPlan NdOvBuildStepPlan(const ::quest_nd::NdFrameSlot& slot, uint32_t hdr_handle,
                                           uint32_t first_cmd, uint32_t end_cmd, uint32_t conv,
                                           const VkRect2D& window) {
  ::quest_nd::NdOvStepPlan plan;
  std::vector<const ::quest_nd::NdDrawCapture*> recs;
  for (const ::quest_nd::NdLightRecord& r : slot.lights) {
    const ::quest_nd::NdDrawCapture& d = r.d;
    if (d.hdr_handle != hdr_handle || !(d.flags & ::quest_nd::kNdRecRecorded)) continue;
    if (d.command_index < first_cmd || d.command_index >= end_cmd) continue;
    recs.push_back(&d);
  }
  std::sort(recs.begin(), recs.end(), [](const auto* a, const auto* b) {
    return a->command_index != b->command_index ? a->command_index < b->command_index
                                                : a->seq < b->seq;
  });
  for (const ::quest_nd::NdDrawCapture* d : recs) {
    const uint32_t family = d->family;
    if (family >= ::quest_nd::kNdFamSupportedCount || ::quest_nd::NdFamilyIsGlobal(uint8_t(family)))
      continue;
    const ::quest_nd::NdVsKind kind = ::quest_nd::NdVsKind(d->vs_kind);
    if (!::quest_nd::NdVsKindSupported(kind) || (d->flags & ::quest_nd::kNdRecA2C)) continue;
    const uint32_t j = plan.count[family]++;
    ++plan.supported;
    const uint32_t b = ::quest_nd::NdVsBase(kind);
    float rect[4] = {1.0f, 1.0f, 0.0f, 0.0f};  // x0 > x1: all pixels
    if (b) {
      const float centre[3] = {NdOvVsLight(*d, b + 1, 0), NdOvVsLight(*d, b + 1, 1),
                               NdOvVsLight(*d, b + 1, 2)};
      const float inv_sq = NdOvVsLight(*d, b + 5, 0);
      const float plain = NdOvVsLight(*d, b + 4, 0);
      float radius = -1.0f;
      if (inv_sq > 0.0f && std::isfinite(inv_sq)) radius = 1.0f / std::sqrt(inv_sq);
      else if (plain > 0.0f && std::isfinite(plain)) radius = plain;
      if (radius > 0.0f) NdOvSphereRect(*d, conv, centre, radius, rect);
    }
    if (::quest_nd::NdOvRectHitsWindow(rect, window.offset.x, window.offset.y, window.extent.width,
                                       window.extent.height))
      plan.cands[family].push_back(j);
  }
  plan.valid = plan.supported > 0;
  return plan;
}

}  // namespace

// ---------------------------------------------------------------- state --
struct Gta4NativeGraphicsSystem::NdOvState {
  enum class Phase : uint8_t { kIdle, kGlobals, kLocals, kDone };
  enum class Kind : uint8_t { kChain, kStep, kSelftest };

  uint32_t frame = 0;  // latched frames since nd_ov_ was created

  // --- environment / objects (once) ---
  bool env_checked = false, env_ok = false;
  std::string env_reason;
  bool objects_tried = false, objects_ok = false;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  std::array<VkDescriptorSet, 2> sets{};
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  // [0] nd_ov.comp as built, [1] the precise build (every PS-equivalent temporary
  // `precise`, amendment C2; kNdOvCompPreciseSpv). Both run on every sample
  // (validate_flags bit 12 drops [1]) into stats blocks [variant * 2 + part].
  std::array<VkPipeline, 2> pipelines{};
  // R1c: the pipelines are created on a background thread (13.1 s on the frame thread at
  // the first enable). Joined when done (NdOvEnsureObjects) or at destruction.
  struct PipelineBuild {
    std::thread thread;
    std::atomic<bool> done{false};
    std::array<VkPipeline, 2> pipelines{};
    std::array<VkResult, 2> results{VK_ERROR_INITIALIZATION_FAILED, VK_ERROR_INITIALIZATION_FAILED};
    double ms = 0.0;
    ~PipelineBuild() {
      if (thread.joinable()) thread.join();
    }
  };
  std::unique_ptr<PipelineBuild> build;
  NativeUploadBuffer buffer{};
  bool buffer_coherent = true;
  uint64_t buffer_last_frame = 0;  // frame of the last recorded use (retire guard)
  // A recording wrote into `buffer` (window copies, a dispatch), whether or not the
  // sample reached `pending`: no new sample (host writes, re-placed regions, new
  // copies) until that slot's fence completed after a later latch, or the timeout.
  bool busy = false;
  uint32_t busy_slot = 0, busy_frame = 0;
  struct Retired {
    NativeUploadBuffer buffer;
    uint32_t frame = 0;
  };
  std::vector<Retired> retired;
  std::array<uint64_t, kNdOvRegionCount> offset{};
  std::array<uint64_t, kNdOvRegionCount> bytes{};
  // R1b D18: the stage-15 shadow map of a P0 dump (its own buffer: the map is not window
  // sized), grown on demand like `buffer`.
  NativeUploadBuffer shadow_buffer{};
  bool shadow_coherent = true;

  // --- cadence ---
  uint32_t counter = 0, step_counter = 0, sample_no = 0;
  uint32_t dump_value = 0, flags_value = 0;
  bool dump_next = false, selftest_armed = false, step_toggle = false;
  uint32_t last_supported = 0;  // supported contributions of the last block seen (step k)
  bool light_was_on = false;
  // D9: candidates of the last block seen (built at V of every sample) and the rotation.
  ::quest_nd::NdOvStepPlan step_plan;
  ::quest_nd::NdOvStepCursor step_cursor;
  // R1b D9 rest: the lights that changed pixels in the last chain sample read back (P1,
  // variant 0), by family ordinal; NdOvStepPickTouched prefers them to the window plan.
  ::quest_nd::NdOvStepTouched step_touched;
  // R1c: every written dump removes the old <n>_P0_* / <n>_P1_* files first (R1b: only the
  // first). dump_request counts the cvar edges; dump_deferred the P1 dumps passed over for
  // gt2 < 5 since the last written one (G5 crit. 3).
  uint32_t dump_request = 0, dump_deferred = 0;
  // D1: a window copy refused because its region is smaller than the copy.
  bool region_refused = false;

  // --- the sample of this frame ---
  Phase phase = Phase::kIdle;
  Kind kind = Kind::kChain;
  bool dump = false;
  uint32_t k = 0;                 // step: ordinal of the supported contribution (fallback)
  uint32_t ordinal = 0;           // supported contributions counted so far (kLocals)
  // D9: the planned step light: the step_j-th supported contribution of family step_family
  // (step_family 0xFF: no plan, the global ordinal k); fam_ordinal counts per family.
  uint8_t step_family = 0xFF;
  uint32_t step_j = 0;
  std::array<uint32_t, 16> fam_ordinal{};
  uint32_t k_global = 0;          // the global ordinal actually stepped (the ov line's k=)
  NativeSurfaceImage* hdr = nullptr;
  NativeSurfaceImage* depth = nullptr;
  uint32_t hdr_handle = 0, depth_handle = 0;
  VkImage hdr_image = VK_NULL_HANDLE, depth_image = VK_NULL_HANDLE;
  bool hdr_known = false;         // block entered on a mark whose reuse failed: adopt at first contribution
  bool s1_pending = false;        // chain entered on a mark: W1 is copied at the first contribution
  VkRect2D rect{};
  bool windowed = false;
  bool stencil_copied = false;
  // R1b D2: what each window region's copy holds (::quest_nd::NdOvBaseMode; kClear: the copy
  // was skipped, the region reads as kNdOvClearPixel) and the S0 stencil (kCurrent / kClear:
  // filled with the load-op clear 0).
  std::array<uint8_t, kNdOvRegionCount> region_mode{};
  uint8_t st_mode = 0;
  uint32_t depth_format = 0;  // R1b: VkFormat of the kNdOvDepth copy (0 = none)
  uint32_t s0_cmd = 0, s1_cmd = 0, v_cmd = 0, k_cmd = UINT32_MAX;
  bool b_done = false, a_pending = false, a_done = false;
  bool global_in_locals = false, mismatch_globals = false, mismatch_locals = false;
  // The block ended in kGlobals (no mark or contribution): S1 = V, P0's real is W2.
  bool globals_only = false;
  // The last local ray map built (kNdGpuRayFromLocal source for a sample without a
  // supported local, e.g. a globals-only block), with what makes it the sun's map too:
  // gViewInverse (PS c12..c15, read by ps0 and the locals), gDeferredProjParams (ps0
  // c208; ps4/5/6/9 c209, ps14 c213) and the screen transform. Reused only when all
  // match bitwise.
  struct RayCache {
    bool ok = false;
    ::quest_nd::NdRayMap map{};
    float view_inverse[16] = {}, proj[4] = {};
    float vk_viewport[4] = {}, viewport[4] = {}, frag_scale[2] = {};
    uint32_t logical_width = 0, logical_height = 0, width = 0, height = 0, conv = 0;
    uint8_t viewport_empty = 0;
  } ray_cache;
  uint32_t vrs = 0;
  bool fov = false, mv = false, win_scope = false;
  uint32_t cmds_contrib = 0, late = 0;
  std::string end_reason;

  // --- the sample waiting for its fence ---
  struct LightLog {
    uint32_t order = 0, family = 15, vs_kind = 0, record_address = 0, seq = 0, command_index = 0;
    uint32_t flags = 0, gpu_flags = 0, blend = 0, stencil = 0, vs_base = 0;
    uint64_t occurrence_id = 0;
    bool excluded = false, sun = false, filter_flag = false;
    uint32_t fam_j = UINT32_MAX;  // R1b D9: family ordinal of a step-supported P1 local
    float echo[8] = {};       // CPU values the GPU echo must equal
    bool echo_local = false;  // [0..3] compared
    uint8_t tex[16] = {};
    float ray[16] = {};       // ray0, ray_x, ray_y, ndc_map
    float uv_map[4] = {}, aux[4] = {};
  };
  struct PartLog {
    bool valid = false;
    uint32_t first = 0, count = 0, excluded = 0, filter = 0;
    uint32_t mode = 0, flags = 0;
    bool provisional = false, alpha_info = false;
    bool ray_cached = false;  // P0: sun ray map from NdOvState::ray_cache (an earlier sample)
    uint32_t stats_block = 0;
    uint64_t base_region = 0, real_region = 0;
    bool images = false;
    uint8_t base_mode = 0;  // R1b D2: ::quest_nd::NdOvBaseMode of base_region
    uint32_t shadow_margin = 0;  // R1b D18: the push margin code e (0 off)
    uint32_t env_margin = 0;     // R1c D19: the env-edge margin code e (0 off)
    uint32_t bracket_ray = 0;    // R1c D19: NdOvBracketRayMode (0 P, 1 P + ray, 2 ray)
  };
  struct ImageLog {
    uint64_t view = 0, sampler = 0;
    uint32_t layout = 0, format = 0, guest_handle = 0;
  };
  bool pending = false;
  uint32_t pending_slot = 0, pending_frame = 0, pending_sample = 0, pending_submitted = 0;
  uint32_t pending_light_frame = 0;
  Kind pending_kind = Kind::kChain;
  uint32_t pending_k = 0, pending_primary = 0, pending_variants = 1;
  uint8_t pending_step_family = 0xFF;  // D9: planned family (0xFF: global ordinal fallback)
  uint32_t pending_step_j = 0;
  VkRect2D pending_rect{};
  bool pending_windowed = false, pending_fov = false, pending_dump = false;
  bool pending_stencil = false;  // the sample's ST region holds the S0 stencil (D2)
  uint8_t pending_st_mode = 0;   // R1b D2: NdOvBaseMode of the ST region (current / clear)
  // R1b D18: the shadow map copied for this sample's P0 dump (0 bytes: none) and what it is.
  uint64_t pending_shadow_bytes = 0;
  uint32_t pending_shadow_w = 0, pending_shadow_h = 0, pending_shadow_format = 0;
  uint32_t pending_shadow_texel = 0, pending_shadow_mip = 0, pending_shadow_order = 0;
  std::string pending_shadow_note;  // why no shadow map was copied (empty: copied / none)
  uint32_t pending_depth_format = 0;  // R1b: kNdOvDepth holds the depth aspect (VkFormat)
  uint32_t pending_vrs = 0, pending_cmds = 0, pending_recs = 0, pending_late = 0;
  std::string pending_end;
  std::array<PartLog, 2> parts{};
  std::vector<LightLog> lights;
  std::vector<ImageLog> images;
  uint32_t selftest_count = 0;
  uint32_t selftest_variants = 1;  // D15: 2 = the precise build ran the vectors too
  std::vector<::quest_nd::NdSelftestVector> selftest_vectors;

  // --- aggregates (ov-sum) ---
  uint32_t samples = 0;
  std::map<std::string, uint32_t> skips;
  std::map<std::string, uint32_t> skip_logged;
  std::array<uint64_t, kNdOvModels> agg_exact{}, p0_exact{}, step_exact{}, precise_exact{};
  uint64_t agg_px = 0, p0_px = 0, step_px = 0, precise_px = 0;
  std::array<uint64_t, 16> precise_fam_outside{};
  // D10: samples due while the previous one waits (printed in ov-sum); D1: GPU fills the
  // canary says did not land (the host zero kept those blocks valid).
  uint32_t pending_count = 0, busy_count = 0, fill_lost = 0;
  // R1b D2 / D18 (ov-sum): P0 base modes, ov-stencil written_fail / p0_unwritten, and the
  // shadow counters of P0 (variant 0) summed; shadow[5] is a max.
  std::array<uint64_t, ::quest_nd::kNdOvBaseModeCount> p0_base{};
  uint64_t p0_written_fail = 0, p0_unwritten = 0;
  std::array<uint64_t, 8> p0_shadow{};
  std::array<uint64_t, 3> p0_env{};  // R1c D19: NdOvStats::reserved2 summed ([2] a max)
  struct FamAgg {
    uint64_t touched = 0, mismatch = 0, gt2 = 0, outside = 0;
    int64_t signed_sum = 0;
    uint32_t max = 0;
    // D6: px the family changed (any), and px changed by this family only (sole).
    uint64_t px = 0, sole_px = 0, sole_mismatch = 0, sole_gt2 = 0, sole_outside = 0;
    int64_t sole_signed = 0;
    uint32_t sole_max = 0;
  };
  std::array<FamAgg, 16> fam{};
  struct StepAgg {
    uint64_t touched = 0, gt2 = 0;
    uint32_t samples = 0;
  };
  std::unordered_map<uint32_t, StepAgg> step_lights;
  std::chrono::steady_clock::time_point last_sum{};
  bool sum_dirty = false;
};

// ---------------------------------------------------------------- helpers --
void Gta4NativeGraphicsSystem::NdOvSkip(const char* reason, const char* part) {
  if (!nd_ov_) return;
  NdOvState& s = *nd_ov_;
  ++s.skips[reason];
  s.sum_dirty = true;
  // D10: pending / busy also as fields of ov-sum.
  if (std::string_view(reason) == "busy") ++s.busy_count;
  // "pending" repeats every period while a readback waits: counted only. R1c:
  // "objects-building" too (one "ov objects building" line says why).
  if (std::string_view(reason) == "objects-building") return;
  if (std::string_view(reason) == "pending") {
    ++s.pending_count;
    return;
  }
  if (++s.skip_logged[reason] > 20) return;  // the rest are counted in ov-sum
  NdLog(fmt::format("nd-light ov-skip n={} f={} reason={} part={}", s.sample_no, s.frame, reason,
                    part));
}

bool Gta4NativeGraphicsSystem::NdOvSurfaceAlive(const NativeSurfaceImage* surface) const {
  if (!surface) return false;
  for (const auto& image : native_surface_images_)
    if (image.get() == surface) return true;
  return false;
}

// Vulkan objects, once. False (logged once) refuses every sample. R1c: the two compute
// pipelines are created on a background thread; while it runs this returns false with
// s.build set (the callers skip as objects-building and ask again later).
bool Gta4NativeGraphicsSystem::NdOvEnsureObjects() {
  NdOvState& s = *nd_ov_;
  if (s.objects_ok) return true;
  if (s.build) {
    if (!s.build->done.load(std::memory_order_acquire)) return false;
    if (s.build->thread.joinable()) s.build->thread.join();
    s.pipelines = s.build->pipelines;
    const VkResult result = s.build->results[0], precise = s.build->results[1];
    const double ms = s.build->ms;
    s.build.reset();
    if (result != VK_SUCCESS || !s.pipelines[0]) {
      NdLog(fmt::format("nd-light ov objects refused: compute pipeline ({}) (O-V off for this run)",
                        int(result)));
      return false;
    }
    if (precise != VK_SUCCESS) s.pipelines[1] = VK_NULL_HANDLE;
    s.objects_ok = true;
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device =
        vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    NdLog(fmt::format("nd-light ov objects ready: spv={} words, precise={} words ({}), queue family {} "
                      "build_ms={:.0f} (background)",
                      sizeof(::quest_nd::kNdOvCompSpv) / 4, sizeof(::quest_nd::kNdOvCompPreciseSpv) / 4,
                      precise == VK_SUCCESS ? std::string("ok") : fmt::format("failed {}", int(precise)),
                      vulkan_device ? vulkan_device->queue_family_native_offscreen() : 0u, ms));
    return true;
  }
  if (s.objects_tried) return s.objects_ok;
  s.objects_tried = true;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  const auto refuse = [&](const std::string& why) {
    NdLog(fmt::format("nd-light ov objects refused: {} (O-V off for this run)", why));
    return false;
  };
  if (!vulkan_device) return refuse("no Vulkan device");
  if (!::quest_nd::kNdOvCompSpvValid) return refuse("nd_ov_comp_spv.h is the placeholder (run quest/tools/nd/build_nd_shaders.sh)");
  const auto& ifn = vulkan_device->vulkan_instance()->functions();
  const VkPhysicalDevice physical = vulkan_device->physical_device();
  VkPhysicalDeviceFeatures features{};
  ifn.vkGetPhysicalDeviceFeatures(physical, &features);
  if (!features.shaderSampledImageArrayDynamicIndexing)
    return refuse("shaderSampledImageArrayDynamicIndexing unsupported");
  if (!vulkan_device->properties().bufferDeviceAddress) return refuse("bufferDeviceAddress off");
  uint32_t family_count = 0;
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count, nullptr);
  std::vector<VkQueueFamilyProperties> families(family_count);
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count, families.data());
  const uint32_t queue_family = vulkan_device->queue_family_native_offscreen();
  if (queue_family >= family_count || !(families[queue_family].queueFlags & VK_QUEUE_COMPUTE_BIT))
    return refuse(fmt::format("native queue family {} has no compute", queue_family));
  // The feature is supported but, like for the renderer's own bindless arrays, not
  // enabled at device creation (vulkan_device.cpp lists no such feature): noted.
  NdLog("nd-light ov objects: shaderSampledImageArrayDynamicIndexing supported (not "
        "explicitly enabled, as for the bindless path)");

  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  VkDescriptorSetLayoutBinding binding{};
  binding.binding = 0;
  binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  binding.descriptorCount = kNdOvMaxImages;
  binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = 1;
  set_info.pBindings = &binding;
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &s.set_layout) != VK_SUCCESS)
    return refuse("descriptor set layout");
  VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kNdOvMaxImages};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 2;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &pool_size;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &s.pool) != VK_SUCCESS)
    return refuse("descriptor pool");
  const std::array<VkDescriptorSetLayout, 2> layouts{s.set_layout, s.set_layout};
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = s.pool;
  allocate.descriptorSetCount = 2;
  allocate.pSetLayouts = layouts.data();
  if (dfn.vkAllocateDescriptorSets(device, &allocate, s.sets.data()) != VK_SUCCESS)
    return refuse("descriptor sets");
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, uint32_t(sizeof(::quest_nd::NdOvPush))};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &s.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &s.pipeline_layout) != VK_SUCCESS)
    return refuse("pipeline layout");
  // R1c: vkCreateShaderModule / vkCreateComputePipelines (no pipeline cache: nothing externally
  // synchronized) on a worker; it only writes its PipelineBuild, which the frame thread reads
  // after `done` (acquire) and the join.
  const VkPipelineLayout pipeline_layout = s.pipeline_layout;
  const auto work = [vulkan_device, pipeline_layout](NdOvState::PipelineBuild* build) {
    const auto start = std::chrono::steady_clock::now();
    const auto& wfn = vulkan_device->functions();
    const VkDevice wdevice = vulkan_device->device();
    const auto create = [&](const uint32_t* code, size_t bytes, VkPipeline& pipeline) -> VkResult {
      pipeline = VK_NULL_HANDLE;
      const VkShaderModule module = ui::vulkan::util::CreateShaderModule(vulkan_device, code, bytes);
      if (!module) return VK_ERROR_INITIALIZATION_FAILED;
      VkComputePipelineCreateInfo pipeline_info{};
      pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
      pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
      pipeline_info.stage.module = module;
      pipeline_info.stage.pName = "main";
      pipeline_info.layout = pipeline_layout;
      const VkResult result =
          wfn.vkCreateComputePipelines(wdevice, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
      wfn.vkDestroyShaderModule(wdevice, module, nullptr);
      if (result != VK_SUCCESS) pipeline = VK_NULL_HANDLE;
      return result;
    };
    build->results[0] = create(::quest_nd::kNdOvCompSpv, sizeof(::quest_nd::kNdOvCompSpv),
                               build->pipelines[0]);
    if (build->results[0] == VK_SUCCESS)
      build->results[1] = create(::quest_nd::kNdOvCompPreciseSpv,
                                 sizeof(::quest_nd::kNdOvCompPreciseSpv), build->pipelines[1]);
    build->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    build->done.store(true, std::memory_order_release);
  };
  s.build = std::make_unique<NdOvState::PipelineBuild>();
  bool threaded = true;
  try {
    s.build->thread = std::thread(work, s.build.get());
  } catch (...) {
    threaded = false;
    work(s.build.get());  // no thread: as before, on this thread
  }
  NdLog(fmt::format("nd-light ov objects building: {} words + precise {} words, queue family {} ({})",
                    sizeof(::quest_nd::kNdOvCompSpv) / 4, sizeof(::quest_nd::kNdOvCompPreciseSpv) / 4,
                    queue_family, threaded ? "background thread" : "no thread, inline"));
  return NdOvEnsureObjects();  // ready now only when built inline
}

// Grows the one buffer to `bytes` (never shrinks). The old buffer is retired and
// destroyed 4 latched frames after its last recorded use.
bool Gta4NativeGraphicsSystem::NdOvEnsureBuffer(uint64_t bytes) {
  NdOvState& s = *nd_ov_;
  if (s.buffer.buffer && s.buffer.capacity >= bytes) return true;
  if (s.buffer.buffer) {
    s.retired.push_back({s.buffer, s.frame});
    s.buffer = NativeUploadBuffer{};
  }
  const uint64_t capacity = NdOvAlign(std::max<uint64_t>(bytes, 1u << 20), 1u << 20);
  if (!CreateNativeUploadBuffer(capacity, s.buffer, true)) {
    s.buffer = NativeUploadBuffer{};
    return false;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  s.buffer_coherent =
      (vulkan_device->memory_types().host_coherent & (1u << s.buffer.memory_type)) != 0;
  NdLog(fmt::format("nd-light ov buffer: {} MB (coherent={})", capacity >> 20,
                    int(s.buffer_coherent)));
  return true;
}

// One window copy of the block's HDR (or the depth target's stencil) into a region
// (the R0 probe pattern): layout -> TRANSFER_SRC, copy, back. The caller has ended
// the scope. False: the target changed (the sample is abandoned).
bool Gta4NativeGraphicsSystem::NdOvCopyWindow(VkCommandBuffer command_buffer, uint32_t region,
                                              bool stencil) {
  NdOvState& s = *nd_ov_;
  // R1b G5 crit. 3: region kNdOvDepth copies the depth target's DEPTH aspect (dump samples).
  const bool depth_aspect = region == kNdOvDepth;
  const bool ds = stencil || depth_aspect;
  NativeSurfaceImage* surface = ds ? s.depth : s.hdr;
  const uint32_t handle = ds ? s.depth_handle : s.hdr_handle;
  const VkImage image = ds ? s.depth_image : s.hdr_image;
  if (!NdOvSurfaceAlive(surface) || surface->descriptor.handle != handle ||
      surface->resource.image != image || surface->layout == VK_IMAGE_LAYOUT_UNDEFINED)
    return false;
  if (!s.buffer.buffer) return false;
  if (depth_aspect && (!(surface->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
                       !NdOvDepthTexelBytes(surface->format)))
    return false;
  const uint64_t copy_bytes =
      depth_aspect ? uint64_t(s.rect.extent.width) * s.rect.extent.height * NdOvDepthTexelBytes(surface->format)
                   : ::quest_nd::NdOvCopyBytes(s.rect.extent.width, s.rect.extent.height, stencil);
  // D1: never write past the region (a zero-size region of this sample kind, or a rect
  // that is not the one the regions were placed for): refused, reason region-size.
  if (region >= kNdOvRegionCount || s.bytes[region] < copy_bytes ||
      s.offset[region] + s.bytes[region] > s.buffer.capacity) {
    s.region_refused = true;
    return false;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkImageAspectFlags range_aspect =
      ds ? (surface->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT))
         : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT);
  const VkImageAspectFlags copy_aspect =
      depth_aspect ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
      : stencil    ? VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT)
                   : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT);
  const NativeImageLayoutSynchronization sync =
      ImageLayoutSynchronization(surface->layout, range_aspect);
  VkImageMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.srcAccessMask = sync.access;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.oldLayout = surface->layout;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = surface->resource.image;
  barrier.subresourceRange = {range_aspect, 0, 1, 0, 1};
  dfn.vkCmdPipelineBarrier(command_buffer, sync.stages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &barrier);
  VkBufferImageCopy copy{};
  copy.bufferOffset = s.offset[region];  // 256-aligned (stencil: multiple of 4)
  copy.bufferRowLength = 0;              // tightly packed: rect.w texels per row
  copy.bufferImageHeight = 0;
  copy.imageSubresource = {copy_aspect, 0, 0, 1};
  copy.imageOffset = {s.rect.offset.x, s.rect.offset.y, 0};
  copy.imageExtent = {s.rect.extent.width, s.rect.extent.height, 1};
  dfn.vkCmdCopyImageToBuffer(command_buffer, surface->resource.image,
                             VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.buffer.buffer, 1, &copy);
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barrier.dstAccessMask = sync.access;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barrier.newLayout = surface->layout;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, sync.stages, 0, 0,
                           nullptr, 0, nullptr, 1, &barrier);
  s.buffer_last_frame = s.frame;
  s.busy = true;
  s.busy_slot = active_frame_slot_ & 1u;
  s.busy_frame = s.frame;
  return true;
}

// ---------------------------------------------------------------- frame --
// NdLatch (after NdLightLatch): decide whether this recorded frame takes a sample.
void Gta4NativeGraphicsSystem::NdOvLatch() {
  nd_ov_frame_ = false;
  const uint32_t flags = REXCVAR_GET(gta4_quest_nd_validate_flags);
  if (!nd_ov_) {
    if (!nd_light_frame_ && !(flags & 0x20u)) return;
    nd_ov_ = std::make_shared<NdOvState>();
  }
  NdOvState& s = *nd_ov_;
  ++s.frame;
  s.phase = NdOvState::Phase::kIdle;
  // Retired buffers no recording can still use.
  if (!s.retired.empty()) {
    for (size_t i = 0; i < s.retired.size();) {
      if (s.frame - s.retired[i].frame > 4) {
        DestroyNativeUploadBuffer(s.retired[i].buffer);
        s.retired.erase(s.retired.begin() + ptrdiff_t(i));
      } else {
        ++i;
      }
    }
  }
  const bool light_off_edge = s.light_was_on && !nd_light_frame_;
  s.light_was_on = nd_light_frame_;
  // A sample whose recording never ran (not submitted) is dropped (amendment D2).
  if (s.pending && s.frame - s.pending_frame > kNdOvPendingTimeout) {
    s.pending = false;
    if (s.pending_dump) s.dump_next = true;  // R1c: the dump request survives a lost sample
    NdOvSkip("lost", "-");
  }
  // Edges: dump (any new non-zero value), selftest (bit 5 rising).
  const uint32_t dump_value = REXCVAR_GET(gta4_quest_nd_validate_dump);
  if (dump_value != s.dump_value) {
    s.dump_value = dump_value;
    if (dump_value) {
      s.dump_next = true;
      ++s.dump_request;  // R1c
      s.dump_deferred = 0;
    }
  }
  if ((flags & 0x20u) && !(s.flags_value & 0x20u)) s.selftest_armed = true;
  s.flags_value = flags;
  if (!s.env_checked) {
    s.env_checked = true;
    s.env_ok = true;
#if defined(__ANDROID__)
    for (const char* property : {"debug.gta4.layered_twins", "debug.gta4.multiview",
                                 "debug.gta4.fast_mul"}) {
      char text[PROP_VALUE_MAX] = {};
      if (__system_property_get(property, text) > 0 && text[0] == '1') {
        s.env_ok = false;
        s.env_reason += fmt::format("{}{}=1", s.env_reason.empty() ? "" : ",", property);
      }
    }
#endif
    if (!s.env_ok)
      NdLog(fmt::format("nd-light ov refused: {} (layered eye images / rewritten modules)",
                        s.env_reason));
  }
  // R1c: start (or poll) the background pipeline build as soon as samples are wanted, not
  // only when one is due; a finished build is adopted here (cheap atomic check otherwise).
  if (s.env_ok && !s.objects_ok && (!s.objects_tried || s.build) &&
      (s.selftest_armed || (nd_light_frame_ && REXCVAR_GET(gta4_quest_nd_validate_period))))
    NdOvEnsureObjects();
  if (light_off_edge) {
    // Capture stopped: print the summary of everything so far, then start over.
    if (s.samples || !s.skips.empty()) {
      s.sum_dirty = true;
      NdOvReadback(true);
    }
    s.samples = 0;
    s.skips.clear();
    s.skip_logged.clear();
    s.agg_exact = s.p0_exact = s.step_exact = s.precise_exact = {};
    s.agg_px = s.p0_px = s.step_px = s.precise_px = 0;
    s.precise_fam_outside = {};
    s.fam = {};
    s.step_lights.clear();
    s.pending_count = s.busy_count = s.fill_lost = 0;
    s.p0_base = {};
    s.p0_written_fail = s.p0_unwritten = 0;
    s.p0_shadow = {};
    s.p0_env = {};
    s.sum_dirty = false;
  }
  if (s.busy && s.frame - s.busy_frame > kNdOvPendingTimeout) s.busy = false;  // never completed
  if (s.pending || s.busy) {
    // A sample due while the previous one waits for its fence is counted, not taken
    // (busy: an abandoned sample's copies may still be executing).
    const uint32_t period = REXCVAR_GET(gta4_quest_nd_validate_period);
    if (nd_light_frame_ && period && ++s.counter % period == 0)
      NdOvSkip(s.pending ? "pending" : "busy", "-");
    return;
  }
  // The GPU selftest takes a frame of its own (first NdOvCheck of the frame).
  if (s.selftest_armed) {
    if (!s.env_ok || !NdOvEnsureObjects()) {
      if (s.env_ok && s.build) {  // R1c: still building, the selftest stays armed
        NdOvSkip("objects-building", "-");
        return;
      }
      s.selftest_armed = false;
      NdOvSkip("objects", "-");
      return;
    }
    s.kind = NdOvState::Kind::kSelftest;
    s.phase = NdOvState::Phase::kIdle;
    nd_ov_frame_ = true;
    return;
  }
  const uint32_t period = REXCVAR_GET(gta4_quest_nd_validate_period);
  if (!nd_light_frame_ || !period) return;
  if (++s.counter % period != 0) return;
  if (!s.env_ok || !NdOvEnsureObjects()) {
    NdOvSkip(s.env_ok && s.build ? "objects-building" : "objects", "-");
    return;
  }
  const bool step_mode = REXCVAR_GET(gta4_quest_nd_validate_step) != 0;
  s.kind = NdOvState::Kind::kChain;
  if (step_mode) {
    s.step_toggle = !s.step_toggle;
    if (s.step_toggle) {
      s.kind = NdOvState::Kind::kStep;
      // D9: the next family in rotation with a light in the window (plan of the last
      // block seen); without one, the old global ordinal. R1b D9 rest: lights that changed
      // pixels in the last chain sample first (NdOvStepPickTouched), the window plan when
      // no rotation family has one; ov-step-plan says why a family has no candidate.
      s.step_family = 0xFF;
      s.step_j = 0;
      uint8_t family = 0xFF;
      uint32_t j = 0;
      const ::quest_nd::NdOvStepSource source =
          ::quest_nd::NdOvStepPickTouched(s.step_plan, s.step_touched, s.step_cursor, family, j);
      if (source != ::quest_nd::NdOvStepSource::kNone) {
        s.step_family = family;
        s.step_j = j;
      } else {
        s.k = s.step_counter++ % std::max<uint32_t>(1, s.last_supported);
      }
      NdLog(fmt::format(
          "nd-light ov-step-plan n={} src={} fam={} j={} chain={} cands={}", s.sample_no + 1,
          ::quest_nd::NdOvStepSourceName(source),
          source != ::quest_nd::NdOvStepSource::kNone ? ::quest_nd::NdFamilyName(family) : "-",
          source != ::quest_nd::NdOvStepSource::kNone ? fmt::format("{}", j) : fmt::format("k{}", s.k),
          s.step_touched.valid ? fmt::format("{}", s.step_touched.sample) : std::string("-"),
          ::quest_nd::NdOvStepWhyText(s.step_plan, s.step_touched)));
    }
  }
  ++s.sample_no;
  s.dump = s.dump_next;
  s.hdr = s.depth = nullptr;
  s.hdr_handle = s.depth_handle = 0;
  s.hdr_image = s.depth_image = VK_NULL_HANDLE;
  s.hdr_known = s.s1_pending = false;
  s.rect = {};
  s.windowed = s.stencil_copied = false;
  s.region_mode = {};  // R1b D2: kCurrent
  s.st_mode = 0;
  s.depth_format = 0;
  s.s0_cmd = s.s1_cmd = s.v_cmd = 0;
  s.k_cmd = UINT32_MAX;
  s.ordinal = 0;
  s.fam_ordinal = {};
  s.k_global = 0;
  if (s.kind != NdOvState::Kind::kStep) s.step_family = 0xFF;
  s.region_refused = false;
  s.b_done = s.a_pending = s.a_done = false;
  s.global_in_locals = s.mismatch_globals = s.mismatch_locals = false;
  s.globals_only = false;
  s.vrs = 0;
  s.fov = s.mv = s.win_scope = false;
  s.cmds_contrib = s.late = 0;
  s.end_reason.clear();
  nd_ov_frame_ = true;
}

// NdEndFrame: a sample that never reached V is dropped.
void Gta4NativeGraphicsSystem::NdOvEndFrame() {
  if (nd_ov_ && nd_ov_frame_) {
    NdOvState& s = *nd_ov_;
    if (s.kind == NdOvState::Kind::kSelftest) {
      if (s.selftest_armed) NdOvSkip("no-command", "-");  // no command reached the hook
    } else if (s.phase == NdOvState::Phase::kIdle) {
      NdOvSkip("no-block", "-");
    } else if (s.phase != NdOvState::Phase::kDone) {
      NdOvSkip("no-v", "-");
    }
    // Light draws into the sampled HDR after V (the ov line's late=).
    if (s.pending && s.pending_frame == s.frame && s.pending_kind != NdOvState::Kind::kSelftest)
      s.pending_late = s.late;
  }
  nd_ov_frame_ = false;
}

void Gta4NativeGraphicsSystem::NdOvOnSlotCompleted(uint32_t slot) {
  if (!nd_ov_ || slot >= 2) return;
  NdOvState& s = *nd_ov_;
  // The fence of the busy recording: only a completion after a later latch (a
  // completion of this slot during the busy frame is the previous submission's).
  if (s.busy && s.busy_slot == slot && s.frame != s.busy_frame) s.busy = false;
  if (s.pending && s.pending_slot == slot) NdOvReadback();
}

void Gta4NativeGraphicsSystem::NdOvDestroyObjects() {
  if (!nd_ov_) return;
  NdOvState& s = *nd_ov_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  // R1c: a background pipeline build still running finishes first (it uses the layout).
  if (s.build) {
    if (s.build->thread.joinable()) s.build->thread.join();
    for (uint32_t v = 0; v < 2; ++v)
      if (!s.pipelines[v]) s.pipelines[v] = s.build->pipelines[v];
    s.build.reset();
  }
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    for (VkPipeline pipeline : s.pipelines)
      if (pipeline) dfn.vkDestroyPipeline(device, pipeline, nullptr);
    if (s.pipeline_layout) dfn.vkDestroyPipelineLayout(device, s.pipeline_layout, nullptr);
    if (s.pool) dfn.vkDestroyDescriptorPool(device, s.pool, nullptr);
    if (s.set_layout) dfn.vkDestroyDescriptorSetLayout(device, s.set_layout, nullptr);
    if (s.buffer.buffer || s.buffer.memory) DestroyNativeUploadBuffer(s.buffer);
    if (s.shadow_buffer.buffer || s.shadow_buffer.memory) DestroyNativeUploadBuffer(s.shadow_buffer);
    for (auto& retired : s.retired) DestroyNativeUploadBuffer(retired.buffer);
  }
  nd_ov_.reset();
  nd_ov_frame_ = false;
}

// ---------------------------------------------------------------- check --
uint32_t Gta4NativeGraphicsSystem::NdOvCheck(VkCommandBuffer command_buffer,
                                             const NativeCommand& command,
                                             const NativeRenderingTarget& target,
                                             size_t command_index, bool draw) {
  if (!nd_ov_) return 0;
  NdOvState& s = *nd_ov_;
  if (s.kind == NdOvState::Kind::kSelftest) return s.selftest_armed ? kNdOvDueSelftest : 0;
  using Phase = NdOvState::Phase;
  if (s.phase == Phase::kDone) {
    // Light draws into the sampled HDR after V (reported as late=).
    if (draw && NdOvIsLightRole(command.lighting.role) && target.color_surfaces[0] &&
        target.color_surfaces[0]->descriptor.handle == s.hdr_handle && s.hdr_handle)
      ++s.late;
    return 0;
  }
  const LightPassRole role = command.lighting.role;
  const bool light = draw && NdOvIsLightRole(role);
  const uint32_t color0 = (target.color_attachment_mask & 1u) && target.color_surfaces[0]
                              ? target.color_surfaces[0]->descriptor.handle
                              : 0;
  const uint32_t depth = target.depth_surface && target.depth_stencil_attachment_active
                             ? target.depth_surface->descriptor.handle
                             : 0;
  const auto abandon = [&](const char* reason) {
    s.phase = Phase::kDone;
    NdOvSkip(reason, "-");
    return 0u;
  };
  // An eye-size target the validator can read: colour 0 RGBA16F (unless `mark`),
  // depth present, not a reflection, >= 512 px, single sample.
  const auto eye_target = [&](bool mark) {
    if (target.is_reflection || target.uses_presenter || !depth) return false;
    if (target.width < 512 || target.height < 512) return false;
    if (mark) return true;
    return color0 != 0;
  };
  // Takes the HDR (and the window rect) from this draw's colour target 0.
  const auto adopt_hdr = [&]() -> const char* {
    NativeSurfaceImage* hdr = target.color_surfaces[0];
    NativeSurfaceImage* ds = target.depth_surface;
    if (!hdr || !ds) return "hdr-format";
    if (hdr->format != VK_FORMAT_R16G16B16A16_SFLOAT || hdr->samples != VK_SAMPLE_COUNT_1_BIT ||
        ds->samples != VK_SAMPLE_COUNT_1_BIT || ds->width != hdr->width ||
        ds->height != hdr->height || !hdr->resource.image || !ds->resource.image)
      return "hdr-format";
    if (s.depth && s.depth != ds) return "target-changed";
    s.hdr = hdr;
    s.depth = ds;
    s.hdr_handle = hdr->descriptor.handle;
    s.depth_handle = ds->descriptor.handle;
    s.hdr_image = hdr->resource.image;
    s.depth_image = ds->resource.image;
    s.hdr_known = true;
    // Window rect: the left eye window of this frame (whole image without windows).
    s.windowed = NdOvLeftWindow(hdr->width, hdr->height, s.rect);
    // Regions for this rect; the buffer grows on demand. D1: the tag, the stats blocks and
    // the lights sit in a fixed header at offset 0, the same for every sample kind and
    // window size; the window regions follow, and an unused region has 0 bytes at an
    // offset past every live byte (no zero-size region aliases the lights / stats any more).
    const uint64_t px = uint64_t(s.rect.extent.width) * s.rect.extent.height;
    const ::quest_nd::NdOvLayout layout =
        ::quest_nd::NdOvPlanLayout(px, s.kind == NdOvState::Kind::kChain, s.dump);
    for (uint32_t r = 0; r < kNdOvRegionCount; ++r) {
      s.offset[r] = layout.offset[r];
      s.bytes[r] = layout.bytes[r];
    }
    if (!NdOvEnsureBuffer(layout.total)) return "objects";
    return nullptr;
  };
  // Scope facts of the open light scope (VRS level, foveated, window, multiview).
  const auto note_scope = [&]() {
#if REX_PLATFORM_ANDROID
    const uint32_t bits = quest_stereo::NdScopeInfo(command_buffer);
    if (bits & kNdScopeDead) return;
    s.vrs = std::max(s.vrs, (bits >> 8) & 0xFFu);
    s.fov |= (bits & kNdScopeFoveated) != 0;
    s.mv |= (bits & kNdScopeMultiview) != 0;
    s.win_scope |= (bits & kNdScopeWindowed) != 0;
#else
    (void)command_buffer;
#endif
  };
  // Will this contribution be a supported record (judged from the command; A may
  // still flag it at bind: re-checked at V, amendment E-c)?
  const auto supported_contribution = [&]() {
    const ::quest_nd::NdFamily family = ::quest_nd::NdFamilyOfPs(NdOvPsHash(command));
    if (family >= ::quest_nd::kNdFamSupportedCount || ::quest_nd::NdFamilyIsGlobal(family)) return false;
    if (!::quest_nd::NdVsKindSupported(::quest_nd::NdVsKindOf(NdOvVsHash(command)))) return false;
    return !command.fixed_function_state.alpha_to_mask_enable;
  };
  const bool into_hdr = color0 && color0 == s.hdr_handle;
  const bool into_depth = depth && depth == s.depth_handle;
  const auto in_block = [&]() {
    if (role == LightPassRole::kLocalStencilSetup) return into_depth;  // amendment A3
    return s.hdr_known ? into_hdr : into_depth;
  };
  const bool deferred_mismatch =
      draw && !light && role != LightPassRole::kAmbientVolume && (into_hdr || into_depth) &&
      NdOvDeferredLightingDraw(command);
  const bool ends = draw ? true : !NdOvHarmlessCommand(command.type);
  uint32_t due = 0;

  if (s.phase == Phase::kIdle) {
    if (!light) return 0;
    const bool mark = role == LightPassRole::kLocalStencilSetup;
    if (!eye_target(mark)) return 0;
    if (mark && !(color0 && target.color_surfaces[0]->format == VK_FORMAT_R16G16B16A16_SFLOAT)) {
      // Reuse failed: the HDR is adopted at the first contribution (marks write no colour).
      NativeSurfaceImage* ds = target.depth_surface;
      if (ds->samples != VK_SAMPLE_COUNT_1_BIT || !ds->resource.image) return abandon("hdr-format");
      s.depth = ds;
      s.depth_handle = ds->descriptor.handle;
      s.depth_image = ds->resource.image;
      s.hdr_known = false;
    } else if (const char* problem = adopt_hdr()) {
      return abandon(problem);
    }
    s.s0_cmd = s.s1_cmd = uint32_t(command_index);
    if (role == LightPassRole::kGlobalContribution) {
      s.phase = Phase::kGlobals;
      return s.kind == NdOvState::Kind::kChain ? kNdOvDueS0 : 0;
    }
    // A block without globals: no P0; S1 = here (marks: at the first contribution).
    s.phase = Phase::kLocals;
    if (s.kind == NdOvState::Kind::kChain) {
      if (mark) s.s1_pending = true;
      else due |= kNdOvDueS1;
    }
    if (mark) return due;
    // fall through: this contribution is the first local (step ordinal)
  } else if (s.phase == Phase::kGlobals) {
    if (light && in_block()) {
      if (role == LightPassRole::kGlobalContribution) return 0;
      note_scope();  // the globals' scope is still open
      s.s1_cmd = uint32_t(command_index);
      s.phase = Phase::kLocals;
      if (s.kind == NdOvState::Kind::kChain) {
        if (s.hdr_known) due |= kNdOvDueS1;
        else s.s1_pending = true;
      }
      if (role == LightPassRole::kLocalStencilSetup) return due;
      // fall through: first contribution
    } else if (deferred_mismatch) {
      s.mismatch_globals = true;
      return 0;
    } else if (ends) {
      // A block of globals only: P0 runs S0 -> V (real = W2, the chain's S2 copy).
      s.v_cmd = s.s1_cmd = uint32_t(command_index);
      s.globals_only = true;
      s.end_reason = draw ? "draw" : NdOvCommandName(command.type);
      return kNdOvDueV;
    } else {
      return 0;
    }
  }

  // Phase::kLocals (or the fall-through of this contribution).
  if (s.a_pending && (draw || ends)) due |= kNdOvDueA;
  if (light && in_block()) {
    if (draw) note_scope();
    if (role == LightPassRole::kGlobalContribution) {
      s.global_in_locals = true;
      return due;
    }
    if (role == LightPassRole::kLocalStencilSetup) return due;
    // A contribution.
    if (!s.hdr_known) {
      if (!eye_target(false)) return abandon("hdr-format");
      if (const char* problem = adopt_hdr()) return abandon(problem);
    }
    if (s.s1_pending) {
      s.s1_pending = false;
      s.s1_cmd = std::min(s.s1_cmd, uint32_t(command_index));
      due |= kNdOvDueS1;
    }
    ++s.cmds_contrib;
    if (supported_contribution()) {
      // D9: the planned light is the step_j-th supported contribution of step_family
      // (family ordinals as NdOvBuildStepPlan counts them); without a plan the k-th of all.
      const uint32_t family = ::quest_nd::NdFamilyOfPs(NdOvPsHash(command)) & 15u;
      const bool stepped = s.step_family != 0xFF
                               ? family == s.step_family && s.fam_ordinal[family] == s.step_j
                               : s.ordinal == s.k;
      if (s.kind == NdOvState::Kind::kStep && !s.b_done && stepped) {
        s.b_done = true;
        s.k_cmd = uint32_t(command_index);
        s.k_global = s.ordinal;
        due |= kNdOvDueB;
      }
      ++s.fam_ordinal[family];
      ++s.ordinal;
    }
    return due;
  }
  if (deferred_mismatch) {
    s.mismatch_locals = true;
    return due;
  }
  if (ends) {
    s.v_cmd = uint32_t(command_index);
    s.end_reason = draw ? "draw" : NdOvCommandName(command.type);
    due |= kNdOvDueV;
  }
  return due;
}

// ---------------------------------------------------------------- record --
void Gta4NativeGraphicsSystem::NdOvRecord(VkCommandBuffer command_buffer,
                                          const NativeCommand& command,
                                          const NativeRenderingTarget& target,
                                          size_t command_index, uint32_t due) {
  (void)command;
  (void)target;
  if (!nd_ov_ || !due) return;
  NdOvState& s = *nd_ov_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device || !command_buffer) return;
  const auto& dfn = vulkan_device->functions();

  if (due & kNdOvDueSelftest) {
    s.selftest_armed = false;
    s.selftest_vectors = ::quest_nd::NdSelftestVectors();
    const uint32_t n = uint32_t(std::min<size_t>(s.selftest_vectors.size(), 1u << 16));
    if (!n) {
      NdLog("nd-light selftest vectors=0 (nothing to run)");
      return;
    }
    // Regions: the selftest's own (in / out uvec4 per vector, stats, tag).
    uint64_t at = 0;
    const auto place = [&](NdOvRegion region, uint64_t bytes) {
      s.offset[region] = at;
      s.bytes[region] = bytes;
      at = NdOvAlign(at + bytes, 256);
    };
    for (uint32_t r = 0; r < kNdOvRegionCount; ++r) s.offset[r] = s.bytes[r] = 0;
    place(kNdOvLights, sizeof(::quest_nd::NdGpuLight));
    place(kNdOvStats, 2 * sizeof(::quest_nd::NdOvStats));
    place(kNdOvSelfIn, uint64_t(n) * kNdOvSelfInStride);
    // D15: the same vectors on both builds (the precise one second, when it exists).
    const uint32_t self_variants = s.pipelines[1] ? 2u : 1u;
    place(kNdOvSelfOut, uint64_t(n) * 16 * self_variants);
    place(kNdOvTag, 16);
    if (!NdOvEnsureBuffer(at)) {
      NdOvSkip("objects", "-");
      return;
    }
    uint8_t* mapping = s.buffer.mapping;
    std::memset(mapping + s.offset[kNdOvLights], 0, sizeof(::quest_nd::NdGpuLight));
    for (uint32_t i = 0; i < n; ++i)
      std::memcpy(mapping + s.offset[kNdOvSelfIn] + uint64_t(i) * kNdOvSelfInStride,
                  s.selftest_vectors[i].in, sizeof(s.selftest_vectors[i].in));
    std::memset(mapping + s.offset[kNdOvSelfOut], 0xFF, size_t(n) * 16 * self_variants);
    const uint32_t tag_zero = 0;
    std::memcpy(mapping + s.offset[kNdOvTag], &tag_zero, 4);
    s.selftest_count = n;
    s.selftest_variants = self_variants;
    s.lights.clear();
    s.images.clear();
    s.parts = {};
    // Every table entry is the null image.
    const VkDescriptorSet set = s.sets[s.sample_no & 1u];
    std::array<VkDescriptorImageInfo, kNdOvMaxImages> infos{};
    for (auto& info : infos)
      info = {null_sampler_, null_texture_2d_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorCount = kNdOvMaxImages;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = infos.data();
    dfn.vkUpdateDescriptorSets(vulkan_device->device(), 1, &write, 0, nullptr);
    if (!s.buffer_coherent) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = s.buffer.memory;
      range.offset = 0;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(vulkan_device->device(), 1, &range);
    }
    const VkDeviceAddress base = s.buffer.device_address;
    dfn.vkCmdFillBuffer(command_buffer, s.buffer.buffer, s.offset[kNdOvStats],
                        2 * sizeof(::quest_nd::NdOvStats), 0);
    VkMemoryBarrier in{};
    in.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    in.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    in.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &in, 0, nullptr, 0,
                             nullptr);
    ::quest_nd::NdOvPush push{};
    NdOvSplit(base + s.offset[kNdOvLights], push.lights);
    NdOvSplit(base + s.offset[kNdOvSelfIn], push.base);
    NdOvSplit(base + s.offset[kNdOvSelfIn], push.real);
    NdOvSplit(base + s.offset[kNdOvStats], push.stats);
    NdOvSplit(base + s.offset[kNdOvSelfOut], push.native_out);
    push.first_light = 0;
    push.light_count = 0;
    push.rect[0] = 0;
    push.rect[1] = 0;
    push.rect[2] = int32_t(n);
    push.rect[3] = 1;
    push.mode = 3;
    push.flags = 0;
    push.primary_model = 0;
    push.sample = s.sample_no;
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline_layout,
                                0, 1, &set, 0, nullptr);
    for (uint32_t variant = 0; variant < self_variants; ++variant) {
      // Output block per build: [variant * n] (the inputs are only read).
      NdOvSplit(base + s.offset[kNdOvSelfOut] + uint64_t(variant) * n * 16, push.native_out);
      dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipelines[variant]);
      dfn.vkCmdPushConstants(command_buffer, s.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                             sizeof(push), &push);
      dfn.vkCmdDispatch(command_buffer, (n + 7) / 8, 1, 1);
    }
    VkMemoryBarrier tag_barrier{};
    tag_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    tag_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    tag_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &tag_barrier, 0, nullptr, 0,
                             nullptr);
    dfn.vkCmdFillBuffer(command_buffer, s.buffer.buffer, s.offset[kNdOvTag], 4, s.sample_no | 0x80000000u);
    VkMemoryBarrier host{};
    host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
    native_draw_state_cache_.Reset();
    ubo_bound_layout_ = VK_NULL_HANDLE;
    s.buffer_last_frame = s.frame;
    s.busy = true;
    s.busy_slot = active_frame_slot_ & 1u;
    s.busy_frame = s.frame;
    s.pending = true;
    s.pending_kind = NdOvState::Kind::kSelftest;
    s.pending_slot = active_frame_slot_ & 1u;
    s.pending_frame = s.frame;
    s.pending_sample = s.sample_no | 0x80000000u;
    s.pending_submitted = diagnostic_submitted_frame_;
    return;
  }

  const auto copy = [&](uint32_t region, bool stencil) {
    if (NdOvCopyWindow(command_buffer, region, stencil)) return true;
    s.phase = NdOvState::Phase::kDone;
    NdOvSkip(s.region_refused ? "region-size" : "target-changed", "-");
    return false;
  };
  if (due & kNdOvDueA) {
    if (!copy(kNdOvW1, false)) return;
    s.a_pending = false;
    s.a_done = true;
  }
  // R1b D2 (W0 was copied here before the scope's PrepareSurfaceContent and load-op, GS draw
  // hook before GS:39080 / 39103 / 39232): a base copy taken at a draw into the HDR (S0, S1,
  // B) must hold what that draw blends onto, the HDR content its scope begins with. The
  // colour content is prepared here, before the copy (the scope's own PrepareSurfaceContent
  // then finds it current: same state, same commands); a scope that will load-op CLEAR the
  // HDR (no placement content, GS clear value (0, 0, 0, 1)) gets the clear value as base
  // (kNdOvBaseClear; the copy is skipped). Same for the S0 stencil: a stencil the scope
  // load-op clears reads 0 (GS stencil_initialized).
  using BaseMode = ::quest_nd::NdOvBaseMode;
  const uint32_t frame_no = diagnostic_submitted_frame_;  // this command's (HasCurrent ignores it)
  const auto abandon = [&](const char* why) {
    s.phase = NdOvState::Phase::kDone;
    NdOvSkip(why, "-");
  };
  const auto hdr_mode = [&](const char*& why) -> BaseMode {
    why = nullptr;
    if (!command.pipeline_state || !s.hdr) return BaseMode::kDetached;
    uint32_t j = 0;
    while (j < kRenderTargetCount &&
           !((target.color_attachment_mask & (1u << j)) && target.color_surfaces[j] == s.hdr))
      ++j;
    if (j == kRenderTargetCount) return BaseMode::kDetached;
    const SurfaceDescriptor& descriptor = command.pipeline_state->render_targets[j];
    if (HasCurrentPlacementContent(*s.hdr, descriptor, false, frame_no)) return BaseMode::kCurrent;
    const auto trigger = materialize_trigger_;
    materialize_trigger_ = 0;  // as the GS draw path (non-clear command)
    const bool ok = PrepareSurfaceContent(command_buffer, *s.hdr, descriptor, false, frame_no,
                                          command.render_phase);
    materialize_trigger_ = trigger;
    if (!ok) {
      why = "base-prepare";  // the GS will not begin this scope either (draw not recorded)
      return BaseMode::kCurrent;
    }
    return HasCurrentPlacementContent(*s.hdr, descriptor, false, frame_no) ? BaseMode::kOwner
                                                                           : BaseMode::kClear;
  };
  const auto base_copy = [&](uint32_t region) {
    const char* why = nullptr;
    const BaseMode mode = hdr_mode(why);
    if (why) {
      abandon(why);
      return false;
    }
    s.region_mode[region] = uint8_t(mode);
    if (mode == BaseMode::kClear) return true;  // the region reads as kNdOvClearPixel
    return copy(region, false);
  };
  if (due & kNdOvDueS0) {
    if (!base_copy(kNdOvW0)) return;
    // The globals' stencil test reads ST (a depth target without stencil: none).
    if (s.depth && (s.depth->aspect & VK_IMAGE_ASPECT_STENCIL_BIT)) {
      BaseMode st_mode = BaseMode::kDetached;
      if (command.pipeline_state && target.depth_stencil_attachment_active &&
          target.depth_surface == s.depth) {
        const SurfaceDescriptor& descriptor = command.pipeline_state->depth_stencil;
        const bool current = HasCurrentPlacementContent(*s.depth, descriptor, true, frame_no);
        if (!current && FindPlacementOwner(descriptor, true)) {
          abandon("base-prepare");  // GS PrepareSurfaceContent refuses a depth view: no scope
          return;
        }
        st_mode = current && s.depth->aspect_content.Has(VK_IMAGE_ASPECT_STENCIL_BIT)
                      ? BaseMode::kCurrent
                      : BaseMode::kClear;
      }
      s.st_mode = uint8_t(st_mode);
      if (st_mode == BaseMode::kClear) {
        // The scope's stencil load-op clear value is 0 (GS depth / stencil attachment).
        const uint64_t need = ::quest_nd::NdOvCopyBytes(s.rect.extent.width, s.rect.extent.height, true);
        if (!s.buffer.buffer || s.bytes[kNdOvSt] < need ||
            s.offset[kNdOvSt] + s.bytes[kNdOvSt] > s.buffer.capacity) {
          abandon("region-size");
          return;
        }
        dfn.vkCmdFillBuffer(command_buffer, s.buffer.buffer, s.offset[kNdOvSt], s.bytes[kNdOvSt], 0);
        s.buffer_last_frame = s.frame;
        s.busy = true;
        s.busy_slot = active_frame_slot_ & 1u;
        s.busy_frame = s.frame;
      } else if (!copy(kNdOvSt, true)) {
        return;
      }
      s.stencil_copied = true;
    }
  }
  if (due & kNdOvDueS1) {
    if (!base_copy(kNdOvW1)) return;
  }
  if (due & kNdOvDueB) {
    if (!base_copy(kNdOvW0)) return;
    s.a_pending = true;
  }
  if (due & kNdOvDueV) NdOvFinishSample(command_buffer, command_index);
}

// V: the S2 copy, the light arrays, the image table and the dispatches (V).
void Gta4NativeGraphicsSystem::NdOvFinishSample(VkCommandBuffer command_buffer,
                                                size_t command_index) {
  NdOvState& s = *nd_ov_;
  using Kind = NdOvState::Kind;
  s.phase = NdOvState::Phase::kDone;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const bool chain = s.kind == Kind::kChain;
  if (!s.hdr_known) {
    NdOvSkip("no-block", "-");  // marks only
    return;
  }
  // The window must be the one the copies used (amendment D6).
  {
    VkRect2D rect{};
    if (!NdOvSurfaceAlive(s.hdr) || s.hdr->descriptor.handle != s.hdr_handle) {
      NdOvSkip("target-changed", "-");
      return;
    }
    NdOvLeftWindow(s.hdr->width, s.hdr->height, rect);
    if (rect.offset.x != s.rect.offset.x || rect.offset.y != s.rect.offset.y ||
        rect.extent.width != s.rect.extent.width || rect.extent.height != s.rect.extent.height) {
      NdOvSkip("target-changed", "-");
      return;
    }
  }
  if (s.mv) {
    NdOvSkip("multiview", "-");
    return;
  }
  // D9: plan the next step sample from this block (any sample kind, before any skip below):
  // the supported locals whose screen rect meets this window, per family.
  if (const ::quest_nd::NdFrameSlot* plan_slot = NdLightFrameSlot()) {
    uint32_t plan_conv = ::quest_nd::kNdConvDefault;
    if (s.flags_value & 0x10u) plan_conv ^= ::quest_nd::kNdConvHalfPixel;
    if (s.flags_value & 0x08u) plan_conv ^= ::quest_nd::kNdConvFlipY;
    ::quest_nd::NdOvStepPlan plan = NdOvBuildStepPlan(*plan_slot, s.hdr_handle, s.s1_cmd,
                                                      uint32_t(command_index), plan_conv, s.rect);
    if (plan.valid) s.step_plan = std::move(plan);
  }
  if (chain && !NdOvCopyWindow(command_buffer, kNdOvW2, false)) {
    NdOvSkip(s.region_refused ? "region-size" : "target-changed", "-");
    return;
  }
  if (!chain) {
    if (!s.b_done) {
      // Fewer supported contributions than k: the next step sample picks within them.
      s.last_supported = s.ordinal;
      NdOvSkip("step-beyond", "P1");
      return;
    }
    if (!s.a_done) {
      NdOvSkip("no-v", "P1");
      return;
    }
  }
  s.last_supported = std::max<uint32_t>(s.ordinal, 1);
  const ::quest_nd::NdFrameSlot* slot = NdLightFrameSlot();
  if (!slot) {
    NdOvSkip("no-capture", "-");
    return;
  }

  // ---- select the records (title order by seq) ----
  struct Pick {
    const ::quest_nd::NdDrawCapture* d = nullptr;
    bool sun = false;
    uint32_t record_address = 0;
  };
  std::vector<Pick> p0, p1;
  const uint32_t v_cmd = uint32_t(command_index);
  uint32_t recs = 0;
  bool global_in_p1 = false;
  for (const ::quest_nd::NdSunRecord& r : slot->suns) {
    const ::quest_nd::NdDrawCapture& d = r.d;
    if (d.hdr_handle != s.hdr_handle || d.command_index < s.s0_cmd || d.command_index >= v_cmd)
      continue;
    if (!(d.flags & ::quest_nd::kNdRecRecorded)) continue;
    if (chain && d.command_index < s.s1_cmd) p0.push_back({&d, true, d.record_address});
    else if (chain) global_in_p1 = true;
  }
  for (const ::quest_nd::NdLightRecord& r : slot->lights) {
    const ::quest_nd::NdDrawCapture& d = r.d;
    if (d.hdr_handle != s.hdr_handle || !(d.flags & ::quest_nd::kNdRecRecorded)) continue;
    if (chain) {
      if (d.command_index < s.s1_cmd || d.command_index >= v_cmd) continue;
    } else if (d.command_index != s.k_cmd) {
      continue;
    }
    p1.push_back({&d, false, r.guest.address ? r.guest.address : d.record_address});
    ++recs;
  }
  const auto by_seq = [](const Pick& a, const Pick& b) { return a.d->seq < b.d->seq; };
  std::sort(p0.begin(), p0.end(), by_seq);
  std::sort(p1.begin(), p1.end(), by_seq);

  const uint32_t flags_cvar = s.flags_value;
  // D7: bits 0-2 = 0 is the default model 2 (7 = model 0; nd_ov_host.h NdOvPrimaryModel).
  const uint32_t primary = ::quest_nd::NdOvPrimaryModel(flags_cvar);
  // Ray-map convention: B's default, bit 4 inverts the half-pixel choice, bit 3 flips y.
  uint32_t conv = ::quest_nd::kNdConvDefault;
  if (flags_cvar & 0x10u) conv ^= ::quest_nd::kNdConvHalfPixel;
  if (flags_cvar & 0x08u) conv ^= ::quest_nd::kNdConvFlipY;

  const auto unsupported_common = [](const ::quest_nd::NdDrawCapture& d) {
    constexpr uint32_t kBad = ::quest_nd::kNdRecUnsupportedPs | ::quest_nd::kNdRecUnsupportedVs |
                              ::quest_nd::kNdRecUnsupportedBlend | ::quest_nd::kNdRecUnsupportedTex |
                              ::quest_nd::kNdRecA2C | ::quest_nd::kNdRecMrt;
    if (d.flags & kBad) return true;
    for (uint32_t c = 0; c < 4; ++c)
      if (d.cmode[c] > 2) return true;
    return false;
  };
  // ---- part validity ----
  bool p0_ok = chain && !p0.empty();
  bool p1_ok = !p1.empty();
  const char* p0_why = nullptr;
  const char* p1_why = nullptr;
  if (p0_ok && s.mismatch_globals) p0_ok = false, p0_why = "unsupported-role";
  if (p0_ok) {
    for (const Pick& p : p0) {
      const ::quest_nd::NdDrawCapture& d = *p.d;
      if (unsupported_common(d) || (d.flags & ::quest_nd::kNdRecDepthTest) ||
          !::quest_nd::NdFamilyIsGlobal(d.family)) {
        p0_ok = false;
        p0_why = "unsupported-global";
        break;
      }
      // A stencil-tested global needs the S0 stencil copy (the shader reads 0 without it).
      if (d.st_enable && !s.stencil_copied) {
        p0_ok = false;
        p0_why = "no-stencil";
        break;
      }
      // The compute tests the front (cw) state only; the sun draws with cull 0 and its
      // facing is not known here. A two-sided test whose back state differs: skip.
      if (d.st_enable && d.st_two_sided &&
          (d.ccw_func != d.st_func || d.ccw_ref != d.st_ref || d.ccw_mask != d.st_mask)) {
        p0_ok = false;
        p0_why = "two-sided-stencil";
        break;
      }
    }
  }
  if (chain && s.mismatch_locals) p1_ok = false, p1_why = "unsupported-role";
  if (p1_ok && chain && (s.global_in_locals || global_in_p1))
    p1_ok = false, p1_why = "unsupported-global";
  if (!chain && p1.empty()) p1_why = "step-missing";
  if (!chain && !p1.empty() && unsupported_common(*p1[0].d)) p1_ok = false, p1_why = "step-unsupported";
  if (!chain && !p1.empty() && !::quest_nd::NdVsKindSupported(::quest_nd::NdVsKind(p1[0].d->vs_kind)))
    p1_ok = false, p1_why = "step-unsupported";
  if (p1_ok && (p0_ok ? p0.size() : 0) + p1.size() > kNdOvMaxLights)
    p1_ok = false, p1_why = "too-many-lights";
  if (p0_ok && p0.size() > kNdOvMaxLights) p0_ok = false, p0_why = "too-many-lights";
  // R1b D2: P0's real is read from its region (W1 after the globals, or W2); a region the
  // copy skipped (load-op CLEAR base) cannot be P0's real.
  if (p0_ok && s.region_mode[s.globals_only ? kNdOvW2 : kNdOvW1] ==
                   uint8_t(::quest_nd::NdOvBaseMode::kClear))
    p0_ok = false, p0_why = "real-clear";

  // ---- build the GPU lights and the image table ----
  std::vector<::quest_nd::NdGpuLight> gpu;
  std::vector<NdOvState::LightLog> logs;
  std::vector<NdOvState::ImageLog> images;
  struct ImageKey {
    uint64_t view, sampler;
    uint32_t layout;
    uint64_t generation;
  };
  std::vector<ImageKey> table;
  const char* table_problem = nullptr;
  // A local light's ray map (also the provisional sun ray, kNdGpuRayFromLocal).
  ::quest_nd::NdRayMap local_ray{};
  bool have_local_ray = false;
  for (const auto* list : {&p1, &p0}) {
    for (const Pick& p : *list) {
      const ::quest_nd::NdDrawCapture& d = *p.d;
      if (p.sun || !::quest_nd::NdVsKindSupported(::quest_nd::NdVsKind(d.vs_kind))) continue;
      ::quest_nd::NdRayMap map = NdOvRayMap(d, conv);
      if (map.ok) {
        local_ray = map;
        have_local_ray = true;
        NdOvRayCacheStore(s.ray_cache, d, conv, map);
        break;
      }
    }
    if (have_local_ray) break;
  }
  // No supported local in this sample (a globals-only block, or P1 of unsupported
  // lights): the last local map, when the sun's camera, projection and screen
  // transform are bitwise those it was built with; else P0 is skipped (no-local-ray).
  bool ray_from_cache = false;
  if (!have_local_ray && p0_ok && !p0.empty() && NdOvRayCacheMatches(s.ray_cache, *p0[0].d, conv)) {
    bool all = true;
    for (const Pick& p : p0) all = all && NdOvRayCacheMatches(s.ray_cache, *p.d, conv);
    if (all) {
      local_ray = s.ray_cache.map;
      have_local_ray = true;
      ray_from_cache = true;
    }
  }
  const auto build = [&](const Pick& p, uint32_t order, bool part_p1, bool& part_ok,
                         const char*& part_why, uint32_t& excluded, uint32_t& filter,
                         bool& provisional, bool& alpha_written) {
    const ::quest_nd::NdDrawCapture& d = *p.d;
    ::quest_nd::NdGpuLight L{};
    NdOvState::LightLog log;
    NdOvSplit(d.vs_bank, L.vs_bank);
    NdOvSplit(d.ps_bank, L.ps_bank);
    NdOvSplit(d.shared, L.shared);
    L.family = d.family;
    L.vs_base = ::quest_nd::NdVsBase(::quest_nd::NdVsKind(d.vs_kind));
    L.order = order;
    L.flags = p.sun ? ::quest_nd::kNdGpuSun : ::quest_nd::kNdGpuLocal;
    if (d.alpha_test) L.flags |= ::quest_nd::kNdGpuAlphaTest;
    if (d.cmode[3] != 0) L.flags |= ::quest_nd::kNdGpuNeedAlpha;
    L.blend = ::quest_nd::NdGpuPackBlend(d.cmode[0], d.cmode[1], d.cmode[2], d.cmode[3]);
    // Globals: their stencil test against ST; every light: the alpha-test function
    // (amendment A5; the reference is shared +580).
    L.stencil = ::quest_nd::NdGpuPackStencil(p.sun && d.st_enable, d.st_func, d.st_ref, d.st_mask,
                                             d.alpha_func);
    for (uint32_t i = 0; i < 4; ++i) L.tex[i] = 0xFFFFFFFFu;  // kNdTexNone in every byte
    const bool excluded_light =
        part_p1 && !p.sun &&
        (unsupported_common(d) || d.family >= ::quest_nd::kNdFamSupportedCount ||
         ::quest_nd::NdFamilyIsGlobal(d.family) ||
         !::quest_nd::NdVsKindSupported(::quest_nd::NdVsKind(d.vs_kind)));
    if (excluded_light) {
      // Exclusion by the light's screen rect (needs the VS base for its sphere).
      if (!L.vs_base) {
        part_ok = false;
        part_why = "unsupported-vs";
      }
      const uint32_t b = L.vs_base ? L.vs_base : 208;
      const float centre[3] = {NdOvVsLight(d, b + 1, 0), NdOvVsLight(d, b + 1, 1),
                               NdOvVsLight(d, b + 1, 2)};
      float radius = -1.0f;
      const float inv_sq = NdOvVsLight(d, b + 5, 0);
      const float plain = NdOvVsLight(d, b + 4, 0);
      if (inv_sq > 0.0f && std::isfinite(inv_sq)) radius = 1.0f / std::sqrt(inv_sq);
      else if (plain > 0.0f && std::isfinite(plain)) radius = plain;
      float rect[4] = {1.0f, 1.0f, 0.0f, 0.0f};  // x0 > x1: the whole rect
      if (radius > 0.0f) NdOvSphereRect(d, conv, centre, radius, rect);
      L.flags |= ::quest_nd::kNdGpuExclude;
      std::memcpy(L.aux, rect, sizeof(rect));
      ++excluded;
      log.excluded = true;
    } else {
      // Ray / uv maps.
      if (p.sun) {
        ::quest_nd::NdRayMap ray{};
        float uv_map[4] = {};
        bool borrowed = false, exact_vs = false;
        if (!NdOvSunMaps(*p.d, conv, have_local_ray ? &local_ray : nullptr, uv_map, &ray,
                         borrowed, exact_vs)) {
          part_ok = false;
          // No local map of this camera (globals-only block, no matching cache).
          part_why = (exact_vs || have_local_ray) ? "no-ray" : "no-local-ray";
        }
        if (borrowed) L.flags |= ::quest_nd::kNdGpuRayFromLocal;
        // D4: exact only with the hashed vs0 (maps from its own registers).
        provisional |= borrowed || !exact_vs;
        std::memcpy(L.ray0, ray.ray0, 16);
        std::memcpy(L.ray_x, ray.ray_x, 16);
        std::memcpy(L.ray_y, ray.ray_y, 16);
        std::memcpy(L.ndc_map, ray.ndc_map, 16);
        std::memcpy(L.uv_map, uv_map, 16);
        // Its stencil write, applied before the next global's test (D2; a global has no
        // depth test, so only the pass / fail ops matter).
        ::quest_nd::NdGpuSunStencilWrite(L, d.st_enable, d.st_wmask, d.st_pass, d.st_fail);
        // D2 / D4: what this global draw used, as captured at bind (the GS sets the dynamic
        // stencil reference / compare / write masks from the same fixed-function state).
        const auto v4 = [](const float* v) {
          return fmt::format("{:.9g},{:.9g},{:.9g},{:.9g}", v[0], v[1], v[2], v[3]);
        };
        NdLog(fmt::format(
            "nd-light ov-sun n={} i={} fam={} vs={} vs_hash={:016X} ps_hash={:016X} exact_vs={} "
            "vs_c208={} vs_c209={} ps_c208={} ps_c209={} st={},{},{},{},{},{},{},{} two={} "
            "ccw={},{},{},{},{},{},{} depth={},{},{} cull={} uv_map={} ray0={:.9g},{:.9g},{:.9g}",
            s.sample_no, order, ::quest_nd::NdFamilyName(d.family),
            ::quest_nd::NdVsKindName(d.vs_kind), d.vs_hash, d.ps_hash, int(exact_vs),
            v4(&d.vs_light[0]), v4(&d.vs_light[4]), v4(&d.ps_c208_213[0]), v4(&d.ps_c208_213[4]),
            d.st_enable, d.st_func, d.st_ref, d.st_mask, d.st_wmask, d.st_pass, d.st_fail,
            d.st_zfail, d.st_two_sided, d.ccw_func, d.ccw_ref, d.ccw_mask, d.ccw_wmask, d.ccw_pass,
            d.ccw_fail, d.ccw_zfail, d.depth_enable, d.depth_func, d.depth_write, d.cull,
            v4(uv_map), ray.ray0[0], ray.ray0[1], ray.ray0[2]));
      } else {
        const ::quest_nd::NdRayMap ray = NdOvRayMap(d, conv);
        if (!ray.ok) {
          part_ok = false;
          part_why = "no-ray";
        }
        std::memcpy(L.ray0, ray.ray0, 16);
        std::memcpy(L.ray_x, ray.ray_x, 16);
        std::memcpy(L.ray_y, ray.ray_y, 16);
        std::memcpy(L.ndc_map, ray.ndc_map, 16);
        const uint32_t b = L.vs_base;
        L.aux[0] = NdOvVsLight(d, b + 1, 0);
        L.aux[1] = NdOvVsLight(d, b + 1, 1);
        L.aux[2] = NdOvVsLight(d, b + 1, 2);
        const float inv_sq = NdOvVsLight(d, b + 5, 0);
        L.aux[3] = inv_sq != 0.0f ? 1.0f / inv_sq : 0.0f;
        if (d.cmode[3] != 0) alpha_written = true;
      }
      // Textures of the family (the image table) and their implicit LOD.
      const uint32_t mask = ::quest_nd::NdFamilyTextureMask(d.family);
      for (uint32_t stage = 0; stage < 16; ++stage) {
        if (!(mask & (1u << stage))) continue;
        const ::quest_nd::NdTexCapture& t = d.tex[stage];
        if (!t.valid || !t.view || !t.sampler) {
          part_ok = false;
          part_why = "unsupported-tex";
          continue;
        }
        if (t.min_filter != t.mag_filter || t.aniso) log.filter_flag = true;
        // ps0 s15 (shadow map, implicit LOD at shadow-space coordinates; lod[15] stays 0):
        // only exact when the sampler result does not depend on the LOD: one selectable
        // mip (the effective sampler range, which also covers a one-mip image),
        // min == mag, no anisotropy. Otherwise the PCF taps may differ: skip P0.
        if (p.sun && stage == 15 &&
            (t.mip_max > t.mip_min || t.min_filter != t.mag_filter || t.aniso)) {
          part_ok = false;
          part_why = "shadow-lod";
          continue;
        }
        uint32_t index = UINT32_MAX;
        for (uint32_t i = 0; i < table.size(); ++i) {
          if (table[i].view == t.view && table[i].sampler == t.sampler &&
              table[i].layout == t.layout) {
            index = i;
            break;
          }
        }
        if (index == UINT32_MAX) {
          if (table.size() >= kNdOvMaxImages) {
            table_problem = "too-many-images";
            continue;
          }
          index = uint32_t(table.size());
          table.push_back({t.view, t.sampler, t.layout, t.generation});
          images.push_back({t.view, t.sampler, t.layout, t.format, t.guest_handle});
        }
        ::quest_nd::NdGpuSetTex(L, stage, index);
        L.lod[stage] = NdOvImplicitLod(d, stage, L.uv_map);
      }
      if (log.filter_flag) ++filter;
    }
    // CPU values of the GPU echo (bitwise comparison after the fence).
    log.echo_local = !p.sun && L.vs_base;
    if (log.echo_local) {
      const uint32_t i1 = (L.vs_base + 1 - 208) * 4, i4 = (L.vs_base + 4 - 208) * 4;
      log.echo[0] = d.vs_light[i1 + 0];
      log.echo[1] = d.vs_light[i1 + 1];
      log.echo[2] = d.vs_light[i1 + 2];
      log.echo[3] = d.vs_light[i4];
    }
    log.echo[4] = d.color_out[0];
    log.echo[5] = d.color_out[4];
    log.echo[6] = d.color_out[8];
    log.echo[7] = p.sun ? d.ps_c208_213[2] : d.ps_c208_213[4 + 2];
    log.order = order;
    log.family = d.family;
    log.vs_kind = d.vs_kind;
    log.record_address = p.record_address;
    log.seq = d.seq;
    log.command_index = d.command_index;
    log.flags = d.flags;
    log.gpu_flags = L.flags;
    log.blend = L.blend;
    log.stencil = L.stencil;
    log.vs_base = L.vs_base;
    log.occurrence_id = d.occurrence_id;
    log.sun = p.sun;
    for (uint32_t i = 0; i < 16; ++i) log.tex[i] = uint8_t(L.tex[i >> 2] >> (8 * (i & 3)));
    std::memcpy(log.ray + 0, L.ray0, 16);
    std::memcpy(log.ray + 4, L.ray_x, 16);
    std::memcpy(log.ray + 8, L.ray_y, 16);
    std::memcpy(log.ray + 12, L.ndc_map, 16);
    std::memcpy(log.uv_map, L.uv_map, 16);
    std::memcpy(log.aux, L.aux, 16);
    gpu.push_back(L);
    logs.push_back(log);
  };
  NdOvState::PartLog part[2];
  // P0 first (orders 0..), then P1.
  if (p0_ok) {
    part[0].first = uint32_t(gpu.size());
    bool alpha_written = false;
    for (const Pick& p : p0)
      build(p, uint32_t(gpu.size()), false, p0_ok, p0_why, part[0].excluded, part[0].filter,
            part[0].provisional, alpha_written);
    part[0].count = uint32_t(gpu.size()) - part[0].first;
    part[0].ray_cached = ray_from_cache;
    if (!p0_ok) {
      gpu.resize(part[0].first);
      logs.resize(part[0].first);
    }
  }
  if (p1_ok) {
    part[1].first = uint32_t(gpu.size());
    bool alpha_written = false, provisional = false;
    for (const Pick& p : p1)
      build(p, uint32_t(gpu.size()), true, p1_ok, p1_why, part[1].excluded, part[1].filter,
            provisional, alpha_written);
    part[1].count = uint32_t(gpu.size()) - part[1].first;
    part[1].alpha_info = alpha_written;
    if (!p1_ok) {
      gpu.resize(part[1].first);
      logs.resize(part[1].first);
    } else if (chain && part[1].count == p1.size()) {
      // R1b D9 rest: the family ordinal of every step-supported local (NdOvBuildStepPlan's
      // predicate and numbering: title order within [S1, V)), so the readback can turn the
      // per-light touched counts into step candidates.
      std::array<uint32_t, ::quest_nd::kNdOvFamilySlots> fam_count{};
      for (size_t i = 0; i < p1.size(); ++i) {
        const ::quest_nd::NdDrawCapture& d = *p1[i].d;
        if (d.family >= ::quest_nd::kNdFamSupportedCount || ::quest_nd::NdFamilyIsGlobal(d.family) ||
            !::quest_nd::NdVsKindSupported(::quest_nd::NdVsKind(d.vs_kind)) ||
            (d.flags & ::quest_nd::kNdRecA2C))
          continue;
        logs[part[1].first + i].fam_j = fam_count[d.family]++;
      }
    }
  }
  if (table_problem) {
    NdOvSkip(table_problem, "-");
    return;
  }
  if (p0_why && chain && !p0.empty()) NdOvSkip(p0_why, "P0");
  if (p1_why) NdOvSkip(p1_why, "P1");
  if (!p0_ok && !p1_ok) {
    if (!p0_why && !p1_why) NdOvSkip("no-lights", "-");
    return;
  }
  // The inputs must still be what the draws sampled (amendment D4).
  for (const ImageKey& key : table) {
    const auto found = native_texture_images_.find(key.generation);
    if (found == native_texture_images_.end() ||
        NativeVulkanHandleIdentity(found->second->resource.view) != key.view ||
        uint32_t(found->second->layout) != key.layout) {
      NdOvSkip("target-changed", "-");
      return;
    }
  }
  // R1b G5 crit. 3: a dump sample also copies the window of the block's depth target (depth
  // aspect, as the light block left it at V) for the depth-discontinuity map of
  // quest/tools/nd/r1_dump_view.py. A failed copy only drops the depth file.
  if (s.dump) {
    s.depth_format = NdOvCopyWindow(command_buffer, kNdOvDepth, false) ? uint32_t(s.depth->format) : 0u;
    s.region_refused = false;
  }

  // ---- upload, descriptors, dispatches ----
  uint8_t* mapping = s.buffer.mapping;
  std::memcpy(mapping + s.offset[kNdOvLights], gpu.data(), gpu.size() * sizeof(::quest_nd::NdGpuLight));
  const uint32_t tag_zero = 0;
  std::memcpy(mapping + s.offset[kNdOvTag], &tag_zero, 4);
  // D1: the host zeroes the stats blocks too (the GPU fill below stays the primary zero)
  // and plants canary[0]; the fill must clear it, and canary[1] gets the tag after the
  // dispatch. The readback tells a lost fill from a block written by something else.
  std::memset(mapping + s.offset[kNdOvStats], 0, size_t(s.bytes[kNdOvStats]));
  for (uint32_t block = 0; block < ::quest_nd::kNdOvStatsBlocks; ++block) {
    const uint32_t canary = ::quest_nd::kNdOvCanaryHost;
    std::memcpy(mapping + s.offset[kNdOvStats] + block * sizeof(::quest_nd::NdOvStats) +
                    offsetof(::quest_nd::NdOvStats, canary),
                &canary, 4);
  }
  const VkDescriptorSet set = s.sets[s.sample_no & 1u];
  std::array<VkDescriptorImageInfo, kNdOvMaxImages> infos{};
  for (uint32_t i = 0; i < kNdOvMaxImages; ++i) {
    if (i < table.size()) {
      infos[i] = {NdOvHandle<VkSampler>(table[i].sampler), NdOvHandle<VkImageView>(table[i].view),
                  VkImageLayout(table[i].layout)};
    } else {
      infos[i] = {null_sampler_, null_texture_2d_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
  }
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = set;
  write.dstBinding = 0;
  write.descriptorCount = kNdOvMaxImages;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = infos.data();
  dfn.vkUpdateDescriptorSets(vulkan_device->device(), 1, &write, 0, nullptr);
  if (!s.buffer_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.buffer.memory;
    range.offset = 0;
    range.size = VK_WHOLE_SIZE;
    dfn.vkFlushMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  // D1: the window copies (transfer writes) before the zero fill (transfer write): no two
  // transfer commands are ordered without a barrier.
  VkMemoryBarrier copies{};
  copies.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  copies.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  copies.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &copies, 0, nullptr, 0, nullptr);
  dfn.vkCmdFillBuffer(command_buffer, s.buffer.buffer, s.offset[kNdOvStats],
                      s.bytes[kNdOvStats], 0);
  // Everything the lights and the copies wrote -> the compute reads (V.7).
  VkMemoryBarrier in{};
  in.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  in.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                     VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  in.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(
      command_buffer,
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
          VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
          VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &in, 0, nullptr, 0, nullptr);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline_layout, 0,
                              1, &set, 0, nullptr);
  const VkDeviceAddress base = s.buffer.device_address;
  uint32_t debug_flags = 0;
  if (flags_cvar & 0x08u) debug_flags |= ::quest_nd::kNdOvFlipY;
  if (flags_cvar & 0x80u) debug_flags |= ::quest_nd::kNdOvNoEarlyOut;
  // Bracket test (amendment C1): validate_flags bits 8-11 = k fp32 ULP of P (0 = the
  // default 1, 15 = off). The gates count the pixels outside the bracket. R1c D19 (1): bit 13
  // also moves the analytic ray, bit 14 (with 13) the ray only (nd_ov_host.h).
  debug_flags |= ::quest_nd::NdOvBracketPushFlags(flags_cvar);
  const uint32_t bracket_ray =
      ::quest_nd::NdOvBracketK(flags_cvar) ? ::quest_nd::NdOvBracketRayMode(flags_cvar) : 0u;
  // R1c D19 (2): the env-edge margin of the stage-6 lookups (validate_flags bits 21-24).
  const uint32_t env_code = ::quest_nd::NdOvEnvMarginCode(flags_cvar);
  // One image set per sample (native_out / aux_out): P1, or P0 when there is no P1 or
  // validate_flags bit 16 asks for P0 (D3). R1b D19: with bit 16 a sample without P0 (a step
  // sample, a block without globals) dumps nothing and keeps the dump request for the next
  // chain sample with P0 (before, a step sample took the request and dumped its P1, so the
  // night P0 dump of ps2 / ps3 depended on the step parity).
  const bool want_p0_images = (flags_cvar & 0x10000u) != 0;
  const bool images_p0 = s.dump && p0_ok && (!p1_ok || want_p0_images);
  const bool images_p1 = s.dump && p1_ok && !images_p0 && !want_p0_images;
  if (s.dump && want_p0_images && !images_p0)
    NdLog(fmt::format("nd-light ov-dump-wait n={} reason={}", s.sample_no, chain ? "no-p0" : "step"));
  // R1b D18: the shadow-edge margin of the ps0 / ps1 PCF (validate_flags bits 17-20).
  const uint32_t shadow_code = ::quest_nd::NdOvShadowMarginCode(flags_cvar);
  const uint32_t variants = (s.pipelines[1] && !(flags_cvar & 0x1000u)) ? 2u : 1u;
  uint32_t variant = 0;
  const auto dispatch = [&](uint32_t which, uint64_t base_region, uint64_t real_region,
                            uint32_t mode, uint32_t flags, bool images) {
    images = images && variant == 0;  // the dumped images are the default build's
    ::quest_nd::NdOvPush push{};
    NdOvSplit(base + s.offset[kNdOvLights], push.lights);
    NdOvSplit(base + s.offset[base_region], push.base);
    NdOvSplit(base + s.offset[real_region], push.real);
    if (which == 0 && s.stencil_copied) NdOvSplit(base + s.offset[kNdOvSt], push.stencil);
    // R1b D2: a base the scope load-op clears is the clear value (the copy was skipped).
    if (s.region_mode[base_region] == uint8_t(::quest_nd::NdOvBaseMode::kClear))
      flags |= ::quest_nd::kNdOvBaseClear;
    flags |= ::quest_nd::NdOvShadowMarginFlags(shadow_code);  // D18 (only ps0 / ps1 use it)
    flags |= ::quest_nd::NdOvEnvMarginFlags(env_code);        // R1c D19 (stage-6 lookups only)
    NdOvSplit(base + s.offset[kNdOvStats] + (variant * 2 + which) * sizeof(::quest_nd::NdOvStats),
              push.stats);
    if (images) {
      NdOvSplit(base + s.offset[kNdOvNative], push.native_out);
      NdOvSplit(base + s.offset[kNdOvAux], push.aux_out);
      flags |= ::quest_nd::kNdOvWriteImages;
    }
    push.first_light = part[which].first;
    push.light_count = part[which].count;
    push.rect[0] = s.rect.offset.x;
    push.rect[1] = s.rect.offset.y;
    push.rect[2] = int32_t(s.rect.extent.width);
    push.rect[3] = int32_t(s.rect.extent.height);
    push.mode = mode;
    push.flags = flags | debug_flags;
    push.primary_model = primary;
    push.sample = s.sample_no;
    dfn.vkCmdPushConstants(command_buffer, s.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                           sizeof(push), &push);
    dfn.vkCmdDispatch(command_buffer, (s.rect.extent.width + 7) / 8,
                      (s.rect.extent.height + 7) / 8, 1);
    if (variant) return;
    part[which].valid = true;
    part[which].mode = mode;
    part[which].flags = push.flags;
    part[which].stats_block = which;
    part[which].base_region = base_region;
    part[which].real_region = real_region;
    part[which].images = images;
    part[which].base_mode = s.region_mode[base_region];
    part[which].shadow_margin = shadow_code;
    part[which].env_margin = env_code;
    part[which].bracket_ray = bracket_ray;
  };
  for (variant = 0; variant < variants; ++variant) {
    dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipelines[variant]);
    if (p0_ok)
      dispatch(0, kNdOvW0, s.globals_only ? kNdOvW2 : kNdOvW1, 0, ::quest_nd::kNdOvSunPart,
               images_p0);
    if (p1_ok) {
      if (chain)
        dispatch(1, kNdOvW1, kNdOvW2, 0,
                 part[1].alpha_info ? ::quest_nd::kNdOvAlphaInformational : 0u, images_p1);
      else
        dispatch(1, kNdOvW0, kNdOvW1, 1,
                 part[1].alpha_info ? ::quest_nd::kNdOvAlphaInformational : 0u, images_p1);
    }
  }
  // R1b D18: a P0 dump also copies the stage-15 shadow map of its first ps0 / ps1 global (the
  // whole sampled mip; after the dispatches, which read it; layout restored).
  s.pending_shadow_bytes = 0;
  s.pending_shadow_note.clear();
  if (images_p0) {
    const NdOvState::LightLog* pcf_light = nullptr;
    for (uint32_t i = part[0].first; i < part[0].first + part[0].count && i < logs.size(); ++i) {
      if ((logs[i].family == ::quest_nd::kNdFamPs0 || logs[i].family == ::quest_nd::kNdFamPs1) &&
          logs[i].tex[15] != ::quest_nd::kNdTexNone) {
        pcf_light = &logs[i];
        break;
      }
    }
    NativeTextureImage* map = nullptr;
    if (!pcf_light) {
      s.pending_shadow_note = "no-pcf-global";
    } else if (pcf_light->tex[15] >= table.size()) {
      s.pending_shadow_note = "no-image";
    } else if (const auto found = native_texture_images_.find(table[pcf_light->tex[15]].generation);
               found == native_texture_images_.end()) {
      s.pending_shadow_note = "image-gone";
    } else {
      map = found->second.get();
    }
    if (map) {
      const bool depth_map = (map->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0;
      const VkImageAspectFlags copy_aspect = depth_map ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                                       : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT);
      uint32_t texel = 0;
      switch (map->format) {
        case VK_FORMAT_R32_SFLOAT:
        case VK_FORMAT_R32_UINT:
        case VK_FORMAT_D32_SFLOAT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_R16G16_SFLOAT: texel = 4; break;
        case VK_FORMAT_R16_SFLOAT:
        case VK_FORMAT_R16_UNORM:
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_D16_UNORM_S8_UINT: texel = 2; break;
        case VK_FORMAT_R16G16B16A16_SFLOAT:
        case VK_FORMAT_R32G32_SFLOAT: texel = 8; break;
        default: texel = 0; break;
      }
      const uint32_t mip = map->view_range.baseMipLevel;
      const uint32_t layer = map->view_range.baseArrayLayer;
      const uint32_t w = std::max<uint32_t>(1, map->width >> mip);
      const uint32_t h = std::max<uint32_t>(1, map->height >> mip);
      const uint64_t bytes = uint64_t(w) * h * texel;
      if (!texel) s.pending_shadow_note = fmt::format("format-{}", uint32_t(map->format));
      else if (!(map->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) s.pending_shadow_note = "no-transfer-src";
      else if (map->samples != VK_SAMPLE_COUNT_1_BIT) s.pending_shadow_note = "multisampled";
      else if (map->layout == VK_IMAGE_LAYOUT_UNDEFINED) s.pending_shadow_note = "undefined-layout";
      else if (bytes > (64ull << 20)) s.pending_shadow_note = "too-large";
      if (s.pending_shadow_note.empty() && s.shadow_buffer.capacity < bytes) {
        if (s.shadow_buffer.buffer) {
          s.retired.push_back({s.shadow_buffer, s.frame});
          s.shadow_buffer = NativeUploadBuffer{};
        }
        if (!CreateNativeUploadBuffer(NdOvAlign(bytes, 1u << 20), s.shadow_buffer, true)) {
          s.shadow_buffer = NativeUploadBuffer{};
          s.pending_shadow_note = "no-buffer";
        } else {
          s.shadow_coherent =
              (vulkan_device->memory_types().host_coherent & (1u << s.shadow_buffer.memory_type)) != 0;
        }
      }
      if (s.pending_shadow_note.empty()) {
        const VkImageAspectFlags range_aspect =
            depth_map ? (map->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT))
                      : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT);
        const NativeImageLayoutSynchronization sync =
            ImageLayoutSynchronization(map->layout, range_aspect);
        const VkImageLayout copy_layout = map->layout == VK_IMAGE_LAYOUT_GENERAL
                                              ? VK_IMAGE_LAYOUT_GENERAL
                                              : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = sync.access;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = map->layout;
        barrier.newLayout = copy_layout;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = map->resource.image;
        barrier.subresourceRange = {range_aspect, mip, 1, layer, 1};
        dfn.vkCmdPipelineBarrier(command_buffer, sync.stages | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                                 &barrier);
        VkBufferImageCopy region{};
        region.imageSubresource = {copy_aspect, mip, layer, 1};
        region.imageExtent = {w, h, 1};
        dfn.vkCmdCopyImageToBuffer(command_buffer, map->resource.image, copy_layout,
                                   s.shadow_buffer.buffer, 1, &region);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = sync.access;
        barrier.oldLayout = copy_layout;
        barrier.newLayout = map->layout;
        dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 sync.stages | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                                 0, nullptr, 1, &barrier);
        s.pending_shadow_bytes = bytes;
        s.pending_shadow_w = w;
        s.pending_shadow_h = h;
        s.pending_shadow_format = uint32_t(map->format);
        s.pending_shadow_texel = texel;
        s.pending_shadow_mip = mip;
        s.pending_shadow_order = pcf_light->order;
      }
    }
  }
  // The tag proves the recording ran (amendment D2).
  VkMemoryBarrier tag_barrier{};
  tag_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  tag_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  tag_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &tag_barrier, 0, nullptr, 0,
                           nullptr);
  dfn.vkCmdFillBuffer(command_buffer, s.buffer.buffer, s.offset[kNdOvTag], 4, s.sample_no);
  for (uint32_t block = 0; block < ::quest_nd::kNdOvStatsBlocks; ++block)  // D1 canary[1]
    dfn.vkCmdFillBuffer(command_buffer, s.buffer.buffer,
                        s.offset[kNdOvStats] + block * sizeof(::quest_nd::NdOvStats) +
                            offsetof(::quest_nd::NdOvStats, canary) + 4,
                        4, s.sample_no);
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
  // Later writers of the inputs synchronize against VS / FS only (ImageLayoutSynchronization
  // never names COMPUTE): this execution dependency is mandatory (V.10).
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_TRANSFER_BIT,
                           0, 0, nullptr, 0, nullptr, 0, nullptr);
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  s.buffer_last_frame = s.frame;
  s.busy = true;
  s.busy_slot = active_frame_slot_ & 1u;
  s.busy_frame = s.frame;

  // ---- what the readback needs (A's slot is not used after this point) ----
  s.pending = true;
  s.pending_kind = s.kind;
  s.pending_slot = active_frame_slot_ & 1u;
  s.pending_frame = s.frame;
  s.pending_sample = s.sample_no;
  s.pending_submitted = diagnostic_submitted_frame_;
  s.pending_light_frame = slot->frame;
  s.pending_k = s.step_family != 0xFF ? s.k_global : s.k;
  s.pending_step_family = s.step_family;
  s.pending_step_j = s.step_j;
  s.pending_primary = primary;
  s.pending_variants = variants;
  s.pending_rect = s.rect;
  s.pending_windowed = s.windowed;
  s.pending_fov = s.fov;
  s.pending_vrs = s.vrs;
  s.pending_dump = s.dump && (images_p0 || images_p1);
  s.pending_stencil = p0_ok && s.stencil_copied;
  s.pending_st_mode = s.st_mode;
  s.pending_depth_format = s.pending_dump ? s.depth_format : 0u;
  s.pending_cmds = s.cmds_contrib;
  s.pending_recs = recs;
  s.pending_late = 0;  // filled at frame end? counted after V: reported with the next line
  s.pending_end = s.end_reason;
  s.parts[0] = part[0];
  s.parts[1] = part[1];
  s.lights = std::move(logs);
  s.images = std::move(images);
  if (s.pending_dump) s.dump_next = false;
}

// ---------------------------------------------------------------- readback --
// After the slot fence (also called for the summary when capture stops).
void Gta4NativeGraphicsSystem::NdOvReadback(bool summary_only) {
  NdOvState& s = *nd_ov_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device =
      vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  const auto summary = [&](bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!s.sum_dirty) return;
    if (!force && s.last_sum.time_since_epoch().count() &&
        now - s.last_sum < std::chrono::seconds(5))
      return;
    s.last_sum = now;
    s.sum_dirty = false;
    std::string skipped;
    for (const auto& [reason, count] : s.skips)
      skipped += fmt::format("{}{}:{}", skipped.empty() ? "" : ",", reason, count);
    // D10: "-" when nothing was compared (was 0.000000 per model).
    const auto ratios = [](const std::array<uint64_t, kNdOvModels>& exact, uint64_t px) {
      return ::quest_nd::NdOvRatioText(exact, px);
    };
    uint32_t best = 0;
    for (uint32_t m = 1; m < kNdOvModels; ++m)
      if (s.agg_exact[m] > s.agg_exact[best]) best = m;
    // D6: mismatch / gt2 / max / signed / outside count every px a family changed
    // (signed_mean over those px); fam_sole the px only that family changed.
    std::string fam, fam_px, fam_sole;
    for (uint32_t f = 0; f < 16; ++f) {
      const auto& a = s.fam[f];
      if (!a.touched) continue;
      fam += fmt::format("{}{}:{}/{}/{}/{}/{:.4f}/{}", fam.empty() ? "" : ",",
                         ::quest_nd::NdFamilyName(uint8_t(f)), a.touched, a.mismatch, a.gt2, a.max,
                         a.px ? double(a.signed_sum) / (3.0 * double(a.px)) : 0.0, a.outside);
      fam_px += fmt::format("{}{}:{}", fam_px.empty() ? "" : ",",
                            ::quest_nd::NdFamilyName(uint8_t(f)), a.px);
      fam_sole += fmt::format("{}{}:{}/{}/{}/{}/{:.4f}/{}", fam_sole.empty() ? "" : ",",
                              ::quest_nd::NdFamilyName(uint8_t(f)), a.sole_px, a.sole_mismatch,
                              a.sole_gt2, a.sole_max,
                              a.sole_px ? double(a.sole_signed) / (3.0 * double(a.sole_px)) : 0.0,
                              a.sole_outside);
    }
    std::vector<std::pair<double, uint32_t>> worst;
    for (const auto& [rec, a] : s.step_lights)
      if (a.touched) worst.emplace_back(double(a.gt2) / double(a.touched), rec);
    std::sort(worst.rbegin(), worst.rend());
    std::string worst_text;
    for (size_t i = 0; i < worst.size() && i < 5; ++i) {
      const auto& a = s.step_lights[worst[i].second];
      worst_text += fmt::format("{}{:08X}:{}/{}", i ? "," : "", worst[i].second, a.gt2, a.touched);
    }
    NdLog(fmt::format(
        "nd-light ov-sum samples={} skipped={} model_exact={} best={} fam={} step_lights={} "
        "worst={} p0_exact={} step_exact={} precise_exact={} precise_outside={} pending={} "
        "busy={} fill_lost={} step_px={} fam_px={} fam_sole={}",
        s.samples, skipped.empty() ? std::string("-") : skipped, ratios(s.agg_exact, s.agg_px),
        best, fam.empty() ? std::string("-") : fam, s.step_lights.size(),
        worst_text.empty() ? std::string("-") : worst_text, ratios(s.p0_exact, s.p0_px),
        ratios(s.step_exact, s.step_px), ratios(s.precise_exact, s.precise_px),
        NdOvJoinU64(s.precise_fam_outside.data(), 16, ','), s.pending_count, s.busy_count,
        s.fill_lost, s.step_px, fam_px.empty() ? std::string("-") : fam_px,
        fam_sole.empty() ? std::string("-") : fam_sole));
    // R1b D2 / D18: the P0 base modes, ov-stencil sums and P0 shadow counters (variant 0).
    NdLog(fmt::format("nd-light ov-sum-p0 base=current:{},owner:{},clear:{},detached:{} "
                      "written_fail={} p0_unwritten={} shadow={} shadow_edge={} off_edge_gt2={} "
                      "off_edge_max={} env={} env_edge={} off_edges_gt2={} off_edges_max={}",
                      s.p0_base[0], s.p0_base[1], s.p0_base[2], s.p0_base[3], s.p0_written_fail,
                      s.p0_unwritten, NdOvJoinU64(s.p0_shadow.data(), 8, '/'), s.p0_shadow[1],
                      s.p0_shadow[4], s.p0_shadow[5], NdOvJoinU64(s.p0_env.data(), 3, '/'),
                      s.p0_env[0], s.p0_shadow[4] - std::min(s.p0_shadow[4], s.p0_env[1]),
                      s.p0_env[2]));
  };
  if (summary_only || !s.pending || !vulkan_device || !s.buffer.mapping) {
    summary(true);
    return;
  }
  s.pending = false;
  // R1c: a sample dropped below after its dump was recorded keeps the dump request.
  const auto rearm_dump = [&]() {
    if (s.pending_dump) s.dump_next = true;
  };
  const auto& dfn = vulkan_device->functions();
  if (!s.buffer_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.buffer.memory;
    range.offset = 0;
    range.size = VK_WHOLE_SIZE;
    dfn.vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  const uint8_t* mapping = s.buffer.mapping;
  uint32_t tag = 0;
  std::memcpy(&tag, mapping + s.offset[kNdOvTag], 4);
  if (tag != s.pending_sample) {
    rearm_dump();
    NdOvSkip("not-executed", "-");
    return;
  }

  // ---- selftest ----
  if (s.pending_kind == NdOvState::Kind::kSelftest) {
    const uint32_t n = s.selftest_count;
    uint32_t ok = 0, bad = 0;
    std::string first_bad;
    // Results: one uvec4 per vector (native_out); expected words beyond 4 are not produced.
    constexpr size_t kExpected =
        std::min<size_t>(sizeof(::quest_nd::NdSelftestVector::expected), 16) / 4;
    constexpr size_t kInWords = sizeof(::quest_nd::NdSelftestVector::in) / 4;
    const auto words = [](const uint32_t* w, size_t count) {
      std::string text;
      for (size_t i = 0; i < count; ++i) text += fmt::format("{}{:08X}", i ? "," : "", w[i]);
      return text;
    };
    // D15: block 0 = the default build, block 1 = the precise build (when it ran).
    uint32_t precise_ok = 0, precise_bad = 0, contracted = 0;
    std::string precise_first_bad;
    for (uint32_t variant = 0; variant < s.selftest_variants; ++variant) {
      uint32_t& n_ok = variant ? precise_ok : ok;
      uint32_t& n_bad = variant ? precise_bad : bad;
      std::string& first = variant ? precise_first_bad : first_bad;
      for (uint32_t i = 0; i < n && i < s.selftest_vectors.size(); ++i) {
        uint32_t got[4];
        std::memcpy(got, mapping + s.offset[kNdOvSelfOut] + (uint64_t(variant) * n + i) * 16, 16);
        const ::quest_nd::NdSelftestVector& v = s.selftest_vectors[i];
        if (::quest_nd::NdSelftestCheck(v, got)) {
          ++n_ok;
        } else if (!variant && ::quest_nd::NdSelftestContractable(v.in[0])) {
          ++contracted;  // the default build fused a multiply-add chain (D17): reported only
        } else {
          if (!n_bad)
            first = fmt::format("{}:{}:{}->{} expected {}", i, ::quest_nd::NdSelftestKindName(v.in[0]),
                                words(v.in, kInWords), words(got, kExpected),
                                words(v.expected, kExpected));
          ++n_bad;
        }
      }
    }
    NdLog(fmt::format("nd-light selftest vectors={} ok={} bad={} first_bad={}{}{}", n, ok, bad,
                      first_bad.empty() ? std::string("-") : first_bad,
                      contracted ? fmt::format(" contracted={}", contracted) : std::string(),
                      s.selftest_variants > 1
                          ? fmt::format(" precise_ok={} precise_bad={} precise_first_bad={}", precise_ok,
                                        precise_bad,
                                        precise_first_bad.empty() ? std::string("-") : precise_first_bad)
                          : std::string()));
    return;
  }

  // ---- sample ----
  const bool step = s.pending_kind == NdOvState::Kind::kStep;
  const uint32_t primary = s.pending_primary;
  // D1 / D8: every block first. A block failing NdOvStatsCheck (nd_ov_host.h: px + excl ==
  // rect, every counter a subset of px, histograms partition px, canary) drops the whole
  // sample from the sums: ov-skip reason=stats-corrupt plus an ov-corrupt line. A step
  // sample in which neither the replay nor the real HDR changed an RGB value of the window
  // (px_active == 0) drops as ov-skip reason=step-empty.
  {
    const uint64_t rect_px =
        uint64_t(s.pending_rect.extent.width) * uint64_t(s.pending_rect.extent.height);
    for (uint32_t block = 0; block < 2 * s.pending_variants; ++block) {
      const uint32_t which = block & 1u, variant = block >> 1;
      const NdOvState::PartLog& part = s.parts[which];
      if (!part.valid) continue;
      ::quest_nd::NdOvStats st;
      std::memcpy(&st, mapping + s.offset[kNdOvStats] + block * sizeof(::quest_nd::NdOvStats),
                  sizeof(st));
      const bool alpha_info = (part.flags & ::quest_nd::kNdOvAlphaInformational) != 0;
      const ::quest_nd::NdOvCanary canary = ::quest_nd::NdOvCanaryState(st, s.pending_sample);
      if (const char* bad =
              ::quest_nd::NdOvStatsCheck(st, rect_px, alpha_info, part.mode, s.pending_sample)) {
        NdLog(fmt::format("nd-light ov-corrupt n={} f={} part={} variant={} type={} check={} "
                          "canary={} canary0={:08X} canary1={:08X} rect_px={} px={} excl={} "
                          "touched={} active={} win={}",
                          s.pending_sample, s.pending_light_frame, which ? "P1" : "P0", variant,
                          step ? "step" : "chain", bad, ::quest_nd::NdOvCanaryName(canary),
                          st.canary[0], st.canary[1], rect_px, st.px, st.px_excluded,
                          st.px_touched, st.px_active, int(s.pending_windowed)));
        rearm_dump();
        NdOvSkip("stats-corrupt", which ? "P1" : "P0");
        summary(false);
        return;
      }
    }
    if (step && s.parts[1].valid) {
      ::quest_nd::NdOvStats st;
      std::memcpy(&st, mapping + s.offset[kNdOvStats] + 1 * sizeof(::quest_nd::NdOvStats),
                  sizeof(st));
      if (st.px_active == 0) {
        NdLog(fmt::format("nd-light ov-step-empty n={} k={} step_fam={} step_j={} px={} "
                          "touched={} win={}",
                          s.pending_sample, s.pending_k,
                          s.pending_step_family != 0xFF
                              ? std::string(::quest_nd::NdFamilyName(s.pending_step_family))
                              : std::string("-"),
                          s.pending_step_family != 0xFF ? fmt::format("{}", s.pending_step_j)
                                                        : std::string("-"),
                          st.px, st.px_touched, int(s.pending_windowed)));
        rearm_dump();
        NdOvSkip("step-empty", "P1");
        summary(false);
        return;
      }
    }
  }
  ++s.samples;
  s.sum_dirty = true;
  // R1c G5 crit. 3: a P1 dump is written only when its block (variant 0) has >= 5 px with
  // primary ULP > 2 (n=35 was dumped with gt2 0 while n=36 had ps14 gt2 10); else no file,
  // the request stays armed for the next sample (after 100 deferrals: written anyway).
  bool dump_forced = false;
  if (s.pending_dump && s.parts[1].valid && s.parts[1].images) {
    ::quest_nd::NdOvStats st;
    std::memcpy(&st, mapping + s.offset[kNdOvStats] + 1 * sizeof(::quest_nd::NdOvStats), sizeof(st));
    const uint64_t dump_gt2 = ::quest_nd::NdOvGt2Px(st, s.pending_primary);
    const ::quest_nd::NdOvDumpChoice choice = ::quest_nd::NdOvP1DumpChoice(dump_gt2, s.dump_deferred);
    if (choice == ::quest_nd::NdOvDumpChoice::kDefer) {
      ++s.dump_deferred;
      NdLog(fmt::format("nd-light ov-dump-defer n={} part=P1 gt2={} min={} deferred={}", s.pending_sample,
                        dump_gt2, ::quest_nd::kNdOvDumpMinGt2, s.dump_deferred));
      s.pending_dump = false;
      s.dump_next = true;
    } else {
      dump_forced = choice == ::quest_nd::NdOvDumpChoice::kForced;
    }
  }
  if (s.pending_dump) s.dump_deferred = 0;
  for (uint32_t block = 0; block < 2 * s.pending_variants; ++block) {
    const uint32_t which = block & 1u, variant = block >> 1;
    const NdOvState::PartLog& part = s.parts[which];
    if (!part.valid) continue;
    ::quest_nd::NdOvStats st;
    std::memcpy(&st, mapping + s.offset[kNdOvStats] + block * sizeof(::quest_nd::NdOvStats),
                sizeof(st));
    const char* part_name = which ? "P1" : "P0";
    // Echo (bitwise) of the non-excluded lights of this part.
    uint32_t echo_bad = 0;
    for (uint32_t i = part.first; i < part.first + part.count && i < s.lights.size(); ++i) {
      const NdOvState::LightLog& light = s.lights[i];
      if (light.excluded || light.order >= kNdOvMaxLights) continue;
      const float* gpu_echo = st.echo + light.order * 8;
      bool bad = std::memcmp(gpu_echo + 4, light.echo + 4, 4 * sizeof(float)) != 0;
      if (light.echo_local) bad |= std::memcmp(gpu_echo, light.echo, 4 * sizeof(float)) != 0;
      echo_bad += bad;
    }
    const bool alpha_info = (part.flags & ::quest_nd::kNdOvAlphaInformational) != 0;
    uint32_t best = 0;
    for (uint32_t m = 1; m < kNdOvModels; ++m) {
      const uint32_t a = alpha_info ? st.exact_rgb[m] : st.exact[m];
      const uint32_t b = alpha_info ? st.exact_rgb[best] : st.exact[best];
      if (a > b) best = m;
    }
    const uint32_t* hist_rgb = st.hist_rgb + primary * kNdOvBins;
    const uint32_t* hist_a = st.hist_a + primary * kNdOvBins;
    const double signed_mean =
        st.px_touched ? double(st.signed_rgb[primary]) / (3.0 * double(st.px_touched)) : 0.0;
    const uint32_t max_at = st.max_at[primary];
    // D7: the best model's histograms / signed mean too (same denominator as signed_mean).
    const double best_signed_mean =
        st.px_touched ? double(st.signed_rgb[best]) / (3.0 * double(st.px_touched)) : 0.0;
    const ::quest_nd::NdOvCanary canary = ::quest_nd::NdOvCanaryState(st, s.pending_sample);
    if (canary == ::quest_nd::NdOvCanary::kFillLost) ++s.fill_lost;
    const VkRect2D& r = s.pending_rect;
    NdLog(fmt::format(
        "nd-light ov n={} f={} submitted={} part={} type={} k={} lights={} excluded_lights={} "
        "rect={},{},{}x{} win={} vrs={} fov={} px={} excl={} touched={} stencil_pass={} "
        "exact={} exact_rgb={} max_rgb={} max_a={} best={} primary={} hist_rgb={} hist_a={} "
        "signed_mean={:.4f} max_at={},{} echo_bad={} alpha={} provisional={} cmds={} recs={} "
        "late={} end={} filter={} variant={} bracket_k={} bracket={} gloss={} ray_cached={} "
        "step_fam={} step_j={} active={} exact_active={} exact_rgb_active={} best_hist_rgb={} "
        "best_hist_a={} best_signed_mean={:.4f} best_max_at={},{} fill={} base={} shadow_edge={} "
        "shadow={} shadow_margin={} bracket_ray={} env={} env_margin={} off_edges_gt2={} gt2={}",
        s.pending_sample, s.pending_light_frame, s.pending_submitted, part_name,
        step ? "step" : "chain", step ? fmt::format("{}", s.pending_k) : std::string("-"),
        part.count, part.excluded, r.offset.x, r.offset.y, r.extent.width, r.extent.height,
        int(s.pending_windowed), s.pending_vrs, int(s.pending_fov), st.px, st.px_excluded,
        st.px_touched, which == 0 ? fmt::format("{}", st.px_stencil_pass) : std::string("-"),
        NdOvJoin(st.exact, kNdOvModels, '/'), NdOvJoin(st.exact_rgb, kNdOvModels, '/'),
        NdOvJoin(st.max_ulp_rgb, kNdOvModels, '/'), NdOvJoin(st.max_ulp_a, kNdOvModels, '/'),
        best, primary, NdOvJoin(hist_rgb, kNdOvBins, ','), NdOvJoin(hist_a, kNdOvBins, ','),
        signed_mean, max_at & 0xFFFFu, max_at >> 16, echo_bad, alpha_info ? "info" : "cmp",
        int(part.provisional), s.pending_cmds, s.pending_recs, s.pending_late,
        s.pending_end.empty() ? std::string("-") : s.pending_end, part.filter, variant,
        (part.flags & ::quest_nd::kNdOvBracketMask) >> ::quest_nd::kNdOvBracketShift,
        NdOvJoin(st.bracket, 7, '/'), NdOvJoin(st.gloss, 8, ','), int(part.ray_cached),
        step && s.pending_step_family != 0xFF
            ? std::string(::quest_nd::NdFamilyName(s.pending_step_family))
            : std::string("-"),
        step && s.pending_step_family != 0xFF ? fmt::format("{}", s.pending_step_j)
                                              : std::string("-"),
        st.px_active, NdOvJoin(st.exact_active, kNdOvModels, '/'),
        NdOvJoin(st.exact_rgb_active, kNdOvModels, '/'),
        NdOvJoin(st.hist_rgb + best * kNdOvBins, kNdOvBins, ','),
        NdOvJoin(st.hist_a + best * kNdOvBins, kNdOvBins, ','), best_signed_mean,
        st.max_at[best] & 0xFFFFu, st.max_at[best] >> 16, ::quest_nd::NdOvCanaryName(canary),
        ::quest_nd::NdOvBaseModeName(::quest_nd::NdOvBaseMode(part.base_mode)), st.shadow[1],
        NdOvJoin(st.shadow, 8, '/'), part.shadow_margin,
        ::quest_nd::NdOvBracketRayModeName(part.bracket_ray), NdOvJoin(st.reserved2, 3, '/'),
        part.env_margin, ::quest_nd::NdOvOffEdgesGt2(st), ::quest_nd::NdOvGt2Px(st, primary)));
    // Per family.
    for (uint32_t f = 0; f < 16; ++f) {
      const uint32_t touched = st.fam[f * 4 + 0];
      if (!touched) continue;
      uint32_t lights = 0;
      for (uint32_t i = part.first; i < part.first + part.count && i < s.lights.size(); ++i)
        lights += s.lights[i].family == f;
      // D6: mismatch .. outside over every px the family changed (px=), signed_mean over
      // those px; sole_* over the px only this family changed.
      const uint32_t fpx = st.fam_px[f];
      const uint32_t* sole = st.fam_sole + f * 4;
      NdLog(fmt::format("nd-light ov-fam n={} part={} fam={} lights={} touched={} mismatch={} "
                        "gt2={} max={} signed_mean={:.4f} outside={} variant={} px={} sole_px={} "
                        "sole_mismatch={} sole_gt2={} sole_max={} sole_signed_mean={:.4f} "
                        "sole_outside={}",
                        s.pending_sample, part_name, ::quest_nd::NdFamilyName(uint8_t(f)), lights,
                        touched, st.fam[f * 4 + 1], st.fam[f * 4 + 2], st.fam[f * 4 + 3],
                        fpx ? double(st.fam_signed[f]) / (3.0 * double(fpx)) : 0.0,
                        st.fam_outside[f], variant, fpx, sole[0], sole[1], sole[2], sole[3],
                        sole[0] ? double(st.fam_sole_signed[f]) / (3.0 * double(sole[0])) : 0.0,
                        st.fam_sole_outside[f]));
      if (variant) {
        s.precise_fam_outside[f] += st.fam_outside[f];
        continue;
      }
      auto& a = s.fam[f];
      a.touched += touched;
      a.mismatch += st.fam[f * 4 + 1];
      a.gt2 += st.fam[f * 4 + 2];
      a.max = std::max(a.max, st.fam[f * 4 + 3]);
      a.signed_sum += st.fam_signed[f];
      a.outside += st.fam_outside[f];
      a.px += fpx;
      a.sole_px += sole[0];
      a.sole_mismatch += sole[1];
      a.sole_gt2 += sole[2];
      a.sole_max = std::max(a.sole_max, sole[3]);
      a.sole_signed += st.fam_sole_signed[f];
      a.sole_outside += st.fam_sole_outside[f];
    }
    // The precise build: its ov / ov-fam lines and the model / outside aggregates only.
    if (variant) {
      for (uint32_t m = 0; m < kNdOvModels; ++m)
        s.precise_exact[m] += alpha_info ? st.exact_rgb[m] : st.exact[m];
      s.precise_px += st.px;
      continue;
    }
    // Per light: top 8 by gt2 (every light with flags bit 6; always in step samples).
    std::vector<uint32_t> order;
    for (uint32_t i = part.first; i < part.first + part.count && i < s.lights.size(); ++i)
      order.push_back(i);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
      const uint32_t* la = st.light + s.lights[a].order * 4;
      const uint32_t* lb = st.light + s.lights[b].order * 4;
      return la[2] != lb[2] ? la[2] > lb[2] : la[1] > lb[1];
    });
    const size_t shown = (step || (s.flags_value & 0x40u)) ? order.size() : std::min<size_t>(8, order.size());
    for (size_t j = 0; j < shown; ++j) {
      const NdOvState::LightLog& light = s.lights[order[j]];
      const uint32_t* l = st.light + light.order * 4;
      NdLog(fmt::format("nd-light ov-light n={} i={} fam={} rec={:08X} occ={} seq={} touched={} "
                        "mismatch={} gt2={} max={}{} outside={}",
                        s.pending_sample, light.order, ::quest_nd::NdFamilyName(uint8_t(light.family)),
                        light.record_address, light.occurrence_id, light.seq, l[0], l[1], l[2],
                        l[3],
                        step && which == 1 ? fmt::format(" cls={},{},{},{}", st.cls[0], st.cls[1],
                                                         st.cls[2], st.cls[3])
                                           : std::string(),
                        st.light_outside[light.order]));
      if (step && which == 1 && light.record_address) {
        auto& a = s.step_lights[light.record_address];
        a.touched += l[0];
        a.gt2 += l[2];
        ++a.samples;
      }
    }
    // R1b D9 rest: a chain sample's P1 (every light, not only the 8 logged) -> the step
    // candidates of the next step sample (NdOvStepPickTouched).
    if (!step && which == 1) {
      std::vector<::quest_nd::NdOvTouchedLight> touched;
      for (uint32_t i = part.first; i < part.first + part.count && i < s.lights.size(); ++i) {
        const NdOvState::LightLog& light = s.lights[i];
        if (light.fam_j == UINT32_MAX || light.order >= kNdOvMaxLights) continue;
        touched.push_back({uint8_t(light.family), light.fam_j, st.light[light.order * 4 + 0]});
      }
      s.step_touched = ::quest_nd::NdOvStepTouchedFrom(s.pending_sample, std::move(touched));
    }
    // Aggregates (G6: P0 picks the source rounding, step samples the sum rounding). D8:
    // step_exact over the active px only (a light applied to RGB or the real RGB changed);
    // over the whole rect the untouched px made every model ~1.0.
    for (uint32_t m = 0; m < kNdOvModels; ++m) {
      const uint32_t exact = alpha_info ? st.exact_rgb[m] : st.exact[m];
      s.agg_exact[m] += exact;
      if (which == 0) s.p0_exact[m] += exact;
      if (step && which == 1)
        s.step_exact[m] += alpha_info ? st.exact_rgb_active[m] : st.exact_active[m];
    }
    s.agg_px += st.px;
    if (which == 0) s.p0_px += st.px;
    if (step && which == 1) s.step_px += st.px_active;
    if (which == 0) {  // R1b D2 / D18 (ov-sum-p0)
      ++s.p0_base[std::min<uint32_t>(part.base_mode, ::quest_nd::kNdOvBaseModeCount - 1)];
      for (uint32_t k = 0; k < 8; ++k)
        s.p0_shadow[k] = k == 5 ? std::max<uint64_t>(s.p0_shadow[k], st.shadow[k])
                                : s.p0_shadow[k] + st.shadow[k];
      for (uint32_t k = 0; k < 3; ++k)  // R1c D19: env words ([2] a max)
        s.p0_env[k] = k == 2 ? std::max<uint64_t>(s.p0_env[k], st.reserved2[k])
                             : s.p0_env[k] + st.reserved2[k];
    }

    // ---- D2: the S0 stencil (ST) against what the real globals wrote (base != real) ----
    const uint32_t ww = r.extent.width, wh = r.extent.height;
    const uint64_t wpx = uint64_t(ww) * wh;
    // R1b D2: a base the scope load-op cleared reads as the clear value (no copy was taken).
    const bool base_clear = part.base_mode == uint8_t(::quest_nd::NdOvBaseMode::kClear);
    const bool have_st = which == 0 && s.pending_stencil && s.bytes[kNdOvSt] >= wpx &&
                         (base_clear || s.bytes[part.base_region] >= 8 * wpx) &&
                         s.bytes[part.real_region] >= 8 * wpx;
    if (have_st) {
      const uint8_t* st_bytes = mapping + s.offset[kNdOvSt];
      const uint8_t* base_px = base_clear ? nullptr : mapping + s.offset[part.base_region];
      const uint8_t* real_px = mapping + s.offset[part.real_region];
      const uint32_t packed = part.count ? s.lights[part.first].stencil : 0;  // NdGpuPackStencil
      // nd_ov_host.h NdOvScanStencil: written = RGB differs (as `touched`), p0_unwritten,
      // fail_real (the real values the test rejects), the per-byte histogram.
      const ::quest_nd::NdOvStencilScan scan =
          ::quest_nd::NdOvScanStencil(st_bytes, base_px, real_px, wpx, packed);
      s.p0_written_fail += scan.written_fail;
      s.p0_unwritten += scan.unwritten;
      std::string hist;
      for (uint32_t b = 0; b < 256; ++b)
        if (scan.hist_px[b])
          hist += fmt::format("{}{}:{}/{}/{}", hist.empty() ? "" : ",", b, scan.hist_px[b],
                              scan.hist_written[b], scan.hist_pass[b]);
      NdLog(fmt::format("nd-light ov-stencil n={} px={} sun_written={} pass={} written_fail={} "
                        "test={},{},{},{} hist={} base={} st_base={} p0_unwritten={} fail_real={} "
                        "fail_eq_base={} fail_other={} sun_written_rgba={}",
                        s.pending_sample, wpx, scan.written, scan.pass, scan.written_fail,
                        int(scan.test), scan.func, scan.ref, scan.mask,
                        hist.empty() ? std::string("-") : hist,
                        ::quest_nd::NdOvBaseModeName(::quest_nd::NdOvBaseMode(part.base_mode)),
                        ::quest_nd::NdOvBaseModeName(::quest_nd::NdOvBaseMode(s.pending_st_mode)),
                        scan.unwritten, ::quest_nd::NdOvFailRealText(scan), scan.fail_eq_base,
                        scan.fail_other, scan.written_rgba));
    }

    // ---- dump ----
    if (part.images && s.pending_dump) {
      const auto directory = rex::filesystem::GetUserFolder() / "nd_validate";
      std::error_code error;
      std::filesystem::create_directories(directory, error);
      // R1b: the first dump of the session removes the dump files of earlier runs; only
      // <digits>_P0_* / _P1_*. R1c: every written dump does (35_P1_* / 38_P0_* copies in later
      // dump folders), so the folder pulled after a request holds that request's dump only (one
      // part per sample).
      {
        uint32_t removed = 0;
        std::vector<std::filesystem::path> old;
        for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end;
             it.increment(error)) {
          std::error_code type_error;
          if (it->is_regular_file(type_error) && NdOvIsDumpFile(it->path().filename().string()))
            old.push_back(it->path());
        }
        for (const auto& path : old) {
          std::error_code remove_error;
          removed += std::filesystem::remove(path, remove_error) ? 1u : 0u;
        }
        NdLog(fmt::format("nd-light ov-dump-clear dir={} removed={}/{} request={}", directory.string(),
                          removed, old.size(), s.dump_request));
      }
      const uint32_t w = r.extent.width, h = r.extent.height;
      const uint64_t px = uint64_t(w) * h;
      const auto stem = [&](const char* suffix) {
        return (directory / fmt::format("{}_{}_{}", s.pending_sample, part_name, suffix)).string();
      };
      const auto pfm = [&](const char* suffix, uint64_t region) {
        FILE* file = std::fopen(stem(suffix).c_str(), "wb");
        if (!file) return;
        std::fprintf(file, "PF\n%u %u\n-1.0\n", w, h);
        std::vector<float> row(size_t(w) * 3);
        const uint8_t* source = mapping + s.offset[region];
        for (uint32_t y = h; y-- > 0;) {  // PFM rows run bottom to top
          for (uint32_t x = 0; x < w; ++x) {
            uint16_t half[4];
            std::memcpy(half, source + (uint64_t(y) * w + x) * 8, 8);
            for (uint32_t c = 0; c < 3; ++c) row[size_t(x) * 3 + c] = ::quest_nd::ndF16ToF32(half[c]);
          }
          std::fwrite(row.data(), sizeof(float), row.size(), file);
        }
        std::fclose(file);
      };
      pfm("real.pfm", part.real_region);
      if (!base_clear) {
        pfm("base.pfm", part.base_region);
      } else if (FILE* file = std::fopen(stem("base.pfm").c_str(), "wb")) {
        // R1b D2: the clear base (RGB 0; alpha 1 is not in the PFM).
        std::fprintf(file, "PF\n%u %u\n-1.0\n", w, h);
        const std::vector<float> row(size_t(w) * 3, 0.0f);
        for (uint32_t y = 0; y < h; ++y) std::fwrite(row.data(), sizeof(float), row.size(), file);
        std::fclose(file);
      }
      pfm("native.pfm", kNdOvNative);
      const auto pgm = [&](const char* suffix, auto&& value) {
        FILE* file = std::fopen(stem(suffix).c_str(), "wb");
        if (!file) return;
        std::fprintf(file, "P5\n%u %u\n255\n", w, h);
        std::vector<uint8_t> row(w);
        for (uint32_t y = 0; y < h; ++y) {
          for (uint32_t x = 0; x < w; ++x) {
            uint32_t aux;
            std::memcpy(&aux, mapping + s.offset[kNdOvAux] + (uint64_t(y) * w + x) * 4, 4);
            row[x] = value(aux);
          }
          std::fwrite(row.data(), 1, row.size(), file);
        }
        std::fclose(file);
      };
      pgm("ulp.pgm", [](uint32_t aux) { return uint8_t(std::min<uint32_t>(255, 16 * (aux & 0xFFFFu))); });
      pgm("light.pgm", [which](uint32_t aux) {
        // R1b D18: P0 keeps the last toucher in bits 16-23 (0xFF none, NdOvAuxP0Last).
        const uint32_t last = which == 0 ? ::quest_nd::NdOvAuxP0Last(aux) : aux >> 16;
        const uint32_t none = which == 0 ? 0xFFu : 0xFFFFu;
        return uint8_t(last == none ? 0 : std::min<uint32_t>(255, last + 1));
      });
      if (which == 0) {
        // R1b D18: the ps0 / ps1 PCF per px (0 no PCF, else 40 + 50 * lit taps) and its
        // shadow edges (255), then the stage-15 shadow map those taps read.
        pgm("pcf.pgm", [](uint32_t aux) {
          if (!::quest_nd::NdOvAuxP0Pcf(aux)) return uint8_t(0);
          const uint32_t taps = ::quest_nd::NdOvAuxP0Taps(aux);
          const uint32_t lit = (taps & 1u) + ((taps >> 1) & 1u) + ((taps >> 2) & 1u) + ((taps >> 3) & 1u);
          return uint8_t(40 + 50 * lit);
        });
        pgm("shadow_edge.pgm", [](uint32_t aux) {
          return uint8_t(::quest_nd::NdOvAuxP0Edge(aux) ? 255 : 0);
        });
        pgm("env_edge.pgm", [](uint32_t aux) {  // R1c D19: stage-6 env edge
          return uint8_t(::quest_nd::NdOvAuxP0Env(aux) ? 255 : 0);
        });
        if (s.pending_shadow_bytes && s.shadow_buffer.mapping &&
            s.shadow_buffer.capacity >= s.pending_shadow_bytes) {
          if (!s.shadow_coherent) {
            VkMappedMemoryRange range{};
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = s.shadow_buffer.memory;
            range.offset = 0;
            range.size = VK_WHOLE_SIZE;
            dfn.vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
          }
          const VkFormat f = VkFormat(s.pending_shadow_format);
          const uint32_t sw = s.pending_shadow_w, sh = s.pending_shadow_h, tb = s.pending_shadow_texel;
          const uint8_t* source = s.shadow_buffer.mapping;
          const bool as_float = f == VK_FORMAT_R32_SFLOAT || f == VK_FORMAT_D32_SFLOAT ||
                                f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_R16_SFLOAT ||
                                f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_D16_UNORM_S8_UINT ||
                                f == VK_FORMAT_R16_UNORM || f == VK_FORMAT_X8_D24_UNORM_PACK32 ||
                                f == VK_FORMAT_D24_UNORM_S8_UINT;
          if (as_float) {
            if (FILE* file = std::fopen(stem("shadowmap.pfm").c_str(), "wb")) {
              std::fprintf(file, "Pf\n%u %u\n-1.0\n", sw, sh);
              std::vector<float> row(sw);
              for (uint32_t y = sh; y-- > 0;) {  // PFM rows run bottom to top
                for (uint32_t x = 0; x < sw; ++x) {
                  const uint8_t* t = source + (uint64_t(y) * sw + x) * tb;
                  float v = 0.0f;
                  if (tb == 4) {
                    uint32_t u;
                    std::memcpy(&u, t, 4);
                    v = (f == VK_FORMAT_X8_D24_UNORM_PACK32 || f == VK_FORMAT_D24_UNORM_S8_UINT)
                            ? float(double(u & 0xFFFFFFu) / 16777215.0)
                            : std::bit_cast<float>(u);
                  } else {
                    uint16_t u;
                    std::memcpy(&u, t, 2);
                    v = f == VK_FORMAT_R16_SFLOAT ? ::quest_nd::ndF16ToF32(u) : float(u) / 65535.0f;
                  }
                  row[x] = v;
                }
                std::fwrite(row.data(), sizeof(float), row.size(), file);
              }
              std::fclose(file);
            }
          } else if (FILE* file = std::fopen(stem("shadowmap.raw").c_str(), "wb")) {
            std::fwrite(source, 1, size_t(s.pending_shadow_bytes), file);  // top row first
            std::fclose(file);
          }
        }
      }
      // R1b G5 crit. 3: the exact primary-model max RGB ULP (16-bit PGM, big-endian; ulp.pgm
      // saturates at 15 ULP; an excluded px is 65535 with light.pgm 0), and the depth target's
      // depth in the window (PFM "Pf", rows bottom to top like the colour PFMs; UNORM
      // normalized) for the depth-discontinuity map (quest/tools/nd/r1_dump_view.py).
      if (FILE* file = std::fopen(stem("ulp16.pgm").c_str(), "wb")) {
        std::fprintf(file, "P5\n%u %u\n65535\n", w, h);
        std::vector<uint8_t> row(size_t(w) * 2);
        for (uint32_t y = 0; y < h; ++y) {
          for (uint32_t x = 0; x < w; ++x) {
            uint32_t aux;
            std::memcpy(&aux, mapping + s.offset[kNdOvAux] + (uint64_t(y) * w + x) * 4, 4);
            row[size_t(x) * 2] = uint8_t(aux >> 8);
            row[size_t(x) * 2 + 1] = uint8_t(aux);
          }
          std::fwrite(row.data(), 1, row.size(), file);
        }
        std::fclose(file);
      }
      const VkFormat depth_format = VkFormat(s.pending_depth_format);
      const uint32_t depth_texel = s.pending_depth_format ? NdOvDepthTexelBytes(depth_format) : 0u;
      if (depth_texel && s.bytes[kNdOvDepth] >= px * depth_texel) {
        if (FILE* file = std::fopen(stem("depth.pfm").c_str(), "wb")) {
          std::fprintf(file, "Pf\n%u %u\n-1.0\n", w, h);
          std::vector<float> row(w);
          const uint8_t* source = mapping + s.offset[kNdOvDepth];
          for (uint32_t y = h; y-- > 0;) {
            for (uint32_t x = 0; x < w; ++x)
              row[x] = NdOvDepthValue(depth_format, source + (uint64_t(y) * w + x) * depth_texel);
            std::fwrite(row.data(), sizeof(float), row.size(), file);
          }
          std::fclose(file);
        }
      }
      // P0 (D2 / D3): the ST byte each pixel's stencil test read, and where the real HDR
      // differs from the base (what the real globals wrote).
      if (have_st) {
        const auto bytes_pgm = [&](const char* suffix, auto&& value) {
          FILE* file = std::fopen(stem(suffix).c_str(), "wb");
          if (!file) return;
          std::fprintf(file, "P5\n%u %u\n255\n", w, h);
          std::vector<uint8_t> row(w);
          for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) row[x] = value(uint64_t(y) * w + x);
            std::fwrite(row.data(), 1, row.size(), file);
          }
          std::fclose(file);
        };
        const uint8_t* st_bytes = mapping + s.offset[kNdOvSt];
        const uint8_t* base_px = base_clear ? nullptr : mapping + s.offset[part.base_region];
        const uint8_t* real_px = mapping + s.offset[part.real_region];
        uint8_t clear_px[8];
        std::memcpy(clear_px, ::quest_nd::kNdOvClearPixel, 8);
        bytes_pgm("stencil.pgm", [&](uint64_t i) { return st_bytes[i]; });
        bytes_pgm("written.pgm", [&](uint64_t i) {  // R1b D2: RGB, as ov-stencil sun_written
          const uint8_t* b = base_px ? base_px + i * 8 : clear_px;
          return uint8_t(::quest_nd::NdOvRgbEqual16(b, real_px + i * 8) ? 0 : 255);
        });
      }
      if (FILE* file = std::fopen(stem("meta.txt").c_str(), "wb")) {
        std::fprintf(file, "sample %u part %s type %s rect %d,%d %ux%u px %llu primary %u depth_format %u\n",
                     s.pending_sample, part_name, step ? "step" : "chain", r.offset.x, r.offset.y,
                     w, h, static_cast<unsigned long long>(px), primary, s.pending_depth_format);
        std::fprintf(file, "# order family vs rec occ seq cmd flags gpu_flags blend stencil tex[16] "
                           "ray0 ray_x ray_y ndc_map uv_map aux echo\n");
        for (uint32_t i = part.first; i < part.first + part.count && i < s.lights.size(); ++i) {
          const NdOvState::LightLog& light = s.lights[i];
          std::string tex;
          for (uint32_t t = 0; t < 16; ++t) tex += fmt::format("{}{:02X}", t ? "," : "", light.tex[t]);
          std::string floats;
          for (float v : light.ray) floats += fmt::format(" {:.9g}", v);
          for (float v : light.uv_map) floats += fmt::format(" {:.9g}", v);
          for (float v : light.aux) floats += fmt::format(" {:.9g}", v);
          const float* gpu_echo = st.echo + light.order * 8;
          std::string echo;
          for (uint32_t e = 0; e < 8; ++e) echo += fmt::format(" {:.9g}/{:.9g}", gpu_echo[e], light.echo[e]);
          std::fprintf(file, "%u %s %s %08X %llu %u %u %08X %08X %08X %08X %s%s |%s\n", light.order,
                       ::quest_nd::NdFamilyName(uint8_t(light.family)),
                       ::quest_nd::NdVsKindName(uint8_t(light.vs_kind)), light.record_address,
                       static_cast<unsigned long long>(light.occurrence_id), light.seq,
                       light.command_index, light.flags, light.gpu_flags, light.blend, light.stencil,
                       tex.c_str(), floats.c_str(), echo.c_str());
        }
        std::fprintf(file, "request %u gt2 %llu forced %d bracket_ray %s env_margin %u\n",  // R1c
                     s.dump_request, static_cast<unsigned long long>(::quest_nd::NdOvGt2Px(st, primary)),
                     int(dump_forced), ::quest_nd::NdOvBracketRayModeName(part.bracket_ray),
                     part.env_margin);
        if (which == 0)  // R1b D2 / D18
          std::fprintf(file, "base %s st_base %s shadow_margin %u shadowmap %ux%u format %u texel %u "
                             "mip %u global %u note %s\n",
                       ::quest_nd::NdOvBaseModeName(::quest_nd::NdOvBaseMode(part.base_mode)),
                       ::quest_nd::NdOvBaseModeName(::quest_nd::NdOvBaseMode(s.pending_st_mode)),
                       part.shadow_margin, s.pending_shadow_w * (s.pending_shadow_bytes != 0),
                       s.pending_shadow_h * (s.pending_shadow_bytes != 0), s.pending_shadow_format,
                       s.pending_shadow_texel, s.pending_shadow_mip, s.pending_shadow_order,
                       s.pending_shadow_note.empty() ? "-" : s.pending_shadow_note.c_str());
        std::fprintf(file, "# image index view sampler layout format guest_handle\n");
        for (size_t i = 0; i < s.images.size(); ++i)
          std::fprintf(file, "%zu %016llX %016llX %u %u %08X\n", i,
                       static_cast<unsigned long long>(s.images[i].view),
                       static_cast<unsigned long long>(s.images[i].sampler), s.images[i].layout,
                       s.images[i].format, s.images[i].guest_handle);
        std::fclose(file);
      }
      NdLog(fmt::format("nd-light ov-dump n={} -> {}/{}_* gt2={} forced={} request={}", s.pending_sample,
                        directory.string(), s.pending_sample, ::quest_nd::NdOvGt2Px(st, primary),
                        int(dump_forced), s.dump_request));
    }
  }
  summary(false);
}
