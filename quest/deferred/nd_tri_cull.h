// renderer glue in quest/deferred/nd_cull_probe.inc: may a triangle be left out of an eye's
// draw without changing that eye's image? Header only, no Vulkan types; host test
// quest/deferred/tests/nd_cull_tests.cpp (randomised check against a reference rasteriser).
//
// Input per vertex: the clip position the GPU computes, as a value and a bound on its
// error (nd_vs_slice.h); per eye: the viewport transform, the draw's scissor and the eye's
// window (both in target pixels), the depth clip mode, cull mode and front face of the
// pipeline. A triangle is culled ONLY when it provably produces no fragment (Vulkan
// rasterization rules), for EVERY clip position inside the error intervals:
//
//  R1 behind / R2 outside the scissor / R3 outside the eye window / R4 depth (near, far):
//     a homogeneous plane L(x, y, z, w) with L < 0 on all three vertices (upper bound of L
//     over the intervals) is < 0 on the whole triangle (L is linear, the triangle is the
//     convex hull) and on every polygon clipping cuts from it. Planes:
//       w < 0;
//       pixel edges: x_f = ox + hx x / w; for w > 0, x_f < T <=> hx x + (ox - T) w < 0.
//       Left edge T = x0 + 1/2 - M (no sample centre x0 + 1/2 .. x1 - 1/2 is reached),
//       right edge x_f > x1 - 1/2 + M; rows alike. M = 1/16 + 1/64 px: vertex snapping
//       to the sub-pixel grid (subPixelPrecisionBits >= 4, Vulkan's minimum; 8 on Adreno:
//       1/512) and the fixed-function viewport transform's own rounding;
//       z < 0 (or z < -w with negativeOneToOne) and z > w, only without depth clamp.
//     Visible fragments have w > 0 inside the clip volume and a sample centre inside the
//     scissor; the eye's scissor is the title's scissor clamped to its window
//     (stereo_tape.cpp SetScissorsClamped, both eyes), so nothing outside is written.
//     An empty scissor draws nothing at all.
//  R5 facing: all w > 0, every vertex strictly inside the clip volume (z inside, x_f / y_f
//     inside the viewport by M), so no clipping can create a new polygon; then the sign
//     of the framebuffer area S = (x1-x0)(y2-y0) - (x2-x0)(y1-y0) over the snapped
//     intervals (+-M) decides the facing for every possible snapped position; Vulkan's
//     a = -S/2 (front for CCW: a > 0). Culled when the pipeline culls that face.
//  R6 no sample: single-sampled target, all w > 0, |x_f|, |y_f| < 2^14: the bounding box
//     of the three snapped vertices (+-M) contains no pixel centre column (or row). A
//     clipped polygon lies inside the triangle, so inside the box (clipped vertices are
//     computed with fp error far below M at these magnitudes).
//  CLIPPING ERROR. When the GPU may clip the triangle (a vertex outside the no-clip region:
//     w <= 0, |x| or |y| > w (any guard band holds the viewport), z outside [0 or -w, w]
//     without depth clamp), the new vertices it computes (fp32 lerps, several planes in a
//     row) deviate from the exact polygon by up to ~k u (|a| + |b|) per component, which
//     after the divide can be far more than M (a vertex 1e6 behind the camera, the clipped
//     point at w = near). Then R1-R4 also require L < -2^-16 max_i |a|. (|v_i| + e_i) (L(c)
//     = (1 - t) L_a + t L_b, the error enters L linearly: independent of w_c) and R6 widens
//     the box by 2^-16 * 2 (|h| max|c| + D max w) / min w (D = max |x_f - o|). 2^-16 = 256
//     u covers ~6 clip stages of ~12 u each. Without clipping only M applies.
// Unknown vertices (out of the vertex buffer, non-finite) are never culled (ok = false).
// Zero-area triangles are not culled for being degenerate (Vulkan's tie-break rules do
// not promise they are empty), only by R1-R6.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace quest_nd {

struct NdClipVertex {
  double v[4] = {0, 0, 0, 0};  // x, y, z, w as the shader writes gl_Position
  double e[4] = {0, 0, 0, 0};  // |gpu - v| bound per component
  bool ok = false;
};

