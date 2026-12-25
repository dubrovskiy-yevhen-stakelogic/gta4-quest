// STEP 0 SPLIT CENSUS (gta4_quest_occ_split, default 0; DIAGNOSTIC only: no draw is skipped, the picture never
// changes): the pure logic. Std only (+ the E8 triangle rules of quest/deferred/nd_tri_cull.h, themselves std only).
// Used by the renderer (quest/occ/occ_split_rec.inc) and the host tests (quest/occ/tests/occ_split_tests.cpp).
//
// What it answers, per opaque G-buffer draw of a sample frame whose both-eye occlusion queries were read
// (quest/occ/occ_truth_logic.h): WHICH culler could have proven the draw invisible, next to the truth (the queries).
//   * geometry (bit 1): the draw's real vertex box (NdCensusBounds: the indexed vertices' POSITION) mapped per eye
//     through the E8 affine gl_Position forms with their fp32 error (nd_vs_slice.h / NdCullClipVertex): out of the eye
//     by a frustum plane (FC), by the window's top edge alone (TOP), by a pixel edge of scissor x window (WIN); else a
//     pixel rectangle and the nearest / farthest raw depth of the box in that eye (ClassifyEye);
//   * depth (bit 2): the box against the SAME frame's FINAL opaque depth (the X2 copy 822 reduced by hiz_l0x.comp: far
//     = MIN, near = MAX of each cell's footprint): OB = behind in every eye where it is in; OBE = OB and an earlier
//     certified depth writer of the same scope overlaps it nearer (a necessary condition for an in-order occluder);
//   * triangles (bit 4): on 1 of K draws the E8 per-triangle verdict (GE = no triangle can draw a sample in the eye);
//   * state: NE (no effect by state), AD (alpha test / alpha-to-mask), the rule-T eligibility refusals.
// Violation counters make a wrong classifier visible (each must be 0): vf (out in an eye with samples there), vz (a
// visible depth writer whose box is farther than the final depth's nearest value over its rectangle), vt (GE in an
// eye with samples there).
//
// Exactness of the OUT tests (the E8 argument, nd_tri_cull.h R1-R4): clip position is affine in the position attribute,
// so a homogeneous plane L with L < -slack on all 8 corners of the box (upper bound over the error intervals, plus the
// fp32 clipping slack) is < 0 on the box's hull, every triangle in it and every polygon clipping cuts from them; pixel
// edges use the sample-centre rule with the snapping margin M PLUS a 1 px guard. No division by w in any OUT test.
//
// Mutation hooks (OCC_SPLIT_MUTANT = 1..36, host tests only; 0 in every real build; 13..35: each sub-condition of the
// OBE candidate, the FC slack / z planes, vz's own filters, the relative pad / margin, nz, obm, the window's bits / neg
// label; 36 = earlier: a depth-biased writer kept in vz).
//
// (gta4_quest_occ_split_zsrc): vz no longer evaluates depth-biased writers (kStBias: the bias moves the written value
// off the box's own depth range, so "its fragments are in the final depth" does not bound the final value by zf); the
// window counts vz per VRS zone of the rectangle (vrs, zvz / zvzn); the caller runs a second window on 822 for zsrc 2
// (ZsrcPick) and appends FormatZsrcTail to the line (only with zsrc).
//
// Fix round: M1 the depth classes' denominator nz (line v=3) and the parser's depth gates; M2 the depth pad / margin
// relative to the value (near-miss counter obm); m11 an OBE candidate must be visible in the eye; m6 bits / neg per
// frame (SplitWindow::bits / neg / mix); m8 candidates filtered once per frame + the fence's own time (fence_ns).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "../deferred/nd_tri_cull.h"
#include "occ_split_types.h"
#include "occ_truth_logic.h"
#include "occ_zsrc_logic.h"  // The depth reference (gta4_quest_occ_split_zsrc), the VRS zones
#include "occ_tri_index.h"  // the per-triangle pass' index reads (bounded, one width per loop)

#ifndef OCC_SPLIT_MUTANT
#define OCC_SPLIT_MUTANT 0
#endif
#ifndef OCC_CAP_MUTANT
#define OCC_CAP_MUTANT 0  // (occ_split_cap.h's mutants; 3 lives in AddFrame's vz hit)
#endif

