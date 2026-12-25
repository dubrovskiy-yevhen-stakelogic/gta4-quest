// GPU-POST-FUSE stage 0: the statistics and the verdict of the tolerance oracle. The output may differ from
// today's by an explicit, measured tolerance (max <= 1 code per RGB channel, no pixel >= 2 codes, no
// connected >= 2 area, share and mean gates); quality levers stay forbidden.
//
// Pure: std only, no Vulkan or renderer types (host test tests/nd_tol_stats_tests.cpp,
// tests/run_tol_stats_tests.sh). Included at global scope (tests) and inside namespace
// rex::graphics::gta4_native (through nd_fog_logic.h / nd_fog.inc): only headers graphics_system.cpp has
// included before its namespace (quest/tools/nd/syntax_check.sh checks both modes); every function inline;
// no <cstdio> (numbers are formatted by hand).
//
// UNIT (section 2.1): an 8-bit code per channel. Float images: code(x) = floor(clamp(x, 0, 1) * 255 + 0.5)
// in fp32 (the quantisation of T7 bit 64; the clamp is mandatory, 1.5.4); NaN -> code 0 (the clamp of a
// NaN is undefined in GLSL; both sides are mapped alike). RGBA8: the byte. d_c = code_new - code_ref.
//
// STATISTICS (section 2.2), over a window [x0, x1) x [y0, y1) of one eye (empty = the whole image):
//   px, diff_px (a pixel with an RGB |d| >= 1), share_ppm, max = r,g,b,a (alpha reported, never gated),
//   ge2 (a pixel with an RGB |d| >= 2), cc2 (the largest 4-connected area of such pixels), bbox2,
//   mean_abs_milli (mean RGB |d| per pixel and channel, in 1/1000 code), mu = r,g,b (signed mean),
//   histogram of the per-pixel RGB max |d|: h1 h2 h3_4 h5_8 hgt8, exact_px (bit-identical pixels).
//   (RGB decides diff_px / ge2 / cc2 / the histogram: alpha is reported only, section 2.3.)
// fp16 sources (L1) in addition, per RGB channel pair (ha, hb):
//   * both |v| <= 2^-14 (bits & 0x7FFF <= 0x0400): equal (0 ULP, not special);
//   * otherwise special when either side is NaN / Inf, either |v| >= 32752 (bits & 0x7FFF >= 0x77FF), or
//     exactly one side is 0;
//   * otherwise the ULP distance: |ord(ha) - ord(hb)|, ord(h) = sign ? -(h & 0x7FFF): (h & 0x7FFF) (ordered
//     through zero: +0 and -0 are 0 apart, 0x0001 and 0x8001 are 2 apart);
//   specials (pixels with a special channel, identical pixels included: what section 2.2 lists),
//   specials_diff (the same among pixels that differ: what the gate uses - an identical pixel is no
//   approximation error), ulp_max / ulp_h1 / ulp_h2 / ulp_gt2 (non-special differing pixels by their RGB
//   max ULP), rel_max_ppm (max |a - b| / max(|a|, |b|) over non-special channels).
//
// NEGATIVE CONTROLS (section 2.4), applied by the comparison itself (no GPU work):
//   neg 1 shift: the reference is read one texel to the right (x + 1, clamped to the image) - must fail;
//   neg 2 block: in one 32 x 32 block at the window's centre the new G code is set to ref G + 2 - must
//          give ge2 == cc2 == 1024 exactly (on an otherwise passing pair) and TOL_FAIL.
//
// VERDICT (section 2.3): TOL_PASS | TOL_FAIL | EXACT | CONTROL_OK | CONTROL_FAILED | INVALID | INCONCLUSIVE.
// Per sample (one eye) the verdict gates only what holds in every sample and every condition: max RGB <= 1,
// ge2 == 0, cc2 == 0, share <= 1 % (10000 ppm, the worst-sample gate); failing gates are named in `why`
// (max,ge2,cc2,share). The rest of section 2.3 is judged over many samples or depends on the condition, so
// the sample only flags it in `diag` (NdTolDiagnostics; tol_report.py applies the gates):
//   mu       |mu_c| > 0.005 in this sample - the gate is on the MEAN mu over the samples (a one-signed +-1
//            over 0.5..1 % of one sample's pixels passes the share gate and must not fail alone);
//   ulp      fp16 ULP > 2 on a non-special pixel - L1 diagnostics (doc stage 1: a fixed-point fp16 filter
//            gives several ULP everywhere, "still within tolerance": report, never a kill);
//   specials specials_diff > 100 ppm - the kill BY DAY only (night lamps near fp16 overflow are reported
//            only, section 2.3); the day gate 10 ppm, the mean share 0.25 % are tol_report.py's too.
// INCONCLUSIVE (an eye missing) is the caller's / report's.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

