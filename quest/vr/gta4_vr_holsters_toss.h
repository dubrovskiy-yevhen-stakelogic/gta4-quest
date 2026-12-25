#pragma once
// WPN P3 THROW WEAPON: toss the pistol and catch it with either hand, like RDR1. Pure (std only), host-tested
// (quest/vr/tests/vr_holsters_toss_tests.cpp). The input side (the release decision, the catch zones) lives in
// gta4_vr_holsters_logic.h, the engine side in gta4_vr_holsters.cpp, the pose override in gta4_vr_arm_wfollow.inc
// (TossWeaponSite).
//
// RDR1 (native\src\vr\VrThrow.h = T, VrHolsters.h = H):
//  - T:1-11 the "visual throw": for the engine the gun goes back to its holster and stays in the inventory; the holstered
//    item's per-frame pose gets the mod's ballistic pose; catch = an empty hand closes on the gun -> SelectItem. Ending the
//    flight for ANY reason = stop overriding: the gun is in its holster. Nothing can be lost.
//  - T:50-68 Config (copied below with RDR1's values), T:103-160 math (verbatim subset), T:369-388 Segment / Arc / evalModel,
//    T:430-470 launch, T:560-618 tick, T:620-783 settle / rebase / pull (magnet) / freeze / publishTarget / collide / bounce.
// GTA IV differences (stated, not hidden):
//  - the weapon object exists only while the weapon is SELECTED (a holstered weapon has no object to pose). So the thrown
//    pistol STAYS selected while it flies (no hand holds it: the holsters hold is -1, the triggers are masked, every shot is
//    refused), the weapon object's per-frame placement (sub_823270D0 / sub_823D6EE8, the wfollow sites) gets the flight pose,
//    a catch = the hold of the catching hand (the engine weapon is already selected: RDR1's SelectItem is a no-op here, so
//    there is no CATCHING state), and every end but a catch = SET_CURRENT_CHAR_WEAPON(unarmed): the pistol is in its
//    holster (RDR1's end). No fly-back blend (RDR1 RETURNING 300 ms): the gun goes to the holster at once.
//  - world: GTA IV game world, metres, +Z up (upm 1, up {0,0,1}); the flying point = the weapon object's origin (RDR1: the
//    model point `centre`, its PhantomFix measurement; GTA IV places the weapon object by its grip origin).
//  - collision: the probe is the map ground under the point (GET_GROUND_Z_FOR_3D_COORD; RDR1: a ray cast). Walls are not
//    probed: a toss into a wall flies through it (lands on the ground behind / the distance and time nets end it).
//  - the release velocity: RDR1's estimator (gta4_vr_throw.h rdr1::ReleaseEstimator, VERBATIM) on the brain's own game-rate
//    grip history (RDR1's fallback est_; the XR-rate tape is not wired to the holsters brain yet).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gta4_vr_toss {
using V3 = std::array<float, 3>;
using M3 = std::array<float, 9>;  // column-major (T:38)

// ---- T:44-68 Config (RDR1 values; slots: GTA IV the HANDGUN socket only = RDR1 SIDEARM, melee off as RDR1 slots 6) ----
struct Config {
  float minSpeed{1.f}, releaseSpeed{.6f}, gain{1.f}, spin{.8f}, maxSpeed{12.f}, maxSpin{25.f};
  float gravityScale{.6f}, pullRadius{.45f}, pullRate{10.f}, pullAway{.30f}, pullMinGravity{.3f}, pullTotalS{1.2f};
  uint64_t pullGraceNs{300'000'000}, pullMaxNs{700'000'000};
  uint64_t windowNs{250'000'000}, releaseWindowNs{120'000'000};
  float downDot{.7f};
  float catchRadius{.35f}, groundRadius{.35f}, groundHeight{.60f}, magnetRadius{.55f};
  float restS{30.f}, flyMaxS{6.f}, distM{25.f}, bounce{.30f}, friction{.35f}, drag{.05f}, angularDamping{.30f};
  float totalS{12.f}, stillS{3.f}, stillM{.05f}, belowM{2.f}, stuckS{.6f}, stuckM{.10f}, tinyBounceSpeed{.8f};
  unsigned tinyBounces{3u};
  bool closedCatch{true}, pull{true};
  uint64_t graceNs{150'000'000};
  float gravity() const { return -9.81f * gravityScale; }
};
inline constexpr Config kConfig{};
constexpr float kSocketGuardRadius = .26f;            // H:513 socketGuardRadius
constexpr uint64_t kRecentShotNs = 250'000'000;       // H:835 a shot < 250 ms ago: never a toss
constexpr uint64_t kTriggerEdgeNs = 200'000'000;      // H:834 a trigger press < 200 ms ago: never a toss

