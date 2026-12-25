// The single source of the O-V validator's compute ABI, and the scalar fp16 / ULP /
// blend-model definitions that the GLSL mirror (shaders/nd_gpu_types.glsl) implements
// identically. C++ static_asserts the layout here; check_nd_layout.py checks the SPIR-V
// member offsets against the same numbers (quest/tools/nd/).
//
// Pure header: <cstdint>, <cstring>, <cmath> only. Included at global scope (host tests)
// and inside namespace rex::graphics::gta4_native (nd_validate.inc); all inline.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace quest_nd {

// ---------------------------------------------------------------------------------------
// Descriptor set 0 (the only set):
//   binding 0 = combined image samplers, count kNdOvImageCount, stage COMPUTE.
//   All 64 entries are always written (unused: the renderer's null 2D view + null sampler).
//   Indices are dynamically uniform (the light loop is uniform): needs
//   shaderSampledImageArrayDynamicIndexing.
constexpr uint32_t kNdOvImageCount = 64;
constexpr uint32_t kNdOvMaxLights = 256;
constexpr uint32_t kNdOvLocalSize = 8;       // local_size_x = local_size_y = 8
constexpr uint32_t kNdOvModelCount = 6;      // D2 blend rounding models
constexpr uint32_t kNdOvBinCount = 12;       // ndUlpBin
constexpr uint32_t kNdOvFamilySlots = 16;
constexpr uint32_t kNdTexNone = 0xFFu;       // NdGpuLight::tex byte for an unused stage

// ---------------------------------------------------------------------------------------
// Push constants: 96 bytes, COMPUTE. 64-bit addresses are uvec2 (lo, hi).
struct NdOvPush {                       // offset
  uint32_t lights[2];                   //  0  BDA: NdGpuLight[]
  uint32_t base[2];                     //  8  BDA: uint2 per pixel = RGBA16F bits (x = R | G<<16,
                                        //     y = B | A<<16), rect row-major (row pitch rect.w).
                                        //     Mode 3 (selftest): NdSelftestVector::in, 8 words each
  uint32_t real[2];                     // 16  BDA: same layout, the real HDR to compare with
  uint32_t stencil[2];                  // 24  BDA: 1 byte per pixel (row pitch rect.w bytes); 0 = none
  uint32_t stats[2];                    // 32  BDA: NdOvStats (zeroed by C before the dispatch)
  uint32_t native_out[2];               // 40  BDA: uint2 per pixel, the primary model's sum (dump);
                                        //     0 = off. Mode 3: uvec4 results per vector
  uint32_t aux_out[2];                  // 48  BDA: uint per pixel = min(max RGB ULP, 0xFFFF) |
                                        //     last_toucher << 16 (0xFFFF none); 0 = off.
                                        //     kNdOvSunPart (P0, D18): bits 16-23 last toucher
                                        //     (0xFF none), 24-27 the PCF compare results, 28
                                        //     shadow edge, 29 a PCF ran (NdOvAuxP0*)
  uint32_t first_light, light_count;    // 56, 60
  int32_t rect[4];                      // 64  x0, y0, w, h in HDR image pixels (left eye window)
  uint32_t mode;                        // 80  0 compare (chain / globals), 1 step compare (+ cls),
                                        //     3 selftest (rect = {0, 0, n, 1})
  uint32_t flags;                       // 84  kNdOv* below
  uint32_t primary_model;               // 88  0..5 (D2)
  uint32_t sample;                      // 92  sample number (debug)
};                                      // 96

