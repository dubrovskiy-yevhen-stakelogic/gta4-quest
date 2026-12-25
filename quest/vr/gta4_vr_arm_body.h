#pragma once
// The GTA IV glue of RDR1 VR's arm / hand / finger IK (gta4_vr_arm_ik.h = RDR1 VrArmIk.h verbatim). Pure: guest memory
// is a byte pointer + 32-bit guest addresses, no Android headers, host-tested (quest/vr/tests/vr_arm_ik_tests.cpp).
//
// Ported from RDR1 VrBody.h (native\src\vr): freeHandTarget (B:779-784, upm 1, the default aim), stepWeight (B:883),
// blendTarget (B:897-904), composeTo (B:549-553), the per-arm rig measurement from the bind pose (B:581-608), solveArm
// (B:821-846, globals only), the on-foot arm loop (B:1618-1655 + :1798-1840 without the horse, holsters, weapon
// derivation, support hand, hand physics) and the wrist drift check of hook B (B:1870-1881, count only).
//
// GTA IV memory (verified in gta4_recomp.71.cpp sub_828D5060 :31395-31480, sub_828D4ED0 :31157-31217):
//  crSkeleton: +4 data, +12 locals (stride 80, matrix in the first 64 bytes), +20 globals (stride 64, world);
//  data: +4 parent table (u32 per bone), +16 bind locals (stride 64), +20 u16 bone count. Matrices: 4 rows of 16 bytes
//  (x, y, z, w big-endian floats), p' = row0 * x + row1 * y + row2 * z + row3, G[i] = L[i] x G[parent] (rows) =
//  Gparent * L in the column form of gta4_vr_armik (same meaning as RDR1's little-endian rows). The update writes the
//  globals to its r5, which is NOT always skeleton+20 (sub_824E7448 passes a stack buffer): the caller must pass r5.
//
// Deviations from RDR1 (all glue): the locals are never written (the pose cannot stick; OFF = today's path exactly);
// bones are found by id (gta4_vr_player.h kIkIds) and the clavicle subtree is a descendant LIST (any order in memory),
// not a contiguous range; the hand rig is refused when the thumb is not on the index side or the wrist frame is mirrored.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "gta4_vr_arm_ik.h"
#include "gta4_vr_loco_logic.h"  // The body gate bits (kBodyGate*)

