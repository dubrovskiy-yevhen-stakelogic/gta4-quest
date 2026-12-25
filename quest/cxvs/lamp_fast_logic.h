// The VR menu row GRAPHICS > LAMP FAST and the debug props it shares the two lamp levers with. Std only
// (graphics_system.cpp, quest_menu.cpp, host tests).
//
//   (cxmark, graphics_system.cpp cxmark::Begin, read on every recorded frame = hot):
//        debug.gta4.cxmark set (non-empty) -> exactly as before the row existed: "1" / "2" / "3" = that mode, anything
//        else ("0", "22", "x", ...) = 0. Empty -> the row: ON = 2 (apply), OFF = 0 (stock).
//   CXVS (CXVS2 lamp vertex shaders, graphics_system.cpp CxvsLatched, once per process = launch-only):
//        debug.gta4.cxvs set (non-empty) -> exactly as before: "2" = 2, anything else ("0" too) = 0. Empty -> the
//        row's SAVED value (menu::SavedAtLaunch on vr_settings.txt; no file / no key = ON): ON = 2, OFF = 0.
//
// `len` is __system_property_get's return value (0 = the prop is unset or empty), `text` the value it wrote.
// `row` is the row's index (0 OFF, 1 ON; anything but 1 counts as OFF).
#pragma once

#include <cstdint>

namespace quest_lamp_fast {

constexpr const char* kRowKey = "lamp_fast";
constexpr int kRowDefault = 1;

struct Pick {
  uint32_t mode = 0;
  bool from_prop = false;  // true: the debug prop decided (the row was not consulted)
};

inline const char* SrcName(const Pick& p) { return p.from_prop ? "prop" : "menu"; }

// The pre-row expression `len == 1 && text[0] >= '1' && text[0] <= '3' ? text[0] - '0' : 0` for a set prop.
inline Pick Cm1(int len, const char* text, int row) {
  Pick p;
  if (len > 0) {
    p.from_prop = true;
    p.mode = len == 1 && text[0] >= '1' && text[0] <= '3' ? uint32_t(text[0] - '0') : 0u;
  } else {
    p.mode = row == 1 ? 2u : 0u;
  }
  return p;
}

// CXVS2: the pre-row expression `len == 1 && text[0] == '2' ? 2 : 0` for a set prop.
inline Pick Cxvs(int len, const char* text, int row) {
  Pick p;
  if (len > 0) {
    p.from_prop = true;
    p.mode = len == 1 && text[0] == '2' ? 2u : 0u;
  } else {
    p.mode = row == 1 ? 2u : 0u;
  }
  return p;
}

}  // namespace quest_lamp_fast
