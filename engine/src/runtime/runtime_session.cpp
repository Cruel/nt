#include "runtime_session_internal.hpp"

#include <noveltea/core/dialogue_cues.hpp>

namespace noveltea::runtime {
namespace {

void discover_prediction_requirements(
    const core::CompiledProject& project, const FlowPredictionContext& requirements_context,
    const std::optional<ActiveScenePredictionRoot>& active_scene,
    const std::optional<ActiveDialoguePredictionRoot>& active_dialogue,
    const std::optional<ResidentRoomPredictionRoot>& resident_room,
    FlowPredictionContextRequirements& requirements,
    FlowPredictionContextRequirements& invocation_requirements)
{
    const auto merge_requirements_into = [](FlowPredictionContextRequirements& target,
                                            const FlowPredictionProjection& projection) {
        for (const auto& property : projection.context_requirements.global_properties) {
            if (std::ranges::find(target.global_properties, property) ==
                target.global_properties.end())
                target.global_properties.push_back(property);
        }
        for (const auto& condition : projection.context_requirements.condition_facts) {
            if (std::ranges::find(target.condition_facts, condition) ==
                target.condition_facts.end())
                target.condition_facts.push_back(condition);
        }
    };
    const auto merge_requirements = [&](const FlowPredictionProjection& projection) {
        merge_requirements_into(requirements, projection);
    };

    FlowPredictor predictor(project);
    if (active_scene)
        merge_requirements(predictor.predict(*active_scene, requirements_context));
    else if (active_dialogue)
        merge_requirements(predictor.predict(*active_dialogue, requirements_context));
    else if (requirements_context.active_interaction) {
        FlowPredictionContextRequirements interaction_requirements;
        merge_requirements_into(
            interaction_requirements,
            predictor.predict(*requirements_context.active_interaction, requirements_context));
        for (const auto& property : interaction_requirements.global_properties) {
            if (std::ranges::find(requirements.global_properties, property) ==
                requirements.global_properties.end())
                requirements.global_properties.push_back(property);
        }
        invocation_requirements = std::move(interaction_requirements);
    } else if (requirements_context.active_room_transition) {
        FlowPredictionContextRequirements transition_requirements;
        merge_requirements_into(
            transition_requirements,
            predictor.predict(*requirements_context.active_room_transition, requirements_context));
        for (const auto& property : transition_requirements.global_properties) {
            if (std::ranges::find(requirements.global_properties, property) ==
                requirements.global_properties.end())
                requirements.global_properties.push_back(property);
        }
        invocation_requirements = std::move(transition_requirements);
    } else if (resident_room)
        merge_requirements(predictor.predict(*resident_room, requirements_context));
    for (const auto& prospective : requirements_context.prospective_room_entries)
        merge_requirements(predictor.predict(prospective, requirements_context));
    for (const auto& detached : requirements_context.detached_scenes)
        merge_requirements(predictor.predict(detached, requirements_context));
    for (const auto& detached : requirements_context.detached_dialogues)
        merge_requirements(predictor.predict(detached, requirements_context));
}

} // namespace

FlowPredictionContext RuntimeSession::Impl::build_prediction_context(
    const FlowPredictionContext& navigation_context,
    const std::optional<ActiveScenePredictionRoot>& active_scene,
    const std::optional<ActiveDialoguePredictionRoot>& active_dialogue,
    const std::optional<ResidentRoomPredictionRoot>& resident_room)
{
    FlowPredictionContext context = navigation_context;
    if (!m_project.flow_prediction())
        return context;

    FlowPredictionContext discovery_context = navigation_context;
    discovery_context.global_properties.clear();
    discovery_context.condition_facts.clear();
    // Future resident speculation must not enlarge the authoritative requirement prepass.
    discovery_context.future_resident_rooms.clear();
    const bool reusable = m_prediction_requirements &&
                          m_prediction_requirements->discovery_context == discovery_context &&
                          m_prediction_requirements->active_scene == active_scene &&
                          m_prediction_requirements->active_dialogue == active_dialogue &&
                          m_prediction_requirements->resident_room == resident_room;
    if (!reusable) {
        PredictionRequirementsCache cache{.discovery_context = std::move(discovery_context),
                                          .active_scene = active_scene,
                                          .active_dialogue = active_dialogue,
                                          .resident_room = resident_room,
                                          .shared = {},
                                          .invocation = {}};
        discover_prediction_requirements(m_project, cache.discovery_context, active_scene,
                                         active_dialogue, resident_room, cache.shared,
                                         cache.invocation);
        m_prediction_requirements = std::move(cache);
    }

    // Cache requirement identities, never authoritative values (including invocation-bound facts).
    const auto& requirements = m_prediction_requirements->shared;
    context.global_properties.reserve(requirements.global_properties.size());
    for (const auto& property : requirements.global_properties) {
        auto value = m_kernel->gateway().global_property(property);
        if (const auto* current = value.value_if())
            context.global_properties.push_back({property, *current});
    }
    context.condition_facts.reserve(requirements.condition_facts.size());
    for (const auto& condition : requirements.condition_facts) {
        auto evaluated = m_kernel->evaluate(condition);
        if (const auto* value = evaluated.value_if())
            context.condition_facts.push_back({condition, *value});
    }
    if (!active_scene && !active_dialogue) {
        const auto& invocation = m_prediction_requirements->invocation;
        if (context.active_interaction) {
            const core::ConditionEvaluationContext bindings{
                .interaction_bindings = context.active_interaction->interaction_bindings,
                .command_results = context.active_interaction->command_results};
            for (const auto& condition : invocation.condition_facts) {
                auto evaluated = m_kernel->evaluate(condition, bindings);
                if (const auto* value = evaluated.value_if())
                    context.active_interaction->condition_facts.push_back({condition, *value});
            }
        } else if (context.active_room_transition) {
            const core::ConditionEvaluationContext bindings{
                .interaction_bindings = {},
                .command_results = context.active_room_transition->command_results};
            for (const auto& condition : invocation.condition_facts) {
                auto evaluated = m_kernel->evaluate(condition, bindings);
                if (const auto* value = evaluated.value_if())
                    context.active_room_transition->condition_facts.push_back({condition, *value});
            }
        }
    }
    return context;
}

RuntimeSession::Impl::Impl(const core::CompiledProject& project, ScriptInvocationPort& scripts,
                           PresentationModelPort& presentation_model,
                           PresentationRuntimePort& presentation, core::TypedSaveSlotStore& saves,
                           std::unique_ptr<RuntimeExecutor> kernel, std::string runtime_locale,
                           RuntimeBudgetConfiguration runtime_budget,
                           MotionDurationLookup motion_duration_lookup,
                           RuntimeProfileContext profile,
                           VideoDurationLookup video_duration_lookup) noexcept
    : m_project(project), m_profile(project.profile_declarations(), std::move(profile)),
      m_motion_duration_lookup(std::move(motion_duration_lookup)),
      m_video_duration_lookup(std::move(video_duration_lookup)), m_scripts(scripts),
      m_presentation_model(presentation_model), m_presentation(presentation),
      m_checkpoint_service(project, saves), m_kernel(std::move(kernel)),
      m_runtime_budget(runtime_budget),
      m_runtime_locale(runtime_locale.empty() ? project.localization().default_locale
                                              : std::move(runtime_locale)),
      m_owner_thread(std::this_thread::get_id())
{
    m_scripts.set_runtime_locale(m_runtime_locale);
    if (profile.repository && profile.defer_publication)
        m_checkpoint_service.defer_candidate_writes();
    m_kernel->bind_profile(m_profile);
    m_kernel->gateway().bind_services(this);
    m_kernel->set_video_duration_lookup(m_video_duration_lookup);
    m_kernel->bind_model_playback_source(
        [this](const core::StageNodeKey& key) { return model_playback_source(key); });
    m_kernel->world().bind_drop_move_source([this]() -> std::optional<DropMoveRequest> {
        if (!m_logical_stage_snapshot || m_pending_operation_publication)
            return std::nullopt;
        const auto& snapshot = *m_logical_stage_snapshot;
        auto samples = m_logical_stage_motion.sample_into(snapshot, m_committed_stage_clock,
                                                          m_logical_samples);
        if (!samples)
            return std::nullopt;
        auto& sample = m_logical_samples.eval;
        sample.model_pose_inputs = m_presentation.model_pose_inputs(snapshot);
        std::map<core::StageOccurrenceId, core::Mat4> matrices;
        for (const auto& stage : snapshot.stages) {
            auto evaluated = core::evaluate_settled_stage(stage, snapshot.desired, sample);
            if (!evaluated)
                return std::nullopt;
            for (const auto& node : *evaluated.value_if())
                if (!node.socket_unresolved)
                    matrices.emplace(node.occurrence, node.transform.world);
        }
        return DropMoveRequest{
            snapshot,
            [matrices = std::move(matrices)](
                core::StageOccurrenceId occurrence) -> std::optional<core::Mat4> {
                const auto found = matrices.find(occurrence);
                return found == matrices.end() ? std::nullopt : std::optional{found->second};
            },
            m_presentation.drop_masks(snapshot)};
    });
    m_kernel->bind_scene_event_dependency_checker([this](const core::FlowFrameId& owner,
                                                         const core::SceneId& scene,
                                                         const core::SceneStepId& event) {
        return scene_event_dependency_pending(owner, scene, event);
    });
    m_kernel->bind_scene_event_operation_checkers(
        [this](const core::FlowFrameId& owner, const core::SceneId& scene,
               const core::SceneStepId& event) {
            return scene_event_presentation_operation_active(owner, scene, event);
        },
        [this](const core::FlowFrameId& owner, const core::SceneId& scene,
               const core::SceneStepId& event) {
            return scene_event_audio_operation_active(owner, scene, event);
        });
}

RuntimeSession::Impl::~Impl()
{
    assert_owner_thread();
    if (m_layout_profile_scope)
        (void)m_layout_profile_scope->close();
    m_presentation.terminate(core::PresentationCancellationReason::OwnerEnded);
    invalidate_kernel(runtime::ScriptCancellationReason::RunningGameDestroyed);
}

void RuntimeSession::Impl::assert_owner_thread() const noexcept
{
    assert(std::this_thread::get_id() == m_owner_thread &&
           "RuntimeSession must be used only from its owning thread");
}

std::size_t RuntimeSession::Impl::pending_command_count() const noexcept
{
    assert_owner_thread();
    return m_kernel->gateway().command_queue().size();
}

RuntimeCommandGateway& RuntimeSession::Impl::gateway() noexcept
{
    assert_owner_thread();
    return m_kernel->gateway();
}

const RuntimeCommandGateway& RuntimeSession::Impl::gateway() const noexcept
{
    assert_owner_thread();
    return m_kernel->gateway();
}

void RuntimeSession::Impl::record_structural_mutation() noexcept
{
    m_transaction_impacts.record(runtime::MutationImpact::StructuralStateChanged);
    m_transaction_impacts.record(runtime::MutationImpact::GameplayUiInvalidated);
    m_transaction_impacts.record(runtime::MutationImpact::PresentationInvalidated);
    m_transaction_impacts.record(runtime::MutationImpact::CheckpointReadinessInvalidated);
    m_transaction_impacts.record(runtime::MutationImpact::ObservationInvalidated);
}

void RuntimeSession::Impl::record_time_mutation(std::chrono::milliseconds elapsed) noexcept
{
    if (elapsed.count() <= 0)
        return;
    m_transaction_impacts.record(runtime::MutationImpact::TimeStateChanged);
    m_transaction_impacts.record(runtime::MutationImpact::GameplayUiInvalidated);
    m_transaction_impacts.record(runtime::MutationImpact::PresentationInvalidated);
    m_transaction_impacts.record(runtime::MutationImpact::CheckpointReadinessInvalidated);
    m_transaction_impacts.record(runtime::MutationImpact::ObservationInvalidated);
    if (elapsed.count() <= std::numeric_limits<std::int64_t>::max() - m_transaction_elapsed.count())
        m_transaction_elapsed += elapsed;
}

bool RuntimeSession::Impl::scene_event_dependency_pending(
    const core::FlowFrameId& owner, const core::SceneId& scene,
    const core::SceneStepId& event) const noexcept
{
    const auto* definition = m_project.find_scene(scene);
    if (definition == nullptr)
        return false;
    const auto metadata =
        std::find_if(definition->program.events.begin(), definition->program.events.end(),
                     [&event](const core::compiled::SceneEventMetadata& candidate) {
                         return candidate.id == event;
                     });
    if (metadata == definition->program.events.end())
        return false;
    return std::ranges::any_of(
        metadata->completion_dependencies, [&](const core::SceneStepId& dependency) {
            return std::ranges::any_of(
                m_scene_event_presentation_operations,
                [&](const SceneEventPresentationOperation& operation) {
                    return operation.owner == owner && operation.scene == scene &&
                           operation.event == dependency &&
                           m_presentation.presentation_operation_active(operation.operation);
                });
        });
}

const core::SessionState& RuntimeSession::Impl::presentation_state() const noexcept
{
    assert_owner_thread();
    return m_kernel->state();
}

bool RuntimeSession::Impl::controller_snapshot_settled() const noexcept
{
    assert_owner_thread();
    return !m_kernel->room_precommit_active() && !m_kernel->pending_presentation_operation() &&
           !m_pending_operation_publication;
}

std::uint64_t RuntimeSession::Impl::presentation_rollback_serial() const noexcept
{
    assert_owner_thread();
    return m_kernel->presentation_rollback_serial();
}

core::Diagnostics RuntimeSession::Impl::settle_transaction(bool capture_rollback)
{
    // The execution fault is already reported. Re-projecting the same unsaveable state every frame
    // only repeats save.execution_fault and cannot produce a usable checkpoint.
    if (m_kernel->state().execution_fault())
        return {};
    RuntimeCheckpointFacts facts{
        .input_queue_settled = true,
        .output_queue_settled = true,
        .script_input_queue_settled = m_script_inputs.empty(),
        .deferred_command_queue_settled = m_kernel->gateway().command_queue().empty(),
        .presentation_acknowledgements_settled =
            !m_pending_operation_publication && !m_kernel->room_precommit_active() &&
            !m_presentation.composition_signal_deliveries_pending(),
        .immediate_script_invocation_active = false,
        .flow_blocker = m_kernel->state().blocker(),
        .detached_flow_blockers =
            [&]() {
                std::vector<std::optional<core::FlowBlocker>> blockers;
                blockers.reserve(m_kernel->state().detached_flow_executions().size());
                for (const auto& execution : m_kernel->state().detached_flow_executions())
                    blockers.push_back(execution.context.blocker);
                return blockers;
            }(),
        .presentation_status = m_presentation.checkpoint_status(),
        .presentation_revision = m_current_publication
                                     ? std::optional{m_current_publication->presentation.revision}
                                     : std::nullopt,
        .rollback_capture_enabled =
            m_running && capture_rollback && m_runtime_budget.capture_rollback,
    };
    const auto& stack = m_kernel->state().flow_stack();
    const auto* dialogue =
        stack.empty() ? nullptr : std::get_if<core::DialogueFrame>(&stack.back());
    const auto* wait =
        facts.flow_blocker ? std::get_if<core::InputFlowBlocker>(&*facts.flow_blocker) : nullptr;
    if (dialogue && wait && dialogue->position.reveal_progress == 0.0 &&
        dialogue->position.next_cue == 0 &&
        core::FlowExecutor::dialogue_line_waiting(m_kernel->state(), wait->owner, wait->handle)) {
        // The host may still be presenting the source text until it applies this Line.
        if (auto superseded = m_presentation.superseded_active_text_operation(wait->handle))
            std::erase_if(facts.presentation_status.active_barriers, [&](const auto& barrier) {
                const auto* source =
                    std::get_if<core::PresentationCheckpointBarrierSource>(&barrier.source);
                return source && source->operation == core::PresentationOperationRef{*superseded};
            });
    }
    // Sample the same clock and effective marker/range policy as the displayed occurrence.
    // During hydration or while a mount is dormant there may be no backend to query.
    for (auto& [key, saved] : m_kernel->state().m_controlled_playback) {
        if (saved.paused)
            continue;
        const auto* node = m_stage_occurrences.resolve(key);
        if (!node)
            continue;
        auto position = m_presentation.stage_playback(key, node->occurrence, nullptr, nullptr);
        if (position && position.value().time_ms != saved.time_ms) {
            saved.time_ms = position.value().time_ms;
            m_transaction_impacts.record(MutationImpact::TimeStateChanged);
        }
    }
    sample_active_cinematics();
    const RuntimeTransactionMutations mutations{
        .structural =
            m_transaction_impacts.contains(runtime::MutationImpact::StructuralStateChanged),
        .time = m_transaction_impacts.contains(runtime::MutationImpact::TimeStateChanged),
        .elapsed = m_transaction_elapsed};
    auto settled = m_checkpoint_service.settle(m_kernel->state(), facts, mutations);
    auto diagnostics = m_checkpoint_service.take_rollback_diagnostics();
    if (!settled)
        core::append_diagnostics(diagnostics, std::move(settled).error());
    return diagnostics;
}

void RuntimeSession::Impl::queue_input(core::RuntimeInputMessage input)
{
    m_script_inputs.push_back(std::move(input));
}

std::shared_ptr<const core::ModelPoseInputs>
RuntimeSession::Impl::model_playback_source(const core::StageNodeKey& key) const
{
    const auto& snapshot = m_stage_occurrences.snapshot();
    const auto* target = m_stage_occurrences.resolve(key);
    if (!target)
        return {};
    const auto inputs = m_presentation.model_pose_inputs(snapshot);
    const auto found = inputs.find(target->occurrence);
    return found == inputs.end() ? nullptr : found->second;
}

void RuntimeSession::Impl::commit_logical_stage_sample()
{
    const auto snapshot = m_current_publication ? m_current_publication->stages : nullptr;
    if (snapshot != m_logical_stage_snapshot) {
        // A durable phase tick republishes geometry, but not track definitions
        // or resolved targets. Retain prepared timelines across those revisions.
        if (!snapshot || !m_logical_stage_snapshot ||
            snapshot->stages != m_logical_stage_snapshot->stages ||
            snapshot->desired_motion != m_logical_stage_snapshot->desired_motion ||
            snapshot->motion_tracks != m_logical_stage_snapshot->motion_tracks) {
            m_logical_stage_motion.reconcile(snapshot.get(), m_logical_clock);
            m_logical_samples = {};
        }
        m_logical_stage_snapshot = snapshot;
    }
    m_committed_stage_clock = m_logical_clock;
}

bool RuntimeSession::Impl::logical_stage_sample_settled() const
{
    assert_owner_thread();
    return !(!m_current_publication || !m_current_publication->stages || m_force_publication ||
             m_logical_stage_snapshot != m_current_publication->stages ||
             (m_logical_stage_motion.active() && m_logical_clock != m_committed_stage_clock) ||
             !m_script_inputs.empty() || m_pending_operation_publication ||
             m_kernel->room_precommit_active() || m_kernel->pending_presentation_operation() ||
             m_transaction_impacts.contains(MutationImpact::StructuralStateChanged) ||
             m_transaction_impacts.contains(MutationImpact::TimeStateChanged) ||
             m_transaction_impacts.contains(MutationImpact::PresentationInvalidated) ||
             m_transaction_impacts.contains(MutationImpact::RoomPresentationInvalidated));
}

core::SpatialClickability RuntimeSession::Impl::spatial_clickability(
    const core::compiled::ResolvedHotspotTarget& target) const
{
    if (!logical_stage_sample_settled())
        return {};
    const auto& reference = m_project.settings().display.reference_resolution;
    auto samples = m_logical_stage_motion.sample_into(*m_current_publication->stages,
                                                      m_committed_stage_clock, m_logical_samples);
    if (!samples)
        return {};
    const auto& snapshot = *m_current_publication->stages;
    m_logical_samples.eval.model_pose_inputs = m_presentation.model_pose_inputs(snapshot);
    // Composition Input Regions route through Room-owned Signal bindings
    // rather than direct InputRegion targets. Resolve that same neutral
    // semantic route without dispatching a Signal or mutating publication.
    std::optional<core::StageSnapshot> routed;
    if (std::holds_alternative<core::RoomMode>(m_kernel->state().mode()))
        if (const auto current = m_kernel->state().current_room_presentation_owner())
            for (std::size_t s = 0; s < snapshot.stages.size(); ++s)
                for (std::size_t n = 0; n < snapshot.stages[s].nodes.size(); ++n) {
                    const auto& node = snapshot.stages[s].nodes[n];
                    for (std::size_t a = 0; a < node.attachments.size(); ++a) {
                        const auto* region = std::get_if<core::InputRegion>(&node.attachments[a]);
                        if (!region || !region->signal)
                            continue;
                        const auto signal = core::resolve_mounted_composition_signal(
                            snapshot, node.key, *region->signal, false);
                        if (!signal)
                            continue;
                        const auto semantic = core::room_composition_signal_target(
                            m_project, *signal, *current,
                            m_kernel->m_world.resolved_configuration(current->room));
                        if (!semantic)
                            continue;
                        if (!routed)
                            routed = snapshot;
                        std::get<core::InputRegion>(routed->stages[s].nodes[n].attachments[a])
                            .target = *semantic;
                    }
                }
    const auto result = core::canonical_spatial_clickability(
        routed ? *routed : snapshot, target,
        {static_cast<float>(reference.width), static_cast<float>(reference.height)},
        m_logical_samples.eval);
    return result ? *result.value_if() : core::SpatialClickability{};
}

core::Result<InteractableVisibilityObservation, core::Diagnostics>
RuntimeSession::Impl::interactable_visibility(
    const core::InteractableInstanceId& interactable) const
{
    if (!logical_stage_sample_settled())
        return core::Result<InteractableVisibilityObservation, core::Diagnostics>::failure(
            {diagnostic("runtime.stale_visibility_revision",
                        "No settled authoritative camera revision")});
    const auto& reference = m_project.settings().display.reference_resolution;
    auto samples = m_logical_stage_motion.sample_into(*m_current_publication->stages,
                                                      m_committed_stage_clock, m_logical_samples);
    if (!samples)
        return core::Result<InteractableVisibilityObservation, core::Diagnostics>::failure(
            std::move(samples.error()));
    m_logical_samples.eval.model_pose_inputs =
        m_presentation.model_pose_inputs(*m_current_publication->stages);
    auto visible = core::canonical_interactable_visible(
        *m_current_publication->stages, interactable,
        {static_cast<float>(reference.width), static_cast<float>(reference.height)},
        m_logical_samples.eval);
    if (!visible)
        return core::Result<InteractableVisibilityObservation, core::Diagnostics>::failure(
            std::move(visible.error()));
    return core::Result<InteractableVisibilityObservation, core::Diagnostics>::success(
        {m_current_publication->revision, *visible.value_if()});
}

core::Diagnostic RuntimeSession::Impl::diagnostic(std::string code, std::string message) const
{
    return core::Diagnostic{.code = std::move(code), .message = std::move(message)};
}

core::Diagnostics RuntimeSession::Impl::capture_command_builder_subject(
    const core::compiled::InteractionSubject& subject)
{
    auto reference = m_kernel->command_builder_reference(subject, m_runtime_locale);
    if (!reference)
        return as_diagnostics(std::move(reference).error());
    const auto& state = *reference.value_if();
    if (!state.live || !state.available || !state.enabled || !state.visible) {
        return {diagnostic("runtime.command_builder_subject_unavailable",
                           "Command Builder subject press is not currently available")};
    }
    m_command_builder->captured_subject = subject;
    if (std::find(m_command_builder->captured_subjects.begin(),
                  m_command_builder->captured_subjects.end(),
                  subject) == m_command_builder->captured_subjects.end())
        m_command_builder->captured_subjects.push_back(subject);
    ++m_command_builder->capture_revision;
    m_transaction_impacts.record(runtime::MutationImpact::GameplayUiInvalidated);
    return {};
}

void RuntimeSession::Impl::invalidate_kernel(ScriptCancellationReason reason) noexcept
{
    if (!m_kernel)
        return;
    m_kernel->flow().discard_all_detached();
    clear_playback_subscriptions();
    if (const auto* blocker = active_blocker<core::ScriptFlowBlocker>(*m_kernel))
        m_scripts.cancel(blocker->handle, reason);
    const auto generation = m_kernel->gateway().generation();
    m_kernel->gateway().clear_transient_state();
    m_kernel->gateway().invalidate();
    m_scripts.invalidate_capabilities(generation);
}

core::Diagnostics
RuntimeSession::Impl::run_kernel(std::vector<runtime::RuntimeEvent>& events,
                                 std::vector<core::RuntimeObservation>& observations,
                                 bool fast_forward)
{
    if (m_pending_operation_publication &&
        (m_pending_controller_recording || m_pending_operation_publication->composition_cut ||
         m_pending_operation_publication->room_navigation))
        return {};
    struct FastForwardScope {
        bool& value;
        bool previous;
        ~FastForwardScope() { value = previous; }
    } fast_forward_scope{m_fast_forward, std::exchange(m_fast_forward, fast_forward)};
    if (fast_forward && m_kernel->state().skip_model_playback())
        record_structural_mutation();
    auto semantic_wait = m_kernel->resume_scene_semantic_wait_if_ready();
    if (!semantic_wait)
        return semantic_wait.error();
    if (*semantic_wait.value_if())
        record_structural_mutation();
    auto diagnostics = run_kernel_once(events, observations, fast_forward);
    if (m_kernel->pending_presentation_operation() &&
        (pending_is_untimed_publication(*m_kernel->pending_presentation_operation()) ||
         pending_is_room_navigation(*m_kernel->pending_presentation_operation()))) {
        // A Model command reached by Semantic Skip may need an untimed Stage
        // admission cut. Resume the same skip after acceptance, rather than
        // losing its policy and starting later once clips on an ordinary tick.
        if (fast_forward && !has_blocking_diagnostic(diagnostics) &&
            std::holds_alternative<PendingSpatialCutOperation>(
                *m_kernel->pending_presentation_operation())) {
            const auto* source = m_kernel->pending_presentation_source_state();
            if (source &&
                source->model_playback_state() != m_kernel->state().model_playback_state())
                m_dialogue_filter_resume = core::RuntimeInputMessage{core::FastForwardInput{}};
        }
        return diagnostics;
    }
    if (!has_blocking_diagnostic(diagnostics)) {
        drain_deferred_commands(events, observations, diagnostics);
    } else {
        discard_deferred_commands();
    }
    if (!has_blocking_diagnostic(diagnostics) && !m_running_detached_flows &&
        !m_kernel->room_precommit_active() && !m_kernel->pending_presentation_operation())
        run_detached_flows(events, observations, diagnostics);
    if (m_kernel->state().flow_stack().empty()) {
        m_kernel->clear_trigger_context();
        m_kernel->clear_trigger_presentation_parent();
    }
    sync_dialogue_voice_state(true);
    return diagnostics;
}

core::Diagnostics
RuntimeSession::Impl::run_kernel_once(std::vector<runtime::RuntimeEvent>& events,
                                      std::vector<core::RuntimeObservation>& observations,
                                      bool fast_forward)
{
    core::Diagnostics diagnostics;
    if (m_activity_preentry_boundary || m_rollback_activity_hold)
        return diagnostics;
    if (activity_preentry(m_kernel->state()) &&
        (!m_checkpoint_service.readiness().can_capture() ||
         !m_checkpoint_service.latest_checkpoint() ||
         m_checkpoint_service.generations().structural_generation !=
             m_checkpoint_service.generations().captured_structural_generation))
        return diagnostics;
    prune_scene_event_presentation_operations();
    const bool execution_can_advance =
        std::holds_alternative<core::FlowMode>(m_kernel->state().mode()) &&
        !m_kernel->state().blocker() && !m_kernel->state().gameplay_paused();
    const auto outcome = m_kernel->run_until_blocked(m_runtime_budget.instruction_limit,
                                                     m_runtime_locale, fast_forward);
    if (std::holds_alternative<core::FlowActivityPreEntryOutcome>(outcome))
        m_activity_preentry_boundary = true;
    core::append_diagnostics(diagnostics, m_kernel->take_flow_diagnostics());
    if (const auto* fault = std::get_if<core::FlowFaultOutcome>(&outcome)) {
        core::append_diagnostics(diagnostics, fault->diagnostics);
        if (m_transaction_budget_outcome.kind != runtime::RuntimeBudgetOutcomeKind::CycleRejected) {
            m_transaction_budget_outcome = {.kind = runtime::RuntimeBudgetOutcomeKind::Faulted,
                                            .exhausted = std::nullopt,
                                            .consumed = m_transaction_budget_outcome.consumed};
        }
    } else if (const auto* yielded = std::get_if<core::FlowBudgetYieldOutcome>(&outcome);
               yielded != nullptr &&
               yielded->executed_units >= m_runtime_budget.instruction_limit &&
               m_transaction_budget_outcome.kind ==
                   runtime::RuntimeBudgetOutcomeKind::WithinBudget) {
        m_transaction_budget_outcome = {.kind = runtime::RuntimeBudgetOutcomeKind::Yielded,
                                        .exhausted = runtime::RuntimeBudgetKind::Instruction,
                                        .consumed = yielded->executed_units};
    }

    collect_runtime_actions(diagnostics);
    drain_pending_events(events);

    // Defer queued foreground script inputs until detached flow execution restores the foreground
    // Flow stack and blocker; apply_input drains them immediately after run_detached_flows returns.
    if (!m_running_detached_flows && !m_kernel->room_precommit_active() &&
        !(m_kernel->pending_presentation_operation() &&
          pending_is_room_navigation(*m_kernel->pending_presentation_operation())))
        drain_script_inputs(events, observations, diagnostics);
    if (!has_blocking_diagnostic(diagnostics) && execution_can_advance)
        record_structural_mutation();
    return diagnostics;
}

void RuntimeSession::Impl::stage_gateway_events()
{
    for (auto& event : m_kernel->gateway().take_events())
        m_pending_events.emplace_back(std::move(event));
}

void RuntimeSession::Impl::drain_pending_events(std::vector<runtime::RuntimeEvent>& events)
{
    events.insert(events.end(), std::make_move_iterator(m_pending_events.begin()),
                  std::make_move_iterator(m_pending_events.end()));
    m_pending_events.clear();
}

void RuntimeSession::Impl::drain_script_inputs(std::vector<runtime::RuntimeEvent>& events,
                                               std::vector<core::RuntimeObservation>& observations,
                                               core::Diagnostics& diagnostics)
{
    if (m_draining_script_inputs || m_script_inputs.empty())
        return;
    m_draining_script_inputs = true;
    constexpr std::size_t kScriptInputBudget = 1024;
    std::size_t processed = 0;
    while (!m_script_inputs.empty() && processed < kScriptInputBudget) {
        auto pending = std::move(m_script_inputs);
        m_script_inputs.clear();
        for (std::size_t index = 0; index < pending.size(); ++index) {
            if (processed >= kScriptInputBudget) {
                m_script_inputs.insert(m_script_inputs.begin(),
                                       std::make_move_iterator(pending.begin() + index),
                                       std::make_move_iterator(pending.end()));
                break;
            }
            ++processed;
            auto applied = apply_input(pending[index], true);
            events.insert(events.end(), std::make_move_iterator(applied.events.begin()),
                          std::make_move_iterator(applied.events.end()));
            observations.insert(observations.end(),
                                std::make_move_iterator(applied.observations.begin()),
                                std::make_move_iterator(applied.observations.end()));
            core::append_diagnostics(diagnostics, std::move(applied.diagnostics));
        }
    }
    if (!m_script_inputs.empty()) {
        diagnostics.push_back(
            diagnostic("runtime.script_input_budget_exhausted",
                       "Script-issued runtime commands exceeded the per-drain operation budget"));
    }
    m_draining_script_inputs = false;
}

void RuntimeSession::Impl::collect_runtime_actions(core::Diagnostics& diagnostics)
{
    // Before admission, gateway events and commands belong to the candidate.
    // They must not escape into the host's committed presentation or audio.
    if (m_kernel->room_precommit_active() ||
        (m_kernel->pending_presentation_operation() &&
         pending_is_room_navigation(*m_kernel->pending_presentation_operation())) ||
        (m_pending_operation_publication && m_pending_operation_publication->room_navigation))
        return;
    for (auto& pending : m_kernel->take_pending_audio_operations()) {
        core::AudioOperation operation{
            .id = core::AudioOperationId::from_number(m_next_audio_id++),
            .action = pending.action,
            .purpose = pending.purpose,
            .pause_policy = pending.pause_policy,
            .audio_owner = pending.owner,
            .asset = std::move(pending.asset),
            .fade = pending.fade,
            .gain = pending.gain,
            .pan = pending.pan,
            .spatial = std::move(pending.spatial),
            .completion_owner = pending.completion
                                    ? std::optional<core::FlowFrameId>{pending.completion->owner}
                                    : std::nullopt,
            .completion =
                pending.completion
                    ? std::optional<core::AudioCompletionHandle>{core::AudioCompletionHandle{
                          pending.completion->blocker}}
                    : std::nullopt,
            .target = std::move(pending.target),
            .causality = pending.causality,
            .synchronized = pending.synchronized,
            .skip_behavior = pending.skip_behavior,
            .start_ms = pending.start_ms,
            .speaker = std::move(pending.speaker),
            .speech_sync = pending.speech_sync,
            .duck = pending.duck};
        auto accepted = accept_audio(operation);
        if (!accepted) {
            core::append_diagnostics(diagnostics, std::move(accepted).error());
            if (pending.completion) {
                auto cancelled =
                    m_kernel->cancel(pending.completion->owner,
                                     core::AnyFlowBlockerHandle{pending.completion->blocker});
                if (!cancelled)
                    core::append_diagnostics(diagnostics, std::move(cancelled).error());
            }
            continue;
        }
        if (pending.scene_source) {
            std::erase_if(m_scene_event_audio_operations,
                          [&](const SceneEventAudioOperation& candidate) {
                              return candidate.owner == pending.scene_source->invocation &&
                                     candidate.scene == pending.scene_source->scene &&
                                     candidate.event == pending.scene_source->event;
                          });
            m_scene_event_audio_operations.push_back({pending.scene_source->invocation,
                                                      pending.scene_source->scene,
                                                      pending.scene_source->event, operation.id});
        }
        if (pending.completion)
            m_pending_audio = operation;
    }
    stage_gateway_events();
    const auto impacts = m_kernel->gateway().take_mutation_impacts();
    m_transaction_impacts.merge(impacts);
}

core::Result<core::ControllerCommandBatchInput, core::Diagnostics>
RuntimeSession::Impl::rebind_controller_replay(const core::ControllerCommandBatchInput& batch,
                                               ControllerReplayLineage& lineage) const
{
    using Result = core::Result<core::ControllerCommandBatchInput, core::Diagnostics>;
    const auto& state = m_kernel->state();
    auto rebound = batch;
    // Keep a one-to-one correspondence for process-local identities. A repeated
    // address after a remount must correspond to a different recorded lifetime.
    const auto bind = [](auto& mapping, const auto& recorded, const auto& live) {
        if (const auto found = mapping.find(recorded); found != mapping.end())
            return found->second == live;
        if (std::ranges::any_of(mapping, [&](const auto& pair) { return pair.second == live; }))
            return false;
        mapping.emplace(recorded, live);
        return true;
    };
    const auto owner = [&](core::PresentationOwner& value) {
        auto live = value;
        if (std::holds_alternative<core::SessionPresentationOwner>(value))
            live = state.session_presentation_owner();
        else if (const auto* room = std::get_if<core::CurrentRoomPresentationOwner>(&value)) {
            const auto current = state.current_room_presentation_owner();
            if (!current || current->room != room->room)
                return false;
            live = *current;
        } else if (std::holds_alternative<core::ShellPresentationOwner>(value)) {
            return false;
        }
        if (!bind(lineage.owners, value, live))
            return false;
        value = std::move(live);
        return true;
    };
    const auto node = [&](core::StageNodeKey& key, core::StageOccurrenceId& occurrence) {
        if (!owner(key.mount.owner))
            return false;
        const auto* resolved = m_stage_occurrences.resolve(key);
        if (!resolved || !bind(lineage.nodes, occurrence, resolved->occurrence))
            return false;
        occurrence = resolved->occurrence;
        return true;
    };
    const auto invalid = [this] {
        return Result::failure({diagnostic(
            "runtime.controller_replay_lineage",
            "Recorded Controller address does not match the live semantic mount lifetime")});
    };
    if (!node(rebound.key, rebound.occurrence))
        return invalid();
    for (auto& command : rebound.commands) {
        const bool valid = std::visit(
            [&](auto& item) {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, core::ControllerTransformCommand> ||
                              std::is_same_v<T, core::ControllerModelCommand> ||
                              std::is_same_v<T, core::ControllerLightCommand> ||
                              std::is_same_v<T, core::ControllerStageParametersCommand>)
                    return node(item.key, item.occurrence);
                else if constexpr (std::is_same_v<T, core::MountedCompositionSignal>)
                    return node(item.instance, item.occurrence);
                else if constexpr (std::is_same_v<T, core::ControllerStateCommand>) {
                    return std::visit(
                        [&](auto& mutation) {
                            using M = std::decay_t<decltype(mutation)>;
                            if constexpr (std::is_same_v<M, core::ControllerMountStage>)
                                return owner(mutation.mount.key.owner);
                            else if constexpr (std::is_same_v<M, core::ControllerUnmountStage>)
                                return owner(mutation.key.owner);
                            else if constexpr (std::is_same_v<M, core::ControllerMountLayout>) {
                                if (!owner(mutation.mount.owner))
                                    return false;
                                // The state allocator owns new Layout occurrence identities.
                                mutation.mount.occurrence.reset();
                                if (auto& parent = mutation.mount.presentation_parent; parent) {
                                    if (!owner(parent->owner))
                                        return false;
                                    const auto& layouts = state.mounted_layouts();
                                    const auto found =
                                        std::ranges::find_if(layouts, [&](const auto& layout) {
                                            return layout.key == parent->key &&
                                                   layout.owner == parent->owner;
                                        });
                                    if (found == layouts.end() || !found->occurrence)
                                        return false;
                                    parent->occurrence = *found->occurrence;
                                }
                                return true;
                            } else if constexpr (std::is_same_v<M, core::ControllerSetAudio>)
                                return owner(mutation.value.owner);
                            else if constexpr (std::is_same_v<M, core::ControllerMoveOffscreen>) {
                                if (!m_current_publication)
                                    return false;
                                mutation.revision = m_current_publication->revision.number();
                                return true;
                            } else if constexpr (std::is_same_v<M, core::ControllerUnmountLayout> ||
                                                 std::is_same_v<M, core::ControllerRemoveAudio> ||
                                                 std::is_same_v<M,
                                                                core::ControllerRemoveAudioPurpose>)
                                return owner(mutation.owner);
                            else
                                return true;
                        },
                        item);
                } else
                    return true;
            },
            command);
        if (!valid)
            return invalid();
    }
    return Result::success(std::move(rebound));
}

