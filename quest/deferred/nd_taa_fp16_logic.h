// FP16 probe: the pure part. Std + nd_taa_full_v_logic.h only: included by quest/deferred/nd_taa.inc (inside
// rex::graphics::gta4_native), by the host test quest/deferred/tests/nd_taa_fp16_tests.cpp and by the PC GPU test
// quest/deferred/tests/nd_taa_fp16_gpu.cpp.
//
// NOT an optimisation of the same picture: B (nd_taa_full_v.comp -DND_TAA_V_FP16, nd_taa_fp16_spv.h kNdTaaFp16CsSpv)
// computes the colour segment of the FULL resolve in float16_t, so its values differ from A (the plain FULL module of
// the same key, kNdTaaFullVPlainCsSpv). A research arm: never a default, never in the VR menu.
//
// gta4_quest_fp16_probe (setprop debug.gta4.fp16_probe overrides; nd_taa_fp16.inc):
//   0 off (default): nothing of the probe is created; every module and pipeline is the one before the probe.
//   1 REAL: every FULL frame whose real resolve is an eligible key (NdTaaHpEligible: the plain compute module - the
//     default 35 is) runs B instead of A into the real images (the picture AND the history: the price arm).
//   2 ORACLE: on O-FULL oracle frames (gta4_quest_taa_full_oracle N, gta4_quest_taa_full_trip 0) the shadow run is B of
//     the oracle key instead of A; the real images get today's module as on every oracle frame (bit-equal to 35 on the
//     device), and the comparator nd_taa_fp16_cmp.comp measures shadow vs real per eye. The O-FULL lines of those
//     frames say FAIL (B is not the same values) - expected, they are not the verdict here.
//   3 A/A CONTROL: the same as 2 with the shadow run left at A (the key itself): the comparator must find no bit
//     difference (EXACT; REF_NONFINITE when the reference itself holds NaN / Inf, bit-identical in the shadow).
//   4 NEGATIVE CONTROL: the same as 2 with B's kHpNeg: +8 codes on the display / history RGB of a 64 x 64 square at a
//     quarter of each eye window, in the shadow set only - the comparator must see it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>

#include "nd_taa_full_v_logic.h"  // (kNdTaaFvMax, NdTaaFullVNormalize, NdTaaFullVModule; #pragma once)

inline constexpr uint32_t kNdTaaHpOff = 0, kNdTaaHpReal = 1, kNdTaaHpOracle = 2, kNdTaaHpAA = 3, kNdTaaHpNeg = 4;
inline constexpr uint32_t kNdTaaHpModeMax = 4;
inline constexpr const char* kNdTaaHpModeNames[kNdTaaHpModeMax + 1] = {"off", "real", "oracle", "aa", "neg"};
inline const char* NdTaaHpModeName(uint32_t m) { return m <= kNdTaaHpModeMax ? kNdTaaHpModeNames[m] : "?"; }
inline bool NdTaaHpShadowMode(uint32_t m) { return m == kNdTaaHpOracle || m == kNdTaaHpAA || m == kNdTaaHpNeg; }
// The shader's specialization constant of the negative control (nd_taa_full_v.comp ND_TAA_V_FP16 kHpNeg).
inline constexpr uint32_t kNdTaaHpSpecNeg = 13;

// A key B exists for: the plain compute module of nd_taa_full_v.comp (module 1: no precise, no shared halo, no V6, no
// S8 / ZW). Key = normalized mask | kNdTaaFvNeg (the O-FULL tap control: B honours it as A does). The default 35 is.
inline bool NdTaaHpEligible(uint32_t key) {
  const uint32_t n = key & kNdTaaFvMax;
  return n != 0 && NdTaaFullVNormalize(n) == n && NdTaaFullVModule(n) == 1u;
}

// Why B did not run where it was asked (counted per 5 s window and per launch).
inline constexpr uint32_t kNdTaaHpRSpv = 0;      // the header nd_taa_fp16_spv.h is not valid (kNdTaaFp16SpvValid)
inline constexpr uint32_t kNdTaaHpRFeature = 1;  // the device has no shaderFloat16 (B is never created)
inline constexpr uint32_t kNdTaaHpRGpu = 2;      // a module / pipeline / pool / buffer failed (latched per launch)
inline constexpr uint32_t kNdTaaHpRKey = 3;      // the frame's FULL key is not eligible (mode 1: no variant ran - today's
                                                 // module, LITE, diag, an oracle frame; modes 2..4: the oracle key)
