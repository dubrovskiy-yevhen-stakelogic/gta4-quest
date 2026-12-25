// VR MENU 2.
//
// In the VR menu the sticks only scroll, only the triggers change values; the rows are split into subgroups in GTA IV's
// style. Pure, std only (host tests quest/xr/tests/xr_menu_tests.cpp); quest_menu.cpp keeps the rows (Defs), their
// keys, values, applies and saving.
//
//  * Tree      - the top page (ROOT) lists groups; a group lists only its rows (by vr_settings.txt key). Keys and their
//                saved values are unchanged: only where a row is shown moved.
//  * Nav       - input -> navigation, ported from RDR1 runtime/GraphicsMenuInput.h + GraphicsMenu.h:
//                stick (either; the stronger one) up/down = row, repeat 350 ms then 150 ms; stick left/right = NOTHING
//                (RDR1 GraphicsMenu.h:90 "e.adjust=0"); right trigger = next value, left trigger = previous, edge only
//                (pressed >= 0.7 after a release <= 0.3, latched at the open so a held trigger does nothing; no auto
//                repeat, RDR1 has none) and clamped at the ends (RDR1 cycle() with adjust); A = open the group / run the
//                action / next value (wraps, RDR1's A); B = back to ROOT, on ROOT close; X / Y = previous / next group
//                (RDR1). Opening (MENU held 1 s, not as the D-pad layer) shows ROOT on the last group; a short MENU tap
//                (Start) closes.
//  * View      - what one panel shows (title, breadcrumb, a window of rows, detail lines, button hints), encoded into
//                text lines for quest_xr's overlay path (UpdateOverlay -> menu::Rasterize) and decoded there.
//  * Rasterize - the GTA IV look: dark translucent panel, header strip with the group title, a blue accent bar, a
//                light-blue selection bar with dark text, values right-aligned between < >, a scroll bar, a footer
//                with the button hints. VR FONT: quest_font.h - anti-aliased compiled-in atlases (rows Open Sans
//                Condensed SemiBold, title Vice City FONT_HEADING) instead of an earlier port's 5x7 font.
//  * Ammo      - the AMMO ON GUN text in the font of the Syphon Filter 2 VR port, AMMO COLOUR / AMMO SIZE rows (HUD group).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "quest_font.h"
#include "quest_holster_figure.h"  // HOLSTERS page: the human figure with the weapon places

