#pragma once
// VR menu, HOLSTERS page: a human figure with the five weapon places, so the page can be used without reading
// it. Two views side by side: from behind (hips, left / right back) and from the front like a mirror (hips, left chest):
// the player's right is on the picture's right in both. Each place has a round marker with a drawn weapon of the class
// that hangs there (empty = a hollow ring); the place of the selected row is large and bright. Pure (std +
// quest_font.h's blending), drawn into the panel's premultiplied sRGB pixels.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include "quest_font.h"

namespace quest_holster_figure {

constexpr int kZones = 5;  // gta4_vr_holsters_layout.h enum Place: right hip, left hip, left chest, left back, right back
struct Figure {
  bool on = false;
  int selected = -1;  // the place of the selected row
  bool off = false;   // HOLSTERS OFF: everything dim
  std::array<int, kZones> cls{{-1, -1, -1, -1, -1}};  // enum Socket, -1 = empty
  std::array<bool, kZones> owned{{true, true, true, true, true}};
  bool operator==(const Figure&) const = default;
};

using quest_font::Rgb;
struct Canvas {
  uint32_t* rgba;
  int w, h;
  void Put(int x, int y, Rgb c, float cov) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    uint32_t& p = rgba[size_t(y) * size_t(w) + size_t(x)];
    p = quest_font::Over(p, c, int(std::lround(std::clamp(cov, 0.f, 1.f) * 255.f)));
  }
};

// ---- shapes: signed distances (negative inside) ----
// a -> b with half thickness ra -> rb; round = round ends, else cut flat; cut = taken out of what is drawn before it
struct Bar {
  float ax, ay, bx, by, ra, rb;
  bool round = false, cut = false;
};
inline float Distance(const Bar& s, float x, float y) {
  const float dx = s.bx - s.ax, dy = s.by - s.ay, len2 = dx * dx + dy * dy, px = x - s.ax, py = y - s.ay;
  const float t = len2 > 0.f ? std::clamp((px * dx + py * dy) / len2, 0.f, 1.f) : 0.f, r = s.ra + (s.rb - s.ra) * t;
  if (s.round || len2 <= 0.f) return std::hypot(px - t * dx, py - t * dy) - r;
  const float len = std::sqrt(len2), along = (px * dx + py * dy) / len, across = std::fabs(px * dy - py * dx) / len;
  const float ox = std::fabs(along - len * .5f) - len * .5f, oy = across - r;
  return ox > 0.f && oy > 0.f ? std::hypot(ox, oy) : std::max(ox, oy);
}

