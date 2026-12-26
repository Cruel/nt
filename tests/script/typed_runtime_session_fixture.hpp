#pragma once

#include "../support/json_catch_string_makers.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_text_codec.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/script/stage_controller_context.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/runtime/runtime_session.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "fake_script_source.hpp"
#include "runtime_test_services.hpp"
#include "../support/phase5a_rollback_fixture.hpp"

#include <fstream>
#include <algorithm>
#include <functional>
#include <chrono>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>

#include <noveltea/core/json_access.hpp>

namespace noveltea::script::test::runtime_session_fixture {

using TypedRuntimeSession = runtime::RuntimeSession;

jsoncons::json load_document(std::string_view filename);

core::CompiledProject decode_document(jsoncons::json document, std::string source);

core::CompiledProject load_project(std::string_view filename,
                                   const std::function<void(jsoncons::json&)>& amend = {});

core::compiled::InventoryLocation player_inventory_location();

jsoncons::json scene_events(jsoncons::json instructions);

jsoncons::json set_global_property_instruction(std::string_view id, std::string_view property,
                                               jsoncons::json value);

core::CompiledProject make_immediate_audio_project(std::string source_name);

core::CompiledProject make_awaited_audio_cue_project(std::string source_name);

core::CompiledProject make_audio_semantic_wait_project(std::string source_name);

core::CompiledProject make_transition_group_project(std::string source_name,
                                                    bool wait_for_completion);

core::CompiledProject make_transition_dependency_project(std::string source_name);

core::CompiledProject make_transition_operation_wait_project(std::string source_name);

core::CompiledProject make_animated_room_project(std::string source_name, bool cut = false);

core::CompiledProject make_faulting_scene_project(std::string source_name);

void configure_detached_duration_flow(jsoncons::json& document, std::string_view owner);

void configure_scene_fast_forward_flow(jsoncons::json& document);

core::CompiledProject make_dialogue_cue_project(jsoncons::json cues, std::string source_name,
                                                std::optional<std::string> active_text = {},
                                                std::optional<std::string> default_speaker = {});

core::CompiledProject make_localized_lua_dialogue_project(
    std::string lua_source = "lua_localized_runs = (lua_localized_runs or 0) + 1; "
                             "return Text.__message(23, { name = 'Ada' })");

core::CompiledProject make_localized_lua_scene_choice_project();

core::CompiledProject
make_localized_lua_dialogue_choice_project(std::optional<bool> retained_window = std::nullopt);

core::CompiledProject make_localized_lua_dialogue_cue_project();

core::CompiledProject make_localized_dialogue_cue_project();

template<class T> core::StrongId<T> make_id(std::string value)
{
    auto id = core::StrongId<T>::create(std::move(value));
    REQUIRE(id);
    return std::move(id).value();
}

class FakePresentationRuntime final : public runtime::PresentationRuntimePort {
public:
    struct FakeCinematic {
        core::PresentationOperationId operation;
        core::PresentationOwner owner;
        core::AssetId video;
        StageMotionPosition position;
        float volume = 1.0F;
        bool muted = false;
        double source_duration_ms = 1000.0;
        std::vector<StagePlaybackMarker> source_markers;
    };
    std::vector<FakeCinematic> cinematics;
    std::vector<core::CinematicPlaybackTerminal> cinematic_terminals;
    std::vector<core::PresentationOperationId> detached_completions;
    std::map<std::string, std::vector<StagePlaybackMarker>> cinematic_markers_by_video;

    void detach_operation_completion(core::PresentationOperationId operation) noexcept override
    {
        detached_completions.push_back(operation);
    }

    std::vector<core::CinematicPlaybackTerminal> take_cinematic_terminals() override
    {
        return std::exchange(cinematic_terminals, {});
    }