void RuntimeSession::Impl::finish_controller_recording(bool accepted)
{
    if (!m_pending_controller_recording)
        return;
    auto pending = std::move(*m_pending_controller_recording);
    m_pending_controller_recording.reset();
    if (!accepted) {
        if (pending.previous_builder)
            m_command_builder = std::move(pending.previous_builder);
        if (pending.previous_selection) {
            auto& selection = *pending.previous_selection;
            m_selection = std::move(selection.subjects);
            m_verb_menu_open = selection.menu_open;
            m_interaction_trigger_context = std::move(selection.context);
            m_interaction_presentation_parent = std::move(selection.parent);
        }
        return;
    }
    // Audio playback is external work. Do not hand it to the backend until
    // every command and any mandatory admission have succeeded.
    for (auto& item : pending.audio) {
        auto& command = item.command;
        const bool playing = command.action == core::compiled::AudioAction::Play ||
                             command.action == core::compiled::AudioAction::FadeIn;
        auto target = playing ? core::AudioOperationTarget{core::NewAudioPlaybackTarget{}}
                              : core::AudioOperationTarget{
                                    core::AudioPurposeOperationTarget{command.purpose, item.owner}};
        m_kernel->m_pending_audio_operations.push_back(
            PendingAudioOperation{.action = command.action,
                                  .purpose = command.purpose,
                                  .pause_policy = command.pause_policy,
                                  .owner = std::move(item.owner),
                                  .asset = std::move(command.asset),
                                  .fade = command.fade,
                                  .gain = command.gain,
                                  .pan = command.pan,
                                  .spatial = std::move(item.spatial),
                                  .completion = std::nullopt,
                                  .target = std::move(target),
                                  .causality = command.causality,
                                  .synchronized = false,
                                  .skip_behavior = command.skip_behavior,
                                  .scene_source = std::nullopt,
                                  .duck = command.duck});
    }
    if (pending.input.replay_ordinal) {
        if (pending.replay_lineage)
            m_controller_replay_lineage = std::move(*pending.replay_lineage);
        ++m_controller_replay_position;
    } else if (pending.recording) {
        m_recorded_controller_batches.push_back(
            {m_recorded_controller_batches.size(), pending.step_index, std::move(pending.input)});
        ++m_playback_step;
    }
}

