// Rotational re-projection of the camera's non-head yaw (car yaw with CAR VIEW LOCKED, smooth stick turn on foot,
// the chase camera with GAME CAMERA) on every showing of a pair. Std only, host-tested
// (quest/xr/tests/xr_yawfix_tests.cpp).
//
// The layer of a pair carries only the head pose in LOCAL it was rendered with; the game's view basis B (LOCAL ->
// game world: x -> right, y -> up (Z), z -> -front) is not in it. When B turns by dpsi about world up between the
// pair's camera commit and the showing, the world pixels belong to LOCAL direction R_a(-dpsi) * q * v, a = B^-1 * Z
// (the basis' world up in LOCAL; (0, 1, 0) for a level basis), so the layer is submitted at orientation
// R_a(-dpsi) * q (eyes rotated about the head point the same way).
//
// Follow-up: dpsi = scale * omega * dev, dev = (pdt - t_commit) - mean(pdt - t_commit): keyed on the time the pair's
// basis yaw was sampled (its CommitCamera), not on the pose's display_time (the XR thread's publish time plus lead,
// quantised to the 13.9 ms display period: up to omega x 13.9 ms between pairs). The running mean (per showing, ~1.8
// s) removes the constant render latency, so the mean correction is 0 with any pose lead (AUTO, HEAD PREDICTION OFF,
// debug.gta4.xr_pose_lead) and the clock offset of XrTime vs steady_clock cancels. Two showings of one image differ
// by exactly omega x their display period.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace quest_yawfix {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;

// Mode: debug.gta4.xr_yawfix (-1 / unset = menu "turn_reproj": 0 OFF, 1 WORLD STABLE, 2 HALF), 3 = measure only
// (statistics and the log line, the layer untouched). Anything else = 0 (fail closed).
inline int ResolveMode(int prop, int menu) {
  const int m = prop >= 0 ? prop : menu;
  return (m >= 0 && m <= 3) ? m : 0;
}
inline double ModeScale(int mode) { return mode == 1 ? 1.0 : mode == 2 ? 0.5 : 0.0; }
// The scale the gates and statistics run with: mode 3 measures what WORLD STABLE would apply.
inline double EvalScale(int mode) { return mode == 3 ? 1.0 : ModeScale(mode); }

// Rotate v by the unit quaternion q = {x, y, z, w}.
inline void QuatRotate(const float q[4], const double v[3], double out[3]) {
  const double x = q[0], y = q[1], z = q[2], w = q[3];
  // t = 2 * cross(q.xyz, v); out = v + w * t + cross(q.xyz, t)
  const double tx = 2.0 * (y * v[2] - z * v[1]), ty = 2.0 * (z * v[0] - x * v[2]), tz = 2.0 * (x * v[1] - y * v[0]);
  out[0] = v[0] + w * tx + (y * tz - z * ty);
  out[1] = v[1] + w * ty + (z * tx - x * tz);
  out[2] = v[2] + w * tz + (x * ty - y * tx);
}

