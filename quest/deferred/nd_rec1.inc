// The dense record line NdDrawRec1 -- renderer glue. Included by graphics_system.cpp inside
// rex::graphics::gta4_native right after deferred/nd_cmd_lite.inc (the frame state machine, g_nd_lite_wk /
// g_nd_lite_frm) and before nd_cmd_lite_fill.inc (its NdLiteSwap reads gta4_quest_m46). Pure part (record, bits,
// field table, interns, placement rule, hand-off, cmd_touch): nd_rec1.h (host test tests/nd_rec1_tests.cpp).
//
// F1 delivers NO recorder saving by itself: it writes the line on the worker and verifies it. The consumers
// (F2: look-ahead / feed; F3: head proof / accept) read it later, under their own bits.
//
// gta4_quest_m46 (bits, hot reload; default 0 = nothing runs: one predictable branch per retained command, per
// NdAfWorkerWrite and per cmd_touch site):
//   1  F1. The worker writes one 64 B line per command of the assembled frame (NdLiteFrame::recs1, parallel to
//      NdCmdLite's records): latched with the lite frame at the swap that starts a new assembly (needs
//      gta4_quest_nd_lite's read bit 1; the default 3 has it). The recorder counts every A-full site that
//      reads a NativeCommand (cmd_touch, nd_rec1.h ND_CMD_TOUCH).
// gta4_quest_m46_check N (0 off; 16 for the gate): every N-th accepted frame, at NdEndFrame (after the plans,
//   the walk and NdAfRunsEndFrame: a mutation during any of them is caught), every record of the frame is
//   recomputed from its command with each consumer's own code (the head proof's predicates, NdAfPlacedOf,
//   NdAfMemberKeyOf, NdAfIdBindingOf, NdAfShSpan's computation, SelectNativeStencilMaskRef, NdFactsOf's family)
//   and compared field by field (bad[field]=n, the first 16 diffs logged). Seen: a draw with its own stamp must
//   have it unless Moved (a lost hand-off is bad[Seen]); a heavy record without TmplOk (id 0) is excused only on
//   a frame whose core / template intern overflowed. Ids by meaning: equal tmpl_id => equal
//   NdFactsTargetHash / NdFactsCoreHash / pipeline identity / memo signature; equal texsig => equal mask and
//   generations; equal sh_cmd_id in one predicted run (one target) => equal observe-mode shared keys outside
//   the recorder-time fields (NdRec1CheckRunShared, from the look-ahead); the stored intern entries against the
//   rebuilt key bytes. WLink: only the implication WLink => items 1-5 of NdRunLinkFail hold, against the previous
//   draw the worker saw (Seen or Moved); not checkable (na link) when that one is Moved or either draw's dyn_m0 stamp
//   differs from the recorder's latch. sh_cmd: with the live gta4_native_sampled_stage_biases (the consumers' value);
//   moved since the latch: na smp.
//   Costs CPU (~6 ms on a check frame): never with fps A/B (nor gta4_quest_nd_af_cpu >= 1: w_rec1's scope).
// gta4_quest_m46_check_neg K (0 off; 1 rotate over the recomputed fields nd_rec1.h kNdRec1NegFields, 2+f flip
//   field f = nd_rec1.h NdRec1Field): on a check frame a COPY of the first heavy record gets one field flipped and is
//   compared like the live ones; the check must catch it (neg=caught/runs). A field the frame cannot check
//   (dyn_m0 or a cvar moved, an intern overflow, Seen of a slot-0 record) counts neg_na. The live array is never
//   corrupted, and the copy's N/A fields are not counted in na[].
//
// Threads. Worker (RenderWorkerMain): NdAfWorkerWrite publishes the hand-off (nd_rec1.h NdRec1Handoff),
// retain_assembled calls NdRec1WorkerWrite (the light line, the placement from the command's own stamp fields,
// the slot-0 back-patch of the previous draw, the heavy fields of placed A-full X draws); the session interns
// (core key, template) are worker-written and published by a release store. Recorder: NdRec1Accept
// (NdLitePlanBegin) takes the frame's records for the frame (nd_rec1_view_ until NdEndFrame), NdRec1NoteEdit
// (nd_fog.inc's own_bindings) marks a record whose fetch words the recorder edited, NdRec1EndFrame runs the
// check and the logs.
//
// Logcat GTA4ND every 300 recorded frames while bit 1 or the check is on:
//   m46-rec1 frames= valid= fb[off cnt tmp rst ovf part mis distrust size bad]= recs_pf= draws_pf= seen_pf= afx_pf=
//     placed_pf= slot0_pf= heavy_pf= moved= wk_ns/rec= sh_ids_pf= tex_ids_pf= ovf[sh tex tmpl core]= (sh / tex:
//     this window; tmpl / core: session totals) tmpl_ovf_frames= tmpl= core= grow[tmpl core]= (session sizes and
//     this window's growth; the gate wants ovf tmpl / core 0 over a lap) edits=
//     | check= chk_us= chk_skip= recs= bad_recs= bad=<field:n,..|0> na[m0 vc ovf edit stencil link smp]=
//     link=bad/checked tmpl_mean=bad/pairs tex_mean=bad/pairs sh_mean=bad/pairs sh_skip= neg=caught/runs neg_na=
//   m46-touch frames= <site>_pf=.. total_pf=   (per recorded frame; nd_rec1.h kNdTouchNames)
//   nd-rec1 MISMATCH f= i= fields= rec={..} exp={..}   (first 16 per setting)
//   nd-rec1 MEANING f= what= i= j=                      (first 16)
//
// A5 F2 step 1 -- the template / core interns get EPOCHS (nd_rec1.h NdRec1EpochIntern): F1 measured ~290 new ids per
// 10 s (the core key holds the fixed state byte for byte; overflow after ~35 min). Two tables per kind;
// a frame's ids belong to its NdLiteFrame::rec1_epoch; at a swap the worker starts a new epoch (Reset of the
// other table) once the current one holds kNdRec1EpochFlipAt keys and the recorder's frame is of the current
// epoch. The check reads the frame's epoch table and counts epoch_bad when its tag no longer names the frame's
// epoch (the scheme invalidated ids the recorder still reads: must stay 0; the ids then also show as bad[tmpl]).
// m46-rec1 adds: epoch= flips= flip_deferred= epoch_bad= (tmpl= / core= / grow[] are the current epoch's).
//
// gta4_quest_m46 bit 2 (F2, needs bit 1): the worker also writes the facts line (nd_rec1.h NdRec1Facts,
//   NdLiteFrame::facts1: NdAfWorkerWrite's facts with the run-key hashes, plus rest_id = the per-frame intern of the
//   shared key's command-only words for A-full X draws; the heavy records then take sh_cmd_id from it). On a frame
//   whose records were accepted (and with gta4_quest_nd_runs_lean bits 1 + 2 + 256, gta4_quest_nd_runs >= 2, the
//   window ring), the look-ahead (NdAfRunsBeforeDraw) and the feed (NdAfBlockBeforeDraw) take a command's facts from
//   NdF2Fact instead of NdAfRecorderFacts + NdSharedRest: the line + (A-full X only) the recorder-time words of the
//   command (NdF2Rt, touch f2_rt) + the shared rest and LOD bias bits from a per-frame memo keyed by the exact inputs
//   (rest_id, the recorder-time words, the target / frame context; a miss runs NdSharedRest: touch f2_miss); the
//   look-ahead's placement and type come from the record (Placed / win / q, Valid / Brk); it keeps the R11 command /
//   state prefetch (bit 4 drops it: the A/B). On an O-R frame a served A-full X fact also takes its bytes rest from
//   the command (touch f2_bytes), so O-R checks F2's links byte for byte. Anything F2 cannot serve falls back to the
//   old code (its own touch site).
// gta4_quest_m46_f2_check N (0 off; odd N, e.g. 7: no phase lock with 2- / 4-periodic passes): every N-th F2 frame
//   every F2 fact is also computed the old way, independently of the worker (NdFactsOf with the hashes, isolated,
//   NdSharedRest with its LOD bits; no R11 box, no memo) and compared per field (nd_rec1.h ND_F2_FIELDS; isolated /
//   page only for A-full X: NdF2CmpMask), the R11 box (the old path) against the same (box_bad), the placement
//   against NdAfPlacedOf and the type against the command; the OLD answer is used on those frames. Costs CPU (~1 us
//   per fact): oracle laps only.
// gta4_quest_m46_f2_check_neg K (0 off; 1 rotate, 2+f flip field f = nd_rec1.h NdF2Field): on an oracle frame one
//   fact's COPY (the first that compared equal) gets one field flipped; the compare must catch it.
// Logcat GTA4ND every 300 frames while bit 2 is on:
//   m46-f2 frames= f2_frames= off[view lean window bytes]= ptr_bad= pred: hit_pf= fb_pf= feed: hit_pf= fb_pf=
//     fb[index unseen m0 hash rest smp r4 ctx]=<pred>/<feed>,.. memo: hit_pf= miss_pf= full= size_pf= ctx=
//     | chk: frames= facts= bad_facts= bad=<field:n,..|0> chk_hit= bad_hit= box=bad/checked
//     cls[gbuf shadow refl other]=checked/bad,.. place=bad/checked type=bad/checked neg=caught/runs neg_na=
//   nd-f2 MISMATCH f= i= site= cls= memo= fields= ... lod_ok= lod_stage=   (first 16 per setting)
//   nd-f2 NEG-MISSED f= i= field=

REXCVAR_DEFINE_UINT32(gta4_quest_m46, 0, "GTA IV/Graphics/Native Renderer",
                      "A5 dense draw records (bits): 1 F1 - the render worker writes a 64 B record line per "
                      "command (needs gta4_quest_nd_lite bit 1) and the recorder counts its command reads "
                      "(m46-touch); 2 F2 (with 1) - the facts line, and the A-full look-ahead / feed take their "
                      "facts from the records (gta4_quest_m46_f2_check oracle); 4 (with 2) - the F2 look-ahead drops "
                      "the R11 prefetch (A/B). 0 = off")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m46_f2_check, 0, "GTA IV/Graphics/Native Renderer",
                      "A5 F2 oracle: every N-th F2 frame every record-made fact is also computed the old way and "
                      "compared per field (the old answer is used; costs CPU). 0 = off; odd N (7) for the gate")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m46_f2_check_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "A5 F2 oracle negative control: 1 rotate, 2+f flip field f (NdF2Field) of a COPY of one "
                      "fact per oracle frame (the compare must catch it). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m46_check, 0, "GTA IV/Graphics/Native Renderer",
                      "A5 F1 record check: every N-th accepted frame every record against its command (costs "
                      "CPU, ~6 ms on a check frame). 0 = off, 16 = the gate")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_m46_check_neg, 0, "GTA IV/Graphics/Native Renderer",
                      "A5 F1 negative control on check frames: 1 rotate, 2+f flip field f (NdRec1Field) of a "
                      "COPY of one record (the check must catch it). 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// ---- interns -------------------------------------------------------------------------------------------------
// Per epoch (worker writes, recorder reads published entries of its frame's epoch; nd_rec1.h NdRec1EpochIntern): the
// core key (nd_af_lite.inc NdAfCoreKey) and the template (core id, pipeline identity, memo signature). Templated
// on the command type (nested, private).
template <typename Command>
NdRec1EpochIntern<sizeof(NdAfCoreKey<Command>)>& NdRec1CoreIntern() {
  static NdRec1EpochIntern<sizeof(NdAfCoreKey<Command>)> intern;
  return intern;
}
NdRec1EpochIntern<sizeof(NdRec1TmplKey)>& NdRec1TmplIntern() {
  static NdRec1EpochIntern<sizeof(NdRec1TmplKey)> intern;
  return intern;
}
NdRec1EpochCtl g_nd_rec1_epoch;  // worker-written (NdRec1Latch)

