// EYE: RDR1 VR's BODY camera on foot. Pure logic (std only), host-tested by quest/vr/tests/vr_body_eye_tests.cpp (bash
// quest/vr/tests/run_vr_body_eye_tests.sh) against RDR1's own Rig (native\src\vr\VrCamera.h, compiled read-only as the
// ORACLE).
//
// The head bobbing of Niko's animations must not move the view. The on-foot eye was the ANIMATED head bone (smoothed,
// tau 0.09 s): walk bob and idle sway reached the view. RDR1's default camera (VrSettings.h:79 CAMERA BODY) puts the
// eye on the capsule + a calibrated eye height, no animation at all (VrCamera.h:11-13, :466-472); the animated head is
// only sampled to calibrate the height (AUTO) and for the crouch.
//
// Ported from RDR1 VrCamera.h verbatim (types and names adapted):
//  - Rig::eyeHeight (:285-322) without the body-source switch (:293-303: RDR1 samples the collapsed head through
//    VrBody's joint while hook C collapses it; GTA IV's g_head_local is stored before any collapse, one source only).
//    Speed = the anchor's horizontal motion per dt (RDR1 also max()es the mover velocity; GTA IV: no velocity read).
//  - Rig::crouch (:325-345), the posture = IS_CHAR_DUCKING (sub_822F03C0: *(*(ped+2512)+60) in 53/54/55/57).
//  - Rig::filter (:346-357) = gta4_vr_knock::Filter (the same RDR1 code, already ported for KNOCK-DOWN VIEW).
//  - Rig::apply BODY branch (:466-475): eye = max(height - crouchDrop, min(height, crouchMinEye)), target = anchor + up *
//    eye, filtered only while ragdolled / recovering; the actor change reset (:449).
// GTA IV adaptations (NOT RDR1, marked "ours"):
//  - the anchor is the ped's CEntity matrix origin (+48), not a capsule BASE: GTA IV peds stand with the origin about
//    1 m above the ground. Every ABSOLUTE height of RDR1's Tuning is shifted down by kRebase (0.97 m: RDR1's default eye
//    1.62 -> 0.65, the KNOCK-DOWN VIEW default, gta4_vr_knockdown_logic.h); differences (drops, taus, speeds) unchanged.
//    kRebase is unmeasured on the device (the GTA4Body "ground:" line gives the root above the lowest bone).
//  - SoftStart: an anchor change (car exit: the get-out's live head -> the body point) starts the filter at the last
//    eye point in RDR1's recovery mode (0.25 s lag shrinking to 0 over 0.5 s) instead of a jump.
//  - Bob: the 5 s amplitude meter of the GTA4VR "eye" line (the eye point vs the animated head bone, both relative to
//    the anchor), for the proof that the eye no longer bobs.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "gta4_vr_knockdown_logic.h"  // gta4_vr_knock::Filter (RDR1 VrCamera.h filter, verbatim)

