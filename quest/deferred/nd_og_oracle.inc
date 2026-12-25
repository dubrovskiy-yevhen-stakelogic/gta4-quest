// ============================================================================
// O-G oracle: the G-buffer recorded twice in one frame and compared bit for bit. Part of
// quest/deferred, included by graphics_system.cpp after nd_la.inc (inside namespace
// rex::graphics::gta4_native); the dual-record pieces are in nd_dual_record.inc, the comparison
// shader in shaders/nd_og_compare.comp (nd_og_compare_comp_spv.h,
// quest/tools/nd/build_og_shader.sh).
//
// Cvars (hot reload, all off by default; off costs one bool test per command):
//   gta4_quest_nd_og_oracle N        every N-th recorded frame takes one sample (0 = off)
//   gta4_quest_nd_og_oracle_alt A    the alternative path B: 0 identity control (B records
//                                    exactly what A recorded: must be exact, proves the harness),
//                                    1 C1a live variants (default; launch with
//                                    gta4_quest_nd_bda_fix=2), 2 A-full S9 blocks (nd_af_runs.inc:
//                                    members drawn from their GPU blocks; gta4_quest_nd_runs >= 1),
//                                    3 A-full S10 merged runs (nd_af_member.inc: the predicted runs
//                                    drawn merged from the blocks with the member pipelines, the
//                                    window records, firstInstance / k, NonUniform;
//                                    gta4_quest_nd_runs >= 1, gta4_quest_nd_af_layout=1),
//                                    4 LIVE ORACLE: A = the live path itself (gta4_quest_nd_runs 2:
//                                    merged runs into the real images), B = the old path (every
//                                    entry drawn alone, stock pipelines) into the twins -- the
//                                    acceptance oracle for default-on
//   gta4_quest_nd_og_oracle_flags    bit 0 dump the next sample (edge 0 -> 1, raw images in
//                                    <user folder>/nd_og_oracle), bit 1 left eye only, bit 2
//                                    dump the right eye instead of the left
//
// ON A SAMPLE FRAME (recorder thread):
//   latch   (NdOgLatch, after NdGeomLatch) the visible path is the reference A = today's path:
//           no C1a variant in either eye this frame (nd_geom_live_ false, the tape's right-eye
//           pipeline map off). nd_ exists so NdClassifyDraw can classify.
//   S       the first draw of the eye G-buffer (NdClassifyDraw == kNdClassGbuf, set
//           NdGbufTargetSet, RT0..RT2 + depth-stencil, width >= 1024, 1 sample) recorded inside
//           its open scope. The caller ends the scope; the real RT0..RT2 and depth-stencil are
//           copied whole into eye-size scratch twins (nd_dual_record.inc Seed; the tape repeats
//           the copies on the right eye's twins). The visible path then goes on as usual (the
//           scope re-begins with LOAD).
//   block   every following draw of the same G-buffer set and surfaces (as recorded: after the
//           superset borrow, merged indexed / UP runs as one entry with their count).
//   V       the first command outside the block (another target, a non-G-buffer draw, or any
//           non-draw command other than a phase marker). The caller ends the scope; B records
//           every entry again, in order, into scopes on the twins (a new scope whenever the
//           attachment set changes; LOAD / STORE, full eye area: the tape adds the eye window
//           and foveation as for any eye scope and replays it for the right eye), with the
//           alternative selected (NdOgAltBegin) and the ND per-draw hooks suspended. Then a
//           compute pass per eye compares RT0..RT2, depth and stencil of A (real images) with
//           B (twins): the left eye reads the images, the right eye their tape twins
//           (quest_stereo::NdTwinView); WDispatch flushes the queued right-eye replays first.
//   result  read after the slot fence (NdOgOnSlotCompleted).
// The visible image of a sample frame is today's (A); its fps / GPU times are not valid.
//
// PLUGGABLE ALTERNATIVE (NdOgAltBegin / NdOgAltEnd / NdOgAltDrawn): B records the entries
// through the renderer's own Record* functions; the alternative is whatever state those
// functions read: C1a (alt 1) = nd_geom_live_ with the variant frame forced on and eyes 3, so
// GetOrCreateDrawPipeline -> NdGeomDrawPipeline returns each draw's C1a variant pipeline in
// both eyes (stock while it compiles: counted as pending). A-full (alt 2, S9, nd_af_runs.inc):
// its begin plans the open run and arms NdAfRunsReplayDraw, so every member the title-order
// feed placed in a block draws from that block (block VB / IB', own constants, old pipeline);
// draws_variant counts them. S10 replaces this by merged runs on the member pipelines.
//
// LIVE ORACLE (alt 4; nd_af_member.inc g_nd_af_og_live): the roles swap. NdOgLatch marks the sample
// frame (g_nd_af_og_live), so NdAfMemberLatch keeps the live path on it and NdAfLiveDraw's R3
// old-path gate opens for it alone (R3 / R4 still take their old path on the sample frame, as on
// every O-G frame: the scopes are split at S and V). A = the visible frame with the live merged
// runs (window records written at record time, blocks looked up in the cache, live acceptance and
// cuts, the stereo tape's right-eye replay of the merged draws); B = the same entries recorded the
// old way into the twins (nd_dual_record.inc NdDrSuspendHooks turns nd_af_live_frame_ off for the
// replay: every member draws alone with its stock pipeline and constants). Exactness argument as
// below (1-3) with A and B swapped: same input (the seed at S), same draws in the same order, so a
// zero says the merged runs drew the same bits as the members drawn alone, both eyes. draws_variant
// = live members merged inside the block (between S and V; g_nd_af_live_members), live_segments =
// their segments. A diagnostic draw on the frame clears g_nd_af_og_live (NdOgCheck) and the sample
// is skipped (`diag`). Needs gta4_quest_nd_runs 2 (else skipped `live-needs-nd_runs-2`). No O-VS
// store draw on an O-G frame. af_run.sh step `live`. A block without a live merged run
// (`live-no-members`) or a frame whose live path was ended (`live-off`) is skipped (a vacuous
// zero); a live run issued during B (`live-in-b`) skips the sample (A and B the same path: blind);
// `nd-og live-coverage` (NdOgEndFrame) logs the sample frame's live members outside the checked
// block.
//
// WHY A ZERO IS EVIDENCE (exactness argument):
//  1. Same input: B starts from a whole-image copy of A's attachments taken at S, after the
//     scope's load ops (S is inside the open scope), in both eyes (the tape repeats the copy).
//     Every draw of the block samples only images the block does not write (a G-buffer draw
//     sampling RT0..2 / depth would be a feedback loop in A too; the identity control alt 0
//     would show it), constants / vertex / index data come from the frame's rings and caches,
//     which live until the end of the frame and are not written between S and V.
//  2. Same operations: the same commands in the same order with the same targets (formats,
//     masks, blend / depth / stencil state, viewport, scissor), merged runs as merged runs, the
//     same eye treatment (window, foveation, right-eye camera) because the tape treats the twin
//     scope exactly like the real one. Scope boundaries differ (A was split at S, B opens its
//     own scopes): LOAD / STORE of the attachments is lossless, and depth / stencil tests and
//     blending run per sample in primitive order whatever the bin grid.
//  3. Hence with alt 0 every bit of RT0..RT2, depth and stencil matches (the control); with
//     alt 1 the only difference is the pipeline's shader modules (nd_spirv_clean.h: the
//     BDA-hole loads replaced by the values they read), so a zero over a sample means the C1a
//     variants produced the same bits for every pixel of every draw they drew in it.
//  4. The comparison: RT0..RT2 (4-byte UNORM / SRGB) through texelFetch, whose fixed
//     conversion is injective; depth as float bits; stencil as the 8-bit value; the whole
//     image of each eye (window or not). Coverage is logged per sample (draws_variant) and
//     accumulated per eye (cum_variant): acceptance needs every sample exact, both eyes, day
//     and night, VRS 0, >= 3000 variant draws covered (quest/tools/nd/og_oracle.sh).
//  Blind spots: G-buffer draws outside the block (only the eye G-buffer scope is checked;
//  a multiview G-buffer is skipped), sample frames themselves (fps).
//
// Log (logcat GTA4ND):
//   nd-og on period=<N> alt=<name> flags=<f> / nd-og off
//   nd-og oracle n=<sample> f=<sample frame> eye=<L|R> alt=<name> px=<compared> diff_rt0= diff_rt1=
//     diff_rt2= diff_depth= diff_stencil= diff_any= first_diff=<x,y|-> first=<class:x,y;..>
//     bbox=<x0,y0,x1,y1|-> draws=<block draws> entries=<recorded heads> scopes=<B scopes>
//     draws_variant=<draws B drew with the alternative> lookups=<variant lookups> pending=
//     none= failed= vrs=<level> win=<0|1> cum_variant=<variant draws over exact samples, eye>
//     verdict=<exact|DIFF|INVALID (px != width * height: the dispatch did not cover the eye)>
//   nd-og oracle-skip f=<sample frame> reason=<..>
//   nd-og oracle-dump n=<sample> eye=<L|R> dir=<path>

