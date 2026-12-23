#include "noveltea/core/deferred_video.hpp"
#include "noveltea/runtime/runtime_session.hpp"
#include "noveltea/core/video_motion_markers.hpp"

#include "noveltea/core/stage_motion.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/runtime/runtime_executor.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace noveltea::runtime {
namespace {

core::Diagnostics as_diagnostics(RuntimeExecutionError error)
{
    if (auto* diagnostics = std::get_if<core::Diagnostics>(&error))
        return std::move(*diagnostics);
    return {core::Diagnostic{.code = "runtime.script_failed",
                             .message = std::get<ScriptInvocationError>(error).message}};
}

template<class T> const T* active_blocker(const RuntimeExecutor& kernel)
{
    return kernel.state().blocker() ? std::get_if<T>(&*kernel.state().blocker()) : nullptr;
}

} // namespace

std::optional<core::PresentationOperationId>
RuntimeSession::scene_video_event_operation(const core::FlowFrameId& owner,
                                            const core::SceneId& scene,
                                            const core::SceneStepId& event) const noexcept
{
    for (auto it = m_scene_event_presentation_operations.rbegin();
         it != m_scene_event_presentation_operations.rend(); ++it) {
        if (it->owner == owner && it->scene == scene && it->event == event &&
            (m_presentation.presentation_operation_active(it->operation) ||
             (m_staged_cinematic && m_staged_cinematic->operation == it->operation)))
            return it->operation;
    }
    return std::nullopt;
}

bool RuntimeSession::scene_event_presentation_operation_active(
    const core::FlowFrameId& owner, const core::SceneId& scene,
    const core::SceneStepId& event) const noexcept
{
    return scene_video_event_operation(owner, scene, event).has_value();
}
void RuntimeSession::record_scene_event_presentation_operation(
    core::PresentationOperationId operation)
{
    const auto* source = m_kernel->pending_presentation_source_state();
    if (source == nullptr || source->flow_stack().empty())
        return;
    const auto* frame = std::get_if<core::SceneFrame>(&source->flow_stack().back());
    if (frame == nullptr || !frame->position.next_step)
        return;
    const auto event = *frame->position.next_step;
    std::erase_if(m_scene_event_presentation_operations,
                  [&](const SceneEventPresentationOperation& candidate) {
                      return candidate.owner == frame->frame_id &&
                             candidate.scene == frame->scene && candidate.event == event;
                  });
    m_scene_event_presentation_operations.push_back(
        {frame->frame_id, frame->scene, event, operation});
}

void RuntimeSession::prune_scene_event_presentation_operations()
{
    std::erase_if(m_scene_event_presentation_operations,
                  [this](const SceneEventPresentationOperation& operation) {
                      return !m_presentation.presentation_operation_active(operation.operation);
                  });
}

void RuntimeSession::record_active_cinematic(const core::PlayVideoOperation& operation)
{
    core::ActiveCinematic cinematic{
        .operation = operation.common.id,
        .owner = operation.owner,
        .video = operation.video,
        .audio_source = operation.audio_source,
        .audio_asset = operation.audio_asset,
        .background_audio_mix = operation.background_audio_mix,
        .presentation = operation.presentation,
        .volume = operation.volume,
        .muted = operation.muted,
    };
    if (m_staged_cinematic && m_staged_cinematic->operation == operation.common.id) {
        const auto& position = m_staged_cinematic->position;
        cinematic.playback = {position.snapshot(), position.loop_count};
    }
    if (const auto found =
            std::ranges::find(m_scene_event_presentation_operations, operation.common.id,
                              &SceneEventPresentationOperation::operation);
        found != m_scene_event_presentation_operations.end()) {
        // Lua playback also records the Scene Event that ran the script; only a Play Video
        // Event is a durable target for later Events.
        const auto* scene = m_project.find_scene(found->scene);
        if (scene && std::ranges::any_of(scene->program.instructions, [&](const auto& value) {
                const auto* play = std::get_if<core::compiled::PlayVideoInstruction>(&value);
                return play && play->id == found->event;
            }))
            cinematic.source_event =
                core::CinematicSceneEvent{found->owner, found->scene, found->event};
    }
    m_kernel->state().m_cinematics.push_back(std::move(cinematic));
}

void RuntimeSession::sample_active_cinematics()
{
    auto& cinematics = m_kernel->state().m_cinematics;
    if (std::erase_if(cinematics, [this](const core::ActiveCinematic& cinematic) {
            return cinematic.operation &&
                   !m_presentation.presentation_operation_active(*cinematic.operation);
        }) != 0)
        m_transaction_impacts.record(MutationImpact::StructuralStateChanged);
    for (auto& cinematic : cinematics) {
        if (!cinematic.operation)
            continue;
        // Accepted media may still be loading. Its starting state stays authoritative until then.
        const auto status = m_presentation.cinematic_playback({.operation = *cinematic.operation},
                                                              nullptr, nullptr);
        if (!status)
            continue;
        const auto& live = *status.value_if();
        const core::CinematicPlaybackState sampled{live.position.snapshot(),
                                                   live.position.loop_count};
        auto advanced = cinematic.playback;
        advanced.transport.time_ms = sampled.transport.time_ms;
        advanced.loop_count = sampled.loop_count;
        if (advanced != sampled || static_cast<float>(cinematic.volume) != live.volume ||
            cinematic.muted != live.muted) {
            cinematic.volume = static_cast<double>(live.volume);
            cinematic.muted = live.muted;
            m_transaction_impacts.record(MutationImpact::StructuralStateChanged);
        } else if (cinematic.playback != sampled) {
            m_transaction_impacts.record(MutationImpact::TimeStateChanged);
        }
        cinematic.playback = sampled;
    }
}

void RuntimeSession::admit_restored_cinematics(const core::PresentationRevisionBinding& revisions,
                                               core::Diagnostics& diagnostics)
{
    const auto drop = [&](const core::AssetId& video, core::Diagnostics reasons) {
        diagnostics.push_back(diagnostic("presentation.cinematic_restore_unavailable",
                                         "Restored cinematic '" + video.text() +
                                             "' is unavailable and was not resumed."));
        diagnostics.back().severity = core::ErrorSeverity::Warning;
        for (auto& reason : reasons) {
            reason.severity = core::ErrorSeverity::Warning;
            diagnostics.push_back(std::move(reason));
        }
    };
    std::erase_if(m_kernel->state().m_cinematics, [&](core::ActiveCinematic& cinematic) {
        if (cinematic.operation)
            return false;
        const auto duration_ms = m_video_duration_lookup
                                     ? m_video_duration_lookup(cinematic.video, m_runtime_locale)
                                     : std::optional<std::uint64_t>{1000};
        if (!duration_ms || *duration_ms == 0) {
            drop(cinematic.video, {});
            return true;
        }
        const bool previously_viewed =
            m_profile.state().seen().contains(core::SeenVideoAsset{cinematic.video});
        const auto id = allocate_presentation_operation_id();
        auto accepted = accept_presentation(core::PlayVideoOperation{
            .common = {id, std::chrono::milliseconds{static_cast<std::int64_t>(*duration_ms)},
                       core::cinematic_skip_permitted(cinematic.presentation.skip_policy,
                                                      cinematic.presentation.allow_player_controls,
                                                      previously_viewed),
                       core::LayoutClockDomain::Gameplay, revisions},
            .owner = cinematic.owner,
            .video = cinematic.video,
            .audio_source = cinematic.audio_source,
            .audio_asset = cinematic.audio_asset,
            .volume = cinematic.volume,
            .muted = cinematic.muted,
            .background_audio_mix = cinematic.background_audio_mix,
            .presentation = cinematic.presentation,
            .completion = std::nullopt,
            .identity = std::make_shared<PlaybackIdentity>(),
            .restored = cinematic.playback,
        });
        if (!accepted) {
            drop(cinematic.video, std::move(accepted).error());
            return true;
        }
        cinematic.operation = id;
        if (const auto& source = cinematic.source_event)
            m_scene_event_presentation_operations.push_back(
                {source->invocation, source->scene, source->event, id});
        return false;
    });
}

core::Result<void, core::Diagnostics> RuntimeSession::set_gameplay_cursor(std::string name)
{
    static constexpr std::array<std::string_view, 13> system_names{
        "default",     "pointer",   "text",      "wait",        "progress",    "crosshair", "move",
        "not-allowed", "ns-resize", "ew-resize", "nesw-resize", "nwse-resize", "none"};
    const bool system = std::ranges::find(system_names, name) != system_names.end();
    const bool named = std::ranges::any_of(m_project.settings().cursors.named,
                                           [&](const auto& cursor) { return cursor.id == name; });
    if (!system && !named) {
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{diagnostic(
            "runtime.cursor.invalid_name", "Unknown gameplay cursor name '" + name + "'")});
    }
    return m_presentation.set_gameplay_cursor(std::move(name));
}

core::Result<void, core::Diagnostics>
RuntimeSession::set_gameplay_cursor_image(core::AssetId asset,
                                          std::optional<std::uint32_t> hotspot_x,
                                          std::optional<std::uint32_t> hotspot_y)
{
    if (hotspot_x.has_value() != hotspot_y.has_value()) {
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{
            diagnostic("runtime.cursor.invalid_hotspot",
                       "Cursor hotspot_x and hotspot_y must be provided together")});
    }
    const auto* definition = m_project.find_asset(asset);
    if (definition == nullptr || definition->kind != core::compiled::AssetKind::Image ||
        !definition->width || !definition->height || *definition->width == 0 ||
        *definition->height == 0) {
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{diagnostic(
            "runtime.cursor.invalid_image_asset",
            "Gameplay cursor images require an existing Image Asset ID with dimensions")});
    }
    if (hotspot_x && (*hotspot_x >= *definition->width || *hotspot_y >= *definition->height)) {
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{
            diagnostic("runtime.cursor.invalid_hotspot",
                       "Gameplay cursor hotspot must be inside the source image")});
    }
    if (!hotspot_x) {
        hotspot_x = *definition->width / 2;
        hotspot_y = *definition->height / 2;
    }
    return m_presentation.set_gameplay_cursor_image(std::move(asset), hotspot_x, hotspot_y);
}

