// CAR HEAD LATCH: pure logic, no guest memory. Host-tested by quest/vr/tests/vr_head_latch_tests.cpp (bash
// quest/vr/tests/run_vr_body_tests.sh).
//
// In a vehicle the first-person eye point is built from Niko's animated head bone in the vehicle's frame (
// g_head_local, gta4_vr_ik.cpp StoreHeadLocal; smoothed in gta4_vr_camera.cpp). The driving animations move that bone:
// the steering / lean clips shift it sideways (the camera in the car would shift left and right with hard steering),
// the idle / road clips bob it vertically (GTA4Body "head NN cm above anchor": 53.6 .. 59.3 cm in the same session
// while parked / driving). The HMD's own 6DoF lean is applied on top of the point by the camera hook and is not touched
// here.
//
// LatchUpdate, once per camera frame with the live head point in the anchor's frame (x right, y forward, z up, metres):
//  - on foot (vehicle false): kOff, the live point passes through;
//  - entering a vehicle (kOff -> vehicle) or a different vehicle entity: kSettling, the live point passes through
//    (the seat-in animation is seen as the game plays it);
//  - settled: every sample of a window within settle_m (1 cm) of the window's first for settle_s (0.5 s): the window's
//    mean is latched. Timeout: no settle within max_s (1.5 s) of the start AND the bone no longer travelling (its drift
//    speed <= drift_mps for tail_s): the mean of that quiet tail is latched (the centre of a bobbing head, not one sample
//    of the bob). While the bone still travels (a slow seat-in, a carjack) the timeout waits and the output stays the
//    live bone (the first cut latched mid-animation, froze the eye, then released with a 25 cm step).
//    A timeout latch is provisional for refine_s (2 s): a stable window completed in that time replaces it (kRefined);
//  - busy (the get-in task 734 runs): no latch is taken (the output is the live bone);
//  - kLatched (mode 1): the latched point instead of the live bone while seated;
//  - re-latch: a different vehicle entity (as entering), leaving (kOff), a recenter (re-settle; the previous latch
//    stays the output until the new one is taken, so a recenter never shows the animation), and a release: the live
//    bone more than release_m (25 cm) from the latch, or more than release_near_m (15 cm) away and moving away faster
//    than release_mps (15 cm/s) for release_hold_s (0.05 s): getting out while the anchor is still the vehicle, a
//    drive-by lean out of the window, a crash knock-about, a get-in that paused at the door and settled there. The
//    camera follows the body from then on; re-settled from live. 15 cm (not 10): a timeout latch taken at one side of a
//    +-7 cm steering swing must survive the swing to the other side;
//  - output blend: every switch of the output's source inside one vehicle (live -> latch, latch -> live, latch -> a new
//    latch) keeps the previous output and fades the offset out with a smoothstep over max(blend_s, |offset| /
//    blend_mps): at most 1.5 * blend_mps * dt per frame on top of the bone's own motion, so the camera hook's 0.6 m
//    smoothing reset never sees a step from the latch. Exit / vehicle change: a new frame, no blend (the camera hook
//    resets its smoothing on the anchor change, as before). A warp of the bone itself (> warp_m 0.6 m in one frame)
//    cancels the blend: the output follows the body at once, as the camera did;
//  - mode 0 (behaviour): the same state machine runs as a shadow (its events and the live-vs-latch delta are logged),
//    the output is always the live point.
//
// DeltaP95: |live - latch| lateral (x) / vertical (z) / forward (y) samples per window (5 s of camera frames), p95 and
// max of the last finished window, for the GTA4Body line (what the animation did while the latch held the eye still).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gta4_vr_head {

