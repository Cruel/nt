#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_COMMANDS_HPP
#define NOVELTEA_RUNTIME_RUNTIME_COMMANDS_HPP

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_diagnostic_context.hpp"
#include "noveltea/core/runtime_world_types.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/runtime/runtime_command_types.hpp"
#include "noveltea/runtime/runtime_identity.hpp"

#include <chrono>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::runtime {

struct MoveInteractableCommand {
    core::InteractableInstanceId interactable;
    core::compiled::InteractableLocation target;
    bool require_drop = false;
    std::optional<core::DropSelection> drop = std::nullopt;
    bool operator==(const MoveInteractableCommand&) const = default;
};

struct SetInteractableWorldStateCommand {
    core::InteractableInstanceId interactable;
    std::optional<core::compiled::InteractableLocation> location;
    std::optional<bool> enabled;
    std::optional<bool> visible;
    bool operator==(const SetInteractableWorldStateCommand&) const = default;
};

struct SetCharacterWorldStateCommand {
    core::CharacterId character;
    std::optional<core::CharacterWorldLocation> location;
    std::optional<bool> enabled;
    std::optional<bool> visible;
    bool operator==(const SetCharacterWorldStateCommand&) const = default;
};

struct NavigateRoomCommand {
    core::compiled::RoomExitRef exit;
    core::RoomId target;
    [[nodiscard]] bool operator==(const NavigateRoomCommand& other) const
    {
        return exit.room == other.exit.room && exit.exit_id == other.exit.exit_id &&
               target == other.target;
    }
};

struct StartTransientSceneCommand {
    core::SceneId scene;
    auto operator<=>(const StartTransientSceneCommand&) const = default;
};

struct StartTransientDialogueCommand {
    core::DialogueId dialogue;
    auto operator<=>(const StartTransientDialogueCommand&) const = default;
};

struct CallChildSceneCommand {
    core::SceneId scene;
    auto operator<=>(const CallChildSceneCommand&) const = default;
};

struct StartDetachedSceneCommand {
    core::SceneId scene;
    std::vector<core::compiled::SceneInputBinding> inputs;
    core::compiled::DetachedSceneOwner owner = core::compiled::DetachedSceneOwner::Flow;
    bool operator==(const StartDetachedSceneCommand&) const = default;
};

struct CallChildDialogueCommand {
    core::DialogueId dialogue;
    std::optional<core::DialogueBlockId> start_block;
    auto operator<=>(const CallChildDialogueCommand&) const = default;
};

struct TailReplaceFlowCommand {
    core::FlowTarget target;
    bool operator==(const TailReplaceFlowCommand&) const = default;
};

struct RequestAutosaveCommand {
    auto operator<=>(const RequestAutosaveCommand&) const = default;
};

struct UpsertBackgroundOverrideCommand {
    core::DesiredBackgroundOverride value;
    bool operator==(const UpsertBackgroundOverrideCommand&) const = default;
};
struct RemoveBackgroundOverrideCommand {
    core::PresentationOwner owner;
    bool operator==(const RemoveBackgroundOverrideCommand&) const = default;
};
struct UpsertActorPresentationCommand {
    core::DesiredActorPresentation value;
    bool operator==(const UpsertActorPresentationCommand&) const = default;
};
struct RemoveActorPresentationCommand {
    core::ActorPresentationKey key;
    core::PresentationOwner owner;
    bool operator==(const RemoveActorPresentationCommand&) const = default;
};
struct UpsertPresentationPropCommand {
    core::DesiredPresentationProp value;
    bool operator==(const UpsertPresentationPropCommand&) const = default;
};
struct RemovePresentationPropCommand {
    core::PresentationPropInstanceId instance;
    core::PresentationOwner owner;
    bool operator==(const RemovePresentationPropCommand&) const = default;
};
struct UpsertPresentationEnvironmentCommand {
    core::DesiredPresentationEnvironment value;
    bool operator==(const UpsertPresentationEnvironmentCommand&) const = default;
};
struct RemovePresentationEnvironmentCommand {
    core::PresentationEnvironmentInstanceId instance;
    core::PresentationOwner owner;
    bool operator==(const RemovePresentationEnvironmentCommand&) const = default;
};
struct RemovePresentationEnvironmentsByStopKeyCommand {
    core::PresentationEnvironmentStopKey stop_key;
    core::PresentationOwner owner;
    bool operator==(const RemovePresentationEnvironmentsByStopKeyCommand&) const = default;
};

