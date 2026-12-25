// WATER REFL WARP. The water reflection (one 320x180 capture of the mirrored rendered camera, sampled by the water
// shader at the water pixel's own SCREEN position) is refreshed every 4th frame (WATER REFLECTION EVERY 4TH). On a kept
// frame the old capture is read at the new screen position: during a head / stick turn the reflection turns with the
// view and snaps back. v1 of the fix rebuilt the list on every turned frame: exact, but the price of EVERY FRAME while
// turning (head sweep 27-29 ms vs 22-23 ms, cmds 1670 vs 760).
//
// v2 (this file, the rule; the GPU side quest/water/water_warp.inc): on a kept frame the recorder re-projects the kept
// capture to this frame's camera ROTATION before the water reads it: texture_now(uv) = capture(H uv), with
//   H = B_cap * M * A_now     (3x3, homogeneous screen uv, top-left origin), applied in TEXTURE uv conjugated by the
//                             texture's u mirror (kShaderFlip below: the water shader reads tex = (1 - u, v))
//   A_now: uv -> view ray of the current camera   (tanH (2u - 1 + shear), tanV (1 - 2v), -1)
//   M:     current view -> capture view            (M[i][j] = row_i(capture). row_j(now); rows right, up, back)
//   B_cap: capture view -> capture uv              (u = 0.5 (x / -z / tanH + 1 - shear), v = 0.5 (1 - y / -z / tanV))
// (RAGE row-vector projection, P00 = 1 / tanH, P11 = 1 / tanV, P20 = shear, P23 = -1: nd_taa_logic.h's mapping.) The
// mapping of a plane point is exact for any depth while the camera only rotates; a camera translation since the capture
// stays as today (parallax of the reflected scene: a few cm per kept frame on foot). The pristine capture is kept apart
// (copied once after each refresh) so the warps never accumulate. Cost: two 320x180 copies + one 320x180 fullscreen
// draw per kept frame (~57k pixels), no scene draws.
// Std only; host test quest/water/tests/water_warp_tests.cpp (bash quest/water/tests/run_water_warp_tests.sh).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace quest_water_warp {

struct Cam {
  bool ok = false;
  double r[3][3] = {};  // rows: right, up, back (world, unit)
  double tan_h = 1.0, tan_v = 1.0, shear = 0.0;
  double pos[3] = {};  // world, m (WATER SMOOTH: how far the camera moved)
};

enum CamWhy : uint32_t { kCamOk = 0, kCamNoVi, kCamNoP, kCamViBad, kCamPBad, kCamWhyCount };
inline const char* CamWhyName(uint32_t w) {
  static const char* const k[kCamWhyCount] = {"ok", "no_vi", "no_p", "vi_bad", "p_bad"};
  return w < kCamWhyCount ? k[w] : "?";
}

// vi: RAGE view inverse (row-major 4x4, rows right, up, back, position); p: RAGE projection (row-major, row vector,
// P23 = -1). The quest_xr frame camera of the present (quest_xr::TaaFrameView), the record TAA / AppSW use.
inline uint32_t CamFrom(bool has_vi, const float* vi, bool has_p, const float* p, Cam* out) {
  *out = Cam{};
  if (!has_vi || !vi) return kCamNoVi;
  if (!has_p || !p) return kCamNoP;
  for (int i = 0; i < 16; ++i)
    if (!std::isfinite(vi[i]) || !std::isfinite(p[i])) return !std::isfinite(vi[i]) ? kCamViBad : kCamPBad;
  Cam c;
  for (int r = 0; r < 3; ++r) {
    double len = 0;
    for (int k = 0; k < 3; ++k) {
      c.r[r][k] = vi[r * 4 + k];
      len += c.r[r][k] * c.r[r][k];
    }
    if (std::fabs(std::sqrt(len) - 1.0) > 0.02) return kCamViBad;
  }
  for (int a = 0; a < 3; ++a)
    for (int b = a + 1; b < 3; ++b) {
      const double d = c.r[a][0] * c.r[b][0] + c.r[a][1] * c.r[b][1] + c.r[a][2] * c.r[b][2];
      if (std::fabs(d) > 0.02) return kCamViBad;
    }
  if (std::fabs(p[11] + 1.0f) > 1e-3f || std::fabs(p[3]) > 1e-3f || std::fabs(p[7]) > 1e-3f) return kCamPBad;
  if (!(p[0] > 0.05f) || !(p[5] > 0.05f) || !(std::fabs(p[9]) < 0.01f)) return kCamPBad;
  for (int k = 0; k < 3; ++k) c.pos[k] = vi[12 + k];
  c.tan_h = 1.0 / p[0];
  c.tan_v = 1.0 / p[5];
  c.shear = p[8];
  c.ok = true;
  *out = c;
  return kCamOk;
}

