#pragma once

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_diagnostic_context.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/runtime/runtime_identity.hpp"

#include <algorithm>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace noveltea::runtime {

struct RuntimeCommandSequenceTag;
using RuntimeCommandSequence = RuntimeMonotonicId<RuntimeCommandSequenceTag>;

struct RuntimeSourceContext {
    std::optional<core::FlowFrameId> frame;
    std::optional<core::RuntimeDiagnosticContext> diagnostic;
    bool operator==(const RuntimeSourceContext&) const = default;
};

struct MoveInteractableCommand {
    core::InteractableInstanceId interactable;
    core::compiled::InteractableLocation target;
    bool require_drop = false;
    std::optional<core::DropSelection> drop = std::nullopt;
    bool operator==(const MoveInteractableCommand&) const = default;
};

struct InteractableVisibilityObservation {
    RuntimePublicationRevision revision;
    bool visible;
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
struct MotionRequest {
    core::InteractableInstanceId interactable;
    core::AnimationMotionId motion;
    core::MotionPlaybackPolicy playback;
    std::optional<core::DesiredMotionSelection> transition_target;
    bool await_completion = false;
    bool skippable = true;
};

using PlayVideoOutcomeKind = PlaybackWaitOutcomeKind;

struct PlayVideoOutcome {
    PlayVideoOutcomeKind kind = PlayVideoOutcomeKind::Completed;
    std::optional<core::Diagnostic> failure = std::nullopt;
    bool operator==(const PlayVideoOutcome&) const = default;
};

struct PlayVideoStarted {
    core::PresentationOperationId operation;
    std::shared_ptr<const PlaybackIdentity> identity;
};

struct PlayVideoRequest {
    core::AssetId video;
    core::PresentationOwner owner;
    bool await_completion = true;
    core::compiled::CinematicAudioSource audio_source =
        core::compiled::CinematicAudioSource::Embedded;
    std::optional<core::AssetId> audio_asset = std::nullopt;
    double volume = 1.0;
    bool muted = false;
    core::compiled::CinematicBackgroundAudioMix background_audio_mix =
        core::compiled::CinematicBackgroundAudioMix::Pause;
    core::CinematicPresentationOptions presentation{};
};

enum class CinematicControlKind : std::uint8_t {
    SetVolume,
    SetMuted,
};

struct CinematicControlCommand {
    CinematicControlKind kind = CinematicControlKind::SetVolume;
    std::optional<core::AssetId> video = std::nullopt;
    float volume = 1.0F;
    bool muted = false;
    bool operator==(const CinematicControlCommand&) const = default;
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
using core::LayoutFadeRequest;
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
struct SetStageLightCommand {
    core::StageOccurrenceId occurrence;
    core::StageNodeKey key;
    core::LightOverride patch;
    bool operator==(const SetStageLightCommand&) const = default;
};

using DeferredRuntimeCommandPayload = std::variant<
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
    SetStageParametersCommand>;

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
    [[nodiscard]] core::Result<RuntimeCommandSequence, core::Diagnostics>
    enqueue(DeferredRuntimeCommandRequest request)
    {
        if (m_sequence_exhausted) {
            return core::Result<RuntimeCommandSequence, core::Diagnostics>::failure(
                {core::Diagnostic{.code = "runtime.command_sequence_exhausted",
                                  .message =
                                      "Deferred runtime command identity space is exhausted"}});
        }
        const auto sequence = RuntimeCommandSequence::from_number(m_next_sequence);
        if (!sequence) {
            return core::Result<RuntimeCommandSequence, core::Diagnostics>::failure(
                {core::Diagnostic{.code = "runtime.command_sequence_exhausted",
                                  .message =
                                      "Deferred runtime command identity space is exhausted"}});
        }
        if (m_next_sequence == std::numeric_limits<std::uint64_t>::max()) {
            m_sequence_exhausted = true;
        } else {
            ++m_next_sequence;
        }
        m_commands.push_back(DeferredRuntimeCommand{*sequence, std::move(request.source),
                                                    std::move(request.payload)});
        return core::Result<RuntimeCommandSequence, core::Diagnostics>::success(*sequence);
    }

