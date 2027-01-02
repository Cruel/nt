#pragma once
#ifndef NOVELTEA_CORE_PRESENTATION_KEYS_HPP
#define NOVELTEA_CORE_PRESENTATION_KEYS_HPP

#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/flow_handles.hpp"
#include "noveltea/core/session_operation_id.hpp"

#include <compare>
#include <cstdint>
#include <variant>

namespace noveltea::core {

using DesiredAudioInstanceId = StrongId<struct DesiredAudioInstanceTag>;
using PresentationEnvironmentInstanceId = StrongId<struct PresentationEnvironmentInstanceTag>;
using RenderSurfaceId = StrongId<struct RenderSurfaceIdTag>;

struct RoomVisitInstanceTag;
struct PresentationSessionTag;
struct ShellPresentationScopeTag;
using RoomVisitInstanceId = SessionSequence<RoomVisitInstanceTag>;
using PresentationSessionId = SessionSequence<PresentationSessionTag>;
using ShellPresentationScopeId = SessionSequence<ShellPresentationScopeTag>;

struct ScenePresentationOwner {
    FlowFrameId invocation;
    SceneId scene;
    auto operator<=>(const ScenePresentationOwner&) const = default;
};

struct DialoguePresentationOwner {
    FlowFrameId invocation;
    DialogueId dialogue;
    auto operator<=>(const DialoguePresentationOwner&) const = default;
};

struct CurrentRoomPresentationOwner {
    RoomVisitInstanceId visit;
    RoomId room;
    auto operator<=>(const CurrentRoomPresentationOwner&) const = default;
};

struct RoomPresentationOwner {
    RoomId room;
    auto operator<=>(const RoomPresentationOwner&) const = default;
};

struct SessionPresentationOwner {
    PresentationSessionId session;
    auto operator<=>(const SessionPresentationOwner&) const = default;
};

struct ShellPresentationOwner {
    ShellPresentationScopeId scope;
    auto operator<=>(const ShellPresentationOwner&) const = default;
};

struct ContinuousStagePresentationOwner {
    StageId stage;
    auto operator<=>(const ContinuousStagePresentationOwner&) const = default;
};

using PresentationOwner =
    std::variant<ScenePresentationOwner, DialoguePresentationOwner, CurrentRoomPresentationOwner,
                 RoomPresentationOwner, SessionPresentationOwner, ShellPresentationOwner,
                 ContinuousStagePresentationOwner>;

struct StageMountKey {
    PresentationOwner owner;
    StageMountSlotId slot;
    auto operator<=>(const StageMountKey&) const = default;
};

// A mounted Stage's named Surface Output, as a display addresses it.
struct StageSurfaceEndpoint {
    StageMountKey stage;
    RenderSurfaceId surface;
    bool operator==(const StageSurfaceEndpoint&) const = default;
};

[[nodiscard]] inline bool valid_dynamic_stage_owner(const PresentationOwner& owner)
{
    return std::holds_alternative<SessionPresentationOwner>(owner) ||
           std::holds_alternative<ScenePresentationOwner>(owner) ||
           std::holds_alternative<CurrentRoomPresentationOwner>(owner) ||
           std::holds_alternative<RoomPresentationOwner>(owner);
}

enum class PresentationAuthority : std::uint8_t {
    Gameplay,
    Shell,
};

inline PresentationAuthority presentation_authority(const PresentationOwner& owner) noexcept
{
    return std::holds_alternative<ShellPresentationOwner>(owner) ? PresentationAuthority::Shell
                                                                 : PresentationAuthority::Gameplay;
}

struct CharacterActorKey {
    CharacterId character;
    auto operator<=>(const CharacterActorKey&) const = default;
};

struct RoomCastActorKey {
    RoomId room;
    RoomCastEntryId entry;
    auto operator<=>(const RoomCastActorKey&) const = default;
};

struct SceneActorKey {
    ScenePresentationOwner owner;
    ActorSlotId slot;
    auto operator<=>(const SceneActorKey&) const = default;
};

struct ScopedActorKey {
    StrongId<struct ScopedActorInstanceTag> instance;
    auto operator<=>(const ScopedActorKey&) const = default;
};

using ActorPresentationKey =
    std::variant<CharacterActorKey, RoomCastActorKey, SceneActorKey, ScopedActorKey>;

struct DynamicRoomInteractableOccurrenceId {
    InteractableInstanceId interactable;
    auto operator<=>(const DynamicRoomInteractableOccurrenceId&) const = default;
};

using ResolvedRoomInteractableOccurrenceId =
    std::variant<RoomInteractableEntryId, DynamicRoomInteractableOccurrenceId>;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PRESENTATION_KEYS_HPP
