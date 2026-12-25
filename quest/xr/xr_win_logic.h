// XRW: the pure part of the windowed XR copies.
// XR-1 (guest frame -> ring slot, vkCmdBlitImage at the ring extent: NEAREST, a plain copy) and XR-2 (ring slot ->
// swapchain layer, vkCmdCopyImage) copy only the eye's imageRect (+ guard) instead of the whole image. The device side
// is quest/xr/xr_win.inc + the call sites in quest_xr.cpp; props debug.gta4.xr_win_copy (bit 1 XR-1, bit 2 XR-2,
// default 0 = today's full copies), debug.gta4.xr_win_guard (px, default 4), debug.gta4.xr_win_neg (controls).
// Only std; host test quest/xr/tests/xr_win_tests.cpp (bash quest/xr/tests/run_xr_win_tests.sh).
//
// Rects are half-open pixel rects [x0, x1) x [y0, y1) in the ring / swapchain image (same extent: the swapchain is
// created with the ring extent). An empty rect (x1 <= x0 or y1 <= y0) never reaches a copy: the planners fall back
// to the full image.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

enum : uint32_t {
  kXrwCopy1 = 1u,  // bit 1: XR-1 (guest -> ring)
  kXrwCopy2 = 2u,  // bit 2: XR-2 (ring -> swapchain)
  kXrwKnownBits = 3u,
};
constexpr int kXrwDefaultGuard = 4;   // px around the imageRect (compositor filter footprint)
constexpr int kXrwMaxGuard = 64;
constexpr int kXrwSlack = 4;          // sticky rects: re-snap only when the need moves past this many px
constexpr int kXrwNegShrink = 8;      // neg 1: the copy rect loses this many px on its left side
enum : int {
  kXrwNegOff = 0,
  kXrwNegShrink8 = 1,  // copy rect x0 += 8 (check rect unchanged) -> the 8 px strip must DIFF
  kXrwNegShift1 = 2,   // copy rect moved 1 px right (left at the right edge) -> the uncovered column must DIFF
  kXrwNegCount = 3,
};

struct XrwRect {
  int32_t x0, y0, x1, y1;  // (no default initializers: a declared, unused rect costs no store; XrwRect{} = 0)
};
inline bool operator==(const XrwRect& a, const XrwRect& b) {
  return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1;
}
inline bool operator!=(const XrwRect& a, const XrwRect& b) { return !(a == b); }

