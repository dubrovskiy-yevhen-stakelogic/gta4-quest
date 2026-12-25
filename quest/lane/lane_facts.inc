// The render worker's intern-keyed facts of a lean record (gta4_quest_lane bit 4 live, bits 1 / 8 use them too).
// Included by graphics_system.cpp inside rex::graphics::gta4_native after lane_cvars.inc / lane_lifetime.inc (every
// nd_*.inc is included before: NdFactsOf, NdFactsShaders / NdFactsFamily / NdFactsTargetHashOf / NdFactsCoreHashOf of
// nd_masks.inc, NdFactsSame of nd_af_lite.inc, the PS hash lists).
//
// WHAT (plan section 4 "Worker memos keyed by intern ids"):
//   LaneMaterialFacts: (material id, shader registry generation) -> {VS*, PS*, declaration*, required streams,
//     flags, VS / PS hashes, declaration content hash}; a miss resolves the material's handles through
//     FindRegisteredShader (the worker's own registry, as ApplyPendingStateCommands does for the Set* stream).
//   LaneCoreFactsOf: (targets id, fixed id, material id, draw word, context word) -> {target, core, family, refuse,
//     afx_refuse}; a miss computes them (LaneCoreCompute) through the very code NdFactsOf uses (nd_masks.inc
//     NdFactsTargetHashOf over the targets' descriptors, NdFactsCoreHashOf over the material's declaration hash /
//     strides and the fixed state, NdFactsShaders + NdFactsFamily over the two shader objects and the record's draw
//     fields).
//   Both memos: quest_lane::LaneMemo (open addressing, full-key compare on hit and insert, generation-bump clear),
//   zero-initialized static storage (.bss), no allocation per draw; cleared together when the registry generation
//   moved (the GTA4LANE line prints clears / evictions).
// EXACTNESS of the served hashes (bit 4). target = f(RT0-3 / DS handle + format) of the expansion's snapshot, which
// SnapshotPipeline(e, true) takes from e.snapshot_* = the targets intern's descriptors; core = f(VS / PS hash,
// declaration content hash, 17 strides, fixed state without the stencil references, primitive): the fixed state is
// the fixed intern's (e.fixed_function_state = fixed.state), the primitive the record's; the VS / PS objects, the
// declaration and the strides are what the worker's Set* state (pipeline_state_) holds at this record -- the snapshot
// copies them -- and the lane takes them from the material intern instead, so a record is SERVED only when the guard
// finds pipeline_state_'s VS / PS objects, declaration content hash and strides equal to the material facts (the
// expansion's XCHECK counts the same difference; a guarded record takes the old memo, counted "guard"). ref = the
// fixed intern's stencil references. Equal inputs, equal code, equal hashes.
// ORACLE. Check frames (gta4_quest_lane_check): before a record's hashes are served (LaneWorkerHashes), its facts
// NdFactsOf(e, false) + the lane hashes are compared with NdFactsOf(e) (the old way, texset zeroed: the lite facts
// never compute it), NdFactsSame, plus the memo's family / refuse / afx_refuse against the command's ("fx_chk/bad");
// a mismatch is not served -- the old memo's hashes are used ("fallback"), so a check frame is never itself
// corrupted. Negative controls (gta4_quest_lane_nc 1): the comparator control flips the lane's core (the spec's "core
// ^= 1 as R11", rotating core / target / ref / family: "ncc"); the input control reruns LaneCoreCompute from one
// perturbed input -- stride 0 + 4, declaration hash ^ 1, RT0 format ^ 1, the fixed state's color_write_mask ^ 1,
// primitive ^ 1 -- and requires the comparison to fail ("nci"; a perturbation with an unchanged result is "vac", not
// injected).

