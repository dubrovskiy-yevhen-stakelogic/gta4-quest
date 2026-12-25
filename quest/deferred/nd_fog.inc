// The first HDR resolve S2 (813 -> 823, x2 + sanitize, "c823:DS resolve-convert 813->823 exp=1", ~0.37 ms/eye) is
// folded into the fog S3 (rage_postfx_e2, one draw reading 822 and 823), outside GMEM. Part of quest/deferred,
// included by graphics_system.cpp after nd_gmem_plan.inc (member definitions of Gta4NativeGraphicsSystem inside
// rex::graphics::gta4_native). The pure part (gate, readers census, SPIR-V fold, comparison, verdicts) is
// nd_fog_logic.h (host test tests/nd_fog_tests.cpp). Reused: nd_gmem_probe.inc (NdGmBuildCmds, roles),
// nd_dual_record.inc (nd_dr:: scratch images, Seed, ConsumeTexel, NdDrSuspendHooks), nd_la.inc (NdLaBarrier,
// NdLaAlign), the renderer's A2 resolve swap (PlanResolveSwap / ExecuteResolveSwap) and its resolve conversion
// pipeline.
//
// HOW (gta4_quest_nd_fog 1):
//   * S2 is planned as an image SWAP (PlanResolveSwap, with its exponent and dead-surface rules relaxed
//     for this one command: the fog overwrites all of 813's colour without blending, nothing touches
//     813 / its EDRAM or 823 in between - NdFogDecide): texture 823 takes 813's image A (raw HDR),
//     surface 813 takes 823's previous image C. No conversion pass is recorded (the fast swap branch
//     of RecordResolve: a barrier and the renderer's own bookkeeping - CommitResolve, aspect content,
//     claims - exactly as for any A2 swap).
//   * The fog's 823 stage samples A with a POINT sampler (its fetch constant's min / mag filter set
//     to point before the walk; X-FOG2 proves POINT == LINEAR for the fog's output) and its pixel
//     module is the fold variant (nd_fog_logic.h NdFogFoldConvert: Exp2(1) * tap, IsNan, FClamp
//     +-65504, Select - the resolve shader's ops in its order) through key.nd_light_variant =
//     kNdFogVariant. The fog writes C (the surface's image now); H3 / bloom / T1 / composite follow
//     the surface object, so they read the fog's output with no further renaming; T1 rewrites 823
//     (now A) whole before the composite reads it (gate kT1).
//   * Fallbacks (exact): S2 not planned as a swap or taken the slow way (content elsewhere: the
//     conversion then runs into the swapped-in image) -> stock fog module (with POINT, = linear by
//     X-FOG2); the swap fast but no fold possible this frame (variant not ready, the stage changed,
//     the effective sampler not point) -> the conversion is run into A in place (scratch + copy,
//     NdFogConvertInPlace with S2's own constants) before the stock fog.
//   * The variant pipeline is built one frame ahead (warm frame: nd_fog_warm_, stock draw) and the
//     fold module is proven at plan time (NdFogPatchable) before a frame goes live.
//
// F1 (F-LIN; gta4_quest_nd_fog bit 4, used as value 5):
//   * the live fetch edit keeps the fog's own min / mag filter on the 823 stage (only the anisotropy is
//     forced off); NdFogPlanCommit's gate becomes filter_ok (nd_fog_logic.h NdFogFilterOk: point or linear, no
//     anisotropy in TODAY's sampler - the stock fetch's key, the edited one has it off always -, one mip on 823);
//     the border gate stays (a doubled border colour inside a LINEAR footprint is a real error). Fallbacks
//     unchanged: the stock fetch is never edited for the filter, so the stock fog after an in-place conversion is
//     today's path exactly.
//   * the eye window is not a gate: at window-edge pixels a LINEAR footprint can reach texels outside the
//     window, which raw A leaves undefined (NdFogConvertInPlace); a NaN / Inf there poisons the fold's
//     result (sanitize after the filter) where today's conversion sanitized it first. Not silent: the TOL
//     window includes the edge, so it shows as specials_diff / ge2 with bbox2 on the window edge (whole eye,
//     eye_window_refresh 1, cannot have it).
//   * not bit-exact by construction: judged by the nd-tol oracle (nd_tol_stats.h, layer L1): every O-FOG
//     sample also logs a TOL line (below); gta4_quest_nd_fog_oracle_neg 1 / 2 are its negative controls.
//   * safety trip: on every live frame with bit 4 the fog's scope is bracketed by two BOTTOM_OF_PIPE
//     timestamps outside any render pass (NdFogBefore T0 - the caller ends a scope first, which the gate's
//     kBetween / the S2 resolve make free; T1 at the end of the fog's scope, end_rendering ->
//     NdFogTripEnd), recorded once (left eye recording: with the tape's default deferral the right eye is
//     recorded in order inside, so the interval is L + R; with debug.gta4.stereo_async 1 and no deferral the
//     right eye runs from a secondary at RightFlush and T1 can land before it - the interval is then L only
//     and the limit effectively ~2x: tol_run.sh refuses stereo_async 1) into a 2-slot query pool; read at
//     NdFogOnSlotCompleted. Over kNdFogTripNs
//     (4 ms; the fog is ~0.83 ms for both eyes) -> "nd-fog TRIPPED", gta4_quest_nd_fog treated as 0 for
//     the rest of the session. Bit 4 is refused (dry) when the device has no timestamps.
//
// F1-edge (gta4_quest_nd_fog bit 8, used as value 13):
//   * the cause: with the eye window on, A outside the window is not written this frame (every eye scope's render
//     area is the window, stereo_tape.cpp WBeginRendering - S2's conversion included), and at the window's edge
//     texel the fog's LINEAR footprint reaches the texel next to it (the right eye's x = 213 at 1440 x 1488: its
//     window starts at 214, the left eye's at the image border). The fold reads raw A there; O-FOG's cross B reads
//     conv's scratch there (NdFogConvertInPlace: conv's render area is the window too) - two different undefined
//     values, TOL_FAIL with bbox2 = 214,y,215,y.
//   * the fix: kNdFogVariantEdge = the fold + FClamp of the 823 tap's coordinate to the eye's window (half a texel +
//     2^-12 inside; nd_fog_logic.h NdFogFoldConvert edge / NdFogEdgeBounds), the window pushed per eye at push byte
//     48 (NdFogPushEdge; the right eye's through quest_stereo::NdTapeRightPush). Whole-eye frames / image borders:
//     open bounds (identity). Every tap inside the window's edge texels is value 5's bit for bit.
//   * O-FOG on an edge frame: identity = kNdFogVariantEdge again; cross = kNdFogVariantEdgeRef (the clamp, exponent
//     0) on converted A - the old path with the same in-window footprint; no-convert = the stock fog (control).
//   * not proven (a module the clamp refuses): value 5's fold, edge: refused= counts it. The same when the 0x91
//     pipeline fails on its warm frame (the store marks the clamp refused: no warm repeated every frame with a
//     synchronous compile), off Android (the draw layouts' push range is 48 bytes there), and per frame (filter_ok
//     off, the frame takes today's in-place path, edge: lod=) when the tap's min != mag filter (the clamped
//     coordinate's smaller derivatives could switch the quad's filter).
//   * O-FOG alt 3 interior: B = the fold WITHOUT the clamp (0x90) on the same raw A, compared inside the window
//     narrowed by kNdFogInteriorInset on the clamped sides (nd_fog_logic.h NdFogInteriorRect): must be EXACT -
//     identity / cross apply the same clamp on both sides and cannot see a wrong window, a lost push or a misplaced
//     push member; this arm does. The band itself: no new fp16 specials (NdFogStripCompare).
//     On the warm frame of 0x91 with the oracle on, 0x92 and 0x90 are built too (no synchronous compile inside
//     a sample's scope later).
//
// PROBES (gta4_quest_nd_gmem_probe, read here; kNdGmKnown keeps them out of nd_gmem_probe.inc):
//   0x200 X-FOG2: every gta4_quest_nd_fog_xfog2_period-th frame (today's path) the fog is drawn a
//         second time into a twin seeded from 813's pre-fog content, with B = the 823 tap's POINT
//         sampler (alt 0; a second working-set assignment of the fog in the walk) or its own linear one
//         (alt 1 identity control), both eyes, compared byte for byte (RGBA16F).
//   0x400 readers: per frame the readers of 813 / 823 around the fog (nd_fog_logic.h NdFogReaders).
//
// O-FOG (gta4_quest_nd_fog_oracle N, alt gta4_quest_nd_fog_oracle_alt): on every N-th live fold frame
// the fog is drawn a second time (V, the command after it) into a twin of 813: alt 0 cross (A
// converted in place by the resolve shader with S2's constants, stock module; the twin seeded with A:
// the old 813 before the fog), 1 identity (the fold again; twin seeded with C), 2 no-convert (stock
// module on raw A: must differ). Both eyes read back (right eye: quest_stereo::RightEye), compared on
// the CPU after the slot fence inside the eye window (whole eye on whole-eye frames).
//
// HOOKS (graphics_system.cpp; each one pointer / word test while everything is 0):
//   RegisterShader: NdFogRegisterShader (SPIR-V of the rage_postfx_e2 candidates);
//   PrepareFrameTextures: NdFogPlanPrepare before the walk, NdFogWalkKey after the fog's paged
//     working-set assignment, NdFogPlanCommit after the walk; PlanResolveSwap: nd_fog_s2_ relaxes the
//     exponent / dead-surface rules; RecordResolve fast swap: NdFogSwapped;
//   GetOrCreateDrawPipeline: nd_fog_cmd_ / nd_fog_warm_ -> NdFogPipeline; GetOrCreatePipeline module
//     block: kNdFogVariant -> NdFogModule;
//   RecordNativeFrame: NdFogFrameStart; the fog draw (NdFogAtDraw, before O-G; the caller ends the
//     scope -> NdFogBefore); V at the first command after it (nd_fog_v_ -> NdFogV); NdFogEndFrame;
//   NdOnSlotCompleted: NdFogOnSlotCompleted; teardown: NdFogRelease.
//
// Logcat GTA4ND every 150 planned frames while any switch is on:
//   nd-fog/frame: n= bits= probe= live= dry= refused=[why:n] swapped= slow= fold= inplace= warm=
//     not_point= stage_changed= pipe_failed= unplanned= backend= module= no_key= surface_mismatch=
//     border= variant_ready= module_note=<hash@stage[sources]>
//   nd-fog/readers: frames= safe= hdr_between= g823_between= write823_between= r823_after_fog=
//     writes823_after= r823_after_t1= hdr_attach_after= hdr_alias_after= hdr_resolves_after=
//     hdr_samples_after= no_t1=
//   nd-fog-oracle n= f= kind=xfog2|ofog alt= eye=L|R vrs= fov= win= px= win_px= win_diff= full_diff=
//     first=x,y bbox= verdict=      nd-fog-oracle-skip f= reason=
//   (O-FOG samples, nd-tol L1) nd-tol-oracle layer=L1 item=fog alt= neg= role= bits= n= f= eye= vrs= fov= win=
//     <nd_tol_stats.h NdTolFields> why= diag= verdict=TOL_PASS|TOL_FAIL|EXACT|CONTROL_OK|
//     CONTROL_FAILED|INVALID|INCONCLUSIVE (why: the failing verdict gates max,ge2,cc2,share; diag: the flags
//     tol_report.py judges over the samples / by day - mu,ulp,specials)
//   (bit 4 on) the frame line ends with: f1: aniso= multi_mip= timed= trip_lost=
//     gpu_mean_us= gpu_max_us= tripped=      nd-fog TRIPPED: ...
//   nd-fog module hash= index= status= why= samples= loads= words= [variant= member=]
//   (bit 8 on) the frame line ends with: edge: on= frames= win= open= refused= untaped= size= ref_miss= lod=
//     (frames: fold frames drawn with the clamp variant - must equal fold=; on: the last planned frame's state)
//   (alt 3 interior) the nd-fog-oracle line ends with: clamp= interior=x0,y0,x1,y1 strip_px= strip_diff=
//     strip_new_specials= strip_bbox=
//     nd-fog edge fold hash= stage= proven= sources=[i:status/m<member>[n]]

#include "deferred/nd_fog_logic.h"