bool RuntimeSession::Impl::settle_presentation_publication(core::PresentationOperationId operation,
                                                           bool admitted)
{
    assert_owner_thread();
    if (!m_pending_operation_publication || m_pending_operation_publication->operation != operation)
        return false;

    auto publication = std::move(*m_pending_operation_publication);
    m_pending_operation_publication.reset();
    if (admitted) {
        m_kernel->commit_pending_presentation();
        commit_logical_stage_sample();
        finish_controller_recording(true);
        if (publication.rollback_barrier)
            m_checkpoint_service.block_rollback();
        if (publication.rollback_divergence)
            m_checkpoint_service.diverge_rollback();
        if (!m_dispatch_active) {
            // The accepted cut may itself settle at an interactive boundary.
            // Capture it before the next player input can advance past it.
            core::append_diagnostics(m_profile_diagnostics, settle_transaction());
            m_force_publication = true;
        }
        if (!m_profile_host_admission && !m_dispatch_active && !m_kernel->room_precommit_active())
            core::append_diagnostics(m_profile_diagnostics, m_profile.accept());
        return true;
    }

    finish_controller_recording(false);
    m_dialogue_filter_resume.reset();
    m_profile.discard();

    const auto rejected_completion = m_pending_presentation;
    const bool preserve_script_flow = rejected_completion &&
                                      rejected_completion->operation == operation &&
                                      rejected_completion->script.has_value();
    const auto* source_state = m_kernel->pending_presentation_source_state();
    const bool entering_activity = source_state && activity_preentry(*source_state) &&
                                   active_blocker<core::StageActivityFlowBlocker>(*m_kernel);
    m_kernel->rollback_pending_presentation(preserve_script_flow);
    if (entering_activity) {
        auto failed = m_kernel->fail_stage_activity_entry();
        if (!failed)
            m_checkpoint_service.fail_deferred_activity_save();
        record_structural_mutation();
        m_force_publication = true;
    }
    m_current_publication = std::move(publication.previous);
    if (m_logical_clock != m_committed_stage_clock)
        m_force_publication = true;
    if (publication.previous_stages)
        m_stage_occurrences = std::move(*publication.previous_stages);
    m_pending_presentation = std::move(publication.previous_completion);
    if (rejected_completion && rejected_completion->operation == operation) {
        if (m_dialogue_presentation_wait &&
            m_dialogue_presentation_wait->frame == rejected_completion->owner &&
            m_dialogue_presentation_wait->completion == rejected_completion->completion) {
            m_dialogue_presentation_wait.reset();
        }
        // An awaited Lua motion captured source state after suspending behind ScriptFlowBlocker;
        // release that blocker and coroutine while preserving the post-yield Flow position so
        // rejected publication advances cleanly instead of deadlocking or re-running the script.
        if (rejected_completion->script)
            (void)m_kernel->cancel_script(rejected_completion->owner, *rejected_completion->script);
    }
    m_last_checkpoint_observation = std::move(publication.previous_checkpoint_observation);
    m_script_view = m_current_publication ? m_current_publication->gameplay_ui
                                          : core::TypedRuntimeUIViewState{};
    prune_scene_event_presentation_operations();
    return true;
}

