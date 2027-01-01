#include "noveltea/runtime_presentation_bridge.hpp"
#include "noveltea/cinematic_video_host.hpp"
#include "model_phase_update.hpp"
#include "noveltea/runtime/flow_prediction.hpp"
#include "noveltea/world_transition.hpp"

#include <algorithm>
#include <iterator>
#include <type_traits>

namespace noveltea {
namespace {
core::Diagnostics one(core::Diagnostic diagnostic) { return {std::move(diagnostic)}; }

bool has_audio_sources(const core::StageSnapshot* stages)
{
    return stages && std::ranges::any_of(stages->stages, [](const auto& stage) {
               return std::ranges::any_of(stage.nodes, [](const auto& node) {
                   return core::stage_audio_source(node.attachments) != nullptr;
               });
           });
}

// Room Camera blends and tracks move one mix, so they have no envelope.
std::optional<core::StageAcousticTransition>
acoustic_transition(const core::CoordinatedOperationDelivery& delivery)
{
    const auto* finite = std::get_if<core::FinitePresentationOperation>(&delivery.operation);
    const auto* whole =
        finite ? std::get_if<core::WholeStageFiniteEffect>(&finite->effect) : nullptr;
    using Kind = core::compiled::TransitionKind;
    if (!whole || (whole->kind != Kind::Fade && whole->kind != Kind::Dissolve &&
                   whole->kind != Kind::Material))
        return std::nullopt;
    return core::StageAcousticTransition{.operation = delivery.metadata.operation,
                                         .through_silence = whole->kind == Kind::Fade};
}

bool live_lifecycle(const core::PresentationOperationLifecycle& lifecycle) noexcept
{
    return std::holds_alternative<core::PresentationOperationAccepted>(lifecycle.state) ||
           std::holds_alternative<core::PresentationOperationRunning>(lifecycle.state);
}

void append_dispatch_result(RuntimePresentationDispatchResult& destination,
                            RuntimePresentationDispatchResult source)
{
    destination.inputs.insert(destination.inputs.end(),
                              std::make_move_iterator(source.inputs.begin()),
                              std::make_move_iterator(source.inputs.end()));
    destination.character_presentation_cues.insert(
        destination.character_presentation_cues.end(),
        std::make_move_iterator(source.character_presentation_cues.begin()),
        std::make_move_iterator(source.character_presentation_cues.end()));
    destination.stage_motion_markers.insert(
        destination.stage_motion_markers.end(),
        std::make_move_iterator(source.stage_motion_markers.begin()),
        std::make_move_iterator(source.stage_motion_markers.end()));
    core::append_diagnostics(destination.diagnostics, std::move(source.diagnostics));
    core::append_diagnostics(destination.advisories, std::move(source.advisories));
}
} // namespace

RuntimePresentationBridge::RuntimePresentationBridge(RuntimeAudioAdapter& audio)
    : m_audio(audio), m_coordinator(this, this)
{
}

core::Result<void, core::Diagnostics>
RuntimePresentationBridge::reconcile_snapshot(const core::RuntimePresentationSnapshot& snapshot)
{
    return m_coordinator.reconcile_snapshot(snapshot);
}

core::Result<void, core::Diagnostics> RuntimePresentationBridge::reconcile_operation_snapshot(
    const core::RuntimePresentationSnapshot& snapshot, core::PresentationOperationId operation)
{
    m_reconciling_operation = operation;
    m_group_layout_ids.clear();
    auto reconciled = reconcile_snapshot(snapshot);
    m_reconciling_operation.reset();
    return reconciled;
}

bool RuntimePresentationBridge::presentation_operation_active(
    core::PresentationOperationId operation) const noexcept
{
    const auto found =
        std::find_if(m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
                     [operation](const core::PresentationOperationLifecycle& lifecycle) {
                         const auto* id = std::get_if<core::PresentationOperationId>(
                             &lifecycle.metadata.operation);
                         return id != nullptr && *id == operation;
                     });
    return found != m_coordinator.lifecycles().end() && live_lifecycle(*found);
}

core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimePresentationBridge::cinematic_playback(const core::CinematicPlaybackFilter& filter,
                                              const PlaybackIdentity* expected,
                                              const StageMotionControl* control)
{
    using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
    if (!m_cinematic_host)
        return PresentationRuntimePort::cinematic_playback(filter, expected, control);
    auto result = m_cinematic_host->control(filter, expected, control);
    if (!result && !result.error().empty() &&
        (result.error().front().code == "playback.unavailable" ||
         result.error().front().code == "playback.stale")) {
        // An accepted PlayVideoOperation may not have been delivered to the host yet.
        const bool pending_delivery = std::ranges::any_of(
            m_coordinator.lifecycles(), [&](const core::PresentationOperationLifecycle& lifecycle) {
                const auto* id =
                    std::get_if<core::PresentationOperationId>(&lifecycle.metadata.operation);
                if (!id ||
                    !std::holds_alternative<core::PresentationOperationAccepted>(lifecycle.state))
                    return false;
                if (filter.operation)
                    return *id == *filter.operation;
                return m_coordinator.pending_finite_delivery(*id).has_value();
            });
        if (pending_delivery)
            return Result::failure(
                one({.code = "playback.unpublished",
                     .message = "Cinematic playback operation is pending presentation delivery."}));
    }
    return result;
}

core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimePresentationBridge::cinematic_audio_control(core::PresentationOperationId operation,
                                                   const PlaybackIdentity* expected,
                                                   std::optional<float> volume,
                                                   std::optional<bool> muted)
{
    if (!m_cinematic_host)
        return PresentationRuntimePort::cinematic_audio_control(operation, expected, volume, muted);
    return m_cinematic_host->audio_control(operation, expected, volume, muted);
}

std::vector<core::CinematicPlaybackTerminal> RuntimePresentationBridge::take_cinematic_terminals()
{
    return m_cinematic_host ? m_cinematic_host->take_terminals()
                            : std::vector<core::CinematicPlaybackTerminal>{};
}

void RuntimePresentationBridge::detach_operation_completion(
    core::PresentationOperationId operation) noexcept
{
    m_coordinator.detach_operation_completion(operation);
}

void RuntimePresentationBridge::skip_presentation_operation(
    core::PresentationOperationId operation) noexcept
{
    m_coordinator.detach_operation_completion(operation);
    (void)m_coordinator.skip(operation);
}

core::Result<runtime::PresentationAcceptance, core::Diagnostics>
RuntimePresentationBridge::accept(const core::PresentationOperation& operation)
{
    auto accepted = m_coordinator.accept(operation);
    if (!accepted)
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
            std::move(accepted).error());
    const bool finite_resource_demand = std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::RoomNavigationTransitionOperation>)
                return value.material.has_value();
            else if constexpr (std::is_same_v<T, core::StageMotionOperation>)
                return !core::motion_track_clips(value.track).empty();
            else
                return std::is_same_v<T, core::PlayMotionOperation> ||
                       std::is_same_v<T, core::TransitionMotionOperation> ||
                       std::is_same_v<T, core::PlayVideoOperation>;
        },
        operation.value);
    if (finite_resource_demand && m_mandatory_asset_gate) {
        auto included = m_mandatory_asset_gate->include_presentation_operation_on_owner(operation);
        if (!included) {
            auto diagnostics = std::move(included).error();
            auto cancelled =
                m_coordinator.cancel(accepted.value_if()->metadata.operation,
                                     core::PresentationCancellationReason::ExplicitRequest);
            if (!cancelled)
                core::append_diagnostics(diagnostics, std::move(cancelled).error());
            return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
                std::move(diagnostics));
        }
        if (!m_pending_mandatory_snapshot && m_mandatory_asset_gate->active_on_owner() &&
            m_published_snapshot)
            m_pending_mandatory_snapshot = *m_published_snapshot;
    }
    if (m_pending_mandatory_snapshot && m_mandatory_asset_gate)
        m_mandatory_asset_gate->show_overlay_immediately_on_owner();
    return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::success(
        runtime::PresentationAcceptance{.accepted = true});
}

