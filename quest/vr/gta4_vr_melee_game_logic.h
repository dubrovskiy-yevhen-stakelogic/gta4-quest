// VR FIX item 2: a VR fist swing at a ped starts the GAME's own melee attack instead of the C8 script-native "physics"
// hit. Pure logic (std only), host-tested by quest/vr/tests/vr_melee_game_tests.cpp (bash
// quest/vr/tests/run_vr_melee_game_tests.sh).
//
// Why (the punches did damage but the NPC did not react): the C8 fist called DAMAGE_CHAR (0x825CD078 -> sub_825CB510).
// Read in the generated code, sub_825CB510 only subtracts health (armour first) and builds a damage event (sub_824C82B0
// / sub_823046F0 -> the ped's event group, inflictor r4 = 0) ONLY when the hit kills; a non-lethal hit gives the
// victim's AI nothing at all - no attacker, no hit reaction, no fight / flee, no pain audio. The visible reaction was
// our SWITCH_PED_TO_RAGDOLL stagger (0.3-0.7 s) and a force.
// RDR1 VR (VrMelee.h:1-20) does not script a hit either: its geometry decides the strike and the ENGINE's melee applies
// it (aniMelee::StrikeDamageRemote: damage + AI + GOH event + strike audio + FX, the player as the attacker).
// GTA IV analogue chosen here (ours, the RDR1 principle "the game applies the strike"): the swing presses the game's
// melee attack action for ~120 ms - action 59 (MeleeAttack1, gta4_input_hooks.cpp Action::kMeleeAttack1; the melee
// input switch sub_8265B9F0 reads its record control+3036) merged into the replayed control object exactly as the PC
// port merges its left mouse button (MergeButton -> rex::input::mnk::MergeActionMagnitude). The game then picks the
// target, plays Niko's attack, applies its damage with the player as the attacker and the victim reacts (hit anim / NM,
// fight or flee, speech). A press whose target is not damaged BY THE PLAYER within confirmMs while the VR fist really
// touched the ped falls back to the C8 physics plan (no lost punch).
//
// Open hand: GTA IV has no script shove (the natives list has SET_DISABLE_PLAYER_SHOVE_ANIMATION only: the shove is
// the game's own body bump), so a hand push stays a physics reaction, but the C8 rule "medium shove = nothing" (RDR1:
// a mover offset only) is replaced by PressPush: an open hand pressed into a ped (depth + approach, or held deep) pushes
// it (stagger ragdoll + an impulse along the push).
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace gta4_vr_meleegame {

// ---- the game's action records (gta4_input_hooks.cpp kActionArrayOffset / kActionStride / kActionCurrentOffset) ----
constexpr uint32_t kActionArrayOffset = 2328, kActionStride = 12, kActionCurrentOffset = 2;
constexpr uint32_t kControlUserIndexOffset = 3412;
constexpr int kActionMeleeAttack1 = 59;  // Action::kMeleeAttack1 (record control + 3036, read by sub_8265B9F0)
constexpr int kActionMax = 86;
inline uint32_t ActionAddress(uint32_t control, int action) {
  return control + kActionArrayOffset + uint32_t(action) * kActionStride;
}
// rex::input::mnk::MergeActionMagnitude(polarity, encoded, 255): the stored byte is polarity ^ magnitude; a full press
// is written only if stronger than what the pad already holds.
inline uint8_t MergePressed(uint8_t polarity, uint8_t encoded) {
  const uint8_t current = uint8_t(polarity ^ encoded);
  return current < 255 ? uint8_t(polarity ^ 255u) : encoded;
}

// ---- route (VR menu WORLD > HAND MELEE: GAME / PHYSICS, needs PHYSICAL HANDS RDR1; debug.gta4.vr_melee_game wins) ----
enum Route : int { kRoutePhysics = 0, kRouteGame = 1 };
inline Route ResolveRoute(bool prop_set, int prop, int row) {
  if (prop_set) return prop == 0 ? kRoutePhysics : kRouteGame;
  return row == 1 ? kRoutePhysics : kRouteGame;  // row index 0 = GAME (default), 1 = PHYSICS
}
// The game's melee runs unarmed or with a melee weapon (GTA IV weapon ids 0 UNARMED, 1 BASEBALLBAT, 2 POOLCUE, 3 KNIFE);
// with a gun in the right hand the left fist keeps the physics route.
inline bool WeaponAllowsGame(int weapon) { return weapon >= 0 && weapon <= 3; }

// which hands run what. PHYSICAL = a hand body (fist / slap / shove / glass / props / doors): the left hand always, the
// right one only unarmed (or the synthetic test's hand); the synthetic swing owns the body frame (the left rests). GAME
// = the hands whose swing edge presses the game's melee: with the GAME route and an allowed weapon the physical hands
// AND the right hand holding the melee weapon (bat / cue / knife: not physical, the swing is the weapon's). SCAN = the
// hands whose tips select the ped candidates (the GAME target pick needs peds near the weapon hand).
struct HandMasks {
  unsigned physical = 0, game = 0;
  unsigned Scan() const { return physical | game; }
};
inline HandMasks ResolveHandMasks(bool leftOk, bool rightOk, int weapon, int route, bool syntheticRight,
                                  bool syntheticOwnsBody) {
  HandMasks m;
  if (leftOk) m.physical |= 1u;
  if (rightOk && (weapon == 0 || syntheticRight)) m.physical |= 2u;
  if (syntheticOwnsBody) m.physical &= 2u;
  if (route == kRouteGame && WeaponAllowsGame(weapon)) {
    m.game = m.physical;
    if (rightOk && weapon >= 1 && weapon <= 3) m.game |= 2u;  // the melee weapon's hand
  }
  return m;
}
// The swing the edge sees: a physical hand = the fist stroke (C8 fistStep speed, the fist gate); the weapon hand = the
// arm's local speed (no fist body there; the hand holds the weapon: closed).
struct SwingIn {
  float speed = 0;
  bool closed = false;
};
inline SwingIn HandSwing(bool physical, bool fistClosed, float fistSpeed, float armSpeed) {
  SwingIn in;
  in.speed = physical ? fistSpeed : armSpeed;
  in.closed = physical ? fistClosed : true;
  return in;
}

struct Tuning {
  float swingMps = 1.6f;   // RDR1 VrMeleeMath.h Swing threshold (fist stroke 1.6 m/s, the C8 port's)
  float rearmMps = 0.9f;   // ours: one press per swing; the next one after the hand slowed below this
  float reach = 1.2f;      // ours: the target point within this of the fist tip
  float coneCos = 0.643f;  // ours: cos 50 deg between the swing and the tip -> target direction
  float playerReach = 2.3f;  // ours: the target within this of the player (the game's melee lunge)
  float chestUp = 0.35f;   // ours: the target point above the ped origin (GTA IV origin ~ pelvis, about 1 m up)
  int64_t pressMs = 120;   // ours: the action held this long (>= 3 game frames at 36 fps: one fresh press)
  int64_t gapMs = 100;     // ours: released at least this long before the next press (a new edge)
  int64_t cooldownMs = 450;  // ours: one game attack per this (GTA IV's jab / cross take ~0.4-0.6 s)
  int64_t confirmMs = 800;   // ours: the game's hit must show (damaged by the player / health down) within this
};

// One press per swing: armed below rearmMps, fires once when a closed fist reaches swingMps.
struct SwingEdge {
  bool armed = true;
  bool Step(float speed, bool fist, const Tuning& t) {
    if (!(speed >= t.rearmMps)) armed = true;
    if (fist && armed && std::isfinite(speed) && speed >= t.swingMps) {
      armed = false;
      return true;
    }
    return false;
  }
};

struct Target {
  float p[3] = {};      // the ped origin (world, Z up)
  float player_dist = 0;  // |ped origin - player origin|
  bool ok = false;
};
enum Why : int { kPicked = 0, kNoTarget, kFar, kCone, kPlayerFar, kNoDir, kWhyCount };
inline constexpr const char* kWhyNames[kWhyCount] = {"picked", "no target", "far from the fist", "off the swing",
                                                     "far from the player", "no swing direction"};
struct Pick {
  int index = -1;
  Why why = kNoTarget;
  float dist = 0, cos = 0;
};
// The ped the swing goes at: its chest point within reach of the tip, inside the swing cone, near the player; the
// nearest such. The refusal reason of the closest candidate otherwise.
inline Pick PickTarget(const float tip[3], const float dir[3], const Target* t, unsigned n, const Tuning& tu) {
  Pick best;
  const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
  if (!(dl > 1e-3f) || !std::isfinite(dl)) {
    best.why = kNoDir;
    return best;
  }
  const float u[3] = {dir[0] / dl, dir[1] / dl, dir[2] / dl};
  float bestDist = 1e9f, refusedDist = 1e9f;
  for (unsigned i = 0; i < n; ++i) {
    if (!t[i].ok) continue;
    const float d[3] = {t[i].p[0] - tip[0], t[i].p[1] - tip[1], t[i].p[2] + tu.chestUp - tip[2]};
    const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!std::isfinite(dist)) continue;
    const float c = dist > 1e-4f ? (d[0] * u[0] + d[1] * u[1] + d[2] * u[2]) / dist : 1.f;
    Why why = kPicked;
    if (dist > tu.reach) why = kFar;
    else if (c < tu.coneCos) why = kCone;
    else if (!(t[i].player_dist <= tu.playerReach)) why = kPlayerFar;
    if (why == kPicked) {
      if (dist < bestDist) {
        bestDist = dist;
        best.index = int(i);
        best.why = kPicked;
        best.dist = dist;
        best.cos = c;
      }
    } else if (best.index < 0 && dist < refusedDist) {
      refusedDist = dist;
      best.why = why;
      best.dist = dist;
      best.cos = c;
    }
  }
  return best;
}

