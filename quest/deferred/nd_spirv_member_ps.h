// R7 v2 A-full, step S6: the member record SPIR-V rewrite, part 2 -- the pixel shader. Prover, family plan and the
// vertex shader pass are in nd_spirv_member.h (include it first).
//
// PS REWRITE ( "nd-PS"):
//   * Input `flat uint nd_k` (Location L_k): the member number the VS computed (after its
//     clamp; flat interpolation passes it bit for bit, so the PS does not clamp again);
//   * a new uniform block at set 2 binding 0 with one member `uvec4 nd[3840]` at Offset 4096
//     (a Uniform block cannot hold a runtime array: 4096 + 3840 * 16 = 65536, the window's
//     descriptor range). The vertex pass declares the same bytes as vec4; the PS takes uvec4
//     so that the shared (integer) registers keep their exact load type, and a pixel register
//     load becomes OpLoad uvec4 + OpBitcast vec4 (same 128 bits, result id unchanged);
//   * at the top of every function that reads a record register: base = nd_k * R + 1;
//   * chains (bank1, 0, r), r in L_ps, and (bank2, 0, r), r in L_sh, become
//     (nd, 0, base + slot(r));
//   * NonUniform (Decoration 5300) on every descriptor-array access whose index depends on a
//     record shared register (def-use from the L_sh loads, through values, Function/Private
//     variables, calls): the index, the OpAccessChain into the image / sampler array, the
//     OpLoad of the descriptor, and OpSampledImage / OpImage / OpCopyObject of it. Taint also
//     flows through return values, pointer parameters (both ways) and OpCopyMemory. Inside a
//     function where a branch or switch depends on such a value, every descriptor-array access
//     with a run-time index is decorated too, and every phi result and every stored variable
//     of that function is tainted (a phi / store of uniform values under a non-uniform branch
//     is non-uniform; over-decorating is always valid). The host test checks the decoration
//     dynamically: a descriptor index that changes with the record must be NonUniform. Capabilities ShaderNonUniform
//     (5301) and SampledImageArrayNonUniformIndexing (5307), extension
//     SPV_EXT_descriptor_indexing. The device feature is gated by gta4_quest_nd_nonuniform
//     (S5); without it the families are refused `nonuniform_off` by the caller.
// Refused (module stock, family on the old path): see NdAfRefuse; here in addition
// kNdAfRefuseStorageIndex when a record-derived index reaches a storage image, a texel buffer
// or an array that is not a sampled image / sampler array.
#pragma once

#include "deferred/nd_spirv_member.h"

