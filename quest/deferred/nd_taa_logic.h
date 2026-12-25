// TAA: the pure part of the per-eye TAA - a port of an earlier port TAA v1 (CPU side
// third_party/rexglue-sdk/src/graphics/vulkan/ command_processor.cpp RecordTaa / ViewTransform /
// TaaSettings, shaders taa_resolve.comp and taa_sharpen.comp). Standalone (std only): included by
// quest/deferred/nd_taa.inc inside rex::graphics::gta4_native and by the host test
// quest/deferred/tests/nd_taa_tests.cpp.
//
// WHAT IS VERBATIM (the earlier port -> here): the view transform (ViewTransform: m = R_hist R_cur^T, t = R_hist (pos_cur -
// pos_hist + baseline right_cur), in double), the reset rules and their order (RecordTaa: no history -> 1, age >
// max_age -> 2, tangents / shear changed > 1 % -> 3, moved > max_speed * age -> 4, turned > max_turn -> 5, mode -> 6,
// debug reset -> 7), the push constants (ray, hist_proj, m, tune, inverse depth, near / test distances), the cvar
// defaults (clip 1.25 sigma, n max 10 still / 5 moving at 6 px, near 1.6 m without a camera hint, depth test 60 m, max
// age 4, max turn 25 deg, max speed 2.5 m per frame of age, sharpen 0.5), the near-field hint in decimetres (the earlier port
// vr_camera.h: on foot 8, motorbike 20, car 25) and the debug bits (1 reset every frame, 2 pure TAA, 4 raw history).
//
// WHAT IS GLUE (GTA IV):
//   * camera: RAGE's view inverse rows (right, up, back, position; row-major float[16], grcViewport+0x140 of the
//     SceneToGBuffer phase as quest_xr binds it to the present - the AppSW P2 record - or as EnvironmentalDataV2
//     carries it; NdTaaPickCamera) -> the earlier port's 12-float camera (rows right, up, back, position);
//   * frustum and inverse depth from the frame's RAGE projection (row-major, row vector: clip = v P, P23 = -1):
//     tanH = 1 / P00, tanV = 1 / P11, shear = P20 (the earlier port 'projection[2]'); the depth buffer holds d = clip z / w =
//     -P22 + P32 / D, so 1 / D = (d + P22) / P32 (inv_depth_a = 1 / P32, inv_depth_b = P22 / P32). the earlier port's buffer was
//     reversed Z (1 / D = a d + b with a > 0, nearest = max d); here a has the projection's sign, so the shader takes
//     the nearest of the cross as the MAX OF 1 / D (the same tap for the earlier port's a > 0: a monotone map);
//   * per eye: the two eyes are both real (no hybrid / T2): eye e's camera is the frame camera moved e * ipd along its
//     own right vector (the stereo layer's right eye, stereo_tape.cpp UpdateRightMatrix: c15 += c12 * ipd) with the
//     frame's ipd; each eye has its own history (layer e of the history images) and its own reset state;
//   * history ping-pong: two slots of 2-layer images (layer = eye), one slot written per processed frame, the other
//     read (NdTaaSlots); the earlier port's spare-of-3 rule is not needed (the eyes never share a slot index for read and write);
//   * the processed rectangle: the union of the two eyes' windows (the blit back into the eye image is mirrored onto
//     the twin with the same region); a whole-eye frame (every 32nd) keeps the last windowed union (no reset); a
//     changed union (eye margin, FOV) resets (reason 6, mode). Inside the union each eye runs the full T1 only in its
//     OWN window (push win_min / win_max, NdTaaEyeWindow): the rest of the union (the other eye's side, ~20 % of the
//     eye; never shown for this eye) takes the shader's cheap path - display = the scene, history n = 0, history depth
//     0 - so the mirrored blit copies back exactly the scene there.
//
// PHASE 2 (not wired; RDR1 TAA FULL, native/src/vr/TaaJitter.h): the Halton(2,3) jitter sequence and its application to
// a RAGE row-vector projection / to the stereo eye block's clip matrix, so the host test can pin the math before
// anybody wires it. v1 has no jitter: the XR layer, AppSW (P2 depth / motion vectors) and the reprojection see exactly
// today's matrices.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

// ---- modes, bits ---------------------------------------------------------------------------------------------------
inline constexpr uint32_t kNdTaaOff = 0;      // gta4_quest_taa 0: today's path (no Vulkan object, no barrier)
inline constexpr uint32_t kNdTaaOn = 1;       // 1: T1 (the earlier port taa_resolve.comp) on both eyes before the HUD ("FULL")
inline constexpr uint32_t kNdTaaSharp = 2;    // 2: 1 + SH (the earlier port taa_sharpen.comp, display only, not fed back)
inline constexpr uint32_t kNdTaaLite = 3;     // 3: RDR1 TAA LITE (nd_taa_lite.comp; the section "TAA LITE" below)
inline constexpr uint32_t kNdTaaLite2 = 4;    // 4: TAA LITE2 (RDR1 LITE math as a fragment pass on the FULL-direct
                                              //    skeleton; nd_taa_lite2_logic.h)
inline constexpr uint32_t kNdTaaModeMax = 4;
inline bool NdTaaIsLite(uint32_t mode) { return mode == kNdTaaLite; }
inline bool NdTaaIsLite2(uint32_t mode) { return mode == kNdTaaLite2; }
// The resource / history family of a mode: 0 off, 1 the earlier port T1 (modes 1 / 2: RGBA16F history + display), 2 LITE,
// 3 LITE2 (its own 2-layer RGBA8 history + apply image: a switch to / from any other family resets the history).
inline constexpr uint32_t kNdTaaFamilies = 4;
inline uint32_t NdTaaFamily(uint32_t mode) {
  return mode == kNdTaaOff ? 0u : NdTaaIsLite(mode) ? 2u : NdTaaIsLite2(mode) ? 3u : mode <= kNdTaaSharp ? 1u : 0u;
}
// nd_taa_resolve.comp flags (the earlier port taa_resolve.comp values; 2 / 4 were the earlier port's HUD-mask bits: no HUD mask here, 2 now
// means "the display alpha carries the blend factor for SH", else the scene's alpha is kept).
inline constexpr uint32_t kNdTaaFlagReset = 1;
inline constexpr uint32_t kNdTaaFlagAlphaBlend = 2;
inline constexpr uint32_t kNdTaaFlagPure = 8;
inline constexpr uint32_t kNdTaaFlagRawHistory = 16;
inline constexpr uint32_t kNdTaaFlagCurScene = 32;
// gta4_quest_taa_debug bits (taa_debug).
inline constexpr uint32_t kNdTaaDebugReset = 1;
inline constexpr uint32_t kNdTaaDebugPure = 2;
inline constexpr uint32_t kNdTaaDebugRawHistory = 4;
// Reset reasons (the earlier port TaaStats::reset order) and this port's extra refusals (frames without TAA). src (GTA IV
// glue, appended so the log's positions 0..7 keep their meaning): the history was written with the camera of another
// source (NdTaaSourceReset).
enum : uint32_t {
  kNdTaaResetNone = 0, kNdTaaResetHist, kNdTaaResetAge, kNdTaaResetProj, kNdTaaResetJump, kNdTaaResetTurn,
  kNdTaaResetMode, kNdTaaResetDebug, kNdTaaResetSrc, kNdTaaResetCount
};
inline constexpr const char* kNdTaaResetNames[kNdTaaResetCount] = {"none", "hist", "age",  "proj", "jump",
                                                                   "turn", "mode", "debug", "src"};
inline constexpr double kNdTaaDegreesToRadians = 3.14159265358979323846 / 180.0;
// Near-field hints (decimetres; the earlier port native/vr_camera.h 1249-1252: on foot 0.8 m, motorbike 2.0 m, car 2.5 m).
inline constexpr uint32_t kNdTaaNearFootDm = 8, kNdTaaNearBikeDm = 20, kNdTaaNearCarDm = 25;
// the VR camera hook sends RDR1's 1.0 m on foot AND in a vehicle (native/src/vr/TaaPass.cpp:222 nearMetres,
// debug.rdrvr.vr.taa.near 100) and 0.1 m in a parked / slow car (quest/vr/gta4_vr_taa_hint_logic.h); the earlier port values
// above stay as the record of the first port. A hint of 0 is NOT "no near field": it is the cvar gta4_quest_taa_near_m
// (1.6 m) - theater, the game's own camera.
inline constexpr uint32_t kNdTaaNearRdrDm = 10, kNdTaaNearParkedDm = 1;

// ---- tuning (the earlier port cvars and defaults) --------------------------------------------------------------------------------
struct NdTaaTune {
  float clip = 1.25f;          // taa_clip
  float nmax_still = 10.0f;    // taa_nmax_still
  float nmax_moving = 5.0f;    // taa_nmax_moving
  double motion_px = 6.0;      // taa_motion_px
  float near_m = 1.6f;         // taa_near_m (no camera hint)
  double depth_test_m = 60.0;  // taa_depth_test_m
  int32_t max_age = 4;         // taa_max_age
  double max_turn_deg = 25.0;  // taa_max_turn_deg
  double max_speed = 2.5;      // taa_max_speed (m per frame of age)
  float sharpen = 0.5f;        // taa_sharpen
};

// ---- the earlier port helpers (verbatim) ---------------------------------------------------------------------------------------
inline bool NdTaaValidTan(float t) { return std::isfinite(t) && t > 0.05f && t < 20.0f; }
inline float NdTaaRelativeDifference(float a, float b) { return std::abs(a - b) / std::max(std::abs(b), 1e-6f); }
// Near-field distance (m): the camera hook's hint (decimetres), else the cvar; 0 = no near field.
inline float NdTaaNearMetres(uint32_t hint_dm, float cvar_m) {
  return hint_dm ? 0.1f * float(hint_dm) : std::max(cvar_m, 0.0f);
}
// The shader's near-field threshold: 1 / distance, or "nothing is nearer".
inline float NdTaaNearInverse(float near_m) { return near_m > 0.0f ? 1.0f / near_m : 1e30f; }
inline bool NdTaaDistanceAllowed(double distance2, uint64_t age, double max_speed) {
  const double max_distance = std::max(max_speed, 0.0) * double(age);
  return distance2 <= max_distance * max_distance;
}
inline bool NdTaaTurnAllowed(double cos_angle, double max_turn_deg) {
  return cos_angle >= std::cos(max_turn_deg * kNdTaaDegreesToRadians);
}

// A camera: rows right, up, back, position (the earlier port's 12 floats).
struct NdTaaCam {
  float c[12] = {};
};
// Why a view inverse is refused (the "taa cam detail" line; camera fix).
enum : uint32_t { kNdTaaViOk = 0, kNdTaaViNonFinite, kNdTaaViNotUnit, kNdTaaViNotOrtho, kNdTaaViCount };
inline constexpr const char* kNdTaaViNames[kNdTaaViCount] = {"ok", "nonfinite", "notunit", "notortho"};
// RAGE view inverse (row-major 4x4: rows right, up, back, position) -> camera. Refused: not finite, a row not unit (2 %
// on the squared length), or two rows not orthogonal (|dot| >= 0.02, ~1.1 deg) - i.e. anything but a rotation. NO
// normalisation: on device the rows are unit (quest_xr::FrameCamera pairs the scene camera's right / up rows with the
// committed head basis at a score > 1.9999 of 2 for every frame, "pose pairs N matched / 0 unmatched"; the VR camera
// hook writes an orthonormal basis and RAGE builds the view inverse from it), so a scaled or sheared matrix is not the
// scene camera (a screen / ortho viewport, garbage) and is refused, never "repaired".
inline uint32_t NdTaaCheckViewInverse(const float vi[16], NdTaaCam* out) {
  NdTaaCam cam;
  for (int r = 0; r < 4; ++r)
    for (int k = 0; k < 3; ++k) cam.c[r * 3 + k] = vi[r * 4 + k];
  for (float v : cam.c)
    if (!std::isfinite(v)) return kNdTaaViNonFinite;
  for (int r = 0; r < 3; ++r) {  // unit rows
    const float* a = cam.c + r * 3;
    const float n = a[0] * a[0] + a[1] * a[1] + a[2] * a[2];
    if (!(std::abs(n - 1.0f) < 0.02f)) return kNdTaaViNotUnit;
  }
  for (int r = 0; r < 3; ++r)  // orthogonal rows
    for (int s = r + 1; s < 3; ++s) {
      const float* a = cam.c + r * 3;
      const float* b = cam.c + s * 3;
      if (!(std::abs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) < 0.02f)) return kNdTaaViNotOrtho;
    }
  *out = cam;
  return kNdTaaViOk;
}
inline bool NdTaaCameraFromViewInverse(const float vi[16], NdTaaCam* out) {
  return NdTaaCheckViewInverse(vi, out) == kNdTaaViOk;
}

// A view (camera rows right, up, back, position; the eye baseline metres along right) -> a history view (history
// camera rows): rotation m and translation t (m) of view space points, in double (positions ~1e3 m); distance2 = the
// squared distance between the two positions, cos_angle = the rotation's. (the earlier port ViewTransform, verbatim.)
inline void NdTaaViewTransform(const float* camera, const float* history_camera, float baseline, double m[3][3],
                               double t[3], double& distance2, double& cos_angle) {
  double offset[3];
  for (uint32_t i = 0; i < 3; ++i) {
    offset[i] = double(camera[9 + i]) - double(history_camera[9 + i]) + double(baseline) * double(camera[i]);
  }
  distance2 = 0.0;
  for (uint32_t i = 0; i < 3; ++i) {
    distance2 += offset[i] * offset[i];
    t[i] = 0.0;
    for (uint32_t j = 0; j < 3; ++j) {
      t[i] += double(history_camera[i * 3 + j]) * offset[j];
      m[i][j] = 0.0;
      for (uint32_t k = 0; k < 3; ++k) {
        m[i][j] += double(history_camera[i * 3 + k]) * double(camera[j * 3 + k]);
      }
    }
  }
  cos_angle = 0.5 * (m[0][0] + m[1][1] + m[2][2] - 1.0);
}
// GTA IV glue, per eye: eye e of the stereo layer is the frame camera moved e * ipd along its own right vector (the
// right eye: c15 += c12 * ipd); the current eye's shift is the earlier port's `baseline`, the history eye's shift (its own frame's
// ipd) is subtracted the same way - in double, so a 6 cm shift is not rounded at float positions of ~1e3 m.
// (baseline_hist = 0: exactly NdTaaViewTransform.)
inline void NdTaaEyeViewTransform(const float* camera, float baseline, const float* history_camera,
                                  float baseline_hist, double m[3][3], double t[3], double& distance2,
                                  double& cos_angle) {
  double offset[3];
  for (uint32_t i = 0; i < 3; ++i) {
    offset[i] = double(camera[9 + i]) - double(history_camera[9 + i]) + double(baseline) * double(camera[i]) -
                double(baseline_hist) * double(history_camera[i]);
  }
  distance2 = 0.0;
  for (uint32_t i = 0; i < 3; ++i) {
    distance2 += offset[i] * offset[i];
    t[i] = 0.0;
    for (uint32_t j = 0; j < 3; ++j) {
      t[i] += double(history_camera[i * 3 + j]) * offset[j];
      m[i][j] = 0.0;
      for (uint32_t k = 0; k < 3; ++k) {
        m[i][j] += double(history_camera[i * 3 + k]) * double(camera[j * 3 + k]);
      }
    }
  }
  cos_angle = 0.5 * (m[0][0] + m[1][1] + m[2][2] - 1.0);
}

