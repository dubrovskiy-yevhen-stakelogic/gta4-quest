// VR TELEPORT to known places: pure logic, host-tested (quest/vr/tests/vr_places_tests.cpp). A teleport to the
// well-known GTA IV places, not only to the player's saved positions (CHEATS > SAVE POSITION / GO TO POSITION,
// gta4_vr_bookmark.cpp).
//
//   VR menu TELEPORT (CHEATS group; LT/RT choose a place, A = go) -> the bookmark machine's coordinates path
//   (gta4_vr_bookmark.cpp StartJob with a place: on foot; in a vehicle WARP_CHAR_FROM_CAR_TO_COORD as a foot bookmark,
//   the vehicle stays), then the map ground under the place (GET_GROUND_Z_FOR_3D_COORD after LOAD_SCENE, PickZ below)
//   and the land / water verdict (GET_WATER_HEIGHT, Judge below) in the status text and bookmark_state.txt.
//   Unattended: setprop debug.gta4.cheat cheat_teleport:<index> (a new value runs again).
//
// The table: x y z = a standing ped's position (GET_CHAR_COORDINATES: the root ~1 m above the ground, world Z up),
// heading in degrees (GTA IV: 0 = +Y, counter-clockwise). Sources (each row names its own):
//   VX  = GTA Connected v-essentials util.js gameLocations[GTA IV] (VortrexFTW, raw.githubusercontent.com/VortrexFTW/
//         v-essentials/master/v-sandbox/shared/util.js): player spawn positions, heading in radians (converted here).
//   PG  = pigeon-locator (whampson, raw.githubusercontent.com/whampson/pigeon-locator/master/PigeonLocator/GameData/
//         Pigeons.*.cs): the 200 flying rats, each with its district and a description; z = the bird (a surface it sits
//         on), so the ped z here = that surface + ~1 m (or an offset noted in the row).
//   REPO= coordinates already used on the headset by this project (docks dry spot of smc/checks; Star Junction MeTV
//         street of DEV_SAVE / combat_bench = pigeon 36).
// The z values are only hints: the machine snaps the ped to the probed ground (PickZ) when the probe finds one.
#pragma once

#include <cmath>
#include <cstddef>
#include <vector>

