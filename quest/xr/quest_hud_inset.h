// VR-FIXW P.5: where the game's HUD composition lies in the eye frame (the VR HUD inset, gta4_aspect_policy.h
// VrHudInset / Layout), placed like RDR1 VR's HEAD HUD.
//
// Why (hints at the top were outside the view, the bottom ones sometimes):
//  The old rule (quest_menu.cpp HudRect up to) took HUD SIZE as a fraction of the frame rectangle both eyes see, in
//  normalized FRAME (tangent-plane) units, centred, plus HUD UP/DOWN -8 % of the frame by default. On the Quest 3 (eye
//  FOV L -54/+40, R -40/+54, up 44, down 55 deg; render tan 1.376 x 1.428) with the rows (75 %, x -4 %, y -8 %) that
//  inset is x 0.231..0.689, y 0.167..0.674 = yaw -36.5..+27.5 deg, pitch +43.6..-26.3 deg. The frame is 0.968 wide /
//  high, so Layout() fits the 16:9 HUD to the inset WIDTH and pins every element to the inset edge of its anchor
//  (HUD_HELP_* {0,0} = the inset's top-left corner, HUD_AMMO / weapon top-right, subtitles / names bottom): the top row
//  of the HUD lands at +42..+44 deg up (in a capture the game's ammo "40|10" at frame y 0.185 = +42 deg), its top-left
//  corner (the help box) ~55 deg off the view axis - outside the lens.
//
// RDR1 (native\src\vr): VrHud.h:16-17 + VrHud.cpp:803-839: HEAD = the whole HUD image on one quad 1.4 m out, 10 deg
//  below the eyes (props.down 10, VrHud.cpp:33 / :74), width = HUD SIZE SMALL 40 / MEDIUM 50 (default) / LARGE 62 deg
//  (VrSettings.h:163, :331), height = width x the panel's aspect (the 16:9 HUD). So the whole composition spans about
//  +-25 deg across and +5..-24 deg vertically.
//
// Here (same meaning, head-locked in the eye frame): the inset is the RDR1 box in tangent space - half width
// tan(width / 2), half height x 9 / 16 (the inset has the 16:9 composition's own shape, so Layout() maps it 1:1, no edge
// pinning), centred tan(right) across and tan(down) below the view axis; shrunk (aspect kept) to fit the rectangle both
// eyes see (less a margin) and then moved inside it. Rows (VR menu HUD page, new keys: the old % values do not carry
// over): HUD SIZE hud_size2 (FULL FRAME = no inset / 40 / 45 / 50 RDR1 / 56 / 62 / 70 deg), HUD LEFT/RIGHT hud_x2
// (-20..+20 deg), HUD UP/DOWN hud_y2 (10 deg up .. 30 deg down, RDR1 10 down). Lever debug.gta4.vr_hud_inset (read once a
// second): "old" = the rule with its old defaults (75 %, x 0, y -8 %), "<width>,<down>[,<right>]" deg = custom.
//
// Std only; host test quest/xr/tests/quest_hud_tests.cpp (section P.5).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace quest_hud_inset {

constexpr float kPi = 3.14159265358979f;
constexpr float kDeg = kPi / 180.0f;

