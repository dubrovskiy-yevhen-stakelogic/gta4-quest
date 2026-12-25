#pragma once
// Step 8 / 8G: the support (left) hand on a two-handed weapon. Pure (no Android headers), host-tested
// (quest/vr/tests/vr_arm_ik_tests.cpp TestSupport*).
//
// RDR1 (native\src\vr\VrHolsters.h = H):
//  - SupportGate = the InputBrain's foregrip capture: the zone = a capsule 0.25..0.60 m ahead of the holding grip along
//    the barrel axis, radius supportRadius 0.18 (H:1727-1729, H:158); a FRESH press (latched_ off, grip >= gripClose
//    0.65: H:1794-1795, H:159) inside it while no support is set captures (H:1856-1857); a hand already squeezed when it
//    enters does not. Release: grip <= gripOpen 0.30 for 150 ms (H:1760, H:800), the axis invalid / the weapon not
//    two-handed (H:1593-1599), tracking lost >= 400 ms (H:1593-1599). No release by distance. latched_ starts true (H:575).
//  - BendStep = weaponInput's two-hand aim (H:1964-1975): the support - holding grip, low-passed tau 40 ms, > 5 cm,
//    held 400 ms on a lost support sample; the arc (gta4_vr_arm_aim.h LimitedArc, 90 deg) turns the aim and the grip.
// OURS: the zone axis = the RIGHT controller's aim forward (DefaultAimInGrip, no OpenXR aim pose before step 6a) from its
// grip; `follow` (the weapon rides the IK wrist: gta4_vr_arm_aim.h RelTracker latched) is part of the axis validity;
// the target 8B = the animated left wrist carried with the right wrist (RDR1's supportTarget 8A needs a muzzle / bore
// line GTA IV does not have): left = right_final * inverse(anim_right) * anim_left, |T| within 0.15..0.65 m.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "gta4_vr_arm_aim.h"  // RunArms: the right arm's source (step 6 / F1) and the crossfades
#include "gta4_vr_arm_body.h"