inline constexpr uint32_t kNdTaaHpRCount = 4;
inline constexpr const char* kNdTaaHpRNames[kNdTaaHpRCount] = {"spv", "feature", "gpu", "key"};
// The plan of one decision: run B (kNdTaaHpRCount) or the refusal. ready: init done and no GPU failure latched.
inline uint32_t NdTaaHpRefuse(bool spv_valid, bool feature, bool gpu_failed, uint32_t key) {
  if (!spv_valid) return kNdTaaHpRSpv;
  if (!feature) return kNdTaaHpRFeature;
  if (gpu_failed) return kNdTaaHpRGpu;
  if (!NdTaaHpEligible(key)) return kNdTaaHpRKey;
  return kNdTaaHpRCount;
}

// ---- the comparator's result words (nd_taa_fp16_cmp.comp; one block per (slot, eye)) ----------------------------
// Layout 2 (F16-1 of the): value inequality and data validity are separate. A NaN / +-Inf is classified by its bits
// (exponent all ones; mantissa != 0 NaN, else the sign gives +Inf / -Inf) per plane: display RGB, display alpha,
// history RGB, history alpha, history depth. The maxima (9..13) are FINITE differences only (both components finite,
// bits different); a component whose bits differ with a non-finite value on either side is counted in 109..123 instead
// (new / gone / changed).
inline constexpr uint32_t kNdTaaHpMarker = 0x0F16C2u;  // (layout 2; layout 1 was 0x0F16C0)
inline constexpr uint32_t kNdTaaHpWMarker = 0, kNdTaaHpWOwn = 1, kNdTaaHpWStrip = 2, kNdTaaHpWStripDiff = 3;
inline constexpr uint32_t kNdTaaHpWDiff = 4;     // 4..8: bitwise-different texels: disp rgb, disp a, hist rgb, hist a, hdepth
inline constexpr uint32_t kNdTaaHpWMaxBits = 9;  // 9..13: max |ref - shadow| per plane over FINITE differing components
inline constexpr uint32_t kNdTaaHpPlanes = 5;
inline constexpr uint32_t kNdTaaHpWDBins = 14, kNdTaaHpWHBins = 22, kNdTaaHpBins = 8;
inline constexpr uint32_t kNdTaaHpWDSum = 30, kNdTaaHpWHSum = 31;
inline constexpr uint32_t kNdTaaHpWNonFinS = 32, kNdTaaHpWNonFinR = 33;  // own texels with any non-finite plane
inline constexpr uint32_t kNdTaaHpWWorstMax = 34, kNdTaaHpWWorstCnt = 35;
inline constexpr uint32_t kNdTaaHpWTilesGt1 = 36, kNdTaaHpWTilesNe0 = 37, kNdTaaHpWTilesX = 38;
// the non-finite block: [plane * 3 + kind], kind 0 NaN, 1 +Inf, 2 -Inf: texels with >= 1 component of that kind
inline constexpr uint32_t kNdTaaHpKinds = 3;
inline constexpr uint32_t kNdTaaHpWRefNf = 64;    // 64..78   own window, the reference (today's real images)
inline constexpr uint32_t kNdTaaHpWVarNf = 79;    // 79..93   own window, the shadow run
inline constexpr uint32_t kNdTaaHpWStripNf = 94;  // 94..108  the strip (outside the own window), the reference
inline constexpr uint32_t kNdTaaHpWNfDiff = 109;  // 109..123 own, [plane * 3 + {0 new: ref finite, shadow not;
                                                  //   1 gone: ref not, shadow finite; 2 changed: both not, bits differ}]
inline constexpr uint32_t kNdTaaHpWNfTiles = 124;  // tiles with a non-finite reference texel (own or strip, any plane)
inline constexpr uint32_t kNdTaaHpWNfFirst = 125;  // 0x10000 | (0xFFFF - the lowest such tile) (atomicMax), 0 = none
inline constexpr uint32_t kNdTaaHpWNfWorst = 126;  // (count of such texels in a tile << 16) | tile (atomicMax)
inline constexpr uint32_t kNdTaaHpWNfBox = 127;    // 127..130 their image box: 0x10000 | (0xFFFF - min x), same for
                                                   //   min y, max x + 1, max y + 1 (0 = none)