namespace gta4_vr_armrdr {
namespace A = gta4_vr_armik;

constexpr uint32_t kGuestLimit = 0xF0000000u;
constexpr int kMaxBones = 256;
constexpr uint32_t kLocalStride = 80, kGlobalStride = 64, kBindStride = 64;

// (gta4_vr_arm_aim.h): the weapon matrix axes that are the barrel / the up, per weapon type (eWeapon < 32); +1 / -1 =
// +x / -x, 2 = y, 3 = z, 0 = unknown (step 6 refuses the type: `calib`). EMPTY in code: filled only from
// debug.gta4.vr_arm_aim_axes (no measured table yet).
struct AimAxisTable {
  static constexpr int kTypes = 32;
  int8_t barrel[kTypes] = {}, up[kTypes] = {};
  // C2 WEAPON AIM RDR1 (gta4_vr_weapon.h g_auto_axis): the barrel axis measured from the muzzle locator, used only for a
  // type without a barrel + up entry (step 6's auto placement); all 0 unless WEAPON AIM RDR1.
  int8_t auto_barrel[kTypes] = {};
};

// ---- the single place of the sub-switch defaults (RDR1 Config values; the main switch is the VR menu row "arm_ik") ----
struct ArmRdrConfig {
  bool fingers = true;     // debug.gta4.vr_arm_fingers: grip / trigger finger poses (0 = the animation's fingers)
  bool clavicle = true;    // debug.gta4.vr_arm_clavicle: RDR1 clavicle assist (0.98 reach, max 15 deg)
  float stretch_cm = 10.0f;// debug.gta4.vr_arm_stretch_cm: RDR1 soft arm stretch
  float roll = 0.5f;       // debug.gta4.vr_arm_roll (percent): wrist twist share into the forearm roll bone
  float ramp_s = 0.2f;     // RDR1 rampS: blend in / out of the IK pose
  bool dry = false;        // debug.gta4.vr_arm_dry: solve and count, write nothing
  float pause_s = 0.3f;    // a gap between solves longer than this restarts the ramp (first person lost, menu ...)
  // follow-up (ours, not RDR1: RDR1 switches the finger mode instantly, only the arm weight ramps):
  float finger_blend_s = 0.15f;  // debug.gta4.vr_arm_finger_ms: Native <-> Free finger blend (0 = instant, RDR1)
  bool left_native = true;       // debug.gta4.vr_arm_left_native: left fingers = the animation's while a two-handed
                                 // weapon is out and the left controller is not gripping (kLeftGripFree)
  // (each acts only while the main switch is on):
  bool car = false;   // debug.gta4.vr_arm_rdr_car: the driving arms through PoseArm (ArmRdrCar); 0 = the classic car path
  bool gates = true;  // debug.gta4.vr_arm_gates: RDR1's arm gates (cover, climb, car entry ...: kArmGateMask) on foot
  // IK2 (each acts only while the main switch is on):
  bool head_lock = false;  // debug.gta4.vr_head_lock: step 7W, RDR1 head lock (gta4_vr_head_lock.h); RDR1 default true
  bool wprobe = false;     // debug.gta4.vr_arm_wprobe: weapon / aim probe, log only (gta4_vr_arm_wprobe.h)
  // + F1 (each acts only while the main switch is on, all OFF):
  int aim = 0;                 // debug.gta4.vr_arm_aim: step 6 Derived wrist; 1 = while a firearm is held (RDR1), 2 = only
                               // with task 6 (aiming); 0 = off
  float aim_pitch_deg = 0.f;   // debug.gta4.vr_arm_aim_pitch_deg -45..45 (RDR1 W:566-569 offsets, for a person's check)
  float aim_roll_deg = 0.f;    // debug.gta4.vr_arm_aim_roll_deg -45..45
  AimAxisTable aim_axes;       // debug.gta4.vr_arm_aim_axes "<type>:<barrel>,<up>[;...]" (empty = every type `calib`)
  bool two_hand = false;       // debug.gta4.vr_arm_2h: step 8 SupportGate + the 8B left target + the LB mask
  bool two_hand_aim = false;   // debug.gta4.vr_arm_2h_aim: the two-hand bend of the aim (needs aim >= 1 and two_hand)
  // (debug.gta4.vr_arm_sup_anchor, default 1): the support (left) hand target on a two-handed weapon is anchored on the
  // GUN (RDR1 VrBody.h supportTarget: the bore line, a latched fraction grip -> muzzle, the palm under the fore-end,
  // world up); 0 = the 8B relation of the animated wrists (walk cycles moved the hand along / into the gun).
  bool sup_anchor = true;
  // vr-fixw item 1 (debug.gta4.vr_arm_sup_grip, default 1): the support window along the bore starts at the holding
  // controller's grip (RDR1 VrBody.h:862 attachment), not at the GTA IV weapon origin (0 = the origin, A/B).
  bool sup_grip = true;
  float fake_mm = 0.f, fake_hz = 0.5f, fake_deg = 15.f;  // debug.gta4.vr_arm_fake "<mm>[,<hz>[,<deg>]]" (F1, tests only)
  // IK4 (gta4_vr_arm_wfollow.h; acts only while the main switch is on): debug.gta4.vr_arm_wfollow 0 off (no guest call
  // or write), 1 measure the weapon placement against our wrist (log only, both placement sites), 2 re-place the weapon
  // on our wrist at sub_823270D0, 3 at sub_823270D0 and sub_823D6EE8.
  int wfollow = 0;
  // IK4 hook B (gta4_vr_arm_hookb.h; acts only while the main switch is on): debug.gta4.vr_arm_hookb 0 off, 1 measure,
  // 2..6 write at T / M / P / L+M / C; _how 0 re-solve / 1 rigid / 2 absolute; _when 0 only with task 6 / 1 always /
  // 2 whenever the chain differs from our last write at the site (any aim state).
  int hookb = 0, hookb_how = 0, hookb_when = 0;
  // VR bug 1: the arms released to the animation for the whole knock-down (ragdoll, get-up, the knock view's head
  // override) + knock_hold_ms after its last frame. debug.gta4.vr_arm_knock 0 = the old gate (only the ragdoll byte,
  // through g_on_foot / kBodyGateRagdoll), debug.gta4.vr_arm_knock_ms the hold (0..2000).
  bool knock = true;
  int knock_hold_ms = 250;
};

// ---- RDR1's arm gates -> the GTA IV body gate bits ------------------------------------------------------------
// RDR1 VrBody.h:19-21 / :279-281 (gate list), moverGate :487-516, contextGate :518-528: while a gate is closed the arms
// are not wanted (B:1630 `wanted = armOk && gateOpen`) and ramp out over rampS 0.2 s to the native pose. The GTA IV
// sources are the body yaw gate bits (gta4_vr_loco_logic.h GateBodyYaw, read by gta4_vr_loco::BodyYawGate from this
// update's ped, the TU8 natives' own tests replicated read-only):
//   RDR1 DEAD                      -> kBodyGateDead (health <= 0, sub_825CDB50) | kBodyGateNoPed (no player ped)
//   RDR1 RAGDOLL                   -> kBodyGateRagdoll (*(ped+1800) == 6, IS_PED_RAGDOLL sub_825C72C8)
//                                     | kBodyGateGetUp (VR bug 1: IS_CHAR_GETTING_UP, RDR1's NM recovery is inside its gate)
//   RDR1 LADDER (ledge / ladder)   -> kBodyGateClimbing (IS_PED_CLIMBING sub_825C9290 -> sub_825C1C18: task 254 / 287)
//                                     | kBodyGateClimb (mb+80 & 0x02000000: climb / ladder / vault)
//   RDR1 COVER                     -> kBodyGateCover (IS_PED_IN_COVER sub_825C52E0 -> sub_825BE450: task 1054)
//   RDR1 LOCKED / SCRIPTED / CUTSCENE -> kBodyGateControl (IS_PLAYER_CONTROL_ON false)
//   RDR1 VEHICLE (riding / transition) -> kBodyGateVehicle (CPed+572 & 0x20000000) | kBodyGateEnterCar (task 734,
//                                     IS_CHAR_GETTING_IN_TO_A_CAR) | kBodyGateLeaveCar (task 738)
//   RDR1 NOT_ON_FOOT               -> kBodyGateSwimming (IS_CHAR_SWIMMING; OUR mapping: GTA IV has no player state enum)
// Not mapped (no GTA IV counterpart proven): MOUNTED, MOUNTED_WEAPON, GRINGO, DUEL, SUSPENDED. Left open on purpose (not
// RDR1 arm gates): the body yaw switch (kBodyGateOff), the VR menu, aiming (kBodyGateTargetting), first person (the
// caller's own VR HANDS gate covers it).
constexpr uint32_t kArmGateMask = gta4_vr_loco::kBodyGateNoPed | gta4_vr_loco::kBodyGateSwimming |
                                  gta4_vr_loco::kBodyGateVehicle | gta4_vr_loco::kBodyGateControl |
                                  gta4_vr_loco::kBodyGateCover | gta4_vr_loco::kBodyGateClimbing |
                                  gta4_vr_loco::kBodyGateClimb | gta4_vr_loco::kBodyGateEnterCar |
                                  gta4_vr_loco::kBodyGateRagdoll | gta4_vr_loco::kBodyGateDead |
                                  gta4_vr_loco::kBodyGateLeaveCar | gta4_vr_loco::kBodyGateGetUp;
// The closed RDR1 arm gates among the body gate bits (0 = open).
inline uint32_t ArmGateBits(uint32_t body_gate) { return body_gate & kArmGateMask; }

// ---- VR bug 1: the arms released for the whole knock-down -----------------------------------
// Knocked down, the view goes to Niko's head (KNOCK VIEW) but the hands stay on the controllers and twist. The arm gate
// followed only *(ped+1800) == 6 (g_on_foot / kBodyGateRagdoll); the knock view lasts ragdoll + get-up + grace + filter
// recovery (gta4_vr_knockdown_logic.h). RDR1 VrBody.h:488-503 gates on the mover's ragdoll word (its NM recovery
// included) and :1987-1988 re-reads the ragdoll byte in the skeleton hook. KnockArmStep runs in the skeleton hook from
// this update's ped (no 50 ms cheats-tick lag) and returns the closed bits; any bit = no solve (RDR path: ramp out 0.2
// s, the classic path: not run), the arms come back through the RDR1 ramp (0.2 s) after the hold.
constexpr uint32_t kArmGateKnockView = 1u << 16;  // the knock view overrides the head (gta4_vr::g_knock_override_ms)
constexpr uint32_t kArmGateKnockHold = 1u << 17;  // < knock_hold_ms after the last ragdoll / get-up / knock-view frame
struct KnockArmIn {
  bool ragdoll = false;     // *(ped+1800) == 6 (IS_PED_RAGDOLL)
  bool getting_up = false;  // IS_CHAR_GETTING_UP (gta4_vr_loco_logic.h kGetUpTasks)
  bool knock_view = false;  // the knock view's head override is recent
};
struct KnockArmState {
  bool have = false;      // a knock frame was seen (last_ms valid)
  bool released = false;  // the last step returned bits
  int64_t last_ms = 0, start_ms = 0;
  uint32_t episodes = 0, bits = 0;  // episodes started; the OR of the bits of the current / last episode
};
inline uint32_t KnockArmStep(KnockArmState& s, const KnockArmIn& in, int64_t now_ms, bool on, int hold_ms) {
  if (!on) {
    const uint32_t episodes = s.episodes;
    s = KnockArmState{};
    s.episodes = episodes;
    return 0;
  }
  uint32_t b = 0;
  if (in.ragdoll) b |= gta4_vr_loco::kBodyGateRagdoll;
  if (in.getting_up) b |= gta4_vr_loco::kBodyGateGetUp;
  if (in.knock_view) b |= kArmGateKnockView;
  if (b) {
    s.have = true;
    s.last_ms = now_ms;
  } else if (s.have && now_ms >= s.last_ms && now_ms - s.last_ms < int64_t(hold_ms)) {
    b = kArmGateKnockHold;
  } else {
    s.have = false;
  }
  if (b && !s.released) {
    ++s.episodes;
    s.start_ms = now_ms;
    s.bits = 0;
  }
  s.released = b != 0;
  s.bits |= b;
  return b;
}

// GTA IV eWeapon (gta4_vr_cheats.cpp table): 10 pump shotgun, 11 combat shotgun, 13 SMG, 14 AK-47, 15 M4, 16 sniper,
// 17 combat sniper, 18 rocket launcher = held with both hands (the left hand on the fore-end in the animation). The bat,
// knife, throwables, pistols and the micro SMG (12) are one-handed; -1 (unknown) is not two-handed.
inline bool TwoHandedWeapon(int weapon) { return weapon == 10 || weapon == 11 || (weapon >= 13 && weapon <= 18); }
constexpr float kLeftGripFree = 0.5f;  // left grip at or above this = the player's own hand (Free fingers)
// Does this hand hold an item (-> the animation's fingers, RDR1 FingerMode::Native)? Right: any weapon but unarmed
// (-1 unknown counts as holding, as before). Left: ours, see left_native.
inline bool HandHolds(bool right, int weapon, float grip, const ArmRdrConfig& c) {
  if (right) return weapon != 0;
  return c.left_native && TwoHandedWeapon(weapon) && !(grip >= kLeftGripFree);
}
// The RDR path's verdict for one update: true = it handled the arms (the classic path must not run). jobs = arms that
// had a solve job, applied = arms PoseArm posed. Every job failed -> nothing was written -> false (classic path, the
// previous behaviour for that update). No job at all (both arms fully the animation's) stays handled, as before.
inline bool RdrHandled(int jobs, int applied) { return !(jobs > 0 && applied == 0); }

inline uint32_t Be32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
inline float BeF(const uint8_t* p) {
  const uint32_t v = Be32(p);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline void StoreBeF(uint8_t* p, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
// Rows a, b, c, d at +0, +16, +32, +48; the w lanes are neither read nor written.
inline A::Mat34 LoadMat34BE(const uint8_t* m) {
  A::Vec3 r[4];
  for (int i = 0; i < 4; ++i) r[i] = {BeF(m + 16 * i), BeF(m + 16 * i + 4), BeF(m + 16 * i + 8)};
  return {r[0], r[1], r[2], r[3]};
}
inline void StoreMat34BE(uint8_t* m, const A::Mat34& v) {
  const A::Vec3 r[4] = {v.a, v.b, v.c, v.d};
  for (int i = 0; i < 4; ++i) {
    StoreBeF(m + 16 * i, r[i].x);
    StoreBeF(m + 16 * i + 4, r[i].y);
    StoreBeF(m + 16 * i + 8, r[i].z);
  }
}
inline bool GuestPtr(uint32_t p) { return p != 0 && p < kGuestLimit; }

struct GuestSkel {
  uint32_t skeleton = 0, data = 0, locals = 0, globals = 0, parents = 0, bind = 0;
  int count = 0;
};
// update_out = the r5 of this sub_828D5060 call (where it wrote the globals).
inline bool ReadGuestSkel(const uint8_t* base, uint32_t skeleton, uint32_t update_out, GuestSkel* s, const char** why) {
  *s = GuestSkel{};
  const auto fail = [why](const char* w) {
    if (why) *why = w;
    return false;
  };
  if (!GuestPtr(skeleton)) return fail("SKEL");
  s->skeleton = skeleton;
  s->data = Be32(base + skeleton + 4);
  s->locals = Be32(base + skeleton + 12);
  s->globals = Be32(base + skeleton + 20);
  if (!GuestPtr(s->data) || !GuestPtr(s->locals) || !GuestPtr(s->globals)) return fail("PTR");
  s->parents = Be32(base + s->data + 4);
  s->bind = Be32(base + s->data + 16);
  if (!GuestPtr(s->parents) || !GuestPtr(s->bind)) return fail("PTR");
  uint16_t raw;
  std::memcpy(&raw, base + s->data + 20, 2);
  s->count = __builtin_bswap16(raw);
  if (s->count < 1 || s->count > kMaxBones) return fail("COUNT");
  if (update_out != s->globals) return fail("R5");  // checked last: "R5" = everything else was readable
  if (why) *why = "OK";
  return true;
}
// Parent index of bone i (-1 root), -2 = out of range / malformed.
inline int ParentOf(const uint8_t* base, const GuestSkel& s, int i) {
  if (i < 0 || i >= s.count) return -2;
  const int32_t p = int32_t(Be32(base + s.parents + uint32_t(i) * 4u));
  if (p == i || p < -1 || p >= s.count) return -2;
  return p;
}
inline uint8_t* GlobalAt(uint8_t* base, const GuestSkel& s, int i) { return base + s.globals + uint32_t(i) * kGlobalStride; }
inline uint8_t* LocalAt(uint8_t* base, const GuestSkel& s, int i) { return base + s.locals + uint32_t(i) * kLocalStride; }
inline const uint8_t* BindAt(const uint8_t* base, const GuestSkel& s, int i) {
  return base + s.bind + uint32_t(i) * kBindStride;
}

// RDR1 composeTo (B:549-553): bind transform of `bone` in the frame of `ancestor` (composed bind locals, max 16 steps).
inline bool ComposeTo(const uint8_t* base, const GuestSkel& s, int bone, int ancestor, A::Mat34& out) {
  out = A::Mat34{};
  int b = bone;
  for (int guard = 0; guard < 16; ++guard) {
    if (b == ancestor) return true;
    if (b < 0 || b >= s.count) return false;
    out = LoadMat34BE(BindAt(base, s, b)) * out;
    b = b == 0 ? -1 : ParentOf(base, s, b);
  }
  return false;
}

// Absolute bone indices of one arm (gta4_vr_player.h kIkIds order: clavicle, upper arm, forearm, hand, upper-arm roll,
// forearm roll; fingers thumb, index, middle, ring, little x 3). -1 = not found.
struct ArmIds {
  int clavicle = -1, arm = -1, elbow = -1, wrist = -1, roll = -1, upper_roll = -1;
  int finger[A::kFingers][A::kJoints];
  ArmIds() {
    for (auto& f : finger)
      for (int& j : f) j = -1;
  }
};

struct GtaArmRig {
  bool valid = false;
  const char* why = "NOT_RUN";
  A::ArmRig rig;
  int abs[A::kMaxArm]{};  // relative -> absolute bone index (abs[0] = clavicle)
  int clavicle_parent = -1;
  float upper_cm = 0, fore_cm = 0;
  int finger_chains = 0;
  // Log: clavicle, upper arm, upper-arm roll, forearm, forearm roll, hand -> id and parent (-1 root, -2 none / bad).
  int log_id[6] = {-1, -1, -1, -1, -1, -1}, log_parent[6] = {-2, -2, -2, -2, -2, -2};
  // Upper-arm roll (kIkIds b+4). "NONE" no such bone; "ARM" a descendant of the upper arm (not of the forearm):
  // re-propagated with its own local exactly as RDR1's armroll (RDR1 gives only the wrist roll a twist share);
  // "FOLLOW" a leaf in the clavicle subtree outside the upper arm: carried rigidly with the upper arm after PoseArm
  // (the classic path's rule); anything else refuses the rig (UPPER_ROLL).
  const char* upper_roll_mode = "NONE";
  int upper_roll_rel = -1;    // FOLLOW only
  int drift_finger_rel = -1;  // a distal finger joint for the drift check (middle, index, ring, little, thumb)
};

// The arm rig of one side from the parent table and the bind pose (RDR1 B:581-608 + A.h BuildArmRig, by id).
inline GtaArmRig BuildGtaArmRig(const uint8_t* base, const GuestSkel& s, const ArmIds& ids, bool right) {
  GtaArmRig g;
  const auto fail = [&g](const char* w) {
    g.valid = false;
    g.why = w;
    return g;
  };
  const int n = s.count;
  const auto in = [n](int i) { return i >= 0 && i < n; };
  const auto parentAt = [&](int i) { return ParentOf(base, s, i); };
  {
    const int log_ids[6] = {ids.clavicle, ids.arm, ids.upper_roll, ids.elbow, ids.roll, ids.wrist};
    for (int k = 0; k < 6; ++k) {
      g.log_id[k] = log_ids[k];
      g.log_parent[k] = in(log_ids[k]) ? parentAt(log_ids[k]) : -2;
    }
  }
  if (!in(ids.clavicle) || !in(ids.arm) || !in(ids.elbow) || !in(ids.wrist)) return fail("NO_BONE");
  if (!A::IsAncestor(ids.clavicle, ids.arm, parentAt) || !A::IsAncestor(ids.arm, ids.elbow, parentAt) ||
      !A::IsAncestor(ids.elbow, ids.wrist, parentAt) || ids.clavicle == ids.arm || ids.arm == ids.elbow ||
      ids.elbow == ids.wrist)
    return fail("CHAIN");
  g.clavicle_parent = parentAt(ids.clavicle);
  if (g.clavicle_parent < 0) return fail("NO_CLAVICLE_PARENT");
  if (A::IsAncestor(ids.clavicle, g.clavicle_parent, parentAt)) return fail("CYCLE");
  // The clavicle subtree as a list, parents before children (ordered by depth below the clavicle, then index).
  int depth[kMaxBones];
  int order[kMaxBones];
  int m = 0;
  for (int j = 0; j < n; ++j) {
    int d = 0, p = j;
    for (; p >= 0 && p != ids.clavicle && d < 64; ++d) p = parentAt(p);
    if (p != ids.clavicle) continue;
    depth[j] = d;
    order[m++] = j;
  }
  if (m > A::kMaxArm) return fail("SUBTREE_TOO_BIG");
  if (m < 4) return fail("SUBTREE_SMALL");
  std::stable_sort(order, order + m, [&depth](int x, int y) { return depth[x] < depth[y]; });
  A::ArmRig& rig = g.rig;
  rig = A::ArmRig{};
  rig.count = m;
  const auto relOf = [&](int b) {
    for (int k = 0; k < m; ++k)
      if (g.abs[k] == b) return k;
    return -1;
  };
  for (int k = 0; k < m; ++k) g.abs[k] = order[k];
  for (int k = 0; k < m; ++k) {
    const int p = k ? relOf(parentAt(g.abs[k])) : -1;
    if (k && (p < 0 || p >= k)) return fail("ORDER");
    rig.parentRel[k] = int16_t(p);
  }
  rig.armRel = relOf(ids.arm);
  rig.elbowRel = relOf(ids.elbow);
  rig.wristRel = relOf(ids.wrist);
  if (rig.armRel <= 0 || rig.elbowRel <= rig.armRel || rig.wristRel <= rig.elbowRel) return fail("ORDER");
  rig.pinned[rig.armRel] = rig.pinned[rig.elbowRel] = rig.pinned[rig.wristRel] = 1;
  rig.clavicleIsParent = rig.parentRel[rig.armRel] == 0;
  if (in(ids.roll) && parentAt(ids.roll) == ids.elbow) rig.rollRel = relOf(ids.roll);  // A.h :630 rule
  if (ids.upper_roll >= 0) {
    const int ur = ids.upper_roll;
    if (!in(ur) || ur == ids.clavicle || ur == ids.arm || A::IsAncestor(ids.elbow, ur, parentAt)) return fail("UPPER_ROLL");
    if (A::IsAncestor(ids.arm, ur, parentAt)) {
      g.upper_roll_mode = "ARM";
    } else {
      const int rel = relOf(ur);
      bool leaf = rel > 0;
      for (int k = 1; k < m && leaf; ++k) leaf = rig.parentRel[k] != rel;
      if (!leaf) return fail("UPPER_ROLL");
      g.upper_roll_mode = "FOLLOW";
      g.upper_roll_rel = rel;
    }
  }
  // Fingers: a broken chain (parent(j+1) != j, outside the wrist) leaves that finger to the animation.
  for (int f = 0; f < A::kFingers; ++f) {
    bool ok = in(ids.finger[f][0]) && A::IsAncestor(ids.wrist, ids.finger[f][0], parentAt) && ids.finger[f][0] != ids.wrist;
    for (int j = 1; j < A::kJoints && ok; ++j) ok = in(ids.finger[f][j]) && parentAt(ids.finger[f][j]) == ids.finger[f][j - 1];
    for (int j = 0; j < A::kJoints; ++j) rig.fingerRel[f][j] = ok ? relOf(ids.finger[f][j]) : -1;
  }
  for (int f : {A::kMiddle, A::kIndexFinger, A::kRing, A::kPinky, A::kThumb})
    if (g.drift_finger_rel < 0 && rig.fingerRel[f][A::kJoints - 1] > 0) g.drift_finger_rel = rig.fingerRel[f][A::kJoints - 1];
  // Lengths (B:605) and the roll axis from the bind pose.
  A::Mat34 e{}, w{};
  if (!ComposeTo(base, s, ids.elbow, ids.arm, e) || !ComposeTo(base, s, ids.wrist, ids.elbow, w)) return fail("BIND");
  g.upper_cm = A::Length(e.d) * 100.0f;
  g.fore_cm = A::Length(w.d) * 100.0f;
  rig.rollAxis = A::Normalize(w.d, {1, 0, 0});
  if (!(g.upper_cm >= 15.0f && g.upper_cm <= 45.0f && g.fore_cm >= 15.0f && g.fore_cm <= 45.0f)) return fail("LENGTH");
  // Hand frame from the finger base bind positions in the wrist frame (B:588-594).
  const auto rel = [&](int f, A::Mat34& out) {
    return rig.fingerRel[f][0] > 0 && ComposeTo(base, s, ids.finger[f][0], ids.wrist, out);
  };
  A::Mat34 th{}, ix{}, mi{}, pk{};
  const bool thumb = rel(A::kThumb, th), middle = rel(A::kMiddle, mi);
  const bool ip = rel(A::kIndexFinger, ix) && rel(A::kPinky, pk);
  if (!thumb || !middle) return fail("HAND_BONES");
  rig.hand = A::MeasureHandFrame(th.d, ip, ix.d, mi.d, pk.d, right);
  if (!rig.hand.valid) return fail("HAND_FRAME");
  if (!(rig.hand.thumbSide > 0.0f)) return fail("THUMB_SIDE");  // ours: the thumb must sit on the index side
  {  // ours: a mirrored (det < 0) bind wrist frame (root .. wrist) would flip every cross product of the hand frame
    float sign = 1.0f;
    int b = ids.wrist;
    for (int guard = 0; b >= 0 && guard < kMaxBones; ++guard) {
      const A::Mat34 l = LoadMat34BE(BindAt(base, s, b));
      const float det = A::Dot(l.a, A::Cross(l.b, l.c));
      if (!std::isfinite(det) || std::fabs(det) < 1e-6f) return fail("BIND");
      if (det < 0.0f) sign = -sign;
      b = b == 0 ? -1 : parentAt(b);
    }
    if (b != -1 || !(sign > 0.0f)) return fail("MIRRORED");
  }
  // Finger curl from the bind locals (B:596-603).
  A::FingerJointBind fb[A::kFingers][A::kJoints]{};
  for (int f = 0; f < A::kFingers; ++f) {
    bool ok = rig.fingerRel[f][0] > 0;
    for (int j = 0; j < A::kJoints && ok; ++j) {
      const int bone = ids.finger[f][j];
      A::Mat34 pos{}, par{};
      if (!ComposeTo(base, s, bone, ids.wrist, pos) || !ComposeTo(base, s, parentAt(bone), ids.wrist, par)) {
        ok = false;
        continue;
      }
      auto& jb = fb[f][j];
      jb.valid = true;
      jb.bindLocal = A::ToQuat(A::Orthonormalize(LoadMat34BE(BindAt(base, s, bone)).Rot()));
      jb.parentInHand = A::Orthonormalize(par.Rot());
      jb.posInHand = pos.d;
    }
    g.finger_chains += ok ? 1 : 0;
  }
  rig.curl = A::BuildFingerCurl(fb, rig.hand.palmOut);
  rig.fingersValid = g.finger_chains > 0;
  g.valid = true;
  g.why = "OK";
  return g;
}

// ---- per-frame state (RDR1 ArmMemory, B:407) ----
struct ArmMemory {
  float weight = 0;
  A::Vec3 lastPerp{}, hingeLocal{};
  A::Mat34 lastTarget{};
  A::FingerMode lastFingers = A::FingerMode::Native;
  float lastGrip = 0, lastTrigger = 0;
  bool haveLast = false;
  bool savedValid = false;  // drift: the wrist global written last update
  A::Mat34 savedWrist{};
  bool savedFingerValid = false;  // drift: a distal finger joint written last update (GtaArmRig::drift_finger_rel)
  A::Mat34 savedFinger{};
  // Finger mode blend (finger_blend_s): share of fingerMode (Free) against the animation's fingers (Native).
  float fingerShare = 0;
  A::FingerMode fingerMode = A::FingerMode::Native;
  // The last target in the body frame (BodyFrame): a fade-out after tracking loss rides along with the body.
  A::Mat34 lastRel{};
  bool haveRel = false;
};

// One VR hand: the controller grip in game world space (gta4_vr_player.h VrHands: position and the grip's +X, +Y, +Z).
struct HandInput {
  bool valid = false;
  A::Vec3 pos{}, x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
  float grip = 0, trigger = 0;
};

// RDR1 freeHandTarget (B:779-784): the wrist world target of a free hand, upm 1, no aim pose -> DefaultAimInGrip
// (A.h HandInGrip's own fallback: the aim forward expressed in the grip frame).
inline A::Mat34 FreeHandTarget(const HandInput& h, const A::HandFrame& hf, bool right) {
  const A::Mat34 local = A::HandInGrip(hf, A::DefaultAimInGrip(), right);
  const A::Mat34 grip = A::MakeMat34(A::Mat33{h.x, h.y, h.z}, h.pos);
  return grip * local;
}
// RDR1 stepWeight (B:883).
inline float StepWeight(float w, bool wanted, float dt, float seconds) {
  const float step = seconds > 0.f ? std::max(dt, 0.f) / seconds : 1.f;
  return A::Clamp01(wanted ? w + step : w - step);
}
// RDR1 blendTarget (B:897-904).
inline A::Mat34 BlendTarget(const A::Mat34& a, const A::Mat34& b, float t) {
  const auto det = [](const A::Mat34& m) { return A::Dot(m.a, A::Cross(m.b, m.c)); };
  if (!(det(a) > 1e-9f) || !(det(b) > 1e-9f)) return b;
  const A::Mat33 r = A::FromQuat(A::Slerp(A::ToQuat(A::Orthonormalize(a.Rot())), A::ToQuat(A::Orthonormalize(b.Rot())), t));
  const auto len = [t](A::Vec3 x, A::Vec3 y) { return A::Length(x) + (A::Length(y) - A::Length(x)) * t; };
  const A::Mat34 out = A::MakeMat34(A::Mat33{r.a * len(a.a, b.a), r.b * len(a.b, b.b), r.c * len(a.c, b.c)}, A::Lerp(a.d, b.d, t));
  return A::Finite(out) ? out : b;
}

// RDR1 bodyBasis (B:788-794) in the GTA IV world (Z up): right from the clavicles, forward = up x right.
struct Basis {
  A::Vec3 right{1, 0, 0}, forward{0, 1, 0}, up{0, 0, 1};
  bool valid = false;
};
inline Basis BodyBasis(A::Vec3 clav_r, A::Vec3 clav_l, A::Vec3 up) {
  Basis b{};
  b.up = A::Normalize(up, {0, 0, 1});
  A::Vec3 rt = clav_r - clav_l;
  rt = rt - b.up * A::Dot(rt, b.up);
  if (A::Length(rt) < 1e-3f) return b;
  b.right = A::Normalize(rt);
  b.forward = A::Normalize(A::Cross(b.up, b.right));
  b.valid = true;
  return b;
}

// The job of one arm this update (B:1618-1655 + :1798-1840, on foot).
struct ArmJob {
  bool solve = false;  // false: the arm is the animation's (weight 0 / no target)
  A::Mat34 target{};
  A::FingerMode fingers = A::FingerMode::Native;
  float grip = 0, trigger = 0, weight = 0;
  float finger_share = 1;  // < 1: `fingers` blended with the animation's fingers (finger mode switch)
  bool live = false;       // this update's controller (false = fading out from the last target)
};
// The body frame of the fade-out memory: the BodyBasis axes at `origin` (the clavicles' midpoint). False = no basis.
inline bool BodyFrame(const Basis& b, A::Vec3 origin, A::Mat34* out) {
  if (!b.valid || !A::Finite(origin)) return false;
  *out = A::MakeMat34(A::Mat33{b.right, b.forward, b.up}, origin);
  return A::Finite(*out);
}
// gate: VR hands drive this arm now (first person, VR HANDS, on foot); holding: an item is in this hand (HandHolds)
// -> the animation's fingers (RDR1 FingerMode::Native), switched over c.finger_blend_s. body: the body frame of this
// update (BodyFrame) or nullptr: a fade-out after tracking loss / gate close follows the body, else stays in the world.
// override_target: this update's wrist target in place of FreeHandTarget, valid even without a tracked controller (the
// support hand holds 400 ms, the F1 pattern needs none); nullptr = the free target (as before).
inline ArmJob StepArm(ArmMemory& mem, const A::HandFrame& hf, bool right, bool gate, bool holding, const HandInput& h,
                      float dt, const ArmRdrConfig& c, const A::Mat34* body = nullptr,
                      const A::Mat34* override_target = nullptr) {
  ArmJob job;
  bool have = false;
  if (gate && (h.valid || override_target)) {
    job.target = override_target ? *override_target : FreeHandTarget(h, hf, right);
    job.fingers = holding ? A::FingerMode::Native : A::FingerMode::Free;
    job.grip = h.grip;
    job.trigger = h.trigger;
    have = A::Finite(job.target);
  }
  const bool fresh = mem.weight <= 0.f;  // the arm ramps in from the animation: no separate finger blend
  mem.weight = StepWeight(mem.weight, have, dt, c.ramp_s);
  if (have) {
    const bool free = job.fingers != A::FingerMode::Native;
    if (free) mem.fingerMode = job.fingers;
    mem.fingerShare = fresh ? (free ? 1.f : 0.f) : StepWeight(mem.fingerShare, free, dt, c.finger_blend_s);
    job.fingers = mem.fingerShare > 0.f ? mem.fingerMode : A::FingerMode::Native;
    job.finger_share = mem.fingerShare;
    mem.lastTarget = job.target;
    mem.haveRel = body != nullptr;
    if (body) mem.lastRel = A::InverseOrtho(*body) * job.target;
    mem.lastFingers = job.fingers;
    mem.lastGrip = job.grip;
    mem.lastTrigger = job.trigger;
    mem.haveLast = true;
    job.live = true;
  } else if (mem.weight > 0.f && mem.haveLast) {  // blend out from the last target with the last finger pose
    job.target = body && mem.haveRel ? *body * mem.lastRel : mem.lastTarget;
    job.fingers = mem.lastFingers;
    job.finger_share = mem.fingerShare;
    job.grip = mem.lastGrip;
    job.trigger = mem.lastTrigger;
    have = A::Finite(job.target);
  }
  if (mem.weight <= 0.f || !have) {
    if (mem.weight <= 0.f) mem.haveLast = mem.haveRel = false;
    job.solve = false;
    return job;
  }
  job.weight = mem.weight;
  job.solve = true;
  return job;
}

// ---- the car (gta4_vr_arm_rdr.inc ArmRdrCar) ---------------------------------------------------------------
// The wheel logic's hand (gta4_vr_body::GripHand of ApplyArmIk's car path: the wrist point, wrist -> knuckles, out of the
// palm; world) as PoseArm's wrist target: the rig's bind hand frame (knuckle, palmOut) turned onto those two axes, the
// same construction as A.h HandInGrip (316-321) with the hand's world axes in place of the grip's, the position = the
// wrist point. OURS (the bridge between the GripHand and RDR1's target; RDR1 has no car). For a controller hand
// (GripToHand grip 1) it equals FreeHandTarget (host test). False = degenerate input (nothing solved).
inline bool TargetFromGripHand(A::Vec3 wrist, A::Vec3 knuckle, A::Vec3 palm_out, const A::HandFrame& hf, A::Mat34* out) {
  if (!hf.valid || !A::Finite(wrist) || !A::Finite(knuckle) || !A::Finite(palm_out) || !(A::Length(knuckle) > 1e-3f))
    return false;
  const A::Vec3 k = A::Normalize(knuckle);
  const A::Vec3 pp = palm_out - k * A::Dot(palm_out, k);
  if (!(A::Length(pp) > 1e-3f)) return false;
  const A::Vec3 p = A::Normalize(pp);
  const A::Vec3 hk = hf.knuckle, hp = A::Normalize(hf.palmOut - hk * A::Dot(hf.palmOut, hk), {0, 0, -1});
  const A::Mat33 H{hk, hp, A::Cross(hk, hp)};
  const A::Mat33 W{k, p, A::Cross(k, p)};
  *out = A::MakeMat34(A::Orthonormalize(W * A::Transpose(H)), wrist);
  return A::Finite(*out);
}
// One driving arm's job: the weight is the wheel logic's w_arm (unchanged: its ramps, grace hold and clip gate); the
// fingers follow RDR1's rule for a hand that holds nothing (FingerMode::Free from the analog grip / trigger) and the
// clip's own fingers (FingerMode::Native) on the rim, switched by the existing rim blend w_rim: finger_share = 1 - w_rim
// (SolveArmGuest slerps the animation's joint locals to the Free curl by it); w_rim 1 = Native. No weapon rule in the car
// (the game draws no weapon in a driving hand). The share-by-w_rim switch is ours (RDR1 has no wheel).
inline ArmJob CarArmJob(const A::Mat34& target, float w_arm, float w_rim, float grip, float trigger) {
  ArmJob job;
  job.target = target;
  job.grip = grip;
  job.trigger = trigger;
  job.live = true;
  job.weight = A::Clamp01(w_arm);
  job.finger_share = 1.f - A::Clamp01(w_rim);
  job.fingers = job.finger_share > 0.f ? A::FingerMode::Free : A::FingerMode::Native;
  job.solve = job.weight > 0.f && A::Finite(target);
  return job;
}

struct SolveResult {
  bool ok = false;
  A::ArmPoseOutput out;
  float reach_cm = 0, len_cm = 0;  // wanted shoulder -> target distance, upper + fore (GTA4Body log)
};
// The pose math of one arm (SolveArmGuest without the guest reads / writes; IK4 hook B re-solves with it): obj / loc =
// the clavicle subtree's globals / locals in (rig.abs order), the posed globals out; clavicle_parent = the global of
// the clavicle's parent; mem is only read (lastPerp, hingeLocal). False = nothing usable (obj may be partly changed).
inline bool PoseChain(const GtaArmRig& g, bool right, const ArmJob& job, const ArmMemory& mem, const Basis& basis,
                      const ArmRdrConfig& c, const A::Mat34& clavicle_parent, A::Mat34* obj, A::Mat34* loc,
                      SolveResult& r) {
  const int n = g.rig.count;
  if (!g.valid || n < 4 || n > A::kMaxArm || g.clavicle_parent < 0) return false;
  uint8_t modified[A::kMaxArm];
  A::ArmPoseInput in{};
  in.clavicleParent = clavicle_parent;
  in.target = job.target;
  in.weight = job.weight;
  auto& p = in.params;
  p.side = right ? 1.f : -1.f;
  p.rollShare = c.roll;
  p.stretchMax = c.stretch_cm * .01f;
  p.right = basis.right;
  p.forward = basis.forward;
  p.up = basis.up;
  in.lastPerp = mem.lastPerp;
  in.hingeLocal = mem.hingeLocal;
  in.clavicleReach = c.clavicle;
  in.fingers = c.fingers ? job.fingers : A::FingerMode::Native;
  in.grip = job.grip;
  in.trigger = job.trigger;
  // Finger mode blend: the curl of `fingers` slerped from the animation's joint locals by finger_share, handed to
  // PoseArm as its fingerPose (which PoseArm then blends by the arm weight like any finger target).
  A::Quat pose[A::kFingers * A::kJoints];
  const float share = A::Clamp01(job.finger_share);
  if (in.fingers != A::FingerMode::Native && share < 1.f && g.rig.fingersValid) {
    std::uint16_t mask = 0;
    for (int f = 0; f < A::kFingers; ++f) {
      if (!g.rig.curl.valid[f]) continue;
      const float frac = A::FingerFraction(in.fingers, f, in.grip, in.trigger);
      for (int j = 0; j < A::kJoints; ++j) {
        const int k = g.rig.fingerRel[f][j];
        if (k <= 0 || k >= n) continue;
        const A::Quat curl = A::CurlJoint(g.rig.curl.bind[f][j], g.rig.curl.axis[f][j], frac * g.rig.curl.fist[f][j]);
        const A::Quat anim = A::ToQuat(A::Orthonormalize(loc[k].Rot()));
        pose[f * A::kJoints + j] = A::Slerp(anim, curl, share);
        mask = std::uint16_t(mask | (1u << unsigned(f * A::kJoints + j)));
      }
    }
    in.fingerPose = pose;
    in.fingerPoseMask = mask;
  }
  const bool follow = g.upper_roll_rel > 0 && g.upper_roll_rel < n;
  const A::Mat34 arm0 = obj[g.rig.armRel], roll0 = follow ? obj[g.upper_roll_rel] : A::Mat34{};
  r.reach_cm = A::Length(job.target.d - obj[g.rig.armRel].d) * 100.0f;
  r.len_cm = g.upper_cm + g.fore_cm;
  if (!A::PoseArm(g.rig, in, obj, loc, modified, r.out)) return false;
  if (follow) {  // FOLLOW upper-arm roll: the upper arm's change carried onto it (a leaf: no child to re-propagate)
    obj[g.upper_roll_rel] = obj[g.rig.armRel] * A::InverseAffine(arm0) * roll0;
    if (!A::Finite(obj[g.upper_roll_rel])) return false;
  }
  return true;
}

// The animated clavicle subtree rebuilt from its locals under the clavicle parent's CURRENT global (what sub_828D5060 /
// the partial update sub_828D5D90 compute: G[i] = Gparent * L[i] in the gta4_vr_armik column form). out[0] = parent *
// loc[0], out[k] = out[parentRel[k]] * loc[k] (parents before children). False = malformed parent table.
inline bool ChainFromLocals(const A::Mat34& clavicle_parent, const A::Mat34* loc, const int16_t* parent_rel, int n,
                            A::Mat34* out) {
  if (n < 1 || n > A::kMaxArm) return false;
  out[0] = clavicle_parent * loc[0];
  for (int k = 1; k < n; ++k) {
    const int p = parent_rel[k];
    if (p < 0 || p >= k) return false;
    out[k] = out[p] * loc[k];
  }
  return true;
}

// RDR1 solveArm (B:821-846): read the subtree, PoseArm, write the subtree's globals (never the locals). side_right:
// RDR1 params.side (+1 right arm). False = nothing written.
inline SolveResult SolveArmGuest(uint8_t* base, const GuestSkel& s, const GtaArmRig& g, bool right, const ArmJob& job,
                                 ArmMemory& mem, const Basis& basis, const ArmRdrConfig& c) {
  SolveResult r;
  const int n = g.rig.count;
  if (!g.valid || n < 4 || n > A::kMaxArm || g.clavicle_parent < 0) return r;
  A::Mat34 obj[A::kMaxArm], loc[A::kMaxArm];
  for (int k = 0; k < n; ++k) {
    obj[k] = LoadMat34BE(GlobalAt(base, s, g.abs[k]));
    loc[k] = LoadMat34BE(LocalAt(base, s, g.abs[k]));
  }
  if (!PoseChain(g, right, job, mem, basis, c, LoadMat34BE(GlobalAt(base, s, g.clavicle_parent)), obj, loc, r)) return r;
  mem.lastPerp = r.out.ik.perp;
  mem.hingeLocal = r.out.ik.hingeLocal;
  if (!c.dry) {
    for (int k = 0; k < n; ++k) StoreMat34BE(GlobalAt(base, s, g.abs[k]), obj[k]);
    mem.savedValid = true;
    mem.savedWrist = obj[g.rig.wristRel];
    mem.savedFingerValid = g.drift_finger_rel > 0 && g.drift_finger_rel < n;
    if (mem.savedFingerValid) mem.savedFinger = obj[g.drift_finger_rel];
  } else {
    mem.savedValid = mem.savedFingerValid = false;
  }
  r.ok = true;
  return r;
}

// RDR1 hook B drift measure (B:1873-1878): the wrist global now vs the one written; > 0.05 cm or 0.2 deg = someone
// re-posed the arm after our write (counted only; no re-assert here).
struct Drift {
  bool moved = false;
  float cm = 0, deg = 0;
};
inline Drift WristDrift(const A::Mat34& now, const A::Mat34& want) {
  Drift d;
  d.cm = A::Length(now.d - want.d) * 100.f;
  const A::Mat33 m = A::Orthonormalize(now.Rot()) * A::Transpose(A::Orthonormalize(want.Rot()));
  d.deg = std::acos(std::clamp((m.a.x + m.b.y + m.c.z - 1.f) * .5f, -1.f, 1.f)) / A::kDegToRad;
  d.moved = d.cm > .05f || d.deg > .2f;
  return d;
}

}  // namespace gta4_vr_armrdr