namespace quest_occ {

inline constexpr double kSplitGuardPx = 1.0;      // pixel guard on top of the E8 snapping margin
inline constexpr double kWMin = 0.05;             // a corner at w <= this (lower bound): NEAR, no rect / depth
// Raw depth margin of OB / vz (was an absolute 2^-16 = 256 D24 quanta, which at reversed-Z far distances is a large
// share of the value itself and biased OB down): an absolute part (4 D24 quanta: the UNORM conversion is within 1)
// plus kDepthRel of the compared value (the rasterizer's fp32 depth plane / interpolation and the D32F rounding are
// relative errors; 2^-12 is thousands of fp32 ulps). DepthMarginAt is the margin at value z.
inline constexpr float kDepthMargin = 4.0f / 16777215.0f;
inline constexpr double kDepthRel = 1.0 / 4096.0;
inline double DepthMarginAt(double z, double abs_margin) {
#if OCC_SPLIT_MUTANT == 32
  (void)z, (void)abs_margin;
  return 1.0 / 65536.0;  // MUTANT 32: the absolute margin of the first build
#else
  return abs_margin + kDepthRel * std::fabs(z);
#endif
}
inline constexpr uint32_t kTriKDefault = 16;      // gta4_quest_occ_split_tri 0 -> 1 of 16 eligible draws
inline constexpr uint32_t kSplitTripExtraMs = 16; // added to the trip floor on split frames (UNMERGE + hooks)
// Fix round: the fence-side statistics (FarMin / NearMax scans, the OBE candidates) are timed per frame and have their
// own trip (the trip only sees the recording): one fence over kFenceOnceNs, or kFenceRun in a row over kFenceSlowNs,
// turns the split census off for the launch ('occ-split: fence TRIPPED', the parser fails the lap).
inline constexpr uint64_t kFenceOnceNs = 50'000'000ull, kFenceSlowNs = 10'000'000ull;
inline constexpr uint32_t kFenceRun = 8;
struct FenceTrip {
  uint32_t slow = 0;
  bool tripped = false;
  bool Step(uint64_t ns) {  // true on the frame it trips
    if (tripped) return false;
    slow = ns > kFenceSlowNs ? slow + 1 : 0;
    tripped = ns > kFenceOnceNs || slow >= kFenceRun;
    return tripped;
  }
};
// gta4_quest_occ_split bits
enum : uint32_t { kSplitGeom = 1, kSplitDepth = 2, kSplitTri = 4, kSplitUnmerge = 8, kSplitBits = 15 };
// gta4_quest_occ_split_neg (negative controls; each must make its violation counter fire)
enum : uint32_t {
  kNegNone = 0,
  kNegLeftForms = 1,   // the right eye evaluated with the LEFT eye's clip forms -> vf
  kNegShrink = 2,      // the box shrunk to 50 % about its centre -> vf
  kNegDepthSwap = 3,   // the depth grid's far / near channels swapped -> vz
  kNegWinHalf = 4,     // the window's top edge moved to its vertical middle (the upper half treated as outside) -> vf
  kNegCount = 5
};

// ---- geometry ---------------------------------------------------------------------------------------------------
// Per eye: the view of the draw (NdCullViews: viewport transform, scissor, scissor x window, z mode), whether the
// window is active, its top edge, the viewport's depth range.
struct EyeIn {
  ::quest_nd::NdCullView view;
  bool win_on = false;
  int32_t win_y0 = 0;
  double dmin = 0.0, dmax = 1.0;
};
enum : uint32_t { kEyFc = 1, kEyTop = 2, kEyWin = 4, kEyNear = 8, kEyClamp = 16 };
struct EyeOut {
  uint32_t bits = 0;
  int16_t rect[4] = {0, 0, 0, 0};
  float zn = 0.f, zf = 0.f;
  float zp = 0.f;  // the clipping pad inside zn / zf (raw depth units)
};

// The 8 corners of [mn, mx] as positions (x, y, z, 1).
inline void BoxCorners(const float mn[3], const float mx[3], double p[8][4]) {
  for (int k = 0; k < 8; ++k) {
    p[k][0] = (k & 1) ? mx[0] : mn[0];
    p[k][1] = (k & 2) ? mx[1] : mn[1];
    p[k][2] = (k & 4) ? mx[2] : mn[2];
    p[k][3] = 1.0;
  }
}
// Negative control 2: the box shrunk to half its size about its centre (NOT conservative: vf must fire).
inline void ShrinkBox(float mn[3], float mx[3]) {
  for (int a = 0; a < 3; ++a) {
    const float c = 0.5f * (mn[a] + mx[a]), h = 0.25f * (mx[a] - mn[a]);
    mn[a] = c - h, mx[a] = c + h;
  }
}

namespace split_detail {
// L < -slack on all 8 corners (upper bound over the intervals); slack = the fp32 clipping error bound of
// nd_tri_cull.h (kClipRel * max_i |a| . (|v_i| + e_i)): triangles inside the box may be clipped by the GPU.
inline bool BoxBelow(const ::quest_nd::NdClipVertex* c, double ax, double ay, double az, double aw) {
  using namespace ::quest_nd::nd_cull_detail;
  double slack = 0.0;
  for (int i = 0; i < 8; ++i) {
    const ::quest_nd::NdClipVertex& p = c[i];
    slack = std::max(slack, std::fabs(ax) * (std::fabs(p.v[0]) + p.e[0]) + std::fabs(ay) * (std::fabs(p.v[1]) + p.e[1]) +
                                std::fabs(az) * (std::fabs(p.v[2]) + p.e[2]) + std::fabs(aw) * (std::fabs(p.v[3]) + p.e[3]));
  }
#if OCC_SPLIT_MUTANT == 23
  slack = 0.0;  // MUTANT 23: no fp32 clipping slack
#else
  slack *= kClipRel;
#endif
  for (int i = 0; i < 8; ++i)
    if (!(PlaneUpper(c[i], ax, ay, az, aw) + slack < 0.0)) return false;
  return true;
}
// a / w over a in [a - ea, a + ea], w in [w - ew, w + ew] (w - ew > 0).
inline void Ratio(double a, double ea, double w, double ew, double* lo, double* hi) {
  const double q[4] = {(a - ea) / (w - ew), (a - ea) / (w + ew), (a + ea) / (w - ew), (a + ea) / (w + ew)};
  *lo = std::min(std::min(q[0], q[1]), std::min(q[2], q[3]));
  *hi = std::max(std::max(q[0], q[1]), std::max(q[2], q[3]));
}
inline int16_t Clamp16(double v) {
  return int16_t(std::clamp(v, -32768.0, 32767.0));
}
}  // namespace split_detail

// One eye's verdict on a box given as its 8 clip corners (NdCullClipVertex of BoxCorners).
inline EyeOut ClassifyEye(const ::quest_nd::NdClipVertex c[8], const EyeIn& in) {
  using namespace ::quest_nd::nd_cull_detail;
  using split_detail::BoxBelow;
  EyeOut o;
  const ::quest_nd::NdCullView& v = in.view;
  // Frustum: behind (w < 0), x / y planes, z planes only without depth clamp.
#if OCC_SPLIT_MUTANT == 1
  bool fc = BoxBelow(c, 0, 0, 0, 1) || BoxBelow(c, 1, 0, 0, -1) ||  // MUTANT 1: x + w < 0 written as x - w < 0
            BoxBelow(c, -1, 0, 0, 1) || BoxBelow(c, 0, 1, 0, 1) || BoxBelow(c, 0, -1, 0, 1);
#else
  bool fc = BoxBelow(c, 0, 0, 0, 1) || BoxBelow(c, 1, 0, 0, 1) || BoxBelow(c, -1, 0, 0, 1) || BoxBelow(c, 0, 1, 0, 1) ||
            BoxBelow(c, 0, -1, 0, 1);
#endif
#if OCC_SPLIT_MUTANT == 3
  const uint8_t zm = v.z_mode ? v.z_mode : 1;  // MUTANT 3: z planes used under depth clamp
#else
  const uint8_t zm = v.z_mode;
#endif
  if (zm == 1)
    fc = fc || BoxBelow(c, 0, 0, 1, 0) || BoxBelow(c, 0, 0, -1, 1);
  else if (zm == 2)
#if OCC_SPLIT_MUTANT == 24
    fc = fc || BoxBelow(c, 0, 0, 1, 0) || BoxBelow(c, 0, 0, -1, 1);  // MUTANT 24: z < -w written as z < 0
#else
    fc = fc || BoxBelow(c, 0, 0, 1, 1) || BoxBelow(c, 0, 0, -1, 1);
#endif
  if (!v.z_mode) o.bits |= kEyClamp;
  // Pixel edges of scissor x window (sample centres, E8 margin + guard).
#if OCC_SPLIT_MUTANT == 2
  const double m = 0.0;  // MUTANT 2: no margin, no guard
#else
  const double m = kMargin + kSplitGuardPx;
#endif
  const auto out_rect = [&](int32_t x0, int32_t x1, int32_t y0, int32_t y1) {
    if (x1 <= x0 || y1 <= y0) return true;  // an empty rectangle draws nothing
    const double left = double(x0) + 0.5 - m, right = double(x1) - 0.5 + m;
    const double top = double(y0) + 0.5 - m, bottom = double(y1) - 0.5 + m;
    return BoxBelow(c, v.hx, 0, 0, v.ox - left) || BoxBelow(c, -v.hx, 0, 0, -(v.ox - right)) ||
           BoxBelow(c, 0, v.hy, 0, v.oy - top) || BoxBelow(c, 0, -v.hy, 0, -(v.oy - bottom));
  };
  const bool win = fc || out_rect(v.ex0, v.ex1, v.ey0, v.ey1);
  // The window's top edge alone (only where it lies below the scissor's top: else it is the scissor's edge).
#if OCC_SPLIT_MUTANT == 29
  const bool top = in.win_on &&  // MUTANT 29: TOP although the window top is the scissor top
#else
  const bool top = in.win_on && in.win_y0 > v.sy0 &&
#endif
                   BoxBelow(c, 0, v.hy, 0, v.oy - (double(in.win_y0) + 0.5 - m));
  if (fc) o.bits |= kEyFc;
  if (win) o.bits |= kEyWin;
  if (top) o.bits |= kEyTop;
  // Rectangle and depth range of the box in this eye (meaningful when it is not out).
  const double dlo = std::min(in.dmin, in.dmax), dhi = std::max(in.dmin, in.dmax);
  double wlo = std::numeric_limits<double>::infinity(), whi = 0.0;
  for (int i = 0; i < 8; ++i) wlo = std::min(wlo, c[i].v[3] - c[i].e[3]), whi = std::max(whi, c[i].v[3] + c[i].e[3]);
#if OCC_SPLIT_MUTANT == 4
  const bool near = !(wlo > -1e30);  // MUTANT 4: a corner at w <= 0 accepted for a rect
#else
  const bool near = !(wlo > kWMin);
#endif
  if (near) {
    o.bits |= kEyNear;
    o.rect[0] = split_detail::Clamp16(v.ex0), o.rect[1] = split_detail::Clamp16(v.ey0);
    o.rect[2] = split_detail::Clamp16(v.ex1), o.rect[3] = split_detail::Clamp16(v.ey1);
    o.zn = float(dhi), o.zf = float(dlo);
    return o;
  }
  double xlo = 1e300, xhi = -1e300, ylo = 1e300, yhi = -1e300, zlo = 1e300, zhi = -1e300;
  double maxx = 0.0, maxy = 0.0, maxz = 0.0;
  for (int i = 0; i < 8; ++i) {
    const ::quest_nd::NdClipVertex& p = c[i];
    double lo, hi;
    split_detail::Ratio(p.v[0], p.e[0], p.v[3], p.e[3], &lo, &hi);
    xlo = std::min(xlo, lo), xhi = std::max(xhi, hi);
    split_detail::Ratio(p.v[1], p.e[1], p.v[3], p.e[3], &lo, &hi);
    ylo = std::min(ylo, lo), yhi = std::max(yhi, hi);
    split_detail::Ratio(p.v[2], p.e[2], p.v[3], p.e[3], &lo, &hi);
    zlo = std::min(zlo, lo), zhi = std::max(zhi, hi);
    maxx = std::max(maxx, std::fabs(p.v[0]) + p.e[0]);
    maxy = std::max(maxy, std::fabs(p.v[1]) + p.e[1]);
    maxz = std::max(maxz, std::fabs(p.v[2]) + p.e[2]);
  }
  // pixels: x_f = ox + hx * (x / w); the projective image of the box is the hull of its corners' images (w > 0)
  double pxlo = v.ox + v.hx * (v.hx >= 0 ? xlo : xhi), pxhi = v.ox + v.hx * (v.hx >= 0 ? xhi : xlo);
  double pylo = v.oy + v.hy * (v.hy >= 0 ? ylo : yhi), pyhi = v.oy + v.hy * (v.hy >= 0 ? yhi : ylo);
  // clipping error after the divide (nd_tri_cull.h R6): 2^-16 * 2 (|h| max|c| + D max w) / min w
  const double dx = std::max(std::fabs(pxlo - v.ox), std::fabs(pxhi - v.ox));
  const double dy = std::max(std::fabs(pylo - v.oy), std::fabs(pyhi - v.oy));
  const double ex = kClipRel * 2.0 * (std::fabs(v.hx) * maxx + dx * whi) / wlo;
  const double ey = kClipRel * 2.0 * (std::fabs(v.hy) * maxy + dy * whi) / wlo;
#if OCC_SPLIT_MUTANT == 12
  double x0 = std::ceil(pxlo), x1 = std::floor(pxhi), y0 = std::ceil(pylo), y1 = std::floor(pyhi);  // MUTANT 12: inward
  (void)ex, (void)ey;
#elif OCC_SPLIT_MUTANT == 28
  double x0 = std::floor(pxlo), x1 = std::ceil(pxhi), y0 = std::floor(pylo), y1 = std::ceil(pyhi);  // MUTANT 28: no guard
  (void)ex, (void)ey;
#else
  double x0 = std::floor(pxlo - kMargin - ex) - 1.0, x1 = std::ceil(pxhi + kMargin + ex) + 1.0;
  double y0 = std::floor(pylo - kMargin - ey) - 1.0, y1 = std::ceil(pyhi + kMargin + ey) + 1.0;
#endif
  x0 = std::max(x0, double(v.ex0)), y0 = std::max(y0, double(v.ey0));
  x1 = std::min(x1, double(v.ex1)), y1 = std::min(y1, double(v.ey1));
  if (!(std::isfinite(x0) && std::isfinite(x1) && std::isfinite(y0) && std::isfinite(y1))) {
    o.bits |= kEyNear;  // (cannot happen with finite corners and w > kWMin; kept as NEAR, never as a rect)
    o.rect[0] = split_detail::Clamp16(v.ex0), o.rect[1] = split_detail::Clamp16(v.ey0);
    o.rect[2] = split_detail::Clamp16(v.ex1), o.rect[3] = split_detail::Clamp16(v.ey1);
    o.zn = float(dhi), o.zf = float(dlo);
    return o;
  }
  o.rect[0] = split_detail::Clamp16(x0), o.rect[1] = split_detail::Clamp16(y0);
  o.rect[2] = split_detail::Clamp16(x1), o.rect[3] = split_detail::Clamp16(y1);
  // raw depth: ndc = z / w (0..1) or z / w * 0.5 + 0.5 (-1..1); depth = dmin + (dmax - dmin) ndc, within [dlo, dhi]
  double nlo = zlo, nhi = zhi;
  if (v.z_mode == 2) nlo = 0.5 * zlo + 0.5, nhi = 0.5 * zhi + 0.5;
  const double da = in.dmin + (in.dmax - in.dmin) * nlo, db = in.dmin + (in.dmax - in.dmin) * nhi;
  // The clipping / divide error of z / w (nd_tri_cull.h R6, the same form as ex / ey above): 2^-16 * 2 (max|z| +
  // |ndc z| max w) / min w in NDC, times the viewport's depth scale. RELATIVE (the absolute 1e-6 + 2^-14 it
  // replaces is most of a reversed-Z value far away: a box at 800 m was OB only behind 494 m).
  const double ndz = std::max(std::fabs(zlo), std::fabs(zhi));
  const double ez = kClipRel * 2.0 * (maxz + ndz * whi) / wlo;
#if OCC_SPLIT_MUTANT == 31
  const double pad = 1e-6 + kClipRel * 4.0;  // MUTANT 31: the absolute pad of the first build
  (void)ez;
#else
  const double pad = ez * std::fabs(in.dmax - in.dmin) * (v.z_mode == 2 ? 0.5 : 1.0);
#endif
  o.zn = float(std::clamp(std::max(da, db) + pad, dlo, dhi));
  o.zf = float(std::clamp(std::min(da, db) - pad, dlo, dhi));
  o.zp = float(pad);
  if (!(o.zn >= o.zf)) o.zn = float(dhi), o.zf = float(dlo), o.zp = 0.f;  // (NaN: the whole range)
  return o;
}

// The draw's word from its two eyes.
inline uint32_t ComposeWord(const EyeOut& l, const EyeOut& r, bool win_on_l, bool win_on_r) {
  uint32_t w = kSpNoted;
  const EyeOut* e[2] = {&l, &r};
  for (int k = 0; k < 2; ++k) {
    const uint32_t b = e[k]->bits;
    if (b & kEyFc) w |= k ? kSpFcR : kSpFcL;
    if (b & (kEyWin | kEyFc)) w |= k ? kSpWinR : kSpWinL;
    if (b & kEyTop) w |= k ? kSpTopR : kSpTopL;
    if (b & kEyNear) w |= k ? kSpNearR : kSpNearL;
    if (b & kEyClamp) w |= kSpClamp;
  }
  if (win_on_l) w |= kSpWinOnL;
  if (win_on_r) w |= kSpWinOnR;
  return w;
}

// ---- depth -------------------------------------------------------------------------------------------------------
// The frame's two-channel level 0 (hiz_l0x.comp) as the census owns it: per eye a w x h grid of cells of f x f source
// pixels; far = MIN raw (farthest surface, unknown 0), near = MAX raw (nearest surface, unknown 1).
struct DepthGrid {
  bool ok = false;
  uint32_t sw = 0, sh = 0, f = 1, w = 0, h = 0;
  const float* far[2] = {nullptr, nullptr};
  const float* near[2] = {nullptr, nullptr};
};
inline bool CellRange(const DepthGrid& g, const int16_t r[4], uint32_t* cx0, uint32_t* cy0, uint32_t* cx1,
                      uint32_t* cy1) {
  const int32_t x0 = std::max<int32_t>(0, r[0]), y0 = std::max<int32_t>(0, r[1]);
  const int32_t x1 = std::min<int32_t>(int32_t(g.sw), r[2]), y1 = std::min<int32_t>(int32_t(g.sh), r[3]);
  if (x1 <= x0 || y1 <= y0 || !g.f || !g.w || !g.h) return false;
  *cx0 = std::min<uint32_t>(uint32_t(x0) / g.f, g.w - 1), *cy0 = std::min<uint32_t>(uint32_t(y0) / g.f, g.h - 1);
  *cx1 = std::min<uint32_t>(uint32_t(x1 - 1) / g.f, g.w - 1), *cy1 = std::min<uint32_t>(uint32_t(y1 - 1) / g.f, g.h - 1);
  return true;
}
// MIN of the far channel over the cells the rectangle touches (the farthest surface there); -1 when empty.
inline float FarMin(const DepthGrid& g, int eye, const int16_t r[4], bool swap) {
  uint32_t x0, y0, x1, y1;
  if (!CellRange(g, r, &x0, &y0, &x1, &y1)) return -1.0f;
#if OCC_SPLIT_MUTANT == 5
  const float* c = swap ? g.far[eye] : g.near[eye];  // MUTANT 5: the channels swapped
#else
  const float* c = swap ? g.near[eye] : g.far[eye];
#endif
  float m = 2.0f;
  for (uint32_t y = y0; y <= y1; ++y)
    for (uint32_t x = x0; x <= x1; ++x) m = std::min(m, c[size_t(y) * g.w + x]);
  return m;
}
// MAX of the near channel over the cells the rectangle touches (the nearest surface there); 2 when empty.
inline float NearMax(const DepthGrid& g, int eye, const int16_t r[4], bool swap) {
  uint32_t x0, y0, x1, y1;
  if (!CellRange(g, r, &x0, &y0, &x1, &y1)) return 2.0f;
  const float* c = swap ? g.far[eye] : g.near[eye];
  float m = -1.0f;
  for (uint32_t y = y0; y <= y1; ++y)
    for (uint32_t x = x0; x <= x1; ++x) m = std::max(m, c[size_t(y) * g.w + x]);
  return m;
}
inline bool RectsOverlap(const int16_t a[4], const int16_t b[4]) {
  return a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3] && a[2] > a[0] && a[3] > a[1] && b[2] > b[0] &&
         b[3] > b[1];
}

