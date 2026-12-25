// Exact FULL variants and the O-FULL oracle: the pure part.
// Std + nd_taa_logic.h only (the guard's sample kinds kNdTaaFgSample*): included by quest/deferred/nd_taa.inc
// (inside rex::graphics::gta4_native), by the host test quest/deferred/tests/nd_taa_tests.cpp and by the PC GPU test
// quest/deferred/tests/nd_taa_full_v_gpu.cpp.
//
// RULE (binding): optimisation = the SAME picture cheaper. A variant runs the same texels through the same fp32
// arithmetic in the same order as today's module (nd_taa_resolve.comp, nd_taa_spv.h kNdTaaResolveCsSpv) and must store
// the same display, history and history-depth values; one that the oracle cannot prove equal is not offered.
//
// gta4_quest_taa_full_v (bit mask; 0 = today's module; the build default is 35, nd_taa_full_v.inc):
//   1   V1 no dead work: no Gaussian accumulator when cur_scene (a specialization constant, so the arithmetic is absent;
//       a frame without gta4_quest_taa_cur_scene runs today's module), the 3x3 centre tap reused for the scene pixel
//       (today's 10th fetch of the same texel), integer depth-tap coordinates when the depth is the eye's size.
//       Every other bit implies 1 (V1 is the base of all variants).
//   2   V2 gathers (step 3; nd_taa_full_v.comp kGather)
//   4   V3a shared scene halo (step 4)        8  V3b shared mapped depth halo (step 4)
//   16  V4 exact early-outs (step 5)          32 V5 workgroup 8x8 (step 6)
//   64  PRECISE flavour (research only, NOT offered): the variant module with `precise` / NoContraction on the colour
//       chain. Today's module has no `precise`: the driver may fuse a*b+c into an FMA there, so the precise flavour
//       stores different values (PC RTX 4090: 9..104 display texels per 157x93..333x211 case, max 0.05). The default
//       (bit clear) = the PLAIN flavour, the same contraction freedom as today's module: the one the oracle can prove.
//   128 CONTROL (alone, or with 64): the variant module with every specialization false = today's algorithm in the
//       variant source (proves the module switch and the binding change; with 64 it prices `precise`)
// gta4_quest_taa_full_oracle N (0 = off; an even N runs as N + 1: NdTaaFullOracleEvery): every N-th FULL frame runs
// today's module into the REAL images (the picture of that frame is today's) and the variant (or today's module again: the self-check when the mask is 0) into
// a shadow set from the same inputs, then nd_taa_full_oracle.comp counts the differing texels per plane on the GPU.
// gta4_quest_taa_full_oracle_neg 1: on oracle frames the variant run perturbs one tap (the negative control; must FAIL).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "nd_taa_logic.h"  // (kNdTaaFgSample*; #pragma once: a no-op after nd_taa.inc's include)

// ---- the mask -----------------------------------------------------------------------------------------------------
inline constexpr uint32_t kNdTaaFvV1 = 1;
inline constexpr uint32_t kNdTaaFvGather = 2;
inline constexpr uint32_t kNdTaaFvSharedScene = 4;
inline constexpr uint32_t kNdTaaFvSharedDepth = 8;
inline constexpr uint32_t kNdTaaFvEarly = 16;
inline constexpr uint32_t kNdTaaFv8x8 = 32;
inline constexpr uint32_t kNdTaaFvPrecise = 64;
inline constexpr uint32_t kNdTaaFvControl = 128;
// 256 V6: the same resolve as a FRAGMENT pass - one triangle per eye into three colour attachments (history, history
// depth, display) over the texels today's dispatch writes, instead of a compute dispatch with three imageStore.
// Combines with 1 / 2 / 16 / 64 (the same shader branches); 4 / 8 (the V3 shared halo) and 32 (V5 workgroup) are
// compute-only and are DROPPED when 256 is set (a fragment pass has no workgroup and no shared memory): 63 + 256 runs
// as 1 + 2 + 16 + 256. 256 alone (or with 128) = today's algorithm in the fragment shader.
inline constexpr uint32_t kNdTaaFvFrag = 256;
inline constexpr uint32_t kNdTaaFvFeatures = 63;  // the V1..V5 bits (1..32)
// 512 S8 "step 8, direct eye target" (13.A): the compute resolve stores the FINAL RGBA8 codes of the display (today's
//     RGBA16F display store + the display -> eye-target blit, computed in the shader with integer bit operations: the
//     half rounding R of the device's RGBA16F imageStore, then the blit's half -> unorm8 map B, both measured on the
//     device by the S8 probe) into an RGBA8 STORAGE apply image (an eye image with a twin), then ONE raw vkCmdCopyImage
//     of the rectangle into the eye target. Removed: the RGBA16F display store and the converting blit.
// 1024 ZW the zero-weight wave path (13.B): a pre-pass computes today's reprojection, the Catmull-Rom centre tap and the
//     occlusion test for every pixel; a pixel whose history weight is zero BEFORE the clip and whose n_new is exactly 1
//     votes zw, and a wave whose every pixel votes zw (subgroupAll) skips the other 8 scene taps, the moments, the box,
//     the other 4 history taps and the clip (exact: mix(h, c, 1) = c under x * (1 - a) + y * a for every finite h -
//     what O-FULL proves on the device). Needs subgroup BASIC | VOTE | ARITHMETIC in compute (zw_subgroup) and a
//     pipeline wave size of 64 when the device reports it (zw_wave); a refused ZW bit runs the mask without 1024.
//     Not exact on the target: SHADOW-ONLY (kNdTaaFvShadowOnly) - only an O-FULL oracle frame's shadow run executes a
//     ZW key; every other frame runs the mask without 1024 (refused zw_quality).
// Both imply V1 (as every feature), are compute-only (dropped with 256), plain-only (dropped with 64) and drop the
// shared halo 4 / 8 (no shared S8 / ZW module; V3 measured slower); ZW also drops 16 (V4's per-pixel early-outs).
inline constexpr uint32_t kNdTaaFvS8 = 512;
inline constexpr uint32_t kNdTaaFvZw = 1024;
inline constexpr uint32_t kNdTaaFvNewBits = kNdTaaFvS8 | kNdTaaFvZw;
// Live-allowed bits vs shadow-test bits: ZW FAILED exactness on the Quest 3. A shadow-only bit never reaches the real
// images: NdTaaFullVPlanFrameX strips it from the frame's `run` (refused zw_quality) and keeps it only in an oracle
// frame's shadow key (the O-FULL research route; stripping it there too would compare the base with itself - a vacuous
// PASS). There is no override.
inline constexpr uint32_t kNdTaaFvShadowOnly = kNdTaaFvZw;
inline constexpr uint32_t kNdTaaFvAllFeatures = kNdTaaFvFeatures | kNdTaaFvNewBits;  // (the bits that imply V1)
inline constexpr uint32_t kNdTaaFvComputeOnly =
    kNdTaaFvSharedScene | kNdTaaFvSharedDepth | kNdTaaFv8x8 | kNdTaaFvNewBits;
inline constexpr uint32_t kNdTaaFvMax = 2047;
// The bits this build implements (a bit not implemented yet is dropped by NdTaaFullVNormalize).
inline constexpr uint32_t kNdTaaFvBuilt =
    kNdTaaFvV1 | kNdTaaFvGather | kNdTaaFvSharedScene | kNdTaaFvSharedDepth | kNdTaaFvEarly | kNdTaaFv8x8 |
    kNdTaaFvPrecise | kNdTaaFvControl | kNdTaaFvFrag | kNdTaaFvS8 | kNdTaaFvZw;
// Pipeline keys: the normalized mask | the negative control (2048; 512 before section 13) | the second negative
// control (4096: S8 - the shadow run converts with the OTHER half rounding; ZW - its fast side reads the scene centre one
// texel off). Key-only bits, never in a mask.
inline constexpr uint32_t kNdTaaFvNeg = 2048;
inline constexpr uint32_t kNdTaaFvNeg2 = 4096;
inline constexpr uint32_t kNdTaaFvKeys = 8192;

