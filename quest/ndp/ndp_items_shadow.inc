// Track C C-0 slice 2 (as
// built): the SHADOW NdpDraw table re-hosted on the frame item array, behind gta4_quest_ndp bit 1024 (implies bit 1;
// 256 = check frames every gta4_quest_ndp_n-th shadow frame, 512 = negative controls, gta4_quest_ndp_nc). Included at
// the end of quest/ndp/ndp_items.inc (graphics_system.cpp gets no new include line). The std-only rules live in
// quest/ndp/ndp_items.h (ShadowLatchStep / ShadowPreBegin / ShadowAdmit / ShadowAttachStep / ShadowDropPending /
// ItemCloseStep / ShadowSwapDrop / ShadowCheckFrame): the host harness runs the same functions; this file only reads
// the renderer's state into them.
//
// WHAT IT DOES (bit 1024): per lean record, right after gta4_quest_c's NdpWorkerPre and before QuestLeanExpandRecord
// (where C-1 builds instead of expanding), its own admission (NdpItemAdmit: gates 1-9 of NdpWorkerPre with both
// classes on, no gate 3b) and, if admitted, the NdpDraw build from the record (NdpBuildIn) stored as a pending entry of
// the assembly frame's table; the entry attaches to the kCmd item of the expansion that carries its identity
// (retain_assembled, NdpItemAppendCmd). The table follows its frame (swap / clear with the items). Check frames: the
// check-side facts and the record-made NdCmdLite facts; the recorder compares every entry against the command it will
// record at that item (ShadowCheckFrame). With gta4_quest_c latched, the admission and the build are cross-checked
// against c's own of the same record (adm_x / build_x; live joins: live_x). Line: GTA4NDP c0 shadow every ~5 s.
//
// OWN STATE: the material memo, its counters, the cvar latch, the control rotation are this file's own; gta4_quest_c's
// state is READ only (g_ndp_w, g_ndp_cur, g_ndp_cv, g_ndp_frame_ok, g_ndp_asm_draws). The c helpers that write c state
// are copied textually with named substitutions -- NdpMaterialIn (g_ndp_mat_memo -> memo, g_ndp_c.mat_hit / mat_miss ->
// mat_hit / mat_miss), NdpFactsBuildIn and NdpBuildIn (g_ndp_cv. -> cv.; NdpBuildIn also NdpTexSig -> NdpTexSigIn, a
// copy too: a second caller changed NdpBuild's inlining and PGO hash) -- and fold back into one source at the PGO
// re-take after C-0; run_ndp_tests.sh checks the bodies equal after the substitutions and that the nine gates of
// NdpWorkerPre appear verbatim in NdpItemAdmit. NOTHING HERE WRITES what the recorder records.

REXCVAR_DEFINE_UINT32(gta4_quest_ndp_n, 31, "GTA IV/Graphics/Native Renderer",
                      "C-0 slice 2: with gta4_quest_ndp bit 256, the shadow table's check period (every "
                      "N-th shadow frame; odd: an even N is made odd; 0 = never)")
    .range(0, 1023)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_ndp_nc, 0, "GTA IV/Graphics/Native Renderer",
                      "C-0 slice 2: with gta4_quest_ndp bit 512, the shadow controls (mask, rotated; never in "
                      "fps runs): 1 ring (vs_off + 256), 2 start (start index + 3), 4 slip (attached one item early), "
                      "8 lite (RT0 colour write mask); 15 = all")
    .range(0, quest_ndp::kShdNcMaskAll)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#define NDP_R3_IN_NAMESPACE 1  // [r3] (ndp_r3.h includes nothing inside the renderer's namespace)
#include "ndp_r3.h"  // [r3] C-0 R3: ShadowLiteStore, the Lite planner cores