inline bool XrwEmpty(const XrwRect& r) { return r.x1 <= r.x0 || r.y1 <= r.y0; }
inline int64_t XrwArea(const XrwRect& r) {
  return XrwEmpty(r) ? 0 : int64_t(r.x1 - r.x0) * int64_t(r.y1 - r.y0);
}
inline XrwRect XrwFull(uint32_t width, uint32_t height) { return XrwRect{0, 0, int32_t(width), int32_t(height)}; }
inline bool XrwIsFull(const XrwRect& r, uint32_t width, uint32_t height) { return r == XrwFull(width, height); }
// inner inside outer (an empty inner is inside anything).
inline bool XrwContains(const XrwRect& outer, const XrwRect& inner) {
  if (XrwEmpty(inner)) return true;
  return inner.x0 >= outer.x0 && inner.y0 >= outer.y0 && inner.x1 <= outer.x1 && inner.y1 <= outer.y1;
}
inline XrwRect XrwUnion(const XrwRect& a, const XrwRect& b) {
  if (XrwEmpty(a)) return b;
  if (XrwEmpty(b)) return a;
  return XrwRect{std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
}
inline XrwRect XrwClamp(const XrwRect& r, uint32_t width, uint32_t height) {
  XrwRect c{std::max(r.x0, 0), std::max(r.y0, 0), std::min(r.x1, int32_t(width)), std::min(r.y1, int32_t(height))};
  if (XrwEmpty(c)) return XrwRect{};
  return c;
}
// r grown by `px` on every side, clamped to the image.
inline XrwRect XrwPad(const XrwRect& r, int px, uint32_t width, uint32_t height) {
  if (XrwEmpty(r)) return XrwRect{};
  return XrwClamp(XrwRect{r.x0 - px, r.y0 - px, r.x1 + px, r.y1 + px}, width, height);
}

// The eye window fractions of quest_xr::EyeWindow ({x0, y0, x1, y1} in 0..1 of the frame) in pixels, with exactly the
// rounding of the XR layer's imageRect (quest_xr.cpp Frame: floor of x0 / y0, ceil of x1 / y1 clamped to the extent;
// the layer keeps a negative x0 / y0 as is, here it is clamped to 0: a copy cannot start before the image). `ok` =
// what EyeWindow returned; false (or a degenerate window) = the whole image (the layer shows it whole then).
inline XrwRect XrwFromWindow(bool ok, const float window[4], uint32_t width, uint32_t height) {
  if (!ok || !window) return XrwFull(width, height);
  const float sw = float(width), sh = float(height);
  const int32_t x0 = int32_t(std::floor(window[0] * sw)), y0 = int32_t(std::floor(window[1] * sh));
  const int32_t x1 = std::min(int32_t(std::ceil(window[2] * sw)), int32_t(width));
  const int32_t y1 = std::min(int32_t(std::ceil(window[3] * sh)), int32_t(height));
  if (x1 <= x0 || y1 <= y0) return XrwFull(width, height);
  const XrwRect r = XrwClamp(XrwRect{x0, y0, x1, y1}, width, height);
  return XrwEmpty(r) ? XrwFull(width, height) : r;
}

// Sticky copy rect: `need` is the raw window (union of the publish and show windows, no guard). The copy rect keeps
// `prev` while it still holds need + guard and is not looser than need + guard + 2 * slack; otherwise it re-snaps to
// need + guard + slack. A window that jitters by up to `slack` px (float eye tangents) thus keeps one rect: the
// pre-recorded buffers (K5-a / K5-b keys) are not rebuilt per frame. Always XrwContains(result, pad(need, guard)).
inline XrwRect XrwSticky(const XrwRect& prev, const XrwRect& need, int guard, int slack, uint32_t width,
                         uint32_t height) {
  if (XrwEmpty(need)) return XrwFull(width, height);
  const XrwRect lo = XrwPad(need, guard, width, height);
  const XrwRect hi = XrwPad(need, guard + 2 * slack, width, height);
  if (!XrwEmpty(prev) && XrwContains(prev, lo) && XrwContains(hi, prev)) return prev;
  return XrwPad(need, guard + slack, width, height);
}

// The negative controls applied to a COPY rect (the check keeps the unchanged rect): neg 1 drops the 8 px strip on
// the left (narrow rects keep at least 1 px), neg 2 moves the rect 1 px right (1 px left when it touches the right
// edge; a full-width rect loses its first column instead). Either way at least one column of the check rect is not
// written by the copy.
inline XrwRect XrwApplyNeg(const XrwRect& r, int neg, uint32_t width, uint32_t height) {
  if (XrwEmpty(r)) return r;
  XrwRect c = r;
  if (neg == kXrwNegShrink8) {
    c.x0 = std::min(r.x0 + kXrwNegShrink, r.x1 - 1);
    if (c.x0 <= r.x0) c.x0 = r.x0 + 1;  // 1 px wide: nothing left to copy (an empty copy)
  } else if (neg == kXrwNegShift1) {
    if (r.x1 < int32_t(width)) {
      c.x0 = r.x0 + 1;
      c.x1 = r.x1 + 1;
    } else if (r.x0 > 0) {
      c.x0 = r.x0 - 1;
      c.x1 = r.x1 - 1;
    } else {
      c.x0 = r.x0 + 1;  // the whole width: the first column is not copied
    }
  }
  (void)height;
  return c;
}

// One image copy of a windowed copy (VkImageCopy / VkImageBlit without Vulkan types): the same offset in source and
// destination (the extents are equal), `dst_layer` = swapchain array layer (XR-2) or 0 (XR-1).
struct XrwCopyRegion {
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
  uint32_t dst_layer = 0;
};
// XR-2: the regions of the two layer copies (left -> layer 0, right / mono source -> layer 1), each its rect clamped
// to the copy extent (min of ring and swapchain, as RecordCopy). An empty rect gives a 0-extent region (count 0 for
// that layer: the caller skips it). Returns the number of regions written (0..2), in layer order.
inline uint32_t XrwSwapchainRegions(const XrwRect rects[2], uint32_t extent_w, uint32_t extent_h,
                                    XrwCopyRegion out[2], bool keep_empty_slots = false) {
  uint32_t n = 0;
  for (uint32_t layer = 0; layer < 2; ++layer) {
    const XrwRect r = XrwClamp(rects[layer], extent_w, extent_h);
    if (XrwEmpty(r)) {
      if (keep_empty_slots) out[n++] = XrwCopyRegion{0, 0, 0, 0, layer};
      continue;
    }
    out[n++] = XrwCopyRegion{r.x0, r.y0, uint32_t(r.x1 - r.x0), uint32_t(r.y1 - r.y0), layer};
  }
  return n;
}

// The XR-1 rects of a slot from the publish windows: the left image holds the left eye, or both eyes' union in mono
// (no right image: the XR layer shows the left image in both layers); the right image the right eye.
inline void XrwGuestNeeds(const XrwRect pub[2], bool has_right, XrwRect out[2]) {
  out[0] = has_right ? pub[0] : XrwUnion(pub[0], pub[1]);
  out[1] = pub[1];
}
// The XR-2 need of layer `layer`: the slot's publish window of that eye united with the window shown now.
inline XrwRect XrwSwapchainNeed(const XrwRect& pub, const XrwRect& show) { return XrwUnion(pub, show); }

// Byte compare of two RGBA8 images (row pitch width * 4) inside / outside rect r: counts of differing bytes.
struct XrwDiff {
  size_t in_rect = 0, outside = 0;
  size_t bytes_in_rect = 0;
};
inline XrwDiff XrwCompare(const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height, const XrwRect& rect) {
  XrwDiff d;
  const XrwRect r = XrwClamp(rect, width, height);
  const size_t pitch = size_t(width) * 4;
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* ra = a + pitch * y;
    const uint8_t* rb = b + pitch * y;
    const bool row_in = int32_t(y) >= r.y0 && int32_t(y) < r.y1 && !XrwEmpty(r);
    if (!row_in) {
      for (size_t i = 0; i < pitch; ++i) d.outside += ra[i] != rb[i];
      continue;
    }
    const size_t b0 = size_t(r.x0) * 4, b1 = size_t(r.x1) * 4;
    for (size_t i = 0; i < b0; ++i) d.outside += ra[i] != rb[i];
    for (size_t i = b0; i < b1; ++i) d.in_rect += ra[i] != rb[i];
    for (size_t i = b1; i < pitch; ++i) d.outside += ra[i] != rb[i];
    d.bytes_in_rect += b1 - b0;
  }
  return d;
}

