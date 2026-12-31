#include "runtime_session_internal.hpp"
#include "model_playback_target.hpp"

#include <noveltea/core/dialogue_cues.hpp>

namespace noveltea::runtime {
namespace {

bool is_single_line_start_sync_voice(const core::compiled::DialogueLineSegment& line,
                                     const core::compiled::DialogueSemanticCue& cue,
                                     const core::CompiledProject& project, std::string_view locale,
                                     std::optional<core::MessageId> message_id)
{
    const auto* voice = std::get_if<core::compiled::DialogueVoiceCue>(&cue);
    if (!voice || !voice->speech_sync)
        return false;
    std::size_t sync_voice_count = 0;
    for (const auto& candidate : line.cues) {
        if (const auto* other = std::get_if<core::compiled::DialogueVoiceCue>(&candidate);
            other && other->speech_sync)
            ++sync_voice_count;
    }
    return sync_voice_count == 1 &&
           core::resolved_dialogue_cue_placement(cue, project, locale, message_id).start == 0;
}

} // namespace

core::Diagnostics
RuntimeSession::Impl::advance_dialogue_reveal(const core::AdvanceDialogueRevealInput& input)
{
    if (m_dialogue_audio_wait || m_dialogue_presentation_wait)
        return {};
    if (m_kernel->state().flow_stack().empty())
        return {diagnostic("runtime.dialogue_reveal_unavailable",
                           "Dialogue reveal progress requires an active Dialogue line")};
    auto* frame = std::get_if<core::DialogueFrame>(&m_kernel->state().flow_stack().back());
    if (frame == nullptr || frame->frame_id != input.frame || frame->dialogue != input.dialogue ||
        !frame->position.segment || *frame->position.segment != input.segment ||
        frame->position.stage != core::DialogueFramePosition::Stage::ApplySegmentEffects)
        return {diagnostic("runtime.stale_dialogue_reveal",
                           "Dialogue reveal progress targets a stale line occurrence")};
    if (!std::isfinite(input.progress) || input.progress < 0.0 || input.progress > 1.0 ||
        input.progress < frame->position.reveal_progress)
        return {diagnostic("runtime.invalid_dialogue_reveal_progress",
                           "Dialogue reveal progress must be finite, normalized, and monotonic")};

    const auto* dialogue = m_project.find_dialogue(frame->dialogue);
    if (dialogue == nullptr)
        return {diagnostic("runtime.dialogue_reveal_unavailable",
                           "Active Dialogue definition is unavailable")};
    const core::compiled::DialogueSequenceBlock* sequence = nullptr;
    for (const auto& candidate : dialogue->program.blocks) {
        const auto* value = std::get_if<core::compiled::DialogueSequenceBlock>(&candidate);
        if (value != nullptr && value->id == frame->position.block) {
            sequence = value;
            break;
        }
    }
    if (sequence == nullptr)
        return {diagnostic("runtime.dialogue_reveal_unavailable",
                           "Active Dialogue sequence is unavailable")};
    const core::compiled::DialogueLineSegment* line = nullptr;
    for (const auto& candidate : sequence->segments) {
        const auto* value = std::get_if<core::compiled::DialogueLineSegment>(&candidate);
        if (value != nullptr && value->id == input.segment) {
            line = value;
            break;
        }
    }
    if (line == nullptr)
        return {diagnostic("runtime.dialogue_reveal_unavailable",
                           "Active Dialogue line is unavailable")};
    const auto speaker = line->speaker ? line->speaker
                                       : (sequence->default_speaker ? sequence->default_speaker
                                                                    : dialogue->default_speaker);
    const auto presented_text = m_kernel->state().presented_text();
    const auto realized_text =
        presented_text ? std::string_view{presented_text->text} : std::string_view{};
    if (input.page && *input.page != frame->position.reveal_page) {
        const auto document = core::parse_rich_text(
            presented_text && presented_text->markup == core::TextMarkup::Plain
                ? core::escape_rich_text_literal(realized_text)
                : std::string(realized_text));
        if (*input.page > document.page_breaks.size())
            return {diagnostic("runtime.invalid_dialogue_reveal_page",
                               "Dialogue reveal page is outside the realized text")};
    }
    // Continue also reconciles the completed reveal with skipping=true to
    // suppress late disposable cues. Do not snap unrelated ramps for an
    // ordinary Continue when the line is already completely revealed.
    m_transaction_snap_audio_filters |=
        input.skipping && input.progress > frame->position.reveal_progress;
    const auto message_id = core::dialogue_cue_message(*line, presented_text);

    std::optional<core::DisplayedTextMap> text_map;
    while (frame->position.next_cue < line->cues.size()) {
        // A temporary span is presentation state sampled from its placement. Translations can move
        // it past later events, so it must neither block the event cursor nor change the baseline.
        std::size_t cue_index = frame->position.next_cue;
        while (cue_index < line->cues.size() &&
               core::dialogue_cue_placement(line->cues[cue_index]).temporary())
            ++cue_index;
        if (cue_index == line->cues.size())
            break;
        const auto& cue = line->cues[cue_index];
        if (!text_map)
            text_map = core::displayed_text_map(m_project, m_runtime_locale, presented_text);
        const auto cue_progress = text_map->progress(
            core::resolved_dialogue_cue_placement(cue, m_project, m_runtime_locale, message_id)
                .start);
        if (cue_progress > input.progress)
            break;

        if (const auto* filter = std::get_if<core::compiled::DialogueAudioFilterCue>(&cue)) {
            m_transaction_snap_audio_filters |= input.skipping;
            auto source = m_kernel->state();
            const core::PresentationOwner owner{
                core::DialoguePresentationOwner{frame->frame_id, frame->dialogue}};
            auto changed = m_kernel->state().apply_audio_filter_mutation(
                m_project, owner, filter->filter, input.skipping);
            if (!changed)
                return std::move(changed).error();
            auto advanced = m_kernel->flow().advance_dialogue_reveal(
                frame->dialogue, frame->position, cue_index + 1,
                std::max(frame->position.reveal_progress, cue_progress));
            if (!advanced) {
                m_kernel->state() = std::move(source);
                return std::move(advanced).error();
            }
            record_structural_mutation();
            if (source.desired_audio_filters() != m_kernel->state().desired_audio_filters()) {
                stage_spatial_cut(std::move(source));
                m_dialogue_filter_resume = core::RuntimeInputMessage{input};
                return {};
            }
            frame = std::get_if<core::DialogueFrame>(&m_kernel->state().flow_stack().back());
            if (!frame)
                return {diagnostic("runtime.dialogue_reveal_unavailable",
                                   "Dialogue frame ended while crossing an Audio Filter cue")};
            continue;
        }

        if (const auto* model_cue = std::get_if<core::compiled::DialogueModelPlaybackCue>(&cue)) {
            const auto& command = model_cue->command;
            const auto& state = m_kernel->state();
            std::optional<core::PresentationOwner> owner;
            switch (command.owner) {
            case core::compiled::ScenePresentationOwner::Invocation:
                owner = core::DialoguePresentationOwner{frame->frame_id, frame->dialogue};
                break;
            case core::compiled::ScenePresentationOwner::ActiveRoom:
                if (auto room = state.current_room_presentation_owner())
                    owner = *room;
                break;
            case core::compiled::ScenePresentationOwner::RuntimeSession:
                owner = state.session_presentation_owner();
                break;
            }
            if (!owner)
                return {diagnostic("model.invalid_target", "Model cue owner is unavailable.")};
            const auto mount =
                resolve_model_playback_mount(m_project, state, *owner, command.target.slot);
            if (!mount)
                return {
                    diagnostic("model.invalid_target", "Model cue Stage mount is unavailable.")};
            if (std::holds_alternative<core::ContinuousStagePresentationOwner>(mount->key.owner)) {
                for (const auto& flow : state.flow_stack()) {
                    const auto* scene = std::get_if<core::SceneFrame>(&flow);
                    const auto* definition = scene ? m_project.find_scene(scene->scene) : nullptr;
                    if (definition && !std::holds_alternative<core::compiled::InheritedSceneStage>(
                                          definition->stage))
                        return {
                            diagnostic("model.invalid_target",
                                       "An isolated Scene cannot mutate a continuous Room Stage.")};
                }
            }
            core::StageNodeKey key{mount->key, command.target.address};
            const auto* target = m_stage_occurrences.resolve(key);
            if (core::character_model_intent_command(command.action) &&
                (!target || std::ranges::none_of(target->attachments, [](const auto& attachment) {
                    return std::holds_alternative<core::Model>(attachment);
                })))
                if (const auto* cast = core::find_stage_cast_model_target(
                        *m_project.spatial(), mount->stage, key.address)) {
                    key.address = core::stage_cast_model_address(mount->stage, *cast);
                    target = m_stage_occurrences.resolve(key);
                }
            const core::Model* model = nullptr;
            if (target)
                for (const auto& attachment : target->attachments)
                    if (const auto* candidate = std::get_if<core::Model>(&attachment)) {
                        if (model)
                            return {diagnostic("model.ambiguous_target",
                                               "Model cue target is ambiguous.")};
                        model = candidate;
                    }
            if (!model)
                return {diagnostic("model.invalid_target", "Model cue target is not mounted.")};
            const auto& previous = state.model_playback_state();
            const auto it = previous.find(key);
            const auto source_pose =
                command.fade_ms && !input.skipping ? model_playback_source(key) : nullptr;
            auto next = core::apply_model_playback_command(
                *model, it == previous.end() ? nullptr : &it->second, command, input.skipping,
                source_pose.get());
            if (!next)
                return std::move(next).error();
            auto source = state;
            auto changed =
                m_kernel->state().set_model_playback(m_project, key, std::move(next).value());
            if (!changed)
                return std::move(changed).error();
            auto advanced = m_kernel->flow().advance_dialogue_reveal(
                frame->dialogue, frame->position, cue_index + 1,
                std::max(frame->position.reveal_progress, cue_progress));
            if (!advanced) {
                m_kernel->state() = std::move(source);
                return std::move(advanced).error();
            }
            record_structural_mutation();
            stage_spatial_cut(std::move(source));
            m_dialogue_filter_resume = core::RuntimeInputMessage{input};
            return {};
        }

        const auto cross_stage_cue = [&](const auto& command) -> core::Diagnostics {
            auto source = m_kernel->state();
            std::optional<core::RoomPresentationResolution> source_room;
            if (m_kernel->room_presentation())
                source_room = *m_kernel->room_presentation();
            const core::DialoguePresentationOwner invocation{frame->frame_id, frame->dialogue};
            auto applied = m_kernel->apply_stage_command(invocation, command, input.skipping);
            if (!applied)
                return std::move(applied).error();
            const auto fail = [&](core::Diagnostics diagnostics) {
                m_kernel->state() = std::move(source);
                return diagnostics;
            };
            std::optional<core::PresentationFlowCompletion> completion;
            if (applied.value_if()->easing &&
                std::holds_alternative<core::PresentationCompletionWait>(command.wait)) {
                auto allocated = m_kernel->flow().allocate_presentation_completion_handle();
                if (!allocated)
                    return fail(std::move(allocated).error());
                completion =
                    core::PresentationFlowCompletion{invocation.invocation, *allocated.value_if()};
            }
            auto advanced = m_kernel->flow().advance_dialogue_reveal(
                invocation.dialogue, frame->position, cue_index + 1,
                std::max(frame->position.reveal_progress, cue_progress));
            if (!advanced)
                return fail(std::move(advanced).error());
            record_structural_mutation();
            if (!applied.value_if()->publishes)
                return {};
            if (completion)
                m_dialogue_presentation_wait = DialoguePresentationWait{
                    {input.frame, input.dialogue, input.segment, input.progress, input.skipping,
                     input.page, input.keeps_voice},
                    completion->blocker,
                    std::nullopt,
                    command.skippable};
            else
                m_dialogue_filter_resume = core::RuntimeInputMessage{input};
            m_kernel->stage_pending_presentation(
                std::move(*applied.value_if()).operation(completion), std::move(source),
                std::move(source_room));
            return {};
        };
        const auto* transform_cue = std::get_if<core::compiled::DialogueStageTransformCue>(&cue);
        const auto* camera_cue = std::get_if<core::compiled::DialogueStageCameraCue>(&cue);
        if (transform_cue || camera_cue) {
            auto diagnostics = transform_cue ? cross_stage_cue(transform_cue->command)
                                             : cross_stage_cue(camera_cue->command);
            if (!diagnostics.empty() || m_kernel->pending_presentation_operation())
                return diagnostics;
            frame = std::get_if<core::DialogueFrame>(&m_kernel->state().flow_stack().back());
            if (!frame)
                return {diagnostic("runtime.dialogue_reveal_unavailable",
                                   "Dialogue frame ended while crossing a Stage cue")};
            continue;
        }

        const bool suppress = std::visit(
            [&](const auto& value) {
                using C = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<C, core::compiled::DialogueSoundEffectCue>)
                    return input.skipping &&
                           (value.causality == core::compiled::AudioCausality::Disposable ||
                            value.skip_behavior != core::compiled::AudioSkipBehavior::Play);
                else if constexpr (std::is_same_v<C, core::compiled::DialogueVoiceCue>)
                    return input.skipping && !(input.keeps_voice && value.speech_sync) &&
                           value.skip_behavior != core::compiled::AudioSkipBehavior::Play;
                else if constexpr (std::is_same_v<C, core::compiled::DialogueGestureCue>)
                    return input.skipping && value.skippable;
                else if constexpr (std::is_same_v<C, core::compiled::DialogueCameraCue>)
                    return input.skipping &&
                           std::visit([](const auto& emphasis) { return emphasis.skippable; },
                                      value.emphasis);
                else
                    return false;
            },
            cue);

        if (!suppress &&
            (std::holds_alternative<core::compiled::DialogueSpeakerExpressionCue>(cue) ||
             std::holds_alternative<core::compiled::DialogueStageCue>(cue) ||
             std::holds_alternative<core::compiled::DialogueMediaCue>(cue) ||
             std::holds_alternative<core::compiled::DialogueGestureCue>(cue))) {
            auto applied = m_kernel->flow().apply_dialogue_cues(
                frame->dialogue, frame->position, speaker,
                std::vector<core::compiled::DialogueSemanticCue>{cue});
            if (!applied)
                return std::move(applied).error();
        }

        const auto before = frame->position;
        auto advanced = m_kernel->flow().advance_dialogue_reveal(
            frame->dialogue, before, cue_index + 1,
            std::max(frame->position.reveal_progress, cue_progress));
        if (!advanced)
            return std::move(advanced).error();
        record_structural_mutation();
        frame = std::get_if<core::DialogueFrame>(&m_kernel->state().flow_stack().back());
        if (frame == nullptr)
            return {diagnostic("runtime.dialogue_reveal_unavailable",
                               "Dialogue frame ended while crossing a cue")};
        if (suppress)
            continue;

        if (const auto* voice = std::get_if<core::compiled::DialogueVoiceCue>(&cue)) {
            const core::PresentationOwner owner{
                core::DialoguePresentationOwner{frame->frame_id, frame->dialogue}};
            std::optional<core::AudioSpatialSource> spatial;
            if (voice->spatial_binding) {
                spatial.emplace(
                    m_kernel->resolve_audio_spatial_source(owner, *voice->spatial_binding));
                if (!spatial->origin) {
                    auto missing = diagnostic("runtime.audio_spatial_binding_unavailable",
                                              "Dialogue Audio Spatial Binding target is missing or "
                                              "ambiguous");
                    return {std::move(missing)};
                }
            }
            std::optional<core::AudioFlowBlockerHandle> completion;
            if (voice->wait_for_completion) {
                auto allocated = m_kernel->flow().allocate_audio_completion_handle();
                if (!allocated)
                    return std::move(allocated).error();
                completion = *allocated.value_if();
            }
            core::AudioOperation operation{
                .id = core::AudioOperationId::from_number(m_next_audio_id++),
                .action = core::compiled::AudioAction::Play,
                .purpose = core::compiled::AudioPurpose::Voice,
                .pause_policy = voice->pause_policy,
                .audio_owner = owner,
                .asset = voice->asset,
                .fade = std::chrono::milliseconds{0},
                .gain = voice->gain,
                .pan = voice->pan,
                .spatial = std::move(spatial),
                .completion_owner = completion ? std::optional{frame->frame_id} : std::nullopt,
                .completion = completion ? std::optional<core::AudioCompletionHandle>{*completion}
                                         : std::nullopt,
                .target = core::NewAudioPlaybackTarget{},
                .causality = core::compiled::AudioCausality::Causal,
                .synchronized = voice->speech_sync,
                .skip_behavior = voice->skip_behavior,
                .start_ms = voice->start_ms,
                .speaker = speaker,
                .speech_sync = voice->speech_sync,
                .duck = voice->duck};
            if (voice->speech_sync) {
                const bool covers_line = is_single_line_start_sync_voice(
                    *line, cue, m_project, m_runtime_locale, message_id);
                auto queued = enqueue_synchronized_dialogue_voice(
                    *frame,
                    SynchronizedDialogueVoiceEntry{voice->id, std::move(operation),
                                                   voice->wait_for_completion, covers_line});
                if (!queued.empty())
                    return queued;
                // Synchronized Voice cues serialize without blocking mid-line cues;
                // waitForCompletion gates Line completion instead.
                continue;
            }
            auto accepted = accept_audio(operation);
            if (!accepted)
                return std::move(accepted).error();
            if (completion) {
                m_pending_audio = operation;
                m_dialogue_audio_wait = DialogueAudioWait{
                    {frame->frame_id, frame->dialogue, input.segment, input.progress,
                     input.skipping, input.page, input.keeps_voice},
                    *completion};
                return {};
            }
            continue;
        }
        if (const auto* effect = std::get_if<core::compiled::DialogueSoundEffectCue>(&cue)) {
            const core::PresentationOwner owner{
                core::DialoguePresentationOwner{frame->frame_id, frame->dialogue}};
            std::optional<core::AudioSpatialSource> spatial;
            if (effect->spatial_binding) {
                spatial.emplace(
                    m_kernel->resolve_audio_spatial_source(owner, *effect->spatial_binding));
                if (!spatial->origin) {
                    auto missing = diagnostic("runtime.audio_spatial_binding_unavailable",
                                              "Dialogue Audio Spatial Binding target is missing or "
                                              "ambiguous");
                    if (effect->causality != core::compiled::AudioCausality::Disposable)
                        return {std::move(missing)};
                    missing.severity = core::ErrorSeverity::Warning;
                    m_kernel->report_flow_diagnostic(std::move(missing));
                    continue;
                }
            }
            std::optional<core::AudioFlowBlockerHandle> completion;
            if (effect->wait_for_completion) {
                auto allocated = m_kernel->flow().allocate_audio_completion_handle();
                if (!allocated)
                    return std::move(allocated).error();
                completion = *allocated.value_if();
            }
            core::AudioOperation operation{
                .id = core::AudioOperationId::from_number(m_next_audio_id++),
                .action = core::compiled::AudioAction::Play,
                .purpose = core::compiled::AudioPurpose::SoundEffect,
                .pause_policy = effect->pause_policy,
                .audio_owner = owner,
                .asset = effect->asset,
                .fade = std::chrono::milliseconds{0},
                .gain = effect->gain,
                .pan = effect->pan,
                .spatial = std::move(spatial),
                .completion_owner = completion ? std::optional{frame->frame_id} : std::nullopt,
                .completion = completion ? std::optional<core::AudioCompletionHandle>{*completion}
                                         : std::nullopt,
                .target = core::NewAudioPlaybackTarget{},
                .causality = effect->causality,
                .synchronized = effect->synchronized,
                .skip_behavior = effect->skip_behavior};
            auto accepted = accept_audio(operation);
            if (!accepted)
                return std::move(accepted).error();
            if (completion) {
                m_pending_audio = operation;
                m_dialogue_audio_wait = DialogueAudioWait{
                    {frame->frame_id, frame->dialogue, input.segment, input.progress,
                     input.skipping, input.page, input.keeps_voice},
                    *completion};
                return {};
            }
            continue;
        }

        std::optional<core::PresentationFlowBlockerHandle> completion;
        bool wait_for_completion = false;
        if (const auto* gesture = std::get_if<core::compiled::DialogueGestureCue>(&cue))
            wait_for_completion = gesture->wait_for_completion;
        else if (const auto* camera = std::get_if<core::compiled::DialogueCameraCue>(&cue))
            wait_for_completion =
                std::visit([](const auto& emphasis) { return emphasis.wait_for_completion; },
                           camera->emphasis);
        else
            continue;
        if (wait_for_completion) {
            auto allocated = m_kernel->flow().allocate_presentation_completion_handle();
            if (!allocated)
                return std::move(allocated).error();
            completion = *allocated.value_if();
        }
        if (!m_current_publication || m_current_publication->presentation.revision.number() ==
                                          std::numeric_limits<std::uint64_t>::max())
            return {diagnostic("presentation.snapshot_revision_exhausted",
                               "Dialogue cue presentation revision space is exhausted")};
        const auto source_revision = m_current_publication->presentation.revision;
        const auto target_revision =
            core::PresentationSnapshotRevision::from_number(source_revision.number() + 1);
        auto target_snapshot = m_current_publication->presentation;
        target_snapshot.revision = target_revision;

        std::optional<core::PresentationOperation> operation;
        bool cue_skippable = false;
        if (const auto* gesture = std::get_if<core::compiled::DialogueGestureCue>(&cue)) {
            cue_skippable = gesture->skippable;
            const auto instance = core::StrongId<core::ScopedActorInstanceTag>::create(
                "dialogue-" + std::to_string(frame->frame_id.number()) + "-" +
                gesture->slot_id.text());
            if (!instance)
                return instance.error();
            const core::ActorPresentationKey actor{core::ScopedActorKey{*instance.value_if()}};
            auto built = core::make_character_gesture_operation(
                m_project, m_current_publication->presentation, actor, gesture->gesture_id,
                core::PresentationOperationId::from_number(m_next_presentation_id++),
                completion
                    ? std::optional{core::PresentationFlowCompletion{frame->frame_id, *completion}}
                    : std::nullopt,
                gesture->skippable);
            if (!built)
                return std::move(built).error();
            built.value_if()->common.revisions = {source_revision, target_revision};
            built.value_if()->audio_owner =
                core::DialoguePresentationOwner{frame->frame_id, frame->dialogue};
            operation = std::move(*built.value_if());
        } else if (const auto* camera = std::get_if<core::compiled::DialogueCameraCue>(&cue)) {
            const auto operation_id =
                core::PresentationOperationId::from_number(m_next_presentation_id++);
            const auto make_common = [&](std::uint64_t duration_ms, bool skippable) {
                cue_skippable = skippable;
                return core::FinitePresentationOperationCommon{
                    operation_id,
                    std::chrono::milliseconds{static_cast<std::int64_t>(duration_ms)},
                    skippable,
                    core::LayoutClockDomain::Gameplay,
                    {source_revision, target_revision},
                    core::PresentationEasing::Linear};
            };
            operation = std::visit(
                [&](const auto& emphasis) -> core::PresentationOperation {
                    using E = std::decay_t<decltype(emphasis)>;
                    const auto common = make_common(emphasis.duration_ms, emphasis.skippable);
                    const auto completed =
                        completion ? std::optional{core::PresentationFlowCompletion{frame->frame_id,
                                                                                    *completion}}
                                   : std::nullopt;
                    if constexpr (std::is_same_v<E, core::compiled::DialogueCameraShakeEmphasis>)
                        return core::CameraShakeOperation{
                            common, {}, emphasis.amplitude, emphasis.frequency_hz, completed};
                    else if constexpr (std::is_same_v<E,
                                                      core::compiled::DialogueCameraPunchEmphasis>)
                        return core::CameraPunchOperation{common,
                                                          {},
                                                          emphasis.translation,
                                                          emphasis.zoom_delta,
                                                          emphasis.rotation_degrees,
                                                          completed};
                    else
                        return core::CameraFlashOperation{
                            common, {}, emphasis.color, emphasis.opacity, completed};
                },
                camera->emphasis);
        }
        if (!operation)
            continue;
        auto reconciled = m_presentation.reconcile_snapshot(target_snapshot);
        if (!reconciled)
            return std::move(reconciled).error();
        m_current_publication->presentation = target_snapshot;
        auto accepted = accept_presentation(*operation);
        if (!accepted)
            return std::move(accepted).error();
        if (completion) {
            const auto operation_id =
                operation->visit([](const auto& value) { return value.common.id; });
            m_pending_presentation =
                PendingPresentationCompletion{operation_id, frame->frame_id, *completion, false};
            m_dialogue_presentation_wait = DialoguePresentationWait{
                {frame->frame_id, frame->dialogue, input.segment, input.progress, input.skipping,
                 input.page, input.keeps_voice},
                *completion,
                operation_id,
                cue_skippable};
            return {};
        }
    }

