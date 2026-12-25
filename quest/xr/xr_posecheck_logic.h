// POSECHECK: how far the pose a shown frame was RENDERED with is from the head at the moment the XR frame is displayed.
// Std only: quest_xr.cpp (XR thread, one extra xrLocateSpace per XR frame) and the host test
// quest/xr/tests/xr_posecheck_tests.cpp include it.
//
// Why (found with RDR1 VR in the headset): with AppSW the compositor does NOT turn a stale render pose to the display
// pose the way plain ATW does, so every shown pair must be rendered for the display time of the XR frame that shows it;
// otherwise every head turn shakes the whole picture. And in every mode the compositor (no depth without AppSW: Meta
// PTW needs AppSW) never moves the eye POSITION: the position error is what the near field (the car cabin at 0.3-0.9 m)
// shows as swimming with the head.
//
// Per shown XR frame: rendered = the pose the frame was rendered with (HeadPose of the slot: orientation, position,
// display_time = the time it was located for), actual = the head located at this XR frame's predictedDisplayTime (the
// runtime's short-horizon estimate of the displayed head; the same debug sweep applied, so the bench sweep has an
// exact reference). Reported per 5 s: age (PDT - rendered display time) and its buckets in XR periods, the angle between
// the two orientations (what AppSW leaves on screen), the position error, and that position error as the angle it
// moves a point 0.6 m ahead (perpendicular to the rendered view: the cabin).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace quest_posecheck {

inline constexpr float kNearMetres = 0.6f;  // the cabin distance of the near-field angle

// S0 debug sweep (debug.gta4.xr_head_sweep), moved here from quest_xr.cpp HeadSweep unchanged so the posecheck and the
// host test use the same arithmetic: yaw = amp sin(2 pi hz t) about LOCAL +Y on the left (eyes neck_m in front of the
// pivot), pitch = pitch_deg cos(2 pi hz t) about LOCAL +X on the left after the yaw.
struct Sweep {
  float amplitude_deg = 0.0f, hz = 0.0f, neck_m = 0.0f, pitch_deg = 0.0f;
  bool On() const { return amplitude_deg > 0.0f; }
};
inline void SweepApply(const Sweep& s, double t_seconds, float q[4], float p[3], bool position_valid) {
  if (!s.On()) return;
  const float yaw = s.amplitude_deg * 0.017453293f * float(std::sin(6.283185307 * double(s.hz) * t_seconds));
  const float c = std::cos(0.5f * yaw), sn = std::sin(0.5f * yaw);  // q_yaw = (0, sn, 0, c)
  const float x = q[0], y = q[1], z = q[2], w = q[3];
  q[0] = c * x + sn * z;
  q[1] = c * y + sn * w;
  q[2] = c * z - sn * x;
  q[3] = c * w - sn * y;
  if (position_valid) {
    p[0] += -s.neck_m * std::sin(yaw);
    p[2] += s.neck_m * (1.0f - std::cos(yaw));
  }
  if (s.pitch_deg > 0.0f) {  // q_pitch = (sp, 0, 0, cp) on the left
    const float pitch = s.pitch_deg * 0.017453293f * float(std::cos(6.283185307 * double(s.hz) * t_seconds));
    const float cp = std::cos(0.5f * pitch), sp = std::sin(0.5f * pitch);
    const float px = q[0], py = q[1], pz = q[2], pw = q[3];
    q[0] = cp * px + sp * pw;
    q[1] = cp * py - sp * pz;
    q[2] = cp * pz + sp * py;
    q[3] = cp * pw - sp * px;
  }
}