bool RuntimeSession::Impl::cancel_pending_presentation_publication()
{
    assert_owner_thread();
    if (!m_pending_operation_publication)
        return false;
    return settle_presentation_publication(m_pending_operation_publication->operation, false);
}

RuntimeDispatchResult RuntimeSession::Impl::dispatch(const core::RuntimeInputMessage& input)
{
    assert_owner_thread();
    runtime::RuntimeDispatchResult result;
    if (m_dispatch_active || m_layout_profile_scope) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics.push_back(diagnostic(
            "runtime.reentrant_dispatch", "Public runtime dispatch cannot be called recursively"));
        return result;
    }
    if (const auto* batch = input.get_if<core::ControllerCommandBatchInput>()) {
        if (active_blocker<core::StageActivityFlowBlocker>(*m_kernel)) {
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            result.diagnostics.push_back(diagnostic(
                "runtime.controller_modal_activity",
                "Controller gameplay commands are not admitted during a modal Stage Activity"));
            return result;
        }
        if ((batch->replay_ordinal && batch->commands.empty()) ||
            m_controller_replay != batch->replay_ordinal.has_value() ||
            (batch->replay_ordinal && *batch->replay_ordinal != m_controller_replay_position)) {
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            result.diagnostics.push_back(diagnostic("runtime.controller_replay_order",
                                                    "Controller batch origin or Replay ordinal "
                                                    "does not match the current Replay position"));
            return result;
        }
        // An admitted ordinal advances only when its current transaction settles.
        // In particular, a budget-yielded Room precommit cannot be replaced by
        // another submission of the same ordinal before asset admission begins.
        if (m_pending_controller_recording) {
            result.disposition = runtime::RuntimeInputDisposition::Unhandled;
            return result;
        }
    }
    if ((m_pending_controller_recording || m_pending_operation_publication ||
         m_kernel->room_precommit_active()) &&
        (input.holds<core::BeginPlaybackInput>() || input.holds<core::EndPlaybackInput>() ||
         input.holds<core::ClearPlaybackInput>() || input.holds<core::ReplayPlaybackInput>() ||
         input.holds<core::UndoPlaybackStepInput>())) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics.push_back(
            diagnostic("runtime.controller_replay_pending",
                       "Recording controls require a settled runtime transaction"));
        return result;
    }
    if (m_pending_operation_publication &&
        (m_pending_controller_recording || m_pending_operation_publication->composition_cut ||
         m_pending_operation_publication->room_navigation) &&
        (is_gameplay_advancement(input) || input.holds<core::ControllerCommandBatchInput>() ||
         input.holds<core::CompleteStageActivityInput>() ||
         input.holds<core::MockStageActivityOutcomeInput>() ||
         input.holds<core::ReplayStageActivityOutcomeInput>() ||
         input.holds<core::CompositionSignalInput>())) {
        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
        return result;
    }

    std::optional<core::RuntimeInputMessage> rebound_input;
    std::optional<ControllerReplayLineage> replay_lineage;
    if (const auto* batch = input.get_if<core::ControllerCommandBatchInput>();
        batch && batch->replay_ordinal) {
        replay_lineage = m_controller_replay_lineage;
        auto rebound = rebind_controller_replay(*batch, *replay_lineage);
        if (!rebound) {
            result.disposition = runtime::RuntimeInputDisposition::Failed;
            result.diagnostics = std::move(rebound).error();
            return result;
        }
        rebound_input.emplace(std::move(rebound).value());
    }
    m_dispatch_active = true;
    m_transaction_snap_audio_filters = false;
    const auto profile_rollback_serial = m_kernel->presentation_rollback_serial();
    auto profile_draft_checkpoint = m_profile.draft_checkpoint();
    m_activity_preentry_boundary = false;
    m_transaction_budget_outcome = {};
    m_session_replacement_request.reset();
    auto work = apply_input(rebound_input ? *rebound_input : input);
    if (replay_lineage && m_pending_controller_recording)
        m_pending_controller_recording->replay_lineage = std::move(replay_lineage);
    result.disposition = work.disposition;
    core::append_diagnostics(result.diagnostics, std::move(work.diagnostics));
    if (input.holds<core::ControllerCommandBatchInput>() &&
        has_blocking_diagnostic(result.diagnostics)) {
        // A rejected batch must not drain unrelated work, publish state, or
        // advance the playback observation counter.
        m_transaction_impacts.clear();
        m_transaction_elapsed = std::chrono::milliseconds{0};
        if (m_kernel->presentation_rollback_serial() != profile_rollback_serial)
            m_profile.discard();
        else
            m_profile.restore_draft(std::move(profile_draft_checkpoint));
        if (!m_kernel->room_precommit_active() && !m_pending_operation_publication)
            finish_controller_recording(false);
        result.budget = m_transaction_budget_outcome;
        m_dispatch_active = false;
        return result;
    }
    project_publication(work, result);
    if (input.holds<core::ControllerCommandBatchInput>() &&
        has_blocking_diagnostic(result.diagnostics) && m_pending_controller_recording &&
        !m_pending_operation_publication && m_kernel->pending_presentation_operation())
        m_kernel->rollback_pending_presentation();
    const bool accepted = result.disposition == RuntimeInputDisposition::Handled &&
                          !has_blocking_diagnostic(result.diagnostics);
    const bool rollback_barrier =
        accepted && m_transaction_impacts.contains(MutationImpact::RollbackBarrier);
    const bool rollback_divergence =
        accepted && m_transaction_impacts.contains(MutationImpact::StructuralStateChanged) &&
        is_gameplay_advancement(input) && !input.holds<core::AdvanceTimeInput>() &&
        !input.holds<core::AdvanceDialogueRevealInput>();
    if (m_pending_operation_publication) {
        m_pending_operation_publication->rollback_barrier |= rollback_barrier;
        m_pending_operation_publication->rollback_divergence |= rollback_divergence;
    } else {
        if (rollback_barrier)
            m_checkpoint_service.block_rollback();
        if (rollback_divergence)
            m_checkpoint_service.diverge_rollback();
    }
    // A reveal can drop a disposable cue without running the kernel, which drains these otherwise.
    core::append_diagnostics(result.diagnostics, m_kernel->take_flow_diagnostics());
    core::append_diagnostics(result.diagnostics, settle_transaction(accepted));
    if (accepted && !has_blocking_diagnostic(result.diagnostics) &&
        m_transaction_snap_audio_filters && !m_pending_operation_publication && !result.publication)
        m_presentation.snap_audio_filters();
    if (m_pending_controller_recording && !m_pending_operation_publication &&
        !m_kernel->room_precommit_active() && !m_kernel->pending_presentation_operation())
        finish_controller_recording(
            result.disposition == runtime::RuntimeInputDisposition::Handled &&
            !has_blocking_diagnostic(result.diagnostics) && !input.holds<core::StopRuntimeInput>());
    result.events = std::move(work.events);
    const auto checkpoint_observation = m_checkpoint_service.observation(m_kernel->state());
    const bool checkpoint_observation_changed =
        !m_last_checkpoint_observation || *m_last_checkpoint_observation != checkpoint_observation;
    if (result.publication) {
        project_rollback_availability(result.publication->gameplay_ui);
        result.publication->observations.values.emplace_back(checkpoint_observation);
        m_current_publication = *result.publication;
    }
    if (checkpoint_observation_changed) {
        result.events.emplace_back(
            runtime::ObservationEvent{core::RuntimeObservation{checkpoint_observation}});
        m_last_checkpoint_observation = checkpoint_observation;
    }
    if (has_blocking_diagnostic(result.diagnostics)) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        if (!m_pending_operation_publication) {
            m_dialogue_filter_resume.reset();
            // The rolled back cue never became an operation that could end the wait.
            if (m_dialogue_presentation_wait && !m_dialogue_presentation_wait->operation)
                m_dialogue_presentation_wait.reset();
        }
        m_session_replacement_request.reset();
        if (m_transaction_impacts.contains(MutationImpact::StructuralStateChanged) ||
            m_transaction_impacts.contains(MutationImpact::TimeStateChanged) ||
            m_transaction_impacts.contains(MutationImpact::PresentationInvalidated) ||
            m_transaction_impacts.contains(MutationImpact::RoomPresentationInvalidated))
            m_force_publication = true;
    } else {
        result.session_replacement_request = std::move(m_session_replacement_request);
    }
    if (m_kernel->presentation_rollback_serial() != profile_rollback_serial ||
        input.holds<core::StopRuntimeInput>() || result.session_replacement_request) {
        m_profile.discard();
    } else if (result.disposition == runtime::RuntimeInputDisposition::Failed) {
        if (m_pending_operation_publication || m_kernel->room_precommit_active())
            m_profile.restore_draft(std::move(profile_draft_checkpoint));
        else
            m_profile.discard();
    } else if (!m_profile_host_admission &&
               result.disposition == runtime::RuntimeInputDisposition::Handled &&
               !m_pending_operation_publication && !m_kernel->room_precommit_active() &&
               !m_kernel->pending_presentation_operation()) {
        core::append_diagnostics(result.diagnostics, m_profile.accept());
    }
    result.budget = m_transaction_budget_outcome;
    m_transaction_impacts.clear();
    m_transaction_elapsed = std::chrono::milliseconds{0};
    m_dispatch_active = false;
    return result;
}

