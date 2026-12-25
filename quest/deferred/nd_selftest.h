// The GPU selftest vectors of the O-V validator (nd_ov.comp mode 3). Deterministic; the
// expected outputs come from the C++ twins of the GLSL helpers (nd_gpu_types.h,
// tests/nd_light_ref.h).
//
// Upload / readback (validator host side, nd_validate.inc):
//  * input: kNdSelftestInWords (8) uint32 per vector, packed, at push `base`;
//  * dispatch: mode 3, rect = {0, 0, n, 1}, ceil(n / 8) x 1 x 1 workgroups;
//  * output: one uvec4 (16 bytes) per vector at push `native_out`;
//  * compare with NdSelftestCheck(); log `nd-light selftest ...`.
//
// Kinds (in[0]); p0..p6 = in[1..7]:
//   0 f32 -> f16 RTE (p0)                      out.x
//   1 f32 -> f16 RTZ (p0)                      out.x
//   2 ulp(p0, p1) fp16                         out = (ulp, bin, signed ULP as uint, ord16(p0))
//   3 blend: S = p0 (f16), o = asfloat(p1), model p2, mode p3
//                                              out = (S', TwoSum s bits, TwoSum e bits, 0)
//   4 / 5 / 6 / 11 / 12 RT1 decode ps6 / ps0 / ps4 / ps9 / ps14 of t = asfloat(p0..p3)
//                                              out.xyz = float bits
//   7 lmul(asfloat(p0), asfloat(p1))           out.x
//   8 CL(1 / asfloat(p0))           special values only (+-0, +-inf): A4
//   9 CL(inversesqrt(|asfloat(p0)|)) special values only (+0, +inf): A4
//  10 stencil gates of t = asfloat(p0)         out = float bits (gate, ps6, ps5/9, ps0 tree)
//  13 f16 -> f32 (p0)                          out.x
//  14 sticky rounding: s = asfloat(p0), e = asfloat(p1), rte = p2   out.x
//  15 ndVlen2(asfloat(p0, p1, p2))             out.x                          (D17)
//  16 ndAlphaTestRef(asfloat(p0), func p1, ref asfloat(p2))   out.x = 1 pass / 0
//  17 ndColorOutputWith(c, scale, mn, mx) = asfloat(p0..p3) on every channel   out = 4 floats
//  18 ndStencilOp(op p0, s p1, ref p2)         out.x (8-bit)                  (D2)
//  19 ndCompareU(func p0, a p1, b p2)          out.x = 1 / 0
// The light functions ndPs* themselves are checked bitwise against the decoded final modules
// on the PC GPU (tests/run_gpu_equiv.sh), not here (they need images and constant banks).
// Transcendental results (rcp / rsqrt / log2 / exp2 of ordinary values) are not correctly
// rounded on Adreno and are not part of the selftest (A4); no vector has fp32-denormal
// operands or results (the GPU may flush them).
#pragma once

#include <cstdint>
#include <vector>

#include "nd_gpu_types.h"
#include "tests/nd_light_ref.h"
// N0 G2 layout selftest: the CPU reference of the DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL probe
// (gmem_bench_r9.inc `g2`; quest_nfg_g2::Expected / Check).
#include "../nfg/nfg_g2_ref.h"