core::Result<void, core::Diagnostics> RuntimeSession::clear_gameplay_cursor()
{
    return m_presentation.clear_gameplay_cursor();
}
core::Result<void, core::Diagnostics> RuntimeSession::request_motion(MotionRequest request)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto reject = [this](std::string message) {
        return Result::failure(
            core::Diagnostics{diagnostic("runtime.motion_request_invalid", std::move(message))});
    };
    if (!m_current_publication || m_kernel->pending_presentation_operation() ||
        m_pending_presentation)
        return reject("Motion requires a published occurrence and no pending presentation request");
    const auto& snapshot = m_current_publication->presentation;
    const core::StageInteractableBinding* selected = nullptr;
    bool visible = false;
    if (snapshot.stages) {
        for (const auto& stage : snapshot.stages->stages) {
            if (!core::stage_has_visible_viewport(stage))
                continue;
            for (const auto& node : stage.nodes) {
                const auto binding = snapshot.stages->semantic_bindings.find(node.key);
                if (binding == snapshot.stages->semantic_bindings.end())
                    continue;
                const auto* entry = std::get_if<core::StageInteractableBinding>(&binding->second);
                if (!entry || entry->interactable != request.interactable)
                    continue;
                if (selected)
                    return reject("Motion requires one unambiguous Interactable occurrence");
                selected = entry;
                visible = core::stage_node_visible(stage, node);
            }
        }
    }
    if (!selected || !visible || !selected->placement)
        return reject("Motion requires a visible placed Interactable occurrence");
    core::InteractableMotionOperationTarget target{request.interactable, *selected->placement};
    if (selected->occurrence)
        target.occurrence = std::visit(
            [](const auto& value) -> core::InteractableMotionOperationOccurrence {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::RoomInteractableEntryId>)
                    return value;
                else
                    return core::DynamicInteractableMotionOccurrence{value.interactable};
            },
            *selected->occurrence);
    const auto* visual =
        snapshot.stages ? core::mounted_motion_visual(*snapshot.stages, target) : nullptr;
    const auto* animation = visual ? m_project.find_animation(visual->animation) : nullptr;
    if (!animation || request.playback.repeat != core::MotionRepeat::Once ||
        request.playback.loop_range)
        return reject("Finite motion requires an Animation and once-only playback");
    const auto motion = std::ranges::find_if(
        animation->motions, [&](const auto& candidate) { return candidate.id == request.motion; });
    if (motion == animation->motions.end())
        return reject("The requested Animation motion does not exist");
    const auto prepared_duration =
        m_motion_duration_lookup
            ? m_motion_duration_lookup(visual->animation, request.motion, m_runtime_locale)
            : std::nullopt;
    auto operation_duration = core::deferred_video_duration;
    if (prepared_duration != core::deferred_video_duration_ms) {
        const auto initial = core::compiled::motion_initial_time(
            motion->video
                ? core::compiled::localized_video_motion(m_project, *motion, m_runtime_locale)
                : *motion,
            request.playback, prepared_duration);
        const auto endpoint = core::compiled::motion_duration_ms(*motion, prepared_duration);
        if (!initial || !endpoint || *initial >= *endpoint)
            return reject("Invalid finite motion policy, marker, or unresolved endpoint");
        const long double duration =
            std::ceil(static_cast<long double>(*endpoint - *initial) / request.playback.rate);
        if (!(duration > 0 && duration < std::ldexp(1.0L, 63)))
            return reject("Finite motion requires a representable positive endpoint duration");
        operation_duration = std::chrono::milliseconds{static_cast<std::int64_t>(duration)};
    }
    const auto* script =
        request.await_completion ? active_blocker<core::ScriptFlowBlocker>(*m_kernel) : nullptr;
    if (request.await_completion && !script)
        return reject("Awaited motion requires an active yield-capable Lua invocation");
    if (request.transition_target) {
        if (request.transition_target->target !=
            core::MotionSelectionTarget{core::InteractableMotionTarget{request.interactable}})
            return reject("Transition target must select the exact requested Interactable");
        auto candidate = m_kernel->state();
        auto changed = candidate.upsert_motion_selection(m_project, *request.transition_target);
        if (!changed)
            return changed;
    }
    std::optional<core::PresentationFlowCompletion> completion;
    if (script) {
        auto handle = m_kernel->flow().allocate_presentation_completion_handle();
        if (!handle)
            return Result::failure(handle.error());
        completion = core::PresentationFlowCompletion{script->owner, *handle.value_if()};
    }
    const auto source = m_kernel->state();
    std::optional<core::RoomPresentationResolution> source_room;
    if (m_kernel->room_presentation())
        source_room = *m_kernel->room_presentation();
    // Lua may request this motion while the Scene executor holds a borrowed
    // frame and ScriptFlowBlocker. Replacing SessionState here invalidates
    // those borrows and rewinds the freshly allocated completion handle.
    // Apply the already validated selection without replacing the Flow stack.
    if (request.transition_target) {
        auto changed =
            m_kernel->state().upsert_motion_selection(m_project, *request.transition_target);
        if (!changed)
            return changed;
    }
    m_kernel->stage_pending_presentation(
        PendingMotionOperation{target, request.motion,
                               request.transition_target
                                   ? std::optional{request.transition_target->motion}
                                   : std::nullopt,
                               request.playback, operation_duration, request.skippable, completion,
                               script ? std::optional{script->handle} : std::nullopt},
        source, std::move(source_room));
    record_structural_mutation();
    return Result::success();
}

core::Result<PlayVideoStarted, core::Diagnostics>
RuntimeSession::request_play_video(PlayVideoRequest request)
{
    using Result = core::Result<PlayVideoStarted, core::Diagnostics>;
    const auto reject = [this](std::string code, std::string message) {
        return Result::failure(core::Diagnostics{diagnostic(std::move(code), std::move(message))});
    };
    if (m_kernel->pending_presentation_operation() || m_pending_presentation)
        return reject("runtime.play_video_pending",
                      "Another presentation operation is already pending");
    const auto* asset = m_project.find_asset(request.video);
    if (!asset || asset->kind != core::compiled::AssetKind::Video)
        return reject("runtime.invalid_video_asset",
                      "Play Video requires an existing Video Asset ID");
    if (!std::isfinite(request.volume) || request.volume < 0.0 || request.volume > 1.0)
        return reject("runtime.invalid_cinematic_volume",
                      "Cinematic volume must be between 0 and 1");
    if (request.audio_source == core::compiled::CinematicAudioSource::External) {
        if (!request.audio_asset)
            return reject("runtime.missing_cinematic_audio_asset",
                          "External cinematic audio requires an Audio Asset ID");
        const auto* audio = m_project.find_asset(*request.audio_asset);
        if (!audio || audio->kind != core::compiled::AssetKind::Audio)
            return reject("runtime.invalid_audio_asset",
                          "External cinematic audio requires an existing Audio Asset ID");
    } else if (request.audio_asset) {
        return reject("runtime.unexpected_cinematic_audio_asset",
                      "Embedded cinematic audio cannot configure an external Audio Asset");
    }
    std::optional<std::uint64_t> duration_ms;
    if (m_video_duration_lookup) {
        duration_ms = m_video_duration_lookup(request.video, m_runtime_locale);
        if (!duration_ms || *duration_ms == 0)
            return reject("presentation.cinematic_playback_failed",
                          "Prepared cinematic video '" + request.video.text() +
                              "' is unavailable or has zero duration");
    } else {
        duration_ms = 1000;
    }
    const auto* script =
        request.await_completion ? active_blocker<core::ScriptFlowBlocker>(*m_kernel) : nullptr;
    if (request.await_completion && !script)
        return reject("runtime.play_video_wait_unavailable",
                      "Awaited Play Video requires an active yield-capable Lua invocation");
    std::optional<core::PresentationFlowCompletion> completion;
    if (script) {
        auto handle = m_kernel->flow().allocate_presentation_completion_handle();
        if (!handle)
            return Result::failure(handle.error());
        completion = core::PresentationFlowCompletion{script->owner, *handle.value_if()};
    }
    const auto source = m_kernel->state();
    std::optional<core::RoomPresentationResolution> source_room;
    if (m_kernel->room_presentation())
        source_room = *m_kernel->room_presentation();
    m_last_play_video_outcome.reset();
    const bool previously_viewed =
        m_profile.state().seen().contains(core::SeenVideoAsset{request.video});
    const bool skippable = core::cinematic_skip_permitted(
        request.presentation.skip_policy, request.presentation.allow_player_controls,
        previously_viewed);
    const auto operation_id = allocate_presentation_operation_id();
    auto identity = std::make_shared<PlaybackIdentity>();
    if (!request.await_completion) {
        std::vector<StagePlaybackMarker> markers;
        for (const auto& marker : m_project.resolve_video_markers(request.video, m_runtime_locale))
            markers.push_back({marker.id, static_cast<double>(marker.time_ms)});
        StageMotionPosition initial_pos{
            .time_ms = 0.0,
            .frame_index = 0,
            .frame_count = 0,
            .paused = false,
            .duration_ms = static_cast<double>(*duration_ms),
            .speed = 1.0,
            .loop = false,
            .stopped = false,
            .completed = false,
            .identity = identity,
            .range = std::nullopt,
            .loop_count = 0,
            .markers = std::move(markers),
            .loop_start_ms = 0.0,
            .loop_end_ms = static_cast<double>(*duration_ms),
        };
        m_staged_cinematic = StagedCinematicState{
            .operation = operation_id,
            .owner = request.owner,
            .video = request.video,
            .position = std::move(initial_pos),
            .volume = static_cast<float>(request.volume),
            .muted = request.muted,
            .controls = {},
        };
    }
    m_kernel->stage_pending_presentation(
        PendingPlayVideoOperation{
            std::move(request.owner),
            std::move(request.video),
            std::chrono::milliseconds{static_cast<std::int64_t>(*duration_ms)},
            request.audio_source,
            std::move(request.audio_asset),
            request.volume,
            request.muted,
            request.background_audio_mix,
            request.presentation,
            completion,
            script ? std::optional{script->handle} : std::nullopt,
            skippable,
            operation_id,
            identity,
            {}},
        source, std::move(source_room));
    record_structural_mutation();
    return Result::success(PlayVideoStarted{operation_id, std::move(identity)});
}

core::Result<void, core::Diagnostics>
RuntimeSession::request_cinematic_control(CinematicControlCommand command)
{
    if (command.kind == CinematicControlKind::SetVolume &&
        (!std::isfinite(command.volume) || command.volume < 0.0F || command.volume > 1.0F)) {
        return core::Result<void, core::Diagnostics>::failure({diagnostic(
            "runtime.invalid_cinematic_volume", "Cinematic volume must be between 0 and 1")});
    }
    m_pending_cinematic_controls.push_back(std::move(command));
    return core::Result<void, core::Diagnostics>::success();
}

std::vector<CinematicControlCommand> RuntimeSession::take_cinematic_controls()
{
    return std::exchange(m_pending_cinematic_controls, {});
}

std::optional<PlayVideoOutcome> RuntimeSession::take_last_play_video_outcome()
{
    return std::exchange(m_last_play_video_outcome, std::nullopt);
}

std::optional<PlayVideoOutcome> RuntimeSession::take_last_playback_wait_outcome()
{
    return std::exchange(m_last_playback_wait_outcome, std::nullopt);
}

