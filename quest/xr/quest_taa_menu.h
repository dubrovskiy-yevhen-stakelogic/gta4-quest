// TAA: the VR menu's GRAPHICS > TAA row and GRAPHICS > TAA LITE SHARPNESS row -> the renderer's cvars
// (quest/deferred/nd_taa.inc). Std only: quest_menu.cpp and the host test
// quest/deferred/tests/nd_taa_tests.cpp include it.
//
// TAA row (TAA LITE): OFF / LITE / FULL, stored as the option index in vr_settings.txt (key "taa").
//   index 0 OFF  -> gta4_quest_taa 0
//   index 1 LITE -> gta4_quest_taa 3 (the RDR1 TAA LITE port: 8-bit history, centred 70 % area)
//   index 2 FULL -> gta4_quest_taa 1 (an earlier port TAA v1 port, T1; pass timer ~4.1 ms steady on the headset, 6.3 was a cold frame; +3.8 ms GPU work per frame vs OFF, noon AC)
// Stored-index compatibility: the row was OFF / ON before, ON being the earlier port T1 (= FULL today). Index 1 stays the
// cheapest ON option, so a stored 1 (old ON) now selects LITE, not FULL: a settings file from the OFF / ON build opens
// with LITE - the intended migration. (The old row only ever stored 0 / 1; the menu clamps a stored index into the
// option range.) gta4_quest_taa 2 (FULL + the earlier port sharpen) stays reachable through the cvar /
// setprop only.
// TAA LITE SHARPNESS row (RDR1's TAA LITE sharpness, GraphicsSettings::taaSharpness: NORMAL / SHARP / SHARPER = the
// sub-pixel weight k 1 / 2 / 4; RDR keeps it on its ANTI-ALIASING row, GTA IV's ANTI-ALIASING row is FXAA / SMAA, so
// it is its own row): index -> gta4_quest_taa_lite_sharp 0 / 1 / 2. LITE only (FULL ignores it).
#pragma once

