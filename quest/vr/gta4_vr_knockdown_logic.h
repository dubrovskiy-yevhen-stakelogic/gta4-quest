// KNOCK-DOWN VIEW: when the player is ragdolled (thrown out of a vehicle, knocked off a bike, knocked down on foot) the
// first-person eye leaves the head, the way RDR1 VR does it (native\src\vr\VrCamera.h BODY mode + VrHeadShow.h). Pure
// logic, host-tested in quest/vr/tests/vr_car_rigid_tests.cpp; the guest reads are in gta4_vr_car_rigid.cpp, called
// from the camera hook.
//
// Ported from RDR1 verbatim:
//  - Filter (VrCamera.h:346-357 filter): snap when not initialised / non-finite / farther than snapDistance 3 m;
//    ragdoll: tau ragdollTau 0.25 s and recovery armed; after it tau = 0.25 (1 - t / recoverySeconds 0.5) until 0.005 s;
//    a = 1 - exp(-dt / tau). Comfort = exactly this (no fade, no vignette; the HMD stays live on top, world up fixed).
//  - EyeHeight (VrCamera.h:285-322 eyeHeight, without the crouch): samples only standing still on foot (speed under
//    0.10 m/s for 0.5 s), the first calibration a 1 s mean, then tau 3 s, clamped.
//  - HeadShow Machine (VrHeadShow.h Machine::step, whole): show above 40 cm for 100 ms, hide under 28 cm at once,
//    inside guard 22 cm, the 28..40 cm band hides after 1 s, a head sample older than 200 ms holds, hides after 800 ms.
// GTA IV adaptations (NOT RDR1):
//  - the eye target is the ped position (CEntity matrix +48: GTA IV has no capsule base) + the calibrated eye height on
//    world Z; the eye-height numbers are re-based to the ped origin (default 0.65 m, clamp 0.40..1.00, plausible samples
//    0.30..1.20; RDR1: 1.62, 1.3..2.0 above the capsule base) - unmeasured on the device.
//  - outside a knock-down the filter passes the head-bone eye through (RDR1's BODY camera always sits on the capsule;
//    GTA IV's first person sits on the head bone), so the knock-down starts from the current eye without a jump and the
//    recovery returns to the head-bone eye.
//  - the episode includes the get-up tasks (205-208, 2117) after the ragdoll, with a 200 ms grace when neither holds
//    (KnockConfig::grace_s: a one-frame gap must not end it); the head show only runs during an episode
//    (a room-scale lean of 40 cm on foot must not show the head).
//  - mode 2 BEHIND adds RDR1's HORSE VIEW THIRD PERSON offset (GameXr.cpp:3290-3298: 3.2 m behind along the view heading,
//    1.1 m up) to the target, faded out over the recovery; RDR1 does not use it for a knock-down.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gta4_vr_knock {

struct V3 {
  float x = 0.0f, y = 0.0f, z = 0.0f;
};

// ---- Filter (VrCamera.h Tuning ragdollTau / recoverySeconds / snapDistance) ----
struct FilterTuning {
  float ragdoll_tau = 0.25f, recovery_s = 0.5f, snap_m = 3.0f;
};
struct Filter {
  bool init = false, recovering = false;
  float recover_t = 0.0f;
  V3 out{};
  uint32_t snaps = 0, filtered = 0;
  void Reset() {
    init = false;
    recovering = false;
    recover_t = 0.0f;
  }
  V3 Step(V3 target, bool ragdoll, float dt, const FilterTuning& t = {}) {
    const float dx = target.x - out.x, dy = target.y - out.y, dz = target.z - out.z;
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (!init || !std::isfinite(d2) || d2 > t.snap_m * t.snap_m) {
      out = target;
      init = true;
      recovering = false;
      ++snaps;
      return out;
    }
    float tau = 0.0f;
    if (ragdoll) {
      tau = t.ragdoll_tau;
      recovering = true;
      recover_t = 0.0f;
    } else if (recovering) {
      recover_t += dt;
      tau = t.ragdoll_tau * (1.0f - recover_t / t.recovery_s);  // shrink the lag back to 0
      if (tau <= 0.005f) {
        recovering = false;
        tau = 0.0f;
      }
    }
    if (tau <= 0.0f) {
      out = target;
      return out;
    }
    const float a = dt > 0.0f ? 1.0f - std::exp(-dt / tau) : 0.0f;
    out.x += dx * a;
    out.y += dy * a;
    out.z += dz * a;
    ++filtered;
    return out;
  }
};

