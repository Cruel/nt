#pragma once
#ifndef NOVELTEA_CORE_INPUT_ACTIONS_HPP
#define NOVELTEA_CORE_INPUT_ACTIONS_HPP

#include "noveltea/core/stage_controller_input.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/result.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core {

enum class DesktopWheelBinding {
    Up,
    Down
};
using DesktopInputBinding = std::variant<StageControllerKey, DesktopWheelBinding>;

struct InputBindingOverride {
    // nullopt inherits the device default; an empty vector explicitly unbinds it.
    std::optional<std::vector<DesktopInputBinding>> keyboard;
    std::optional<std::vector<StageControllerKey>> gamepad;
    bool operator==(const InputBindingOverride&) const = default;
};

using InputBindingOverrides = std::map<std::string, InputBindingOverride>;

enum class InputActionContext : std::uint8_t {
    None = 0,
    VN = 1,
    Shell = 2,
    Controller = 4,
    Modal = 8,
};

[[nodiscard]] constexpr InputActionContext operator|(InputActionContext a,
                                                     InputActionContext b) noexcept
{
    return static_cast<InputActionContext>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
}

[[nodiscard]] constexpr bool input_action_contexts_overlap(InputActionContext a,
                                                           InputActionContext b) noexcept
{
    return (static_cast<unsigned>(a) & static_cast<unsigned>(b)) != 0;
}

struct InputActionDefinition {
    std::string id;
    InputActionContext contexts = InputActionContext::None;
    InputBindingOverride defaults;
    bool essential = false;
    bool allows_wheel = false;
};

using InputActionCatalog = std::vector<InputActionDefinition>;
// Project declarations cannot alter engine actions, routing tiers or wheel policy.
using ProjectInputActions = std::map<std::string, InputBindingOverride>;

[[nodiscard]] InputActionCatalog builtin_input_actions();
[[nodiscard]] Result<InputActionCatalog, Diagnostics>
build_input_action_catalog(const ProjectInputActions& declarations);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_INPUT_ACTIONS_HPP