// The angle (deg) between the two cameras' orientations (the rotation taking one to the other).
inline double TurnDeg(const Cam& a, const Cam& b) {
  double tr = 0;
  for (int i = 0; i < 3; ++i)
    for (int k = 0; k < 3; ++k) tr += a.r[i][k] * b.r[i][k];
  const double c = std::clamp((tr - 1.0) * 0.5, -1.0, 1.0);
  return std::acos(c) * (180.0 / 3.14159265358979323846);
}

// The texture's orientation against the screen (FREEZE FAIL, fixed here): the water shader reads the reflection at
// tex = (1 - u_screen, v_screen) + ripple offset. water_ps1_smooth_shorelines.hlsl (exact console translation):
// r12.yz = ndc.xy (r0.xy / r0.z, ~1182), r1.yzw = r12.zyy * (-0.5, -0.5, 0.5) (~1229), r5 = r1.zyxw + (0.5, 0.5, 2,
// 0.5) (~1241): the depth buffer is fetched at r5.wy = (0.5 + 0.5 ndc.x, 0.5 - 0.5 ndc.y) = the screen uv, the
// reflection at r10.yx = r5.xy + ripple (~1397-1406) = (0.5 - 0.5 ndc.x, 0.5 - 0.5 ndc.y): u MIRRORED (the mirrored
// camera's image is left-right reversed), v as the screen. So texel t shows what the capture camera saw at screen (1
// - t.u, t.v), and the warp in texture space is H conjugated by u -> 1 - u: flip bit 1. With flip 0 (v2) the warp
// turned the kept reflection the WRONG way (texture yaw reversed): FREEZE W1 no better than W0.
inline constexpr uint32_t kShaderFlip = 2;
// debug.gta4.water_warp_flip <0..3> overrides (unset = kShaderFlip).
inline uint32_t FlipFromProp(bool set, int value) { return set ? uint32_t(value) & 3u : kShaderFlip; }

// H: current texture uv -> capture texture uv (homogeneous). flip bit 0: conjugate by v -> 1 - v, bit 1: by u -> 1 - u
// (the texture's axis runs against the screen's; kShaderFlip = the water shader's mapping).
inline void Homography(const Cam& cap, const Cam& now, uint32_t flip, double h[3][3]) {
  const double A[3][3] = {{2.0 * now.tan_h, 0.0, now.tan_h * (now.shear - 1.0)},
                          {0.0, -2.0 * now.tan_v, now.tan_v},
                          {0.0, 0.0, -1.0}};
  double M[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      M[i][j] = cap.r[i][0] * now.r[j][0] + cap.r[i][1] * now.r[j][1] + cap.r[i][2] * now.r[j][2];
  const double B[3][3] = {{0.5 / cap.tan_h, 0.0, -0.5 * (1.0 - cap.shear)},
                          {0.0, -0.5 / cap.tan_v, -0.5},
                          {0.0, 0.0, -1.0}};
  double MA[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) MA[i][j] = M[i][0] * A[0][j] + M[i][1] * A[1][j] + M[i][2] * A[2][j];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) h[i][j] = B[i][0] * MA[0][j] + B[i][1] * MA[1][j] + B[i][2] * MA[2][j];
  for (int bit = 0; bit < 2; ++bit) {
    if (!(flip & (1u << bit))) continue;
    // F = F^-1: coordinate `bit` -> 1 - coordinate; H' = F H F
    const int c = bit ? 0 : 1;
    double F[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    F[c][c] = -1.0;
    F[c][2] = 1.0;
    double T[3][3], R[3][3];
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) T[i][j] = h[i][0] * F[0][j] + h[i][1] * F[1][j] + h[i][2] * F[2][j];
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) R[i][j] = F[i][0] * T[0][j] + F[i][1] * T[1][j] + F[i][2] * T[2][j];
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) h[i][j] = R[i][j];
  }
}