namespace {
NdpMatMemo g_ndp_items_mat_memo;  // render worker only: the shadow's own material memo (static storage, touched on use)
uint32_t g_ndp_items_registry_seen = 0;
uint64_t g_ndp_items_shd_frames = 0;  // shadow frames latched (the check period)
quest_ndp::ShadowRot g_ndp_items_rot;  // the control rotation / warm tick (persistent)
uint64_t g_ndp_items_tick = 0;         // the 1-of-64 timer
// the pending entry's record and material (valid from its Pre to its attach: the same span iteration) and, on check
// frames, its record-made NdLiteFacts (one slot)
const void* g_ndp_items_pend_lean = nullptr;  // (a QuestLeanDraw)
const NdpMat* g_ndp_items_pend_mat = nullptr;
NdLiteFacts g_ndp_items_lite_rec{};
uint32_t g_ndp_items_bad_logs = 0;
uint32_t g_ndp_items_x_logs = 0;
volatile uint32_t g_ndp_items_sink = 0;  // keeps the timed warm build alive
// C-0 step 3 slice R3: the per-entry record-made NdCmdLite of the check frames (quest/ndp/ndp_r3.h
// ShadowLiteStore: two slots, each owned by the shadow frame whose facts buffer it names). ONE [[gnu::used]] global
// (kept out of the backend's global merging). Written only by NdpItemsShadowLitePersist; read by nothing in the
// renderer until R9 (the host oracle reads the harness's copy: ndp_items_tests TestR3).
[[gnu::used]] quest_r3::ShadowLiteStore g_ndp_items_lite_store;
// NdpItemShadowBuild, check frames, right after the record-made facts (g_ndp_items_lite_rec) of an opened entry.
[[gnu::noinline]] void NdpItemsShadowLitePersist() noexcept {
  quest_r3::ShadowLitePersist(g_ndp_items_lite_store, g_ndp_items_asm.shd, g_ndp_items_frm.shd, g_ndp_items_lite_rec);
}

// The NdpCv latch packed into ShadowFrame::cv (std-only) and back.
inline uint8_t NdpItemsCvPack(const NdpCv& v) {
  return uint8_t((v.hash ? 1u : 0u) | (v.ring ? 2u : 0u) | (v.partial ? 4u : 0u) | (v.hints ? 8u : 0u) |
                 (v.ptable ? 16u : 0u) | (v.stable ? 32u : 0u));
}
inline NdpCv NdpItemsCvUnpack(uint8_t b) {
  NdpCv v;
  v.hash = b & 1u;
  v.ring = b & 2u;
  v.partial = b & 4u;
  v.hints = b & 8u;
  v.ptable = b & 16u;
  v.stable = b & 32u;
  return v;
}

// A pending entry's live test (ShadowDropPending's live_of): gta4_quest_c's native list grew by exactly this record (its
// live path joined it: never expanded) -- read only; compared (Diff of the draws, facts not) when the two cvar latches
// are equal.
inline uint8_t NdpItemsLiveOf(const quest_ndp::NdpDraw& d, size_t n0, uint8_t shd_cv) {
  using namespace quest_ndp;
  if (g_ndp_asm_draws.size() != n0 + 1) return kShdNotLive;
  const NdpDraw& b = g_ndp_asm_draws.back();
  if (b.lean_frame != d.lean_frame || b.record != d.record) return kShdNotLive;
  if (NdpItemsCvPack(g_ndp_cv) != shd_cv) return kShdLiveSame;
  NdpCheck x{}, y{};
  x.d = b;
  y.d = d;
  return Diff(x, y) ? kShdLiveDiff : kShdLiveSame;
}

// ---- the textual copies (run_ndp_tests.sh: body-equal to ndp.inc's after the substitutions) ----
// NdpTexSig, copied (PGO: a second caller of the one in ndp.inc made the pre-inliner keep it out of NdpBuild, whose
// CFG hash -- and so its profile -- changed; c0_pgo_check.py gen found it).
template <class TexSet>
uint64_t NdpTexSigIn(uint32_t used_mask, const TexSet& texset, uint32_t fetch_xor = 0) {
  if (!used_mask) return 0;
  struct StageInputs {
    uint32_t stage;
    uint32_t pipeline_texture;
    uint64_t resource;
    xenos::xe_gpu_texture_fetch_t fetch;
  };
  std::array<StageInputs, kTextureStageCount> stages;
  size_t count = 0;
  for (uint32_t mask = used_mask; mask; mask &= mask - 1) {
    const uint32_t stage = uint32_t(std::countr_zero(mask));
    if (stage >= kTextureStageCount) break;
    StageInputs& inputs = stages[count++];
    std::memset(&inputs, 0, sizeof(inputs));
    inputs.stage = stage;
    for (const auto& s : texset.stages) {
      if (s.stage != stage) continue;
      inputs.pipeline_texture = s.state_handle;
      inputs.resource = uint64_t(reinterpret_cast<uintptr_t>(s.resource));
      inputs.fetch.dword_0 = s.fetch[0];
      inputs.fetch.dword_1 = s.fetch[1];
      inputs.fetch.dword_2 = s.fetch[2];
      inputs.fetch.dword_3 = s.fetch[3];
      inputs.fetch.dword_4 = s.fetch[4];
      inputs.fetch.dword_5 = s.fetch[5];
      break;
    }
  }
  if (fetch_xor && count) stages[0].fetch.dword_0 ^= fetch_xor;
  const uint64_t hash = XXH3_64bits_withSeed(stages.data(), count * sizeof(StageInputs), used_mask);
  return hash ? hash : 1;
}

// NdpMaterial with its own memo and counters.
template <class Draw, class FindShader>
const NdpMat& NdpMaterialIn(NdpMatMemo& memo, uint64_t& mat_hit, uint64_t& mat_miss, const Draw& lean, uint32_t gen,
                            FindShader&& find) {
  const quest_lane::LaneMatKey key{lean.material->id, gen, 0};
  if (const NdpMat* hit = memo.Find(key)) [[likely]] {
    ++mat_hit;
    return *hit;
  }
  ++mat_miss;
  const auto& material = *lean.material;
  const auto* vs = find(material.vertex_shader, ShaderStage::kVertex);
  const auto* ps = find(material.pixel_shader, ShaderStage::kPixel);
  const auto* decl = material.declaration_resource.get();
  NdpMat m;
  m.vs = vs;
  m.ps = ps;
  m.decl = decl;
  m.decl_hash = decl ? decl->content_hash : 0;
  m.vs_hash = vs ? vs->hash : 0;
  m.ps_hash = ps ? ps->hash : 0;
  m.in_sig = vs ? vs->input_signature_hash : 0;
  m.ident = (vs && decl) ? NdpIdentity(vs, ps, decl, material.strides) : 0;
  m.req = NdpRequiredHint(vs, decl);
  m.color_out = ps ? ps->color_output_mask : 0;
  m.vs_prefix = NativeConstantUploadPrefix(vs, kVertexConstantsSize);
  m.ps_prefix = NativeConstantUploadPrefix(ps, kPixelConstantsSize);
  uint32_t flags = 0;
  if (ps && ps->water_surface) flags |= quest_lane::kMatWater;
  if (ps && ps->hash == kNdPs41Hash) flags |= quest_lane::kMatPs41 | quest_lane::kMatR4;
  if (ps && ps->hash == kNdGmPs9) flags |= quest_lane::kMatPs9;
  if (ps && NdFogCandidatePs(ps->hash)) flags |= quest_lane::kMatFogSet;
  if (ps && NdIsLightingShader(ps)) flags |= quest_lane::kMatLaContrib;
  if (vs && vs->used_texture_mask) flags |= quest_lane::kMatVsTex;
  if (!ps) flags |= quest_lane::kMatVsOnly;
  // S2b (the target-set class): NdClassifyDraw's shader tests, from the shader's name class (the string tests when it
  // was never computed) -- the same answers NdIsPs41 / NdIsLightingShader give, without their recorder-side check
  // counters
  m.gt = (NdpGtPs41(ps) ? kNdpGtPs41 : 0u) | (NdpGtLighting(vs) || NdpGtLighting(ps) ? kNdpGtLighting : 0u);
  if (flags & (quest_lane::kMatPs41 | quest_lane::kMatR4 | quest_lane::kMatPs9 | quest_lane::kMatFogSet |
               quest_lane::kMatLaContrib))
    flags |= quest_lane::kMatPlanRole;
  m.flags = flags;
  return memo.Insert(key, m);
}

// NdpFactsBuild under the shadow's own cvar latch.
template <class Draw, class Shader, class Decl>
quest_ndp::NdpFacts NdpFactsBuildIn(const NdpCv& cv, const Draw& lean, const NdpMat& m, uint32_t perturb) {
  quest_ndp::NdpFacts f;
  if (cv.hash) f.memo_sig = lean.fixed->memo_signature;
  const Shader* vs = static_cast<const Shader*>(m.vs);
  const Decl* decl = static_cast<const Decl*>(m.decl);
  // QuestWriteRecorderHints returns before writing any hint without a VS or declaration object.
  if (!vs || !decl) return f;
  if (cv.ptable)
    f.ident = perturb == quest_ndp::kNcIdent + 1u
                  ? NdpIdentity(vs, static_cast<const Shader*>(m.ps), decl, lean.material->strides, 1)
                  : m.ident;
  if (cv.stable) {
    f.decl_hash = m.decl_hash;
    f.in_sig = m.in_sig;
    f.valid = 1;
  }
  if (cv.hints) f.req = perturb == quest_ndp::kNcDecl + 1u ? NdpRequiredHint(vs, decl, 1) : m.req;
  return f;
}
}  // namespace