// The press window: Request starts one (cooldown since the last start, gap since the last release), Active while held.
struct Press {
  int64_t start = INT64_MIN / 2, until = INT64_MIN / 2;
  uint64_t presses = 0, refusedCool = 0, refusedGap = 0;
  bool Request(int64_t now, const Tuning& t) {
    if (now < until + t.gapMs) {
      ++refusedGap;
      return false;
    }
    if (now - start < t.cooldownMs) {
      ++refusedCool;
      return false;
    }
    start = now;
    until = now + t.pressMs;
    ++presses;
    return true;
  }
  bool Active(int64_t now) const { return now >= start && now < until; }
};

// After a press: did the GAME hit the target? (HAS_CHAR_BEEN_DAMAGED_BY_CHAR(target, player) after the press cleared
// its last-damage entity, or its health fell.) Past confirmMs without a hit: the physics fallback if the VR fist really
// touched the ped (fallback on), else a plain miss (a swing into the air near a ped stays a game attack only).
enum Verdict : int { kWait = 0, kGameHit, kFallback, kMiss };
inline constexpr const char* kVerdictNames[] = {"wait", "game hit", "fallback", "miss"};
struct Pending {
  bool on = false;
  uint32_t target = 0;
  int64_t t0 = 0;
  int hpBefore = 0;
  bool touched = false;  // the VR fist's swept rays entered this ped's capsules (C8 fistStep)
  int hand = 0;
};
inline Verdict Confirm(int64_t now, const Pending& p, bool damagedByPlayer, int hpNow, bool fallbackOn, const Tuning& t) {
  if (!p.on) return kWait;
  if (damagedByPlayer || hpNow < p.hpBefore) return kGameHit;
  if (now < p.t0 + t.confirmMs) return kWait;
  return p.touched && fallbackOn ? kFallback : kMiss;
}

