// VR MELEE AI: the VR fist's physics hit is applied by the GAME's own ped damage path with the PLAYER as the attacker,
// not by the script native DAMAGE_CHAR. Pure logic (std only), host-tested by
// quest/vr/tests/vr_melee_attacker_tests.cpp (bash quest/vr/tests/run_vr_melee_attacker_tests.sh).
//
// Why (HAND MELEE GAME, PHYSICAL HANDS RDR1: the NPCs reacted physically but never fought back): every punch that the
// game's own melee does not land ends in ApplyPedPlan -> DAMAGE_CHAR (handler 0x825CD078 -> sub_825CB510). Read in the
// generated code, sub_825CB510 only subtracts armour / health (sub_8247E8A8) and, only when the hit kills, gives a
// dying task (sub_824C82B0 with r4 = 0: no killer). It never creates the damage event and never writes the last-damage
// entity (ped +488, sub_8247E8B8): the victim's AI learns nothing - no attacker, no fight / flee, no witnesses, no
// wanted level. The visible reaction was our ragdoll + force. Paths that end there on the GAME route
// (gta4_vr_hands.cpp): the fallback 800 ms after a press the game did not land, every strike whose swing had no game
// target (cone 50 deg / reach / player reach), every strike inside the 450 ms press cool-down, every strike on a second
// ped while one press is pending, and the whole PHYSICS route.
//
// The game's own damage entry: sub_8226C9A8 (the GTA SA CWeapon::GenerateDamageEvent analogue). Its callers are the
// game's damage sources (vehicles sub_82648A18, fire sub_82467700, falls sub_822C1D58, ...) and the script natives
// SET_CHAR_HEALTH (0x825BB5F0, the health 0 path) / KNOCK_PED_OFF_BIKE - so the script thread may call it. Arguments
// (prologue + call sites): r3 the attacker entity, r4 the victim ped, r5 the weapon type (0 unarmed), f1 the damage
// (health units, as DAMAGE_CHAR), f2 (0 in SET_CHAR_HEALTH), r7 a 16-byte vector = the source position (the vehicle site
// passes the attacker's matrix position), r8 a 96-byte hit record, r9 an optional object (0 in most sites). Inside: a
// damage event of the attacker + weapon (sub_824DABA0 at r1+208), the damage response (sub_824DA110 + sub_824DC670:
// health / armour, death, the last-damage entity = the attacker when it is a ped or a vehicle) and, at the end, the event
// added to the victim's event group (ped +540 -> +132, sub_824C25A8) - the ped's AI then reacts by the game's own rules
// (fight / flee / cower, speech, witnesses; HAS_CHAR_BEEN_DAMAGED_BY_CHAR(victim, player) becomes true).
// The hit record is the one SET_CHAR_HEALTH builds (BuildRecord): +0 phInst 0, +16 the position, +32 / +48 the 16 bytes
// at 0x831AB670 (lis -31973, addi -18832), +64 / +68 floats 0, +72 0, +76 int16 -1, +78 0, +80 byte 0, +82 component 0.
// Open hands (slap / shove / press push) keep damage 0 -> no damage, no attacker (RDR1 VrMelee: open hands never report
// the player as an attacker). debug.gta4.vr_melee_attacker 0 = the old DAMAGE_CHAR (control).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace gta4_vr_meleeattacker {

constexpr uint32_t kEngineDamage = 0x8226C9A8u;    // the game's ped damage entry (documentation; called as sub_8226C9A8)
constexpr uint32_t kRecordRowConst = 0x831AB670u;  // SET_CHAR_HEALTH's record rows +32 / +48 (copied at run time)
constexpr int kWeaponUnarmed = 0;
constexpr uint32_t kRecordBytes = 96, kVecBytes = 16;
constexpr uint32_t kRecInst = 0, kRecPos = 16, kRecRowA = 32, kRecRowB = 48, kRecF64 = 64, kRecF68 = 68, kRecW72 = 72,
                   kRecH76 = 76, kRecH78 = 78, kRecB80 = 80, kRecComponent = 82;
constexpr float kMaxDamage = 1000.f;  // a sane cap (GTA IV ped health 100..200 + armour)

