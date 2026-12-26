#pragma once
#ifndef NOVELTEA_CORE_STAGE_CONTROLLER_INPUT_HPP
#define NOVELTEA_CORE_STAGE_CONTROLLER_INPUT_HPP

#include "noveltea/core/domain_ids.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace noveltea::core {

struct StageControllerCursorImage {
    AssetId asset;
    std::uint32_t hotspot_x;
    std::uint32_t hotspot_y;
    bool operator==(const StageControllerCursorImage&) const = default;
};

using StageControllerCursor = std::variant<std::string, StageControllerCursorImage>;

struct StageControllerCursorSelection {
    std::uint64_t occurrence;
    StageControllerCursor cursor;
    bool operator==(const StageControllerCursorSelection&) const = default;
};

// Closed semantic input vocabulary. SDL keycodes and device identifiers never
// cross this boundary into controller Lua.
enum class StageControllerKey : std::uint8_t {
    Unknown,
    Left,
    Right,
    Up,
    Down,
    Space,
    Enter,
    Tab,
    Backspace,
    Escape,
    Shift,
    Ctrl,
    Alt,
    Home,
    End,
    PageUp,
    PageDown,
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    Digit0,
    Digit1,
    Digit2,
    Digit3,
    Digit4,
    Digit5,
    Digit6,
    Digit7,
    Digit8,
    Digit9,
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,
    GamepadSouth,
    GamepadEast,
    GamepadWest,
    GamepadNorth,
    GamepadDpadUp,
    GamepadDpadDown,
    GamepadDpadLeft,
    GamepadDpadRight,
    GamepadL1,
    GamepadR1,
    GamepadL2,
    GamepadR2,
    GamepadL3,
    GamepadR3,
    GamepadStart,
    GamepadSelect,
    Count
};

inline constexpr std::array<std::string_view, static_cast<std::size_t>(StageControllerKey::Count)>
    stage_controller_key_names{"",
                               "left",
                               "right",
                               "up",
                               "down",
                               "space",
                               "enter",
                               "tab",
                               "backspace",
                               "escape",
                               "shift",
                               "ctrl",
                               "alt",
                               "home",
                               "end",
                               "page_up",
                               "page_down",
                               "a",
                               "b",
                               "c",
                               "d",
                               "e",
                               "f",
                               "g",
                               "h",
                               "i",
                               "j",
                               "k",
                               "l",
                               "m",
                               "n",
                               "o",
                               "p",
                               "q",
                               "r",
                               "s",
                               "t",
                               "u",
                               "v",
                               "w",
                               "x",
                               "y",
                               "z",
                               "0",
                               "1",
                               "2",
                               "3",
                               "4",
                               "5",
                               "6",
                               "7",
                               "8",
                               "9",
                               "f1",
                               "f2",
                               "f3",
                               "f4",
                               "f5",
                               "f6",
                               "f7",
                               "f8",
                               "f9",
                               "f10",
                               "f11",
                               "f12",
                               "gamepad_south",
                               "gamepad_east",
                               "gamepad_west",
                               "gamepad_north",
                               "gamepad_dpad_up",
                               "gamepad_dpad_down",
                               "gamepad_dpad_left",
                               "gamepad_dpad_right",
                               "gamepad_l1",
                               "gamepad_r1",
                               "gamepad_l2",
                               "gamepad_r2",
                               "gamepad_l3",
                               "gamepad_r3",
                               "gamepad_start",
                               "gamepad_select"};

[[nodiscard]] constexpr bool is_gamepad_key(StageControllerKey key) noexcept
{
    return key >= StageControllerKey::GamepadSouth && key < StageControllerKey::Count;
}

[[nodiscard]] constexpr bool is_keyboard_key(StageControllerKey key) noexcept
{
    return key > StageControllerKey::Unknown && key < StageControllerKey::GamepadSouth;
}

[[nodiscard]] constexpr std::string_view stage_controller_key_name(StageControllerKey key) noexcept
{
    const auto index = static_cast<std::size_t>(key);
    return index < stage_controller_key_names.size() ? stage_controller_key_names[index]
                                                     : std::string_view{};
}

[[nodiscard]] constexpr StageControllerKey
stage_controller_key_from_name(std::string_view name) noexcept
{
    for (std::size_t i = 1; i < stage_controller_key_names.size(); ++i)
        if (stage_controller_key_names[i] == name)
            return static_cast<StageControllerKey>(i);
    return StageControllerKey::Unknown;
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_CONTROLLER_INPUT_HPP