// ---- EyeHeight (VrCamera.h eyeHeight; GTA IV re-based numbers) ----
struct EyeTuning {
  float default_m = 0.65f, min_m = 0.40f, max_m = 1.00f, min_sample = 0.30f, max_sample = 1.20f;
  float still_speed = 0.10f, still_s = 0.5f, first_s = 1.0f, tau_s = 3.0f;
};
struct EyeHeight {
  bool calibrated = false;
  float calibration = 0.0f, still_for = 0.0f, first_sum = 0.0f, first_time = 0.0f;
  int first_count = 0;
  uint32_t samples = 0;
  // sample = head bone z - ped z; still = on foot, standing, not knocked down.
  float Step(float sample, bool on_foot, float speed, float dt, const EyeTuning& t = {}) {
    const bool still = on_foot && std::isfinite(speed) && speed < t.still_speed && std::isfinite(sample) &&
                       sample >= t.min_sample && sample <= t.max_sample;
    if (!still) {
      still_for = 0.0f;
      first_sum = 0.0f;
      first_time = 0.0f;
      first_count = 0;
    } else {
      still_for += dt;
      if (still_for >= t.still_s && dt > 0.0f) {
        const float s = std::clamp(sample, t.min_m, t.max_m);
        if (!calibrated) {
          first_sum += s;
          first_time += dt;
          ++first_count;
          if (first_time >= t.first_s && first_count) {
            calibration = first_sum / float(first_count);
            calibrated = true;
          }
        } else {
          calibration += (s - calibration) * (1.0f - std::exp(-dt / t.tau_s));
        }
        ++samples;
      }
    }
    return Value(t);
  }
  float Value(const EyeTuning& t = {}) const {
    return calibrated ? std::clamp(calibration, t.min_m, t.max_m) : t.default_m;
  }
};

