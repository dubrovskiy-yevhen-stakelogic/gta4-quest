#version 460
// LIVE FIELD (quest/bake/live_field.h; the lamps static, as in Vice City, the scene not dark): the fragment stage of
// the field draw when the field is the live one - the static lamps' ps6 light from the image the game builds itself
// from the lamps it emits, in place of their title pairs (removed from the frame by live B's role skip).
// bake_field.frag's twin: the same interface (set 0 the title's bindless arrays, set 2 binding 0 the block, 1 the
// carrier's shared block, 2 the image; push +160 the eye vector), the same G-buffer decodes and gates, the same
// pipeline. Per pixel:
//   1. + 2. uv / depth / P as bake_field.frag (sky -> discard);
//   3. the image at P: two dense camera-centred cascades of 96 x 96 x 32 nodes (cascade 0 first; a node = one uvec4:
//      C RGB9E5, the mean direction v snorm8 x 3, and the same two words of the node at x + 1 - a trilinear sample is
//      4 loads); the fine cascade inside its box, blended into the coarse one over its last 4 cells; outside the
//      coarse one -> discard (live_field.h LiveSample is the host twin);
//   4. diffuse = C (|v| sat(N. v^) + (1 - |v|) 0.25) albedo (one lamp: ps6's diffuse); specular (flag 1) =
//      C |v| exp2(512 g^2 log2 sat(v^. R)) 2 t2.x; both x stGate x sat(t2.z^2 + 0.5) x gain; RGB only.
// No buffer_reference, no FragDepth / SampleMask, no storage writes.
// Build: bash quest/tools/bake/build_bake_shaders.sh -> quest_nd::kLiveFieldFsSpv.
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_spirv_intrinsics : require
#extension GL_EXT_nonuniform_qualifier : require

layout(early_fragment_tests) in;

layout(set = 0, binding = 0) uniform sampler bkSamplers[];
layout(set = 0, binding = 1) uniform texture2D bkTextures[];
layout(set = 2, binding = 0, std140) uniform BkBlock { uvec4 q[16]; } bk;
layout(set = 2, binding = 1, std140) uniform BkShared { uvec4 u[80]; } bksh;
layout(set = 2, binding = 2, std430) readonly buffer BkField { uvec4 w[]; } bkf;
layout(push_constant, std430) uniform BkPush { layout(offset = 160) vec4 eye; } bkpc;

layout(location = 0) out vec4 bkOut;

#define kNdSharedTex2dIndices 0x000u
#define kNdSharedSamplerIndices 0x1A0u
#define kNdSharedAlphaRef 0x244u
#define kNdSharedFragScale 0x2E8u
#define kNdSharedLodBias 0x2F0u
#define kNdSharedColorOut 0x360u

uint ndSharedU(uint byte_offset) {
  uint w = byte_offset >> 2;
  return bksh.u[w >> 2][w & 3u];
}
vec4 g_tc[6];
uint g_have = 0u;
vec2 g_uv = vec2(0.0);
// the carrier's stage cs at the pixel's uv (explicit LOD 0: S0's admission, as the B module), fetched once
vec4 bkStage(uint cs) {
  if (cs >= 6u || cs == 3u) return vec4(0.0);
  if ((g_have & (1u << cs)) == 0u) {
    uint ti = ndSharedU(kNdSharedTex2dIndices + 4u * cs);
    uint si = ndSharedU(kNdSharedSamplerIndices + 4u * cs);
    g_tc[cs] = textureLod(sampler2D(bkTextures[ti], bkSamplers[si]), g_uv, 0.0);
    g_have |= 1u << cs;
  }
  return g_tc[cs];
}
vec4 ndPsC(uint r) {
  if (r == 12u) return uintBitsToFloat(bk.q[4]);
  if (r == 15u) return uintBitsToFloat(bk.q[5]);
  if (r == 208u) return uintBitsToFloat(bk.q[6]);
  if (r == 209u) return uintBitsToFloat(bk.q[7]);
  return vec4(0.0);
}
vec4 ndVsC(uint r) { return vec4(0.0); }
float ndLodBias(uint stage) { return uintBitsToFloat(ndSharedU(kNdSharedLodBias + 4u * stage)); }
vec4 ndTex(uint stage, vec2 uv) { return bkStage(stage); }  // (ps6: family stage == carrier stage)
vec4 ndTexLod(uint stage, vec2 uv, float lod) { return vec4(0.0); }
vec3 ndBr3(vec3 p) { return p; }

#include "../../deferred/shaders/nd_light.glsl"

