// R1 fixes: the host-side logic of the O-V validator that does not touch Vulkan or the renderer,
// as pure inline functions so quest/deferred/tests/nd_ov_host_tests.cpp can test them.
// nd_validate.inc includes this at global scope.
//
//  * NdOvPrimaryModel (D7): validate_flags bits 0-2 -> the primary blend model; 0 = the
//    default model 2 (fp32 -> fp16 RTZ source, RTE fp16 sum, found on the headset).
//  * NdOvPlanLayout (D1): the readback buffer layout. A fixed header at offset 0 (tag,
//    the four stats blocks, the lights) that no window copy of any sample can reach,
//    then the window regions; an unused region has 0 bytes AND an offset no region uses
//    (never aliased with a live one).
//  * NdOvStatsCheck (D1): the sanity check of one stats block after the fence.
//  * NdOvCanaryState (D1): what the canary words say about the GPU zero fill.
//  * NdOvStepPick / NdOvRectHitsWindow (D9): the step light, by family in rotation among
//    the lights whose screen rect meets the window.
//  * NdOvRatioText (D10): exact ratios, "-" when nothing was compared.
//  * R1b: D9 rest NdOvStepTouched / NdOvStepPickTouched / NdOvStepWhyText (step candidates = the
//    lights that changed pixels in the last chain sample); G5 criterion 3 the kNdOvLayDepth
//    region (dump samples: the depth aspect of the block's depth target, one texel per window
//    px).
//  * R1b D2 / D18: NdOvBaseMode (what a base window copy holds), NdOvScanStencil (the
//    ov-stencil counts: RGB written, p0_unwritten, fail_real), NdOvShadowMarginCode and the
//    P0 aux decode (shadow taps / edge); NdOvStatsCheck checks NdOvStats::shadow.
//  * R1c: D19 ray bracket (NdOvBracketPushFlags) and env-edge counters (NdOvEnvMarginCode,
//    NdOvEnv*, NdOvAuxP0Env); G5 crit. 3 P1 dump chosen at readback (NdOvGt2Px,
//    NdOvP1DumpChoice).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "nd_gpu_types.h"
#include "nd_light_families.h"

