// VR-MENU-NAV: the Touch controllers as a plain Xbox 360 pad while the GAME's own menu (the pause menu / frontend: Map,
// Brief, Stats, Controls, Audio, Display, Game) is on screen. Pure (std only): quest_xr.cpp TouchPad::Read (XR thread)
// and ReadPad (game thread), quest/vr/gta4_vr_actions.cpp and the host test quest/xr/tests/quest_frontend_pad_tests.cpp
// (bash quest/xr/tests/run_quest_frontend_pad_tests.sh).
//
// Why (menu items switched at random; the highlight stayed on the first item), from the code:
//  * The frontend's direction events (generated sub_8224FFC8, gta4_recomp.10.cpp, events 0..3) read the LEFT STICK through
//    the actions 72 / 73 (sub_822B7958: dead zone + rescale, -128..127) and fire only on the poll the main axis crosses
//    +-10 (previous value at control +4204 / +4208 on the other side) AND the other axis is within +-9 at that poll. A
//    Touch thumbstick pushed "up" a little off-axis fails the cross-axis test on its first deflected poll and then never
//    crosses again while held: no step; a push nearer 45 deg fires the other axis (next / previous TAB): "random". The
//    D-pad route of the same events (actions 64..67) has no cross-axis rule, but the Touch controllers have no D-pad.
//  * In the driver's seat the C1 wheel rules (quest_drive_grip.h: A -> handbrake RB, B + one grip -> LB, grips never LB /
//    RB) are published by the camera hook, which keeps running in the pause menu: A (select) reached the game as RB =
//    the next tab (upstream ProcessPauseTabShoulders), so the highlight never entered a list.
//  * HOLSTERS / the weapon trigger swap / the scope LT withhold / the VR turn and the wheel grab ran in the menu too.
// What (FrontendRoute below): while the frontend is up the game gets the real Touch buttons (grips = LB / RB, A / B /
// X / Y / clicks / MENU tap = Start / MENU-hold layer = D-pad and Back), the physical triggers, the right stick raw
// (radial 0.20 dead zone) and the LEFT stick snapped to one axis (StickNav: engage 0.50, release 0.30, switch only when
// the other axis leads by 0.25) - each push = one clean crossing on one axis = exactly one game step at the game's own
// rate (no repeat of ours); the MAP page (screen 3: the cursor pans with the stick) keeps the raw stick. Buttons /
// triggers already held when the menu opens stay off until released once (EntryMask, RDR1 ControllerPolicy re-arm); a
// left stick held into the menu gives no direction until it rests once (FrontendRoute::stick_blocked).
// The VR side (turn, locomotion, wheel, holsters, throws) sees neutral sticks / grips / triggers while the menu is up.
// debug.gta4.vr_menu_pad 0 = the old path (read once a second).
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace quest_frontend_pad {

// XInput button bits (quest_xr.cpp kDpadUp...; static_assert there).
inline constexpr uint16_t kDpadUp = 0x0001, kDpadDown = 0x0002, kDpadLeft = 0x0004, kDpadRight = 0x0008,
                          kStart = 0x0010, kBack = 0x0020, kL3 = 0x0040, kR3 = 0x0080, kLB = 0x0100, kRB = 0x0200,
                          kA = 0x1000, kB = 0x2000, kX = 0x4000, kY = 0x8000;
// Held into the menu = masked until released (Start / Back / D-pad pass: the Start that opened the menu, the MENU layer).
inline constexpr uint16_t kMaskable = kA | kB | kX | kY | kLB | kRB | kL3 | kR3;
inline constexpr uint8_t kTriggerRest = 38;  // 0.15 * 255 (RDR1 ControllerPolicy rest)
inline constexpr uint32_t kMapScreen = 3;    // the frontend screen word u32 0x82BFA124 (gta4_input_hooks.cpp kMapScreen)

// ---- the game thread's frontend word (gta4_input_hooks.cpp sub_828CCD60 after CaptureEpoch -> Gta4VrFrontendNote) ----
// bit 0 upstream frontend_active (pause menu outside its open / close transitions 2 / 6, or a non-pause frontend widget:
// sub_8224EEF8), bit 1 map_active (frontend && screen 3), bit 2 pause visible (u8 0x82BFA144); bits 8.. the screen word.
inline constexpr uint32_t kGameFrontend = 1u, kGameMap = 2u, kGamePause = 4u;
// The word itself is stored in librexruntime (quest_xr::SetGameFrontend / GameFrontendWord, quest_head.h): an inline
// variable here would be two copies, one in libmain.so (the game thread's writer) and one in librexruntime.so (the XR
// reader) - both export it as a weak symbol and each library binds its own.
inline constexpr int64_t kGameFreshMs = 250;
inline constexpr uint32_t GameWord(bool frontend, bool map, bool pause, uint32_t screen) noexcept {
  return (frontend ? kGameFrontend : 0u) | (map ? kGameMap : 0u) | (pause ? kGamePause : 0u) | ((screen & 0xFFFFFFu) << 8);
}
// The word if fresh, else 0 (no note for 250 ms = no game poll = no claim).
inline constexpr uint32_t FreshWord(uint32_t word, int64_t note_ms, int64_t now_ms) noexcept {
  if (!note_ms) return 0;
  const int64_t age = now_ms - note_ms;
  return age >= -kGameFreshMs && age <= kGameFreshMs ? word : 0u;
}

// ---- the XR thread's decision ----------------------------------------------------------------------------------------
// raw: quest_theater::RawSticks (pause menu visible or loading screen, read straight from guest memory by the XR thread);
// game: FreshWord(...); screen: the XR read of the screen word. map = the MAP page (raw left stick there).
struct Frontend {
  bool on = false, map = false;
};
inline constexpr Frontend Decide(bool raw, bool pause_visible, uint32_t screen, uint32_t game) noexcept {
  Frontend f;
  f.on = raw || (game & kGameFrontend) != 0;
  if (!f.on) return f;
  f.map = (game & kGameFrontend) ? (game & kGameMap) != 0 : pause_visible && screen == kMapScreen;
  return f;
}

// ---- the left stick: one axis at a time, with hysteresis ------------------------------------------------------------
enum class Dir : uint8_t { None, Up, Down, Left, Right };
inline constexpr const char* kDirNames[] = {"NONE", "UP", "DOWN", "LEFT", "RIGHT"};
struct NavTuning {
  float engage = 0.50f;   // a direction starts when its axis reaches this
  float release = 0.30f;  // ... and ends below this
  float margin = 0.25f;   // the other axis must lead by this to take over while engaged
};
struct NavCounters {
  uint64_t engages = 0, switches = 0, releases = 0, nonfinite = 0;
  uint64_t dir[5] = {};  // engages per direction
};
class StickNav {
  Dir dir_ = Dir::None;

  static Dir Dominant(float x, float y) noexcept {
    if (std::fabs(y) >= std::fabs(x)) return y >= 0.0f ? Dir::Up : Dir::Down;
    return x >= 0.0f ? Dir::Right : Dir::Left;
  }
  // The stick along d's direction (positive = toward d).
  static float Along(Dir d, float x, float y) noexcept {
    switch (d) {
      case Dir::Up: return y;
      case Dir::Down: return -y;
      case Dir::Right: return x;
      case Dir::Left: return -x;
      default: return 0.0f;
    }
  }
  static bool Vertical(Dir d) noexcept { return d == Dir::Up || d == Dir::Down; }

 public:
  NavCounters c{};
  Dir dir() const noexcept { return dir_; }
  void reset() noexcept { dir_ = Dir::None; }
  // x right, y up (OpenXR). Returns the direction held this sample.
  Dir Step(float x, float y, const NavTuning& t = {}) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y)) {
      ++c.nonfinite;
      if (dir_ != Dir::None) ++c.releases;
      dir_ = Dir::None;
      return dir_;
    }
    const float big = std::max(std::fabs(x), std::fabs(y));
    if (dir_ == Dir::None) {
      if (big >= t.engage) {
        dir_ = Dominant(x, y);
        ++c.engages;
        ++c.dir[unsigned(dir_)];
      }
      return dir_;
    }
    const float along = Along(dir_, x, y);
    const float other = Vertical(dir_) ? std::fabs(x) : std::fabs(y);
    if (along < t.release) {  // let go (or pushed the other way / sideways past the centre)
      ++c.releases;
      dir_ = Dir::None;
      if (big >= t.engage) {  // straight into another direction without a neutral sample
        dir_ = Dominant(x, y);
        ++c.engages;
        ++c.dir[unsigned(dir_)];
      }
      return dir_;
    }
    if (other > along + t.margin) {  // the thumb rolled over to the other axis
      dir_ = Dominant(x, y);
      ++c.switches;
      ++c.engages;
      ++c.dir[unsigned(dir_)];
    }
    return dir_;
  }
};
// The snapped stick the game sees: full deflection on one axis, the other exactly 0.
inline void Snapped(Dir d, float* x, float* y) noexcept {
  *x = d == Dir::Right ? 1.0f : d == Dir::Left ? -1.0f : 0.0f;
  *y = d == Dir::Up ? 1.0f : d == Dir::Down ? -1.0f : 0.0f;
}