vec3 bkUn9e5(uint u) {
  float s = exp2(float(int(u >> 27u)) - 24.0);
  return vec3(float(u & 511u), float((u >> 9u) & 511u), float((u >> 18u) & 511u)) * s;
}
// the mean direction of a node: snorm8 x | y << 8 | z << 16 (live_field.h LiveSnorm8)
vec3 lfDir(uint u) {
  return max(vec3(ivec3(int(u << 24u) >> 24, int(u << 16u) >> 24, int(u << 8u) >> 24)) * vec3(1.0 / 127.0), vec3(-1.0));
}
// one x pair of nodes (the uvec4 of the left node holds both)
void lfRow(uint i, float tx, float w, inout vec3 C, inout vec3 v) {
  uvec4 q = bkf.w[i];
  float w0 = w - w * tx, w1 = w * tx;
  C += w0 * bkUn9e5(q.x) + w1 * bkUn9e5(q.z);
  v += w0 * lfDir(q.y) + w1 * lfDir(q.w);
}
// One cascade at P (live_field.h LiveSampleCascade); false = outside its box. edge = the distance to the box in cells.
bool lfCascade(vec3 P, uint l, out vec3 C, out vec3 v, out float edge) {
  C = vec3(0.0);
  v = vec3(0.0);
  edge = 0.0;
  vec4 o = uintBitsToFloat(bk.q[8u + l]);
  vec3 f = (P - o.xyz) * o.w;
  const vec3 last = vec3(95.0, 95.0, 31.0);
  if (!(all(greaterThanEqual(f, vec3(0.0))) && all(lessThanEqual(f, last)))) return false;
  vec3 e3 = min(f, last - f);
  edge = min(e3.x, min(e3.y, e3.z));
  vec3 i0f = min(floor(f), last - vec3(1.0));
  vec3 t = f - i0f;
  uvec3 i0 = uvec3(i0f);
  uint n = l * 294912u + (i0.z * 96u + i0.y) * 96u + i0.x;
  lfRow(n, t.x, (1.0 - t.y) * (1.0 - t.z), C, v);
  lfRow(n + 96u, t.x, t.y * (1.0 - t.z), C, v);
  lfRow(n + 9216u, t.x, (1.0 - t.y) * t.z, C, v);
  lfRow(n + 9312u, t.x, t.y * t.z, C, v);
  return true;
}

void main() {
  vec4 r0 = uintBitsToFloat(bk.q[0]);
  vec4 rx = uintBitsToFloat(bk.q[1]);
  vec4 ry = uintBitsToFloat(bk.q[2]);
  vec4 m = uintBitsToFloat(bk.q[3]);
  precise float nx = gl_FragCoord.x * m.x + m.z;
  precise float ny = gl_FragCoord.y * m.y + m.w;
  precise vec3 ray = (r0.xyz + vec3(nx) * rx.xyz) + vec3(ny) * ry.xyz;
  NdFrag F;
  F.fcm = gl_FragCoord.xy - vec2(0.5);
  F.ff = 1.0;
  F.eye = bkpc.eye;
  // 1. uv and depth (ndLocalPrefix's uv; the depth first: the sky exits before any other fetch)
  vec2 pix = F.fcm * ndFragScale();
  vec2 uvb = abs(pix) + vec2(0.5099999904632568359375);
  g_uv = uvb * ndPsC(208u).zw;
  if (bkStage(4u).x == 0.0) discard;
  // 2. P
  NdLocalVaryings V;
  V.v0 = vec4(ray, r0.w);
  V.v1 = vec4(0.0);
  V.v2 = vec4(0.0);
  V.v3 = vec4(0.0);
  V.v4 = vec4(0.0);
  NdLocalPre R = ndLocalPrefix(F, V, 208u, 209u, 4u);
  vec3 P = R.P;
  // 3. the image (outside the coarse cascade: discard)
  vec3 C, v;
  float e0;
  bool in0 = lfCascade(P, 0u, C, v, e0);
  float k0 = in0 ? min(e0 * 0.25, 1.0) : 0.0;
  if (k0 < 1.0) {
    vec3 C1, v1;
    float e1;
    if (lfCascade(P, 1u, C1, v1, e1)) {
      C = C1 + (C - C1) * vec3(k0);
      v = v1 + (v - v1) * vec3(k0);
    } else {
      if (!in0) discard;
      C *= vec3(k0);
    }
  }
  if (all(equal(C, vec3(0.0)))) discard;
  // 4. ps6's G-buffer terms (nd_light.glsl ndPs6: N, the view vector, gloss, gates; the .zxy register order)
  vec4 t1 = ndTex(1u, R.uv);
  vec4 t2 = ndTex(2u, R.uv);
  float stGate = ndStencilGates(ndTex(5u, R.uv).z).y;
  if (stGate == 0.0) discard;
  vec3 N0 = ndDecodeRt1Ps6(t1);
  vec3 N = N0 * vec3(CL(inversesqrt(abs(sum3(N0 * N0)))));
  float len = min(length(v), 1.0);
  vec3 d = len > 1e-6 ? v * vec3(1.0 / max(length(v), 1e-6)) : vec3(0.0, 0.0, 1.0);
  float NdL = sat(sum3(d.zxy * N));
  vec3 diff = C * vec3(len * NdL + (1.0 - len) * 0.25) * ndTex(0u, R.uv).xyz;
  vec3 spec = vec3(0.0);
  if ((bk.q[12].z & 1u) != 0u) {
    vec3 Vn = R.Vr * vec3(CL(inversesqrt(abs(ndVlen2(R.Vr)))));
    float VdN = sum3(Vn.zxy * N);
    vec3 Rf = (-N) * vec3(VdN + VdN) + Vn.zxy;
    float LR = sat(sum3(d.zxy * Rf));
    float g2 = t2.y * t2.y;
    float ge = lmul(g2, 512.0);
    spec = C * vec3(len * exp2(ge * CL(log2(LR)))) * vec3(t2.x + t2.x);
  }
  float gain = uintBitsToFloat(bk.q[13].x);
  vec3 rgb = (spec + diff) * vec3(stGate * sat(t2.z * t2.z + 0.5) * gain);
  bkOut = ndColorOutput(vec4(rgb, 0.0));
}