// ---- units -----------------------------------------------------------------------------------------------
inline float NdTolHalfToFloat(uint16_t h) {
  const uint32_t sign = uint32_t(h & 0x8000u) << 16;
  const uint32_t exp = (h >> 10) & 0x1Fu, man = h & 0x3FFu;
  uint32_t bits;
  if (exp == 0) {
    if (!man) {
      bits = sign;
    } else {  // subnormal: normalise
      uint32_t e = 113, m = man;  // 127 - 15 + 1
      while (!(m & 0x400u)) {
        m <<= 1;
        --e;
      }
      bits = sign | (e << 23) | ((m & 0x3FFu) << 13);
    }
  } else if (exp == 0x1F) {
    bits = sign | 0x7F800000u | (man << 13);
  } else {
    bits = sign | ((exp + 112u) << 23) | (man << 13);
  }
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}
// code(x) = floor(clamp(x, 0, 1) * 255 + 0.5) in fp32; NaN -> 0.
inline uint32_t NdTolCode(float x) {
  if (!(x == x)) return 0;  // NaN
  const float c = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
  const float t = c * 255.0f + 0.5f;
  const uint32_t k = uint32_t(t);  // t >= 0.5: truncation == floor
  return k > 255u ? 255u : k;
}
// Ordered integer of an fp16 bit pattern (through zero).
inline int32_t NdTolHalfOrder(uint16_t h) { return (h & 0x8000u) ? -int32_t(h & 0x7FFFu) : int32_t(h & 0x7FFFu); }
inline uint32_t NdTolHalfUlp(uint16_t a, uint16_t b) {
  const int32_t d = NdTolHalfOrder(a) - NdTolHalfOrder(b);
  return uint32_t(d < 0 ? -d : d);
}
// One RGB channel pair of fp16 values: 0 = compared (ulp set), 1 = equal by the tiny rule, 2 = special.
inline uint32_t NdTolHalfPair(uint16_t a, uint16_t b, uint32_t* ulp) {
  const uint32_t aa = a & 0x7FFFu, ab = b & 0x7FFFu;
  *ulp = 0;
  if (aa <= 0x0400u && ab <= 0x0400u) return 1;
  if (aa >= 0x77FFu || ab >= 0x77FFu) return 2;  // >= 32752 (Inf 0x7C00 / NaN above it included)
  if ((aa == 0) != (ab == 0)) return 2;
  *ulp = NdTolHalfUlp(a, b);
  return 0;
}

enum class NdTolFormat : uint8_t { kRgba8, kRgba16f, kRgba32f };
inline uint32_t NdTolBytes(NdTolFormat f) { return f == NdTolFormat::kRgba8 ? 4u : f == NdTolFormat::kRgba16f ? 8u : 16u; }

struct NdTolRect {
  uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Empty() const { return x1 <= x0 || y1 <= y0; }
};

inline constexpr uint32_t kNdTolNegNone = 0, kNdTolNegShift = 1, kNdTolNegBlock = 2;
inline constexpr uint32_t kNdTolBlock = 32;  // neg 2: 32 x 32 texels of channel G

// ---- statistics ------------------------------------------------------------------------------------------
struct NdTolStats {
  bool valid = false;
  bool f16 = false;
  uint32_t neg = 0;
  NdTolRect window;  // the compared window (clamped)
  uint64_t px = 0, diff_px = 0, exact_px = 0, ge2 = 0, cc2 = 0;
  std::array<uint32_t, 4> max{};
  std::array<int64_t, 4> sum_signed{};
  uint64_t sum_abs_rgb = 0;
  std::array<uint64_t, 5> hist{};  // RGB max |d|: 1, 2, 3-4, 5-8, > 8
  bool has_bbox2 = false;
  uint32_t bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
  // fp16
  uint64_t specials = 0, specials_diff = 0;
  uint32_t ulp_max = 0;
  uint64_t ulp_h1 = 0, ulp_h2 = 0, ulp_gt2 = 0;
  double rel_max = 0.0;

