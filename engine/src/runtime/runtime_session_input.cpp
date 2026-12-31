#include "runtime_session_internal.hpp"

namespace noveltea::runtime {

bool is_gameplay_advancement(const core::RuntimeInputMessage& input) noexcept
{
    return input.visit([](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, core::CompositionSignalInput>)
            return !value.operation.has_value();
        return std::is_same_v<T, core::StartRuntimeInput> ||
               std::is_same_v<T, core::AdvanceTimeInput> ||
               std::is_same_v<T, core::ContinueInput> ||
               std::is_same_v<T, core::FastForwardInput> ||
               std::is_same_v<T, core::AdvanceDialogueRevealInput> ||
               std::is_same_v<T, core::SelectSceneChoiceInput> ||
               std::is_same_v<T, core::SelectDialogueChoiceInput> ||
               std::is_same_v<T, core::DialogueInterruptInput> ||
               std::is_same_v<T, core::StatementNavigationInput> ||
               std::is_same_v<T, core::NavigateRoomInput> ||
               std::is_same_v<T, core::BlendWorldCameraInput> ||
               std::is_same_v<T, core::PrimaryActivateInput> ||
               std::is_same_v<T, core::OpenVerbMenuInput> ||
               std::is_same_v<T, core::PresentInventoryInput> ||
               std::is_same_v<T, core::InvokeInteractionInput> ||
               std::is_same_v<T, core::BeginCommandBuilderInput> ||
               std::is_same_v<T, core::CommandBuilderSubjectPressInput> ||
               std::is_same_v<T, core::UpdateCommandBuilderWatchInput> ||
               std::is_same_v<T, core::SubmitCommandBuilderInput> ||
               std::is_same_v<T, core::CancelCommandBuilderInput> ||
               std::is_same_v<T, core::LayoutSignalInput> ||
               std::is_same_v<T, core::CommitLayoutStateInput> ||
               std::is_same_v<T, core::ClearLayoutStateInput> ||
               std::is_same_v<T, core::DismissLayoutInput> ||
               std::is_same_v<T, core::LayoutProfileEventInput>;
    });
}

namespace {

bool active_scene_wait_skippable(const core::CompiledProject& project,
                                 const core::SceneFrame& frame) noexcept
{
    const auto* instruction = active_scene_instruction(project, frame);
    if (instruction == nullptr)
        return false;
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::ShowTextInstruction>)
                return true;
            else if constexpr (std::is_same_v<T, core::compiled::WaitDurationInstruction> ||
                               std::is_same_v<T, core::compiled::WaitInputInstruction> ||
                               std::is_same_v<T, core::compiled::WaitConditionInstruction> ||
                               std::is_same_v<T, core::compiled::WaitOperationInstruction> ||
                               std::is_same_v<T, core::compiled::WaitAudioInstruction> ||
                               std::is_same_v<T, core::compiled::WaitLayoutSignalInstruction> ||
                               std::is_same_v<T, core::compiled::WaitCompositionSignalInstruction>)
                return value.skippable;
            else if constexpr (std::is_same_v<T, core::compiled::WaitPlaybackInstruction>)
                return value.wait.skippable;
            else if constexpr (std::is_same_v<T, core::compiled::StagePlaybackInstruction> ||
                               std::is_same_v<T, core::compiled::VideoPlaybackInstruction>)
                return value.wait && value.wait->skippable;
            else
                return false;
        },
        *instruction);
}

void attach_runtime_context(core::Diagnostics& diagnostics, const RuntimeExecutor& kernel)
{
    if (kernel.state().flow_stack().empty())
        return;
    const auto frame = core::flow_frame_id(kernel.state().flow_stack().back());
    for (auto& diagnostic : diagnostics) {
        if (!diagnostic.runtime_context)
            diagnostic.runtime_context = std::make_shared<const core::RuntimeDiagnosticContext>(
                core::RuntimeDiagnosticContext{
                    core::RuntimeDiagnosticContextValue{core::FlowFrameRuntimeContext{frame}}});
    }
}

} // namespace

