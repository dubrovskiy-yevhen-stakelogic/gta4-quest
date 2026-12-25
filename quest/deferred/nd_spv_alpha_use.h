// NdSpvSampledAlphaUse - does a pixel shader module use the ALPHA (component 3) of what it samples from one
// guest texture stage?
//
// The G0 census (quest/m28/m28_g05.inc) asks it for every (PS hash, stage) that samples a texture produced by a
// resolve of an RGBA16F (format 97) surface: G1a (B10G11R11, no alpha) is allowed only if no such reader uses
// .a. The answer is cached per (hash, stage) by the caller (class A: once per shader, never per draw).
//
// THE STAGE. The modules index runtime arrays of images (set 0..3) with a descriptor index read from the shared
// constants: word w = dimension * 26 + stage (XenosRecomp textureDescriptorWord: 2D, 2DArray, 3D, Cube; words
// 104.. are the samplers). Two forms are recognised:
//   * stock / override modules as compiled (BDA): index = OpLoad(OpBitcast|OpConvertUToPtr(addr)), addr =
//     base or OpIAdd(base, C) (either order), base = OpLoad(OpAccessChain(push constant variable, 2))
//     (PushConstants.SharedConstants) -> w = C / 4;
//   * the renderer's final modules (UBO rewrite, as nd_fog_logic.h / nd_spirv_earlyout.h read them): index =
//     OpCompositeExtract(OpLoad(OpAccessChain(Uniform variable, [0,] e)), c) -> w = 4 e + c.
// The image of a sample is OpLoad(OpAccessChain(image heap, index)) through OpSampledImage / OpImage /
// OpCopyObject. An image-heap access whose index is not one of these forms counts as `unresolved`.
//
// THE ALPHA. Forward taint of the alpha lane of each sample of the stage (OpImageSample{Implicit,Explicit}Lod,
// the Proj forms, OpImageFetch, OpImageRead: lane 3 of a 4-component result; OpImageGather with constant
// component 3: every lane; Dref forms: no alpha) through SSA values as per-lane masks (VectorShuffle,
// CompositeExtract / Insert / Construct, component-wise arithmetic, comparisons, conversions, Select, Phi,
// GLSL.std.450 component-wise instructions), reductions (Dot, Length, matrix products, Any / All, ...: every
// result lane), image operations with a tainted operand (coordinate, LOD...: every result lane), and
// Function / Private memory (per variable lane mask, flow-insensitive: a conservative union), iterated to a
// fixed point. A tainted value reaching an observable use is kYes: a store to any other storage class
// (Output, PhysicalStorageBuffer, ...), a branch / switch condition, a returned value, an image write, a
// store through a pointer indexed by a tainted value outside Function / Private memory. A tainted operand of
// a function call, an unknown instruction or an image of the stage used other than by samples / queries is
// kMaybe. Dead computations on the alpha are kNo.
//
// Result: kNone (the module never samples the stage, every image index resolved and the image of every sample
// traced to a heap), kNo, kYes, kMaybe (unresolved indices, a sample of an untraced image - a lone image
// variable, a function parameter: its stage is unknown, so every stage is kMaybe -, an escape, a malformed
// module). Merge several modules (early / late, stock / override, PS / VS) with NdSpvAlphaMerge (kYes > kMaybe >
// kNo > kNone). Images: OpTypeImage and OpTypeSampledImage elements (a heap of combined image samplers too).
//
// NdSpvSampledAlphaUseStages parses a module once for any set of stages (the census caches all 26 per module:
// one parse instead of one per (module, stage)); NdSpvSampledAlphaUse(words, stage) is its one-stage form.
//
// Pure header: std only (host test quest/m28/tests/g05_tests.cpp). Every function is inline.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

enum class NdSpvAlphaUse : uint8_t { kNone = 0, kNo = 1, kMaybe = 2, kYes = 3 };
inline const char* NdSpvAlphaUseName(NdSpvAlphaUse u) {
  switch (u) {
    case NdSpvAlphaUse::kNone: return "none";
    case NdSpvAlphaUse::kNo: return "no";
    case NdSpvAlphaUse::kMaybe: return "maybe";
    case NdSpvAlphaUse::kYes: return "yes";
  }
  return "?";
}
// kYes > kMaybe > kNo > kNone (the enum order).
inline NdSpvAlphaUse NdSpvAlphaMerge(NdSpvAlphaUse a, NdSpvAlphaUse b) { return a > b ? a : b; }

