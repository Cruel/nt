#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_PORTS_HPP
#define NOVELTEA_RUNTIME_RUNTIME_PORTS_HPP

#include "noveltea/core/checkpoint_contracts.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/message_realization.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/reactive_driver.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/core/runtime_world_types.hpp"
#include "noveltea/core/stage_playback.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/core/wait.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"
#include "noveltea/runtime/runtime_command_types.hpp"
#include "noveltea/runtime/script_source_port.hpp"

#include <chrono>
#include <compare>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace noveltea::core {
class CompiledProject;
struct LineVoicePosition;
struct CompositionSignalInput;
struct StageProjectionTransaction;
} // namespace noveltea::core

namespace noveltea::runtime {

class RuntimeWorld;

enum class ProjectHookSemanticKind : std::uint8_t {
    Room,
    Stage
};

enum class ProjectHookSelectorKind : std::uint8_t {
    Exact,
    QualifiedPrefix,
    Catchall
};

enum class ProjectHookKind : std::uint8_t {
    RoomCanEnter,
    RoomCanLeave,
    RoomRejectEnter,
    RoomRejectLeave,
    RoomBeforeEnter,
    RoomAfterEnter,
    RoomBeforeLeave,
    RoomAfterLeave,
    RoomResolve,
    StageResolve
};

enum class ProjectHookRegistrationSource : std::uint8_t {
    DirectDefinition,
    Bootstrap
};

struct ProjectHookSelector {
    ProjectHookSemanticKind semantic_kind = ProjectHookSemanticKind::Room;
    ProjectHookSelectorKind kind = ProjectHookSelectorKind::Exact;
    std::string value;
    bool operator==(const ProjectHookSelector&) const = default;
};

struct ProjectHookHandlerReference {
    std::string module_id;
    std::string export_name;
    bool operator==(const ProjectHookHandlerReference&) const = default;
};

struct ProjectHookRegistration {
    ProjectHookKind hook = ProjectHookKind::RoomCanEnter;
    ProjectHookSelector selector;
    ProjectHookHandlerReference handler;
    ProjectHookRegistrationSource source = ProjectHookRegistrationSource::DirectDefinition;
    std::string source_path;
    RuntimeCapabilityProfile capability_profile = RuntimeCapabilityProfile::SynchronousExpression;
    bool operator==(const ProjectHookRegistration&) const = default;
};

struct ProjectHookExplanation {
    ProjectHookSemanticKind semantic_kind = ProjectHookSemanticKind::Room;
    ProjectHookKind hook = ProjectHookKind::RoomCanEnter;
    std::string target;
    std::optional<ProjectHookRegistration> winner;
    std::vector<ProjectHookRegistration> fallbacks;
    bool frozen = false;
    bool operator==(const ProjectHookExplanation&) const = default;
};

enum class ScriptInvocationResultKind : std::uint8_t {
    None,
    Boolean,
    String,
    Text
};

struct ScriptInvocationRequest {
    std::string source;
    std::string chunk_name;
    std::optional<core::FlowFrameId> owner;
    std::optional<core::ScriptInvocationHandle> invocation;
    RuntimeSourceContext source_context;
    ScriptInvocationResultKind result_kind = ScriptInvocationResultKind::None;
    std::optional<std::string> asset_path;
    core::TextMarkup text_markup = core::TextMarkup::Plain;
    bool operator==(const ScriptInvocationRequest&) const = default;
};

struct ScriptTextResult {
    std::string text;
    std::optional<core::CapturedMessageOccurrence> localized_message;
    bool operator==(const ScriptTextResult&) const = default;
};

using ScriptInvocationValue = std::variant<std::monostate, bool, std::string, ScriptTextResult>;

struct ProjectHookInvocationRequest {
    ProjectHookSemanticKind semantic_kind = ProjectHookSemanticKind::Room;
    ProjectHookKind hook = ProjectHookKind::RoomCanEnter;
    std::string target;
    std::optional<core::RoomTransitionContext> room_transition;
    std::optional<core::RoomVisitContext> active_room_context;
    std::optional<core::RoomRejectionStage> rejection_stage;
    ScriptInvocationResultKind result_kind = ScriptInvocationResultKind::None;
    std::optional<core::StageMountSlotId> stage_slot = std::nullopt;
    bool operator==(const ProjectHookInvocationRequest&) const = default;
};

struct ProjectHookInvocationResult {
    bool invoked = false;
    ScriptInvocationValue value = std::monostate{};
    bool operator==(const ProjectHookInvocationResult&) const = default;
};

struct ScriptInvocationCompleted {
    ScriptInvocationValue value = std::monostate{};
    bool operator==(const ScriptInvocationCompleted&) const = default;
};

struct ScriptInvocationSuspended {
    core::FlowFrameId owner;
    core::ScriptInvocationHandle invocation;
    bool operator==(const ScriptInvocationSuspended&) const = default;
};

using ScriptInvocationOutcome = std::variant<ScriptInvocationCompleted, ScriptInvocationSuspended>;

enum class ScriptInvocationErrorCode : std::uint8_t {
    NotInitialized,
    LoadFailed,
    RuntimeFailed,
    InvalidResult,
    YieldForbidden,
    StaleInvocation
};

struct ScriptInvocationError {
    ScriptInvocationErrorCode code = ScriptInvocationErrorCode::RuntimeFailed;
    std::string message;
    std::string chunk;
    std::string traceback;
    bool operator==(const ScriptInvocationError&) const = default;
};

enum class ScriptCancellationReason : std::uint8_t {
    OwnerEnded,
    RuntimeStop,
    RuntimeReset,
    CheckpointLoad,
    ProjectReload,
    RunningGameDestroyed
};

class ScriptInvocationPort {
public:
    virtual ~ScriptInvocationPort() = default;

