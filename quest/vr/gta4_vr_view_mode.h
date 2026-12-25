// Shared VR view mode: who owns the camera. Written by the camera / ejection logic, read by head hiding.
#pragma once
#include <atomic>
#include <cstdint>
namespace gta4_vr {
// 0 = first person (head hidden, camera on the head); 1 = external camera (knock-down / ejection: head drawn).
inline std::atomic<int> g_view_mode{0};
inline bool ExternalView() { return g_view_mode.load(std::memory_order_relaxed) != 0; }
// VR bug 1: the steady-clock ms of the last camera frame on which the knock-down view overrode the head
// (gta4_vr_car_rigid.cpp Gta4VrKnockHead: the episode + its filter recovery); 0 = not overriding. Written by the
// camera hook, read by the skeleton hook (the arms are released to the animation while it is recent:
// gta4_vr_arm_body.h KnockArmStep; a stale stamp, camera hook not running, expires by age).
inline std::atomic<int64_t> g_knock_override_ms{0};
inline bool KnockOverrideRecent(int64_t now_ms, int64_t max_age_ms = 150) {
  const int64_t t = g_knock_override_ms.load(std::memory_order_relaxed);
  return t > 0 && now_ms >= t && now_ms - t <= max_age_ms;
}
}  // namespace gta4_vr