struct LatchParams {
  int mode = 1;              // debug.gta4.vr_car_head_latch: 1 latch (default) | 0 live bone (output), shadow only
  float settle_m = 0.01f;    // a stable window: every sample within this distance of the window's first sample
  float settle_s = 0.5f;     // ... for this long
  float max_s = 1.5f;        // no stable window by then: latch the mean of the quiet tail (once it spans tail_s)
  float tail_s = 1.0f;       // the timeout latch: the mean of the quiet samples of the settle's last tail_s seconds
  float refine_s = 2.0f;     // a timeout latch is provisional this long: a stable window in it replaces the latch
  float release_m = 0.25f;   // latched and the live bone this far from the latch: release, re-settle from live
  float max_dt = 0.1f;       // a stalled frame counts at most this much towards the timers
  // (motion-gated timeout): the bone's drift speed |EMA(drift_fast_s) - EMA(drift_slow_s)| / (drift_slow_s -
  // drift_fast_s): a steady velocity passes at gain 1; the 1.3 Hz +-1.75 cm road bob reads ~3 cm/s, a +-1.75 cm
  // square wave ~5 cm/s. Above drift_mps the bone is still travelling: no timeout, the quiet tail restarts.
  float drift_mps = 0.08f;
  float drift_fast_s = 0.1f, drift_slow_s = 0.4f;
  // (motion release): latched, the bone more than release_near_m from the latch and moving away from it faster than
  // release_mps (EMA tau release_tau_s of d|live - latch| / dt) for release_hold_s: release.
  float release_near_m = 0.15f;
  float release_mps = 0.15f;
  float release_hold_s = 0.05f;
  float release_tau_s = 0.03f;
  // Blended switches: the offset at a source switch fades out over max(blend_s, |offset| / blend_mps).
  // blend_s 0 with a huge blend_mps reproduces the first cut's step.
  float blend_s = 0.3f;
  float blend_mps = 0.5f;
  // The bone itself jumped farther than this in one frame (a warp, a ragdoll knock): no blend, the output follows it
  // at once (the camera hook's own 0.6 m reset cuts there, as before; a blend would trail the body by metres).
  float warp_m = 0.6f;
};

enum class Phase : int { kOff = 0, kSettling, kLatched };
enum class Event : int { kNone = 0, kEnter, kAnchor, kExit, kRecenter, kRelease, kSettled, kTimeout, kRefined };

inline const char* EventName(Event e) {
  switch (e) {
    case Event::kNone: return "none";
    case Event::kEnter: return "enter";
    case Event::kAnchor: return "vehicle change";
    case Event::kExit: return "exit";
    case Event::kRecenter: return "recenter";
    case Event::kRelease: return "release";
    case Event::kSettled: return "settled";
    case Event::kTimeout: return "timeout";
    case Event::kRefined: return "refined";
  }
  return "?";
}

struct LatchState {
  Phase phase = Phase::kOff;
  uint32_t entity = 0;
  float since_s = 0.0f;     // time in the current settle
  float stable_s = 0.0f;    // time of the current stable window
  float win_ref[3] = {};    // the window's first sample
  float win_sum[3] = {};    // sum of the window's samples
  uint32_t win_n = 0;
  float tail_sum[3] = {};   // quiet samples with since_s > max_s - tail_s (the timeout latch); restarts on motion
  uint32_t tail_n = 0;
  float tail_t = 0.0f;      // time the quiet tail spans
  bool has_latch = false;   // latch[] valid (kLatched, or kSettling after a recenter: still the output)
  float latch[3] = {};
  float last_settle_s = 0.0f;  // since_s when the last latch was taken
  bool provisional = false;    // the latch came from a timeout and refine_s has not passed
  float latched_s = 0.0f;      // time since the latch
  // drift (the timeout's motion gate)
  float ema_f[3] = {}, ema_s[3] = {};
  float drift = 0.0f;  // m/s, this frame
  // motion release
  float r_prev = 0.0f;  // |live - latch| the previous frame
  float r_rate = 0.0f;  // its smoothed rate, m/s (> 0: moving away)
  float away_s = 0.0f;  // time near-and-moving-away has held
  // output blend
  bool has_out = false;    // out_prev[] valid in the current vehicle's frame
  bool out_latch = false;  // the previous output's source was the latch
  float out_prev[3] = {};  // the previous output
  float out_src[3] = {};   // the previous target (a changed latch value is a switch too)
  float live_prev[3] = {};  // the previous live bone (warp test)
  float blend_off[3] = {};  // output - target at the switch, faded out
  float blend_t = 0.0f, blend_len = 0.0f;  // blend_len 0: no blend running
  uint32_t latches = 0, timeouts = 0, relatches = 0, releases = 0, refines = 0;
  uint32_t motion_releases = 0, blends = 0;
  uint32_t held_timeouts = 0;  // frames a due timeout waited (the bone still travelling, or busy)
};