namespace quest_nd {

// ---------------------------------------------------------------------------------------
// D7. Bits 0-2 of gta4_quest_nd_validate_flags: 0 = default (model 2), 1..5 = that model,
// 6 = model 5 (clamped, as before), 7 = model 0 (the old default, still selectable).
inline uint32_t NdOvPrimaryModel(uint32_t flags) {
  const uint32_t v = flags & 7u;
  if (v == 0) return 2;
  if (v == 7) return 0;
  return v < kNdOvModelCount ? v : kNdOvModelCount - 1;
}

// ---------------------------------------------------------------------------------------
// D1. Buffer layout. Region ids (nd_validate.inc NdOvRegion has the same order).
enum NdOvLayoutRegion : uint32_t {
  kNdOvLayW0,
  kNdOvLayW1,
  kNdOvLayW2,
  kNdOvLaySt,
  kNdOvLayNative,
  kNdOvLayAux,
  kNdOvLayLights,
  kNdOvLayStats,
  kNdOvLaySelfIn,
  kNdOvLaySelfOut,
  kNdOvLayTag,
  kNdOvLayDepth,  // R1b G5 crit. 3: dump samples, depth aspect window copy (<= 4 bytes / px)
  kNdOvLayCount,
};
constexpr uint32_t kNdOvStatsBlocks = 4;  // [variant * 2 + part]
constexpr uint64_t kNdOvLayAlign = 256;
// The fixed header: tag (256), stats blocks, lights; the same offsets for every sample kind
// and window size (the window regions follow it and only grow upwards from their offsets).
constexpr uint64_t kNdOvTagOffset = 0;
constexpr uint64_t kNdOvStatsOffset = kNdOvLayAlign;
constexpr uint64_t kNdOvStatsBytes = uint64_t(kNdOvStatsBlocks) * sizeof(NdOvStats);
constexpr uint64_t kNdOvLightsOffset =
    (kNdOvStatsOffset + kNdOvStatsBytes + kNdOvLayAlign - 1) / kNdOvLayAlign * kNdOvLayAlign;
constexpr uint64_t kNdOvLightsBytes = uint64_t(kNdOvMaxLights) * sizeof(NdGpuLight);
constexpr uint64_t kNdOvHeaderBytes =
    (kNdOvLightsOffset + kNdOvLightsBytes + kNdOvLayAlign - 1) / kNdOvLayAlign * kNdOvLayAlign;
static_assert(kNdOvStatsOffset % 16 == 0 && kNdOvLightsOffset % 16 == 0, "header alignment");

struct NdOvLayout {
  std::array<uint64_t, kNdOvLayCount> offset{};
  std::array<uint64_t, kNdOvLayCount> bytes{};
  uint64_t total = 0;
};

// px: window pixels. chain: W2 + St; dump: Native + Aux + Depth. self_in / self_out: selftest
// bytes (0 for a sample). Unused regions: bytes 0, offset = total (past every live byte,
// so a stray use cannot alias the header or another region; NdOvCopyWindow refuses a
// region smaller than its copy anyway).
inline NdOvLayout NdOvPlanLayout(uint64_t px, bool chain, bool dump, uint64_t self_in = 0,
                                 uint64_t self_out = 0) {
  NdOvLayout l;
  l.offset[kNdOvLayTag] = kNdOvTagOffset;
  l.bytes[kNdOvLayTag] = 16;
  l.offset[kNdOvLayStats] = kNdOvStatsOffset;
  l.bytes[kNdOvLayStats] = kNdOvStatsBytes;
  l.offset[kNdOvLayLights] = kNdOvLightsOffset;
  l.bytes[kNdOvLayLights] = kNdOvLightsBytes;
  uint64_t at = kNdOvHeaderBytes;
  std::array<bool, kNdOvLayCount> placed{};
  placed[kNdOvLayTag] = placed[kNdOvLayStats] = placed[kNdOvLayLights] = true;
  const auto place = [&](NdOvLayoutRegion r, uint64_t bytes) {
    if (!bytes) return;
    l.offset[r] = at;
    l.bytes[r] = bytes;
    placed[r] = true;
    at = (at + bytes + kNdOvLayAlign - 1) / kNdOvLayAlign * kNdOvLayAlign;
  };
  place(kNdOvLayW0, 8 * px);
  place(kNdOvLayW1, 8 * px);
  place(kNdOvLayW2, chain ? 8 * px : 0);
  place(kNdOvLaySt, chain ? (px + 3) / 4 * 4 : 0);
  place(kNdOvLayNative, dump ? 8 * px : 0);
  place(kNdOvLayAux, dump ? 4 * px : 0);
  place(kNdOvLayDepth, dump ? 4 * px : 0);  // R1b: D16 2, D24 (X8_D24) / D32 4 bytes per texel
  place(kNdOvLaySelfIn, self_in);
  place(kNdOvLaySelfOut, self_out);
  for (uint32_t r = 0; r < kNdOvLayCount; ++r)
    if (!placed[r]) l.offset[r] = at, l.bytes[r] = 0;
  l.total = at;
  return l;
}

// Bytes a window copy writes: RGBA16F 8 per texel, the stencil aspect 1 (tightly packed).
inline uint64_t NdOvCopyBytes(uint32_t w, uint32_t h, bool stencil) {
  return uint64_t(w) * h * (stencil ? 1u : 8u);
}

// ---------------------------------------------------------------------------------------
// D1. Canary: the host writes canary[0] = kNdOvCanaryHost and zeroes the rest of the block
// before submission; the GPU zero fill (before the dispatch) clears canary[0]; a GPU fill
// after the dispatch writes canary[1] = the sample tag.
enum class NdOvCanary : uint32_t {
  kOk,           // canary[0] == 0, canary[1] == tag
  kFillLost,     // canary[0] still the host value: the GPU fill did not land (the host zero
                 // kept the block valid)
  kOverwritten,  // canary[0] neither 0 nor the host value: something wrote the block
  kLateWrite,    // canary[1] != tag: written after the dispatch (or the post fill lost)
};
inline NdOvCanary NdOvCanaryState(const NdOvStats& st, uint32_t tag) {
  if (st.canary[0] != 0 && st.canary[0] != kNdOvCanaryHost) return NdOvCanary::kOverwritten;
  if (st.canary[1] != tag) return NdOvCanary::kLateWrite;
  return st.canary[0] == kNdOvCanaryHost ? NdOvCanary::kFillLost : NdOvCanary::kOk;
}
inline const char* NdOvCanaryName(NdOvCanary c) {
  switch (c) {
    case NdOvCanary::kOk: return "ok";
    case NdOvCanary::kFillLost: return "fill-lost";
    case NdOvCanary::kOverwritten: return "overwritten";
    case NdOvCanary::kLateWrite: return "late-write";
  }
  return "?";
}

// D1. Sanity of one stats block (nullptr = consistent; else the first failed check).
// rect_px = w * h of the dispatch rect; mode 1 = step (cls[0..3] partition px).
// Every rect pixel is either compared (px) or excluded; touched / stencil / active / every
// exact counter / every family counter is a subset of px; each model's RGB histogram
// partitions px, its alpha histogram px (alpha compared) or the active px (alpha
// informational, nd_ov.comp D10).
inline const char* NdOvStatsCheck(const NdOvStats& st, uint64_t rect_px, bool alpha_info,
                                  uint32_t mode, uint32_t tag) {
  const NdOvCanary canary = NdOvCanaryState(st, tag);
  if (canary == NdOvCanary::kOverwritten) return "canary-overwritten";
  if (canary == NdOvCanary::kLateWrite) return "canary-late-write";
  const uint64_t px = st.px;
  if (px + uint64_t(st.px_excluded) != rect_px) return "px+excl!=rect";
  if (st.px_touched > px) return "touched>px";
  if (st.px_stencil_pass > px) return "stencil_pass>px";
  if (st.px_active > px) return "active>px";
  for (uint32_t m = 0; m < kNdOvModelCount; ++m) {
    if (st.exact_rgb[m] > px) return "exact_rgb>px";
    if (st.exact[m] > st.exact_rgb[m]) return "exact>exact_rgb";
    if (st.exact_rgb_active[m] > st.px_active) return "exact_rgb_active>active";
    if (st.exact_active[m] > st.exact_rgb_active[m]) return "exact_active>exact_rgb_active";
    if (st.exact_active[m] > st.exact[m]) return "exact_active>exact";
    uint64_t hist_rgb = 0, hist_a = 0;
    for (uint32_t b = 0; b < kNdOvBinCount; ++b) {
      hist_rgb += st.hist_rgb[m * kNdOvBinCount + b];
      hist_a += st.hist_a[m * kNdOvBinCount + b];
    }
    if (hist_rgb != px) return "hist_rgb!=px";
    if (hist_a != (alpha_info ? uint64_t(st.px_active) : px)) return "hist_a!=px";
    // A pixel with every channel equal is exact; bin 0 of the RGB histogram = exact_rgb.
    if (st.hist_rgb[m * kNdOvBinCount] != st.exact_rgb[m]) return "hist_rgb[0]!=exact_rgb";
  }
  for (uint32_t f = 0; f < kNdOvFamilySlots; ++f) {
    if (st.fam_px[f] > px) return "fam_px>px";
    if (st.fam_px[f] > st.fam[f * 4 + 0]) return "fam_px>pairs";
    if (st.fam[f * 4 + 1] > st.fam_px[f]) return "fam_mismatch>fam_px";
    if (st.fam[f * 4 + 2] > st.fam[f * 4 + 1]) return "fam_gt2>mismatch";
    if (st.fam_sole[f * 4 + 0] > st.fam_px[f]) return "sole>fam_px";
    if (st.fam_sole[f * 4 + 1] > st.fam_sole[f * 4 + 0]) return "sole_mismatch>sole";
    if (st.fam_sole[f * 4 + 2] > st.fam_sole[f * 4 + 1]) return "sole_gt2>sole_mismatch";
    if (st.fam_outside[f] > st.fam_px[f]) return "fam_outside>fam_px";
  }
  if (mode == 1) {
    const uint64_t cls = uint64_t(st.cls[0]) + st.cls[1] + st.cls[2] + st.cls[3];
    if (cls != px) return "cls!=px";
  }
  // R1 fix D18: shadow px / edges (nd_gpu_types.h NdOvStats::shadow).
  if (st.shadow[0] > px) return "shadow>px";
  if (st.shadow[1] > st.shadow[0]) return "shadow_edge>shadow";
  if (st.shadow[2] > st.shadow[1]) return "edge_mismatch>edge";
  if (st.shadow[3] > st.shadow[2]) return "edge_gt2>edge_mismatch";
  if (st.shadow[4] + uint64_t(st.shadow[1]) > px) return "off_edge_gt2+edge>px";
  if (st.shadow[6] + uint64_t(st.shadow[1]) > px) return "off_edge_outside+edge>px";
  if (st.shadow[7] > st.shadow[1]) return "edge_outside>edge";
  // R1c D19: the env-edge words (reserved2[0..2], NdOvEnv* below).
  if (st.reserved2[0] > px) return "env_edge>px";
  if (st.reserved2[1] > st.reserved2[0]) return "env_gt2>env_edge";
  if (st.reserved2[1] > st.shadow[4]) return "env_gt2>off_edge_gt2";
  if (st.reserved2[2] > st.shadow[5]) return "off_edges_max>off_edge_max";
  return nullptr;
}

// ---------------------------------------------------------------------------------------
// D9. Step light selection. The plan (built at V of every sample from the block's capture
// records) lists, per family, the family ordinals (0-based index among the block's
// supported contributions of that family, title order) of the lights whose conservative
// screen rect meets the left-eye window. The next step sample takes the next family in
// rotation (ps14, ps4, ps5, ps6, ps9) that has a candidate, and the next candidate of that
// family; NdOvCheck then copies B before the family's j-th supported contribution.
constexpr std::array<uint8_t, 5> kNdOvStepFamilies = {kNdFamPs14, kNdFamPs4, kNdFamPs5,
                                                       kNdFamPs6, kNdFamPs9};
struct NdOvStepPlan {
  bool valid = false;
  std::array<std::vector<uint32_t>, kNdOvFamilySlots> cands;  // family ordinals in the window
  std::array<uint32_t, kNdOvFamilySlots> count{};              // supported contributions per family
  uint32_t supported = 0;                                       // all supported contributions
};
struct NdOvStepCursor {
  uint32_t turn = 0;                                // next index into kNdOvStepFamilies
  std::array<uint32_t, kNdOvFamilySlots> within{};  // next candidate per family
};
// True: family / ordinal set. False: no plan or no candidate (the caller falls back to the
// old global ordinal; the cursor is unchanged).
inline bool NdOvStepPick(const NdOvStepPlan& plan, NdOvStepCursor& cursor, uint8_t& family,
                         uint32_t& ordinal) {
  if (!plan.valid) return false;
  const uint32_t n = uint32_t(kNdOvStepFamilies.size());
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t turn = (cursor.turn + i) % n;
    const uint8_t f = kNdOvStepFamilies[turn];
    const auto& c = plan.cands[f];
    if (c.empty()) continue;
    family = f;
    ordinal = c[cursor.within[f] % c.size()];
    ++cursor.within[f];
    cursor.turn = (turn + 1) % n;
    return true;
  }
  return false;
}

