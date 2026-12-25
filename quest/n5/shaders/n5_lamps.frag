#version 460
// N5 L: the tiled lamp pass. One full-screen draw per lamp chunk (<= 128 lamps) inside the merged M1 HDR scope, carried
// by the frame's sun draw (its patched vs0, its primitive, its stage views, its eye push): the pipeline is the
// carrier's with NO depth test and no depth write (quest_n5::kN5LDepthTest: the depth == 0 exit below is the whole sky
// cull), the stencil off,
// ONE / ONE ADD, colour mask RGB (alpha policy (a)), cull none and this module (key.nd_light_variant =
// quest_n5::kN5LampVariant 0x68); the chunk's own scissor.
//
// The local families of quest/deferred/shaders/nd_light.glsl (ndPs4 / ndPs5 / ndPs6 / ndPs9; ps14 never) are evaluated
// per lamp with the includer functions bound to the TITLE module interface (the decoded ps0 final module):
//   set 0 binding 0 sampler[], binding 1 texture2D[] (bindless; indices from the shared block),
//   set 2 binding 1 = the N5 LIST (32 KiB; quest/n5/n5_list.h, it replaces the carrier's PS bank),
//   set 2 binding 2 = the carrier's shared block (title layout: texture / sampler indices per stage, LOD bias,
//                     fragment scale, the RT0 colour output),
//   push +160 = the eye vector k (c15e = c15 + c12 k; left 0), inputs location 0 / 1 = vs0's uv / (ray, w).
// * ndTex goes through the family -> carrier stage map (ps9: depth at its stage 2 -> carrier 4, 806 at 4 -> 5) and
//   returns the value fetched ONCE per pixel at the top (uniform control flow, the title's implicit LOD: the same
//   screen-linear uv, the same views and samplers - admission checks them), so the per-lamp loop needs no derivative;
// * ndPsC reads the list header (the head contribution's PS c12 / c15 / c208 / c209, equal across the segment by
//   admission); ndLodBias / ndFragScale / ndColorOutput read the carrier's shared block at the MAPPED stage (equal
//   fetch words by admission; the same RT0);
// * v0 = the carrier's vs0 ray (v1 of ps0: (ray, 1), the local v0 normalized to w = 1 - D-VARY; the interpolated ray,
//   not the analytic ndRayAt of the spec - O-N5 reports the right eye's p99 / max separately), v1..v4 from the list.
// Per pixel: the tile mask first (a pixel whose 64 px tile holds no lamp exits before any fetch -
// the tile is quad-uniform, 64 being a multiple of the 2 x 2 quad, so the implicit-LOD fetches after the branch keep
// their derivatives); then the G-buffer (stage 5 only when a lamp of the list reads it: header flag NeedS5); depth 0
// (sky) -> nothing (the pipeline has no depth test: this exit is the sky cull); the z-bin mask (w = bin_s / lin, the
// sign N5BinSign checked on the CPU); the loop runs over the SUBGROUP OR of the masks (the UBO index stays dynamically uniform on Adreno) in index
// order (= title order), tests the pixel's own bit, evaluates the family with the title's own early-out (early =
// true: RGB exactly 0 where attF == 0, as the title module returns there; alpha not needed - policy (a)), sums
// ndColorOutput of each lamp in fp32, writes once.
// ND_PRECISE empty (the final modules carry no NoContraction). No buffer_reference (the Adreno PSB phi link bug), no
// discard, no FragDepth / SampleMask, no storage writes; loops bounded (4 x 32; the CPU caps 32 per tile).
// Negative controls c4..c7 and c9 from the header's control word (O-N5 frames only, H''s draw).
//
// Build: bash quest/tools/n5/build_n5_shaders.sh -> quest/n5/shaders/n5_shaders_spv.h (entry point renamed to
// "shaderMain", the title modules' name GetOrCreatePipeline binds).
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_spirv_intrinsics : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_control_flow_attributes : require
#extension GL_KHR_shader_subgroup_basic : require
#extension GL_KHR_shader_subgroup_arithmetic : require

layout(early_fragment_tests) in;

layout(set = 0, binding = 0) uniform sampler n5Samplers[];
layout(set = 0, binding = 1) uniform texture2D n5Textures[];
// (quest/n5/n5_list.h: kN5ListBytes = 32768, header 8 vec4, lamps at 8 (4 vec4 each), tiles at 520, bins at 1160)
layout(set = 2, binding = 1, std140) uniform N5List { uvec4 d[2048]; } n5;
layout(set = 2, binding = 2, std140) uniform N5Shared { uvec4 u[80]; } n5sh;
layout(push_constant, std430) uniform N5Push { layout(offset = 160) vec4 eye; } n5pc;

layout(location = 0) in vec4 n5InUv;   // vs0 v0: uv (unused: the families compute uv from gl_FragCoord)
layout(location = 1) in vec4 n5InRay;  // vs0 v1: (ray, w = 1)
layout(location = 0) out vec4 n5Out;