// The frame's frustum and inverse-depth mapping from a RAGE projection (row-major, row vector, P23 = -1).
struct NdTaaFrustum {
  float tan_h = 0.0f, tan_v = 0.0f, shear = 0.0f;
  float inv_depth_a = 0.0f, inv_depth_b = 0.0f;  // 1 / D = a * d + b (d = the depth buffer value)
};
// Why a projection is refused (the "taa cam detail" line). form: not RAGE's row-vector perspective (P03 / P13 / P33 not
// 0 or P23 not -1: an orthographic screen viewport has P23 = 0, P33 = 1); scale: P00 / P11 not > 0.05; vshear: |P21| >=
// 0.01 (the earlier port refuses it); depth: P32 = 0 (no depth mapping: seen once per launch on device at the first scene frames,
// P22 = P23 = -1, P32 = -0, "appsw p2 proj"); limits: the earlier port's tangent / shear limits or a non-finite mapping.
enum : uint32_t {
  kNdTaaPOk = 0, kNdTaaPNonFinite, kNdTaaPForm, kNdTaaPScale, kNdTaaPVShear, kNdTaaPDepth, kNdTaaPLimits, kNdTaaPCount
};
inline constexpr const char* kNdTaaPNames[kNdTaaPCount] = {"ok", "nonfinite", "form", "scale",
                                                           "vshear", "depth", "limits"};
inline uint32_t NdTaaCheckProjection(const float p[16], NdTaaFrustum* out) {
  for (int i = 0; i < 16; ++i)
    if (!std::isfinite(p[i])) return kNdTaaPNonFinite;
  if (std::abs(p[3]) > 1e-3f || std::abs(p[7]) > 1e-3f || std::abs(p[15]) > 1e-3f || std::abs(p[11] + 1.0f) > 1e-3f)
    return kNdTaaPForm;
  if (!(p[0] > 0.05f) || !(p[5] > 0.05f)) return kNdTaaPScale;
  if (!(std::abs(p[9]) < 0.01f)) return kNdTaaPVShear;
  if (!(std::abs(p[14]) > 1e-9f)) return kNdTaaPDepth;
  NdTaaFrustum f;
  f.tan_h = 1.0f / p[0];
  f.tan_v = 1.0f / p[5];
  f.shear = p[8];
  f.inv_depth_a = 1.0f / p[14];
  f.inv_depth_b = p[10] / p[14];
  if (!NdTaaValidTan(f.tan_h) || !NdTaaValidTan(f.tan_v) || !std::isfinite(f.shear) || !(std::abs(f.shear) < 0.9f) ||
      !std::isfinite(f.inv_depth_a) || !std::isfinite(f.inv_depth_b))
    return kNdTaaPLimits;
  *out = f;
  return kNdTaaPOk;
}
// False (reason 3, proj): not a perspective projection of that form, a vertical shear (the earlier port refuses |P21| >= 0.01), or
// the earlier port's own tangent / shear limits.
inline bool NdTaaFrustumFromProjection(const float p[16], NdTaaFrustum* out) {
  return NdTaaCheckProjection(p, out) == kNdTaaPOk;
}

// ---- the frame's camera: sources and refusal sub-reasons (camera fix) ----
// Sources, in the auto order: xr = the camera quest_xr bound to this frame's present id (FrameCamera's view inverse
// grcViewport+0x140 of the SceneToGBuffer phase, through the F1 camera FIFO - the record AppSW P2 uses - and the scene
// projection +0x1C0 of FrameProjection); comp = the composite command's EnvironmentalDataV2; frame = the recorded
// frame's EnvironmentalDataV2 (the present's).
enum : uint32_t { kNdTaaSrcXr = 0, kNdTaaSrcComp, kNdTaaSrcFrame, kNdTaaSrcCount };
inline constexpr const char* kNdTaaSrcNames[kNdTaaSrcCount] = {"xr", "comp", "frame"};
// gta4_quest_taa_cam_src: 0 auto (xr, then comp, then frame), 1 xr only, 2 env only (comp, then frame).
inline constexpr uint32_t kNdTaaCamSrcAuto = 0, kNdTaaCamSrcXr = 1, kNdTaaCamSrcEnv = 2;
// A source's outcome = the frame's camera refusal sub-reason (refused[cam_none / cam_fields / cam_vi / cam_proj]):
// none: the source does not exist this frame (no env pointer; no quest_xr record for the present id); fields: it exists
// but lacks the view inverse or the projection (env valid_fields without kViewInverseMatrix | kProjectionMatrix; an xr
// record whose camera / projection call did not land); vi: the view inverse is not a rotation (NdTaaCheckViewInverse);
// proj: the projection is refused (NdTaaCheckProjection).
enum : uint32_t { kNdTaaCamOk = 0, kNdTaaCamNone, kNdTaaCamFields, kNdTaaCamVi, kNdTaaCamProj, kNdTaaCamCount };
inline constexpr const char* kNdTaaCamNames[kNdTaaCamCount] = {"ok", "none", "fields", "vi", "proj"};
struct NdTaaCamInput {
  bool present = false;           // the source exists this frame
  bool has_vi = false, has_p = false;
  const float* vi = nullptr;      // row-major 4x4 (valid when has_vi)
  const float* p = nullptr;       // row-major 4x4 (valid when has_p)
};
struct NdTaaCamResult {
  uint32_t why = kNdTaaCamNone;   // kNdTaaCam*
  uint32_t detail = 0;            // kNdTaaVi* (why vi) / kNdTaaP* (why proj)
  NdTaaCam cam;
  NdTaaFrustum f;
};
inline NdTaaCamResult NdTaaEvalCamera(const NdTaaCamInput& in) {
  NdTaaCamResult r;
  if (!in.present) return r;
  if (!in.has_vi || !in.has_p || !in.vi || !in.p) {
    r.why = kNdTaaCamFields;
    return r;
  }
  r.detail = NdTaaCheckViewInverse(in.vi, &r.cam);
  if (r.detail != kNdTaaViOk) {
    r.why = kNdTaaCamVi;
    return r;
  }
  r.detail = NdTaaCheckProjection(in.p, &r.f);
  r.why = r.detail == kNdTaaPOk ? kNdTaaCamOk : kNdTaaCamProj;
  return r;
}
// The frame's camera under gta4_quest_taa_cam_src `mode` (r: every source evaluated): kNdTaaCamOk with *used = the first
// allowed source that passed, else the refusal sub-reason of the first allowed source that exists (none: no allowed
// source exists). A source that exists but fails is never skipped silently: the reason says why.
inline uint32_t NdTaaPickCamera(uint32_t mode, const NdTaaCamResult r[kNdTaaSrcCount], uint32_t* used) {
  const bool allowed[kNdTaaSrcCount] = {mode != kNdTaaCamSrcEnv, mode != kNdTaaCamSrcXr, mode != kNdTaaCamSrcXr};
  *used = kNdTaaSrcCount;
  for (uint32_t s = 0; s < kNdTaaSrcCount; ++s)
    if (allowed[s] && r[s].why == kNdTaaCamOk) {
      *used = s;
      return kNdTaaCamOk;
    }
  for (uint32_t s = 0; s < kNdTaaSrcCount; ++s)
    if (allowed[s] && r[s].why != kNdTaaCamNone) return r[s].why;
  return kNdTaaCamNone;
}

// ---- per-eye history view and the reset rules (the earlier port TaaView / RecordTaa) --------------------------------------
struct NdTaaView {
  bool valid = false;
  uint64_t frame = 0;  // the processed frame counter when this view's history was written
  NdTaaCam cam;        // the FRAME camera of the history (the left eye)
  float baseline = 0;  // this eye's shift along the camera's right vector in that frame (eye * the frame's ipd)
  float tan_h = 0.0f, tan_v = 0.0f, shear = 0.0f;
  uint32_t slot = 0;   // the history slot holding it
  uint32_t src = kNdTaaSrcCount;  // the camera source (kNdTaaSrc*) of that frame (NdTaaSourceReset)
};
// The reset reason of eye view `view` for a frame `frame` with frame camera `cam`, this eye's shift `baseline` (eye *
// ipd) and frustum `f` (0: the history is used; m / t then map the current eye view into the history eye view). debug:
// gta4_quest_taa_debug.
inline uint32_t NdTaaResetReason(const NdTaaView& view, uint64_t frame, const NdTaaCam& cam, float baseline,
                                 const NdTaaFrustum& f, const NdTaaTune& tune, uint32_t debug, double m[3][3],
                                 double t[3]) {
  uint32_t reason = kNdTaaResetNone;
  for (int i = 0; i < 3; ++i) {
    t[i] = 0.0;
    for (int j = 0; j < 3; ++j) m[i][j] = 0.0;
  }
  const uint64_t age = frame - view.frame;
  if (!view.valid) {
    reason = kNdTaaResetHist;
  } else if (age > uint64_t(std::max(tune.max_age, 0))) {
    reason = kNdTaaResetAge;
  } else if (NdTaaRelativeDifference(view.tan_h, f.tan_h) > 0.01f || NdTaaRelativeDifference(view.tan_v, f.tan_v) > 0.01f ||
             std::abs(view.shear - f.shear) > 0.01f) {
    reason = kNdTaaResetProj;
  } else {
    double distance2, cos_angle;
    NdTaaEyeViewTransform(cam.c, baseline, view.cam.c, view.baseline, m, t, distance2, cos_angle);
    if (!NdTaaDistanceAllowed(distance2, age, tune.max_speed)) {
      reason = kNdTaaResetJump;
    } else if (!NdTaaTurnAllowed(cos_angle, tune.max_turn_deg)) {
      reason = kNdTaaResetTurn;
    }
  }
  if (debug & kNdTaaDebugReset) reason = kNdTaaResetDebug;
  return reason;
}
// GTA IV glue (camera fix): in auto mode the camera source can change between frames (xr misses a present - FIFO empty,
// an ambiguous frame - while the composite's env passes, and back). The sources are not the same camera: the xr record
// is the SceneToGBuffer viewport of THIS present; the env view inverse is whatever kCurrentViewportGlobal held at the
// composite (nothing shows it carries the same eye shift or frame binding). A few cm or one frame of difference is far
// below the jump / turn limits and would smear silently, so a history written with another source is never reprojected:
// reason src (after hist - an invalid view stays hist - before age / proj / jump / turn; the debug reset still wins).
// `reason` = NdTaaResetReason's, `src` = this frame's NdTaaPickCamera `used`.
inline uint32_t NdTaaSourceReset(const NdTaaView& view, uint32_t src, uint32_t reason) {
  if (!view.valid || reason == kNdTaaResetDebug) return reason;
  return view.src != src ? kNdTaaResetSrc : reason;
}

// ---- push constants of nd_taa_resolve.comp (the earlier port TaaResolveConstants; max_count -> origin) ------------------------
struct NdTaaResolvePush {
  float ray[4];        // pixel centre (x, y) -> current view tangents (ray.x * x + ray.y, ray.z * y + ray.w)
  float hist_proj[4];  // history view tangents (u, v) -> history pixel (.x * u + .y, .z * v + .w)
  float m[12];         // current view -> history view: rotation rows (xyz), translation in m (w)
  float tune[4];       // clip gamma, n max still, n max moving, 1 / motion px
  float inv_depth_a;   // 1 / view depth (1/m) = a * depth buffer value + b
  float inv_depth_b;
  uint32_t size;        // width | height << 16 (the eye image)
  uint32_t depth_size;  // depth image width | height << 16
  uint32_t flags;
  uint32_t origin;      // the processed rectangle's top-left x | y << 16 (dispatch offset)
  float w_near;         // 1 / near-field distance (1/m)
  float w_test;         // 1 / disocclusion test distance (1/m), 0 = off
  // GTA IV: this eye's own window inside the processed rectangle (x | y << 16; min inclusive, max exclusive);
  // outside it the shader's cheap path (display = scene, history n = 0). NdTaaBuildPush: the whole image.
  uint32_t win_min;
  uint32_t win_max;
};
// 136 bytes: above the guaranteed 128 (Adreno 740 maxPushConstantsSize = 256; TaaInit refuses a device whose
// limit is smaller).
static_assert(sizeof(NdTaaResolvePush) == 136, "nd_taa_resolve.comp push block");
struct NdTaaSharpenPush {
  uint32_t size;    // width | height << 16
  float amount;     // 0.5 = light
  uint32_t origin;  // x | y << 16
  uint32_t pad;
};
static_assert(sizeof(NdTaaSharpenPush) == 16, "nd_taa_sharpen.comp push block");

inline uint32_t NdTaaPack(uint32_t x, uint32_t y) { return (x & 0xFFFFu) | (y << 16); }

// the earlier port RecordTaa's constants block, verbatim (reason != 0: hist_proj / m stay zero, the shader does not read them).
inline NdTaaResolvePush NdTaaBuildPush(uint32_t reason, const NdTaaFrustum& f, const NdTaaView& view,
                                       const double m[3][3], const double t[3], const NdTaaTune& tune, uint32_t width,
                                       uint32_t height, uint32_t depth_width, uint32_t depth_height, uint32_t flags,
                                       uint32_t origin_x, uint32_t origin_y, float near_m) {
  NdTaaResolvePush c{};
  const float w = float(width), h = float(height);
  c.ray[0] = 2.0f * f.tan_h / w;
  c.ray[1] = (f.shear - 1.0f) * f.tan_h;
  c.ray[2] = -2.0f * f.tan_v / h;
  c.ray[3] = f.tan_v;
  if (!reason) {
    c.hist_proj[0] = 0.5f * w / view.tan_h;
    c.hist_proj[1] = 0.5f * w * (1.0f - view.shear);
    c.hist_proj[2] = -0.5f * h / view.tan_v;
    c.hist_proj[3] = 0.5f * h;
    for (uint32_t i = 0; i < 3; ++i) {
      for (uint32_t j = 0; j < 3; ++j) c.m[i * 4 + j] = float(m[i][j]);
      c.m[i * 4 + 3] = float(t[i]);
    }
  }
  c.tune[0] = std::max(tune.clip, 0.0f);
  c.tune[1] = std::max(tune.nmax_still, 1.0f);
  c.tune[2] = std::max(tune.nmax_moving, 1.0f);
  c.tune[3] = tune.motion_px > 0.0 ? float(1.0 / tune.motion_px) : 0.0f;
  c.inv_depth_a = f.inv_depth_a;
  c.inv_depth_b = f.inv_depth_b;
  c.size = NdTaaPack(width, height);
  c.depth_size = NdTaaPack(depth_width, depth_height);
  c.flags = (reason ? kNdTaaFlagReset : 0u) | flags;
  c.origin = NdTaaPack(origin_x, origin_y);
  c.w_near = NdTaaNearInverse(near_m);
  c.w_test = tune.depth_test_m > 0.0 ? float(1.0 / tune.depth_test_m) : 0.0f;
  c.win_min = 0;
  c.win_max = NdTaaPack(width, height);  // the whole image: no cheap path (NdTaaSetWindow narrows it)
  return c;
}

// ---- CPU model of the shader's reprojection (host test; taa_resolve.comp lines "dir / v / pz / hp") -------------------
// Pixel centre (px + 0.5, py + 0.5) with inverse depth w_c -> history pixel position (false: behind the history camera).
inline bool NdTaaReproject(const NdTaaResolvePush& c, float px, float py, float w_c, float* hx, float* hy) {
  const float dir[3] = {c.ray[0] * (px + 0.5f) + c.ray[1], c.ray[2] * (py + 0.5f) + c.ray[3], -1.0f};
  float v[3];
  for (int i = 0; i < 3; ++i)
    v[i] = c.m[i * 4 + 0] * dir[0] + c.m[i * 4 + 1] * dir[1] + c.m[i * 4 + 2] * dir[2] + c.m[i * 4 + 3] * w_c;
  const float pz = -v[2];
  if (!(pz > 1e-6f)) return false;
  *hx = c.hist_proj[0] * (v[0] / pz) + c.hist_proj[1];
  *hy = c.hist_proj[2] * (v[1] / pz) + c.hist_proj[3];
  return true;
}
// The shader's inverse depth of a depth buffer value (max(a d + b, 0)).
inline float NdTaaInverseDepth(const NdTaaResolvePush& c, float d) { return std::max(c.inv_depth_a * d + c.inv_depth_b, 0.0f); }