// ---- weapon icons, one per class (enum Socket), in a square of -1..1, y down, the muzzle to the right ----
inline const std::vector<Bar>& Icon(int cls) {
  static const std::vector<Bar> icons[8] = {
      // MELEE: a baseball bat
      {{-.72f, .62f, -.20f, .17f, .075f, .085f, true}, {-.20f, .17f, .40f, -.34f, .085f, .20f, true},
       {.40f, -.34f, .66f, -.56f, .20f, .21f, true}, {-.78f, .55f, -.67f, .69f, .07f, .07f, true}},
      // HANDGUN
      {{-.74f, -.34f, .80f, -.34f, .19f, .19f}, {-.66f, -.12f, .52f, -.12f, .09f, .09f}, {-.42f, -.10f, -.62f, .68f, .20f, .22f},
       {-.24f, .22f, .14f, .22f, .05f, .05f}, {.12f, .26f, .16f, -.08f, .05f, .05f}, {.68f, -.52f, .68f, -.62f, .05f, .05f},
       {.02f, -.39f, .36f, -.39f, .05f, .05f, false, true}},
      // THROWN: a hand grenade
      {{0, .16f, 0, .34f, .50f, .46f, true}, {-.20f, -.42f, .16f, -.42f, .15f, .15f}, {.04f, -.62f, .40f, -.52f, .08f, .08f},
       {.38f, -.56f, .66f, .10f, .08f, .07f}, {-.42f, -.62f, -.42f, -.62f, .22f, .22f, true}, {-.42f, -.62f, -.42f, -.62f, .12f, .12f, true, true},
       {-.6f, .08f, .47f, .08f, .035f, .035f, false, true}, {-.6f, .40f, .6f, .40f, .035f, .035f, false, true},
       {-.17f, -.24f, -.17f, .9f, .035f, .035f, false, true}, {.17f, -.24f, .17f, .9f, .035f, .035f, false, true}},
      // SMG: a short body, a long magazine in the grip, a folded stock
      {{-.50f, -.22f, .48f, -.22f, .20f, .20f}, {.46f, -.22f, .86f, -.22f, .07f, .07f}, {-.06f, -.06f, -.06f, .34f, .16f, .16f},
       {-.06f, .30f, -.06f, .86f, .10f, .10f}, {.12f, .20f, .36f, .20f, .045f, .045f}, {.34f, .23f, .34f, -.06f, .045f, .045f},
       {-.94f, -.30f, -.48f, -.30f, .05f, .05f}, {-.92f, -.34f, -.92f, .16f, .055f, .055f}, {.30f, -.40f, .30f, -.52f, .05f, .05f}},
      // SNIPER: a long thin barrel, a big telescope, a bipod
      {{-.10f, .02f, 1.f, .02f, .045f, .04f}, {-.44f, .04f, .18f, .04f, .10f, .10f}, {-1.f, .20f, -.42f, .07f, .16f, .09f},
       {-.36f, -.26f, .22f, -.26f, .08f, .08f}, {.18f, -.26f, .40f, -.26f, .10f, .15f}, {-.52f, -.26f, -.34f, -.26f, .13f, .10f},
       {-.24f, -.20f, -.24f, .0f, .05f, .05f}, {.08f, -.20f, .08f, .0f, .05f, .05f}, {-.34f, .10f, -.44f, .42f, .08f, .08f},
       {.66f, .04f, .52f, .52f, .04f, .04f}, {.66f, .04f, .82f, .52f, .04f, .04f}},
      // RIFLE: a curved magazine, a front sight
      {{.10f, -.14f, 1.f, -.14f, .045f, .045f}, {.12f, -.16f, .58f, -.16f, .11f, .10f}, {-.44f, -.12f, .16f, -.12f, .14f, .14f},
       {-1.f, .10f, -.42f, -.08f, .16f, .10f}, {.02f, .0f, .08f, .30f, .11f, .11f, true}, {.08f, .30f, .26f, .54f, .11f, .10f, true},
       {-.28f, .0f, -.40f, .38f, .085f, .085f}, {.88f, -.14f, .88f, -.36f, .04f, .04f}, {-.18f, .10f, -.02f, .10f, .035f, .035f}},
      // SHOTGUN: a long barrel over the tube, the pump
      {{-.20f, -.14f, 1.f, -.14f, .06f, .06f}, {-.16f, .02f, .84f, .02f, .055f, .055f}, {.22f, .02f, .62f, .02f, .13f, .13f},
       {-.50f, -.05f, -.12f, -.05f, .15f, .15f}, {-1.f, .30f, -.46f, .0f, .16f, .10f}, {-.44f, .04f, -.52f, .16f, .10f, .10f},
       {.96f, -.18f, .96f, -.26f, .035f, .035f}},
      // HEAVY: a rocket launcher
      {{-.80f, .0f, .46f, .0f, .085f, .085f}, {-1.f, .0f, -.76f, .0f, .19f, .09f}, {-.34f, .0f, .12f, .0f, .13f, .13f},
       {.46f, .0f, .64f, .0f, .09f, .23f}, {.62f, .0f, 1.f, .0f, .23f, .02f}, {-.04f, .10f, -.12f, .50f, .08f, .08f},
       {-.42f, .10f, -.46f, .42f, .07f, .07f}, {.02f, -.10f, .02f, -.36f, .05f, .05f}, {-.10f, -.36f, .14f, -.36f, .06f, .06f}}};
  static const std::vector<Bar> none;
  return cls >= 0 && cls < 8 ? icons[cls] : none;
}
inline void DrawIcon(Canvas& c, int cls, float cx, float cy, float half, Rgb colour) {
  const std::vector<Bar>& bars = Icon(cls);
  if (bars.empty()) return;
  const int r = int(half * 1.05f) + 2;
  for (int y = int(cy) - r; y <= int(cy) + r; ++y)
    for (int x = int(cx) - r; x <= int(cx) + r; ++x) {
      float d = 1e9f;
      for (const Bar& b : bars) {
        const float s = Distance(b, (float(x) - cx) / half, (float(y) - cy) / half);
        d = b.cut ? std::max(d, -s) : std::min(d, s);
      }
      c.Put(x, y, colour, .5f - d * half);
    }
}

