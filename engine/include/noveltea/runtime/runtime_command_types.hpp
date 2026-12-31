#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_COMMAND_TYPES_HPP
#define NOVELTEA_RUNTIME_RUNTIME_COMMAND_TYPES_HPP

#include "noveltea/core/cinematic_playback.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/flow_handles.hpp"
#include "noveltea/core/runtime_diagnostic_context.hpp"
#include "noveltea/core/runtime_world_types.hpp"
#include "noveltea/core/stage_playback.hpp"
#include "noveltea/runtime/runtime_identity.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::runtime {

struct RuntimeCommandSequenceTag;
using RuntimeCommandSequence = RuntimeMonotonicId<RuntimeCommandSequenceTag>;

struct RuntimeSourceContext {
    std::optional<core::FlowFrameId> frame;
    std::optional<core::RuntimeDiagnosticContext> diagnostic;
    bool operator==(const RuntimeSourceContext&) const = default;
};

struct InteractableVisibilityObservation {
    RuntimePublicationRevision revision;
    bool visible;
};

struct CompositionInputChange {
    core::CompositionInputs set;
    std::set<std::string> clear;
    bool reset_all = false;
    bool operator==(const CompositionInputChange&) const = default;
};

// Script values before the contract of the mounted Composition gives them a type.
using CompositionInputArgument =
    std::variant<bool, std::int64_t, double, std::string, std::vector<double>>;
struct CompositionInputArguments {
    std::map<std::string, CompositionInputArgument> set;
    std::set<std::string> clear;
    bool reset_all = false;
};

// The structured `mount` argument of the gameplay Stage queries and commands.
struct StageSlotSelector {
    core::compiled::ScenePresentationOwner owner =
        core::compiled::ScenePresentationOwner::Invocation;
    core::StageMountSlotId slot;
    bool operator==(const StageSlotSelector&) const = default;
};
struct ContinuousStageSelector {
    core::StageId stage;
    bool operator==(const ContinuousStageSelector&) const = default;
};
using StageMountSelector = std::variant<StageSlotSelector, ContinuousStageSelector>;

struct StageChangeTiming {
    std::uint64_t duration_ms = 0;
    core::compiled::TransitionEasing easing = core::compiled::TransitionEasing::Linear;
    core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
    bool skippable = true;
    bool operator==(const StageChangeTiming&) const = default;
};

// One Camera Selection write on a resolved mount. Without a camera it clears the owner's layer.
struct StageCameraChange {
    core::StageMountKey mount;
    core::StageId stage;
    std::optional<core::StageOutputId> output;
    core::PresentationOwner selection_owner;
    std::optional<core::StageNodeAddress> camera;
    bool operator==(const StageCameraChange&) const = default;
};

struct SuspendedScript {
    core::FlowFrameId owner;
    core::ScriptInvocationHandle handle;
    bool operator==(const SuspendedScript&) const = default;
};

// What a queued Stage change may do right now.
struct StageChangeContext {
    // Semantic Skip is running, so skippable changes are instant.
    bool fast_forward = false;
    bool can_ease = true;
    // The Lua invocation that may wait. Absent when yielding is not allowed.
    std::optional<SuspendedScript> script;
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

using core::LayoutFadeRequest;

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

#endif // NOVELTEA_RUNTIME_RUNTIME_COMMAND_TYPES_HPP
