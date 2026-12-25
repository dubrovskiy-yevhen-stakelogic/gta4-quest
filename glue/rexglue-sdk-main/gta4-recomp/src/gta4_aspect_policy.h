#pragma once

#include <atomic>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace gta4::aspect {
inline constexpr double kReferenceAspect = 16.0 / 9.0;
struct Ratio {
  uint32_t x = 0, y = 0;
};
struct Extent {
  uint32_t width = 0, height = 0;
  constexpr bool valid() const noexcept { return width && height; }
  constexpr double aspect() const noexcept {
    return valid() ? double(width) / height : kReferenceAspect;
  }
  bool operator==(const Extent&) const = default;
};
struct Preset {
  std::string_view value, label;
  Ratio ratio;
};
inline constexpr std::array kPresets = {
    Preset{"auto", "Display", {0, 0}},  Preset{"16:9", "Original 16:9", {16, 9}},
    Preset{"16:10", "16:10", {16, 10}}, Preset{"3:2", "3:2", {3, 2}},
    Preset{"4:3", "4:3", {4, 3}},       Preset{"5:4", "5:4", {5, 4}},
    Preset{"21:9", "21:9", {21, 9}},    Preset{"43:18", "43:18 (3440 x 1440)", {43, 18}},
    Preset{"32:9", "32:9", {32, 9}},    Preset{"32:10", "32:10", {32, 10}},
};
constexpr std::string_view CanonicalPreset(std::string_view value) noexcept {
  return value == "original" ? "16:9" : value;
}
constexpr std::optional<Ratio> ParseRatio(std::string_view value) noexcept {
  value = CanonicalPreset(value);
  for (const auto& preset : kPresets)
    if (preset.value == value)
      return preset.ratio;
  return std::nullopt;
}
// Cross-products retain the selected shape without floating-point fit decisions.
constexpr Extent Fit(Extent bounds, Ratio ratio) noexcept {
  if (!bounds.valid() || !ratio.x || !ratio.y)
    return bounds;
  if (uint64_t(bounds.width) * ratio.y > uint64_t(bounds.height) * ratio.x)
    return {std::max(1u, uint32_t(uint64_t(bounds.height) * ratio.x / ratio.y)), bounds.height};
  return {bounds.width, std::max(1u, uint32_t(uint64_t(bounds.width) * ratio.y / ratio.x))};
}
constexpr Extent LimitExtent(Extent e, uint32_t maximum) noexcept {
  if (!e.valid() || !maximum)
    return {};
  return e.width <= maximum && e.height <= maximum ? e
                                                   : Fit({maximum, maximum}, {e.width, e.height});
}
constexpr Extent SelectExtent(Extent budget, std::string_view mode, Extent drawable) noexcept {
  const auto ratio = ParseRatio(mode);
  if (!ratio)
    return budget;
  return Fit(budget, ratio->x           ? *ratio
                     : drawable.valid() ? Ratio{drawable.width, drawable.height}
                                        : Ratio{budget.width, budget.height});
}
struct Point {
  double x = 0, y = 0;
};
struct Rect {
  double left = 0, top = 0, right = 0, bottom = 0;
};
struct Transform {
  double sx = 1, sy = 1, ox = 0, oy = 0;
  constexpr bool identity() const noexcept { return sx == 1 && sy == 1 && ox == 0 && oy == 0; }
  constexpr Point Map(Point p) const noexcept { return {p.x * sx + ox, p.y * sy + oy}; }
  constexpr Point Unmap(Point p) const noexcept { return {(p.x - ox) / sx, (p.y - oy) / sy}; }
  constexpr Rect Map(Rect r) const noexcept {
    return {r.left * sx + ox, r.top * sy + oy, r.right * sx + ox, r.bottom * sy + oy};
  }
  constexpr Transform Pixels(Extent e) const noexcept {
    return {sx, sy, ox * e.width, oy * e.height};
  }
};
// The VR HUD inset. The frame's corners lie outside what the headset lenses
// show, so the whole HUD is mapped into the rectangle both eyes see (normalized
// frame coordinates, set from the eye FOVs and the VR menu HUD SIZE); x1 <= x0
// = off.
inline std::atomic<float> g_vr_hud_rect[4] = {0.0f, 0.0f, 0.0f, 0.0f};
// VR-HUD3 C (quest/xr/xr_theater_logic.h HudInsetSuspended): the RDR1 theater shows the whole frame flat (pause menu
// / loading screen / cutscene SCREEN): no inset then - the composition spans the frame as on a console.
inline std::atomic<bool> g_vr_hud_inset_off{false};
// VR-FIXW P.5: debug.gta4.vr_hud_inset=old - the layout as it was (fit to the frame's aspect, not the inset's), for
// the A/B against the RDR1 box.
inline std::atomic<bool> g_vr_hud_legacy_fit{false};
// The live inset as w / h of the frame (false = no inset: theater, FULL FRAME, not known yet, too small).
inline bool VrHudInsetSize(double* w, double* h) noexcept {
  if (g_vr_hud_inset_off.load(std::memory_order_relaxed)) return false;
  const double x0 = g_vr_hud_rect[0].load(std::memory_order_relaxed);
  const double y0 = g_vr_hud_rect[1].load(std::memory_order_relaxed);
  const double x1 = g_vr_hud_rect[2].load(std::memory_order_relaxed);
  const double y1 = g_vr_hud_rect[3].load(std::memory_order_relaxed);
  if (!(x1 > x0 + 0.1 && y1 > y0 + 0.1)) return false;
  if (w) *w = x1 - x0;
  if (h) *h = y1 - y0;
  return true;
}
inline Transform VrHudInset(Transform t) noexcept {
  if (g_vr_hud_inset_off.load(std::memory_order_relaxed)) return t;
  const double x0 = g_vr_hud_rect[0].load(std::memory_order_relaxed);
  const double y0 = g_vr_hud_rect[1].load(std::memory_order_relaxed);
  const double x1 = g_vr_hud_rect[2].load(std::memory_order_relaxed);
  const double y1 = g_vr_hud_rect[3].load(std::memory_order_relaxed);
  if (!(x1 > x0 + 0.1 && y1 > y0 + 0.1)) return t;
  const double w = x1 - x0, h = y1 - y0;
  return {t.sx * w, t.sy * h, t.ox * w + x0, t.oy * h + y0};
}
inline Transform Layout(Extent output, Point anchor = {0.5, 0.5}) noexcept {
  if (!output.valid())
    return {};
  double aspect = output.aspect();
  // VR-FIXW P.5: the composition is fitted to the INSET's own shape (its pixel aspect), not the frame's: a 16:9 inset
  // (quest_hud_inset.h, RDR1's HEAD HUD) maps the 16:9 HUD 1:1 with square pixels, nothing pinned to edges. (Before:
  // the frame's 0.968 fitted the HUD to the inset width and pinned top / bottom anchors to the inset edges, and the
  // inset's own shape squeezed it.)
  double inset_w = 0.0, inset_h = 0.0;
  if (!g_vr_hud_legacy_fit.load(std::memory_order_relaxed) && VrHudInsetSize(&inset_w, &inset_h))
    aspect *= inset_w / inset_h;
  if (std::abs(aspect - kReferenceAspect) < 1e-7)
    return VrHudInset({});
  const double sx = std::min(1.0, kReferenceAspect / aspect);
  const double sy = std::min(1.0, aspect / kReferenceAspect);
  return VrHudInset({sx, sy, (1 - sx) * anchor.x, (1 - sy) * anchor.y});
}
// frontend_360.dat: TOP_position_of_top_line. The row origin is authored
// relative to this fixed menu boundary, not relative to the top of the display.
inline constexpr double kDefaultMenuDividerY = 0.192;
inline Transform MenuBodyLayout(Extent output, double divider_y = kDefaultMenuDividerY) noexcept {
  if (!std::isfinite(divider_y) || divider_y <= 0 || divider_y >= 1)
    divider_y = kDefaultMenuDividerY;
  return Layout(output, {0.5, divider_y});
}
// quest/xr/quest_hud.h: VR menu HUD MODE = RDR1 lays the whole radar composition out into a capture box of the eye
// frame (normalized, y down; the XR thread copies it onto the wrist / car quad). g_vr_radar_on / box / margin are set
// from quest_hud on Android (gta4_aspect_hooks.cpp VrRadarActive); g_vr_radar_authored = the live HUD_RADAR rectangle
// of the last radar pass (viewport + 664).
inline std::atomic<bool> g_vr_radar_on{false};
inline std::atomic<float> g_vr_radar_box[4] = {0.0f, 0.0f, 0.0f, 0.0f};
inline std::atomic<float> g_vr_radar_margin{0.12f};
inline std::atomic<float> g_vr_radar_authored[4] = {0.0f, 0.0f, 0.0f, 0.0f};
// The transform that puts the authored radar rectangle `authored` (the 16:9-referenced normalized HUD space every
// Layout() maps from) into `box` (normalized frame coordinates of a frame of aspect W / H), shrunk by `margin` x the box
// side on every side, centred, square pixels kept (sx / sy = (16 / 9) / aspect as Layout() keeps them).
inline std::optional<Transform> VrRadarFit(Rect authored, double aspect, Rect box, double margin) noexcept {
  const auto finite = [](Rect r) {
    return std::isfinite(r.left) && std::isfinite(r.top) && std::isfinite(r.right) && std::isfinite(r.bottom);
  };
  if (!finite(authored) || !finite(box) || !std::isfinite(aspect) || aspect <= 0.0 || !std::isfinite(margin) ||
      authored.right <= authored.left || authored.bottom <= authored.top || box.right <= box.left ||
      box.bottom <= box.top)
    return std::nullopt;
  margin = std::clamp(margin, 0.0, 0.4);
  // Work in frame-height units: a normalized x of the frame is `aspect` units wide, of the authored space 16/9.
  const double bw = (box.right - box.left) * aspect, bh = box.bottom - box.top;
  const double side = std::min(bw, bh);
  const double inner_w = bw - 2.0 * margin * side, inner_h = bh - 2.0 * margin * side;
  const double aw = (authored.right - authored.left) * kReferenceAspect, ah = authored.bottom - authored.top;
  if (inner_w <= 0.0 || inner_h <= 0.0 || aw <= 0.0 || ah <= 0.0) return std::nullopt;
  const double k = std::min(inner_w / aw, inner_h / ah);
  Transform t;
  t.sy = k;
  t.sx = k * kReferenceAspect / aspect;
  const double cx = 0.5 * (box.left + box.right), cy = 0.5 * (box.top + box.bottom);
  t.ox = cx - 0.5 * (authored.left + authored.right) * t.sx;
  t.oy = cy - 0.5 * (authored.top + authored.bottom) * t.sy;
  return t;
}
inline std::optional<Transform> VrRadarLayout(Extent output) noexcept {
  if (!g_vr_radar_on.load(std::memory_order_relaxed) || !output.valid()) return std::nullopt;
  const Rect box{g_vr_radar_box[0].load(std::memory_order_relaxed), g_vr_radar_box[1].load(std::memory_order_relaxed),
                 g_vr_radar_box[2].load(std::memory_order_relaxed), g_vr_radar_box[3].load(std::memory_order_relaxed)};
  const Rect authored{g_vr_radar_authored[0].load(std::memory_order_relaxed),
                      g_vr_radar_authored[1].load(std::memory_order_relaxed),
                      g_vr_radar_authored[2].load(std::memory_order_relaxed),
                      g_vr_radar_authored[3].load(std::memory_order_relaxed)};
  return VrRadarFit(authored, output.aspect(), box, g_vr_radar_margin.load(std::memory_order_relaxed));
}
// The radar is authored as one bottom-left-anchored composition. Its map, blips,
// GPS route and other section geometry must all use this same transform even
// when a section is emitted outside the enclosing HUD_RADAR widget call.
// (C7: HUD MODE RDR1 puts it into the capture box instead.)
inline Transform RadarLayout(Extent output) noexcept {
  if (const auto vr = VrRadarLayout(output)) return *vr;
  return Layout(output, {0.0, 1.0});
}
// Move the complete authored radar composition vertically. The original
// bottom margin becomes its top margin; X, scale and relative layer geometry
// remain unchanged. Insets are normalized to the displayed guest rectangle.
inline Transform TopLeftRadarViewport(Rect authored, double safe_top = 0.0,
                                     double safe_bottom = 1.0, Transform transform = {}) noexcept {
  if (!std::isfinite(authored.left) || !std::isfinite(authored.top) ||
      !std::isfinite(authored.right) || !std::isfinite(authored.bottom) ||
      authored.right <= authored.left || authored.bottom <= authored.top ||
      !std::isfinite(safe_top) || !std::isfinite(safe_bottom)) return transform;
  safe_top = std::clamp(safe_top, 0.0, 1.0);
  safe_bottom = std::clamp(safe_bottom, safe_top, 1.0);
  const auto bounds = transform.Map(authored);
  const double height = bounds.bottom - bounds.top;
  const double available = safe_bottom - safe_top;
  if (height > available || height <= 0.0) return transform;
  const double margin = std::clamp(1.0 - bounds.bottom, 0.0, available - height);
  transform.oy += safe_top + margin - bounds.top;
  return transform;
}
inline Transform TopLeftRadarLayout(Extent output, Rect authored,
                                    double safe_top = 0.0, double safe_bottom = 1.0) noexcept {
  return output.valid() ? TopLeftRadarViewport(authored, safe_top, safe_bottom, RadarLayout(output)) :
                         Transform{};
}
// A touch tutorial sits beside the relocated radar. Keep native font size and
// wrap within the available space; controls (including an outgoing layout)
// are obstacles in displayed, normalized guest coordinates.
inline std::optional<Rect> TouchHelpArea(Rect radar, Rect safe, Point origin,
                                        double width, Extent output,
                                        std::span<const Rect> obstacles = {}) noexcept {
  const auto valid = [](Rect r) {
    return std::isfinite(r.left) && std::isfinite(r.top) &&
           std::isfinite(r.right) && std::isfinite(r.bottom) &&
           r.right > r.left && r.bottom > r.top;
  };
  if (!output.valid() || !valid(radar) || !valid(safe) ||
      !std::isfinite(origin.y) || !std::isfinite(width) || width <= 0.0) return {};
  const double pixels = std::min(output.width, output.height) * 0.016;
  const double gx = pixels / output.width, gy = pixels / output.height;
  const double left = std::max(safe.left + gx, radar.right + gx);
  // Lower the tutorial slightly beside the radar, scaling with the short edge.
  const double drop = std::min(output.width, output.height) * 0.05 / output.height;
  const double top = std::max(safe.top + gy, origin.y) + drop;
  const double height = std::max(radar.bottom - radar.top, gy * 8.0);
  std::optional<Rect> best;
  const auto consider = [&](double x, double y) {
    if (y > radar.bottom || y + height > safe.bottom - gy) return;
    Rect area{x, y, std::min(x + width, safe.right - gx), y + height};
    for (const auto& obstacle : obstacles) {
      if (!valid(obstacle) || obstacle.bottom + gy <= area.top ||
          obstacle.top - gy >= area.bottom || obstacle.right + gx <= area.left) continue;
      area.right = std::min(area.right, obstacle.left - gx);
    }
    if (valid(area) && (!best || area.right - area.left > best->right - best->left + 1e-7))
      best = area;
  };
  consider(left, top);
  // Prefer the chosen top line when it still has a readable column, instead
  // of chasing a slightly wider space farther into the gameplay view.
  if (best && best->right - best->left >= width * 0.7) return best;
  // A mirrored/custom utility row can occupy the preferred start. Try below
  // it while remaining alongside the radar, then the gaps to its right.
  for (const auto& obstacle : obstacles)
    if (valid(obstacle)) consider(left, std::max(top, obstacle.bottom + gy));
  for (const auto& obstacle : obstacles)
    if (valid(obstacle)) consider(std::max(left, obstacle.right + gx), top);
  return best;
}
inline double ExpandVerticalFov(double authored_degrees, double aspect) noexcept {
  if (!std::isfinite(authored_degrees) || !std::isfinite(aspect) || authored_degrees <= 0 ||
      authored_degrees >= 179 || aspect <= 0)
    return authored_degrees;
  if (aspect >= kReferenceAspect - 1e-7)
    return authored_degrees;
  constexpr double radians = 3.14159265358979323846 / 180.0;
  return 2.0 * std::atan(std::tan(authored_degrees * radians * 0.5) * kReferenceAspect / aspect) /
         radians;
}
// Verified CViewport owners. Its grcViewport member begins at owner + 16.
// Deliberately exclude the generic 3D scene, radar, HTML, reflection and shadow views.
constexpr bool ScreenCameraOwner(uint32_t vtable) noexcept {
  return vtable == 0x820B9284 || vtable == 0x820212F4 || vtable == 0x820BCB40;
}
constexpr bool PhoneCameraOwner(uint32_t vtable) noexcept {
  return vtable == 0x820B95F0;
}
constexpr bool PrimaryUiOwner(uint32_t vtable) noexcept {
  return vtable == 0x820B92C4;
}
inline double EdgeAnchor(double position) noexcept {
  return position < 1.0 / 3.0 ? 0.0 : position > 2.0 / 3.0 ? 1.0 : 0.5;
}
// Selected once from a component's authored origin, never per vertex or per glyph.
inline Point ComponentAnchor(Point position) noexcept {
  return {EdgeAnchor(position.x), EdgeAnchor(position.y)};
}
inline Transform CoveringBackground(Transform t, Rect r) noexcept {
  if (r.left <= 0 && r.right >= 1) {
    t.sx = 1;
    t.ox = 0;
  }
  if (r.top <= 0 && r.bottom >= 1) {
    t.sy = 1;
    t.oy = 0;
  }
  return t;
}
constexpr bool IsLoadingArt(uint32_t caller) noexcept {
  return caller == 0x821440C0;
}
// Post-projection UI mapping for the independently rendered phone. All four rows
// include the homogeneous term; the retail rebuild updates inverse/frustum data next.
inline void TransformProjection(std::array<float, 16>& matrix, Transform t) noexcept {
  const double bx = 2 * t.ox + t.sx - 1;
  const double by = 1 - t.sy - 2 * t.oy;
  for (unsigned row = 0; row < 4; ++row) {
    const auto i = row * 4;
    matrix[i] = float(matrix[i] * t.sx + matrix[i + 3] * bx);
    matrix[i + 1] = float(matrix[i + 1] * t.sy + matrix[i + 3] * by);
  }
}
// Font records own these values, so delayed playback needs no ambient layout flag.
// Kerning at +56 is multiplied by the width later; do not scale it a second time.
inline constexpr std::array<uint32_t, 4> kFontScaledOffsets = {4, 8, 12, 64};
inline double FontScale(uint32_t offset, Transform t) noexcept {
  return offset == 8 ? t.sy : t.sx;
}
// Constructors publish an instance sequence in the high bits. Both the common
// Append helper and the frontend's inline Append subsequently change only the
// command-size bits 0x0003FF80 (generated sub_8229D8A8 / sub_82146790).
constexpr uint32_t StableDcToken(uint32_t token) noexcept {
  return token & 0xFFFC007Fu;
}
struct DcIdentity {
  uint32_t address = 0, token = 0, vtable = 0;
  bool operator==(const DcIdentity&) const = default;
};
constexpr bool HasUiDrawExecutor(uint32_t vtable) noexcept {
  switch (vtable) {
    case 0x820013A8:
    case 0x820013C4:
    case 0x820013E0:
    case 0x820013FC:
    case 0x82001434:
    case 0x82001450:
    case 0x8200146C:
    case 0x820014A4:
    case 0x820014C0:
    case 0x820014DC:
      return true;
    default:
      return false;
  }
}
}  // namespace gta4::aspect
