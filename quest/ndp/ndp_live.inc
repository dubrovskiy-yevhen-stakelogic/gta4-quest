// Track C C-1 LIVE: the recorder's side of the native recording of shadow-atlas casters, behind gta4_quest_c bit 1024
// (the worker's side and the frame latch: quest/ndp/ndp.inc; the std-only rules and counters: quest/ndp/ndp_live.h).
// Included by graphics_system.cpp inside rex::graphics::gta4_native right after ndp.inc (it uses the O-G twins /
// compare helpers of nd_dual_record.inc and nd_og_oracle.inc, included earlier).
//
// THE RECORD VIEW. A native draw is recorded through the old path's own functions -- GetOrCreateDrawPipeline (the
// same pipeline caches: the material layout's NativePipelineState object below carries the same shader / declaration
// objects and strides, P4b gets the record's key ids), BindCommonDrawState (ring constants at the record's offsets,
// the shared block, dynamic state, push constants), RecordIndexedPrimitive (stream / index upload memos, the vertex
// cache order, restart / quad / fan conversion, vkCmdDrawIndexed into the stereo tape) -- given a recorder-owned
// NativeCommand VIEW filled from the record and its interns (NdpFillView). The view is one object for the whole
// session: never queued, retained, recycled or touched by the worker; its pipeline state is one object per material
// layout (vertex shader, declaration object, strides) whose per-draw words (streams, targets, Set* handles) are patched
// when the record's interns change; its shader snapshot and constant versions are one set whose ring pointers are
// patched per draw (ring draws only: the binding cache of the arena path keys versions by identity, so a draw whose
// ring copy is not this frame's gets fresh versions, kept alive until the next frame -- ring_fb). The binding-walk
// results (descriptor page / copy / epochs, index arrays, binding id, sampled views) are the group opener's: a
// textureless draw's walk result is its predecessor's when the inputs are equal (the walk's own reuse), which is what
// the old path would have produced for it. No allocation per draw (but ring_fb, counted: ~0 on a healthy frame). Two
// views alternate: a hook pointer taken for one draw never names the next one.
//
// THE CARRIER WALK (graphics_system.cpp record loop, the block before `queued_command`): per native draw the fast path
// does the old body's work for an atlas caster in a quiet frame -- the window hooks (T-hold note, SH1), the shadow
// skip / off, the fixed-state check, the target memo (QuestResolveRenderingTarget + ClassifyTemporalDraw), the deferred
// clear scope begin, the old loop's DIP merge rule over consecutive native draws, RecordIndexedPrimitive, the
// recorded / scope-draw counts and the depth / stencil content claims -- inside the scope the opener left open. Every
// other case (no open matching scope, a recorder mode, a due on the carrier's index) takes the slow path: the whole
// loop body with queued_command = the view (the loop index holds on the carrier until its last draw).
//
// O-CL (bit 2048; quest_ndp::OracleVerdict): a mirror carrier (the worker expanded the group's records behind it)
// is a sample. S at the carrier: the open scope ends, the real atlas is copied into twin T_B; B: the carrier's native
// draws go through THE PRODUCTION CARRIER WALK (the same fast-path code, the same merge rule, view, fixed-state check,
// target memo and scope test) with its scope on T_B (NdpOclBBegin / NdpOclBEnd; bit 4096: one draw, the one with the
// most indices, is skipped and no merge spans it); a draw that would leave the fast path stops B (o_skip slow: A still
// draws the group). The window hooks (T-hold note, SH1) and the claims are the real atlas'
// bookkeeping: A does them for the same draws, B does not repeat them; an SH1 drop / outside work between S and V
// skips the sample (o_skip sh1). A: the mirrored expansions record the old way into the real atlas; V at the first
// command after them: the scope ends (an open A-full run is issued), the real atlas is copied into T_A and
// nd_og_compare.comp compares depth (32-bit words) and stencil of every pixel; the result is read after the slot's
// fence (NdpOclOnSlotCompleted).

namespace {
// ---- recorder (single thread: plain fields) ----
uint32_t g_ndp_r_bits = 0;          // gta4_quest_c latched at RecordNativeFrame (0: nothing counted / logged)
uint32_t g_ndp_r_hint_cv = 0;       // pipeline table | stream table << 1 | recorder hints << 2 (latched per frame)
uint64_t g_ndp_r_frame = 0;         // recorded frames (O-CL: a completion of the sample's slot in a later frame)
uint64_t g_ndp_r_t0 = 0;            // the line window's start
uint64_t g_ndp_r_fast_tick = 0, g_ndp_r_leg_tick = 0, g_ndp_r_slow_tick = 0;
uint64_t g_ndp_r_slowg_tick = 0;  // the kSlowG views' 1-of-16 timer tick (the atlas' ticks unmoved)
// a kSlowG view carries the record's NdCmd masks through its old body (NdpShSetMasks); the next carrier block entry
// resets both views' nd_cmd (the S1 rule: the masks never outlive the draw).
bool g_ndp_view_masks_g = false;
quest_ndp::LiveR g_ndp_lr;
// C-1 T1: the texture walk's (PFT) counts of the frame being recorded (PFT runs before this frame's window step; zeroed
// at every PFT entry so the cached-backend replay counts once; added to g_ndp_lr by NdpLiveRecorderFrame)
quest_ndp::PftCounts g_ndp_pft_n;
// Fresh constant versions / shader snapshots of draws whose ring copy is not this frame's (kept until the next frame).
std::vector<std::shared_ptr<const void>> g_ndp_r_keep;
// S1 (bit 32768 with 1024; quest/ndp/ndp_sh.inc): the c1sh window (logged with c1live-r) and the O-CL control
// variant it was counted under (gta4_quest_c_ocl_nc, latched per recorded frame).
quest_ndp::LiveS g_ndp_ls;
uint32_t g_ndp_r_ocl_nc = 0;
// S2 (quest/ndp/ndp_g.h; the G class latched): the recorder's G census (the c1g side=r line, logged with c1live-r).
quest_ndp::GCensusR g_ndp_gr0;
// S2 (bit 16384 with 1024 | 8192): the recorder's live G window (c1g side=r), the PFT side of this frame's G
// carriers (zeroed at each PFT entry, added after the window step, as g_ndp_pft_n), and whether the holders being
// visited are a G carrier's (their outcomes count on c1g).
quest_ndp::LiveGR g_ndp_lgr;
// S2 (O-CL-G): the recorder's side of the G samples (c1g-ocl side=r) and the arm it was counted under.
quest_ndp::GOclR g_ndp_goclr;
uint32_t g_ndp_goclr_alt = 1;
quest_ndp::PftGCounts g_ndp_pft_g;
bool g_ndp_pft_hold_g = false;
uint32_t g_ndp_pft_g_tick = 0;
// PFT: 1 of 4 G carriers timed from its holder build to the end of its holders' walk visits (0: not timed).
inline uint64_t NdpPftGBegin(uint32_t natives) {
  if ((g_ndp_pft_g_tick++ & g_m61_g_mask) != 0) return 0;  // (3, or 0 while gta4_quest_m61 bit 32)
  g_ndp_pft_g.holder_natives += natives;
  return QcpuNowNs();
}
inline uint64_t NdpPftGEnd(uint64_t t0) {
  g_ndp_pft_g.holder_ns += QcpuNowNs() - t0;
  ++g_ndp_pft_g.holder_timed;
  return 0;
}
// (quest_ndp::OclNcEffective): the last gta4_quest_c_ocl_nc 0 / 1 the O-CL control read, the value a 2 / 3 without
// 32768 keeps (as the old range 0..1 kept it), and whether that was logged.
uint32_t g_ndp_ocl_nc_ok = 0;
bool g_ndp_ocl_nc_warned = false;
// ---- RC-0 (recorder, single thread) ----
// The recorder latch of gta4_quest_c_rc (NdpRcRecorderLatch, once per recorded frame: its bits minus the ignored ones;
// PFT runs before it, so PFT reads the previous frame's), its PROBE bit, the c1rc / c1g-rc side=r windows (logged with
// c1live-r / c1g side=r), and A0's mark: RecordIndexedPrimitive inside the carrier block books its level-2 split under
// rip_ndp (c_ndp's child), never under c_idx's rip (c_idx is not open there).
uint32_t g_ndp_rc_r = 0;
bool g_ndp_rc_probe_r = false;
// RC-GO1: the rc value the frame requested (before the ignore rules: gfast_frame_why counts frames that asked for 32),
// this frame's GFAST verdict (NdpGFastFrameLatch), the per-draw samples' ticks (the class-check refusal on G check
// frames, the merge-scan check)
uint32_t g_ndp_rc_req_r = 0;
bool g_ndp_gfast_r = false;
uint32_t g_ndp_rc_cls_tick = 0, g_ndp_rc_merge_tick = 0;
quest_ndp::RcR g_ndp_rcr;
quest_ndp::RcGR g_ndp_rcgr;
bool g_ndp_in_carrier = false;
uint32_t g_ndp_rc_tick = 0, g_ndp_rc_pred_tick = 0;  // the stamps' 1-of-16 ticks (op / blk, look-ahead)
uint64_t g_ndp_rc_pred_heads = 0;                     // nd_af_runs' head count at the sampled look-ahead's start
// A0: the carrier block's mark (set with qcpu_ndp, cleared when the block's scope closes).
struct NdpInCarrier {
  NdpInCarrier() { g_ndp_in_carrier = true; }
  ~NdpInCarrier() { g_ndp_in_carrier = false; }
  NdpInCarrier(const NdpInCarrier&) = delete;
  NdpInCarrier& operator=(const NdpInCarrier&) = delete;
};
// A0: one sampled interval into (ns, n) -- the iteration / visit / block it is declared in (Begin: armed).
struct NdpRcStamp {
  uint64_t t0 = 0;
  uint64_t* ns = nullptr;
  uint64_t* n = nullptr;
  void Begin(uint64_t& ns_out, uint64_t& n_out) {
    ns = &ns_out;
    n = &n_out;
    t0 = QcpuNowNs();
  }
  ~NdpRcStamp() {
    if (t0) [[unlikely]] {
      *ns += QcpuNowNs() - t0;
      ++*n;
    }
  }
};
// A0 the G openers of the recorded frame (the worker's positions, ascending): a cursor per walk (the record loop's
// index and the PFT walk's only move forward).
struct NdpRcOpCursor {
  size_t i = 0;
  bool At(size_t index) {
    const std::vector<uint32_t>& v = g_ndp_frame_gop;
    while (i < v.size() && v[i] < index) ++i;
    return i < v.size() && v[i] == index;
  }
};
// A0 fa_ns: the atlas fast native's part since mark t into fa[k]; returns the new mark.
inline uint64_t NdpRcFaMark(uint64_t& fa, uint64_t t) {
  const uint64_t now = QcpuNowNs();
  fa += now - t;
  return now;
}
}  // namespace

