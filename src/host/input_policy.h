#pragma once

#include <cstdint>
#include <string_view>

namespace longan {

enum class guest_input_mode { automatic, controller, keyboard_mouse, pad_as_mouse, virtual_cursor };
enum class guest_pad_route { physical, keyboard, disabled };

constexpr guest_input_mode parse_input_mode(std::string_view name) {
  if (name == "controller") return guest_input_mode::controller;
  if (name == "kbm") return guest_input_mode::keyboard_mouse;
  if (name == "pad2kbm") return guest_input_mode::pad_as_mouse;
  if (name == "virtual_cursor") return guest_input_mode::virtual_cursor;
  return guest_input_mode::automatic;
}

constexpr guest_input_mode resolve_input_mode(std::string_view defaults,
                                               std::string_view override) {
  const auto mode = parse_input_mode(override);
  return mode == guest_input_mode::automatic ? parse_input_mode(defaults) : mode;
}

constexpr guest_pad_route route_gamepads(guest_input_mode mode, bool any_physical,
                                          bool pad_as_mouse) {
  if (mode == guest_input_mode::keyboard_mouse || mode == guest_input_mode::virtual_cursor || pad_as_mouse)
    return guest_pad_route::disabled;
  if (mode == guest_input_mode::controller && !any_physical)
    return guest_pad_route::keyboard;
  return guest_pad_route::physical;
}

// Count a press or a new stick direction as activity. A held control should
// leave the launcher free to follow a more recent keyboard or mouse event.
constexpr std::uint32_t gamepad_activity_mask(std::uint16_t buttons, int lx,
                                               int ly, int rx, int ry,
                                               unsigned left_trigger,
                                               unsigned right_trigger) {
  const auto axis = [](int value) {
    return value < -20000 ? 1u : value > 20000 ? 2u : 0u;
  };
  return buttons | (axis(lx) << 16) | (axis(ly) << 18) | (axis(rx) << 20) |
         (axis(ry) << 22) | (left_trigger > 80 ? 1u << 24 : 0u) |
         (right_trigger > 80 ? 1u << 25 : 0u);
}

constexpr bool new_gamepad_activity(std::uint32_t previous, std::uint32_t current) {
  return (current & ~previous) != 0;
}

}  // namespace longan
