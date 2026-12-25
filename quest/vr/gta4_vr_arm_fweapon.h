#pragma once
// F1 fix: the unattended test weapon.
//
// debug.gta4.vr_arm_fweapon <type> (unset / "" / -1 = nothing; read only while ARM IK = RDR1 and vr_arm_wprobe 1, i.e.
// g_arm_wprobe_on): the cheats tick (gta4_vr_cheats.cpp ArmTestWeapon, game script thread) puts that weapon in the
// player's hand through the game's own natives: HAS_CHAR_GOT_WEAPON -> GIVE_WEAPON_TO_CHAR when it is missing, then
// SET_CURRENT_CHAR_WEAPON(ped, type, 1). Retried every 500 ms until GET_CURRENT_CHAR_WEAPON = type, at most kMaxTries
// times per wanted type (then "GAVE UP", no more native calls until the wanted type changes). HAS_CHAR_GOT_WEAPON too
// is asked only on a tick where Step will give / select (NeedsHas): never while held, between retries or after GAVE UP.
//
// Why: selecting weapons by D-pad right taps after the weapons cheat is not reliable. GIVE_WEAPON_TO_CHAR leaves the
// LAST gift (18, rocket launcher) current, and the right-cycle order from 18 is 4 -> 0 -> 1 -> 7 -> 10, so two taps
// give unarmed and the third the bat. Selecting by type removes the dependence on the cycle order, the inventory and
// the tap timing.
//
// Pure (no Android headers): host-tested by quest/vr/tests/vr_arm_fweapon_tests.cpp.
#include <cstdint>
#include <cstdlib>

namespace gta4_vr_fweapon {

constexpr int kMaxType = 18;          // eWeapon 0..18 (gta4_vr_cheats.cpp: 18 rocket launcher)
constexpr int64_t kRetryMs = 500;     // one give / select every 500 ms at most
constexpr int kMaxTries = 12;         // per wanted type (~6 s), then GAVE UP

// "" / not a number / out of 0..18 / 6 (the rocket projectile) / 8 (unused) -> -1 (nothing). "0" = unarmed.
inline int ParseWant(const char* text) {
  if (!text || !*text) return -1;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  if (end == text) return -1;
  while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
  if (*end) return -1;
  if (v < 0 || v > kMaxType || v == 6 || v == 8) return -1;
  return int(v);
}

// Ammo for GIVE_WEAPON_TO_CHAR (the menu cheat's amounts, gta4_vr_cheats.cpp kWeapons1 / kWeapons2).
inline uint32_t AmmoFor(int type) {
  switch (type) {
    case 1: case 2: case 3: return 1;          // melee
    case 4: case 5: return 25;                 // thrown
    case 7: case 9: return 300;                // handguns
    case 10: case 11: return 100;              // shotguns
    case 12: case 13: case 14: case 15: return 600;  // SMG / rifles
    case 16: case 17: return 100;              // snipers
    case 18: return 10;                        // rocket launcher
    default: return 0;
  }
}

enum Action : int { kNone = 0, kGive = 1, kSelect = 2 };  // kGive = give, then select in the same tick
enum Event : int { kEvNone = 0, kEvHeld = 1, kEvGaveUp = 2, kEvLost = 3 };

struct State {
  int want = -1;
  int tries = 0;
  bool held = false, gave_up = false;
  int64_t next_ms = 0;
  uint32_t gives = 0, selects = 0;  // since the wanted type was set (log)
};

// One tick. `current` = GET_CURRENT_CHAR_WEAPON (-1 unknown), `has` = HAS_CHAR_GOT_WEAPON(want) (ignored for 0 and when
// current = want). Returns the native calls to make now; `ev` (may be null) = a line worth logging.
inline Action Step(State& s, int want, int current, bool has, int64_t now_ms, Event* ev = nullptr) {
  if (ev) *ev = kEvNone;
  if (want != s.want) {
    s = State{};
    s.want = want;
  }
  if (want < 0) return kNone;
  if (current == want) {
    if (!s.held) {
      s.held = true;
      if (ev) *ev = kEvHeld;
    }
    s.tries = 0;  // a later loss (the game switched away) gets a fresh set of tries
    s.gave_up = false;
    return kNone;
  }
  if (s.held) {
    s.held = false;
    if (ev) *ev = kEvLost;
  }
  if (s.gave_up) return kNone;
  if (now_ms < s.next_ms) return kNone;
  if (s.tries >= kMaxTries) {
    s.gave_up = true;
    if (ev) *ev = kEvGaveUp;
    return kNone;
  }
  ++s.tries;
  s.next_ms = now_ms + kRetryMs;
  if (want == 0 || has) {
    ++s.selects;
    return kSelect;
  }
  ++s.gives;
  return kGive;
}

// Whether the next Step(s, want, current, ...) at now_ms gives / selects a type above 0, i.e. the only tick that reads
// `has`: the caller asks HAS_CHAR_GOT_WEAPON only then (no native call while held, rate-limited, GAVE UP).
inline bool NeedsHas(const State& s, int want, int current, int64_t now_ms) {
  if (want <= 0 || current == want) return false;
  if (want != s.want) return true;  // Step resets the state: acts at once
  return !s.gave_up && now_ms >= s.next_ms && s.tries < kMaxTries;
}

}  // namespace gta4_vr_fweapon