// ---- the VR menu rows ----
constexpr int kSizeCount = 7, kSizeDefault = 3;
constexpr float kSizeDeg[kSizeCount] = {0.0f, 40.0f, 45.0f, 50.0f, 56.0f, 62.0f, 70.0f};
inline const char* const* SizeNames() {
  static const char* const n[kSizeCount] = {"FULL FRAME", "40 DEG (RDR1 SMALL)", "45 DEG", "50 DEG (RDR1)",
                                            "56 DEG", "62 DEG (RDR1 LARGE)", "70 DEG"};
  return n;
}
constexpr int kXCount = 21, kXDefault = 10;  // -20..+20 deg, step 2 (+ = right)
inline float XDeg(int i) { return float(std::clamp(i, 0, kXCount - 1) - kXDefault) * 2.0f; }
inline const char* const* XNames() {
  static const char* const n[kXCount] = {"20 DEG LEFT", "18 DEG LEFT", "16 DEG LEFT", "14 DEG LEFT", "12 DEG LEFT",
                                         "10 DEG LEFT", "8 DEG LEFT",  "6 DEG LEFT",  "4 DEG LEFT",  "2 DEG LEFT",
                                         "CENTRE",      "2 DEG RIGHT", "4 DEG RIGHT", "6 DEG RIGHT", "8 DEG RIGHT",
                                         "10 DEG RIGHT", "12 DEG RIGHT", "14 DEG RIGHT", "16 DEG RIGHT", "18 DEG RIGHT",
                                         "20 DEG RIGHT"};
  return n;
}
constexpr int kYCount = 21, kYDefault = 10;  // the box centre 10 deg UP .. 30 deg DOWN, step 2 (RDR1: 10 down)
inline float DownDeg(int i) { return float(std::clamp(i, 0, kYCount - 1) - 5) * 2.0f; }
inline const char* const* YNames() {
  static const char* const n[kYCount] = {"10 DEG UP",   "8 DEG UP",    "6 DEG UP",    "4 DEG UP",
                                         "2 DEG UP",    "EYE LEVEL",   "2 DEG DOWN",  "4 DEG DOWN",
                                         "6 DEG DOWN",  "8 DEG DOWN",  "10 DEG DOWN (RDR1)", "12 DEG DOWN",
                                         "14 DEG DOWN", "16 DEG DOWN", "18 DEG DOWN", "20 DEG DOWN",
                                         "22 DEG DOWN", "24 DEG DOWN", "26 DEG DOWN", "28 DEG DOWN",
                                         "30 DEG DOWN"};
  return n;
}
inline float SizeDeg(int i) { return kSizeDeg[std::clamp(i, 0, kSizeCount - 1)]; }

// ---- geometry ----
struct Params {
  float width_deg = 50.0f;  // 0 = FULL FRAME (no inset)
  float down_deg = 10.0f;   // box centre below the view axis (negative = up)
  float right_deg = 0.0f;   // box centre right of the view axis
};
struct Rect {
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // normalized eye frame, y down; all zero = no inset
  bool On() const { return x1 > x0 && y1 > y0; }
};
constexpr float kMarginTan = 0.02f;  // kept clear inside the rectangle both eyes see (~1.1 deg at the axis)
constexpr float kAspect = 16.0f / 9.0f;

// tan_w / tan_h: the render frustum's half extents (tangents; the frame spans -tan_w..tan_w, tan_h..-tan_h, view axis
// = frame centre). visible: the rectangle both eyes see, normalized, y down (quest_xr.cpp PublishHead SetVisibleRect).
// fit (optional): the size factor the fit applied (1 = as asked).
inline Rect Inset(float tan_w, float tan_h, const float visible[4], const Params& p, float* fit = nullptr) {
  Rect r;
  if (fit) *fit = 0.0f;
  if (!(p.width_deg > 0.0f) || !(tan_w > 0.0f) || !(tan_h > 0.0f) || !visible) return r;
  if (!(visible[2] > visible[0]) || !(visible[3] > visible[1])) return r;
  float vx0 = visible[0] * 2.0f * tan_w - tan_w + kMarginTan, vx1 = visible[2] * 2.0f * tan_w - tan_w - kMarginTan;
  float vt = tan_h - visible[1] * 2.0f * tan_h - kMarginTan, vb = tan_h - visible[3] * 2.0f * tan_h + kMarginTan;
  if (!(vx1 > vx0) || !(vt > vb)) return r;
  float tw = std::tan(std::clamp(p.width_deg, 10.0f, 150.0f) * 0.5f * kDeg);
  float th = tw / kAspect;
  const float k = std::min({1.0f, (vx1 - vx0) / (2.0f * tw), (vt - vb) / (2.0f * th)});
  tw *= k;
  th *= k;
  float cx = std::tan(std::clamp(p.right_deg, -60.0f, 60.0f) * kDeg);
  float cy = -std::tan(std::clamp(p.down_deg, -60.0f, 60.0f) * kDeg);
  cx = std::clamp(cx, vx0 + tw, vx1 - tw);
  cy = std::clamp(cy, vb + th, vt - th);
  r.x0 = (cx - tw + tan_w) / (2.0f * tan_w);
  r.x1 = (cx + tw + tan_w) / (2.0f * tan_w);
  r.y0 = (tan_h - (cy + th)) / (2.0f * tan_h);
  r.y1 = (tan_h - (cy - th)) / (2.0f * tan_h);
  if (fit) *fit = k;
  return r;
}