core::Result<runtime::PresentationAcceptance, core::Diagnostics>
RuntimePresentationBridge::accept_group(std::span<const core::PresentationOperation> operations)
{
    using Result = core::Result<runtime::PresentationAcceptance, core::Diagnostics>;
    if (operations.empty())
        return Result::success({true});
    auto predecessor = m_coordinator;
    std::vector<core::PresentationOperationId> extras;
    // The primary operation carries the admission identity and any Room Flow
    // completion. Every additional operation is a disposable Layout fade.
    for (std::size_t i = 0; i < operations.size(); ++i) {
        if (i != 0) {
            const auto* layout = operations[i].get_if<core::LayoutFinitePresentationOperation>();
            if (!layout || layout->completion) {
                m_coordinator = std::move(predecessor);
                return Result::failure(
                    one({.code = "presentation.invalid_operation_group",
                         .message =
                             "Additional Controller operations must be disposable Layout fades"}));
            }
            extras.push_back(layout->common.id);
        }
        auto accepted = accept(operations[i]);
        if (!accepted || !accepted.value().accepted) {
            m_coordinator = std::move(predecessor);
            return accepted;
        }
    }
    if (m_pending_snapshot_operation)
        m_group_layout_ids = std::move(extras);
    return Result::success({true});
}

core::Result<runtime::PresentationAcceptance, core::Diagnostics>
RuntimePresentationBridge::accept(const core::AudioOperation& operation)
{
    auto accepted = m_coordinator.accept(operation);
    if (!accepted)
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
            std::move(accepted).error());
    const bool starts_playback = operation.action == core::compiled::AudioAction::Play ||
                                 operation.action == core::compiled::AudioAction::FadeIn;
    const bool covered_by_mandatory_gate =
        m_pending_mandatory_snapshot && m_mandatory_asset_gate && starts_playback &&
        operation.causality != core::compiled::AudioCausality::Disposable;
    if (m_pending_mandatory_snapshot && m_mandatory_asset_gate) {
        auto included = m_mandatory_asset_gate->include_audio_operation_on_owner(operation);
        if (!included) {
            (void)m_coordinator.cancel(operation.id,
                                       core::PresentationCancellationReason::ExplicitRequest);
            return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
                std::move(included).error());
        }
    }
    {
        auto prepared = m_audio.prepare(operation, covered_by_mandatory_gate);
        if (!prepared) {
            auto diagnostics = one(std::move(prepared).error());
            auto cancelled = m_coordinator.cancel(
                operation.id, core::PresentationCancellationReason::ExplicitRequest);
            if (!cancelled)
                core::append_diagnostics(diagnostics, std::move(cancelled).error());
            return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
                std::move(diagnostics));
        }
    }
    return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::success(
        runtime::PresentationAcceptance{.accepted = true});
}

core::Result<std::size_t, core::Diagnostics>
RuntimePresentationBridge::seek_audio(const core::AudioSeekOperation& operation)
{
    return m_audio.seek(operation);
}

void RuntimePresentationBridge::set_audio_replay(bool active)
{
    m_audio_replay = active;
    if (!active) {
        m_backend_facts.insert(m_backend_facts.end(),
                               std::make_move_iterator(m_held_audio_replay_facts.begin()),
                               std::make_move_iterator(m_held_audio_replay_facts.end()));
        m_held_audio_replay_facts.clear();
    }
}

core::Result<void, core::Diagnostics>
RuntimePresentationBridge::settle_audio_replay(core::AudioOperationId operation,
                                               core::AudioBoundaryOutcome outcome)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto found = std::ranges::find_if(m_coordinator.lifecycles(), [&](const auto& lifecycle) {
        return lifecycle.metadata.operation == core::PresentationOperationRef{operation};
    });
    if (!m_audio_replay || found == m_coordinator.lifecycles().end() ||
        found->metadata.checkpoint_class != core::CheckpointClass::CausalBarrier)
        return Result::failure(
            {{.code = "runtime.audio_replay_order",
              .message = "Recorded audio boundary has no matching causal presentation operation"}});
    const bool completed = outcome != core::AudioBoundaryOutcome::Cancelled;
    if (!live_lifecycle(*found)) {
        // Semantic Skip can have settled the matching operation before its
        // recorded input is dispatched. Do not acknowledge it a second time.
        if (!completed ||
            !std::holds_alternative<core::PresentationOperationCompleted>(found->state))
            return Result::failure(
                {{.code = "runtime.audio_replay_order",
                  .message = "Recorded audio boundary names a replaced or cancelled operation"}});
    } else {
        const auto fact = completed ? core::BackendOperationFact{core::BackendOperationCompleted{}}
                                    : core::BackendOperationFact{core::BackendOperationFailed{
                                          core::PresentationFailureDomain::AudioPresentation,
                                          {.code = "runtime.audio_replayed_cancel",
                                           .message = "Recorded audio cancellation"}}};
        auto acknowledged = m_coordinator.acknowledge(
            {found->metadata.operation, found->metadata.sequence, found->metadata.owner, fact});
        if (!acknowledged)
            return acknowledged;
    }
    m_audio.retire_operation(operation);
    std::erase_if(m_held_audio_replay_facts, [&](const auto& fact) {
        return fact.operation == core::PresentationOperationRef{operation};
    });
    std::erase_if(m_backend_facts, [&](const auto& fact) {
        return fact.operation == core::PresentationOperationRef{operation};
    });
    return Result::success();
}