namespace {

bool playback_wait_satisfied(const StageMotionPosition& pos, const PlaybackWaitSpec& spec,
                             double target_time_ms, std::uint64_t start_loop_count) noexcept
{
    switch (spec.kind) {
    case PlaybackWaitKind::Completion:
        return pos.completed || (!pos.loop && pos.time_ms >= pos.duration_ms);
    case PlaybackWaitKind::Loop:
        return pos.loop_count > start_loop_count;
    case PlaybackWaitKind::Position:
    case PlaybackWaitKind::Marker:
        return pos.time_ms >= target_time_ms || (pos.loop && pos.loop_count > start_loop_count);
    }
    return false;
}

core::Result<std::pair<double, double>, core::Diagnostics>
validate_wait_against_position(const StageMotionPosition& pos, const PlaybackWaitSpec& wait,
                               const StageMotionControl* pending_control = nullptr)
{
    using Result = core::Result<std::pair<double, double>, core::Diagnostics>;
    auto fail = [](std::string code, std::string message) {
        return Result::failure(
            {core::Diagnostic{.code = std::move(code), .message = std::move(message)}});
    };
    bool effective_loop = pos.loop;
    bool effective_stopped = pos.stopped;
    double effective_duration = pos.duration_ms;
    std::uint32_t base_start = pos.range ? pos.range->start_ms : 0;
    std::uint32_t new_start = base_start;
    std::optional<StageMotionRange> new_range;

    if (pending_control) {
        if (std::holds_alternative<StageMotionStop>(*pending_control) ||
            std::holds_alternative<StageMotionPause>(*pending_control) ||
            std::holds_alternative<StageMotionCancelWaits>(*pending_control)) {
            return fail("playback.wait_invalid_combination",
                        "Playback wait cannot be combined with stop, pause, or cancel-waits.");
        }
        if (std::holds_alternative<StageMotionPlay>(*pending_control) ||
            std::holds_alternative<StageMotionResume>(*pending_control) ||
            std::holds_alternative<StageMotionRestart>(*pending_control) ||
            std::holds_alternative<StageMotionSeekTime>(*pending_control) ||
            std::holds_alternative<StageMotionSeekFrame>(*pending_control) ||
            std::holds_alternative<StageMotionSeekMarker>(*pending_control)) {
            effective_stopped = false;
        }
        if (const auto* loop = std::get_if<StageMotionLoop>(pending_control))
            effective_loop = loop->loop;
        if (const auto* range = std::get_if<StageMotionRange>(pending_control)) {
            if (range->start_ms >= range->end_ms)
                return fail("playback.invalid", "Invalid playback range.");
            effective_duration = static_cast<double>(range->end_ms - range->start_ms);
            new_start = range->start_ms;
            new_range = *range;
        }
    }

    if (effective_stopped) {
        return fail("playback.wait_unreachable",
                    "Cannot wait on stopped playback; play or restart it first.");
    }
    switch (wait.kind) {
    case PlaybackWaitKind::Completion:
        if (effective_loop)
            return fail("playback.wait_invalid_looping",
                        "Wait for Completion requires non-looping playback.");
        return Result::success(
            {effective_duration, static_cast<double>(new_start) + effective_duration});
    case PlaybackWaitKind::Loop:
        if (!effective_loop)
            return fail("playback.wait_invalid_non_looping",
                        "Wait for Loop requires looping playback.");
        return Result::success({0.0, 0.0});
    case PlaybackWaitKind::Position:
        if (!std::isfinite(wait.time_ms) || wait.time_ms < 0.0 ||
            wait.time_ms > effective_duration) {
            return fail("playback.wait_unreachable",
                        "Wait for Position is outside the active clip duration.");
        }
        return Result::success({wait.time_ms, static_cast<double>(new_start) + wait.time_ms});
    case PlaybackWaitKind::Marker: {
        const auto marker_ms = pos.marker_time(wait.marker);
        if (!marker_ms) {
            return fail("playback.wait_unreachable", "Playback marker '" + wait.marker +
                                                         "' is missing or outside the clip range.");
        }
        const double base_marker = static_cast<double>(base_start) + *marker_ms;
        if (new_range) {
            if (base_marker < static_cast<double>(new_range->start_ms) ||
                base_marker > static_cast<double>(new_range->end_ms)) {
                return fail("playback.wait_unreachable",
                            "Playback marker '" + wait.marker +
                                "' is outside the selected clip range.");
            }
            return Result::success(
                {base_marker - static_cast<double>(new_range->start_ms), base_marker});
        }
        if (*marker_ms < 0.0 || *marker_ms > effective_duration) {
            return fail("playback.wait_unreachable",
                        "Playback marker '" + wait.marker + "' is outside the active clip range.");
        }
        return Result::success({*marker_ms, base_marker});
    }
    }
    return fail("playback.wait_invalid", "Invalid playback wait.");
}

} // namespace

bool RuntimeSession::flow_owner_alive(const core::FlowFrameId& owner) const noexcept
{
    if (!m_kernel)
        return false;
    const auto matches = [&](const core::FlowFrame& frame) {
        return core::flow_frame_id(frame) == owner;
    };
    if (std::ranges::any_of(m_kernel->state().flow_stack(), matches))
        return true;
    for (const auto& detached : m_kernel->state().detached_flow_executions()) {
        if (std::ranges::any_of(detached.context.flow_stack, matches))
            return true;
    }
    return false;
}

namespace {

constexpr std::uint64_t kMaxReplayedLoopIterations = 64;
constexpr std::size_t kMaxPlaybackCallbackDepth = 16;

std::string_view presentation_owner_label(const core::PresentationOwner& owner) noexcept
{
    return std::visit(
        [](const auto& value) -> std::string_view {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::ScenePresentationOwner>)
                return "scene";
            else if constexpr (std::is_same_v<T, core::DialoguePresentationOwner>)
                return "dialogue";
            else if constexpr (std::is_same_v<T, core::CurrentRoomPresentationOwner>)
                return "current-room";
            else if constexpr (std::is_same_v<T, core::RoomPresentationOwner>)
                return "room";
            else if constexpr (std::is_same_v<T, core::SessionPresentationOwner>)
                return "session";
            else if constexpr (std::is_same_v<T, core::ContinuousStagePresentationOwner>)
                return "continuous-stage";
            else
                return "shell";
        },
        owner);
}

std::string playback_state_label(const StageMotionPosition& pos)
{
    if (pos.stopped)
        return "stopped";
    if (pos.paused)
        return "paused";
    if (pos.completed)
        return "completed";
    return "playing";
}

PlaybackEventPayload make_playback_event(const StageMotionPosition& pos, PlaybackEventKind kind,
                                         double position_ms, std::uint64_t loop_count,
                                         std::string state,
                                         std::optional<std::string> marker = std::nullopt,
                                         std::optional<std::string> error = std::nullopt)
{
    PlaybackEventPayload payload;
    payload.kind = kind;
    payload.position_ms = position_ms;
    payload.duration_ms = pos.duration_ms;
    payload.speed = pos.speed;
    payload.loop = pos.loop;
    payload.loop_count = loop_count;
    payload.state = std::move(state);
    payload.marker = std::move(marker);
    payload.error = std::move(error);
    if (pos.frame_count > 0) {
        payload.frame = pos.frame_index;
        payload.frame_count = pos.frame_count;
    }
    return payload;
}

std::vector<StagePlaybackMarker> sorted_markers(const StageMotionPosition& pos)
{
    std::vector<StagePlaybackMarker> result = pos.markers;
    std::ranges::sort(result, [](const StagePlaybackMarker& a, const StagePlaybackMarker& b) {
        if (a.time_ms != b.time_ms)
            return a.time_ms < b.time_ms;
        return a.id < b.id;
    });
    return result;
}

void emit_markers_in_interval(std::vector<PlaybackEventPayload>& out,
                              const StageMotionPosition& pos,
                              const std::vector<StagePlaybackMarker>& markers, double start_ms,
                              double end_ms, bool include_start, std::uint64_t loop_count)
{
    for (const auto& marker : markers) {
        const bool after_start =
            include_start ? (marker.time_ms >= start_ms) : (marker.time_ms > start_ms);
        if (after_start && marker.time_ms <= end_ms) {
            out.push_back(make_playback_event(pos, PlaybackEventKind::Marker, marker.time_ms,
                                              loop_count, "playing", marker.id));
        }
    }
}

std::vector<PlaybackEventPayload> collect_progression_events(const StageMotionPosition& prev,
                                                             const StageMotionPosition& curr)
{
    std::vector<PlaybackEventPayload> events;
    const auto markers = sorted_markers(curr);
    const bool was_playing = !prev.paused && !prev.stopped && !prev.completed;

    if (curr.loop && curr.loop_count > prev.loop_count) {
        double loop_start = curr.loop_start_ms;
        double loop_end = curr.loop_end_ms.value_or(curr.duration_ms);
        if (loop_end <= loop_start) {
            loop_start = 0.0;
            loop_end = curr.duration_ms;
        }
        if (prev.time_ms < loop_end) {
            emit_markers_in_interval(events, curr, markers, prev.time_ms, loop_end, false,
                                     prev.loop_count);
        }
        events.push_back(make_playback_event(curr, PlaybackEventKind::Loop, loop_end,
                                             prev.loop_count + 1, "playing"));

        const std::uint64_t wraps = curr.loop_count - prev.loop_count;
        if (wraps > 1) {
            const std::uint64_t first_iter = wraps > kMaxReplayedLoopIterations
                                                 ? (curr.loop_count - kMaxReplayedLoopIterations)
                                                 : (prev.loop_count + 1);
            for (std::uint64_t iter = first_iter; iter < curr.loop_count; ++iter) {
                emit_markers_in_interval(events, curr, markers, loop_start, loop_end, true, iter);
                events.push_back(make_playback_event(curr, PlaybackEventKind::Loop, loop_end,
                                                     iter + 1, "playing"));
            }
        }

        if (curr.time_ms >= loop_start) {
            emit_markers_in_interval(events, curr, markers, loop_start, curr.time_ms, true,
                                     curr.loop_count);
        }
    } else if (was_playing && curr.time_ms > prev.time_ms) {
        emit_markers_in_interval(events, curr, markers, prev.time_ms, curr.time_ms, false,
                                 curr.loop_count);
    }

    if (!prev.completed && curr.completed && !curr.loop) {
        events.push_back(make_playback_event(curr, PlaybackEventKind::Complete, curr.duration_ms,
                                             curr.loop_count, "completed"));
    } else if (!prev.stopped && curr.stopped) {
        events.push_back(
            make_playback_event(curr, PlaybackEventKind::Stop, 0.0, curr.loop_count, "stopped"));
    } else if (!prev.paused && curr.paused && !curr.stopped && !curr.completed) {
        events.push_back(make_playback_event(curr, PlaybackEventKind::Pause, curr.time_ms,
                                             curr.loop_count, "paused"));
    } else if (prev.paused && !curr.paused && !curr.stopped && !curr.completed) {
        events.push_back(make_playback_event(curr, PlaybackEventKind::Resume, curr.time_ms,
                                             curr.loop_count, "playing"));
    }

    return events;
}

} // namespace