  double SharePpm() const { return px ? double(diff_px) * 1e6 / double(px) : 0.0; }
  double MeanAbsMilli() const { return px ? double(sum_abs_rgb) * 1000.0 / (3.0 * double(px)) : 0.0; }
  double Mu(uint32_t c) const { return px && c < 4 ? double(sum_signed[c]) / double(px) : 0.0; }
  double SpecialsPpm() const { return px ? double(specials) * 1e6 / double(px) : 0.0; }
  double SpecialsDiffPpm() const { return px ? double(specials_diff) * 1e6 / double(px) : 0.0; }
  uint32_t MaxRgb() const { return std::max(max[0], std::max(max[1], max[2])); }
  bool Exact() const { return valid && px && exact_px == px; }
};

namespace nd_tol_detail {
// code() of every fp16 pattern (64 KiB, built once, thread-safe): the oracle compares two eyes of
// 1440 x 1488 on the CPU after the slot fence, where every differing pixel needs 8 codes.
inline const uint8_t* HalfCodes() {
  static const std::vector<uint8_t> table = [] {
    std::vector<uint8_t> t(65536);
    for (uint32_t h = 0; h < 65536; ++h) t[h] = uint8_t(NdTolCode(NdTolHalfToFloat(uint16_t(h))));
    return t;
  }();
  return table.data();
}
// The fp32 value of every fp16 pattern (256 KiB, built once).
inline const float* HalfFloats() {
  static const std::vector<float> table = [] {
    std::vector<float> t(65536);
    for (uint32_t h = 0; h < 65536; ++h) t[h] = NdTolHalfToFloat(uint16_t(h));
    return t;
  }();
  return table.data();
}
// Codes of one pixel (RGBA) and, for fp16, the half bits.
inline void Codes(const uint8_t* p, NdTolFormat f, uint32_t c[4]) {
  switch (f) {
    case NdTolFormat::kRgba8:
      for (uint32_t k = 0; k < 4; ++k) c[k] = p[k];
      break;
    case NdTolFormat::kRgba16f: {
      const uint8_t* table = HalfCodes();
      for (uint32_t k = 0; k < 4; ++k) {
        uint16_t h;
        std::memcpy(&h, p + k * 2, 2);
        c[k] = table[h];
      }
      break;
    }
    case NdTolFormat::kRgba32f:
      for (uint32_t k = 0; k < 4; ++k) {
        float v;
        std::memcpy(&v, p + k * 4, 4);
        c[k] = NdTolCode(v);
      }
      break;
  }
}
inline bool HalfSpecialAlone(const uint8_t* p) {  // an identical pixel: |v| >= 32752 / Inf / NaN in RGB
  for (uint32_t k = 0; k < 3; ++k) {
    uint16_t h;
    std::memcpy(&h, p + k * 2, 2);
    if ((h & 0x7FFFu) >= 0x77FFu) return true;
  }
  return false;
}
// Largest 4-connected component of `cells` (indices into a w x h grid).
inline uint64_t LargestComponent(const std::vector<uint32_t>& cells, uint32_t w, uint32_t h) {
  if (cells.empty() || !w || !h) return 0;
  std::vector<uint8_t> mask(size_t(w) * h, 0);
  for (uint32_t i : cells) mask[i] = 1;
  std::vector<uint32_t> stack;
  uint64_t best = 0;
  for (uint32_t start : cells) {
    if (mask[start] != 1) continue;
    mask[start] = 2;
    stack.assign(1, start);
    uint64_t n = 0;
    while (!stack.empty()) {
      const uint32_t i = stack.back();
      stack.pop_back();
      ++n;
      const uint32_t x = i % w, y = i / w;
      const uint32_t next[4] = {x > 0 ? i - 1 : UINT32_MAX, x + 1 < w ? i + 1 : UINT32_MAX,
                                y > 0 ? i - w : UINT32_MAX, y + 1 < h ? i + w : UINT32_MAX};
      for (uint32_t j : next)
        if (j != UINT32_MAX && mask[j] == 1) {
          mask[j] = 2;
          stack.push_back(j);
        }
    }
    best = std::max(best, n);
  }
  return best;
}
}  // namespace nd_tol_detail