namespace gta4_vr_armsupport {
namespace A = gta4_vr_armik;
namespace R = gta4_vr_armrdr;
namespace M = gta4_vr_armaim;

constexpr float kSupportRadius = 0.18f;                // RDR1 H:158 supportRadius=.18f
constexpr float kTMin = 0.25f, kTMax = 0.60f;          // RDR1 H:1728 clamp(.., .25f), .60f)
constexpr float kGripClose = 0.65f, kGripOpen = 0.30f; // RDR1 H:159 gripClose=.65f,gripOpen=.30f
constexpr int64_t kOpenNs = 150'000'000;               // RDR1 H:800 150'000'000ull
constexpr int64_t kLostNs = 400'000'000;               // RDR1 H:1596 400'000'000ull
constexpr float kBendTau = 0.040f, kBendMinM = 0.05f;  // RDR1 H:1970-1972 (-dt/.040f, > .05f)
constexpr int64_t kBendHoldNs = 400'000'000;           // RDR1 H:1974
constexpr float kTMinM = 0.15f, kTMaxM = 0.65f;        // ours: the 8B left-in-right relation range (F3: 362..409 mm)
// GripOwner flags (= quest_drive_grip.h kGrabL / kBandL; checked by the host test).
constexpr uint32_t kFlagGrabL = 1u, kFlagBandL = 4u;

// Why the support is refused / released this update (counters `2refuse`).
enum SupportWhy : uint32_t {
  kWhyType = 1u,     // not a two-handed weapon (10, 11, 13..18)
  kWhyLine = 2u,     // no axis (right controller not tracked / not finite)
  kWhyFollow = 4u,   // the weapon does not ride the IK wrist (RelTracker not latched)
  kWhyRel = 8u,      // 8B relation T out of 0.15..0.65 m / not finite (this update the free target, capture kept)
  kWhyZone = 16u,    // a fresh press outside the zone (a plain LB)
  kWhyEdge = 32u,    // the grip was already squeezed in the zone (no capture without a fresh press)
  kWhyTrack = 64u,   // left tracking lost >= 400 ms
  kWhyOpen = 128u,   // grip <= 0.30 for 150 ms
  kWhySwap = 256u,   // the weapon type changed
  kWhyGate = 512u,   // an arm gate (step 4) is closed
  kWhyPose = 1024u,  // the right arm was not posed live this update (this update the free target, capture kept)
};
constexpr int kWhyBits = 11;

struct SupportIn {
  bool on = false;          // debug.gta4.vr_arm_2h
  int type = -1;            // weapon type this update
  bool gate = false;        // the arm gate (VR hands + step 4) is open
  bool follow = false;      // RelTracker latched for this weapon
  A::Vec3 origin{}, dir{};  // the right grip and its aim forward (unit)
  bool axis_valid = false;
  A::Vec3 hand{};           // the left grip
  bool hand_valid = false;
  float grip = 0.f;         // the left analog grip
  int64_t now_ns = 0;
};
struct SupportState {
  bool latched = true;  // RDR1 latched_ starts true (H:575): a grip held at the start never captures
  bool engaged = false;
  bool open_run = false, lost_run = false;
  int64_t open_ns = 0, lost_ns = 0, engaged_ns = 0;
  int type = -1;
};
struct SupportOut {
  bool engaged = false;  // GRAB: the left hand is the support
  bool band = false;     // BAND: in the zone and a press starting now would capture
  bool captured = false, released = false;
  float t = 0.f;         // the zone's along-axis parameter (m), 0 when no axis
  uint32_t why = 0;      // SupportWhy bits of this update
};

// One update of the support hand (the RDR1 InputBrain order: the release block H:1593-1599, then the hand H:1758-1857).
inline SupportOut SupportStep(SupportState& s, const SupportIn& in) {
  SupportOut o;
  if (!in.on) {
    s = SupportState{};
    return o;
  }
  const auto release = [&](uint32_t why) {
    s.engaged = s.open_run = s.lost_run = false;
    o.released = true;
    o.why |= why;
  };
  const float grip = std::isfinite(in.grip) ? in.grip : 0.f;
  uint32_t line = 0;
  if (!R::TwoHandedWeapon(in.type)) line = kWhyType;
  else if (!in.gate) line = kWhyGate;
  else if (!in.axis_valid || !A::Finite(in.origin) || !A::Finite(in.dir) || !(A::Length(in.dir) > .5f)) line = kWhyLine;
  else if (!in.follow) line = kWhyFollow;
  const bool axis = line == 0;
  const bool swapped = s.type != in.type;
  s.type = in.type;
  if (s.engaged) {
    if (swapped) release(kWhySwap);
    else if (!axis) release(line);
    else if (!in.hand_valid) {
      if (!s.lost_run) {
        s.lost_run = true;
        s.lost_ns = in.now_ns;
      }
      if (in.now_ns - s.lost_ns >= kLostNs) release(kWhyTrack);
    }
  }
  if (in.hand_valid) s.lost_run = false;
  bool near = false;
  if (axis && in.hand_valid && A::Finite(in.hand)) {
    const float t = std::fmin(std::fmax(A::Dot(in.hand - in.origin, in.dir), kTMin), kTMax);
    o.t = t;
    near = A::Length(in.hand - (in.origin + in.dir * t)) <= kSupportRadius;
  }
  const auto done = [&]() {
    o.engaged = s.engaged;
    return o;
  };
  if (!in.hand_valid) {  // H:1758: an untracked hand needs a new squeeze
    s.latched = true;
    return done();
  }
  if (grip <= kGripOpen) {  // H:1760 release(): the latch opens; the support lets go after 150 ms open (H:800)
    s.latched = false;
    // Ours: BAND already while open (RDR1's preMasked_ is set from 0.30 up on the same thread as the pad; here the pad's
    // LB edge (> 0.6, XR thread) can come before the next skeleton update sees the grip above 0.30).
    o.band = near && !s.engaged;
    if (s.engaged) {
      if (!s.open_run) {
        s.open_run = true;
        s.open_ns = in.now_ns;
      }
      if (in.now_ns - s.open_ns >= kOpenNs) release(kWhyOpen);
    }
    return done();
  }
  s.open_run = false;  // H:654 gripClosed
  o.band = !s.latched && near && !s.engaged;  // H:1777 preMasked_ (the foregrip part)
  if (s.latched || grip < kGripClose) {
    if (s.latched && near && !s.engaged && grip >= kGripClose) o.why |= kWhyEdge;
    return done();
  }
  s.latched = true;  // a fresh press (H:1795)
  if (near && !s.engaged) {
    s.engaged = true;
    s.engaged_ns = in.now_ns;
    o.captured = true;
    o.band = false;  // GRAB from now on
  } else if (axis && !s.engaged) {
    o.why |= kWhyZone;
  }
  return done();
}
// The GripOwner flags of the left hand (quest_xr SetSupportGrip): GRAB while engaged, BAND while a press would capture.
inline uint32_t SupportFlags(const SupportOut& o) { return (o.engaged ? kFlagGrabL : 0u) | (o.band ? kFlagBandL : 0u); }

// RDR1 H:1964-1975: the two-hand bend direction (support grip - holding grip, low-passed). False = no bend this update.
struct BendState {
  A::Vec3 smooth{};
  bool have = false, last_engaged = false;
  int64_t last_ns = 0;
};
inline bool BendStep(BendState& b, bool engaged, A::Vec3 hold_pos, bool support_valid, A::Vec3 support_pos, int64_t now,
                     A::Vec3* to) {
  if (engaged != b.last_engaged) {  // H:1963 s != lastS
    b.have = false;
    b.last_engaged = engaged;
  }
  if (!engaged) return false;
  bool ok = false;
  A::Vec3 dir{};
  if (support_valid && A::Finite(support_pos) && A::Finite(hold_pos)) {
    const A::Vec3 raw = support_pos - hold_pos;
    if (A::Length(raw) > kBendMinM) {
      const float dt = b.have && now > b.last_ns ? std::fmin(float(double(now - b.last_ns) * 1e-9), .1f) : 0.f;
      const float k = b.have ? 1.f - std::exp(-dt / kBendTau) : 1.f;
      b.smooth = b.have ? b.smooth + (raw - b.smooth) * k : raw;
      b.have = true;
      b.last_ns = now;
      ok = true;
      dir = b.smooth;
    }
  } else if (b.have && now >= b.last_ns && now - b.last_ns < kBendHoldNs) {
    ok = true;
    dir = b.smooth;
  }
  if (!ok || !(A::Length(dir) > kBendMinM)) return false;
  *to = dir;
  return true;
}

// 8B: the left wrist target = the right wrist's final global (after its solve) * the animated left wrist in the animated
// right wrist's frame (this update, before any write). False = T out of range / not finite (counter `rel`).
inline bool SupportTarget(const A::Mat34& right_final, const A::Mat34& anim_right, const A::Mat34& anim_left,
                          A::Mat34* out) {
  if (!A::Finite(right_final) || !A::Finite(anim_right) || !A::Finite(anim_left)) return false;
  const A::Mat34 t = A::InverseAffine(anim_right) * anim_left;
  const float l = A::Length(t.d);
  if (!std::isfinite(l) || l < kTMinM || l > kTMaxM) return false;
  *out = right_final * t;
  return A::Finite(*out);
}

// Two-hand grip while walking back and forth (the second hand's grip must not move into the rifle): 8B carries the
// ANIMATED left-in-right relation, and GTA IV's walk / stop / back-step clips move the animated left hand along /
// across the gun. RDR1 anchors the support on the GUN (VrBody.h supportTarget, read-only
// native/src/vr/VrBody.h:853-882): slide along the BORE (muzzle + barrel axis), the place along it latched as a
// fraction of grip -> muzzle while the grip holds (a new grip / another gun / a gap > 250 ms latches again), kept
// within supportMin .2 .. supportMax .6, the palm under the bore facing WORLD up (supportWorldUp), dropped supportDropM
// .025, VrArmIk SupportWrist (tilt 35 deg, yaw 40 deg, wristBack .07, wristDepth .03).
// GTA IV: the gun's pose = the right wrist's final global * the latched wrist -> weapon relation (gta4_vr_arm_aim.h
// RelTracker: the weapon rides our wrist), the muzzle from the weapon's muzzle locator (gta4_vr_weapon.cpp MeasureBore,
// weapon-local, per type) and its barrel axis code; no muzzle yet = the barrel axis through the gun's origin with
// kGunDefaultLen. GTA IV world: Z up.
struct GunGeom {
  int axis = 0;             // the barrel axis code of the weapon frame (+-1 x, +-2 y, +-3 z; 0 = from the muzzle)
  bool muzzle_ok = false;   // muzzle_local measured
  A::Vec3 muzzle_local{};   // the muzzle in the weapon frame (m)
  // The second hand's grip lies on the weapon, not in the air beside it: RDR1's "holding grip" (VrBody.h:862-863
  // f.attachment.d = the gun's attachment AT the holding palm) - the holding controller's grip (world). Without it
  // (0): the weapon ORIGIN, which in GTA IV is not at the hand: the AK's origin is 25-31 cm ahead of the right
  // controller / wrist , its muzzle 0.40 m ahead of the origin: the support window .2-.6 of "grip -> muzzle" became
  // origin + 8..24 cm = 33-49 cm ahead of the right hand (RDR1: 13-39 cm), so the clamp latched and the drawn left
  // hand sat away from the real one.
  bool hold_ok = false;
  A::Vec3 hold_grip{};
};
struct GunLatch {  // VrBody.h:869-872 Lock
  uint32_t obj = 0;
  int64_t ns = 0;
  float frac = 0.f;
};
struct GunSupportCfg {  // VrBody.h:150-151 defaults
  float tilt_deg = 35.f, yaw_deg = 40.f, drop_m = .025f, min = .2f, max = .6f, wrist_back = .07f, wrist_depth = .03f;
  bool lock = true;
};
constexpr float kGunDefaultLen = 0.55f;  // ours: grip -> muzzle of a long gun without a measured muzzle (AK ~0.5-0.6 m)
constexpr int64_t kGunRelatchNs = 250'000'000;
inline A::Vec3 GunAxis(const A::Mat34& g, int axis) {
  const int a = axis < 0 ? -axis : axis;
  const A::Vec3 v = a == 1 ? g.a : a == 2 ? g.b : a == 3 ? g.c : A::Vec3{};
  return v * (axis < 0 ? -1.f : 1.f);
}
// out: the support wrist target; frac_out (optional): the latched fraction. False = no bore line (the caller keeps 8B).
inline bool GunSupportTarget(const A::Mat34& gun, const GunGeom& geom, A::Vec3 support_grip, const A::HandFrame& hf_left,
                             uint32_t obj, int64_t now_ns, GunLatch* latch, A::Mat34* out, float* frac_out = nullptr,
                             const GunSupportCfg& c = GunSupportCfg{}) {
  if (!A::Finite(gun) || !A::Finite(support_grip)) return false;
  A::Vec3 dir = A::Normalize(GunAxis(gun, geom.axis), {0, 0, 0});
  A::Vec3 grip{};
  float len = 0.f;
  // vr-fixw item 1: RDR1's attachment = the holding grip (the controller), not the GTA IV weapon origin
  const A::Vec3 hold = geom.hold_ok && A::Finite(geom.hold_grip) ? geom.hold_grip : gun.d;
  if (geom.muzzle_ok && A::Finite(geom.muzzle_local)) {
    const A::Vec3 muzzle = A::TransformPoint(gun, geom.muzzle_local);
    if (!(A::Length(dir) > .5f)) dir = A::Normalize(muzzle - gun.d, {0, 0, 0});
    if (!(A::Length(dir) > .5f)) return false;
    len = std::max(A::Dot(muzzle - hold, dir), 0.f);  // holding grip -> muzzle along the bore (RDR1 VrBody.h:862)
    grip = muzzle - dir * len;                          // the bore point level with the holding grip
  } else {
    if (!(A::Length(dir) > .5f)) return false;
    len = kGunDefaultLen;
    grip = gun.d;
  }
  if (!(len > .05f)) return false;
  float along = std::clamp(A::Dot(support_grip - grip, dir), len * c.min, len * c.max);
  if (c.lock && latch) {
    if (latch->obj != obj || !latch->ns || now_ns < latch->ns || now_ns - latch->ns > kGunRelatchNs) latch->frac = along / len;
    along = latch->frac * len;
    latch->obj = obj;
    latch->ns = now_ns;
  }
  if (frac_out) *frac_out = along / len;
  const A::Vec3 world_up{0.f, 0.f, 1.f};
  A::Vec3 up = world_up;
  if (std::fabs(A::Dot(up, dir)) > .95f) up = A::Normalize(gun.c - dir * A::Dot(gun.c, dir), A::Vec3{1, 0, 0});
  up = A::Normalize(up - dir * A::Dot(up, dir), world_up);
  const A::Vec3 fore = grip + dir * along - up * c.drop_m;
  *out = A::SupportWrist(hf_left, dir, up, fore, false, c.tilt_deg * A::kDegToRad, c.yaw_deg * A::kDegToRad, c.wrist_back,
                         c.wrist_depth);
  return A::Finite(*out);
}

// RDR1 InputBrain::suspend() (H:687-688: latched_ = {true, true}, setSupport(-1); called on a gated / menu / unusable
// frame, H:1521 / H:1530, and the re-latch on a recenter, H:1545-1547) for a pause of OUR arm path: a gap longer than
// pause_s and each refusal of ArmRdrFoot (vehicle, rig, ptr). The support lets go and the latch closes: a grip still
// squeezed on return (or squeezed during the pause) needs a fresh press in the zone. The bend memory goes with it.
inline void SupportSuspend(SupportState& s, BendState& b) {
  s = SupportState{};
  b = BendState{};
}

// The counters of the GTA4Arm "2h" group (5 s, FormatSupport).
struct SupportLog {
  uint32_t eng = 0, cap = 0, sup = 0, free = 0, bend = 0;
  uint32_t why[kWhyBits] = {};
  float t = 0.f;
  uint32_t gun = 0;   // Support updates on the gun-anchored target (the rest of `sup`: the 8B relation)
  float frac = 0.f;   // The last latched fraction grip -> muzzle
  void Count(uint32_t bits) {
    for (int i = 0; i < kWhyBits; ++i)
      if (bits & (1u << i)) ++why[i];
  }
};

// ---- the per-update source choice of both arms (ArmRdrFoot's loop, pure so that the host suite runs it) ----
// Order: the right arm first while vr_arm_2h is on (8B needs the right wrist's final global; the arms' subtrees are
// disjoint, so the order changes nothing else); off: left, right (as before IK3). Per arm: the right arm takes the F1
// pattern (vr_arm_fake, no controller needed) or the step 6 source (vr_arm_aim: Derived / free, crossfaded), the left arm
// with vr_arm_2h the 8B support target (only when the right arm was posed live this update, else `pose`; a relation out
// of range = `rel`) or its controller (crossfaded); everything else = StepArm's free target, exactly as before.
struct ArmsIn {
  const R::ArmRdrConfig* cfg = nullptr;
  const A::HandFrame* hf[2] = {nullptr, nullptr};  // the rig's hand frames (0 left, 1 right)
  R::HandInput hand[2];
  bool gate = false;                // the arm gate (VR hands + step 4)
  int weapon = -1;                  // the native weapon (HandHolds)
  float dt = 0.f;
  const A::Mat34* body = nullptr;   // BodyFrame or nullptr
  // steps 6 / 8 / F1 (read only while their switch is on)
  A::Mat34 anim_wrist[2]{};         // the animated wrists before any write
  R::Basis basis;
  float fake_t = 0.f;               // seconds since the F1 pattern started
  int wtype = -1;                   // the weapon type from memory
  uint32_t wobj = 0;
  bool wmtx = false;
  int task6 = -1;
  const M::RelTracker* rel = nullptr;
  SupportOut so;
  const A::Vec3* bend_to = nullptr; // step 8 two-hand aim direction or nullptr
  const A::Vec3 *bend_from = nullptr, *bend_pivot = nullptr;  // WEAPON CALIBRATION (gta4_vr_arm_aim.h AimIn)
  // The holsters hold the weapon in the LEFT hand (gta4_vr_wfollow g_left_hold): steps 6 / 8 are right-hand
  // mechanisms (off, as ArmRdrFoot's outer gates already say) and the empty right hand is not "holding" (its fingers
  // follow its controller instead of the animation's gun grip - the gun was seen "in the right hand").
  bool left_hold = false;
  // The gun-anchored support (cfg->sup_anchor): the bore geometry of wtype, the clock
  GunGeom gun;
  int64_t now_ns = 0;
};
struct ArmsMem {  // the caller's state, updated in place
  R::ArmMemory* mem = nullptr;      // [2]
  M::TargetFade* aim_fade = nullptr;
  M::TargetFade* sup_fade = nullptr;
  M::AimLog* aim_log = nullptr;
  SupportLog* sup_log = nullptr;
  uint32_t* fake_n = nullptr;
  GunLatch* gun_latch = nullptr;    // (nullptr = no latch: the fraction follows the controller)
};
struct ArmsOut {
  int order[2] = {0, 1};
  R::ArmJob job[2];
  float w[2] = {0.f, 0.f};          // the arm weight after StepArm
  bool notarget[2] = {false, false};// gate open, no target at all (no controller and no override)
  bool overridden[2] = {false, false};
  bool solved[2] = {false, false};  // solve() returned true
  int jobs = 0, applied = 0;
  bool right_live = false;          // the right arm was posed to this update's target
};
// vr-fixw item 1: the bore geometry with RDR1's holding grip = the right (holding) controller's grip (cfg.sup_grip)
inline GunGeom HoldGeom(const ArmsIn& in, const R::ArmRdrConfig& cfg) {
  GunGeom g = in.gun;
  g.hold_ok = cfg.sup_grip && in.hand[1].valid && A::Finite(in.hand[1].pos);
  g.hold_grip = in.hand[1].pos;
  return g;
}
// solve(arm, job) -> bool: called for every job with job.solve (true = written); right_final(A::Mat34*) -> bool: the
// right wrist's final global after its solve (read only for the 8B target).
template <class Solve, class RightFinal>
inline ArmsOut RunArms(const ArmsIn& in, const ArmsMem& m, Solve&& solve, RightFinal&& right_final) {
  ArmsOut o;
  const R::ArmRdrConfig& cfg = *in.cfg;
  const bool fake_on = cfg.fake_mm > 0.0f, aim_on = cfg.aim > 0 && !in.left_hold, two_on = cfg.two_hand && !in.left_hold;
  for (int i = 0; i < 2; ++i) {
    const int a = two_on ? 1 - i : i;
    o.order[i] = a;
    const R::HandInput& h = in.hand[a];
    const bool right = a == 1;
    // Right: any weapon but unarmed (-1 unknown too); left: a two-handed weapon while its controller is not gripping.
    // the right hand holds nothing while the weapon is in the left hand.
    bool holding = R::HandHolds(right, in.weapon, h.grip, cfg) && !(right && in.left_hold);
    const A::Mat34* override_target = nullptr;  // nullptr = FreeHandTarget inside StepArm (as before)
    A::Mat34 ov;
    if (right && fake_on) {
      if (in.gate) {  // F1: the pattern, no controller needed
        ov = M::FakeWristTarget(in.anim_wrist[1], in.basis, in.fake_t, M::FakeCfg{cfg.fake_mm, cfg.fake_hz, cfg.fake_deg});
        override_target = &ov;
        ++*m.fake_n;
      }
    } else if (right && aim_on) {  // step 6
      if (in.gate && h.valid) {
        const A::Mat34 free = R::FreeHandTarget(h, *in.hf[1], true);
        M::AimIn ai;
        ai.mode = cfg.aim;
        ai.type = in.wtype;
        ai.obj = in.wobj;
        ai.mtx = in.wmtx;
        ai.task6 = in.task6;
        ai.rel = in.rel;
        ai.axes = &cfg.aim_axes;
        ai.pitch_deg = cfg.aim_pitch_deg;
        ai.roll_deg = cfg.aim_roll_deg;
        ai.bend_to = in.bend_to;
        ai.bend_from = in.bend_from;
        ai.bend_pivot = in.bend_pivot;
        const M::AimOut ao = M::AimSource(ai, h, free);
        if (in.task6 == 1) ++m.aim_log->t6;
        m.aim_log->Refuse(ao.refuse);
        if (ao.derived) ++m.aim_log->derived;
        else ++m.aim_log->free;
        if (ao.bent) ++m.sup_log->bend;
        bool fading = false;
        ov = M::FadeStep(*m.aim_fade, ao.derived ? M::kSrcDerived : M::kSrcFree, ao.derived ? ao.target : free, in.dt,
                         &fading);
        if (fading) ++m.aim_log->fade;
        override_target = &ov;
      } else {
        *m.aim_fade = M::TargetFade{};
      }
    } else if (!right && two_on) {  // step 8: the support (8B) or the controller; vr_arm_left_native does not apply
      holding = false;
      int src = M::kSrcFree;
      A::Mat34 target;
      if (in.gate && in.so.engaged) {
        A::Mat34 rf;
        if (!o.right_live) {
          m.sup_log->Count(kWhyPose);
        } else if (right_final(&rf) && cfg.sup_anchor && in.rel && M::RelFollows(*in.rel, in.wtype, in.wobj) &&
                   GunSupportTarget(rf * in.rel->latched, HoldGeom(in, cfg), h.pos, *in.hf[0], in.wobj, in.now_ns,
                                    m.gun_latch, &target, &m.sup_log->frac)) {
          // RDR1's gun-anchored support (the gun = the right wrist's final * the latched relation)
          src = M::kSrcSupport;
          holding = true;  // the animation's fingers on the weapon
          ++m.sup_log->gun;
        } else if (right_final(&rf) && SupportTarget(rf, in.anim_wrist[1], in.anim_wrist[0], &target)) {
          src = M::kSrcSupport;
          holding = true;  // the animation's fingers on the weapon
        } else {
          m.sup_log->Count(kWhyRel);
        }
      }
      if (in.gate && (src == M::kSrcSupport || h.valid)) {
        if (src != M::kSrcSupport) target = R::FreeHandTarget(h, *in.hf[0], false);
        (src == M::kSrcSupport ? m.sup_log->sup : m.sup_log->free)++;
        ov = M::FadeStep(*m.sup_fade, src, target, in.dt);
        override_target = &ov;
      } else {
        *m.sup_fade = M::TargetFade{};
      }
    }
    R::ArmJob job =
        R::StepArm(m.mem[a], *in.hf[a], right, in.gate, holding, h, in.dt, cfg, in.body, override_target);
    if (job.live && h.valid && cfg.fingers) {
      // FistGate uses squeeze alone. In Free, the index otherwise stays
      // extended unless the player also pulls the separate fire trigger.
      const bool holder = right != in.left_hold;
      const int type = in.wtype >= 0 ? in.wtype : in.weapon;
      const bool firearm = type == 7 || (type >= 9 && type <= 18);
      const bool free = !holding && (!holder || type == 0);
      if (holder && firearm && (!right || type == 7 || type == 9 || type == 12)) {
        job.fingers = A::FingerMode::Grip;
        job.finger_share = 1.f;
      } else if ((free || (holder && type == 0)) && h.grip > .65f && !(!right && two_on && in.so.engaged)) {
        job.fingers = A::FingerMode::Fist;
        job.finger_share = 1.f;
      }
    }
    o.job[a] = job;
    o.w[a] = m.mem[a].weight;
    o.overridden[a] = override_target != nullptr;
    // `notarget`: no target at all (an override - F1 pattern, support - is a target without a controller).
    o.notarget[a] = in.gate && !h.valid && !override_target;
    if (!job.solve) continue;
    ++o.jobs;
    if (!solve(a, job)) continue;
    o.solved[a] = true;
    if (right) o.right_live = job.live;
    ++o.applied;
  }
  return o;
}

// ---- the GTA4Arm summary group (5 s): "" while off and nothing counted ----
inline void FormatSupport(char* out, size_t n, const SupportLog& l, const SupportState& s, int64_t now_ns, bool on) {
  out[0] = 0;
  uint32_t any = l.eng | l.cap | l.sup | l.free | l.bend;
  for (uint32_t w : l.why) any |= w;
  if (!on && !any) return;
  const uint32_t held_ms = s.engaged && now_ns >= s.engaged_ns ? uint32_t((now_ns - s.engaged_ns) / 1000000) : 0u;
  // 2refuse order: type line follow rel zone edge track open swap gate pose
  std::snprintf(out, n,
                " | 2h %d eng %u cap %u held_ms %u t %.2f sup %u free %u bend %u | 2refuse type %u line %u follow %u rel %u "
                "zone %u edge %u track %u open %u swap %u gate %u pose %u | sgun %u frac %.2f",
                int(on), l.eng, l.cap, held_ms, l.t, l.sup, l.free, l.bend, l.why[0], l.why[1], l.why[2], l.why[3],
                l.why[4], l.why[5], l.why[6], l.why[7], l.why[8], l.why[9], l.why[10], l.gun, l.frac);
}

}  // namespace gta4_vr_armsupport