namespace {
bool M28K1KeepsVariant();  // quest/m28/m28_k1.inc (included later): K1 value 2 keeps its variants
}  // namespace

#if __has_include("deferred/shaders/nd_og_compare_comp_spv.h")
#define ND_OG_HAVE_COMPARE 1
#else
#define ND_OG_HAVE_COMPARE 0
#endif

#include "deferred/nd_dual_record.inc"

REXCVAR_DEFINE_UINT32(gta4_quest_nd_og_oracle, 0, "GTA IV/Graphics/Native Renderer",
                      "O-G oracle: every N-th recorded frame the eye G-buffer is recorded a "
                      "second time with the alternative (gta4_quest_nd_og_oracle_alt) into scratch "
                      "twins and compared bit for bit with today's (RT0..RT2, depth, stencil, both "
                      "eyes); logcat GTA4ND nd-og. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_og_oracle_alt, 1, "GTA IV/Graphics/Native Renderer",
                      "O-G oracle alternative: 0 identity control (must be exact), 1 C1a "
                      "variants (gta4_quest_nd_bda_fix=2 at launch), 2 A-full S9 blocks (members "
                      "drawn from their blocks; needs gta4_quest_nd_runs >= 1), 3 A-full S10 merged "
                      "runs on the member pipelines (gta4_quest_nd_runs >= 1, nd_af_layout=1), 4 "
                      "live oracle: A = the live merged runs (gta4_quest_nd_runs 2), B = the old "
                      "path into the twins")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_nd_og_oracle_flags, 0, "GTA IV/Graphics/Native Renderer",
                      "O-G oracle: bit 0 dump the next sample (edge 0 -> 1; <user "
                      "folder>/nd_og_oracle), bit 1 left eye only, bit 2 dump the right eye")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr const char* kNdOgAltNames[5] = {"identity", "c1a", "afull", "afull3", "live"};
constexpr uint32_t kNdOgResultStride = 256;    // bytes per eye in the result buffer
constexpr uint32_t kNdOgConsumeOffset = 1024;  // 16-byte slots for the dead-skip texels
constexpr uint32_t kNdOgResultBytes = 64u << 10;
constexpr uint32_t kNdOgSamplers = 10;         // combined image samplers per set
inline const char* NdOgAltName(uint32_t alt) { return alt < 5 ? kNdOgAltNames[alt] : "?"; }
}  // namespace

// S2 (O-CL-G, quest/ndp/ndp_g_oracle.inc): the twins and compare objects of one dual-record pixel oracle, factored out
// of NdOgState unchanged (O-G derives from it, so every `o.rt` / `o.pipeline` of this file reads as before).
struct Gta4NativeGraphicsSystem::NdOgTwins {
  // Scratch twins of RT0..RT2 and the depth-stencil (eye size).
  nd_dr::Image rt[3], ds;
  bool failed = false;  // scratch creation failed: no more samples
  // Comparison objects (created on the first sample).
  bool compare_tried = false, compare_ok = false;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  std::array<VkDescriptorSet, 2> sets{};
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  NativeUploadBuffer result{};
  bool result_coherent = true;
  // Views of the real images for this sample: RT0..RT2, depth, stencil (destroyed after the
  // readback: the real VkImages may rotate between frames).
  std::array<VkImageView, 5> real_views{};
};
// One replay entry: a head the visible path recorded and its target (as recorded: after the superset borrow).
struct Gta4NativeGraphicsSystem::NdOgEntry {
  size_t index = 0;
  uint32_t count = 0;     // draws the visible path recorded with this head (0: none)
  bool recorded = false;
  NativeRenderingTarget target{};
};
// One image of the compare (real or twin) and the layout / sync it came from (NdOgCompareDispatch -> Restore).
struct Gta4NativeGraphicsSystem::NdOgImg {
  VkImage image;
  VkImageAspectFlags aspect;
  VkImageLayout from;
  VkPipelineStageFlags stages;
  VkAccessFlags access;
};
// What NdOgReplayEntries recorded.
struct Gta4NativeGraphicsSystem::NdOgReplay {
  uint32_t heads = 0, draws = 0, draws_variant = 0, failed = 0, scopes = 0;
};

struct Gta4NativeGraphicsSystem::NdOgState : Gta4NativeGraphicsSystem::NdOgTwins {
  bool active = false;
  uint64_t latch_count = 0, counter = 0, samples = 0;
  // Dump (flag bit 0): one eye's ten images, host buffer allocated for the one sample.
  NativeUploadBuffer dump{};
  bool dump_coherent = true;
  bool dump_pending = false;
  uint32_t dump_eye = 0, dump_edge = 0;
  uint64_t dump_off[10] = {}, dump_bytes[10] = {};
  // This frame.
  enum class Phase : uint8_t { kIdle, kArmed, kInBlock, kDone } phase = Phase::kIdle;
  uint32_t alt = 1;
  int set = -1;
  NativeSurfaceImage* real_rt[3] = {};
  NativeSurfaceImage* real_ds = nullptr;
  uint32_t scope_bits = 0;
  using Entry = NdOgEntry;
  std::vector<Entry> entries;
  // C1a: the variant frame / eyes of nd_geom_ around the replay.
  bool saved_variant_frame = false;
  uint32_t saved_eyes = 3;
  // Pending readback.
  bool pending = false;
  uint32_t pending_slot = 0, pending_frame = 0;
  uint64_t pending_latch = 0;
  uint32_t eyes = 0;  // bit 0 left, bit 1 right compared
  uint32_t px_expected = 0;  // pixels each eye's dispatch must have compared
  bool win = false;
  uint32_t draws = 0, draws_variant = 0, heads = 0, scopes = 0;
  uint64_t lookups = 0, variant_lookups = 0, pending_lookups = 0, none_lookups = 0,
           failed_lookups = 0;
  std::string right_note;
  uint64_t cum_variant[2] = {}, exact_samples[2] = {}, diff_samples[2] = {};
  // Live oracle (alt 4): g_nd_af_live_members / _segments at S; the block's live segments.
  uint64_t live_members_at_s = 0, live_segments_at_s = 0;
  uint32_t live_segments = 0;
  // (coverage): g_nd_af_live_members at the sample frame's latch and the block's live members
  // (UINT64_MAX: no V on this frame); NdOgEndFrame logs the frame's live members outside the
  // checked block (the oracle checks ONE block per sample frame).
  uint64_t live_members_at_latch = 0, live_block_members = UINT64_MAX;
};