// The command-only inputs of BuildSharedConstantKey (R113R8Gather's input set without the recorder-time words:
// descriptor epochs / page / copy, binding id, the arena, the target, cvars, temporal_composite_mode,
// split_postfx_applied -- R3), as words: the pipeline / PS presence and the 4 render-target addresses (the only
// snapshot fields the key reads), the environment, the boolean constants and their version, the PS hash, the texture masks, the
// device, the viewport / alpha / clip words, and per bias stage the stage, the fetch's lod_bias and whether its
// texture passes the key's material test without the target's jitter (present, mipmapped, 2D, not GPU-produced,
// no virtual lifetime, no font replacement): A5 F2 -- the key reads a texture ONLY through that test (the descriptor
// indices are recorder-time), so the words no longer name the texture object and its generation (F1), and draws that
// differ only in their textures share one id (the F2 rest memo hits). The words still decide the key's LOD bias bits
// with the target / frame context (F2 NdF2Ctx).
// `sampled` = gta4_native_sampled_stage_biases latched with the frame. false: no shader state.
template <typename Command>
bool NdRec1ShCmdWords(const Command& c, bool sampled, std::vector<uint64_t>& w) {
  w.clear();
  if (!c.shader_state) return false;
  const auto* pipeline = c.pipeline_state.get();
  const auto* vs = pipeline ? pipeline->vertex_shader_resource : nullptr;
  const auto* ps = pipeline ? pipeline->pixel_shader_resource : nullptr;
  const uint32_t vs_mask = vs ? vs->used_texture_mask | vs->override_used_texture_mask : 0u;
  const uint32_t ps_mask = ps ? ps->used_texture_mask | ps->override_used_texture_mask : 0u;
  uint32_t bias = c.used_texture_mask | vs_mask | ps_mask;
  if (!sampled) bias = (1u << kShaderTextureCount) - 1u;
  const auto& booleans = c.shader_state->versions.Get(DirtyStateComponent::kBooleanConstants);
  const auto& fixed = c.fixed_function_state;
  // A5 F2 memo fix: not the snapshot pointer -- SnapshotPipeline makes a new snapshot whenever pipeline_state_.version
  // moves, which kSetVertexStream / kSetIndexBuffer do on nearly every mesh, so the pointer made ~94 % of the ids
  // frame-unique (memo hit 5-15 %). BuildSharedConstantKey reads from the snapshot only the VS / PS masks and PS hash
  // (words below) and render_targets[i].address under color_output_mask: presence + all 4 addresses.
  w.push_back(uint64_t(pipeline != nullptr) | uint64_t(ps != nullptr) << 1);
  for (uint32_t i = 0; i < kNativeColorOutputTargetCount; ++i)
    w.push_back(pipeline ? uint64_t(pipeline->render_targets[i].address) : 0u);
  w.push_back(c.environmental_data_hash);
  w.push_back(c.environmental_data ? c.environmental_data->source_sequence : 0u);
  w.push_back(c.environmental_data ? 1u : 0u);
  w.push_back(booleans.epoch);
  w.push_back(booleans.revision);
  w.push_back(ps ? ps->hash : 0u);
  w.push_back(uint64_t(c.shader_state->vertex_booleans) << 32 | c.shader_state->pixel_booleans);
  w.push_back(uint64_t(vs_mask) << 32 | ps_mask);
  w.push_back(uint64_t(c.used_texture_mask) << 32 | bias);
  w.push_back(CommandDevice(c.type, c.bytes.data()));
  w.push_back(uint64_t(fixed.viewport_bits[0]) << 32 | fixed.viewport_bits[1]);
  w.push_back(uint64_t(fixed.viewport_bits[2]) << 32 | fixed.viewport_bits[3]);
  w.push_back(uint64_t(fixed.viewport_bits[4]) << 32 | fixed.viewport_bits[5]);
  w.push_back(uint64_t(std::bit_cast<uint32_t>(fixed.alpha_reference)) << 32 | fixed.alpha_to_mask);
  w.push_back(uint64_t(fixed.clip_plane_bits[0]) << 32 | fixed.clip_plane_bits[1]);
  w.push_back(uint64_t(fixed.clip_plane_bits[2]) << 32 | fixed.clip_plane_bits[3]);
  w.push_back(fixed.user_clip_plane_enable_mask);
  for (uint32_t mask = bias; mask; mask &= mask - 1u) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= kShaderTextureCount) break;
    const auto* texture = c.textures[stage].get();
    // (BuildSharedConstantKey's `material` without target.temporal_jitter and the used / vertex stage bits -- the
    // masks above carry those)
    const bool mat = texture && texture->mip_levels.size() > 1 &&
                     texture->info.dimension == xenos::DataDimension::k2DOrStacked && !texture->gpu_produced &&
                     !texture->virtual_lifetime && !texture->vector_font_replacement;
    w.push_back(uint64_t(stage) << 33 | uint64_t(mat) << 32 | uint32_t(c.texture_fetches[stage].lod_bias));
  }
  return true;
}
// used_texture_mask and, per used stage, the texture's generation (0 without one).
template <typename Command>
void NdRec1TexWords(const Command& c, std::vector<uint64_t>& w) {
  w.clear();
  w.push_back(c.used_texture_mask);
  for (uint32_t s = 0; s < c.textures.size() && s < 32u; ++s)
    if (c.used_texture_mask >> s & 1u) w.push_back(c.textures[s] ? c.textures[s]->generation : 0u);
}

// ---- worker ---------------------------------------------------------------------------------------------------
struct NdRec1WorkerState {
  bool sep_known = false, sep = false;  // separateStencilMaskRef (a device constant), latched once
  struct Span {
    bool compact = false;
    uint32_t off = 0, span = 0;
  };
  std::unordered_map<uint64_t, Span> spans;  // NdRec1ShSpanW: NdAfShSpan's key -> its result
  uint64_t n = 0;                                // records written (every 64th timed)
  std::vector<uint64_t> words;                   // scratch
  uint32_t memo_epoch = 0;                       // the epoch of the role-1 memo's id (nd_rec1.h NdRec1MemoEpoch)
};
NdRec1WorkerState g_nd_rec1_wk;

// ---- recorder -------------------------------------------------------------------------------------------------
constexpr uint32_t kNdRec1LogFrames = 300;
constexpr uint32_t kNdRec1LogMax = 16;
enum : uint32_t { kNdRec1FbSize = kNdLiteFbCount, kNdRec1FbBad, kNdRec1FbCount };
constexpr const char* kNdRec1FbNames[kNdRec1FbCount] = {"off", "cnt", "tmp", "rst", "ovf", "part", "mis",
                                                         "distrust", "size", "bad"};
enum NdRec1Na : uint32_t {
  kNdRec1NaM0, kNdRec1NaVc, kNdRec1NaOvf, kNdRec1NaEdit, kNdRec1NaStencil, kNdRec1NaLink, kNdRec1NaSmp, kNdRec1NaCount
};
struct NdRec1Window {
  uint64_t frames = 0, rec1_frames = 0, valid = 0;
  std::array<uint64_t, kNdRec1FbCount> fb{};
  uint64_t recs = 0, draws = 0, seen = 0, afx = 0, placed = 0, slot0 = 0, heavy = 0, wk_ns = 0, wk_timed = 0;
  uint64_t sh_ids = 0, tex_ids = 0, sh_ovf = 0, tex_ovf = 0, edits = 0, moved = 0, tmpl_ovf_frames = 0;
  uint64_t check = 0, chk_ns = 0, chk_skip = 0, chk_recs = 0, bad_recs = 0;
  std::array<uint64_t, kNdRec1FieldCount> bad{};
  std::array<uint64_t, kNdRec1NaCount> na{};
  uint64_t link_chk = 0, link_bad = 0, tmpl_pairs = 0, tmpl_bad = 0, tex_pairs = 0, tex_bad = 0;
  uint64_t sh_pairs = 0, sh_bad = 0, sh_skip = 0;
  uint64_t neg_runs = 0, neg_caught = 0, neg_na = 0;
  uint64_t epoch_bad = 0;  // check frames whose epoch table no longer belongs to the frame (must be 0)
  uint64_t touch_frames = 0;
  std::array<uint64_t, kNdTouchCount> touch{};
};
struct NdRec1RecState {
  NdRec1Window w;
  uint32_t chk_ctr = 0, neg_ctr = 0, logged = 0, meaning_logged = 0;
  uint32_t last_check = 0, last_neg = 0;
  uint32_t log_tmpl = 0, log_core = 0;  // the epoch interns' sizes at the last log (grow[tmpl core])
  uint32_t log_epoch = 0;               // ... and their epoch (a new epoch: the growth is its size)
  // Check scratch. tmpl_first / tex_first: 1 + the first record index of an id (0 none), flat by id (no node
  // allocations on a check frame).
  std::vector<uint64_t> words;
  std::vector<uint32_t> tmpl_first, tex_first;
  std::vector<std::pair<uint64_t, uint64_t>> tmpl_hash;  // per record: NdFactsTargetHash / NdFactsCoreHash
};
NdRec1RecState g_nd_rec1_rec;

std::string NdRec1Text(const NdDrawRec1& r) {
  std::string bits;
  for (uint32_t b = 0; b < kNdRec1BitCount; ++b)
    if (r.bits >> b & 1u) bits += fmt::format("{}{}", bits.empty() ? "" : "|", kNdRec1BitNames[b]);
  return fmt::format("{{k={:016X}/{:016X} draw={}/{}/{} win={:08X}/{} tmpl={} sh={} tex={} span={}/{} stride={} "
                     "stream={} idb={} st={}/{}/{}/{}/{}/{} bits={}}}",
                     r.mkey[0], r.mkey[1], r.start, r.count, r.base_vertex, r.win, r.q, r.tmpl_id, r.sh_cmd_id,
                     r.texsig, r.sh_off, r.sh_span, r.stride, r.stream, r.id_binding, r.stencil[0], r.stencil[1],
                     r.stencil[2], r.stencil[3], r.stencil[4], r.stencil[5], bits);
}
std::string NdRec1FieldsText(uint64_t mask) {
  std::string s;
  for (uint64_t m = mask; m; m &= m - 1u)
    s += fmt::format("{}{}", s.empty() ? "" : ",", NdRec1FieldName(uint32_t(std::countr_zero(m))));
  return s;
}
}  // namespace

// ---- worker ---------------------------------------------------------------------------------------------------
// NdLiteSwap (worker, recorder idle), a new assembly latched with bit 1: the frame's cvar latches, capacity.
void Gta4NativeGraphicsSystem::NdRec1Latch(NdLiteFrame& a) {
  a.rec1_vc = REXCVAR_GET(gta4_native_vertex_cache_order);
  a.rec1_sampled = REXCVAR_GET(gta4_native_sampled_stage_biases);
  if (a.recs1.capacity() < 8192) [[unlikely]] {  // (a heavy scene exceeds 4096 commands per frame)
    a.recs1.reserve(8192);
    a.rec1_sh.Reserve(4096, 4096 * 24);
    a.rec1_tex.Reserve(4096, 4096 * 6);
  }
  if (a.rec2 && a.facts1.capacity() < 8192) [[unlikely]] a.facts1.reserve(8192);  // (F2: 512 KB)
  // A5 F2 step 1 (nd_rec1.h NdRec1EpochIntern): this assembly's epoch. A new one once the current epoch's tables
  // reached kNdRec1EpochFlipAt keys and the recorder's frame (g_nd_lite_frm, the only other frame object; the
  // recorder is idle during the swap and reads it next) is of the current epoch or carries no records: the table
  // Reset here never holds ids of a frame the recorder may still read.
  const NdLiteFrame& other = g_nd_lite_frm;
  a.rec1_epoch = NdRec1EpochLatch(g_nd_rec1_epoch, NdRec1CoreIntern<NativeCommand>(), NdRec1TmplIntern(),
                                  kNdRec1EpochFlipAt, other.on && other.rec1, other.rec1_epoch);
  NdRec1WorkerState& wk = g_nd_rec1_wk;
  if (!wk.sep_known && provider_) {
    const auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    wk.sep = vulkan_provider->vulkan_device()->properties().separateStencilMaskRef;
    wk.sep_known = true;
  }
}

