// The exact K1 rewrites of the final vertex modules, header only (no Vulkan), with their host test
// quest/m28/tests/k1_tests.cpp.
//
// K1-S (the stereo tail; the rewrite itself is PatchVertexEyeMatrix(words, affine_tail = true) in
// stereo_spirv.h): gl_Position = p + o instead of m * p + o.
//   WHY EXACT. m is the identity in every draw: g_eye_left is initialised to I and never written,
//   UpdateRightMatrix copies g_eye_left and writes only o (and k), PushEyeWith pushes one of the two,
//   the multiview variant selects the identity columns for view 0. For each component r the old tail
//   computes S_r = sum_j M[j][r] p_j and then S_r + o_r. With M = I every product is exact (1 * p_r,
//   0 * p_j = +-0 for finite p_j), so in ANY order of the additions and with or without FMA
//   contraction S_r = p_r, except that S_r may be +0 where p_r = -0 (a sum of zeros is -0 only if all
//   are -0). Hence
//     S_r + o_r == p_r + o_r   bit for bit   whenever every p_j is finite, unless p_r = -0 and o_r = -0
//   (then both results are zeros, of possibly different sign). The new FAdd is NoContraction, so the
//   driver cannot fuse it with the guest's last multiply (the old FAdd consumed a MatrixTimesVector,
//   which no FMA could absorb either). Consequences:
//     * the left eye pushes o = +0: identical bits, always (for finite p);
//     * the right eye pushes o = (-ipd P00, -ipd P01, 0, 0); P01 = 0 for the scene projection, so
//       o_y = -0 and a vertex with p_y = -0 can get gl_Position.y = -0 instead of +0. -0 and +0 are
//       the same point for clipping (-w <= y <= w), the perspective divide (+-0 / w) and the viewport
//       transform (oy + h/2 * (+-0) = oy): the rasterized fragments, depth and every varying are the
//       same;
//     * a non-finite p_j (inf / NaN, j != r) made the whole old position NaN (0 * inf); the new one
//       keeps the finite components. The primitive has a non-finite vertex either way (Vulkan leaves
//       its rasterization undefined); the guest's Xenos multiplies (0 * x = 0) make it rare;
//     * denormals: the argument assumes the products and sums keep fp32 denormals or flush them the same
//       way. A driver that flushes denormals in OpFMul but not in OpFAdd (or the other way) can give, for a
//       denormal p_r (|p_r| < 1.2e-38) and o_r = 0, 0 on the old path (1 * p_r flushed) and p_r on the new
//       one. Geometrically nothing (|p| < 1.2e-38 clip units, far below one sub-pixel step); the host test
//       runs without flush-to-zero and cannot see it, the on-device O-G alt 1 run (value 2) would.
//   The host test checks the identity on special and random values for several summation orders,
//   proves per module that the new one differs from the old one only in the tails
//   (K1ProveTailOnly), runs both through the SPIR-V interpreter with real eye blocks, and spirv-val.
//
// K1-R(a) (gta4_quest_k1_shadow_i32): the UBO rewrite (native_spirv_ubo_constants.h) turns a dynamic
// bank read such as shadowzdir_vs0's c[208 + min(a0, 47)] into
//   %i = OpIMul %int %a %int_16          (32 bit, the guest's own index arithmetic)
//   %l = OpSConvert %long %i; %u = OpBitcast %ulong %l     (the BDA address offset, 64 bit)
//   %w = OpUConvert %uint %u             (added by the UBO rewrite); >> 4; clamp; access chain
// (the 64-bit IAdd of the bank address that also reads %u is dead once the load went to the UBO).
// K1NarrowIndexConversions replaces %w = OpUConvert %uint %u by %w = OpBitcast %uint %i (or
// OpCopyObject when %i already has %w's type): the low 32 bits of a 32 -> 64 sign / zero extension,
// through bit casts, are the 32-bit source's bits for every input, so the access chain index is the
// same. No range argument is needed (the multiply is already 32 bit).
// Every OpUConvert to a 32-bit integer whose operand is (OpBitcast to a 64-bit integer)* of an
// OpSConvert / OpUConvert to a 64-bit integer from a 32-bit integer is rewritten -- in every module
// the pass is run on, not only shadowzdir_vs0 (the ped bone reads have the same form). Same result
// id, same word count, nothing else changes.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace quest_stereo {