// A conservative rect [x0, x1) x [y0, y1) (NdSphereRect; x0 > x1 = all pixels) meets the
// window [x, x + w) x [y, y + h)?
inline bool NdOvRectHitsWindow(const float rect[4], int32_t x, int32_t y, uint32_t w, uint32_t h) {
  if (!(rect[0] <= rect[2])) return true;  // all pixels (or NaN: be conservative)
  if (!(rect[1] <= rect[3])) return true;
  const double x0 = x, y0 = y, x1 = double(x) + w, y1 = double(y) + h;
  return double(rect[0]) < x1 && double(rect[2]) > x0 && double(rect[1]) < y1 &&
         double(rect[3]) > y0;
}

// ---------------------------------------------------------------------------------------
// R1b D9 rest. A sphere rect that meets the window does not make a light change a pixel
// (25 of 36 step samples empty; ps6 got 1 px). The step candidates now come from the last
// chain sample's per-light `touched` (NdOvStats::light[order * 4 + 0]: px whose
// primary-model RGB the light changed in the replay) of its P1 lights, by family ordinal
// (the same numbering NdOvBuildStepPlan / NdOvCheck use), most touched px first. The window
// plan stays the fallback when no rotation family has a touched candidate.
struct NdOvTouchedLight {
  uint8_t family = 0xFF;    // NdFamily of a step-supported local (0xFF: not step-supported)
  uint32_t ordinal = 0;     // family ordinal in the block (title order)
  uint32_t touched = 0;     // NdOvStats::light[order * 4 + 0] of the chain sample
};
struct NdOvStepTouched {
  bool valid = false;       // built from a chain sample's P1 (some family may still be empty)
  uint32_t sample = 0;      // that chain sample
  std::array<std::vector<uint32_t>, kNdOvFamilySlots> cands;  // ordinals, touched desc, ordinal asc
  std::array<uint64_t, kNdOvFamilySlots> px{};                 // touched px summed per family
};
inline NdOvStepTouched NdOvStepTouchedFrom(uint32_t sample, std::vector<NdOvTouchedLight> lights) {
  NdOvStepTouched t;
  t.valid = true;
  t.sample = sample;
  std::stable_sort(lights.begin(), lights.end(), [](const NdOvTouchedLight& a, const NdOvTouchedLight& b) {
    return a.touched != b.touched ? a.touched > b.touched : a.ordinal < b.ordinal;
  });
  for (const NdOvTouchedLight& l : lights) {
    if (l.family >= kNdOvFamilySlots || !l.touched) continue;
    std::vector<uint32_t>& c = t.cands[l.family];
    if (std::find(c.begin(), c.end(), l.ordinal) != c.end()) continue;
    c.push_back(l.ordinal);
    t.px[l.family] += l.touched;
  }
  return t;
}
// The touched candidates of family f that the current plan can still reach (ordinal <
// the family's supported contributions in the last block seen, when that plan is valid).
inline std::vector<uint32_t> NdOvStepTouchedCands(const NdOvStepPlan& plan, const NdOvStepTouched& touched,
                                                  uint8_t f) {
  std::vector<uint32_t> out;
  if (!touched.valid || f >= kNdOvFamilySlots) return out;
  for (uint32_t j : touched.cands[f])
    if (!plan.valid || j < plan.count[f]) out.push_back(j);
  return out;
}
enum class NdOvStepSource : uint8_t { kNone, kTouched, kWindow };
inline const char* NdOvStepSourceName(NdOvStepSource s) {
  switch (s) {
    case NdOvStepSource::kTouched: return "touched";
    case NdOvStepSource::kWindow: return "window";
    default: return "ordinal";  // the caller's global-ordinal fallback
  }
}
// Rotation as NdOvStepPick, but over the touched candidates; when no rotation family has
// one (no chain readback yet, or nothing touched), the window plan (NdOvStepPick).
inline NdOvStepSource NdOvStepPickTouched(const NdOvStepPlan& plan, const NdOvStepTouched& touched,
                                          NdOvStepCursor& cursor, uint8_t& family, uint32_t& ordinal) {
  const uint32_t n = uint32_t(kNdOvStepFamilies.size());
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t turn = (cursor.turn + i) % n;
    const uint8_t f = kNdOvStepFamilies[turn];
    const std::vector<uint32_t> c = NdOvStepTouchedCands(plan, touched, f);
    if (c.empty()) continue;
    family = f;
    ordinal = c[cursor.within[f] % c.size()];
    ++cursor.within[f];
    cursor.turn = (turn + 1) % n;
    return NdOvStepSource::kTouched;
  }
  return NdOvStepPick(plan, cursor, family, ordinal) ? NdOvStepSource::kWindow : NdOvStepSource::kNone;
}
// Why each rotation family has (no) candidate: "fam:<touched>/<window>/<supported>:<why>"
// joined by ','. why: touched (has touched candidates), window (no chain data; window
// candidates), untouched (in the window, but changed no pixel in chain n=touched.sample),
// no-window (in the block, no sphere rect meets the window), absent (no supported light of
// the family in the last block), no-plan (no block planned yet).
inline std::string NdOvStepWhyText(const NdOvStepPlan& plan, const NdOvStepTouched& touched) {
  std::string text;
  char buf[96];
  for (uint8_t f : kNdOvStepFamilies) {
    const size_t t = NdOvStepTouchedCands(plan, touched, f).size();
    const size_t w = plan.valid ? plan.cands[f].size() : 0;
    const uint32_t s = plan.valid ? plan.count[f] : 0;
    const char* why = t                ? "touched"
                      : !plan.valid    ? "no-plan"
                      : !s             ? "absent"
                      : !w             ? "no-window"
                      : touched.valid  ? "untouched"
                                       : "window";
    std::snprintf(buf, sizeof(buf), "%s%s:%zu/%zu/%u:%s", text.empty() ? "" : ",", NdFamilyName(f), t,
                  w, s, why);
    text += buf;
  }
  return text;
}