// The mask a frame runs: features imply V1 and drop the control bit; no feature but 64 / 128 = the control (in that
// flavour); 0 = today's module. With 256 (V6) the compute-only bits 4 / 8 / 32 (and 512 / 1024) are dropped first and
// 256 is kept; 256 with no feature = the control in the fragment pass. With 256 clear the result is the one before V6,
// bit for bit. Section 13: 64 drops 512 / 1024 (plain only); 512 / 1024 drop 4 / 8; 1024 drops 16. For every mask below
// 512 the result is the one before section 13, bit for bit (nd_taa_tests.cpp keeps that function verbatim).
inline uint32_t NdTaaFullVNormalize(uint32_t mask) {
  uint32_t m = mask & kNdTaaFvBuilt;
  if (m & kNdTaaFvPrecise) m &= ~kNdTaaFvNewBits;
  if (m & kNdTaaFvFrag) m &= ~kNdTaaFvComputeOnly;
  if (m & kNdTaaFvNewBits) m &= ~(kNdTaaFvSharedScene | kNdTaaFvSharedDepth);
  if (m & kNdTaaFvZw) m &= ~kNdTaaFvEarly;
  const uint32_t f = m & kNdTaaFvFrag;
  if (m & kNdTaaFvAllFeatures) return (m & (kNdTaaFvAllFeatures | kNdTaaFvPrecise)) | kNdTaaFvV1 | f;
  if (m & (kNdTaaFvPrecise | kNdTaaFvControl | kNdTaaFvFrag)) return kNdTaaFvControl | (m & kNdTaaFvPrecise) | f;
  return 0;
}
inline bool NdTaaFullVShared(uint32_t n) { return (n & (kNdTaaFvSharedScene | kNdTaaFvSharedDepth)) != 0; }
inline bool NdTaaFullVFrag(uint32_t n) { return (n & kNdTaaFvFrag) != 0; }
inline bool NdTaaFullVS8(uint32_t n) { return (n & kNdTaaFvS8) != 0; }
inline bool NdTaaFullVZw(uint32_t n) { return (n & kNdTaaFvZw) != 0; }
// The module of a normalized mask: 0 precise, 1 plain, 2 shared precise, 3 shared plain (nd_taa_full_v_spv.h), 4 V6
// precise, 5 V6 plain (fragment modules, nd_taa_full_frag_spv.h), section 13: 6 S8, 7 ZW, 8 S8 + ZW (plain compute
// modules, nd_taa_full_x_spv.h).
inline constexpr uint32_t kNdTaaFvModules = 9;
inline constexpr uint32_t kNdTaaFvComputeModules = 4;
inline constexpr uint32_t kNdTaaFvModS8 = 6, kNdTaaFvModZw = 7, kNdTaaFvModS8Zw = 8;
inline uint32_t NdTaaFullVModule(uint32_t n) {
  if (NdTaaFullVFrag(n)) return (n & kNdTaaFvPrecise) ? 4u : 5u;
  if (NdTaaFullVS8(n) && NdTaaFullVZw(n)) return kNdTaaFvModS8Zw;
  if (NdTaaFullVS8(n)) return kNdTaaFvModS8;
  if (NdTaaFullVZw(n)) return kNdTaaFvModZw;
  return (NdTaaFullVShared(n) ? 2u : 0u) + ((n & kNdTaaFvPrecise) ? 0u : 1u);
}
// The workgroup of a normalized mask (today's 16 x 8; V5 8 x 8).
inline uint32_t NdTaaFullVGroupX(uint32_t n) { return (n & kNdTaaFv8x8) ? 8u : 16u; }
inline uint32_t NdTaaFullVGroupY(uint32_t) { return 8u; }
// The dispatch of a normalized mask over a processed rectangle rw x rh: ALWAYS today's pixel set. Today's module runs
// (rw + 15) / 16 x (rh + 7) / 8 groups of 16 x 8 and has no rectangle test (only p >= the image size), so it writes the
// cheap path (history = the scene with n 0, history depth 0, display = the scene) into up to 15 columns right of the
// rectangle and up to 7 rows below it; the next frame's Catmull-Rom / history-depth taps of a window-edge pixel read
// those texels. A smaller group must cover exactly that set ((rw + 7) / 8 groups of 8 left an 8-column band stale
// whenever rw % 16 was 1..8 and the rectangle ended inside the image): the extent is rounded up to 16 x 8 first, then
// split into groups of the key's size (16 / gx and 8 / gy are whole numbers for every key).
inline constexpr uint32_t kNdTaaFvTodayGroupX = 16, kNdTaaFvTodayGroupY = 8;
inline uint32_t NdTaaFullVGroupsX(uint32_t rw, uint32_t n) {
  return (rw + kNdTaaFvTodayGroupX - 1) / kNdTaaFvTodayGroupX * (kNdTaaFvTodayGroupX / NdTaaFullVGroupX(n));
}
inline uint32_t NdTaaFullVGroupsY(uint32_t rh, uint32_t n) {
  return (rh + kNdTaaFvTodayGroupY - 1) / kNdTaaFvTodayGroupY * (kNdTaaFvTodayGroupY / NdTaaFullVGroupY(n));
}
// The texels today's dispatch writes, from the rectangle's origin: the extent rounded up to 16 x 8, clipped to the image
// (the shader returns at p >= size). O-FULL compares exactly this extent (nd_taa_full_oracle.comp: gid < extent), so a
// variant that writes another set outside the rectangle is caught.
struct NdTaaOracleExt {
  uint32_t w = 0, h = 0;
  uint64_t Texels() const { return uint64_t(w) * h; }
};
inline NdTaaOracleExt NdTaaOracleExtent(uint32_t x0, uint32_t y0, uint32_t rw, uint32_t rh, uint32_t width,
                                        uint32_t height) {
  NdTaaOracleExt e;
  const uint32_t dx = NdTaaFullVGroupsX(rw, 0) * kNdTaaFvTodayGroupX, dy = NdTaaFullVGroupsY(rh, 0) * kNdTaaFvTodayGroupY;
  e.w = x0 < width ? std::min(dx, width - x0) : 0u;
  e.h = y0 < height ? std::min(dy, height - y0) : 0u;
  return e;
}

// ---- specialization constants of nd_taa_full_v.comp --------------------------------------------------------------
inline constexpr uint32_t kNdTaaFvSpecV1 = 0, kNdTaaFvSpecGather = 1, kNdTaaFvSpecSharedScene = 2,
                          kNdTaaFvSpecSharedDepth = 3, kNdTaaFvSpecEarly = 4, kNdTaaFvSpecNeg = 5;
inline constexpr uint32_t kNdTaaFvSpecBools = 6;
inline constexpr uint32_t kNdTaaFvSpecLocalX = 10, kNdTaaFvSpecLocalY = 11;
// Section 13 (only in the S8 / ZW modules; passed only for their keys, so every earlier pipeline is created with the
// same specialization data as before): 6 kNeg2 (bool), 7 kS8Half (the half rounding of the device's RGBA16F
// imageStore: 0 toward zero, 1 nearest even, 2 nearest ties away), 8 kS8Unorm (the blit's half -> unorm8 map: 0
// nearest, 1 floor(v * 255), 2 min(floor(v * 256), 255), 3 the measured 65536-entry table, binding 7). 7 / 8 are the
// launch's probe verdict (NdTaaS8Classify), not part of the key.
// Section 13.B ZW (only in the ZW modules 7 / 8): 9 kZwNeg2 (bool: the ZW second negative control - a fast-side pixel
// reads the scene one texel to the right), 12 kZwMutant (TEST ONLY: the PC GPU test's mutants; the renderer passes 0).
// An S8 / ZW key passes all five ids 6..9 and 12 (an id a module does not declare is ignored by Vulkan), so the S8
// module's pipelines get the same values for 6..8 as before.
inline constexpr uint32_t kNdTaaFvSpecNeg2 = 6, kNdTaaFvSpecS8Half = 7, kNdTaaFvSpecS8Unorm = 8;
inline constexpr uint32_t kNdTaaFvSpecZwNeg2 = 9, kNdTaaFvSpecZwMutant = 12;
inline constexpr uint32_t kNdTaaFvSpecX = 5;    // (the ids 6..9 and 12)
inline constexpr uint32_t kNdTaaZwMutants = 7;  // kZwMutant 0 (none) .. 5, 6 = the census run (no pixel fast)
struct NdTaaFullVSpec {
  uint32_t b[kNdTaaFvSpecBools] = {};  // VkBool32 values of constant ids 0..5
  uint32_t local_x = 16, local_y = 8;  // constant ids 10, 11
  bool x = false;                      // the key is an S8 / ZW key: ids 6..9 and 12 are passed too
  uint32_t neg2 = 0, s8_half = 0, s8_unorm = 0;  // constant ids 6, 7, 8 (neg2: S8 keys only)
  uint32_t zw_neg2 = 0, zw_mutant = 0;           // constant ids 9, 12 (zw_neg2: ZW keys only)
};
inline NdTaaFullVSpec NdTaaFullVSpecOf(uint32_t key, uint32_t s8_half = 0, uint32_t s8_unorm = 0,
                                       uint32_t zw_mutant = 0) {
  const uint32_t n = key & kNdTaaFvMax;
  NdTaaFullVSpec s;
  s.b[kNdTaaFvSpecV1] = (n & kNdTaaFvV1) ? 1u : 0u;
  s.b[kNdTaaFvSpecGather] = (n & kNdTaaFvGather) ? 1u : 0u;
  s.b[kNdTaaFvSpecSharedScene] = (n & kNdTaaFvSharedScene) ? 1u : 0u;
  s.b[kNdTaaFvSpecSharedDepth] = (n & kNdTaaFvSharedDepth) ? 1u : 0u;
  s.b[kNdTaaFvSpecEarly] = (n & kNdTaaFvEarly) ? 1u : 0u;
  s.b[kNdTaaFvSpecNeg] = (key & kNdTaaFvNeg) ? 1u : 0u;
  s.local_x = NdTaaFullVGroupX(n);
  s.local_y = NdTaaFullVGroupY(n);
  s.x = (n & kNdTaaFvNewBits) != 0;
  if (s.x) {
    s.neg2 = (NdTaaFullVS8(n) && (key & kNdTaaFvNeg2)) ? 1u : 0u;
    s.s8_half = s8_half;
    s.s8_unorm = s8_unorm;
    s.zw_neg2 = (NdTaaFullVZw(n) && (key & kNdTaaFvNeg2)) ? 1u : 0u;
    s.zw_mutant = NdTaaFullVZw(n) ? zw_mutant : 0u;
  }
  return s;
}

// The shared module declares a halo for the largest group, 16 x 8: (16 + 2) x (8 + 2) texels of RGBA fp32 (V3a) and
// of fp32 depth (V3b), both arrays in every shared module: 3600 bytes. The device must allow that much
// (VkPhysicalDeviceLimits::maxComputeSharedMemorySize; Vulkan guarantees 16384) - else the shared variants are refused.
inline constexpr uint32_t kNdTaaFvHaloTexels = (16 + 2) * (8 + 2);
inline constexpr uint32_t kNdTaaFvSharedBytes = kNdTaaFvHaloTexels * (16 + 4);
inline bool NdTaaFullVSharedFits(uint32_t max_shared_bytes) { return max_shared_bytes >= kNdTaaFvSharedBytes; }