inline constexpr uint32_t kNdTaaHpWNnTiles = 131, kNdTaaHpWNnFirst = 132, kNdTaaHpWNnWorst = 133;  // the same for
                                                   //   NEW non-finite texels (own: shadow non-finite, ref finite)
inline constexpr uint32_t kNdTaaHpWStripNfAny = 134;  // strip texels with any non-finite reference plane
inline constexpr uint32_t kNdTaaHpHeader = 135;       // (the shader's shared header: words 0..134)
inline constexpr uint32_t kNdTaaHpWHeat = 160;
inline constexpr uint32_t kNdTaaHpTile = 16;
inline constexpr uint32_t kNdTaaHpTilesMax = 8448;  // 1440 x 1488 rounded up: 90 x 93 = 8370 tiles
inline constexpr uint32_t kNdTaaHpWords = kNdTaaHpWHeat + kNdTaaHpTilesMax / 4;  // 2272 words = 9088 bytes
inline constexpr const char* kNdTaaHpPlaneNames[kNdTaaHpPlanes] = {"disp_rgb", "disp_a", "hist_rgb", "hist_a",
                                                                    "hdepth"};
inline constexpr const char* kNdTaaHpKindNames[kNdTaaHpKinds] = {"nan", "pinf", "ninf"};
// The bins of a code difference: 0, 1, 2, 3, 4-7, 8-15, 16-31, 32+ (the upper code of each).
inline constexpr uint32_t kNdTaaHpBinHi[kNdTaaHpBins] = {0, 1, 2, 3, 7, 15, 31, 255};
inline constexpr const char* kNdTaaHpBinNames[kNdTaaHpBins] = {"0", "1", "2", "3", "4-7", "8-15", "16-31", "32+"};
inline uint32_t NdTaaHpBin(uint32_t d) { return d < 4u ? d : d < 8u ? 4u : d < 16u ? 5u : d < 32u ? 6u : 7u; }
inline uint32_t NdTaaHpCode(float x) {  // (the shader's Code(): NaN -> 0)
  if (std::isnan(x)) return 0;
  return uint32_t(std::clamp(x, 0.0f, 1.0f) * 255.0f + 0.5f);
}
inline uint32_t NdTaaHpStride(uint64_t min_align) {
  const uint64_t need = uint64_t(kNdTaaHpWords) * 4u, a = std::max<uint64_t>(min_align, 4u);
  return uint32_t((need + a - 1) / a * a);
}
inline constexpr uint32_t kNdTaaHpBlocks = 4;  // (slot, eye)

// The 64 x 64 square of the negative control (the shader: wmin + (wmax - wmin) / 4, 64 x 64), per eye window.
inline constexpr uint32_t kNdTaaHpNegSquare = 64;
inline constexpr uint32_t kNdTaaHpNegCodes = 8;