// ---------------------------------------------------------------------------------------
// D10. "m0/../m5" ratios exact / px; "-" when px == 0 (nothing compared).
inline std::string NdOvRatioText(const std::array<uint64_t, kNdOvModelCount>& exact, uint64_t px) {
  if (!px) return "-";
  std::string text;
  char buf[32];
  for (uint32_t m = 0; m < kNdOvModelCount; ++m) {
    std::snprintf(buf, sizeof(buf), "%s%.6f", m ? "/" : "", double(exact[m]) / double(px));
    text += buf;
  }
  return text;
}

// ---------------------------------------------------------------------------------------
// R1 fix D2 (the P0 base W0 was copied before the scope's PrepareSurfaceContent and
// load-op; the sky px of the windscreen, which the sun's stencil test rejects, kept an old
// frame in the base but the scope's clear value 0 in the real HDR). What the base window
// copy taken at a draw into the HDR (S0, S1, B) holds = the HDR content that draw's scope
// begins with:
//   kCurrent  the HDR held its placement's current content (the scope loads it);
//   kOwner    PrepareSurfaceContent materialized it from the placement owner right before
//             the copy (the scope then loads it);
//   kClear    no content: the scope load-op CLEARs it to the GS clear value (0, 0, 0, 1);
//             the copy is skipped and the shader's base is kNdOvBaseClear (RGBA16 bits
//             kNdOvClearPixel); the host reads the same constant;
//   kDetached the HDR is not an attachment of that draw (a mark): copied as it is.
enum class NdOvBaseMode : uint8_t { kCurrent, kOwner, kClear, kDetached };
constexpr uint32_t kNdOvBaseModeCount = 4;
inline const char* NdOvBaseModeName(NdOvBaseMode m) {
  switch (m) {
    case NdOvBaseMode::kCurrent: return "current";
    case NdOvBaseMode::kOwner: return "owner";
    case NdOvBaseMode::kClear: return "clear";
    case NdOvBaseMode::kDetached: return "detached";
  }
  return "?";
}

