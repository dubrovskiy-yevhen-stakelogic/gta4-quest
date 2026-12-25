// The fp32 mirror of pass A (quest/deferred/geom/nd_gc_tri.comp), bit for bit: the clip-space vertex interval
// from the T output (NdGcXform) and the triangle rules R1-R6 of nd_tri_cull.h with fp32 margins.
// A triangle leaves an eye's draw only when this test proves what NdCullTriangle proves on the
// intervals [v +- E]; the intervals hold the GPU VS value (the slice's e, with the E8 pad) and
// the rounding of our own fp32 evaluation. Host property tests (nd_gcull_tests.cpp): every
// triangle this culls, NdCullTriangle (double, same v and E) culls too, and the reference
// rasteriser of nd_cull_tests.cpp finds no visible culled triangle.
//
// VERTEX: v_j = ((c_j0 p0 + c_j1 p1) + (c_j2 p2 + c_j3 p3)) + c_j4,
//         E_j = ((((W_j0 + W_j1) + (W_j2 + W_j3)) P + W_j4) + 2^-120) (1 + 2^-20), P = max |p_k|;
//   W carries 2^-21 m for this evaluation (4 products, 4 sums: <= 2^-22 m) — nd_slice_tape.h;
//   2^-120 covers products / sums a device flushes; a denormal p_k keeps the triangle.
// RULES (as NdCullTriangle, same order; fp32 margins on top of the CPU's):
//   R1-R4 planes: upper bound of a. v over the interval = sum a_k v_k + sum |a_k| E_k
//      + 2^-20 (sum |a_k v_k| + sum |a_k| E_k) + 2^-120 (flushing): the rounding of the plane coefficients (one
//      fp32 subtraction each, exact operands) and of the sums. When the GPU may clip, the
//      clipping slack 2^-16 max_i |a|. (|v_i| + E_i) times (1 + 2^-18). R2 and R3 merge into one rectangle (the
//      scissor clamped to the eye window: each of its planes is at least as strong as the scissor's), reason
//      kNdCullWindow.
//   NoClip and the R5 / R6 preconditions on conservative interval ends nd_gcf::Lo / Hi.
//   Fb: quotients of the outward ends through NdGcRcp (<= 2^-21 relative), then o + h d, slack
//      M + 2^-17 (|o| + |h| max |d|) (the CPU's 2^-18 for the fixed-function transform, plus
//      ours). Guard 2^14, "inside the viewport" against ox -+ |hx| (exact: NdGcViewExact).
//   R5: framebuffer edge intervals by outward subtraction (pad 2^-22 (|p| + |q|)), interval
//      products, S = ab - cd with slack 2^-18 (max |ab| + max |cd|).
//   R6: ceil(xmin - 1/2) > floor(xmax - 1/2) on lower / upper bounds: fp32 round-to-nearest is
//      monotone and every n + 1/2 below 2^14 is a float, so rounding never culls more. The
//      clipping widening 2^-15 (|h| cx + D wmax) / wmin through NdGcRcp, times (1 + 2^-17).
// Header only, no Vulkan.
#pragma once

#include <cmath>
#include <cstdint>

#include "nd_gcull_types.h"
#include "nd_tri_cull.h"