namespace rex::graphics::gta4_native {

inline NdAfRewriteResult NdAfRewritePs(const std::vector<uint32_t>& words, const NdAfModuleInfo& info,
                                       const NdAfFamily& family) {
  using namespace nd_af_spv;
  NdAfRewriteResult result;
  result.refuse = info.refuse | family.refuse;
  if (info.vertex) result.refuse |= kNdAfRefuseParse;
  if (result.refuse) return result;
  if (!family.ps_record) {  // nothing of the PS is in the record: the stock module is the nd-PS
    result.words = words;
    result.ok = true;
    return result;
  }
  const Module m = Parse(words);
  if (!m.ok) {
    result.refuse |= kNdAfRefuseParse;
    return result;
  }
  const uint32_t uint_t = info.uint_type, vec4_t = info.vec4_type;
  if ((info.block_var[1] && info.element_type[1] != vec4_t) ||
      (info.block_var[2] && info.uvec4_type && info.element_type[2] != info.uvec4_type)) {
    result.refuse |= kNdAfRefuseChainForm;
    return result;
  }
  Editor e(m);
  e.uint_type = uint_t;
  // Types and the window block.
  uint32_t uvec4_t = info.uvec4_type;
  if (!uvec4_t) {
    uvec4_t = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypeVector, {uvec4_t, uint_t, 4});
  }
  const uint32_t length_id = e.Id(), array_id = e.Id(), struct_id = e.Id(), struct_ptr = e.Id(),
                 window = e.Id();
  Editor::Emit(e.globals_before_function, kOpConstant, {uint_t, length_id, kNdAfWindowRegisters});
  Editor::Emit(e.globals_before_function, kOpTypeArray, {array_id, uvec4_t, length_id});
  Editor::Emit(e.globals_before_function, kOpTypeStruct, {struct_id, array_id});
  Editor::Emit(e.globals_before_function, kOpTypePointer, {struct_ptr, kStorageUniform, struct_id});
  uint32_t element_ptr = FindType(m, kOpTypePointer, {kStorageUniform, uvec4_t});
  if (!element_ptr) {
    element_ptr = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypePointer, {element_ptr, kStorageUniform, uvec4_t});
  }
  Editor::Emit(e.globals_before_function, kOpVariable, {struct_ptr, window, kStorageUniform});
  uint32_t input_ptr = FindType(m, kOpTypePointer, {kStorageInput, uint_t});
  if (!input_ptr) {
    input_ptr = e.Id();
    Editor::Emit(e.globals_before_function, kOpTypePointer, {input_ptr, kStorageInput, uint_t});
  }
  const uint32_t nd_k = e.Id();
  Editor::Emit(e.globals_before_function, kOpVariable, {input_ptr, nd_k, kStorageInput});
  Editor::Emit(e.annotations, kOpDecorate, {array_id, kDecorationArrayStride, 16});
  Editor::Emit(e.annotations, kOpMemberDecorate, {struct_id, 0, kDecorationOffset, kNdAfWindowOffset});
  Editor::Emit(e.annotations, kOpDecorate, {struct_id, kDecorationBlock});
  Editor::Emit(e.annotations, kOpDecorate, {window, kDecorationDescriptorSet, kNdAfSet});
  Editor::Emit(e.annotations, kOpDecorate, {window, kDecorationBinding, 0});
  Editor::Emit(e.annotations, kOpDecorate, {nd_k, kDecorationLocation, family.location_k});
  Editor::Emit(e.annotations, kOpDecorate, {nd_k, kDecorationFlat});
  e.entry_interface_add.push_back(nd_k);
  if (m.version >= 0x00010400u) e.entry_interface_add.push_back(window);
  const uint32_t c0 = e.UintConstant(0), c1 = e.UintConstant(1), c_r = e.UintConstant(family.registers);

  // Record chains.
  std::unordered_set<uint32_t> functions;
  std::unordered_map<uint32_t, uint32_t> pixel_chains;   // chain id -> register (L_ps)
  std::unordered_set<uint32_t> shared_chains;             // chain ids (L_sh)
  for (const NdAfChain& c : info.chains) {
    if (c.bank == 0 || c.reg == UINT32_MAX || family.slot_of[c.bank][c.reg] < 0) continue;
    functions.insert(c.function);
  }
  std::unordered_map<uint32_t, uint32_t> base_of;
  for (uint32_t function : functions) {
    std::vector<uint32_t>& p = e.after_prologue[function];
    const uint32_t k = e.Id(), kr = e.Id(), base = e.Id();
    Editor::Emit(p, kOpLoad, {uint_t, k, nd_k});
    Editor::Emit(p, kOpIMul, {uint_t, kr, k, c_r});
    Editor::Emit(p, kOpIAdd, {uint_t, base, kr, c1});
    base_of[function] = base;
  }
  for (const NdAfChain& c : info.chains) {
    if (c.bank == 0 || c.reg == UINT32_MAX) continue;
    const int32_t slot = family.slot_of[c.bank][c.reg];
    if (slot < 0) continue;
    const uint32_t* w = m.W(c.inst);
    const uint32_t sum = e.Id();
    std::vector<uint32_t> before;
    Editor::Emit(before, kOpIAdd, {uint_t, sum, base_of.at(c.function), e.UintConstant(uint32_t(slot))});
    e.before_inst[c.inst] = std::move(before);
    std::vector<uint32_t> chain;
    Editor::Emit(chain, uint16_t(w[0] & 0xFFFF), {element_ptr, w[2], window, c0, sum});
    e.replace_inst[c.inst] = std::move(chain);
    if (c.bank == 1) pixel_chains[w[2]] = c.reg;
    else shared_chains.insert(w[2]);
    result.chains.push_back({w[2], c.bank << 16 | c.reg});
    ++result.rewritten_chains;
  }
  // Loads through pixel-register chains: uvec4 load + bitcast to the original vec4 result.
  std::unordered_set<uint32_t> seeds;  // results of L_sh loads
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    if (m.insts[i].op != kOpLoad || m.insts[i].count < 4) continue;
    const uint32_t* w = m.W(i);
    if (shared_chains.count(w[3])) seeds.insert(w[2]);
    if (!pixel_chains.count(w[3])) continue;
    const uint32_t bits = e.Id();
    std::vector<uint32_t> load;
    Editor::Emit(load, kOpLoad, {uvec4_t, bits, w[3]});
    Editor::Emit(load, kOpBitcast, {w[1], w[2], bits});
    e.replace_inst[i] = std::move(load);
  }

  // NonUniform: taint from the L_sh loads.
  std::unordered_set<uint32_t> tainted(seeds.begin(), seeds.end());
  std::unordered_set<uint32_t> tainted_vars;
  std::unordered_map<uint32_t, uint32_t> root;  // pointer id -> variable id
  std::unordered_map<uint32_t, std::vector<uint32_t>> params;  // function -> parameter ids
  std::unordered_map<uint32_t, uint32_t> function_of_inst;
  {
    uint32_t function = 0;
    for (uint32_t i = 0; i < m.insts.size(); ++i) {
      const uint32_t* w = m.W(i);
      const uint16_t op = m.insts[i].op;
      if (op == kOpFunction) function = w[2];
      if (op == kOpFunctionParameter) params[function].push_back(w[2]);
      if (op == kOpVariable) root[w[2]] = w[2];
      function_of_inst[i] = function;
    }
  }
  // A pointer parameter is its own root: stores / loads through it reach the variables the
  // call sites pass (propagated both ways at the calls below).
  for (const auto& [function, ids] : params)
    for (uint32_t id : ids) root[id] = id;
  std::unordered_set<uint32_t> control_tainted;  // functions with a tainted branch
  std::unordered_set<uint32_t> returns_tainted;  // functions returning a tainted value
  for (bool changed = true; changed;) {
    changed = false;
    const auto taint = [&](uint32_t id) {
      if (tainted.insert(id).second) changed = true;
    };
    const auto taint_var = [&](uint32_t var) {
      if (tainted_vars.insert(var).second) changed = true;
    };
    for (uint32_t i = 0; i < m.insts.size(); ++i) {
      const uint32_t* w = m.W(i);
      const uint16_t op = m.insts[i].op;
      const uint32_t count = m.insts[i].count;
      // Module-level declarations, debug and annotations carry no run-time value flow.
      if ((op >= kOpTypeVoid && op <= kOpSpecConstantOp) || (op <= kOpCapability && op != kOpExtInst) ||
          op == kOpDecorate || op == kOpMemberDecorate)
        continue;
      // Under a branch that depends on a record value, a phi of uniform values and a store
      // of uniform values are non-uniform (the invocations took different paths).
      const bool divergent = control_tainted.count(function_of_inst[i]) != 0;
      switch (op) {
        case kOpAccessChain: case kOpInBoundsAccessChain: case kOpCopyObject:
          if (count >= 4 && root.count(w[3]) && !root.count(w[2])) {
            root[w[2]] = root[w[3]];
            changed = true;
          }
          break;
        case kOpStore:
          if (count >= 3 && (tainted.count(w[2]) || divergent) && root.count(w[1])) taint_var(root[w[1]]);
          break;
        case 63: case 64:  // OpCopyMemory / OpCopyMemorySized: target <- source
          if (count >= 3 && root.count(w[1]) && root.count(w[2]) &&
              (tainted_vars.count(root[w[2]]) || divergent))
            taint_var(root[w[1]]);
          break;
        case kOpLoad:
          if (count >= 4 && root.count(w[3]) && tainted_vars.count(root[w[3]])) taint(w[2]);
          break;
        case kOpPhi:
          if (divergent && count >= 3) taint(w[2]);
          break;
        case 254:  // OpReturnValue
          if (count >= 2 && tainted.count(w[1]) && returns_tainted.insert(function_of_inst[i]).second)
            changed = true;
          break;
        case kOpFunctionCall: {
          if (count >= 4 && returns_tainted.count(w[3])) taint(w[2]);
          const auto p = params.find(w[3]);
          for (uint32_t a = 4; a < count; ++a) {
            const bool has_param = p != params.end() && a - 4 < p->second.size();
            const uint32_t param = has_param ? p->second[a - 4] : 0;
            if (tainted.count(w[a]) && has_param) taint(param);
            if (!root.count(w[a])) continue;
            // Pointer argument: the caller's variable and the callee's parameter alias.
            const uint32_t var = root[w[a]];
            if (tainted.count(w[a])) taint_var(var);
            if (has_param && tainted_vars.count(var)) taint_var(param);
            if (has_param && tainted_vars.count(param)) taint_var(var);
          }
          break;
        }
        case kOpBranchConditional: case kOpSwitch:
          if (count >= 2 && tainted.count(w[1]) && control_tainted.insert(function_of_inst[i]).second)
            changed = true;
          break;
        default:
          break;
      }
      uint32_t type_word, result_word;
      ResultSlots(op, &type_word, &result_word);
      if (!result_word || result_word >= count || tainted.count(w[result_word])) continue;
      if (op == kOpVariable || op == kOpFunctionParameter || op == kOpLabel) continue;
      bool any = false;
      ForEachIdOperand(w, count, [&](uint32_t k) { any |= tainted.count(w[k]) != 0; });
      if (any) taint(w[result_word]);
    }
  }
  // Decorate descriptor accesses.
  std::unordered_set<uint32_t> decorated;
  const auto decorate = [&](uint32_t id) {
    if (decorated.insert(id).second) Editor::Emit(e.annotations, kOpDecorate, {id, kDecorationNonUniform});
  };
  std::unordered_set<uint32_t> descriptor_values;  // loaded / combined descriptors to follow
  for (uint32_t i = 0; i < m.insts.size(); ++i) {
    const uint32_t* w = m.W(i);
    const uint16_t op = m.insts[i].op;
    if ((op != kOpAccessChain && op != kOpInBoundsAccessChain) || m.insts[i].count < 5) continue;
    uint32_t storage = 0, pointee = 0;
    if (!m.VariableInfo(w[3], &storage, &pointee) || storage != kStorageUniformConstant) continue;
    bool index_tainted = false, index_dynamic = false;
    for (uint32_t k = 4; k < m.insts[i].count; ++k) {
      index_tainted |= tainted.count(w[k]) != 0;
      uint64_t v;
      index_dynamic |= !FoldConstant(m, w[k], &v);
    }
    if (!index_tainted && !(index_dynamic && control_tainted.count(function_of_inst[i]))) continue;
    // Element type: sampled image (Sampled = 1, not Buffer), sampler or sampled-image array.
    const uint32_t* array = m.Def(pointee);
    const uint16_t array_op = array ? uint16_t(array[0] & 0xFFFF) : 0;
    const uint32_t* element = (array_op == kOpTypeArray || array_op == kOpTypeRuntimeArray) ? m.Def(array[2]) : nullptr;
    const uint16_t element_op = element ? uint16_t(element[0] & 0xFFFF) : 0;
    bool ok = element_op == kOpTypeSampler || element_op == kOpTypeSampledImage;
    if (element_op == kOpTypeImage) ok = element[7] == 1 && element[3] != 5;  // Sampled = 1, Dim != Buffer
    if (element_op == kOpTypeSampledImage) {
      const uint32_t* image = m.Def(element[2]);
      ok = image && image[7] == 1 && image[3] != 5;
    }
    if (!ok) {
      result.refuse |= kNdAfRefuseStorageIndex;
      result.words.clear();
      return result;
    }
    for (uint32_t k = 4; k < m.insts[i].count; ++k) {
      uint64_t v;
      if (!FoldConstant(m, w[k], &v)) decorate(w[k]);
    }
    decorate(w[2]);
    descriptor_values.insert(w[2]);
    ++result.nonuniform_accesses;
  }
  for (bool changed = true; changed;) {
    changed = false;
    for (uint32_t i = 0; i < m.insts.size(); ++i) {
      const uint32_t* w = m.W(i);
      const uint16_t op = m.insts[i].op;
      const uint32_t count = m.insts[i].count;
      bool follow = false;
      if (op == kOpLoad && count >= 4) follow = descriptor_values.count(w[3]) != 0;
      if ((op == kOpSampledImage && count >= 5) )
        follow = descriptor_values.count(w[3]) || descriptor_values.count(w[4]);
      if ((op == kOpImage || op == kOpCopyObject) && count >= 4) follow = descriptor_values.count(w[3]) != 0;
      if (!follow || descriptor_values.count(w[2])) continue;
      descriptor_values.insert(w[2]);
      decorate(w[2]);
      changed = true;
    }
  }
  if (!decorated.empty()) {
    e.Capability(kCapabilityShaderNonUniform);
    e.Capability(kCapabilitySampledImageArrayNonUniformIndexing);
    e.Extension("SPV_EXT_descriptor_indexing");
  }
  result.nonuniform_decorations = uint32_t(decorated.size());
  result.words = e.Build();
  result.nd_k_variable = nd_k;
  result.ok = true;
  return result;
}

}  // namespace rex::graphics::gta4_native
