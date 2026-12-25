// The VR HUD like RDR1 VR (native\src\vr\VrHud.h / VrHud.cpp).
//
// VR menu WORLD AND HUD > HUD MODE: CLASSIC (index 0, the only default = today's HUD, nothing below runs) / RDR1.
// debug.gta4.vr_hud 0 / 1, when set, wins (read once a second by the XR thread).
//
// RDR1 mode:
//  * MINIMAP. The game's whole radar composition (the map viewport of the radar render phase, its blips / GPS route
//    sections and the HUD_RADAR component: health / armour ring) is laid out by our transform into a fixed CAPTURE BOX
//    in the bottom-left corner of the eye frame (game side: gta4_aspect_policy.h VrRadarFit, gta4_touch_guest_hooks.cpp
//    CopyTouchRadarViewport). The box lies where only the LEFT eye's window reaches (outer bottom corner). The XR thread
//    (xr_hud_presenter.inc) blits the box out of the left eye image of every shown frame into a 512 x 512 image,
//    blacks the corners outside the inscribed circle, copies it into a quad swapchain, and covers the box in both eye
//    layers with a stretch of the frame rows just above it (debug.gta4.vr_hud_hide 0 = no cover, 2 = black).
//      on foot: a quad on the inside of the LEFT wrist (RDR1 HAND: VrHud.cpp:871-981 rigid grip mapping, tilt to the
//               eyes, gaze + watch-check reveal);
//      in a vehicle: a static quad left of the steering wheel (the wheel fit, vehicle -> world -> XR LOCAL through the
//               camera hook's own basis; no wheel: a seat-relative spot), latched (moves only on a recenter jump).
//  * AMMO ON GUN (RDR1 VrHud.h AMMO ON GUN, digits mode: no capture): GET_AMMO_IN_CLIP / GET_AMMO_IN_CHAR_WEAPON
//    (cheats tick) as "clip/rest" on a small quad beside the gun in the RIGHT hand, facing back along the barrel with
//    world up (RDR1 ammoface 1, VrHud.cpp:445-459). Hidden for melee / unarmed / in a vehicle / stale data.
//  * The rest of the HUD (wanted stars, money, weapon icon, help, subtitles) stays in the eye image inside the HUD SIZE
//    inset (HudRect) as today.
//
// This header: the shared state (atomics, one mutex) and the pure placement math (std only; host test
// quest/xr/tests/quest_hud_tests.cpp).
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace quest_hud {

// ---------------------------------------------------------------------------------------------------------------------
// Shared state
// ---------------------------------------------------------------------------------------------------------------------
// HUD MODE as applied (XR thread, 1 Hz): 0 CLASSIC, 1 RDR1.
inline std::atomic<int> g_mode{0};
inline bool On() { return g_mode.load(std::memory_order_relaxed) == 1; }

// The capture box in normalized eye-frame coordinates (y down), published by the XR thread once the frame size is known
// (x1 <= x0: not yet = the game side does not move the radar: CLASSIC behaviour). g_radar_margin = the radar viewport's
// inset inside the box, fraction of the box side (room for the health / armour ring drawn around the map).
inline std::atomic<float> g_box[4] = {0.0f, 0.0f, 0.0f, 0.0f};
inline std::atomic<float> g_radar_margin{0.12f};
// Steady ms of the last full screen fade the game drew (quest_hud_clean.h); 0 = none yet.
inline std::atomic<int64_t> g_fade_ms{0};

// Game side radar counters (render thread; read by the XR thread's 5 s line). g_radar_ms = steady ms of the last
// gameplay radar pass moved into the box (the XR thread shows the minimap quad only while it is fresh).
inline std::atomic<uint64_t> g_radar_passes{0};      // gameplay radar passes (any mode)
inline std::atomic<uint64_t> g_radar_moved{0};       // RDR1: passes moved into the box
inline std::atomic<uint64_t> g_radar_classic_nopres{0};  // CLASSIC: passes left at the authored rect (no presentation)
inline std::atomic<uint64_t> g_radar_classic_moved{0};   // CLASSIC: passes the touch layout moved (presentation ok)
inline std::atomic<int64_t> g_radar_ms{0};
inline std::atomic<float> g_radar_shown[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // the last displayed viewport rect (RDR1)
// VR-HUD3 (quest/xr/xr_cutscene_logic.h MinimapDecide): the radar phase's builder sub_8239C468 really DREW its map this
// frame (the touch layer's post-hook: the map quad emitter was reached; gta4_aspect_hooks.cpp NoteVrRadarDrawn).
// g_radar_ms above is stamped by the viewport copy, which the phase issues also when it then draws nothing (cutscene,
// DISPLAY_RADAR off, HIDE_HUD_AND_RADAR_THIS_FRAME): that left the cutscene in the minimap box.
inline std::atomic<int64_t> g_radar_drawn_ms{0};
inline std::atomic<uint64_t> g_radar_drawn{0}, g_radar_not_drawn{0}, g_radar_blips_only{0};

// AMMO (cheats tick, only while On()): GET_CURRENT_CHAR_WEAPON, GET_AMMO_IN_CLIP, GET_AMMO_IN_CHAR_WEAPON; -1 = unknown.
// Holster snapshot. -1 follows the native game, 0 is an empty hand,
// otherwise one packed value ties the selected type to its drawing hand.
inline std::atomic<int> g_ammo_hold{-1};
inline int AmmoHand(int held, int weapon) {
  if (held == -1) return 1;
  return held > 0 && (held >> 1) == weapon ? (held & 1) : -1;
}
inline std::atomic<int> g_weapon{-1}, g_clip{-1}, g_total{-1};
inline std::atomic<int64_t> g_ammo_ms{0};

inline int64_t SteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// ---------------------------------------------------------------------------------------------------------------------
// Small vector / quaternion math (x right, y up, -z forward: OpenXR LOCAL)
// ---------------------------------------------------------------------------------------------------------------------
struct V3 {
  float x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Len(V3 a) { return std::sqrt(Dot(a, a)); }
inline bool Finite(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
inline bool Normalize(V3& a, float min_len = 1e-4f) {
  const float l = Len(a);
  if (!(l > min_len) || !std::isfinite(l)) return false;
  a = a * (1.0f / l);
  return true;
}
struct Q {
  float x = 0, y = 0, z = 0, w = 1;
};
inline Q Mul(Q a, Q b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Q Conj(Q a) { return {-a.x, -a.y, -a.z, a.w}; }
inline V3 Rot(Q q, V3 v) {
  const V3 u{q.x, q.y, q.z};
  const V3 t = Cross(u, v) * 2.0f;
  return v + t * q.w + Cross(u, t);
}
// Rotation whose columns are x, y, z (orthonormal, right-handed).
inline Q FromColumns(V3 x, V3 y, V3 z) {
  const float m00 = x.x, m11 = y.y, m22 = z.z;
  const float tr = m00 + m11 + m22;
  Q q;
  if (tr > 0.0f) {
    const float s = std::sqrt(tr + 1.0f) * 2.0f;
    q = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, 0.25f * s};
  } else if (m00 > m11 && m00 > m22) {
    const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
    q = {0.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
  } else if (m11 > m22) {
    const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
    q = {(y.x + x.y) / s, 0.25f * s, (z.y + y.z) / s, (z.x - x.z) / s};
  } else {
    const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
    q = {(z.x + x.z) / s, (z.y + y.z) / s, 0.25f * s, (x.y - y.x) / s};
  }
  const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return l > 0.0f ? Q{q.x / l, q.y / l, q.z / l, q.w / l} : Q{};
}
inline float Smooth(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
struct Pose {
  Q q;
  V3 p;
  bool valid = false;
};

// ---------------------------------------------------------------------------------------------------------------------
// Capture box (normalized frame coordinates, y down)
// ---------------------------------------------------------------------------------------------------------------------
struct Box {
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Valid() const { return x1 > x0 && y1 > y0; }
};
// A square in PIXELS in a bottom corner of a frame of aspect W / H: side = side_pm / 1000 of the frame height; the
// bottom-left corner (left eye's outer edge) or, with right_corner, the bottom-right one (the RIGHT eye's outer edge).
// Both eyes draw the game's HUD at the same place. The box is taken from the right eye by default
// (debug.gta4.vr_hud_eye 1) and lies in its outer corner.
inline Box CaptureBox(double aspect, int side_pm, bool right_corner = false) {
  if (!(aspect > 0.2 && aspect < 5.0) || !std::isfinite(aspect)) return {};
  const double h = std::clamp(side_pm, 80, 400) / 1000.0;
  const double w = std::min(0.5, h / aspect);
  if (right_corner) return {float(1.0 - w), float(1.0 - h), 1.0f, 1.0f};
  return {0.0f, float(1.0 - h), float(w), 1.0f};
}
struct PxRect {
  int32_t x = 0, y = 0, w = 0, h = 0;
};
// Outward-rounded pixel rect of a box in a width x height image (empty if it does not fit).
inline PxRect BoxPixels(const Box& b, uint32_t width, uint32_t height) {
  if (!b.Valid() || !width || !height) return {};
  const int32_t x0 = std::max(0, int32_t(std::floor(b.x0 * float(width))));
  const int32_t y0 = std::max(0, int32_t(std::floor(b.y0 * float(height))));
  const int32_t x1 = std::min(int32_t(width), int32_t(std::ceil(b.x1 * float(width))));
  const int32_t y1 = std::min(int32_t(height), int32_t(std::ceil(b.y1 * float(height))));
  if (x1 - x0 < 8 || y1 - y0 < 8) return {};
  return {x0, y0, x1 - x0, y1 - y0};
}
// The rows the cover stretches over the box: a strip of `rows` pixels right above it (same columns). Empty if the box
// touches the top.
inline PxRect CoverStrip(const PxRect& box, int32_t rows) {
  if (box.w <= 0 || box.h <= 0 || rows <= 0 || box.y < rows) return {};
  return {box.x, box.y - rows, box.w, rows};
}
// ---- the XR thread's copy gate (REPORT 2.1: HUD MODE RDR1 + SPACEWARP never copied) ----
// SubmitCopy appends HudCopy to every XR-2 submit. With AppSW the latch is on by default (xr_inflight_presenter.inc
// Xr2Setup: 2 records), so `record` (xr2_cur_) is >= 0 on every copy; the old gate skipped every latch record ("inflight")
// while the game still moved its radar into the capture box: no minimap quad, the raw radar left in the right eye.
// Now each latch record has its own HUD command buffer (slot 1 + record; the fence_ path, record -1, slot 0): the ring
// reuses a record only after its fence signalled (Xr2ReapAll), so a slot is never re-recorded while its submit is pending.
// The HUD's shared images (minimap, cover) are ordered across those submits by queue order (one XR queue; HudCopy's first
// barriers wait TRANSFER, not TOP_OF_PIPE). Still skipped: a D1 in-flight pick (debug path; its XR-2 waits the game's
// XR-1 on the GPU) and a record past the slot array (defensive).
enum HudGate : int { kHudGateCopy = 0, kHudGateMode, kHudGateInflight, kHudGateStale };
// The command buffer slot of a copy: 0 = the fence_ path (record < 0), 1 + record for a latch record, -1 = none.
inline int HudCmdSlot(int record, int records) { return record < 0 ? 0 : record < records ? 1 + record : -1; }
// HUD CACHE row: who switches HUD V10 command cache (xr_hud_presenter.inc HudSplit). `prop` = debug.gta4.xr_hud_split
// as __system_property_get returned it (`len`
// = its return value), `row` = the VR menu row PERFORMANCE > HUD CACHE (0 OFF, 1 ON = the default since -DEF). A
// non-empty prop wins and keeps its old meaning bit for bit (on only for exactly "1"; "0" or anything else = off), so
// the A/B runner (quest/tools/hudv7) is unchanged; an empty prop leaves it to the row.
struct HudCacheState {
  bool on = false;
  bool from_prop = false;
};
inline HudCacheState HudCacheDecide(const char* prop, int len, int row) {
  HudCacheState s;
  if (len > 0 && prop && prop[0]) {
    s.from_prop = true;
    s.on = len == 1 && prop[0] == '1';
  } else {
    s.on = row == 1;
  }
  return s;
}
// vr-sw-live C2 (the freeze: 2 of 2 runs froze with HUD MODE RDR1, 0 of 3 without, same build): the minimap QUAD
// swapchain is touched (acquire / poll / write / release) only while its layer is wanted - HudLayers would show the
// wrist or car minimap now or did within kQuadWantMs - so a session with the controllers down never acquires a quad
// image beside the colour image; and a quad image that is not free never skips the copy: the box cover in the eye image
// (colour) runs whatever the quad does, the quad keeps its last minimap. SubmitCopy releases the quad image BEFORE the
// colour image (the colour release is the frame's last). The quad never gates colour delivery.
constexpr int64_t kQuadWantMs = 1000;
inline bool QuadWriteWanted(int64_t now_ms, int64_t wanted_ms) {
  return wanted_ms > 0 && now_ms >= wanted_ms && now_ms - wanted_ms < kQuadWantMs;
}
struct HudCopyPlan {
  bool touch_quad = false;  // acquire / poll the quad swapchain this copy
  bool write_quad = false;  // the minimap goes into the quad image (touched and its image free)
  bool cover = true;        // the box cover in the eye layers (colour): always once the gate passed
};
// After the gate passed: quad_wanted = QuadWriteWanted; quad_free = the quad image acquired and its poll passed (only
// asked when touched).
inline HudCopyPlan PlanHudCopy(bool quad_wanted, bool quad_free) {
  HudCopyPlan p;
  p.touch_quad = quad_wanted;
  p.write_quad = quad_wanted && quad_free;
  p.cover = true;
  return p;
}

// usable: HUD MODE RDR1, quad resources not failed, no G3, ring size = swapchain size. radar_age_ms: since the game last
// moved its radar into the box (> 200 ms = no radar pass: nothing to copy).
inline int HudCopyGate(bool usable, bool dl_inflight, int record, int records, int64_t radar_age_ms) {
  if (!usable) return kHudGateMode;
  if (dl_inflight || HudCmdSlot(record, records) < 0) return kHudGateInflight;
  if (radar_age_ms > 200) return kHudGateStale;
  return kHudGateCopy;
}

// Corner strips outside the circle inscribed in a size x size square (the minimap is round): `bands` rows per half,
// two rects per band (left and right of the circle). Returns the count written (<= 2 * bands * 2).
inline int CircleCornerStrips(int32_t size, int bands, PxRect* out, int capacity) {
  if (size < 8 || bands < 1 || !out) return 0;
  int n = 0;
  const float r = 0.5f * float(size);
  const int32_t band_h = std::max<int32_t>(1, (size / 2 + bands - 1) / bands);
  for (int32_t y0 = 0; y0 < size; y0 += band_h) {
    const int32_t y1 = std::min(size, y0 + band_h);
    // the band's row nearest the centre is the widest chord: keep everything the circle touches in the band
    const float yc = (y1 <= size / 2) ? float(y1) - r : (y0 >= size / 2 ? float(y0) - r : 0.0f);
    const float half = std::sqrt(std::max(0.0f, r * r - yc * yc));
    const int32_t left = std::clamp(int32_t(std::floor(r - half)), 0, size / 2);
    if (left > 0 && n + 2 <= capacity) {
      out[n++] = {0, y0, left, y1 - y0};
      out[n++] = {size - left, y0, left, y1 - y0};
    }
  }
  return n;
}

// The radar ring's circle in the quad image (size x size), from the displayed radar rect in quad pixels (x0..x1, y0..y1:
// the HUD_RADAR rectangle the game side laid into the box) and debug.gta4.vr_hud_mask "dx,dy,r" per mille of the rect
// (centre offset of the ring against the rect centre, radius vs the rect height). Default -26,-6,458 measured on
// headset captures ( ring centre 246,254, outer radius ~174-176 px of 512 with margin 120): the map viewport is the
// whole rect, wider than the ring on the right (a light map edge and a dark arc showed past the ring).
// False: no usable rect / radius (the caller keeps the inscribed-circle mask).
inline bool MaskCircle(float x0, float y0, float x1, float y1, int dx_pm, int dy_pm, int r_pm, float* cx, float* cy,
                       float* r) {
  const float w = x1 - x0, h = y1 - y0;
  if (!(w > 8.0f && h > 8.0f) || !std::isfinite(w) || !std::isfinite(h) || r_pm <= 0) return false;
  *cx = 0.5f * (x0 + x1) + float(dx_pm) / 1000.0f * w;
  *cy = 0.5f * (y0 + y1) + float(dy_pm) / 1000.0f * h;
  *r = float(r_pm) / 1000.0f * h;
  return std::isfinite(*cx) && std::isfinite(*cy) && *r > 4.0f;
}
// Rects (in a size x size image) covering everything outside the circle (cx, cy, r): full-width bands above / below it
// and, per band of `band_rows` rows, the parts left / right of the widest chord in the band (never a pixel whose centre
// lies inside the circle). Returns the count written (<= capacity).
inline int CircleMaskRects(int32_t size, float cx, float cy, float r, int32_t band_rows, PxRect* out, int capacity) {
  if (size < 8 || !(r > 0.0f) || band_rows < 1 || !out) return 0;
  int n = 0;
  const auto put = [&](int32_t x, int32_t y, int32_t w, int32_t h) {
    if (w > 0 && h > 0 && n < capacity) out[n++] = {x, y, w, h};
  };
  const int32_t top = std::clamp(int32_t(std::floor(cy - r)), 0, size);
  const int32_t bottom = std::clamp(int32_t(std::ceil(cy + r)), 0, size);
  put(0, 0, size, top);
  put(0, bottom, size, size - bottom);
  for (int32_t y0 = top; y0 < bottom; y0 += band_rows) {
    const int32_t y1 = std::min(bottom, y0 + band_rows);
    const float dy = cy < float(y0) ? float(y0) - cy : (cy > float(y1) ? cy - float(y1) : 0.0f);
    const float half = std::sqrt(std::max(0.0f, r * r - dy * dy));
    const int32_t left = std::clamp(int32_t(std::floor(cx - half)), 0, size);
    const int32_t right = std::clamp(int32_t(std::ceil(cx + half)), 0, size);
    put(0, y0, left, y1 - y0);
    put(right, y0, size - right, y1 - y0);
  }
  return n;
}

// ---------------------------------------------------------------------------------------------------------------------
// AMMO
// ---------------------------------------------------------------------------------------------------------------------
// GTA IV weapon ids (TU8 eWeaponType): 0 unarmed, 1 bat, 2 pool cue, 3 knife, 4 grenade, 5 molotov, 6 rocket (the
// projectile, never held), 7 pistol, 8 unused, 9 deagle, 10 shotgun, 11 baretta, 12 micro uzi, 13 mp5, 14 ak47, 15 m4,
// 16 sniper, 17, 18 rocket launcher, 19 flamethrower, 20 minigun. Held items with ammo: 4..20 without 6 / 8.
inline bool AmmoWeapon(int weapon) { return weapon >= 4 && weapon <= 18 && weapon != 6 && weapon != 8; }
inline bool ThrownWeapon(int weapon) { return weapon == 4 || weapon == 5; }
// "clip/rest" (rest = total - clip, GET_AMMO_IN_CHAR_WEAPON counts the clip [hypothesis, checked on the headset]);
// thrown: "total". Empty = nothing to show.
inline std::string AmmoText(int weapon, int clip, int total) {
  if (!AmmoWeapon(weapon) || total < 0) return std::string();
  char text[32];
  const int t = std::min(total, 9999);
  if (ThrownWeapon(weapon) || clip < 0) {
    std::snprintf(text, sizeof(text), "%d", t);
  } else {
    const int c = std::min(clip, 999);
    std::snprintf(text, sizeof(text), "%d/%d", c, std::max(0, std::min(total - clip, 9999)));
  }
  return text;
}

// ---------------------------------------------------------------------------------------------------------------------
// Placement (all in XR LOCAL)
// ---------------------------------------------------------------------------------------------------------------------
constexpr float kK = 0.70710678f;
// RDR1 / VrArmIk grip convention (VrHud.cpp:874-878): hand forward = aim forward in grip (0, -.71, -.71); +X leaves the
// LEFT palm (OpenXR grip: +X to the right for both hands, palms face each other).
inline V3 GripForward(Q grip) { return Rot(grip, {0.0f, -kK, -kK}); }

// RDR1 HAND wrist quad (VrHud.cpp:871-981), the rigid controller mapping (no forearm bone here): debug.gta4.vr_hud_wrist
// "along,lift,size" mm (RDR1 debug.rdrvr.vr.hud.wrist, default 130,-15,100), tilt % (RDR1 wristtilt 70).
struct WristParams {
  float along = 0.130f, lift = -0.015f, size = 0.100f, tilt = 0.70f;
};
struct WristResult {
  Pose pose;
  float size = 0.1f;
  float score = 0.0f;  // reveal target 0..1 (gaze cone x distance x watch-check)
  float gaze = 0.0f, across = 0.0f;  // diagnostics: gaze cosine, |cos| of the eye ray against the forearm
};
inline WristResult WristQuad(const Pose& grip, V3 eye, V3 head_fwd, const WristParams& p) {
  WristResult r;
  r.size = std::clamp(p.size, 0.03f, 0.30f);
  if (!grip.valid) return r;
  const Q g = grip.q;
  const bool palm = p.lift < 0.0f;
  const float nx = palm ? 1.0f : -1.0f;
  const V3 fx{0.0f, -kK, -kK}, fz{nx, 0.0f, 0.0f}, fy{0.0f, nx * kK, -nx * kK};  // fy = fz x fx
  const float off = -0.03f + nx * (std::fabs(p.lift) + 0.03f);
  const V3 local{off, kK * p.along, kK * p.along};
  // eye in the grip frame
  const V3 eg = Rot(Conj(g), eye - grip.p);
  V3 ax = fx, az = fz, ay = fy;
  float across = 0.0f;
  V3 te = eg - local;
  const bool te_ok = Normalize(te, 0.02f);
  if (te_ok) {
    across = std::fabs(Dot(ax, te));
    const float t = std::clamp(p.tilt, 0.0f, 1.0f);
    V3 z2 = az + (te - az) * t;
    if (t > 0.0f && Normalize(z2, 0.1f)) {
      V3 x2 = ax - z2 * Dot(ax, z2);
      if (Normalize(x2, 0.2f)) {
        az = z2;
        ax = x2;
        ay = Cross(z2, x2);
      }
    }
  }
  r.pose.q = Mul(g, FromColumns(ax, ay, az));
  r.pose.p = grip.p + Rot(g, local);
  r.pose.valid = Finite(r.pose.p);
  // reveal: gaze cone (~57..44 deg) within 0.95 m, and the forearm across the view (watch check)
  const V3 v = r.pose.p - eye;
  const float len = Len(v);
  const float c = len > 0.01f ? Dot(v, head_fwd) / len : 1.0f;
  r.gaze = c;
  r.across = across;
  float target = Smooth(0.55f, 0.72f, c) * (1.0f - Smooth(0.85f, 0.95f, len));
  if (te_ok) target *= 1.0f - Smooth(0.6f, 0.85f, across);
  r.score = r.pose.valid ? target : 0.0f;
  return r;
}
// Show / hide with hysteresis (no colour-scale fade here: a quad layer is on or off).
inline bool StepReveal(bool shown, float score) { return shown ? score > 0.35f : score > 0.6f; }

// AMMO ON GUN (RDR1 ammoface 1, VrHud.cpp:445-459): beside the gun on the INNER side of the holding hand, `along` towards
// the muzzle, `lift` up, the quad facing back along the barrel (to the shooter), image up = WORLD up. debug.gta4.vr_hud_ammo
// "along,across,lift,width" mm (default 60,50,40,60: RDR1 measures from the bore point, we from the grip origin, so the
// lift puts it at bore height). VR FONT: `width` is the quad of the fixed 256 x 48 ammo canvas (the SF2 port's font, 32
// px cells, digits 26 px tall): 108 mm = 11 mm digits, about the old 60 mm 5x7 panel's; AMMO SIZE scales it.
struct AmmoParams {
  float along = 0.060f, across = 0.050f, lift = 0.040f, width = 0.108f;
};
inline Pose AmmoQuad(const Pose& grip, int hand, const AmmoParams& p) {
  Pose out;
  if (!grip.valid) return out;
  V3 d = GripForward(grip.q);
  if (!Normalize(d, 0.5f)) return out;
  const V3 world_up{0.0f, 1.0f, 0.0f};
  V3 rt = Cross(d, world_up);  // gun right (horizontal)
  if (!Normalize(rt, 0.1f)) {   // barrel straight up / down: the grip's own +X
    rt = Rot(grip.q, {1.0f, 0.0f, 0.0f});
    if (!Normalize(rt, 0.1f)) return out;
  }
  const float inner = hand == 0 ? 1.0f : -1.0f;  // left of a right-hand gun, right of a left-hand gun
  const V3 c = grip.p + d * p.along + rt * (inner * p.across) + world_up * p.lift;
  const V3 z = d * -1.0f;
  V3 y = world_up - z * Dot(world_up, z);
  if (!Normalize(y, 0.1f)) y = Cross(z, rt);
  if (!Normalize(y, 0.1f)) return out;
  const V3 x = Cross(y, z);
  out.q = FromColumns(x, y, z);
  out.p = c;
  out.valid = Finite(c);
  return out;
}

// Unattended checks only (debug.gta4.vr_hud_fake 1, the controllers lie untracked on the table): a synthetic grip in front
// of the head (yaw only). Left = the watch-check pose (forearm across the body to the right, palm up / back to the face),
// right = the gun hand pointing ahead. Never used unless that prop is set AND the real grip is not located.
inline Pose FakeGrip(int hand, V3 eye, V3 head_fwd) {
  Pose out;
  V3 f{head_fwd.x, 0.0f, head_fwd.z};
  if (!Normalize(f, 0.1f)) f = {0.0f, 0.0f, -1.0f};
  const float a = std::atan2(-f.x, -f.z);
  const Q yaw{0.0f, std::sin(0.5f * a), 0.0f, std::cos(0.5f * a)};
  if (hand == 0) {
    out.q = Mul(yaw, FromColumns({0.0f, kK, kK}, {-kK, 0.5f, -0.5f}, {-kK, -0.5f, 0.5f}));
    out.p = eye + Rot(yaw, {-0.05f, -0.45f, -0.30f});
  } else {
    const float h = 0.5f * 0.78539816f;  // 45 deg about +X: grip forward (0, -k, -k) -> (0, 0, -1)
    out.q = Mul(yaw, Q{std::sin(h), 0.0f, 0.0f, std::cos(h)});
    out.p = eye + Rot(yaw, {0.20f, -0.35f, -0.40f});
  }
  out.valid = Finite(out.p);
  return out;
}

// Vehicle: the wheel in LOCAL (centre, right, up, axis towards the eye, radius).
struct WheelLocal {
  V3 c, right{1, 0, 0}, up{0, 1, 0}, axis{0, 0, 1};
  float r = 0.18f;
  bool valid = false;
};
// debug.gta4.vr_hud_car "gap,lift,size,back" mm (default 40,0,160,0): left of the rim by `gap`, `lift` along the wheel up,
// `back` towards the eye along the wheel axis; the quad faces the eye with LOCAL up as image up.
struct CarParams {
  float gap = 0.040f, lift = 0.0f, size = 0.160f, back = 0.0f;
};
inline Pose FaceEye(V3 c, V3 eye) {
  Pose out;
  V3 z = eye - c;
  if (!Normalize(z, 0.05f)) return out;
  const V3 up{0.0f, 1.0f, 0.0f};
  V3 y = up - z * Dot(up, z);
  if (!Normalize(y, 0.1f)) return out;
  out.q = FromColumns(Cross(y, z), y, z);
  out.p = c;
  out.valid = Finite(c);
  return out;
}
inline Pose CarQuadFromWheel(const WheelLocal& w, V3 eye, const CarParams& p) {
  if (!w.valid || !(w.r > 0.05f && w.r < 0.6f)) return {};
  V3 right = w.right, up = w.up, axis = w.axis;
  if (!Normalize(right, 0.5f) || !Normalize(up, 0.5f) || !Normalize(axis, 0.5f)) return {};
  if (Dot(axis, eye - w.c) < 0.0f) axis = axis * -1.0f;  // towards the driver
  const float size = std::clamp(p.size, 0.05f, 0.40f);
  const V3 c = w.c - right * (w.r + p.gap + 0.5f * size) + up * p.lift + axis * p.back;
  return FaceEye(c, eye);
}
// No wheel (VR DRIVE OFF, passenger, bike, boat): left-front-low of the seated eye in the vehicle's axes (LOCAL).
inline Pose CarQuadFromSeat(V3 eye, V3 fwd, V3 up) {
  if (!Normalize(fwd, 0.5f) || !Normalize(up, 0.5f)) return {};
  V3 right = Cross(fwd, up);
  if (!Normalize(right, 0.5f)) return {};
  const V3 c = eye + fwd * 0.45f - right * 0.28f - up * 0.30f;
  return FaceEye(c, eye);
}
// The static car quad: kept until the wanted pose moves more than 0.20 m (recenter / seat change) or the source changes.
struct CarLatch {
  Pose pose;
  int src = 0;  // 0 none, 1 seat, 2 wheel
  uint32_t vehicle = 0;
  uint32_t relatches = 0;
  bool Step(const Pose& want, int want_src, uint32_t veh) {
    if (!want.valid) return pose.valid;
    const bool jump = !pose.valid || veh != vehicle || want_src > src || Len(want.p - pose.p) > 0.20f;
    if (jump) {
      pose = want;
      src = want_src;
      vehicle = veh;
      ++relatches;
    }
    return pose.valid;
  }
  void Reset() {
    pose = {};
    src = 0;
    vehicle = 0;
  }
};

// World (game) -> XR LOCAL through the camera hook's own mapping (gta4_vr_camera.cpp: world = pos + right * x + up * y +
// front * (-z) of a LOCAL-oriented offset from the head; the hands use it): local = head + (d.right, d.up, -d.front).
struct CameraBasis {
  float pos[3] = {}, right[3] = {}, up[3] = {}, front[3] = {}, head[3] = {};
  bool valid = false;
};
inline V3 WorldToLocalDir(const CameraBasis& b, const float d[3]) {
  return {d[0] * b.right[0] + d[1] * b.right[1] + d[2] * b.right[2], d[0] * b.up[0] + d[1] * b.up[1] + d[2] * b.up[2],
          -(d[0] * b.front[0] + d[1] * b.front[1] + d[2] * b.front[2])};
}
inline V3 WorldToLocal(const CameraBasis& b, const float w[3]) {
  const float d[3] = {w[0] - b.pos[0], w[1] - b.pos[1], w[2] - b.pos[2]};
  const V3 o = WorldToLocalDir(b, d);
  return {b.head[0] + o.x, b.head[1] + o.y, b.head[2] + o.z};
}

// Vehicle state for the XR thread (camera hook thread writes, XR thread reads).
struct CarState {
  uint32_t vehicle = 0;  // 0: on foot
  int64_t ms = 0;        // steady ms of the last camera frame that wrote it
  bool axes_valid = false;
  V3 fwd, up;            // the vehicle's forward / up in LOCAL
  WheelLocal wheel;      // valid: the wheel of this frame
  int64_t wheel_ms = 0;
};
inline std::mutex g_car_mutex;
inline CarState g_car;
inline CameraBasis g_basis;  // the camera hook's mapping of this frame (g_car_mutex)

// Camera hook (game thread), every frame before the driving hook: the mapping and whether the player sits in a vehicle.
inline void NoteCamera(const float pos[3], const float right[3], const float up[3], const float front[3],
                       const float head_local[3], bool valid, uint32_t vehicle) {
  if (!On()) return;
  std::lock_guard<std::mutex> lock(g_car_mutex);
  CameraBasis& b = g_basis;
  for (int i = 0; i < 3; ++i) {
    b.pos[i] = pos[i];
    b.right[i] = right[i];
    b.up[i] = up[i];
    b.front[i] = front[i];
    b.head[i] = head_local[i];
  }
  b.valid = valid;
  if (g_car.vehicle != vehicle) {
    g_car = CarState{};
    g_car.vehicle = vehicle;
  }
  g_car.ms = SteadyMs();
}
// Driving hook (same thread, after NoteCamera): the vehicle's axes in world (anchor r / f / u) and, when the wheel is
// latched this frame, the wheel in world.
inline void NoteVehicleAxes(const float fwd_world[3], const float up_world[3]) {
  if (!On()) return;
  std::lock_guard<std::mutex> lock(g_car_mutex);
  if (!g_basis.valid) return;
  g_car.fwd = WorldToLocalDir(g_basis, fwd_world);
  g_car.up = WorldToLocalDir(g_basis, up_world);
  g_car.axes_valid = Normalize(g_car.fwd, 0.5f) && Normalize(g_car.up, 0.5f);
}
inline void NoteWheelWorld(const float c[3], const float right[3], const float up[3], const float axis[3], float r) {
  if (!On()) return;
  std::lock_guard<std::mutex> lock(g_car_mutex);
  if (!g_basis.valid) return;
  WheelLocal w;
  w.c = WorldToLocal(g_basis, c);
  w.right = WorldToLocalDir(g_basis, right);
  w.up = WorldToLocalDir(g_basis, up);
  w.axis = WorldToLocalDir(g_basis, axis);
  w.r = r;
  w.valid = Finite(w.c) && Normalize(w.right, 0.5f) && Normalize(w.up, 0.5f) && Normalize(w.axis, 0.5f);
  g_car.wheel = w;
  g_car.wheel_ms = SteadyMs();
}
inline CarState ReadCar(float& x, float& y) {
  std::lock_guard<std::mutex> lock(g_car_mutex);
  if (!g_basis.valid) return {};
  x = g_basis.pos[0]; y = g_basis.pos[1];
  return g_car;
}
inline CarState ReadCar() {
  std::lock_guard<std::mutex> lock(g_car_mutex);
  return g_car;
}

// ---------------------------------------------------------------------------------------------------------------------
// VR-HUD2 B: RDR1 HEAD placement of the minimap (RDR1 VR's DEFAULT HUD mode: VrSettings.h:162 {"hud", ..., default 1 =
// HEAD}). VrHud.cpp:803-830 the head panel: LOCAL, centre = mid-eye + dist (140 cm) along the lazily followed yaw, tilted
// `down` (10 deg) below the eyes, width 2 dist tan(deg / 2) with deg = HUD SIZE MEDIUM 50 (VrSettings.h:331); lazy yaw:
// 20 deg dead zone, then 5 / s towards the head until within 1.5 deg, a jump > 90 deg snaps (recenter). VrHud.cpp:857-870
// PANEL: the radar is its own square on that panel, left / bottom / size = 50 / 50 / 340 per mille of the panel HEIGHT,
// 2 mm in front; the panel is the Flash area 818 x 409 per mille of the eye image (VrHud.cpp:48, :710-719).
// ---------------------------------------------------------------------------------------------------------------------
struct HeadParams {
  float dist = 1.40f;       // debug.rdrvr.vr.hud.dist 140 cm
  float down_deg = 10.0f;   // debug.rdrvr.vr.hud.down 10
  float width_deg = 50.0f;  // HUD SIZE MEDIUM (SMALL 40, LARGE 62)
  int panel_pm[2] = {818, 409};      // debug.rdrvr.vr.hud.flash
  int radar_pm[3] = {50, 50, 340};   // debug.rdrvr.vr.hud.radarpanel: left, bottom, size per mille of the panel height
  bool follow = true;                // debug.rdrvr.vr.hud.follow
};
constexpr float kPi = 3.14159265358979f;
inline float WrapAngle(float a) {
  if (!std::isfinite(a)) return 0.0f;
  a = std::remainder(a, 2.0f * kPi);
  return a;
}
// The head's yaw as RDR1 takes it (VrHud.cpp:813: forward = q * (0, 0, -1), yaw = atan2(-f.x, -f.z)).
inline float HeadYaw(Q head) {
  const V3 f = Rot(head, {0.0f, 0.0f, -1.0f});
  return std::atan2(-f.x, -f.z);
}
// VrHud.cpp:815-824, one step per XR frame.
struct HeadFollow {
  bool init = false, following = false;
  float yaw = 0.0f;
  int64_t last_ms = 0;
  uint32_t snaps = 0;
  float Step(float head_yaw, int64_t now_ms) {
    const float dt = last_ms && now_ms > last_ms ? std::min(0.1f, float(now_ms - last_ms) * 1e-3f) : 0.0f;
    last_ms = now_ms;
    if (!init || !std::isfinite(yaw)) {
      yaw = head_yaw;
      init = true;
      following = false;
    }
    const float d = WrapAngle(head_yaw - yaw);
    if (std::fabs(d) > kPi * 0.5f) {
      yaw = head_yaw;  // recenter / snap: jump
      ++snaps;
    } else {
      if (std::fabs(d) > 20.0f * kPi / 180.0f) following = true;
      if (following) {
        yaw = WrapAngle(yaw + d * std::min(1.0f, dt * 5.0f));
        if (std::fabs(d) < 1.5f * kPi / 180.0f) following = false;
      }
    }
    return yaw;
  }
  void Reset() { *this = HeadFollow{}; }
};
struct HeadRadar {
  Pose panel;          // the RDR1 head panel's centre / orientation
  float panel_w = 0.0f, panel_h = 0.0f;
  Pose pose;           // the radar square (quad centre, the panel's orientation)
  float size = 0.0f;   // its side (m)
};
// center: mid-eye (LOCAL); yaw: the followed yaw; image_h_over_w: the eye image's aspect (the panel is 818 x 409 per mille
// of it, so its height = width * 409 / 818 * H / W).
inline HeadRadar HeadPanelRadar(V3 center, float yaw, const HeadParams& p, float image_h_over_w) {
  HeadRadar r;
  if (!Finite(center) || !std::isfinite(yaw) || !(image_h_over_w > 0.1f && image_h_over_w < 10.0f)) return r;
  const float dist = std::clamp(p.dist, 0.40f, 5.0f);
  const float down = std::clamp(p.down_deg, -30.0f, 45.0f) * kPi / 180.0f;
  const float width = 2.0f * dist * std::tan(std::clamp(p.width_deg, 10.0f, 120.0f) * kPi / 360.0f);
  const Q base{0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
  const Q tilt{std::sin(-down * 0.5f), 0.0f, 0.0f, std::cos(-down * 0.5f)};
  const Q orient = Mul(base, tilt);
  const V3 hp = center + Rot(orient, {0.0f, 0.0f, -dist});
  const float pw = float(std::clamp(p.panel_pm[0], 100, 1000)), ph = float(std::clamp(p.panel_pm[1], 100, 1000));
  const float head_h = width * ph / pw * image_h_over_w;
  const float left = float(std::clamp(p.radar_pm[0], 0, 1000)) / 1000.0f * head_h;
  const float bottom = float(std::clamp(p.radar_pm[1], 0, 1000)) / 1000.0f * head_h;
  const float sz = std::max(0.01f, float(std::clamp(p.radar_pm[2], 0, 1000)) / 1000.0f * head_h);
  const V3 off{-width * 0.5f + left + sz * 0.5f, -head_h * 0.5f + bottom + sz * 0.5f, 0.002f};
  const V3 rp = hp + Rot(orient, off);
  if (!Finite(rp) || !Finite(hp)) return r;
  r.panel = {orient, hp, true};
  r.panel_w = width;
  r.panel_h = head_h;
  r.pose = {orient, rp, true};
  r.size = sz;
  return r;
}

// VR-HUD2 B: the coverage alpha pass (quest/xr/shaders/xr_hud_alpha.frag; xr_hud_presenter.inc HudAlphaRecord): the
// circle it is drawn with (the C7 mask circle in quad pixels; r 0 = the inscribed circle of the square) and the host
// mirror of its arithmetic (the fragment at pixel x, y has gl_FragCoord x + 0.5, y + 0.5; blend colour = dst * cov,
// alpha = cov: premultiplied).
struct AlphaCircle {
  float cx = 0.0f, cy = 0.0f, r = 0.0f, feather = 1.5f;
};
inline AlphaCircle HudAlphaCircle(const float mask_c[3], int32_t size, float feather) {
  AlphaCircle c;
  c.feather = std::clamp(feather, 0.25f, 16.0f);
  if (mask_c[2] > 1.0f && std::isfinite(mask_c[0]) && std::isfinite(mask_c[1]) && std::isfinite(mask_c[2])) {
    c.cx = mask_c[0];
    c.cy = mask_c[1];
    c.r = mask_c[2];
  } else {
    c.cx = c.cy = c.r = 0.5f * float(size);
  }
  return c;
}
inline float Coverage(int32_t x, int32_t y, const AlphaCircle& c) {
  const float dx = float(x) + 0.5f - c.cx, dy = float(y) + 0.5f - c.cy;
  const float d = std::sqrt(dx * dx + dy * dy);
  return std::clamp((c.r - d) / std::max(c.feather, 0.001f) + 0.5f, 0.0f, 1.0f);
}
inline void PremultiplyPixel(uint8_t rgba[4], float cov) {
  for (int i = 0; i < 3; ++i) rgba[i] = uint8_t(std::lround(float(rgba[i]) * cov));
  rgba[3] = uint8_t(std::lround(255.0f * cov));
}

// =====================================================================================================================
// HUD-HELP 1219 (only the help messages and the map stay on the HUD, ammo is on the gun; a minimap on the wrist like
// RDR1 ).
//
//  * HUD ELEMENTS (row hud_elements, sub-row of HUD MODE RDR1): ALL (today) / HELP ONLY (the default). HELP ONLY skips
//    the game's draw of the components HelpOnlyHides names (cash, ammo, weapon icon, area / street /
//    vehicle names, clock, phone message box / icons): the radar, the help box, subtitles, big messages (MISSION PASSED /
//    WASTED), mission counters / clock, the aim widgets (the VR-FIXW P.4 rule) and the cutscene / credits parts stay.
//    HUD-STARS 1220: the wanted stars stay too, laid into the minimap (quest_hud_stars.h).
//  * HELP TEXT (row help_panel): IN VIEW (inside the HUD SIZE inset) / PANEL (the default). The
//    game lays the help box out at native size (1 frame px per guest px, ~2.6x today's) into a fixed CAPTURE BOX at the
//    top of the RIGHT eye's window (the C7 recipe of the minimap); the XR thread copies the box (raw CmdCopyImage, no
//    filter, no intermediate image) into its own quad swapchain on every new game frame while the help is drawn, covers
//    the box in the right eye layer with the equally sized band below it, and shows a quad on a lazily yaw-following
//    head panel (RDR1 HEAD: 1.4 m, 20 deg dead zone, 5 / s), centred (no left shift), crop = the drawn bounds.
//    The game's help background is drawn opaque inside the box (no world pixels behind the text on the panel).
//  * SUBTITLES (row sub_panel): IN VIEW (the default: the subtitle path is not proven on a device) / PANEL (the same
//    recipe at the bottom of the right eye's window, left of the minimap box; the panel 22 deg down like RDR1's).
//  * HELP POSITION (row help_pos): UP / MIDDLE (default) / DOWN.
//  * MINIMAP (row hud_place): HUD (HEAD) / WRIST + WHEEL (the C7 HAND mode) / WRIST (the left wrist also in a vehicle).
// Costs: per new game frame while a part is drawn: one CmdCopyImage of the box (~576 x 224 px, 0.5 MB) into the quad
// image + one of the same size for the cover; the command buffers are recorded once per (ring image, quad / target
// image) and reused (SIMULTANEOUS_USE: no per-frame recording); nothing at all while no part is drawn.
// Props (XR thread, once a second): debug.gta4.vr_hud_help "w,h,scale%" box px + max scale (576,224,100) |
// vr_hud_sub "w,h,scale%" (1088,160,100) | vr_hud_help_ppd "help,sub" panel px per degree at HUD SIZE 50 (20,28) |
// vr_hud_elements 0/1 | vr_hud_help_panel 0/1 | vr_hud_sub_panel 0/1 (win over the rows).
// ---------------------------------------------------------------------------------------------------------------------
enum HudPart : int { kPartHelp = 0, kPartSub = 1, kParts = 2 };
inline const char* PartName(int part) { return part == kPartHelp ? "help" : "sub"; }

// XR thread -> game side
inline std::atomic<int> g_help_only{0};                 // HUD MODE RDR1 + HUD ELEMENTS HELP ONLY
inline std::atomic<int> g_part_on[kParts] = {};         // the part's panel is on and its box is valid
inline std::atomic<float> g_part_box[kParts][4] = {};   // normalized eye frame (y down)
inline std::atomic<float> g_part_scale[kParts] = {};    // max frame px per guest px (1280 x 720 reference)
inline std::atomic<int> g_part_frame[2] = {};           // the eye frame (ring) the box is in, px
inline std::atomic<int> g_any_part_on{0};               // one relaxed load in the vertex emitter
// game side -> XR thread
inline std::atomic<int64_t> g_part_drawn_ms[kParts] = {};  // steady ms of the last draw of the part
inline std::atomic<int64_t> g_part_run_ms[kParts] = {};    // start of the current uninterrupted run of draws
inline std::atomic<uint64_t> g_part_draws[kParts] = {}, g_part_placed[kParts] = {}, g_part_emits[kParts] = {};
inline std::atomic<uint64_t> g_part_outside[kParts] = {}, g_part_opaque[kParts] = {};
inline std::atomic<uint64_t> g_hidden_components{0};
inline std::atomic<float> g_part_last_scale[kParts] = {};

// HELP ONLY: the registered HUD component names whose draw is skipped (the 85 HUD_* names of the TU8 guest image;
// everything not listed is drawn as before).
// HUD-STARS 1220 (quest_hud_stars.h): HUD_WANTED_BACK / HUD_WANTED_FRONT are drawn again (laid into the minimap while
// the radar is in the capture box, else in view).
inline bool HelpOnlyHides(const char* name) {
  if (!name) return false;
  static const char* const kHidden[] = {"HUD_AMMO",        "HUD_AREA_NAME",        "HUD_CASH",
                                        "HUD_STREET_NAME", "HUD_VEHICLE_NAME",     "HUD_WEAPON_ICON",
                                        "HUD_TIME",        "HUD_MP_CASH",          "HUD_MP_CLOCK",
                                        "HUD_TEXT_MESSAGE_ICON", "HUD_SLEEP_MODE_ICON"};
  for (const char* h : kHidden)
    if (std::strcmp(name, h) == 0) return true;
  return std::strncmp(name, "HUD_PHONE_MESSAGE", 17) == 0;
}

// A uninterrupted run of draws (game side, per draw): a gap above kPartGapMs starts a new run.
constexpr int64_t kPartGapMs = 100;
inline void NotePartDrawn(int part, int64_t now) {
  if (part < 0 || part >= kParts) return;
  const int64_t last = g_part_drawn_ms[part].load(std::memory_order_relaxed);
  if (last <= 0 || now - last > kPartGapMs || now < last) g_part_run_ms[part].store(now, std::memory_order_relaxed);
  g_part_drawn_ms[part].store(now, std::memory_order_relaxed);
  g_part_draws[part].fetch_add(1, std::memory_order_relaxed);
}

// The drawn bounds of a part (normalized frame, 1e-4 units), in two 128 ms buckets (the union of the current and the
// previous one is read: always at least one whole game frame of emissions).
struct PartBounds {
  std::atomic<int64_t> epoch{-1};
  std::atomic<int> x0{1 << 30}, y0{1 << 30}, x1{-1}, y1{-1};
};
inline PartBounds g_part_bounds[kParts][2];
inline void AtomicMinInt(std::atomic<int>& a, int v) {
  int c = a.load(std::memory_order_relaxed);
  while (v < c && !a.compare_exchange_weak(c, v, std::memory_order_relaxed)) {
  }
}
inline void AtomicMaxInt(std::atomic<int>& a, int v) {
  int c = a.load(std::memory_order_relaxed);
  while (v > c && !a.compare_exchange_weak(c, v, std::memory_order_relaxed)) {
  }
}
// One emitted UI vertex (x, y as the emitter got them: normalized frame or render pixels) of a part's context. Only
// points inside the part's box (+2 % of the frame) count; false = outside (or no box).
inline bool NoteEmit(int part, double x, double y, double render_w, double render_h, int64_t now) {
  if (part < 0 || part >= kParts || !std::isfinite(x) || !std::isfinite(y)) return false;
  if ((x > 2.0 || y > 2.0) && render_w > 0.0 && render_h > 0.0) {  // a pixel-space emitter (Transform::Pixels)
    x /= render_w;
    y /= render_h;
  }
  const float b[4] = {g_part_box[part][0].load(std::memory_order_relaxed), g_part_box[part][1].load(std::memory_order_relaxed),
                      g_part_box[part][2].load(std::memory_order_relaxed), g_part_box[part][3].load(std::memory_order_relaxed)};
  if (!(b[2] > b[0] && b[3] > b[1]) || x < b[0] - 0.02 || x > b[2] + 0.02 || y < b[1] - 0.02 || y > b[3] + 0.02) {
    g_part_outside[part].fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  const int64_t e = now >> 7;
  PartBounds& k = g_part_bounds[part][e & 1];
  if (k.epoch.load(std::memory_order_relaxed) != e) {
    k.x0.store(1 << 30, std::memory_order_relaxed);
    k.y0.store(1 << 30, std::memory_order_relaxed);
    k.x1.store(-1, std::memory_order_relaxed);
    k.y1.store(-1, std::memory_order_relaxed);
    k.epoch.store(e, std::memory_order_relaxed);
  }
  const int ix = int(std::lround(x * 10000.0)), iy = int(std::lround(y * 10000.0));
  AtomicMinInt(k.x0, ix);
  AtomicMinInt(k.y0, iy);
  AtomicMaxInt(k.x1, ix);
  AtomicMaxInt(k.y1, iy);
  g_part_emits[part].fetch_add(1, std::memory_order_relaxed);
  return true;
}
// The union of the live buckets (normalized); invalid Box = nothing drawn recently.
inline Box ReadBounds(int part, int64_t now) {
  Box out;
  if (part < 0 || part >= kParts) return out;
  const int64_t e = now >> 7;
  int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
  for (int i = 0; i < 2; ++i) {
    const PartBounds& k = g_part_bounds[part][i];
    const int64_t ke = k.epoch.load(std::memory_order_relaxed);
    if (ke != e && ke != e - 1) continue;
    x0 = std::min(x0, k.x0.load(std::memory_order_relaxed));
    y0 = std::min(y0, k.y0.load(std::memory_order_relaxed));
    x1 = std::max(x1, k.x1.load(std::memory_order_relaxed));
    y1 = std::max(y1, k.y1.load(std::memory_order_relaxed));
  }
  if (x1 < x0 || y1 < y0) return out;
  return {float(x0) * 1e-4f, float(y0) * 1e-4f, float(x1) * 1e-4f, float(y1) * 1e-4f};
}

// ---- the capture boxes (XR thread; frame px) ----
// window: the right eye's window in the frame (quest_xr.cpp EyeWindow, normalized; invalid = the whole frame); radar:
// the C7 minimap box (normalized; invalid = none). Help: centred in the top band of the window, `margin` px below its
// top, a cover band of the same size right below it. Sub: the bottom band, left of the radar box, a cover band right
// above it. Empty = it does not fit (w < 96 or h < 32).
inline PxRect PartBoxPx(int part, uint32_t width, uint32_t height, Box window, Box radar, int want_w, int want_h,
                        int margin = 8) {
  if (!width || !height || want_w < 96 || want_h < 32) return {};
  if (!window.Valid()) window = {0.0f, 0.0f, 1.0f, 1.0f};
  const int32_t wx0 = std::clamp(int32_t(std::ceil(window.x0 * float(width))), 0, int32_t(width));
  const int32_t wx1 = std::clamp(int32_t(std::floor(window.x1 * float(width))), 0, int32_t(width));
  const int32_t wy0 = std::clamp(int32_t(std::ceil(window.y0 * float(height))), 0, int32_t(height));
  const int32_t wy1 = std::clamp(int32_t(std::floor(window.y1 * float(height))), 0, int32_t(height));
  int32_t left = wx0 + margin, right = wx1 - margin;
  if (part == kPartSub && radar.Valid()) right = std::min(right, int32_t(std::floor(radar.x0 * float(width))) - margin);
  const int32_t w = std::min<int32_t>(want_w, right - left);
  const int32_t h = std::min<int32_t>(want_h, (wy1 - wy0 - 2 * margin) / 2);
  if (w < 96 || h < 32) return {};
  const int32_t x = left + (right - left - w) / 2;
  const int32_t y = part == kPartHelp ? wy0 + margin : wy1 - margin - h;
  return {x, y, w, h};
}
// The cover's source band: the same size right below (help) / above (sub) the box; empty if it leaves the frame.
inline PxRect PartCoverBand(int part, const PxRect& box, uint32_t height) {
  if (box.w <= 0 || box.h <= 0) return {};
  const int32_t y = part == kPartHelp ? box.y + box.h : box.y - box.h;
  if (y < 0 || y + box.h > int32_t(height)) return {};
  return {box.x, y, box.w, box.h};
}
// HUD-HELP 1219: what HelpTick does with a part's box this second.
//  kBoxOff     no box (g_part_on 0: the game lays the part out IN VIEW): the row is off, the part failed (a quad
//              swapchain / command buffer error or the cap, for the session), the copy cannot run at all (G3, a ring
//              that is not the swapchain's size: HelpCopy's frame conditions), no frame yet, or the theater / no eye
//              window with no box held (the game side does not use the box in the theater anyway).
//  kBoxHold    keep the last box: the theater (pause / loading / cutscene on SCREEN) or no eye window (EyeWindow false:
//              the whole frame) would give a DIFFERENT box (x 760 / y 105 vs 624 / 8 at the Quest 3 FOVs) and every box
//              change costs a new set of cached command buffers: 2-3 pauses used to exhaust the cap, the panel then
//              stopped and the help sat uncovered at native size in the right eye's window.
//  kBoxCompute PartBoxPx from the eye window (or the whole frame while EyeWindow is off for good: no box held yet).
// `last` / `last_w` / `last_h` = the box held and the ring size it was computed for (a new ring size never holds).
enum PartBoxAction : int { kBoxOff = 0, kBoxHold = 1, kBoxCompute = 2 };
inline PartBoxAction PartBoxRule(bool want, bool failed, bool usable, uint32_t ring_w, uint32_t ring_h, bool theater,
                                 bool have_window, const PxRect& last, uint32_t last_w, uint32_t last_h) {
  if (!want || failed || !usable || !ring_w || !ring_h) return kBoxOff;
  const bool held = last.w > 0 && last.h > 0 && last_w == ring_w && last_h == ring_h;
  if (theater) return held ? kBoxHold : kBoxOff;
  if (!have_window && held) return kBoxHold;
  return kBoxCompute;
}
// The session's command-buffer budget of the help / subtitle copies: per part and box, (A) one buffer per (ring image,
// quad image) and (D) one per (ring image, colour target image); `targets` up to 6 (AppSW's two chains). Room for two
// boxes per part (a prop / ring change); the entries are never dropped, so a box that comes back finds its buffers.
constexpr int HelpCmdBudget(int ring_slots, int quad_images, int targets) {
  return 2 * kParts * (ring_slots * quad_images + ring_slots * targets);
}
inline Box PxToBox(const PxRect& r, uint32_t width, uint32_t height) {
  if (r.w <= 0 || r.h <= 0 || !width || !height) return {};
  return {float(r.x) / float(width), float(r.y) / float(height), float(r.x + r.w) / float(width),
          float(r.y + r.h) / float(height)};
}

// ---- the game side's layout into the box (normalized HUD space -> normalized frame) ----
struct PartFit {
  double sx = 1, sy = 1, ox = 0, oy = 0;
  double scale = 0;  // frame px per guest px
  bool valid = false;
};
constexpr double kGuestW = 1280.0, kGuestH = 720.0;
constexpr int kPartPadPx = 16;
// Beside the help text: the game's own background starts about 40 px left of the text at full scale.
constexpr int kHelpPadX = 48;
// Help: the text origin (ox_a, oy_a; normalized HUD space, after the retail aspect conversion) and the wrap edges
// (wrap_l .. wrap_r) as sub_821C31A8 got them from sub_82223CF8. The wrap's left edge goes to the box's left + kHelpPadX,
// the origin's y to its top + pad, at the largest scale <= max_scale that keeps the wrap width inside the box.
inline PartFit FitHelp(double ox_a, double oy_a, double wrap_l, double wrap_r, const Box& box, int frame_w, int frame_h,
                       double max_scale) {
  PartFit f;
  if (!box.Valid() || frame_w <= 0 || frame_h <= 0 || !std::isfinite(ox_a) || !std::isfinite(oy_a) ||
      !std::isfinite(wrap_l) || !std::isfinite(wrap_r) || !(max_scale > 0.05))
    return f;
  const double bw = double(box.x1 - box.x0) * frame_w;
  double wrap = (wrap_r - wrap_l) * kGuestW;
  if (!(wrap > 1.0)) wrap = 0.35 * kGuestW;
  const double s = std::clamp(std::min(max_scale, (bw - 2.0 * kHelpPadX) / wrap), 0.25, 4.0);
  f.scale = s;
  f.sx = s * kGuestW / frame_w;
  f.sy = s * kGuestH / frame_h;
  const double left = std::min(ox_a, wrap_l);
  f.ox = double(box.x0) + double(kHelpPadX) / frame_w - left * f.sx;
  f.oy = double(box.y0) + double(kPartPadPx) / frame_h - oy_a * f.sy;
  f.valid = std::isfinite(f.ox) && std::isfinite(f.oy);
  return f;
}
// Subtitles: authored centred at x 0.5, their component point's y at the box centre, wrap 0.8 of the width assumed.
inline PartFit FitSub(double point_y, const Box& box, int frame_w, int frame_h, double max_scale) {
  PartFit f;
  if (!box.Valid() || frame_w <= 0 || frame_h <= 0 || !std::isfinite(point_y) || !(max_scale > 0.05)) return f;
  const double bw = double(box.x1 - box.x0) * frame_w;
  const double s = std::clamp(std::min(max_scale, (bw - 2.0 * kPartPadPx) / (0.8 * kGuestW)), 0.25, 4.0);
  f.scale = s;
  f.sx = s * kGuestW / frame_w;
  f.sy = s * kGuestH / frame_h;
  f.ox = 0.5 * double(box.x0 + box.x1) - 0.5 * f.sx;
  f.oy = 0.5 * double(box.y0 + box.y1) - std::clamp(point_y, 0.0, 1.0) * f.sy;
  f.valid = std::isfinite(f.ox) && std::isfinite(f.oy);
  return f;
}

// ---- the XR thread's gate per part ----
// drawn_ms / run_ms: NotePartDrawn's stamps; image_run_ms: the run the quad image was copied in (0 = none).
// copy: the game drew the part within kPartCopyMs AND the run is older than the stamp -> frame latency (kPartStartMs:
// the frames copied before that still lack it); cover: the part was drawn within kPartShowMs; show: cover and the quad
// holds a copy of THIS run (a new run never shows the last message first).
constexpr int64_t kPartCopyMs = 45, kPartStartMs = 120, kPartShowMs = 400;
struct PartGate {
  bool copy = false, cover = false, show = false;
};
inline PartGate DecidePart(int64_t now, int64_t drawn_ms, int64_t run_ms, int64_t image_run_ms, bool on) {
  PartGate g;
  if (!on || drawn_ms <= 0 || run_ms <= 0) return g;
  const int64_t age = now - drawn_ms;
  if (age < 0 || age >= kPartShowMs) return g;
  g.cover = true;
  g.copy = age <= kPartCopyMs && now - run_ms >= kPartStartMs;
  g.show = g.copy || image_run_ms == run_ms;
  return g;
}

// The crop of the quad image (box-relative px) from the drawn bounds (normalized), padded by `pad` px, inside the box;
// the whole box when the bounds are unknown / outside / tiny.
inline PxRect PartCrop(const Box& bounds, const PxRect& box, uint32_t width, uint32_t height, int pad = 6) {
  const PxRect whole{0, 0, box.w, box.h};
  if (!bounds.Valid() || box.w <= 0 || box.h <= 0 || !width || !height) return whole;
  const int32_t x0 = std::max(0, int32_t(std::floor(bounds.x0 * float(width))) - pad - box.x);
  const int32_t y0 = std::max(0, int32_t(std::floor(bounds.y0 * float(height))) - pad - box.y);
  const int32_t x1 = std::min(box.w, int32_t(std::ceil(bounds.x1 * float(width))) + pad - box.x);
  const int32_t y1 = std::min(box.h, int32_t(std::ceil(bounds.y1 * float(height))) + pad - box.y);
  if (x1 - x0 < 32 || y1 - y0 < 16) return whole;
  return {x0, y0, x1 - x0, y1 - y0};
}

// ---- the panel (XR LOCAL) ----
// Subtitles 22 deg down (RDR1 subdown 20, below the radar's band of the head panel).
constexpr float kSubPitchDeg = -22.0f;
constexpr float kPanelDist = 1.40f;
// A quad facing the eye at `dist` along the followed yaw, `pitch_deg` above the eyes (RDR1 head panel's frame).
inline Pose PanelPose(V3 center, float yaw, float pitch_deg, float dist = kPanelDist) {
  Pose out;
  if (!Finite(center) || !std::isfinite(yaw) || !std::isfinite(pitch_deg)) return out;
  const float p = std::clamp(pitch_deg, -60.0f, 60.0f) * kPi / 180.0f;
  const Q base{0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
  const Q tilt{std::sin(p * 0.5f), 0.0f, 0.0f, std::cos(p * 0.5f)};
  out.q = Mul(base, tilt);
  out.p = center + Rot(out.q, {0.0f, 0.0f, -std::clamp(dist, 0.3f, 5.0f)});
  out.valid = Finite(out.p);
  return out;
}
// The quad's width (m) for `px` image pixels at `ppd` pixels per degree, `dist` away (HUD SIZE: ppd * 50 / size deg).
inline float PanelWidth(int32_t px, float ppd, float hud_size_deg = 50.0f, float dist = kPanelDist) {
  if (px <= 0 || !(ppd > 1.0f)) return 0.0f;
  const float k = std::clamp(hud_size_deg, 20.0f, 90.0f) / 50.0f;
  const float deg = std::clamp(float(px) / ppd * k, 1.0f, 100.0f);
  return 2.0f * dist * std::tan(deg * kPi / 360.0f);
}

// HELP CALIBRATION (the hints must not cover the road): the help panel's own rows HELP LEFT/RIGHT, UP/DOWN, SIZE,
// DISTANCE instead of HELP POSITION (its MIDDLE = 4 deg below the eyes, up to 29 deg wide). SIZE is in % of that old
// panel at HUD SIZE MEDIUM (up to 28.8 deg wide at 100 %) and no longer follows HUD SIZE; DISTANCE keeps the angular
// size.
constexpr int kHelpXCount = 21, kHelpXDefault = 10;
inline float HelpXDeg(int i) { return float(std::clamp(i, 0, kHelpXCount - 1) - kHelpXDefault) * 2.0f; }  // > 0 right
inline const char* const* HelpXNames() {
  static const char* const n[kHelpXCount] = {
      "20 DEG LEFT", "18 DEG LEFT", "16 DEG LEFT", "14 DEG LEFT", "12 DEG LEFT", "10 DEG LEFT", "8 DEG LEFT",
      "6 DEG LEFT", "4 DEG LEFT", "2 DEG LEFT", "CENTRE", "2 DEG RIGHT", "4 DEG RIGHT", "6 DEG RIGHT", "8 DEG RIGHT",
      "10 DEG RIGHT", "12 DEG RIGHT", "14 DEG RIGHT", "16 DEG RIGHT", "18 DEG RIGHT", "20 DEG RIGHT"};
  return n;
}
constexpr int kHelpYCount = 26, kHelpYDefault = 7;
inline float HelpYDeg(int i) { return 30.0f - 2.0f * float(std::clamp(i, 0, kHelpYCount - 1)); }  // > 0 up
inline const char* const* HelpYNames() {
  static const char* const n[kHelpYCount] = {
      "30 DEG UP", "28 DEG UP", "26 DEG UP", "24 DEG UP", "22 DEG UP", "20 DEG UP", "18 DEG UP", "16 DEG UP",
      "14 DEG UP", "12 DEG UP", "10 DEG UP", "8 DEG UP", "6 DEG UP", "4 DEG UP", "2 DEG UP", "EYE LEVEL",
      "2 DEG DOWN", "4 DEG DOWN", "6 DEG DOWN", "8 DEG DOWN", "10 DEG DOWN", "12 DEG DOWN", "14 DEG DOWN",
      "16 DEG DOWN", "18 DEG DOWN", "20 DEG DOWN"};
  return n;
}
constexpr int kHelpSizeCount = 12, kHelpSizeDefault = 2;
inline int HelpSizePct(int i) { return 40 + 10 * std::clamp(i, 0, kHelpSizeCount - 1); }
inline const char* const* HelpSizeNames() {
  static const char* const n[kHelpSizeCount] = {"40 %", "50 %", "60 %", "70 %", "80 %", "90 %", "100 %", "110 %", "120 %", "130 %", "140 %", "150 %"};
  return n;
}
constexpr int kHelpDistCount = 8, kHelpDistDefault = 3;
inline float HelpDistM(int i) {
  constexpr float m[kHelpDistCount] = {0.8f, 1.0f, 1.2f, 1.4f, 1.7f, 2.0f, 2.5f, 3.0f};
  return m[std::clamp(i, 0, kHelpDistCount - 1)];
}
inline const char* const* HelpDistNames() {
  static const char* const n[kHelpDistCount] = {"0.8 M", "1.0 M", "1.2 M", "1.4 M", "1.7 M", "2.0 M", "2.5 M", "3.0 M"};
  return n;
}
constexpr int32_t kHelpSamplePx = 576;  // the calibration sample is as wide as the widest help box (HelpTick's default)
struct HelpPlace {
  int x = kHelpXDefault, y = kHelpYDefault, size = kHelpSizeDefault, dist = kHelpDistDefault;  // row indices
};
// The help panel (and its calibration sample) for the followed yaw (> 0 = left): pose, width of `px` pixels.
inline Pose HelpPose(V3 eye, float yaw, const HelpPlace& c) {
  return PanelPose(eye, yaw - HelpXDeg(c.x) * kPi / 180.0f, HelpYDeg(c.y), HelpDistM(c.dist));
}
inline float HelpWidth(int32_t px, float ppd, const HelpPlace& c) {
  return PanelWidth(px, ppd, 0.5f * float(HelpSizePct(c.size)), HelpDistM(c.dist));
}

// MINIMAP row (hud_place): 0 HUD (the RDR1 head panel), 1 WRIST + WHEEL (C7: the wrist on foot, beside the wheel in a
// vehicle), 2 WRIST (the left wrist on foot and in a vehicle). Values outside = 0.
enum MinimapPlace : int { kPlaceHead = 0, kPlaceWristWheel = 1, kPlaceWrist = 2 };
inline int MinimapPlaceOf(int row) { return row == 1 || row == 2 ? row : 0; }
inline bool MinimapBesideWheel(int place, bool in_car) { return in_car && place == kPlaceWristWheel; }

}  // namespace quest_hud
