// The attenuation / cone early-out of the local-light contribution pixel shaders (families ps4,
// ps5, ps6, ps9, ps14 of nd_light_families.h), a SPIR-V post-pass on the FINAL modules (after the
// colour-output epilogue, legacy mul, set remap, watchdog, UBO constants, the stereo patch, relaxed
// precision and the R7 BDA fix), applied last.
//
// WHAT IT INSERTS. In front of the light body (the function main() calls first; the
// translated microcode), at the first OpImageSample* of the body's first block:
//   * a clone of the depth tap: the slice of pure instructions that builds the sampled
//     image of the depth stage (texture index = shared word stage >> 2, component
//     stage & 3; the title's sampler; bias) and the sample itself on the SAME uv the
//     body computed before that point (the uv definitions dominate the insertion);
//   * its own fp32 predicate (never a copy of the body's instructions, so FMA contraction
//     differences between the copies do not matter; the thresholds have a margin of
//     orders of magnitude over fp32 rounding):
//       lin = tz * c[proj].z + c[proj].w;  rcp = 1 / (v0.w * lin)
//       P   = (c15 + c12 * eye) + rcp * v0.xyz        (eye: push member at offset 160,
//                                                        exactly the stereo patch's form)
//       L   = v2.xyz - P;  d2 = dot(L, L)
//       E   = d2 * v1.y >= T  &&  d2 < 3e38            (T = 0.44, ps9 0.43)
//             && S * v1.y <= 7e5,  S = |c15 + c12 * eye|^2 + |rcp * v0.xyz|^2
//                (L = v2 - P cancels world-size values; see the predicate)
//     optional cone (spec.cone):
//       E  |= v1.w > 0 && (dot(L, v3.xyz) * inversesqrt(d2) - v1.z) <= -m && d2 < 3e38,
//             m = 1e-4 + 1e-5 * sqrt(S) * inversesqrt(d2) * (1 + |v3.xyz|)
//     (the spec's form multiplied the cone term by v1.w; the margin is put on the
//     un-scaled term here so a large v1.w cannot eat it: any v1.w > 0 times a value
//     <= -1e-4 saturates to +0 exactly as the body's sat() does). NaN anywhere makes the
//     ordered compares false: no early-out (conservative).
//   * OpSelectionMerge %cont None; OpBranchConditional %E %early %cont, where
//       mode 1: %early = OpKill
//       mode 2: %early = store (-0, -0, -0, -0) to the Location 0 output, all-ones to
//               gl_SampleMask[0] when the body writes it, OpReturn from the body (main's
//               epilogue then scales and clamps as for any other value)
//       mode 3: as mode 2 with (-0, -0, -0, A): A = the body's own Location 0 .w (see
//               MODE 3 below); a module whose A cannot be cloned is refused (late path)
//     and %cont holds the rest of the original first block unchanged; OpPhi parents that
//     named the first block are renamed to %cont.
// The body itself is word-for-word the original: where E is false the module computes
// exactly what it computed before.
//
// NEGATIVE CONTROL (gta4_quest_nd_light_earlyout | 0x100, spec.biased): the same patch with the
// attenuation threshold T lowered to kNdEoBiasedThreshold / _Ps9 (0.4115;
// ps9 0.4056), i.e. E where the body's RGB factor sat(att - 0.1) (ps9: sat(a1 - 1/3)) is
// BELOW 0.02 instead of zero: in the shell T_biased <= d2 v1.y < 0.4377 (ps9 0.4227) the
// factor lies in (0, 0.02) and the control kills / zeroes a non-zero contribution. It is a
// planted defect: O0 must report rgb_diff > 0 with it (never a mode to ship). Only the
// threshold constant differs from the exact module (cone, guard, structure identical).
//
// MODE 3 (note): the HDR alpha. Lights write a >= 0.5 / {0, 1} alpha wherever they rasterise
// (ONE/ONE ADD); kill / -0 add none, so modes 1 / 2 change HDR .a where E fires.
// Mode 3 writes the body's own alpha. A is found in the SPIR-V, not assumed: the value of
// the body's single OpStore to the Location 0 output, component 3, resolved backwards
// through the translator's Function-variable registers (a load takes the reaching store of
// its component: the last one before it in its own block, else the last one in its nearest
// dominator that has one; refused when a non-dominating block stores that component, or a
// later store in the load's block can come round a cycle), OpCompositeConstruct / OpVectorShuffle /
// OpCompositeExtract / OpCompositeInsert. Component-wise arithmetic is cloned per component
// (the same opcode, decorations copied, OpVectorTimesScalar as OpFMul); a value the body
// computed before the insertion point is reused as is; read-only loads (Input, Uniform,
// PushConstant, UniformConstant) and texture taps are cloned whole, an implicit-LOD tap as
// an explicit LOD 0 tap without the bias (in the early block the derivatives would be
// undefined; with the sampler gate of earlier - one mip level, min == mag filter - the texel and
// the filter do not depend on the LOD, so the value is the body's). Anything else (a store through
// a non-constant chain, a Function pointer escaping, a PhysicalStorageBuffer load, an unknown
// opcode, > kNdEoAlphaMaxOps cloned instructions) refuses the module. As built
// (nd_earlyout_tests.cpp prints the resolved formulas):
//   ps4, ps14  A = NMax(sat(g.z * g.z + 0.5))      (g: G-buffer stage 2 / 4; ps14 after the
//                                                   cookie branches, via the merge block)
//   ps5, ps9   A = [x >= 7.9] in {0, 1}, x = 255 g.z - flush(128 [255 g.z >= 128]) (stage 5 / 4)
//   ps6        A = [7.9 > x] * NMax(sat(g'.z * g'.z + 0.5))  (x as ps5, g' stage 2)
// The {0, 1} part is contraction-proof (host: every fp32 g, FMA or not); g * g + 0.5 is
// not (FMA vs separate rounding differ on 143 of 1786 unorm8 +-3 ulp inputs): there the
// clone relies on the driver contracting the identical expression alike (the O0 a_diff).
// Unlike modes 1 / 2 (-0 adds nothing to any channel, whatever the body would have done),
// mode 3 also needs the body to reach its store with a full sample mask on E pixels: its
// tail has the alpha test (`discard`, spec constant 0 bit 1) and the A2C mask (shared word
// 46.x bit 0x100) on A. Both are off for every early-out draw: nd_la.inc refuses a draw with
// alpha_test_enable or alpha_to_mask_enable (verdict light-alpha, before the early-out), and
// with A2C off the body writes gl_SampleMask[0] = -1, the all-ones the early block writes.
//
// WHY E IMPLIES A ZERO RGB IN THE BODY: E means a0 = sat(1 - d2 * v1.y)
// <= 0.56 (ps9: a1 = a0^2 <= 0.3249), hence att = a1^2 <= 0.0983 < 0.1 and the body's
// sat(att - 0.1) (ps9: sat(a1 - 1/3)) is +0, or spot = sat(v1.w * (..)) = +0; every other
// factor of the RGB product is finite, so RGB is a signed zero (and kill / -0 are
// identities of the fp16 ONE/ONE blend).
//
// Any surprise (several entry points, a RelaxedPrecision decoration, no body call, no
// Location 0..3 v4 inputs, the
// depth tap not found or its slice reading Function / PhysicalStorageBuffer memory, a
// variable after the insertion point, missing bank / push members) returns a status
// other than kPatched and leaves `words` untouched: the light then runs without the
// early-out (also exact).
//
// Pure header: <cstdint>, <cstring>, <vector> only; no Vulkan, no renderer types (host
// tests include it). Included at global scope by graphics_system.cpp.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "nd_light_families.h"

