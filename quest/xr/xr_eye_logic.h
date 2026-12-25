// E0 eye centring: the pure logic of where the game camera (the LEFT eye: stereo_tape renders the right eye `ipd`
// further along the camera right) and the XR layer views sit relative to the head point, and the "eye pos err"
// diagnostic. std only. Host test: quest/xr/tests/xr_eye_tests.cpp (bash quest/xr/tests/run_xr_eye_tests.sh). Used by
// quest/vr/gta4_vr_camera.cpp (camera hook) and quest/xr/quest_xr.cpp (layer views, diagnostic).
//
// debug.gta4.vr_eye_center (re-read every 64 EyeCenterMode calls):
//   0 = earlier: the camera (left eye) at the head point, the right eye at +ipd: the rig 3.2 cm right of the real eyes.
//   1 = default: E0, the camera at -ipd/2 along the head +x, the right eye at +ipd/2. The XR layer places the left view
//       at the offset the camera hook TAGGED on the frame's pose (HeadPose::eye_shift) and the right view at
//       tag + the frame's OWN recorder ipd (HeadPose::frame_ipd, tagged by stereo_tape BeginFrame on the guest image):
//       camera and layer agree for the same frame also when the ipd / the prop / mono changed between the camera hook
//       and the present, and when the NEXT frame's recorder changed the ipd while this one is still shown (the normal
//       case at 30-36 fps against 72 Hz: the first version read -ipd/2 and +ipd/2 of the present time). An untagged
//       frame (frame_ipd < 0) falls back to the present-time ipd for the right view.
//   2 = E0 exactly as the first version (layer offsets from the present-time ipd); the camera as in 1. A/B only.
//   unset / other non-zero = 1 (the first version's rule: off only for atoi(value) == 0).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace quest_eye {

constexpr int kEyeCenterOff = 0, kEyeCenterTagged = 1, kEyeCenterLive = 2;

// The prop value -> mode (`text` = nullptr / "" when the prop is unset). The on / off rule is the first
// version's exactly (unset = on, atoi == 0 = off: "0", but also an unparsable "x"); 2 = the first version's
// layer.
inline int EyeCenterModeOf(const char* text) {
  if (!text || !text[0]) return kEyeCenterTagged;
  const int v = std::atoi(text);
  return v == 0 ? kEyeCenterOff : v == 2 ? kEyeCenterLive : kEyeCenterTagged;
}

// Camera hook: the left eye's offset from the head point along the head +x axis (metres; <= 0, 0 = none). `stereo_ipd`
// is quest_xr::StereoIpd() (the recorder's ipd of its last frame, 0 = mono). The same arithmetic as the first version
// (-0.5f * ipd for 0 < ipd < 0.2), so the camera position is bit-identical to it in modes 1 / 2.
inline float CameraEyeShift(int mode, bool head_valid, float stereo_ipd) {
  if (mode == kEyeCenterOff || !head_valid) return 0.0f;
  if (!(stereo_ipd > 0.0f && stereo_ipd < 0.2f)) return 0.0f;
  return -0.5f * stereo_ipd;
}

// HeadPose::frame_ipd before stereo_tape BeginFrame tagged it (and on every pose that is not a tagged guest image's).
constexpr float kFrameIpdUntagged = -1.0f;
inline bool FrameIpdTagged(float frame_ipd) { return std::isfinite(frame_ipd) && frame_ipd >= 0.0f; }

// XR layer: the offset of each eye's view from the head point along the head +x axis (metres).
//   ipd_now     = the stereo ipd at present time (S().stereo_ipd; 0 = mono: both images are the left camera's): by
//                 then usually the NEXT frame's recorder ipd (its BeginFrame runs while this frame is still shown),
//   frame_shift = the shown frame's tagged camera shift (HeadPose::eye_shift; 0 for frames),
//   frame_ipd   = the shown frame's own recorder ipd (HeadPose::frame_ipd: the right eye's offset from the left one
//                 the recorder rendered, 0 = mono; < 0 / NaN = untagged).
// Mode 1: left = the tag, right = tag + frame_ipd (mono frame: the tag, both images from the left camera); untagged:
// tag + ipd_now. Mode 0: exactly (tag 0 on a mode-0 frame, right = tag + ipd_now: read the present-time ipd too). Mode
// 2: the first version (-ipd/2 / +ipd/2 from ipd_now).
struct LayerOffsets {
  float off[2] = {0.0f, 0.0f};
};
inline LayerOffsets LayerEyeOffsets(int mode, float ipd_now, float frame_shift, float frame_ipd) {
  LayerOffsets o;
  if (mode == kEyeCenterLive) {
    const float left_off = ipd_now > 0.0f ? -0.5f * ipd_now : 0.0f;
    o.off[0] = left_off;
    o.off[1] = ipd_now > 0.0f ? left_off + ipd_now : 0.0f;
    return o;
  }
  const float tag = std::isfinite(frame_shift) ? frame_shift : 0.0f;
  const float ipd = (mode == kEyeCenterTagged && FrameIpdTagged(frame_ipd)) ? frame_ipd : ipd_now;
  o.off[0] = tag;
  o.off[1] = ipd > 0.0f ? tag + ipd : tag;
  return o;
}