RuntimeDispatchResult RuntimeSession::Impl::publish_initial_state()
{
    assert_owner_thread();
    runtime::RuntimeDispatchResult result;
    if (m_dispatch_active) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics.push_back(diagnostic(
            "runtime.reentrant_dispatch", "Public runtime dispatch cannot be called recursively"));
        return result;
    }

    m_dispatch_active = true;
    m_transaction_snap_audio_filters = false;
    m_transaction_budget_outcome = {};
    m_session_replacement_request.reset();
    m_force_publication = true;
    WorkResult work;
    project_publication(work, result);
    core::append_diagnostics(result.diagnostics, settle_transaction());
    result.events = std::move(work.events);
    const auto checkpoint_observation = m_checkpoint_service.observation(m_kernel->state());
    const bool checkpoint_observation_changed =
        !m_last_checkpoint_observation || *m_last_checkpoint_observation != checkpoint_observation;
    if (result.publication) {
        project_rollback_availability(result.publication->gameplay_ui);
        result.publication->observations.values.emplace_back(checkpoint_observation);
        m_current_publication = *result.publication;
    }
    if (checkpoint_observation_changed) {
        result.events.emplace_back(
            runtime::ObservationEvent{core::RuntimeObservation{checkpoint_observation}});
        m_last_checkpoint_observation = checkpoint_observation;
    }
    if (has_blocking_diagnostic(result.diagnostics))
        result.disposition = runtime::RuntimeInputDisposition::Failed;
    result.budget = m_transaction_budget_outcome;
    m_transaction_impacts.clear();
    m_transaction_elapsed = std::chrono::milliseconds{0};
    m_dispatch_active = false;
    return result;
}