// ---------------------------------------------------------------- frame --
// NdLatch, after NdGeomLatch. True: this is a sample frame (NdClassifyDraw needs nd_).
bool Gta4NativeGraphicsSystem::NdOgLatch() {
  nd_og_frame_ = false;
  g_nd_af_og_live = false;  // Set below for an alt 4 sample frame
  const uint32_t period = REXCVAR_GET(gta4_quest_nd_og_oracle);
  if (!period) [[likely]] {
    if (nd_og_ && nd_og_->active) {
      nd_og_->active = false;
      NdLog("nd-og off");
    }
    return false;
  }
  if (!nd_og_) nd_og_ = std::make_shared<NdOgState>();
  NdOgState& o = *nd_og_;
  ++o.latch_count;
  o.phase = NdOgState::Phase::kIdle;
  const uint32_t alt = std::min<uint32_t>(REXCVAR_GET(gta4_quest_nd_og_oracle_alt), 4);
  const uint32_t flags = REXCVAR_GET(gta4_quest_nd_og_oracle_flags);
  if (!o.active) {
    o.active = true;
    NdLog(fmt::format("nd-og on period={} alt={} flags={:#x}{}", period, NdOgAltName(alt), flags,
                      alt == 1 && NdBdaFixMode() != 2 && !M28K1KeepsVariant()
                          ? " (no variants: launch with gta4_quest_nd_bda_fix=2 or gta4_quest_k1_* 2)"
                                                      : ""));
  }
  if (o.pending && o.latch_count - o.pending_latch > 8) {  // the slot never completed
    o.pending = false;
    o.dump_pending = false;
    NdOgDropSampleViews();
    if (o.dump.buffer) DestroyNativeUploadBuffer(o.dump);  // (8 frames later: not in flight)
    o.dump = NativeUploadBuffer{};
    NdLog(fmt::format("nd-og oracle-skip f={} reason=lost", o.pending_frame));
  }
  // C1a lookups (NdGeomDrawPipeline) keep their state in nd_geom_; with gta4_quest_nd_bda_live
  // 0 nothing advances its frame clock (retries, give-up), so the oracle does.
  if (!nd_geom_) nd_geom_ = std::make_shared<NdGeomState>();
  if (!nd_geom_->mode) ++nd_geom_->frame;
  if (o.failed || o.pending || ++o.counter % period != 0) return false;
  nd_og_frame_ = true;
  o.phase = NdOgState::Phase::kArmed;
  o.alt = alt;
  o.set = -1;
  o.real_rt[0] = o.real_rt[1] = o.real_rt[2] = nullptr;
  o.real_ds = nullptr;
  o.entries.clear();
  o.live_segments = 0;
  o.live_members_at_latch = g_nd_af_live_members;
  o.live_block_members = UINT64_MAX;
  // Live oracle: A is the live path on this frame (NdAfMemberLatch runs after this latch).
  g_nd_af_og_live = alt == 4;
  // The reference is today's path: no C1a variant in either eye on this frame.
  nd_geom_live_ = false;
  if (nd_geom_->eye_map_on) {
    quest_stereo::NdEnableEyePipelines(false);
    nd_geom_->eye_map_on = false;  // NdGeomLatch re-enables it next frame if armed
  }
  return true;
}

// NdEndFrame.
void Gta4NativeGraphicsSystem::NdOgEndFrame() {
  g_nd_af_og_live = false;
  if (!nd_og_frame_) [[likely]] return;
  nd_og_frame_ = false;
  NdOgState& o = *nd_og_;
  // (coverage of the live oracle): every live run of the frame was issued by now (the record
  // loop's last flush); members merged outside the checked block are not compared.
  if (o.alt == 4 && o.live_block_members != UINT64_MAX) {
    const uint64_t frame_members = g_nd_af_live_members - o.live_members_at_latch;
    NdLog(fmt::format("nd-og live-coverage f={} block_members={} frame_members={} outside={}", o.counter,
                      o.live_block_members, frame_members,
                      frame_members - std::min(frame_members, o.live_block_members)));
  }
  o.live_block_members = UINT64_MAX;
  if (o.phase == NdOgState::Phase::kArmed || o.phase == NdOgState::Phase::kInBlock)
    NdLog(fmt::format("nd-og oracle-skip f={} reason={}", o.counter,
                      o.phase == NdOgState::Phase::kArmed ? "no-block" : "open-block"));
  o.phase = NdOgState::Phase::kIdle;
  o.entries.clear();
}

// ---------------------------------------------------------------- block --
// due: 0 nothing, 1 S (seed before this draw), 2 V (replay + compare before this command).
// target: the draw's target as recorded (after the superset borrow); null for a non-draw.
uint32_t Gta4NativeGraphicsSystem::NdOgCheck(VkCommandBuffer command_buffer,
                                             const NativeCommand& command,
                                             const NativeRenderingTarget* target,
                                             size_t command_index, bool in_scope, bool diag) {
  NdOgState& o = *nd_og_;
  using Phase = NdOgState::Phase;
  // Live oracle: a diagnostic draw ends the live path on this frame (no new run opens; the
  // sample is skipped `diag` at S / in the block).
  if (diag && g_nd_af_og_live) g_nd_af_og_live = false;
  const auto skip = [&](const char* reason) {
    o.phase = Phase::kDone;
    o.entries.clear();
    NdLog(fmt::format("nd-og oracle-skip f={} reason={}", o.counter, reason));
    return 0u;
  };
  const auto entry = [&] {
    NdOgState::Entry& e = o.entries.emplace_back();
    e.index = command_index;
    e.target = *target;
  };
  if (o.phase == Phase::kArmed) {
    if (!target || !nd_) return 0;
    if (NdClassifyDraw(command, *target) != kNdClassGbuf) return 0;
    // The eye G-buffer with all of RT0..RT2 bound (a depth-only or partial draw first: wait).
    if (target->color_attachment_mask != 0x7u || target->width < 1024 || target->is_reflection ||
        target->uses_presenter || target->samples != VK_SAMPLE_COUNT_1_BIT ||
        !target->depth_stencil_attachment_active || !target->depth_surface ||
        !(target->depth_surface->aspect & VK_IMAGE_ASPECT_STENCIL_BIT))
      return 0;
    if (!in_scope) return 0;  // the scope is not open yet: its load ops are still to run
    if (diag) return skip("diag");
    // The R7 / E9 / E8 probes change how G-buffer draws are recorded on the visible path (zero
    // buffers, index caps, skipped run members, per-eye culled draws): A would not be today's.
    if (nd_r7_frame_ || nd_e9_frame_ || nd_cull_frame_) return skip("probe-frame");
    if (target->temporal_motion || target->temporal_reactive || target->temporal_jitter)
      return skip("temporal");
    for (uint32_t k = 0; k < 3; ++k) {
      if (!target->color_surfaces[k] || !NdIsGbufColorFormat(target->color_surfaces[k]->format))
        return skip("rt-format");
    }
    // The twins are created in the surfaces' formats and B renders through views in them: A must
    // render through views of the same formats (no reinterpreting view: the pipeline's
    // attachment formats and the stored bits would differ).
    for (uint32_t k = 0; k < 3; ++k) {
      if (target->color_formats[k] != target->color_surfaces[k]->format)
        return skip("view-format");
    }
    if (target->depth_format != target->depth_surface->format) return skip("view-format");
#if REX_PLATFORM_ANDROID
    o.scope_bits = quest_stereo::NdScopeInfo(command_buffer);  // the G-buffer scope is open
    if (o.scope_bits & kNdScopeMultiview) return skip("multiview");
    if (o.scope_bits & kNdScopeDead) return skip("dead-scope");
#else
    (void)command_buffer;
    o.scope_bits = 0;
#endif
    o.set = NdGbufTargetSet(*target, false);
    for (uint32_t k = 0; k < 3; ++k) o.real_rt[k] = target->color_surfaces[k];
    o.real_ds = target->depth_surface;
    o.entries.clear();
    entry();
    o.phase = Phase::kInBlock;
    return 1;
  }
  if (o.phase != Phase::kInBlock) return 0;
  if (target) {
    bool member = target->depth_stencil_attachment_active && target->depth_surface == o.real_ds &&
                  !target->temporal_motion && !target->temporal_reactive &&
                  !target->temporal_jitter && target->samples == VK_SAMPLE_COUNT_1_BIT &&
                  target->width == o.real_ds->width && target->height == o.real_ds->height &&
                  target->depth_format == o.real_ds->format &&
                  NdClassifyDraw(command, *target) == kNdClassGbuf &&
                  NdGbufTargetSet(*target, false) == o.set;
    for (uint32_t i = 0; member && i < kRenderTargetCount; ++i) {
      if (!(target->color_attachment_mask & (1u << i))) continue;
      member = i < 3 && target->color_surfaces[i] == o.real_rt[i] &&
               target->color_formats[i] == o.real_rt[i]->format;
    }
    if (member) {
      if (diag) return skip("diag");
      entry();
      return 0;
    }
  }
  // V: this command is outside the block.
  o.phase = Phase::kDone;
  return o.entries.empty() ? 0u : 2u;
}

