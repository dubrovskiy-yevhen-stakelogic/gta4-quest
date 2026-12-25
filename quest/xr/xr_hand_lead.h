// The controller pose the game sees (pure, std only; host test quest/vr/tests/vr_tremor_tests.cpp, bash
// quest/vr/tests/run_vr_tremor_tests.sh).
//
// RDR1 (runtime/XrHarness.cpp locateHands(predictedDisplayTime)) reads the grips at the display time of the XR frame and
// never asks the runtime for a later pose; only the head is predicted further (VIEW AHEAD). Asking the runtime for the
// grip up to 60 ms past the display time multiplies the measured angular velocity and acceleration by that lead: the
// 4-12 Hz tremor of a hand that only holds a gun becomes tens of times larger, and the wrist, the gun and the arm chain
// follow it.
//  * The base pose is the runtime's grip pose at the display time, in LOCAL (never relative to a head pose of another
//    time: head motion would leak into the hand).
//  * LeadStep adds OUR lead from a low-passed velocity, and only while the hand really travels: a gate on the filtered
//    speed and on its coherence (|mean velocity| / mean |velocity|: ~1 in a swing, ~0 in a shake) keeps a tremor or a shake
//    at gain ~1 and lets a deliberate swing keep the lead it had.
//  * SteadyStep is the scope's steadying: a low-pass whose time constant grows with the magnification and collapses with
//    the error, so the lag stays bounded. The lens, the wrist, the gun and the shot all read the steadied pose.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace quest_hand_lead {