namespace quest_menu_logic {

// ---- tree ------------------------------------------------------------------------------------------------------------
struct Group {
  const char* title;
  const char* blurb;  // ROOT's right column (what is inside)
  std::vector<const char*> keys;
};

// The groups in ROOT order (page = index + 1). Every row key of quest_menu.cpp Defs() is in exactly one group, except
// the root actions below (host test xr_menu_tests.cpp parses Defs() and checks it). A key missing here (a row added on
// another branch) is still shown: FallbackGroup puts it at the end of a group by its old flat page.
inline const std::vector<Group>& Tree() {
  static const std::vector<Group> tree = {
      {"COMFORT & MOVEMENT", "TURN WALK CONTROLS",
       {"turn", "turn_model", "turn_speed", "loco", "move_speed", "swim_strokes", "diving", "climb_hand", "move_dir", "body_turn", "body_follow", "vr_controls",
        "auto_cover", "cutscenes"}},  // VR-HUD3: CUTSCENES on RDR1's MOVEMENT page (VrMenuPages.h:118)
      {"CAMERA & BODY", "VIEW HEAD DEPTH",
       {"view", "camera_mode", "stereo_depth", "hide_head", "head_show", "head_shadow", "body_dip", "knock_view"}},
      {"HANDS & WEAPONS", "HANDS AIM MELEE",
       {"vr_hands", "arm_ik", "phys_hands", "hand_melee2", "hand_stop", "car_push", "car_doors",
        "two_hand", "weapon_aim", "aim_arm", "fire_aim", "semi_auto"}},
      // the rows of the weapon in the hand (weapon_calib.h), then the sniper scope's
      {"WEAPON CALIBRATION", "GRIP AIM SCOPE",
       {"cal_live", "cal_x", "cal_y", "cal_z", "cal_pitch", "cal_yaw", "cal_roll", "cal_reset", "scope_zoom", "scope_full",
        "scope_full_dist", "scope_fwd", "scope_up", "scope_right", "scope_size", "cal_reset_all"}},
      {"VEHICLES", "WHEEL SEAT VIEW", {"vr_drive", "bike_gas", "car_hands", "car_view", "car_rigid", "turn_car"}},
      {"HUD", "MAP AMMO SIZE",
       {"hud_mode", "hud_size2", "hud_x2", "hud_y2", "hud_place", "ammo_colour", "ammo_size", "theater", "hud_elements",
        "help_panel", "help_y", "help_x", "help_size", "help_dist", "help_reset", "sub_panel"}},  // HUD-HELP 1219: HUD ELEMENTS / HELP TEXT / SUBTITLES; HELP CALIBRATION: HELP UP/DOWN .. RESET
      {"GRAPHICS", "SIZE AA SHADOWS",
       {"render_size2", "aa", "taa2", "taa_2d", "taa_sharp", "xr_sharpen2", "image_filter", "tex_detail", "aniso", "vrs2", "foliage_vrs", "shadows",
        "tree_leaves",  // TREE1: TREE LEAVES: ONE DRAW after SUN SHADOWS (quest/tree1/tree1_logic.h)
        "car_shadow2", "car_blob2", "car_live", "water_refl2", "water_turn2", "car_refl2", "interior_refl", "lamp_dynsh", "lamp_halo", "bake_night",
        "lamp_fast", "taa_direct", "lamp_vol_drop", "lamp_max", "draw_dist", "small_objects", "precomp"}},  // BAKE city: BAKED NIGHT LIGHT after LAMP LIGHT VOLUMES; SMALL OBJECTS (RDR1 GraphicsMenu.h; quest/smc); -DEF: LAMP FAST after BAKED NIGHT LIGHT, then TAA DIRECT; Q3 VRSCOV: FOLIAGE VRS after FOVEATION; PS12 port: LAMP DYN SHADOWS before LAMP LIGHT VOLUMES, LAMP VOLUMES: SKIP PAIR after TAA DIRECT; LAMPVOL (3S): LAMP LIMIT after LAMP VOLUMES: SKIP PAIR; PRECOMP: SHADER PRECOMPILE last; CAB256: INTERIOR REFL REUSE after CAR REFLECTION
      {"PERFORMANCE", "FPS SPACEWARP BOOST",
       {"fps", "sys_pause", "spacewarp", "edge_margin", "boost2", "static_cache", "far_lamps", "lamp_static", "direct_passes", "hud_cache2", "m1_auto", "whole_skip", "hdr_copy_skip2", "shadow_hold", "traffic", "traffic_dir", "traffic_floor", "peds", "q3s_profile"}},  // TRAFFIC DIRECTOR: director + its minimum after TRAFFIC  // Q3S PROFILE: 3S PROFILE last (shown on a Quest 3S only)  // M1AUTO-DEF: M1 AUTO after HUD CACHE; WX0-DEF: WHOLE FRAME SKIP after M1 AUTO; F2C-DEF: HDR COPY SKIP after WHOLE FRAME SKIP (from ADVANCED); hud_cache2 / hdr_copy_skip2 (renamed keys); A2-ROW: SHADOW TAIL HOLD after HDR COPY SKIP; STATIC LAMPS Q3: STATIC LAMPS after FAR LAMPS; EDGE MARGIN (3S) after SPACEWARP
      {"WORLD", "TIME WEATHER POSITIONS",
       {"cheat_time", "force_hour", "weather", "cheat_bookmark_save", "cheat_bookmark_goto"}},  // VR TIME CHEAT: SET GAME TIME first
      {"CHEATS", "TELEPORT HEALTH WEAPONS",
       {"cheat_teleport", "cheat_heal", "cheat_weapons", "cheat_money", "cheat_wanted", "cheat_fix_car", "god", "never_wanted"}},
      {"ADVANCED", "DEBUG AND MEASUREMENT",
       {"pace_ahead", "pair_rule", "head_predict", "eye_margin", "tail", "lum_every", "sun_age", "turn_reproj",
        "head_hide_path"}},
      {"SPAWN VEHICLE", "CHOOSE MODEL AND PRESS A",
       {"spawn_heli", "spawn_bike", "spawn_boat", "spawn_sport", "spawn_sedan", "spawn_classic", "spawn_city", "spawn_suv", "spawn_van", "spawn_truck", "spawn_service", "spawn_emergency" }},
      // HOLSTERS: its own page like RDR1's (VrMenuPages.h:48 PageHolsters, the last submenu before RECENTER, :684
      // "WHICH GUN IN EACH HOLSTER"): one row per body place, the value = the weapon class
      // (quest/vr/gta4_vr_holsters_layout.h)
      {"HOLSTERS", "WHICH WEAPON IN EACH PLACE",
       {"hol5_right_hip", "hol5_left_hip", "hol5_left_chest", "hol5_left_back", "hol5_right_back", "holsters", "weapon_grip", "dual_wield", "throw_weapon", "holst_size", "holst_reset"}},
  };
  return tree;
}
// Action rows on ROOT itself, after the groups (RDR1's ROOT has RECENTER).
inline const std::vector<const char*>& RootActions() {
  static const std::vector<const char*> keys = {"recenter"};
  return keys;
}
inline int GroupCount() { return int(Tree().size()); }

// quest_menu.cpp's old flat pages (enum Page: 0 main, 1 GRAPHICS, 2 PERFORMANCE, 3 WORLD AND HUD, 4 CHEATS) -> the group
// a key that is not in Tree() goes to (index into Tree()). WORLD AND HUD rows are of every kind: ADVANCED.
inline int FallbackGroup(int legacy_page) {
  switch (legacy_page) {
    case 1: return 6;    // GRAPHICS
    case 2: return 7;    // PERFORMANCE
    case 4: return 9;    // CHEATS
    default: return 10;  // ADVANCED
  }
}

// Where `key` is listed: group index (>= 0), -2 = a root action, -1 = nowhere.
inline int GroupOfKey(const char* key) {
  for (int g = 0; g < GroupCount(); ++g)
    for (const char* k : Tree()[size_t(g)].keys)
      if (std::strcmp(k, key) == 0) return g;
  for (const char* k : RootActions())
    if (std::strcmp(k, key) == 0) return -2;
  return -1;
}

// A row's value after one step: triggers (wrap false) clamp at the ends (RDR1 cycle(index, adjust, n)); A (wrap true)
// goes to the next value and wraps (RDR1 (index + 1) % n).
inline int StepValue(int index, int count, int delta, bool wrap) {
  if (count <= 0) return 0;
  index = std::clamp(index, 0, count - 1);
  if (wrap) return ((index + delta) % count + count) % count;
  return std::clamp(index + delta, 0, count - 1);
}

// ---- input -> navigation ------------------------------------------------------------------------------------------------
constexpr uint16_t kBtnStart = 0x0010, kBtnA = 0x1000, kBtnB = 0x2000, kBtnX = 0x4000, kBtnY = 0x8000;  // XInput bits
constexpr int64_t kHoldOpenMs = 1000;            // MENU held this long (not as the D-pad layer) opens / closes
constexpr int64_t kRepeatFirstMs = 350, kRepeatMs = 150;  // RDR1 GraphicsMenuInput.h: stick repeat
constexpr float kStickRow = 0.55f;               // RDR1: |y| >= .55 and >= |x| = a row step
constexpr float kStickSide = 0.8f;               // RDR1: |x| >= .8 and > 2|y| = a clear sideways push (ignored here)
constexpr float kTrigPress = 0.7f, kTrigRelease = 0.3f;  // RDR1: trigger edge with hysteresis

struct Raw {
  uint16_t buttons = 0;           // the REAL Touch buttons (quest_xr.cpp, before the drive remaps)
  float lx = 0, ly = 0, rx = 0, ry = 0;  // sticks -1..1, y up
  float lt = 0, rt = 0;           // triggers 0..1 (the real ones, before the holster swap)
  bool menu_held = false, menu_chord = false;
};

struct Event {
  bool opened = false, closed = false;
  int scroll = 0;         // rows moved by the stick (-1 up, +1 down; Nav already moved)
  bool sideways = false;  // a clear stick left/right push: ignored (the proof counts it)
  int step = 0;           // trigger on a group row: +1 RT, -1 LT (the caller changes the value)
  bool activate = false;  // A on a group row or a ROOT action row (the caller runs / cycles it)
  int entered = -1;       // A on a ROOT group row: the page Nav opened
  bool back = false;      // B in a group: Nav went to ROOT
  int jump = 0;           // X -1 / Y +1: Nav switched group
  bool changed = false;   // redraw
  bool consumed = false;  // the menu took this input (it is open)
};

// page 0 = ROOT, page g + 1 = Tree()[g]. rows[p] = the row count of page p (ROOT = groups + root actions).
class Nav {
 public:
  bool open() const { return open_; }
  int page() const { return page_; }
  int row() const { return row_; }
  int RowOf(int page) const { return page >= 0 && page < int(memory_.size()) ? memory_[size_t(page)] : 0; }

