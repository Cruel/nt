#pragma once
#ifndef NOVELTEA_PRESENTATION_RUNTIME_LAYOUT_INPUT_POLICY_HPP
#define NOVELTEA_PRESENTATION_RUNTIME_LAYOUT_INPUT_POLICY_HPP

#include "noveltea/core/presentation_contracts.hpp"

#include <cstdint>
#include <optional>

namespace noveltea::presentation {

enum class GameplayInputDisposition : std::uint8_t {
    Eligible,
    BlockedByLayout,
};

struct RuntimeLayoutInputPolicyEvaluation {
    GameplayInputDisposition gameplay = GameplayInputDisposition::Eligible;
    std::optional<core::MountedLayoutInstanceId> governing_instance;
    core::LayoutInputMode governing_mode = core::LayoutInputMode::None;
};

struct RuntimeLayoutDismissal {
    core::MountedLayoutInstanceId instance;
    core::MountedLayoutOwner owner;
};

} // namespace noveltea::presentation

#endif // NOVELTEA_PRESENTATION_RUNTIME_LAYOUT_INPUT_POLICY_HPP