// The fragment shader's push block (quest/water/water_warp_ps.glsl): rows of H, w = 1 / width, 1 / height, and the
// reconstruction filter (h2.w: 0 = the bilinear sampler, 1 = Catmull-Rom, WATER WARP CUBIC below).
struct Push {
  float h0[4], h1[4], h2[4];
};
static_assert(sizeof(Push) == 48, "water_warp_ps.glsl push block");
inline Push BuildPush(const double h[3][3], uint32_t width, uint32_t height, bool cubic = false) {
  Push p{};
  float* rows[3] = {p.h0, p.h1, p.h2};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) rows[i][j] = float(h[i][j]);
  p.h0[3] = width ? 1.0f / float(width) : 0.0f;
  p.h1[3] = height ? 1.0f / float(height) : 0.0f;
  p.h2[3] = cubic ? 1.0f : 0.0f;
  return p;
}
// ---- WATER WARP CUBIC ----------------------------------------
// A warp past the snap threshold still resamples; the bilinear sampler loses 13-32 % of the capture's fine detail and
// 17-30 % of an isolated bright texel at a head at rest (host model, water_warp_tests.cpp TestSnap) -> the kept frames
// look softer / dimmer than the refresh frame. Catmull-Rom (4 x 4 texels, clamp to edge, the result clamped to the 2 x 2
// nearest texels' range: no ringing, no negative HDR) keeps most of it (loss 1-8 % / 6-17 %). Same mapping H, same cost
// class (16 fetches x 57.6k pixels per kept frame). debug.gta4.water_warp_cubic 0/1 wins when set.
inline bool CubicFromProp(bool set, int value, bool cvar_value) { return set ? value != 0 : cvar_value; }
// The weight of tap k (-1..2) at fraction t (the shader's CrW).
inline double CatmullRomWeight(double t, int k) {
  const double t2 = t * t, t3 = t2 * t;
  switch (k) {
    case -1: return -0.5 * t3 + t2 - 0.5 * t;
    case 0: return 1.5 * t3 - 2.5 * t2 + 1.0;
    case 1: return -1.5 * t3 + 2.0 * t2 + 0.5 * t;
    default: return 0.5 * t3 - 0.5 * t2;
  }
}
// CPU model of the shader at pixel (x, y): the source uv (unclamped; the sampler clamps to the edge). False: the ray
// is behind the capture camera (the shader then reads the same uv).
inline bool MapUv(const Push& p, float u, float v, float* su, float* sv) {
  const float qx = p.h0[0] * u + p.h0[1] * v + p.h0[2];
  const float qy = p.h1[0] * u + p.h1[1] * v + p.h1[2];
  const float qz = p.h2[0] * u + p.h2[1] * v + p.h2[2];
  if (!(qz > 1e-6f)) {
    *su = u;
    *sv = v;
    return false;
  }
  *su = qx / qz;
  *sv = qy / qz;
  return true;
}
inline bool Map(const Push& p, uint32_t x, uint32_t y, float* su, float* sv) {
  return MapUv(p, (float(x) + 0.5f) * p.h0[3], (float(y) + 0.5f) * p.h1[3], su, sv);
}

