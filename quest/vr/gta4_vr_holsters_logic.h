#pragma once
// WPN: RDR1 VR's HOLSTERS on GTA IV - body sockets around the player (fixed, head-relative, in OpenXR LOCAL), a grip
// squeeze at a socket draws that weapon into the hand, HOLD (RDR1's default): opening the hand puts it away (unarmed),
// haptic ticks at the zones, the game's own weapon switching blocked while the holsters own the selection. Pure (std
// only), host-tested in quest/vr/tests/vr_holsters_tests.cpp; the guest glue is quest/vr/gta4_vr_holsters.cpp (script
// thread: natives SET_CURRENT_CHAR_WEAPON / BLOCK_PED_WEAPON_SWITCHING, the inventory read, haptics, the grip mask to
// the XR thread).
//
// RDR1 (native\src\vr\VrHolsters.h = H). Ported (behaviour, not a reinterpretation):
//  - H:144-162   sockets (right / up / forward from the upright head about a neck pivot 10 cm down, 8 cm back), radii,
//                grip thresholds (close .65 / open .30), body-yaw dead zone 35 deg / catch-up 90 deg/s / settle 3 deg /
//                stick move window 45 deg, drawConfirm 2.5 s, menu freeze 300 ms.
//  - H:163-166   HOLD release with the trigger squeezed waits for the trigger, then 150 ms of open grip (deferHoldRelease
//                H:635-653): a trigger pull never puts the weapon away.
//  - H:504-513   belt zones (knife / sidearm / left hip) taller than wide (|(dx, .75 dy, dz)|), fixed 0.28 / 0.35 m, a
//                stronger tick (.40 / 25 ms); other sockets 0.18 / 0.22 m (fixed sockets: BODY sockets are not ported).
//  - H:700-733   updateBody (body yaw follows the head yaw past the dead zone, or the stick direction while moving).
//  - H:741-761   backZoneOf (the three back sockets are one region around the neck pivot).
//  - H:763-802   release (HOLD: the grip that drew the weapon puts it away), H:998-1058 serviceHolster (the put-away
//                intent is re-posted every 1.2 s until the hand is empty; a re-squeeze cancels it; a closed gate waits).
//  - H:1060-1097 openHandCheck / adoptGameDraw (a weapon the GAME drew - pickup, script, cheat - joins the HOLD: a
//                closed hand keeps it, an open one puts it away after 1.5 s).
//  - H:1496-1937 frame(): the zone pick (best distance / enter radius, hysteresis to the leave radius), the cross draw
//                (not ported), the BACK region (an empty
//                back zone takes another owned long gun; none = a masked press), the latch on a fresh squeeze >= .65
//                (socket: draw / own socket: put away), menu resume, the await-first-grip after a suspension.
//  - H:2496-2532 the executor's draw / put-away (instant draw = RDR1's FastDraw default, haptics grab .6/40 ms, return
//                .4/25 ms, refuse .15/60 ms = VrHaptics.h:34-35).
//  - P3 THROW WEAPON (VrThrow.h; H:803-852 tryThrow, H:880-901 the catch, H:1734-1748 the catch zones, H:1767 the
//                closed catch, H:1804 the catch beats sockets): a HOLD release of the pistol with a fast hand = OpThrow
//                (the flight: gta4_vr_holsters_toss.h), an empty hand closing at the flying / lying pistol = OpCatch.
// GTA IV mapping (ours): five places on the body (right / left hip, left chest, behind the left / right shoulder); GTA IV
// has 8 weapon classes (eWeapon type -> class: TypeSocket) and which class hangs where is Config::layout
// (gta4_vr_holsters_layout.h: automatic or chosen in the VR menu). The back is split by side only; RDR1's cross draw is
// not needed (the hip and chest zones do not overlap).
// Not ported (stated): BODY sockets from the shown skeleton (fixed sockets only), holster markers (no marker renderer in
// GTA IV), the lasso / spin / hammer / reload / whistle / reins / grab-link branches (no such systems here).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "gta4_vr_holsters_layout.h"  // HOLSTERS page: which class at which body place (enum Socket, Place, Layout)
#include "gta4_vr_holsters_toss.h"  // P3 THROW WEAPON: the flight constants (RDR1 VrThrow.h Config)
#include "gta4_vr_throw.h"          // P3: RDR1's ReleaseEstimator (VERBATIM VrThrow.h:189-268)