// ---- HeadShow (VrHeadShow.h Config / Machine; guid / gate-class statistics and the episode ring left out) ----
struct ShowConfig {
  bool on = true;
  float show_m = 0.40f, hide_m = 0.28f, inside_m = 0.22f, hat_m = 0.60f;
  uint64_t show_ns = 100'000'000ull, hide_ns = 0, band_ns = 1'000'000'000ull, stale_hide_ns = 800'000'000ull;
};
constexpr uint64_t kHeadMaxAgeNs = 200'000'000ull;
struct ShowInput {
  uint64_t now = 0;
  bool eye_ok = false;
  float eye[3] = {};
  bool head_ok = false;
  float head[3] = {};
  uint64_t head_ns = 0;
};
enum Verdict : uint8_t { kStep, kStale, kBadEye, kOff };
struct ShowMachine {
  bool shown = false;
  uint64_t far_since = 0, near_since = 0, band_since = 0, stale_since = 0;
  float last_m = -1.0f, max_m = 0.0f;
  uint64_t shows = 0, hides = 0, inside_guards = 0, band_hides = 0, stale_hides = 0, stale_holds = 0, bad_eye_holds = 0,
           steps = 0;
  void Hide() {
    shown = false;
    ++hides;
    far_since = near_since = band_since = 0;
  }
  Verdict Step(const ShowInput& in, const ShowConfig& c) {
    if (!c.on) {
      if (shown) Hide();
      far_since = near_since = band_since = 0;
      return kOff;
    }
    if (!in.eye_ok || !std::isfinite(in.eye[0] + in.eye[1] + in.eye[2])) {
      ++bad_eye_holds;
      return kBadEye;
    }
    if (!in.head_ok || !in.head_ns || (in.now > in.head_ns && in.now - in.head_ns > kHeadMaxAgeNs) ||
        !std::isfinite(in.head[0] + in.head[1] + in.head[2])) {
      ++stale_holds;
      if (!stale_since) stale_since = in.now ? in.now : 1;
      if (shown && in.now >= stale_since && in.now - stale_since >= c.stale_hide_ns) {
        ++stale_hides;
        Hide();
      }
      return kStale;
    }
    stale_since = 0;
    const float dx = in.eye[0] - in.head[0], dy = in.eye[1] - in.head[1], dz = in.eye[2] - in.head[2];
    const float m = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(m)) {
      ++bad_eye_holds;
      return kBadEye;
    }
    ++steps;
    last_m = m;
    max_m = std::max(max_m, m);
    const auto since = [&](uint64_t& t, uint64_t dwell) {
      if (!t) t = in.now ? in.now : 1;
      return in.now >= t && in.now - t >= dwell;
    };
    if (m < c.inside_m) {  // the camera is in the head again: hidden on this frame
      if (shown) {
        ++inside_guards;
        Hide();
      }
      far_since = near_since = band_since = 0;
      return kStep;
    }
    if (!shown) {
      near_since = band_since = 0;
      if (m > c.show_m) {
        if (since(far_since, c.show_ns)) {
          shown = true;
          ++shows;
          far_since = 0;
        }
      } else {
        far_since = 0;
      }
    } else {
      far_since = 0;
      if (m < c.hide_m) {
        band_since = 0;
        if (since(near_since, c.hide_ns)) Hide();
      } else if (m <= c.show_m) {
        near_since = 0;
        if (since(band_since, c.band_ns)) {
          ++band_hides;
          Hide();
        }
      } else {
        near_since = band_since = 0;
      }
    }
    return kStep;
  }
};

