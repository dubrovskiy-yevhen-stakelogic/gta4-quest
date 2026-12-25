// SWIM STROKES: the San Andreas VR stroke recogniser and its water drag (gta4_vr_swim_motion.h, verbatim) on GTA IV's
// swimming ped. Pure logic, no guest memory (host tests: run_vr_swim_tests.sh).
//
// What differs from San Andreas, and why:
//  - DIVING OFF (and always at the surface): a stroke drives him level along the gaze's heading with its full strength
//    whatever the pitch and the vertical speed stays the game's. SA's lift / sink / dive part is gta4_vr_dive_logic.h.
//  - The left stick still swims the game's own way: while it is pushed the strokes do not touch the velocity.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "gta4_vr_swim_motion.h"

namespace gta4_vr_swim {

using savr::swimming::motion::Strokes;
using savr::swimming::motion::Vec;

// v rotated by the unit quaternion q (x, y, z, w).
inline Vec Rotate(const float q[4], Vec v) {
  const Vec u{q[0], q[1], q[2]};
  const auto cross = [](Vec a, Vec b) { return Vec{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
  const Vec t = cross(u, v) * 2.0f;
  return v + t * q[3] + cross(u, t);
}

// One new head pose: the stroke impulse (m/s) since the last one. The hands are given in the head's VIEW space
// (quest_xr::HeadPose); SA recognises in tracking axes relative to the head, so a turning head makes no stroke.
struct Sampler {
  Strokes strokes;
  int64_t last_ns = 0;
  float support = 0.0f;  // SA's g_support: the sculling's lift, smoothed over 0.22 s
  float pitch_z = 0.0f;  // the gaze's vertical part (tracking space is Y up)
  bool hands = false;    // a tracked hand
  void Reset() { *this = Sampler{}; }
  float Update(int64_t display_ns, const float head_q[4], const float hand_view[2][3], const bool hand_valid[2]) {
    const float dt = last_ns > 0 ? float(double(display_ns - last_ns) * 1e-9) : 0.0f;
    if (last_ns > 0 && display_ns <= last_ns) return 0.0f;  // the same pose again
    last_ns = display_ns;
    Vec relative[2];
    for (int i = 0; i < 2; ++i) relative[i] = Rotate(head_q, {hand_view[i][0], hand_view[i][1], hand_view[i][2]});
    const Vec forward = Rotate(head_q, {0.0f, 0.0f, -1.0f});
    const auto effort = strokes.Update(relative, hand_valid, forward, dt);
    const float impulse = effort.impulse;
    support = dt > 0.0f && dt <= 0.1f ? support + (effort.support - support) * (1.0f - std::exp(-dt / 0.22f)) : 0.0f;
    pitch_z = std::clamp(forward.y, -1.0f, 1.0f);
    hands = hand_valid[0] || hand_valid[1];
    return dt > 0.0f && dt <= 0.1f && std::isfinite(impulse) ? impulse : 0.0f;
  }
};

struct V2 {
  float x = 0.0f, y = 0.0f;
};
inline float Len(V2 v) { return std::sqrt(v.x * v.x + v.y * v.y); }

constexpr float kStopSpeed = 0.05f;    // glide slower than this = the game's water again
constexpr float kBlockedShare = 0.5f;  // the body goes slower than this share of what we asked for ...
constexpr float kBlockedTime = 0.1f;   // ... for this long = it hit something

// The glide: SA's drag + impulse, every physics substep. The result `v` is the level velocity the game's own swimming
// controller is asked for (it pulls the body there at up to 30 m/s^2). It is remembered here and not read back from the
// body, whose speed the water has already bitten into, except when the body clearly did not follow (a wall, a boat).
struct Glide {
  bool on = false;
  V2 v;
  float blocked = 0.0f;
  void Reset() { *this = Glide{}; }
  // impulse (m/s) along the unit direction dir; body = the ped's velocity now. False: no glide.
  bool Step(float impulse, V2 dir, V2 body, float dt) {
    if (!(dt > 0.0f && dt <= 0.1f) || !std::isfinite(body.x + body.y) || !std::isfinite(impulse + dir.x + dir.y)) {
      Reset();
      return false;
    }
    if (!on) {
      if (!(impulse > 0.0f)) return false;
      on = true;
      v = body;
    } else {
      const float want = Len(v);
      const float along = want > 1e-4f ? (body.x * v.x + body.y * v.y) / want : 0.0f;
      blocked = want > 0.3f && along < kBlockedShare * want ? blocked + dt : 0.0f;
      if (blocked >= kBlockedTime) v = body, blocked = 0.0f;
    }
    float vertical = 0.0f;
    const Vec next = savr::swimming::motion::Advance({v.x, v.y, 0.0f}, {dir.x * impulse, dir.y * impulse, 0.0f}, vertical,
                                                     0.0f, dt, 0.0f, false);
    v = {next.x, next.y};
    if (Len(v) < kStopSpeed && !(impulse > 0.0f)) Reset();
    return on;
  }
};

// The local velocity (a along the ped's right axis, b along its forward axis) whose level world velocity is v; the axes'
// level parts are r and f. False: the ped lies too steep for it.
inline bool ToLocal(V2 v, V2 r, V2 f, V2* out) {
  const float det = r.x * f.y - r.y * f.x;
  if (!(std::fabs(det) > 0.3f)) return false;
  *out = {(v.x * f.y - v.y * f.x) / det, (r.x * v.y - r.y * v.x) / det};
  return std::isfinite(out->x + out->y);
}

// Strokes only for a free swimmer in the first person view.
struct GateIn {
  bool enabled = false, swimming = false, first_person = false, control = false, menu = false, paused = false;
  bool ragdoll = false, climbing = false, stick = false, head = false;
  bool holding = false;  // a hand holds an edge (gta4_vr_climb.h)
};
inline uint32_t Gate(const GateIn& g) {
  uint32_t m = 0;
  if (!g.enabled) m |= 1u;
  if (!g.swimming) m |= 2u;
  if (!g.first_person) m |= 4u;
  if (!g.control) m |= 8u;
  if (g.menu) m |= 16u;
  if (g.paused) m |= 32u;
  if (g.ragdoll) m |= 64u;
  if (g.climbing) m |= 128u;
  if (g.stick) m |= 256u;
  if (!g.head) m |= 512u;
  if (g.holding) m |= 1024u;
  return m;
}

}  // namespace gta4_vr_swim