// What the visible path recorded for the entry's head (nd_after_draw).
void Gta4NativeGraphicsSystem::NdOgAfterDraw(size_t command_index, size_t count, bool recorded) {
  NdOgState& o = *nd_og_;
  if (o.phase != NdOgState::Phase::kInBlock || o.entries.empty() ||
      o.entries.back().index != command_index)
    return;
  o.entries.back().count = uint32_t(count);
  o.entries.back().recorded = recorded;
}

// Scratch twins matching the real images, and the result buffer. (S2: on the twins `o` of any oracle; the log lines
// of O-G are unchanged: `to` = {"nd-og oracle", NdLog}.)
bool Gta4NativeGraphicsSystem::NdOgEnsure(NdOgTwins& o, NativeSurfaceImage* const real_rt[3],
                                          NativeSurfaceImage* real_ds, const NdOgLogTo& to) {
  const auto log = [&](const std::string& what) { to.fn(fmt::format("{}: {}", to.tag, what)); };
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const uint32_t w = real_ds->width, h = real_ds->height;
  const VkImageAspectFlags ds_aspect =
      real_ds->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  bool match = o.ds.image && o.ds.width == w && o.ds.height == h && o.ds.format == real_ds->format &&
               o.ds.aspect == ds_aspect;
  for (uint32_t k = 0; match && k < 3; ++k) {
    match = o.rt[k].image && o.rt[k].format == real_rt[k]->format &&
            real_rt[k]->width == w && real_rt[k]->height == h;
  }
  if (!match) {
    for (nd_dr::Image& image : o.rt) nd_dr::DestroyImage(vulkan_device, image);
    nd_dr::DestroyImage(vulkan_device, o.ds);
    for (uint32_t k = 0; k < 3; ++k) {
      if (real_rt[k]->width != w || real_rt[k]->height != h) return false;  // not one eye size
    }
    bool ok = nd_dr::CreateImage(vulkan_device, real_ds->format, ds_aspect, w, h, o.ds);
    for (uint32_t k = 0; ok && k < 3; ++k)
      ok = nd_dr::CreateImage(vulkan_device, real_rt[k]->format, VK_IMAGE_ASPECT_COLOR_BIT, w, h,
                              o.rt[k]);
    if (!ok) {
      for (nd_dr::Image& image : o.rt) nd_dr::DestroyImage(vulkan_device, image);
      nd_dr::DestroyImage(vulkan_device, o.ds);
      o.failed = true;
      log("scratch image creation failed (oracle off)");
      return false;
    }
    log(fmt::format("scratch twins {}x{} rt={}/{}/{} ds={}", w, h,
                      uint32_t(o.rt[0].format), uint32_t(o.rt[1].format), uint32_t(o.rt[2].format),
                      uint32_t(o.ds.format)));
  }
  if (!o.result.buffer) {
    if (!CreateNativeUploadBuffer(kNdOgResultBytes, o.result, true)) {
      o.result = NativeUploadBuffer{};
      return false;
    }
    o.result_coherent =
        (vulkan_device->memory_types().host_coherent & (1u << o.result.memory_type)) != 0;
  }
  return true;
}

// S (the caller ended the G-buffer scope): consume, then seed the twins.
void Gta4NativeGraphicsSystem::NdOgS(VkCommandBuffer command_buffer) {
  NdOgState& o = *nd_og_;
  const auto skip = [&](const char* reason) {
    o.phase = NdOgState::Phase::kDone;
    o.entries.clear();
    NdLog(fmt::format("nd-og oracle-skip f={} reason={}", o.counter, reason));
  };
  if (const char* why = NdOgSeedTwins(command_buffer, o, o.real_rt, o.real_ds, {"nd-og oracle", &NdLog}))
    return skip(why);
  // Live oracle: the live members merged before S are not in the block. (S2: read after the seed's commands
  // instead of between the consumes and the copies -- CPU values, which recording copies does not move.)
  o.live_members_at_s = g_nd_af_live_members;
  o.live_segments_at_s = g_nd_af_live_segments;
}

// S2 (factored from NdOgS unchanged; O-G and O-CL-G): the real RT0..RT2 + depth-stencil -> the twins `o`, after a
// consume of each twin. Null: seeded; else the skip reason ("objects": a real image missing / undefined; "scratch").
const char* Gta4NativeGraphicsSystem::NdOgSeedTwins(VkCommandBuffer command_buffer, NdOgTwins& o,
                                                    NativeSurfaceImage* const real_rt[3], NativeSurfaceImage* real_ds,
                                                    const NdOgLogTo& to) {
  // [og-factor seed]
  if (!real_ds || real_ds->layout == VK_IMAGE_LAYOUT_UNDEFINED) return "objects";
  for (uint32_t k = 0; k < 3; ++k) {
    if (!real_rt[k] || real_rt[k]->layout == VK_IMAGE_LAYOUT_UNDEFINED) return "objects";
  }
  if (!NdOgEnsure(o, real_rt, real_ds, to)) return "scratch";
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  // Dead skip: consume each twin first (a twin used only every N-th frame would otherwise
  // turn idle and its seed copy be skipped).
  for (uint32_t k = 0; k < 3; ++k)
    nd_dr::ConsumeTexel(dfn, command_buffer, o.rt[k], o.result.buffer, kNdOgConsumeOffset + 16 * k);
  nd_dr::ConsumeTexel(dfn, command_buffer, o.ds, o.result.buffer, kNdOgConsumeOffset + 48);
  for (uint32_t k = 0; k < 3; ++k) {
    NativeSurfaceImage& real = *real_rt[k];
    const NativeImageLayoutSynchronization sync =
        ImageLayoutSynchronization(real.layout, VK_IMAGE_ASPECT_COLOR_BIT);
    nd_dr::Seed(dfn, command_buffer, real.resource.image, real.layout, sync.stages, sync.access,
                VK_IMAGE_ASPECT_COLOR_BIT, o.rt[k]);
  }
  const NativeImageLayoutSynchronization ds_sync =
      ImageLayoutSynchronization(real_ds->layout, o.ds.aspect);
  nd_dr::Seed(dfn, command_buffer, real_ds->resource.image, real_ds->layout, ds_sync.stages,
              ds_sync.access, o.ds.aspect, o.ds);
  // [og-factor seed end]
  return nullptr;
}

// ------------------------------------------------------------ alternative --
bool Gta4NativeGraphicsSystem::NdOgAltBegin(uint32_t alt, const char** why) {
  NdOgState& o = *nd_og_;
  switch (alt) {
    case 0:  // identity control: B records what A recorded
      return true;
    case 1: {  // C1a: every draw with a ready variant draws it, in both eyes
      if (!nd_geom_) {
        *why = "c1a-state";
        return false;
      }
      // The variant slot holds the C1a variants (gta4_quest_nd_bda_fix 2) or the K1 variants
      // (gta4_quest_k1_* 2, m28_k1.inc; refused while bda_fix is 2): either way B draws the variant.
      if (NdBdaFixMode() != 2 && !M28K1KeepsVariant()) {
        *why = "c1a-needs-bda_fix=2-or-k1=2";
        return false;
      }
      NdGeomState& g = *nd_geom_;
      o.saved_variant_frame = g.variant_frame;
      o.saved_eyes = g.eyes;
      g.variant_frame = true;
      g.eyes = 3;  // the variant itself, no right-eye map (off on a sample frame)
      nd_geom_live_ = true;
      return true;
    }
    case 2:
      // A-full S9 (nd_af_runs.inc): every member the title-order feed placed in a block draws
      // from its block (old pipeline, own constants).
      return NdAfRunsOgBegin(why);
    case 3:
      // A-full S10 (nd_af_member.inc): the predicted runs merged on the member pipelines (the
      // live path's machinery with the feed's block positions).
      return NdAfMemberOgBegin(why);
    default:
      // Live oracle: A (the visible frame) took the live path; B = the old path, which
      // NdDrSuspendHooks (nd_dual_record.inc) gives the replay by turning the live path off.
      if (!nd_af_live_frame_) {
        *why = "live-needs-nd_runs-2";
        return false;
      }
      // the live path was ended on this frame (a diagnostic draw, NdOgCheck; a frame-level
      // old-path reason, NdAfLiveDraw): A holds no merged run -- a vacuous zero.
      if (!g_nd_af_og_live) {
        *why = "live-off";
        return false;
      }
      if (nd_af_live_open_) {  // never: the caller's end of the scope issued the open run
        *why = "live-run-open";
        return false;
      }
      return true;
  }
}

