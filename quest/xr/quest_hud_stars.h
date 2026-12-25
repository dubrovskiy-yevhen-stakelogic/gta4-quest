// HUD-STARS 1220 (the wanted stars on the HUD and on the hand like the map, as in Vice City VR).
//
// Vice City VR draws its stars as part of the wrist panel (src/render/Hud.cpp
// DrawStatusContents: money, health, armour, wanted ">" glyphs; RenderVrWristHudContents mask bit 2), a crop of the HUD
// atlas shown as a quad on the wrist (src/vr/OpenXRWristHud.h BuildWristHudLayer), only when the game itself draws them.
// GTA IV's minimap already carries VC's STATUS content (the health / armour ring of HUD_RADAR), so the stars join the
// MINIMAP composition: HUD ELEMENTS HELP ONLY no longer hides HUD_WANTED_BACK / HUD_WANTED_FRONT; while the radar is laid
// out into the C7 capture box (quest_hud.h CaptureBox) the two components are laid out INTO THE RADAR RECTANGLE (a row
// across the lower part of the map disc, inside the ring), so the existing radar copy / cover / quad carries them
// wherever the MINIMAP row puts the map: HUD (HEAD) panel, WRIST + WHEEL, WRIST. No new image, copy, pass or layer: the
// cost is a transform per component draw and a few relaxed atomics per emitted vertex of the two components.
//  * The game decides when: the components draw themselves only with a wanted level (and flash as they do on a TV);
//    nothing of this runs for a component draw that emits nothing.
//  * Only while the radar box is live (the game moved and drew its radar within kFreshMs): otherwise (radar off, a
//    cutscene, the theater, CLASSIC, HUD ELEMENTS ALL) the stars are drawn where the game authors them (in view), so a
//    star is never laid into a box that nothing covers.
//  * Fit: the stars' authored extent (HUD space, learned from their own emitted vertices: StarsBounds, two 128 ms
//    buckets) is scaled uniformly (square pixels, the radar's own x / y ratio) to h_pm of the radar rectangle's height,
//    at most w_pm of that height wide (the map disc's diameter), centred at x = the rectangle's centre and y = y_pm of its height from its top. Before an
//    extent is learned (the first draw after a gap) a wide guess around the component point is fitted the same way:
//    the stars land inside the rectangle, never outside the box. BACK and FRONT of one frame share one transform
//    (StarsLatch: the same extent within kSameFrameMs) so the front stars sit exactly on the back ones.
// Props (XR thread HudTick, once a second): debug.gta4.vr_hud_stars "on,y_pm,h_pm,w_pm" (1,740,110,500; on 0 = the
// stars stay in view as with HUD ELEMENTS ALL).
// This header: std only (host test quest/xr/tests/quest_hud_stars_tests.cpp); the game side is gta4_aspect_hooks.cpp
// (HudContext / the vertex emitter sub_828C2290), the XR side reads the props and prints "stars ..." in "XR hud help".
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace quest_hud_stars {

// The marker of the stars' UI context (gta4_aspect_hooks.h UiContext::vr_part): outside quest_hud's HudPart range, so the
// help / subtitle part machinery never sees it.
constexpr int kStarsPart = 7;

inline bool IsStarsName(const char* name) {
  return name && (std::strcmp(name, "HUD_WANTED_BACK") == 0 || std::strcmp(name, "HUD_WANTED_FRONT") == 0);
}

struct Rect {
  double l = 0, t = 0, r = 0, b = 0;
  bool Valid() const {
    return std::isfinite(l) && std::isfinite(t) && std::isfinite(r) && std::isfinite(b) && r > l && b > t;
  }
  double W() const { return r - l; }
  double H() const { return b - t; }
};
// Normalized affine map, as gta4_aspect_policy.h Transform: frame = authored * s + o.
struct Xform {
  double sx = 1, sy = 1, ox = 0, oy = 0;
  bool Valid() const {
    return std::isfinite(sx) && std::isfinite(sy) && std::isfinite(ox) && std::isfinite(oy) && sx > 0 && sy > 0;
  }
  double MapX(double x) const { return x * sx + ox; }
  double MapY(double y) const { return y * sy + oy; }
  double UnmapX(double x) const { return (x - ox) / sx; }
  double UnmapY(double y) const { return (y - oy) / sy; }
};

// The authored HUD space is 16:9 referenced (gta4_aspect_policy.h kReferenceAspect).
constexpr double kRefAspect = 16.0 / 9.0;
struct Params {
  bool on = true;
  // per mille of the radar rectangle's height: the row centre from its top, the row height, the row's max width
  int y_pm = 740, h_pm = 110, w_pm = 500;
};
// "on,y_pm,h_pm,w_pm" as HudParseInts gave them (n values); missing = default, clamped.
inline Params ParamsFrom(const int* v, int n) {
  Params p;
  if (n >= 1) p.on = v[0] != 0;
  if (n >= 2) p.y_pm = std::clamp(v[1], 100, 900);
  if (n >= 3) p.h_pm = std::clamp(v[2], 30, 300);
  if (n >= 4) p.w_pm = std::clamp(v[3], 100, 900);
  return p;
}

// The wide guess (authored HUD space) around the component point before the extent is known: 6 stars of any GTA IV
// layout lie within it whichever way they run from the point.
constexpr double kGuessHalfW = 0.25, kGuessHalfH = 0.08;
inline Rect GuessExtent(double px, double py) {
  if (!std::isfinite(px) || !std::isfinite(py)) return {};
  return {px - kGuessHalfW, py - kGuessHalfH, px + kGuessHalfW, py + kGuessHalfH};
}
// A learned extent is used only when it is sane: a real size and inside the guess (grown by 50 %); else the guess.
inline Rect UseExtent(const Rect& learned, const Rect& guess) {
  if (!learned.Valid()) return guess;
  if (learned.W() < 0.002 || learned.H() < 0.002 || learned.W() > 0.75 || learned.H() > 0.24) return guess;
  if (guess.Valid()) {
    const double gx = 0.25 * guess.W(), gy = 0.25 * guess.H();
    if (learned.l < guess.l - gx || learned.r > guess.r + gx || learned.t < guess.t - gy || learned.b > guess.b + gy)
      return guess;
  }
  return learned;
}

// The transform that lays `extent` (authored) into the radar rectangle: `radar` = the radar's own transform (authored HUD
// space -> normalized frame, gta4_aspect_policy.h VrRadarLayout), `radar_authored` = the authored HUD_RADAR rectangle.
// Uniform: the result keeps the radar's sx / sy (square pixels). False = no fit (invalid inputs).
inline bool StarsFit(const Rect& extent, const Xform& radar, const Rect& radar_authored, const Params& p, Xform* out) {
  if (!out || !extent.Valid() || !radar.Valid() || !radar_authored.Valid()) return false;
  const double rl = radar.MapX(radar_authored.l), rr = radar.MapX(radar_authored.r);
  const double rt = radar.MapY(radar_authored.t), rb = radar.MapY(radar_authored.b);
  const double rw = rr - rl, rh = rb - rt;
  if (!(rw > 0.0 && rh > 0.0)) return false;
  const double y_pm = std::clamp(p.y_pm, 100, 900), h_pm = std::clamp(p.h_pm, 30, 300), w_pm = std::clamp(p.w_pm, 100, 900);
  // f scales the radar's own transform: height first, then the width limit (w_pm of the rectangle's HEIGHT = the map
  // disc's diameter, in square pixels: authored x units are kRefAspect authored y units wide)
  double f = h_pm / 1000.0 * rh / (extent.H() * radar.sy);
  const double wmax = w_pm / 1000.0 * radar_authored.H() / kRefAspect;  // authored x units
  if (extent.W() * f > wmax) f = wmax / extent.W();
  if (!(f > 0.0) || !std::isfinite(f)) return false;
  Xform t;
  t.sx = radar.sx * f;
  t.sy = radar.sy * f;
  const double cx = 0.5 * (rl + rr), cy = rt + y_pm / 1000.0 * rh;
  t.ox = cx - 0.5 * (extent.l + extent.r) * t.sx;
  t.oy = cy - 0.5 * (extent.t + extent.b) * t.sy;
  if (!t.Valid()) return false;
  *out = t;
  return true;
}

// The gate of the layout (game side, per stars component draw): HUD MODE RDR1 + HELP ONLY + the row on, the radar laid
// into the box (VrRadarSync) and the radar moved / drawn within kFreshMs (the XR copy covers the box up to 200 ms after
// the last move: a margin for the frame or two between this draw and that copy), no theater (the inset suspended).
constexpr int64_t kFreshMs = 120;
inline bool StarsGate(bool on_mode, bool help_only, bool row_on, bool radar_in_box, bool inset_off, int64_t now,
                      int64_t radar_moved_ms, int64_t radar_drawn_ms) {
  if (!on_mode || !help_only || !row_on || !radar_in_box || inset_off) return false;
  if (radar_moved_ms <= 0 || radar_drawn_ms <= 0) return false;
  const int64_t a = now - radar_moved_ms, b = now - radar_drawn_ms;
  return a >= 0 && a <= kFreshMs && b >= 0 && b <= kFreshMs;
}

// ---- the learned extent (authored HUD space, 1e-4 units), two 128 ms buckets as quest_hud.h PartBounds ----
struct Bucket {
  std::atomic<int64_t> epoch{-1};
  std::atomic<int> x0{1 << 30}, y0{1 << 30}, x1{-(1 << 30)}, y1{-(1 << 30)};
};
struct StarsBounds {
  Bucket k[2];
  void Reset() {
    for (Bucket& b : k) {
      b.epoch.store(-1, std::memory_order_relaxed);
      b.x0.store(1 << 30, std::memory_order_relaxed);
      b.y0.store(1 << 30, std::memory_order_relaxed);
      b.x1.store(-(1 << 30), std::memory_order_relaxed);
      b.y1.store(-(1 << 30), std::memory_order_relaxed);
    }
  }
};
inline void AtomicMin(std::atomic<int>& a, int v) {
  int c = a.load(std::memory_order_relaxed);
  while (v < c && !a.compare_exchange_weak(c, v, std::memory_order_relaxed)) {
  }
}
inline void AtomicMax(std::atomic<int>& a, int v) {
  int c = a.load(std::memory_order_relaxed);
  while (v > c && !a.compare_exchange_weak(c, v, std::memory_order_relaxed)) {
  }
}
// One emitted vertex of a stars context, already mapped (x, y as the emitter got them: normalized frame, or render pixels
// when x or y > 2), with the context's transform `t`: its authored position goes into the bucket of `now`.
inline bool NoteStarsVertex(StarsBounds& s, double x, double y, double render_w, double render_h, const Xform& t,
                            int64_t now) {
  if (!std::isfinite(x) || !std::isfinite(y) || !t.Valid()) return false;
  if ((x > 2.0 || y > 2.0) && render_w > 0.0 && render_h > 0.0) {  // a pixel-space emitter (Transform::Pixels)
    x /= render_w;
    y /= render_h;
  }
  const double ax = t.UnmapX(x), ay = t.UnmapY(y);
  if (!std::isfinite(ax) || !std::isfinite(ay) || std::fabs(ax) > 100.0 || std::fabs(ay) > 100.0) return false;
  const int64_t e = now >> 7;
  Bucket& k = s.k[e & 1];
  if (k.epoch.load(std::memory_order_relaxed) != e) {
    k.x0.store(1 << 30, std::memory_order_relaxed);
    k.y0.store(1 << 30, std::memory_order_relaxed);
    k.x1.store(-(1 << 30), std::memory_order_relaxed);
    k.y1.store(-(1 << 30), std::memory_order_relaxed);
    k.epoch.store(e, std::memory_order_relaxed);
  }
  const int ix = int(std::lround(ax * 10000.0)), iy = int(std::lround(ay * 10000.0));
  AtomicMin(k.x0, ix);
  AtomicMin(k.y0, iy);
  AtomicMax(k.x1, ix);
  AtomicMax(k.y1, iy);
  return true;
}
// The union of the live buckets (the current and the previous epoch); invalid = nothing emitted recently.
inline Rect ReadStarsBounds(const StarsBounds& s, int64_t now) {
  const int64_t e = now >> 7;
  int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
  for (const Bucket& k : s.k) {
    const int64_t ke = k.epoch.load(std::memory_order_relaxed);
    if (ke != e && ke != e - 1) continue;
    x0 = std::min(x0, k.x0.load(std::memory_order_relaxed));
    y0 = std::min(y0, k.y0.load(std::memory_order_relaxed));
    x1 = std::max(x1, k.x1.load(std::memory_order_relaxed));
    y1 = std::max(y1, k.y1.load(std::memory_order_relaxed));
  }
  if (x1 < x0 || y1 < y0) return {};
  return {x0 * 1e-4, y0 * 1e-4, x1 * 1e-4, y1 * 1e-4};
}

// The extent the fit uses (game thread only: the HUD components are drawn on one thread). One extent per frame: BACK and
// FRONT, drawn microseconds apart, share it (a draw within kSameFrameMs of the last keeps it), and an extent that moved
// by less than kKeepEps on every edge is kept (no sub-pixel jitter of the row from frame to frame).
constexpr int64_t kSameFrameMs = 6;
constexpr double kKeepEps = 0.002;
struct StarsLatch {
  Rect used;
  int64_t ms = 0;
  uint32_t changes = 0;
  Rect Step(const Rect& want, int64_t now) {
    if (used.Valid() && ms > 0 && now >= ms && now - ms <= kSameFrameMs) {
      ms = now;
      return used;
    }
    ms = now;
    if (!want.Valid()) return used = want;
    const bool keep = used.Valid() && std::fabs(want.l - used.l) < kKeepEps && std::fabs(want.r - used.r) < kKeepEps &&
                      std::fabs(want.t - used.t) < kKeepEps && std::fabs(want.b - used.b) < kKeepEps;
    if (!keep) {
      used = want;
      ++changes;
    }
    return used;
  }
};

// ---- shared state ----
// XR thread (HudTick, once a second) -> game side
inline std::atomic<int> g_on{1};
inline std::atomic<int> g_y_pm{740}, g_h_pm{110}, g_w_pm{500};
inline Params ReadParams() {
  Params p;
  p.on = g_on.load(std::memory_order_relaxed) != 0;
  p.y_pm = g_y_pm.load(std::memory_order_relaxed);
  p.h_pm = g_h_pm.load(std::memory_order_relaxed);
  p.w_pm = g_w_pm.load(std::memory_order_relaxed);
  return p;
}
inline void StoreParams(const Params& p) {
  g_on.store(p.on ? 1 : 0, std::memory_order_relaxed);
  g_y_pm.store(p.y_pm, std::memory_order_relaxed);
  g_h_pm.store(p.h_pm, std::memory_order_relaxed);
  g_w_pm.store(p.w_pm, std::memory_order_relaxed);
}
// game side -> XR thread's 5 s line
inline StarsBounds g_bounds;
inline std::atomic<uint64_t> g_draws{0};     // stars component draws seen (any mode)
inline std::atomic<uint64_t> g_placed{0};    // laid into the radar rectangle
inline std::atomic<uint64_t> g_guessed{0};   // of those: with the guess (no extent learned yet)
inline std::atomic<uint64_t> g_in_view{0};   // left where the game authors them (gate closed / no fit)
inline std::atomic<uint64_t> g_emits{0};     // emitted vertices of a laid-out stars context
inline std::atomic<int64_t> g_emit_ms{0};    // steady ms of the last one
inline std::atomic<uint32_t> g_latch_changes{0};

}  // namespace quest_hud_stars
