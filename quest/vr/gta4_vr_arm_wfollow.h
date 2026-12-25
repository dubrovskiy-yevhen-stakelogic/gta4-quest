#pragma once
// The player's weapon follows the right wrist our arm IK wrote. Pure (no Android headers): the decision, the math, the
// cross-thread wrist snapshot, the 5 s statistics and the GTA4Arm group text; host-tested
// (quest/vr/tests/vr_arm_wfollow_tests.cpp). The guest glue is gta4_vr_arm_wfollow.inc (hook of sub_823270D0, the
// weapon object's per-frame update).
//
// debug.gta4.vr_arm_wfollow (read with the other vr_arm_* props every 500 ms; acts only with vr_arm_rdr on; 0 default =
// no new guest call and no new guest write anywhere; both hooks then do one relaxed atomic load and the game's function):
//   1 MEASURE: around the game's placement, log H (the hand global the placement read), W (the weapon matrix after),
//     S (our last written right wrist), |H - S|, the spread of inverse(H) * W (the game's own grip offset, expected
//     constant) and of inverse(S) * W (what a "weapon follows our wrist" check sees), the counts and the threads.
//   2 PLACEMENT FIX: after the game's placement, W' = S * inverse(H) * W (the game's grip offset kept, moved from the
//     game's hand onto our wrist), passed through the same virtual the game just called (vtbl[+4], same arguments);
//     velocity obj+560 / move obj+252 recomputed with the game's own formula from the position actually placed, then
//     sub_8244D3D8(obj) as the game calls it right after vtbl[+4] (the world grid entry from W', not H).
//   3 BOTH SITES: mode 2, and the same re-placement after the second placement site sub_823D6EE8 (below; vtbl[+4] with
//     r6 = 1 as the game calls it there, then sub_8244D3D8). Mode 1 measures both sites.
// The second placement site (read only, G25 = gta4_recomp.25.cpp): sub_823D6EE8(ped+640, ped) (G25:17043, called from
//   sub_822F3C90 G16:22852): when *(ped+640+20) (= *(ped+660), the same weapon object) != 0, *(ped+620) & 0x80,
//   *(obj+56) != 0 with *(*(obj+56)+8) != 0xFFFF and *(obj+600) != 0 (G25:17083-17125), it places the object from bone
//   id 1232 (sub_8247DD10 / sub_8217DBE0, G25:17127-17170) through sub_8226A180 into r1+128 of its 352-byte frame,
//   calls obj->vtbl[+4](obj, &m, 0, 1) (G25:17171-17190), sub_8244D3D8(obj), then SETS bit 31 of *(obj+36)
//   (G25:17196-17200): the bit that makes sub_823270D0 return before it places (G18:12425-12431). What clears it again
//   was not found (sub_823D7318 clears bit 31 of *(*(r31+28)+36) at G25:17806-17809, a different slot: not linked).
// Facts (gta4_recomp.18.cpp = G18, read only; see the doc for the full list):
//   sub_823270D0(obj) G18:12361; object kind *(obj+482) & 15 == 11 (G18:12394-12407), owner ped *(obj+444)
//   (G18:12409); bone index s16 at obj+480 = index of id 1232 (right hand), 1219 (left hand) when *(ped+624) &
//   0x40000000 (G18:12472-12506); the stack matrix at r1+96 of its 224-byte frame (G18:12385-12388) starts as the ped
//   matrix (G18:12508-12545); when *(ped+620) & 0x80 and *(obj+600) != 0: hand = sub_8217DBE0(ped, idx) (G18:12554-12562)
//   and sub_8226A180(*(obj+600), obj, hand, &out, sel) (G18:12563-12581, copies the hand then applies a bone of the
//   weapon model: the grip offset); sub_822672F8 / sub_822EF280 check / re-orthonormalize it (G18:12583-12604); then
//   obj->vtbl[+4](obj, &out, 0, 0) (G18:12606-12622); velocity obj+560 = (out.pos - old pos) * *(float*)0x82C6C2B0 and
//   obj+252 = |out.pos - old pos| when its square > *(float*)0x820BECD8 (G18:12682-12762; old pos = row 3 of
//   *(obj+32) read at G18:12460-12468 before anything).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>

#include "gta4_vr_arm_wprobe.h"
#include "gta4_vr_holsters_toss.h"  // WPN P3: the flight (Arc) the placement sites pose the thrown pistol at

