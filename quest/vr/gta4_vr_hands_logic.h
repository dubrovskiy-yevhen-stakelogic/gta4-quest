// PHYSICAL HANDS: the pure logic of the hand hits (no engine, no threads; host test quest/vr/tests/vr_hands_tests.cpp).
// The RDR1 mechanics come VERBATIM from gta4_vr_hands_rdr1.h (generated from native\src\vr\VrMeleeMath.h /
// VrHandPhysMath.h); this header holds only the GTA IV glue around them:
//  - the RDR1 levers and their values (Config; every RDR1 value names its source line),
//  - the nearby filter (RDR1 VrMelee::Engine::scan: reach 2.5 m round the armed hands, nearest first, at most 8 candidates;
//    bodies only for 3 within 1.6 m of a palm), the scan cadence (every 3 ticks while a hand swings, else every 30),
//  - the GTA IV ped body (bone capsules in the Z-up world, RDR1 capsuleSpecs radii),
//  - the open-hand touch edge (RDR1 TouchIn from the capsule normal),
//  - what a hit does in GTA IV (PedPlan: DAMAGE_CHAR health, SWITCH_PED_TO_RAGDOLL times, APPLY_FORCE_TO_PED kick),
//  - car glass (window from the hand in the car's model box -> SMASH_CAR_WINDOW index 0..3),
//  - props (the hand entering a small dynamic object's box -> APPLY_FORCE_TO_OBJECT),
//  - the action budget (per-target cool-down RDR1 150 ms + our global token bucket) - fail closed.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "gta4_vr_hands_rdr1.h"

