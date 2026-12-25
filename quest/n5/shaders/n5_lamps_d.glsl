// N5 D: the body of the B module - the tiled pass of D's FAR lamps over the 64 KiB list v2 (quest/n5/n5_list.h "(S0)
// D": header 8 vec4, 255 lamps x 4 vec4 at 8, the 32 px tile table (u32 offset:20 | count:6, 4 per vec4) at 1028, the
// u8 index pool at 1557). Included by n5_lamps_d.frag (the module; n5_l.inc N5Pipeline / N5AtHead) and by the host GPU
// equivalence harness (quest/n5/tests/n5d_equiv.comp), so both run THIS code.
//
// The includer declares, before including:
//   the list block `n5` (std140 uvec4 d[4096]), the shared block `n5sh` (std140 uvec4 u[80], the carrier's - title
//   layout), and defines
//   vec4 n5dFetch(uint cs, vec2 uv)   the carrier stage cs at uv with an EXPLICIT LOD 0 (judge: implicit
//                                     derivatives are undefined in the non-uniform loop below; the S0 admission - every
//                                     G-buffer view 1 mip, min == mag - makes LOD 0 the title's implicit choice)
//   vec4 n5dEye()                     the PS push +160 eye vector k (c15e = c15 + c12 k; left 0)
// and gets
//   uint n5dShade(vec2 frag_coord, vec4 ray, out vec4 sum)   0: write sum; 1: no write (the discard arm)
//   vec4 n5dFamily(NdFrag F, uint li, vec4 ray)              one list lamp's ndColorOutput (the harness' reference)
//
// Per pixel (S2 "Module" 1-5):
//   1. the pixel's 32 px tile -> its entry; count 0 -> exit BEFORE ANY FETCH (no write with the discard arm);
//   2. the depth (carrier stage 4) first; depth 0 = sky -> exit (the pipeline's sun stencil test, EQUAL ref 1 mask 1,
//      already culls the sky - n5_l.inc N5Pipeline; this is the second guard);
//   3. lin -> w -> the pixel's z-bin; a tile lamp whose [bin_lo, bin_hi] (its v3.w) misses it is skipped;
//   4. the other G-buffer stages (0 / 1 / 2 / 5) are fetched lazily, once, at the first use by a lamp in range (ndTex);
//   5. the family (ndPs4 / 5 / 6 / 9 with early = true: RGB exactly 0 where attF == 0, as the title module returns
//      there), ndColorOutput summed in fp32 in list order (= title order within the tile), one write.
// The loop: when the subgroup's live invocations share one tile (subgroupAllEqual) the tile's indices are walked
// directly (uniform pool and lamp reads); otherwise a waterfall over subgroupMin(next lamp index), so the LAMP index
// (4 vec4 per lamp) stays dynamically uniform; the pool read (one u32) is the only divergent UBO read. Bounded: <= 32
// lamps per tile (the CPU caps 32, the count field is clamped), the waterfall <= 256 iterations (each retires at least
// one distinct lamp index < 255 from every invocation that holds it).
// discard on sum == 0 (header flag kN5DFlagDiscard, gta4_quest_n5d_discard): dst stays bit-exact where nothing is added
// (adding +0 would turn -0 into +0). Negative controls c4..c7, c9 from the header's control word, as v1. (S3) also
// included by n5_lamps_dq.frag (the tile quads: the same body, the analytic ray as `ray`) and the diagnostic arm bdiag
// 2 (header flag kN5DFlagDiagShade: shaded, then no write; only with -DN5D_BDIAG2). No buffer_reference (the Adreno PSB
// phi link bug), no FragDepth / SampleMask, no storage writes.
#ifndef N5_LAMPS_D_GLSL
#define N5_LAMPS_D_GLSL

