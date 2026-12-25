#pragma once
// Step 7W: the camera hook -> skeleton hook link of the RDR1 head lock (gta4_vr_head_lock.h). Pure C++ (std only),
// shared by gta4_vr_camera.cpp (Publish, the fallback-read subtraction), gta4_vr_ik.cpp / gta4_vr_arm_rdr.inc (Read,
// SetApplied) and the host tests.
//
// Everything here is used only while g_on is set (debug.gta4.vr_arm_rdr 1 AND debug.gta4.vr_head_lock 1, written by
// ReadArmRdrSettings every 500 ms). With g_on false the camera publishes nothing and subtracts nothing.
//
// One mutex: the eye, its flags, the HMD forward and the lean re-latch serial are published as one piece (RDR1 needs the
// warp snap and the re-latched eye together, VrBody.h:1395-1415; here no "repeat until the key" is needed, see
// gta4_vr_head_lock.h WireStep). The applied shift of the last skeleton update is read / written under the same mutex.
#include <atomic>
#include <cstdint>
#include <mutex>

namespace gta4_vr_headlock_link {

// Sample::flags
constexpr uint32_t kLocalOk = 1u;    // this frame's head point was built from g_head_local (the on-foot main path)
constexpr uint32_t kWorldAxes = 2u;  // g_head_local in world axes (body yaw on and vr_head_frame >= 1)
constexpr uint32_t kNeck0 = 4u;      // camera vr_neck == 0 (the eye offset level; the lock's neck model is RDR1's)
constexpr uint32_t kTracked = 8u;    // HMD position valid AND tracked (RDR1 counts only a TRACKED head sample)
constexpr uint32_t kKnock = 16u;     // KNOCK-DOWN VIEW replaced the head point (Gta4VrKnockHead)

struct Sample {
  bool valid = false;
  float eye_rel[3] = {0.f, 0.f, 0.f};   // world eye point - anchor.p (world axes), after the lean
  float head_fwd[3] = {0.f, 1.f, 0.f};  // world HMD forward (the vector PublishHead gets)
  uint32_t anchor = 0;                  // anchor.entity of the frame
  float eye_back = .08f;                // metres: the camera's eye_fwd_cm * 0.01 (RDR1 Frame::eyeBack)
  uint32_t flags = 0;
  uint32_t relatch = 0;                 // counts the lean re-latches (any LeanOut::reason != kNone)
  int64_t ns = 0;                       // steady clock of the publish (0 = never)
  // DIP (gta4_vr_body_dip_logic.h, BODY UNDER EYE): dip_on = the row / prop on AND this frame's eye is the BODY point
  // with a calibrated height; steady_up = the camera's steady head height above the anchor (m, SteadyUp); dip_max =
  // the limit (m).
  bool dip_on = false;
  float steady_up = 0.f;
  float dip_max = .15f;
};

inline std::atomic<bool> g_on{false};
inline std::atomic<uint32_t> g_sub{0};  // camera frames whose fallback head read got the applied shift subtracted

namespace detail {
inline std::mutex& Mutex() {
  static std::mutex m;
  return m;
}
inline Sample& Slot() {
  static Sample s;
  return s;
}
inline float* Applied() {
  static float a[3] = {0.f, 0.f, 0.f};
  return a;
}
}  // namespace detail

inline void Publish(const Sample& s) {
  std::lock_guard<std::mutex> lock(detail::Mutex());
  detail::Slot() = s;
}
inline Sample Read() {
  std::lock_guard<std::mutex> lock(detail::Mutex());
  return detail::Slot();
}
// The shift the last skeleton update applied to every bone global (0 when nothing was applied).
inline void SetApplied(const float d[3]) {
  std::lock_guard<std::mutex> lock(detail::Mutex());
  for (int i = 0; i < 3; ++i) detail::Applied()[i] = d[i];
}
inline void GetApplied(float d[3]) {
  std::lock_guard<std::mutex> lock(detail::Mutex());
  for (int i = 0; i < 3; ++i) d[i] = detail::Applied()[i];
}
// IK2 fix B1: the skeleton hook's StoreHeadLocal keeps the previous g_head_local (the unshifted head of the last normal
// update) when the lock is on, this sub_828D5060 call did not rebuild *(skeleton+20) (r5 mismatch) and a shift is still
// applied: those globals carry the shift, and the camera's main path must never read a shifted head. Lock off: false.
inline bool KeepHeadLocal(bool on, bool r5_mismatch, const float applied[3]) {
  return on && r5_mismatch && (applied[0] != 0.f || applied[1] != 0.f || applied[2] != 0.f);
}
// Camera fallback reads (sub_822FC408 bone / g_head_world: both read the SHIFTED globals): subtract the applied shift so
// the view and the KNOCK-DOWN VIEW get the point they had without the lock. True = something was subtracted.
inline bool UnshiftHead(float head[3]) {
  float a[3];
  GetApplied(a);
  if (a[0] == 0.f && a[1] == 0.f && a[2] == 0.f) return false;
  for (int i = 0; i < 3; ++i) head[i] -= a[i];
  return true;
}

}  // namespace gta4_vr_headlock_link