  // Open on `page` (the test prop), or close.
  void OpenAt(int page, const std::vector<int>& rows) {
    Fit(rows);
    open_ = true;
    Show(std::clamp(page, 0, int(rows.size()) - 1), rows);
    Arm();
  }
  void Close() { open_ = false; }
  // Input comes back from a mode that took it: what is held now counts only after its release.
  void Resume(const Raw& in) {
    previous_ = in.buttons;
    Arm();
  }
  // Select a row of the current page (the test token HOME: row 0 whatever the row memory holds).
  void Select(int row, const std::vector<int>& rows) {
    Fit(rows);
    row_ = std::clamp(row, 0, std::max(1, rows[size_t(page_)]) - 1);
    memory_[size_t(page_)] = row_;
  }

  Event Step(const Raw& in, int64_t now_ms, const std::vector<int>& rows) {
    Event e;
    Fit(rows);
    // MENU held 1 s (not as the D-pad layer) toggles the menu.
    if (in.menu_held && !holding_) {
      holding_ = true;
      toggled_ = false;
      hold_start_ = now_ms;
    }
    if (!in.menu_held) holding_ = false;
    if (holding_ && !in.menu_chord && !toggled_ && now_ms - hold_start_ >= kHoldOpenMs) {
      toggled_ = true;
      open_ = !open_;
      if (open_) {
        Show(0, rows);  // every open shows ROOT (RDR1), on the last group used
        Arm();
        e.opened = true;
      } else {
        e.closed = true;
      }
      e.changed = true;
    }
    const uint16_t pressed = uint16_t(in.buttons & ~previous_);
    previous_ = in.buttons;
    if (!open_) {
      UpdateTriggerLatch(in);
      return e;
    }
    e.consumed = true;
    if (e.opened) return e;
    if (pressed & kBtnStart) {  // a short MENU tap closes it
      open_ = false;
      e.closed = e.changed = true;
      return e;
    }
    if (pressed & kBtnB) {
      if (page_ == 0) {
        open_ = false;
        e.closed = true;
      } else {
        const int from = page_;
        Show(0, rows);
        row_ = memory_[0] = from - 1;
        e.back = true;
      }
      e.changed = true;
      stick_ = 0;
      return e;
    }
    if (pressed & (kBtnX | kBtnY)) {
      const int groups = int(rows.size()) - 1;
      if (groups > 0) {
        const int dir = (pressed & kBtnY) ? 1 : -1;
        const int current = page_ == 0 ? (dir > 0 ? groups - 1 : 0) : page_ - 1;
        Show((current + groups + dir) % groups + 1, rows);
        e.jump = dir;
        e.changed = true;
      }
      return e;
    }
    // Either stick, the stronger one (RDR1: a hand holding a weapon can leave its stick alone).
    const bool right = std::fabs(in.rx) + std::fabs(in.ry) > std::fabs(in.lx) + std::fabs(in.ly);
    const float x = right ? in.rx : in.lx, y = right ? in.ry : in.ly;
    const int dir = std::fabs(y) >= kStickRow && std::fabs(y) >= std::fabs(x) ? (y > 0 ? 1 : 2)
                    : std::fabs(x) >= kStickSide && std::fabs(x) > 2.0f * std::fabs(y) ? 3
                                                                                         : 0;
    if (!dir) {
      stick_ = 0;
    } else if (dir != stick_ || now_ms >= next_stick_) {
      const bool first = dir != stick_;
      stick_ = dir;
      next_stick_ = now_ms + (first ? kRepeatFirstMs : kRepeatMs);
      const int n = std::max(1, rows[size_t(page_)]);
      if (dir == 1) {
        row_ = (row_ + n - 1) % n;
        e.scroll = -1;
        e.changed = true;
      } else if (dir == 2) {
        row_ = (row_ + 1) % n;
        e.scroll = 1;
        e.changed = true;
      } else if (first) {
        e.sideways = true;  // nothing changes (no redraw either)
      }
      memory_[size_t(page_)] = row_;
    }
    if (pressed & kBtnA) {
      const int groups = int(rows.size()) - 1;
      if (page_ == 0 && row_ < groups) {
        Show(row_ + 1, rows);
        e.entered = page_;
      } else {
        e.activate = true;
      }
      e.changed = true;
    }
    // Right trigger one step forward, left one back: edge, released in between; nothing on ROOT (RDR1).
    const int t = UpdateTriggerLatch(in);
    if (t && page_ != 0) {
      e.step = t;
      e.changed = true;
    }
    return e;
  }