RuntimePresentationDispatchResult RuntimePresentationBridge::flush()
{
    RuntimePresentationDispatchResult result;
    // An unchanged revision is never reconciled again, but can still admit a cue.
    if (m_audio.acoustics_admission_pending())
        if (const auto& snapshot =
                m_pending_mandatory_snapshot ? m_pending_mandatory_snapshot : m_published_snapshot)
            admit_acoustics(*snapshot);
    result.diagnostics = poll_audio_preparations();
    if (m_mandatory_asset_gate)
        result.advisories = m_mandatory_asset_gate->take_text_icon_advisories_on_owner();
    append_dispatch_result(result, drain_backend_facts());
    if (m_audio.causal_preparation_pending())
        return result;

    if (m_pending_mandatory_snapshot && m_mandatory_asset_gate) {
        const auto state = m_mandatory_asset_gate->poll_on_owner();
        const auto operation = m_pending_snapshot_operation;
        if (state.disposition == assets::MandatoryAssetGateDisposition::Pending ||
            m_hold_mandatory_commit)
            return result;
        const bool ready = state.disposition == assets::MandatoryAssetGateDisposition::Ready;
        const bool same_snapshot_operation =
            m_published_snapshot && *m_pending_mandatory_snapshot == *m_published_snapshot &&
            std::ranges::any_of(m_coordinator.lifecycles(), [](const auto& lifecycle) {
                return std::holds_alternative<core::PresentationOperationAccepted>(lifecycle.state);
            });
        if (!ready && !operation && !same_snapshot_operation) {
            if (state.disposition == assets::MandatoryAssetGateDisposition::Canceled)
                core::append_diagnostics(result.diagnostics, state.diagnostics);
            return result;
        }
        auto committed = ready ? commit_pending_mandatory_snapshot()
                               : core::Result<void, core::Diagnostics>::failure(state.diagnostics);
        if (operation)
            result.operation_publication = RuntimePresentationDispatchResult::OperationPublication{
                *operation, bool(committed), {}};
        if (!committed) {
            m_mandatory_asset_gate->rollback_candidate_on_owner();
            m_pending_mandatory_snapshot.reset();
            m_pending_snapshot_operation.reset();
            m_group_layout_ids.clear();
            auto diagnostics = std::move(committed).error();
            const core::Diagnostic failure =
                diagnostics.empty()
                    ? core::Diagnostic{.code = "assets.mandatory_publication_commit_failed",
                                       .message = "Mandatory publication backend commit failed"}
                    : diagnostics.front();
            for (const auto& lifecycle : m_coordinator.lifecycles()) {
                if (!std::holds_alternative<core::PresentationOperationAccepted>(lifecycle.state))
                    continue;
                const auto domain =
                    std::holds_alternative<core::AudioOperationId>(lifecycle.metadata.operation)
                        ? core::PresentationFailureDomain::AudioPresentation
                        : core::PresentationFailureDomain::WorldPresentation;
                m_backend_facts.push_back({lifecycle.metadata.operation,
                                           lifecycle.metadata.sequence, lifecycle.metadata.owner,
                                           core::BackendOperationFailed{domain, failure}});
            }
            auto terminal = drain_backend_facts();
            if (terminal.diagnostics.empty())
                terminal.diagnostics = diagnostics.empty() ? one(failure) : std::move(diagnostics);
            if (result.operation_publication) {
                result.operation_publication->fallback_cancel_inputs = std::move(terminal.inputs);
                terminal.inputs.clear();
            }
            append_dispatch_result(result, std::move(terminal));
            if (m_published_snapshot) {
                auto restored = m_coordinator.reconcile_snapshot(*m_published_snapshot);
                if (!restored)
                    core::append_diagnostics(result.diagnostics, std::move(restored).error());
            }
            return result;
        }
    }
    auto delivered = m_coordinator.deliver_pending();
    if (!delivered) {
        core::append_diagnostics(result.diagnostics, std::move(delivered).error());
        return result;
    }
    if (m_cinematic_host) {
        // Media preparation can outlast the owner, so a movie may start with nobody left to own it.
        if (m_published_snapshot)
            m_cinematic_host->cancel_inactive_owners(m_published_snapshot->active_audio_owners);
        auto facts = m_cinematic_host->take_acknowledgements();
        m_backend_facts.insert(m_backend_facts.end(), std::make_move_iterator(facts.begin()),
                               std::make_move_iterator(facts.end()));
    }
    if (m_world_transition_backend) {
        auto facts = m_world_transition_backend->take_acknowledgements();
        m_backend_facts.insert(m_backend_facts.end(), std::make_move_iterator(facts.begin()),
                               std::make_move_iterator(facts.end()));
        auto cues = m_world_transition_backend->take_gesture_cues();
        for (auto& marker : std::exchange(m_deferred_motion_markers, {})) {
            const auto lifecycle = std::find_if(
                m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
                [&](const auto& value) { return value.metadata.operation == marker.operation; });
            if (lifecycle == m_coordinator.lifecycles().end() || !live_lifecycle(*lifecycle))
                continue;
            queue_composition_marker(marker, result.inputs);
            result.stage_motion_markers.push_back(std::move(marker));
        }
        auto markers = m_world_transition_backend->take_motion_markers();
        for (auto& crossing : markers) {
            const auto lifecycle = std::find_if(
                m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
                [&](const auto& value) { return value.metadata.operation == crossing.operation; });
            if (lifecycle == m_coordinator.lifecycles().end() || !live_lifecycle(*lifecycle) ||
                ((!crossing.marker.signal || crossing.marker.signal->empty()) &&
                 !crossing.composition_signal))
                continue;
            result.stage_motion_markers.push_back(
                {crossing.operation, std::move(crossing.target), crossing.authored_index,
                 std::move(crossing.marker.name), crossing.marker.signal.value_or(""),
                 std::move(crossing.marker.payload), std::move(crossing.composition_signal)});
            queue_composition_marker(result.stage_motion_markers.back(), result.inputs);
        }
        bool queued_audio = false;
        for (auto& crossing : cues) {
            const auto lifecycle = std::find_if(
                m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
                [&](const auto& value) { return value.metadata.operation == crossing.operation; });
            if (lifecycle == m_coordinator.lifecycles().end() || !live_lifecycle(*lifecycle))
                continue;
            std::visit(
                [&](const auto& cue) {
                    using T = std::decay_t<decltype(cue)>;
                    if constexpr (std::is_same_v<T,
                                                 core::compiled::CharacterPresentationGestureCue>) {
                        result.character_presentation_cues.push_back(
                            {crossing.operation, cue.id, cue.event});
                    } else {
                        if (!m_allocate_audio_id) {
                            result.diagnostics.push_back(
                                {.code = "presentation.gesture_audio_allocator_unavailable",
                                 .message = "Character Gesture audio cue has no runtime Audio "
                                            "operation allocator"});
                            return;
                        }
                        if (!crossing.audio_owner) {
                            result.diagnostics.push_back(
                                {.code = "presentation.gesture_audio_owner_missing",
                                 .message = "Character Gesture audio cue has no runtime Owner"});
                            return;
                        }
                        if (!m_published_snapshot ||
                            std::ranges::find(m_published_snapshot->active_audio_owners,
                                              *crossing.audio_owner) ==
                                m_published_snapshot->active_audio_owners.end())
                            return;
                        core::AudioOperation audio{
                            .id = m_allocate_audio_id(),
                            .action = core::compiled::AudioAction::Play,
                            .purpose = core::compiled::AudioPurpose::SoundEffect,
                            .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
                            .audio_owner = crossing.audio_owner,
                            .asset = cue.asset,
                            .fade = std::chrono::milliseconds{0},
                            .gain = cue.gain,
                            .pan = cue.pan,
                            .spatial = std::nullopt,
                            .completion_owner = std::nullopt,
                            .completion = std::nullopt,
                            .target = core::NewAudioPlaybackTarget{},
                            .causality = core::compiled::AudioCausality::Disposable,
                            // The crossing synchronizes the onset to the
                            // Gesture. It is not a causal audio barrier.
                            .synchronized = false,
                            .skip_behavior = core::compiled::AudioSkipBehavior::Suppress,
                        };
                        auto accepted = accept(audio);
                        if (!accepted)
                            core::append_diagnostics(result.diagnostics,
                                                     std::move(accepted).error());
                        else
                            queued_audio = true;
                    }
                },
                crossing.payload);
        }
        if (queued_audio) {
            auto cue_delivery = m_coordinator.deliver_pending();
            if (!cue_delivery)
                core::append_diagnostics(result.diagnostics, std::move(cue_delivery).error());
        }
    }
    append_dispatch_result(result, drain_backend_facts());
    if (m_mandatory_asset_gate && !m_pending_mandatory_snapshot &&
        !m_coordinator.has_active_visual_operation()) {
        m_mandatory_asset_gate->release_previous_publication_on_owner();
    }
    return result;
}

core::Result<void, core::Diagnostics>
RuntimePresentationBridge::realize(const core::CoordinatedOperationDelivery& delivery)
{
    if (const auto* audio = std::get_if<core::AudioOperation>(&delivery.operation)) {
        auto applied = m_audio.apply(*audio);
        if (!applied) {
            m_backend_facts.push_back(
                {delivery.metadata.operation, delivery.metadata.sequence, delivery.metadata.owner,
                 core::BackendOperationFailed{core::PresentationFailureDomain::AudioPresentation,
                                              applied.error()}});
        } else if (*applied.value_if() == TypedRuntimeOperationDisposition::Completed &&
                   delivery.metadata.checkpoint_class == core::CheckpointClass::CausalBarrier &&
                   (audio->action == core::compiled::AudioAction::Play ||
                    audio->action == core::compiled::AudioAction::FadeIn) &&
                   !audio->completion) {
            m_backend_facts.push_back({delivery.metadata.operation, delivery.metadata.sequence,
                                       delivery.metadata.owner, core::BackendOperationRunning{}});
        } else if (*applied.value_if() == TypedRuntimeOperationDisposition::Completed) {
            m_backend_facts.push_back({delivery.metadata.operation, delivery.metadata.sequence,
                                       delivery.metadata.owner, core::BackendOperationCompleted{}});
        } else {
            m_backend_facts.push_back({delivery.metadata.operation, delivery.metadata.sequence,
                                       delivery.metadata.owner, core::BackendOperationRunning{}});
        }
        return core::Result<void, core::Diagnostics>::success();
    }
    if (std::holds_alternative<core::ActiveTextPresentationOperation>(delivery.operation)) {
        m_backend_facts.push_back({delivery.metadata.operation, delivery.metadata.sequence,
                                   delivery.metadata.owner, core::BackendOperationRunning{}});
        return core::Result<void, core::Diagnostics>::success();
    }
    if (const auto* finite = std::get_if<core::FinitePresentationOperation>(&delivery.operation)) {
        if (std::holds_alternative<core::CinematicVideoFiniteEffect>(finite->effect)) {
            if (m_cinematic_host)
                return m_cinematic_host->start(delivery);
            m_backend_facts.push_back(
                {delivery.metadata.operation, delivery.metadata.sequence, delivery.metadata.owner,
                 core::BackendOperationFailed{
                     core::PresentationFailureDomain::WorldPresentation,
                     {.code = "presentation.cinematic_host_unavailable",
                      .message = "Cinematic video playback host is not bound"}}});
            return core::Result<void, core::Diagnostics>::success();
        }
        if (m_world_transition_backend)
            return m_world_transition_backend->realize(delivery);
        m_backend_facts.push_back(
            {delivery.metadata.operation, delivery.metadata.sequence, delivery.metadata.owner,
             core::BackendOperationFailed{
                 core::PresentationFailureDomain::WorldPresentation,
                 {.code = "presentation.world_transition_backend_unavailable",
                  .message = "Finite world transition has no bound realization backend"}}});
        return core::Result<void, core::Diagnostics>::success();
    }
    m_backend_facts.push_back({delivery.metadata.operation, delivery.metadata.sequence,
                               delivery.metadata.owner, core::BackendOperationCompleted{}});
    return core::Result<void, core::Diagnostics>::success();
}