// Every pixel of the window is compared (NdTolCompare). NdTolCompareIf takes a pixel predicate `in(x, y)`
// instead - a pixel it refuses is not compared and not counted (px, exact_px, ... cover the accepted pixels
// only; the window, the neg 2 block and cc2's grid stay the window's).
struct NdTolAllPixels {
  static constexpr bool kAll = true;
  bool operator()(uint32_t, uint32_t) const { return true; }
};

// `a` = the new path's image, `b` = the reference (today's path); both `width` x `height` of `format`,
// rows `row_a` / `row_b` bytes apart. `window` is clamped to the image (empty = the whole image).
template <typename In>
inline NdTolStats NdTolCompareIf(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height, size_t row_a,
                                 size_t row_b, NdTolFormat format, NdTolRect window, uint32_t neg, const In& in) {
  using namespace nd_tol_detail;
  constexpr bool kAll = std::is_same_v<In, NdTolAllPixels>;
  (void)in;
  NdTolStats s;
  const uint32_t bpp = NdTolBytes(format);
  s.f16 = format == NdTolFormat::kRgba16f;
  s.neg = neg;
  if (!a || !b || !width || !height || row_a < size_t(width) * bpp || row_b < size_t(width) * bpp) return s;
  if (window.Empty()) window = {0, 0, width, height};
  window.x1 = std::min(window.x1, width);
  window.y1 = std::min(window.y1, height);
  if (window.Empty()) return s;
  s.window = window;
  s.valid = true;
  const uint32_t ww = window.x1 - window.x0, wh = window.y1 - window.y0;
  // neg 2: the block at the window's centre (clipped by a window smaller than 32 x 32: the control then
  // cannot reach 1024 and reports CONTROL_FAILED).
  const uint32_t kx0 = window.x0 + (ww > kNdTolBlock ? (ww - kNdTolBlock) / 2 : 0);
  const uint32_t ky0 = window.y0 + (wh > kNdTolBlock ? (wh - kNdTolBlock) / 2 : 0);
  const uint32_t kx1 = std::min(kx0 + kNdTolBlock, window.x1), ky1 = std::min(ky0 + kNdTolBlock, window.y1);
  std::vector<uint32_t> cells2;  // ge2 pixels, window-relative indices (cc2)
  // (Local accumulators: the image bytes are read through uint8_t pointers, which may alias `s`.)
  const uint8_t* const code16 = s.f16 ? HalfCodes() : nullptr;
  const float* const float16 = s.f16 ? HalfFloats() : nullptr;
  uint64_t px = 0, exact = 0, diff = 0, ge2 = 0, sum_abs = 0, specials = 0, specials_diff = 0;
  uint64_t ulp_h1 = 0, ulp_h2 = 0, ulp_gt2 = 0;
  uint64_t hist[5] = {};
  uint32_t mx[4] = {}, ulp_max = 0;
  int64_t sum_signed[4] = {};
  float rel_num_max = 0.0f;
  bool has_bbox = false;
  uint32_t bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
  const auto codes = [&](const uint8_t* p, uint32_t c[4]) {
    if (code16) {
      uint16_t h[4];
      std::memcpy(h, p, 8);
      for (uint32_t k = 0; k < 4; ++k) c[k] = code16[h[k]];
    } else {
      Codes(p, format, c);
    }
  };
  for (uint32_t y = window.y0; y < window.y1; ++y) {
    const uint8_t* ra = a + size_t(y) * row_a;
    const uint8_t* rb = b + size_t(y) * row_b;
    const bool block_row = neg == kNdTolNegBlock && y >= ky0 && y < ky1;
    // Fast path: the row segment is bit-identical (no control touches it; every pixel compared).
    bool fast_row = false;
    if constexpr (kAll)
      fast_row = neg != kNdTolNegShift && !block_row &&
                 std::memcmp(ra + size_t(window.x0) * bpp, rb + size_t(window.x0) * bpp, size_t(ww) * bpp) == 0;
    if (fast_row) {
      px += ww;
      exact += ww;
      if (code16)
        for (uint32_t x = window.x0; x < window.x1; ++x) specials += HalfSpecialAlone(ra + size_t(x) * bpp);
      continue;
    }
    for (uint32_t x = window.x0; x < window.x1; ++x) {
      const uint8_t* pa = ra + size_t(x) * bpp;
      const uint32_t xr = neg == kNdTolNegShift ? std::min(x + 1, width - 1) : x;
      const uint8_t* pb = rb + size_t(xr) * bpp;
      const bool in_block = block_row && x >= kx0 && x < kx1;
      if constexpr (!kAll) {
        if (!in(x, y)) continue;
      }
      ++px;
      if (!in_block && std::memcmp(pa, pb, bpp) == 0) {
        ++exact;
        if (code16) specials += HalfSpecialAlone(pa);
        continue;
      }
      uint32_t cn[4], cr[4];
      codes(pa, cn);
      codes(pb, cr);
      if (in_block) cn[1] = cr[1] + 2;  // (not clamped: |d_G| is exactly 2)
      uint32_t m = 0;
      for (uint32_t c = 0; c < 4; ++c) {
        const int32_t d = int32_t(cn[c]) - int32_t(cr[c]);
        const uint32_t ad = uint32_t(d < 0 ? -d : d);
        mx[c] = std::max(mx[c], ad);
        sum_signed[c] += d;
        if (c < 3) {
          sum_abs += ad;
          m = std::max(m, ad);
        }
      }
      if (m >= 1) {
        ++diff;
        ++hist[m == 1 ? 0 : m == 2 ? 1 : m <= 4 ? 2 : m <= 8 ? 3 : 4];
      }
      if (m >= 2) {
        ++ge2;
        if (!has_bbox) {
          has_bbox = true;
          bx0 = bx1 = x;
          by0 = by1 = y;
        }
        bx0 = std::min(bx0, x);
        by0 = std::min(by0, y);
        bx1 = std::max(bx1, x + 1);
        by1 = std::max(by1, y + 1);
        cells2.push_back((y - window.y0) * ww + (x - window.x0));
      }
      if (code16) {
        bool special = false;
        uint32_t ulp_px = 0;
        uint16_t ha[3], hb[3];
        std::memcpy(ha, pa, 6);
        std::memcpy(hb, pb, 6);
        for (uint32_t c = 0; c < 3; ++c) {
          if (ha[c] == hb[c]) continue;
          uint32_t ulp = 0;
          const uint32_t kind = NdTolHalfPair(ha[c], hb[c], &ulp);
          if (kind == 2) {
            special = true;
            continue;
          }
          if (kind == 0 && ulp) {
            ulp_px = std::max(ulp_px, ulp);
            const float fa = float16[ha[c]], fb = float16[hb[c]];
            const float ma = fa < 0 ? -fa : fa, mb = fb < 0 ? -fb : fb;
            const float den = std::max(ma, mb);
            const float num = fa > fb ? fa - fb : fb - fa;
            if (den > 0.0f && num > rel_num_max * den) rel_num_max = num / den;  // (a division per new maximum)
          }
        }
        if (!special) {
          // (an identical channel can still be special alone: NaN / Inf / >= 32752 on both sides)
          for (uint32_t c = 0; c < 3 && !special; ++c) special = ha[c] == hb[c] && (ha[c] & 0x7FFFu) >= 0x77FFu;
        }
        if (special) {
          ++specials;
          ++specials_diff;
        } else if (ulp_px) {
          ulp_max = std::max(ulp_max, ulp_px);
          ++(ulp_px == 1 ? ulp_h1 : ulp_px == 2 ? ulp_h2 : ulp_gt2);
        }
      }
    }
  }
  s.px = px;
  s.exact_px = exact;
  s.diff_px = diff;
  s.ge2 = ge2;
  s.sum_abs_rgb = sum_abs;
  s.specials = specials;
  s.specials_diff = specials_diff;
  s.ulp_h1 = ulp_h1;
  s.ulp_h2 = ulp_h2;
  s.ulp_gt2 = ulp_gt2;
  s.ulp_max = ulp_max;
  s.rel_max = double(rel_num_max);
  for (uint32_t c = 0; c < 4; ++c) {
    s.max[c] = mx[c];
    s.sum_signed[c] = sum_signed[c];
  }
  for (uint32_t k = 0; k < 5; ++k) s.hist[k] = hist[k];
  s.has_bbox2 = has_bbox;
  s.bx0 = bx0;
  s.by0 = by0;
  s.bx1 = bx1;
  s.by1 = by1;
  s.cc2 = LargestComponent(cells2, ww, wh);
  return s;
}
inline NdTolStats NdTolCompare(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height, size_t row_a,
                               size_t row_b, NdTolFormat format, NdTolRect window, uint32_t neg = kNdTolNegNone) {
  return NdTolCompareIf(a, b, width, height, row_a, row_b, format, window, neg, NdTolAllPixels{});
}