// NdpBuild under the shadow's own cvar latch (`cv_latch`: an NdpCv) and its own NdpTexSig copy.
quest_ndp::NdpDraw Gta4NativeGraphicsSystem::NdpBuildIn(const void* cv_latch, const void* lean_draw,
                                                        const void* mat_facts, uint32_t frame, uint32_t record,
                                                        uint32_t slot, uint8_t cls, uint32_t perturb) {
  const NdpCv& cv = *static_cast<const NdpCv*>(cv_latch);
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(lean_draw);
  const NdpMat& m = *static_cast<const NdpMat*>(mat_facts);
  quest_ndp::NdpDraw d;
  std::memset(&d, 0, sizeof(d));
  d.vs = m.vs;
  d.ps = m.ps;
  d.targets = lean.targets;
  d.fixed = lean.fixed;
  d.texset = lean.texset;
  d.streams = lean.streams;
  if (cv.hash) {
    d.flags |= quest_ndp::kFlagHashOn;
    if (cv.ring && cv.partial && worker_ring_valid_.load(std::memory_order_acquire)) {
      d.vs_off = lean.vertex_constants;
      d.ps_off = lean.pixel_constants;
      d.ring_serial = worker_ring_serial_;
      d.flags |= quest_ndp::kFlagRing;
    }
    d.tex_sig = NdpTexSigIn(lean.material->used_texture_mask, *lean.texset,
                          perturb == quest_ndp::kNcTex + 1u ? 1u : 0u);
  }
  if (perturb == quest_ndp::kNcStart + 1u) {
    QuestLeanDraw copy;
    std::memcpy(&copy, &lean, sizeof(copy));
    copy.args[2] += 3;
    quest_ndp::FillFromRecord(d, copy);
  } else {
    quest_ndp::FillFromRecord(d, lean);
  }
  d.lean_frame = frame;
  d.record = record;
  d.af_window = UINT32_MAX;
  d.aux = UINT32_MAX;
  d.cls = cls;
  d.slot = uint8_t(slot);
  if (m.flags & quest_lane::kMatVsOnly) d.flags |= quest_ndp::kFlagVsOnly;
  if (m.flags & quest_lane::kMatVsTex) d.flags |= quest_ndp::kFlagVsTex;
  if (m.vs_prefix > lean.vertex_constant_bytes || m.ps_prefix > lean.pixel_constant_bytes)
    d.flags |= quest_ndp::kFlagPrefixShort;
  return d;
}

