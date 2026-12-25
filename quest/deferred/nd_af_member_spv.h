// R7 v2 A-full, step S10: the SPIR-V side of the runtime member pipelines.
//  * NdAfBuildFamily: one (VS, PS) family from the device's FINAL modules (after the UBO rewrite,
//    the stereo patch and C1a: what the stock pipelines use) and the worker's record list L
//    (nd_af_runs_plan.h NdAfRecordList, the order the render worker writes the window records
//    in): the prover (nd_spirv_member.h NdAfAnalyze / NdAfPlan), then the family's slot map is
//    taken FROM THE WORKER'S LIST (S9 deviation 4: L of the masks; the module must read its
//    record registers at the slots the worker writes), checked to cover every register the
//    modules must take from the record, the VS / PS rewrites (early and late PS), the stereo
//    audit of the VS and the NonUniform gate. Refusals keep the family on the old path.
//    VS-SLIM (NdAfFamilyInput::vs_slim, cvar gta4_quest_nd_af_vs_slim): the member VS in the
//    record layout form (nd_spirv_member.h), kept only when NdAfProveVsSlim proves it; otherwise
//    the flat member VS (slim_fallback, slim_detail). The PS modules do not change.
//  * NdAfStoreVs: the O-VS "vertex-store" variant of a final VS (stock or member). Transform
//    feedback is not available, so at every return of the entry function the module appends
//    its outputs to a buffer through a PhysicalStorageBuffer pointer baked in as a constant:
//      v    = min(gl_VertexIndex, vertices - 1)               (the draw's vertex index)
//      s    = min(atomicAdd(counter[v], 1), slots - 1)        (one record per VS invocation:
//                                                               both eyes, repeated shading)
//      rec[(v * slots + s) * W + w] = word w of the canonical record
//    The canonical record is the same for the stock and the member VS of a family: Position
//    (4 words), then every user Output in ascending Location (all words, bit for bit), then one
//    word for `k`: the member VS stores nd_k there (its Output at `k_location`, kept out of the
//    list), the stock VS stores nothing (the buffer is zero-filled). The pipeline that uses it
//    has no fragment stage (nd_af_member.inc). Needs
//    vertexPipelineStoresAndAtomics and shaderInt64 (the SDK requires both for the native
//    shaders) and adds the capabilities Int64 / PhysicalStorageBufferAddresses, the extension
//    SPV_KHR_physical_storage_buffer and the addressing model PhysicalStorageBuffer64.
//    No branch is added (Adreno PSB phi lesson, memory adreno-psb-phi-link-bug): the clamps are
//    OpSelect.
//    PARK (spec.park): the store buffers stay all zero with the store pipelines in RASTERIZER
//    DISCARD inside the binned G-buffer
//    scope: a discarded primitive is visible in no bin, so the tiler never runs the full VS in a
//    bin pass and the binning-pass VS (position only) does not store. With `park` the store VS,
//    after its record stores, overwrites Position with a point that depends only on the vertex
//    index -- a 64 x 64 grid in a park_ndc wide square around NDC (0, 0), z 0.5, w 1:
//      h = v * 0x9E3779B1, x = ((h >> 20) & 63) - 31.5, y = (h >> 26) - 31.5, scaled
//    -- so its primitives are rasterized (visible in a bin: the VS runs there) while the
//    pipeline writes nothing (no fragment stage, colour write mask 0, depth / stencil test and
//    writes off, cull none: nd_af_member.inc). The stock and the member store VS get the SAME
//    parked positions (index only): the same primitives are visible, the same vertices run, the
//    comparison stays symmetric. The record keeps the VS's own Position (stored before).
//    Every ClipDistance / CullDistance output is set to zero as well (the stock modules write
//    gl_ClipDistance[0]: a user clip plane would clip the parked point). Not in the record (as
//    before: O-VS compares Position and the Location outputs).
// Host test: quest/deferred/tests/nd_af_member_tests.cpp (run_af_member_tests.sh, spirv-val); the
// store variants on a PC GPU inside a rendering scope: nd_af_ovs_gpu.cpp (run_af_ovs_gpu.sh).
//
// Include at global scope (nd_spirv_audit.h is global, nd_spirv_member*.h open their own
// namespace), as graphics_system.cpp does for nd_spirv_clean.h.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "deferred/nd_spirv_audit.h"
#include "deferred/nd_spirv_member_ps.h"

