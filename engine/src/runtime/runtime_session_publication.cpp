#include "runtime_session_internal.hpp"

namespace noveltea::runtime {
namespace {

ResidentActionPredictionCandidate
resident_action_candidate(const ResidentInteractionPredictionCandidate& candidate)
{
    return {.program = candidate.program,
            .verb = candidate.verb,
            .binding_count = candidate.binding_count,
            .primary = candidate.primary};
}

void append_prospective_navigation_context(FlowPredictionContext& context,
                                           const RuntimeWorld& world,
                                           const core::RoomId& current_room)
{
    const auto* source = world.resolved_configuration(current_room);
    if (source == nullptr)
        return;
    const auto has_hook = [](const core::compiled::RoomDefinition& room,
                             core::compiled::RoomScriptHookKind hook) {
        return std::ranges::any_of(room.script_hooks,
                                   [&](const auto& mapping) { return mapping.hook == hook; });
    };
    const bool source_hook = has_hook(*source, core::compiled::RoomScriptHookKind::CanLeave);
    for (const auto& exit : source->exits) {
        const auto* target = world.resolved_configuration(exit.target);
        if (target == nullptr)
            continue;
        context.prospective_room_entries.push_back(ProspectiveRoomEntryPredictionRoot{
            .source_room = current_room,
            .target_room = exit.target,
            .source_exit = exit.id,
            .source_can_leave = source->lifecycle.can_leave,
            .exit_condition = exit.condition,
            .target_can_enter = target->lifecycle.can_enter,
            .source_can_leave_hook_opaque = source_hook,
            .target_can_enter_hook_opaque =
                has_hook(*target, core::compiled::RoomScriptHookKind::CanEnter)});
    }
}

std::optional<core::PresentationFlowCompletion>
pending_completion(const PendingPresentationOperation& operation)
{
    return std::visit(
        [](const auto& value) -> std::optional<core::PresentationFlowCompletion> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, PendingRoomNavigationOperation>)
                return value.completion;
            else
                return value.completion;
        },
        operation);
}

std::optional<core::ScriptInvocationHandle>
pending_script(const PendingPresentationOperation& operation)
{
    return std::visit(
        [](const auto& value) -> std::optional<core::ScriptInvocationHandle> {
            if constexpr (requires { value.script; })
                return value.script;
            else
                return std::nullopt;
        },
        operation);
}

std::optional<core::PresentationOperation> materialize_operation(
    const PendingPresentationOperation& pending, core::PresentationOperationId operation,
    core::PresentationSnapshotRevision source, core::PresentationSnapshotRevision target)
{
    const core::PresentationRevisionBinding revisions{source, target};
    return std::visit(
        [&](const auto& value) -> std::optional<core::PresentationOperation> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, PendingSpatialCutOperation>) {
                return std::nullopt;
            } else {
                const core::FinitePresentationOperationCommon common{
                    operation, value.duration, value.skippable, core::LayoutClockDomain::Gameplay,
                    revisions};
                if constexpr (std::is_same_v<T, PendingSceneTransitionGroupOperation>) {
                    return core::SceneTransitionGroupOperation{common, value.kind, value.color,
                                                               value.completion};
                } else if constexpr (std::is_same_v<T, PendingRoomNavigationOperation>) {
                    if (value.kind == core::compiled::TransitionKind::Cut)
                        return std::nullopt;
                    return core::RoomNavigationTransitionOperation{
                        {common.id, common.duration, common.skippable, common.clock,
                         common.revisions, value.easing},
                        core::RoomNavigationOperationTarget{value.source_room, value.target_room},
                        value.kind,
                        value.color,
                        *value.completion,
                        value.material,
                        value.camera_stage,
                        value.camera_track};
                } else if constexpr (std::is_same_v<T, PendingBackgroundOperation>) {
                    return core::BackgroundPresentationOperation{
                        common, core::BackgroundOperationKind::CrossFade, value.completion};
                } else if constexpr (std::is_same_v<T, PendingActorOperation>) {
                    return core::ActorPresentationOperation{
                        common, {value.target}, value.kind, value.completion};
                } else if constexpr (std::is_same_v<T, PendingLayoutOperation>) {
                    return core::LayoutFinitePresentationOperation{common,
                                                                   {value.target, value.owner},
                                                                   core::LayoutOperationKind::Fade,
                                                                   value.completion};
                } else if constexpr (std::is_same_v<T, PendingMotionOperation>) {
                    auto motion_common = common;
                    motion_common.clock = value.playback.clock;
                    if (value.target_motion)
                        return core::TransitionMotionOperation{motion_common,  value.target,
                                                               value.motion,   *value.target_motion,
                                                               value.playback, value.completion};
                    return core::PlayMotionOperation{motion_common, value.target, value.motion,
                                                     value.playback, value.completion};
                } else if constexpr (std::is_same_v<T, PendingDirectTransformOperation>) {
                    auto transform_common = common;
                    transform_common.clock = value.clock;
                    transform_common.easing = value.easing;
                    return core::DirectTransformOperation{transform_common, value.target,
                                                          value.write, value.completion};
                } else if constexpr (std::is_same_v<T, PendingCameraSelectionOperation>) {
                    auto blend_common = common;
                    blend_common.clock = value.clock;
                    blend_common.easing = value.easing;
                    return core::CameraSelectionOperation{blend_common, value.target,
                                                          value.completion};
                } else if constexpr (std::is_same_v<T, PendingStageMotionOperation>) {
                    auto motion_common = common;
                    motion_common.clock = value.clock;
                    return core::StageMotionOperation{
                        motion_common,     value.target,     value.track, value.track_kind,
                        value.persistence, value.completion, value.serial};
                } else if constexpr (std::is_same_v<T, PendingCompositionInputOperation>) {
                    auto input_common = common;
                    input_common.clock = value.clock;
                    input_common.easing = value.easing;
                    return core::CompositionInputOperation{input_common, value.target, value.inputs,
                                                           value.completion};
                } else if constexpr (std::is_same_v<T, PendingPlayVideoOperation>) {
                    auto video_common = common;
                    video_common.skippable = value.skippable;
                    return core::PlayVideoOperation{video_common,       value.owner,
                                                    value.video,        value.audio_source,
                                                    value.audio_asset,  value.volume,
                                                    value.muted,        value.background_audio_mix,
                                                    value.presentation, value.completion,
                                                    value.identity,     value.initial_controls};
                } else {
                    auto material_common = common;
                    material_common.clock = value.clock == core::MaterialClockPolicy::Gameplay
                                                ? core::LayoutClockDomain::Gameplay
                                                : core::LayoutClockDomain::UnscaledPresentation;
                    material_common.easing = value.easing;
                    return core::MaterialParameterTransitionOperation{
                        material_common, value.target, value.source_value, value.target_value,
                        value.completion};
                }
            }
        },
        pending);
}