namespace quest_nd {

struct NdGcVertexF {
  float v[4] = {0, 0, 0, 0};
  float e[4] = {0, 0, 0, 0};
  bool ok = false;
};

// One eye's view as the shader reads it from NdGcEntry.
struct NdGcViewF {
  float hx = 0, ox = 0, hy = 0, oy = 0;
  uint32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;  // scissor clamped to the eye window
  uint32_t z_mode = 1, cull = 0;
  bool front_ccw = false, single_sample = true;
};

// Host: the entry's view fields from the double view the E8 code builds (nd_cull_probe.inc).
// False when a value the shader derives is not exact in fp32 (the draw is then not culled:
// refusal view_inexact in D3): hx, ox, hy, oy, ox -+ |hx|, oy -+ |hy| and the viewport
// rectangle they give back, rectangle coordinates in [0, 65535].
inline bool NdGcViewExact(const NdCullView& v, NdGcViewF* out) {
  const auto exact = [](double d, float* f) {
    *f = float(d);
    return std::isfinite(d) && double(*f) == d;
  };
  NdGcViewF g;
  if (!exact(v.hx, &g.hx) || !exact(v.ox, &g.ox) || !exact(v.hy, &g.hy) || !exact(v.oy, &g.oy)) return false;
  const float ax = nd_gcf::Abs(g.hx), ay = nd_gcf::Abs(g.hy);
  const float vx0 = g.ox - ax, vx1 = g.ox + ax, vy0 = g.oy - ay, vy1 = g.oy + ay;
  if (double(vx0) != v.ox - std::fabs(v.hx) || double(vx1) != v.ox + std::fabs(v.hx) ||
      double(vy0) != v.oy - std::fabs(v.hy) || double(vy1) != v.oy + std::fabs(v.hy))
    return false;
  if (double(vx0) != v.vx0 || double(vx1) != v.vx1 || double(vy0) != v.vy0 || double(vy1) != v.vy1) return false;
  const auto coord = [](int32_t c) { return c >= 0 && c <= 65535; };
  if (!coord(v.ex0) || !coord(v.ex1) || !coord(v.ey0) || !coord(v.ey1)) return false;
  g.x0 = uint32_t(v.ex0);
  g.x1 = uint32_t(v.ex1);
  g.y0 = uint32_t(v.ey0);
  g.y1 = uint32_t(v.ey1);
  g.z_mode = v.z_mode;
  g.cull = v.cull;
  g.front_ccw = v.front_ccw;
  g.single_sample = v.single_sample;
  *out = g;
  return true;
}

// Vertex p (4 floats as fetched, missing components already 0, 0, 0, 1) through one eye's xform.
inline NdGcVertexF NdGcVertex(const NdGcXform& x, const float p[4]) {
  using namespace nd_gcf;
  NdGcVertexF out;
  out.ok = Finite(p[0]) && Finite(p[1]) && Finite(p[2]) && Finite(p[3]) && !Denormal(p[0]) &&
           !Denormal(p[1]) && !Denormal(p[2]) && !Denormal(p[3]);
  if (!out.ok) return out;
  const float pm = Max(Max(Abs(p[0]), Abs(p[1])), Max(Abs(p[2]), Abs(p[3])));
  for (int j = 0; j < 4; ++j) {
    const float* c = x.c[j];
    const float* w = x.w[j];
    const float v = ((c[0] * p[0] + c[1] * p[1]) + (c[2] * p[2] + c[3] * p[3])) + c[4];
    const float ws = (w[0] + w[1]) + (w[2] + w[3]);
    const float e = ((ws * pm + w[4]) + kTiny) * kUp;  // 2^-120: flushed products / sums
    out.v[j] = v;
    out.e[j] = e;
    out.ok = out.ok && Ok(v) && Ok(e);
  }
  return out;
}

namespace nd_gc_rules {
using namespace nd_gcf;
constexpr float kPad20 = 9.5367431640625e-07f;  // 2^-20
constexpr float kPad18 = 3.814697265625e-06f;   // 2^-18
constexpr float kPad15 = 3.0517578125e-05f;     // 2^-15
constexpr float kUp17 = 1.00000762939453125f;   // 1 + 2^-17

// Upper bound of a . v (+ slack) < 0 on all three vertices; rel > 0: clipping slack.
inline bool AllBelow(const NdGcVertexF* const* t, float ax, float ay, float az, float aw, bool clip) {
  const float aa[4] = {Abs(ax), Abs(ay), Abs(az), Abs(aw)};
  float slack = 0.0f;
  if (clip) {
    for (int i = 0; i < 3; ++i) {
      const NdGcVertexF& p = *t[i];
      const float s = ((aa[0] * (Abs(p.v[0]) + p.e[0]) + aa[1] * (Abs(p.v[1]) + p.e[1])) +
                       (aa[2] * (Abs(p.v[2]) + p.e[2]) + aa[3] * (Abs(p.v[3]) + p.e[3])));
      slack = Max(slack, s);
    }
    slack = (slack * kClipRel) * kUp18;
  }
  for (int i = 0; i < 3; ++i) {
    const NdGcVertexF& p = *t[i];
    const float t0 = ax * p.v[0], t1 = ay * p.v[1], t2 = az * p.v[2], t3 = aw * p.v[3];
    const float l = (t0 + t1) + (t2 + t3);
    const float s = (aa[0] * p.e[0] + aa[1] * p.e[1]) + (aa[2] * p.e[2] + aa[3] * p.e[3]);
    const float mag = (Abs(t0) + Abs(t1)) + (Abs(t2) + Abs(t3));
    // + 2^-120: the products and sums above that a device may flush.
    const float upper = ((l + s) + (kPad20 * (mag + s) + kTiny)) + slack;
    if (!(upper < 0.0f)) return false;
  }
  return true;
}
inline bool OutsideRect(const NdGcViewF& v, const NdGcVertexF* const* t, bool clip) {
  if (v.x1 <= v.x0 || v.y1 <= v.y0) return true;  // empty: nothing is drawn
  const float left = (float(v.x0) + 0.5f) - kMargin, right = (float(v.x1) - 0.5f) + kMargin;
  const float top = (float(v.y0) + 0.5f) - kMargin, bottom = (float(v.y1) - 0.5f) + kMargin;
  return AllBelow(t, v.hx, 0.0f, 0.0f, v.ox - left, clip) || AllBelow(t, -v.hx, 0.0f, 0.0f, right - v.ox, clip) ||
         AllBelow(t, 0.0f, v.hy, 0.0f, v.oy - top, clip) || AllBelow(t, 0.0f, -v.hy, 0.0f, bottom - v.oy, clip);
}
inline bool NoClip(const NdGcVertexF& p, uint32_t z_mode) {
  const float wl = Lo(p.v[3], p.e[3]);
  if (!(wl > 0.0f)) return false;
  if (!(Hi(Abs(p.v[0]), p.e[0]) <= wl && Hi(Abs(p.v[1]), p.e[1]) <= wl)) return false;
  if (z_mode == 1) return Lo(p.v[2], p.e[2]) >= 0.0f && Hi(p.v[2], p.e[2]) <= wl;
  if (z_mode == 2) return Hi(Abs(p.v[2]), p.e[2]) <= wl;
  return true;
}
struct Iv {
  float lo, hi;
};
// Framebuffer interval of one coordinate (caller: Lo(w) > 0). ok = false: no bound (domain).
inline Iv Fb(float c, float ce, float w, float we, float h, float o, bool& ok) {
  const float cl = Lo(c, ce), ch = Hi(c, ce), wl = Lo(w, we), wh = Hi(w, we);
  if (!Domain(wl) || !Domain(wh)) {
    ok = false;
    return {0.0f, 0.0f};
  }
  const float rl = Rcp(wl), rh = Rcp(wh);
  const float q0 = cl * rl, q1 = cl * rh, q2 = ch * rl, q3 = ch * rh;
  const float dl = Min(Min(q0, q1), Min(q2, q3)), dh = Max(Max(q0, q1), Max(q2, q3));
  float lo = o + h * dl, hi = o + h * dh;
  if (lo > hi) {
    const float s = lo;
    lo = hi;
    hi = s;
  }
  const float slack = kMargin + (Abs(o) + Abs(h) * Max(Abs(dl), Abs(dh))) * kPad17;
  if (!Ok(lo) || !Ok(hi) || !Ok(slack)) ok = false;
  return {lo - slack, hi + slack};
}
inline Iv SubOut(Iv p, Iv q) {  // p - q, outward
  const float lo = p.lo - q.hi, hi = p.hi - q.lo;
  const float pl = (Abs(p.lo) + Abs(q.hi)) * kPad22, ph = (Abs(p.hi) + Abs(q.lo)) * kPad22;
  return {lo - pl, hi + ph};
}
inline Iv MulIv(Iv a, Iv b) {
  const float p0 = a.lo * b.lo, p1 = a.lo * b.hi, p2 = a.hi * b.lo, p3 = a.hi * b.hi;
  return {Min(Min(p0, p1), Min(p2, p3)), Max(Max(p0, p1), Max(p2, p3))};
}
}  // namespace nd_gc_rules

// kNdKeep, or the reason (nd_tri_cull.h codes; kNdCullWindow for the merged rectangle) that
// proves the triangle draws nothing in this eye.
inline uint8_t NdGcCullTriangle(const NdGcViewF& view, const NdGcVertexF* const* t) {
  using namespace nd_gcf;
  using namespace nd_gc_rules;
  if (!t[0]->ok || !t[1]->ok || !t[2]->ok) return kNdKeep;
  const bool clip = !(NoClip(*t[0], view.z_mode) && NoClip(*t[1], view.z_mode) && NoClip(*t[2], view.z_mode));
  if (AllBelow(t, 0.0f, 0.0f, 0.0f, 1.0f, clip)) return kNdCullBehind;
  if (OutsideRect(view, t, clip)) return kNdCullWindow;
  if (view.z_mode == 1 && AllBelow(t, 0.0f, 0.0f, 1.0f, 0.0f, clip)) return kNdCullDepth;
  if (view.z_mode == 2 && AllBelow(t, 0.0f, 0.0f, 1.0f, 1.0f, clip)) return kNdCullDepth;
  if (view.z_mode != 0 && AllBelow(t, 0.0f, 0.0f, -1.0f, 1.0f, clip)) return kNdCullDepth;
  for (int i = 0; i < 3; ++i)
    if (!(Lo(t[i]->v[3], t[i]->e[3]) > 0.0f)) return kNdKeep;
  Iv x[3], y[3];
  bool fb_ok = true, guard = true, inside = true;
  const float vx0 = view.ox - Abs(view.hx), vx1 = view.ox + Abs(view.hx);
  const float vy0 = view.oy - Abs(view.hy), vy1 = view.oy + Abs(view.hy);
  for (int i = 0; i < 3; ++i) {
    const NdGcVertexF& p = *t[i];
    x[i] = Fb(p.v[0], p.e[0], p.v[3], p.e[3], view.hx, view.ox, fb_ok);
    y[i] = Fb(p.v[1], p.e[1], p.v[3], p.e[3], view.hy, view.oy, fb_ok);
    guard = guard && Abs(x[i].lo) < kGuard && Abs(x[i].hi) < kGuard && Abs(y[i].lo) < kGuard &&
            Abs(y[i].hi) < kGuard;
    inside = inside && x[i].lo >= vx0 && x[i].hi <= vx1 && y[i].lo >= vy0 && y[i].hi <= vy1;
    const float wl = Lo(p.v[3], p.e[3]), zl = Lo(p.v[2], p.e[2]), zh = Hi(p.v[2], p.e[2]);
    if (view.z_mode == 1) inside = inside && zl > 0.0f && wl > zh;
    if (view.z_mode == 2) inside = inside && wl > -zl && wl > zh;
  }
  guard = guard && fb_ok;
  if (view.cull != 0 && inside && guard) {
    const Iv a = SubOut(x[1], x[0]), b = SubOut(y[2], y[0]);
    const Iv c = SubOut(x[2], x[0]), d = SubOut(y[1], y[0]);
    const Iv ab = MulIv(a, b), cd = MulIv(c, d);
    const float slack = kPad18 * (Max(Abs(ab.lo), Abs(ab.hi)) + Max(Abs(cd.lo), Abs(cd.hi)));
    const float s_lo = (ab.lo - cd.hi) - slack, s_hi = (ab.hi - cd.lo) + slack;
    int sign = 0;
    if (s_lo > 0.0f) sign = 1;
    if (s_hi < 0.0f) sign = -1;
    if (sign != 0) {
      const bool front = view.front_ccw ? sign < 0 : sign > 0;
      if ((view.cull == 1 && !front) || (view.cull == 2 && front)) return kNdCullBack;
    }
  }
  if (view.single_sample && guard) {
    float xmin = Min(Min(x[0].lo, x[1].lo), x[2].lo), xmax = Max(Max(x[0].hi, x[1].hi), x[2].hi);
    float ymin = Min(Min(y[0].lo, y[1].lo), y[2].lo), ymax = Max(Max(y[0].hi, y[1].hi), y[2].hi);
    if (clip) {
      float wmin = 3.0e38f, wmax = 0.0f, cx = 0.0f, cy = 0.0f, dx = 0.0f, dy = 0.0f;
      for (int i = 0; i < 3; ++i) {
        const NdGcVertexF& p = *t[i];
        wmin = Min(wmin, Lo(p.v[3], p.e[3]));
        wmax = Max(wmax, Hi(p.v[3], p.e[3]));
        cx = Max(cx, Hi(Abs(p.v[0]), p.e[0]));
        cy = Max(cy, Hi(Abs(p.v[1]), p.e[1]));
        dx = Max(dx, Max(Abs(x[i].lo - view.ox), Abs(x[i].hi - view.ox)));
        dy = Max(dy, Max(Abs(y[i].lo - view.oy), Abs(y[i].hi - view.oy)));
      }
      if (!Domain(wmin)) return kNdKeep;
      const float rw = Rcp(wmin) * kUp18;
      const float sx = ((kPad15 * (Abs(view.hx) * cx + dx * wmax)) * rw) * kUp17;
      const float sy = ((kPad15 * (Abs(view.hy) * cy + dy * wmax)) * rw) * kUp17;
      if (!Ok(sx) || !Ok(sy)) return kNdKeep;
      xmin = xmin - sx;
      xmax = xmax + sx;
      ymin = ymin - sy;
      ymax = ymax + sy;
    }
    if (std::ceil(xmin - 0.5f) > std::floor(xmax - 0.5f) || std::ceil(ymin - 0.5f) > std::floor(ymax - 0.5f))
      return kNdCullSmall;
  }
  return kNdKeep;
}

}  // namespace quest_nd