// ---- statistics --------------------------------------------------------------------------------------------------
struct DI {
  uint64_t d = 0, i = 0;
  void Add(uint32_t n) { ++d, i += n; }
  void Add(const DI& o) { d += o.d, i += o.i; }
};
// Rule-T eligibility refusals over hidden-both, in-class draws (one draw may have several).
enum : uint32_t { kRfClamp = 0, kRfClip, kRfBias, kRfPoly, kRfSmask, kRfDfunc, kRfNoWrite, kRfSside, kRfStest, kRfNear,
                  kRfCount };
inline constexpr const char* kRfName[kRfCount] = {"clamp", "clip", "bias", "poly", "smask",
                                                  "dfunc", "nowr", "sside", "stest", "near"};

// The two eyes' sample state of a both-eye answer (taped: known per eye; multiview: only the sum).
inline void EyeHidden(Verdict v, bool* hl, bool* hr) {
  *hl = v == kVHiddenBoth || v == kVHiddenLeft;
  *hr = v == kVHiddenBoth || v == kVHiddenRight;
}

// A draw's visibility in eye e from its both-eye answer (taped: per eye; multiview: the sum, so "not hidden in both").
inline bool VisibleIn(const Draw& d, Verdict v, int e) {
  if (!BothEyeAnswer(v)) return false;
  if (d.mode == kModeTaped) {
    bool h[2];
    EyeHidden(v, &h[0], &h[1]);
    return !h[e];
  }
  return v != kVHiddenBoth;
}

