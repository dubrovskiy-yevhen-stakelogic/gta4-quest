// The "BDA hole" fix, a post-pass on every guest module after apply_ubo_constants
// and the stereo patch (graphics_system.cpp, shader registration, cvar
// gta4_quest_nd_bda_fix in quest/deferred/nd_probe.inc).
//
// THE HOLE. RewriteSpirvConstantBankToUbo / RewriteSpirvSharedConstantsToUbo
// (native_spirv_ubo_constants.h, native_spirv_ubo_shared.h) recognise a bank
// address only as IAdd(bank_base, offset). XenosRecomp emits a read at byte
// offset 0 with no IAdd:
//   %b = OpLoad %ulong (AccessChain %push <bank member>)
//   %p = OpBitcast %ptr_PhysicalStorageBuffer_T %b        (or OpConvertUToPtr)
//   %v = OpLoad %T %p Aligned N
// so these loads stayed global (BDA) loads. On the 1309 stock modules: 495 loads
// of VS register c0 (vec4, bank 0) in 260 vertex shaders (gta_default_vs4
// EEDE82BF6EF9EB9E among them: c0 = gWorld row 0 on the normal path) and 834
// loads of shared word 0 (uint, texture_2d_indices[0], the stage-0 texture index)
// in 634 pixel shaders (gta_default_ps2 A802D3361C32C226, the
// deferred_lighting_ps* family). None in the PS bank 1 or the VS shared bank.
//
// THE FIX. The same rewriters with SpirvUboRewriteOptions{base_offset_zero,
// post_pass}: each such load becomes
//   %q = OpAccessChain %ptr_Uniform_vec4/uvec4 %block %uint_0 %uint_0
//   %v = OpLoad ... %q            (shared uint: CompositeExtract component 0)
// on the uniform-block variable the first pass ALREADY declared for that bank
// (set 2, binding 0 vertex / 1 pixel / 2 shared). A module whose first pass
// declared no block for the bank is left alone, so the fix never adds a
// descriptor dependency a module did not have.
//
// WHY THE PICTURE IS BIT-EXACT.
//  1. Same bytes. Every draw that uses these modules binds set 2 with dynamic
//     offsets {vertex, pixel, shared}.offset on a descriptor whose base is
//     offset 0 of the very buffer whose device address + offset is pushed as
//     the bank pointer (BindUboConstantBanks and the worker ring_allocation in
//     graphics_system.cpp: device_address = buffer address + offset; the arena
//     path the same). UBO element 0 is therefore the 16 bytes at the BDA
//     pointer; the load reads register c0 (or word 0 of shared register 0)
//     either way. Element 0 is inside every binding's range (0x1000 / 0xE00 /
//     sizeof(NativeSharedConstants)), no clamp is involved (constant index 0).
//  2. Same value. The load result keeps its id and type; vec4 loads read the
//     whole register as before; the shared uint is component 0 of the uvec4
//     register (the same word). Only memory operands (Aligned) are dropped, as
//     in the first pass. Nothing else in the module changes.
//  3. Same stereo decision. The pass runs after quest_stereo::PatchGuestShader,
//     which therefore saw exactly today's module. The audit (nd_spirv_audit.h)
//     reclassifies the module before and after the fix; when the VS camera
//     decision or the c15 load set would differ, the fix is refused for that
//     module (the stereo patch's view of "camera" is tied to the form of the
//     loads: a VS whose only projection read is c0 through the hole is today a
//     no-camera shader, and the fix must not leave a module the stereo patch
//     would now classify differently). Refusals are logged as a latent stereo
//     bug for a separate decision.
//  4. Precision. A uniform load and a global load of the same 32-bit words give
//     the same bits; no arithmetic is touched (RelaxedPrecision/NoContraction
//     decorations sit on result ids, which are unchanged).
//
// Include at global scope after native_spirv_ubo_constants.h and
// native_spirv_ubo_shared.h (graphics_system.cpp does; it uses their functions).
#pragma once

#include <cstdint>
#include <vector>

#include "deferred/nd_spirv_audit.h"