bool RuntimeSession::presentation_owner_alive(const core::PresentationOwner& owner) const noexcept
{
    if (!m_kernel)
        return false;
    if (const auto* scene = std::get_if<core::ScenePresentationOwner>(&owner))
        return flow_owner_alive(scene->invocation);
    if (const auto* dialogue = std::get_if<core::DialoguePresentationOwner>(&owner))
        return flow_owner_alive(dialogue->invocation);
    return m_kernel->state().presentation_owner_is_active(owner);
}

void RuntimeSession::clear_playback_subscriptions() noexcept
{
    for (const auto& sub : m_playback_subscriptions)
        m_scripts.disconnect_playback_callback(sub.id);
    m_playback_subscriptions.clear();
    m_playback_trackers.clear();
    m_staged_cinematic.reset();
}

void RuntimeSession::prune_playback_subscriptions() noexcept
{
    if (m_playback_subscriptions.empty() && m_playback_trackers.empty())
        return;
    std::erase_if(m_playback_subscriptions, [&](const PlaybackSubscription& sub) {
        if (!presentation_owner_alive(sub.owner) || sub.identity.expired()) {
            m_scripts.disconnect_playback_callback(sub.id);
            return true;
        }
        return false;
    });
    std::erase_if(m_playback_trackers, [&](const PlaybackInstanceTracker& tracker) {
        if (tracker.identity.expired())
            return true;
        return std::ranges::none_of(m_playback_subscriptions, [&](const PlaybackSubscription& sub) {
            return sub.identity_ptr == tracker.identity_ptr;
        });
    });
}

void RuntimeSession::dispatch_playback_events(const PlaybackIdentity* identity,
                                              std::vector<PlaybackEventPayload> events,
                                              core::Diagnostics& diagnostics)
{
    if (!identity || events.empty() || m_playback_subscriptions.empty() || !m_kernel)
        return;
    if (m_playback_callback_depth >= kMaxPlaybackCallbackDepth) {
        auto diag = diagnostic("playback.callback_recursion_limit",
                               "Playback callback recursion depth limit exceeded.");
        diag.severity = core::ErrorSeverity::Warning;
        diagnostics.push_back(std::move(diag));
        return;
    }

    struct Delivery {
        std::uint64_t subscription_id = 0;
        PlaybackEventPayload payload;
    };
    std::vector<Delivery> deliveries;
    for (const auto& event : events) {
        for (const auto& sub : m_playback_subscriptions) {
            if (sub.identity_ptr != identity || sub.event != event.kind)
                continue;
            if (event.kind == PlaybackEventKind::Marker && sub.marker_filter &&
                (!event.marker || *event.marker != *sub.marker_filter))
                continue;
            if (!presentation_owner_alive(sub.owner))
                continue;
            auto payload = event;
            payload.subscription_id = sub.id;
            payload.owner = sub.owner_label;
            deliveries.push_back({sub.id, std::move(payload)});
        }
    }
    if (deliveries.empty())
        return;

    ++m_playback_callback_depth;
    struct DepthGuard {
        std::size_t& depth;
        ~DepthGuard() { --depth; }
    } depth_guard{m_playback_callback_depth};

    RuntimeCapabilityIssuer issuer(m_kernel->gateway(), m_kernel->gateway().generation());
    auto capabilities = issuer.issue(RuntimeCapabilityProfile::GameplayScript);
    if (!capabilities)
        return;

    for (auto& delivery : deliveries) {
        const auto still_live =
            std::ranges::find_if(m_playback_subscriptions, [&](const PlaybackSubscription& sub) {
                return sub.id == delivery.subscription_id;
            });
        if (still_live == m_playback_subscriptions.end() || still_live->identity.expired() ||
            !presentation_owner_alive(still_live->owner)) {
            continue;
        }
        auto invoked = m_scripts.invoke_playback_callback(delivery.payload, *capabilities);
        if (!invoked) {
            auto diag = diagnostic("playback.callback_failed",
                                   "Playback callback failed: " + invoked.error().message);
            diag.severity = core::ErrorSeverity::Warning;
            diagnostics.push_back(std::move(diag));
        }
    }
}

core::Result<StageMotionPosition, core::Diagnostics>
RuntimeSession::query_playback_target(const PlaybackTarget& target,
                                      const PlaybackIdentity* expected)
{
    if (const auto* stage = std::get_if<StagePlaybackTarget>(&target))
        return m_presentation.stage_playback(stage->key, stage->occurrence, expected, nullptr);
    const auto& cinematic = std::get<CinematicPlaybackTarget>(target);
    if (m_staged_cinematic && m_staged_cinematic->operation == cinematic.operation) {
        if (expected && expected != m_staged_cinematic->position.identity.get()) {
            return core::Result<StageMotionPosition, core::Diagnostics>::failure(
                {diagnostic("playback.stale", "Cinematic playback handle is stale.")});
        }
        return core::Result<StageMotionPosition, core::Diagnostics>::success(
            m_staged_cinematic->position);
    }
    auto status = m_presentation.cinematic_playback(
        core::CinematicPlaybackFilter{.operation = cinematic.operation}, expected, nullptr);
    if (!status)
        return core::Result<StageMotionPosition, core::Diagnostics>::failure(
            std::move(status).error());
    return core::Result<StageMotionPosition, core::Diagnostics>::success(
        std::move(status.value().position));
}

bool RuntimeSession::has_blocking_cinematic_completion_wait(
    core::PresentationOperationId operation) const noexcept
{
    return m_pending_presentation && !m_pending_presentation->wait_detached &&
           m_pending_presentation->cinematic_video.has_value() &&
           m_pending_presentation->operation == operation;
}

void RuntimeSession::detach_blocking_cinematic_wait(core::PresentationOperationId operation,
                                                    PlaybackWaitOutcomeKind outcome)
{
    if (!has_blocking_cinematic_completion_wait(operation))
        return;
    m_pending_presentation->wait_detached = true;
    m_presentation.detach_operation_completion(operation);
    queue_input(core::RuntimeInputMessage{
        core::CancelPresentationInput{operation, m_pending_presentation->owner,
                                      m_pending_presentation->completion, std::nullopt, outcome}});
}

void RuntimeSession::finalize_cinematic_operation_waits_and_subs(
    core::PresentationOperationId operation, PlaybackWaitOutcomeKind outcome,
    std::optional<core::Diagnostic> failure, core::Diagnostics& diagnostics)
{
    std::vector<const PlaybackIdentity*> matched_identities;
    const auto remember = [&](const PlaybackIdentity* ptr) {
        if (ptr && std::ranges::find(matched_identities, ptr) == matched_identities.end())
            matched_identities.push_back(ptr);
    };
    for (const auto& wait : m_active_playback_waits) {
        if (const auto* cin = std::get_if<CinematicPlaybackTarget>(&wait.target);
            cin && cin->operation == operation)
            remember(wait.identity_ptr);
    }
    for (const auto& tracker : m_playback_trackers) {
        if (const auto* cin = std::get_if<CinematicPlaybackTarget>(&tracker.target);
            cin && cin->operation == operation)
            remember(tracker.identity_ptr);
    }
    for (const auto& sub : m_playback_subscriptions) {
        if (const auto* cin = std::get_if<CinematicPlaybackTarget>(&sub.target);
            cin && cin->operation == operation)
            remember(sub.identity_ptr);
    }

    for (const PlaybackIdentity* id_ptr : matched_identities) {
        if (const auto tracker = std::ranges::find_if(
                m_playback_trackers,
                [&](const PlaybackInstanceTracker& t) { return t.identity_ptr == id_ptr; });
            tracker != m_playback_trackers.end()) {
            if (outcome == PlaybackWaitOutcomeKind::Completed) {
                auto final_pos = tracker->last_pos;
                final_pos.time_ms = final_pos.duration_ms;
                final_pos.completed = true;
                final_pos.paused = false;
                final_pos.stopped = false;
                auto events = collect_progression_events(tracker->last_pos, final_pos);
                if (!events.empty())
                    dispatch_playback_events(id_ptr, std::move(events), diagnostics);
            } else if (outcome == PlaybackWaitOutcomeKind::Failed && !tracker->failed) {
                tracker->failed = true;
                const std::string message =
                    failure ? failure->message : std::string("Cinematic video playback failed.");
                auto payload = make_playback_event(
                    tracker->last_pos, PlaybackEventKind::Fail, tracker->last_pos.time_ms,
                    tracker->last_pos.loop_count, "failed", std::nullopt, message);
                dispatch_playback_events(id_ptr, {std::move(payload)}, diagnostics);
            }
        }
        resolve_playback_waits_for_identity(id_ptr, outcome, failure, diagnostics);
        std::erase_if(m_playback_subscriptions, [&](const PlaybackSubscription& sub) {
            if (sub.identity_ptr == id_ptr) {
                m_scripts.disconnect_playback_callback(sub.id);
                return true;
            }
            return false;
        });
        std::erase_if(m_playback_trackers, [&](const PlaybackInstanceTracker& tracker) {
            return tracker.identity_ptr == id_ptr;
        });
    }
}

void RuntimeSession::poll_cinematic_terminals(core::Diagnostics& diagnostics)
{
    auto terminals = m_presentation.take_cinematic_terminals();
    for (auto& terminal : terminals) {
        const auto* id_ptr = terminal.identity.get();
        if (!id_ptr)
            continue;
        if (const auto tracker = std::ranges::find_if(
                m_playback_trackers,
                [&](const PlaybackInstanceTracker& t) { return t.identity_ptr == id_ptr; });
            tracker != m_playback_trackers.end()) {
            const auto prev = tracker->last_pos;
            tracker->last_pos = terminal.final_position;
            if (terminal.outcome == PlaybackWaitOutcomeKind::Completed) {
                auto events = collect_progression_events(prev, terminal.final_position);
                if (!events.empty())
                    dispatch_playback_events(id_ptr, std::move(events), diagnostics);
            } else if (terminal.outcome == PlaybackWaitOutcomeKind::Failed && !tracker->failed) {
                tracker->failed = true;
                const std::string message = terminal.failure
                                                ? terminal.failure->message
                                                : std::string("Cinematic video playback failed.");
                auto payload = make_playback_event(terminal.final_position, PlaybackEventKind::Fail,
                                                   terminal.final_position.time_ms,
                                                   terminal.final_position.loop_count, "failed",
                                                   std::nullopt, message);
                dispatch_playback_events(id_ptr, {std::move(payload)}, diagnostics);
            }
        }
        resolve_playback_waits_for_identity(id_ptr, terminal.outcome, terminal.failure,
                                            diagnostics);
        std::erase_if(m_playback_subscriptions, [&](const PlaybackSubscription& sub) {
            if (sub.identity_ptr == id_ptr) {
                m_scripts.disconnect_playback_callback(sub.id);
                return true;
            }
            return false;
        });
        std::erase_if(m_playback_trackers, [&](const PlaybackInstanceTracker& tracker) {
            return tracker.identity_ptr == id_ptr;
        });
    }
}