void Gta4NativeGraphicsSystem::NdOgAltEnd(uint32_t alt) {
  NdOgState& o = *nd_og_;
  if (alt == 1 && nd_geom_) {
    nd_geom_->variant_frame = o.saved_variant_frame;
    nd_geom_->eyes = o.saved_eyes;
    nd_geom_override_ = 0;
  }
  if (alt == 2) NdAfRunsOgEnd();
  if (alt == 3) NdAfMemberOgEnd();
  nd_geom_live_ = false;  // a sample frame draws today's pipelines
}

// Draws (pipeline lookups) that took the alternative so far this frame.
uint64_t Gta4NativeGraphicsSystem::NdOgAltDrawn(uint32_t alt) const {
  if (alt == 2) return nd_af_replay_draws_;
  if (alt == 3) return nd_af_replay3_draws_;
  return alt == 1 && nd_geom_ ? nd_geom_->cur.variant : 0;
}

// ---------------------------------------------------------------- compare --
bool Gta4NativeGraphicsSystem::NdOgEnsureCompare(NdOgTwins& o, const NdOgLogTo& to) {
  const auto log = [&](const std::string& what) { to.fn(fmt::format("{}: {}", to.tag, what)); };
  if (o.compare_tried) return o.compare_ok;
  o.compare_tried = true;
  const auto refuse = [&](const char* why) {
    log(fmt::format("compare objects refused: {} (oracle off)", why));
    o.failed = true;
    return false;
  };
#if !ND_OG_HAVE_COMPARE
  return refuse("nd_og_compare_comp_spv.h missing (run quest/tools/nd/build_og_shader.sh)");
#else
  if (!::quest_nd::kNdOgCompareSpvValid) return refuse("nd_og_compare_comp_spv.h placeholder");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  std::array<VkDescriptorSetLayoutBinding, 7> bindings{};
  const uint32_t counts[7] = {3, 3, 1, 1, 1, 1, 1};
  for (uint32_t b = 0; b < 7; ++b) {
    bindings[b].binding = b;
    bindings[b].descriptorType = b == 6 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
                                        : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[b].descriptorCount = counts[b];
    bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = uint32_t(bindings.size());
  set_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &o.set_layout) != VK_SUCCESS)
    return refuse("descriptor set layout");
  const VkDescriptorPoolSize sizes[2] = {
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kNdOgSamplers},
      {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 2;
  pool_info.poolSizeCount = 2;
  pool_info.pPoolSizes = sizes;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &o.pool) != VK_SUCCESS)
    return refuse("descriptor pool");
  const std::array<VkDescriptorSetLayout, 2> layouts{o.set_layout, o.set_layout};
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = o.pool;
  allocate.descriptorSetCount = 2;
  allocate.pSetLayouts = layouts.data();
  if (dfn.vkAllocateDescriptorSets(device, &allocate, o.sets.data()) != VK_SUCCESS)
    return refuse("descriptor sets");
  VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &o.set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (dfn.vkCreatePipelineLayout(device, &layout_info, nullptr, &o.pipeline_layout) != VK_SUCCESS)
    return refuse("pipeline layout");
  VkSamplerCreateInfo sampler_info{};
  sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_NEAREST;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW =
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = 0.0f;
  if (dfn.vkCreateSampler(device, &sampler_info, nullptr, &o.sampler) != VK_SUCCESS)
    return refuse("sampler");
  const VkShaderModule module = ui::vulkan::util::CreateShaderModule(
      vulkan_device, ::quest_nd::kNdOgCompareSpv, sizeof(::quest_nd::kNdOgCompareSpv));
  if (!module) return refuse("shader module");
  VkComputePipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = o.pipeline_layout;
  const VkResult result =
      QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &o.pipeline);
  dfn.vkDestroyShaderModule(device, module, nullptr);
  if (result != VK_SUCCESS) {
    o.pipeline = VK_NULL_HANDLE;
    return refuse("compute pipeline");
  }
  o.compare_ok = true;
  log(fmt::format("compare objects ready ({} words)",
                    sizeof(::quest_nd::kNdOgCompareSpv) / 4));
  return true;
#endif
}

void Gta4NativeGraphicsSystem::NdOgDropSampleViews() {
  if (!nd_og_) return;
  NdOgDropViews(*nd_og_);
}

// The sample's real views of the twins `o` (NdOgDropSampleViews' body, unchanged).
void Gta4NativeGraphicsSystem::NdOgDropViews(NdOgTwins& o) {
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  for (VkImageView& view : o.real_views) {
    if (view && vulkan_device) vulkan_device->functions().vkDestroyImageView(vulkan_device->device(), view, nullptr);
    view = VK_NULL_HANDLE;
  }
}