    core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter& filter,
                       const PlaybackIdentity* expected, const StageMotionControl* control) override
    {
        using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
        FakeCinematic* entry = nullptr;
        for (auto it = cinematics.rbegin(); it != cinematics.rend(); ++it) {
            if (filter.operation && it->operation != *filter.operation)
                continue;
            if (filter.video && it->video != *filter.video)
                continue;
            if (filter.owner && it->owner != *filter.owner)
                continue;
            entry = &*it;
            break;
        }
        if (!entry) {
            return Result::failure({{expected ? "playback.stale" : "playback.unavailable",
                                     expected ? "Cinematic playback handle is stale."
                                              : "No active cinematic playback."}});
        }
        if (expected && expected != entry->position.identity.get())
            return Result::failure({{"playback.stale", "Replaced cinematic playback."}});
        auto& position = entry->position;
        if (control) {
            if (const auto* seek = std::get_if<StageMotionSeekTime>(control)) {
                if (!std::isfinite(seek->time_ms) || seek->time_ms < 0.0 ||
                    seek->time_ms > position.duration_ms)
                    return Result::failure({{"playback.invalid", "Out of range seek."}});
                position.time_ms = seek->time_ms;
                position.stopped = false;
                position.completed = !position.loop && position.time_ms >= position.duration_ms;
            } else if (const auto* seek_marker = std::get_if<StageMotionSeekMarker>(control)) {
                auto target = position.marker_time(seek_marker->marker);
                if (!target)
                    return Result::failure({{"playback.invalid", "Unknown cinematic marker."}});
                position.time_ms = *target;
                position.stopped = false;
                position.completed = !position.loop && position.time_ms >= position.duration_ms;
            } else if (std::holds_alternative<StageMotionPlay>(*control)) {
                position.paused = false;
                position.stopped = false;
                if (position.completed) {
                    position.time_ms = 0.0;
                    position.completed = false;
                }
            } else if (std::holds_alternative<StageMotionResume>(*control)) {
                position.paused = false;
                position.stopped = false;
            } else if (std::holds_alternative<StageMotionRestart>(*control)) {
                position.time_ms = 0.0;
                position.paused = false;
                position.stopped = false;
                position.completed = false;
            } else if (std::holds_alternative<StageMotionStop>(*control)) {
                position.time_ms = 0.0;
                position.paused = true;
                position.stopped = true;
                position.completed = false;
            } else if (std::holds_alternative<StageMotionPause>(*control)) {
                position.paused = true;
            } else if (std::holds_alternative<StageMotionCancelWaits>(*control)) {
                // Non-destructive no-op.
            } else if (const auto* speed = std::get_if<StageMotionSpeed>(control)) {
                if (!std::isfinite(speed->speed) || speed->speed <= 0.0 || speed->speed > 64.0)
                    return Result::failure({{"playback.invalid", "Invalid speed."}});
                position.speed = speed->speed;
            } else if (const auto* range = std::get_if<StageMotionRange>(control)) {
                if (range->start_ms >= range->end_ms ||
                    static_cast<double>(range->end_ms) > entry->source_duration_ms)
                    return Result::failure({{"playback.invalid", "Invalid range."}});
                position.range = *range;
                position.duration_ms = static_cast<double>(range->end_ms - range->start_ms);
                position.loop_end_ms = position.duration_ms;
                position.time_ms = 0.0;
                position.completed = false;
                position.markers.clear();
                for (const auto& m : entry->source_markers) {
                    if (m.time_ms >= static_cast<double>(range->start_ms) &&
                        m.time_ms <= static_cast<double>(range->end_ms)) {
                        position.markers.push_back(
                            {m.id, m.time_ms - static_cast<double>(range->start_ms)});
                    }
                }
            } else if (const auto* loop = std::get_if<StageMotionLoop>(control)) {
                position.loop = loop->loop;
                if (loop->loop)
                    position.completed = false;
            } else {
                return Result::failure({{"playback.unsupported", "Unsupported command."}});
            }
        }
        return Result::success(core::CinematicPlaybackStatus{
            .operation = entry->operation,
            .position = position,
            .volume = entry->volume,
            .muted = entry->muted,
            .autoplay_blocked = false,
            .master_clock = entry->muted || std::abs(position.speed - 1.0) > 1e-6
                                ? core::CinematicMasterClock::Gameplay
                                : core::CinematicMasterClock::Audio,
        });
    }