namespace {
using LaneMatMemo = quest_lane::LaneMemo<quest_lane::LaneMatKey, quest_lane::LaneMatFacts, 4096>;
using LaneCoreMemo = quest_lane::LaneMemo<quest_lane::LaneCoreKey, quest_lane::LaneCoreFacts, 8192>;
LaneMatMemo g_lane_mat_memo;    // render worker only (zero-initialized static storage: ~320 KiB .bss, touched on use)
LaneCoreMemo g_lane_core_memo;  // render worker only (~512 KiB .bss)
uint32_t g_lane_registry_seen = 0;
uint64_t g_lane_w_guard = 0;  // bit 4: records the guard refused (the worker's Set* state differs from the material)

// The record between LaneWorkerExpanded and LaneWorkerWritten / LaneWorkerDropped (render worker).
struct LaneCur {
  bool valid = false;
  const void* lean = nullptr;   // the QuestLeanDraw (arena slot of this frame)
  const void* masks = nullptr;  // its QuestLeanNdMasks (null: the slot has none)
  uint32_t frame = 0, record = 0;
  uint64_t id = 0;              // frame << 32 | record
  uint8_t rec_mask_flags = 0;   // the NdCmd flags the expansion's mask chain gives it (lane mirror)
  bool chain_known = false;     // the mirror chain started at a frame's record 0 (else rec_mask_flags unknown)
  bool topt = false;            // its arena slot logs TitleOpt copies (M2 admission refuses it: lane_m20.inc)
  bool have_mat = false, have_core = false, guard_ok = false;
  bool checked = false, check_ok = false;  // bit 4 check frames: compared before serving (once per record)
  quest_lane::LaneMatFacts mat;
  quest_lane::LaneCoreFacts core;
  uint32_t ref = 0;
  uint64_t t0 = 0;              // sampled: the hooks' start (QcpuNowNs)
};
LaneCur g_lane_cur;
uint64_t g_lane_nd_next = 0;      // QuestLeanExpandRecord's nd_masks_next, mirrored (frame << 32 | record)
bool g_lane_nd_known = false;     // the mirror saw a record 0 since the latch turned on

// The draw fields of NdFactsOf from a record (QuestLeanDraw): the canonical arguments after the device
// (QuestLeanExpandRecord: DIP args 0 prim, 1 base vertex, 2 start, 3 count, 4 restart; DP args 1 prim) and the index
// buffer of its stream set (the expansion's e.index_buffer).
template <class Draw>
NdDrawFacts LaneDrawFactsBase(const Draw& lean) {
  NdDrawFacts f;
  f.ok = true;  // an expansion always has a pipeline snapshot
  if (lean.type == uint8_t(CommandType::kDrawIndexedPrimitive)) {
    const auto* ib = lean.streams ? lean.streams->index_resource : nullptr;
    f.indexed = ib != nullptr;
    f.prim = lean.args[0];
    f.restart = lean.args[4] != 0;
    f.index32 = ib && (ib->flags & kIndex32Flag);
    f.start = lean.args[2];
    f.count = lean.args[3];
    f.base_vertex = int32_t(lean.args[1]);
  } else if (lean.type == uint8_t(CommandType::kDrawPrimitive)) {
    f.prim = lean.args[1];
  }
  f.host_list = f.prim == uint32_t(xenos::PrimitiveType::kTriangleList) ||
                f.prim == uint32_t(xenos::PrimitiveType::kQuadList) ||
                f.prim == uint32_t(xenos::PrimitiveType::kTriangleFan);
  return f;
}

template <class Draw>
quest_lane::LaneCoreKey LaneCoreKeyOf(const Draw& lean, uint32_t ctx) {
  quest_lane::LaneCoreKey k;
  k.targets_id = lean.targets->id;
  k.fixed_id = lean.fixed->id;
  k.material_id = lean.material->id;
  const bool indexed = lean.type == uint8_t(CommandType::kDrawIndexedPrimitive);
  const uint32_t prim = indexed ? lean.args[0] : lean.args[1];
  k.draw_word = quest_lane::LaneDrawWord(prim, lean.streams && lean.streams->index_resource,
                                         indexed && lean.args[4] != 0, !indexed);
  k.ctx = ctx;
  return k;
}

// Material facts (memo; a miss resolves through `find` = FindRegisteredShader).
template <class Draw, class FindShader>
const quest_lane::LaneMatFacts& LaneMaterialFacts(const Draw& lean, uint32_t registry_gen, FindShader&& find) {
  const quest_lane::LaneMatKey key{lean.material->id, registry_gen, 0};
  if (const quest_lane::LaneMatFacts* hit = g_lane_mat_memo.Find(key)) [[likely]] {
    ++g_lane_wc.mat_hit;
    return *hit;
  }
  ++g_lane_wc.mat_miss;
  const auto& material = *lean.material;
  const auto* vs = find(material.vertex_shader, ShaderStage::kVertex);
  const auto* ps = find(material.pixel_shader, ShaderStage::kPixel);
  const auto* decl = material.declaration_resource.get();
  quest_lane::LaneMatFacts m;
  m.vs = vs;
  m.ps = ps;
  m.decl = decl;
  m.decl_hash = decl ? decl->content_hash : 0;
  m.required_streams = !decl ? 0u : decl->maximum_stream >= 31 ? ~0u : (2u << decl->maximum_stream) - 1u;
  m.vs_hash = vs ? vs->hash : 0;
  m.ps_hash = ps ? ps->hash : 0;
  uint32_t flags = 0;
  if (ps && ps->water_surface) flags |= quest_lane::kMatWater;
  if (ps && ps->hash == kNdPs41Hash) flags |= quest_lane::kMatPs41 | quest_lane::kMatR4;
  if (ps && ps->hash == kNdGmPs9) flags |= quest_lane::kMatPs9;
  if (ps && NdFogCandidatePs(ps->hash)) flags |= quest_lane::kMatFogSet;
  if (ps && NdIsLightingShader(ps)) flags |= quest_lane::kMatLaContrib;
  if (vs && vs->used_texture_mask) flags |= quest_lane::kMatVsTex;
  if (!ps) flags |= quest_lane::kMatVsOnly;
  if (flags & (quest_lane::kMatPs41 | quest_lane::kMatR4 | quest_lane::kMatPs9 | quest_lane::kMatFogSet |
               quest_lane::kMatLaContrib))
    flags |= quest_lane::kMatPlanRole;
  m.flags = flags;
  return g_lane_mat_memo.Insert(key, m);
}

// Run-key facts from their inputs (NdFactsOf's own functions): the record's draw fields, the targets' descriptors,
// the material's declaration hash / strides, the fixed state, the two shader objects. `prim_xor` and the copied
// inputs exist for the input negative control only (0 / the record's own otherwise).
template <class Draw, class Shader, class Descriptors, class Strides, class Fixed>
quest_lane::LaneCoreFacts LaneCoreCompute(const Draw& lean, const Descriptors& descriptors, uint64_t decl_hash,
                                          const Strides& strides, const Fixed& fixed, const Shader* vs,
                                          const Shader* ps, uint32_t prim_xor = 0) {
  NdDrawFacts f = LaneDrawFactsBase(lean);
  f.prim ^= prim_xor;
  NdFactsShaders(f, vs, ps);
  NdFactsFamily(f, vs, ps);
  std::array<SurfaceDescriptor, kRenderTargetCount> colors;  // RT0-3 (descriptors: RT0-3, DS)
  for (uint32_t i = 0; i < kRenderTargetCount; ++i) colors[i] = descriptors[i];
  quest_lane::LaneCoreFacts c;
  c.target = NdFactsTargetHashOf(descriptors[kRenderTargetCount], colors);
  c.core = NdFactsCoreHashOf(decl_hash, strides, [](uint32_t stride) { return stride; }, fixed, f.vs_hash, f.ps_hash,
                             f.prim);
  c.family = f.family;
  c.refuse = f.refuse;
  c.afx_refuse = f.afx_refuse;
  return c;
}

// Run-key facts (memo; a miss computes them with LaneCoreCompute from the record's interns).
template <class Draw, class Shader>
const quest_lane::LaneCoreFacts& LaneCoreFactsOf(const Draw& lean, const quest_lane::LaneMatFacts& m,
                                                 const Shader* vs, const Shader* ps, uint32_t ctx) {
  const quest_lane::LaneCoreKey key = LaneCoreKeyOf(lean, ctx);
  if (const quest_lane::LaneCoreFacts* hit = g_lane_core_memo.Find(key)) [[likely]] {
    ++g_lane_wc.core_hit;
    return *hit;
  }
  ++g_lane_wc.core_miss;
  return g_lane_core_memo.Insert(key, LaneCoreCompute(lean, lean.targets->descriptors, m.decl_hash,
                                                      lean.material->strides, lean.fixed->state, vs, ps));
}

bool LaneCoreSame(const quest_lane::LaneCoreFacts& a, const quest_lane::LaneCoreFacts& b) {
  return a.target == b.target && a.core == b.core && a.family == b.family && a.refuse == b.refuse &&
         a.afx_refuse == b.afx_refuse;
}

// The lane's facts of `e` (NdFactsOf(e, false) + the lane's run-key facts `c` and `ref`) against the old way
// `old` (NdFactsOf(e), texset zeroed): NdFactsSame plus the memo's own family / refuse / afx_refuse.
bool LaneFactsMatch(NdDrawFacts lane, const quest_lane::LaneCoreFacts& c, uint32_t ref, const NdDrawFacts& old) {
  lane.target = c.target;
  lane.core = c.core;
  lane.ref = ref;
  return NdFactsSame(lane, old) && c.family == old.family && c.refuse == old.refuse && c.afx_refuse == old.afx_refuse;
}

// The check of one record (bit 4, check frames, before serving): the lane's facts against the old way, then the
// negative controls. True = the lane's hashes may be served. `rec` = the record (QuestLeanDraw), `vs` / `ps` = its
// material's shader objects (cur.mat).
template <class Command, class Draw, class Shader>
bool LaneFactsCheck(const Command& e, const LaneCur& cur, const Draw& rec, const Shader* vs, const Shader* ps) {
  const NdDrawFacts lane = NdFactsOf(e, false);
  NdDrawFacts old = NdFactsOf(e);
  old.texset = 0;  // (the lite facts never compute it; the A-full X link never reads it)
  ++g_lane_wc.fx_chk;
  const bool same = LaneFactsMatch(lane, cur.core, cur.ref, old);
  if (!same) {
    ++g_lane_wc.fx_bad;
    if (g_lane_w_bad_logs < 16) {
      ++g_lane_w_bad_logs;
      LaneLog(fmt::format(
          "lane fx BAD frame={} record={} target={:016X}/{:016X} core={:016X}/{:016X} ref={:X}/{:X} "
          "family={}/{} refuse={}/{} afx={}/{} (lane/old)",
          cur.frame, cur.record, cur.core.target, old.target, cur.core.core, old.core, cur.ref, old.ref,
          cur.core.family, old.family, cur.core.refuse, old.refuse, cur.core.afx_refuse, old.afx_refuse));
    }
  }
  if (g_lane_w_nc && same) [[unlikely]] {
    // Comparator control (the spec's): one derived field flipped.
    quest_lane::LaneCoreFacts flipped = cur.core;
    uint32_t ref = cur.ref;
    switch (g_lane_w_nc_rot++ % 4) {
      case 0: flipped.core ^= 1; break;
      case 1: flipped.target ^= 1; break;
      case 2: ref ^= 1; break;
      default: flipped.family ^= 4; break;
    }
    ++g_lane_wc.nc_inj;
    if (!LaneFactsMatch(lane, flipped, ref, old)) ++g_lane_wc.nc_caught;
    // Input control: the lane's computation from one perturbed input.
    const auto& descriptors = rec.targets->descriptors;
    const auto& strides = rec.material->strides;
    const auto& fixed = rec.fixed->state;
    quest_lane::LaneCoreFacts control;
    switch (g_lane_w_nci_rot++ % 5) {
      case 0: {
        auto s = strides;
        s[0] += 4;
        control = LaneCoreCompute(rec, descriptors, cur.mat.decl_hash, s, fixed, vs, ps);
        break;
      }
      case 1:
        control = LaneCoreCompute(rec, descriptors, cur.mat.decl_hash ^ 1, strides, fixed, vs, ps);
        break;
      case 2: {
        auto d = descriptors;
        d[0].format ^= 1;
        control = LaneCoreCompute(rec, d, cur.mat.decl_hash, strides, fixed, vs, ps);
        break;
      }
      case 3: {
        auto x = fixed;
        x.color_write_mask ^= 1;
        control = LaneCoreCompute(rec, descriptors, cur.mat.decl_hash, strides, x, vs, ps);
        break;
      }
      default:
        control = LaneCoreCompute(rec, descriptors, cur.mat.decl_hash, strides, fixed, vs, ps, 1u);
        break;
    }
    if (LaneCoreSame(control, cur.core)) {
      ++g_lane_wc.nci_vac;
    } else {
      ++g_lane_wc.nci_inj;
      if (!LaneFactsMatch(lane, control, cur.ref, old)) ++g_lane_wc.nci_caught;
    }
  }
  return same;
}
}  // namespace