void RuntimeSession::poll_playback_subscriptions(core::Diagnostics& diagnostics)
{
    poll_cinematic_terminals(diagnostics);
    prune_playback_subscriptions();
    if (m_playback_trackers.empty())
        return;

    // Copy keys because callbacks may subscribe, unsubscribe, or mutate playback state.
    std::vector<const PlaybackIdentity*> identities;
    identities.reserve(m_playback_trackers.size());
    for (const auto& tracker : m_playback_trackers)
        identities.push_back(tracker.identity_ptr);

    for (const PlaybackIdentity* identity_ptr : identities) {
        const auto found =
            std::ranges::find_if(m_playback_trackers, [&](const PlaybackInstanceTracker& t) {
                return t.identity_ptr == identity_ptr;
            });
        if (found == m_playback_trackers.end())
            continue;
        if (found->identity.expired()) {
            std::erase_if(m_playback_subscriptions, [&](const PlaybackSubscription& sub) {
                if (sub.identity_ptr == identity_ptr) {
                    m_scripts.disconnect_playback_callback(sub.id);
                    return true;
                }
                return false;
            });
            m_playback_trackers.erase(found);
            continue;
        }

        const auto target = found->target;
        auto queried = query_playback_target(target, identity_ptr);
        if (!queried) {
            const auto code =
                queried.error().empty() ? std::string{} : queried.error().front().code;
            if (code == "playback.unpublished")
                continue;
            if (code == "playback.stale" || code == "playback.unavailable") {
                std::erase_if(m_playback_subscriptions, [&](const PlaybackSubscription& sub) {
                    if (sub.identity_ptr == identity_ptr) {
                        m_scripts.disconnect_playback_callback(sub.id);
                        return true;
                    }
                    return false;
                });
                m_playback_trackers.erase(found);
                continue;
            }
            if (!found->failed) {
                found->failed = true;
                const std::string message = queried.error().empty()
                                                ? std::string("Playback failed.")
                                                : queried.error().front().message;
                auto payload = make_playback_event(
                    found->last_pos, PlaybackEventKind::Fail, found->last_pos.time_ms,
                    found->last_pos.loop_count, "failed", std::nullopt, message);
                dispatch_playback_events(identity_ptr, {std::move(payload)}, diagnostics);
            }
            continue;
        }

        const auto& pos = queried.value();
        const auto prev = found->last_pos;
        found->last_pos = pos;
        found->failed = false;
        auto events = collect_progression_events(prev, pos);
        if (!events.empty())
            dispatch_playback_events(identity_ptr, std::move(events), diagnostics);
    }

    prune_playback_subscriptions();
}

core::Result<std::uint64_t, core::Diagnostics> RuntimeSession::subscribe_stage_playback(
    const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
    const PlaybackIdentity* expected, const core::PresentationOwner& subscription_owner,
    PlaybackEventKind event, std::optional<std::string> marker_filter)
{
    using Result = core::Result<std::uint64_t, core::Diagnostics>;
    if (!presentation_owner_alive(subscription_owner)) {
        return Result::failure({diagnostic("runtime.invalid_presentation_owner",
                                           "Playback subscription owner is inactive.")});
    }
    if (marker_filter) {
        if (event != PlaybackEventKind::Marker || marker_filter->empty()) {
            return Result::failure({diagnostic(
                "playback.invalid_subscription",
                "A non-empty marker filter is only valid for 'marker' subscriptions.")});
        }
    }
    auto queried = m_presentation.stage_playback(key, occurrence, expected, nullptr);
    if (!queried)
        return Result::failure(std::move(queried).error());
    const auto& pos = queried.value();
    if (!pos.identity) {
        return Result::failure(
            {diagnostic("playback.stale", "Stage playback identity is unavailable.")});
    }
    const auto* id_ptr = pos.identity.get();
    const PlaybackTarget target = StagePlaybackTarget{key, occurrence};
    const auto existing =
        std::ranges::find_if(m_playback_trackers, [&](const PlaybackInstanceTracker& t) {
            return t.identity_ptr == id_ptr;
        });
    if (existing == m_playback_trackers.end()) {
        m_playback_trackers.push_back(PlaybackInstanceTracker{
            .target = target,
            .identity = pos.identity,
            .identity_ptr = id_ptr,
            .last_pos = pos,
            .failed = false,
        });
    }
    const std::uint64_t id = m_next_playback_subscription_id++;
    m_playback_subscriptions.push_back(PlaybackSubscription{
        .id = id,
        .target = target,
        .identity = pos.identity,
        .identity_ptr = id_ptr,
        .event = event,
        .marker_filter = std::move(marker_filter),
        .owner = subscription_owner,
        .owner_label = std::string(presentation_owner_label(subscription_owner)),
    });
    return Result::success(id);
}

core::Result<std::uint64_t, core::Diagnostics> RuntimeSession::subscribe_cinematic_playback(
    core::PresentationOperationId operation, const PlaybackIdentity* expected,
    const core::PresentationOwner& subscription_owner, PlaybackEventKind event,
    std::optional<std::string> marker_filter)
{
    using Result = core::Result<std::uint64_t, core::Diagnostics>;
    if (!presentation_owner_alive(subscription_owner)) {
        return Result::failure({diagnostic("runtime.invalid_presentation_owner",
                                           "Playback subscription owner is inactive.")});
    }
    if (marker_filter) {
        if (event != PlaybackEventKind::Marker || marker_filter->empty()) {
            return Result::failure({diagnostic(
                "playback.invalid_subscription",
                "A non-empty marker filter is only valid for 'marker' subscriptions.")});
        }
    }
    const PlaybackTarget target = CinematicPlaybackTarget{operation};
    auto queried = query_playback_target(target, expected);
    if (!queried)
        return Result::failure(std::move(queried).error());
    const auto& pos = queried.value();
    if (!pos.identity) {
        return Result::failure(
            {diagnostic("playback.stale", "Cinematic playback identity is unavailable.")});
    }
    const auto* id_ptr = pos.identity.get();
    const auto existing =
        std::ranges::find_if(m_playback_trackers, [&](const PlaybackInstanceTracker& t) {
            return t.identity_ptr == id_ptr;
        });
    if (existing == m_playback_trackers.end()) {
        m_playback_trackers.push_back(PlaybackInstanceTracker{
            .target = target,
            .identity = pos.identity,
            .identity_ptr = id_ptr,
            .last_pos = pos,
            .failed = false,
        });
    }
    const std::uint64_t id = m_next_playback_subscription_id++;
    m_playback_subscriptions.push_back(PlaybackSubscription{
        .id = id,
        .target = target,
        .identity = pos.identity,
        .identity_ptr = id_ptr,
        .event = event,
        .marker_filter = std::move(marker_filter),
        .owner = subscription_owner,
        .owner_label = std::string(presentation_owner_label(subscription_owner)),
    });
    return Result::success(id);
}

bool RuntimeSession::unsubscribe_stage_playback(std::uint64_t subscription_id)
{
    const auto removed =
        std::erase_if(m_playback_subscriptions,
                      [&](const PlaybackSubscription& sub) { return sub.id == subscription_id; });
    if (removed == 0)
        return false;
    m_scripts.disconnect_playback_callback(subscription_id);
    prune_playback_subscriptions();
    return true;
}

void RuntimeSession::resolve_playback_wait(ActivePlaybackWait wait, PlaybackWaitOutcomeKind outcome,
                                           std::optional<core::Diagnostic> failure,
                                           core::Diagnostics& diagnostics)
{
    if (wait.script_handle) {
        if (outcome == PlaybackWaitOutcomeKind::Failed) {
            core::Diagnostic surfaced =
                failure ? std::move(*failure)
                        : diagnostic("playback.failed", "Stage playback wait failed");
            surfaced.severity = core::ErrorSeverity::Warning;
            m_last_playback_wait_outcome = PlayVideoOutcome{outcome, surfaced};
            diagnostics.push_back(std::move(surfaced));
        } else {
            m_last_playback_wait_outcome = PlayVideoOutcome{outcome, std::nullopt};
        }
        auto resumed = m_kernel->resume_script(wait.owner, *wait.script_handle);
        if (!resumed)
            core::append_diagnostics(diagnostics, as_diagnostics(resumed.error()));
        record_structural_mutation();
        return;
    }
    if (wait.scene_blocker) {
        if (outcome == PlaybackWaitOutcomeKind::Failed) {
            core::Diagnostic surfaced =
                failure ? std::move(*failure)
                        : diagnostic("playback.failed", "Stage playback wait failed");
            surfaced.severity = core::ErrorSeverity::Warning;
            diagnostics.push_back(std::move(surfaced));
        }
        auto completed =
            m_kernel->complete(wait.owner, core::AnyFlowBlockerHandle{*wait.scene_blocker});
        if (!completed)
            core::append_diagnostics(diagnostics, std::move(completed).error());
        else
            record_structural_mutation();
    }
}

void RuntimeSession::resolve_playback_waits_for_identity(const PlaybackIdentity* identity,
                                                         PlaybackWaitOutcomeKind outcome,
                                                         std::optional<core::Diagnostic> failure,
                                                         core::Diagnostics& diagnostics)
{
    if (!identity)
        return;
    std::vector<ActivePlaybackWait> matched;
    std::erase_if(m_active_playback_waits, [&](ActivePlaybackWait& wait) {
        if (wait.identity_ptr == identity) {
            matched.push_back(std::move(wait));
            return true;
        }
        return false;
    });
    for (auto& wait : matched)
        resolve_playback_wait(std::move(wait), outcome, failure, diagnostics);
}

void RuntimeSession::cancel_all_playback_waits(PlaybackWaitOutcomeKind outcome,
                                               core::Diagnostics& diagnostics)
{
    auto waits = std::exchange(m_active_playback_waits, {});
    for (auto& wait : waits)
        resolve_playback_wait(std::move(wait), outcome, std::nullopt, diagnostics);
}

bool RuntimeSession::skip_active_playback_wait(core::Diagnostics& diagnostics)
{
    const auto* blocker =
        m_kernel && m_kernel->state().blocker() ? &*m_kernel->state().blocker() : nullptr;
    if (!blocker)
        return false;
    for (auto it = m_active_playback_waits.begin(); it != m_active_playback_waits.end(); ++it) {
        bool matches = false;
        if (const auto* pres = std::get_if<core::PresentationFlowBlocker>(blocker))
            matches =
                it->scene_blocker && it->owner == pres->owner && *it->scene_blocker == pres->handle;
        else if (const auto* script = std::get_if<core::ScriptFlowBlocker>(blocker))
            matches = it->script_handle && it->owner == script->owner &&
                      *it->script_handle == script->handle;
        if (!matches)
            continue;
        if (!it->spec.skippable)
            return false;
        auto wait = std::move(*it);
        m_active_playback_waits.erase(it);
        resolve_playback_wait(std::move(wait), PlaybackWaitOutcomeKind::Skipped, std::nullopt,
                              diagnostics);
        return true;
    }
    return false;
}

