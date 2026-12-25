// APPSW_WIN (GPU ideas = SCH2 p.1 + SCH3): the pure part of the AppSW runtime window. The runtime reads the
// space-warp MV / depth images only inside depthSubImage.imageRect = motionVectorSubImage.imageRect = M29MvRect(0,
// colour rect); with debug.gta4.xr_appsw_win (launch, P2 only) the recorder's far-of-2x2 depth dispatch
// (quest/xr/xr_appsw_rec.inc, shader xr_appsw_depth_win.comp) and the XR thread's MV pass
// (quest/xr/xr_appsw_presenter.inc AppswP2Draws, renderArea) write only that rect + kAppswWinGuard texel (sticky by
// kAppswWinSlack, as XRW's XrwSticky; verify / the runtime premise probe: exactly rect + guard, no slack).
// The HOLD rule: every XR frame that chains a space-warp info (attached, or a KEEP FRAME_SKIP hold) must read inside
// the area the last released MV image was written with (A) and inside the recorder window of the slot depth that pass
// read (B): Pad(R, guard) <= A and <= B (AppswWinGuard). A frame that does not (the window GREW between the write and
// the show) counts as a miss and makes every write whole for kAppswWinWholeNs.
// Only std (+ xr_win_logic.h rects, xr_m29_logic.h M29Rect); host test quest/xr/tests/xr_appsw_win_tests.cpp
// (bash quest/xr/tests/run_xr_appsw_win_tests.sh; mutants run_xr_appsw_win_mutants.sh).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "xr_m29_logic.h"  // M29Rect, M29MvRect
#include "xr_win_logic.h"  // XrwRect, XrwPad, XrwContains, XrwSticky, XrwFull

enum : int {
  kAppswWinOff = 0,     // unset / 0: today's whole writes (the players' path, byte for byte)
  kAppswWinLever = 1,   // the lever
  kAppswWinVerify = 2,  // lever + sentinels outside the window (+ D2 view b = the windowed shader over d810)
  kAppswWinNeg = 3,     // negative control: the write rect = the runtime rect shrunk by 1 texel (the ring must DIFF)
  kAppswWinNegRec = 4,  // negative control of the B wiring: only the RECORDER window shrunk (MV pass as verify):
                        // the guard must miss with A covering, the slot depth's ring must DIFF end to end
  kAppswWinModes = 5,
};
constexpr int kAppswWinGuard = 1;  // texels around the runtime rect (the runtime's filter footprint)
constexpr int kAppswWinSlack = 2;  // sticky rects: re-snap only when the need moves past this many texels
constexpr int64_t kAppswWinWholeNs = 1000000000;  // after a miss: whole writes for 1 s (recorder + MV pass)
constexpr float kAppswWinDepthSentinel = -1.0f;      // verify / neg: the R32F target outside the window
constexpr float kAppswWinMvSentinel = -4096.0f;      // verify / neg: the MV image outside the window (x, y, z; w -1)

// debug.gta4.xr_appsw_win: "0".."4"; unset / empty = 0; anything else = 0 with *refused.
inline int AppswWinParse(const char* text, bool* refused) {
  if (refused) *refused = false;
  if (!text || !text[0]) return kAppswWinOff;
  if (text[0] < '0' || text[0] > '9') {  // (strtol would take " 1" / "+1")
    if (refused) *refused = true;
    return kAppswWinOff;
  }
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  if (end == text || *end != 0 || v < 0 || v >= kAppswWinModes) {
    if (refused) *refused = true;
    return kAppswWinOff;
  }
  return int(v);
}
inline const char* AppswWinName(int mode) {
  return mode == kAppswWinLever    ? "lever"
         : mode == kAppswWinVerify ? "verify"
         : mode == kAppswWinNeg    ? "neg"
         : mode == kAppswWinNegRec ? "negrec"
                                   : "off";
}
// verify / neg / negrec: the sentinel fills (recorder target -1, MV image -4096 / depth 0) outside the windows.
inline bool AppswWinSentinels(int mode) {
  return mode == kAppswWinVerify || mode == kAppswWinNeg || mode == kAppswWinNegRec;
}
// neg / negrec: a negative control - its guard misses are by design and never start the whole writes.
inline bool AppswWinNegative(int mode) { return mode == kAppswWinNeg || mode == kAppswWinNegRec; }
// The write rule of each side (AppswWinWrite's `mode`): negrec shrinks only the recorder window, the MV pass writes as
// verify (exactly Pad(need, guard), sentinels outside).
inline int AppswWinRecMode(int mode) { return mode == kAppswWinNegRec ? int(kAppswWinNeg) : mode; }
inline int AppswWinMvMode(int mode) { return mode == kAppswWinNegRec ? int(kAppswWinVerify) : mode; }