// The rule as it was (quest_menu.cpp HudRect before VR-FIXW P.5), for the lever "old" and the host test's evidence.
inline Rect Legacy(const float visible[4], float scale, float off_x, float off_y) {
  Rect r;
  if (!visible || !(visible[2] > visible[0] && visible[3] > visible[1]) || !(scale > 0.0f)) return r;
  const float cx = 0.5f, cy = 0.5f;
  const float hw = std::min(cx - visible[0], visible[2] - cx) * scale, hh = std::min(cy - visible[1], visible[3] - cy) * scale;
  r.x0 = cx - hw + off_x;
  r.y0 = cy - hh + off_y;
  r.x1 = cx + hw + off_x;
  r.y1 = cy + hh + off_y;
  return r;
}

// A normalized frame point -> its direction (deg): yaw right +, pitch up +.
inline void Angles(float x, float y, float tan_w, float tan_h, float* yaw_deg, float* pitch_deg) {
  if (yaw_deg) *yaw_deg = std::atan(x * 2.0f * tan_w - tan_w) / kDeg;
  if (pitch_deg) *pitch_deg = std::atan(tan_h - y * 2.0f * tan_h) / kDeg;
}
// The angle (deg) between the view axis and the direction of a normalized frame point.
inline float OffAxisDeg(float x, float y, float tan_w, float tan_h) {
  const float tx = x * 2.0f * tan_w - tan_w, ty = tan_h - y * 2.0f * tan_h;
  return std::atan(std::sqrt(tx * tx + ty * ty)) / kDeg;
}

// debug.gta4.vr_hud_inset: "" = the menu rows; "old" = Legacy(0.75, 0, -0.08); "<width>,<down>[,<right>]" = custom deg.
enum Src : int { kSrcMenu = 0, kSrcOld = 1, kSrcProp = 2 };
inline int ParseLever(const char* text, Params* out) {
  if (!text || !text[0]) return kSrcMenu;
  if (std::strncmp(text, "old", 3) == 0) return kSrcOld;
  float v[3] = {0.0f, 0.0f, 0.0f};
  int n = 0;
  const char* s = text;
  while (n < 3 && *s) {
    char* e = nullptr;
    const float f = std::strtof(s, &e);
    if (e == s || !std::isfinite(f)) break;
    v[n++] = f;
    s = e;
    while (*s == ',' || *s == ' ') ++s;
  }
  if (n < 2 || !(v[0] >= 0.0f && v[0] <= 150.0f) || !(v[1] >= -60.0f && v[1] <= 60.0f) ||
      !(v[2] >= -60.0f && v[2] <= 60.0f))
    return kSrcMenu;
  if (out) *out = Params{v[0], v[1], v[2]};
  return kSrcProp;
}
inline const char* SrcName(int s) { return s == kSrcOld ? "OLD" : s == kSrcProp ? "PROP" : "MENU"; }

// The one line on a change (GTA4Menu): the rect and its corner directions.
inline int FormatLine(char* out, size_t n, int src, const Params& p, const Rect& r, float fit, float tan_w, float tan_h) {
  float yl = 0, yr = 0, pt = 0, pb = 0;
  Angles(r.x0, r.y0, tan_w, tan_h, &yl, &pt);
  Angles(r.x1, r.y1, tan_w, tan_h, &yr, &pb);
  return std::snprintf(out, n,
                       "HUD inset: %s width %.0f deg down %.0f right %.0f -> x %.3f..%.3f y %.3f..%.3f = yaw %.1f..%.1f "
                       "pitch %.1f..%.1f deg, corners %.1f / %.1f deg off axis (fit %.2f)",
                       SrcName(src), p.width_deg, p.down_deg, p.right_deg, r.x0, r.x1, r.y0, r.y1, yl, yr, pt, pb,
                       OffAxisDeg(r.x0, r.y0, tan_w, tan_h), OffAxisDeg(r.x1, r.y1, tan_w, tan_h), fit);
}

}  // namespace quest_hud_inset
