#pragma once
// HOLSTERS: five body places and which weapon class hangs at each. Pure (std only); shared by the holster brain
// (gta4_vr_holsters_logic.h), its glue and the VR menu (quest/xr/quest_menu.cpp).
//
// The inventory holds one weapon per class (8 classes), so a place holds a CLASS.
//  - Choices: what a menu row says for its place: AUTO (default), a class, or EMPTY. A class is chosen for one place
//    only: choosing one that another row has chosen swaps the two rows (Assign).
//  - Resolve: choices + owned classes + the previous result -> the Layout in force. A chosen class always has its place.
//    On an AUTO place an owned weapon stays where it hangs (a leftover yields to the place's own kind); an empty place takes the first owned unplaced class of its
//    own list (kPlaceAuto), then a leftover that fits there (kClassPlaces). The chest takes thrown weapons only.
//  - An owned class without a place stays in the inventory. If the game puts it into the hand it is held like any other
//    and goes back into the inventory (Brain::updateBody).
// The model is RefreshHolsters() of the Syphon Filter 2 VR weapon pack (inventory.h).
#include <array>
#include <cstddef>
#include <cstdint>

namespace gta4_vr_holsters {

// the weapon classes ("sockets" of the brain; eWeapon -> class: TypeSocket)
enum Socket : int { kMelee = 0, kHandgun = 1, kThrown = 2, kSmg = 3, kSniper = 4, kRifle = 5, kShotgun = 6, kHeavy = 7 };
constexpr int kSockets = 8;
// the body places (their positions: gta4_vr_holsters_logic.h kPlaceSpecs)
enum Place : int { kPlaceRightHip = 0, kPlaceLeftHip = 1, kPlaceLeftChest = 2, kPlaceLeftBack = 3, kPlaceRightBack = 4 };
constexpr int kPlaces = 5;
constexpr bool BackPlace(int p) { return p == kPlaceLeftBack || p == kPlaceRightBack; }

struct Layout {
  std::array<int, kPlaces> at{{kHandgun, kMelee, kThrown, kSniper, kRifle}};  // the class at each place, -1 = EMPTY
  constexpr int classAt(int place) const { return place >= 0 && place < kPlaces ? at[size_t(place)] : -1; }
  constexpr int placeOf(int cls) const {
    for (int p = 0; p < kPlaces; ++p)
      if (cls >= 0 && at[size_t(p)] == cls) return p;
    return -1;
  }
  constexpr uint32_t carried() const {  // the classes that have a place
    uint32_t m = 0;
    for (int c : at)
      if (c >= 0) m |= 1u << unsigned(c);
    return m;
  }
  constexpr bool operator==(const Layout&) const = default;
};
constexpr Layout kNoLayout{{{-1, -1, -1, -1, -1}}};
constexpr bool Valid(const Layout& l) {
  uint32_t seen = 0;
  for (int c : l.at) {
    if (c < -1 || c >= kSockets) return false;
    if (c < 0) continue;
    if (seen >> unsigned(c) & 1u) return false;
    seen |= 1u << unsigned(c);
  }
  return true;
}
// one non-negative int (base 9, digit = class + 1) for the menu's published settings; a broken code = the default layout
constexpr int Pack(const Layout& l) {
  int v = 0;
  for (int p = kPlaces - 1; p >= 0; --p) v = v * 9 + l.at[size_t(p)] + 1;
  return v;
}
constexpr Layout Unpack(int v) {
  Layout l;
  if (v < 0) return Layout{};
  for (int p = 0; p < kPlaces; ++p) {
    l.at[size_t(p)] = v % 9 - 1;
    v /= 9;
  }
  return v == 0 && Valid(l) ? l : Layout{};
}

// ---- AUTO: which class goes where by itself (-1 ends a list) ----
constexpr int kPlaceAuto[kPlaces][4]{{kHandgun, -1, -1, -1},          // RIGHT HIP
                                     {kMelee, -1, -1, -1},            // LEFT HIP
                                     {kThrown, -1, -1, -1},           // LEFT CHEST
                                     {kSniper, kHeavy, -1, -1},       // LEFT BACK
                                     {kRifle, kSmg, kShotgun, -1}};   // RIGHT BACK
constexpr int kClassPlaces[kSockets][4]{{kPlaceLeftHip, kPlaceRightHip, -1, -1},                      // MELEE
                                        {kPlaceRightHip, kPlaceLeftHip, -1, -1},                      // HANDGUN
                                        {kPlaceLeftChest, -1, -1, -1},                                // THROWN
                                        {kPlaceRightBack, kPlaceLeftBack, kPlaceLeftHip, kPlaceRightHip},  // SMG
                                        {kPlaceLeftBack, kPlaceRightBack, -1, -1},                    // SNIPER
                                        {kPlaceRightBack, kPlaceLeftBack, -1, -1},                    // RIFLE
                                        {kPlaceRightBack, kPlaceLeftBack, -1, -1},                    // SHOTGUN
                                        {kPlaceLeftBack, kPlaceRightBack, -1, -1}};                   // HEAVY
constexpr std::array<int, kSockets> kLeftoverOrder{{kRifle, kSniper, kSmg, kShotgun, kHeavy, kHandgun, kMelee, kThrown}};
constexpr bool Fits(int cls, int place) {
  if (cls < 0 || cls >= kSockets) return false;
  for (int p : kClassPlaces[cls])
    if (p >= 0 && p == place) return true;
  return false;
}

// ---- the menu's rows: the places in the order shown (row = place), the values (option index <-> class) ----
struct PlaceRow {
  int place;
  const char* key;    // vr_settings.txt
  const char* label;  // the row
  const char* where;  // the detail line
};
constexpr std::array<PlaceRow, kPlaces> kPlaceRows{{
    {kPlaceRightHip, "hol5_right_hip", "RIGHT HIP", "ON THE BELT, RIGHT SIDE"},
    {kPlaceLeftHip, "hol5_left_hip", "LEFT HIP", "ON THE BELT, LEFT SIDE"},
    {kPlaceLeftChest, "hol5_left_chest", "LEFT CHEST", "ON THE CHEST, LEFT SIDE"},
    {kPlaceLeftBack, "hol5_left_back", "LEFT BACK", "REACH BACK OVER THE LEFT SHOULDER"},
    {kPlaceRightBack, "hol5_right_back", "RIGHT BACK", "REACH BACK OVER THE RIGHT SHOULDER"},
}};
constexpr int kOptions = 10, kAutoOption = 0, kEmptyOption = 9;
constexpr int kAutoClass = -2;  // ClassOfOption(AUTO); -1 = EMPTY
constexpr std::array<int, kOptions> kOptionClass{{kAutoClass, kHandgun, kSmg, kShotgun, kRifle, kSniper, kHeavy, kMelee, kThrown, -1}};
constexpr std::array<const char*, kOptions> kOptionNames{
    {"AUTO", "HANDGUN", "SMG", "SHOTGUN", "RIFLE", "SNIPER", "HEAVY (RPG)", "MELEE", "THROWN", "EMPTY"}};
constexpr int OptionOf(int cls) {
  for (int i = 0; i < kEmptyOption; ++i)
    if (kOptionClass[size_t(i)] == cls) return i;
  return kEmptyOption;
}
constexpr int ClassOfOption(int option) { return option >= 0 && option < kOptions ? kOptionClass[size_t(option)] : kAutoClass; }

struct Choices {
  std::array<int, kPlaces> at{{kAutoClass, kAutoClass, kAutoClass, kAutoClass, kAutoClass}};  // per place: AUTO, -1 or a class
  constexpr bool operator==(const Choices&) const = default;
};
// `cls` (AUTO, -1 = EMPTY or a class) for `place`; a row that already chose this class gets what `place` had.
constexpr Choices Assign(Choices c, int place, int cls) {
  if (place < 0 || place >= kPlaces || cls < kAutoClass || cls >= kSockets) return c;
  if (cls >= 0)
    for (int& other : c.at)
      if (other == cls) {
        other = c.at[size_t(place)];
        break;
      }
  c.at[size_t(place)] = cls;
  return c;
}
constexpr Layout Resolve(const Choices& c, uint32_t owned, const Layout& prev) {
  Layout l = kNoLayout;
  const auto free = [&](int cls) { return cls >= 0 && (owned >> unsigned(cls) & 1u) && l.placeOf(cls) < 0; };
  const auto open = [&](int p) { return p >= 0 && c.at[size_t(p)] == kAutoClass && l.at[size_t(p)] < 0; };
  for (int p = 0; p < kPlaces; ++p)
    if (c.at[size_t(p)] >= 0 && l.placeOf(c.at[size_t(p)]) < 0) l.at[size_t(p)] = c.at[size_t(p)];
  // What hangs somewhere stays there. A leftover gives way: to the place's first class, and at a place that is not for its
  // kind to any class of that place's list - when that class is owned and hangs nowhere (an SMG on the back to an AK).
  const auto waits = [&](int cls) { return free(cls) && !open(prev.placeOf(cls)); };  // (its place is taken by a choice)
  const auto gives_way = [&](int p, int cls) {
    bool own_kind = false, wanted = false;
    for (int k : kPlaceAuto[p]) {
      own_kind |= k == cls;
      wanted |= k != cls && waits(k);
    }
    return cls != kPlaceAuto[p][0] && (waits(kPlaceAuto[p][0]) || (!own_kind && wanted));
  };
  for (int p = 0; p < kPlaces; ++p)
    if (open(p) && free(prev.at[size_t(p)]) && !gives_way(p, prev.at[size_t(p)])) l.at[size_t(p)] = prev.at[size_t(p)];
  for (int p = 0; p < kPlaces; ++p) {  // a class chosen for an occupied place: the two change places when that fits
    const int out = prev.at[size_t(p)], from = prev.placeOf(c.at[size_t(p)]);
    if (from >= 0 && from != p && open(from) && free(out) && Fits(out, from) && !free(Layout{}.classAt(from)))
      l.at[size_t(from)] = out;  // (not while the place's own first class waits for it)
  }
  for (int p = 0; p < kPlaces; ++p)
    for (int cls : kPlaceAuto[p])
      if (open(p) && free(cls)) l.at[size_t(p)] = cls;
  for (int cls : kLeftoverOrder)
    for (int p : kClassPlaces[cls])
      if (open(p) && free(cls)) l.at[size_t(p)] = cls;
  return l;
}
// What hangs where, kept for the next Resolve and across a restart: the layout in force, and at a place without a weapon
// now the class it had last (not when that class hangs elsewhere). An inventory that is empty for a while (before the
// save is loaded) thus forgets nothing; Resolve looks at owned classes only.
constexpr Layout Remember(const Layout& before, const Layout& now) {
  Layout l = now;
  for (int p = 0; p < kPlaces; ++p)
    if (l.at[size_t(p)] < 0 && now.placeOf(before.at[size_t(p)]) < 0) l.at[size_t(p)] = before.at[size_t(p)];
  return l;
}
// the row of a vr_settings.txt key (index into kPlaceRows), -1 = not a place row
inline int PlaceRowOf(const char* key) {
  for (int r = 0; r < kPlaces; ++r) {
    const char *a = kPlaceRows[size_t(r)].key, *b = key;
    while (*a && *a == *b) ++a, ++b;
    if (*a == *b) return r;
  }
  return -1;
}
// eWeapon type -> the name shown beside the class (16 = the game's SNIPERRIFLE, a PSG-1; 17 = M40A1)
inline const char* WeaponName(int type) {
  switch (type) {
    case 1: return "BASEBALL BAT";
    case 2: return "POOL CUE";
    case 3: return "KNIFE";
    case 4: return "GRENADES";
    case 5: return "MOLOTOVS";
    case 7: return "PISTOL";
    case 9: return "COMBAT PISTOL";
    case 10: return "PUMP";
    case 11: return "COMBAT";
    case 12: return "MICRO SMG";
    case 13: return "SMG";
    case 14: return "AK-47";
    case 15: return "M4";
    case 16: return "PSG-1";
    case 17: return "M40A1";
    case 18: return "OWNED";
    default: return "";
  }
}

static_assert(Unpack(Pack(Layout{})) == Layout{} && Pack(Layout{}) > 0 && Unpack(Pack(kNoLayout)) == kNoLayout);
static_assert(Resolve(Choices{}, 0xFFu, kNoLayout) == Layout{} && Resolve(Choices{}, 0u, Layout{}) == kNoLayout);

}  // namespace gta4_vr_holsters
