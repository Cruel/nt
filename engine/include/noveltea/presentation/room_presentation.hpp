#pragma once
#ifndef NOVELTEA_PRESENTATION_ROOM_PRESENTATION_HPP
#define NOVELTEA_PRESENTATION_ROOM_PRESENTATION_HPP

#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/runtime/runtime_world.hpp"

#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace noveltea::core {

class CompiledProject;
class SessionState;

enum class RoomPresentationResolveMode : std::uint8_t {
    ActiveVisit,
    StagedScene,
    SharedStageParticipant,
};

class RoomPresentationResolverCore final {
public:
    [[nodiscard]] Result<RoomPresentationResolution, Diagnostics>
    resolve(const RoomPresentationDefinitionView& definition,
            const RoomPresentationStateView& state, const RoomVisitContext& visit,
            RoomPresentationConditionTokenEvaluator evaluate,
            RoomPresentationTextTokenResolver resolve_text,
            RoomCompositionCallback* composition = nullptr) const;
};

class RoomPresentationResolver final {
public:
    [[nodiscard]] Result<RoomPresentationResolution, Diagnostics>
    resolve(const CompiledProject& project, const runtime::RuntimeWorld& world,
            const SessionState& state, const RoomVisitContext& visit,
            RoomPresentationConditionEvaluator evaluate, RoomPresentationTextResolver resolve_text,
            RoomCompositionCallback* composition = nullptr,
            RoomPresentationResolveMode mode = RoomPresentationResolveMode::ActiveVisit,
            std::span<const RoomPlacementId> shared_placements = {}) const;
};

[[nodiscard]] Result<PreparedRoomNavigationTarget, Diagnostics> prepare_room_navigation_target(
    const CompiledProject& project, const runtime::RuntimeWorld& world,
    const SessionState& settled_state, const RoomNavigationPreparationInput& input,
    RoomPresentationConditionEvaluator evaluate, RoomPresentationTextResolver resolve_text,
    RoomCompositionCallback* composition = nullptr);

} // namespace noveltea::core

#endif // NOVELTEA_PRESENTATION_ROOM_PRESENTATION_HPP