 private:
  void Fit(const std::vector<int>& rows) {
    if (memory_.size() != rows.size()) memory_.resize(rows.size(), 0);
    if (page_ >= int(rows.size())) page_ = 0;
    const int n = rows.empty() ? 1 : std::max(1, rows[size_t(page_)]);
    row_ = std::clamp(row_, 0, n - 1);
  }
  void Show(int page, const std::vector<int>& rows) {
    if (page_ >= 0 && page_ < int(memory_.size())) memory_[size_t(page_)] = row_;
    page_ = page;
    row_ = std::clamp(memory_[size_t(page)], 0, std::max(1, rows[size_t(page)]) - 1);
  }
  void Arm() {
    trig_held_[0] = trig_held_[1] = true;  // a trigger held at the open counts only after its release
    stick_ = 0;
    next_stick_ = 0;
  }
  // -1 LT edge, +1 RT edge, 0 none (RT wins a simultaneous pair: one step per read).
  int UpdateTriggerLatch(const Raw& in) {
    int out = 0;
    const float v[2] = {in.lt, in.rt};
    for (int h = 0; h < 2; ++h) {
      if (v[h] <= kTrigRelease) {
        trig_held_[h] = false;
      } else if (v[h] >= kTrigPress && !trig_held_[h]) {
        trig_held_[h] = true;
        out = h ? 1 : -1;
      }
    }
    return out;
  }