// One pipeline-state object per material layout (recorder): what GetOrCreateDrawPipeline / QuestWriteRecorderHints read
// as identity is fixed per object, the per-draw words are patched when the interns change.
struct Gta4NativeGraphicsSystem::NdpRecMat {
  // key (full compare)
  const NativeShader* vs = nullptr;
  const NativeShader* ps = nullptr;
  const NativeVertexDeclaration* decl = nullptr;
  uint64_t vs_hash = 0, decl_hash = 0;
  uint32_t vs_handle = 0, ps_handle = 0, decl_handle = 0, registry = 0;
  std::array<uint32_t, kVertexStreamCount> strides{};
  // value
  std::shared_ptr<NativePipelineState> state;
  uint32_t hint_cv = UINT32_MAX;  // the latch the hints below were computed under
  bool hinted = false;            // QuestWriteRecorderHints would set quest_hint_state
  uint64_t identity = 0, stream_decl_hash = 0, stream_shader_hash = 0;
  uint32_t required = 0;
  bool hashes_valid = false;
  // The interns the per-draw words were last patched from, by id (process-monotonic, never reused: an intern's address
  // may be reused after the producer evicts it).
  uint64_t last_streams = 0, last_targets = 0, last_texset = 0;
};

// The view's state object of a material layout (MRU, then a scan; the atlas uses a few dozen layouts).
namespace {
template <class RecMat, class Material, class Decl>
bool NdpRecMatMatches(const RecMat& m, const quest_ndp::NdpDraw& d, const Material& material, const Decl* decl,
                      uint32_t registry) {
  if (m.vs != d.vs || m.ps != d.ps || m.decl != decl || m.registry != registry ||
      m.vs_handle != material.vertex_shader || m.ps_handle != material.pixel_shader ||
      m.decl_handle != material.declaration || m.strides != material.strides)
    return false;
  return m.vs_hash == (m.vs ? m.vs->hash : 0) && m.decl_hash == (m.decl ? m.decl->content_hash : 0);
}
// C-1 T1 step 3 (factored out of NdpFillView, no behaviour change): the per-draw words of a state object, as
// SnapshotPipeline(draw) copies them from the worker's Set* state (equal to the interns by the admission's xcheck
// gate): stream bindings and the index handle, targets and the DS trace, texture handles. The view patches each under
// its intern-id memo (NdpRecMat::last_*); a binding holder (ndp_bind.inc) patches its own state copy with all three.
template <class State, class Streams>
void NdpPatchStreams(State& st, const Streams& streams) {
  for (uint32_t s = 0; s < kVertexStreamCount; ++s) {
    const quest_r112::StreamValues sv = QuestLeanStreamAt(streams, s);
    st.vertex_streams[s] = {sv.state_handle, sv.offset, sv.stride, sv.stride_words};
  }
  st.index_buffer = streams.index_state_handle;
}
template <class State, class Targets>
void NdpPatchTargets(State& st, const Targets& targets) {
  for (uint32_t t = 0; t < kRenderTargetCount; ++t) st.render_targets[t] = targets.descriptors[t];
  st.depth_stencil = targets.descriptors[kRenderTargetCount];
  st.depth_stencil_trace_wrapper = targets.depth_stencil_trace_wrapper;
  st.depth_stencil_trace_caller = targets.depth_stencil_trace_caller;
}
template <class State, class TexSet>
void NdpPatchTextures(State& st, const TexSet& texset) {
  st.textures.fill(0);
  for (const auto& stage : texset.stages)
    if (stage.stage < kTextureStageCount) st.textures[stage.stage] = stage.state_handle;
}
template <class State, class Streams, class Targets, class TexSet>
void NdpPatchStateFrom(State& st, const Streams& streams, const Targets& targets, const TexSet& texset) {
  NdpPatchStreams(st, streams);
  NdpPatchTargets(st, targets);
  NdpPatchTextures(st, texset);
}
// the worker's declaration object of native draw `d` (an element of g_ndp_frame_draws; the side list runs parallel
// to it), or null.
inline const std::shared_ptr<const void>* NdpDeclKeep(const quest_ndp::NdpDraw& d) {
  const size_t di = size_t(&d - g_ndp_frame_draws.data());
  if (di >= g_ndp_frame_draws.size() || di >= g_ndp_frame_decl.idx.size()) return nullptr;
  const uint32_t ki = g_ndp_frame_decl.idx[di];
  if (ki >= g_ndp_frame_decl.keep.size() || !g_ndp_frame_decl.keep[ki]) return nullptr;
  return &g_ndp_frame_decl.keep[ki];
}
}  // namespace

// The arena record of native draw `d`, or null when its slot was reopened or its interns are not the draw's (stale).
const Gta4NativeGraphicsSystem::QuestLeanDraw* Gta4NativeGraphicsSystem::NdpRecordOf(
    const quest_ndp::NdpDraw& d) const {
  if (d.slot >= kQuestLeanArenaSlots || d.record >= kQuestLeanArenaDraws) return nullptr;
  const QuestLeanArena& arena = QuestLeanArenas()[d.slot];
  // (bit 2 keeps the slot until recorder_done passes this frame: a reopened slot is a lifetime violation, never read)
  if (!arena.draws || arena.frame != d.lean_frame) return nullptr;
  const QuestLeanDraw& lean = arena.draws[d.record];
  if (lean.targets != d.targets || lean.fixed != d.fixed || lean.texset != d.texset || lean.streams != d.streams ||
      !lean.material || !lean.lighting)
    return nullptr;
  return &lean;
}

// The material layout's state object (MRU, then a scan, then a new one): what the view's pipeline_state names.
Gta4NativeGraphicsSystem::NdpRecMat* Gta4NativeGraphicsSystem::NdpRecMatOf(const quest_ndp::NdpDraw& d,
                                                                          const QuestLeanMaterial& material,
                                                                          const NativeVertexDeclaration* wdecl,
                                                                          const std::shared_ptr<const void>& wkeep,
                                                                          uint32_t registry) {
  NdpRecMat* m = ndp_rec_mat_last_;
  if (g_ndp_rc_probe_r) [[unlikely]] ++g_ndp_rcr.rm_calls;  // (RC-0 A0 rm[])
  if (!m || !NdpRecMatMatches(*m, d, material, wdecl, registry)) {
    m = nullptr;
    for (auto it = ndp_rec_mats_.rbegin(); it != ndp_rec_mats_.rend(); ++it)
      if (NdpRecMatMatches(**it, d, material, wdecl, registry)) {
        m = it->get();
        break;
      }
    // (RC-1: the scan length is recounted here under PROBE -- the position of the match from the back, else
    // every entry -- so the scan loop above is the base's and rc 0 pays nothing in it)
    if (g_ndp_rc_probe_r) [[unlikely]] {
      uint64_t ndp_rc_scan = ndp_rec_mats_.size();
      if (m) {
        ndp_rc_scan = 0;
        for (auto it = ndp_rec_mats_.rbegin(); it != ndp_rec_mats_.rend(); ++it) {
          ++ndp_rc_scan;
          if (it->get() == m) break;
        }
      }
      quest_ndp::RcR& rr = g_ndp_rcr;
      ++rr.rm_mru_miss;
      rr.rm_scan_sum += ndp_rc_scan;
      rr.rm_scan_max = std::max(rr.rm_scan_max, ndp_rc_scan);
      if (!m && ndp_rec_mats_.size() >= 512) ++rr.rm_clears;
    }
    if (!m) {
      if (ndp_rec_mats_.size() >= 512) ndp_rec_mats_.clear();  // (a registry churn: the pipeline memos restart)
      auto fresh_mat = std::make_shared<NdpRecMat>();
      NdpRecMat& n = *fresh_mat;
      n.vs = static_cast<const NativeShader*>(d.vs);
      n.ps = static_cast<const NativeShader*>(d.ps);
      n.decl = wdecl;
      n.vs_hash = n.vs ? n.vs->hash : 0;
      n.decl_hash = n.decl ? n.decl->content_hash : 0;
      n.vs_handle = material.vertex_shader;
      n.ps_handle = material.pixel_shader;
      n.decl_handle = material.declaration;
      n.registry = registry;
      n.strides = material.strides;
      n.state = std::make_shared<NativePipelineState>();
      NativePipelineState& st = *n.state;
      st.vertex_shader = material.vertex_shader;
      st.pixel_shader = material.pixel_shader;
      st.vertex_shader_resource = n.vs;
      st.pixel_shader_resource = n.ps;
      st.vertex_declaration = material.declaration;
      st.vertex_declaration_resource = std::static_pointer_cast<const NativeVertexDeclaration>(wkeep);  // (holds it)
      for (uint32_t s = 0; s < kVertexStreamCount; ++s) {
        st.vertex_streams[s].stride = material.strides[s];
        st.vertex_streams[s].stride_words = material.stride_words[s];
      }
      ndp_rec_mats_.push_back(std::move(fresh_mat));
      m = ndp_rec_mats_.back().get();
    }
    ndp_rec_mat_last_ = m;
  }
  return m;
}