void RuntimeSession::Impl::set_effective_gameplay_pause(core::EffectiveGameplayPause pause) noexcept
{
    assert_owner_thread();
    if (m_effective_gameplay_pause == pause)
        return;
    m_effective_gameplay_pause = std::move(pause);
    m_force_publication = true;
}

const core::LineVoicePosition* RuntimeSession::Impl::live_line_voice_position() const
{
    if (!m_line_voice_position || m_audio_replay_active)
        return nullptr;
    const auto voice = active_synchronized_line_voice();
    return voice && voice->operation == m_line_voice_position->operation ? &*m_line_voice_position
                                                                         : nullptr;
}

void RuntimeSession::Impl::set_line_voice_position(std::optional<core::LineVoicePosition> position)
{
    assert_owner_thread();
    if (m_line_voice_position == position)
        return;
    const auto span = [&] {
        return core::active_expression_span(m_project, m_kernel->state(), m_runtime_locale,
                                            live_line_voice_position());
    };
    const auto* before = span();
    m_line_voice_position = std::move(position);
    if (span() != before)
        m_force_publication = true;
}

bool RuntimeSession::Impl::explicit_gameplay_paused() const noexcept
{
    assert_owner_thread();
    return m_kernel->state().gameplay_paused();
}

RuntimeSession::RuntimeSession(std::unique_ptr<Impl> impl) noexcept : m_impl(std::move(impl)) {}
RuntimeSession::~RuntimeSession() = default;
RuntimeSession::RuntimeSession(RuntimeSession&&) noexcept = default;
RuntimeSession& RuntimeSession::operator=(RuntimeSession&&) noexcept = default;