#define kN5LampBase 8u
#define kN5TileBase 520u
#define kN5BinBase 1160u
#define kN5Bins 32u
#define kN5FlagNoBins 1u
#define kN5FlagNeedS5 2u
#define kN5CtlRightEye 4u
#define kN5CtlDepth 5u
#define kN5CtlRt1Swap 6u
#define kN5CtlShift 7u
#define kN5CtlS806Inv 9u
#define kN5SentinelMagic 0x544E4553u

// The shared block (quest/deferred/nd_gpu_types.h kNdShared*; not included: nd_gpu_types.glsl declares buffer
// references).
#define kNdSharedTex2dIndices 0x000u
#define kNdSharedSamplerIndices 0x1A0u
#define kNdSharedAlphaRef 0x244u
#define kNdSharedFragScale 0x2E8u
#define kNdSharedLodBias 0x2F0u
#define kNdSharedColorOut 0x360u

uint ndSharedU(uint byte_offset) {
  uint w = byte_offset >> 2;
  return n5sh.u[w >> 2][w & 3u];
}

// ---- the current lamp / pixel (the includer state) --------------------------------------------------------------------
uint g_fam = 0u;      // NdFamily: 1 ps4, 2 ps5, 3 ps6, 4 ps9
vec4 g_tc[6];         // carrier stages 0 1 2 4 5 fetched once at the pixel's uv (3: unused)

// family stage -> carrier stage (quest/n5/n5_plan.h N5StageMapOf): ps9 reads depth at 2 and 806 at 4
uint n5MapStage(uint s) {
  if (g_fam == 4u) {
    if (s == 2u) return 4u;
    if (s == 4u) return 5u;
  }
  return s;
}
vec4 n5Fetch(uint cs, vec2 uv) {
  uint ti = ndSharedU(kNdSharedTex2dIndices + 4u * cs);
  uint si = ndSharedU(kNdSharedSamplerIndices + 4u * cs);
  float bias = uintBitsToFloat(ndSharedU(kNdSharedLodBias + 4u * cs));
  return texture(sampler2D(n5Textures[ti], n5Samplers[si]), uv, bias);
}

vec4 ndPsC(uint r) {
  if (r == 12u) return uintBitsToFloat(n5.d[0]);
  if (r == 15u) return uintBitsToFloat(n5.d[1]);
  if (r == 208u) return uintBitsToFloat(n5.d[2]);
  if (r == 209u) return uintBitsToFloat(n5.d[3]);
  return vec4(0.0);  // (ps4 / ps5 / ps6 / ps9 read no other PS register)
}
vec4 ndVsC(uint r) { return vec4(0.0); }  // (the varyings come from the list: ndLocalVaryings is not called)
float ndLodBias(uint stage) { return uintBitsToFloat(ndSharedU(kNdSharedLodBias + 4u * n5MapStage(stage))); }
vec4 ndTex(uint stage, vec2 uv) {
  uint cs = n5MapStage(stage);
  return cs < 6u ? g_tc[cs] : vec4(0.0);
}
vec4 ndTexLod(uint stage, vec2 uv, float lod) { return vec4(0.0); }  // (ps14 / the globals only: never in L)
vec3 ndBr3(vec3 p) { return p; }

#include "../../deferred/shaders/nd_light.glsl"