// ---- push flags the variant reads (today's module ignores them: it tests 1, 2, 8, 16, 32 only) ---------------------
// 64: the depth's logical size is the eye image's size: today's mapping min(ivec2((q + 0.5) * ds / size), ds - 1) is q
//     for every q (the 0.5 margin dwarfs any rounding of ds / size), so V1 uses q;
// 128: and the depth image's PHYSICAL extent is that size too: a gather's clamp-to-edge is today's clamp (V2);
// 256: the history-depth image is the eye image's size (V2's history-depth gather).
inline constexpr uint32_t kNdTaaFlagVDepthEq = 64;
inline constexpr uint32_t kNdTaaFlagVDepthGather = 128;
inline constexpr uint32_t kNdTaaFlagVHistDepthGather = 256;
inline uint32_t NdTaaFullVFlags(uint32_t w, uint32_t h, uint32_t depth_w, uint32_t depth_h, uint32_t depth_phys_w,
                                uint32_t depth_phys_h, uint32_t hd_w, uint32_t hd_h) {
  uint32_t f = 0;
  if (depth_w == w && depth_h == h) {
    f |= kNdTaaFlagVDepthEq;
    if (depth_phys_w == w && depth_phys_h == h) f |= kNdTaaFlagVDepthGather;
  }
  if (hd_w == w && hd_h == h) f |= kNdTaaFlagVHistDepthGather;
  return f;
}

// ---- the frame's plan ----------------------------------------------------------------------------------------------
// Refusals of the variant (the frame then runs today's module) and of the oracle (the frame runs without it).
enum : uint32_t {
  kNdTaaFvRDiag = 0,  // a diag frame (counters / ceiling / control of the earlier version): the diag module runs, no variant / oracle
  kNdTaaFvRCur,       // V1+ needs gta4_quest_taa_cur_scene (the Gaussian is compiled out)
  kNdTaaFvRGpu,       // the module / pipeline / sets could not be created (fail closed: today's module)
  kNdTaaFvRShared,    // the device's maxComputeSharedMemorySize is below kNdTaaFvSharedBytes
  // V6 (256) only:
  kNdTaaFvRFragScope,  // a scope of its own would take something meant for the game's next scope or be dropped: a
                       // pending one-shot post-VRS hint, an armed N0 ceiling guard (NFG) or the latched xr_hgate (the
                       // TAA DIRECT rule)
  kNdTaaFvRFragFmt,    // RGBA16F or R32F without COLOR_ATTACHMENT (optimal tiling) on this device
  kNdTaaFvRFragImg,    // the FULL images are not of the class V6 needs yet (created without COLOR_ATTACHMENT): the
                       // class switch releases and re-creates them (gta4_quest_taa_full_img, NdTaaFullImgClass)
  kNdTaaFvRFragOff,    // a V6 scope failed once (the stereo layer's taint guard / a post rate map): off for the launch
  // Section 13 S8 (512): the frame runs the same mask WITHOUT 512 (fail closed per bit)
  kNdTaaFvRS8Fmt,      // the eye target is not R8G8B8A8_UNORM (TAIL off; every whole-eye frame is RGBA16F)
  kNdTaaFvRS8Sharpen,  // gta4_quest_taa 2 (SH read-modify-writes the RGBA16F display)
  kNdTaaFvRS8Debug,    // the TAA debug views (pure TAA / raw history)
  kNdTaaFvRS8Rule,     // the S8 probe has not finished or found no exact rule (refused for the launch)
  kNdTaaFvRS8Img,      // the RGBA8 apply image or its twin is missing / of another size
  // Section 13.B ZW (1024): the frame runs the same mask WITHOUT 1024 (fail closed per bit)
  kNdTaaFvRZwSubgroup,  // no subgroup BASIC | VOTE | ARITHMETIC in the compute stage (refused for the launch)
  kNdTaaFvRZwWave,      // the ZW pipeline's wave size (VK_KHR_pipeline_executable_properties) is known and not 64
  kNdTaaFvRZwQuality,   // ZW is shadow-only (kNdTaaFvShadowOnly; not exact on the target): every non-oracle
                        // frame of a ZW mask runs the mask without 1024
  kNdTaaFvRCount
};
inline constexpr const char* kNdTaaFvRNames[kNdTaaFvRCount] = {
    "diag",     "cur_scene",  "gpu",      "shared_limit", "frag_scope", "frag_fmt",    "frag_img", "frag_off",
    "s8_fmt",   "s8_sharpen", "s8_debug", "s8_rule",      "s8_img",     "zw_subgroup", "zw_wave",  "zw_quality"};
enum : uint32_t {
  kNdTaaFoRLegacy = 0,  // the legacy FULL trip latch (gta4_quest_taa_full_trip 1) has no slow-rule exemption
  kNdTaaFoRDiag,        // a diag frame
  kNdTaaFoRGpu,         // shadow images / result buffer / compare pipeline / the run's pipeline not created
  kNdTaaFoRVariant,     // the mask asks for a variant that is refused this frame (cur_scene off; V6: frag_scope /
                        // frag_fmt / frag_off): no oracle, so a PASS always means the REQUESTED variant was compared
  kNdTaaFoRShadow,      // V6: the shadow set exists with the other usage (it is released and re-created; a few frames)
  // Section 13: an oracle-due frame whose S8 bit is refused runs no oracle (never a false PASS for the S8 key):
  kNdTaaFoRS8Whole,  // s8_fmt (the whole-eye frames: expected about every 32nd frame, the ONLY entry on a valid lap)
  kNdTaaFoRS8,       // any other S8 refusal (sharpen / debug / rule / img)
  kNdTaaFoRZw,       // section 13.B: the ZW bit is refused (zw_subgroup / zw_wave) and S8 is not
  kNdTaaFoRCount
};
inline constexpr const char* kNdTaaFoRNames[kNdTaaFoRCount] = {"legacy_guard", "diag",     "gpu",        "variant",
                                                               "shadow_usage", "s8_whole", "s8_refused", "zw_refused"};