// ---- the body: one outline for both views, x from the middle, y from the top of the head (px) ----
constexpr int kBodyHalf = 112, kBodyH = 520;
inline float BodyDistance(float x, float y) {
  x = std::fabs(x);  // (symmetric)
  static const Bar trunk[] = {{0, 82, 0, 104, 14, 16, true},      // neck
                              {0, 112, 44, 118, 22, 19, true},    // shoulders
                              {22, 128, 17, 218, 33, 25, true},   // chest to waist
                              {17, 218, 21, 262, 25, 30, true},   // waist to hips
                              {0, 130, 0, 262, 30, 30, true}};
  static const Bar leg[] = {{25, 272, 29, 380, 27, 18, true}, {29, 380, 31, 480, 18, 11, true}, {31, 496, 39, 503, 13, 11, true}};
  static const Bar arm[] = {{58, 122, 80, 208, 17, 13, true}, {80, 208, 92, 282, 13, 9.5f, true}, {93, 290, 94, 304, 11, 9, true}};
  const auto blend = [](float a, float b, float k) {  // a smooth union
    const float h = std::max(k - std::fabs(a - b), 0.f) / k;
    return std::min(a, b) - h * h * k * .25f;
  };
  // the head: an egg, the narrower end down
  const float hy = y - 42.f, half_w = 27.f - (hy > 0.f ? hy * .16f : 0.f);
  const float head = (std::hypot(x / half_w, hy / 34.f) - 1.f) * 28.f;
  float t = 1e9f, l = 1e9f, a = 1e9f;
  for (const Bar& b : trunk) t = blend(t, Distance(b, x, y), 14.f);
  for (const Bar& b : leg) l = blend(l, Distance(b, x, y), 10.f);
  for (const Bar& b : arm) a = blend(a, Distance(b, x, y), 6.f);
  return std::min(blend(blend(t, l, 12.f), a, 5.f), blend(head, t, 6.f));
}
inline const std::vector<float>& BodyField() {  // the distances once: [y + 4][x + kBodyHalf]
  static const std::vector<float> field = [] {
    std::vector<float> f;
    for (int y = -4; y < kBodyH; ++y)
      for (int x = -kBodyHalf; x <= kBodyHalf; ++x) f.push_back(BodyDistance(float(x), float(y)));
    return f;
  }();
  return field;
}
inline void Line(Canvas& c, float ox, float oy, std::initializer_list<Bar> bars, Rgb colour, float strength) {
  for (const Bar& b : bars) {
    const float r = std::max(b.ra, b.rb) + 1.5f;
    for (int y = int(oy + std::min(b.ay, b.by) - r); y <= int(oy + std::max(b.ay, b.by) + r); ++y)
      for (int x = int(ox + std::min(b.ax, b.bx) - r); x <= int(ox + std::max(b.ax, b.bx) + r); ++x)
        c.Put(x, y, colour, std::clamp(.5f - Distance(b, float(x) - ox, float(y) - oy), 0.f, 1.f) * strength);
  }
}
inline void DrawBody(Canvas& c, int cx, int top, bool back, bool off) {
  const Rgb fill = off ? Rgb{44, 50, 60} : Rgb{66, 80, 98}, edge = off ? Rgb{78, 86, 98} : Rgb{150, 176, 204},
            dark = off ? Rgb{30, 34, 42} : Rgb{36, 45, 58};
  const std::vector<float>& f = BodyField();
  size_t i = 0;
  for (int y = -4; y < kBodyH; ++y)
    for (int x = -kBodyHalf; x <= kBodyHalf; ++x, ++i) {
      const float d = f[i];
      if (d > 2.f) continue;
      c.Put(cx + x, top + y, edge, 1.5f - d);          // 1 px outside ..
      const bool hair = back ? y < 62 : y < 25 + x * x / 90;  // from behind the head is all hair
      c.Put(cx + x, top + y, hair ? dark : fill, -.5f - d);  // .. 1 px inside
    }
  const float ox = float(cx), oy = float(top);
  if (back) {
    Line(c, ox, oy, {{0, 130, 0, 240, 1.2f, 1.2f, true}}, edge, .45f);  // the spine
    Line(c, ox, oy, {{0, 286, 0, 300, 1.2f, 1.2f, true}}, edge, .45f);
  } else {
    Line(c, ox, oy, {{-10, 42, -10, 43, 3, 3, true}, {10, 42, 10, 43, 3, 3, true}, {-7, 60, 7, 60, 1.5f, 1.5f, true}}, dark, 1.f);  // the face
    Line(c, ox, oy, {{-15, 100, 0, 128, 1.4f, 1.4f, true}, {15, 100, 0, 128, 1.4f, 1.4f, true}, {0, 128, 0, 240, 1.2f, 1.2f, true}}, edge, .55f);  // an open collar
  }
  Line(c, ox, oy, {{-46, 246, 46, 246, 3.f, 3.f}}, dark, 1.f);  // the belt
}