void RuntimeSession::poll_playback_waits(core::Diagnostics& diagnostics)
{
    poll_cinematic_terminals(diagnostics);
    if (!m_playback_subscriptions.empty() || !m_playback_trackers.empty())
        poll_playback_subscriptions(diagnostics);
    if (m_active_playback_waits.empty())
        return;
    struct PendingResolution {
        ActivePlaybackWait wait;
        PlaybackWaitOutcomeKind outcome;
        std::optional<core::Diagnostic> failure;
    };
    std::vector<PendingResolution> resolved;
    std::vector<ActivePlaybackWait> remaining;
    remaining.reserve(m_active_playback_waits.size());
    for (auto& wait : m_active_playback_waits) {
        if (!flow_owner_alive(wait.owner)) {
            // Owning Flow expired; drop the wait without trying to resume a dead frame.
            continue;
        }
        if (wait.identity.expired()) {
            resolved.push_back({std::move(wait), PlaybackWaitOutcomeKind::Replaced, std::nullopt});
            continue;
        }
        auto queried = query_playback_target(wait.target, wait.identity_ptr);
        if (!queried) {
            const auto code =
                queried.error().empty() ? std::string{} : queried.error().front().code;
            if (code == "playback.unpublished") {
                remaining.push_back(std::move(wait));
                continue;
            }
            if (code == "playback.stale" || code == "playback.unavailable") {
                resolved.push_back(
                    {std::move(wait), PlaybackWaitOutcomeKind::Replaced, std::nullopt});
            } else {
                std::optional<core::Diagnostic> diag =
                    queried.error().empty() ? std::nullopt : std::optional{queried.error().front()};
                resolved.push_back(
                    {std::move(wait), PlaybackWaitOutcomeKind::Failed, std::move(diag)});
            }
            continue;
        }
        const auto& pos = queried.value();
        if (pos.stopped) {
            resolved.push_back({std::move(wait), PlaybackWaitOutcomeKind::Stopped, std::nullopt});
            continue;
        }
        if (playback_wait_satisfied(pos, wait.spec, wait.target_time_ms, wait.start_loop_count)) {
            resolved.push_back({std::move(wait), PlaybackWaitOutcomeKind::Completed, std::nullopt});
            continue;
        }
        remaining.push_back(std::move(wait));
    }
    m_active_playback_waits = std::move(remaining);
    for (auto& item : resolved) {
        resolve_playback_wait(std::move(item.wait), item.outcome, std::move(item.failure),
                              diagnostics);
    }
}

core::Result<StageMotionPosition, core::Diagnostics>
RuntimeSession::stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                               const PlaybackIdentity* expected, const StageMotionControl* control)
{
    using Result = core::Result<StageMotionPosition, core::Diagnostics>;
    if (control && std::holds_alternative<StageMotionCancelWaits>(*control)) {
        auto queried = m_presentation.stage_playback(key, occurrence, expected, nullptr);
        if (!queried)
            return queried;
        core::Diagnostics wait_diags;
        resolve_playback_waits_for_identity(queried.value().identity.get(),
                                            PlaybackWaitOutcomeKind::Cancelled, std::nullopt,
                                            wait_diags);
        return queried;
    }

    if (control && (std::holds_alternative<StageMotionLoop>(*control) ||
                    std::holds_alternative<StageMotionRange>(*control))) {
        auto current = m_presentation.stage_playback(key, occurrence, expected, nullptr);
        if (!current)
            return current;
        const auto* id = current.value().identity.get();
        for (const auto& wait : m_active_playback_waits) {
            if (wait.identity_ptr != id)
                continue;
            if (const auto* loop = std::get_if<StageMotionLoop>(control)) {
                if (loop->loop && wait.spec.kind == PlaybackWaitKind::Completion) {
                    return Result::failure({diagnostic(
                        "playback.wait_conflict",
                        "Cannot enable looping while a Wait for Completion is active on this "
                        "Playback Instance. Cancel waits or stop playback first.")});
                }
                if (!loop->loop && wait.spec.kind == PlaybackWaitKind::Loop) {
                    return Result::failure({diagnostic(
                        "playback.wait_conflict",
                        "Cannot disable looping while a Wait for Loop is active on this "
                        "Playback Instance. Cancel waits or stop playback first.")});
                }
            } else if (const auto* range = std::get_if<StageMotionRange>(control)) {
                const double new_duration = static_cast<double>(range->end_ms - range->start_ms);
                if (wait.spec.kind == PlaybackWaitKind::Position &&
                    wait.target_time_ms > new_duration) {
                    return Result::failure({diagnostic(
                        "playback.wait_conflict",
                        "Cannot set range that excludes an active Wait for Position. Cancel waits "
                        "or stop playback first.")});
                }
                if (wait.spec.kind == PlaybackWaitKind::Marker &&
                    (wait.base_marker_ms < static_cast<double>(range->start_ms) ||
                     wait.base_marker_ms > static_cast<double>(range->end_ms))) {
                    return Result::failure({diagnostic(
                        "playback.wait_conflict",
                        "Cannot set range that excludes an active Wait for Marker. Cancel waits "
                        "or stop playback first.")});
                }
            }
        }
    }

    auto result = m_presentation.stage_playback(key, occurrence, expected, control);
    if (!result || !control)
        return result;

    const auto& pos = result.value();
    const auto* id = pos.identity.get();
    core::Diagnostics wait_diags;

    std::vector<PlaybackEventPayload> lifecycle_events;
    if (const auto tracker = std::ranges::find_if(
            m_playback_trackers,
            [&](const PlaybackInstanceTracker& t) { return t.identity_ptr == id; });
        tracker != m_playback_trackers.end()) {
        const auto prev = tracker->last_pos;
        tracker->last_pos = pos;
        tracker->failed = false;

        if (std::holds_alternative<StageMotionPause>(*control)) {
            if (!prev.paused && pos.paused && !pos.stopped)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Pause,
                                                               pos.time_ms, pos.loop_count,
                                                               playback_state_label(pos)));
        } else if (std::holds_alternative<StageMotionResume>(*control)) {
            if (prev.paused && !pos.paused && !pos.stopped)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Resume,
                                                               pos.time_ms, pos.loop_count,
                                                               playback_state_label(pos)));
        } else if (std::holds_alternative<StageMotionPlay>(*control)) {
            if (prev.stopped || prev.completed)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Start,
                                                               pos.time_ms, pos.loop_count,
                                                               playback_state_label(pos)));
            else if (prev.paused && !pos.paused && !pos.stopped)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Resume,
                                                               pos.time_ms, pos.loop_count,
                                                               playback_state_label(pos)));
        } else if (std::holds_alternative<StageMotionRestart>(*control)) {
            lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Start,
                                                           pos.time_ms, pos.loop_count,
                                                           playback_state_label(pos)));
        } else if (std::holds_alternative<StageMotionStop>(*control)) {
            if (!prev.stopped)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Stop, 0.0,
                                                               pos.loop_count, "stopped"));
        }
        // SeekTime, SeekFrame, SeekMarker, and Range intentionally suppress crossed
        // marker and loop callbacks while updating the tracker baseline above.
    }

    if (!lifecycle_events.empty())
        dispatch_playback_events(id, std::move(lifecycle_events), wait_diags);

    if (std::holds_alternative<StageMotionStop>(*control)) {
        resolve_playback_waits_for_identity(id, PlaybackWaitOutcomeKind::Stopped, std::nullopt,
                                            wait_diags);
    } else {
        if (const auto* range = std::get_if<StageMotionRange>(control)) {
            for (auto& wait : m_active_playback_waits) {
                if (wait.identity_ptr == id && wait.spec.kind == PlaybackWaitKind::Marker)
                    wait.target_time_ms =
                        wait.base_marker_ms - static_cast<double>(range->start_ms);
            }
        }
        std::vector<ActivePlaybackWait> satisfied;
        std::erase_if(m_active_playback_waits, [&](ActivePlaybackWait& wait) {
            if (wait.identity_ptr == id &&
                playback_wait_satisfied(pos, wait.spec, wait.target_time_ms,
                                        wait.start_loop_count)) {
                satisfied.push_back(std::move(wait));
                return true;
            }
            return false;
        });
        for (auto& wait : satisfied) {
            resolve_playback_wait(std::move(wait), PlaybackWaitOutcomeKind::Completed, std::nullopt,
                                  wait_diags);
        }
    }
    return result;
}

core::Result<bool, core::Diagnostics> RuntimeSession::validate_stage_playback_wait(
    const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
    const PlaybackIdentity* expected, const StageMotionControl* control,
    const PlaybackWaitSpec& wait)
{
    auto queried = m_presentation.stage_playback(key, occurrence, expected, nullptr);
    if (!queried)
        return core::Result<bool, core::Diagnostics>::failure(std::move(queried).error());
    auto validated = validate_wait_against_position(queried.value(), wait, control);
    if (!validated)
        return core::Result<bool, core::Diagnostics>::failure(std::move(validated).error());
    return core::Result<bool, core::Diagnostics>::success(true);
}

core::Result<bool, core::Diagnostics> RuntimeSession::register_stage_playback_wait(
    const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
    const PlaybackIdentity* expected, const PlaybackWaitSpec& wait,
    std::optional<core::PresentationFlowCompletion> completion)
{
    using Result = core::Result<bool, core::Diagnostics>;
    auto queried = m_presentation.stage_playback(key, occurrence, expected, nullptr);
    if (!queried)
        return Result::failure(std::move(queried).error());
    const auto& pos = queried.value();
    auto validated = validate_wait_against_position(pos, wait, nullptr);
    if (!validated)
        return Result::failure(std::move(validated).error());
    const auto [target_ms, base_marker_ms] = validated.value();

    if (playback_wait_satisfied(pos, wait, target_ms, pos.loop_count)) {
        m_last_playback_wait_outcome =
            PlayVideoOutcome{PlaybackWaitOutcomeKind::Completed, std::nullopt};
        return Result::success(false);
    }

    if (completion) {
        m_active_playback_waits.push_back(ActivePlaybackWait{
            .target = StagePlaybackTarget{key, occurrence},
            .identity = pos.identity,
            .identity_ptr = pos.identity.get(),
            .spec = wait,
            .target_time_ms = target_ms,
            .base_marker_ms = base_marker_ms,
            .start_loop_count = pos.loop_count,
            .owner = completion->owner,
            .scene_blocker = completion->blocker,
            .script_handle = std::nullopt,
        });
        record_structural_mutation();
        return Result::success(true);
    }

    const auto* script = active_blocker<core::ScriptFlowBlocker>(*m_kernel);
    if (!script) {
        return Result::failure(
            {diagnostic("playback.wait_unavailable",
                        "Stage playback waits require an active yield-capable Lua invocation.")});
    }
    m_last_playback_wait_outcome.reset();
    m_active_playback_waits.push_back(ActivePlaybackWait{
        .target = StagePlaybackTarget{key, occurrence},
        .identity = pos.identity,
        .identity_ptr = pos.identity.get(),
        .spec = wait,
        .target_time_ms = target_ms,
        .base_marker_ms = base_marker_ms,
        .start_loop_count = pos.loop_count,
        .owner = script->owner,
        .scene_blocker = std::nullopt,
        .script_handle = script->handle,
    });
    record_structural_mutation();
    return Result::success(true);
}

