#pragma once
#ifndef NOVELTEA_CORE_STAGE_CONTROLLER_INPUT_HPP
#define NOVELTEA_CORE_STAGE_CONTROLLER_INPUT_HPP

#include "noveltea/core/domain_ids.hpp"

#include <algorithm>
#include <array>
#include <cmath>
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

enum class StageControllerAnalogAxis : std::uint8_t {
    Unknown,
    LeftX,
    LeftY,
    RightX,
    RightY,
    LeftTrigger,
    RightTrigger,
    Count
};

inline constexpr std::array<std::string_view,
                            static_cast<std::size_t>(StageControllerAnalogAxis::Count)>
    stage_controller_analog_axis_names{"",        "left_x",       "left_y",       "right_x",
                                       "right_y", "left_trigger", "right_trigger"};

[[nodiscard]] constexpr bool is_trigger_analog_axis(StageControllerAnalogAxis axis) noexcept
{
    return axis == StageControllerAnalogAxis::LeftTrigger ||
           axis == StageControllerAnalogAxis::RightTrigger;
}

[[nodiscard]] constexpr std::string_view
stage_controller_analog_axis_name(StageControllerAnalogAxis axis) noexcept
{
    const auto index = static_cast<std::size_t>(axis);
    return index < stage_controller_analog_axis_names.size()
               ? stage_controller_analog_axis_names[index]
               : std::string_view{};
}

[[nodiscard]] constexpr StageControllerAnalogAxis
stage_controller_analog_axis_from_name(std::string_view name) noexcept
{
    for (std::size_t i = 1; i < stage_controller_analog_axis_names.size(); ++i)
        if (stage_controller_analog_axis_names[i] == name)
            return static_cast<StageControllerAnalogAxis>(i);
    return StageControllerAnalogAxis::Unknown;
}

enum class StageControllerStick : std::uint8_t {
    Unknown,
    Left,
    Right,
    Count
};

inline constexpr std::array<std::string_view, static_cast<std::size_t>(StageControllerStick::Count)>
    stage_controller_stick_names{"", "left", "right"};

[[nodiscard]] constexpr std::string_view
stage_controller_stick_name(StageControllerStick stick) noexcept
{
    const auto index = static_cast<std::size_t>(stick);
    return index < stage_controller_stick_names.size() ? stage_controller_stick_names[index]
                                                       : std::string_view{};
}

[[nodiscard]] constexpr StageControllerStick
stage_controller_stick_from_name(std::string_view name) noexcept
{
    for (std::size_t i = 1; i < stage_controller_stick_names.size(); ++i)
        if (stage_controller_stick_names[i] == name)
            return static_cast<StageControllerStick>(i);
    return StageControllerStick::Unknown;
}

// Minimum deflection required to treat a connected gamepad as meaningfully active
// when selecting the most recently active device, ignoring resting stick/trigger drift.
inline constexpr float gamepad_active_stick_threshold = 0.2f;
inline constexpr float gamepad_active_trigger_threshold = 0.1f;

[[nodiscard]] constexpr float clamp_analog_axis(StageControllerAnalogAxis axis,
                                                float value) noexcept
{
    if (!(value == value))
        return 0.0f;
    if (is_trigger_analog_axis(axis))
        return std::clamp(value, 0.0f, 1.0f);
    return std::clamp(value, -1.0f, 1.0f);
}

[[nodiscard]] constexpr float normalize_gamepad_stick_axis(std::int16_t raw) noexcept
{
    if (raw >= 0)
        return static_cast<float>(raw) / 32767.0f;
    const float value = static_cast<float>(raw) / 32768.0f;
    return value < -1.0f ? -1.0f : value;
}

[[nodiscard]] constexpr float normalize_gamepad_trigger_axis(std::int16_t raw) noexcept
{
    if (raw <= 0)
        return 0.0f;
    const float value = static_cast<float>(raw) / 32767.0f;
    return value > 1.0f ? 1.0f : value;
}

[[nodiscard]] inline float apply_scalar_deadzone(float value, float deadzone,
                                                 bool signed_axis) noexcept
{
    if (!(value == value))
        return 0.0f;
    const float clamped =
        signed_axis ? std::clamp(value, -1.0f, 1.0f) : std::clamp(value, 0.0f, 1.0f);
    if (!(deadzone == deadzone) || deadzone <= 0.0f)
        return clamped;
    if (deadzone >= 1.0f)
        return 0.0f;
    const float magnitude = std::fabs(clamped);
    if (magnitude <= deadzone)
        return 0.0f;
    const float rescaled = std::clamp((magnitude - deadzone) / (1.0f - deadzone), 0.0f, 1.0f);
    return std::copysign(rescaled, clamped);
}