void main() {
  uint ctl = n5.d[5].z;
  uint flags = n5.d[5].w;
  vec2 fcm = gl_FragCoord.xy - vec2(0.5);
  if (ctl == kN5CtlShift) fcm += vec2(1.0, 0.0);  // c7: 1 px shift
  vec4 sum = vec4(0.0);
  // the pixel's tile mask (quad-uniform: 64 px tiles hold whole 2 x 2 quads)
  uvec2 tile = uvec2(max(fcm, vec2(0.0))) >> 6u;
  uint tiles_x = n5.d[4].w, tiles_y = n5.d[5].x;
  uvec4 tm = uvec4(0u);
  if (tile.x < tiles_x && tile.y < tiles_y) tm = n5.d[kN5TileBase + tile.y * tiles_x + tile.x];
  if (any(notEqual(tm, uvec4(0u)))) {
  // the families' uv (nd_light.glsl ndLocalPrefix with ff = 1: abs() makes the title's far-face ff = -1 the same)
  vec2 fs = uintBitsToFloat(uvec2(ndSharedU(kNdSharedFragScale), ndSharedU(kNdSharedFragScale + 4u)));
  ND_PRECISE vec2 pix = fcm * fs;
  ND_PRECISE vec2 uvb = abs(pix * vec2(1.0, 1.0)) + vec2(0.5099999904632568359375);
  ND_PRECISE vec2 uv = uvb * uintBitsToFloat(n5.d[2]).zw;
  // the G-buffer once, in quad-uniform control flow (alb 0, RT1 1, RT2 2, depth 4, 806 5 when a lamp reads it)
  g_tc[0] = n5Fetch(0u, uv);
  g_tc[1] = n5Fetch(1u, uv);
  g_tc[2] = n5Fetch(2u, uv);
  g_tc[3] = vec4(0.0);
  g_tc[4] = n5Fetch(4u, uv);
  g_tc[5] = (flags & kN5FlagNeedS5) != 0u ? n5Fetch(5u, uv) : vec4(0.0);
  if (ctl == kN5CtlDepth) g_tc[4].x += 1e-3;           // c5: depth + 1e-3
  if (ctl == kN5CtlRt1Swap) g_tc[1].xy = g_tc[1].yx;   // c6: GB1 channel swap
  if (ctl == kN5CtlS806Inv) {
    // c9: the 806 / MAT stencil byte's low7 pass inverted, bit 7 kept (n5_list.h N5S806Inv)
    float st9 = floor(255.0 * g_tc[5].z + 0.5);
    float g9 = st9 >= 128.0 ? 128.0 : 0.0;
    g_tc[5].z = (g9 + (st9 - g9 >= 8.0 ? 0.0 : 8.0)) / 255.0;
  }
  float depth = g_tc[4].x;
  if (depth != 0.0) {
    // AND the pixel's z-bin mask
    uvec4 bm = uvec4(0xFFFFFFFFu);
    if ((flags & kN5FlagNoBins) == 0u) {
      vec4 c209 = uintBitsToFloat(n5.d[3]);
      float lin = depth * c209.z + c209.w;
      float w = uintBitsToFloat(n5.d[6].x) / lin;  // (bin_s: -1 by the decoded convention, checked on the CPU)
      if (w > 0.0 && !isinf(w) && !isnan(w)) {
        float bf = floor(log2(w) * uintBitsToFloat(n5.d[4].x) + uintBitsToFloat(n5.d[4].y));
        uint bi = uint(clamp(bf, 0.0, float(kN5Bins - 1u)));
        bm = n5.d[kN5BinBase + bi];
      }
    }
    uvec4 mine = tm & bm;
    uint count = min(n5.d[4].z, 128u);
    NdFrag F;
    F.fcm = fcm;
    F.ff = 1.0;
    F.eye = n5pc.eye;
    [[dont_unroll]] for (uint k4 = 0u; k4 < 4u; ++k4) {
      uint bits = subgroupOr(mine[k4]);  // (subgroup-uniform: the UBO index below is dynamically uniform)
      [[dont_unroll]] for (uint it = 0u; it < 32u; ++it) {
        if (bits == 0u) break;
        uint bit = uint(findLSB(bits));
        bits &= bits - 1u;
        uint li = k4 * 32u + bit;
        if (li >= count) break;
        if (((mine[k4] >> bit) & 1u) == 0u) continue;
        uint base = kN5LampBase + li * 4u;
        g_fam = n5.d[base + 1u].w;
        NdLocalVaryings V;
        V.v0 = vec4(n5InRay.xyz, n5InRay.w);
        V.v1 = uintBitsToFloat(n5.d[base]);
        V.v2 = vec4(uintBitsToFloat(n5.d[base + 1u].xyz), 0.0);
        V.v3 = vec4(uintBitsToFloat(n5.d[base + 2u].xyz), 0.0);
        vec4 col = uintBitsToFloat(n5.d[base + 3u]);
        ND_PRECISE vec3 c4 = col.xyz * col.www;  // (vs3 _890)
        V.v4 = vec4(c4, 0.0);
        vec4 c = vec4(0.0);
        if (g_fam == 3u) c = ndPs6(F, V, true, false);
        else if (g_fam == 2u) c = ndPs5(F, V, true, false);
        else if (g_fam == 1u) c = ndPs4(F, V, true, false);
        else if (g_fam == 4u) c = ndPs9(F, V, true, false);
        else continue;
        sum += ndColorOutput(c);
      }
    }
  }
  }
  // c4: the right eye's output damaged (any component of the eye vector: k need not be view-aligned)
  if (ctl == kN5CtlRightEye && any(notEqual(n5pc.eye, vec4(0.0)))) sum += vec4(1.0);
  // O-N5 V's 1-px sentinel (quest/n5/n5_list.h N5SentinelArm: V's own list copy only; a live list's header vec4 7 is
  // 0): that px's sum is replaced last (no early exit), so ALT != BEFORE there iff this fragment ran into H'
  uvec4 sent = n5.d[7];
  if (sent.x == kN5SentinelMagic && all(equal(uvec2(gl_FragCoord.xy), sent.yz)))
    sum = vec4(uintBitsToFloat(sent.w), 0.0, 0.0, 0.0);
  n5Out = sum;
}