struct NdSpvAlphaInfo {
  NdSpvAlphaUse use = NdSpvAlphaUse::kNone;
  uint32_t samples = 0;     // sample / fetch / gather / read instructions of the stage
  uint32_t seeds = 0;       // of them, those whose result carries the alpha
  uint32_t unresolved = 0;  // image-heap accesses with an unrecognised index
  uint32_t untraced = 0;    // samples whose image is not traced to an image heap (stage unknown)
  uint32_t passes = 0;      // propagation passes to the fixed point
  uint32_t why_op = 0;      // opcode of the first kYes / kMaybe use (0: none)
  const char* why = "";
};

namespace nd_spv_alpha_detail {
enum : uint32_t {
  kOpUndef = 1, kOpLine = 8, kOpExtInstImport = 11, kOpExtInst = 12, kOpTypeVoid = 19, kOpTypeBool = 20,
  kOpTypeInt = 21, kOpTypeFloat = 22, kOpTypeVector = 23, kOpTypeMatrix = 24, kOpTypeImage = 25,
  kOpTypeSampler = 26, kOpTypeSampledImage = 27, kOpTypeArray = 28, kOpTypeRuntimeArray = 29,
  kOpTypePointer = 32, kOpConstant = 43, kOpFunction = 54, kOpFunctionParameter = 55, kOpFunctionEnd = 56,
  kOpFunctionCall = 57, kOpVariable = 59, kOpLoad = 61, kOpStore = 62, kOpCopyMemory = 63,
  kOpAccessChain = 65, kOpInBoundsAccessChain = 66, kOpPtrAccessChain = 67, kOpVectorExtractDynamic = 77,
  kOpVectorInsertDynamic = 78, kOpVectorShuffle = 79, kOpCompositeConstruct = 80, kOpCompositeExtract = 81,
  kOpCompositeInsert = 82, kOpCopyObject = 83, kOpTranspose = 84, kOpSampledImage = 86,
  kOpImageSampleImplicitLod = 87, kOpImageSampleExplicitLod = 88, kOpImageSampleDrefImplicitLod = 89,
  kOpImageSampleDrefExplicitLod = 90, kOpImageSampleProjImplicitLod = 91, kOpImageSampleProjExplicitLod = 92,
  kOpImageSampleProjDrefImplicitLod = 93, kOpImageSampleProjDrefExplicitLod = 94, kOpImageFetch = 95,
  kOpImageGather = 96, kOpImageDrefGather = 97, kOpImageRead = 98, kOpImageWrite = 99, kOpImage = 100,
  kOpImageQueryLast = 107, kOpConvertUToPtr = 120, kOpBitcast = 124, kOpIAdd = 128,
  kOpVectorTimesScalar = 142, kOpSelect = 169, kOpPhi = 245, kOpLoopMerge = 246, kOpSelectionMerge = 247,
  kOpLabel = 248, kOpBranch = 249, kOpBranchConditional = 250, kOpSwitch = 251, kOpKill = 252,
  kOpReturn = 253, kOpReturnValue = 254, kOpUnreachable = 255, kOpNoLine = 317, kOpCopyLogical = 400,
  kOpTerminateInvocation = 4416, kOpDemoteToHelperInvocation = 5380,
};
enum : uint32_t {
  kScUniformConstant = 0, kScUniform = 2, kScPrivate = 6, kScFunction = 7, kScPushConstant = 9,
};
constexpr uint32_t kTextureStages = 26;  // XenosRecomp TEXTURE_DESCRIPTOR_COUNT (GTA4_RECOMP)
constexpr uint32_t kImageWords = 4 * kTextureStages;
constexpr uint8_t kFull = 0xFu;

struct In {
  uint32_t at = 0, op = 0, n = 0;
};

// Operations whose result lane i depends only on lane i of every operand (a scalar operand of a vector
// result: every lane). Unary / binary arithmetic, comparisons, logic, conversions, bit ops, derivatives.
inline bool LaneWise(uint32_t op) {
  return (op >= 109 && op <= 116) ||   // conversions (FToU .. QuantizeToF16)
         (op >= 126 && op <= 141) ||   // SNegate .. FMod
         (op >= 156 && op <= 168) ||   // IsNan .. LogicalNot
         (op >= 170 && op <= 191) ||   // IEqual .. FUnordGreaterThanEqual
         (op >= 194 && op <= 205) ||   // shifts, bitwise, BitField*, BitReverse, BitCount
         (op >= 207 && op <= 215) ||   // DPdx .. FwidthCoarse
         op == kOpVectorTimesScalar || op == kOpSelect;
}
// OpImageSparse* (305..316, 320; 317 is OpNoLine): a residency code and a texel in a struct.
inline bool Sparse(uint32_t op) { return (op >= 305 && op <= 316) || op == 320; }
// Operations whose every result lane depends on every operand lane.
inline bool Reducing(uint32_t op) {
  return op == kOpTranspose || (op >= 143 && op <= 155);  // matrix products, Dot, carries, Any, All
}
// GLSL.std.450 instructions that are component-wise.
inline bool GlslLaneWise(uint32_t inst) {
  return (inst >= 1 && inst <= 32) || (inst >= 37 && inst <= 50) || inst == 53 || (inst >= 73 && inst <= 75) ||
         (inst >= 79 && inst <= 81);
}
// Instructions with a result type and a result id at words 1 and 2.
inline bool HasTypedResult(uint32_t op) {
  return op == kOpUndef || op == kOpExtInst || (op >= 41 && op <= 46) || (op >= 48 && op <= 52) ||
         op == kOpFunction || op == kOpFunctionParameter || op == kOpFunctionCall || op == kOpVariable ||
         op == 60 || op == kOpLoad || (op >= 65 && op <= 70) || (op >= 77 && op <= 84) ||
         (op >= 86 && op <= 98) || (op >= 100 && op <= 107) || (op >= 109 && op <= 205) ||
         (op >= 207 && op <= 215) || op == kOpPhi || (op >= 305 && op <= 316) || op == 318 || op == 320 ||
         op == kOpCopyLogical;
}
// Instructions that never consume a value (module layout, debug, types, constants, control flow without
// operands).
inline bool Inert(uint32_t op) {
  return op <= 8 || op == 10 || op == kOpExtInstImport || (op >= 14 && op <= 17) || (op >= 19 && op <= 39) || (op >= 41 && op <= 46) ||
         (op >= 48 && op <= 52) || op == kOpFunction || op == kOpFunctionParameter || op == kOpFunctionEnd ||
         (op >= 71 && op <= 75) || op == kOpLoopMerge || op == kOpSelectionMerge || op == kOpLabel ||
         op == kOpBranch || op == kOpKill || op == kOpReturn || op == kOpUnreachable || op == kOpNoLine ||
         (op >= 330 && op <= 332) || op == kOpTerminateInvocation || op == kOpDemoteToHelperInvocation ||
         op == 5632 || op == 5633;
}
}  // namespace nd_spv_alpha_detail