// The key part of a pre-recorded copy (K5-a XR-2 / K5-b XR-1): whether it is windowed, its two copy rects and (XR-1)
// which ring images keep their contents (barrier oldLayout TRANSFER_SRC_OPTIMAL instead of UNDEFINED). A buffer
// recorded for another key is stale (rebuilt). The full path's key is {false, {}, {}, 0}.
struct XrwKey {
  bool win = false;
  XrwRect rect[2] = {};
  uint8_t keep = 0;  // bit 0: the left image keeps its contents, bit 1: the right image (XR-1 only)
};
// XR-1's windowed blit (RecordGuestCopy): the two rects (same in source and ring slot) and, per ring image, whether
// it was written by a submitted copy before (its layout at rest is then TRANSFER_SRC_OPTIMAL, so the barrier keeps
// the contents outside the rect: an older frame instead of undefined memory).
struct XrwGuestWin {
  XrwRect rect[2];
  bool keep[2];
};
inline XrwKey XrwMakeKey(const XrwRect* rects) {
  XrwKey k;
  if (rects) {
    k.win = true;
    k.rect[0] = rects[0];
    k.rect[1] = rects[1];
  }
  return k;
}
inline XrwKey XrwMakeKey(const XrwGuestWin* w) {
  XrwKey k = XrwMakeKey(w ? w->rect : nullptr);
  if (w) k.keep = uint8_t((w->keep[0] ? 1u : 0u) | (w->keep[1] ? 2u : 0u));
  return k;
}
inline bool operator==(const XrwKey& a, const XrwKey& b) {
  return a.win == b.win && (!a.win || (a.rect[0] == b.rect[0] && a.rect[1] == b.rect[1] && a.keep == b.keep));
}
inline bool operator!=(const XrwKey& a, const XrwKey& b) { return !(a == b); }