// Violation capture (occ_split_cap.h): one violating draw-eye of a frame, AddFrame's optional sink. eye 2 = both eyes
// (multiview: per-eye unattributable). vz: the nearest final depth over the rectangle and the margin it was compared
// with.
enum : uint8_t { kVioF = 0, kVioZ = 1, kVioT = 2, kVioKinds = 3 };
inline constexpr const char* kVioName[kVioKinds] = {"vf", "vz", "vt"};
struct VioHit {
  uint8_t kind = 0, eye = 0;
  uint32_t k = 0;
  double near_max = 0.0, margin = 0.0;
};
inline void PushHit(std::vector<VioHit>* hits, uint8_t kind, uint8_t eye, size_t k, double near_max = 0.0,
                    double margin = 0.0) {
  if (!hits || hits->size() >= hits->capacity()) return;  // (reserved once: never grows on a sample frame)
  VioHit h;
  h.kind = kind, h.eye = eye, h.k = uint32_t(k), h.near_max = near_max, h.margin = margin;
  hits->push_back(h);
}

// One ~5-s window of the split census. Every count is over opq draws answered in both eyes (queried, available).
// Closure: hb = uh + (fc + top + win - ov) + ne + obe + ob + ad + rd.
struct SplitWindow {
  uint64_t frames = 0, wframes = 0;  // sample frames read / of them windowed (windows on)
  uint64_t zok = 0, zref = 0;        // ... with the depth grid / without (refused, tripped, stale, not this frame)
  uint32_t bits = 0, neg = 0;        // the frames' gta4_quest_occ_split / _neg (per slot)
  bool mix = false;                  // ... not the same on every frame of the window
  DI n, hb;                          // answered / hidden in both eyes (the truth)
  DI u[kUnkCount];                   // bound / view unknown by reason (u[0] unused)
  DI uh;                             // unknown and hidden in both eyes
  DI fc, top, win;                   // out of both eyes: frustum / window top / any rect edge (first match wins)
  uint64_t ov = 0;                   // out-class draws that are NOT hidden in both eyes (violations, see vf)
  DI e1;                             // out of exactly one eye
  DI ne, obe, ob, ad, rd;            // hidden both, known, in: no effect / OB with earlier candidate / OB / alpha / rest
  DI el, obel;                       // hidden both, in, no eligibility refusal / of them OBE
  // Fix round: the depth classes' own denominator - answered opq draws with a known bound on a frame whose grid was
  // read, at the grid's size, without depth clamp (OB / OBE / RD-by-depth are decided on exactly these).
  DI nz;
  // Fix round: hidden-both draws that miss OB only by the pad + margin (unpadded nearest depth in front of the
  // farthest final value in every in-eye): what the conservative margins cost. Not a class (inside AD / RD).
  DI obm;
  uint64_t ref[kRfCount] = {};
  uint64_t vf = 0, vz = 0, vt = 0, vzn = 0;  // violations (must be 0) / draws-eyes vz was evaluated on
  DI tri, tri_hb, tri_ge;            // triangle subset / of them hidden both / of those in-class and GE in both eyes
  uint64_t mv = 0;                   // multiview draws (per-eye unattributable)
  uint64_t zsz = 0;                  // draws whose target size is not the depth grid's (depth not evaluated)
  uint64_t cpu_ns = 0;               // split hooks' CPU time over the window's sample frames
  uint64_t fence_ns = 0;             // AddFrame's own CPU time at the fences
  uint64_t zgpu_ns = 0, zgpu_n = 0;  // the depth pass' GPU time
  // (gta4_quest_occ_split_zsrc): the frames' reference mode (NoteZsrc; zmix: not the same on every frame), the frames
  // with a non-zero mode / of them with the reference grid read, vz per VRS zone of the rectangle; vrs is the CALLER's
  // per-frame input (the frame's rate map), read by AddFrame.
  uint32_t zsrc = 0;
  bool zmix = false;
  uint64_t zs_frames = 0, zs_eng = 0;
  uint64_t zvz[kZones] = {}, zvzn[kZones] = {};
  VrsZone vrs;