    if (frame->position.reveal_progress < input.progress ||
        (input.page && *input.page != frame->position.reveal_page)) {
        auto advanced = m_kernel->flow().advance_dialogue_reveal(
            frame->dialogue, frame->position, frame->position.next_cue, input.progress, input.page);
        if (!advanced)
            return std::move(advanced).error();
        record_structural_mutation();
    }
    return {};
}
core::Diagnostics
RuntimeSession::Impl::stop_line_voices(const core::FlowFrameId& owner,
                                       const std::vector<core::AudioOperationId>& operations)
{
    core::Diagnostics diagnostics;
    const auto* frame =
        m_kernel->state().flow_stack().empty()
            ? nullptr
            : std::get_if<core::DialogueFrame>(&m_kernel->state().flow_stack().back());
    if (frame == nullptr || frame->frame_id != owner)
        return diagnostics;
    for (const auto operation : operations) {
        const core::AudioOperation stop{
            .id = core::AudioOperationId::from_number(m_next_audio_id++),
            .action = core::compiled::AudioAction::Stop,
            .purpose = core::compiled::AudioPurpose::Voice,
            .audio_owner = core::DialoguePresentationOwner{owner, frame->dialogue},
            .asset = std::nullopt,
            .completion_owner = std::nullopt,
            .completion = std::nullopt,
            .target = core::AudioPlaybackOperationTarget{operation}};
        auto accepted = accept_audio(stop);
        if (!accepted)
            core::append_diagnostics(diagnostics, std::move(accepted).error());
    }
    return diagnostics;
}

