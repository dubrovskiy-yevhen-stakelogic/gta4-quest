// TAA near-field hint: what the VR camera hook (quest/vr/gta4_vr_camera.cpp) sends the renderer's TAA as
// quest_xr::SetTaaNearDm every first-person frame. Pixels nearer than the near field keep b = 0 (shown without TAA):
// they move with the player / the vehicle, not the world, so the world reprojection is wrong for them.
//
// Before: an earlier port values (on foot 0.8 m, in a vehicle 2.5 m). With TAA's depth then the d810 after H3 (the
// windshield at 0.35-0.9 m), the 2.5 m field (blend up to 3.1 m) zeroed b over the whole in-car view.
// Now (with the 822 depth: the world behind the glass):
//   * on foot and in a moving vehicle: RDR1's 1.0 m (native/src/vr/TaaPass.cpp:222 nearMetres, debug.rdrvr.vr.taa.near
//     100 cm; RDR uses it on horse too);
//   * in a parked / slow vehicle (smoothed speed below ~1 m/s): 0.1 m - the cabin (pillars, dashboard, the windshield
//     frame: the highest-contrast edges in the car, all nearer than 1 m) stands still in the world, so the world
//     reprojection is right for it too and the whole view gets AA. NOT 0: a hint of 0 means "no hint" and the renderer
//     falls back to its cvar gta4_quest_taa_near_m (1.6 m).
//   Hysteresis 0.8 / 1.2 m/s around the ~1 m/s threshold (the speed estimate of the camera hook, g_car_speed: the anchor's
//   motion between camera frames, smoothed over 0.3 s, 0 on entering a vehicle) so an idling / creeping car does not
//   flip the near field every frame.
// The renderer's setprop debug.gta4.taa_near_dm (decimetres) overrides this hint for A/B; the cvar
// gta4_quest_taa_near_m stays the fallback for hint 0 (theater, the game's own camera).
// Std only: the camera hook and the host test quest/vr/tests/vr_taa_hint_tests.cpp include it.
#pragma once

#include <cmath>
#include <cstdint>

namespace gta4_vr_taa {

inline constexpr uint32_t kNearDm = 10;       // RDR1 1.0 m: on foot, in a moving vehicle
inline constexpr uint32_t kNearParkedDm = 1;  // 0.1 m: a parked / slow vehicle (never 0 = the renderer's 1.6 m cvar)
inline constexpr float kSlowEnterMps = 0.8f;  // below: slow (parked)
inline constexpr float kSlowLeaveMps = 1.2f;  // above: moving

struct NearHint {
  bool slow = true;  // a vehicle starts parked (the hook's speed is 0 on entering)
  // One first-person camera frame: in a vehicle or not, the vehicle's smoothed speed (m/s). Returns decimetres (> 0).
  uint32_t Update(bool in_vehicle, float speed_mps) {
    if (!in_vehicle) {
      slow = true;  // (the next vehicle starts parked)
      return kNearDm;
    }
    if (!std::isfinite(speed_mps)) {
      slow = false;  // (an unknown speed is treated as moving: the safe side, the cabin then keeps b = 0)
    } else if (slow && speed_mps > kSlowLeaveMps) {
      slow = false;
    } else if (!slow && speed_mps < kSlowEnterMps) {
      slow = true;
    }
    return slow ? kNearParkedDm : kNearDm;
  }
};

}  // namespace gta4_vr_taa