// ---- the markers ----
struct Spot {
  int place;
  bool back;  // the view it is shown in (the hips: both)
  int x, y;   // from the middle / the top of the figure
};
constexpr std::array<Spot, 7> kSpots{{{0, true, 53, 262}, {1, true, -53, 262}, {3, true, -37, 146}, {4, true, 37, 146},
                                      {0, false, 53, 262}, {1, false, -53, 262}, {2, false, -29, 164}}};
constexpr float kMarkerR = 27.f, kMarkerSelectedR = 37.f;
inline void DrawMarker(Canvas& c, float cx, float cy, int cls, bool selected, bool owned, bool off) {
  const float r = selected ? kMarkerSelectedR : kMarkerR;
  const Rgb fill = selected ? (off ? Rgb{150, 132, 84} : Rgb{255, 196, 40}) : Rgb{17, 22, 30},
            ring = selected ? Rgb{255, 255, 255} : off ? Rgb{84, 92, 104} : Rgb{104, 142, 178},
            icon = selected ? Rgb{12, 14, 18} : off || !owned ? Rgb{104, 114, 126} : Rgb{206, 220, 234};
  const float line = selected ? 4.f : 2.f;
  for (int y = int(cy - r) - 3; y <= int(cy + r) + 3; ++y)
    for (int x = int(cx - r) - 3; x <= int(cx + r) + 3; ++x) {
      const float d = std::hypot(float(x) - cx, float(y) - cy) - r;
      if (cls < 0) {  // hollow: a ring only
        const float t = selected ? 7.f : 3.f;
        c.Put(x, y, selected ? fill : ring, std::min(.5f - d, .5f + d + t));
        continue;
      }
      c.Put(x, y, ring, .5f - d);
      c.Put(x, y, fill, .5f - d - line);
    }
  if (cls >= 0) DrawIcon(c, cls, cx, cy, r * .84f, icon);
}

// Both views with their middles at x0 + w / 4 and x0 + 3 w / 4; `top` = the captions' line.
inline void Draw(uint32_t* rgba, int width, int height, const Figure& f, int x0, int w, int top) {
  Canvas c{rgba, width, height};
  const quest_font::Font& small = quest_font::Small();
  const char* const caption[2] = {"BEHIND", "FRONT"};
  for (int view = 0; view < 2; ++view) {
    const bool back = view == 0;
    const int cx = x0 + w / 4 + view * w / 2, body = top + 34;
    quest_font::DrawText(rgba, width, height, small, cx - quest_font::TextWidth(small, caption[view]) / 2, top + small.cap,
                         caption[view], {140, 172, 204});
    DrawBody(c, cx, body, back, f.off);
    for (int pass = 0; pass < 2; ++pass)  // the selected one last
      for (const Spot& s : kSpots)
        if (s.back == back && (s.place == f.selected) == (pass == 1))
          DrawMarker(c, float(cx + s.x), float(body + s.y), f.cls[size_t(s.place)], pass == 1, f.owned[size_t(s.place)], f.off);
  }
}

}  // namespace quest_holster_figure