namespace quest_xr {
namespace menu {

// index 3 LITE WIDE -> gta4_quest_taa 3 + gta4_quest_taa_lite_wide 1: LITE over the whole eye window with FULL's
// history weights (a look option between LITE and FULL; appended, so stored 0 / 1 / 2 keep their meaning and
// vr_settings.txt gets no new line).
inline constexpr int kTaaMenuOff = 0, kTaaMenuLite = 1, kTaaMenuFull = 2, kTaaMenuLiteWide = 3, kTaaMenuOptions = 4;
// The gta4_quest_taa value of a TAA row index.
inline constexpr int TaaMenuMode(int index) {
  return index == kTaaMenuLite || index == kTaaMenuLiteWide ? 3 : index == kTaaMenuFull ? 1 : 0;
}
// The same as cvar text (Cvar(name, text)).
inline constexpr const char* TaaMenuCvar(int index) {
  return index == kTaaMenuLite || index == kTaaMenuLiteWide ? "3" : index == kTaaMenuFull ? "1" : "0";
}
// gta4_quest_taa_lite_wide of a TAA row index (every other option switches it off).
inline constexpr const char* TaaMenuWideCvar(int index) { return index == kTaaMenuLiteWide ? "1" : "0"; }
// ---- TAA LITE2 (LITE on 70 % of the frame, as in RDR1, never below 70 %) - the TAA
// row under the NEW key "taa2" (the "vrs2" / "hud_cache2" precedent: the default moved, and SaveLocked writes every
// key, so a saved "taa" cannot tell a choice from the old OFF default):
//   index 0 OFF       -> gta4_quest_taa 0
//   index 1 LITE      -> gta4_quest_taa 4 (LITE2: RDR1's LITE math as one fragment pass, centred 70 % per axis = ~51 %
//                        of the pixels, as in RDR1; the 30 % border per axis has no AA, as in RDR1) - THE DEFAULT
//   index 2 FULL      -> gta4_quest_taa 1 (unchanged)
//   index 3 LITE WIDE -> gta4_quest_taa 4 + gta4_quest_taa_lite_wide 1 (LITE2 over the whole eye window, FULL's k)
// The old LITE (mode 3) leaves the menu (cvar / setprop only). The old key "taa" is a renamed key (quest_menu.cpp
// RenamedKeys, no ON-proof: ignored once), and SaveLocked also writes a legacy "taa=" line for older builds
// (Taa2LegacyIndex: LITE -> FULL, their best frame is FULL-direct).
inline constexpr const char* kTaa2MenuKey = "taa2";
inline constexpr int kTaa2MenuDefault = kTaaMenuLite;
inline constexpr int Taa2MenuMode(int index) {
  return index == kTaaMenuLite || index == kTaaMenuLiteWide ? 4 : index == kTaaMenuFull ? 1 : 0;
}
inline constexpr const char* Taa2MenuCvar(int index) {
  return index == kTaaMenuLite || index == kTaaMenuLiteWide ? "4" : index == kTaaMenuFull ? "1" : "0";
}
// the "taa" index written for builds that read only the old key (older builds): OFF 0, LITE / FULL 2, WIDE 3
inline constexpr int Taa2LegacyIndex(int index) {
  return index == kTaaMenuLite || index == kTaaMenuFull ? kTaaMenuFull : index == kTaaMenuLiteWide ? kTaaMenuLiteWide
                                                                                                  : kTaaMenuOff;
}
// TAA IN 2D row (key "taa_2d"): TAA while the game picture is on the flat screen, where the whole picture is in view and
// the area of LITE leaves a visible border. index 0 WIDE (default) -> gta4_quest_taa_2d 1 (LITE WIDE whatever the TAA row
// says), index 1 AS IN VR -> 0.
inline constexpr const char* kTaa2dMenuKey = "taa_2d";
inline constexpr const char* Taa2dMenuCvar(int index) { return index == 1 ? "0" : "1"; }
inline constexpr int kTaaSharpOptions = 3;
inline constexpr const char* TaaSharpCvar(int index) { return index == 2 ? "2" : index == 1 ? "1" : "0"; }

// SHARPEN row: the XR compositor's sharpening runs AFTER TAA (TAA is applied before the XR ring) and re-sharpens the
// edges TAA softened; RDR1's default is OFF (GraphicsSettings.h sharpen{} = 0). The row is AUTO / OFF / NORMAL /
// QUALITY under a NEW key "xr_sharpen2" (the earlier version "vrs" -> "vrs2" precedent): the old key "xr_sharpen"
// cannot say whether the user chose QUALITY - quest_menu.cpp SaveLocked writes every row's value, so the default 2 was
// saved by any menu change (the TAA row included) - and is ignored.
//   index 0 AUTO    -> published -1: OFF while TAA works (quest_xr::TaaOn: an applied TAA frame within ~1 s, nd_taa_logic.h
//                      NdTaaWorking - not merely switched on: init refused / tripped / every frame refused = QUALITY),
//                      QUALITY (today's default) otherwise
//   index 1 OFF     -> 0
//   index 2 NORMAL  -> 1
//   index 3 QUALITY -> 2
// quest_xr.cpp SharpenMode = SharpenAutoMode(Setting("xr_sharpen", -1), TaaOn()); setprop debug.gta4.xr_sharpen 0..3
// still overrides everything (3 = the runtime's auto layer filter).
inline constexpr int kSharpenMenuAuto = 0, kSharpenMenuOptions = 4;
inline constexpr int kSharpenOff = 0, kSharpenNormal = 1, kSharpenQuality = 2;
// The published value of a SHARPEN row index (-1 = AUTO).
inline constexpr int SharpenMenuPublished(int index) {
  return index <= kSharpenMenuAuto ? -1 : index >= kSharpenMenuOptions ? kSharpenQuality : index - 1;
}
// The compositor sharpening mode (0 off, 1 normal, 2 quality) of a published value with TAA running or not.
inline constexpr int SharpenAutoMode(int published, bool taa_on) {
  return published < 0 ? (taa_on ? kSharpenOff : kSharpenQuality) : published > 3 ? 3 : published;
}

}  // namespace menu
}  // namespace quest_xr
