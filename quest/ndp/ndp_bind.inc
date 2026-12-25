// Track C C-1 T1 (as built): binding HOLDERS for the textured / PS shadow casters recorded live (gta4_quest_c bit 8192
// with 1024). Included by graphics_system.cpp inside rex::graphics::gta4_native right after ndp_live.inc (it uses the
// record view's helpers: NdpRecordOf, NdpDeclKeep, NdpRecMatOf, NdpPatchStateFrom).
//
// WHY. A live native draw records through a recorder-owned view whose binding-walk results (descriptor page / copy /
// epochs, index arrays, binding id, realization masks, sampled views) were the group opener's -- exact for a
// textureless caster (its walk result is its predecessor's), wrong for one that samples a texture. A textured draw needs
// its own walk result, which the old path computes in PrepareFrameTextures (PFT) on the expansion.
//
// WHAT. One HOLDER NativeCommand per new binding source inside a carrier: the fields QuestLeanExpandRecord writes that
// the PFT draw body and BindCommonDrawState read (type, bytes, used mask, fetch words, texture refs, its OWN pipeline
// state object = the view's material layout state patched with the record's interns, fixed state, targets, phase,
// key, texture signature), everything else as a freshly constructed command (the expansion pool hands out reset
// commands too). The UNCHANGED PFT draw body prepares it at the carrier's walk index through the step trick
// (quest_ndp::HoldCursor: the loop increment is Step(); the carrier's visit arms its holders, the next iterations visit
// them at the same index). Holders are never inserted into texture_commands (NdR3ChainWalk, NdBcrWalk, PlanResolveSwap,
// NdGmPlan, N2WalkEnd and N5WalkEnd assume texture_commands is current_frame_ 1:1). The source of each native draw
// (ndp_bind_src_, parallel to the frame's native list) is a holder or the opener (quest_ndp::BindSourceStep: the
// previous source while the BindKey is equal). The record view copies its source's results (NdpFillView).
//
// LIFETIME. The pool lives across frames (stable deque addresses, refilled per PFT call from 0: the cached-backend
// replay rebuilds and never duplicates). A cross-frame P4a entry never dereferences frame_source: every read is fenced
// by `frame_walk == walk.serial` (lean_recorder.inc QuestLeanTryBindings / QuestLeanObserveBindings and the R113 walk
// prefetch), and QuestLeanBindBeginWalk gives every walk, the replay included, a new serial.

namespace {
// SDC slice 2c step 0 (gta4_quest_c_p1_stable, latched by NdpPftBegin): the P1 alias on a stable walk.
bool g_ndp_p1_stable = false;
// A holder's binding-walk outcome (c1tex-r hold[...]), counted when its PFT iteration ends (null: not a holder visit;
// into the frame's PftCounts, added to the window by NdpLiveRecorderFrame).
struct NdpHoldProbe {
  const uint32_t* failed = nullptr;  // the holder's failed_texture_mask
  uint8_t path = quest_ndp::kHpFull;
  NdpHoldProbe(const uint32_t* f) : failed(f) {}
  NdpHoldProbe(const NdpHoldProbe&) = delete;
  NdpHoldProbe& operator=(const NdpHoldProbe&) = delete;
  ~NdpHoldProbe() {
    if (failed) [[unlikely]] {
      const uint8_t p = *failed ? quest_ndp::kHpFailed : path;
      if (g_ndp_pft_hold_g) ++g_ndp_pft_g.hold_path[p];  // (S2: a G carrier's holder, on c1g)
      else ++g_ndp_pft_n.hold_path[p];
    }
  }
  void Set(uint8_t p) {
    if (failed) [[unlikely]] path = p;
  }
};
// O-CL isolation of a mirrored expansion in the texture walk: when its iteration ends (any continue), it is neither the
// previous prepared draw nor in its cache slot -- no later draw (a holder above all) reuses path A's result.
template <class P>
struct NdpIsoEnd {
  P* prev;
  P* slot;
  NdpIsoEnd(P* p, P* s) : prev(p), slot(s) {}
  NdpIsoEnd(const NdpIsoEnd&) = delete;
  NdpIsoEnd& operator=(const NdpIsoEnd&) = delete;
  ~NdpIsoEnd() {
    if (prev) [[unlikely]] {
      *prev = nullptr;
      *slot = nullptr;
    }
  }
};
}  // namespace

