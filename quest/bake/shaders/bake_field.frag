#version 460
// BAKE pilot (quest/bake/bake_field.h; static lamps baked, default OFF): the fragment stage of the field draw - the
// baked lamps' ps6 light from the host-built field (quest/tools/bake/bk_field.py) in place of their title pairs
// (removed from the frame by live B's role skip). Per pixel, with the ps6 module's own G-buffer decodes and gates
// (quest/deferred/shaders/nd_light.glsl):
//   1. uv / depth as the families (carrier stage 4); sky (depth 0) -> discard (the pipeline's sun stencil culls it too);
//   2. P = c15e + ray / (v0.w lin) (ndLocalPrefix; the analytic ray of the tile quads: the block's ray map);
//   3. outside every resident brick -> discard (no write: the pixel is untouched);
//   4. the field at P (BAKE city, quest/bake/bake_city.h: the streamed image of the resident tiles, two levels - fine h0
//      near the camera, coarse h1 farther -, each a page table -> pages -> bricks; per brick trilinear over 5^3 nodes:
//      two lobes C1 / C2 with their luminance-weighted directions d1 / d2, Camb; bake_city.h SampleCityLevel /
//      EvalCity are the host twins);
//   5. ps6's terms with the field: diffuse = (C1 sat(N. d1) + C2 sat(N. d2) + Camb) albedo, specular (flag 1, step 5) =
//      sum over the lobes of C_k exp2(512 g^2 log2 sat(d_k. R)) 2 t2.x with R the view reflection as ps6, both x stGate
//      (material low7 <= 7) x
//      sat(t2.z^2 + 0.5), x gain; then the colour output (ndColorOutput) - RGB only (the pipeline's colour mask).
// Interface: set 0 binding 0 sampler[], binding 1 texture2D[] (the title's bindless arrays, bound by the carrier's
// re-record; layout-compatible sets 0..1), set 2 binding 0 = the bake block (uvec4[16], bake_city.h PackCityBlock),
// binding 1 = the carrier's shared block (uvec4[80]), binding 2 = the city image (readonly storage uvec4[]: page tables,
// pages, bricks); push +160 the eye vector.
// No buffer_reference (the Adreno PSB phi link bug), no FragDepth / SampleMask, no storage writes.
// Build: bash quest/tools/bake/build_bake_shaders.sh -> quest_nd::kBakeFieldFsSpv.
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
// one octahedral direction in 16 bits: snorm8 x | y << 8 (bake_field.h Oct8Decode)
vec3 bkOct8(uint u) {
  float qx = max(float(int(u << 24u) >> 24) / 127.0, -1.0);
  float qy = max(float(int(u << 16u) >> 24) / 127.0, -1.0);
  float z = 1.0 - abs(qx) - abs(qy);
  float t = max(-z, 0.0);
  vec3 d = vec3(qx - (qx >= 0.0 ? t : -t), qy - (qy >= 0.0 ? t : -t), z);
  return normalize(d);
}
// One level of the city image at P (bake_city.h SampleCityLevel): the page table (8^3 bricks per page) -> the page's
// brick index -> the brick's 5^3 nodes, trilinear; accumulates C1 / C2 / Camb and the luminance-weighted directions.
// false = outside the level's table / an empty page / an empty brick (nothing added).
bool bkLevel(vec3 P, uint l, inout vec3 c1, inout vec3 c2, inout vec3 camb, inout vec3 v1, inout vec3 v2) {
  if ((bk.q[12].w & (1u << l)) == 0u) return false;
  vec4 o = uintBitsToFloat(bk.q[8u + 2u * l]);
  uvec4 pd = bk.q[9u + 2u * l];
  vec3 f = (P - o.xyz) * o.w;
  vec3 bf = floor(f * 0.25);
  vec3 pg = floor(bf * 0.125);
  if (any(lessThan(pg, vec3(0.0))) || any(greaterThanEqual(pg, vec3(pd.xyz)))) return false;
  uvec3 p = uvec3(pg);
  uint ti = pd.w + (p.z * pd.y + p.y) * pd.x + p.x;
  uint pi = bkf.w[ti >> 2u][ti & 3u];
  if (pi >= bk.q[13].y) return false;  // (0xFFFFFFFF empty, or out of range)
  uvec3 lb = uvec3(bf - 8.0 * pg);
  uint wi = bk.q[12].x + pi * 512u + (lb.z * 8u + lb.y) * 8u + lb.x;
  uint br = bkf.w[wi >> 2u][wi & 3u];
  if (br >= bk.q[13].z) return false;
  vec3 lf = f - 4.0 * bf;
  vec3 i0f = clamp(floor(lf), vec3(0.0), vec3(3.0));
  uvec3 i0 = uvec3(i0f);
  vec3 t = clamp(lf - i0f, vec3(0.0), vec3(1.0));
  uint nb = bk.q[12].y + br * 125u;
  const vec3 kLum = vec3(0.2126, 0.7152, 0.0722);
  for (uint k = 0u; k < 8u; ++k) {
    uint dx = k & 1u, dy = (k >> 1u) & 1u, dz = k >> 2u;
    float w = (dx != 0u ? t.x : 1.0 - t.x) * (dy != 0u ? t.y : 1.0 - t.y) * (dz != 0u ? t.z : 1.0 - t.z);
    uint n = ((i0.z + dz) * 5u + (i0.y + dy)) * 5u + (i0.x + dx);
    uvec4 q = bkf.w[nb + n];
    vec3 a = bkUn9e5(q.x);
    vec3 c = bkUn9e5(q.y);
    c1 += w * a;
    c2 += w * c;
    camb += w * bkUn9e5(q.z);
    v1 += (w * dot(a, kLum)) * bkOct8(q.w & 0xFFFFu);
    v2 += (w * dot(c, kLum)) * bkOct8(q.w >> 16u);
  }
  return true;
}
// The field at P: both levels summed (a lamp is resident at one level only; the two overlap only near a tile border
// between a fine and a coarse tile); false = no field there.
bool bkSample(vec3 P, out vec3 c1, out vec3 c2, out vec3 camb, out vec3 d1, out vec3 d2) {
  c1 = vec3(0.0);
  c2 = vec3(0.0);
  camb = vec3(0.0);
  d1 = vec3(0.0, 0.0, 1.0);
  d2 = vec3(0.0, 0.0, 1.0);
  vec3 v1 = vec3(0.0), v2 = vec3(0.0);
  bool h0 = bkLevel(P, 0u, c1, c2, camb, v1, v2);
  bool h1 = bkLevel(P, 1u, c1, c2, camb, v1, v2);
  if (!h0 && !h1) return false;
  float l1 = length(v1), l2 = length(v2);
  if (l1 > 0.0) d1 = v1 / l1;
  if (l2 > 0.0) d2 = v2 / l2;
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
  // 3. + 4. the field (outside every resident tile's bricks: discard)
  vec3 c1, c2, camb, d1, d2;
  if (!bkSample(P, c1, c2, camb, d1, d2)) discard;
  if (all(equal(c1 + c2 + camb, vec3(0.0)))) discard;
  // 5. ps6's G-buffer terms (nd_light.glsl ndPs6: N, the view vector, gloss, gates; the .zxy register order)
  vec4 t1 = ndTex(1u, R.uv);
  vec4 t2 = ndTex(2u, R.uv);
  float stGate = ndStencilGates(ndTex(5u, R.uv).z).y;
  if (stGate == 0.0) discard;
  vec3 N0 = ndDecodeRt1Ps6(t1);
  vec3 N = N0 * vec3(CL(inversesqrt(abs(sum3(N0 * N0)))));
  float NdL1 = sat(sum3(d1.zxy * N));
  float NdL2 = sat(sum3(d2.zxy * N));
  vec3 diff = (c1 * vec3(NdL1) + c2 * vec3(NdL2) + camb) * ndTex(0u, R.uv).xyz;
  vec3 spec = vec3(0.0);
  if ((bk.q[12].z & 1u) != 0u) {
    vec3 Vn = R.Vr * vec3(CL(inversesqrt(abs(ndVlen2(R.Vr)))));
    float VdN = sum3(Vn.zxy * N);
    vec3 Rf = (-N) * vec3(VdN + VdN) + Vn.zxy;
    float LR1 = sat(sum3(d1.zxy * Rf));
    float LR2 = sat(sum3(d2.zxy * Rf));
    float g2 = t2.y * t2.y;
    float ge = lmul(g2, 512.0);
    spec = (c1 * vec3(exp2(ge * CL(log2(LR1)))) + c2 * vec3(exp2(ge * CL(log2(LR2))))) * vec3(t2.x + t2.x);
  }
  float gain = uintBitsToFloat(bk.q[13].x);
  vec3 rgb = (spec + diff) * vec3(stGate * sat(t2.z * t2.z + 0.5) * gain);
  bkOut = ndColorOutput(vec4(rgb, 0.0));
}