// ---- verdict ---------------------------------------------------------------------------------------------
enum class NdTolVerdict : uint8_t { kTolPass, kTolFail, kExact, kControlOk, kControlFailed, kInvalid, kInconclusive };
inline const char* NdTolVerdictName(NdTolVerdict v) {
  switch (v) {
    case NdTolVerdict::kTolPass: return "TOL_PASS";
    case NdTolVerdict::kTolFail: return "TOL_FAIL";
    case NdTolVerdict::kExact: return "EXACT";
    case NdTolVerdict::kControlOk: return "CONTROL_OK";
    case NdTolVerdict::kControlFailed: return "CONTROL_FAILED";
    case NdTolVerdict::kInvalid: return "INVALID";
    case NdTolVerdict::kInconclusive: return "INCONCLUSIVE";
  }
  return "?";
}
// The sample's role: the candidate (new path against today's), the identity control (must be EXACT), a
// negative control (must fail the tolerance gates), the block control (neg 2: ge2 == cc2 == 1024 exactly).
enum class NdTolRole : uint8_t { kCandidate, kIdentity, kControl, kBlock };
inline const char* NdTolRoleName(NdTolRole r) {
  return r == NdTolRole::kCandidate ? "cand" : r == NdTolRole::kIdentity ? "identity" : r == NdTolRole::kControl ? "control" : "block";
}