// ---- the per-frame sequence (recorder thread) -----------------------------------------------------------------------
// At the start of each recorded frame (before any scope): if the PREVIOUS frame refreshed the capture, copy it to the
// pristine image and adopt that frame's camera; then, on a kept frame with water, warp pristine -> the texture.
struct State {
  bool prev_refresh = false;  // the previous recorded frame drew + resolved the water reflection
  Cam prev_cam;               // ... its camera
  bool have_pristine = false;
  Cam cap;                    // the pristine capture's camera
  bool texture_pristine = false;  // the texture holds the pristine capture unwarped (a warp ~identity can be skipped)
};
struct FrameIn {
  bool on = false;          // the mode (menu WATER REFL TURN: WARP rows; debug.gta4.water_warp)
  bool interval_kept = false;  // this frame keeps the capture (the recorder skips the water reflection pass)
  bool refresh = false;     // this frame draws the water reflection (not kept, not OFF, scene water drawn)
  bool has_water = true;    // scene water drawn this frame
  bool texture_ok = false;  // the water reflection colour texture is known and usable (format, usage, layout)
  Cam now;                  // this frame's camera (ok = false: none)
};
enum Why : uint32_t {
  kWarped = 0, kSkipOff, kSkipRefresh, kSkipNoWater, kSkipNoTexture, kSkipNoPristine, kSkipNoCam, kSkipIdentity,
  kSkipOffscreen, kSnapped, kWhyCount
};
inline const char* WhyName(uint32_t w) {
  static const char* const k[kWhyCount] = {"warped",     "off",   "refresh",  "nowater",   "notex",
                                           "nopristine", "nocam", "identity", "offscreen", "snapped"};
  return w < kWhyCount ? k[w] : "?";
}
struct FrameOut {
  bool copy_pristine = false;  // copy the texture (the previous frame's capture) into the pristine image first
  bool warp = false;           // then warp pristine -> texture with h
  bool restore = false;        // (snap) copy pristine -> texture unchanged: the texture held a warp, the turn is sub-texel
  double h[3][3] = {};
  double turn_deg = 0;         // the turn since the capture (when both cameras are known)
  double shift_tex = 0;        // the warp's largest texel displacement over the texture (when both cameras are known)
  Why why = kSkipOff;
};

