// The welcome window and the GPU boost notice: when they show, what they say, how they look.
//
// The window opens once per installed version, over the first moment of real gameplay (on foot or in a vehicle, the
// player in control, no cutscene, fade, loading screen or pause menu, stable for kStableMs). The game stands still while
// it is open (quest_sys_pause.h) and gets no input; A closes it. On later launches a missing GPU boost is told by a small
// notice that goes away by itself and blocks nothing, once per launch.
//
// Pure logic (std only); host test quest/xr/tests/quest_welcome_tests.cpp. Runtime: quest_welcome.cpp.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "quest_menu_logic.h"
#include "quest_version.h"

namespace quest_welcome {

// ---- the moment -----------------------------------------------------------------------------------------------------------
// What the title's main thread sees (quest/vr/gta4_vr_sys_pause.cpp), once per main loop pass while a moment is wanted.
struct Moment {
  bool player = false;         // the player's ped exists and is alive
  bool control = false;        // IS_PLAYER_CONTROL_ON (off in scripted scenes)
  bool scripts = false;        // the script tick ran a moment ago
  bool foot_or_vehicle = false;
  bool pause_menu = false;     // the frontend is drawn, or either pause byte is set
  bool loading = false;
  bool cutscene = false;       // one plays or is being prepared
  bool faded_in = false;       // both screen faders are fully open
  bool first_person_row = true;  // VIEW is FIRST PERSON
  bool first_person = false;   // the camera hook drew this frame from the player's eyes
  bool scripted_camera = false;  // a script holds the camera
  bool network = false;        // the title does not pause in a multiplayer session
};
enum Why : int {
  kReady = 0, kNoPlayer, kLoading, kCutscene, kPauseMenu, kNoScripts, kNoControl, kFade, kCamera, kNoPlace, kNetwork,
  kNoFacts, kPanel, kWhyCount
};
inline const char* WhyName(int why) {
  static const char* const names[kWhyCount] = {"ready", "no player", "loading", "cutscene", "pause menu",
                                               "scripts stopped", "no player control", "fade", "scripted camera",
                                               "neither on foot nor in a vehicle", "network session",
                                               "no word from the game", "another panel is open"};
  return why >= 0 && why < kWhyCount ? names[why] : "?";
}
constexpr Why WhyNot(const Moment& m) {
  if (!m.player) return kNoPlayer;
  if (m.loading) return kLoading;
  if (m.cutscene) return kCutscene;
  if (m.pause_menu) return kPauseMenu;
  if (!m.scripts) return kNoScripts;
  if (!m.control) return kNoControl;
  if (!m.faded_in) return kFade;
  // In first person the world is seen from the player's eyes, whatever the scripts do with the game's own camera.
  if (m.first_person_row ? !m.first_person : m.scripted_camera) return kCamera;
  if (!m.foot_or_vehicle) return kNoPlace;
  if (m.network) return kNetwork;
  return kReady;
}

// ---- the boost ------------------------------------------------------------------------------------------------------------
// The clocks are raised from outside, by the adb shell: VR Mods Hub, or the helper GPU_BOOST.bat starts
// (quest/tools/gta4_boost.sh). Both set debug.oculus.gpuLevel while the game runs; the helper also stamps
// debug.gta4.boostd every 2 s, so a pause it makes to cool down does not read as a missing boost.
enum Boost : int { kBoostUnknown = -1, kBoostOff = 0, kBoostOn = 1, kBoostMenuOff = 2 };
constexpr int kBoostLevel = 5;                    // debug.oculus.gpuLevel from here up
constexpr int64_t kBoostFloorHz = 690'000'000;    // or a clock floor of the GPU itself
constexpr int64_t kBeatFreshS = 10;
struct BoostIn {
  std::string_view gpu_level;       // debug.oculus.gpuLevel
  std::string_view beat;            // debug.gta4.boostd, `date +%s` of the helper
  int64_t now_s = 0;                // the same clock
  int64_t min_freq_hz = 0;          // kgsl devfreq/min_freq, 0 = not readable
  std::string_view request;         // <files>/boost.txt (the VR menu's GPU/CPU BOOST row)
};
inline int64_t Number(std::string_view s) { return s.empty() ? 0 : std::atoll(std::string(s).c_str()); }
inline Boost BoostState(const BoostIn& in) {
  if (Number(in.gpu_level) >= kBoostLevel || in.min_freq_hz >= kBoostFloorHz) return kBoostOn;
  if (!in.request.empty() && in.request[0] == '0') return kBoostMenuOff;
  const int64_t beat = Number(in.beat);
  if (beat > 0 && in.now_s - beat <= kBeatFreshS && beat - in.now_s <= kBeatFreshS) return kBoostOn;
  return kBoostOff;
}

// ---- when -----------------------------------------------------------------------------------------------------------------
constexpr int64_t kStableMs = 2000;   // of gameplay before anything opens
constexpr int64_t kGuardMs = 500;     // an A sooner than this is not meant for the window
constexpr int64_t kNoticeMs = 10000;  // the notice
constexpr int64_t kFactsMs = 500;     // the game's word on the moment is at most this old

enum State : int { kWait, kWindow, kNotice, kDone };
enum Force : int { kForceNone, kForceWindow, kForceNotice };

struct In {
  int64_t now_ms = 0;
  int why = kNoFacts;         // WhyNot of the game thread
  int64_t facts_ms = 0;       // when it was said
  bool panel_free = false;    // no other panel, no theater, the session is focused
  int boost = kBoostUnknown;
};

class Machine {
 public:
  State state() const { return state_; }
  bool WantsMoment() const { return state_ == kWait; }
  int why() const { return why_; }  // what the wait waits for