namespace k1_detail {
struct Inst {
  size_t at;
  uint32_t op, count;
};
inline bool Split(const std::vector<uint32_t>& words, std::vector<Inst>& out) {
  out.clear();
  if (words.size() < 5 || words[0] != 0x07230203u) return false;
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFFu;
    if (!count || i + count > words.size()) return false;
    out.push_back({i, op, count});
    i += count;
  }
  return true;
}
// Opcodes whose words are (op, result type, result id, ...) and that can produce an integer.
inline bool TypedValueOp(uint32_t op) {
  switch (op) {
    case 12:                       // ExtInst (SMin / SClamp / ...)
    case 43: case 50:              // Constant / SpecConstant
    case 61:                       // Load
    case 77: case 81:              // VectorExtractDynamic / CompositeExtract
    case 83:                       // CopyObject
    case 109: case 110:            // ConvertFToU / ConvertFToS
    case 113: case 114: case 124:  // UConvert / SConvert / Bitcast
    case 126:                      // SNegate
    case 128: case 130: case 132:  // IAdd / ISub / IMul
    case 134: case 135: case 137: case 138: case 139:  // UDiv SDiv UMod SRem SMod
    case 169:                      // Select
    case 194: case 195: case 196:  // shifts
    case 197: case 198: case 199: case 200:  // bitwise
      return true;
    default:
      return false;
  }
}
}  // namespace k1_detail

struct K1NarrowResult {
  bool ok = false;          // parsed
  uint32_t rewritten = 0;   // OpUConvert instructions replaced
  uint32_t candidates = 0;  // OpUConvert to a 32-bit integer from a 64-bit one (rewritten or not)
};

inline K1NarrowResult K1NarrowIndexConversions(std::vector<uint32_t>& words) {
  using namespace k1_detail;
  enum : uint32_t { OpTypeInt = 21, OpCopyObject = 83, OpUConvert = 113, OpSConvert = 114, OpBitcast = 124 };
  K1NarrowResult r;
  std::vector<Inst> insts;
  if (!Split(words, insts)) return r;
  r.ok = true;
  struct IntType {
    uint32_t width = 0;
  };
  std::unordered_map<uint32_t, IntType> ints;     // scalar OpTypeInt id -> width
  std::unordered_map<uint32_t, size_t> defs;      // typed value result id -> instruction index
  for (size_t k = 0; k < insts.size(); ++k) {
    const uint32_t* w = words.data() + insts[k].at;
    if (insts[k].op == OpTypeInt && insts[k].count >= 4) ints[w[1]] = {w[2]};
    else if (TypedValueOp(insts[k].op) && insts[k].count >= 3) defs[w[2]] = k;
  }
  const auto width_of_type = [&](uint32_t type) -> uint32_t {
    const auto t = ints.find(type);
    return t == ints.end() ? 0 : t->second.width;
  };
  const auto def = [&](uint32_t id) -> const uint32_t* {
    const auto d = defs.find(id);
    return d == defs.end() ? nullptr : words.data() + insts[d->second].at;
  };
  for (size_t k = 0; k < insts.size(); ++k) {
    if (insts[k].op != OpUConvert || insts[k].count != 4) continue;
    uint32_t* w = words.data() + insts[k].at;
    const uint32_t result_type = w[1];
    if (width_of_type(result_type) != 32) continue;
    uint32_t x = w[3];
    const uint32_t* d = def(x);
    if (!d || width_of_type(d[1]) != 64) continue;
    ++r.candidates;
    int depth = 0;
    while (d && (d[0] & 0xFFFFu) == OpBitcast && width_of_type(d[1]) == 64 && depth++ < 4) {
      x = d[3];
      d = def(x);
    }
    if (!d || ((d[0] & 0xFFFFu) != OpSConvert && (d[0] & 0xFFFFu) != OpUConvert) || (d[0] >> 16) != 4 ||
        width_of_type(d[1]) != 64)
      continue;
    const uint32_t source = d[3];
    const uint32_t* s = def(source);
    if (!s || width_of_type(s[1]) != 32) continue;
    // Same word count (4): op, result type, result id, operand.
    w[0] = (4u << 16) | (s[1] == result_type ? OpCopyObject : OpBitcast);
    w[3] = source;
    ++r.rewritten;
  }
  return r;
}

// K1-S prover: `affine` is `legacy` (both PatchVertexEyeMatrix of the same input, affine_tail
// false / true) with every tail
//   %c = OpAccessChain %ptr_mat4 %push %member ; %m = OpLoad %mat4 %c ; %r = OpMatrixTimesVector %v4 %m %p
//   %oc = OpAccessChain ... ; %o = OpLoad ... ; %s = OpFAdd %v4 %r %o
// replaced by
//   %oc = OpAccessChain ... ; %o = OpLoad ... ; %s = OpFAdd %v4 %p %o      (%s NoContraction)
// and nothing else: the same header (bound included), every other instruction word for word, %p
// the value the tail loaded from the Position target right before, %m loaded through an access
// chain into the push block, and exactly the tails' %s decorated NoContraction.
struct K1TailProof {
  bool ok = false;
  uint32_t tails = 0;
  std::string why;
};

