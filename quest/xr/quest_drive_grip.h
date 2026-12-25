// driving: who owns a Touch grip squeeze while the player drives with VR DRIVE on, the wheel or the pad's LB / RB. Pure
// (no OpenXR), shared by quest_xr.cpp (TouchPad::Read) and the host test quest/vr/tests/vr_drive_tests.cpp.
//
// The game thread (gta4_vr_drive.cpp) publishes per hand: GRAB = that hand holds the rim; BAND = the hand is in the rim
// band AND its grab latch could grab the squeeze starting now (armed, not held). The XR thread's LB / RB edge (grip > 0.6)
// comes before the latch's grab (>= 0.65, a game frame later), so a squeeze whose edge sees BAND is claimed for the wheel
// (masked) — but only until it either grabs or can no longer grab: BAND gone without GRAB (the latch spent the squeeze,
// the hand left the band) or no GRAB within timeout_ms gives the squeeze back as LB / RB for the rest of the press.
// A squeeze whose edge sees neither flag is LB / RB, as before (a handbrake press near the wheel was eaten).
#pragma once

#include <cstdint>

namespace quest_drive_grip {

constexpr uint32_t kGrabL = 1u, kGrabR = 2u, kBandL = 4u, kBandR = 8u;
// While a hand holds the wheel, A is sent as the handbrake button instead. GTA IV's in-car handbrake is RB and LB is
// drive-by FIRE (upstream gta4-recomp/src/input/context_touch_layout.cpp vehicle layout and
// tests/unit/input/context_touch_layout_test.cpp; the old default LB came from a wrong CONTROLS.md row).
// debug.gta4.vr_drive_hb 2 = RB (default, gta4_vr_drive.cpp), 1 = LB, 0 = A unchanged.
constexpr uint32_t kHandbrakeLB = 16u, kHandbrakeRB = 32u;
// C1: the player drives a car with VR DRIVE = WHEEL (debug.gta4.vr_drive_car_grips 1, default). As in the San Andreas
// VR port, a grip is then never a pad button: it only grabs the wheel (SA VrCamera.cpp:4726-4745 writes no shoulder
// button for a grip; SA Driving.cpp:1918-1923
// OnGetHandBrake: in a vehicle the handbrake is Touch A). So: both grips masked from LB / RB for the whole press (a
// squeeze that misses the rim, comes late or is spent is no longer the handbrake = the car does not brake when a hand
// reaches for the wheel), A = the handbrake button (vr_drive_hb) whether a hand holds the wheel or not, and drive-by
// FIRE (LB in GTA IV) = SA's DEFAULT drive-by: B with exactly one grip squeezed (>= 0.55, the other < 0.55).
constexpr uint32_t kOwnGrips = 64u;
// The phone is up: A selects / answers, B goes back / hangs up. The game does the same: its pad-A handbrake (action 45) is off
// while the phone exists (sub_82378E20). The grips stay masked.
constexpr uint32_t kPhone = 512u;
constexpr uint32_t kPhoneCall = 1024u;  // a call runs (kPhone set too): A is the handbrake as well
constexpr uint16_t kPadLB = 0x0100, kPadRB = 0x0200, kPadA = 0x1000, kPadB = 0x2000;  // XInput

struct GripOwner {
  bool prev = false;     // the grip's LB / RB latch at the last poll
  bool owned = false;    // this squeeze is claimed by the wheel
  bool grabbed = false;  // ... and the wheel grabbed it
  int64_t edge_ms = 0;
  uint32_t given_back = 0;  // claimed squeezes handed back as LB / RB
  // down: the grip's LB / RB latch now; band / grab: this hand's flags. Returns true when LB / RB must be masked.
  bool Update(bool down, bool band, bool grab, int64_t now_ms, int64_t timeout_ms = 150) {
    if (down && !prev) {
      owned = band || grab;
      grabbed = grab;
      edge_ms = now_ms;
    }
    prev = down;
    if (!down) {
      owned = grabbed = false;
      return grab;
    }
    if (owned && grab) grabbed = true;
    if (owned && !grabbed && (!band || now_ms - edge_ms > timeout_ms)) {
      owned = false;
      ++given_back;
    }
    return owned || grab;
  }
};

// The pad buttons with the wheel's A -> handbrake mapping: while a hand holds the wheel (drive_on), and (C1) whenever
// the car owns the grips (kOwnGrips: SA, A is the handbrake in a vehicle).
inline uint16_t HandbrakeButtons(uint16_t buttons, bool drive_on, uint32_t flags) {
  if (!(drive_on || (flags & kOwnGrips)) || !(buttons & kPadA)) return buttons;
  const uint16_t to = (flags & kHandbrakeLB) ? kPadLB : (flags & kHandbrakeRB) ? kPadRB : uint16_t(0);
  if (!to) return buttons;
  return uint16_t((buttons & ~kPadA) | to);
}

// C1: does the car own the grips? VR DRIVE = WHEEL, debug.gta4.vr_drive_car_grips 1, in a vehicle, its driver, a car (the
// wheel's gate bits 1 / 8 / 16 / 32 clear; first person, control, the menu and the wheel fit do not matter: a grip in the
// driver's seat is never the handbrake). Bikes, boats, passengers, VR DRIVE OFF, car_grips 0: the grips stay LB / RB.
inline bool CarOwnsGrips(bool vr_drive, bool car_grips, bool in_vehicle, bool driver, bool car) {
  return vr_drive && car_grips && in_vehicle && driver && car;
}
// C1: the grip's LB / RB mask for one hand: the wheel's claim (GripOwner) or, with kOwnGrips, always.
inline bool GripMasked(bool owner_mask, uint32_t flags) { return owner_mask || (flags & kOwnGrips) != 0; }
// C1: SA's DEFAULT drive-by (VrCamera.cpp:4726-4745, "ported verbatim" there from Vice City): B with exactly one grip
// squeezed (>= 0.55, the other < 0.55) fires; GTA IV's drive-by FIRE is LB, so that B becomes LB. Both grips or none:
// B stays B. Only while the car owns the grips.
inline uint16_t DriveByButtons(uint16_t buttons, uint32_t flags, float grip_l, float grip_r) {
  if (!(flags & kOwnGrips) || !(buttons & kPadB)) return buttons;
  const bool left = grip_l >= 0.55f && grip_r < 0.55f;
  const bool right = grip_r >= 0.55f && grip_l < 0.55f;
  if (!left && !right) return buttons;
  return uint16_t((buttons & ~kPadB) | kPadLB);
}

// (REPORT 2.1 "A dead in the VR menu in the driver's seat"): TouchPad::Read gave the VR menu the pad AFTER the C1
// remaps, so with kOwnGrips the menu saw RB instead of A (no row ever activated: RECENTER, cheats, SAVE / GO TO) and,
// with one grip squeezed, LB instead of B (no back). Now:
//  * the menu reads the REAL buttons (Touch buttons, the grips' unmasked LB / RB, the MENU layer; no C1 remap);
//  * the game gets the C1 remaps (GameButtons) only when the menu did not take the input;
//  * a press the menu took is kept from the game until it is released (MenuCarry): the B that closed the menu (with a
//    grip squeezed = drive-by FIRE), the A that activated the last row (= the handbrake), the 120 ms Start of the MENU tap
//    that closed it (= the game's pause menu) no longer leak into the game after the close.
// Outside the menu nothing changes: the C1 rules above (grips never LB / RB, A = handbrake, B + one grip = drive-by).
inline uint16_t GameButtons(uint16_t real, bool drive_on, uint32_t flags, float grip_l, float grip_r) {
  if (flags & kPhone) return real;
  return HandbrakeButtons(DriveByButtons(real, flags, grip_l, grip_r), drive_on, flags);
}
struct MenuCarry {
  uint16_t held = 0;  // the buttons down when the menu last took the input, until each is released
  void Took(uint16_t real) { held = real; }
  uint16_t Pass(uint16_t real) {
    held = uint16_t(held & real);
    return uint16_t(real & ~held);
  }
};
// The phone in a vehicle (kPhone): A / B go to it unchanged. A press that began before it came up (A = handbrake) does not
// select in it, and the press that closed it is not the handbrake / drive-by afterwards: kept from the game until released.
struct PhoneCarry {
  bool up = false;
  MenuCarry before, after;
  uint16_t Step(uint16_t real, bool drive_on, uint32_t flags, float grip_l, float grip_r) {
    constexpr uint16_t kAB = kPadA | kPadB;
    const bool now = (flags & kPhone) != 0;
    if (now && !up) before.Took(uint16_t(real & kAB));
    up = now;
    if (now) {
      after.Took(uint16_t(real & kAB));
      const uint16_t out = before.Pass(real);
      // the handbrake: held when the phone came up, or during a call (the game's own pad-A handbrake is off then)
      const uint16_t brake = uint16_t((before.held | ((flags & kPhoneCall) ? real : 0)) & kPadA);
      return uint16_t(out | (brake ? HandbrakeButtons(kPadA, drive_on, flags) & ~kPadA : 0));
    }
    return GameButtons(after.Pass(real), drive_on, flags, grip_l, grip_r);
  }
};
// The grip of the hand that holds the phone is no pad button: from kPhone until that squeeze is released.
struct PhoneGrip {
  bool held = false;
  bool Step(bool down, uint32_t flags) {
    held = down && (held || (flags & kPhone) != 0);
    return held;
  }
};
// One pad read: `menu(buttons)` gets the real buttons and returns true when the menu took the input (open); the result
// is the game's buttons (0 while the menu takes the input: the caller sends an idle pad).
struct PadRoute {
  MenuCarry carry;
  PhoneCarry phone;
  template <class Menu>
  uint16_t Step(uint16_t real, bool drive_on, uint32_t flags, float grip_l, float grip_r, Menu&& menu) {
    if (menu(real)) {
      carry.Took(real);
      return 0;
    }
    return phone.Step(carry.Pass(real), drive_on, flags, grip_l, grip_r);
  }
};

}  // namespace quest_drive_grip