    [[nodiscard]] std::optional<DeferredRuntimeCommand> pop_front() noexcept
    {
        if (m_commands.empty()) {
            return std::nullopt;
        }
        auto command = std::move(m_commands.front());
        m_commands.pop_front();
        return command;
    }

    [[nodiscard]] bool empty() const noexcept { return m_commands.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return m_commands.size(); }
    [[nodiscard]] const auto& pending() const noexcept { return m_commands; }
    [[nodiscard]] bool sequence_exhausted() const noexcept { return m_sequence_exhausted; }
    [[nodiscard]] bool has_pending_layout_fade() const noexcept
    {
        return std::ranges::any_of(m_commands, [](const DeferredRuntimeCommand& command) {
            if (const auto* upsert = std::get_if<UpsertMountedLayoutCommand>(&command.payload))
                return upsert->entrance.has_value();
            if (const auto* remove = std::get_if<RemoveMountedLayoutCommand>(&command.payload))
                return remove->exit.has_value();
            return false;
        });
    }

    void clear() noexcept { m_commands.clear(); }

private:
    std::deque<DeferredRuntimeCommand> m_commands;
    std::uint64_t m_next_sequence = 1;
    bool m_sequence_exhausted = false;
};

enum class RuntimeCancellationReason : std::uint8_t {
    RuntimeStop,
    RuntimeReset,
    CheckpointLoad,
    ProjectReload,
    RunningGameDestroyed
};

struct ExternalRequestIdTag;
using ExternalRequestId = RuntimeMonotonicId<ExternalRequestIdTag>;

enum class ExternalRequestCheckpointPolicy : std::uint8_t {
    Barrier,
    NonBlocking
};

enum class ExternalRequestState : std::uint8_t {
    Pending,
    Succeeded,
    Failed,
    Cancelled
};

class ExternalRequestLifecycle {
public:
    ExternalRequestLifecycle(ExternalRequestId id, RuntimeSourceContext source,
                             ExternalRequestCheckpointPolicy checkpoint_policy) noexcept
        : m_id(id), m_source(std::move(source)), m_checkpoint_policy(checkpoint_policy)
    {
    }

    [[nodiscard]] ExternalRequestId id() const noexcept { return m_id; }
    [[nodiscard]] const RuntimeSourceContext& source() const noexcept { return m_source; }
    [[nodiscard]] ExternalRequestCheckpointPolicy checkpoint_policy() const noexcept
    {
        return m_checkpoint_policy;
    }
    [[nodiscard]] ExternalRequestState state() const noexcept { return m_state; }
    [[nodiscard]] std::optional<RuntimeCancellationReason> cancellation_reason() const noexcept
    {
        return m_cancellation_reason;
    }
    [[nodiscard]] bool is_terminal() const noexcept
    {
        return m_state != ExternalRequestState::Pending;
    }

    [[nodiscard]] bool succeed() noexcept { return complete(ExternalRequestState::Succeeded); }
    [[nodiscard]] bool fail() noexcept { return complete(ExternalRequestState::Failed); }
    [[nodiscard]] bool cancel(RuntimeCancellationReason reason) noexcept
    {
        if (!complete(ExternalRequestState::Cancelled)) {
            return false;
        }
        m_cancellation_reason = reason;
        return true;
    }

private:
    [[nodiscard]] bool complete(ExternalRequestState state) noexcept
    {
        if (is_terminal() || state == ExternalRequestState::Pending) {
            return false;
        }
        m_state = state;
        return true;
    }

    ExternalRequestId m_id;
    RuntimeSourceContext m_source;
    ExternalRequestCheckpointPolicy m_checkpoint_policy;
    ExternalRequestState m_state = ExternalRequestState::Pending;
    std::optional<RuntimeCancellationReason> m_cancellation_reason;
};

} // namespace noveltea::runtime