namespace rex::graphics::gta4_native {

// Why a family is refused (runtime counters, logs). kNdAfFamProver: see `refuse` bits.
enum NdAfFamilyWhy : uint8_t {
  kNdAfFamOk,
  kNdAfFamWords,       // the final module words were not kept (gta4_quest_nd_af_layout at launch)
  kNdAfFamProver,      // NdAfRefuse bits of the prover / plan
  kNdAfFamVps,         // the prover's V_ps is not the facts' V_ps (the worker's list)
  kNdAfFamList,        // a register the module must take from the record is not in L
  kNdAfFamRegs,        // |L| > maxregs
  kNdAfFamLate,        // the late PS is refused or reads other record registers
  kNdAfFamRewrite,     // NdAfRewriteVs / Ps refused
  kNdAfFamStereo,      // the stereo audit of the member VS sees another decision
  kNdAfFamNonUniform,  // the PS needs NonUniform, the device feature is off (gta4_quest_nd_nonuniform)
  kNdAfFamOverride,    // an override shader (no member modules)
  kNdAfFamModule,      // vkCreateShaderModule failed (runtime)
  kNdAfFamMask,        // not in gta4_quest_nd_runs_family (runtime)
  kNdAfFamCount
};
inline const char* NdAfFamilyWhyName(uint32_t why) {
  static const char* const kNames[kNdAfFamCount] = {
      "ok",   "words", "prover", "v_ps",      "list",     "maxregs", "late",
      "rewrite", "stereo", "nonuniform_off", "override", "module", "family_mask"};
  return why < kNdAfFamCount ? kNames[why] : "?";
}

struct NdAfFamilyInput {
  const std::vector<uint32_t>* vs = nullptr;     // final VS
  const std::vector<uint32_t>* ps[2] = {};       // final PS early / late (null: none)
  NdAfBankMasks vs_masks, ps_masks;
  std::vector<NdAfSlot> list;                    // the worker's record list L
  uint64_t v_ps = 0;                             // NdDrawFacts::v_ps (the list's V_ps)
  bool nonuniform = false;                       // the device feature is enabled
  uint32_t max_registers = kNdAfMaxRegsDefault;
  bool redirect_dynamic_m0 = false;              // SH3 (NdAfPlanOptions): redirect, not refuse, dyn_m0
  bool vs_slim = false;                          // VS-SLIM (nd_spirv_member.h): the record layout form of
                                                 // the member VS, proven by NdAfProveVsSlim (else flat)
};

struct NdAfFamilyOutput {
  uint8_t why = kNdAfFamOk;
  uint32_t refuse = 0;                           // NdAfRefuse bits (kNdAfFamProver / Rewrite)
  std::string detail;
  NdAfFamily family;
  std::vector<uint32_t> vs;                      // member VS
  std::vector<uint32_t> ps[2];                   // member PS early / late (empty: the stock one)
  bool ps_rewritten = false;
  uint32_t nonuniform_decorations = 0;
  uint32_t vs_chains = 0, ps_chains = 0;
  // VS-SLIM: the member VS is the slim form (family.vs_slim); slim_fallback: asked for, but the
  // slim rewrite was refused or not proven (slim_detail) -- the flat member VS is used.
  bool vs_slim = false, slim_fallback = false;
  std::string slim_detail;
};

// The family's slot map from the worker's list. False: a register the modules must take from
// the record (VS c0..c11; PS constant reads inside V_ps; PS shared reads in the L_sh ranges) is
// not in `list`, or the list does not start with c0..c11. Registers of the list a module does
// not read are slots nobody reads (harmless).
inline bool NdAfApplyList(NdAfFamily& f, const std::vector<NdAfSlot>& list,
                          const NdAfModuleInfo* ps, std::string* detail = nullptr) {
  if (list.size() < kNdAfVsRegisters) return false;
  for (uint32_t r = 0; r < kNdAfVsRegisters; ++r)
    if (list[r].bank != 0 || list[r].reg != r) return false;
  for (auto& bank : f.slot_of)
    for (int32_t& s : bank) s = -1;
  f.slots = list;
  for (uint32_t i = 0; i < list.size(); ++i) {
    if (list[i].bank > 2) return false;
    if (f.slot_of[list[i].bank][list[i].reg] >= 0) return false;  // duplicate
    f.slot_of[list[i].bank][list[i].reg] = int32_t(i);
  }
  f.registers = uint32_t(list.size());
  f.ps_record = list.size() > kNdAfVsRegisters;
  if (!ps) return !f.ps_record;
  for (uint32_t r = 0; r < kNdAfBankRegisters[1]; ++r) {
    if (!ps->regs[1].test(r) || !(f.v_ps & (1ull << std::min<uint32_t>(r / 4, 63)))) continue;
    if (f.slot_of[1][r] < 0) {
      if (detail) *detail = "ps c" + std::to_string(r) + " not in L";
      return false;
    }
  }
  for (uint32_t r = 0; r < kNdAfBankRegisters[2]; ++r) {
    if (!ps->regs[2].test(r) || !NdAfSharedRecordRegister(r)) continue;
    if (f.slot_of[2][r] < 0) {
      if (detail) *detail = "shared s" + std::to_string(r) + " not in L";
      return false;
    }
  }
  return true;
}

// Every constant register a stage reads OUTSIDE the record lies in the analyzer's read groups of
// its bank (NdAfPlan's soundness check, redone for the list's slot map).
inline bool NdAfOutsideMasks(const NdAfFamily& f, const NdAfModuleInfo* s, const NdAfBankMasks& masks) {
  if (!s) return false;
  for (uint32_t b = 0; b < 3; ++b) {
    if (!masks.valid[b]) continue;
    for (uint32_t r = 0; r < kNdAfBankRegisters[b]; ++r)
      if (s->regs[b].test(r) && f.slot_of[b][r] < 0 &&
          !(masks.read[b] & (1ull << std::min<uint32_t>(r / 4, 63))))
        return true;
  }
  return false;
}

inline NdAfFamilyOutput NdAfBuildFamily(const NdAfFamilyInput& in) {
  NdAfFamilyOutput out;
  if (!in.vs || in.vs->empty() || (in.ps[0] && in.ps[0]->empty())) {
    out.why = kNdAfFamWords;
    return out;
  }
  const NdAfModuleInfo vs = NdAfAnalyze(*in.vs);
  NdAfModuleInfo ps_early, ps_late;
  const bool has_ps = in.ps[0] != nullptr;
  const bool has_late = has_ps && in.ps[1] && !in.ps[1]->empty();
  if (has_ps) ps_early = NdAfAnalyze(*in.ps[0]);
  if (has_late) ps_late = NdAfAnalyze(*in.ps[1]);
  NdAfPlanOptions options;
  options.max_registers = std::max<uint32_t>(in.max_registers, uint32_t(in.list.size()));
  options.redirect_dynamic_m0 = in.redirect_dynamic_m0;
  NdAfFamily f = NdAfPlan(&vs, in.vs_masks, has_ps ? &ps_early : nullptr, in.ps_masks, options);
  // The plan's own record (prover registers) is replaced by the worker's list below: its
  // maxregs / mask bits are re-judged on the list.
  out.refuse = f.refuse & ~uint32_t(kNdAfRefuseMaxRegs | kNdAfRefuseMaskMismatch | kNdAfRefuseKLocation);
  if (out.refuse) {
    out.why = kNdAfFamProver;
    out.detail = NdAfRefuseString(out.refuse) + (vs.detail.empty() ? "" : " vs: " + vs.detail) +
                 (ps_early.detail.empty() ? "" : " ps: " + ps_early.detail);
    return out;
  }
  if (has_ps && f.v_ps != in.v_ps) {
    out.why = kNdAfFamVps;
    return out;
  }
  if (!NdAfApplyList(f, in.list, has_ps ? &ps_early : nullptr, &out.detail)) {
    out.why = kNdAfFamList;
    return out;
  }
  if (has_late && (ps_late.refuse || !NdAfApplyList(f, in.list, &ps_late, &out.detail))) {
    out.why = kNdAfFamLate;
    if (ps_late.refuse) out.detail = NdAfRefuseString(ps_late.refuse);
    return out;
  }
  if (f.registers > in.max_registers) {
    out.why = kNdAfFamRegs;
    return out;
  }
  if (NdAfOutsideMasks(f, &vs, in.vs_masks) || (has_ps && NdAfOutsideMasks(f, &ps_early, in.ps_masks)) ||
      (has_late && NdAfOutsideMasks(f, &ps_late, in.ps_masks))) {
    out.why = kNdAfFamProver;
    out.refuse = kNdAfRefuseMaskMismatch;
    return out;
  }
  if (f.ps_record) {  // L_k: free in the VS outputs and both PS modules' inputs
    const uint64_t used = vs.output_locations | ps_early.input_locations |
                          (has_late ? ps_late.input_locations : 0);
    uint32_t l = 0;
    while (l < 32 && (used & (1ull << l))) ++l;
    if (l >= 32 || !has_ps) {
      out.why = kNdAfFamProver;
      out.refuse = kNdAfRefuseKLocation;
      return out;
    }
    f.location_k = l;
  }
  out.family = f;
  NdAfRewriteResult rv;
  if (in.vs_slim) {
    // VS-SLIM: the slim member VS when its rewrite is proven (NdAfProveVsSlim), else the flat one.
    NdAfFamily fs = f;
    fs.vs_slim = true;
    NdAfRewriteResult rs = NdAfRewriteVs(*in.vs, vs, fs);
    // rs.ok && !rs.slim: the VS reads no record register and needs no k -- the stock module is the
    // member VS in both forms (the flat call below returns it).
    if (!rs.ok || rs.slim) {
      out.slim_detail = rs.ok ? NdAfProveVsSlim(*in.vs, vs, fs, rs) : "rewrite " + NdAfRefuseString(rs.refuse);
      // The stereo audit of the slim form (below for the chosen VS): a slim-only miss falls back too.
      if (out.slim_detail.empty() &&
          NdStereoViewChanged(NdStereoClassify(*in.vs, true),
                              NdStereoClassify(NdAfMapBackChains(rs.words, rs.chains, rs.header_chains, vs.uint_type), true)))
        out.slim_detail = "stereo";
      if (out.slim_detail.empty()) {
        rv = std::move(rs);
        out.family = fs;
        out.vs_slim = true;
      } else {
        out.slim_fallback = true;
      }
    }
  }
  if (!out.vs_slim) rv = NdAfRewriteVs(*in.vs, vs, f);
  if (!rv.ok) {
    out.why = kNdAfFamRewrite;
    out.refuse = rv.refuse;
    out.detail = "vs " + NdAfRefuseString(rv.refuse);
    return out;
  }
  // Stereo audit: the member VS mapped back is classified as the final VS.
  {
    const std::vector<uint32_t> mapped = NdAfMapBackChains(rv.words, rv.chains, rv.header_chains, vs.uint_type);
    if (NdStereoViewChanged(NdStereoClassify(*in.vs, true), NdStereoClassify(mapped, true))) {
      out.why = kNdAfFamStereo;
      return out;
    }
  }
  out.vs = rv.words;
  out.vs_chains = rv.rewritten_chains;
  if (has_ps && f.ps_record) {
    const NdAfModuleInfo* infos[2] = {&ps_early, &ps_late};
    for (uint32_t i = 0; i < (has_late ? 2u : 1u); ++i) {
      const NdAfRewriteResult rp = NdAfRewritePs(*in.ps[i], *infos[i], f);
      if (!rp.ok) {
        out.why = kNdAfFamRewrite;
        out.refuse = rp.refuse;
        out.detail = std::string(i ? "ps_late " : "ps ") + NdAfRefuseString(rp.refuse);
        return out;
      }
      out.nonuniform_decorations += rp.nonuniform_decorations;
      out.ps_chains += rp.rewritten_chains;
      out.ps[i] = rp.words;
    }
    out.ps_rewritten = true;
    if (out.nonuniform_decorations && !in.nonuniform) {
      out.why = kNdAfFamNonUniform;
      return out;
    }
  }
  return out;
}

// --------------------------------------------------------------------------------- O-VS ----
struct NdAfStoreSpec {
  uint64_t address = 0;          // device address of the store buffer
  uint32_t vertices = 0;         // counters / records for vertex indices [0, vertices)
  uint32_t slots = 8;            // records per vertex
  uint32_t record_words = 0;     // W (0: this module's own canonical size)
  uint32_t k_location = UINT32_MAX;  // the member VS's nd_k Output (stored as the last word)
  bool park = false;             // Position parked after the stores (see PARK above)
  float park_ndc = 1.0f / 32.0f; // side of the parked square in NDC
};

// Buffer layout of a store buffer (bytes).
constexpr uint64_t NdAfStoreRecordsOffset(uint32_t vertices) { return (uint64_t(vertices) * 4 + 255) & ~uint64_t(255); }
constexpr uint64_t NdAfStoreBytes(uint32_t vertices, uint32_t slots, uint32_t words) {
  return NdAfStoreRecordsOffset(vertices) + uint64_t(vertices) * slots * words * 4;
}

struct NdAfStoreField {
  uint32_t location = 0;  // UINT32_MAX: Position
  uint32_t words = 0;
};

struct NdAfStoreResult {
  bool ok = false;
  std::string why;
  std::vector<uint32_t> words;
  uint32_t record_words = 0;            // W = 4 + user words + 1
  std::vector<NdAfStoreField> fields;   // canonical order (Position, user outputs by Location)
  bool has_k = false;
  uint32_t returns = 0, stores = 0;
  uint32_t parked = 0;       // Position overwrites (one per return with spec.park)
  bool clip_declared = false;  // a ClipDistance / CullDistance output is declared
  uint32_t clip_zeroed = 0;    // park: ClipDistance / CullDistance stores of zero
};

// The parked position of vertex index v (the float math of the PARK code, for tests).
inline void NdAfParkPosition(uint32_t v, float park_ndc, float out[4]) {
  const uint32_t h = v * 0x9E3779B1u;
  const float step = park_ndc / 64.0f;
  out[0] = float((h >> 20) & 63u) * step + (-31.5f * step);
  out[1] = float(h >> 26) * step + (-31.5f * step);
  out[2] = 0.5f;
  out[3] = 1.0f;
}

namespace nd_af_spv {
// Scalar component type of an output type and the number of 32-bit words (0: unsupported).
inline uint32_t StoreWords(const Module& m, uint32_t type, std::vector<uint32_t>* path_counts = nullptr,
                           uint32_t* scalar = nullptr, int depth = 0) {
  const uint32_t* t = m.Def(type);
  if (!t || depth > 4) return 0;
  switch (t[0] & 0xFFFF) {
    case kOpTypeFloat:
    case kOpTypeInt:
      if (t[2] != 32) return 0;
      if (scalar) *scalar = type;
      return 1;
    case kOpTypeVector: {
      if (path_counts) path_counts->push_back(t[3]);
      const uint32_t n = StoreWords(m, t[2], nullptr, scalar, depth + 1);
      return n ? n * t[3] : 0;
    }
    case kOpTypeArray: {
      uint64_t n = 0;
      if (!FoldConstant(m, t[3], &n) || !n || n > 64) return 0;
      if (path_counts) path_counts->push_back(uint32_t(n));
      const uint32_t e = StoreWords(m, t[2], path_counts, scalar, depth + 1);
      return e ? e * uint32_t(n) : 0;
    }
    default:
      return 0;
  }
}
}  // namespace nd_af_spv

inline NdAfStoreResult NdAfStoreVs(const std::vector<uint32_t>& words, const NdAfStoreSpec& spec) {
  using namespace nd_af_spv;
  NdAfStoreResult r;
  const Module m = Parse(words);
  if (!m.ok || m.execution_model != kExecutionModelVertex) {
    r.why = "parse";
    return r;
  }
  if (!spec.address || !spec.vertices || !spec.slots) {
    r.why = "spec";
    return r;
  }
  // Interface outputs.
  std::vector<uint32_t> interface;
  {
    const uint32_t* e = m.W(m.entry_inst);
    const uint32_t count = e[0] >> 16;
    uint32_t i = 3;
    while (i < count) {
      const uint32_t word = e[i++];
      if ((word & 0xFF000000u) == 0 || (word & 0x00FF0000u) == 0 || (word & 0x0000FF00u) == 0 ||
          (word & 0x000000FFu) == 0)
        break;
    }
    for (; i < count; ++i) interface.push_back(e[i]);
  }
  // Member decorations BuiltIn Position (gl_PerVertex blocks).
  std::unordered_map<uint32_t, uint32_t> position_member;  // struct -> member index
  std::vector<std::pair<uint32_t, uint32_t>> clip_structs;  // (struct, member) ClipDistance / CullDistance
  uint32_t memory_model_inst = UINT32_MAX;
  uint32_t int_type = 0, uint_type = 0, ulong_type = 0, bool_type = 0, float_type = 0;
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint32_t* w = m.W(i);
    switch (m.insts[i].op) {
      case kOpMemberDecorate:
        if (m.insts[i].count >= 5 && w[3] == kDecorationBuiltIn && w[4] == kBuiltInPosition)
          position_member[w[1]] = w[2];
        if (m.insts[i].count >= 5 && w[3] == kDecorationBuiltIn && (w[4] == 3 || w[4] == 4))
          clip_structs.push_back({w[1], w[2]});
        break;
      case kOpMemoryModel:
        memory_model_inst = i;
        break;
      case kOpTypeInt:
        if (w[2] == 32 && w[3] == 1 && !int_type) int_type = w[1];
        if (w[2] == 32 && w[3] == 0 && !uint_type) uint_type = w[1];
        if (w[2] == 64 && w[3] == 0 && !ulong_type) ulong_type = w[1];
        break;
      case kOpTypeBool:
        if (!bool_type) bool_type = w[1];
        break;
      case kOpTypeFloat:
        if (w[2] == 32 && !float_type) float_type = w[1];
        break;
      default:
        break;
    }
  }
  if (memory_model_inst == UINT32_MAX) {
    r.why = "memory_model";
    return r;
  }
  struct Out {
    uint32_t variable = 0, location = 0, pointee = 0, member = UINT32_MAX;  // member: Position in a block
    uint32_t words = 0, scalar = 0;
    std::vector<uint32_t> dims;  // array lengths / vector size, outer first
  };
  std::vector<Out> outs;
  Out position, k_out;
  bool have_position = false;
  // park: the ClipDistance / CullDistance outputs (variable, member or UINT32_MAX, type): the
  // stock modules write gl_ClipDistance[0] (a user clip plane dot or a constant); a negative
  // value would clip the parked primitive, so the park code stores zero there too.
  struct ClipOut {
    uint32_t variable = 0, member = UINT32_MAX, type = 0;
  };
  std::vector<ClipOut> clips;
  for (uint32_t id : interface) {
    uint32_t storage = 0, pointee = 0;
    if (!m.VariableInfo(id, &storage, &pointee) || storage != kStorageOutput) continue;
    uint32_t builtin = 0, location = 0;
    for (const auto& [st, member] : clip_structs) {
      const uint32_t* sd = m.Def(st);
      if (st != pointee || !sd || member + 2 >= (sd[0] >> 16)) continue;
      r.clip_declared = true;
      clips.push_back({id, member, sd[2 + member]});
    }
    if (m.Decoration(id, kDecorationBuiltIn, &builtin)) {
      if (builtin == 3 || builtin == 4) {  // ClipDistance / CullDistance
        r.clip_declared = true;
        clips.push_back({id, UINT32_MAX, pointee});
      }
      if (builtin == kBuiltInPosition) {
        position.variable = id;
        position.pointee = pointee;
        position.words = StoreWords(m, pointee, &position.dims, &position.scalar);
        have_position = position.words == 4;
      }
      continue;
    }
    if (const auto pm = position_member.find(pointee); pm != position_member.end()) {
      const uint32_t* s = m.Def(pointee);
      if (s && pm->second + 2 < (s[0] >> 16)) {
        position.variable = id;
        position.member = pm->second;
        position.pointee = s[2 + pm->second];
        position.words = StoreWords(m, position.pointee, &position.dims, &position.scalar);
        have_position = position.words == 4;
      }
      continue;
    }
    if (!m.Decoration(id, kDecorationLocation, &location)) continue;  // other built-ins
    Out o;
    o.variable = id;
    o.location = location;
    o.pointee = pointee;
    o.words = StoreWords(m, pointee, &o.dims, &o.scalar);
    if (!o.words) {
      r.why = "output_type loc " + std::to_string(location);
      return r;
    }
    if (location == spec.k_location) {
      if (o.words != 1) {
        r.why = "k_type";
        return r;
      }
      k_out = o;
      r.has_k = true;
      continue;
    }
    outs.push_back(o);
  }
  if (!have_position) {
    r.why = "position";
    return r;
  }
  if (spec.park) {  // Position must be a vec4 of 32-bit floats to be overwritten
    const uint32_t* vt = m.Def(position.pointee);
    const uint32_t* st = m.Def(position.scalar);
    if (!vt || (vt[0] & 0xFFFF) != kOpTypeVector || vt[3] != 4 || vt[2] != position.scalar || !st ||
        (st[0] & 0xFFFF) != kOpTypeFloat || st[2] != 32) {
      r.why = "park_position";
      return r;
    }
  }
  std::sort(outs.begin(), outs.end(), [](const Out& a, const Out& b) { return a.location < b.location; });
  r.fields.push_back({UINT32_MAX, 4});
  uint32_t W = 4;
  for (const Out& o : outs) {
    r.fields.push_back({o.location, o.words});
    W += o.words;
  }
  ++W;  // the k word
  if (spec.record_words && spec.record_words < W) {
    r.why = "record_words";
    return r;
  }
  r.record_words = spec.record_words ? spec.record_words : W;

