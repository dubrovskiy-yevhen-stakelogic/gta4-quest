// VR parity C5: the unattended-test stick injection debug.gta4.stick_inject "<lx> <ly> [<rx> <ry>]" of the XR pad (std
// only; quest_xr.cpp TouchPad::Read() and the host test vr_c5_tests.cpp).
//
// The injection replaces the Touch sticks at the point where OpenXR's thumbstick values enter Read(), so everything
// downstream sees it exactly like a real stick: quest_xr::Sticks() (the VR turn, the C5 / locomotion H1 / H2, the
// RunHold magnitude fallback), the head-relative rotation, the FREE RDR1 dead-zone lift and the game's pad. fix: the
// game's pad is only seen when PadState.connected is true (quest_touch_driver.h GetState returns
// X_ERROR_DEVICE_NOT_CONNECTED otherwise), and Read() set connected from the OpenXR actions' isActive alone, which is
// false while the controllers sleep on the charger. So the injected stick reached our loco (18:13: c5 mag 1.00, |vr|
// 1.75) but the game saw no pad (|native| 0, no walk / run animation). An injection in force now counts as connected.
// Without the prop (injecting == 0) the pad is exactly as before: connected = left_active || right_active.
// (debug.gta4.pad_inject axes, the other test path, replace the sticks only in ReadPad(): the game sees them, but
// quest_xr::Sticks() and so our loco do not - 19:13: |native| 5.1, c5 mag 0.00.)
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace quest_stick {

// Values parsed from the prop text: 0 = off (empty / unparsable / one number), 2 = left only, 4 = left + right.
// v[] is written by sscanf as far as it parses (the caller keeps it between reads; only the first `injecting` count).
inline int ParseStickInject(const char* text, float v[4]) {
  if (!text || !*text) return 0;
  const int n = std::sscanf(text, "%f %f %f %f", &v[0], &v[1], &v[2], &v[3]);
  return n >= 4 ? 4 : n >= 2 ? 2 : 0;
}

// One injected axis: clamped to -1..1, a non-finite value (sscanf takes "nan" / "inf") is the stick at rest.
inline float InjectAxis(float a) { return std::isfinite(a) ? std::clamp(a, -1.0f, 1.0f) : 0.0f; }

// Replaces the sticks read from OpenXR (left with >= 2 values, right with 4).
inline void ApplyStickInject(int injecting, const float v[4], float* lx, float* ly, float* rx, float* ry) {
  if (injecting >= 2) {
    *lx = InjectAxis(v[0]);
    *ly = InjectAxis(v[1]);
  }
  if (injecting >= 4) {
    *rx = InjectAxis(v[2]);
    *ry = InjectAxis(v[3]);
  }
}

// The XR pad's connected flag: a Touch controller's actions are active, or (tests only) a stick injection is in force,
// so the game reads the injected stick through the same pad as a real one.
inline bool PadConnected(bool left_active, bool right_active, int injecting) {
  return left_active || right_active || injecting >= 2;
}

}  // namespace quest_stick