  bool open_ = false;
  int page_ = 0, row_ = 0;
  std::vector<int> memory_;
  bool holding_ = false, toggled_ = false;
  int64_t hold_start_ = 0;
  uint16_t previous_ = 0;
  int stick_ = 0;
  int64_t next_stick_ = 0;
  bool trig_held_[2] = {true, true};
};

// The game's triggers after the menu (quest_xr.cpp Read): a trigger down while the menu took the input is kept at 0
// for the game until it is released (<= 10 %), as quest_drive_grip.h MenuCarry does for the buttons.
struct TriggerCarry {
  bool held[2] = {false, false};
  void Took(uint8_t lt, uint8_t rt) {
    held[0] = lt > 25;
    held[1] = rt > 25;
  }
  void Pass(uint8_t* lt, uint8_t* rt) {
    uint8_t* v[2] = {lt, rt};
    for (int h = 0; h < 2; ++h) {
      if (held[h] && *v[h] <= 25) held[h] = false;
      if (held[h]) *v[h] = 0;
    }
  }
};

// Unattended tests (debug.gta4.vrmenu_nav): one token -> the Raw samples it is pressed / released with. Tokens:
// U D (stick up / down), L R (stick left / right: must change nothing), RU RD RL RR (the right stick), LT RT, A B X Y,
// START; a count suffix repeats (D5). OPEN / CLOSE / HOME (row 0) / CAP / W (wait one sample) are handled by the caller.
// Unknown: {}.
inline std::vector<Raw> TokenSamples(const std::string& token) {
  Raw press;
  if (token == "U") press.ly = 1.0f;
  else if (token == "D") press.ly = -1.0f;
  else if (token == "L") press.lx = -1.0f;
  else if (token == "R") press.lx = 1.0f;
  else if (token == "RU") press.ry = 1.0f;
  else if (token == "RD") press.ry = -1.0f;
  else if (token == "RL") press.rx = -1.0f;
  else if (token == "RR") press.rx = 1.0f;
  else if (token == "LT") press.lt = 1.0f;
  else if (token == "RT") press.rt = 1.0f;
  else if (token == "A") press.buttons = kBtnA;
  else if (token == "B") press.buttons = kBtnB;
  else if (token == "X") press.buttons = kBtnX;
  else if (token == "Y") press.buttons = kBtnY;
  else if (token == "START") press.buttons = kBtnStart;
  else return {};
  return {press, Raw{}};
}
// "D5" -> ("D", 5); "D" -> ("D", 1). Counts 1..50.
inline std::pair<std::string, int> SplitCount(const std::string& token) {
  size_t i = token.size();
  while (i > 0 && token[i - 1] >= '0' && token[i - 1] <= '9') --i;
  if (i == 0 || i == token.size()) return {token, 1};
  return {token.substr(0, i), std::clamp(std::atoi(token.c_str() + i), 1, 50)};
}

// ---- view ------------------------------------------------------------------------------------------------------------
struct ViewRow {
  enum Kind : char { kValue = 'v', kGroup = 'g', kAction = 'x' };
  Kind kind = kValue;
  std::string label, value;
  bool selected = false, dim = false, arrows = true;
  // CHECK NOW: a row marked for a check (q3s_profile_table.h kCheck), or a group that holds one - drawn in
  // Palette::check; the rest stays white.
  bool check = false;
};
struct View {
  std::string title, crumb;
  std::vector<ViewRow> rows;  // the visible window only
  int first = 0, total = 0;   // the window's first row, all rows of the page
  std::vector<std::pair<std::string, bool>> detail;  // (text, warning) lines under the list
  std::vector<std::pair<std::string, std::string>> hints;  // (button, word) in the footer
  quest_holster_figure::Figure figure;  // on the HOLSTERS page: beside the rows
};
constexpr int kVisibleRows = 14;
constexpr int kDetailLines = 2;

// The window of rows that shows `selected` (kept in the middle third while scrolling).
inline int WindowFirst(int selected, int total, int visible = kVisibleRows) {
  if (total <= visible) return 0;
  return std::clamp(selected - visible / 2, 0, total - visible);
}

// Text lines for menu::Lines (quest_xr passes them back into Rasterize). '\x01' + kind letter; fields split by '\x1f'.
constexpr char kMark = '\x01', kSep = '\x1f';
inline std::vector<std::string> Encode(const View& v) {
  std::vector<std::string> out;
  auto line = [&](char kind, std::initializer_list<std::string> fields) {
    std::string s(1, kMark);
    s += kind;
    bool first = true;
    for (const auto& f : fields) {
      if (!first) s += kSep;
      s += f;
      first = false;
    }
    out.push_back(s);
  };
  line('T', {v.title});
  line('C', {v.crumb});
  line('S', {std::to_string(v.first), std::to_string(v.total)});
  for (const auto& r : v.rows) {
    std::string flags(1, char(r.kind));
    if (r.selected) flags += 's';
    if (r.dim) flags += 'd';
    if (r.arrows) flags += 'a';
    if (r.check) flags += 'n';
    line('R', {flags, r.label, r.value});
  }
  for (const auto& d : v.detail) line(d.second ? 'W' : 'D', {d.first});
  for (const auto& h : v.hints) line('K', {h.first, h.second});
  if (v.figure.on) {
    std::string places;  // per place: the class digit or '-', then '+' = owned
    for (size_t p = 0; p < v.figure.cls.size(); ++p)
      places += std::string(1, v.figure.cls[p] < 0 ? '-' : char('0' + v.figure.cls[p])) + (v.figure.owned[p] ? '+' : ' ');
    line('H', {std::to_string(v.figure.selected), v.figure.off ? "1" : "0", places});
  }
  return out;
}
inline bool IsMenuLines(const std::vector<std::string>& lines) {
  return !lines.empty() && lines[0].size() >= 2 && lines[0][0] == kMark;
}
inline std::vector<std::string> Fields(const std::string& s) {
  std::vector<std::string> f;
  size_t start = 2;
  while (true) {
    const size_t sep = s.find(kSep, start);
    f.push_back(s.substr(start, sep == std::string::npos ? std::string::npos : sep - start));
    if (sep == std::string::npos) break;
    start = sep + 1;
  }
  return f;
}
inline View Decode(const std::vector<std::string>& lines) {
  View v;
  for (const auto& s : lines) {
    if (s.size() < 2 || s[0] != kMark) continue;
    const auto f = Fields(s);
    switch (s[1]) {
      case 'T': v.title = f[0]; break;
      case 'C': v.crumb = f[0]; break;
      case 'S':
        if (f.size() >= 2) v.first = std::atoi(f[0].c_str()), v.total = std::atoi(f[1].c_str());
        break;
      case 'R': {
        if (f.size() < 3 || f[0].empty()) break;
        ViewRow r;
        r.kind = ViewRow::Kind(f[0][0]);
        r.selected = f[0].find('s') != std::string::npos;
        r.dim = f[0].find('d') != std::string::npos;
        r.arrows = f[0].find('a') != std::string::npos;
        r.check = f[0].find('n', 1) != std::string::npos;  // (from 1: the kind letter is never 'n')
        r.label = f[1];
        r.value = f[2];
        v.rows.push_back(r);
        break;
      }
      case 'D': v.detail.push_back({f[0], false}); break;
      case 'W': v.detail.push_back({f[0], true}); break;
      case 'K':
        if (f.size() >= 2) v.hints.push_back({f[0], f[1]});
        break;
      case 'H':
        if (f.size() < 3 || f[2].size() != 2 * v.figure.cls.size()) break;
        v.figure.on = true;
        v.figure.selected = std::atoi(f[0].c_str());
        v.figure.off = f[1] == "1";
        for (size_t p = 0; p < v.figure.cls.size(); ++p) {
          v.figure.cls[p] = f[2][2 * p] >= '0' && f[2][2 * p] <= '7' ? f[2][2 * p] - '0' : -1;
          v.figure.owned[p] = f[2][2 * p + 1] == '+';
        }
        break;
    }
  }
  return v;
}
// Plain text of a view (logs, the capture's .txt, tests): "> LABEL: < VALUE >".
inline std::vector<std::string> PlainText(const View& v) {
  std::vector<std::string> out = {v.title, v.crumb};
  for (const auto& r : v.rows) {
    std::string s = r.selected ? "> " : "  ";
    s += r.label;
    if (!r.value.empty()) s += r.kind == ViewRow::kValue && r.arrows ? ": < " + r.value + " >" : ": " + r.value;
    if (r.kind == ViewRow::kGroup) s += " >";
    if (r.dim) s += " (INACTIVE)";
    out.push_back(s);
  }
  if (v.first > 0 || v.first + int(v.rows.size()) < v.total)
    out.push_back("ROWS " + std::to_string(v.first + 1) + "-" + std::to_string(v.first + int(v.rows.size())) + " OF " +
                  std::to_string(v.total));
  for (const auto& d : v.detail) out.push_back((d.second ? "! " : "") + d.first);
  std::string k;
  for (const auto& h : v.hints) k += (k.empty() ? "" : "  ") + h.first + ": " + h.second;
  if (!k.empty()) out.push_back(k);
  return out;
}

// ---- pixels ----------------------------------------------------------------------------------------------------------
// VR FONT: the text is quest_font.h (anti-aliased, proportional, compiled-in atlases) instead of an earlier port's 5x7
// bitmap font scaled 3-4x: rows Open Sans Condensed SemiBold (cap 25 px), breadcrumb / detail / footer / FPS counter
// the same face at cap 20 px, the header title Vice City FONT_HEADING (cap 34 px), the ammo on the gun the Syphon
// Filter 2 port's atlas (Vice City FONT_HEADING digits).

// Premultiplied RGBA8, sRGB-encoded (the overlay swapchain's format): colour (sRGB 0..255) at alpha a.
inline uint32_t Premultiplied(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
  auto channel = [&](uint32_t v) {
    const float c = float(v) / 255.0f;
    const float linear = (c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f)) * float(a) / 255.0f;
    const float encoded = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    return uint32_t(std::lround(std::clamp(encoded, 0.0f, 1.0f) * 255.0f));
  };
  return channel(r) | channel(g) << 8 | channel(b) << 16 | a << 24;
}

