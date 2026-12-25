#pragma once
// LIVE CALIBRATION (VR menu, WEAPON CALIBRATION page): the input of the mode and the small card it shows while the weapon
// stays in the hand and moves as it is adjusted. Pure (std only), host-tested in quest/xr/tests/xr_menu_tests.cpp;
// quest_menu.cpp keeps the values, quest_xr.cpp puts the card in the upper half of the view.
//   stick up / down   the axis            LT / RT   - / + (at once, then repeating while held)
//   A   the next axis                     B (MENU)  save, back to the page
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "quest_menu_logic.h"

namespace quest_calib_card {
namespace ml = quest_menu_logic;

// The picture of an axis: the weapon from its side, from behind, from above, or two lens sizes.
enum Icon : int { kSideways = 0, kUpDown, kForward, kPitch, kYaw, kRoll, kSize };
struct Axis {
  const char* key;  // the menu row
  const char* label;
  int icon;
  bool scope;
};
constexpr int kWeaponAxes = 6, kAllAxes = 10;
constexpr std::array<Axis, kAllAxes> kAxis{{{"cal_x", "LEFT / RIGHT", kSideways, false},
                                            {"cal_y", "UP / DOWN", kUpDown, false},
                                            {"cal_z", "FORWARD / BACK", kForward, false},
                                            {"cal_pitch", "PITCH", kPitch, false},
                                            {"cal_yaw", "YAW", kYaw, false},
                                            {"cal_roll", "ROLL", kRoll, false},
                                            {"scope_right", "SCOPE LEFT / RIGHT", kSideways, true},
                                            {"scope_up", "SCOPE UP / DOWN", kUpDown, true},
                                            {"scope_fwd", "SCOPE FORWARD / BACK", kForward, true},
                                            {"scope_size", "SCOPE SIZE", kSize, true}}};
inline int AxisCount(int type) { return type == 16 || type == 17 ? kAllAxes : kWeaponAxes; }  // the snipers: + the scope

// ---- input ----
constexpr float kPress = .65f, kRelease = .3f;
constexpr int64_t kFirstMs = 400, kRepeatMs = 80;
struct Event {
  int step = 0;           // -1 LT, +1 RT
  bool moved = false;     // another axis
  bool released = false;  // the trigger came up after steps: a moment to save
  bool close = false;
};
class Live {
 public:
  bool on() const { return on_; }
  int axis() const { return axis_; }
  // buttons / triggers held now count only after their release
  void Open(uint16_t buttons) {
    on_ = true;
    axis_ = 0;
    previous_ = buttons;
    stick_ready_ = trigger_ready_ = false;
    dir_ = 0;
  }
  void Close() { on_ = false; }
  Event Step(const ml::Raw& in, int64_t now_ms, int axes) {
    Event e;
    if (!on_) return e;
    axes = std::max(axes, 1);
    if (axis_ >= axes) axis_ = 0, e.moved = true;
    const uint16_t pressed = uint16_t(in.buttons & ~previous_);
    previous_ = in.buttons;
    if (pressed & (ml::kBtnB | ml::kBtnStart)) {
      on_ = false;
      e.close = true;
      return e;
    }
    const float y = std::fabs(in.ry) > std::fabs(in.ly) ? in.ry : in.ly;
    int turn = pressed & ml::kBtnA ? 1 : 0;
    if (std::fabs(y) < kRelease) stick_ready_ = true;
    else if (std::fabs(y) > kPress && stick_ready_) turn = y > 0 ? -1 : 1, stick_ready_ = false;
    if (turn) {
      axis_ = (axis_ + axes + turn) % axes;
      e.moved = true;
    }
    const bool minus = in.lt > kPress, plus = in.rt > kPress;
    if (in.lt < kRelease && in.rt < kRelease) {
      e.released = dir_ != 0;
      trigger_ready_ = true;
      dir_ = 0;
    }
    const int dir = minus == plus ? 0 : plus ? 1 : -1;
    if (!trigger_ready_ || !dir) return e;
    if (dir != dir_ || turn) {
      dir_ = dir;
      next_ms_ = now_ms + kFirstMs;
      e.step = dir;
    } else if (now_ms >= next_ms_) {
      next_ms_ = std::max(next_ms_ + kRepeatMs, now_ms);
      e.step = dir;
    }
    return e;
  }