    core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted) override
    {
        using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
        auto found = std::ranges::find_if(
            cinematics, [&](const FakeCinematic& entry) { return entry.operation == operation; });
        if (found == cinematics.end()) {
            return Result::failure({{expected ? "playback.stale" : "playback.unavailable",
                                     "Cinematic playback is unavailable."}});
        }
        if (expected && expected != found->position.identity.get())
            return Result::failure({{"playback.stale", "Replaced cinematic playback."}});
        if (volume)
            found->volume = *volume;
        if (muted)
            found->muted = *muted;
        return cinematic_playback({.operation = operation}, expected, nullptr);
    }

    void finish_cinematic(core::PresentationOperationId operation, PlaybackWaitOutcomeKind outcome,
                          std::optional<core::Diagnostic> failure = std::nullopt)
    {
        auto found = std::ranges::find_if(
            cinematics, [&](const FakeCinematic& entry) { return entry.operation == operation; });
        if (found == cinematics.end())
            return;
        auto final_pos = found->position;
        if (outcome == PlaybackWaitOutcomeKind::Completed) {
            final_pos.time_ms = final_pos.duration_ms;
            final_pos.completed = true;
            final_pos.paused = false;
            final_pos.stopped = false;
        }
        cinematic_terminals.push_back(core::CinematicPlaybackTerminal{
            .operation = found->operation,
            .identity = found->position.identity,
            .final_position = std::move(final_pos),
            .outcome = outcome,
            .failure = std::move(failure),
        });
        cinematics.erase(found);
        std::erase(active_presentation_operations, operation);
    }

    std::map<std::string, StageMotionPosition> playback;
    std::map<std::string, core::Diagnostic> playback_failures;
    core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId,
                   const PlaybackIdentity* expected, const StageMotionControl* control) override
    {
        using Result = core::Result<StageMotionPosition, core::Diagnostics>;
        const auto slot = key.mount.slot.text();
        if (const auto failed = playback_failures.find(slot); failed != playback_failures.end())
            return Result::failure({failed->second});
        auto& position = playback[slot];
        if (!position.identity)
            position.identity = std::make_shared<PlaybackIdentity>();
        if (expected && expected != position.identity.get())
            return Result::failure({{"playback.stale", "Replaced playback."}});
        if (control) {
            if (const auto* seek = std::get_if<StageMotionSeekTime>(control)) {
                position.time_ms = seek->time_ms;
                position.stopped = false;
                if (!position.loop && position.duration_ms > 0 &&
                    position.time_ms >= position.duration_ms)
                    position.completed = true;
            } else if (const auto* seek_marker = std::get_if<StageMotionSeekMarker>(control)) {
                auto target = position.marker_time(seek_marker->marker);
                if (!target)
                    return Result::failure({{"playback.invalid", "Unknown playback marker."}});
                position.time_ms = *target;
                position.stopped = false;
                if (!position.loop && position.duration_ms > 0 &&
                    position.time_ms >= position.duration_ms)
                    position.completed = true;
            } else if (std::holds_alternative<StageMotionPlay>(*control)) {
                position.paused = false;
                position.stopped = false;
                if (position.completed) {
                    position.time_ms = 0;
                    position.completed = false;
                }
            } else if (std::holds_alternative<StageMotionResume>(*control)) {
                position.paused = false;
                position.stopped = false;
            } else if (std::holds_alternative<StageMotionRestart>(*control)) {
                position.time_ms = 0;
                position.paused = false;
                position.stopped = false;
                position.completed = false;
            } else if (std::holds_alternative<StageMotionStop>(*control)) {
                position.time_ms = 0;
                position.paused = true;
                position.stopped = true;
                position.completed = false;
            } else if (std::holds_alternative<StageMotionPause>(*control))
                position.paused = true;
            else if (std::holds_alternative<StageMotionCancelWaits>(*control)) {
                // Non-destructive no-op.
            } else if (const auto* speed = std::get_if<StageMotionSpeed>(control);
                       speed && speed->speed > 0)
                position.speed = speed->speed;
            else if (const auto* range = std::get_if<StageMotionRange>(control)) {
                position.range = *range;
                position.duration_ms = static_cast<double>(range->end_ms - range->start_ms);
                position.time_ms = 0;
            } else if (const auto* loop = std::get_if<StageMotionLoop>(control))
                position.loop = loop->loop;
            else
                return Result::failure({{"playback.unsupported", "Unsupported test command."}});
        }
        return Result::success(position);
    }
    std::function<core::ModelPoseInputMap(const core::StageSnapshot&)> model_pose_source;
    [[nodiscard]] core::ModelPoseInputMap
    model_pose_inputs(const core::StageSnapshot& snapshot) const override
    {
        return model_pose_source ? model_pose_source(snapshot) : core::ModelPoseInputMap{};
    }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_operation_snapshot(const core::RuntimePresentationSnapshot& snapshot,
                                 core::PresentationOperationId operation) override
    {
        last_candidate_operation = operation;
        return reconcile_snapshot(snapshot);
    }
    std::optional<core::PresentationOperationId> last_candidate_operation;
    [[nodiscard]] bool
    operation_publication_pending(core::PresentationOperationId) const noexcept override
    {
        return defer_operation_publication;
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_snapshot(const core::RuntimePresentationSnapshot& snapshot) override
    {
        reconciled_snapshots.push_back(snapshot);
        if (snapshot.stages)
            for (const auto& [key, saved] : snapshot.stages->controlled_playback) {
                auto [it, inserted] = playback.try_emplace(key.mount.slot.text());
                if (inserted)
                    it->second.time_ms = saved.time_ms;
            }
        if (reject_reconcile ||
            (reject_reconcile_call && reconciled_snapshots.size() == *reject_reconcile_call))
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "presentation.test_reconcile_failed",
                  .message = "Test presentation service rejected snapshot reconciliation"}});
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::PresentationOperation& operation) override
    {
        presentation_operations.push_back(operation);
        if (track_presentation_liveness) {
            active_presentation_operations.push_back(
                operation.visit([](const auto& value) { return value.common.id; }));
        }
        if (const auto* video = operation.get_if<core::PlayVideoOperation>()) {
            const double dur = static_cast<double>(video->common.duration.count());
            std::vector<StagePlaybackMarker> markers;
            if (auto found = cinematic_markers_by_video.find(video->video.text());
                found != cinematic_markers_by_video.end())
                markers = found->second;
            FakeCinematic entry{
                .operation = video->common.id,
                .owner = video->owner,
                .video = video->video,
                .position =
                    StageMotionPosition{
                        .time_ms = 0.0,
                        .frame_index = 0,
                        .frame_count = 0,
                        .paused = false,
                        .duration_ms = dur,
                        .speed = 1.0,
                        .loop = false,
                        .stopped = false,
                        .completed = false,
                        .identity = video->identity ? video->identity
                                                    : std::make_shared<PlaybackIdentity>(),
                        .range = std::nullopt,
                        .loop_count = 0,
                        .markers = markers,
                        .loop_start_ms = 0.0,
                        .loop_end_ms = dur,
                    },
                .volume = static_cast<float>(video->volume),
                .muted = video->muted,
                .source_duration_ms = dur,
                .source_markers = markers,
            };
            cinematics.push_back(std::move(entry));
            if (const auto& saved = video->restored) {
                if (saved->transport.range) {
                    const StageMotionControl range = *saved->transport.range;
                    (void)cinematic_playback({.operation = video->common.id}, nullptr, &range);
                }
                auto& position = cinematics.back().position;
                position.time_ms = saved->transport.time_ms;
                position.speed = saved->transport.speed;
                position.paused = saved->transport.paused;
                position.stopped = saved->transport.stopped;
                position.loop = saved->transport.loop;
                position.loop_count = saved->loop_count;
            }
            for (const auto& ctrl : video->initial_controls)
                (void)cinematic_playback({.operation = video->common.id}, nullptr, &ctrl);
        }
        if (reject_presentation)
            return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
                {{.code = "presentation.test_rejected",
                  .message = "Test presentation service rejected finite work"}});
        if (install_barrier_on_presentation_accept) {
            const auto* group = operation.get_if<core::SceneTransitionGroupOperation>();
            const auto* room = operation.get_if<core::RoomNavigationTransitionOperation>();
            const auto* video = operation.get_if<core::PlayVideoOperation>();
            const auto operation_id =
                group != nullptr && group->completion   ? std::optional{group->common.id}
                : room != nullptr                       ? std::optional{room->common.id}
                : video != nullptr && video->completion ? std::optional{video->common.id}
                                                        : std::nullopt;
            if (operation_id) {
                status.revision = core::CheckpointStatusRevision::from_number(2);
                status.active_barriers = {
                    {core::CheckpointBarrierId::from_number(1),
                     core::PresentationCheckpointBarrierSource{*operation_id},
                     core::CheckpointBarrierKind::PresentationCausalOperation}};
            }
        }
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::success({true});
    }

    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::AudioOperation& operation) override
    {
        audio_operations.push_back(operation);
        if (reject_audio) {
            return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
                {{.code = "presentation.test_rejected",
                  .message = "Test presentation service rejected audio"}});
        }
        if (install_barrier_on_audio_accept) {
            status.revision = core::CheckpointStatusRevision::from_number(2);
            status.active_barriers = {{core::CheckpointBarrierId::from_number(1),
                                       core::PresentationCheckpointBarrierSource{operation.id},
                                       core::CheckpointBarrierKind::PresentationCausalOperation}};
        }
        if (reentrant_session && !nested_dispatch)
            nested_dispatch =
                reentrant_session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::success({true});
    }

    core::Result<std::size_t, core::Diagnostics>
    seek_audio(const core::AudioSeekOperation& operation) override
    {
        audio_seeks.push_back(operation);
        return core::Result<std::size_t, core::Diagnostics>::success(
            std::holds_alternative<core::DesiredAudioOperationTarget>(operation.target) ? 1 : 2);
    }

    void set_audio_replay(bool active) override { audio_replay = active; }
    core::Result<void, core::Diagnostics>
    settle_audio_replay(core::AudioOperationId operation,
                        core::AudioBoundaryOutcome outcome) override
    {
        if (!audio_replay)
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "test.replay_inactive", .message = "Replay is not active"}});
        replayed_audio.emplace_back(operation, outcome);
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] const core::PresentationCheckpointStatus&
    checkpoint_status() const noexcept override
    {
        return status;
    }

    [[nodiscard]] bool
    presentation_operation_active(core::PresentationOperationId operation) const noexcept override
    {
        return std::find(active_presentation_operations.begin(),
                         active_presentation_operations.end(),
                         operation) != active_presentation_operations.end();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) override
    {
        cursor_name = std::move(name);
        cursor_asset.reset();
        ++cursor_set_calls;
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) override
    {
        cursor_name.reset();
        cursor_asset = std::move(asset);
        cursor_hotspot_x = hotspot_x;
        cursor_hotspot_y = hotspot_y;
        ++cursor_set_calls;
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics> clear_gameplay_cursor() override
    {
        cursor_name.reset();
        cursor_asset.reset();
        cursor_hotspot_x.reset();
        cursor_hotspot_y.reset();
        ++cursor_clear_calls;
        return core::Result<void, core::Diagnostics>::success();
    }

    void terminate(core::PresentationCancellationReason reason) override
    {
        terminations.push_back(reason);
    }

    core::PresentationCheckpointStatus status{core::CheckpointStatusRevision::from_number(1), {}};
    std::vector<core::RuntimePresentationSnapshot> reconciled_snapshots;
    std::vector<core::PresentationOperation> presentation_operations;
    std::vector<core::PresentationOperationId> active_presentation_operations;
    std::vector<core::AudioOperation> audio_operations;
    std::vector<core::AudioSeekOperation> audio_seeks;
    bool audio_replay = false;
    std::vector<std::pair<core::AudioOperationId, core::AudioBoundaryOutcome>> replayed_audio;
    std::vector<core::PresentationCancellationReason> terminations;
    std::optional<std::string> cursor_name;
    std::optional<core::AssetId> cursor_asset;
    std::optional<std::uint32_t> cursor_hotspot_x;
    std::optional<std::uint32_t> cursor_hotspot_y;
    std::size_t cursor_set_calls = 0;
    std::size_t cursor_clear_calls = 0;
    bool reject_audio = false;
    bool reject_presentation = false;
    bool reject_reconcile = false;
    bool defer_operation_publication = false;
    std::optional<std::size_t> reject_reconcile_call;
    bool install_barrier_on_audio_accept = false;
    bool install_barrier_on_presentation_accept = false;
    bool track_presentation_liveness = false;
    TypedRuntimeSession* reentrant_session = nullptr;
    std::optional<runtime::RuntimeDispatchResult> nested_dispatch;
};