// The head +x axis (first column of the rotation of unit quaternion x, y, z, w), float, in the layer's exact
// arithmetic (quest_xr.cpp / E0).
inline void HeadXAxis(const float q[4], float out[3]) {
  const float qx = q[0], qy = q[1], qz = q[2], qw = q[3];
  out[0] = 1.0f - 2.0f * (qy * qy + qz * qz);
  out[1] = 2.0f * (qx * qy + qw * qz);
  out[2] = 2.0f * (qx * qz - qw * qy);
}
// The layer view position: head position + off * head x (added in place, x / y / z order as the layer does).
inline void LayerViewPosition(const float q[4], const float head_p[3], float off, float out[3]) {
  out[0] = head_p[0];
  out[1] = head_p[1];
  out[2] = head_p[2];
  if (off == 0.0f) return;
  float x[3];
  HeadXAxis(q, x);
  out[0] += off * x[0];
  out[1] += off * x[1];
  out[2] += off * x[2];
}
// Rotate v (head / VIEW space) by unit quaternion q into LOCAL space.
inline void QuatRotate(const float q[4], const float v[3], float out[3]) {
  const float x = q[0], y = q[1], z = q[2], w = q[3];
  // t = 2 * cross(q.xyz, v); out = v + w * t + cross(q.xyz, t)
  const float tx = 2.0f * (y * v[2] - z * v[1]), ty = 2.0f * (z * v[0] - x * v[2]), tz = 2.0f * (x * v[1] - y * v[0]);
  out[0] = v[0] + w * tx + (y * tz - z * ty);
  out[1] = v[1] + w * ty + (z * tx - x * tz);
  out[2] = v[2] + w * tz + (x * ty - y * tx);
}
// The diagnostic: |submitted layer view position - the runtime's eye| in metres, the runtime's eye = the head pose
// (xrLocateSpace VIEW in LOCAL) composed with xrLocateViews views[eye].pose.position (located in VIEW space at the
// same display time: the same as locating the views in LOCAL, without an extra xrLocateViews).
inline float EyePosErr(const float head_q[4], const float head_p[3], const float eye_view[3], const float submitted[3]) {
  float r[3];
  QuatRotate(head_q, eye_view, r);
  const float dx = submitted[0] - (head_p[0] + r[0]), dy = submitted[1] - (head_p[1] + r[1]),
              dz = submitted[2] - (head_p[2] + r[2]);
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// The 5 s window of the diagnostic (XR thread only): per eye up to kMax samples (mm), p50 / max at the report.
struct EyeErrWindow {
  static constexpr uint32_t kMax = 512;  // 72 Hz x 5 s = 360 (more: the window keeps the first kMax, counts the rest)
  float mm[2][kMax] = {};
  uint32_t n[2] = {0, 0}, total[2] = {0, 0};
  float max_mm[2] = {0.0f, 0.0f};
  void Add(int eye, float metres) {
    const float v = metres * 1000.0f;
    if (!std::isfinite(v)) return;
    ++total[eye];
    max_mm[eye] = std::max(max_mm[eye], v);
    if (n[eye] < kMax) mm[eye][n[eye]++] = v;
  }
  // Nearest-rank percentile of the kept samples (reorders them); 0 without samples.
  float Percentile(int eye, double p) {
    const uint32_t c = n[eye];
    if (!c) return 0.0f;
    const double rank = std::clamp(p, 0.0, 100.0) / 100.0 * double(c);
    uint32_t k = uint32_t(std::ceil(rank));
    k = k ? k - 1 : 0;
    if (k >= c) k = c - 1;
    std::nth_element(mm[eye], mm[eye] + k, mm[eye] + c);
    return mm[eye][k];
  }
  void Reset() {
    n[0] = n[1] = total[0] = total[1] = 0;
    max_mm[0] = max_mm[1] = 0.0f;
  }
};

}  // namespace quest_eye
