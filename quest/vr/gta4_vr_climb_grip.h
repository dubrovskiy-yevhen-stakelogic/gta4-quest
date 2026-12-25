// CLIMB BY HAND: whose squeeze is it? Std only.
//
// Out of the water and on ladders the hands take hold of the world. A hand that is at a ladder (still open) or holds an edge /
// a rung is reserved here, and everybody else who reacts to a squeeze asks first:
//   holsters (gta4_vr_holsters.cpp): a reserved hand's grip reads 0 there: no draw, no put-away;
//   hands (gta4_vr_hands.cpp: car doors, fist): handMask &= ~gta4_vr_climb::ReservedHands();
// The other way round: a hand whose grip is already closed (a held weapon, a door) is never reserved by coming near a ladder.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace gta4_vr_climb {

constexpr int64_t kReserveMs = 300;  // the climbing hooks stopped running: the reservation ends by itself

inline int64_t GripNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
struct Reservation {
  std::atomic<uint32_t> mask{0};  // 1 = left, 2 = right
  std::atomic<int64_t> ms{0};
  void Set(uint32_t m, int64_t now) {
    mask.store(m, std::memory_order_relaxed);
    ms.store(now, std::memory_order_release);
  }
  uint32_t Get(int64_t now) const {
    const uint32_t m = mask.load(std::memory_order_relaxed);
    if (!m) return 0;
    const int64_t age = now - ms.load(std::memory_order_acquire);
    return age >= 0 && age < kReserveMs ? m : 0;
  }
};
inline Reservation g_reserved;
// Any thread. The hands that belong to an edge or a ladder now.
inline uint32_t ReservedHands() { return g_reserved.Get(GripNowMs()); }

// The mask of the next moment. near = at a ladder (or held there), closed = the grip is squeezed, held = holds an edge / a rung.
// A hand becomes reserved while it is open, and stays so until it opens again.
inline uint32_t NextReserved(uint32_t before, uint32_t near, uint32_t closed, uint32_t held) {
  uint32_t out = held;
  for (uint32_t bit = 1; bit <= 2; bit <<= 1)
    if ((closed & bit) ? (before & bit) : (near & bit)) out |= bit;
  return out & 3u;
}

}  // namespace gta4_vr_climb