struct NdTaaHpSample {
  bool ran = false;
  uint64_t own = 0, strip = 0, strip_diff = 0;
  uint64_t diff[kNdTaaHpPlanes] = {};
  float max[kNdTaaHpPlanes] = {};
  uint64_t dbin[kNdTaaHpBins] = {}, hbin[kNdTaaHpBins] = {};
  uint64_t dsum = 0, hsum = 0, nonfin_s = 0, nonfin_r = 0;
  uint32_t worst_max = 0, worst_max_tile = 0, worst_cnt = 0, worst_cnt_tile = 0;
  uint64_t tiles_gt1 = 0, tiles_ne0 = 0;
  uint32_t tiles_x = 0;
  // layout 2: the non-finite block ([plane][kind]: NaN, +Inf, -Inf; nfd [plane][new, gone, changed])
  uint64_t rnf[kNdTaaHpPlanes][kNdTaaHpKinds] = {}, snf[kNdTaaHpPlanes][kNdTaaHpKinds] = {},
           xnf[kNdTaaHpPlanes][kNdTaaHpKinds] = {}, nfd[kNdTaaHpPlanes][3] = {};
  uint64_t strip_nf = 0, nf_tiles = 0, nn_tiles = 0;
  bool nf_any = false, nn_any = false, box_any = false;
  uint32_t nf_first = 0, nf_worst_cnt = 0, nf_worst_tile = 0, nn_first = 0, nn_worst_cnt = 0, nn_worst_tile = 0;
  uint32_t box[4] = {};  // x0, y0, x1, y1 (image coordinates, exclusive max)
  // derived
  uint64_t Channels() const { return own * 3u; }
  static uint64_t BinTotal(const uint64_t* b) {
    uint64_t t = 0;
    for (uint32_t i = 0; i < kNdTaaHpBins; ++i) t += b[i];
    return t;
  }
  // share of the channels within `codes` (codes <= 3 exactly; above that by the bins' upper bounds)
  static double ShareLe(const uint64_t* b, uint32_t codes) {
    const uint64_t t = BinTotal(b);
    if (!t) return 1.0;
    uint64_t in = 0;
    for (uint32_t i = 0; i < kNdTaaHpBins; ++i)
      if (kNdTaaHpBinHi[i] <= codes) in += b[i];
    return double(in) / double(t);
  }
  // the q-quantile of the code difference as the upper code of its bin (an upper bound: exact for 0..3)
  static uint32_t Quantile(const uint64_t* b, double q) {
    const uint64_t t = BinTotal(b);
    if (!t) return 0;
    const double need = q * double(t);
    uint64_t acc = 0;
    for (uint32_t i = 0; i < kNdTaaHpBins; ++i) {
      acc += b[i];
      if (double(acc) >= need) return kNdTaaHpBinHi[i];
    }
    return 255;
  }
  // the largest bin with a count (upper code), 0 when none
  static uint32_t MaxCode(const uint64_t* b) {
    for (uint32_t i = kNdTaaHpBins; i-- > 0;)
      if (b[i]) return kNdTaaHpBinHi[i];
    return 0;
  }
  double DMean() const { return Channels() ? double(dsum) / double(Channels()) : 0.0; }
  double HMean() const { return Channels() ? double(hsum) / double(Channels()) : 0.0; }
  bool AnyBitDiff() const {
    for (uint64_t d : diff)
      if (d) return true;
    return strip_diff != 0;
  }
  // own texels (per plane, summed) whose shadow is non-finite where the reference is finite
  uint64_t NewNonFin() const {
    uint64_t t = 0;
    for (uint32_t p = 0; p < kNdTaaHpPlanes; ++p) t += nfd[p][0];
    return t;
  }
  // own texels (per plane, summed) whose reference is non-finite and the shadow differs (finite or another non-finite)
  uint64_t MovedNonFin() const {
    uint64_t t = 0;
    for (uint32_t p = 0; p < kNdTaaHpPlanes; ++p) t += nfd[p][1] + nfd[p][2];
    return t;
  }
};