// Props. debug.gta4.xr_win_copy: an integer, bits 1 / 2 (anything else is masked; unset / empty / garbage = 0).
inline uint32_t XrwParseMode(const char* text) {
  if (!text || !*text) return 0;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 0);
  if (end == text || v < 0) return 0;
  return uint32_t(v) & kXrwKnownBits;
}
// debug.gta4.xr_win_guard: px 0..64; unset / empty / garbage = 4; above 64 = 64.
inline int XrwParseGuard(const char* text) {
  if (!text || !*text) return kXrwDefaultGuard;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  if (end == text || v < 0) return kXrwDefaultGuard;
  return int(std::min<long>(v, kXrwMaxGuard));
}
// debug.gta4.xr_win_neg: 0 / 1 / 2; anything else 0.
inline int XrwParseNeg(const char* text) {
  if (!text || !*text) return kXrwNegOff;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  if (end == text || v < 0 || v >= kXrwNegCount) return kXrwNegOff;
  return int(v);
}

// "x0,y0-x1,y1 WxH" of a rect (the log lines).
inline int XrwFormatRect(char* out, size_t size, const XrwRect& r) {
  return std::snprintf(out, size, "%d,%d-%d,%d %dx%d", r.x0, r.y0, r.x1, r.y1, XrwEmpty(r) ? 0 : r.x1 - r.x0,
                       XrwEmpty(r) ? 0 : r.y1 - r.y0);
}

// The 5 s summary of one copy kind (XR-1 or XR-2): copies windowed / full, the last rects, the RGBA8 bytes the
// windowed copies wrote and what the same copies would have written whole (images x width x height x 4).
struct XrwStats {
  uint32_t win = 0, full = 0;      // copies on the window / full path in the window of the line
  uint32_t resnaps = 0;            // sticky rect changes (each one = new pre-recorded keys)
  uint64_t win_bytes = 0;          // sum of the windowed copies' bytes
  uint64_t win_full_bytes = 0;     // the same copies, whole
  XrwRect last[2] = {};            // rects of the last windowed copy
};
inline uint64_t XrwRectBytes(const XrwRect& r) { return uint64_t(XrwArea(r)) * 4u; }
// One windowed copy of `images` (1 or 2) images: rects[0] (and rects[1] for the second image).
inline void XrwAccount(XrwStats& s, const XrwRect rects[2], uint32_t images, uint32_t width, uint32_t height) {
  ++s.win;
  s.win_bytes += XrwRectBytes(rects[0]) + (images > 1 ? XrwRectBytes(rects[1]) : 0u);
  s.win_full_bytes += uint64_t(width) * height * 4u * (images > 1 ? 2u : 1u);
  s.last[0] = rects[0];
  s.last[1] = rects[1];
}
inline double XrwSavedShare(const XrwStats& s) {
  if (s.win == 0 || s.win_full_bytes == 0) return 0.0;
  return 1.0 - double(s.win_bytes) / double(s.win_full_bytes);
}
// "xr1 win W full F resnaps N L <rect> R <rect> MB/copy full X win Y saved Z%" (no trailing separator).
inline int XrwFormatStats(char* out, size_t size, const char* name, const XrwStats& s) {
  char l[64], r[64];
  XrwFormatRect(l, sizeof(l), s.last[0]);
  XrwFormatRect(r, sizeof(r), s.last[1]);
  const double full_mb = s.win ? double(s.win_full_bytes) / double(s.win) / 1e6 : 0.0;
  const double win_mb = s.win ? double(s.win_bytes) / double(s.win) / 1e6 : 0.0;
  return std::snprintf(out, size, "%s win %u full %u resnaps %u L %s R %s MB/copy full %.2f win %.2f saved %.1f%%",
                       name, s.win, s.full, s.resnaps, l, r, full_mb, win_mb, 100.0 * XrwSavedShare(s));
}

// ---- the planners as pure functions, the show checks, the pose rule ----

// Why a copy took the full path (kXrwPathWindow = windowed). Counted per reason in the "XR win" line.
enum : int {
  kXrwPathWindow = 0,
  kXrwPathOff,      // the mode bit of this copy is unset
  kXrwPathScaled,   // XR-1: guest extent != ring extent (LINEAR blit; a window would change the filter taps)
  kXrwPathOracle,   // XR-1: the R10-post oracle is on (o1 / o2 / o3 compare whole slots)
  kXrwPathNoPose,   // XR-1: the frame has no usable pose (it may be shown as the flat quad = the whole image)
  kXrwPathCapture,  // XR-2: xr_capture copies (and reads back) the whole image
  kXrwPathTarget,   // XR-2: a G3 / B2 target (sc != 0) or ring / swapchain extents that differ
  kXrwPathQuad,     // XR-2: this XR frame shows the flat quad (no valid pose yet): the whole image is visible
  kXrwPathNoPub,    // XR-2: the slot has no publish windows (never with XRW on; belt and braces)
  kXrwPathCount,
};