// The compact span of a draw state's member stream, on the worker: nd_af_shadow.inc NdAfShSpanCompute (the
// computation NdAfShSpan caches) with the worker's own cache (NdAfShSpan's cache is the recorder's).
bool Gta4NativeGraphicsSystem::NdRec1ShSpanW(const NativePipelineState& state, uint32_t stream, uint32_t& off,
                                             uint32_t& span) {
  off = span = 0;
  const NativeShader* vs = state.vertex_shader_resource;
  if (!vs || !state.vertex_declaration_resource || stream >= kVertexStreamCount) return false;
  const uint32_t stride = state.vertex_streams[stream].stride;
  const uint64_t key = NdMix(NdMix(NdMix(0x5A9, vs->hash), state.vertex_declaration_resource->content_hash),
                             uint64_t(stride) << 8 | stream);
  NdRec1WorkerState& wk = g_nd_rec1_wk;
  auto it = wk.spans.find(key);
  if (it == wk.spans.end()) {
    NdRec1WorkerState::Span v;
    v.compact = NdAfShSpanCompute(state, stream, v.off, v.span);
    if (wk.spans.size() >= 4096) wk.spans.clear();  // (never in practice: a few VS / declarations)
    it = wk.spans.emplace(key, v).first;
  }
  off = it->second.off;
  span = it->second.span;
  return it->second.compact;
}

// The heavy fields of a placed A-full X DIP (worker; `core_id` = its core key's id in the frame's epoch, 0 = the
// core intern overflowed; `line` = its F2 facts line (bit 2: sh_cmd_id is the line's rest_id, the same words and
// intern), else null).
void Gta4NativeGraphicsSystem::NdRec1Heavy(NdLiteFrame& fr, const NativeCommand& c, NdDrawRec1& r, uint32_t core_id,
                                           const NdRec1Facts* line) {
  NdRec1WorkerState& wk = g_nd_rec1_wk;
  const NativePipelineState& state = *c.pipeline_state;
  r.bits |= kNdRec1Heavy;
  // Streams: the worker's own hint (QuestWriteRecorderHints) for this snapshot, else GetRequiredVertexStreams
  // (pure; QuestRequiredVertexStreams would bump the recorder's quest_t5_counts_).
  std::array<bool, kVertexStreamCount> required{};
  bool ok;
  const uint32_t hint = c.quest_required_streams;
  if ((hint & 0x80000000u) && c.quest_hint_state == &state) {
    ok = !(hint & 0x40000000u);
    for (uint32_t s = 0; s < kVertexStreamCount; ++s) required[s] = ok && (hint & (1u << s)) != 0;
  } else {
    ok = GetRequiredVertexStreams(state, required);
  }
  uint32_t used = 0, streams = 0, stream = UINT32_MAX;
  for (uint32_t i = 0; i < kVertexStreamCount; ++i) {
    if (!required[i]) continue;
    if (i < 32) used |= 1u << i;
    stream = i;
    ++streams;
  }
  r.id_binding = NdRec1IdBindingByte(ok ? NdAfIdBinding(used) : UINT32_MAX);
  uint32_t stride = 0, sh_off = 0, sh_span = 0;
  if (ok && streams == 1) {
    r.bits |= kNdRec1Stream1;
    r.stream = uint8_t(stream);
    const auto& ss = state.vertex_streams[stream];
    stride = ss.stride;
    r.stride = uint16_t(stride);
    const auto& resource = c.vertex_buffers[stream];
    if (ss.stride && resource && ss.offset < resource->payload.size()) {
      r.bits |= kNdRec1VbOk;
      const NativeShader* vs = state.vertex_shader_resource;
      NdAfMemberKeyPair([](uint64_t hash, uint64_t value) { return NdMix(hash, value); },
                        uint64_t(resource->handle) << 32 ^ resource->generation, uint64_t(ss.offset), ss.stride,
                        state.vertex_declaration_resource ? state.vertex_declaration_resource->content_hash : 0,
                        vs ? vs->hash : 0, uint64_t(c.index_buffer->handle), uint64_t(c.index_buffer->generation),
                        r.start, r.count, r.base_vertex, r.mkey);
    }
    if (NdRec1ShSpanW(state, stream, sh_off, sh_span)) {
      r.bits |= kNdRec1ShCompact;
      r.sh_off = uint16_t(sh_off);
      r.sh_span = uint16_t(sh_span);
    } else {
      sh_off = sh_span = 0;
    }
  }
  const NativeFixedFunctionState& fixed = c.fixed_function_state;
  if (fr.rec1_vc) r.bits |= kNdRec1VcCvar;
  if (NdAfVcOrderIndependent(fixed, r.count, fr.rec1_vc, NativeBlendEnableMask(fixed.blend_controls, 0xFu)))
    r.bits |= kNdRec1VcIndep;
  const NativeStencilMaskRefState front_ref = {fixed.stencil_reference, fixed.stencil_mask, fixed.stencil_write_mask};
  const NativeStencilMaskRefState back_ref = {fixed.back_stencil_reference, fixed.back_stencil_mask,
                                              fixed.back_stencil_write_mask};
  const NativeStencilMaskRefSelection sel =
      SelectNativeStencilMaskRef(fixed.two_sided_stencil != 0, wk.sep, fixed.cull_mode, front_ref, back_ref);
  if (!fixed.stencil_enable || sel.representable) r.bits |= kNdRec1StencilRep;  // (the head proof's test)
  const NativeStencilMaskRefState& back = sel.use_separate_faces ? sel.back : sel.front;
  const uint32_t st[6] = {sel.front.reference, sel.front.compare_mask, sel.front.write_mask,
                          back.reference,      back.compare_mask,      back.write_mask};
  for (int k = 0; k < 6; ++k) r.stencil[k] = uint8_t(st[k]);
  if (NdRec1Fits(st, stride, sh_off, sh_span)) r.bits |= kNdRec1Fit;
  // The template: (core id, the pipeline words draw_pipeline_cache_ verifies), session-wide. core_id 0: the core
  // intern overflowed (counted where it returned 0).
  if (core_id) {
    NdRec1TmplKey k;
    k.core_id = core_id;
    k.identity = c.quest_pipeline_identity;
    k.memo_signature = c.pipeline_memo_signature;
    if ((r.tmpl_id = NdRec1TmplIntern().Of(fr.rec1_epoch).Intern(&k))) r.bits |= kNdRec1TmplOk;
    else ++fr.rec1_tmpl_ovf;  // (Intern returns 0 only past kMax)
  }
  // The shared key's command part and the texture signature, per frame. (F2: the facts line interned the very same
  // words when its draw was retained -- an A-full X draw with shader state -- so its rest_id is this id.)
  if (line && (line->flags & kNdF2Line)) {
    if (line->flags & kNdF2RestOk) {
      r.sh_cmd_id = line->rest_id;
      r.bits |= kNdRec1ShCmdOk;
    }
  } else if (NdRec1ShCmdWords(c, fr.rec1_sampled, wk.words) &&
             (r.sh_cmd_id = fr.rec1_sh.Intern(wk.words.data(), uint32_t(wk.words.size())))) {
    r.bits |= kNdRec1ShCmdOk;
  }
  NdRec1TexWords(c, wk.words);
  if ((r.texsig = fr.rec1_tex.Intern(wk.words.data(), uint32_t(wk.words.size())))) r.bits |= kNdRec1TexOk;
  ++fr.rec1_heavy;
}

// retain_assembled, pipelined branch (worker; asm_frame.on and .rec1 latched), right after NdLiteWorkerWrite pushed
// this command's NdCmdLite record: the record line of the same index.
void Gta4NativeGraphicsSystem::NdRec1WorkerWrite(const NativeCommand& c) {
  NdLiteFrame& fr = g_nd_lite_wk.asm_frame;
  NdRec1WorkerState& wk = g_nd_rec1_wk;
  const bool timed = (++wk.n & 63u) == 0;
  const uint64_t t0 = timed ? QcpuNowNs() : 0;
  const size_t index = fr.recs1.size();
  if (index + 1 != fr.recs.size()) [[unlikely]] fr.rec1_bad = true;  // (never: one record each, same order)
  NdDrawRec1 r = NdRec1Blank();
  NdRec1Handoff& h = g_nd_rec1_af;
  if (!NdAfIsDraw(c.type)) {
    if (h.cmd == &c) h.cmd = nullptr;
    if (NdAfIsBreak(c.type)) r.bits |= kNdRec1Brk;  // (F2: the look-ahead's break, from the record)
    fr.recs1.push_back(r);
    if (fr.rec2) fr.facts1.push_back(NdRec1FactsBlank());
    if (timed) {
      fr.rec1_ns += QcpuNowNs() - t0;
      ++fr.rec1_timed;
    }
    return;
  }
  // (af-cpu w_rec1: draws only -- a non-draw's blank line is in wk_ns/rec only; two clock reads less per
  // non-draw with gta4_quest_nd_af_cpu >= 1)
  NdAfCpuWScope timer(kAfcWRec1, g_nd_af_cpu_level_w.load(std::memory_order_relaxed));
  r.bits |= kNdRec1Valid;
  ++fr.rec1_draws;
  // The hand-off of NdAfWorkerWrite for this very command (address, snapshot, ring frame), consumed here.
  bool core_memo = false, core_hit = false;
  uint64_t vs_hash = 0, ps_hash = 0;
  uint32_t prim = 0;
  NdRec1Facts line = NdRec1FactsBlank();  // A5 F2 (fr.rec2): this draw's facts line
  if (h.cmd == &c && h.state == c.pipeline_state.get() && h.serial == worker_ring_serial_) {
    if (h.moved) [[unlikely]] {  // dyn_m0 moved during the call: no facts (the check excuses Seen / the link)
      r.bits |= kNdRec1Moved;
      ++fr.rec1_moved;
    } else {
      r.bits |= kNdRec1Seen | (h.m0 ? kNdRec1M0 : 0u) | (h.afx ? kNdRec1Afx : 0u) | (h.link ? kNdRec1WLink : 0u);
      core_memo = h.core_memo;
      core_hit = h.core_hit;
      vs_hash = h.vs_hash;
      ps_hash = h.ps_hash;
      prim = h.prim;
      ++fr.rec1_seen;
      if (h.afx) ++fr.rec1_afx;
      if (fr.rec2 && h.facts_ok) line = h.facts;
    }
  }
  h.cmd = nullptr;
  // F2: an A-full X draw's rest id -- the per-frame intern of the shared key's command-only words (the heavy
  // record's sh_cmd_id takes it: one intern per draw).
  if (fr.rec2 && (line.flags & kNdF2Line) && (line.family & 4u) && c.shader_state &&
      NdRec1ShCmdWords(c, fr.rec1_sampled, wk.words) &&
      (line.rest_id = fr.rec1_sh.Intern(wk.words.data(), uint32_t(wk.words.size()))))
    line.flags |= kNdF2RestOk;
  // Light fields: the head proof's command predicates (nd_af_head.inc NdAfHeadProve), worker-time ones only.
  const NativePipelineState* state = c.pipeline_state.get();
  if (c.type == CommandType::kDrawIndexedPrimitive && state && c.shader_state && c.index_buffer &&
      c.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    r.bits |= kNdRec1Dip;
    DrawIndexedPrimitiveCommand draw{};
    std::memcpy(&draw, c.bytes.data(), sizeof(draw));
    r.start = draw.start_index;
    r.count = draw.index_count;
    r.base_vertex = draw.base_vertex;
    const NativeShader* ps = state->pixel_shader_resource;
    if (c.temporal_instance || c.fire_trace || c.bulb_trace || c.phone_trace || c.tv_trace || c.light_trace_id ||
        c.lighting.role != LightPassRole::kNone || (ps && ps->water_surface))
      r.bits |= kNdRec1IsoW;
    const auto& vc = c.shader_state->vertex_constants;
    const auto& pc = c.shader_state->pixel_constants;
    if (vc && pc && vc->byte_size == kVertexConstantsSize && pc->byte_size == kPixelConstantsSize)
      r.bits |= kNdRec1Consts;
    if (draw.primitive_type == uint32_t(xenos::PrimitiveType::kTriangleList) && !draw.primitive_restart_enabled &&
        draw.index_count && !(c.index_buffer->flags & kIndex32Flag) &&
        (uint64_t(draw.start_index) + draw.index_count) * sizeof(uint16_t) <= c.index_buffer->payload.size())
      r.bits |= kNdRec1DrawOk;
  }
  // Placement from the command's own stamp (written by the worker before retain, never by the recorder).
  const NdRec1Stamp stamp = NdRec1StampOf(c);
  if (NdRec1Stamped(stamp)) {
    r.bits |= kNdRec1Placed;
    r.win = stamp.window_offset;
    r.q = uint16_t(stamp.record_k);
    ++fr.rec1_placed;
  }
  // The core key's session id, only for a draw that gets the heavy fields (placed: own stamp now, slot 0 at the
  // back-patch; an unplaced A-full X draw interns nothing): nd_rec1.h NdRec1CoreId, from the worker's role-1
  // memo (NdAfWorkerWrite's NdAfLiteHashes, draws only, in retain order) or rebuilt from the command and the
  // hand-off's hashes. An Intern that returns 0 (past kMax) counts the frame's overflow.
  const auto core_of = [&](const NativeCommand& cmd, bool from_memo, uint64_t vh, uint64_t ph, uint32_t pr) {
    auto& core = NdRec1CoreIntern<NativeCommand>().Of(fr.rec1_epoch);
    auto& memo = NdAfCoreMemo<NativeCommand>(1);
    NdRec1MemoEpoch(memo, wk.memo_epoch, fr.rec1_epoch);  // (F2 step 1: the memo's id is of its epoch)
    const uint32_t id = NdRec1CoreId(memo, core, from_memo, [&] {
      NdAfCoreKey<NativeCommand> k;
      NdDrawFacts f;
      f.vs_hash = vh;
      f.ps_hash = ph;
      f.prim = pr;
      NdAfCoreKeyFill(k, cmd, f);
      return core.Intern(&k);
    });
    if (!id) ++fr.rec1_tmpl_ovf;
    return id;
  };
  const uint32_t heavy_mask = kNdRec1Dip | kNdRec1Afx;
  if ((r.bits & heavy_mask) == heavy_mask && (r.bits & kNdRec1Placed))
    NdRec1Heavy(fr, c, r, core_of(c, core_memo, vs_hash, ps_hash, prim), fr.rec2 ? &line : nullptr);
  // Slot-0 back-patch (one draw late): the previous draw becomes slot 0 of this draw's window exactly when the
  // look-ahead's placed() would say so (nd_rec1.h NdRec1Slot0By: this draw is its first draw successor).
  const uint32_t prev = fr.rec1_prev_draw;
  if (prev != UINT32_MAX && prev < index && prev < fr.ptrs.size()) {
    NdDrawRec1& p = fr.recs1[prev];
    const NativeCommand& pc = *static_cast<const NativeCommand*>(fr.ptrs[prev]);
    if (NdRec1Slot0By(NdRec1StampOf(pc), stamp)) {
      p.bits |= kNdRec1Placed | kNdRec1Slot0;
      p.win = stamp.window_offset;
      p.q = 0;
      ++fr.rec1_placed;
      ++fr.rec1_slot0;
      // Its core key: the memo's when both lite hashes ran and this draw's was a hit (nd_rec1.h
      // NdRec1Slot0FromMemo); else rebuilt from its command (still hot) and its hand-off's hashes.
      if ((p.bits & heavy_mask) == heavy_mask)
        NdRec1Heavy(fr, pc, p,
                    core_of(pc, NdRec1Slot0FromMemo(fr.rec1_prev_memo, core_memo, core_hit), fr.rec1_prev_vs,
                            fr.rec1_prev_ps, fr.rec1_prev_prim),
                    fr.rec2 && prev < fr.facts1.size() ? &fr.facts1[prev] : nullptr);
    }
  }
  fr.rec1_prev_draw = uint32_t(index);
  fr.rec1_prev_memo = core_memo;
  fr.rec1_prev_vs = vs_hash;
  fr.rec1_prev_ps = ps_hash;
  fr.rec1_prev_prim = prim;
  fr.recs1.push_back(r);
  if (fr.rec2) fr.facts1.push_back(line);
  if (timed) {
    fr.rec1_ns += QcpuNowNs() - t0;
    ++fr.rec1_timed;
  }
}