enum : uint32_t {
  kNdOvSunPart = 1u << 0,               // apply each global's stencil test against `stencil`
  kNdOvAlphaInformational = 1u << 1,    // alpha not comparable (coverage, 8.3a): exact[] = RGB only
  kNdOvFlipY = 1u << 2,                 // debug (validate_flags bit 3): handled on the host in the
                                        // ray map (NdRayMapFromWvp conv); the shader ignores it
  kNdOvNoEarlyOut = 1u << 3,            // debug (validate_flags bit 7): evaluate every light fully
  kNdOvWriteImages = 1u << 4,           // write native_out / aux_out
  // R1 fix D2: the base is the colour the draw's scope clears to (load-op CLEAR, GS clear
  // value (0, 0, 0, 1)): every base pixel is RGBA16 (0, 0, 0, 0x3C00); `base` is not read.
  kNdOvBaseClear = 1u << 5,
  // Amendment C1: bracket test. Bits 8..11 = k (0 = off). Each light that is evaluated is
  // also evaluated with its world position P moved k fp32 ULP up and down (all three
  // components); a pixel whose real value lies inside [min, max] of the bracketed
  // primary-model sums (+-1 fp16 ULP) is "consistent". The gates count the pixels
  // outside the bracket (transliteration mismatches). 3x the evaluation cost.
  kNdOvBracketShift = 8,
  kNdOvBracketMask = 0xFu << 8,
  // R1 fix D18: shadow-edge test of the ps0 / ps1 PCF (stage 15). Bits 12..15 = e (0 = off):
  // a pixel is a shadow edge when a tap moved by 2^-e shadow-map texels along x or y, or a
  // tap value within 16 fp32 ULP of the compare reference, could flip that tap's compare.
  kNdOvShadowMarginShift = 12,
  kNdOvShadowMarginMask = 0xFu << 12,
};
constexpr uint32_t NdOvBracketFlags(uint32_t k) { return (k & 0xFu) << kNdOvBracketShift; }
constexpr uint32_t NdOvShadowMarginFlags(uint32_t e) { return (e & 0xFu) << kNdOvShadowMarginShift; }
// R1 fix D2: the RGBA16 bits of the scope clear value (kNdOvBaseClear), x = R | G << 16,
// y = B | A << 16 (the pixel layout of base / real).
constexpr uint32_t kNdOvClearPixel[2] = {0x00000000u, 0x3C000000u};

// ---------------------------------------------------------------------------------------
// One light of the dispatch: std430, 224 bytes, array stride 224 (amendment E-b grew it
// from 160 for lod[16]; the alpha-test function lives in `stencil` bits 24..26, A5).
struct alignas(16) NdGpuLight {         // offset
  uint32_t vs_bank[2];                  //   0  BDA of the draw's VS bank (host-order vec4 per
                                        //      register, cN at +16 N)
  uint32_t ps_bank[2];                  //   8  BDA of the PS bank
  uint32_t shared[2];                   //  16  BDA of the NativeSharedConstants the draw bound
  uint32_t family;                      //  24  NdFamily
  uint32_t flags;                       //  28  kNdGpu* below
  uint32_t vs_base;                     //  32  208 / 215 (locals); 0 for ps0
  uint32_t order;                       //  36  == index in this dispatch's light array == stats light[]
  uint32_t blend;                       //  40  2 bits per channel, R bits 0-1, G 2-3, B 4-5, A 6-7:
                                        //      0 keep, 1 replace, 2 add (ONE, ONE, ADD)
  uint32_t stencil;                     //  44  bit 0 stencil test enabled, bits 1-3 Xenos func
                                        //      (0 never 1 less 2 equal 3 lequal 4 greater 5 notequal
                                        //      6 gequal 7 always; pass = (ref & mask) OP (stored & mask)),
                                        //      bits 8-15 ref, bits 16-23 compare mask,
                                        //      bits 24-26 alpha-test function (same encoding; used with
                                        //      kNdGpuAlphaTest; the reference is shared +580)
  uint32_t tex[4];                      //  48  image-table index of guest stage s in byte (s & 3) of
                                        //      tex[s >> 2]; kNdTexNone none
  float ray0[4];                        //  64  v0 / v0.w at guest NDC (0, 0): (c15 - C) inv_ws - D(0, 0),
                                        //      [3] = 1 (locals: v0; ps0: v1); NdRayMapFromWvp
  float ray_x[4];                       //  80  d ray / d ndc.x ([3] = 0)
  float ray_y[4];                       //  96  d ray / d ndc.y ([3] = 0)
  float ndc_map[4];                     // 112  guest ndc.xy = (vec2(gid) + 0.5) * ndc_map.xy + ndc_map.zw
                                        //      (gid = HDR image pixel; viewport, half-pixel offset and
                                        //      y flip baked in on the host, NdRayMapFromWvp)
  float uv_map[4];                      // 128  globals: v0.xy = (vec2(gid) + 0.5) * uv_map.xy + uv_map.zw
                                        //      (vs0, nd_raymap.h NdSunMapsVs0; D4)
  float aux[4];                         // 144  supported local: (centre.xyz, 1 / invSqrR) for debug;
                                        //      kNdGpuExclude: exclusion rect in image px (x0, y0, x1, y1),
                                        //      inclusive-exclusive; all pixels if x0 > x1;
                                        //      global: (stencil write mask, pass op, fail op, 1) as
                                        //      small integers (NdGpuSunStencilWrite; aux.w 0 = none)
  float lod[16];                        // 160  host-computed implicit LOD per guest stage (amendment C4;
                                        //      0 for eye-size G-buffer stages at fragScale 1); the shader
                                        //      samples textureLod(uv, lod[s] + bias[s])
};                                      // 224