REXCVAR_DEFINE_UINT32(gta4_quest_nd_fog, 13,  // default 13 (F1 + bit 8 window-edge clamp) (5 fails the right-eye edge, 13 passes)
                      "GTA IV/Graphics/Native Renderer",
                      "R9-N (quest/deferred/nd_fog.inc): 1 = the "
                      "first HDR resolve 813 -> 823 becomes an image swap and the fog applies its x2 + "
                      "sanitize itself (POINT tap, fold variant of the fog module); 2 = the gate and "
                      "counters only; 4 (with 1: value 5) = F1, the fold keeps the fog's LINEAR tap "
                      "(tolerance oracle nd-tol, per-frame GPU time trip). "
                      "8 (with 5: value 13) = F1-edge, the tap's coordinate clamped inside the eye window "
                      "(no read of A's undefined texels outside it; the O-FOG cross arm then uses the clamped "
                      "reference). Enable only after X-FOG2 (gta4_quest_nd_gmem_probe 0x200) passed. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_fog_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "R9-N O-FOG: every N-th live fold frame the fog is drawn again into a twin "
                      "(gta4_quest_nd_fog_oracle_alt) and compared byte for byte, both eyes. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_fog_oracle_alt, 0, "GTA IV/Graphics/Native Renderer",
                      "R9-N O-FOG / X-FOG2 alternative B: O-FOG 0 cross (today's path: resolve "
                      "shader + stock fog), 1 identity (the fold again), 2 no-convert (negative "
                      "control), 3 interior (F1-edge: the fold without the window clamp, compared off the "
                      "clamped edge band: EXACT); X-FOG2 0 POINT tap, 1 identity (the fog's own sampler)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_fog_oracle_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "nd-tol: negative control of the O-FOG TOL "
                      "lines: 1 = the reference is read one texel to the right (must fail), 2 = +2 codes "
                      "of G in a 32x32 block (ge2 = cc2 = 1024 exactly). 0 = off")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_fog_xfog2_period, 30, "GTA IV/Graphics/Native Renderer",
                      "R9-N X-FOG2 (gta4_quest_nd_gmem_probe 0x200): one sample every N frames")
    .range(1, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// key.nd_light_variant of the fold (nd_la.inc uses 1..7, R4 0x80): dispatched before R4's range.
constexpr uint8_t kNdFogVariant = 0x90u;
// F1-edge (gta4_quest_nd_fog bit 8): the fold with the window clamp (live), and the clamp alone with exponent
// 0 (x1; the sanitize is a no-op on converted A) - B of the O-FOG cross arm on an edge frame, so the
// reference reads the same in-window footprint (today's stock fog would read the scratch's undefined texels
// outside the window there: an oracle artefact, not a property of either path).
constexpr uint8_t kNdFogVariantEdge = 0x91u;
constexpr uint8_t kNdFogVariantEdgeRef = 0x92u;
constexpr bool NdFogIsVariant(uint8_t v) { return v >= kNdFogVariant && v <= kNdFogVariantEdgeRef; }
constexpr uint32_t NdFogVariantIndex(uint8_t v) { return uint32_t(v - kNdFogVariant); }
constexpr uint32_t kNdFogLogFrames = 150;
constexpr uint32_t kNdFogConsume = 4096;  // bytes reserved at the readback buffer's end (dead-skip texels)
// F1 safety trip: the fog's scope (both eyes) over this in one frame turns gta4_quest_nd_fog off for the
// session (today ~0.83 ms; D3 at 2.6 s/frame once rebooted the Quest 3).
constexpr uint64_t kNdFogTripNs = 12000000;  // 4 ms tripped on a 4.29 ms contention spike (mean 1.1 ms): the trip is a hang guard

struct NdFogShaderStore {
  std::mutex mutex;
  struct Entry {
    uint64_t hash = 0;
    std::array<std::vector<uint32_t>, 4> spirv;
    int32_t stage = -1;                 // the stage the modules fold (NdFogPatchable)
    bool proven = false;                // every source folded at `stage`
    uint8_t edge = 0;                   // F1-edge at `stage`: 0 not tried, 1 every source both ways, 2 refused
    std::array<VkShaderModule, 8> modules{};
    std::array<uint8_t, 8> tried{};
    // The modules of kNdFogVariantEdge / kNdFogVariantEdgeRef (index as `modules`).
    std::array<std::array<VkShaderModule, 8>, 2> edge_modules{};
    std::array<std::array<uint8_t, 8>, 2> edge_tried{};
    // Modules of an earlier stage: a pipeline compile queued with one of them may still be pending,
    // so they live until NdFogRelease.
    std::vector<VkShaderModule> retired;
  };
  std::unordered_map<const void*, Entry> entries;
};
NdFogShaderStore& NdFogStore() {
  static NdFogShaderStore store;
  return store;
}
// the clamp variant's pipeline failed on its warm frame - the clamp is refused for this module at `stage`
// (NdFogPatchable then reports edge_ok false: value 5's fold, edge: refused=) until a new stage re-proves.
void NdFogEdgeRefuse(const void* shader, uint32_t stage) {
  NdFogShaderStore& store = NdFogStore();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.stage != int32_t(stage) || it->second.edge == 2) return;
  it->second.edge = 2;
  NdLog(fmt::format("nd-fog: edge pipeline failed on its warm frame (hash={:016X} stage={}): the window clamp is "
                    "refused, value 5's fold",
                    it->second.hash, stage));
}
}  // namespace

// ---------------------------------------------------------------- state --
struct Gta4NativeGraphicsSystem::NdFogState {
  // ---- plan (render worker, PrepareFrameTextures) ----
  uint32_t bits = 0, probe = 0, plan_frame = UINT32_MAX;
  enum class Mode : uint8_t { kOff, kDry, kWarm, kLive, kXfog2 } mode = Mode::kOff;
  std::vector<NdGmCmd> cmds;
  NdFogDecision decision;
  // B (nd_cmd_lite.inc): a plan over the records (lite_frame = its frame) keeps what the self-check compares
  // against the old builders: the roles it decided on (FindRoles over the records, or B4-W's), T1 and the
  // resolve facts NdFogDecide took.
  uint32_t lite_frame = UINT32_MAX;
  bool lite_roles_w = false;
  NdGmRoles lite_roles{};
  size_t lite_t1 = kNdGmNone;
  NdFogResolveFacts lite_s2f{}, lite_t1f{};
  NativeCommand* fog = nullptr;
  const NativeCommand* s2 = nullptr;
  const NativeShader* fog_shader = nullptr;
  uint64_t g823 = 0;
  uint32_t stage = 0;
  NativeResolveConversionConstants s2_constants{};
  bool variant_ready = false, variant_failed = false;
  const NativeShader* ready_shader = nullptr;  // the variant pipeline was built for (shader, stage)
  uint32_t ready_stage = UINT32_MAX;
  // F1-edge (bit 8): this frame's live variant (kNdFogVariant, or kNdFogVariantEdge when the clamp was proven), the
  // one the ready pipeline was built for, the one NdFogPipeline builds now (B of an edge cross sample:
  // kNdFogVariantEdgeRef), and the command buffer of the fog's draw (the window push).
  bool edge = false;
  uint8_t live_variant = kNdFogVariant, ready_variant = kNdFogVariant, draw_variant = kNdFogVariant;
  const NativeShader* extras_shader = nullptr;  // (the oracle's B variants built for (shader, stage))
  uint32_t extras_stage = UINT32_MAX;
  VkCommandBuffer draw_cb = VK_NULL_HANDLE;
  uint64_t xfog2_counter = 0, eligible = 0;
  uint32_t neg = 0;  // gta4_quest_nd_fog_oracle_neg of the sample (nd-tol)
  // The fog's plan-time edits (fetch filter, binding-cache keys) for a restart of the same frame's
  // plan (cached-backend fallback re-runs PrepareFrameTextures).
  NativeCommand* edited = nullptr;
  uint32_t edited_frame = UINT32_MAX, edited_stage = 0;
  xenos::xe_gpu_texture_fetch_t edited_fetch{};
  uint64_t edited_signature = 0;
  QuestLeanId edited_texset = 0;
  // X-FOG2: the second assignment of the fog (POINT sampler on the 823 stage).
  xenos::xe_gpu_texture_fetch_t point_fetch{};
  bool alt_ok = false;
  uint32_t alt_page = 0;
  std::array<uint32_t, kTextureStageCount> alt_tex{}, alt_smp{};
  // ---- record ----
  bool frame_planned = false;   // this frame was planned (latched at NdFogFrameStart)
  bool swap_planned = false;    // S2 got a planned swap in the walk
  bool filter_ok = false;       // the fog's effective sampler at `stage` suits the fold (NdFogFilterOk)
  // ---- F1 safety trip (timestamps of the fog's scope, one pair per frame slot) ----
  uint8_t trip_init = 0;        // 0 untried, 1 ready, 2 no timestamps (bit 4 refused)
  bool tripped = false;         // over kNdFogTripNs once: gta4_quest_nd_fog is 0 for the session
  bool timed = false;           // this frame's fog scope is timed (NdFogAtDraw -> NdFogBefore)
  VkQueryPool trip_pool = VK_NULL_HANDLE;
  double trip_tick_ns = 0.0;
  uint64_t trip_mask = 0;
  std::array<uint8_t, 2> trip_ready{};  // the slot's pair was written (T0 and T1)
  uint32_t trip_slot = 0;
  bool swapped = false;         // S2 took the fast swap
  const NativeSurfaceImage* swapped_surface = nullptr;  // the surface object S2 swapped
  bool sample = false;          // O-FOG / X-FOG2 sample this frame
  uint32_t alt = 0;
  // ---- sample ----
  enum class Phase : uint8_t { kIdle, kConvert, kSeeded, kDone } phase = Phase::kIdle;
  bool sample_xfog2 = false;
  nd_dr::Image twin, conv;      // B's target; the in-place conversion's scratch
  NativeSurfaceImage* target_surface = nullptr;
  NativeTextureImage* t823 = nullptr;
  NativeRenderingTarget target{};
  const NativeCommand* sample_cmd = nullptr;
  NativeUploadBuffer readback{};
  NativeUploadBuffer consume{};  // 1-texel readbacks of the scratch images before their writes
  bool readback_coherent = true;
  VkDeviceSize part = 0;
  bool pending = false;
  uint32_t pending_slot = 0, pending_frame = 0, width = 0, height = 0;
  // The pending sample's labels, latched when it is seeded (alt / neg / bits are re-latched by every later
  // planned frame and xfog2 at every fog draw: a cvar change while a sample is in flight must not relabel it).
  uint32_t pending_alt = 0, pending_neg = 0, pending_bits = 0;
  bool pending_xfog2 = false;
  bool pending_edge = false;  // (F1-edge: the sample's frame drew the clamp variant)
  // gta4_quest_vrs_post bit 2, quest/deferred/nd_vrs_post.inc: this frame's fog scope took the post rate map
  // (NdFogNotePostFov at its begin; reset by NdFogFrameStart) and the sample's copy of it: the O-FOG comparisons then
  // keep the 1x1 disc and report the coarse rest separately (nd_fog_logic.h NdFogPostDisc).
  NdFogPostDisc post{}, pending_post{};
  uint64_t latch_count = 0, pending_latch = 0, samples = 0;
  VkRect2D eye_rect[2]{};
  bool windowed = false, foveated = false;
  uint32_t vrs = 0, eyes = 0;
  // ---- log window ----
  struct Window {
    uint32_t frames = 0, live = 0, dry = 0, warm = 0, xfog2 = 0;
    std::array<uint32_t, size_t(NdFogWhy::kCount)> why{};
    uint32_t unplanned = 0, swapped = 0, slow = 0, fold = 0, inplace = 0, not_point = 0,
             stage_changed = 0, pipe_failed = 0, backend = 0, module = 0, no_key = 0,
             surface_mismatch = 0, border = 0;
    uint32_t aniso = 0, multi_mip = 0, timed = 0, trip_lost = 0;
    uint64_t gpu_sum_ns = 0, gpu_max_ns = 0;
    // Window pushes (per eye bounds / open: whole-eye or untaped scope), the clamp refused (module), the right
    // eye's push not taped (both eyes open then), A's size not the target's (open), ref pipeline misses.
    uint32_t edge_win = 0, edge_open = 0, edge_refused = 0, edge_untaped = 0, edge_size = 0, edge_ref_miss = 0;
    // (fold frames drawn with the clamp variant; frames refused for min != mag filter)
    uint32_t edge_frames = 0, edge_lod = 0;
    // readers (sums)
    uint32_t r_frames = 0, r_safe = 0, r_no_t1 = 0;
    uint64_t hdr_between = 0, g823_between = 0, write823_between = 0, r823_after_fog = 0,
             writes823_after = 0, r823_after_t1 = 0, hdr_attach_after = 0, hdr_alias_after = 0,
             hdr_resolves_after = 0, hdr_samples_after = 0;
  } win;
  std::string module_note = "-";
  // ---- nd-tol: the L1 statistics of a sample run on this thread (NdFogOnSlotCompleted) ----
  std::thread tol_thread;
  std::atomic<bool> tol_busy{false};
  ~NdFogState() {
    if (tol_thread.joinable()) tol_thread.join();
  }
};

// ---------------------------------------------------------------- shaders --
// RegisterShader (any thread): the four final module sources of the rage_postfx_e2 candidates.
void Gta4NativeGraphicsSystem::NdFogRegisterShader(const NativeShader* shader, uint64_t hash,
                                                   const std::vector<uint32_t>& stock_early,
                                                   const std::vector<uint32_t>& stock_late,
                                                   const std::vector<uint32_t>& override_early,
                                                   const std::vector<uint32_t>& override_late) {
  if (!shader || !NdFogCandidatePs(hash)) return;
  NdFogShaderStore& store = NdFogStore();
  std::lock_guard lock(store.mutex);
  NdFogShaderStore::Entry& e = store.entries[shader];
  if (e.hash == hash && !e.spirv[0].empty()) return;
  e = {};
  e.hash = hash;
  e.spirv = {stock_early, stock_late, override_early, override_late};
}