// ---- recorder -------------------------------------------------------------------------------------------------
// NdLitePlanBegin (PrepareFrameTextures), every frame: the cmd_touch latch, the record view reset.
void Gta4NativeGraphicsSystem::NdRec1RecLatch() {
  const uint32_t m46 = REXCVAR_GET(gta4_quest_m46);
  g_nd_cmd_touch_on = (m46 & kNdM46Rec1) != 0;
  nd_rec1_view_ = nullptr;
  nd_rec1_check_frame_ = false;
  NdF2State& s = g_nd_f2;  // Nothing is served until NdRec1Accept takes a frame with facts lines
  s.latched = (m46 & (kNdM46Rec1 | kNdM46F2)) == (kNdM46Rec1 | kNdM46F2);
  s.no_pf = (m46 & kNdM46F2NoPf) != 0;
  s.on = s.frame = s.check = false;
  s.recs1 = nullptr;
  s.facts1 = nullptr;
  s.n = 0;
  g_nd_f30.on = REXCVAR_GET(gta4_quest_m46_f3_census);  // A5 F3-0 (nd_af_head.inc; log only)
}

// NdLitePlanBegin, a frame latched with bit 1: `why` = the lite rules' fallback (kNdLiteFbCount: accepted; the
// plans' distrust is not ours) -- the records are accepted for this frame (until NdEndFrame) or counted.
void Gta4NativeGraphicsSystem::NdRec1Accept(const NdLiteFrame& f, uint32_t why, uint32_t submitted_frame) {
  NdRec1Window& w = g_nd_rec1_rec.w;
  ++w.rec1_frames;
  if (why == kNdLiteFbCount && f.recs1.size() != f.recs.size()) why = kNdRec1FbSize;
  if (why == kNdLiteFbCount && f.rec1_bad) why = kNdRec1FbBad;
  if (why != kNdLiteFbCount) {
    ++w.fb[std::min<uint32_t>(why, kNdRec1FbCount - 1)];
    return;
  }
  ++w.valid;
  w.recs += f.recs1.size();
  w.draws += f.rec1_draws;
  w.seen += f.rec1_seen;
  w.afx += f.rec1_afx;
  w.placed += f.rec1_placed;
  w.slot0 += f.rec1_slot0;
  w.heavy += f.rec1_heavy;
  w.wk_ns += f.rec1_ns;
  w.wk_timed += f.rec1_timed;
  w.sh_ids += f.rec1_sh.size();
  w.tex_ids += f.rec1_tex.size();
  w.sh_ovf += f.rec1_sh.overflow;
  w.tex_ovf += f.rec1_tex.overflow;
  w.moved += f.rec1_moved;
  w.tmpl_ovf_frames += f.rec1_tmpl_ovf != 0;
  nd_rec1_view_ = &f;
  nd_rec1_view_frame_ = submitted_frame;
  const uint32_t chk = REXCVAR_GET(gta4_quest_m46_check);
  nd_rec1_check_frame_ = chk && ++g_nd_rec1_rec.chk_ctr % chk == 0;
  // The facts lines of this frame (one per command, as the records) for the look-ahead and the feed;
  // NdAfRunsLatch decides whether this A-full frame takes them. The memo's rest ids are this frame's.
  NdF2State& s = g_nd_f2;
  if (s.latched && f.rec2 && f.facts1.size() == f.recs1.size() && f.recs1.size() == current_frame_.size() &&
      f.ptrs.size() == f.recs1.size()) {
    // Record i is command i (the lite rules matched ptrs against the walk's array; here directly against
    // current_frame_, ~5k pointer compares).
    bool same = true;
    for (size_t i = 0; same && i < f.ptrs.size(); ++i) same = f.ptrs[i] == &Cmd(i);
    if (!same) {
      ++s.w.ptr_bad;
      return;
    }
    s.on = true;
    s.recs1 = f.recs1.data();
    s.facts1 = f.facts1.data();
    s.n = f.recs1.size();
    s.sampled = f.rec1_sampled;
    s.NewFrame();
    s.chk_n = REXCVAR_GET(gta4_quest_m46_f2_check);  // (NdAfRunsLatch counts the frames it admits)
  }
}

// nd_fog.inc own_bindings / its restart undo (PrepareFrameTextures): the recorder edited `command`'s fetch words
// (`hint` = its likely index): its record's sh_cmd_id no longer describes the command (ShCmdOk off, Edited).
void Gta4NativeGraphicsSystem::NdRec1NoteEdit(const NativeCommand* command, size_t hint) {
  if (!nd_rec1_view_ || nd_rec1_view_ != &g_nd_lite_frm || !command) [[likely]] return;
  NdLiteFrame& f = g_nd_lite_frm;
  size_t i = hint < f.ptrs.size() && f.ptrs[hint] == command ? hint : SIZE_MAX;
  for (size_t k = 0; i == SIZE_MAX && k < f.ptrs.size(); ++k)
    if (f.ptrs[k] == command) i = k;
  if (i >= f.recs1.size()) return;
  f.recs1[i].bits = (f.recs1[i].bits | kNdRec1Edited) & ~kNdRec1ShCmdOk;
  if (i < f.facts1.size()) f.facts1[i].flags &= uint16_t(~kNdF2RestOk);  // (F2: its rest id is stale too)
  ++g_nd_rec1_rec.w.edits;
}

// NdAfRunsBeforeDraw on a check frame, after the look-ahead (`members[0]` = the head; one target): equal sh_cmd_id
// => equal observe-mode BuildSharedConstantKey outside the recorder-time fields (by meaning).
void Gta4NativeGraphicsSystem::NdRec1CheckRunShared(const std::vector<size_t>& members,
                                                    const NativeRenderingTarget& target) {
  if (!nd_rec1_view_ || !nd_rec1_check_frame_ || members.size() < 2 || !provider_) return;
  const NdLiteFrame& f = *nd_rec1_view_;
  NdRec1RecState& rs = g_nd_rec1_rec;
  NdRec1Window& w = rs.w;
  const size_t head = members[0];
  if (head >= f.recs1.size() || head >= current_frame_.size()) return;
  const uint32_t ok = kNdRec1ShCmdOk;
  const NdDrawRec1& hr = f.recs1[head];
  if (!(hr.bits & ok)) return;
  // The ids were built with the latched gta4_native_sampled_stage_biases; BuildSharedConstantKey reads it
  // live: moved since the latch, the implication does not hold.
  if (f.rec1_sampled != REXCVAR_GET(gta4_native_sampled_stage_biases)) {
    ++w.na[kNdRec1NaSmp];
    return;
  }
  // ps41' under R4 (nd_r4_cmd_): BuildSharedConstantKey takes NdR4SharedKey's colour outputs, which the ids leave
  // out (R113R8Gather excludes it too).
  if (nd_r4_cmd_ == &Cmd(head)) {
    ++w.sh_skip;
    return;
  }
  const uint32_t compact_mode = REXCVAR_GET(gta4_quest_compact_shared_key);
  const auto key_of = [&](const NativeCommand& c, NativeSharedConstantSemanticKey& k) {
    bool compact = false;
    if (!BuildSharedConstantKey(c, target, target.width, target.height, target.logical_width, target.logical_height,
                                target.samples, compact_mode, true, k, compact))
      return false;
    // The recorder-time fields (R3): descriptor indices / epochs / page / copy / backend, split_postfx_applied.
    k.texture_descriptor_indices.fill(0);
    k.sampler_descriptor_indices.fill(0);
    k.image_descriptor_epoch = k.sampler_descriptor_epoch = k.cached_descriptor_epoch = 0;
    k.descriptor_copy = 0;
    k.descriptor_page = 0;
    k.descriptor_backend = 0;
    k.split_postfx_applied = 0;
    return true;
  };
  NativeSharedConstantSemanticKey hk{};
  bool have_head = false;
  const NativeCommand& hc = Cmd(head);
  for (size_t m = 1; m < members.size(); ++m) {
    const size_t j = members[m];
    if (j >= f.recs1.size() || j >= current_frame_.size()) continue;
    const NdDrawRec1& mr = f.recs1[j];
    if (!(mr.bits & ok) || mr.sh_cmd_id != hr.sh_cmd_id) continue;
    const NativeCommand& mc = Cmd(j);
    // Recorder-time inputs the key reads that the id leaves out must agree for the implication to hold.
    if (mc.temporal_composite_mode != hc.temporal_composite_mode ||
        mc.temporal_scene_binding != hc.temporal_scene_binding || nd_r4_cmd_ == &mc) {
      ++w.sh_skip;
      continue;
    }
    if (!have_head) {
      if (!key_of(hc, hk)) {
        ++w.sh_skip;
        return;
      }
      have_head = true;
    }
    NativeSharedConstantSemanticKey mk{};
    if (!key_of(mc, mk)) {
      ++w.sh_skip;
      continue;
    }
    ++w.sh_pairs;
    if (!(mk == hk)) {
      ++w.sh_bad;
      if (rs.meaning_logged < kNdRec1LogMax) {
        ++rs.meaning_logged;
        NdLog(fmt::format("nd-rec1 MEANING f={} what=sh_cmd i={} j={} id={}", diagnostic_submitted_frame_, head, j,
                          hr.sh_cmd_id));
      }
    }
  }
}