enum : uint32_t {
  kNdGpuSun = 1u << 0,
  kNdGpuLocal = 1u << 1,
  kNdGpuExclude = 1u << 2,              // unsupported: never evaluated; pixels in aux rect excluded
  kNdGpuAlphaTest = 1u << 3,            // emulate the alpha test (function: stencil bits 24-26)
  kNdGpuRayFromLocal = 1u << 4,         // sun ray map borrowed from a local light of the block (7.3)
  kNdGpuNeedAlpha = 1u << 5,            // informational: the alpha channel's blend mode is not keep
};

constexpr uint32_t NdGpuBlendMode(uint32_t blend, uint32_t channel) { return (blend >> (2u * channel)) & 3u; }
constexpr uint32_t NdGpuPackBlend(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
  return (r & 3u) | ((g & 3u) << 2) | ((b & 3u) << 4) | ((a & 3u) << 6);
}
constexpr uint32_t NdGpuPackStencil(bool enable, uint32_t func, uint32_t ref, uint32_t mask,
                                    uint32_t alpha_func) {
  return (enable ? 1u : 0u) | ((func & 7u) << 1) | ((ref & 0xFFu) << 8) | ((mask & 0xFFu) << 16) |
         ((alpha_func & 7u) << 24);
}
inline void NdGpuSetTex(NdGpuLight& l, uint32_t stage, uint32_t index) {
  const uint32_t shift = (stage & 3u) * 8u;
  l.tex[stage >> 2] = (l.tex[stage >> 2] & ~(0xFFu << shift)) | ((index & 0xFFu) << shift);
}
inline uint32_t NdGpuTex(const NdGpuLight& l, uint32_t stage) {
  return (l.tex[stage >> 2] >> ((stage & 3u) * 8u)) & 0xFFu;
}
inline void NdGpuSplitAddress(uint64_t address, uint32_t out[2]) {
  out[0] = uint32_t(address);
  out[1] = uint32_t(address >> 32);
}

// Xenos compare function (stencil, alpha test): 0 never 1 less 2 equal 3 lequal 4 greater
// 5 notequal 6 gequal 7 always; a OP b.
inline bool NdCompare(uint32_t func, uint32_t a, uint32_t b) {
  switch (func & 7u) {
    case 0: return false;
    case 1: return a < b;
    case 2: return a == b;
    case 3: return a <= b;
    case 4: return a > b;
    case 5: return a != b;
    case 6: return a >= b;
    default: return true;
  }
}

// Xenos stencil op (GS ConvertStencilOperation): 0 keep, 1 zero, 2 replace, 3 incr clamp,
// 4 decr clamp, 5 invert, 6 incr wrap, 7 decr wrap; 8-bit result before the write mask.
inline uint32_t NdStencilOp(uint32_t op, uint32_t s, uint32_t ref) {
  switch (op & 7u) {
    case 0: return s & 0xFFu;
    case 1: return 0u;
    case 2: return ref & 0xFFu;
    case 3: return s >= 255u ? 255u : s + 1u;
    case 4: return s == 0u ? 0u : s - 1u;
    case 5: return (~s) & 0xFFu;
    case 6: return (s + 1u) & 0xFFu;
    default: return (s - 1u) & 0xFFu;
  }
}
// A global's stencil write for the next global of P0 (aux of a kNdGpuSun light, D2): only
// with the test enabled (a disabled test writes nothing) and a non-zero write mask.
inline void NdGpuSunStencilWrite(NdGpuLight& l, bool enable, uint32_t write_mask, uint32_t pass_op,
                                 uint32_t fail_op) {
  const bool writes = enable && (write_mask & 0xFFu) != 0 && ((pass_op & 7u) != 0 || (fail_op & 7u) != 0);
  l.aux[0] = writes ? float(write_mask & 0xFFu) : 0.0f;
  l.aux[1] = writes ? float(pass_op & 7u) : 0.0f;
  l.aux[2] = writes ? float(fail_op & 7u) : 0.0f;
  l.aux[3] = writes ? 1.0f : 0.0f;
}