// ---- T:103-160 math (verbatim subset) ----
namespace math {
inline V3 add(V3 a, V3 b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
inline V3 sub(V3 a, V3 b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline V3 mul(V3 a, float s) { return {a[0] * s, a[1] * s, a[2] * s}; }
inline float dot(V3 a, V3 b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline V3 cross(V3 a, V3 b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
inline float length(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 normalized(V3 a) {
  const float l = length(a);
  return l > 1e-9f && std::isfinite(l) ? mul(a, 1.f / l) : V3{0, 0, 0};
}
inline bool finite(V3 a) { return std::isfinite(a[0]) && std::isfinite(a[1]) && std::isfinite(a[2]); }
inline bool finite(const M3& m) {
  for (float x : m)
    if (!std::isfinite(x)) return false;
  return true;
}
inline M3 identity3() { return {1, 0, 0, 0, 1, 0, 0, 0, 1}; }
inline V3 column(const M3& m, unsigned c) { return {m[c * 3], m[c * 3 + 1], m[c * 3 + 2]}; }
inline V3 mulv(const M3& m, V3 v) {
  V3 r{};
  for (unsigned i = 0; i < 3; ++i) r[i] = m[i] * v[0] + m[3 + i] * v[1] + m[6 + i] * v[2];
  return r;
}
inline V3 applyT(const M3& m, V3 v) { return {dot(column(m, 0), v), dot(column(m, 1), v), dot(column(m, 2), v)}; }
inline M3 multiply(const M3& a, const M3& b) {
  M3 r{};
  for (unsigned c = 0; c < 3; ++c) {
    const V3 x = mulv(a, column(b, c));
    for (unsigned i = 0; i < 3; ++i) r[c * 3 + i] = x[i];
  }
  return r;
}
inline M3 rotation(V3 rv) {  // T:116-125 Rodrigues
  const float angle = length(rv);
  if (!(angle > 1e-9f) || !std::isfinite(angle)) return identity3();
  const V3 k = mul(rv, 1.f / angle);
  const float c = std::cos(angle), s = std::sin(angle), t = 1.f - c;
  M3 r{};
  const float K[3][3]{{0, -k[2], k[1]}, {k[2], 0, -k[0]}, {-k[1], k[0], 0}};
  for (unsigned col = 0; col < 3; ++col)
    for (unsigned row = 0; row < 3; ++row) r[col * 3 + row] = (row == col ? c : 0.f) + s * K[row][col] + t * k[row] * k[col];
  return r;
}
inline M3 shortestArc(V3 a, V3 b) {  // T:127-131
  a = normalized(a);
  b = normalized(b);
  const V3 x = cross(a, b);
  const float s = length(x), c = dot(a, b);
  if (s < 1e-7f) return identity3();
  return rotation(mul(x, std::atan2(s, c) / s));
}
inline bool orthonormalize(M3& m) {  // T:132-137
  V3 x = column(m, 0), y = column(m, 1);
  x = normalized(x);
  if (length(x) < .5f) return false;
  y = sub(y, mul(x, dot(x, y)));
  y = normalized(y);
  if (length(y) < .5f) return false;
  V3 z = cross(x, y);
  if (dot(z, column(m, 2)) < 0) return false;
  for (unsigned i = 0; i < 3; ++i) {
    m[i] = x[i];
    m[3 + i] = y[i];
    m[6 + i] = z[i];
  }
  return true;
}
using Q = std::array<float, 4>;  // x y z w
inline Q quat(const M3& m) {  // T:139-147
  const float m00 = m[0], m11 = m[4], m22 = m[8], m01 = m[3], m10 = m[1], m02 = m[6], m20 = m[2], m12 = m[7], m21 = m[5];
  const float tr = m00 + m11 + m22;
  Q q{};
  if (tr > 0) {
    const float s = std::sqrt(tr + 1.f) * 2.f;
    q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, .25f * s};
  } else if (m00 > m11 && m00 > m22) {
    const float s = std::sqrt(1.f + m00 - m11 - m22) * 2.f;
    q = {.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
  } else if (m11 > m22) {
    const float s = std::sqrt(1.f + m11 - m00 - m22) * 2.f;
    q = {(m01 + m10) / s, .25f * s, (m12 + m21) / s, (m02 - m20) / s};
  } else {
    const float s = std::sqrt(1.f + m22 - m00 - m11) * 2.f;
    q = {(m02 + m20) / s, (m12 + m21) / s, .25f * s, (m10 - m01) / s};
  }
  const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
  if (n > 0)
    for (float& x : q) x /= n;
  return q;
}
inline M3 matrix(Q q) {  // T:148-151
  const float x = q[0], y = q[1], z = q[2], w = q[3];
  return {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w),
          2 * (x * y - z * w),     1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
          2 * (x * z + y * w),     2 * (y * z - x * w),     1 - 2 * (x * x + y * y)};
}
inline Q slerp(Q a, Q b, float t) {  // T:152-158
  float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
  if (d < 0) {
    for (float& x : b) x = -x;
    d = -d;
  }
  Q r{};
  if (d > .9995f) {
    for (unsigned i = 0; i < 4; ++i) r[i] = a[i] + (b[i] - a[i]) * t;
  } else {
    const float th = std::acos(std::fmin(d, 1.f)), s = std::sin(th), wa = std::sin((1 - t) * th) / s, wb = std::sin(t * th) / s;
    for (unsigned i = 0; i < 4; ++i) r[i] = a[i] * wa + b[i] * wb;
  }
  const float n = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2] + r[3] * r[3]);
  if (n > 0)
    for (float& x : r) x /= n;
  return r;
}
inline float smoothstep(float t) {
  t = std::fmin(1.f, std::fmax(0.f, t));
  return t * t * (3 - 2 * t);
}
}  // namespace math

// ---- T:337-345 states / ends ----
enum State : int { StateIdle = 0, StateFlying = 1, StateResting = 2 };
inline const char* StateName(int s) { return s == StateFlying ? "FLYING" : s == StateResting ? "RESTING" : "IDLE"; }
enum End : unsigned {
  EndCaught, EndReturnRest, EndReturnFly, EndReturnDistance, EndReturnContext, EndLostFall, EndSlotChanged, EndNoWeapon,
  EndMenuOff, EndReturnTimeout, EndReturnStill, EndReturnBelow, EndCount
};
inline const char* EndName(unsigned e) {
  static const char* const k[EndCount] = {"CAUGHT", "RETURN_REST", "RETURN_FLY", "RETURN_DISTANCE", "RETURN_CONTEXT",
                                          "LOST_FALL", "SLOT_CHANGED", "NO_WEAPON", "MENU_OFF", "RETURN_TIMEOUT",
                                          "RETURN_STILL", "RETURN_BELOW"};
  return e < EndCount ? k[e] : "?";
}

// ---- T:369-388 the flight (one or two segments: seg[1] takes over at switchNs = a bounce found ahead) ----
struct Segment {
  uint64_t t0{};
  V3 p{}, v{}, g{};
  M3 r{};
  V3 w{};
};
struct Arc {
  uint32_t generation{};
  uint64_t switchNs{}, blendStartNs{};
  std::array<Segment, 2> seg{};
  M3 fromR{};
  V3 fromP{};
  uint32_t blendMs{};
  int state{StateIdle};
};
// The pose of the flying point at `now` (the hook's clock; RDR1 evalModel without the model centre / scale).
inline bool EvalPose(const Arc& a, uint64_t now, M3& r, V3& p) {
  using namespace math;
  if (a.state == StateIdle) return false;
  const Segment& s = (a.switchNs && now >= a.switchNs) ? a.seg[1] : a.seg[0];
  float dt = now > s.t0 ? float(double(now - s.t0) * 1e-9) : 0.f;
  dt = std::fmin(dt, .5f);
  p = add(add(s.p, mul(s.v, dt)), mul(s.g, .5f * dt * dt));
  r = multiply(rotation(mul(s.w, dt)), s.r);
  if (a.blendMs && a.blendStartNs && now >= a.blendStartNs && now < a.blendStartNs + uint64_t(a.blendMs) * 1'000'000ull) {
    const float t = smoothstep(float(double(now - a.blendStartNs) / (double(a.blendMs) * 1e6)));
    r = matrix(slerp(quat(a.fromR), quat(r), t));
    p = add(a.fromP, mul(sub(p, a.fromP), t));
  }
  orthonormalize(r);
  return finite(p) && finite(r);
}

// ---- the catch target (world; the glue maps it to LOCAL for the brain) / the free hands for the magnet (world) ----
struct Target {
  int state = StateIdle;
  V3 pos{}, vel{};
  int hand = -1, socket = -1;
  uint64_t throwNs = 0, ns = 0;
  uint32_t generation = 0;
};
struct CatchHands {
  std::array<V3, 2> pos{};
  std::array<float, 2> grip{};
  uint32_t mask = 0;  // bit h: hand h is free to catch (not holding, not the support)
};
struct Hit {
  V3 point{}, normal{};
  bool normalValid = false;
};
// The ground probe over the path a -> b (world): false = the probe failed (no ground found).
using ProbeFn = bool (*)(void* user, const V3& a, const V3& b, bool& blocked, Hit& out);
struct TickIn {
  uint64_t now = 0;
  bool haveFeet = false;  // the player's feet (RDR1: the capsule origin)
  V3 feet{};
  bool haveHands = false;
  CatchHands hands{};
  ProbeFn probe = nullptr;
  void* user = nullptr;
};
// The launch (T:430-470): the start pose of the flying point (world), the release in LOCAL (tracking metres, +y up) and
// the LOCAL -> world rotation of that frame (map), the player's mover velocity (world m/s).
struct Launch {
  M3 r{};
  V3 p{};
  uint64_t t0 = 0;
  V3 vLocal{}, wLocal{};
  M3 map{};
  V3 mover{};
  int hand = -1, socket = -1;
  // (throw everything): the throwing hand's point in the weapon's own frame at the release (world offset = r * grip).
  // The catch / pickup target is this point, not the object origin: a long gun's origin sits ~20 cm from its grip (the
  // AK flew past the closed left hand, never in the 0.35 catch radius). 0 = the origin.
  V3 grip{};
};
struct Counters {
  uint64_t started = 0, ticks = 0, probes = 0, probeFails = 0, hits = 0, bounces = 0, magnetPulls = 0, magnetTicks = 0,
           stuckRests = 0, tinyRests = 0, slopeRests = 0, noProbe = 0;
  std::array<uint64_t, EndCount> ends{};
  float speedMax = 0.f, maxDistM = 0.f, maxHeightM = 0.f;
};

// ---- T:420-783 the state machine (script thread) ----
class Machine {
 public:
  Counters n;
  int state() const { return arc_.state; }
  bool busy() const { return arc_.state != StateIdle; }
  const Arc& arc() const { return arc_; }
  const Target& target() const { return target_; }
  int hand() const { return f_.hand; }
  int socket() const { return f_.socket; }
  uint32_t generation() const { return generation_; }
  unsigned lastEnd() const { return lastEnd_; }

  // T:430-460 launch: velocity x gain (<= maxSpeed), spin x spin (<= maxSpin), mapped LOCAL -> world, + the mover.
  bool launch(const Launch& L, uint64_t now) {
    using namespace math;
    if (busy() || !finite(L.r) || !finite(L.p) || !finite(L.map) || !finite(L.vLocal) || !finite(L.wLocal)) return false;
    M3 rmap = L.map;
    if (!orthonormalize(rmap)) return false;
    V3 vl = mul(L.vLocal, kConfig.gain);
    if (length(vl) > kConfig.maxSpeed) vl = mul(normalized(vl), kConfig.maxSpeed);
    V3 wl = mul(L.wLocal, kConfig.spin);
    if (length(wl) > kConfig.maxSpin) wl = mul(normalized(wl), kConfig.maxSpin);
    V3 mover = L.mover;
    if (!finite(mover) || length(mover) > 20.f) mover = {};
    f_ = Flight{};
    Arc a{};
    a.generation = ++generation_;
    a.state = StateFlying;
    Segment& s = a.seg[0];
    s.t0 = L.t0 ? L.t0 : now;
    s.r = L.r;
    orthonormalize(s.r);
    s.p = L.p;
    s.v = add(mulv(rmap, vl), mover);
    s.w = mulv(rmap, wl);
    s.g = mul(kUp, kConfig.gravity());
    arc_ = a;
    f_.launchNs = now;
    f_.lastTickNs = now;
    f_.lastProbeNs = s.t0;
    f_.lastP = s.p;
    f_.releaseHeight = dot(s.p, kUp);
    f_.hand = L.hand;
    f_.socket = L.socket;
    f_.grip = finite(L.grip) && length(L.grip) <= kMaxGripM ? L.grip : V3{};
    f_.barrel = {0, 1, 0};  // GTA IV weapon models: the barrel along local +y, the grip down local -z (gta4_vr_weapon_aim.h)
    f_.gunUp = {0, 0, 1};
    throwNs_ = now;
    ++n.started;
    n.speedMax = std::fmax(n.speedMax, length(vl));
    publishTarget(now, s.p, s.v);
    return true;
  }
  // Immediate end (T:472-481): stop overriding; the glue puts the weapon away unless it was caught.
  void end(End why, uint64_t now) {
    if (arc_.state == StateIdle) return;
    arc_.state = StateIdle;
    target_ = Target{};
    target_.ns = now;
    ++n.ends[why];
    lastEnd_ = why;
    f_ = Flight{};
  }
  // T:560-618 tick: the flight, the nets, the catch target. Returns false when the flight ended in this tick.
  bool tick(const TickIn& in) {
    using namespace math;
    const uint64_t now = in.now;
    if (arc_.state == StateIdle) return false;
    ++n.ticks;
    const float dtTick = f_.lastTickNs && now > f_.lastTickNs ? float(double(now - f_.lastTickNs) * 1e-9) : .016f;
    f_.lastTickNs = now;
    if (arc_.switchNs && now >= arc_.switchNs) {
      arc_.seg[0] = arc_.seg[1];
      arc_.switchNs = 0;
      if (f_.pendingRest) {
        f_.pendingRest = false;
        arc_.state = StateResting;
        f_.restNs = now;
      }
    }
    const V3 centre = centreAt(now);
    if (in.haveFeet) {
      const float d = length(sub(centre, in.feet));
      n.maxDistM = std::fmax(n.maxDistM, d);
      if (d > kConfig.distM) return endTick(EndReturnDistance, now);
    }
    if (kConfig.totalS > 0.f && now > f_.launchNs && now - f_.launchNs > secondsNs(kConfig.totalS))
      return endTick(EndReturnTimeout, now);
    if (in.haveFeet && kConfig.belowM > 0.f && dot(sub(centre, in.feet), kUp) < -kConfig.belowM)
      return endTick(EndReturnBelow, now);
    if (arc_.state == StateResting) {
      if (now - f_.restNs > secondsNs(kConfig.restS)) return endTick(EndReturnRest, now);
      publishTarget(now, centre, {});
      return true;
    }
    if (now - f_.launchNs > secondsNs(kConfig.flyMaxS)) return endTick(EndReturnFly, now);
    const float height = dot(centre, kUp) - f_.releaseHeight;
    n.maxHeightM = std::fmax(n.maxHeightM, height);
    if (height < -60.f) return endTick(EndLostFall, now);
    {  // movement watchdogs
      if (!f_.stillNs || length(sub(centre, f_.stillP)) > kConfig.stillM) {
        f_.stillP = centre;
        f_.stillNs = now;
      } else if (kConfig.stillS > 0.f && now > f_.stillNs && now - f_.stillNs > secondsNs(kConfig.stillS)) {
        return endTick(EndReturnStill, now);
      }
      if (!f_.stuckNs || length(sub(centre, f_.stuckP)) > kConfig.stuckM) {
        f_.stuckP = centre;
        f_.stuckNs = now;
      } else if (f_.impacted && !arc_.switchNs && kConfig.stuckS > 0.f && now > f_.stuckNs &&
                 now - f_.stuckNs > secondsNs(kConfig.stuckS)) {
        settleHere(now, centre);
        ++n.stuckRests;
        publishTarget(now, centre, {});
        return true;
      }
    }
    if (!arc_.switchNs) {
      rebase(now, dtTick);
      pull(now, dtTick, in);
      const uint64_t look = uint64_t(std::fmin(std::fmax(double(dtTick) * 1.5, .010), .060) * 1e9);
      if (!collide(now, now + look, in)) return false;
    }
    if (arc_.state != StateIdle) publishTarget(now, centreAt(now), arc_.state == StateFlying ? velocityAt(now) : V3{});
    return arc_.state != StateIdle;
  }
  uint64_t throwNs() const { return throwNs_; }

 private:
  static constexpr V3 kUp{0.f, 0.f, 1.f};
  static constexpr float kMaxGripM = .80f;  // a grip point further from the origin = a bad sample: the origin
  struct Flight {
    V3 barrel{0, 1, 0}, gunUp{0, 0, 1};
    V3 grip{};  // Launch::grip (the catch point in the weapon frame)
    uint64_t launchNs{}, lastTickNs{}, lastProbeNs{}, restNs{};
    V3 lastP{};
    float releaseHeight{};
    unsigned bounces{};
    bool impacted{}, pendingRest{};
    int hand{-1}, socket{-1};
    std::array<bool, 2> away{}, pulling{}, spent{};
    std::array<uint64_t, 2> pullStartNs{};
    float pullTotalS{};
    V3 stillP{}, stuckP{};
    uint64_t stillNs{}, stuckNs{};
    unsigned tiny{};
  };
  Arc arc_{};
  Flight f_{};
  Target target_{};
  uint32_t generation_ = 0;
  uint64_t throwNs_ = 0;
  unsigned lastEnd_ = EndCount;

  bool endTick(End why, uint64_t now) {
    end(why, now);
    return false;
  }
  static uint64_t secondsNs(float s) { return uint64_t(double(s) * 1e9); }
  // T:520-527 lying on its side on a surface with normal n
  M3 lyingOn(const M3& r, V3 nrm) const {
    using namespace math;
    const V3 side = normalized(cross(f_.barrel, mul(f_.gunUp, -1.f)));
    V3 sideW = mulv(r, side);
    if (length(sideW) < .5f) sideW = nrm;
    const V3 target = dot(sideW, nrm) >= 0 ? nrm : mul(nrm, -1.f);
    M3 rest = multiply(shortestArc(sideW, target), r);
    orthonormalize(rest);
    return rest;
  }
  // T:529-535
  void settleHere(uint64_t now, V3 centre) {
    const M3 r = rotationAt(now);
    Segment s{};
    s.t0 = now;
    s.p = centre;
    s.r = lyingOn(r, kUp);
    arc_.fromR = r;
    arc_.fromP = centre;
    arc_.blendStartNs = now;
    arc_.blendMs = 150;
    arc_.seg[0] = s;
    arc_.switchNs = 0;
    f_.pendingRest = false;
    f_.restNs = now;
    f_.lastP = centre;
    f_.lastProbeNs = now;
    arc_.state = StateResting;
  }
  const Segment& seg(uint64_t now) const { return (arc_.switchNs && now >= arc_.switchNs) ? arc_.seg[1] : arc_.seg[0]; }
  V3 centreAt(uint64_t now) const {
    const auto& s = seg(now);
    const float dt = now > s.t0 ? std::fmin(float(double(now - s.t0) * 1e-9), .5f) : 0.f;
    return math::add(math::add(s.p, math::mul(s.v, dt)), math::mul(s.g, .5f * dt * dt));
  }
  V3 velocityAt(uint64_t now) const {
    const auto& s = seg(now);
    const float dt = now > s.t0 ? std::fmin(float(double(now - s.t0) * 1e-9), .5f) : 0.f;
    return math::add(s.v, math::mul(s.g, dt));
  }
  M3 rotationAt(uint64_t now) const {
    const auto& s = seg(now);
    const float dt = now > s.t0 ? std::fmin(float(double(now - s.t0) * 1e-9), .5f) : 0.f;
    M3 r = math::multiply(math::rotation(math::mul(s.w, dt)), s.r);
    math::orthonormalize(r);
    return r;
  }
  // T:549-554 rebase segment 0 at now (drag, angular damping)
  void rebase(uint64_t now, float dtTick) {
    Segment s = arc_.seg[0];
    const V3 p = centreAt(now);
    const V3 v = velocityAt(now);
    const M3 r = rotationAt(now);
    s.t0 = now;
    s.p = p;
    s.v = math::mul(v, std::exp(-kConfig.drag * dtTick));
    s.r = r;
    s.w = math::mul(s.w, std::exp(-kConfig.angularDamping * dtTick));
    arc_.seg[0] = s;
    arc_.blendMs = 0;
  }
  // T:561-594 the magnet
  void pull(uint64_t now, float dt, const TickIn& in) {
    using namespace math;
    Segment& s = arc_.seg[0];
    const V3 fullG = mul(kUp, kConfig.gravity());
    const auto noPull = [&] { s.g = fullG; };
    if (!kConfig.pull || !(kConfig.pullRate > 0.f) || !(dt > 0.f) || !(kConfig.pullRadius > 0.f) ||
        f_.pullTotalS >= kConfig.pullTotalS) {
      noPull();
      return;
    }
    if (!in.haveHands || !in.hands.mask) {
      noPull();
      return;
    }
    const V3 c = centreAt(now);
    int best = -1;
    float bestD = kConfig.pullRadius;
    V3 bestW{};
    for (int h = 0; h < 2; ++h) {
      if (!(in.hands.mask >> unsigned(h) & 1u)) continue;
      const V3 w = in.hands.pos[size_t(h)];
      if (!finite(w)) continue;
      const float d = length(sub(w, c));
      if (!std::isfinite(d)) continue;
      if (d > kConfig.pullAway) f_.away[size_t(h)] = true;
      if (d > kConfig.pullRadius) {
        f_.spent[size_t(h)] = false;
        f_.pulling[size_t(h)] = false;
      }
      if (f_.spent[size_t(h)]) continue;
      if (f_.pulling[size_t(h)] && now > f_.pullStartNs[size_t(h)] + kConfig.pullMaxNs) {
        f_.spent[size_t(h)] = true;
        f_.pulling[size_t(h)] = false;
        continue;
      }
      if (h == f_.hand && (!f_.away[size_t(h)] || now < f_.launchNs + kConfig.pullGraceNs)) continue;
      if (d < bestD) {
        bestD = d;
        best = h;
        bestW = w;
      }
    }
    if (best < 0) {
      noPull();
      return;
    }
    const float closeness = 1.f - bestD / kConfig.pullRadius,
                grip = std::fmin(1.f, std::fmax(0.f, in.hands.grip[size_t(best)]));
    const float k = 1.f - std::exp(-kConfig.pullRate * (.35f + .65f * closeness) * (.75f + .25f * grip) * dt);
    const V3 dir = bestD > 1e-3f ? normalized(sub(bestW, c)) : V3{0, 0, 0};
    const float speed = length(s.v), want = std::fmin(std::fmax(bestD * 6.f, .3f), std::fmax(speed, 1.f));
    s.v = add(s.v, mul(sub(mul(dir, want), s.v), k));
    s.g = mul(fullG, std::fmax(kConfig.pullMinGravity, 1.f - closeness));
    if (!finite(s.v)) s.v = {};
    ++n.magnetTicks;
    if (!f_.pulling[size_t(best)]) {
      f_.pulling[size_t(best)] = true;
      f_.pullStartNs[size_t(best)] = now;
      ++n.magnetPulls;
    }
    f_.pullTotalS += dt;
  }
  void publishTarget(uint64_t now, V3 centre, V3 velocity) {
    target_ = Target{};
    target_.state = arc_.state;
    target_.pos = math::add(centre, math::mulv(rotationAt(now), f_.grip));
    target_.vel = velocity;
    target_.hand = f_.hand;
    target_.socket = f_.socket;
    target_.throwNs = throwNs_;
    target_.ns = now;
    target_.generation = arc_.generation;
  }
  // T:628-668 probe the path [lastProbe .. tB]. False = the flight ended here.
  bool collide(uint64_t now, uint64_t tB, const TickIn& in) {
    using namespace math;
    const V3 a = f_.lastP, b = centreAt(tB);
    const uint64_t tA = f_.lastProbeNs < now ? f_.lastProbeNs : now;
    const V3 d = sub(b, a);
    const float len = length(d);
    f_.lastP = centreAt(now);
    f_.lastProbeNs = now;
    if (!(len > 1e-4f)) return true;
    bool blocked = false;
    Hit h{};
    bool cast = false;
    if (in.probe) {
      cast = in.probe(in.user, a, b, blocked, h);
      if (cast) ++n.probes;
      else ++n.probeFails;
    }
    if (!cast) {  // T:646-651 no probe: the player's feet height is the ground
      ++n.noProbe;
      if (!in.haveFeet) return true;
      const float ga = dot(a, kUp) - dot(in.feet, kUp), gb = dot(b, kUp) - dot(in.feet, kUp);
      if (!(ga >= 0.f && gb < 0.f)) return true;
      const float f = ga / (ga - gb);
      blocked = true;
      h.point = add(a, mul(d, f));
      h.normal = kUp;
      h.normalValid = true;
    }
    if (!blocked) return true;
    ++n.hits;
    const float frac = std::fmin(1.f, std::fmax(0.f, length(sub(h.point, a)) / len));
    uint64_t tHit = tA + uint64_t(double(tB - tA) * double(frac));
    if (tHit < now) tHit = now;
    const V3 dir = mul(d, 1.f / len);
    V3 nrm = h.normal;
    if (!h.normalValid || !finite(nrm) || std::fabs(length(nrm) - 1.f) > .1f) nrm = mul(dir, -1.f);
    nrm = normalized(nrm);
    if (dot(nrm, dir) > 0) nrm = mul(nrm, -1.f);
    return bounce(tHit, h.point, nrm, now);
  }
  // T:669-783
  bool bounce(uint64_t tHit, V3 point, V3 nrm, uint64_t now) {
    using namespace math;
    const V3 v = velocityAt(tHit);
    const M3 r = rotationAt(tHit);
    const V3 w = seg(tHit).w;
    const float vn = dot(v, nrm);
    const V3 vN = mul(nrm, vn), vT = sub(v, vN);
    V3 v2 = sub(mul(vT, 1.f - kConfig.friction), mul(vN, kConfig.bounce));
    const V3 w2 = add(mul(w, .6f), mul(cross(nrm, vT), 1.f / .06f));
    V3 p2 = add(point, mul(nrm, .025f));
    ++f_.bounces;
    ++n.bounces;
    f_.impacted = true;
    const float upDot = dot(nrm, kUp);
    const bool floor = upDot > .55f;
    Segment s{};
    s.t0 = tHit;
    s.p = p2;
    s.r = r;
    bool settle = floor && (length(v2) < .8f || f_.bounces >= 4);
    if (length(v) < kConfig.tinyBounceSpeed) ++f_.tiny;
    else f_.tiny = 0;
    V3 nRest = nrm;
    if (!settle && upDot > .2f && length(v2) < .35f) {
      settle = true;
      ++n.slopeRests;
    }
    if (!settle && kConfig.tinyBounces && f_.tiny >= kConfig.tinyBounces) {
      settle = true;
      ++n.tinyRests;
      if (upDot <= .2f) {
        nRest = kUp;
        p2 = add(point, mul(nRest, .025f));
      }
    }
    if (!settle && f_.bounces >= 4) return endTick(EndReturnFly, now);
    if (settle) {
      s.r = lyingOn(r, nRest);
      s.p = p2;
      s.v = {};
      s.w = {};
      s.g = {};
      arc_.fromR = r;
      arc_.fromP = p2;
      arc_.blendStartNs = tHit;
      arc_.blendMs = 150;
    } else {
      s.v = v2;
      s.w = w2;
      s.g = mul(kUp, kConfig.gravity());
    }
    f_.lastP = p2;
    f_.lastProbeNs = tHit;
    if (tHit <= now) {
      arc_.seg[0] = s;
      arc_.switchNs = 0;
      if (settle) {
        f_.restNs = now;
        arc_.state = StateResting;
      }
    } else {
      arc_.seg[1] = s;
      arc_.switchNs = tHit;
      f_.pendingRest = settle;
    }
    return true;
  }
};

// ---- the LOCAL (tracking, +y up) -> world map of one frame from one grip: world axes W (columns: the world directions of
// the grip's local x / y / z, gta4_vr_player.h VrHands rows) and the LOCAL grip rotation L: map = W * L^T; the LOCAL origin
// in world = world_pos - map * local_pos. False = not a rotation.
inline bool MapFromGrip(const V3& wx, const V3& wy, const V3& wz, const M3& local, const V3& wpos, const V3& lpos, M3& map,
                        V3& origin) {
  using namespace math;
  M3 W{wx[0], wx[1], wx[2], wy[0], wy[1], wy[2], wz[0], wz[1], wz[2]};
  M3 LT{};
  for (unsigned c = 0; c < 3; ++c)
    for (unsigned r = 0; r < 3; ++r) LT[c * 3 + r] = local[r * 3 + c];
  map = multiply(W, LT);
  if (!finite(map) || !orthonormalize(map)) return false;
  origin = sub(wpos, mulv(map, lpos));
  return finite(origin);
}

}  // namespace gta4_vr_toss
