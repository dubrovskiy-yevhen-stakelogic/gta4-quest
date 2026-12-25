#pragma once
// State shared between the cheats tick (game script thread) and the RDR1 arm IK (skeleton update,
// gta4_vr_arm_rdr.inc).
#include <atomic>

namespace gta4_quest_vr {
// The RDR1 arm IK is on (VR menu ARM IK = RDR1 or debug.gta4.vr_arm_rdr 1), refreshed by the skeleton hook every 500 ms.
// The cheats tick publishes the weapon only while it is set (OFF: no extra native call).
inline std::atomic<bool> g_arm_rdr_on{false};
// GET_CURRENT_CHAR_WEAPON of the player (0 = unarmed), -1 = unknown / not published. Not 0 -> the right hand keeps the
// animation's fingers (RDR1 FingerMode::Native for a held item).
inline std::atomic<int> g_player_weapon{-1};
// WP probe (debug.gta4.vr_arm_wprobe, log only; set with g_arm_rdr_on by the skeleton hook): the cheats tick asks the
// task tree for task 6 (sub_82158F28(*(ped+540)+68, 6), the TU8 free-aim precondition) only while it is set.
// g_player_task6: 1 / 0, -1 = unknown / not published.
inline std::atomic<bool> g_arm_wprobe_on{false};
inline std::atomic<int> g_player_task6{-1};
// (debug.gta4.vr_arm_aim 2 = Derived only while aiming) also needs task 6: the cheats tick publishes it while this or
// g_arm_wprobe_on is set (both OFF by default: no extra guest call).
inline std::atomic<bool> g_arm_task6_want{false};
}  // namespace gta4_quest_vr
