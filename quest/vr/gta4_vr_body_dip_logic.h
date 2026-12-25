// DIP: BODY UNDER EYE, the vertical half of "the body is placed under the eye". Pure logic (std only), host-tested by
// quest/vr/tests/vr_body_dip_tests.cpp (bash quest/vr/tests/run_vr_body_dip_tests.sh).
//
// With CAMERA BODY the walk animation's slight crouch showed that the body has no head. The BODY eye stays at the ped +
// the calibrated eye height (RDR1 VrCamera.h:466-472) while GTA IV's start / stop / walk-back clips lower the whole
// upper body (the head joint 6 cm lower walking back, 7-11 cm peak-to-peak walking): the collapsed neck (MATRIX SET,
// about the neck joint) and the empty collar drop away from the eye and come into view.
//
// What RDR1 does (native\src\vr):
//  - the body follows the eye, never the other way round: the head lock (VrBody.h:1472-1516) shifts the WHOLE skeleton
//    so the head joint sits under the eye - HORIZONTALLY (:1499 dv -= up * dot(dv, up)), because on foot the eye height
//    is the head joint's own calibrated standing height (VrCamera.h:285-322) and John's on-foot clips barely dip;
//  - where the body DOES bob vertically under a steady eye (riding: the eye is Holt-smoothed, John's pelvis bounces),
//    RIDE STEADY (VrBody.h:1162-1226, applied :1564-1581) shifts the WHOLE skeleton along up by (steady - raw) of its
//    reference height, every global + L0, clamped to 15 cm (:1181 Lever maxM .15, debug.rdrvr.vr.riding.steadycm), default ON;
//  - the crouch: the eye follows the head down (VrCamera.h:325-345, already ported in gta4_vr_body_eye_logic.h).
// Port (this file): RIDE STEADY's whole-skeleton vertical shift on foot, with the "steady" height = the camera's own
// steady head height (the AUTO calibration of the head joint above the ped, minus the crouch drop the eye takes) and the
// "raw" = this update's animated head joint above the ped: dz = steady - raw. After the shift the head joint (and the
// collapsed neck below it) keep their standing distance below the eye whatever the clip does; the crouch still lowers
// both (the steady height drops with the eye). Ramped with RDR1 rampS 0.2 s, applied in the head lock's own shift
// (gta4_vr_head_lock.h WireStep -> ShiftGlobals, the same write and the same "applied" bookkeeping).
// Deviations (ours, marked):
//  - the 15 cm limit is RDR1's head-lock softLimit (knee 0.8, VrBody.h:927-930) instead of ride steady's hard clamp +
//    re-seed (VrBody.h:1207: an error > 15 cm re-seeds the filter = the shift snaps to 0). On foot an error past 15 cm is
//    a deep clip (a pick-up, a melee duck) - a 15 cm body snap there would be worse than a held 15 cm;
//  - no Holt filter on the raw height: the camera's steady height is already the filtered one (tau 3 s calibration);
//  - the reference joint is the head joint (the same joint the AUTO height is calibrated from), not the pelvis (ride
//    steady's), so the two heights are the same quantity.
// Trade-off (as RDR1's ride steady, which floats John up to 15 cm off the saddle): while the clip dips, the feet lift by
// the same amount (<= 15 cm). Switch: VR menu WORLD > BODY UNDER EYE (OFF / ON, default ON = RDR1 default ON for
// ride steady and the head lock), debug.gta4.vr_body_dip 0 / 1 wins, debug.gta4.vr_body_dip_cm <0..40> the limit.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gta4_vr_bodydip {

constexpr float kMaxM = .15f;   // RDR1 VrBody.h:1181 Lever maxM .15 (ride steady, 15 cm)
constexpr float kKnee = .8f;    // RDR1 VrBody.h:146 lockKnee (softLimit)
constexpr float kRampS = .2f;   // RDR1 VrBody.h:130 rampS
constexpr float kMaxCmProp = 40.f;  // RDR1 steadycm clamp 0..40

// VR menu row "body_dip" (0 OFF / 1 ON, default 1); debug.gta4.vr_body_dip 0 / 1, when set, wins.
inline bool ResolveOn(bool prop_set, int prop, int row) { return (prop_set ? prop : row) != 0; }
// debug.gta4.vr_body_dip_cm: > 0 and <= 40 = the limit in cm (RDR1 steadycm range), else 15 cm.
inline float ResolveMaxM(float prop_cm) {
  return std::isfinite(prop_cm) && prop_cm > 0.f && prop_cm <= kMaxCmProp ? prop_cm * .01f : kMaxM;
}
// The camera's steady head height above the anchor: the AUTO calibration (the head joint above the ped, standing still)
// minus the drop the eye takes this frame (height - eye: the crouch drop with RDR1's crouchMinEye floor). With a FIXED
// eye height (height = the fixed value) the reference is still the calibration: the shift only removes the clip's dip.
inline float SteadyUp(float calibration, float height, float eye) { return calibration - (height - eye); }