// RGB equal as the shader's `touched` / ndRgbEqual compares (ndUlp16 == 0 on R, G and B:
// +0 == -0, any NaN == any NaN). Pixels are RGBA16F, 4 x uint16 (R, G, B, A).
inline bool NdOvRgbEqual16(const uint8_t* a, const uint8_t* b) {
  uint16_t x[4], y[4];
  std::memcpy(x, a, 8);
  std::memcpy(y, b, 8);
  return ndUlp16(x[0], y[0]) == 0 && ndUlp16(x[1], y[1]) == 0 && ndUlp16(x[2], y[2]) == 0;
}
inline uint64_t NdOvPixelBits(const uint8_t* p) {  // R << 48 | G << 32 | B << 16 | A
  uint16_t h[4];
  std::memcpy(h, p, 8);
  return (uint64_t(h[0]) << 48) | (uint64_t(h[1]) << 32) | (uint64_t(h[2]) << 16) | h[3];
}

// D2: the S0 stencil (ST) against what the real globals wrote, one P0 sample. st: one byte
// per px; base: 8 bytes per px, or null for the clear base (kNdOvClearPixel); real: 8 bytes
// per px; packed: the first global's NdGpuPackStencil word. written = the real RGB differs
// from the base RGB (as `touched` compares; was an 8-byte memcmp, which also counted px whose
// alpha alone changed); written_rgba keeps the old RGBA count. unwritten (p0_unwritten) =
// px the test passes whose real RGB equals the base RGB. fail_top: the most frequent real
// RGBA16 values among the px the test rejects (at most 3; 64 distinct values tracked, the
// rest in fail_other); fail_eq_base: rejected px whose real RGBA equals the base.
struct NdOvStencilScan {
  uint64_t px = 0, written = 0, written_rgba = 0, pass = 0, written_fail = 0, unwritten = 0;
  uint64_t fail = 0, fail_eq_base = 0, fail_other = 0;
  bool test = false;
  uint32_t func = 0, ref = 0, mask = 0;
  std::array<uint32_t, 256> hist_px{}, hist_written{}, hist_pass{};
  std::vector<std::pair<uint64_t, uint64_t>> fail_top;  // (R<<48|G<<32|B<<16|A, px)
};
inline NdOvStencilScan NdOvScanStencil(const uint8_t* st, const uint8_t* base, const uint8_t* real,
                                       uint64_t px, uint32_t packed) {
  NdOvStencilScan r;
  r.px = px;
  r.test = (packed & 1u) != 0;
  r.func = (packed >> 1) & 7u;
  r.ref = (packed >> 8) & 0xFFu;
  r.mask = (packed >> 16) & 0xFFu;
  uint8_t clear[8];
  std::memcpy(clear, kNdOvClearPixel, 8);
  std::vector<std::pair<uint64_t, uint64_t>> seen;  // distinct failing real values
  size_t last = 0;
  for (uint64_t i = 0; i < px; ++i) {
    const uint32_t b = st[i];
    const uint8_t* bp = base ? base + i * 8 : clear;
    const uint8_t* rp = real + i * 8;
    const bool w = !NdOvRgbEqual16(bp, rp);
    const bool p = !r.test || NdCompare(r.func, r.ref & r.mask, b & r.mask);
    ++r.hist_px[b];
    r.hist_written[b] += w;
    r.hist_pass[b] += p;
    r.written += w;
    r.written_rgba += std::memcmp(bp, rp, 8) != 0;
    r.pass += p;
    r.written_fail += w && !p;
    r.unwritten += p && !w;
    if (p) continue;
    ++r.fail;
    r.fail_eq_base += std::memcmp(bp, rp, 8) == 0;
    const uint64_t v = NdOvPixelBits(rp);
    if (last < seen.size() && seen[last].first == v) {
      ++seen[last].second;
      continue;
    }
    size_t k = 0;
    while (k < seen.size() && seen[k].first != v) ++k;
    if (k < seen.size()) {
      ++seen[k].second;
      last = k;
    } else if (seen.size() < 64) {
      seen.emplace_back(v, 1);
      last = seen.size() - 1;
    } else {
      ++r.fail_other;
    }
  }
  std::stable_sort(seen.begin(), seen.end(),
                   [](const auto& a, const auto& b) { return a.second > b.second; });
  for (size_t k = 0; k < seen.size(); ++k) {
    if (k < 3) r.fail_top.push_back(seen[k]);
    else r.fail_other += seen[k].second;
  }
  return r;
}
// "RRRRGGGGBBBBAAAA:n,..." (hex fp16 bits) or "-".
inline std::string NdOvFailRealText(const NdOvStencilScan& r) {
  if (r.fail_top.empty()) return "-";
  std::string text;
  char buf[48];
  for (const auto& [v, n] : r.fail_top) {
    std::snprintf(buf, sizeof(buf), "%s%016llX:%llu", text.empty() ? "" : ",",
                  static_cast<unsigned long long>(v), static_cast<unsigned long long>(n));
    text += buf;
  }
  return text;
}