// The pose rule of quest_xr.cpp Frame: the layer is a projection (eye windows, imageRect) when the shown pose is
// valid with positive render tangents; else the flat quad shows the whole swapchain image. The shown pose after a
// copy is the slot's pose when it is valid or when no pose was shown yet, else the last shown pose.
inline bool XrwPoseOk(bool valid, float tan_w, float tan_h) { return valid && tan_w > 0.0f && tan_h > 0.0f; }
inline bool XrwWillProject(bool slot_valid, float slot_tw, float slot_th, bool shown_valid, float shown_tw,
                           float shown_th) {
  const bool use_slot = slot_valid || !shown_valid;
  return use_slot ? XrwPoseOk(slot_valid, slot_tw, slot_th) : XrwPoseOk(shown_valid, shown_tw, shown_th);
}

// A rect in one uint64 (16 bits per edge; images are < 65536 px): the XR thread's last shown windows, read by the
// presenter thread's XR-1 plan without a lock. 0 = none (an empty rect).
inline uint64_t XrwPack(const XrwRect& r) {
  if (XrwEmpty(r) || r.x0 < 0 || r.y0 < 0 || r.x1 > 65535 || r.y1 > 65535) return 0;
  return uint64_t(uint16_t(r.x0)) | (uint64_t(uint16_t(r.y0)) << 16) | (uint64_t(uint16_t(r.x1)) << 32) |
         (uint64_t(uint16_t(r.y1)) << 48);
}
inline XrwRect XrwUnpack(uint64_t v) {
  return XrwRect{int32_t(v & 0xffffu), int32_t((v >> 16) & 0xffffu), int32_t((v >> 32) & 0xffffu),
                 int32_t((v >> 48) & 0xffffu)};
}

// One plan (XR-1 or XR-2). `check` = the verdict rect of guest_check / xr_check = the NEEDED area (need + guard), not
// the copied one: a PASS there proves the copy covered what the layer can read. `copy` = the copied rect: the sticky
// rect (it contains check), or with a negative control the CHECK rect changed by it (neg 1: 8 px less on the left,
// neg 2: moved 1 px), so a control always leaves part of the check rect (and of the shown need) unwritten.
struct XrwPlan {
  int path = kXrwPathOff;
  XrwRect sticky[2] = {};  // the sticky rects after this plan (unchanged on a full path)
  XrwRect check[2] = {};
  XrwRect copy[2] = {};
  uint32_t resnaps = 0;    // sticky rects that changed (each = new pre-recorded keys)
};
inline void XrwPlanRects(XrwPlan& p, const XrwRect need[2], const bool used[2], int guard, int neg, uint32_t width,
                         uint32_t height) {
  for (int i = 0; i < 2; ++i) {
    if (!used[i]) {  // (mono XR-1: no right image; its sticky rect is kept, its rects stay empty)
      p.check[i] = p.copy[i] = XrwRect{};
      continue;
    }
    const XrwRect before = p.sticky[i];
    p.sticky[i] = XrwSticky(before, need[i], guard, kXrwSlack, width, height);
    if (p.sticky[i] != before) ++p.resnaps;
    p.check[i] = XrwEmpty(need[i]) ? XrwFull(width, height) : XrwPad(need[i], guard, width, height);
    p.copy[i] = p.sticky[i];
    if (neg != kXrwNegOff) {
      const XrwRect c = XrwApplyNeg(p.check[i], neg, width, height);
      if (!XrwEmpty(c)) p.copy[i] = c;
    }
  }
}