template<class T>
concept HasPublicBeginDispatchTransaction =
    requires(T& value) { value.begin_dispatch_transaction(); };

template<class T>
concept HasPublicSettleDispatchTransaction =
    requires(T& value) { value.settle_dispatch_transaction(); };

enum class DispatchArtifactKind {
    Publication,
    Notification,
    SaveOutcome,
    Observation
};

bool has_output_kind(const runtime::RuntimeDispatchResult& result, DispatchArtifactKind kind);

bool diagnostics_have_code(const core::Diagnostics& diagnostics, std::string_view code);

runtime::RuntimeDispatchResult dispatch_settled(TypedRuntimeSession& session,
                                                core::RuntimeInputMessage input);

inline const core::TypedRuntimeUIViewState&
published_view(const runtime::RuntimeDispatchResult& result)
{
    REQUIRE(result.publication.has_value());
    return result.publication->gameplay_ui;
}

class RecordingScriptPort final : public runtime::ScriptInvocationPort {
public:
    explicit RecordingScriptPort(ScriptRuntime& delegate) noexcept : m_delegate(delegate) {}

    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    invoke(const runtime::ScriptInvocationRequest& request,
           const runtime::RuntimeCapabilitySet& capabilities) override
    {
        return m_delegate.invoke(request, capabilities);
    }

    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    resume(const core::ScriptInvocationHandle& invocation,
           const runtime::RuntimeCapabilitySet& capabilities) override
    {
        return m_delegate.resume(invocation, capabilities);
    }