// ---- the knock-down episode (GTA IV glue logic) ----
struct KnockConfig {
  int mode = 0;  // 0 off, 1 RDR (eye over the ped at eye height), 2 BEHIND (+ RDR1 third-person offset)
  float behind_m = 3.2f, behind_up_m = 1.1f;
  // (NOT RDR1): the episode survives a gap this long between the ragdoll flag clearing and a get-up task appearing
  // (or a one-frame flag drop), so the eye does not return to the head bone mid get-up.
  float grace_s = 0.2f;
  FilterTuning filter{};
  EyeTuning eye{};
  ShowConfig show{};
};
struct KnockIn {
  float dt = 0.0f;
  uint64_t now_ns = 0;
  bool ragdoll = false;     // IS_PED_RAGDOLL: *(ped+1800) == 6 (the phInst clause is logged only)
  bool getting_up = false;  // a get-up task after the ragdoll
  bool on_foot = false;     // the on-foot anchor (eye-height calibration)
  bool ped_ok = false;
  V3 ped{};          // ped position
  float ped_speed = 0.0f;
  bool head_ok = false;
  V3 head{};         // raw (uncollapsed) head joint, world
  uint64_t head_ns = 0;
  V3 eye_head{};     // this frame's normal first-person head point (what the camera would use)
  V3 view_fwd{1, 0, 0};  // horizontal view heading (mode 2)
};
struct KnockState {
  Filter filter;
  EyeHeight eye;
  ShowMachine show;
  bool episode = false;   // knocked down or getting up after it
  float recover_from = 0.0f;
  float grace_t = 0.0f;   // time since neither the ragdoll flag nor a get-up task held (episode still on)
  uint32_t episodes = 0, refusals = 0, graces = 0;  // graces: episodes kept alive by the grace (bridged a gap)
};
struct KnockOut {
  bool override_head = false;  // the camera uses `head` instead of its head point
  V3 head{};
  bool episode = false;
};
inline void KnockReset(KnockState& s) {
  s.filter.Reset();
  if (s.show.shown) s.show.Hide();
  s.show.far_since = s.show.near_since = s.show.band_since = s.show.stale_since = 0;
  s.episode = false;
  s.grace_t = 0.0f;
}
// Before the eye offset: the head point. Mode 0 = nothing (the caller then keeps the old path byte-identical).
inline KnockOut KnockStep(KnockState& s, const KnockIn& in, const KnockConfig& c) {
  KnockOut o;
  if (c.mode == 0) {
    KnockReset(s);
    return o;
  }
  const float dt = std::clamp(std::isfinite(in.dt) ? in.dt : 0.0f, 0.0f, 0.1f);
  if (in.ped_ok && in.head_ok && !s.episode && !in.ragdoll)
    s.eye.Step(in.head.z - in.ped.z, in.on_foot, in.ped_speed, dt, c.eye);
  const bool was = s.episode;
  if (in.ragdoll && in.ped_ok) {
    if (!was) ++s.episodes;
    if (was && s.grace_t > 0.0f) ++s.graces;
    s.episode = true;
    s.grace_t = 0.0f;
  } else if (was && in.ped_ok && in.getting_up) {
    if (s.grace_t > 0.0f) ++s.graces;
    s.grace_t = 0.0f;
  } else if (was && in.ped_ok && s.grace_t + dt < c.grace_s) {
    s.grace_t += dt;  // neither flag this frame: the episode holds for grace_s
  } else {
    s.episode = false;
    s.grace_t = 0.0f;
  }
  if (in.ragdoll && !in.ped_ok) ++s.refusals;
  V3 target = in.eye_head;
  bool knocked = false;
  if (s.episode) {
    knocked = true;
    target = {in.ped.x, in.ped.y, in.ped.z + s.eye.Value(c.eye)};
  }
  float off = 0.0f;
  if (c.mode == 2) {
    if (knocked) off = 1.0f;
    else if (s.filter.recovering) off = std::max(0.0f, 1.0f - s.filter.recover_t / c.filter.recovery_s);
  }
  if (knocked || s.filter.recovering) {
    const float fl = std::sqrt(in.view_fwd.x * in.view_fwd.x + in.view_fwd.y * in.view_fwd.y);
    if (off > 0.0f && fl > 1e-3f) {
      // the eye-head base moves with the offset; recovery fades it (no 3.4 m snap)
      target.x -= in.view_fwd.x / fl * c.behind_m * off;
      target.y -= in.view_fwd.y / fl * c.behind_m * off;
      target.z += c.behind_up_m * off;
    }
  }
  // the filter runs every frame (pass-through outside an episode): the knock-down starts from the current eye. Mode 2's
  // first frame moves 3.4 m: the snap rule would jump, so the offset's own path is not filtered by distance there.
  FilterTuning ft = c.filter;
  if (c.mode == 2) ft.snap_m = std::max(ft.snap_m, c.behind_m + c.behind_up_m + 3.0f);
  const V3 eye = s.filter.Step(target, knocked, dt, ft);
  o.episode = knocked;
  o.override_head = knocked || s.filter.recovering;
  o.head = eye;
  return o;
}
// After the eye offset: the head show (only during an episode or its recovery) -> the view mode (1 = head drawn).
inline int KnockView(KnockState& s, const KnockIn& in, const float eye[3], bool eye_ok, const KnockConfig& c) {
  if (c.mode == 0) return 0;
  if (!s.episode && !s.filter.recovering) {
    if (s.show.shown) s.show.Hide();
    s.show.far_since = s.show.near_since = s.show.band_since = s.show.stale_since = 0;
    return 0;
  }
  ShowInput si;
  si.now = in.now_ns;
  si.eye_ok = eye_ok;
  for (int i = 0; i < 3; ++i) si.eye[i] = eye[i];
  si.head_ok = in.head_ok;
  si.head[0] = in.head.x;
  si.head[1] = in.head.y;
  si.head[2] = in.head.z;
  si.head_ns = in.head_ns;
  s.show.Step(si, c.show);
  return s.show.shown ? 1 : 0;
}

}  // namespace gta4_vr_knock