core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
RuntimeSession::prepare_rollback_candidate(std::uint64_t entry_id, ScriptInvocationPort& scripts,
                                           PresentationRuntimePort& presentation,
                                           core::TypedSaveSlotStore& saves) const
{
    return m_impl->prepare_rollback_candidate(entry_id, scripts, presentation, saves);
}

const RuntimeRollbackHistory::Entry*
RuntimeSession::rollback_target(const core::RuntimeInputMessage& input) const noexcept
{
    return m_impl->rollback_target(input);
}

void RuntimeSession::project_rollback_availability(core::TypedRuntimeUIViewState& view) const
{
    m_impl->project_rollback_availability(view);
}

std::size_t RuntimeSession::rollback_depth(bool forward) const noexcept
{
    return m_impl->rollback_depth(forward);
}

bool RuntimeSession::rollback_capture_enabled() const noexcept
{
    return m_impl->rollback_capture_enabled();
}

void RuntimeSession::set_rollback_capture_enabled(bool enabled) noexcept
{
    m_impl->m_runtime_budget.capture_rollback = enabled;
    if (!enabled)
        m_impl->m_checkpoint_service.block_rollback();
}

RuntimeDispatchResult RuntimeSession::dispatch(const core::RuntimeInputMessage& input)
{
    return m_impl->dispatch(input);
}