// RC-P1 (gta4_quest_c_rc bit 1 with 8192 + 16384): the in-frame holder alias. A G carrier's new binding source (a
// BindKey the walk has not seen in the carrier) gets a holder SLOT at the carrier's PFT visit -- reserved, not filled
// (NdpP1Reserve: the declaration-object test exactly as NdpFillHolder, so kBindReusePrev followers and a failing keep
// behave as today) -- and its own visit decides before any read of the slot's fields (graphics_system.cpp PFT, right
// after the pending observe): when the holder's visit would take QuestLeanTryBindings' in-frame hit and leave its
// binding results equal to the source's (quest_ndp::GAliasGateOf on the record's facts, the P4a entry and the source),
// the slot is ALIASED to the entry's frame_source and the hit's side effects are applied as the visit would
// (NdpP1InFrameHit + the call site's previous / cache = the source: equal signature, equal slot, equal
// prepared_inputs_equal); else it is filled now (NdpFillHolder at the slot, with the reservation's registry generation)
// and the unchanged body visits it. Nothing reads a slot between its build and its visit (HoldCursor visits a carrier's
// holders right after it). An aliased slot is never a source (only full / xf outcomes are observed). Off (bit 1 not
// latched by the previous recorded frame, PFT runs before this frame's latch): ndp_p1_pft_ false, one bool per holder
// visit and per NdpBindSourceOf.
// Twin (GCHECK frames: gta4_quest_c_g_check, its own frame counter here -- PFT runs before NdpWalkFrameLatch's): 1
// eligible slot in 8 is filled and visited for real; production uses that holder, and every NdpBindSourceOf of it
// compares its binding results with the source it would have aliased (quest_ndp::P1FieldDiff: p1_twin / p1_twin_bad).
struct Gta4NativeGraphicsSystem::NdpP1 {
  struct Lazy {
    uint32_t di = 0;                      // the native draw the slot was reserved for (g_ndp_frame_draws index)
    const QuestLeanDraw* lean = nullptr;  // its record (NdpRecordOf at the reservation)
    uint32_t registry = 0;                // shader_registry_generation_ at the reservation (as the eager fill's)
  };
  quest_ndp::P1Slots<NativeCommand, Lazy> slots;
  bool chk = false;        // this PFT call is a P1 check frame (twins)
  uint32_t chk_ctr = 0;    // P1 PFT calls (the check-frame period)
  uint32_t twin_tick = 0;  // eligible slots on check frames (1 in kP1TwinEvery is the twin)
  // PP-1 (quest/pp/pp.inc): the pre-fence pass's tags, scratch and window, the M61Fence hook (registered by the first
  // lazy fill), the visit's take. Members of this nested struct so graphics_system.h stays as it is.
  quest_pp::State pp;
  static void PpHook(void* gs, uint32_t phase, uint32_t slot) noexcept;
  // (noinline: NdpP1Visit's IR keeps one call where NdpFillHolder's was -- the PGO pre-inliner would pull the take in)
  [[gnu::noinline]] static int32_t PpFill(Gta4NativeGraphicsSystem& gs, const quest_ndp::NdpDraw& d,
                                          const QuestLeanDraw& lean, int32_t at, uint32_t registry_at);
  void PpPass(Gta4NativeGraphicsSystem& gs, uint32_t slot);
  void PpSettle(Gta4NativeGraphicsSystem& gs);
  void PpLog(bool cut);
  void PpWalk(Gta4NativeGraphicsSystem& gs, uint32_t bits);
  void PpWarm(Gta4NativeGraphicsSystem& gs, const quest_ndp::NdpDraw& d, const QuestLeanDraw& lean);
  void PpPoison(Gta4NativeGraphicsSystem& gs, uint32_t bits);
  void PpPrepare(Gta4NativeGraphicsSystem& gs, uint32_t k, uint32_t di, const quest_ndp::NdpDraw& d,
                 const QuestLeanDraw& lean, uint32_t registry, uint32_t bits);
  void PpTwin(Gta4NativeGraphicsSystem& gs, const quest_ndp::NdpDraw& d, const QuestLeanDraw& lean, uint32_t k,
              uint32_t registry_at, uint32_t bits, bool neg);
};