// Angle between two orientations (unit quaternions, either sign), degrees.
inline float AngleDeg(const float a[4], const float b[4]) {
  double d = double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2] + double(a[3]) * b[3];
  const double na = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2] + double(a[3]) * a[3]);
  const double nb = std::sqrt(double(b[0]) * b[0] + double(b[1]) * b[1] + double(b[2]) * b[2] + double(b[3]) * b[3]);
  if (!(na > 0.0 && nb > 0.0)) return 0.0f;
  d = std::min(1.0, std::fabs(d) / (na * nb));
  return float(2.0 * std::acos(d) * 57.29577951308232);
}
// The view forward (-Z) of an orientation.
inline void Forward(const float q[4], float f[3]) {
  const float x = q[0], y = q[1], z = q[2], w = q[3];
  f[0] = -(2.0f * (x * z + y * w));
  f[1] = -(2.0f * (y * z - x * w));
  f[2] = -(1.0f - 2.0f * (x * x + y * y));
}
// Position error (cm) and the angle (deg) it moves a point `near_m` ahead of the rendered view: the component of the
// error perpendicular to the rendered forward (a step along the view axis barely moves the point on screen).
inline void PositionError(const float rendered_q[4], const float rendered_p[3], const float actual_p[3], float near_m,
                          float* cm, float* near_deg) {
  const float d[3] = {actual_p[0] - rendered_p[0], actual_p[1] - rendered_p[1], actual_p[2] - rendered_p[2]};
  float f[3];
  Forward(rendered_q, f);
  const float along = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
  const float perp[3] = {d[0] - along * f[0], d[1] - along * f[1], d[2] - along * f[2]};
  const float pl = std::sqrt(perp[0] * perp[0] + perp[1] * perp[1] + perp[2] * perp[2]);
  *cm = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) * 100.0f;
  *near_deg = float(std::atan2(double(pl), double(near_m)) * 57.29577951308232);
}

struct Stat {
  float p50 = -1.0f, p90 = -1.0f, max = -1.0f;
};
inline Stat Percentiles(std::vector<float> v) {
  Stat s;
  if (v.empty()) return s;
  std::sort(v.begin(), v.end());
  const auto at = [&](double q) { return v[std::min(v.size() - 1, size_t(q * double(v.size() - 1) + 0.5))]; };
  s.p50 = at(0.5);
  s.p90 = at(0.9);
  s.max = v.back();
  return s;
}

// One 5 s window (XR thread only).
struct Window {
  std::vector<float> age_ms, ang_deg, pos_cm, near_deg;
  std::vector<float> ang_warp_deg;  // the angle on frames shown WITH AppSW info and no FRAME_SKIP bit: left on screen
  uint32_t frames = 0, no_actual = 0, no_position = 0, ghost = 0, warp_frames = 0, warp_late = 0;
  uint32_t age_bucket[4] = {};  // |age| < 0.25 period | < 1.25 | < 2.25 | more
  // warp: this XR frame carries XrCompositionLayerSpaceWarpInfoFB without the FRAME_SKIP bit (the compositor does not
  // turn its render pose to the display pose: RDR1 appsw-head-motion-findings).
  void Add(double age_ms_v, float ang, bool position, float cm, float near, double period_ms, bool warp = false) {
    ++frames;
    if (warp) {
      ++warp_frames;
      ang_warp_deg.push_back(ang);
      if (period_ms > 0.0 && std::fabs(age_ms_v) >= 0.25 * period_ms) ++warp_late;
    }
    age_ms.push_back(float(age_ms_v));
    ang_deg.push_back(ang);
    if (position) {
      pos_cm.push_back(cm);
      near_deg.push_back(near);
    } else {
      ++no_position;
    }
    const double a = period_ms > 0.0 ? std::fabs(age_ms_v) / period_ms : 0.0;
    ++age_bucket[a < 0.25 ? 0 : a < 1.25 ? 1 : a < 2.25 ? 2 : 3];
  }
  void Reset() { *this = Window{}; }
};
// One sample from the two poses (the caller has applied the same sweep to both).
struct Sample {
  double age_ms = 0.0;
  float ang_deg = 0.0f, pos_cm = 0.0f, near_deg = 0.0f;
  bool position = false;
};
inline Sample Compare(const float rq[4], const float rp[3], bool r_pos, int64_t r_time_ns, const float aq[4],
                      const float ap[3], bool a_pos, int64_t a_time_ns, float near_m = kNearMetres) {
  Sample s;
  s.age_ms = double(a_time_ns - r_time_ns) * 1e-6;
  s.ang_deg = AngleDeg(rq, aq);
  s.position = r_pos && a_pos;
  if (s.position) PositionError(rq, rp, ap, near_m, &s.pos_cm, &s.near_deg);
  return s;
}

}  // namespace quest_posecheck