    [[nodiscard]] core::Result<runtime::ProjectHookInvocationResult, runtime::ScriptInvocationError>
    invoke_project_hook(const runtime::ProjectHookInvocationRequest& request,
                        const runtime::RuntimeCapabilitySet& capabilities) override
    {
        return m_delegate.invoke_project_hook(request, capabilities);
    }

    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    run_project_on_game_ready(const runtime::RuntimeCapabilitySet& capabilities) override
    {
        ++ready_calls;
        ready_profiles.push_back(capabilities.profile());
        ready_locales.push_back(runtime_locale);
        if (fail_next_ready) {
            fail_next_ready = false;
            return core::Result<void, runtime::ScriptInvocationError>::failure(
                {.code = runtime::ScriptInvocationErrorCode::RuntimeFailed,
                 .message = "On Game Ready failed for test",
                 .chunk = "module:test#on_ready",
                 .traceback = "module:test#on_ready: failure"});
        }
        return m_delegate.run_project_on_game_ready(capabilities);
    }

    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    invoke_playback_callback(const PlaybackEventPayload& payload,
                             const runtime::RuntimeCapabilitySet& capabilities) override
    {
        return m_delegate.invoke_playback_callback(payload, capabilities);
    }

    void disconnect_playback_callback(std::uint64_t subscription_id) noexcept override
    {
        m_delegate.disconnect_playback_callback(subscription_id);
    }