// ---------------------------------------------------------------------------------------
// Statistics: std430, all 4-byte scalars, 15104 bytes. Blocks [variant * 2 + part] per
// sample: part 0 = P0 (globals), 1 = P1 (chain or step); variant 1 = the precise build.
// C allocates them 16-byte aligned (15104 = 16 * 944). The first 13392 bytes are layout
// unchanged; the bracket / gloss / subnormal counters (amendments C1, C3) follow, then
// the R1-fix counters (D6 / D8) and the D1 canary.
struct NdOvStats {                      // offset
  uint32_t px;                          //     0  pixels compared (inside rect, not excluded)
  uint32_t px_excluded;                 //     4  inside an excluded light's rect
  uint32_t px_stencil_pass;             //     8  P0: pixels where a global's stencil test passed
  uint32_t px_touched;                  //    12  pixels where >= 1 light changed the primary-model RGB
  uint32_t exact[6];                    //    16  per model: R,G,B (and A unless informational) equal
  uint32_t exact_rgb[6];                //    40
  uint32_t max_ulp_rgb[6];              //    64
  uint32_t max_ulp_a[6];                //    88
  uint32_t hist_rgb[6 * 12];            //   112  [m*12 + bin(max ULP over R,G,B)]
  uint32_t hist_a[6 * 12];              //   400
  int32_t signed_rgb[6];                //   688  sum over pixels and R,G,B of clamp(ord(native) - ord(real), -64, 64)
  uint32_t max_at[6];                   //   712  x | y << 16 (image px) of a pixel at max_ulp_rgb[m]
  uint32_t fam[16 * 4];                 //   736  primary model, per family: [f*4 + 0] touched (pixel, light)
                                        //        pairs, 1 mismatch px (every family that changed the px, D6;
                                        //        ULP > 0), 2 gt2 px, 3 max ULP
  int32_t fam_signed[16];               //   992  signed sum over the px each family changed (D6)
  uint32_t light[256 * 4];              //  1056  per light (order): touched px, mismatch, gt2, max ULP
  float echo[256 * 8];                  //  5152  per light, by the invocation at (rect.x, rect.y):
                                        //        [0..3] VS c[base+1].xyz, VS c[base+4].x (local; ps0: 0)
                                        //        [4..7] shared +864.x, +880.x, +896.x, PS c209.z (local)
                                        //        / c208.z (ps0)
  uint32_t cls[8];                      // 13344  mode 1: 0 equal, 1 mismatch both changed, 2 mismatch
                                        //        native-only change, 3 mismatch real-only change
                                        //        ("changed" = RGB value != base); 4..7 reserved
  uint32_t selftest[4];                 // 13376  mode 3: ok, bad, first bad index, reserved
  // ---- amendments C1 / C3 (primary model) ----
  uint32_t bracket[8];                  // 13392  0 px bracketed (bracket on), 1 consistent (real in
                                        //        bracket), 2 outside (transliteration mismatch), 3 max
                                        //        ULP outside the bracket, 4 variant px (bracket width > 0;
                                        //        "shadow-edge" pixels), 5 variant and not exact,
                                        //        6 fp16-subnormal px (real or native RGB subnormal),
                                        //        7 reserved
  uint32_t fam_outside[16];             // 13424  outside-bracket px each family changed (D6)
  uint32_t gloss[8];                    // 13488  last toucher's specular exponent bucket b (<8, <64, <256,
                                        //        >=256): [b*2] px, [b*2+1] outside px (outside = ULP > 0
                                        //        when the bracket is off)
  uint32_t light_outside[256];          // 13520  per light (order): outside-bracket px (last toucher)
  // ---- R1 fixes D6 / D8 / D1 (appended; earlier offsets unchanged) ----
  // D6: since these, fam[f*4 + 1..3], fam_signed[f] and fam_outside[f] credit a pixel's
  // error to EVERY family that changed the pixel's primary-model RGB (not the last
  // toucher); fam[f*4 + 0] stays the (pixel, light) pair count. fam_sole*: pixels changed
  // by lights of one family only (unambiguous attribution). light[] stays last toucher.
  uint32_t fam_px[16];                  // 14544  px changed by >= 1 light of family f (primary)
  uint32_t fam_sole[16 * 4];            // 14608  px changed only by family f: [f*4 + 0] px,
                                        //        1 mismatch, 2 gt2, 3 max ULP
  int32_t fam_sole_signed[16];          // 14864  signed sum over those px
  uint32_t fam_sole_outside[16];        // 14928  outside-bracket px among those px
  // D8: "active" px = a light's blend applied to R, G or B (model independent: blend
  // mode not keep, and not ADD of 0) or the real RGB differs from the base RGB.
  uint32_t px_active;                   // 14992
  uint32_t exact_active[6];             // 14996  exact[] restricted to active px
  uint32_t exact_rgb_active[6];         // 15020  exact_rgb[] restricted to active px
  // D1: canary[0] = kNdOvCanaryHost written by the host, zeroed by the GPU fill before the
  // dispatch; canary[1] = the sample tag, filled by the GPU after the dispatch. The shader
  // never writes canary / reserved words.
  uint32_t canary[4];                   // 15044
  // ---- R1 fix D18 (appended): primary model, P0 globals with the stage-15 PCF (ps0 / ps1).
  // A pixel is "shadow" when the main evaluation (not a bracket one) of a global that was
  // applied ran the PCF; "edge" when one of those PCFs is a shadow edge (kNdOvShadowMargin*;
  // never with the margin off). 0 shadow px, 1 edge px, 2 edge px with ULP > 0, 3 edge px with
  // ULP > 2, 4 non-edge px (every compared px that is not an edge) with ULP > 2, 5 max ULP of
  // the non-edge px, 6 non-edge px outside the bracket, 7 edge px outside the bracket
  // (outside = ULP > 0 when the bracket is off).
  uint32_t shadow[8];                   // 15060
  uint32_t reserved2[3];                // 15092
};                                      // 15104
constexpr uint32_t kNdOvCanaryHost = 0xA5A5A5A5u;

