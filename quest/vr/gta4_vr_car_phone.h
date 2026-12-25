// PHONE IN THE HAND IN A VEHICLE.
// On foot the game puts the phone into Niko's right hand from an on-foot task (sub_823CA860); a seated player never runs that
// task. gta4_vr_car_phone.cpp gives him the same object (weapon slot type 46, *(ped+660)) by the same calls.
// Host-only state shared with the arm IK, the wheel, the pad and the renderer hooks. No game types here.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace gta4_vr_carphone {

constexpr int kHand = 1;  // the game's phone attaches to bone 1232 = the right hand (sub_823270D0), offsets made for it

inline std::atomic<uint32_t> g_prop{0};       // the phone object in the hand of the player seated in a vehicle; 0 = none
inline std::atomic<int64_t> g_frame_ms{0};    // last player update that set g_prop (no player: g_prop is stale, not a phone)
inline std::atomic<int64_t> g_up_ms{0};       // last frame the phone was up in a vehicle
inline std::atomic<int64_t> g_placed_ms{0};   // last placement seen AT the right wrist and visible
inline std::atomic<float> g_hand_cm{-1.0f};   // placement: object to wrist (cm)
inline std::atomic<float> g_drift_mm{0.0f};   // max change of the object in the wrist's frame, placement -> skinning
inline std::atomic<uint32_t> g_hud_skips{0};  // on-screen 3D phone builds skipped
inline std::atomic<uint32_t> g_screens{0};    // PHONE_SCREEN populations

inline int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline bool Fresh(int64_t ms, int64_t age) { return ms != 0 && NowMs() - ms <= age; }
inline bool InHand() {
  return g_prop.load(std::memory_order_relaxed) != 0 && Fresh(g_frame_ms.load(std::memory_order_relaxed), 250);
}
inline bool IsProp(uint32_t obj) { return obj && obj == g_prop.load(std::memory_order_relaxed) && InHand(); }           // the right hand is taken
inline bool ButtonsToPhone() { return Fresh(g_up_ms.load(std::memory_order_relaxed), 150); }  // + the press that closed it
inline std::atomic<int64_t> g_foot_ms{0};    // on foot, first person: the game's own phone was in the hand (camera off)
inline std::atomic<bool> g_call{false};      // a call runs in a vehicle
inline bool Shown() {
  return (InHand() && Fresh(g_placed_ms.load(std::memory_order_relaxed), 250)) ||
         Fresh(g_foot_ms.load(std::memory_order_relaxed), 150);
}

// ---- the rule (host test vr_car_phone_tests.cpp) ----------------------------------------------------------------------
struct In {
  bool seated = false;      // in a vehicle, no enter / exit task
  bool phone_up = false;    // created and not moving offscreen (the two bytes sub_823CA860 reads)
  bool blocked = false;     // off, drive-by, cutscene, dead
  bool call_task = false;   // the game's own phone task (1600 / 965): it gives and removes the object itself
  bool held = false;        // sub_8215C548: the hand object is the phone
  bool given = false;       // we gave (or adopted) it
  bool borrowed = false;    // the weapon slot is borrowed already (mgr+12 != 11): a second loan would lose the saved weapon
  bool type46 = false;      // the current weapon slot is an object slot
};
enum Act { kNone, kGive, kRemove, kAdopt };
inline Act Decide(const In& i) {
  if (i.call_task) return kNone;
  if (i.seated && i.phone_up && !i.blocked) {
    if (i.held) return i.given ? kNone : kAdopt;
    if (i.given) return kRemove;  // taken or replaced by the game: put the weapon slot back first, give again next frame
    if (i.borrowed) return kRemove;  // pay the old loan back first; a gun in the hand is put away by the give, as on foot
    return i.type46 ? kNone : kGive;
  }
  if (i.given) return kRemove;
  return i.seated && i.held ? kRemove : kNone;  // a phone left over from outside
}
// More than kMaxGives in one opening = something keeps taking it: stop until the phone closes (the on-screen one is back).
constexpr int kMaxGives = 6;

}  // namespace gta4_vr_carphone