// The stages of `stage_mask` (bit s: guest texture stage s, any dimension) in one parse of the module: infos[s]
// (26 entries) is written for every stage of the mask.
inline void NdSpvSampledAlphaUseStages(const std::vector<uint32_t>& words, uint32_t stage_mask,
                                       NdSpvAlphaInfo* infos) {
  using namespace nd_spv_alpha_detail;
  stage_mask &= (1u << kTextureStages) - 1u;
  const auto fail_all = [&](const char* why) {
    for (uint32_t s = 0; s < kTextureStages; ++s)
      if (stage_mask >> s & 1u) {
        infos[s] = NdSpvAlphaInfo{};
        infos[s].use = NdSpvAlphaUse::kMaybe;
        infos[s].why = why;
      }
  };
  if (!stage_mask) return;
  if (words.size() < 5 || words[0] != 0x07230203u) return fail_all("header");
  const uint32_t bound = words[3];
  if (bound == 0 || bound > (1u << 22)) return fail_all("bound");
  std::vector<In> ins;
  ins.reserve(words.size() / 4);
  for (size_t i = 5; i < words.size();) {
    const uint32_t n = words[i] >> 16, op = words[i] & 0xFFFFu;
    if (n == 0 || i + n > words.size()) return fail_all("length");
    ins.push_back({uint32_t(i), op, n});
    i += n;
  }
  const auto W = [&](const In& in, uint32_t k) -> uint32_t { return k < in.n ? words[in.at + k] : 0u; };
  const auto valid = [&](uint32_t id) { return id != 0 && id < bound; };

  // ---- definitions, types, constants ----
  std::vector<int32_t> def(bound, -1);
  std::vector<uint32_t> type_of(bound, 0);
  std::vector<uint8_t> comps(bound, 0);       // type id -> 1 scalar, 2..4 vector, 0 other
  std::vector<uint8_t> is_const(bound, 0);
  std::vector<uint32_t> const_lo(bound, 0), const_hi(bound, 0);
  std::vector<uint32_t> var_sc(bound, UINT32_MAX), var_pointee(bound, 0);
  std::vector<uint32_t> ptr_pointee(bound, 0);  // pointer type id -> pointee type
  std::vector<uint8_t> image_elem(bound, 0);    // type id: 1 image, 2 sampler (arrays of them: their element)
  std::vector<uint8_t> in_fn(ins.size(), 0);
  bool function = false;
  for (size_t k = 0; k < ins.size(); ++k) {
    const In& in = ins[k];
    const uint32_t op = in.op;
    if (op == kOpFunction) function = true;
    in_fn[k] = function ? 1 : 0;
    if (op == kOpFunctionEnd) function = false;
    switch (op) {
      case kOpTypeBool:
      case kOpTypeInt:
      case kOpTypeFloat:
        if (valid(W(in, 1))) comps[W(in, 1)] = 1;
        break;
      case kOpTypeVector:
        if (valid(W(in, 1))) comps[W(in, 1)] = uint8_t(W(in, 3) <= 4 ? W(in, 3) : 0);
        break;
      case kOpTypeImage:
        if (valid(W(in, 1))) image_elem[W(in, 1)] = 1;
        break;
      case kOpTypeSampledImage:  // (a combined image sampler: an image of its stage)
        if (valid(W(in, 1))) image_elem[W(in, 1)] = 1;
        break;
      case kOpTypeSampler:
        if (valid(W(in, 1))) image_elem[W(in, 1)] = 2;
        break;
      case kOpTypeArray:
      case kOpTypeRuntimeArray:
        if (valid(W(in, 1)) && valid(W(in, 2))) image_elem[W(in, 1)] = image_elem[W(in, 2)];
        break;
      case kOpTypePointer:
        if (valid(W(in, 1))) ptr_pointee[W(in, 1)] = W(in, 3);
        break;
      default:
        break;
    }
    if (HasTypedResult(op) && in.n >= 3) {
      const uint32_t r = W(in, 2);
      if (!valid(r)) return fail_all("id");
      def[r] = int32_t(k);
      type_of[r] = W(in, 1);
      if (op == kOpConstant) {
        is_const[r] = 1;
        const_lo[r] = W(in, 3);
        const_hi[r] = in.n >= 5 ? W(in, 4) : 0u;
      } else if (op == kOpVariable) {
        var_sc[r] = W(in, 3);
        const uint32_t pt = W(in, 1);
        var_pointee[r] = valid(pt) ? ptr_pointee[pt] : 0u;
      }
    }
  }
  const auto ncomp = [&](uint32_t id) -> uint32_t {
    const uint32_t t = valid(id) ? type_of[id] : 0u;
    return valid(t) ? comps[t] : 0u;
  };
  const auto full_of = [&](uint32_t id) -> uint8_t {
    const uint32_t c = ncomp(id);
    return c >= 1 && c <= 4 ? uint8_t((1u << c) - 1u) : kFull;
  };
  const auto at = [&](uint32_t id) -> const In* {
    return valid(id) && def[id] >= 0 ? &ins[size_t(def[id])] : nullptr;
  };
  const auto skip_copies = [&](uint32_t id) {
    for (int guard = 0; guard < 8; ++guard) {
      const In* d = at(id);
      if (!d || (d->op != kOpCopyObject && d->op != kOpCopyLogical)) break;
      id = W(*d, 3);
    }
    return id;
  };
  const auto cval = [&](uint32_t id, uint64_t& v) {
    id = skip_copies(id);
    if (!valid(id) || !is_const[id]) return false;
    v = uint64_t(const_lo[id]) | uint64_t(const_hi[id]) << 32;
    return true;
  };
  // base = OpLoad(OpAccessChain(push constant variable, 2))
  const auto is_shared_base = [&](uint32_t id) {
    const In* d = at(skip_copies(id));
    if (!d || d->op != kOpLoad) return false;
    const In* p = at(W(*d, 3));
    if (!p || (p->op != kOpAccessChain && p->op != kOpInBoundsAccessChain) || p->n != 5) return false;
    const uint32_t var = W(*p, 3);
    uint64_t member = 0;
    return valid(var) && var_sc[var] == kScPushConstant && cval(W(*p, 4), member) && member == 2;
  };
  // The shared-constant word an index value reads, or -1.
  const auto word_of = [&](uint32_t index) -> int64_t {
    const In* d = at(skip_copies(index));
    if (!d) return -1;
    if (d->op == kOpLoad) {  // BDA form
      const In* p = at(W(*d, 3));
      if (!p || (p->op != kOpBitcast && p->op != kOpConvertUToPtr)) return -1;
      const uint32_t addr = skip_copies(W(*p, 3));
      if (is_shared_base(addr)) return 0;
      const In* a = at(addr);
      if (!a || a->op != kOpIAdd) return -1;
      uint64_t c = 0;
      if (cval(W(*a, 3), c) && is_shared_base(W(*a, 4))) return c % 4 ? -1 : int64_t(c / 4);
      if (cval(W(*a, 4), c) && is_shared_base(W(*a, 3))) return c % 4 ? -1 : int64_t(c / 4);
      return -1;
    }
    if (d->op == kOpCompositeExtract && d->n == 5) {  // UBO form
      const In* l = at(skip_copies(W(*d, 3)));
      if (!l || l->op != kOpLoad) return -1;
      const In* p = at(W(*l, 3));
      if (!p || (p->op != kOpAccessChain && p->op != kOpInBoundsAccessChain)) return -1;
      const uint32_t var = W(*p, 3);
      if (!valid(var) || var_sc[var] != kScUniform) return -1;
      uint64_t first = 0, e = 0;
      if (p->n == 6) {
        if (!cval(W(*p, 4), first) || first != 0 || !cval(W(*p, 5), e)) return -1;
      } else if (p->n == 5) {
        if (!cval(W(*p, 4), e)) return -1;
      } else {
        return -1;
      }
      return int64_t(e) * 4 + int64_t(W(*d, 4));
    }
    return -1;
  };

  // ---- images (every stage at once) ----
  // img_of: 1 + stage of an image / sampled image / heap pointer of a resolved heap access, kImgUnresolved for an
  // unresolved one, 0 not an image of a heap.
  constexpr uint8_t kImgUnresolved = 0xFFu;
  std::vector<uint8_t> img_of(bound, 0);
  uint32_t unresolved = 0, untraced = 0, stages_seen = 0;
  for (size_t k = 0; k < ins.size(); ++k) {
    const In& in = ins[k];
    if (!in_fn[k]) continue;
    switch (in.op) {
      case kOpAccessChain:
      case kOpInBoundsAccessChain: {
        const uint32_t base = W(in, 3);
        if (!valid(base) || var_sc[base] != kScUniformConstant || !valid(var_pointee[base])) break;
        if (image_elem[var_pointee[base]] != 1) break;  // (a sampler heap, or not an array of images)
        const int64_t w = in.n >= 5 ? word_of(W(in, 4)) : -1;
        if (w < 0 || w >= int64_t(kImageWords)) {
          ++unresolved;
          if (valid(W(in, 2))) img_of[W(in, 2)] = kImgUnresolved;
          break;
        }
        const uint32_t st = uint32_t(w) % kTextureStages;
        if (valid(W(in, 2))) img_of[W(in, 2)] = uint8_t(1u + st);
        stages_seen |= 1u << st;
        break;
      }
      case kOpLoad:
      case kOpCopyObject:
      case kOpSampledImage:
      case kOpImage:
        if (valid(W(in, 3)) && img_of[W(in, 3)] && valid(W(in, 2))) img_of[W(in, 2)] = img_of[W(in, 3)];
        break;
      default:
        if (((in.op >= kOpImageSampleImplicitLod && in.op <= kOpImageRead) || Sparse(in.op)) && in.n >= 4 &&
            (!valid(W(in, 3)) || !img_of[W(in, 3)]))
          ++untraced;  // (an image not from a heap: its stage is unknown)
        break;
    }
  }

  // One stage (everything below), for every stage of the mask in turn.
  const auto run = [&](uint32_t stage) -> NdSpvAlphaInfo {
  NdSpvAlphaInfo out;
  out.unresolved = unresolved;
  out.untraced = untraced;
  bool yes = false, maybe = false;
  const auto note = [&](bool definite, uint32_t op, const char* why) {
    if (definite) {
      if (!yes) {
        out.why_op = op;
        out.why = why;
      }
      yes = true;
    } else {
      if (!yes && !maybe) {
        out.why_op = op;
        out.why = why;
      }
      maybe = true;
    }
  };
  const auto give_up = [&](const char* why) {
    out.use = NdSpvAlphaUse::kMaybe;
    out.why = why;
    return out;
  };
  const auto is_stage = [&](uint32_t id) { return valid(id) && img_of[id] == 1u + stage; };
  // (no access of the stage: nothing to propagate)
  if (!(stages_seen >> stage & 1u)) {
    if (unresolved || untraced) {
      out.use = NdSpvAlphaUse::kMaybe;
      out.why = untraced ? "untraced" : "unresolved";
    }
    return out;
  }

  // ---- seeds ----
  std::vector<uint8_t> mask(bound, 0), ptr_taint(bound, 0);
  for (size_t k = 0; k < ins.size(); ++k) {
    const In& in = ins[k];
    if (!in_fn[k]) continue;
    const uint32_t op = in.op;
    const bool sample = (op >= kOpImageSampleImplicitLod && op <= kOpImageRead) || Sparse(op);
    if (!sample || in.n < 4 || !is_stage(W(in, 3))) continue;
    ++out.samples;
    const uint32_t r = W(in, 2);
    switch (op) {
      case kOpImageSampleImplicitLod:
      case kOpImageSampleExplicitLod:
      case kOpImageSampleProjImplicitLod:
      case kOpImageSampleProjExplicitLod:
      case kOpImageFetch:
      case kOpImageRead:
        if (ncomp(r) == 4) {
          mask[r] = 8;
          ++out.seeds;
        }
        break;
      case kOpImageGather: {
        uint64_t c = 0;
        if (in.n < 6 || !cval(W(in, 5), c)) {
          note(false, op, "gather-component");
        } else if (c == 3) {
          mask[r] = full_of(r);
          ++out.seeds;
        }
        break;
      }
      case kOpImageSampleDrefImplicitLod:
      case kOpImageSampleDrefExplicitLod:
      case kOpImageSampleProjDrefImplicitLod:
      case kOpImageSampleProjDrefExplicitLod:
      case kOpImageDrefGather:
        break;  // (a depth comparison: no alpha)
      default:
        note(false, op, "sparse");  // (a residency struct)
        break;
    }
  }
  // Images of the stage used other than by the image chain, samples and queries.
  for (size_t k = 0; k < ins.size(); ++k) {
    const In& in = ins[k];
    if (!in_fn[k] || Inert(in.op)) continue;
    const uint32_t op = in.op;
    if (op == kOpLoad || op == kOpCopyObject || op == kOpSampledImage || op == kOpImage ||
        (op >= kOpImageSampleImplicitLod && op <= kOpImageQueryLast && op != kOpImageWrite) || Sparse(op))
      continue;
    const uint32_t first = HasTypedResult(op) ? 3u : 1u;
    for (uint32_t j = first; j < in.n; ++j) {
      const uint32_t id = W(in, j);
      if (is_stage(id) && def[id] >= 0 && ins[size_t(def[id])].op != kOpAccessChain &&
          ins[size_t(def[id])].op != kOpInBoundsAccessChain) {
        note(false, op, "image-escape");
        break;
      }
    }
  }

  if (out.seeds == 0) {
    if (maybe || out.unresolved || out.untraced) {
      out.use = NdSpvAlphaUse::kMaybe;
      if (!*out.why) out.why = out.untraced ? "untraced" : "unresolved";
    } else {
      out.use = out.samples ? NdSpvAlphaUse::kNo : NdSpvAlphaUse::kNone;
    }
    return out;
  }

  // ---- pointers into Function / Private memory ----
  // root: the variable; lane: -1 the whole variable, 0..3 one component of a vector variable, -2 a part.
  std::vector<uint32_t> root(bound, 0);
  std::vector<int8_t> lane(bound, -1);
  for (size_t k = 0; k < ins.size(); ++k) {
    const In& in = ins[k];
    if (in.op == kOpVariable && valid(W(in, 2)) &&
        (var_sc[W(in, 2)] == kScFunction || var_sc[W(in, 2)] == kScPrivate)) {
      root[W(in, 2)] = W(in, 2);
      lane[W(in, 2)] = -1;
    } else if ((in.op == kOpAccessChain || in.op == kOpInBoundsAccessChain) && in.n >= 4) {
      const uint32_t base = W(in, 3), r = W(in, 2);
      if (!valid(base) || !root[base]) continue;
      root[r] = root[base];
      lane[r] = -2;
      uint64_t c = 0;
      const uint32_t v = root[base];
      if (lane[base] == -1 && in.n == 5 && valid(var_pointee[v]) && comps[var_pointee[v]] >= 2 &&
          cval(W(in, 4), c) && c < 4)
        lane[r] = int8_t(c);
    }
  }
  std::vector<uint8_t> var_mask(bound, 0);
  const auto m = [&](uint32_t id) -> uint8_t { return valid(id) ? mask[id] : uint8_t(0); };
  // Lane mask of operand `x` as seen by a lane-wise result `r`.
  const auto lw = [&](uint32_t x, uint32_t r) -> uint8_t {
    const uint8_t v = m(x);
    if (!v) return 0;
    return ncomp(x) == ncomp(r) && ncomp(r) >= 1 ? v : full_of(r);
  };

  // ---- propagation to the fixed point ----
  bool changed = true;
  uint32_t glsl = 0;
  for (const In& in : ins)
    if (in.op == kOpExtInstImport && in.n >= 3) {
      const char* name = reinterpret_cast<const char*>(&words[in.at + 2]);
      const size_t bytes = size_t(in.n - 2) * 4;
      if (bytes >= 13 && std::memcmp(name, "GLSL.std.450", 13) == 0) glsl = W(in, 1);
    }
  const auto set = [&](uint32_t r, uint8_t v) {
    if (!valid(r) || !v) return;
    const uint8_t old = mask[r];
    mask[r] = uint8_t(old | v);
    if (mask[r] != old) changed = true;
  };
  const auto set_var = [&](uint32_t v, uint8_t bits) {
    if (!valid(v) || !bits) return;
    const uint8_t old = var_mask[v];
    var_mask[v] = uint8_t(old | bits);
    if (var_mask[v] != old) changed = true;
  };
  const auto set_ptr = [&](uint32_t r) {
    if (!valid(r) || ptr_taint[r]) return;
    ptr_taint[r] = 1;
    changed = true;
  };
  const auto any_operand = [&](const In& in, uint32_t first) {
    for (uint32_t j = first; j < in.n; ++j)
      if (m(W(in, j))) return true;
    return false;
  };
  while (changed) {
    changed = false;
    if (++out.passes > 64) return give_up("passes");
    for (size_t k = 0; k < ins.size(); ++k) {
      const In& in = ins[k];
      if (!in_fn[k] || Inert(in.op)) continue;
      const uint32_t op = in.op;
      const uint32_t r = HasTypedResult(op) ? W(in, 2) : 0u;
      switch (op) {
        case kOpVariable:
          if (in.n >= 5 && m(W(in, 4))) {
            if (root[r]) set_var(r, m(W(in, 4)));
            else note(true, op, "initializer");
          }
          break;
        case kOpLoad: {
          const uint32_t p = W(in, 3);
          if (valid(p) && ptr_taint[p]) set(r, full_of(r));
          if (valid(p) && root[p]) {
            const uint8_t vm = var_mask[root[p]];
            if (!vm) break;
            if (lane[p] == -1) set(r, uint8_t(vm & full_of(r)) ? uint8_t(vm & full_of(r)) : full_of(r));
            else if (lane[p] >= 0) set(r, (vm >> lane[p]) & 1u ? full_of(r) : uint8_t(0));
            else set(r, full_of(r));
          }
          break;
        }
        case kOpStore: {
          const uint32_t p = W(in, 1), v = W(in, 2);
          const bool tainted_ptr = valid(p) && ptr_taint[p];
          const uint8_t vm = m(v);
          if (!vm && !tainted_ptr) break;
          if (valid(p) && root[p]) {
            if (tainted_ptr) set_var(root[p], kFull);
            else if (lane[p] == -1) set_var(root[p], vm);
            else if (lane[p] >= 0) set_var(root[p], uint8_t(1u << lane[p]));
            else set_var(root[p], kFull);
          } else if (valid(p) && def[p] >= 0 && ins[size_t(def[p])].op == kOpVariable) {
            note(true, op, tainted_ptr ? "store-address" : "store");
          } else if (valid(p) && def[p] >= 0 &&
                     (ins[size_t(def[p])].op == kOpAccessChain || ins[size_t(def[p])].op == kOpInBoundsAccessChain ||
                      ins[size_t(def[p])].op == kOpPtrAccessChain || ins[size_t(def[p])].op == kOpBitcast ||
                      ins[size_t(def[p])].op == kOpConvertUToPtr)) {
            note(true, op, tainted_ptr ? "store-address" : "store");
          } else {
            note(false, op, "store-pointer");
          }
          break;
        }
        case kOpCopyMemory:
          if (valid(W(in, 2)) && ((root[W(in, 2)] && var_mask[root[W(in, 2)]]) || ptr_taint[W(in, 2)]))
            note(false, op, "copy-memory");
          break;
        case kOpAccessChain:
        case kOpInBoundsAccessChain:
        case kOpPtrAccessChain:
          if (any_operand(in, 4) || (valid(W(in, 3)) && ptr_taint[W(in, 3)])) set_ptr(r);
          break;
        case kOpConvertUToPtr:
        case kOpBitcast:
          if (op == kOpConvertUToPtr || (valid(type_of[r]) && ptr_pointee[type_of[r]])) {
            if (m(W(in, 3))) set_ptr(r);
          } else {
            set(r, ncomp(W(in, 3)) == ncomp(r) ? m(W(in, 3)) : (m(W(in, 3)) ? full_of(r) : uint8_t(0)));
          }
          break;
        case kOpVectorShuffle: {
          const uint32_t a = W(in, 3), b = W(in, 4), na = ncomp(a);
          uint8_t v = 0;
          for (uint32_t j = 5; j < in.n; ++j) {
            const uint32_t c = W(in, j);
            if (c == 0xFFFFFFFFu) continue;
            const bool hit = c < na ? (m(a) >> c) & 1u : (m(b) >> (c - na)) & 1u;
            if (hit) v |= uint8_t(1u << (j - 5));
          }
          set(r, uint8_t(v & full_of(r)));
          break;
        }
        case kOpCompositeConstruct: {
          if (ncomp(r) >= 2) {
            uint32_t off = 0;
            uint8_t v = 0;
            for (uint32_t j = 3; j < in.n; ++j) {
              const uint32_t x = W(in, j), nx = ncomp(x) ? ncomp(x) : 1u;
              const uint8_t xm = m(x) ? (ncomp(x) ? m(x) : uint8_t((1u << nx) - 1u)) : uint8_t(0);
              v |= uint8_t(xm << off);
              off += nx;
            }
            set(r, uint8_t(v & full_of(r)));
          } else if (any_operand(in, 3)) {
            set(r, full_of(r));
          }
          break;
        }
        case kOpCompositeExtract: {
          const uint32_t c = W(in, 3);
          if (!m(c)) break;
          if (ncomp(c) >= 2 && in.n == 5) set(r, (m(c) >> W(in, 4)) & 1u ? full_of(r) : uint8_t(0));
          else set(r, full_of(r));
          break;
        }
        case kOpCompositeInsert: {
          const uint32_t obj = W(in, 3), c = W(in, 4);
          if (ncomp(c) >= 2 && in.n == 6 && W(in, 5) < 4) {
            const uint32_t k3 = W(in, 5);
            set(r, uint8_t((m(c) & ~(1u << k3)) | (m(obj) ? (1u << k3) : 0u)));
          } else if (m(c) || m(obj)) {
            set(r, full_of(r));
          }
          break;
        }
        case kOpVectorExtractDynamic:
          if (m(W(in, 3)) || m(W(in, 4))) set(r, full_of(r));
          break;
        case kOpVectorInsertDynamic:
          if (m(W(in, 5)) || m(W(in, 4))) set(r, full_of(r));
          else set(r, m(W(in, 3)));
          break;
        case kOpCopyObject:
        case kOpCopyLogical:
          set(r, m(W(in, 3)));
          break;
        case kOpPhi:
          for (uint32_t j = 3; j < in.n; j += 2) set(r, lw(W(in, j), r));
          break;
        case kOpExtInst: {
          if (!any_operand(in, 5)) break;
          if (W(in, 3) == glsl && GlslLaneWise(W(in, 4))) {
            uint8_t v = 0;
            for (uint32_t j = 5; j < in.n; ++j) v |= lw(W(in, j), r);
            set(r, v);
          } else if (W(in, 3) == glsl && (W(in, 4) == 35 || W(in, 4) == 51)) {  // Modf / Frexp: an out pointer
            set(r, full_of(r));
            note(false, op, "ext-pointer");
          } else {
            set(r, full_of(r));
          }
          break;
        }
        case kOpSampledImage:
        case kOpImage:
          break;
        case kOpImageWrite:
          if (any_operand(in, 1)) note(true, op, "image-write");
          break;
        case kOpFunctionCall:
          if (any_operand(in, 4)) note(false, op, "call");
          break;
        case kOpBranchConditional:
        case kOpSwitch:
          if (m(W(in, 1))) note(true, op, "branch");
          break;
        case kOpReturnValue:
          if (m(W(in, 1))) note(true, op, "return");
          break;
        default:
          if (LaneWise(op)) {
            uint8_t v = 0;
            for (uint32_t j = 3; j < in.n; ++j) v |= lw(W(in, j), r);
            set(r, v);
          } else if (Reducing(op) || (op >= kOpImageSampleImplicitLod && op <= kOpImageQueryLast) || Sparse(op)) {
            if (any_operand(in, 3)) set(r, full_of(r));
          } else if (any_operand(in, r ? 3u : 1u)) {
            note(false, op, "unknown");
            if (r) set(r, full_of(r));
          }
          break;
      }
    }
  }
  out.use = yes ? NdSpvAlphaUse::kYes
                : (maybe || out.unresolved || out.untraced) ? NdSpvAlphaUse::kMaybe : NdSpvAlphaUse::kNo;
  if (out.use == NdSpvAlphaUse::kMaybe && !*out.why) out.why = out.untraced ? "untraced" : "unresolved";
  return out;
  };
  for (uint32_t s = 0; s < kTextureStages; ++s)
    if (stage_mask >> s & 1u) infos[s] = run(s);
}

// One stage (0..25).
inline NdSpvAlphaInfo NdSpvSampledAlphaUse(const std::vector<uint32_t>& words, uint32_t stage) {
  if (stage >= nd_spv_alpha_detail::kTextureStages) {
    NdSpvAlphaInfo out;
    out.use = NdSpvAlphaUse::kMaybe;
    out.why = "stage";
    return out;
  }
  std::array<NdSpvAlphaInfo, nd_spv_alpha_detail::kTextureStages> infos{};
  NdSpvSampledAlphaUseStages(words, 1u << stage, infos.data());
  return infos[stage];
}
// Every stage: uses[s] (one parse).
inline void NdSpvSampledAlphaUseAll(const std::vector<uint32_t>& words,
                                    std::array<NdSpvAlphaUse, nd_spv_alpha_detail::kTextureStages>& uses) {
  std::array<NdSpvAlphaInfo, nd_spv_alpha_detail::kTextureStages> infos{};
  NdSpvSampledAlphaUseStages(words, (1u << nd_spv_alpha_detail::kTextureStages) - 1u, infos.data());
  for (uint32_t s = 0; s < nd_spv_alpha_detail::kTextureStages; ++s) uses[s] = infos[s].use;
}