// PFT entry (each call, the cached-backend replay included): the pool is refilled from 0; with a textured live frame
// (the worker latched bit 8192 for it) every native draw's source starts as none and the frame's PFT counts restart
// (only the call that returns counts). Off: one bool test.
bool Gta4NativeGraphicsSystem::NdpPftBegin() {
  ++quest_pp::g_pft_calls;  // PP-1: the PFT call counter (a pass's tags are for the next call only; no branch)
  ndp_hold_used_ = 0;
  ndp_p1_pft_ = false;
  g_ndp_p1_stable = REXCVAR_GET(gta4_quest_c_p1_stable);
  if (!g_ndp_frame_tex) [[likely]] return false;
  g_ndp_pft_n = quest_ndp::PftCounts{};
  g_ndp_pft_g = quest_ndp::PftGCounts{};
  g_ndp_pft_hold_g = false;
  ndp_bind_src_.assign(g_ndp_frame_draws.size(), quest_ndp::kSrcNone);
  ndp_bind_serial_ = g_ndp_swap_serial;
  // RC-P1: this call reserves G holders lazily (bit 1 of the previous recorded frame's rc latch: PFT runs before
  // this frame's NdpRcRecorderLatch, as RC-0's op_pft_ns), and whether it is a twin check frame
  if (g_ndp_rc_r & quest_ndp::kRcP1) [[unlikely]] {
    if (!ndp_p1_) ndp_p1_ = std::make_shared<NdpP1>();
    ndp_p1_pft_ = true;
    const uint32_t chk = REXCVAR_GET(gta4_quest_c_g_check);
    ndp_p1_->chk = chk && ++ndp_p1_->chk_ctr % chk == 0;
  }
  return true;
}

// One holder for native draw `d` (its record `lean` checked by NdpRecordOf): the pool index, or kSrcNone (no worker
// declaration object: the view refuses the draw too).
// (RC-P1: `at` >= 0 fills that reserved slot -- the lazy fill at its visit, with the reservation's registry
// generation; the pool already holds it -- else the next slot as before)
int32_t Gta4NativeGraphicsSystem::NdpFillHolder(const quest_ndp::NdpDraw& d, const QuestLeanDraw& lean, int32_t at,  // [rc~] int32_t Gta4NativeGraphicsSystem::NdpFillHolder(const quest_ndp::NdpDraw& d, const QuestLeanDraw& lean) {
                                                uint32_t registry_at) {
  const std::shared_ptr<const void>* const keep = NdpDeclKeep(d);
  if (!keep) return quest_ndp::kSrcNone;
  const QuestLeanMaterial& material = *lean.material;
  const QuestLeanStreamSet& streams = *lean.streams;
  const QuestLeanTargets& targets = *lean.targets;
  const QuestLeanFixed& fixed = *lean.fixed;
  const QuestLeanTextureSet& texset = *lean.texset;
  const QuestLeanLighting& lighting = *lean.lighting;
  const uint32_t registry = at >= 0 ? registry_at : shader_registry_generation_.load(std::memory_order_relaxed);  // [rc~] const uint32_t registry = shader_registry_generation_.load(std::memory_order_relaxed);
  NdpRecMat* const m =
      NdpRecMatOf(d, material, static_cast<const NativeVertexDeclaration*>(keep->get()), *keep, registry);
  if (at < 0 && ndp_hold_used_ >= ndp_hold_pool_.size()) {  // [rc~] if (ndp_hold_used_ >= ndp_hold_pool_.size()) {
    ndp_hold_pool_.emplace_back();
    ndp_hold_states_.emplace_back();
  }
  const uint32_t k = at >= 0 ? uint32_t(at) : ndp_hold_used_++;  // [rc~] const uint32_t k = ndp_hold_used_++;
  if (ndp_p1_pft_ && at < 0) [[unlikely]] ndp_p1_->slots.Set(k, quest_ndp::kPsFilled);  // (an eager slot of a P1 call)
  // Its own state object: the material layout's (shader / declaration objects, strides) with the record's per-draw
  // words, so pipeline_state->textures / pixel_shader_resource equal the expansion's SnapshotPipeline.
  NativePipelineState& st = ndp_hold_states_[k];
  st = *m->state;
  NdpPatchStateFrom(st, streams, targets, texset);
  // A freshly constructed command (as the expansion pool's RecycleInPlace leaves one): every binding output, temporal,
  // resolve, handoff, present and post-fx field is the constructor's.
  NativeCommand& h = ndp_hold_pool_[k];
  std::destroy_at(&h);
  std::construct_at(&h);
  h.type = CommandType::kDrawIndexedPrimitive;
  {
    DrawIndexedPrimitiveCommand draw{};
    draw.device = lean.device;
    draw.light_trace_id = lighting.light_trace_id;
    draw.light_trace_technique = lighting.light_trace_technique;
    draw.light_trace_mode = lighting.light_trace_mode;
    draw.primitive_type = lean.args[0];
    draw.base_vertex = int32_t(lean.args[1]);
    draw.start_index = lean.args[2];
    draw.index_count = lean.args[3];
    draw.primitive_restart_enabled = lean.args[4];
    draw.primitive_restart_index = lean.args[5];
    draw.caller = lean.args[6];
    draw.origin_flags = lean.args[7];
    draw.command_list = lean.args[8];
    draw.draw_id = lean.wide_arg;
    draw.lighting = lighting.lighting;
    h.bytes.resize(sizeof(draw));
    std::memcpy(h.bytes.data(), &draw, sizeof(draw));
  }
  h.lighting = lighting.lighting;
  h.light_trace_id = lighting.light_trace_id;
  h.light_trace_technique = lighting.light_trace_technique;
  h.light_trace_mode = lighting.light_trace_mode;
  // As QuestLeanExpandRecord (lean_builder.inc: the used mask, then the texset's stages' fetch words and resources).
  h.used_texture_mask = material.used_texture_mask;
  for (const QuestLeanTextureSet::Stage& stage : texset.stages) {
    if (stage.stage >= kTextureStageCount) continue;
    xenos::xe_gpu_texture_fetch_t& fetch = h.texture_fetches[stage.stage];
    fetch.dword_0 = stage.fetch[0];
    fetch.dword_1 = stage.fetch[1];
    fetch.dword_2 = stage.fetch[2];
    fetch.dword_3 = stage.fetch[3];
    fetch.dword_4 = stage.fetch[4];
    fetch.dword_5 = stage.fetch[5];
    if (stage.resource) h.textures[stage.stage] = ResourceRef<NativeTextureResource>::Raw(stage.resource);
  }
  for (uint32_t mask = streams.compact ? streams.compact_present : (uint32_t{1} << kVertexStreamCount) - 1; mask;
       mask &= mask - 1) {
    const uint32_t s = uint32_t(std::countr_zero(mask));
    if (const NativeBufferResource* resource = streams.streams[s].resource)
      h.vertex_buffers[s] = ResourceRef<NativeBufferResource>::Raw(resource);
  }
  if (streams.index_resource) h.index_buffer = ResourceRef<NativeBufferResource>::Raw(streams.index_resource);
  h.fixed_function_state = fixed.state;
  h.captured_fixed_function_state_hash = fixed.captured_hash;
  h.recorded_fixed_function_state_hash = fixed.recorded_hash;
  for (uint32_t t = 0; t < kRenderTargetCount; ++t) h.snapshot_render_targets[t] = targets.descriptors[t];
  h.snapshot_depth_stencil = targets.descriptors[kRenderTargetCount];
  h.render_phase = RenderPhase(d.phase);  // (= the worker's phase stack top: the admission's gate 6)
  h.render_phase_object = d.phase_object;
  h.dirty_components = lean.dirty_components;
  h.quest_draw_key = {targets.id, fixed.id, material.id, texset.id, streams.id};
  h.pipeline_state = ResourceRef<NativePipelineState>::Raw(&st);
  h.pipeline_memo_signature = (d.flags & quest_ndp::kFlagHashOn) ? fixed.memo_signature : 0;
  h.texture_inputs_signature = d.tex_sig;
  // (quest_lean_record stays 0: no lane / O7 hook takes a holder for an expansion; no shader state: PFT reads none)
  return int32_t(k);
}