// Plan time: does the fold hold for every source of `shader` at `stage` (exponent 1)? Cached; a new
// stage re-proves and drops the modules made for the old one (pipelines made from them stay valid).
// F1-edge: `want_edge` also proves the clamp variants (fold + clamp, exponent 1; clamp, exponent 0) of every
// source once per stage; *edge_ok = they all patched.
bool Gta4NativeGraphicsSystem::NdFogPatchable(const NativeShader* shader, uint32_t stage, bool want_edge,
                                              bool* edge_ok) {
  if (edge_ok) *edge_ok = false;
  if (!shader) return false;
  NdFogShaderStore& store = NdFogStore();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.hash != shader->hash || it->second.spirv[0].empty()) {
    if (nd_fog_) nd_fog_->module_note = fmt::format("no-spirv:{:016X}", shader->hash);
    return false;
  }
  NdFogShaderStore::Entry& e = it->second;
  const auto prove_edge = [&] {
    if (!want_edge || !e.proven || e.edge) return;
    e.edge = 1;
    std::string note;
    const NdFogFoldEdge clamp;
    for (uint32_t i = 0; i < 4; ++i) {
      if (e.spirv[i].empty()) continue;
      for (const int32_t exponent : {1, 0}) {
        std::vector<uint32_t> words = e.spirv[i];
        NdFogFoldInfo info;
        const NdFogFoldStatus status = NdFogFoldConvert(words, stage, exponent, &info, &clamp);
        if (status != NdFogFoldStatus::kPatched) e.edge = 2;
        if (exponent == 1)
          note += fmt::format("{}{}:{}{}{}/m{}{}", note.empty() ? "" : ",", i, NdFogFoldStatusName(status),
                              *info.why ? ":" : "", info.why, info.edge_member, info.edge_new_block ? "n" : "");
      }
    }
    if (nd_fog_) nd_fog_->module_note += fmt::format("|edge:{}", e.edge == 1 ? "ok" : "refused");
    // (kNdFogVariantEdge modules exist from now on - stored 0x91 recipes waiting for one get their next replay
    // scan; once per stage and shader.)
    if (e.edge == 1 && native_pipeline_compiler_)
      native_pipeline_compiler_->shader_generation.fetch_add(1, std::memory_order_relaxed);
    NdLog(fmt::format("nd-fog edge fold hash={:016X} stage={} proven={} sources=[{}]", e.hash, stage,
                      e.edge == 1 ? 1 : 0, note));
  };
  if (e.stage == int32_t(stage)) {
    prove_edge();
    if (edge_ok) *edge_ok = e.proven && e.edge == 1;
    return e.proven;
  }
  for (VkShaderModule& module : e.modules) {
    if (module) e.retired.push_back(module);
    module = VK_NULL_HANDLE;
  }
  for (auto& set : e.edge_modules)
    for (VkShaderModule& module : set) {
      if (module) e.retired.push_back(module);
      module = VK_NULL_HANDLE;
    }
  e.edge_tried = {};
  e.edge = 0;
  e.tried = {};
  e.stage = int32_t(stage);
  e.proven = true;
  std::string note;
  for (uint32_t i = 0; i < 4; ++i) {
    if (e.spirv[i].empty()) continue;
    std::vector<uint32_t> words = e.spirv[i];
    NdFogFoldInfo info;
    const NdFogFoldStatus status = NdFogFoldConvert(words, stage, 1, &info);
    note += fmt::format("{}{}:{}{}{}/{}", note.empty() ? "" : ",", i, NdFogFoldStatusName(status),
                        *info.why ? ":" : "", info.why, info.samples);
    if (status != NdFogFoldStatus::kPatched) e.proven = false;
  }
  if (nd_fog_) nd_fog_->module_note = fmt::format("{:016X}@s{}[{}]", e.hash, stage, note);
  NdLog(fmt::format("nd-fog fold hash={:016X} stage={} proven={} sources=[{}]", e.hash, stage,
                    e.proven ? 1 : 0, note));
  // (a new proven stage = fold modules can be built now - stored 0x90 / 0x91 recipes waiting for one get their next
  // replay scan (ReplayNativePipelineRecipes rescans on a new generation only).)
  if (e.proven && native_pipeline_compiler_)
    native_pipeline_compiler_->shader_generation.fetch_add(1, std::memory_order_relaxed);
  prove_edge();  // (F1-edge: only with want_edge)
  if (edge_ok) *edge_ok = e.proven && e.edge == 1;
  return e.proven;
}

// GetOrCreatePipeline (NdFogIsVariant(key.nd_light_variant)): the fold module of the module index
// ((early_fragment_tests ? 4: 0) + pixel_module_variant), built as the registration built that module
// (AddSpirvEarlyFragmentTests for index >= 4 when it applies), then folded. F1-edge: kNdFogVariantEdge
// = the fold with the window clamp, kNdFogVariantEdgeRef = the clamp with exponent 0 (both only once
// NdFogPatchable proved them at this stage).
VkShaderModule Gta4NativeGraphicsSystem::NdFogModule(const NativeShader* shader, uint8_t variant,
                                                     uint32_t index) {
  if (!shader || !NdFogIsVariant(variant) || index >= 8) return VK_NULL_HANDLE;
  NdFogShaderStore& store = NdFogStore();
  std::lock_guard lock(store.mutex);
  const auto it = store.entries.find(shader);
  if (it == store.entries.end() || it->second.hash != shader->hash || it->second.stage < 0 ||
      !it->second.proven)
    return VK_NULL_HANDLE;
  NdFogShaderStore::Entry& e = it->second;
  const uint32_t vi = NdFogVariantIndex(variant);
  if (vi && e.edge != 1) return VK_NULL_HANDLE;
  VkShaderModule& slot = vi ? e.edge_modules[vi - 1][index] : e.modules[index];
  uint8_t& tried = vi ? e.edge_tried[vi - 1][index] : e.tried[index];
  if (tried) return slot;
  tried = 1;
  const NdFogFoldEdge clamp;
  const NdFogFoldEdge* edge = vi ? &clamp : nullptr;
  const int32_t exponent = variant == kNdFogVariantEdgeRef ? 0 : 1;
  const std::vector<uint32_t>& source = e.spirv[index & 3u];
  NdFogFoldInfo info;
  NdFogFoldStatus status = NdFogFoldStatus::kInvalid;
  std::vector<uint32_t> words;
  bool early = false;
  if (!source.empty()) {
    std::optional<std::vector<uint32_t>> eft;
    if (index >= 4) eft = AddSpirvEarlyFragmentTests(source);
    early = eft.has_value();
    words = eft ? *eft : source;
    status = NdFogFoldConvert(words, uint32_t(e.stage), exponent, &info, edge);
  }
  if (status == NdFogFoldStatus::kPatched) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
    if (vulkan_device)
      slot = ui::vulkan::util::CreateShaderModule(vulkan_device, words.data(), words.size() * sizeof(uint32_t));
  }
  NdLog(fmt::format("nd-fog module hash={:016X} index={} early={} status={} why={} samples={} loads={} "
                    "words={} module={}",
                    e.hash, index, early ? 1 : 0, NdFogFoldStatusName(status), *info.why ? info.why : "-",
                    info.samples, info.image_loads, words.size(), slot ? 1 : 0) +
        (vi ? fmt::format(" variant=0x{:02X} member={}", variant, info.edge_member) : std::string()));
  return slot;
}

// ---------------------------------------------------------------- plan --
// B (nd_cmd_lite.h): the fog plan's access over this frame's records - NdGmBuildCmds' command i rebuilt
// from its record, by value (every template binds `const NdGmCmd& c = a.at(i)`: the temporary lives as long
// as c); a record naming another command falls back to NdGmBuildOne for it.
struct Gta4NativeGraphicsSystem::NdLiteGmAccess {
  const NdLiteView* v = nullptr;
  const std::vector<NativeCommand*>* commands = nullptr;
  const Gta4NativeGraphicsSystem* gs = nullptr;
  size_t size() const { return commands->size(); }
  bool reads(size_t i, uint64_t generation) const {
    if (v->Rec(i).cmd != (*commands)[i]) return at(i).SampleMask(generation) != 0;
    return NdLiteGmReads(*v, i, generation);
  }
  NdGmCmd at(size_t i) const {
    const NativeCommand* c = (*commands)[i];
    return NdLiteAtGm(*v, i, c, [&] {
      NdGmCmd o;
      gs->NdGmBuildOne(*c, o);
      return o;
    });
  }
};