struct NdCullView {
  double hx = 0, ox = 0, hy = 0, oy = 0;      // x_f = ox + hx x / w, y_f = oy + hy y / w
  double vx0 = 0, vx1 = 0, vy0 = 0, vy1 = 0;  // the viewport rectangle (pixels)
  int32_t sx0 = 0, sx1 = 0, sy0 = 0, sy1 = 0; // the draw's scissor
  int32_t ex0 = 0, ex1 = 0, ey0 = 0, ey1 = 0; // scissor clamped to the eye window
  uint8_t z_mode = 1;                         // 0 depth clamp, 1 0 <= z <= w, 2 -w <= z <= w
  uint8_t cull = 0;                           // 0 none, 1 back, 2 front
  bool front_ccw = false;                     // VK_FRONT_FACE_COUNTER_CLOCKWISE
  bool single_sample = true;
};

enum NdCullReason : uint8_t {
  kNdKeep = 0, kNdCullBehind, kNdCullOutside, kNdCullWindow, kNdCullDepth, kNdCullBack,
  kNdCullSmall, kNdCullReasons
};
inline const char* NdCullReasonName(uint8_t r) {
  static const char* const kNames[] = {"keep", "behind", "outside", "window", "depth", "back", "small"};
  return r < kNdCullReasons ? kNames[r] : "?";
}
// R1-R4 (planes): what a per-draw eye cull (D1) can see; R5 / R6 need the triangle.
inline bool NdCullIsPlane(uint8_t r) { return r >= kNdCullBehind && r <= kNdCullDepth; }

namespace nd_cull_detail {
constexpr double kMargin = 1.0 / 16.0 + 1.0 / 64.0;  // pixels
constexpr double kGuard = 16384.0;
constexpr double kClipRel = 1.0 / 65536.0;  // fp32 clipping error (CLIPPING ERROR above)

// Upper bound of a . v over the vertex's intervals (with slack for double rounding).
inline double PlaneUpper(const NdClipVertex& p, double ax, double ay, double az, double aw) {
  const double t[4] = {ax * p.v[0], ay * p.v[1], az * p.v[2], aw * p.v[3]};
  const double s = std::fabs(ax) * p.e[0] + std::fabs(ay) * p.e[1] + std::fabs(az) * p.e[2] +
                   std::fabs(aw) * p.e[3];
  const double mag = std::fabs(t[0]) + std::fabs(t[1]) + std::fabs(t[2]) + std::fabs(t[3]);
  return t[0] + t[1] + t[2] + t[3] + s + 1e-12 * mag;
}
// L < 0 on all three vertices; rel > 0 (clipping possible): by rel * max_i |a| . (|v_i| + e_i).
inline bool AllBelow(const NdClipVertex* const* t, double ax, double ay, double az, double aw,
                     double rel) {
  double slack = 0.0;
  if (rel > 0.0) {
    for (int i = 0; i < 3; ++i) {
      const NdClipVertex& p = *t[i];
      slack = std::max(slack, std::fabs(ax) * (std::fabs(p.v[0]) + p.e[0]) +
                                  std::fabs(ay) * (std::fabs(p.v[1]) + p.e[1]) +
                                  std::fabs(az) * (std::fabs(p.v[2]) + p.e[2]) +
                                  std::fabs(aw) * (std::fabs(p.v[3]) + p.e[3]));
    }
    slack *= rel;
  }
  for (int i = 0; i < 3; ++i)
    if (!(PlaneUpper(*t[i], ax, ay, az, aw) + slack < 0.0)) return false;
  return true;
}
// The four pixel-edge planes of [x0, x1) x [y0, y1): true when one rejects the triangle.
inline bool OutsideRect(const NdCullView& v, const NdClipVertex* const* t, int32_t x0, int32_t x1,
                        int32_t y0, int32_t y1, double rel) {
  if (x1 <= x0 || y1 <= y0) return true;  // empty scissor: nothing is drawn
  const double m = kMargin;
  const double left = double(x0) + 0.5 - m, right = double(x1) - 0.5 + m;
  const double top = double(y0) + 0.5 - m, bottom = double(y1) - 0.5 + m;
  // x_f < left:  hx x + (ox - left) w < 0;   x_f > right: -hx x - (ox - right) w < 0.
  return AllBelow(t, v.hx, 0, 0, v.ox - left, rel) || AllBelow(t, -v.hx, 0, 0, -(v.ox - right), rel) ||
         AllBelow(t, 0, v.hy, 0, v.oy - top, rel) || AllBelow(t, 0, -v.hy, 0, -(v.oy - bottom), rel);
}
// True when the GPU cannot clip this vertex (inside the clip volume for every value in its
// intervals): w > 0, |x|, |y| <= w, and z inside unless depth clamp.
inline bool NoClip(const NdClipVertex& p, uint8_t z_mode) {
  const double wl = p.v[3] - p.e[3];
  if (!(wl > 0.0)) return false;
  if (!(std::fabs(p.v[0]) + p.e[0] <= wl && std::fabs(p.v[1]) + p.e[1] <= wl)) return false;
  if (z_mode == 1) return p.v[2] - p.e[2] >= 0.0 && p.v[2] + p.e[2] <= wl;
  if (z_mode == 2) return std::fabs(p.v[2]) + p.e[2] <= wl;
  return true;
}
struct Interval {
  double lo, hi;
};
inline Interval Mul(Interval a, Interval b) {
  const double p[4] = {a.lo * b.lo, a.lo * b.hi, a.hi * b.lo, a.hi * b.hi};
  return {std::min({p[0], p[1], p[2], p[3]}), std::max({p[0], p[1], p[2], p[3]})};
}
// Framebuffer interval of one coordinate (w > 0 on the whole interval), widened by the margin.
inline Interval Fb(double c, double ce, double w, double we, double h, double o) {
  const double cl = c - ce, ch = c + ce, wl = w - we, wh = w + we;
  const double q[4] = {cl / wl, cl / wh, ch / wl, ch / wh};
  const double dl = std::min({q[0], q[1], q[2], q[3]}), dh = std::max({q[0], q[1], q[2], q[3]});
  double lo = o + h * dl, hi = o + h * dh;
  if (lo > hi) std::swap(lo, hi);
  const double slack = kMargin + (std::fabs(o) + std::fabs(h) * std::max(std::fabs(dl), std::fabs(dh))) *
                                     (1.0 / 262144.0);
  return {lo - slack, hi + slack};
}
}  // namespace nd_cull_detail

