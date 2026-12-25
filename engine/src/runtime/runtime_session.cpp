#include "noveltea/runtime/runtime_session.hpp"

#include "noveltea/runtime/runtime_executor.hpp"

#include "noveltea/core/message_realization.hpp"
#include "noveltea/core/rich_text.hpp"
#include "noveltea/core/runtime_diagnostic_context.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <limits>
#include <cmath>
#include <type_traits>

namespace noveltea::runtime {
namespace {

template<class> inline constexpr bool always_false = false;

bool has_blocking_diagnostic(const core::Diagnostics& diagnostics) noexcept
{
    return std::ranges::any_of(diagnostics, [](const core::Diagnostic& diagnostic) {
        return diagnostic.severity == core::ErrorSeverity::Error ||
               diagnostic.severity == core::ErrorSeverity::Fatal;
    });
}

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

bool activity_preentry(const core::SessionState& state)
{
    const auto* frame = state.flow_stack().empty()
                            ? nullptr
                            : std::get_if<core::SceneFrame>(&state.flow_stack().back());
    return frame &&
           std::holds_alternative<core::SceneActivityPreEntryPosition>(frame->position.substate) &&
           !state.blocker();
}

bool is_gameplay_advancement(const core::RuntimeInputMessage& input) noexcept
{
    return std::visit(
        [](const auto& value) {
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
        },
        input);
}

ResidentActionPredictionCandidate
resident_action_candidate(const ResidentInteractionPredictionCandidate& candidate)
{
    return {.program = candidate.program,
            .verb = candidate.verb,
            .binding_count = candidate.binding_count,
            .primary = candidate.primary};
}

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

const core::compiled::SceneInstruction*
active_scene_instruction(const core::CompiledProject& project, const core::SceneFrame& frame)
{
    if (!frame.position.next_step)
        return nullptr;
    const auto* scene = project.find_scene(frame.scene);
    if (scene == nullptr)
        return nullptr;
    const auto found = std::ranges::find_if(
        scene->program.instructions, [&](const core::compiled::SceneInstruction& instruction) {
            return std::visit(
                [&](const auto& value) { return value.id == *frame.position.next_step; },
                instruction);
        });
    return found == scene->program.instructions.end() ? nullptr : &*found;
}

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

bool pending_is_room_navigation(const PendingPresentationOperation& operation) noexcept
{
    return std::holds_alternative<PendingRoomNavigationOperation>(operation);
}

bool pending_is_untimed_publication(const PendingPresentationOperation& operation) noexcept
{
    if (const auto* room = std::get_if<PendingRoomNavigationOperation>(&operation))
        return room->kind == core::compiled::TransitionKind::Cut;
    return std::holds_alternative<PendingSpatialCutOperation>(operation);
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
                } else if constexpr (std::is_same_v<T, PendingWorldCameraPoseOperation>) {
                    auto camera_common = common;
                    camera_common.easing = value.easing;
                    return core::WorldCameraPoseOperation{camera_common, value.target,
                                                          value.completion};
                } else if constexpr (std::is_same_v<T, PendingStageMotionOperation>) {
                    auto motion_common = common;
                    motion_common.clock = value.clock;
                    return core::StageMotionOperation{motion_common,     value.target,
                                                      value.track,       value.track_kind,
                                                      value.persistence, value.completion};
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

FlowPredictionContext RuntimeSession::build_prediction_context(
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

RuntimeSession::RuntimeSession(const core::CompiledProject& project, ScriptInvocationPort& scripts,
                               PresentationModelPort& presentation_model,
                               PresentationRuntimePort& presentation,
                               core::TypedSaveSlotStore& saves,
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
        auto samples = m_logical_stage_motion.sample(snapshot, m_committed_stage_clock);
        if (!samples)
            return std::nullopt;
        const auto& sample = *samples.value_if();
        std::map<core::StageOccurrenceId, core::Mat4> matrices;
        for (const auto& stage : snapshot.stages) {
            auto evaluated = core::evaluate_stage(stage, snapshot.desired, sample.motion_replace,
                                                  sample.finite, sample.motion_additive, {});
            if (!evaluated)
                return std::nullopt;
            for (const auto& node : *evaluated.value_if())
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

RuntimeSession::~RuntimeSession()
{
    assert_owner_thread();
    if (m_layout_profile_scope)
        (void)m_layout_profile_scope->close();
    m_presentation.terminate(core::PresentationCancellationReason::OwnerEnded);
    invalidate_kernel(runtime::ScriptCancellationReason::RunningGameDestroyed);
}

void RuntimeSession::assert_owner_thread() const noexcept
{
    assert(std::this_thread::get_id() == m_owner_thread &&
           "RuntimeSession must be used only from its owning thread");
}

std::size_t RuntimeSession::pending_command_count() const noexcept
{
    assert_owner_thread();
    return m_kernel->gateway().command_queue().size();
}

RuntimeCommandGateway& RuntimeSession::gateway() noexcept
{
    assert_owner_thread();
    return m_kernel->gateway();
}

const RuntimeCommandGateway& RuntimeSession::gateway() const noexcept
{
    assert_owner_thread();
    return m_kernel->gateway();
}

void RuntimeSession::record_structural_mutation() noexcept
{
    m_transaction_impacts.record(runtime::MutationImpact::StructuralStateChanged);
    m_transaction_impacts.record(runtime::MutationImpact::GameplayUiInvalidated);
    m_transaction_impacts.record(runtime::MutationImpact::PresentationInvalidated);
    m_transaction_impacts.record(runtime::MutationImpact::CheckpointReadinessInvalidated);
    m_transaction_impacts.record(runtime::MutationImpact::ObservationInvalidated);
}

void RuntimeSession::record_time_mutation(std::chrono::milliseconds elapsed) noexcept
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

bool RuntimeSession::scene_event_dependency_pending(const core::FlowFrameId& owner,
                                                    const core::SceneId& scene,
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

const core::SessionState& RuntimeSession::presentation_state() const noexcept
{
    assert_owner_thread();
    return m_kernel->state();
}

bool RuntimeSession::controller_snapshot_settled() const noexcept
{
    assert_owner_thread();
    return !m_kernel->room_precommit_active() && !m_kernel->pending_presentation_operation() &&
           !m_pending_operation_publication;
}

std::uint64_t RuntimeSession::presentation_rollback_serial() const noexcept
{
    assert_owner_thread();
    return m_kernel->presentation_rollback_serial();
}

core::Diagnostics RuntimeSession::settle_transaction(bool capture_rollback)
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

void RuntimeSession::queue_input(core::RuntimeInputMessage input)
{
    m_script_inputs.push_back(std::move(input));
}

std::shared_ptr<const core::ModelPoseInputs>
RuntimeSession::model_playback_source(const core::StageNodeKey& key) const
{
    const auto& snapshot = m_stage_occurrences.snapshot();
    const auto* target = m_stage_occurrences.resolve(key);
    if (!target)
        return {};
    const auto inputs = m_presentation.model_pose_inputs(snapshot);
    const auto found = inputs.find(target->occurrence);
    return found == inputs.end() ? nullptr : found->second;
}

void RuntimeSession::commit_logical_stage_sample()
{
    const auto snapshot = m_current_publication ? m_current_publication->stages : nullptr;
    if (snapshot != m_logical_stage_snapshot) {
        // A durable phase tick republishes geometry, but not track definitions
        // or resolved targets. Retain prepared timelines across those revisions.
        if (!snapshot || !m_logical_stage_snapshot ||
            snapshot->stages != m_logical_stage_snapshot->stages ||
            snapshot->desired_motion != m_logical_stage_snapshot->desired_motion ||
            snapshot->motion_tracks != m_logical_stage_snapshot->motion_tracks)
            m_logical_stage_motion.reconcile(snapshot.get(), m_logical_clock);
        m_logical_stage_snapshot = snapshot;
    }
    m_committed_stage_clock = m_logical_clock;
}

bool RuntimeSession::logical_stage_sample_settled() const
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

core::SpatialClickability
RuntimeSession::spatial_clickability(const core::compiled::ResolvedHotspotTarget& target) const
{
    if (!logical_stage_sample_settled())
        return {};
    const auto& reference = m_project.settings().display.reference_resolution;
    auto samples =
        m_logical_stage_motion.sample(*m_current_publication->stages, m_committed_stage_clock);
    if (!samples)
        return {};
    const auto& snapshot = *m_current_publication->stages;
    samples.value_if()->model_pose_inputs = m_presentation.model_pose_inputs(snapshot);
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
        *samples.value_if());
    return result ? *result.value_if() : core::SpatialClickability{};
}

core::Result<InteractableVisibilityObservation, core::Diagnostics>
RuntimeSession::interactable_visibility(const core::InteractableInstanceId& interactable) const
{
    if (!logical_stage_sample_settled())
        return core::Result<InteractableVisibilityObservation, core::Diagnostics>::failure(
            {diagnostic("runtime.stale_visibility_revision",
                        "No settled authoritative camera revision")});
    const auto& reference = m_project.settings().display.reference_resolution;
    auto samples =
        m_logical_stage_motion.sample(*m_current_publication->stages, m_committed_stage_clock);
    if (!samples)
        return core::Result<InteractableVisibilityObservation, core::Diagnostics>::failure(
            std::move(samples.error()));
    samples.value_if()->model_pose_inputs =
        m_presentation.model_pose_inputs(*m_current_publication->stages);
    auto visible = core::canonical_interactable_visible(
        *m_current_publication->stages, interactable,
        {static_cast<float>(reference.width), static_cast<float>(reference.height)},
        *samples.value_if());
    if (!visible)
        return core::Result<InteractableVisibilityObservation, core::Diagnostics>::failure(
            std::move(visible.error()));
    return core::Result<InteractableVisibilityObservation, core::Diagnostics>::success(
        {m_current_publication->revision, *visible.value_if()});
}

core::Diagnostic RuntimeSession::diagnostic(std::string code, std::string message) const
{
    return core::Diagnostic{.code = std::move(code), .message = std::move(message)};
}

core::Diagnostics
RuntimeSession::capture_command_builder_subject(const core::compiled::InteractionSubject& subject)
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

void RuntimeSession::invalidate_kernel(ScriptCancellationReason reason) noexcept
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

core::Diagnostics RuntimeSession::run_kernel(std::vector<runtime::RuntimeEvent>& events,
                                             std::vector<core::RuntimeObservation>& observations,
                                             bool fast_forward)
{
    if (m_pending_operation_publication &&
        (m_pending_controller_recording || m_pending_operation_publication->composition_cut ||
         m_pending_operation_publication->room_navigation))
        return {};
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
        m_kernel->gateway().command_queue().clear();
    }
    if (!has_blocking_diagnostic(diagnostics) && !m_running_detached_flows &&
        !m_kernel->room_precommit_active() && !m_kernel->pending_presentation_operation())
        run_detached_flows(events, observations, diagnostics);
    if (m_kernel->state().flow_stack().empty()) {
        m_kernel->clear_trigger_context();
        m_kernel->clear_trigger_presentation_parent();
    }
    return diagnostics;
}

core::Diagnostics
RuntimeSession::run_kernel_once(std::vector<runtime::RuntimeEvent>& events,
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

void RuntimeSession::stage_gateway_events()
{
    for (auto& event : m_kernel->gateway().take_events())
        m_pending_events.emplace_back(std::move(event));
}

void RuntimeSession::drain_pending_events(std::vector<runtime::RuntimeEvent>& events)
{
    events.insert(events.end(), std::make_move_iterator(m_pending_events.begin()),
                  std::make_move_iterator(m_pending_events.end()));
    m_pending_events.clear();
}

void RuntimeSession::drain_script_inputs(std::vector<runtime::RuntimeEvent>& events,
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

void RuntimeSession::collect_runtime_actions(core::Diagnostics& diagnostics)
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
            .pan_source = std::move(pending.pan_source),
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

bool RuntimeSession::source_owner_is_current(
    const runtime::DeferredRuntimeCommand& command) const noexcept
{
    if (std::holds_alternative<runtime::RequestAutosaveCommand>(command.payload) ||
        !command.source.frame)
        return true;
    return !m_kernel->state().flow_stack().empty() &&
           core::flow_frame_id(m_kernel->state().flow_stack().back()) == *command.source.frame;
}

core::Diagnostics RuntimeSession::start_detached_scene(const StartDetachedSceneCommand& command,
                                                       const RuntimeSourceContext& source)
{
    auto started =
        m_kernel->flow().start_detached(command.scene, command.owner, command.inputs, source.frame);
    if (!started)
        return std::move(started).error();

    record_structural_mutation();
    return {};
}

void RuntimeSession::run_detached_flows(std::vector<runtime::RuntimeEvent>& events,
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

void RuntimeSession::stage_spatial_cut(core::SessionState source_state)
{
    std::optional<core::RoomPresentationResolution> source_room;
    if (m_kernel->room_presentation())
        source_room = *m_kernel->room_presentation();
    m_kernel->stage_pending_presentation(PendingSpatialCutOperation{}, std::move(source_state),
                                         std::move(source_room));
}

void RuntimeSession::attach_command_context(core::Diagnostics& diagnostics,
                                            const runtime::DeferredRuntimeCommand& command) const
{
    if (!command.source.diagnostic)
        return;
    for (auto& item : diagnostics) {
        if (!item.runtime_context)
            item.runtime_context =
                std::make_shared<const core::RuntimeDiagnosticContext>(*command.source.diagnostic);
    }
}

core::Diagnostics RuntimeSession::execute_deferred_command(const DeferredRuntimeCommand& command)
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
                auto changed = m_kernel->state().upsert_desired_audio(m_project, payload.value);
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
                                 std::is_same_v<T, runtime::SetStageParametersCommand>) {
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
                              m_kernel->state().stage_parameter_state()))
                    stage_spatial_cut(std::move(source_state));
            } else if constexpr (std::is_same_v<T, runtime::SetStageNodeTransformCommand>) {
                const auto* node = m_stage_occurrences.resolve(payload.occurrence);
                if (!node || node->key != payload.key) {
                    diagnostics.push_back(diagnostic("runtime.stale_stage_node",
                                                     "Stage Node occurrence is no longer mounted"));
                    return;
                }
                auto changed = m_kernel->state().set_stage_node_transform(m_project, payload.key,
                                                                          payload.transform);
                if (!changed)
                    diagnostics = std::move(changed).error();
            } else {
                static_assert(always_false<T>, "Unhandled DeferredRuntimeCommandPayload");
            }
        },
        command.payload);
    if (!diagnostics.empty()) {
        attach_command_context(diagnostics, command);
        return diagnostics;
    }
    if (!std::holds_alternative<runtime::RequestAutosaveCommand>(command.payload))
        record_structural_mutation();
    return diagnostics;
}

void RuntimeSession::drain_deferred_commands(std::vector<runtime::RuntimeEvent>& events,
                                             std::vector<core::RuntimeObservation>& observations,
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
                             command->payload)) {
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
            commands.clear();
            break;
        }
        // Batch queued Stage changes into the same admission candidate. Do not
        // advance gameplay past the cut before its assets have been admitted.
        if (m_kernel->pending_presentation_operation() &&
            std::holds_alternative<PendingSpatialCutOperation>(
                *m_kernel->pending_presentation_operation()))
            continue;
        if (!std::holds_alternative<runtime::RequestAutosaveCommand>(command->payload) &&
            (!precommit || commands.empty())) {
            auto continued = run_kernel_once(events, observations);
            if (!continued.empty()) {
                core::append_diagnostics(diagnostics, std::move(continued));
                commands.clear();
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
        commands.clear();
        m_kernel->rollback_room_precommit();
        if (m_kernel->pending_presentation_operation() &&
            std::holds_alternative<PendingSpatialCutOperation>(
                *m_kernel->pending_presentation_operation()))
            m_kernel->rollback_pending_presentation();
    }
    m_draining_deferred_commands = false;
}

void RuntimeSession::project_publication(WorkResult& work, runtime::RuntimeDispatchResult& result)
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
            !m_dialogue_audio_wait && !m_dialogue_presentation_wait;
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
                  &m_kernel->scene_stage_presentations(), &stages);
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
                std::holds_alternative<PendingSpatialCutOperation>(*pending)
                    ? &m_kernel->scene_stage_presentations()
                    : nullptr,
                &source_stages);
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
                // A first-operation predecessor is not yet in the committed registry.
                // Prepare its destination from that registry to preserve live node lineage.
                core::StageProjectionTransaction destination_stages{*source_stages.candidate};
                auto projected_destination = m_presentation_model.project(
                    m_project, m_kernel->world(), m_kernel->state(),
                    room_resolution == nullptr ? nullptr : &room_resolution->presentation,
                    &m_kernel->scene_stage_presentations(), &destination_stages);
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
        !std::holds_alternative<PendingPlayVideoOperation>(*pending) && source_snapshot &&
        !pending_is_room_navigation(*pending) &&
        same_snapshot_value(presentation_value, *source_snapshot)) {
        const auto completion = pending_completion(*pending);
        if (completion) {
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
            if (const auto* motion = std::get_if<PendingMotionOperation>(&*pending))
                m_pending_presentation->script = motion->script;
            else if (const auto* video = std::get_if<PendingPlayVideoOperation>(&*pending))
                m_pending_presentation->script = video->script;
            if (std::holds_alternative<PendingPlayVideoOperation>(*pending))
                record_scene_event_presentation_operation(operation_id);
        } else if (!operations.empty()) {
            record_scene_event_presentation_operation(operation_id);
        }
        if (operation)
            if (const auto* video = std::get_if<core::PlayVideoOperation>(&*operation))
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
        auto removed = m_kernel->state().set_stage_node_motion(m_project, key, std::nullopt);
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
    runtime::RuntimePublication publication{.revision = m_next_publication_revision,
                                            .gameplay_ui = std::move(gameplay_ui),
                                            .presentation = std::move(presentation_value),
                                            .observations = std::move(observations),
                                            .gameplay_instances = std::move(gameplay_instances),
                                            .prediction_context = std::move(prediction_context),
                                            .active_scene = std::move(active_scene),
                                            .active_dialogue = std::move(active_dialogue),
                                            .resident_room_prediction =
                                                std::move(resident_room_prediction),
                                            .stages = std::move(published_stages)};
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

core::Result<core::ControllerCommandBatchInput, core::Diagnostics>
RuntimeSession::rebind_controller_replay(const core::ControllerCommandBatchInput& batch,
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

void RuntimeSession::finish_controller_recording(bool accepted)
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
                                  .pan_source = std::nullopt,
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

bool RuntimeSession::settle_presentation_publication(core::PresentationOperationId operation,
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

bool RuntimeSession::cancel_pending_presentation_publication()
{
    assert_owner_thread();
    if (!m_pending_operation_publication)
        return false;
    return settle_presentation_publication(m_pending_operation_publication->operation, false);
}

std::optional<core::SeenContentId> RuntimeSession::advancing_text_identity(bool skipping) const
{
    const auto& state = m_kernel->state();
    if (state.flow_stack().empty() || !state.presented_text())
        return std::nullopt;
    if (const auto* dialogue = std::get_if<core::DialogueFrame>(&state.flow_stack().back())) {
        const auto& position = dialogue->position;
        if (position.reveal_progress != 1.0 ||
            (!skipping && state.presented_text()->markup == core::TextMarkup::ActiveText &&
             position.reveal_page <
                 core::parse_rich_text(state.presented_text()->text).page_breaks.size()))
            return std::nullopt;
    }
    return current_text_identity();
}

std::optional<core::SeenContentId> RuntimeSession::current_text_identity() const
{
    const auto& state = m_kernel->state();
    if (state.flow_stack().empty() || !state.presented_text())
        return std::nullopt;
    const auto& top = state.flow_stack().back();
    if (const auto* dialogue = std::get_if<core::DialogueFrame>(&top)) {
        const auto& position = dialogue->position;
        if (position.segment && !position.awaiting_completion && position.next_effect == 0 &&
            !position.effect_command &&
            position.stage == core::DialogueFramePosition::Stage::ApplySegmentEffects) {
            const auto* definition = m_project.find_dialogue(dialogue->dialogue);
            if (!definition)
                return std::nullopt;
            for (const auto& block : definition->program.blocks) {
                const auto* sequence = std::get_if<core::compiled::DialogueSequenceBlock>(&block);
                if (!sequence || sequence->id != position.block)
                    continue;
                for (const auto& segment : sequence->segments) {
                    const auto* line = std::get_if<core::compiled::DialogueLineSegment>(&segment);
                    if (line && line->id == *position.segment)
                        return core::resolve_seen_content_id(
                            core::SeenDialogueLine{dialogue->dialogue, line->id},
                            !line->seen_tracking, line->seen_key);
                }
            }
            return std::nullopt;
        }
    }
    if (const auto* scene = std::get_if<core::SceneFrame>(&top)) {
        const auto* instruction = active_scene_instruction(m_project, *scene);
        const auto* line =
            instruction ? std::get_if<core::compiled::ShowTextInstruction>(instruction) : nullptr;
        if (line && std::holds_alternative<core::SceneInstructionCompletionPosition>(
                        scene->position.substate))
            return core::resolve_seen_content_id(core::SeenSceneText{scene->scene, line->id},
                                                 !line->seen_tracking, line->seen_key);
    }
    return std::nullopt;
}

core::Diagnostics RuntimeSession::settle_profile_host_transaction(bool admitted)
{
    assert_owner_thread();
    if (!admitted) {
        m_profile.reject_candidate();
        m_checkpoint_service.settle_candidate_writes(false);
        return {};
    }
    if (m_pending_operation_publication || m_kernel->room_precommit_active() ||
        m_kernel->pending_presentation_operation())
        return {};
    auto diagnostics = m_profile.accept();
    core::append_diagnostics(diagnostics, m_profile.activate_candidate());
    m_checkpoint_service.settle_candidate_writes(true);
    return diagnostics;
}

bool RuntimeSession::layout_profile_event_ready() const noexcept
{
    return m_running && !m_pending_operation_publication && !m_kernel->room_precommit_active() &&
           !m_kernel->pending_presentation_operation() &&
           m_kernel->gateway().command_queue().empty() && m_script_inputs.empty() &&
           !m_profile.has_draft();
}

std::shared_ptr<LayoutProfileWriteScope> RuntimeSession::begin_layout_profile_event()
{
    assert_owner_thread();
    std::erase_if(m_layout_profile_work, [](const auto& work) { return work.token.expired(); });
    const auto& declarations = m_project.profile_declarations();
    if ((declarations.unlocks.empty() && declarations.properties.empty()) || m_dispatch_active ||
        m_layout_profile_scope || !layout_profile_event_ready())
        return {};
    m_layout_profile_scope =
        std::shared_ptr<LayoutProfileWriteScope>(new LayoutProfileWriteScope(m_kernel->gateway()));
    return m_layout_profile_scope;
}

std::optional<core::LayoutProfileEventInput>
RuntimeSession::finish_layout_profile_event(std::shared_ptr<LayoutProfileWriteScope> scope,
                                            bool succeeded,
                                            std::vector<core::RuntimeInputMessage>& inputs,
                                            bool has_shell_commands, core::Diagnostics& diagnostics)
{
    assert_owner_thread();
    if (!scope || scope != m_layout_profile_scope)
        return std::nullopt;
    auto mutations = scope->close();
    m_layout_profile_scope.reset();
    // The callback started without a draft. Do not let a later unrelated
    // dispatch accept these speculative writes.
    m_profile.discard();
    if (!succeeded || (!mutations.empty() && has_shell_commands)) {
        m_script_inputs.clear();
        m_kernel->gateway().command_queue().clear();
        inputs.clear();
        if (succeeded)
            diagnostics.push_back(
                diagnostic("runtime.layout_profile_shell_conflict",
                           "Profile writes cannot share an event with Shell commands"));
        return std::nullopt;
    }
    if (mutations.empty())
        return std::nullopt;
    const auto incompatible = [](const core::RuntimeInputMessage& input) {
        return std::holds_alternative<core::StopRuntimeInput>(input) ||
               std::holds_alternative<core::StartRuntimeInput>(input) ||
               std::holds_alternative<core::ResetRuntimeInput>(input) ||
               std::holds_alternative<core::LoadRuntimeInput>(input) ||
               std::holds_alternative<core::BeginPlaybackInput>(input) ||
               std::holds_alternative<core::EndPlaybackInput>(input) ||
               std::holds_alternative<core::ClearPlaybackInput>(input) ||
               std::holds_alternative<core::ReplayPlaybackInput>(input) ||
               std::holds_alternative<core::UndoPlaybackStepInput>(input) ||
               std::holds_alternative<core::LayoutProfileEventInput>(input);
    };
    if (std::ranges::any_of(inputs, incompatible) ||
        std::ranges::any_of(m_script_inputs, incompatible)) {
        m_script_inputs.clear();
        m_kernel->gateway().command_queue().clear();
        inputs.clear();
        diagnostics.push_back(diagnostic("runtime.layout_profile_replacement_conflict",
                                         "Profile writes cannot share a Layout event with session "
                                         "replacement or Playback controls"));
        return std::nullopt;
    }
    auto token = std::make_shared<const core::LayoutProfileEventToken>();
    LayoutProfileWork work{.token = token,
                           .base = m_profile.accepted_state(),
                           .mutations = std::move(mutations),
                           .inputs = std::exchange(m_script_inputs, {}),
                           .commands = {}};
    work.inputs.insert(work.inputs.end(), std::make_move_iterator(inputs.begin()),
                       std::make_move_iterator(inputs.end()));
    inputs.clear();
    auto& queue = m_kernel->gateway().command_queue();
    while (auto command = queue.pop_front())
        work.commands.push_back({std::move(command->source), std::move(command->payload)});
    m_layout_profile_work.push_back(std::move(work));
    return core::LayoutProfileEventInput{std::move(token)};
}

void RuntimeSession::apply_layout_profile_event(const core::LayoutProfileEventInput& input,
                                                WorkResult& result)
{
    const auto found = std::ranges::find_if(m_layout_profile_work, [&](const auto& work) {
        return input.token && work.token.lock() == input.token;
    });
    if (found == m_layout_profile_work.end() || !layout_profile_event_ready() ||
        found->base != m_profile.accepted_state()) {
        result.diagnostics.push_back(diagnostic("runtime.layout_profile_event_unavailable",
                                                "Layout profile event is stale, its profile "
                                                "changed, already used, or admission is busy"));
        if (found != m_layout_profile_work.end())
            m_layout_profile_work.erase(found);
        return;
    }
    auto work = std::move(*found);
    m_layout_profile_work.erase(found);
    for (auto& mutation : work.mutations) {
        auto applied = std::visit(
            [&](auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::UnlockProfileEntryCommand>)
                    return m_profile.unlock(value.unlock_id);
                else if constexpr (std::is_same_v<T, core::SetProfilePropertyCommand>)
                    return m_profile.set_property(value.property_id, std::move(value.value));
                else
                    return m_profile.clear_property(value.property_id);
            },
            mutation);
        if (!applied) {
            core::append_diagnostics(result.diagnostics, std::move(applied).error());
            return;
        }
    }
    // Captured script commands must not drain in an unrelated transaction.
    // Re-enqueue only when the routing/admission token actually reaches us.
    for (auto& command : work.commands) {
        auto queued = m_kernel->gateway().command_queue().enqueue(std::move(command));
        if (!queued) {
            core::append_diagnostics(result.diagnostics, std::move(queued).error());
            return;
        }
    }
    for (std::size_t index = 0; index < work.inputs.size(); ++index) {
        const auto& nested = work.inputs[index];
        if (index &&
            (m_kernel->pending_presentation_operation() || m_kernel->room_precommit_active())) {
            result.diagnostics.push_back(diagnostic(
                "runtime.layout_profile_input_pending",
                "A later Layout event action cannot bypass pending presentation admission"));
            return;
        }
        if (std::holds_alternative<core::LayoutProfileEventInput>(nested)) {
            result.diagnostics.push_back(diagnostic("runtime.layout_profile_nested_event",
                                                    "Nested Layout profile event is invalid"));
            return;
        }
        auto applied = apply_input(nested, true);
        result.events.insert(result.events.end(), std::make_move_iterator(applied.events.begin()),
                             std::make_move_iterator(applied.events.end()));
        result.observations.insert(result.observations.end(),
                                   std::make_move_iterator(applied.observations.begin()),
                                   std::make_move_iterator(applied.observations.end()));
        core::append_diagnostics(result.diagnostics, std::move(applied.diagnostics));
        if (applied.disposition != RuntimeInputDisposition::Handled) {
            result.diagnostics.push_back(
                diagnostic("runtime.layout_profile_input_rejected",
                           "A gameplay input from the Layout profile event was not admitted"));
            return;
        }
        if (m_session_replacement_request)
            result.diagnostics.push_back(
                diagnostic("runtime.layout_profile_replacement_conflict",
                           "A Layout profile transaction cannot replace its owning session"));
        if (has_blocking_diagnostic(result.diagnostics))
            return;
    }
}

RuntimeDispatchResult RuntimeSession::dispatch(const core::RuntimeInputMessage& input)
{
    assert_owner_thread();
    runtime::RuntimeDispatchResult result;
    if (m_dispatch_active || m_layout_profile_scope) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics.push_back(diagnostic(
            "runtime.reentrant_dispatch", "Public runtime dispatch cannot be called recursively"));
        return result;
    }
    if (const auto* batch = std::get_if<core::ControllerCommandBatchInput>(&input)) {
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
        (std::holds_alternative<core::BeginPlaybackInput>(input) ||
         std::holds_alternative<core::EndPlaybackInput>(input) ||
         std::holds_alternative<core::ClearPlaybackInput>(input) ||
         std::holds_alternative<core::ReplayPlaybackInput>(input) ||
         std::holds_alternative<core::UndoPlaybackStepInput>(input))) {
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics.push_back(
            diagnostic("runtime.controller_replay_pending",
                       "Recording controls require a settled runtime transaction"));
        return result;
    }
    if (m_pending_operation_publication &&
        (m_pending_controller_recording || m_pending_operation_publication->composition_cut ||
         m_pending_operation_publication->room_navigation) &&
        (is_gameplay_advancement(input) ||
         std::holds_alternative<core::ControllerCommandBatchInput>(input) ||
         std::holds_alternative<core::CompleteStageActivityInput>(input) ||
         std::holds_alternative<core::MockStageActivityOutcomeInput>(input) ||
         std::holds_alternative<core::ReplayStageActivityOutcomeInput>(input) ||
         std::holds_alternative<core::CompositionSignalInput>(input))) {
        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
        return result;
    }

    std::optional<core::RuntimeInputMessage> rebound_input;
    std::optional<ControllerReplayLineage> replay_lineage;
    if (const auto* batch = std::get_if<core::ControllerCommandBatchInput>(&input);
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
    if (std::holds_alternative<core::ControllerCommandBatchInput>(input) &&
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
    if (std::holds_alternative<core::ControllerCommandBatchInput>(input) &&
        has_blocking_diagnostic(result.diagnostics) && m_pending_controller_recording &&
        !m_pending_operation_publication && m_kernel->pending_presentation_operation())
        m_kernel->rollback_pending_presentation();
    const bool accepted = result.disposition == RuntimeInputDisposition::Handled &&
                          !has_blocking_diagnostic(result.diagnostics);
    const bool rollback_barrier =
        accepted && m_transaction_impacts.contains(MutationImpact::RollbackBarrier);
    const bool rollback_divergence =
        accepted && m_transaction_impacts.contains(MutationImpact::StructuralStateChanged) &&
        is_gameplay_advancement(input) && !std::holds_alternative<core::AdvanceTimeInput>(input) &&
        !std::holds_alternative<core::AdvanceDialogueRevealInput>(input);
    if (m_pending_operation_publication) {
        m_pending_operation_publication->rollback_barrier |= rollback_barrier;
        m_pending_operation_publication->rollback_divergence |= rollback_divergence;
    } else {
        if (rollback_barrier)
            m_checkpoint_service.block_rollback();
        if (rollback_divergence)
            m_checkpoint_service.diverge_rollback();
    }
    core::append_diagnostics(result.diagnostics, settle_transaction(accepted));
    if (accepted && !has_blocking_diagnostic(result.diagnostics) &&
        m_transaction_snap_audio_filters && !m_pending_operation_publication && !result.publication)
        m_presentation.snap_audio_filters();
    if (m_pending_controller_recording && !m_pending_operation_publication &&
        !m_kernel->room_precommit_active() && !m_kernel->pending_presentation_operation())
        finish_controller_recording(result.disposition ==
                                        runtime::RuntimeInputDisposition::Handled &&
                                    !has_blocking_diagnostic(result.diagnostics) &&
                                    !std::holds_alternative<core::StopRuntimeInput>(input));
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
        if (!m_pending_operation_publication)
            m_dialogue_filter_resume.reset();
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
        std::holds_alternative<core::StopRuntimeInput>(input) ||
        result.session_replacement_request) {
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

RuntimeDispatchResult RuntimeSession::publish_initial_state()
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

RuntimeSession::WorkResult RuntimeSession::apply_input(const core::RuntimeInputMessage& input,
                                                       bool scripted)
{
    WorkResult result;
    if (m_dialogue_filter_resume && !m_pending_operation_publication &&
        is_gameplay_advancement(input)) {
        auto resume = std::exchange(m_dialogue_filter_resume, std::nullopt);
        return apply_input(*resume, scripted);
    }
    if (active_blocker<core::StageActivityFlowBlocker>(*m_kernel) &&
        is_gameplay_advancement(input) && !std::holds_alternative<core::AdvanceTimeInput>(input)) {
        result.disposition = runtime::RuntimeInputDisposition::Unhandled;
        return result;
    }
    // The stopped Title's modal layout is removed only after Start succeeds.
    // Do not let that layout pause deadlock the lifecycle transition. Host
    // suspension, explicit pause and ordinary gameplay inputs still gate.
    const bool starting = !m_running && std::holds_alternative<core::StartRuntimeInput>(input);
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
        // Gameplay remains paused, but a durable ambient Model Clip consumes
        // the unscaled clock. Do not run the flow executor or gameplay timers.
        if (const auto* tick = std::get_if<core::AdvanceTimeInput>(&input);
            tick && !m_kernel->state().model_playback_state().empty()) {
            const auto ambient = tick->unscaled_elapsed.value_or(tick->elapsed);
            if (tick->elapsed.count() < 0 || ambient.count() < 0 ||
                ambient >
                    std::chrono::microseconds::max() - m_logical_clock.unscaled_presentation_time) {
                result.diagnostics.push_back(diagnostic("runtime.invalid_elapsed_time",
                                                        "Invalid Model playback clock advance."));
                return result;
            }
            if (m_kernel->state().advance_model_playback(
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
                    m_dialogue_filter_resume.reset();
                } else if constexpr (std::is_same_v<T, core::ResetRuntimeInput>) {
                    m_command_builder.reset();
                    m_dialogue_presentation_wait.reset();
                    m_dialogue_audio_wait.reset();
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
                                    m_dialogue_presentation_wait)
                                    return;
                                blocker = active_blocker<core::InputFlowBlocker>(*m_kernel);
                            }
                        }
                        if (!blocker) {
                            result.diagnostics = run_kernel(result.events, result.observations);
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
                                m_dialogue_presentation_wait)
                                return;
                            input = active_blocker<core::InputFlowBlocker>(*m_kernel);
                            if (!input) {
                                result.diagnostics =
                                    run_kernel(result.events, result.observations, true);
                                return;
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
                        auto changed = m_kernel->state().set_stage_node_transform(
                            m_project, value.camera, value.transform);
                        if (!changed) {
                            result.diagnostics = std::move(changed).error();
                        } else {
                            std::optional<core::RoomPresentationResolution> source_room;
                            if (m_kernel->room_presentation())
                                source_room = *m_kernel->room_presentation();
                            m_kernel->stage_pending_presentation(
                                PendingWorldCameraPoseOperation{
                                    {value.camera.address, value.camera.mount},
                                    value.duration,
                                    value.skippable,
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
                                    audio.push_back({item, std::move(owner)});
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
                        auto consumed = m_kernel->consume_layout_signal_wait(value);
                        if (!consumed)
                            result.diagnostics = std::move(consumed).error();
                        else if (*consumed.value_if()) {
                            record_structural_mutation();
                            result.diagnostics = run_kernel(result.events, result.observations);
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
                    result.diagnostics = run_kernel(result.events, result.observations);
                } else if constexpr (std::is_same_v<T, core::LayoutProfileEventInput>) {
                    apply_layout_profile_event(value, result);
                } else
                    static_assert(always_false<T>, "Unhandled RuntimeInputMessage alternative");
            },
            input);

    if (std::holds_alternative<core::ControllerCommandBatchInput>(input) &&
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
    if (m_playback && !std::holds_alternative<core::ControllerCommandBatchInput>(input)) {
        core::RuntimeObservation playback_observation{core::PlaybackObservation{
            m_playback_step++, result.disposition == runtime::RuntimeInputDisposition::Handled}};
        result.observations.push_back(playback_observation);
        result.events.emplace_back(runtime::ObservationEvent{std::move(playback_observation)});
    }
    return result;
}

void RuntimeSession::set_effective_gameplay_pause(core::EffectiveGameplayPause pause) noexcept
{
    assert_owner_thread();
    if (m_effective_gameplay_pause == pause)
        return;
    m_effective_gameplay_pause = std::move(pause);
    m_force_publication = true;
}

bool RuntimeSession::explicit_gameplay_paused() const noexcept
{
    assert_owner_thread();
    return m_kernel->state().gameplay_paused();
}

} // namespace noveltea::runtime
