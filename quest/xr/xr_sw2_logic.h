// The AppSW shake hunt. Hot (1 Hz) A/B switches of every input of XrCompositionLayerSpaceWarpInfoFB that may differ
// from RDR1 (native/src/runtime/SpaceWarp.h, SpaceWarpMath.h, XrHarness.cpp) and the numbers of one 5 s line ("appsw
// sw2"). Pure logic over xr_appsw_logic.h; host test quest/xr/tests/xr_sw2_tests.cpp (bash
// quest/xr/tests/run_xr_sw2_tests.sh). Included by quest_xr.cpp after xr_appsw_logic.h.
//
// Props (all hot, read once a second; empty = the launch value = today; a value outside the list is refused, logged,
// and the prop counts as empty):
//   debug.gta4.xr_sw2_mvy     -1 / 1    MV y: -1 GL NDC up + (default, RDR1 default), 1 Vulkan NDC down + (RDR1 FLIP Y)
//   debug.gta4.xr_sw2_mvsign   1 / -1   MV x, y sign: 1 current - previous (RDR1), -1 previous - current (RDR1 INVERT;
//                                       z keeps its sign: the shader has no z sign, the depth mode owns it)
//   debug.gta4.xr_sw2_mvscale  0 / 1    1 MV in the eye window's NDC (the layer's imageRect / fov, default), 0 the
//                                       whole swapchain's NDC
//   debug.gta4.xr_sw2_mvcam    0 / 1 / 2  0 camera motion in the MV = head + locomotion (RDR1: "ZERO MV gave a double
//                                       image, so the runtime needs head motion inside the MVs"); 1 locomotion only (the
//                                       previous camera rebuilt with THIS pair's head pose in the previous app space:
//                                       the head part removed); 2 zero MV (RDR1 ON ZERO MV). 1 / 2 also drop the actor
//                                       blocks (camera-only A/B)
//   debug.gta4.xr_sw2_delta    0 / 1 / 2  appSpaceDeltaPose: 0 identity, 1 inv(prev) * cur (default, RDR1), 2 inv(cur) * prev
//   debug.gta4.xr_sw2_depth    0 / 2    0 forward (1 - d, nearZ = near, farZ = far; default, RDR1), 2 reversed (d as is,
//                                       nearZ = far, farZ = near)
//   debug.gta4.xr_sw2_far      0 / 1    1 = RDR1 ON FAR DEPTH: nearZ 1e6, farZ +inf (positional timewarp becomes
//                                       rotation-only: isolates depth / nearZ / farZ)
//   debug.gta4.xr_sw2_hist     0 / 1    MV history: 0 the previous RENDERED pair (default; RDR1 produce() works per
//                                       rendered pair), 1 the last SHOWN pair (the runtime's own previous frame when a
//                                       rendered pair was dropped by the take rule)
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "xr_appsw_logic.h"

