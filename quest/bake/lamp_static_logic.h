// STATIC LAMPS on the Quest 3: the VR menu row PERFORMANCE > STATIC LAMPS, its cvar value, and the launch property that
// overrides it. Std only: included by quest/xr/quest_menu.cpp (the rows), quest/bake/ bake_renderer.cpp (BakeMode) and
// the host tests (quest/xr/tests/xr_menu_tests.cpp, quest/bake/tests/ lamp_static_test.cpp).
//
// The lever: gta4_quest_bake 11 = the LIVE field (+ 8, quest/bake/live_field.h) with its aggregated specular (+ 2) and
// the field draw (+ 1): the static ps6 street lamps the game emits leave the title's lamp pairs and the N5 FAR list and
// are lit by ONE field draw per eye (cost independent of their number). Needs FAR LAMPS ON (live B). NOT exact by design
// (a look change: softer pools, the cone on a wall less sharp): static lamps as in Vice City, so that the scene is not
// dark.
//
// Two rows write gta4_quest_bake: BAKED NIGHT LIGHT (the files' field, 3) and STATIC LAMPS (the live field, 11). Each
// row passes its own new value and reads the other from the menu's values (a missing key = that row's default), so the
// startup order does not matter and switching one row never silently turns the other row's field off (a BAKED NIGHT
// LIGHT OFF wrote 0 and killed STATIC LAMPS while its row still said ON). STATIC LAMPS ON wins over BAKED NIGHT LIGHT
// ON. The field's SOURCE (live / files) is chosen once per process, at the first frame with gta4_quest_bake != 0
// (bake_renderer.cpp CityOpen): a switch between the two sources acts fully only after a restart; OFF -> ON -> OFF of
// one source acts at once (LiveActive: STATIC LAMPS OFF stops the live field at once whatever BAKED NIGHT LIGHT says).
//
// The property debug.gta4.lamp_static (read ONCE, at the first BakeMode() call of the process = a launch property):
// "1" = the live field on whatever the rows say (gta4_quest_bake 11); "0" = the live field off (a cvar with + 8 -> 0,
// a files value 1 / 3 stays); unset, empty or anything else = the rows / the cvar. For the price tool's arms
// (quest/tools/gpu6/ils_price.sh LEVER=prop PROPS_A=debug.gta4.lamp_static=0 PROPS_B=debug.gta4.lamp_static=1): a menu
// saved before has no lamp_static key, so without the property both arms would run the default ON.
#pragma once
#include <cstdint>

namespace quest_lamp_static {

inline constexpr const char* kRowKey = "lamp_static";
inline constexpr int kRowDefault = 1;  // ON (every measured gain ON behind a row)
inline constexpr const char* kBakeNightKey = "bake_night";
inline constexpr int kBakeNightDefault = 0;
inline constexpr const char* kCvar = "gta4_quest_bake";
inline constexpr const char* kProp = "debug.gta4.lamp_static";
inline constexpr uint32_t kLiveBit = 8u;
inline constexpr uint32_t kModeLive = 11u;   // live source + specular + draw
inline constexpr uint32_t kModeFiles = 3u;   // the files' field + specular (BAKED NIGHT LIGHT)

// gta4_quest_bake for the two rows (index 0 OFF / 1 ON each).
inline const char* BakeCvarValue(int bake_night, int lamp_static) {
  if (lamp_static == 1) return "11";
  if (bake_night == 1) return "3";
  return "0";
}
// A row writes at startup only when the composite is not 0 (a saved OFF + OFF boots with the cvar left alone, as before
// this row: benches keep their args.txt / live-cvar value).
inline bool WritesAtStartup(int bake_night, int lamp_static) { return lamp_static == 1 || bake_night == 1; }

// The property as __system_property_get gives it (len = its return value): -1 = unset / not "0" or "1", else 0 / 1.
inline int ParseProp(int len, const char* text) {
  if (len != 1 || !text) return -1;
  if (text[0] == '0') return 0;
  if (text[0] == '1') return 1;
  return -1;
}
// BakeMode(): the cvar unless the property is set.
inline uint32_t PickMode(int prop, uint32_t cvar) {
  if (prop == 1) return kModeLive;
  if (prop == 0) return (cvar & kLiveBit) ? 0u : cvar;
  return cvar;
}
// The live source (latched once per process by CityOpen) acts only while the mode carries the live bit: with the source
// latched live, STATIC LAMPS OFF + BAKED NIGHT LIGHT ON (composite 3) must turn the live field off at once, like OFF + OFF
// (RB F1: bake_renderer.cpp CityFrame and n5.inc bk_live checked only the latched source, so the field kept being built
// and drawn while the row said OFF). The files' field then stays off until a restart (one source per process).
inline bool LiveActive(uint32_t mode, bool live_source) { return live_source && (mode & kLiveBit) != 0; }
// The bake line's ls= token: where the live field's on / off came from.
inline const char* SourceTag(int prop) { return prop == 1 ? "prop1" : prop == 0 ? "prop0" : "row"; }

}  // namespace quest_lamp_static