struct UpsertMotionSelectionCommand {
    core::DesiredMotionSelection value;
    bool operator==(const UpsertMotionSelectionCommand&) const = default;
};
struct RemoveMotionSelectionCommand {
    core::MotionSelectionTarget target;
    core::PresentationOwner owner;
    bool operator==(const RemoveMotionSelectionCommand&) const = default;
};

struct UpsertMaterialSelectionCommand {
    core::DesiredMaterialSelection value;
    bool operator==(const UpsertMaterialSelectionCommand&) const = default;
};
struct RemoveMaterialSelectionCommand {
    core::MaterialSelectionTarget target;
    core::PresentationOwner owner;
    bool operator==(const RemoveMaterialSelectionCommand&) const = default;
};
struct UpsertMaterialParameterCommand {
    core::DesiredMaterialParameter value;
    bool operator==(const UpsertMaterialParameterCommand&) const = default;
};
struct RemoveMaterialParameterCommand {
    core::MaterialParameterTarget occurrence;
    core::PresentationOwner owner;
    core::MaterialId material;
    std::string parameter;
    bool operator==(const RemoveMaterialParameterCommand&) const = default;
};
struct UpsertPostprocessEffectCommand {
    core::DesiredPostprocessEffect value;
    bool operator==(const UpsertPostprocessEffectCommand&) const = default;
};
struct RemovePostprocessEffectCommand {
    core::PostprocessEffectInstanceId instance;
    core::PresentationOwner owner;
    bool operator==(const RemovePostprocessEffectCommand&) const = default;
};
struct UpsertDesiredAudioCommand {
    core::DesiredAudioInstance value;
    bool operator==(const UpsertDesiredAudioCommand&) const = default;
};
struct RemoveDesiredAudioCommand {
    core::DesiredAudioInstanceId instance;
    core::PresentationOwner owner;
    bool operator==(const RemoveDesiredAudioCommand&) const = default;
};
struct RemoveDesiredAudioPurposeCommand {
    core::compiled::AudioPurpose purpose;
    core::PresentationOwner owner;
    bool operator==(const RemoveDesiredAudioPurposeCommand&) const = default;
};
struct UpsertDesiredAudioFilterCommand {
    core::DesiredAudioFilter value;
    std::uint32_t fade_ms = 0;
    bool operator==(const UpsertDesiredAudioFilterCommand&) const = default;
};
struct RemoveDesiredAudioFilterCommand {
    core::PresentationOwner owner;
    core::AudioFilterTarget target;
    std::optional<core::AudioFilterKind> kind;
    std::uint32_t fade_ms = 0;
    bool operator==(const RemoveDesiredAudioFilterCommand&) const = default;
};
struct UpsertMountedStageCommand {
    core::DesiredMountedStage value;
    bool operator==(const UpsertMountedStageCommand&) const = default;
};
struct RemoveMountedStageCommand {
    core::StageMountKey key;
    bool operator==(const RemoveMountedStageCommand&) const = default;
};
struct UpsertMountedLayoutCommand {
    core::DesiredMountedLayout value;
    std::optional<LayoutFadeRequest> entrance;
    bool operator==(const UpsertMountedLayoutCommand&) const = default;
};
struct RemoveMountedLayoutCommand {
    core::MountedLayoutPresentationKey key;
    core::PresentationOwner owner;
    std::optional<LayoutFadeRequest> exit;
    bool operator==(const RemoveMountedLayoutCommand&) const = default;
};
struct SetReservedLayoutCommand {
    core::PresentationOwner owner;
    core::compiled::LayoutSlot slot;
    core::LayoutId layout;
    bool operator==(const SetReservedLayoutCommand&) const = default;
};