// The record command `index` should hold, recomputed on the recorder with the consumers' own code. `rec` = the
// record under test (its ids are verified against the interns, the copied-through fields taken from it); `na`
// (out) = the fields this frame cannot check for this record.
void Gta4NativeGraphicsSystem::NdRec1Expect(const NativeCommand& c, size_t index, const NdDrawRec1& rec,
                                            NdDrawRec1& e, uint64_t& na) {
  const NdLiteFrame& f = *nd_rec1_view_;
  NdRec1RecState& rs = g_nd_rec1_rec;
  e = NdRec1Blank();
  na = 0;
  if (!NdAfIsDraw(c.type)) {
    if (NdAfIsBreak(c.type)) e.bits |= kNdRec1Brk;  // (F2: the look-ahead's break)
    return;
  }
  e.bits = kNdRec1Valid | (rec.bits & (kNdRec1M0 | kNdRec1WLink | kNdRec1VcCvar | kNdRec1Edited | kNdRec1Moved));
  // The head proof's command predicates (nd_af_head.inc NdAfHeadProve 191-219), worker-time ones.
  const bool dip = c.type == CommandType::kDrawIndexedPrimitive && c.pipeline_state && c.shader_state &&
                   c.index_buffer && c.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand);
  DrawIndexedPrimitiveCommand draw{};
  if (dip) {
    e.bits |= kNdRec1Dip;
    std::memcpy(&draw, c.bytes.data(), sizeof(draw));
    e.start = draw.start_index;
    e.count = draw.index_count;
    e.base_vertex = draw.base_vertex;
    if (c.temporal_instance || c.fire_trace || c.bulb_trace || c.phone_trace || c.tv_trace || c.light_trace_id ||
        c.lighting.role != LightPassRole::kNone)
      e.bits |= kNdRec1IsoW;
    const NativeShader* ps = c.pipeline_state->pixel_shader_resource;
    if (ps && ps->water_surface) e.bits |= kNdRec1IsoW;
    if (!(!c.shader_state->vertex_constants || !c.shader_state->pixel_constants ||
          c.shader_state->vertex_constants->byte_size != kVertexConstantsSize ||
          c.shader_state->pixel_constants->byte_size != kPixelConstantsSize))
      e.bits |= kNdRec1Consts;
    if (!(draw.primitive_type != uint32_t(xenos::PrimitiveType::kTriangleList) || draw.primitive_restart_enabled ||
          !draw.index_count || (c.index_buffer->flags & kIndex32Flag) ||
          (uint64_t(draw.start_index) + draw.index_count) * sizeof(uint16_t) > c.index_buffer->payload.size()))
      e.bits |= kNdRec1DrawOk;
  }
  // The look-ahead's placement (nd_rec1.h NdAfPlacedOf, the function NdAfRunsBeforeDraw calls).
  uint32_t window = 0, q = 0;
  const int placed = NdAfPlacedOf(
      current_frame_.size(), index, [&](size_t k) { return NdRec1StampOf(Cmd(k)); },
      [&](size_t k) { return NdAfIsDraw(Cmd(k).type); }, window, q);
  if (placed != kNdAfPlacedNone) {
    e.bits |= kNdRec1Placed | (placed == kNdAfPlacedSlot0 ? kNdRec1Slot0 : 0u);
    e.win = window;
    e.q = uint16_t(q);
  }
  // Seen (nd_rec1.h NdRec1ExpectSeen): a draw placed by its own stamp has it unless Moved.
  NdRec1ExpectSeen(placed, rec.bits, e.bits, na);
  // Afx: NdFactsOf's family bit 2 under the same dyn_m0 latch (else not checkable this frame); none without Seen.
  const bool m0_now = g_nd_afx_dyn_m0.load(std::memory_order_relaxed);
  if (rec.bits & kNdRec1Seen) {
    if (((rec.bits & kNdRec1M0) != 0) == m0_now) {
      if (NdFactsOf(c, false).family & 4u) e.bits |= kNdRec1Afx;
    } else {
      na |= NdRec1BitField(kNdRec1BitAfx);
      e.bits |= rec.bits & kNdRec1Afx;
      ++rs.w.na[kNdRec1NaM0];
    }
  }
  const uint32_t heavy_mask = kNdRec1Dip | kNdRec1Afx | kNdRec1Placed;
  if ((e.bits & heavy_mask) != heavy_mask) return;
  e.bits |= kNdRec1Heavy;
  const NativePipelineState& state = *c.pipeline_state;
  // Streams and the ID binding (head proof 224-236: QuestRequiredVertexStreams' truth, NdAfIdBindingOf).
  std::array<bool, kVertexStreamCount> required{};
  const bool ok = GetRequiredVertexStreams(state, required);
  uint32_t stream = UINT32_MAX, streams = 0;
  for (uint32_t i = 0; i < kVertexStreamCount; ++i) {
    if (!required[i]) continue;
    stream = i;
    ++streams;
  }
  e.id_binding = NdRec1IdBindingByte(NdAfIdBindingOf(state));
  uint32_t stride = 0, sh_off = 0, sh_span = 0;
  if (ok && streams == 1) {
    e.bits |= kNdRec1Stream1;
    e.stream = uint8_t(stream);
    const auto& stream_state = state.vertex_streams[stream];
    const auto& resource = c.vertex_buffers[stream];
    stride = stream_state.stride;
    e.stride = uint16_t(stride);
    if (!(!stream_state.stride || !resource || stream_state.offset >= resource->payload.size())) {
      e.bits |= kNdRec1VbOk;
      const NativeShader* vs = state.vertex_shader_resource;
      for (int vc = 0; vc < 2; ++vc)
        e.mkey[vc] = NdAfMemberKeyOf(
            [](uint64_t hash, uint64_t value) { return NdMix(hash, value); },
            uint64_t(resource->handle) << 32 ^ resource->generation, uint64_t(stream_state.offset),
            stream_state.stride,
            state.vertex_declaration_resource ? state.vertex_declaration_resource->content_hash : 0,
            vs ? vs->hash : 0, uint64_t(c.index_buffer->handle), uint64_t(c.index_buffer->generation),
            draw.start_index, draw.index_count, draw.base_vertex, vc != 0);
    }
    NdShSpan sp;  // (NdAfShSpan's computation without its cache: no shadow-state side effect)
    if ((sp.compact = NdAfShSpanCompute(state, stream, sp.off, sp.span))) {
      e.bits |= kNdRec1ShCompact;
      e.sh_off = uint16_t(sp.off);
      e.sh_span = uint16_t(sp.span);
      sh_off = sp.off;
      sh_span = sp.span;
    }
  }
  // The vertex-cache predicate with the live cvar (a hot reload since the latch: not checkable).
  const NativeFixedFunctionState& fixed = c.fixed_function_state;
  const bool vc_now = REXCVAR_GET(gta4_native_vertex_cache_order);
  if (((rec.bits & kNdRec1VcCvar) != 0) == vc_now) {
    if (NdAfVcOrderIndependent(fixed, draw.index_count, vc_now, NativeBlendEnableMask(fixed.blend_controls, 0xFu)))
      e.bits |= kNdRec1VcIndep;
  } else {
    na |= NdRec1BitField(kNdRec1BitVcIndep);
    e.bits |= rec.bits & kNdRec1VcIndep;
    ++rs.w.na[kNdRec1NaVc];
  }
  // The stencil state BindCommonDrawState would set (head proof 277-286).
  uint32_t st[6] = {};
  if (provider_) {
    const NativeStencilMaskRefState front_ref = {fixed.stencil_reference, fixed.stencil_mask, fixed.stencil_write_mask};
    const NativeStencilMaskRefState back_ref = {fixed.back_stencil_reference, fixed.back_stencil_mask,
                                                fixed.back_stencil_write_mask};
    const NativeStencilMaskRefSelection sel = SelectNativeStencilMaskRef(
        fixed.two_sided_stencil != 0,
        static_cast<ui::vulkan::VulkanProvider*>(provider_.get())->vulkan_device()->properties().separateStencilMaskRef,
        fixed.cull_mode, front_ref, back_ref);
    if (!fixed.stencil_enable || sel.representable) e.bits |= kNdRec1StencilRep;  // (head proof: kNdAfHeadStencil)
    const NativeStencilMaskRefState& back = sel.use_separate_faces ? sel.back : sel.front;
    const uint32_t v[6] = {sel.front.reference, sel.front.compare_mask, sel.front.write_mask,
                           back.reference,      back.compare_mask,      back.write_mask};
    for (int k = 0; k < 6; ++k) {
      st[k] = v[k];
      e.stencil[k] = uint8_t(v[k]);
    }
  } else {
    na |= NdRec1FieldBit(kNdRec1FStencil) | NdRec1BitField(kNdRec1BitStencilRep) | NdRec1BitField(kNdRec1BitFit);
    std::memcpy(e.stencil, rec.stencil, sizeof(e.stencil));
    e.bits |= rec.bits & (kNdRec1StencilRep | kNdRec1Fit);
    ++rs.w.na[kNdRec1NaStencil];
  }
  if (provider_ && NdRec1Fits(st, stride, sh_off, sh_span)) e.bits |= kNdRec1Fit;
  // Ids (nd_rec1.h NdRec1VerifyId): the record's id must name exactly the key rebuilt from the command; id 0 without
  // its Ok bit is excused only by an intern overflow of this frame.
  const auto verify = [&](uint32_t rec_id, uint32_t ok_bit, bool holds, bool none_ok, uint32_t& out_id,
                          uint32_t field) {
    if (NdRec1VerifyId(rec.bits, rec_id, ok_bit, holds, none_ok, field, e.bits, out_id, na)) ++rs.w.na[kNdRec1NaOvf];
  };
  {  // tmpl: the template entry holds (core id, identity, signature) of this command and the core entry its key --
     // in the tables of the frame's epoch, which must still belong to it (F2 step 1; else nothing holds).
    bool holds = false;
    const auto& tmpl = NdRec1TmplIntern().Of(f.rec1_epoch);
    const auto& core = NdRec1CoreIntern<NativeCommand>().Of(f.rec1_epoch);
    const bool epoch_ok = tmpl.Epoch() == f.rec1_epoch && core.Epoch() == f.rec1_epoch;
    if (epoch_ok && rec.tmpl_id && rec.tmpl_id <= tmpl.published()) {
      NdRec1TmplKey tk;
      std::memcpy(&tk, tmpl.At(rec.tmpl_id).b, sizeof(tk));
      if (tk.identity == c.quest_pipeline_identity && tk.memo_signature == c.pipeline_memo_signature) {
        NdAfCoreKey<NativeCommand> k;
        NdDrawFacts ff = NdFactsOf(c, false);
        NdAfCoreKeyFill(k, c, ff);
        holds = core.Holds(tk.core_id, &k);
      }
    }
    // (no TmplOk is excused only by a core / template intern overflow on this frame's fill)
    verify(rec.tmpl_id, kNdRec1TmplOk, holds, f.rec1_tmpl_ovf != 0, e.tmpl_id, kNdRec1FTmpl);
  }
  // sh_cmd with the consumers' live gta4_native_sampled_stage_biases: moved since the frame's latch, the
  // field is not checkable.
  const bool sampled_now = REXCVAR_GET(gta4_native_sampled_stage_biases);
  if (rec.bits & kNdRec1Edited) {  // the recorder edited the fetch words after the fill: ShCmdOk off
    na |= NdRec1FieldBit(kNdRec1FShCmd);
    e.sh_cmd_id = rec.sh_cmd_id;
    ++rs.w.na[kNdRec1NaEdit];
  } else if (sampled_now != f.rec1_sampled) {
    na |= NdRec1FieldBit(kNdRec1FShCmd) | NdRec1BitField(kNdRec1BitShCmdOk);
    e.sh_cmd_id = rec.sh_cmd_id;
    e.bits |= rec.bits & kNdRec1ShCmdOk;
    ++rs.w.na[kNdRec1NaSmp];
  } else {
    const bool have = NdRec1ShCmdWords(c, sampled_now, rs.words);
    const bool holds = have && f.rec1_sh.Holds(rec.sh_cmd_id, rs.words.data(), uint32_t(rs.words.size()));
    if (!have && !(rec.bits & kNdRec1ShCmdOk)) e.sh_cmd_id = rec.sh_cmd_id;  // (no shader state: none, by design)
    else verify(rec.sh_cmd_id, kNdRec1ShCmdOk, holds, f.rec1_sh.overflow != 0, e.sh_cmd_id, kNdRec1FShCmd);
  }
  {
    NdRec1TexWords(c, rs.words);
    const bool holds = f.rec1_tex.Holds(rec.texsig, rs.words.data(), uint32_t(rs.words.size()));
    verify(rec.texsig, kNdRec1TexOk, holds, f.rec1_tex.overflow != 0, e.texsig, kNdRec1FTexsig);
  }
}