struct LatchOut {
  float head[3] = {};     // the point the camera uses (anchor frame)
  bool latched = false;   // phase kLatched (in either mode)
  bool delta_valid = false;
  float delta[3] = {};    // live - latch (phase kLatched; also in mode 0)
  bool blending = false;  // a source switch is being faded
  Event event = Event::kNone;
};

inline float Dist3(const float a[3], const float b[3]) {
  const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
  return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}

inline float Smoothstep01(float u) {
  u = std::clamp(u, 0.0f, 1.0f);
  return u * u * (3.0f - 2.0f * u);
}

inline void StartSettle(LatchState& s, const float live[3], bool keep_latch) {
  s.phase = Phase::kSettling;
  s.since_s = 0.0f;
  s.stable_s = 0.0f;
  for (int i = 0; i < 3; ++i) {
    s.win_ref[i] = live[i];
    s.win_sum[i] = live[i];
    s.tail_sum[i] = 0.0f;
  }
  s.win_n = 1;
  s.tail_n = 0;
  s.tail_t = 0.0f;
  s.provisional = false;
  if (!keep_latch) s.has_latch = false;
}

// The stable-window test: true once every sample since the window's first is within settle_m of it for settle_s.
inline bool WindowStep(LatchState& s, const float live[3], float dt, const LatchParams& p) {
  if (Dist3(live, s.win_ref) > p.settle_m) {
    for (int i = 0; i < 3; ++i) {
      s.win_ref[i] = live[i];
      s.win_sum[i] = live[i];
    }
    s.win_n = 1;
    s.stable_s = 0.0f;
  } else {
    for (int i = 0; i < 3; ++i) s.win_sum[i] += live[i];
    ++s.win_n;
    s.stable_s += dt;
  }
  return s.stable_s >= p.settle_s;
}

// The motion-release tracker restarts from the current distance (a new / refined latch).
inline void ResetAway(LatchState& s, const float live[3]) {
  s.r_prev = Dist3(live, s.latch);
  s.r_rate = 0.0f;
  s.away_s = 0.0f;
}