// ---------------------------------------------------------------------------------------
// NativeSharedConstants offsets the shaders read (GS struct NativeSharedConstants and its
// static_asserts; native_color_output.h kNativeColorOutputOffset).
constexpr uint32_t kNdSharedTex2dIndices = 0x000;    // uint[26]: bindless view per stage
constexpr uint32_t kNdSharedSamplerIndices = 0x1A0;  // uint[26]
constexpr uint32_t kNdSharedHalfPixel = 0x228;       // float x = +1/logical_w, y = -1/logical_h
constexpr uint32_t kNdSharedAlphaRef = 0x244;        // alpha_threshold (+580)
constexpr uint32_t kNdSharedAlphaToMask = 0x2E0;     // alpha_to_mask (bit 8 = A2C active in the PS)
constexpr uint32_t kNdSharedFragScale = 0x2E8;       // fragment_coordinate_scale x, y (+744, +748)
constexpr uint32_t kNdSharedLodBias = 0x2F0;         // float[26] sampler_lod_bias (+752 + 4 s)
constexpr uint32_t kNdSharedColorOut = 0x360;        // RT0: scale[4] +864, min[4] +880, max[4] +896

// ---------------------------------------------------------------------------------------
// fp16 helpers (identical algorithms in nd_gpu_types.glsl). All conversions are done in
// software, never with packHalf2x16 / F16C (whose rounding is implementation-defined on
// the GPU). They follow F16C: RTE overflow -> +-inf, RTZ overflow -> +-65504, NaN -> quiet
// NaN keeping sign and the top payload bits, fp32 denormals are honoured (they all round
// to +-0 or the smallest fp16 subnormal).

inline uint32_t NdF32Bits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
inline float NdBitsF32(uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }

inline uint32_t ndF32ToF16Rte(float f) {
  const uint32_t x = NdF32Bits(f);
  const uint32_t sign = (x >> 16) & 0x8000u;
  const uint32_t a = x & 0x7FFFFFFFu;
  if (a >= 0x7F800000u) return a > 0x7F800000u ? (sign | 0x7E00u | ((a >> 13) & 0x3FFu)) : (sign | 0x7C00u);
  if (a >= 0x477FF000u) return sign | 0x7C00u;              // >= 65520: rounds to inf
  if (a < 0x38800000u) {                                    // below 2^-14: fp16 subnormal or zero
    const uint32_t e = a >> 23;
    if (e < 102u) return sign;
    const uint32_t m = (a & 0x7FFFFFu) | 0x800000u;
    const uint32_t shift = 126u - e;                        // 13..24
    uint32_t q = m >> shift;
    const uint32_t rem = m & ((1u << shift) - 1u), half = 1u << (shift - 1u);
    if (rem > half || (rem == half && (q & 1u))) ++q;
    return sign | q;
  }
  uint32_t h = (a - 0x38000000u) >> 13;
  const uint32_t rem = a & 0x1FFFu;
  if (rem > 0x1000u || (rem == 0x1000u && (h & 1u))) ++h;
  return sign | h;
}