// The shadow's admission: gates 1-9 of NdpWorkerPre (ndp.inc) with fixed classes -- gate 1 the latched frame modes
// (ShadowRefuseMask), no 3b (both classes are on), gate 4 the own memo, gate 5 atlas = VS-only into shadow targets or a
// T1 VS+PS caster into shadow targets, G = the SceneToGBuffer phase with a PS (the phase class; S2's target-set class,
// LiveGOn, is not mirrored: a stated deviation). Gates 2, 3, 6, 7, 8 and 9 are NdpWorkerPre's text verbatim.
quest_ndp::ShadowAdm Gta4NativeGraphicsSystem::NdpItemAdmit(const QuestLeanArena& arena, const QuestLeanDraw& lean,
                                                            const std::vector<std::pair<RenderPhase, uint32_t>>& phases)
    noexcept {
  using namespace quest_ndp;
  ShadowFrame& s = g_ndp_items_asm.shd;
  ShadowAdm out;
  const auto refuse = [&out](Adm why) {
    out.fail = uint8_t(why);
    return out;
  };
  // 1 frame
  if (!s.mode_ok || !pipelined_recording_) return refuse(kAdmFrame);
  // 2 record
  if (lean.type != uint8_t(CommandType::kDrawIndexedPrimitive) ||
      (lean.info & (kQuestLeanInfoAudited | kQuestLeanInfoCompareRefs | kQuestLeanInfoTransient)) || !lean.streams ||
      lean.streams->volatile_set || arena.topt_on)
    return refuse(kAdmRec);
  // 3 the expansion's preconditions
  if (!(lean.info & kQuestLeanInfoRingConstants) || !worker_constant_ring_.mapping || !lean.targets || !lean.fixed ||
      !lean.material || !lean.texset || !lean.lighting || !lean.material->id)
    return refuse(kAdmPre);
  // 4 material (the shadow's own memo, cleared on its own registry generation)
  const uint32_t gen = shader_registry_generation_.load(std::memory_order_relaxed);
  if (gen != g_ndp_items_registry_seen) [[unlikely]] {
    g_ndp_items_mat_memo.Clear();
    g_ndp_items_registry_seen = gen;
  }
  const auto find = [this](uint32_t handle, ShaderStage stage) { return FindRegisteredShader(handle, stage); };
  const NdpMat& m = NdpMaterialIn(g_ndp_items_mat_memo, s.w.mat_hit, s.w.mat_miss, lean, gen, find);
  out.mat = &m;
  constexpr uint32_t kMatOut = quest_lane::kMatPlanRole | quest_lane::kMatWater | quest_lane::kMatTemporal |
                               quest_lane::kMatLightRole | quest_lane::kMatPs41 | quest_lane::kMatLaContrib;
  if (m.flags & kMatOut) return refuse(kAdmMat);
  // 5 class (both classes on): atlas = VS-only into shadow-map targets, or a VS+PS caster into them (T1); G = the
  // SceneToGBuffer phase with a PS
  const uint32_t phase = lean.phase_flags & 0xFu;
  out.vs_only = (m.flags & quest_lane::kMatVsOnly) != 0;
  if (m.flags & quest_lane::kMatVsOnly) {
    const auto& desc = lean.targets->descriptors;
    if (!NdShtShadowTargets(desc[0], desc[kRenderTargetCount])) {
      ++s.w.vs_nosh;
      return refuse(kAdmCls);
    }
    out.cls = kClsAtlas;
  } else if (NdShtShadowTargets(lean.targets->descriptors[0], lean.targets->descriptors[kRenderTargetCount])) {
    out.cls = kClsAtlas;
  } else if (phase == uint32_t(RenderPhase::kSceneToGBuffer)) {
    out.cls = kClsG;
  } else {
    return refuse(kAdmCls);
  }
  // 6 phase: the record's against the worker's stack top (the expansion takes the stack's)
  const uint32_t stack_phase = phases.empty() ? uint32_t(RenderPhase::kUnknown) : uint32_t(phases.back().first);
  const uint32_t stack_object = phases.empty() ? 0u : phases.back().second;
  if ((stack_phase & 0xFu) != phase || stack_object != lean.render_phase_object) return refuse(kAdmPhase);
  // 7 iso
  if (lean.lighting->lighting.role != LightPassRole::kNone || lean.lighting->light_trace_id) return refuse(kAdmIso);
  // 8 dyntex (a deviation 's C-1, which admits dynamic texsets through PftPrepareOne<NdpView>)
  for (const QuestLeanTextureSet::Stage& stage : lean.texset->stages) {
    if (stage.stage >= kTextureStageCount || !stage.resource) continue;
    const NativeTextureResource* t = stage.resource;
    if (t->origin != NativeTextureOrigin::kGuestSnapshot || t->gpu_produced || t->packed_depth_source)
      return refuse(kAdmDyntex);
  }
  // 9 xcheck: the worker's Set* state is the record's (the expansion's XCHECK set) and resolves the material's objects
  {
    const NativePipelineState& real = pipeline_state_;
    const QuestLeanMaterial& material = *lean.material;
    const QuestLeanStreamSet& streams = *lean.streams;
    const QuestLeanTargets& targets = *lean.targets;
    bool ok = real.vertex_shader == material.vertex_shader && real.pixel_shader == material.pixel_shader &&
              real.vertex_declaration == material.declaration && real.vertex_shader_resource == m.vs &&
              real.pixel_shader_resource == m.ps;
    const NativeVertexDeclaration* resolved = real.vertex_declaration_resource.get();
    const NativeVertexDeclaration* mirrored = material.declaration_resource.get();
    ok = ok && bool(resolved) == bool(mirrored) &&
         (!resolved || (resolved->content_hash == mirrored->content_hash &&
                        resolved->maximum_stream == mirrored->maximum_stream));
    for (const QuestLeanTextureSet::Stage& stage : lean.texset->stages)
      if (stage.stage < kTextureStageCount && real.textures[stage.stage] != stage.state_handle) ok = false;
    for (uint32_t stream = 0; ok && stream < kVertexStreamCount; ++stream) {
      const auto& binding = real.vertex_streams[stream];
      const quest_r112::StreamValues v = QuestLeanStreamAt(streams, stream);
      ok = binding.buffer == v.state_handle && binding.offset == v.offset && binding.stride == v.stride &&
           binding.stride_words == v.stride_words && binding.stride == material.strides[stream];
    }
    ok = ok && real.index_buffer == streams.index_state_handle &&
         real.depth_stencil_trace_wrapper == targets.depth_stencil_trace_wrapper &&
         real.depth_stencil_trace_caller == targets.depth_stencil_trace_caller;
    if (!ok) return refuse(kAdmXcheck);
  }
  return out;
}

