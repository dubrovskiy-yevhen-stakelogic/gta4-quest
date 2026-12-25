#pragma once
#include <cstdint>

namespace quest_sw_cache {
// Under sustained scene load leave more room for the next city block.
// cap: 0 = the AppSW helpers are off, else the old distance cap or quest_sw_distance::kActive (80, the distance is
// fixed). The upper bound used to be 45, which left the tight cache off with the fixed distance. Do not churn
// small common resources. Both checks in the eviction function must see the same value even if the XR cap changes.
inline constexpr bool Tight(int cap) { return cap >= 40 && cap <= 80; }
inline constexpr uint32_t Retain(bool tight, uint64_t bytes, uint32_t normal) {
  return tight && bytes >= 65536 && normal > 324 ? 324 : normal;
}
// An Adreno heap generally includes surfaces and command buffers too.
// Base this threshold on the native resource cache itself. Preserve the
// renderer's entire 240-frame grace period even under pressure.
inline constexpr uint32_t BusyRetention(bool tight, uint64_t total, uint64_t bytes, uint32_t normal) {
  if (tight && total >= (128ull << 20)) {
    if (bytes >= 65536 && normal > 240) return 240;
    if (bytes >= 16384 && normal > 324) return 324;
  }
  return Retain(tight, bytes, normal);
}
}  // namespace quest_sw_cache