struct NdTaaFullVPlan {
  uint32_t run = 0;              // the normalized mask the frame's real dispatch runs (0 = today's module)
  bool oracle = false;           // O-FULL this frame
  uint32_t oracle_key = 0;       // the shadow run: 0 = today's module (self-check), else a pipeline key (mask | neg)
  uint32_t refuse = kNdTaaFvRCount;         // why the variant did not run (kNdTaaFvRCount = it ran or none asked)
  uint32_t oracle_refuse = kNdTaaFoRCount;  // why a due oracle did not run
};
// mask / neg: the cvars (props); diag: the diag module runs this frame; cur_scene: gta4_quest_taa_cur_scene;
// oracle_due: NdTaaFullOracleFrame; legacy: gta4_quest_taa_full_trip 1. On an oracle frame the REAL images get today's
// module (the shown picture and the history are today's; the variant only fills the shadow set), so `run` is 0 there.
inline NdTaaFullVPlan NdTaaFullVPlanFrame(uint32_t mask, bool neg, bool diag, bool cur_scene, bool oracle_due,
                                          bool legacy) {
  NdTaaFullVPlan p;
  uint32_t n = NdTaaFullVNormalize(mask);
  if (diag) {
    if (n) p.refuse = kNdTaaFvRDiag;
    if (oracle_due) p.oracle_refuse = kNdTaaFoRDiag;
    return p;
  }
  if ((n & kNdTaaFvV1) && !cur_scene) {
    p.refuse = kNdTaaFvRCur;
    n = 0;
  }
  if (oracle_due) {
    if (p.refuse < kNdTaaFvRCount) {  // (the requested variant cannot run: comparing today's module would say PASS)
      p.oracle_refuse = kNdTaaFoRVariant;
    } else if (legacy) {
      p.oracle_refuse = kNdTaaFoRLegacy;
    } else {
      p.oracle = true;
      // (the negative control needs the variant module: with no variant it perturbs the control)
      const uint32_t shadow = neg && !n ? kNdTaaFvControl : n;
      p.oracle_key = shadow | (neg ? kNdTaaFvNeg : 0u);
      return p;  // (run 0: the real images get today's module)
    }
  }
  p.run = n;
  return p;
}
// Section 13: the per-frame inputs of the S8 bit (and, later, ZW's). target_rgba8: the eye target is R8G8B8A8_UNORM;
// sharpen: gta4_quest_taa 2; debug: a TAA debug view; s8_rule: the probe's verdict (0 not finished, 1 a rule, 2 none);
// s8_img: the RGBA8 apply image and its twin exist at the eye size; neg2: gta4_quest_taa_full_oracle_neg2; zw_refuse:
// the launch's ZW refusal (kNdTaaFvRZwSubgroup / kNdTaaFvRZwWave; kNdTaaFvRCount = none).
struct NdTaaFvXIn {
  bool target_rgba8 = true, sharpen = false, debug = false;
  uint32_t s8_rule = 1;
  bool s8_img = true, neg2 = false;
  uint32_t zw_refuse = kNdTaaFvRCount;
};
inline constexpr uint32_t kNdTaaS8RulePending = 0, kNdTaaS8RuleOk = 1, kNdTaaS8RuleNone = 2;
inline uint32_t NdTaaFullS8Refuse(const NdTaaFvXIn& in) {
  if (!in.target_rgba8) return kNdTaaFvRS8Fmt;
  if (in.sharpen) return kNdTaaFvRS8Sharpen;
  if (in.debug) return kNdTaaFvRS8Debug;
  if (in.s8_rule != kNdTaaS8RuleOk) return kNdTaaFvRS8Rule;
  if (!in.s8_img) return kNdTaaFvRS8Img;
  return kNdTaaFvRCount;
}
// The plan with the section-13 bits: a refused S8 bit runs the normalized mask without 512 that frame, a refused ZW bit
// the normalized mask without 1024 (both refused: without both); the frame counts ONE refusal, the S8 one first; an oracle-due
// frame then runs no oracle (s8_whole for the format, s8_refused for another S8 refusal, zw_refused when only ZW is
// refused). Every refusal of the plain planner (diag, cur_scene, legacy) keeps its own precedence. neg2 joins the oracle
// key only for an S8 / ZW key. For a mask without 512 / 1024 the result is NdTaaFullVPlanFrame's.
// Follow-up: a shadow-only bit (kNdTaaFvShadowOnly = ZW) is never in `run`. A frame whose run would carry it runs the
// normalized mask without it (1059 -> 35, 1571 -> 547), refused zw_quality unless an earlier refusal (diag, cur_scene,
// S8, zw_subgroup / zw_wave) is counted; an oracle frame keeps it in oracle_key (the real images get today's module
// there, the shadow set the requested ZW key).
inline NdTaaFullVPlan NdTaaFullVPlanFrameX(uint32_t mask, bool neg, bool diag, bool cur_scene, bool oracle_due,
                                           bool legacy, const NdTaaFvXIn& x) {
  const NdTaaFullVPlan base = NdTaaFullVPlanFrame(mask, neg, diag, cur_scene, oracle_due, legacy);
  const uint32_t n = NdTaaFullVNormalize(mask);
  if (!(n & kNdTaaFvNewBits) || base.refuse < kNdTaaFvRCount) return base;
  // (the fallback is the NORMALIZED mask without the refused bit - 1087 refused ZW runs 35, the base of its key 1059,
  // not 63's shared + early; a refused bit never runs another variant than its key's)
  uint32_t m = n, why = kNdTaaFvRCount;
  if (NdTaaFullVS8(n)) {
    const uint32_t w = NdTaaFullS8Refuse(x);
    if (w < kNdTaaFvRCount) {
      m &= ~kNdTaaFvS8;
      why = w;
    }
  }
  if (NdTaaFullVZw(n) && x.zw_refuse < kNdTaaFvRCount) {
    m &= ~kNdTaaFvZw;
    if (why == kNdTaaFvRCount) why = x.zw_refuse;
  }
  if (why < kNdTaaFvRCount) {
    // (F1: an S8 refusal with ZW allowed by the device still never runs ZW on the real images)
    NdTaaFullVPlan p = NdTaaFullVPlanFrame(m & ~kNdTaaFvShadowOnly, neg, diag, cur_scene, false, legacy);
    if (p.refuse == kNdTaaFvRCount) p.refuse = why;
    if (oracle_due) {
      const bool zw_why = why == kNdTaaFvRZwSubgroup || why == kNdTaaFvRZwWave;
      p.oracle_refuse = why == kNdTaaFvRS8Fmt ? kNdTaaFoRS8Whole : zw_why ? kNdTaaFoRZw : kNdTaaFoRS8;
    }
    return p;
  }
  NdTaaFullVPlan p = base;
  if (p.run & kNdTaaFvShadowOnly) {
    // F1: not an oracle frame (an oracle frame's run is 0) - the oracle off, not due, or refused (legacy guard): the
    // real images run the normalized mask without the shadow-only bit; the oracle refusal (if any) is kept
    const uint32_t oref = p.oracle_refuse;
    p = NdTaaFullVPlanFrame(n & ~kNdTaaFvShadowOnly, neg, diag, cur_scene, false, legacy);
    if (p.refuse == kNdTaaFvRCount) p.refuse = kNdTaaFvRZwQuality;
    p.oracle_refuse = oref;
    return p;
  }
  if (p.oracle && x.neg2 && (p.oracle_key & kNdTaaFvNewBits)) p.oracle_key |= kNdTaaFvNeg2;
  return p;
}
// The oracle's period: gta4_quest_taa_full_oracle N, an even N raised to N + 1. The whole-eye frames (the stereo tape's
// eye windows are refreshed every eye_window_refresh = 32nd frame: no cheap path, the full path over the other eye's
// strip against history n 0 / depth 0) run on another counter with a fixed, arbitrary offset to TAA's frame counter;
// a period that divides 32 could sample none of them in a whole launch. An odd period is coprime with 32 (and with
// every power of two), so the samples walk across every phase of that schedule. (The refresh is a
// prop: an odd refresh may share another factor with the period; the default 32 and every power of two are covered.)
inline uint32_t NdTaaFullOracleEvery(uint32_t every) { return every ? (every | 1u) : 0u; }
// the TRANSFER check of a real S8 frame. An oracle frame runs today's chain on the real images (O-TGT compares the
// target with the S8 shadow S'), so it never executes the S8 transfer itself. The frame right after each oracle frame
// (period >= 3: frame % n == 1) - when it is a real S8 frame - compares the eye target after the copy / blit with S
// (the right eye: its twin) over the rectangle (nd_taa_tgt_oracle.comp, binding 1 = S): the rectangle, the twin copy
// and the copy / blit are proven in place, per eye. Never on a period of 1 (every frame an oracle frame).
inline bool NdTaaFullXferFrame(uint64_t frame, uint32_t every) {
  const uint32_t n = NdTaaFullOracleEvery(every);
  return n >= 3 && frame % n == 1;
}
inline bool NdTaaFullOracleFrame(uint64_t frame, uint32_t every) {
  const uint32_t n = NdTaaFullOracleEvery(every);
  return n != 0 && frame % n == 0;
}
// The guard's kind of a FULL sample (nd_taa_logic.h NdTaaFullGuard::Note): kNdTaaFgSampleCounted, kNdTaaFgSampleExempt
// (the warm-up / gap / new images: the run of slow samples restarts) or kNdTaaFgSampleSkip (an O-FULL frame: two
// resolves + the compare). A skipped sample neither counts nor resets the run, so with the oracle every 1..3 frames the
// slow rule still sees the variant frames in between in a row (an exempt oracle sample reset the run, and every <= 3
// made the slow trip unreachable). Every sample, a skipped one too, meets the hard limit and the hang rule.
inline uint8_t NdTaaFullSampleKind(bool record_exempt, bool oracle) {
  return record_exempt ? uint8_t(kNdTaaFgSampleExempt)
                       : oracle ? uint8_t(kNdTaaFgSampleSkip) : uint8_t(kNdTaaFgSampleCounted);
}
// Keep the oracle's shadow set (~82 MiB at the Quest 3 eye size) only while an oracle can run: the oracle on, FULL the
// selected family, the guard (the legacy latch refuses the oracle every frame) and not blocked by it (a cool-off, a
// parked re-arm, a fault, a hang). Else it is released kTaaReleaseAfterOff frames later.
inline bool NdTaaFullOracleKeepShadow(uint32_t every, bool family_full, bool legacy, bool guard_blocked) {
  return every != 0 && family_full && !legacy && !guard_blocked;
}

// A readable name: "today", "ctl/plain", "v1+gather+shs+shd+early+8x8/precise", V6 "v1+gather+early+frag/plain",
// "ctl+frag/plain" (+ "+neg").
inline std::string NdTaaFullVName(uint32_t key) {
  const uint32_t n = key & kNdTaaFvMax;
  if (!n) return (key & kNdTaaFvNeg) ? "today+neg" : "today";
  std::string s;
  if (n & kNdTaaFvControl) {
    s = "ctl";
  } else {
    static constexpr const char* kNames[6] = {"v1", "gather", "shs", "shd", "early", "8x8"};
    for (uint32_t b = 0; b < 6; ++b)
      if (n & (1u << b)) s += (s.empty() ? "" : "+") + std::string(kNames[b]);
  }
  if (n & kNdTaaFvFrag) s += "+frag";
  if (n & kNdTaaFvS8) s += "+s8";
  if (n & kNdTaaFvZw) s += "+zw";
  s += (n & kNdTaaFvPrecise) ? "/precise" : "/plain";
  if (key & kNdTaaFvNeg) s += "+neg";
  if (key & kNdTaaFvNeg2) s += "+neg2";
  return s;
}

// ---- O-FULL result words (nd_taa_full_oracle.comp) ---------------------------------------------------------------
enum : uint32_t {
  kNdTaaOwDiff = 0,     // [region * 3 + plane]: 0..2 own window, 3..5 strip (planes: display, history, history depth)
  kNdTaaOwMax = 6,      // 6..11 the same layout: the largest |difference| as float bits
  kNdTaaOwPx = 12,      // 12 own, 13 strip: texels compared
  kNdTaaOwFirst = 14,   // ~((y << 16) | x) of the first differing own texel (0 = none)
  kNdTaaOwMagic = 15,   // kNdTaaOwRan: the pass ran
  kNdTaaOwWords = 16
};
inline constexpr uint32_t kNdTaaOwRan = 0x0FAC1Eu;
inline const char* const kNdTaaOwPlanes[3] = {"disp", "hist", "hdepth"};
// The byte stride between two eyes' / slots' result blocks (16 words rounded up to the storage-buffer offset alignment).
inline uint32_t NdTaaOracleStride(uint64_t min_align) {
  const uint64_t need = kNdTaaOwWords * 4u, a = std::max<uint64_t>(min_align, 4u);
  return uint32_t((need + a - 1) / a * a);
}
// The shadow set of the oracle: display, history (RGBA16F) and history depth (R32F), 2 layers (layer = eye; 2-layer
// images are never eye images, so the stereo layer does not mirror them): w * h * 2 * (8 + 8 + 4) bytes.
inline uint64_t NdTaaOracleShadowBytes(uint32_t w, uint32_t h) { return uint64_t(w) * h * 2u * (8u + 8u + 4u); }