core::Diagnostics RuntimePresentationBridge::poll_audio_preparations()
{
    core::Diagnostics diagnostics;
    m_audio.poll_preparations();
    for (auto& failure : m_audio.take_preparation_failures()) {
        const auto found =
            std::find_if(m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
                         [&](const auto& lifecycle) {
                             return lifecycle.metadata.operation ==
                                    core::PresentationOperationRef{failure.operation};
                         });
        if (found == m_coordinator.lifecycles().end()) {
            diagnostics.push_back(std::move(failure.diagnostic));
            continue;
        }
        m_backend_facts.push_back(
            {found->metadata.operation, found->metadata.sequence, found->metadata.owner,
             core::BackendOperationFailed{core::PresentationFailureDomain::AudioPresentation,
                                          std::move(failure.diagnostic)}});
    }
    core::append_diagnostics(diagnostics, m_audio.take_async_diagnostics());
    return diagnostics;
}

RuntimePresentationDispatchResult RuntimePresentationBridge::drain_backend_facts()
{
    RuntimePresentationDispatchResult result;
    auto facts = std::move(m_backend_facts);
    m_backend_facts.clear();
    for (const auto& fact : facts) {
        const auto found = std::find_if(
            m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
            [&](const auto& lifecycle) { return lifecycle.metadata.operation == fact.operation; });
        if (found == m_coordinator.lifecycles().end())
            continue;
        const auto lifecycle = *found;
        if (!live_lifecycle(lifecycle) &&
            std::holds_alternative<core::AudioOperationId>(fact.operation))
            continue;
        if (m_audio_replay && std::holds_alternative<core::AudioOperationId>(fact.operation) &&
            lifecycle.metadata.checkpoint_class == core::CheckpointClass::CausalBarrier &&
            !std::holds_alternative<core::BackendOperationRunning>(fact.fact)) {
            m_held_audio_replay_facts.push_back(fact);
            continue;
        }
        const bool completed = std::holds_alternative<core::BackendOperationCompleted>(fact.fact) ||
                               std::holds_alternative<core::BackendOperationReplaced>(fact.fact);
        const bool failed = std::holds_alternative<core::BackendOperationFailed>(fact.fact);
        auto acknowledged = m_coordinator.acknowledge(fact);
        if (!acknowledged) {
            core::append_diagnostics(result.diagnostics, std::move(acknowledged).error());
            continue;
        }
        if (completed || failed) {
            std::optional<core::Diagnostic> failure_diag;
            if (const auto* fail_fact = std::get_if<core::BackendOperationFailed>(&fact.fact))
                failure_diag = fail_fact->diagnostic;
            if (auto input = terminal_input(lifecycle, completed, std::move(failure_diag)))
                result.inputs.push_back(std::move(*input));
        }
        if (const auto* failed = std::get_if<core::BackendOperationFailed>(&fact.fact)) {
            if (const auto* audio = std::get_if<core::AudioOperationId>(&fact.operation))
                m_audio.discard_preparation(*audio);
            result.diagnostics.push_back(failed->diagnostic);
        }
        if (const auto* completed = std::get_if<core::BackendOperationCompleted>(&fact.fact);
            completed && completed->advisory)
            result.diagnostics.push_back(*completed->advisory);
    }
    return result;
}

std::optional<core::RuntimeInputMessage>
RuntimePresentationBridge::terminal_input(const core::PresentationOperationLifecycle& lifecycle,
                                          bool completed, std::optional<core::Diagnostic> failure,
                                          std::optional<PlaybackWaitOutcomeKind> outcome) const
{
    return std::visit(
        [&](const auto& target) -> std::optional<core::RuntimeInputMessage> {
            using T = std::decay_t<decltype(target)>;
            if constexpr (std::is_same_v<T, core::PresentationFlowCompletion>) {
                if (completed) {
                    return core::RuntimeInputMessage{core::CompletePresentationInput{
                        std::get<core::PresentationOperationId>(lifecycle.metadata.operation),
                        target.owner, target.blocker,
                        outcome.value_or(PlaybackWaitOutcomeKind::Completed)}};
                }
                return core::RuntimeInputMessage{core::CancelPresentationInput{
                    std::get<core::PresentationOperationId>(lifecycle.metadata.operation),
                    target.owner, target.blocker, std::move(failure), outcome}};
            } else if constexpr (std::is_same_v<T, core::AudioFlowCompletion>) {
                const auto operation =
                    std::get<core::AudioOperationId>(lifecycle.metadata.operation);
                return completed ? core::RuntimeInputMessage{core::CompleteAudioInput{
                                       operation, target.owner, target.blocker}}
                                 : core::RuntimeInputMessage{core::CancelAudioInput{
                                       operation, target.owner, target.blocker}};
            } else if constexpr (std::is_same_v<T, core::ScriptAudioCompletion>) {
                const auto operation =
                    std::get<core::AudioOperationId>(lifecycle.metadata.operation);
                const core::AudioCompletionHandle completion = target.invocation;
                return completed ? core::RuntimeInputMessage{core::CompleteAudioInput{
                                       operation, target.owner, completion}}
                                 : core::RuntimeInputMessage{
                                       core::CancelAudioInput{operation, target.owner, completion}};
            }
            if (const auto* audio =
                    std::get_if<core::AudioOperationId>(&lifecycle.metadata.operation);
                audio &&
                lifecycle.metadata.checkpoint_class == core::CheckpointClass::CausalBarrier)
                return core::RuntimeInputMessage{core::AcknowledgeAudioTerminationInput{*audio}};
            return std::nullopt;
        },
        lifecycle.metadata.completion);
}

RuntimePresentationDispatchResult RuntimePresentationBridge::poll_audio()
{
    RuntimePresentationDispatchResult result;
    result.diagnostics = poll_audio_preparations();
    append_dispatch_result(result, drain_backend_facts());
    for (const auto& completion : m_audio.take_completions()) {
        const auto found =
            std::find_if(m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
                         [&](const auto& lifecycle) {
                             return lifecycle.metadata.operation ==
                                    core::PresentationOperationRef{completion.operation};
                         });
        if (found == m_coordinator.lifecycles().end() || !live_lifecycle(*found))
            continue;
        if (m_audio_replay &&
            found->metadata.checkpoint_class == core::CheckpointClass::CausalBarrier) {
            m_held_audio_replay_facts.push_back({found->metadata.operation,
                                                 found->metadata.sequence, found->metadata.owner,
                                                 core::BackendOperationCompleted{}});
            continue;
        }
        auto acknowledged =
            m_coordinator.acknowledge({found->metadata.operation, found->metadata.sequence,
                                       found->metadata.owner, core::BackendOperationCompleted{}});
        if (!acknowledged)
            core::append_diagnostics(result.diagnostics, std::move(acknowledged).error());
        else
            result.inputs.emplace_back(completion);
    }
    for (const auto& termination : m_audio.take_terminations()) {
        const auto found =
            std::find_if(m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
                         [&](const auto& lifecycle) {
                             return lifecycle.metadata.operation ==
                                    core::PresentationOperationRef{termination.operation};
                         });
        if (found != m_coordinator.lifecycles().end()) {
            if (!live_lifecycle(*found))
                continue;
            if (m_audio_replay &&
                found->metadata.checkpoint_class == core::CheckpointClass::CausalBarrier) {
                m_held_audio_replay_facts.push_back(
                    {found->metadata.operation, found->metadata.sequence, found->metadata.owner,
                     core::BackendOperationCompleted{}});
                continue;
            }
            auto acknowledged = m_coordinator.acknowledge(
                {found->metadata.operation, found->metadata.sequence, found->metadata.owner,
                 core::BackendOperationCompleted{}});
            if (!acknowledged)
                core::append_diagnostics(result.diagnostics, std::move(acknowledged).error());
        }
        result.inputs.emplace_back(termination);
    }
    return result;
}