// The carrier's visit in PFT (`opener` = the walk's command right before it, the record loop's opener): the sources of
// its native draws and the holders the new ones need (BindSourceStep from the opener's key). Returns the holders built
// at [ndp_hold_used_ before the call, + n). A carrier of a frame without bit 8192 (no kNdpCarrierTex) builds nothing.
uint32_t Gta4NativeGraphicsSystem::NdpBuildCarrierHolders(const NativeCommand& carrier, const NativeCommand* opener) {
  using namespace quest_ndp;
  if (!(carrier.quest_ndp_flags & kNdpCarrierTex)) return 0;
  // SDC SR1 step 2b (role split, gta4_quest_sdc 262144): a G carrier right behind another G carrier of its group --
  // the command before it is no draw, and the opener's walk result is not "the previous prepared draw" of its natives:
  // every native starts from a holder (no kSrcOpener).
  const bool split = opener && opener->type == kQuestNdpCarrierCommand && (opener->quest_ndp_flags & kNdpCarrierG) &&
                     (carrier.quest_ndp_flags & kNdpCarrierG);
  const uint32_t first = carrier.quest_ndp_first, count = carrier.quest_ndp_count;
  if (ndp_bind_src_.size() != g_ndp_frame_draws.size() || first > g_ndp_frame_draws.size() ||
      count > g_ndp_frame_draws.size() - first)
    return 0;
  // (the worker retains the opener right before the carrier; anything else leaves every source none: fail_hold)
  if (!split && (!opener || opener->type != CommandType::kDrawIndexedPrimitive || !opener->pipeline_state)) return 0;
  BindKey prev = split ? BindKey{false, ~uint64_t{0}, ~0u, ~uint64_t{0}}  // (no record has this key)
                       : BindKeyOf(opener->used_texture_mask, uint64_t(opener->quest_draw_key.texset),
                                   opener->used_texture_mask, opener->texture_inputs_signature);
  int32_t prev_src = split ? int32_t(kSrcNone) : int32_t(kSrcOpener);
  uint32_t built = 0;
  // RC-P1: a G carrier's new sources are reserved, not filled (an odd O-CL sample's holders take the full
  // path: filled as before)
  const bool ndp_p1_lazy = ndp_p1_pft_ && (carrier.quest_ndp_flags & kNdpCarrierG) &&
                           (carrier.quest_ndp_flags & (kNdpCarrierMirror | kNdpCarrierOdd)) !=
                               (kNdpCarrierMirror | kNdpCarrierOdd);
  for (uint32_t j = 0; j < count; ++j) {
    const uint32_t di = first + j;
    const NdpDraw& d = g_ndp_frame_draws[di];
    const QuestLeanDraw* const lean = NdpRecordOf(d);
    if (!lean) continue;  // (stale: the view refuses it too, skip[stale])
    const uint32_t used = lean->material->used_texture_mask;
    const BindKey key = BindKeyOf(used | ((d.flags & kFlagVsTex) ? 1u : 0u), uint64_t(lean->texset->id), used,
                                  d.tex_sig);
    if (BindSourceStep(prev, key) == kBindReusePrev) {
      ndp_bind_src_[di] = prev_src;
      continue;
    }
    const int32_t h = ndp_p1_lazy ? NdpP1Reserve(d, *lean) : NdpFillHolder(d, *lean);  // [rc~] const int32_t h = NdpFillHolder(d, *lean);
    if (h < 0) continue;
    ndp_bind_src_[di] = h;
    prev_src = h;
    prev = key;
    ++built;
  }
  if (carrier.quest_ndp_flags & kNdpCarrierG) [[unlikely]] g_ndp_pft_g.holders += built;  // (S2: on c1g)
  else g_ndp_pft_n.holders += built;
  return built;
}