// The host harness' hooks (quest/n5/tests/n5d_equiv.comp; never defined by the module: no code): N5D_NOTE_LAMP(li) - a
// lamp the pixel's tile and z-bin let through (before its family); N5D_MUT_* - the harness' mutations, each must fail
// its GPU equivalence (COUNT: the tile's last lamp dropped; BIN: a lamp's bin range narrowed by one at each end; WF: the
// waterfall over subgroupMax instead of subgroupMin).
#ifndef N5D_NOTE_LAMP
#define N5D_NOTE_LAMP(li)
#endif
// N5D_TEX_HOOK(stage) - a statement at the top of ndTex: the harness' REF returns its OWN eager fetch there (its own
// stage table from the host's N5StageMapOf, no lazy cache, no controls), so an error in n5MapStage / n5dStage / the
// lazy cache shows as a difference; N5D_MUT_STAGE - the harness' stage-map mutation (RT1 read from the RT2 slot), must
// fail.
#ifndef N5D_TEX_HOOK
#define N5D_TEX_HOOK(stage)
#endif

#define kN5DLampBase 8u
#define kN5DTileBase 1028u
// (n5res) -DN5D_XL: the XL layout class of the list (> 2116 tiles: the tile table 729 vec4, the pool at 1757, 37424
// indices, version word 3; n5_list.h kN5DLayoutXl) - the XL builds (quest/tools/n5res/build_n5res_shaders.sh ->
// n5_xl_shaders_spv.h) differ from the shipped ones in these three constants only.
#ifdef N5D_XL
#define kN5DPoolBase 1757u
#define kN5DPoolCap 37424u
#define kN5DMaxTiles 2916u
#else
#define kN5DPoolBase 1557u
#define kN5DPoolCap 40624u
#define kN5DMaxTiles 2116u
#endif
#define kN5DMaxPerTile 32u
#define kN5DBins 256u
#define kN5DNone 0xFFFFu
#define kN5FlagNoBins 1u
#define kN5FlagNeedS5 2u
#define kN5DFlagDiscard 4u
#define kN5DFlagDiagShade 8u
#define kN5CtlRightEye 4u
#define kN5CtlDepth 5u
#define kN5CtlRt1Swap 6u
#define kN5CtlShift 7u
#define kN5CtlS806Inv 9u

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

// ---- the current lamp / pixel (the includer state of nd_light.glsl) ----------------------------------------------------
uint g_fam = 0u;      // NdFamily: 1 ps4, 2 ps5, 3 ps6, 4 ps9
vec4 g_tc[6];         // carrier stages 0 1 2 4 5 (3 unused), fetched once
uint g_have = 0u;     // bit cs: g_tc[cs] fetched
vec2 g_uv = vec2(0.0);
uint g_ctl = 0u;

// family stage -> carrier stage (quest/n5/n5_plan.h N5StageMapOf): ps9 reads depth at 2 and 806 at 4
uint n5MapStage(uint s) {
  if (g_fam == 4u) {
    if (s == 2u) return 4u;
    if (s == 4u) return 5u;
  }
  return s;
}
// The carrier stage cs, fetched at its first use (the pixel's uv: every family's uv is the same screen-linear value),
// with the controls' damage applied once.
vec4 n5dStage(uint cs) {
#ifdef N5D_MUT_STAGE
  if (cs == 1u) cs = 2u;
#endif
  if (cs >= 6u || cs == 3u) return vec4(0.0);
  if ((g_have & (1u << cs)) == 0u) {
    vec4 t = n5dFetch(cs, g_uv);
    if (cs == 4u && g_ctl == kN5CtlDepth) t.x += 1e-3;  // c5: depth + 1e-3
    if (cs == 1u && g_ctl == kN5CtlRt1Swap) t.xy = t.yx;  // c6: GB1 channel swap
    if (cs == 5u && g_ctl == kN5CtlS806Inv) {
      // c9: the 806 / MAT stencil byte's low7 pass inverted, bit 7 kept (n5_list.h N5S806Inv)
      float st9 = floor(255.0 * t.z + 0.5);
      float g9 = st9 >= 128.0 ? 128.0 : 0.0;
      t.z = (g9 + (st9 - g9 >= 8.0 ? 0.0 : 8.0)) / 255.0;
    }
    g_tc[cs] = t;
    g_have |= 1u << cs;
  }
  return g_tc[cs];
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
  N5D_TEX_HOOK(stage);
  return n5dStage(n5MapStage(stage));
}
vec4 ndTexLod(uint stage, vec2 uv, float lod) { return vec4(0.0); }  // (ps14 / the globals only: never in B)
vec3 ndBr3(vec3 p) { return p; }

