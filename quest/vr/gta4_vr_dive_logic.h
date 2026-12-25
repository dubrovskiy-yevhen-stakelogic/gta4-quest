// DIVING: San Andreas' water rules in all three axes (gta4_vr_swim_motion.h Advance, verbatim) for GTA IV's swimming
// ped. Pure logic, no guest memory (host tests: run_vr_swim_tests.sh).
//
// San Andreas: still hands sink 0.22 m/s, sculling arms lift, a stroke pushes along the gaze (down too), and nothing throws the
// swimmer out of the water. GTA IV keeps its own swim task: at the surface its state 0 (a spring at level - 0.5 m, the left
// stick, the climb-out) stays in charge and only the level glide is ours; under water its unused state 5 takes our velocity.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "gta4_vr_swim_logic.h"

namespace gta4_vr_swim {

using savr::swimming::motion::Advance;
using savr::swimming::motion::Finite;
using savr::swimming::motion::Length;
using savr::swimming::motion::SupportForGaze;

constexpr float kSurfaceLine = 0.55f;    // SA: the body's origin comes up to level - 0.55 m
constexpr float kNeutralSupport = 0.22f / 0.65f;  // the lift that cancels Advance's sinking
constexpr float kLeaveSpeed = -0.10f;    // sinking faster than this ...
constexpr float kLeaveTime = 0.35f;      // ... for this long at the surface = he goes under
constexpr float kArriveGap = 0.10f;      // this close to the surface line, not sinking ...
constexpr float kArriveTime = 0.25f;     // ... for this long = the game's surface swimming again
constexpr float kStickArriveGap = 0.25f; // with the stick pushed the surface takes him sooner
constexpr float kFloorGap = 1.0f;        // the origin stays this far over the bed (nearer = he would stand)
constexpr float kMaxDepth = 20.0f;       // no deeper than this under the surface
constexpr float kStickAccel = 1.5f;      // m/s^2: the stick under water (1.3 m/s against the drag)
constexpr float kRiseSpeed = 1.0f;       // m/s: taken over while deep (third person, no control): up without a shot

// Who may move him now.
enum class DiveMode : uint8_t {
  kFree,     // strokes, sinking, stick
  kHold,     // the VR menu / no head pose / a hand on an edge: stay where he is
  kRelease,  // row off, no control, not first person: come up slowly, then the game's swimming
  kAbort,    // ragdoll, climbing: the game has him at once
};
// gate = gta4_vr_swim::Gate bits; the stick (256) does not close the dive.
inline DiveMode ModeOf(uint32_t gate, bool diving) {
  if (gate & (64u | 128u)) return DiveMode::kAbort;
  if (!diving || (gate & (1u | 4u | 8u))) return DiveMode::kRelease;
  if (gate & (16u | 32u | 512u | 1024u)) return DiveMode::kHold;
  return DiveMode::kFree;
}

struct DiveIn {
  DiveMode mode = DiveMode::kRelease;
  float dt = 0.0f;
  Vec gaze{1.0f, 0.0f, 0.0f};  // world, unit
  float impulse = 0.0f;        // m/s, one stroke sample along the gaze
  float support = 0.0f;        // SA's smoothed sculling
  bool hands = false;          // a tracked hand
  float stick[2] = {};         // x right, y forward; {0,0} = still
  Vec body;                    // the ped's velocity
  float z = 0.0f, level = 0.0f;
  bool level_ok = false;
  float ground = 0.0f;
  bool ground_ok = false;
};

struct Diver {
  bool under = false;
  Vec v;                 // what we ask for (remembered: the water bites into the body's own speed)
  float vertical = 0.0f;  // SA's g_vertical
  float leave = 0.0f, arrive = 0.0f, lost = 0.0f, blocked = 0.0f, blocked_z = 0.0f;
  void Reset() { *this = Diver{}; }