// live: the head bone in the anchor's frame this frame. entity / vehicle: the anchor (gta4_quest_vr::PlayerAnchor).
// recenter: the HMD was recentred since the previous call. dt: seconds since the previous call. busy: a game task known
// to move the bone runs (the get-in task 734): no latch is taken while it does.
inline LatchOut LatchUpdate(LatchState& s, const float live[3], uint32_t entity, bool vehicle, bool recenter, float dt,
                            const LatchParams& p, bool busy = false) {
  LatchOut out;
  dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, p.max_dt);
  if (!vehicle || entity == 0) {
    if (s.phase != Phase::kOff) {
      out.event = Event::kExit;
      s.phase = Phase::kOff;
      s.entity = 0;
      s.has_latch = false;
    }
    // another frame (the ped's): the camera hook resets its smoothing on the anchor change; no blend across frames
    s.has_out = false;
    s.blend_len = 0.0f;
    for (int i = 0; i < 3; ++i) out.head[i] = live[i];
    return out;
  }
  const bool fresh = s.phase == Phase::kOff || entity != s.entity;
  if (fresh) {
    for (int i = 0; i < 3; ++i) s.ema_f[i] = s.ema_s[i] = live[i];
    s.drift = 0.0f;
    s.has_out = false;  // a new vehicle's frame
    s.blend_len = 0.0f;
  } else {
    const float kf = 1.0f - std::exp(-dt / std::max(p.drift_fast_s, 1e-3f));
    const float ks = 1.0f - std::exp(-dt / std::max(p.drift_slow_s, 1e-3f));
    for (int i = 0; i < 3; ++i) {
      s.ema_f[i] += (live[i] - s.ema_f[i]) * kf;
      s.ema_s[i] += (live[i] - s.ema_s[i]) * ks;
    }
    s.drift = Dist3(s.ema_f, s.ema_s) / std::max(p.drift_slow_s - p.drift_fast_s, 1e-3f);
  }
  bool far = false, moving_away = false;
  if (s.phase == Phase::kLatched && !fresh) {
    const float r = Dist3(live, s.latch);
    if (dt > 0.0f) {
      const float k = 1.0f - std::exp(-dt / std::max(p.release_tau_s, 1e-3f));
      s.r_rate += ((r - s.r_prev) / dt - s.r_rate) * k;
    }
    s.r_prev = r;
    s.away_s = (r > p.release_near_m && s.r_rate > p.release_mps) ? s.away_s + dt : 0.0f;
    far = r > p.release_m;
    moving_away = s.away_s > 0.0f && s.away_s >= p.release_hold_s;
  }
  if (s.phase == Phase::kOff) {
    StartSettle(s, live, false);
    s.entity = entity;
    out.event = Event::kEnter;
  } else if (entity != s.entity) {
    StartSettle(s, live, false);
    s.entity = entity;
    ++s.relatches;
    out.event = Event::kAnchor;
  } else if (recenter) {
    StartSettle(s, live, s.has_latch);
    ++s.relatches;
    out.event = Event::kRecenter;
  } else if (s.phase == Phase::kLatched && (far || moving_away)) {
    StartSettle(s, live, false);
    ++s.releases;
    if (!far) ++s.motion_releases;
    out.event = Event::kRelease;
  } else if (s.phase == Phase::kSettling) {
    s.since_s += dt;
    const bool quiet = s.drift <= p.drift_mps && !busy;
    if (!quiet) {  // still travelling: the timeout's tail restarts
      for (int i = 0; i < 3; ++i) s.tail_sum[i] = 0.0f;
      s.tail_n = 0;
      s.tail_t = 0.0f;
    } else if (s.since_s > p.max_s - p.tail_s) {
      for (int i = 0; i < 3; ++i) s.tail_sum[i] += live[i];
      ++s.tail_n;
      s.tail_t += dt;
    }
    if (WindowStep(s, live, dt, p) && !busy) {
      for (int i = 0; i < 3; ++i) s.latch[i] = s.win_sum[i] / float(s.win_n);
      out.event = Event::kSettled;
    } else if (s.since_s >= p.max_s) {
      if (quiet && s.tail_t + 1e-4f >= p.tail_s) {
        for (int i = 0; i < 3; ++i) s.latch[i] = s.tail_n ? s.tail_sum[i] / float(s.tail_n) : live[i];
        ++s.timeouts;
        out.event = Event::kTimeout;
      } else {
        ++s.held_timeouts;
      }
    }
    if (out.event == Event::kSettled || out.event == Event::kTimeout) {
      s.phase = Phase::kLatched;
      s.has_latch = true;
      s.last_settle_s = s.since_s;
      s.provisional = out.event == Event::kTimeout;
      s.latched_s = 0.0f;
      ResetAway(s, live);
      ++s.latches;
    }
  } else if (s.phase == Phase::kLatched && s.provisional) {
    // the stable window keeps running after a timeout: one completed within refine_s replaces the latch
    s.latched_s += dt;
    if (WindowStep(s, live, dt, p) && !busy) {
      for (int i = 0; i < 3; ++i) s.latch[i] = s.win_sum[i] / float(s.win_n);
      s.provisional = false;
      ResetAway(s, live);
      ++s.refines;
      out.event = Event::kRefined;
    } else if (s.latched_s >= p.refine_s) {
      s.provisional = false;
    }
  }
  out.latched = s.phase == Phase::kLatched;
  if (out.latched) {
    out.delta_valid = true;
    for (int i = 0; i < 3; ++i) out.delta[i] = live[i] - s.latch[i];
  }
  const bool use_latch = p.mode == 1 && s.has_latch && s.phase != Phase::kOff;
  float target[3];
  for (int i = 0; i < 3; ++i) target[i] = use_latch ? s.latch[i] : live[i];
  // A switch of the output's source inside this vehicle (a runtime mode change too): fade from the previous output.
  // A warp of the bone itself cancels any blend: the output follows the body at once.
  const bool warp = s.has_out && Dist3(live, s.live_prev) > p.warp_m;
  const bool switched =
      s.has_out && (use_latch != s.out_latch || (use_latch && Dist3(target, s.out_src) > 0.0f));
  if (warp) {
    s.blend_len = 0.0f;
  } else if (switched) {
    float off[3];
    for (int i = 0; i < 3; ++i) off[i] = s.out_prev[i] - target[i];
    const float m = std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]);
    const float len = std::max(p.blend_s, m / std::max(p.blend_mps, 1e-6f));
    if (m > 0.0f && len > 0.0f && std::isfinite(len)) {
      for (int i = 0; i < 3; ++i) s.blend_off[i] = off[i];
      s.blend_t = 0.0f;
      s.blend_len = len;
      ++s.blends;
    } else {
      s.blend_len = 0.0f;
    }
  }
  float keep = 0.0f;  // the share of the switch offset still shown
  if (s.blend_len > 0.0f) {
    s.blend_t += dt;  // the switch frame already moves a step (no one-frame freeze)
    if (s.blend_t >= s.blend_len) {
      s.blend_len = 0.0f;
    } else {
      keep = 1.0f - Smoothstep01(s.blend_t / s.blend_len);
      out.blending = true;
    }
  }
  for (int i = 0; i < 3; ++i) {
    out.head[i] = target[i] + s.blend_off[i] * keep;
    s.out_prev[i] = out.head[i];
    s.out_src[i] = target[i];
    s.live_prev[i] = live[i];
  }
  s.has_out = true;
  s.out_latch = use_latch;
  return out;
}