// V (the caller ended the scope): B into the twins, then the comparison per eye.
void Gta4NativeGraphicsSystem::NdOgV(VkCommandBuffer command_buffer) {
  NdOgState& o = *nd_og_;
  const auto skip = [&](const std::string& reason) {
    o.entries.clear();
    NdLog(fmt::format("nd-og oracle-skip f={} reason={}", o.counter, reason));
  };
  if (o.entries.empty() || !o.real_ds || o.ds.layout != nd_dr::AttachmentLayout(o.ds) ||
      o.rt[0].layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
    return skip("no-s");
  if (!NdOgEnsureCompare(o, {"nd-og oracle", &NdLog})) return skip("compare-objects");
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkImageAspectFlags ds_aspect = o.ds.aspect;
  const char* why = "";
  if (!NdOgAltBegin(o.alt, &why)) return skip(why);
  const NdGeomState::Counters before = nd_geom_ ? nd_geom_->cur : NdGeomState::Counters{};
  // Live oracle: the live members A merged inside the block (S .. V; every run of the block was
  // issued by the end of its scope).
  const uint64_t live_members = g_nd_af_live_members - o.live_members_at_s;
  o.live_segments = uint32_t(g_nd_af_live_segments - o.live_segments_at_s);
  // no live merged run between S and V = A drew the block the old way too; such a sample is
  // exact by construction and would count as live-oracle evidence (af_run.sh sums draws_variant
  // over the samples, so one block with runs hid any number of empty ones).
  if (o.alt == 4) o.live_block_members = live_members;
  if (o.alt == 4 && !live_members) {
    NdOgAltEnd(o.alt);
    return skip("live-no-members");
  }
  NdDrHooks hooks;
  NdDrSuspendHooks(hooks);
  // B must be the old path -- a live merged run issued during the replay would make A and B the
  // same path (a blind zero); checked after the replay (`live-in-b`).
  const uint64_t live_members_before_b = g_nd_af_live_members;
  // --- B: the entries again, into scopes on the twins (S2: NdOgReplayEntries, the block moved unchanged) ---
  const NdOgReplay replayed = NdOgReplayEntries(command_buffer, o, o.entries, o.alt);
  const uint32_t heads = replayed.heads, failed = replayed.failed, draws = replayed.draws, scopes = replayed.scopes;
  uint32_t draws_variant = replayed.draws_variant;
  NdDrRestoreHooks(hooks);
  const NdGeomState::Counters after = nd_geom_ ? nd_geom_->cur : NdGeomState::Counters{};
  NdOgAltEnd(o.alt);
  if (o.alt == 4) draws_variant = uint32_t(live_members);  // A's merged members in the block
  o.heads = heads;
  o.draws = draws;
  o.draws_variant = draws_variant;
  o.scopes = scopes;
  o.lookups = after.lookups - before.lookups;
  o.variant_lookups = after.variant - before.variant;
  o.pending_lookups = after.pending - before.pending;
  o.none_lookups = after.none - before.none;
  o.failed_lookups = after.failed - before.failed;
  if (failed) return skip(fmt::format("replay-failed draws={}/{}", failed, heads));
  if (o.alt == 4 && g_nd_af_live_members != live_members_before_b)
    return skip(fmt::format("live-in-b members={}", g_nd_af_live_members - live_members_before_b));
  if (!heads) return skip("no-draws");

  // --- the comparison ---
  const uint32_t flags = REXCVAR_GET(gta4_quest_nd_og_oracle_flags);
#if REX_PLATFORM_ANDROID
  float right_offset[4], win_left[4], win_right[4];
  o.win = quest_stereo::NdEyeClipInfo(right_offset, win_left, win_right);
#else
  o.win = false;
#endif
  // NdOgCompareDispatch (the views, the descriptor writes, the barriers, the fills and one dispatch per eye,
  // moved unchanged)
  uint32_t eyes = 0;
  std::array<NdOgImg, 8> imgs{};
  if (!NdOgCompareDispatch(command_buffer, o, o.real_rt, o.real_ds, (flags & 2u) != 0, eyes, o.right_note, imgs))
    return skip("views");
  // Dump (flag bit 0, edge): the ten images of one eye into a host buffer.
  const uint32_t dump_bit = flags & 1u;
  const uint32_t dump_eye = (flags & 4u) && (eyes & 2u) ? 1u : 0u;
  bool dumping = false;
  if (dump_bit && !o.dump_edge) {
    const uint64_t px = uint64_t(o.ds.width) * o.ds.height;
    const uint32_t zb = NdLaDepthBytes(o.ds.format);
    const uint64_t sizes[10] = {px * 4, px * 4, px * 4, px * zb, px,
                                px * 4, px * 4, px * 4, px * zb, px};
    uint64_t total = 0;
    for (uint32_t i = 0; i < 10; ++i) {
      o.dump_off[i] = total;
      o.dump_bytes[i] = sizes[i];
      total = NdLaAlign(total + sizes[i], 256);
    }
    if (zb && (ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && (ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) &&
        CreateNativeUploadBuffer(NdLaAlign(total, 1u << 20), o.dump, true)) {
      o.dump_coherent = (vulkan_device->memory_types().host_coherent & (1u << o.dump.memory_type)) != 0;
      dumping = true;
    } else {
      o.dump = NativeUploadBuffer{};
      NdLog("nd-og oracle-dump refused (buffer / formats)");
    }
  }
  o.dump_edge = dump_bit;
  if (dumping) {
    for (const NdOgImg& im : imgs) {
      NdLaBarrier(dfn, command_buffer, im.image, im.aspect, nd_dr::SampledLayout(im.aspect),
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_READ_BIT);
    }
    // region i: ref rt0..2, ref depth, ref stencil, alt rt0..2, alt depth, alt stencil
    for (uint32_t side = 0; side < 2; ++side) {
      for (uint32_t c = 0; c < 5; ++c) {
        const NdOgImg& im = imgs[side * 4 + std::min<uint32_t>(c, 3)];
        uint32_t layer = 0;
        VkImage image = im.image;
#if REX_PLATFORM_ANDROID
        if (dump_eye == 1) image = quest_stereo::RightEye(im.image, &layer);
#endif
        if (!image) continue;
        VkBufferImageCopy copy{};
        copy.bufferOffset = o.dump_off[side * 5 + c];
        copy.imageSubresource = {c < 3 ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT)
                                 : c == 3 ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                          : VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT),
                                 0, layer, 1};
        copy.imageExtent = {o.ds.width, o.ds.height, 1};
        dfn.vkCmdCopyImageToBuffer(command_buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   o.dump.buffer, 1, &copy);
      }
    }
    VkMemoryBarrier dump_host{};
    dump_host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    dump_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    dump_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &dump_host, 0, nullptr, 0, nullptr);
  }
  NdOgCompareRestore(command_buffer, o, imgs, dumping);  // S2 (moved unchanged)
  o.dump_pending = dumping;
  o.dump_eye = dump_eye;
  o.eyes = eyes;
  o.px_expected = o.ds.width * o.ds.height;
  o.pending = true;
  o.pending_slot = active_frame_slot_ & 1u;
  o.pending_frame = uint32_t(o.counter);
  o.pending_latch = o.latch_count;
  o.entries.clear();
}

