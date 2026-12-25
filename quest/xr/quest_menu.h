// VR menu (after an earlier port' menus); VR MENU 2 (quest_menu_logic.h).
//
// Hold the left MENU button for 1 s (without touching the stick: a held MENU
// with the stick is the game's D-pad layer) to open or close it; a short tap is
// still the game's Start (and closes the open menu). While it is open the game sees no input:
//   either stick up/down  - row (repeats while held); stick left/right does NOTHING
//   right / left trigger  - next / previous value (one step per press, clamped at the ends)
//   A - open the group / run the action / next value (wraps);  B - back (ROOT: close);  X / Y - previous / next group
// ROOT lists the groups (COMFORT & MOVEMENT, CAMERA & BODY, HANDS & WEAPONS, VEHICLES, HUD, GRAPHICS, PERFORMANCE,
// WORLD, CHEATS, ADVANCED) and RECENTER; a group lists only its rows (quest_menu_logic.h Tree).
// Every setting is saved in <files>/vr_settings.txt (key=value, keys unchanged by VR MENU 2) and applied at
// startup. The menu is drawn as a world-locked quad layer by quest_xr; the FPS
// counter as a small head-locked quad.
// Unattended tests: setprop debug.gta4.vrmenu <page | group name>, debug.gta4.vrmenu_nav "<steps>" (quest_menu.cpp
// Visible), <files>/vr_menu_capture_request -> <files>/vr_menu_capture_<n>.ppm / .txt.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "weapon_calib.h"