// NdEndFrame on a check frame: every record against its command; the ids by meaning; WLink's implication; the
// negative control.
void Gta4NativeGraphicsSystem::NdRec1Check() {
  const NdLiteFrame& f = *nd_rec1_view_;
  NdRec1RecState& rs = g_nd_rec1_rec;
  NdRec1Window& w = rs.w;
  const size_t n = f.recs1.size();
  if (current_frame_.size() != n || f.ptrs.size() != n) {
    ++w.chk_skip;
    return;
  }
  for (size_t i = 0; i < n; ++i)
    if (f.ptrs[i] != &current_frame_[i]) {
      ++w.chk_skip;
      return;
    }
  const uint64_t t0 = QcpuNowNs();
  ++w.check;
  const uint32_t neg = REXCVAR_GET(gta4_quest_m46_check_neg);
  const uint32_t cfg = REXCVAR_GET(gta4_quest_m46_check) << 8 | neg;
  if (cfg != rs.last_check) rs.logged = rs.meaning_logged = 0;  // (a new setting logs its first diffs again)
  rs.last_check = cfg;
  // F2 step 1: the frame's epoch tables must still be its own (a flip never resets a table a readable frame
  // uses); otherwise every template id of the frame is bad (NdRec1Expect: nothing holds).
  {
    const auto& tmpl = NdRec1TmplIntern().Of(f.rec1_epoch);
    const auto& core = NdRec1CoreIntern<NativeCommand>().Of(f.rec1_epoch);
    if (tmpl.Epoch() != f.rec1_epoch || core.Epoch() != f.rec1_epoch) [[unlikely]] {
      ++w.epoch_bad;
      if (rs.logged < kNdRec1LogMax) {
        ++rs.logged;
        NdLog(fmt::format("nd-rec1 EPOCH f={} frame_epoch={} tables={}/{}", diagnostic_submitted_frame_,
                          f.rec1_epoch, tmpl.Epoch(), core.Epoch()));
      }
    }
  }
  rs.tmpl_first.assign(size_t(NdRec1TmplIntern().Of(f.rec1_epoch).published()) + 1u, 0u);
  rs.tex_first.assign(size_t(f.rec1_tex.size()) + 1u, 0u);
  rs.tmpl_hash.assign(n, {0, 0});
  const bool m0_now = g_nd_afx_dyn_m0.load(std::memory_order_relaxed);
  size_t last_w = SIZE_MAX, neg_at = SIZE_MAX;  // last_w: the last draw NdAfWorkerWrite ran for (Seen or Moved)
  const auto meaning = [&](const char* what, size_t i, size_t j) {
    if (rs.meaning_logged >= kNdRec1LogMax) return;
    ++rs.meaning_logged;
    NdLog(fmt::format("nd-rec1 MEANING f={} what={} i={} j={}", diagnostic_submitted_frame_, what, i, j));
  };
  for (size_t i = 0; i < n; ++i) {
    const NativeCommand& c = Cmd(i);
    const NdDrawRec1& r = f.recs1[i];
    NdDrawRec1 e;
    uint64_t na = 0;
    NdRec1Expect(c, i, r, e, na);
    ++w.chk_recs;
    if (const uint64_t d = NdRec1Compare(r, e, kNdRec1CopiedFields | na, w.bad.data())) {
      ++w.bad_recs;
      if (rs.logged < kNdRec1LogMax) {
        ++rs.logged;
        NdLog(fmt::format("nd-rec1 MISMATCH f={} i={} fields={} rec={} exp={}", diagnostic_submitted_frame_, i,
                          NdRec1FieldsText(d), NdRec1Text(r), NdRec1Text(e)));
      }
    }
    if (neg_at == SIZE_MAX && (r.bits & kNdRec1Heavy) && (e.bits & kNdRec1Heavy)) neg_at = i;
    // WLink => items 1-5 of NdRunLinkFail against the previous draw the worker saw (only the implication: the
    // worker's banks / list decide the rest). Not checkable (na link): that draw is Moved (its facts are
    // unknown), or this one's or its dyn_m0 stamp differs from the recorder's latch (the worker took each one's
    // family under its own stamp).
    if (r.bits & kNdRec1WLink) {
      const uint32_t pb = last_w != SIZE_MAX ? f.recs1[last_w].bits : 0u;
      if (((r.bits & kNdRec1M0) != 0) != m0_now ||
          (last_w != SIZE_MAX && ((pb & kNdRec1Moved) || ((pb & kNdRec1M0) != 0) != m0_now))) {
        ++w.na[kNdRec1NaLink];
      } else {
        ++w.link_chk;
        bool good = false;
        if (last_w != SIZE_MAX && (pb & kNdRec1Afx) && (r.bits & kNdRec1Afx)) {
          NdDrawFacts a = NdFactsOf(Cmd(last_w)), b = NdFactsOf(c);
          a.isolated = b.isolated = false;  // items 6-8 are the recorder's
          a.page = b.page = 0;
          a.shared_rest = b.shared_rest = 1;
          good = NdRunLinkFail(a, b, kNdKeyAfullX) == kNdLinkOk;
        }
        if (!good) {
          ++w.link_bad;
          meaning("wlink", last_w == SIZE_MAX ? i : last_w, i);
        }
      }
    }
    if (r.bits & (kNdRec1Seen | kNdRec1Moved)) last_w = i;
    // Equal tmpl_id => equal run-key hashes and pipeline words.
    if ((r.bits & kNdRec1TmplOk) && r.tmpl_id && r.tmpl_id < rs.tmpl_first.size()) {
      const NdDrawFacts ff = NdFactsOf(c);
      rs.tmpl_hash[i] = {ff.target, ff.core};
      uint32_t& first = rs.tmpl_first[r.tmpl_id];
      if (!first) {
        first = uint32_t(i) + 1u;
      } else {
        const size_t j = first - 1u;
        const NativeCommand& o = Cmd(j);
        ++w.tmpl_pairs;
        if (rs.tmpl_hash[j] != rs.tmpl_hash[i] || o.quest_pipeline_identity != c.quest_pipeline_identity ||
            o.pipeline_memo_signature != c.pipeline_memo_signature) {
          ++w.tmpl_bad;
          meaning("tmpl", j, i);
        }
      }
    }
    // Equal texsig => equal used mask and generations (compared on the commands directly).
    if ((r.bits & kNdRec1TexOk) && r.texsig && r.texsig < rs.tex_first.size()) {
      uint32_t& first = rs.tex_first[r.texsig];
      if (!first) {
        first = uint32_t(i) + 1u;
      } else {
        const size_t j = first - 1u;
        const NativeCommand& o = Cmd(j);
        bool same = o.used_texture_mask == c.used_texture_mask && o.textures.size() == c.textures.size();
        for (uint32_t s = 0; same && s < c.textures.size() && s < 32u; ++s) {
          if (!(c.used_texture_mask >> s & 1u)) continue;
          const uint64_t ga = c.textures[s] ? c.textures[s]->generation : 0;
          const uint64_t gb = o.textures[s] ? o.textures[s]->generation : 0;
          same = ga == gb;
        }
        ++w.tex_pairs;
        if (!same) {
          ++w.tex_bad;
          meaning("texsig", j, i);
        }
      }
    }
  }
  // Negative control: one field of a COPY of the first heavy record (rotating over the recomputed fields).
  if (neg) {
    if (neg_at == SIZE_MAX) {
      ++w.neg_na;
    } else {
      const uint32_t field =
          neg == 1 ? kNdRec1NegFields[rs.neg_ctr++ % kNdRec1NegFieldCount]
                   : (neg - 2 < kNdRec1FieldCount ? neg - 2 : kNdRec1NegFields[0]);
      NdDrawRec1 copy = f.recs1[neg_at];
      NdRec1NegFlip(copy, field);
      NdDrawRec1 e;
      uint64_t na = 0;
      const auto na_live = w.na;  // (the copy's N/A fields are not counted twice)
      NdRec1Expect(Cmd(neg_at), neg_at, copy, e, na);
      w.na = na_live;
      if ((kNdRec1CopiedFields | na) & NdRec1FieldBit(field)) {
        ++w.neg_na;
      } else {
        ++w.neg_runs;
        if (NdRec1Diff(copy, e, kNdRec1CopiedFields | na) & NdRec1FieldBit(field)) {
          ++w.neg_caught;
        } else if (rs.logged < kNdRec1LogMax) {
          ++rs.logged;
          NdLog(fmt::format("nd-rec1 NEG-MISSED f={} i={} field={}", diagnostic_submitted_frame_, neg_at,
                            NdRec1FieldName(field)));
        }
      }
    }
  }
  w.chk_ns += QcpuNowNs() - t0;
}