struct Image {
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> rgba;
  void Fill(int x0, int y0, int x1, int y1, uint32_t c) {
    x0 = std::max(x0, 0), y0 = std::max(y0, 0);
    x1 = std::min(x1, int(width)), y1 = std::min(y1, int(height));
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x) rgba[size_t(y) * width + size_t(x)] = c;
  }
  // `s` with the pen at x on `baseline`; returns the pen's end x
  int Text(const quest_font::Font& f, int x, int baseline, const std::string& s, quest_font::Rgb c) {
    return quest_font::DrawText(rgba.data(), int(width), int(height), f, x, baseline, s, c);
  }
};
using quest_font::Fit;
using quest_font::TextWidth;

// The panel's fixed size (every page the same size; quest_xr sizes the quad from the pixels: 1.25 m per 1100 px).
constexpr int kPanelW = 1080;
constexpr int kHeaderH = 78, kAccentH = 6, kCrumbY = 96, kRowsY = 132, kRowH = 42;
constexpr int kDetailY = kRowsY + kVisibleRows * kRowH + 12, kDetailH = 30;
constexpr int kFooterY = kDetailY + 12 + kDetailLines * kDetailH + 6, kFooterH = 54;
constexpr int kPanelH = kFooterY + kFooterH;
constexpr int kMarginX = 36;
constexpr int kArrowGap = 14;  // between a value and its < >
constexpr int kFigureX = 632, kFigureW = 436;  // HOLSTERS page: the figure right of the rows (they end 10 px before it)

// GTA IV-ish palette (sRGB): off-white text, the frontend's light blue, dark translucent panel. Fills are premultiplied
// pixels, text colours opaque sRGB (quest_font blends them by coverage).
struct Palette {
  uint32_t panel = Premultiplied(12, 14, 18, 222), stripe = Premultiplied(20, 23, 29, 226),
           header = Premultiplied(22, 28, 36, 240), accent = Premultiplied(92, 160, 220, 255),
           footer = Premultiplied(7, 9, 12, 236), line = Premultiplied(52, 62, 76, 255),
           bar = Premultiplied(134, 192, 236, 255), bar_edge = Premultiplied(60, 124, 188, 255),
           track = Premultiplied(40, 46, 56, 255);
  quest_font::Rgb title{242, 240, 232}, text{232, 232, 226}, value{176, 206, 234}, arrow{92, 160, 220},
      dim{118, 124, 132}, crumb{140, 172, 204}, sel_text{10, 14, 22}, sel_arrow{24, 60, 110}, detail{186, 192, 200},
      warn{242, 196, 92}, key{150, 204, 244}, word{206, 206, 200},
      // CHECK NOW rows: green label on the dark panel, a dark green label + a green tab on the selected (light) bar
      check{128, 236, 120}, sel_check{8, 84, 20};
  uint32_t check_tab = Premultiplied(56, 190, 72, 255);
};
inline const Palette& Colors() {
  static const Palette p;
  return p;
}

