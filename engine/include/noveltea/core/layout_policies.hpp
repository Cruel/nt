#pragma once
#ifndef NOVELTEA_CORE_LAYOUT_POLICIES_HPP
#define NOVELTEA_CORE_LAYOUT_POLICIES_HPP

#include "noveltea/core/compiled_types.hpp"
#include "noveltea/core/presentation_contracts.hpp"

namespace noveltea::core {

[[nodiscard]] inline MountedLayoutPolicy reserved_layout_policy(compiled::LayoutSlot slot,
                                                                bool visible = true) noexcept
{
    const PresentationPlane plane = slot == compiled::LayoutSlot::Overlay
                                        ? PresentationPlane::WorldOverlay
                                        : PresentationPlane::GameUi;
    return MountedLayoutPolicy{.plane = plane,
                               .local_order = 0,
                               .clock = LayoutClockDomain::Gameplay,
                               .input = LayoutInputMode::Normal,
                               .gameplay_pause = GameplayPausePolicy::Continue,
                               .visibility =
                                   visible ? LayoutVisibility::Visible : LayoutVisibility::Hidden,
                               .escape_dismissal = EscapeDismissalPolicy::Ignore,
                               .entrance_operation = std::nullopt,
                               .exit_operation = std::nullopt};
}

[[nodiscard]] inline MountedLayoutPolicy room_overlay_policy(
    std::int32_t order, bool visible,
    LayoutDuringModalActivity during_modal_activity = LayoutDuringModalActivity::Hide) noexcept
{
    return MountedLayoutPolicy{.plane = PresentationPlane::WorldOverlay,
                               .local_order = order,
                               .clock = LayoutClockDomain::Gameplay,
                               .input = LayoutInputMode::Normal,
                               .gameplay_pause = GameplayPausePolicy::Continue,
                               .visibility =
                                   visible ? LayoutVisibility::Visible : LayoutVisibility::Hidden,
                               .escape_dismissal = EscapeDismissalPolicy::Ignore,
                               .entrance_operation = std::nullopt,
                               .exit_operation = std::nullopt,
                               .during_modal_activity = during_modal_activity};
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_LAYOUT_POLICIES_HPP