  Editor e(m);
  // Types.
  if (!uint_type) {
    uint_type = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypeInt, {uint_type, 32, 0});
  }
  e.uint_type = uint_type;
  if (!int_type) {
    int_type = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypeInt, {int_type, 32, 1});
  }
  if (!ulong_type) {
    ulong_type = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypeInt, {ulong_type, 64, 0});
  }
  if (!bool_type) {
    bool_type = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypeBool, {bool_type});
  }
  uint32_t psb_uint = FindType(m, kOpTypePointer, {kStoragePhysicalStorageBuffer, uint_type});
  if (!psb_uint) {
    psb_uint = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypePointer, {psb_uint, kStoragePhysicalStorageBuffer, uint_type});
  }
  uint32_t input_int = FindType(m, kOpTypePointer, {kStorageInput, int_type});
  if (!input_int) {
    input_int = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypePointer, {input_int, kStorageInput, int_type});
  }
  e.Capability(11);    // Int64
  e.Capability(5347);  // PhysicalStorageBufferAddresses
  e.Extension("SPV_KHR_physical_storage_buffer");
  {
    const uint32_t* w = m.W(memory_model_inst);
    if (w[1] != 5348) {  // addressing model -> PhysicalStorageBuffer64
      if (w[1] != 0) {
        r.why = "addressing_model";
        return r;
      }
      e.replace_inst[memory_model_inst] = {w[0], 5348, w[2]};
    }
  }
  const uint32_t vertex_index = e.Id();
  Editor::Emit(e.globals_before_function, kOpVariable, {input_int, vertex_index, kStorageInput});
  Editor::Emit(e.annotations, kOpDecorate, {vertex_index, kDecorationBuiltIn, kBuiltInVertexIndex});
  e.entry_interface_add.push_back(vertex_index);
  const auto ulong_constant = [&](uint64_t value) {
    const uint32_t id = e.Id();
    Editor::Emit(e.globals_before_function, kOpConstant, {ulong_type, id, uint32_t(value), uint32_t(value >> 32)});
    return id;
  };
  const uint32_t c_counters = ulong_constant(spec.address);
  const uint32_t c_records = ulong_constant(spec.address + NdAfStoreRecordsOffset(spec.vertices));
  const uint32_t c_four = ulong_constant(4);
  const uint32_t c_record_bytes = ulong_constant(uint64_t(r.record_words) * 4);
  std::vector<uint32_t> c_word_offset(r.record_words);
  for (uint32_t w = 0; w < r.record_words; ++w) c_word_offset[w] = w ? ulong_constant(uint64_t(w) * 4) : 0;
  const uint32_t c_vmax = e.UintConstant(spec.vertices - 1), c_smax = e.UintConstant(spec.slots - 1),
                 c_slots = e.UintConstant(spec.slots), c_one = e.UintConstant(1),
                 c_scope = e.UintConstant(1) /* Device */, c_semantics = e.UintConstant(0);
  // Output pointer types for the Position block member (access chain).
  uint32_t position_ptr = 0, c_member = 0;
  if (position.member != UINT32_MAX) {
    position_ptr = FindType(m, kOpTypePointer, {kStorageOutput, position.pointee});
    if (!position_ptr) {
      position_ptr = e.Id();
      Editor::Emit(e.globals_before_function, kOpTypePointer, {position_ptr, kStorageOutput, position.pointee});
    }
    c_member = e.UintConstant(position.member);
  }
  // Park constants (float bits of the PARK formula, NdAfParkPosition).
  uint32_t c_hash = 0, c_20 = 0, c_26 = 0, c_63 = 0, c_step = 0, c_bias = 0, c_half = 0, c_onef = 0;
  if (spec.park) {
    const auto float_constant = [&](float value) {
      uint32_t bits = 0;
      std::memcpy(&bits, &value, 4);
      const uint32_t id = e.Id();
      Editor::Emit(e.globals_before_function, kOpConstant, {position.scalar, id, bits});
      return id;
    };
    const float step = spec.park_ndc / 64.0f;
    c_hash = e.UintConstant(0x9E3779B1u);
    c_20 = e.UintConstant(20);
    c_26 = e.UintConstant(26);
    c_63 = e.UintConstant(63);
    c_step = float_constant(step);
    c_bias = float_constant(-31.5f * step);
    c_half = float_constant(0.5f);
    c_onef = float_constant(1.0f);
  }
  // park: a null constant of each clip output's type (+ member pointer types).
  std::vector<std::array<uint32_t, 3>> clip_ops;  // {pointer type or 0, null constant, member constant}
  if (spec.park) {
    for (const ClipOut& c : clips) {
      std::array<uint32_t, 3> op{0, e.Id(), 0};
      Editor::Emit(e.globals_before_function, 46 /* OpConstantNull */, {c.type, op[1]});
      if (c.member != UINT32_MAX) {
        op[0] = FindType(m, kOpTypePointer, {kStorageOutput, c.type});
        if (!op[0]) {
          op[0] = e.Id();
          Editor::Emit(e.globals_before_function, kOpTypePointer, {op[0], kStorageOutput, c.type});
        }
        op[2] = e.UintConstant(c.member);
      }
      clip_ops.push_back(op);
    }
  }
  // Code before every OpReturn of the entry function.
  uint32_t function = 0;
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint32_t* w = m.W(i);
    if (m.insts[i].op == kOpFunction) function = w[2];
    if (m.insts[i].op != 253 /* OpReturn */ || function != m.entry_function) continue;
    std::vector<uint32_t> p;
    const auto id = [&] { return e.Id(); };
    const uint32_t vi = id(), viu = id(), lt = id(), v = id(), v64 = id(), coff = id(), caddr = id(),
                   cptr = id(), slot = id(), slt = id(), s = id(), vs = id(), idx = id(), idx64 = id(),
                   roff = id(), raddr = id();
    Editor::Emit(p, kOpLoad, {int_type, vi, vertex_index});
    Editor::Emit(p, kOpBitcast, {uint_type, viu, vi});
    Editor::Emit(p, kOpULessThan, {bool_type, lt, viu, c_vmax});
    Editor::Emit(p, kOpSelect, {uint_type, v, lt, viu, c_vmax});
    Editor::Emit(p, kOpUConvert, {ulong_type, v64, v});
    Editor::Emit(p, kOpIMul, {ulong_type, coff, v64, c_four});
    Editor::Emit(p, kOpIAdd, {ulong_type, caddr, c_counters, coff});
    Editor::Emit(p, kOpConvertUToPtr, {psb_uint, cptr, caddr});
    Editor::Emit(p, 234 /* OpAtomicIAdd */, {uint_type, slot, cptr, c_scope, c_semantics, c_one});
    Editor::Emit(p, kOpULessThan, {bool_type, slt, slot, c_smax});
    Editor::Emit(p, kOpSelect, {uint_type, s, slt, slot, c_smax});
    Editor::Emit(p, kOpIMul, {uint_type, vs, v, c_slots});
    Editor::Emit(p, kOpIAdd, {uint_type, idx, vs, s});
    Editor::Emit(p, kOpUConvert, {ulong_type, idx64, idx});
    Editor::Emit(p, kOpIMul, {ulong_type, roff, idx64, c_record_bytes});
    Editor::Emit(p, kOpIAdd, {ulong_type, raddr, c_records, roff});
    uint32_t word = 0;
    const auto store_word = [&](uint32_t value) {
      uint32_t address = raddr;
      if (word) {
        address = id();
        Editor::Emit(p, kOpIAdd, {ulong_type, address, raddr, c_word_offset[word]});
      }
      const uint32_t ptr = id();
      Editor::Emit(p, kOpConvertUToPtr, {psb_uint, ptr, address});
      Editor::Emit(p, kOpStore, {ptr, value, 2 /* Aligned */, 4});
      ++word;
      ++r.stores;
    };
    // Stores every scalar of `value` (type `type`) in order.
    const auto store_value = [&](uint32_t value, uint32_t type, const auto& self, int depth) -> void {
      const uint32_t* t = m.Def(type);
      const uint16_t op = uint16_t(t[0] & 0xFFFF);
      if (op == kOpTypeVector || op == kOpTypeArray) {
        uint64_t n = op == kOpTypeVector ? t[3] : 0;
        if (op == kOpTypeArray) FoldConstant(m, t[3], &n);
        for (uint32_t c = 0; c < n; ++c) {
          const uint32_t part = id();
          Editor::Emit(p, kOpCompositeExtract, {t[2], part, value, c});
          self(part, t[2], self, depth + 1);
        }
        return;
      }
      if (type == uint_type) return store_word(value);
      const uint32_t bits = id();
      Editor::Emit(p, kOpBitcast, {uint_type, bits, value});
      store_word(bits);
    };
    uint32_t pointer = position.variable;
    {
      if (position.member != UINT32_MAX) {
        pointer = id();
        Editor::Emit(p, kOpAccessChain, {position_ptr, pointer, position.variable, c_member});
      }
      const uint32_t value = id();
      Editor::Emit(p, kOpLoad, {position.pointee, value, pointer});
      store_value(value, position.pointee, store_value, 0);
    }
    for (const Out& o : outs) {
      const uint32_t value = id();
      Editor::Emit(p, kOpLoad, {o.pointee, value, o.variable});
      store_value(value, o.pointee, store_value, 0);
    }
    word = r.record_words - 1;
    if (r.has_k) {
      const uint32_t value = id();
      Editor::Emit(p, kOpLoad, {k_out.pointee, value, k_out.variable});
      store_value(value, k_out.pointee, store_value, 0);
    }
    if (spec.park) {
      // PARK: Position = the grid point of v (after every record store of this return).
      const uint32_t h = id(), hx = id(), gx = id(), gy = id(), fx = id(), fy = id(), mx = id(),
                     my = id(), px = id(), py = id(), pos = id();
      Editor::Emit(p, kOpIMul, {uint_type, h, v, c_hash});
      Editor::Emit(p, kOpShiftRightLogical, {uint_type, hx, h, c_20});
      Editor::Emit(p, kOpBitwiseAnd, {uint_type, gx, hx, c_63});
      Editor::Emit(p, kOpShiftRightLogical, {uint_type, gy, h, c_26});
      Editor::Emit(p, 112 /* OpConvertUToF */, {position.scalar, fx, gx});
      Editor::Emit(p, 112 /* OpConvertUToF */, {position.scalar, fy, gy});
      Editor::Emit(p, 133 /* OpFMul */, {position.scalar, mx, fx, c_step});
      Editor::Emit(p, 133 /* OpFMul */, {position.scalar, my, fy, c_step});
      Editor::Emit(p, 129 /* OpFAdd */, {position.scalar, px, mx, c_bias});
      Editor::Emit(p, 129 /* OpFAdd */, {position.scalar, py, my, c_bias});
      Editor::Emit(p, kOpCompositeConstruct, {position.pointee, pos, px, py, c_half, c_onef});
      Editor::Emit(p, kOpStore, {pointer, pos});
      ++r.parked;
      for (size_t c = 0; c < clips.size(); ++c) {  // ClipDistance / CullDistance = 0: never clipped
        uint32_t target = clips[c].variable;
        if (clips[c].member != UINT32_MAX) {
          target = id();
          Editor::Emit(p, kOpAccessChain, {clip_ops[c][0], target, clips[c].variable, clip_ops[c][2]});
        }
        Editor::Emit(p, kOpStore, {target, clip_ops[c][1]});
        ++r.clip_zeroed;
      }
    }
    e.before_inst[i] = std::move(p);
    ++r.returns;
  }
  if (!r.returns) {
    r.why = "no_return";
    return r;
  }
  r.words = e.Build();
  r.ok = true;
  return r;
}

}  // namespace rex::graphics::gta4_native
