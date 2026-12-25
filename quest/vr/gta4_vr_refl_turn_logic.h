// WATER REFL TURN. The problem: with a turning head the water reflection moved with the head and then came back.
//
// Cause (code): the water reflection is one 320x180 planar capture of the mirrored GAME camera, and the water shader
// reads it at the water pixel's own projected screen position (iTexCoord4 of water_ps1, perturbed by the normals). The
// VR camera hook (gta4_vr_camera.cpp sub_8223C288) turns the game camera by the HMD, so the capture is made from the
// head pose of the frame that refreshed it. With WATER REFLECTION = EVERY 4TH (menu water_refl2 index 2 =
// gta4_native_water_reflection_interval 4 + gta4_quest_phase_skip_build: the game does not even build list 17 on kept
// frames) the texture is refreshed every 4th game frame, i.e. every ~110 ms at 36 fps. In between, the current frame
// samples the old capture at the CURRENT screen position: the reflection is screen-locked, it turns with the head by up
// to 3 frames' rotation (100 deg/s -> ~8 deg) and snaps back at the next refresh. RDR1 renders reflections every frame,
// so it never shows this.
//
// Fix (this file, the rule; gta4_native_hooks.cpp QuestSkipReflectionBuild, the apply): on a frame the interval would
// keep, the water list is built anyway when the rendered view (forward or up) turned more than `threshold_deg` since the
// view of the last water refresh. So the reflection is never more than threshold_deg off the head pose, and costs extra
// only while the view turns near drawn water (still or slow: the interval as before). Same picture as EVERY FRAME while
// turning (exact, no reprojection); cost bounded by EVERY FRAME's (water ~2.4 ms GPU + 445-575 draws per refresh)
// during the turn only. Std only;
//  host test quest/vr/tests/vr_refl_turn_tests.cpp (bash quest/vr/tests/run_vr_refl_turn_tests.sh).
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace gta4_vr_reflturn {

// ---- the rendered view, published by the camera hook (main thread) and read by the phase-17 builder (main thread) ----
// One writer and one reader on the same thread in practice; atomics keep a stray reader well-defined. `serial` 0 = no
// view yet (no VR screen camera: the rule stays out).
inline std::atomic<uint64_t> g_view_serial{0};
inline std::atomic<float> g_view_f[3] = {}, g_view_u[3] = {};
inline void PublishView(const float f[3], const float u[3]) {
  for (int i = 0; i < 3; ++i) {
    g_view_f[i].store(f[i], std::memory_order_relaxed);
    g_view_u[i].store(u[i], std::memory_order_relaxed);
  }
  g_view_serial.fetch_add(1, std::memory_order_release);
}
inline bool ReadView(float f[3], float u[3]) {
  if (!g_view_serial.load(std::memory_order_acquire)) return false;
  for (int i = 0; i < 3; ++i) {
    f[i] = g_view_f[i].load(std::memory_order_relaxed);
    u[i] = g_view_u[i].load(std::memory_order_relaxed);
  }
  return true;
}

// The threshold, set once per Present from the VR menu row / prop (0 = off), read by the builder.
inline std::atomic<float> g_threshold_deg{0.0f};

// Menu row WATER REFL TURN (quest_menu.cpp kMenuKey; v2, a new key so a saved v1 "water_turn" row does not pick a v2
// row): OFF / WARP / WARP + REBUILD (default) / REBUILD 1 DEG.
//   WARP: the recorder re-projects the kept capture to the frame's rotation (quest/water/water_warp_logic.h), no rebuild.
//   WARP + REBUILD: the warp, plus the v1 rebuild only beyond 10 deg since the capture (a turn that far shows the clamped
//   edge of the warped capture; at 150 deg/s a kept frame is ~4 deg, so this fires only on fast flicks).
//   REBUILD 1 DEG: v1 (exact, ~5 ms while turning).
constexpr const char* kMenuKey = "water_turn2";
constexpr int kRowDefault = 2;
inline float ThresholdFromRow(int row) {
  static constexpr float k[4] = {0.0f, 0.0f, 10.0f, 1.0f};
  return k[std::clamp(row, 0, 3)];
}
inline bool WarpFromRow(int row) {
  static constexpr bool k[4] = {false, true, true, false};
  return k[std::clamp(row, 0, 3)];
}
// debug.gta4.water_refl_turn <deg> wins when set (0 = off); garbage / negative = off, capped at 45.
inline float ThresholdFromProp(bool have, float value, float menu_value) {
  if (!have) return menu_value;
  if (!std::isfinite(value) || value <= 0.0f) return 0.0f;
  return std::min(value, 45.0f);
}

inline float AngleDeg(const float a[3], const float b[3]) {
  const double la = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]);
  const double lb = std::sqrt(double(b[0]) * b[0] + double(b[1]) * b[1] + double(b[2]) * b[2]);
  if (!(la > 1e-6) || !(lb > 1e-6)) return 180.0f;  // (NaN too): unknown = turned
  const double c = std::clamp((double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2]) / (la * lb), -1.0, 1.0);
  return float(std::acos(c) * (180.0 / 3.14159265358979323846));
}

enum Why : uint32_t { kCadence = 0, kTurn, kKeep, kNoView, kOff, kWhyCount };
inline const char* WhyName(uint32_t w) {
  static const char* const k[kWhyCount] = {"cadence", "turn", "keep", "noview", "off"};
  return w < kWhyCount ? k[w] : "?";
}

struct State {
  bool have = false;      // the view of the last water refresh is known
  float f[3] = {}, u[3] = {};
  float last_angle = 0.0f;  // the turn at the last decision (diagnostics)
};

// One decision per water-list build. cadence_keep: the interval's verdict (true = keep the previous reflection).
// Returns true when the list is NOT built (the previous reflection stays).
inline bool Keep(State& s, bool cadence_keep, float threshold_deg, bool view_valid, const float f[3], const float u[3],
                 Why* why) {
  const auto store = [&] {
    for (int i = 0; i < 3; ++i) {
      s.f[i] = f[i];
      s.u[i] = u[i];
    }
    s.have = true;
  };
  s.last_angle = 0.0f;
  if (!cadence_keep) {  // a refresh by the interval: this view is the capture's
    if (view_valid) store();
    else s.have = false;
    *why = kCadence;
    return false;
  }
  if (!(threshold_deg > 0.0f)) {
    *why = kOff;
    return true;
  }
  if (!view_valid || !s.have) {
    *why = kNoView;
    return true;
  }
  const float a = std::max(AngleDeg(f, s.f), AngleDeg(u, s.u));
  s.last_angle = a;
  if (a > threshold_deg) {
    store();
    *why = kTurn;
    return false;
  }
  *why = kKeep;
  return true;
}

}  // namespace gta4_vr_reflturn