inline float NdTaaBitsFloat(uint32_t b) {
  float f;
  static_assert(sizeof f == 4, "float");
  std::memcpy(&f, &b, 4);
  return f;
}
// The flags that mark a sample whose variant ran every exact shortcut (V1 integer depth taps, V2 gathers).
inline constexpr uint32_t kNdTaaFlagVAll = kNdTaaFlagVDepthEq | kNdTaaFlagVDepthGather | kNdTaaFlagVHistDepthGather;
struct NdTaaOracleSample {
  bool ran = false;
  uint32_t diff[2][3] = {};  // [own, strip][display, history, history depth]
  float max[2][3] = {};
  uint32_t px[2] = {};
  bool has_first = false;
  uint32_t first_x = 0, first_y = 0;
  // set by the reader: the texels the compare must have covered (NdTaaOracleExtent; 0 = not checked), and what the
  // sampled frame exercised - the variant's push flags, this eye reset (no reprojection, no history taps), a whole-eye
  // frame (no eye windows: no cheap path, the full path over the other eye's strip)
  uint64_t expect_px = 0;
  uint32_t vflags = 0;
  bool reset = false, whole = false;
  // The compare ran over a non-empty extent (exactly expect_px texels when set).
  bool Covered() const {
    const uint64_t n = uint64_t(px[0]) + px[1];
    return n > 0 && (expect_px == 0 || n == expect_px);
  }
  // PASS = it ran, covered the extent and found no differing texel in any plane of either region.
  bool Pass() const {
    if (!ran || !Covered()) return false;
    for (const auto& r : diff)
      for (uint32_t d : r)
        if (d) return false;
    return true;
  }
  // The sample ran the variant's exact shortcuts on reprojected pixels (the recipe counts these).
  bool Shortcuts() const { return (vflags & kNdTaaFlagVAll) == kNdTaaFlagVAll && !reset; }
  uint64_t Diffs() const {
    uint64_t t = 0;
    for (const auto& r : diff)
      for (uint32_t d : r) t += d;
    return t;
  }
  float MaxAll() const {
    float m = 0.0f;
    for (const auto& r : max)
      for (float v : r) m = std::max(m, v);
    return m;
  }
};
inline NdTaaOracleSample NdTaaOracleParse(const uint32_t w[kNdTaaOwWords], uint64_t expect_px = 0) {
  NdTaaOracleSample s;
  s.expect_px = expect_px;
  s.ran = w[kNdTaaOwMagic] == kNdTaaOwRan;
  for (uint32_t r = 0; r < 2; ++r)
    for (uint32_t k = 0; k < 3; ++k) {
      s.diff[r][k] = w[kNdTaaOwDiff + r * 3 + k];
      s.max[r][k] = NdTaaBitsFloat(w[kNdTaaOwMax + r * 3 + k]);
    }
  s.px[0] = w[kNdTaaOwPx];
  s.px[1] = w[kNdTaaOwPx + 1];
  if (w[kNdTaaOwFirst]) {
    const uint32_t key = ~w[kNdTaaOwFirst];
    s.has_first = true;
    s.first_x = key & 0xFFFFu;
    s.first_y = key >> 16;
  }
  return s;
}
// Per 5 s window / per launch.
struct NdTaaOracleTotals {
  uint64_t samples = 0, pass = 0, fail = 0, lost = 0;  // (eye samples; lost = the compare did not run / not read)
  // of the samples that ran: the shortcuts ran on reprojected pixels (flags 448, no reset), whole-eye frames, resets
  uint64_t shortcut = 0, whole = 0, reset = 0;
  uint64_t diff[2][3] = {};
  float max = 0.0f;
  void Add(const NdTaaOracleSample& s) {
    if (!s.ran) {
      ++lost;
      return;
    }
    ++samples;
    (s.Pass() ? pass : fail) += 1;
    shortcut += s.Shortcuts() ? 1u : 0u;
    whole += s.whole ? 1u : 0u;
    reset += s.reset ? 1u : 0u;
    for (uint32_t r = 0; r < 2; ++r)
      for (uint32_t k = 0; k < 3; ++k) diff[r][k] += s.diff[r][k];
    max = std::max(max, s.MaxAll());
  }
};

// ---- V6: the FULL resolve as a fragment pass (bit 256) ----------------------
// Why a V6 frame does not run (kNdTaaFvRCount = it runs). fmt_ok: RGBA16F and R32F are colour attachments here;
// post_hint / nfg / hgate: the scope rule (a scope of its own would take the game's one-shot post-VRS hint, be dropped
// by an armed N0 ceiling guard or be cut by the latched xr_hgate); off: a V6 scope failed earlier this launch;
// img_ok: the real images carry COLOR_ATTACHMENT (class >= 1; the oracle's shadow set has its own usage, so `real`
// false skips this test).
struct NdTaaFragIn {
  bool fmt_ok = false, post_hint = false, nfg = false, hgate = false, off = false, img_ok = false, real = true;
};
inline uint32_t NdTaaFullFragRefuse(const NdTaaFragIn& in) {
  if (in.off) return kNdTaaFvRFragOff;
  if (!in.fmt_ok) return kNdTaaFvRFragFmt;
  if (in.post_hint || in.nfg || in.hgate) return kNdTaaFvRFragScope;
  if (in.real && !in.img_ok) return kNdTaaFvRFragImg;
  return kNdTaaFvRCount;
}

// gta4_quest_taa_full_img (debug.gta4.taa_full_img): the usage class of the FULL images (history, history depth,
// display). 0 = today's (history SAMPLED | STORAGE | TRANSFER_DST, display STORAGE | TRANSFER_SRC); 1 = plus
// COLOR_ATTACHMENT (V6 can draw into them; today's module, the diag module, SH and the oracle still work); 2 = no
// STORAGE on any of the three (research: whether the driver compresses colour attachments it cannot see stored -
// a hypothesis). Class 0 while neither V6 is asked nor the cvar set: the default creates today's images.
inline constexpr uint32_t kNdTaaFullImgMax = 2;
struct NdTaaFullImgIn {
  uint32_t cvar = 0;        // gta4_quest_taa_full_img (0 auto, 1, 2)
  bool frag = false;        // the normalized mask has 256
  bool fmt_ok = true;       // NdTaaFragIn::fmt_ok (no COLOR_ATTACHMENT format support: class 0 only)
  bool pipe_ready = false;  // the V6 pipeline of the mask exists (class 2 has no compute fallback)
  bool sharpen = false;     // the SH mode (SH stores into the display)
  uint32_t stats_every = 0, ceil = 0, oracle_every = 0;  // the diag module / ceilings, O-FULL (all need STORAGE)
};
// The class the images must have this frame; *held = class 2 was asked but a condition kept class 1.
inline uint32_t NdTaaFullImgClass(const NdTaaFullImgIn& in, bool* held = nullptr) {
  if (held) *held = false;
  if (!in.fmt_ok) return 0;
  if (in.cvar >= 2) {
    if (in.frag && in.pipe_ready && !in.sharpen && !in.stats_every && !in.ceil && !in.oracle_every) return 2;
    if (held) *held = true;
    return 1;
  }
  return (in.cvar == 1 || in.frag) ? 1u : 0u;
}
// The usage flags of each class (VkImageUsageFlagBits values: TRANSFER_SRC 1, TRANSFER_DST 2, SAMPLED 4, STORAGE 8,
// COLOR_ATTACHMENT 16; nd_taa.inc static_asserts them). Class 0 = today's flags exactly.
inline constexpr uint32_t kNdTaaUsageTransferSrc = 1, kNdTaaUsageTransferDst = 2, kNdTaaUsageSampled = 4,
                          kNdTaaUsageStorage = 8, kNdTaaUsageColor = 16;
inline uint32_t NdTaaFullHistUsage(uint32_t cls) {
  return kNdTaaUsageSampled | kNdTaaUsageTransferDst | (cls < 2 ? kNdTaaUsageStorage : 0u) |
         (cls ? kNdTaaUsageColor : 0u);
}
inline uint32_t NdTaaFullDisplayUsage(uint32_t cls) {
  return kNdTaaUsageTransferSrc | (cls < 2 ? kNdTaaUsageStorage : 0u) | (cls ? kNdTaaUsageColor : 0u);
}

// gta4_quest_taa_full_frag_opt (debug.gta4.taa_full_frag_opt), bits: 1 = history / history depth loadOp DONT_CARE also
// when the area is not the whole image (the render area bounds the load / store ops by the Vulkan spec; the
// frag-out probe checks it on the device); 2 = every attachment in GENERAL instead of COLOR_ATTACHMENT_OPTIMAL.
inline constexpr uint32_t kNdTaaFragOptDontCare = 1, kNdTaaFragOptGeneral = 2, kNdTaaFragOptMax = 3;
// The history / history-depth loadOp: DONT_CARE when the area is the whole image (every texel is drawn) or with opt
// bit 1; else LOAD (the texels outside the area keep their contents - the next frame's taps read them). The display is
// always DONT_CARE: nothing outside the area is ever read (the blit and SH read the rectangle; O-FULL the area).
inline bool NdTaaFullFragHistDontCare(uint32_t x0, uint32_t y0, const NdTaaOracleExt& area, uint32_t width,
                                      uint32_t height, uint32_t opt) {
  const bool whole = x0 == 0 && y0 == 0 && area.w == width && area.h == height;
  return whole || (opt & kNdTaaFragOptDontCare) != 0;
}

// The O-FULL "outside untouched" probe of a V6 key (nd_taa_full_frag_out.comp): the shadow layer is cleared to these
// markers (exact in half; negative: no TAA output is negative - every plane is clamped / max'ed at >= 0), then drawn.
inline constexpr float kNdTaaFragMarkRgba[4] = {-3.5f, -7.25f, -0.625f, -11.0f};
inline constexpr float kNdTaaFragMarkDepth = -5.375f;
enum : uint32_t {
  kNdTaaFoWOut = 0,     // 0..2 texels outside the area whose display / history / history depth is not the marker
  kNdTaaFoWOutPx = 3,   // texels outside the area checked
  kNdTaaFoWInMark = 4,  // texels inside the area with the marker left in some plane (the draw missed them)
  kNdTaaFoWMagic = 5,   // kNdTaaFoWRan: the pass ran
  kNdTaaFoWWords = 8
};
inline constexpr uint32_t kNdTaaFoWRan = 0x00F4A6u;
// The frag-out blocks follow O-FULL's four in the result buffer: block 4 + slot * 2 + eye (NdTaaOracleStride each);
// section 13's O-TGT blocks follow them: block 8 + slot * 2 + eye.
// Section 13.B: blocks 12 + slot * 2 + eye hold the ZW wave counters (kNdTaaZc*; the ZW modules' binding 8).
inline constexpr uint32_t kNdTaaFoWBlockBase = 4, kNdTaaTwBlockBase = 8, kNdTaaZcBlockBase = 12, kNdTaaOracleBlocks = 16;
struct NdTaaFragOutSample {
  bool ran = false;
  uint32_t out[3] = {};
  uint32_t out_px = 0, in_mark = 0;
  uint64_t expect_out_px = 0;  // the layer's texels minus the area's (0 = not checked)
  // PASS: it ran over exactly the texels outside the area (none: an area = the image passes with 0), every one still
  // the marker in all three planes, and no texel inside the area kept the marker.
  bool Pass() const {
    if (!ran || uint64_t(out_px) != expect_out_px) return false;
    return !out[0] && !out[1] && !out[2] && !in_mark;
  }
};
inline NdTaaFragOutSample NdTaaFragOutParse(const uint32_t w[kNdTaaFoWWords], uint64_t expect_out_px) {
  NdTaaFragOutSample s;
  s.ran = w[kNdTaaFoWMagic] == kNdTaaFoWRan;
  for (uint32_t k = 0; k < 3; ++k) s.out[k] = w[kNdTaaFoWOut + k];
  s.out_px = w[kNdTaaFoWOutPx];
  s.in_mark = w[kNdTaaFoWInMark];
  s.expect_out_px = expect_out_px;
  return s;
}
inline uint64_t NdTaaFragOutExpect(uint32_t width, uint32_t height, const NdTaaOracleExt& area) {
  return uint64_t(width) * height - area.Texels();
}