inline K1TailProof K1ProveTailOnly(const std::vector<uint32_t>& legacy, const std::vector<uint32_t>& affine) {
  using namespace k1_detail;
  enum : uint32_t {
    OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpDecorate = 71, OpFAdd = 129,
    OpMatrixTimesVector = 145
  };
  constexpr uint32_t kNoContraction = 42, kStoragePushConstant = 9;
  K1TailProof proof;
  std::vector<Inst> li, ai;
  if (!Split(legacy, li) || !Split(affine, ai)) {
    proof.why = "parse";
    return proof;
  }
  for (int h = 0; h < 5; ++h) {
    if (legacy[h] != affine[h]) {
      proof.why = "header word " + std::to_string(h);
      return proof;
    }
  }
  std::unordered_set<uint32_t> push_vars;
  for (const Inst& in : li) {
    const uint32_t* w = legacy.data() + in.at;
    if (in.op == OpVariable && in.count >= 4 && w[3] == kStoragePushConstant) push_vars.insert(w[2]);
  }
  const auto same = [&](size_t a, size_t b) {
    return li[a].count == ai[b].count &&
           std::equal(legacy.begin() + li[a].at, legacy.begin() + li[a].at + li[a].count,
                      affine.begin() + ai[b].at);
  };
  std::unordered_set<uint32_t> decorated, sums;
  size_t a = 0, b = 0;
  while (a < li.size() || b < ai.size()) {
    if (a < li.size() && b < ai.size() && same(a, b)) {
      ++a;
      ++b;
      continue;
    }
    if (b < ai.size() && ai[b].op == OpDecorate && ai[b].count == 3 &&
        affine[ai[b].at + 2] == kNoContraction) {
      decorated.insert(affine[ai[b].at + 1]);
      ++b;
      continue;
    }
    // A tail: legacy[a..a+5] vs affine[b..b+2], preceded by the same OpLoad %p.
    if (a + 5 < li.size() && b + 2 < ai.size() && a > 0 && li[a].op == OpAccessChain &&
        li[a + 1].op == OpLoad && li[a + 2].op == OpMatrixTimesVector && li[a + 5].op == OpFAdd &&
        li[a - 1].op == OpLoad && li[a].count == 5 && li[a + 1].count == 4 && li[a + 2].count == 5 &&
        li[a + 5].count == 5 && ai[b + 2].op == OpFAdd && ai[b + 2].count == 5 && same(a + 3, b) &&
        same(a + 4, b + 1)) {
      const uint32_t* chain = legacy.data() + li[a].at;
      const uint32_t* load = legacy.data() + li[a + 1].at;
      const uint32_t* mul = legacy.data() + li[a + 2].at;
      const uint32_t* old_sum = legacy.data() + li[a + 5].at;
      const uint32_t* new_sum = affine.data() + ai[b + 2].at;
      const uint32_t* p_load = legacy.data() + li[a - 1].at;
      const uint32_t o = legacy[li[a + 4].at + 2];
      const bool ok = push_vars.count(chain[3]) && load[3] == chain[2] && mul[3] == load[2] &&
                      mul[4] == p_load[2] && old_sum[1] == new_sum[1] && old_sum[2] == new_sum[2] &&
                      old_sum[3] == mul[2] && old_sum[4] == o && new_sum[3] == p_load[2] && new_sum[4] == o &&
                      a + 6 < li.size() && b + 3 < ai.size() && same(a + 6, b + 3) &&
                      li[a + 6].op == OpStore && legacy[li[a + 6].at + 2] == old_sum[2] &&
                      p_load[3] == legacy[li[a + 6].at + 1];  // %p loaded from the stored target
      if (!ok) {
        proof.why = "tail operands at legacy instruction " + std::to_string(a);
        return proof;
      }
      sums.insert(new_sum[2]);
      ++proof.tails;
      a += 6;
      b += 3;
      continue;
    }
    proof.why = "difference at legacy instruction " + std::to_string(a) + " / affine " + std::to_string(b);
    return proof;
  }
  if (decorated != sums) {
    proof.why = "NoContraction decorations " + std::to_string(decorated.size()) + " != tails " +
                std::to_string(sums.size());
    return proof;
  }
  if (!proof.tails) {
    proof.why = "no tail";
    return proof;
  }
  proof.ok = true;
  return proof;
}

