// The dof gate of the LAMPVOL K1 lever (quest/n5/n5.inc N5LampLever / N5WalkEnd) and the VR menu row LAMP VOLUMES: SKIP
// PAIR. Std only: included by graphics_system.cpp (n5.inc), quest/xr/quest_menu.cpp and the host tests.
//
// K1 (gta4_quest_lamp_vol 2 / debug.gta4.lampvol 2) removes every PS12 light-volume pair (contribution PS
// 2673E2AF61956ECD, family 0xFF) - mark AND contribution - through live B's role skip. That is exact only while the hook
// sub_82A42250 zeroes c211.y,z, i.e. while gta4_quest_dof is false (PS12 then adds 0 RGB; checked on the device).
// K1Allowed is the oracle's rule byte for byte; the oracle itself (ps12_oracle.h, debug.gta4.ps12or, n5_l.inc twin,
// census) is NOT ported: this build never reads debug.gta4.ps12or, so the mode is always kModeOff and K1 holds off
// while dof is true.
#pragma once
#include <cstdint>

namespace quest_ps12 {

// The oracle mode the port passes (no oracle here): 0 = off. (q3-ps12: ParseMode(debug.gta4.ps12or); 2 = the negative
// control lap that drops with dof on - not reachable in this build.)
inline constexpr int kModeOff = 0;

// K1's dof gate (n5.inc LAMPVOL K1): the PS12 pairs may leave the frame only while gta4_quest_dof is false (the hook
// zeroes c211.y,z only then); mode 2 of debug.gta4.ps12or (the negative control) drops with dof on.
inline bool K1Allowed(bool dof, int mode) {
#ifndef PS12_MUT_DOFGATE
  return !dof || mode == 2;
#else
  (void)dof, (void)mode;
  return true;
#endif
}

// The VR menu row (quest/xr/quest_menu.cpp, GRAPHICS after TAA DIRECT): OFF = gta4_quest_lamp_vol 0 (today), ON =
// gta4_quest_lamp_vol 2 (every PS12 pair). kLampVolRowDefault is THE default of the row (0 = OFF; 1 would be ON); a set
// debug.gta4.lampvol ("0" too) still wins over the row's cvar. Startup writes the cvar only for a non-0 index (OFF at
// startup leaves the cvar alone).
inline constexpr const char* kLampVolRowKey = "lamp_vol_drop";
inline constexpr int kLampVolRowDefault = 0;  // ROW DEFAULT: 1 = ON (lampvol 2), 0 = OFF
inline const char* LampVolRowCvarValue(int row) { return row == 1 ? "2" : "0"; }

}  // namespace quest_ps12