// ---------------------------------------------------------------------------------------
// R1 fix D18. validate_flags bits 17-20 -> the shadow margin code e of the push flags
// (margin 2^-e shadow-map texels): 0 -> 5 (the default 1/32 texel), 15 -> 0 (off), else e.
inline uint32_t NdOvShadowMarginCode(uint32_t validate_flags) {
  const uint32_t v = (validate_flags >> 17) & 0xFu;
  if (v == 0) return 5;
  if (v == 15) return 0;
  return v;
}
// The P0 aux word of a dump (nd_ov.comp, kNdOvSunPart): ULP, last toucher, PCF taps / edge.
inline uint32_t NdOvAuxP0Last(uint32_t aux) { return (aux >> 16) & 0xFFu; }  // 0xFF none
inline uint32_t NdOvAuxP0Taps(uint32_t aux) { return (aux >> 24) & 0xFu; }   // bit k: tap k lit
inline bool NdOvAuxP0Edge(uint32_t aux) { return (aux >> 28) & 1u; }
inline bool NdOvAuxP0Pcf(uint32_t aux) { return (aux >> 29) & 1u; }
inline bool NdOvAuxP0Env(uint32_t aux) { return (aux >> 30) & 1u; }  // R1c D19: env edge

// ---------------------------------------------------------------------------------------
// R1 follow-ups after.
//
// D19 (1) ray bracket and (2) env edge: push flag bits of nd_ov.comp only (its #defines of the
// same names; nd_gpu_types.h owns bits 0-5 and 8-15).
enum : uint32_t {
  kNdOvBracketRay = 1u << 6,  // the bracket evaluations also move the analytic ray k fp32 ULP
  kNdOvBracketNoP = 1u << 7,  // ... and not the world position P (with kNdOvBracketRay: ray only)
  kNdOvEnvMarginShift = 16,   // bits 16-19 = e: env-edge margin 2^-e texels (0 off)
  kNdOvEnvMarginMask = 0xFu << 16,
};
static_assert(((kNdOvBracketRay | kNdOvBracketNoP | kNdOvEnvMarginMask) &
               (kNdOvSunPart | kNdOvAlphaInformational | kNdOvFlipY | kNdOvNoEarlyOut |
                kNdOvWriteImages | kNdOvBaseClear | kNdOvBracketMask | kNdOvShadowMarginMask)) == 0,
              "D19 push flags overlap nd_gpu_types.h");
