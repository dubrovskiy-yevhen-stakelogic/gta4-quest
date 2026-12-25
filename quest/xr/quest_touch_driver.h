// The Touch controllers as the game's first Xbox 360 pad. Header-only
// rex::input::InputDriver over quest_xr::ReadPad(); registered first in
// rex::input::CreateDefaultInputSystem on Android. The input system merges it
// with the other drivers (OR buttons, max triggers / sticks), so a Bluetooth
// pad keeps working alongside.
#pragma once

#include <rex/input/input_driver.h>

#include "quest_pad.h"

namespace quest_xr {

using rex::X_RESULT;
using rex::X_STATUS;

class TouchInputDriver final : public rex::input::InputDriver {
 public:
  TouchInputDriver() : InputDriver(nullptr, 0) {}

  X_STATUS Setup() override { return X_STATUS_SUCCESS; }
  const char* trace_name() const override { return "quest-touch"; }

  X_RESULT GetCapabilities(uint32_t user_index, uint32_t /*flags*/,
                           rex::input::X_INPUT_CAPABILITIES* out_caps) override {
    if (user_index != 0 || !ReadPad().connected) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out_caps) {
      *out_caps = {};
      out_caps->type = 1;      // XINPUT_DEVTYPE_GAMEPAD
      out_caps->sub_type = 1;  // XINPUT_DEVSUBTYPE_GAMEPAD
      out_caps->flags = rex::input::X_INPUT_CAPS_WIRELESS;
      out_caps->gamepad.buttons = 0xF3FF;
      out_caps->gamepad.left_trigger = 255;
      out_caps->gamepad.right_trigger = 255;
      out_caps->gamepad.thumb_lx = 32767;
      out_caps->gamepad.thumb_ly = 32767;
      out_caps->gamepad.thumb_rx = 32767;
      out_caps->gamepad.thumb_ry = 32767;
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT GetState(uint32_t user_index, rex::input::X_INPUT_STATE* out_state) override {
    const PadState pad = ReadPad();
    if (user_index != 0 || !pad.connected) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out_state) {
      out_state->packet_number = pad.packet;
      out_state->gamepad.buttons = pad.buttons;
      out_state->gamepad.left_trigger = pad.left_trigger;
      out_state->gamepad.right_trigger = pad.right_trigger;
      out_state->gamepad.thumb_lx = pad.left_x;
      out_state->gamepad.thumb_ly = pad.left_y;
      out_state->gamepad.thumb_rx = pad.right_x;
      out_state->gamepad.thumb_ry = pad.right_y;
    }
    return X_ERROR_SUCCESS;
  }

  // The game's rumble goes to the Touch controllers (XR thread haptics).
  X_RESULT SetState(uint32_t user_index, rex::input::X_INPUT_VIBRATION* vibration) override {
    if (user_index != 0 || !ReadPad().connected) {
      SetRumble(0, 0);
      return X_ERROR_DEVICE_NOT_CONNECTED;
    }
    if (vibration) {
      SetRumble(uint16_t(vibration->left_motor_speed), uint16_t(vibration->right_motor_speed));
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT GetKeystroke(uint32_t user_index, uint32_t /*flags*/,
                        rex::input::X_INPUT_KEYSTROKE* /*out_keystroke*/) override {
    return user_index == 0 && ReadPad().connected ? X_ERROR_EMPTY
                                                  : X_ERROR_DEVICE_NOT_CONNECTED;
  }
};

}  // namespace quest_xr