// ---- which damage a fist hit uses (debug.gta4.vr_melee_attacker 0|1, default 1 = the player as the attacker) ----
enum DamageRoute : int { kDamageScript = 0, kDamagePlayer = 1 };
inline DamageRoute ResolveDamageRoute(bool propSet, int prop) { return propSet && prop == 0 ? kDamageScript : kDamagePlayer; }
// A plan with damage (the fists; open hands carry 0) goes through the game's damage with the player as the attacker.
inline bool UsePlayerDamage(DamageRoute r, int damage, uint32_t attackerPtr, uint32_t victimPtr) {
  return r == kDamagePlayer && damage > 0 && attackerPtr != 0 && victimPtr != 0 && attackerPtr != victimPtr;
}

// ---- guest (big-endian) layout ----
inline void PutU32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}
inline void PutU16(uint8_t* p, uint16_t v) {
  p[0] = uint8_t(v >> 8);
  p[1] = uint8_t(v);
}
inline void PutF32(uint8_t* p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  PutU32(p, u);
}
inline uint32_t GetU32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
inline uint16_t GetU16(const uint8_t* p) { return uint16_t(uint16_t(p[0]) << 8 | p[1]); }
inline float GetF32(const uint8_t* p) {
  const uint32_t u = GetU32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
// A 16-byte vector (x, y, z, w = 0): the source (r7) and the record's position.
inline void BuildVec(uint8_t* out, const float p[3]) {
  PutF32(out, p[0]);
  PutF32(out + 4, p[1]);
  PutF32(out + 8, p[2]);
  PutF32(out + 12, 0.f);
}
// The hit record exactly as SET_CHAR_HEALTH (0x825BB5F0) builds it for sub_8226C9A8, the position = the hit point.
inline void BuildRecord(uint8_t* out, const float hit[3], const uint8_t row[16]) {
  std::memset(out, 0, kRecordBytes);
  std::memcpy(out + kRecRowA, row, 16);
  std::memcpy(out + kRecRowB, row, 16);
  BuildVec(out + kRecPos, hit);
  PutU16(out + kRecH76, 0xFFFFu);
}

// ---- the call (registers) and its refusals ----
enum Refuse : int { kCallOk = 0, kNoAttacker, kNoVictim, kSelf, kBadDamage, kMisaligned, kOverlap, kRefuseCount };
inline constexpr const char* kRefuseNames[kRefuseCount] = {"ok", "no attacker", "no victim", "attacker = victim",
                                                           "bad damage", "misaligned scratch", "scratch overlap"};
struct Call {
  uint32_t r3 = 0, r4 = 0, r5 = 0, r7 = 0, r8 = 0, r9 = 0;
  double f1 = 0, f2 = 0;
  Refuse why = kCallOk;
};
inline Call PlanCall(uint32_t attacker, uint32_t victim, float damage, uint32_t vecAddr, uint32_t recAddr,
                     int weapon = kWeaponUnarmed) {
  Call c;
  if (!attacker) c.why = kNoAttacker;
  else if (!victim) c.why = kNoVictim;
  else if (attacker == victim) c.why = kSelf;
  else if (!std::isfinite(damage) || !(damage > 0.f) || damage > kMaxDamage) c.why = kBadDamage;
  else if ((vecAddr & 15u) || (recAddr & 15u) || !vecAddr || !recAddr) c.why = kMisaligned;  // lvx128 drops the low bits
  else if (!(recAddr >= vecAddr + kVecBytes || vecAddr >= recAddr + kRecordBytes)) c.why = kOverlap;
  if (c.why != kCallOk) return c;
  c.r3 = attacker;
  c.r4 = victim;
  c.r5 = uint32_t(weapon);  // the game passes its CWeapon type (+20) here
  c.f1 = double(damage);
  c.f2 = 0.0;
  c.r7 = vecAddr;
  c.r8 = recAddr;
  c.r9 = 0;
  return c;
}

// The hit point: the victim's chest (origin + chestUp) moved back along the punch toward the attacker.
inline void HitPoint(const float pedPos[3], const float dir[3], float chestUp, float back, float out[3]) {
  const float l = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
  const bool ok = std::isfinite(l) && l > 1e-4f;
  for (int i = 0; i < 3; ++i) out[i] = pedPos[i] + (i == 2 ? chestUp : 0.f) - (ok ? dir[i] / l * back : 0.f);
}

// ---- headset diagnostics: how a hit was applied, then what the victim's AI did ----
enum Path : int { kPathScript = 0, kPathPlayer, kPathGame, kPathResend, kPathCount };
inline constexpr const char* kPathNames[kPathCount] = {"script DAMAGE_CHAR (no attacker)", "player (game damage)",
                                                       "game melee", "resend after get-up (player)"};
// The reaction probe: kProbeMs after a hit, the victim's combat / flee / melee flags and the player's wanted level.
// VR bug 3: kProbeMs after the victim is back on its feet (Hold: no ragdoll / NM, no get-up task), at most kProbeMaxMs
// after the hit - a ped still down at 1.5 s read "none" although its AI had not acted yet.
constexpr int64_t kProbeMs = 1500;
constexpr int64_t kProbeMaxMs = 8000;
struct Probe {
  uint32_t ped = 0;
  int64_t t0 = 0, due = 0;
  int path = 0, wanted = -1, hp = 0;
  bool on = false;
  int64_t down_ms = 0;  // VR bug 3: the last frame the victim was down (ragdoll / getting up); 0 = never seen down
};
struct Probes {
  std::array<Probe, 4> p{};
  // A new hit on a ped already probed restarts its probe; else a free slot; else the oldest one is replaced.
  void Schedule(int64_t now, uint32_t ped, int path, int wanted, int hp) {
    Probe* slot = nullptr;
    for (auto& q : p)
      if (q.on && q.ped == ped) slot = &q;
    if (!slot)
      for (auto& q : p)
        if (!q.on) {
          slot = &q;
          break;
        }
    if (!slot) {
      slot = &p[0];
      for (auto& q : p)
        if (q.due < slot->due) slot = &q;
    }
    *slot = Probe{ped, now, now + kProbeMs, path, wanted, hp, true};
  }
  // VR bug 3: called every tick for each active probe with the victim's state; while down the probe moves to kProbeMs
  // after now (never past t0 + kProbeMaxMs).
  void Hold(int i, int64_t now, bool down) {
    if (i < 0 || i >= int(p.size())) return;
    Probe& q = p[size_t(i)];
    if (!q.on || !down) return;
    q.down_ms = now;
    q.due = std::min(std::max(q.due, now + kProbeMs), q.t0 + kProbeMaxMs);
  }
  int Due(int64_t now) const {
    for (unsigned i = 0; i < p.size(); ++i)
      if (p[i].on && now >= p[i].due) return int(i);
    return -1;
  }
};
// ---- A ped that was hit reacts to the attacker ----
// The attacker fix sends the fist's damage through the game's damage entry with the player as the attacker (the damage
// event queued to the victim's event group by sub_824C25A8), but ApplyPedPlan then always forced SWITCH_PED_TO_RAGDOLL
// in the same tick: sub_825CD150 -> sub_825CC168 builds a scripted NM task and adds a script-command event
// (sub_82305D68, vtable 0x820104F4, type 98 / 100) through the same sub_824C25A8 right after the damage event; the ped
// then runs the scripted NM 0.3-3 s and its AI never acted on the damage (the event group's arbitration is not traced
// in the generated code). RDR1 VrMelee.h:12-15 applies a fist only through aniMelee::StrikeDamageRemote (damage +
// reaction + AI + event) and never forces a ragdoll on a fist; impulses only after the engine's own ragdoll (pushkick).
// Now: with the game damage accepted (path player) the engine picks the reaction - no scripted ragdoll; the queued kick
// still lands only if the engine ragdolled the ped within 300 ms (RunKicks). Open hands (no damage) and the script
// route keep the scripted ragdoll. debug.gta4.vr_melee_rag 1 = the old scripted ragdoll after the game damage too
// (A/B).
//
// Round 2: the engine-only rule weakened the visible knock-back (the kick lands only if the engine ragdolls the ped; an
// unarmed sub_8226C9A8 hit may not), and it never covered the scripted ragdolls that stay: open hands (slap / shove /
// press push) on a ped the player just punched - on the GAME route too, where the punch itself is the game's own melee
// - and hits inside an NM. Former default rule 2 = SCRIPTED +
// RESEND: the scripted ragdoll stays (the knock-back as before), and once the ped is back on its feet the damage event
// with the player as the attacker is sent again (EngineDamage, kResendDamage hp, the game's own damage entry on the
// script thread as every fist hit): the AI acts on an event that no scripted NM follows. debug.gta4.vr_melee_rag 0 =
// engine (round 1), 1 = scripted without a resend (before), 2 = scripted + resend.
// Default: do not interrupt a standing ped's response with scripted NM. Keep the resend when the victim
// was down already, an open-hand shove interrupted the response, or a game hit lost its attacker.
enum RagRule : int { kRagEngine = 0, kRagScripted = 1, kRagResend = 2, kRagNatural = 3, kRagRuleCount };
inline constexpr const char* kRagRuleNames[kRagRuleCount] = {"ENGINE", "SCRIPTED", "SCRIPTED+RESEND", "NATURAL"};
inline bool CanResend(RagRule rule) { return rule == kRagResend || rule == kRagNatural; }
inline RagRule ResolveRagRule(bool propSet, int prop) {
  if (!propSet) return kRagNatural;
  return prop == 0 ? kRagEngine : prop == 1 ? kRagScripted : kRagResend;
}
enum RagDecision : int { kRagNone = 0, kRagForced, kRagLeftToEngine, kRagAlready, kRagDecisionCount };
inline constexpr const char* kRagNames[kRagDecisionCount] = {"none", "scripted", "engine", "already"};
inline RagDecision DecideRagdoll(RagRule rule, int path, int ragMaxMs, bool ragdollNow) {
  if (ragMaxMs <= 0) return kRagNone;
  if (ragdollNow) return kRagAlready;
  if (path == kPathPlayer && (rule == kRagEngine || rule == kRagNatural)) return kRagLeftToEngine;
  return kRagForced;
}

// A blunt weapon knocks a standing ped down: the scripted ragdoll with the damage event sent again afterwards.
inline RagRule RuleFor(RagRule rule, bool forceRagdoll) { return forceRagdoll && rule == kRagNatural ? kRagResend : rule; }

// ---- round 2 (F3b): the player's damage event sent again when the ped is up ----
// Why it is armed: a punch whose damage event (path player) a scripted NM follows or lands inside (forced / already
// ragdoll); an open hand's scripted NM on a ped whose last damage entity is the player (the NM would eat the response to
// that punch); a game hit that lowered the health without the player as the last damage entity. Never with rule 0 / 1
// (the A/B controls) nor with the script damage route (vr_melee_attacker 0 = no attacker on purpose).
enum ResendWhy : int { kResendNone = 0, kResendPunch, kResendOpenHand, kResendGameNoAttacker, kResendWhyCount };
inline constexpr const char* kResendWhyNames[kResendWhyCount] = {"none", "punch under a scripted NM",
                                                                 "open hand NM on a ped the player damaged",
                                                                 "game hit without the player as attacker"};
inline ResendWhy NeedResend(RagRule rule, DamageRoute route, RagDecision rag, int path, bool lastDamageByPlayer) {
  if (!CanResend(rule) || route != kDamagePlayer) return kResendNone;
  if (rag != kRagForced && rag != kRagAlready) return kResendNone;
  if (path == kPathPlayer) return kResendPunch;
  if (path < 0 && lastDamageByPlayer) return kResendOpenHand;
  return kResendNone;
}
inline ResendWhy NeedResendGameHit(RagRule rule, DamageRoute route, bool byPlayer) {
  return CanResend(rule) && route == kDamagePlayer && !byPlayer ? kResendGameNoAttacker : kResendNone;
}
constexpr int64_t kResendUpMs = 250;       // up (no ragdoll / NM, no get-up task) this long after the last down frame
constexpr int64_t kResendNoDownMs = 1000;  // never seen down after the arm: sent 1 s after it
constexpr int64_t kResendMaxMs = 8000;     // still down 8 s after the arm: sent anyway
constexpr int64_t kResendGapMs = 3000;     // at most one resend per ped per 3 s (each costs kResendDamage)
constexpr float kResendDamage = 1.f;       // health units (> 0: sub_8226C9A8's call is refused at 0, PlanCall)
// Never to a ped at or below this health (no kill by a resend): just above the resend's own damage (the round-2 floor was
// 110). A recorded session has ONE punched ped below 100 hp (142 -> 92 hp by the hit, 86 hp 1.5 s later while still
// ragdolled, IS_CHAR_DEAD 0). Its health drained while it lay down, so it may have been dying: that is no proof that a
// ped below 100 hp gets up and fights back. Hence kResendFullHp below.
constexpr int kResendMinHp = 2;  // = kResendDamage + 1 (vr_melee_attacker_tests checks it)
enum ResendDue : int { kDueNot = 0, kDueUp, kDueNeverDown, kDueCap, kResendDueCount };
inline constexpr const char* kResendDueNames[kResendDueCount] = {"not due", "up", "never down", "8 s cap"};
// Round 3: below kResendFullHp a ped is resent to only when it was SEEN UP again (kDueUp: down, then up for 250 ms).
// The never-down timeout and the 8 s cap (the ped may still be down, maybe dying) send only at >= kResendFullHp (the
// round-2 rules). The basis is logged with each decision (device line field `basis=`).
constexpr int kResendFullHp = 100;
enum ResendBasis : int { kBasisFullHp = 0, kBasisHurtUp, kBasisHurtNotUp, kResendBasisCount };
inline constexpr const char* kResendBasisNames[kResendBasisCount] = {"hp>=100 any due", "hp<100 seen up",
                                                                     "hp<100 not seen up"};
inline ResendBasis ResendBasisOf(int hp, ResendDue due) {
  if (hp >= kResendFullHp) return kBasisFullHp;
  return due == kDueUp ? kBasisHurtUp : kBasisHurtNotUp;
}
enum ResendOutcome : int { kResendSent = 0, kResendDead, kResendLowHp, kResendHurtNotUp, kResendGap, kResendGone,
                           kResendRefused, kResendDry, kResendNoAttacker, kResendOutcomeCount };
inline constexpr const char* kResendOutcomeNames[kResendOutcomeCount] = {"SENT", "skipped: dead", "skipped: low health",
                                                                         "skipped: below 100 hp, not seen up",
                                                                         "skipped: 3 s gap", "skipped: gone",
                                                                         "refused", "DRY",
                                                                         "dropped: no valid attacker at the 8 s cap"};
// ---- round 3: the resend's attacker is resolved at the fire, never taken from an older tick ----
// gta4_vr_hands.cpp writes g_me / g_me_ptr / g_me_pos only on a tick with the hands gate open, but a resend falls due on
// any tick: in a car, in the VR menu, not first person, ragdolled, dead, respawning. With the gate closed the stored
// CPed* is the one of the last open tick; a player ped recreated since then (death / arrest respawn, a model change) makes
// it a dangling pointer handed to the game's damage entry as the attacker. The fire therefore resolves the player ped this
// tick (g_player_ped -> PedPointer) and sends only when that pointer is non-zero, equals the stored one, the player is
// alive and the gate is open. Otherwise nothing is sent: the slot is kept (one "refused: <why>" line) while it is due, and
// dropped at the 8 s cap (kResendNoAttacker).
enum ResendAttacker : int { kAttackerOk = 0, kAttackerNone, kAttackerStale, kAttackerDead, kAttackerGateClosed,
                            kResendAttackerCount };
inline constexpr const char* kResendAttackerNames[kResendAttackerCount] = {"ok", "no player", "attacker stale",
                                                                           "player dead", "gate closed"};
inline ResendAttacker CheckResendAttacker(uint32_t freshPtr, uint32_t storedPtr, bool gateOpen, bool playerDead) {
  if (!freshPtr || !storedPtr) return kAttackerNone;
  if (freshPtr != storedPtr) return kAttackerStale;
  if (playerDead) return kAttackerDead;
  if (!gateOpen) return kAttackerGateClosed;
  return kAttackerOk;
}
enum ResendHold : int { kHoldNotDue = 0, kHoldFirst, kHoldAgain, kHoldDropped };
struct ResendSlot {
  uint32_t ped = 0;
  int64_t t0 = 0, down_ms = 0;  // the arm; the last frame seen down (0 = never)
  int why = kResendNone;
  bool on = false;
  bool held = false;  // round 3: due but refused for want of a valid attacker (logged once per arm)
};
struct Resends {
  std::array<ResendSlot, 4> s{};
  std::array<uint32_t, 8> sentPed{};
  std::array<int64_t, 8> sentAt{};
  unsigned sentNext = 0;
  // A ped already armed restarts its slot (a new scripted NM); else a free slot; else the oldest arm is replaced.
  // Returns true for a new arm (false: re-armed).
  bool Arm(int64_t now, uint32_t ped, int why) {
    if (!ped || why == kResendNone) return false;
    ResendSlot* slot = nullptr;
    bool fresh = true;
    for (auto& q : s)
      if (q.on && q.ped == ped) {
        slot = &q;
        fresh = false;
      }
    if (!slot)
      for (auto& q : s)
        if (!q.on) {
          slot = &q;
          break;
        }
    if (!slot) {
      slot = &s[0];
      for (auto& q : s)
        if (q.t0 < slot->t0) slot = &q;
    }
    *slot = ResendSlot{ped, now, 0, why, true};
    return fresh;
  }
  // Every tick for each armed slot with its ped's state (ragdoll / NM or a get-up task = down).
  void Step(int i, int64_t now, bool down) {
    if (i < 0 || i >= int(s.size())) return;
    ResendSlot& q = s[size_t(i)];
    if (q.on && down) q.down_ms = now;
  }
  ResendDue DueOf(int i, int64_t now) const {
    if (i < 0 || i >= int(s.size()) || !s[size_t(i)].on) return kDueNot;
    const ResendSlot& q = s[size_t(i)];
    if (now - q.t0 >= kResendMaxMs) return kDueCap;
    if (q.down_ms) return now - q.down_ms >= kResendUpMs ? kDueUp : kDueNot;
    return now - q.t0 >= kResendNoDownMs ? kDueNeverDown : kDueNot;
  }
  int Due(int64_t now, ResendDue* why) const {
    for (unsigned i = 0; i < s.size(); ++i) {
      const ResendDue d = DueOf(int(i), now);
      if (d != kDueNot) {
        if (why) *why = d;
        return int(i);
      }
    }
    return -1;
  }
  // Round 3: a due slot on a tick without a valid attacker (CheckResendAttacker != kAttackerOk) is not sent and not
  // freed: kept (kHoldFirst once per arm, then kHoldAgain) until the 8 s cap, where it is freed (kHoldDropped).
  ResendHold Hold(int i, int64_t now) {
    const ResendDue d = DueOf(i, now);
    if (d == kDueNot) return kHoldNotDue;
    ResendSlot& q = s[size_t(i)];
    if (d == kDueCap) {
      q.on = false;
      return kHoldDropped;
    }
    if (q.held) return kHoldAgain;
    q.held = true;
    return kHoldFirst;
  }
  // At the fire (the slot is freed by the caller; due = why it fired): send only to a live ped above kResendMinHp (2 hp),
  // below kResendFullHp only when it was seen up (round 3), and whose last resend is kResendGapMs old; a send is
  // recorded per ped.
  ResendOutcome Decide(int64_t now, uint32_t ped, bool dead, int hp, ResendDue due) {
    if (dead) return kResendDead;
    if (!(hp > kResendMinHp)) return kResendLowHp;
    if (ResendBasisOf(hp, due) == kBasisHurtNotUp) return kResendHurtNotUp;
    for (unsigned i = 0; i < sentPed.size(); ++i)
      if (sentPed[i] == ped && now - sentAt[i] < kResendGapMs) return kResendGap;
    sentPed[sentNext % sentPed.size()] = ped;
    sentAt[sentNext % sentPed.size()] = now;
    ++sentNext;
    return kResendSent;
  }
};

// What the AI did, one word for the line and the 5 s counters.
enum React : int { kReactNone = 0, kReactFight, kReactFlee, kReactMelee, kReactDead, kReactCount };
inline constexpr const char* kReactNames[kReactCount] = {"none", "fight", "flee", "melee", "dead"};
inline React ReactOf(bool dead, bool melee, bool combat, bool flee) {
  if (dead) return kReactDead;
  if (melee) return kReactMelee;
  if (combat) return kReactFight;
  if (flee) return kReactFlee;
  return kReactNone;
}

}  // namespace gta4_vr_meleeattacker
