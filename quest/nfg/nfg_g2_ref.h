// N0 G2 layout selftest: the CPU reference. N2's RP-L keeps the scene depth DS read-only while the light pass samples
// it and the coverage stencil is written ("RP-L: HDR CLEAR, DS depth read-only; coverage stencil as today"). The
// probe is one render pass whose D32S8 attachment is in DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL:
//   * the fragment shader texelFetch-es the DEPTH view of the same image (legal: the depth aspect is read-only in
//     the attachment and in the descriptor) and writes RGBA16F (d, 1 - d, 0.25, 0.5) with ONE + ONE blending;
//   * depth test GREATER against the fragment z 0.5 (no depth writes), stencil ALWAYS / pass REPLACE 0xA5 /
//     depth-fail KEEP, so stencil and colour both depend on the sampled depth;
//   * readback (colour, stencil) against this reference, bit for bit. Every value is exact in D32F and fp16
//     (depth = k / 1024), so blending in fp16 or fp32 gives the same bits.
// Whether the driver ran the pass binned (GMEM) or direct (sysmem) is the trace's word (run_gmem_r9.sh step
// trace_bins with VARIANTS g2: ovrgpuprofiler -t "mode binning/direct"); quest/tools/m49/run_g2_fmt8.sh runs both.
// G2 decides N2's variant: G2 in sysmem (direct) -> N2 variant A (one depth copy instead of the read-only pass).
//
// Pure header: std only. Included by quest/deferred/nd_selftest.h (the renderer's selftest vectors), by the bench
// (quest/tools/bench/gmem_bench_r9.inc probe g2) and by the host test.
#pragma once

#include <cstdint>
#include <cstring>

namespace quest_nfg_g2 {

inline constexpr uint32_t kW = 64, kH = 32;
inline constexpr float kFragZ = 0.5f;
inline constexpr uint8_t kRef = 0xA5u;
inline constexpr float kClear[4] = {0.5f, 0.25f, 0.125f, 0.25f};

// Depth k / 1024 (k in 0..1023, exact in fp32 / fp16): a pattern that crosses 0.5 in every row.
inline uint32_t DepthK(uint32_t x, uint32_t y) { return (x * 37u + y * 101u) % 1024u; }
inline float Depth(uint32_t x, uint32_t y) { return float(DepthK(x, y)) / 1024.0f; }
inline uint8_t Stencil0(uint32_t x, uint32_t y) { return uint8_t((x ^ (y * 3u)) & 0xFFu); }
inline bool Passes(uint32_t x, uint32_t y) { return kFragZ > Depth(x, y); }  // VK_COMPARE_OP_GREATER

// fp32 -> fp16 bits for values exact in fp16 (normal range, no rounding needed); NaN / inexact -> 0x7E00.
inline uint16_t F16Exact(float f) {
  uint32_t b;
  std::memcpy(&b, &f, 4);
  const uint32_t sign = (b >> 16) & 0x8000u;
  const int32_t e = int32_t((b >> 23) & 0xFFu) - 127;
  const uint32_t m = b & 0x7FFFFFu;
  if (((b >> 23) & 0xFFu) == 0 && m == 0) return uint16_t(sign);  // +-0
  if (e < -14 || e > 15 || (m & 0x1FFFu)) return 0x7E00u;         // out of the exact normal range
  return uint16_t(sign | uint32_t(e + 15) << 10 | m >> 13);
}

// The expected texel of (x, y): 4 fp16 channels and the stencil byte.
struct Texel {
  uint16_t c[4];
  uint8_t s;
};
inline Texel Expected(uint32_t x, uint32_t y) {
  Texel t{};
  const float d = Depth(x, y);
  const float src[4] = {d, 1.0f - d, 0.25f, 0.5f};
  const bool pass = Passes(x, y);
  for (uint32_t i = 0; i < 4; ++i) t.c[i] = F16Exact(pass ? kClear[i] + src[i] : kClear[i]);
  t.s = pass ? kRef : Stencil0(x, y);
  return t;
}

// Compares a readback: colour = kW * kH texels of 4 x fp16 (8 bytes), stencil = kW * kH bytes.
struct Result {
  uint32_t colour_bad = 0, stencil_bad = 0, passed = 0, first_bad = UINT32_MAX;
  bool ok() const { return !colour_bad && !stencil_bad && passed && passed < kW * kH; }
};
inline Result Check(const uint16_t* colour, const uint8_t* stencil) {
  Result r;
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint32_t i = y * kW + x;
      const Texel t = Expected(x, y);
      r.passed += Passes(x, y) ? 1u : 0u;
      const bool cb = std::memcmp(colour + i * 4, t.c, 8) != 0, sb = stencil[i] != t.s;
      r.colour_bad += cb ? 1u : 0u;
      r.stencil_bad += sb ? 1u : 0u;
      if ((cb || sb) && r.first_bad == UINT32_MAX) r.first_bad = i;
    }
  return r;
}

}  // namespace quest_nfg_g2