// RDR1 stepWeight (VrBody.h:883) and softLimit (VrBody.h:927-930), verbatim (same as gta4_vr_arm_body.h StepWeight /
// gta4_vr_head_lock.h SoftLimit; copied so this header stays std-only).
inline float StepWeight(float w, bool wanted, float dt, float seconds) {
  const float step = seconds > 0.f ? std::max(dt, 0.f) / seconds : 1.f;
  const float v = wanted ? w + step : w - step;
  return v < 0.f ? 0.f : v > 1.f ? 1.f : v;
}
inline float SoftLimit(float len, float maxLen, float knee) noexcept {
  if (!(maxLen > 0.f)) return 0.f;
  const float k = std::clamp(knee, 0.f, .99f) * maxLen;
  if (len <= k) return len;
  const float r = maxLen - k;
  return k + r * std::tanh((len - k) / r);
}
// Signed: the limit on |v|.
inline float LimitSigned(float v, float maxLen, float knee = kKnee) {
  const float a = SoftLimit(std::fabs(v), maxLen, knee);
  return v < 0.f ? -a : a;
}

struct In {
  bool want = false;       // the lock's gate: gateOpen && headRecent (ragdoll / cover / climb / car / stale: false)
  bool on = false;         // the row / prop AND the camera's BODY eye path ran with a calibrated height (Sample::dip_on)
  float steady_up = 0.f;   // Sample::steady_up (m above the anchor)
  bool head_ok = false;    // raw_up is this update's animated head joint
  float raw_up = 0.f;      // the head joint above the anchor (world Z), after the body yaw, BEFORE the lock's shift
  float dt = 0.f;
  float max_m = kMaxM;
};
struct State {
  float weight = 0.f;
  float err = 0.f;   // the last steady - raw (held when a sample is missing; the ramp-out uses it)
  bool have = false;
  float dz = 0.f;    // the last output
  // statistics (the glue prints and clears them every 5 s)
  uint32_t applied = 0, limited = 0, held = 0;
};
// One skeleton update: the vertical shift (m, along world Z) for every global. 0 = nothing (weight 0 / no error yet).
inline float Step(State& s, const In& in) {
  const bool fresh = in.on && in.head_ok && std::isfinite(in.steady_up) && std::isfinite(in.raw_up);
  if (fresh) {
    s.err = in.steady_up - in.raw_up;
    s.have = true;
  } else if (s.have && in.want && in.on) {
    ++s.held;  // a missing head this update: keep the last error (RDR1's lock hold; the gate decides the ramp)
  }
  s.weight = StepWeight(s.weight, in.want && in.on && s.have, in.dt, kRampS);
  if (!s.have || s.weight <= 0.f || !std::isfinite(s.err)) {
    s.dz = 0.f;
    if (s.weight <= 0.f && !(in.want && in.on)) s.have = false;  // ramped out: forget the error
    return 0.f;
  }
  const float want = s.err * s.weight;
  const float maxM = in.max_m > 0.f ? in.max_m : kMaxM;
  const float dz = LimitSigned(want, maxM);
  if (std::fabs(want) > kKnee * maxM) ++s.limited;
  ++s.applied;
  s.dz = dz;
  return dz;
}
// Drops the memory (weight, error), keeps the statistics (the lock's HardRefuse / OFF).
inline void Reset(State& s) {
  State fresh;
  fresh.applied = s.applied;
  fresh.limited = s.limited;
  fresh.held = s.held;
  s = fresh;
}

// ---- the 5 s proof meter (GTA4VR "body dip" line) -----------------------------------------------------------------
// The neck joint below the eye (world Z, cm): raw = the clip's neck (before the shift), drawn = after it; and the shift.
// Proof on the device: walking, raw spans several cm (the dip) and drawn stays within ~1 cm (BODY UNDER EYE ON); with
// the row OFF drawn == raw.
struct MinMax {
  float lo = 1e9f, hi = -1e9f;
  double sum = 0;
  uint32_t n = 0;
  void Add(float v) {
    if (!std::isfinite(v)) return;
    lo = std::min(lo, v);
    hi = std::max(hi, v);
    sum += v;
    ++n;
  }
  float Lo() const { return n ? lo : 0.f; }
  float Hi() const { return n ? hi : 0.f; }
  float Mean() const { return n ? float(sum / n) : 0.f; }
  float Span() const { return n ? hi - lo : 0.f; }
};
struct Meter {
  MinMax raw, drawn, dz;
  uint32_t frames = 0;
  // eye_z / neck_z world (m), dz = this update's applied vertical shift (m)
  void Step(float eye_z, float neck_drawn_z, float dz_applied) {
    if (!std::isfinite(eye_z) || !std::isfinite(neck_drawn_z) || !std::isfinite(dz_applied)) return;
    drawn.Add((eye_z - neck_drawn_z) * 100.f);
    raw.Add((eye_z - (neck_drawn_z - dz_applied)) * 100.f);
    dz.Add(dz_applied * 100.f);
    ++frames;
  }
  void Reset() { *this = Meter{}; }
};

}  // namespace gta4_vr_bodydip