  void Start(bool seen) {
    seen_ = seen;
    state_ = kWait;
    since_ms_ = -1;
  }
  void Never() { state_ = kDone; }
  // A test asks for the window or the notice at the next moment.
  void Ask(Force f) {
    force_ = f;
    state_ = kWait;
    since_ms_ = -1;
  }

  // Once per XR frame. True when the state changed.
  bool Step(const In& in) {
    const State before = state_;
    switch (state_) {
      case kWait: {
        why_ = !in.panel_free ? int(kPanel) : in.now_ms - in.facts_ms > kFactsMs ? int(kNoFacts) : in.why;
        if (why_ != kReady || in.boost == kBoostUnknown) {
          since_ms_ = -1;
          break;
        }
        if (since_ms_ < 0) since_ms_ = in.now_ms;
        if (in.now_ms - since_ms_ < kStableMs) break;
        const bool window = force_ == kForceWindow || (force_ == kForceNone && !seen_);
        const bool notice = force_ == kForceNotice || in.boost == kBoostOff;
        state_ = window ? kWindow : notice ? kNotice : kDone;
        forced_notice_ = force_ == kForceNotice;
        force_ = kForceNone;
        opened_ms_ = in.now_ms;
        armed_ = false;
        break;
      }
      case kNotice:
        if (in.now_ms - opened_ms_ >= kNoticeMs || !in.panel_free || (in.boost != kBoostOff && !forced_notice_))
          state_ = kDone;
        break;
      case kWindow:
      case kDone:
        break;
    }
    return state_ != before;
  }

  // Every pad sample while the window is open. True when A closed it: a press that began after the guard time, with the
  // button seen released in between.
  bool Press(bool a, int64_t now_ms) {
    if (state_ != kWindow || now_ms - opened_ms_ < kGuardMs) return false;
    if (!a) {
      armed_ = true;
      return false;
    }
    if (!armed_) return false;
    seen_ = true;
    state_ = kDone;
    return true;
  }