namespace quest_xr {
struct PadState;
namespace menu {

// XR thread, at session start: load and apply vr_settings.txt.
void Init(const std::string& files_dir);

// XR thread, every Touch poll: `raw` is the Touch state as the game pad would
// see it; `menu_held` the MENU button, `menu_chord` whether the hold was used
// as the D-pad layer. Returns true when the menu consumed the input (the game
// then gets an idle pad).
bool HandleInput(const PadState& raw, bool menu_held, bool menu_chord);

// Game thread (gta4_vr_holsters.cpp), on change: the weapon type owned per class (8, enum Socket order of
// quest/vr/gta4_vr_holsters_layout.h; 0 = none), shown on the HOLSTERS page beside the class.
void SetHolsterWeapons(const int types[8]);
// WEAPON CALIBRATION (weapon_calib.h). SetHeldWeapon: game thread, every camera frame: the weapon type in VR hand `hand`
// (0 left, 1 right), -1 = none. HeldCalibration: any thread; the calibration of the weapon held now (mirrored in the left
// hand), its hand and type, false when no weapon is held.
void SetHeldWeapon(int type, int hand);
bool HeldCalibration(quest_weapon_calib::Amounts* out, int* hand, int* type = nullptr);
// LIVE CALIBRATION (quest_calib_card.h) is on: Lines() is the small card, the menu still takes the pad.
bool LiveCalibration();

// Panel contents (any thread). The generation changes with the text.
bool Visible();
std::vector<std::string> Lines(uint64_t* generation);
// HELP CALIBRATION: the menu is open on a row that places the help panel: the presenter shows a sample.
bool HelpCalibrating(uint64_t* generation);
bool FpsVisible();
std::vector<std::string> FpsLines(uint64_t* generation);

// Premultiplied RGBA8 (sRGB-encoded) panel. The menu's Lines() (marked, quest_menu_logic.h Encode) are drawn in the
// GTA IV look; any other lines (FPS counter, HUD ammo) as before: white 5x7 text on a dark background, a "> " row
// highlighted.
struct Pixels {
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> rgba;
};
Pixels Rasterize(const std::vector<std::string>& lines, uint32_t max_width, uint32_t max_height);

// Statistics for the FPS counter.
void NoteGamePresent();          // game thread: one guest present
void NoteXrFrame(bool new_image);  // XR thread: one submitted XR frame
// vr-sw-live item 3 (xr_sw_state_logic.h): the AppSW state the SPACEWARP row and the FPS counter's XR line show (XR
// thread, on change only; quest_sws::State, `since_info` = XR frames since space-warp info was last chained).
// vr-sw-live item 4: latch_note = quest_swl::LatchNote (what of the live row needs a restart; the row's text lists it).
void SetSpaceWarpState(int state, uint32_t since_info, int latch_note = 0);

// In-process settings read by other modules (the debug.gta4.* setprops, when
// set, still win): "vrs" (0..3), "xr_sharpen" (-1 AUTO, 0..2; quest_taa_menu.h), "eye_margin" (deg),
// "force_hour" (-1 game clock, 0..23).
int Setting(const char* key, int fallback);
// vr-sw-live (unattended tests, debug.gta4.vr_sw_row): sets a row's value as a menu change does (the value, its apply,
// the redraw) but does NOT save vr_settings.txt; false = unknown key / value out of range.
bool SetForTest(const char* key, int value);
// VR-HUD3: sets a row as a menu change does (value, apply, redraw) AND saves vr_settings.txt (RDR1's R3 cutscene
// cycle saves like the menu row, GameXr.cpp:2930); `why` goes to the log. false = unknown key / value.
bool SetAndSave(const char* key, int value, const char* why);
// A row's saved index read straight from $HOME/vr_settings.txt, usable before Init (InitializeXr: launch-only rows such
// as "spacewarp"). No state; a missing file / key returns the fallback.
int SavedAtLaunch(const char* key, int fallback);
// -DEF (quest/cxvs/lamp_fast_logic.h): the GRAPHICS > LAMP FAST row (0 OFF, 1 ON) for the renderer plugin's read on
// every recorded frame: one relaxed atomic load, no lock. Before Init: the saved row (SavedAtLaunch, default ON).
int LampFastRow();
// -DEF (quest/deferred/taa_direct_logic.h): the GRAPHICS > TAA DIRECT row (0 OFF, 1 ON) for nd_taa.inc's prop block
// (every 64th TAA frame); lock-free like LampFastRow. Before Init: the saved row (default ON).
int TaaDirectRow();
// Q3S-PROF: the Quest 3S profile is on in this launch = one of its launch-only arm props is "1" (debug.gta4.cx558arm /
// cx546arm / cx536arm / cx537arm / cx477arm / cx252arm / cx305arm / cx89arm / cx83arm) or its live keys
// debug.gta4.cxfull "1" / cxf2 "1".."3" are set when it is first asked. Latched once per process (the menu rows act at
// startup; the test stand sets the launch props before the launch), logged once ("Q3SPROF on=1 off: ..."). While it is
// on, the players' rows whose paths meet the profile's act as OFF: HDR COPY SKIP (F2C, + gta4_quest_n1_f2_taa), WHOLE
// FRAME SKIP (WX0), M1 AUTO, SHADOW TAIL HOLD (A2), TAA DIRECT, LAMP FAST; the T4 TAA eye hook takes the profile's
// gate. Off (no such prop) = the players' line unchanged.
bool Quest3sProfile();
// Host tests only: force the latch (1 on, 0 off); -1 = read the props again at the next Quest3sProfile().
void SetQuest3sProfileForTest(int on);
// Q3S-KEEP: launch prop debug.gta4.q3s_keep = comma list of players' levers that keep their menu-row state under the
// 3S profile (read once, with the profile latch). Returnable (no code conflict with the profile's live paths): m1auto
// (M1 AUTO, dsys bit 2|0x20), a2hold (SHADOW TAIL HOLD, n3 6), wx0 (WHOLE FRAME SKIP, gta4_quest_n1_whole 1). Refused
// (logged with the reason): f2c (its CXF2 accept needs n1 3 and f2_key / edge / lite / band 0), n1_f2_taa / taa_direct
// / lamp_fast (no effect or covered by its own props). Unknown names: logged. Empty / unset prop, or the profile off =
// no keep (the line as before, bit for bit).
inline constexpr unsigned kQuest3sKeepM1Auto = 1u, kQuest3sKeepA2Hold = 2u, kQuest3sKeepWx0 = 4u;
// Pure: the keep bits of `list` (nullptr / "" = 0); `note` (optional) gets " keep: a,b refused: x (why) unknown: y"
// (each part only when nonempty; "" for an empty list).
unsigned Quest3sKeepParse(const char* list, std::string* note);
// Pure: the "off:" list of the Q3SPROF line = the seven names minus the kept ones.
std::string Quest3sOffList(unsigned keep);
// The latched keep bits (0 while the profile is off).
unsigned Quest3sKeep();
// Quest3sProfile() and `keep_bit` not kept: the row acts as OFF.
bool Quest3sOff(unsigned keep_bit);
// Host tests only: set the keep list as debug.gta4.q3s_keep would (nullptr = none); returns the note.
std::string SetQuest3sKeepForTest(const char* list);
// Cheats (game thread, gta4_vr_cheats.cpp): the next action chosen in the
// CHEATS page (key, option index), and its result for the menu status line.
// Toggles (god, never_wanted, weather) are read with Setting().
bool TakeCheat(std::string* key, int* option);
// VR TIME CHEAT: the game clock (hour * 60 + minute), published by the cheats tick for the SET GAME TIME row's "NOW
// hh:mm" note (the open menu redraws when it changes).
void SetGameClock(int minutes_of_day);
void CheatDone(const std::string& text);

// VR BOOKMARKS (quest/vr/gta4_vr_bookmark.cpp): the numbers shown by CHEATS > GO TO POSITION after LAST (newest first,
// at most 10; the option index k >= 1 is newest[k - 1]).
void SetBookmarkNumbers(const std::vector<int>& newest);
// The FPS counter's statistics now (game presents of the last second; XR rate; sysfs GPU / CPU / battery, -1 unknown).
struct Perf {
  double fps = 0, frame_ms = 0, worst_ms = 0, xr_hz = 0, xr_new = 0;
  int gpu_busy = -1, gpu_mhz = -1, cpu_mhz = -1, battery = -1;
};
Perf PerfNow();
// Every saved (non-action) row as "key:index,key:index,..." (the vr_settings.txt content in one token).
std::string SettingsSnapshot();

// VR HUD inset: XR thread publishes the frame rectangle both eyes see
// (normalized, y down) and the render frustum's half tangents; HudRect gives the
// HUD box (VR-FIXW P.5, quest_hud_inset.h: RDR1's HEAD HUD - HUD SIZE deg wide,
// 16:9, HUD UP/DOWN deg below the view axis, fit inside that rectangle;
// {0,0,0,0} until known or FULL FRAME = no inset).
void SetVisibleRect(float x0, float y0, float x1, float y1);
void SetRenderTan(float tan_w, float tan_h);
void HudRect(float out[4]);
// The lever debug.gta4.vr_hud_inset=old is live (the rect AND the fit: gta4_aspect_policy.h g_vr_hud_legacy_fit).
bool HudRectLegacy();
// TREE1 (quest/tree1/tree1_logic.h): the GRAPHICS > TREE LEAVES: ONE DRAW row (0 OFF, 1 ON) for the renderer's
// per-frame latch when debug.gta4.tree1 is empty: one relaxed atomic load. Before Init: the saved row.
int Tree1Row();

}  // namespace menu
}  // namespace quest_xr