namespace gta4_vr_bodyeye {

// RDR1 CAMERA (VrSettings.h:79, default 0 = BODY). VR menu row "camera_mode" (index 0 BODY / 1 HEAD);
// debug.gta4.vr_camera_mode 0 / 1, when set, wins.
enum class Mode : int { kBody = 0, kHead = 1 };
inline Mode ResolveMode(bool prop_set, int prop, int row) {
  const int v = prop_set ? prop : row;
  return v == 1 ? Mode::kHead : Mode::kBody;
}
inline const char* ModeName(Mode m) { return m == Mode::kBody ? "BODY" : "HEAD"; }
// The camera hook publishes the resolved mode every frame; the skeleton hook reads it for the head lock default.
inline std::atomic<bool> g_body{true};
// RDR1 head lock (VrBody.h:1477 lockWant = ... && c.lock && f.cameraBody, Config::lock default true :128): the lock is
// wanted with the BODY camera only. debug.gta4.vr_head_lock 0 / 1, when set, still wins.
inline bool HeadLockDefault(bool body) { return body; }
// The camera's fallback head reads (sub_822FC408 bone / g_head_world) get the lock's applied shift taken out only with
// the HEAD camera (it follows the animated head, the shift must not feed back); BODY takes the drawn head as it is.
inline bool UnshiftFallbackHead(bool lock_on, bool body) { return lock_on && !body; }

constexpr float kRebase = 0.97f;  // ours: RDR1 capsule base -> GTA IV ped origin (metres)

struct Tuning {  // RDR1 VrCamera.h Tuning (:85-97), absolute heights - kRebase
  float defaultEyeHeight = 1.62f - kRebase, minEyeHeight = 1.3f - kRebase, maxEyeHeight = 2.0f - kRebase;
  float calibrationTau = 3.f;
  float stillSpeed = 0.10f;
  float stillSeconds = 0.5f;
  float firstCalibrationSeconds = 1.f;
  float minSample = 1.0f - kRebase, maxSample = 2.4f - kRebase;
  float liveMin = 0.3f - kRebase;  // RDR1 crouch() literal 0.3f (a live head sample above the base)
  float crouchTau = 0.12f, crouchNominal = 0.38f, crouchMaxDrop = 0.85f, crouchMinEye = 0.6f - kRebase,
        crouchReleaseSeconds = 1.5f;
  float standRefTau = 1.f, standRefMaxSpeed = 1.6f;
  float ragdollTau = 0.25f, recoverySeconds = 0.5f, snapDistance = 3.f;
};

struct In {
  float dt = 0.f;           // seconds since the previous step, RDR1 rule: min(real, 0.1), 0 on the first step
  uint32_t actor = 0;       // the player ped (RDR1 actorGuid): a change resets the calibration
  float anchor[3] = {};     // the ped origin, world (Z up)
  bool on_foot = false;     // RDR1 facts.onFoot(): not ragdolled / covering / climbing / swimming / in a car task
  bool ragdoll = false;     // IS_PED_RAGDOLL
  bool crouching = false;   // IS_CHAR_DUCKING
  bool head_ok = false;     // head_up is this frame's animated head joint
  float head_up = 0.f;      // the head joint above the anchor (world up), unshifted
  float fixed_height = 0.f; // > 0: EYE HEIGHT fixed (metres above the anchor); 0 = AUTO
};
struct Out {
  float point[3] = {};      // the body head point (the eye offset and the HMD lean go on top, as on the head path)
  float eye = 0.f;          // eye height above the anchor used this step (after the crouch drop)
  float height = 0.f;       // RDR1 eyeHeight_ (before the crouch)
  bool filtering = false;   // ragdoll / recovery / soft start
  const char* source = "AUTO_DEFAULT";
};

class Rig {
 public:
  explicit Rig(Tuning t = {}) : t_(t) {}
  const Tuning& tuning() const { return t_; }

  // ours: the next Step starts the filter at `from` (the last eye point of another path) and recovers from it.
  void SoftStart(const float from[3]) {
    if (!(std::isfinite(from[0]) && std::isfinite(from[1]) && std::isfinite(from[2]))) return;
    filter_.out = {from[0], from[1], from[2]};
    filter_.init = true;
    filter_.recovering = true;
    filter_.recover_t = 0.f;
    ++soft_starts;
  }

  Out Step(const In& in) {
    Out o;
    if (actor_ && in.actor != actor_) {  // RDR1 :449 Relatch::Actor
      calibrated_ = false;
      standRefValid_ = false;
      filter_.Reset();
      hasPrevC_ = false;
    }
    actor_ = in.actor;
    const float dt = in.dt;
    height_ = EyeHeight(in, dt);
    const float eye = std::max(height_ - crouchDrop_, std::min(height_, t_.crouchMinEye));  // RDR1 :467
    const gta4_vr_knock::V3 target{in.anchor[0], in.anchor[1], in.anchor[2] + eye};
    const bool filtering = in.ragdoll || filter_.recovering;  // RDR1 :469
    gta4_vr_knock::FilterTuning ft;
    ft.ragdoll_tau = t_.ragdollTau;
    ft.recovery_s = t_.recoverySeconds;
    ft.snap_m = t_.snapDistance;
    const gta4_vr_knock::V3 p = filter_.Step(target, in.ragdoll, dt, ft);
    o.point[0] = p.x;
    o.point[1] = p.y;
    o.point[2] = p.z;
    o.eye = eye;
    o.height = height_;
    o.filtering = filtering;
    o.source = source_;
    ++steps;
    return o;
  }

  // report
  bool calibrated() const { return calibrated_; }
  float calibration() const { return calibration_; }
  float crouchDrop() const { return crouchDrop_; }
  bool crouched() const { return crouched_; }
  uint64_t steps = 0, calibration_samples = 0, crouch_frames = 0, crouch_nominal_frames = 0, soft_starts = 0;

