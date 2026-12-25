// Touch controller state as an Xbox 360 pad (no Vulkan / OpenXR types, so the
// input library can include it).
#pragma once

#include <cstdint>

namespace quest_xr {

// Touch controllers as an Xbox 360 pad (XInput button bits), published by the
// XR thread while the session is focused. Layout: A/B/X/Y, triggers -> LT/RT,
// grips -> LB/RB, sticks + clicks -> L3/R3, left menu tap -> Start; left menu
// held: left stick -> D-pad, X -> Back. debug.gta4.pad_inject <hex buttons>
// adds held buttons (unattended tests).
struct PadState {
  bool connected = false;
  uint16_t buttons = 0;
  uint8_t left_trigger = 0, right_trigger = 0;
  int16_t left_x = 0, left_y = 0, right_x = 0, right_y = 0;
  uint32_t packet = 0;
};
PadState ReadPad();
// The game's rumble (XInput motor speeds) for the Touch controllers.
void SetRumble(uint16_t left_motor, uint16_t right_motor);

}  // namespace quest_xr