// ---- WATER WARP SNAP ---------------------------------------
// The warp resamples the 320x180 capture with a bilinear sampler. Any fractional displacement low-passes it: an isolated
// bright texel (a lamp, a sun glint, a cable against the sky) shifted by (fx, fy) keeps (1 - fx)(1 - fy) of its peak.
// Before the snap the warp ran for every turn >= 0.02 deg (0.04 texel), so with a worn (never perfectly still) head the
// three kept frames of each EVERY 4TH cycle showed a softened / dimmed copy and the refresh frame the sharp capture: a
// 9 Hz sharp-soft-soft-soft pulse of the reflection's fine detail with the scene and the head both (nearly) still.
// Snap: while the warp would move no texel by more than `snap_texels`, the kept frame shows the capture itself (exact,
// unfiltered; a texture holding an earlier warp gets the pristine copy back), i.e. the reflection is identical on all
// four frames of the cycle; past the threshold the warp runs as before. Position error while snapped <= snap_texels
// (0.5 texel = 0.25 deg at the centre of the 320-texel / 108 deg capture).
// The largest displacement (texels) of the texture's pixel centres under h, over a 5 x 5 grid incl. the corners (the
// homography is smooth: its extremes over the image are at the border for a rotation; the grid is exact enough for a
// sub-texel threshold). A centre the shader would not map (behind the capture camera) counts as infinite.
inline double ShiftTexels(const double h[3][3], uint32_t width, uint32_t height) {
  if (!width || !height) return 0.0;
  double worst = 0.0;
  for (int gy = 0; gy < 5; ++gy)
    for (int gx = 0; gx < 5; ++gx) {
      const double x = gx == 4 ? width - 0.5 : 0.5 + gx * (width - 1.0) / 4.0;
      const double y = gy == 4 ? height - 0.5 : 0.5 + gy * (height - 1.0) / 4.0;
      const double u = x / width, v = y / height;
      const double qx = h[0][0] * u + h[0][1] * v + h[0][2];
      const double qy = h[1][0] * u + h[1][1] * v + h[1][2];
      const double qz = h[2][0] * u + h[2][1] * v + h[2][2];
      if (!(qz > 1e-6)) return 1e9;
      const double dx = (qx / qz - u) * width, dy = (qy / qz - v) * height;
      worst = std::max(worst, std::sqrt(dx * dx + dy * dy));
    }
  return worst;
}
// The default threshold (texels) and the prop debug.gta4.water_warp_snap <texels> (wins when set; 0 / garbage /
// negative = off = the warp for every turn as before; capped at 4).
inline constexpr double kSnapDefaultTexels = 0.5;
inline double SnapFromProp(bool set, double value, double cvar_value) {
  if (!set) return cvar_value > 0.0 && std::isfinite(cvar_value) ? std::min(cvar_value, 4.0) : 0.0;
  if (!std::isfinite(value) || value <= 0.0) return 0.0;
  return std::min(value, 4.0);
}

// max_deg: beyond this turn the warp is refused (the title's rebuild fallback refreshes the capture; a warp that far
// out shows mostly clamped edge). 0 = no limit. snap_texels: the WATER WARP SNAP threshold (0 = off: the warp for any
// turn >= 0.02 deg, the behaviour before); width / height: the texture's (for the texel measure).
inline FrameOut Step(State& s, const FrameIn& in, uint32_t flip = kShaderFlip, double max_deg = 60.0,
                     double snap_texels = 0.0, uint32_t width = 320, uint32_t height = 180) {
  FrameOut o;
  if (!in.on) {
    s = State{};
    o.why = kSkipOff;
    return o;
  }
  // the previous frame's capture is in the texture now: keep it apart (only when this frame keeps it: a frame that
  // refreshes again does not need the older one)
  if (s.prev_refresh && in.texture_ok && !in.refresh) {
    o.copy_pristine = true;
    s.have_pristine = s.prev_cam.ok;
    s.cap = s.prev_cam;
    s.texture_pristine = true;
  } else if (s.prev_refresh) {
    s.have_pristine = false;
    s.texture_pristine = false;
  }
  s.prev_refresh = in.refresh;
  s.prev_cam = in.now;
  if (in.refresh) {
    o.why = kSkipRefresh;
    s.texture_pristine = false;  // (the frame writes a new capture; the next frame copies it)
    return o;
  }
  if (!in.interval_kept) {  // OFF / diagnostic frames: nothing
    o.why = kSkipRefresh;
    return o;
  }
  if (!in.has_water) {
    o.why = kSkipNoWater;
    return o;
  }
  if (!in.texture_ok) {
    o.why = kSkipNoTexture;
    return o;
  }
  if (!s.have_pristine) {
    o.why = kSkipNoPristine;
    return o;
  }
  if (!in.now.ok) {
    o.why = kSkipNoCam;
    return o;
  }
  o.turn_deg = TurnDeg(s.cap, in.now);
  if (max_deg > 0 && o.turn_deg > max_deg) {
    o.why = kSkipOffscreen;
    return o;
  }
  if (s.texture_pristine && o.turn_deg < 0.02 && std::fabs(s.cap.tan_h - in.now.tan_h) < 1e-6 &&
      std::fabs(s.cap.tan_v - in.now.tan_v) < 1e-6 && std::fabs(s.cap.shear - in.now.shear) < 1e-6) {
    o.why = kSkipIdentity;
    return o;
  }
  Homography(s.cap, in.now, flip, o.h);
  o.shift_tex = ShiftTexels(o.h, width, height);
  if (snap_texels > 0.0 && o.shift_tex <= snap_texels) {  // WATER WARP SNAP: show the capture itself
    o.restore = !s.texture_pristine;
    s.texture_pristine = true;  // (snap: the texture shows the capture now)
    o.why = kSnapped;
    return o;
  }
  o.warp = true;
  o.why = kWarped;
  s.texture_pristine = false;
  return o;
}

