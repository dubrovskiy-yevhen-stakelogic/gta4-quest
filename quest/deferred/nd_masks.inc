// R7 v2, phase V0: the constant-group masks and the run key every R7 v2 consumer shares.
// CPU only; nothing here changes what is recorded. Included by nd_common.inc (inside
// namespace rex::graphics::gta4_native, after NdMix), used by RegisterShader
// (graphics_system.cpp, NdShaderMasksOf / NdApplyShaderMasks), the census E6-V2
// (nd_census.inc) and the E9 run probe (nd_probe.inc).
//
// Masks:
//  * per shader (NativeShader::nd_read_groups / nd_dynamic_groups / nd_builtins /
//    nd_bda_loads): the 64-byte groups of the stage's own bank the stock modules read,
//    from AnalyzeSpirvConstantRange (native_spirv_constant_range.h) at registration;
//  * per command (NdCmd in graphics_system.h): the groups the lean producer's constant
//    apply found dirty and the groups whose bytes changed against the previous draw of the
//    device (lean_builder.inc QuestLeanSwapCopyChangedGroups), copied by the worker into the
//    expansion. Produced only while g_quest_nd_masks_wanted (NdMasksLatch: the census cvar
//    is non-zero, or E9 runs an A key) and only by the mode-2 lean producer (the default,
//    gta4_quest_lean 2); every other command has flags 0 ("nomask" in the census).
//
// Run keys (a draw "links" to the previous G-buffer draw of the same run):
//  * exact: same command-level target, same core (VS, PS, declaration, stream strides,
//    every fixed-function field but the stencil references, primitive type), same stencil
//    references, primitive restart and index size: the pipeline-equality key of the R0
//    census (mode exact), with the target taken from the command instead of the scope;
//  * A-vs M: same target and core (stencil reference may differ: a segment), both draws of an
//    admitted family (proxy below), the masks of both draws valid, booleans unchanged,
//    (vs_changed & VS read groups) inside M, same texture set and (ps_changed & PS read groups)
//    empty. M0 = {0,1,2} (c0..c11), M1 = {0,1,2,9,10,52};
//  * A-full M: as A-vs without the texture-set and PS conditions (PS record + NonUniform).
// Exactness of the link (why a linked member reads the head's bytes outside M): every
// member's changed groups are relative to the previous command, so by induction over the
// run no group outside M that the VS reads ever differs from the head's bank, nor any PS
// group the PS reads (A-vs); the read masks are supersets (native_spirv_constant_range.h),
// so a link can only be refused too often, never granted wrongly.
// Family proxy (until nd_spirv_member's prover exists): indexed host triangle list without
// primitive restart; VS and PS without an accepted override (their modules are not analysed;
// REFL: a modern-only override, NdOverrideStockable, refuses bits 0 / 1 but not A-full X, whose
// member pipelines exist only on the stock modules);
// VS reads neither VertexIndex nor InstanceIndex, samples no
// texture, and no dynamic (non-constant offset) read reaches M; PS does not read
// PrimitiveId. BDA leftovers do not refuse here (C1a removes them; the census reports them).
//
// A-full X (census V3 = step S1, E9b = step S2): the A-full link rule as the recorder will apply
// it, items 1-8:
//  1-3 as afull_m0 (target, core, family proxy M0, valid masks, booleans unchanged);
//  4   vs_changed & vs_read & ~M0 == 0;
//  5   ps_changed & ps_read & ~V_ps == 0, V_ps = the PS read groups when there are <= 2 of
//      them, else empty; a dynamic PS read into V_ps refuses the family;
//  6   equal shared rest (nd_af_shared.inc: the shared key without the index / sampler /
//      LOD-bias arrays; afull_xb: the shared BYTES outside those arrays, a looser variant);
//  7   equal descriptor page and copy;
//  8   no draw an occlusion query counts, no trace / temporal draw (isolated: alone).
// The record has R = 12 (c0..c11) + |L_ps| + |L_sh| registers: L_ps = the PS registers read
// inside V_ps, L_sh = the shared registers the VS or PS reads in [0x000, 0x208) (indices,
// samplers) and [0x2F0, 0x358) (LOD bias); R > kNdAfMaxRegs refuses. Register masks:
// NativeShader::nd_read_regs / nd_shared_regs (SpirvConstantRange::read_regs of the stock
// modules; all bits = unknown -> refused by the register limit).