namespace gta4_vr_hands {

using rdr::Vec3;

// ============================================== levers ==============================================
struct Config {
  // RDR1 VrMelee.h:198-200 Config: fist tip 8 cm along the aim from the grip, ray radius 4 cm, ray offset 4 cm; reach
  // 2.5 m (candidates round the armed hands); one strike per victim per 150 ms across both hands.
  float fistTip = .08f, fistRadius = .04f, fistOffset = .04f, reach = 2.5f, victimCooldownMs = 325.f;
  // RDR1 VrMelee.h:1295 / VrHandPhysMath.h:1252: bodies for up to 3 candidates within 1.6 m of a live palm; VrMelee.h:675
  // maxCandidates 8.
  float bodyRange = 1.6f;
  unsigned bodyMax = 3, maxCandidates = 8;
  // RDR1 VrHandPhysMath.h:75 slapMps 1.4, :83 shoveMps 1.2, :102 glassMps 2.0, :133 pushFirmMps 1.6 / pushFirmM 1 cm /
  // pushArmMps 1.5, :134 pushKickK 20 N s per m/s (at least 1 m/s), pushKickMaxNs 150, :145 pushDownMps 2.8.
  float slapMps = 1.4f, shoveMps = 1.2f, glassMps = 2.f, pushFirmMps = 1.6f, pushFirmM = .01f, pushArmMps = 1.5f;
  float kickK = 20.f, kickMaxNs = 150.f, pushDownMps = 2.8f;
  // RDR1 VrMeleeMath.h:380-385 (fistKo .34, fistKoStrong .5 at 3.5 m/s).
  rdr::DamageConfig damage{};
  // GTA IV: the alive span of a ped's health (DAMAGE_CHAR units; a ped dies 100 below full). RDR1 KO points = maxKO x k
  // -> GTA IV damage = healthSpan x k (fist 11, strong 16). Our mapping, not RDR1.
  float healthSpan = 32.f;
  // RDR1 VrMelee.h:2680-2697: the scan every 3 ticks while a hand is armed (moving), every 30 ticks otherwise.
  unsigned scanArmed = 3, scanIdle = 30;
  // Ours (fail closed): at most `burst` engine actions at once, refilled at actionsPerSec; one action per hand per tick.
  float actionsPerSec = 6.f, burst = 4.f;
  // Ours: ragdoll times (ms) of the GTA IV reaction - RDR1's reaction nodes (UP_* / KNCKBK* / SHOVED) have no GTA IV
  // script equivalent; a short ragdoll is the stagger, a long one the knockdown.
  int staggerMinMs = 300, staggerMaxMs = 700, knockMinMs = 1200, knockMaxMs = 3000;
  // Ours: cars (glass) within carReach of a hand. The pane plane sits glassInset inside the model box side; the glass band
  // starts glassBelt of the box height above its bottom. (No car-speed gate: RDR1 GLASS has none - its approach is the
  // hand's own velocity along the pane normal, VrHandPhys.h:2353; the local swing gate below keeps a car driving past a
  // still hand from smashing. The unused carMaxMps "stationary cars only" lever was removed)
  float carReach = 4.f, glassInset = .10f, glassDepth = .25f, glassOut = .15f, glassBelt = .55f;
  // Ours: props (RDR1 unfreeze limit unfreezeKg 50, VrHandPhysMath.h:97): small dynamic objects within propReach of a
  // hand, entered at propMps or more; impulse = mass x min(speed, propMaxMps) (RDR1 kickProp: the hand's contact speed).
  float propReach = 1.f, propMaxKg = 50.f, propMps = 1.6f, propMaxMps = 6.f, propCooldownMs = 300.f;
};

// ============================================== small helpers ==============================================
inline float Clamp(float v, float lo, float hi) { return std::isfinite(v) ? std::min(std::max(v, lo), hi) : lo; }
inline bool Fin(float v) { return std::isfinite(v); }

// The fist / finger tip of a grip pose: grip + R * (aim in grip x tip), aim = the RDR1 / GTA IV default aim in the grip
// frame (gta4_vr_arm_ik.h DefaultAimInGrip, (0, -.7071, -.7071)); ay / az = the grip's +y / +z axes in the same space.
inline Vec3 GripTip(Vec3 grip, Vec3 ay, Vec3 az, float tip) {
  constexpr float k = .70710678f;
  return grip + (ay * -k + az * -k) * tip;
}
// The palm's outward normal (OpenXR grip: +x into the right palm / out of the left one, gta4_vr_player.h VrHands).
inline Vec3 PalmOut(Vec3 ax, bool right) { return rdr::normalized(right ? -ax : ax, {0, 0, 0}); }

// ============================================== nearby filter ==============================================
// RDR1 VrMelee::Engine::scan (VrMelee.h:1036-1043): d = the distance of a creature to the nearest ARMED hand, skipped
// beyond reach, sorted nearest first, at most maxOut kept. GTA IV: a ped's position is its root (about the pelvis,
// RDR1 adds 1 m to the feet for the same point).
struct Near {
  unsigned index = 0;
  float d = 0;
};
inline unsigned SelectNear(const Vec3* pos, const bool* ok, unsigned n, const Vec3 hands[2], unsigned armed, float reach,
                           unsigned maxOut, Near* out) {
  unsigned m = 0;
  std::array<Near, 256> tmp{};
  for (unsigned i = 0; i < n && m < tmp.size(); ++i) {
    if (!ok[i] || !rdr::finite(pos[i])) continue;
    float d = 1e9f;
    for (unsigned h = 0; h < 2; ++h)
      if ((armed >> h & 1u) && rdr::finite(hands[h])) d = std::min(d, (pos[i] - hands[h]).length());
    if (!(d <= reach)) continue;
    tmp[m++] = {i, d};
  }
  std::sort(tmp.begin(), tmp.begin() + m, [](const Near& a, const Near& b) { return a.d < b.d || (a.d == b.d && a.index < b.index); });
  m = std::min(m, maxOut);
  for (unsigned i = 0; i < m; ++i) out[i] = tmp[i];
  return m;
}
// RDR1 VrMelee.h:2685 / :2692: scan now? (armed: every scanArmed ticks or when there is no candidate; idle: every scanIdle).
inline bool ScanDue(uint64_t tick, uint64_t lastScan, bool armed, unsigned candidates, const Config& c) {
  if (armed) return tick - lastScan >= c.scanArmed || candidates == 0;
  return tick - lastScan >= c.scanIdle;
}

// ============================================== GTA IV ped body ==============================================
// Bone world positions of one ped (sub_822FC408(ped, out, id) rows +48 = position; ids gta4_vr_player.h: head 1205, neck
// 1204, spine 1202 / 1203 / 13984 / 13985, left arm 1216 clavicle 1217 upper 1218 forearm 1219 hand, right 1223 / 1224 /
// 1225 / 1232). root = the ped's matrix position (about the pelvis). Z up.
struct PedBones {
  Vec3 root{}, head{}, neck{};
  std::array<Vec3, 4> spine{};
  std::array<std::array<Vec3, 4>, 2> arm{};  // [left, right][clavicle, upper arm, forearm, hand]
  bool rootOk = false, headOk = false, neckOk = false;
  std::array<bool, 4> spineOk{};
  std::array<std::array<bool, 4>, 2> armOk{};
};
// RDR1 capsuleSpecs (VrMeleeMath.h:304-308) on the GTA IV bones, Z up: head (r .11, lift .08), neck->upper spine (.12),
// upper->lower spine chest (.17), lower spine->root belly (.16), upper arm (.06), forearm (.05); legs (no GTA IV leg
// ids known): one capsule from the root 0.9 m down (r .12, zone LEFT_LEG). The spine bones are ordered by height (their
// id order is not verified). Without head and root: the RDR1 actorCapsule (VrMeleeMath.h:357) above the feet (root - 1 m).
inline unsigned BuildPedBody(const PedBones& b, rdr::Body& out) {
  out.count = 0;
  const auto add = [&](Vec3 a, Vec3 p, float r, int zone, uint8_t kind) {
    if (out.count >= rdr::maxCapsules || !rdr::finite(a) || !rdr::finite(p)) return;
    if ((a - p).length() > 1.5f) return;  // RDR1 buildBody: a bone far from its partner never forms a part
    rdr::Capsule c{};
    c.a = a;
    c.b = p;
    c.radius = r;
    c.zone = zone;
    c.kind = kind;
    out.capsules[out.count++] = c;
  };
  if (!b.headOk || !b.rootOk) {
    if (!b.rootOk || !rdr::finite(b.root)) return 0;
    const Vec3 feet = b.root - Vec3(0, 0, 1.f);
    rdr::Capsule c{};
    c.a = feet + Vec3(0, 0, .35f);
    c.b = feet + Vec3(0, 0, 1.45f);
    c.radius = .25f;
    c.zone = 1;
    c.kind = 7;
    out.capsules[out.count++] = c;
    return out.count;
  }
  // spine: highest = upper (RDR1 spine03), lowest = lower (spine00)
  int hi = -1, lo = -1;
  for (int i = 0; i < 4; ++i) {
    if (!b.spineOk[size_t(i)] || !rdr::finite(b.spine[size_t(i)])) continue;
    if (hi < 0 || b.spine[size_t(i)].z > b.spine[size_t(hi)].z) hi = i;
    if (lo < 0 || b.spine[size_t(i)].z < b.spine[size_t(lo)].z) lo = i;
  }
  add(b.head + Vec3(0, 0, .08f), b.head + Vec3(0, 0, .08f), .11f, 0, 0);
  if (b.neckOk && hi >= 0) add(b.neck, b.spine[size_t(hi)], .12f, 0, 1);
  if (hi >= 0 && lo >= 0 && hi != lo) add(b.spine[size_t(hi)], b.spine[size_t(lo)], .17f, 1, 2);
  if (lo >= 0) add(b.spine[size_t(lo)], b.root, .16f, 3, 3);
  else add(b.neckOk ? b.neck : b.head, b.root, .17f, 1, 2);
  for (int s = 0; s < 2; ++s) {
    const auto& a = b.arm[size_t(s)];
    const auto& ok = b.armOk[size_t(s)];
    if (ok[1] && ok[2]) add(a[1], a[2], .06f, 5 + s, 4);
    if (ok[2] && ok[3]) add(a[2], a[3], .05f, 5 + s, 4);
  }
  add(b.root, b.root - Vec3(0, 0, .9f), .12f, 7, 5);
  return out.count;
}

// ============================================== open-hand touch ==============================================
// Inside a capsule (plus extra)?
inline bool InsideCapsule(Vec3 p, const rdr::Capsule& c, float extra) {
  return rdr::finite(p) && rdr::pointSegmentDistance2(p, c.a, c.b) <= (c.radius + extra) * (c.radius + extra);
}
// The first capsule of a body the point is inside (-1 none); ties: the first in body order (head first).
inline int InsideBody(Vec3 p, const rdr::Body& b, float extra) {
  for (unsigned i = 0; i < b.count; ++i)
    if (InsideCapsule(p, b.capsules[i], extra)) return int(i);
  return -1;
}
// RDR1 TouchIn (VrHandPhysMath.h:1262-1265, 1368) from the GTA IV contact edge: n = the capsule's outward normal at the
// tip, vRel = the tip's velocity minus the ped's, a = the approach along -n, speed = |vRel|, tangent = the speed along the
// surface, facing = palm normal . -n, side = the hand's direction . the ped's right row, swing / arm = the local arm speed
// (RDR1 Swing speed of this hand).
inline rdr::TouchIn MakeTouch(const rdr::Capsule& c, Vec3 tip, Vec3 vRel, Vec3 palmOut, Vec3 pedRight, float armSpeed) {
  rdr::TouchIn t{};
  t.capKind = int(c.kind);
  const Vec3 axis = rdr::capsuleAxisPoint(c, tip);
  const Vec3 n = rdr::normalized(tip - axis, rdr::normalized(Vec3(-vRel.x, -vRel.y, 0.f), {1, 0, 0}));
  t.speed = vRel.length();
  t.a = -rdr::dot(vRel, n);
  const Vec3 tan = vRel - n * rdr::dot(vRel, n);
  t.tangent = tan.length();
  t.facing = rdr::dot(palmOut, -n);
  t.side = rdr::dot(rdr::normalized(vRel, {0, 0, 0}), rdr::normalized(pedRight, {0, 0, 0}));
  t.swing = armSpeed;
  t.arm = armSpeed;
  return t;
}

// ============================================== what a hit does (GTA IV) ==============================================
enum PlanKind : uint8_t { kPlanNone = 0, kPlanFist, kPlanFistStrong, kPlanSlap, kPlanShove, kPlanKnock, kPlanWeapon, kPlanWeaponHeavy, kPlanCount };
inline constexpr std::array<const char*, kPlanCount> kPlanNames{"none", "fist", "fist_strong", "slap", "shove", "knockdown",
                                                                "weapon", "weapon_heavy"};
struct PedPlan {
  PlanKind kind = kPlanNone;
  int damage = 0;               // DAMAGE_CHAR health units (0 = none: RDR1 open hands never damage)
  int ragMinMs = 0, ragMaxMs = 0;  // SWITCH_PED_TO_RAGDOLL (0 = no ragdoll)
  float kickNs = 0;             // APPLY_FORCE_TO_PED impulse (N s) along `dir` once ragdoll
  float hapticAmp = 0;
  int hapticMs = 0;
  int reaction = 0;             // RDR1 reactionType (fists)
  int weapon = 0;               // the weapon id of the damage (0 = unarmed)
  bool forceRagdoll = false;    // a blunt weapon: the scripted ragdoll on a standing ped too
};
// RDR1 pushKick (VrHandPhysMath.h:133-134): pushKickK N s per m/s of approach (at least 1 m/s), at most pushKickMaxNs.
inline float KickImpulse(const Config& c, float approach) { return std::min(c.kickK * std::max(Fin(approach) ? approach : 0.f, 1.f), c.kickMaxNs); }
// A fist strike (RDR1 VrMelee strike: fistDamage, reactionType; haptic VrMelee.h:1277 .55 / 45 ms, a kill 1.0 / 90 ms
// is the caller's): strong (>= fistStrongSpeed: RDR1 KNCKBK*) = knockdown ragdoll + kick, weak (RDR1 UP_*) = stagger.
inline PedPlan PlanFist(const Config& c, float speed, Vec3 dir, Vec3 victimRight) {
  PedPlan p{};
  if (!Fin(speed) || speed <= 0.f) return p;
  const float ko = rdr::fistDamage(c.damage, 1.f, speed);  // fraction of the span
  p.damage = int(std::lround(ko * c.healthSpan));
  p.reaction = rdr::reactionType(true, dir, victimRight, speed, c.damage.fistStrongSpeed);
  const bool strong = p.reaction >= 4;
  p.kind = strong ? kPlanFistStrong : kPlanFist;
  p.ragMinMs = strong ? c.knockMinMs : c.staggerMinMs;
  p.ragMaxMs = strong ? c.knockMaxMs : c.staggerMaxMs;
  p.kickNs = strong ? KickImpulse(c, speed) : .5f * KickImpulse(c, speed);
  p.hapticAmp = .55f;
  p.hapticMs = 45;
  return p;
}
// An open-hand touch (RDR1 touchVerdict, graded): slap = no damage, a stagger (RDR1 slap reaction, haptic .5 / 40 ms);
// shove: firm (RDR1 pushTier: a >= pushFirmMps, depth >= pushFirmM, arm >= pushArmMps) = stagger + kick, knockdown at
// a >= pushDownMps (RDR1 graded push, haptic .5), a medium shove = nothing in GTA IV (RDR1: a mover offset only).
inline PedPlan PlanTouch(const Config& c, rdr::TouchKind kind, float a, float depthM, float arm) {
  PedPlan p{};
  if (kind == rdr::TouchSlap) {
    p.kind = kPlanSlap;
    p.ragMinMs = c.staggerMinMs;
    p.ragMaxMs = c.staggerMaxMs;
    p.kickNs = .25f * KickImpulse(c, a);
    p.hapticAmp = .5f;
    p.hapticMs = 40;
    return p;
  }
  if (kind != rdr::TouchShove) return p;
  const bool firm = Fin(a) && a >= c.pushFirmMps && Fin(depthM) && depthM >= c.pushFirmM && Fin(arm) && arm >= c.pushArmMps;
  if (!firm) return p;
  const bool knock = a >= c.pushDownMps;
  p.kind = knock ? kPlanKnock : kPlanShove;
  p.ragMinMs = knock ? c.knockMinMs : c.staggerMinMs;
  p.ragMaxMs = knock ? c.knockMaxMs : c.staggerMaxMs;
  p.kickNs = KickImpulse(c, a);
  p.hapticAmp = knock ? .5f : .35f;
  p.hapticMs = 30;
  return p;
}
// VR FIX (gta4_vr_melee_game_logic.h PressPush; ours): an open hand pressed into a ped below the firm-shove speed
// pushes it - the stagger ragdoll + scale x KickImpulse(max(approach, 1 m/s)) along the push (the firm shove above
// keeps its own plan). No damage (RDR1: open hands never damage).
inline PedPlan PlanPressPush(const Config& c, float approach, float scale) {
  PedPlan p{};
  p.kind = kPlanShove;
  p.ragMinMs = c.staggerMinMs;
  p.ragMaxMs = c.staggerMaxMs;
  p.kickNs = (Fin(scale) && scale > 0.f ? scale : 0.f) * KickImpulse(c, std::max(Fin(approach) ? approach : 0.f, 1.f));
  p.hapticAmp = .35f;
  p.hapticMs = 30;
  return p;
}

// ============================================== car glass ==============================================
// A vehicle's model box (GET_MODEL_DIMENSIONS: min / max in the model frame, x right, y forward, z up = the entity
// matrix rows +0 / +16 / +32).
struct Box {
  Vec3 mn{}, mx{};
  bool Valid() const {
    return rdr::finite(mn) && rdr::finite(mx) && mx.x - mn.x > .3f && mx.y - mn.y > .3f && mx.z - mn.z > .3f &&
           mx.x - mn.x < 8.f && mx.y - mn.y < 30.f && mx.z - mn.z < 8.f;
  }
};
// A world point in an entity's frame (rows r, f, u, position p).
inline Vec3 ToLocal(Vec3 w, Vec3 r, Vec3 f, Vec3 u, Vec3 p) {
  const Vec3 d = w - p;
  return {rdr::dot(d, r), rdr::dot(d, f), rdr::dot(d, u)};
}
// SMASH_CAR_WINDOW index (0x8259A310 -> sub_82595D10; table 0x82AA409C = {30, 31, 32, 33} = window_lf / window_rf /
// window_lr / window_rr, car bone table 0x82A98D10): 0 front left, 1 front right, 2 rear left, 3 rear right. The
// windscreens (28 / 29) have no index there.
enum GlassFail : uint8_t { kGlassHit = 0, kGlassBox, kGlassSide, kGlassBand, kGlassEdge, kGlassSpeed, kGlassFailCount };
inline constexpr std::array<const char*, kGlassFailCount> kGlassFailNames{"hit", "box", "side", "band", "edge", "speed"};
struct GlassHit {
  int window = -1;
  float approach = 0;
  float local = 0;  // the hand's own (tracking-space) speed of this tick, m/s
  GlassFail fail = kGlassBox;
};
// prev / now = the tip in the car frame one tick apart (dt s). A hit = the tip crosses the side pane plane (|x| =
// half width - glassInset) inward this tick, inside the glass band (z above glassBelt of the height, y between the
// wheel arches), at glassMps or more along the inward normal (RDR1 GLASS: a pane hit at glassMps or more, the
// controller's approach). Front / rear by y against the box middle.
// localMps: the hand's own swing speed in the tracking space (OpenXR LOCAL, as the fist path's swing) - the world tip
// also moves with the locomotion, the snap / smooth turn (the basis turns about the player: a snap at arm's length is
// ~10-20 m/s of world "speed") and a passing car; a hit needs the swing itself at glassMps too.
inline GlassHit GlassStep(const Box& b, Vec3 prev, Vec3 now, float dt, const Config& c, float localMps) {
  GlassHit g{};
  g.local = Fin(localMps) ? localMps : 0.f;
  if (!b.Valid() || !rdr::finite(prev) || !rdr::finite(now) || !(dt > 1e-3f) || dt > .2f) return g;
  const float cx = .5f * (b.mn.x + b.mx.x), half = .5f * (b.mx.x - b.mn.x);
  const float px = prev.x - cx, nx = now.x - cx;
  g.fail = kGlassSide;
  if (px * nx < 0.f && std::fabs(px) > .05f) return g;  // crossed the middle: not a side window move
  const bool left = nx < 0.f;
  const float plane = half - c.glassInset;
  g.fail = kGlassBand;
  const float h = b.mx.z - b.mn.z, len = b.mx.y - b.mn.y;
  if (now.z < b.mn.z + c.glassBelt * h || now.z > b.mx.z - .02f) return g;
  if (now.y < b.mn.y + .22f * len || now.y > b.mx.y - .25f * len) return g;
  g.fail = kGlassEdge;
  const float ap = std::fabs(px), an = std::fabs(nx);
  if (!(ap > plane && an <= plane && an >= plane - c.glassDepth)) return g;
  if (ap > half + c.glassOut + 1.f) return g;  // a jump, not a swing
  g.approach = (ap - an) / dt;
  g.fail = kGlassSpeed;
  if (!(g.approach >= c.glassMps) || !(g.local >= c.glassMps)) return g;
  const bool front = now.y >= .5f * (b.mn.y + b.mx.y) - .05f * len;
  g.window = (front ? 0 : 2) + (left ? 0 : 1);
  g.fail = kGlassHit;
  return g;
}
// The point of a window for the synthetic test (debug.gta4.vr_hands_test car): the pane plane, mid band.
inline Vec3 WindowPoint(const Box& b, int window, const Config& c) {
  const float cx = .5f * (b.mn.x + b.mx.x), half = .5f * (b.mx.x - b.mn.x), len = b.mx.y - b.mn.y;
  const bool left = window == 0 || window == 2, front = window == 0 || window == 1;
  const float x = cx + (left ? -1.f : 1.f) * (half - c.glassInset - .05f);
  const float y = front ? .5f * (b.mn.y + b.mx.y) + .15f * len : .5f * (b.mn.y + b.mx.y) - .12f * len;
  const float z = b.mn.z + (c.glassBelt + .5f * (1.f - c.glassBelt)) * (b.mx.z - b.mn.z);
  return {x, y, z};
}

// ============================================== props ==============================================
struct PropHit {
  bool hit = false;
  float speed = 0, impulseNs = 0;
};
// prev / now in the object's frame, box = its model box expanded by the fist radius; velW = the tip's world velocity
// relative to the object. A hit = the tip enters the box this tick at propMps or more, the object not heavier than
// propMaxKg (mass from GET_OBJECT_MASS; <= 0 = unknown = no hit). The speed is never more than the hand's own swing
// localMps (tracking space; locomotion / snap turn are not a kick, see GlassStep).
inline PropHit PropStep(const Box& b, Vec3 prev, Vec3 now, Vec3 velW, float massKg, const Config& c, float localMps) {
  PropHit r{};
  if (!rdr::finite(prev) || !rdr::finite(now) || !rdr::finite(velW) || !(massKg > 0.f) || massKg > c.propMaxKg) return r;
  const Vec3 mn = b.mn - Vec3(c.fistRadius, c.fistRadius, c.fistRadius), mx = b.mx + Vec3(c.fistRadius, c.fistRadius, c.fistRadius);
  if (!rdr::finite(mn) || !rdr::finite(mx) || !(mx.x > mn.x && mx.y > mn.y && mx.z > mn.z)) return r;
  if (mx.x - mn.x > 3.f || mx.y - mn.y > 3.f || mx.z - mn.z > 3.f) return r;  // not a small prop
  const auto in = [&](Vec3 p) { return p.x >= mn.x && p.x <= mx.x && p.y >= mn.y && p.y <= mx.y && p.z >= mn.z && p.z <= mx.z; };
  if (in(prev) || !in(now)) return r;
  r.speed = std::min(velW.length(), Fin(localMps) ? std::max(localMps, 0.f) : 0.f);
  if (!(r.speed >= c.propMps)) return r;
  r.hit = true;
  r.impulseNs = massKg * std::min(r.speed, c.propMaxMps);
  return r;
}

// ============================================== the action budget ==============================================
// Every engine action (damage / ragdoll / force / smash) asks Allow(target, nowMs) first: the target's own cool-down
// (RDR1 victimCooldownMs 150, VrMelee.h:1172 marks across both hands) and a global token bucket (ours). False = no
// action (counted by the caller). Fail closed: a non-monotonic clock refuses.
struct Budget {
  struct Mark {
    uint32_t key = 0;
    int64_t ms = -1000000;
  };
  std::array<Mark, 16> marks{};
  float tokens = 0;
  int64_t lastMs = -1;
  bool Allow(uint32_t key, int64_t nowMs, float cooldownMs, float perSec, float burst) {
    if (lastMs < 0) {
      lastMs = nowMs;
      tokens = burst;
    }
    if (nowMs < lastMs) return false;
    tokens = std::min(burst, tokens + float(nowMs - lastMs) * 1e-3f * perSec);
    lastMs = nowMs;
    for (const auto& m : marks)
      if (m.key == key && key != 0 && double(nowMs - m.ms) < double(cooldownMs)) return false;
    if (tokens < 1.f) return false;
    tokens -= 1.f;
    auto* oldest = &marks[0];
    for (auto& m : marks)
      if (m.ms < oldest->ms) oldest = &m;
    *oldest = {key, nowMs};
    return true;
  }
};

// ============================================== the gate ==============================================
// The hands act only with every bit clear (gta4_vr_hands.cpp Gta4VrHandsScript).
enum GateBit : unsigned {
  kGateNoPlayer = 1u,       // no player ped handle / pointer
  kGateNotFirstPerson = 2u,
  kGateNotOnFoot = 4u,      // cheats tick g_on_foot: in a car, ragdoll, in the air or swimming
  kGateNoControl = 8u,      // IS_PLAYER_CONTROL_ON false (cutscene, mission fail / restart fade, wasted)
  kGateMenu = 16u,
  kGateNoAnchor = 32u,      // the player's matrix unreadable
  kGateVehicle = 64u,       // the anchor is a vehicle (CPed+572 bit 0x20000000)
};
inline unsigned GateWhy(bool player, bool firstPerson, bool onFoot, bool control, bool menu, bool anchored, bool vehicle) {
  unsigned w = 0;
  if (!player) w |= kGateNoPlayer;
  if (!firstPerson) w |= kGateNotFirstPerson;
  if (!onFoot) w |= kGateNotOnFoot;
  if (!control) w |= kGateNoControl;
  if (menu) w |= kGateMenu;
  if (!anchored) w |= kGateNoAnchor;
  else if (vehicle) w |= kGateVehicle;
  return w;
}

// ============================================== unattended test spawns ==============================================
// debug.gta4.vr_hands_spawn car / obj put the test target into the scene. Run 2 spawned the car at a fixed 3.2 m to the
// player's right - where the car the player just left can stand (the player exits by the driver door, the car on his
// right) - and the hands gate closed 0.4 s later for good. The spot is now chosen clear of every vehicle and ped and on
// the player's own ground level, the car turned so its long side faces the player.
struct SpotConfig {
  float carGap = 2.f;         // player centre -> the new car's near side
  float carMaxCentre = 3.6f;  // the car centre stays within the hands' car reach (4 m) of the chest probe
  float otherCarR = 3.4f;     // another vehicle's centre -> the new car's rectangle (a 2.6 m half-length + margin)
  float pedClear = 1.f;       // a ped's centre -> the new car's rectangle
  float groundTol = .6f;      // the ground under the car centre and both ends vs the player's ground
  float objAhead = .9f;       // a prop: this far from the player, ahead first
  float objPedClear = .7f, objCarClear = 3.f;
};
enum SpotFail : uint8_t { kSpotCar = 0, kSpotPed, kSpotGround, kSpotFailCount };
inline constexpr std::array<const char*, kSpotFailCount> kSpotFailNames{"car", "ped", "ground"};
// The distance of a point from a rectangle in the XY plane (centre c, unit axes ax (half a) / ay (half b)).
inline float RectDist2D(Vec3 p, Vec3 c, Vec3 ax, Vec3 ay, float a, float b) {
  const float dx = p.x - c.x, dy = p.y - c.y;
  const float x = std::max(std::fabs(dx * ax.x + dy * ax.y) - a, 0.f), y = std::max(std::fabs(dx * ay.x + dy * ay.y) - b, 0.f);
  return std::sqrt(x * x + y * y);
}
// GTA IV heading (degrees, 0 = +Y, counter-clockwise; the entity's right row = (cos h, sin h), forward = (-sin h, cos h))
// whose RIGHT row is the horizontal direction u.
inline float HeadingWithRight(Vec3 u) {
  float h = std::atan2(u.y, u.x) * 57.29578f;
  if (h < 0.f) h += 360.f;
  return h;
}
inline Vec3 RightOfHeading(float deg) { return {std::cos(deg * .017453293f), std::sin(deg * .017453293f), 0.f}; }
inline Vec3 FwdOfHeading(float deg) { return {-std::sin(deg * .017453293f), std::cos(deg * .017453293f), 0.f}; }
struct Spot {
  bool ok = false;
  int dir = -1;  // index into the tried directions
  Vec3 at{};     // x, y; z = the ground there
  float headingDeg = 0;
  std::array<unsigned, kSpotFailCount> fails{};
};
// The 8 directions round the player (degrees from his forward, clockwise = toward his right): right first, then left,
// the back, the front last (the ped tests spawn 1.2 m ahead).
inline constexpr std::array<float, 8> kSpotDirs{90.f, -90.f, 135.f, -135.f, 180.f, 45.f, -45.f, 0.f};
inline Vec3 DirFromForward(Vec3 fwd, float degClockwise) {
  const Vec3 f = rdr::normalized(Vec3(fwd.x, fwd.y, 0.f), {0, 1, 0});
  const Vec3 r{f.y, -f.x, 0.f};  // the player's right in a Z-up world
  const float a = degClockwise * .017453293f;
  return f * std::cos(a) + r * std::sin(a);
}
// ground(x, y, &z) -> bool: the map ground under (x, y) (GET_GROUND_Z_FOR_3D_COORD from just above the player's level).
// halfW / halfL: the car model box half width / half length. Every candidate needs: no other vehicle centre within
// otherCarR of the car rectangle, no ped (the player included) within pedClear, the ground under the centre and both
// ends found and within groundTol of the player's ground. Fail closed: no spot.
template <class Ground>
inline Spot PickCarSpot(Vec3 player, Vec3 fwd, float playerGround, float halfW, float halfL, const Vec3* cars, unsigned nCars,
                        const Vec3* peds, unsigned nPeds, Ground&& ground, const SpotConfig& sc = {}) {
  Spot s{};
  if (!rdr::finite(player) || !rdr::finite(fwd) || !Fin(playerGround) || !(halfW > .3f) || !(halfL > .3f) || halfW > 4.f ||
      halfL > 8.f)
    return s;
  const float centre = std::min(halfW + sc.carGap, sc.carMaxCentre);
  if (centre - halfW < 1.2f) return s;  // a wide model: not near enough the player without touching him
  for (int i = 0; i < int(kSpotDirs.size()); ++i) {
    const Vec3 u = DirFromForward(fwd, kSpotDirs[size_t(i)]);
    const Vec3 c{player.x + u.x * centre, player.y + u.y * centre, playerGround};
    const float h = HeadingWithRight(u);
    const Vec3 ax = RightOfHeading(h), ay = FwdOfHeading(h);
    bool bad = false;
    for (unsigned k = 0; k < nCars && !bad; ++k)
      if (!(RectDist2D(cars[k], c, ax, ay, halfW, halfL) >= sc.otherCarR)) bad = true;
    if (bad) {
      ++s.fails[kSpotCar];
      continue;
    }
    if (!(RectDist2D(player, c, ax, ay, halfW, halfL) >= sc.pedClear)) bad = true;
    for (unsigned k = 0; k < nPeds && !bad; ++k)
      if (!(RectDist2D(peds[k], c, ax, ay, halfW, halfL) >= sc.pedClear)) bad = true;
    if (bad) {
      ++s.fails[kSpotPed];
      continue;
    }
    float zc = 0;
    for (int e = -1; e <= 1 && !bad; ++e) {
      const Vec3 q = c + ay * (float(e) * std::max(halfL - .3f, 0.f));
      float z = 0;
      if (!ground(q.x, q.y, &z) || !Fin(z) || std::fabs(z - playerGround) > sc.groundTol) bad = true;
      if (e == 0) zc = z;
    }
    if (bad) {
      ++s.fails[kSpotGround];
      continue;
    }
    s.ok = true;
    s.dir = i;
    s.at = {c.x, c.y, zc};
    s.headingDeg = h;
    return s;
  }
  return s;
}
// A small prop: objAhead from the player, ahead first, then ahead-left / ahead-right / left / right.
inline constexpr std::array<float, 5> kObjDirs{0.f, -45.f, 45.f, -90.f, 90.f};
template <class Ground>
inline Spot PickObjSpot(Vec3 player, Vec3 fwd, float playerGround, const Vec3* cars, unsigned nCars, const Vec3* peds,
                        unsigned nPeds, Ground&& ground, const SpotConfig& sc = {}) {
  Spot s{};
  if (!rdr::finite(player) || !rdr::finite(fwd) || !Fin(playerGround)) return s;
  for (int i = 0; i < int(kObjDirs.size()); ++i) {
    const Vec3 u = DirFromForward(fwd, kObjDirs[size_t(i)]);
    const Vec3 c{player.x + u.x * sc.objAhead, player.y + u.y * sc.objAhead, playerGround};
    bool bad = false;
    for (unsigned k = 0; k < nCars && !bad; ++k)
      if (!(std::hypot(cars[k].x - c.x, cars[k].y - c.y) >= sc.objCarClear)) bad = true;
    if (bad) {
      ++s.fails[kSpotCar];
      continue;
    }
    for (unsigned k = 0; k < nPeds && !bad; ++k)
      if (!(std::hypot(peds[k].x - c.x, peds[k].y - c.y) >= sc.objPedClear)) bad = true;
    if (bad) {
      ++s.fails[kSpotPed];
      continue;
    }
    float z = 0;
    if (!ground(c.x, c.y, &z) || !Fin(z) || std::fabs(z - playerGround) > sc.groundTol) {
      ++s.fails[kSpotGround];
      continue;
    }
    s.ok = true;
    s.dir = i;
    s.at = {c.x, c.y, z};
    return s;
  }
  return s;
}

// The unattended test needs a clear area: one run found the docks car 1.3 m from the player after he left it (cars 1
// near: every car spot refused, every prop spot too). debug.gta4.vr_hands_spawn away moves the player
// (SET_CHAR_COORDINATES, test-only) to the first spot of kAwayDist x kSpotDirs with no vehicle centre within
// awayCarClear, no ped within awayPedClear, open sky (the ground probed from +3 m and from +30 m is the same, within
// groundTol of his
// ground: no roof, crane, container or water) and level ground on a 3 m ring round it (where the test car / prop go).
inline constexpr std::array<float, 3> kAwayDist{12.f, 16.f, 20.f};
struct AwayConfig {
  float awayCarClear = 10.f, awayPedClear = 2.f, groundTol = .6f, ring = 3.f;
};
enum AwayFail : uint8_t { kAwayCar = 0, kAwayPed, kAwaySky, kAwayRing, kAwayFailCount };
inline constexpr std::array<const char*, kAwayFailCount> kAwayFailNames{"car", "ped", "sky", "ring"};
struct AwaySpot {
  bool ok = false;
  int dir = -1, dist = -1;  // indices into kSpotDirs / kAwayDist
  Vec3 at{};
  std::array<unsigned, kAwayFailCount> fails{};
};
// ground(x, y, zFrom, &z) -> bool: GET_GROUND_Z_FOR_3D_COORD from zFrom.
template <class Ground>
inline AwaySpot PickAwaySpot(Vec3 player, Vec3 fwd, float playerGround, const Vec3* cars, unsigned nCars, const Vec3* peds,
                             unsigned nPeds, Ground&& ground, const AwayConfig& ac = {}) {
  AwaySpot s{};
  if (!rdr::finite(player) || !rdr::finite(fwd) || !Fin(playerGround)) return s;
  const auto level = [&](float x, float y, float from, float* z) {
    return ground(x, y, playerGround + from, z) && Fin(*z) && std::fabs(*z - playerGround) <= ac.groundTol;
  };
  for (int d = 0; d < int(kAwayDist.size()); ++d)
    for (int i = 0; i < int(kSpotDirs.size()); ++i) {
      const Vec3 u = DirFromForward(fwd, kSpotDirs[size_t(i)]);
      const Vec3 c{player.x + u.x * kAwayDist[size_t(d)], player.y + u.y * kAwayDist[size_t(d)], playerGround};
      bool bad = false;
      for (unsigned k = 0; k < nCars && !bad; ++k)
        if (!(std::hypot(cars[k].x - c.x, cars[k].y - c.y) >= ac.awayCarClear)) bad = true;
      if (bad) {
        ++s.fails[kAwayCar];
        continue;
      }
      for (unsigned k = 0; k < nPeds && !bad; ++k)
        if (!(std::hypot(peds[k].x - c.x, peds[k].y - c.y) >= ac.awayPedClear)) bad = true;
      if (bad) {
        ++s.fails[kAwayPed];
        continue;
      }
      float z = 0, zSky = 0;
      if (!level(c.x, c.y, 3.f, &z) || !level(c.x, c.y, 30.f, &zSky) || std::fabs(zSky - z) > .3f) {
        ++s.fails[kAwaySky];
        continue;
      }
      for (int k = 0; k < 8 && !bad; ++k) {
        const Vec3 r = DirFromForward(fwd, 45.f * float(k));
        float zr = 0;
        if (!level(c.x + r.x * ac.ring, c.y + r.y * ac.ring, 3.f, &zr)) bad = true;
      }
      if (bad) {
        ++s.fails[kAwayRing];
        continue;
      }
      s.ok = true;
      s.dir = i;
      s.dist = d;
      s.at = {c.x, c.y, z};
      return s;
    }
  return s;
}

// SMASH_CAR_WINDOW only queues the smash (0x8259A310 -> sub_82595D10 -> sub_8231FA60 -> sub_8231F538 appends a request
// to the 128-entry queue at 0x82D56280; the fragment break runs later in the frame), so IS_VEH_WINDOW_INTACT read right
// after it still says 1 - run 3's "intact 1 -> 1". The verdict is read again kGlassVerifyMs after the smash.
inline constexpr std::array<int, 2> kGlassVerifyMs{300, 1500};
struct GlassVerify {
  uint32_t car = 0;
  int window = -1, stage = 0;
  int64_t t0 = 0;
  // the stage due at nowMs (0-based index into kGlassVerifyMs), -1 = none; Advance() after reading it
  int Due(int64_t nowMs) const {
    if (!car || stage >= int(kGlassVerifyMs.size()) || nowMs < t0) return -1;
    return nowMs - t0 >= kGlassVerifyMs[size_t(stage)] ? stage : -1;
  }
  void Advance() {
    if (++stage >= int(kGlassVerifyMs.size())) *this = {};
  }
};

}  // namespace gta4_vr_hands