// kNdKeep, or the first reason that proves the triangle draws nothing in this eye.
inline uint8_t NdCullTriangle(const NdCullView& view, const NdClipVertex* const* t) {
  using namespace nd_cull_detail;
  if (!t[0]->ok || !t[1]->ok || !t[2]->ok) return kNdKeep;
  // Clipping possible: the plane tests and R6 carry the fp32 clipping error (CLIPPING ERROR).
  const bool clip = !(NoClip(*t[0], view.z_mode) && NoClip(*t[1], view.z_mode) &&
                      NoClip(*t[2], view.z_mode));
  const double rel = clip ? kClipRel : 0.0;
  if (AllBelow(t, 0, 0, 0, 1, rel)) return kNdCullBehind;  // w < 0
  if (OutsideRect(view, t, view.sx0, view.sx1, view.sy0, view.sy1, rel)) return kNdCullOutside;
  if (OutsideRect(view, t, view.ex0, view.ex1, view.ey0, view.ey1, rel)) return kNdCullWindow;
  if (view.z_mode == 1 && AllBelow(t, 0, 0, 1, 0, rel)) return kNdCullDepth;      // z < 0
  if (view.z_mode == 2 && AllBelow(t, 0, 0, 1, 1, rel)) return kNdCullDepth;      // z < -w
  if (view.z_mode != 0 && AllBelow(t, 0, 0, -1, 1, rel)) return kNdCullDepth;     // z > w
  // R5 / R6 need every vertex in front of the camera.
  for (int i = 0; i < 3; ++i)
    if (!(t[i]->v[3] - t[i]->e[3] > 0.0)) return kNdKeep;
  Interval x[3], y[3];
  bool guard = true, inside = true;
  for (int i = 0; i < 3; ++i) {
    const NdClipVertex& p = *t[i];
    x[i] = Fb(p.v[0], p.e[0], p.v[3], p.e[3], view.hx, view.ox);
    y[i] = Fb(p.v[1], p.e[1], p.v[3], p.e[3], view.hy, view.oy);
    guard &= std::fabs(x[i].lo) < kGuard && std::fabs(x[i].hi) < kGuard &&
             std::fabs(y[i].lo) < kGuard && std::fabs(y[i].hi) < kGuard;
    inside &= x[i].lo >= view.vx0 && x[i].hi <= view.vx1 && y[i].lo >= view.vy0 && y[i].hi <= view.vy1;
    const double wl = p.v[3] - p.e[3];
    if (view.z_mode == 1) inside &= p.v[2] - p.e[2] > 0.0 && wl - (p.v[2] + p.e[2]) > 0.0;
    if (view.z_mode == 2) inside &= p.v[2] - p.e[2] + wl > 0.0 && wl - (p.v[2] + p.e[2]) > 0.0;
  }
  if (view.cull && inside && guard) {
    const Interval a{x[1].lo - x[0].hi, x[1].hi - x[0].lo}, b{y[2].lo - y[0].hi, y[2].hi - y[0].lo};
    const Interval c{x[2].lo - x[0].hi, x[2].hi - x[0].lo}, d{y[1].lo - y[0].hi, y[1].hi - y[0].lo};
    const Interval ab = Mul(a, b), cd = Mul(c, d);
    const double slack = 1e-9 * (std::max(std::fabs(ab.lo), std::fabs(ab.hi)) +
                                 std::max(std::fabs(cd.lo), std::fabs(cd.hi)));
    const double s_lo = ab.lo - cd.hi - slack, s_hi = ab.hi - cd.lo + slack;
    int sign = 0;
    if (s_lo > 0.0) sign = 1;
    if (s_hi < 0.0) sign = -1;
    if (sign) {
      // a = -S / 2; CCW: front <=> a > 0 <=> S < 0. CW: front <=> S > 0.
      const bool front = view.front_ccw ? sign < 0 : sign > 0;
      if ((view.cull == 1 && !front) || (view.cull == 2 && front)) return kNdCullBack;
    }
  }
  if (view.single_sample && guard) {
    double xmin = std::min({x[0].lo, x[1].lo, x[2].lo}), xmax = std::max({x[0].hi, x[1].hi, x[2].hi});
    double ymin = std::min({y[0].lo, y[1].lo, y[2].lo}), ymax = std::max({y[0].hi, y[1].hi, y[2].hi});
    if (clip) {  // clipped vertices: fp32 lerp error after the divide (CLIPPING ERROR)
      double wmin = 1e300, wmax = 0, cx = 0, cy = 0, dx = 0, dy = 0;
      for (int i = 0; i < 3; ++i) {
        const NdClipVertex& p = *t[i];
        wmin = std::min(wmin, p.v[3] - p.e[3]);
        wmax = std::max(wmax, p.v[3] + p.e[3]);
        cx = std::max(cx, std::fabs(p.v[0]) + p.e[0]);
        cy = std::max(cy, std::fabs(p.v[1]) + p.e[1]);
        dx = std::max({dx, std::fabs(x[i].lo - view.ox), std::fabs(x[i].hi - view.ox)});
        dy = std::max({dy, std::fabs(y[i].lo - view.oy), std::fabs(y[i].hi - view.oy)});
      }
      const double sx = 2.0 * kClipRel * (std::fabs(view.hx) * cx + dx * wmax) / wmin;
      const double sy = 2.0 * kClipRel * (std::fabs(view.hy) * cy + dy * wmax) / wmin;
      xmin -= sx; xmax += sx; ymin -= sy; ymax += sy;
    }
    if (std::ceil(xmin - 0.5) > std::floor(xmax - 0.5) || std::ceil(ymin - 0.5) > std::floor(ymax - 0.5))
      return kNdCullSmall;
  }
  return kNdKeep;
}