inline float NdTaaHpBitsToFloat(uint32_t b) {
  float f;
  std::memcpy(&f, &b, 4);
  return f;
}
inline NdTaaHpSample NdTaaHpParse(const uint32_t* w) {
  NdTaaHpSample s;
  s.ran = w[kNdTaaHpWMarker] == kNdTaaHpMarker;
  s.own = w[kNdTaaHpWOwn];
  s.strip = w[kNdTaaHpWStrip];
  s.strip_diff = w[kNdTaaHpWStripDiff];
  for (uint32_t i = 0; i < kNdTaaHpPlanes; ++i) {
    s.diff[i] = w[kNdTaaHpWDiff + i];
    s.max[i] = NdTaaHpBitsToFloat(w[kNdTaaHpWMaxBits + i]);
  }
  for (uint32_t i = 0; i < kNdTaaHpBins; ++i) {
    s.dbin[i] = w[kNdTaaHpWDBins + i];
    s.hbin[i] = w[kNdTaaHpWHBins + i];
  }
  s.dsum = w[kNdTaaHpWDSum];
  s.hsum = w[kNdTaaHpWHSum];
  s.nonfin_s = w[kNdTaaHpWNonFinS];
  s.nonfin_r = w[kNdTaaHpWNonFinR];
  s.worst_max = w[kNdTaaHpWWorstMax] >> 16;
  s.worst_max_tile = w[kNdTaaHpWWorstMax] & 0xFFFFu;
  s.worst_cnt = w[kNdTaaHpWWorstCnt] >> 16;
  s.worst_cnt_tile = w[kNdTaaHpWWorstCnt] & 0xFFFFu;
  s.tiles_gt1 = w[kNdTaaHpWTilesGt1];
  s.tiles_ne0 = w[kNdTaaHpWTilesNe0];
  s.tiles_x = w[kNdTaaHpWTilesX];
  for (uint32_t p = 0; p < kNdTaaHpPlanes; ++p)
    for (uint32_t k = 0; k < kNdTaaHpKinds; ++k) {
      s.rnf[p][k] = w[kNdTaaHpWRefNf + p * 3 + k];
      s.snf[p][k] = w[kNdTaaHpWVarNf + p * 3 + k];
      s.xnf[p][k] = w[kNdTaaHpWStripNf + p * 3 + k];
      s.nfd[p][k] = w[kNdTaaHpWNfDiff + p * 3 + k];
    }
  s.strip_nf = w[kNdTaaHpWStripNfAny];
  s.nf_tiles = w[kNdTaaHpWNfTiles];
  s.nf_any = w[kNdTaaHpWNfFirst] != 0;
  s.nf_first = 0xFFFFu - (w[kNdTaaHpWNfFirst] & 0xFFFFu);
  s.nf_worst_cnt = w[kNdTaaHpWNfWorst] >> 16;
  s.nf_worst_tile = w[kNdTaaHpWNfWorst] & 0xFFFFu;
  s.nn_tiles = w[kNdTaaHpWNnTiles];
  s.nn_any = w[kNdTaaHpWNnFirst] != 0;
  s.nn_first = 0xFFFFu - (w[kNdTaaHpWNnFirst] & 0xFFFFu);
  s.nn_worst_cnt = w[kNdTaaHpWNnWorst] >> 16;
  s.nn_worst_tile = w[kNdTaaHpWNnWorst] & 0xFFFFu;
  s.box_any = w[kNdTaaHpWNfBox] != 0;
  s.box[0] = 0xFFFFu - (w[kNdTaaHpWNfBox] & 0xFFFFu);
  s.box[1] = 0xFFFFu - (w[kNdTaaHpWNfBox + 1] & 0xFFFFu);
  s.box[2] = w[kNdTaaHpWNfBox + 2];
  s.box[3] = w[kNdTaaHpWNfBox + 3];
  return s;
}
// The heat map's top tiles (max display code difference per tile; ties by the lower index): up to n, written to
// tile[] / code[]; returns how many.
inline uint32_t NdTaaHpTopTiles(const uint32_t* w, uint32_t tiles, uint32_t n, uint32_t* tile, uint32_t* code) {
  uint32_t k = 0;
  tiles = std::min(tiles, kNdTaaHpTilesMax);
  for (uint32_t t = 0; t < tiles; ++t) {
    const uint32_t c = (w[kNdTaaHpWHeat + t / 4] >> ((t % 4) * 8)) & 0xFFu;
    if (!c) continue;
    uint32_t pos = k < n ? k : n;
    while (pos > 0 && code[pos - 1] < c) --pos;
    if (pos >= n) continue;
    for (uint32_t j = std::min(k, n - 1); j > pos; --j) {
      tile[j] = tile[j - 1];
      code[j] = code[j - 1];
    }
    tile[pos] = t;
    code[pos] = c;
    if (k < n) ++k;
  }
  return k;
}

// ---- verdicts ----------------------------------------------------------------------------------------------------
// The plan's preliminary filter (FP16_EXPERIMENT_PLAN section 5): per frame per eye >= 99.9 % of the SDR display
// channels within 1 code, no NEW non-finite and no changed reference non-finite, the strip (the cheap path, unchanged
// code) bit-equal. Not a decision.
inline constexpr double kNdTaaHpFilterShare = 0.999;
inline constexpr uint32_t kNdTaaHpFilterCodes = 1;
// Layout 2 (F16-1): REF_NONFINITE = the reference itself has NaN / Inf in the own window and the shadow has exactly
// the same bits there (no difference, NOT a quality pass: the reference data are invalid at those texels; the finite
// texels passed the mode's test); NEW_NONFINITE = the shadow is non-finite where the reference is finite.
inline constexpr uint32_t kNdTaaHpVLost = 0, kNdTaaHpVWithin = 1, kNdTaaHpVOutside = 2, kNdTaaHpVExact = 3,
                          kNdTaaHpVAADiff = 4, kNdTaaHpVNegSeen = 5, kNdTaaHpVNegMissed = 6, kNdTaaHpVRefNonFin = 7,
                          kNdTaaHpVNewNonFin = 8;
inline constexpr uint32_t kNdTaaHpVCount = 9;
inline constexpr const char* kNdTaaHpVNames[kNdTaaHpVCount] = {
    "LOST", "WITHIN", "OUTSIDE", "EXACT", "AA_DIFF", "NEG_SEEN", "NEG_MISSED", "REF_NONFINITE", "NEW_NONFINITE"};