// ==== Section 13.A: S8 "direct eye target" (bit 512) ================================================================
// Today's eye-target code of a display value x (per channel, alpha included) is B(R(x)): R = the RGBA16F imageStore's
// fp32 -> half rounding, B = the display -> target blit's half -> unorm8 map. The S8 module computes Rule(x) with integer
// bit operations (NdTaaS8HalfBits, then a closed form or the measured table) and stores (code + 0.25) / 255 into an
// RGBA8 image, then the rectangle is copied raw into the target. The rule is accepted per launch only by the S8 probe
// (nd_taa_s8_probe.comp + the transfer tables; NdTaaS8Classify) and proved per frame by O-TGT.
enum : uint32_t { kNdTaaS8HalfRtz = 0, kNdTaaS8HalfRne = 1, kNdTaaS8HalfRna = 2, kNdTaaS8HalfRules = 3 };
enum : uint32_t {
  kNdTaaS8UNearest = 0,   // floor(clamp(v, 0, 1) * 255 + 0.5)
  kNdTaaS8UFloor255 = 1,  // floor(clamp(v, 0, 1) * 255)
  kNdTaaS8UFloor256 = 2,  // min(floor(clamp(v, 0, 1) * 256), 255)
  kNdTaaS8ULut = 3,       // the measured table of all 65536 half patterns (binding 7)
  kNdTaaS8URules = 4
};
inline constexpr const char* kNdTaaS8HalfNames[kNdTaaS8HalfRules] = {"rtz", "rne", "rna"};
inline constexpr const char* kNdTaaS8UNames[kNdTaaS8URules] = {"nearest", "floor255", "floor256", "table"};
// The other half rule (the S8 second negative control, key bit 4096: the shadow run converts with it).
inline uint32_t NdTaaS8OtherHalf(uint32_t rule) { return rule == kNdTaaS8HalfRtz ? kNdTaaS8HalfRne : kNdTaaS8HalfRtz; }

// fp32 bits -> half bits under `rule` (the shader's S8HalfBits, operation for operation). NaN -> a quiet NaN with the
// top mantissa bits; overflow -> inf (rne / rna) or the largest finite half (rtz); subnormal halves rounded by the rule.
inline uint32_t NdTaaS8HalfBits(uint32_t u, uint32_t rule) {
  const uint32_t sign = (u >> 16) & 0x8000u;
  const uint32_t a = u & 0x7FFFFFFFu;
  if (a > 0x7F800000u) return sign | 0x7E00u | ((a >> 13) & 0x3FFu);  // NaN
  if (a == 0x7F800000u) return sign | 0x7C00u;                         // inf
  const int e = int(a >> 23) - 112;                                     // the half's biased exponent
  if (e >= 31) return sign | (rule == kNdTaaS8HalfRtz ? 0x7BFFu : 0x7C00u);
  uint32_t q, r, half, shift;
  if (e <= 0) {  // a half subnormal (or zero): the 24-bit significand shifted right by 14 - e
    shift = uint32_t(14 - e);
    if (shift > 24u) return sign;  // (below 2^-25: every rule gives 0)
    const uint32_t m = (a & 0x7FFFFFu) | (a >= 0x00800000u ? 0x800000u : 0u);
    q = m >> shift;
    r = m & ((1u << shift) - 1u);
    half = 1u << (shift - 1u);
  } else {
    q = (uint32_t(e) << 10) | ((a >> 13) & 0x3FFu);
    r = a & 0x1FFFu;
    half = 0x1000u;
  }
  if (rule == kNdTaaS8HalfRne) {
    if (r > half || (r == half && (q & 1u))) ++q;
  } else if (rule == kNdTaaS8HalfRna) {
    if (r >= half) ++q;
  }
  return sign | q;  // (a carry into the exponent is the right encoding; rne / rna may reach 0x7C00 = inf)
}
inline float NdTaaS8HalfToFloat(uint32_t h) {
  const uint32_t sign = (h & 0x8000u) << 16, e = (h >> 10) & 0x1Fu, m = h & 0x3FFu;
  uint32_t x;
  if (e == 0) {
    if (!m) {
      x = sign;
    } else {  // m * 2^-24: exact in fp32
      float f = float(m) * (1.0f / 16777216.0f);
      std::memcpy(&x, &f, 4);
      x |= sign;
    }
  } else if (e == 31) {
    x = sign | 0x7F800000u | (m << 13);
  } else {
    x = sign | ((e + 112u) << 23) | (m << 13);
  }
  return NdTaaBitsFloat(x);
}
// half bits -> unorm8 code under a closed form (the shader's S8Unorm): negative / -0 / NaN -> 0, +inf -> 255. Exact in
// fp32 (a half has <= 11 significant bits, x 255 <= 19 bits, + 0.5 fits 24 bits; no tie: (2k + 1) / 510 is not dyadic).
inline uint32_t NdTaaS8UnormClosed(uint32_t h, uint32_t rule) {
  if ((h & 0x8000u) || (h & 0x7FFFu) > 0x7C00u) return 0u;
  const float v = std::min(NdTaaS8HalfToFloat(h), 1.0f);
  if (rule == kNdTaaS8UFloor255) return uint32_t(std::floor(v * 255.0f));
  if (rule == kNdTaaS8UFloor256) return std::min(uint32_t(std::floor(v * 256.0f)), 255u);
  return uint32_t(std::floor(v * 255.0f + 0.5f));
}
// The full conversion of one fp32 channel value (the shader's S8Code): lut = the 65536 codes (only for kNdTaaS8ULut).
inline uint32_t NdTaaS8Code(uint32_t fbits, uint32_t half_rule, uint32_t unorm_rule, const uint8_t* lut = nullptr) {
  const uint32_t h = NdTaaS8HalfBits(fbits, half_rule);
  if (unorm_rule == kNdTaaS8ULut) return lut ? lut[h] : 0u;
  return NdTaaS8UnormClosed(h, unorm_rule);
}