// The span loop, right after gta4_quest_c's NdpWorkerPre block, before C-1 LIVE's decision and QuestLeanExpandRecord
// (GS, one [c0] line): an unconditional call; off (bit 1024 not latched): the call and one bool load per lean record.
[[gnu::noinline]] void Gta4NativeGraphicsSystem::NdpItemShadowPre(
    const NativeCommand& carrier, uint32_t index, const std::vector<std::pair<RenderPhase, uint32_t>>& phases) noexcept {
  if (g_ndp_items_asm.shd.on) [[unlikely]] NdpItemShadowBuild(carrier, index, phases);
}

// Its body: the pending entry of the previous record resolved, the admission, the build into the table (the store is
// part of the build: C-1 writes the same slot), check-frame facts, the 1-of-64 timing (outside check frames: adm_ns =
// gates + build + store, build_ns = build + store -- M2-0's "cold" position, the price; ref_ns; clk_ns), the cross-check.
// The price is sampled only while gta4_quest_c is NOT latched: with c on, its NdpWorkerPre has just admitted and built
// the same record from the same interns, so the build here runs warm -- those samples go to c_build_ns / c_timed (a
// lower bound, like warm_ns) and refusals are not timed; the price run sets gta4_quest_c 0.
void Gta4NativeGraphicsSystem::NdpItemShadowBuild(const NativeCommand& carrier, uint32_t index,
                                                  const std::vector<std::pair<RenderPhase, uint32_t>>& phases) noexcept {
  QCPU_WRK(quest_cpu::kWNdHooks);
  using namespace quest_ndp;
  ShadowFrame& s = g_ndp_items_asm.shd;
  const uint8_t shd_cv = s.cv;
  ShadowPreBegin(s, [shd_cv](const NdpDraw& d, size_t n0) { return NdpItemsLiveOf(d, n0, shd_cv); });
  const QuestLeanSpan& span = carrier.quest_lean_span;
  const QuestLeanArena& arena = QuestLeanArenas()[span.slot];
  const uint32_t record = span.first + index;
  const QuestLeanDraw& lean = arena.draws[record];
  const bool timed = !s.chk && (g_ndp_items_tick++ & 63u) == 0;
  const bool c_hot = g_ndp_w != 0;  // (c's NdpWorkerPre ran on this record: its interns are warm)
  const uint64_t t0 = timed ? QcpuNowNs() : 0;
  const ShadowAdm a = NdpItemAdmit(arena, lean, phases);
  if (a.fail != kAdmOk) {
    ++s.w.fail[a.fail < kAdmCount ? a.fail : 0];
    if (timed && !c_hot) [[unlikely]] {
      s.w.ref_ns += QcpuNowNs() - t0;
      ++s.w.ref_timed;
    }
    if (g_ndp_w) [[unlikely]] NdpItemShadowX(a, nullptr);
    return;
  }
  const NdpMat& m = *static_cast<const NdpMat*>(a.mat);
  const NdpCv cv = NdpItemsCvUnpack(shd_cv);
  const bool reload = s.chk && NdpItemsCvPack(NdpCvNow()) != shd_cv;  // (check frames: the expansion reads them now)
  const uint64_t t1 = timed ? QcpuNowNs() : 0;
  const bool opened = ShadowAdmit(s, NdpBuildIn(&cv, &lean, &m, span.frame, record, span.slot, a.cls, 0),
                                  g_ndp_asm_draws.size(), reload);
  if (timed) [[unlikely]] {
    const uint64_t t2 = QcpuNowNs();
    if (c_hot) {
      s.w.c_build_ns += t2 - t1;
      ++s.w.c_timed;
    } else {
      const uint64_t k0 = QcpuNowNs();
      const uint64_t k1 = QcpuNowNs();
      s.w.adm_ns += t2 - t0;
      s.w.build_ns += t2 - t1;
      s.w.clk_ns += k1 - k0;
      ++s.w.timed;
    }
  }
  if (a.cls == kClsAtlas && !a.vs_only) ++s.w.adm_ps;
  g_ndp_items_pend_lean = &lean;
  g_ndp_items_pend_mat = &m;
  if (opened && s.chk) [[unlikely]] {
    // the check-side facts with NdpWorkerPost's worker-declaration substitution (the expansion's identity hashes the
    // WORKER's declaration object; the memo holds the producer mirror's copy, equal content by gate 9), and the
    // record-made NdLiteFacts into the one-slot scratch (compared at the attach)
    NdpMat sm = m;
    if (const NativeVertexDeclaration* wd = pipeline_state_.vertex_declaration_resource.get(); wd && sm.vs) {
      sm.decl = wd;
      sm.ident = NdpIdentity(static_cast<const NativeShader*>(sm.vs), static_cast<const NativeShader*>(sm.ps), wd,
                             lean.material->strides);
    }
    ShadowAdmitFacts(s, NdpFactsBuildIn<QuestLeanDraw, NativeShader, NativeVertexDeclaration>(cv, lean, sm, 0));
    NdpLiteFactsOfRecord(&lean, &m, g_ndp_items_lite_rec, 0);
    NdpItemsShadowLitePersist();  // [r3] C-0 R3: persisted per entry (quest/ndp/ndp_r3.h)
  }
  if (g_ndp_w) [[unlikely]] NdpItemShadowX(a, opened ? &s.draws.back() : nullptr);
}