// Which triangles one eye draws, from the per-triangle reasons (title order kept):
//  mode 1 (D1-like eye cull of the whole draw): all or none; none only when EVERY triangle
//         is culled by a plane (R1-R4), as a draw-level box test could at best see;
//  mode 3 (exact per-triangle ceiling): every triangle with a reason goes;
//  mode 6 (clusters): consecutive groups of 64 triangles; a group goes only when all of its
//         triangles have a reason.
// keep[t] = 1 when triangle t is drawn. Returns the number drawn.
inline uint32_t NdCullSelect(uint32_t mode, const uint8_t* reasons, uint32_t tris, uint8_t* keep) {
  uint32_t kept = 0;
  if (mode == 1) {
    bool all = tris != 0;
    for (uint32_t t = 0; t < tris && all; ++t) all = NdCullIsPlane(reasons[t]);
    for (uint32_t t = 0; t < tris; ++t) keep[t] = all ? 0 : 1;
    return all ? 0 : tris;
  }
  if (mode == 6) {
    for (uint32_t base = 0; base < tris; base += 64) {
      const uint32_t end = std::min(tris, base + 64);
      bool all = true;
      for (uint32_t t = base; t < end && all; ++t) all = reasons[t] != kNdKeep;
      for (uint32_t t = base; t < end; ++t) keep[t] = all ? 0 : 1;
      if (!all) kept += end - base;
    }
    return kept;
  }
  for (uint32_t t = 0; t < tris; ++t) {
    keep[t] = reasons[t] == kNdKeep ? 1 : 0;
    kept += keep[t];
  }
  return kept;
}

}  // namespace quest_nd