// The runtime's MV / depth rect (M29MvRect, x y w h) as a half-open rect.
inline XrwRect AppswWinFromMv(const M29Rect& r) { return XrwRect{r.x, r.y, r.x + r.w, r.y + r.h}; }

// The colour rect of one eye exactly as the XR layer's imageRect (quest_xr.cpp Frame, xr_appsw_logic.h
// AppswWindowRect): `ok` = what EyeWindow returned; not ok / a degenerate window = the whole swapchain image.
inline M29Rect AppswWinColourRect(bool ok, const float window[4], uint32_t sw_w, uint32_t sw_h) {
  M29Rect c{0, 0, int32_t(sw_w), int32_t(sw_h)};
  if (!ok || !window) return c;
  const float fw = float(sw_w), fh = float(sw_h);
  const int32_t x0 = int32_t(std::floor(window[0] * fw)), y0 = int32_t(std::floor(window[1] * fh));
  const int32_t x1 = std::min(int32_t(std::ceil(window[2] * fw)), int32_t(sw_w));
  const int32_t y1 = std::min(int32_t(std::ceil(window[3] * fh)), int32_t(sw_h));
  if (x1 > x0 && y1 > y0) c = M29Rect{x0, y0, x1 - x0, y1 - y0};
  return c;
}

// The rect the runtime will read for one eye (in MV texels) from the eye window: M29MvRect(topo 0) of the colour rect.
inline XrwRect AppswWinNeed(bool ok, const float window[4], uint32_t sw_w, uint32_t sw_h, uint32_t mv_w, uint32_t mv_h) {
  return AppswWinFromMv(M29MvRect(0, AppswWinColourRect(ok, window, sw_w, sw_h), sw_w, sw_h, mv_w, mv_h));
}

// The write rect of one eye (`mode` = the side's rule: AppswWinRecMode / AppswWinMvMode). off / whole / an empty need:
// the whole image. lever: sticky around need + guard (always contains Pad(need, guard)). verify (the runtime premise
// probe): exactly Pad(need, guard) - the sentinel starts at the first texel past the guard, so a runtime that reads
// further than imageRect + guard reads a sentinel. neg: need shrunk by one texel on every side (the runtime rect's
// border ring is not written; a need narrower than 3 texels keeps its first column / row only).
inline XrwRect AppswWinWrite(int mode, const XrwRect& prev, const XrwRect& need, bool whole, uint32_t mv_w,
                             uint32_t mv_h) {
  const XrwRect full = XrwFull(mv_w, mv_h);
  if (mode <= kAppswWinOff || mode >= kAppswWinModes || whole || XrwEmpty(need)) return full;
  if (mode == kAppswWinVerify) return XrwPad(need, kAppswWinGuard, mv_w, mv_h);
  if (mode == kAppswWinNeg) {
    XrwRect s{need.x0 + 1, need.y0 + 1, need.x1 - 1, need.y1 - 1};
    if (s.x1 <= s.x0) s = XrwRect{need.x0, s.y0, need.x0 + 1, s.y1};
    if (s.y1 <= s.y0) s = XrwRect{s.x0, need.y0, s.x1, need.y0 + 1};
    return XrwClamp(s, mv_w, mv_h);
  }
  return XrwSticky(prev, need, kAppswWinGuard, kAppswWinSlack, mv_w, mv_h);
}