// RenderWorkerMain, right after QuestLeanExpandRecord made `expanded` from record `index` of `carrier`'s span (bits
// 1 / 4 / 8: g_lane_w_rec): the record's lane facts, the mirror of the expansion's NdCmd-mask chain, the bit-4
// hand-over to NdAfWorkerWrite (lane_w_rec_), the bit-8 shadow writer's pre-state (lane_writer.inc LaneWriterPre).
void Gta4NativeGraphicsSystem::LaneWorkerExpanded(const NativeCommand& carrier, uint32_t index,
                                                  NativeCommand& expanded) {
  (void)expanded;  // the lane reads the record, never the expansion (plan section 3, lesson 1)
  LaneCur& cur = g_lane_cur;
  cur = LaneCur{};
  if (!g_lane_w_check && (g_lane_wc.records & kLaneSampleMask) == 0) [[unlikely]] cur.t0 = QcpuNowNs();
  ++g_lane_wc.records;
  const QuestLeanSpan& span = carrier.quest_lean_span;
  QuestLeanArena& arena = QuestLeanArenas()[span.slot];
  const uint32_t record = span.first + index;
  const QuestLeanDraw& lean = arena.draws[record];
  cur.valid = true;
  cur.lean = &lean;
  cur.frame = span.frame;
  cur.record = record;
  cur.id = uint64_t(span.frame) << 32 | record;
  // The expansion's chain (QuestLeanExpandRecord: masks only when the slot has them, withheld after a gap; record 0
  // starts a frame). The mirror is "known" once it saw a record 0 (a latch turned on mid-frame starts unknown).
  if (arena.nd_masks) {
    if (record == 0) g_lane_nd_known = true;
    const bool follows = record == 0 || g_lane_nd_next == cur.id;
    g_lane_nd_next = cur.id + 1;
    cur.masks = &arena.nd_masks[record];
    cur.rec_mask_flags = follows ? uint8_t(arena.nd_masks[record].flags) : uint8_t(0);
  }
  cur.chain_known = g_lane_nd_known || !arena.nd_masks;
  cur.topt = arena.topt_on;
  // A registry change (RegisterShader / DestroyShaderResources) clears both memos.
  const uint32_t gen = shader_registry_generation_.load(std::memory_order_relaxed);
  if (gen != g_lane_registry_seen) [[unlikely]] {
    g_lane_mat_memo.Clear();
    g_lane_core_memo.Clear();
    g_lane_registry_seen = gen;
  }
  if (!lean.targets || !lean.fixed || !lean.material || !lean.streams || !lean.targets->id || !lean.fixed->id ||
      !lean.material->id) [[unlikely]]
    return;  // (never for an expanded record)
  const auto find = [this](uint32_t handle, ShaderStage stage) { return FindRegisteredShader(handle, stage); };
  cur.mat = LaneMaterialFacts(lean, gen, find);
  cur.have_mat = true;
  // (Bit 1 too: the M2-0 census compares a member's run-key facts with its head's -- lane_m20.inc gate 4.)
  if (g_lane_w & (quest_lane::kBitFacts | quest_lane::kBitShadowWriter | quest_lane::kBitCensus)) {
    const NativeShader* vs = static_cast<const NativeShader*>(cur.mat.vs);
    const NativeShader* ps = static_cast<const NativeShader*>(cur.mat.ps);
    const uint32_t ctx =
        quest_lane::LaneCtxWord(g_nd_afx_dyn_m0.load(std::memory_order_relaxed), g_lane_w_ucp, g_lane_w_epoch);
    cur.core = LaneCoreFactsOf(lean, cur.mat, vs, ps, ctx);
    cur.have_core = true;
    const auto& fixed = lean.fixed->state;
    cur.ref = (fixed.stencil_reference & 0xFFu) | (fixed.back_stencil_reference & 0xFFu) << 8;
    // The guard: the worker's Set* state (what the expansion's snapshot copied) resolves the material's objects.
    const NativePipelineState& real = pipeline_state_;
    bool same = real.vertex_shader_resource == vs && real.pixel_shader_resource == ps &&
                (real.vertex_declaration_resource ? real.vertex_declaration_resource->content_hash : 0) ==
                    cur.mat.decl_hash;
    for (uint32_t stream = 0; same && stream < kVertexStreamCount; ++stream)
      same = real.vertex_streams[stream].stride == lean.material->strides[stream];
    cur.guard_ok = same;
  }
  if (g_lane_w & quest_lane::kBitFacts) {
    lane_w_served_ = false;
    if (cur.have_core && cur.guard_ok) [[likely]] lane_w_rec_ = &lean;
    else ++g_lane_w_guard;
  }
  if (g_lane_w & quest_lane::kBitShadowWriter) LaneWriterPre();
}

