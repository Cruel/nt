#include "noveltea/core/deferred_video.hpp"
#include "noveltea/runtime/runtime_session.hpp"
#include "noveltea/core/video_motion_markers.hpp"

#include "noveltea/core/stage_motion.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/runtime/runtime_executor.hpp"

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

bool RuntimeSession::scene_event_presentation_operation_active(
    const core::FlowFrameId& owner, const core::SceneId& scene,
    const core::SceneStepId& event) const noexcept
{
    return std::ranges::any_of(m_scene_event_presentation_operations,
                               [&](const SceneEventPresentationOperation& operation) {
                                   return operation.owner == owner && operation.scene == scene &&
                                          operation.event == event &&
                                          m_presentation.presentation_operation_active(
                                              operation.operation);
                               });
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

core::Result<void, core::Diagnostics> RuntimeSession::request_play_video(PlayVideoRequest request)
{
    using Result = core::Result<void, core::Diagnostics>;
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
    m_kernel->stage_pending_presentation(
        PendingPlayVideoOperation{
            std::move(request.owner), std::move(request.video),
            std::chrono::milliseconds{static_cast<std::int64_t>(*duration_ms)},
            request.audio_source, std::move(request.audio_asset), request.volume, request.muted,
            request.background_audio_mix, request.presentation, completion,
            script ? std::optional{script->handle} : std::nullopt, skippable},
        source, std::move(source_room));
    record_structural_mutation();
    return Result::success();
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
        auto queried =
            m_presentation.stage_playback(wait.key, wait.occurrence, wait.identity_ptr, nullptr);
        if (!queried) {
            const auto code =
                queried.error().empty() ? std::string{} : queried.error().front().code;
            if (code == "playback.stale" || code == "playback.unavailable" ||
                code == "playback.unpublished") {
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
            .key = key,
            .occurrence = occurrence,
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
        .key = key,
        .occurrence = occurrence,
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
    const auto resolved_outcome = outcome.value_or(
        cancel ? (failure ? PlaybackWaitOutcomeKind::Failed : PlaybackWaitOutcomeKind::Cancelled)
               : PlaybackWaitOutcomeKind::Completed);
    if (cinematic && !cancel && resolved_outcome == PlaybackWaitOutcomeKind::Completed) {
        // Credit viewing history strictly on natural completion so skipped or
        // failed viewings never unlock after-viewed skipping on replay.
        m_profile.credit_seen(core::SeenVideoAsset{*cinematic_video});
    }
    if (m_pending_presentation->script) {
        const auto script = *m_pending_presentation->script;
        m_pending_presentation.reset();
        core::Diagnostics diagnostics;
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
            m_last_play_video_outcome =
                PlayVideoOutcome{PlaybackWaitOutcomeKind::Failed, surfaced};
            return {std::move(surfaced)};
        }
        return {};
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
    return {};
}

} // namespace noveltea::runtime