constexpr uint32_t NdOvEnvMarginFlags(uint32_t e) { return (e & 0xFu) << kNdOvEnvMarginShift; }

// validate_flags bits 8-11 -> the bracket k (fp32 ULP; 0 -> the default 1, 15 -> 0 off).
inline uint32_t NdOvBracketK(uint32_t validate_flags) {
  const uint32_t v = (validate_flags >> 8) & 0xFu;
  return v == 0 ? 1u : (v == 0xFu ? 0u : v);
}
// validate_flags bit 13: the bracket also moves the ray (D19 (1)); bit 14 with bit 13: the ray
// only (P stays). 0 = P (amendment C1, as before), 1 = P and ray, 2 = ray only. Bit 14 alone
// is ignored (it would leave nothing to move).
inline uint32_t NdOvBracketRayMode(uint32_t validate_flags) {
  if (!(validate_flags & (1u << 13))) return 0;
  return (validate_flags & (1u << 14)) ? 2u : 1u;
}
inline const char* NdOvBracketRayModeName(uint32_t mode) {
  return mode == 1 ? "p+ray" : mode == 2 ? "ray" : "p";
}
// The push bits of the bracket: k (bits 8-11) and the ray / no-P bits.
inline uint32_t NdOvBracketPushFlags(uint32_t validate_flags) {
  const uint32_t k = NdOvBracketK(validate_flags);
  if (!k) return 0;
  const uint32_t mode = NdOvBracketRayMode(validate_flags);
  return NdOvBracketFlags(k) | (mode ? kNdOvBracketRay : 0u) | (mode == 2 ? kNdOvBracketNoP : 0u);
}
// validate_flags bits 21-24 -> the env-edge margin code e (2^-e texels of the sampled mip):
// 0 -> 12 (the default, ~2.4e-4 texel), 15 -> 0 (off), else e.
constexpr uint32_t kNdOvEnvMarginDefault = 12;
inline uint32_t NdOvEnvMarginCode(uint32_t validate_flags) {
  const uint32_t v = (validate_flags >> 21) & 0xFu;
  if (v == 0) return kNdOvEnvMarginDefault;
  if (v == 15) return 0;
  return v;
}