inline Image RasterizeView(const View& v, uint32_t max_width, uint32_t max_height) {
  const Palette& c = Colors();
  const quest_font::Font &body = quest_font::Body(), &small = quest_font::Small(), &heading = quest_font::Heading();
  Image img;
  img.width = std::min(uint32_t(kPanelW), max_width);
  img.height = std::min(uint32_t(kPanelH), max_height);
  img.rgba.assign(size_t(img.width) * img.height, c.panel);
  const int W = kPanelW;
  // header strip + accent bar + title (left, Vice City FONT_HEADING) + a "GTA IV" tag (right)
  img.Fill(0, 0, W, kHeaderH, c.header);
  img.Fill(0, kHeaderH, W, kHeaderH + kAccentH, c.accent);
  const int title_base = (kHeaderH + heading.cap) / 2;
  const std::string tag = "GTA IV";
  const int tag_w = TextWidth(heading, tag);
  img.Text(heading, kMarginX, title_base, Fit(heading, v.title, W - 2 * kMarginX - tag_w - 40), c.title);
  img.Text(heading, W - kMarginX - tag_w, title_base, tag, c.crumb);
  // breadcrumb (centred between the accent bar and the rows)
  const int crumb_base = (kHeaderH + kAccentH + kRowsY + small.cap) / 2;
  img.Text(small, kMarginX, crumb_base, Fit(small, v.crumb, W - 2 * kMarginX), c.crumb);
  // rows
  const int row_base = (kRowH + body.cap) / 2;
  const int bar_right = v.figure.on ? kFigureX - 10 : W - 12;
  const int right = v.figure.on ? bar_right - 14 : W - kMarginX - 12;  // room for the scroll bar
  const int lt_w = TextWidth(body, "<"), gt_w = TextWidth(body, ">");
  for (size_t i = 0; i < v.rows.size() && int(i) < kVisibleRows; ++i) {
    const ViewRow& r = v.rows[i];
    const int y = kRowsY + int(i) * kRowH;
    if (r.selected) {
      img.Fill(12, y + 2, bar_right, y + kRowH - 2, c.bar);
      img.Fill(12, y + 2, 21, y + kRowH - 2, r.check ? c.check_tab : c.bar_edge);  // a darker tab on the left of the bar
    } else if ((v.first + int(i)) % 2) {
      img.Fill(12, y + 2, bar_right, y + kRowH - 2, c.stripe);
    }
    if (r.check && !r.selected) img.Fill(12, y + 2, 18, y + kRowH - 2, c.check_tab);  // CHECK NOW: a green tab
    const quest_font::Rgb label_c = r.check ? (r.selected ? c.sel_check : c.check) : r.selected ? c.sel_text : r.dim ? c.dim : c.text;
    const quest_font::Rgb value_c = r.selected ? c.sel_text : r.dim ? c.dim : c.value;
    const quest_font::Rgb arrow_c = r.selected ? c.sel_arrow : c.arrow;
    // value (right-aligned), with < > for value rows / options, > for groups
    int value_left = right;
    if (r.kind == ViewRow::kGroup) {
      value_left -= gt_w;
      img.Text(body, value_left, y + row_base, ">", arrow_c);
      value_left -= 2 * kArrowGap;
      const std::string blurb = Fit(body, r.value, 520);
      value_left -= TextWidth(body, blurb);
      img.Text(body, value_left, y + row_base, blurb, r.selected ? c.sel_text : c.dim);
    } else if (!r.value.empty()) {
      const std::string val = Fit(body, r.value, v.figure.on ? 360 : 560);
      if (r.arrows) {
        value_left -= gt_w;
        img.Text(body, value_left, y + row_base, ">", arrow_c);
        value_left -= kArrowGap;
      }
      value_left -= TextWidth(body, val);
      img.Text(body, value_left, y + row_base, val, value_c);
      if (r.arrows) {
        value_left -= kArrowGap + lt_w;
        img.Text(body, value_left, y + row_base, "<", arrow_c);
      }
    }
    const int label_x = kMarginX;
    img.Text(body, label_x, y + row_base, Fit(body, r.label, value_left - label_x - 24), label_c);
  }
  if (v.figure.on)
    quest_holster_figure::Draw(img.rgba.data(), int(img.width), int(img.height), v.figure, kFigureX, kFigureW, kRowsY + 6);
  // scroll bar (only when the page has more rows than the window)
  if (v.total > kVisibleRows) {
    const int x0 = W - kMarginX + 6, x1 = x0 + 9, top = kRowsY + 2, h = kVisibleRows * kRowH - 4;
    img.Fill(x0, top, x1, top + h, c.track);
    const int t0 = top + h * v.first / v.total, t1 = top + h * std::min(v.total, v.first + kVisibleRows) / v.total;
    img.Fill(x0, t0, x1, std::max(t1, t0 + 12), c.accent);
  }
  // detail lines
  img.Fill(kMarginX - 12, kDetailY, W - kMarginX + 12, kDetailY + 3, c.line);
  for (size_t i = 0; i < v.detail.size() && int(i) < kDetailLines; ++i)
    img.Text(small, kMarginX, kDetailY + 12 + int(i) * kDetailH + (kDetailH + small.cap) / 2,
             Fit(small, v.detail[i].first, W - 2 * kMarginX), v.detail[i].second ? c.warn : c.detail);
  // footer: button (light blue) + word (off-white), centred
  img.Fill(0, kFooterY, W, kPanelH, c.footer);
  img.Fill(0, kFooterY, W, kFooterY + 3, c.line);
  constexpr int kKeyGap = 10, kHintGap = 40;
  int total = 0;
  for (const auto& h : v.hints) total += TextWidth(small, h.first) + kKeyGap + TextWidth(small, h.second) + kHintGap;
  if (total) total -= kHintGap;
  int x = std::max(kMarginX / 2, (W - total) / 2);
  const int fy = kFooterY + 3 + (kFooterH - 3 + small.cap) / 2;
  for (const auto& h : v.hints) {
    x = img.Text(small, x, fy, h.first, c.key) + kKeyGap;
    x = img.Text(small, x, fy, h.second, c.word) + kHintGap;
  }
  // round the panel's corners (radius 14: transparent outside)
  const int R = 14;
  for (int y = 0; y < R; ++y)
    for (int xx = 0; xx < R; ++xx) {
      const int dx = R - xx, dy = R - y;
      if (dx * dx + dy * dy <= R * R) continue;
      const int ys[2] = {y, int(img.height) - 1 - y}, xs[2] = {xx, int(img.width) - 1 - xx};
      for (int a : ys)
        for (int b : xs)
          if (a >= 0 && b >= 0 && a < int(img.height) && b < int(img.width)) img.rgba[size_t(a) * img.width + size_t(b)] = 0;
    }
  return img;
}