struct V {
  float x = 0.f, y = 0.f, z = 0.f;
};
inline V Add(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V Sub(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V Mul(V a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Len(V a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
inline V Cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
struct Q {
  float x = 0.f, y = 0.f, z = 0.f, w = 1.f;
};
inline Q Conj(Q q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Q Mul(Q a, Q b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Q Normalized(Q q) {
  const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return l > 1e-6f ? Q{q.x / l, q.y / l, q.z / l, q.w / l} : Q{};
}
inline V Rotate(Q q, V v) {
  const V u{q.x, q.y, q.z}, t = Mul(Cross(u, v), 2.f);
  return Add(Add(v, Mul(t, q.w)), Cross(u, t));
}
// Rotation vector (axis * angle, radians) <-> quaternion, the short way.
inline V Log(Q q) {
  if (q.w < 0.f) q = {-q.x, -q.y, -q.z, -q.w};
  const V v{q.x, q.y, q.z};
  const float s = Len(v);
  return s < 1e-7f ? Mul(v, 2.f) : Mul(v, 2.f * std::atan2(s, q.w) / s);
}
inline Q Exp(V r) {
  const float a = Len(r);
  if (a < 1e-7f) return Normalized({r.x * .5f, r.y * .5f, r.z * .5f, 1.f});
  const float s = std::sin(a * .5f) / a;
  return {r.x * s, r.y * s, r.z * s, std::cos(a * .5f)};
}
inline float AngleDeg(Q a, Q b) { return Len(Log(Mul(b, Conj(a)))) * 57.29578f; }

struct Pose {
  V p;
  Q q;
};
inline bool Finite(const Pose& a) {
  return std::isfinite(a.p.x + a.p.y + a.p.z) && std::isfinite(a.q.x + a.q.y + a.q.z + a.q.w);
}
// A LOCAL pose in the frame of a head pose (VIEW), the form HeadPose carries.
inline Pose ToView(const Pose& head, const Pose& local) {
  const Q inv = Conj(head.q);
  return {Rotate(inv, Sub(local.p, head.p)), Normalized(Mul(inv, local.q))};
}

inline float Ramp(float x, float a, float b) {
  const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
  return t * t * (3.f - 2.f * t);
}

// ---- the lead ----
struct LeadConfig {
  float tau_s = 0.06f;                      // velocity low-pass
  float w0 = 60.f, w1 = 220.f;              // deg/s of the filtered velocity: no lead .. full lead
  float v0 = 0.20f, v1 = 0.80f;             // m/s
  float c0 = 0.65f, c1 = 0.92f;             // coherence of the velocity: a shake .. a swing
  float max_deg = 25.f, max_m = 0.08f;      // the lead never moves the hand farther than this
  float gap_s = 0.10f;                      // a longer gap restarts the velocity
};
struct LeadState {
  bool have = false;
  int64_t ns = 0;
  Pose last;
  V w, v;                                   // filtered velocities (rad/s, m/s; LOCAL)
  float aw = 0.f, av = 0.f;                 // the filtered speeds (the coherence's denominator)
};
// at: the grip at `ns` (the display time); lead_s: how far past it the frame's head was predicted.
inline Pose LeadStep(LeadState& s, const Pose& at, int64_t ns, float lead_s, const LeadConfig& c = {}) {
  const float dt = float(double(ns - s.ns) * 1e-9);
  if (!s.have || !(dt > 0.f) || dt > c.gap_s) {
    if (!(s.have && ns == s.ns)) s = LeadState{true, ns, at, {}, {}, 0.f, 0.f};
  } else {
    const float k = 1.f - std::exp(-dt / c.tau_s);
    const V w = Mul(Log(Mul(at.q, Conj(s.last.q))), 1.f / dt), v = Mul(Sub(at.p, s.last.p), 1.f / dt);
    s.w = Add(s.w, Mul(Sub(w, s.w), k));
    s.v = Add(s.v, Mul(Sub(v, s.v), k));
    s.aw += (Len(w) - s.aw) * k;
    s.av += (Len(v) - s.av) * k;
    s.last = at;
    s.ns = ns;
  }
  if (!(lead_s > 0.f)) return at;
  const auto step = [&](V vel, float sum, float lo, float hi, float limit) {
    const float speed = Len(vel), coherence = sum > 1e-6f ? speed / sum : 0.f;
    const float d = std::min(speed * lead_s * Ramp(speed, lo, hi) * Ramp(coherence, c.c0, c.c1), limit);
    return speed > 1e-6f ? Mul(vel, d / speed) : V{};
  };
  constexpr float kRad = 3.14159265f / 180.f;
  Pose o;
  o.q = Normalized(Mul(Exp(step(s.w, s.aw, c.w0 * kRad, c.w1 * kRad, c.max_deg * kRad)), at.q));
  o.p = Add(at.p, step(s.v, s.av, c.v0, c.v1, c.max_m));
  return o;
}

// ---- the scope's steadying ----
struct SteadyConfig {
  float tau_per_zoom_s = 0.045f;            // 4x: 180 ms at rest
  float err_deg = 2.4f;                     // the error, divided by the zoom, at which the time constant halves
  float err_m = 0.012f;
  float blend_s = 0.25f;                    // in / out
};
struct SteadyState {
  bool have = false;
  int64_t ns = 0;
  Pose f;
  float w = 0.f;                            // 0 = the pose as it is, 1 = steadied
};
inline Pose SteadyStep(SteadyState& s, const Pose& in, int64_t ns, bool on, float zoom, const SteadyConfig& c = {}) {
  const float dt = float(double(ns - s.ns) * 1e-9);
  if (!s.have || !(dt >= 0.f) || dt > .1f) {
    s = SteadyState{true, ns, in, 0.f};
    return in;
  }
  s.ns = ns;
  s.w = std::clamp(s.w + (on ? dt : -dt) / c.blend_s, 0.f, 1.f);
  if (s.w <= 0.f) {
    s.f = in;
    return in;
  }
  zoom = std::clamp(zoom, 1.f, 15.f);
  const auto gain = [&](float err, float half) {
    const float r = err / half;
    return 1.f - std::exp(-dt * (1.f + r * r) / (c.tau_per_zoom_s * zoom));
  };
  const V e = Log(Mul(in.q, Conj(s.f.q))), d = Sub(in.p, s.f.p);
  s.f.q = Normalized(Mul(Exp(Mul(e, gain(Len(e) * 57.29578f, c.err_deg / zoom))), s.f.q));
  s.f.p = Add(s.f.p, Mul(d, gain(Len(d), c.err_m)));
  const float b = s.w * s.w * (3.f - 2.f * s.w);
  return {Add(in.p, Mul(Sub(s.f.p, in.p), b)), Normalized(Mul(Exp(Mul(Log(Mul(s.f.q, Conj(in.q))), b)), in.q))};
}

// ---- the 5 s line: what the runtime's own prediction would have done against ours ----
struct LeadStats {
  uint32_t n = 0;
  float runtime_deg = 0.f, ours_deg = 0.f;  // max turn past the display-time pose
  float runtime_mm = 0.f, ours_mm = 0.f;
  double runtime_sum = 0.0, ours_sum = 0.0;
};
inline void NoteLead(LeadStats& s, const Pose& at, const Pose& runtime, const Pose& ours) {
  const float r = AngleDeg(at.q, runtime.q), o = AngleDeg(at.q, ours.q);
  ++s.n;
  s.runtime_deg = std::max(s.runtime_deg, r);
  s.ours_deg = std::max(s.ours_deg, o);
  s.runtime_mm = std::max(s.runtime_mm, Len(Sub(runtime.p, at.p)) * 1000.f);
  s.ours_mm = std::max(s.ours_mm, Len(Sub(ours.p, at.p)) * 1000.f);
  s.runtime_sum += r;
  s.ours_sum += o;
}

}  // namespace quest_hand_lead