// NdEndFrame (after NdAfRunsEndFrame): the check on its frames, the view ends; the cmd_touch window; the logs.
namespace {
// A5 F3-0 (nd_af_head.inc NdF30Note): a census frame ended; the m46-f30 line every 300 of them. m46-f30
//   frames= walks_pf= calls_pf= served_pf= fb[index need edit]= why_served=<why:pf,..> vci[r u p a]=
//     pipe: calls_pf= eq_pf= no_tmpl_pf= tmpl_head_pf= memo_hit_pf= memo_wrong= ceil_pf=
void NdF30EndFrame() {
  NdF30Census& z = g_nd_f30;
  if (++z.frames < 300) return;
  const double n = double(z.frames);
  std::string why;
  for (uint32_t i = 0; i < kNdAfHeadWhyCount; ++i)
    if (z.why_served[i])
      why += fmt::format("{}{}:{:.1f}", why.empty() ? "" : ",", kNdAfHeadWhyNames[i], double(z.why_served[i]) / n);
  NdLog(fmt::format(
      "m46-f30 frames={} walks_pf={:.1f} calls_pf={:.1f} served_pf={:.1f} fb[index need edit]={:.1f},{:.1f},{:.1f} "
      "why_served={} vci[r u p a]={:.1f},{:.1f},{:.1f},{:.1f} pipe: calls_pf={:.1f} eq_pf={:.1f} no_tmpl_pf={:.1f} "
      "tmpl_head_pf={:.1f} memo_hit_pf={:.1f} memo_wrong={} ceil_pf={:.1f}",
      z.frames, z.walks / n, z.calls / n, z.served / n, z.fb_index / n, z.fb_need / n, z.fb_edit / n,
      why.empty() ? "-" : why, z.vci[0] / n, z.vci[1] / n, z.vci[2] / n, z.vci[3] / n, z.pipe_calls / n,
      z.pipe_eq / n, z.no_tmpl / n, z.tmpl_head / n, z.memo_hit / n, z.memo_wrong, z.ceil / n));
  const bool on = z.on;
  z = NdF30Census{};
  z.on = on;
}
}  // namespace

void Gta4NativeGraphicsSystem::NdRec1EndFrame() {
  NdRec1RecState& rs = g_nd_rec1_rec;
  NdRec1Window& w = rs.w;
  if (nd_rec1_view_ && nd_rec1_check_frame_) [[unlikely]] NdRec1Check();
  nd_rec1_view_ = nullptr;
  nd_rec1_check_frame_ = false;
  NdF2State& f2 = g_nd_f2;  // The frame's arrays end with the view
  if (f2.on) f2.w.memo_size += f2.memo.size();
  if (f2.on && g_nd_f30.on) [[unlikely]] NdF30EndFrame();  // A5 F3-0 census window
  f2.on = f2.frame = f2.check = false;
  f2.recs1 = nullptr;
  f2.facts1 = nullptr;
  f2.n = 0;
  if (!g_nd_cmd_touch_on && !REXCVAR_GET(gta4_quest_m46_check)) [[likely]] {
    if (w.frames) NdRec1Log();  // (the last window after switching off)
    // A frame still latched with bit 1 after it went off was accepted into an empty window: dropped, not
    // carried into the next one.
    else if (w.rec1_frames) [[unlikely]] w = NdRec1Window{};
    return;
  }
  ++w.frames;
  if (g_nd_cmd_touch_on) {
    ++w.touch_frames;
    for (uint32_t k = 0; k < kNdTouchCount; ++k) {
      w.touch[k] += g_nd_cmd_touch[k];
      g_nd_cmd_touch[k] = 0;
    }
  }
  if (w.frames >= kNdRec1LogFrames) NdRec1Log();
}

void Gta4NativeGraphicsSystem::NdRec1Log() {
  NdRec1RecState& rs = g_nd_rec1_rec;
  NdRec1Window& w = rs.w;
  if (!w.frames) return;
  std::string fb, bad, na;
  for (uint32_t k = 0; k < kNdRec1FbCount; ++k) fb += (k ? "," : "") + std::to_string(w.fb[k]);
  for (uint32_t k = 0; k < kNdRec1FieldCount; ++k)
    if (w.bad[k]) bad += fmt::format("{}{}:{}", bad.empty() ? "" : ",", NdRec1FieldName(k), w.bad[k]);
  for (uint32_t k = 0; k < kNdRec1NaCount; ++k) na += (k ? "," : "") + std::to_string(w.na[k]);
  const double v = w.valid ? double(w.valid) : 1.0;
  // The current epoch's sizes and this window's growth (F2 step 1: a new epoch since the last log -- its size is
  // the growth). The worker owns the epoch; these are counts only (a table being Reset reads as small).
  const NdRec1EpochCtl& ep = g_nd_rec1_epoch;
  const uint32_t epoch = ep.epoch.load(std::memory_order_relaxed);
  const auto& tmpl = NdRec1TmplIntern().Of(epoch);
  const auto& core = NdRec1CoreIntern<NativeCommand>().Of(epoch);
  const uint32_t tmpl_n = tmpl.published(), core_n = core.published();
  const bool same_epoch = epoch == rs.log_epoch;
  const uint32_t tmpl_grow = same_epoch ? tmpl_n - std::min(tmpl_n, rs.log_tmpl) : tmpl_n;
  const uint32_t core_grow = same_epoch ? core_n - std::min(core_n, rs.log_core) : core_n;
  rs.log_tmpl = tmpl_n;
  rs.log_core = core_n;
  rs.log_epoch = epoch;
  NdLog(fmt::format(
      "m46-rec1 frames={} rec1_frames={} valid={} fb[off cnt tmp rst ovf part mis distrust size bad]={} recs_pf={:.0f} "
      "draws_pf={:.0f} seen_pf={:.0f} afx_pf={:.0f} placed_pf={:.0f} slot0_pf={:.1f} heavy_pf={:.0f} moved={} "
      "wk_ns/rec={:.1f} sh_ids_pf={:.0f} tex_ids_pf={:.0f} ovf[sh tex tmpl core]={},{},{},{} tmpl_ovf_frames={} "
      "tmpl={} core={} grow[tmpl core]={},{} epoch={} flips={} flip_deferred={} edits={} | check={} chk_us={:.0f} "
      "chk_skip={} epoch_bad={} recs={} bad_recs={} "
      "bad={} na[m0 vc ovf edit stencil link smp]={} "
      "link={}/{} tmpl_mean={}/{} tex_mean={}/{} sh_mean={}/{} sh_skip={} neg={}/{} neg_na={} m46={} check_n={} "
      "neg_k={}",
      w.frames, w.rec1_frames, w.valid, fb, w.recs / v, w.draws / v, w.seen / v, w.afx / v, w.placed / v,
      w.slot0 / v, w.heavy / v, w.moved, w.wk_timed ? double(w.wk_ns) / double(w.wk_timed) : 0.0, w.sh_ids / v,
      w.tex_ids / v, w.sh_ovf, w.tex_ovf, NdRec1TmplIntern().overflows(), NdRec1CoreIntern<NativeCommand>().overflows(),
      w.tmpl_ovf_frames, tmpl_n, core_n, tmpl_grow, core_grow, epoch, ep.flips.load(std::memory_order_relaxed),
      ep.deferred.load(std::memory_order_relaxed),
      w.edits, w.check, w.check ? double(w.chk_ns) / 1000.0 / double(w.check) : 0.0, w.chk_skip, w.epoch_bad, w.chk_recs,
      w.bad_recs, bad.empty() ? "0" : bad, na, w.link_bad, w.link_chk, w.tmpl_bad, w.tmpl_pairs, w.tex_bad,
      w.tex_pairs, w.sh_bad, w.sh_pairs, w.sh_skip, w.neg_caught, w.neg_runs, w.neg_na,
      REXCVAR_GET(gta4_quest_m46), REXCVAR_GET(gta4_quest_m46_check), REXCVAR_GET(gta4_quest_m46_check_neg)));
  if (w.touch_frames) {
    std::string t;
    uint64_t total = 0;
    const double tf = double(w.touch_frames);
    for (uint32_t k = 0; k < kNdTouchCount; ++k) {
      t += fmt::format(" {}_pf={:.1f}", kNdTouchNames[k], double(w.touch[k]) / tf);
      total += w.touch[k];
    }
    NdLog(fmt::format("m46-touch frames={}{} total_pf={:.1f}", w.touch_frames, t, double(total) / tf));
  }
  w = NdRec1Window{};
  NdF2Log();
}

// The m46-f2 line (with m46-rec1's window; only once bit 2 ran).
void Gta4NativeGraphicsSystem::NdF2Log() {
  NdF2Window& w = g_nd_f2.w;
  if (!w.frames) return;
  const double fr = w.f2_frames ? double(w.f2_frames) : 1.0;
  std::string off, fb, bad;
  for (uint32_t k = 0; k < kNdF2OffCount; ++k) off += (k ? "," : "") + std::to_string(w.off[k]);
  uint64_t fb_site[kNdF2SiteCount] = {};
  for (uint32_t k = 0; k < kNdF2FbCount; ++k) {
    fb += fmt::format("{}{}/{}", k ? "," : "", w.fb[kNdF2SitePred][k], w.fb[kNdF2SiteFeed][k]);
    fb_site[kNdF2SitePred] += w.fb[kNdF2SitePred][k];
    fb_site[kNdF2SiteFeed] += w.fb[kNdF2SiteFeed][k];
  }
  for (uint32_t k = 0; k < kNdF2FieldCount; ++k)
    if (w.bad[k]) bad += fmt::format("{}{}:{}", bad.empty() ? "" : ",", kNdF2FieldNames[k], w.bad[k]);
  // (the oracle's coverage per run class: index kNdAfRunGbuf / Shadow / Refl = 1 / 2 / 3, 0 other)
  const std::string cls = fmt::format("{}/{},{}/{},{}/{},{}/{}", w.chk_cls[1], w.bad_cls[1], w.chk_cls[2], w.bad_cls[2],
                                      w.chk_cls[3], w.bad_cls[3], w.chk_cls[0], w.bad_cls[0]);
  NdLog(fmt::format(
      "m46-f2 frames={} f2_frames={} off[view lean window bytes]={} ptr_bad={} pred: hit_pf={:.1f} fb_pf={:.1f} "
      "feed: hit_pf={:.1f} fb_pf={:.1f} fb[index unseen m0 hash rest smp r4 ctx]={} memo: hit_pf={:.1f} "
      "miss_pf={:.1f} full={} size_pf={:.1f} ctx={} | chk: frames={} facts={} bad_facts={} bad={} chk_hit={} "
      "bad_hit={} box={}/{} cls[gbuf shadow refl other]={} place={}/{} type={}/{} neg={}/{} neg_na={} f2_check={} "
      "f2_neg={} no_pf={}",
      w.frames, w.f2_frames, off, w.ptr_bad, double(w.hit[kNdF2SitePred]) / fr, double(fb_site[kNdF2SitePred]) / fr,
      double(w.hit[kNdF2SiteFeed]) / fr, double(fb_site[kNdF2SiteFeed]) / fr, fb, double(w.memo_hit) / fr,
      double(w.memo_miss) / fr, w.memo_full, double(w.memo_size) / fr, w.ctx, w.chk_frames, w.chk_facts, w.chk_bad,
      bad.empty() ? "0" : bad, w.chk_hit, w.bad_hit, w.box_bad, w.box_chk, cls, w.place_bad, w.place_chk,
      w.type_bad, w.type_chk, w.neg_caught, w.neg_runs, w.neg_na, REXCVAR_GET(gta4_quest_m46_f2_check),
      REXCVAR_GET(gta4_quest_m46_f2_check_neg), g_nd_f2.no_pf ? 1 : 0));
  w = NdF2Window{};
}

// ---- the look-ahead / feed facts from the records (recorder) ---------------------------------------
static_assert(kShaderTextureCount <= kNdF2LodStages && kTextureStageCount <= kNdF2LodStages);