const core::CompiledProject& RuntimeSession::compiled_project() const noexcept
{
    return m_impl->m_project;
}

core::Diagnostics RuntimeSession::seed_profile_state(const core::ProfileStateSeed& seed)
{
    return m_impl->seed_profile_state(seed);
}

const core::PlayerProfileState& RuntimeSession::profile_state() const noexcept
{
    return m_impl->m_profile.accepted_state();
}

RuntimeProfileContext RuntimeSession::replacement_profile_context() const
{
    return m_impl->replacement_profile_context();
}

void RuntimeSession::bind_profile_host_admission() noexcept
{
    m_impl->m_profile_host_admission = true;
}

core::Diagnostics RuntimeSession::settle_profile_host_transaction(bool admitted)
{
    return m_impl->settle_profile_host_transaction(admitted);
}

std::shared_ptr<LayoutProfileWriteScope> RuntimeSession::begin_layout_profile_event()
{
    return m_impl->begin_layout_profile_event();
}

std::optional<core::LayoutProfileEventInput>
RuntimeSession::finish_layout_profile_event(std::shared_ptr<LayoutProfileWriteScope> scope,
                                            bool succeeded,
                                            std::vector<core::RuntimeInputMessage>& inputs,
                                            bool has_shell_commands, core::Diagnostics& diagnostics)
{
    return m_impl->finish_layout_profile_event(std::move(scope), succeeded, inputs,
                                               has_shell_commands, diagnostics);
}

core::Diagnostics RuntimeSession::take_profile_diagnostics()
{
    return std::exchange(m_impl->m_profile_diagnostics, {});
}

bool RuntimeSession::settle_presentation_publication(core::PresentationOperationId operation,
                                                     bool admitted)
{
    return m_impl->settle_presentation_publication(operation, admitted);
}

bool RuntimeSession::cancel_pending_presentation_publication()
{
    return m_impl->cancel_pending_presentation_publication();
}

RuntimeDispatchResult RuntimeSession::publish_initial_state()
{
    return m_impl->publish_initial_state();
}

RuntimeDispatchResult RuntimeSession::commit_locale(std::string locale)
{
    return m_impl->commit_locale(std::move(locale));
}

RuntimeDispatchResult RuntimeSession::reconcile_committed_locale_cues()
{
    return m_impl->reconcile_committed_locale_cues();
}

std::string_view RuntimeSession::runtime_locale() const noexcept
{
    return m_impl->m_runtime_locale;
}

core::Result<StageMotionPosition, core::Diagnostics> RuntimeSession::control_stage_playback(
    const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
    const PlaybackIdentity* expected, const StageMotionControl* control)
{
    return m_impl->stage_playback(key, occurrence, expected, control);
}

core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimeSession::control_cinematic_playback(const core::CinematicPlaybackFilter& filter,
                                           const PlaybackIdentity* expected,
                                           const StageMotionControl* control)
{
    return m_impl->cinematic_playback(filter, expected, control);
}

core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimeSession::control_cinematic_audio(core::PresentationOperationId operation,
                                        const PlaybackIdentity* expected,
                                        std::optional<float> volume, std::optional<bool> muted)
{
    return m_impl->cinematic_audio_control(operation, expected, volume, muted);
}

core::PresentationOperationId RuntimeSession::allocate_presentation_operation_id() noexcept
{
    m_impl->assert_owner_thread();
    return core::PresentationOperationId::from_number(m_impl->m_next_presentation_id++);
}

core::AudioOperationId RuntimeSession::allocate_audio_operation_id() noexcept
{
    m_impl->assert_owner_thread();
    return core::AudioOperationId::from_number(m_impl->m_next_audio_id++);
}

const core::SessionState& RuntimeSession::presentation_state() const noexcept
{
    return m_impl->presentation_state();
}

std::optional<core::SeenContentId> RuntimeSession::current_text_identity() const
{
    return m_impl->current_text_identity();
}

std::span<const core::AudioOperationId> RuntimeSession::current_line_voice_operations() const
{
    return m_impl->current_line_voice_operations();
}

std::optional<RuntimeSession::ActiveSynchronizedLineVoice>
RuntimeSession::active_synchronized_line_voice() const
{
    return m_impl->active_synchronized_line_voice();
}

bool RuntimeSession::has_queued_line_voice_operations() const noexcept
{
    return m_impl->has_queued_line_voice_operations();
}

const RuntimeCheckpointService& RuntimeSession::checkpoint_service() const noexcept
{
    m_impl->assert_owner_thread();
    return m_impl->m_checkpoint_service;
}

std::vector<core::CheckpointSaveOutcome> RuntimeSession::take_checkpoint_save_outcomes()
{
    m_impl->assert_owner_thread();
    return m_impl->m_checkpoint_service.take_completed_save_outcomes();
}

std::optional<core::CheckpointThumbnailCaptureRequest>
RuntimeSession::pending_checkpoint_thumbnail_capture() const noexcept
{
    m_impl->assert_owner_thread();
    return m_impl->m_checkpoint_service.pending_thumbnail_capture();
}

core::Result<void, core::Diagnostics>
RuntimeSession::attach_checkpoint_thumbnail(const core::CheckpointThumbnailCaptureRequest& request,
                                            core::SaveCheckpointThumbnail thumbnail)
{
    m_impl->assert_owner_thread();
    return m_impl->m_checkpoint_service.attach_thumbnail(request, std::move(thumbnail));
}

bool RuntimeSession::discard_checkpoint_thumbnail_capture(
    const core::CheckpointThumbnailCaptureRequest& request) noexcept
{
    m_impl->assert_owner_thread();
    return m_impl->m_checkpoint_service.discard_thumbnail_capture(request);
}

std::size_t RuntimeSession::pending_command_count() const noexcept
{
    return m_impl->pending_command_count();
}

RuntimeCommandGateway& RuntimeSession::gateway() noexcept { return m_impl->gateway(); }

const RuntimeCommandGateway& RuntimeSession::gateway() const noexcept { return m_impl->gateway(); }

core::SpatialClickability
RuntimeSession::spatial_clickability(const core::compiled::ResolvedHotspotTarget& target) const
{
    return m_impl->spatial_clickability(target);
}

bool RuntimeSession::explicit_gameplay_paused() const noexcept
{
    return m_impl->explicit_gameplay_paused();
}

bool RuntimeSession::controller_snapshot_settled() const noexcept
{
    return m_impl->controller_snapshot_settled();
}

std::uint64_t RuntimeSession::presentation_rollback_serial() const noexcept
{
    return m_impl->presentation_rollback_serial();
}

bool RuntimeSession::controller_replay_active() const noexcept
{
    return m_impl->m_controller_replay;
}

bool RuntimeSession::audio_replay_active() const noexcept { return m_impl->m_audio_replay_active; }

const std::vector<core::RecordedControllerBatch>&
RuntimeSession::recorded_controller_batches() const noexcept
{
    return m_impl->m_recorded_controller_batches;
}

std::size_t RuntimeSession::controller_replay_position() const noexcept
{
    return m_impl->m_controller_replay_position;
}

const std::vector<core::RecordedStageActivityOutcome>&
RuntimeSession::recorded_stage_activity_outcomes() const noexcept
{
    return m_impl->m_recorded_stage_activity_outcomes;
}

const std::vector<core::RecordedAudioSeekReceipt>&
RuntimeSession::recorded_audio_seek_receipts() const noexcept
{
    return m_impl->m_recorded_audio_seek_receipts;
}

const std::vector<core::RecordedAudioBoundary>&
RuntimeSession::recorded_audio_boundaries() const noexcept
{
    return m_impl->m_recorded_audio_boundaries;
}

void RuntimeSession::set_line_voice_position(std::optional<core::LineVoicePosition> position)
{
    m_impl->set_line_voice_position(std::move(position));
}

void RuntimeSession::set_effective_gameplay_pause(core::EffectiveGameplayPause pause) noexcept
{
    m_impl->set_effective_gameplay_pause(std::move(pause));
}

std::vector<CinematicControlCommand> RuntimeSession::take_cinematic_controls()
{
    return m_impl->take_cinematic_controls();
}

} // namespace noveltea::runtime