  // OBE candidates per eye of the frame being added (filtered once, not per occludee)
  std::vector<uint32_t> cand_[2];

  // One frame's reference mode (before its AddFrame); engaged = the mode's own grid was read.
  void NoteZsrc(uint32_t mode, bool engaged) {
    if (frames && mode != zsrc_last) zmix = true;  // (called before the frame's AddFrame)
    zsrc_last = mode;
    zsrc = std::max(zsrc, mode);
    if (mode) {
      ++zs_frames;
      if (engaged) ++zs_eng;
    }
  }
  uint32_t zsrc_last = 0;

  // hits (violation capture, may be null): every violating draw-eye of this frame, in draw order, up to its capacity.
  void AddFrame(const std::vector<Draw>& draws, const std::vector<Verdict>& v, bool windowed, const DepthGrid* g,
                uint32_t neg_in, float margin, uint32_t bits_in, std::vector<VioHit>* hits = nullptr) {
    if (!frames) {
      bits = bits_in, neg = neg_in;
    } else if (bits != bits_in || neg != neg_in) {
#if OCC_SPLIT_MUTANT != 35
      mix = true;  // (MUTANT 35: a change inside the window not flagged)
#endif
      bits |= bits_in, neg = std::max(neg, neg_in);
    }
    ++frames;
    if (windowed) ++wframes;
    const bool gok = g && g->ok;
    if (gok) ++zok; else ++zref;
    const bool swap = neg_in == kNegDepthSwap;
    const size_t nd = std::min(draws.size(), v.size());
    // the frame's certified depth writers per eye, in draw order (an OBE candidate: noted, known, a G draw of no run /
    // stale mark, a plain GREATER / GEQUAL depth writer, in the eye (not out, not NEAR) and VISIBLE there - a draw
    // with no sample in the eye wrote no depth there)
    for (int e = 0; e < 2; ++e) cand_[e].clear();
    if (gok) {
      for (size_t j = 0; j < nd; ++j) {
        const Draw& o = draws[j];
        const uint32_t ow = o.sp.word;
#if OCC_SPLIT_MUTANT == 14
        if (!(ow & kSpNoted) || o.sp.Unk()) continue;  // MUTANT 14: a run / stale / non-G candidate accepted
#else
        if (!(ow & kSpNoted) || o.sp.Unk() || (o.cls & (kClsRun | kClsStale)) || !(o.cls & kClsG)) continue;
#endif
        const uint16_t os = o.sp.st;
#if OCC_SPLIT_MUTANT == 15
        if (!(os & kStValid)) continue;  // MUTANT 15: the candidate's writer-state filter dropped
#else
        if (!(os & kStValid) || (os & (kStDfunc | kStNoWrite | kStAlpha | kStClipPl | kStBias | kStPoly | kStClamp)))
          continue;
#endif
        for (int e = 0; e < 2; ++e) {
#if OCC_SPLIT_MUTANT == 16
          (void)ow;  // MUTANT 16: a candidate out / NEAR in the eye accepted
#else
          if ((ow & (e ? kSpWinR : kSpWinL)) || (ow & (e ? kSpNearR : kSpNearL))) continue;
#endif
#if OCC_SPLIT_MUTANT != 17
          if (!VisibleIn(o, v[j], e)) continue;  // (MUTANT 17: a candidate hidden in the eye accepted)
#endif
          cand_[e].push_back(uint32_t(j));
        }
      }
    }
    for (size_t k = 0; k < nd; ++k) {
      const Draw& d = draws[k];
      if (!(GroupMask(d.cls) & (1u << kGOpq)) || !BothEyeAnswer(v[k])) continue;
      const uint32_t ni = d.indices;
      const bool hbk = v[k] == kVHiddenBoth;
      n.Add(ni);
      if (hbk) hb.Add(ni);
      const bool taped = d.mode == kModeTaped;
      if (d.mode == kModeMultiview) ++mv;
      const uint32_t w = d.sp.word;
      const uint32_t unk = (d.cls & kClsRun) ? kUnkRun : (w & kSpNoted) ? d.sp.Unk() : kUnkNote;
      if (unk) {
        u[std::min<uint32_t>(unk, kUnkCount - 1)].Add(ni);
        if (hbk) uh.Add(ni);
        continue;
      }
      bool hid[2];
      EyeHidden(v[k], &hid[0], &hid[1]);
      const bool out[2] = {(w & kSpWinL) != 0, (w & kSpWinR) != 0};
      const bool nearb[2] = {(w & kSpNearL) != 0, (w & kSpNearR) != 0};
      const bool both_out = out[0] && out[1];
      // vf: out in an eye that passed samples there
      if (taped) {
        for (int e = 0; e < 2; ++e)
#if OCC_SPLIT_MUTANT == 7
          if (out[e] && hid[e]) ++vf, PushHit(hits, kVioF, uint8_t(e), k);  // MUTANT 7: the predicate inverted
#else
          if (out[e] && !hid[e]) ++vf, PushHit(hits, kVioF, uint8_t(e), k);
#endif
      } else if (both_out && !hbk) {
        ++vf, PushHit(hits, kVioF, 2, k);
      }
      if (both_out) {
        if ((w & kSpFcL) && (w & kSpFcR)) fc.Add(ni);
        else if ((w & kSpTopL) && (w & kSpTopR)) top.Add(ni);
        else win.Add(ni);
        if (!hbk) ++ov;
      } else if (out[0] != out[1]) {
        e1.Add(ni);
      }
      // triangle subset
      if (w & kSpTri) {
        tri.Add(ni);
        if (hbk) tri_hb.Add(ni);
        const bool ge[2] = {(w & kSpGeL) != 0, (w & kSpGeR) != 0};
        if (taped) {
          for (int e = 0; e < 2; ++e)
#if OCC_SPLIT_MUTANT == 9
            if (ge[e] && hid[e]) ++vt, PushHit(hits, kVioT, uint8_t(e), k);  // MUTANT 9: the predicate inverted
#else
            if (ge[e] && !hid[e]) ++vt, PushHit(hits, kVioT, uint8_t(e), k);
#endif
#if OCC_SPLIT_MUTANT == 30
        } else if (false) {  // MUTANT 30: the multiview vt branch dropped
#else
        } else if (ge[0] && ge[1] && !hbk) {
#endif
          ++vt, PushHit(hits, kVioT, 2, k);
        }
        if (hbk && !both_out && ge[0] && ge[1]) tri_ge.Add(ni);
      }
      // depth
      const bool size_ok = gok && d.sp.tw == g->sw && d.sp.th == g->sh;
      if (gok && !size_ok) ++zsz;
#if OCC_SPLIT_MUTANT == 13
      const bool depth_ok = size_ok;  // MUTANT 13: the depth classes evaluated under depth clamp
#else
      const bool depth_ok = size_ok && !(w & kSpClamp);
#endif
#if OCC_SPLIT_MUTANT == 34
      nz.Add(ni);  // MUTANT 34: the depth denominator counts every known draw
#else
      if (depth_ok) nz.Add(ni);
#endif
      const uint16_t st = d.sp.st;
#if OCC_SPLIT_MUTANT == 26
      const bool writer = true;  // MUTANT 26: vz evaluated on non-writers
#elif OCC_SPLIT_MUTANT == 36
      const bool writer = (st & kStValid) && !(st & (kStDfunc | kStNoWrite));  // MUTANT 36: a biased writer kept
#else
      const bool writer = (st & kStValid) && !(st & (kStDfunc | kStNoWrite | kStBias));
#endif
      // vz: a visible depth writer's own fragments are in the final depth (GREATER / GEQUAL only raise it): the
      // nearest final value over its rectangle cannot be farther than its box's farthest point.
      if (depth_ok && taped && writer) {
        for (int e = 0; e < 2; ++e) {
#if OCC_SPLIT_MUTANT == 25
          if (hid[e] || out[e]) continue;  // MUTANT 25: vz evaluated on NEAR eyes
#else
          if (hid[e] || out[e] || nearb[e]) continue;
#endif
          const int16_t* r = d.sp.rect[e];
          if (r[2] <= r[0] || r[3] <= r[1]) continue;
          ++vzn;
          const double zf = d.sp.zf[e];
          const double nmax = NearMax(*g, e, r, swap), zmar = DepthMarginAt(zf, margin);
          {  // Per VRS zone of the rectangle (kZoneNone without a map)
            const uint32_t zn = ZoneOf(vrs, r);
            ++zvzn[zn];
            if (nmax < zf - zmar) ++zvz[zn];
          }
#if OCC_SPLIT_MUTANT == 8
          if (nmax >= zf - zmar) ++vz, PushHit(hits, kVioZ, uint8_t(e), k, nmax, zmar);  // MUTANT 8: inverted
#elif OCC_CAP_MUTANT == 3
          if (nmax < zf - zmar) ++vz, PushHit(hits, kVioZ, 2, k, nmax, zmar);  // MUTANT 3 (cap): the eye dropped
#else
          if (nmax < zf - zmar) ++vz, PushHit(hits, kVioZ, uint8_t(e), k, nmax, zmar);
#endif
        }
      }
      if (!hbk || both_out) continue;
      // hidden in both eyes, bound known, in at least one eye: what proves it?
      uint32_t refs = 0;
      if (!(st & kStValid)) refs |= 1u << kRfDfunc;  // (no state: treated as not eligible)
      if (st & kStClamp) refs |= 1u << kRfClamp;
      if (st & kStClipPl) refs |= 1u << kRfClip;
      if (st & kStBias) refs |= 1u << kRfBias;
      if (st & kStPoly) refs |= 1u << kRfPoly;
      if (st & kStSmask) refs |= 1u << kRfSmask;
      if (st & kStDfunc) refs |= 1u << kRfDfunc;
      if (st & kStNoWrite) refs |= 1u << kRfNoWrite;
      if (st & kStSside) refs |= 1u << kRfSside;
      if (st & kStStest) refs |= 1u << kRfStest;
      for (int e = 0; e < 2; ++e)
        if (!out[e] && nearb[e]) refs |= 1u << kRfNear;
      for (uint32_t b = 0; b < kRfCount; ++b)
        if (refs & (1u << b)) ++ref[b];
      const bool elig = refs == 0;
      if (elig) el.Add(ni);
      const bool ne_state = (st & kStValid) && (st & kStNe);
#if OCC_SPLIT_MUTANT != 6
      if (ne_state) {
        ne.Add(ni);
        continue;
      }
#endif
      // OB: behind the final depth in every eye where it is in (near miss: behind only without the pad + margin)
      bool ob_all = depth_ok, ob_any = false, nm_all = depth_ok;
      if (depth_ok) {
        for (int e = 0; e < 2; ++e) {
          if (out[e]) continue;
          const int16_t* r = d.sp.rect[e];
#if OCC_SPLIT_MUTANT == 18
          const bool rect_ok = r[2] > r[0] && r[3] > r[1];  // MUTANT 18: OB accepted for a NEAR eye
#else
          const bool rect_ok = !nearb[e] && r[2] > r[0] && r[3] > r[1];
#endif
          const float fm = rect_ok ? FarMin(*g, e, r, swap) : -1.0f;
#if OCC_SPLIT_MUTANT == 22
          const bool ob_e = rect_ok && fm >= 0.0f && d.sp.zn[e] - DepthMarginAt(fm, margin) < fm;  // MUTANT 22: sign
#else
          const bool ob_e = rect_ok && fm >= 0.0f && d.sp.zn[e] + DepthMarginAt(fm, margin) < fm;
#endif
#if OCC_SPLIT_MUTANT == 33
          const bool nm_e = rect_ok && fm >= 0.0f && d.sp.zn[e] < fm;  // MUTANT 33: the near miss reads the padded zn
#else
          const bool nm_e = rect_ok && fm >= 0.0f && double(d.sp.zn[e]) - double(d.sp.zp[e]) < double(fm);
#endif
          ob_any = ob_any || ob_e;
          ob_all = ob_all && ob_e;
          nm_all = nm_all && nm_e;
        }
      }
#if OCC_SPLIT_MUTANT == 11
      const bool ob_k = ob_any;  // MUTANT 11: OR over the eyes
#else
      const bool ob_k = ob_all && ob_any;
#endif
      if (ob_k) {
        // OBE: in every in-eye some EARLIER certified depth writer of the same scope, visible in that eye, overlaps the
        // rectangle nearer
        bool obe_k = true;
        for (int e = 0; e < 2 && obe_k; ++e) {
          if (out[e]) continue;
          bool found = false;
          for (const uint32_t j : cand_[e]) {
#if OCC_SPLIT_MUTANT == 19
            if (j == k) continue;  // MUTANT 19: a LATER candidate accepted
#else
            if (j >= k) break;
#endif
            const Draw& o = draws[j];
            if (o.sp.scope != d.sp.scope) continue;
#if OCC_SPLIT_MUTANT != 20
            if (!RectsOverlap(o.sp.rect[e], d.sp.rect[e])) continue;  // (MUTANT 20: no overlap needed)
#endif
#if OCC_SPLIT_MUTANT == 21
            found = true;  // MUTANT 21: the candidate need not be nearer
#else
            found = o.sp.zn[e] > d.sp.zn[e];
#endif
            if (found) break;
          }
          obe_k = found;
        }
        if (obe_k) {
          obe.Add(ni);
          if (elig) obel.Add(ni);
        } else {
          ob.Add(ni);
        }
        continue;
      }
      if (nm_all) obm.Add(ni);
#if OCC_SPLIT_MUTANT == 6
      if (ne_state) {  // MUTANT 6: no-effect checked after OB
        ne.Add(ni);
        continue;
      }
#endif
      if (st & kStAlpha) ad.Add(ni);
      else rd.Add(ni);
    }
  }
};