// The record loop: native draw `di`'s binding source on a carrier of a textured frame. `none` = it has none (the view
// must not record with the opener's results: counted fail_hold, refused like a failed binding).
const Gta4NativeGraphicsSystem::NativeCommand* Gta4NativeGraphicsSystem::NdpBindSourceOf(uint32_t di,
                                                                                        bool& none) const {
  none = false;
  if (ndp_bind_serial_ != g_ndp_swap_serial || di >= ndp_bind_src_.size()) {
    none = true;
    return nullptr;
  }
  const int32_t s = ndp_bind_src_[di];
  if (s == quest_ndp::kSrcOpener) return nullptr;
  if (s < 0 || uint32_t(s) >= ndp_hold_used_) {
    none = true;
    return nullptr;
  }
  // RC-P1: an aliased slot is its in-frame source; a slot still lazy or whose fill failed is none (fail_hold, never a
  // stale slot); a twin is compared with the source it would have aliased
  if (ndp_p1_pft_) [[unlikely]] {
    if (const NativeCommand* const p1 = NdpP1SourceOf(uint32_t(s), none); p1 || none) return p1;
  }
  return &ndp_hold_pool_[size_t(s)];
}

// RC-P1: the reservation of a new binding source's slot (NdpBuildCarrierHolders on a G carrier): kSrcNone exactly
// when NdpFillHolder would return it (no worker declaration object), else the next slot, the pool grown as
// NdpFillHolder grows it; the slot's alias / twin of any earlier call cleared.
int32_t Gta4NativeGraphicsSystem::NdpP1Reserve(const quest_ndp::NdpDraw& d, const QuestLeanDraw& lean) {
  if (!NdpDeclKeep(d)) return quest_ndp::kSrcNone;
  if (ndp_hold_used_ >= ndp_hold_pool_.size()) {
    ndp_hold_pool_.emplace_back();
    ndp_hold_states_.emplace_back();
  }
  const uint32_t k = ndp_hold_used_++;
  ndp_p1_->slots.Reserve(k, {uint32_t(&d - g_ndp_frame_draws.data()), &lean,
                             shader_registry_generation_.load(std::memory_order_relaxed)});
  return int32_t(k);
}