core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimeSession::cinematic_playback(const core::CinematicPlaybackFilter& filter,
                                   const PlaybackIdentity* expected,
                                   const StageMotionControl* control)
{
    using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
    const auto matches_staged = [&](const StagedCinematicState& staged) -> bool {
        if (filter.operation)
            return staged.operation == *filter.operation;
        if (filter.video && staged.video != *filter.video)
            return false;
        if (filter.owner && staged.owner != *filter.owner)
            return false;
        return true;
    };
    const auto staged_status = [&](const StagedCinematicState& staged) {
        return core::CinematicPlaybackStatus{
            .operation = staged.operation,
            .position = staged.position,
            .volume = staged.volume,
            .muted = staged.muted,
            .autoplay_blocked = false,
            .master_clock = core::CinematicMasterClock::Gameplay,
        };
    };
    const auto query_current = [&]() -> Result {
        if (m_staged_cinematic && matches_staged(*m_staged_cinematic)) {
            if (expected && expected != m_staged_cinematic->position.identity.get())
                return Result::failure(
                    {diagnostic("playback.stale", "Cinematic playback handle is stale.")});
            return Result::success(staged_status(*m_staged_cinematic));
        }
        return m_presentation.cinematic_playback(filter, expected, nullptr);
    };

    if (control && std::holds_alternative<StageMotionCancelWaits>(*control)) {
        auto current = query_current();
        if (!current)
            return current;
        core::Diagnostics wait_diags;
        resolve_playback_waits_for_identity(current.value().position.identity.get(),
                                            PlaybackWaitOutcomeKind::Cancelled, std::nullopt,
                                            wait_diags);
        detach_blocking_cinematic_wait(current.value().operation,
                                       PlaybackWaitOutcomeKind::Cancelled);
        return current;
    }

    if (control && (std::holds_alternative<StageMotionLoop>(*control) ||
                    std::holds_alternative<StageMotionRange>(*control))) {
        auto current = query_current();
        if (!current)
            return current;
        const auto op_id = current.value().operation;
        const auto* id = current.value().position.identity.get();
        if (const auto* loop = std::get_if<StageMotionLoop>(control)) {
            if (loop->loop && has_blocking_cinematic_completion_wait(op_id)) {
                return Result::failure({diagnostic(
                    "playback.wait_conflict",
                    "Cannot enable looping while a Wait for Completion is active on this "
                    "Playback Instance. Cancel waits or stop playback first.")});
            }
        }
        for (const auto& wait : m_active_playback_waits) {
            if (wait.identity_ptr != id)
                continue;
            if (const auto* loop = std::get_if<StageMotionLoop>(control)) {
                if (loop->loop && wait.spec.kind == PlaybackWaitKind::Completion) {
                    return Result::failure({diagnostic(
                        "playback.wait_conflict",
                        "Cannot enable looping while a Wait for Completion is active on this "
                        "Playback Instance. Cancel waits or stop playback first.")});
                }
                if (!loop->loop && wait.spec.kind == PlaybackWaitKind::Loop) {
                    return Result::failure({diagnostic(
                        "playback.wait_conflict",
                        "Cannot disable looping while a Wait for Loop is active on this "
                        "Playback Instance. Cancel waits or stop playback first.")});
                }
            } else if (const auto* range = std::get_if<StageMotionRange>(control)) {
                const double new_duration = static_cast<double>(range->end_ms - range->start_ms);
                if (wait.spec.kind == PlaybackWaitKind::Position &&
                    wait.target_time_ms > new_duration) {
                    return Result::failure({diagnostic(
                        "playback.wait_conflict",
                        "Cannot set range that excludes an active Wait for Position. Cancel waits "
                        "or stop playback first.")});
                }
                if (wait.spec.kind == PlaybackWaitKind::Marker &&
                    (wait.base_marker_ms < static_cast<double>(range->start_ms) ||
                     wait.base_marker_ms > static_cast<double>(range->end_ms))) {
                    return Result::failure({diagnostic(
                        "playback.wait_conflict",
                        "Cannot set range that excludes an active Wait for Marker. Cancel waits "
                        "or stop playback first.")});
                }
            }
        }
    }

    Result result = [&]() -> Result {
        if (m_staged_cinematic && matches_staged(*m_staged_cinematic)) {
            if (expected && expected != m_staged_cinematic->position.identity.get())
                return Result::failure(
                    {diagnostic("playback.stale", "Cinematic playback handle is stale.")});
            if (!control)
                return Result::success(staged_status(*m_staged_cinematic));
            auto& pos = m_staged_cinematic->position;
            const auto source_duration = static_cast<double>(
                std::get<PendingPlayVideoOperation>(*m_kernel->pending_presentation_operation())
                    .duration.count());
            if (std::holds_alternative<StageMotionPlay>(*control)) {
                pos.paused = false;
                pos.stopped = false;
                if (pos.completed) {
                    pos.time_ms = 0.0;
                    pos.completed = false;
                }
            } else if (std::holds_alternative<StageMotionPause>(*control)) {
                pos.paused = true;
            } else if (std::holds_alternative<StageMotionResume>(*control)) {
                pos.paused = false;
                pos.stopped = false;
            } else if (std::holds_alternative<StageMotionRestart>(*control)) {
                pos.time_ms = 0.0;
                pos.paused = false;
                pos.stopped = false;
                pos.completed = false;
            } else if (std::holds_alternative<StageMotionStop>(*control)) {
                pos.time_ms = 0.0;
                pos.paused = true;
                pos.stopped = true;
                pos.completed = false;
            } else if (const auto* speed = std::get_if<StageMotionSpeed>(control)) {
                if (!std::isfinite(speed->speed) || speed->speed <= 0.0 || speed->speed > 64.0)
                    return Result::failure(
                        {diagnostic("playback.invalid",
                                    "Cinematic playback speed must be finite and in (0, 64].")});
                pos.speed = speed->speed;
            } else if (const auto* loop = std::get_if<StageMotionLoop>(control)) {
                pos.loop = loop->loop;
                if (loop->loop)
                    pos.completed = false;
            } else if (const auto* range = std::get_if<StageMotionRange>(control)) {
                if (range->start_ms >= range->end_ms ||
                    static_cast<double>(range->end_ms) > source_duration)
                    return Result::failure(
                        {diagnostic("playback.invalid", "Cinematic range is out of bounds.")});
                pos.range = *range;
                pos.duration_ms = static_cast<double>(range->end_ms - range->start_ms);
                pos.loop_end_ms = pos.duration_ms;
                pos.time_ms = 0.0;
                pos.completed = false;
                pos.markers.clear();
                for (const auto& marker :
                     m_project.resolve_video_markers(m_staged_cinematic->video, m_runtime_locale)) {
                    if (marker.time_ms >= range->start_ms && marker.time_ms <= range->end_ms) {
                        pos.markers.push_back(
                            {marker.id, static_cast<double>(marker.time_ms - range->start_ms)});
                    }
                }
            } else if (const auto* seek = std::get_if<StageMotionSeekTime>(control)) {
                if (!std::isfinite(seek->time_ms) || seek->time_ms < 0.0 ||
                    seek->time_ms > pos.duration_ms)
                    return Result::failure(
                        {diagnostic("playback.invalid", "Cinematic seek position out of range.")});
                pos.time_ms = seek->time_ms;
                pos.stopped = false;
                pos.completed = !pos.loop && pos.time_ms >= pos.duration_ms;
            } else if (std::holds_alternative<StageMotionSeekFrame>(*control)) {
                return Result::failure(
                    {diagnostic("playback.unsupported",
                                "Frame seeking requires published prepared cinematic media.")});
            } else if (const auto* seek = std::get_if<StageMotionSeekMarker>(control)) {
                const auto target_ms = pos.marker_time(seek->marker);
                if (!target_ms || *target_ms < 0.0 || *target_ms > pos.duration_ms)
                    return Result::failure(
                        {diagnostic("playback.invalid",
                                    "Cinematic marker is missing or outside the active range.")});
                pos.time_ms = *target_ms;
                pos.stopped = false;
                pos.completed = !pos.loop && pos.time_ms >= pos.duration_ms;
            }
            m_staged_cinematic->controls.push_back(*control);
            return Result::success(staged_status(*m_staged_cinematic));
        }
        return m_presentation.cinematic_playback(filter, expected, control);
    }();
    if (!result || !control)
        return result;

    const auto op_id = result.value().operation;
    const auto& pos = result.value().position;
    const auto* id = pos.identity.get();
    core::Diagnostics wait_diags;

    std::vector<PlaybackEventPayload> lifecycle_events;
    if (const auto tracker = std::ranges::find_if(
            m_playback_trackers,
            [&](const PlaybackInstanceTracker& t) { return t.identity_ptr == id; });
        tracker != m_playback_trackers.end()) {
        const auto prev = tracker->last_pos;
        tracker->last_pos = pos;
        tracker->failed = false;

        if (std::holds_alternative<StageMotionPause>(*control)) {
            if (!prev.paused && pos.paused && !pos.stopped)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Pause,
                                                               pos.time_ms, pos.loop_count,
                                                               playback_state_label(pos)));
        } else if (std::holds_alternative<StageMotionResume>(*control)) {
            if (prev.paused && !pos.paused && !pos.stopped)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Resume,
                                                               pos.time_ms, pos.loop_count,
                                                               playback_state_label(pos)));
        } else if (std::holds_alternative<StageMotionPlay>(*control)) {
            if (prev.stopped || prev.completed)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Start,
                                                               pos.time_ms, pos.loop_count,
                                                               playback_state_label(pos)));
            else if (prev.paused && !pos.paused && !pos.stopped)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Resume,
                                                               pos.time_ms, pos.loop_count,
                                                               playback_state_label(pos)));
        } else if (std::holds_alternative<StageMotionRestart>(*control)) {
            lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Start,
                                                           pos.time_ms, pos.loop_count,
                                                           playback_state_label(pos)));
        } else if (std::holds_alternative<StageMotionStop>(*control)) {
            if (!prev.stopped)
                lifecycle_events.push_back(make_playback_event(pos, PlaybackEventKind::Stop, 0.0,
                                                               pos.loop_count, "stopped"));
        }
    }

    if (!lifecycle_events.empty())
        dispatch_playback_events(id, std::move(lifecycle_events), wait_diags);

    if (std::holds_alternative<StageMotionStop>(*control)) {
        resolve_playback_waits_for_identity(id, PlaybackWaitOutcomeKind::Stopped, std::nullopt,
                                            wait_diags);
        detach_blocking_cinematic_wait(op_id, PlaybackWaitOutcomeKind::Stopped);
    } else {
        if (const auto* range = std::get_if<StageMotionRange>(control)) {
            for (auto& wait : m_active_playback_waits) {
                if (wait.identity_ptr == id && wait.spec.kind == PlaybackWaitKind::Marker)
                    wait.target_time_ms =
                        wait.base_marker_ms - static_cast<double>(range->start_ms);
            }
        }
        std::vector<ActivePlaybackWait> satisfied;
        std::erase_if(m_active_playback_waits, [&](ActivePlaybackWait& wait) {
            if (wait.identity_ptr == id &&
                playback_wait_satisfied(pos, wait.spec, wait.target_time_ms,
                                        wait.start_loop_count)) {
                satisfied.push_back(std::move(wait));
                return true;
            }
            return false;
        });
        for (auto& wait : satisfied) {
            resolve_playback_wait(std::move(wait), PlaybackWaitOutcomeKind::Completed, std::nullopt,
                                  wait_diags);
        }
    }
    return result;
}