  // One physics substep. True: he is under water, ask the game's state 5 for `v`. False: the surface (state 0).
  bool Step(const DiveIn& in) {
    if (!(in.dt > 0.0f && in.dt <= 0.1f) || !Finite(in.body) || !Finite(in.gaze) || !std::isfinite(in.z + in.impulse + in.support)) {
      if (!under) Reset();
      else v = {}, vertical = 0.0f;
      return under;
    }
    if (in.mode == DiveMode::kAbort) return Reset(), false;
    lost = in.level_ok ? 0.0f : lost + in.dt;
    if (lost > 0.5f) return Reset(), false;  // no water here any more
    const float gap = in.level_ok ? in.level - kSurfaceLine - in.z : 1.0f;
    if (!under) return Surface(in, gap);
    if (in.mode == DiveMode::kHold) {
      v = {}, vertical = 0.0f;
      return true;
    }
    Blocked(in);
    const bool stick = in.stick[0] != 0.0f || in.stick[1] != 0.0f;
    const bool floor = in.ground_ok && in.z - in.ground < kFloorGap;
    if (in.mode == DiveMode::kRelease) {
      const float k = std::exp(-1.15f * in.dt);
      vertical = std::min(kRiseSpeed, vertical + 2.0f * in.dt);
      v = {v.x * k, v.y * k, std::min(vertical, std::max(0.0f, gap / in.dt))};
    } else {
      Vec push = in.gaze * in.impulse;
      if (stick) {
        const float l = std::max(1e-3f, std::sqrt(in.gaze.x * in.gaze.x + in.gaze.y * in.gaze.y));
        push = push + (in.gaze * in.stick[1] + Vec{in.gaze.y / l, -in.gaze.x / l, 0.0f} * in.stick[0]) * (kStickAccel * in.dt);
      }
      v = Advance(v, push, vertical, Lift(in, stick), in.dt, gap, floor || in.level - in.z > kMaxDepth);
      if (floor && v.z < 0.5f) v.z = vertical = std::max(v.z, std::min(0.5f, 2.0f * (kFloorGap - (in.z - in.ground))));
    }
    const float near = stick ? kStickArriveGap : kArriveGap;
    arrive = in.level_ok && gap < near && v.z > -0.02f ? arrive + in.dt : 0.0f;
    if (arrive >= kArriveTime) return Reset(), false;
    return true;
  }

 private:
  // Untracked hands (controllers asleep) must not drown him; a kicking stick keeps the depth.
  static float Lift(const DiveIn& in, bool stick) {
    if (!in.hands) return std::max(in.support, 2.0f * kNeutralSupport);
    const float s = SupportForGaze(in.support, in.gaze.z);
    return stick ? std::max(s, kNeutralSupport) : s;
  }
  // At the surface only the vertical speed is worked out: SA's, with the surface as the ceiling.
  bool Surface(const DiveIn& in, float gap) {
    const bool stick = in.stick[0] != 0.0f || in.stick[1] != 0.0f;
    if (in.mode != DiveMode::kFree || stick || !in.level_ok || gap > 0.6f ||
        (in.ground_ok && in.z - in.ground < kFloorGap + 0.1f)) {
      leave = vertical = 0.0f;
      return false;
    }
    Advance({}, in.gaze * in.impulse, vertical, Lift(in, false), in.dt, 0.0f, false);
    leave = vertical < kLeaveSpeed ? leave + in.dt : 0.0f;
    if (leave < kLeaveTime) return false;
    const float keep = vertical;
    Reset();
    under = true;
    vertical = keep;
    v = {in.body.x, in.body.y, keep};
    return true;
  }
  // The body clearly does not follow: a wall / a hull. The remembered speed must not pile up behind it (as Glide).
  void Blocked(const DiveIn& in) {
    const float want = std::sqrt(v.x * v.x + v.y * v.y);
    const float along = want > 1e-4f ? (in.body.x * v.x + in.body.y * v.y) / want : 0.0f;
    blocked = want > 0.3f && along < kBlockedShare * want ? blocked + in.dt : 0.0f;
    if (blocked >= kBlockedTime) v.x = in.body.x, v.y = in.body.y, blocked = 0.0f;
    const float s = v.z < 0.0f ? -1.0f : 1.0f;
    blocked_z = s * v.z > 0.4f && s * in.body.z < kBlockedShare * s * v.z ? blocked_z + in.dt : 0.0f;
    if (blocked_z >= kBlockedTime) v.z = vertical = in.body.z, blocked_z = 0.0f;
  }
};

// The game's swim state 5 goes to right * side + forward * (cos(pitch) * fwd) and up sin(pitch) * fwd + 0.05
// (sub_823CAF78, 823CB190): its three numbers for a wanted velocity. r / f = the ped's axes (world rows).
struct Swim5 {
  float side = 0.0f, fwd = 0.0f, pitch = 0.0f;
};
inline Swim5 ToSwim5(Vec v, Vec r, Vec f) {
  V2 l;
  if (!ToLocal({v.x, v.y}, {r.x, r.y}, {f.x, f.y}, &l)) l = {};  // lies too steep: only up / down
  const float up = v.z - 0.05f - r.z * l.x - f.z * l.y;
  return {l.x, std::sqrt(l.y * l.y + up * up), std::atan2(up, l.y)};
}

// The buoyancy constant (ped+292) that carries exactly his weight with `submerged` metres of samples under water
// (acceleration = constant * submerged). Fully under: 9.8 / 1.23 = 7.97, the game's own is 31.07 (= shot up).
inline float NeutralBuoyancy(float game, float submerged) {
  if (!(game > 0.0f) || !std::isfinite(submerged)) return game;
  return std::min(game, 9.8f / std::clamp(submerged, 0.3f, 3.0f));
}

}  // namespace gta4_vr_swim