// RC-P1: holder slot `k`'s visit (PFT, right after the pending observe, before any read of the slot): 0 = the unchanged
// body visits the slot (an eager slot, or a lazy one filled now), 1 = aliased (`source` / `entry`: the caller applies
// the in-frame hit's side effects and ends the visit as a hit does), -1 = the lazy fill failed (the slot is none; the
// caller ends the visit). The gate's facts are the holder's as NdpFillHolder would make them: texset id, the material's
// used mask, the record's tex_sig, its own state object, a fresh command's temporal / TV fields.
int Gta4NativeGraphicsSystem::NdpP1Visit(uint32_t k, const QuestLeanBindWalk& walk, bool full_only, bool census,
                                          const NativeCommand*& source, QuestLeanBindEntry*& entry_out) {
  using namespace quest_ndp;
  NdpP1& p1 = *ndp_p1_;
  if (!p1.slots.IsLazy(k)) return 0;
  const NdpP1::Lazy z = p1.slots.lazy[k];
  RcR& rr = g_ndp_rcr;
  ++rr.p1_try;
  const NdpDraw& d = g_ndp_frame_draws[z.di];
  const QuestLeanDraw& lean = *z.lean;
  GAliasIn in;
  in.mode = walk.mode;
  in.full_only = full_only;
  in.stable = walk.stable;
  in.allow_stable = g_ndp_p1_stable;
  in.self_check = walk.self_check;
  in.census = census;
  // (the audit-gate fix: kP1Audit reads whether an audit counts the in-frame source, below; this visit counts under
  // p1_audit_try when an audit is counting at all -- the old term, which refused every such visit)
  const bool audit_on = nd_bcr_audit_ || n2_mat_audit_;
  rr.p1_audit_try += audit_on;
  in.copy_views = walk.copy_views;
  in.issue_ids = walk.issue_binding_ids;
  in.serial = walk.serial;
  in.interval = walk.interval;
  in.texset = uint64_t(lean.texset->id);
  in.pipeline = true;   // (the holder's own state object)
  in.temporal = false;  // (a fresh command: no temporal scene / instance / composite edit before its visit's gate)
  in.indexed = native_descriptor_backend_ == NativeDescriptorBackend::kIndexed;
  in.paging = native_descriptor_paging_;
  in.tv_role = false;  // (TvCommandRole(holder) = 0: a fresh command has no tv_trace, tv_trace_native.inc:2-3)
  in.used = lean.material->used_texture_mask;
  in.sig = d.tex_sig;
  QuestLeanBindEntry* const e = QuestLeanBindLookup<kQuestLeanBindEntries>(quest_lean_bind_table_, in.texset);
  const NativeCommand* src = nullptr;
  uint8_t audit_mask = 0;  // (P1AuditCounts on the in-frame source: kP1AuditBcr | kP1AuditN2)
  if (e) {
    in.entry = true;
    in.e_used = e->used_texture_mask;
    in.e_sig = e->inputs_signature;
    in.e_frame_walk = e->frame_walk;
    in.e_source = e->frame_source != nullptr;
    in.e_dynamic = e->dynamic;
    in.e_interval = e->frame_interval;
    if (e->frame_walk == walk.serial && e->frame_source) {
      src = e->frame_source;
      in.s_failed = src->failed_texture_mask;
      in.s_used = src->used_texture_mask;
      in.s_on_page = QuestLeanBindOnCurrentPage(*src);
      in.s_sig = src->texture_inputs_signature;
      in.s_prepared = src->bindings_prepared;
      in.s_id = src->quest_binding_id;
      in.s_inputs_eq = true;  // (the stage compare last: only when every other term holds)
      audit_mask = NdpP1AuditCounts(*src, rr.p1_audit_scan);  // (quest_ndp::P1AuditCounts: a later reuse of src counts)
      in.audit = audit_mask != 0;
    }
  }
  uint8_t why = GAliasGateOf(in);
  if (why == kP1Audit) {  // (kP1Audit precedes kP1Bind .. kP1Inputs -- what the term really cost)
    rr.p1_audit_bcr += (audit_mask & kP1AuditBcr) != 0;
    rr.p1_audit_n2 += (audit_mask & kP1AuditN2) != 0;
    GAliasIn t = in;
    t.audit = false;
    rr.p1_audit_lost += GAliasGateOf(t) == kP1Ok && NdpP1InputsEqual(lean, *src);
  }
  if (why == kP1Ok && !NdpP1InputsEqual(lean, *src)) {
    in.s_inputs_eq = false;
    why = GAliasGateOf(in);
  }
  ++rr.p1_why[why];
  bool twin = false;
  if (why == kP1Ok) {
    if (p1.chk && p1.twin_tick++ % kP1TwinEvery == 0) {
      twin = true;
    } else {
      p1.slots.Set(k, kPsAlias, src);
      ++rr.p1_alias;
      rr.p1_audit_alias += audit_on;
      source = src;
      entry_out = e;
      return 1;
    }
  }
  if (NdpP1::PpFill(*this, d, lean, int32_t(k), z.registry) < 0) {  // [pp~] if (NdpFillHolder(d, lean, int32_t(k), z.registry) < 0) {
    p1.slots.Set(k, kPsNone);
    ++rr.p1_lazy_fail;
    return -1;
  }
  ++rr.p1_lazy_fill;
  p1.slots.Set(k, twin ? kPsTwin : kPsFilled, nullptr, twin ? src : nullptr);
  return 0;
}