// ---- live-vs-latch delta statistics ---------------------------------------------------------------------------------
// Step once per camera frame: has_sample = LatchOut::delta_valid. A window closes after window_s of frames; its p95
// (nearest rank) and max of |lateral| / |vertical| / |forward| become the reported values (-1: no samples in it).
// Beyond kCap samples in one window (5 s at > 200 fps) the rest are dropped.
struct DeltaP95 {
  static constexpr uint32_t kCap = 1024;
  float window_s = 5.0f;
  float t = 0.0f;
  uint32_t n = 0;
  float lat[kCap] = {}, vert[kCap] = {}, fwd[kCap] = {};
  // last finished window
  float lat_p95 = -1.0f, lat_max = -1.0f, vert_p95 = -1.0f, vert_max = -1.0f, fwd_p95 = -1.0f, fwd_max = -1.0f;
  uint32_t last_n = 0;
  uint32_t windows = 0;

  static void Stats(float* v, uint32_t count, float* p95, float* mx) {
    if (count == 0) {
      *p95 = -1.0f;
      *mx = -1.0f;
      return;
    }
    const uint32_t rank = uint32_t(std::ceil(0.95f * float(count)));  // nearest rank, 1-based
    const uint32_t k = std::min(count, std::max(rank, 1u)) - 1u;
    std::nth_element(v, v + k, v + count);
    *p95 = v[k];
    *mx = *std::max_element(v, v + count);
  }
  void Step(bool has_sample, const float d[3], float dt) {
    if (has_sample && n < kCap) {
      lat[n] = std::fabs(d[0]);
      fwd[n] = std::fabs(d[1]);
      vert[n] = std::fabs(d[2]);
      ++n;
    }
    t += std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 1.0f);
    if (t >= window_s) {
      Stats(lat, n, &lat_p95, &lat_max);
      Stats(vert, n, &vert_p95, &vert_max);
      Stats(fwd, n, &fwd_p95, &fwd_max);
      last_n = n;
      ++windows;
      n = 0;
      t = 0.0f;
    }
  }
};

}  // namespace gta4_vr_head