RuntimeSession::Impl::WorkResult
RuntimeSession::Impl::apply_input(const core::RuntimeInputMessage& input, bool scripted)
{
    WorkResult result;
    if (m_dialogue_filter_resume && !m_pending_operation_publication &&
        is_gameplay_advancement(input)) {
        auto resume = std::exchange(m_dialogue_filter_resume, std::nullopt);
        return apply_input(*resume, scripted);
    }
    if (active_blocker<core::StageActivityFlowBlocker>(*m_kernel) &&
        is_gameplay_advancement(input) && !input.holds<core::AdvanceTimeInput>()) {
        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
        return result;
    }
    // The stopped Title's modal layout is removed only after Start succeeds.
    // Do not let that layout pause deadlock the lifecycle transition. Host
    // suspension, explicit pause and ordinary gameplay inputs still gate.
    const bool starting = !m_running && input.holds<core::StartRuntimeInput>();
    const bool externally_paused = std::any_of(
        m_effective_gameplay_pause.active_sources.begin(),
        m_effective_gameplay_pause.active_sources.end(),
        [starting](const core::GameplayPauseSource& source) {
            return source.kind != core::GameplayPauseSourceKind::ExplicitSession &&
                   !(starting && source.kind == core::GameplayPauseSourceKind::MountedLayout);
        });
    if ((m_kernel->state().gameplay_paused() || externally_paused) &&
        is_gameplay_advancement(input)) {
        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
        // Ambient playback can still consume the unscaled clock while gameplay is paused.
        if (const auto* tick = input.get_if<core::AdvanceTimeInput>()) {
            const auto ambient = tick->unscaled_elapsed.value_or(tick->elapsed);
            if (tick->elapsed.count() < 0 || ambient.count() < 0 ||
                ambient >
                    std::chrono::microseconds::max() - m_logical_clock.unscaled_presentation_time) {
                result.diagnostics.push_back(diagnostic("runtime.invalid_elapsed_time",
                                                        "Invalid ambient playback clock advance."));
                return result;
            }
            m_presentation.advance_playback({}, ambient);
            if (!m_kernel->state().model_playback_state().empty() &&
                m_kernel->state().advance_model_playback(
                    0.0, std::chrono::duration<double>(ambient).count())) {
                m_logical_clock.unscaled_presentation_time += ambient;
                result.disposition = runtime::RuntimeInputDisposition::Handled;
                // An ambient clip's phase is time state even while gameplay is paused.
                // Advance the checkpoint cadence without advancing gameplay play time.
                record_time_mutation(
                    std::chrono::duration_cast<std::chrono::milliseconds>(ambient));
                m_transaction_impacts.record(runtime::MutationImpact::TimeStateChanged);
                m_transaction_impacts.record(runtime::MutationImpact::PresentationInvalidated);
                m_transaction_impacts.record(runtime::MutationImpact::ObservationInvalidated);
            }
        }
    } else
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::StartRuntimeInput>) {
                    m_running = true;
                    m_presentation.set_audio_replay(m_audio_replay_active);
                    m_force_publication = true;
                    result.diagnostics = run_kernel(result.events, result.observations);
                } else if constexpr (std::is_same_v<T, core::StopRuntimeInput>) {
                    m_layout_profile_work.clear();
                    m_kernel->rollback_room_precommit();
                    if (m_pending_operation_publication)
                        settle_presentation_publication(m_pending_operation_publication->operation,
                                                        false);
                    m_running = false;
                    m_command_builder.reset();
                    m_kernel->flow().discard_all_detached();
                    if (const auto* blocker = active_blocker<core::ScriptFlowBlocker>(*m_kernel)) {
                        m_scripts.cancel(blocker->handle,
                                         runtime::ScriptCancellationReason::RuntimeStop);
                        (void)m_kernel->flow().cancel_blocker(blocker->owner, blocker->handle);
                    }
                    if (const auto* blocker =
                            active_blocker<core::StageActivityFlowBlocker>(*m_kernel)) {
                        // Stopping retires the presentation lifetime, not the
                        // authored outcome. Restart re-enters from the pre-entry cursor.
                        (void)m_kernel->flow().cancel_blocker(blocker->owner, blocker->handle);
                        record_structural_mutation();
                    }
                    // Transient queues are cancelled by Stop, but mutations already committed
                    // through capabilities must still participate in this dispatch's checkpoint and
                    // publication.
                    m_transaction_impacts.merge(m_kernel->gateway().take_mutation_impacts());
                    m_kernel->gateway().clear_transient_state();
                    m_presentation.terminate(core::PresentationCancellationReason::OwnerEnded);
                    m_pending_presentation.reset();
                    m_active_playback_waits.clear();
                    clear_playback_subscriptions();
                    m_last_playback_wait_outcome.reset();
                    m_pending_audio.reset();
                    m_audio_replay_lineage.clear();
                    m_dialogue_presentation_wait.reset();
                    m_dialogue_audio_wait.reset();
                    clear_dialogue_voice_state();
                    m_dialogue_filter_resume.reset();
                } else if constexpr (std::is_same_v<T, core::ResetRuntimeInput>) {
                    m_command_builder.reset();
                    m_dialogue_presentation_wait.reset();
                    m_dialogue_audio_wait.reset();
                    clear_dialogue_voice_state();
                    m_dialogue_filter_resume.reset();
                    m_session_replacement_request = core::RuntimeInputMessage{value};
                } else if constexpr (std::is_same_v<T, core::AdvanceTimeInput>) {
                    const auto unscaled = value.unscaled_elapsed.value_or(value.elapsed);
                    if (value.elapsed.count() < 0 || unscaled.count() < 0 ||
                        value.elapsed >
                            std::chrono::microseconds::max() - m_logical_clock.gameplay_time ||
                        unscaled > std::chrono::microseconds::max() -
                                       m_logical_clock.unscaled_presentation_time) {
                        result.diagnostics.push_back(
                            diagnostic("runtime.invalid_elapsed_time",
                                       "Invalid logical motion clock advance"));
                        return;
                    }
                    const auto elapsed =
                        std::chrono::duration_cast<std::chrono::milliseconds>(value.elapsed);
                    auto advanced = m_kernel->state().advance_time(elapsed);
                    if (!advanced)
                        result.diagnostics = std::move(advanced).error();
                    else {
                        m_logical_clock.gameplay_time += value.elapsed;
                        m_logical_clock.unscaled_presentation_time += unscaled;
                        const bool playback_advanced = m_kernel->state().advance_model_playback(
                            m_kernel->state().gameplay_paused()
                                ? 0.0
                                : std::chrono::duration<double>(value.elapsed).count(),
                            std::chrono::duration<double>(unscaled).count());
                        const bool motion_advanced =
                            m_kernel->state().advance_model_motion_phases(value.elapsed);
                        if (playback_advanced || motion_advanced) {
                            // Preserve durable phase and logical geometry, but use the existing
                            // coalesced time-only checkpoint policy rather than recapturing a
                            // complete save on every animation sample.
                            m_transaction_impacts.record(runtime::MutationImpact::TimeStateChanged);
                            m_transaction_impacts.record(
                                runtime::MutationImpact::PresentationInvalidated);
                            m_transaction_impacts.record(
                                runtime::MutationImpact::ObservationInvalidated);
                            if (elapsed.count() == 0)
                                record_time_mutation(
                                    std::chrono::duration_cast<std::chrono::milliseconds>(
                                        unscaled));
                        }
                        if (m_logical_stage_motion.active() &&
                            m_logical_clock != m_committed_stage_clock)
                            m_transaction_impacts.record(MutationImpact::ObservationInvalidated);
                        if (elapsed.count() > 0)
                            record_time_mutation(elapsed);
                        m_presentation.advance_playback(value.elapsed, unscaled);
                        poll_playback_waits(result.diagnostics);
                        if (const auto* blocker =
                                active_blocker<core::DurationFlowBlocker>(*m_kernel)) {
                            auto completed =
                                m_kernel->advance(blocker->owner, blocker->handle, elapsed);
                            if (!completed)
                                result.diagnostics = std::move(completed).error();
                            else if (*completed.value_if()) {
                                record_structural_mutation();
                                auto continued = run_kernel(result.events, result.observations);
                                core::append_diagnostics(result.diagnostics, std::move(continued));
                            }
                        } else if (!has_blocking_diagnostic(result.diagnostics)) {
                            auto continued = run_kernel(result.events, result.observations);
                            core::append_diagnostics(result.diagnostics, std::move(continued));
                        }
                        if (!has_blocking_diagnostic(result.diagnostics))
                            run_detached_flows(result.events, result.observations,
                                               result.diagnostics, elapsed);
                    }
                } else if constexpr (std::is_same_v<T, core::ContinueInput>) {
                    if (m_rollback_activity_hold && activity_preentry(m_kernel->state())) {
                        m_rollback_activity_hold = false;
                        result.diagnostics = run_kernel(result.events, result.observations);
                        return;
                    }
                    if (m_kernel->state().active_choice()) {
                        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                        return;
                    }
                    const auto* blocker = active_blocker<core::InputFlowBlocker>(*m_kernel);
                    const auto* scene_frame =
                        !m_kernel->state().flow_stack().empty()
                            ? std::get_if<core::SceneFrame>(&m_kernel->state().flow_stack().back())
                            : nullptr;
                    const auto* scene_completion =
                        scene_frame ? std::get_if<core::SceneInstructionCompletionPosition>(
                                          &scene_frame->position.substate)
                                    : nullptr;
                    const bool semantic_scene_wait =
                        scene_completion != nullptr && scene_completion->semantic_wait.has_value();
                    if (blocker && (m_dialogue_audio_wait || m_dialogue_presentation_wait ||
                                    synchronized_dialogue_voice_requires_completion() ||
                                    semantic_scene_wait)) {
                        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                    } else if (blocker) {
                        if (!m_kernel->state().flow_stack().empty()) {
                            const auto* dialogue = std::get_if<core::DialogueFrame>(
                                &m_kernel->state().flow_stack().back());
                            if (dialogue && dialogue->position.segment &&
                                dialogue->position.stage ==
                                    core::DialogueFramePosition::Stage::ApplySegmentEffects) {
                                result.diagnostics =
                                    advance_dialogue_reveal(core::AdvanceDialogueRevealInput{
                                        dialogue->frame_id, dialogue->dialogue,
                                        *dialogue->position.segment, 1.0, true});
                                if (m_dialogue_filter_resume) {
                                    m_dialogue_filter_resume = core::RuntimeInputMessage{value};
                                    return;
                                }
                                if (!result.diagnostics.empty() || m_dialogue_audio_wait ||
                                    m_dialogue_presentation_wait ||
                                    synchronized_dialogue_voice_requires_completion())
                                    return;
                                blocker = active_blocker<core::InputFlowBlocker>(*m_kernel);
                            }
                        }
                        if (!blocker) {
                            result.diagnostics = run_kernel(result.events, result.observations);
                            return;
                        }
                        if (dialogue_voice_state_matches_current_line()) {
                            m_dialogue_voice_state->queued.clear();
                            result.diagnostics = stop_active_synchronized_dialogue_voice();
                            m_dialogue_voice_state.reset();
                            if (!result.diagnostics.empty())
                                return;
                        }
                        auto seen = advancing_text_identity(false);
                        auto completed = m_kernel->complete(
                            blocker->owner, core::AnyFlowBlockerHandle{blocker->handle});
                        if (!completed)
                            result.diagnostics = std::move(completed).error();
                        else {
                            if (seen)
                                m_profile.credit_seen(std::move(*seen));
                            result.diagnostics = run_kernel(result.events, result.observations);
                        }
                    } else if (m_room_description_visible && m_script_view.room) {
                        m_room_description_visible = false;
                        m_transaction_impacts.record(
                            runtime::MutationImpact::GameplayUiInvalidated);
                    } else {
                        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                    }
                } else if constexpr (std::is_same_v<T, core::FastForwardInput>) {
                    if (m_kernel->state().active_choice()) {
                        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                        return;
                    }
                    const auto* blocker =
                        m_kernel->state().blocker() ? &*m_kernel->state().blocker() : nullptr;
                    const auto* scene_frame =
                        !m_kernel->state().flow_stack().empty()
                            ? std::get_if<core::SceneFrame>(&m_kernel->state().flow_stack().back())
                            : nullptr;
                    const auto* scene_completion =
                        scene_frame ? std::get_if<core::SceneInstructionCompletionPosition>(
                                          &scene_frame->position.substate)
                                    : nullptr;
                    const bool operation_wait =
                        scene_completion && scene_completion->semantic_wait &&
                        (std::holds_alternative<core::ScenePresentationOperationWaitTarget>(
                             *scene_completion->semantic_wait) ||
                         std::holds_alternative<core::SceneAudioOperationWaitTarget>(
                             *scene_completion->semantic_wait));

                    if (skip_active_playback_wait(result.diagnostics)) {
                        if (!has_blocking_diagnostic(result.diagnostics)) {
                            auto continued = run_kernel(result.events, result.observations, true);
                            core::append_diagnostics(result.diagnostics, std::move(continued));
                        }
                        return;
                    }
                    if (blocker &&
                        (std::holds_alternative<core::PresentationFlowBlocker>(*blocker) ||
                         std::holds_alternative<core::AudioFlowBlocker>(*blocker) ||
                         std::holds_alternative<core::ScriptFlowBlocker>(*blocker) ||
                         operation_wait)) {
                        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                    } else if (const auto* input =
                                   blocker ? std::get_if<core::InputFlowBlocker>(blocker)
                                           : nullptr) {
                        const auto* dialogue = !m_kernel->state().flow_stack().empty()
                                                   ? std::get_if<core::DialogueFrame>(
                                                         &m_kernel->state().flow_stack().back())
                                                   : nullptr;
                        if (dialogue && dialogue->position.segment &&
                            dialogue->position.stage ==
                                core::DialogueFramePosition::Stage::ApplySegmentEffects) {
                            const auto before = dialogue->position;
                            if (dialogue_voice_state_matches_current_line()) {
                                std::erase_if(m_dialogue_voice_state->queued,
                                              [](const auto& entry) {
                                                  return entry.operation.skip_behavior !=
                                                         core::compiled::AudioSkipBehavior::Play;
                                              });
                                if (m_dialogue_voice_state->active &&
                                    m_dialogue_voice_state->active->operation.skip_behavior ==
                                        core::compiled::AudioSkipBehavior::Stop) {
                                    result.diagnostics = stop_active_synchronized_dialogue_voice();
                                    if (!result.diagnostics.empty())
                                        return;
                                    result.diagnostics =
                                        advance_synchronized_dialogue_voice_queue();
                                    if (!result.diagnostics.empty())
                                        return;
                                }
                            }
                            result.diagnostics =
                                advance_dialogue_reveal(core::AdvanceDialogueRevealInput{
                                    dialogue->frame_id, dialogue->dialogue,
                                    *dialogue->position.segment, 1.0, true});
                            if (result.diagnostics.empty())
                                m_transaction_snap_audio_filters = true;
                            if (m_dialogue_filter_resume) {
                                m_dialogue_filter_resume = core::RuntimeInputMessage{value};
                                return;
                            }
                            if (!result.diagnostics.empty() || m_dialogue_audio_wait ||
                                m_dialogue_presentation_wait ||
                                synchronized_dialogue_voice_requires_completion())
                                return;
                            input = active_blocker<core::InputFlowBlocker>(*m_kernel);
                            if (!input) {
                                result.diagnostics =
                                    run_kernel(result.events, result.observations, true);
                                return;
                            }
                            const auto* definition = m_project.find_dialogue(dialogue->dialogue);
                            if (definition && core::compiled::dialogue_manual_advance(
                                                  *definition, dialogue->position.block)) {
                                if (dialogue->position == before)
                                    result.disposition =
                                        runtime::RuntimeInputDisposition::Unhandled;
                                return;
                            }
                            if (dialogue_voice_state_matches_current_line()) {
                                m_dialogue_voice_state->queued.clear();
                                m_dialogue_voice_state.reset();
                            }
                        }
                        if (scene_frame && !active_scene_wait_skippable(m_project, *scene_frame)) {
                            result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                            return;
                        }
                        m_transaction_snap_audio_filters = true;
                        auto seen = advancing_text_identity(true);
                        auto completed = m_kernel->complete(
                            input->owner, core::AnyFlowBlockerHandle{input->handle});
                        if (!completed)
                            result.diagnostics = std::move(completed).error();
                        else {
                            if (seen)
                                m_profile.credit_seen(std::move(*seen));
                            result.diagnostics =
                                run_kernel(result.events, result.observations, true);
                        }
                    } else if (const auto* duration =
                                   blocker ? std::get_if<core::DurationFlowBlocker>(blocker)
                                           : nullptr) {
                        if (!scene_frame || !active_scene_wait_skippable(m_project, *scene_frame)) {
                            result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                            return;
                        }
                        m_transaction_snap_audio_filters = true;
                        auto completed = m_kernel->complete(
                            duration->owner, core::AnyFlowBlockerHandle{duration->handle});
                        if (!completed)
                            result.diagnostics = std::move(completed).error();
                        else
                            result.diagnostics =
                                run_kernel(result.events, result.observations, true);
                    } else if (!blocker) {
                        m_transaction_snap_audio_filters = true;
                        result.diagnostics = run_kernel(result.events, result.observations, true);
                    } else {
                        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                    }
                } else if constexpr (std::is_same_v<T, core::AdvanceDialogueRevealInput>) {
                    result.diagnostics = advance_dialogue_reveal(value);
                    if (result.diagnostics.empty())
                        m_transaction_snap_audio_filters |= value.skipping;
                } else if constexpr (std::is_same_v<T, core::DialogueInterruptInput> ||
                                     std::is_same_v<T, core::StatementNavigationInput>) {
                    leave_dialogue_line(value, result);
                } else if constexpr (std::is_same_v<T, core::SelectSceneChoiceInput> ||
                                     std::is_same_v<T, core::SelectDialogueChoiceInput>) {
                    const auto* blocker = active_blocker<core::InputFlowBlocker>(*m_kernel);
                    if (!blocker)
                        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                    else if constexpr (std::is_same_v<T, core::SelectSceneChoiceInput>) {
                        const auto* choice = m_kernel->state().active_choice()
                                                 ? std::get_if<core::SceneChoiceState>(
                                                       &*m_kernel->state().active_choice())
                                                 : nullptr;
                        std::optional<core::SeenContentId> seen;
                        if (choice) {
                            const auto* scene = m_project.find_scene(choice->scene);
                            if (scene)
                                for (const auto& instruction : scene->program.instructions) {
                                    const auto* step =
                                        std::get_if<core::compiled::ChoiceSceneInstruction>(
                                            &instruction);
                                    if (!step || step->id != choice->step)
                                        continue;
                                    for (const auto& option : step->options)
                                        if (option.id == value.option)
                                            seen = core::resolve_seen_content_id(
                                                core::SeenSceneChoice{choice->scene, choice->step,
                                                                      value.option},
                                                !option.seen_tracking, option.seen_key);
                                }
                        }
                        auto chosen = m_kernel->choose_scene_option(blocker->owner, blocker->handle,
                                                                    value.option);
                        if (!chosen)
                            result.diagnostics = std::move(chosen).error();
                        else {
                            if (!m_project.settings().rollback.allow_across_choices)
                                m_transaction_impacts.record(MutationImpact::RollbackBarrier);
                            if (seen)
                                m_profile.credit_seen(std::move(*seen));
                            result.diagnostics = run_kernel(result.events, result.observations);
                        }
                    } else {
                        const auto* choice = m_kernel->state().active_choice()
                                                 ? std::get_if<core::DialogueChoiceState>(
                                                       &*m_kernel->state().active_choice())
                                                 : nullptr;
                        std::optional<core::SeenContentId> seen;
                        if (choice) {
                            const auto* dialogue = m_project.find_dialogue(choice->dialogue);
                            if (dialogue)
                                for (const auto& edge : dialogue->program.edges) {
                                    const auto* option =
                                        std::get_if<core::compiled::DialogueChoiceEdge>(&edge);
                                    if (option && option->id == value.edge &&
                                        option->from_block_id == choice->block)
                                        seen = core::resolve_seen_content_id(
                                            core::SeenDialogueChoice{choice->dialogue, value.edge},
                                            !option->seen_tracking, option->seen_key);
                                }
                        }
                        auto chosen = m_kernel->choose_dialogue_option(blocker->owner,
                                                                       blocker->handle, value.edge);
                        if (!chosen)
                            result.diagnostics = std::move(chosen).error();
                        else {
                            if (!m_project.settings().rollback.allow_across_choices)
                                m_transaction_impacts.record(MutationImpact::RollbackBarrier);
                            if (seen)
                                m_profile.credit_seen(std::move(*seen));
                            result.diagnostics = run_kernel(result.events, result.observations);
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::NavigateRoomInput>) {
                    const bool room_transition_active =
                        !m_kernel->state().flow_stack().empty() &&
                        std::holds_alternative<core::RoomTransitionFrame>(
                            m_kernel->state().flow_stack().back());
                    const auto& visit = m_kernel->state().room_visit();
                    if (value.owner && (!visit || visit->room != *value.owner)) {
                        result.diagnostics.push_back(
                            diagnostic("runtime.exit_owner_mismatch",
                                       "Exit does not belong to the Current Room"));
                    } else if (room_transition_active) {
                        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                    } else {
                        auto changed = m_kernel->navigate(value.exit);
                        if (!changed)
                            result.diagnostics = std::move(changed).error();
                        else
                            result.diagnostics = run_kernel(result.events, result.observations);
                    }
                } else if constexpr (std::is_same_v<T, core::SelectInteractionSubjectsInput>) {
                    if (m_selection != value.subjects || m_verb_menu_open) {
                        m_selection = value.subjects;
                        if (m_verb_menu_open)
                            (void)m_kernel->dismiss_verb_menu();
                        m_verb_menu_open = false;
                        m_interaction_trigger_context.reset();
                        m_interaction_presentation_parent.reset();
                        m_transaction_impacts.record(
                            runtime::MutationImpact::GameplayUiInvalidated);
                    }
                } else if constexpr (std::is_same_v<T,
                                                    core::ClearInteractionSubjectSelectionInput>) {
                    if (!m_selection.empty() || m_verb_menu_open) {
                        m_selection.clear();
                        if (m_verb_menu_open)
                            (void)m_kernel->dismiss_verb_menu();
                        m_verb_menu_open = false;
                        m_interaction_trigger_context.reset();
                        m_interaction_presentation_parent.reset();
                        m_transaction_impacts.record(
                            runtime::MutationImpact::GameplayUiInvalidated);
                    }
                } else if constexpr (std::is_same_v<T, core::OpenVerbMenuInput>) {
                    if (m_command_builder) {
                        result.diagnostics = capture_command_builder_subject(value.subject);
                    } else {
                        auto offers = m_kernel->verb_offers(value.subject, m_runtime_locale);
                        if (!offers) {
                            result.diagnostics = as_diagnostics(std::move(offers).error());
                        } else {
                            const auto policy = m_kernel->exploration_reachability(value.subject);
                            if (!policy ||
                                std::holds_alternative<core::compiled::VisualOnlyReachability>(
                                    *policy) ||
                                std::holds_alternative<core::compiled::ApproachExitReachability>(
                                    *policy)) {
                                result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                                return;
                            }
                            auto presented =
                                m_kernel->present_verb_menu(value.subject, value.trigger_context);
                            if (!presented) {
                                result.diagnostics = std::move(presented).error();
                            } else {
                                m_selection = {value.subject};
                                m_verb_menu_open = true;
                                m_interaction_trigger_context = value.trigger_context;
                                m_interaction_presentation_parent = value.presentation_parent;
                                m_transaction_impacts.record(
                                    runtime::MutationImpact::GameplayUiInvalidated);
                            }
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::PrimaryActivateInput>) {
                    if (m_command_builder) {
                        result.diagnostics = capture_command_builder_subject(value.subject);
                    } else {
                        auto offers = m_kernel->verb_offers(value.subject, m_runtime_locale);
                        if (!offers) {
                            result.diagnostics = as_diagnostics(std::move(offers).error());
                        } else {
                            const auto policy = m_kernel->exploration_reachability(value.subject);
                            if (!policy ||
                                std::holds_alternative<core::compiled::VisualOnlyReachability>(
                                    *policy)) {
                                result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                                return;
                            }
                            if (const auto* approach =
                                    std::get_if<core::compiled::ApproachExitReachability>(
                                        &*policy)) {
                                auto changed = m_kernel->navigate(approach->exit);
                                if (!changed)
                                    result.diagnostics = std::move(changed).error();
                                else
                                    result.diagnostics =
                                        run_kernel(result.events, result.observations);
                                return;
                            }
                            m_selection = {value.subject};
                            const auto& values = *offers.value_if();
                            std::vector<const core::VerbOfferView*> primary;
                            for (const auto& offer : values)
                                if (offer.primary)
                                    primary.push_back(&offer);
                            if (primary.size() == 1 && primary.front()->binding_order.size() == 1 &&
                                primary.front()->slot == primary.front()->binding_order.front()) {
                                m_kernel->set_trigger_context(value.trigger_context);
                                m_kernel->set_trigger_presentation_parent(
                                    value.presentation_parent);
                                auto invoked =
                                    m_kernel->interact(primary.front()->verb,
                                                       {{primary.front()->slot, value.subject}});
                                if (!invoked)
                                    result.diagnostics = as_diagnostics(std::move(invoked).error());
                                else {
                                    (void)m_kernel->dismiss_verb_menu();
                                    m_verb_menu_open = false;
                                    m_interaction_trigger_context.reset();
                                    m_interaction_presentation_parent.reset();
                                    result.diagnostics =
                                        run_kernel(result.events, result.observations);
                                }
                            } else {
                                auto presented = m_kernel->present_verb_menu(value.subject,
                                                                             value.trigger_context);
                                if (!presented) {
                                    result.diagnostics = std::move(presented).error();
                                    return;
                                }
                                m_verb_menu_open = true;
                                m_interaction_trigger_context = value.trigger_context;
                                m_interaction_presentation_parent = value.presentation_parent;
                                if (primary.size() > 1) {
                                    std::vector<core::VerbId> primary_verbs;
                                    primary_verbs.reserve(primary.size());
                                    for (const auto* offer : primary)
                                        primary_verbs.push_back(offer->verb);
                                    result.events.emplace_back(
                                        runtime::ObservationEvent{core::RuntimeObservation{
                                            core::VerbOfferAmbiguityObservation{
                                                value.subject, std::move(primary_verbs)}}});
                                }
                            }
                            m_transaction_impacts.record(
                                runtime::MutationImpact::GameplayUiInvalidated);
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::InvokeInteractionInput>) {
                    auto bindings = value.bindings;
                    if (bindings.empty()) {
                        const auto* verb = m_project.find_verb(value.verb);
                        if (verb && verb->binding_order.size() == m_selection.size())
                            for (std::size_t index = 0; index < m_selection.size(); ++index)
                                bindings.push_back(core::InteractionSubjectBinding{
                                    verb->binding_order[index], m_selection[index]});
                    }
                    m_kernel->set_trigger_context(m_interaction_trigger_context);
                    m_kernel->set_trigger_presentation_parent(m_interaction_presentation_parent);
                    auto invoked =
                        scripted ? m_kernel->interact_scripted(value.verb, std::move(bindings))
                                 : m_kernel->interact(value.verb, std::move(bindings));
                    if (!invoked)
                        result.diagnostics = as_diagnostics(std::move(invoked).error());
                    else {
                        (void)m_kernel->dismiss_verb_menu();
                        m_verb_menu_open = false;
                        m_interaction_trigger_context.reset();
                        m_interaction_presentation_parent.reset();
                        if (m_command_builder) {
                            m_command_builder.reset();
                            m_transaction_impacts.record(
                                runtime::MutationImpact::GameplayUiInvalidated);
                        }
                        result.diagnostics = run_kernel(result.events, result.observations);
                    }
                } else if constexpr (std::is_same_v<T, core::BeginCommandBuilderInput>) {
                    const auto* room = std::get_if<core::RoomMode>(&m_kernel->state().mode());
                    if (room == nullptr || !m_kernel->state().flow_stack().empty()) {
                        result.diagnostics = {
                            diagnostic("runtime.command_builder_unavailable",
                                       "Command Builder requires settled Room exploration")};
                    } else if (m_next_command_builder_occurrence ==
                               std::numeric_limits<std::uint64_t>::max()) {
                        result.diagnostics = {
                            diagnostic("runtime.command_builder_occurrence_exhausted",
                                       "Command Builder occurrence identity space is exhausted")};
                    } else {
                        std::vector<core::compiled::InteractionSubject> initial_subjects;
                        initial_subjects.reserve(value.watched_subjects.size());
                        bool authorized = true;
                        for (const auto& subject : value.watched_subjects) {
                            if (std::find(m_selection.begin(), m_selection.end(), subject) ==
                                m_selection.end()) {
                                authorized = false;
                                break;
                            }
                            auto reference =
                                m_kernel->command_builder_reference(subject, m_runtime_locale);
                            if (!reference) {
                                result.diagnostics = as_diagnostics(std::move(reference).error());
                                authorized = false;
                                break;
                            }
                            const auto& state = *reference.value_if();
                            if (!state.live || !state.available || !state.enabled ||
                                !state.visible) {
                                result.diagnostics = {diagnostic(
                                    "runtime.command_builder_subject_unavailable",
                                    "Command Builder starting subject is not currently available")};
                                authorized = false;
                                break;
                            }
                            if (std::find(initial_subjects.begin(), initial_subjects.end(),
                                          subject) == initial_subjects.end())
                                initial_subjects.push_back(subject);
                        }
                        if (!authorized) {
                            if (result.diagnostics.empty())
                                result.diagnostics = {
                                    diagnostic("runtime.command_builder_unauthorized_subject",
                                               "Command Builder may begin only with "
                                               "runtime-selected subjects")};
                        } else {
                            m_command_builder = CommandBuilderState{
                                .occurrence = core::CommandBuilderOccurrenceId::from_number(
                                    m_next_command_builder_occurrence++),
                                .capture_revision = 0,
                                .captured_subject = std::nullopt,
                                .captured_subjects = initial_subjects,
                                .watched_subjects = std::move(initial_subjects),
                                .room = room->room};
                            m_selection.clear();
                            m_verb_menu_open = false;
                            m_transaction_impacts.record(
                                runtime::MutationImpact::GameplayUiInvalidated);
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::CommandBuilderSubjectPressInput>) {
                    if (!m_command_builder || m_command_builder->occurrence != value.occurrence) {
                        result.diagnostics = {
                            diagnostic("runtime.stale_command_builder_occurrence",
                                       "Command Builder subject press targets a stale occurrence")};
                    } else {
                        result.diagnostics = capture_command_builder_subject(value.subject);
                    }
                } else if constexpr (std::is_same_v<T, core::UpdateCommandBuilderWatchInput>) {
                    if (!m_command_builder || m_command_builder->occurrence != value.occurrence) {
                        result.diagnostics = {
                            diagnostic("runtime.stale_command_builder_occurrence",
                                       "Command Builder watch update targets a stale occurrence")};
                    } else {
                        const bool authorized = std::all_of(
                            value.watched_subjects.begin(), value.watched_subjects.end(),
                            [&](const auto& subject) {
                                return std::find(m_command_builder->captured_subjects.begin(),
                                                 m_command_builder->captured_subjects.end(),
                                                 subject) !=
                                       m_command_builder->captured_subjects.end();
                            });
                        if (!authorized) {
                            result.diagnostics = {diagnostic(
                                "runtime.command_builder_unauthorized_subject",
                                "Command Builder may watch only runtime-captured subjects")};
                        } else {
                            m_command_builder->watched_subjects.clear();
                            for (const auto& subject : value.watched_subjects) {
                                if (std::find(m_command_builder->watched_subjects.begin(),
                                              m_command_builder->watched_subjects.end(),
                                              subject) == m_command_builder->watched_subjects.end())
                                    m_command_builder->watched_subjects.push_back(subject);
                            }
                            m_transaction_impacts.record(
                                runtime::MutationImpact::GameplayUiInvalidated);
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::SubmitCommandBuilderInput>) {
                    if (!m_command_builder || m_command_builder->occurrence != value.occurrence) {
                        result.diagnostics = {
                            diagnostic("runtime.stale_command_builder_occurrence",
                                       "Command Builder submission targets a stale occurrence")};
                    } else {
                        const bool authorized = std::all_of(
                            value.bindings.begin(), value.bindings.end(), [&](const auto& binding) {
                                return std::find(m_command_builder->captured_subjects.begin(),
                                                 m_command_builder->captured_subjects.end(),
                                                 binding.subject) !=
                                       m_command_builder->captured_subjects.end();
                            });
                        if (!authorized) {
                            result.diagnostics = {
                                diagnostic("runtime.command_builder_unauthorized_subject",
                                           "Command Builder submission contains a subject that "
                                           "runtime did not capture")};
                        } else {
                            m_kernel->set_trigger_context(m_interaction_trigger_context);
                            m_kernel->set_trigger_presentation_parent(
                                m_interaction_presentation_parent);
                            auto invoked = m_kernel->interact(value.verb, value.bindings);
                            if (!invoked)
                                result.diagnostics = as_diagnostics(std::move(invoked).error());
                            else {
                                m_command_builder.reset();
                                m_interaction_trigger_context.reset();
                                m_interaction_presentation_parent.reset();
                                result.diagnostics = run_kernel(result.events, result.observations);
                                m_transaction_impacts.record(
                                    runtime::MutationImpact::GameplayUiInvalidated);
                            }
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::CancelCommandBuilderInput>) {
                    if (!m_command_builder || m_command_builder->occurrence != value.occurrence) {
                        result.diagnostics = {
                            diagnostic("runtime.stale_command_builder_occurrence",
                                       "Command Builder cancellation targets a stale occurrence")};
                    } else {
                        m_command_builder.reset();
                        m_transaction_impacts.record(
                            runtime::MutationImpact::GameplayUiInvalidated);
                    }
                } else if constexpr (std::is_same_v<T, core::BlendWorldCameraInput>) {
                    const auto* snapshot = m_current_publication && m_current_publication->stages
                                               ? m_current_publication->stages.get()
                                               : nullptr;
                    bool camera = false;
                    if (snapshot) {
                        for (const auto& stage : snapshot->stages) {
                            if (stage.space != core::StageSpace::World3D ||
                                stage.key != value.camera.mount)
                                continue;
                            for (const auto& node : stage.nodes)
                                if (node.key == value.camera &&
                                    std::ranges::any_of(
                                        node.attachments,
                                        [](const auto& attachment) {
                                            const auto* camera =
                                                std::get_if<core::Camera>(&attachment);
                                            return camera &&
                                                   !std::holds_alternative<core::Canvas2D>(
                                                       camera->projection);
                                        }) &&
                                    std::ranges::any_of(snapshot->outputs, [&](const auto& output) {
                                        return output.stage == stage.key &&
                                               output.camera == node.occurrence;
                                    }))
                                    camera = true;
                        }
                    }
                    if (!camera || value.duration.count() <= 0 ||
                        value.easing > core::PresentationEasing::EaseInOut ||
                        m_pending_operation_publication ||
                        m_kernel->pending_presentation_operation()) {
                        result.diagnostics = {diagnostic(
                            "runtime.world_camera_pose_invalid",
                            "World Camera blend requires a mounted 3D camera, positive duration "
                            "and no unsettled publication")};
                    } else {
                        auto source_state = m_kernel->state();
                        auto changed = m_kernel->state().write_stage_node_transform(
                            m_project, value.camera, value.transform);
                        if (!changed) {
                            result.diagnostics = std::move(changed).error();
                        } else {
                            std::optional<core::RoomPresentationResolution> source_room;
                            if (m_kernel->room_presentation())
                                source_room = *m_kernel->room_presentation();
                            m_kernel->stage_pending_presentation(
                                PendingDirectTransformOperation{
                                    {value.camera.address, value.camera.mount},
                                    std::move(changed).value(),
                                    value.duration,
                                    value.skippable,
                                    core::LayoutClockDomain::Gameplay,
                                    value.easing,
                                    std::nullopt},
                                std::move(source_state), std::move(source_room));
                            record_structural_mutation();
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::SetVariableDebugInput>) {
                    auto changed =
                        value.value
                            ? m_kernel->gateway().set_global_property(value.variable, *value.value)
                            : m_kernel->gateway().unset_global_property(value.variable);
                    if (!changed)
                        result.diagnostics = std::move(changed).error();
                } else if constexpr (std::is_same_v<T, core::SetPropertyDebugInput>) {
                    auto changed =
                        m_kernel->gateway().set_property(value.owner, value.property, value.value);
                    if (!changed)
                        result.diagnostics = std::move(changed).error();
                } else if constexpr (std::is_same_v<T, core::ControllerCommandBatchInput>) {
                    if (active_blocker<core::StageActivityFlowBlocker>(*m_kernel)) {
                        result.diagnostics = {diagnostic("runtime.controller_modal_activity",
                                                         "Controller gameplay commands are not "
                                                         "admitted during a modal Stage Activity")};
                        return;
                    }
                    const auto* controller = m_stage_occurrences.resolve(value.occurrence);
                    if (!m_running || m_pending_operation_publication ||
                        m_kernel->room_precommit_active() ||
                        m_kernel->pending_presentation_operation() || !controller ||
                        controller->key != value.key ||
                        !std::ranges::any_of(controller->attachments, [](const auto& attachment) {
                            return std::holds_alternative<core::StageControllerAttachment>(
                                attachment);
                        })) {
                        result.diagnostics = {
                            diagnostic("runtime.stale_controller",
                                       "Controller batch requires a live, settled occurrence")};
                        return;
                    }
                    if (value.commands.size() > m_runtime_budget.command_limit) {
                        result.diagnostics = {
                            diagnostic("runtime.command_budget_exhausted",
                                       "Controller batch exceeds command budget")};
                        return;
                    }
                    if (value.commands.empty())
                        return;
                    // Only rollback-safe state writes are admitted by this batch vocabulary.
                    // Validate in order without touching live state or any external service.
                    auto candidate = m_kernel->state();
                    core::PropertyResolver resolver(m_project, candidate);
                    bool has_transition = false;
                    bool signal_consumed = false;
                    bool world_changed = false;
                    std::optional<core::compiled::RoomExitRef> signal_navigation;
                    std::optional<core::compiled::InteractionSubject> signal_feature;
                    std::vector<ControllerLayoutFade> layout_fades;
                    std::optional<CommandBuilderState> builder_candidate;
                    std::vector<PendingControllerRecording::Audio> audio;
                    std::optional<bool> feature_menu;
                    for (const auto& command : value.commands) {
                        if (has_transition) {
                            result.diagnostics = {diagnostic(
                                "runtime.controller_transition_not_last",
                                "Controller transition must be the last command in the batch")};
                            return;
                        }
                        auto changed = std::visit(
                            [&](const auto& item) -> core::Result<void, core::Diagnostics> {
                                using Command = std::decay_t<decltype(item)>;
                                if constexpr (std::is_same_v<Command,
                                                             core::ControllerPropertyCommand>) {
                                    if (item.owner)
                                        return item.value
                                                   ? resolver.set(*item.owner, item.property,
                                                                  *item.value)
                                                   : resolver.unset(*item.owner, item.property);
                                    return item.value
                                               ? resolver.set_global(item.property, *item.value)
                                               : resolver.unset_global(item.property);
                                } else if constexpr (std::is_same_v<Command,
                                                                    core::ControllerStateCommand>) {
                                    using Result = core::Result<void, core::Diagnostics>;
                                    if (const auto* mount =
                                            std::get_if<core::ControllerMountStage>(&item)) {
                                        auto admitted =
                                            m_kernel->gateway().validate_controller_stage_mount(
                                                value.occurrence, mount->mount.stage);
                                        if (!admitted)
                                            return admitted;
                                    }
                                    world_changed =
                                        world_changed ||
                                        std::holds_alternative<core::ControllerWorldCommand>(
                                            item) ||
                                        std::holds_alternative<core::ControllerMoveCharacter>(
                                            item) ||
                                        std::holds_alternative<core::ControllerMoveInteractable>(
                                            item) ||
                                        std::holds_alternative<core::ControllerMoveOffscreen>(item);
                                    if (const auto* move =
                                            std::get_if<core::ControllerMoveOffscreen>(&item)) {
                                        auto visible = interactable_visibility(move->instance);
                                        if (!visible)
                                            return Result::failure(std::move(visible).error());
                                        if (visible.value().visible ||
                                            visible.value().revision.number() != move->revision)
                                            return Result::failure(
                                                {diagnostic("runtime.stale_visibility_revision",
                                                            "Off-screen relocation requires a "
                                                            "current invisible Interactable")});
                                    }
                                    std::optional<ControllerLayoutFade> fade;
                                    const auto supersede = [&](const auto& key, const auto& owner) {
                                        std::erase_if(layout_fades, [&](const auto& previous) {
                                            return previous.target == key &&
                                                   previous.owner == owner;
                                        });
                                    };
                                    if (const auto* mount =
                                            std::get_if<core::ControllerMountLayout>(&item);
                                        mount) {
                                        supersede(mount->mount.key, mount->mount.owner);
                                        if (mount->entrance)
                                            fade = ControllerLayoutFade{mount->mount.key,
                                                                        mount->mount.owner,
                                                                        mount->entrance->duration,
                                                                        mount->entrance->skippable};
                                    }
                                    if (const auto* unmount =
                                            std::get_if<core::ControllerUnmountLayout>(&item);
                                        unmount) {
                                        supersede(unmount->key, unmount->owner);
                                        if (unmount->exit)
                                            fade = ControllerLayoutFade{
                                                unmount->key, unmount->owner,
                                                unmount->exit->duration, unmount->exit->skippable};
                                    }
                                    if (fade)
                                        layout_fades.push_back(std::move(*fade));
                                    return RuntimeCommandGateway::apply_controller_state_command(
                                        m_project, candidate, item,
                                        m_kernel->world().drop_move_source());
                                } else if constexpr (std::is_same_v<Command,
                                                                    core::ControllerAudioCommand>) {
                                    using Result = core::Result<void, core::Diagnostics>;
                                    auto valid = RuntimeCommandGateway::validate_controller_audio(
                                        m_project, item);
                                    if (!valid)
                                        return valid;
                                    if (m_pending_audio)
                                        return Result::failure(
                                            {diagnostic("runtime.audio_operation_pending",
                                                        "A blocking audio operation must finish "
                                                        "before Controller audio")});
                                    core::PresentationOwner owner{
                                        candidate.session_presentation_owner()};
                                    if (!candidate.flow_stack().empty()) {
                                        const auto& top = candidate.flow_stack().back();
                                        if (const auto* scene = std::get_if<core::SceneFrame>(&top))
                                            owner = core::ScenePresentationOwner{scene->frame_id,
                                                                                 scene->scene};
                                        else if (const auto* dialogue =
                                                     std::get_if<core::DialogueFrame>(&top))
                                            owner = core::DialoguePresentationOwner{
                                                dialogue->frame_id, dialogue->dialogue};
                                    }
                                    std::optional<core::AudioSpatialSource> spatial;
                                    if (item.spatial_binding) {
                                        spatial.emplace(
                                            candidate.resolve_audio_spatial_origin(
                                                m_project, owner, item.spatial_binding->target),
                                            *item.spatial_binding);
                                        if (!spatial->origin) {
                                            auto missing = diagnostic(
                                                "runtime.audio_spatial_binding_unavailable",
                                                "Controller Audio Spatial Binding target is "
                                                "missing or ambiguous");
                                            if (item.causality !=
                                                core::compiled::AudioCausality::Disposable)
                                                return Result::failure({std::move(missing)});
                                            missing.severity = core::ErrorSeverity::Warning;
                                            m_kernel->report_flow_diagnostic(std::move(missing));
                                            return Result::success();
                                        }
                                    }
                                    audio.push_back({item, std::move(owner), std::move(spatial)});
                                    return Result::success();
                                } else if constexpr (std::is_same_v<Command,
                                                                    core::ControllerTransition>) {
                                    has_transition = true;
                                    if (signal_navigation || signal_feature)
                                        return core::Result<void, core::Diagnostics>::failure(
                                            {diagnostic(
                                                "runtime.controller_transition_not_last",
                                                "Controller batch requests multiple transitions")});
                                    if (m_effective_gameplay_pause.paused)
                                        return core::Result<void, core::Diagnostics>::failure(
                                            {diagnostic("runtime.controller_transition_unavailable",
                                                        "Gameplay is paused")});
                                    return RuntimeCommandGateway::apply_controller_transition(
                                        m_project, candidate, item);
                                } else if constexpr (std::is_same_v<
                                                         Command, core::MountedCompositionSignal>) {
                                    using Result = core::Result<void, core::Diagnostics>;
                                    const auto& snapshot = m_stage_occurrences.snapshot();
                                    auto valid = core::validate_mounted_composition_signal(
                                        m_project, snapshot, item);
                                    if (!valid)
                                        return valid;
                                    const auto expected = core::resolve_mounted_composition_signal(
                                        snapshot, controller->key,
                                        core::CompositionSignalEmission{item.signal, {}},
                                        controller->composition.has_value());
                                    if (!expected || expected->occurrence != item.occurrence ||
                                        expected->instance != item.instance)
                                        return Result::failure(
                                            {diagnostic("composition.controller_signal_owner",
                                                        "Controller can emit only from its own "
                                                        "Composition instance")});
                                    const auto* original_mount =
                                        m_kernel->state().mounted_stage(item.instance.mount);
                                    const auto* candidate_mount =
                                        candidate.mounted_stage(item.instance.mount);
                                    if (original_mount &&
                                        (!candidate_mount ||
                                         candidate_mount->stage != original_mount->stage))
                                        return Result::failure({diagnostic(
                                            "composition.stale_signal",
                                            "Controller batch removed the signal owner")});
                                    if (candidate.gameplay_paused() ||
                                        m_effective_gameplay_pause.paused)
                                        return Result::failure(
                                            {diagnostic("composition.controller_signal_paused",
                                                        "Gameplay is paused")});
                                    auto consumed =
                                        RuntimeExecutor::consume_composition_signal_wait(
                                            m_project, candidate, item);
                                    if (!consumed)
                                        return Result::failure(std::move(consumed).error());
                                    signal_consumed = signal_consumed || *consumed.value_if();
                                    if (!*consumed.value_if() &&
                                        std::holds_alternative<core::RoomMode>(candidate.mode())) {
                                        RuntimeWorld world(m_project, candidate);
                                        if (const auto current =
                                                candidate.current_room_presentation_owner()) {
                                            if (const auto target =
                                                    core::room_composition_signal_target(
                                                        m_project, item, *current,
                                                        world.resolved_configuration(
                                                            current->room))) {
                                                if (const auto* exit =
                                                        std::get_if<core::compiled::RoomExitRef>(
                                                            &*target)) {
                                                    if (signal_navigation || signal_feature)
                                                        return Result::failure(
                                                            {diagnostic("runtime.controller_"
                                                                        "transition_not_last",
                                                                        "Controller batch requests "
                                                                        "multiple transitions")});
                                                    signal_navigation = *exit;
                                                } else {
                                                    if (signal_navigation || signal_feature)
                                                        return Result::failure(
                                                            {diagnostic("runtime.controller_"
                                                                        "transition_not_last",
                                                                        "Controller batch requests "
                                                                        "multiple Room actions")});
                                                    signal_feature = std::get<
                                                        core::compiled::InteractionSubject>(
                                                        *target);
                                                }
                                            }
                                        }
                                    }
                                    return Result::success();
                                } else {
                                    const auto* node = m_stage_occurrences.resolve(item.occurrence);
                                    if (!node || node->transient || node->key != item.key ||
                                        node->key.mount != value.key.mount ||
                                        !node->key.address.composition_instances.empty())
                                        return core::Result<void, core::Diagnostics>::failure(
                                            {diagnostic("runtime.stale_stage_node",
                                                        "Controller transform requires a live, "
                                                        "writable authored node")});
                                    const auto* ancestor = node;
                                    while (ancestor && ancestor->occurrence != value.occurrence)
                                        ancestor =
                                            ancestor->parent
                                                ? m_stage_occurrences.resolve(*ancestor->parent)
                                                : nullptr;
                                    if (!ancestor)
                                        return core::Result<void, core::Diagnostics>::failure(
                                            {diagnostic("runtime.controller_subtree",
                                                        "Controller transform target is outside "
                                                        "its subtree")});
                                    const auto* original_mount =
                                        m_kernel->state().mounted_stage(item.key.mount);
                                    const auto* candidate_mount =
                                        candidate.mounted_stage(item.key.mount);
                                    if (original_mount &&
                                        (!candidate_mount ||
                                         candidate_mount->stage != original_mount->stage))
                                        return core::Result<void, core::Diagnostics>::failure(
                                            {diagnostic("runtime.stale_stage_node",
                                                        "Controller batch replaced or removed the "
                                                        "target Stage")});
                                    if constexpr (std::is_same_v<Command,
                                                                 core::ControllerModelCommand>)
                                        return RuntimeCommandGateway::
                                            apply_controller_model_command(
                                                m_project, candidate, *node, item,
                                                item.command.fade_ms
                                                    ? model_playback_source(item.key).get()
                                                    : nullptr);
                                    else if constexpr (std::is_same_v<Command,
                                                                      core::ControllerLightCommand>)
                                        return candidate.set_stage_node_light(m_project, item.key,
                                                                              item.patch);
                                    else if constexpr (std::is_same_v<
                                                           Command,
                                                           core::ControllerStageParametersCommand>)
                                        return candidate.set_stage_node_parameters(
                                            m_project, item.key, item.patch);
                                    else
                                        return candidate.set_stage_node_transform(
                                            m_project, item.key, item.transform);
                                }
                            },
                            command);
                        if (!changed) {
                            result.diagnostics = std::move(changed).error();
                            return;
                        }
                    }
                    if (signal_feature) {
                        // Resolve the ordinary Exploration action in a candidate executor,
                        // with read-only conditions and no bound host command services.
                        // Interaction instructions run only after this candidate is admitted.
                        RuntimeExecutor staged(m_project, m_scripts, m_presentation_model,
                                               std::move(candidate),
                                               m_kernel->gateway().generation());
                        if (m_command_builder) {
                            auto reference =
                                staged.command_builder_reference(*signal_feature, m_runtime_locale);
                            if (!reference) {
                                result.diagnostics = as_diagnostics(std::move(reference).error());
                                return;
                            }
                            const auto& subject = reference.value();
                            if (!subject.live || !subject.available || !subject.enabled ||
                                !subject.visible) {
                                result.diagnostics = {diagnostic(
                                    "runtime.command_builder_subject_unavailable",
                                    "Command Builder subject press is not currently available")};
                                return;
                            }
                            builder_candidate = *m_command_builder;
                            builder_candidate->captured_subject = *signal_feature;
                            if (std::ranges::find(builder_candidate->captured_subjects,
                                                  *signal_feature) ==
                                builder_candidate->captured_subjects.end())
                                builder_candidate->captured_subjects.push_back(*signal_feature);
                            ++builder_candidate->capture_revision;
                        } else {
                            auto offers = staged.verb_offers(*signal_feature, m_runtime_locale);
                            if (!offers) {
                                result.diagnostics = as_diagnostics(std::move(offers).error());
                                return;
                            }
                            auto reachability = staged.exploration_reachability(*signal_feature);
                            if (!reachability ||
                                std::holds_alternative<core::compiled::VisualOnlyReachability>(
                                    *reachability)) {
                                result.diagnostics = {
                                    diagnostic("composition.controller_feature_unavailable",
                                               "Controller Room Feature requires an admitted "
                                               "Exploration subject")};
                                return;
                            }
                            if (const auto* approach =
                                    std::get_if<core::compiled::ApproachExitReachability>(
                                        &*reachability)) {
                                signal_navigation = core::compiled::RoomExitRef{
                                    staged.state().current_room_presentation_owner()->room,
                                    approach->exit};
                            } else {
                                if (!staged.interaction_subject_available(*signal_feature)) {
                                    result.diagnostics = {
                                        diagnostic("composition.controller_feature_unavailable",
                                                   "Controller Room Feature is not available for "
                                                   "interaction")};
                                    return;
                                }
                                std::vector<const core::VerbOfferView*> primary;
                                for (const auto& offer : offers.value())
                                    if (offer.primary)
                                        primary.push_back(&offer);
                                if (primary.size() == 1 &&
                                    primary.front()->binding_order.size() == 1 &&
                                    primary.front()->slot ==
                                        primary.front()->binding_order.front()) {
                                    auto invoked =
                                        staged.interact(primary.front()->verb,
                                                        {{primary.front()->slot, *signal_feature}});
                                    if (!invoked) {
                                        result.diagnostics =
                                            as_diagnostics(std::move(invoked).error());
                                        return;
                                    }
                                    auto dismissed = staged.dismiss_verb_menu();
                                    if (!dismissed) {
                                        result.diagnostics = std::move(dismissed).error();
                                        return;
                                    }
                                    feature_menu = false;
                                    has_transition = true;
                                } else {
                                    auto presented = staged.present_verb_menu(*signal_feature);
                                    if (!presented) {
                                        result.diagnostics = std::move(presented).error();
                                        return;
                                    }
                                    feature_menu = true;
                                    if (primary.size() > 1) {
                                        std::vector<core::VerbId> verbs;
                                        for (const auto* offer : primary)
                                            verbs.push_back(offer->verb);
                                        result.events.emplace_back(
                                            runtime::ObservationEvent{core::RuntimeObservation{
                                                core::VerbOfferAmbiguityObservation{
                                                    *signal_feature, std::move(verbs)}}});
                                    }
                                }
                            }
                        }
                        candidate = std::move(staged.state());
                    }
                    if (signal_navigation) {
                        auto changed = RuntimeCommandGateway::apply_controller_transition(
                            m_project, candidate, core::ControllerNavigate{*signal_navigation});
                        if (!changed) {
                            result.diagnostics = std::move(changed).error();
                            return;
                        }
                        has_transition = true;
                    }
                    const bool navigation = has_transition && !candidate.flow_stack().empty() &&
                                            std::holds_alternative<core::RoomTransitionFrame>(
                                                candidate.flow_stack().back());
                    if (navigation) {
                        // Room guards and before-hooks run on the candidate. Preserve the
                        // predecessor of the whole callback, not only the Room switch.
                        m_kernel->m_room_precommit_state = m_kernel->state();
                        m_kernel->m_controller_room_precommit = true;
                        m_kernel->gateway().set_controller_precommit(true);
                    } else if (has_transition || signal_consumed || world_changed ||
                               !layout_fades.empty() || feature_menu || builder_candidate ||
                               candidate.desired_mounted_stages() !=
                                   m_kernel->state().desired_mounted_stages() ||
                               candidate.mounted_layouts() != m_kernel->state().mounted_layouts() ||
                               candidate.model_playback_state() !=
                                   m_kernel->state().model_playback_state() ||
                               candidate.desired_audio() != m_kernel->state().desired_audio()) {
                        stage_spatial_cut(m_kernel->state());
                    }
                    m_kernel->state() = std::move(candidate);
                    m_pending_controller_recording =
                        PendingControllerRecording{value, m_playback_step, m_playback};
                    m_pending_controller_recording->audio = std::move(audio);
                    m_pending_controller_recording->layout_fades = std::move(layout_fades);
                    if (builder_candidate) {
                        m_pending_controller_recording->previous_builder = m_command_builder;
                        m_command_builder = std::move(builder_candidate);
                    }
                    if (feature_menu) {
                        m_pending_controller_recording->previous_selection =
                            PendingControllerRecording::FeatureSelection{
                                m_selection, m_verb_menu_open, m_interaction_trigger_context,
                                m_interaction_presentation_parent};
                        m_selection = {*signal_feature};
                        m_verb_menu_open = *feature_menu;
                        m_interaction_trigger_context.reset();
                        m_interaction_presentation_parent.reset();
                    }
                    record_structural_mutation();
                    if (navigation) {
                        result.diagnostics = run_kernel(result.events, result.observations);
                        if (has_blocking_diagnostic(result.diagnostics)) {
                            m_kernel->rollback_room_precommit();
                            if (m_kernel->pending_presentation_operation())
                                m_kernel->rollback_pending_presentation();
                            result.events.clear();
                            result.observations.clear();
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::CompositionSignalInput>) {
                    if ((value.operation || value.marker_index) &&
                        !m_presentation.consume_composition_marker(value)) {
                        result.diagnostics.push_back(
                            diagnostic("composition.stale_marker",
                                       "Unknown or already consumed Composition marker"));
                        return;
                    }
                    auto validated = core::validate_mounted_composition_signal(
                        m_project, m_stage_occurrences.snapshot(), value.emission);
                    if (!validated)
                        result.diagnostics = std::move(validated).error();
                    else {
                        // A non-awaited stage-motion cue publishes before its next
                        // Scene instruction is entered. Its time-zero crossing can
                        // therefore arrive before the next frame's AdvanceTime.
                        // Arm an immediately following signal wait before routing.
                        if (value.operation && !m_kernel->state().blocker() &&
                            !m_kernel->state().flow_stack().empty()) {
                            const auto* frame = std::get_if<core::SceneFrame>(
                                &m_kernel->state().flow_stack().back());
                            if (frame && frame->position.next_step &&
                                std::holds_alternative<core::SceneStepReady>(
                                    frame->position.substate)) {
                                const auto* definition = m_project.find_scene(frame->scene);
                                if (definition &&
                                    std::ranges::any_of(
                                        definition->program.instructions,
                                        [&](const auto& instruction) {
                                            const auto* wait = std::get_if<
                                                core::compiled::WaitCompositionSignalInstruction>(
                                                &instruction);
                                            return wait && wait->id == *frame->position.next_step;
                                        })) {
                                    result.diagnostics =
                                        run_kernel(result.events, result.observations);
                                    if (has_blocking_diagnostic(result.diagnostics))
                                        return;
                                }
                            }
                        }
                        auto consumed = m_kernel->consume_composition_signal_wait(value.emission);
                        if (!consumed)
                            result.diagnostics = std::move(consumed).error();
                        else if (*consumed.value_if()) {
                            record_structural_mutation();
                            result.diagnostics = run_kernel(result.events, result.observations);
                        } else if (std::holds_alternative<core::RoomMode>(
                                       m_kernel->state().mode())) {
                            // The foreground Scene semantic wait always has first refusal.
                            // Only the actual Current Room visit may route an Exploration action.
                            if (const auto current =
                                    m_kernel->state().current_room_presentation_owner())
                                if (const auto target = core::room_composition_signal_target(
                                        m_project, value.emission, *current,
                                        m_kernel->m_world.resolved_configuration(current->room)))
                                    result = std::visit(
                                        [&](const auto& action) {
                                            using A = std::decay_t<decltype(action)>;
                                            if constexpr (std::is_same_v<
                                                              A,
                                                              core::compiled::InteractionSubject>)
                                                return apply_input(
                                                    core::PrimaryActivateInput{action});
                                            else
                                                return apply_input(core::NavigateRoomInput{
                                                    action.exit_id, action.room});
                                        },
                                        *target);
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::LayoutSignalInput>) {
                    auto validated = m_kernel->state().validate_layout_signal(
                        m_project, value.owner, value.key, value.occurrence, value.signal,
                        value.fields);
                    if (!validated)
                        result.diagnostics = std::move(validated).error();
                    else {
                        result.observations.emplace_back(core::LayoutSignalObservation{
                            value.owner, value.key, value.occurrence, value.signal, value.fields});
                        if (!try_dialogue_interrupt_from_layout_signal(value, result)) {
                            auto consumed = m_kernel->consume_layout_signal_wait(value);
                            if (!consumed)
                                result.diagnostics = std::move(consumed).error();
                            else if (*consumed.value_if()) {
                                record_structural_mutation();
                                result.diagnostics = run_kernel(result.events, result.observations);
                            }
                        }
                    }
                } else if constexpr (std::is_same_v<T, core::CommitLayoutStateInput>) {
                    auto committed = m_kernel->state().commit_layout_state(
                        m_project, value.owner, value.key, value.occurrence, value.scope,
                        value.value);
                    if (!committed)
                        result.diagnostics = std::move(committed).error();
                    else
                        record_structural_mutation();
                } else if constexpr (std::is_same_v<T, core::ClearLayoutStateInput>) {
                    auto cleared = m_kernel->state().clear_layout_state(
                        m_project, value.owner, value.key, value.occurrence, value.scope);
                    if (!cleared)
                        result.diagnostics = std::move(cleared).error();
                    else
                        record_structural_mutation();
                } else if constexpr (std::is_same_v<T, core::DismissLayoutInput>) {
                    const auto& mounted = m_kernel->state().mounted_layouts();
                    const auto found = std::find_if(mounted.begin(), mounted.end(),
                                                    [&](const core::DesiredMountedLayout& item) {
                                                        return item.owner == value.owner &&
                                                               item.key == value.key &&
                                                               item.occurrence &&
                                                               *item.occurrence == value.occurrence;
                                                    });
                    if (found == mounted.end()) {
                        result.diagnostics = {{.code = "execution.stale_layout_dismissal",
                                               .message = "Layout dismissal references a stale "
                                                          "Mount occurrence"}};
                    } else {
                        auto dismissed =
                            m_kernel->state().remove_mounted_layout(value.key, value.owner);
                        if (!dismissed)
                            result.diagnostics = std::move(dismissed).error();
                    }
                } else if constexpr (std::is_same_v<T, core::PresentInventoryInput>) {
                    auto presented = m_kernel->present_inventory(
                        value.inventory, value.layout, value.trigger_context,
                        value.presentation_parent, value.coexist);
                    if (!presented)
                        result.diagnostics = std::move(presented).error();
                } else if constexpr (std::is_same_v<T, core::PresentContextualLayoutInput>) {
                    auto presented = m_kernel->present_contextual_layout(
                        value.layout, value.instance, value.trigger_context,
                        value.presentation_parent);
                    if (!presented)
                        result.diagnostics = std::move(presented).error();
                } else if constexpr (std::is_same_v<T, core::SaveRuntimeInput>) {
                    if (value.slot.is_autosave()) {
                        (void)m_checkpoint_service.request(core::DeferredAutosaveRequest{});
                    } else {
                        auto requested =
                            m_checkpoint_service.request(core::ManualSaveRequest{value.slot});
                        if (const auto* failed =
                                std::get_if<core::CheckpointSaveFailed>(&requested))
                            result.diagnostics = failed->diagnostics;
                        else
                            result.events.emplace_back(runtime::SaveOutcomeEvent{core::SaveOutcome{
                                value.slot, core::SaveOutcomeStatus::Saved, false}});
                    }
                } else if constexpr (std::is_same_v<T, core::LoadRuntimeInput>) {
                    m_command_builder.reset();
                    m_session_replacement_request = core::RuntimeInputMessage{value};
                } else if constexpr (std::is_same_v<T, core::RollbackInput> ||
                                     std::is_same_v<T, core::RollforwardInput> ||
                                     std::is_same_v<T, core::TextLogJumpInput>) {
                    if (rollback_target(input))
                        m_session_replacement_request = input;
                    else
                        result.diagnostics.push_back(diagnostic("rollback.target_unavailable",
                                                                "Rollback target is unavailable."));
                } else if constexpr (std::is_same_v<T, core::BeginPlaybackInput>) {
                    m_profile.begin_recording();
                    m_playback = true;
                    m_controller_replay = false;
                    m_controller_replay_position = 0;
                    m_controller_replay_lineage = {};
                    m_recorded_controller_batches.clear();
                    m_recorded_stage_activity_outcomes.clear();
                    m_recorded_audio_seek_receipts.clear();
                    m_recorded_audio_boundaries.clear();
                    m_audio_seek_replay_position = 0;
                    reset_audio_replay_lineage();
                    m_audio_replay_active = false;
                    m_presentation.set_audio_replay(false);
                    m_activity_replay_position = 0;
                    m_playback_step = 0;
                    m_transaction_impacts.record(runtime::MutationImpact::ObservationInvalidated);
                } else if constexpr (std::is_same_v<T, core::EndPlaybackInput>) {
                    m_profile.end_replay();
                    m_playback = false;
                    m_controller_replay = false;
                    m_audio_replay_active = false;
                    m_presentation.set_audio_replay(false);
                    reset_audio_replay_lineage();
                    m_transaction_impacts.record(runtime::MutationImpact::ObservationInvalidated);
                } else if constexpr (std::is_same_v<T, core::ClearPlaybackInput>) {
                    m_profile.end_replay();
                    m_recorded_controller_batches.clear();
                    m_recorded_stage_activity_outcomes.clear();
                    m_recorded_audio_seek_receipts.clear();
                    m_recorded_audio_boundaries.clear();
                    m_audio_seek_replay_position = 0;
                    reset_audio_replay_lineage();
                    m_audio_replay_active = false;
                    m_presentation.set_audio_replay(false);
                    m_activity_replay_position = 0;
                    m_controller_replay = false;
                    m_controller_replay_position = 0;
                    m_controller_replay_lineage = {};
                    m_playback_step = 0;
                    m_transaction_impacts.record(runtime::MutationImpact::ObservationInvalidated);
                } else if constexpr (std::is_same_v<T, core::ReplayPlaybackInput>) {
                    m_profile.begin_replay();
                    m_playback = false;
                    m_controller_replay = true;
                    if (value.audio_seek_receipts)
                        m_recorded_audio_seek_receipts = *value.audio_seek_receipts;
                    m_audio_seek_replay_position = 0;
                    reset_audio_replay_lineage();
                    // Controller/Activity-only recordings have no audio
                    // boundary stream. They retain ordinary playback behavior.
                    m_audio_replay_active = value.audio_seek_receipts.has_value() ||
                                            !m_recorded_audio_boundaries.empty() ||
                                            !m_recorded_audio_seek_receipts.empty();
                    m_presentation.set_audio_replay(m_audio_replay_active);
                    m_controller_replay_position = 0;
                    m_activity_replay_position = 0;
                    m_controller_replay_lineage = {};
                    m_playback_step = 0;
                    m_transaction_impacts.record(runtime::MutationImpact::ObservationInvalidated);
                } else if constexpr (std::is_same_v<T, core::UndoPlaybackStepInput>) {
                    if (m_playback_step == 0)
                        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
                    else {
                        --m_playback_step;
                        m_transaction_impacts.record(
                            runtime::MutationImpact::ObservationInvalidated);
                    }
                } else if constexpr (std::is_same_v<T, core::CompleteStageActivityInput> ||
                                     std::is_same_v<T, core::MockStageActivityOutcomeInput> ||
                                     std::is_same_v<T, core::ReplayStageActivityOutcomeInput>) {
                    const auto& state = m_kernel->state();
                    const auto* blocker = active_blocker<core::StageActivityFlowBlocker>(*m_kernel);
                    const auto* frame =
                        state.flow_stack().empty()
                            ? nullptr
                            : std::get_if<core::SceneFrame>(&state.flow_stack().back());
                    if (!blocker || !frame || !frame->position.next_step) {
                        result.diagnostics = {
                            diagnostic(std::is_same_v<T, core::CompleteStageActivityInput>
                                           ? "execution.stale_stage_activity"
                                           : "runtime.no_active_stage_activity",
                                       "Activity settlement requires an active invocation")};
                        return;
                    }
                    if constexpr (std::is_same_v<T, core::ReplayStageActivityOutcomeInput>) {
                        if (!m_controller_replay || value.ordinal != m_activity_replay_position ||
                            value.scene != frame->scene ||
                            value.step != *frame->position.next_step) {
                            result.diagnostics = {
                                diagnostic("runtime.activity_replay_order",
                                           "Recorded Activity settlement does not match the active "
                                           "replay invocation")};
                            return;
                        }
                    } else if (m_controller_replay) {
                        result.diagnostics = {diagnostic(
                            "runtime.activity_replay_order",
                            "Live or mock settlement is not admitted during Activity replay")};
                        return;
                    }
                    const auto settlement = [&] {
                        if constexpr (std::is_same_v<T, core::MockStageActivityOutcomeInput>)
                            return core::StageActivitySettlement::Finished;
                        else
                            return value.settlement;
                    }();
                    const core::ReplayStageActivityOutcomeInput recorded{
                        m_recorded_stage_activity_outcomes.size(),
                        frame->scene,
                        *frame->position.next_step,
                        settlement,
                        value.outcome,
                        value.payload,
                        blocker->inputs};
                    auto completed = [&]() -> core::Result<void, core::Diagnostics> {
                        if constexpr (std::is_same_v<T, core::CompleteStageActivityInput>)
                            return m_kernel->complete_stage_activity(value);
                        else {
                            return m_kernel->complete_stage_activity(
                                {state.presentation_session_id(), blocker->owner, blocker->handle,
                                 settlement, value.outcome, value.payload, value.expect_inputs});
                        }
                    }();
                    if (!completed) {
                        result.diagnostics = std::move(completed).error();
                        if (m_kernel->state().execution_fault())
                            m_checkpoint_service.fail_deferred_activity_save();
                        return;
                    }
                    if constexpr (std::is_same_v<T, core::ReplayStageActivityOutcomeInput>)
                        ++m_activity_replay_position;
                    else if (m_playback)
                        m_recorded_stage_activity_outcomes.push_back({m_playback_step, recorded});
                    record_structural_mutation();
                    result.diagnostics = run_kernel(result.events, result.observations);
                } else if constexpr (std::is_same_v<T, core::CompletePresentationInput> ||
                                     std::is_same_v<T, core::CancelPresentationInput>) {
                    std::optional<core::Diagnostic> failure;
                    std::optional<PlaybackWaitOutcomeKind> outcome;
                    if constexpr (std::is_same_v<T, core::CancelPresentationInput>) {
                        failure = value.failure;
                        outcome = value.outcome;
                    } else {
                        outcome = value.outcome;
                    }
                    result.diagnostics =
                        complete_presentation(value.operation, value.owner, value.completion,
                                              std::is_same_v<T, core::CancelPresentationInput>,
                                              std::move(failure), outcome);
                    if (!has_blocking_diagnostic(result.diagnostics)) {
                        auto continued = run_kernel(result.events, result.observations);
                        core::append_diagnostics(result.diagnostics, std::move(continued));
                    }
                } else if constexpr (std::is_same_v<T, core::CompleteAudioInput> ||
                                     std::is_same_v<T, core::CancelAudioInput>) {
                    if (m_audio_replay_active) {
                        result.diagnostics = {
                            diagnostic("runtime.audio_replay_order",
                                       "Live audio completion cannot settle a replay invocation")};
                        return;
                    }
                    if (std::erase(m_abandoned_audio, value.operation) != 0)
                        return;
                    result.diagnostics =
                        complete_audio(value.operation, value.owner, value.completion,
                                       std::is_same_v<T, core::CancelAudioInput>);
                    if (result.diagnostics.empty()) {
                        record_audio_boundary(value.operation,
                                              std::is_same_v<T, core::CancelAudioInput>
                                                  ? core::AudioBoundaryOutcome::Cancelled
                                                  : core::AudioBoundaryOutcome::Completed);
                        result.diagnostics = run_kernel(result.events, result.observations);
                    }
                } else if constexpr (std::is_same_v<T, core::ReplayAudioBoundaryInput>) {
                    result.diagnostics = replay_audio_boundary(value);
                    if (result.diagnostics.empty())
                        result.diagnostics = run_kernel(result.events, result.observations);
                } else if constexpr (std::is_same_v<T, core::AcknowledgeAudioTerminationInput>) {
                    if (m_audio_replay_active) {
                        result.diagnostics = {
                            diagnostic("runtime.audio_replay_order",
                                       "Live audio termination cannot settle a replay operation")};
                        return;
                    }
                    record_audio_boundary(value.operation, core::AudioBoundaryOutcome::Terminated);
                    std::erase_if(m_scene_event_audio_operations,
                                  [&](const SceneEventAudioOperation& candidate) {
                                      return candidate.operation == value.operation;
                                  });
                    result.diagnostics =
                        handle_synchronized_dialogue_voice_termination(value.operation);
                    if (result.diagnostics.empty())
                        result.diagnostics = run_kernel(result.events, result.observations);
                } else if constexpr (std::is_same_v<T, core::LayoutProfileEventInput>) {
                    apply_layout_profile_event(value, result);
                } else
                    static_assert(always_false<T>, "Unhandled RuntimeInputMessage alternative");
            },
            input.value);

    if (input.holds<core::ControllerCommandBatchInput>() &&
        has_blocking_diagnostic(result.diagnostics)) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        return result;
    }
    drain_script_inputs(result.events, result.observations, result.diagnostics);
    collect_runtime_actions(result.diagnostics);
    drain_pending_events(result.events);
    if (!has_blocking_diagnostic(result.diagnostics))
        drain_deferred_commands(result.events, result.observations, result.diagnostics);
    else
        m_kernel->gateway().command_queue().clear();
    attach_runtime_context(result.diagnostics, *m_kernel);
    if (has_blocking_diagnostic(result.diagnostics))
        result.disposition = runtime::RuntimeInputDisposition::Failed;
    core::RuntimeObservation state_observation{core::RuntimeStateObservation{
        .mode = m_kernel->state().mode(),
        .active_frame =
            m_kernel->state().flow_stack().empty()
                ? std::nullopt
                : std::optional{core::flow_frame_id(m_kernel->state().flow_stack().back())},
        .blocker = m_kernel->state().blocker()
                       ? std::optional{core::flow_blocker_kind(*m_kernel->state().blocker())}
                       : std::nullopt,
        .game_completed = m_kernel->state().game_completed()}};
    result.observations.push_back(state_observation);
    result.events.emplace_back(runtime::ObservationEvent{std::move(state_observation)});
    if (m_playback && !input.holds<core::ControllerCommandBatchInput>()) {
        core::RuntimeObservation playback_observation{core::PlaybackObservation{
            m_playback_step++, result.disposition == runtime::RuntimeInputDisposition::Handled}};
        result.observations.push_back(playback_observation);
        result.events.emplace_back(runtime::ObservationEvent{std::move(playback_observation)});
    }
    return result;
}

} // namespace noveltea::runtime