inline bool Finite3(const float v[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

// Yaw (radians, atan2(front.y, front.x), world Z up, CCW = a left turn) of the view basis B from the committed
// camera: right / up of the final camera in the game world (camera = B * R(q)) and the head orientation q in LOCAL.
// B's LOCAL -z column = Cam * R(q)^-1 * (0, 0, -1); Cam maps camera x / y / z to right / up / right x up.
// Returns false when the basis front is (nearly) vertical or the input / result is not finite.
inline bool BasisYaw(const float right[3], const float up[3], const float q[4], double* psi) {
  const float qi[4] = {-q[0], -q[1], -q[2], q[3]};
  const double minus_z[3] = {0.0, 0.0, -1.0};
  double c[3];
  QuatRotate(qi, minus_z, c);  // R(q)^-1 * (0,0,-1) in camera coordinates
  const double r[3] = {right[0], right[1], right[2]}, u[3] = {up[0], up[1], up[2]};
  const double b[3] = {r[1] * u[2] - r[2] * u[1], r[2] * u[0] - r[0] * u[2], r[0] * u[1] - r[1] * u[0]};
  const double f[3] = {r[0] * c[0] + u[0] * c[1] + b[0] * c[2], r[1] * c[0] + u[1] * c[1] + b[1] * c[2],
                       r[2] * c[0] + u[2] * c[1] + b[2] * c[2]};
  const double h = std::sqrt(f[0] * f[0] + f[1] * f[1]);
  if (!(h > 0.2)) return false;  // also catches NaN
  const double a = std::atan2(f[1], f[0]);
  if (!std::isfinite(a)) return false;
  *psi = a;
  return true;
}

// The basis' world up (game Z) in LOCAL: a = B^-1 * Z = R(q) * Cam^T * Z, Cam^T * Z = (right.z, up.z, (right x up).z).
// (0, 1, 0) for a level basis (LOCKED TO CAR, on foot); tilted by LOCKED + TILT, GAME CAMERA, cutscene cameras.
// Returns false when the input is not finite or the basis is not orthonormal (|a| off 1 by more than 1 %).
inline bool BasisUpLocal(const float right[3], const float up[3], const float q[4], float axis[3]) {
  const double cz[3] = {right[2], up[2], double(right[0]) * up[1] - double(right[1]) * up[0]};
  double a[3];
  QuatRotate(q, cz, a);
  const double n = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
  if (!(std::fabs(n - 1.0) < 0.01)) return false;  // also catches NaN
  for (int i = 0; i < 3; ++i) axis[i] = float(a[i] / n);
  return true;
}

inline double WrapPi(double a) {
  if (!std::isfinite(a)) return a;
  while (a > kPi) a -= 2.0 * kPi;
  while (a < -kPi) a += 2.0 * kPi;
  return a;
}

// Basis yaw rate from the camera commits (title thread, under the commit lock).
// Cut (rate to 0, counted): a step above cut_deg in one commit (snap 30 / 45; a fixed 5 deg cut also cut the SMOOTH
// stick turn, 149 deg/s, on every commit slower than 33.6 ms) or a rate above max_rate_dps (snap turns at any frame
// time up to 125 ms, camera cuts). A gap above gap_s or a non-finite input restarts the history.
// Merged (the rate waits for the next commit, counted): commits closer than min_dt_s (kM29UpdateMinGapNs: the hook's
// second call of one game frame), and a commit of the same pose serial with the same yaw within dup_s (the same call
// further apart; no per-game-frame id reaches CommitCamera).
struct RateTracker {
  double cut_deg = 20.0;
  double max_rate_dps = 240.0;
  double gap_s = 0.2;
  double min_dt_s = 0.003;
  double dup_s = 0.012;
  double alpha = 0.5;  // EMA weight of the newest per-commit rate (~2 commits)
  bool have = false;
  double last_t = 0.0, last_psi = 0.0;
  uint32_t last_serial = 0;
  double omega = 0.0;  // rad/s, filtered
  uint32_t cuts = 0, merged = 0;

  enum Result : int { kNoted = 0, kMerged, kRestart, kCut };
  int Note(double t_s, double psi, uint32_t serial = 0) {
    if (!std::isfinite(t_s) || !std::isfinite(psi) || !have || !(t_s - last_t < gap_s) || t_s < last_t) {
      have = std::isfinite(t_s) && std::isfinite(psi);
      last_t = t_s;
      last_psi = psi;
      last_serial = serial;
      omega = 0.0;
      return kRestart;
    }
    const double dt = t_s - last_t;
    const double d = WrapPi(psi - last_psi);
    if (dt < min_dt_s || (serial != 0 && serial == last_serial && std::fabs(d) < 1e-6 && dt < dup_s)) {
      ++merged;
      return kMerged;
    }
    last_t = t_s;
    last_psi = psi;
    last_serial = serial;
    const double rate = d / dt;
    if (std::fabs(d) > cut_deg * kDeg || std::fabs(rate) > max_rate_dps * kDeg) {
      omega = 0.0;
      ++cuts;
      return kCut;
    }
    omega = alpha * rate + (1.0 - alpha) * omega;
    if (!std::isfinite(omega)) {  // fail closed: restart
      have = false;
      omega = 0.0;
      return kRestart;
    }
    return kNoted;
  }
};

// One camera commit with a basis yaw: what the XR thread needs to key a shown pair (by its pose serial).
struct CommitRec {
  uint32_t serial = 0;
  int64_t t_ns = 0;        // steady_clock of the commit (the time the basis yaw was sampled)
  double psi = 0.0;        // basis yaw, rad
  float axis[3] = {0.0f, 1.0f, 0.0f};  // the basis' world up in LOCAL (BasisUpLocal)
  bool axis_ok = false;
  bool conflict = false;   // another game frame committed with the same pose serial: the pair is ambiguous
  uint32_t cuts = 0;       // RateTracker cuts after this commit (a residual bracket must not span a cut)
  uint32_t restarts = 0;   // RateTracker restarts after this commit (gaps)
};

// The commit log (title thread writes under the commit lock; the XR thread copies it under the same lock).
constexpr int kRing = 32;
struct CommitLog {
  CommitRec rec[kRing];
  uint32_t count = 0;  // records written
  RateTracker rate;
  int64_t newest_ns = 0;
  uint32_t restarts = 0, conflicts = 0;

  const CommitRec* Newest() const { return count ? &rec[(count - 1) % kRing] : nullptr; }
  // The k-th newest record (k = 0: newest), nullptr past the history.
  const CommitRec* Back(uint32_t k) const { return k < count && k < uint32_t(kRing) ? &rec[(count - 1 - k) % kRing] : nullptr; }

  void Note(int64_t t_ns, uint32_t serial, double psi, const float axis[3], bool axis_ok) {
    const int r = rate.Note(double(t_ns) * 1e-9, psi, serial);
    if (r == RateTracker::kRestart) ++restarts;
    newest_ns = t_ns;
    CommitRec* last = count ? &rec[(count - 1) % kRing] : nullptr;
    if (r == RateTracker::kMerged && last && last->serial == serial) {
      // The same game frame: keep the first record (FrameCamera pairs the oldest matching commit); a different yaw
      // within one frame (shake nudge) leaves which camera rendered open: ambiguous.
      if (std::fabs(WrapPi(psi - last->psi)) > 1e-3 * kDeg) { last->conflict = true; ++conflicts; }
      return;
    }
    CommitRec& c = rec[count++ % kRing];
    c = CommitRec{};
    c.serial = serial;
    c.t_ns = t_ns;
    c.psi = psi;
    if (axis_ok) { c.axis[0] = axis[0]; c.axis[1] = axis[1]; c.axis[2] = axis[2]; }
    c.axis_ok = axis_ok;
    c.cuts = rate.cuts;
    c.restarts = restarts;
    if (last && last->serial == serial && serial != 0) {  // two game frames on one published pose
      last->conflict = true;
      c.conflict = true;
      ++conflicts;
    }
  }
  // The newest record of a pose serial (nullptr: none in the history, or serial 0).
  const CommitRec* Find(uint32_t serial) const {
    if (serial == 0) return nullptr;
    for (uint32_t k = 0; k < count && k < uint32_t(kRing); ++k) {
      const CommitRec* c = Back(k);
      if (c->serial == serial) return c;
    }
    return nullptr;
  }
};

// The basis yaw of the game at steady time t_ns, linearly between two consecutive commits of one turn (no cut, no
// restart between them and since `from`). kResolved, kWait (t beyond the newest commit), kNoBracket (older than the
// history, or a cut / gap in between).
enum InterpResult : int { kResolved = 0, kWait, kNoBracket };
inline int InterpYaw(const CommitLog& log, int64_t t_ns, const CommitRec& from, double* psi) {
  const CommitRec* b = log.Newest();
  if (!b) return kNoBracket;
  if (t_ns > b->t_ns) return (b->cuts == from.cuts && b->restarts == from.restarts) ? kWait : kNoBracket;
  for (uint32_t k = 1; k < log.count && k < uint32_t(kRing); ++k) {
    const CommitRec* a = log.Back(k);
    if (a->t_ns <= t_ns) {
      if (a->cuts != from.cuts || b->cuts != from.cuts || a->restarts != from.restarts ||
          b->restarts != from.restarts || !(b->t_ns > a->t_ns))
        return kNoBracket;
      const double f = double(t_ns - a->t_ns) / double(b->t_ns - a->t_ns);
      *psi = a->psi + WrapPi(b->psi - a->psi) * f;
      return kResolved;
    }
    b = a;
  }
  return kNoBracket;
}

// Running mean of the showing latency e = pdt - t_commit (ns; XrTime minus steady_clock: any constant clock offset
// cancels in e - mean). Stored relative to the first sample. A jump above reset_ms (pause, clock change) restarts it.
struct LatencyMean {
  double alpha = 1.0 / 128.0;  // ~1.8 s at 72 Hz
  uint32_t warm_n = 72;        // showings before the mean is trusted (refused as kWarm until then)
  double reset_ms = 500.0;
  bool have = false;
  int64_t anchor_ns = 0;
  double mean_ms = 0.0;  // relative to anchor_ns
  uint32_t n = 0, resets = 0;

  // The deviation of e from the mean BEFORE this sample (ms); then the sample joins the mean. *warm: enough samples.
  double Note(int64_t e_ns, bool* warm) {
    if (have) {
      const double x = double(e_ns - anchor_ns) * 1e-6, dev = x - mean_ms;
      if (std::isfinite(dev) && std::fabs(dev) <= reset_ms) {
        *warm = n >= warm_n;
        mean_ms += alpha * dev;
        ++n;
        return dev;
      }
      ++resets;
    }
    have = true;
    anchor_ns = e_ns;
    mean_ms = 0.0;
    n = 1;
    *warm = false;
    return 0.0;
  }
  void Reset() { have = false; n = 0; mean_ms = 0.0; }
};

struct Params {
  double min_rate_dps = 3.0;   // below: no correction (still / wobble)
  double max_dev_ms = 45.0;    // |dev| above: refused (kBadAge); a triple showing is 27.8 ms at 72 Hz plus jitter
  double max_angle_deg = 6.0;  // |dpsi| clamp
  double stale_ms = 150.0;     // newest commit older: paused / loading, no correction
  double min_axis_y = 0.7;     // basis up more than ~45 deg off LOCAL +Y: refused (kTilt)
};

enum Refusal : int { kApplied = 0, kOff, kAppsw, kStale, kSlow, kBadAge, kNoCommit, kAmbig, kWarm, kTilt, kRefusals };

// Whether the stored rate describes the moment of the showing (statistics must not use a frozen omega).
inline bool RateValid(int refusal) { return refusal != kOff && refusal != kStale && refusal != kNoCommit; }

struct Correction {
  int refusal = kOff;
  double dpsi = 0.0;   // rad, basis yaw change to undo (submit R_a(-dpsi) * q)
  bool clamped = false;
};

// Inputs of one showing.
struct ShowIn {
  double scale = 0.0;            // EvalScale(mode)
  double omega = 0.0;            // rad/s, newest
  double since_commit_ms = -1;   // now - newest commit
  bool appsw_live = false;
  const CommitRec* rec = nullptr;  // the commit of the shown pair (CommitLog::Find(rendered.serial))
  bool warm = false;             // LatencyMean warm
  double dev_ms = 0.0;           // LatencyMean deviation of this showing
};

inline Correction Compute(const ShowIn& in, const Params& p = Params{}) {
  Correction c;
  if (!(in.scale > 0.0)) return c;
  if (in.appsw_live) { c.refusal = kAppsw; return c; }  // delta pose + MVs already carry the basis motion
  if (!in.rec) { c.refusal = kNoCommit; return c; }
  if (!(in.since_commit_ms >= 0.0 && in.since_commit_ms <= p.stale_ms)) { c.refusal = kStale; return c; }
  if (in.rec->conflict) { c.refusal = kAmbig; return c; }
  if (!in.warm) { c.refusal = kWarm; return c; }
  if (!in.rec->axis_ok || !(in.rec->axis[1] >= p.min_axis_y)) { c.refusal = kTilt; return c; }
  if (!(std::fabs(in.omega) >= p.min_rate_dps * kDeg)) { c.refusal = kSlow; return c; }
  if (!(std::fabs(in.dev_ms) <= p.max_dev_ms)) { c.refusal = kBadAge; return c; }
  double d = in.scale * in.omega * in.dev_ms * 1e-3;
  const double lim = p.max_angle_deg * kDeg;
  if (!std::isfinite(d)) { c.refusal = kBadAge; return c; }
  if (std::fabs(d) > lim) { d = std::copysign(lim, d); c.clamped = true; }
  c.refusal = kApplied;
  c.dpsi = d;
  return c;
}

// The rotation r = R_a(-dpsi) as a quaternion {x, y, z, w} (a unit).
inline void AxisRotation(const float axis[3], double dpsi, float r[4]) {
  const double s = std::sin(-dpsi * 0.5), cw = std::cos(-dpsi * 0.5);
  r[0] = float(axis[0] * s);
  r[1] = float(axis[1] * s);
  r[2] = float(axis[2] * s);
  r[3] = float(cw);
}

// q' = R_a(-dpsi) * q.
inline void RotateOrientationAxis(const float q[4], const float axis[3], double dpsi, float out[4]) {
  float r[4];
  AxisRotation(axis, dpsi, r);
  const double rx = r[0], ry = r[1], rz = r[2], rw = r[3], x = q[0], y = q[1], z = q[2], w = q[3];
  out[0] = float(rw * x + w * rx + (ry * z - rz * y));
  out[1] = float(rw * y + w * ry + (rz * x - rx * z));
  out[2] = float(rw * z + w * rz + (rx * y - ry * x));
  out[3] = float(rw * w - (rx * x + ry * y + rz * z));
}

// An eye position rotated about the head point by R_a(-dpsi).
inline void RotateAboutHeadAxis(const float head[3], const float eye[3], const float axis[3], double dpsi,
                                float out[3]) {
  float r[4];
  AxisRotation(axis, dpsi, r);
  const double d[3] = {double(eye[0]) - head[0], double(eye[1]) - head[1], double(eye[2]) - head[2]};
  double o[3];
  QuatRotate(r, d, o);
  for (int i = 0; i < 3; ++i) out[i] = float(head[i] + o[i]);
}

// Level-basis forms (a = LOCAL +Y), kept as the reference of the axis forms.
inline void RotateOrientation(const float q[4], double dpsi, float out[4]) {
  const float y[3] = {0.0f, 1.0f, 0.0f};
  RotateOrientationAxis(q, y, dpsi, out);
}
inline void RotateAboutHead(const float head[3], const float eye[3], double dpsi, float out[3]) {
  const float y[3] = {0.0f, 1.0f, 0.0f};
  RotateAboutHeadAxis(head, eye, y, dpsi, out);
}

// Model step of one repeated showing (same pair as the previous showing): the world moved by omega * dt while the
// image stayed (the uncorrected double image). A model only: the measured residual is Residual below.
inline double RepeatStepDeg(double omega, double dt_s) { return std::fabs(omega * dt_s) / kDeg; }

// Pixels per degree at the centre of the shared eye frame: width px over [-tan_w, +tan_w].
inline double PxPerDeg(double width_px, double tan_w) { return tan_w > 0.0 ? width_px / (2.0 * tan_w) * kDeg : 0.0; }

// Measured residual: a showing of the pair committed at t_c with yaw psi_c is meant to show the game's yaw at t* = t_c
// + dev (the constant mean latency removed). Once a later commit brackets t*, the true yaw psi(t*) is interpolated
// from the commits; before = |psi(t*) - psi_c| (uncorrected), after = |psi(t*) - (psi_c + dpsi)|.
// It sees the rate-estimate error and the keying; it does not see an error of the commit time itself.
struct Pending {
  int64_t target_ns = 0;
  CommitRec from;
  double dpsi = 0.0;  // the correction evaluated for this showing (mode 3: the would-be one)
};
constexpr int kPending = 16;
struct Residual {
  Pending p[kPending];
  int n = 0;
  uint32_t unresolved = 0;
  uint32_t resolved = 0;
  double before_sum = 0.0, before_max = 0.0, after_sum = 0.0, after_max = 0.0;  // deg

  void Add(const Pending& x) {
    if (n == kPending) {  // drop the oldest
      for (int i = 1; i < n; ++i) p[i - 1] = p[i];
      --n;
      ++unresolved;
    }
    p[n++] = x;
  }
  // Resolve what the log can bracket; drop what it never will (no bracket, or older than max_wait_ns at now_ns).
  void Resolve(const CommitLog& log, int64_t now_ns, int64_t max_wait_ns = 500000000) {
    int k = 0;
    for (int i = 0; i < n; ++i) {
      double psi = 0.0;
      const int r = InterpYaw(log, p[i].target_ns, p[i].from, &psi);
      if (r == kResolved) {
        const double before = std::fabs(WrapPi(psi - p[i].from.psi)) / kDeg;
        const double after = std::fabs(WrapPi(psi - (p[i].from.psi + p[i].dpsi))) / kDeg;
        ++resolved;
        before_sum += before;
        before_max = std::max(before_max, before);
        after_sum += after;
        after_max = std::max(after_max, after);
      } else if (r == kWait && now_ns - p[i].target_ns < max_wait_ns) {
        p[k++] = p[i];
      } else {
        ++unresolved;
      }
    }
    n = k;
  }
  void ResetStats() {
    unresolved = resolved = 0;
    before_sum = before_max = after_sum = after_max = 0.0;
  }
};

// 5 s window of the "XR yawfix" line.
struct Stats {
  uint32_t showings = 0, applied = 0, repeats = 0, clamped = 0, tilted = 0;
  uint32_t refused[kRefusals] = {};
  double omega_sum = 0.0, omega_max = 0.0;  // deg/s, |.| over showings with a valid rate (RateValid)
  double corr_sum = 0.0, corr_max = 0.0;    // deg, |dpsi| over applied
  double step_sum = 0.0, step_max = 0.0;    // deg, model step over repeats with a valid rate
  double dev_sum = 0.0, dev_max = 0.0;      // ms, |dev| over showings with a warm mean
  uint32_t rate_n = 0, step_n = 0, dev_n = 0;

  void Note(const Correction& c, double omega, bool repeat, double dt_s, bool tilt, bool dev_valid, double dev_ms) {
    ++showings;
    if (c.refusal >= 0 && c.refusal < kRefusals) ++refused[c.refusal];
    if (c.refusal == kApplied) {
      ++applied;
      corr_sum += std::fabs(c.dpsi) / kDeg;
      corr_max = std::max(corr_max, std::fabs(c.dpsi) / kDeg);
    }
    if (c.clamped) ++clamped;
    if (tilt) ++tilted;
    if (dev_valid && std::isfinite(dev_ms)) {
      ++dev_n;
      dev_sum += std::fabs(dev_ms);
      dev_max = std::max(dev_max, std::fabs(dev_ms));
    }
    if (repeat) ++repeats;
    if (!RateValid(c.refusal) || !std::isfinite(omega)) return;  // a frozen / unknown omega: no rate statistics
    if (omega != 0.0) {
      ++rate_n;
      omega_sum += std::fabs(omega) / kDeg;
      omega_max = std::max(omega_max, std::fabs(omega) / kDeg);
    }
    if (repeat) {
      const double s = RepeatStepDeg(omega, dt_s);
      ++step_n;
      step_sum += s;
      step_max = std::max(step_max, s);
    }
  }
  void Reset() { *this = Stats{}; }
};

// (vr-render2, STICK finding): the judder of a smooth stick / car turn as SHOWN. Per 72 Hz showing the world yaw the
// eye sees = the shown pair's basis yaw psi (its commit) + the yaw the layer was rotated by (dpsi
// applied: WORLD STABLE 1, HALF 0.5, OFF / measure 0). The head is not in it (the compositor's timewarp corrects it).
// Its step between consecutive showings against omega x dt: a smooth turn steps omega x dt every showing; a 36 fps pair
// shown twice without correction steps 0 then 2 omega dt. judder = sum |step - expect| / sum expect (0 smooth, ~1 for
// 0 / 2x alternation). Only while turning (|omega| >= min_dps) and showings < 100 ms apart; a cut / stall restarts.
struct ShownSteps {
  double min_dps = 20.0;
  bool have = false;
  double prev_yaw = 0.0;  // rad
  int64_t prev_ns = 0;
  uint32_t n = 0, zero = 0, dbl = 0, back = 0;
  double step_sum = 0.0, step_max = 0.0, expect_sum = 0.0, err_sum = 0.0;  // deg

  // shown_yaw = psi + applied dpsi (rad); t_ns = the showing's display time; omega rad/s (the commits' rate).
  void Note(bool valid, double shown_yaw, int64_t t_ns, double omega) {
    const bool turning = valid && std::isfinite(shown_yaw) && std::isfinite(omega) && std::fabs(omega) / kDeg >= min_dps;
    if (!turning) {
      have = false;
      return;
    }
    if (have && t_ns > prev_ns && t_ns - prev_ns < 100000000) {
      const double dt = double(t_ns - prev_ns) * 1e-9;
      const double expect = std::fabs(omega) * dt / kDeg;
      const double step = WrapPi(shown_yaw - prev_yaw) / kDeg * (omega > 0 ? 1.0 : -1.0);  // along the turn
      ++n;
      step_sum += step;
      step_max = std::max(step_max, step);
      expect_sum += expect;
      err_sum += std::fabs(step - expect);
      if (step < 0.25 * expect) ++zero;
      if (step > 1.5 * expect) ++dbl;
      if (step < -0.25 * expect) ++back;
    }
    have = true;
    prev_yaw = shown_yaw;
    prev_ns = t_ns;
  }
  double Judder() const { return expect_sum > 0.0 ? err_sum / expect_sum : 0.0; }
  void Reset() {
    const double m = min_dps;
    *this = ShownSteps{};
    min_dps = m;
  }
};

}  // namespace quest_yawfix
