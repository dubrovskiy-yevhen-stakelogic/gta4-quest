// CAR-RIGID: the player's torso held rigid in the vehicle's frame in first person, the way RDR1 VR holds John in the
// saddle (native\src\vr\VrSeat.h, VrBody.h seatStep :1005-1139, steady::apply :1212-1220). Pure logic (no guest
// memory): host-tested in quest/vr/tests/vr_car_rigid_tests.cpp; the memory IO is gta4_vr_car_rigid.cpp (skeleton
// post-hook sub_828D5060).
//
// Ported from RDR1 verbatim:
//  - BuildChain: the head joint's ancestors below it, bone[0] = the lowest spine bone .. bone[n-1] = the neck; limits
//    maxChain 8, CHAIN_SHORT under 2, HEAD_NOT_UNDER_NECK; the subtree (every other descendant of bone[0]) with its
//    nearest chain bone for the rigid carry.
//  - the weight: linear ramp rampS 0.3 s in and out; a cut (ragdoll, no control, not first person, no vehicle) = weight 0
//    at once, nothing written.
//  - the reference: the native pose captured once per mount at a calm moment (speed under 0.3 m/s held 0.5 s, speed
//    smoothed with tau 0.5 s), else after waitS 3 s; not before the 1.5 s seating window (GameXr riding eye).
//  - the hip shift (RIDE STEADY steady::apply): one vector added to every global, clamped to 15 cm.
//  - follow = 0 (RDR1 .seat.follow 0, the "dead-rigid" variant): no twist / lean toward the HMD.
//    C4: follow 1 = RDR1's default as a menu variant (FollowStep below); follow 0 stays bit-exact.
// GTA IV adaptations (NOT RDR1): the upright frame F is the vehicle's own matrix (the eye rides it: gta4_vr_car_seat_logic
// .h), so the reference is stored in the vehicle frame and no tilt hold is needed; the chain stops at the first bone that
// is not a known spine / neck bone (GTA IV has no pelvis id in our tables; RDR1 stops at the pelvis / root); GTA IV
// rebuilds every global from the locals in sub_828D5060, so only the globals are written (no L0, no sticky, no hook B);
// the hip shift target is the latched base-parent position in the vehicle frame (the eye is frozen in that frame), not
// RDR1's Holt filter of the pelvis height.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gta4_vr_rigid {