inline uint32_t ndF32ToF16Rtz(float f) {
  const uint32_t x = NdF32Bits(f);
  const uint32_t sign = (x >> 16) & 0x8000u;
  const uint32_t a = x & 0x7FFFFFFFu;
  if (a >= 0x7F800000u) return a > 0x7F800000u ? (sign | 0x7E00u | ((a >> 13) & 0x3FFu)) : (sign | 0x7C00u);
  if (a >= 0x47800000u) return sign | 0x7BFFu;              // >= 65536: largest finite
  if (a < 0x38800000u) {
    const uint32_t e = a >> 23;
    if (e < 102u) return sign;
    const uint32_t m = (a & 0x7FFFFFu) | 0x800000u;
    return sign | (m >> (126u - e));
  }
  return sign | ((a - 0x38000000u) >> 13);
}

inline float ndF16ToF32(uint32_t h) {
  h &= 0xFFFFu;
  const uint32_t sign = (h & 0x8000u) << 16;
  const uint32_t e = (h >> 10) & 0x1Fu, m = h & 0x3FFu;
  if (e == 0x1Fu) return NdBitsF32(sign | 0x7F800000u | (m ? (0x400000u | (m << 13)) : 0u));
  if (e == 0) {
    if (m == 0) return NdBitsF32(sign);
    // subnormal: m * 2^-24, exact in fp32
    uint32_t mm = m;
    int32_t ee = 113;                                       // exponent field of 2^-14
    while (!(mm & 0x400u)) { mm <<= 1; --ee; }
    return NdBitsF32(sign | (uint32_t(ee) << 23) | ((mm & 0x3FFu) << 13));
  }
  return NdBitsF32(sign | ((e + 112u) << 23) | (m << 13));
}

inline bool ndIsNan16(uint32_t h) { return (h & 0x7C00u) == 0x7C00u && (h & 0x3FFu) != 0; }
inline bool ndIsInf16(uint32_t h) { return (h & 0x7FFFu) == 0x7C00u; }
inline bool ndIsSubnormal16(uint32_t h) { return (h & 0x7C00u) == 0 && (h & 0x3FFu) != 0; }
// Monotone ordinal: +-0 map to the same value.
inline uint32_t ndOrd16(uint32_t h) { h &= 0xFFFFu; return (h & 0x8000u) ? 0x8000u - (h & 0x7FFFu) : 0x8000u + h; }
// ULP distance; NaN class handled by ndUlpBin (NaN == NaN -> 0; NaN vs non-NaN -> 0xFFFFFFFF).
inline uint32_t ndUlp16(uint32_t a, uint32_t b) {
  const bool na = ndIsNan16(a), nb = ndIsNan16(b);
  if (na || nb) return (na && nb) ? 0u : 0xFFFFFFFFu;
  const uint32_t oa = ndOrd16(a), ob = ndOrd16(b);
  return oa > ob ? oa - ob : ob - oa;
}
// Class mismatch (NaN vs non-NaN, inf vs finite) -> bin 11.
inline bool ndClassMismatch16(uint32_t a, uint32_t b) {
  return ndIsNan16(a) != ndIsNan16(b) || ndIsInf16(a) != ndIsInf16(b);
}
// 0 -> 0; 1 -> 1; 2 -> 2; 3-4 -> 3; 5-8 -> 4; 9-16 -> 5; 17-32 -> 6; 33-64 -> 7;
// 65-256 -> 8; 257-1024 -> 9; > 1024 -> 10; class mismatch -> 11.
inline uint32_t ndUlpBin(uint32_t ulp) {
  if (ulp == 0xFFFFFFFFu) return 11;
  if (ulp <= 2u) return ulp;
  if (ulp <= 4u) return 3;
  if (ulp <= 8u) return 4;
  if (ulp <= 16u) return 5;
  if (ulp <= 32u) return 6;
  if (ulp <= 64u) return 7;
  if (ulp <= 256u) return 8;
  if (ulp <= 1024u) return 9;
  return 10;
}
inline uint32_t ndUlpBin16(uint32_t a, uint32_t b) {
  return ndClassMismatch16(a, b) ? 11u : ndUlpBin(ndUlp16(a, b));
}
// Signed ordinal difference clamped to +-64 (statistics); 0 for a class mismatch.
inline int32_t ndSignedUlp16(uint32_t native, uint32_t real) {
  if (ndClassMismatch16(native, real) || ndIsNan16(native)) return 0;
  const int32_t d = int32_t(ndOrd16(native)) - int32_t(ndOrd16(real));
  return d < -64 ? -64 : (d > 64 ? 64 : d);
}