// XR-1 (BeginGuestCopy). pub = the publish windows (px), last_show = the windows the XR thread showed last (empty =
// none yet): the need of image i is pub U last_show of its eye (mono: both eyes in the left image), so a window that
// drifts between publish and show is still covered.
struct XrwGuestIn {
  uint32_t mode = 0;
  bool scaled = false, oracle = false, pose_ok = false, has_right = false;
  int guard = kXrwDefaultGuard, neg = kXrwNegOff;
  XrwRect pub[2] = {}, last_show[2] = {};
  uint32_t width = 0, height = 0;  // ring extent
};
inline XrwPlan XrwPlanGuest(const XrwGuestIn& in, const XrwRect sticky[2]) {
  XrwPlan p;
  p.sticky[0] = sticky[0];
  p.sticky[1] = sticky[1];
  if (!(in.mode & kXrwCopy1)) p.path = kXrwPathOff;
  else if (in.scaled) p.path = kXrwPathScaled;
  else if (in.oracle) p.path = kXrwPathOracle;
  else if (!in.pose_ok) p.path = kXrwPathNoPose;
  else p.path = kXrwPathWindow;
  if (p.path != kXrwPathWindow) return p;
  const XrwRect eye_need[2] = {XrwUnion(in.pub[0], in.last_show[0]), XrwUnion(in.pub[1], in.last_show[1])};
  XrwRect need[2];
  XrwGuestNeeds(eye_need, in.has_right, need);
  const bool used[2] = {true, in.has_right};
  XrwPlanRects(p, need, used, in.guard, in.neg, in.width, in.height);
  return p;
}

// XR-2 (SubmitCopy). show = the windows of this XR frame's imageRect (EyeWindow, Frame's rounding).
struct XrwSwapIn {
  uint32_t mode = 0;
  bool capture = false, other_target = false, project = false, pub_valid = false;
  int guard = kXrwDefaultGuard, neg = kXrwNegOff;
  XrwRect pub[2] = {}, show[2] = {};
  uint32_t width = 0, height = 0;  // ring = swapchain extent
};
inline XrwPlan XrwPlanSwapchain(const XrwSwapIn& in, const XrwRect sticky[2]) {
  XrwPlan p;
  p.sticky[0] = sticky[0];
  p.sticky[1] = sticky[1];
  if (!(in.mode & kXrwCopy2)) p.path = kXrwPathOff;
  else if (in.capture) p.path = kXrwPathCapture;
  else if (in.other_target) p.path = kXrwPathTarget;
  else if (!in.project) p.path = kXrwPathQuad;
  else if (!in.pub_valid) p.path = kXrwPathNoPub;
  else p.path = kXrwPathWindow;
  if (p.path != kXrwPathWindow) return p;
  const XrwRect need[2] = {XrwSwapchainNeed(in.pub[0], in.show[0]), XrwSwapchainNeed(in.pub[1], in.show[1])};
  const bool used[2] = {true, true};
  XrwPlanRects(p, need, used, in.guard, in.neg, in.width, in.height);
  return p;
}

// The show check (Frame, every XR frame with XRW on): what the shown swapchain image was built from. A layer reads
// its imageRect + guard (the compositor's filter footprint): that must lie inside the XR-2 copy rect (when XR-2 was
// windowed) and inside the XR-1 copy rect of the shown slot's image for that layer (when XR-1 was windowed; mono:
// layer 1 shows the left image). A miss shows pixels of an older frame at the edge. The quad shows the whole image:
// any windowed copy behind it is a miss.
struct XrwShownSrc {
  bool valid = false;      // a copy was made (with XRW on) since launch
  bool xr2_win = false;    // the last XR-2 copy was windowed
  XrwRect xr2[2] = {};     // its copy rects (as written, negative control included)
  bool xr1_win = false;    // the shown slot's XR-1 copy was windowed
  bool has_right = false;  // the shown slot has a right image
  XrwRect xr1[2] = {};     // its copy rects (as written)
};
enum : uint32_t { kXrwMissXr2 = 1u, kXrwMissXr1 = 2u };
inline uint32_t XrwShownMiss(const XrwShownSrc& src, int layer, const XrwRect& image_rect, int guard, uint32_t width,
                             uint32_t height) {
  if (!src.valid) return 0;
  const XrwRect need = XrwPad(XrwClamp(image_rect, width, height), guard, width, height);
  uint32_t miss = 0;
  if (src.xr2_win && !XrwContains(src.xr2[layer], need)) miss |= kXrwMissXr2;
  if (src.xr1_win && !XrwContains(src.xr1[src.has_right ? layer : 0], need)) miss |= kXrwMissXr1;
  return miss;
}
inline uint32_t XrwQuadMiss(const XrwShownSrc& src, uint32_t width, uint32_t height) {
  const XrwRect whole = XrwFull(width, height);
  return XrwShownMiss(src, 0, whole, 0, width, height) | XrwShownMiss(src, 1, whole, 0, width, height);
}