// The cross-check with gta4_quest_c's admission and build of the same record (reads only: g_ndp_cur is final for this
// record -- NdpWorkerPre ran right before -- and no A-full stamp has touched either draw yet, so a comparable pair is
// byte-equal). `ours`: the stored draw (null: refused, or a reload_skip).
void Gta4NativeGraphicsSystem::NdpItemShadowX(const quest_ndp::ShadowAdm& a, const quest_ndp::NdpDraw* ours) noexcept {
  using namespace quest_ndp;
  ShadowFrame& s = g_ndp_items_asm.shd;
  const bool cv_eq = NdpItemsCvPack(g_ndp_cv) == s.cv;
  if (!ShadowComparable(g_ndp_w, g_ndp_frame_ok, s.mode_ok, cv_eq, a.fail, a.cls, a.vs_only)) {
    ++s.w.x_skip;
    return;
  }
  ++s.w.x_chk;
  const NdpCur& c = g_ndp_cur;
  const bool adm = a.fail == kAdmOk;
  if (adm != c.admitted || (adm && a.cls != c.draw.cls)) {
    ++s.w.adm_x;
    if (g_ndp_items_x_logs < 8) {
      ++g_ndp_items_x_logs;
      NdpItemsLog(fmt::format("c0-shd-x adm={}/{} cls={}/{} fail={}/{} c={}", adm ? 1 : 0, c.admitted ? 1 : 0, a.cls,
                              c.draw.cls, a.fail, c.fail, g_ndp_w));
    }
    return;
  }
  if (adm && ours && std::memcmp(&c.draw, ours, sizeof(NdpDraw)) != 0) {
    ++s.w.build_x;
    if (g_ndp_items_x_logs < 8) {
      ++g_ndp_items_x_logs;
      NdpItemsLog(fmt::format("c0-shd-x build record={} cls={} diff={:#x} c={}", ours->record, a.cls,
                              Diff(NdpCheck{c.draw, {}}, NdpCheck{*ours, {}}), g_ndp_w));
    }
  }
}