namespace {

constexpr uint64_t kNdGroupsM[2] = {0x7ull, 0x7ull | 1ull << 9 | 1ull << 10 | 1ull << 52};
enum NdRunKey : uint8_t {
  kNdKeyExact,
  kNdKeyAvs0,
  kNdKeyAvs1,
  kNdKeyAfull0,
  kNdKeyAfull1,
  kNdKeyAfullX,   // A-full (shared rest by key)
  kNdKeyAfullXb,  // the same with the shared rest by bytes
  kNdKeyCount,
};
constexpr const char* kNdRunKeyNames[kNdKeyCount] = {"exact", "avs_m0", "avs_m1", "afull_m0",
                                                     "afull_m1", "afull_x", "afull_xb"};
constexpr bool NdKeyIsAfullX(uint32_t key) { return key == kNdKeyAfullX || key == kNdKeyAfullXb; }
// A-full record: c0..c11, the register limit (gta4_quest_nd_af_maxregs of the spec, a
// constant here until the recorder exists), the shared registers of L_sh (word 0 of
// nd_shared_regs: registers 0..32 = bytes 0x000..0x20F, 47..53 = 0x2F0..0x35F).
constexpr uint32_t kNdAfVsRegs = 12, kNdAfMaxRegs = 24;
constexpr uint64_t kNdLshMask = 0x1FFFFFFFFull | (0x7Full << 47);
enum NdAfxRefuse : uint8_t { kNdAfxOk, kNdAfxBase, kNdAfxPsDynVps, kNdAfxMaxRegs, kNdAfxCount };
constexpr const char* kNdAfxRefuseNames[kNdAfxCount] = {"ok", "base", "ps_dyn_vps", "maxregs"};
// Why a draw does not continue the run (NdRunLinkFail; census V3 'links' line).
enum NdLinkFail : uint8_t {
  kNdLinkOk,
  kNdLinkTarget,
  kNdLinkCore,
  kNdLinkExact,    // exact key: stencil ref / restart / index size
  kNdLinkFamily,
  kNdLinkMask,     // masks missing (nomask) or booleans changed
  kNdLinkVs,
  kNdLinkTexPs,    // A-vs: texture set or a read PS group changed
  kNdLinkPs,       // A-full X: a read PS group outside V_ps changed
  kNdLinkBetween,  // A-full X: an isolated draw (query / trace / temporal)
  kNdLinkPage,
  kNdLinkShared,
  kNdLinkBreak,    // census: a breaking command / non-G-buffer draw / frame end (not a link test)
  kNdLinkCount,
};
constexpr const char* kNdLinkFailNames[kNdLinkCount] = {
    "ok", "target", "core", "exact", "family", "mask", "vs", "tex_ps", "ps", "between", "page",
    "shared", "break"};
// NdCmd::flags (graphics_system.h; checked by static_assert in NdCensusV2Begin).
constexpr uint8_t kNdMaskValid = 1, kNdMaskBoolChanged = 2, kNdMaskBoolDirty = 4;
// SpirvConstantRange::kBuiltin*.
constexpr uint8_t kNdBuiltinVertexOrInstance = 3, kNdBuiltinPrimitiveId = 4;

// Family refusal reasons (first that applies), census counters.
enum NdRefuse : uint8_t {
  kNdRefuseNone,
  kNdRefuseNotIndexed,
  kNdRefuseNotList,
  kNdRefuseRestart,
  kNdRefuseOverride,
  kNdRefuseVidx,
  kNdRefuseVsTexture,
  kNdRefusePrimId,
  kNdRefuseDynM0,  // a dynamic VS read reaches M0 (family closed for both M)
  kNdRefuseDynM1,  // reaches M1 only (open for M0)
  kNdRefuseCount,
};
constexpr const char* kNdRefuseNames[kNdRefuseCount] = {
    "ok", "notindexed", "notlist", "restart", "override", "vidx", "vstex", "primid", "dyn_m0",
    "dyn_m1"};

// What the registration pass found in one stage's modules.
struct NdShaderMasks {
  uint64_t read = 0, dynamic = 0;
  uint32_t bda_loads = 0;
  uint8_t builtins = 0;
  std::array<uint64_t, 4> regs{};         // own bank, per register (census V3)
  std::array<uint64_t, 2> shared_regs{};  // shared bank registers 0..127
  void Merge(const NdShaderMasks& other) {
    read |= other.read;
    dynamic |= other.dynamic;
    builtins |= other.builtins;
    for (size_t i = 0; i < regs.size(); ++i) regs[i] |= other.regs[i];
    for (size_t i = 0; i < shared_regs.size(); ++i) shared_regs[i] |= other.shared_regs[i];
  }
};

NdShaderMasks NdShaderMasksOf(const SpirvConstantRange& range, uint32_t bank) {
  NdShaderMasks masks;
  masks.read = range.read_groups[bank];
  masks.dynamic = range.dynamic_groups[bank];
  masks.builtins = range.builtins;
  masks.regs = range.read_regs[bank];
  masks.shared_regs = {range.read_regs[2][0], range.read_regs[2][1]};
  // The masks describe the STOCK modules' BDA offsets, but the device runs the final modules,
  // where the UBO rewrite (native_spirv_ubo_constants.h) clamps a run-time register index
  // that is not below the block length to the block's last register (c255 VS, c223 PS). A
  // dynamic offset that may be negative (unsigned: huge) or reach past the bank therefore
  // also reads the last register: its group joins both masks (else a change of c252..c255 /
  // c220..c223 could be missed by a link; the masks must stay supersets).
  if (bank < 2) {
    const uint32_t bank_bytes = bank == 0 ? kVertexConstantsSize : kPixelConstantsSize;
    const uint32_t last_group = std::min<uint32_t>((bank_bytes - 16) / 64, 63);
    const uint64_t beyond = last_group >= 63 ? 0 : ~0ull << (last_group + 1);
    if (range.dynamic_negative[bank] || (masks.dynamic & beyond)) {
      masks.read |= uint64_t(1) << last_group;
      masks.dynamic |= uint64_t(1) << last_group;
      const uint32_t last_reg = std::min<uint32_t>((bank_bytes - 16) / 16, 255);
      masks.regs[last_reg >> 6] |= uint64_t(1) << (last_reg & 63);
    }
    // R7 v2 A-full S10: the stereo patch (quest_stereo::PatchEyeCameraPosition, after this
    // analysis) turns every c15 load of the stage's own bank into c15 + c12 * k: the final module
    // reads c12 too (same group 3). The record list L (NdAfRecordList) must carry it (S10
    // nd_af_member_spv.h NdAfApplyList refused such families "list: ps c12 not in L").
    if (masks.regs[0] & (uint64_t(1) << 15)) masks.regs[0] |= uint64_t(1) << 12;
  }
  return masks;
}

template <typename Shader>
void NdApplyShaderMasks(Shader& shader, const NdShaderMasks& masks) {
  shader.nd_read_groups = masks.read;
  shader.nd_dynamic_groups = masks.dynamic;
  shader.nd_builtins = masks.builtins;
  shader.nd_bda_loads = masks.bda_loads;
  shader.nd_read_regs = masks.regs;
  shader.nd_shared_regs = masks.shared_regs;
}

// Registers of a 256-bit register mask inside the 64-byte groups of `groups`.
inline uint32_t NdRegsInGroups(const std::array<uint64_t, 4>& regs, uint64_t groups) {
  uint32_t n = 0;
  for (uint64_t g = groups; g; g &= g - 1) {
    const uint32_t group = uint32_t(__builtin_ctzll(g));
    n += uint32_t(__builtin_popcountll((regs[group >> 4] >> ((group & 15) * 4)) & 0xFull));
  }
  return n;
}

// The E9 probe's request for masks (nd_probe.inc NdE9Latch sets it before NdMasksLatch).
bool g_nd_masks_e9 = false;

// SH3 (nd_af_shadow.inc NdAfShLatch, every recorded frame, from gta4_quest_nd_sh bit 8): a VS WITHOUT PS
// whose dynamic vertex read can reach c0..c11 (family proxy
// dyn_m0: shadowzdir_vs0 reads its cascade matrix as c[208 + min(a0, 47)], a0 from FClamp(-256, 255), so
// the analyzer's lower bound is c0) is still A-full X (family bit 2): its member VS redirects those reads
// to the record (nd_spirv_member.h NdAfPlanOptions::redirect_dynamic_m0, exact for every index), and the
// link's item 4 compares every group the dynamic read can reach (vs_read covers the whole range). Off
// (the default): the rule, dyn_m0 is no A-full X draw. Read relaxed by the recorder and the render worker
// (NdAfWorkerWrite): a frame where the two disagree only loses links / window placements.
std::atomic<bool> g_nd_afx_dyn_m0{false};

// REFL override fix: true when `shader` has no native override candidate (assets/shader_overrides,
// RegisterShader: override_entry), or one that only the Modern-shaders toggle selects --
// ResolveModernShaderSelection drops a candidate whose ModernShaderFamily is modern (AllowModernShader:
// settings.enabled; motion blur excepted, always on), and GetOrCreateDrawPipeline forces only
// QuestEdgeBlurComposite / the temporal 0xF6AE composite (excepted here). The 284 forward-fog PS
// replacements (forward_fog/*, kFog: gta_default_ps0/4/5/7/8, the reflection captures' PSs ...) are such
// candidates: with gta4_modern_shaders off (the default) every pipeline of theirs uses the STOCK modules,
// which is what the A-full X family is built from.
// Static per shader (no frame setting is read): a pipeline that did select the override is refused by its
// module identity (nd_af_member.inc NdAfMemberPipelineInfo: vs-module / ps-module -> no member pipeline,
// its runs never open), and nd_af_refl.inc admits no reflection scope on a frame whose settings may select
// one (no_admit=modern).
template <typename Shader>
bool NdOverrideStockable(const Shader* shader) {
  if (!shader || !shader->override_entry) return true;
  const uint64_t hash = shader->hash;
  if (QuestEdgeBlurComposite(hash)) return false;
  const ModernShaderFamily family = ClassifyModernShader(hash);
  return IsModernShader(family) && family != ModernShaderFamily::kMotionBlur;
}

// NdLatch, every recorded frame: the lean producer computes the NdCmd masks while wanted.
void NdMasksLatch(bool census) {
  g_quest_nd_masks_wanted.store(census || g_nd_masks_e9 ? 1u : 0u, std::memory_order_relaxed);
}

// Everything a run key needs from one draw command, read from the command alone (no
// target resolution, no recording), so the E9 probe can look ahead of the recorder.
struct NdDrawFacts {
  bool ok = false;        // a draw with pipeline state
  bool indexed = false;
  bool host_list = false; // host triangle list (guest list, quad list or fan expanded)
  bool restart = false;
  bool index32 = false;
  uint32_t prim = 0xFFFFFFFFu;
  uint32_t start = 0, count = 0;
  int32_t base_vertex = 0;
  uint64_t target = 0;    // render target + depth descriptors of the pipeline state
  uint64_t core = 0;      // shaders, declaration, strides, fixed state without refs, prim
  uint32_t ref = 0;       // front | back << 8 stencil references
  uint64_t texset = 0;
  uint64_t vs_hash = 0, ps_hash = 0;
  uint64_t vs_read = ~0ull, ps_read = ~0ull;
  uint64_t vs_changed = 0, ps_changed = 0, vs_dirty = 0, ps_dirty = 0;
  uint8_t mask_flags = 0;
  uint8_t family = 0;     // bit m: admitted for M variant m; bit 2: A-full X
  uint8_t refuse = kNdRefuseNone;
  // A-full X (header comment).
  uint64_t ps_dynamic = 0;
  uint64_t v_ps = 0;               // PS groups carried in the record
  uint8_t l_ps = 0, l_sh = 0, regs = 0;  // record registers: R = regs = 12 + l_ps + l_sh
  uint8_t afx_refuse = kNdAfxBase; // kNdAfxOk: family bit 2
  bool isolated = false;           // item 8 (trace / temporal; the census adds queries)
  uint64_t page = 0;               // descriptor_page << 32 | descriptor_copy (item 7)
  uint64_t shared_rest = 0, shared_bytes_rest = 0;  // item 6, set by the caller (0 unknown)
};

template <typename Fixed>
uint64_t NdFixedHashWithoutRefs(uint64_t h, const Fixed& f) {
  // Every field of NativeFixedFunctionState except stencil_reference and
  // back_stencil_reference (dynamic state: a segment boundary).
  for (uint32_t v : {f.depth_enable, f.depth_function, f.depth_write_enable, f.depth_clamp_enable,
                     f.clip_control, f.user_clip_plane_enable_mask, f.clip_plane_bits[0],
                     f.clip_plane_bits[1], f.clip_plane_bits[2], f.clip_plane_bits[3],
                     f.negative_one_to_one_clip_space, f.cull_mode, f.polygon_mode, f.blend_enable,
                     f.blend_controls[0], f.blend_controls[1], f.blend_controls[2],
                     f.blend_controls[3], f.source_blend, f.destination_blend, f.blend_operation,
                     f.source_blend_alpha, f.destination_blend_alpha, f.blend_operation_alpha,
                     std::bit_cast<uint32_t>(f.blend_constants[0]),
                     std::bit_cast<uint32_t>(f.blend_constants[1]),
                     std::bit_cast<uint32_t>(f.blend_constants[2]),
                     std::bit_cast<uint32_t>(f.blend_constants[3]), f.alpha_test_enable,
                     f.alpha_function, std::bit_cast<uint32_t>(f.alpha_reference),
                     f.alpha_to_mask_enable, f.alpha_to_mask, f.stencil_enable, f.two_sided_stencil,
                     f.stencil_fail, f.stencil_depth_fail, f.stencil_pass, f.stencil_function,
                     f.stencil_mask, f.stencil_write_mask, f.back_stencil_mask,
                     f.back_stencil_write_mask, f.ccw_stencil_fail, f.ccw_stencil_depth_fail,
                     f.ccw_stencil_pass, f.ccw_stencil_function, f.scissor_enable,
                     f.slope_scaled_depth_bias_bits, f.depth_bias_bits,
                     uint32_t(f.depth_bias_enable) | uint32_t(f.depth_bias_representable) << 1,
                     f.color_write_mask, f.sample_mask, f.viewport_bits[0], f.viewport_bits[1],
                     f.viewport_bits[2], f.viewport_bits[3], f.viewport_bits[4], f.viewport_bits[5],
                     uint32_t(f.scissor[0]), uint32_t(f.scissor[1]), uint32_t(f.scissor[2]),
                     uint32_t(f.scissor[3])})
    h = NdMix(h, v);
  return h;
}

// (nd_af_lite.inc): the run key's target and core hashes of NdFactsOf, moved here unchanged so the lite facts
// (gta4_quest_nd_runs_lean bits 128 / 256) compute the very same values (on a memo miss) as NdFactsOf.
// `state` = *command.pipeline_state, `prim` = NdDrawFacts::prim.
// quest/lane/lane_facts.inc: the two hashes from their inputs alone, so a lean record's interns (targets
// descriptors, material strides / declaration, fixed state) hash through the very same code.
template <typename Surface, typename Colors>
uint64_t NdFactsTargetHashOf(const Surface& depth_stencil, const Colors& render_targets) {
  uint64_t target = NdMix(0x7A2, uint64_t(depth_stencil.handle) << 32 | depth_stencil.format);
  for (const auto& rt : render_targets) target = NdMix(target, uint64_t(rt.handle) << 32 | rt.format);
  return target;
}
template <typename Streams, typename StrideOf, typename Fixed>
uint64_t NdFactsCoreHashOf(uint64_t declaration_hash, const Streams& streams, StrideOf stride_of, const Fixed& fixed,
                           uint64_t vs_hash, uint64_t ps_hash, uint32_t prim) {
  uint64_t core = NdMix(0xC0E, vs_hash);
  core = NdMix(core, ps_hash);
  core = NdMix(core, declaration_hash);
  for (const auto& stream : streams) core = NdMix(core, stride_of(stream));
  core = NdFixedHashWithoutRefs(core, fixed);
  return NdMix(core, prim);
}
template <typename State>
uint64_t NdFactsTargetHash(const State& state) {
  return NdFactsTargetHashOf(state.depth_stencil, state.render_targets);
}
template <typename State, typename Fixed>
uint64_t NdFactsCoreHash(const State& state, const Fixed& fixed, uint64_t vs_hash, uint64_t ps_hash, uint32_t prim) {
  return NdFactsCoreHashOf(
      state.vertex_declaration_resource ? state.vertex_declaration_resource->content_hash : 0, state.vertex_streams,
      [](const auto& stream) { return stream.stride; }, fixed, vs_hash, ps_hash, prim);
}

// NdDrawFacts::isolated (item 8). Its own function: temporal_scene_binding is written by the RECORDER
// (PrepareTemporalFrame) after the render worker computed its facts, so the worker's copy of the facts
// (gta4_quest_r112 bit 8, nd_af_lite.inc) takes this again on the recorder.
template <typename Command>
bool NdFactsIsolatedOf(const Command& command) {
  return command.temporal_scene_binding || command.temporal_instance || command.fire_trace ||
         command.bulb_trace || command.phone_trace || command.tv_trace;
}

// (nd_af_lean.h bit 8): `hashes` false skips target, core, ref and texset (the run key's hashes, most of the cost);
// everything else -- the family bits, V_ps, the record registers, the draw fields -- is computed exactly as with
// them (none of it reads a hash).
// quest/lane/lane_facts.inc, lane_writer.inc: NdFactsOf's shader identity fields and its family / refusal / A-full
// X tail as functions of the two shader objects (and of the draw fields set before), so a lean record's facts are
// computed by the same code as a command's. NdFactsOf calls both at their old places.
template <typename Shader>
void NdFactsShaders(NdDrawFacts& f, const Shader* vs, const Shader* ps) {
  f.vs_hash = vs ? vs->hash : 0;
  f.ps_hash = ps ? ps->hash : 0;
  f.vs_read = vs ? vs->nd_read_groups : ~0ull;
  f.ps_read = ps ? ps->nd_read_groups : 0;  // no PS: nothing read
}
template <typename Shader>
void NdFactsFamily(NdDrawFacts& f, const Shader* vs, const Shader* ps);

template <typename Command>
NdDrawFacts NdFactsOf(const Command& command, bool hashes = true) {
  NdDrawFacts f;
  const auto* state = command.pipeline_state.get();
  if (!state) return f;
  f.ok = true;
  const auto* vs = state->vertex_shader_resource;
  const auto* ps = state->pixel_shader_resource;
  NdFactsShaders(f, vs, ps);
  if (command.type == CommandType::kDrawIndexedPrimitive &&
      command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
    DrawIndexedPrimitiveCommand draw{};
    std::memcpy(&draw, command.bytes.data(), sizeof(draw));
    f.indexed = command.index_buffer != nullptr;
    f.prim = draw.primitive_type;
    f.restart = draw.primitive_restart_enabled != 0;
    f.index32 = command.index_buffer && (command.index_buffer->flags & kIndex32Flag);
    f.start = draw.start_index;
    f.count = draw.index_count;
    f.base_vertex = draw.base_vertex;
  } else if (command.type == CommandType::kDrawPrimitive &&
             command.bytes.size() >= sizeof(DrawPrimitiveCommand)) {
    DrawPrimitiveCommand draw{};
    std::memcpy(&draw, command.bytes.data(), sizeof(draw));
    f.prim = draw.primitive_type;
  } else if (command.type == CommandType::kDrawPrimitiveUp &&
             command.bytes.size() >= sizeof(DrawPrimitiveUpCommand)) {
    DrawPrimitiveUpCommand draw{};
    std::memcpy(&draw, command.bytes.data(), sizeof(draw));
    f.prim = draw.primitive_type;
  }
  f.host_list = f.prim == uint32_t(xenos::PrimitiveType::kTriangleList) ||
                f.prim == uint32_t(xenos::PrimitiveType::kQuadList) ||
                f.prim == uint32_t(xenos::PrimitiveType::kTriangleFan);
  if (hashes) {
    f.target = NdFactsTargetHash(*state);
    f.core = NdFactsCoreHash(*state, command.fixed_function_state, f.vs_hash, f.ps_hash, f.prim);
    const auto& fixed = command.fixed_function_state;
    f.ref = (fixed.stencil_reference & 0xFFu) | (fixed.back_stencil_reference & 0xFFu) << 8;
    if (command.quest_draw_key.texset) {
      f.texset = NdMix(0x7E5, command.quest_draw_key.texset);
    } else {
      uint64_t texset = NdMix(0x7E6, command.used_texture_mask);
      for (uint32_t stage = 0; stage < kTextureStageCount; ++stage) {
        if (!(command.used_texture_mask & (1u << stage))) continue;
        const auto& texture = command.textures[stage];
        texset = NdMix(texset, texture ? uint64_t(texture->handle) << 32 ^ texture->generation : 0);
        const auto& fetch = command.texture_fetches[stage];
        for (uint32_t word : {fetch.dword_0, fetch.dword_1, fetch.dword_2, fetch.dword_3,
                              fetch.dword_4, fetch.dword_5})
          texset = NdMix(texset, word);
      }
      f.texset = texset;
    }
  }  // hashes
  f.mask_flags = command.nd_cmd.flags;
  if (f.mask_flags & kNdMaskValid) {
    f.vs_changed = command.nd_cmd.vs_changed;
    f.ps_changed = command.nd_cmd.ps_changed;
    f.vs_dirty = command.nd_cmd.vs_dirty;
    f.ps_dirty = command.nd_cmd.ps_dirty;
  }
  NdFactsFamily(f, vs, ps);
  f.isolated = NdFactsIsolatedOf(command);
  f.page = uint64_t(command.descriptor_page) << 32 | uint32_t(command.descriptor_copy);
  return f;
}

// NdFactsOf's tail, moved here unchanged: reads f.indexed / host_list / restart / ps_read (set before).
template <typename Shader>
void NdFactsFamily(NdDrawFacts& f, const Shader* vs, const Shader* ps) {
  // Family proxy (header comment).
  // REFL override fix (NdOverrideStockable): a modern-only override passes on to the later checks; a
  // draw it is the only refusal of stays out of bits 0 / 1 (the A-vs / A-full M census keys, whose draws
  // keep their own -- possibly overriding -- pipeline) and is A-full X (bit 2) only (refuse stays
  // "override"): every bit-2 draw is drawn by a member pipeline, and those exist only on stock modules.
  const bool any_override = !vs || vs->override_entry || (ps && ps->override_entry);
  const bool stockable = vs && NdOverrideStockable(vs) && NdOverrideStockable(ps);
  bool afx_override = false;
  if (!f.indexed) f.refuse = kNdRefuseNotIndexed;
  else if (!f.host_list) f.refuse = kNdRefuseNotList;
  else if (f.restart) f.refuse = kNdRefuseRestart;
  else if (any_override && !stockable) f.refuse = kNdRefuseOverride;
  else if (vs->uses_vertex_index || (vs->nd_builtins & kNdBuiltinVertexOrInstance))
    f.refuse = kNdRefuseVidx;
  else if (vs->used_texture_mask) f.refuse = kNdRefuseVsTexture;
  else if (ps && (ps->nd_builtins & kNdBuiltinPrimitiveId)) f.refuse = kNdRefusePrimId;
  else if (vs->nd_dynamic_groups & kNdGroupsM[0]) f.refuse = kNdRefuseDynM0;
  if (f.refuse == kNdRefuseNone && any_override) {
    f.refuse = kNdRefuseOverride;  // (stockable: only A-full X below)
    afx_override = true;
  } else if (f.refuse == kNdRefuseNone) {
    f.family = 1u;
    if (vs->nd_dynamic_groups & kNdGroupsM[1]) f.refuse = kNdRefuseDynM1;
    else f.family |= 2u;
  }
  // A-full X (header comment): V_ps, the record registers, the family bit 2.
  f.ps_dynamic = ps ? ps->nd_dynamic_groups : 0;
  f.v_ps = __builtin_popcountll(f.ps_read) <= 2 ? f.ps_read : 0;
  if (ps) f.l_ps = uint8_t(std::min<uint32_t>(NdRegsInGroups(ps->nd_read_regs, f.v_ps), 255));
  if (vs) {
    const uint64_t shared = (vs->nd_shared_regs[0] | (ps ? ps->nd_shared_regs[0] : 0)) & kNdLshMask;
    f.l_sh = uint8_t(__builtin_popcountll(shared));
  }
  f.regs = uint8_t(std::min<uint32_t>(kNdAfVsRegs + f.l_ps + f.l_sh, 255));
  // dyn_m0 of a VS-only draw is A-full X under g_nd_afx_dyn_m0 (above); every other refusal stays.
  const bool afx_base = (f.family & 1u) || afx_override ||
                        (f.refuse == kNdRefuseDynM0 && !ps && g_nd_afx_dyn_m0.load(std::memory_order_relaxed));
  if (!afx_base) f.afx_refuse = kNdAfxBase;
  else if (f.ps_dynamic & f.v_ps) f.afx_refuse = kNdAfxPsDynVps;
  else if (f.regs > kNdAfMaxRegs) f.afx_refuse = kNdAfxMaxRegs;
  else f.afx_refuse = kNdAfxOk;
  if (f.afx_refuse == kNdAfxOk) f.family |= 4u;
}

// Why `cur` does not continue the run whose previous member is `last`, under `key`
// (kNdLinkOk: it does).
uint8_t NdRunLinkFail(const NdDrawFacts& last, const NdDrawFacts& cur, uint32_t key) {
  if (!last.ok || !cur.ok || last.target != cur.target) return kNdLinkTarget;
  if (last.core != cur.core) return kNdLinkCore;
  if (key == kNdKeyExact)
    return last.ref == cur.ref && last.restart == cur.restart && last.index32 == cur.index32 &&
                   last.indexed == cur.indexed
               ? kNdLinkOk
               : kNdLinkExact;
  const bool afx = NdKeyIsAfullX(key);
  const uint32_t m = key == kNdKeyAvs1 || key == kNdKeyAfull1 ? 1u : 0u;
  if (!(last.family & cur.family & (afx ? 4u : 1u << m))) return kNdLinkFamily;
  // cur's changed groups are relative to the device's previous LEAN record, which is `last`
  // only when `last` is a lean command with masks too: an old-path draw in between (nomask,
  // its bank built by the old path) would make `last`'s bank differ from that record's.
  if (!(last.mask_flags & kNdMaskValid)) return kNdLinkMask;
  if (!(cur.mask_flags & kNdMaskValid) || (cur.mask_flags & kNdMaskBoolChanged)) return kNdLinkMask;
  if (cur.vs_changed & cur.vs_read & ~kNdGroupsM[m]) return kNdLinkVs;
  if (key == kNdKeyAvs0 || key == kNdKeyAvs1)
    return last.texset == cur.texset && !(cur.ps_changed & cur.ps_read) ? kNdLinkOk : kNdLinkTexPs;
  if (!afx) return kNdLinkOk;
  // A-full X items 5-8 (equal cores: the same PS, so the same V_ps).
  if (cur.ps_changed & cur.ps_read & ~cur.v_ps) return kNdLinkPs;
  if (last.isolated || cur.isolated) return kNdLinkBetween;
  if (last.page != cur.page) return kNdLinkPage;
  const uint64_t a = key == kNdKeyAfullX ? last.shared_rest : last.shared_bytes_rest;
  const uint64_t b = key == kNdKeyAfullX ? cur.shared_rest : cur.shared_bytes_rest;
  return a && a == b ? kNdLinkOk : kNdLinkShared;
}

// Does `cur` continue the run whose previous member is `last`, under `key`?
bool NdRunLinks(const NdDrawFacts& last, const NdDrawFacts& cur, uint32_t key) {
  return NdRunLinkFail(last, cur, key) == kNdLinkOk;
}

}  // namespace