// ---- the S8 probe (nd_taa_full_v.inc TaaFullS8Probe; once per launch, lazily when 512 is first asked) -------------
// Phase 1 (one frame): (a) the BLIT TABLE - a 256 x 256 RGBA16F image holding every half pattern in every channel
// (channel c of texel t = pattern (t + c * kNdTaaS8ChanStride) & 0xFFFF; uploaded raw, no conversion) blitted NEAREST
// 1:1 into an RGBA8 image with the eye target's usage at four offsets (position independence); (b) the STORE ROUNDING -
// kNdTaaS8ProbeN structured fp32 values (NdTaaS8ProbeValue) imageStored into a 512 x 512 RGBA16F image, read back raw;
// (c, the chain) that image blitted into a 512 x 512 RGBA8 image with the target's usage: today's chain B(R(x)) per value.
// The host classifies (NdTaaS8Classify): a half rule whose software model gives the chain's code for EVERY value, and a
// unorm form (a closed form equal to the table on all 65536 patterns, else the table itself) - only when the table is
// one function for all channels and offsets. Phase 2 (one frame, with the chosen rule): the probe shader runs the S8
// conversion itself on the same values into an RGBA8 storage image (the apply image's usage), copied raw into one
// target-usage image and blitted (same format, NEAREST) into another; both read back must equal the chain's codes on
// every value (copy: the acceptance; blit: the s8_xfer 1 identity).
inline constexpr uint32_t kNdTaaS8ProbeW = 512, kNdTaaS8ProbeH = 512;
inline constexpr uint32_t kNdTaaS8ProbeN = kNdTaaS8ProbeW * kNdTaaS8ProbeH * 4;  // values (4 channels per texel)
inline constexpr uint32_t kNdTaaS8TableW = 256, kNdTaaS8TableH = 256;            // 65536 texels: every pattern
inline constexpr uint32_t kNdTaaS8ChanStride = 16411;                            // (odd: every channel every pattern)
inline constexpr uint32_t kNdTaaS8TileW = 516, kNdTaaS8TileH = 516;               // the blit-table destination
inline constexpr int32_t kNdTaaS8TileX[4] = {0, 259, 1, 258}, kNdTaaS8TileY[4] = {0, 1, 259, 258};
inline uint32_t NdTaaS8TablePattern(uint32_t texel, uint32_t channel) {
  return (texel + channel * kNdTaaS8ChanStride) & 0xFFFFu;
}
inline uint32_t NdTaaS8Hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7FEB352Du;
  x ^= x >> 15;
  x *= 0x846CA68Bu;
  x ^= x >> 16;
  return x;
}
// The probe's values (fp32 bits), value i = channel i % 4 of texel i / 4 (row-major):
//   [0, 2^19)          every low-13-bit pattern (the bits a half drops) x 64 (exponent, high-10-bit) combinations over
//                      the fp32 exponents 103..127 (half subnormals .. 1.x), positive;
//   [2^19, 2^19+2^18)  pseudo-random: half uniform in [0, 1], half uniform over the bit patterns of [0, 1];
//   [.., N - 8192)     -248..+247 fp32 ulps around (k + 0.5) / 255 and k / 255 for every code k (the thresholds);
//   [N - 8192, N)      negatives, -0, values > 1, 1.0, the largest half, inf (clamping / sign handling);
//                      case 5 alternates +inf / a NaN / a finite value above 65504 (65520 .. 2^127): the shader's NaN /
//                      overflow branches and the table on those patterns, judged END TO END only (NdTaaS8Classify skips
//                      them in half_mis: a device may store an overflow as inf or as 65504).
inline uint32_t NdTaaS8ProbeValue(uint32_t i) {
  if (i < (1u << 19)) {
    const uint32_t low = i & 8191u, combo = i >> 13;  // combo 0..63
    const uint32_t e32 = 103u + combo % 25u;
    const uint32_t high = NdTaaS8Hash(combo * 7919u + 13u) & 1023u;
    return (e32 << 23) | (high << 13) | low;
  }
  if (i < (1u << 19) + (1u << 18)) {
    const uint32_t h = NdTaaS8Hash(i);
    if (i & 1u) {
      const float f = float(h >> 8) * (1.0f / 16777216.0f);  // [0, 1)
      uint32_t b;
      std::memcpy(&b, &f, 4);
      return b;
    }
    return h % 0x3F800001u;  // a bit pattern of [0, 1]
  }
  if (i < kNdTaaS8ProbeN - 8192u) {
    const uint32_t j = i - ((1u << 19) + (1u << 18));  // 0 .. 2^18 - 8193 = 512 blocks of 496 exactly
    const uint32_t off = j % 496u, blk = j / 496u, k = blk & 255u;
    const float t = (blk >> 8) ? float(k) / 255.0f : (float(k) + 0.5f) / 255.0f;
    uint32_t b;
    std::memcpy(&b, &t, 4);
    return (b >= 248u ? b - 248u : 0u) + off;  // (-248 .. +247 ulps; never a sign crossing, never a NaN)
  }
  const uint32_t j = i - (kNdTaaS8ProbeN - 8192u);
  switch (j & 7u) {
    case 0: return 0x80000000u | (NdTaaS8Hash(j) & 0x3FFFFFFFu);  // negative
    case 1: return 0x80000000u;                                    // -0
    case 2: return 0x3F800000u + (NdTaaS8Hash(j) & 0x7FFFFFu);      // (1, 2)
    case 3: return 0x3F800000u;                                    // 1.0
    case 4: return 0x477FE000u;                                    // 65504
    case 5: {                                                       // +inf / NaN / finite > 65504 (13.C)
      const uint32_t k = (j >> 3) % 3u;
      if (k == 0) return 0x7F800000u;
      if (k == 1) return 0x7FC00000u | (NdTaaS8Hash(j) & 0x3FFFFFu) | ((j & 16u) << 27);  // (+-NaN, quiet)
      return 0x477FF000u + (NdTaaS8Hash(j) % (0x7F000000u - 0x477FF000u));          // (65520 .. 2^127)
    }
    case 6: return 0x3F800000u - 1u - (NdTaaS8Hash(j) & 0xFFFu);   // just below 1
    default: return NdTaaS8Hash(j) & 0x007FFFFFu;                  // fp32 subnormals
  }
}

// A finite fp32 value above the largest half (65504): a device may store it as inf or as 65504 whatever its rounding of
// in-range values - judged by the chain's codes only.
inline bool NdTaaS8FiniteOverflow(uint32_t u) {
  const uint32_t a = u & 0x7FFFFFFFu;
  return a > 0x477FE000u && a < 0x7F800000u;
}
// The probe's raw readbacks and the verdict.
struct NdTaaS8ProbeIn {
  const uint8_t* table = nullptr;  // phase 1 (a): kNdTaaS8TileW x kNdTaaS8TileH RGBA8 (row-major, 4 bytes per texel)
  const uint16_t* store = nullptr;  // phase 1 (b): kNdTaaS8ProbeN halves (value i at index i)
  const uint8_t* chain = nullptr;   // phase 1 (c): kNdTaaS8ProbeN codes, today's chain
};
struct NdTaaS8Verdict {
  bool chan_eq = false, pos_eq = false, mono = false;
  uint64_t half_mis[kNdTaaS8HalfRules] = {};  // (b): the stored halves against each software rule (NaN results and
                                              // finite overflows skipped: judged end to end)
  uint64_t e2e_mis[kNdTaaS8HalfRules] = {};   // the chain's codes against table(rule(x)) per rule
  int32_t half = -1;                          // the accepted half rule (-1: none)
  int32_t unorm = -1;                         // the accepted unorm form (-1: none)
  uint32_t idk = 0;       // codes k with B(R(k / 255)) != k under the accepted half rule (today's chain moves them)
  uint32_t codes = 0;     // distinct codes the chain produced (coverage: 256 expected)
  bool ok = false;        // phase 1 accepted (phase 2 still to run)
  uint8_t lut[65536] = {};  // B: tile 0, channel 0 (the table every accepted rule equals)
};
inline uint32_t NdTaaS8TableCode(const uint8_t* table, uint32_t tile, uint32_t texel, uint32_t channel) {
  const uint32_t x = uint32_t(kNdTaaS8TileX[tile]) + texel % kNdTaaS8TableW,
                 y = uint32_t(kNdTaaS8TileY[tile]) + texel / kNdTaaS8TableW;
  return table[(size_t(y) * kNdTaaS8TileW + x) * 4u + channel];
}
// Phase 1's classification (pure; the host test feeds it synthetic devices and mutants).
inline void NdTaaS8Classify(const NdTaaS8ProbeIn& in, NdTaaS8Verdict* v) {
  *v = NdTaaS8Verdict{};
  // (a) the table: tile 0 channel 0 is the reference
  for (uint32_t t = 0; t < 65536u; ++t) v->lut[NdTaaS8TablePattern(t, 0)] = uint8_t(NdTaaS8TableCode(in.table, 0, t, 0));
  v->chan_eq = v->pos_eq = true;
  for (uint32_t tile = 0; tile < 4; ++tile)
    for (uint32_t t = 0; t < 65536u; ++t)
      for (uint32_t c = 0; c < 4; ++c) {
        const uint32_t code = NdTaaS8TableCode(in.table, tile, t, c), want = v->lut[NdTaaS8TablePattern(t, c)];
        if (code == want) continue;
        if (tile == 0) v->chan_eq = false;
        else v->pos_eq = false;
      }
  v->mono = true;
  for (uint32_t h = 1; h <= 0x7C00u; ++h)
    if (v->lut[h] < v->lut[h - 1]) v->mono = false;
  // (b) the store rounding, (c) the chain per rule
  bool seen[256] = {};
  for (uint32_t i = 0; i < kNdTaaS8ProbeN; ++i) {
    const uint32_t x = NdTaaS8ProbeValue(i);
    seen[in.chain[i]] = true;
    for (uint32_t r = 0; r < kNdTaaS8HalfRules; ++r) {
      const uint32_t h = NdTaaS8HalfBits(x, r);
      if ((h & 0x7FFFu) <= 0x7C00u && !NdTaaS8FiniteOverflow(x) && in.store[i] != h) ++v->half_mis[r];
      if (v->lut[h] != in.chain[i]) ++v->e2e_mis[r];
    }
  }
  for (bool s : seen) v->codes += s ? 1u : 0u;
  if (!v->chan_eq || !v->pos_eq) return;
  // a rule is accepted only when it reproduces BOTH the stored halves (every in-range value; no pass on the codes
  // alone - a device whose halves contradict the rule is refused, fail closed) and the chain's codes, and the chain
  // produced all 256 codes (coverage). Monotonicity is reported, not required: the table form reproduces any function
  // exactly.
  if (v->codes != 256u) return;
  for (uint32_t r = 0; r < kNdTaaS8HalfRules && v->half < 0; ++r)
    if (v->e2e_mis[r] == 0 && v->half_mis[r] == 0) v->half = int32_t(r);
  if (v->half < 0) return;
  // the unorm form: a closed form equal to the table on every pattern, else the table
  for (uint32_t u = 0; u < kNdTaaS8ULut && v->unorm < 0; ++u) {
    bool eq = true;
    for (uint32_t h = 0; h < 65536u && eq; ++h) eq = NdTaaS8UnormClosed(h, u) == v->lut[h];
    if (eq) v->unorm = int32_t(u);
  }
  if (v->unorm < 0) v->unorm = int32_t(kNdTaaS8ULut);
  for (uint32_t k = 0; k < 256; ++k) {
    const float f = float(k) / 255.0f;
    uint32_t b;
    std::memcpy(&b, &f, 4);
    if (v->lut[NdTaaS8HalfBits(b, uint32_t(v->half))] != k) ++v->idk;
  }
  v->ok = true;
}
// Phase 2: the device's S8 conversion (copied raw / blitted same-format) against the chain's codes.
struct NdTaaS8Phase2 {
  uint64_t copy_mis = 0, blit_mis = 0;
  bool Ok() const { return copy_mis == 0; }
  bool BlitOk() const { return blit_mis == 0; }
};
inline NdTaaS8Phase2 NdTaaS8Compare(const uint8_t* chain, const uint8_t* copied, const uint8_t* blitted) {
  NdTaaS8Phase2 p;
  for (uint32_t i = 0; i < kNdTaaS8ProbeN; ++i) {
    p.copy_mis += copied[i] != chain[i] ? 1u : 0u;
    p.blit_mis += blitted[i] != chain[i] ? 1u : 0u;
  }
  return p;
}
// The table as the shader's binding 7 reads it: 4 codes per uint, pattern h at byte h & 3 of word h >> 2.
inline void NdTaaS8PackLut(const uint8_t* lut, uint32_t* words) {
  for (uint32_t w = 0; w < 16384u; ++w)
    words[w] = uint32_t(lut[w * 4]) | (uint32_t(lut[w * 4 + 1]) << 8) | (uint32_t(lut[w * 4 + 2]) << 16) |
               (uint32_t(lut[w * 4 + 3]) << 24);
}
inline constexpr uint32_t kNdTaaS8LutBytes = 65536;