 private:
  bool on_ = false, stick_ready_ = false, trigger_ready_ = false;
  int axis_ = 0, dir_ = 0;
  uint16_t previous_ = 0;
  int64_t next_ms_ = 0;
};

// ---- the card ----
struct Card {
  std::string weapon;
  int hand = 1;  // 0 left, 1 right, -1 none held
  int axis = 0, axes = kWeaponAxes;
  std::string value;
};
constexpr char kMark = '\x05';
inline std::vector<std::string> Encode(const Card& c) {
  return {std::string(1, kMark) + "C" + c.weapon + ml::kSep + std::to_string(c.hand) + ml::kSep + std::to_string(c.axis) +
          ml::kSep + std::to_string(c.axes) + ml::kSep + c.value};
}
inline bool IsCardLines(const std::vector<std::string>& lines) {
  return lines.size() == 1 && lines[0].size() >= 2 && lines[0][0] == kMark;
}
inline Card Decode(const std::vector<std::string>& lines) {
  Card c;
  const auto f = ml::Fields(lines[0]);
  if (f.size() < 5) return c;
  c.weapon = f[0];
  c.hand = std::atoi(f[1].c_str());
  c.axes = std::clamp(std::atoi(f[3].c_str()), 1, kAllAxes);
  c.axis = std::clamp(std::atoi(f[2].c_str()), 0, c.axes - 1);
  c.value = f[4];
  return c;
}

// ---- drawing: anti-aliased strokes ----
struct P {
  float x = 0, y = 0;
};
class Pen {
 public:
  Pen(ml::Image& img, P centre, float scale) : img_(img), o_(centre), s_(scale) {}  // unit coordinates, y down
  void Line(P a, P b, float r, quest_font::Rgb c) {
    a = At(a), b = At(b), r *= s_;
    Paint(std::min(a.x, b.x) - r, std::min(a.y, b.y) - r, std::max(a.x, b.x) + r, std::max(a.y, b.y) + r, c, [=](float x, float y) {
      const float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
      const float t = l2 > 0 ? std::clamp(((x - a.x) * dx + (y - a.y) * dy) / l2, 0.f, 1.f) : 0.f;
      return std::hypot(x - a.x - dx * t, y - a.y - dy * t) - r;
    });
  }
  void Ring(P a, float radius, float r, quest_font::Rgb c) {  // r 0: a disc
    a = At(a), radius *= s_, r *= s_;
    const float e = radius + r;
    Paint(a.x - e, a.y - e, a.x + e, a.y + e, c, [=](float x, float y) {
      const float d = std::hypot(x - a.x, y - a.y) - radius;
      return r > 0 ? std::fabs(d) - r : d;
    });
  }
  // a head at `tip` pointing along (dx, dy)
  void Head(P tip, float dx, float dy, float size, quest_font::Rgb c) {
    const float l = std::hypot(dx, dy);
    dx /= l, dy /= l;
    const P t = At(tip);
    const float h = size * s_, w = .62f * h;
    Paint(t.x - 1.6f * h, t.y - 1.6f * h, t.x + 1.6f * h, t.y + 1.6f * h, c, [=](float x, float y) {
      const float back = -((x - t.x) * dx + (y - t.y) * dy), side = std::fabs((x - t.x) * dy - (y - t.y) * dx);
      return std::max(back - h, (side - w * back / h) * h / std::hypot(h, w));
    });
  }
  void Arrow(P from, P tip, float r, float head, quest_font::Rgb c) {
    const float dx = tip.x - from.x, dy = tip.y - from.y, l = std::hypot(dx, dy);
    Line(from, {tip.x - dx / l * head, tip.y - dy / l * head}, r, c);
    Head(tip, dx, dy, head, c);
  }
  // an arc from a0 to a1 (radians, y down) with a head at a1
  void Arc(P o, float radius, float a0, float a1, float r, float head, quest_font::Rgb c) {
    const float turn = a1 > a0 ? 1.f : -1.f, cut = a1 - turn * head * .8f / radius;
    constexpr int kSteps = 14;
    const auto at = [&](float a) { return P{o.x + radius * std::cos(a), o.y + radius * std::sin(a)}; };
    for (int i = 0; i < kSteps; ++i)
      Line(at(a0 + (cut - a0) * float(i) / kSteps), at(a0 + (cut - a0) * float(i + 1) / kSteps), r, c);
    const P tip = at(a1), base = at(cut);
    Head(tip, tip.x - base.x, tip.y - base.y, head, c);
  }