 private:
  State state_ = kDone;
  Force force_ = kForceNone;
  int why_ = kNoFacts;
  int64_t since_ms_ = -1, opened_ms_ = 0;
  bool seen_ = true, armed_ = false, forced_notice_ = false;
};

// ---- text ----------------------------------------------------------------------------------------------------------------
struct Text {
  std::string title, tag;
  std::string lead, lead_detail;                               // the warning
  std::vector<std::pair<std::string, std::string>> sections;   // caption, line
  std::string boost;                                           // the box: its headline and lines
  std::vector<std::string> boost_lines;
  bool boost_warns = false;
  std::string key, word;                                       // the footer
};
inline Text WindowText(int boost) {
  Text t;
  t.title = quest_version::kName;
  t.tag = std::string("VERSION ") + quest_version::kVersion;
  t.lead = "This is a very early release.";
  t.lead_detail = "Expect bugs, crashes and missing features.";
  t.sections = {{"UPDATES AND BUG REPORTS", quest_version::kProjectUrl},
                {"VR MENU", "Hold the left MENU button for 1 second: controls, comfort, graphics."}};
  if (boost == kBoostOn) {
    t.boost = "GPU BOOST IS ON";
    t.boost_lines = {"The headset runs at full speed."};
  } else if (boost == kBoostMenuOff) {
    t.boost_warns = true;
    t.boost = "GPU BOOST IS SWITCHED OFF";
    t.boost_lines = {"The game is only smooth with it.",
                     "Switch it on in the VR menu: PERFORMANCE > GPU/CPU BOOST."};
  } else {
    t.boost_warns = true;
    t.boost = "GPU BOOST IS OFF - PLEASE TURN IT ON";
    t.boost_lines = {"The game is only smooth with it. Either",
                     "- start the game from VR Mods Hub, or",
                     "- run GPU_BOOST.bat on a PC with the headset connected."};
  }
  t.key = "A";
  t.word = "CONTINUE";
  return t;
}
inline Text NoticeText() {
  Text t;
  t.boost_warns = true;
  t.boost = "GPU BOOST IS OFF";
  t.boost_lines = {"The game is not smooth without it. Start it from", "VR Mods Hub, or run GPU_BOOST.bat on a PC."};
  return t;
}
// The capture's .txt and the tests.
inline std::vector<std::string> PlainText(const Text& t) {
  std::vector<std::string> out;
  const auto add = [&](const std::string& s) {
    if (!s.empty()) out.push_back(s);
  };
  add(t.title);
  add(t.tag);
  add(t.lead);
  add(t.lead_detail);
  for (const auto& s : t.sections) add(s.first), add(s.second);
  add(t.boost);
  for (const auto& s : t.boost_lines) add(s);
  if (!t.key.empty()) add(t.key + ": " + t.word);
  return out;
}

// ---- pixels: the VR menu's look (quest_menu_logic.h) -----------------------------------------------------------------------
// The panel goes through the menu's overlay path (menu::Lines -> menu::Rasterize): one marked line, 'W' the window or 'N'
// the notice, then the boost state.
constexpr char kMark = '\x03';
inline std::vector<std::string> Encode(bool window, int boost) {
  return {std::string(1, kMark) + (window ? 'W' : 'N') + char('0' + std::clamp(boost, 0, 2))};
}
inline bool IsWelcomeLines(const std::vector<std::string>& lines) {
  return lines.size() == 1 && lines[0].size() == 3 && lines[0][0] == kMark;
}

namespace ml = quest_menu_logic;
constexpr int kWidth = 1000, kNoticeWidth = 720, kPad = 40, kBoxPad = 22, kLineH = 38;

// Every string the panel draws and the pixels it may take (the tests check that none is cut).
struct Piece {
  const quest_font::Font* font;
  std::string text;
  int width;
};

inline ml::Image Draw(const Text& t, uint32_t max_width, uint32_t max_height, std::vector<Piece>* pieces = nullptr) {
  const ml::Palette& c = ml::Colors();
  const quest_font::Font &body = quest_font::Body(), &small = quest_font::Small(), &heading = quest_font::Heading();
  const bool window = !t.title.empty();
  const int W = window ? kWidth : kNoticeWidth, pad = window ? kPad : 0;
  const uint32_t warm = ml::Premultiplied(242, 160, 60, 255), warm_box = ml::Premultiplied(58, 38, 16, 236),
                 calm_box = ml::Premultiplied(22, 32, 44, 236);
  constexpr quest_font::Rgb kWarm{255, 184, 92};
  const int box_h = 2 * kBoxPad + int(1 + t.boost_lines.size()) * kLineH - (kLineH - body.cap);
  const int lead_y = ml::kHeaderH + ml::kAccentH + 34;
  const int sections_y = lead_y + 2 * kLineH + 26, section_h = 92;
  const int box_y = window ? sections_y + int(t.sections.size()) * section_h + 6 : 0;
  const int footer_y = box_y + box_h + 34;
  const int H = window ? footer_y + ml::kFooterH + 8 : box_h;

  ml::Image img;
  img.width = std::min(uint32_t(W), max_width);
  img.height = std::min(uint32_t(H), max_height);
  img.rgba.assign(size_t(img.width) * img.height, c.panel);
  const auto text = [&](const quest_font::Font& f, int x, int baseline, const std::string& s, int width,
                        quest_font::Rgb colour) {
    if (pieces) pieces->push_back({&f, s, width});
    return img.Text(f, x, baseline, quest_font::Fit(f, s, width), colour);
  };

  if (window) {
    img.Fill(0, 0, W, ml::kHeaderH, c.header);
    img.Fill(0, ml::kHeaderH, W, ml::kHeaderH + ml::kAccentH, c.accent);
    const int base = (ml::kHeaderH + heading.cap) / 2, tag_w = quest_font::TextWidth(heading, t.tag);
    text(heading, pad, base, t.title, W - 2 * pad - tag_w - 40, c.title);
    text(heading, W - pad - tag_w, base, t.tag, tag_w, c.crumb);

    text(body, pad, lead_y + body.cap, t.lead, W - 2 * pad, c.title);
    text(body, pad, lead_y + kLineH + body.cap, t.lead_detail, W - 2 * pad, c.warn);
    int y = sections_y;
    for (const auto& s : t.sections) {
      img.Fill(pad, y - 13, W - pad, y - 11, c.line);
      text(small, pad, y + 6 + small.cap, s.first, W - 2 * pad, c.crumb);
      text(body, pad, y + 40 + body.cap - 3, s.second, W - 2 * pad, c.text);
      y += section_h;
    }
  }
  const int bx = pad, bw = W - 2 * pad;
  img.Fill(bx, box_y, bx + bw, box_y + box_h, t.boost_warns ? warm_box : calm_box);
  img.Fill(bx, box_y, bx + 9, box_y + box_h, t.boost_warns ? warm : c.accent);
  const int tx = bx + 9 + kBoxPad, tw = bw - 9 - 2 * kBoxPad;
  int base = box_y + kBoxPad + body.cap;
  text(body, tx, base, t.boost, tw, t.boost_warns ? kWarm : c.value);
  for (const auto& s : t.boost_lines) text(body, tx, base += kLineH, s, tw, c.text);

  if (window) {
    const int fh = H - footer_y;
    img.Fill(0, footer_y, W, H, c.footer);
    img.Fill(0, footer_y, W, footer_y + 3, c.line);
    // the button as a filled disc, the word beside it
    constexpr int kR = 19, kGap = 14;
    const int word_w = quest_font::TextWidth(body, t.word), key_w = quest_font::TextWidth(body, t.key);
    const int x0 = (W - (2 * kR + kGap + word_w)) / 2, cy = footer_y + 3 + (fh - 3) / 2;
    for (int yy = -kR; yy <= kR; ++yy)
      for (int xx = -kR; xx <= kR; ++xx) {
        const float d = std::sqrt(float(xx * xx + yy * yy));
        const int px = x0 + kR + xx, py = cy + yy;
        const int cover = int(std::clamp(float(kR) + 0.5f - d, 0.0f, 1.0f) * 255.0f);
        if (cover && px >= 0 && py >= 0 && px < int(img.width) && py < int(img.height)) {
          uint32_t& p = img.rgba[size_t(py) * img.width + size_t(px)];
          p = quest_font::Over(p, {134, 192, 236}, cover);
        }
      }
    text(body, x0 + kR - key_w / 2, cy + body.cap / 2, t.key, key_w, c.sel_text);
    text(body, x0 + 2 * kR + kGap, cy + body.cap / 2, t.word, word_w, c.title);
  }
  // rounded corners, anti-aliased (premultiplied: every channel scales)
  constexpr int kCorner = 16;
  for (int y = 0; y < kCorner; ++y)
    for (int x = 0; x < kCorner; ++x) {
      const float dx = float(kCorner) - 0.5f - float(x), dy = float(kCorner) - 0.5f - float(y);
      const float keep = std::clamp(float(kCorner) + 0.5f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
      if (keep >= 1.0f) continue;
      const int xs[2] = {x, int(img.width) - 1 - x}, ys[2] = {y, int(img.height) - 1 - y};
      for (int py : ys)
        for (int px : xs) {
          if (px < 0 || py < 0) continue;
          uint32_t& p = img.rgba[size_t(py) * img.width + size_t(px)];
          uint32_t q = 0;
          for (int s = 0; s < 32; s += 8) q |= uint32_t(float(p >> s & 255u) * keep) << s;
          p = q;
        }
    }
  return img;
}
inline ml::Image RasterizeLines(const std::vector<std::string>& lines, uint32_t max_width, uint32_t max_height) {
  return Draw(lines[0][1] == 'W' ? WindowText(lines[0][2] - '0') : NoticeText(), max_width, max_height);
}

}  // namespace quest_welcome