core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimeSession::cinematic_audio_control(core::PresentationOperationId operation,
                                        const PlaybackIdentity* expected,
                                        std::optional<float> volume, std::optional<bool> muted)
{
    using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
    if (volume && (!std::isfinite(*volume) || *volume < 0.0F || *volume > 1.0F)) {
        return Result::failure({diagnostic("runtime.invalid_cinematic_volume",
                                           "Cinematic volume must be between 0 and 1.")});
    }
    if (m_staged_cinematic && m_staged_cinematic->operation == operation) {
        if (expected && expected != m_staged_cinematic->position.identity.get())
            return Result::failure(
                {diagnostic("playback.stale", "Cinematic playback handle is stale.")});
        if (volume)
            m_staged_cinematic->volume = *volume;
        if (muted)
            m_staged_cinematic->muted = *muted;
        return Result::success(core::CinematicPlaybackStatus{
            .operation = m_staged_cinematic->operation,
            .position = m_staged_cinematic->position,
            .volume = m_staged_cinematic->volume,
            .muted = m_staged_cinematic->muted,
            .autoplay_blocked = false,
            .master_clock = core::CinematicMasterClock::Gameplay,
        });
    }
    return m_presentation.cinematic_audio_control(operation, expected, volume, muted);
}

core::Result<bool, core::Diagnostics> RuntimeSession::validate_cinematic_playback_wait(
    core::PresentationOperationId operation, const PlaybackIdentity* expected,
    const StageMotionControl* control, const PlaybackWaitSpec& wait)
{
    auto queried = query_playback_target(CinematicPlaybackTarget{operation}, expected);
    if (!queried)
        return core::Result<bool, core::Diagnostics>::failure(std::move(queried).error());
    auto validated = validate_wait_against_position(queried.value(), wait, control);
    if (!validated)
        return core::Result<bool, core::Diagnostics>::failure(std::move(validated).error());
    return core::Result<bool, core::Diagnostics>::success(true);
}

core::Result<bool, core::Diagnostics> RuntimeSession::register_cinematic_playback_wait(
    core::PresentationOperationId operation, const PlaybackIdentity* expected,
    const PlaybackWaitSpec& wait, std::optional<core::PresentationFlowCompletion> completion)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const PlaybackTarget target = CinematicPlaybackTarget{operation};
    auto queried = query_playback_target(target, expected);
    if (!queried)
        return Result::failure(std::move(queried).error());
    const auto& pos = queried.value();
    auto validated = validate_wait_against_position(pos, wait, nullptr);
    if (!validated)
        return Result::failure(std::move(validated).error());
    const auto [target_ms, base_marker_ms] = validated.value();

    if (playback_wait_satisfied(pos, wait, target_ms, pos.loop_count)) {
        m_last_playback_wait_outcome =
            PlayVideoOutcome{PlaybackWaitOutcomeKind::Completed, std::nullopt};
        return Result::success(false);
    }

    if (completion) {
        m_active_playback_waits.push_back(ActivePlaybackWait{
            .target = target,
            .identity = pos.identity,
            .identity_ptr = pos.identity.get(),
            .spec = wait,
            .target_time_ms = target_ms,
            .base_marker_ms = base_marker_ms,
            .start_loop_count = pos.loop_count,
            .owner = completion->owner,
            .scene_blocker = completion->blocker,
            .script_handle = std::nullopt,
        });
        record_structural_mutation();
        return Result::success(true);
    }

    const auto* script = active_blocker<core::ScriptFlowBlocker>(*m_kernel);
    if (!script) {
        return Result::failure({diagnostic(
            "playback.wait_unavailable",
            "Cinematic playback waits require an active yield-capable Lua invocation.")});
    }
    m_last_playback_wait_outcome.reset();
    m_active_playback_waits.push_back(ActivePlaybackWait{
        .target = target,
        .identity = pos.identity,
        .identity_ptr = pos.identity.get(),
        .spec = wait,
        .target_time_ms = target_ms,
        .base_marker_ms = base_marker_ms,
        .start_loop_count = pos.loop_count,
        .owner = script->owner,
        .scene_blocker = std::nullopt,
        .script_handle = script->handle,
    });
    record_structural_mutation();
    return Result::success(true);
}
core::Result<runtime::PresentationAcceptance, core::Diagnostics>
RuntimeSession::accept_presentation(const core::PresentationOperation& operation)
{
    auto accepted = m_presentation.accept(operation);
    if (!accepted)
        return accepted;
    if (!accepted.value_if()->accepted) {
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
            {diagnostic("runtime.presentation_rejected",
                        "Presentation service rejected the runtime operation")});
    }
    return accepted;
}
core::Diagnostics RuntimeSession::complete_presentation(
    core::PresentationOperationId operation, const core::FlowFrameId& owner,
    const core::PresentationFlowBlockerHandle& completion, bool cancel,
    std::optional<core::Diagnostic> failure, std::optional<PlaybackWaitOutcomeKind> outcome)
{
    if (!m_pending_presentation || m_pending_presentation->operation != operation ||
        m_pending_presentation->owner != owner || m_pending_presentation->completion != completion)
        return {diagnostic("runtime.stale_presentation_completion",
                           "Presentation completion does not match the pending operation")};
    const auto cinematic_video = m_pending_presentation->cinematic_video;
    const bool cinematic = cinematic_video.has_value();
    const bool wait_already_detached = m_pending_presentation->wait_detached;
    const auto resolved_outcome = outcome.value_or(
        cancel ? (failure ? PlaybackWaitOutcomeKind::Failed : PlaybackWaitOutcomeKind::Cancelled)
               : PlaybackWaitOutcomeKind::Completed);
    core::Diagnostics pre_diagnostics;
    if (cinematic) {
        poll_cinematic_terminals(pre_diagnostics);
        if (!wait_already_detached)
            finalize_cinematic_operation_waits_and_subs(operation, resolved_outcome, failure,
                                                        pre_diagnostics);
    }
    if (cinematic && !cancel && resolved_outcome == PlaybackWaitOutcomeKind::Completed) {
        // Credit viewing history strictly on natural completion so skipped or
        // failed viewings never unlock after-viewed skipping on replay.
        m_profile.credit_seen(core::SeenVideoAsset{*cinematic_video});
    }
    if (m_pending_presentation->script) {
        const auto script = *m_pending_presentation->script;
        m_pending_presentation.reset();
        core::Diagnostics diagnostics = std::move(pre_diagnostics);
        if (cinematic) {
            if (resolved_outcome == PlaybackWaitOutcomeKind::Failed ||
                (cancel && !outcome && failure)) {
                core::Diagnostic surfaced =
                    failure ? std::move(*failure)
                            : diagnostic("presentation.cinematic_playback_failed",
                                         "Cinematic video playback failed");
                surfaced.severity = core::ErrorSeverity::Warning;
                m_last_play_video_outcome =
                    PlayVideoOutcome{PlaybackWaitOutcomeKind::Failed, surfaced};
                diagnostics.push_back(std::move(surfaced));
            } else {
                m_last_play_video_outcome = PlayVideoOutcome{resolved_outcome, std::nullopt};
            }
            auto result = m_kernel->resume_script(owner, script);
            if (!result)
                core::append_diagnostics(diagnostics, as_diagnostics(result.error()));
            record_structural_mutation();
            return diagnostics;
        }
        if (cancel) {
            auto result = m_kernel->cancel_script(owner, script);
            if (!result)
                diagnostics = as_diagnostics(result.error());
        } else {
            auto result = m_kernel->resume_script(owner, script);
            if (!result)
                diagnostics = as_diagnostics(result.error());
        }
        if (!diagnostics.empty())
            return diagnostics;
        record_structural_mutation();
        return {};
    }
    if (m_dialogue_presentation_wait && m_dialogue_presentation_wait->frame == owner &&
        m_dialogue_presentation_wait->completion == completion) {
        const auto wait = *m_dialogue_presentation_wait;
        m_pending_presentation.reset();
        m_dialogue_presentation_wait.reset();
        record_structural_mutation();
        if (cancel)
            return {};
        return advance_dialogue_reveal(
            core::AdvanceDialogueRevealInput{wait.frame, wait.dialogue, wait.segment,
                                             wait.target_progress, wait.skipping, wait.page});
    }
    const bool room_navigation = m_pending_presentation->room_navigation;
    m_pending_presentation.reset();
    if (cinematic && cancel) {
        // Resolve the awaiting Scene caller safely; intentional interruption continues
        // cleanly while failures surface a warning without stranding Flow.
        auto resumed = m_kernel->complete(owner, core::AnyFlowBlockerHandle{completion});
        if (!resumed)
            return std::move(resumed).error();
        record_structural_mutation();
        if (resolved_outcome == PlaybackWaitOutcomeKind::Failed || failure) {
            core::Diagnostic surfaced = failure
                                            ? std::move(*failure)
                                            : diagnostic("presentation.cinematic_playback_failed",
                                                         "Cinematic video playback failed");
            surfaced.severity = core::ErrorSeverity::Warning;
            m_last_play_video_outcome = PlayVideoOutcome{PlaybackWaitOutcomeKind::Failed, surfaced};
            pre_diagnostics.push_back(std::move(surfaced));
            return pre_diagnostics;
        }
        m_last_play_video_outcome = PlayVideoOutcome{resolved_outcome, std::nullopt};
        return pre_diagnostics;
    }
    if (cinematic) {
        m_last_play_video_outcome = PlayVideoOutcome{resolved_outcome, std::nullopt};
    }
    auto result = cancel ? m_kernel->cancel(owner, core::AnyFlowBlockerHandle{completion})
                         : m_kernel->complete(owner, core::AnyFlowBlockerHandle{completion});
    if (!result)
        return std::move(result).error();
    if (cancel) {
        auto failed = m_kernel->fail_pending_presentation(
            room_navigation ? "execution.room_navigation_presentation_failed"
                            : "execution.presentation_operation_cancelled",
            room_navigation
                ? "Room navigation presentation failed after the destination was committed"
                : "Awaited presentation operation was cancelled without completion");
        return failed ? core::Diagnostics{} : std::move(failed).error();
    }
    record_structural_mutation();
    return pre_diagnostics;
}

} // namespace noveltea::runtime