struct V3 {
  float x = 0.0f, y = 0.0f, z = 0.0f;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Length(V3 a) { return std::sqrt(Dot(a, a)); }
inline bool Finite(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

// A GTA IV bone / entity matrix: rows = the local x (right), y (forward), z (up) axes in world and the origin; a local
// point (x, y, z) is at p + r x + f y + u z (row-vector convention: global[i] = local[i] x global[parent[i]]).
struct Mat34 {
  V3 r{1, 0, 0}, f{0, 1, 0}, u{0, 0, 1}, p{};
};
inline bool Finite(const Mat34& m) { return Finite(m.r) && Finite(m.f) && Finite(m.u) && Finite(m.p); }
// Orthonormalize rebuilds r = f x u, so a left-handed input would come out mirrored; such a matrix is refused
// (CHAIN_HANDED / VEHICLE_HANDED) instead of being written. The ORIGINAL r is tested.
inline bool RightHanded(const Mat34& m) {
  const float d = Dot(Cross(m.f, m.u), m.r);
  return std::isfinite(d) && d > 0.0f;
}
inline V3 Dir(const Mat34& m, V3 v) { return m.r * v.x + m.f * v.y + m.u * v.z; }
inline V3 Pt(const Mat34& m, V3 v) { return m.p + Dir(m, v); }
// a o b: b (a frame in a's local space) expressed in a's parent space.
inline Mat34 Mul(const Mat34& a, const Mat34& b) { return {Dir(a, b.r), Dir(a, b.f), Dir(a, b.u), Pt(a, b.p)}; }
// Inverse of an orthonormal frame.
inline Mat34 InvRigid(const Mat34& m) {
  Mat34 o;
  o.r = {m.r.x, m.f.x, m.u.x};
  o.f = {m.r.y, m.f.y, m.u.y};
  o.u = {m.r.z, m.f.z, m.u.z};
  o.p = {-Dot(m.p, m.r), -Dot(m.p, m.f), -Dot(m.p, m.u)};
  return o;
}
// Gram-Schmidt keeping the forward row, then up; right = forward x up (right-handed: (0,1,0) x (0,0,1) = (1,0,0)).
inline bool Orthonormalize(Mat34& m) {
  const float lf = Length(m.f);
  if (!(lf > 1e-4f)) return false;
  const V3 f = m.f * (1.0f / lf);
  V3 u = m.u - f * Dot(m.u, f);
  const float lu = Length(u);
  if (!(lu > 1e-4f)) return false;
  u = u * (1.0f / lu);
  m.f = f;
  m.u = u;
  m.r = Cross(f, u);
  return Finite(m);
}

// ============================== chain (per crSkeletonData) ==============================
constexpr int kMaxChain = 8, kMaxBones = 256;
struct Chain {
  bool ok = false;
  const char* why = "NOT_RUN";
  int n = 0, head = -1, base_parent = -1, sub_count = 0, clavicles = 0;
  std::array<int, kMaxChain> bone{};  // bone[0] = the lowest spine bone .. bone[n-1] = the neck
  std::array<int16_t, kMaxBones> sub{};
  std::array<int8_t, kMaxBones> anchor{};
};
inline int ChainIndex(const Chain& c, int b) {
  for (int k = 0; k < c.n; ++k)
    if (c.bone[size_t(k)] == b) return k;
  return -1;
}
// parent_at(i) -> int; in_chain(i) -> bool: i is a spine / neck bone (the chain walks up from the head while it holds).
template <class ParentAt, class InChain>
inline bool BuildChain(int count, int head, int neck, int clav_r, int clav_l, ParentAt&& parent_at, InChain&& in_chain,
                       Chain& c) {
  c = Chain{};
  if (head <= 0 || head >= count || count > kMaxBones) {
    c.why = "NO_HEAD";
    return false;
  }
  std::array<int, kMaxChain> upw{};
  int n = 0;
  int b = parent_at(head);
  while (b > 0 && b < count && in_chain(b)) {
    if (n == kMaxChain) {
      c.why = "CHAIN_LONG";
      return false;
    }
    upw[size_t(n++)] = b;
    b = parent_at(b);
  }
  if (b < 0 || b >= count) {
    c.why = "CHAIN_PARENT";
    return false;
  }
  if (n < 2) {
    c.why = "CHAIN_SHORT";
    return false;
  }
  if (neck >= 0 && upw[0] != neck) {
    c.why = "HEAD_NOT_UNDER_NECK";
    return false;
  }
  c.n = n;
  c.head = head;
  c.base_parent = b;
  for (int k = 0; k < n; ++k) c.bone[size_t(k)] = upw[size_t(n - 1 - k)];
  for (int i = 0; i < count; ++i) {
    if (ChainIndex(c, i) >= 0) continue;
    int p = i, anc = -1;
    for (int guard = 0; guard < 64 && p > 0; ++guard) {
      p = parent_at(p);
      if (p < 0 || p >= count) break;
      const int k = ChainIndex(c, p);
      if (k >= 0) {
        anc = k;
        break;
      }
      if (p == c.base_parent) break;
    }
    if (anc < 0) continue;
    c.sub[size_t(c.sub_count)] = int16_t(i);
    c.anchor[size_t(c.sub_count)] = int8_t(anc);
    ++c.sub_count;
    if (i == clav_r || i == clav_l) ++c.clavicles;
  }
  c.ok = true;
  c.why = "OK";
  return true;
}

// ============================== weight, reference capture ==============================
struct Config {
  int mode = 0;  // 0 off, 1 spine chain, 2 spine chain + hip shift
  float ramp_s = 0.3f, wait_s = 3.0f, seat_window_s = 1.5f, calm_speed = 0.3f, calm_s = 0.5f, speed_tau = 0.5f;
  // max_jump_m 1.0: the animated torso moves 12 cm median, 24 cm p90 and > 35 cm on ~5 % of driving frames; a smaller
  // limit refuses exactly the sways the hold exists for (the animation shows through)
  // (debug.gta4.vr_car_rigid_jump_cm).
  float hip_clamp_m = 0.15f, max_jump_m = 1.0f;
  // reference sanity (CaptureCheck): the head joint at capture vs the frozen seat point (both the head joint in the
  // vehicle frame) at most seat_max_m; without a frozen seat (debug.gta4.vr_car_seat 0 / SA fallback eye) the animated
  // neck over the chain's base parent: horizontal at most lean_max_m, at least neck_min_up_m above it.
  float seat_max_m = 0.15f, lean_max_m = 0.25f, neck_min_up_m = 0.15f;
  // C4: RDR1 VrSeat.h Config follow / leanDeg / twistDeg / tauMs and VrBody.h Config holdS / neckBack / neckDown.
  // follow 0 = the dead-rigid hold (bit-exact, nothing below runs); 1 = RDR1's default (the torso twists toward the
  // HMD heading and leans so the head joint sits under the neck-model target).
  float follow = 0.0f, lean_deg = 30.0f, twist_deg = 40.0f, tau_ms = 80.0f, hold_s = 0.5f;
  float neck_back_m = 0.08f, neck_down_m = 0.075f;
};
// The seat latch (gta4_vr_car_seat_logic.h) for this vehicle + reset serial, published by the camera hook.
enum class SeatState : int { kNone = 0, kOpen = 1, kFrozen = 2 };
struct SeatHint {
  SeatState state = SeatState::kNone;
  V3 local{};  // the frozen seat: the head joint in the vehicle frame (x right, y forward, z up)
};
struct In {
  float dt = 0.0f;
  bool want = false;  // seated driver, first person, control, alive, no drive-by, not entering / leaving (gates)
  bool cut = false;   // ragdoll / dead / not first person / no vehicle anchor: weight 0 at once
  uint32_t vehicle = 0;
  uint64_t serial = 0;  // g_car_reset_serial: a recenter re-captures (as the seat does)
  Mat34 veh;
};
struct State {
  uint32_t vehicle = 0;
  uint64_t serial = 0;
  float weight = 0.0f, elig_s = 0.0f, calm_for_s = 0.0f, speed = 0.0f;
  int held_mode = 0;  // the last non-zero mode (the OFF ramp-out applies with it)
  bool have_p = false, have_ref = false, ref_fallback = false;
  V3 last_p{};
  std::array<Mat34, kMaxChain> ref{};  // chain globals in the vehicle frame
  V3 ref_base{};                       // base parent position in the vehicle frame
  int ref_n = 0;
  uint32_t captures = 0, fallbacks = 0, cuts = 0, mounts = 0;
  // C4 follow (RDR1 VrSeat.h State haveFollow / twist / twistSide / haveAim / aimR / followK / lastHeadNs; reset by a new
  // mount and by a cut, as RDR1 seatStep idle(true)).
  bool have_follow = false, have_aim = false;
  float twist = 0.0f, twist_side = 0.0f, follow_k = 1.0f, since_head_s = 1e9f;
  V3 aim_r{};
};
struct StepOut {
  bool capture = false;  // capture the reference from this frame's native pose (before Apply)
  bool apply = false;
  float weight = 0.0f;
  int mode = 0;  // the mode Apply uses this frame (the held mode while ramping out after a switch to OFF)
};
inline void NewMount(State& s, uint32_t vehicle, uint64_t serial) {
  const uint32_t captures = s.captures, fallbacks = s.fallbacks, cuts = s.cuts, mounts = s.mounts + 1;
  s = State{};
  s.vehicle = vehicle;
  s.serial = serial;
  s.captures = captures;
  s.fallbacks = fallbacks;
  s.cuts = cuts;
  s.mounts = mounts;
}
inline StepOut Step(State& s, const In& in, const Config& c) {
  StepOut o;
  const float dt = std::clamp(std::isfinite(in.dt) ? in.dt : 0.0f, 0.0f, 0.1f);
  if (c.mode == 0) {
    // switched OFF while held = the 0.3 s ramp out with the held mode (same vehicle / serial, no cut); anything
    // else drops the hold at once as before.
    if (s.have_ref && s.weight > 0.0f && s.held_mode > 0 && in.vehicle && in.vehicle == s.vehicle &&
        in.serial == s.serial && !in.cut) {
      s.weight = std::max(0.0f, s.weight - (c.ramp_s > 0.0f ? dt / c.ramp_s : 1.0f));
      if (s.weight > 0.0f) {
        o.weight = s.weight;
        o.apply = true;
        o.mode = s.held_mode;
        return o;
      }
    }
    if (s.vehicle || s.have_ref || s.weight > 0.0f) NewMount(s, 0, in.serial);
    s.weight = 0.0f;
    return o;
  }
  if (in.vehicle != s.vehicle || in.serial != s.serial) NewMount(s, in.vehicle, in.serial);
  s.held_mode = c.mode;
  o.mode = c.mode;
  if (in.vehicle && Finite(in.veh.p)) {
    if (s.have_p && dt > 1e-4f) {
      const float inst = Length(in.veh.p - s.last_p) / dt;
      s.speed += (inst - s.speed) * (1.0f - std::exp(-dt / c.speed_tau));
    }
    s.last_p = in.veh.p;
    s.have_p = true;
  }
  if (in.cut || !in.vehicle) {
    if (s.weight > 0.0f) ++s.cuts;
    s.weight = 0.0f;
    s.have_follow = s.have_aim = false;  // C4: RDR1 seatStep idle(true)
    s.elig_s = 0.0f;
    s.calm_for_s = 0.0f;
    o.weight = 0.0f;
    return o;
  }
  if (in.want) {
    s.elig_s += dt;
    if (!s.have_ref && s.elig_s >= c.seat_window_s) {
      s.calm_for_s = s.speed < c.calm_speed ? s.calm_for_s + dt : 0.0f;
      if (s.calm_for_s >= c.calm_s || s.elig_s >= c.wait_s) {
        o.capture = true;
        s.ref_fallback = s.calm_for_s < c.calm_s;
      }
    }
    if (s.have_ref || o.capture) s.weight = std::min(1.0f, s.weight + (c.ramp_s > 0.0f ? dt / c.ramp_s : 1.0f));
  } else {
    s.elig_s = 0.0f;
    s.calm_for_s = 0.0f;
    s.weight = std::max(0.0f, s.weight - (c.ramp_s > 0.0f ? dt / c.ramp_s : 1.0f));
  }
  o.weight = s.weight;
  o.apply = (s.have_ref || o.capture) && s.weight > 0.0f;
  return o;
}

// is this frame's native pose a sane reference? (why nullptr = yes; else the refusal, retried on later frames by
// the caller: Step keeps asking for a capture every eligible frame until one succeeds).
struct CaptureReport {
  const char* why = nullptr;
  float seat_m = -1.0f;  // head joint vs the frozen seat (-1: no frozen seat)
  V3 neck_base{};        // the neck minus the base parent, vehicle frame
};
inline CaptureReport CaptureCheck(const Chain& c, const Mat34* g, int count, const Mat34& veh, const SeatHint& seat,
                                  const Config& cfg) {
  CaptureReport r;
  if (!c.ok || c.n < 1 || c.base_parent < 0 || c.base_parent >= count || c.head < 0 || c.head >= count) {
    r.why = "CHAIN";
    return r;
  }
  Mat34 v = veh;
  if (!Orthonormalize(v) || !Finite(veh.p)) {
    r.why = "VEHICLE_BASIS";
    return r;
  }
  v.p = veh.p;
  const Mat34 inv = InvRigid(v);
  const int neck = c.bone[size_t(c.n - 1)];
  if (neck < 0 || neck >= count || !Finite(g[c.head].p) || !Finite(g[neck].p) || !Finite(g[c.base_parent].p)) {
    r.why = "CHAIN_BONE";
    return r;
  }
  r.neck_base = Pt(inv, g[neck].p) - Pt(inv, g[c.base_parent].p);
  if (seat.state == SeatState::kOpen) {  // the seat window is still open: wait for the frozen seat
    r.why = "SEAT_OPEN";
    return r;
  }
  if (seat.state == SeatState::kFrozen) {
    r.seat_m = Length(Pt(inv, g[c.head].p) - seat.local);
    if (!std::isfinite(r.seat_m) || r.seat_m > cfg.seat_max_m) r.why = "SEAT_FAR";
    return r;
  }
  const float horiz = std::sqrt(r.neck_base.x * r.neck_base.x + r.neck_base.y * r.neck_base.y);
  if (!std::isfinite(horiz) || horiz > cfg.lean_max_m || !(r.neck_base.z >= cfg.neck_min_up_m)) r.why = "POSE_LEAN";
  return r;
}

// The reference from the native globals g (count bones): the chain and its base parent in the vehicle frame.
// why (optional): the refusal (CHAIN / VEHICLE_BASIS / VEHICLE_HANDED / CHAIN_BONE / CHAIN_HANDED / CHAIN_BASIS / BASE).
inline bool Capture(State& s, const Chain& c, const Mat34* g, int count, const Mat34& veh, const char** why = nullptr) {
  const auto fail = [&](const char* w) {
    if (why) *why = w;
    return false;
  };
  if (!c.ok || c.base_parent < 0 || c.base_parent >= count) return fail("CHAIN");
  Mat34 v = veh;
  if (!Orthonormalize(v)) return fail("VEHICLE_BASIS");
  if (!RightHanded(veh)) return fail("VEHICLE_HANDED");
  v.p = veh.p;
  const Mat34 inv = InvRigid(v);
  std::array<Mat34, kMaxChain> ref{};
  for (int k = 0; k < c.n; ++k) {
    const int b = c.bone[size_t(k)];
    if (b < 0 || b >= count) return fail("CHAIN_BONE");
    if (!RightHanded(g[b])) return fail("CHAIN_HANDED");
    Mat34 m = g[b];
    if (!Orthonormalize(m)) return fail("CHAIN_BASIS");
    m.p = g[b].p;
    ref[size_t(k)] = Mul(inv, m);
  }
  const V3 base = g[c.base_parent].p;
  if (!Finite(base)) return fail("BASE");
  s.ref = ref;
  s.ref_n = c.n;
  s.ref_base = Pt(inv, base);
  s.have_ref = true;
  ++s.captures;
  if (s.ref_fallback) ++s.fallbacks;
  return true;
}

// ============================== C4 follow (RDR1 VrSeat.h follow 1) ==============================
// Ported from RDR1 verbatim (math): SoftLimit / TwistFor / HeadHeading (VrSeat.h:150-172), Fk's shared twist + lean
// (VrSeat.h:178-194: dm = AxisAngle(up x lean, |lean| / spineN) * AxisAngle(up, twist / spineN) applied at every spine
// joint, the neck none), SolveLean (VrSeat.h:197-211: 3 Gauss-Seidel steps over the mean lever, soft knee 0.8),
// VrBody.h neckTarget (913-925: pivot = eye - fwd neckBack - headUp neckDown, target = pivot + heading (neckBack -
// eyeBack)) and seatStep's follow block (VrBody.h:1083-1107: the target smoothed in the rider frame with tauMs, followK
// ramping in with 0.3 s, twist = TwistFor(yaw of the HMD heading against the rider forward) * follow smoothed with
// tauMs; no head this frame: held holdS, then twist and followK relax with 0.3 s; aim = refHead + (target - refHead)
// follow followK).
// GTA IV adaptations (NOT RDR1): the rider frame F is the vehicle's own matrix (up = its up axis, forward = its forward:
// the hold already stores the reference there); the chain FK runs on the held GLOBALS (the reference chain in the
// vehicle frame) instead of RDR1's locals: bone k's axes turn by dm^(min(k+1, spineN)) and its offset from bone k-1 by
// dm^(min(k, spineN)) - the same world result as RDR1's Fk for the same reference; the native weight blend stays the
// one (axes / position lerp toward the followed target); no HORSE CAM FWD term; RDR1's ik.smoothFwd (the head-up
// fallback looking straight up / down) is the vehicle forward.
struct Quat {
  float x = 0, y = 0, z = 0, w = 1;
};
inline Quat QMul(Quat a, Quat b) {  // RDR1 A::operator*(Quat, Quat)
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline V3 Normalize(V3 a, V3 fallback) {
  const float l = Length(a);
  return l > 1e-8f ? a * (1.0f / l) : fallback;
}
inline V3 QRotate(Quat q, V3 v) {  // RDR1 A::Rotate
  const V3 u{q.x, q.y, q.z};
  const V3 t = Cross(u, v) * 2.0f;
  return v + t * q.w + Cross(u, t);
}
inline Quat AxisAngle(V3 axis, float radians) {  // RDR1 A::AxisAngle
  const V3 n = Normalize(axis, {0, 0, 1});
  const float s = std::sin(0.5f * radians);
  return {n.x * s, n.y * s, n.z * s, std::cos(0.5f * radians)};
}
constexpr float kDegToRad = 0.017453292519943295f;
inline float SmoothFactor(float dt, float tau) { return tau <= 0 ? 1.0f : 1.0f - std::exp(-std::max(dt, 0.0f) / tau); }
// RDR1 A::SignedAngleAbout: yaw (radians, right-hand about up) of `to` relative to `from` on the plane normal to up.
inline float SignedAngleAbout(V3 from, V3 to, V3 up) {
  const V3 u = Normalize(up, {0, 0, 1});
  V3 f = from - u * Dot(from, u), t = to - u * Dot(to, u);
  if (Length(f) < 1e-5f || Length(t) < 1e-5f) return 0.f;
  f = Normalize(f, {0, 1, 0});
  t = Normalize(t, {0, 1, 0});
  return std::atan2(Dot(Cross(f, t), u), Dot(f, t));
}
// VrSeat.h SoftLimit.
inline float SoftLimit(float len, float max_len, float knee) {
  if (!(max_len > 0.f)) return 0.f;
  const float k = std::clamp(knee, 0.f, .99f) * max_len;
  if (len <= k) return len;
  const float r = max_len - k;
  return k + r * std::tanh((len - k) / r);
}
// VrSeat.h HeadHeading.
inline V3 HeadHeading(V3 head_fwd, V3 up, V3 fallback) {
  const V3 fw = Normalize(head_fwd, fallback);
  const V3 h = fw - up * Dot(fw, up);
  return Length(h) < .1f ? fallback : Normalize(h, fallback);
}
// VrSeat.h TwistFor.
inline float TwistFor(float yaw, float max_twist, float& side_mem, bool& clamped) {
  if (!std::isfinite(yaw)) {
    clamped = false;
    return 0.f;
  }
  const float a = std::fabs(yaw), sgn = a > 150.f * kDegToRad && side_mem != 0.f ? side_mem : yaw < 0.f ? -1.f : 1.f;
  side_mem = sgn;
  clamped = a > max_twist;
  return sgn * SoftLimit(a, max_twist, .8f);
}
// VrBody.h neckTarget (upm 1: GTA IV is in metres).
inline bool NeckTarget(V3 eye, V3 head_fwd, V3 up_in, V3 smooth_fwd, float eye_back, const Config& c, V3& out) {
  const V3 up = Normalize(up_in, {0, 0, 1});
  const V3 fw = Normalize(head_fwd, {0, 1, 0});
  V3 hu = up - fw * Dot(fw, up);
  if (Length(hu) < .1f) {
    hu = smooth_fwd - up * Dot(smooth_fwd, up);
    if (Length(hu) < 1e-3f) hu = up;
  }
  hu = Normalize(hu, up);
  V3 heading = fw - up * Dot(fw, up);
  if (Length(heading) < .1f) heading = smooth_fwd - up * Dot(smooth_fwd, up);
  heading = Normalize(heading, {0, 1, 0});
  const V3 pivot = eye - fw * c.neck_back_m - hu * c.neck_down_m;
  out = pivot + heading * (c.neck_back_m - eye_back);
  return Finite(out);
}
// The chain FK on held globals: t[k] = the chain targets (world), head_local = the head joint in the neck's frame.
// twist (rad about up) and lean (horizontal, length rad) shared by the spineN = n - 1 spine joints.
inline void FollowFk(int n, const Mat34* t, V3 head_local, V3 up, float twist, V3 lean, Mat34* out, V3& head) {
  const int spine_n = n - 1;
  const float ll = Length(lean), share = spine_n > 0 ? 1.f / float(spine_n) : 0.f;
  const V3 axis = ll > 1e-6f ? Normalize(Cross(up, lean), {1, 0, 0}) : V3{1, 0, 0};
  const Quat dm = QMul(AxisAngle(axis, ll * share), AxisAngle(up, twist * share));  // twist first, then the lean
  std::array<Quat, kMaxChain + 1> pw{};  // pw[j] = dm^j
  for (int j = 1; j <= spine_n && j <= kMaxChain; ++j) pw[size_t(j)] = QMul(dm, pw[size_t(j - 1)]);
  const auto rot = [&](int j, V3 v) { return QRotate(pw[size_t(std::clamp(j, 0, spine_n))], v); };
  for (int k = 0; k < n; ++k) {
    const int ra = std::min(k + 1, spine_n);  // bone k's own axes (the neck: dm^spineN, it adds none)
    Mat34 o;
    o.r = rot(ra, t[k].r);
    o.f = rot(ra, t[k].f);
    o.u = rot(ra, t[k].u);
    o.p = k == 0 ? t[0].p : out[k - 1].p + rot(std::min(k, spine_n), t[k].p - t[k - 1].p);
    out[k] = o;
  }
  head = Pt(out[n - 1], head_local);
}
// VrSeat.h SolveLean on FollowFk.
inline V3 SolveLean(int n, const Mat34* t, V3 head_local, V3 up, float twist, V3 target, float max_lean, bool& clamped) {
  clamped = false;
  std::array<Mat34, kMaxChain> o{};
  V3 head{};
  FollowFk(n, t, head_local, up, twist, {}, o.data(), head);
  const int spine_n = n - 1;
  float lever = 0.f;
  for (int k = 0; k < spine_n; ++k) lever += Dot(head - o[size_t(k)].p, up);
  lever /= float(std::max(spine_n, 1));
  if (!(lever > 1e-3f) || !(max_lean > 0.f)) return {};
  V3 lean{};
  for (int it = 0; it < 3; ++it) {
    V3 e = target - head;
    e = e - up * Dot(e, up);
    lean = lean + e * (1.f / lever);
    const float l = Length(lean);
    if (!std::isfinite(l)) return {};
    if (l > max_lean) clamped = true;
    if (l > max_lean * .8f) lean = lean * (SoftLimit(l, max_lean, .8f) / l);
    if (it < 2) FollowFk(n, t, head_local, up, twist, lean, o.data(), head);
  }
  return lean;
}
// This frame's VR head (the camera hook: the eye in world, the HMD forward, the eye's forward offset = RDR1 BODY BACK).
struct FollowIn {
  bool head_ok = false;
  V3 eye{}, head_fwd{};
  float eye_back = 0.0f;
};
struct FollowReport {
  bool ran = false, twist_clamped = false, lean_clamped = false, have_target = false;
  float twist_deg = 0.0f, lean_deg = 0.0f, neck_err_cm = -1.0f;
  // the neck joint (the collapse stump) against the eye, after the hold + follow (RDR1 stumpBelow / stumpBehind, cm):
  // below the eye along up, behind the eye along the HMD heading (negative = IN FRONT of the eye), horizontal distance.
  bool stump = false;
  float stump_below_cm = 0.0f, stump_behind_cm = 0.0f, stump_horiz_cm = 0.0f;
};
// The follow step on the chain targets t[0..n) (world, the reference held in the vehicle frame), before the weight blend.
// v = the vehicle frame (orthonormal), head_local = the head joint in the native neck frame.
inline void FollowStep(State& s, const Config& c, const FollowIn& fin, float dt, const Mat34& v, int n, Mat34* t,
                       V3 head_local, FollowReport& rep) {
  if (!(c.follow > 0.0f) || n < 2) return;
  rep.ran = true;
  dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
  const V3 up = v.u, fwd = v.f;
  std::array<Mat34, kMaxChain> o{};
  V3 ref_head{};
  FollowFk(n, t, head_local, up, 0.f, {}, o.data(), ref_head);  // the rigid reference
  V3 target{}, heading = fwd;
  bool have_target = false;
  if (fin.head_ok && Finite(fin.eye) && Finite(fin.head_fwd)) {
    heading = HeadHeading(fin.head_fwd, up, fwd);
    have_target = NeckTarget(fin.eye, fin.head_fwd, up, fwd, fin.eye_back, c, target);
  }
  rep.have_target = have_target;
  bool tc = false, lc = false;
  if (have_target) {
    const V3 tr = Pt(InvRigid(v), target);
    const float k = s.have_aim ? SmoothFactor(dt, c.tau_ms * .001f) : 1.f;
    s.aim_r = s.have_aim ? s.aim_r + (tr - s.aim_r) * k : tr;
    s.follow_k = s.have_aim ? s.follow_k + (1.f - s.follow_k) * SmoothFactor(dt, .3f) : 1.f;
    s.have_aim = true;
    const float twist_want =
        TwistFor(SignedAngleAbout(fwd, heading, up), c.twist_deg * kDegToRad, s.twist_side, tc) * c.follow;
    s.twist += (twist_want - s.twist) * (s.have_follow ? k : 1.f);
    s.have_follow = true;
    s.since_head_s = 0.0f;
  } else {
    s.since_head_s += dt;
    if (!(s.have_aim && s.since_head_s < c.hold_s)) {
      const float k = SmoothFactor(dt, .3f);
      s.twist -= s.twist * k;
      s.follow_k -= s.follow_k * k;
    }
  }
  if (!std::isfinite(s.twist) || !Finite(s.aim_r) || !std::isfinite(s.follow_k)) {
    s.twist = 0.f;
    s.aim_r = {};
    s.follow_k = 1.f;
    s.have_follow = s.have_aim = false;
  }
  V3 lean{};
  if (s.have_aim) {
    const V3 aim = ref_head + (Pt(v, s.aim_r) - ref_head) * (c.follow * std::clamp(s.follow_k, 0.f, 1.f));
    lean = SolveLean(n, t, head_local, up, s.twist, aim, c.lean_deg * kDegToRad, lc);
  }
  V3 head{};
  FollowFk(n, t, head_local, up, s.twist, lean, o.data(), head);
  bool finite = Finite(head);
  for (int k = 0; k < n; ++k) finite = finite && Finite(o[size_t(k)]);
  if (!finite) return;  // the targets stay the rigid reference
  for (int k = 0; k < n; ++k) t[k] = o[size_t(k)];
  rep.twist_clamped = tc;
  rep.lean_clamped = lc;
  rep.twist_deg = s.twist / kDegToRad;
  rep.lean_deg = Length(lean) / kDegToRad;
  if (have_target) {
    V3 e = head - target;
    e = e - up * Dot(e, up);
    rep.neck_err_cm = Length(e) * 100.0f;
  }
}
// The stump report (any mode): the neck joint g_neck against the eye.
inline void StumpReport(V3 neck, const FollowIn& fin, V3 up, V3 fallback_fwd, FollowReport& rep) {
  if (!fin.head_ok || !Finite(fin.eye) || !Finite(neck)) return;
  const V3 heading = HeadHeading(fin.head_fwd, up, fallback_fwd);
  const V3 d = fin.eye - neck;
  rep.stump = true;
  rep.stump_below_cm = Dot(d, up) * 100.0f;
  rep.stump_behind_cm = Dot(d, heading) * 100.0f;
  const V3 h = d - up * Dot(d, up);
  rep.stump_horiz_cm = Length(h) * 100.0f;
}

struct ApplyReport {
  bool ok = false;
  const char* why = "NOT_RUN";
  float hip_shift_m = 0.0f;   // applied hip shift length
  float chain_move_m = 0.0f;  // largest chain-bone move (native -> held)
  int carried = 0;
};
// Writes the held chain (blended by w from the native pose), carries the subtree rigidly with its chain bone; mode 2
// first adds the hip shift to every global. Fail closed: nothing is written when a check fails.
// C4: with cfg.follow > 0 and follow_state / fin given, the targets first take RDR1's follow (FollowStep: twist + lean
// toward the VR head; follow_state = the same State, its follow fields), and frep gets the follow and stump numbers.
// follow 0 (or no follow_state) = the hold, bit-exact.
inline ApplyReport Apply(const State& s, const Chain& c, Mat34* g, int count, const Mat34& veh, float w, const Config& cfg,
                         State* follow_state = nullptr, const FollowIn* fin = nullptr, float dt = 0.0f,
                         FollowReport* frep = nullptr) {
  ApplyReport r;
  if (!s.have_ref || !c.ok || s.ref_n != c.n || c.base_parent < 0 || c.base_parent >= count) {
    r.why = "NO_REF";
    return r;
  }
  w = std::clamp(w, 0.0f, 1.0f);
  if (!(w > 0.0f)) {
    r.why = "ZERO_WEIGHT";
    return r;
  }
  Mat34 v = veh;
  if (!Orthonormalize(v)) {
    r.why = "VEHICLE_BASIS";
    return r;
  }
  if (!RightHanded(veh)) {
    r.why = "VEHICLE_HANDED";
    return r;
  }
  v.p = veh.p;
  if (!Finite(v.p)) {
    r.why = "VEHICLE_BASIS";
    return r;
  }
  // hip shift (RDR1 steady::apply: one vector added to every global)
  V3 shift{};
  if (cfg.mode >= 2) {
    const V3 d = Pt(v, s.ref_base) - g[c.base_parent].p;
    const float l = Length(d);
    if (!std::isfinite(l) || l > cfg.max_jump_m) {
      r.why = "HIP_JUMP";
      return r;
    }
    shift = (l > cfg.hip_clamp_m ? d * (cfg.hip_clamp_m / l) : d) * w;
  }
  std::array<Mat34, kMaxChain> old{}, held{}, tgt{};
  for (int k = 0; k < c.n; ++k) {
    const int b = c.bone[size_t(k)];
    if (b < 0 || b >= count || !Finite(g[b])) {
      r.why = "CHAIN_BONE";
      return r;
    }
    if (!RightHanded(g[b])) {
      r.why = "CHAIN_HANDED";
      return r;
    }
    Mat34 o = g[b];
    o.p = o.p + shift;
    Mat34 on = o;
    if (!Orthonormalize(on)) {
      r.why = "CHAIN_BASIS";
      return r;
    }
    on.p = o.p;
    old[size_t(k)] = on;
    const Mat34 t = Mul(v, s.ref[size_t(k)]);
    const float move = Length(t.p - on.p);
    if (!std::isfinite(move) || move > cfg.max_jump_m) {
      r.why = "CHAIN_JUMP";
      return r;
    }
    r.chain_move_m = std::max(r.chain_move_m, move);
    tgt[size_t(k)] = t;
  }
  const bool follow = cfg.follow > 0.0f && follow_state && fin;
  if (follow || frep) {
    FollowReport scratch;
    FollowReport& fr = frep ? *frep : scratch;
    if (follow) {
      const int hb = c.head;
      if (hb >= 0 && hb < count && Finite(g[hb].p)) {
        const V3 head_local = Pt(InvRigid(old[size_t(c.n - 1)]), g[hb].p + shift);
        FollowStep(*follow_state, cfg, *fin, dt, v, c.n, tgt.data(), head_local, fr);
      }
    }
  }
  for (int k = 0; k < c.n; ++k) {
    const Mat34& on = old[size_t(k)];
    const Mat34& t = tgt[size_t(k)];
    Mat34 h;
    h.r = on.r + (t.r - on.r) * w;
    h.f = on.f + (t.f - on.f) * w;
    h.u = on.u + (t.u - on.u) * w;
    if (!Orthonormalize(h)) h = w >= 0.5f ? t : on;
    h.p = on.p + (t.p - on.p) * w;
    held[size_t(k)] = h;
  }
  // all checks passed: write
  if (cfg.mode >= 2) {
    for (int i = 0; i < count; ++i) g[i].p = g[i].p + shift;
    r.hip_shift_m = Length(shift);
  }
  std::array<Mat34, kMaxChain> delta{};
  for (int k = 0; k < c.n; ++k) {
    delta[size_t(k)] = Mul(held[size_t(k)], InvRigid(old[size_t(k)]));
    g[c.bone[size_t(k)]] = held[size_t(k)];
  }
  for (int j = 0; j < c.sub_count; ++j) {
    const int i = c.sub[size_t(j)];
    if (i < 0 || i >= count) continue;
    g[i] = Mul(delta[size_t(c.anchor[size_t(j)])], g[i]);
    ++r.carried;
  }
  if (frep && fin) StumpReport(g[c.bone[size_t(c.n - 1)]].p, *fin, v.u, v.f, *frep);
  r.ok = true;
  r.why = "OK";
  return r;
}

}  // namespace gta4_vr_rigid