// PrepareFrameTextures, before the walk (NdR4PlanPrepare's place): the gate, the probes' choices and
// the fog's fetch / binding-cache edits of this frame.
void Gta4NativeGraphicsSystem::NdFogPlanPrepare(std::vector<NativeCommand*>& commands,
                                                uint32_t submitted_frame) {
  // (F1: a safety trip turns the switch off for the rest of the session.)
  const uint32_t bits = nd_fog_ && nd_fog_->tripped ? 0u : REXCVAR_GET(gta4_quest_nd_fog) & kNdFogKnown;
  const uint32_t probe = REXCVAR_GET(gta4_quest_nd_gmem_probe) & (kNdGmXfog2 | kNdGmXfogReaders);
  nd_fog_s2_ = nd_fog_walk_ = nd_fog_cmd_ = nd_fog_warm_ = nd_fog_at_ = nullptr;
  if (!bits && !probe && !nd_fog_) return;
  if (!nd_fog_) nd_fog_ = std::make_shared<NdFogState>();
  NdFogState& s = *nd_fog_;
  // A restart of this frame's plan (the walk fell back to the cached backend): the fog's edits of the
  // first pass are undone before the gate runs again (today's path must see the stock fetch).
  if (s.edited && s.edited_frame == submitted_frame && s.edited_stage < s.edited->texture_fetches.size()) {
    s.edited->texture_fetches[s.edited_stage] = s.edited_fetch;
    s.edited->texture_inputs_signature = s.edited_signature;
    s.edited->quest_draw_key.texset = s.edited_texset;
    // S3 P5-0 (quest/cpu/p5_side.inc): the command's side record follows the restored texset.
    if (g_p5_frm.on) [[unlikely]] P5NoteTexsetEdit(s.edited, SIZE_MAX, s.edited_texset);
    NdRec1NoteEdit(s.edited, SIZE_MAX);  // A5 F1 (nd_rec1.inc): the record's fetch words are stale
  }
  s.edited = nullptr;
  // A failed fold pipeline / conversion turns the path off until gta4_quest_nd_fog changes.
  if (bits != s.bits) s.variant_failed = false;
  s.plan_frame = submitted_frame;
  s.mode = NdFogState::Mode::kOff;
  s.fog = nullptr;
  s.s2 = nullptr;
  s.fog_shader = nullptr;
  s.alt_ok = false;
  s.sample = false;
  s.swap_planned = s.filter_ok = false;
  s.edge = false;  // (F1-edge: set by the live branch below)
  s.live_variant = kNdFogVariant;
  s.bits = bits;
  s.probe = probe;
  if (!bits && !probe) return;
  NdFogState::Window& w = s.win;
  ++w.frames;
  // ---- the resolve facts of S2 and T1 (nd_fog_logic.h NdFogResolveFacts).
  const auto facts = [&](size_t index, NativeResolveConversionConstants* constants) {
    NdFogResolveFacts f;
    if (index >= commands.size()) return f;
    const NativeCommand& c = *Cmd(commands, index);
    if (c.type != CommandType::kResolve || c.bytes.size() < sizeof(ResolveCommand)) return f;
    ResolveCommand resolve;
    std::memcpy(&resolve, c.bytes.data(), sizeof(resolve));
    const uint32_t flags = NormalizeResolveSampleFlags(resolve.flags, resolve.source.sample_type);
    f.valid = true;
    f.exponent = NativeResolveExponent(flags);
    f.parameters_valid = resolve.parameters_valid;
    f.full_rect = !resolve.destination_level && !resolve.destination_slice_or_face &&
                  (!resolve.destination_point_valid ||
                   (!resolve.destination_point.x && !resolve.destination_point.y)) &&
                  (!resolve.source_rectangle_valid ||
                   (resolve.source_rectangle.left <= 0 && resolve.source_rectangle.top <= 0 &&
                    resolve.source_rectangle.right >= int32_t(resolve.source.width) &&
                    resolve.source_rectangle.bottom >= int32_t(resolve.source.height)));
    GuestSurfaceView requested{};
    if (!DecodeGuestSurfaceView(resolve.source, false, requested)) {
      f.valid = false;
      return f;
    }
    GuestSurfaceView content = requested;
    const NativePlacementOwner* owner = FindPlacementOwner(resolve.source, false);
    const NativeSurfaceImage* source = owner && owner->image ? owner->image : nullptr;
    if (owner && owner->image) content = owner->view;
    f.guest_requested = uint32_t(requested.msaa_samples);
    f.guest_source = uint32_t(content.msaa_samples);
    f.physical_samples = source ? uint32_t(source->samples) : 1u;
    if (c.resolve_destination) {
      const auto it = native_texture_images_.find(c.resolve_destination->generation);
      f.dest_rgba16f = it != native_texture_images_.end() &&
                       it->second->format == VK_FORMAT_R16G16B16A16_SFLOAT;
      if (constants && it != native_texture_images_.end()) {
        // RecordResolveConversion's constants for this identity-shaped resolve.
        NativeResolveConversionConstants& k = *constants;
        k = NativeResolveConversionConstants{};
        k.source_guest_sample_type = uint32_t(content.msaa_samples);
        k.requested_guest_sample_type = uint32_t(requested.msaa_samples);
        k.physical_source_sample_type =
            uint32_t(ConvertHostSamplesToGuestSamples(source ? source->samples : VK_SAMPLE_COUNT_1_BIT));
        k.sample_select = uint32_t(SanitizeGuestCopySampleSelect(DecodeResolveSampleSelect(flags),
                                                                 requested.msaa_samples, false));
        k.source_width = k.destination_width = it->second->width;
        k.source_height = k.destination_height = it->second->height;
        k.flags = (it->second->format == VK_FORMAT_R16G16B16A16_SFLOAT ? kResolveConversionFlagXenosFloat16Pack : 0u) |
                  ((uint32_t(f.exponent) & 63u) << 8);
      }
    }
    return f;
  };
  // The roles, T1, the gate and the readers census over `access` (the abstract commands: NdGmBuildCmds' vector,
  // or B's records); `known`: B4-W's roles / T1, computed by the worker over the same records.
  const auto plan = [&](const auto& access, const NdGmRoles* known, size_t known_t1) {
    const NdGmRoles r = known ? *known : NdGmFindRoles(access);
    NdFogResolveFacts s2f, t1f;
    if (r.s2a != kNdGmNone) s2f = facts(r.s2a, &s.s2_constants);
    size_t t1 = kNdGmNone;
    if (r.fog != kNdGmNone && r.g823) {
      t1 = known ? known_t1 : NdFogNextWrite(access, r.fog, r.g823);
      if (t1 != kNdGmNone) t1f = facts(t1, nullptr);
    }
    s.decision = NdFogDecide(access, r, s2f, t1f);
    if (s.lite_frame == submitted_frame) {  // (B: what the self-check compares)
      s.lite_roles = r;
      s.lite_t1 = t1;
      s.lite_s2f = s2f;
      s.lite_t1f = t1f;
    }
    ++w.why[size_t(s.decision.why)];
    // ---- readers (probe 0x400).
    if (probe & kNdGmXfogReaders) {
      const NdFogReaders x = NdFogCensusReaders(access, r);
      if (x.found) {
        ++w.r_frames;
        w.r_safe += x.Safe();
        w.r_no_t1 += x.t1 == kNdGmNone;
        w.hdr_between += x.hdr_between;
        w.g823_between += x.g823_between;
        w.write823_between += x.write823_between;
        w.r823_after_fog += x.r823_after_fog;
        w.writes823_after += x.writes823_after;
        w.r823_after_t1 += x.r823_after_t1;
        w.hdr_attach_after += x.hdr_attach_after;
        w.hdr_alias_after += x.hdr_alias_after;
        w.hdr_resolves_after += x.hdr_resolves_after;
        w.hdr_samples_after += x.hdr_samples_after;
      }
    }
  };
  // B (nd_cmd_lite.inc): this frame's records when the recorder accepted them (no NdGmBuildCmds pass over the
  // cold commands); with B4-W (gta4_quest_nd_lite 3) the worker already ran FindRoles / NextWrite on them.
  s.lite_frame = nd_lite_view_ ? submitted_frame : UINT32_MAX;
  s.lite_roles_w = false;
  if (nd_lite_view_) {
    const NdLiteGmAccess access{nd_lite_view_, &commands, this};
    const NdLiteFrame& lf = *nd_lite_view_->f;
    s.lite_roles_w = lf.roles_ok && (REXCVAR_GET(gta4_quest_nd_lite) & kNdLiteRolesW);
    if (s.lite_roles_w) NdLiteNoteRolesW();
    plan(access, s.lite_roles_w ? &lf.roles : nullptr, lf.t1);
  } else {
    NdGmBuildCmds(commands, s.cmds);
    struct Access {
      const std::vector<NdGmCmd>* v;
      size_t size() const { return v->size(); }
      const NdGmCmd& at(size_t i) const { return (*v)[i]; }
    };
    plan(Access{&s.cmds}, nullptr, kNdGmNone);
  }
  const NdFogDecision& d = s.decision;
  if (d.fog == kNdGmNone || d.fog >= commands.size()) return;
  NativeCommand& fog = *Cmd(commands, d.fog);
  const bool one_stage = d.mask823 && !(d.mask823 & (d.mask823 - 1u));
  uint32_t stage = 0;
  for (uint32_t st = 0; st < 32; ++st)
    if (d.mask823 >> st & 1u) stage = st;
  if (!one_stage || stage >= fog.texture_fetches.size()) return;
  const bool paged = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && native_descriptor_paging_;
  const bool stable = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && !native_descriptor_paging_;
  // The binding caches must not hand the fog another frame's / draw's bindings: a perturbed signature
  // (the memo and the in-frame reuse key on it) and no lean texset (its id stands for the fetch words).
  const auto own_bindings = [&] {
    s.edited = &fog;
    s.edited_frame = submitted_frame;
    s.edited_stage = stage;
    s.edited_fetch = fog.texture_fetches[stage];
    s.edited_signature = fog.texture_inputs_signature;
    s.edited_texset = fog.quest_draw_key.texset;
    // (frame-unique: no memo entry of an earlier frame matches it)
    if (fog.texture_inputs_signature)
      fog.texture_inputs_signature =
          (fog.texture_inputs_signature ^ (0x46F6C9A2D3E1B587ull * (uint64_t(submitted_frame) + 1))) | 1ull;
    fog.quest_draw_key.texset = 0;
    // S3 P5-0 (quest/cpu/p5_side.inc): the fog's side record follows (C-rd, P5-3 keys); d.fog indexes
    // `commands`, which is current_frame_ in order (+ temporal prefilters): the likely frame index.
    if (g_p5_frm.on) [[unlikely]] P5NoteTexsetEdit(&fog, d.fog, 0);
    NdRec1NoteEdit(&fog, d.fog);  // A5 F1 (nd_rec1.inc): the fetch edit makes the record's sh_cmd stale
  };
  // ---- X-FOG2 (probe 0x200): today's path this frame, B with the POINT sampler.
  if ((probe & kNdGmXfog2) &&
      ++s.xfog2_counter % std::max<uint32_t>(1, REXCVAR_GET(gta4_quest_nd_fog_xfog2_period)) == 0) {
    if (!paged && !stable) {
      ++w.backend;
      return;
    }
    s.mode = NdFogState::Mode::kXfog2;
    ++w.xfog2;
    s.fog = &fog;
    s.stage = stage;
    s.g823 = d.g823;
    s.point_fetch = fog.texture_fetches[stage];
    s.point_fetch.min_filter = xenos::TextureFilter::kPoint;
    s.point_fetch.mag_filter = xenos::TextureFilter::kPoint;
    s.point_fetch.aniso_filter = xenos::AnisoFilter::kDisabled;  // (as the live fetch)
    s.sample = true;
    s.alt = std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_fog_oracle_alt), 1);
    own_bindings();
    if (paged) nd_fog_walk_ = &fog;
    return;
  }
  if (!(bits & (kNdFogLive | kNdFogDry))) return;
  if (!(bits & kNdFogLive) || !d.ok()) {
    s.mode = NdFogState::Mode::kDry;
    ++w.dry;
    return;
  }
  // ---- live: every precondition the walk cannot fix afterwards.
  if ((!paged && !stable) || !REXCVAR_GET(gta4_native_resolve_swap)) {
    ++w.backend;
    s.mode = NdFogState::Mode::kDry;
    return;
  }
  const NativeShader* shader = fog.pipeline_state ? fog.pipeline_state->pixel_shader_resource : nullptr;
  // F1-edge (bit 8): the clamp variants are proven with the fold; refused -> value 5's fold (counted).
#if REX_PLATFORM_ANDROID
  const bool want_edge = (bits & kNdFogEdge) != 0;
#else
  // (the draw layouts' push range is sizeof(TemporalPushConstants) = 48 bytes off Android - the push at 48..64
  // and the 0x91 module's member would be outside it: the clamp is refused there.)
  const bool want_edge = false;
  if (bits & kNdFogEdge) ++w.edge_refused;
#endif
  bool edge_ok = false;
  if (s.variant_failed || !NdFogPatchable(shader, stage, want_edge, &edge_ok)) {
    ++w.module;
    s.mode = NdFogState::Mode::kDry;
    return;
  }
  // The LINEAR fold only with its per-frame GPU time trip.
  if ((bits & kNdFogLinear) && !NdFogTripInit()) {
    s.mode = NdFogState::Mode::kDry;
    return;
  }
  s.edge = want_edge && edge_ok;
  if (want_edge && !edge_ok) ++w.edge_refused;
  s.live_variant = s.edge ? kNdFogVariantEdge : kNdFogVariant;
  if (s.variant_ready && (s.ready_shader != shader || s.ready_stage != stage || s.ready_variant != s.live_variant)) {
    ++w.stage_changed;  // another fog module / stage / variant than the warm frame built: warm again
    s.variant_ready = false;
  }
  s.fog = &fog;
  s.fog_shader = shader;
  s.stage = stage;
  s.g823 = d.g823;
  if (!s.variant_ready) {
    // Warm frame: today's path, the fold pipeline is built at the fog's draw (nd_fog_warm_).
    s.mode = NdFogState::Mode::kWarm;
    ++w.warm;
    return;
  }
  s.mode = NdFogState::Mode::kLive;
  ++w.live;
  s.s2 = Cmd(commands, d.s2);
  nd_fog_s2_ = s.s2;
  own_bindings();  // (first: it saves the stock fetch for a restart)
  xenos::xe_gpu_texture_fetch_t& fetch = fog.texture_fetches[stage];
  if (!(bits & kNdFogLinear)) {
    fetch.min_filter = xenos::TextureFilter::kPoint;
    fetch.mag_filter = xenos::TextureFilter::kPoint;
  }
  // (F1, bit 4: the fog's own min / mag filter stays - LINEAR - and NdFogPlanCommit checks it.)
  fetch.aniso_filter = xenos::AnisoFilter::kDisabled;  // (no anisotropic taps)
  s.sample = NdFogSampleDue(++s.eligible, REXCVAR_GET(gta4_quest_nd_fog_oracle));
  s.alt = std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_fog_oracle_alt), kNdFogAltCount - 1);
  s.neg = std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_fog_oracle_neg), kNdTolNegBlock);
}

// The walk, right after the fog's paged working-set assignment (X-FOG2 frames): the same key with the
// POINT sampler on the 823 stage is assigned too and its slots kept for B; the fog's own slots are
// restored.
template <typename Key>
void Gta4NativeGraphicsSystem::NdFogWalkKey(NativeCommand& command, const Key& key) {
  nd_fog_walk_ = nullptr;
  if (!nd_fog_) return;
  NdFogState& s = *nd_fog_;
  if (&command != s.fog || s.mode != NdFogState::Mode::kXfog2) return;
  const auto it = command.textures[s.stage] ? native_texture_images_.find(command.textures[s.stage]->generation)
                                            : native_texture_images_.end();
  NativeSampler* point =
      it != native_texture_images_.end() ? GetOrCreateSampler(s.point_fetch, it->second.get(), nullptr) : nullptr;
  if (!point || !point->sampler) {
    ++s.win.no_key;
    return;
  }
  Key alt = key;
  alt.samplers[s.stage] = point->sampler;
  const uint32_t page = command.descriptor_page, copy = command.descriptor_copy;
  const auto tex = command.texture_descriptor_indices;
  const auto smp = command.sampler_descriptor_indices;
  const uint64_t image_epoch = command.image_descriptor_epoch, sampler_epoch = command.sampler_descriptor_epoch;
  const bool prepared = command.bindings_prepared;
  // (A failure switches the renderer to the cached backend, as for any draw: the walk restarts.)
  if (!QuestAssignIndexedWorkingSet(command, alt)) return;
  s.alt_page = command.descriptor_page;
  s.alt_tex = command.texture_descriptor_indices;
  s.alt_smp = command.sampler_descriptor_indices;
  s.alt_ok = true;
  command.descriptor_page = page;
  command.descriptor_copy = copy;
  command.texture_descriptor_indices = tex;
  command.sampler_descriptor_indices = smp;
  command.image_descriptor_epoch = image_epoch;
  command.sampler_descriptor_epoch = sampler_epoch;
  command.bindings_prepared = prepared;
}