// RC-P1: the in-frame hit's own side effects (lean_recorder.inc QuestLeanTryBindings: the keyed count at :396, the
// paged in-frame branch's :433-435 -- the GPU profile reuse count, the entry's LRU walk, the in-frame count); the
// binding copy itself is the alias. rc_src_check.py pins QuestLeanTryBindings' text these lines mirror.
void Gta4NativeGraphicsSystem::NdpP1InFrameHit(const QuestLeanBindWalk& walk, QuestLeanBindEntry& entry) {
  auto& counts = quest_lean_bind_counts_;
  ++counts[kQuestLeanBindKeyed];
  AddNativeGpuProfileCounter(performance::Counter::kTextureBindingReuses);
  entry.last_walk = walk.serial;
  ++counts[kQuestLeanBindInFrame];
}

// RC-P1 gate term kP1Inputs: the record's stage inputs (what NdpFillHolder writes into the holder: the texset's
// resources, its stages' PS texture handles in the holder's state object, the fetch words; zero / null elsewhere) equal
// the source's on every used stage -- the holder and the source are then the same `previous` for every later
// prepared_inputs_equal (NativePreparedTextureInputsEqual's fields for a signature-less next draw).
bool Gta4NativeGraphicsSystem::NdpP1InputsEqual(const QuestLeanDraw& lean, const NativeCommand& source) const {
  if (!source.pipeline_state) return false;
  std::array<const NativeTextureResource*, kTextureStageCount> res{};
  std::array<uint32_t, kTextureStageCount> handle{};
  std::array<xenos::xe_gpu_texture_fetch_t, kTextureStageCount> fetch{};
  for (const QuestLeanTextureSet::Stage& stage : lean.texset->stages) {
    if (stage.stage >= kTextureStageCount) continue;
    xenos::xe_gpu_texture_fetch_t& f = fetch[stage.stage];
    f.dword_0 = stage.fetch[0];
    f.dword_1 = stage.fetch[1];
    f.dword_2 = stage.fetch[2];
    f.dword_3 = stage.fetch[3];
    f.dword_4 = stage.fetch[4];
    f.dword_5 = stage.fetch[5];
    handle[stage.stage] = stage.state_handle;
    if (stage.resource) res[stage.stage] = stage.resource;
  }
  for (uint32_t mask = lean.material->used_texture_mask; mask; mask &= mask - 1) {
    const uint32_t s = uint32_t(std::countr_zero(mask));
    if (s >= kTextureStageCount) break;
    if (source.textures[s].get() != res[s] || source.pipeline_state->textures[s] != handle[s] ||
        std::memcmp(&source.texture_fetches[s], &fetch[s], sizeof(fetch[s])) != 0)
      return false;
  }
  return true;
}

// RC-P1: NdpBindSourceOf's part for slot `k` while the last PFT call ran P1 -- the alias, none (still lazy / its
// fill failed), or null with none false (the pool slot; a twin compared first).
const Gta4NativeGraphicsSystem::NativeCommand* Gta4NativeGraphicsSystem::NdpP1SourceOf(uint32_t k, bool& none) const {
  using namespace quest_ndp;
  const NdpP1& p1 = *ndp_p1_;
  const uint8_t st = p1.slots.StateOf(k);
  const uint8_t use = P1UseOf(st);
  if (use == kPuAlias) return p1.slots.alias[k];
  if (use == kPuNone) {
    none = true;
    return nullptr;
  }
  if (st == kPsTwin && p1.slots.twin[k]) [[unlikely]] {
    const NativeCommand& h = ndp_hold_pool_[k];
    const NativeCommand& a = *p1.slots.twin[k];
    ++g_ndp_rcr.p1_twin;
    if (const uint32_t bad = P1FieldDiff(h, a)) {
      ++g_ndp_rcr.p1_twin_bad;
      static uint32_t logs = 0;  // (recorder only)
      if (logs < 16) {
        ++logs;
        NdpLog(fmt::format("GTA4C c1rc-twin slot={} bad={:#x} page={}/{} id={}/{} realized={:08X}/{:08X} used={:08X} "
                           "texset={}",
                           k, bad, h.descriptor_page, a.descriptor_page, h.quest_binding_id, a.quest_binding_id,
                           h.realized_image_mask, a.realized_image_mask, h.used_texture_mask,
                           uint64_t(h.quest_draw_key.texset)));
      }
    }
  }
  return nullptr;
}