struct NdTolGates {
  // the verdict's gates (every sample, every condition)
  uint32_t max_rgb = 1;
  uint64_t ge2 = 0, cc2 = 0;
  double share_ppm = 10000.0;     // 1 % in the worst sample
  // the diagnostic flags (`diag`; the gates are tol_report.py's: mean mu, day-only specials, ULP reported)
  double mu_abs = 0.005;          // codes (the gate is on the mean over the samples)
  uint32_t ulp_max = 2;           // fp16 only
  double specials_kill_ppm = 100.0;  // fp16 only (specials_diff; a kill by day only)
};
// Bits of the failing gates (NdTolFailing: max..share) and of the diagnostic flags (NdTolDiagnostics: mu..).
inline constexpr uint32_t kNdTolWhyMax = 1u, kNdTolWhyGe2 = 2u, kNdTolWhyCc2 = 4u, kNdTolWhyShare = 8u,
                          kNdTolWhyMu = 16u, kNdTolWhyUlp = 32u, kNdTolWhySpecials = 64u;
inline uint32_t NdTolFailing(const NdTolStats& s, const NdTolGates& g = NdTolGates{}) {
  uint32_t why = 0;
  if (s.MaxRgb() > g.max_rgb) why |= kNdTolWhyMax;
  if (s.ge2 > g.ge2) why |= kNdTolWhyGe2;
  if (s.cc2 > g.cc2) why |= kNdTolWhyCc2;
  if (s.SharePpm() > g.share_ppm) why |= kNdTolWhyShare;
  return why;
}
inline uint32_t NdTolDiagnostics(const NdTolStats& s, const NdTolGates& g = NdTolGates{}) {
  uint32_t diag = 0;
  for (uint32_t c = 0; c < 3; ++c) {
    const double mu = s.Mu(c);
    if (mu > g.mu_abs || mu < -g.mu_abs) diag |= kNdTolWhyMu;
  }
  if (s.f16) {
    if (s.ulp_max > g.ulp_max) diag |= kNdTolWhyUlp;
    if (s.SpecialsDiffPpm() > g.specials_kill_ppm) diag |= kNdTolWhySpecials;
  }
  return diag;
}
inline std::string NdTolWhyText(uint32_t why) {
  static const char* const kNames[] = {"max", "ge2", "cc2", "share", "mu", "ulp", "specials"};
  std::string t;
  for (uint32_t i = 0; i < 7; ++i)
    if (why >> i & 1u) {
      if (!t.empty()) t += ',';
      t += kNames[i];
    }
  return t.empty() ? std::string("-") : t;
}
inline NdTolVerdict NdTolJudge(const NdTolStats& s, NdTolRole role, const NdTolGates& g = NdTolGates{}) {
  if (!s.valid || !s.px) return NdTolVerdict::kInvalid;
  const bool exact = s.Exact();
  const bool pass = NdTolFailing(s, g) == 0;
  switch (role) {
    case NdTolRole::kCandidate: return exact ? NdTolVerdict::kExact : pass ? NdTolVerdict::kTolPass : NdTolVerdict::kTolFail;
    case NdTolRole::kIdentity: return exact ? NdTolVerdict::kExact : NdTolVerdict::kControlFailed;
    case NdTolRole::kControl: return pass ? NdTolVerdict::kControlFailed : NdTolVerdict::kControlOk;
    case NdTolRole::kBlock:
      return !pass && s.ge2 == uint64_t(kNdTolBlock) * kNdTolBlock && s.cc2 == uint64_t(kNdTolBlock) * kNdTolBlock
                 ? NdTolVerdict::kControlOk
                 : NdTolVerdict::kControlFailed;
  }
  return NdTolVerdict::kInvalid;
}