    [[nodiscard]] virtual core::Result<ScriptInvocationOutcome, ScriptInvocationError>
    invoke(const ScriptInvocationRequest& request, const RuntimeCapabilitySet& capabilities) = 0;
    [[nodiscard]] virtual core::Result<ScriptInvocationOutcome, ScriptInvocationError>
    resume(const core::ScriptInvocationHandle& invocation,
           const RuntimeCapabilitySet& capabilities) = 0;
    [[nodiscard]] virtual core::Result<ProjectHookInvocationResult, ScriptInvocationError>
    invoke_project_hook(const ProjectHookInvocationRequest&, const RuntimeCapabilitySet&)
    {
        return core::Result<ProjectHookInvocationResult, ScriptInvocationError>::success(
            ProjectHookInvocationResult{});
    }
    [[nodiscard]] virtual core::Result<void, ScriptInvocationError>
    run_project_on_game_ready(const RuntimeCapabilitySet& capabilities) = 0;
    [[nodiscard]] virtual core::Result<void, ScriptInvocationError>
    invoke_playback_callback(const PlaybackEventPayload&, const RuntimeCapabilitySet&)
    {
        return core::Result<void, ScriptInvocationError>::success();
    }
    virtual void disconnect_playback_callback(std::uint64_t) noexcept {}
    virtual void cancel(const core::ScriptInvocationHandle& invocation,
                        ScriptCancellationReason reason) = 0;
    virtual void invalidate_capabilities(CapabilityGeneration generation) noexcept = 0;
    virtual void set_runtime_locale(std::string_view) noexcept {}
    virtual void synchronize_runtime_localization(const core::compiled::Localization&) {}
};

class ScriptCertificationPort {
public:
    virtual ~ScriptCertificationPort() = default;
    virtual void set_startup_context(core::PersistableValue context) = 0;
    [[nodiscard]] virtual core::Result<void, ScriptInvocationError>
    certify_source(std::string_view source, std::string_view chunk_name) = 0;
    [[nodiscard]] virtual core::Result<void, ScriptInvocationError>
    certify_asset_source(std::string_view logical_path) = 0;
    [[nodiscard]] virtual core::Result<void, ScriptInvocationError>
    prepare_project_modules(const core::CompiledProject& project) = 0;
    [[nodiscard]] virtual core::Result<void, ScriptInvocationError> run_project_bootstrap() = 0;
    [[nodiscard]] virtual core::Result<void, ScriptInvocationError> freeze_project_hooks() = 0;
};

class ScriptRuntimePort : public ScriptInvocationPort, public ScriptCertificationPort {
public:
    ~ScriptRuntimePort() override = default;
};

class PresentationModelPort {
public:
    virtual ~PresentationModelPort() = default;