namespace gta4_vr_places {

enum Borough { kAlgonquin = 0, kBroker, kDukes, kBohan, kAlderney, kBoroughCount };

struct Place {
  const char* label;  // the menu option (A-Z 0-9 blanks)
  double x, y, z;     // a standing ped (z = a hint, see PickZ)
  double heading;     // degrees, GTA IV convention
  Borough borough;    // for the host test's map sanity check
  const char* source; // VX / PG / REPO + what the source calls it
};

inline const std::vector<Place>& Places() {
  static const std::vector<Place> places = {
      // ---- Niko's safehouses and Broker / Dukes
      {"HOVE BEACH SAFEHOUSE", 904.27, -498.00, 14.522, 179.2, kBroker, "VX Hove Beach Safehouse Parking (3.127 rad)"},
      {"SOUTH BOHAN SAFEHOUSE", 589.42, 1402.15, 10.364, 0.4, kBohan, "VX South Bohan Safehouse (0.007 rad)"},
      // the Middle Park East safehouse (Albany Ave / Pyrite St) has no published coordinates: the district's police
      // station street a few blocks from it
      {"MIDDLE PARK EAST", 50.12, 679.88, 15.316, 89.9, kAlgonquin, "VX Middle Park East Police Station (1.569 rad)"},
      {"BROKER DOCKS", 775.5, -209.886, 6.2, 0.0, kBroker, "docks, dry spot (game start)"},
      {"HOVE BEACH", 957.58, -292.58, 19.644, 359.5, kBroker, "VX Perestroika Club (-0.009 rad)"},
      {"FIREFLY ISLAND", 1198.99, -681.49, 16.445, 359.0, kBroker, "VX Firefly Island Bowling (-0.017 rad)"},
      // the road deck: pigeon on the south-side road railing (652, 242.72, 42.615), 3.8 m north onto the road
      {"ALGONQUIN BRIDGE", 652.0, 246.5, 43.0, 90.0, kBroker, "PG Algonquin Bridge road railing, +3.8 m north"},
      // ---- Algonquin
      {"STAR JUNCTION", -247.8, 243.1, 16.2, 0.0, kAlgonquin, "REPO/PG 36 Star Junction MeTV street power box"},
      {"MIDDLE PARK", -263.38, 710.1, 13.5, 0.0, kAlgonquin, "PG Middle Park West, above the underground bathrooms"},
      // pigeon on the top lookout ledge's north side (-298, -84.76, 335.23): 1.75 m south onto the deck
      {"ROTTERDAM TOWER TOP", -298.0, -86.5, 336.2, 0.0, kAlgonquin, "PG Rotterdam Tower top lookout ledge, -1.75 m"},
      {"CHINATOWN", 213.12, -211.70, 10.752, 11.5, kAlgonquin, "VX Chinatown Police Station (0.200 rad)"},
      {"CITY HALL", -115.31, -501.22, 14.755, 281.8, kAlgonquin, "VX City Hall Train Station (-1.365 rad)"},
      {"THE EXCHANGE", 105.61, -759.86, 4.95, 0.0, kAlgonquin, "PG The Exchange, on the ground in a narrow park"},
      // pigeon on the north rail of the statue's second tier (-607.94, -739.68, 20.756): 1.5 m south onto the tier,
      // facing the statue
      {"STATUE OF HAPPINESS", -607.94, -741.2, 21.8, 180.0, kAlgonquin, "PG Happiness Island statue tier 2 rail, -1.5 m"},
      {"HAPPINESS ISLAND", -621.81, -963.22, 4.843, 353.8, kAlgonquin, "VX Happiness Island (-0.109 rad)"},
      // ---- Dukes
      {"FRANCIS AIRPORT", 2297.57, 474.62, 6.086, 3.8, kDukes, "VX Francis International Airport Train Station"},
      {"AIRPORT RUNWAY", 2610.75, 262.42, 5.875, 136.4, kDukes, "VX Francis International Airport Runway (2.381 rad)"},
      // ---- Bohan
      {"NORTHERN GARDENS", 974.93, 1870.45, 23.073, 267.1, kBohan, "VX Northern Gardens Police Station (-1.621 rad)"},
      // ---- Alderney
      {"ALDERNEY CITY", -1400.84, 1148.3, 19.8, 0.0, kAlderney, "PG Alderney City, on the grass by a sidewalk wall"},
      {"LOST MC CLUBHOUSE", -1713.29, 358.25, 25.449, 147.0, kAlderney, "VX The Lost MC Clubhouse (2.566 rad)"},
      {"ALDERNEY PRISON", -1155.21, -374.34, 2.885, 263.7, kAlderney, "VX Alderney State Correctional Facility"},
  };
  return places;
}

inline int PlaceCount() { return int(Places().size()); }
// The menu option -> the place; nullptr out of range (a stale index from another build).
inline const Place* PlaceAt(int option) {
  return option >= 0 && option < PlaceCount() ? &Places()[size_t(option)] : nullptr;
}
// The TELEPORT row's options (pointers into the static table: stable for the menu's lifetime).
inline std::vector<const char*> MenuLabels() {
  std::vector<const char*> o;
  for (const Place& p : Places()) o.push_back(p.label);
  return o;
}

// ---- ground ------------------------------------------------------------------------------------------------------------
// After LOAD_SCENE the ground under (x, y) is probed from kProbeUpM above the hint (GET_GROUND_Z_FOR_3D_COORD: the first
// surface below that point). A ground at most kGroundBelowM under the hint (and not above the probe start) puts the ped
// kPedAboveGroundM above it; anything else (no ground, NaN, a ground far below = a roof edge / a bridge over water /
// collision not streamed yet) keeps the hint.
inline constexpr double kProbeUpM = 3.0, kGroundBelowM = 25.0, kPedAboveGroundM = 1.0;
struct ZPick {
  double z;
  bool snapped;
};
inline ZPick PickZ(double hint, bool found, double ground) {
  if (!found || !std::isfinite(ground) || !std::isfinite(hint)) return {hint, false};
  if (ground > hint + kProbeUpM || ground < hint - kGroundBelowM) return {hint, false};
  return {ground + kPedAboveGroundM, true};
}

// ---- land / water ------------------------------------------------------------------------------------------------------
// GET_WATER_HEIGHT (x, y, z, &h) -> found. Land = a ground found that is above the water surface (a pier / quay over the
// water still is land); water = a water surface and no ground above it; no ground = neither.
inline constexpr double kWaterMarginM = 0.25;
enum Verdict { kLand = 0, kWater, kNoGround };
inline Verdict Judge(bool ground_found, double ground, bool water_found, double water) {
  const bool g = ground_found && std::isfinite(ground), w = water_found && std::isfinite(water);
  if (g && (!w || ground > water + kWaterMarginM)) return kLand;
  if (w) return kWater;
  return kNoGround;
}
inline const char* VerdictName(Verdict v) { return v == kLand ? "LAND" : v == kWater ? "WATER" : "NO GROUND"; }

}  // namespace gta4_vr_places
