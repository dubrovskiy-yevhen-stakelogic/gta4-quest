// VR parity C5: the right-stick turn, pure logic (no guest memory). Host-tested by quest/vr/tests/vr_turn_tests.cpp
// (bash quest/vr/tests/run_vr_turn_tests.sh), with an oracle that runs the RDR1 formulas (GameXr.cpp:4106-4123,
// SnapTurn.h:12-24, copied verbatim into the test) next to this port on random input, plus mutants.
//
// Two models (VR menu WORLD > TURN MODEL; the ONE default is OLD in quest/xr/quest_menu.cpp):
//   OLD = the earlier code of gta4_vr_camera.cpp Locomotion, unchanged: smooth track -= rx * 2.6 * dt for |rx| > 0.15
//          (149 deg/s, no dead-zone renormalisation: a step from 0 to ~22 deg/s at the threshold; dt <= 0.1 s), snap 30
//          / 45 deg at |rx| > 0.7, re-armed below 0.35 (no neutral rule on a context change).
//   RDR1 = RDR1 VR, ported verbatim (native\src):
//          smooth: engine/GameXr.cpp:4106-4123 -- rate = debug.rdrvr.vr.turn.speed clamped 30..360 (default 150 deg/s;
//          ours: debug.gta4.vr_turn_speed, else the VR menu row TURN SPEED), dead zone 0.15 renormalised
//          (|x| - 0.15) / 0.85 (linear from zero, no step), dt = time since the last sample, capped at 50 ms, 0 on the
//          first sample; delta = -copysign(mag * rate * pi / 180 * dt, x).
//          snap: engine/SnapTurn.h:12-24 (Vice City Quest's 0.70 engage / 0.35 release, signed step) -- entry,
//          identity changes and interrupted updates (> 100 ms between samples, time going back) need the stick in
//          neutral (<= 0.35) before the next snap; a non-finite / out-of-range (|x| > 1.001) sample disarms. The step is
//          RDR1's 30 deg; SNAP 45 (ours, not RDR1) passes 45 deg through the same latch.
// Sign: right stick right (x > 0) = clockwise = the view yaw goes down (RDR1 -copysign, ours track -= rx ...).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gta4_vr_turn {

constexpr float kPi = 3.14159265358979f;

// ---- settings -------------------------------------------------------------------------------------------------------
enum class Model : int { kOld = 0, kRdr1 = 1 };
// TURN (RIGHT STICK) row index: 0 SNAP 30, 1 SNAP 45, 2 SMOOTH.
enum class Style : int { kSnap30 = 0, kSnap45 = 1, kSmooth = 2 };
inline Style StyleFromRow(int row) { return row == 1 ? Style::kSnap45 : row == 2 ? Style::kSmooth : Style::kSnap30; }
inline float SnapStepRad(Style s) { return (s == Style::kSnap45 ? 45.0f : 30.0f) * (kPi / 180.0f); }

// RDR1 GameXr.cpp:4109: rate = prop > 0 ? clamp(atof(v), 30, 360) : 150. `have` = the prop (or menu value) is set.
constexpr float kDefaultRate = 150.0f, kMinRate = 30.0f, kMaxRate = 360.0f;
inline float RateFromSetting(bool have, float value) {
  if (!have) return kDefaultRate;
  if (!std::isfinite(value)) return kMinRate;  // atof of garbage is 0 in RDR1 -> clamp 30; NaN never reaches std::clamp
  return std::clamp(value, kMinRate, kMaxRate);
}
// VR menu TURN SPEED (deg/s); the row index -> rate. Index 4 (150) is the menu's default (quest_menu.cpp).
constexpr int kSpeedRows = 9;
inline constexpr float kSpeedTable[kSpeedRows] = {30.0f, 60.0f, 90.0f, 120.0f, 150.0f, 180.0f, 240.0f, 300.0f, 360.0f};
inline float RateFromRow(int row) { return kSpeedTable[std::clamp(row, 0, kSpeedRows - 1)]; }

// ---- RDR1 smooth (GameXr.cpp:4106-4123) -----------------------------------------------------------------------------
// dt: `last_ns` 0 (first sample) or time not advancing = 0; else min(seconds, 0.05).
inline float SmoothDt(uint64_t last_ns, uint64_t now_ns) {
  return last_ns && now_ns > last_ns ? std::min(float(double(now_ns - last_ns) * 1e-9), 0.05f) : 0.0f;
}
inline float SmoothMagnitude(float x) {
  const float ax = std::fabs(x);
  return ax > 0.15f ? (ax - 0.15f) / 0.85f : 0.0f;
}
// The yaw change (radians) of one sample; 0 in the dead zone or without dt.
inline float SmoothDelta(float x, float rate_deg, float dt) {
  const float mag = SmoothMagnitude(x);
  if (mag <= 0.0f || dt <= 0.0f) return 0.0f;
  return -std::copysign(mag * rate_deg * 3.14159265f / 180.0f * dt, x);
}

