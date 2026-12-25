// GLSL mirror of quest/deferred/nd_gpu_types.h (the O-V validator's compute ABI and the
// fp16 / ULP / blend-model definitions). Every function here is the line-by-line twin of
// the C++ one of the same name; quest/deferred/tests/nd_tests.cpp tests the C++ side,
// the mode-3 selftest (nd_ov.comp) runs the GLSL side on the device.
//
// Requires: GL_EXT_buffer_reference, GL_EXT_buffer_reference_uvec2.
#ifndef ND_GPU_TYPES_GLSL
#define ND_GPU_TYPES_GLSL

#define ND_OV_IMAGE_COUNT 64u
#define ND_OV_MAX_LIGHTS 256u
#define ND_TEX_NONE 0xFFu

// NdOvPush::flags
#define kNdOvSunPart 1u
#define kNdOvAlphaInformational 2u
#define kNdOvFlipY 4u
#define kNdOvNoEarlyOut 8u
#define kNdOvWriteImages 16u
#define kNdOvBaseClear 32u          // R1 fix D2: base = the scope clear value (0, 0, 0, 1)
#define kNdOvBracketShift 8u
#define kNdOvShadowMarginShift 12u  // R1 fix D18: bits 12-15 = e, margin 2^-e texels (0 off)

// NdGpuLight::flags
#define kNdGpuSun 1u
#define kNdGpuLocal 2u
#define kNdGpuExclude 4u
#define kNdGpuAlphaTest 8u
#define kNdGpuRayFromLocal 16u
#define kNdGpuNeedAlpha 32u

// NdFamily
#define kNdFamPs0 0u
#define kNdFamPs4 1u
#define kNdFamPs5 2u
#define kNdFamPs6 3u
#define kNdFamPs9 4u
#define kNdFamPs14 5u
#define kNdFamPs1 6u
#define kNdFamPs2 7u
#define kNdFamPs3 8u
bool ndFamIsGlobal(uint f) { return f == kNdFamPs0 || f == kNdFamPs1 || f == kNdFamPs2 || f == kNdFamPs3; }

// Blend modes (NdGpuLight::blend, 2 bits per channel)
#define kNdModeKeep 0u
#define kNdModeReplace 1u
#define kNdModeAdd 2u

// NativeSharedConstants byte offsets
#define kNdSharedAlphaRef 0x244u
#define kNdSharedFragScale 0x2E8u
#define kNdSharedLodBias 0x2F0u
#define kNdSharedColorOut 0x360u

// NdOvStats word offsets (byte offset / 4)
#define ND_ST_PX 0u
#define ND_ST_PX_EXCLUDED 1u
#define ND_ST_PX_STENCIL_PASS 2u
#define ND_ST_PX_TOUCHED 3u
#define ND_ST_EXACT 4u
#define ND_ST_EXACT_RGB 10u
#define ND_ST_MAX_ULP_RGB 16u
#define ND_ST_MAX_ULP_A 22u
#define ND_ST_HIST_RGB 28u
#define ND_ST_HIST_A 100u
#define ND_ST_SIGNED_RGB 172u
#define ND_ST_MAX_AT 178u
#define ND_ST_FAM 184u
#define ND_ST_FAM_SIGNED 248u
#define ND_ST_LIGHT 264u
#define ND_ST_ECHO 1288u
#define ND_ST_CLS 3336u
#define ND_ST_SELFTEST 3344u
#define ND_ST_BRACKET 3348u
#define ND_ST_FAM_OUTSIDE 3356u
#define ND_ST_GLOSS 3372u
#define ND_ST_LIGHT_OUTSIDE 3380u
#define ND_ST_FAM_PX 3636u
#define ND_ST_FAM_SOLE 3652u
#define ND_ST_FAM_SOLE_SIGNED 3716u
#define ND_ST_FAM_SOLE_OUTSIDE 3732u
#define ND_ST_PX_ACTIVE 3748u
#define ND_ST_EXACT_ACTIVE 3749u
#define ND_ST_EXACT_RGB_ACTIVE 3755u
#define ND_ST_CANARY 3761u
#define ND_ST_SHADOW 3765u          // R1 fix D18: NdOvStats::shadow[8]
#define ND_ST_WORDS 3776u