 private:
  static float Clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
  // RDR1 Rig::eyeHeight (:285-322) minus the body source.
  float EyeHeight(const In& in, float dt) {
    float speed = 1e9f;
    if (hasPrevC_ && dt > 0) speed = std::hypot(in.anchor[0] - prevC_[0], in.anchor[1] - prevC_[1]) / dt;
    for (int i = 0; i < 3; ++i) prevC_[i] = in.anchor[i];
    hasPrevC_ = true;
    const float sample = in.head_ok ? in.head_up : 0.f;
    const bool headOk = in.head_ok;
    Crouch(in, sample, headOk, speed, dt);
    const bool still = in.on_foot && headOk && std::isfinite(speed) && speed < t_.stillSpeed && !crouched_ &&
                       sinceRelease_ >= t_.crouchReleaseSeconds && std::isfinite(sample) && sample >= t_.minSample &&
                       sample <= t_.maxSample;
    if (!still) {
      stillFor_ = 0;
      firstSum_ = 0;
      firstTime_ = 0;
      firstCount_ = 0;
    } else {
      stillFor_ += dt;
      if (stillFor_ >= t_.stillSeconds && dt > 0) {
        const float s = Clampf(sample, t_.minEyeHeight, t_.maxEyeHeight);
        if (!calibrated_) {
          firstSum_ += s;
          firstTime_ += dt;
          ++firstCount_;
          if (firstTime_ >= t_.firstCalibrationSeconds && firstCount_) {
            calibration_ = firstSum_ / float(firstCount_);
            calibrated_ = true;
          }
        } else {
          calibration_ += (s - calibration_) * (1 - std::exp(-dt / t_.calibrationTau));
        }
        ++calibration_samples;
      }
    }
    if (in.fixed_height > 0) {
      source_ = "FIXED";
      return Clampf(in.fixed_height, t_.minEyeHeight, t_.maxEyeHeight);
    }
    source_ = calibrated_ ? "AUTO" : "AUTO_DEFAULT";
    return calibrated_ ? Clampf(calibration_, t_.minEyeHeight, t_.maxEyeHeight) : t_.defaultEyeHeight;
  }
  // RDR1 Rig::crouch (:325-345), verbatim (mode_ == Body: this rig runs only for BODY).
  void Crouch(const In& in, float sample, bool headOk, float speed, float dt) {
    const bool crouched = in.crouching && in.on_foot;
    const bool live = headOk && std::isfinite(sample) && sample > t_.liveMin && sample < t_.maxSample;
    if (crouched && !crouched_) crouchTarget_ = crouchDrop_;
    if (!crouched && crouched_) sinceRelease_ = 0;
    else if (!crouched) sinceRelease_ += dt;
    crouched_ = crouched;
    if (!crouched && sinceRelease_ >= t_.crouchReleaseSeconds && in.on_foot && live && sample >= t_.minSample &&
        std::isfinite(speed) && speed <= t_.standRefMaxSpeed) {
      if (!standRefValid_) {
        standRef_ = sample;
        standRefValid_ = true;
      } else if (dt > 0) {
        standRef_ += (sample - standRef_) * (1 - std::exp(-dt / t_.standRefTau));
      }
    }
    const float ref = standRefValid_ ? standRef_ : calibrated_ ? calibration_ : -1e9f;
    const bool haveRef = standRefValid_ || calibrated_;  // RDR1: ref > 0 (absolute heights > 0 there)
    const float liveDrop = live && haveRef ? Clampf(ref - sample, 0.f, t_.crouchMaxDrop) : -1.f;
    if (crouched) {
      ++crouch_frames;
      if (liveDrop >= 0) crouchTarget_ = liveDrop;
      else {
        crouchTarget_ = t_.crouchNominal;
        ++crouch_nominal_frames;
      }
    } else if (sinceRelease_ < t_.crouchReleaseSeconds && in.on_foot) {
      crouchTarget_ = liveDrop >= 0 ? std::min(crouchTarget_, liveDrop) : crouchTarget_ * .9f;
    } else {
      crouchTarget_ = 0;
    }
    if (!std::isfinite(crouchDrop_)) crouchDrop_ = 0;
    crouchDrop_ += (crouchTarget_ - crouchDrop_) * (dt > 0 ? 1 - std::exp(-dt / t_.crouchTau) : 0.f);
    if (crouchDrop_ < 1e-3f && crouchTarget_ <= 0) crouchDrop_ = 0;
  }