// The record part of LaneWorkerExpanded, for a G record the native path decides instead of expanding
// (quest/ndp/ndp.inc; gta4_quest_lane is exactly bit 2 on such a frame, so LaneWorkerExpanded never runs there): the
// same LaneCur fields from the same memos (the run-key facts through LaneCoreFactsOf with the same context word; the
// material's shader objects and declaration hash are the native path's own material memo's -- NdpMaterial, the same
// predicates and registry), and the NdCmd masks the expansion would
// carry: the producer's flags when the record follows the worker's mask chain (QuestLeanExpandRecord's
// nd_masks_next rule: record 0 or the next record; else withheld, flags 0). The guard is the admission's xcheck gate
// (the worker's Set* state resolves the material's objects), so the LaneCur is guard_ok. The chain itself is advanced
// by the caller only when the record is not expanded (NdpLiveAppend, as for C-1).
bool Gta4NativeGraphicsSystem::LaneRecordFill(const void* lean_draw, uint32_t frame, uint32_t record, uint32_t slot,
                                              const void* vs_obj, const void* ps_obj, uint64_t decl_hash,
                                              void* cur_out) {
  LaneCur& cur = *static_cast<LaneCur*>(cur_out);
  cur = LaneCur{};
  const QuestLeanDraw& lean = *static_cast<const QuestLeanDraw*>(lean_draw);
  if (!lean.targets || !lean.fixed || !lean.material || !lean.streams || !lean.targets->id || !lean.fixed->id ||
      !lean.material->id) [[unlikely]]
    return false;
  const uint32_t gen = shader_registry_generation_.load(std::memory_order_relaxed);
  if (gen != g_lane_registry_seen) [[unlikely]] {  // (as LaneWorkerExpanded: a registry change clears both memos)
    g_lane_mat_memo.Clear();
    g_lane_core_memo.Clear();
    g_lane_registry_seen = gen;
  }
  QuestLeanArena& arena = QuestLeanArenas()[slot];
  cur.valid = true;
  cur.lean = &lean;
  cur.frame = frame;
  cur.record = record;
  cur.id = uint64_t(frame) << 32 | record;
  if (arena.nd_masks) {
    const bool follows = record == 0 || (quest_lean_worker_ && quest_lean_worker_->nd_masks_next == cur.id);
    cur.masks = &arena.nd_masks[record];
    cur.rec_mask_flags = follows ? uint8_t(arena.nd_masks[record].flags) : uint8_t(0);
  }
  cur.chain_known = true;
  cur.topt = arena.topt_on;
  cur.mat.vs = vs_obj;
  cur.mat.ps = ps_obj;
  cur.mat.decl_hash = decl_hash;
  cur.have_mat = true;
  const NativeShader* vs = static_cast<const NativeShader*>(vs_obj);
  const NativeShader* ps = static_cast<const NativeShader*>(ps_obj);
  const uint32_t ctx =
      quest_lane::LaneCtxWord(g_nd_afx_dyn_m0.load(std::memory_order_relaxed), g_lane_w_ucp, g_lane_w_epoch);
  cur.core = LaneCoreFactsOf(lean, cur.mat, vs, ps, ctx);
  cur.have_core = true;
  const auto& fixed = lean.fixed->state;
  cur.ref = (fixed.stencil_reference & 0xFFu) | (fixed.back_stencil_reference & 0xFFu) << 8;
  cur.guard_ok = true;
  return true;
}

// NdAfWorkerWrite (bit 4, lane_w_rec_ set): the run-key hashes of `command` (the record's expansion) from the
// record's facts. On check frames the lane's facts are compared with the old way first and served only when equal.
bool Gta4NativeGraphicsSystem::LaneWorkerHashes(const NativeCommand& command, uint64_t& target, uint64_t& core,
                                                uint32_t& ref) {
  LaneCur& cur = g_lane_cur;
  if (!cur.valid || !cur.have_core || !cur.guard_ok || cur.lean != lane_w_rec_) [[unlikely]] return false;
  if (g_lane_w_check) [[unlikely]] {
    if (!cur.checked) {
      cur.checked = true;
      cur.check_ok = LaneFactsCheck(command, cur, *static_cast<const QuestLeanDraw*>(cur.lean),
                                    static_cast<const NativeShader*>(cur.mat.vs),
                                    static_cast<const NativeShader*>(cur.mat.ps));
    }
    if (!cur.check_ok) {
      ++g_lane_wc.fallback;
      return false;
    }
  }
  target = cur.core.target;
  core = cur.core.core;
  ref = cur.ref;
  lane_w_served_ = true;
  ++g_lane_wc.served;
  return true;
}