// The target / frame context of BuildSharedConstantKey(observe) beyond the command (graphics_system.cpp: the
// extents and samples the callers pass from the target, its colour mask, jitter and reflection family, the
// compact-key mode, the sampled-stage / LOD-bias / composite-filter / bloom-off cvars, the temporal extents
// (temporal::ReconstructionMipBias), the modern-shader setting, the tone LUT, the fusion cloud, the descriptor
// backend). The device's maxSamplerLodBias is a session constant and not here.
void Gta4NativeGraphicsSystem::NdF2CtxOf(const NativeRenderingTarget& target, NdF2Ctx& ctx) {
  const bool water = target.is_reflection && target.reflection.family == ReflectionFamily::kWater;
  const bool modern = modern_shader_frame_.settings().enabled;
  ctx.w[0] = uint64_t(target.width) << 32 | target.height;
  ctx.w[1] = uint64_t(target.logical_width) << 32 | target.logical_height;
  ctx.w[2] = uint64_t(uint32_t(target.samples)) << 32 | target.color_attachment_mask;
  ctx.w[3] = uint64_t(target.temporal_jitter ? 1u : 0u) | uint64_t(target.is_reflection ? 2u : 0u) |
             uint64_t(water ? 4u : 0u) | uint64_t(modern ? 8u : 0u) | uint64_t(fusion_cloud_ready_ ? 16u : 0u) |
             uint64_t(fusion_tone_lut_.buffer ? 32u : 0u) |
             uint64_t(REXCVAR_GET(gta4_native_sampled_stage_biases) ? 64u : 0u) |
             uint64_t(uint32_t(native_descriptor_backend_)) << 8;
  ctx.w[4] = uint64_t(REXCVAR_GET(gta4_quest_compact_shared_key)) << 32 | REXCVAR_GET(gta4_quest_composite_filter);
  ctx.w[5] = uint64_t(REXCVAR_GET(gta4_quest_bloom_off)) << 32 |
             std::bit_cast<uint32_t>(float(REXCVAR_GET(gta4_quest_texture_lod_bias)));
  ctx.w[6] = uint64_t(temporal_configuration_.render_extent.width) << 32 | temporal_configuration_.render_extent.height;
  ctx.w[7] = uint64_t(temporal_configuration_.output_extent.width) << 32 | temporal_configuration_.output_extent.height;
  ctx.w[8] = uint64_t(fusion_tone_lut_.device_address);
  ctx.w[9] = 0;
  ctx.w[10] = 0;
  if (fusion_cloud_ready_ && fusion_cloud_buffer_index_ < fusion_cloud_buffers_.size()) {
    ctx.w[9] = uint64_t(fusion_cloud_buffers_[fusion_cloud_buffer_index_].device_address);
    ctx.w[10] = uint64_t(fusion_cloud_extent_.width) << 32 | fusion_cloud_extent_.height;
  }
  ctx.w[11] = 0;
}

// The facts of command `index` from its records (the look-ahead: site kNdF2SitePred, the feed: kNdF2SiteFeed; `cls`
// = the run class, kNdAfRunGbuf / Shadow / Refl, for the oracle's coverage), on a frame NdAfRunsLatch admitted
// (g_nd_f2.frame). false: not served (counted per reason), the caller's old code computes it. True: `out` = what
// the old path would compute (NdAfRecorderFacts(command, lite) + isolated |= the target's temporal shader +
// NdSharedRest with its LOD bias bits for an A-full X draw; for a draw that is not A-full X, isolated and page are
// never read -- NdF2CmpMask -- and are left without the recorder-time read); on an oracle frame the old path's
// answer itself (compared first).
bool Gta4NativeGraphicsSystem::NdF2Fact(size_t index, const NativeRenderingTarget& target, uint32_t site, uint8_t cls,
                                        NdF2Result& out) {
  NdF2State& s = g_nd_f2;
  NdF2Window& w = s.w;
  const auto fb = [&](uint32_t why) {
    ++w.fb[site][why];
    return false;
  };
  if (!s.on || index >= s.n || index >= current_frame_.size()) return fb(kNdF2FbIndex);
  const NdDrawRec1& r = s.recs1[index];
  const NdRec1Facts& line = s.facts1[index];
  // The worker's facts of this very command (Seen: its hand-off; Moved draws have neither), under the recorder's
  // dyn_m0 latch (the family bit depends on it; NdAfRecorderFacts' box rule), with the run-key hashes.
  if (!(r.bits & kNdRec1Seen) || !(line.flags & kNdF2Line)) return fb(kNdF2FbUnseen);
  if (((r.bits & kNdRec1M0) != 0) != g_nd_afx_dyn_m0.load(std::memory_order_relaxed)) return fb(kNdF2FbM0);
  if (!(line.flags & kNdF2Hashed)) return fb(kNdF2FbHash);
  // A recorder-edited command (nd_fog own_bindings) is never served, whatever its family (today the edits touch
  // only fetch words, which only the rest and texset read).
  if (r.bits & kNdRec1Edited) return fb(kNdF2FbRest);
  const NativeCommand& c = Cmd(index);  // (its address only, until the recorder-time read below)
  const bool afx = (line.family & 4u) != 0;
  if (afx) {
    // The rest memo's key: the rest id (the frame's words under its sampled-stage latch), the recorder-time words,
    // the context. Not servable: no id, a moved latch, ps41' under R4.
    if (!(line.flags & kNdF2RestOk)) return fb(kNdF2FbRest);
    if (s.sampled != bool(REXCVAR_GET(gta4_native_sampled_stage_biases))) return fb(kNdF2FbSmp);
    if (nd_r4_cmd_ == &c || !provider_) return fb(kNdF2FbR4);
  }
  // The recorder-time words (R3: written by PrepareFrameTextures / PrepareTemporalFrame / the walk on this thread,
  // never in a record): one counted read of the command, A-full X only (a fact that is not A-full X never has
  // page / isolated read: NdRunLinkFail stops at kNdLinkFamily).
  NdF2Rt rt{};
  if (afx) {
    ND_CMD_TOUCH(kNdTouchF2Rt);
    rt = NdF2RtOf(c);
  } else {
    rt.page = 0;  // (page 0, isolated = the worker's part || the target's temporal shader)
  }
  NdF2ResultInit(out, line, rt, target.temporal_shader);
  uint8_t memo = 0;
  if (afx) {
    // The context id: once per target and look-ahead / feed call (the callers CtxForget).
    if (s.ctx_target != &target) {
      NdF2Ctx ctx;
      NdF2CtxOf(target, ctx);
      s.ctx_cached = s.CtxId(ctx);
      s.ctx_compact = uint32_t(ctx.w[4] >> 32);
      s.ctx_target = &target;
    }
    const uint32_t ctx_id = s.ctx_cached;
    if (!ctx_id) return fb(kNdF2FbCtx);
    const NdF2RestKey key = NdF2RestKeyOf(line.rest_id, ctx_id, rt);
    if (const NdF2RestMemo::Val* v = s.memo.Find(key)) {
      ++w.memo_hit;
      memo = 1;
      out.shared_rest = v->rest;
      out.lod = v->lod;
    } else {
      ++w.memo_miss;
      memo = 2;
      NdAfCpuScope miss_timer(kAfcF2Miss);
      ND_CMD_TOUCH(kNdTouchF2Miss);
      out.shared_rest = NdSharedRest(c, target, nullptr, out.lod.data());
      NdF2RestMemo::Val val;
      val.rest = out.shared_rest;
      val.lod = out.lod;
      if (!s.memo.Put(key, val)) ++w.memo_full;
    }
    // (as the feed / look-ahead: lod_ok = a key was built, with the compact mode it was built under -- the
    // context's, which keyed the memo)
    out.lod_ok = out.shared_rest != 0;
    out.lod_compact = s.ctx_compact;
  }
  ++w.hit[site];
  if (s.check) [[unlikely]] NdF2Oracle(index, target, site, cls, memo, out);
  return true;
}

// The oracle (gta4_quest_m46_f2_check frames): the old path's facts of the same command now, computed independently
// of the worker (NdFactsOf with the hashes: no R11 box, no memo), compared field by field with the record path's
// (NdF2CmpMask); the R11 box the old path uses is compared with the same reference (box_bad); the negative control
// flips one field of a copy; the old answer is used. `memo`: 0 none (not A-full X), 1 hit, 2 miss.
void Gta4NativeGraphicsSystem::NdF2Oracle(size_t index, const NativeRenderingTarget& target, uint32_t site,
                                          uint8_t cls, uint8_t memo, NdF2Result& out) {
  NdAfCpuScope chk_timer(kAfcF2Chk);
  NdF2State& s = g_nd_f2;
  NdF2Window& w = s.w;
  const NativeCommand& c = Cmd(index);
  // (target / core / ref: the NdFactsTargetHash / NdFactsCoreHash NdAfLiteHashes memoises; texset is not compared)
  NdDrawFacts o = NdFactsOf(c, true);
  o.isolated |= target.temporal_shader;
  std::array<uint32_t, kNdF2LodStages> lod{};
  bool lod_ok = false;
  uint32_t compact = 0;
  if (o.family & 4u) {
    o.shared_rest = NdSharedRest(c, target, nullptr, lod.data());
    lod_ok = o.shared_rest != 0;
    compact = REXCVAR_GET(gta4_quest_compact_shared_key);
  }
  const NdF2Result old = NdF2ResultFrom(o, lod_ok, compact, lod.data(), kNdF2LodStages);
  const uint32_t mask = NdF2CmpMask(old);
  ++w.chk_facts;
  const uint32_t ci = cls < w.chk_cls.size() ? cls : 0u;
  ++w.chk_cls[ci];
  if (memo == 1) ++w.chk_hit;
  // The old path's own facts (the R11 box when stamped, else its recomputation) against the same reference.
  {
    NdDrawFacts bx = NdAfRecorderFacts(c, true);
    bx.isolated |= target.temporal_shader;
    bx.shared_rest = o.shared_rest;
    ++w.box_chk;
    if (NdF2Diff(NdF2ResultFrom(bx, lod_ok, compact, lod.data(), kNdF2LodStages), old) & mask) ++w.box_bad;
  }
  const uint32_t cfg = REXCVAR_GET(gta4_quest_m46_f2_check) << 8 | REXCVAR_GET(gta4_quest_m46_f2_check_neg);
  if (cfg != s.last_cfg) s.logged = 0;  // (a new setting logs its first diffs again)
  s.last_cfg = cfg;
  const uint32_t d = NdF2Compare(out, old, w.bad.data(), mask);
  if (d) {
    ++w.chk_bad;
    ++w.bad_cls[ci];
    if (memo == 1) ++w.bad_hit;
    if (s.logged < kNdRec1LogMax) {
      ++s.logged;
      std::string fields;
      for (uint32_t m = d; m; m &= m - 1u)
        fields += fmt::format("{}{}", fields.empty() ? "" : ",", kNdF2FieldNames[std::countr_zero(m)]);
      int lod_stage = -1;  // (the first differing LOD bias stage; -1 none)
      for (uint32_t k = 0; k < kNdF2LodStages && lod_stage < 0; ++k)
        if (out.lod[k] != old.lod[k]) lod_stage = int(k);
      NdLog(fmt::format("nd-f2 MISMATCH f={} i={} site={} cls={} memo={} fields={} rec=core:{:016X} rest:{:016X} "
                        "page:{:X} iso:{} lod_ok:{} old=core:{:016X} rest:{:016X} page:{:X} iso:{} lod_ok:{} "
                        "lod_stage={}",
                        diagnostic_submitted_frame_, index, site == kNdF2SitePred ? "pred" : "feed", cls,
                        memo == 1 ? "hit" : memo == 2 ? "miss" : "none", fields, out.line.core, out.shared_rest,
                        out.page, out.isolated, out.lod_ok, old.line.core, old.shared_rest, old.page, old.isolated,
                        old.lod_ok, lod_stage));
    }
  }
  // Negative control: once per oracle frame, on the first fact that compared equal and compares the chosen field.
  const uint32_t neg = REXCVAR_GET(gta4_quest_m46_f2_check_neg);
  if (neg && !s.neg_done) {
    if (d) {
      ++w.neg_na;
    } else {
      const uint32_t field =
          neg == 1 ? s.neg_ctr % kNdF2FieldCount : std::min<uint32_t>(neg - 2, kNdF2FieldCount - 1);
      if (mask & (1u << field)) {  // (isolated / page: wait for an A-full X fact)
        s.neg_done = true;
        if (neg == 1) ++s.neg_ctr;
        NdF2Result copy = out;
        NdF2NegFlip(copy, field);
        ++w.neg_runs;
        if (NdF2Compare(copy, old, nullptr, mask) & (1u << field)) {
          ++w.neg_caught;
        } else if (s.logged < kNdRec1LogMax) {
          ++s.logged;
          NdLog(fmt::format("nd-f2 NEG-MISSED f={} i={} field={}", diagnostic_submitted_frame_, index,
                            kNdF2FieldNames[field]));
        }
      }
    }
  }
  out = old;  // (an oracle frame draws with the old path's facts)
}