    [[nodiscard]] virtual core::Result<core::PresentationTargetDraft, core::Diagnostics>
    build_transition_target(
        const core::PresentationTargetDraft& source,
        const std::vector<core::TransitionGroupTargetMutation>& mutations) const = 0;
    [[nodiscard]] virtual core::Result<core::PreparedRoomNavigationTarget, core::Diagnostics>
    prepare_room_navigation(const core::CompiledProject& project, const RuntimeWorld& world,
                            const core::SessionState& settled_state,
                            const core::RoomNavigationPreparationInput& input,
                            core::RoomPresentationConditionEvaluator evaluate,
                            core::RoomPresentationTextResolver resolve_text,
                            core::RoomCompositionCallback* composition = nullptr) const = 0;
    [[nodiscard]] virtual core::Result<core::RoomPresentationResolution, core::Diagnostics>
    resolve_room(const core::CompiledProject& project, const RuntimeWorld& world,
                 const core::SessionState& state, const core::RoomVisitContext& visit,
                 core::RoomPresentationConditionEvaluator evaluate,
                 core::RoomPresentationTextResolver resolve_text,
                 core::RoomCompositionCallback* composition = nullptr) const = 0;
    [[nodiscard]] virtual core::Result<core::RoomPresentationResolution, core::Diagnostics>
    resolve_staged_room(const core::CompiledProject& project, const RuntimeWorld& world,
                        const core::SessionState& state, const core::RoomId& room,
                        core::RoomPresentationConditionEvaluator evaluate,
                        core::RoomPresentationTextResolver resolve_text,
                        core::RoomCompositionCallback* composition = nullptr) const = 0;
    [[nodiscard]] virtual core::Result<core::RuntimePresentationSnapshot, core::Diagnostics>
    project(const core::CompiledProject& project, const RuntimeWorld& world,
            const core::SessionState& state,
            const core::ResolvedRoomPresentation* room_presentation = nullptr,
            const std::vector<core::SceneStageRoomPresentation>* scene_stages = nullptr,
            core::StageProjectionTransaction* stages = nullptr, std::string_view locale = {},
            const core::LineVoicePosition* line_voice = nullptr) const = 0;
};

struct PresentationAcceptance {
    bool accepted = false;
    auto operator<=>(const PresentationAcceptance&) const = default;
};

class PresentationRuntimePort {
public:
    virtual ~PresentationRuntimePort() = default;
    virtual void inject_stage_impulse(const core::StageNodeKey&, const core::StageImpulse&) {}
    virtual void trigger_particle_burst(const core::StageNodeKey&, std::uint32_t) {}
    [[nodiscard]] virtual core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey&, core::StageOccurrenceId, const PlaybackIdentity*,
                   const StageMotionControl*)
    {
        return core::Result<StageMotionPosition, core::Diagnostics>::failure(
            {{"playback.unavailable", "Stage playback is unavailable."}});
    }
    [[nodiscard]] virtual core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter&, const PlaybackIdentity*,
                       const StageMotionControl*)
    {
        return core::Result<core::CinematicPlaybackStatus, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback is unavailable."}});
    }
    [[nodiscard]] virtual core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId, const PlaybackIdentity*,
                            std::optional<float>, std::optional<bool>)
    {
        return core::Result<core::CinematicPlaybackStatus, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback is unavailable."}});
    }
    [[nodiscard]] virtual std::vector<core::CinematicPlaybackTerminal> take_cinematic_terminals()
    {
        return {};
    }
    // Ports without a host frame loop can advance media before the runtime polls playback waits.
    virtual void advance_playback(std::chrono::microseconds, std::chrono::microseconds) {}
    virtual void detach_operation_completion(core::PresentationOperationId) noexcept {}
    virtual void skip_presentation_operation(core::PresentationOperationId operation) noexcept
    {
        detach_operation_completion(operation);
    }

    [[nodiscard]] virtual core::DropMaskLookup drop_masks(const core::StageSnapshot&) const
    {
        return {};
    }
    [[nodiscard]] virtual core::ModelPoseInputMap
    model_pose_inputs(const core::StageSnapshot&) const
    {
        return {};
    }

    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    reconcile_snapshot(const core::RuntimePresentationSnapshot& snapshot) = 0;
    // Skip can have no semantic presentation delta while an admitted DSP ramp is active.
    virtual void snap_audio_filters() noexcept {}
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    reconcile_operation_snapshot(const core::RuntimePresentationSnapshot& snapshot,
                                 core::PresentationOperationId)
    {
        return reconcile_snapshot(snapshot);
    }
    [[nodiscard]] virtual bool
    operation_publication_pending(core::PresentationOperationId) const noexcept
    {
        return false;
    }
    [[nodiscard]] virtual core::Result<PresentationAcceptance, core::Diagnostics>
    accept(const core::PresentationOperation& operation) = 0;
    // All operations share one candidate publication and must be accepted before
    // its admission is settled. Live ports override this as a group transaction.
    [[nodiscard]] virtual core::Result<PresentationAcceptance, core::Diagnostics>
    accept_group(std::span<const core::PresentationOperation> operations)
    {
        for (const auto& operation : operations) {
            auto accepted = accept(operation);
            if (!accepted || !accepted.value().accepted)
                return accepted;
        }
        return core::Result<PresentationAcceptance, core::Diagnostics>::success({true});
    }
    [[nodiscard]] virtual core::Result<PresentationAcceptance, core::Diagnostics>
    accept(const core::AudioOperation& operation) = 0;
    [[nodiscard]] virtual core::Result<std::size_t, core::Diagnostics>
    seek_audio(const core::AudioSeekOperation&)
    {
        return core::Result<std::size_t, core::Diagnostics>::failure(
            {{.code = "audio.seek_unavailable", .message = "Audio seek is not available"}});
    }
    virtual void set_audio_replay(bool) {}
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    settle_audio_replay(core::AudioOperationId, core::AudioBoundaryOutcome)
    {
        return core::Result<void, core::Diagnostics>::success();
    }
    [[nodiscard]] virtual const core::PresentationCheckpointStatus&
    checkpoint_status() const noexcept = 0;
    [[nodiscard]] virtual std::optional<core::PresentationOperationId>
    superseded_active_text_operation(core::InputFlowBlockerHandle) const noexcept
    {
        return std::nullopt;
    }
    [[nodiscard]] virtual bool has_active_visual_operation() const noexcept { return false; }
    // Whether the operation that made this Stage channel write still runs.
    [[nodiscard]] virtual bool stage_channel_write_active(std::uint64_t) const noexcept
    {
        return false;
    }
    [[nodiscard]] virtual bool
    presentation_operation_active(core::PresentationOperationId) const noexcept
    {
        return false;
    }
    // Marker deliveries are consumed exactly once by the runtime, even if
    // their finite operation has already completed on the presentation side.
    [[nodiscard]] virtual bool composition_signal_deliveries_pending() const noexcept
    {
        return false;
    }
    [[nodiscard]] virtual bool consume_composition_marker(const core::CompositionSignalInput&)
    {
        return false;
    }
    [[nodiscard]] virtual core::Result<void, core::Diagnostics> set_gameplay_cursor(std::string)
    {
        return core::Result<void, core::Diagnostics>::success();
    }
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId, std::optional<std::uint32_t>,
                              std::optional<std::uint32_t>)
    {
        return core::Result<void, core::Diagnostics>::success();
    }
    [[nodiscard]] virtual core::Result<void, core::Diagnostics> clear_gameplay_cursor()
    {
        return core::Result<void, core::Diagnostics>::success();
    }
    virtual void terminate(core::PresentationCancellationReason reason) = 0;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNTIME_PORTS_HPP