// expect_own: the own-window texels the comparator must have covered (fewer = LOST: a partial run is no sample).
// neg_in / neg_hit (mode 4): the 16 x 16 tiles lying wholly inside the negative control's square and how many of them
// show a display code difference >= kNdTaaHpNegMinCode in the heat map (NdTaaHpNegTiles).
inline constexpr uint32_t kNdTaaHpNegMinCode = 4;
// Mode 3 (A/A): NEW_NONFINITE > AA_DIFF (any bit different: finite values, a non-finite that moved, the strip) >
// REF_NONFINITE (identical non-finite reference texels, nothing different) > EXACT.
// Mode 2 (B vs A): NEW_NONFINITE > OUTSIDE (the code filter, the strip, a reference non-finite B changed) >
// REF_NONFINITE (the finite texels WITHIN, the reference's non-finite texels bit-identical in B) > WITHIN.
// The strip's non-finite (xnf: today's cheap path copies the scene there) is reported, not judged.
inline uint32_t NdTaaHpVerdict(uint32_t mode, const NdTaaHpSample& s, uint64_t expect_own, uint32_t neg_in = 0,
                               uint32_t neg_hit = 0) {
  if (!s.ran || s.own < expect_own) return kNdTaaHpVLost;
  if (mode == kNdTaaHpNeg) {
    // +8 codes in the square (less only where +8/255 crosses 1.0): at least 3 / 4 of its whole tiles must show >= 4
    return neg_in && neg_hit * 4 >= neg_in * 3 ? kNdTaaHpVNegSeen : kNdTaaHpVNegMissed;
  }
  if (s.NewNonFin()) return kNdTaaHpVNewNonFin;
  if (mode == kNdTaaHpAA) {
    if (s.AnyBitDiff()) return kNdTaaHpVAADiff;
    return s.nonfin_r ? kNdTaaHpVRefNonFin : kNdTaaHpVExact;
  }
  const bool ok = NdTaaHpSample::ShareLe(s.dbin, kNdTaaHpFilterCodes) >= kNdTaaHpFilterShare && !s.strip_diff &&
                  !s.MovedNonFin();
  if (!ok) return kNdTaaHpVOutside;
  return s.nonfin_r ? kNdTaaHpVRefNonFin : kNdTaaHpVWithin;
}
// The negative control's square of an eye window [wmin, wmax) (the shader: wmin + (wmax - wmin) / 4, 64 x 64): the
// tiles of the compared extent (origin o, tiles_x x tiles_y) lying wholly inside it (*in) and those whose heat byte is
// >= kNdTaaHpNegMinCode (*hit).
inline void NdTaaHpNegTiles(const uint32_t* w, uint32_t tiles_x, uint32_t tiles_y, uint32_t ox, uint32_t oy,
                            uint32_t wmin_x, uint32_t wmin_y, uint32_t wmax_x, uint32_t wmax_y, uint32_t* in,
                            uint32_t* hit) {
  *in = *hit = 0;
  if (wmax_x <= wmin_x || wmax_y <= wmin_y || !tiles_x) return;
  const uint32_t sx = wmin_x + (wmax_x - wmin_x) / 4, sy = wmin_y + (wmax_y - wmin_y) / 4;
  const uint32_t ex = std::min(sx + kNdTaaHpNegSquare, wmax_x), ey = std::min(sy + kNdTaaHpNegSquare, wmax_y);
  for (uint32_t ty = 0; ty < tiles_y; ++ty) {
    for (uint32_t tx = 0; tx < tiles_x; ++tx) {
      const uint32_t x0 = ox + tx * kNdTaaHpTile, y0 = oy + ty * kNdTaaHpTile;
      if (x0 < sx || y0 < sy || x0 + kNdTaaHpTile > ex || y0 + kNdTaaHpTile > ey) continue;
      const uint32_t t = ty * tiles_x + tx;
      if (t >= kNdTaaHpTilesMax) continue;
      ++*in;
      if (((w[kNdTaaHpWHeat + t / 4] >> ((t % 4) * 8)) & 0xFFu) >= kNdTaaHpNegMinCode) ++*hit;
    }
  }
}