// S2 (factored from NdOgV unchanged; O-G and O-CL-G): B -- every recorded entry again, in order, into scopes on the
// twins `o` (a new scope whenever the attachment set changes; LOAD / STORE, the target's full area), through the
// renderer's own Record* functions; `alt` only names the alternative whose drawn counter is read (NdOgAltDrawn). The
// caller owns NdDrSuspendHooks / NdDrRestoreHooks and NdOgAltBegin / NdOgAltEnd.
// (`vis` brackets each entry's Record* with O-CL-G's occlusion query -- inside the open scope, begin and end in its
// one subpass; O-G passes false, and og_factor_check.py proves the block with vis == false (the two hook statements
// removed) unchanged.)
Gta4NativeGraphicsSystem::NdOgReplay Gta4NativeGraphicsSystem::NdOgReplayEntries(
    VkCommandBuffer command_buffer, NdOgTwins& o, const std::vector<NdOgEntry>& entries, uint32_t alt, bool vis) {
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkImageAspectFlags ds_aspect = o.ds.aspect;
  // [og-factor replay]
  std::array<VkRenderingAttachmentInfo, kRenderTargetCount> colours{};
  VkRenderingAttachmentInfo depth{};
  depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  depth.imageView = o.ds.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  bool open = false;
  uint32_t open_key = 0;
  uint32_t heads = 0, failed = 0, draws = 0, draws_variant = 0, scopes = 0;
  std::vector<const NativeCommand*> run;
  for (const NdOgEntry& e : entries) {
    if (!e.recorded || !e.count || e.index >= current_frame_.size()) continue;
    NativeRenderingTarget t = e.target;
    uint32_t colour_count = 0;
    for (uint32_t i = 0; i < kRenderTargetCount; ++i) {
      if (!(t.color_attachment_mask & (1u << i)) || i >= 3) continue;
      t.color_views[i] = o.rt[i].view;  // NdOgCheck: slot i holds real RT i
      colour_count = i + 1;
    }
    t.depth_view = o.ds.view;
    const uint32_t key = t.color_attachment_mask | 0x100u;
    // S10 alt 3: a merged run is issued before anything of a command that is not its next member,
    // and before its scope ends (nd_af_member.inc).
    if (nd_af_live_open_) NdAfLiveLoopTop(command_buffer, Scr(e.index), Scr(e.index).type);
    if (open && key != open_key && nd_af_live_open_) NdAfLiveFlush(command_buffer, true);
    if (open && key != open_key) {
      dfn.vkCmdEndRendering(command_buffer);
      open = false;
    }
    if (!open) {
      for (uint32_t i = 0; i < kRenderTargetCount; ++i) {
        VkRenderingAttachmentInfo& a = colours[i];
        a = {};
        a.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        const bool active = i < 3 && (t.color_attachment_mask & (1u << i)) != 0;
        a.imageView = active ? o.rt[i].view : VK_NULL_HANDLE;
        a.imageLayout = active ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        a.loadOp = active ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.storeOp = active ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
      }
      VkRenderingInfo info{};
      info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
      info.renderArea = {{0, 0}, {t.width, t.height}};
      info.layerCount = 1;
      info.colorAttachmentCount = colour_count;
      info.pColorAttachments = colour_count ? colours.data() : nullptr;
      info.pDepthAttachment = (ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &depth : nullptr;
      info.pStencilAttachment = (ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &depth : nullptr;
      dfn.vkCmdBeginRendering(command_buffer, &info);
      open = true;
      open_key = key;
      ++scopes;
    }
    if (vis) NdpOclGVisBegin(command_buffer, e.index);
    const NativeCommand& head = Scr(e.index);
    const size_t end = std::min(current_frame_.size(), e.index + e.count);
    const uint64_t drawn = NdOgAltDrawn(alt);
    bool recorded = false;
    if (head.type == CommandType::kDrawIndexedPrimitive) {
      uint32_t indices = 0;
      for (size_t i = e.index; i < end; ++i) {
        DrawIndexedPrimitiveCommand d{};
        std::memcpy(&d, Scr(i).bytes.data(),
                    std::min(sizeof(d), Scr(i).bytes.size()));
        indices += d.index_count;
      }
      if (e.count > 1) indexed_merge_count_override_ = indices;
      recorded = RecordIndexedPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
      indexed_merge_count_override_ = 0;
    } else if (head.type == CommandType::kDrawPrimitiveUp) {
      if (e.count > 1) {
        run.clear();
        for (size_t i = e.index; i < end; ++i) run.push_back(&Scr(i));
        recorded = RecordPrimitiveUpBatch(command_buffer, run, t.width, t.height, t, recording_resources_);
      } else {
        recorded = RecordPrimitiveUp(command_buffer, head, t.width, t.height, t, recording_resources_);
      }
    } else if (head.type == CommandType::kDrawPrimitive) {
      recorded = RecordPrimitive(command_buffer, head, t.width, t.height, t, recording_resources_);
    }
    ++heads;
    draws += e.count;
    if (NdOgAltDrawn(alt) != drawn) draws_variant += e.count;
    if (!recorded) ++failed;
    if (vis) NdpOclGVisEnd(command_buffer, recorded);
  }
  if (open && nd_af_live_open_) NdAfLiveFlush(command_buffer, true);  // S10 alt 3
  if (open) dfn.vkCmdEndRendering(command_buffer);
  // [og-factor replay end]
  NdOgReplay r;
  r.heads = heads;
  r.draws = draws;
  r.draws_variant = draws_variant;
  r.failed = failed;
  r.scopes = scopes;
  return r;
}

// S2 (factored from NdOgV unchanged; O-G and O-CL-G): the comparison of the real images with the twins `o`, per eye
// (the right eye through quest_stereo::NdTwinView unless `left_only`): fresh real views, the descriptor writes, every
// image to its sampled layout (`imgs`: where each came from, for NdOgCompareRestore), the result fills, one
// nd_og_compare dispatch per eye (mask RT0..RT2 + depth / stencil by aspect) and the host barrier. False: a real view
// could not be created (the views are dropped, nothing was recorded).
bool Gta4NativeGraphicsSystem::NdOgCompareDispatch(VkCommandBuffer command_buffer, NdOgTwins& o,
                                                   NativeSurfaceImage* const real_rt[3], NativeSurfaceImage* real_ds,
                                                   bool left_only, uint32_t& eyes, std::string& right_note,
                                                   std::array<NdOgImg, 8>& imgs) {
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  const VkImageAspectFlags ds_aspect = o.ds.aspect;
  // [og-factor compare]
  const VkDevice device = vulkan_device->device();
  // Views of the real images for this sample (their VkImages may rotate between frames).
  NdOgDropViews(o);
  for (uint32_t k = 0; k < 3; ++k)
    o.real_views[k] = nd_dr::CreateView(vulkan_device, real_rt[k]->resource.image,
                                        real_rt[k]->format, VK_IMAGE_ASPECT_COLOR_BIT);
  o.real_views[3] = nd_dr::CreateView(vulkan_device, real_ds->resource.image, real_ds->format,
                                      VK_IMAGE_ASPECT_DEPTH_BIT);
  o.real_views[4] = nd_dr::CreateView(vulkan_device, real_ds->resource.image, real_ds->format,
                                      VK_IMAGE_ASPECT_STENCIL_BIT);
  for (VkImageView view : o.real_views) {
    if (!view) {
      NdOgDropViews(o);
      return false;
    }
  }
  // Per eye: ref RT0..2, alt RT0..2, ref depth, alt depth, ref stencil, alt stencil.
  std::array<std::array<VkImageView, kNdOgSamplers>, 2> views{};
  views[0] = {o.real_views[0], o.real_views[1], o.real_views[2], o.rt[0].view, o.rt[1].view,
              o.rt[2].view,    o.real_views[3], o.ds.depth_view, o.real_views[4], o.ds.stencil_view};
  eyes = 1;
  right_note.clear();
  if (!left_only) {
#if REX_PLATFORM_ANDROID
    uint32_t missing = 0;
    for (uint32_t i = 0; i < kNdOgSamplers; ++i) {
      views[1][i] = quest_stereo::NdTwinView(views[0][i]);
      if (!views[1][i]) missing |= 1u << i;
    }
    if (!missing) eyes |= 2u;
    else right_note = fmt::format(" right=unavailable(twins {:#x})", missing);
#else
    right_note = " right=unavailable(no stereo)";
#endif
  }
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(eyes & (1u << eye))) continue;
    std::array<VkDescriptorImageInfo, kNdOgSamplers> images{};
    for (uint32_t i = 0; i < kNdOgSamplers; ++i) {
      images[i].sampler = o.sampler;
      images[i].imageView = views[eye][i];
      images[i].imageLayout = i < 6 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                    : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    }
    VkDescriptorBufferInfo buffer{o.result.buffer, VkDeviceSize(eye) * kNdOgResultStride,
                                  kNdOgResultStride};
    std::array<VkWriteDescriptorSet, 7> writes{};
    const uint32_t first[7] = {0, 3, 6, 7, 8, 9, 0};
    const uint32_t count[7] = {3, 3, 1, 1, 1, 1, 1};
    for (uint32_t b = 0; b < 7; ++b) {
      VkWriteDescriptorSet& w = writes[b];
      w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w.dstSet = o.sets[eye];
      w.dstBinding = b;
      w.descriptorCount = count[b];
      if (b == 6) {
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &buffer;
      } else {
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &images[first[b]];
      }
    }
    dfn.vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
  }
  // Layouts: real images from their tracked layouts, twins from their attachment layouts, to
  // sampled read-only (the tape repeats each barrier on the right eye's twins).
  for (uint32_t k = 0; k < 3; ++k) {
    const NativeImageLayoutSynchronization sync =
        ImageLayoutSynchronization(real_rt[k]->layout, VK_IMAGE_ASPECT_COLOR_BIT);
    imgs[k] = {real_rt[k]->resource.image, VK_IMAGE_ASPECT_COLOR_BIT, real_rt[k]->layout,
               sync.stages, sync.access};
    imgs[4 + k] = {o.rt[k].image, VK_IMAGE_ASPECT_COLOR_BIT, o.rt[k].layout,
                   nd_dr::AttachmentStages(o.rt[k]), nd_dr::AttachmentAccess(o.rt[k])};
  }
  {
    const NativeImageLayoutSynchronization sync =
        ImageLayoutSynchronization(real_ds->layout, ds_aspect);
    imgs[3] = {real_ds->resource.image, ds_aspect, real_ds->layout, sync.stages, sync.access};
    imgs[7] = {o.ds.image, ds_aspect, o.ds.layout, nd_dr::AttachmentStages(o.ds),
               nd_dr::AttachmentAccess(o.ds)};
  }
  for (const NdOgImg& im : imgs) {
    NdLaBarrier(dfn, command_buffer, im.image, im.aspect, im.from, nd_dr::SampledLayout(im.aspect),
                im.stages, im.access, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  }
  // Result words: 0..6 and 15..31 zero, 7..14 ~0 (shaders/nd_og_compare.comp). Disjoint fills:
  // two transfer writes to the same bytes without a barrier between them would race (WAW).
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(eyes & (1u << eye))) continue;
    const VkDeviceSize base = VkDeviceSize(eye) * kNdOgResultStride;
    dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, base, 7 * 4, 0u);
    dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, base + 7 * 4, 8 * 4, 0xFFFFFFFFu);
    dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, base + 15 * 4, 128 - 15 * 4, 0u);
  }
  VkMemoryBarrier fill{};
  fill.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  fill.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  fill.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &fill, 0, nullptr, 0, nullptr);
  const uint32_t mask = 0x7u | ((ds_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? 8u : 0u) |
                        ((ds_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? 16u : 0u);
  const uint32_t push[4] = {o.ds.width, o.ds.height, mask, 0};
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline);
  dfn.vkCmdPushConstants(command_buffer, o.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                         sizeof(push), push);
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(eyes & (1u << eye))) continue;
    dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline_layout,
                                0, 1, &o.sets[eye], 0, nullptr);
    dfn.vkCmdDispatch(command_buffer, (o.ds.width + 7) / 8, (o.ds.height + 7) / 8, 1);
  }
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
  // [og-factor compare end]
  return true;
}