namespace gta4_vr_holsters {

using V3 = std::array<float, 3>;
using Q = std::array<float, 4>;  // x, y, z, w

// ---- sockets (H:145-156 + the GTA IV mapping above) ----
// A "socket" in this file is a weapon CLASS (enum Socket); where it hangs is Config::layout.
struct SocketSpec {
  const char* name;
  bool twoHanded;
};
constexpr std::array<SocketSpec, kSockets> kSpecs{{{"MELEE", false},
                                                   {"HANDGUN", false},
                                                   {"THROWN", false},
                                                   {"SMG", false},
                                                   {"SNIPER", true},
                                                   {"RIFLE", true},
                                                   {"SHOTGUN", true},
                                                   {"HEAVY", true}}};
// right / up / forward of each PLACE from the upright head. The chest is high enough for its draw zone to stay clear of the
// left hip's: 0.27 m apart, the two radii are 0.245 m together.
struct PlaceSpec {
  float right, up, forward;
};
constexpr std::array<PlaceSpec, kPlaces> kPlaceSpecs{{
    {.22f, -.58f, .05f},    // H:150 right hip (SIDEARM_RGT)
    {-.22f, -.58f, .05f},   // H:152 left hip
    {-.15f, -.34f, .16f},   // left chest
    {-.20f, -.15f, -.15f},  // H:155 behind the left shoulder
    {.20f, -.15f, -.15f},   // H:154 behind the right shoulder
}};
constexpr float kHipPocket = .135f, kChestPocket = .11f;  // closeDraw: the draw zones (x HOLSTER SIZE)
// GTA IV eWeapon -> socket (-1 = none: unarmed, unknown / episode types stay the game's). Types as gta4_vr_weapon_aim.h
// (7 pistol, 9 desert eagle, 10 / 11 shotguns, 12 micro SMG, 13 SMG, 14 AK-47, 15 M4, 16 / 17 snipers, 18 rocket
// launcher, 4 grenade, 5 molotov) + 1 bat, 2 pool cue, 3 knife (gta4_vr_cheats.cpp weapon sets).
inline int TypeSocket(int type) {
  switch (type) {
    case 1: case 2: case 3: return kMelee;
    case 4: case 5: return kThrown;
    case 7: case 9: return kHandgun;
    case 10: case 11: return kShotgun;
    case 12: case 13: return kSmg;
    case 14: case 15: return kRifle;
    case 16: case 17: return kSniper;
    case 18: return kHeavy;
    default: return -1;
  }
}
inline const char* SocketName(int s) { return s >= 0 && s < kSockets ? kSpecs[size_t(s)].name : "NONE"; }
inline bool TwoHanded(int k) { return k >= 0 && k < kSockets && kSpecs[size_t(k)].twoHanded; }
constexpr uint32_t kBeltZones = (1u << kPlaceRightHip) | (1u << kPlaceLeftHip);  // H:510 (places)

// ---- constants (H:157-166, :252-256, :504-513; VrHaptics.h:34-35) ----
constexpr float kNeckDown = .10f, kNeckBack = .08f;
constexpr float kGrabRadius = .18f, kLeaveRadius = .22f, kNearRadius = .45f, kForegripReach = .35f, kSupportRadius = .18f;
constexpr float kGripClose = .65f, kGripOpen = .30f, kStickDeadZone = .15f;
constexpr float kPi = 3.14159265358979f;
constexpr float kYawDeadZone = 35.f * kPi / 180.f, kYawCatchUp = 90.f * kPi / 180.f, kYawSettle = 3.f * kPi / 180.f;
constexpr float kMoveYawWindow = 45.f * kPi / 180.f, kTwoHandMaxAngle = 90.f * kPi / 180.f;
constexpr uint64_t kMenuFreezeNs = 300'000'000, kDrawConfirmNs = 2'500'000'000;
constexpr float kReleaseTriggerGuard = .35f;
constexpr uint64_t kReleaseSettleNs = 150'000'000;
constexpr uint64_t kHolsterRetryNs = 1'200'000'000, kOpenHandSettleNs = 400'000'000, kGameDrawOpenNs = 1'500'000'000,
                   kRecentHandNs = 2'000'000'000;
constexpr float kBeltFixedGrab = .28f, kBeltFixedLeave = .35f, kBeltVertical = .75f;
constexpr uint32_t kGameDrawSequenceFlag = 0x80000000u;  // H:388
// haptics (amplitude, microseconds)
struct Buzz {
  float amp;
  uint32_t us;
};
constexpr Buzz kEnter{.25f, 15'000}, kGrab{.6f, 40'000}, kReturn{.4f, 25'000}, kRefuse{.15f, 60'000}, kBelt{.40f, 25'000}, kBackTick{.50f, 30'000};

// ---- small math (H:433-469 detail) ----
namespace detail {
inline V3 add(V3 a, V3 b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
inline V3 sub(V3 a, V3 b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline V3 mul(V3 a, float s) { return {a[0] * s, a[1] * s, a[2] * s}; }
inline float dot(V3 a, V3 b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline V3 cross(V3 a, V3 b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
inline float length(V3 a) { return std::sqrt(dot(a, a)); }
inline float distance(V3 a, V3 b) { return length(sub(a, b)); }
inline V3 rotate(const Q& q, V3 v) {
  const V3 u{q[0], q[1], q[2]};
  const V3 t = mul(cross(u, v), 2.f);
  return add(add(v, mul(t, q[3])), cross(u, t));
}
inline Q product(const Q& a, const Q& b) {
  return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
          a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
inline Q normalized(Q q) {
  const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
  if (!(n > 0)) return {0, 0, 0, 1};
  for (float& v : q) v /= n;
  return q;
}
inline float wrap(float a) {
  a = std::fmod(a + kPi, 2 * kPi);
  if (a < 0) a += 2 * kPi;
  return a - kPi;
}
// Rotation about +Y by yaw (positive = turning left; OpenXR +X right, +Y up, -Z forward).
inline V3 yawRotate(float yaw, V3 v) {
  const float c = std::cos(yaw), s = std::sin(yaw);
  return {v[0] * c + v[2] * s, v[1], -v[0] * s + v[2] * c};
}
inline float yawOf(V3 f) { return std::atan2(-f[0], -f[2]); }
inline bool finite(V3 v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
// H:461-469: shortest-arc rotation turning `from` toward `to`, limited to maxAngle; false when degenerate.
inline bool limitedArc(V3 from, V3 to, float maxAngle, Q& out) {
  const float lf = length(from), lt = length(to);
  if (!(lf > 1e-4f) || !(lt > 1e-4f)) return false;
  from = mul(from, 1 / lf);
  to = mul(to, 1 / lt);
  V3 axis = cross(from, to);
  const float s = length(axis), c = std::fmax(-1.f, std::fmin(1.f, dot(from, to)));
  if (s < 1e-5f) return false;
  axis = mul(axis, 1 / s);
  const float angle = std::fmin(std::atan2(s, c), maxAngle);
  const float h = .5f * angle;
  out = {axis[0] * std::sin(h), axis[1] * std::sin(h), axis[2] * std::sin(h), std::cos(h)};
  return true;
}
}  // namespace detail

// ---- configuration (VR menu HOLSTERS / WEAPON GRIP; debug.gta4.vr_holsters wins) ----
enum class GripMode : uint8_t { Hold, Toggle };
struct Config {
  // On Touch keep the roomy holster/return volumes, but require a new
  // squeeze to be inside the smaller physical pocket to draw.
  bool closeDraw = false;
  bool enabled = true;          // H:189 / VrSettings.h:85 HOLSTERS ON
  GripMode grip = GripMode::Hold;  // VrSettings.h:86 WEAPON GRIP HOLD
  bool leftHand = false;        // the left hand may hold the engine weapon (P2: either hand)
  bool toss = false;            // P3 THROW WEAPON (VrSettings.h:113 default ON: the glue's menu row; off in bare tests)
  // "Throw everything", a DELIBERATE deviation from RDR1: a released weapon of ANY socket but THROWN (the game's own
  // grenade throw) is tossed / dropped with the hand's velocity - long guns, SMG, shotgun, heavy, melee - never put
  // back on release away from its holster; a release in its own holster core is the explicit holstering (as RDR1's
  // pistol). Two hands on the weapon: the first hand to let go hands it to the other (it stays in that hand); the last
  // one throws. Glue: debug.gta4.vr_throw_all (default 1). Off (bare tests): RDR1.
  bool throwAll = false;
  // LAST (debug.gta4.vr_holsters_back 0): the back is ONE zone, it gives the LAST long gun the player held (none yet: the
  // first owned in kBackCycle); a long gun put away at the back with the hand STAYING there makes the next squeeze take
  // the other one. Off (default): the left / right back by side.
  bool backLast = false;
  Layout layout;  // HOLSTERS page: the class at each body place
  float reach = 1.f;  // HOLSTER SIZE: scales the closeDraw pockets and the reach behind the shoulders
};
// The back under closeDraw: each place is a vertical line in the neck frame (x right) and the hand anywhere behind the neck
// is at the nearer line. A place without a gun gives the reach to the other one when that is the hand's own shoulder, or
// near the spine (kBackSpine); clearly over the other shoulder's empty place it gives nothing. The hand's own shoulder and
// the place it already is at are preferred by kBackPrefer.
constexpr float kBackLineX = .18f;
constexpr float kBackPrefer = .03f;
constexpr float kBackSpine = .06f;
constexpr float kBackEnterF = -.01f, kBackLeaveF = .05f;  // forward of the neck: enter / leave
constexpr float kBackLow = -.28f, kBackHigh = .44f, kBackSide = .40f, kBackMargin = .05f;  // the margin: leave - enter
// The torso's yaw is estimated and may lag a turned head by kYawDeadZone: a hand behind the neck in the HEAD's yaw counts
// too, nearer to the spine.
constexpr float kBackHeadF = -.03f, kBackHeadSide = .28f;
constexpr uint64_t kBackLostNs = 700'000'000;      // tracking lost behind the head: the last pose serves this long
constexpr uint64_t kBackEarlyNs = 300'000'000;     // a squeeze this long before the hand arrives still draws
constexpr uint64_t kBackLateNs = 250'000'000;      // ... and this long after it left
// vr-fixw item 2: the back circle of BACK LAST (the first owned when no long gun was held yet); places
constexpr int kBackCycle[2] = {kPlaceRightBack, kPlaceLeftBack};
// The long gun a hand at the back draws under BACK LAST: `last` (the last long gun held; -1 none) when grabbable, else
// the next grabbable one after it in kBackCycle; next = the flip (the one after `last`, `last` itself only when it is
// the only one). -1 = none grabbable.
inline int BackPick(int last, uint32_t grabbable, bool next, const Layout& layout = Layout{}) {
  int at = -1;
  for (int i = 0; i < 2; ++i)
    if (last >= 0 && layout.classAt(kBackCycle[i]) == last) at = i;
  if (!next && at >= 0 && (grabbable >> unsigned(last) & 1u)) return last;
  for (int k = 1; k <= 2; ++k) {
    const int s = layout.classAt(kBackCycle[(at < 0 ? k - 1 : at + k) % 2]);
    if (s >= 0 && (grabbable >> unsigned(s) & 1u)) return s;
  }
  return -1;
}
// P3: the sockets RDR1 tosses (VrThrow.h:62 slots 6 = SIDEARM (+ THROWN hand tosses, not here)): the pistols.
inline bool TossSocket(int k) { return k == kHandgun; }
// The sockets a release throws (throwAll: every socket but THROWN; else RDR1's pistols)
inline bool Throwable(int k, bool all) { return all ? k >= 0 && k < kSockets && k != kThrown && k != kHeavy : TossSocket(k); }

// ---- input of one brain frame (script thread, LOCAL space) ----
struct Pose {
  bool ok = false;
  V3 p{};
  Q q{0, 0, 0, 1};
};
struct FrameIn {
  uint64_t now = 0;      // steady ns
  bool usable = false;   // head + controller sample fresh and valid, in the world
  bool menu = false;     // the VR menu takes the input (holsters freeze, H:568-570)
  Pose head;             // HMD in LOCAL
  Pose grip[2];          // Touch grip poses in LOCAL (0 left, 1 right)
  float grips[2] = {}, triggers[2] = {};
  float stick[2] = {};   // left stick x, y (H:708 body yaw follows the move direction)
  uint32_t epoch = 0;    // recenter / reference-space changes (H:1547 re-latch)
  // engine facts (glue: the inventory read and the context gate, this frame)
  bool allowed = false;  // the context gate (player, control, on foot, first person, not swimming)
  uint32_t grabbable = 0;  // sockets with an owned, drawable weapon (bit per socket)
  uint32_t owned = 0;      // sockets with an owned weapon (incl. not drawable now)
  int current = -1;        // the socket of the weapon in the hand (-1 = unarmed / unmapped)
  // P3 THROW WEAPON: the flying (1) / lying (2) pistol in LOCAL (the glue maps the world flight; 0 = none), its
  // velocity (LOCAL m/s), the throwing hand, the socket, the launch / publish times, the flight generation
  int tossState = 0;
  V3 tossPos{}, tossVel{};
  int tossHand = -1, tossSocket = -1;
  uint64_t tossThrowNs = 0, tossNs = 0;
  uint32_t tossGeneration = 0;
  uint64_t lastShotNs = 0;  // the player's last shot (H:835: a toss < 250 ms after a shot is a holster)
  int twoHandedHeld = -1;  // P4: -1 = by the socket (TwoHanded(current)); 0 / 1 = the glue's verdict by weapon type
                           // (gta4_vr_arm_body.h TwoHandedWeapon = the gate, e.g. the SMG 13 is two-handed)
  bool armed = false;      // a weapon (any) is in the hand
};

// ---- commands (the glue executes them on the script thread; H:181 Op) ----
enum Op : uint16_t { OpNone = 0, OpDraw = 1, OpPutAway = 2, OpTransfer = 3, OpThrow = 7, OpCatch = 8 };  // H:181
enum PutAwayReason : int { PutAwaySlot = 0, PutAwayHoldRelease = 1 };
struct Command {
  Op op = OpNone;
  int socket = -1;
  int hand = -1;
  int reason = 0;
  int from = -1;          // OpTransfer: the giving hand; OpCatch: the flight generation (& 0x7fffffff)
  uint32_t sequence = 0;  // the press sequence (H:695-699 mainthread::post)
};
struct Pulse {
  int hand = -1;
  Buzz b{};
};
// events (H:257-270, the last ones for the log)
enum Event : uint8_t { EvGrab, EvDrawn, EvRelease, EvPutAway, EvRefuse, EvAdopt, EvGone, EvCount };
inline const char* EventName(int e) {
  static const char* const k[EvCount] = {"GRAB", "DRAWN", "RELEASE", "PUTAWAY", "REFUSE", "ADOPT", "GONE"};
  return e >= 0 && e < EvCount ? k[e] : "?";
}
struct EventRec {
  uint64_t ns = 0;
  uint8_t ev = 0;
  int8_t socket = -1, hand = -1;
  const char* why = "";
};
struct Stats {
  uint64_t backEarly = 0, backLate = 0, backKept = 0;  // closeDraw: squeezed before / after the back, frames on a kept pose
  uint64_t frames = 0, suspended = 0, grabPresses = 0, putAwayPresses = 0, holdReleases = 0, nativePresses = 0,
           backMasked = 0, holsterIntents = 0, holsterRetries = 0, holsterWait = 0, holsterCancelled = 0, holsterDone = 0,
           holsterVoid = 0, openHandHolsters = 0, releaseDeferred = 0, resumes = 0, menuResumes = 0, leftRefused = 0,
           zoneEnters = 0, transfers = 0, supports = 0;
  uint64_t socketYields = 0;  // A free hand at the held long gun whose socket zone yielded to the barrel
  // P3 THROW WEAPON (VrThrow.h counters)
  uint64_t throwsPosted = 0, catchesPosted = 0, catchesClosed = 0, magnetTicks = 0;
  // GUN SPIN OFF drops (VrSpin.h:668 / :733-755 openFall DROP), the release estimate's source (VrThrow.h:310-320
  // fromTape: the XR-rate tape, else the game-rate history), the last release speeds (m/s, peak / at the release)
  uint64_t drops = 0, dropsZone = 0, tapeUsed = 0, tapeFallback = 0;
  uint64_t backHolsters = 0;  // vr-fixw item 2: long guns holstered by an open hand at the back (BACK LAST)
  uint64_t handoffs = 0;  // The holding hand let go while the other held the foregrip: the weapon moved to it
  float lastPeak = 0.f, lastRelease = 0.f;
  std::array<uint64_t, 11> guards{};  // TossGuard
  // engine side
  uint64_t draws = 0, alreadyInHand = 0, putAways = 0, putAwayEmpty = 0, gameDraws = 0, adoptClosed = 0, adoptOpen = 0,
           gone = 0, refusals = 0;
};

// P3: why a fast release stayed a holster (VrThrow.h:347-350 Guard, the parts GTA IV has)
enum TossGuard : int {
  GuardSlow, GuardTrigger, GuardRecentShot, GuardNotHold, GuardNotAllowed, GuardMenu, GuardNotThrowable, GuardBusy,
  GuardGlitch, GuardDown, GuardSocket, GuardCount
};
inline const char* TossGuardName(int g) {
  static const char* const k[GuardCount] = {"slow", "trigger", "recentShot", "notHold", "notAllowed", "menu",
                                            "notThrowable", "busy", "glitch", "down", "socket"};
  return g >= 0 && g < GuardCount ? k[g] : "?";
}
// P3: the qualified release of the last OpThrow (LOCAL; VrThrow.h:369 Release)
struct TossRelease {
  uint32_t seq = 0;
  int hand = -1;
  bool drop = false;  // A DROP (VrSpin.h:741-754: the hand's velocity over the last 40 ms, no gain guards)
  V3 v{}, w{};
  float speedPeak = 0.f, speedRelease = 0.f;
  unsigned samples = 0;
  bool redirected = false;
};

// ---- the engine bookkeeping (H:2496-2532 + the poll's game-draw detection H:2710-2735), script thread ----
// Who holds the engine weapon (GTA IV has one weapon in hand; the hand is ours): set by our draw at once (RDR1 setHold
// right after SelectItem), by a game draw (adopted, gameDrawSequenceFlag), cleared when the hand is empty.
struct Hold {
  int hand = -1;
  bool ours = false;
  uint32_t sequence = 0, generation = 0;
};
struct Engine {
  Hold hold;
  int expected = -1;  // the socket of our last draw while it lands (H expected_)
  uint64_t expectedNs = 0;
  int lastCurrent = -1;
  bool lastArmed = false;
  int recentHand = -1;
  uint64_t recentNs = 0;
  uint32_t gameDrawCounter = 0;
  // P3 THROW WEAPON: the thrown pistol's socket while it flies / lies (-1 = none; it stays SELECTED, nobody holds it)
  int tossSocket = -1;
  void setHold(int hand, bool ours, uint32_t seq) {
    if (hold.hand >= 0) {
      recentHand = hold.hand;
    }
    hold.hand = hand;
    hold.ours = ours;
    hold.sequence = seq;
    ++hold.generation;
  }
};

// ---- the input brain (H:574-1941, the parts GTA IV has) ----
class Brain {
 public:
  // results of the last frame (the glue reads them after frame())
  std::array<Command, 4> cmds{};
  int ncmd = 0;
  std::array<Pulse, 4> pulses{};
  int npulse = 0;
  std::array<int, 2> inside{{-1, -1}};
  std::array<V3, kSockets> sockets{};
  float bodyYaw = 0.f;
  bool bodyValid = false, suspended = true;
  Stats st;
  std::array<EventRec, 16> events{};
  uint32_t eventCount = 0;
  int support = -1;  // P4
  TossRelease tossRelease;
  // One XR-rate hand sample (LOCAL, the glue's steady ns) for the release estimate (VrThrow.h:271-320 tape)
  void feedTape(unsigned h, uint64_t ns, V3 p, Q q) {
    if (h > 1 || !detail::finite(p)) return;
    tape_[h].add(ns, p, q);
    tapeRecent_[h].add(ns, p, q);
    tapeLastNs_[h] = std::max(tapeLastNs_[h], ns);
  }  // P3: the release of the last OpThrow (the glue launches it)

  bool awaitingFirstGrip() const { return awaitFirstGrip_; }
  bool captured(int h) const { return captured_[size_t(h & 1)]; }
  uint32_t pressSequence(int h) const { return pressSequence_[size_t(h & 1)]; }
  bool wantHolster(int h) const { return wantHolster_[size_t(h & 1)]; }
  // vr-fixw item 2: what a hand reaching the back draws now under BACK LAST (the device test's expectation, the log)
  int lastLong() const { return lastLong_; }
  bool backNext(int h) const { return backNext_[size_t(h & 1)]; }
  int backPickNow(int h, uint32_t grabbable) const {
    return BackPick(lastLong_, grabbable & lay_.carried(), backNext_[size_t(h & 1)], lay_);
  }
  // HOLSTERS page: the layout of the last frame (with an unplaced weapon in the hand at its place), the class at the back
  const Layout& layout() const { return lay_; }
  bool backClass(int k) const { return BackPlace(lay_.placeOf(k)); }

  void note(Event e, int socket, int hand, const char* why, uint64_t now) {
    EventRec& r = events[eventCount++ % events.size()];
    r.ns = now;
    r.ev = uint8_t(e);
    r.socket = int8_t(socket);
    r.hand = int8_t(hand);
    r.why = why ? why : "";
  }
  void pulse(int hand, Buzz b) {
    if (npulse < int(pulses.size())) pulses[size_t(npulse++)] = {hand, b};
  }

  // One frame. eng = the engine bookkeeping of this frame (read only here; the glue applies the commands to it).
  void frame(const FrameIn& sample, const Config& cfg, const Engine& eng) {
    using namespace detail;
    FrameIn in = sample;
    if (cfg.closeDraw) keepBackPose(in);
    ncmd = 0;
    npulse = 0;
    ++st.frames;
    const Hold& H = eng.hold;
    const int hold = H.hand;
    const bool gated = !cfg.enabled;
    if (!cfg.closeDraw || gated || !in.usable || !in.head.ok || in.menu ||
        epoch_ != in.epoch || !epochSet_ || in.now <= lastNs_ || in.now - lastNs_ > 100000000ull)
      for (auto& d : draw_) d = {};
    if (in.menu) menuNs_ = in.now ? in.now : 1;
    const bool menu = menuNs_ && (in.now < menuNs_ || in.now - menuNs_ < kMenuFreezeNs);
    if (gated) {  // H:1519-1522 pure pass-through
      suspend(in.now, false, eng, cfg);
      lastNs_ = in.now;
      return;
    }
    if (!in.usable || menu || !in.head.ok) {  // H:1523-1544
      const bool headOnly = in.usable && !menu;
      suspend(in.now, true, eng, cfg, !headOnly);
      if (menu) menuSuspended_ = true;
      if (headOnly && in.epoch == epoch_) {
        for (unsigned h = 0; h < 2; ++h) {
          serviceHolster(h, in.grips[h], cfg, eng, in.current, in.allowed, in.now);
          if (in.grips[h] > kGripOpen) {
            gripClosed(h);
            continue;
          }
          if (!deferHoldRelease(h, in, cfg, eng, in.now)) release(h, in, cfg, eng, in.current, in.allowed, in.now);
        }
      }
      lastNs_ = in.now;
      return;
    }
    if (epoch_ != in.epoch || !epochSet_) {  // H:1547-1551 recenter / new space: re-latch
      epoch_ = in.epoch;
      epochSet_ = true;
      bodyValid = false;
      latched_ = {true, true};
      inside = {-1, -1};
      setSupport(-1);
      startAwait(eng, cfg);
      for (auto& e : est_) e.reset();  // T:178 a new epoch restarts the history
      for (auto& e : tape_) e.reset();
      for (auto& r : recent_) r = Recent{};
      for (auto& r : tapeRecent_) r = Recent{};
    }
    suspended = false;
    const bool menuResume = menuSuspended_;
    menuSuspended_ = false;
    updateBody(in, cfg, hold);
    adoptGameDraw(in, cfg, eng);
    const int current = in.current;
    if (backClass(current)) lastLong_ = current;  // vr-fixw item 2: BACK LAST remembers the long gun in a hand
    const bool heldTwoHanded = in.twoHandedHeld >= 0 ? in.twoHandedHeld != 0 : TwoHanded(current);
    const bool allowed = in.allowed;
    const uint32_t grabbable = allowed ? in.grabbable : 0u;
    const bool ours = H.ours;
    const uint32_t holdSeq = H.sequence;
    std::array<bool, 2> valid{};
    std::array<V3, 2> hand{};
    for (unsigned h = 0; h < 2; ++h) {
      valid[h] = in.grip[h].ok && finite(in.grip[h].p);
      if (valid[h]) hand[h] = in.grip[h].p;
    }
    noteThrowInput(in);  // P3 (H:1559): grip pose history + holding-trigger edges
    // P3 (H:1560-1562): the flying / lying pistol, fresh (<= 250 ms) - an empty hand can catch it
    const bool tgOk = cfg.toss && (in.tossState == gta4_vr_toss::StateFlying || in.tossState == gta4_vr_toss::StateResting) &&
                      in.tossNs && (in.tossNs >= in.now ? in.tossNs - in.now : in.now - in.tossNs) <= 250'000'000ull;
    for (unsigned h = 0; h < 2; ++h) {
      const float g = in.grips[h];
      serviceHolster(h, g, cfg, eng, current, allowed, in.now);
      openHandCheck(h, in, cfg, eng, in.now);
      uint32_t mask = grabbable;
      if (allowed && hold == int(h) && current >= 0) mask |= 1u << unsigned(current);
      // P2 DUAL transfer: this (empty) hand closes on the weapon in the other hand (H:1646-1669)
      int transferFrom = -1;
      if (current != kHeavy && cfg.leftHand && transfer_ && valid[h] && hold >= 0 && hold != int(h) && allowed) {
        const unsigned x = 1u - h;
        if (hold == int(x) && valid[x]) {
          const V3 point = add(hand[x], mul(aimForward(in.grip[x]), kTransferAhead));
          if (distance(hand[h], point) <= transferRadius_) transferFrom = int(x);
        }
      }
      // P4 two-hand: the support grip anywhere along the barrel (H:1576-1582, :1724-1729)
      bool nearForegrip = false, nearLongGun = false;
      if (twoHand_ && hold >= 0 && int(h) != hold && valid[h] && valid[unsigned(hold)] && heldTwoHanded &&
          (allowed)) {
        const V3 barrel = aimForward(in.grip[unsigned(hold)]);
        const V3& g0 = hand[unsigned(hold)];
        const float t = std::fmin(std::fmax(dot(sub(hand[h], g0), barrel), .25f), .60f);
        const float barrelD = distance(hand[h], add(g0, mul(barrel, t)));
        nearForegrip = barrelD <= kSupportRadius;
        nearLongGun = barrelD <= kNearRadius;
      }
      // The second hand on the weapon must not swap it: a free hand at the held two-handed gun (within kNearRadius .45
      // of its barrel line) has no socket - the foregrip (support), the DUAL transfer zone or the mask
      // (FREE_HAND_MASKED) take its squeeze, never a draw that switches the held weapon. RDR1 orders the socket first
      // (H:1832) with its long guns at the shoulder, away from the belt; GTA IV's low / hip-fire hold puts the fore-end
      // inside the MELEE belt (.28) and THROWN zones (two_hand: the bat was drawn).
      const bool atHeldGun = barrelWins_ && nearLongGun;
      bool zoneYields = false;  // a socket zone under this hand lost to the barrel (counted per fresh press)
      for (int k = 0; atHeldGun && k < kSockets && !zoneYields; ++k)
        zoneYields = (mask >> unsigned(k) & 1u) && zoneDistance(k, hand[h]) <= enterRadiusOf(k);
      // socket under the hand, with hysteresis (H:1670-1721)
      int ins = -1;
      bool backDead = false;
      atBack_[h] = false;
      if (valid[h] && !atHeldGun) {
        const int was = inside[h];
        int best = -1;
        float bestS = 1.f;
        for (int k = 0; k < kSockets; ++k)
          if (mask >> unsigned(k) & 1u) {
            const float s = zoneDistance(k, hand[h]) / enterRadiusOf(k);
            if (s <= bestS) {
              bestS = s;
              best = k;
            }
          }
        const bool wasOk = was >= 0 && (mask >> unsigned(was) & 1u) && zoneDistance(was, hand[h]) <= exitRadiusOf(was);
        if (best >= 0 && (!wasOk || best == was || bestS < zoneDistance(was, hand[h]) / enterRadiusOf(was))) ins = best;
        else if (wasOk) ins = was;
        // H:1693-1704 BACK: the back zone by position; an empty zone takes another owned long gun, none = masked
        // (z and the order are PLACES; the weapon is the class that sits there)
        if (allowed && (ins < 0 || backClass(ins))) {
          const bool fixed = cfg.closeDraw && !cfg.backLast;
          const bool ownBack = hold == int(h) && backClass(current);
          int z = fixed ? backLineOf(h, hand[h], mask, cfg.reach, ownBack) : backZoneOf(h, hand[h]);
          atBack_[h] = z >= 0;
          if (z < 0) backNext_[h] = false;  // vr-fixw item 2: the hand left the back - the flip ends
          if (z >= 0 && ownBack) z = lay_.placeOf(current);  // the long gun in this hand goes back anywhere
          if (z >= 0 && cfg.backLast && !ownBack) {
            // vr-fixw item 2 BACK LAST: one zone, the last long gun (or the next one after a put-away at the back)
            ins = BackPick(lastLong_, h == 0 ? mask & ~(1u << kHeavy) : mask, backNext_[h], lay_);
            if (ins < 0) backDead = true;
          } else if (z >= 0) {
            if (fixed) {
              ins = lay_.classAt(z);
              if (ins == kHeavy && h == 0) ins = -1, backDead = true;  // refused, not the other place's gun
            } else {
              ins = -1;
              for (int place : {z, z == kPlaceLeftBack ? int(kPlaceRightBack) : int(kPlaceLeftBack)})
                if (ins < 0 && inMask(mask, lay_.classAt(place))) ins = lay_.classAt(place);
              if (ins < 0) backDead = true;
            }
          } else if (fixed && ins >= 0 && !ownBack) {
            ins = -1;  // inside a back sphere but not behind the neck
          }
        } else {
          backZone_[h] = -1;
          atBack_[h] = false;
          backNext_[h] = false;
        }
        if (cfg.closeDraw && ins >= 0 && !(hold == int(h) && current == ins)) {
          // The sticky exit radius may not reach across the chest when
          // forming a fist. A back draw must be behind the head.
          if (backClass(ins) && !cfg.backLast) {  // backLineOf's region
          } else if (backClass(ins)) {
            const V3 r = sub(hand[h], neck_);
            const float forward = dot(r, yawRotate(bodyYaw, {0, 0, -1}));
            if (forward > -.04f || r[1] < -.18f || r[1] > .32f ||
                std::fabs(dot(r, yawRotate(bodyYaw, {1, 0, 0}))) > .32f) {
              ins = -1;
              atBack_[h] = false;
              backZone_[h] = -1;
              backNext_[h] = false;
            }
          } else {
            float nearest = 1.f;
            ins = -1;
            for (int place : {kPlaceRightHip, kPlaceLeftHip, kPlaceLeftChest}) {
              const int slot = lay_.classAt(place);
              if (!inMask(mask, slot)) continue;
              const float radius = cfg.reach * (place == kPlaceLeftChest ? kChestPocket : kHipPocket);
              const float d = distance(hand[h], sockets[size_t(slot)]) / radius;
              if (d <= nearest) { nearest = d; ins = slot; }
            }
          }
        }
        if (ins < 0 && !backDead) {  // H:1705-1708 an owned socket that is not grabbable now: a dead zone (masked)
          const uint32_t ownedNow = in.owned & ~mask;
          for (int k = 0; k < kSockets && !backDead; ++k)
            if ((ownedNow >> unsigned(k) & 1u) && zoneDistance(k, hand[h]) <= enterRadiusOf(k)) backDead = true;
        }
        // Only arm a fresh draw after a continuous open-hand reach.
        // A fist passing through a pocket cannot arm it mid-swing.
        if (cfg.closeDraw && !(hold == int(h) && current == ins) && ins >= 0) {
          auto& d = draw_[h];
          if (d.socket != ins || in.triggers[h] >= .5f) d = {};
          if (in.grips[h] <= kGripOpen && in.triggers[h] < .5f) {
            if (!d.start) d = {ins, in.now, false};
            // (behind the back an open hand is a reach at once)
            if (in.now >= d.start && (in.now - d.start >= 120000000ull || (backClass(ins) && !cfg.backLast && !backByHead_[h])))
              d.ready = true;
          } else if (!d.ready) {
            d = {};
          }
          if (!d.ready && backEarly(h, in, ins, cfg)) d = {ins, in.now, true};
          if (!d.ready) ins = -1;
        } else draw_[h] = {};
        if (ins >= 0 && ins != was && (!latched_[h] || in.grips[h] <= kGripOpen)) {  // H:1717-1720 zone tick
          pulse(int(h), beltZone(ins) ? kBelt : cfg.closeDraw && backClass(ins) ? kBackTick : kEnter);
          ++st.zoneEnters;
        }
      }
      if (!valid[h] || atHeldGun) draw_[h] = {};
      inside[h] = ins;
      if (support == int(h) && (!twoHand_ || hold < 0 || hold == int(h) || !heldTwoHanded || !valid[h])) setSupport(-1);
      // P3 (H:1734-1748): the catch zone of an empty hand (air: a sphere around the pistol extrapolated <= 60 ms; ground:
      // a cylinder above it); the throwing hand only after the grace. A magnet tick once per approach.
      bool catchZone = false, catchEnter = false;
      if (tgOk && valid[h] && hold != int(h) && support != int(h)) {
        namespace T = gta4_vr_toss;
        V3 pos = in.tossPos;
        bool near = false;
        if (in.tossState == T::StateFlying) {
          const uint64_t age = std::min<uint64_t>(in.now > in.tossNs ? in.now - in.tossNs : 0, 60'000'000ull);
          pos = add(pos, mul(in.tossVel, float(double(age) * 1e-9)));
          const float d = distance(hand[h], pos);
          catchZone = d <= T::kConfig.catchRadius;
          near = d <= T::kConfig.magnetRadius;
        } else {
          const float dx = hand[h][0] - pos[0], dz = hand[h][2] - pos[2], dy = hand[h][1] - pos[1],
                      r = std::sqrt(dx * dx + dz * dz);
          catchZone = r <= T::kConfig.groundRadius && dy >= -.10f && dy <= T::kConfig.groundHeight;
          near = r <= T::kConfig.magnetRadius && dy >= -.20f && dy <= T::kConfig.groundHeight + .20f;
        }
        if (int(h) == in.tossHand && in.tossThrowNs && in.now >= in.tossThrowNs &&
            in.now - in.tossThrowNs < T::kConfig.graceNs) {
          catchZone = false;
          near = false;
        }
        catchEnter = catchZone && !catchInside_[h];
        catchInside_[h] = catchZone;
        if (near && !magnetNear_[h]) {
          magnetNear_[h] = true;
          pulse(int(h), kMagnet);
          ++st.magnetTicks;
        } else if (!near) {
          magnetNear_[h] = false;
        }
      } else {
        catchInside_[h] = false;
        magnetNear_[h] = false;
      }
      if (!valid[h]) {
        latched_[h] = true;
        preMasked_[h] = false;
        continue;
      }
      if (g <= kGripOpen) {
        earlyNs_[h] = 0;
        if (ins >= 0 && backClass(ins)) backLeft_[h] = {ins, in.now};
        if (!deferHoldRelease(h, in, cfg, eng, in.now)) release(h, in, cfg, eng, current, allowed, in.now);
        continue;
      }
      gripClosed(h);
      // P3 H:1767: a hand already closed when the flying pistol arrives catches it (no other capture holds it)
      if (catchEnter && in.tossState == gta4_vr_toss::StateFlying && gta4_vr_toss::kConfig.closedCatch && latched_[h] &&
          !captured_[h] && g >= kGripClose) {
        postCatch(h, in, true, cfg, in.now);
        continue;
      }
      // H:1771-1774 the menu was used while this hand kept holding the weapon: adopt the press again
      if (menuResume && awaitFirstGrip_ && hold == int(h) && ours && cfg.grip == GripMode::Hold && captured_[h] &&
          g >= kGripClose) {
        pressSequence_[h] = holdSeq;
        awaitFirstGrip_ = false;
        ++st.resumes;
        ++st.menuResumes;
      }
      // The squeeze and the reach behind the back need not coincide: one just before the hand arrived draws now, one just
      // after it left draws the gun it left.
      if (cfg.closeDraw && !cfg.backLast && hold < 0 && !backDead && !catchZone) {
        if (earlyNs_[h] && latched_[h] && !captured_[h] && ins >= 0 && backClass(ins) && g >= kGripClose) {
          earlyNs_[h] = 0;
          captured_[h] = true;
          ++st.backEarly;
          socketDraw(h, ins, cfg, in.now);
          continue;
        }
        if (ins >= 0 && backClass(ins)) {
          backLeft_[h] = {ins, in.now};
        } else if (ins < 0 && !latched_[h] && g >= kGripClose && in.triggers[h] < .5f && inMask(mask, backLeft_[h].socket) &&
                   in.now - backLeft_[h].ns <= kBackLateNs) {
          ins = backLeft_[h].socket;
          ++st.backLate;
        }
      }
      preMasked_[h] = !latched_[h] && (ins >= 0 || backDead || nearForegrip || nearLongGun || transferFrom >= 0 || catchZone);
      if (latched_[h] || g < kGripClose) continue;
      latched_[h] = true;  // fresh press
      preMasked_[h] = false;
      if (zoneYields) ++st.socketYields;
      if (catchZone) {  // P3 H:1804: the catch wins over sockets / foregrip / transfer
        postCatch(h, in, false, cfg, in.now);
        continue;
      }
      if (backDead) {  // H:1814-1816
        captured_[h] = true;
        pressSequence_[h] = 0;
        ++st.backMasked;
        note(EvRefuse, backZone_[h], int(h), "BACK_EMPTY", in.now);
        pulse(int(h), kRefuse);
        continue;
      }
      // A squeeze with the index trigger already down is a fist, not a
      // draw. Latch the press above so it cannot draw later in the swing.
      if (cfg.closeDraw && ins >= 0 && hold < 0 && in.triggers[h] >= .5f) continue;
      if (ins >= 0) {  // H:1832-1855
        captured_[h] = true;
        if (hold == int(h) && ins == current) {  // the weapon's own socket: holster it
          if (post(OpPutAway, current, h, PutAwaySlot, in.now)) ++st.putAwayPresses;
          if (cfg.backLast && backClass(current) && atBack_[h]) backNext_[h] = true;  // vr-fixw item 2 (TOGGLE)
          pressSequence_[h] = 0;
          note(EvRelease, current, int(h), "SOCKET_PRESS", in.now);
        } else if (h == 0 && !cfg.leftHand) {  // ours (P1): the left hand does not hold the engine weapon yet
          pressSequence_[h] = 0;
          ++st.leftRefused;
          note(EvRefuse, ins, int(h), "LEFT_HAND_OFF", in.now);
          pulse(int(h), kRefuse);
        } else {
          socketDraw(h, ins, cfg, in.now);
        }
        if (hold == int(h)) awaitFirstGrip_ = false;
      } else if (nearForegrip && support < 0) {  // H:1856-1857
        captured_[h] = true;
        setSupport(int(h));
        ++st.supports;
        note(EvGrab, current, int(h), "FOREGRIP", in.now);
      } else if (transferFrom >= 0) {  // H:1858-1867
        captured_[h] = true;
        uint32_t seq = 0;
        if ((seq = post(OpTransfer, current, h, 0, in.now, transferFrom))) {
          ++st.transfers;
          pressSequence_[h] = cfg.grip == GripMode::Hold ? seq : 0;
          note(EvGrab, current, int(h), "TRANSFER", in.now);
          if (hold == transferFrom) awaitFirstGrip_ = false;
        }
      } else if (awaitFirstGrip_ && hold == int(h) && ours && cfg.grip == GripMode::Hold) {  // H:1872-1875
        captured_[h] = true;
        pressSequence_[h] = holdSeq;
        awaitFirstGrip_ = false;
        ++st.resumes;
        if (gameDrawAwait_) gameDrawAwait_ = false;
        note(EvAdopt, current, int(h), "SQUEEZE", in.now);
      } else if (nearLongGun) {  // H:1883-1885 the free hand at a held long gun (missed the barrel): masked
        captured_[h] = true;
        pressSequence_[h] = 0;
        note(EvRefuse, current, int(h), "FREE_HAND_MASKED", in.now);
      } else {  // H:1888-1893 a native press (GTA IV: the glue masks every on-foot grip anyway)
        ++st.nativePresses;
        earlyNs_[h] = in.triggers[h] < .5f ? in.now : 0;
        note(EvGrab, -1, int(h), "FREE_PRESS", in.now);
      }
    }
    if (hold < 0 || !ours) awaitFirstGrip_ = false;
    lastNs_ = in.now;
  }

  // P2 / P4 switches (glue: the DUAL WIELD / TWO HAND AIM rows)
  void setTransfer(bool on, float radius = .12f) {
    transfer_ = on;
    transferRadius_ = radius;
  }
  void setTwoHand(bool on) { twoHand_ = on; }
  // False = RDR1's order (a socket under a free hand at the held long gun draws; test / A-B only)
  void setBarrelWins(bool on) { barrelWins_ = on; }

  // H:1984 / VrHolsters aim forward of a grip pose: the Touch aim ray in the grip frame (gta4_vr_arm_ik.h DefaultAimInGrip
  // (0, -.7071, -.7071), the controller's pointing direction).
  static V3 aimForward(const Pose& g) { return detail::rotate(g.q, {0.f, -.70710678f, -.70710678f}); }
  static constexpr float kTransferAhead = .06f;  // H:401

 private:
  struct DrawArm { int socket = -1; uint64_t start = 0; bool ready = false; };
  std::array<DrawArm, 2> draw_{};
  std::array<bool, 2> latched_{{true, true}}, captured_{}, preMasked_{};
  std::array<uint32_t, 2> pressSequence_{};
  bool awaitFirstGrip_ = false, menuSuspended_ = false, epochSet_ = false, catching_ = false;
  bool gameDrawAwait_ = false;
  uint32_t adoptGeneration_ = 0, seq_ = 0, epoch_ = 0;
  uint64_t lastNs_ = 0, menuNs_ = 0;
  float headYaw_ = 0.f;
  V3 neck_{};
  Layout lay_;  // the layout in force this frame (updateBody)
  std::array<V3, kPlaces> places_{};
  static bool inMask(uint32_t mask, int k) { return k >= 0 && (mask >> unsigned(k) & 1u); }
  std::array<int, 2> backZone_{{-1, -1}};
  std::array<bool, 2> backByHead_{};  // the back zone counts only for the way the head looks
  // vr-fixw item 2 BACK LAST: the last long gun held (-1 none), the hand at the back this frame, the flip armed
  int lastLong_ = -1;
  std::array<bool, 2> atBack_{}, backNext_{};
  bool backCore(unsigned h, const Config& cfg, int current) const {
    return (cfg.backLast || cfg.closeDraw) && backClass(current) && atBack_[h] && inside[h] == current;
  }
  std::array<bool, 2> releaseHeld_{}, wantHolster_{};
  std::array<uint64_t, 2> releaseFreeNs_{}, holsterNextNs_{}, openSinceNs_{};
  std::array<uint32_t, 2> holsterAttempts_{};
  // P3 THROW WEAPON (H:803-806)
  std::array<gta4_vr_throw::rdr1::ReleaseEstimator, 2> est_{};
  // The XR-rate tape (VrThrow.h:271-320; fed by the glue from the XR thread's hand samples) and the last poses of both
  // sources for the DROP velocity (VrSpin.h:741-749)
  std::array<gta4_vr_throw::rdr1::ReleaseEstimator, 2> tape_{};
  std::array<uint64_t, 2> tapeLastNs_{};
  struct Recent {
    std::array<uint64_t, 8> ns{};
    std::array<V3, 8> p{};
    std::array<Q, 8> q{};
    unsigned n = 0, next = 0;
    void add(uint64_t t, V3 pp, Q qq) {
      if (n && t <= ns[(next + 7) % 8]) return;
      ns[next] = t;
      p[next] = pp;
      q[next] = qq;
      next = (next + 1) % 8;
      if (n < 8) ++n;
    }
  };
  std::array<Recent, 2> recent_{}, tapeRecent_{};
  bool tapeFresh(unsigned h, uint64_t now) const {  // T:318 fromTape: >= 3 samples, the newest within tapeMaxAgeNs (60 ms)
    return tape_[h].count() >= 3 && tapeLastNs_[h] && tapeLastNs_[h] + 60'000'000ull >= now && tapeLastNs_[h] <= now + 5'000'000ull;
  }
  // VrSpin.h:741-749: v / w over the newest sample and the oldest one within 40 ms before it (none = 0)
  static void dropVelocity(const Recent& r, V3* v, V3* w) {
    *v = {};
    *w = {};
    if (r.n < 2) return;
    const unsigned k = (r.next + 7) % 8;
    for (unsigned j = r.n; j-- > 1;) {  // oldest first
      const unsigned i = (r.next + 8 - 1 - j) % 8;
      if (r.ns[i] < r.ns[k] && r.ns[i] + 40'000'000ull >= r.ns[k]) {
        const float dt = float(double(r.ns[k] - r.ns[i]) * 1e-9);
        if (dt > 1e-3f) {
          *v = detail::mul(detail::sub(r.p[k], r.p[i]), 1.f / dt);
          *w = detail::mul(RotVec(r.q[i], r.q[k]), 1.f / dt);
        }
        break;
      }
    }
    if (!detail::finite(*v)) *v = {};
    if (!detail::finite(*w)) *w = {};
  }
  // VrSpin.h:116-122 sm::rotvec: the rotation vector (LOCAL) of b * conj(a)
  static V3 RotVec(const Q& a, const Q& b) {
    Q d{b[3] * -a[0] + b[0] * a[3] + b[1] * -a[2] - b[2] * -a[1], b[3] * -a[1] - b[0] * -a[2] + b[1] * a[3] + b[2] * -a[0],
        b[3] * -a[2] + b[0] * -a[1] - b[1] * -a[0] + b[2] * a[3], b[3] * a[3] - b[0] * -a[0] - b[1] * -a[1] - b[2] * -a[2]};
    if (d[3] < 0)
      for (float& x : d) x = -x;
    const float sh = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    return sh > 1e-9f ? detail::mul(V3{d[0], d[1], d[2]}, 2.f * std::atan2(sh, d[3]) / sh) : V3{0, 0, 0};
  }
  std::array<bool, 2> trigDown_{}, catchInside_{}, magnetNear_{};
  std::array<uint64_t, 2> trigEdgeNs_{};
  static constexpr Buzz kMagnet{.12f, 10'000};  // H:1746 the magnet tick
  // H:807-810 noteThrowInput (the game-rate grip history: RDR1's est_; holding-trigger press edges)
  void noteThrowInput(const FrameIn& in) {
    for (unsigned h = 0; h < 2; ++h) {
      if (in.grip[h].ok && detail::finite(in.grip[h].p)) {
        est_[h].add(in.now, in.grip[h].p, in.grip[h].q);
        recent_[h].add(in.now, in.grip[h].p, in.grip[h].q);
      }
      const bool down = in.triggers[h] >= (trigDown_[h] ? .45f : .55f);
      if (down && !trigDown_[h]) trigEdgeNs_[h] = in.now;
      trigDown_[h] = down;
    }
  }
  uint32_t guard(TossGuard g) {
    ++st.guards[size_t(g)];
    return 0;
  }
  // H:813-852 tryThrow (the guards GTA IV has: no phantom / cylinder / reload / vehicle seat / spin). 0 = a holster.
  uint32_t tryThrow(unsigned h, const FrameIn& in, const Config& cfg, const Engine& eng, int current, bool allowed,
                    uint64_t now) {
    namespace T = gta4_vr_toss;
    // T:315-317 / H:816-817: the XR-rate tape when fresh, else the game-rate history
    const bool tape = tapeFresh(h, now);
    ++(tape ? st.tapeUsed : st.tapeFallback);
    const auto e = (tape ? tape_[h] : est_[h])
                       .estimate(T::kConfig.windowNs, std::fmax(.8f * T::kConfig.minSpeed, .5f), T::kConfig.releaseWindowNs);
    st.lastPeak = e.speedPeak;
    st.lastRelease = e.speedRelease;
    if (e.glitch) return guard(GuardGlitch);
    if (!e.valid || e.speedPeak < T::kConfig.minSpeed || e.speedRelease < T::kConfig.releaseSpeed) return guard(GuardSlow);
    if (current >= 0 && current < kSockets && inside[h] == current && in.grip[h].ok &&
        detail::distance(in.grip[h].p, sockets[size_t(current)]) <= T::kSocketGuardRadius)
      return guard(GuardSocket);
    if (backCore(h, cfg, current)) return guard(GuardSocket);  // vr-fixw item 2: anywhere at the back holsters a long gun
    if (e.v[1] < -T::kConfig.downDot * detail::length(e.v)) return guard(GuardDown);
    if (!cfg.toss) return guard(GuardMenu);
    if (cfg.grip != GripMode::Hold) return guard(GuardNotHold);
    if (!allowed) return guard(GuardNotAllowed);
    if (eng.tossSocket >= 0) return guard(GuardBusy);
    if (!Throwable(current, cfg.throwAll)) return guard(GuardNotThrowable);
    if (in.triggers[h] > kReleaseTriggerGuard ||
        (trigEdgeNs_[h] && now >= trigEdgeNs_[h] && now - trigEdgeNs_[h] < T::kTriggerEdgeNs))
      return guard(GuardTrigger);
    if (in.lastShotNs && now >= in.lastShotNs && now - in.lastShotNs < T::kRecentShotNs) return guard(GuardRecentShot);
    const uint32_t seq = post(OpThrow, current, h, 0, now);
    if (!seq) return 0;
    tossRelease = TossRelease{};
    tossRelease.seq = seq;
    tossRelease.hand = int(h);
    tossRelease.v = e.v;
    tossRelease.w = e.w;
    tossRelease.speedPeak = e.speedPeak;
    tossRelease.speedRelease = e.speedRelease;
    tossRelease.samples = e.samples;
    tossRelease.redirected = e.redirected;
    ++st.throwsPosted;
    return seq;
  }
  // VrSpin.h:657-668 (the gates of a SIDEARM opening, GUN SPIN OFF) + :733-755 openFall's DROP: the hand's velocity over
  // the last 40 ms (the tape when fresh, else the game-rate poses), posted as OpThrow (the engine side flies it). 0 = the
  // holster (not a sidearm, the own holster core 0.26 m, a refused context, THROW WEAPON off, a flight already up).
  uint32_t tryDrop(unsigned h, const FrameIn& in, const Config& cfg, const Engine& eng, int current, bool allowed,
                   uint64_t now) {
    namespace T = gta4_vr_toss;
    if (!Throwable(current, cfg.throwAll) || cfg.grip != GripMode::Hold) return 0;
    if (current >= 0 && current < kSockets && inside[h] == current && in.grip[h].ok &&
        detail::distance(in.grip[h].p, sockets[size_t(current)]) <= T::kSocketGuardRadius) {  // Spin zoneRadius .26
      ++st.dropsZone;
      return 0;
    }
    if (backCore(h, cfg, current)) {  // vr-fixw item 2: BACK LAST - a long gun released at the back is holstered
      ++st.dropsZone;
      return 0;
    }
    if (!allowed || !cfg.toss || eng.tossSocket >= 0) return 0;
    V3 v, w;
    dropVelocity(tapeFresh(h, now) ? tapeRecent_[h] : recent_[h], &v, &w);
    const uint32_t seq = post(OpThrow, current, h, 0, now);
    if (!seq) return 0;
    tossRelease = TossRelease{};
    tossRelease.seq = seq;
    tossRelease.hand = int(h);
    tossRelease.drop = true;
    tossRelease.v = v;
    tossRelease.w = w;
    tossRelease.speedPeak = tossRelease.speedRelease = detail::length(v);
    tossRelease.samples = 1;
    ++st.drops;
    return seq;
  }
  // H:897-902 postCatch (kind: 0 air, 1 a closed hand, 2 ground)
  void postCatch(unsigned h, const FrameIn& in, bool closed, const Config& cfg, uint64_t now) {
    captured_[h] = true;
    latched_[h] = true;
    preMasked_[h] = false;
    catchInside_[h] = false;
    const int kind = closed ? 1 : (in.tossState == gta4_vr_toss::StateResting ? 2 : 0);
    const uint32_t seq = post(OpCatch, in.tossSocket, h, kind, now, int(in.tossGeneration & 0x7fffffffu));
    if (seq) {
      pressSequence_[h] = cfg.grip == GripMode::Hold ? seq : 0;
      ++st.catchesPosted;
      if (closed) ++st.catchesClosed;
      note(EvGrab, in.tossSocket, int(h), "CATCH", now);
    }
  }
  bool transfer_ = false, twoHand_ = false, barrelWins_ = true;
  float transferRadius_ = .12f;

  uint32_t post(Op op, int socket, unsigned hand, int reason, uint64_t now, int from = -1) {
    (void)now;
    if (ncmd >= int(cmds.size())) return 0;
    Command& c = cmds[size_t(ncmd++)];
    c.op = op;
    c.socket = socket;
    c.hand = int(hand);
    c.reason = reason;
    c.from = from;
    if (++seq_ & kGameDrawSequenceFlag) seq_ = 1;
    c.sequence = seq_;
    return c.sequence;
  }
  void setSupport(int h) { support = h; }
  void gripClosed(unsigned h) {
    releaseHeld_[h] = false;
    releaseFreeNs_[h] = 0;
  }
  // H:669-671
  void startAwait(const Engine& eng, const Config& cfg) {
    if (eng.hold.ours && eng.hold.hand >= 0 && cfg.grip == GripMode::Hold) {
      awaitFirstGrip_ = true;
      pressSequence_ = {};
    }
  }
  // H:687-694
  void suspend(uint64_t now, bool keepCaptures, const Engine& eng, const Config& cfg, bool await = true) {
    (void)now;
    latched_ = {true, true};
    inside = {-1, -1};
    preMasked_ = {};
    setSupport(-1);
    if (!keepCaptures) captured_ = {};
    if (await) startAwait(eng, cfg);
    suspended = true;
    ++st.suspended;
  }
  // H:700-733 (fixed sockets only) + the layout: sockets[class] = the position of its place; a class at no place is far
  // away (no distance test ever finds it) - except while a hand holds it: then its holster is the EMPTY place that fits
  // it nearest to that hand; with none empty (HOLD), the fitting place that hand is at, whatever hangs there. Put away
  // there it is back in the inventory.
  void updateBody(const FrameIn& in, const Config& cfg, int hold) {
    using namespace detail;
    const V3 f = rotate(in.head.q, {0, 0, -1});
    if (f[0] * f[0] + f[2] * f[2] > .04f) headYaw_ = yawOf(f);
    const float dt = lastNs_ && in.now > lastNs_ ? std::fmin(float(in.now - lastNs_) * 1e-9f, .1f) : 0.f;
    if (!bodyValid) {
      bodyYaw = headYaw_;
      bodyValid = true;
      catching_ = false;
    } else {
      float target = headYaw_;
      bool moving = false;
      const float x = in.stick[0], y = in.stick[1];
      if (x * x + y * y > kStickDeadZone * kStickDeadZone) {
        const float a = std::atan2(x, y);
        if (std::fabs(a) <= kMoveYawWindow) {
          target = wrap(headYaw_ - a);
          moving = true;
        }
      }
      const float diff = wrap(target - bodyYaw), step = kYawCatchUp * dt;
      if (moving) catching_ = true;
      else if (!catching_ && std::fabs(diff) > kYawDeadZone) catching_ = true;
      if (catching_) {
        bodyYaw = wrap(bodyYaw + std::fmax(-step, std::fmin(step, diff)));
        if (!moving && std::fabs(wrap(target - bodyYaw)) < kYawSettle) catching_ = false;
      }
    }
    const V3 neck = add(in.head.p, rotate(in.head.q, {0, -kNeckDown, kNeckBack}));
    neck_ = neck;
    for (int k = 0; k < kPlaces; ++k) {
      const auto& s = kPlaceSpecs[size_t(k)];
      places_[size_t(k)] = add(neck, yawRotate(bodyYaw, {s.right, s.up + kNeckDown, -(s.forward + kNeckBack)}));
    }
    lay_ = cfg.layout;
    if (in.current >= 0 && in.current < kSockets && lay_.placeOf(in.current) < 0 && hold >= 0 && hold <= 1 &&
        in.grip[hold].ok) {
      const auto home = [&](bool empty) {
        int best = -1;
        float d = empty ? 1e9f : kNearRadius;
        for (int p = 0; p < kPlaces; ++p) {
          const float to = distance(in.grip[hold].p, places_[size_t(p)]);
          if (Fits(in.current, p) && (lay_.classAt(p) < 0) == empty && to < d) d = to, best = p;
        }
        return best;
      };
      int p = home(true);
      if (p < 0 && cfg.grip == GripMode::Hold) p = home(false);
      if (p >= 0) lay_.at[size_t(p)] = in.current;
    }
    for (int k = 0; k < kSockets; ++k) {
      const int p = lay_.placeOf(k);
      sockets[size_t(k)] = p >= 0 ? places_[size_t(p)] : V3{0.f, -1000.f, 0.f};
    }
  }
  bool beltZone(int k) const {  // class k hangs in a belt zone
    const int p = lay_.placeOf(k);
    return p >= 0 && (kBeltZones >> unsigned(p) & 1u);
  }
  float enterRadiusOf(int k) const { return beltZone(k) ? kBeltFixedGrab : kGrabRadius; }
  float exitRadiusOf(int k) const { return beltZone(k) ? kBeltFixedLeave : kLeaveRadius; }
  float zoneDistance(int k, const V3& hand) const {
    V3 d = detail::sub(hand, sockets[size_t(k)]);
    if (beltZone(k)) d[1] *= kBeltVertical;
    return detail::length(d);
  }
  // The last valid pose of a hand behind the neck, relative to the body, while its tracking is lost there.
  struct BackPose {
    uint64_t ns = 0;
    V3 p{};
    Q q{0, 0, 0, 1};
  };
  std::array<BackPose, 2> backPose_{};
  struct BackLeft {
    int socket = -1;
    uint64_t ns = 0;
  };
  std::array<BackLeft, 2> backLeft_{};
  std::array<uint64_t, 2> earlyNs_{};  // a free squeeze that may still arrive at the back
  void keepBackPose(FrameIn& in) {
    using namespace detail;
    if (!in.head.ok || !bodyValid || in.epoch != epoch_) {
      backPose_ = {};
      return;
    }
    const V3 neck = add(in.head.p, rotate(in.head.q, {0, -kNeckDown, kNeckBack}));
    for (unsigned h = 0; h < 2; ++h) {
      BackPose& b = backPose_[h];
      if (in.grip[h].ok && finite(in.grip[h].p)) {
        const V3 r = yawRotate(-bodyYaw, sub(in.grip[h].p, neck));
        const bool back = -r[2] <= .10f && r[1] >= kBackLow && r[1] <= kBackHigh && std::fabs(r[0]) <= kBackSide;
        b = back ? BackPose{in.now, r, in.grip[h].q} : BackPose{};
      } else if (b.ns && in.now >= b.ns && in.now - b.ns <= kBackLostNs) {
        in.grip[h].ok = true;
        in.grip[h].p = add(neck, yawRotate(bodyYaw, b.p));
        in.grip[h].q = b.q;
        ++st.backKept;
      }
    }
  }
  bool backEarly(unsigned h, const FrameIn& in, int ins, const Config& cfg) const {
    return !cfg.backLast && backClass(ins) && earlyNs_[h] && in.triggers[h] < .5f && in.now - earlyNs_[h] <= kBackEarlyNs;
  }
  // The back PLACE with a gun that a hand at p reaches, or -1; ownBack: a gun of the back in this hand fits anywhere there.
  int backLineOf(unsigned h, const V3& p, uint32_t mask, float reach, bool ownBack) {
    using namespace detail;
    const int was = backZone_[h];
    const float m = was >= 0 ? kBackMargin : 0.f, grow = std::fmax(reach, 1.f);
    const V3 r = sub(p, neck_);
    const auto in_yaw = [&](float yaw, float limF, float side) {
      const float x = dot(r, yawRotate(yaw, {1, 0, 0})), f = dot(r, yawRotate(yaw, {0, 0, -1}));
      return f <= limF + .12f * (grow - 1.f) && std::fabs(x) <= side * grow + m;
    };
    // (the body may have turned with the head or not: by the head's yaw, but never clearly in front of the body)
    const bool height = r[1] >= kBackLow * grow - m && r[1] <= kBackHigh + m,
               by_body = in_yaw(bodyYaw, was >= 0 ? kBackLeaveF : kBackEnterF, kBackSide),
               by_head = in_yaw(headYaw_, was >= 0 ? kBackLeaveF : kBackHeadF, kBackHeadSide) &&
                         dot(r, yawRotate(bodyYaw, {0, 0, -1})) <= .05f;
    const bool region = height && (by_body || by_head);
    backByHead_[h] = region && !by_body;
    int z = -1;
    if (region) {
      const float x = dot(r, yawRotate(bodyYaw, {1, 0, 0}));
      const int own = h == 1 ? kPlaceRightBack : kPlaceLeftBack;
      float best = 1e9f;
      for (int place : {kPlaceRightBack, kPlaceLeftBack}) {
        float d = std::fabs(x - (place == kPlaceRightBack ? kBackLineX : -kBackLineX));
        if (place == own) d -= kBackPrefer;
        if (place == was) d -= kBackPrefer;
        if (d < best) {
          best = d;
          z = place;
        }
      }
      if (!inMask(mask, lay_.classAt(z))) {
        z = z == kPlaceRightBack ? kPlaceLeftBack : kPlaceRightBack;
        if (!inMask(mask, lay_.classAt(z)) || (z != own && !ownBack && std::fabs(x) > kBackSpine + (z == was ? kBackMargin : 0.f))) z = -1;
      }
    }
    backZone_[h] = z;
    return z;
  }
  // H:749-761: the back PLACE by side, or -1.
  int backZoneOf(unsigned h, const V3& p) {
    using namespace detail;
    const int was = backZone_[h];
    bool region = false;
    for (int k : {kPlaceRightBack, kPlaceLeftBack})
      if (!region) region = distance(p, places_[size_t(k)]) <= (was >= 0 ? kLeaveRadius : kGrabRadius);
    const V3 r = sub(p, neck_);
    const float x = dot(r, yawRotate(bodyYaw, {1, 0, 0})), f = dot(r, yawRotate(bodyYaw, {0, 0, -1})), y = r[1];
    if (!region) region = f <= (was >= 0 ? 0.f : -.03f) && y >= (was >= 0 ? -.24f : -.20f) && y <= .45f && std::fabs(x) <= .40f;
    int z = -1;
    if (region) z = std::fabs(x) < .03f && was >= 0 ? was : x > 0.f ? kPlaceRightBack : kPlaceLeftBack;  // no flicker at the spine
    backZone_[h] = z;
    return z;
  }
  // H:635-653
  bool deferHoldRelease(unsigned h, const FrameIn& in, const Config& cfg, const Engine& eng, uint64_t now) {
    const bool engineHold = eng.hold.hand == int(h) && eng.hold.ours && pressSequence_[h] == eng.hold.sequence;
    if (cfg.grip != GripMode::Hold || !captured_[h] || !pressSequence_[h] || !engineHold) {
      releaseHeld_[h] = false;
      return false;
    }
    if (in.triggers[h] > kReleaseTriggerGuard) {
      releaseHeld_[h] = true;
      releaseFreeNs_[h] = 0;
      return true;
    }
    if (releaseHeld_[h]) {
      if (!releaseFreeNs_[h]) releaseFreeNs_[h] = now;
      if (now - releaseFreeNs_[h] < kReleaseSettleNs) return true;
      releaseHeld_[h] = false;
      ++st.releaseDeferred;
    }
    return false;
  }
  // H:763-802
  void release(unsigned h, const FrameIn& in, const Config& cfg, const Engine& eng, int current, bool allowed,
               uint64_t now) {
    latched_[h] = false;
    preMasked_[h] = false;
    if (captured_[h]) {
      captured_[h] = false;
      if (cfg.grip == GripMode::Hold && pressSequence_[h] && pressSequence_[h] == eng.hold.sequence && eng.hold.ours &&
          eng.hold.hand == int(h)) {
        // throwAll: the other hand still holds the weapon (the foregrip, squeezed) - it stays in THAT hand: an
        // OpTransfer, no throw, no holster; the other hand's later release is the last one (it throws).
        const unsigned o = 1u - h;
        if (current != kHeavy && cfg.throwAll && support == int(o) && captured_[o] && in.grips[o] >= kGripClose) {
          if (const uint32_t seq = post(OpTransfer, current, o, 0, now, int(h))) {
            setSupport(-1);
            pressSequence_[o] = seq;
            latched_[o] = true;
            ++st.handoffs;
            ++st.transfers;
            note(EvGrab, current, int(o), "HANDOFF", now);
            pressSequence_[h] = 0;
            return;
          }
        }
        // P3 (H:786-796): a fast release posts OpThrow first; the holster intent stays (RDR1 waits for the OpThrow
        // acknowledgement; ours executes it in this frame: launched = the hold left this hand, the intent ends next frame;
        // refused = the plain put-away next frame, so the pistol never stays in an open hand)
        uint32_t seq = tryThrow(h, in, cfg, eng, current, allowed, now);
        // (VrSpin.h:10-16, :657-668, :733-755 with GUN SPIN OFF, RDR1's default VrSettings.h:153): a SIDEARM released
        // away from its own holster core FALLS - a toss when fast (above), else a DROP at the hand - never vanishes
        bool dropped = false;
        if (!seq) {
          seq = tryDrop(h, in, cfg, eng, current, allowed, now);
          dropped = seq != 0;
        }
        note(EvRelease, current, int(h), dropped ? "DROP" : seq ? "THROW" : "GRIP_OPEN", now);
        // vr-fixw item 2: a long gun holstered by opening the hand at the back arms the flip (next squeeze there = next)
        if (!seq && cfg.backLast && backClass(current) && atBack_[h]) {
          backNext_[h] = true;
          ++st.backHolsters;
        }
        beginHolster(h);
        if (seq) ++st.holdReleases;
        else serviceHolster(h, 0.f, cfg, eng, current, allowed, now);
      }
      pressSequence_[h] = 0;
    }
    if (support == int(h)) setSupport(-1);
    (void)in;
  }
  void beginHolster(unsigned h) {
    if (wantHolster_[h]) return;
    wantHolster_[h] = true;
    holsterNextNs_[h] = 0;
    holsterAttempts_[h] = 0;
    ++st.holsterIntents;
  }
  // H:1004-1058 (no throw / spin / reins / keep-gun parts)
  void serviceHolster(unsigned h, float grip, const Config& cfg, const Engine& eng, int current, bool allowed,
                      uint64_t now) {
    if (!wantHolster_[h]) return;
    if (cfg.grip != GripMode::Hold || eng.hold.hand != int(h) || !eng.hold.ours) {
      wantHolster_[h] = false;
      if (holsterAttempts_[h]) ++st.holsterDone;
      else ++st.holsterVoid;
      return;
    }
    if (grip >= kGripClose) {  // squeezed again before the weapon left: keep it
      wantHolster_[h] = false;
      captured_[h] = true;
      latched_[h] = true;
      preMasked_[h] = false;
      pressSequence_[h] = eng.hold.sequence;
      awaitFirstGrip_ = false;
      note(EvAdopt, current, int(h), "RESQUEEZE", now);
      ++st.holsterCancelled;
      return;
    }
    if (!allowed) {
      ++st.holsterWait;
      return;
    }
    if (holsterNextNs_[h] && now < holsterNextNs_[h]) return;
    if (!post(OpPutAway, current, h, PutAwayHoldRelease, now)) {
      holsterNextNs_[h] = now + 50'000'000ull;
      return;
    }
    if (holsterAttempts_[h]) ++st.holsterRetries;
    else ++st.holdReleases;
    ++holsterAttempts_[h];
    holsterNextNs_[h] = now + kHolsterRetryNs;
  }
  // H:1060-1075
  void openHandCheck(unsigned h, const FrameIn& in, const Config& cfg, const Engine& eng, uint64_t now) {
    if (!awaitFirstGrip_ || wantHolster_[h] || cfg.grip != GripMode::Hold || eng.hold.hand != int(h) || !eng.hold.ours ||
        in.grips[h] > kGripOpen || in.triggers[h] > kReleaseTriggerGuard) {
      openSinceNs_[h] = 0;
      return;
    }
    const uint64_t settle = gameDrawAwait_ ? kGameDrawOpenNs : kOpenHandSettleNs;
    if (!openSinceNs_[h]) {
      openSinceNs_[h] = now ? now : 1;
      return;
    }
    if (now - openSinceNs_[h] < settle) return;
    note(EvRelease, in.current, int(h), gameDrawAwait_ ? "GAME_DRAW_OPEN" : "OPEN_HAND", now);
    openSinceNs_[h] = 0;
    awaitFirstGrip_ = false;
    ++st.openHandHolsters;
    gameDrawAwait_ = false;
    beginHolster(h);
  }
  // H:1077-1097
  void adoptGameDraw(const FrameIn& in, const Config& cfg, const Engine& eng) {
    const Hold& H = eng.hold;
    if (H.generation == adoptGeneration_) return;
    adoptGeneration_ = H.generation;
    gameDrawAwait_ = false;
    const uint32_t seq = H.sequence;
    if (H.hand >= 0 && H.hand <= 1 && seq && !(seq & kGameDrawSequenceFlag) && H.ours && cfg.grip == GripMode::Hold &&
        pressSequence_[unsigned(H.hand)] != seq && !wantHolster_[unsigned(H.hand)]) {
      awaitFirstGrip_ = true;  // a hold of ours whose press this hand no longer has
      openSinceNs_[unsigned(H.hand)] = 0;
      note(EvAdopt, in.current, H.hand, "PRESS_MISMATCH", in.now);
      return;
    }
    if (H.hand < 0 || H.hand > 1 || !(seq & kGameDrawSequenceFlag) || !H.ours || cfg.grip != GripMode::Hold) return;
    const unsigned h = unsigned(H.hand);
    if (in.grips[h] >= kGripClose && in.grip[h].ok) {
      captured_[h] = true;
      latched_[h] = true;
      preMasked_[h] = false;
      pressSequence_[h] = seq;
      awaitFirstGrip_ = false;
      ++st.adoptClosed;
      note(EvAdopt, in.current, H.hand, "GAME_DRAW_CLOSED", in.now);
    } else {
      pressSequence_[h] = 0;
      awaitFirstGrip_ = true;
      gameDrawAwait_ = true;
      openSinceNs_[h] = 0;
      ++st.adoptOpen;
      note(EvAdopt, in.current, H.hand, "GAME_DRAW_OPEN_WAIT", in.now);
    }
  }
  // H:1469-1491 (no phantom: one weapon in hand in GTA IV)
  void socketDraw(unsigned h, int ins, const Config& cfg, uint64_t now) {
    const uint32_t seq = post(OpDraw, ins, h, 0, now);
    backNext_[h] = false;  // vr-fixw item 2: a draw ends the flip (the drawn gun becomes the last one)
    if (seq) {
      ++st.grabPresses;
      pressSequence_[h] = cfg.grip == GripMode::Hold ? seq : 0;
      note(EvGrab, ins, int(h), "DRAW", now);
      if (support >= 0) setSupport(-1);
    }
  }
};

// ---- the hand of the engine weapon as published to the arms, the shot and the calibration ----
// `why`: the bits of the glue's context gate. The VR menu alone stops draws and put-aways, not the hold: the weapon stays
// in the left hand while the menu (live calibration) is up.
constexpr unsigned kWhyMenu = 128u;
inline bool LeftHold(unsigned why, bool armed, int hand) { return (why & ~kWhyMenu) == 0 && armed && hand == 0; }

// ---- the executor's decisions (H:2496-2532), pure: what the glue must do for a command given the engine facts ----
enum ExecAct : int {
  ActNone = 0, ActSelect = 1, ActUnarm = 2, ActHoldOnly = 3, ActRetry = 4, ActRefuse = 5,
  ActToss = 6,  // P3: launch the flight (the pistol stays selected, nobody holds it)
  ActCatch = 7  // P3: the flight ends CAUGHT, the catching hand holds the (still selected) pistol
};
enum Refusal : int { RefNone = 0, RefNotAllowed, RefEmptySlot, RefNotInHand, RefNoPlacement, RefBusy, RefState, RefCount };
inline const char* RefusalName(int r) {
  static const char* const k[RefCount] = {"NONE", "NOT_ALLOWED", "EMPTY_SLOT", "NOT_IN_HAND", "NO_PLACEMENT", "BUSY",
                                          "STATE"};
  return r >= 0 && r < RefCount ? k[r] : "?";
}
struct ExecIn {
  bool allowed = false;
  uint32_t grabbable = 0;
  int current = -1;
  bool armed = false;
  uint64_t now = 0;
  bool tossReady = false;       // P3 OpThrow: the start pose (the shown weapon matrix) is fresh and rigid
  uint32_t tossGeneration = 0;  // P3 OpCatch: the generation of the flight in the air / on the ground
};
struct ExecOut {
  int act = ActNone;
  int refusal = RefNone;
};
// Decide, and apply to the bookkeeping (setHold / expected) as RDR1 does right after its engine call; the glue then makes
// the native call (ActSelect: SET_CURRENT_CHAR_WEAPON(weapon of the socket), ActUnarm: SET_CURRENT_CHAR_WEAPON(unarmed)).
// Pulses for the hand are returned through `buzz` (hand, buzz) - grab on a draw, return on a put-away, refuse.
inline ExecOut Execute(Engine& e, const Command& c, const ExecIn& in, Pulse* buzz) {
  ExecOut o;
  *buzz = Pulse{};
  const auto refuse = [&](int r) {
    o.act = ActRefuse;
    o.refusal = r;
    *buzz = {c.hand, kRefuse};
    return o;
  };
  if (c.hand == 0 && ((c.op == OpDraw && c.socket == kHeavy) ||
                      ((c.op == OpTransfer || c.op == OpCatch) && in.current == kHeavy)))
    return refuse(RefNotAllowed);
  if (c.op == OpDraw) {
    if (c.socket < 0 || c.socket >= kSockets) return refuse(RefEmptySlot);
    if (!in.allowed) return refuse(RefNotAllowed);
    if (!(in.grabbable >> unsigned(c.socket) & 1u)) return refuse(RefEmptySlot);
    if (in.armed && in.current == c.socket) {  // already in hand: only the holding hand changes
      e.expected = -1;
      e.setHold(c.hand, true, c.sequence);
      o.act = ActHoldOnly;
      *buzz = {c.hand, kGrab};
      return o;
    }
    e.expected = c.socket;
    e.expectedNs = in.now;
    e.setHold(c.hand, true, c.sequence);
    o.act = ActSelect;
    *buzz = {c.hand, kGrab};
    return o;
  }
  if (c.op == OpPutAway) {
    if (e.expected >= 0 && in.now - e.expectedNs < kDrawConfirmNs && in.current != e.expected) {
      o.act = ActRetry;  // let a just-started draw land first (HOLD tap)
      return o;
    }
    if (!in.armed) {
      o.act = ActNone;  // already empty
      return o;
    }
    if (!in.allowed) return refuse(RefNotAllowed);
    e.expected = -1;
    o.act = ActUnarm;
    *buzz = {c.hand, kReturn};
    return o;
  }
  if (c.op == OpThrow) {  // P3 (T:420-470 prepare + launch; a refusal = the plain holster, no buzz)
    const auto no = [&](int r) {
      o.act = ActRefuse;
      o.refusal = r;
      return o;
    };
    if (!in.armed || in.current != c.socket || e.hold.hand != c.hand) return no(RefNotInHand);
    if (e.tossSocket >= 0) return no(RefBusy);
    if (!in.allowed) return no(RefNotAllowed);
    if (!in.tossReady) return no(RefNoPlacement);
    e.tossSocket = c.socket;
    e.expected = -1;
    e.setHold(-1, false, 0);
    o.act = ActToss;
    *buzz = {c.hand, Buzz{.25f, 15'000}};  // T:466
    return o;
  }
  if (c.op == OpCatch) {  // P3 (H:2458-2470): the pistol never left the selection - the catching hand holds it
    if (e.tossSocket < 0 || uint32_t(c.from) != (in.tossGeneration & 0x7fffffffu)) return refuse(RefState);
    if (!in.armed || in.current != e.tossSocket) return refuse(RefNotInHand);
    if (!in.allowed) return refuse(RefNotAllowed);
    e.tossSocket = -1;
    e.setHold(c.hand, true, c.sequence);
    o.act = ActCatch;
    *buzz = {c.hand, c.reason == 1 ? Buzz{.9f, 60'000} : Buzz{.8f, 45'000}};  // H:2466
    return o;
  }
  if (c.op == OpTransfer) {  // H:2536: the engine item changes hands; no engine call (the pose follows the hold hand)
    if (!in.armed) return refuse(RefNotInHand);
    e.setHold(c.hand, true, c.sequence);
    o.act = ActHoldOnly;
    *buzz = {c.hand, kGrab};
    return o;
  }
  return o;
}
// The poll after the engine settled (H:2700-2735): the hand empty -> no hold; a weapon we did not draw (pickup, script,
// cheat, the game's own switch) -> adopted into the HOLD of the hand that held before (or the recent one, else the right).
// Returns 1 = a game draw adopted, 2 = the hold was cleared (hand empty), 3 = the thrown pistol left the selection
// (P3: the glue ends the flight), 0 = nothing.
inline int Observe(Engine& e, int current, bool armed, uint64_t now) {
  const auto done = [&](int r) {
    e.lastCurrent = current;
    e.lastArmed = armed;
    return r;
  };
  if (e.expected >= 0) {
    if (armed && current == e.expected) {  // our draw landed
      e.expected = -1;
      return done(0);
    }
    if (now - e.expectedNs < kDrawConfirmNs) return done(0);  // still landing
    e.expected = -1;  // never landed: the poll decides below
  }
  if (e.tossSocket >= 0) {  // P3: the thrown pistol flies / lies: nobody holds it (no game-draw adoption)
    if (!armed || current != e.tossSocket) {
      e.tossSocket = -1;  // it left the selection (the game switched / lost it): the flight ends (SLOT_CHANGED)
      return done(3);
    }
    return done(0);
  }
  if (!armed) {
    if (e.hold.hand >= 0) {
      e.recentHand = e.hold.hand;
      e.recentNs = now;
      e.setHold(-1, false, 0);
      return done(2);
    }
    return done(0);
  }
  if (e.hold.hand < 0 || current != e.lastCurrent || !e.lastArmed) {
    // a weapon in the hand that nobody of ours drew (hold empty), or the game switched it under our hold
    const int was = e.hold.hand;
    int into = 1;
    if (was == 0 || was == 1) into = was;
    else if (e.recentHand >= 0 && e.recentHand <= 1 && now >= e.recentNs && now - e.recentNs < kRecentHandNs)
      into = e.recentHand;
    if (current == kHeavy) into = 1;
    e.setHold(into, true, kGameDrawSequenceFlag | (++e.gameDrawCounter & 0x7fffffffu));
    return done(1);
  }
  return done(0);
}

}  // namespace gta4_vr_holsters