namespace quest_sw2 {

constexpr int kUnset = -99;
constexpr int kPropCount = 8;
inline const char* PropName(int i) {
  static const char* const k[kPropCount] = {"debug.gta4.xr_sw2_mvy",   "debug.gta4.xr_sw2_mvsign",
                                            "debug.gta4.xr_sw2_mvscale", "debug.gta4.xr_sw2_mvcam",
                                            "debug.gta4.xr_sw2_delta", "debug.gta4.xr_sw2_depth",
                                            "debug.gta4.xr_sw2_far",   "debug.gta4.xr_sw2_hist"};
  return i >= 0 && i < kPropCount ? k[i] : "";
}

// mvcam
constexpr int kCamFull = 0, kCamNoHead = 1, kCamZero = 2;

struct Ab {
  int mvy = kUnset, mvsign = 1, mvscale = kUnset, mvcam = kCamFull, delta = kUnset, depth = kUnset, far = 0,
      hist = kUnset;
  uint32_t refused = 0;  // bit i = PropName(i) had a value outside its list
  uint32_t set = 0;      // bit i = PropName(i) had an accepted value
  bool operator==(const Ab& o) const {
    return mvy == o.mvy && mvsign == o.mvsign && mvscale == o.mvscale && mvcam == o.mvcam && delta == o.delta &&
           depth == o.depth && far == o.far && hist == o.hist && refused == o.refused && set == o.set;
  }
  bool operator!=(const Ab& o) const { return !(*this == o); }
};

// texts[i] = the value of PropName(i) (nullptr / "" = unset).
inline Ab ParseAb(const char* const texts[kPropCount]) {
  Ab ab;
  const auto pick = [&](int bit, int fallback, std::initializer_list<int> allowed) {
    const char* t = texts ? texts[bit] : nullptr;
    if (!t || !t[0]) return fallback;
    char* end = nullptr;
    const long v = std::strtol(t, &end, 10);
    if ((t[0] == '-' || (t[0] >= '0' && t[0] <= '9')) && end != t && *end == '\0')  // (no blanks, no '+')
      for (int a : allowed)
        if (v == a) {
          ab.set |= 1u << bit;
          return a;
        }
    ab.refused |= 1u << bit;
    return fallback;
  };
  ab.mvy = pick(0, kUnset, {-1, 1});
  ab.mvsign = pick(1, 1, {1, -1});
  ab.mvscale = pick(2, kUnset, {0, 1});
  ab.mvcam = pick(3, kCamFull, {0, 1, 2});
  ab.delta = pick(4, kUnset, {0, 1, 2});
  ab.depth = pick(5, kUnset, {0, 2});
  ab.far = pick(6, 0, {0, 1});
  ab.hist = pick(7, kUnset, {0, 1});
  return ab;
}

// The P2 config of this pair: the launch config with the set overrides.
inline AppswP2Config Effective(const AppswP2Config& launch, const Ab& ab) {
  AppswP2Config c = launch;
  if (ab.mvy != kUnset) c.mvy = ab.mvy;
  if (ab.mvscale != kUnset) c.mvscale = ab.mvscale;
  if (ab.delta != kUnset) c.delta = ab.delta;
  if (ab.depth != kUnset) c.depth = ab.depth;
  if (ab.hist != kUnset) c.hist = ab.hist;
  return c;
}

// "mvy -1 sign 1 scale 1 cam 0 delta 1 depth 0 far 0 hist 0" (effective values) + " (set: mvcam delta)" when any.
inline int FormatAb(char* out, size_t size, const AppswP2Config& eff, const Ab& ab) {
  int n = std::snprintf(out, size, "mvy %d sign %d scale %d cam %d delta %d depth %d far %d hist %d", eff.mvy,
                        ab.mvsign, eff.mvscale, ab.mvcam, eff.delta, eff.depth, ab.far, eff.hist);
  if (n < 0 || size_t(n) >= size) return n;
  if (ab.set | ab.refused) {
    n += std::snprintf(out + n, size - size_t(n), " (props");
    for (int i = 0; i < kPropCount && size_t(n) < size; ++i) {
      if (!((ab.set | ab.refused) >> i & 1u)) continue;
      const char* name = PropName(i) + std::strlen("debug.gta4.xr_sw2_");
      n += std::snprintf(out + n, size - size_t(n), " %s%s", name, (ab.refused >> i & 1u) ? ":refused" : "");
    }
    if (size_t(n) < size) n += std::snprintf(out + n, size - size_t(n), ")");
  }
  return n;
}

// mvcam 1: the previous pair's camera rebuilt with THIS pair's head pose in the previous pair's app space:
// camera' = W_{N-1} * Elocal(head_N) (W = AppswWorldFromLocal). R built from it carries the app-space (locomotion /
// stick turn / car) motion only; a head-only motion gives R = identity. false (prev unchanged): a pose missing.
inline bool HeadFreePrev(const AppswRec& prev, const AppswRec& cur, AppswRec* out) {
  if (!out || !prev.pose.valid || !cur.pose.valid) return false;
  const AppswM4 cam = AppswMul(AppswWorldFromLocal(prev), AppswElocal(cur.pose));
  for (double v : cam)
    if (!std::isfinite(v)) return false;
  *out = prev;
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 3; ++r) out->vi[c * 4 + r] = float(cam[c * 4 + r]);
  return true;
}

// The XrCompositionLayerSpaceWarpInfoFB depth planes of a pair.
struct DepthPlanes {
  float nearZ = 0.1f, farZ = 1000.0f;
};
inline DepthPlanes Planes(const AppswDepthDesc& desc, bool far) {
  DepthPlanes p{desc.nearZ, desc.farZ};
  if (far) {
    p.nearZ = 1.0e6f;
    p.farZ = std::numeric_limits<float>::infinity();
  }
  return p;
}

// Stored reverse-Z depth of a point z_m metres in front of the eye (n / f of the guest P): n (f - z) / (z (f - n)).
inline double ReverseZAt(double z_m, double n, double f) {
  if (!(z_m > 0.0) || !(n > 0.0) || !(f > n)) return 0.0;
  return std::clamp(n * (f - z_m) / (z_m * (f - n)), 0.0, 1.0);
}
// The MV the shader writes at the eye window's centre (u = v = 0.5 of the slot depth) for stored depth d, in colour
// pixels of the eye window (MV is window NDC: x * w / 2, y * h / 2).
inline double CentreMvPx(const AppswM4& R, const AppswM4& Rsky, double d, const AppswMvParams& p, double w_px,
                         double h_px) {
  const std::array<double, 3> mv = AppswMvRef(R, Rsky, 0.5, 0.5, d, p);
  return std::hypot(mv[0] * w_px * 0.5, mv[1] * h_px * 0.5);
}
// appSpaceDeltaPose magnitudes.
inline double DeltaMetres(const AppswDelta& d) { return std::sqrt(d.t[0] * d.t[0] + d.t[1] * d.t[1] + d.t[2] * d.t[2]); }
inline double DeltaDegrees(const AppswDelta& d) {
  const double w = std::min(1.0, std::fabs(d.q[3]));
  return 2.0 * std::acos(w) * 57.29577951308232;
}
// The angle between two orientations (x, y, z, w; any norm), degrees.
inline double QuatAngleDeg(const double a[4], const double b[4]) {
  const double na = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2] + a[3] * a[3]);
  const double nb = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2] + b[3] * b[3]);
  if (!(na > 0.0) || !(nb > 0.0)) return 0.0;
  const double dot = std::fabs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]) / (na * nb);
  return 2.0 * std::acos(std::min(1.0, dot)) * 57.29577951308232;
}