// ---- totals (5 s window / launch) ------------------------------------------------------------------------------
struct NdTaaHpTotals {
  uint64_t samples = 0, verdict[kNdTaaHpVCount] = {};
  uint64_t own = 0, dbin[kNdTaaHpBins] = {}, hbin[kNdTaaHpBins] = {}, dsum = 0, hsum = 0, nonfin = 0, strip_diff = 0;
  uint64_t rnonfin = 0, xnonfin = 0, nfnew = 0;  // (layout 2) reference own / strip non-finite texels, new non-finite
  double min_le1 = 1.0;  // the worst sample's display share within 1 code
  uint32_t max_code = 0, max_hcode = 0;
  void Add(const NdTaaHpSample& s, uint32_t v) {
    ++samples;
    ++verdict[v < kNdTaaHpVCount ? v : 0];
    if (v == kNdTaaHpVLost) return;
    own += s.own;
    for (uint32_t i = 0; i < kNdTaaHpBins; ++i) {
      dbin[i] += s.dbin[i];
      hbin[i] += s.hbin[i];
    }
    dsum += s.dsum;
    hsum += s.hsum;
    nonfin += s.nonfin_s;
    rnonfin += s.nonfin_r;
    xnonfin += s.strip_nf;
    nfnew += s.NewNonFin();
    strip_diff += s.strip_diff;
    min_le1 = std::min(min_le1, NdTaaHpSample::ShareLe(s.dbin, 1));
    max_code = std::max(max_code, NdTaaHpSample::MaxCode(s.dbin));
    max_hcode = std::max(max_hcode, NdTaaHpSample::MaxCode(s.hbin));
  }
};