// Radial dead zone (the right stick in the menu: no drift scroll); outside it the value is unchanged (the game rescales).
inline void RadialDeadZone(float* x, float* y, float dz) noexcept {
  if (!std::isfinite(*x) || !std::isfinite(*y) || std::hypot(*x, *y) < dz) *x = *y = 0.0f;
}

// ---- held into the menu: off until released once (RDR1 runtime/ControllerInput.h ControllerPolicy) ------------------
struct EntryMask {
  bool primed = false, was = false;
  uint16_t held = 0;
  bool lt = false, rt = false;
  uint64_t entries = 0, masked_polls = 0;
  void Step(bool frontend, uint16_t* buttons, uint8_t* left_trigger, uint8_t* right_trigger) noexcept {
    if (!primed) {  // the first sample sets the context (a launch straight into a loading screen masks nothing)
      primed = true;
      was = frontend;
    } else if (frontend && !was) {
      held = uint16_t(*buttons & kMaskable);
      lt = *left_trigger > kTriggerRest;
      rt = *right_trigger > kTriggerRest;
      ++entries;
    }
    was = frontend;
    if (!frontend) {
      held = 0;
      lt = rt = false;
      return;
    }
    held = uint16_t(held & *buttons);  // a masked button that let go is free again
    if (*left_trigger <= kTriggerRest) lt = false;
    if (*right_trigger <= kTriggerRest) rt = false;
    if (held || lt || rt) ++masked_polls;
    *buttons = uint16_t(*buttons & ~held);
    if (lt) *left_trigger = 0;
    if (rt) *right_trigger = 0;
  }
};