struct SetStageNodeTransformCommand {
    core::StageOccurrenceId occurrence;
    core::StageNodeKey key;
    core::TransformOverride transform;
    bool operator==(const SetStageNodeTransformCommand&) const = default;
};

struct ApplyModelPlaybackCommand {
    core::StageOccurrenceId occurrence;
    core::StageNodeKey key;
    core::compiled::ModelPlaybackCommand command;
    bool operator==(const ApplyModelPlaybackCommand&) const = default;
};
struct SetStageParametersCommand {
    core::StageOccurrenceId occurrence;
    core::StageNodeKey key;
    core::StageParameterOverride patch;
    bool operator==(const SetStageParametersCommand&) const = default;
};
struct SetStageAudioCommand {
    core::StageOccurrenceId occurrence;
    core::StageNodeKey key;
    core::StageAudioWrite write;
    bool operator==(const SetStageAudioCommand&) const = default;
};
struct SetParticleEmittingCommand {
    core::StageOccurrenceId occurrence;
    core::StageNodeKey key;
    std::optional<bool> emitting;
    bool operator==(const SetParticleEmittingCommand&) const = default;
};
struct SetCompositionInputsCommand {
    core::StageOccurrenceId occurrence;
    core::StageNodeKey key;
    CompositionInputChange change;
    StageChangeTiming timing;
    // Resumes when the easing ends.
    std::optional<SuspendedScript> script;
    bool operator==(const SetCompositionInputsCommand&) const = default;
};
struct ChangeStageTransformCommand {
    core::StageOccurrenceId occurrence;
    core::StageNodeKey key;
    core::StageTransformChange change;
    StageChangeTiming timing;
    // Resumes when the easing ends.
    std::optional<SuspendedScript> script;
    bool operator==(const ChangeStageTransformCommand&) const = default;
};
struct SelectStageCameraCommand {
    // The first Node of the Stage, which identifies this mounting of the slot.
    core::StageOccurrenceId occurrence;
    StageCameraChange change;
    StageChangeTiming timing;
    // Resumes when the blend ends.
    std::optional<SuspendedScript> script;
    bool operator==(const SelectStageCameraCommand&) const = default;
};
struct SetStageLightCommand {
    core::StageOccurrenceId occurrence;
    core::StageNodeKey key;
    core::LightOverride patch;
    bool operator==(const SetStageLightCommand&) const = default;
};

using DeferredRuntimeCommandPayloadVariant = std::variant<
    MoveInteractableCommand, SetInteractableWorldStateCommand, SetCharacterWorldStateCommand,
    NavigateRoomCommand, StartTransientSceneCommand, StartTransientDialogueCommand,
    CallChildSceneCommand, StartDetachedSceneCommand, CallChildDialogueCommand,
    TailReplaceFlowCommand, RequestAutosaveCommand, UpsertBackgroundOverrideCommand,
    RemoveBackgroundOverrideCommand, UpsertActorPresentationCommand, RemoveActorPresentationCommand,
    UpsertPresentationPropCommand, RemovePresentationPropCommand,
    UpsertPresentationEnvironmentCommand, RemovePresentationEnvironmentCommand,
    RemovePresentationEnvironmentsByStopKeyCommand, UpsertMaterialSelectionCommand,
    RemoveMaterialSelectionCommand, UpsertMotionSelectionCommand, RemoveMotionSelectionCommand,
    UpsertMaterialParameterCommand, RemoveMaterialParameterCommand, UpsertPostprocessEffectCommand,
    RemovePostprocessEffectCommand, UpsertDesiredAudioCommand, RemoveDesiredAudioCommand,
    RemoveDesiredAudioPurposeCommand, UpsertDesiredAudioFilterCommand,
    RemoveDesiredAudioFilterCommand, UpsertMountedLayoutCommand, RemoveMountedLayoutCommand,
    SetReservedLayoutCommand, SetStageNodeTransformCommand, UpsertMountedStageCommand,
    RemoveMountedStageCommand, ApplyModelPlaybackCommand, SetStageLightCommand,
    SetStageParametersCommand, SetStageAudioCommand, SetParticleEmittingCommand,
    SetCompositionInputsCommand, ChangeStageTransformCommand, SelectStageCameraCommand>;

