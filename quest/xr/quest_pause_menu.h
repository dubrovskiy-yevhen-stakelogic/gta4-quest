// The title's own pause menu (tab row + the list of the chosen tab) - the pure rules (std only).
// Hooks: quest/vr/gta4_vr_pause_menu.cpp, gta4_frontend_hooks.cpp SwitchPauseTab, gta4_input_hooks.cpp
// ProcessPauseTabShoulders. Host test: quest/xr/tests/quest_pause_menu_tests.cpp.
//
// Guest state (TU8). The menu has two modes: the TAB row owns the input (u8 kFrontend = 1, the highlighted tab is
// kFrontend + 24) or the LIST does (kFrontend = 0, the list widget of channel 0 has the input focus). A and B move
// between the modes through a transition (u32 kTransition: 9 enter, 10 leave); while it is not 0 the list is neither
// polled nor are its fades stepped. The page is the screen word; the rows of the list are rebuilt by sub_82256D08 for
// ONE channel only (0 the main list, 1 the save list, 3 dialogs, 4 messages).
//
// LB / RB are not tab buttons in the retail menu, the port adds them (on the Touch controllers they are the grips, which
// are easily squeezed inside a list). Two rules keep such a switch in step with the title:
//  * the rows of channel 0 are rebuilt, whatever list was built last (kMainListChannel);
//  * a switch waits for the running transition, and inside a list it first leaves the list the way B does (TabQueue):
//    otherwise the page changes under a list that keeps the input, with the old tab highlighted;
// And the list of a tab is shown at once: the retail stick step restarts a fade from alpha 0 (FadeShownAtOnce).
#pragma once

#include <cstdint>

namespace quest_pause_menu {

inline constexpr uint32_t kFrontend = 0x831D5278;       // u8: 1 = the tab row owns the input
inline constexpr uint32_t kFocusTab = kFrontend + 24;   // u32: the highlighted tab (a screen word)
inline constexpr uint32_t kScreen = 0x82BFA124;         // u32
inline constexpr uint32_t kTransition = 0x82BFA13C;     // u32
inline constexpr uint32_t kDialog = 0x82BFA140;         // u32: 1 / 2 = a confirmation owns the list
inline constexpr uint32_t kPauseVisible = 0x82BFA144;   // u8
inline constexpr uint32_t kFades = 0x82BFA148;          // 48-byte fade objects
inline constexpr uint32_t kFadeStride = 48;
inline constexpr uint32_t kChannelWidget = 0x82BFA10C;  // u32[5]: channel -> widget (-90 none)
inline constexpr uint32_t kWidgetPointers = 0x82CC7BD0; // u32[3]
inline constexpr uint32_t kWidgetActive = 0x82CC7BDC;   // u8[3]
inline constexpr uint32_t kWidgets = 3;
inline constexpr uint32_t kRowMark = 2984, kRowCount = 3020, kInputFocus = 3109, kSelected = 3196, kListAlpha = 3228;
inline constexpr uint32_t kMaxRows = 20;  // the row slots of a list widget
inline constexpr uint32_t kMapScreen = 3;
inline constexpr uint32_t kBackEvent = 11;              // sub_8224FFC8: the event sub_82152F30 leaves a list on
inline constexpr uint32_t kMainListChannel = 0;

struct Facts {
  bool visible = false;   // the pause menu is up
  bool tab_mode = false;  // the tab row owns the input, else the page (its list, the text of Brief, ...)
  uint32_t transition = 0, dialog = 0;
};

// ---- LB / RB ---------------------------------------------------------------------------------------------------------
enum class Act : uint8_t { kNone, kSwitch, kLeaveList };
struct TabQueue {
  static constexpr uint32_t kMaxPolls = 60;  // a press that found no moment for this long is dropped
  int pending = 0;                           // -1 previous tab, 1 next tab
  uint32_t age = 0;
  bool leaving = false;
  uint32_t presses = 0, switches = 0, waits = 0, leaves = 0, dropped = 0;

  void Reset() { pending = 0, age = 0, leaving = false; }
  // One pad poll. press: -1 / 0 / 1. `direction` is valid with kSwitch.
  Act Step(int press, const Facts& f, int* direction) {
    if (!f.visible) {
      Reset();
      return Act::kNone;
    }
    if (press) {
      ++presses;
      pending = press < 0 ? -1 : 1;
      age = 0;
    }
    if (!pending) return Act::kNone;
    if (f.dialog || ++age > kMaxPolls) {  // a confirmation keeps its page
      ++dropped;
      Reset();
      return Act::kNone;
    }
    if (f.transition) {
      ++waits;
      return Act::kNone;
    }
    if (f.tab_mode) {
      *direction = pending;
      ++switches;
      Reset();
      return Act::kSwitch;
    }
    if (!leaving) {
      leaving = true;
      ++leaves;
      return Act::kLeaveList;
    }
    ++waits;
    return Act::kNone;
  }
};

// ---- the fades of the lists ------------------------------------------------------------------------------------------
// sub_82252DA8 starts an alpha ramp in a fade object. Objects 1 and 2 carry the alpha of the main list and of the other
// lists. They are stepped only by sub_82259328, so a restarted or unstepped ramp is a list that takes input unseen.
// The map page keeps its ramp: sub_8214DBD0 covers the map with it until the cursor is placed.
constexpr bool FadeShownAtOnce(uint32_t object, uint32_t screen) {
  return screen != kMapScreen && (object == kFades + kFadeStride || object == kFades + 2 * kFadeStride);
}

// ---- the log's alarm ---------------------------------------------------------------------------------------------------
// Counts the stretches in which the main list has rows, no transition runs and its alpha stays near 0: a list that is
// there for the input but not for the eye. True once per stretch.
struct HiddenWatch {
  static constexpr int64_t kMs = 700;
  static constexpr uint32_t kAlpha = 32;
  int64_t since = 0;
  bool told = false;
  uint32_t count = 0;
  bool Step(const Facts& f, uint32_t screen, uint32_t rows, uint32_t alpha, int64_t now_ms) {
    if (!f.visible || f.transition || screen == kMapScreen || rows == 0 || alpha >= kAlpha) {
      since = 0;
      told = false;
      return false;
    }
    if (!since) since = now_ms;
    if (told || now_ms - since < kMs) return false;
    told = true;
    ++count;
    return true;
  }
};

}  // namespace quest_pause_menu