// The 5 s numbers ("appsw sw2" line).
struct Diag {
  // per new pair with a written MV (eye 0): the centre MV at the sky (rotation only) and at 5 m, px of the eye window
  M29Window mv_sky_px, mv_5m_px;
  // per pair with a delta (dec.delta): |t| m and angle deg of appSpaceDeltaPose
  M29Window dp_m, da_deg;
  // per shown XR frame: PDT - the shown pose's display time (ms), new pairs and repeats apart
  M29Window age_new_ms, age_rep_ms;
  // per new pair shown: the shown (layer) pose against the pose of the pair's MV / delta record (deg / cm)
  M29Window posemis_deg, posemis_cm;
  uint32_t pairs = 0;          // new pairs through the MV pass decision
  uint32_t span_unshown = 0;   // ... whose MV history pair was never shown (dropped by the take rule)
  uint32_t headfree_fail = 0;  // mvcam 1: HeadFreePrev refused (pose missing): the full camera went
  uint32_t repeats = 0, news = 0;  // shown XR frames
  float near_m = 0.0f, far_m = 0.0f, nearZ = 0.0f, farZ = 0.0f;  // the last pair's
  void Reset() {
    mv_sky_px.Reset();
    mv_5m_px.Reset();
    dp_m.Reset();
    da_deg.Reset();
    age_new_ms.Reset();
    age_rep_ms.Reset();
    posemis_deg.Reset();
    posemis_cm.Reset();
    pairs = span_unshown = headfree_fail = repeats = news = 0;
  }
};

// The MV history pair was never shown: hist 0 picks the previous RENDERED pair; when the take rule dropped it, the
// runtime's previous frame (the last shown) is older than the MV's N-1. last_shown 0 = nothing shown yet (not counted).
inline bool SpanUnshown(bool have_prev, uint64_t prev_id, uint64_t last_shown) {
  return have_prev && last_shown != 0 && prev_id != last_shown;
}

inline int FormatPct2(char* out, size_t size, const char* name, M29Window& w) {
  if (w.n == 0) return std::snprintf(out, size, "%s n=0", name);
  return std::snprintf(out, size, "%s n=%u p50 %.2f p90 %.2f max %.2f", name, w.n, M29Percentile(w, 50),
                       M29Percentile(w, 90), w.max);
}

// The line (without the tag): "<ab> | mv px sky .. ; 5m .. | delta dp .. ; da .. | depth near .. far .. nearZ .. farZ ..
// | pose age new .. ; repeat .. | shown vs record deg .. ; cm .. | pairs N span_unshown K headfree_fail H | shown new
// .. repeat .." Mutates the windows (percentiles sort them); the caller Resets after.
inline int FormatLine(char* out, size_t size, Diag& d, const AppswP2Config& eff, const Ab& ab) {
  char abt[256], a[160], b[160], c[160], e[160], f[160], g[160], h[160], i[160];
  FormatAb(abt, sizeof(abt), eff, ab);
  FormatPct2(a, sizeof(a), "sky", d.mv_sky_px);
  FormatPct2(b, sizeof(b), "5m", d.mv_5m_px);
  FormatPct2(c, sizeof(c), "dp_m", d.dp_m);
  FormatPct2(e, sizeof(e), "da_deg", d.da_deg);
  FormatPct2(f, sizeof(f), "new", d.age_new_ms);
  FormatPct2(g, sizeof(g), "repeat", d.age_rep_ms);
  FormatPct2(h, sizeof(h), "deg", d.posemis_deg);
  FormatPct2(i, sizeof(i), "cm", d.posemis_cm);
  return std::snprintf(out, size,
                       "%s | mv px (eye window, centre) %s; %s | delta %s; %s | depth near %.3f far %.1f m -> nearZ %.4g "
                       "farZ %.4g | pose age ms %s; %s | shown vs record %s; %s | pairs %u span_unshown %u headfree_fail "
                       "%u | shown new %u repeat %u",
                       abt, a, b, c, e, double(d.near_m), double(d.far_m), double(d.nearZ), double(d.farZ), f, g, h, i,
                       d.pairs, d.span_unshown, d.headfree_fail, d.news, d.repeats);
}

}  // namespace quest_sw2