// The GTA4ND line (one per ~5-s window with split frames). Raw counts only (the parser pools them).
// v=3: bits / neg are the window's frames' own (mix=1: they changed inside the window), mr = kDepthRel, u= has 15
// reasons, nz (the depth classes' denominator) and obm (near misses) follow obel, fence_ms closes the line.
inline std::string FormatSplitLine(const SplitWindow& w, uint32_t tri_k, float margin, bool keep) {
  std::string s;
  char b[256];
  const auto di = [&](const char* name, const DI& x) {
    std::snprintf(b, sizeof(b), " %s=%llu,%llu", name, (unsigned long long)x.d, (unsigned long long)x.i);
    s += b;
  };
  std::snprintf(b, sizeof(b),
                "occ-split v=3 bits=%u neg=%u mix=%u K=%u m=%.3g mr=%.3g keep=%u f=%llu wf=%llu zok=%llu zref=%llu",
                w.bits, w.neg, w.mix ? 1u : 0u, tri_k, double(margin), kDepthRel, keep ? 1u : 0u,
                (unsigned long long)w.frames, (unsigned long long)w.wframes, (unsigned long long)w.zok,
                (unsigned long long)w.zref);
  s += b;
  di("n", w.n);
  di("hb", w.hb);
  s += " u=";
  for (uint32_t k = 1; k < kUnkCount; ++k) {
    std::snprintf(b, sizeof(b), "%s%llu,%llu", k > 1 ? "," : "", (unsigned long long)w.u[k].d,
                  (unsigned long long)w.u[k].i);
    s += b;
  }
  di("uh", w.uh);
  di("fc", w.fc);
  di("top", w.top);
  di("win", w.win);
  std::snprintf(b, sizeof(b), " ov=%llu", (unsigned long long)w.ov);
  s += b;
  di("e1", w.e1);
  di("ne", w.ne);
  di("obe", w.obe);
  di("ob", w.ob);
  di("ad", w.ad);
  di("rd", w.rd);
  di("el", w.el);
  di("obel", w.obel);
  di("nz", w.nz);
  di("obm", w.obm);
  s += " ref=";
  for (uint32_t k = 0; k < kRfCount; ++k) {
    std::snprintf(b, sizeof(b), "%s%llu", k ? "," : "", (unsigned long long)w.ref[k]);
    s += b;
  }
  std::snprintf(b, sizeof(b), " vio=%llu,%llu,%llu,%llu", (unsigned long long)w.vf, (unsigned long long)w.vz,
                (unsigned long long)w.vt, (unsigned long long)w.vzn);
  s += b;
  std::snprintf(b, sizeof(b), " tri=%llu,%llu,%llu,%llu,%llu,%llu", (unsigned long long)w.tri.d,
                (unsigned long long)w.tri.i, (unsigned long long)w.tri_hb.d, (unsigned long long)w.tri_hb.i,
                (unsigned long long)w.tri_ge.d, (unsigned long long)w.tri_ge.i);
  s += b;
  std::snprintf(b, sizeof(b), " mv=%llu zsz=%llu cpu_ms=%.3f zgpu_ms=%.3f fence_ms=%.3f", (unsigned long long)w.mv,
                (unsigned long long)w.zsz, w.frames ? double(w.cpu_ns) * 1e-6 / double(w.frames) : 0.0,
                w.zgpu_n ? double(w.zgpu_ns) * 1e-6 / double(w.zgpu_n) : 0.0,
                w.frames ? double(w.fence_ns) * 1e-6 / double(w.frames) : 0.0);
  s += b;
  return s;
}