// ---------------------------------------------------------------------------------------
// Blend rounding models (D2, amendment C3). A model m is (src_round, sum_round):
//   m:          0     1     2     3     4     5
//   src_round:  none  RTE   RTZ   none  RTE   RTZ
//   sum_round:  RTE   RTE   RTE   RTZ   RTZ   RTZ
// keep: S; replace: S = sum_round(src_round(o)); add (ONE, ONE, ADD): S = sum_round(S + s),
// where S + s is rounded ONCE from the exact sum: TwoSum gives s32 + e exactly and the
// error term e acts as a sticky bit when s32 is rounded to fp16. So "none" is a true
// single rounding of S + o, and no model double-rounds through fp32.
enum : uint32_t { kNdModeKeep = 0, kNdModeReplace = 1, kNdModeAdd = 2 };
constexpr bool NdModelSrcRte(uint32_t m) { return m == 1 || m == 4; }
constexpr bool NdModelSrcRtz(uint32_t m) { return m == 2 || m == 5; }
constexpr bool NdModelSumRte(uint32_t m) { return m < 3; }
inline const char* NdModelName(uint32_t m) {
  static const char* const kNames[6] = {"none/rte", "rte/rte", "rtz/rte", "none/rtz", "rte/rtz", "rtz/rtz"};
  return m < 6 ? kNames[m] : "?";
}

// Rounds the exact value s + e (s = fp32 sum, e = its TwoSum error, |e| <= ulp32(s)/2) to fp16.
inline uint32_t ndF32ToF16Sticky(float s, float e, bool rte) {
  if (e == 0.0f || !std::isfinite(s) || s == 0.0f) return rte ? ndF32ToF16Rte(s) : ndF32ToF16Rtz(s);
  const uint32_t t = ndF32ToF16Rtz(s);                      // magnitude truncated, sign of s
  const float as = std::fabs(s);
  const float at = std::fabs(ndF16ToF32(t));
  const float r = as - at;                                  // exact (Sterbenz-like), 0 <= r < ulp16
  const float eps = s < 0.0f ? -e : e;                      // error in the magnitude direction
  if (!rte) {
    if (r == 0.0f && eps < 0.0f) return t - 1u;            // just below a representable magnitude
    return t;
  }
  // (t = 0x7BFF for |s| >= 65504: r >= 32 above 65536, and t + 1 = inf, so the
  // general rule also gives RTE overflow -> inf above 65520.)
  const uint32_t e16 = (t >> 10) & 0x1Fu;
  const float half = std::ldexp(1.0f, (e16 == 0 ? 1 : int32_t(e16)) - 26);  // ulp16 / 2
  const float d = r - half;                                 // exact
  if (d > 0.0f || (d == 0.0f && eps > 0.0f)) return t + 1u;
  return t;                                                 // d < 0, or a tie broken downwards
}

struct NdTwoSum { float s, e; };
inline NdTwoSum ndTwoSum(float a, float b) {
  const volatile float s = a + b;
  const volatile float bb = s - a;
  const volatile float t1 = s - bb;
  const volatile float ea = a - t1;
  const volatile float eb = b - bb;
  return {s, ea + eb};
}

inline float ndSrcRound(uint32_t model, float o) {
  if (NdModelSrcRte(model)) return ndF16ToF32(ndF32ToF16Rte(o));
  if (NdModelSrcRtz(model)) return ndF16ToF32(ndF32ToF16Rtz(o));
  return o;
}

