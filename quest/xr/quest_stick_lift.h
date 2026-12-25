// VR parity C5 (LOCOMOTION FREE RDR1): the left stick the game sees gets its dead zone lifted to RDR1's (std only;
// quest_xr.cpp Read() and the host test vr_c5_tests.cpp).
//
// RDR1 starts moving at |stick| >= 0.15 (vr/VrLocomotion.h stickDeadZone, radial). GTA IV's on-foot walk reads the stick
// PER AXIS (from the recomp; constants from the guest image):
//   sub_828CC9D0 (71.cpp:9058-9120)  pad byte b = (LX >> 8) + 128 (Y: the same, inverted with ~);
//   sub_822B7958 (14.cpp:9080)       n = clamp((b - 127.5) * (1 / 127.5), -1, 1); d = sub_828CAD78(n, 0.25) =
//                                    (|n| - 0.25) / 0.75 with the sign, 0 unless |n| > 0.25 (71.cpp:3992, strict >);
//                                    returns int(d * 127.5) truncated;
//   sub_823C78A0 (24.cpp, the player on-foot task: ints from the left-stick axes +2472 / +2496 via sub_822B7FC0 /
//                sub_822B8018) x, y = int / 120; moves only when sqrt(x^2 + y^2) > 0; then the move blend ratio is at
//                least 0.15 (0x82AA1B68), so any non-zero int walks.
// So one axis has to reach |n| > 0.25 AND int(d * 127.5) >= 1. A stick of 0.25 does not: 0.25 * 32767 = 8191 -> b 159
// -> n 0.247 (21:14, L02 stick 0.2 lifted radially to 0.25: our loco 0.60 m/s, the game |native| 0, the ped slid
// without a walk). A diagonal stick of up to 0.25 * sqrt(2) = 0.35 has no axis past the dead zone either.
//
// The lift: a stick with |s| >= from (RDR1 moving) whose larger axis is below `to` is scaled (direction kept) until its
// larger axis is exactly `to`. kGameAxisWalk = 0.27 gives int 3 on either sign (8847 -> b 162 -> n 0.2706 -> 3.5;
// -8847 -> b 93 -> -3.5), a margin over the int-1 edge. Sticks whose larger axis is already >= to and sticks below
// `from` are untouched, so every threshold above (RunHold 0.65 / 0.55: |s| >= 0.55 has an axis >= 0.389) reads the
// same stick as before. The lifted stick is at most to * sqrt(2) = 0.382 long.
// Below the game's dead zone the game's own direction snaps to the larger axis (the smaller one stays in its dead
// zone), as it did for every stick < 0.35 before; H1 (gta4_vr_loco.cpp) sets the heading from our stick anyway.
// from <= 0 or to <= from = off.
#pragma once

#include <algorithm>
#include <cmath>

namespace quest_stick {

inline constexpr float kGameAxisWalk = 0.27f;  // the larger axis the game needs to walk (see above)

inline void LiftDeadZone(float* x, float* y, float from, float to) {
  if (!(from > 0.0f) || !(to > from) || !std::isfinite(*x) || !std::isfinite(*y)) return;
  const float m = std::sqrt(*x * *x + *y * *y);
  if (m < from) return;
  const float a = std::max(std::fabs(*x), std::fabs(*y));
  if (a >= to) return;
  const float k = to / a;  // a >= m / sqrt(2) > 0
  *x *= k;
  *y *= k;
}

}  // namespace quest_stick