// (gta4_quest_occ_split_zsrc): which grid is the census' reference and which (zsrc 2) the second one.
//   0: the X2 copy 822 (today); 1: the P8 source only; 2: the P8 source, and 822 into the second window.
inline void ZsrcPick(uint32_t zsrc, const DepthGrid* src, const DepthGrid* c822, const DepthGrid** primary,
                     const DepthGrid** second) {
  *second = nullptr;
  if (!zsrc) {
    *primary = c822;
    return;
  }
#if OCC_ZSRC_MUTANT == 4
  *primary = c822;  // MUTANT 4: the reference stays the coarse copy
  (void)src;
#else
  *primary = src;
#endif
  if (zsrc == kZsrcBoth) *second = c822;
}

// Appended to the 'occ-split v=3' line ONLY when a frame of the window had zsrc != 0 (old lines unchanged):
//   zsrc=<mode>,<frames with a mode>,<of them with the reference grid read>,<mix>
//   zz=<vz>,<vzn> x 4 zones (1x1, 2x2, 4x4, no map) by the reference (the line's vio= vz is the reference's)
//   z822=<zok>,<zref>,<vz>,<vzn>,<ob d>,<ob i>,<obe d>,<obe i> and zz822=<vz>,<vzn> x 4 by the copy (zsrc 2; else
//   z822=- zz822=-)
inline std::string FormatZsrcTail(const SplitWindow& w, const SplitWindow* w822) {
  std::string s;
  char b[256];
  const auto zones = [&](const char* name, const SplitWindow& x) {
    std::snprintf(b, sizeof(b), " %s=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu", name, (unsigned long long)x.zvz[0],
                  (unsigned long long)x.zvzn[0], (unsigned long long)x.zvz[1], (unsigned long long)x.zvzn[1],
                  (unsigned long long)x.zvz[2], (unsigned long long)x.zvzn[2], (unsigned long long)x.zvz[3],
                  (unsigned long long)x.zvzn[3]);
    s += b;
  };
  std::snprintf(b, sizeof(b), " zsrc=%u,%llu,%llu,%u", w.zsrc, (unsigned long long)w.zs_frames,
                (unsigned long long)w.zs_eng, w.zmix ? 1u : 0u);
  s += b;
  zones("zz", w);
  if (!w822) {
    s += " z822=- zz822=-";
    return s;
  }
#if OCC_ZSRC_MUTANT == 5
  const uint64_t vz822 = w.vz;  // MUTANT 5: vz by the source printed as vz by the copy
#else
  const uint64_t vz822 = w822->vz;
#endif
  std::snprintf(b, sizeof(b), " z822=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu", (unsigned long long)w822->zok,
                (unsigned long long)w822->zref, (unsigned long long)vz822, (unsigned long long)w822->vzn,
                (unsigned long long)w822->ob.d, (unsigned long long)w822->ob.i, (unsigned long long)w822->obe.d,
                (unsigned long long)w822->obe.i);
  s += b;
  zones("zz822", *w822);
  return s;
}