#include "../../deferred/shaders/nd_light.glsl"

uint n5dPool(uint i) {
  uint w = i >> 2;  // (16 u8 indices per vec4: byte b of word w)
  return (n5.d[kN5DPoolBase + (w >> 2)][w & 3u] >> (8u * (i & 3u))) & 0xFFu;
}

// One list lamp (position li, dynamically uniform at every call site): its family's colour through ndColorOutput.
vec4 n5dFamily(NdFrag F, uint li, vec4 ray) {
  uint base = kN5DLampBase + li * 4u;
  g_fam = n5.d[base + 1u].w;
  NdLocalVaryings V;
  V.v0 = ray;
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
  else return vec4(0.0);
  return ndColorOutput(c);
}
// The lamp li at this pixel when its z-bin range holds the pixel's bin (bin < 0: every bin).
vec4 n5dLamp(NdFrag F, uint li, int bin, vec4 ray) {
  if (bin >= 0) {
    uint b = n5.d[kN5DLampBase + li * 4u + 2u].w;
#ifdef N5D_MUT_BIN
    if (uint(bin) <= (b & 0xFFu) || uint(bin) >= ((b >> 8) & 0xFFu)) return vec4(0.0);
#else
    if (uint(bin) < (b & 0xFFu) || uint(bin) > ((b >> 8) & 0xFFu)) return vec4(0.0);
#endif
  }
  N5D_NOTE_LAMP(li);
  return n5dFamily(F, li, ray);
}