// NEGATIVE CONTROL of the on-device K1-S oracles (gta4_quest_k1_neg with gta4_quest_k1_eye_affine 2): every K1-S
// tail of `words` (an affine-tail module: %o = OpLoad of a push-block vec4, then %s = OpFAdd %p %o decorated
// NoContraction) adds o * (1 + 2^-10, 1 + 2^-10, 1, 1) instead of o -- the right eye's x shift moves by
// 2^-10 * ipd * P00 ~ 0.047 * 2^-10 ~ 5e-5 clip units (o.y is 0, the left eye's o is 0: only the right eye
// changes). Returns the tails changed (0: none,
// words untouched). The oracle must report DIFF in the right eye with it, else it is blind.
inline uint32_t K1NegControlTail(std::vector<uint32_t>& words) {
  using namespace k1_detail;
  enum : uint32_t {
    OpTypeFloat = 22, OpTypeVector = 23, OpConstant = 43, OpConstantComposite = 44, OpFunction = 54,
    OpLoad = 61, OpAccessChain = 65, OpDecorate = 71, OpFAdd = 129, OpFMul = 133
  };
  std::vector<Inst> insts;
  if (!Split(words, insts)) return 0;
  std::unordered_set<uint32_t> no_contraction, chains;
  std::unordered_map<uint32_t, uint32_t> vec_component;  // vector type -> component type
  std::unordered_map<uint32_t, uint32_t> float32;        // float type id -> 1
  size_t first_function = SIZE_MAX;
  for (size_t k = 0; k < insts.size(); ++k) {
    const uint32_t* w = words.data() + insts[k].at;
    if (insts[k].op == OpDecorate && insts[k].count == 3 && w[2] == 42) no_contraction.insert(w[1]);
    if (insts[k].op == OpTypeFloat && insts[k].count >= 3 && w[2] == 32) float32[w[1]] = 1;
    if (insts[k].op == OpTypeVector && insts[k].count == 4 && w[3] == 4) vec_component[w[1]] = w[2];
    if (insts[k].op == OpAccessChain) chains.insert(w[2]);
    if (insts[k].op == OpFunction && first_function == SIZE_MAX) first_function = k;
  }
  if (first_function == SIZE_MAX) return 0;
  // Tails: %o = OpLoad %v4 %chain directly followed by %s = OpFAdd %v4 %p %o with %s NoContraction.
  std::vector<size_t> loads;
  uint32_t v4 = 0;
  for (size_t k = 0; k + 1 < insts.size(); ++k) {
    const uint32_t* l = words.data() + insts[k].at;
    const uint32_t* a = words.data() + insts[k + 1].at;
    if (insts[k].op != OpLoad || insts[k].count != 4 || insts[k + 1].op != OpFAdd || insts[k + 1].count != 5) continue;
    if (!chains.count(l[3]) || a[4] != l[2] || !no_contraction.count(a[2]) || a[1] != l[1]) continue;
    const auto c = vec_component.find(l[1]);
    if (c == vec_component.end() || !float32.count(c->second)) continue;
    if (v4 && v4 != l[1]) continue;
    v4 = l[1];
    loads.push_back(k);
  }
  if (loads.empty()) return 0;
  uint32_t bound = words[3];
  const uint32_t f32 = vec_component[v4];
  const uint32_t k_scale = bound++, k_one = bound++, k_vec = bound++;
  float scale = 1.0f + 1.0f / 1024.0f, one = 1.0f;
  uint32_t scale_bits, one_bits;
  std::memcpy(&scale_bits, &scale, 4);
  std::memcpy(&one_bits, &one, 4);
  std::vector<uint32_t> out;
  out.reserve(words.size() + 16 + loads.size() * 5);
  out.insert(out.end(), words.begin(), words.begin() + 5);
  size_t next = 0;
  for (size_t k = 0; k < insts.size(); ++k) {
    if (k == first_function) {
      const uint32_t c[] = {(4u << 16) | OpConstant, f32, k_scale, scale_bits, (4u << 16) | OpConstant, f32, k_one,
                            one_bits, (7u << 16) | OpConstantComposite, v4, k_vec, k_scale, k_scale, k_one, k_one};
      out.insert(out.end(), c, c + sizeof(c) / sizeof(c[0]));
    }
    out.insert(out.end(), words.begin() + insts[k].at, words.begin() + insts[k].at + insts[k].count);
    if (next < loads.size() && loads[next] == k) {
      const uint32_t o = words[insts[k].at + 2], scaled = bound++;
      const uint32_t mul[] = {(5u << 16) | OpFMul, v4, scaled, o, k_vec};
      out.insert(out.end(), mul, mul + 5);
      // the FAdd right after: its o operand becomes the scaled one
      const size_t add = insts[k + 1].at;
      out.insert(out.end(), words.begin() + add, words.begin() + add + 4);
      out.push_back(scaled);
      ++k;  // the FAdd is written
      ++next;
    }
  }
  out[3] = bound;
  words = std::move(out);
  return uint32_t(loads.size());
}

}  // namespace quest_stereo