bool RuntimeSession::Impl::dialogue_line_interruptible() const noexcept
{
    if (m_pending_operation_publication || m_dialogue_filter_resume)
        return false;
    if (m_dialogue_presentation_wait && !m_dialogue_presentation_wait->skippable)
        return false;
    if (m_dialogue_audio_wait) {
        const bool awaiting_voice =
            m_pending_audio && m_pending_audio->purpose == core::compiled::AudioPurpose::Voice;
        if (!awaiting_voice)
            return false;
    }
    return true;
}

bool RuntimeSession::Impl::try_dialogue_interrupt_from_layout_signal(
    const core::LayoutSignalInput& input, WorkResult& result)
{
    if (m_kernel->state().flow_stack().empty())
        return false;
    const auto* frame = std::get_if<core::DialogueFrame>(&m_kernel->state().flow_stack().back());
    if (frame == nullptr)
        return false;
    const auto* definition = m_project.find_dialogue(frame->dialogue);
    if (definition == nullptr || definition->interrupts.empty())
        return false;
    const auto& mounted = m_kernel->state().mounted_layouts();
    const auto found_mount =
        std::ranges::find_if(mounted, [&](const core::DesiredMountedLayout& m) {
            return m.owner == input.owner && m.key == input.key && m.occurrence &&
                   *m.occurrence == input.occurrence;
        });
    if (found_mount == mounted.end())
        return false;

    const core::compiled::DialogueInterruptDefinition* matched = nullptr;
    for (const auto& interrupt : definition->interrupts) {
        const bool has_source = std::ranges::any_of(
            interrupt.sources, [&](const core::compiled::DialogueInterruptSource& source) {
                const auto* signal_source =
                    std::get_if<core::compiled::DialogueInterruptLayoutSignalSource>(&source);
                return signal_source && signal_source->layout == found_mount->layout &&
                       signal_source->signal == input.signal;
            });
        if (has_source) {
            matched = &interrupt;
            break;
        }
    }
    if (matched == nullptr)
        return false;

    const auto* active = active_blocker<core::InputFlowBlocker>(*m_kernel);
    if (!active || !core::FlowExecutor::dialogue_line_waiting(m_kernel->state(), active->owner,
                                                              active->handle)) {
        result.disposition = RuntimeInputDisposition::Unhandled;
        return true;
    }

    std::vector<core::InterruptPayloadInput> payload;
    payload.reserve(matched->payload.size());
    for (const auto& declared : matched->payload) {
        const auto field =
            std::ranges::find_if(input.fields, [&](const core::LayoutSignalFieldValue& candidate) {
                return candidate.field.text() == declared.id.text();
            });
        if (field == input.fields.end()) {
            result.disposition = RuntimeInputDisposition::Unhandled;
            auto warning =
                diagnostic("runtime.invalid_interrupt_payload",
                           "Layout Signal is missing declared interrupt payload field '" +
                               declared.id.text() + "'");
            warning.severity = core::ErrorSeverity::Warning;
            result.diagnostics.push_back(std::move(warning));
            return true;
        }
        payload.push_back({declared.id, field->value});
    }

    bool dismiss_source = false;
    const core::DialogueInterruptInput interrupt_input{
        matched->id, std::move(payload),
        core::DialogueLineOccurrence{active->owner, active->handle}};
    leave_dialogue_line(interrupt_input, result, &dismiss_source);
    if (result.disposition == RuntimeInputDisposition::Handled && dismiss_source) {
        auto dismissed = m_kernel->state().remove_mounted_layout(input.key, input.owner);
        if (!dismissed)
            core::append_diagnostics(result.diagnostics, std::move(dismissed).error());
    }
    return true;
}