// ---- the glue's wiring (every step the glue takes between the recorder window and the guard is one of
// these, so the host model runs the glue's own path; xr_appsw_win_pin.py pins the calls) ----
// Recorder (quest_xr::AppswRecWindow): the windows of one frame from the runtime rects `need` per eye; the sticky rects
// advance (not while whole, not for a shrinking control). true = windowed: the record is tagged with win[eye] =
// {x0, y0, x1, y1}; false = both eyes whole: the record stays untagged (today's dispatch).
inline bool AppswWinRecPlan(int mode, const XrwRect need[2], bool whole, uint32_t mv_w, uint32_t mv_h,
                            XrwRect sticky[2], XrwRect w[2], int32_t win[2][4]) {
  const int m = AppswWinRecMode(mode);
  for (int e = 0; e < 2; ++e) {
    w[e] = AppswWinWrite(m, sticky[e], need[e], whole, mv_w, mv_h);
    if (!whole && m != kAppswWinNeg) sticky[e] = w[e];
  }
  if (XrwIsFull(w[0], mv_w, mv_h) && XrwIsFull(w[1], mv_w, mv_h)) return false;
  for (int e = 0; e < 2; ++e) {
    win[e][0] = w[e].x0;
    win[e][1] = w[e].y0;
    win[e][2] = w[e].x1;
    win[e][3] = w[e].y1;
  }
  return true;
}
// XR-1 copy commit (xr_appsw.inc AppswGuestCopyCommit): the slot depth's window = the copied record's (an untagged
// record = empty = the whole target).
inline void AppswWinCommitB(bool win_set, const int32_t win[2][4], XrwRect out[2]) {
  for (int e = 0; e < 2; ++e)
    out[e] = win_set ? XrwRect{win[e][0], win[e][1], win[e][2], win[e][3]} : XrwRect{};
}
// MV pass (AppswP2BeforeSubmit): B of the slot it reads, as the guard takes it (empty = the whole target).
inline XrwRect AppswWinSlotB(const XrwRect& slot_win, uint32_t mv_w, uint32_t mv_h) {
  return XrwEmpty(slot_win) ? XrwFull(mv_w, mv_h) : slot_win;
}
// MV pass: the renderArea per eye from the runtime rects of this pair's colour windows (sticky as the recorder's).
inline void AppswWinMvPlan(int mode, const XrwRect need[2], bool whole, uint32_t mv_w, uint32_t mv_h,
                           XrwRect sticky[2], XrwRect area[2]) {
  const int m = AppswWinMvMode(mode);
  for (int e = 0; e < 2; ++e) {
    area[e] = AppswWinWrite(m, sticky[e], need[e], whole, mv_w, mv_h);
    if (!whole && m != kAppswWinNeg) sticky[e] = area[e];
  }
}
// A rect as Vulkan's VkRect2D fields (renderArea and the windowed pipeline's dynamic scissor): offset x, y, extent w, h.
struct AppswWinVkRect {
  int32_t x = 0, y = 0;
  uint32_t w = 0, h = 0;
};
inline AppswWinVkRect AppswWinVk(const XrwRect& r) {
  return AppswWinVkRect{r.x0, r.y0, uint32_t(r.x1 - r.x0), uint32_t(r.y1 - r.y0)};
}
// The rect one eye's chained info makes the runtime read: the union of its MV and depth sub-image rects (x, y, w, h).
inline XrwRect AppswWinInfoRect(int32_t mx, int32_t my, uint32_t mw, uint32_t mh, int32_t dx, int32_t dy, uint32_t dw,
                                uint32_t dh) {
  return XrwUnion(XrwRect{mx, my, mx + int32_t(mw), my + int32_t(mh)}, XrwRect{dx, dy, dx + int32_t(dw), dy + int32_t(dh)});
}

// The windowed dispatch of one eye (8 x 8 groups from the rect's origin; the shader adds win.xy and returns past
// win.zw / dst_size). push[12] = src_size (w, h, 0, 0), dst_size (w, h, layer, mode), win (x0, y0, x1, y1).
struct AppswWinDispatch {
  uint32_t gx = 0, gy = 0;
  int32_t push[12] = {};
};
constexpr int32_t kAppswWinShaderDownsample = 0, kAppswWinShaderFill = 1;
inline AppswWinDispatch AppswWinPlanDispatch(const XrwRect& r, uint32_t src_w, uint32_t src_h, uint32_t dst_w,
                                             uint32_t dst_h, int layer, int32_t shader_mode) {
  AppswWinDispatch d;
  const XrwRect c = XrwClamp(r, dst_w, dst_h);
  if (XrwEmpty(c)) return d;
  d.gx = uint32_t(c.x1 - c.x0 + 7) / 8;
  d.gy = uint32_t(c.y1 - c.y0 + 7) / 8;
  const int32_t p[12] = {int32_t(src_w), int32_t(src_h), 0, 0, int32_t(dst_w), int32_t(dst_h), int32_t(layer),
                         shader_mode, c.x0, c.y0, c.x1, c.y1};
  for (int i = 0; i < 12; ++i) d.push[i] = p[i];
  return d;
}

// The guard of the XR thread: the areas of the last released MV / depth images vs every chained rect.
struct AppswWinGuard {
  XrwRect a[2] = {}, b[2] = {};    // the last released image: MV pass renderArea per eye, its slot depth's window B
  XrwRect pa[2] = {}, pb[2] = {};  // planned by this new pair's write (committed by Released)
  bool have = false, planned = false;
  int64_t whole_until_ns = 0;
  // 5 s counters
  uint32_t chain = 0, attached = 0, hold = 0, ok = 0, miss = 0, unknown = 0;
  // the first miss of the window (the MISS line)
  bool miss_logged = false;
  int miss_eye = -1;
  XrwRect miss_r = {}, miss_a = {}, miss_b = {};

