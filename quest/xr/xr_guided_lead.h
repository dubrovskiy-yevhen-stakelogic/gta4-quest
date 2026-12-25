#pragma once
#include <algorithm>
#include <cstdint>

namespace quest_sw_script {
// Loading can leave five periods of prediction in a guided camera.
// An uninterrupted run of already finished, mostly early pairs is
// direct evidence of excess lead. Never relax any take/pose check.
struct GuidedLead {
  unsigned count = 0, early = 0, ready_fourth = 0;
  int64_t session = 0, period = 0, carry = 0;
  bool Sample(int64_t active, int64_t t, int64_t ahead, bool eligible,
              bool supplied, int64_t early_ns) {
    if (!eligible || active <= 0 || t < 27000000 || t > 28500000 || !supplied) {
      ready_fourth = count = early = 0;
      return false;
    }
    if (session != active || period != t) {
      ready_fourth = count = early = 0;
      session = active;
      period = t;
    }
    // A recent, uninterrupted half second of already finished takes
    // is stronger evidence than an old slow p95 in a five-second report.
    ready_fourth = ahead == 4*t ? std::min(18u, ready_fourth+1) : 0;
    if (ahead != 5*t) {
      count = early = 0;
      return false;
    }
    early += early_ns >= t*3/4;
    if (++count < 18) return false;
    const bool shorten = early >= 14;
    count = early = 0;
    if (shorten) carry = t;
    return shorten;
  }

  // The new horizon is four periods. Blend out the fifth rather than
  // locating two poses at the same time on the boundary. Preserve a
  // minimum half-tick step for compressed runtime intervals where possible.
  int64_t Offset(int64_t t, int64_t ahead, int64_t pdt, int64_t previous_target,
                 int64_t normal, bool enabled) {
    if (!carry) return normal;
    if (!enabled || period != t || ahead != 4*t || pdt <= 0 || previous_target <= 0) {
      carry = 0;
      return normal;
    }
    const int64_t floor = previous_target - pdt - ahead + t/2;
    carry = std::clamp<int64_t>(std::max(carry-(t+3)/4, floor), 0, t);
    return std::max(normal,carry);
  }
};
}  // namespace quest_sw_script