// The state bits of one draw from its fixed-function fields (xenos encodings: CompareFunction 4 GREATER, 6 GEQUAL,
// 7 ALWAYS; StencilOp 0 KEEP; polygon mode 0 = the renderer's kFill, checked by the caller). Template: the renderer's
// NativeFixedFunctionState and the tests' stand-in have the same field names.
template <typename F>
inline uint16_t StateBits(const F& f, bool fill) {
  uint16_t s = kStValid;
  if (f.depth_clamp_enable) s |= kStClamp;
  if (f.user_clip_plane_enable_mask) s |= kStClipPl;
  if (f.depth_bias_enable || f.depth_bias_bits || f.slope_scaled_depth_bias_bits) s |= kStBias;
  if (!fill) s |= kStPoly;
  if ((f.sample_mask & 0xFFFFu) != 0xFFFFu) s |= kStSmask;
  if (!f.depth_enable || (f.depth_function != 4u && f.depth_function != 6u)) s |= kStDfunc;
  if (!f.depth_enable || !f.depth_write_enable) s |= kStNoWrite;
  const bool two = f.two_sided_stencil != 0;
  if (f.stencil_enable &&
      (f.stencil_fail || f.stencil_depth_fail || (two && (f.ccw_stencil_fail || f.ccw_stencil_depth_fail))))
    s |= kStSside;
#if OCC_SPLIT_MUTANT == 27
  if (f.stencil_enable && f.stencil_function != 7u) s |= kStStest;  // MUTANT 27: the back-face function ignored
#else
  if (f.stencil_enable && (f.stencil_function != 7u || (two && f.ccw_stencil_function != 7u))) s |= kStStest;
#endif
  if (f.alpha_test_enable || f.alpha_to_mask_enable) s |= kStAlpha;
  const bool stencil_keep = !f.stencil_enable || (!f.stencil_fail && !f.stencil_depth_fail && !f.stencil_pass &&
                                                  (!two || (!f.ccw_stencil_fail && !f.ccw_stencil_depth_fail &&
                                                            !f.ccw_stencil_pass)));
  if (f.color_write_mask == 0 && (s & kStNoWrite) && stencil_keep) s |= kStNe;
  return s;
}

}  // namespace quest_occ