// ---- open hand: the press push (ours, replaces C8's "medium shove = nothing") ----
struct PushTuning {
  float pressDepthM = 0.025f;  // the palm 2.5 cm into the capsule (tip sphere included) ...
  float pressMps = 0.35f;      // ... moving into it at this or faster
  float holdDepthM = 0.04f;    // or held 4 cm deep ...
  int64_t holdMs = 150;        // ... this long (a slow, steady push)
  int64_t cooldownMs = 700;    // one push per ped and hand per this
  float impulseScale = 0.6f;   // x the C8 KickImpulse(max(approach, 1 m/s)) (RDR1 pushKick 20 N s per m/s)
};
inline bool PressPush(float depthM, float approachMps, int64_t insideMs, const PushTuning& t) {
  if (!std::isfinite(depthM)) return false;
  const bool moving = depthM >= t.pressDepthM && std::isfinite(approachMps) && approachMps >= t.pressMps;
  const bool held = depthM >= t.holdDepthM && insideMs >= t.holdMs;
  return moving || held;
}

// ---- the replay side (gta4_input_hooks.cpp sub_822B7DD0 -> Gta4VrMeleeReplay): published by the script tick ----
inline std::atomic<int64_t> g_press_start{INT64_MIN / 2}, g_press_until{INT64_MIN / 2};
inline std::atomic<int> g_press_action{kActionMeleeAttack1};
inline std::atomic<uint64_t> g_replays{0}, g_merges{0}, g_skipped_user{0};
// Whether a replay of `control` merges the press now: inside the window and the control is the native user's (the
// replay's own epoch test, or the Touch pad's user 0 when the epoch is not valid).
inline bool ReplayMerges(int64_t now, int64_t start, int64_t until, bool nativeUser, uint32_t controlUser) {
  if (!(now >= start && now < until)) return false;
  return nativeUser || controlUser == 0;
}

}  // namespace gta4_vr_meleegame