const Gta4NativeGraphicsSystem::NativeCommand* Gta4NativeGraphicsSystem::NdpFillView(const quest_ndp::NdpDraw& d,
                                                                                     const NativeCommand& opener,
                                                                                     const NativeCommand* source,
                                                                                     bool no_source, bool fresh,
                                                                                     bool g) {
  const QuestLeanDraw* const record = NdpRecordOf(d);
  if (!record) return nullptr;
  const QuestLeanDraw& lean = *record;
  const QuestLeanArena& arena = QuestLeanArenas()[d.slot];
  const QuestLeanMaterial& material = *lean.material;
  const QuestLeanStreamSet& streams = *lean.streams;
  const QuestLeanTargets& targets = *lean.targets;
  const QuestLeanFixed& fixed = *lean.fixed;
  const QuestLeanTextureSet& texset = *lean.texset;
  const QuestLeanLighting& lighting = *lean.lighting;
  // the worker's declaration object of this draw (the producer mirror's material object is a separate copy; the
  // pipeline caches key the object).
  const std::shared_ptr<const void>* const keep = NdpDeclKeep(d);
  if (!keep) return nullptr;
  const std::shared_ptr<const void>& wkeep = *keep;
  const NativeVertexDeclaration* const wdecl = static_cast<const NativeVertexDeclaration*>(wkeep.get());
  // ---- the material layout's pipeline state ----
  const uint32_t registry = shader_registry_generation_.load(std::memory_order_relaxed);
  NdpRecMat* const m = NdpRecMatOf(d, material, wdecl, wkeep, registry);
  NativePipelineState& st = *m->state;
  // The per-draw words (NdpPatch*), each when its intern's id changed.
  if (m->last_streams != uint64_t(streams.id) || !streams.id) {
    NdpPatchStreams(st, streams);
    m->last_streams = uint64_t(streams.id);
  }
  if (m->last_targets != uint64_t(targets.id) || !targets.id) {
    NdpPatchTargets(st, targets);
    m->last_targets = uint64_t(targets.id);
  }
  if (m->last_texset != uint64_t(texset.id) || !texset.id) {
    NdpPatchTextures(st, texset);
    m->last_texset = uint64_t(texset.id);
  }
  // QuestWriteRecorderHints' fields for this state object (under the frame's latch of its three cvars).
  if (m->hint_cv != g_ndp_r_hint_cv) {
    m->hint_cv = g_ndp_r_hint_cv;
    m->hinted = g_ndp_r_hint_cv && m->vs && st.vertex_declaration_resource;
    m->identity = m->stream_decl_hash = m->stream_shader_hash = 0;
    m->required = 0;
    m->hashes_valid = false;
    if (m->hinted) {
      const NativeVertexDeclaration* declaration = st.vertex_declaration_resource.get();
      if (g_ndp_r_hint_cv & 1u) {
        m->identity = NdpIdentity(m->vs, m->ps, declaration, m->strides);
      }
      if (g_ndp_r_hint_cv & 2u) {
        m->stream_decl_hash = declaration->content_hash;
        m->stream_shader_hash = m->vs->input_signature_hash;
        m->hashes_valid = true;
      }
      if (g_ndp_r_hint_cv & 4u) {
        std::array<bool, kVertexStreamCount> required{};
        const bool ok = GetRequiredVertexStreams(st, required);
        uint32_t hint = 0x80000000u | (ok ? 0u : 0x40000000u);
        if (ok)
          for (uint32_t s = 0; s < kVertexStreamCount; ++s)
            if (required[s]) hint |= 1u << s;
        m->required = hint;
      }
    }
  }
  // ---- the view (two alternate) ----
  const uint32_t vi = ndp_view_i_ ^= 1u;
  if (!ndp_view_[vi]) {
    ndp_view_[vi] = std::make_unique<NativeCommand>();
    ndp_view_[vi]->bytes.resize(sizeof(DrawIndexedPrimitiveCommand));
    ndp_view_shader_[vi] = std::make_shared<NativeShaderState>();
    auto vs = std::make_shared<ConstantStateVersion>();
    auto ps = std::make_shared<ConstantStateVersion>();
    // "NDP": one identity per view for every ring draw (the ring path reads no token; a draw that would take the arena
    // path -- a ring copy not this frame's, a zero offset -- gets fresh versions: ring_fb)
    vs->token = {0x4E44500000000000ull | (uint64_t(vi) << 8), 1};
    ps->token = {0x4E44500000000001ull | (uint64_t(vi) << 8), 1};
    vs->byte_size = kVertexConstantsSize;
    ps->byte_size = kPixelConstantsSize;
    ndp_view_vs_[vi] = vs;
    ndp_view_ps_[vi] = ps;
    NativeShaderState& sh = *ndp_view_shader_[vi];
    sh.vertex_constants = ndp_view_vs_[vi];
    sh.pixel_constants = ndp_view_ps_[vi];
    sh.versions.components[size_t(DirtyStateComponent::kVertexConstants)] = vs->token;
    sh.versions.components[size_t(DirtyStateComponent::kPixelConstants)] = ps->token;
    sh.versions.components[size_t(DirtyStateComponent::kBooleanConstants)] = {quest_ndp::kNdpViewBoolEpoch, 1};
  }
  // : the view's boolean stamp, per draw (the two view objects serve both classes). A G native whose booleans equal its
  // opener's takes the OPENER's stamp, so its shared rest -- link item 6 of the walk's proof and of the A-full feed --
  // equals the opener's run when every other key word does (with the fixed NDP stamp no view's rest ever equalled a
  // command's: 0 natives proved). Identity only: the shared block reads the boolean values (key words of their own),
  // never the stamp. Every other view keeps the NDP stamp.
  {
    const NativeShaderState* const os = opener.shader_state.get();
    ndp_view_shader_[vi]->versions.components[size_t(DirtyStateComponent::kBooleanConstants)] =
        quest_ndp::GViewBoolStamp(g, d.vs_bool, d.ps_bool, os != nullptr, os ? os->vertex_booleans : 0u,
                                  os ? os->pixel_booleans : 0u,
                                  os ? os->versions.Get(DirtyStateComponent::kBooleanConstants) : StateVersionStamp{},
                                  StateVersionStamp{quest_ndp::kNdpViewBoolEpoch, 1});
  }
  NativeCommand& v = *ndp_view_[vi];
  v.type = CommandType::kDrawIndexedPrimitive;
  {
    // The title command as the expansion writes it (QuestLeanExpandRecord).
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
    if (v.bytes.size() != sizeof(draw)) v.bytes.resize(sizeof(draw));
    std::memcpy(v.bytes.data(), &draw, sizeof(draw));
  }
  v.lighting = lighting.lighting;
  v.light_trace_id = lighting.light_trace_id;
  v.light_trace_technique = lighting.light_trace_technique;
  v.light_trace_mode = lighting.light_trace_mode;
  v.render_phase = RenderPhase(d.phase);  // (= the worker's phase stack top: the admission's gate 6)
  v.render_phase_object = d.phase_object;
  v.used_texture_mask = material.used_texture_mask;
  v.dirty_components = lean.dirty_components;
  v.quest_draw_key = {targets.id, fixed.id, material.id, texset.id, streams.id};
  v.quest_lean_record = (uint64_t(d.lean_frame) << 32) | (uint64_t(d.record) + 1);
  for (uint32_t t = 0; t < kRenderTargetCount; ++t) v.snapshot_render_targets[t] = targets.descriptors[t];
  v.snapshot_depth_stencil = targets.descriptors[kRenderTargetCount];
  v.fixed_function_state = fixed.state;
  v.captured_fixed_function_state_hash = fixed.captured_hash;
  v.recorded_fixed_function_state_hash = fixed.recorded_hash;
  // C-1 T1 step 6a: the expansion is a fresh command, zero outside its texset's stages; the view is reused, so the fetch
  // words of a stage an earlier draw set and this texset does not are zeroed (BuildSharedConstantKey reads the LOD bias
  // of every stage a shader of the draw samples, its override masks included). A textureless view (1028) never set a
  // stage (its texsets are empty): the mask stays 0 and nothing changes for it.
  {
    uint32_t set_mask = 0;
    for (const QuestLeanTextureSet::Stage& stage : texset.stages)
      if (stage.stage < kTextureStageCount) set_mask |= 1u << stage.stage;
    for (uint32_t stale = ndp_view_fetch_mask_[vi] & ~set_mask; stale; stale &= stale - 1)
      std::memset(&v.texture_fetches[std::countr_zero(stale)], 0, sizeof(v.texture_fetches[0]));
    ndp_view_fetch_mask_[vi] = set_mask;
  }
  for (const QuestLeanTextureSet::Stage& stage : texset.stages) {
    if (stage.stage >= kTextureStageCount) continue;
    xenos::xe_gpu_texture_fetch_t& fetch = v.texture_fetches[stage.stage];
    fetch.dword_0 = stage.fetch[0];
    fetch.dword_1 = stage.fetch[1];
    fetch.dword_2 = stage.fetch[2];
    fetch.dword_3 = stage.fetch[3];
    fetch.dword_4 = stage.fetch[4];
    fetch.dword_5 = stage.fetch[5];
  }
  // Resources (raw: the frame's capture pins hold them, as for the expansion's references).
  for (auto& buffer : v.vertex_buffers) buffer.reset();
  for (uint32_t mask = streams.compact ? streams.compact_present : (uint32_t{1} << kVertexStreamCount) - 1; mask;
       mask &= mask - 1) {
    const uint32_t s = uint32_t(std::countr_zero(mask));
    if (const NativeBufferResource* resource = streams.streams[s].resource)
      v.vertex_buffers[s] = ResourceRef<NativeBufferResource>::Raw(resource);
  }
  v.index_buffer = streams.index_resource ? ResourceRef<NativeBufferResource>::Raw(streams.index_resource)
                                          : ResourceRef<NativeBufferResource>{};
  // The texset's resources, as the expansion references them (raw: the frame's capture pins hold them). A texset
  // holds exactly the material's used stages (lean_builder.inc: the texset intern is built over used_texture_mask), so
  // a textureless caster (1028) has none and its view stays textureless bit for bit. C-1 T1 (bit 8192): a textured
  // caster's view names the same resources as its binding holder (ndp_bind.inc NdpFillHolder): NoteSampledViews and the
  // shared key's per-stage LOD rule (BuildSharedConstantKey) read them.
  for (auto& texture : v.textures) texture.reset();
  for (const QuestLeanTextureSet::Stage& stage : texset.stages)
    if (stage.stage < kTextureStageCount && stage.resource)
      v.textures[stage.stage] = ResourceRef<NativeTextureResource>::Raw(stage.resource);
  v.pipeline_state = ResourceRef<NativePipelineState>::Raw(&st);
  // SnapshotDrawConstants' worker-side fields and the recorder hints.
  v.pipeline_memo_signature = (d.flags & quest_ndp::kFlagHashOn) ? fixed.memo_signature : 0;
  v.texture_inputs_signature = d.tex_sig;
  v.quest_hint_state = m->hinted ? &st : nullptr;
  v.quest_pipeline_identity = m->identity;
  v.quest_stream_declaration_hash = m->stream_decl_hash;
  v.quest_stream_shader_hash = m->stream_shader_hash;
  v.quest_required_streams = m->required;
  v.quest_stream_hashes_valid = m->hashes_valid;
  const bool ring = (d.flags & quest_ndp::kFlagRing) != 0;
  v.worker_vertex_constants_offset = ring ? d.vs_off : 0;
  v.worker_pixel_constants_offset = ring ? d.ps_off : 0;
  v.worker_ring_serial = ring ? d.ring_serial : 0;
  // Constants: the record's ring copies (host order), as the expansion's versions name them, with the producer's
  // XXH3 of each copy (arena.ring_hash, 0 unless ring_validate was latched): BindCommonDrawState's ring_validate and
  // the post-fence rehash (QuestLeanNoteRingInflight) then cover native draws as they cover expansions.
  const uint8_t* const ring_mapping = worker_constant_ring_.mapping;
  const uint64_t vs_hash = arena.ring_hash ? arena.ring_hash[size_t(d.record) * 2] : 0;
  const uint64_t ps_hash = arena.ring_hash ? arena.ring_hash[size_t(d.record) * 2 + 1] : 0;
  if (!fresh) {
    ConstantStateVersion& vs = *ndp_view_vs_[vi];
    ConstantStateVersion& ps = *ndp_view_ps_[vi];
    vs.quest_lean_host = ring_mapping ? ring_mapping + d.vs_off : nullptr;
    vs.quest_lean_host_bytes = d.vs_bytes;
    vs.quest_lean_host_hash = vs_hash;
    ps.quest_lean_host = ring_mapping ? ring_mapping + d.ps_off : nullptr;
    ps.quest_lean_host_bytes = d.ps_bytes;
    ps.quest_lean_host_hash = ps_hash;
    ndp_view_shader_[vi]->vertex_booleans = d.vs_bool;
    ndp_view_shader_[vi]->pixel_booleans = d.ps_bool;
    v.shader_state = ResourceRef<NativeShaderState>::Raw(ndp_view_shader_[vi].get());
  } else {
    // The arena path (BindCommonDrawState's bind_guest_constants) caches bindings by version: fresh objects.
    static uint64_t g_ndp_fresh_revision = 1;  // (recorder only)
    auto vs = std::make_shared<ConstantStateVersion>();
    auto ps = std::make_shared<ConstantStateVersion>();
    vs->token = {0x4E44500000000002ull, ++g_ndp_fresh_revision};
    ps->token = {0x4E44500000000003ull, g_ndp_fresh_revision};
    vs->byte_size = kVertexConstantsSize;
    ps->byte_size = kPixelConstantsSize;
    vs->quest_lean_host = ring_mapping ? ring_mapping + d.vs_off : nullptr;
    vs->quest_lean_host_bytes = d.vs_bytes;
    vs->quest_lean_host_hash = vs_hash;
    ps->quest_lean_host = ring_mapping ? ring_mapping + d.ps_off : nullptr;
    ps->quest_lean_host_bytes = d.ps_bytes;
    ps->quest_lean_host_hash = ps_hash;
    auto sh = std::make_shared<NativeShaderState>();
    sh->vertex_constants = vs;
    sh->pixel_constants = ps;
    sh->vertex_booleans = d.vs_bool;
    sh->pixel_booleans = d.ps_bool;
    sh->versions = ndp_view_shader_[vi]->versions;
    sh->versions.components[size_t(DirtyStateComponent::kVertexConstants)] = vs->token;
    sh->versions.components[size_t(DirtyStateComponent::kPixelConstants)] = ps->token;
    v.shader_state = ResourceRef<NativeShaderState>::Raw(sh.get());
    g_ndp_r_keep.push_back(vs);
    g_ndp_r_keep.push_back(ps);
    g_ndp_r_keep.push_back(std::move(sh));
  }
  v.vertex_constants_hash = uint64_t(reinterpret_cast<uintptr_t>(v.shader_state->vertex_constants.get()));
  v.pixel_constants_hash = uint64_t(reinterpret_cast<uintptr_t>(v.shader_state->pixel_constants.get()));
  // The binding-walk results: the source's -- the opener's (a textureless draw after an equal-input draw is the walk's
  // reuse) or, C-1 T1 (bit 8192), the binding holder the texture walk prepared for this draw's key.
  const NativeCommand& b = source ? *source : opener;
  v.bindings_prepared = b.bindings_prepared && !no_source;
  v.failed_texture_mask = b.failed_texture_mask;
  v.realized_image_mask = b.realized_image_mask;
  v.realized_sampler_mask = b.realized_sampler_mask;
  v.guest_null_texture_mask = b.guest_null_texture_mask;
  v.quest_sampled_views = b.quest_sampled_views;
  v.descriptor_page = b.descriptor_page;
  v.descriptor_copy = b.descriptor_copy;
  v.image_descriptor_epoch = b.image_descriptor_epoch;
  v.sampler_descriptor_epoch = b.sampler_descriptor_epoch;
  v.cached_descriptor_epoch = b.cached_descriptor_epoch;
  v.texture_descriptor_indices = b.texture_descriptor_indices;
  v.sampler_descriptor_indices = b.sampler_descriptor_indices;
  v.binding_realization = b.binding_realization;
  v.draw_descriptor_sets = b.draw_descriptor_sets;
  v.quest_binding_id = b.quest_binding_id;
  return &v;
}

