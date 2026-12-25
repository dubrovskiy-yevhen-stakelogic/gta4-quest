// VRS-W (left-eye line at x 1224..1225 with debug.gta4.vrs 3 vrs_mode 1): the std-only part of
// debug.gta4.vrs_win_align (stereo_tape.cpp UpdateEyeWindows). Host test:
// quest/stereo/tests/vrs_window_tests.cpp (bash quest/stereo/tests/run_vrs_window_tests.sh).
//
// Cause. A coarse fragment of N x N pixels covers the aligned block [b, b + N) and is shaded once, at its
// centre: gl_FragCoord.x = b + N/2. The full-screen passes read their inputs at that point -
// scene_depth_handoff_ps texelFetch(ivec2(gl_FragCoord)), the lighting taps (gl_FragCoord - 0.5 + 0.51)
// with point filtering - so the block takes texel b + N/2 (the old light taps read (x0 + floor(w/2), y0 +
// floor(h/2))). The eye window clamps the render area to [x0, x1) x [y0, y1) with no alignment: when the
// last block of a right / bottom edge straddles it (b + N/2 >= x1) or the first block of a left / top edge
// does (b + N/2 < x0), the in-window pixels of that block get a value computed from a texel this frame
// never rendered (stale or cleared: the handoff then discards, the pixels stay "empty scene" and the sky is
// drawn there). Quest 3 left eye, eye margin 4: x1 = 1226, N = 4 -> block 1224..1227 taps 1226 -> the line
// at 1224..1225 (VRS 3 = 4x4 beyond r 0.65). The right eye (x0 = 214), the top edge (165) and level 4 (2x2:
// tap 1225) happen to be safe.
//
// Fix (prop, default off): snap the normalized window outward so that, in the eye image (the only one with
// a rate map), floor(x0 * w), ceil(x1 * w), ... are multiples of N. Every block is then wholly inside or
// wholly outside the render area. The fractions themselves are snapped (not EyeWindowRect alone) so every
// copy of the rect (nd_r3_plan NdR3PlanWindow, nd_r3 oracle, nd_probe R7 scissor, nd_census bins) agrees.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace quest_vrswin {

constexpr uint32_t kUnit = 4;          // the largest fragment the rate maps use (4x4, BuildRateMap byte 10)
constexpr float kEps = 1.0f / 64.0f;   // pixels inside the snapped edge (float error at 1488: ~1e-4 px)

// The pixel rect EyeWindowRect computes from a normalized window f (x0, y0, x1, y1) in a w x h image.
inline bool WindowRect(const float f[4], uint32_t w, uint32_t h, int32_t out[4]) {
  out[0] = int32_t(std::floor(f[0] * float(w)));
  out[1] = int32_t(std::floor(f[1] * float(h)));
  out[2] = std::min(int32_t(std::ceil(f[2] * float(w))), int32_t(w));
  out[3] = std::min(int32_t(std::ceil(f[3] * float(h))), int32_t(h));
  if (out[0] < 0) out[0] = 0;
  if (out[1] < 0) out[1] = 0;
  return out[2] > out[0] && out[3] > out[1];
}

// Snaps one axis: lo / hi normalized, n pixels. The snapped pixel edges are multiples of unit (hi: or n).
inline void SnapAxis(float& lo, float& hi, uint32_t n, uint32_t unit) {
  const int32_t a = std::max(int32_t(std::floor(lo * float(n))), 0);
  const int32_t b = std::min(int32_t(std::ceil(hi * float(n))), int32_t(n));
  const int32_t a4 = a / int32_t(unit) * int32_t(unit);
  const int32_t b4 = std::min((b + int32_t(unit) - 1) / int32_t(unit) * int32_t(unit), int32_t(n));
  lo = (float(a4) + kEps) / float(n);
  hi = b4 >= int32_t(n) ? 1.0f : (float(b4) - kEps) / float(n);
}

// f: one eye's window (stereo_tape g_win[eye]); w x h: the eye image. No-op for an empty window.
inline void SnapWindow(float f[4], uint32_t w, uint32_t h, uint32_t unit = kUnit) {
  if (!w || !h || !unit || !(f[2] > f[0]) || !(f[3] > f[1])) return;
  SnapAxis(f[0], f[2], w, unit);
  SnapAxis(f[1], f[3], h, unit);
}

// The texel the coarse fragment of an N-wide block at b reads (block start + N/2), and whether every block
// that touches [x0, x1) reads a texel inside it (the property the snap guarantees; the test's oracle).
inline bool CoarseTapsInside(int32_t x0, int32_t x1, uint32_t n) {
  const int32_t N = int32_t(n);
  for (int32_t b = x0 / N * N; b < x1; b += N) {
    const int32_t tap = b + N / 2;
    if (tap < x0 || tap >= x1) return false;
  }
  return true;
}

}  // namespace quest_vrswin
