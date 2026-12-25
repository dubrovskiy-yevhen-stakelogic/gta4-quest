// VR FONT.
//
// Smooth fonts for the VR menu instead of a 5x7 bitmap font, and for the ammo counter the font of the Vice City and
// Syphon Filter 2 VR ports. Pure, std only (host tests quest/xr/tests/xr_menu_tests.cpp). Glyphs are compiled in
// (quest_font_data.h, baked by quest/xr/fonts/bake_vr_fonts.py):
//
//  * Body / Small - the menu rows / breadcrumb, detail, footer, FPS counter: Open Sans Condensed SemiBold (SIL OFL 1.1),
//                   FreeType-rasterized at the exact pixel size (no scaling at run time).
//  * Heading      - the menu header title: Vice City FONT_HEADING (the face of the VC / SF2 VR ports' ammo counters).
//  * DrawAmmo - the VrAmmoCounter of the Syphon Filter 2 VR port (tools/sf2game/vr_ammo_counter.h) as is: its 384x32
//                   atlas, a 32x32 cell drawn `advance` = .022/.030 of the height wide, text centred on the pose, a
//                   black shadow 1/15 of the height right + down under the coloured pass.
//
// Coverage is blended "over" in LINEAR light into premultiplied sRGB-encoded RGBA8 (the overlay swapchains' format), so
// anti-aliased edges keep their weight (no dark fringes on the transparent ammo quad).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include "quest_font_data.h"

