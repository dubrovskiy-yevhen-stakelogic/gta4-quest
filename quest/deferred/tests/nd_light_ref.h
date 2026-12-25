// Scalar C++ reference of everything shaders/nd_light.glsl computes that can be tested
// standalone: the legacy multiply guard, clamps, the per-family RT1 (normal) decodes, the
// stencil gates, depth20e4 and the guest light-record decode. Each function mirrors the
// GLSL function of the same name line by line (same operations, same order; fp32, no
// contraction). The fp16 / ULP / blend-model helpers live in ../nd_gpu_types.h (shared with
// the validator host side).
//
// Pure header (<cstdint>, <cstring>, <cmath>); usable from host tests and from
// nd_selftest.h (which the validator includes inside namespace rex::graphics::gta4_native).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

#include "../nd_gpu_types.h"

namespace quest_nd {

struct NdRef3 { float x, y, z; };
struct NdRef4 { float x, y, z, w; };

// Xenos legacy multiply: a with exponent field 0 (zero / denormal) -> +0, else a * K.
inline float NdRefLmul(float a, float K) {
  return (NdF32Bits(a) & 0x7F800000u) == 0u ? 0.0f : a * K;
}
inline float NdRefCL(float x) {  // clamp(x, -FLT_MAX, FLT_MAX) (NaN: implementation-defined on GPU)
  const float m = 3.4028234663852885981170418348452e+38f;
  return x < -m ? -m : (x > m ? m : x);
}
inline float NdRefSat(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float NdRefFract(float x) {
  const volatile float f = std::floor(x);
  return x - f;
}
inline float NdRefNMax(float a, float b) { return std::fmax(a, b); }  // NaN-ignoring max

// ---- RT1 decodes (before normalize, after the -128). t = sampled RGBA (unorm -> float).

// ps5 / ps6 (nd_light.glsl ndDecodeRt1Ps6).
inline NdRef3 NdRefDecodeRt1Ps6(NdRef4 t) {
  const float wk[3] = {NdRefLmul(t.w, 0.99609375f), NdRefLmul(t.w, 7.96875f), NdRefLmul(t.w, 63.75f)};
  const float fr[3] = {NdRefFract(wk[0]), NdRefFract(wk[1]), NdRefFract(wk[2])};
  const float fr2[3] = {fr[2] + fr[2], fr[0] + fr[0], fr[1] + fr[1]};  // fr.zxy + fr.zxy
  const volatile float t1z256 = t.z * 256.0f;
  const float nx = t1z256 + fr2[0];
  const volatile float lowy = NdRefLmul(fr[1], -0.25f);
  const volatile float lowz = NdRefLmul(fr[2], -0.25f);
  const float low[2] = {lowy + fr2[1], lowz + fr2[2]};
  const volatile float hy = NdRefLmul(t.x, 256.0f);
  const volatile float hz = NdRefLmul(t.y, 256.0f);
  const float ny = hy + low[0], nz = hz + low[1];
  return {nx + -128.0f, ny + -128.0f, nz + -128.0f};
}

// ps4 (ndDecodeRt1Ps4).
inline NdRef3 NdRefDecodeRt1Ps4(NdRef4 t) {
  const float hi[3] = {NdRefLmul(t.z, 256.0f), NdRefLmul(t.x, 256.0f), NdRefLmul(t.y, 256.0f)};
  const float wk[3] = {NdRefLmul(t.w, 0.99609375f), NdRefLmul(t.w, 7.96875f), NdRefLmul(t.w, 63.75f)};
  const float fr[3] = {NdRefFract(wk[0]), NdRefFract(wk[1]), NdRefFract(wk[2])};
  const volatile float frz2 = fr[2] * 2.0f;
  const float nx = frz2 + hi[0];
  const volatile float q0 = NdRefLmul(fr[1], 0.25f), q1 = NdRefLmul(fr[2], 0.25f);
  const volatile float p0a = NdRefLmul(fr[0], 2.0f), p1a = NdRefLmul(fr[1], 2.0f);
  const float p0 = p0a + -q0, p1 = p1a + -q1;
  const float ny = p0 + hi[1], nz = p1 + hi[2];
  return {nx + -128.0f, ny + -128.0f, nz + -128.0f};
}

// ps0 (ndDecodeRt1Ps0): (x, y, z) = (_630.w, _630.y, _630.z).
inline NdRef3 NdRefDecodeRt1Ps0(NdRef4 t) {
  const float wk[3] = {NdRefLmul(t.w, 63.75f), NdRefLmul(t.w, 0.99609375f), NdRefLmul(t.w, 7.96875f)};
  const float fr[3] = {NdRefFract(wk[0]), NdRefFract(wk[1]), NdRefFract(wk[2])};  // fr63, fr256, fr32
  const volatile float hx = 256.0f * NdRefNMax(t.x, t.x);
  const volatile float hy = 256.0f * t.y;
  const volatile float hz = 256.0f * t.z;
  const volatile float f63x2 = fr[0] * 2.0f;
  const float nx = f63x2 + hz;
  const volatile float la = NdRefLmul(fr[2], -0.25f), lb = NdRefLmul(fr[0], -0.25f);
  const float a0 = la + hx, a1 = lb + hy;
  const volatile float ma = NdRefLmul(fr[1], 2.0f), mb = NdRefLmul(fr[2], 2.0f);
  const float b0 = ma + a0, b1 = mb + a1;
  return {nx + -128.0f, b0 + -128.0f, b1 + -128.0f};
}

// ps9 (ndDecodeRt1Ps9): 8-bit, xyz.
inline NdRef3 NdRefDecodeRt1Ps9(NdRef4 t) {
  return {NdRefLmul(t.x, 2.0f) + -1.0f, NdRefLmul(t.y, 2.0f) + -1.0f, NdRefLmul(t.z, 2.0f) + -1.0f};
}

// ps14 (ndDecodeRt1Ps14): 8-bit, zxy order.
inline NdRef3 NdRefDecodeRt1Ps14(NdRef4 t) {
  return {NdRefLmul(t.z, 2.0f) + -1.0f, NdRefLmul(t.x, 2.0f) + -1.0f, NdRefLmul(t.y, 2.0f) + -1.0f};
}

// ---- Stencil gates (ndStencilGates): x gate (st >= 128), y ps6 pass (7.9 > low7),
// z ps5 / ps9 pass (low7 >= 7.9), w ps0 tree (0.1 > |st - 3|). 1.0f / 0.0f.
inline NdRef4 NdRefStencilGates(float tst) {
  const volatile float st = 255.0f * tst;
  const float gate = st >= 128.0f ? 1.0f : 0.0f;
  const volatile float g = NdRefLmul(gate, -128.0f);
  const float low7 = g + st;
  const float st3 = st + -3.0f;
  return {gate, 7.900000095367431640625f > low7 ? 1.0f : 0.0f, low7 >= 7.900000095367431640625f ? 1.0f : 0.0f,
          0.100000001490116119384765625f > std::fabs(st3) ? 1.0f : 0.0f};
}

// ---- Light-function helpers (D17; nd_light.glsl, mode-3 selftest kinds 15-17) ----

// ndVlen2: |Vr|^2 as ((z^2 + x^2) + y^2) (Vr.zxy * Vr.zxy, then sum3).
inline float NdRefVlen2(float x, float y, float z) {
  const volatile float qz = z * z, qx = x * x, qy = y * y;
  const volatile float s = qz + qx;
  return s + qy;
}

// ndAlphaTestRef: Xenos compare a OP ref (0 never .. 7 always); NOTEQUAL passes on NaN.
inline bool NdRefAlphaTest(float a, uint32_t func, float ref) {
  switch (func & 7u) {
    case 1: return a < ref;
    case 2: return a == ref;
    case 3: return a <= ref;
    case 4: return a > ref;
    case 5: return (std::isnan(a) || std::isnan(ref)) ? true : (a != ref);
    case 6: return a >= ref;
    case 7: return true;
    default: return false;
  }
}

// ndColorOutputWith, one channel: s = c * scale; NaN -> 0; clamp to [mn, mx] when mn <= mx,
// else s as is (GLSL mix / lessThan / greaterThan / lessThanEqual semantics).
inline float NdRefColorOutput(float c, float scale, float mn, float mx) {
  const volatile float s = c * scale;
  const float n = std::isnan(s) ? 0.0f : s;
  const float lo = n < mn ? mn : n;
  const float hi = lo > mx ? mx : lo;
  return mn <= mx ? hi : s;
}

// ---- depth20e4 (glue/.../gta4_native/scene_depth_handoff_ps.glsl, packed_depth_alias_ps.glsl).
inline uint32_t NdRefDepth20e4(float depth) {
  if (!(depth > 0.0f)) return 0u;
  uint32_t bits = NdF32Bits(depth);
  if (bits >= 0x3FFFFFF8u) return 0xFFFFFFu;
  if (bits < 0x38800000u) {
    uint32_t shift = 113u - (bits >> 23u);
    if (shift > 24u) shift = 24u;
    bits = (0x800000u | (bits & 0x7FFFFFu)) >> shift;
  } else {
    bits += 0xC8000000u;
  }
  return (bits >> 3u) & 0xFFFFFFu;
}

// ---- Guest light record (128 bytes, big-endian; NdGuestLightRecord offsets).
struct NdGuestRecordRef {
  float direction[3], tangent[3], position[3], colour[3];  // +0, +16, +32, +48
  uint32_t type, flags, index, object;                     // +68, +72, +76, +80
  float radius, params[2];                                 // +84, +88, +92
  uint32_t texture, shadow_index;                          // +96, +100
  float extents[2];                                        // +112, +116
};
inline uint32_t NdRefLoadBe32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
inline float NdRefLoadBeF32(const uint8_t* p) { return NdBitsF32(NdRefLoadBe32(p)); }
inline NdGuestRecordRef NdRefDecodeGuestRecord(const uint8_t raw[128]) {
  NdGuestRecordRef r{};
  for (int i = 0; i < 3; ++i) {
    r.direction[i] = NdRefLoadBeF32(raw + 0 + 4 * i);
    r.tangent[i] = NdRefLoadBeF32(raw + 16 + 4 * i);
    r.position[i] = NdRefLoadBeF32(raw + 32 + 4 * i);
    r.colour[i] = NdRefLoadBeF32(raw + 48 + 4 * i);
  }
  r.type = NdRefLoadBe32(raw + 68);
  r.flags = NdRefLoadBe32(raw + 72);
  r.index = NdRefLoadBe32(raw + 76);
  r.object = NdRefLoadBe32(raw + 80);
  r.radius = NdRefLoadBeF32(raw + 84);
  r.params[0] = NdRefLoadBeF32(raw + 88);
  r.params[1] = NdRefLoadBeF32(raw + 92);
  r.texture = NdRefLoadBe32(raw + 96);
  r.shadow_index = NdRefLoadBe32(raw + 100);
  r.extents[0] = NdRefLoadBeF32(raw + 112);
  r.extents[1] = NdRefLoadBeF32(raw + 116);
  return r;
}
// Primary-list classes: 0 deferred (type 0/2 and flags & 0x8), 1 filler (flags &
// 0x10), 2 ambient (type 3), 3 other.
inline uint32_t NdRefGuestRecordClass(uint32_t type, uint32_t flags) {
  if ((type == 0u || type == 2u) && (flags & 0x8u)) return 0;
  if (flags & 0x10u) return 1;
  if (type == 3u) return 2;
  return 3;
}

}  // namespace quest_nd