namespace quest_nd {

constexpr uint32_t kNdSelftestInWords = 8;

enum NdSelftestKind : uint32_t {
  kNdStF16Rte = 0, kNdStF16Rtz = 1, kNdStUlp = 2, kNdStBlend = 3, kNdStDecodePs6 = 4,
  kNdStDecodePs0 = 5, kNdStDecodePs4 = 6, kNdStLmul = 7, kNdStRcp = 8, kNdStRsqrt = 9,
  kNdStStencil = 10, kNdStDecodePs9 = 11, kNdStDecodePs14 = 12, kNdStF16ToF32 = 13,
  kNdStSticky = 14, kNdStVlen2 = 15, kNdStAlphaTest = 16, kNdStColorOut = 17, kNdStStencilOp = 18,
  kNdStCompare = 19,
};

struct NdSelftestVector {
  uint32_t in[kNdSelftestInWords];
  uint32_t expected[4];
};

inline const char* NdSelftestKindName(uint32_t kind) {
  switch (kind) {
    case kNdStF16Rte: return "f16rte";
    case kNdStF16Rtz: return "f16rtz";
    case kNdStUlp: return "ulp";
    case kNdStBlend: return "blend";
    case kNdStDecodePs6: return "rt1ps6";
    case kNdStDecodePs0: return "rt1ps0";
    case kNdStDecodePs4: return "rt1ps4";
    case kNdStLmul: return "lmul";
    case kNdStRcp: return "rcp";
    case kNdStRsqrt: return "rsqrt";
    case kNdStStencil: return "stencil";
    case kNdStDecodePs9: return "rt1ps9";
    case kNdStDecodePs14: return "rt1ps14";
    case kNdStF16ToF32: return "f16tof32";
    case kNdStSticky: return "sticky";
    case kNdStVlen2: return "vlen2";
    case kNdStAlphaTest: return "alphatest";
    case kNdStColorOut: return "colorout";
    case kNdStStencilOp: return "stencilop";
    case kNdStCompare: return "compare";
    default: return "?";
  }
}

// The expected output of one vector (the C++ twin of nd_ov.comp ndSelftest).
inline void NdSelftestEvaluate(const uint32_t in[kNdSelftestInWords], uint32_t out[4]) {
  const uint32_t kind = in[0], p0 = in[1], p1 = in[2], p2 = in[3], p3 = in[4];
  out[0] = out[1] = out[2] = out[3] = 0;
  auto f = [](uint32_t u) { return NdBitsF32(u); };
  auto u = [](float x) { return NdF32Bits(x); };
  switch (kind) {
    case kNdStF16Rte: out[0] = ndF32ToF16Rte(f(p0)); break;
    case kNdStF16Rtz: out[0] = ndF32ToF16Rtz(f(p0)); break;
    case kNdStUlp:
      out[0] = ndUlp16(p0, p1);
      out[1] = ndUlpBin16(p0, p1);
      out[2] = uint32_t(ndSignedUlp16(p0, p1));
      out[3] = ndOrd16(p0);
      break;
    case kNdStBlend: {
      const NdTwoSum ts = ndTwoSum(ndF16ToF32(p0), ndSrcRound(p2, f(p1)));
      out[0] = ndBlendChannel(p2, p3, p0, f(p1));
      out[1] = u(ts.s);
      out[2] = u(ts.e);
      break;
    }
    case kNdStDecodePs6: case kNdStDecodePs0: case kNdStDecodePs4: case kNdStDecodePs9:
    case kNdStDecodePs14: {
      const NdRef4 t{f(p0), f(p1), f(p2), f(p3)};
      NdRef3 n{};
      if (kind == kNdStDecodePs6) n = NdRefDecodeRt1Ps6(t);
      else if (kind == kNdStDecodePs0) n = NdRefDecodeRt1Ps0(t);
      else if (kind == kNdStDecodePs4) n = NdRefDecodeRt1Ps4(t);
      else if (kind == kNdStDecodePs9) n = NdRefDecodeRt1Ps9(t);
      else n = NdRefDecodeRt1Ps14(t);
      out[0] = u(n.x);
      out[1] = u(n.y);
      out[2] = u(n.z);
      break;
    }
    case kNdStLmul: out[0] = u(NdRefLmul(f(p0), f(p1))); break;
    case kNdStRcp: {
      const float x = f(p0);
      const float m = 3.4028234663852885981170418348452e+38f;
      // Special values only: 1 / +-0 = +-inf -> +-FLT_MAX; 1 / +-inf = +-0.
      out[0] = std::isinf(x) ? u(std::signbit(x) ? -0.0f : 0.0f) : u(std::signbit(x) ? -m : m);
      break;
    }
    case kNdStRsqrt: {
      const float x = f(p0);
      const float m = 3.4028234663852885981170418348452e+38f;
      out[0] = std::isinf(x) ? u(0.0f) : u(m);  // rsqrt(inf) = 0, rsqrt(0) = inf -> FLT_MAX
      break;
    }
    case kNdStStencil: {
      const NdRef4 g = NdRefStencilGates(f(p0));
      out[0] = u(g.x);
      out[1] = u(g.y);
      out[2] = u(g.z);
      out[3] = u(g.w);
      break;
    }
    case kNdStF16ToF32: out[0] = u(ndF16ToF32(p0)); break;
    case kNdStSticky: out[0] = ndF32ToF16Sticky(f(p0), f(p1), p2 != 0); break;
    case kNdStVlen2: out[0] = u(NdRefVlen2(f(p0), f(p1), f(p2))); break;
    case kNdStAlphaTest: out[0] = NdRefAlphaTest(f(p0), p1, f(p2)) ? 1u : 0u; break;
    case kNdStColorOut: out[0] = out[1] = out[2] = out[3] = u(NdRefColorOutput(f(p0), f(p1), f(p2), f(p3))); break;
    case kNdStStencilOp: out[0] = NdStencilOp(p0, p1, p2); break;
    case kNdStCompare: out[0] = NdCompare(p0, p1, p2) ? 1u : 0u; break;
    default: out[0] = out[1] = out[2] = out[3] = 0xDEADu; break;
  }
}

// Vectors whose expected value is the uncontracted fp32 result of a multiply-add chain: the
// default (contractable) build may fuse it (the device's choice, like in the final fragment
// modules), so there a mismatch is counted as `contracted`, not bad; the precise build must
// match (D15 / D17).
inline bool NdSelftestContractable(uint32_t kind) { return kind == kNdStVlen2; }

inline bool NdSelftestCheck(const NdSelftestVector& v, const uint32_t got[4]) {
  return got[0] == v.expected[0] && got[1] == v.expected[1] && got[2] == v.expected[2] &&
         got[3] == v.expected[3];
}

struct NdSelftestRng {
  uint64_t s = 0x9E3779B97F4A7C15ull;
  uint32_t Next() {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return uint32_t(s >> 32);
  }
};

inline std::vector<NdSelftestVector> NdSelftestVectors() {
  std::vector<NdSelftestVector> v;
  NdSelftestRng rng;
  auto add = [&v](uint32_t kind, uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0) {
    NdSelftestVector x{};
    x.in[0] = kind;
    x.in[1] = a;
    x.in[2] = b;
    x.in[3] = c;
    x.in[4] = d;
    NdSelftestEvaluate(x.in, x.expected);
    v.push_back(x);
  };
  auto unorm = [](uint32_t byte) { return NdF32Bits(float(byte & 0xFFu) / 255.0f); };
  // fp32 -> fp16: boundaries (ties, overflow, subnormal steps), NaN, inf, then random
  // normals of every fp16-relevant exponent (no fp32 denormals).
  const uint32_t f16_edges[] = {
      0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x477FE000u, 0x477FEFFFu, 0x477FF000u,
      0x477FF001u, 0x47800000u, 0xC77FF000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC12345u,
      0x7F800001u, 0x38800000u, 0x387FFFFFu, 0x33800000u, 0x33000000u, 0x33000001u, 0x32FFFFFFu,
      0x33C00000u, 0x38000000u, 0x3F801000u, 0x3F803000u, 0x3F800FFFu, 0x3F801001u, 0x0C000000u};
  for (uint32_t e : f16_edges) {
    add(kNdStF16Rte, e);
    add(kNdStF16Rtz, e);
  }
  for (int i = 0; i < 256; ++i) {
    const uint32_t exp = 100u + (rng.Next() % 46u);  // 2^-27 .. 2^18
    const uint32_t x = (rng.Next() & 0x807FFFFFu) | (exp << 23);
    add(kNdStF16Rte, x);
    add(kNdStF16Rtz, x);
  }
  // fp16 -> fp32 and ULP / bins.
  const uint32_t h_edges[] = {0x0000u, 0x8000u, 0x0001u, 0x03FFu, 0x0400u, 0x3C00u, 0x7BFFu, 0x7C00u,
                              0xFC00u, 0x7E00u, 0x7C01u, 0xFE01u, 0x8001u, 0xBC00u};
  for (uint32_t a : h_edges) {
    add(kNdStF16ToF32, a);
    for (uint32_t b : h_edges) add(kNdStUlp, a, b);
  }
  for (int i = 0; i < 128; ++i) {
    const uint32_t a = rng.Next() & 0xFFFFu;
    const uint32_t d = 1u + (rng.Next() % 2000u);
    add(kNdStUlp, a, (a + d) & 0xFFFFu);
    add(kNdStF16ToF32, a);
  }
  // Blend models: every model x {replace, add}, S in a sane HDR range, o of every
  // magnitude relative to ulp16(S), including constructed exact ties.
  for (int i = 0; i < 96; ++i) {
    const uint32_t S = ((rng.Next() % 0x7700u) + 0x0400u) | (rng.Next() & 0x8000u);  // normal, S + 1 finite
    const float Sf = ndF16ToF32(S);
    float o;
    const uint32_t pick = i % 4;
    if (pick == 0) {
      o = NdBitsF32((rng.Next() & 0x807FFFFFu) | ((110u + rng.Next() % 30u) << 23));
    } else {
      // A tie / near-tie of S + o at the midpoint to the next fp16.
      const float next = ndF16ToF32(S + 1u);
      const float mid_off = (next - Sf) * 0.5f;  // exact
      o = mid_off;
      if (pick == 2) o = NdBitsF32(NdF32Bits(mid_off) + 1u);
      if (pick == 3) o = NdBitsF32(NdF32Bits(mid_off) - 1u);
    }
    for (uint32_t m = 0; m < 6; ++m) {
      add(kNdStBlend, S, NdF32Bits(o), m, kNdModeAdd);
      add(kNdStBlend, S, NdF32Bits(o), m, kNdModeReplace);
    }
  }
  // Sticky rounding: exact fp16 values and ties with a tiny error term of either sign.
  for (int i = 0; i < 64; ++i) {
    const uint32_t h = ((rng.Next() % 0x7700u) + 0x0400u);
    const float a = ndF16ToF32(h);
    const float tie = (a + ndF16ToF32(h + 1u)) * 0.5f;
    const float s = (i & 1) ? tie : a;
    const float e = std::ldexp((i & 2) ? 1.0f : -1.0f, std::ilogb(s) - 30);
    add(kNdStSticky, NdF32Bits(s), NdF32Bits(e), 1u);
    add(kNdStSticky, NdF32Bits(s), NdF32Bits(e), 0u);
    add(kNdStSticky, NdF32Bits(-s), NdF32Bits(-e), 1u);
    add(kNdStSticky, NdF32Bits(-s), NdF32Bits(-e), 0u);
  }
  // RT1 decodes: every w byte with random xyz bytes, plus random full vectors.
  const uint32_t decode_kinds[] = {kNdStDecodePs6, kNdStDecodePs0, kNdStDecodePs4, kNdStDecodePs9,
                                   kNdStDecodePs14};
  for (uint32_t w = 0; w < 256; ++w) {
    const uint32_t r = rng.Next();
    for (uint32_t k : decode_kinds) add(k, unorm(r), unorm(r >> 8), unorm(r >> 16), unorm(w));
  }
  for (int i = 0; i < 64; ++i) {
    const uint32_t r = rng.Next();
    for (uint32_t k : decode_kinds) add(k, unorm(r), unorm(r >> 8), unorm(r >> 16), unorm(r >> 24));
  }
  // Stencil gates: every byte.
  for (uint32_t b = 0; b < 256; ++b) add(kNdStStencil, unorm(b));
  // lmul: zero / denormal guards and ordinary products (normal results only).
  const uint32_t lm_a[] = {0x00000000u, 0x80000000u, 0x00000001u, 0x807FFFFFu, 0x3F800000u,
                           0xC0400000u, 0x3B808081u, 0x42FF0000u};
  const uint32_t lm_k[] = {0x43800000u, 0xBE800000u, 0x40000000u, 0x3F7F0000u, 0xC3000000u};
  for (uint32_t a : lm_a)
    for (uint32_t k : lm_k) add(kNdStLmul, a, k);
  // Special values only (A4).
  for (uint32_t x : {0x00000000u, 0x80000000u, 0x7F800000u, 0xFF800000u}) add(kNdStRcp, x);
  for (uint32_t x : {0x00000000u, 0x7F800000u}) add(kNdStRsqrt, x);
  // D17: |Vr|^2 (normal products and sums only: no fp32 denormal / overflow), alpha test
  // (every function, ties, NaN), colour output (scale, NaN -> 0, clamp, min > max = pass).
  for (int i = 0; i < 64; ++i) {
    uint32_t c[3];
    for (uint32_t& x : c) x = (rng.Next() & 0x807FFFFFu) | ((100u + rng.Next() % 50u) << 23);
    add(kNdStVlen2, c[0], c[1], c[2]);
  }
  const float at_vals[] = {0.0f, 0.5f, 0.25f, 1.0f, -1.0f, 0.499999970f, 0.500000060f};
  const uint32_t nan_bits = 0x7FC00000u;
  for (uint32_t func = 0; func < 8; ++func) {
    for (float a : at_vals) add(kNdStAlphaTest, NdF32Bits(a), func, NdF32Bits(0.5f));
    add(kNdStAlphaTest, nan_bits, func, NdF32Bits(0.5f));
    add(kNdStAlphaTest, NdF32Bits(0.5f), func, nan_bits);
  }
  // (no -0: the sign of a zero through the clamp chain is the compiler's choice, and fp16
  // ULP comparison treats +-0 as equal anyway)
  const float co_c[] = {0.0f, 1.5f, -2.0f, 70000.0f, 3.0e-3f, -0.5f};
  const float co_s[] = {1.0f, 2.0f, 0.5f};
  const float co_range[][2] = {{0.0f, 65504.0f}, {1.0f, 0.0f}, {-7000.0f, 7000.0f}, {0.25f, 0.25f}};
  for (float c : co_c)
    for (float sc : co_s)
      for (const auto& r : co_range) add(kNdStColorOut, NdF32Bits(c), NdF32Bits(sc), NdF32Bits(r[0]), NdF32Bits(r[1]));
  add(kNdStColorOut, nan_bits, NdF32Bits(1.0f), NdF32Bits(0.0f), NdF32Bits(1.0f));    // NaN -> 0
  add(kNdStColorOut, NdF32Bits(1.0f), NdF32Bits(1.0f), NdF32Bits(1.0f), NdF32Bits(0.0f));  // min > max
  for (uint32_t op = 0; op < 8; ++op)
    for (uint32_t st : {0u, 1u, 0x7Fu, 0x80u, 0xFEu, 0xFFu}) add(kNdStStencilOp, op, st, 0x5Au);
  for (uint32_t func = 0; func < 8; ++func)
    for (uint32_t a : {0u, 1u, 2u})
      for (uint32_t b : {0u, 1u, 2u}) add(kNdStCompare, func, a, b);
  return v;
}

}  // namespace quest_nd