 private:
  P At(P p) const { return {o_.x + p.x * s_, o_.y + p.y * s_}; }
  template <class F>
  void Paint(float x0, float y0, float x1, float y1, quest_font::Rgb c, const F& distance) {
    for (int y = std::max(0, int(y0) - 1); y < std::min(int(img_.height), int(y1) + 2); ++y)
      for (int x = std::max(0, int(x0) - 1); x < std::min(int(img_.width), int(x1) + 2); ++x) {
        const float cover = std::clamp(.5f - distance(float(x) + .5f, float(y) + .5f), 0.f, 1.f);
        uint32_t& p = img_.rgba[size_t(y) * img_.width + size_t(x)];
        p = quest_font::Over(p, c, int(cover * 255.f + .5f));
      }
  }
  ml::Image& img_;
  P o_;
  float s_;
};

// One axis: the weapon (the moving part in `part`), the - arrow in `minus`, the + arrow in `plus`.
inline void DrawAxis(ml::Image& img, P centre, float scale, const Axis& a, quest_font::Rgb gun, quest_font::Rgb part,
                     quest_font::Rgb minus, quest_font::Rgb plus) {
  Pen p(img, centre, scale);
  const quest_font::Rgb body = a.scope ? gun : part;
  constexpr float kR = .055f, kHead = .24f;
  const auto side = [&] {  // the muzzle to the right
    p.Line({-.25f, -.02f}, {.62f, -.06f}, .06f, body);
    p.Line({-.28f, .02f}, {.16f, .02f}, .10f, body);
    p.Line({-.22f, .08f}, {-.32f, .36f}, .07f, body);
    p.Line({-.38f, .04f}, {-.66f, .14f}, .08f, body);
    p.Line({.10f, .10f}, {.07f, .26f}, .05f, body);
    if (a.scope) p.Line({-.22f, -.24f}, {.14f, -.24f}, .08f, part);
  };
  const auto behind = [&] {
    p.Ring({0, -.02f}, .15f, 0, body);
    p.Line({0, .1f}, {0, .42f}, .08f, body);
    if (a.scope) p.Ring({0, -.34f}, .15f, .045f, part);
  };
  switch (a.icon) {
    case kSideways:
      behind();
      p.Arrow({-.32f, 0}, {-.92f, 0}, kR, kHead, minus);
      p.Arrow({.32f, 0}, {.92f, 0}, kR, kHead, plus);
      break;
    case kUpDown:
      side();
      p.Arrow({.34f, -.32f}, {.34f, -.92f}, kR, kHead, plus);
      p.Arrow({.34f, .30f}, {.34f, .90f}, kR, kHead, minus);
      break;
    case kForward:
      side();
      p.Arrow({.10f, .68f}, {.80f, .68f}, kR, kHead, plus);
      p.Arrow({-.10f, .68f}, {-.80f, .68f}, kR, kHead, minus);
      break;
    case kPitch:
      side();
      p.Arc({-.30f, 0}, 1.12f, -.16f, -.92f, kR, kHead, plus);
      p.Arc({-.30f, 0}, 1.12f, .16f, .92f, kR, kHead, minus);
      break;
    case kYaw:  // from above, the muzzle up
      p.Line({0, .62f}, {0, -.42f}, .06f, body);
      p.Line({0, .28f}, {0, -.04f}, .11f, body);
      p.Line({0, .62f}, {0, .42f}, .09f, body);
      p.Arc({0, .40f}, 1.12f, -1.72f, -2.50f, kR, kHead, minus);
      p.Arc({0, .40f}, 1.12f, -1.42f, -.64f, kR, kHead, plus);
      break;
    case kRoll:
      behind();
      p.Arc({0, .06f}, .74f, -1.75f, -3.35f, kR, kHead, minus);
      p.Arc({0, .06f}, .74f, -1.39f, .21f, kR, kHead, plus);
      break;
    default:  // the lens, smaller and larger
      p.Ring({-.58f, 0}, .18f, .05f, minus);
      p.Ring({.40f, 0}, .46f, .06f, plus);
      break;
  }
}

constexpr int kCardW = 760, kCardH = 344;
constexpr float kCardMetres = .50f;  // the quad's width, one metre ahead
inline ml::Image Rasterize(const Card& card, uint32_t max_width, uint32_t max_height) {
  const ml::Palette& c = ml::Colors();
  const quest_font::Font &body = quest_font::Body(), &small = quest_font::Small(), &heading = quest_font::Heading();
  const quest_font::Rgb minus{246, 170, 74}, plus{110, 214, 126}, grey{150, 156, 164};
  ml::Image img;
  img.width = std::min(uint32_t(kCardW), max_width);
  img.height = std::min(uint32_t(kCardH), max_height);
  img.rgba.assign(size_t(img.width) * img.height, c.panel);
  constexpr int kHead = 54, kPad = 24;
  img.Fill(0, 0, kCardW, kHead, c.header);
  img.Fill(0, kHead, kCardW, kHead + 4, c.accent);
  const std::string hand = card.hand == 0 ? "LEFT HAND" : card.hand == 1 ? "RIGHT HAND" : "TAKE THE WEAPON";
  const int base = (kHead + body.cap) / 2, hand_w = ml::TextWidth(body, hand);
  img.Text(body, kPad, base, ml::Fit(body, card.weapon, kCardW - 3 * kPad - hand_w), c.title);
  img.Text(body, kCardW - kPad - hand_w, base, hand, card.hand < 0 ? c.warn : c.crumb);
  // every axis as a small picture, the chosen one on the selection bar
  constexpr int kCell = 64, kStripY = kHead + 12, kStripH = 58, kGap = 24;
  const int strip_w = card.axes * kCell + (card.axes > kWeaponAxes ? kGap : 0);
  int x = (kCardW - strip_w) / 2;
  for (int i = 0; i < card.axes; ++i) {
    if (i == kWeaponAxes) {
      img.Fill(x + kGap / 2 - 1, kStripY + 8, x + kGap / 2 + 1, kStripY + kStripH - 8, c.line);
      x += kGap;
    }
    const bool sel = i == card.axis;
    if (sel) img.Fill(x + 2, kStripY, x + kCell - 2, kStripY + kStripH, c.bar);
    const quest_font::Rgb ink = sel ? c.sel_text : grey;
    DrawAxis(img, {float(x) + kCell / 2.f, kStripY + kStripH / 2.f}, 25.f, kAxis[size_t(i)],
             sel ? quest_font::Rgb{70, 96, 124} : quest_font::Rgb{92, 98, 106}, ink, ink, ink);
    x += kCell;
  }
  // the chosen axis: the picture, the value, the buttons
  const Axis& a = kAxis[size_t(card.axis)];
  DrawAxis(img, {118.f, 234.f}, 86.f, a, {104, 112, 122}, c.text, minus, plus);
  constexpr int kX = 246;
  img.Text(body, kX, 168, a.label, c.crumb);
  img.Text(heading, kX, 214, ml::Fit(heading, card.value, kCardW - kX - kPad), c.title);
  img.Fill(kX, 230, kCardW - kPad, 232, c.line);
  int pen = img.Text(small, kX, 262, "STICK", c.key) + 16;
  {
    Pen p(img, {float(pen), 252.f}, 14.f);
    p.Arrow({0, -.1f}, {0, -.95f}, .1f, .55f, c.key);
    p.Arrow({0, .1f}, {0, .95f}, .1f, .55f, c.key);
  }
  img.Text(small, pen + 18, 262, "CHOOSE THE AXIS", c.word);
  pen = img.Text(small, kX, 292, "LT", minus) + 10;
  pen = img.Text(small, pen, 292, "-", minus) + 26;
  pen = img.Text(small, pen, 292, "RT", plus) + 10;
  pen = img.Text(small, pen, 292, "+", plus) + 26;
  img.Text(small, pen, 292, "HOLD TO REPEAT", c.word);
  pen = img.Text(small, kX, 322, "A", c.key) + 10;
  pen = img.Text(small, pen, 322, "NEXT AXIS", c.word) + 34;
  pen = img.Text(small, pen, 322, "B", c.key) + 10;
  img.Text(small, pen, 322, "SAVE, BACK", c.word);
  return img;
}

}  // namespace quest_calib_card