uint n5dShade(vec2 frag_coord, vec4 ray, out vec4 sum) {
  sum = vec4(0.0);
  g_have = 0u;
  g_ctl = n5.d[5].z;
  uint flags = n5.d[5].w;
  uint no_write = (flags & kN5DFlagDiscard) != 0u ? 1u : 0u;
  vec2 fcm = frag_coord - vec2(0.5);
  if (g_ctl == kN5CtlShift) fcm += vec2(1.0, 0.0);  // c7: 1 px shift
  // 1. the tile (32 px; fcm >= 0 inside the image) -> its entry; count 0 exits before any fetch
  uvec2 tile = uvec2(max(fcm, vec2(0.0))) >> 5u;
  uint tiles_x = n5.d[4].w, tiles_y = n5.d[5].x;
  uint count = 0u, off = 0u, ti = 0u;
  // every header / entry field bounded before it indexes the list (no 32-bit wrap of tiles_x * tiles_y; the tile's
  // pool run inside the pool): a malformed list reads nothing out of the 64 KiB block
  if (tile.x < tiles_x && tile.y < tiles_y && tiles_x <= kN5DMaxTiles && tiles_y <= kN5DMaxTiles &&
      tiles_x * tiles_y <= kN5DMaxTiles) {
    ti = tile.y * tiles_x + tile.x;
    uint e = n5.d[kN5DTileBase + (ti >> 2)][ti & 3u];
    off = e & 0xFFFFFu;
    count = min((e >> 20) & 0x3Fu, kN5DMaxPerTile);
    if (off > kN5DPoolCap - count) count = 0u;
#ifdef N5D_MUT_COUNT
    if (count > 0u) --count;
#endif
  }
  if (count == 0u) return no_write;
  // 2. the depth first (the families' screen-linear uv: nd_light.glsl ndLocalPrefix with ff = 1); sky -> exit
  vec2 fs = uintBitsToFloat(uvec2(ndSharedU(kNdSharedFragScale), ndSharedU(kNdSharedFragScale + 4u)));
  ND_PRECISE vec2 pix = fcm * fs;
  ND_PRECISE vec2 uvb = abs(pix * vec2(1.0, 1.0)) + vec2(0.5099999904632568359375);
  ND_PRECISE vec2 uv = uvb * uintBitsToFloat(n5.d[2]).zw;
  g_uv = uv;
  float depth = n5dStage(4u).x;
  if (depth == 0.0) return no_write;
  // 3. the pixel's z-bin (w = bin_s / lin, the sign checked on the CPU: n5_list.h N5DShaderBin)
  int bin = -1;
  if ((flags & kN5FlagNoBins) == 0u) {
    vec4 c209 = uintBitsToFloat(n5.d[3]);
    float lin = depth * c209.z + c209.w;
    float w = uintBitsToFloat(n5.d[6].x) / lin;
    if (w > 0.0 && !isinf(w) && !isnan(w)) {
      float bf = floor(log2(w) * uintBitsToFloat(n5.d[4].x) + uintBitsToFloat(n5.d[4].y));
      bin = int(clamp(bf, 0.0, float(kN5DBins - 1u)));
    }
  }
  NdFrag F;
  F.fcm = fcm;
  F.ff = 1.0;
  F.eye = n5dEye();
  uint lamps = min(n5.d[4].z, 255u);
  // the fast path: the subgroup's live invocations share the tile - its index sequence is uniform, li = nxt; else the
  // waterfall: the smallest pending lamp index of the subgroup, shaded by the invocations that hold it. ONE call site
  // of the families (spirv-opt -O inlines them per site).
  bool uni = subgroupAllEqual(ti);
  uint j = 0u;
  uint nxt = n5dPool(off);
  [[dont_unroll]] for (uint it = 0u; it < 256u; ++it) {
#ifdef N5D_MUT_WF
    uint li = uni ? nxt : subgroupMax(nxt);
#else
    uint li = uni ? nxt : subgroupMin(nxt);
#endif
    if (li >= lamps) break;  // (kN5DNone: every invocation is done; uniform in both paths)
    if (nxt == li) {
      sum += n5dLamp(F, li, bin, ray);
      ++j;
      nxt = j < count ? n5dPool(off + j) : kN5DNone;
    }
  }
  // c4: the right eye's output damaged (any component of the eye vector)
  if (g_ctl == kN5CtlRightEye && any(notEqual(F.eye, vec4(0.0)))) sum += vec4(1.0);
  // (S3) gta4_quest_n5d_bdiag 2 (header flag kN5DFlagDiagShade, the word vec4 7 .x = 1; n5_list.h N5DBDiagApply): B
  // shaded, its output discarded - no write after the whole shading. The test is on integer bits (always true with the
  // word 1; no NaN / fast-math rule can fold it) and reads every channel of the sum, so the shading cannot be dropped.
  // The picture is WRONG (a cost diagnostic only); the flag clear, nothing changes. Only in the bdiag 2 BUILDS
  // (-DN5D_BDIAG2: kN5LampsDDiagFsSpv / kN5LampsDQDiagFsSpv); the shipped modules have no such test (the S2 D module
  // keeps main's bytes).
#ifdef N5D_BDIAG2
  if ((flags & kN5DFlagDiagShade) != 0u &&
      (floatBitsToUint(sum.x) | floatBitsToUint(sum.y) | floatBitsToUint(sum.z) | n5.d[7].x) != 0u)
    return 1u;
#endif
  if (no_write != 0u && all(equal(sum.xyz, vec3(0.0)))) return 1u;
  return 0u;
}

#endif  // N5_LAMPS_D_GLSL