// The plain panel (the FPS counter): off-white text on a dark background, a "> " line highlighted. Small font (cap 20 px,
// about the old 5x7 x3 21 px), kPlainLineH px per line.
constexpr uint32_t kPlainBorder = 3, kPlainPad = 12, kPlainLineH = 30;
inline Image RasterizePlain(const std::vector<std::string>& lines, uint32_t max_width, uint32_t max_height) {
  const quest_font::Font& f = quest_font::Small();
  Image out;
  int text_w = 1;
  for (const auto& l : lines) text_w = std::max(text_w, TextWidth(f, l));
  out.width = std::clamp(uint32_t(text_w) + 2 * kPlainPad, 32u, max_width);
  out.height = std::clamp(uint32_t(lines.size()) * kPlainLineH + 2 * kPlainPad - 6, 32u, max_height);
  const uint32_t background = Premultiplied(16, 18, 24, 216), border = Premultiplied(96, 104, 120, 232),
                 highlight = Premultiplied(40, 72, 120, 240);
  out.rgba.assign(size_t(out.width) * out.height, background);
  const uint32_t kS = kPlainBorder;
  for (uint32_t y = 0; y < out.height; ++y)
    for (uint32_t x = 0; x < out.width; ++x)
      if (x < kS || y < kS || x >= out.width - kS || y >= out.height - kS) out.rgba[size_t(y) * out.width + x] = border;
  for (size_t row = 0; row < lines.size(); ++row) {
    if (lines[row].rfind("> ", 0) != 0) continue;
    const uint32_t top = kPlainPad - 3 + uint32_t(row) * kPlainLineH;
    const uint32_t bottom = std::min(out.height - kS, top + kPlainLineH);
    for (uint32_t y = top; y < bottom; ++y)
      for (uint32_t x = kS; x < out.width - kS; ++x) out.rgba[size_t(y) * out.width + x] = highlight;
  }
  for (size_t row = 0; row < lines.size(); ++row)
    out.Text(f, int(kPlainPad), int(kPlainPad) + int(row) * int(kPlainLineH) + (int(kPlainLineH) - 6 + f.cap) / 2 - 2,
             lines[row], {255, 255, 255});
  return out;
}

// ---- AMMO ON GUN text (HUD MODE RDR1; quest_hud.h AmmoText -> xr_hud_presenter.inc) --------------------------------
// The counter of the Syphon Filter 2 VR port (quest_font::DrawAmmo) in AMMO COLOUR on a transparent canvas of fixed
// size (the quad's physical width is AmmoParams.width x AMMO SIZE, so the size never re-rasterizes). Lines for
// quest_xr's
// UpdateOverlay: one line "\x02" + colour digit + text.
constexpr int kAmmoCanvasW = 256, kAmmoCanvasH = 48, kAmmoCellH = 32;  // 1:1 with the 32 px atlas cells
constexpr char kAmmoMark = '\x02';
inline const std::vector<const char*>& AmmoColourNames() {
  static const std::vector<const char*> v = {"WHITE", "YELLOW", "ORANGE", "RED", "GREEN", "CYAN", "BLUE"};
  return v;
}
// WHITE = today's ammo text; GREEN = the default of the Vice City / SF2 VR ports (90, 235, 120).
inline quest_font::Rgb AmmoColour(int index) {
  static const quest_font::Rgb v[] = {{255, 255, 255}, {250, 214, 64}, {255, 146, 36}, {236, 56, 48},
                                      {90, 235, 120},  {72, 220, 236}, {88, 148, 255}};
  return v[std::clamp(index, 0, int(sizeof(v) / sizeof(v[0])) - 1)];
}
inline const std::vector<const char*>& AmmoSizeNames() {
  static const std::vector<const char*> v = {"75%", "100%", "125%", "150%", "200%"};
  return v;
}
inline float AmmoSizeScale(int index) {
  static const float v[] = {0.75f, 1.0f, 1.25f, 1.5f, 2.0f};
  return v[std::clamp(index, 0, int(sizeof(v) / sizeof(v[0])) - 1)];
}
inline std::vector<std::string> EncodeAmmo(const std::string& text, int colour) {
  return {std::string(1, kAmmoMark) + char('0' + std::clamp(colour, 0, 9)) + text};
}
inline bool IsAmmoLines(const std::vector<std::string>& lines) {
  return lines.size() == 1 && lines[0].size() >= 2 && lines[0][0] == kAmmoMark;
}
inline Image RasterizeAmmo(const std::string& text, int colour, uint32_t max_width, uint32_t max_height) {
  Image img;
  img.width = std::min(uint32_t(kAmmoCanvasW), max_width);
  img.height = std::min(uint32_t(kAmmoCanvasH), max_height);
  img.rgba.assign(size_t(img.width) * img.height, 0u);
  quest_font::DrawAmmo(img.rgba.data(), int(img.width), int(img.height), text, kAmmoCellH, AmmoColour(colour));
  return img;
}
inline Image RasterizeAmmoLines(const std::vector<std::string>& lines, uint32_t max_width, uint32_t max_height) {
  return RasterizeAmmo(lines[0].substr(2), lines[0][1] - '0', max_width, max_height);
}
// A PPM (P6) of a premultiplied panel over a flat grey (what the panel looks like over a mid-dark scene): blended in
// linear light like the compositor does with the sRGB swapchain.
inline std::string Ppm(const Image& img, uint32_t backdrop = 0x303030u) {
  std::string out = "P6\n" + std::to_string(img.width) + " " + std::to_string(img.height) + "\n255\n";
  out.reserve(out.size() + size_t(img.width) * img.height * 3);
  const quest_font::Lut& l = quest_font::L();
  for (uint32_t p : img.rgba) {
    const float keep = 1.0f - float(p >> 24) / 255.0f;
    for (int ch = 0; ch < 3; ++ch) {
      const float lin = l.dec[(p >> (8 * ch)) & 255u] + l.dec[(backdrop >> (8 * ch)) & 255u] * keep;
      out.push_back(char(l.enc[std::clamp(int(lin * 4096.0f + 0.5f), 0, 4096)]));
    }
  }
  return out;
}

}  // namespace quest_menu_logic