struct StageControllerStickValue {
    float x = 0.0f;
    float y = 0.0f;
    bool operator==(const StageControllerStickValue&) const = default;
};

[[nodiscard]] inline StageControllerStickValue apply_radial_deadzone(float x, float y,
                                                                     float deadzone) noexcept
{
    if (!(x == x) || !(y == y))
        return {};
    const double rx = std::clamp(static_cast<double>(x), -1.0, 1.0);
    const double ry = std::clamp(static_cast<double>(y), -1.0, 1.0);
    const double magnitude = std::hypot(rx, ry);
    if (magnitude == 0.0)
        return {};
    const double dz = (deadzone == deadzone && deadzone > 0.0)
                          ? std::min(static_cast<double>(deadzone), 1.0)
                          : 0.0;
    if (magnitude <= dz || dz >= 1.0)
        return {};
    // Clamp outer length to the unit circle so square-gate diagonals preserve direction
    // and never exceed unit magnitude while mapping [deadzone, 1] onto [0, 1].
    const double clamped_mag = std::min(magnitude, 1.0);
    const double rescaled_mag = dz > 0.0 ? (clamped_mag - dz) / (1.0 - dz) : clamped_mag;
    const double scale = rescaled_mag / magnitude;
    return {static_cast<float>(rx * scale), static_cast<float>(ry * scale)};
}

struct StageControllerAnalogState {
    std::array<float, static_cast<std::size_t>(StageControllerAnalogAxis::Count) - 1> values{};

    bool operator==(const StageControllerAnalogState&) const = default;

    void clear() noexcept { values.fill(0.0f); }

    [[nodiscard]] float get(StageControllerAnalogAxis axis) const noexcept
    {
        const auto index = static_cast<std::size_t>(axis);
        if (index == 0 || index >= static_cast<std::size_t>(StageControllerAnalogAxis::Count))
            return 0.0f;
        return values[index - 1];
    }

    void set(StageControllerAnalogAxis axis, float value) noexcept
    {
        const auto index = static_cast<std::size_t>(axis);
        if (index == 0 || index >= static_cast<std::size_t>(StageControllerAnalogAxis::Count))
            return;
        values[index - 1] = clamp_analog_axis(axis, value);
    }

    [[nodiscard]] StageControllerStickValue stick(StageControllerStick which) const noexcept
    {
        switch (which) {
        case StageControllerStick::Left:
            return {get(StageControllerAnalogAxis::LeftX), get(StageControllerAnalogAxis::LeftY)};
        case StageControllerStick::Right:
            return {get(StageControllerAnalogAxis::RightX), get(StageControllerAnalogAxis::RightY)};
        default:
            return {};
        }
    }

    [[nodiscard]] bool is_axis_active(StageControllerAnalogAxis axis) const noexcept
    {
        switch (axis) {
        case StageControllerAnalogAxis::LeftX:
        case StageControllerAnalogAxis::LeftY:
            return std::hypot(static_cast<double>(get(StageControllerAnalogAxis::LeftX)),
                              static_cast<double>(get(StageControllerAnalogAxis::LeftY))) >=
                   static_cast<double>(gamepad_active_stick_threshold);
        case StageControllerAnalogAxis::RightX:
        case StageControllerAnalogAxis::RightY:
            return std::hypot(static_cast<double>(get(StageControllerAnalogAxis::RightX)),
                              static_cast<double>(get(StageControllerAnalogAxis::RightY))) >=
                   static_cast<double>(gamepad_active_stick_threshold);
        case StageControllerAnalogAxis::LeftTrigger:
        case StageControllerAnalogAxis::RightTrigger:
            return get(axis) >= gamepad_active_trigger_threshold;
        default:
            return false;
        }
    }
};

// Live platform state. Never part of saves or Replay.
enum class StagePointerLockState : std::uint8_t {
    Released,
    Pending,
    Acquired,
    Denied,
};

enum class StagePointerLockReason : std::uint8_t {
    Requested,
    Granted,
    Unavailable,
    Escape,
    Focus,
    Blocked,
    Paused,
    Devtools,
    Refused,
    Browser,
};

[[nodiscard]] constexpr std::string_view
stage_pointer_lock_state_name(StagePointerLockState state) noexcept
{
    constexpr std::string_view names[] = {"released", "pending", "acquired", "denied"};
    return names[static_cast<std::size_t>(state)];
}

[[nodiscard]] constexpr std::string_view
stage_pointer_lock_reason_name(StagePointerLockReason reason) noexcept
{
    constexpr std::string_view names[] = {"requested", "granted", "unavailable", "escape",
                                          "focus",     "blocked", "paused",      "devtools",
                                          "refused",   "browser"};
    return names[static_cast<std::size_t>(reason)];
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_CONTROLLER_INPUT_HPP