// S2 (factored from NdOgV unchanged): back -- the real images to their tracked layouts, the twins stay sampled (from
// the transfer layout of a dump when `dumping`).
void Gta4NativeGraphicsSystem::NdOgCompareRestore(VkCommandBuffer command_buffer, NdOgTwins& o,
                                                  const std::array<NdOgImg, 8>& imgs, bool dumping) {
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  // [og-factor restore]
  // Back: the real images to their tracked layouts (the renderer's bookkeeping stays true),
  // the twins stay sampled (the next S discards them).
  for (uint32_t i = 0; i < imgs.size(); ++i) {
    const NdOgImg& im = imgs[i];
    const VkImageLayout now = dumping ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : nd_dr::SampledLayout(im.aspect);
    const VkPipelineStageFlags now_stages =
        dumping ? VkPipelineStageFlags(VK_PIPELINE_STAGE_TRANSFER_BIT) : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    const VkAccessFlags now_access = dumping ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_SHADER_READ_BIT;
    const bool real = (i & 4u) == 0;
    if (real) {
      NdLaBarrier(dfn, command_buffer, im.image, im.aspect, now, im.from, now_stages, now_access,
                  im.stages, im.access);
    } else if (dumping) {
      NdLaBarrier(dfn, command_buffer, im.image, im.aspect, now, nd_dr::SampledLayout(im.aspect),
                  now_stages, now_access, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                  VK_ACCESS_SHADER_READ_BIT);
    }
  }
  for (nd_dr::Image& image : o.rt) image.layout = nd_dr::SampledLayout(image.aspect);
  o.ds.layout = nd_dr::SampledLayout(o.ds.aspect);
  // [og-factor restore end]
}

// After the slot fence: the results of the pending sample.
void Gta4NativeGraphicsSystem::NdOgOnSlotCompleted(uint32_t slot) {
  if (!nd_og_) [[likely]] return;
  NdOgState& o = *nd_og_;
  // (A completion of this slot before the next latch is the previous submission's.)
  if (!o.pending || slot != o.pending_slot || o.latch_count == o.pending_latch || !o.result.mapping)
    return;
  o.pending = false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto invalidate = [&](const NativeUploadBuffer& buffer, bool coherent) {
    if (coherent) return;
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = buffer.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  };
  invalidate(o.result, o.result_coherent);
  ++o.samples;
  const uint32_t vrs_level = (o.scope_bits >> 8) & 0xFFu;
  static constexpr const char* kClass[5] = {"rt0", "rt1", "rt2", "depth", "stencil"};
  const auto xy = [](uint32_t key) {
    return key == 0xFFFFFFFFu ? std::string("-") : fmt::format("{},{}", key & 0xFFFFu, key >> 16);
  };
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (!(o.eyes & (1u << eye))) continue;
    uint32_t v[32];
    std::memcpy(v, o.result.mapping + eye * kNdOgResultStride, sizeof(v));
    // Exact needs the whole image compared: a dispatch that did not run (or ran short) leaves
    // the zeroed counters, which must not read as a match (verdict=INVALID, counted as a diff).
    const bool complete = v[6] == o.px_expected;
    const bool exact = complete && v[5] == 0;
    if (exact) {
      ++o.exact_samples[eye];
      o.cum_variant[eye] += o.draws_variant;
    } else {
      ++o.diff_samples[eye];
    }
    std::string first;
    for (uint32_t c = 0; c < 5; ++c) {
      if (v[7 + c] == 0xFFFFFFFFu) continue;
      first += fmt::format("{}{}:{}", first.empty() ? "" : ";", kClass[c], xy(v[7 + c]));
    }
    const std::string bbox =
        exact ? std::string("-") : fmt::format("{},{},{},{}", v[13], v[14], v[15], v[16]);
    NdLog(fmt::format(
        "nd-og oracle n={} f={} eye={} alt={} px={} diff_rt0={} diff_rt1={} diff_rt2={} "
        "diff_depth={} diff_stencil={} diff_any={} first_diff={} first={} bbox={} draws={} "
        "entries={} scopes={} draws_variant={} lookups={} variant={} pending={} none={} failed={} "
        "vrs={} win={} cum_variant={} exact_samples={} diff_samples={} live_segments={} verdict={}{}",
        o.samples, o.pending_frame, eye ? "R" : "L", NdOgAltName(o.alt), v[6], v[0], v[1], v[2],
        v[3], v[4], v[5], xy(v[12]), first.empty() ? "-" : first, bbox, o.draws, o.heads, o.scopes,
        o.draws_variant, o.lookups, o.variant_lookups, o.pending_lookups, o.none_lookups,
        o.failed_lookups, vrs_level, o.win ? 1 : 0, o.cum_variant[eye], o.exact_samples[eye],
        o.diff_samples[eye], o.alt == 4 ? int64_t(o.live_segments) : int64_t(-1),
        exact ? "exact" : complete ? "DIFF" : "INVALID", eye == 0 ? o.right_note : std::string()));
  }
  if (o.dump_pending && o.dump.mapping) {
    invalidate(o.dump, o.dump_coherent);
    std::error_code error;
    const auto directory = rex::filesystem::GetUserFolder() / "nd_og_oracle";
    std::filesystem::create_directories(directory, error);
    static constexpr const char* kNames[10] = {"ref_rt0", "ref_rt1", "ref_rt2", "ref_depth",
                                               "ref_stencil", "alt_rt0", "alt_rt1", "alt_rt2",
                                               "alt_depth", "alt_stencil"};
    const VkFormat formats[10] = {o.rt[0].format, o.rt[1].format, o.rt[2].format, o.ds.format,
                                  o.ds.format,    o.rt[0].format, o.rt[1].format, o.rt[2].format,
                                  o.ds.format,    o.ds.format};
    for (uint32_t i = 0; i < 10; ++i) {
      const auto path = directory / fmt::format("{}_{}_{}_f{}_{}x{}.raw", o.samples,
                                                o.dump_eye ? "R" : "L", kNames[i],
                                                uint32_t(formats[i]), o.ds.width, o.ds.height);
      if (FILE* file = std::fopen(path.string().c_str(), "wb")) {
        std::fwrite(o.dump.mapping + o.dump_off[i], 1, size_t(o.dump_bytes[i]), file);
        std::fclose(file);
      }
    }
    NdLog(fmt::format("nd-og oracle-dump n={} eye={} dir={}", o.samples, o.dump_eye ? "R" : "L",
                      directory.string()));
  }
  if (o.dump.buffer) DestroyNativeUploadBuffer(o.dump);
  o.dump = NativeUploadBuffer{};
  o.dump_pending = false;
  NdOgDropSampleViews();
}

// NdDestroyObjects (renderer teardown).
void Gta4NativeGraphicsSystem::NdOgRelease() {
  nd_og_frame_ = false;
  if (!nd_og_) return;
  NdOgState& o = *nd_og_;
  NdOgDropSampleViews();
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  for (nd_dr::Image& image : o.rt) nd_dr::DestroyImage(vulkan_device, image);
  nd_dr::DestroyImage(vulkan_device, o.ds);
  if (vulkan_device) {
    const auto& dfn = vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    if (o.pipeline) dfn.vkDestroyPipeline(device, o.pipeline, nullptr);
    if (o.pipeline_layout) dfn.vkDestroyPipelineLayout(device, o.pipeline_layout, nullptr);
    if (o.sampler) dfn.vkDestroySampler(device, o.sampler, nullptr);
    if (o.pool) dfn.vkDestroyDescriptorPool(device, o.pool, nullptr);
    if (o.set_layout) dfn.vkDestroyDescriptorSetLayout(device, o.set_layout, nullptr);
  }
  if (o.result.buffer) DestroyNativeUploadBuffer(o.result);
  if (o.dump.buffer) DestroyNativeUploadBuffer(o.dump);
  nd_og_.reset();
}