  void Plan(const XrwRect area[2], const XrwRect depth_win[2]) {
    for (int e = 0; e < 2; ++e) {
      pa[e] = area[e];
      pb[e] = depth_win[e];
    }
    planned = true;
  }
  void Unplan() { planned = false; }
  // AfterSubmit, the MV / depth images were released (submitted or not: a failed submit's images go out too).
  void Released() {
    if (!planned) return;
    for (int e = 0; e < 2; ++e) {
      a[e] = pa[e];
      b[e] = pb[e];
    }
    have = true;
    planned = false;
  }
  bool Whole(int64_t now_ns) const { return now_ns < whole_until_ns; }
  // One XR frame that chains an info with MV rects r[eye] (hold: a KEEP FRAME_SKIP hold of the last info, also with
  // the SPACEWARP row off). True = covered. A miss (not neg / negrec: the negative controls miss by design) starts
  // kAppswWinWholeNs of whole writes. `unknown` = no image released yet in this session (the first pair only).
  bool Check(const XrwRect r[2], bool is_hold, int64_t now_ns, int mode, uint32_t mv_w, uint32_t mv_h) {
    ++chain;
    ++(is_hold ? hold : attached);
    if (!have) {
      ++unknown;
      return true;
    }
    for (int e = 0; e < 2; ++e) {
      const XrwRect need = XrwPad(XrwClamp(r[e], mv_w, mv_h), kAppswWinGuard, mv_w, mv_h);
      if (!XrwContains(a[e], need) || !XrwContains(b[e], need)) {
        ++miss;
        if (!miss_logged) {
          miss_logged = true;
          miss_eye = e;
          miss_r = r[e];
          miss_a = a[e];
          miss_b = b[e];
        }
        if (!AppswWinNegative(mode)) whole_until_ns = now_ns + kAppswWinWholeNs;
        return false;
      }
    }
    ++ok;
    return true;
  }
  void ResetWindow() {
    chain = attached = hold = ok = miss = unknown = 0;
    miss_logged = false;
    miss_eye = -1;
  }
};

// Area counters of one side (recorder dispatches / MV passes): windowed vs whole writes and the written share.
struct AppswWinArea {
  uint32_t windowed = 0, whole = 0;
  double share_sum = 0.0;  // sum over writes of written texels / whole texels (both eyes)
  void Add(const XrwRect w[2], uint32_t mv_w, uint32_t mv_h) {
    const double full = double(mv_w) * double(mv_h) * 2.0;
    const double area = double(XrwArea(w[0])) + double(XrwArea(w[1]));
    const bool is_whole = XrwIsFull(w[0], mv_w, mv_h) && XrwIsFull(w[1], mv_w, mv_h);
    ++(is_whole ? whole : windowed);
    share_sum += full > 0.0 ? area / full : 1.0;
  }
  double Percent() const {
    const uint32_t n = windowed + whole;
    return n ? 100.0 * share_sum / double(n) : 0.0;
  }
  void Reset() { *this = AppswWinArea{}; }
};

// The 5 s line (after "appsw win: "). rec_untagged: recorder frames whose record was not found (dispatched whole).
// area_changes: new pairs whose MV pass area differs from the previous pair's (a pre-record miss of a new slot x
// image combination with the same area is not counted: the ring fills them once per session).
inline int AppswWinFormat(char* out, size_t size, int mode, const AppswWinGuard& g, const AppswWinArea& rec,
                          uint32_t rec_untagged, const AppswWinArea& mv, uint32_t area_changes) {
  return std::snprintf(out, size,
                       "mode %d (%s) chain %u (attached %u hold %u) ok %u miss %u unknown %u; rec win %u whole %u "
                       "untagged %u area_rec %.1f%%; mv win %u whole %u area_mv %.1f%%; area_changes %u",
                       mode, AppswWinName(mode), g.chain, g.attached, g.hold, g.ok, g.miss, g.unknown, rec.windowed,
                       rec.whole, rec_untagged, rec.Percent(), mv.windowed, mv.whole, mv.Percent(), area_changes);
}

// CPU reference of the two depth shaders' texel choice (xr_appsw_depth.comp / xr_appsw_depth_win.comp: float32 in the
// GLSL order). Returns the top-left source texel b of the 2x2 the target texel (px, py) takes (clamped by the caller).
inline void AppswWinSourceTexel(int32_t px, int32_t py, int32_t src_w, int32_t src_h, int32_t dst_w, int32_t dst_h,
                                int32_t* bx, int32_t* by) {
  const float cx = (float(px) + 0.5f) * float(src_w) / float(dst_w);
  const float cy = (float(py) + 0.5f) * float(src_h) / float(dst_h);
  *bx = int32_t(std::floor(cx - 0.5f));
  *by = int32_t(std::floor(cy - 0.5f));
}
