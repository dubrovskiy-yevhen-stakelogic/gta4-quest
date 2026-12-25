// PAUSE ON SYSTEM MENU - the game stands still while the XR session is not FOCUSED (the Quest menu or another system
// window is over it, the headset is off).
//
// The title's own pause (generated code, TU8): CTimer has two pause bytes, user 0x82C6C2C1 (sub_8227FA90 sets,
// sub_8227FAA0 clears: the pause menu, and the controller alert sub_82219818 without a menu) and code 0x82C6C2C2
// (PAUSE_GAME). Game time (sub_8227FE40) and some 65 other functions stop for either byte. The script update sub_82204C70 and
// the audio update sub_822992D8 stop for the USER byte only, so that is the byte set here: missions, timers, speech and
// music stand still too, as in the pause menu, and no menu is opened.
//
// The welcome window (quest_welcome.h) holds the game with the same byte: In::hold, whatever the focus and the row say.
//
// Pure logic (std only); host test quest/xr/tests/quest_sys_pause_tests.cpp.
#pragma once

#include <cstdint>

namespace quest_sys_pause {

constexpr uint32_t kUserPause = 0x82C6C2C1;  // u8
constexpr uint32_t kCodePause = 0x82C6C2C2;  // u8

constexpr int kStateVisible = 4, kStateFocused = 5;  // XrSessionState
constexpr int64_t kLostMs = 300;      // focus must be gone this long
constexpr int64_t kPlayingMs = 3000;  // the script tick with a valid player is at most this old

struct In {
  int64_t now_ms = 0;
  bool enabled = false;     // the row and debug.gta4.sys_pause
  bool hold = false;        // a panel of ours that the player must answer is open
  int session = 0;          // XrSessionState, 0 = none yet
  bool user_pause = false, code_pause = false;
  bool menu = false;        // the frontend is drawn (its exit transitions too)
  bool loading = false;
  bool network = false;     // a multiplayer session: the title does not pause then
  bool playing = false;     // a player exists and the scripts ran a moment ago (false in the intro)
};

enum class Act {
  kNone,
  kPause,   // set the user byte
  kResume,  // clear the user byte
};

class Machine {
 public:
  bool owned() const { return owned_; }

  Act Step(const In& in) {
    const bool focused = in.session == kStateFocused;
    if (focused) {
      seen_focus_ = true;
      lost_ms_ = -1;
    } else if (lost_ms_ < 0) {
      lost_ms_ = in.now_ms;
    }
    if (owned_) {
      if (in.menu || !in.user_pause) {  // the player's pause menu is up, or the title ended the pause: not ours any more
        owned_ = false;
        lost_ms_ = focused ? -1 : in.now_ms;
        return Act::kNone;
      }
      if ((!in.hold && (focused || !in.enabled)) || in.loading || in.network) {
        owned_ = false;
        return Act::kResume;
      }
      return Act::kNone;
    }
    if (!in.hold && (!in.enabled || focused || !seen_focus_ || in.now_ms - lost_ms_ < kLostMs)) return Act::kNone;
    if (in.user_pause || in.code_pause || in.menu || in.loading || in.network || !in.playing) return Act::kNone;
    owned_ = true;
    return Act::kPause;
  }

  // The title set the user pause itself while ours was on (the pause menu opens, the controller alert): it is the
  // title's now, and the title clears it.
  void TitlePaused() { owned_ = false; }

 private:
  bool owned_ = false, seen_focus_ = false;
  int64_t lost_ms_ = -1;
};

// ms to sleep in one main loop pass while our pause is on. Not shown (headset off): 50, or the loop would spin through
// frames nobody sees. Shown behind the system window: hold_ms (debug.gta4.sys_pause_hold_ms). The world stands still, so
// the game gives the cores and the GPU to the window: 0 -> 60 ms took 107 -> 58 % of a core and 12.2 -> 6.3 ms GPU per
// frame on the Quest 3.
constexpr int kHoldMs = 60;
constexpr int64_t SleepMs(int session, int hold_ms) {
  if (session < kStateVisible) return 50;
  return hold_ms < 0 ? 0 : hold_ms > 200 ? 200 : hold_ms;
}

// debug.gta4.sys_pause: "0" off, "1" on, anything else = the row.
constexpr bool Enabled(const char* prop, int row) {
  if (prop && prop[0] == '0') return false;
  if (prop && prop[0] == '1') return true;
  return row != 0;
}

}  // namespace quest_sys_pause