namespace quest_font {

using Font = quest_font_data::FontRec;
inline const Font& Body() { return quest_font_data::kBody; }
inline const Font& Small() { return quest_font_data::kSmall; }
inline const Font& Heading() { return quest_font_data::kHeading; }

struct Rgb {
  uint8_t r, g, b;
};

// sRGB <-> linear tables (encode: 4096 steps of linear light)
struct Lut {
  float dec[256];
  uint8_t enc[4097];
  Lut() {
    for (int i = 0; i < 256; ++i) {
      const float c = float(i) / 255.0f;
      dec[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    for (int i = 0; i <= 4096; ++i) {
      const float l = float(i) / 4096.0f;
      const float e = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
      enc[i] = uint8_t(std::lround(std::clamp(e, 0.0f, 1.0f) * 255.0f));
    }
  }
};
inline const Lut& L() {
  static const Lut lut;
  return lut;
}

// Premultiplied sRGB-encoded `dst` with the opaque colour `c` over it at coverage cov (0..255), in linear light.
inline uint32_t Over(uint32_t dst, Rgb c, int cov) {
  if (cov <= 0) return dst;
  if (cov >= 255) return uint32_t(c.r) | uint32_t(c.g) << 8 | uint32_t(c.b) << 16 | 0xff000000u;
  const Lut& l = L();
  const float k = float(cov) / 255.0f, keep = 1.0f - k;
  const uint8_t src[3] = {c.r, c.g, c.b};
  uint32_t out = 0;
  for (int ch = 0; ch < 3; ++ch) {
    const float lin = l.dec[src[ch]] * k + l.dec[(dst >> (8 * ch)) & 255u] * keep;
    out |= uint32_t(l.enc[std::clamp(int(lin * 4096.0f + 0.5f), 0, 4096)]) << (8 * ch);
  }
  const uint32_t a = uint32_t(std::lround(float(cov) + float(dst >> 24) * keep));
  return out | std::min(a, 255u) << 24;
}

inline const quest_font_data::GlyphRec* GlyphOf(const Font& f, char ch) {
  const int i = int(static_cast<unsigned char>(ch)) - quest_font_data::kFirst;
  if (i < 0 || i >= quest_font_data::kCount) return nullptr;
  return &f.glyphs[i];
}
// A printable character the font draws (space included).
inline bool HasGlyph(const Font& f, char ch) {
  const auto* g = GlyphOf(f, ch);
  return g && (ch == ' ' || (g->w > 0 && g->h > 0));
}
// Pen advance of `s` in px (rounded), the width a right-aligned string takes.
inline int TextWidth(const Font& f, const std::string& s) {
  int adv16 = 0;
  for (char ch : s) {
    const auto* g = GlyphOf(f, ch);
    adv16 += g ? g->adv16 : GlyphOf(f, '?')->adv16;
  }
  return (adv16 + 8) / 16;
}
// The longest prefix of `s` that fits `width` px; a cut string ends in "..." (inside the width).
inline std::string Fit(const Font& f, const std::string& s, int width) {
  if (TextWidth(f, s) <= width) return s;
  const int dots = TextWidth(f, "...");
  std::string out = s;
  while (!out.empty() && TextWidth(f, out) + dots > width) out.pop_back();
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out.empty() ? std::string() : out + "...";
}

// Draws `s` with the pen starting at x on the `baseline` into a w x h premultiplied RGBA8 buffer (clipped).
// Returns the pen's end x.
inline int DrawText(uint32_t* rgba, int w, int h, const Font& f, int x, int baseline, const std::string& s, Rgb c) {
  int pen16 = x * 16;
  for (char ch : s) {
    const quest_font_data::GlyphRec* g = GlyphOf(f, ch);
    if (!g) g = GlyphOf(f, '?');
    const int gx = (pen16 + 8) / 16 + g->left, gy = baseline + g->top;
    for (int yy = 0; yy < g->h; ++yy) {
      const int py = gy + yy;
      if (py < 0 || py >= h) continue;
      for (int xx = 0; xx < g->w; ++xx) {
        const int px = gx + xx;
        if (px < 0 || px >= w) continue;
        const uint32_t i = uint32_t(yy * g->w + xx);
        const int v = (f.bits[g->off + i / 2] >> ((i & 1) * 4)) & 15;
        if (v) rgba[size_t(py) * size_t(w) + size_t(px)] = Over(rgba[size_t(py) * size_t(w) + size_t(px)], c, v * 17);
      }
    }
    pen16 += g->adv16;
  }
  return (pen16 + 8) / 16;
}

// ---- ammo (SF2 VrAmmoCounter, ported as is) -------------------------------------------------------------------------
inline int AmmoCell(char ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch == '-' ? 10 : ch == '/' ? 11 : -1; }
// SF2: advance = .022 / .030 of the cell height (the 32x32 cell is squeezed into it), shadow 2 mm at 30 mm = 1/15.
inline float AmmoAdvance(int cell_h) { return float(cell_h) * 0.022f / 0.030f; }
inline int AmmoShadow(int cell_h) { return std::max(1, int(std::lround(float(cell_h) * 0.002f / 0.030f))); }

// One cell of the atlas, `cell_h` px tall and AmmoAdvance(cell_h) wide (box filter across the squeeze, as GL_LINEAR
// sampling of a minified quad would blur it), its left edge at x0 (float px), top at y0.
inline void DrawAmmoCell(uint32_t* rgba, int w, int h, int cell, float x0, int y0, int cell_h, Rgb c) {
  using namespace quest_font_data;
  const float adv = AmmoAdvance(cell_h);
  const float kx = float(kAmmoCell) / adv, ky = float(kAmmoCell) / float(cell_h);
  const int px0 = int(std::floor(x0)), px1 = int(std::ceil(x0 + adv));
  for (int py = y0; py < y0 + cell_h; ++py) {
    if (py < 0 || py >= h) continue;
    for (int px = px0; px < px1; ++px) {
      if (px < 0 || px >= w) continue;
      // the destination pixel's footprint in the cell's source pixels: [sx0, sx1) x [sy0, sy1)
      const float sx0 = std::max(0.0f, (float(px) - x0) * kx);
      const float sx1 = std::min(float(kAmmoCell), (float(px) + 1.0f - x0) * kx);
      const float sy0 = float(py - y0) * ky, sy1 = std::min(float(kAmmoCell), sy0 + ky);
      if (sx1 <= sx0 || sy1 <= sy0) continue;
      float sum = 0.0f, area = 0.0f;
      for (int sy = int(sy0); sy < int(std::ceil(sy1)); ++sy) {
        const float wy = std::min(sy1, float(sy + 1)) - std::max(sy0, float(sy));
        for (int sx = int(sx0); sx < int(std::ceil(sx1)); ++sx) {
          const float wx = std::min(sx1, float(sx + 1)) - std::max(sx0, float(sx));
          const float wgt = wx * wy;
          sum += wgt * float(kAmmo[size_t(sy) * kAmmoW + size_t(cell * kAmmoCell + sx)]);
          area += wgt;
        }
      }
      const int cov = area > 0.0f ? int(std::lround(sum / area)) : 0;
      uint32_t& dst = rgba[size_t(py) * size_t(w) + size_t(px)];
      if (cov >= 8) dst = Over(dst, c, cov);  // SF2's shader discards a < .03
    }
  }
}

// The ammo text centred in a w x h buffer: the black shadow pass first, then the coloured pass (SF2 order).
inline void DrawAmmo(uint32_t* rgba, int w, int h, const std::string& text, int cell_h, Rgb c) {
  const float adv = AmmoAdvance(cell_h);
  const int sh = AmmoShadow(cell_h);
  const float x0 = (float(w) - adv * float(text.size()) - float(sh)) * 0.5f;
  const int y0 = (h - cell_h - sh) / 2;
  for (int shadow = 1; shadow >= 0; --shadow)
    for (size_t i = 0; i < text.size(); ++i) {
      const int cell = AmmoCell(text[i]);
      if (cell < 0) continue;
      DrawAmmoCell(rgba, w, h, cell, x0 + adv * float(i) + float(shadow * sh), y0 + shadow * sh, cell_h,
                   shadow ? Rgb{0, 0, 0} : c);
    }
}

}  // namespace quest_font