// One sample line (the per-eye "taa-fp16 ..." line; quest/tools/run_validate.py check_fp16 parses `mode=`, `verdict=`,
// `eye=` and the layout-2 fields). win (optional): this eye's own window x0, y0, x1, y1. Layout-2 fields (F16-1):
//   rnf= / snf= / xnf=  NaN.+Inf.-Inf texel counts per plane (disp_rgb/disp_a/hist_rgb/hist_a/hdepth): the reference
//                       own window, the shadow own window, the reference strip
//   nfd=                new.gone.changed non-finite differences per plane (own)
//   nf_tiles= nf_first=x,y nf_worst=x,y:n nf_box=x0,y0-x1,y1   the reference's non-finite texels (own + strip): tiles,
//                       the first tile, the tile with most of them, their image box ("-" = none; tile origins)
//   nn_tiles= nn_first= nn_worst=   the same for the NEW non-finite texels (own)
//   xnonfin=            strip texels with any non-finite reference plane     win=x0,y0-x1,y1   the own window
inline std::string NdTaaHpLine(uint32_t mode, uint32_t key, uint32_t eye, const NdTaaHpSample& s, uint64_t expect_own,
                               uint32_t verdict, uint32_t ox, uint32_t oy, const uint32_t* top_tile,
                               const uint32_t* top_code, uint32_t ntop, const uint32_t* win = nullptr) {
  char buf[1024];
  const uint32_t tx = s.tiles_x ? s.tiles_x : 1;
  const auto tile_xy = [&](uint32_t t, uint32_t* x, uint32_t* y) {
    *x = ox + (t % tx) * kNdTaaHpTile;
    *y = oy + (t / tx) * kNdTaaHpTile;
  };
  uint32_t wx = 0, wy = 0, cx = 0, cy = 0;
  tile_xy(s.worst_max_tile, &wx, &wy);
  tile_xy(s.worst_cnt_tile, &cx, &cy);
  int n = std::snprintf(
      buf, sizeof(buf),
      "taa-fp16 mode=%s key=%u eye=%s own=%llu/%llu strip=%llu strip_diff=%llu bitdiff=%llu/%llu/%llu/%llu/%llu "
      "le0=%.4f%% le1=%.4f%% le2=%.4f%% p99=%u p999=%u max=%u mean=%.5f hle1=%.4f%% hmax=%u hmean=%.5f "
      "dbins=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu maxf=%g/%g/%g/%g/%g nonfin=%llu/%llu tiles_gt1=%llu "
      "tiles_ne0=%llu worst_max=%u,%u:%u worst_cnt=%u,%u:%u top=",
      NdTaaHpModeName(mode), key, eye ? "R" : "L", (unsigned long long)s.own, (unsigned long long)expect_own,
      (unsigned long long)s.strip, (unsigned long long)s.strip_diff, (unsigned long long)s.diff[0],
      (unsigned long long)s.diff[1], (unsigned long long)s.diff[2], (unsigned long long)s.diff[3],
      (unsigned long long)s.diff[4], 100.0 * NdTaaHpSample::ShareLe(s.dbin, 0),
      100.0 * NdTaaHpSample::ShareLe(s.dbin, 1), 100.0 * NdTaaHpSample::ShareLe(s.dbin, 2),
      NdTaaHpSample::Quantile(s.dbin, 0.99), NdTaaHpSample::Quantile(s.dbin, 0.999), NdTaaHpSample::MaxCode(s.dbin),
      s.DMean(), 100.0 * NdTaaHpSample::ShareLe(s.hbin, 1), NdTaaHpSample::MaxCode(s.hbin), s.HMean(),
      (unsigned long long)s.dbin[0], (unsigned long long)s.dbin[1], (unsigned long long)s.dbin[2],
      (unsigned long long)s.dbin[3], (unsigned long long)s.dbin[4], (unsigned long long)s.dbin[5],
      (unsigned long long)s.dbin[6], (unsigned long long)s.dbin[7], double(s.max[0]), double(s.max[1]),
      double(s.max[2]), double(s.max[3]), double(s.max[4]), (unsigned long long)s.nonfin_s,
      (unsigned long long)s.nonfin_r, (unsigned long long)s.tiles_gt1, (unsigned long long)s.tiles_ne0, wx, wy,
      s.worst_max, cx, cy, s.worst_cnt);
  std::string out(buf, n > 0 ? size_t(std::min<int>(n, int(sizeof(buf)) - 1)) : 0);
  if (!ntop) out += "-";
  for (uint32_t i = 0; i < ntop; ++i) {
    uint32_t x = 0, y = 0;
    tile_xy(top_tile[i], &x, &y);
    std::snprintf(buf, sizeof(buf), "%s%u,%u:%u", i ? ";" : "", x, y, top_code[i]);
    out += buf;
  }
  const auto planes3 = [&](const char* name, const uint64_t (*a)[kNdTaaHpKinds]) {
    out += " ";
    out += name;
    out += "=";
    for (uint32_t p = 0; p < kNdTaaHpPlanes; ++p) {
      std::snprintf(buf, sizeof(buf), "%s%llu.%llu.%llu", p ? "/" : "", (unsigned long long)a[p][0],
                    (unsigned long long)a[p][1], (unsigned long long)a[p][2]);
      out += buf;
    }
  };
  planes3("rnf", s.rnf);
  planes3("snf", s.snf);
  planes3("xnf", s.xnf);
  planes3("nfd", s.nfd);
  const auto tile_at = [&](const char* name, bool any, uint32_t t, int cnt) {
    if (!any) {
      std::snprintf(buf, sizeof(buf), " %s=-", name);
    } else {
      uint32_t x = 0, y = 0;
      tile_xy(t, &x, &y);
      if (cnt >= 0)
        std::snprintf(buf, sizeof(buf), " %s=%u,%u:%d", name, x, y, cnt);
      else
        std::snprintf(buf, sizeof(buf), " %s=%u,%u", name, x, y);
    }
    out += buf;
  };
  std::snprintf(buf, sizeof(buf), " nf_tiles=%llu", (unsigned long long)s.nf_tiles);
  out += buf;
  tile_at("nf_first", s.nf_any, s.nf_first, -1);
  tile_at("nf_worst", s.nf_any, s.nf_worst_tile, int(s.nf_worst_cnt));
  if (s.box_any)
    std::snprintf(buf, sizeof(buf), " nf_box=%u,%u-%u,%u", s.box[0], s.box[1], s.box[2], s.box[3]);
  else
    std::snprintf(buf, sizeof(buf), " nf_box=-");
  out += buf;
  std::snprintf(buf, sizeof(buf), " nn_tiles=%llu", (unsigned long long)s.nn_tiles);
  out += buf;
  tile_at("nn_first", s.nn_any, s.nn_first, -1);
  tile_at("nn_worst", s.nn_any, s.nn_worst_tile, int(s.nn_worst_cnt));
  std::snprintf(buf, sizeof(buf), " xnonfin=%llu", (unsigned long long)s.strip_nf);
  out += buf;
  if (win) {
    std::snprintf(buf, sizeof(buf), " win=%u,%u-%u,%u", win[0], win[1], win[2], win[3]);
    out += buf;
  }
  out += " verdict=";
  out += kNdTaaHpVNames[verdict < kNdTaaHpVCount ? verdict : 0];
  return out;
}