// ---- WATER SMOOTH ------------------------------------------------------------------------------------------
// The picture of the reflection alternated though nothing in the scene changed. The snap / cubic rules made the kept
// frames equal to the refresh frame; what was left is the refresh
// itself: 9 times a second the mirrored city is rasterised anew into 320x180 with ONE sample per pixel, and with a worn
// (never still) head every lit window falls into other pixels - lamps jump on and off. Now the refresh frame blends the
// new capture into the previous result, turned to this frame's rotation: out = mix(history, raw, alpha); the result is
// what the water shows on this frame and on the kept frames after it. A camera that moves (parallax of near reflected
// things, driving) raises alpha up to 1 = the raw capture, as before. Runs once per refresh, before the water is drawn.
inline constexpr double kSmoothAlpha = 0.25;       // the raw capture's share with a camera at rest
inline constexpr double kSmoothMoveM = 0.5;        // the camera's way since the last refresh (m) that gives alpha 1
inline constexpr double kSmoothMaxTurnDeg = 40.0;  // a wider turn (a cut): no history
inline constexpr double kSmoothSnapTexels = 0.25;  // below: the history's own texels, no resample
// The prop debug.gta4.water_smooth <alpha> wins when set; outside (0, 1) = off.
inline double SmoothFromProp(bool set, double value, double cvar_value) {
  const double v = set ? value : cvar_value;
  return std::isfinite(v) && v > 0.0 && v < 1.0 ? v : 0.0;
}
struct SmoothOut {
  bool run = false;       // blend; false: the texture stays the raw capture (the next frame's Step copies it, as before)
  bool resample = false;  // the history is read through h, else at its own texels
  double alpha = 1.0;
  double h[3][3] = {};
};
// On the refresh frame, after the capture is in the texture and before the water reads it (Step of this frame ran: the
// history is still the pristine image, s.cap its camera). After run = true the caller has the result in the texture AND
// in the pristine image.
inline SmoothOut SmoothStep(State& s, double alpha, uint32_t flip = kShaderFlip, uint32_t width = 320,
                            uint32_t height = 180) {
  SmoothOut o;
  if (!(alpha > 0.0) || !s.prev_refresh || !s.prev_cam.ok || !s.have_pristine || !s.cap.ok) return o;
  const Cam& now = s.prev_cam;  // this frame's camera
  if (TurnDeg(s.cap, now) > kSmoothMaxTurnDeg) return o;
  double way = 0;
  for (int k = 0; k < 3; ++k) way += (now.pos[k] - s.cap.pos[k]) * (now.pos[k] - s.cap.pos[k]);
  o.alpha = alpha + (1.0 - alpha) * std::sqrt(way) / kSmoothMoveM;
  if (!(o.alpha < 1.0)) return o;
  Homography(s.cap, now, flip, o.h);
  o.resample = !(ShiftTexels(o.h, width, height) <= kSmoothSnapTexels);
  o.run = true;
  s.cap = now;
  s.prev_refresh = false;     // (nothing to copy at the next frame's start)
  s.texture_pristine = true;  // the texture = the pristine image = the result
  return o;
}
struct SmoothPush {
  Push h;
  float k[4];
};
static_assert(sizeof(SmoothPush) == 64, "water_smooth_ps.glsl push block");

}  // namespace quest_water_warp