    void cancel(const core::ScriptInvocationHandle& invocation,
                runtime::ScriptCancellationReason reason) override
    {
        m_delegate.cancel(invocation, reason);
    }

    void invalidate_capabilities(runtime::CapabilityGeneration generation) noexcept override
    {
        m_delegate.invalidate_capabilities(generation);
    }

    void set_runtime_locale(std::string_view locale) noexcept override
    {
        runtime_locale = locale;
        m_delegate.set_runtime_locale(locale);
    }

    std::size_t ready_calls = 0;
    bool fail_next_ready = false;
    std::vector<runtime::RuntimeCapabilityProfile> ready_profiles;
    std::vector<std::string> ready_locales;
    std::string runtime_locale;

private:
    ScriptRuntime& m_delegate;
};

struct Fixture {
    core::CompiledProject project;
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    RecordingScriptPort script_port{runtime};
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    std::unique_ptr<TypedRuntimeSession> session;
    runtime::RuntimeBudgetConfiguration runtime_budget;
    TypedRuntimeSession::VideoDurationLookup video_duration_lookup;

    explicit Fixture(std::string_view filename = "comprehensive.json",
                     runtime::RuntimeBudgetConfiguration budget = {},
                     const std::function<void(jsoncons::json&)>& amend = {},
                     TypedRuntimeSession::MotionDurationLookup motion_duration_lookup = {},
                     TypedRuntimeSession::VideoDurationLookup video_lookup = {})
        : project(load_project(filename, amend)), runtime_budget(budget),
          video_duration_lookup(std::move(video_lookup))
    {
        sources.add("project:/scripts/layout.lua", "return { fixture = true }\n");
        sources.add("project:/scripts/bootstrap.lua", "return {}\n");
        REQUIRE(runtime.initialize({&sources}));
        REQUIRE(runtime.execute("function initialize_fixture() end\n"
                                "function after_enter_start() end\n"
                                "function before_leave_start() end\n"
                                "function can_leave_start() return true end\n"
                                "function can_unlock() return true end\n"
                                "function combine_items() end\n"
                                "function hall_description() return 'Hall' end\n"
                                "function key_label() return 'Key' end\n"
                                "function tower_open() return true end\n"
                                "function show_hero() return true end\n"
                                "function dynamic_line() return 'Dynamic line.' end\n"
                                "function run_scene_effect() end\n"
                                "function take_layout_branch() return false end\n"
                                "function can_transition() return true end\n"
                                "function prepare_transition() end\n"
                                "function transition_label() return 'Transition' end\n",
                                "typed-session-fixture"));
        REQUIRE(runtime.prepare_project_modules(project));
        auto bootstrapped = runtime.run_project_bootstrap();
        const auto bootstrap_error = bootstrapped ? std::string{} : bootstrapped.error().message;
        INFO(bootstrap_error);
        REQUIRE(static_cast<bool>(bootstrapped));
        REQUIRE(runtime.freeze_project_hooks());
        auto created = test_support::create_runtime_session(
            project, script_port, presentation, saves, "en", runtime_budget,
            std::move(motion_duration_lookup), runtime::RuntimeProfileContext{},
            video_duration_lookup);
        REQUIRE(created);
        session = std::move(created).value();
    }
};

void commit_reset_candidate(Fixture& fixture);

void commit_load_candidate(Fixture& fixture, core::TypedSaveSlotId slot);

void prepare_project_scripts(ScriptRuntime& runtime, const core::CompiledProject& project);

inline const core::MountedStageNode& stage_node_named(const core::StageSnapshot& snapshot,
                                                      std::string_view id)
{
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (node.key.address.terminal.back().text() == id)
                return node;
    FAIL("Missing Stage Node " << id);
    std::abort();
}

core::Result<void, ScriptError> execute_session_lua(TypedRuntimeSession& session,
                                                    ScriptRuntime& runtime, std::string source,
                                                    std::string chunk_name);

core::Result<void, ScriptError> execute_session_lua(Fixture& fixture, std::string source,
                                                    std::string chunk_name);

core::Result<void, ScriptError>
execute_session_lua_with_profile(Fixture& fixture, std::string source, std::string chunk_name,
                                 runtime::RuntimeCapabilityProfile profile);

} // namespace noveltea::script::test::runtime_session_fixture