namespace quest_nd {

struct NdEarlyOutSpec {
  uint8_t family = 0;        // NdFamily (kNdFamPs4 .. kNdFamPs14); 0 = no early-out
  uint8_t depth_stage = 0;   // texture stage of the scene depth (G-buffer depth alias)
  uint16_t screen_reg = 0;   // PS register of the uv scale (informational: the uv is reused)
  uint16_t proj_reg = 0;     // PS register whose .z / .w linearise the depth
  float threshold = 0.0f;    // E: d2 * v1.y >= threshold
  bool cone = false;         // add the spot-cone term
  uint8_t mode = 0;          // 1 kill, 2 write -0 and return, 3 write (-0, -0, -0, A) and return
  bool biased = false;       // negative control: threshold lowered (NOT exact)
};

// Negative-control thresholds: E where the body's RGB factor is < 0.02. ps4/5/6/14: (1 - q)^4 -
//   0.1 = 0.02 <=> q = 1 - 0.12^(1/4) = 0.411428; 0.4115 -> 0.01995
//   ps9:        (1 - q)^2 - 1/3 = 0.02 <=> q = 1 - 0.353333^(1/2) = 0.405582; 0.4056 -> 0.01998
inline constexpr float kNdEoBiasedThreshold = 0.4115f;
inline constexpr float kNdEoBiasedThresholdPs9 = 0.4056f;

enum class NdEarlyOutStatus : uint8_t {
  kPatched,
  kNotFragment,
  kNoBody,
  kNoInputs,
  kNoDepthTap,
  kUnsupported,
  kInvalid,
};

inline const char* NdEarlyOutStatusName(NdEarlyOutStatus status) {
  switch (status) {
    case NdEarlyOutStatus::kPatched: return "patched";
    case NdEarlyOutStatus::kNotFragment: return "not-fragment";
    case NdEarlyOutStatus::kNoBody: return "no-body";
    case NdEarlyOutStatus::kNoInputs: return "no-inputs";
    case NdEarlyOutStatus::kNoDepthTap: return "no-depth-tap";
    case NdEarlyOutStatus::kUnsupported: return "unsupported";
    case NdEarlyOutStatus::kInvalid: return "invalid";
  }
  return "?";
}

// Family table. mode 0 or an unknown hash gives family 0. `biased` (the negative
// control of the earlier version) only replaces the threshold.
inline NdEarlyOutSpec NdEarlyOutSpecFor(uint64_t ps_hash, uint8_t mode, bool cone,
                                        bool biased = false) {
  NdEarlyOutSpec spec;
  spec.mode = mode;
  spec.cone = cone;
  spec.biased = biased;
  const NdFamily family = NdFamilyOfPs(ps_hash);
  switch (family) {
    case kNdFamPs4:
    case kNdFamPs5:
    case kNdFamPs6:
      spec.depth_stage = 4;
      spec.screen_reg = 208;
      spec.proj_reg = 209;
      spec.threshold = biased ? kNdEoBiasedThreshold : 0.44f;  // att <= 0.1 <=> d2 * v1.y >= 0.437659
      break;
    case kNdFamPs9:
      spec.depth_stage = 2;
      spec.screen_reg = 208;
      spec.proj_reg = 209;
      spec.threshold = biased ? kNdEoBiasedThresholdPs9 : 0.43f;  // a1 <= 1/3 <=> d2 * v1.y >= 0.422650
      break;
    case kNdFamPs14:
      spec.depth_stage = 5;
      spec.screen_reg = 212;
      spec.proj_reg = 213;
      spec.threshold = biased ? kNdEoBiasedThreshold : 0.44f;
      break;
    default:
      return spec;
  }
  if (mode >= 1 && mode <= 3) spec.family = uint8_t(family);
  return spec;
}

// What the patch did (for logs and host tests).
struct NdEarlyOutInfo {
  const char* why = "";       // reason of a non-kPatched status
  uint32_t slice = 0;         // instructions cloned for the depth tap (the sample included)
  uint32_t added_words = 0;
  uint32_t insert_word = 0;   // word offset of the branch's first instruction in the output
  uint32_t early_label = 0, cont_label = 0, predicate = 0;
  uint32_t alpha_ops = 0;     // mode 3: instructions emitted for A in the early block
  uint32_t alpha_reused = 0;  // mode 3: values of A's slice reused from before the insertion
  uint32_t alpha_value = 0;   // mode 3: the id of A in the output (early block)
  uint32_t alpha_body = 0;    // mode 3: the id the body stores to the Location 0 output
};

// Mode 3: an A slice larger than this is refused (the early-out would stop paying).
inline constexpr uint32_t kNdEoAlphaMaxOps = 160;

namespace nd_eo_detail {

enum : uint32_t {
  kOpNop = 0, kOpUndef = 1, kOpLine = 8, kOpExtInstImport = 11, kOpExtInst = 12, kOpEntryPoint = 15,
  kOpTypeVoid = 19, kOpTypeBool = 20, kOpTypeInt = 21, kOpTypeFloat = 22, kOpTypeVector = 23,
  kOpTypeArray = 28, kOpTypeStruct = 30, kOpTypePointer = 32, kOpConstant = 43,
  kOpConstantComposite = 44, kOpFunction = 54, kOpFunctionParameter = 55, kOpFunctionEnd = 56,
  kOpFunctionCall = 57, kOpVariable = 59, kOpLoad = 61, kOpStore = 62, kOpCopyMemory = 63,
  kOpCopyMemorySized = 64, kOpAccessChain = 65, kOpInBoundsAccessChain = 66, kOpDecorate = 71,
  kOpMemberDecorate = 72, kOpDecorationGroup = 73, kOpGroupDecorate = 74,
  kOpGroupMemberDecorate = 75, kOpVectorShuffle = 79, kOpCompositeConstruct = 80,
  kOpCompositeExtract = 81, kOpCopyObject = 83, kOpSampledImage = 86,
  kOpImageSampleImplicitLod = 87, kOpImageSampleExplicitLod = 88,
  kOpImageSampleProjDrefExplicitLod = 94, kOpImageWrite = 99, kOpConvertFToU = 109,
  kOpConvertFToS = 110, kOpConvertSToF = 111, kOpConvertUToF = 112, kOpUConvert = 113,
  kOpSConvert = 114, kOpFConvert = 115, kOpBitcast = 124, kOpSNegate = 126, kOpFNegate = 127,
  kOpIAdd = 128, kOpFAdd = 129, kOpISub = 130, kOpFSub = 131, kOpIMul = 132, kOpFMul = 133,
  kOpUDiv = 134, kOpSDiv = 135, kOpFDiv = 136, kOpUMod = 137, kOpSRem = 138, kOpSMod = 139,
  kOpFRem = 140, kOpFMod = 141, kOpLogicalOr = 166, kOpLogicalAnd = 167, kOpSelect = 169,
  kOpFOrdLessThan = 184, kOpFOrdGreaterThan = 186, kOpFOrdLessThanEqual = 188,
  kOpFOrdGreaterThanEqual = 190, kOpShiftRightLogical = 194, kOpShiftRightArithmetic = 195,
  kOpShiftLeftLogical = 196, kOpBitwiseOr = 197, kOpBitwiseXor = 198, kOpBitwiseAnd = 199,
  kOpControlBarrier = 224, kOpMemoryBarrier = 225, kOpAtomicStore = 228, kOpPhi = 245,
  kOpLoopMerge = 246, kOpSelectionMerge = 247, kOpLabel = 248, kOpBranch = 249,
  kOpBranchConditional = 250, kOpSwitch = 251, kOpKill = 252, kOpReturn = 253,
  kOpReturnValue = 254, kOpUnreachable = 255, kOpNoLine = 317, kOpDecorateId = 332,
  kOpTerminateInvocation = 4416, kOpDemoteToHelperInvocation = 5380,
  kOpDecorateString = 5632, kOpMemberDecorateString = 5633,
  kOpCompositeInsert = 82, kOpVectorTimesScalar = 142, kOpDot = 148, kOpIsNan = 156,
  kOpIsInf = 157, kOpLogicalEqual = 164, kOpFUnordGreaterThanEqual = 191, kOpNot = 200,
};
enum : uint32_t {
  kStorageUniformConstant = 0, kStorageInput = 1, kStorageUniform = 2, kStorageOutput = 3,
  kStorageFunction = 7, kStoragePushConstant = 9,
};
enum : uint32_t {
  kDecorationBuiltIn = 11, kDecorationLocation = 30, kDecorationBinding = 33,
  kDecorationDescriptorSet = 34, kDecorationOffset = 35,
};
constexpr uint32_t kBuiltInSampleMask = 20;
constexpr uint32_t kExecutionModelFragment = 4;
constexpr uint32_t kGlslSqrt = 31;
constexpr uint32_t kGlslInverseSqrt = 32;
// S v1.y bound of the attenuation early-out (see the predicate). 3.6e-6 * sqrt(7e5) =
// 3.0e-3 < 5.3e-3, the smallest relative margin of the thresholds.
constexpr float kNdEoGuard = 7.0e5f;

struct Inst {
  uint32_t at = 0, op = 0, count = 0;
};

inline bool IsTerminator(uint32_t op) {
  return op == kOpBranch || op == kOpBranchConditional || op == kOpSwitch || op == kOpKill ||
         op == kOpReturn || op == kOpReturnValue || op == kOpUnreachable ||
         op == kOpTerminateInvocation;
}

// Function-body instructions without a [type, result] head.
inline bool BodyOpHasNoResult(uint32_t op) {
  switch (op) {
    case kOpNop: case kOpLine: case kOpNoLine: case kOpStore: case kOpCopyMemory:
    case kOpCopyMemorySized: case kOpSelectionMerge: case kOpLoopMerge: case kOpBranch:
    case kOpBranchConditional: case kOpSwitch: case kOpKill: case kOpReturn:
    case kOpReturnValue: case kOpUnreachable: case kOpImageWrite: case kOpControlBarrier:
    case kOpMemoryBarrier: case kOpAtomicStore: case kOpTerminateInvocation:
    case kOpDemoteToHelperInvocation: case kOpLabel: case kOpFunctionEnd:
      return true;
    default:
      return false;
  }
}

// Mode 3 (header, MODE 3): emits into `code` (the early block) the scalar A = component 3 of
// the value the body stores to the Location 0 output, and sets `alpha` to its id. Returns
// nullptr, or the reason of a refusal (the caller then leaves the module unpatched).
inline const char* NdEoCloneBodyAlpha(
    const std::vector<uint32_t>& words, const std::vector<Inst>& insts,
    const std::vector<int32_t>& def, const std::vector<uint32_t>& storage, uint32_t glsl,
    uint32_t out_color, size_t body_begin, size_t body_end, size_t first_label, size_t block_end,
    size_t insert, size_t first_function, size_t last_annotation, uint32_t c_lod_zero,
    uint32_t& bound, std::vector<uint32_t>& code, std::vector<uint32_t>& annotations,
    uint32_t& alpha, NdEarlyOutInfo& info) {
  const uint32_t n = uint32_t(def.size());
  const auto w = [&](const Inst& in, uint32_t k) -> uint32_t {
    return k < in.count ? words[in.at + k] : 0u;
  };
  const auto def_inst = [&](uint32_t id) -> const Inst* {
    return id < n && def[id] >= 0 ? &insts[size_t(def[id])] : nullptr;
  };
  const auto type_of = [&](uint32_t id) -> uint32_t {
    const Inst* in = def_inst(id);
    if (!in || (in->op >= kOpTypeVoid && in->op <= 39) || in->op == kOpLabel) return 0;
    return w(*in, 1);
  };
  struct VecInfo {
    uint32_t scalar = 0, count = 0;
  };
  const auto vec_info = [&](uint32_t type) -> VecInfo {
    const Inst* t = def_inst(type);
    if (!t) return {};
    if (t->op == kOpTypeVector) return {w(*t, 2), w(*t, 3)};
    if (t->op == kOpTypeFloat || t->op == kOpTypeInt || t->op == kOpTypeBool) return {type, 1};
    return {};
  };
  (void)block_end;
  // --- the body's CFG and dominators (blocks in textual order, 0 = the entry block) ---
  std::vector<size_t> block_label;           // instruction index of each block's label
  std::vector<uint32_t> block_of_inst(insts.size(), UINT32_MAX);
  std::vector<uint32_t> label_block(n, UINT32_MAX);
  for (size_t k = first_label; k < body_end; ++k) {
    if (insts[k].op == kOpLabel) {
      if (w(insts[k], 1) < n) label_block[w(insts[k], 1)] = uint32_t(block_label.size());
      block_label.push_back(k);
    }
    if (!block_label.empty()) block_of_inst[k] = uint32_t(block_label.size() - 1);
  }
  const size_t blocks = block_label.size();
  if (!blocks || blocks > 4096) return "alpha-cfg";
  std::vector<std::vector<uint32_t>> preds(blocks), succs(blocks);
  for (size_t b = 0; b < blocks; ++b) {
    const size_t end = b + 1 < blocks ? block_label[b + 1] : body_end;
    const Inst& t = insts[end - 1];
    std::vector<uint32_t> targets;
    if (t.op == kOpBranch) {
      targets = {w(t, 1)};
    } else if (t.op == kOpBranchConditional) {
      targets = {w(t, 2), w(t, 3)};
    } else if (t.op == kOpSwitch) {  // default at 2, then (32-bit literal, label) pairs
      targets.push_back(w(t, 2));
      for (uint32_t pos = 4; pos < t.count; pos += 2) targets.push_back(w(t, pos));
    } else if (!IsTerminator(t.op)) {
      return "alpha-cfg";
    }
    for (uint32_t label : targets) {
      if (label >= n || label_block[label] == UINT32_MAX) return "alpha-cfg";
      preds[label_block[label]].push_back(uint32_t(b));
      succs[b].push_back(label_block[label]);
    }
  }
  // in_cycle[b]: b can reach itself (a store after a load in b may then reach the load).
  std::vector<uint8_t> in_cycle(blocks, 0);
  for (size_t b = 0; b < blocks; ++b) {
    std::vector<uint8_t> seen(blocks, 0);
    std::vector<uint32_t> work(succs[b].begin(), succs[b].end());
    while (!work.empty() && !in_cycle[b]) {
      const uint32_t x = work.back();
      work.pop_back();
      if (x == b) in_cycle[b] = 1;
      if (seen[x]) continue;
      seen[x] = 1;
      work.insert(work.end(), succs[x].begin(), succs[x].end());
    }
  }
  // dom[b][d]: d dominates b (iterative; an unreachable block keeps "all" and is never a
  // load's block that matters: its dominator test below is then conservative only for it).
  std::vector<std::vector<uint8_t>> dom(blocks, std::vector<uint8_t>(blocks, 1));
  std::fill(dom[0].begin(), dom[0].end(), 0);
  dom[0][0] = 1;
  for (bool changed = true; changed;) {
    changed = false;
    for (size_t b = 1; b < blocks; ++b) {
      std::vector<uint8_t> next(blocks, preds[b].empty() ? 0 : 1);
      for (uint32_t p : preds[b])
        for (size_t d = 0; d < blocks; ++d) next[d] &= dom[p][d];
      next[b] = 1;
      if (next != dom[b]) {
        dom[b].swap(next);
        changed = true;
      }
    }
  }
  std::vector<uint32_t> dom_depth(blocks, 0);
  for (size_t b = 0; b < blocks; ++b)
    for (size_t d = 0; d < blocks; ++d) dom_depth[b] += dom[b][d];
  // Values the early block may use as they are: globals, and the entry block before the
  // insertion point (they dominate the early block).
  const auto available = [&](uint32_t id) {
    if (id >= n || def[id] < 0) return true;
    const size_t k = size_t(def[id]);
    return k < first_function || (k > first_label && k < insert);
  };

  // --- the body's Function variables and their stores ---
  std::vector<uint8_t> fvar(n, 0), opaque(n, 0);
  for (size_t k = body_begin + 1; k < body_end; ++k)
    if (insts[k].op == kOpVariable && w(insts[k], 3) == kStorageFunction && w(insts[k], 2) < n)
      fvar[w(insts[k], 2)] = 1;
  // A pointer into a Function variable: var + component (0xFF: the whole vector) for the
  // variable itself or a one-constant-index chain of it; root_fvar alone for any other
  // pointer rooted in a Function variable.
  struct VarRef {
    uint32_t var = 0, comp = 0, root_fvar = 0;
  };
  const auto var_ref = [&](uint32_t pointer) -> VarRef {
    VarRef r;
    if (pointer < n && fvar[pointer]) {
      r.var = r.root_fvar = pointer;
      r.comp = 0xFFu;
      return r;
    }
    uint32_t p = pointer;
    for (int guard = 0; guard < 16; ++guard) {
      const Inst* in = def_inst(p);
      if (!in || (in->op != kOpAccessChain && in->op != kOpInBoundsAccessChain)) break;
      p = w(*in, 3);
      if (p < n && fvar[p]) {
        r.root_fvar = p;
        break;
      }
    }
    const Inst* chain = def_inst(pointer);
    if (r.root_fvar && chain && chain->count == 5 && w(*chain, 3) == r.root_fvar) {
      const Inst* index = def_inst(w(*chain, 4));
      if (index && index->op == kOpConstant && index->count == 4 && w(*index, 3) < 4) {
        r.var = r.root_fvar;
        r.comp = w(*index, 3);
      }
    }
    return r;
  };
  struct Store {
    size_t k;
    uint32_t var, comp, value;
  };
  std::vector<Store> stores;
  uint32_t out_stores = 0, out_value = 0;
  for (size_t k = body_begin + 1; k < body_end; ++k) {
    const Inst& in = insts[k];
    if (in.op == kOpStore) {
      const uint32_t pointer = w(in, 1);
      if (pointer == out_color) {
        ++out_stores;
        out_value = w(in, 2);
        continue;
      }
      const VarRef r = var_ref(pointer);
      if (r.var) stores.push_back({k, r.var, r.comp, w(in, 2)});
      else if (r.root_fvar) opaque[r.root_fvar] = 1;
    } else if (in.op == kOpAccessChain || in.op == kOpInBoundsAccessChain) {
      if (w(in, 3) == out_color) return "alpha-color-chain";
    } else if (in.op == kOpFunctionCall || in.op == kOpCopyMemory || in.op == kOpCopyMemorySized) {
      for (uint32_t pos = in.op == kOpFunctionCall ? 4u : 1u; pos < in.count; ++pos) {
        const VarRef r = var_ref(w(in, pos));
        if (r.root_fvar) opaque[r.root_fvar] = 1;
        if (w(in, pos) == out_color) return "alpha-color-escape";
      }
    }
  }
  if (out_stores != 1 || !out_value) return "alpha-color-store";
  // The reaching store of (var, component) for a load at instruction k (header), or nullptr.
  // Candidates: a store before k in k's own block B, else the last store of the nearest
  // dominator of B that has one. Refused: a store of that component in a block that does not
  // dominate B, or after k in B when B lies on a cycle. Sound with loops too: a path from the
  // candidate to k cannot skip a dominator closer to B, and no other block writes it.
  const auto reaching = [&](uint32_t var, uint32_t comp, size_t k) -> const Store* {
    if (opaque[var] || k >= insts.size() || block_of_inst[k] == UINT32_MAX) return nullptr;
    const uint32_t b = block_of_inst[k];
    const Store* best = nullptr;
    uint32_t best_depth = 0;
    for (const Store& s : stores) {
      if (s.var != var || (s.comp != 0xFFu && s.comp != comp)) continue;
      const uint32_t d = block_of_inst[s.k];
      if (d == UINT32_MAX) return nullptr;
      uint32_t depth;
      if (d == b) {
        if (s.k > k) {
          if (!in_cycle[b]) continue;  // runs after the load and never before it
          return nullptr;
        }
        depth = UINT32_MAX;
      } else if (dom[b][d]) {
        depth = dom_depth[d];
      } else {
        return nullptr;  // a block that does not dominate the load writes it: not unique
      }
      if (!best || depth > best_depth || (depth == best_depth && s.k > best->k)) {
        best = &s;
        best_depth = depth;
      }
    }
    return best;
  };

  // --- the clone ---
  constexpr uint32_t kWhole = 0xFFu;
  std::vector<uint32_t> memo(size_t(n) * 5, 0);  // [id][component 0..3, whole]
  const char* why = nullptr;
  uint32_t ops = 0, reused = 0;
  const auto emit = [&](uint32_t op, const std::vector<uint32_t>& args) {
    code.push_back(uint32_t((args.size() + 1) << 16) | op);
    code.insert(code.end(), args.begin(), args.end());
    ++ops;
  };
  const auto copy_decorations = [&](uint32_t from, uint32_t to) {
    if (last_annotation == SIZE_MAX) return;
    for (size_t a = 0; a <= last_annotation; ++a) {
      const Inst& an = insts[a];
      if (an.op == kOpDecorate && w(an, 1) == from) {
        std::vector<uint32_t> dec(words.begin() + an.at, words.begin() + an.at + an.count);
        dec[1] = to;
        annotations.insert(annotations.end(), dec.begin(), dec.end());
      }
    }
  };
  const auto componentwise = [&](const Inst& in) -> bool {
    switch (in.op) {
      case kOpSNegate: case kOpFNegate: case kOpIAdd: case kOpFAdd: case kOpISub: case kOpFSub:
      case kOpIMul: case kOpFMul: case kOpUDiv: case kOpSDiv: case kOpFDiv: case kOpUMod:
      case kOpSRem: case kOpSMod: case kOpFRem: case kOpFMod: case kOpVectorTimesScalar:
      case kOpConvertFToU: case kOpConvertFToS: case kOpConvertSToF: case kOpConvertUToF:
      case kOpUConvert: case kOpSConvert: case kOpFConvert: case kOpSelect: case kOpCopyObject: case kOpIsNan: case kOpIsInf:
      case kOpShiftRightLogical: case kOpShiftRightArithmetic: case kOpShiftLeftLogical:
      case kOpBitwiseOr: case kOpBitwiseXor: case kOpBitwiseAnd: case kOpNot:
        return true;
      case kOpBitcast:  // component-wise only between vectors of one width (32-bit here)
        return vec_info(type_of(w(in, 3))).count == vec_info(w(in, 1)).count;
      case kOpExtInst: {
        if (!glsl || w(in, 3) != glsl) return false;
        switch (w(in, 4)) {
          case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10:
          case 26: case 27: case 28: case 29: case 30: case 31: case 32: case 37: case 38:
          case 39: case 40: case 41: case 42: case 43: case 44: case 45: case 46: case 48:
          case 49: case 50: case 79: case 80: case 81:
            return true;
          default:
            return false;
        }
      }
      default:
        return in.op >= kOpLogicalEqual && in.op <= kOpFUnordGreaterThanEqual;
    }
  };
  const auto mat = [&](auto& self, uint32_t id, uint32_t c) -> uint32_t {
    if (why) return 0;
    if (id >= n) {
      why = "alpha-id";
      return 0;
    }
    uint32_t& slot = memo[size_t(id) * 5 + (c == kWhole ? 4u : c)];
    if (slot) return slot;
    const VecInfo vi = vec_info(type_of(id));
    if (c != kWhole && c >= (vi.count ? vi.count : 1u)) {
      why = "alpha-component";
      return 0;
    }
    // An OpUndef may take a different value at each use: A would not be the body's A.
    if (def_inst(id) && def_inst(id)->op == kOpUndef) {
      why = "alpha-undef";
      return 0;
    }
    if (available(id) && !(def_inst(id) && def_inst(id)->op == kOpSampledImage)) {
      const Inst* in = def_inst(id);
      ++reused;
      if (c == kWhole || vi.count <= 1) return slot = id;
      if (in && in->op == kOpConstantComposite) return slot = w(*in, 3 + c);
      const uint32_t out = bound++;
      emit(kOpCompositeExtract, {vi.scalar, out, id, c});
      return slot = out;
    }
    const Inst& in = *def_inst(id);
    if (size_t(def[id]) <= first_label || size_t(def[id]) >= body_end) {
      why = "alpha-scope";
      return 0;
    }
    const uint32_t type = w(in, 1);
    const bool vector = vi.count >= 2;
    // A Function-variable load: forwarded from its reaching store(s).
    bool fload = false;
    VarRef ref;
    if (in.op == kOpLoad) {
      ref = var_ref(w(in, 3));
      if (ref.root_fvar && !ref.var) {
        why = "alpha-var-chain";
        return 0;
      }
      fload = ref.var != 0;
    }
    const bool forwardable = fload || componentwise(in) || in.op == kOpCompositeConstruct ||
                             in.op == kOpVectorShuffle || in.op == kOpCompositeInsert ||
                             (in.op == kOpCompositeExtract && in.count == 5 && !vector &&
                              vec_info(type_of(w(in, 3))).count >= 2);
    if (forwardable && c == kWhole) {
      if (!vector) return slot = self(self, id, 0);
      std::vector<uint32_t> args{type, 0};
      for (uint32_t i = 0; i < vi.count; ++i) args.push_back(self(self, id, i));
      if (why) return 0;
      args[1] = bound++;
      emit(kOpCompositeConstruct, args);
      return slot = args[1];
    }
    if (forwardable) {
      if (fload) {
        const uint32_t comp = ref.comp == 0xFFu ? c : ref.comp;
        const Store* s = reaching(ref.var, comp, size_t(def[id]));
        if (!s) {
          why = "alpha-reaching-store";
          return 0;
        }
        const uint32_t value = self(self, s->value, s->comp == 0xFFu ? comp : 0u);
        return slot = value;
      }
      switch (in.op) {
        case kOpCompositeConstruct: {
          uint32_t at = 0;
          for (uint32_t pos = 3; pos < in.count; ++pos) {
            const VecInfo oi = vec_info(type_of(w(in, pos)));
            const uint32_t width = oi.count ? oi.count : 1u;
            if (c < at + width) {
              const uint32_t value = self(self, w(in, pos), oi.count >= 2 ? c - at : 0u);
              return slot = value;
            }
            at += width;
          }
          why = "alpha-construct";
          return 0;
        }
        case kOpVectorShuffle: {
          const uint32_t width = vec_info(type_of(w(in, 3))).count;
          const uint32_t k = w(in, 5 + c);
          if (k == 0xFFFFFFFFu || !width) {
            why = "alpha-shuffle";
            return 0;
          }
          const uint32_t value = k < width ? self(self, w(in, 3), k) : self(self, w(in, 4), k - width);
          return slot = value;
        }
        case kOpCompositeInsert: {
          if (in.count != 6) {
            why = "alpha-insert";
            return 0;
          }
          const uint32_t value = w(in, 5) == c ? self(self, w(in, 3), 0) : self(self, w(in, 4), c);
          return slot = value;
        }
        case kOpCompositeExtract: {
          if (vec_info(type_of(w(in, 3))).count < 2) {
            why = "alpha-extract";
            return 0;
          }
          const uint32_t value = self(self, w(in, 3), w(in, 4));
          return slot = value;
        }
        default:
          break;
      }
      // Component-wise arithmetic: the same opcode on the operands' components.
      const uint32_t first = in.op == kOpExtInst ? 5u : 3u;
      std::vector<uint32_t> args{vector ? vi.scalar : type, 0};
      for (uint32_t pos = 3; pos < first; ++pos) args.push_back(w(in, pos));
      for (uint32_t pos = first; pos < in.count; ++pos) {
        const uint32_t operand = w(in, pos);
        const bool operand_vector = vec_info(type_of(operand)).count >= 2;
        args.push_back(self(self, operand, operand_vector ? c : 0u));
      }
      if (why) return 0;
      args[1] = bound++;
      emit(in.op == kOpVectorTimesScalar ? uint32_t(kOpFMul) : in.op, args);
      copy_decorations(id, args[1]);
      return slot = args[1];
    }
    // Cloned whole: read-only loads, access chains, texture taps, dot / geometric ext.
    if (c != kWhole) {
      const uint32_t whole = self(self, id, kWhole);
      if (why) return 0;
      if (!vector) return slot = whole;
      const uint32_t out = bound++;
      emit(kOpCompositeExtract, {vi.scalar, out, whole, c});
      return slot = out;
    }
    std::vector<uint32_t> args{type, 0};
    switch (in.op) {
      case kOpLoad: {
        uint32_t p = w(in, 3), root = UINT32_MAX;
        for (int guard = 0; guard < 16; ++guard) {
          if (p < n && storage[p] != UINT32_MAX) {
            root = storage[p];
            break;
          }
          const Inst* chain = def_inst(p);
          if (!chain || (chain->op != kOpAccessChain && chain->op != kOpInBoundsAccessChain)) break;
          p = w(*chain, 3);
        }
        if (root != kStorageInput && root != kStorageUniform && root != kStoragePushConstant &&
            root != kStorageUniformConstant) {
          why = "alpha-memory";
          return 0;
        }
        if (in.count > 4 && (w(in, 4) & ~0x7u)) {
          why = "alpha-load-operands";
          return 0;
        }
        args.push_back(self(self, w(in, 3), kWhole));
        for (uint32_t pos = 4; pos < in.count; ++pos) args.push_back(w(in, pos));
        break;
      }
      case kOpAccessChain:
      case kOpInBoundsAccessChain:
      case kOpSampledImage:
      case kOpDot:
        for (uint32_t pos = 3; pos < in.count; ++pos) args.push_back(self(self, w(in, pos), kWhole));
        break;
      case kOpCompositeExtract:
        args.push_back(self(self, w(in, 3), kWhole));
        for (uint32_t pos = 4; pos < in.count; ++pos) args.push_back(w(in, pos));
        break;
      case kOpExtInst:
        if (!glsl || w(in, 3) != glsl || w(in, 4) < 66 || w(in, 4) > 69) {
          why = "alpha-ext";
          return 0;
        }
        args.push_back(w(in, 3));
        args.push_back(w(in, 4));
        for (uint32_t pos = 5; pos < in.count; ++pos) args.push_back(self(self, w(in, pos), kWhole));
        break;
      case kOpImageSampleImplicitLod: {
        // -> ExplicitLod, Lod 0, the bias dropped (header: LOD-independent under).
        const uint32_t mask = in.count > 5 ? w(in, 5) : 0u;
        if (mask & ~0x9u) {
          why = "alpha-sample-operands";
          return 0;
        }
        args.push_back(self(self, w(in, 3), kWhole));
        args.push_back(self(self, w(in, 4), kWhole));
        args.push_back((mask & 0x8u) | 0x2u);
        args.push_back(c_lod_zero);
        if (mask & 0x8u) args.push_back(w(in, (mask & 0x1u) ? 7u : 6u));  // ConstOffset (a constant)
        if (why) return 0;
        args[1] = bound++;
        emit(kOpImageSampleExplicitLod, args);
        copy_decorations(id, args[1]);
        return slot = args[1];
      }
      case kOpImageSampleExplicitLod: {
        const uint32_t mask = in.count > 5 ? w(in, 5) : 0u;
        if (mask & ~0x1Eu) {
          why = "alpha-sample-operands";
          return 0;
        }
        args.push_back(self(self, w(in, 3), kWhole));
        args.push_back(self(self, w(in, 4), kWhole));
        if (in.count > 5) args.push_back(mask);
        for (uint32_t pos = 6; pos < in.count; ++pos) args.push_back(self(self, w(in, pos), kWhole));
        break;
      }
      default:
        why = "alpha-op";
        return 0;
    }
    if (why) return 0;
    args[1] = bound++;
    emit(in.op, args);
    copy_decorations(id, args[1]);
    return slot = args[1];
  };
  if (vec_info(type_of(out_value)).count != 4) return "alpha-color-type";
  alpha = mat(mat, out_value, 3);
  if (why) return why;
  if (!alpha) return "alpha-none";
  if (ops > kNdEoAlphaMaxOps) return "alpha-cost";
  info.alpha_ops = ops;
  info.alpha_reused = reused;
  info.alpha_value = alpha;
  info.alpha_body = out_value;
  return nullptr;
}

}  // namespace nd_eo_detail

// Patches `words` in place when the result is kPatched; otherwise `words` is unchanged.
inline NdEarlyOutStatus NdPatchLightEarlyOut(std::vector<uint32_t>& words,
                                             const NdEarlyOutSpec& spec,
                                             NdEarlyOutInfo* info = nullptr) {
  using namespace nd_eo_detail;
  NdEarlyOutInfo local_info;
  NdEarlyOutInfo& out_info = info ? *info : local_info;
  const auto fail = [&](NdEarlyOutStatus status, const char* why) {
    out_info.why = why;
    return status;
  };
  if (!spec.family || spec.mode < 1 || spec.mode > 3 || spec.proj_reg == 0)
    return fail(NdEarlyOutStatus::kInvalid, "spec");
  if (words.size() < 5 || words[0] != 0x07230203u) return fail(NdEarlyOutStatus::kInvalid, "header");
  const uint32_t old_bound = words[3];
  if (old_bound == 0 || old_bound > (1u << 22)) return fail(NdEarlyOutStatus::kInvalid, "bound");

  // --- parse ---
  std::vector<Inst> insts;
  insts.reserve(words.size() / 4);
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFFu;
    if (count == 0 || i + count > words.size()) return fail(NdEarlyOutStatus::kInvalid, "length");
    insts.push_back({uint32_t(i), op, count});
    i += count;
  }
  const auto w = [&](const Inst& in, uint32_t k) -> uint32_t {
    return k < in.count ? words[in.at + k] : 0u;
  };
  const uint32_t n = old_bound;
  std::vector<int32_t> def(n, -1);  // instruction index defining the id
  const auto set_def = [&](uint32_t id, size_t index) {
    if (id && id < n) def[id] = int32_t(index);
  };
  std::vector<uint32_t> storage(n, UINT32_MAX);   // global OpVariable: storage class
  std::vector<uint32_t> var_type(n, 0);           // global OpVariable: pointer type
  std::vector<int64_t> const_value(n, -1);        // 32-bit integer OpConstant
  std::vector<uint32_t> location(n, UINT32_MAX), builtin(n, UINT32_MAX);
  std::vector<uint32_t> desc_set(n, UINT32_MAX), binding(n, UINT32_MAX);
  struct MemberOffset { uint32_t type, member, offset; };
  std::vector<MemberOffset> member_offsets;
  uint32_t type_float = 0, type_bool = 0, type_uint = 0, type_v4float = 0, glsl = 0;
  struct Pointer { uint32_t id, storage, pointee; };
  std::vector<Pointer> pointers;
  uint32_t entry_points = 0, entry_model = UINT32_MAX, entry_fn = 0;
  bool relaxed = false;  // a RelaxedPrecision decoration (gta4_native_fs_relaxed_precision)
  size_t first_function = SIZE_MAX, last_annotation = SIZE_MAX;
  bool in_function = false;
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    const uint32_t op = in.op;
    if (op == kOpFunction) {
      if (first_function == SIZE_MAX) first_function = k;
      in_function = true;
      set_def(w(in, 2), k);
      continue;
    }
    if (op == kOpFunctionEnd) {
      in_function = false;
      continue;
    }
    if (in_function) {
      if (op == kOpLabel) {
        set_def(w(in, 1), k);
      } else if (!BodyOpHasNoResult(op) && in.count >= 3) {
        set_def(w(in, 2), k);
      }
      continue;
    }
    switch (op) {
      case kOpExtInstImport: {
        set_def(w(in, 1), k);
        const char* name = reinterpret_cast<const char*>(&words[in.at + 2]);
        const size_t bytes = size_t(in.count - 2) * 4;
        if (bytes >= 12 && std::memcmp(name, "GLSL.std.450", 12) == 0 &&
            (bytes == 12 || name[12] == 0))
          glsl = w(in, 1);
        break;
      }
      case kOpEntryPoint:
        ++entry_points;
        entry_model = w(in, 1);
        entry_fn = w(in, 2);
        break;
      case kOpDecorate:
      case kOpMemberDecorate:
      case kOpDecorationGroup:
      case kOpGroupDecorate:
      case kOpGroupMemberDecorate:
      case kOpDecorateId:
      case kOpDecorateString:
      case kOpMemberDecorateString:
        last_annotation = k;
        if (op == kOpDecorate && in.count >= 3 && w(in, 2) == 0) relaxed = true;
        if (op == kOpDecorate && in.count >= 4) {
          const uint32_t target = w(in, 1), decoration = w(in, 2), value = w(in, 3);
          if (target < n) {
            if (decoration == kDecorationLocation) location[target] = value;
            if (decoration == kDecorationBuiltIn) builtin[target] = value;
            if (decoration == kDecorationDescriptorSet) desc_set[target] = value;
            if (decoration == kDecorationBinding) binding[target] = value;
          }
        } else if (op == kOpMemberDecorate && in.count >= 5 && w(in, 3) == kDecorationOffset) {
          member_offsets.push_back({w(in, 1), w(in, 2), w(in, 4)});
        }
        break;
      case kOpTypeVoid:
      case kOpTypeStruct:
      case kOpTypeArray:
        set_def(w(in, 1), k);
        break;
      case kOpTypeBool:
        set_def(w(in, 1), k);
        type_bool = w(in, 1);
        break;
      case kOpTypeInt:
        set_def(w(in, 1), k);
        if (w(in, 2) == 32 && w(in, 3) == 0) type_uint = w(in, 1);
        break;
      case kOpTypeFloat:
        set_def(w(in, 1), k);
        if (w(in, 2) == 32) type_float = w(in, 1);
        break;
      case kOpTypeVector:
        set_def(w(in, 1), k);
        if (type_float && w(in, 2) == type_float && w(in, 3) == 4) type_v4float = w(in, 1);
        break;
      case kOpTypePointer:
        set_def(w(in, 1), k);
        pointers.push_back({w(in, 1), w(in, 2), w(in, 3)});
        break;
      case kOpConstant:
        set_def(w(in, 2), k);
        if (in.count == 4 && w(in, 2) < n) const_value[w(in, 2)] = int64_t(w(in, 3));
        break;
      case kOpVariable:
        set_def(w(in, 2), k);
        if (w(in, 2) < n) {
          var_type[w(in, 2)] = w(in, 1);
          storage[w(in, 2)] = w(in, 3);
        }
        break;
      default:
        if (in.count >= 2) {
          // Other types (result at word 1) and constants (result at word 2) are only
          // ever operands here; record what they define where it is unambiguous.
          if (op >= 19 && op <= 39) set_def(w(in, 1), k);
          else if (op >= 41 && op <= 52 && in.count >= 3) set_def(w(in, 2), k);
          else if (op == kOpUndef && in.count >= 3) set_def(w(in, 2), k);
        }
        break;
    }
  }
  if (entry_points != 1) return fail(NdEarlyOutStatus::kUnsupported, "entry-points");
  // The margin of the thresholds covers fp32 rounding, not fp16 arithmetic in the body
  // (the experimental relaxed-precision pass): no early-out for such a module.
  if (relaxed) return fail(NdEarlyOutStatus::kUnsupported, "relaxed-precision");
  if (entry_model != kExecutionModelFragment) return fail(NdEarlyOutStatus::kNotFragment, "model");
  if (first_function == SIZE_MAX) return fail(NdEarlyOutStatus::kNoBody, "no-function");
  if (!type_float || !type_bool || !type_uint || !type_v4float)
    return fail(NdEarlyOutStatus::kUnsupported, "types");
  // A 32-bit integer constant's value (either signedness), or -1.
  const auto constant = [&](uint32_t id) -> int64_t {
    if (id >= n || def[id] < 0) return -1;
    const Inst& in = insts[size_t(def[id])];
    if (in.op != kOpConstant || in.count != 4) return -1;
    const uint32_t type = w(in, 1);
    if (type >= n || def[type] < 0) return -1;
    const Inst& t = insts[size_t(def[type])];
    if (t.op != kOpTypeInt || w(t, 2) != 32) return -1;
    return int64_t(w(in, 3));
  };
  const auto pointee_of = [&](uint32_t pointer_type) -> uint32_t {
    for (const Pointer& p : pointers)
      if (p.id == pointer_type) return p.pointee;
    return 0;
  };

  // --- main, the body call, the body's first block ---
  const auto function_range = [&](uint32_t fn, size_t& begin, size_t& end) {
    begin = end = SIZE_MAX;
    if (fn >= n || def[fn] < 0 || insts[size_t(def[fn])].op != kOpFunction) return false;
    begin = size_t(def[fn]);
    for (size_t k = begin + 1; k < insts.size(); ++k) {
      if (insts[k].op == kOpFunctionEnd) {
        end = k;
        return true;
      }
    }
    return false;
  };
  size_t main_begin, main_end;
  if (!function_range(entry_fn, main_begin, main_end)) return fail(NdEarlyOutStatus::kNoBody, "main");
  uint32_t body_fn = 0;
  for (size_t k = main_begin + 1; k < main_end; ++k) {
    if (insts[k].op == kOpFunctionCall) {
      if (insts[k].count != 4) return fail(NdEarlyOutStatus::kNoBody, "call-args");
      body_fn = w(insts[k], 3);
      break;
    }
  }
  size_t body_begin, body_end;
  if (!body_fn || !function_range(body_fn, body_begin, body_end))
    return fail(NdEarlyOutStatus::kNoBody, "no-call");
  if (body_begin + 1 >= body_end || insts[body_begin + 1].op != kOpLabel)
    return fail(NdEarlyOutStatus::kNoBody, "params");
  const size_t first_label = body_begin + 1;
  const uint32_t first_label_id = w(insts[first_label], 1);
  size_t block_end = SIZE_MAX;  // the first block's terminator
  for (size_t k = first_label + 1; k < body_end; ++k) {
    if (IsTerminator(insts[k].op)) {
      block_end = k;
      break;
    }
    if (insts[k].op == kOpLabel) return fail(NdEarlyOutStatus::kInvalid, "block");
  }
  if (block_end == SIZE_MAX) return fail(NdEarlyOutStatus::kNoBody, "no-terminator");
  // The first OpImageSample* of the first block, or the OpSampledImage before it that
  // feeds it (an OpSampledImage result must be consumed in its own block).
  size_t insert = SIZE_MAX;
  for (size_t k = first_label + 1; k < block_end; ++k) {
    if (insts[k].op == kOpSampledImage ||
        (insts[k].op >= kOpImageSampleImplicitLod && insts[k].op <= kOpImageSampleProjDrefExplicitLod)) {
      insert = k;
      break;
    }
  }
  if (insert == SIZE_MAX) return fail(NdEarlyOutStatus::kNoDepthTap, "no-sample");
  for (size_t k = insert; k < block_end; ++k)
    if (insts[k].op == kOpVariable) return fail(NdEarlyOutStatus::kUnsupported, "late-variable");
  // The previous instruction may be an OpSelectionMerge / OpLoopMerge only right before a
  // terminator; a sample is never a terminator, so the split point is a plain instruction.

  // --- interface ---
  uint32_t in_var[4] = {0, 0, 0, 0}, in_type[4] = {0, 0, 0, 0};
  uint32_t out_color = 0, out_color_type = 0, sample_mask = 0, sample_mask_type = 0;
  uint32_t bank_var = 0, bank_registers = 0, push_var = 0, push_member = UINT32_MAX;
  uint32_t shared_var = 0, texture_array = 0;
  for (uint32_t id = 1; id < n; ++id) {
    if (storage[id] == UINT32_MAX) continue;
    const uint32_t pointee = pointee_of(var_type[id]);
    if (storage[id] == kStorageInput && location[id] < 4 && pointee == type_v4float) {
      in_var[location[id]] = id;
      in_type[location[id]] = var_type[id];
    } else if (storage[id] == kStorageOutput && location[id] == 0 && pointee == type_v4float) {
      out_color = id;
      out_color_type = var_type[id];
    } else if (storage[id] == kStorageOutput && builtin[id] == kBuiltInSampleMask) {
      sample_mask = id;
      sample_mask_type = pointee;
    } else if (storage[id] == kStorageUniform && desc_set[id] == 2 && binding[id] == 1) {
      // PS constant bank after RewriteSpirvConstantBankToUbo: struct { vec4 r[N]; }.
      if (pointee < n && def[pointee] >= 0 && insts[size_t(def[pointee])].op == kOpTypeStruct) {
        const Inst& s = insts[size_t(def[pointee])];
        const uint32_t array = w(s, 2);
        if (s.count >= 3 && array < n && def[array] >= 0 &&
            insts[size_t(def[array])].op == kOpTypeArray &&
            w(insts[size_t(def[array])], 2) == type_v4float) {
          const int64_t length = constant(w(insts[size_t(def[array])], 3));
          if (length > 0) {
            bank_var = id;
            bank_registers = uint32_t(length);
          }
        }
      }
    } else if (storage[id] == kStorageUniform && desc_set[id] == 2 && binding[id] == 2) {
      shared_var = id;
    } else if (storage[id] == kStoragePushConstant) {
      if (pointee < n && def[pointee] >= 0 && insts[size_t(def[pointee])].op == kOpTypeStruct) {
        const Inst& s = insts[size_t(def[pointee])];
        for (const MemberOffset& m : member_offsets) {
          if (m.type == pointee && m.offset == 160 && m.member + 2 < s.count &&
              w(s, 2 + m.member) == type_v4float) {
            push_var = id;
            push_member = m.member;
          }
        }
      }
    }
  }
  for (uint32_t i = 0; i < 4; ++i)
    if (!in_var[i]) return fail(NdEarlyOutStatus::kNoInputs, "inputs");
  if (!bank_var) return fail(NdEarlyOutStatus::kUnsupported, "bank");
  if (spec.proj_reg >= bank_registers || bank_registers <= 15)
    return fail(NdEarlyOutStatus::kUnsupported, "bank-size");
  if (!push_var) return fail(NdEarlyOutStatus::kUnsupported, "eye");
  if (!shared_var) return fail(NdEarlyOutStatus::kUnsupported, "shared");
  if (spec.mode >= 2 && !out_color) return fail(NdEarlyOutStatus::kUnsupported, "color-output");
  if (spec.cone && !glsl) return fail(NdEarlyOutStatus::kUnsupported, "glsl-import");

  // --- the depth tap ---
  const auto def_inst = [&](uint32_t id) -> const Inst* {
    return id < n && def[id] >= 0 ? &insts[size_t(def[id])] : nullptr;
  };
  const uint32_t want_element = spec.depth_stage >> 2, want_component = spec.depth_stage & 3;
  // Is `index` = CompositeExtract(Load(AccessChain(shared, 0, element)), component)?
  const auto is_stage_index = [&](uint32_t index) {
    const Inst* extract = def_inst(index);
    while (extract && extract->op == kOpCopyObject) extract = def_inst(w(*extract, 3));
    if (!extract || extract->op != kOpCompositeExtract || extract->count != 5 ||
        w(*extract, 4) != want_component)
      return false;
    const Inst* load = def_inst(w(*extract, 3));
    if (!load || load->op != kOpLoad) return false;
    const Inst* chain = def_inst(w(*load, 3));
    if (!chain || (chain->op != kOpAccessChain && chain->op != kOpInBoundsAccessChain) ||
        chain->count != 6 || w(*chain, 3) != shared_var)
      return false;
    return constant(w(*chain, 4)) == 0 && constant(w(*chain, 5)) == int64_t(want_element);
  };
  size_t depth = SIZE_MAX;
  for (size_t k = insert; k < block_end && depth == SIZE_MAX; ++k) {
    const Inst& in = insts[k];
    if (in.op != kOpImageSampleImplicitLod && in.op != kOpImageSampleExplicitLod) continue;
    const Inst* sampled = def_inst(w(in, 3));
    if (!sampled || sampled->op != kOpSampledImage) continue;
    const Inst* image = def_inst(w(*sampled, 3));
    if (!image || image->op != kOpLoad) continue;
    const Inst* chain = def_inst(w(*image, 3));
    if (!chain || (chain->op != kOpAccessChain && chain->op != kOpInBoundsAccessChain) ||
        chain->count != 5)
      continue;
    const uint32_t array = w(*chain, 3);
    if (array >= n || storage[array] != kStorageUniformConstant) continue;
    if (!is_stage_index(w(*chain, 4))) continue;
    depth = k;
    texture_array = array;
  }
  if (depth == SIZE_MAX) return fail(NdEarlyOutStatus::kNoDepthTap, "depth-stage");
  (void)texture_array;

  // --- the slice (instructions in [insert, depth] the tap depends on) ---
  const auto id_operands = [&](const Inst& in, std::vector<uint32_t>& ids) -> bool {
    ids.clear();
    switch (in.op) {
      case kOpLoad:
        ids.push_back(w(in, 3));
        return true;
      case kOpAccessChain:
      case kOpInBoundsAccessChain:
      case kOpCompositeConstruct:
        for (uint32_t k = 3; k < in.count; ++k) ids.push_back(w(in, k));
        return true;
      case kOpCompositeExtract:
      case kOpCopyObject:
      case kOpBitcast:
      case kOpUConvert:
      case kOpSConvert:
      case kOpFConvert:
      case kOpConvertFToU:
      case kOpConvertFToS:
      case kOpConvertSToF:
      case kOpConvertUToF:
      case kOpSNegate:
      case kOpFNegate:
        ids.push_back(w(in, 3));
        return true;
      case kOpVectorShuffle:
      case kOpSampledImage:
      case kOpIAdd: case kOpFAdd: case kOpISub: case kOpFSub: case kOpIMul: case kOpFMul:
      case kOpUDiv: case kOpSDiv: case kOpFDiv: case kOpUMod: case kOpSRem: case kOpSMod:
      case kOpFRem: case kOpFMod: case kOpShiftRightLogical: case kOpShiftRightArithmetic:
      case kOpShiftLeftLogical: case kOpBitwiseOr: case kOpBitwiseXor: case kOpBitwiseAnd:
        ids.push_back(w(in, 3));
        ids.push_back(w(in, 4));
        return true;
      case kOpSelect:
        ids.push_back(w(in, 3));
        ids.push_back(w(in, 4));
        ids.push_back(w(in, 5));
        return true;
      case kOpExtInst:
        ids.push_back(w(in, 3));
        for (uint32_t k = 5; k < in.count; ++k) ids.push_back(w(in, k));
        return true;
      case kOpImageSampleImplicitLod:
      case kOpImageSampleExplicitLod:
        ids.push_back(w(in, 3));
        ids.push_back(w(in, 4));
        for (uint32_t k = 6; k < in.count; ++k) ids.push_back(w(in, k));  // after the mask
        return true;
      default:
        return false;
    }
  };
  // Root storage class of a pointer: through access chains to a global variable.
  const auto pointer_root = [&](uint32_t pointer) -> uint32_t {
    for (int guard = 0; guard < 16; ++guard) {
      if (pointer < n && storage[pointer] != UINT32_MAX) return storage[pointer];
      const Inst* in = def_inst(pointer);
      if (!in || (in->op != kOpAccessChain && in->op != kOpInBoundsAccessChain)) return UINT32_MAX;
      pointer = w(*in, 3);
    }
    return UINT32_MAX;
  };
  std::vector<uint8_t> in_slice(insts.size(), 0);
  std::vector<size_t> work{depth};
  in_slice[depth] = 1;
  std::vector<uint32_t> operands;
  while (!work.empty()) {
    const size_t k = work.back();
    work.pop_back();
    const Inst& in = insts[k];
    if (!id_operands(in, operands)) return fail(NdEarlyOutStatus::kUnsupported, "slice-op");
    if (in.op == kOpLoad) {
      const uint32_t root = pointer_root(w(in, 3));
      if (root != kStorageUniformConstant && root != kStorageInput && root != kStorageUniform &&
          root != kStoragePushConstant)
        return fail(NdEarlyOutStatus::kUnsupported, "slice-memory");
    }
    for (uint32_t id : operands) {
      if (id >= n) return fail(NdEarlyOutStatus::kInvalid, "operand");
      const int32_t d = def[id];
      if (d < 0) continue;  // a global without a recorded definition (types, constants)
      const size_t j = size_t(d);
      if (j >= insert && j < depth && !in_slice[j]) {
        if (j <= first_label || j >= block_end) return fail(NdEarlyOutStatus::kInvalid, "dominance");
        in_slice[j] = 1;
        work.push_back(j);
      }
    }
  }

  // --- new ids, types, constants ---
  uint32_t bound = old_bound;
  std::vector<uint32_t> globals;      // appended before the first OpFunction
  std::vector<uint32_t> annotations;  // appended after the last annotation
  std::vector<uint32_t> code;         // the inserted block code
  const auto emit = [](std::vector<uint32_t>& out, uint32_t op, std::initializer_list<uint32_t> args) {
    out.push_back(uint32_t((args.size() + 1) << 16) | op);
    out.insert(out.end(), args.begin(), args.end());
  };
  const auto find_pointer = [&](uint32_t storage_class, uint32_t pointee) -> uint32_t {
    for (const Pointer& p : pointers)
      if (p.storage == storage_class && p.pointee == pointee) return p.id;
    const uint32_t id = bound++;
    emit(globals, kOpTypePointer, {id, storage_class, pointee});
    pointers.push_back({id, storage_class, pointee});
    return id;
  };
  const auto make_uint = [&](uint32_t value) {
    const uint32_t id = bound++;
    emit(globals, kOpConstant, {type_uint, id, value});
    return id;
  };
  const auto make_float = [&](float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    const uint32_t id = bound++;
    emit(globals, kOpConstant, {type_float, id, bits});
    return id;
  };
  const uint32_t ptr_uniform_v4 = find_pointer(kStorageUniform, type_v4float);
  const uint32_t ptr_push_v4 = find_pointer(kStoragePushConstant, type_v4float);
  const uint32_t c_zero_u = make_uint(0);
  const uint32_t c_proj = make_uint(spec.proj_reg);
  const uint32_t c_r12 = make_uint(12);
  const uint32_t c_r15 = make_uint(15);
  const uint32_t c_member = make_uint(push_member);
  const uint32_t c_one = make_float(1.0f);
  const uint32_t c_threshold = make_float(spec.threshold);
  const uint32_t c_big = make_float(3.0e38f);
  const uint32_t c_cone_eps = make_float(-1.0e-4f);
  const uint32_t c_zero_f = make_float(0.0f);

  // Clone the slice.
  std::vector<uint32_t> remap(n, 0);
  uint32_t slice_count = 0;
  for (size_t k = insert; k <= depth; ++k) {
    if (!in_slice[k]) continue;
    ++slice_count;
    const Inst& in = insts[k];
    const uint32_t old_result = w(in, 2);
    const uint32_t new_result = bound++;
    remap[old_result] = new_result;
    std::vector<uint32_t> copy(words.begin() + in.at, words.begin() + in.at + in.count);
    copy[2] = new_result;
    id_operands(in, operands);
    // Rewrite operand words: walk the same positions id_operands read.
    for (uint32_t pos = 3; pos < in.count; ++pos) {
      const uint32_t value = copy[pos];
      bool is_id = false;
      switch (in.op) {
        case kOpLoad: is_id = pos == 3; break;
        case kOpCompositeExtract: is_id = pos == 3; break;
        case kOpVectorShuffle: is_id = pos == 3 || pos == 4; break;
        case kOpExtInst: is_id = pos == 3 || pos >= 5; break;
        case kOpImageSampleImplicitLod:
        case kOpImageSampleExplicitLod: is_id = pos != 5; break;
        default: is_id = true; break;
      }
      if (is_id && value < n && remap[value]) copy[pos] = remap[value];
    }
    code.insert(code.end(), copy.begin(), copy.end());
    // Decorations of the cloned result (NonUniform, RelaxedPrecision, ...).
    for (size_t a = 0; a <= last_annotation && last_annotation != SIZE_MAX; ++a) {
      const Inst& an = insts[a];
      if (an.op == kOpDecorate && w(an, 1) == old_result) {
        std::vector<uint32_t> dec(words.begin() + an.at, words.begin() + an.at + an.count);
        dec[1] = new_result;
        annotations.insert(annotations.end(), dec.begin(), dec.end());
      }
    }
  }
  const uint32_t depth_sample = remap[w(insts[depth], 2)];
  const uint32_t depth_type = w(insts[depth], 1);
  if (depth_type != type_v4float) return fail(NdEarlyOutStatus::kUnsupported, "depth-type");

  // Predicate.
  const auto extract = [&](uint32_t vec, uint32_t component) {
    const uint32_t id = bound++;
    emit(code, kOpCompositeExtract, {type_float, id, vec, component});
    return id;
  };
  const auto binary = [&](uint32_t op, uint32_t type, uint32_t a, uint32_t b) {
    const uint32_t id = bound++;
    emit(code, op, {type, id, a, b});
    return id;
  };
  const auto load = [&](uint32_t type, uint32_t pointer) {
    const uint32_t id = bound++;
    emit(code, kOpLoad, {type, id, pointer});
    return id;
  };
  const auto bank_register = [&](uint32_t reg_constant) {
    const uint32_t pointer = bound++;
    emit(code, kOpAccessChain, {ptr_uniform_v4, pointer, bank_var, c_zero_u, reg_constant});
    return load(type_v4float, pointer);
  };
  const uint32_t tz = extract(depth_sample, 0);
  const uint32_t c_p = bank_register(c_proj);
  const uint32_t lin = binary(kOpFAdd, type_float, binary(kOpFMul, type_float, tz, extract(c_p, 2)),
                              extract(c_p, 3));
  const uint32_t v0 = load(type_v4float, in_var[0]);
  const uint32_t wv = binary(kOpFMul, type_float, extract(v0, 3), lin);
  const uint32_t rcp = binary(kOpFDiv, type_float, c_one, wv);
  const uint32_t r12 = bank_register(c_r12);
  const uint32_t r15 = bank_register(c_r15);
  const uint32_t eye_pointer = bound++;
  emit(code, kOpAccessChain, {ptr_push_v4, eye_pointer, push_var, c_member});
  const uint32_t eye = load(type_v4float, eye_pointer);
  const uint32_t v2 = load(type_v4float, in_var[2]);
  uint32_t l[3], ll[3];
  uint32_t scale = 0;  // S = |base|^2 + |Vr|^2: the world-coordinate magnitude
  for (uint32_t i = 0; i < 3; ++i) {
    const uint32_t base =
        binary(kOpFAdd, type_float, extract(r15, i),
               binary(kOpFMul, type_float, extract(r12, i), extract(eye, i)));
    const uint32_t vr = binary(kOpFMul, type_float, rcp, extract(v0, i));
    const uint32_t p = binary(kOpFAdd, type_float, base, vr);
    l[i] = binary(kOpFSub, type_float, extract(v2, i), p);
    ll[i] = binary(kOpFMul, type_float, l[i], l[i]);
    const uint32_t s = binary(kOpFAdd, type_float, binary(kOpFMul, type_float, base, base),
                              binary(kOpFMul, type_float, vr, vr));
    scale = scale ? binary(kOpFAdd, type_float, scale, s) : s;
  }
  const uint32_t d2 = binary(kOpFAdd, type_float, binary(kOpFAdd, type_float, ll[0], ll[1]), ll[2]);
  const uint32_t v1 = load(type_v4float, in_var[1]);
  const uint32_t q = binary(kOpFMul, type_float, d2, extract(v1, 1));
  const uint32_t far = binary(kOpFOrdGreaterThanEqual, type_bool, q, c_threshold);
  const uint32_t finite = binary(kOpFOrdLessThan, type_bool, d2, c_big);
  // (cancellation): L = v2 - P subtracts two world positions, so the body's and this
  // copy's d2 differ by up to ~2|dL|/|L| relative, |dL| <= 4 ulp of the world magnitude
  // (FMA contraction / division precision of either copy) ~ 1.2e-6 sqrt(S): a relative d2
  // error <= 3.6e-6 sqrt(S v1.y). The threshold margin (0.44 / 0.437659 - 1 = 5.3e-3; ps9
  // 1.7e-2) holds only while S v1.y <= kNdEoGuard (3.0e-3 there): small lights far from
  // the world origin take no early-out (e.g. |base| = 1000 m: radius >= 1.2 m).
  const uint32_t c_guard = make_float(kNdEoGuard);
  const uint32_t guard = binary(kOpFOrdLessThanEqual, type_bool,
                                binary(kOpFMul, type_float, scale, extract(v1, 1)), c_guard);
  uint32_t predicate =
      binary(kOpLogicalAnd, type_bool, binary(kOpLogicalAnd, type_bool, far, finite), guard);
  if (spec.cone) {
    const uint32_t v3 = load(type_v4float, in_var[3]);
    uint32_t dot = binary(kOpFMul, type_float, l[0], extract(v3, 0));
    dot = binary(kOpFAdd, type_float, dot, binary(kOpFMul, type_float, l[1], extract(v3, 1)));
    dot = binary(kOpFAdd, type_float, dot, binary(kOpFMul, type_float, l[2], extract(v3, 2)));
    const uint32_t inv = bound++;
    emit(code, kOpExtInst, {type_float, inv, glsl, kGlslInverseSqrt, d2});
    const uint32_t cosine = binary(kOpFMul, type_float, dot, inv);
    // the direction L/|L| is ill-conditioned near the light's centre (the same |dL| as above
    // over a small |L|), so the cone margin grows with sqrt(S / d2) |v3|: m = 1e-4 + 1e-5
    // sqrt(S) / |L| (1 + |v3|) (>= 4x the bound 2.4e-6 sqrt(S) / |L| |v3|). A NaN / inf
    // anywhere (d2 = 0, S = inf) makes m NaN or the compare false: no early-out.
    const uint32_t v3_len2 = binary(
        kOpFAdd, type_float,
        binary(kOpFAdd, type_float, binary(kOpFMul, type_float, extract(v3, 0), extract(v3, 0)),
               binary(kOpFMul, type_float, extract(v3, 1), extract(v3, 1))),
        binary(kOpFMul, type_float, extract(v3, 2), extract(v3, 2)));
    const uint32_t v3_len = bound++;
    emit(code, kOpExtInst, {type_float, v3_len, glsl, kGlslSqrt, v3_len2});
    const uint32_t scale_len = bound++;
    emit(code, kOpExtInst, {type_float, scale_len, glsl, kGlslSqrt, scale});
    const uint32_t c_cone_k = make_float(1.0e-5f);
    const uint32_t margin = binary(
        kOpFSub, type_float, c_cone_eps,
        binary(kOpFMul, type_float,
               binary(kOpFMul, type_float, binary(kOpFMul, type_float, c_cone_k, scale_len), inv),
               binary(kOpFAdd, type_float, c_one, v3_len)));
    const uint32_t outside =
        binary(kOpFOrdLessThanEqual, type_bool,
               binary(kOpFSub, type_float, cosine, extract(v1, 2)), margin);
    const uint32_t positive = binary(kOpFOrdGreaterThan, type_bool, extract(v1, 3), c_zero_f);
    const uint32_t cone = binary(kOpLogicalAnd, type_bool,
                                 binary(kOpLogicalAnd, type_bool, outside, positive), finite);
    predicate = binary(kOpLogicalOr, type_bool, predicate, cone);
  }
  const uint32_t early_label = bound++, cont_label = bound++;
  emit(code, kOpSelectionMerge, {cont_label, 0});
  emit(code, kOpBranchConditional, {predicate, early_label, cont_label});
  emit(code, kOpLabel, {early_label});
  if (spec.mode == 1) {
    emit(code, kOpKill, {});
  } else {
    const uint32_t c_neg_zero = bound++;
    emit(globals, kOpConstant, {type_float, c_neg_zero, 0x80000000u});
    const uint32_t c_neg_zero4 = bound++;
    emit(globals, kOpConstantComposite, {type_v4float, c_neg_zero4, c_neg_zero, c_neg_zero,
                                         c_neg_zero, c_neg_zero});
    if (spec.mode == 2) {
      emit(code, kOpStore, {out_color, c_neg_zero4});
    } else {
      // Mode 3: (-0, -0, -0, A), A = the body's own Location 0 .w (header, MODE 3).
      uint32_t alpha = 0;
      const char* why = NdEoCloneBodyAlpha(words, insts, def, storage, glsl, out_color, body_begin,
                                           body_end, first_label, block_end, insert, first_function,
                                           last_annotation, c_zero_f, bound, code, annotations,
                                           alpha, out_info);
      if (why) return fail(NdEarlyOutStatus::kUnsupported, why);
      const uint32_t value = bound++;
      emit(code, kOpCompositeConstruct, {type_v4float, value, c_neg_zero, c_neg_zero, c_neg_zero, alpha});
      emit(code, kOpStore, {out_color, value});
    }
    // gl_SampleMask[0] = all ones when the body writes the mask (a path that leaves a
    // statically written output unwritten would leave its value undefined).
    bool writes_mask = false;
    if (sample_mask) {
      for (size_t k = body_begin; k < body_end && !writes_mask; ++k) {
        if (insts[k].op != kOpStore) continue;
        uint32_t pointer = w(insts[k], 1);
        for (int guard = 0; guard < 8 && pointer != sample_mask; ++guard) {
          const Inst* in = def_inst(pointer);
          if (!in || (in->op != kOpAccessChain && in->op != kOpInBoundsAccessChain)) break;
          pointer = w(*in, 3);
        }
        writes_mask = pointer == sample_mask;
      }
    }
    if (writes_mask) {
      const Inst* array = def_inst(sample_mask_type);
      const uint32_t element = array && array->op == kOpTypeArray ? w(*array, 2) : 0;
      const Inst* element_type = def_inst(element);
      if (!element_type || element_type->op != kOpTypeInt || w(*element_type, 2) != 32)
        return fail(NdEarlyOutStatus::kUnsupported, "sample-mask-type");
      const uint32_t ptr_out = find_pointer(kStorageOutput, element);
      const uint32_t c_all = bound++;
      emit(globals, kOpConstant, {element, c_all, 0xFFFFFFFFu});
      const uint32_t pointer = bound++;
      emit(code, kOpAccessChain, {ptr_out, pointer, sample_mask, c_zero_u});
      emit(code, kOpStore, {pointer, c_all});
    }
    emit(code, kOpReturn, {});
  }
  emit(code, kOpLabel, {cont_label});
  (void)out_color_type;
  (void)in_type;

  // --- assemble ---
  std::vector<uint32_t> result;
  result.reserve(words.size() + globals.size() + annotations.size() + code.size());
  result.insert(result.end(), words.begin(), words.begin() + 5);
  result[3] = bound;
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    if (k == first_function) result.insert(result.end(), globals.begin(), globals.end());
    if (k == insert) {
      out_info.insert_word = uint32_t(result.size());
      result.insert(result.end(), code.begin(), code.end());
    }
    const size_t at = result.size();
    result.insert(result.end(), words.begin() + in.at, words.begin() + in.at + in.count);
    // OpPhi parents naming the first block now name %cont (it holds the old terminator).
    if (in.op == kOpPhi && k > block_end && k < body_end) {
      for (uint32_t pos = 4; pos < in.count; pos += 2)
        if (result[at + pos] == first_label_id) result[at + pos] = cont_label;
    }
    if (k == last_annotation) result.insert(result.end(), annotations.begin(), annotations.end());
  }
  if (last_annotation == SIZE_MAX && !annotations.empty())
    return fail(NdEarlyOutStatus::kInvalid, "annotations");
  out_info.slice = slice_count;
  out_info.added_words = uint32_t(result.size() - words.size());
  out_info.early_label = early_label;
  out_info.cont_label = cont_label;
  out_info.predicate = predicate;
  out_info.why = "";
  words = std::move(result);
  return NdEarlyOutStatus::kPatched;
}

}  // namespace quest_nd