namespace gta4_vr_wfollow {
namespace A = gta4_vr_armik;
namespace R = gta4_vr_armrdr;
namespace wp = gta4_vr_wprobe;

// ---- guest layout (G18, see above) ----
constexpr uint32_t kObjKind = 482, kObjKindWeapon = 11, kObjOwner = 444, kObjBone = 480, kObjModel = 600;
constexpr uint32_t kObjMatrix = 32, kObjVel = 560, kObjMove = 252;
constexpr uint32_t kPedWeaponObject = 660, kPedFlags620 = 620, kHandBit = 0x80;
constexpr uint32_t kFrame = 224, kOutOff = 96;  // sub_823270D0: stwu r1,-224(r1); out matrix at r1+96
constexpr uint32_t kObjFlags36 = 36, kObjBit36Mask = 0x80000000u;  // *(obj+36) bit 31 set: sub_823270D0 returns early
constexpr uint32_t kOwnerFlags40 = 40, kOwnerTypeMask = 0x3C00000u, kOwnerTypeVal = 0xC00000u;  // G18:12415-12423
constexpr uint32_t kRet270 = 0x82327260u;  // sub_823270D0's return address of its vtbl[+4] call (G18:12621)
// sub_823D6EE8 (second site): r3 = ped+640, *(r3+20) = the object; stwu r1,-352(r1); its matrix at r1+128
constexpr uint32_t kPedSlot = 640, kSlotObj = 20, kObjAnim = 56, kD6Frame = 352, kD6OutOff = 128;
constexpr uint32_t kRetD6 = 0x823D6FE8u;   // sub_823D6EE8's return address of its vtbl[+4] call (G25:17188)
constexpr uint32_t kVelScaleAddr = 0x82C6C2B0u, kMoveEpsAddr = 0x820BECD8u, kMoveInitAddr = 0x82000A34u;
// ---- refusal limits (mode 2) ----
constexpr uint32_t kMaxAgeUpdates = 2;  // S older than this many player skeleton updates = stale
constexpr int64_t kMaxAgeMs = 100;      // ... or older than 100 ms (skeleton updates stopped)
constexpr float kMaxDistM = 1.5f;       // |S - H| above this = implausible (another skeleton / a teleport)

// The out matrix of sub_823270D0's frame for a call entered with r1 = r1_entry (stvx alignment as the game's).
inline uint32_t OutAddr(uint32_t r1_entry) { return (r1_entry - kFrame + kOutOff) & ~0xFu; }
// The same for sub_823D6EE8 (its matrix slot r1+128 of the 352-byte frame; dead after it returns).
inline uint32_t D6OutAddr(uint32_t r1_entry) { return (r1_entry - kD6Frame + kD6OutOff) & ~0xFu; }
// The velocity vector as the game stores it: stvx at (obj+560) & ~15 (G18:12719).
inline uint32_t VelAddr(uint32_t obj) { return (obj + kObjVel) & ~0xFu; }
// The two placement sites and what each mode does there (mode 1 measures both, 2 re-places at sub_823270D0 only, 3 at both).
enum Site : int { kSite270 = 0, kSiteD6 = 1 };
inline bool Acts(int mode, int site) { return site == kSiteD6 ? mode >= 3 : mode >= 2; }
inline uint32_t VtR6(int site) { return site == kSiteD6 ? 1u : 0u; }  // the game's 4th argument of vtbl[+4] there
// sub_823270D0's placement path (G18:12409-12431): the owner type bits and *(obj+36) bit 31 (split refusals).
inline bool OwnerTypeOk(uint32_t owner_flags40) { return (owner_flags40 & kOwnerTypeMask) == kOwnerTypeVal; }
inline bool Bit36Set(uint32_t obj_flags36) { return (obj_flags36 & kObjBit36Mask) != 0; }
// sub_823D6EE8's hand branch (G25:17083-17125): the object, the ped's hand bit, the anim pointer and its id, the model.
inline bool D6Branch(uint32_t obj, uint32_t ped_flags620, uint32_t anim, uint16_t anim_id, uint32_t model) {
  return obj != 0 && (ped_flags620 & kHandBit) != 0 && anim != 0 && anim_id != 0xFFFFu && model != 0;
}
// The order of the two sites: a mark = (1 << 32) | the player skeleton update counter at the site's call; 0 = never.
inline uint64_t UpdateMark(uint32_t updates) { return (uint64_t(1) << 32) | updates; }
inline bool SameUpdate(uint64_t mark, uint32_t updates_now) { return mark == UpdateMark(updates_now); }

// ---- the wrist snapshot: written by the skeleton hook, read by the weapon update (maybe another thread): seqlock ----
struct Snap {
  A::Mat34 s{};
  uint32_t update = 0;      // the player skeleton update counter at the write
  int64_t ms = 0;           // steady ms at the write
  int32_t tid = 0;          // the writer thread
  int32_t bone = -1;        // the right wrist's global index (rig)
  uint32_t skeleton = 0;    // the skeleton written
};
struct WristSnap {
  std::atomic<uint32_t> seq{0};  // odd = being written; 0 = never written
  std::atomic<float> m[12];
  std::atomic<uint32_t> update{0}, skeleton{0};
  std::atomic<int64_t> ms{0};
  std::atomic<int32_t> tid{0}, bone{-1};
  WristSnap() {
    for (auto& f : m) f.store(0.f, std::memory_order_relaxed);
  }
};
inline void Publish(WristSnap& w, const Snap& v) {
  const uint32_t s = w.seq.load(std::memory_order_relaxed);
  w.seq.store(s + 1, std::memory_order_relaxed);  // odd
  std::atomic_thread_fence(std::memory_order_release);
  const A::Vec3 r[4] = {v.s.a, v.s.b, v.s.c, v.s.d};
  for (int i = 0; i < 4; ++i) {
    w.m[3 * i].store(r[i].x, std::memory_order_relaxed);
    w.m[3 * i + 1].store(r[i].y, std::memory_order_relaxed);
    w.m[3 * i + 2].store(r[i].z, std::memory_order_relaxed);
  }
  w.update.store(v.update, std::memory_order_relaxed);
  w.ms.store(v.ms, std::memory_order_relaxed);
  w.tid.store(v.tid, std::memory_order_relaxed);
  w.bone.store(v.bone, std::memory_order_relaxed);
  w.skeleton.store(v.skeleton, std::memory_order_relaxed);
  w.seq.store(s + 2, std::memory_order_release);  // even, never 0 again
}
// False: never written, or still torn after 4 tries.
inline bool ReadSnap(const WristSnap& w, Snap* out) {
  for (int tries = 0; tries < 4; ++tries) {
    const uint32_t s0 = w.seq.load(std::memory_order_acquire);
    if (s0 == 0) return false;
    if (s0 & 1u) continue;
    Snap v;
    A::Vec3 r[4];
    for (int i = 0; i < 4; ++i)
      r[i] = {w.m[3 * i].load(std::memory_order_relaxed), w.m[3 * i + 1].load(std::memory_order_relaxed),
              w.m[3 * i + 2].load(std::memory_order_relaxed)};
    v.s = {r[0], r[1], r[2], r[3]};
    v.update = w.update.load(std::memory_order_relaxed);
    v.ms = w.ms.load(std::memory_order_relaxed);
    v.tid = w.tid.load(std::memory_order_relaxed);
    v.bone = w.bone.load(std::memory_order_relaxed);
    v.skeleton = w.skeleton.load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (w.seq.load(std::memory_order_relaxed) == s0) {
      *out = v;
      return true;
    }
  }
  return false;
}

// ---- the decision of one weapon update ----
enum Why : int {
  kOk = 0,
  kOff,         // mode 0
  kNotPlayer,   // not the player's own weapon object (obj != *(ped+660) or *(obj+444) != ped): never touched
  kNoBranch,    // the game did not place from the hand this call (*(ped+620) & 0x80 clear or *(obj+600) == 0; site 2:
                // its own branch condition, D6Branch)
  kBit36,       // sub_823270D0 returned before placing: *(obj+36) bit 31 set (sub_823D6EE8 sets it)
  kOwnerType,   // sub_823270D0 returned before placing: the owner's *(+40) type bits are not 0xC00000
  kNoSnap,      // no wrist of ours yet
  kOtherHand,   // the placement used another bone than our right wrist (left hand: 1219), or g_player_skeleton changed
                // since S was written (not a comparison with the skeleton sub_8217DBE0 used; that one is the same
                // skeleton anyway: sub_8217DB60(ped), as g_player_skeleton)
  kStale,       // S older than kMaxAgeUpdates updates / kMaxAgeMs
  kNonFinite,   // S, H or W not finite / not a rigid frame
  kFar,         // |S - H| > kMaxDistM
  kBadVt,       // vtbl[+4] is not a guest code address (mode 2 does not call it)
  kWhyCount
};
inline const char* WhyName(int w) {
  static const char* const k[kWhyCount] = {"ok", "off", "other", "branch", "bit36", "ownt", "snap", "hand", "stale", "nan", "far", "vt"};
  return w >= 0 && w < kWhyCount ? k[w] : "?";
}
struct In {
  int mode = 0;
  bool player = false;      // obj == *(ped+660) && *(obj+444) == ped (ped = the player's)
  bool owner_type = true;   // site 1: OwnerTypeOk (read before the call); site 2: true
  bool bit36 = false;       // site 1: Bit36Set (read before the call); site 2: false
  bool branch = false;      // the hand branch condition, read before the call as the game reads it (see kNoBranch)
  bool have_snap = false;
  Snap snap;
  int32_t bone_used = -1;   // s16 *(obj+480) after the call
  uint32_t skeleton = 0;    // the player skeleton the hand global was read from
  uint32_t updates_now = 0; // the player skeleton update counter now
  int64_t now_ms = 0;
  A::Mat34 h{}, w{};        // the hand global and the weapon matrix after the game's placement
};
// The player's weapon only (both links): the single gate in front of any guest write.
inline bool PlayerWeapon(uint32_t obj, uint32_t ped_weapon_obj, uint32_t obj_owner, uint32_t player_ped) {
  return obj != 0 && player_ped != 0 && obj == ped_weapon_obj && obj_owner == player_ped;
}
inline uint32_t AgeUpdates(const In& in) { return in.updates_now - in.snap.update; }
inline Why Decide(const In& in) {
  if (in.mode <= 0) return kOff;
  if (!in.player) return kNotPlayer;
  if (!in.owner_type) return kOwnerType;
  if (in.bit36) return kBit36;
  if (!in.branch) return kNoBranch;
  if (!in.have_snap) return kNoSnap;
  if (in.snap.bone != in.bone_used || in.snap.skeleton != in.skeleton) return kOtherHand;
  if (AgeUpdates(in) > kMaxAgeUpdates || in.now_ms < in.snap.ms || in.now_ms - in.snap.ms > kMaxAgeMs) return kStale;
  if (!wp::Orthonormal(in.snap.s, 5e-2f) || !wp::Orthonormal(in.h, 5e-2f) || !wp::Orthonormal(in.w)) return kNonFinite;
  if (!(A::Length(in.snap.s.d - in.h.d) <= kMaxDistM)) return kFar;
  return kOk;
}
// W' = S * inverse(H) * W (column convention of gta4_vr_armik: world = frame * rel; the game's out = H * grip), the
// rotation re-orthonormalized. Equal to W when S == H.
inline A::Mat34 Follow(const A::Mat34& s, const A::Mat34& h, const A::Mat34& w) {
  const A::Mat34 grip = A::InverseAffine(h) * w;
  const A::Mat34 o = s * grip;
  return A::MakeMat34(A::Orthonormalize(o.Rot()), o.d);
}
// WPN P2 (RDR1 VrHolsters.h:11-12 "which hand holds": the item is held in the hand that drew it): the player's weapon
// in the LEFT hand. GTA IV places it at the right hand bone (grip = inverse(H) * W, H = the game's right hand); the
// left hand gets the mirror image of that grip: the rig is mirror-built with the local X negated
// (gta4_vr_arm_ik.h:379-384: G_l = M G_r D, D = diag(-1, 1, 1) local), so the world mirror of the right-held weapon is
// G_l * D * grip - an improper (reflected) matrix; it is made a rotation again by reflecting the weapon's OWN side axis
// (E: the weapon-local axis most parallel to the body's right = the axis across its symmetry plane; a reflected weapon
// model across its own symmetry plane looks the same). W'_L = S_L * D * grip * E, S_L = our left wrist. The barrel and
// the up axis are kept (they are not the side axis).
inline int SideAxis(const A::Mat34& w, A::Vec3 body_right) {
  const float d[3] = {std::fabs(A::Dot(w.a, body_right)), std::fabs(A::Dot(w.b, body_right)),
                      std::fabs(A::Dot(w.c, body_right))};
  int k = 0;
  for (int i = 1; i < 3; ++i)
    if (d[i] > d[k]) k = i;
  return k;
}
inline A::Mat34 FollowLeft(const A::Mat34& s_left, const A::Mat34& h_right, const A::Mat34& w, A::Vec3 body_right) {
  A::Mat34 g = A::InverseAffine(h_right) * w;  // the game's grip in the right hand's frame
  const auto dx = [](A::Vec3 v) { return A::Vec3{-v.x, v.y, v.z}; };
  g.a = dx(g.a);  // D * grip (the hand-local mirror)
  g.b = dx(g.b);
  g.c = dx(g.c);
  g.d = dx(g.d);
  const int k = SideAxis(w, body_right);  // * E (the weapon's own side axis reflected)
  if (k == 0) g.a = -g.a;
  else if (k == 1) g.b = -g.b;
  else g.c = -g.c;
  const A::Mat34 o = s_left * g;
  return A::MakeMat34(A::Orthonormalize(o.Rot()), o.d);
}
// A weapon taken with the LEFT hand stays in it: the rig's mirror is MEASURED, not assumed. FollowLeft's D = diag(-1,
// 1, 1) is RDR1's rig (gta4_vr_arm_ik.h MirrorLocalX "measured on the RDR1 player"); GTA IV's hand frames say otherwise
// - the device rig line: "palm 0.29 0.95 -0.10" (L) vs "palm 0.29 0.95 0.10" (R) and "mirror 0" (the X mirror of the
// finger binds failed): the left frame is the right one with local Z negated. With the wrong D the left grip was
// reflected across the wrong wrist plane (the weapon turned into / through the forearm). Here D = A_L A_R^T from the
// rig's own hand frames (columns knuckle, palmOut, side; MeasureHandFrame), so D maps each right-hand anatomical axis
// onto the left one's. Accepted only when it is a clean reflection (det -1, D D = I, D = D^T within tol).
inline bool MirrorFromHands(const A::HandFrame& left, const A::HandFrame& right, A::Mat33* d, float tol = 5e-2f) {
  if (!left.valid || !right.valid) return false;
  const auto frame = [](const A::HandFrame& f) {
    const A::Vec3 k = A::Normalize(f.knuckle, {0, 1, 0});
    const A::Vec3 s = A::Normalize(f.side - k * A::Dot(f.side, k), {1, 0, 0});
    const A::Vec3 p = A::Normalize(f.palmOut - k * A::Dot(f.palmOut, k) - s * A::Dot(f.palmOut, s), {0, 0, -1});
    return A::Mat33{k, p, s};
  };
  const A::Mat33 al = frame(left), ar = frame(right);
  const A::Mat33 m = al * A::Transpose(ar);
  if (!A::Finite(m.a) || !A::Finite(m.b) || !A::Finite(m.c)) return false;
  const float det = A::Dot(m.a, A::Cross(m.b, m.c));
  if (!(std::fabs(det + 1.f) <= tol)) return false;
  const A::Mat33 sq = m * m, t = A::Transpose(m);
  const A::Vec3 e[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  const A::Vec3 cs[3] = {sq.a, sq.b, sq.c}, mc[3] = {m.a, m.b, m.c}, tc[3] = {t.a, t.b, t.c};
  for (int i = 0; i < 3; ++i)
    if (!(A::Length(cs[i] - e[i]) <= tol) || !(A::Length(mc[i] - tc[i]) <= tol)) return false;
  *d = m;
  return true;
}
// The reflection normal of D (unit, wrist-local): the largest column of (I - D) / 2 = n n^T.
inline A::Vec3 MirrorNormal(const A::Mat33& d) {
  const A::Vec3 c[3] = {(A::Vec3{1, 0, 0} - d.a) * .5f, (A::Vec3{0, 1, 0} - d.b) * .5f, (A::Vec3{0, 0, 1} - d.c) * .5f};
  int k = 0;
  for (int i = 1; i < 3; ++i)
    if (A::Length(c[i]) > A::Length(c[k])) k = i;
  return A::Normalize(c[k], {1, 0, 0});
}
// W'_L = S_L * D * grip * E with the measured D; E reflects the weapon-local axis most parallel to D's normal seen in the
// weapon frame (a symmetric gun reflected across its own symmetry plane looks the same): for a gun whose side axis IS the
// normal the left grip keeps the right one's rotation and mirrors only the offset.
inline A::Mat34 FollowLeftMirror(const A::Mat34& s_left, const A::Mat34& h_right, const A::Mat34& w, const A::Mat33& d) {
  const A::Mat34 g = A::InverseAffine(h_right) * w;  // the game's grip in the right wrist frame
  const A::Vec3 n = MirrorNormal(d);
  const float dots[3] = {std::fabs(A::Dot(g.a, n)), std::fabs(A::Dot(g.b, n)), std::fabs(A::Dot(g.c, n))};
  int k = 0;
  for (int i = 1; i < 3; ++i)
    if (dots[i] > dots[k]) k = i;
  A::Mat34 m{d * g.a, d * g.b, d * g.c, d * g.d};
  if (k == 0) m.a = -m.a;
  else if (k == 1) m.b = -m.b;
  else m.c = -m.c;
  const A::Mat34 o = s_left * m;
  return A::MakeMat34(A::Orthonormalize(o.Rot()), o.d);
}
// The measured mirror (ArmRdrEnsureRig publishes it at every rig build; invalid = FollowLeft's old assumption).
struct LeftMirror {
  bool valid = false;
  A::Mat33 d{};
  A::HandFrame right{};
};

// The rig mirror normal is a coordinate convention (local Z on Niko).
// The symmetry plane of a held gun is anatomical: its normal points
// across the palm. Confusing those two flips the slide or the barrel.
inline A::Mat34 HeldFirearm(const A::Mat34& wrist, const A::Mat34& source,
                            const A::Mat34& weapon, const LeftMirror& mirror,
                            int type, int bore, bool left) {
  const auto& hand = mirror.right;
  const auto fallback = [&] {
    return left ? FollowLeftMirror(wrist, source, weapon, mirror.d) : Follow(wrist, source, weapon);
  };
  if (left && hand.valid && mirror.valid && type >= 1 && type <= 5) {
    // A bat, cue, knife or bottle: its long axis runs through the fist and keeps its end at the thumb; the axis across
    // the palm is the one reflected.
    A::Mat34 g = A::InverseAffine(source) * weapon;
    A::Vec3* axis[] = {&g.a, &g.b, &g.c};
    int shaft = 0, across = -1;
    for (int i = 1; i < 3; ++i)
      if (std::fabs(A::Dot(*axis[i], hand.side)) > std::fabs(A::Dot(*axis[shaft], hand.side))) shaft = i;
    for (int i = 0; i < 3; ++i)
      if (i != shaft && (across < 0 || std::fabs(A::Dot(*axis[i], hand.palmOut)) > std::fabs(A::Dot(*axis[across], hand.palmOut))))
        across = i;
    *axis[across] = -*axis[across];
    const A::Mat34 o = wrist * A::Mat34{mirror.d * g.a, mirror.d * g.b, mirror.d * g.c, mirror.d * g.d};
    return A::MakeMat34(A::Orthonormalize(o.Rot()), o.d);
  }
  if (!hand.valid || (type != 7 && (type < 9 || type > 18)) ||
      (left && !mirror.valid)) return fallback();
  auto g = A::InverseAffine(source) * weapon;
  A::Vec3* axes[] = {&g.a, &g.b, &g.c};
  int side = -1;
  float best = .6f;
  for (int i = 0; i < 3; ++i) {
    if (std::abs(bore) == i + 1) continue;
    const float score = std::fabs(A::Dot(*axes[i], hand.palmOut));
    if (score > best) { side = i; best = score; }
  }
  if (side < 0) return fallback();
  if (type == 7 || type == 9 || type == 12 || type == 13) {
    // Only centre the grip across the slide. Preserve the game's
    // per-model distance along the bore and height above the trigger.
    const auto target = hand.knuckle*A::kWristBack + hand.palmOut*A::kWristDepth;
    const auto normal = A::Normalize(*axes[side]);
    g.d = g.d + normal * std::clamp(A::Dot(target-g.d, normal), -.022f, .022f);
  }
  if (left) {
    *axes[side] = -*axes[side];
    g = {mirror.d*g.a, mirror.d*g.b, mirror.d*g.c, mirror.d*g.d};
  }
  const A::Mat34 result = wrist * g;
  return A::MakeMat34(A::Orthonormalize(result.Rot()), result.d);
}
inline std::mutex g_left_mirror_mu;
inline LeftMirror g_left_mirror;
inline std::atomic<uint32_t> g_left_measured{0}, g_left_assumed{0};  // placements by the measured / assumed mirror

// The game's velocity / move fields for a placement at new_pos from old_pos (G18:12682-12762).
struct Motion {
  A::Vec3 vel{};
  bool move_set = false;  // false: obj+252 keeps the value written at the function's start (*(float*)0x82000A34)
  float move = 0.f;
};
inline Motion MotionOf(A::Vec3 new_pos, A::Vec3 old_pos, float vel_scale, float move_eps) {
  Motion m;
  const A::Vec3 d = new_pos - old_pos;
  m.vel = d * vel_scale;
  const float d2 = A::Dot(d, d);
  m.move_set = d2 > move_eps;
  if (m.move_set) m.move = std::sqrt(d2);
  return m;
}

// ---- the 5 s statistics (filled from the weapon update and the skeleton hook: under a mutex, only while mode != 0) ----
// The second placement site sub_823D6EE8 (the player's ped only, own group "wfd6").
struct D6Stats {
  uint32_t calls = 0, branch = 0, placed = 0, put_ne = 0;
  uint32_t bit_after = 0;        // *(obj+36) bit 31 set after the call (sub_823270D0 will return early)
  uint32_t after270 = 0;         // branch calls in the same player skeleton update as an earlier sub_823270D0 placement
  uint32_t why[kWhyCount] = {};
  wp::Range hs;                  // |H - S| (m), H = the global of our right wrist bone (bone id 1232: the rig's wrist)
  wp::Spread grip, s2w;          // inverse(H) * W, inverse(S) * W after the game's placement
  int32_t tid = 0;
  uint32_t tid_w_same = 0, tid_w_diff = 0;  // the same thread as the last sub_823270D0 call / another
};
struct Stats {
  uint32_t calls = 0, player = 0, other = 0, branch = 0, placed = 0;
  uint32_t why[kWhyCount] = {};
  uint32_t age[3] = {};          // S age in skeleton updates: 0, 1, 2+
  uint32_t t6_on = 0, t6_off = 0, t6_unk = 0;  // player placements with the aim task on / off / unknown
  wp::Range hs;                  // |H - S| (m)
  double hs_deg_sum = 0;
  float hs_deg_max = 0;
  uint32_t hs_hist[5] = {};      // |H - S| < 0.5, < 2, < 5, < 15, >= 15 cm
  wp::Spread grip, s2w, put;     // inverse(H) * W, inverse(S) * W, (mode 2) inverse(S) * W' read back
  uint32_t out_eq = 0, out_ne = 0;  // W after the game's call == the matrix it passed (vtbl[+4] stores it verbatim)
  uint32_t put_ne = 0;           // mode 2: W read back != W' (the virtual did not store what we passed)
  uint32_t vt = 0, fn = 0, vt_changes = 0;  // the object's vtable and vtbl[+4] (guest addresses)
  int32_t tid_w = 0, tid_s = 0;  // the threads of the weapon update and of our last wrist write
  uint32_t tid_same = 0, tid_diff = 0;
  // hook B groundwork (skeleton hook): updates whose right-arm chain (written by us) was re-posed before the next update
  uint32_t hb_on = 0, hb_on_drift = 0, hb_off = 0, hb_off_drift = 0, hb_bones_max = 0;
  float hb_cm_max = 0;
  uint32_t after_d6 = 0;         // sub_823270D0 player calls in the same skeleton update as an earlier sub_823D6EE8 branch
  D6Stats d6;
};
inline void AddAge(Stats& st, uint32_t age) { ++st.age[std::min<uint32_t>(age, 2u)]; }
// The measurement part of one player placement (both modes): H against S, the two spreads.
inline void AddMeasure(Stats& st, const A::Mat34& s, bool have_s, const A::Mat34& h, const A::Mat34& w) {
  if (!wp::Orthonormal(w) || !A::Finite(h)) return;
  st.grip.Add(wp::Rel(h, w));
  if (!have_s || !A::Finite(s)) return;
  st.s2w.Add(wp::Rel(s, w));
  const float d = A::Length(s.d - h.d);
  st.hs.Add(d);
  const float cm = d * 100.f;
  ++st.hs_hist[cm < .5f ? 0 : cm < 2.f ? 1 : cm < 5.f ? 2 : cm < 15.f ? 3 : 4];
  const float deg = wp::RotAngleDeg(A::Orthonormalize(s.Rot()), A::Orthonormalize(h.Rot()));
  if (std::isfinite(deg)) {
    st.hs_deg_sum += deg;
    st.hs_deg_max = std::max(st.hs_deg_max, deg);
  }
}
inline void AddTask6(Stats& st, int task6) {
  if (task6 < 0) ++st.t6_unk;
  else if (task6) ++st.t6_on;
  else ++st.t6_off;
}
inline void AddVtable(Stats& st, uint32_t vt, uint32_t fn) {
  if (st.vt && (st.vt != vt || st.fn != fn)) ++st.vt_changes;
  st.vt = vt;
  st.fn = fn;
}
// Hook B groundwork: one update's right-arm chain check (bones moved since our write, the largest move).
inline void AddHookB(Stats& st, int task6, int moved, float cm) {
  const bool on = task6 == 1;
  ++(on ? st.hb_on : st.hb_off);
  if (moved > 0) ++(on ? st.hb_on_drift : st.hb_off_drift);
  st.hb_bones_max = std::max<uint32_t>(st.hb_bones_max, uint32_t(std::max(moved, 0)));
  if (std::isfinite(cm)) st.hb_cm_max = std::max(st.hb_cm_max, cm);
}

// Two matrices equal within float noise (mm / 1e-3 per axis component).
inline bool SameMat(const A::Mat34& a, const A::Mat34& b, float pos_m = 1e-3f, float axis = 1e-3f) {
  const auto near = [](A::Vec3 x, A::Vec3 y, float t) {
    return std::fabs(x.x - y.x) <= t && std::fabs(x.y - y.y) <= t && std::fabs(x.z - y.z) <= t;
  };
  return A::Finite(a) && A::Finite(b) && near(a.a, b.a, axis) && near(a.b, b.b, axis) && near(a.c, b.c, axis) &&
         near(a.d, b.d, pos_m);
}

// The GTA4Arm group " | wfollow ..." (its own "rdr foot ext" line). "" while the mode is 0 and nothing was counted.
// Field names are parsed by quest/tools/m52/f1_validate.py (WFOLLOW_RE): keep them in step.
inline void Format(char* out, size_t n, const Stats& st, int mode) {
  out[0] = 0;
  if (mode <= 0 && st.calls == 0 && st.hb_on == 0 && st.hb_off == 0) return;
  const float hs_mean = st.hs.n ? float(st.hs.mean) * 100.f : 0.f;
  const float hs_max = st.hs.n ? st.hs.hi * 100.f : 0.f;
  const float hs_min = st.hs.n ? st.hs.lo * 100.f : 0.f;
  const float deg_mean = st.hs.n ? float(st.hs_deg_sum / double(st.hs.n)) : 0.f;
  std::snprintf(out, n,
                " | wfollow mode %d calls %u player %u other %u branch %u placed %u | hs n %u min %.1f mean %.1f max %.1f "
                "cm deg mean %.1f max %.1f hist %u %u %u %u %u | age %u %u %u | t6 on %u off %u unk %u | grip pos_sd %.1f mm "
                "rot_sd %.2f deg n %u | s2w pos_sd %.1f mm rot_sd %.2f deg n %u | put pos_sd %.1f mm rot_sd %.2f deg n %u "
                "ne %u | out eq %u ne %u | wfrefuse branch %u bit36 %u ownt %u snap %u hand %u stale %u nan %u far %u vt %u "
                "| vt 0x%08x fn "
                "0x%08x chg %u | tid w %d s %d same %u diff %u | hookb on %u drift %u off %u drift %u bones %u max %.2f cm",
                mode, st.calls, st.player, st.other, st.branch, st.placed, st.hs.n, hs_min, hs_mean, hs_max, deg_mean,
                st.hs_deg_max, st.hs_hist[0], st.hs_hist[1], st.hs_hist[2], st.hs_hist[3], st.hs_hist[4], st.age[0],
                st.age[1], st.age[2], st.t6_on, st.t6_off, st.t6_unk, st.grip.PosSdMm(), st.grip.RotSdDeg(), st.grip.n,
                st.s2w.PosSdMm(), st.s2w.RotSdDeg(), st.s2w.n, st.put.PosSdMm(), st.put.RotSdDeg(), st.put.n, st.put_ne,
                st.out_eq, st.out_ne, st.why[kNoBranch], st.why[kBit36], st.why[kOwnerType], st.why[kNoSnap], st.why[kOtherHand], st.why[kStale],
                st.why[kNonFinite], st.why[kFar], st.why[kBadVt], st.vt, st.fn, st.vt_changes, st.tid_w, st.tid_s, st.tid_same,
                st.tid_diff, st.hb_on, st.hb_on_drift, st.hb_off, st.hb_off_drift, st.hb_bones_max, st.hb_cm_max);
}

// The " | wfd6 ..." group of the second site (its own "rdr foot ext" line; "" while the mode is 0 and nothing was counted).
// Parsed by quest/tools/m52/f1_validate.py (WFD6_RE): keep them in step.
inline void FormatD6(char* out, size_t n, const Stats& st, int mode) {
  out[0] = 0;
  const D6Stats& d = st.d6;
  if (mode <= 0 && d.calls == 0) return;
  std::snprintf(out, n,
                " | wfd6 calls %u branch %u bit %u after270 %u placed %u ne %u | hs n %u mean %.1f max %.1f cm | grip "
                "pos_sd %.1f mm rot_sd %.2f deg n %u | s2w pos_sd %.1f mm rot_sd %.2f deg n %u | d6refuse branch %u snap %u "
                "hand %u stale %u nan %u far %u vt %u | tid %d w same %u diff %u | w after_d6 %u",
                d.calls, d.branch, d.bit_after, d.after270, d.placed, d.put_ne, d.hs.n,
                d.hs.n ? float(d.hs.mean) * 100.f : 0.f, d.hs.n ? d.hs.hi * 100.f : 0.f, d.grip.PosSdMm(),
                d.grip.RotSdDeg(), d.grip.n, d.s2w.PosSdMm(), d.s2w.RotSdDeg(), d.s2w.n, d.why[kNoBranch], d.why[kNoSnap],
                d.why[kOtherHand], d.why[kStale], d.why[kNonFinite], d.why[kFar], d.why[kBadVt], d.tid, d.tid_w_same,
                d.tid_w_diff, st.after_d6);
}
// The measurement of one sub_823D6EE8 placement: grip / s2w spreads and |H - S|.
inline void AddMeasureD6(D6Stats& d, const A::Mat34& s, bool have_s, const A::Mat34& h, const A::Mat34& w) {
  if (!wp::Orthonormal(w) || !A::Finite(h)) return;
  d.grip.Add(wp::Rel(h, w));
  if (!have_s || !A::Finite(s)) return;
  d.s2w.Add(wp::Rel(s, w));
  d.hs.Add(A::Length(s.d - h.d));
}

// ---- shared state (the skeleton hook <-> the weapon update) ----
inline std::atomic<int> g_mode{0};             // vr_arm_wfollow (0..3) while vr_arm_rdr is on, else 0 (500 ms)
inline std::atomic<uint32_t> g_updates{0};     // player skeleton updates (counted only while g_mode != 0)
inline WristSnap g_snap;                       // our last right wrist write (published only while g_mode != 0)
inline std::atomic<uint64_t> g_mark270{0};     // UpdateMark of the last sub_823270D0 player placement (branch ran)
inline std::atomic<uint64_t> g_markD6{0};      // UpdateMark of the last sub_823D6EE8 player branch call
inline std::atomic<int32_t> g_tid270{0};       // the thread of the last sub_823270D0 player call
// IK4 hook B: the one-load gate of the sub_823270D0 hook (0 = the game's function only) and the player placement
// count for the paired w2o of the probe (gta4_vr_arm_wprobe.h PairedUpdate; counted while any bit is set).
constexpr uint32_t kHook270Follow = 1u, kHook270Probe = 2u, kHook270HookB = 4u;
inline std::atomic<uint32_t> g_hook270{0};
inline std::atomic<uint32_t> g_place_count{0};
// WPN P2: the weapon in the LEFT hand (the holsters set g_left_hold while their HOLD is the left hand, gta4_vr_holsters.cpp).
// While set, both placement sites re-place the player's weapon with FollowLeft on our last LEFT wrist (g_snap_left,
// published by ArmRdrFoot's left solve), whatever vr_arm_wfollow is. g_right_bone = the right wrist's global index (the
// game must have placed from it: a game left-hand placement, *(ped+624) & 0x40000000, is left alone).
inline std::atomic<bool> g_left_hold{false};
inline WristSnap g_snap_left;
inline std::atomic<int32_t> g_right_bone{-1};
inline std::atomic<uint32_t> g_left_placed{0}, g_left_refused{0};
// (a weapon taken with the LEFT hand was drawn in the RIGHT one; the left hold was refused every frame): the wrists'
// global indices published every ArmRdrFoot update with a valid rig (not only after a left solve); the left placement
// takes S_L = our fresh left solve, else the left wrist's current global (the hand as drawn); H = the right wrist
// (whatever bone the game placed from). Refusals by reason (5 s line), the S_L source counts.
inline std::atomic<int32_t> g_left_bone{-1};
inline std::atomic<uint32_t> g_left_from_solve{0}, g_left_from_bone{0}, g_left_other_bone{0};
// Render check (captures: the left-held weapon drawn at the RIGHT hand while placed 100 % on the left): at the next
// sub_823270D0 entry, is the object matrix still our last left put (keep) or did something move it between (moved, max
// mm)? The weapon-update thread writes; the 5 s holsters line reads + resets the counters.
inline std::atomic<uint32_t> g_left_keep{0}, g_left_moved{0}, g_left_moved_max_mm{0};
inline A::Vec3 g_left_last_put{};   // the weapon-update thread only
inline int64_t g_left_last_put_ms = 0;  // the weapon-update thread only
// ... and the game's other users of the right-hand bone 1232 + the weapon grip offset sub_8226A180 (generated code, read
// only), counted (calls since start) to see which run while the weapon is in the left hand: sub_82174F30 (a draw-list
// callback queued by sub_82175148: draws the player's weapon via sub_8217E4A0 when the ped byte +3484 is set),
// sub_8217E4A0 (the player's weapon drawable drawn at bone 1232 x the grip offset), sub_822C22F8 (per-bone bounds of a
// ped incl. the weapon at 1232), sub_826259E0 (a one-shot weapon placement at 1232, flag +912).
inline std::atomic<uint32_t> g_diag_f30{0}, g_diag_e4a0{0}, g_diag_c22{0}, g_diag_259e{0};
// The earlier version left-hand DRAW (debug.gta4.vr_left_render, re-read with the vr_arm_* props): the object matrix
// alone does not move the drawn weapon (the object at the left wrist the whole frame, the capture draws it at the right
// hand).
//   0: the placement only (as before); 1 (default): + *(obj+480) (s16, the hand bone index sub_823270D0 writes each call:
//   id 1232, or 1219 when *(ped+624) & 0x40000000) = our left wrist's index after our put; 2: the game's own left-hand
//   mode - *(ped+624) |= 0x40000000 around the game's function (it places from bone 1219 with its left grip, selector 2;
//   G18:12472-12506) and no re-place of ours; the bit is cleared again on the first update without the left hold.
inline std::atomic<int> g_left_render{1};
// Weapon DRAW fix (debug.gta4.vr_weapon_draw_fix, default 1): after every re-place of ours (WFollowPut) the game's
// sub_8244C920(obj) rebuilds the weapon's own skeleton (what is drawn) from the object matrix, as sub_823270D0 does at
// its end. Counted: g_draw_fixed. (The sub_8217E4A0 matrix swap kept under the same flag never runs on device.)
inline std::atomic<int> g_draw_fix{1};
inline std::atomic<uint32_t> g_draw_fixed{0};
inline std::atomic<uint32_t> g_left_480{0};   // obj+480 written (mode 1)
inline std::atomic<uint32_t> g_left_native{0};  // calls with the native bit set (mode 2)
constexpr uint32_t kPedFlags624 = 624, kPedLeftHandBit = 0x40000000u;
enum LeftWhy : int { kLNoSkel, kLNoBones, kLHand, kLWeapon, kLCode, kLOrtho, kLWhyN };
inline std::atomic<uint32_t> g_left_why[kLWhyN]{};
inline const char* LeftWhyName(int w) {
  static const char* const k[kLWhyN] = {"noskel", "nobones", "hand", "weapon", "code", "ortho"};
  return w >= 0 && w < kLWhyN ? k[w] : "?";
}
// WPN P3 THROW WEAPON (gta4_vr_holsters_toss.h; the holsters glue owns the flight): g_toss_watch = the player holds a
// tossable pistol (or it flies): sub_823270D0 records the shown matrix of the player's weapon after its placement (the
// launch's start pose); g_toss_fly = it flies / lies: both sites place it at the flight pose (EvalPose at the hook's
// clock) instead of the hand. g_toss_arc / g_toss_shown under g_toss_mu.
struct TossShown {
  gta4_vr_armik::Mat34 m{};
  int64_t ms = 0;
  bool ok = false;
};
inline std::atomic<bool> g_toss_watch{false}, g_toss_fly{false};
inline std::mutex g_toss_mu;
inline gta4_vr_toss::Arc g_toss_arc;
inline TossShown g_toss_shown;
inline std::atomic<uint32_t> g_toss_placed{0}, g_toss_refused{0};
// a guest weapon matrix (Mat34: a / b / c = the world directions of the model axes, d = the origin) <-> the flight pose
// (column-major rotation: column k = Mat34 axis k)
inline void TossFromMat(const gta4_vr_armik::Mat34& m, gta4_vr_toss::M3* r, gta4_vr_toss::V3* p) {
  *r = {m.a.x, m.a.y, m.a.z, m.b.x, m.b.y, m.b.z, m.c.x, m.c.y, m.c.z};
  *p = {m.d.x, m.d.y, m.d.z};
}
inline gta4_vr_armik::Mat34 TossToMat(const gta4_vr_toss::M3& r, const gta4_vr_toss::V3& p) {
  gta4_vr_armik::Mat34 m;
  m.a = {r[0], r[1], r[2]};
  m.b = {r[3], r[4], r[5]};
  m.c = {r[6], r[7], r[8]};
  m.d = {p[0], p[1], p[2]};
  return m;
}
inline std::mutex g_stats_mutex;
inline Stats g_stats;                          // under g_stats_mutex

}  // namespace gta4_vr_wfollow