// The env-edge counters live in NdOvStats::reserved2[0..2] (nd_ov.comp ND_ST_ENV = shadow + 8):
// 0 env-edge px (an applied light's main evaluation had a stage-6 lookup on an env edge),
// 1 env-edge px that are not shadow edges with ULP > 2 (so shadow[4] - env[1] = gt2 px off
// both edges), 2 max ULP of the px off both edges (a max).
static_assert(offsetof(NdOvStats, reserved2) == offsetof(NdOvStats, shadow) + 8 * 4 &&
                  sizeof(NdOvStats::reserved2) == 3 * 4,
              "NdOvStats env words");
inline uint32_t NdOvEnvEdgePx(const NdOvStats& st) { return st.reserved2[0]; }
inline uint32_t NdOvEnvEdgeGt2(const NdOvStats& st) { return st.reserved2[1]; }
inline uint32_t NdOvOffEdgesMax(const NdOvStats& st) { return st.reserved2[2]; }
inline uint32_t NdOvOffEdgesGt2(const NdOvStats& st) {
  return st.shadow[4] >= st.reserved2[1] ? st.shadow[4] - st.reserved2[1] : 0u;
}
// (NdOvStatsCheck checks env[0] <= px, env[1] <= env[0], env[1] <= shadow[4], env[2] <= shadow[5].)

// G5 crit. 3: the P1 dump is chosen at readback. gt2 = compared px whose primary-model max RGB
// ULP is > 2 (bins 3..11 of hist_rgb, class mismatches included).
inline uint64_t NdOvGt2Px(const NdOvStats& st, uint32_t primary) {
  if (primary >= kNdOvModelCount) return 0;
  uint64_t n = 0;
  for (uint32_t b = 3; b < kNdOvBinCount; ++b) n += st.hist_rgb[primary * kNdOvBinCount + b];
  return n;
}
constexpr uint32_t kNdOvDumpMinGt2 = 5;      // n=35 dumped with gt2 0, n=36 had 10
constexpr uint32_t kNdOvDumpMaxDefer = 100;  // then the next P1 is written anyway (forced)
enum class NdOvDumpChoice : uint8_t { kWrite, kDefer, kForced };
// deferred = P1 dump samples already passed over for this request.
inline NdOvDumpChoice NdOvP1DumpChoice(uint64_t gt2, uint32_t deferred,
                                       uint32_t min_gt2 = kNdOvDumpMinGt2,
                                       uint32_t max_defer = kNdOvDumpMaxDefer) {
  if (gt2 >= min_gt2) return NdOvDumpChoice::kWrite;
  return deferred >= max_defer ? NdOvDumpChoice::kForced : NdOvDumpChoice::kDefer;
}

}  // namespace quest_nd