bool same_snapshot_value(const core::RuntimePresentationSnapshot& left,
                         const core::RuntimePresentationSnapshot& right)
{
    auto normalized_left = left;
    auto normalized_right = right;
    normalized_left.revision = core::PresentationSnapshotRevision::from_number(1);
    normalized_right.revision = core::PresentationSnapshotRevision::from_number(1);
    return normalized_left == normalized_right;
}

} // namespace

void RuntimeSession::Impl::project_publication(WorkResult& work,
                                               runtime::RuntimeDispatchResult& result)
{
    // An instruction-budget yield inside precommit must not publish a partial
    // destination or source visual state containing speculative writes.
    if (m_kernel->room_precommit_active() ||
        (m_pending_operation_publication && m_pending_operation_publication->room_navigation))
        return;
    if (m_transaction_impacts.contains(runtime::MutationImpact::RoomPresentationInvalidated) ||
        m_transaction_impacts.contains(runtime::MutationImpact::StructuralStateChanged) ||
        m_transaction_impacts.contains(runtime::MutationImpact::TimeStateChanged))
        m_kernel->invalidate_room_presentation();
    auto refreshed_room = m_kernel->refresh_room_presentation(m_runtime_locale);
    if (!refreshed_room) {
        core::append_diagnostics(result.diagnostics,
                                 as_diagnostics(std::move(refreshed_room).error()));
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        if (m_kernel->pending_presentation_operation())
            m_kernel->rollback_pending_presentation();
        return;
    }
    auto refreshed_stages = m_kernel->refresh_scene_stage_presentations(m_runtime_locale);
    if (!refreshed_stages) {
        core::append_diagnostics(result.diagnostics,
                                 as_diagnostics(std::move(refreshed_stages).error()));
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        if (m_kernel->pending_presentation_operation())
            m_kernel->rollback_pending_presentation();
        return;
    }
    auto view = m_kernel->runtime_ui_view(m_runtime_locale);
    if (!view) {
        core::append_diagnostics(result.diagnostics, as_diagnostics(std::move(view).error()));
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        if (m_kernel->pending_presentation_operation())
            m_kernel->rollback_pending_presentation();
        return;
    }
    auto gameplay_ui = std::move(*view.value_if());
    std::optional<std::string> required_room_description;
    auto room_diagnostics = m_kernel->take_room_presentation_diagnostics();
    // Directed Room Changes deliberately bypass false guards. Their warning
    // is observable but is not a failed Room presentation or a rollback.
    core::Diagnostics room_warnings;
    std::erase_if(room_diagnostics, [&](const core::Diagnostic& diagnostic) {
        if (diagnostic.severity != core::ErrorSeverity::Warning &&
            diagnostic.severity != core::ErrorSeverity::Info)
            return false;
        room_warnings.push_back(diagnostic);
        return true;
    });
    if (!room_warnings.empty() && m_kernel->state().room_visit())
        work.observations.emplace_back(core::RoomPresentationDiagnosticObservation{
            m_kernel->state().room_visit()->room, std::move(room_warnings)});
    const bool retain_previous_presentation = !room_diagnostics.empty();
    if (!room_diagnostics.empty()) {
        const auto& pending = m_kernel->pending_presentation_operation();
        if (pending && pending_is_room_navigation(*pending)) {
            core::append_diagnostics(result.diagnostics, std::move(room_diagnostics));
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            m_kernel->rollback_pending_presentation();
            return;
        }
        if (!m_current_publication || !m_kernel->state().room_visit()) {
            core::append_diagnostics(result.diagnostics, std::move(room_diagnostics));
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            return;
        }
        m_transaction_impacts.record(runtime::MutationImpact::ObservationInvalidated);
        work.observations.emplace_back(core::RoomPresentationDiagnosticObservation{
            m_kernel->state().room_visit()->room, std::move(room_diagnostics)});
        gameplay_ui = m_current_publication->gameplay_ui;
    } else {
        if (m_verb_menu_open && m_selection.size() == 1) {
            auto reference =
                m_kernel->command_builder_reference(m_selection.front(), m_runtime_locale);
            if (!reference) {
                core::append_diagnostics(result.diagnostics,
                                         as_diagnostics(std::move(reference).error()));
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                return;
            }
            const auto& target = *reference.value_if();
            if (!target.live || !target.available || !target.enabled || !target.visible) {
                (void)m_kernel->dismiss_verb_menu();
                m_selection.clear();
                m_verb_menu_open = false;
                m_interaction_trigger_context.reset();
                m_interaction_presentation_parent.reset();
                m_transaction_impacts.record(runtime::MutationImpact::GameplayUiInvalidated);
            }
        }
        gameplay_ui.selected_subjects = m_selection;
        gameplay_ui.verb_menu_open = m_verb_menu_open;
        gameplay_ui.verb_offers.clear();
        if (m_selection.size() == 1) {
            auto offers = m_kernel->verb_offers(m_selection.front(), m_runtime_locale);
            if (!offers) {
                core::append_diagnostics(result.diagnostics,
                                         as_diagnostics(std::move(offers).error()));
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                return;
            }
            gameplay_ui.verb_offers = std::move(*offers.value_if());
        }
        gameplay_ui.effective_gameplay_pause = m_effective_gameplay_pause;
        auto& pause_sources = gameplay_ui.effective_gameplay_pause.active_sources;
        std::erase_if(pause_sources, [](const core::GameplayPauseSource& source) {
            return source.kind == core::GameplayPauseSourceKind::ExplicitSession;
        });
        if (m_kernel->state().gameplay_paused()) {
            pause_sources.insert(pause_sources.begin(),
                                 {.kind = core::GameplayPauseSourceKind::ExplicitSession,
                                  .layout_instance = std::nullopt});
        }
        gameplay_ui.effective_gameplay_pause.paused = !pause_sources.empty();
        if (gameplay_ui.room) {
            const RoomDescriptionVisit visit{gameplay_ui.room->room, gameplay_ui.room->visits};
            if (!m_room_description_visit || *m_room_description_visit != visit) {
                m_room_description_visit = visit;
                m_room_description_visible = !gameplay_ui.room->description.empty();
            }
            const bool room_transition_active = !m_kernel->state().flow_stack().empty() &&
                                                std::holds_alternative<core::RoomTransitionFrame>(
                                                    m_kernel->state().flow_stack().front());
            // Keep the newly committed Room description pending while its lifecycle/visual
            // transition is still active. Suppressing the published copy must not consume the
            // per-visit description before the settled Room publication can display it.
            if (m_room_description_visible)
                required_room_description = gameplay_ui.room->description;
            if (!m_room_description_visible || room_transition_active)
                gameplay_ui.room->description.clear();
        }
        const bool has_choice = (gameplay_ui.scene && gameplay_ui.scene->choice) ||
                                (gameplay_ui.dialogue && gameplay_ui.dialogue->choice);
        const bool room_transition_active = !m_kernel->state().flow_stack().empty() &&
                                            std::holds_alternative<core::RoomTransitionFrame>(
                                                m_kernel->state().flow_stack().front());
        const bool room_description_pending =
            gameplay_ui.room && m_room_description_visible && !room_transition_active;
        gameplay_ui.can_continue =
            ((active_blocker<core::InputFlowBlocker>(*m_kernel) != nullptr && !has_choice) ||
             room_description_pending) &&
            !m_dialogue_audio_wait && !m_dialogue_presentation_wait &&
            !synchronized_dialogue_voice_requires_completion();
        if (gameplay_ui.dialogue) {
            m_kernel->populate_dialogue_controls(*gameplay_ui.dialogue, m_runtime_locale);
            if (!dialogue_line_interruptible()) {
                gameplay_ui.dialogue->can_navigate_previous = false;
                gameplay_ui.dialogue->can_navigate_next = false;
                for (auto& interrupt : gameplay_ui.dialogue->interrupts)
                    interrupt.enabled = false;
            }
        }
    }

    if (m_command_builder) {
        const bool owner_alive = gameplay_ui.mode == "room" && gameplay_ui.room &&
                                 m_command_builder->room &&
                                 gameplay_ui.room->room == *m_command_builder->room &&
                                 m_kernel->state().flow_stack().empty();
        if (!owner_alive) {
            m_command_builder.reset();
            m_transaction_impacts.record(runtime::MutationImpact::GameplayUiInvalidated);
        }
    }
    if (m_command_builder) {
        gameplay_ui.command_builder.active = true;
        gameplay_ui.command_builder.occurrence = m_command_builder->occurrence;
        gameplay_ui.command_builder.capture_revision = m_command_builder->capture_revision;
        gameplay_ui.command_builder.captured_subject = m_command_builder->captured_subject;
        for (const auto& subject : m_command_builder->watched_subjects) {
            auto watched = m_kernel->command_builder_reference(subject, m_runtime_locale);
            if (!watched) {
                core::append_diagnostics(result.diagnostics,
                                         as_diagnostics(std::move(watched).error()));
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                return;
            }
            gameplay_ui.command_builder.watched.push_back(std::move(*watched.value_if()));
        }
    }
    m_script_view = gameplay_ui;

    const auto* room_resolution = m_kernel->room_presentation();
    if (!m_kernel->pending_presentation_operation() &&
        !m_presentation.has_active_visual_operation())
        m_kernel->state().release_stage_blur_reservations();
    core::StageProjectionTransaction stages{m_stage_occurrences};
    const auto* activity_source = m_kernel->pending_presentation_source_state();
    const bool entering_activity = activity_source && activity_preentry(*activity_source) &&
                                   active_blocker<core::StageActivityFlowBlocker>(*m_kernel);
    const auto rollback_activity_admission = [&] {
        if (!entering_activity)
            return;
        auto failed = m_kernel->fail_stage_activity_entry();
        if (!failed) {
            core::append_diagnostics(result.diagnostics, std::move(failed).error());
            m_checkpoint_service.fail_deferred_activity_save();
        }
        record_structural_mutation();
        m_force_publication = true;
    };
    core::Result<core::RuntimePresentationSnapshot, core::Diagnostics> presentation =
        retain_previous_presentation && m_current_publication
            ? core::Result<core::RuntimePresentationSnapshot, core::Diagnostics>::success(
                  m_current_publication->presentation)
            : m_presentation_model.project(
                  m_project, m_kernel->world(), m_kernel->state(),
                  room_resolution == nullptr ? nullptr : &room_resolution->presentation,
                  &m_kernel->scene_stage_presentations(), &stages, m_runtime_locale,
                  live_line_voice_position());
    if (!presentation) {
        core::append_diagnostics(result.diagnostics, std::move(presentation).error());
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        if (m_kernel->pending_presentation_operation())
            m_kernel->rollback_pending_presentation();
        rollback_activity_admission();
        return;
    }

    runtime::RuntimeObservationSnapshot observations{work.observations};

    auto presentation_value = std::move(*presentation.value_if());
    const auto& pending = m_kernel->pending_presentation_operation();
    std::optional<core::RuntimePresentationSnapshot> source_snapshot;
    const bool cold_cut = pending && !m_current_publication &&
                          pending_is_room_navigation(*pending) &&
                          pending_is_untimed_publication(*pending);
    if (pending && !cold_cut) {
        if (m_current_publication) {
            source_snapshot = m_current_publication->presentation;
        } else {
            const auto* source_state = m_kernel->pending_presentation_source_state();
            if (source_state == nullptr) {
                result.diagnostics.push_back(
                    diagnostic("runtime.presentation_source_missing",
                               "Finite presentation operation has no rollback/source state"));
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                m_kernel->rollback_pending_presentation();
                return;
            }
            const auto* source_room = m_kernel->pending_presentation_source_room();
            core::StageProjectionTransaction source_stages{m_stage_occurrences};
            auto projected_source = m_presentation_model.project(
                m_project, m_kernel->world(), *source_state,
                source_room == nullptr ? nullptr : &source_room->presentation,
                std::holds_alternative<PendingSpatialCutOperation>(*pending) ||
                        std::holds_alternative<PendingCompositionInputOperation>(*pending)
                    ? &m_kernel->scene_stage_presentations()
                    : nullptr,
                &source_stages, m_runtime_locale, live_line_voice_position());
            if (!projected_source) {
                core::append_diagnostics(result.diagnostics, std::move(projected_source).error());
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                m_kernel->rollback_pending_presentation();
                return;
            }
            source_snapshot = std::move(*projected_source.value_if());
            if (source_snapshot->text_and_choice.text) {
                const auto& text = *source_snapshot->text_and_choice.text;
                source_snapshot->text_and_choice.active_text_body =
                    text.markup == core::TextMarkup::ActiveText
                        ? text.text
                        : core::escape_rich_text_literal(text.text);
            } else if (source_room) {
                source_snapshot->text_and_choice.active_text_body =
                    source_room->view.description_markup == core::TextMarkup::ActiveText
                        ? source_room->view.description
                        : core::escape_rich_text_literal(source_room->view.description);
            }
            if (source_stages.candidate) {
                source_snapshot->stages = std::make_shared<const core::StageSnapshot>(
                    source_stages.candidate->snapshot());
                // The unpublished source baseline is the one this operation hands off.
                for (const auto& stage : source_stages.candidate->snapshot().stages)
                    m_kernel->state().seed_outgoing_inherited_camera(stage);
                // A first-operation predecessor is not yet in the committed registry.
                // Prepare its destination from that registry to preserve live node lineage.
                core::StageProjectionTransaction destination_stages{*source_stages.candidate};
                auto projected_destination = m_presentation_model.project(
                    m_project, m_kernel->world(), m_kernel->state(),
                    room_resolution == nullptr ? nullptr : &room_resolution->presentation,
                    &m_kernel->scene_stage_presentations(), &destination_stages, m_runtime_locale,
                    live_line_voice_position());
                if (!projected_destination) {
                    core::append_diagnostics(result.diagnostics,
                                             std::move(projected_destination).error());
                    result.disposition = runtime::RuntimeInputDisposition::Failed;
                    m_kernel->rollback_pending_presentation();
                    return;
                }
                presentation_value = std::move(projected_destination).value();
                stages.candidate = std::move(destination_stages.candidate);
                stages.missing_desired = std::move(destination_stages.missing_desired);
                stages.missing_desired_motion =
                    std::move(destination_stages.missing_desired_motion);
            }
            source_snapshot->revision = core::PresentationSnapshotRevision::from_number(1);
            if (!pending_is_untimed_publication(*pending)) {
                auto reconciled_source = m_presentation.reconcile_snapshot(*source_snapshot);
                if (!reconciled_source) {
                    core::append_diagnostics(result.diagnostics,
                                             std::move(reconciled_source).error());
                    result.disposition = runtime::RuntimeInputDisposition::Failed;
                    m_kernel->rollback_pending_presentation();
                    return;
                }
            }
        }
    }

    const bool stage_changed =
        stages.candidate && stages.candidate->snapshot() != m_stage_occurrences.snapshot();
    // Seed authored clips only on a successfully reconciled mount. A stopped
    // occurrence retains its entry sequence and therefore never reseeds.
    core::ModelPlaybackState initial_model_playback;
    if (stages.candidate) {
        const auto& snapshot = stages.candidate->snapshot();
        for (const auto& [key, playback] : snapshot.model_playback) {
            if (m_kernel->state().model_playback_state().contains(key) ||
                (snapshot.activity && snapshot.activity->mount == key.mount) ||
                std::holds_alternative<core::ShellPresentationOwner>(key.mount.owner))
                continue;
            initial_model_playback.emplace(key, playback);
        }
    }
    auto published_stages = m_current_publication ? m_current_publication->stages : nullptr;
    if (source_snapshot && source_snapshot->stages && stages.candidate &&
        *source_snapshot->stages == stages.candidate->snapshot())
        published_stages = source_snapshot->stages;
    else if (stage_changed)
        published_stages =
            std::make_shared<const core::StageSnapshot>(stages.candidate->snapshot());
    presentation_value.stages = published_stages;

    // Match the ActiveText presenter selection before admission. The UI body
    // may be a localized Room description rather than a PresentedTextState.
    if (!retain_previous_presentation) {
        auto& body = presentation_value.text_and_choice.active_text_body;
        const auto encode = [](std::string value, core::TextMarkup markup) {
            return markup == core::TextMarkup::ActiveText ? value
                                                          : core::escape_rich_text_literal(value);
        };
        if (gameplay_ui.scene && gameplay_ui.scene->text)
            body = encode(gameplay_ui.scene->text->text, gameplay_ui.scene->text->markup);
        else if (gameplay_ui.dialogue && gameplay_ui.dialogue->line)
            body = encode(gameplay_ui.dialogue->line->text, gameplay_ui.dialogue->line->markup);
        else if (gameplay_ui.room)
            body = encode(required_room_description.value_or(std::string{}),
                          gameplay_ui.room->description_markup);
        else
            body.reset();
    }

    presentation_value.snap_audio_filters =
        m_transaction_snap_audio_filters &&
        result.disposition == runtime::RuntimeInputDisposition::Handled &&
        !has_blocking_diagnostic(result.diagnostics);
    bool presentation_changed = true;
    if (m_current_publication) {
        presentation_value.revision = m_current_publication->presentation.revision;
        presentation_changed = presentation_value != m_current_publication->presentation;
    } else if (source_snapshot) {
        presentation_value.revision = source_snapshot->revision;
        presentation_changed = !same_snapshot_value(presentation_value, *source_snapshot);
    }

    if (pending && !std::holds_alternative<PendingMotionOperation>(*pending) &&
        !std::holds_alternative<PendingStageMotionOperation>(*pending) &&
        !std::holds_alternative<PendingPlayVideoOperation>(*pending) &&
        !(std::holds_alternative<PendingCompositionInputOperation>(*pending) &&
          std::get<PendingCompositionInputOperation>(*pending).script) &&
        source_snapshot && !pending_is_room_navigation(*pending) &&
        same_snapshot_value(presentation_value, *source_snapshot)) {
        const auto completion = pending_completion(*pending);
        if (completion && m_dialogue_presentation_wait &&
            m_dialogue_presentation_wait->frame == completion->owner &&
            m_dialogue_presentation_wait->completion == completion->blocker) {
            // A Dialogue cue waits under the Line's input blocker, so the reveal resumes instead.
            const auto wait = *std::exchange(m_dialogue_presentation_wait, std::nullopt);
            m_dialogue_filter_resume = core::RuntimeInputMessage{core::AdvanceDialogueRevealInput{
                wait.frame, wait.dialogue, wait.segment, wait.target_progress, wait.skipping,
                wait.page, wait.keeps_voice}};
        } else if (const auto script = pending_script(*pending); completion && script) {
            // Nothing on screen changes, so the script goes on at once.
            auto resumed = m_kernel->resume_script(completion->owner, *script);
            if (!resumed) {
                core::append_diagnostics(result.diagnostics, as_diagnostics(resumed.error()));
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                // The rolled back Flow would still wait for the failed script.
                m_kernel->rollback_pending_presentation(true);
                return;
            }
            record_structural_mutation();
        } else if (completion) {
            auto completed = m_kernel->complete(completion->owner,
                                                core::AnyFlowBlockerHandle{completion->blocker});
            if (!completed) {
                core::append_diagnostics(result.diagnostics, std::move(completed).error());
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                m_kernel->rollback_pending_presentation();
                return;
            }
            record_structural_mutation();
        }
        m_kernel->commit_pending_presentation();
        finish_controller_recording(true);
        auto continued = run_kernel(work.events, work.observations);
        if (!continued.empty()) {
            core::append_diagnostics(result.diagnostics, std::move(continued));
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            return;
        }
        project_publication(work, result);
        return;
    }

    const bool changed =
        pending.has_value() || !m_current_publication || m_force_publication ||
        m_transaction_impacts.contains(runtime::MutationImpact::GameplayUiInvalidated) ||
        m_transaction_impacts.contains(runtime::MutationImpact::PresentationInvalidated) ||
        m_transaction_impacts.contains(runtime::MutationImpact::ObservationInvalidated) ||
        presentation_changed || stage_changed || !stages.missing_desired.empty() ||
        !stages.missing_desired_motion.empty();
    if (!changed)
        return;

    if (pending && !cold_cut) {
        if (!source_snapshot ||
            source_snapshot->revision.number() == std::numeric_limits<std::uint64_t>::max()) {
            result.diagnostics.push_back(
                diagnostic("presentation.snapshot_revision_exhausted",
                           "Runtime presentation snapshot revision space is exhausted"));
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            m_kernel->rollback_pending_presentation();
            return;
        }
        presentation_value.revision =
            core::PresentationSnapshotRevision::from_number(source_snapshot->revision.number() + 1);
    } else if (!m_current_publication) {
        // Restored cinematics are finite operations, which need a predecessor revision.
        presentation_value.revision = core::PresentationSnapshotRevision::from_number(
            m_kernel->state().cinematics().empty() ? 1 : 2);
    } else if (presentation_changed || stage_changed) {
        if (m_current_publication->presentation.revision.number() ==
            std::numeric_limits<std::uint64_t>::max()) {
            result.diagnostics.push_back(
                diagnostic("presentation.snapshot_revision_exhausted",
                           "Runtime presentation snapshot revision space is exhausted"));
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            return;
        }
        presentation_value.revision = core::PresentationSnapshotRevision::from_number(
            m_current_publication->presentation.revision.number() + 1);
    }

    const auto subsequent = m_next_publication_revision.next();
    if (!subsequent) {
        result.diagnostics.push_back(diagnostic("runtime.publication_revision_exhausted",
                                                "Runtime publication revision space is exhausted"));
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        if (pending)
            m_kernel->rollback_pending_presentation();
        return;
    }

    const bool preallocated_video =
        pending && std::holds_alternative<PendingPlayVideoOperation>(*pending) &&
        std::get<PendingPlayVideoOperation>(*pending).preallocated_operation.has_value();
    const auto operation_id =
        preallocated_video ? *std::get<PendingPlayVideoOperation>(*pending).preallocated_operation
                           : core::PresentationOperationId::from_number(m_next_presentation_id);
    auto reconciled =
        pending ? m_presentation.reconcile_operation_snapshot(presentation_value, operation_id)
                : m_presentation.reconcile_snapshot(presentation_value);
    if (!reconciled) {
        core::append_diagnostics(result.diagnostics, std::move(reconciled).error());
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        if (pending)
            m_kernel->rollback_pending_presentation();
        m_staged_cinematic.reset();
        m_dialogue_filter_resume.reset();
        rollback_activity_admission();
        return;
    }

    if (!m_active_playback_waits.empty() || !m_playback_subscriptions.empty())
        poll_playback_waits(result.diagnostics);

    bool continue_cut_navigation = false;
    m_kernel->state().clear_audio_filter_transitions();
    if (pending) {
        if (!preallocated_video)
            ++m_next_presentation_id;
        auto materialized_pending = *pending;
        if (auto* video = std::get_if<PendingPlayVideoOperation>(&materialized_pending);
            video && m_staged_cinematic && m_staged_cinematic->operation == operation_id) {
            video->volume = static_cast<double>(m_staged_cinematic->volume);
            video->muted = m_staged_cinematic->muted;
            video->initial_controls = m_staged_cinematic->controls;
        }
        auto operation = materialize_operation(
            materialized_pending, operation_id,
            source_snapshot ? source_snapshot->revision
                            : core::PresentationSnapshotRevision::from_number(0),
            presentation_value.revision);
        std::vector<core::PresentationOperation> operations;
        if (operation)
            operations.push_back(*operation);
        if (m_pending_controller_recording && source_snapshot) {
            for (const auto& fade : m_pending_controller_recording->layout_fades) {
                const auto lookup =
                    [&](const auto& snapshot) -> const core::PresentationMountedLayout* {
                    const auto found =
                        std::ranges::find_if(snapshot.layouts, [&](const auto& layout) {
                            return layout.key == fade.target && layout.owner == fade.owner;
                        });
                    return found == snapshot.layouts.end() ? nullptr : &*found;
                };
                const auto* before = lookup(*source_snapshot);
                const auto* after = lookup(presentation_value);
                if ((!before && !after) || (before && after && *before == *after))
                    continue;
                const auto id =
                    operations.empty()
                        ? operation_id
                        : core::PresentationOperationId::from_number(m_next_presentation_id++);
                auto finite = materialize_operation(
                    PendingPresentationOperation{PendingLayoutOperation{
                        fade.target, fade.owner, fade.duration, fade.skippable, std::nullopt}},
                    id, source_snapshot->revision, presentation_value.revision);
                operations.push_back(std::move(*finite));
            }
        }
        if (!operations.empty()) {
            auto accepted = operations.size() == 1 ? accept_presentation(operations.front())
                                                   : m_presentation.accept_group(operations);
            if (accepted && !accepted.value().accepted)
                accepted =
                    core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
                        {diagnostic("runtime.presentation_rejected",
                                    "Presentation service rejected the operation group")});
            if (!accepted) {
                core::append_diagnostics(result.diagnostics, std::move(accepted).error());
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                m_kernel->rollback_pending_presentation();
                m_staged_cinematic.reset();
                auto restored = m_presentation.reconcile_snapshot(*source_snapshot);
                if (!restored)
                    core::append_diagnostics(result.diagnostics, std::move(restored).error());
                return;
            }
        }
        const bool awaiting_admission = m_presentation.operation_publication_pending(operation_id);
        continue_cut_navigation = !awaiting_admission && pending_is_room_navigation(*pending) &&
                                  pending_is_untimed_publication(*pending);
        if (awaiting_admission) {
            m_pending_operation_publication =
                PendingOperationPublication{operation_id,
                                            std::move(m_current_publication),
                                            std::nullopt,
                                            m_pending_presentation,
                                            m_last_checkpoint_observation,
                                            pending_is_untimed_publication(*pending),
                                            pending_is_room_navigation(*pending)};
        }
        if (const auto completion = pending_completion(*pending)) {
            m_pending_presentation = PendingPresentationCompletion{
                operation_id, completion->owner, completion->blocker,
                pending_is_room_navigation(*pending),
                std::holds_alternative<PendingPlayVideoOperation>(*pending)
                    ? std::optional<core::AssetId>{std::get<PendingPlayVideoOperation>(*pending)
                                                       .video}
                    : std::nullopt};
            if (m_dialogue_presentation_wait &&
                m_dialogue_presentation_wait->frame == completion->owner &&
                m_dialogue_presentation_wait->completion == completion->blocker)
                m_dialogue_presentation_wait->operation = operation_id;
            m_pending_presentation->script = pending_script(*pending);
            if (std::holds_alternative<PendingPlayVideoOperation>(*pending))
                record_scene_event_presentation_operation(operation_id);
        } else if (!operations.empty()) {
            record_scene_event_presentation_operation(operation_id);
        }
        if (operation)
            if (const auto* video = operation->get_if<core::PlayVideoOperation>())
                record_active_cinematic(*video);
        if (m_staged_cinematic && m_staged_cinematic->operation == operation_id)
            m_staged_cinematic.reset();
        // The host may have rebound or reset its realization backend since this source revision was
        // published. Re-prime the exact predecessor before every finite operation.
        if (!operations.empty())
            result.presentation_predecessor = *source_snapshot;
        for (const auto& [key, playback] : initial_model_playback) {
            auto seeded = m_kernel->state().set_model_playback(m_project, key, playback);
            if (!seeded) {
                core::append_diagnostics(result.diagnostics, std::move(seeded).error());
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                m_kernel->rollback_pending_presentation();
                return;
            }
        }
        if (published_stages &&
            m_kernel->state().m_model_motion_phases != published_stages->model_motion_phases) {
            m_kernel->state().m_model_motion_phases = published_stages->model_motion_phases;
            record_structural_mutation();
        }
        if (stages.candidate &&
            m_kernel->state().adopt_inherited_stage_cameras(stages.candidate->snapshot()))
            record_structural_mutation();
        m_kernel->commit_pending_presentation(awaiting_admission);
        if (!awaiting_admission)
            finish_controller_recording(true);
    } else if (!initial_model_playback.empty()) {
        auto seeded_state = m_kernel->state();
        for (const auto& [key, playback] : initial_model_playback) {
            auto seeded = seeded_state.set_model_playback(m_project, key, playback);
            if (!seeded) {
                core::append_diagnostics(result.diagnostics, std::move(seeded).error());
                result.disposition = runtime::RuntimeInputDisposition::Failed;
                return;
            }
        }
        m_kernel->state() = std::move(seeded_state);
    }
    if (!pending && !m_current_publication)
        admit_restored_cinematics(
            {core::PresentationSnapshotRevision::from_number(1), presentation_value.revision},
            result.diagnostics);
    if (!pending && published_stages &&
        m_kernel->state().m_model_motion_phases != published_stages->model_motion_phases) {
        m_kernel->state().m_model_motion_phases = published_stages->model_motion_phases;
        record_structural_mutation();
    }
    if (!pending && stages.candidate &&
        m_kernel->state().adopt_inherited_stage_cameras(stages.candidate->snapshot()))
        record_structural_mutation();
    if (!initial_model_playback.empty())
        record_structural_mutation();

    std::vector<runtime::RuntimeGameplayInstanceSnapshot> gameplay_instances;
    const auto& session_state = m_kernel->state();
    gameplay_instances.reserve(session_state.runtime_rooms().size() +
                               session_state.runtime_characters().size() +
                               session_state.runtime_interactables().size());
    for (const auto& instance : session_state.runtime_rooms())
        gameplay_instances.push_back(runtime::RuntimeGameplayInstanceSnapshot{
            core::GameplayInstanceRef{instance.id}, instance.declared, instance.provenance});
    for (const auto& instance : session_state.runtime_characters())
        gameplay_instances.push_back(runtime::RuntimeGameplayInstanceSnapshot{
            core::GameplayInstanceRef{instance.id}, instance.declared, instance.provenance});
    for (const auto& instance : session_state.runtime_interactables())
        gameplay_instances.push_back(runtime::RuntimeGameplayInstanceSnapshot{
            core::GameplayInstanceRef{instance.id}, instance.declared, instance.provenance});

    std::optional<runtime::RuntimeSceneExecutionSnapshot> active_scene;
    std::optional<runtime::RuntimeDialogueExecutionSnapshot> active_dialogue;
    std::optional<runtime::ActiveInteractionPredictionRoot> active_interaction_prediction;
    std::optional<runtime::ActiveRoomTransitionPredictionRoot> active_room_transition_prediction;
    if (!session_state.flow_stack().empty()) {
        if (const auto* scene = std::get_if<core::SceneFrame>(&session_state.flow_stack().back()))
            active_scene = runtime::RuntimeSceneExecutionSnapshot{scene->scene, scene->position};
        else if (const auto* dialogue =
                     std::get_if<core::DialogueFrame>(&session_state.flow_stack().back()))
            active_dialogue =
                runtime::RuntimeDialogueExecutionSnapshot{dialogue->dialogue, dialogue->position};
        else if (const auto* interaction =
                     std::get_if<core::InteractionFrame>(&session_state.flow_stack().back())) {
            active_interaction_prediction =
                runtime::ActiveInteractionPredictionRoot{interaction->program,
                                                         interaction->position,
                                                         interaction->invocation.bindings,
                                                         interaction->command_results,
                                                         {}};
        } else if (const auto* transition =
                       std::get_if<core::RoomTransitionFrame>(&session_state.flow_stack().back())) {
            active_room_transition_prediction = runtime::ActiveRoomTransitionPredictionRoot{
                .source_room = transition->source_room,
                .target_room = transition->target_room,
                .source_exit =
                    transition->selected_exit
                        ? std::optional<core::RoomExitId>{transition->selected_exit->exit_id}
                        : std::nullopt,
                .stage = transition->position.stage,
                .command_id = m_kernel->room_transition_command_id(*transition),
                .awaiting_completion = transition->position.awaiting_completion,
                .command_results = transition->command_results,
                .condition_facts = {}};
        }
    }

    std::vector<runtime::ActiveScenePredictionRoot> detached_scene_predictions;
    std::vector<runtime::ActiveDialoguePredictionRoot> detached_dialogue_predictions;
    std::vector<runtime::ActiveScenePredictionRoot> detached_suspended_scene_predictions;
    std::vector<runtime::ActiveDialoguePredictionRoot> detached_suspended_dialogue_predictions;
    detached_scene_predictions.reserve(session_state.detached_flow_executions().size());
    detached_dialogue_predictions.reserve(session_state.detached_flow_executions().size());
    for (const auto& detached : session_state.detached_flow_executions()) {
        if (detached.context.flow_stack.empty())
            continue;
        const auto& top = detached.context.flow_stack.back();
        if (const auto* scene = std::get_if<core::SceneFrame>(&top))
            detached_scene_predictions.push_back({scene->scene, scene->position});
        else if (const auto* dialogue = std::get_if<core::DialogueFrame>(&top))
            detached_dialogue_predictions.push_back({dialogue->dialogue, dialogue->position});
        if (detached.context.flow_stack.size() <= 1)
            continue;
        detached_suspended_scene_predictions.reserve(detached_suspended_scene_predictions.size() +
                                                     detached.context.flow_stack.size() - 1);
        detached_suspended_dialogue_predictions.reserve(
            detached_suspended_dialogue_predictions.size() + detached.context.flow_stack.size() -
            1);
        for (std::size_t index = 0; index + 1 < detached.context.flow_stack.size(); ++index) {
            const auto& frame = detached.context.flow_stack[index];
            if (const auto* scene = std::get_if<core::SceneFrame>(&frame))
                detached_suspended_scene_predictions.push_back({scene->scene, scene->position});
            else if (const auto* dialogue = std::get_if<core::DialogueFrame>(&frame))
                detached_suspended_dialogue_predictions.push_back(
                    {dialogue->dialogue, dialogue->position});
        }
    }

    std::vector<runtime::ActiveScenePredictionRoot> suspended_scene_predictions;
    std::vector<runtime::ActiveDialoguePredictionRoot> suspended_dialogue_predictions;
    std::vector<runtime::ActiveInteractionPredictionRoot> suspended_interaction_predictions;
    std::vector<runtime::ActiveRoomTransitionPredictionRoot> suspended_room_transition_predictions;
    if (session_state.flow_stack().size() > 1) {
        suspended_scene_predictions.reserve(session_state.flow_stack().size() - 1);
        suspended_dialogue_predictions.reserve(session_state.flow_stack().size() - 1);
        suspended_interaction_predictions.reserve(session_state.flow_stack().size() - 1);
        suspended_room_transition_predictions.reserve(session_state.flow_stack().size() - 1);
        for (std::size_t index = 0; index + 1 < session_state.flow_stack().size(); ++index) {
            const auto& frame = session_state.flow_stack()[index];
            if (const auto* scene = std::get_if<core::SceneFrame>(&frame))
                suspended_scene_predictions.push_back({scene->scene, scene->position});
            else if (const auto* dialogue = std::get_if<core::DialogueFrame>(&frame))
                suspended_dialogue_predictions.push_back({dialogue->dialogue, dialogue->position});
            else if (const auto* interaction = std::get_if<core::InteractionFrame>(&frame))
                suspended_interaction_predictions.push_back({interaction->program,
                                                             interaction->position,
                                                             interaction->invocation.bindings,
                                                             interaction->command_results,
                                                             {}});
            else if (const auto* transition = std::get_if<core::RoomTransitionFrame>(&frame))
                suspended_room_transition_predictions.push_back(
                    runtime::ActiveRoomTransitionPredictionRoot{
                        .source_room = transition->source_room,
                        .target_room = transition->target_room,
                        .source_exit =
                            transition->selected_exit
                                ? std::optional<core::RoomExitId>{transition->selected_exit
                                                                      ->exit_id}
                                : std::nullopt,
                        .stage = transition->position.stage,
                        .command_id = m_kernel->room_transition_command_id(*transition),
                        .awaiting_completion = transition->position.awaiting_completion,
                        .command_results = transition->command_results,
                        .condition_facts = {}});
        }
    }

    const bool resident_room_eligible =
        gameplay_ui.room && m_kernel->room_committed_for_prediction(gameplay_ui.room->room);
    std::optional<runtime::ResidentRoomPredictionRoot> resident_room_prediction;
    if (resident_room_eligible) {
        runtime::ResidentRoomPredictionRoot resident{
            .room = gameplay_ui.room->room, .actions = {}, .layouts = {}};
        std::vector<core::VerbId> enabled_verbs;
        for (const auto& control : gameplay_ui.room->controls) {
            if (control.enabled)
                enabled_verbs.push_back(control.verb);
        }
        for (const auto& candidate : m_kernel->resident_interaction_candidates(
                 gameplay_ui.room->room, m_kernel->m_room_presentation->eligible_subjects,
                 enabled_verbs)) {
            resident.actions.push_back(resident_action_candidate(candidate));
        }
        if (!resident.actions.empty() && m_project.settings().interaction.default_verb_menu_layout)
            resident.layouts.push_back(*m_project.settings().interaction.default_verb_menu_layout);
        if (gameplay_ui.inventory.player_inventory_available &&
            m_project.settings().inventory.default_layout &&
            std::find(resident.layouts.begin(), resident.layouts.end(),
                      *m_project.settings().inventory.default_layout) == resident.layouts.end())
            resident.layouts.push_back(*m_project.settings().inventory.default_layout);
        for (const auto& mounted : presentation_value.layouts) {
            if (std::find(resident.layouts.begin(), resident.layouts.end(), mounted.layout) ==
                resident.layouts.end())
                resident.layouts.push_back(mounted.layout);
        }
        resident_room_prediction = std::move(resident);
    }

    FlowPredictionContext navigation_context;
    if (session_state.room_visit())
        navigation_context.current_room = session_state.room_visit()->room;
    navigation_context.active_interaction = std::move(active_interaction_prediction);
    navigation_context.active_room_transition = std::move(active_room_transition_prediction);
    navigation_context.suspended_scenes = std::move(suspended_scene_predictions);
    navigation_context.suspended_dialogues = std::move(suspended_dialogue_predictions);
    navigation_context.suspended_interactions = std::move(suspended_interaction_predictions);
    navigation_context.suspended_room_transitions =
        std::move(suspended_room_transition_predictions);
    navigation_context.detached_scenes = std::move(detached_scene_predictions);
    navigation_context.detached_dialogues = std::move(detached_dialogue_predictions);
    navigation_context.detached_suspended_scenes = std::move(detached_suspended_scene_predictions);
    navigation_context.detached_suspended_dialogues =
        std::move(detached_suspended_dialogue_predictions);
    if (resident_room_eligible)
        append_prospective_navigation_context(navigation_context, m_kernel->m_world,
                                              gameplay_ui.room->room);

    std::vector<core::VerbId> future_candidate_verbs;
    future_candidate_verbs.reserve(m_project.verbs().size());
    for (const auto& verb : m_project.verbs())
        future_candidate_verbs.push_back(verb.identity.id);
    std::vector<core::RoomId> future_candidate_rooms;
    future_candidate_rooms.reserve(m_project.rooms().size() + session_state.runtime_rooms().size());
    for (const auto& room : m_project.rooms())
        future_candidate_rooms.push_back(room.identity.id);
    for (const auto& room : session_state.runtime_rooms()) {
        if (std::find(future_candidate_rooms.begin(), future_candidate_rooms.end(), room.id) ==
            future_candidate_rooms.end()) {
            future_candidate_rooms.push_back(room.id);
        }
    }
    navigation_context.future_resident_rooms.reserve(future_candidate_rooms.size());
    for (const auto& room_id : future_candidate_rooms) {
        const auto* room = m_kernel->m_world.resolved_configuration(room_id);
        if (room == nullptr)
            continue;
        std::vector<core::compiled::InteractionSubject> subjects;
        const auto append_subject = [&](core::compiled::InteractionSubject subject) {
            if (std::find(subjects.begin(), subjects.end(), subject) == subjects.end())
                subjects.push_back(std::move(subject));
        };
        for (const auto& feature : room->features) {
            append_subject(core::compiled::FeatureInteractionSubject{
                core::RoomFeatureRef{room_id, feature.identity.id}});
        }
        for (const auto& character : session_state.character_world()) {
            if (!character.enabled || !character.visible ||
                session_state.effective_room(m_project, character.character) != room_id)
                continue;
            append_subject(core::compiled::CharacterInteractionSubject{character.character});
        }
        for (const auto& interactable : session_state.interactables()) {
            if (!interactable.enabled || !interactable.visible ||
                session_state.effective_room(m_project, interactable.interactable) != room_id)
                continue;
            append_subject(
                core::compiled::InteractableInteractionSubject{interactable.interactable});
            if (const auto* definition =
                    m_kernel->m_world.resolved_configuration(interactable.interactable)) {
                for (const auto& feature : definition->features) {
                    append_subject(
                        core::compiled::FeatureInteractionSubject{core::InteractableFeatureRef{
                            interactable.interactable, feature.identity.id}});
                }
            }
        }
        runtime::ResidentRoomPredictionRoot future_resident{
            .room = room_id, .actions = {}, .layouts = {}};
        for (const auto& candidate :
             m_kernel->resident_interaction_candidates(room_id, subjects, future_candidate_verbs)) {
            future_resident.actions.push_back(resident_action_candidate(candidate));
        }
        if (!future_resident.actions.empty() &&
            m_project.settings().interaction.default_verb_menu_layout) {
            future_resident.layouts.push_back(
                *m_project.settings().interaction.default_verb_menu_layout);
        }
        navigation_context.future_resident_rooms.push_back(std::move(future_resident));
    }
    const std::optional<ActiveScenePredictionRoot> active_scene_prediction =
        active_scene ? std::optional<ActiveScenePredictionRoot>{ActiveScenePredictionRoot{
                           active_scene->scene, active_scene->position}}
                     : std::nullopt;
    const std::optional<ActiveDialoguePredictionRoot> active_dialogue_prediction =
        active_dialogue ? std::optional<ActiveDialoguePredictionRoot>{ActiveDialoguePredictionRoot{
                              active_dialogue->dialogue, active_dialogue->position}}
                        : std::nullopt;
    auto prediction_context =
        build_prediction_context(navigation_context, active_scene_prediction,
                                 active_dialogue_prediction, resident_room_prediction);

    for (const auto& key : stages.missing_desired) {
        auto removed = m_kernel->state().set_stage_node_transform(m_project, key, {});
        if (!removed) {
            core::append_diagnostics(result.diagnostics, std::move(removed).error());
            continue;
        }
        record_structural_mutation();
        result.diagnostics.push_back(
            {.code = "spatial.saved_node_missing",
             .message = "Dropping desired transform for missing Stage Node: " +
                        key.mount.slot.text() + "/" + key.address.terminal.back().text(),
             .severity = core::ErrorSeverity::Warning});
    }
    for (const auto& key : stages.missing_desired_motion) {
        auto removed =
            m_kernel->state().set_stage_node_motion(m_project, key, std::nullopt, std::nullopt);
        if (!removed) {
            core::append_diagnostics(result.diagnostics, std::move(removed).error());
            continue;
        }
        record_structural_mutation();
        result.diagnostics.push_back(
            {.code = "spatial.saved_node_missing",
             .message = "Dropping desired motion for missing Stage Node: " + key.mount.slot.text() +
                        "/" + key.address.terminal.back().text(),
             .severity = core::ErrorSeverity::Warning});
    }
    if (stage_changed) {
        // A retained owner may go dormant. Only retire a binding on a mounted replacement.
        const auto& next = stages.candidate->snapshot();
        std::erase_if(m_kernel->state().m_controlled_playback, [&](const auto& entry) {
            return !next.controlled_playback.contains(entry.first) &&
                   std::ranges::find(next.stages, entry.first.mount, &core::MountedStage::key) !=
                       next.stages.end();
        });
        if (m_pending_operation_publication)
            m_pending_operation_publication->previous_stages.emplace(
                std::move(m_stage_occurrences));
        m_stage_occurrences = std::move(*stages.candidate);
    }
    runtime::RuntimePublication publication(m_next_publication_revision);
    publication.gameplay_ui = std::move(gameplay_ui);
    publication.presentation = std::move(presentation_value);
    publication.observations = std::move(observations);
    publication.gameplay_instances = std::move(gameplay_instances);
    publication.prediction_context = std::move(prediction_context);
    publication.active_scene = std::move(active_scene);
    publication.active_dialogue = std::move(active_dialogue);
    publication.resident_room_prediction = std::move(resident_room_prediction);
    publication.stages = std::move(published_stages);
    m_next_publication_revision = *subsequent;
    m_current_publication = publication;
    if (!m_pending_operation_publication)
        commit_logical_stage_sample();
    result.publication = std::move(publication);
    m_force_publication = false;
    if (!m_pending_operation_publication && m_dialogue_filter_resume) {
        auto resume = std::exchange(m_dialogue_filter_resume, std::nullopt);
        auto resumed = apply_input(*resume);
        core::append_diagnostics(result.diagnostics, std::move(resumed.diagnostics));
        if (has_blocking_diagnostic(result.diagnostics)) {
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            return;
        }
        work.events.insert(work.events.end(), std::make_move_iterator(resumed.events.begin()),
                           std::make_move_iterator(resumed.events.end()));
        work.observations.insert(work.observations.end(),
                                 std::make_move_iterator(resumed.observations.begin()),
                                 std::make_move_iterator(resumed.observations.end()));
        project_publication(work, result);
        return;
    }
    if (continue_cut_navigation) {
        auto continued = run_kernel(work.events, work.observations);
        if (has_blocking_diagnostic(continued)) {
            core::append_diagnostics(result.diagnostics, std::move(continued));
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            return;
        }
        core::append_diagnostics(result.diagnostics, std::move(continued));
        project_publication(work, result);
    }
}

} // namespace noveltea::runtime