// ---- one menu pad (XR thread): the real Touch pad in, the pad the game gets out ---------------------------------------
struct MenuPad {
  uint16_t buttons = 0;  // the real buttons: Touch A / B / X / Y / clicks, grips = LB / RB, MENU tap Start, MENU layer
  uint8_t left_trigger = 0, right_trigger = 0;  // the physical triggers
  float lx = 0, ly = 0, rx = 0, ry = 0;         // the sticks (after the test injections), x right, y up
};
struct RouteTuning {
  NavTuning nav{};
  float right_dz = 0.20f;
};
class FrontendRoute {
 public:
  StickNav nav;
  EntryMask mask;
  RouteTuning tuning{};
  uint64_t polls = 0, map_polls = 0, blocked_polls = 0;
  Dir last_dir = Dir::None;
  bool stick_blocked = false;  // the left stick was deflected when the menu opened: no direction until it rests once
  bool dir_changed = false;  // the last Step changed the left stick's direction (the caller logs it)
  // frontend false: nothing changes (the caller sends its gameplay pad) and the state resets for the next menu.
  MenuPad Step(const MenuPad& real, Frontend fe) noexcept {
    MenuPad out = real;
    dir_changed = false;
    const uint64_t entries = mask.entries;
    mask.Step(fe.on, &out.buttons, &out.left_trigger, &out.right_trigger);
    if (!fe.on) {
      if (nav.dir() != Dir::None) dir_changed = true;
      nav.reset();
      last_dir = Dir::None;
      stick_blocked = false;
      return real;
    }
    ++polls;
    // a stick held into the menu (walking when the pause opened) is no push: it must rest once (RDR1 whole-pad re-arm)
    const bool deflected = !(std::isfinite(real.lx) && std::isfinite(real.ly)) ||
                           std::max(std::fabs(real.lx), std::fabs(real.ly)) >= tuning.nav.release;
    if (mask.entries != entries) stick_blocked = deflected;
    else if (stick_blocked && !deflected) stick_blocked = false;
    if (fe.map) {  // the map's cursor pans with the analog stick: stock
      ++map_polls;
      if (nav.dir() != Dir::None) dir_changed = true;
      nav.reset();
      last_dir = Dir::None;
    } else if (stick_blocked) {
      ++blocked_polls;
      out.lx = out.ly = 0.0f;
      last_dir = Dir::None;
    } else {
      const Dir d = nav.Step(real.lx, real.ly, tuning.nav);
      dir_changed = d != last_dir;
      last_dir = d;
      Snapped(d, &out.lx, &out.ly);
    }
    RadialDeadZone(&out.rx, &out.ry, tuning.right_dz);
    return out;
  }
};

}  // namespace quest_frontend_pad
