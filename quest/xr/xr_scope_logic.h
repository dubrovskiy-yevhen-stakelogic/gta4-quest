// Vr-scope: the RDR1 VR sniper scope lens, the pure part (std only; host test quest/xr/tests/xr_scope_tests.cpp, bash
// quest/xr/tests/run_xr_scope_tests.sh).
//
// RDR1 (native\src\vr\ScopePass.h / ScopePass.cpp = P), ported:
//  * no second scene render (P.h:7: a third replay would cost ~11 ms CPU): the aiming eye's own image along the barrel is
//    covered by the rifle's scope tube, the OTHER eye sees that direction past the tube; a small square of that eye's
//    colour around the barrel's vanishing point is copied (<= 512 x 512, P.cpp:61-64, 692-716) into a private image and
//    every eye draws the lens (a disc at the eyepiece, perpendicular to the barrel) from that copy, mapped by world
//    direction (P.cpp:756-763, scope.frag). Source eye = the one FARTHER from the scope axis whose image holds the
//    vanishing point (P.cpp:481-493).
//  * magnification: content half-angle = atan(radius / relief) / zoom (P.cpp:479), zoom 4x default (P.cpp:97, 107),
//    relief 8 cm (P.cpp:97).
//  * FULL ZOOM (P.h:30-38, P.cpp:495-531, 649-675; VrSettings.h:204 default ON, :211 FULL ZOOM DIST default 12 cm): the
//    eye NEARER to the axis, at most `back` behind the eyepiece (or 4 cm in front) and 3 cm off the axis (fade 2.5 cm),
//    sees the zoomed picture over a disc of 50 deg half-angle centred on the barrel direction, black around it; the other
//    eye keeps its normal view (+ its own small lens). Blended in angles from the eyepiece disc (s = 0) to the full disc
//    (s = 1). The content is capped so it fits the copied square of the source eye.
//  * reticle duplex (P.cpp:109, scope.frag:76-82), dark rim from 0.86 of the radius (P.cpp:781), dark glass without a
//    picture (P.cpp:764), EYE BOX (P.cpp:765-775, prop default 0 = off: P.cpp:112).
// OURS (deviations, see the doc):
//  * GTA IV draws its eyes in the renderer and the XR thread copies them into the swapchain; the lens is drawn there
//    (xr_scope_presenter.inc, after the eye copy and the HUD cover) into the swapchain eye layers, both eye images of
//    the SAME pair already complete (RDR1's right-eye source had to give the left eye the previous frame's copy).
//  * Geometry in the HEAD (VIEW) space of the pair's own head sample (HeadPose: the grip poses in VIEW space at the same
//    display time; the eyes at x = the layer eye offsets, parallel, symmetric tan_w / tan_h). The lens is anchored on
//    the rifle as drawn (In::gun, gta4_vr_scope_gun.h). Without it (nothing published): on the controller grip, the
//    barrel = the Touch aim (gta4_vr_arm_ik.h DefaultAimInGrip (0, -.7071, -.7071) in the grip frame: the weapon
//    placement of WEAPON AIM RDR1), turned toward the support hand like the two-hand bend (gta4_vr_weapon_aim.h BendRay,
//    90 deg) while the left hand holds the fore-end. One lens offset for both GTA IV snipers (menu rows), not per model.
//  * NEAR MASK (P.h:26-31) not ported: the XR copy has no eye depth with SPACEWARP off.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace quest_scope {

constexpr uint32_t kLensSize = 512;  // P.cpp:64 lensSize
constexpr double kPi = 3.14159265358979323846;
// Push constant flags (xr_scope.frag; P.cpp:137-143 + ours): 1 reticle, 2 picture, 8 full, bits 4..11 surround alpha x 255,
// bits 12..19 reticle line width x 255, bit 20 RAW output (the UNORM dump pipeline: the bytes as they are; else the SRGB
// swapchain view: the stored bytes decoded so the attachment's encode writes them back unchanged).
constexpr unsigned kPushReticle = 1u, kPushPicture = 2u, kPushFull = 8u, kPushRaw = 1u << 20;