// After the walk (NdGmPlan's place, before the publication): S2's swap planned? the fog's effective
// sampler point? X-FOG2's stable-mode slot of the POINT sampler.
void Gta4NativeGraphicsSystem::NdFogPlanCommit(uint32_t submitted_frame) {
  NdFogState& s = *nd_fog_;
  nd_fog_walk_ = nullptr;
  if (s.plan_frame != submitted_frame || !s.fog) return;
  const NativeCommand& fog = *s.fog;
  const auto it = fog.textures[s.stage] ? native_texture_images_.find(fog.textures[s.stage]->generation)
                                        : native_texture_images_.end();
  if (s.mode == NdFogState::Mode::kXfog2) {
    const bool stable = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed && !native_descriptor_paging_;
    if (stable && it != native_texture_images_.end()) {
      NativeSampler* point = GetOrCreateSampler(s.point_fetch, it->second.get(), nullptr);
      if (point && point->sampler && AllocateNativeSamplerDescriptor(*point) &&
          native_stable_sampler_descriptor_table_ &&
          native_stable_sampler_descriptor_table_->IsLive(point->descriptor_slot)) {
        s.alt_page = fog.descriptor_page;
        s.alt_tex = fog.texture_descriptor_indices;
        s.alt_smp = fog.sampler_descriptor_indices;
        s.alt_smp[s.stage] = point->descriptor_slot.index;
        s.alt_ok = true;
      }
    }
    if (!s.alt_ok && s.alt == 0) ++s.win.no_key;
    return;
  }
  if (s.mode != NdFogState::Mode::kLive) return;
  s.swap_planned = s.s2 && s.s2->resolve_swap != UINT32_MAX;
  if (!s.swap_planned) ++s.win.unplanned;
  NativeSamplerKey key{};
  if (it != native_texture_images_.end()) GetOrCreateSampler(fog.texture_fetches[s.stage], it->second.get(), &key);
  bool aniso_off = key.aniso_filter == xenos::AnisoFilter::kDisabled;
  if ((s.bits & kNdFogLinear) && it != native_texture_images_.end()) {
    // The anisotropy of TODAY's sampler - the stock fetch own_bindings saved - not of the edited one (forced
    // off above, so it could never fail). With the stock fetch anisotropic the stock sampler is LINEAR +
    // anisotropic (graphics_system.cpp GetOrCreateSampler; even 1:1 forces LINEAR over POINT fetch filters)
    // and the fold would change the tap; the O-FOG cross arm B draws with the same edited bindings and could
    // not see it: refused here (aniso=) instead.
    NativeSamplerKey stock{};
    aniso_off = s.edited == s.fog && s.edited_frame == submitted_frame && s.edited_stage == s.stage &&
                GetOrCreateSampler(s.edited_fetch, it->second.get(), &stock) &&
                stock.aniso_filter == xenos::AnisoFilter::kDisabled;
  }
  // The tap filter (nd_fog_logic.h NdFogFilterOk): POINT exactly (today's R9-N), or with F1 (bit 4) point
  // / linear, no anisotropy in today's sampler, one mip on 823.
  const NdFogFilter filter =
      it == native_texture_images_.end()
          ? NdFogFilter::kFilter
          : NdFogFilterOk((s.bits & kNdFogLinear) != 0, uint32_t(key.min_filter), uint32_t(key.mag_filter),
                          aniso_off, it->second->mip_levels);
  s.filter_ok = filter == NdFogFilter::kOk;
  // with the clamp the coordinate's derivatives shrink at the edge texel, and so the quad's implicit LOD: with
  // min != mag that can switch the filter of a pixel inside the window too. Such a frame takes today's in-place
  // path (filter_ok off; one mip, so min == mag makes the LOD irrelevant).
  if (s.filter_ok && s.edge && key.min_filter != key.mag_filter) {
    s.filter_ok = false;
    ++s.win.edge_lod;
  }
  if (filter == NdFogFilter::kFilter || (filter == NdFogFilter::kAniso && !(s.bits & kNdFogLinear))) ++s.win.not_point;
  else if (filter == NdFogFilter::kAniso) ++s.win.aniso;
  else if (filter == NdFogFilter::kMips) ++s.win.multi_mip;
  // A border-clamped tap returns the border colour, which the fold would double (today's 823 tap
  // returns it as is): no fold then (X-FOG2 cannot see this, both arms sample it). F1 keeps this
  // gate: a doubled border inside a LINEAR footprint is a real error, not rounding.
  if (s.filter_ok && (xenos::ClampModeUsesBorder(key.clamp_u) || xenos::ClampModeUsesBorder(key.clamp_v) ||
                      xenos::ClampModeUsesBorder(key.clamp_w))) {
    s.filter_ok = false;
    ++s.win.border;
  }
}

// ---------------------------------------------------------------- record --
// RecordNativeFrame start (after NdGmFrameStart): the plan of this frame or nothing.
void Gta4NativeGraphicsSystem::NdFogFrameStart(uint32_t submitted_frame) {
  NdFogState& s = *nd_fog_;
  ++s.latch_count;
  s.frame_planned = s.plan_frame == submitted_frame && s.mode != NdFogState::Mode::kOff;
  s.swapped = false;
  s.swapped_surface = nullptr;
  s.timed = false;
  s.draw_variant = s.live_variant;  // (F1-edge)
  s.draw_cb = VK_NULL_HANDLE;
  s.post = NdFogPostDisc{};  // (set at the fog scope's begin when it took the post rate map)
  if (nd_fog_trip_open_) {
    // (F1: the previous recording ended without NdFogEndFrame - RecordNativeFrame's early return - with T0
    // written into that command buffer; T1 must not land in this one, whose pair was never reset)
    nd_fog_trip_open_ = false;
    ++s.win.trip_lost;
  }
  s.phase = NdFogState::Phase::kIdle;
  nd_fog_v_ = SIZE_MAX;
  nd_fog_cmd_ = nd_fog_warm_ = nullptr;
  // The window: every 150 planned frames, and once more when everything was switched off.
  if (s.win.frames >= kNdFogLogFrames || (!s.bits && !s.probe && s.win.frames)) NdFogLog();
  // B1 F1-D (gta4_quest_nd_hooks 1): the draw hook tests this pointer only - NdFogAtDraw returns false with no
  // side effect unless the frame is planned and the command is s.fog (dry frames: s.fog is null).
  nd_fog_at_ = s.frame_planned ? s.fog : nullptr;
  if (!s.frame_planned) {
    nd_fog_s2_ = nullptr;
    return;
  }
  if (s.mode == NdFogState::Mode::kWarm) nd_fog_warm_ = s.fog;
}

// RecordResolve, fast swap branch of S2 (content_ready): A is now 823's image, C 813's.
void Gta4NativeGraphicsSystem::NdFogSwapped(const NativeSurfaceImage* surface) {
  if (!nd_fog_) return;
  nd_fog_->swapped = true;
  nd_fog_->swapped_surface = surface;
  ++nd_fog_->win.swapped;
}

// GetOrCreateDrawPipeline of the fog: the fold variant (nd_fog_cmd_) or, on a warm frame, the variant
// built and the stock pipeline returned (nd_fog_warm_).
VkPipeline Gta4NativeGraphicsSystem::NdFogPipeline(const NativeCommand& command, uint32_t primitive_type,
                                                   const NativeRenderingTarget& target,
                                                   uint32_t user_pointer_stride,
                                                   bool primitive_restart_enable) {
  NdFogState& s = *nd_fog_;
  const bool warm = nd_fog_warm_ == &command;
  if (!command.pipeline_state) return VK_NULL_HANDLE;
  // (F1-edge: draw_variant is kNdFogVariant unless bit 8 proved the clamp; B of an edge sample may build
  // another variant than the live one - cross: the reference kNdFogVariantEdgeRef, interior: kNdFogVariant -
  // whose miss only skips that sample and never touches the live state.)
  const bool b_variant = !warm && s.draw_variant != s.live_variant;
  nd_variant_override_ = s.draw_variant;
  const VkPipeline variant = GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state,
                                                 primitive_type, target, user_pointer_stride,
                                                 primitive_restart_enable, false);
  nd_variant_override_ = 0;
  // (with the oracle on, the B variants of an edge sample - cross 0x92, interior 0x90 - are built once per
  // (shader, stage) at the warm / a live fog draw, not synchronously inside a sample's twin scope; a failure only
  // makes those samples skip, ref_miss=. Oracle off: nothing.)
  const auto build_extras = [&] {
    if (!REXCVAR_GET(gta4_quest_nd_fog_oracle)) return;
    const NativeShader* shader = command.pipeline_state->pixel_shader_resource;
    if (s.extras_shader == shader && s.extras_stage == s.stage) return;
    s.extras_shader = shader;
    s.extras_stage = s.stage;
    for (const uint8_t extra : {kNdFogVariantEdgeRef, kNdFogVariant}) {
      nd_variant_override_ = extra;
      GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state, primitive_type, target,
                          user_pointer_stride, primitive_restart_enable, false);
      nd_variant_override_ = 0;
    }
  };
  if (b_variant) {
    if (!variant) ++s.win.edge_ref_miss;
    else if (s.draw_variant == kNdFogVariantEdgeRef) NdFogPushEdge(s.draw_cb);  // (0x90 reads no push)
    return variant;
  }
  if (variant) {
    s.variant_ready = true;
    s.ready_shader = command.pipeline_state->pixel_shader_resource;
    s.ready_stage = s.stage;
    s.ready_variant = s.draw_variant;
  } else if (!warm) {
    // (A live frame: the planner proved the module and the warm frame built this pipeline; a miss now
    // is a new pipeline key - this frame's fog is drawn with raw A (counted, the path turns off).)
    ++s.win.pipe_failed;
    s.variant_failed = true;
    NdLog("nd-fog: fold pipeline failed on a live frame (R9-N off until the cvar changes)");
  }
  if (warm) {
    nd_fog_warm_ = nullptr;
    if (s.draw_variant == kNdFogVariantEdge) {
      if (!variant) {
        // the clamp variant's pipeline failed (module or vkCreateGraphicsPipelines; the failure is not cached,
        // so the next plan would warm again with a synchronous compile every frame): the clamp is refused for
        // this module and stage - the next frames warm and run value 5's fold (edge: refused=).
        NdFogEdgeRefuse(command.pipeline_state->pixel_shader_resource, s.stage);
      } else {
        build_extras();
      }
    }
    return GetOrCreatePipeline(*command.pipeline_state, command.fixed_function_state, primitive_type,
                               target, user_pointer_stride, primitive_restart_enable, false);
  }
  // The clamp variant reads the eye's window at kNdFogEdgePushOffset (this draw's scope is open).
  if (variant && s.draw_variant == kNdFogVariantEdge) {
    NdFogPushEdge(s.draw_cb);
    build_extras();  // (the oracle switched on after the warm frame: once, at the fog's own draw)
  }
  return variant;
}

// The window bounds of this draw (NdFogEdgeBounds) pushed at kNdFogEdgePushOffset of the draw layout (the
// renderer's push range covers 0..176 for both stages; bytes 48..64 are nobody else's). Inside the fog's taped eye
// scope: the left eye's bounds through the hooked call (taped for the right eye as well), then the right eye's on
// the tape only (quest_stereo::NdTapeRightPush), replayed after it. A whole-eye frame, an untaped / multiview /
// dead-skipped scope, or A not the target's size: open bounds for both eyes (the clamp is the
// identity: value 5's tap). If the right push cannot be taped, open bounds are pushed again (both eyes open:
// never the left eye's window on the right eye).
void Gta4NativeGraphicsSystem::NdFogPushEdge(VkCommandBuffer command_buffer) {
  NdFogState& s = *nd_fog_;
  if (!command_buffer || !pipeline_layout_) return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  float left[4], right[4];
  NdFogEdgeBounds(false, NdFogEdgeRect{}, 0, 0, left);
  NdFogEdgeBounds(false, NdFogEdgeRect{}, 0, 0, right);
  bool windowed = false;
#if REX_PLATFORM_ANDROID
  {
    VkRect2D l{}, r{};
    float lb[28], rb[28];
    const uint32_t eye = quest_stereo::NdEyeDrawInfo(command_buffer, &l, &r, lb, rb);
    if ((eye & 1u) && (eye & 2u)) {
      const uint32_t w = s.t823 ? s.t823->width : 0, h = s.t823 ? s.t823->height : 0;
      if (w && h && w == s.target.width && h == s.target.height) {
        const auto rect = [](const VkRect2D& v) {  // (the far side is max(0, offset + extent))
          return NdFogEdgeRectFromVk(v.offset.x, v.offset.y, v.extent.width, v.extent.height);
        };
        NdFogEdgeBounds(true, rect(l), w, h, left);
        NdFogEdgeBounds(true, rect(r), w, h, right);
        windowed = true;
      } else {
        ++s.win.edge_size;
      }
    }
  }
#endif
  dfn.vkCmdPushConstants(command_buffer, pipeline_layout_, kStages, kNdFogEdgePushOffset, sizeof(left), left);
#if REX_PLATFORM_ANDROID
  if (windowed && !quest_stereo::NdTapeRightPush(command_buffer, pipeline_layout_, kStages, kNdFogEdgePushOffset,
                                                 sizeof(right), right)) {
    ++s.win.edge_untaped;
    NdFogEdgeBounds(false, NdFogEdgeRect{}, 0, 0, left);
    dfn.vkCmdPushConstants(command_buffer, pipeline_layout_, kStages, kNdFogEdgePushOffset, sizeof(left), left);
    windowed = false;
  }
#endif
  if (windowed) ++s.win.edge_win;
  else ++s.win.edge_open;
}