// ---- the log fields ---------------------------------------------------------------------------------------
// A fixed-point decimal (`digits` after the point) of `v`, rounded half away from zero.
inline std::string NdTolFixed(double v, uint32_t digits) {
  if (!(v == v)) return "nan";
  double scale = 1.0;
  for (uint32_t i = 0; i < digits; ++i) scale *= 10.0;
  const bool neg = v < 0;
  const double r = (neg ? -v : v) * scale + 0.5;
  if (r >= 9.0e18) return neg ? "-inf" : "inf";
  const uint64_t q = uint64_t(r);
  const uint64_t p = uint64_t(scale);
  std::string frac = std::to_string(q % p);
  while (digits && frac.size() < digits) frac.insert(frac.begin(), '0');
  std::string t = (neg && q ? "-" : "") + std::to_string(q / p);
  if (digits) t += "." + frac;
  return t;
}
// "px= diff_px= share_ppm= max=r,g,b,a ge2= cc2= bbox2= mean_abs_milli= mu=r,g,b h1= h2= h3_4= h5_8= hgt8=
//  exact_px=" and, for fp16, " ulp_max= ulp_h1= ulp_h2= ulp_gt2= specials= specials_ppm= specials_diff=
//  specials_diff_ppm= rel_max_ppm=" (section 2.3 order; tol_report.py parses key=value).
inline std::string NdTolFields(const NdTolStats& s) {
  using std::to_string;
  std::string t;
  t += "px=" + to_string(s.px) + " diff_px=" + to_string(s.diff_px) + " share_ppm=" + NdTolFixed(s.SharePpm(), 1);
  t += " max=" + to_string(s.max[0]) + "," + to_string(s.max[1]) + "," + to_string(s.max[2]) + "," + to_string(s.max[3]);
  t += " ge2=" + to_string(s.ge2) + " cc2=" + to_string(s.cc2) + " bbox2=";
  t += s.has_bbox2 ? to_string(s.bx0) + "," + to_string(s.by0) + "," + to_string(s.bx1) + "," + to_string(s.by1)
                   : std::string("-");
  t += " mean_abs_milli=" + NdTolFixed(s.MeanAbsMilli(), 3);
  t += " mu=" + NdTolFixed(s.Mu(0), 6) + "," + NdTolFixed(s.Mu(1), 6) + "," + NdTolFixed(s.Mu(2), 6);
  t += " h1=" + to_string(s.hist[0]) + " h2=" + to_string(s.hist[1]) + " h3_4=" + to_string(s.hist[2]) +
       " h5_8=" + to_string(s.hist[3]) + " hgt8=" + to_string(s.hist[4]);
  t += " exact_px=" + to_string(s.exact_px);
  if (s.f16) {
    t += " ulp_max=" + to_string(s.ulp_max) + " ulp_h1=" + to_string(s.ulp_h1) + " ulp_h2=" + to_string(s.ulp_h2) +
         " ulp_gt2=" + to_string(s.ulp_gt2);
    t += " specials=" + to_string(s.specials) + " specials_ppm=" + NdTolFixed(s.SpecialsPpm(), 1);
    t += " specials_diff=" + to_string(s.specials_diff) + " specials_diff_ppm=" + NdTolFixed(s.SpecialsDiffPpm(), 1);
    t += " rel_max_ppm=" + NdTolFixed(s.rel_max * 1e6, 1);
  }
  return t;
}