struct V3 {
  double x = 0, y = 0, z = 0;
};
inline V3 Add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 Sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 Mul(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline double Len(V3 a) { return std::sqrt(Dot(a, a)); }
inline bool Finite(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
inline bool Normalize(V3& a) {
  const double l = Len(a);
  if (!(l > 1e-9) || !std::isfinite(l)) return false;
  a = Mul(a, 1.0 / l);
  return true;
}
struct Quat {
  double x = 0, y = 0, z = 0, w = 1;
};
inline V3 Rotate(Quat q, V3 v) {  // q v q*
  const V3 u{q.x, q.y, q.z};
  const V3 t = Mul(Cross(u, v), 2.0);
  return Add(Add(v, Mul(t, q.w)), Cross(u, t));
}

// Tuning: RDR1 defaults (P.cpp:96-105, readTuning; VrSettings.h:204 / :211) + the GTA IV lens offset (menu rows).
struct Tuning {
  double zoom = 4.0;                                    // SCOPE ZOOM (P.cpp:107 default 40 = 4x)
  // eyepiece centre from the grip: along / above / right of the barrel. SCOPE2 (the sniper type 16 on the Derived wrist
  // = barrel along the aim): the model's eyepiece triangulated from both eyes of the `lens` dump (disparity 135 px vs
  // the lens disc's 118 px at 28.5 cm) = 5.5 cm behind, 16 cm above, 2 cm left of the grip (RDR1 SCOPE LENS calibration
  // per rifle model, VrWeaponCalib.h; menu rows fine-tune).
  double fwd_m = -0.055, up_m = 0.16, right_m = -0.02;
  double radius_m = 0.018;                              // SCOPE SIZE: the eyepiece disc radius
  double relief_m = 0.08;                               // P.cpp:97 / 108 eye relief the magnification is computed for
  double bright = 1.0;                                  // P.cpp:110
  bool reticle = true, show = true;                     // P.cpp:109 duplex, P.cpp:113
  double box_in_m = 0.0, box_out_m = 0.02, box_back_m = 0.35;  // EYE BOX, P.cpp:98 / 111-112 (prop default 0 = off)
  bool full_on = true;                                  // FULL ZOOM (VrSettings.h:204 default ON)
  double full_back_m = 0.12;                            // FULL ZOOM DIST (VrSettings.h:211-212 default 3 = 12 cm)
  double full_front_m = 0.04, full_lat_m = 0.03, full_fade_m = 0.025, full_fov_deg = 50.0;  // P.cpp:103, 127 (lat 3 cm)
  double rim = 0.86;                                    // P.cpp:781 rim start
};

// The pair's view: symmetric eye frustum (render_tan_w / _h) over the whole W x H eye image, eye e at (off[e], 0, 0)
// of the head space, looking along -z (the layer views: head orientation, position + off along the head's x axis).
// win = the eye's shown window in pixels (eye window; the whole image when none).
struct PxRect {
  int32_t x = 0, y = 0, w = 0, h = 0;
};
struct View {
  double tan_w = 1.0, tan_h = 1.0;
  uint32_t width = 0, height = 0;
  double off[2] = {-0.032, 0.032};
  PxRect win[2];
};
// Clip of a head-space point / direction in eye e (Vulkan: y down, w = -z, z = 0: no depth test, inside 0 <= z <= w).
struct Clip {
  double x = 0, y = 0, z = 0, w = 0;
};
inline Clip ClipPoint(const View& v, int eye, V3 p) {
  return {(p.x - v.off[eye]) / v.tan_w, -p.y / v.tan_h, 0.0, -p.z};
}
inline Clip ClipDir(const View& v, V3 d) { return {d.x / v.tan_w, -d.y / v.tan_h, 0.0, -d.z}; }
// Pixel of a clip point (positive viewport, y down). False behind the eye.
inline bool PixelOf(const View& v, Clip c, double& x, double& y) {
  if (!(c.w > 1e-6)) return false;
  x = (c.x / c.w * 0.5 + 0.5) * double(v.width);
  y = (c.y / c.w * 0.5 + 0.5) * double(v.height);
  return std::isfinite(x) && std::isfinite(y);
}

// The inputs of one pair: the grips in the head space, which hand holds the sniper, the support hand on the fore-end.
struct In {
  bool hand_valid[2] = {false, false};
  V3 hand_pos[2];
  Quat hand_rot[2];
  int hold = 1;          // 0 left, 1 right
  bool support = false;  // the other hand holds the fore-end (quest_xr SupportGripFlags kDriveGrabL; right-held only)
  // the rifle as drawn (quest_head.h ScopeGun): the move from its steady place, in the holding grip's frame
  bool gun = false;
  V3 gun_x{1, 0, 0}, gun_y{0, 1, 0}, gun_z{0, 0, 1}, gun_d;
};
inline V3 GunDir(const In& in, V3 v) {
  return Add(Mul(in.gun_x, v.x), Add(Mul(in.gun_y, v.y), Mul(in.gun_z, v.z)));
}
// The Touch aim and the gun's up in the grip frame (gta4_vr_arm_ik.h DefaultAimInGrip; up = the thumb side, -z of the
// grip, made perpendicular to the aim).
constexpr V3 kAimInGrip{0.0, -0.70710678118654752, -0.70710678118654752};
constexpr V3 kUpInGrip{0.0, 0.70710678118654752, -0.70710678118654752};
constexpr double kTwoHandMaxRad = 90.0 * kPi / 180.0;  // gta4_vr_weapon_aim.h kTwoHandMaxRad (RDR1 H:161)
constexpr double kBendMinM = 0.05;                      // gta4_vr_arm_support.h kBendMinM (RDR1 H:1970-1972)

// Rotate `v` by the rotation that turns unit `from` toward unit `to` by at most max_rad (Rodrigues about from x to).
inline V3 TurnToward(V3 from, V3 to, double max_rad, V3 v, bool* turned) {
  if (turned) *turned = false;
  V3 axis = Cross(from, to);
  const double s = Len(axis), c = std::clamp(Dot(from, to), -1.0, 1.0);
  if (s < 1e-9) return v;
  axis = Mul(axis, 1.0 / s);
  const double a = std::min(std::atan2(s, c), max_rad);
  if (turned) *turned = a > 1e-3;  // (a support hand on the barrel line: float noise, not a bend)
  return Add(Add(Mul(v, std::cos(a)), Mul(Cross(axis, v), std::sin(a))), Mul(axis, Dot(axis, v) * (1.0 - std::cos(a))));
}

enum Why : int {
  kOk = 0,
  kNoHand,    // the holding grip is not tracked / not finite
  kNoAxis,    // degenerate barrel / up
  kBadLens,   // tuning gives no disc
  kNotInHand,  // the drawn rifle is not in the hand (yet)
  kWhyCount
};
inline const char* WhyName(int w) {
  static const char* n[kWhyCount] = {"ok", "nohand", "noaxis", "badlens", "notinhand"};
  return w >= 0 && w < kWhyCount ? n[w] : "?";
}

// The scope of one pair (head space, metres). P.cpp:159-168 FrameScope.
struct Frame {
  bool valid = false;
  int why = kNoHand;
  bool bent = false;      // the support hand turned the barrel
  int source = -1;        // the eye the copy comes from (-1: the vanishing point in neither eye)
  V3 centre, axis, right, up;
  double radius = 0, tan_half = 0;
  double eye_axis_m[2] = {0, 0};  // each eye's distance from the scope axis
  double eye_back_m[2] = {0, 0};  // how far each eye is behind the lens along the axis (< 0 = in front)
  int near_eye = -1;              // the eye nearer to the axis
  // FULL ZOOM: full_eye (-1 none) gets the picture blended by full_s toward full_tan_app (tan of its half-angle)
  // showing full_tan_content; copy_tan = the content half-angle the source eye's copy must hold.
  int full_eye = -1;
  double full_s = 0, full_tan_app = 0, full_tan_content = 0, copy_tan = 0;
  bool full_capped = false;
  int full_reason = 0;  // 0 none / off, 1 in zone, 2 wrong source, 3 outside, 4 no fit
  bool aim = false;     // the near eye looks through the scope (Latch; false without one)
};
// The scope's state across pairs: which eye looks through it, whether it is being aimed through, the FULL ZOOM blend. A zone
// is left at a wider limit than it is entered at and only after a hold time, so a trembling hand does not drop the picture.
struct Latch {
  bool aim = false, full = false;
  int near_eye = -1;
  double aim_out_s = 0, full_out_s = 0;  // how long the eye has been outside the leave limits
  double s = 0;                          // the shown FULL ZOOM blend
};
constexpr double kAimBackM = 0.22, kAimFrontM = 0.06, kAimLatM = 0.06;               // aim: enter
constexpr double kAimLeaveBackM = 0.32, kAimLeaveFrontM = 0.10, kAimLeaveLatM = 0.11;  // aim: leave
constexpr double kAimHoldS = 0.25;
constexpr double kEyeSwitchM = 0.03;  // while aiming the other eye takes over only when nearer by this much
constexpr double kFullKeepBackM = 0.05, kFullKeepFrontM = 0.03, kFullKeepLatM = 0.025;  // FULL ZOOM: leave - enter
constexpr double kFullHoldS = 0.15, kFullInS = 0.12, kFullOutS = 0.18;
enum FullReason : int { kFullOff = 0, kFullIn, kFullWrongSource, kFullOutside, kFullNoFit };

// The four content directions at the disc's diagonal corners (P.cpp:440-444).
inline std::array<V3, 4> ContentCorners(const Frame& f, double t) {
  std::array<V3, 4> r{};
  unsigned i = 0;
  for (double sy : {-1.0, 1.0})
    for (double sx : {-1.0, 1.0}) r[i++] = Add(f.axis, Add(Mul(f.right, sx * t), Mul(f.up, sy * t)));
  return r;
}
inline bool InWindow(const PxRect& w, double x, double y) {
  return x >= double(w.x) && y >= double(w.y) && x < double(w.x + w.w) && y < double(w.y + w.h);
}

// Where the lens goes for a pair: with the drawn rifle, nowhere for up to kGunWaitMs after the rifle is taken (it is not
// placed in the hand yet), else on the grip.
constexpr int64_t kGunWaitMs = 1000;
enum GunSource : int { kGunDrawn = 0, kGunHide, kGunGrip };
struct GunWait {
  int type = -1, hand = -1;
  int64_t since_ms = 0, last_ms = 0;
};
inline int StepGun(GunWait& w, bool have, int type, int hand, int64_t now_ms) {
  if (type != w.type || hand != w.hand || now_ms - w.last_ms > 300 || now_ms < w.last_ms)
    w = {type, hand, now_ms, now_ms};
  w.last_ms = now_ms;
  if (have) return kGunDrawn;
  return now_ms - w.since_ms < kGunWaitMs ? kGunHide : kGunGrip;
}
// The drawn rifle is in the hand: near the grip and, held in one hand, roughly along the controller's aim.
constexpr double kGunNearM = 0.30, kGunAlongDeg = 75.0;
inline double GunTurnDeg(const In& in) {
  return std::acos(std::clamp(Dot(GunDir(in, kAimInGrip), kAimInGrip), -1.0, 1.0)) * 180.0 / kPi;
}
inline bool GunInHand(const In& in) {
  return Finite(in.gun_d) && Len(in.gun_d) < kGunNearM && (in.support || GunTurnDeg(in) < kGunAlongDeg);
}

// P.cpp:446-533 computeFrame.
// latch + dt (s since the previous pair): the hysteresis above; without one every pair is judged on its own.
inline Frame ComputeFrame(const In& in, const Tuning& t, const View& v, Latch* latch = nullptr, double dt = 0.0) {
  Frame f;
  const int h = in.hold == 0 ? 0 : 1;
  if (!in.hand_valid[h] || !Finite(in.hand_pos[h])) return f;
  const Quat q = in.hand_rot[h];
  if (in.gun && !GunInHand(in)) {
    f.why = kNotInHand;
    return f;
  }
  V3 d = Rotate(q, in.gun ? GunDir(in, kAimInGrip) : kAimInGrip), u = Rotate(q, in.gun ? GunDir(in, kUpInGrip) : kUpInGrip);
  if (!Normalize(d) || !Normalize(u)) {
    f.why = kNoAxis;
    return f;
  }
  // two-hand bend (BendRay: the support grip - the holding grip, > 5 cm, the arc at most 90 deg); the up turns with it
  if (in.gun) {
    f.bent = in.support;  // (the drawn rifle is bent already)
  } else if (in.support && h == 1 && in.hand_valid[0] && Finite(in.hand_pos[0])) {
    V3 to = Sub(in.hand_pos[0], in.hand_pos[h]);
    if (Len(to) > kBendMinM && Normalize(to)) {
      bool turned = false;
      const V3 d2 = TurnToward(d, to, kTwoHandMaxRad, d, &turned);
      if (turned) {
        u = TurnToward(d, to, kTwoHandMaxRad, u, nullptr);
        d = d2;
        f.bent = true;
      }
    }
  }
  u = Sub(u, Mul(d, Dot(u, d)));
  if (!Normalize(d) || !Normalize(u)) {
    f.why = kNoAxis;
    return f;
  }
  V3 r = Cross(d, u);
  if (!Normalize(r)) {
    f.why = kNoAxis;
    return f;
  }
  u = Cross(r, d);
  f.axis = d;
  f.right = r;
  f.up = u;
  const V3 g = in.gun ? Add(in.hand_pos[h], Rotate(q, in.gun_d)) : in.hand_pos[h];
  f.centre = Add(g, Add(Mul(d, t.fwd_m), Add(Mul(u, t.up_m), Mul(r, t.right_m))));
  f.radius = t.radius_m;
  const double zoom = std::max(t.zoom, 1.0);
  f.tan_half = std::tan(std::atan(t.radius_m / std::max(t.relief_m, 1e-3)) / zoom);
  if (!Finite(f.centre) || !(f.radius > 0.0) || !std::isfinite(f.tan_half) || !(f.tan_half > 0.0)) {
    f.why = kBadLens;
    return f;
  }
  // source eye: the barrel's vanishing point in its (shown) image; of two candidates the one farther from the axis
  bool sees[2] = {false, false};
  for (int e = 0; e < 2; ++e) {
    const V3 eye{v.off[e], 0.0, 0.0};
    const V3 w = Sub(eye, f.centre);
    const V3 perp = Sub(w, Mul(d, Dot(w, d)));
    f.eye_back_m[e] = -Dot(w, d);
    f.eye_axis_m[e] = Len(perp);
    double x = 0, y = 0;
    sees[e] = PixelOf(v, ClipDir(v, d), x, y) && InWindow(v.win[e], x, y);
  }
  int farther = f.eye_axis_m[1] > f.eye_axis_m[0] ? 1 : 0;
  if (latch) {
    const int natural = 1 - farther;
    if (latch->aim && latch->near_eye == farther && f.eye_axis_m[farther] - f.eye_axis_m[natural] < kEyeSwitchM)
      farther = natural;  // the eye that looks through the scope keeps it
    const int near = 1 - farther;
    const double back = f.eye_back_m[near], lat = f.eye_axis_m[near];
    const bool in_zone = latch->aim ? back < kAimLeaveBackM && back > -kAimLeaveFrontM && lat < kAimLeaveLatM
                                    : back < kAimBackM && back > -kAimFrontM && lat < kAimLatM;
    latch->aim_out_s = in_zone ? 0.0 : latch->aim_out_s + dt;
    latch->aim = in_zone || (latch->aim && latch->aim_out_s < kAimHoldS);
    latch->near_eye = near;
    f.aim = latch->aim;
  }
  f.near_eye = 1 - farther;
  f.source = sees[farther] ? farther : sees[1 - farther] ? 1 - farther : -1;
  f.copy_tan = f.tan_half;
  // FULL ZOOM: the eye nearer to the axis (never the source)
  if (t.full_on) {
    const int near = 1 - farther;
    if (f.source < 0 || f.source == near) {
      f.full_reason = kFullWrongSource;
      if (latch) latch->full = false, latch->s = 0.0;
    } else {
      const double back = f.eye_back_m[near], lat = f.eye_axis_m[near], fade = std::max(t.full_fade_m, 1e-3);
      const auto ramp = [](double x) {
        x = std::clamp(x, 0.0, 1.0);
        return x * x * (3.0 - 2.0 * x);
      };
      const bool keep = latch && latch->full;
      const double lim_back = t.full_back_m + (keep ? kFullKeepBackM : 0.0);
      const double lim_front = t.full_front_m + (keep ? kFullKeepFrontM : 0.0);
      const double lim_lat = t.full_lat_m + (keep ? kFullKeepLatM : 0.0);
      const double s_back = back >= 0.0 ? 1.0 - ramp((back - lim_back) / fade) : 1.0 - ramp((-back - lim_front) / fade);
      double s = s_back * (1.0 - ramp((lat - lim_lat) / fade));
      if (latch) {
        latch->full_out_s = s >= latch->s ? 0.0 : latch->full_out_s + dt;
        if (s >= latch->s) latch->s = std::min(s, latch->s + dt / kFullInS);
        else if (latch->full_out_s > kFullHoldS) latch->s = std::max(s, latch->s - dt / kFullOutS);
        s = latch->s;
        latch->full = s > 0.5 || (latch->full && s > 1e-3);
      }
      if (!(s > 1e-3)) {
        f.full_reason = kFullOutside;
      } else {
        double tan_app = std::tan(t.full_fov_deg * kPi / 180.0), tan_content = std::tan(std::atan(tan_app) / zoom);
        // (the pixel of a direction is the same in both parallel eyes: the source eye's square)
        double px = 0, py = 0;
        const auto pix = [&](V3 dir, double& x, double& y) { return PixelOf(v, ClipDir(v, dir), x, y); };
        bool ok = pix(d, px, py);
        const double room = double(kLensSize) / 2.0 - 4.0;  // the copy adds 3 px around the content
        for (int pass = 0; pass < 3 && ok; ++pass) {  // projective in tan: re-measure after a cap
          double half = 0.0;
          for (const V3& c : ContentCorners(f, tan_content)) {
            double x = 0, y = 0;
            if (!pix(c, x, y)) {
              ok = false;
              break;
            }
            half = std::max(half, std::max(std::abs(x - px), std::abs(y - py)));
          }
          if (!ok || half <= room) break;
          tan_content *= room / half * 0.98;
          f.full_capped = true;
        }
        if (ok && f.full_capped) tan_app = std::tan(std::atan(tan_content) * zoom);
        if (ok && tan_content > f.tan_half && std::isfinite(tan_app) && tan_app > 0.0) {
          f.full_eye = near;
          f.full_s = s;
          f.full_tan_app = tan_app;
          f.full_tan_content = tan_content;
          f.copy_tan = tan_content;
          f.full_reason = kFullIn;
        } else {
          f.full_reason = kFullNoFit;
        }
      }
    }
  }
  f.valid = true;
  f.why = kOk;
  return f;
}

// The line the reticle's centre lies on: from the source eye along the scope axis (the lens centre shows that eye's
// vanishing point of the axis). A shot along it passes through the reticle's centre at every range; one from the muzzle
// parallel to it misses by the eye's distance from the barrel line. Head space; eye = relative to the holding grip.
struct Sight {
  bool ok = false;
  V3 dir, eye_from_grip;
};
inline Sight SightOf(const Frame& f, const In& in, const View& v) {
  Sight s;
  if (!f.valid || !f.aim || f.source < 0) return s;
  s.dir = f.axis;
  s.eye_from_grip = Sub(V3{v.off[f.source], 0.0, 0.0}, in.hand_pos[in.hold == 0 ? 0 : 1]);
  s.ok = Finite(s.dir) && Finite(s.eye_from_grip);
  return s;
}

// The copied square of the source eye (P.cpp:692-716): centred on the vanishing point, at most kLensSize, inside the
// source eye's window.
struct Copy {
  bool valid = false;
  int eye = -1;
  int32_t x = 0, y = 0;
  uint32_t w = 0, h = 0;
  bool clamped = false;
};
inline Copy PlanCopy(const Frame& f, const View& v) {
  Copy c;
  if (!f.valid || f.source < 0) return c;
  double px = 0, py = 0;
  bool ok = PixelOf(v, ClipDir(v, f.axis), px, py);
  double bx0 = px, bx1 = px, by0 = py, by1 = py;
  for (const V3& dir : ContentCorners(f, f.copy_tan)) {
    double x = 0, y = 0;
    if (!ok || !PixelOf(v, ClipDir(v, dir), x, y)) {
      ok = false;
      break;
    }
    bx0 = std::min(bx0, x), bx1 = std::max(bx1, x), by0 = std::min(by0, y), by1 = std::max(by1, y);
  }
  if (!ok) return c;
  const PxRect& win = v.win[f.source];
  const double S = double(kLensSize);
  const double X0 = win.x, Y0 = win.y, X1 = double(win.x + win.w), Y1 = double(win.y + win.h);
  double hx = std::max(px - bx0, bx1 - px) + 3.0, hy = std::max(py - by0, by1 - py) + 3.0;
  if (hx > S / 2 || hy > S / 2) c.clamped = true;
  hx = std::min(hx, S / 2), hy = std::min(hy, S / 2);
  const auto x0 = int32_t(std::clamp(std::floor(px - hx), X0, X1));
  const auto x1 = int32_t(std::min(std::clamp(std::ceil(px + hx), X0, X1), double(x0) + S));
  const auto y0 = int32_t(std::clamp(std::floor(py - hy), Y0, Y1));
  const auto y1 = int32_t(std::min(std::clamp(std::ceil(py + hy), Y0, Y1), double(y0) + S));
  if (!(x1 > x0 && y1 > y0) || uint32_t(x1 - x0) > kLensSize || uint32_t(y1 - y0) > kLensSize) return c;
  c.valid = true;
  c.eye = f.source;
  c.x = x0, c.y = y0;
  c.w = uint32_t(x1 - x0), c.h = uint32_t(y1 - y0);
  return c;
}

// xr_scope.vert / .frag push constants (P.cpp:137-142): 128 bytes.
struct Push {
  float corner[16];  // the quad's 4 corners in this eye's clip space
  float axis[4];     // uvw of the scope direction in the copy, w = the copied width / S
  float right[4];    // uvw of the right offset (tan of the content half-angle), w = the copied height / S
  float up[4];       // uvw of the up offset
  float params[4];   // x flags, y brightness, z unused, w rim start (or the FULL quad scale)
};
static_assert(sizeof(Push) == 128, "push constants: 128 bytes");

// One eye's draw (P.cpp:647-791): the quad, its render area, the push constants.
struct EyeDraw {
  bool draw = false;
  bool full = false;
  bool picture = false;
  float box = 1.0f;  // EYE BOX brightness (1 = no box)
  PxRect area;
  Push push{};
  double full_fov_deg = 0;  // the full picture's half-angle (log)
};
inline EyeDraw PlanEye(const Frame& f, const Tuning& t, const View& v, int eye, const Copy& copy, bool raw) {
  EyeDraw o;
  if (!f.valid || !t.show || eye < 0 || eye > 1) return o;
  V3 centre = f.centre;
  double radius = f.radius, tan_e = f.tan_half, quad = 1.0, line_scale = 1.0, surround = 0.0;
  const bool full = eye == f.full_eye && f.full_s > 0.0 && eye != f.source && copy.valid;
  if (full) {  // P.cpp:660-675: the full eye's disc 0.5 m out, blended in angles from the eyepiece disc
    const double s = f.full_s;
    const V3 eye_pos{v.off[eye], 0.0, 0.0};
    const V3 rel = Sub(f.centre, eye_pos);
    const double ahead = Dot(rel, f.axis), along = std::max(ahead, 0.01);
    const double g = std::clamp(ahead / 0.02, 0.0, 1.0);
    const V3 lateral = Mul(Sub(rel, Mul(f.axis, ahead)), g / along);
    const double app_eye = std::atan(f.radius / along), app0 = app_eye * g;
    const double app = app0 * (1.0 - s) + std::atan(f.full_tan_app) * s, dist = 0.5;
    centre = Add(eye_pos, Mul(Add(f.axis, Mul(lateral, 1.0 - s)), dist));
    radius = dist * std::tan(app);
    tan_e = std::tan(std::atan(f.tan_half) * (1.0 - s) + std::atan(f.full_tan_content) * s);
    quad = std::max(1.0, 5.7 / std::tan(app));
    line_scale = std::clamp(app_eye / app, 1.0 / 255.0, 1.0);
    surround = s;
    o.full_fov_deg = std::atan(radius / dist) * 180.0 / kPi;
  }
  // the quad's corners in this eye's clip space and their pixel bounds (render area)
  Clip corner[4];
  bool behind = false;
  double min_x = 1e30, min_y = 1e30, max_x = -1e30, max_y = -1e30;
  {
    const double sx[4] = {-1, 1, 1, -1}, sy[4] = {-1, -1, 1, 1};
    for (int i = 0; i < 4; ++i) {
      const V3 p = Add(centre, Add(Mul(f.right, sx[i] * radius * quad), Mul(f.up, sy[i] * radius * quad)));
      corner[i] = ClipPoint(v, eye, p);
      double x = 0, y = 0;
      if (!PixelOf(v, corner[i], x, y)) {
        behind = true;
        continue;
      }
      min_x = std::min(min_x, x), max_x = std::max(max_x, x), min_y = std::min(min_y, y), max_y = std::max(max_y, y);
    }
  }
  const PxRect& win = v.win[eye];
  PxRect area = win;
  if (!behind) {
    const double X0 = win.x, Y0 = win.y, X1 = double(win.x + win.w), Y1 = double(win.y + win.h);
    const auto x0 = int32_t(std::clamp(std::floor(min_x) - 2, X0, X1)), x1 = int32_t(std::clamp(std::ceil(max_x) + 2, X0, X1));
    const auto y0 = int32_t(std::clamp(std::floor(min_y) - 2, Y0, Y1)), y1 = int32_t(std::clamp(std::ceil(max_y) + 2, Y0, Y1));
    if (x1 <= x0 || y1 <= y0) return o;  // off screen
    area = {x0, y0, x1 - x0, y1 - y0};
  } else {
    bool all = true;
    for (const Clip& c : corner) all = all && !(c.w > 1e-6);
    if (all) return o;
  }
  o.area = area;
  for (int i = 0; i < 4; ++i) {
    o.push.corner[i * 4 + 0] = float(corner[i].x);
    o.push.corner[i * 4 + 1] = float(corner[i].y);
    o.push.corner[i * 4 + 2] = float(corner[i].z);
    o.push.corner[i * 4 + 3] = float(corner[i].w);
  }
  o.picture = copy.valid;
  if (o.picture) {  // P.cpp:756-763: uv(disc) = (axis.xy + x right.xy + y up.xy) / (axis.z + ...)
    const double W = v.width, H = v.height, S = kLensSize;
    const double ax = W / (2 * S), bx = (W / 2 - double(copy.x)) / S, ay = H / (2 * S), by = (H / 2 - double(copy.y)) / S;
    const auto uvw = [&](V3 dir, float* out) {
      const Clip c = ClipDir(v, dir);
      out[0] = float(c.x * ax + c.w * bx);
      out[1] = float(c.y * ay + c.w * by);
      out[2] = float(c.w);
    };
    uvw(f.axis, o.push.axis);
    uvw(Mul(f.right, tan_e), o.push.right);
    uvw(Mul(f.up, tan_e), o.push.up);
    o.push.axis[3] = float(double(copy.w) / S);
    o.push.right[3] = float(double(copy.h) / S);
  }
  // EYE BOX (P.cpp:765-775)
  float box = 1.0f;
  if (t.box_in_m > 0.0) {
    const double lat = f.eye_axis_m[eye], back = f.eye_back_m[eye];
    const double a = std::clamp((lat - t.box_in_m) / std::max(t.box_out_m - t.box_in_m, 1e-4), 0.0, 1.0);
    box = back < -0.01 || back > t.box_back_m ? 0.f : float(1.0 - a * a * (3.0 - 2.0 * a));
    if (full) box = std::max(box, float(f.full_s));
  }
  o.box = box;
  const bool shown = o.picture && box > 0.02f;
  unsigned flags = (t.reticle ? kPushReticle : 0u) | (shown ? kPushPicture : 0u) | (raw ? kPushRaw : 0u);
  o.push.params[3] = float(t.rim);
  if (full) {
    flags |= kPushFull | (unsigned(std::lround(std::clamp(surround, 0.0, 1.0) * 255.0)) << 4) |
             (unsigned(std::max(1l, std::lround(line_scale * 255.0))) << 12);
    o.push.params[3] = float(quad);
  }
  o.push.params[0] = float(flags);
  o.push.params[1] = float(t.bright) * box;
  o.full = full;
  o.draw = true;
  return o;
}

// ---- tuning from the menu rows (quest_menu.cpp "scope_*") ----
// SCOPE ZOOM: RDR1's 4.0x base (P.cpp:107) with its range (1.5..15x, VrMenuPages.h:526 + ZOOM step 0.5x).
constexpr double kZoomSteps[] = {2.0, 3.0, 4.0, 5.0, 6.0, 8.0, 10.0};
constexpr int kZoomDefault = 2;
// FULL ZOOM DIST: VrSettings.h:211 6..20 cm in 2 cm steps, default 3 = 12 cm (scopeFullDistM .06 + .02 v).
constexpr int kFullDistDefault = 3;
inline double FullDistM(int index) { return 0.06 + 0.02 * double(std::clamp(index, 0, 7)); }
// Lens position rows (RDR1 SCOPE LENS page FORWARD / UP / RIGHT / SIZE, VrMenuPages.h:512-546; ours 0.5 cm / 2 mm steps).
constexpr int kFwdSteps = 33, kUpSteps = 49, kRightSteps = 21, kSizeSteps = 12;
inline double FwdM(int i) { return -0.08 + 0.005 * double(std::clamp(i, 0, kFwdSteps - 1)); }    // -8.0..+8.0 cm
inline double UpM(int i) { return 0.005 * double(std::clamp(i, 0, kUpSteps - 1)); }             // 0..24.0 cm
inline double RightM(int i) { return -0.05 + 0.005 * double(std::clamp(i, 0, kRightSteps - 1)); }  // -5.0..+5.0 cm
inline double SizeM(int i) { return 0.008 + 0.002 * double(std::clamp(i, 0, kSizeSteps - 1)); }  // radius 8..30 mm
constexpr int kFwdDefault = 5;     // -5.5 cm (SCOPE2: the sniper model's eyepiece, see Tuning)
constexpr int kUpDefault = 32;     // 16.0 cm
constexpr int kRightDefault = 6;   // -2.0 cm
constexpr int kSizeDefault = 5;    // 18 mm

// Which GTA IV weapons get the lens: 16 sniper rifle, 17 combat sniper (gta4_vr_cheats.cpp eWeapon).
inline bool SniperType(int type) { return type == 16 || type == 17; }
// The game's LT (aim) is withheld while the lens is on a VR-held sniper: the game's own full-screen scope (its zoom
// camera + overlay) never starts - RDR1 switches its stock scope off the same way it is not reachable (GameXr.cpp
// vrNativeScopeParam, PARAM_nonewsniperscope). debug.gta4.vr_scope_native 1 = the game's scope kept (RDR1 .native 1).
inline bool WithholdAim(bool scope_on, bool native_kept, int weapon, int hand, int64_t age_ms) {
  return scope_on && !native_kept && SniperType(weapon) && hand >= 0 && age_ms >= 0 && age_ms < 250;
}

// ---- the 5 s line ----
struct Stats {
  uint32_t copies = 0, frames = 0, eyes = 0, full_eyes = 0, dark = 0, no_source = 0, clamped = 0, bent = 0;
  uint32_t skip_weapon = 0, skip_pose = 0, skip_gate = 0, skip_why[kWhyCount] = {};
  uint32_t full_reason[5] = {};
  uint32_t gpu_n = 0, gpu_full_n = 0;
  double gpu_us_sum = 0, gpu_us_max = 0, gpu_full_us_sum = 0, gpu_full_us_max = 0;
  double last_axis_mm[2] = {0, 0}, last_back_mm[2] = {0, 0};
  int last_source = -1, last_full_eye = -1;
  double last_full_s = 0, last_full_fov = 0;
  uint32_t last_copy_w = 0, last_copy_h = 0;
  uint32_t withheld = 0;
  uint32_t aim = 0, aim_drops = 0, full_drops = 0;  // frames aimed through, aim / FULL ZOOM lost
  // the drawn rifle: of this pair's own sample, of a newer / older one, hidden (not placed yet), none (grip)
  uint32_t gun_own = 0, gun_near = 0, gun_wait = 0, gun_none = 0;
  double gun_mm = 0, gun_deg = 0;  // the last move from the steady right hand
};
inline void NoteGpu(Stats& s, double us, bool full) {
  if (!(us >= 0.0) || !(us < 1e6)) return;
  if (full) {
    ++s.gpu_full_n;
    s.gpu_full_us_sum += us;
    s.gpu_full_us_max = std::max(s.gpu_full_us_max, us);
  } else {
    ++s.gpu_n;
    s.gpu_us_sum += us;
    s.gpu_us_max = std::max(s.gpu_us_max, us);
  }
}
inline int FormatLine(char* out, size_t n, const Stats& s, const Tuning& t, int weapon, int hand) {
  return std::snprintf(
      out, n,
      "XR scope: w %d hand %d zoom %.1f full %s dist %.0fcm lens fwd %.1f up %.1f right %.1f r %.0fmm | frames %u "
      "copies %u eyes %u full %u dark %u nosrc %u clamp %u bent %u | skip weapon %u pose %u gate %u nohand %u noaxis %u "
      "| fullwhy in %u wrongsrc %u outside %u nofit %u | gpu lens n %u %.0fus(max %.0f) full n %u %.0fus(max %.0f) | "
      "src %d axis mm %.0f/%.0f back mm %.0f/%.0f fulleye %d s %.2f fov %.1f copy %ux%u | lt withheld %u | aim %u drops aim %u full %u | "
      "gun own %u near %u wait %u none %u away %u off %.0fmm %.1fdeg",
      weapon, hand, t.zoom, t.full_on ? "ON" : "OFF", t.full_back_m * 100.0, t.fwd_m * 100.0, t.up_m * 100.0,
      t.right_m * 100.0, t.radius_m * 1000.0, s.frames, s.copies, s.eyes, s.full_eyes, s.dark, s.no_source, s.clamped,
      s.bent, s.skip_weapon, s.skip_pose, s.skip_gate, s.skip_why[kNoHand], s.skip_why[kNoAxis], s.full_reason[kFullIn],
      s.full_reason[kFullWrongSource], s.full_reason[kFullOutside], s.full_reason[kFullNoFit], s.gpu_n,
      s.gpu_n ? s.gpu_us_sum / s.gpu_n : 0.0, s.gpu_us_max, s.gpu_full_n,
      s.gpu_full_n ? s.gpu_full_us_sum / s.gpu_full_n : 0.0, s.gpu_full_us_max, s.last_source, s.last_axis_mm[0],
      s.last_axis_mm[1], s.last_back_mm[0], s.last_back_mm[1], s.last_full_eye, s.last_full_s, s.last_full_fov,
      s.last_copy_w, s.last_copy_h, s.withheld, s.aim, s.aim_drops, s.full_drops, s.gun_own, s.gun_near, s.gun_wait,
      s.gun_none, s.skip_why[kNotInHand], s.gun_mm, s.gun_deg);
}

}  // namespace quest_scope