// One channel of one model: S (fp16 bits) blended with o (fp32 shader output).
inline uint32_t ndBlendChannel(uint32_t model, uint32_t mode, uint32_t S, float o) {
  if (mode == kNdModeKeep) return S & 0xFFFFu;
  const bool rte = NdModelSumRte(model);
  const float s = ndSrcRound(model, o);
  if (mode == kNdModeReplace) return rte ? ndF32ToF16Rte(s) : ndF32ToF16Rtz(s);
  const NdTwoSum ts = ndTwoSum(ndF16ToF32(S), s);
  return ndF32ToF16Sticky(ts.s, ts.e, rte);
}

// ---------------------------------------------------------------------------------------
// Layout checks (T11 repeats them at runtime; check_nd_layout.py against the SPIR-V).
static_assert(sizeof(NdOvPush) == 96, "NdOvPush");
static_assert(offsetof(NdOvPush, lights) == 0 && offsetof(NdOvPush, base) == 8 &&
              offsetof(NdOvPush, real) == 16 && offsetof(NdOvPush, stencil) == 24 &&
              offsetof(NdOvPush, stats) == 32 && offsetof(NdOvPush, native_out) == 40 &&
              offsetof(NdOvPush, aux_out) == 48 && offsetof(NdOvPush, first_light) == 56 &&
              offsetof(NdOvPush, light_count) == 60 && offsetof(NdOvPush, rect) == 64 &&
              offsetof(NdOvPush, mode) == 80 && offsetof(NdOvPush, flags) == 84 &&
              offsetof(NdOvPush, primary_model) == 88 && offsetof(NdOvPush, sample) == 92,
              "NdOvPush offsets");
static_assert(sizeof(NdGpuLight) == 224, "NdGpuLight");
static_assert(offsetof(NdGpuLight, ps_bank) == 8 && offsetof(NdGpuLight, shared) == 16 &&
              offsetof(NdGpuLight, family) == 24 && offsetof(NdGpuLight, flags) == 28 &&
              offsetof(NdGpuLight, vs_base) == 32 && offsetof(NdGpuLight, order) == 36 &&
              offsetof(NdGpuLight, blend) == 40 && offsetof(NdGpuLight, stencil) == 44 &&
              offsetof(NdGpuLight, tex) == 48 && offsetof(NdGpuLight, ray0) == 64 &&
              offsetof(NdGpuLight, ray_x) == 80 && offsetof(NdGpuLight, ray_y) == 96 &&
              offsetof(NdGpuLight, ndc_map) == 112 && offsetof(NdGpuLight, uv_map) == 128 &&
              offsetof(NdGpuLight, aux) == 144 && offsetof(NdGpuLight, lod) == 160,
              "NdGpuLight offsets");
static_assert(sizeof(NdOvStats) == 15104 && sizeof(NdOvStats) % 16 == 0, "NdOvStats");
static_assert(offsetof(NdOvStats, shadow) == 15060, "NdOvStats D18 offsets");
static_assert(offsetof(NdOvStats, fam_px) == 14544 && offsetof(NdOvStats, fam_sole) == 14608 &&
                  offsetof(NdOvStats, fam_sole_signed) == 14864 &&
                  offsetof(NdOvStats, fam_sole_outside) == 14928 &&
                  offsetof(NdOvStats, px_active) == 14992 && offsetof(NdOvStats, exact_active) == 14996 &&
                  offsetof(NdOvStats, exact_rgb_active) == 15020 && offsetof(NdOvStats, canary) == 15044,
              "NdOvStats R1-fix offsets");
static_assert(offsetof(NdOvStats, exact) == 16 && offsetof(NdOvStats, exact_rgb) == 40 &&
              offsetof(NdOvStats, max_ulp_rgb) == 64 && offsetof(NdOvStats, max_ulp_a) == 88 &&
              offsetof(NdOvStats, hist_rgb) == 112 && offsetof(NdOvStats, hist_a) == 400 &&
              offsetof(NdOvStats, signed_rgb) == 688 && offsetof(NdOvStats, max_at) == 712 &&
              offsetof(NdOvStats, fam) == 736 && offsetof(NdOvStats, fam_signed) == 992 &&
              offsetof(NdOvStats, light) == 1056 && offsetof(NdOvStats, echo) == 5152 &&
              offsetof(NdOvStats, cls) == 13344 && offsetof(NdOvStats, selftest) == 13376 &&
              offsetof(NdOvStats, bracket) == 13392 && offsetof(NdOvStats, fam_outside) == 13424 &&
              offsetof(NdOvStats, gloss) == 13488 && offsetof(NdOvStats, light_outside) == 13520,
              "NdOvStats offsets");

}  // namespace quest_nd