// The slow path, before the next view goes through the old body: per-draw hook pointers a hook took for a view are
// cleared (every one of them is set per draw from the command in hand; a view's address is reused two draws later).
void Gta4NativeGraphicsSystem::NdpForgetViewHooks() {
  const auto is_view = [this](quest_ndp::NdpId c) {
    return c && (c == ndp_view_[0].get() || c == ndp_view_[1].get());
  };
  if (is_view(nd_af_member_)) nd_af_member_ = nullptr;
  if (is_view(nd_v2_query_)) nd_v2_query_ = nullptr;
  if (is_view(nd_r7_draw_)) nd_r7_draw_ = nullptr;
  if (is_view(nd_e9_skip_)) nd_e9_skip_ = nullptr;
  if (is_view(nd_e9_head_)) nd_e9_head_ = nullptr;
  if (is_view(nd_cull_draw_)) nd_cull_draw_ = nullptr;
  if (is_view(nd_gc_draw_)) nd_gc_draw_ = nullptr;
  if (is_view(nd_gc_ind_)) nd_gc_ind_ = nullptr;
}

// RecordNativeFrame, before the record loop: the frame's latch and the c1live-r line every ~5 s. Off (no bit, no carrier
// in the frame, nothing counted): returns at once.
void Gta4NativeGraphicsSystem::NdpLiveRecorderFrame(uint32_t bits, bool has_native) {
  if (!bits && !g_ndp_r_bits && !has_native) [[likely]] return;
  const uint64_t now = QcpuNowNs();
  if (g_ndp_r_bits && (bits != g_ndp_r_bits || now - g_ndp_r_t0 >= kNdpWindowNs)) {
    NdpLog(quest_ndp::LiveRLine(g_ndp_lr, g_ndp_r_bits));
    // C-1 T1 (bit 8192): its own line (the c1live-r format is golden)
    if (quest_ndp::LiveTexOn(g_ndp_r_bits)) NdpLog(quest_ndp::LiveTexRLine(g_ndp_lr, g_ndp_r_bits));
    // S1 (bit 32768): its own line too, only while it is latched with 1024
    if (quest_ndp::LiveShOn(g_ndp_r_bits)) [[unlikely]] {
      NdpLog(quest_ndp::LiveShLine(g_ndp_ls, g_ndp_r_bits, g_ndp_r_ocl_nc));
      NdpLog(quest_ndp::LiveSh2Line(g_ndp_ls, g_ndp_r_bits, g_ndp_r_ocl_nc));  // (the round-2 counters, same window)
      g_ndp_ls = quest_ndp::LiveS{};
    }
    // The recorder's G census and live G window (their own c1g line)
    if (g_ndp_gr0.frames || g_ndp_lgr.frames) NdpLog(quest_ndp::GLineR(g_ndp_gr0, g_ndp_lgr, g_ndp_r_bits));
    // RC-0: the recorder's rc latch and probes (c1rc with 1024; c1g-rc side=r with LiveGOn)
    if ((g_ndp_r_bits & quest_ndp::kBitLive) && g_ndp_rcr.latch.frames) NdpLog(quest_ndp::RcLineR(g_ndp_rcr, g_ndp_r_bits));
    // (RC-GO1 W6: this window's slow-shape guard, published for the worker's next G latches -- kShpNone without solos)
    g_ndp_rcgr.solo_shape =
        quest_ndp::SoloShapeOf(g_ndp_rcgr.solo_nat, g_ndp_rcgr.solo_slowg, g_ndp_rcgr.solo_slow_why);
    g_ndp_rc_shape.store(g_ndp_rcgr.solo_shape, std::memory_order_relaxed);
    if (quest_ndp::LiveGOn(g_ndp_r_bits) && g_ndp_rcgr.latch.frames)
      NdpLog(quest_ndp::RcGLineR(g_ndp_rcgr, g_ndp_r_bits));
    g_ndp_rcr = quest_ndp::RcR{};
    g_ndp_rcgr = quest_ndp::RcGR{};
    // S2: the O-CL-G samples' recorder side (its own line, with the O-CL bit)
    if (g_ndp_goclr.frames) [[unlikely]] NdpLog(quest_ndp::GOclLineR(g_ndp_goclr, g_ndp_r_bits, g_ndp_goclr_alt));
    // The head walk across G carriers (its own line, with 16384 and gta4_quest_c_g bits 1 | 2)
    if (quest_ndp::LiveGOn(g_ndp_r_bits)) [[unlikely]] NdpWalkWindowLog();
    g_ndp_goclr = quest_ndp::GOclR{};
    g_ndp_gr0 = quest_ndp::GCensusR{};
    g_ndp_lgr = quest_ndp::LiveGR{};
    g_ndp_lr = quest_ndp::LiveR{};
    g_ndp_r_t0 = now;
  }
  if (!g_ndp_r_bits) g_ndp_r_t0 = now;
  if (quest_ndp::LiveShOn(bits)) [[unlikely]] g_ndp_r_ocl_nc = REXCVAR_GET(gta4_quest_c_ocl_nc);
  g_ndp_r_bits = bits;
  ++g_ndp_r_frame;
  if (bits) ++g_ndp_lr.frames;
  if (g_ndp_frame_tex) [[unlikely]] {  // C-1 T1: this frame's PFT counts, in the window of its own frame
    g_ndp_pft_n.AddTo(g_ndp_lr);
    g_ndp_pft_n = quest_ndp::PftCounts{};
    g_ndp_pft_g.AddTo(g_ndp_lgr);  // (S2: the G carriers')
    g_ndp_pft_g = quest_ndp::PftGCounts{};
  }
  // A recorded frame with 16384 latched with 1024 | 8192; the NFG ceiling latch the worker's next G latch reads
  // (kGfNfg: the previous frame's latch)
  if (quest_ndp::LiveGOn(bits)) [[unlikely]] {
    ++g_ndp_lgr.frames;
    // (a clean ceiling - t1 / p2only - keeps live-G: its roles are post-G resolves the G natives do not replace)
    g_ndp_r_nfg.store(quest_nfg::CeilDirty(nfg_ceiling_bits_) != 0, std::memory_order_relaxed);
  }
  g_ndp_r_keep.clear();
  g_ndp_r_hint_cv = (REXCVAR_GET(gta4_quest_pipeline_table) ? 1u : 0u) |
                    (REXCVAR_GET(gta4_quest_stream_table) ? 2u : 0u) |
                    (REXCVAR_GET(gta4_quest_recorder_hints) ? 4u : 0u);
}

