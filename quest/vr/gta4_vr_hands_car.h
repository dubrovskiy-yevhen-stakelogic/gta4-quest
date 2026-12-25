// HCAR: the link between the PHYSICAL HANDS script tick (gta4_vr_hands.cpp, script thread: scans the cars / peds near
// the free hands, publishes their shapes) and the RDR1 arm IK (gta4_vr_arm_rdr.inc ArmRdrFoot, skeleton thread: moves
// each free hand's grip target out of them before the solve - RDR1 hook A "visual stop", VrBody.h:1744-1765). Pure
// logic: gta4_vr_hands_car_logic.h.
#pragma once

#include <atomic>
#include <cstdint>

namespace gta4_vr_hcar_link {

// Car doors by hand: bit h = the squeeze of hand h belongs to a car door (the open hand hovers a door, or holds one,
// until it opens again): the holsters read that hand's grip as open, so no weapon is drawn at the hip. Written by the
// script thread every tick near a car (0 else), read once per camera frame; older than 300 ms = 0.
inline std::atomic<unsigned> g_door_claim{0};
inline std::atomic<int64_t> g_door_claim_ms{0};
inline unsigned DoorClaim(int64_t now_ms) {
  const unsigned m = g_door_claim.load(std::memory_order_acquire);
  const int64_t age = now_ms - g_door_claim_ms.load(std::memory_order_relaxed);
  return m && age >= -300 && age < 300 ? m : 0u;
}

// One IK hand: the grip pose in game world (OpenXR grip axes, gta4_vr_player.h VrHands), the grip value (fist >= .5).
struct IkHand {
  bool valid = false;
  float pos[3] = {}, x[3] = {}, y[3] = {}, z[3] = {};
  float grip = 0;
};
// freeHand[a]: an empty free hand this update (RDR1: a hand body only for an empty free hand, ClassBody); chest: the
// clavicles' middle (world, the `from` of a jump). Moves hands[a].pos (and, during the unattended stop / door test
// debug.gta4.vr_hcar_test, replaces the right hand's pose). Returns the mask of hands changed. Nothing while PHYSICAL HANDS
// is off, its gate is closed or HAND STOP is OFF and no test runs.
unsigned ClipIkHands(const uint8_t* base, const bool freeHand[2], const float chest[3], IkHand hands[2]);

}  // namespace gta4_vr_hcar_link