// The fog's draw (draw path, before O-G's hook, scope not ended yet): decides the fold of this frame
// and whether a sample starts. True: the caller ends the scope and calls NdFogBefore.
bool Gta4NativeGraphicsSystem::NdFogAtDraw(VkCommandBuffer command_buffer, const NativeCommand& command,
                                           const NativeRenderingTarget& target, size_t command_index,
                                           bool diag) {
  NdFogState& s = *nd_fog_;
  if (!s.frame_planned || &command != s.fog) return false;
  s.draw_cb = command_buffer;  // (F1-edge: NdFogPushEdge at the fog's pipeline lookup)
  // gta4_quest_vrs_post bit 2: the S3 index of this frame - only a fog NdFogDecide accepted (warm or live; X-FOG2
  // probe frames are not), before the scope-begin code below sees this command.
  if ((vrs_post_bits_ & quest_vrspost::kBitS3) &&
      (s.mode == NdFogState::Mode::kLive || s.mode == NdFogState::Mode::kWarm) && s.decision.ok()) [[unlikely]]
    vrs_post_s3_ = command_index;
  s.sample_cmd = &command;
  s.target = target;
  s.target_surface = target.color_surfaces[0];
  const auto t = command.textures[s.stage] ? native_texture_images_.find(command.textures[s.stage]->generation)
                                           : native_texture_images_.end();
  s.t823 = t != native_texture_images_.end() ? t->second.get() : nullptr;
  bool convert = false;
  if (s.mode == NdFogState::Mode::kLive && s.swapped && s.swapped_surface != s.target_surface) [[unlikely]] {
    // (the gate proved one handle; a different surface object here means the swap's relaxed
    // dead-surface rule no longer holds - 813's object keeps the stale image. Diagnostic: A is
    // converted for the stock fog, the frame is reported, the path turns off.)
    ++s.win.surface_mismatch;
    s.variant_failed = true;
    NdLog("nd-fog: S2 swapped another surface object than the fog writes (R9-N off)");
    s.filter_ok = false;
  }
  if (s.mode == NdFogState::Mode::kLive) {
    const bool foldable = s.swapped && s.filter_ok && s.variant_ready && !s.variant_failed && s.t823;
    if (foldable) {
      nd_fog_cmd_ = &command;
      ++s.win.fold;
      if (s.edge) ++s.win.edge_frames;  // (drawn with the clamp variant)
    } else if (s.swapped) {
      convert = true;  // A is raw: today's conversion into it before the stock fog
      ++s.win.inplace;
    } else if (s.swap_planned) {
      ++s.win.slow;  // the slow branch converted into the swapped-in image already
    }
  }
  s.sample_xfog2 = s.mode == NdFogState::Mode::kXfog2;
  const char* refuse = nullptr;
  if (s.sample) {
    if (diag) refuse = "diag";
    else if (!s.sample_xfog2 && nd_fog_cmd_ != &command) refuse = "no-fold";
    else if (!s.target_surface || !s.t823 || target.color_attachment_mask != 1u || target.is_reflection ||
             target.samples != VK_SAMPLE_COUNT_1_BIT || target.color_formats[0] != VK_FORMAT_R16G16B16A16_SFLOAT ||
             target.color_surfaces[0]->format != VK_FORMAT_R16G16B16A16_SFLOAT)
      refuse = "target";
    else if (s.sample_xfog2 && s.alt == 0 && !s.alt_ok) refuse = "no-key";
    if (refuse) NdLog(fmt::format("nd-fog-oracle-skip f={} reason={}", s.latch_count, refuse));
  }
  // (convert and sample exclude each other: a sample needs the fold.)
  s.phase = convert                 ? NdFogState::Phase::kConvert
            : s.sample && !refuse   ? NdFogState::Phase::kSeeded
                                    : NdFogState::Phase::kDone;
  // V (a scope break after the fog) only for a seeded sample: on a plain live / warm frame the fog's
  // scope must continue as today's (an unconditional V ended it every frame - an extra store / load
  // of 813 when the next draw shares it, and a biased A/B). nd_fog_cmd_ stays set until
  // NdFogEndFrame (it names the fog command only).
  nd_fog_v_ = s.phase == NdFogState::Phase::kSeeded ? command_index : SIZE_MAX;
  // F1 safety trip: every live frame with bit 4 times the fog's scope (T0 in NdFogBefore, outside any
  // scope: the caller ends the open one - after S2's resolve / swap and the gate's kBetween nothing on 813
  // can share it, so no store / load is added; T1 where the fog's scope ends, NdFogTripEnd).
  s.timed = s.mode == NdFogState::Mode::kLive && (s.bits & kNdFogLinear) && s.trip_init == 1 &&
            s.trip_pool != VK_NULL_HANDLE;
  return s.phase == NdFogState::Phase::kConvert || s.phase == NdFogState::Phase::kSeeded || s.timed;
}

// Outside any scope, before the fog: the in-place conversion of a live frame without the fold, or the
// seed of the twin (B's target before the fog: A's content for X-FOG2 / cross / no-convert - the old
// 813 - and C's for identity).
void Gta4NativeGraphicsSystem::NdFogBefore(VkCommandBuffer command_buffer) {
  NdFogState& s = *nd_fog_;
  // T0 of the fog's scope (before a conversion / seed too: the trip measures an upper bound).
  if (s.timed) NdFogTripBegin(command_buffer);
  if (s.phase == NdFogState::Phase::kConvert) {
    // In-place conversion (live frame, swapped, no fold).
    if (!s.t823 || !NdFogConvertInPlace(command_buffer, *s.t823)) {
      NdLog("nd-fog: in-place conversion failed (the fog reads raw A this frame; R9-N off)");
      s.variant_failed = true;
    }
    s.phase = NdFogState::Phase::kDone;
    return;
  }
  if (s.phase != NdFogState::Phase::kSeeded) return;  // (a timed frame without a sample)
  const auto skip = [&](const char* reason) {
    s.phase = NdFogState::Phase::kDone;
    NdLog(fmt::format("nd-fog-oracle-skip f={} reason={}", s.latch_count, reason));
  };
  if (s.pending) return skip("pending");
  if (s.tol_busy.load(std::memory_order_acquire)) return skip("tol-busy");  // (nd-tol worker reads the buffer)
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  NativeSurfaceImage& surface = *s.target_surface;
  const uint32_t w = surface.width, h = surface.height;
  if (!s.twin.image || s.twin.width != w || s.twin.height != h) {
    nd_dr::DestroyImage(vulkan_device, s.twin);
    if (!nd_dr::CreateImage(vulkan_device, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT, w, h, s.twin))
      return skip("scratch");
  }
  const VkDeviceSize part = NdLaAlign(VkDeviceSize(w) * h * 8, 256);
  const VkDeviceSize need = 4 * part + kNdFogConsume;
  if (s.readback.buffer && s.readback.capacity < need) DestroyNativeUploadBuffer(s.readback);
  if (!s.readback.buffer) {
    if (!CreateNativeUploadBuffer(need, s.readback, true)) {
      s.readback = NativeUploadBuffer{};
      return skip("buffer");
    }
    s.readback_coherent = (vulkan_device->memory_types().host_coherent & (1u << s.readback.memory_type)) != 0;
  }
  s.part = part;
  s.width = w;
  s.height = h;
  nd_dr::ConsumeTexel(dfn, command_buffer, s.twin, s.readback.buffer, 4 * part);  // (dead skip)
  // Seed source: the old 813 before the fog.
  const bool from_target = s.sample_xfog2 || s.alt == kNdFogAltIdentity || s.alt == kNdFogAltInterior;
  if (from_target) {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(surface.layout, VK_IMAGE_ASPECT_COLOR_BIT);
    nd_dr::Seed(dfn, command_buffer, surface.resource.image, surface.layout, sync.stages, sync.access,
                VK_IMAGE_ASPECT_COLOR_BIT, s.twin);
  } else {
    NativeTextureImage& a = *s.t823;
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(a.layout, VK_IMAGE_ASPECT_COLOR_BIT);
    nd_dr::Seed(dfn, command_buffer, a.resource.image, a.layout, sync.stages, sync.access,
                VK_IMAGE_ASPECT_COLOR_BIT, s.twin);
  }
}

// ---------------------------------------------------------------- F1 trip --
// Plan time (bit 4 live): the 2-slot timestamp pool of the trip, once. False: no timestamps on the frame's
// queue family (bit 4 is then refused: no new pass without its trip).
bool Gta4NativeGraphicsSystem::NdFogTripInit() {
  NdFogState& s = *nd_fog_;
  if (s.trip_init) return s.trip_init == 1;
  s.trip_init = 2;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!vulkan_device) return false;
  const auto& ifn = vulkan_device->vulkan_instance()->functions();
  VkPhysicalDeviceProperties props{};
  ifn.vkGetPhysicalDeviceProperties(vulkan_device->physical_device(), &props);
  uint32_t families = 0;
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(vulkan_device->physical_device(), &families, nullptr);
  std::vector<VkQueueFamilyProperties> family(families);
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(vulkan_device->physical_device(), &families, family.data());
  const uint32_t f = vulkan_device->queue_family_native_offscreen();
  const uint32_t valid_bits = f < families ? family[f].timestampValidBits : 0;
  if (!valid_bits || props.limits.timestampPeriod <= 0.0f) {
    NdLog("nd-fog: no timestamps on the frame's queue family: F1 (gta4_quest_nd_fog bit 4) refused");
    return false;
  }
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = 4;  // (T0, T1) x 2 frame slots
  if (vulkan_device->functions().vkCreateQueryPool(vulkan_device->device(), &info, nullptr, &s.trip_pool) !=
      VK_SUCCESS) {
    s.trip_pool = VK_NULL_HANDLE;
    NdLog("nd-fog: trip query pool failed: F1 (gta4_quest_nd_fog bit 4) refused");
    return false;
  }
  s.trip_tick_ns = props.limits.timestampPeriod;
  s.trip_mask = valid_bits >= 64 ? ~0ull : (1ull << valid_bits) - 1;
  s.trip_ready = {};
  s.trip_init = 1;
  NdLog(fmt::format("nd-fog: F1 trip ready (timestamp {:.2f} ns, {} bits, limit {:.1f} ms)", s.trip_tick_ns,
                    valid_bits, kNdFogTripNs * 1e-6));
  return true;
}

// NdFogBefore (outside any scope): reset this slot's pair, T0.
void Gta4NativeGraphicsSystem::NdFogTripBegin(VkCommandBuffer command_buffer) {
  NdFogState& s = *nd_fog_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  s.trip_slot = active_frame_slot_ & 1u;
  s.trip_ready[s.trip_slot] = 0;
  dfn.vkCmdResetQueryPool(command_buffer, s.trip_pool, s.trip_slot * 2, 2);
  dfn.vkCmdWriteTimestamp(command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.trip_pool, s.trip_slot * 2);
  nd_fog_trip_open_ = true;
}

// end_rendering (graphics_system.cpp), right after vkCmdEndRendering of the scope that follows T0 - the
// fog's (the right eye's replay included): T1.
void Gta4NativeGraphicsSystem::NdFogTripEnd(VkCommandBuffer command_buffer) {
  nd_fog_trip_open_ = false;
  if (!nd_fog_ || !nd_fog_->trip_pool) return;
  NdFogState& s = *nd_fog_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  vulkan_provider->vulkan_device()->functions().vkCmdWriteTimestamp(
      command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.trip_pool, s.trip_slot * 2 + 1);
  s.trip_ready[s.trip_slot] = 1;
}

