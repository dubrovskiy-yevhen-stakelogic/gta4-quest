// The welcome window and the GPU boost notice at run time (rules, text and drawing: quest_welcome_logic.h).
//
// The window uses the VR menu's path: menu::Visible / Lines / Rasterize / HandleInput ask here first, so every module that
// stands back while the VR menu is open (hands, holsters, weapons, locomotion, wheel) does so for the window too.
// Unattended checks:
//   debug.gta4.vr_welcome 0       never show anything (honoured from the launch on)
//   debug.gta4.vr_welcome 1 / 2   set while the game runs: the window / the notice at the next gameplay moment
//   debug.gta4.vr_welcome_boost   0 off, 1 on, 2 switched off in the menu: the boost state shown instead of the real one
//   <files>/vr_welcome_capture_request -> <files>/vr_welcome_capture_<n>.ppm / .txt while either is up
// Log: tag GTA4XR, "welcome: ...".
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "quest_menu.h"

namespace quest_welcome {
struct Moment;
}

namespace quest_xr {
namespace welcome {

// XR thread. Start: once, with the app's files folder.
void Init(const std::string& files_dir);
// Every XR frame; after the launch's window or notice is over: one clock read and one compare. `panel_free`: no other
// panel, no theater, the session is focused (asked for only while Pending).
bool Pending();
void Frame(bool panel_free);
// Every pad sample the VR menu would get. True while the window has the pad.
bool TakesPad(bool a);
std::vector<std::string> Lines(uint64_t* generation);
// False when the lines are not of the window or the notice.
bool Rasterize(const std::vector<std::string>& lines, uint32_t max_width, uint32_t max_height, menu::Pixels* out);
bool NoticeUp();
std::vector<std::string> NoticeLines(uint64_t* generation);

// Any thread, a relaxed load.
bool Open();  // the window: the game stands still
// Title's main thread: whether a moment is wanted, and its answer.
bool WantsMoment();
void SetMoment(const quest_welcome::Moment& moment);

}  // namespace welcome
}  // namespace quest_xr