void RuntimePresentationBridge::snap_audio_filters() noexcept
{
    // The runtime port's no-publication semantic Skip path must also reset
    // disposable Model dynamics. Snapshot admission resets those on the
    // candidate before publication, so internal audio-only calls bypass this.
    m_audio.snap_filters();
    m_audio.skip_audio_sources();
    if (m_world_transition_backend)
        m_world_transition_backend->snap_disposable_model_state();
}

RuntimePresentationFastForwardResult RuntimePresentationBridge::fast_forward_one()
{
    RuntimePresentationFastForwardResult result;
    if (m_pending_snapshot_operation) {
        result.disposition =
            core::PresentationFastForwardDisposition::StoppedAtNonSkippableOperation;
        return result;
    }
    auto advanced = m_coordinator.fast_forward_one(m_audio_replay);
    if (!advanced) {
        result.diagnostics = std::move(advanced).error();
        return result;
    }
    const auto* advanced_value = advanced.value_if();
    if (advanced_value == nullptr) {
        result.diagnostics.push_back(
            {.code = "presentation.fast_forward_result_missing",
             .message = "Presentation fast-forward returned no result value"});
        return result;
    }
    result.disposition = advanced_value->disposition;
    if (result.disposition !=
            core::PresentationFastForwardDisposition::CompletedSkippableOperation ||
        !advanced_value->operation)
        return result;

    // Ordinary pointer input also probes this path. Only an actual Skip
    // may interrupt admitted Audio Filter ramps.
    m_audio.snap_filters();
    m_audio.skip_audio_sources();
    const auto operation = *advanced_value->operation;
    m_audio.settle_stage_transition(operation);
    if (const auto* audio = std::get_if<core::AudioOperationId>(&operation))
        m_audio.retire_operation(*audio);
    bool cinematic_skipped = false;
    if (m_cinematic_host) {
        if (const auto* op_id = std::get_if<core::PresentationOperationId>(&operation))
            cinematic_skipped = m_cinematic_host->skip_operation(*op_id);
        auto facts = m_cinematic_host->take_acknowledgements();
        m_backend_facts.insert(m_backend_facts.end(), std::make_move_iterator(facts.begin()),
                               std::make_move_iterator(facts.end()));
    }
    if (m_world_transition_backend) {
        m_world_transition_backend->skip_operation(operation);
        // Another operation's earlier Skip may have deferred crossings for
        // this operation. A second Skip must deliver those before its newly
        // crossed markers, not discard them as terminal on the next flush.
        for (auto& marker : std::exchange(m_deferred_motion_markers, {})) {
            if (marker.operation == operation) {
                queue_composition_marker(marker, result.inputs);
                result.stage_motion_markers.push_back(std::move(marker));
            } else {
                m_deferred_motion_markers.push_back(std::move(marker));
            }
        }
        for (auto& crossing : m_world_transition_backend->take_motion_markers()) {
            if ((!crossing.marker.signal || crossing.marker.signal->empty()) &&
                !crossing.composition_signal)
                continue;
            RuntimeStageMotionMarker marker{crossing.operation,
                                            std::move(crossing.target),
                                            crossing.authored_index,
                                            std::move(crossing.marker.name),
                                            crossing.marker.signal.value_or(""),
                                            std::move(crossing.marker.payload),
                                            std::move(crossing.composition_signal)};
            if (crossing.operation != operation) {
                m_deferred_motion_markers.push_back(std::move(marker));
                continue;
            }
            queue_composition_marker(marker, result.inputs);
            result.stage_motion_markers.push_back(std::move(marker));
        }
    }
    m_backend_facts.erase(
        std::remove_if(m_backend_facts.begin(), m_backend_facts.end(),
                       [&](const auto& fact) { return fact.operation == operation; }),
        m_backend_facts.end());
    const auto lifecycle =
        std::find_if(m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
                     [&](const auto& value) { return value.metadata.operation == operation; });
    if (lifecycle == m_coordinator.lifecycles().end()) {
        result.diagnostics.push_back(
            {.code = "presentation.fast_forward_lifecycle_missing",
             .message = "Skipped presentation operation has no coordinator lifecycle"});
        return result;
    }
    if (m_audio_replay && std::holds_alternative<core::AudioOperationId>(operation) &&
        lifecycle->metadata.checkpoint_class == core::CheckpointClass::CausalBarrier) {
        std::erase_if(m_held_audio_replay_facts,
                      [&](const auto& fact) { return fact.operation == operation; });
        m_held_audio_replay_facts.push_back({operation, lifecycle->metadata.sequence,
                                             lifecycle->metadata.owner,
                                             core::BackendOperationCompleted{}});
    } else if (auto input =
                   terminal_input(*lifecycle, true, std::nullopt,
                                  cinematic_skipped ? PlaybackWaitOutcomeKind::Skipped
                                                    : PlaybackWaitOutcomeKind::Completed)) {
        result.inputs.push_back(std::move(*input));
    }
    return result;
}

core::Diagnostics RuntimePresentationBridge::set_active_text_phase(
    core::ActiveTextPresentationPhase phase, std::optional<core::InputFlowBlockerHandle> line_wait)
{
    if (phase == m_active_text_phase && (phase == core::ActiveTextPresentationPhase::Stable ||
                                         line_wait == m_active_text_line_wait))
        return {};
    if (phase != core::ActiveTextPresentationPhase::Stable) {
        if (!m_allocate_presentation_id)
            return one({.code = "presentation.id_allocator_unavailable",
                        .message = "ActiveText requires the runtime presentation ID allocator"});
        const auto operation = m_allocate_presentation_id();
        auto accepted = m_coordinator.accept(core::ActiveTextPresentationOperation{
            operation, phase, core::LayoutClockDomain::Gameplay});
        if (!accepted)
            return std::move(accepted).error();
        if (m_active_text_operation) {
            auto replaced = m_coordinator.replace(*m_active_text_operation, operation);
            if (!replaced) {
                auto diagnostics = std::move(replaced).error();
                auto cancelled = m_coordinator.cancel(
                    operation, core::PresentationCancellationReason::ExplicitRequest);
                if (!cancelled)
                    core::append_diagnostics(diagnostics, std::move(cancelled).error());
                return diagnostics;
            }
        }
        m_active_text_operation = operation;
        m_active_text_line_wait = line_wait;
        m_active_text_phase = phase;
        return {};
    }
    if (!m_active_text_operation) {
        m_active_text_phase = phase;
        return {};
    }
    const auto lifecycle =
        std::find_if(m_coordinator.lifecycles().begin(), m_coordinator.lifecycles().end(),
                     [&](const auto& value) {
                         return value.metadata.operation ==
                                core::PresentationOperationRef{*m_active_text_operation};
                     });
    if (lifecycle == m_coordinator.lifecycles().end())
        return one({.code = "presentation.active_text_lifecycle_missing",
                    .message = "ActiveText causal operation has no coordinator lifecycle"});
    auto completed = m_coordinator.acknowledge(
        {*m_active_text_operation, lifecycle->metadata.sequence,
         core::PresentationOperationOwner::GameplayRuntime, core::BackendOperationCompleted{}});
    if (!completed)
        return std::move(completed).error();
    m_active_text_operation.reset();
    m_active_text_line_wait.reset();
    m_active_text_phase = phase;
    return {};
}

std::optional<core::PresentationOperationId>
RuntimePresentationBridge::superseded_active_text_operation(
    core::InputFlowBlockerHandle line_wait) const noexcept
{
    return m_active_text_line_wait != line_wait ? m_active_text_operation : std::nullopt;
}

core::Diagnostics
RuntimePresentationBridge::reconcile_publication(const core::RuntimePresentationSnapshot& snapshot)
{
    auto reconciled = m_coordinator.reconcile_snapshot(snapshot);
    return reconciled ? core::Diagnostics{} : std::move(reconciled).error();
}