// RecordResolveConversion's identity case into `image` itself: S2's constants (planned), the stock
// resolve pipeline, `image` -> conv (an eye scope: the tape repeats it for the right eye) -> copy back.
bool Gta4NativeGraphicsSystem::NdFogConvertInPlace(VkCommandBuffer command_buffer, NativeTextureImage& image) {
  NdFogState& s = *nd_fog_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  if (image.format != VK_FORMAT_R16G16B16A16_SFLOAT || image.aspect != VK_IMAGE_ASPECT_COLOR_BIT ||
      image.mip_levels != 1 || !image.resource.view || !frame_descriptor_pool_ ||
      !resolve_conversion_descriptor_set_layout_ || !resolve_conversion_pipeline_layout_)
    return false;
  const uint32_t w = image.width, h = image.height;
  if (s.s2_constants.source_width != w || s.s2_constants.source_height != h) return false;
  if (!s.conv.image || s.conv.width != w || s.conv.height != h) {
    nd_dr::DestroyImage(vulkan_device, s.conv);
    if (!nd_dr::CreateImage(vulkan_device, image.format, VK_IMAGE_ASPECT_COLOR_BIT, w, h, s.conv)) return false;
  }
  const VkPipeline pipeline = GetOrCreateResolveConversionPipeline(image.format, false);
  if (!pipeline) return false;
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = frame_descriptor_pool_;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &resolve_conversion_descriptor_set_layout_;
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &set) != VK_SUCCESS) return false;
  VkDescriptorImageInfo info{};
  info.imageView = image.resource.view;
  info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = set;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &info;
  dfn.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
  // image -> SHADER_READ_ONLY (it is after the swap's barrier), conv -> attachment.
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(image.layout, VK_IMAGE_ASPECT_COLOR_BIT);
  NdLaBarrier(dfn, command_buffer, image.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, image.layout,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sync.stages, sync.access,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  // Conv is used only on fallback / oracle frames: consume it before its write (an eye image idle
  // for 120 frames would have its scope dead-skipped).
  if (!s.consume.buffer && !CreateNativeUploadBuffer(kNdFogConsume, s.consume, true)) {
    s.consume = NativeUploadBuffer{};
    return false;
  }
  nd_dr::ConsumeTexel(dfn, command_buffer, s.conv, s.consume.buffer, 0);
  NdLaBarrier(dfn, command_buffer, s.conv.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  VkRenderingAttachmentInfo colour{};
  colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  colour.imageView = s.conv.view;
  colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colour.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{};
  rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  rendering.renderArea.extent = {w, h};
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &colour;
  dfn.vkCmdBeginRendering(command_buffer, &rendering);
  VkViewport viewport{};
  viewport.width = float(w);
  viewport.height = float(h);
  viewport.maxDepth = 1.0f;
  dfn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
  VkRect2D scissor{{0, 0}, {w, h}};
  dfn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              resolve_conversion_pipeline_layout_, 0, 1, &set, 0, nullptr);
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  dfn.vkCmdPushConstants(command_buffer, resolve_conversion_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                         sizeof(s.s2_constants), &s.s2_constants);
#if REX_PLATFORM_ANDROID
  if (quest_stereo::FlowActive())
    quest_stereo::NoteHostPass(command_buffer, fmt::format("nd-fog resolve-convert in place flags={:X} {}x{}",
                                                           s.s2_constants.flags, w, h).c_str());
#endif
  dfn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
  dfn.vkCmdEndRendering(command_buffer);
  // conv -> image (whole image; outside the eye window conv is undefined - so was 823 there).
  NdLaBarrier(dfn, command_buffer, s.conv.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, image.resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT);
  VkImageCopy copy{};
  copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.dstSubresource = copy.srcSubresource;
  copy.extent = {w, h, 1};
  dfn.vkCmdCopyImage(command_buffer, s.conv.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.resource.image,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  NdLaBarrier(dfn, command_buffer, image.resource.image, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  image.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  s.conv.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  return true;
}

// V (the first command after the fog; the caller ended the scope): B into the twin, readback.
void Gta4NativeGraphicsSystem::NdFogV(VkCommandBuffer command_buffer) {
  nd_fog_v_ = SIZE_MAX;
  nd_fog_cmd_ = nullptr;
  if (!nd_fog_) return;
  NdFogState& s = *nd_fog_;
  if (s.phase != NdFogState::Phase::kSeeded || !s.sample_cmd) {
    s.phase = NdFogState::Phase::kDone;
    return;
  }
  s.phase = NdFogState::Phase::kDone;
  const auto skip = [&](const std::string& reason) {
    NdLog(fmt::format("nd-fog-oracle-skip f={} reason={}", s.latch_count, reason));
  };
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  NativeCommand& command = const_cast<NativeCommand&>(*s.sample_cmd);
  if (!s.target_surface || !s.t823 || s.twin.layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
    return skip("no-seed");
  // ---- B's inputs.
  bool use_alt = false;
  if (s.sample_xfog2) {
    use_alt = s.alt == 0;
  } else if (s.alt == kNdFogAltCross) {
    // today's 823: A converted by the resolve shader (A is read by nobody after the fog until T1).
    if (!NdFogConvertInPlace(command_buffer, *s.t823)) return skip("convert");
  }
  // ---- B: the fog again into the twin (hooks suspended; the fold variant only for identity).
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  NativeRenderingTarget t = s.target;
  t.color_views[0] = s.twin.view;
  VkRenderingAttachmentInfo colour{};
  colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  colour.imageView = s.twin.view;
  colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea = {{0, 0}, {t.width, t.height}};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &colour;
  dfn.vkCmdBeginRendering(command_buffer, &info);
  s.windowed = false;
  s.foveated = false;
  s.vrs = 0;
  s.eye_rect[0] = s.eye_rect[1] = VkRect2D{{0, 0}, {s.width, s.height}};
#if REX_PLATFORM_ANDROID
  {
    const uint32_t scope = quest_stereo::NdScopeInfo(command_buffer);
    s.foveated = (scope & 1u) != 0;
    s.vrs = (scope >> 8) & 0xFFu;
    float lb[28], rb[28];
    VkRect2D left{}, right{};
    const uint32_t eye = quest_stereo::NdEyeDrawInfo(command_buffer, &left, &right, lb, rb);
    if ((eye & 1u) && (eye & 2u)) {
      s.windowed = true;
      s.eye_rect[0] = left;
      s.eye_rect[1] = right;
    }
  }
#endif
  // Saved bindings of the command (X-FOG2 alt 0 swaps in the POINT assignment, a fresh binding id).
  const uint32_t page = command.descriptor_page;
  const auto tex = command.texture_descriptor_indices;
  const auto smp = command.sampler_descriptor_indices;
  const uint64_t binding_id = command.quest_binding_id;
  if (use_alt) {
    command.descriptor_page = s.alt_page;
    command.texture_descriptor_indices = s.alt_tex;
    command.sampler_descriptor_indices = s.alt_smp;
    command.quest_binding_id = ++quest_next_binding_id_;
  }
  nd_fog_cmd_ = !s.sample_xfog2 && (s.alt == kNdFogAltIdentity || s.alt == kNdFogAltInterior) ? &command : nullptr;
  // On an edge frame B pushes the same windows: identity = the live variant again; cross = the reference variant
  // (the clamp, x1) on converted A instead of the stock fog, whose LINEAR footprint at the window edge would read
  // conv's undefined texels outside the window (NdFogConvertInPlace) - the oracle's own artefact. No-convert (the
  // control) stays the stock fog.
  s.draw_cb = command_buffer;
  if (!s.sample_xfog2 && s.edge && s.alt == kNdFogAltCross) {
    nd_fog_cmd_ = &command;
    s.draw_variant = kNdFogVariantEdgeRef;
  }
  // (alt 3 interior: B = the fold without the clamp on the same raw A; NdFogOnSlotCompleted compares off the
  // clamped band. Without the clamp this frame it is identity.)
  if (!s.sample_xfog2 && s.edge && s.alt == kNdFogAltInterior) s.draw_variant = kNdFogVariant;
  bool recorded = false;
  if (command.type == CommandType::kDrawPrimitive)
    recorded = RecordPrimitive(command_buffer, command, t.width, t.height, t, recording_resources_);
  else if (command.type == CommandType::kDrawPrimitiveUp)
    recorded = RecordPrimitiveUp(command_buffer, command, t.width, t.height, t, recording_resources_);
  else if (command.type == CommandType::kDrawIndexedPrimitive)
    recorded = RecordIndexedPrimitive(command_buffer, command, t.width, t.height, t, recording_resources_);
  nd_fog_cmd_ = nullptr;
  s.draw_variant = s.live_variant;  // (F1-edge)
  if (use_alt) {
    command.descriptor_page = page;
    command.texture_descriptor_indices = tex;
    command.sampler_descriptor_indices = smp;
    command.quest_binding_id = binding_id;
  }
  dfn.vkCmdEndRendering(command_buffer);
  NdDrRestoreHooks(hooks);
  if (!recorded) return skip("replay-failed");
  // ---- readback: A side (the real target, the fog's output) and B (the twin), left then right.
  NativeSurfaceImage& real = *s.target_surface;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(real.layout, VK_IMAGE_ASPECT_COLOR_BIT);
  NdLaBarrier(dfn, command_buffer, real.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, real.layout,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sync.stages, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_READ_BIT);
  NdLaBarrier(dfn, command_buffer, s.twin.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  s.eyes = 0;
  for (uint32_t eye = 0; eye < 2; ++eye) {
    const VkImage images[2] = {real.resource.image, s.twin.image};
    bool ok = true;
    for (uint32_t side = 0; side < 2 && ok; ++side) {
      VkImage image = images[side];
      uint32_t layer = 0;
#if REX_PLATFORM_ANDROID
      if (eye == 1) image = quest_stereo::RightEye(images[side], &layer);
#else
      if (eye == 1) image = VK_NULL_HANDLE;
#endif
      if (!image) {
        ok = false;
        break;
      }
      VkBufferImageCopy copy{};
      copy.bufferOffset = (eye * 2 + side) * s.part;
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
      copy.imageExtent = {s.width, s.height, 1};
      dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.readback.buffer, 1,
                                 &copy);
    }
    if (ok) s.eyes |= 1u << eye;
  }
  NdLaBarrier(dfn, command_buffer, real.resource.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              real.layout, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, sync.stages, sync.access);
  s.twin.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                           nullptr, 0, nullptr);
  s.pending = s.eyes != 0;
  s.pending_slot = active_frame_slot_ & 1u;
  s.pending_frame = uint32_t(s.latch_count);
  s.pending_latch = s.latch_count;
  s.pending_alt = s.alt;
  s.pending_neg = s.neg;
  s.pending_bits = s.bits;
  s.pending_xfog2 = s.sample_xfog2;
  s.pending_edge = s.edge;
  s.pending_post = s.post;
  if (!s.pending) skip("no-eyes");
}

// nd_vrs_post.inc VrsPostBegun: the fog's scope just began with the post rate map.
void Gta4NativeGraphicsSystem::NdFogNotePostFov(int level, float inner, uint32_t texel, uint32_t width,
                                                uint32_t height) {
  if (!nd_fog_) return;
  NdFogPostDisc& p = nd_fog_->post;
  p.level = level;
  p.inner = inner;
  p.texel = texel;
  p.width = width;
  p.height = height;
  p.outside = false;
}

// RecordNativeFrame end: a fog never reached / a V never reached.
void Gta4NativeGraphicsSystem::NdFogEndFrame() {
  NdFogState& s = *nd_fog_;
  if (s.frame_planned && s.mode == NdFogState::Mode::kWarm && nd_fog_warm_) {
    // (the fog was not drawn: the warm frame is repeated)
    nd_fog_warm_ = nullptr;
  }
  if (s.phase == NdFogState::Phase::kSeeded)
    NdLog(fmt::format("nd-fog-oracle-skip f={} reason=no-v", s.latch_count));
  if (nd_fog_trip_open_) {
    // (T0 written, the fog's scope never ended through end_rendering: the pair is dropped)
    nd_fog_trip_open_ = false;
    ++s.win.trip_lost;
  }
  s.timed = false;
  s.phase = NdFogState::Phase::kIdle;
  nd_fog_v_ = SIZE_MAX;
  nd_fog_cmd_ = nd_fog_warm_ = nullptr;
  nd_fog_s2_ = nd_fog_at_ = nullptr;
  s.frame_planned = false;
  s.draw_cb = VK_NULL_HANDLE;  // (F1-edge)
  s.draw_variant = s.live_variant;
}

// After the slot fence: the comparison of the pending sample, per eye.
void Gta4NativeGraphicsSystem::NdFogOnSlotCompleted(uint32_t slot) {
  if (!nd_fog_) [[likely]] return;
  NdFogState& s = *nd_fog_;
  // F1 safety trip: the fog scope's GPU time of the frame recorded into `slot`.
  if (slot < 2 && s.trip_ready[slot] && s.trip_pool) [[unlikely]] {
    s.trip_ready[slot] = 0;
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
    uint64_t ts[2] = {};
    if (vulkan_device->functions().vkGetQueryPoolResults(vulkan_device->device(), s.trip_pool, slot * 2, 2,
                                                         sizeof(ts), ts, sizeof(uint64_t),
                                                         VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
      const uint64_t ns = uint64_t(double((ts[1] - ts[0]) & s.trip_mask) * s.trip_tick_ns);
      ++s.win.timed;
      s.win.gpu_sum_ns += ns;
      s.win.gpu_max_ns = std::max(s.win.gpu_max_ns, ns);
      if (ns > kNdFogTripNs && !s.tripped) {
        s.tripped = true;
        NdLog(fmt::format("nd-fog TRIPPED: the fog's scope took {:.2f} ms of GPU in one frame (L + R; L only with "
                          "stereo_async 1) > {:.1f} ms "
                          "-> gta4_quest_nd_fog off for this session",
                          ns * 1e-6, kNdFogTripNs * 1e-6));
      }
    } else {
      ++s.win.trip_lost;
    }
  }
  if (!s.pending || slot != s.pending_slot || s.latch_count == s.pending_latch || !s.readback.mapping) {
    if (s.pending && s.latch_count - s.pending_latch > 8) {
      s.pending = false;
      NdLog(fmt::format("nd-fog-oracle-skip f={} reason=lost", s.pending_frame));
    }
    return;
  }
  s.pending = false;
  // (a post-foveated fog whose target is not the readback's size cannot be split into its 1x1 disc and coarse
  // rest - the sample is skipped, never compared over every pixel against a coarse fog.)
  if (!NdFogPostDiscFits(s.pending_post, s.width, s.height)) [[unlikely]] {
    NdLog(fmt::format("nd-fog-oracle-skip f={} reason=post-size post={} disc={}x{} readback={}x{}", s.pending_frame,
                      s.pending_post.level, s.pending_post.width, s.pending_post.height, s.width, s.height));
    return;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  if (!s.readback_coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = s.readback.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  ++s.samples;
  // (the labels of the frame the sample was taken in, not the cvars' values now)
  const uint32_t p_alt = s.pending_alt, p_neg = s.pending_neg, p_bits = s.pending_bits;
  const bool p_xfog2 = s.pending_xfog2;
  NdFogRect tol_windows[2]{};  // (nd-tol: the compared window per eye, for the worker below)
  // (alt 3 interior: the band's new specials per eye fail the TOL line too)
  const bool p_interior = !p_xfog2 && p_alt == kNdFogAltInterior;
  uint64_t strip_new_specials[2] = {0, 0};
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(s.eyes & (1u << eye))) {
      NdLog(fmt::format("nd-fog-oracle n={} f={} kind={} alt={} eye={} verdict=INVALID note=no-twin", s.samples,
                        s.pending_frame, p_xfog2 ? "xfog2" : "ofog", NdFogAltName(p_alt, p_xfog2),
                        eye ? "R" : "L"));
      if (!p_xfog2)
        NdLog(fmt::format("nd-tol-oracle layer=L1 item=fog alt={} neg={} role={} bits=0x{:X} n={} f={} eye={} "
                          "verdict=INCONCLUSIVE note=no-twin",
                          NdFogAltName(p_alt, false), p_neg, NdTolRoleName(NdFogTolRole(p_alt, p_neg)), p_bits,
                          s.samples, s.pending_frame, eye ? "R" : "L"));
      continue;
    }
    const uint8_t* a = s.readback.mapping + (eye * 2) * s.part;
    const uint8_t* b = a + s.part;
    const VkRect2D& r = s.eye_rect[eye];
    NdFogRect window;
    if (s.windowed) {
      window.x0 = uint32_t(std::max(0, r.offset.x));
      window.y0 = uint32_t(std::max(0, r.offset.y));
      window.x1 = window.x0 + r.extent.width;
      window.y1 = window.y0 + r.extent.height;
    }
    // (alt 3 interior: the window narrowed on its clamped sides; the band checked on its own below)
    const NdFogRect compared = p_interior ? NdFogInteriorRect(window, s.width, s.height) : window;
    // (a post-foveated fog is compared inside the 1x1 disc only; its size is the readback's, see above)
    const NdFogPostDisc disc = s.pending_post;
    const NdFogDiff d = disc.level ? NdFogCompareIf(a, b, s.width, s.height, size_t(s.width) * 8, compared, disc)
                                   : NdFogCompare(a, b, s.width, s.height, size_t(s.width) * 8, compared);
    const std::string bbox = d.win_diff ? fmt::format("{},{},{},{}", d.bx0, d.by0, d.bx1, d.by1) : std::string("-");
    const std::string first = d.first_x >= 0 ? fmt::format("{},{}", d.first_x, d.first_y) : std::string("-");
    std::string tail;
    const char* verdict = NdFogVerdict(p_alt, p_xfog2, d, s.windowed);
    if (p_interior) {
      const NdFogStrip st = NdFogStripCompare(a, b, s.width, s.height, size_t(s.width) * 8, window, compared);
      strip_new_specials[eye] = st.new_specials;
      if (st.new_specials && std::strcmp(verdict, "exact") == 0) verdict = "DIFF";
      tail = fmt::format(" clamp={} interior={},{},{},{} strip_px={} strip_diff={} strip_new_specials={} strip_bbox={}",
                         s.pending_edge ? 1 : 0, compared.x0, compared.y0, compared.x1, compared.y1, st.px, st.diff,
                         st.new_specials,
                         st.diff ? fmt::format("{},{},{},{}", st.bx0, st.by0, st.bx1, st.by1) : std::string("-"));
    }
    if (disc.level) tail += fmt::format(" post={} disc_r={:.2f}", disc.level, disc.inner);
    NdLog(fmt::format("nd-fog-oracle n={} f={} kind={} alt={} eye={} vrs={} fov={} win={} px={} win_px={} "
                      "win_diff={} full_diff={} first={} bbox={} verdict={}",
                      s.samples, s.pending_frame, p_xfog2 ? "xfog2" : "ofog",
                      NdFogAltName(p_alt, p_xfog2), eye ? "R" : "L", s.vrs, s.foveated ? 1 : 0,
                      s.windowed ? 1 : 0, d.px, d.win_px, d.win_diff, d.full_diff, first, bbox,
                      verdict) +
          tail);
    if (!p_xfog2) tol_windows[eye] = compared;
  }
  // nd-tol L1: the same pairs under the tolerance oracle (new lines; the exact lines above are unchanged). a
  // = the fog's real output, b = B (today's path for cross). The statistics cost ~20 ns per differing pixel
  // on the host (two eyes of 1440 x 1488: tens of ms on the headset), so they run on a worker thread over
  // the mapped readback; NdFogBefore refuses a new sample ("tol-busy") until it has finished, so the buffer
  // is not rewritten underneath it.
  if (!p_xfog2 && (s.eyes & 3u)) {
    if (s.tol_thread.joinable()) s.tol_thread.join();  // (finished: tol_busy was false for this sample)
    s.tol_busy.store(true, std::memory_order_release);
    const uint8_t* base = s.readback.mapping;
    const VkDeviceSize part = s.part;
    const uint32_t width = s.width, height = s.height, eyes = s.eyes, alt = p_alt, neg = p_neg, bits = p_bits,
                   vrs = s.vrs, frame = s.pending_frame;
    const uint64_t sample = s.samples;
    const bool foveated = s.foveated, windowed = s.windowed;
    const uint64_t new_specials[2] = {strip_new_specials[0], strip_new_specials[1]};
    // A post-foveated fog (gta4_quest_vrs_post bit 2) - the verdict over the 1x1 disc (unchanged there), the coarse
    // rest on its own nd-tol-oracle-out line (no verdict).
    const NdFogPostDisc disc = s.pending_post;  // (its size is the readback's: checked above)
    std::atomic<bool>* busy = &s.tol_busy;
    s.tol_thread = std::thread([=] {
      for (uint32_t eye = 0; eye < 2; ++eye) {
        if (!(eyes & (1u << eye))) continue;
        const uint8_t* a = base + (eye * 2) * part;
        const uint8_t* b = a + part;
        const NdTolStats t = NdFogTolCompareDisc(a, b, width, height, size_t(width) * 8, tol_windows[eye], neg, disc);
        // (alt 3 interior - the TOL window is the interior; a new special in the band fails)
        const bool band_fail = new_specials[eye] != 0;
        NdLog(fmt::format("nd-tol-oracle layer=L1 item=fog alt={} neg={} role={} bits=0x{:X} n={} f={} eye={} vrs={} "
                          "fov={} win={} {} why={} diag={} verdict={}",
                          NdFogAltName(alt, false), neg, NdTolRoleName(NdFogTolRole(alt, neg)), bits, sample, frame,
                          eye ? "R" : "L", vrs, foveated ? 1 : 0, windowed ? 1 : 0, NdTolFields(t),
                          band_fail ? std::string("strip-specials") : NdTolWhyText(NdTolFailing(t)),
                          NdTolWhyText(NdTolDiagnostics(t)),
                          band_fail ? "TOL_FAIL" : NdTolVerdictName(NdFogTolVerdict(alt, neg, t))) +
              (disc.level ? fmt::format(" post={} disc_r={:.2f}", disc.level, disc.inner) : std::string()));
        if (disc.level) {  // (the coarse pixels, reported only)
          NdFogPostDisc out = disc;
          out.outside = true;
          const NdTolStats o =
              NdFogTolCompareDisc(a, b, width, height, size_t(width) * 8, tol_windows[eye], neg, out);
          NdLog(fmt::format("nd-tol-oracle-out layer=L1 item=fog alt={} n={} f={} eye={} post={} disc_r={:.2f} {}",
                            NdFogAltName(alt, false), sample, frame, eye ? "R" : "L", disc.level, disc.inner,
                            NdTolFields(o)));
        }
      }
      busy->store(false, std::memory_order_release);
    });
  }
}

// ---------------------------------------------------------------- log --
void Gta4NativeGraphicsSystem::NdFogLog() {
  NdFogState& s = *nd_fog_;
  NdFogState::Window& w = s.win;
  std::string why;
  for (size_t i = 0; i < w.why.size(); ++i)
    if (w.why[i]) why += fmt::format("{}{}:{}", why.empty() ? "" : ",", NdFogWhyName(NdFogWhy(i)), w.why[i]);
  NdLog(fmt::format("nd-fog/frame: n={} bits=0x{:X} probe=0x{:X} live={} dry={} warm={} xfog2={} gate=[{}] "
                    "swapped={} slow={} fold={} inplace={} unplanned={} not_point={} stage_changed={} "
                    "pipe_failed={} backend={} module={} no_key={} surface_mismatch={} border={} "
                    "variant_ready={} module_note={}",
                    w.frames, s.bits, s.probe, w.live, w.dry, w.warm, w.xfog2, why, w.swapped, w.slow, w.fold,
                    w.inplace, w.unplanned, w.not_point, w.stage_changed, w.pipe_failed, w.backend, w.module,
                    w.no_key, w.surface_mismatch, w.border, s.variant_ready ? 1 : 0, s.module_note) +
        // F1 (only while bit 4 is on or was timed: today's line is unchanged otherwise)
        ((s.bits & kNdFogLinear) || w.timed || s.tripped
             ? fmt::format(" f1: aniso={} multi_mip={} timed={} trip_lost={} gpu_mean_us={:.1f} gpu_max_us={:.1f} "
                           "tripped={}",
                           w.aniso, w.multi_mip, w.timed, w.trip_lost,
                           w.timed ? double(w.gpu_sum_ns) / w.timed * 1e-3 : 0.0, double(w.gpu_max_ns) * 1e-3,
                           s.tripped ? 1 : 0)
             : std::string()) +
        // F1-edge (only while bit 8 is on or counted: the line is unchanged otherwise)
        ((s.bits & kNdFogEdge) || w.edge_win || w.edge_open || w.edge_refused || w.edge_frames
             ? fmt::format(" edge: on={} frames={} win={} open={} refused={} untaped={} size={} ref_miss={} lod={}",
                           s.edge ? 1 : 0, w.edge_frames, w.edge_win, w.edge_open, w.edge_refused, w.edge_untaped,
                           w.edge_size, w.edge_ref_miss, w.edge_lod)
             : std::string()));
  if (w.r_frames) {
    NdLog(fmt::format("nd-fog/readers: frames={} safe={} no_t1={} hdr_between={} g823_between={} "
                      "write823_between={} r823_after_fog={} writes823_after={} r823_after_t1={} "
                      "hdr_attach_after={} hdr_alias_after={} hdr_resolves_after={} hdr_samples_after={}",
                      w.r_frames, w.r_safe, w.r_no_t1, w.hdr_between, w.g823_between, w.write823_between,
                      w.r823_after_fog, w.writes823_after, w.r823_after_t1, w.hdr_attach_after,
                      w.hdr_alias_after, w.hdr_resolves_after, w.hdr_samples_after));
  }
  w = NdFogState::Window{};
}

// Teardown: scratch images, readback buffer, fold modules.
void Gta4NativeGraphicsSystem::NdFogRelease() {
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (nd_fog_) {
    NdFogState& s = *nd_fog_;
    if (s.tol_thread.joinable()) s.tol_thread.join();  // (nd-tol: it reads the readback mapping)
    nd_dr::DestroyImage(vulkan_device, s.twin);
    nd_dr::DestroyImage(vulkan_device, s.conv);
    if (s.readback.buffer) DestroyNativeUploadBuffer(s.readback);
    if (s.consume.buffer) DestroyNativeUploadBuffer(s.consume);
    s.readback = s.consume = NativeUploadBuffer{};
    if (s.trip_pool && vulkan_device)
      vulkan_device->functions().vkDestroyQueryPool(vulkan_device->device(), s.trip_pool, nullptr);
    s.trip_pool = VK_NULL_HANDLE;
  }
  NdFogShaderStore& store = NdFogStore();
  std::lock_guard lock(store.mutex);
  for (auto& [shader, e] : store.entries) {
    (void)shader;
    for (VkShaderModule& module : e.modules) {
      if (module && vulkan_device) vulkan_device->functions().vkDestroyShaderModule(vulkan_device->device(), module, nullptr);
      module = VK_NULL_HANDLE;
    }
    for (auto& set : e.edge_modules)  // (F1-edge)
      for (VkShaderModule& module : set) {
        if (module && vulkan_device) vulkan_device->functions().vkDestroyShaderModule(vulkan_device->device(), module, nullptr);
        module = VK_NULL_HANDLE;
      }
    e.edge_tried = {};
    e.edge = 0;
    for (VkShaderModule module : e.retired)
      if (module && vulkan_device) vulkan_device->functions().vkDestroyShaderModule(vulkan_device->device(), module, nullptr);
    e.retired.clear();
    e.tried = {};
    e.stage = -1;
    e.proven = false;
  }
  nd_fog_.reset();
  nd_fog_s2_ = nd_fog_walk_ = nd_fog_cmd_ = nd_fog_warm_ = nd_fog_at_ = nullptr;
  nd_fog_v_ = SIZE_MAX;
  nd_fog_trip_open_ = false;
}