// ---- O-TGT (nd_taa_tgt_oracle.comp): the eye target after today's blit vs the S8 shadow run's RGBA8 codes --------
enum : uint32_t {
  kNdTaaTwDiff = 0,   // 0 own window, 1 strip: texels with any channel's code different
  kNdTaaTwMax = 2,    // the largest |code difference| of any channel
  kNdTaaTwPx = 3,     // 3 own, 4 strip: texels compared
  kNdTaaTwFirst = 5,  // ~((y << 16) | x) of the first differing own texel (0 = none)
  kNdTaaTwMagic = 6,  // kNdTaaTwRan
  kNdTaaTwChan = 7,   // channels that differ (all texels, all four channels)
  kNdTaaTwWords = 8
};
inline constexpr uint32_t kNdTaaTwRan = 0x07A6E7u;
struct NdTaaTgtSample {
  bool ran = false;
  uint32_t diff[2] = {}, max = 0, px[2] = {}, chan = 0;
  bool has_first = false;
  uint32_t first_x = 0, first_y = 0;
  uint64_t expect_px = 0;  // the rectangle's texels (the copy / blit area)
  bool reset = false;
  bool Covered() const {
    const uint64_t n = uint64_t(px[0]) + px[1];
    return n > 0 && (expect_px == 0 || n == expect_px);
  }
  bool Pass() const { return ran && Covered() && !diff[0] && !diff[1]; }
};
inline NdTaaTgtSample NdTaaTgtParse(const uint32_t w[kNdTaaTwWords], uint64_t expect_px) {
  NdTaaTgtSample s;
  s.ran = w[kNdTaaTwMagic] == kNdTaaTwRan;
  s.diff[0] = w[kNdTaaTwDiff];
  s.diff[1] = w[kNdTaaTwDiff + 1];
  s.max = w[kNdTaaTwMax];
  s.px[0] = w[kNdTaaTwPx];
  s.px[1] = w[kNdTaaTwPx + 1];
  s.chan = w[kNdTaaTwChan];
  if (w[kNdTaaTwFirst]) {
    const uint32_t key = ~w[kNdTaaTwFirst];
    s.has_first = true;
    s.first_x = key & 0xFFFFu;
    s.first_y = key >> 16;
  }
  s.expect_px = expect_px;
  return s;
}
struct NdTaaTgtTotals {
  uint64_t samples = 0, pass = 0, fail = 0, lost = 0, reset = 0;
  uint32_t max = 0;
  void Add(const NdTaaTgtSample& s) {
    if (!s.ran) {
      ++lost;
      return;
    }
    ++samples;
    (s.Pass() ? pass : fail) += 1;
    reset += s.reset ? 1u : 0u;
    max = std::max(max, s.max);
  }
};

// ---- section 13.B ZW: the zero-weight wave path ----------------------------------------------------------------------
// The device check (VkPhysicalDeviceSubgroupProperties): the compute stage and BASIC | VOTE | ARITHMETIC (the vote is
// subgroupAll; the O-FULL counters use subgroupAdd / subgroupElect). Without them ZW is refused for the launch.
inline constexpr uint32_t kNdTaaZwStageCompute = 0x20;    // VK_SHADER_STAGE_COMPUTE_BIT
inline constexpr uint32_t kNdTaaZwOps = 0x1 | 0x2 | 0x4;  // VK_SUBGROUP_FEATURE_BASIC | VOTE | ARITHMETIC
inline bool NdTaaZwSubgroupOk(uint32_t supported_stages, uint32_t supported_ops) {
  return (supported_stages & kNdTaaZwStageCompute) != 0 && (supported_ops & kNdTaaZwOps) == kNdTaaZwOps;
}
// The wave size the census priced (Adreno 740: 64). pipe_size: the ZW pipeline's "Subgroup Size" statistic
// (VK_KHR_pipeline_executable_properties; 0 = not reported). A reported size other than 64 refuses ZW for the launch
// (zw_wave): exactness does not depend on it (a pixel goes fast only when it votes zw itself), the price does.
inline constexpr uint32_t kNdTaaZwWave = 64;
inline uint32_t NdTaaZwWaveRefuse(uint32_t pipe_size) {
  return (pipe_size != 0 && pipe_size != kNdTaaZwWave) ? uint32_t(kNdTaaFvRZwWave) : uint32_t(kNdTaaFvRCount);
}
// The predicate (nd_taa_full_v.comp ND_TAA_V_ZW, the same expressions): e0 = the history weight is zero before the clip
// (no history tap: reset / pz <= 1e-6 / hp outside the history; the centre tap's alpha 0; occluded), n_new =
// min(1, n_max) is exactly 1 and no debug view reads the raw history / the pure TAA. n_max is today's
// mix(tune.y, tune.z, clamp(speed * tune.w, 0, 1)) with the pixel's speed (0 without a history tap).
inline bool NdTaaZwVote(bool zin, bool occluded, float centre_a, bool debug, float n_max) {
  const bool e0 = !zin || occluded || centre_a == 0.0f;
  const float n_new = std::min(1.0f, n_max);
  return e0 && !debug && n_new == 1.0f && 1.0f / n_new == 1.0f;
}
// The wave counters (binding 8): written only by the O-FULL shadow run (push flag kNdTaaFlagVZwCount), which uses the
// same ZW pipeline as the real frames. One block per (slot, eye); the renderer zeroes the block after reading it.
inline constexpr uint32_t kNdTaaFlagVZwCount = 512;  // (push flag; today's module tests 1, 2, 8, 16, 32 only)
enum : uint32_t {
  kNdTaaZcWaves = 0,      // waves that voted
  kNdTaaZcFastWaves = 1,  // of them on the fast side
  kNdTaaZcLanes = 2,      // pixels that voted (the processed pixels inside the own window)
  kNdTaaZcZwLanes = 3,    // of them zw
  kNdTaaZcFastLanes = 4,  // of them on the fast side
  kNdTaaZcMixed = 5,      // waves with some but not every pixel zw (they take the slow side)
  kNdTaaZcSizes = 6,      // OR of gl_SubgroupSize over the waves
  kNdTaaZcMagic = 7,      // kNdTaaZcRan: the pass ran
  kNdTaaZcFastZin = 8,    // fast pixels whose history tap lands inside the history (the class that rests on mix(h, c, 1)
                          // = c; a fast pixel without the tap has today's hist_y = 0 by construction)
  kNdTaaZcChk = 9,        // the fp32 census: zw pixels with the history tap that ran the slow side (mixed waves)
  kNdTaaZcMis = 10,       // of them: the fast side's recomputed fp32 history / display differs in any bit from today's
  kNdTaaZcNMis = 11,      // of them: already n_new differs (the predicate / the weight, not the mix)
  kNdTaaZcWords = 12
};
inline constexpr uint32_t kNdTaaZcRan = 0x2E7A57u;
struct NdTaaZwSample {
  bool ran = false;
  uint32_t waves = 0, fast_waves = 0, lanes = 0, zw_lanes = 0, fast_lanes = 0, mixed = 0, sizes = 0;
  uint32_t fast_zin = 0, chk = 0, mis = 0, nmis = 0;  // (13.C: the class counter and the fp32 census)
  // consistent counters: fast lanes are zw lanes, a fast wave is neither mixed nor partial; the census checks only zw
  // pixels of the slow side (zw - fast), a mismatch is a checked pixel, an n_new mismatch is a mismatch
  bool Sane() const {
    return ran && fast_waves <= waves && fast_lanes <= zw_lanes && zw_lanes <= lanes && mixed + fast_waves <= waves &&
           (fast_waves == 0) == (fast_lanes == 0) && fast_zin <= fast_lanes && chk <= zw_lanes - fast_lanes &&
           mis <= chk && nmis <= mis;
  }
  // the fp32 census found the fast side's assumption broken on this sample (ZW is not exact on this device)
  bool CensusFail() const { return ran && mis != 0; }
};
inline NdTaaZwSample NdTaaZwParse(const uint32_t w[kNdTaaZcWords]) {
  NdTaaZwSample s;
  s.ran = w[kNdTaaZcMagic] == kNdTaaZcRan;
  s.waves = w[kNdTaaZcWaves];
  s.fast_waves = w[kNdTaaZcFastWaves];
  s.lanes = w[kNdTaaZcLanes];
  s.zw_lanes = w[kNdTaaZcZwLanes];
  s.fast_lanes = w[kNdTaaZcFastLanes];
  s.mixed = w[kNdTaaZcMixed];
  s.sizes = w[kNdTaaZcSizes];
  s.fast_zin = w[kNdTaaZcFastZin];
  s.chk = w[kNdTaaZcChk];
  s.mis = w[kNdTaaZcMis];
  s.nmis = w[kNdTaaZcNMis];
  return s;
}
struct NdTaaZwTotals {  // per eye (0 left, 1 right)
  uint64_t samples[2] = {}, lost[2] = {}, insane[2] = {};
  uint64_t waves[2] = {}, fast_waves[2] = {}, lanes[2] = {}, zw_lanes[2] = {}, fast_lanes[2] = {}, mixed[2] = {};
  uint64_t fast_zin[2] = {}, chk[2] = {}, mis[2] = {}, nmis[2] = {};  // (13.C)
  uint32_t sizes = 0;
  void Add(uint32_t eye, const NdTaaZwSample& s) {
    eye &= 1u;
    if (!s.ran) {
      ++lost[eye];
      return;
    }
    ++samples[eye];
    if (!s.Sane()) ++insane[eye];
    waves[eye] += s.waves;
    fast_waves[eye] += s.fast_waves;
    lanes[eye] += s.lanes;
    zw_lanes[eye] += s.zw_lanes;
    fast_lanes[eye] += s.fast_lanes;
    mixed[eye] += s.mixed;
    fast_zin[eye] += s.fast_zin;
    chk[eye] += s.chk;
    mis[eye] += s.mis;
    nmis[eye] += s.nmis;
    sizes |= s.sizes;
  }
};