  Tuning t_;
  uint32_t actor_ = 0;
  bool calibrated_ = false;
  float calibration_ = 0, stillFor_ = 0, firstSum_ = 0, firstTime_ = 0;
  unsigned firstCount_ = 0;
  bool hasPrevC_ = false;
  float prevC_[3] = {};
  bool standRefValid_ = false, crouched_ = false;
  float standRef_ = 0, crouchDrop_ = 0, crouchTarget_ = 0, sinceRelease_ = 1e9f;
  float height_ = 0;
  const char* source_ = "AUTO_DEFAULT";
  gta4_vr_knock::Filter filter_;
};

// ---- the 5 s bob meter of the GTA4VR "eye" line (ours) --------------------------------------------------------------
// Peak-to-peak of the eye point and of the animated head joint, both relative to the anchor (cm): vertical (z) and
// horizontal (the diagonal of the x / y box), plus the vertical standard deviation. A BODY eye standing or walking
// shows ~0 vertical (only the AUTO calibration drift / a crouch); the head joint shows the animation's bob.
struct Range {
  float lo_z = 1e9f, hi_z = -1e9f, lo_x = 1e9f, hi_x = -1e9f, lo_y = 1e9f, hi_y = -1e9f;
  double sum_z = 0, sum_zz = 0;
  uint32_t n = 0;
  void Add(const float r[3]) {
    if (!(std::isfinite(r[0]) && std::isfinite(r[1]) && std::isfinite(r[2]))) return;
    lo_x = std::min(lo_x, r[0]);
    hi_x = std::max(hi_x, r[0]);
    lo_y = std::min(lo_y, r[1]);
    hi_y = std::max(hi_y, r[1]);
    lo_z = std::min(lo_z, r[2]);
    hi_z = std::max(hi_z, r[2]);
    sum_z += r[2];
    sum_zz += double(r[2]) * r[2];
    ++n;
  }
  float VertCm() const { return n ? (hi_z - lo_z) * 100.f : -1.f; }
  float HorizCm() const { return n ? std::hypot(hi_x - lo_x, hi_y - lo_y) * 100.f : -1.f; }
  float SdCm() const {
    if (n < 2) return -1.f;
    const double m = sum_z / n, v = std::max(0.0, sum_zz / n - m * m);
    return float(std::sqrt(v) * 100.0);
  }
};
struct Bob {
  Range eye, head;
  void Step(const float eye_rel[3], bool eye_ok, const float head_rel[3], bool head_ok) {
    if (eye_ok) eye.Add(eye_rel);
    if (head_ok) head.Add(head_rel);
  }
  void Reset() { *this = Bob{}; }
};

// ---- CAMERA HEAD without the walk dip (ours, not RDR1's) ---------
// With camera_mode 1 = HEAD the view sank when the player started to walk. HEAD put the eye on the ANIMATED head joint
// (smoothed tau 0.09 s): the walk start / walk / walk-back clips lower that joint by 2..11 cm . RDR1 has no animated
// height in its default camera at all (VrCamera.h:12 BODY: P = capsule + eyeHeight, the calibrated standing height; the
// HMD adds only its own vertical motion from the recenter height). Fix: HEAD keeps the joint HORIZONTALLY (its look:
// the eye rides the neck when Niko leans), the HEIGHT is the BODY rig's steady eye (same calibration, crouch drop,
// ragdoll filter) while the player is on foot; off foot (ragdoll / cover / climb / swim) the joint's own height as
// before, blended over kBlendS so a gate change never jumps. debug.gta4.vr_head_steady_z 0 = the old HEAD (animated
// height), 1 / unset = steady.
inline bool ResolveHeadSteadyZ(bool prop_set, int prop) { return prop_set ? prop != 0 : true; }
struct HeadSteady {
  static constexpr float kBlendS = 0.2f;  // ours: the weight runs 0 <-> 1 in this many seconds
  float w = 0.f;                          // 1 = the steady height, 0 = the joint's height
  bool init = false;
  uint64_t steady_frames = 0, joint_frames = 0;
  // bone = this frame's (smoothed) head joint, world; rig = the BODY rig's step of this frame; want = steady wanted
  // (CAMERA HEAD + the prop + on foot, not ragdolled). Writes the head point.
  void Step(const float bone[3], const Out& rig, bool want, float dt, float out[3]) {
    const float target = want ? 1.f : 0.f;
    if (!init) {
      w = target;
      init = true;
    } else if (dt > 0) {
      const float step = std::min(dt / kBlendS, 1.f);
      w = w < target ? std::min(target, w + step) : std::max(target, w - step);
    }
    if (!std::isfinite(w)) w = target;
    out[0] = bone[0];
    out[1] = bone[1];
    const bool rig_ok = std::isfinite(rig.point[2]);
    out[2] = rig_ok ? bone[2] + w * (rig.point[2] - bone[2]) : bone[2];
    if (rig_ok && w >= 1.f) ++steady_frames;
    else ++joint_frames;
  }
  void Reset() { *this = HeadSteady{}; }
};

}  // namespace gta4_vr_bodyeye