namespace rex::graphics::gta4_native {

struct NdBdaFixParams {
  uint32_t set = 0;                 // the uniform-bank descriptor set (kDescriptorSetCount)
  uint32_t vertex_registers = 0;    // kVertexConstantsSize / 16
  uint32_t pixel_registers = 0;     // kPixelConstantsSize / 16
  uint32_t shared_registers = 0;    // sizeof(NativeSharedConstants) / 16
  bool banks = false;               // the first pass rewrote the vertex/pixel bank
  bool shared = false;              // the first pass rewrote the shared constants
};

struct NdBdaFixResult {
  uint32_t bank_loads = 0;    // c0 loads moved to the UBO (vertex bank 0 / pixel bank 1)
  uint32_t shared_loads = 0;  // shared word-0 loads moved to the UBO
  uint32_t hole_before = 0;   // offset-0 BDA loads of any bank before the pass
  uint32_t hole_after = 0;    // ... and after it (types the rewriters refuse; 0 expected)
  uint32_t bda_left = 0;      // loads through any PhysicalStorageBuffer pointer after the pass
                              // (constant-bank reads the rewriters refuse; the dead
                              // Bitcast/IAdd of rewritten loads are not counted)
  bool refused = false;       // the stereo audit refused the fix (module unchanged)
  NdStereoView before, after;
};

// Loads through a PhysicalStorageBuffer pointer made directly from a loaded
// push-constant bank member (the hole), and all loads through a PSB pointer.
inline void NdCountBdaForms(const std::vector<uint32_t>& words, uint32_t* hole_loads,
                            uint32_t* psb_loads) {
  constexpr uint16_t kOpTypePointer = 32, kOpVariable = 59, kOpLoad = 61,
                     kOpAccessChain = 65, kOpInBoundsAccessChain = 66, kOpConvertUToPtr = 120,
                     kOpBitcast = 124;
  constexpr uint32_t kStoragePushConstant = 9, kStoragePhysicalStorageBuffer = 5349;
  *hole_loads = 0;
  *psb_loads = 0;
  if (words.size() < 5 || words[0] != 0x07230203u) return;
  std::vector<uint8_t> psb_type, push_chain, base, hole_pointer, psb_pointer;
  const auto mark = [](std::vector<uint8_t>& set, uint32_t id) {
    if (id >= set.size()) set.resize(size_t(id) + 1);
    set[id] = 1;
  };
  const auto has = [](const std::vector<uint8_t>& set, uint32_t id) {
    return id < set.size() && set[id];
  };
  uint32_t push_variable = 0;
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16;
    const uint16_t op = uint16_t(words[i] & 0xFFFF);
    if (!count || i + count > words.size()) return;
    const uint32_t* w = words.data() + i;
    switch (op) {
      case kOpTypePointer:
        if (count >= 4 && w[2] == kStoragePhysicalStorageBuffer) mark(psb_type, w[1]);
        break;
      case kOpVariable:
        if (count >= 4 && w[3] == kStoragePushConstant) push_variable = w[2];
        break;
      case kOpAccessChain:
      case kOpInBoundsAccessChain:
        if (count == 5 && push_variable && w[3] == push_variable) mark(push_chain, w[2]);
        if (count >= 4 && has(psb_pointer, w[3])) mark(psb_pointer, w[2]);
        break;
      case kOpLoad:
        if (count >= 4 && has(push_chain, w[3])) mark(base, w[2]);
        if (count >= 4 && has(hole_pointer, w[3])) ++*hole_loads;
        if (count >= 4 && has(psb_pointer, w[3])) ++*psb_loads;
        break;
      case kOpBitcast:
      case kOpConvertUToPtr:
        if (count >= 4 && has(psb_type, w[1])) {
          mark(psb_pointer, w[2]);
          if (has(base, w[3])) mark(hole_pointer, w[2]);
        }
        break;
      default:
        break;
    }
    i += count;
  }
}

// The post-pass. `words` is replaced only when at least one load moved and the
// stereo audit agrees; otherwise it is left exactly as it was.
inline NdBdaFixResult NdApplyBdaFix(std::vector<uint32_t>& words, bool vertex,
                                    const NdBdaFixParams& params) {
  NdBdaFixResult result;
  uint32_t psb = 0;
  NdCountBdaForms(words, &result.hole_before, &psb);
  result.bda_left = psb;
  if (words.empty() || !result.hole_before) return result;
  SpirvUboRewriteOptions options;
  options.base_offset_zero = true;
  options.post_pass = true;
  std::vector<uint32_t> fixed = words;
  if (params.banks) {
    const uint32_t bank = vertex ? 0 : 1;
    if (auto out = RewriteSpirvConstantBankToUbo(
            fixed, bank, vertex ? params.vertex_registers : params.pixel_registers, params.set,
            bank, options);
        out && out->base_loads) {
      result.bank_loads = out->base_loads;
      fixed = std::move(out->words);
    }
  }
  if (params.shared) {
    if (auto out = RewriteSpirvSharedConstantsToUbo(fixed, 2, params.shared_registers, params.set,
                                                    2, options);
        out && out->base_loads) {
      result.shared_loads = out->base_loads;
      fixed = std::move(out->words);
    }
  }
  if (!result.bank_loads && !result.shared_loads) return result;
  result.before = NdStereoClassify(words, vertex);
  result.after = NdStereoClassify(fixed, vertex);
  if (NdStereoViewChanged(result.before, result.after)) {
    result.refused = true;
    result.bank_loads = result.shared_loads = 0;
    return result;
  }
  NdCountBdaForms(fixed, &result.hole_after, &result.bda_left);
  words = std::move(fixed);
  return result;
}

}  // namespace rex::graphics::gta4_native