template<class Input>
void RuntimeSession::Impl::leave_dialogue_line(const Input& input, WorkResult& result,
                                               bool* dismiss_source)
{
    result.disposition = RuntimeInputDisposition::Unhandled;
    if (dismiss_source)
        *dismiss_source = false;
    const auto* active = active_blocker<core::InputFlowBlocker>(*m_kernel);
    if (!active || !dialogue_line_interruptible() ||
        !core::FlowExecutor::dialogue_line_waiting(m_kernel->state(), active->owner,
                                                   active->handle) ||
        (input.occurrence &&
         (input.occurrence->frame != active->owner || input.occurrence->wait != active->handle)))
        return;
    const bool awaiting_voice = m_dialogue_audio_wait && m_pending_audio &&
                                m_pending_audio->purpose == core::compiled::AudioPurpose::Voice;

    const auto reject = [&result](core::Diagnostics diagnostics) {
        for (auto& value : diagnostics)
            value.severity = core::ErrorSeverity::Warning;
        core::append_diagnostics(result.diagnostics, std::move(diagnostics));
    };
    const auto blocker = *active;
    const auto voices = current_line_voice_operations();
    std::vector<core::AudioOperationId> operations{voices.begin(), voices.end()};
    auto left = core::Result<void, core::Diagnostics>::success();
    bool accepted_dismiss_source = false;
    if constexpr (std::is_same_v<Input, core::DialogueInterruptInput>) {
        auto selected = m_kernel->select_dialogue_interrupt(input.interrupt, input.payload);
        if (!selected)
            return reject(std::move(selected).error());
        if (!*selected.value_if())
            return;
        accepted_dismiss_source = (*selected.value_if())->dismiss_source;
        left = m_kernel->flow().interrupt_dialogue_line(
            blocker.owner, blocker.handle, std::move((*selected.value_if())->interrupt));
    } else {
        auto destination = m_kernel->select_statement(input.direction);
        if (!destination)
            return reject(std::move(destination).error());
        if (!*destination.value_if())
            return;
        left = m_kernel->flow().navigate_dialogue_line(blocker.owner, blocker.handle,
                                                       **destination.value_if());
    }
    if (!left)
        return reject(std::move(left).error());

    result.disposition = RuntimeInputDisposition::Handled;
    if (dismiss_source)
        *dismiss_source = accepted_dismiss_source;
    if (m_dialogue_presentation_wait) {
        const auto operation = m_dialogue_presentation_wait->operation;
        if (operation)
            m_presentation.skip_presentation_operation(*operation);
        if (m_pending_presentation && m_pending_presentation->operation == operation)
            m_pending_presentation.reset();
        m_dialogue_presentation_wait.reset();
    }
    if (awaiting_voice) {
        m_abandoned_audio.push_back(m_pending_audio->id);
        m_pending_audio.reset();
    }
    m_dialogue_audio_wait.reset();
    m_pending_locale_cue_reconciliation.reset();
    if (m_dialogue_voice_state && m_dialogue_voice_state->frame == blocker.owner) {
        if (m_dialogue_voice_state->active) {
            const auto& active_voice = *m_dialogue_voice_state->active;
            if (active_voice.wait_for_completion && active_voice.operation.completion_owner &&
                active_voice.operation.completion) {
                m_stopped_dialogue_voice_completions.push_back(
                    {active_voice.operation.id, *active_voice.operation.completion_owner,
                     *active_voice.operation.completion});
            }
            if (std::ranges::find(operations, active_voice.operation.id) == operations.end())
                operations.push_back(active_voice.operation.id);
        }
        m_dialogue_voice_state.reset();
    }
    record_structural_mutation();
    result.diagnostics = stop_line_voices(blocker.owner, operations);
    if (!has_blocking_diagnostic(result.diagnostics))
        core::append_diagnostics(result.diagnostics,
                                 run_kernel(result.events, result.observations));
}

