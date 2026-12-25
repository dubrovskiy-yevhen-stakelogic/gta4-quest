// PHONE AND RADIO ON ONE BUTTON. The Xbox pad's D-pad needed MENU + the left stick, both under one thumb. In a vehicle:
// X tap = phone (D-pad up, as on foot), X held = lights (the stock X), right stick left / right = radio. With the
// phone's menu up, in a vehicle and on foot: the right stick = D-pad (the hand that holds the phone; A / B are on it).
// Pure (no OpenXR): quest_xr.cpp TouchPad::Read and quest/vr/tests/vr_car_phone_tests.cpp.
#pragma once
#include <cmath>
#include <cstdint>

namespace quest_car_pad {

// The game's side (gta4_vr_car_phone.cpp, every player update; older than 250 ms = 0 = the stock pad).
constexpr uint32_t kVehicle = 1u;    // the player sits in a vehicle and has control
constexpr uint32_t kPhoneUp = 2u;    // the phone is out (a call too): X is the stock X
constexpr uint32_t kPhoneMenu = 4u;  // ... and no call runs: the right stick moves in it
constexpr uint32_t kDriveBy = 8u;    // shooting from any seat: the right stick and X are the game's
constexpr uint32_t kRadio = 16u;     // the right stick is free for the radio (a first person view that the stick does not turn)
constexpr uint32_t kPhoneCam = 32u;  // the phone's camera: the right stick zooms and turns
constexpr uint32_t kRinging = 64u;   // it rings (or a ringtone plays in its menu): the turn keeps X, the menu has up / down
constexpr uint16_t kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008, kX = 0x4000;  // XInput

// The right stick as a D-pad.
struct Stick {
  static constexpr float kPush = 0.65f, kRelease = 0.4f;
  int mode = 0;       // 0 the game's / the turn's, 1 phone menu, 2 radio on X, 3 radio on Y (TURN IN CAR owns X), 4 ringing
  bool hold = false;  // the phone menu closed with the stick pushed: no snap turn from that push
  bool armed = true;  // a stick already pushed when the mode changes does nothing until it was let go
  uint16_t dir = 0;
  // Returns the D-pad bits; the axes taken from the stick are zeroed.
  uint16_t Step(uint32_t ctx, bool turn_in_car, float* x, float* y) {
    const bool radio = (ctx & kVehicle) && (ctx & kRadio) && !(ctx & kDriveBy);
    const int m = (ctx & kPhoneCam) ? 0 : (ctx & kPhoneMenu) ? ((ctx & kRinging) ? 4 : 1) : !radio ? 0 : turn_in_car ? 3 : 2;
    const float big = std::fmax(std::fabs(*x), std::fabs(*y));
    if (m != mode) {
      hold = m == 0 && (mode == 1 || hold);
      mode = m;
      armed = false;
      dir = 0;
    }
    if (!mode) {
      hold = hold && big >= kRelease;
      if (hold) *x = *y = 0.0f;
      return 0;
    }
    const float ax = mode >= 3 ? 0.0f : *x, ay = mode == 2 ? 0.0f : *y;  // the axes this mode owns
    if (dir) {
      const float along = dir == kRight ? ax : dir == kLeft ? -ax : dir == kUp ? ay : -ay;
      if (along < kRelease) dir = 0;
    }
    if (!armed) {
      armed = big < kRelease;
    } else if (!dir && big > kPush) {
      if (std::fabs(ax) == big) dir = ax > 0.0f ? kRight : kLeft;
      if (std::fabs(ay) == big) dir = ay > 0.0f ? kUp : kDown;
    }
    if (mode < 3) *x = 0.0f;
    if (mode != 2) *y = 0.0f;
    if (mode == 3) return dir == kUp ? kRight : dir == kDown ? kLeft : uint16_t(0);
    return dir;
  }
};

// X in a vehicle: a tap = D-pad up for kPulseMs, held from kHoldMs until released = the stock X, never for less than
// kLightsMs (the game's lights want 400 ms of it; its shorter press is "next weapon"). With the phone out X does nothing.
struct XButton {
  static constexpr int64_t kHoldMs = 300, kPulseMs = 120, kLightsMs = 480;
  enum State : uint8_t { kIdle, kPending, kStock, kDead } state = kIdle;
  int64_t since = 0, pulse_until = 0, lights_until = 0;
  uint16_t Step(uint32_t ctx, uint16_t buttons, int64_t now) {
    const bool down = (buttons & kX) != 0;
    const bool mine = (ctx & kVehicle) && !(ctx & (kPhoneUp | kDriveBy));
    if (!down) {
      if (state == kPending && mine) pulse_until = now + kPulseMs;
      state = kIdle;
    } else if (state == kIdle) {
      state = mine ? kPending : (ctx & kVehicle) && !(ctx & kDriveBy) ? kDead : kStock;
      since = now;
    } else if (state == kPending) {
      if (!mine) state = kDead;  // got out, the phone rang: that press is nobody's
      else if (now - since >= kHoldMs) state = kStock, lights_until = now + kLightsMs;
    }
    if (state != kStock) buttons = uint16_t(buttons & ~kX);
    if (now < lights_until && mine) buttons |= kX;
    if (now < pulse_until) buttons |= kUp;
    return buttons;
  }
  void Lost(uint16_t buttons) {  // a menu took the pad
    state = (buttons & kX) ? kDead : kIdle;
    pulse_until = lights_until = 0;
  }
};

}  // namespace quest_car_pad