// RC (RecordNativeFrame right after NdpWalkFrameLatch): the recorder latch of gta4_quest_c_rc, once per recorded frame
// -- its bits minus the ignored ones (quest_ndp::RcIgnoredR: unbuilt, or a precondition the config lacks: 8192 /
// 16384, 1024, the walk configured -- RC-1: a frame without a walk is GFAST's per-frame refusal,
// gfast_frame_why[walk]), counted on the c1rc (1024) and c1g-rc side=r (LiveGOn) windows. gta4_quest_c 0: nothing
// latched, nothing counted.
void Gta4NativeGraphicsSystem::NdpRcRecorderLatch(uint32_t bits) {
  g_ndp_gfast_r = false;
  if (!bits) [[likely]] {
    g_ndp_rc_r = g_ndp_rc_req_r = 0;
    g_ndp_rc_probe_r = false;
    return;
  }
  const uint32_t rc = REXCVAR_GET(gta4_quest_c_rc) & quest_ndp::kRcRecBits;
  g_ndp_rc_req_r = rc;
  const uint32_t ign = quest_ndp::RcIgnoredR(rc, bits, quest_ndp::GWalkOn(bits, REXCVAR_GET(gta4_quest_c_g)));
  g_ndp_rc_r = rc & ~ign;
  g_ndp_rc_probe_r = (g_ndp_rc_r & quest_ndp::kRcProbe) != 0;
  if (bits & quest_ndp::kBitLive) g_ndp_rcr.latch.Note(rc, ign);
  if (quest_ndp::LiveGOn(bits)) g_ndp_rcgr.latch.Note(rc, ign);
}
// A0 pred_ns (nd_af_runs.inc NdAfRunsBeforeDraw, from its CPU scope to every return): 1 of 16 look-aheads under PROBE
// at cpu_buckets >= 1, split by the final n (n >= 2: this call reached the prediction -- r.heads moved and pred_head is
// the command -- and predicted a run; anything else is n1). pred_ns lands on c1rc (the af-cpu format is untouched).
uint64_t Gta4NativeGraphicsSystem::NdpRcPredBegin() {
  if (!g_ndp_rc_probe_r || g_qcpu_rec_level < 1 || !nd_af_runs_ || (g_ndp_rc_pred_tick++ & 15u) != 0) [[likely]]
    return 0;
  g_ndp_rc_pred_heads = nd_af_runs_->heads;
  return QcpuNowNs();
}
// RC-GO1 R1 ( "Frame gate"; RecordNativeFrame right after NdpRcRecorderLatch): GFAST on this recorded frame -- bit 32
// latched on a walk frame (quiet, indexed, af-block: ndp_g_walk.inc NdpWalkFrameLatch) whose head issue runs
// (NdAfHeadGate's frame terms), no R3 chain debt (e), no R7 / E9 / E8 probe, no S1, no per-draw oracle or census hook
// other than O-CL-G. Counted on frames that request 32 with LiveGOn (gfast_frame_why[]).
void Gta4NativeGraphicsSystem::NdpGFastFrameLatch() {
  using namespace quest_ndp;
  g_ndp_gfast_r = false;
  if (!(g_ndp_rc_req_r & kRcGFast) || !LiveGOn(g_ndp_r_bits)) [[likely]] return;
  GFastFrameIn f;
  f.walk = ndp_walk_frame_;
  f.bit = (g_ndp_rc_r & kRcGFast) != 0;
  f.head = (g_nd_af_lean & kNdAfLeanHead) && !nd_census_frame_ && !nd_gc_frame_ && !g_quest_debug_draw.drop_active;
  f.r3_debt = (nd_r3_chain_frame_ & 8u) != 0;
  f.r7 = nd_r7_frame_;
  f.e9 = nd_e9_frame_;
  f.cull = nd_cull_frame_;
  f.s1 = ndp_s1_frame_ && !(sdc_solo_bits_ & quest_sdc_memo::kModeGfastS1);  // (SDC SR1 step 2b: bit 131072)
  f.og = nd_og_frame_;
  f.r3_oracle = nd_r3_oracle_frame_;
  f.sh = nd_sh_frame_;
  f.rf = nd_rf_frame_;
  f.light = nd_light_frame_;
  f.gm_xcmd = (nd_gm_frame_ & kNdGmXcmd) != 0;
  const uint8_t why = GFastFrameWhyOf(f);
  if (why < kFfCount) ++g_ndp_rcgr.gfast_frame_why[why];
  else g_ndp_gfast_r = true;
}
// RC-GO1 R1 "Per-draw refusals" (the carrier block's slow decision of a G native on a GFAST frame, before any hook with
// a side effect): true = the native may take the fast chain (mode / due / scope, then GFAST); false = kSlowG, counted
// fastg_why[]. Every term is side-effect free: NdpOclGNctHit is const; NdpOclGAtDraw takes S only at a non-view command
// (its `view` early return), so a view's S test is false; `query` = the frame's queries (never on a walk frame).
bool Gta4NativeGraphicsSystem::NdpGFastOk(const NativeCommand& view, size_t carrier_index, uint32_t sub, bool query) {
  using namespace quest_ndp;
  (void)view;
  const bool nct = ndp_oclg_on_ && NdpOclGNctHit(carrier_index, sub);
  const bool oclg_s = false;  // (NdpOclGAtDraw: `view` -> no S; kept as a counted term)
  const bool cls = ndp_walk_check_ && (g_ndp_rc_cls_tick++ % kFastClsEvery) == 0;
  const uint8_t why = GFastWhyOf(nct, oclg_s, cls, query);
  if (why == kFwCount) return true;
  ++g_ndp_rcgr.fastg_why[why];
  return false;
}
// RC-GO1 W6: a solo native drawn kSlowG -- by the fast chain's slow reason (kSlowMode / kSlowDue / kSlowScope), a
// failed binding source, or a GFAST refusal (kSlowG: the frame gate, the per-draw refusals, the latch without 32).
void Gta4NativeGraphicsSystem::NdpRcSoloSlow(uint8_t slow, bool bind) {
  using namespace quest_ndp;
  quest_ndp::RcGR& r = g_ndp_rcgr;
  ++r.solo_slowg;
  const uint8_t s = slow == kSlowMode ? uint8_t(kSsMode) : slow == kSlowDue ? uint8_t(kSsDue) : uint8_t(kSsScope);
  ++r.solo_slow_why[SoloSlowOf(bind, !bind && slow == kSlowG, s)];
}
void Gta4NativeGraphicsSystem::NdpRcPredEnd(uint64_t t0, const NativeCommand& command) {
  const uint64_t now = QcpuNowNs();
  const bool run = nd_af_runs_ && nd_af_runs_->heads != g_ndp_rc_pred_heads && nd_af_runs_->pred_head == &command &&
                   nd_af_runs_->pred_n >= 2;
  g_ndp_rcr.pred_ns[run ? 1 : 0] += now - t0;
  ++g_ndp_rcr.pred_timed[run ? 1 : 0];
}

// S2 (quest/ndp/ndp_g.h GCensusR; the G class latched, graphics_system.cpp RecordNativeFrame, after the quiet
// test): one recorded frame (`not_quiet_reason` = QuietReason of the live fast path's QuietIn, kNqCount: quiet).
void Gta4NativeGraphicsSystem::NdpGCensusFrame(uint8_t not_quiet_reason) {
  quest_ndp::GCensusR& r = g_ndp_gr0;
  ++r.frames;
  if (not_quiet_reason < quest_ndp::kNqCount) {
    ++r.nq_frames;
    ++r.noquiet[not_quiet_reason];
  }
}

// S2 (O-CL-G; graphics_system.cpp RecordNativeFrame): a recorded frame with 16384 and the O-CL bit, a sampled G
// carrier (its natives; the identity arm skips them), and each mirrored expansion of its span (0 skipped by the
// production arm, 1 drawn by the identity arm, 2 the span broken -- a non-mirror command inside it: a must-zero).
void Gta4NativeGraphicsSystem::NdpGOclFrame(uint32_t alt) {
  ++g_ndp_goclr.frames;
  g_ndp_goclr_alt = alt;
}
void Gta4NativeGraphicsSystem::NdpGOclCarrier(uint32_t natives, uint32_t alt) {
  ++g_ndp_goclr.carriers;
  g_ndp_goclr.natives += natives;
  if (!alt) g_ndp_goclr.natives_skipped += natives;
}
void Gta4NativeGraphicsSystem::NdpGOclNote(uint32_t what) {
  if (what == 0) ++g_ndp_goclr.mirrors_skipped;
  else if (what == 1) ++g_ndp_goclr.mirrors_drawn;
  else ++g_ndp_goclr.stray;
}

// S2b (quest/deferred/nd_af_shadow.inc NdAfRunClass, the feed): NdClassifyDraw's answer `gbuf` for a draw the worker
// marked (quest_ndp::kCmdGChk) or on a census frame. A G native's view (the body records it now: ndp_view_cmd_; only G
// views carry the marks) must be G-buffer: cls_bad otherwise (a must-zero: the worker admitted a native of a class the
// recorder does not have). A marked expansion (every G opener, 1 of 8 other records) must agree either way: xcls_wg
// (the worker said G) / xcls_rg (the recorder said G).
void Gta4NativeGraphicsSystem::NdpGClsCheck(const NativeCommand& command, bool gbuf) {
  using namespace quest_ndp;
  if (ndp_g_census_r_ && gbuf) ++g_ndp_gr0.gb_draws;
  if (!(command.quest_ndp_flags & kCmdGChk)) return;
  LiveGR& r = g_ndp_lgr;
  if (&command == ndp_view_cmd_) {
    ++r.cls_chk;
    if (!gbuf) ++r.cls_bad;
    return;
  }
  ++r.xcls_chk;
  const bool wg = (command.quest_ndp_flags & kCmdGCls) != 0;
  if (wg && !gbuf) ++r.xcls_wg;
  else if (!wg && gbuf) ++r.xcls_rg;
}

// The record loop (the command itself, never a native view): a SceneToGBuffer DIP is a G draw of the census; on a frame
// that is not quiet, or while one of the carrier walk's frame-wide kSlowDue terms holds (`due`: the N1-F2 T1 need, the
// N1 tail armed), a native G draw there would go slow.
void Gta4NativeGraphicsSystem::NdpGCensusCmd(const NativeCommand& command, bool not_quiet, bool due) {
  if (command.type != CommandType::kDrawIndexedPrimitive || command.render_phase != RenderPhase::kSceneToGBuffer)
    return;
  quest_ndp::GCensusR& r = g_ndp_gr0;
  ++r.g_draws;
  if (not_quiet) ++r.g_draws_nq;
  if (due) ++r.g_draws_due;
}

// ---------------------------------------------------------------- O-CL --
struct Gta4NativeGraphicsSystem::NdpOcl {
  nd_dr::Image ta, tb;
  NativeUploadBuffer result{};
  bool result_coherent = false;
  bool compare_tried = false, compare_ok = false, failed = false;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  // the sample of this frame (S .. V)
  NativeSurfaceImage* real = nullptr;
  uint32_t draws = 0;
  bool nc = false;
  bool tex = false, ps = false, odd = false, nct = false;  // C-1 T1: textured / PS natives, odd sample, NC-T injected
  // NC-T diagnosis (day 7): among the sample's eligible natives -- how many, with alpha test on, with every used
  // stage bound to the opener's very texture objects (a field change the depth cannot show), injected
  uint32_t nct_el = 0, nct_at = 0, nct_img = 0, nct_inj = 0;
  uint32_t pending_nct_el = 0, pending_nct_at = 0, pending_nct_img = 0, pending_nct_inj = 0;
  uint32_t sht_events = 0;  // ndp_sht_events_ at S (V: an SH1 drop / outside work since skips the sample)
  // S1 (bit 32768): B's segments this sample, and its S1 negative control (ShNegOf(gta4_quest_c_ocl_nc): 1 k shift, 3
  // the largest member dropped -- NdAfEmitSegments neg 3; 5 the largest L member fetched through a shifted binding; 6
  // kShNegGather -- the gather control: B draws unchanged, its records were placed shifted; 0 none)
  uint32_t s1_neg = 0;
  bool s1_ctrl = false;  // a sample of the S1 control (gta4_quest_c_ocl_nc 2 / 3 / 5 / 6 with 32768; no NC-T victim)
  uint64_t s1_members = 0, s1_segs = 0, s1_seg2 = 0, s1_nc_segs = 0;
  // (L1 / L4, gta4_quest_c_sh_cost 4096 / 8192 latched on the sample's frame: s1_lon): B's L members and the
  // control's changed segments holding one (quest/ndp/ndp_sh.inc NdpShFlush)
  bool s1_lon = false;
  uint64_t s1_l = 0, s1_nc_l = 0;
  // B's L1 / L4 members (F5), the control's changed L1 / L4 members (F2 / F6: the victim only for a drop or a shifted
  // fetch), its changed segments counted before the L4 split (F1: the small-sample bound)
  uint64_t s1_l1 = 0, s1_l4 = 0, s1_nc_l1 = 0, s1_nc_l4 = 0, s1_nc_psegs = 0;
  // the readback
  bool pending = false;
  uint32_t pending_slot = 0;
  uint64_t pending_frame = 0;
  uint32_t pending_draws = 0;
  bool pending_nc = false;
  bool pending_tex = false, pending_ps = false, pending_odd = false, pending_nct = false;
  uint32_t pending_s1_neg = 0;
  bool pending_s1_ctrl = false;
  uint64_t pending_s1_members = 0, pending_s1_segs = 0, pending_s1_seg2 = 0, pending_s1_nc_segs = 0;
  bool pending_s1_lon = false;
  uint64_t pending_s1_l = 0, pending_s1_nc_l = 0;
  uint64_t pending_s1_l1 = 0, pending_s1_l4 = 0, pending_s1_nc_l1 = 0, pending_s1_nc_l4 = 0, pending_s1_nc_psegs = 0;
  uint32_t px_expected = 0;
  // S1 (gta4_quest_c_sh_diag on an S1 frame; quest/ndp/ndp_sh.h ShDiag): the sample's B diagnostics, from
  // NdpOclBBegin to V, then pending until the readback (D1 words, D4 / D5 after the fence, D6 on a DIFF)
  quest_ndp::ShDiag s1d, pending_s1d;
};

