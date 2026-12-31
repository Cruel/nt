#include "runtime_session_internal.hpp"

#include "composition_input_change.hpp"

namespace noveltea::runtime {

bool RuntimeSession::Impl::source_owner_is_current(
    const runtime::DeferredRuntimeCommand& command) const noexcept
{
    if (command.payload.holds<runtime::RequestAutosaveCommand>() || !command.source.frame)
        return true;
    return !m_kernel->state().flow_stack().empty() &&
           core::flow_frame_id(m_kernel->state().flow_stack().back()) == *command.source.frame;
}

core::Diagnostics
RuntimeSession::Impl::start_detached_scene(const StartDetachedSceneCommand& command,
                                           const RuntimeSourceContext& source)
{
    auto started =
        m_kernel->flow().start_detached(command.scene, command.owner, command.inputs, source.frame);
    if (!started)
        return std::move(started).error();

    record_structural_mutation();
    return {};
}

void RuntimeSession::Impl::run_detached_flows(std::vector<runtime::RuntimeEvent>& events,
                                              std::vector<core::RuntimeObservation>& observations,
                                              core::Diagnostics& diagnostics,
                                              std::chrono::milliseconds elapsed)
{
    if (m_running_detached_flows || m_activity_preentry_boundary ||
        activity_preentry(m_kernel->state()) ||
        active_blocker<core::StageActivityFlowBlocker>(*m_kernel) ||
        m_kernel->state().detached_flow_executions().empty())
        return;

    struct ScopedFlag {
        bool& flag;
        explicit ScopedFlag(bool& target) noexcept : flag(target) { flag = true; }
        ~ScopedFlag() noexcept { flag = false; }
    };
    const ScopedFlag running_guard(m_running_detached_flows);
    // Detached execution temporarily installs a different Flow stack. Capture
    // the predecessor in the foreground context for a filter publication cut.
    auto source_state = m_kernel->state();
    auto summary = m_kernel->flow().run_detached_flows([&]() -> core::DetachedFlowStepResult {
        core::DetachedFlowStepResult step;
        bool can_run = true;
        if (elapsed.count() > 0) {
            if (const auto* blocker = active_blocker<core::DurationFlowBlocker>(*m_kernel)) {
                auto advanced = m_kernel->advance(blocker->owner, blocker->handle, elapsed);
                if (!advanced) {
                    core::append_diagnostics(step.diagnostics, std::move(advanced).error());
                    can_run = false;
                    step.failed = true;
                } else {
                    can_run = *advanced.value_if();
                    if (can_run)
                        record_structural_mutation();
                }
            }
        }

        if (can_run && !m_kernel->state().blocker() &&
            std::holds_alternative<core::FlowMode>(m_kernel->state().mode())) {
            auto branch_diagnostics = run_kernel(events, observations);
            if (!branch_diagnostics.empty()) {
                core::append_diagnostics(step.diagnostics, std::move(branch_diagnostics));
                step.failed = true;
            }
        }
        return step;
    });
    if (!summary.diagnostics.empty())
        core::append_diagnostics(diagnostics, std::move(summary.diagnostics));
    if (summary.state_changed)
        record_structural_mutation();
    if (!has_blocking_diagnostic(diagnostics) && !m_kernel->pending_presentation_operation() &&
        !m_kernel->room_precommit_active() &&
        source_state.desired_audio_filters() != m_kernel->state().desired_audio_filters()) {
        stage_spatial_cut(std::move(source_state));
    }
}

void RuntimeSession::Impl::stage_spatial_cut(core::SessionState source_state)
{
    std::optional<core::RoomPresentationResolution> source_room;
    if (m_kernel->room_presentation())
        source_room = *m_kernel->room_presentation();
    m_kernel->stage_pending_presentation(PendingSpatialCutOperation{}, std::move(source_state),
                                         std::move(source_room));
}

void RuntimeSession::Impl::attach_command_context(
    core::Diagnostics& diagnostics, const runtime::DeferredRuntimeCommand& command) const
{
    if (!command.source.diagnostic)
        return;
    for (auto& item : diagnostics) {
        if (!item.runtime_context)
            item.runtime_context =
                std::make_shared<const core::RuntimeDiagnosticContext>(*command.source.diagnostic);
    }
}

core::Diagnostics
RuntimeSession::Impl::execute_deferred_command(const DeferredRuntimeCommand& command)
{
    if (!source_owner_is_current(command)) {
        core::Diagnostics diagnostics{
            diagnostic("runtime.stale_command_source",
                       "Deferred runtime command source frame is stale or no longer active")};
        attach_command_context(diagnostics, command);
        return diagnostics;
    }

    core::Diagnostics diagnostics;
    std::visit(
        [&](const auto& payload) {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, runtime::MoveInteractableCommand>) {
                auto changed = m_kernel->world().move_interactable(
                    payload.interactable, payload.target,
                    payload.require_drop ? InteractableRoomPresentationPolicy::Drop
                                         : InteractableRoomPresentationPolicy::Resolve,
                    payload.drop);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::SetInteractableWorldStateCommand>) {
                if (payload.location) {
                    auto changed = m_kernel->world().move_interactable(payload.interactable,
                                                                       *payload.location);
                    if (!changed)
                        diagnostics = std::move(changed).error();
                }
                if (diagnostics.empty() && payload.enabled) {
                    auto changed = m_kernel->world().set_interactable_enabled(payload.interactable,
                                                                              *payload.enabled);
                    if (!changed)
                        diagnostics = std::move(changed).error();
                }
                if (diagnostics.empty() && payload.visible) {
                    auto changed = m_kernel->world().set_interactable_visible(payload.interactable,
                                                                              *payload.visible);
                    if (!changed)
                        diagnostics = std::move(changed).error();
                }
            } else if constexpr (std::is_same_v<T, runtime::SetCharacterWorldStateCommand>) {
                if (payload.location) {
                    auto changed =
                        m_kernel->world().move_character(payload.character, *payload.location);
                    if (!changed)
                        diagnostics = std::move(changed).error();
                }
                if (diagnostics.empty() && payload.enabled) {
                    auto changed = m_kernel->world().set_character_enabled(payload.character,
                                                                           *payload.enabled);
                    if (!changed)
                        diagnostics = std::move(changed).error();
                }
                if (diagnostics.empty() && payload.visible) {
                    auto changed = m_kernel->world().set_character_visible(payload.character,
                                                                           *payload.visible);
                    if (!changed)
                        diagnostics = std::move(changed).error();
                }
            } else if constexpr (std::is_same_v<T, runtime::NavigateRoomCommand>) {
                auto changed = m_kernel->navigate(payload.exit.exit_id);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::StartTransientSceneCommand>) {
                auto changed = m_kernel->start_transient(payload.scene);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::StartTransientDialogueCommand>) {
                auto changed = m_kernel->start_transient(payload.dialogue);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::CallChildSceneCommand>) {
                if (m_kernel->state().flow_stack().empty())
                    diagnostics.push_back(diagnostic("runtime.invalid_child_request",
                                                     "Child Scene requires an active flow frame"));
                else {
                    auto changed = m_kernel->flow().call_child(
                        payload.scene,
                        core::flow_frame_position(m_kernel->state().flow_stack().back()));
                    if (!changed)
                        diagnostics = std::move(changed).error();
                }
            } else if constexpr (std::is_same_v<T, runtime::StartDetachedSceneCommand>) {
                diagnostics = start_detached_scene(payload, command.source);
            } else if constexpr (std::is_same_v<T, runtime::CallChildDialogueCommand>) {
                if (m_kernel->state().flow_stack().empty())
                    diagnostics.push_back(
                        diagnostic("runtime.invalid_child_request",
                                   "Child Dialogue requires an active flow frame"));
                else {
                    auto changed = m_kernel->flow().call_child(
                        payload.dialogue, payload.start_block,
                        core::flow_frame_position(m_kernel->state().flow_stack().back()));
                    if (!changed)
                        diagnostics = std::move(changed).error();
                }
            } else if constexpr (std::is_same_v<T, runtime::TailReplaceFlowCommand>) {
                auto changed = m_kernel->flow().apply_target(payload.target);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RequestAutosaveCommand>) {
                (void)m_checkpoint_service.request(core::DeferredAutosaveRequest{});
            } else if constexpr (std::is_same_v<T, runtime::UpsertBackgroundOverrideCommand>) {
                auto changed =
                    m_kernel->state().upsert_background_override(m_project, payload.value);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemoveBackgroundOverrideCommand>) {
                auto changed = m_kernel->state().remove_background_override(payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::UpsertActorPresentationCommand>) {
                auto changed = m_kernel->state().set_actor(m_project, payload.value);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemoveActorPresentationCommand>) {
                auto changed =
                    m_kernel->state().remove_actor(m_project, payload.key, payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::UpsertPresentationPropCommand>) {
                auto changed = m_kernel->state().upsert_presentation_prop(m_project, payload.value);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemovePresentationPropCommand>) {
                auto changed =
                    m_kernel->state().remove_presentation_prop(payload.instance, payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::UpsertPresentationEnvironmentCommand>) {
                auto changed =
                    m_kernel->state().upsert_presentation_environment(m_project, payload.value);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemovePresentationEnvironmentCommand>) {
                auto changed = m_kernel->state().remove_presentation_environment(payload.instance,
                                                                                 payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<
                                     T, runtime::RemovePresentationEnvironmentsByStopKeyCommand>) {
                auto changed = m_kernel->state().remove_presentation_environments(payload.stop_key,
                                                                                  payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::UpsertMotionSelectionCommand>) {
                auto changed = m_kernel->state().upsert_motion_selection(m_project, payload.value);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemoveMotionSelectionCommand>) {
                auto changed =
                    m_kernel->state().remove_motion_selection(payload.target, payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::UpsertMaterialSelectionCommand>) {
                auto changed =
                    m_kernel->state().upsert_material_selection(m_project, payload.value);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemoveMaterialSelectionCommand>) {
                auto changed =
                    m_kernel->state().remove_material_selection(payload.target, payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::UpsertMaterialParameterCommand>) {
                auto changed =
                    m_kernel->state().upsert_material_parameter(m_project, payload.value);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemoveMaterialParameterCommand>) {
                auto changed = m_kernel->state().remove_material_parameter(
                    payload.occurrence, payload.owner, payload.material, payload.parameter);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::UpsertPostprocessEffectCommand>) {
                auto changed =
                    m_kernel->state().upsert_postprocess_effect(m_project, payload.value);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemovePostprocessEffectCommand>) {
                auto changed =
                    m_kernel->state().remove_postprocess_effect(payload.instance, payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::UpsertDesiredAudioCommand>) {
                auto changed = m_kernel->state().admit_desired_audio(m_project, payload.value);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemoveDesiredAudioCommand>) {
                auto changed =
                    m_kernel->state().remove_desired_audio(payload.instance, payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::RemoveDesiredAudioPurposeCommand>) {
                auto changed =
                    m_kernel->state().remove_desired_audio_purpose(payload.purpose, payload.owner);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::UpsertDesiredAudioFilterCommand> ||
                                 std::is_same_v<T, runtime::RemoveDesiredAudioFilterCommand>) {
                const auto& pending = m_kernel->pending_presentation_operation();
                if (pending && !std::holds_alternative<PendingSpatialCutOperation>(*pending)) {
                    diagnostics.push_back(
                        diagnostic("runtime.presentation_operation_already_pending",
                                   "Cannot change an Audio Filter during an unsettled presentation "
                                   "operation"));
                    return;
                }
                auto source_state = m_kernel->state();
                auto changed = [&]() {
                    if constexpr (std::is_same_v<T, runtime::UpsertDesiredAudioFilterCommand>)
                        return m_kernel->state().upsert_desired_audio_filter(
                            m_project, payload.value, payload.fade_ms);
                    else
                        return m_kernel->state().remove_desired_audio_filter(
                            m_project, payload.owner, payload.target, payload.kind,
                            payload.fade_ms);
                }();
                if (!changed) {
                    diagnostics = std::move(changed).error();
                } else if (!pending && !m_running_detached_flows &&
                           !m_kernel->room_precommit_active() &&
                           source_state.desired_audio_filters() !=
                               m_kernel->state().desired_audio_filters()) {
                    stage_spatial_cut(std::move(source_state));
                }
            } else if constexpr (std::is_same_v<T, runtime::UpsertMountedStageCommand> ||
                                 std::is_same_v<T, runtime::RemoveMountedStageCommand>) {
                const auto& pending = m_kernel->pending_presentation_operation();
                if (pending && !std::holds_alternative<PendingSpatialCutOperation>(*pending)) {
                    diagnostics.push_back(diagnostic(
                        "runtime.presentation_operation_already_pending",
                        "Cannot mount a Stage during an unsettled presentation operation"));
                    return;
                }
                auto source_state = m_kernel->state();
                auto changed = [&]() {
                    if constexpr (std::is_same_v<T, runtime::UpsertMountedStageCommand>)
                        return m_kernel->state().upsert_mounted_stage(m_project, payload.value);
                    else
                        return m_kernel->state().remove_mounted_stage(payload.key);
                }();
                if (!changed) {
                    diagnostics = std::move(changed).error();
                } else if (!pending && !m_kernel->room_precommit_active() &&
                           source_state.desired_mounted_stages() !=
                               m_kernel->state().desired_mounted_stages()) {
                    stage_spatial_cut(std::move(source_state));
                }
            } else if constexpr (std::is_same_v<T, runtime::UpsertMountedLayoutCommand>) {
                if (payload.entrance && m_kernel->pending_presentation_operation()) {
                    diagnostics.push_back(diagnostic(
                        "runtime.presentation_operation_already_pending",
                        "Only one finite presentation operation may be staged per runtime input"));
                    return;
                }
                const auto source_state = m_kernel->state();
                std::optional<core::RoomPresentationResolution> source_room;
                if (payload.entrance && m_kernel->room_presentation())
                    source_room = *m_kernel->room_presentation();
                auto changed = m_kernel->state().upsert_mounted_layout(m_project, payload.value);
                if (!changed) {
                    diagnostics = std::move(changed).error();
                } else if (payload.entrance &&
                           source_state.mounted_layouts() != m_kernel->state().mounted_layouts()) {
                    m_kernel->stage_pending_presentation(
                        PendingLayoutOperation{payload.value.key, payload.value.owner,
                                               payload.entrance->duration,
                                               payload.entrance->skippable, std::nullopt},
                        source_state, std::move(source_room));
                }
            } else if constexpr (std::is_same_v<T, runtime::RemoveMountedLayoutCommand>) {
                if (payload.exit && m_kernel->pending_presentation_operation()) {
                    diagnostics.push_back(diagnostic(
                        "runtime.presentation_operation_already_pending",
                        "Only one finite presentation operation may be staged per runtime input"));
                    return;
                }
                const auto source_state = m_kernel->state();
                std::optional<core::RoomPresentationResolution> source_room;
                if (payload.exit && m_kernel->room_presentation())
                    source_room = *m_kernel->room_presentation();
                auto changed = m_kernel->state().remove_mounted_layout(payload.key, payload.owner);
                if (!changed) {
                    diagnostics = std::move(changed).error();
                } else if (payload.exit &&
                           source_state.mounted_layouts() != m_kernel->state().mounted_layouts()) {
                    m_kernel->stage_pending_presentation(
                        PendingLayoutOperation{payload.key, payload.owner, payload.exit->duration,
                                               payload.exit->skippable, std::nullopt},
                        source_state, std::move(source_room));
                }
            } else if constexpr (std::is_same_v<T, runtime::SetReservedLayoutCommand>) {
                auto changed = m_kernel->state().set_layout(m_project, payload.owner, payload.slot,
                                                            payload.layout);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else if constexpr (std::is_same_v<T, runtime::ApplyModelPlaybackCommand>) {
                const auto& pending = m_kernel->pending_presentation_operation();
                if (pending && !std::holds_alternative<PendingSpatialCutOperation>(*pending)) {
                    diagnostics.push_back(
                        diagnostic("runtime.presentation_operation_already_pending",
                                   "Cannot mutate Model playback during an unsettled presentation "
                                   "operation."));
                    return;
                }
                const auto* node = m_stage_occurrences.resolve(payload.occurrence);
                if (!node || node->key != payload.key || node->transient) {
                    diagnostics.push_back(diagnostic("runtime.stale_stage_node",
                                                     "Model occurrence is no longer mounted."));
                    return;
                }
                const core::Model* model = nullptr;
                for (const auto& attachment : node->attachments)
                    if (const auto* candidate = std::get_if<core::Model>(&attachment)) {
                        if (model) {
                            diagnostics.push_back(
                                diagnostic("model.ambiguous_target", "Model target is ambiguous."));
                            return;
                        }
                        model = candidate;
                    }
                if (!model) {
                    diagnostics.push_back(
                        diagnostic("model.invalid_target", "Stage Node has no Model."));
                    return;
                }
                auto source_state = m_kernel->state();
                const auto& previous = source_state.model_playback_state();
                const auto it = previous.find(payload.key);
                const auto source =
                    payload.command.fade_ms ? model_playback_source(payload.key) : nullptr;
                auto next = core::apply_model_playback_command(
                    *model, it == previous.end() ? nullptr : &it->second, payload.command, false,
                    source.get());
                if (!next) {
                    diagnostics = std::move(next).error();
                    return;
                }
                auto changed = m_kernel->state().set_model_playback(m_project, payload.key,
                                                                    std::move(next).value());
                if (!changed)
                    diagnostics = std::move(changed).error();
                else if (!pending && !m_kernel->room_precommit_active() &&
                         source_state.model_playback_state() !=
                             m_kernel->state().model_playback_state())
                    stage_spatial_cut(std::move(source_state));
            } else if constexpr (std::is_same_v<T, runtime::SetStageLightCommand> ||
                                 std::is_same_v<T, runtime::SetStageParametersCommand> ||
                                 std::is_same_v<T, runtime::SetStageAudioCommand> ||
                                 std::is_same_v<T, runtime::SetParticleEmittingCommand>) {
                const auto& pending = m_kernel->pending_presentation_operation();
                const auto* node = m_stage_occurrences.resolve(payload.occurrence);
                if (!node || node->key != payload.key || node->transient ||
                    (pending && !std::holds_alternative<PendingSpatialCutOperation>(*pending))) {
                    diagnostics.push_back(diagnostic("runtime.stale_stage_node",
                                                     "Stage Node target is no longer available"));
                    return;
                }
                auto source_state = m_kernel->state();
                auto changed = [&] {
                    if constexpr (std::is_same_v<T, runtime::SetStageLightCommand>)
                        return m_kernel->state().set_stage_node_light(m_project, payload.key,
                                                                      payload.patch);
                    else if constexpr (std::is_same_v<T, runtime::SetStageAudioCommand>)
                        return m_kernel->state().set_stage_node_audio(m_project, payload.key,
                                                                      payload.write);
                    else if constexpr (std::is_same_v<T, runtime::SetParticleEmittingCommand>)
                        return m_kernel->state().set_stage_node_particle_emitting(
                            m_project, payload.key, payload.emitting);
                    else
                        return m_kernel->state().set_stage_node_parameters(m_project, payload.key,
                                                                           payload.patch);
                }();
                if (!changed)
                    diagnostics = std::move(changed).error();
                else if (!pending && !m_kernel->room_precommit_active() &&
                         (source_state.stage_light_state() !=
                              m_kernel->state().stage_light_state() ||
                          source_state.stage_parameter_state() !=
                              m_kernel->state().stage_parameter_state() ||
                          source_state.stage_audio_state() !=
                              m_kernel->state().stage_audio_state() ||
                          source_state.stage_particle_emitting_state() !=
                              m_kernel->state().stage_particle_emitting_state() ||
                          source_state.stage_audio_triggers() !=
                              m_kernel->state().stage_audio_triggers()))
                    stage_spatial_cut(std::move(source_state));
            } else if constexpr (std::is_same_v<T, runtime::SetCompositionInputsCommand>) {
                diagnostics = execute_composition_inputs(payload);
            } else if constexpr (std::is_same_v<T, runtime::ChangeStageTransformCommand> ||
                                 std::is_same_v<T, runtime::SelectStageCameraCommand>) {
                diagnostics = execute_stage_change(payload);
            } else if constexpr (std::is_same_v<T, runtime::SetStageNodeTransformCommand>) {
                const auto* node = m_stage_occurrences.resolve(payload.occurrence);
                if (!node || node->key != payload.key) {
                    diagnostics.push_back(diagnostic("runtime.stale_stage_node",
                                                     "Stage Node occurrence is no longer mounted"));
                    return;
                }
                auto changed = m_kernel->state().write_stage_node_transform(m_project, payload.key,
                                                                            payload.transform);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else {
                static_assert(always_false<T>, "Unhandled DeferredRuntimeCommandPayload");
            }
        },
        command.payload.value);
    if (!diagnostics.empty()) {
        attach_command_context(diagnostics, command);
        return diagnostics;
    }
    if (!command.payload.holds<runtime::RequestAutosaveCommand>())
        record_structural_mutation();
    return diagnostics;
}

bool RuntimeSession::Impl::deferred_command_held() const noexcept
{
    const auto& commands = m_kernel->gateway().command_queue().pending();
    const auto& pending = m_kernel->pending_presentation_operation();
    if (commands.empty())
        return false;
    // Everything queued after an easing waits until the easing is published.
    if (pending && (std::holds_alternative<PendingCompositionInputOperation>(*pending) ||
                    std::holds_alternative<PendingDirectTransformOperation>(*pending) ||
                    std::holds_alternative<PendingCameraSelectionOperation>(*pending)))
        return true;
    const auto duration = std::visit(
        [](const auto& payload) -> std::optional<std::uint64_t> {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, ChangeStageTransformCommand> ||
                          std::is_same_v<T, SelectStageCameraCommand>)
                return payload.timing.duration_ms;
            else
                return std::nullopt;
        },
        commands.front().payload.value);
    if (duration) {
        // An easing starts from the published picture, so an earlier cut must be published first.
        const bool eases = *duration != 0 && !m_kernel->room_precommit_active();
        return m_pending_operation_publication ||
               (pending &&
                (eases || !std::holds_alternative<PendingSpatialCutOperation>(*pending)));
    }
    return commands.front().payload.holds<SetCompositionInputsCommand>() &&
           (m_pending_operation_publication ||
            (pending && !std::holds_alternative<PendingSpatialCutOperation>(*pending)));
}

void RuntimeSession::Impl::discard_deferred_commands(const DeferredRuntimeCommand* failed)
{
    auto& commands = m_kernel->gateway().command_queue();
    std::optional<SuspendedScript> waiting;
    const auto collect = [&](const DeferredRuntimeCommand& command) {
        std::visit(
            [&](const auto& payload) {
                if constexpr (requires { payload.script; })
                    if (payload.script)
                        waiting = payload.script;
            },
            command.payload.value);
    };
    if (failed)
        collect(*failed);
    for (const auto& command : commands.pending())
        collect(command);
    commands.clear();
    if (waiting)
        (void)m_kernel->cancel_script(waiting->owner, waiting->handle);
}

core::Diagnostics
RuntimeSession::Impl::execute_composition_inputs(const SetCompositionInputsCommand& command)
{
    const auto* node = m_stage_occurrences.resolve(command.occurrence);
    if (!node || node->key != command.key || node->transient)
        return {diagnostic("runtime.stale_stage_node", "Stage Node target is no longer available")};
    const auto mounted = std::ranges::find(m_stage_occurrences.snapshot().stages, command.key.mount,
                                           &core::MountedStage::key);
    const auto* spatial = m_project.spatial();
    if (!spatial || mounted == m_stage_occurrences.snapshot().stages.end())
        return {diagnostic("runtime.stale_stage_node", "Stage is no longer mounted")};

    core::CompositionInputs current;
    const auto& saved = m_kernel->state().stage_composition_inputs();
    if (const auto found = saved.find(command.key); found != saved.end())
        current = found->second;
    auto prepared = prepare_composition_input_change(
        *spatial,
        core::property_bound_stage(m_project, m_kernel->state(), command.key.mount, mounted->stage),
        mounted->stage, command.key, std::move(current), command.change);
    if (!prepared)
        return std::move(prepared).error();
    if (command.timing.duration_ms == 0 || m_kernel->room_precommit_active())
        prepared.value().easing.inputs.clear();

    std::optional<core::PresentationFlowCompletion> completion;
    if (command.script && !prepared.value().easing.inputs.empty()) {
        auto handle = m_kernel->flow().allocate_presentation_completion_handle();
        if (!handle)
            return std::move(handle).error();
        completion = core::PresentationFlowCompletion{command.script->owner, *handle.value_if()};
    }
    // An earlier queued cut and this change publish together, from the state before the cut.
    const auto* cut_source = m_kernel->pending_presentation_operation()
                                 ? m_kernel->pending_presentation_source_state()
                                 : nullptr;
    auto source_state = cut_source ? *cut_source : m_kernel->state();
    auto changed = commit_composition_input_change(m_project, m_kernel->state(), command.key,
                                                   command.change, std::move(prepared).value());
    if (!changed)
        return std::move(changed).error();
    if (changed.value().inputs.empty()) {
        if (!cut_source && !m_kernel->room_precommit_active())
            stage_spatial_cut(std::move(source_state));
        // The Stage changed after the script asked to wait, so nothing eases any more.
        if (command.script)
            if (auto resumed =
                    m_kernel->resume_script(command.script->owner, command.script->handle);
                !resumed)
                return as_diagnostics(resumed.error());
        return {};
    }
    std::optional<core::RoomPresentationResolution> source_room;
    if (cut_source) {
        if (const auto* room = m_kernel->pending_presentation_source_room())
            source_room = *room;
    } else if (m_kernel->room_presentation()) {
        source_room = *m_kernel->room_presentation();
    }
    m_kernel->stage_pending_presentation(
        PendingCompositionInputOperation{
            core::StageNodeOperationTarget{command.key.address, command.key.mount},
            std::move(changed).value(), std::chrono::milliseconds{command.timing.duration_ms},
            command.timing.skippable, command.timing.clock, command.timing.easing, completion,
            completion ? std::optional{command.script->handle} : std::nullopt},
        std::move(source_state), std::move(source_room));
    return {};
}

StageChangeTiming RuntimeSession::Impl::admitted_timing(StageChangeTiming timing) const
{
    // A Room change that is not committed yet has no picture to ease from.
    if (m_kernel->room_precommit_active())
        timing.duration_ms = 0;
    return timing;
}

core::Diagnostics
RuntimeSession::Impl::execute_stage_change(const ChangeStageTransformCommand& command)
{
    const auto* node = m_stage_occurrences.resolve(command.occurrence);
    if (!node || node->key != command.key || node->transient)
        return {diagnostic("runtime.stale_stage_node", "Stage Node target is no longer available")};
    auto source_state = m_kernel->state();
    return publish_stage_change(m_kernel->apply_stage_transform(command.key, command.change,
                                                                admitted_timing(command.timing),
                                                                m_fast_forward),
                                command.script, std::move(source_state));
}

core::Diagnostics
RuntimeSession::Impl::execute_stage_change(const SelectStageCameraCommand& command)
{
    const auto* node = m_stage_occurrences.resolve(command.occurrence);
    const auto& stages = m_stage_occurrences.snapshot().stages;
    const auto mounted = std::ranges::find(stages, command.change.mount, &core::MountedStage::key);
    if (!node || node->key.mount != command.change.mount || mounted == stages.end() ||
        mounted->stage != command.change.stage)
        return {diagnostic("runtime.stale_stage_mount", "Stage is no longer mounted")};
    auto source_state = m_kernel->state();
    return publish_stage_change(m_kernel->apply_stage_camera(command.change,
                                                             admitted_timing(command.timing),
                                                             m_fast_forward),
                                command.script, std::move(source_state));
}

core::Diagnostics RuntimeSession::Impl::publish_stage_change(
    core::Result<AppliedStageCommand, core::Diagnostics> applied,
    const std::optional<SuspendedScript>& script, core::SessionState source_state)
{
    if (!applied)
        return std::move(applied).error();
    if (!applied.value_if()->easing) {
        if (applied.value_if()->publishes && !m_kernel->pending_presentation_operation() &&
            !m_kernel->room_precommit_active())
            stage_spatial_cut(std::move(source_state));
        // The Stage changed after the script asked to wait, so nothing eases any more.
        if (script)
            if (auto resumed = m_kernel->resume_script(script->owner, script->handle); !resumed)
                return as_diagnostics(resumed.error());
        return {};
    }
    std::optional<core::PresentationFlowCompletion> completion;
    if (script) {
        auto handle = m_kernel->flow().allocate_presentation_completion_handle();
        if (!handle) {
            m_kernel->state() = std::move(source_state);
            return std::move(handle).error();
        }
        completion = core::PresentationFlowCompletion{script->owner, *handle.value_if()};
    }
    std::optional<core::RoomPresentationResolution> source_room;
    if (m_kernel->room_presentation())
        source_room = *m_kernel->room_presentation();
    m_kernel->stage_pending_presentation(
        std::move(*applied.value_if())
            .operation(completion, script ? std::optional{script->handle} : std::nullopt),
        std::move(source_state), std::move(source_room));
    return {};
}

void RuntimeSession::Impl::drain_deferred_commands(
    std::vector<runtime::RuntimeEvent>& events, std::vector<core::RuntimeObservation>& observations,
    core::Diagnostics& diagnostics)
{
    auto& commands = m_kernel->gateway().command_queue();
    if (m_draining_deferred_commands || commands.empty() ||
        (m_kernel->pending_presentation_operation() &&
         pending_is_room_navigation(*m_kernel->pending_presentation_operation())) ||
        (m_pending_operation_publication && m_pending_operation_publication->room_navigation))
        return;
    m_draining_deferred_commands = true;
    std::size_t processed = 0;
    while (!commands.empty() && processed < m_runtime_budget.command_limit) {
        // A held command keeps its place. The queue also holds the Flow, so order is preserved.
        if (deferred_command_held()) {
            m_draining_deferred_commands = false;
            return;
        }
        auto command = commands.pop_front();
        if (!command)
            break;
        ++processed;
        const bool precommit = m_kernel->room_precommit_active();
        if (precommit && std::visit(
                             [](const auto& payload) {
                                 using T = std::decay_t<decltype(payload)>;
                                 if constexpr (std::is_same_v<T, UpsertMountedLayoutCommand>)
                                     return payload.entrance.has_value();
                                 else if constexpr (std::is_same_v<T, RemoveMountedLayoutCommand>)
                                     return payload.exit.has_value();
                                 else
                                     return std::is_same_v<T, NavigateRoomCommand> ||
                                            std::is_same_v<T, StartTransientSceneCommand> ||
                                            std::is_same_v<T, StartTransientDialogueCommand> ||
                                            std::is_same_v<T, CallChildSceneCommand> ||
                                            std::is_same_v<T, StartDetachedSceneCommand> ||
                                            std::is_same_v<T, CallChildDialogueCommand> ||
                                            std::is_same_v<T, TailReplaceFlowCommand> ||
                                            std::is_same_v<T, RequestAutosaveCommand>;
                             },
                             command->payload.value)) {
            diagnostics.push_back(
                diagnostic("runtime.room_precommit_command_forbidden",
                           "Precommit Room hooks may only queue rollback-safe state mutations"));
            m_kernel->rollback_room_precommit();
            break;
        }
        auto executed = execute_deferred_command(*command);
        if (!executed.empty()) {
            core::append_diagnostics(diagnostics, std::move(executed));
            if (precommit)
                m_kernel->rollback_room_precommit();
            else if (m_kernel->pending_presentation_operation() &&
                     std::holds_alternative<PendingSpatialCutOperation>(
                         *m_kernel->pending_presentation_operation()))
                m_kernel->rollback_pending_presentation();
            discard_deferred_commands(&*command);
            break;
        }
        // Batch queued Stage changes into the same admission candidate. Do not
        // advance gameplay past the cut before its assets have been admitted.
        if (m_kernel->pending_presentation_operation() &&
            std::holds_alternative<PendingSpatialCutOperation>(
                *m_kernel->pending_presentation_operation()))
            continue;
        if (!(command->payload).holds<runtime::RequestAutosaveCommand>() &&
            (!precommit || commands.empty())) {
            auto continued = run_kernel_once(events, observations);
            if (!continued.empty()) {
                core::append_diagnostics(diagnostics, std::move(continued));
                discard_deferred_commands();
                break;
            }
            if (m_kernel->pending_presentation_operation() &&
                pending_is_room_navigation(*m_kernel->pending_presentation_operation()))
                break;
        }
    }
    if (!commands.empty()) {
        m_transaction_budget_outcome = {.kind = runtime::RuntimeBudgetOutcomeKind::CycleRejected,
                                        .exhausted = runtime::RuntimeBudgetKind::Command,
                                        .consumed = processed};
        diagnostics.push_back(
            diagnostic("runtime.command_budget_exhausted",
                       "Deferred runtime commands exceeded the per-transaction command budget"));
        m_kernel->rollback_room_precommit();
        if (m_kernel->pending_presentation_operation() &&
            std::holds_alternative<PendingSpatialCutOperation>(
                *m_kernel->pending_presentation_operation()))
            m_kernel->rollback_pending_presentation();
        discard_deferred_commands();
    }
    m_draining_deferred_commands = false;
}

} // namespace noveltea::runtime