// RC-P1: native `di`'s binding source is an aliased slot (the alias kind of the O-CL-G per-path data).
bool Gta4NativeGraphicsSystem::NdpP1AliasOf(uint32_t di) const {
  if (!ndp_p1_pft_ || ndp_bind_serial_ != g_ndp_swap_serial || di >= ndp_bind_src_.size()) return false;
  const int32_t s = ndp_bind_src_[di];
  return s >= 0 && uint32_t(s) < ndp_hold_used_ && ndp_p1_->slots.StateOf(uint32_t(s)) == quest_ndp::kPsAlias;
}

// O-CL field side check (bit 2048 with 8192) at a sampled mirror carrier, before B records: each native draw's binding
// source (holder or opener) against its mirrored expansion (path A: the record's own expansion right behind the
// carrier, prepared by its own full path) -- realization, the realized / guest-null / failed masks, the sampled views
// (where both are set: the walk's reuse leaves them null without copy_views, as for any expansion), and per used stage
// the VkImageView / VkSampler actually written at (page, index) (QuestLeanCanonicalStageBinding, lean_recorder.inc:
// the page slot's generation + views and sampler in the paged mode; the stable slot / view otherwise). Pages, indices
// and binding ids legitimately differ and are not compared. (RC-P1 "Twin": `g` -- an even G mirror carrier under bit
// 1, its natives' sources aliases or holders; counted on c1rc g_field_chk / field_bad, c1live-r stays the atlas')
void Gta4NativeGraphicsSystem::NdpOclFieldCheck(const NativeCommand& carrier, size_t ci, bool g) {  // [rc~] void Gta4NativeGraphicsSystem::NdpOclFieldCheck(const NativeCommand& carrier, size_t ci) {
  using namespace quest_ndp;
  static uint32_t logs = 0;  // (recorder only)
  if (!ci) return;
  const NativeCommand& opener = CmdC(ci - 1);
  const uint32_t first = carrier.quest_ndp_first, count = carrier.quest_ndp_count;
  for (uint32_t j = 0; j < count; ++j) {
    if (ci + 1 + j >= current_frame_.size() || first + j >= g_ndp_frame_draws.size()) break;
    const NdpDraw& d = g_ndp_frame_draws[first + j];
    const NativeCommand& e = CmdC(ci + 1 + j);
    if (!(e.quest_ndp_flags & kNdpCmdMirror) || e.type != CommandType::kDrawIndexedPrimitive ||
        e.quest_lean_record != ((uint64_t(d.lean_frame) << 32) | (uint64_t(d.record) + 1)))
      continue;  // (not the record's own expansion: nothing to compare)
    bool none = false;
    const NativeCommand* const src = NdpBindSourceOf(first + j, none);
    if (none) continue;  // (counted fail_hold by the walk)
    const NativeCommand& b = src ? *src : opener;
    ++(g ? g_ndp_rcr.g_field_chk : g_ndp_lr.field_chk);  // [rc~] ++g_ndp_lr.field_chk;
    uint32_t bad = 0;
    if (b.binding_realization != e.binding_realization) bad |= 1u;
    if (b.realized_image_mask != e.realized_image_mask || b.realized_sampler_mask != e.realized_sampler_mask ||
        b.guest_null_texture_mask != e.guest_null_texture_mask || b.failed_texture_mask != e.failed_texture_mask)
      bad |= 2u;
    for (uint32_t s = 0; s < kTextureStageCount; ++s)
      if (b.quest_sampled_views[s] && e.quest_sampled_views[s] && b.quest_sampled_views[s] != e.quest_sampled_views[s])
        bad |= 4u;
    for (uint32_t mask = e.used_texture_mask; mask; mask &= mask - 1) {
      const uint32_t s = uint32_t(std::countr_zero(mask));
      if (s >= kTextureStageCount) break;
      if (QuestLeanCanonicalStageBinding(b, s) != QuestLeanCanonicalStageBinding(e, s)) bad |= 8u;
    }
    if (!bad) continue;
    ++(g ? g_ndp_rcr.field_bad : g_ndp_lr.field_bad);  // [rc~] ++g_ndp_lr.field_bad;
    if (logs < 16) {
      ++logs;
      NdpLog(fmt::format("GTA4C c1tex-field frame={} record={} src={} bad={:#x} used={:08X} realized={:08X}/{:08X} "
                         "vs {:08X}/{:08X} page={}/{} texset={}",
                         d.lean_frame, d.record, src ? "holder" : "opener", bad, e.used_texture_mask,
                         b.realized_image_mask, b.realized_sampler_mask, e.realized_image_mask, e.realized_sampler_mask,
                         b.descriptor_page, e.descriptor_page, uint64_t(e.quest_draw_key.texset)));
    }
  }
}
#include "../pp/pp.inc"  // PP-1: the pre-fence holder pass and the take (NdpP1Visit above)