struct NdGpuLight {      // std430, 224 bytes (nd_gpu_types.h)
  uvec2 vs_bank;         //   0
  uvec2 ps_bank;         //   8
  uvec2 shared_cb;       //  16  ("shared" is a GLSL keyword)
  uint family;           //  24
  uint flags;            //  28
  uint vs_base;          //  32
  uint order;            //  36
  uint blend;            //  40
  uint stencil;          //  44
  uvec4 tex;             //  48
  vec4 ray0;             //  64
  vec4 ray_x;            //  80
  vec4 ray_y;            //  96
  vec4 ndc_map;          // 112
  vec4 uv_map;           // 128
  vec4 aux;              // 144
  float lod[16];         // 160
};                       // 224

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer NdLightBuf { NdGpuLight l[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer NdVec4Buf { vec4 v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer NdUintBufRO { uint u[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) buffer NdUintBuf { uint u[]; };
layout(buffer_reference, std430, buffer_reference_align = 8) readonly buffer NdPixBufRO { uvec2 p[]; };
layout(buffer_reference, std430, buffer_reference_align = 8) buffer NdPixBuf { uvec2 p[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) buffer NdVec4BufRW { uvec4 v[]; };

bool ndAddrValid(uvec2 a) { return (a.x | a.y) != 0u; }

// ---------------------------------------------------------------------------------------
// fp16 software conversions (F16C semantics; see nd_gpu_types.h).
uint ndF32ToF16Rte(float f) {
  uint x = floatBitsToUint(f);
  uint sgn = (x >> 16) & 0x8000u;
  uint a = x & 0x7FFFFFFFu;
  if (a >= 0x7F800000u) return a > 0x7F800000u ? (sgn | 0x7E00u | ((a >> 13) & 0x3FFu)) : (sgn | 0x7C00u);
  if (a >= 0x477FF000u) return sgn | 0x7C00u;
  if (a < 0x38800000u) {
    uint e = a >> 23;
    if (e < 102u) return sgn;
    uint m = (a & 0x7FFFFFu) | 0x800000u;
    uint shift = 126u - e;
    uint q = m >> shift;
    uint rem = m & ((1u << shift) - 1u);
    uint hlf = 1u << (shift - 1u);
    if (rem > hlf || (rem == hlf && (q & 1u) != 0u)) ++q;
    return sgn | q;
  }
  uint h = (a - 0x38000000u) >> 13;
  uint rem = a & 0x1FFFu;
  if (rem > 0x1000u || (rem == 0x1000u && (h & 1u) != 0u)) ++h;
  return sgn | h;
}

uint ndF32ToF16Rtz(float f) {
  uint x = floatBitsToUint(f);
  uint sgn = (x >> 16) & 0x8000u;
  uint a = x & 0x7FFFFFFFu;
  if (a >= 0x7F800000u) return a > 0x7F800000u ? (sgn | 0x7E00u | ((a >> 13) & 0x3FFu)) : (sgn | 0x7C00u);
  if (a >= 0x47800000u) return sgn | 0x7BFFu;
  if (a < 0x38800000u) {
    uint e = a >> 23;
    if (e < 102u) return sgn;
    uint m = (a & 0x7FFFFFu) | 0x800000u;
    return sgn | (m >> (126u - e));
  }
  return sgn | ((a - 0x38000000u) >> 13);
}

float ndF16ToF32(uint h) {
  h &= 0xFFFFu;
  uint sgn = (h & 0x8000u) << 16;
  uint e = (h >> 10) & 0x1Fu;
  uint m = h & 0x3FFu;
  if (e == 0x1Fu) return uintBitsToFloat(sgn | 0x7F800000u | (m != 0u ? (0x400000u | (m << 13)) : 0u));
  if (e == 0u) {
    if (m == 0u) return uintBitsToFloat(sgn);
    uint mm = m;
    uint ee = 113u;
    while ((mm & 0x400u) == 0u) { mm <<= 1; --ee; }
    return uintBitsToFloat(sgn | (ee << 23) | ((mm & 0x3FFu) << 13));
  }
  return uintBitsToFloat(sgn | ((e + 112u) << 23) | (m << 13));
}

bool ndIsNan16(uint h) { return (h & 0x7C00u) == 0x7C00u && (h & 0x3FFu) != 0u; }
bool ndIsInf16(uint h) { return (h & 0x7FFFu) == 0x7C00u; }
bool ndIsSubnormal16(uint h) { return (h & 0x7C00u) == 0u && (h & 0x3FFu) != 0u; }
uint ndOrd16(uint h) { h &= 0xFFFFu; return (h & 0x8000u) != 0u ? 0x8000u - (h & 0x7FFFu) : 0x8000u + h; }
uint ndUlp16(uint a, uint b) {
  bool na = ndIsNan16(a), nb = ndIsNan16(b);
  if (na || nb) return (na && nb) ? 0u : 0xFFFFFFFFu;
  uint oa = ndOrd16(a), ob = ndOrd16(b);
  return oa > ob ? oa - ob : ob - oa;
}
bool ndClassMismatch16(uint a, uint b) {
  return ndIsNan16(a) != ndIsNan16(b) || ndIsInf16(a) != ndIsInf16(b);
}
uint ndUlpBin(uint ulp) {
  if (ulp == 0xFFFFFFFFu) return 11u;
  if (ulp <= 2u) return ulp;
  if (ulp <= 4u) return 3u;
  if (ulp <= 8u) return 4u;
  if (ulp <= 16u) return 5u;
  if (ulp <= 32u) return 6u;
  if (ulp <= 64u) return 7u;
  if (ulp <= 256u) return 8u;
  if (ulp <= 1024u) return 9u;
  return 10u;
}
uint ndUlpBin16(uint a, uint b) { return ndClassMismatch16(a, b) ? 11u : ndUlpBin(ndUlp16(a, b)); }
int ndSignedUlp16(uint nat, uint real_) {
  if (ndClassMismatch16(nat, real_) || ndIsNan16(nat)) return 0;
  int d = int(ndOrd16(nat)) - int(ndOrd16(real_));
  return clamp(d, -64, 64);
}

// ---------------------------------------------------------------------------------------
// Blend rounding models (D2 + amendment C3; nd_gpu_types.h).
bool ndModelSrcRte(uint m) { return m == 1u || m == 4u; }
bool ndModelSrcRtz(uint m) { return m == 2u || m == 5u; }
bool ndModelSumRte(uint m) { return m < 3u; }

bool ndIsFinite32(float f) { return (floatBitsToUint(f) & 0x7F800000u) != 0x7F800000u; }

uint ndF32ToF16Sticky(float s, float e, bool rte) {
  if (e == 0.0 || !ndIsFinite32(s) || s == 0.0) return rte ? ndF32ToF16Rte(s) : ndF32ToF16Rtz(s);
  uint t = ndF32ToF16Rtz(s);
  precise float as_ = abs(s);
  precise float at = abs(ndF16ToF32(t));
  precise float r = as_ - at;
  float eps = s < 0.0 ? -e : e;
  if (!rte) {
    if (r == 0.0 && eps < 0.0) return t - 1u;
    return t;
  }
  uint e16 = (t >> 10) & 0x1Fu;
  // half = ulp16 / 2 = 2^((e16 == 0 ? 1 : e16) - 26), built from bits (exact).
  int ex = (e16 == 0u ? 1 : int(e16)) - 26;
  float hlf = uintBitsToFloat(uint(ex + 127) << 23);
  precise float d = r - hlf;
  if (d > 0.0 || (d == 0.0 && eps > 0.0)) return t + 1u;
  return t;
}

// TwoSum: s + e == a + b exactly (precise: no reassociation or contraction).
void ndTwoSum(float a, float b, out float s_out, out float e_out) {
  precise float s = a + b;
  precise float bb = s - a;
  precise float t1 = s - bb;
  precise float ea = a - t1;
  precise float eb = b - bb;
  precise float e = ea + eb;
  s_out = s;
  e_out = e;
}

float ndSrcRound(uint m, float o) {
  if (ndModelSrcRte(m)) return ndF16ToF32(ndF32ToF16Rte(o));
  if (ndModelSrcRtz(m)) return ndF16ToF32(ndF32ToF16Rtz(o));
  return o;
}

uint ndBlendChannel(uint m, uint mode, uint S, float o) {
  if (mode == kNdModeKeep) return S & 0xFFFFu;
  bool rte = ndModelSumRte(m);
  float s = ndSrcRound(m, o);
  if (mode == kNdModeReplace) return rte ? ndF32ToF16Rte(s) : ndF32ToF16Rtz(s);
  float ts, te;
  ndTwoSum(ndF16ToF32(S), s, ts, te);
  return ndF32ToF16Sticky(ts, te, rte);
}

uint ndBlendMode(uint blend, uint ch) { return (blend >> (2u * ch)) & 3u; }

// Xenos compare (stencil): a OP b.
bool ndCompareU(uint func, uint a, uint b) {
  func &= 7u;
  if (func == 0u) return false;
  if (func == 1u) return a < b;
  if (func == 2u) return a == b;
  if (func == 3u) return a <= b;
  if (func == 4u) return a > b;
  if (func == 5u) return a != b;
  if (func == 6u) return a >= b;
  return true;
}

// Xenos stencil op (GS ConvertStencilOperation): 0 keep, 1 zero, 2 replace, 3 incr clamp,
// 4 decr clamp, 5 invert, 6 incr wrap, 7 decr wrap; 8-bit result (before the write mask).
uint ndStencilOp(uint op, uint s, uint ref) {
  op &= 7u;
  if (op == 0u) return s;
  if (op == 1u) return 0u;
  if (op == 2u) return ref & 0xFFu;
  if (op == 3u) return min(s + 1u, 255u);
  if (op == 4u) return s == 0u ? 0u : s - 1u;
  if (op == 5u) return (~s) & 0xFFu;
  if (op == 6u) return (s + 1u) & 0xFFu;
  return (s - 1u) & 0xFFu;
}

uvec4 ndUnpackRgba16(uvec2 p) { return uvec4(p.x & 0xFFFFu, p.x >> 16, p.y & 0xFFFFu, p.y >> 16); }
uvec2 ndPackRgba16(uvec4 h) { return uvec2((h.x & 0xFFFFu) | (h.y << 16), (h.z & 0xFFFFu) | (h.w << 16)); }

#endif  // ND_GPU_TYPES_GLSL