// ---- history slots (ping-pong of 2-layer images) -------------------------------------------------------------------
// One slot is written per processed frame (both eyes, their layers), the other one is the history read: the slot the
// previous processed frame wrote. A view whose slot is not `read` has no usable history (it was written before the
// last processed frame: invalidated by the age rule anyway; the slot check makes it explicit).
struct NdTaaSlots {
  uint32_t last_out = 1;  // the slot written by the last processed frame (initially 1: the first frame writes 0)
  uint32_t Out() const { return last_out ^ 1u; }
  uint32_t Read() const { return last_out; }
  void Advance() { last_out ^= 1u; }
};
inline bool NdTaaViewReadable(const NdTaaView& v, const NdTaaSlots& s) { return v.valid && v.slot == s.Read(); }

// ---- the processed rectangle --------------------------------------------------------------------------------------
struct NdTaaRect {
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Empty() const { return x1 <= x0 || y1 <= y0; }
  bool operator==(const NdTaaRect& o) const { return x0 == o.x0 && y0 == o.y0 && x1 == o.x1 && y1 == o.y1; }
  bool operator!=(const NdTaaRect& o) const { return !(*this == o); }
};
inline NdTaaRect NdTaaUnion(const NdTaaRect& a, const NdTaaRect& b) {
  if (a.Empty()) return b;
  if (b.Empty()) return a;
  return {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
}
inline NdTaaRect NdTaaClamp(const NdTaaRect& a, uint32_t w, uint32_t h) {
  NdTaaRect r{std::clamp(a.x0, 0, int32_t(w)), std::clamp(a.y0, 0, int32_t(h)), std::clamp(a.x1, 0, int32_t(w)),
              std::clamp(a.y1, 0, int32_t(h))};
  return r;
}
// This frame's rectangle: the union of the eye windows on windowed frames (remembered); on whole-eye frames (or when
// no window is known) the last windowed union, else the whole image. *changed: differs from the last processed one.
struct NdTaaArea {
  NdTaaRect last_window{};  // the last windowed union (empty: none yet)
  NdTaaRect last{};         // the last processed rectangle
  NdTaaRect Pick(bool windowed, const NdTaaRect& left, const NdTaaRect& right, uint32_t w, uint32_t h, bool* changed) {
    NdTaaRect r;
    if (windowed) {
      r = NdTaaClamp(NdTaaUnion(left, right), w, h);
      if (!r.Empty()) last_window = r;
    }
    if (r.Empty()) r = last_window.Empty() ? NdTaaRect{0, 0, int32_t(w), int32_t(h)} : NdTaaClamp(last_window, w, h);
    if (r.Empty()) r = NdTaaRect{0, 0, int32_t(w), int32_t(h)};
    *changed = !last.Empty() && r != last;
    last = r;
    return r;
  }
  // The flat screen (NdTaaFlat): the whole image is shown, so the whole image is resolved. last_window is kept: the
  // first windowed frame after the screen finds its union again.
  NdTaaRect PickWhole(uint32_t w, uint32_t h, bool* changed) {
    const NdTaaRect r{0, 0, int32_t(w), int32_t(h)};
    *changed = !last.Empty() && r != last;
    last = r;
    return r;
  }
};

// TAA on the flat screen (gta4_quest_taa_2d, the VR menu row TAA IN 2D): while the game picture is shown on the theater
// screen the whole frame is in view at once, so an area of 70 % leaves a visible border. `want` = the row asks for WIDE,
// `flat` = the theater shows whole frames (quest_xr::FlatScreen), `composite` = the frame has a final composite, that is
// a game picture (the pause menu and the loading screens have none). The latch closes on the first flat game picture and
// opens when the screen goes away; pages without a composite keep it, so the pause menu opened from VR never moves TAA to
// another family and back. Step: true when the latch changed (the histories are then reset).
struct NdTaaFlat {
  bool on = false;
  bool Step(bool want, bool flat, bool composite) {
    const bool next = want && flat && (on || composite);
    const bool edge = next != on;
    on = next;
    return edge;
  }
};
// The TAA switch of the frame: a set debug.gta4.taa wins over everything, then the flat screen (LITE2, WIDE), then the
// VR row's value.
inline uint32_t NdTaaFlatMode(uint32_t vr_mode, int prop_mode, bool flat_on, uint32_t flat_mode) {
  return prop_mode >= 0 ? uint32_t(prop_mode) : flat_on ? flat_mode : vr_mode;
}

// This eye's own window inside the processed rectangle `rect`: on a windowed frame the eye's window (eye_area)
// clipped to rect (empty: every pixel of rect takes the cheap path); on a whole-eye frame (or mono) rect itself.
inline NdTaaRect NdTaaEyeWindow(bool windowed, const NdTaaRect& eye_area, const NdTaaRect& rect) {
  if (!windowed) return rect;
  NdTaaRect r{std::max(eye_area.x0, rect.x0), std::max(eye_area.y0, rect.y0), std::min(eye_area.x1, rect.x1),
              std::min(eye_area.y1, rect.y1)};
  if (r.Empty()) r = NdTaaRect{rect.x0, rect.y0, rect.x0, rect.y0};
  return r;
}
inline void NdTaaSetWindow(NdTaaResolvePush* c, const NdTaaRect& window) {
  c->win_min = NdTaaPack(uint32_t(std::max(window.x0, 0)), uint32_t(std::max(window.y0, 0)));
  c->win_max = NdTaaPack(uint32_t(std::max(window.x1, 0)), uint32_t(std::max(window.y1, 0)));
}
// CPU model of the shader's test: pixel (x, y) runs the full T1 (else the cheap path).
inline bool NdTaaFullPath(const NdTaaResolvePush& c, int32_t x, int32_t y) {
  const int32_t x0 = int32_t(c.win_min & 0xFFFFu), y0 = int32_t(c.win_min >> 16);
  const int32_t x1 = int32_t(c.win_max & 0xFFFFu), y1 = int32_t(c.win_max >> 16);
  return x >= x0 && y >= y0 && x < x1 && y < y1;
}

// ---- GPU time trip (GPU hang safety: a HANG guard, not a budget) ---------------------------------------
// History: the first rule was "one frame > 20 ms or 3 in a row > 5 ms -> off for the launch". On the headset it tripped
// 0.17 s after "taa: resources 1440x1488", i.e. on the first measured frames of two full-eye T1 dispatches - then every
// 5 s line "frames=166 active=0 refused[]": TaaFrameStart returned on `tripped` BEFORE any counter (and the tail
// "tripped=1" of the line was cut by taa_ab.sh's 260 columns). 5 ms is a cost (the ship gate is 1 ms); it is not a hang
// (D3 T: 2.6 s per frame). Now:
//   * hard: ONE sample > kNdTaaTripHardNs (20 ms) -> off for the launch (never re-armed: a hang candidate);
//   * slow: kNdTaaTripSlowRun (3) samples in a row > Limit() -> off, re-armed when TAA is switched off and on again
//     (the menu / setprop / an A/B arm: Arm()). Limit() (a fixed 12 ms was a budget with little margin - the steady
//     cost is >= 5-6.3 ms with BOOST, ~1.4x that on battery 492 MHz / thermal throttling, plus compositor pre-emption
//     inside the timed interval) = max(slow_ns, kNdTaaTripMedMul (3) x the median of the last kNdTaaTripMedWindow (32)
//     post-warm-up samples), capped at kNdTaaTripHardNs (from kNdTaaTripMedMin (8) samples on; before that slow_ns
//     alone). slow_ns = gta4_quest_taa_trip_ms, default 16 ms (above a whole 72 Hz frame). So the pass's own steady
//     cost never trips it at any clock (3 x median); a step to a cost far above its own recent past does. A median >=
//     6.67 ms puts the limit at the hard limit: the slow rule is then off (the hard rule catches > 20). The limit is
//     checked BEFORE the sample joins the median (a slow run does not raise its own bar);
//   * warm-up: the first kNdTaaTripWarmup samples after Arm() (new history images, first dispatches) count for the
//     hard rule only and do not enter the median;
//   * samples > kNdTaaOverBudgetNs (5 ms, the old slow limit) are only counted (over5 in the 5 s line).
inline constexpr uint64_t kNdTaaTripHardNs = 20000000ull;
inline constexpr uint64_t kNdTaaTripSlowNsDefault = 16000000ull;
inline constexpr uint32_t kNdTaaTripSlowRun = 3;
inline constexpr uint32_t kNdTaaTripWarmup = 4;
inline constexpr uint32_t kNdTaaTripMedMul = 3;
inline constexpr uint32_t kNdTaaTripMedWindow = 32;
inline constexpr uint32_t kNdTaaTripMedMin = 8;
inline constexpr uint64_t kNdTaaOverBudgetNs = 5000000ull;
enum : uint32_t { kNdTaaTripNone = 0, kNdTaaTripHard, kNdTaaTripSlow };
inline constexpr const char* kNdTaaTripNames[3] = {"none", "hard", "slow"};
struct NdTaaTrip {
  uint64_t slow_ns = kNdTaaTripSlowNsDefault;  // the slow floor (gta4_quest_taa_trip_ms)
  uint32_t warmup = kNdTaaTripWarmup;          // samples after Arm() exempt from the slow rule and the median
  uint32_t med_mul = kNdTaaTripMedMul;         // 0 = a fixed limit (slow_ns; the tests' negative controls)
  uint32_t slow = 0;                           // slow samples in a row
  uint32_t samples = 0;                        // samples since Arm()
  bool tripped = false;
  uint32_t kind = kNdTaaTripNone;  // why it tripped (kNdTaaTrip*)
  uint64_t trip_ns = 0;            // the sample that tripped it
  uint64_t trip_limit_ns = 0;      // Limit() when it tripped
  uint32_t rearms = 0;
  std::array<uint64_t, kNdTaaTripMedWindow> ring{};  // post-warm-up samples (the running median)
  uint32_t ring_n = 0, ring_pos = 0;
  uint64_t median_ns = 0;  // the median of ring (0 until kNdTaaTripMedMin samples)
  // The slow limit for the next sample.
  uint64_t Limit() const {
    uint64_t l = slow_ns;
    if (med_mul && ring_n >= kNdTaaTripMedMin) l = std::max(l, uint64_t(med_mul) * median_ns);
    return std::min(l, kNdTaaTripHardNs);
  }
  // True when this sample trips it (once per arming).
  bool Note(uint64_t ns) {
    if (tripped) return false;
    const bool warm = samples >= warmup;
    ++samples;
    const uint64_t limit = Limit();
    slow = warm && ns > limit ? slow + 1 : 0;
    if (warm) {  // the median, after the check
      ring[ring_pos] = ns;
      ring_pos = (ring_pos + 1) % kNdTaaTripMedWindow;
      if (ring_n < kNdTaaTripMedWindow) ++ring_n;
      std::array<uint64_t, kNdTaaTripMedWindow> v = ring;
      std::nth_element(v.begin(), v.begin() + ring_n / 2, v.begin() + ring_n);
      median_ns = ring_n >= kNdTaaTripMedMin ? v[ring_n / 2] : 0;
    }
    if (ns > kNdTaaTripHardNs) {
      kind = kNdTaaTripHard;
    } else if (slow >= kNdTaaTripSlowRun) {
      kind = kNdTaaTripSlow;
    } else {
      return false;
    }
    tripped = true;
    trip_ns = ns;
    trip_limit_ns = kind == kNdTaaTripHard ? kNdTaaTripHardNs : limit;
    return true;
  }
  // TAA switched on (off -> on): a new warm-up and median; a slow trip is re-armed (true), a hard trip stays for the
  // launch.
  bool Arm() {
    samples = 0;
    slow = 0;
    ring_n = ring_pos = 0;
    median_ns = 0;
    if (!tripped || kind == kNdTaaTripHard) return false;
    tripped = false;
    kind = kNdTaaTripNone;
    trip_ns = trip_limit_ns = 0;
    ++rearms;
    return true;
  }
};

// ---- the FULL guard without a per-launch latch ---------------
// NdTaaTrip above latches FULL off for the launch on ONE sample > 20 ms - the warm-up included - and the menu's OFF -> ON
// does not re-arm it (audit guard_repro.cpp: "trip=1 kind=1; OFF/ON rearmed=0 still_tripped=1"); the menu keeps showing
// FULL while the game runs with no AA. gta4_quest_taa_full_trip 0 selects this guard instead (1 = NdTaaTrip, the
// default until proven on the headset). It keeps the hang / device-fault protection and stops treating a completed but
// expensive pass as a hang:
//   * hang (the GPU-hang safety for the launch, NdTaaTrip's hard latch kept): ONE sample above hang_ns (kHangNs, 1 s;
//     the D3 T hang was 2.6 s per frame) = state hang: FULL off for the launch - Arm() (TAA off -> on, an A/B arm's
//     taa 0 -> 1) does NOT clear it, so a hung pass runs at most the 2 frames in flight per launch;
//   * hard (NdTaaDirectTrip's rule): ONE sample above hard_ns (gta4_quest_taa_full_hard_ms, default 100 ms, 20 .. 200;
//     every sample, exempt or not - the hang guard has no hole). A hard trip is recoverable like a slow one; fault_hard
//     (3) hard trips within kFaultWindowNs (120 s) are a device fault: FULL off until TAA is switched off and on again
//     (state fault). The hard trips' times survive Arm(): after an OFF -> ON a device that keeps hard-tripping faults
//     again on its first further hard trip in the window (not after 3 more);
//   * slow: kRun counted samples IN A ROW above Limit() = max(slow_ns (gta4_quest_taa_trip_ms, 16 ms), min(kMedMul x
//     the running median of the last kMedWindow counted samples (from kMedMin samples on), limit_cap_ns (33 ms))),
//     capped at hard_ns; the limit is checked before the sample joins the median, and the run's samples DO join it (a
//     pass whose steady cost moved up teaches the median: it stops tripping after a few cool-offs instead of
//     thrashing) - but never past limit_cap_ns: a pass steadily dearer than ~a whole 36 fps frame keeps tripping;
//   * exempt (neither in the slow rule nor in the median; they break a run): the first warm samples after Arm(), after
//     an automatic re-arm, after new history images (resource creation), and after a gap - a TAA frame without the
//     FULL record before it (loading, menus, refusals, LITE) or more than kGapNs of wall clock since the last FULL
//     record on top of the last completed FULL sample (pause, focus loss, Guardian; a frame interval that the pass
//     itself makes long is not a gap). RecordFrame decides it when the frame is recorded;
//   * after a trip FULL is off (refused[tripped]) for cool_ns x kCoolMul[level] (gta4_quest_taa_full_cool_s, default
//     5 s; the level climbs 5 -> 5 -> 30 -> 120 s while trips come within kCleanNs (120 s) of the last automatic
//     re-arm, and drops back to 5 s after kCleanNs of clean running), then Poll() re-arms it (the caller resets both
//     eyes' history) - at most rearm_max (3) automatic re-arms in any kRearmWindowNs (60 s): above the cap it waits
//     (state parked) until the oldest re-arm leaves the window. A permanently slow device therefore runs FULL for a
//     few frames every two minutes at most and cannot thrash;
//   * Arm() (TAA switched off and on: the menu, setprop, an A/B arm): the run state, the fault, the cool-off level, the
//     re-arm window and the median cleared; the hard trips' times and a hang are kept.
// States: run (FULL may run), cool (tripped, waiting for the cool-off), parked (cool-off over, the re-arm cap reached),
// fault (fault_hard hard trips in kFaultWindowNs: only Arm() brings FULL back), hang (a > 1 s sample: off for the
// launch).
enum : uint32_t { kNdTaaFgRun = 0, kNdTaaFgCool, kNdTaaFgParked, kNdTaaFgFault, kNdTaaFgHang, kNdTaaFgStates };
// The kind of a FULL sample for Note (exact variants, nd_taa_full_v_logic.h NdTaaFullSampleKind): counted; exempt
// (the warm-up / a gap / new images: no slow count, the run restarts); skip (an O-FULL frame: neither counted nor a
// restart of the run, so the counted samples on both sides of it stay one run). Every kind meets the hard limit.
enum : uint8_t { kNdTaaFgSampleCounted = 0, kNdTaaFgSampleExempt = 1, kNdTaaFgSampleSkip = 2 };
inline constexpr const char* kNdTaaFgNames[kNdTaaFgStates] = {"run", "cool", "parked", "fault", "hang"};
struct NdTaaFullGuard {
  static constexpr uint64_t kHardNsDefault = 100000000ull;  // 100 ms in one frame (the hang limit)
  static constexpr double kHardMsMin = 20.0, kHardMsMax = 200.0;  // the gta4_quest_taa_full_hard_ms clamp
  static constexpr uint64_t kHangNs = 1000000000ull;        // 1 s in one frame: a GPU hang, off for the launch
  static constexpr uint64_t kLimitCapNs = 33000000ull;      // the learned slow limit's ceiling (~2 x 16.7 ms)
  static constexpr uint64_t kCoolNsDefault = 5000000000ull;  // 5 s off after a trip
  static constexpr uint32_t kCoolLevels = 4;
  static constexpr uint32_t kCoolMul[kCoolLevels] = {1, 1, 6, 24};  // 5 / 5 / 30 / 120 s at the default
  static constexpr uint64_t kCleanNs = 120000000000ull;  // a trip later than this after the last re-arm: level 0
  static constexpr uint64_t kRearmWindowNs = 60000000000ull;  // the re-arm cap's window
  static constexpr uint32_t kRearmMaxDefault = 3;
  static constexpr uint32_t kRearmRing = 8;  // (rearm_max <= kRearmRing)
  static constexpr uint32_t kFaultHard = 3;  // hard trips in kFaultWindowNs = a device fault
  static constexpr uint64_t kFaultWindowNs = 120000000000ull;
  static constexpr uint32_t kHardRing = 8;  // (fault_hard <= kHardRing)
  static constexpr uint32_t kRun = 3;
  static constexpr uint32_t kWarmDefault = 8;
  static constexpr uint32_t kMedMul = 3, kMedWindow = 32, kMedMin = 8;
  static constexpr uint64_t kGapNs = 250000000ull;  // wall clock between two FULL records (beyond the pass) = a gap
  // configuration (the caller sets hard_ns / slow_ns / cool_ns from the cvars every frame; the tests' mutants set the rest)
  uint64_t hard_ns = kHardNsDefault;
  uint64_t slow_ns = kNdTaaTripSlowNsDefault;
  uint64_t cool_ns = kCoolNsDefault;
  uint64_t hang_ns = kHangNs;
  uint64_t limit_cap_ns = kLimitCapNs;
  uint32_t rearm_max = kRearmMaxDefault;
  uint32_t warm_after = kWarmDefault;  // exempt samples after an arming / new images / a gap
  uint32_t fault_hard = kFaultHard;
  uint32_t cool_levels = kCoolLevels;  // (1 = no escalation: the tests' mutant)
  uint64_t fault_window_ns = kFaultWindowNs;  // (the tests' mutant "since Arm()": a huge window)
  bool gap_allows_pass = true;  // the gap rule adds the last sample to kGapNs (false: the tests' mutant)
  // state
  uint32_t state = kNdTaaFgRun;
  uint32_t kind = kNdTaaTripNone;  // the last trip's kind (kNdTaaTripHard / kNdTaaTripSlow)
  uint64_t trip_ns = 0, trip_limit_ns = 0, trip_at_ns = 0;  // the last trip: its sample, its limit, when
  uint64_t resume_at_ns = 0;  // cool / parked: when Poll() may re-arm
  uint32_t cool_level = 0;    // kCoolMul index of the current / last cool-off
  uint64_t last_rearm_ns = 0;  // the last automatic re-arm (0: none since Arm())
  uint32_t slow = 0;          // counted samples in a row above Limit()
  uint64_t run_ns[kRun] = {};
  uint64_t hard_at[kHardRing] = {};       // the last hard trips (wall clock; kept across Arm())
  uint32_t hard_n = 0, hard_pos = 0;
  uint32_t trips_hard = 0, trips_slow = 0;  // since the launch
  uint32_t hangs = 0;                       // hang trips (0 or 1: the state is final)
  uint32_t rearms = 0;                      // automatic re-arms since the launch
  uint32_t arms = 0;                        // Arm() calls (switch-ons) since the launch
  uint64_t rearm_at[kRearmRing] = {};       // the last automatic re-arms (wall clock)
  uint32_t rearm_n = 0, rearm_pos = 0;
  uint64_t exempt = 0, counted = 0, ignored = 0;  // samples (the 5 s line; reset by the caller)
  // the warm-up (record side)
  uint32_t warm = kWarmDefault;
  bool seen = false;
  uint64_t last_frame = 0, last_ns = 0;
  uint64_t last_sample_ns = 0;  // the last completed FULL sample (the gap rule's allowance for the pass itself)
  // the running median of counted samples
  uint64_t ring[kMedWindow] = {};
  uint32_t ring_n = 0, ring_pos = 0;
  uint64_t median_ns = 0;

  bool Blocked() const { return state != kNdTaaFgRun; }
  uint64_t Limit() const {
    uint64_t l = slow_ns;
    if (ring_n >= kMedMin) l = std::max(l, std::min(uint64_t(kMedMul) * median_ns, limit_cap_ns));
    return std::min(l, hard_ns);
  }
  // A FULL frame is recorded (`frame`: TAA's frame counter, advanced on every TAA frame start; `now_ns`: a monotonic
  // clock; `fresh`: this record creates / clears the history images): true = its sample is exempt from the slow rule.
  bool RecordFrame(uint64_t frame, uint64_t now_ns, bool fresh) {
    if (fresh || (seen && (frame != last_frame + 1 || now_ns - last_ns > kGapNs + (gap_allows_pass ? last_sample_ns : 0)))) warm = warm_after;
    seen = true;
    last_frame = frame;
    last_ns = now_ns;
    if (!warm) return false;
    --warm;
    return true;
  }
  // Re-arms in the cap's window at now_ns.
  uint32_t RearmsInWindow(uint64_t now_ns) const {
    uint32_t n = 0;
    for (uint32_t i = 0; i < rearm_n; ++i)
      if (now_ns - rearm_at[i] < kRearmWindowNs) ++n;
    return n;
  }
  // Hard trips in the fault window at now_ns.
  uint32_t HardInWindow(uint64_t now_ns) const {
    uint32_t n = 0;
    for (uint32_t i = 0; i < hard_n; ++i)
      if (now_ns - hard_at[i] < fault_window_ns) ++n;
    return n;
  }
  // A completed FULL sample: true when it trips the guard (FULL off from the next frame start). Samples that complete
  // while FULL is off (recorded before the trip) are ignored. `skip` (an O-FULL sample, kNdTaaFgSampleSkip): only the
  // hard limit and the hang rule apply; it is counted as exempt in the 5 s line but leaves the slow run as it was.
  bool Note(uint64_t ns, bool is_exempt, uint64_t now_ns, bool skip = false) {
    last_sample_ns = ns;
    if (Blocked()) {
      ++ignored;
      return false;
    }
    bool trip = false;
    uint64_t limit = hard_ns;
    if (ns > hard_ns) {
      trip = true;
      kind = kNdTaaTripHard;
      ++trips_hard;
      hard_at[hard_pos] = now_ns;
      hard_pos = (hard_pos + 1) % kHardRing;
      if (hard_n < kHardRing) ++hard_n;
    } else if (is_exempt) {
      ++exempt;
      slow = 0;
      return false;
    } else if (skip) {
      ++exempt;
      return false;
    } else {
      ++counted;
      limit = Limit();  // (before the sample joins the median: a run never raises its own bar)
      if (ns > limit) {
        run_ns[slow % kRun] = ns;
        if (++slow >= kRun) {
          trip = true;
          kind = kNdTaaTripSlow;
          ++trips_slow;
        }
      } else {
        slow = 0;
      }
      ring[ring_pos] = ns;
      ring_pos = (ring_pos + 1) % kMedWindow;
      if (ring_n < kMedWindow) ++ring_n;
      uint64_t v[kMedWindow];
      std::copy(ring, ring + ring_n, v);
      std::nth_element(v, v + ring_n / 2, v + ring_n);
      median_ns = ring_n >= kMedMin ? v[ring_n / 2] : 0;
    }
    if (!trip) return false;
    trip_ns = ns;
    trip_limit_ns = limit;
    trip_at_ns = now_ns;
    slow = 0;
    if (ns > hang_ns) {
      state = kNdTaaFgHang;
      ++hangs;
      resume_at_ns = 0;
    } else if (kind == kNdTaaTripHard && HardInWindow(now_ns) >= std::min(fault_hard, kHardRing)) {
      state = kNdTaaFgFault;
      resume_at_ns = 0;
    } else {
      const uint32_t top = std::clamp(cool_levels, 1u, kCoolLevels) - 1u;
      cool_level = last_rearm_ns && now_ns - last_rearm_ns < kCleanNs ? std::min(cool_level + 1u, top) : 0u;
      state = kNdTaaFgCool;
      resume_at_ns = now_ns + cool_ns * kCoolMul[cool_level];
    }
    return true;
  }
  // The frame start: true when FULL was re-armed now (cool-off over, under the cap) - the caller resets the history.
  bool Poll(uint64_t now_ns) {
    if (state == kNdTaaFgRun || state == kNdTaaFgFault || state == kNdTaaFgHang) return false;
    if (now_ns < resume_at_ns) return false;
    const uint32_t cap = std::min(rearm_max, kRearmRing);
    if (RearmsInWindow(now_ns) >= cap) {  // the cap: wait until the oldest re-arm in the window leaves it
      uint64_t oldest = now_ns;
      for (uint32_t i = 0; i < rearm_n; ++i)
        if (now_ns - rearm_at[i] < kRearmWindowNs) oldest = std::min(oldest, rearm_at[i]);
      state = kNdTaaFgParked;
      resume_at_ns = oldest + kRearmWindowNs;
      return false;
    }
    rearm_at[rearm_pos] = now_ns;
    rearm_pos = (rearm_pos + 1) % kRearmRing;
    if (rearm_n < kRearmRing) ++rearm_n;
    ++rearms;
    last_rearm_ns = now_ns;
    state = kNdTaaFgRun;
    slow = 0;
    warm = warm_after;  // (the median is kept: a pass whose cost moved up keeps teaching it)
    return true;
  }
  // TAA switched on (off -> on): a new guard - the fault, the cool-off level, the cap's window and the median cleared.
  // A hang stays for the launch; the hard trips' times stay (the fault window spans switch-ons).
  void Arm() {
    ++arms;
    if (state == kNdTaaFgHang) return;
    state = kNdTaaFgRun;
    kind = kNdTaaTripNone;
    trip_ns = trip_limit_ns = trip_at_ns = resume_at_ns = 0;
    cool_level = 0;
    last_rearm_ns = 0;
    slow = 0;
    rearm_n = rearm_pos = 0;
    warm = warm_after;
    seen = false;
    last_sample_ns = 0;
    ring_n = ring_pos = 0;
    median_ns = 0;
  }
  // Seconds until Poll() may re-arm (0 when running; -1 in fault / hang: never by itself).
  double LeftS(uint64_t now_ns) const {
    if (state == kNdTaaFgRun) return 0.0;
    if (state == kNdTaaFgFault || state == kNdTaaFgHang) return -1.0;
    return now_ns >= resume_at_ns ? 0.0 : double(resume_at_ns - now_ns) * 1e-9;
  }
};
// Whether this frame's TAA is blocked by a guard (refused[tripped]). legacy (gta4_quest_taa_full_trip 1, today): the
// NdTaaTrip latch, whatever the mode (a FULL trip also stops a later LITE, as today). The guard: only the FULL family
// (modes 1 / 2) - LITE has no trip (fix) and never feeds this guard.
inline bool NdTaaGuardBlocks(bool legacy, bool legacy_tripped, uint32_t mode, bool guard_blocked) {
  if (legacy) return legacy_tripped;
  return NdTaaFamily(mode) == 1 && guard_blocked;
}
// The 5 s line's tripped= column (kNdTaaTripNone prints "0"): the refusing guard's kind; otherwise, under the guard,
// the kind of a trip that happened anywhere in the window (window_kind, latched by the caller and cleared per line) - a
// trip and its automatic re-arm between two lines must not read as a clean window (quest/tools/m35/taa_gate.py).
inline uint32_t NdTaaTrippedKind(bool blocked, bool legacy, uint32_t legacy_kind, uint32_t guard_kind,
                                 uint32_t window_kind) {
  if (blocked) return legacy ? legacy_kind : guard_kind;
  return legacy ? uint32_t(kNdTaaTripNone) : window_kind;
}
// The frame start's guard step (nd_taa.inc TaaFrameStart, gta4_quest_taa_full_trip 0 only): Arm() on TAA off -> on
// (mode_prev 0) or when the guard is just selected (legacy_prev: 1 -> 0); then, for the FULL family, Poll() - an
// automatic re-arm (rearmed) resets both eyes' history (NdTaaFullHistoryReset).
struct NdTaaFullGuardStep {
  bool armed = false;        // Arm() ran this frame
  bool selected = false;     // ... because the guard was just selected
  bool was_blocked = false;  // the guard was blocked before that Arm()
  bool rearmed = false;      // Poll() re-armed FULL after a cool-off
};
inline NdTaaFullGuardStep NdTaaFullGuardFrameStart(NdTaaFullGuard& g, uint32_t mode, uint32_t mode_prev, bool legacy_prev,
                                                   uint64_t now_ns) {
  NdTaaFullGuardStep r;
  if ((mode && !mode_prev) || legacy_prev) {
    r.armed = true;
    r.selected = legacy_prev;
    r.was_blocked = g.Blocked();
    g.Arm();
  }
  if (NdTaaFamily(mode) == 1) r.rearmed = g.Poll(now_ns);
  return r;
}

// ---- FULL counters and cost-ceiling arms -------------------------------------------
// The FULL resolve has a SECOND module, nd_taa_resolve.comp compiled with -DND_TAA_FULL_DIAG
// (shaders/nd_taa_full_diag_spv.h), whose specialization constants select the counters and the ceiling arms. The default
// pipeline keeps today's module (nd_taa_spv.h kNdTaaResolveCsSpv, the same SPIR-V word for word:
// build_taa_full_diag_shaders.sh checks it), so with the stats rate 0 and no ceiling bit nothing differs. A frame that
// runs the diag module (counters, a ceiling, the control) runs the same source through another pipeline: its bitwise
// equality with the default module is NOT verified (no oracle yet; roadmap step 4).
//   * counters (gta4_quest_taa_full_stats N: every N-th processed FULL frame; 0 = never, default): the LITE lite_stats
//     words (kNdTaaSt*) per eye, in this eye's own window (processed / inside (history tap taken) / clipped / near /
//     b > 0 / b >= 0.9 / n_new16 / cheap) -> the 5 s line's full_stats[L .. | R ..];
//   * CEILING arms (gta4_quest_taa_full_ceil bits; DIAGNOSTICS that price an exact technique - the picture is WRONG in
//     them, never a mode): 1 = no display store and no display -> target blit (prices an apply pass / a direct write:
//     the screen shows TAA off), 2 = no history-depth plane read / write (prices R16F / gather variants of that plane:
//     the disocclusion test is off). The third ceiling, history reset every frame, already exists: gta4_quest_taa_debug
//     1 (prices the history branch; the picture = TAA off). Each arm shows in the 5 s line (full_diag[...]) and in its
//     own "taa: CEILING ARM .. ACTIVE" line every 5 s; a change of these bits resets both eyes' history;
//   * the CONTROL arm (bit 4; alone): the diag module with every constant false - FULL's picture, the blit kept - to
//     price the module switch itself (run one control-vs-default pair before the ceiling laps; subtract it if it is
//     not noise).
//   * the DIRECT net-ceiling arm (bit 8): bit 1's arm (no display store, no blit) PLUS a store of the resolved colour,
//     converted as the blit would (the display texel as RGBA16F holds it -> unorm8), into a scratch R8G8B8A8_UNORM
//     image of the eye size owned by the diag module (2 layers = one per eye, STORAGE only, never presented, created
//     lazily, freed with the module). The picture is as WRONG as in bit 1's arm (TAA off on screen); arm "bit 8" minus
//     arm "bit 1" = the price of writing the eye-sized RGBA8 result directly. Refused (today's path, blit included;
//     counted full_direct[refused=..]) when the scratch image cannot be created or its size does not match the eye.
inline constexpr uint32_t kNdTaaFullCeilNoDisplay = 1;
inline constexpr uint32_t kNdTaaFullCeilNoHistDepth = 2;
inline constexpr uint32_t kNdTaaFullCeilControl = 4;
inline constexpr uint32_t kNdTaaFullCeilDirect = 8;  // (implies bit 1's arm: no display, no blit)
inline constexpr uint32_t kNdTaaFullCeilPicture =
    kNdTaaFullCeilNoDisplay | kNdTaaFullCeilNoHistDepth | kNdTaaFullCeilDirect;  // (wrong picture)
inline constexpr uint32_t kNdTaaFullCeilMax = 15;
inline constexpr uint32_t kNdTaaFullSpecStats = 0, kNdTaaFullSpecNoDisplay = 1, kNdTaaFullSpecNoHistDepth = 2,
                          kNdTaaFullSpecDirect = 3;
inline constexpr uint32_t kNdTaaFullDiagBinding = 7;  // the stats words (binding 0..6 = the default module's)
inline constexpr uint32_t kNdTaaFullZwBinding = 8;      // the zero-weight census words (kNdTaaZw*)
inline constexpr uint32_t kNdTaaFullDirectBinding = 9;  // the DIRECT arm's scratch (rgba8; a 1x1 dummy otherwise)
inline constexpr uint32_t kNdTaaFullDiagBindings = 10;
inline constexpr uint32_t kNdTaaFullDiagControl = 16;  // the variant of the control arm (every constant false)
inline constexpr uint32_t kNdTaaFullDiagVariants = 17;
// The diag pipeline of a frame: bit 0 stats, bit 1 no display, bit 2 no history depth, bit 3 direct (the
// specialization constants in that order; direct implies no display); kNdTaaFullDiagControl = the control arm alone.
// 0 = the default pipeline (today's module).
inline uint32_t NdTaaFullDiagVariant(bool stats, uint32_t ceil) {
  const bool direct = (ceil & kNdTaaFullCeilDirect) != 0;
  const uint32_t v = (stats ? 1u : 0u) | ((ceil & kNdTaaFullCeilNoDisplay) || direct ? 2u : 0u) |
                     ((ceil & kNdTaaFullCeilNoHistDepth) ? 4u : 0u) | (direct ? 8u : 0u);
  return v == 0 && (ceil & kNdTaaFullCeilControl) ? kNdTaaFullDiagControl : v;
}
// A variant's specialization constants (bit n = constant n).
inline uint32_t NdTaaFullDiagSpec(uint32_t variant) { return variant == kNdTaaFullDiagControl ? 0u : variant & 15u; }
// The ceiling bits a variant runs (for its log line; the direct arm reports bit 8 alone - it implies bit 1).
inline uint32_t NdTaaFullDiagCeil(uint32_t variant) {
  if (variant == kNdTaaFullDiagControl) return kNdTaaFullCeilControl;
  if (variant & 8u) return kNdTaaFullCeilDirect | ((variant & 4u) ? kNdTaaFullCeilNoHistDepth : 0u);
  return ((variant & 2u) ? kNdTaaFullCeilNoDisplay : 0u) | ((variant & 4u) ? kNdTaaFullCeilNoHistDepth : 0u);
}
// Whether the variant stores into the DIRECT arm's scratch image (it needs the scratch, else it is refused).
inline bool NdTaaFullDiagDirect(uint32_t variant) { return (NdTaaFullDiagSpec(variant) & 8u) != 0; }
// Whether the host skips the display -> target blit (and its layout changes) this frame: only when the diag module that
// does not write the display really runs (a refused diag pipeline falls back to today's path, blit included).
inline bool NdTaaFullSkipBlit(uint32_t variant) { return (NdTaaFullDiagSpec(variant) & 2u) != 0; }
inline const char* NdTaaFullCeilName(uint32_t ceil) {
  static constexpr const char* kNames[16] = {
      "none",          "nodisp",          "nohd",           "nodisp+nohd",
      "ctl",           "nodisp+ctl",      "nohd+ctl",       "nodisp+nohd+ctl",
      "direct",        "nodisp+direct",   "nohd+direct",    "nodisp+nohd+direct",
      "ctl+direct",    "nodisp+ctl+direct", "nohd+ctl+direct", "nodisp+nohd+ctl+direct"};
  return kNames[ceil & kNdTaaFullCeilMax];
}
// The DIRECT arm's scratch: refused unless created at the eye's size (a size change would need the in-flight slot's
// image: never replaced mid-launch - the render size is fixed per launch).
enum : uint32_t { kNdTaaDirectOk = 0, kNdTaaDirectNoImage, kNdTaaDirectSize, kNdTaaDirectWhys };
inline constexpr const char* kNdTaaDirectWhyNames[kNdTaaDirectWhys] = {"ok", "image", "size"};
inline uint32_t NdTaaFullDirectGate(bool created, uint32_t img_w, uint32_t img_h, uint32_t eye_w, uint32_t eye_h) {
  if (!created) return kNdTaaDirectNoImage;
  if (img_w != eye_w || img_h != eye_h) return kNdTaaDirectSize;
  return kNdTaaDirectOk;
}

// ---- zero-weight census ---------------------------------
// The DIAG module's counters frame (gta4_quest_taa_full_stats N) also counts, per eye over the same pixel set as the
// kNdTaaSt* words (this eye's own window, the full path), WHERE the history weight n_hist is 0 when n_new is computed -
// there n_new = min(1, n_max) = 1 and the history RGB taps, the 3x3 moments and the clip do not reach the three outputs
// (a candidate fast path; nothing here changes the picture). Words (binding 8, kNdTaaZwWords per eye, own stride):
//   a0      inside (the history tap was taken) AND the centre bilinear history alpha, as the shader reads it, == 0;
//   occl    inside AND that alpha > 0 AND the disocclusion test zeroed n_hist;
//   clip0   inside AND n_hist > 0 before the clip multiply AND == 0 after it;
//   any     inside AND n_hist == 0 at n_new (the union of the three: disjoint by construction for a finite alpha >= 0 -
//           a NaN / negative alpha would show as any > a0 + occl + clip0, the parser prints the difference as odd=);
//   nmax    processed AND n_max < 1 (0 at the defaults: n_max still/moving >= 1; the fast path would not apply there);
//   t8 / t8all / t8any  8x8 tiles of the dispatch grid (the 16x8 workgroup's two halves split by local x < 8, aligned
//           at the dispatch origin = what an 8x8 dispatch from the same origin would group) with >= 1 processed pixel /
//           with EVERY processed pixel at e0 / with at least one. NOT a wave: which invocations share a subgroup is
//           implementation-defined - the sg words measure the real waves;
//   wg / wgall / wgany  the same over today's 16x8 workgroups (wgall: a lower bound of the wave share for any wave
//           width <= 128);
//   h0      processed AND n_hist == 0 at n_new for any reason (also the pixels without a history tap: reset, off the
//           image, behind the history camera) = any + (processed - inside);
//   e0      processed AND the weight is known to be 0 BEFORE the clip work: no history tap, or the pre-clip weight
//           is 0 (a0 or occl) = h0 - clip0 = a0 + occl + (processed - inside). The tile / workgroup / subgroup
//           predicate (a clip0 pixel is known to be 0 only after the five history taps, the 3x3 moments and the clip
//           ratio - the work a fast path would skip - so it cannot make a tile skippable);
//   sg / sgall / sgany  the real subgroups (waves) of the dispatch with >= 1 processed pixel / every processed pixel
//           e0 / at least one (each subgroup's elected lane: subgroupAdd of processed and of e0);
//   sgsizes the OR of the gl_SubgroupSize values the waves reported (a bit mask of powers of two; the host ORs it over
//           the frames, never sums it).
// Computed with shared-memory counters only (subgroupAdd as the kNdTaaSt* words, then workgroup-shared sums per 8x8 half;
// invocation 0 classifies the tiles after the barrier): no subgroup vote / ballot, no extra device feature.
enum : uint32_t {
  kNdTaaZwA0 = 0, kNdTaaZwOccl, kNdTaaZwClip0, kNdTaaZwAny, kNdTaaZwNmax, kNdTaaZwT8, kNdTaaZwT8All, kNdTaaZwT8Any,
  kNdTaaZwWg, kNdTaaZwWgAll, kNdTaaZwWgAny, kNdTaaZwH0, kNdTaaZwE0, kNdTaaZwSg, kNdTaaZwSgAll, kNdTaaZwSgAny,
  kNdTaaZwSgSizes, kNdTaaZwWords
};
// The zw blocks follow the 4 kNdTaaSt* blocks in the stats buffer: block (slot * 2 + eye) at
// NdTaaZwBase(stats_stride) + (slot * 2 + eye) * NdTaaZwStride(align).
inline uint32_t NdTaaZwStride(uint64_t min_align) {
  const uint64_t need = kNdTaaZwWords * 4u, a = std::max<uint64_t>(min_align, 4u);
  return uint32_t((need + a - 1) / a * a);
}
inline uint64_t NdTaaZwBase(uint32_t stats_stride) { return uint64_t(stats_stride) * 4u; }
// The stats buffer's size: max(4096, the 4 kNdTaaSt* blocks + the 4 zw blocks) - 4096 as before for any alignment up
// to 256 (the buffer TaaInit always created).
inline uint64_t NdTaaStatsBufferBytes(uint32_t stats_stride, uint32_t zw_stride) {
  return std::max<uint64_t>(4096, NdTaaZwBase(stats_stride) + uint64_t(zw_stride) * 4u);
}
// One pixel of the CPU model (mirrors nd_taa_resolve.comp's ND_TAA_FULL_DIAG lines; host test TestZeroWeight).
struct NdTaaZwPixel {
  bool processed = true;  // in this eye's window (else the cheap path: no words)
  bool inside = false;    // the history tap was taken
  float alpha = 0.0f;     // the centre bilinear history alpha (h.a)
  bool occl = false;      // the disocclusion test fired (n_hist = 0)
  float clip = 1.0f;      // clamp(1.5 - 0.5 ma, 0, 1)
  float n_max = 1.0f;
};
struct NdTaaZwPixelOut {
  std::array<uint32_t, kNdTaaZwWords> w{};
  float n_hist = 0.0f;
  bool h0 = false;
  bool e0 = false;
};
inline NdTaaZwPixelOut NdTaaZwPixelWords(const NdTaaZwPixel& px) {
  NdTaaZwPixelOut o;
  if (!px.processed) return o;
  float n_hist = 0.0f;
  if (px.inside) {
    n_hist = px.alpha;
    if (px.alpha == 0.0f) o.w[kNdTaaZwA0] = 1;
    if (px.occl) {
      n_hist = 0.0f;
      if (px.alpha > 0.0f) o.w[kNdTaaZwOccl] = 1;
    }
    const float pre = n_hist;
    n_hist *= px.clip;
    if (pre > 0.0f && n_hist == 0.0f) o.w[kNdTaaZwClip0] = 1;
    o.e0 = pre == 0.0f;
  } else {
    o.e0 = true;
  }
  o.n_hist = n_hist;
  o.h0 = n_hist == 0.0f;
  o.w[kNdTaaZwE0] = o.e0 ? 1u : 0u;
  o.w[kNdTaaZwAny] = px.inside && o.h0 ? 1u : 0u;
  o.w[kNdTaaZwNmax] = px.n_max < 1.0f ? 1u : 0u;
  o.w[kNdTaaZwH0] = o.h0 ? 1u : 0u;
  return o;
}
// One 8x8 tile / workgroup / subgroup: in = processed pixels, zero = of them e0. Adds (t, all, any) to w at `base`.
inline void NdTaaZwGroup(uint32_t in, uint32_t zero, uint32_t* w, uint32_t base) {
  if (!in) return;
  ++w[base];
  if (zero == in) ++w[base + 1];
  if (zero) ++w[base + 2];
}
// The host's sum over the sampled frames of one eye (as NdTaaLiteStats; printed every 5 s as full_zw[...], then reset).
struct NdTaaZwStats {
  std::array<uint64_t, kNdTaaZwWords> w{};
  uint64_t samples = 0;
  uint64_t processed = 0;  // the kNdTaaStProcessed word of the same frames (the share's base)
  void Add(const uint32_t* words, uint32_t processed_px) {
    for (uint32_t k = 0; k < kNdTaaZwWords; ++k) {
      if (k == kNdTaaZwSgSizes)
        w[k] |= words[k];  // (a mask: ORed, never summed)
      else
        w[k] += words[k];
    }
    processed += processed_px;
    ++samples;
  }
  void Reset() { *this = NdTaaZwStats{}; }
  // Word k in % of the processed pixels.
  double PctPx(uint32_t k) const { return processed ? 100.0 * double(w[k]) / double(processed) : 0.0; }
  // Word k in % of word base (the tiles / workgroups).
  double Pct(uint32_t k, uint32_t base) const { return w[base] ? 100.0 * double(w[k]) / double(w[base]) : 0.0; }
  double PerFrame(uint32_t k) const { return samples ? double(w[k]) / double(samples) : 0.0; }
  // any - (a0 + occl + clip0) as a raw pixel count (0 by construction for a finite alpha >= 0; the log prints it as an
  // integer so that a device mismatch of a single pixel is visible, not hidden by the 3-decimal percentages).
  int64_t OddPx() const {
    return int64_t(w[kNdTaaZwAny]) - int64_t(w[kNdTaaZwA0]) - int64_t(w[kNdTaaZwOccl]) - int64_t(w[kNdTaaZwClip0]);
  }
};
// The gl_SubgroupSize mask as text ("64", "64+128", "-" when none came back).
inline std::string NdTaaZwSizes(uint64_t mask) {
  std::string out;
  for (uint32_t b = 0; b < 32; ++b)
    if (mask & (uint64_t(1) << b)) out += (out.empty() ? "" : "+") + std::to_string(1u << b);
  return out.empty() ? std::string("-") : out;
}
// Whether both eyes' FULL history is reset at this frame start: an automatic re-arm of the guard (the history from
// before the trip is stale), or a change of the ceiling bits that alter the picture (nohd accumulates without the
// disocclusion test; the first frame after it must not test against a depth plane written before the arm).
inline bool NdTaaFullHistoryReset(bool rearmed, uint32_t ceil_prev, uint32_t ceil) {
  return rearmed || ((ceil_prev ^ ceil) & kNdTaaFullCeilPicture) != 0;
}

// ---- frame accounting: every frame counted in `frames` ends in exactly one of `active` / one refusal ----------------
// Refusals (the 5 s line's refused[...]; cam_*: the camera sub-reasons kNdTaaCam* in the same order). Appended after
// missed (accounting fix): tripped (the trip latch: these frames were silent before), res (history / display images not
// created; was init), blitdst (the target format has no BLIT_DST; was surface), rect (an empty processed rectangle; was
// surface), shared (the composite target is not an eye image: shared by both eyes; was twin).
enum : uint32_t {
  kNdTaaRNoComp = 0, kNdTaaRSurface, kNdTaaRDepth, kNdTaaRCamNone, kNdTaaRCamFields, kNdTaaRCamVi, kNdTaaRCamProj,
  kNdTaaRTwin, kNdTaaRDead, kNdTaaRInit, kNdTaaRMissed, kNdTaaRTripped, kNdTaaRRes, kNdTaaRBlitDst, kNdTaaRRect,
  kNdTaaRShared, kNdTaaRFrag, kNdTaaRLite2Fb, kNdTaaRCount
};
// (lite2_fb, TAA LITE2: a LITE2 fallback scope - the apply image form - drew nothing: no output, the history of that
// frame dropped; never the old LITE pass instead)
// (frag: a frame whose V6 scope of the real images drew nothing - recorded, but TAA's output never reached the target
// and its history was dropped; counted here instead of active. Only V6 frames.)
inline constexpr const char* kNdTaaRNames[kNdTaaRCount] = {
    "nocomp", "surface", "depth", "cam_none", "cam_fields", "cam_vi", "cam_proj", "twin",
    "dead",   "init",    "missed", "tripped", "res",       "blitdst", "rect",    "shared", "frag", "lite2_fb"};
static_assert(kNdTaaRCamFields - kNdTaaRCamNone == kNdTaaCamFields - kNdTaaCamNone &&
                  kNdTaaRCamProj - kNdTaaRCamNone == kNdTaaCamProj - kNdTaaCamNone,
              "cam_* refusals follow kNdTaaCam*");
// TaaFrameStart after the frame counter: kNdTaaRCount = go on (the record loop's hook is armed), else the refusal that
// ends this frame. The order is the code's: the trip latch, the pipelines, the composite.
inline uint32_t NdTaaFrameStartGate(bool tripped, bool init_ok, bool comp_found) {
  if (tripped) return kNdTaaRTripped;
  if (!init_ok) return kNdTaaRInit;
  if (!comp_found) return kNdTaaRNoComp;
  return kNdTaaRCount;
}
// ---- SHARPEN AUTO follows TAA WORKING, not TAA enabled -----------------------------
// quest_xr::SetTaaOn turns the XR compositor's sharpening OFF (the VR menu's SHARPEN AUTO, quest_taa_menu.h). It must be
// true only while TAA actually changes the picture: TAA on in the menu but refused (init refused - no subgroup support,
// the lite_stats buffer, ... -, tripped, or every frame refused: no composite, shared target, no camera, no twin - the
// theater, cutscenes) would otherwise give a picture softer than TAA OFF (no TAA, no sharpen). The recorder notes every
// frame's outcome: Applied (a frame whose TAA output reached the target: FULL always, LITE when it blitted -
// NdTaaLiteApply), Idle (a refusal, a missed hook, a LITE frame with nothing to apply), Off (structural, at once: TAA
// off, tripped, init refused, teardown). On = an applied frame within the last kNdTaaWorkingIdleOff recorded frames
// (~1 s at 36 fps: a short run of refusals - a camera cut, a twin miss - does not flip the compositor; XR reads it once
// a second anyway). Starts off: nothing is sharpened-off before the first applied frame.
inline constexpr uint32_t kNdTaaWorkingIdleOff = 36;
struct NdTaaWorking {
  uint32_t idle = kNdTaaWorkingIdleOff;  // recorded frames in a row without an applied TAA frame (saturates)
  void Applied() { idle = 0; }
  void Idle() {
    if (idle < kNdTaaWorkingIdleOff) ++idle;
  }
  void Off() { idle = kNdTaaWorkingIdleOff; }
  bool On() const { return idle < kNdTaaWorkingIdleOff; }
};
// Whether a frame that reached the record (TaaAtCommand finish) changed the picture: FULL (T1) always writes the target;
// LITE only when it blits (NdTaaLiteApply: some processed eye kept its history, or debug bit 4).
inline bool NdTaaFrameApplied(bool lite, bool lite_apply) { return !lite || lite_apply; }
// TaaFrameStart: TAA cannot run this frame for a structural reason (the latch goes Off at once): the mode is 0, the trip
// latch is set, or the pipelines were tried and refused (TaaInit; s.ok false for the launch).
inline bool NdTaaCannotWork(uint32_t mode, bool tripped, bool init_tried, bool init_ok) {
  return mode == 0 || tripped || (init_tried && !init_ok);
}
// Frames of a report window that ended in neither `active` nor a refusal (logged as unacc=; 0 unless a path is silent).
// The report runs in TaaFrameStart after the last frame's pending hook was settled (refused missed) and before this
// frame is counted, so the window is closed: every counted frame has ended.
inline int64_t NdTaaUnaccounted(uint64_t frames, uint64_t active, const uint64_t* refused, uint32_t n) {
  int64_t left = int64_t(frames) - int64_t(active);
  for (uint32_t k = 0; k < n; ++k) left -= int64_t(refused[k]);
  return left;
}

// ---- the frame's final composite (the TAA point: right after it, before the first HUD draw) -------------------------
// The composites with the split overrides (graphics_system.cpp QuestEdgeBlurComposite): F6 (no DoF) and the two DoF
// composites gameplay uses.
inline bool NdTaaCompositePs(uint64_t hash) {
  return hash == 0xF6AEB9A606561C54ull || hash == 0x7756A65D296806FFull || hash == 0x5D2A71133DA823F7ull;
}

// ---- phase 2 (NOT wired): RDR1 TAA FULL jitter (TaaJitter.h), for a RAGE row-vector projection --------------------
inline double NdTaaHalton(uint32_t index, uint32_t base) {
  double f = 1, r = 0;
  while (index) {
    f /= double(base);
    r += f * double(index % base);
    index /= base;
  }
  return r;
}
// Offset (framebuffer pixels: x right, y down) of sequence position `index` (0-based, wraps at length); amplitude 1 =
// +-0.5 px. (TaaJitter.h offset, verbatim.)
inline std::array<float, 2> NdTaaJitterOffset(uint32_t index, uint32_t length, float amplitude) {
  const uint32_t i = (length ? index % length : 0u) + 1u;
  return {float((NdTaaHalton(i, 2) - 0.5) * amplitude), float((NdTaaHalton(i, 3) - 0.5) * amplitude)};
}
// The RAGE projection (row-major, row vector: clip = v P) whose image is P's moved by (dx, dy) framebuffer pixels of a
// width x height image whose row 0 is the top (NDC y up): clip' = clip + (tx, ty, 0, 0) * clip.w, tx = 2 dx / W, ty =
// -2 dy / H; for each row i: P'[i][0] += tx * P[i][3], P'[i][1] += ty * P[i][3] (with P23 = -1 only the shear terms P20
// / P21 change). Both eyes get the same pixel offset (RDR1: stereo correspondences stay exact).
inline void NdTaaJitterProjection(const float p[16], float dx, float dy, uint32_t width, uint32_t height, float out[16]) {
  std::memcpy(out, p, sizeof(float) * 16);
  if (!width || !height || (dx == 0.0f && dy == 0.0f)) return;
  const float tx = 2.0f * dx / float(width), ty = -2.0f * dy / float(height);
  for (int i = 0; i < 4; ++i) {
    out[i * 4 + 0] += tx * p[i * 4 + 3];
    out[i * 4 + 1] += ty * p[i * 4 + 3];
  }
}
// The same as the stereo eye block's clip matrix (stereo_tape.cpp: gl_Position = m * p + o, m a column-major mat4 on
// the guest clip position p): m = T (translation of NDC by (tx, ty)): column 3 rows 0 / 1 = tx / ty. o (the right eye's
// -ipd * P[row 0], o.w = 0) needs no change: T (p + o) = T p + o. Column-major float[16].
inline void NdTaaJitterEyeMatrix(float dx, float dy, uint32_t width, uint32_t height, float m[16]) {
  for (int i = 0; i < 16; ++i) m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
  if (!width || !height) return;
  m[12] = 2.0f * dx / float(width);
  m[13] = -2.0f * dy / float(height);
}

// ==== TAA LITE (gta4_quest_taa 3; the full T1 costs ~6.3 ms GPU on the headset, hence a lighter one) ===================================================================================================
// A port of the RDR1 Quest TAA LITE (native/src/vr/TaaPass.h:11-45, TaaPass.cpp:212-218 / 685-694 / 885-931,
// shaders/taa_lite.frag): the cost variant of the same the earlier port TAA. VERBATIM (shader
// quest/deferred/shaders/nd_taa_lite.comp, constants below):
//   * ONE history per eye in an 8-bit 4 B/px format (RDR: the eye's own B8G8R8A8_SRGB): rgb = the colour this frame
//     DISPLAYS, a = history weight / 16 (kNdTaaLiteWeightScale, weight <= kNdTaaLiteMaxWeight 15); no aux / depth plane;
//   * the current neighbourhood: YCoCg moments of the 5-tap cross (mean +- 1.25 sigma, >= 1/255, grown to contain the
//     current sample; RDR's RGB min/max first attempt left red ghosts without a depth test);
//   * depth: ONE gather (the nearest of the 2x2 at p..p+1); flag kNoDepth (gta4_quest_taa_lite_depth 0) = rotation-only,
//     no near field;
//   * history: one bilinear tap, or the 5-tap Catmull-Rom (flag kCubic; RDR's shipping default
//     debug.rdrvr.vr.taa.lite.cubic 1 -> gta4_quest_taa_lite_cubic 1);
//   * no one-sided depth test (the clip rejects disocclusions / movers); a clipped history loses weight;
//   * n_max = max(min(mix(n still, n moving, motion), 15) / (1 + k s), min(2, n still)), s = the bilinear resampling blur
//     of the tap (0 at a texel centre .. 2 at a corner), k = the sub-pixel weight (RDR's TAA sharpness NORMAL / SHARP /
//     SHARPER = k 1 / 2 / 4, part of LITE there: gta4_quest_taa_lite_sharp, the VR menu TAA LITE SHARPNESS);
//   * b = clamp((weight - 1) / 2), near field b = 0; b = 0 stores the eye texel itself;
//   * only the centred area (default 70 % of width and height, margins rounded DOWN to 16 px: NdTaaLiteMargins) is
//     resolved; the periphery stays raw; a history tap must stay 2 px inside the resolved rectangle;
//   * apply = a plain copy of the area (no blend; RDR taa_apply.frag kLite writes vec4(hist.rgb, 1): the eye's alpha is
//     NOT the history weight): here the vkCmdBlitImage of the APPLY image (below) -> composite target that the stereo
//     layer mirrors onto the right eye's twin (the T1 glue's display blit);
//   * fp16 math: the specialization constant kHalf (constant_id 0) selects RDR's resolveHalf (gta4_quest_taa_lite_fp16,
//     default 1 as RDR); the fp32 pipeline is the fallback;
//   * flags 1 reset / 4 UNORM domain / 128 cubic / 256 no depth (RDR TaaMath.h values).
// GLUE (GTA IV; everything else of the T1 port is reused: camera from quest_xr, eye windows, composite hook, resets,
// trip, accounting):
//   * the eye is the composite target, R16G16B16A16_SFLOAT (headset log fmt=97) holding DISPLAY-ENCODED values (the XR
//     layer converts it numerically into R8G8B8A8_UNORM ring images and copies those bytes into the SRGB swapchain,
//     quest_xr.cpp header): RDR's UNORM domain (flag kUnorm: perceptual = identity, encoded = shown). Its 4 B/px
//     counterpart with storage support is R8G8B8A8_UNORM (kNdTaaLiteHistoryVkFormat): the same 8-bit display codes the
//     swapchain gets, so a b = 0 texel survives store -> blit -> the XR ring quantisation (NdTaaLiteRoundTripExact);
//   * compute (the T1 glue is compute): the history is written as a storage image; the resolve is pass R, the blit pass A;
//   * reprojection: the earlier port ray / m / inverse-depth block of the T1 port (RDR: one mat4 on Vulkan NDC); the nearest of
//     the gathered 2x2 is the MAX of 1 / D (RDR: min z of a forward-Z buffer - the same tap); rotation-only: 1 / D = 0;
//   * the resolved rectangle of each eye = the RDR area INTERSECTED with that eye's window (NdTaaLitePick); the
//     dispatch / blit rectangle is the union of the two intersections (one mirrored blit); inside it, outside this
//     eye's own intersection, the T1 port's cheap path (history = the scene, weight 0);
//   * the 2 px inset applies per side of this eye's rectangle that is not the image edge (RDR: margin + 2 when there is
//     an area; equal for a centred area);
//   * the APPLY image (a blit of the history itself wrote weight / 16 into the eye's alpha - 0 in the cheap strips, <=
//     0.94 inside - where RDR's apply writes 1 and the T1 port keeps the scene's alpha; a HUD blended with DST_ALPHA
//     after the hook would differ over the rectangle). The composite target has no STORAGE usage and a transfer cannot
//     mask channels, so the resolve also stores (the same rgb, the SCENE's alpha) into a 3rd R8G8B8A8_UNORM eye image
//     (flag kNdTaaLiteFlagApplyOut; RDR copies with a fragment pass, which here would be an eye scope of the stereo
//     tape - window clamp, VRS rate attachment); that image is blitted. The eye's alpha after the apply = unorm8(scene
//     alpha) (NdTaaLiteEyeAfterApply; the T1 port's rule up to the 8-bit quantisation, <= 0.5/255 on [0, 1]), the same
//     inside the rectangle, in the strips and outside. Cost: +4 B/px written over the rectangle (~8.8 MB / frame on
//     both eyes at 1440x1488). gta4_quest_taa_debug bit 8 (kNdTaaDebugLiteBlitHistory) = the pre-fix apply (blit the
//     history: alpha = weight / 16, no apply write) for an on-device cost A/B.
inline constexpr uint32_t kNdTaaLiteFlagReset = 1;
inline constexpr uint32_t kNdTaaLiteFlagUnorm = 4;
inline constexpr uint32_t kNdTaaLiteFlagCubic = 128;
inline constexpr uint32_t kNdTaaLiteFlagNoDepth = 256;
inline constexpr uint32_t kNdTaaLiteFlagApplyOut = 512;  // GTA IV (not an RDR flag): also store the apply image
inline constexpr uint32_t kNdTaaLiteFlagStats = 1024;    // GTA IV (not an RDR flag): count lite_stats (every 8th frame)
// lite_stats' "clipped": the clip ratio ma above 1.25 (the history colour > 25 % outside the 1.25 sigma box: moved onto
// it and its weight cut by > 12 %). Not ma > 1: a still view's history equals the current texel, which often IS the
// box edge (the box is grown to contain it), and the reprojection's float error puts ~6 % of such texels a hair outside.
inline constexpr float kNdTaaLiteClipCount = 1.25f;
inline constexpr float kNdTaaLiteWeightScale = 16.0f, kNdTaaLiteMaxWeight = 15.0f;  // RDR liteWeightScale / liteMaxWeight
inline constexpr uint32_t kNdTaaLiteHalfSpecId = 0;        // RDR liteHalfSpecId: nd_taa_lite.comp `constant_id = 0` kHalf
inline constexpr uint32_t kNdTaaLiteHistoryVkFormat = 37;  // VK_FORMAT_R8G8B8A8_UNORM (static_assert in nd_taa.inc)
inline constexpr uint32_t kNdTaaLiteAreaDefault = 70;      // % of width / height (RDR debug.rdrvr.vr.taa.lite.area 70)
// gta4_quest_taa_debug bit 4 in LITE: the apply (blit) also on frames where every eye reset (RDR debugApplyOnReset = 4;
// the T1 meaning, raw history, does not exist in LITE). Bit 2 (pure TAA) is ignored in LITE as in RDR.
inline constexpr uint32_t kNdTaaDebugLiteApplyOnReset = 4;
// gta4_quest_taa_debug bit 8 in LITE: the pre-fix apply - blit the history itself (the eye's alpha = weight / 16 over the
// rectangle, 0 in the cheap strips), no apply-image store (its cost A/B). Not for play.
inline constexpr uint32_t kNdTaaDebugLiteBlitHistory = 8;
// gta4_quest_taa_debug bit 16 in LITE: no apply at all - no apply-image store, no blit (the rect shows the pre-TAA
// image). The cost ceiling of the apply step; a measurement arm, not for play.
inline constexpr uint32_t kNdTaaDebugLiteNoApply = 16;
inline constexpr uint32_t kNdTaaDebugMax = 31;  // the debug bits 1 | 2 | 4 | 8 | 16 (cvar / setprop range)

// The sub-pixel weight k of RDR's TAA sharpness (TaaPass.cpp readLiteProperties: 0 NORMAL k 1, 1 SHARP k 2, 2 SHARPER
// k 4); subpx_percent >= 0 overrides (debug.rdrvr.vr.taa.lite.subpx %, 0..400).
inline float NdTaaLiteSubpx(uint32_t sharp, int32_t subpx_percent = -1) {
  if (subpx_percent >= 0) return float(std::clamp(subpx_percent, 0, 400)) / 100.0f;
  return sharp == 2 ? 4.0f : sharp == 1 ? 2.0f : 1.0f;
}
// LITE WIDE (gta4_quest_taa_lite_wide, the VR menu TAA row's 4th option; a LOOK option, never a default) : LITE over
// the whole eye window (area 100 %) with FULL's history weights (k 0: no sub-pixel divisor) (pass 2.56 ms vs LITE
// 1.67 / FULL 4.12). The props still win (A/B laps); the SHARPNESS row is ignored while wide is on (k is FULL's).
inline uint32_t NdTaaLiteAreaPct(uint32_t area_cvar, int32_t area_prop, bool wide) {
  return area_prop >= 0 ? uint32_t(area_prop) : wide ? 100u : area_cvar;
}
inline float NdTaaLiteK(uint32_t sharp, int32_t subpx_percent, bool wide) {
  return subpx_percent < 0 && wide ? 0.0f : NdTaaLiteSubpx(sharp, subpx_percent);
}

// RDR TaaMath.h areaMargins (verbatim): the centred area of a width x height eye for the area fraction, packed margins
// (x | y << 16), 0 = the whole eye.
inline uint32_t NdTaaAreaMargins(uint32_t width, uint32_t height, float area) {
  if (!(area < 1.f)) return 0;
  const double a = std::clamp(double(area), 0.3, 1.0);
  const auto mx = uint32_t(std::lround(width * (1 - a) * 0.5)), my = uint32_t(std::lround(height * (1 - a) * 0.5));
  return std::min<uint32_t>(mx, 0xFFFF) | (std::min<uint32_t>(my, 0xFFFF) << 16);
}
// RDR TaaPass.cpp liteMargins (verbatim): margins rounded down to 16 px (the tiler's render-area granularity).
inline uint32_t NdTaaLiteMargins(uint32_t width, uint32_t height, float area) {
  const auto m = NdTaaAreaMargins(width, height, area);
  return (m & 0xFFF0u) | ((m >> 16) & 0xFFF0u) << 16;
}
// The area as a rectangle (area percent clamped to 30..100 as RDR's property).
inline NdTaaRect NdTaaLiteAreaRect(uint32_t width, uint32_t height, uint32_t area_percent) {
  const float area = float(std::clamp(area_percent, 30u, 100u)) / 100.0f;
  const uint32_t m = NdTaaLiteMargins(width, height, area);
  const int32_t mx = int32_t(m & 0xFFFFu), my = int32_t(m >> 16);
  return {mx, my, int32_t(width) - mx, int32_t(height) - my};
}
inline NdTaaRect NdTaaIntersect(const NdTaaRect& a, const NdTaaRect& b) {
  NdTaaRect r{std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
  if (r.Empty()) r = NdTaaRect{};
  return r;
}
// This frame's LITE rectangle (dispatch and blit): on windowed frames the union of (eye window n area) of both eyes; on
// whole-eye frames the last windowed union (as the T1 rectangle: no reset every 32nd frame), before any the area itself.
// `area` is LITE's own NdTaaArea (the T1 one remembers unions without the area). Each eye's resolved rectangle is then
// NdTaaEyeWindow(windowed, its window, rect) = its window n area (rect lies inside the area and holds both).
inline NdTaaRect NdTaaLitePick(NdTaaArea& area, bool windowed, const NdTaaRect& left, const NdTaaRect& right,
                               const NdTaaRect& lite_area, uint32_t w, uint32_t h, bool* changed) {
  const NdTaaRect l = NdTaaIntersect(left, lite_area), r = NdTaaIntersect(right, lite_area);
  if (windowed && (!l.Empty() || !r.Empty())) return area.Pick(true, l, r, w, h, changed);
  // (windows that miss the area entirely - not seen - fall through like a whole-eye frame: never the whole image)
  if (area.last_window.Empty()) return area.Pick(true, lite_area, lite_area, w, h, changed);
  return area.Pick(false, left, right, w, h, changed);
}

// Push block of nd_taa_lite.comp (144 bytes; Adreno 740 maxPushConstantsSize 256, TaaInit checks).
struct NdTaaLitePush {
  float ray[4];        // GTA IV glue = NdTaaResolvePush::ray
  float hist_proj[4];  //              ::hist_proj
  float m[12];         //              ::m
  float tune[4];       // RDR pc.tune: clip gamma, n max still, n max moving, 1 / motion px
  float range[4];      // x: 1 / near-field distance (RDR range.x), y: the sub-pixel weight k (RDR range.y); z, w: the
                       // inverse depth a, b (GTA IV: 1 / D = a d + b)
  float depth_uv[2];   // GTA IV: the gather coordinate = (p + 1) * depth_uv (RDR: (p + 1) * rcp)
  uint32_t size;       // RDR info.xy: width | height << 16
  uint32_t flags;      // RDR info.z
  uint32_t origin;     // GTA IV: the dispatch rectangle's top-left x | y << 16
  uint32_t win_min;    // GTA IV: this eye's resolved rectangle (RDR: the area margins info.w), inclusive
  uint32_t win_max;    //   exclusive; outside it the cheap path
  uint32_t pad;
};
static_assert(sizeof(NdTaaLitePush) == 144, "nd_taa_lite.comp push block");
inline uint32_t NdTaaLiteFlags(bool reset, bool cubic, bool depth, bool apply_out = true, bool stats = false) {
  return (reset ? kNdTaaLiteFlagReset : 0u) | kNdTaaLiteFlagUnorm | (cubic ? kNdTaaLiteFlagCubic : 0u) |
         (depth ? 0u : kNdTaaLiteFlagNoDepth) | (apply_out ? kNdTaaLiteFlagApplyOut : 0u) |
         (stats ? kNdTaaLiteFlagStats : 0u);
}
// The apply source this frame: the apply image (rgb = the history's, a = the scene's alpha), or - debug bit 8 - the
// history itself. The resolve stores the apply image only when it is blitted (apply && !bit 8).
inline bool NdTaaLiteApplyFromHistory(uint32_t debug) { return (debug & kNdTaaDebugLiteBlitHistory) != 0; }
inline bool NdTaaLiteApplyOut(bool apply, uint32_t debug) { return apply && !NdTaaLiteApplyFromHistory(debug); }
// The gather coordinate scale along one axis: depth texel (p + 1) * depth_logical / target_physical (the T1 port's
// mapping) of a depth image depth_physical wide. An eye-size depth gives 1 / size = RDR's rcp.
inline float NdTaaLiteDepthUv(uint32_t depth_logical, uint32_t target_physical, uint32_t depth_physical) {
  return target_physical && depth_physical
             ? float(double(depth_logical) / double(target_physical) / double(depth_physical))
             : 0.0f;
}
// From the T1 block of the same eye (NdTaaBuildPush + NdTaaSetWindow): the reprojection, tune, near field, size,
// origin and window are the same numbers.
inline NdTaaLitePush NdTaaBuildLitePush(const NdTaaResolvePush& c, float subpx, float depth_u, float depth_v,
                                        bool cubic, bool depth, bool apply_out = true) {
  NdTaaLitePush p{};
  std::memcpy(p.ray, c.ray, sizeof(p.ray));
  std::memcpy(p.hist_proj, c.hist_proj, sizeof(p.hist_proj));
  std::memcpy(p.m, c.m, sizeof(p.m));
  std::memcpy(p.tune, c.tune, sizeof(p.tune));
  p.range[0] = c.w_near;
  p.range[1] = std::max(subpx, 0.0f);
  p.range[2] = c.inv_depth_a;
  p.range[3] = c.inv_depth_b;
  p.depth_uv[0] = depth_u;
  p.depth_uv[1] = depth_v;
  p.size = c.size;
  p.flags = NdTaaLiteFlags((c.flags & kNdTaaFlagReset) != 0, cubic, depth, apply_out);
  p.origin = c.origin;
  p.win_min = c.win_min;
  p.win_max = c.win_max;
  return p;
}
// RDR: "a reset eye has b = 0 everywhere = the eye itself, nothing to apply" (TaaPass.cpp apply = reason == None ||
// debugApplyOnReset). One mirrored blit serves both eyes: it runs when any processed eye kept its history.
inline bool NdTaaLiteApply(const uint32_t* reasons, uint32_t eyes, uint32_t debug) {
  if (debug & kNdTaaDebugLiteNoApply) return false;  // The apply's cost ceiling (wins over bit 4)
  if (debug & kNdTaaDebugLiteApplyOnReset) return true;
  for (uint32_t e = 0; e < eyes; ++e)
    if (reasons[e] == kNdTaaResetNone) return true;
  return false;
}
// The 8-bit history alpha of a weight (UNORM: round(weight / 16 * 255)) and back (the shader's n_hist = a * 16).
inline uint8_t NdTaaLitePackWeight(float weight) {
  const float a = std::clamp(weight / kNdTaaLiteWeightScale, 0.0f, 1.0f);
  return uint8_t(std::floor(a * 255.0f + 0.5f));
}
inline float NdTaaLiteUnpackWeight(uint8_t a) { return float(a) / 255.0f * kNdTaaLiteWeightScale; }

// ---- CPU model of nd_taa_lite.comp resolveFull (host test; the shader's statements in C++) ---------------------------
struct NdTaaLiteF3 {
  float v[3];
};
inline NdTaaLiteF3 NdTaaLiteYCoCg(const NdTaaLiteF3& c) {
  return {{0.25f * c.v[0] + 0.5f * c.v[1] + 0.25f * c.v[2], 0.5f * c.v[0] - 0.5f * c.v[2],
           -0.25f * c.v[0] + 0.5f * c.v[1] - 0.25f * c.v[2]}};
}
inline NdTaaLiteF3 NdTaaLiteRgb(const NdTaaLiteF3& c) {
  return {{c.v[0] + c.v[1] - c.v[2], c.v[0] + c.v[2], c.v[0] - c.v[1] - c.v[2]}};
}
inline float NdTaaLiteSmoothstep(float e0, float e1, float x) {
  const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
// RDR: n_max = max(min(mix(still, moving, clamp(speed / motion px)), 15) / (1 + k s), min(2, still)).
inline float NdTaaLiteNMax(const float tune[4], float speed, float k, float s) {
  const float t = std::clamp(speed * tune[3], 0.0f, 1.0f);
  const float mixed = tune[1] + (tune[2] - tune[1]) * t;
  return std::max(std::min(mixed, kNdTaaLiteMaxWeight) / (1.0f + k * s), std::min(2.0f, tune[1]));
}
// The history tap is used: hp inside this eye's resolved rectangle, 2 px inside every side that is not the image edge.
inline bool NdTaaLiteHistoryInside(const NdTaaLitePush& c, float hx, float hy) {
  const float sx = float(c.size & 0xFFFFu), sy = float(c.size >> 16);
  const float x0 = float(c.win_min & 0xFFFFu), y0 = float(c.win_min >> 16);
  const float x1 = float(c.win_max & 0xFFFFu), y1 = float(c.win_max >> 16);
  const float lx = x0 + (x0 > 0.0f ? 2.0f : 0.0f), ly = y0 + (y0 > 0.0f ? 2.0f : 0.0f);
  const float hx1 = x1 - (x1 < sx ? 2.0f : 0.0f), hy1 = y1 - (y1 < sy ? 2.0f : 0.0f);
  return hx >= lx && hy >= ly && hx <= hx1 && hy <= hy1;
}
// The shader's reprojection (= NdTaaReproject on the T1 block).
inline bool NdTaaLiteReproject(const NdTaaLitePush& c, int32_t px, int32_t py, float w_c, float* hx, float* hy) {
  const float dir[3] = {c.ray[0] * (float(px) + 0.5f) + c.ray[1], c.ray[2] * (float(py) + 0.5f) + c.ray[3], -1.0f};
  float v[3];
  for (int i = 0; i < 3; ++i)
    v[i] = c.m[i * 4 + 0] * dir[0] + c.m[i * 4 + 1] * dir[1] + c.m[i * 4 + 2] * dir[2] + c.m[i * 4 + 3] * w_c;
  const float pz = -v[2];
  if (!(pz > 1e-6f)) return false;
  *hx = c.hist_proj[0] * (v[0] / pz) + c.hist_proj[1];
  *hy = c.hist_proj[2] * (v[1] / pz) + c.hist_proj[3];
  return true;
}
// The nearest inverse depth of the gathered 2x2 (max of a d + b, >= 0; flag kNoDepth: 0).
template <class Gather>
inline float NdTaaLiteNearestInvDepth(const NdTaaLitePush& c, int32_t x, int32_t y, const Gather& gather) {
  if (c.flags & kNdTaaLiteFlagNoDepth) return 0.0f;
  const auto g = gather(float(x + 1) * c.depth_uv[0], float(y + 1) * c.depth_uv[1]);
  float w = c.range[2] * g[0] + c.range[3];
  for (int i = 1; i < 4; ++i) w = std::max(w, c.range[2] * g[i] + c.range[3]);
  return std::max(w, 0.0f);
}
struct NdTaaLiteOut {
  float rgba[4] = {};    // what the shader stores (rgb: the displayed colour, a: the stored weight / 16)
  float apply[4] = {};   // the apply image (flag kNdTaaLiteFlagApplyOut): rgb = rgba's rgb, a = the scene's alpha
  float b = 0.0f;        // the confidence blend
  float stored = 0.0f;   // the stored weight
  bool hist_used = false;
  bool apply_stored = false;  // StoreLite wrote the apply image (the push's kNdTaaLiteFlagApplyOut)
  // lite_stats (the shader's st[], NdTaaLiteStatWords): the full path ran, the history was clipped (ma >
  // kNdTaaLiteClipCount), the near-field weight, the new history weight n_new (before the near field)
  bool full = false, clipped = false;
  float near = 0.0f, n_new = 0.0f;
};
// The colour part of resolveFull for pixel (x, y) once the inverse depth w_c and the history position are known
// (has_hp false: reset, behind the history camera or outside the rectangle). scene(ix, iy) -> std::array<float, 4>
// (texelFetch), hist(u, v) -> std::array<float, 4> (bilinear, clamp).
template <class Scene, class Hist>
inline NdTaaLiteOut NdTaaLiteResolveAt(const NdTaaLitePush& c, int32_t x, int32_t y, float w_c, bool has_hp, float hx,
                                       float hy, const Scene& scene, const Hist& hist) {
  NdTaaLiteOut o;
  const int32_t W = int32_t(c.size & 0xFFFFu), H = int32_t(c.size >> 16);
  const bool unorm = (c.flags & kNdTaaLiteFlagUnorm) != 0;
  const auto perceptual = [&](NdTaaLiteF3 v) {
    if (!unorm)
      for (float& k : v.v) k = std::sqrt(std::max(k, 0.0f));
    return v;
  };
  const auto raw = scene(x, y);
  const NdTaaLiteF3 cur = NdTaaLiteYCoCg(perceptual({{raw[0], raw[1], raw[2]}}));
  NdTaaLiteF3 mean = cur, mean2{{cur.v[0] * cur.v[0], cur.v[1] * cur.v[1], cur.v[2] * cur.v[2]}};
  const int32_t cross[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
  for (const auto& d : cross) {
    const auto t = scene(std::clamp(x + d[0], 0, W - 1), std::clamp(y + d[1], 0, H - 1));
    const NdTaaLiteF3 k = NdTaaLiteYCoCg(perceptual({{t[0], t[1], t[2]}}));
    for (int i = 0; i < 3; ++i) {
      mean.v[i] += k.v[i];
      mean2.v[i] += k.v[i] * k.v[i];
    }
  }
  NdTaaLiteF3 lo, hi;
  for (int i = 0; i < 3; ++i) {
    mean.v[i] *= 0.2f;
    mean2.v[i] *= 0.2f;
    const float box = std::max(c.tune[0] * std::sqrt(std::max(mean2.v[i] - mean.v[i] * mean.v[i], 0.0f)), 1.0f / 255.0f);
    lo.v[i] = std::min(mean.v[i] - box, cur.v[i]);
    hi.v[i] = std::max(mean.v[i] + box, cur.v[i]);
  }
  NdTaaLiteF3 h3 = cur;
  float n_hist = 0.0f, speed = 0.0f, s = 0.0f;
  if (has_hp) {
    std::array<float, 4> h{};
    if (c.flags & kNdTaaLiteFlagCubic) {
      const float pos[2] = {hx, hy}, rcp[2] = {1.0f / float(W), 1.0f / float(H)};
      float w0[2], w12[2], w3[2], t0[2], t3[2], t12[2];
      for (int i = 0; i < 2; ++i) {
        const float t1 = std::floor(pos[i] - 0.5f) + 0.5f, f = pos[i] - t1;
        w0[i] = f * (-0.5f + f * (1.0f - 0.5f * f));
        const float w1 = 1.0f + f * f * (-2.5f + 1.5f * f), w2 = f * (0.5f + f * (2.0f - 1.5f * f));
        w3[i] = f * f * (-0.5f + 0.5f * f);
        w12[i] = w1 + w2;
        t0[i] = (t1 - 1.0f) * rcp[i];
        t3[i] = (t1 + 2.0f) * rcp[i];
        t12[i] = (t1 + w2 / w12[i]) * rcp[i];
      }
      const auto centre = hist(t12[0], t12[1]);
      const auto ha = hist(t12[0], t0[1]), hb = hist(t0[0], t12[1]), hd = hist(t3[0], t12[1]), he = hist(t12[0], t3[1]);
      const float wa = w12[0] * w0[1], wb = w0[0] * w12[1], wc = w12[0] * w12[1], wd = w3[0] * w12[1], we = w12[0] * w3[1];
      const float wsum = wa + wb + wc + wd + we;
      for (int i = 0; i < 3; ++i)
        h[i] = std::max((ha[i] * wa + hb[i] * wb + centre[i] * wc + hd[i] * wd + he[i] * we) / wsum, 0.0f);
      h[3] = centre[3];
    } else {
      h = hist(hx / float(W), hy / float(H));
    }
    const float frx = (hx - 0.5f) - std::floor(hx - 0.5f), fry = (hy - 0.5f) - std::floor(hy - 0.5f);
    s = 4.0f * (frx * (1.0f - frx) + fry * (1.0f - fry));
    h3 = NdTaaLiteYCoCg(perceptual({{h[0], h[1], h[2]}}));
    n_hist = h[3] * kNdTaaLiteWeightScale;
    NdTaaLiteF3 centre, offset;
    float ma = 0.0f;
    for (int i = 0; i < 3; ++i) {
      centre.v[i] = 0.5f * (lo.v[i] + hi.v[i]);
      const float extent = std::max(0.5f * (hi.v[i] - lo.v[i]), 1e-6f);
      offset.v[i] = h3.v[i] - centre.v[i];
      ma = std::max(ma, std::abs(offset.v[i] / extent));
    }
    if (ma > 1.0f)
      for (int i = 0; i < 3; ++i) h3.v[i] = centre.v[i] + offset.v[i] / ma;
    o.clipped = ma > kNdTaaLiteClipCount;
    n_hist *= std::clamp(1.5f - 0.5f * ma, 0.0f, 1.0f);
    speed = std::hypot(hx - (float(x) + 0.5f), hy - (float(y) + 0.5f));
    o.hist_used = true;
  }
  const float n_max = NdTaaLiteNMax(c.tune, speed, c.range[1], s);
  const float n_new = std::min(n_hist + 1.0f, n_max);
  NdTaaLiteF3 mixed;
  const float near = NdTaaLiteSmoothstep(0.8f * c.range[0], c.range[0], w_c);
  const float stored = n_new * (1.0f - near);
  const float b = std::clamp((stored - 1.0f) * 0.5f, 0.0f, 1.0f);
  for (int i = 0; i < 3; ++i) {
    const float taa = h3.v[i] + (cur.v[i] - h3.v[i]) * (1.0f / n_new);
    mixed.v[i] = cur.v[i] + (taa - cur.v[i]) * b;
  }
  const NdTaaLiteF3 shown = NdTaaLiteRgb(mixed);
  for (int i = 0; i < 3; ++i) {
    const float v = std::clamp(shown.v[i], 0.0f, 1.0f);
    o.rgba[i] = b > 0.0f ? (unorm ? v : v * v) : raw[i];
  }
  o.rgba[3] = stored * (1.0f / kNdTaaLiteWeightScale);
  for (int i = 0; i < 3; ++i) o.apply[i] = o.rgba[i];  // GTA IV: StoreLite (the apply image)
  o.apply[3] = raw[3];
  o.apply_stored = (c.flags & kNdTaaLiteFlagApplyOut) != 0;
  o.b = b;
  o.stored = stored;
  o.full = true;
  o.near = near;
  o.n_new = n_new;
  return o;
}
// The whole full path of pixel (x, y): depth gather, reprojection, rectangle test, colour (gather(u, v) ->
// std::array<float, 4>: the four depth values of textureGather).
template <class Scene, class Gather, class Hist>
inline NdTaaLiteOut NdTaaLiteResolvePixel(const NdTaaLitePush& c, int32_t x, int32_t y, const Scene& scene,
                                          const Gather& gather, const Hist& hist) {
  const float w_c = NdTaaLiteNearestInvDepth(c, x, y, gather);
  float hx = 0.0f, hy = 0.0f;
  const bool has_hp = !(c.flags & kNdTaaLiteFlagReset) && NdTaaLiteReproject(c, x, y, w_c, &hx, &hy) &&
                      NdTaaLiteHistoryInside(c, hx, hy);
  return NdTaaLiteResolveAt(c, x, y, w_c, has_hp, hx, hy, scene, hist);
}
// nd_taa_lite.comp main() for a pixel of the dispatch rectangle: outside this eye's resolved rectangle (the other eye's
// side of the union) the cheap path - history = (the scene's rgb, weight 0), apply = the scene texel itself; inside it
// the full path above.
template <class Scene, class Gather, class Hist>
inline NdTaaLiteOut NdTaaLiteMainPixel(const NdTaaLitePush& c, int32_t x, int32_t y, const Scene& scene,
                                       const Gather& gather, const Hist& hist) {
  const int32_t x0 = int32_t(c.win_min & 0xFFFFu), y0 = int32_t(c.win_min >> 16);
  const int32_t x1 = int32_t(c.win_max & 0xFFFFu), y1 = int32_t(c.win_max >> 16);
  if (x < x0 || y < y0 || x >= x1 || y >= y1) {
    NdTaaLiteOut o;
    const auto raw = scene(x, y);
    for (int i = 0; i < 3; ++i) o.rgba[i] = o.apply[i] = raw[i];
    o.rgba[3] = 0.0f;
    o.apply[3] = raw[3];
    o.apply_stored = (c.flags & kNdTaaLiteFlagApplyOut) != 0;
    return o;
  }
  return NdTaaLiteResolvePixel(c, x, y, scene, gather, hist);
}

// ---- the 8-bit history and the eye's own quantisation (b = 0 texels through the apply: exact at the swapchain) -------
// IEEE binary16 round-to-nearest-even of a finite float (the RGBA16F composite target the blit writes).
inline float NdTaaHalfRound(float f) {
  if (f == 0.0f) return 0.0f;
  if (f < 0.0f) return -NdTaaHalfRound(-f);
  int e = 0;
  (void)std::frexp(f, &e);                  // f = m 2^e, m in [0.5, 1)
  const int exp = std::max(e - 1, -14);     // binary16: normal exponents from -14, 10 fraction bits
  const double ulp = std::ldexp(1.0, exp - 10);
  return float(std::nearbyint(double(f) / ulp) * ulp);  // (the default rounding mode: half to even)
}
// float -> UNORM8: the hardware conversion modelled as round to nearest (the Vulkan spec's fixed-point conversion), or
// truncation (a negative control: such an implementation would not be exact).
inline uint32_t NdTaaUnorm8(float f, bool nearest = true) {
  const double x = double(std::clamp(f, 0.0f, 1.0f)) * 255.0;
  return uint32_t(nearest ? std::floor(x + 0.5) : std::floor(x));
}
// TAA off: the XR ring stores u = unorm8(f). LITE with the apply on a b = 0 texel: the history stores q = unorm8(f), the
// blit writes half(q / 255) into the RGBA16F eye, the XR ring stores unorm8 of that. Exact iff that is q again.
inline bool NdTaaLiteRoundTripExact(uint32_t q, bool nearest = true) {
  return NdTaaUnorm8(NdTaaHalfRound(float(q) / 255.0f), nearest) == q;
}
// The eye's RGBA16F texel after the apply blit of an 8-bit source texel (UNORM8 store -> blit = half(code / 255)):
// `src` = what the shader stored into the blitted image (NdTaaLiteOut::apply, or ::rgba with debug bit 8).
inline std::array<float, 4> NdTaaLiteEyeAfterApply(const float src[4]) {
  std::array<float, 4> e{};
  for (int i = 0; i < 4; ++i) e[i] = NdTaaHalfRound(float(NdTaaUnorm8(src[i])) / 255.0f);
  return e;
}

// ---- lite_stats: LITE's history acceptance on the device --------------
// Why: every headset measurement of LITE so far was taken with a still, unworn headset - where LITE equals the raw frame
// by construction - and the 5 s line had no counter of accepted history, so "LITE costs ~1.5 ms and does nothing" could
// not be told apart from "the history is rejected everywhere" (in a car: the near field over the glass depth, analysis
// cause 1; under head motion: a camera one frame late, cause 3). nd_taa_lite.comp counts, on frames with
// kNdTaaLiteFlagStats (every kNdTaaLiteStatsEvery-th processed frame), per eye into a host-visible SSBO: each invocation
// its own words (below), subgroupAdd per word, the subgroup's elected lane atomicAdds into shared memory, after a
// barrier the first kNdTaaStWords invocations do ONE global atomicAdd per word per workgroup. nd_taa.inc reads the
// slot's words when its fence signalled (TaaOnSlotCompleted), adds them up per eye, zeroes them, and prints
// lite_stats[...] in the 5 s taa line.
// Words (per eye):
//   processed  pixels of this eye's resolved rectangle (the full path ran);
//   inside     of them: the history was taken (not reset, reprojected in front of the history camera, the tap 2 px inside
//              the rectangle) - "accepted position";
//   clipped    of `inside`: the history colour lay well outside the 1.25 sigma YCoCg box (ma > kNdTaaLiteClipCount
//              1.25: clipped, weight cut by > 12 %) - "rejected colour". On a textured still scene a camera one frame
//              late (3 px) is clipped ~60 % while b > 0 stays ~88 %: the clip moves the history onto the box instead of
//              dropping it, so the clip rate, not b > 0, is what tells a wrong camera (host test TestLiteStats);
//   near       of `processed`: the near-field weight > 0 (b forced towards 0: cockpit / glass / hands);
//   b_pos      of `processed`: b > 0 (the history shows at all);
//   b_high     of `processed`: b >= 0.9 (nearly the full TAA blend);
//   n_new16    sum over `processed` of round(16 n_new) (the mean accumulated weight = n_new16 / 16 / processed);
//   cheap      pixels of the dispatch union outside this eye's rectangle (the other eye's side: the cheap path).
enum : uint32_t {
  kNdTaaStProcessed = 0, kNdTaaStInside, kNdTaaStClipped, kNdTaaStNear, kNdTaaStBPos, kNdTaaStBHigh, kNdTaaStNNew16,
  kNdTaaStCheap, kNdTaaStWords
};
inline constexpr uint32_t kNdTaaLiteStatsEvery = 8;
inline constexpr float kNdTaaLiteBHigh = 0.9f;
// Whether processed frame `frame` (the 1-based TaaState::frame counter) counts lite_stats: every `every`-th frame
// (gta4_quest_taa_lite_stats: default kNdTaaLiteStatsEvery = 8 = the fixed rule before the switch; 0 = never - no
// stats push flag, no HOST barrier, no readback, the 5 s line's lite_stats[] then shows n=0).
inline bool NdTaaLiteStatsFrame(uint64_t frame, uint32_t every = kNdTaaLiteStatsEvery) {
  return every && frame % every == 0;
}
// The byte stride between two eyes' / slots' word blocks of the stats buffer: kNdTaaStWords words, rounded up to the
// device's minStorageBufferOffsetAlignment (a descriptor's offset must be a multiple of it).
inline uint32_t NdTaaLiteStatsStride(uint64_t min_align) {
  const uint64_t need = kNdTaaStWords * 4u, a = std::max<uint64_t>(min_align, 4u);
  return uint32_t((need + a - 1) / a * a);
}
// One pixel's words (what the shader's invocation adds; from the CPU model's NdTaaLiteOut).
inline std::array<uint32_t, kNdTaaStWords> NdTaaLiteStatWords(const NdTaaLiteOut& o) {
  std::array<uint32_t, kNdTaaStWords> w{};
  if (!o.full) {
    w[kNdTaaStCheap] = 1;
    return w;
  }
  w[kNdTaaStProcessed] = 1;
  w[kNdTaaStInside] = o.hist_used ? 1u : 0u;
  w[kNdTaaStClipped] = o.hist_used && o.clipped ? 1u : 0u;
  w[kNdTaaStNear] = o.near > 0.0f ? 1u : 0u;
  w[kNdTaaStBPos] = o.b > 0.0f ? 1u : 0u;
  w[kNdTaaStBHigh] = o.b >= kNdTaaLiteBHigh ? 1u : 0u;
  w[kNdTaaStNNew16] = uint32_t(std::floor(o.n_new * 16.0f + 0.5f));
  return w;
}
// The host's sum over the sampled frames of one eye (printed every 5 s, then reset).
struct NdTaaLiteStats {
  std::array<uint64_t, kNdTaaStWords> w{};
  uint64_t samples = 0;  // frames whose words were added
  void Add(const uint32_t* words) {
    for (uint32_t k = 0; k < kNdTaaStWords; ++k) w[k] += words[k];
    ++samples;
  }
  void Reset() { *this = NdTaaLiteStats{}; }
  // Word k in % of word `base` (processed for in / near / b>0 / b>=.9, inside for clip); 0 when the base is 0.
  double Pct(uint32_t k, uint32_t base) const { return w[base] ? 100.0 * double(w[k]) / double(w[base]) : 0.0; }
  // The mean new history weight over the processed pixels.
  double MeanN() const {
    return w[kNdTaaStProcessed] ? double(w[kNdTaaStNNew16]) / 16.0 / double(w[kNdTaaStProcessed]) : 0.0;
  }
  // Processed pixels per sampled frame.
  double PxPerFrame() const { return samples ? double(w[kNdTaaStProcessed]) / double(samples) : 0.0; }
};

// ---- the depth TAA reprojects with -------------------------------------
// The eye depth at the composite is d810 AFTER H3 (forward-2: glass, headlights, particles write depth): behind a car's
// windshield it holds 0.35-0.9 m where the world is 8-60 m, so the near field zeroed b on the whole in-car view
// whatever its distance. The game's X2 copy 822 (d810 resolved BEFORE H3, read by the composite) holds the world behind
// the glass: TAA takes it with AppSW P2's picker (F2': quest_census::Depth2Pick - the last eye-size depth resolve whose
// source is d810 noted before the last depth scope began
// - and Depth822Check / Depth822Decide; the right eye through NdTwinView), and falls back to d810 for BOTH eyes when any
// check fails. gta4_quest_taa_depth822 (default true; setprop debug.gta4.taa_depth822 0 / 1); false = d810 as before.
// The 5 s line: depth822=ok/fb[why codes, quest_census::Depth822WhyName] or depth822=off.
inline constexpr uint32_t kNdTaaDepthWhys = 8;  // = quest_census::k822Whys (static_assert in nd_taa.inc)
inline bool NdTaaUse822(bool enabled, uint32_t why) { return enabled && why == 0; }  // why 0 = quest_census::k822Ok
struct NdTaaDepthCounts {
  uint64_t ok = 0, fallback = 0, off = 0;
  std::array<uint64_t, kNdTaaDepthWhys> why{};
  // One frame's depth decision; returns whether 822 is read.
  bool Note(bool enabled, uint32_t why_code) {
    if (!enabled) {
      ++off;
      return false;
    }
    if (NdTaaUse822(enabled, why_code)) {
      ++ok;
      return true;
    }
    ++fallback;
    ++why[why_code < kNdTaaDepthWhys ? why_code : 0];
    return false;
  }
  void Reset() { *this = NdTaaDepthCounts{}; }
};