// NdpItemAppendCmd, after ItemAppendStep (`pos` = the command's item index): the pending entry attaches to its
// expansion (ShadowAttachStep); the lite compare and the controls on check frames; a warm sample outside them (M2-0's
// "warm" position: the interns are hot after the expansion -- a lower bound, never the price).
void Gta4NativeGraphicsSystem::NdpItemShadowAttach(const NativeCommand& command, size_t pos) noexcept {
  using namespace quest_ndp;
  ShadowFrame& s = g_ndp_items_asm.shd;
  if (!ShadowPending(s)) return;
  const void* lean = g_ndp_items_pend_lean;
  const NdpMat* m = g_ndp_items_pend_mat;
  NdLiteFacts lc{}, lp{};
  bool lc_ok = false, lp_ok = false;
  const auto cmd_lite = [&]() -> const NdLiteFacts& {
    if (!lc_ok) {
      NdLiteFactsOf(command, lc);
      lc_ok = true;
    }
    return lc;
  };
  const auto pert_lite = [&]() -> const NdLiteFacts& {
    if (!lp_ok) {
      NdpLiteFactsOfRecord(lean, m, lp, kNcLite + 1u);
      lp_ok = true;
    }
    return lp;
  };
  const auto lite_of = [&](uint8_t q) -> uint32_t {
    if (q == kShdLitePlain) return LiteDiff(g_ndp_items_lite_rec, cmd_lite());
    if (q == kShdLiteReach) return LiteDiff(pert_lite(), g_ndp_items_lite_rec);
    return LiteDiff(pert_lite(), cmd_lite());
  };
  const NdpCv cv = NdpItemsCvUnpack(s.cv);
  const auto rebuild_start = [&](NdpDraw& d) {
    d = NdpBuildIn(&cv, lean, m, d.lean_frame, d.record, d.slot, d.cls, kNcStart + 1u);
  };
  const bool trace = command.tv_trace || command.phone_trace || command.fire_trace || command.bulb_trace;
  const ShadowAttach r =
      ShadowAttachStep(s, g_ndp_items_rot, pos, command.type == CommandType::kDrawIndexedPrimitive,
                       command.quest_lean_record, trace, lite_of, rebuild_start);
  if (r.warm) [[unlikely]] {
    const NdpDraw& d = s.draws[r.j];
    const uint64_t t0 = QcpuNowNs();
    const NdpDraw w = NdpBuildIn(&cv, lean, m, d.lean_frame, d.record, d.slot, d.cls, 0);
    const uint64_t t1 = QcpuNowNs();
    g_ndp_items_sink = g_ndp_items_sink ^ w.count;
    s.w.warm_ns += t1 - t0;
    ++s.w.warm_timed;
  }
}