// ---- OLD (gta4_vr_camera.cpp Locomotion before C5) ------------------------------------------------------------
inline float OldSmoothDelta(float rx, float dt) { return std::fabs(rx) > 0.15f ? -rx * 2.6f * dt : 0.0f; }
struct OldSnap {
  bool armed = true;
  // Returns the yaw change (radians). Identical arithmetic to the branch.
  float Sample(float rx, float step_deg) {
    if (armed && std::fabs(rx) > 0.7f) {
      armed = false;
      return -(rx > 0.0f ? 1.0f : -1.0f) * step_deg * (kPi / 180.0f);
    }
    if (std::fabs(rx) < 0.35f) armed = true;
    return 0.0f;
  }
};

// ---- RDR1 snap (SnapTurn.h:6-24) ------------------------------------------------------------------------------------
// RDR1's identity is {input epoch, continuity, reference space, view revision, actor guid}; ours: the player ped handle,
// the activation epoch of the turn (bumped each time first person on foot / the car turn starts) and the recenter serial
// + 1 (gta4_vr_player.h g_car_reset_serial: XR reference-space change / VR menu RECENTER). All non-zero = valid.
struct SnapIdentity {
  uint64_t ped = 0, epoch = 0, reference = 0;
  bool operator==(const SnapIdentity& o) const { return ped == o.ped && epoch == o.epoch && reference == o.reference; }
  bool operator!=(const SnapIdentity& o) const { return !(*this == o); }
  explicit operator bool() const { return ped && epoch && reference; }
};
class SnapTurnLatch {
  SnapIdentity identity_{};
  uint64_t stamp_{};
  bool armed_{};

 public:
  bool armed() const { return armed_; }
  float sample(bool eligible, const SnapIdentity& id, float x, uint64_t now, float step_rad = kPi / 6) {
    if (!eligible || !id || !std::isfinite(x) || std::abs(x) > 1.001f || !now) {
      armed_ = false;
      identity_ = {};
      stamp_ = 0;
      return 0;
    }
    if (id != identity_ || !stamp_ || now < stamp_ || now - stamp_ > 100'000'000) armed_ = false;
    identity_ = id;
    stamp_ = now;
    if (std::abs(x) <= .35f) {
      armed_ = true;
      return 0;
    }
    if (!armed_ || std::abs(x) < .70f) return 0;
    armed_ = false;
    return -std::copysign(step_rad, x);
  }
};

// ---- one turn step for the camera hook ------------------------------------------------------------------------------
struct TurnState {
  OldSnap old_snap;
  SnapTurnLatch snap;
  uint64_t smooth_last_ns = 0;
  // counters (GTA4Turn line)
  uint64_t samples = 0, smooth_frames = 0, snaps = 0, refused = 0;
  double applied_rad = 0.0;  // sum of the applied deltas since the last log
  void Restart() {           // a new activation (entry): OLD re-arms (as `armed = true`), RDR1 waits for neutral
    old_snap.armed = true;
    smooth_last_ns = 0;
  }
};
struct TurnIn {
  Model model = Model::kOld;
  Style style = Style::kSnap30;
  float rx = 0.0f;
  float rate_deg = kDefaultRate;  // RDR1 smooth
  float old_dt = 0.0f;            // OLD: the camera hook's own frame dt (clamped 0..0.1 by the caller)
  uint64_t now_ns = 0;
  bool eligible = true;  // RDR1: no VR menu open, a player ped (RDR1 `eligible`)
  SnapIdentity id;
};
// The yaw change (radians) for this camera frame.
inline float TurnStep(TurnState& s, const TurnIn& in) {
  ++s.samples;
  float delta = 0.0f;
  if (in.model == Model::kOld) {
    if (in.style == Style::kSmooth) {
      delta = OldSmoothDelta(in.rx, in.old_dt);
      if (delta != 0.0f) ++s.smooth_frames;
    } else {
      delta = s.old_snap.Sample(in.rx, in.style == Style::kSnap45 ? 45.0f : 30.0f);
      if (delta != 0.0f) ++s.snaps;
    }
  } else if (in.style == Style::kSmooth) {
    // RDR1: the snap latch is fed "not eligible" while SMOOTH runs (snapTurnLatch.sample(false, ..)): a switch back to
    // SNAP starts disarmed.
    s.snap.sample(false, {}, in.rx, in.now_ns);
    const float dt = SmoothDt(s.smooth_last_ns, in.now_ns);
    s.smooth_last_ns = in.now_ns;
    if (!in.eligible) {
      ++s.refused;
      return 0.0f;
    }
    delta = SmoothDelta(in.rx, in.rate_deg, dt);
    if (delta != 0.0f) ++s.smooth_frames;
  } else {
    s.smooth_last_ns = 0;
    delta = s.snap.sample(in.eligible, in.id, in.rx, in.now_ns, SnapStepRad(in.style));
    if (!in.eligible) ++s.refused;
    if (delta != 0.0f) ++s.snaps;
  }
  s.applied_rad += double(delta);
  return delta;
}

}  // namespace gta4_vr_turn