core::Diagnostics RuntimePresentationBridge::update_active_scene_prediction(
    const std::optional<runtime::RuntimeSceneExecutionSnapshot>& active_scene,
    const runtime::FlowPredictionContext& context)
{
    if (m_mandatory_asset_gate == nullptr)
        return {};
    if (!active_scene)
        return m_mandatory_asset_gate->update_active_scene_prediction_on_owner(nullptr, context);
    const runtime::ActiveScenePredictionRoot root{active_scene->scene, active_scene->position};
    return m_mandatory_asset_gate->update_active_scene_prediction_on_owner(&root, context);
}

core::Diagnostics RuntimePresentationBridge::update_active_dialogue_prediction(
    const std::optional<runtime::RuntimeDialogueExecutionSnapshot>& active_dialogue,
    const runtime::FlowPredictionContext& context)
{
    if (m_mandatory_asset_gate == nullptr)
        return {};
    if (!active_dialogue)
        return m_mandatory_asset_gate->update_active_dialogue_prediction_on_owner(nullptr, context);
    const runtime::ActiveDialoguePredictionRoot root{active_dialogue->dialogue,
                                                     active_dialogue->position};
    return m_mandatory_asset_gate->update_active_dialogue_prediction_on_owner(&root, context);
}

core::Diagnostics RuntimePresentationBridge::update_resident_room_prediction(
    const std::optional<runtime::ResidentRoomPredictionRoot>& resident_room,
    const runtime::FlowPredictionContext& context)
{
    if (m_mandatory_asset_gate == nullptr)
        return {};
    return m_mandatory_asset_gate->update_resident_room_prediction_on_owner(
        resident_room ? &*resident_room : nullptr, context);
}