// S1 (quest/ndp/ndp_sh.inc NdpShFlush, B only): the sample's S1 negative control, and B's segments.
uint32_t Gta4NativeGraphicsSystem::NdpOclS1Neg() const { return ndp_ocl_ ? ndp_ocl_->s1_neg : 0u; }
void Gta4NativeGraphicsSystem::NdpOclS1Note(uint64_t members, uint64_t segments, uint64_t seg2, uint64_t nc_segments) {
  if (!ndp_ocl_) return;
  NdpOcl& o = *ndp_ocl_;
  o.s1_members += members;
  o.s1_segs += segments;
  o.s1_seg2 += seg2;
  o.s1_nc_segs += nc_segments;
}
// (quest/ndp/ndp_sh.inc, the submit of an S1 frame whose gather control marked B's records): the gather did not run (a
// fallback, F5, a lost buffer), so nothing was injected -- this frame's sample (V already ran: pending, its frame) has
// no changed segment and counts as nc_na, never as an injected sample. (`frame` = the frame the control marked -- the
// void may come at the next frame's latch: a frame that never reached its submit list, or whose committed buffer never
// reached vkQueueSubmit.)
void Gta4NativeGraphicsSystem::NdpOclS1GatherVoid(uint64_t frame) {
  if (!ndp_ocl_) return;
  NdpOcl& o = *ndp_ocl_;
  // (the merged tally's counters too -- the changed L members and pre-split segments -- so a voided sample's c1live-ocl
  // line shows no changed member at all)
  if (o.pending && o.pending_frame == frame && o.pending_s1_neg == quest_ndp::kShNegGather) {
    o.pending_s1_nc_segs = 0;
    o.pending_s1_nc_l = o.pending_s1_nc_l1 = o.pending_s1_nc_l4 = o.pending_s1_nc_psegs = 0;
  }
  if (o.s1_neg == quest_ndp::kShNegGather) {  // (a sample not at V yet: none at the submit)
    o.s1_nc_segs = 0;
    o.s1_nc_l = o.s1_nc_l1 = o.s1_nc_l4 = o.s1_nc_psegs = 0;
  }
}

void Gta4NativeGraphicsSystem::NdpOclSkip(uint8_t why) {
  if (why < quest_ndp::kOsCount) ++g_ndp_lr.o_skip[why];
  if (ndp_ocl_) ndp_ocl_->real = nullptr;
}

// Twins T_A / T_B in the atlas' format and size, the result buffer, the compare objects (nd_og_compare.comp).
bool Gta4NativeGraphicsSystem::NdpOclEnsure(const NativeSurfaceImage& atlas) {
  if (!ndp_ocl_) ndp_ocl_ = std::make_shared<NdpOcl>();
  NdpOcl& o = *ndp_ocl_;
  if (o.failed) return false;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const uint32_t w = atlas.width, h = atlas.height;
  const VkImageAspectFlags aspect = atlas.aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  const auto match = [&](const nd_dr::Image& t) {
    return t.image && t.width == w && t.height == h && t.format == atlas.format && t.aspect == aspect;
  };
  if (!aspect) return false;
  if (!match(o.ta) || !match(o.tb)) {
    nd_dr::DestroyImage(vulkan_device, o.ta);
    nd_dr::DestroyImage(vulkan_device, o.tb);
    if (!nd_dr::CreateImage(vulkan_device, atlas.format, aspect, w, h, o.ta) ||
        !nd_dr::CreateImage(vulkan_device, atlas.format, aspect, w, h, o.tb)) {
      nd_dr::DestroyImage(vulkan_device, o.ta);
      nd_dr::DestroyImage(vulkan_device, o.tb);
      o.failed = true;
      NdpLog("GTA4C c1live-ocl: twin creation failed (O-CL off)");
      return false;
    }
  }
  if (!o.result.buffer) {
    if (!CreateNativeUploadBuffer(kNdShResultBytes, o.result, true)) {
      o.result = NativeUploadBuffer{};
      return false;
    }
    o.result_coherent = (vulkan_device->memory_types().host_coherent & (1u << o.result.memory_type)) != 0;
  }
  if (o.compare_tried) return o.compare_ok;
  o.compare_tried = true;
  const auto refuse = [&](const char* why) {
    NdpLog(fmt::format("GTA4C c1live-ocl: compare objects refused: {} (O-CL off)", why));
    o.failed = true;
    return false;
  };
#if !ND_OG_HAVE_COMPARE
  return refuse("nd_og_compare_comp_spv.h missing (run quest/tools/nd/build_og_shader.sh)");
#else
  if (!::quest_nd::kNdOgCompareSpvValid) return refuse("nd_og_compare_comp_spv.h placeholder");
  const auto& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();
  std::array<VkDescriptorSetLayoutBinding, 7> bindings{};
  const uint32_t counts[7] = {3, 3, 1, 1, 1, 1, 1};
  for (uint32_t b = 0; b < 7; ++b) {
    bindings[b].binding = b;
    bindings[b].descriptorType = b == 6 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[b].descriptorCount = counts[b];
    bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{};
  set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  set_info.bindingCount = uint32_t(bindings.size());
  set_info.pBindings = bindings.data();
  if (dfn.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &o.set_layout) != VK_SUCCESS)
    return refuse("descriptor set layout");
  const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kNdShSamplers},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
  VkDescriptorPoolCreateInfo pool_info{};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 2;
  pool_info.pPoolSizes = sizes;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr, &o.pool) != VK_SUCCESS) return refuse("descriptor pool");
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = o.pool;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &o.set_layout;
  if (dfn.vkAllocateDescriptorSets(device, &allocate, &o.set) != VK_SUCCESS) return refuse("descriptor set");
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
  if (dfn.vkCreateSampler(device, &sampler_info, nullptr, &o.sampler) != VK_SUCCESS) return refuse("sampler");
  const VkShaderModule module = ui::vulkan::util::CreateShaderModule(vulkan_device, ::quest_nd::kNdOgCompareSpv,
                                                                    sizeof(::quest_nd::kNdOgCompareSpv));
  if (!module) return refuse("shader module");
  VkComputePipelineCreateInfo pipeline_info{};
  pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = o.pipeline_layout;
  const VkResult result = QuestNdCreateCompute(dfn.vkCreateComputePipelines, device, &pipeline_info, &o.pipeline);
  dfn.vkDestroyShaderModule(device, module, nullptr);
  if (result != VK_SUCCESS) {
    o.pipeline = VK_NULL_HANDLE;
    return refuse("compute pipeline");
  }
  o.compare_ok = true;
  NdpLog("GTA4C c1live-ocl: compare objects ready");
  return true;
#endif
}

// S (the caller ended the open scope at the mirror carrier): the real atlas -> T_B.
void Gta4NativeGraphicsSystem::NdpOclS(VkCommandBuffer command_buffer, NativeSurfaceImage& atlas) {
  NdpOcl& o = *ndp_ocl_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(atlas.layout, o.tb.aspect);
  nd_dr::Seed(dfn, command_buffer, atlas.resource.image, atlas.layout, sync.stages, sync.access, o.tb.aspect, o.tb);
  o.real = &atlas;
  o.sht_events = ndp_sht_events_;
}

// B (after S): T_B becomes the scope of the production carrier walk (the record loop records the carrier's native
// draws through the same fast-path code into it: graphics_system.cpp, ndp_b). The draw-state cache restarts on both
// sides (B's binds are its own; A rebinds everything after it). Returns the negative control's victim (the draw with
// the most indices) or UINT32_MAX.
// NC-T (day 7): every colourless module of the pixel shader is depth-pure (no kill / depth / sample-mask write / side
// effect; nfg_fs_pure, scanned at shader creation). No colourless module, or a VS-only draw: not pure (conservative).
bool Gta4NativeGraphicsSystem::NdpPsDepthPure(const void* ps) {
  const NativeShader* const s = static_cast<const NativeShader*>(ps);
  if (!s) return false;
  uint8_t have = 0;
  for (uint32_t i = 0; i < s->colorless_modules.size(); ++i)
    if (s->colorless_modules[i] != VK_NULL_HANDLE) have |= uint8_t(1u << i);
  return have != 0 && (s->nfg_fs_pure & have) == have;
}