// NdpItemSwap (worker, recorder idle), before ItemSwapStep: an unclosed assembly's pending entry (a recorder_sync /
// shutdown swap) is resolved; after it: a new assembly latched with 1024 opens its shadow frame and packs the cvar latch.
void Gta4NativeGraphicsSystem::NdpItemShadowSwapDrop() noexcept {
  const uint8_t shd_cv = g_ndp_items_asm.shd.cv;
  quest_ndp::ShadowSwapDrop(g_ndp_items_asm,
                            [shd_cv](const quest_ndp::NdpDraw& d, size_t n0) { return NdpItemsLiveOf(d, n0, shd_cv); });
}
void Gta4NativeGraphicsSystem::NdpItemShadowLatch(bool assembly_empty) noexcept {
  quest_ndp::ItemFrame& a = g_ndp_items_asm;
  if (quest_ndp::ShadowLatchStep(
          a, assembly_empty, g_ndp_items_shd_frames, [] { return REXCVAR_GET(gta4_quest_ndp_n); },
          [] { return REXCVAR_GET(gta4_quest_ndp_nc); }))
    a.shd.cv = NdpItemsCvPack(NdpCvNow());
}

// Present (worker): the close of the items, with the pending entry resolved first (NdpItemsWorkerClose's body).
void Gta4NativeGraphicsSystem::NdpItemsClose() noexcept {
  const uint8_t shd_cv = g_ndp_items_asm.shd.cv;
  quest_ndp::ItemCloseStep(g_ndp_items_asm,
                           [shd_cv](const quest_ndp::NdpDraw& d, size_t n0) { return NdpItemsLiveOf(d, n0, shd_cv); });
}

#include "ndp_r3_cmd.inc"  // [r3] C-0 R3: the Lite cores' production CmdFrame (before its one caller)

// NdpItemsRecorderCheck, after ItemsCheckFrame returned true: the shadow frame's check (reads only: current_frame_,
// the item frame). The first 16 mismatches of the process print a GTA4NDP c0-shd-bad line with both values.
void Gta4NativeGraphicsSystem::NdpItemsShadowCheck(size_t n_cmds) noexcept {
  NdpR3CmdFrame::SeqDump(this);  // [r3] C-0 R3: the command-sequence dump (noinline, gated inside)
  using namespace quest_ndp;
  const uint64_t t0 = QcpuNowNs();
  const bool chk = ShadowCheckFrame(
      g_ndp_items_sw, g_ndp_items_frm, n_cmds,
      [&](size_t i) -> uint64_t {
        const NativeCommand& c = Cmd(i);
        return c.type == CommandType::kDrawIndexedPrimitive ? c.quest_lean_record : 0u;
      },
      [&](size_t i) { return NdpFromExpansion(Cmd(i)); },
      [&](size_t j, uint32_t item, uint32_t diff, const NdpCheck& a, const NdpCheck* b) {
        if (g_ndp_items_bad_logs >= 16) return;
        ++g_ndp_items_bad_logs;
        const NdpDraw& d = a.d;
        if (!b) {
          const NativeCommand& c = Cmd(item);
          NdpItemsLog(fmt::format("c0-shd-bad id j={} item={} record={}:{} cmd_type={} cmd_rec={:#x}", j, item,
                                  d.lean_frame, d.record, uint32_t(c.type), c.quest_lean_record));
          return;
        }
        const NdpDraw& x = b->d;
        NdpItemsLog(fmt::format(
            "c0-shd-bad j={} item={} record={}:{} cls={} fields={:#x} vs_off={}/{} ps_off={}/{} serial={}/{} "
            "args={}/{}+{}/{} {}/{} rst={}/{} tex={:016X}/{:016X} req={:08X}/{:08X} ident={:016X}/{:016X} "
            "phase={}:{:08X}/{}:{:08X} (shadow/command)",
            j, item, d.lean_frame, d.record, d.cls, diff, d.vs_off, x.vs_off, d.ps_off, x.ps_off, d.ring_serial,
            x.ring_serial, d.start, x.start, d.count, x.count, d.base_vertex, x.base_vertex, d.restart_index,
            x.restart_index, d.tex_sig, x.tex_sig, a.f.req, b->f.req, a.f.ident, b->f.ident, d.phase, d.phase_object,
            x.phase, x.phase_object));
      });
  if (chk) g_ndp_items_sw.shd_chk_ns += QcpuNowNs() - t0;
}