core::Result<void, core::Diagnostics>
RuntimePresentationBridge::prime_snapshot_backend(const core::RuntimePresentationSnapshot& snapshot)
{
    m_primed_predecessor_snapshot = snapshot;
    if (!m_snapshot_backend)
        return core::Result<void, core::Diagnostics>::success();
    if (m_mandatory_asset_gate && !m_published_snapshot)
        return core::Result<void, core::Diagnostics>::success();
    auto primed = m_snapshot_backend(snapshot, {}, nullptr);
    if (!primed)
        return primed;
    // Runtime dispatch may already have reconciled the target before the host receives the exact
    // predecessor. Keep the predecessor retained, but restore the published target as current.
    if (m_published_snapshot && m_published_snapshot->revision != snapshot.revision)
        return m_snapshot_backend(*m_published_snapshot, {}, nullptr);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<bool, core::Diagnostics>
RuntimePresentationBridge::prepare_published_snapshot_resources()
{
    if (!m_published_snapshot || m_mandatory_asset_gate == nullptr)
        return core::Result<bool, core::Diagnostics>::success(true);

    if (m_pending_mandatory_snapshot) {
        if (!m_hold_mandatory_commit) {
            return core::Result<bool, core::Diagnostics>::failure(
                one({.code = "assets.mandatory_refresh_already_pending",
                     .message = "Cannot prepare localized presentation resources while another "
                                "mandatory publication is pending"}));
        }
        const auto state = m_mandatory_asset_gate->poll_on_owner();
        if (state.disposition == assets::MandatoryAssetGateDisposition::Pending)
            return core::Result<bool, core::Diagnostics>::success(false);
        if (state.disposition == assets::MandatoryAssetGateDisposition::Failed ||
            state.disposition == assets::MandatoryAssetGateDisposition::Canceled) {
            return core::Result<bool, core::Diagnostics>::failure(std::move(state.diagnostics));
        }
        return core::Result<bool, core::Diagnostics>::success(true);
    }

    const auto snapshot = *m_published_snapshot;
    auto commit_critical_snapshot = snapshot;
    // Active localized streaming-media replacement belongs to post-commit reconciliation. Exclude
    // already-playing audio from this bounded locale refresh so large media cannot hold the locale
    // commit open; physical replacement runs afterward under locale-transition generations.
    commit_critical_snapshot.desired_audio.clear();
    if (has_audio_sources(snapshot.stages.get())) {
        auto stages = std::make_shared<core::StageSnapshot>(*snapshot.stages);
        for (auto& stage : stages->stages)
            for (auto& node : stage.nodes)
                std::erase_if(node.attachments, [](const auto& attachment) {
                    return std::holds_alternative<core::AudioSource>(attachment);
                });
        commit_critical_snapshot.stages = std::move(stages);
    }
    auto started = m_mandatory_asset_gate->begin_on_owner(commit_critical_snapshot);
    if (started.disposition == assets::MandatoryAssetGateDisposition::Failed ||
        started.disposition == assets::MandatoryAssetGateDisposition::Canceled) {
        return core::Result<bool, core::Diagnostics>::failure(std::move(started.diagnostics));
    }
    m_hold_mandatory_commit = true;
    m_pending_mandatory_snapshot = snapshot;
    return core::Result<bool, core::Diagnostics>::success(
        started.disposition == assets::MandatoryAssetGateDisposition::Ready);
}

core::Result<void, core::Diagnostics>
RuntimePresentationBridge::commit_prepared_published_snapshot_resources()
{
    if (!m_hold_mandatory_commit || !m_pending_mandatory_snapshot)
        return core::Result<void, core::Diagnostics>::success();
    auto committed = commit_pending_mandatory_snapshot();
    if (committed)
        m_hold_mandatory_commit = false;
    return committed;
}

void RuntimePresentationBridge::begin_locale_media_transition()
{
    ++m_locale_transition_generation;
    if (m_locale_transition_generation == 0)
        ++m_locale_transition_generation;
    m_audio.begin_locale_audio_transition(m_locale_transition_generation);
    if (m_locale_media_transition_backend)
        m_locale_media_transition_backend(m_locale_transition_generation);
}

void RuntimePresentationBridge::bind_locale_media_transition_backend(
    std::function<void(std::uint64_t)> backend)
{
    m_locale_media_transition_backend = std::move(backend);
}

core::Result<void, core::Diagnostics>
RuntimePresentationBridge::reapply_published_snapshot_backend()
{
    if (!m_published_snapshot || !m_snapshot_backend)
        return core::Result<void, core::Diagnostics>::success();
    return m_snapshot_backend(*m_published_snapshot, {}, nullptr);
}

void RuntimePresentationBridge::cancel_prepared_published_snapshot_resources() noexcept
{
    if (!m_hold_mandatory_commit)
        return;
    if (m_mandatory_asset_gate)
        m_mandatory_asset_gate->rollback_candidate_on_owner();
    m_pending_mandatory_snapshot.reset();
    m_pending_snapshot_operation.reset();
    m_hold_mandatory_commit = false;
}

void RuntimePresentationBridge::admit_acoustics(const core::RuntimePresentationSnapshot& snapshot)
{
    if (m_audio.acoustics_admission_pending() || has_audio_sources(snapshot.stages.get()) ||
        std::ranges::any_of(snapshot.desired_audio,
                            [](const auto& audio) { return audio.spatial.has_value(); }))
        m_audio.admit_acoustics(snapshot.stages, snapshot.current_room);
}

core::Result<void, core::Diagnostics>
RuntimePresentationBridge::reconcile(const core::RuntimePresentationSnapshot& snapshot)
{
    admit_acoustics(snapshot);
    if (m_published_snapshot && *m_published_snapshot == snapshot) {
        if (m_pending_mandatory_snapshot && !m_hold_mandatory_commit &&
            *m_pending_mandatory_snapshot != snapshot) {
            m_mandatory_asset_gate->rollback_candidate_on_owner();
            m_pending_mandatory_snapshot.reset();
            m_pending_snapshot_operation.reset();
        }
        return core::Result<void, core::Diagnostics>::success();
    }
    if (m_pending_mandatory_snapshot && *m_pending_mandatory_snapshot == snapshot)
        return core::Result<void, core::Diagnostics>::success();
    // Phase-only ticks neither acquire new assets nor change desired audio.
    // Do not rotate demand/prefetch generations or re-prepare audio for them.
    if (m_mandatory_asset_gate && m_published_snapshot && !m_pending_mandatory_snapshot &&
        !m_reconciling_operation && !m_hold_mandatory_commit &&
        std::ranges::none_of(m_coordinator.lifecycles(), live_lifecycle) &&
        detail::model_phase_only_update(*m_published_snapshot, snapshot) &&
        m_mandatory_asset_gate->can_reuse_model_phase_on_owner(snapshot)) {
        if (m_snapshot_backend) {
            auto reconciled = m_snapshot_backend(snapshot, {}, nullptr);
            if (!reconciled)
                return reconciled;
        }
        m_mandatory_asset_gate->commit_model_phase_on_owner(snapshot);
        m_published_snapshot = snapshot;
        return core::Result<void, core::Diagnostics>::success();
    }
    if (m_mandatory_asset_gate) {
        const auto* cold_predecessor =
            !m_published_snapshot && m_reconciling_operation && m_primed_predecessor_snapshot
                ? &*m_primed_predecessor_snapshot
                : nullptr;
        auto started = m_mandatory_asset_gate->begin_on_owner(
            snapshot, assets::MandatoryAssetRequestGroup::Clock::now(), cold_predecessor);
        if (started.disposition == assets::MandatoryAssetGateDisposition::Failed ||
            started.disposition == assets::MandatoryAssetGateDisposition::Canceled) {
            return core::Result<void, core::Diagnostics>::failure(std::move(started.diagnostics));
        }
        if (std::exchange(m_readmit_cinematic_media, false) &&
            include_undelivered_cinematic_media(snapshot.revision))
            started = m_mandatory_asset_gate->poll_on_owner();
        m_pending_skip =
            snapshot.snap_audio_filters || (m_pending_mandatory_snapshot && m_pending_skip);
        m_pending_mandatory_snapshot = snapshot;
        m_pending_snapshot_operation = m_reconciling_operation;
        if (m_pending_snapshot_operation ||
            started.disposition == assets::MandatoryAssetGateDisposition::Pending)
            return core::Result<void, core::Diagnostics>::success();
        return commit_pending_mandatory_snapshot();
    }

    const bool reconstruct_audio = !m_published_snapshot;
    auto audio = m_audio.prepare_desired(snapshot.desired_audio, snapshot.effective_audio_filters,
                                         reconstruct_audio, snapshot.audio_filter_transitions,
                                         snapshot.snap_audio_filters, snapshot.stages.get());
    if (!audio)
        return audio;
    if (m_snapshot_backend) {
        auto reconciled = m_snapshot_backend(snapshot, {}, nullptr);
        if (!reconciled) {
            m_audio.discard_prepared_desired();
            return reconciled;
        }
    }
    auto committed_audio = m_audio.commit_prepared_desired();
    if (!committed_audio)
        return committed_audio;
    m_published_snapshot = snapshot;
    if (snapshot.snap_audio_filters && !reconstruct_audio)
        m_audio.snap_filters();
    m_audio.cancel_inactive_owners(snapshot.active_audio_owners);
    if (m_cinematic_host)
        m_cinematic_host->cancel_inactive_owners(snapshot.active_audio_owners);
    return core::Result<void, core::Diagnostics>::success();
}

bool RuntimePresentationBridge::include_undelivered_cinematic_media(
    core::PresentationSnapshotRevision revision)
{
    bool included = false;
    for (const auto& lifecycle : m_coordinator.lifecycles()) {
        const auto* id = std::get_if<core::PresentationOperationId>(&lifecycle.metadata.operation);
        const auto delivery = id ? m_coordinator.pending_finite_delivery(*id) : std::nullopt;
        const auto* finite =
            delivery ? std::get_if<core::FinitePresentationOperation>(&delivery->operation)
                     : nullptr;
        const auto* cinematic =
            finite ? std::get_if<core::CinematicVideoFiniteEffect>(&finite->effect) : nullptr;
        if (!cinematic)
            continue;
        auto common = finite->common;
        common.revisions.target = revision;
        // Unavailable media still reports through this operation's own delivery.
        if (m_mandatory_asset_gate->include_presentation_operation_on_owner(
                core::PlayVideoOperation{.common = common,
                                         .owner = cinematic->owner,
                                         .video = cinematic->video,
                                         .audio_source = cinematic->audio_source,
                                         .audio_asset = cinematic->audio_asset,
                                         .completion = std::nullopt}))
            included = true;
    }
    return included;
}

core::Result<void, core::Diagnostics> RuntimePresentationBridge::commit_pending_mandatory_snapshot()
{
    if (!m_pending_mandatory_snapshot || !m_mandatory_asset_gate)
        return core::Result<void, core::Diagnostics>::success();
    auto transaction = m_mandatory_asset_gate->take_ready_transaction_on_owner();
    if (!transaction) {
        return core::Result<void, core::Diagnostics>::failure(
            one({.code = "assets.mandatory_candidate_not_ready",
                 .message = "Mandatory asset leases were not ready for publication commit"}));
    }

    const auto candidate = *m_pending_mandatory_snapshot;
    const auto operation = std::exchange(m_pending_snapshot_operation, std::nullopt);
    const auto delivery =
        operation ? m_coordinator.pending_finite_delivery(*operation) : std::nullopt;
    const bool cinematic_delivery =
        delivery &&
        std::holds_alternative<core::FinitePresentationOperation>(delivery->operation) &&
        std::holds_alternative<core::CinematicVideoFiniteEffect>(
            std::get<core::FinitePresentationOperation>(delivery->operation).effect);
    const core::CoordinatedOperationDelivery* stage_delivery =
        (delivery && !cinematic_delivery) ? &*delivery : nullptr;
    auto group = std::exchange(m_group_layout_ids, {});
    if (operation && !m_published_snapshot && m_primed_predecessor_snapshot && m_snapshot_backend) {
        // The candidate lease scope now covers both revisions. Do not
        // publish the predecessor to the coordinator or commit its leases
        // separately; the target still owns the single admission boundary.
        auto primed = m_snapshot_backend(*m_primed_predecessor_snapshot, {}, nullptr);
        if (!primed) {
            m_pending_mandatory_snapshot.reset();
            return primed;
        }
    }
    const bool reconstruct_audio = !m_published_snapshot;
    const bool skip = std::exchange(m_pending_skip, false);
    // Frames drawn while assets loaded still show the predecessor.
    admit_acoustics(candidate);
    auto audio = m_audio.prepare_desired(
        candidate.desired_audio, candidate.effective_audio_filters, reconstruct_audio,
        candidate.audio_filter_transitions, skip, candidate.stages.get(),
        stage_delivery ? acoustic_transition(*stage_delivery) : std::nullopt);
    if (!audio) {
        m_pending_mandatory_snapshot.reset();
        return audio;
    }
    // The live backend invokes admission after Stage and Layout preparation, while
    // the predecessor's live frame and lease set are still available.
    const auto admit = [&]() -> core::Result<void, core::Diagnostics> {
        auto leases = transaction->commit_on_owner(m_published_snapshot.has_value());
        if (!leases)
            return core::Result<void, core::Diagnostics>::failure(one(std::move(leases).error()));
        return core::Result<void, core::Diagnostics>::success();
    };
    m_admission_layout_deliveries.clear();
    for (const auto id : group)
        if (auto extra = m_coordinator.pending_finite_delivery(id))
            m_admission_layout_deliveries.push_back(std::move(*extra));
    auto committed =
        m_snapshot_backend ? m_snapshot_backend(candidate, admit, stage_delivery) : admit();
    m_admission_layout_deliveries.clear();
    if (!committed) {
        m_audio.discard_prepared_desired();
        m_pending_mandatory_snapshot.reset();
        return committed;
    }
    auto committed_audio = m_audio.commit_prepared_desired();
    if (!committed_audio) {
        m_pending_mandatory_snapshot.reset();
        return committed_audio;
    }
    if (stage_delivery && m_snapshot_backend)
        m_coordinator.mark_delivered(*operation);
    if (m_snapshot_backend)
        for (const auto id : group)
            m_coordinator.mark_delivered(id);
    m_published_snapshot = candidate;
    if (skip && !reconstruct_audio)
        m_audio.snap_filters();
    m_audio.cancel_inactive_owners(candidate.active_audio_owners);
    if (m_cinematic_host)
        m_cinematic_host->cancel_inactive_owners(candidate.active_audio_owners);
    m_pending_mandatory_snapshot.reset();
    return core::Result<void, core::Diagnostics>::success();
}

void RuntimePresentationBridge::bind_mandatory_asset_gate(assets::MandatoryAssetGate* gate) noexcept
{
    if (m_mandatory_asset_gate == gate)
        return;
    if (m_mandatory_asset_gate)
        m_mandatory_asset_gate->rollback_candidate_on_owner();
    m_pending_mandatory_snapshot.reset();
    m_pending_snapshot_operation.reset();
    m_group_layout_ids.clear();
    m_admission_layout_deliveries.clear();
    m_hold_mandatory_commit = false;
    m_mandatory_asset_gate = gate;
}

bool RuntimePresentationBridge::mandatory_assets_pending() const noexcept
{
    return m_pending_mandatory_snapshot.has_value();
}

bool RuntimePresentationBridge::mandatory_assets_failed() const noexcept
{
    return m_mandatory_asset_gate && m_mandatory_asset_gate->failed_on_owner();
}

bool RuntimePresentationBridge::mandatory_asset_overlay_visible() const noexcept
{
    return m_mandatory_asset_gate && m_mandatory_asset_gate->overlay_visible_on_owner();
}

const core::LoadingProgress* RuntimePresentationBridge::mandatory_asset_progress() const noexcept
{
    return m_mandatory_asset_gate ? m_mandatory_asset_gate->progress_on_owner() : nullptr;
}

std::vector<core::AssetId> RuntimePresentationBridge::deferred_videos() const
{
    return m_mandatory_asset_gate ? m_mandatory_asset_gate->deferred_videos_on_owner()
                                  : std::vector<core::AssetId>{};
}

std::uint64_t RuntimePresentationBridge::deferred_video_wait_generation() const noexcept
{
    return m_mandatory_asset_gate
               ? m_mandatory_asset_gate->deferred_video_wait_generation_on_owner()
               : 0;
}

core::DiagnosticResult<void>
RuntimePresentationBridge::notify_prepared_video_installed(const core::AssetId& asset_id) noexcept
{
    if (!m_mandatory_asset_gate)
        return core::DiagnosticResult<void>::success();
    return m_mandatory_asset_gate->notify_prepared_video_installed_on_owner(asset_id);
}

core::DiagnosticResult<void> RuntimePresentationBridge::notify_placeholder_video_installed(
    const core::AssetId& asset_id) noexcept
{
    if (!m_mandatory_asset_gate)
        return core::DiagnosticResult<void>::success();
    return m_mandatory_asset_gate->notify_placeholder_video_installed_on_owner(asset_id);
}

void RuntimePresentationBridge::terminate(core::PresentationCancellationReason reason)
{
    m_coordinator.cancel_all(reason);
    m_coordinator.reset_backends(reason);
    m_coordinator.clear_session();
    m_active_text_operation.reset();
    m_active_text_line_wait.reset();
    if (m_mandatory_asset_gate)
        m_mandatory_asset_gate->rollback_candidate_on_owner();
    m_pending_mandatory_snapshot.reset();
    m_pending_snapshot_operation.reset();
    m_hold_mandatory_commit = false;
    m_published_snapshot.reset();
    m_primed_predecessor_snapshot.reset();
    m_active_text_phase = core::ActiveTextPresentationPhase::Stable;
    m_backend_facts.clear();
    m_held_audio_replay_facts.clear();
    m_audio_replay = false;
    m_readmit_cinematic_media = false;
    m_deferred_motion_markers.clear();
    m_pending_composition_markers.clear();
}

void RuntimePresentationBridge::begin_replacement(core::PresentationCancellationReason reason)
{
    if (m_retained_replacement)
        return;
    // A rejected replacement restarts these from the retained coordinator.
    if (m_cinematic_host)
        for (const auto& status : m_cinematic_host->playback_statuses())
            m_coordinator.retain_cinematic_playback(status);
    m_retained_replacement = std::make_unique<RetainedReplacement>(RetainedReplacement{
        std::move(m_coordinator), std::move(m_backend_facts), m_audio_replay,
        std::move(m_held_audio_replay_facts), m_active_text_operation, m_active_text_phase,
        m_active_text_line_wait, std::move(m_deferred_motion_markers),
        std::move(m_pending_composition_markers)});
    m_coordinator = core::PresentationCoordinator(this, this);
    m_audio.begin_replacement();
    terminate(reason);
}

void RuntimePresentationBridge::finish_replacement(bool admitted) noexcept
{
    if (!m_retained_replacement)
        return;
    m_audio.finish_replacement(admitted);
    if (!admitted) {
        // Preserve exact completion targets, barrier revisions and delivery
        // identity. Reconcile the visual snapshot on reactivation without
        // delivering any already-realized predecessor audio a second time.
        m_coordinator = std::move(m_retained_replacement->coordinator);
        m_coordinator.invalidate_visual_realizations();
        m_readmit_cinematic_media = m_mandatory_asset_gate != nullptr;
        m_backend_facts = std::move(m_retained_replacement->facts);
        m_audio_replay = m_retained_replacement->audio_replay;
        m_held_audio_replay_facts = std::move(m_retained_replacement->held_audio_replay_facts);
        m_active_text_operation = m_retained_replacement->active_text_operation;
        m_active_text_phase = m_retained_replacement->active_text_phase;
        m_active_text_line_wait = m_retained_replacement->active_text_line_wait;
        m_deferred_motion_markers = std::move(m_retained_replacement->deferred_motion_markers);
        m_pending_composition_markers =
            std::move(m_retained_replacement->pending_composition_markers);
    }
    m_retained_replacement.reset();
}

void RuntimePresentationBridge::reset(core::PresentationCancellationReason reason)
{
    m_group_layout_ids.clear();
    m_admission_layout_deliveries.clear();
    m_deferred_motion_markers.clear();
    m_pending_composition_markers.clear();
    m_held_audio_replay_facts.clear();
    m_audio.reset(reason);
    if (m_cinematic_host)
        m_cinematic_host->reset(reason);
    if (m_world_transition_backend)
        m_world_transition_backend->reset(reason);
}

void RuntimePresentationBridge::queue_composition_marker(
    const RuntimeStageMotionMarker& marker, std::vector<core::RuntimeInputMessage>& inputs)
{
    const auto* id = std::get_if<core::PresentationOperationId>(&marker.operation);
    if (!id || !marker.composition_signal)
        return;
    const auto key = std::pair{*id, marker.authored_index};
    if (m_pending_composition_markers.emplace(key, *marker.composition_signal).second)
        inputs.emplace_back(
            core::CompositionSignalInput{*marker.composition_signal, *id, marker.authored_index});
}

bool RuntimePresentationBridge::consume_composition_marker(
    const core::CompositionSignalInput& input)
{
    if (!input.operation || !input.marker_index)
        return false;
    const auto found = m_pending_composition_markers.find({*input.operation, *input.marker_index});
    if (found == m_pending_composition_markers.end() || found->second != input.emission)
        return false;
    m_pending_composition_markers.erase(found);
    return true;
}

void RuntimePresentationBridge::bind_presentation_id_allocator(
    std::function<core::PresentationOperationId()> allocator)
{
    m_allocate_presentation_id = std::move(allocator);
}

void RuntimePresentationBridge::bind_audio_id_allocator(
    std::function<core::AudioOperationId()> allocator)
{
    m_allocate_audio_id = std::move(allocator);
}

core::Result<void, core::Diagnostics>
RuntimePresentationBridge::bind_snapshot_backend(SnapshotBackend backend)
{
    m_snapshot_backend = std::move(backend);
    if (!m_snapshot_backend || !m_primed_predecessor_snapshot ||
        (m_mandatory_asset_gate && !m_published_snapshot))
        return core::Result<void, core::Diagnostics>::success();
    return m_snapshot_backend(*m_primed_predecessor_snapshot, {}, nullptr);
}

void RuntimePresentationBridge::bind_world_transition_backend(
    PresentationTransitionBackend* backend) noexcept
{
    m_world_transition_backend = backend;
}

void RuntimePresentationBridge::bind_cinematic_video_host(CinematicVideoPlaybackHost* host) noexcept
{
    m_cinematic_host = host;
}

} // namespace noveltea