uint32_t Gta4NativeGraphicsSystem::NdpOclBBegin(VkCommandBuffer command_buffer, const NativeCommand& carrier,
                                                const NativeCommand& opener, uint32_t& nct_victim) {
  NdpOcl& o = *ndp_ocl_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const auto& dfn = vulkan_provider->vulkan_device()->functions();
  const uint32_t first = carrier.quest_ndp_first, count = carrier.quest_ndp_count;
  o.nc = (carrier.quest_ndp_flags & kNdpCarrierNc) != 0;
  o.draws = 0;
  // C-1 T1 (bit 8192): the sample's textured / PS natives and its parity; NC-T (with 4096) on a sample that holds an
  // eligible textured native: B's victim copies the OPENER's binding fields -- exactly the rule this slice replaces --
  // instead of being dropped. Eligible (quest_ndp::NctEligible): its source is a holder whose binding inputs (used
  // mask, texset, texture signature) differ from the opener's -- an opener-sourced or opener-equal victim records the
  // same fields either way (a guaranteed PASS: a blind sample); the one with the most indices. Samples without one
  // keep the drop control below.
  o.tex = o.ps = o.nct = false;
  o.nct_el = o.nct_at = o.nct_img = o.nct_inj = 0;
  o.odd = (carrier.quest_ndp_flags & kNdpCarrierOdd) != 0;
  nct_victim = UINT32_MAX;
  g_ndp_nct_elig.clear();
  // (the O-CL controls' gta4_quest_c_ocl_nc, read once: NC-T's whole group and the drop / S1 controls below)
  const uint32_t ocl_nc_set = REXCVAR_GET(gta4_quest_c_ocl_nc);
  // (RC-P1: gta4_quest_c_ocl_nc 7 = kNcGNew is a G control only -- for an atlas sample it is a value no bit admits: it
  // keeps the last 0 / 1 read here, as the base's range 0..6 kept the last accepted value (RC-1;
  // quest_ndp::OclNcAtlas), and logs no S1 warning)
  const uint32_t ocl_nc = quest_ndp::OclNcAtlas(ocl_nc_set, g_ndp_r_bits, g_ndp_ocl_nc_ok);  // [rc~] const uint32_t ocl_nc = quest_ndp::OclNcEffective(ocl_nc_set, g_ndp_r_bits, g_ndp_ocl_nc_ok);
  if (carrier.quest_ndp_flags & kNdpCarrierTex) {
    std::vector<quest_ndp::NctCand> cands(o.nc ? count : 0u);
    for (uint32_t i = 0; i < count && first + i < g_ndp_frame_draws.size(); ++i) {
      const quest_ndp::NdpDraw& d = g_ndp_frame_draws[first + i];
      if (d.ps) o.ps = true;
      if (!(d.flags & quest_ndp::kFlagTexBind)) continue;
      o.tex = true;
      if (!o.nc) continue;
      bool none = false;
      const NativeCommand* const src = NdpBindSourceOf(first + i, none);
      quest_ndp::NctCand& c = cands[i];
      c.tex_bind = true;
      c.holder = src && !none;
      c.same = c.holder && src->used_texture_mask == opener.used_texture_mask &&
               uint64_t(src->quest_draw_key.texset) == uint64_t(opener.quest_draw_key.texset) &&
               src->texture_inputs_signature == opener.texture_inputs_signature;
      c.pure = NdpPsDepthPure(d.ps);
      c.count = d.count;
      if (quest_ndp::NctEligible(c.tex_bind, c.holder, c.same, c.pure)) {
        ++o.nct_el;
        if (src->fixed_function_state.alpha_test_enable) ++o.nct_at;
        bool img_same = true;
        for (uint32_t t = 0; t < src->textures.size(); ++t)
          if ((src->used_texture_mask >> t) & 1u) img_same = img_same && src->textures[t] == opener.textures[t];
        if (img_same) ++o.nct_img;
      }
    }
    if (o.nc) nct_victim = quest_ndp::NctVictim(cands, uint32_t(cands.size()));
    o.nct = nct_victim != UINT32_MAX;
    if (o.nct && ocl_nc == 1) {  // D3: every eligible textured native of the sample
      g_ndp_nct_elig.assign(count, 0);
      for (uint32_t i = 0; i < count; ++i)
        g_ndp_nct_elig[i] =
            quest_ndp::NctEligible(cands[i].tex_bind, cands[i].holder, cands[i].same, cands[i].pure) ? 1 : 0;
      nct_victim = quest_ndp::kNcVictimAll;
    }
    if (o.nct) o.nct_inj = nct_victim == quest_ndp::kNcVictimAll ? o.nct_el : 1u;
  }
  uint32_t victim = UINT32_MAX;
  // S1 (bit 32768, quest/ndp/ndp_sh.inc): gta4_quest_c_ocl_nc 2 / 3 is the S1 control -- no draw is dropped; B's S1
  // segments are issued with k shifted (2) or without their largest member (3) by NdpShFlush. Without S1 on the frame,
  // nothing is injected (the sample counts as nc_na on c1sh, never as a pass).
  o.s1_neg = 0;
  o.s1_ctrl = false;
  o.s1_members = o.s1_segs = o.s1_seg2 = o.s1_nc_segs = 0;
  o.s1_lon = ndp_s1_frame_ && (ndp_sh_cost_ & (quest_ndp::kShCostL1 | quest_ndp::kShCostL4)) != 0;
  o.s1_l = o.s1_nc_l = 0;
  o.s1_l1 = o.s1_l4 = o.s1_nc_l1 = o.s1_nc_l4 = o.s1_nc_psegs = 0;
  if (ocl_nc_set <= 1) g_ndp_ocl_nc_ok = ocl_nc_set;
  else if (ocl_nc != ocl_nc_set && ocl_nc_set != quest_ndp::kNcGNew && !g_ndp_ocl_nc_warned) [[unlikely]] {  // [rc~] else if (ocl_nc != ocl_nc_set && !g_ndp_ocl_nc_warned) [[unlikely]] {
    g_ndp_ocl_nc_warned = true;
    NdpLog(fmt::format("GTA4C c1live-ocl: gta4_quest_c_ocl_nc {} (the S1 control) needs gta4_quest_c bit 32768 with "
                       "1024 (latched {}): the control keeps {}",
                       ocl_nc_set, g_ndp_r_bits, ocl_nc));
  }
  // S1 (gta4_quest_c_sh_diag, latched only on S1 frames; never on a control sample): the sample's B
  // diagnostics; D8: every 4th such sample B runs without S1 (the C-1 walk: the parity control, s1b=0)
  o.s1d = quest_ndp::ShDiag{};
  if (ndp_sh_diag_ && ndp_s1_frame_ && !o.nc) [[unlikely]] {
    static uint32_t g_ndp_sh_diag_samples = 0;  // (recorder only)
    o.s1d.on = true;
    o.s1d.sample = ++g_ndp_sh_diag_samples;
    o.s1d.s1b = (o.s1d.sample & 3u) != 0;
  }
  if (o.nc && quest_ndp::OclNcS1(ocl_nc)) [[unlikely]] {  // (only with 32768: OclNcEffective; exactly 2 / 3 / 5 / 6)
    o.s1_ctrl = !o.nct;  // (an NC-T sample keeps its own control and counters)
    o.s1_neg = ndp_s1_frame_ && !o.nct ? quest_ndp::ShNegOf(ocl_nc) : 0u;
  } else if (o.nc && count && !o.nct) {
    std::vector<uint32_t> indices(count);
    for (uint32_t i = 0; i < count; ++i) indices[i] = g_ndp_frame_draws[first + i].count;
    victim = quest_ndp::NcVictim(indices, count);
    if (ocl_nc == 1) victim = quest_ndp::kNcVictimAll;
  }
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  VkRenderingAttachmentInfo depth{};
  depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  depth.imageView = o.tb.view;
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{};
  info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  info.renderArea = {{0, 0}, {o.tb.width, o.tb.height}};
  info.layerCount = 1;
  info.pDepthAttachment = (o.tb.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &depth : nullptr;
  info.pStencilAttachment = (o.tb.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &depth : nullptr;
  dfn.vkCmdBeginRendering(command_buffer, &info);
  return victim;
}

VkImageView Gta4NativeGraphicsSystem::NdpOclTwinView() const { return ndp_ocl_ ? ndp_ocl_->tb.view : VK_NULL_HANDLE; }

void Gta4NativeGraphicsSystem::NdpOclBEnd(VkCommandBuffer command_buffer, uint32_t drawn) {
  NdpOcl& o = *ndp_ocl_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  vulkan_provider->vulkan_device()->functions().vkCmdEndRendering(command_buffer);
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  o.draws = drawn;
}

// A draw of B would leave the fast path: B stops (T_B is incomplete), the sample is skipped; A draws the whole group.
void Gta4NativeGraphicsSystem::NdpOclBAbort(VkCommandBuffer command_buffer, uint8_t why) {
  NdpOclBEnd(command_buffer, 0);
  NdpOclSkip(why);
}

// V (the caller ended the scope after the mirrored expansions: an open run was issued): T_A <- the real atlas, the
// compare of T_A (A, the old path) with T_B (B, the native path) in one dispatch.
void Gta4NativeGraphicsSystem::NdpOclV(VkCommandBuffer command_buffer) {
  NdpOcl& o = *ndp_ocl_;
  if (!o.real || o.real->layout == VK_IMAGE_LAYOUT_UNDEFINED || o.tb.layout != nd_dr::AttachmentLayout(o.tb))
    return NdpOclSkip(quest_ndp::kOsObjects);
  // SH1 dropped a mirrored expansion or did work outside the scope since S: A has it, B (no window hooks) has not.
  if (ndp_sht_events_ != o.sht_events) return NdpOclSkip(quest_ndp::kOsSh1);
  if (o.pending) return NdpOclSkip(quest_ndp::kOsObjects);  // (the previous sample's result is not read yet)
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
  const auto& dfn = vulkan_device->functions();
  NativeSurfaceImage& real = *o.real;
  {
    const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(real.layout, o.ta.aspect);
    nd_dr::Seed(dfn, command_buffer, real.resource.image, real.layout, sync.stages, sync.access, o.ta.aspect, o.ta);
  }
  const VkDevice device = vulkan_device->device();
  for (nd_dr::Image* t : {&o.ta, &o.tb}) {
    NdLaBarrier(dfn, command_buffer, t->image, t->aspect, t->layout, nd_dr::SampledLayout(t->aspect),
                nd_dr::AttachmentStages(*t), nd_dr::AttachmentAccess(*t), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT);
    t->layout = nd_dr::SampledLayout(t->aspect);
  }
  const std::array<VkImageView, kNdShSamplers> views = {o.ta.depth_view, o.ta.depth_view, o.ta.depth_view,
                                                        o.tb.depth_view, o.tb.depth_view, o.tb.depth_view,
                                                        o.ta.depth_view, o.tb.depth_view, o.ta.stencil_view,
                                                        o.tb.stencil_view};
  std::array<VkDescriptorImageInfo, kNdShSamplers> images{};
  for (uint32_t i = 0; i < kNdShSamplers; ++i)
    images[i] = {o.sampler, views[i], VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
  VkDescriptorBufferInfo buffer{o.result.buffer, 0, 128};
  std::array<VkWriteDescriptorSet, 7> writes{};
  const uint32_t first[7] = {0, 3, 6, 7, 8, 9, 0};
  const uint32_t count[7] = {3, 3, 1, 1, 1, 1, 1};
  for (uint32_t b = 0; b < 7; ++b) {
    VkWriteDescriptorSet& w = writes[b];
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = o.set;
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
  // The host zeroes the words first: a sample whose command buffer never executes reads px=0 -> INVALID.
  if (o.result.mapping) {
    std::memset(o.result.mapping, 0, 128);
    if (!o.result_coherent) {
      VkMappedMemoryRange range{};
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.memory = o.result.memory;
      range.size = VK_WHOLE_SIZE;
      dfn.vkFlushMappedMemoryRanges(device, 1, &range);
    }
  }
  dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, 0, 7 * 4, 0u);
  dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, 7 * 4, 8 * 4, 0xFFFFFFFFu);
  dfn.vkCmdFillBuffer(command_buffer, o.result.buffer, 15 * 4, 128 - 15 * 4, 0u);
  VkMemoryBarrier fill{};
  fill.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  fill.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  fill.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                           &fill, 0, nullptr, 0, nullptr);
  const uint32_t mask = ((o.tb.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? 8u : 0u) |
                        ((o.tb.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? 16u : 0u);
  // (push word 3 bit 0: S1 D1, the depth words 17..23 -- only for a diag sample; 0 as before otherwise)
  const uint32_t push[4] = {o.tb.width, o.tb.height, mask, o.s1d.on ? 1u : 0u};
  dfn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline);
  dfn.vkCmdPushConstants(command_buffer, o.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
  dfn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, o.pipeline_layout, 0, 1, &o.set, 0,
                              nullptr);
  dfn.vkCmdDispatch(command_buffer, (o.tb.width + 7) / 8, (o.tb.height + 7) / 8, 1);
  VkMemoryBarrier host{};
  host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                           &host, 0, nullptr, 0, nullptr);
  // The compute pass ran in the frame's command buffer: the recorder binds everything again.
  native_draw_state_cache_.Reset();
  ubo_bound_layout_ = VK_NULL_HANDLE;
  o.pending = true;
  o.pending_slot = active_frame_slot_;
  o.pending_frame = g_ndp_r_frame;
  o.pending_draws = o.draws;
  o.pending_nc = o.nc;
  o.pending_tex = o.tex;
  o.pending_ps = o.ps;
  o.pending_odd = o.odd;
  o.pending_nct = o.nct;
  o.pending_nct_el = o.nct_el;
  o.pending_nct_at = o.nct_at;
  o.pending_nct_img = o.nct_img;
  o.pending_nct_inj = o.nct_inj;
  o.pending_s1_neg = o.s1_neg;
  o.pending_s1_ctrl = o.s1_ctrl;
  o.pending_s1_members = o.s1_members;
  o.pending_s1_segs = o.s1_segs;
  o.pending_s1_seg2 = o.s1_seg2;
  o.pending_s1_nc_segs = o.s1_nc_segs;
  o.pending_s1_lon = o.s1_lon;
  o.pending_s1_l = o.s1_l;
  o.pending_s1_nc_l = o.s1_nc_l;
  o.pending_s1_l1 = o.s1_l1;
  o.pending_s1_l4 = o.s1_l4;
  o.pending_s1_nc_l1 = o.s1_nc_l1;
  o.pending_s1_nc_l4 = o.s1_nc_l4;
  o.pending_s1_nc_psegs = o.s1_nc_psegs;
  o.pending_s1d = std::move(o.s1d);
  o.s1d = quest_ndp::ShDiag{};
  o.px_expected = o.tb.width * o.tb.height;
  o.real = nullptr;
}

// NdOnSlotCompleted (nd_common.inc): the sample's result, after the slot's fence.
void Gta4NativeGraphicsSystem::NdpOclOnSlotCompleted(uint32_t slot) {
  if (!ndp_ocl_) [[likely]] return;
  NdpOcl& o = *ndp_ocl_;
  // (a completion of this slot in the sample's own frame is the previous submission's)
  if (!o.pending || slot != o.pending_slot || g_ndp_r_frame == o.pending_frame || !o.result.mapping) return;
  o.pending = false;
  if (!o.result_coherent) {
    auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
    const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider->vulkan_device();
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = o.result.memory;
    range.size = VK_WHOLE_SIZE;
    vulkan_device->functions().vkInvalidateMappedMemoryRanges(vulkan_device->device(), 1, &range);
  }
  uint32_t v[32];
  std::memcpy(v, o.result.mapping, sizeof(v));
  using namespace quest_ndp;
  const OVerdict verdict = OracleVerdict(v[6], o.px_expected, v[3], v[4]);
  ++g_ndp_lr.o_samples;
  g_ndp_lr.o_draws += o.pending_draws;
  // S1 (bit 32768): B drew S1 segments in this sample (coverage on c1sh). A sample of the S1 control
  // (gta4_quest_c_ocl_nc 2 / 3) is counted on c1sh only: injected (>= 1 changed segment) by verdict, else nc_na -- a
  // sample without a changed segment is vacuous, never a pass, and never reaches the drop control's o_pass / o_diff.
  const bool s1_ctrl = o.pending_s1_ctrl;
  if (o.pending_s1_segs && verdict != kOInvalid && !o.pending_nc) {
    ++g_ndp_ls.o_s1;
    if (o.pending_s1_seg2) ++g_ndp_ls.o_s1_seg2;
    g_ndp_ls.o_s1_members += o.pending_s1_members;
    g_ndp_ls.o_s1_segs += o.pending_s1_segs;
    if (verdict == kOPass) ++g_ndp_ls.o_s1_pass;
    else ++g_ndp_ls.o_s1_diff;
    if (o.pending_s1_l) [[unlikely]] {  // the oracle saw L1 / L4 members in B
      ++g_ndp_ls.r2.o_s1_l;
      ++(verdict == kOPass ? g_ndp_ls.r2.o_s1_l_pass : g_ndp_ls.r2.o_s1_l_diff);
    }
    if (o.pending_s1_l1) [[unlikely]] {  // ... per kind (L4: a multi-pipeline flush)
      ++g_ndp_ls.r2.o_s1_l1;
      ++(verdict == kOPass ? g_ndp_ls.r2.o_s1_l1_pass : g_ndp_ls.r2.o_s1_l1_diff);
    }
    if (o.pending_s1_l4) [[unlikely]] {
      ++g_ndp_ls.r2.o_s1_l4;
      ++(verdict == kOPass ? g_ndp_ls.r2.o_s1_l4_pass : g_ndp_ls.r2.o_s1_l4_diff);
    }
  }
  if (s1_ctrl) [[unlikely]] {
    g_ndp_ls.o_s1_nc_segs += o.pending_s1_nc_segs;
    if (verdict == kOInvalid) ++g_ndp_lr.o_invalid;
    else if (!o.pending_s1_neg || !o.pending_s1_nc_segs) ++g_ndp_ls.nc_na;
    else {
      ++g_ndp_ls.nc_inj;
      if (verdict == kOPass) ++g_ndp_ls.nc_pass;
      else ++g_ndp_ls.nc_diff;
      // the control changed an L1 / L4 member (the victim itself for a drop / a shifted fetch; per kind); a small
      // sample -- fewer changed segments BEFORE the L4 split (reported, nc_gated only)
      if (o.pending_s1_nc_l) ++g_ndp_ls.r2.nc_l_inj;
      if (o.pending_s1_nc_l1) ++g_ndp_ls.r2.nc_l1_inj;
      if (o.pending_s1_nc_l4) ++g_ndp_ls.r2.nc_l4_inj;
      if (o.pending_s1_nc_psegs < quest_ndp::kShNcMinSegs)
        ++(verdict == kOPass ? g_ndp_ls.r2.nc_small_pass : g_ndp_ls.r2.nc_small_diff);
    }
  } else if (o.pending_nct) {
    // C-1 T1 NC-T: counted on its own (c1tex-r); the victim's source is a holder with inputs other than the opener's
    // (NctEligible), yet its walk result may still equal the opener's (e.g. both resolve to the same views), so a
    // sample may PASS legitimately: --c-neg-tex and the window verdict want >= 95 % DIFF (NctBlind), and the drop
    // control's "none passes" rule (o_pass / o_diff) never sees these samples.
    ++g_ndp_lr.nct_inj;
    if (verdict == kOPass) ++g_ndp_lr.nct_pass;
    else if (verdict == kODiff) {
      ++g_ndp_lr.nct_diff;
      if (!o.pending_odd) ++g_ndp_lr.nct_even_diff;
    } else {
      ++g_ndp_lr.o_invalid;
    }
  } else {
    if (verdict == kOPass) ++g_ndp_lr.o_pass;
    else if (verdict == kODiff) ++g_ndp_lr.o_diff;
    else ++g_ndp_lr.o_invalid;
    // C-1 T1: the textured / PS samples of the oracle (both parities: odd = holders on the full path)
    if (o.pending_tex && !o.pending_nc && verdict != kOInvalid) {
      ++g_ndp_lr.o_tex;
      if (o.pending_odd) ++g_ndp_lr.o_tex_odd;
      if (verdict == kOPass) ++g_ndp_lr.o_tex_pass;
      else ++g_ndp_lr.o_tex_diff;
    }
    if (o.pending_ps && !o.pending_nc && verdict != kOInvalid) ++g_ndp_lr.o_ps;
  }
  const auto xy = [](uint32_t key) {
    return key == 0xFFFFFFFFu ? std::string("-") : fmt::format("{},{}", key & 0xFFFFu, key >> 16);
  };
  // S1 (gta4_quest_c_sh_diag): the sample's D4 / D5 results after this fence, its fields on the line, and on a DIFF
  // its segments (c1sh-seg, D6). Without diag the line is unchanged.
  std::string s1d_fields;
  if (o.pending_s1d.on) [[unlikely]] {
    NdpShDiagSlotDone(slot, o.pending_frame, o.pending_s1d);
    s1d_fields = quest_ndp::ShDiagOclFields(o.pending_s1d, v);
  }
  NdpLog(fmt::format("GTA4C c1live-ocl n={} draws={} nc={} diff_depth={} diff_stencil={} first_depth={} "
                     "first_stencil={} px={}/{} {}{}{}{}",
                     g_ndp_lr.o_samples, o.pending_draws, o.pending_nc ? 1 : 0, v[3], v[4], xy(v[10]), xy(v[11]),
                     v[6], o.px_expected, kOVerdictNames[verdict],
                     o.pending_tex ? fmt::format(" tex=1 odd={} nct={}{}", o.pending_odd ? 1 : 0, o.pending_nct ? 1 : 0,
                                                 o.pending_nct ? fmt::format(" nct_el={} nct_at={} nct_img={} nct_inj={}",
                                                                             o.pending_nct_el, o.pending_nct_at,
                                                                             o.pending_nct_img, o.pending_nct_inj)
                                                               : std::string())
                                   : std::string(),
                     // S1 (bit 32768): B's segments (only on an S1 sample: the line is unchanged without them)
                     o.pending_s1_segs || o.pending_s1_ctrl
                         ? fmt::format(" s1_segs={} s1_seg2={} s1_members={} s1_neg={} s1_nc_segs={}{}",
                                       o.pending_s1_segs, o.pending_s1_seg2, o.pending_s1_members, o.pending_s1_neg,
                                       o.pending_s1_nc_segs,
                                       // (only on a lap with L1 / L4 latched)
                                       o.pending_s1_lon
                                           ? fmt::format(" s1_l={} s1_nc_l={} s1_l1={} s1_l4={} s1_nc_l1={} s1_nc_l4={} "
                                                         "s1_nc_psegs={}",
                                                         o.pending_s1_l, o.pending_s1_nc_l, o.pending_s1_l1,
                                                         o.pending_s1_l4, o.pending_s1_nc_l1, o.pending_s1_nc_l4,
                                                         o.pending_s1_nc_psegs)
                                           : std::string())
                         : std::string(),
                     s1d_fields));
  if (o.pending_s1d.on && verdict == kODiff) [[unlikely]] NdpShDiagSegments(g_ndp_lr.o_samples, o.pending_s1d);
  o.pending_s1d = quest_ndp::ShDiag{};
}

// NdDestroyObjects (nd_common.inc): the twins, the compare objects, the view's state objects.
void Gta4NativeGraphicsSystem::NdpLiveRelease() {
  NdpShRelease();          // S1 (ndp_sh.inc): the window buffers and sets
  NdpOclGRelease();        // S2 pixels (ndp_g_oracle.inc): the O-CL-G twins, compare objects, trip pool
  ndp_hold_pool_.clear();  // C-1 T1 (ndp_bind.inc): the holders and their state objects
  ndp_hold_states_.clear();
  ndp_hold_used_ = 0;
  ndp_p1_.reset();  // (RC-P1: the slots' states)
  ndp_p1_pft_ = false;
  ndp_bind_src_.clear();
  ndp_rec_mats_.clear();
  ndp_rec_mat_last_ = nullptr;
  for (auto& v : ndp_view_) v.reset();  // (the views name the material layouts' state objects)
  ndp_view_fetch_mask_.fill(0);         // (C-1 T1 6a: a new view holds no fetch word)
  ndp_view_cmd_ = nullptr;
  g_ndp_r_keep.clear();
  if (!ndp_ocl_) return;
  NdpOcl& o = *ndp_ocl_;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* vulkan_device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  nd_dr::DestroyImage(vulkan_device, o.ta);
  nd_dr::DestroyImage(vulkan_device, o.tb);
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
  ndp_ocl_.reset();
}