struct DeferredRuntimeCommandPayload {
    DeferredRuntimeCommandPayloadVariant value;

    ~DeferredRuntimeCommandPayload();
    DeferredRuntimeCommandPayload(const DeferredRuntimeCommandPayload&);
    DeferredRuntimeCommandPayload& operator=(const DeferredRuntimeCommandPayload&);
    DeferredRuntimeCommandPayload(DeferredRuntimeCommandPayload&&) noexcept;
    DeferredRuntimeCommandPayload& operator=(DeferredRuntimeCommandPayload&&) noexcept;

    template<class T>
        requires(!std::same_as<std::remove_cvref_t<T>, DeferredRuntimeCommandPayload>) &&
                std::constructible_from<DeferredRuntimeCommandPayloadVariant, T>
    DeferredRuntimeCommandPayload(T&& alternative) : value(std::forward<T>(alternative))
    {
    }

    template<class T> [[nodiscard]] bool holds() const noexcept
    {
        return std::holds_alternative<T>(value);
    }
    template<class T> [[nodiscard]] T* get_if() noexcept { return std::get_if<T>(&value); }
    template<class T> [[nodiscard]] const T* get_if() const noexcept
    {
        return std::get_if<T>(&value);
    }
    template<class T> [[nodiscard]] T& get() & { return std::get<T>(value); }
    template<class T> [[nodiscard]] const T& get() const& { return std::get<T>(value); }
    template<class T> [[nodiscard]] T&& get() && { return std::get<T>(std::move(value)); }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) &
    {
        return std::visit(std::forward<Visitor>(visitor), value);
    }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) const&
    {
        return std::visit(std::forward<Visitor>(visitor), value);
    }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) &&
    {
        return std::visit(std::forward<Visitor>(visitor), std::move(value));
    }
    [[nodiscard]] std::size_t index() const noexcept { return value.index(); }

    [[nodiscard]] bool operator==(const DeferredRuntimeCommandPayload&) const;
};

struct DeferredRuntimeCommand {
    RuntimeCommandSequence sequence;
    RuntimeSourceContext source;
    DeferredRuntimeCommandPayload payload;
    bool operator==(const DeferredRuntimeCommand&) const = default;
};

struct DeferredRuntimeCommandRequest {
    RuntimeSourceContext source;
    DeferredRuntimeCommandPayload payload;
    bool operator==(const DeferredRuntimeCommandRequest&) const = default;
};

class DeferredRuntimeCommandQueue final {
public:
    DeferredRuntimeCommandQueue();
    ~DeferredRuntimeCommandQueue();
    DeferredRuntimeCommandQueue(const DeferredRuntimeCommandQueue&);
    DeferredRuntimeCommandQueue& operator=(const DeferredRuntimeCommandQueue&);
    DeferredRuntimeCommandQueue(DeferredRuntimeCommandQueue&&) noexcept;
    DeferredRuntimeCommandQueue& operator=(DeferredRuntimeCommandQueue&&) noexcept;

    [[nodiscard]] core::Result<RuntimeCommandSequence, core::Diagnostics>
    enqueue(DeferredRuntimeCommandRequest request);
    [[nodiscard]] std::optional<DeferredRuntimeCommand> pop_front() noexcept;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] const std::deque<DeferredRuntimeCommand>& pending() const noexcept;
    [[nodiscard]] bool sequence_exhausted() const noexcept;
    [[nodiscard]] bool has_pending_layout_fade() const noexcept;
    void clear() noexcept;

private:
    std::deque<DeferredRuntimeCommand> m_commands;
    std::uint64_t m_next_sequence = 1;
    bool m_sequence_exhausted = false;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNTIME_COMMANDS_HPP