template void RuntimeSession::Impl::leave_dialogue_line(const core::DialogueInterruptInput&,
                                                        WorkResult&, bool*);
template void RuntimeSession::Impl::leave_dialogue_line(const core::StatementNavigationInput&,
                                                        WorkResult&, bool*);

RuntimeDispatchResult RuntimeSession::Impl::commit_locale(std::string locale)
{
    assert_owner_thread();
    runtime::RuntimeDispatchResult result;
    if (m_dispatch_active) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics.push_back(diagnostic("runtime.reentrant_locale_commit",
                                                "Runtime locale cannot commit during dispatch"));
        return result;
    }
    const auto supported = std::ranges::find_if(
        m_project.localization().locales, [&](const core::compiled::LocaleDefinition& candidate) {
            return candidate.supported && candidate.locale == locale;
        });
    if (supported == m_project.localization().locales.end()) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics.push_back(diagnostic(
            "runtime.locale_unsupported", "Requested locale is not a packaged Supported locale"));
        return result;
    }
    if (locale == m_runtime_locale) {
        result.disposition = runtime::RuntimeInputDisposition::Handled;
        return result;
    }

    const auto previous_locale = m_runtime_locale;
    const auto previous_presented_text = m_kernel->state().presented_text();
    const auto previous_active_choice = m_kernel->state().active_choice();
    const auto previous_text_log = m_kernel->state().text_log();
    m_pending_locale_cue_reconciliation.reset();
    m_dispatch_active = true;
    m_transaction_budget_outcome = {};
    m_session_replacement_request.reset();
    m_runtime_locale = std::move(locale);
    m_scripts.set_runtime_locale(m_runtime_locale);

    const core::MessageRealizer realizer(m_project.localization());
    const auto realize_occurrence = [&](const core::CapturedMessageOccurrence& occurrence,
                                        core::TextMarkup markup =
                                            core::TextMarkup::Plain) -> std::optional<std::string> {
        const auto realized = realizer.realize(
            {occurrence.message_id, m_runtime_locale, occurrence.arguments, markup});
        return realized ? std::optional<std::string>{realized->text} : std::nullopt;
    };

    if (auto presented = m_kernel->state().presented_text();
        presented && presented->localized_message) {
        if (auto text = realize_occurrence(*presented->localized_message, presented->markup)) {
            presented->text = std::move(*text);
            auto refreshed = m_kernel->state().present_text(m_project, *presented);
            if (!refreshed)
                core::append_diagnostics(result.diagnostics, std::move(refreshed).error());
        } else {
            result.diagnostics.push_back(
                diagnostic("runtime.localized_message_unavailable",
                           "Active localized text could not be realized for the requested locale"));
        }
    }

    if (result.diagnostics.empty() && m_kernel->state().active_choice()) {
        auto choice = *m_kernel->state().active_choice();
        bool choice_ok = true;
        std::visit(
            [&](auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::SceneChoiceState>) {
                    if (value.localized_prompt) {
                        auto text = realize_occurrence(*value.localized_prompt);
                        if (text)
                            value.prompt = std::move(*text);
                        else
                            choice_ok = false;
                    }
                }
                for (auto& option : value.options) {
                    if (!option.localized_message)
                        continue;
                    auto text = [&] {
                        if constexpr (std::is_same_v<T, core::SceneChoiceState>)
                            return realize_occurrence(*option.localized_message);
                        else
                            return realize_occurrence(*option.localized_message, option.markup);
                    }();
                    if (text)
                        option.label = std::move(*text);
                    else
                        choice_ok = false;
                }
            },
            choice);
        if (!choice_ok) {
            result.diagnostics.push_back(diagnostic(
                "runtime.localized_choice_unavailable",
                "Active localized choice text could not be realized for the requested locale"));
        } else {
            auto refreshed = m_kernel->state().present_choice(m_project, std::move(choice));
            if (!refreshed)
                core::append_diagnostics(result.diagnostics, std::move(refreshed).error());
        }
    }

    if (result.diagnostics.empty()) {
        for (auto& entry : m_kernel->state().m_text_log) {
            if (!entry.localized_message)
                continue;
            auto text = realize_occurrence(*entry.localized_message, entry.markup);
            if (!text) {
                result.diagnostics.push_back(diagnostic(
                    "runtime.localized_text_log_unavailable",
                    "Localized Text Log entry could not be realized for the requested locale"));
                break;
            }
            entry.text = std::move(*text);
        }
    }

    if (result.diagnostics.empty() && !m_kernel->state().flow_stack().empty()) {
        if (auto* frame =
                std::get_if<core::DialogueFrame>(&m_kernel->state().flow_stack().back())) {
            const auto* line = core::find_dialogue_line(m_project, *frame);
            if (line &&
                frame->position.stage == core::DialogueFramePosition::Stage::ApplySegmentEffects)
                m_pending_locale_cue_reconciliation = core::AdvanceDialogueRevealInput{
                    frame->frame_id, frame->dialogue, *frame->position.segment,
                    frame->position.reveal_progress, false};
        }
    }

    m_force_publication = true;
    WorkResult work;
    if (result.diagnostics.empty())
        project_publication(work, result);
    core::append_diagnostics(result.diagnostics, settle_transaction());
    result.events = std::move(work.events);
    if (result.publication) {
        project_rollback_availability(result.publication->gameplay_ui);
        result.publication->observations.values.emplace_back(
            m_checkpoint_service.observation(m_kernel->state()));
    }
    if (!result.diagnostics.empty()) {
        m_runtime_locale = previous_locale;
        m_scripts.set_runtime_locale(m_runtime_locale);
        m_pending_locale_cue_reconciliation.reset();
        if (previous_presented_text)
            (void)m_kernel->state().present_text(m_project, *previous_presented_text);
        if (previous_active_choice)
            (void)m_kernel->state().present_choice(m_project, *previous_active_choice);
        m_kernel->state().m_text_log = previous_text_log;
        m_force_publication = true;
        result.publication.reset();
        result.disposition = runtime::RuntimeInputDisposition::Failed;
    } else {
        result.disposition = runtime::RuntimeInputDisposition::Handled;
        if (result.publication)
            m_current_publication = *result.publication;
    }
    result.budget = m_transaction_budget_outcome;
    m_transaction_impacts.clear();
    m_transaction_elapsed = std::chrono::milliseconds{0};
    m_dispatch_active = false;
    return result;
}
RuntimeDispatchResult RuntimeSession::Impl::reconcile_committed_locale_cues()
{
    assert_owner_thread();
    runtime::RuntimeDispatchResult result;
    if (m_dispatch_active) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics.push_back(
            diagnostic("runtime.reentrant_locale_cue_reconciliation",
                       "Locale cue reconciliation cannot run during dispatch"));
        return result;
    }
    if (!m_pending_locale_cue_reconciliation) {
        result.disposition = runtime::RuntimeInputDisposition::Handled;
        return result;
    }

    const auto input = *m_pending_locale_cue_reconciliation;
    m_pending_locale_cue_reconciliation.reset();
    m_dispatch_active = true;
    m_transaction_budget_outcome = {};
    m_session_replacement_request.reset();

    result.diagnostics = advance_dialogue_reveal(input);
    WorkResult work;
    if (result.diagnostics.empty())
        project_publication(work, result);
    core::append_diagnostics(result.diagnostics, settle_transaction());
    result.events = std::move(work.events);
    if (result.publication)
        result.publication->observations.values.emplace_back(
            m_checkpoint_service.observation(m_kernel->state()));
    if (result.diagnostics.empty()) {
        result.disposition = runtime::RuntimeInputDisposition::Handled;
        if (result.publication)
            m_current_publication = *result.publication;
    } else {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
    }
    result.budget = m_transaction_budget_outcome;
    m_transaction_impacts.clear();
    m_transaction_elapsed = std::chrono::milliseconds{0};
    m_dispatch_active = false;
    return result;
}

} // namespace noveltea::runtime
