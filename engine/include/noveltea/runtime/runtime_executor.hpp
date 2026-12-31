#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_EXECUTOR_HPP
#define NOVELTEA_RUNTIME_RUNTIME_EXECUTOR_HPP

#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/core/feature_view.hpp"
#include "noveltea/core/shared_evaluator.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/runtime/runtime_ports.hpp"
#include "noveltea/runtime/runtime_world.hpp"

#include <iterator>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace noveltea::core {

struct SaveState;

[[nodiscard]] Result<CharacterGestureOperation, Diagnostics> make_character_gesture_operation(
    const CompiledProject& project, const RuntimePresentationSnapshot& snapshot,
    const ActorPresentationKey& actor, const CharacterGestureId& gesture,
    PresentationOperationId operation,
    std::optional<PresentationFlowCompletion> completion = std::nullopt, bool skippable = true);

} // namespace noveltea::core

namespace noveltea::runtime {

using RuntimeExecutionError = std::variant<core::Diagnostics, ScriptInvocationError>;
using RuntimeEffectOutcome = std::variant<core::WaitCompleted, ScriptInvocationSuspended>;

struct ResidentInteractionPredictionCandidate {
    core::InteractionProgramRef program;
    std::optional<core::VerbId> verb;
    std::size_t binding_count = 0;
    bool primary = false;
    bool operator==(const ResidentInteractionPredictionCandidate&) const = default;
};

struct PendingSceneTransitionGroupOperation {
    core::compiled::TransitionKind kind = core::compiled::TransitionKind::Fade;
    std::chrono::milliseconds duration{0};
    std::optional<std::string> color;
    bool skippable = true;
    std::optional<core::PresentationFlowCompletion> completion;
};

struct PendingRoomNavigationOperation {
    std::optional<core::RoomId> source_room;
    core::RoomId target_room;
    core::compiled::TransitionKind kind = core::compiled::TransitionKind::Fade;
    std::chrono::milliseconds duration{0};
    std::optional<std::string> color;
    bool skippable = true;
    std::optional<core::PresentationFlowCompletion> completion;
    std::optional<core::MaterialId> material = std::nullopt;
    std::optional<core::StageId> camera_stage = std::nullopt;
    std::optional<core::MotionTrackId> camera_track = std::nullopt;
    core::compiled::TransitionEasing easing = core::compiled::TransitionEasing::Linear;
};

struct PendingBackgroundOperation {
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    std::optional<core::PresentationFlowCompletion> completion;
};

struct PendingActorOperation {
    core::ActorPresentationKey target;
    core::ActorOperationKind kind = core::ActorOperationKind::Fade;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    std::optional<core::PresentationFlowCompletion> completion;
};

struct PendingLayoutOperation {
    core::MountedLayoutPresentationKey target;
    core::PresentationOwner owner;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    std::optional<core::PresentationFlowCompletion> completion;
};

struct PendingMotionOperation {
    core::MotionOperationTarget target;
    core::AnimationMotionId motion;
    std::optional<core::AnimationMotionId> target_motion;
    core::MotionPlaybackPolicy playback;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    std::optional<core::PresentationFlowCompletion> completion;
    std::optional<core::ScriptInvocationHandle> script;
};

struct PendingMaterialParameterOperation {
    core::MaterialParameterOperationTarget target;
    core::compiled::MaterialParameterValue source_value;
    core::compiled::MaterialParameterValue target_value;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    core::MaterialClockPolicy clock = core::MaterialClockPolicy::Gameplay;
    core::PresentationEasing easing = core::PresentationEasing::Linear;
    std::optional<core::PresentationFlowCompletion> completion;
};

struct PendingDirectTransformOperation {
    core::StageNodeOperationTarget target;
    core::StageDirectWrite write;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
    core::PresentationEasing easing = core::PresentationEasing::Linear;
    std::optional<core::PresentationFlowCompletion> completion;
    std::optional<core::ScriptInvocationHandle> script = std::nullopt;
};

struct PendingCameraSelectionOperation {
    core::StageOutputOperationTarget target;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
    core::PresentationEasing easing = core::PresentationEasing::Linear;
    std::optional<core::PresentationFlowCompletion> completion;
    std::optional<core::ScriptInvocationHandle> script = std::nullopt;
};

struct PendingStageMotionOperation {
    core::StageNodeOperationTarget target;
    core::MotionTrack track;
    core::MotionTrackRefKind track_kind = core::MotionTrackRefKind::Record;
    core::compiled::StageMotionPersistence persistence =
        core::compiled::StageMotionPersistence::Transient;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
    std::optional<core::PresentationFlowCompletion> completion;
    std::uint64_t serial = 0;
};

struct PendingCompositionInputOperation {
    core::StageNodeOperationTarget target;
    core::CompositionInputEasing inputs;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
    core::PresentationEasing easing = core::PresentationEasing::Linear;
    std::optional<core::PresentationFlowCompletion> completion;
    std::optional<core::ScriptInvocationHandle> script = std::nullopt;
};

struct PendingPlayVideoOperation {
    core::PresentationOwner owner;
    core::AssetId video;
    std::chrono::milliseconds duration{0};
    core::compiled::CinematicAudioSource audio_source =
        core::compiled::CinematicAudioSource::Embedded;
    std::optional<core::AssetId> audio_asset = std::nullopt;
    double volume = 1.0;
    bool muted = false;
    core::compiled::CinematicBackgroundAudioMix background_audio_mix =
        core::compiled::CinematicBackgroundAudioMix::Pause;
    core::CinematicPresentationOptions presentation{};
    std::optional<core::PresentationFlowCompletion> completion = std::nullopt;
    std::optional<core::ScriptInvocationHandle> script = std::nullopt;
    bool skippable = true;
    std::optional<core::PresentationOperationId> preallocated_operation = std::nullopt;
    std::shared_ptr<const PlaybackIdentity> identity = {};
    std::vector<StageMotionControl> initial_controls = {};
};

// A cut has no finite visual operation. It still needs the same admission
// transaction and source-state rollback as a finite presentation operation.
struct PendingSpatialCutOperation {
    std::optional<core::PresentationFlowCompletion> completion = std::nullopt;
};

struct PendingAudioOperation {
    struct SceneSource {
        core::FlowFrameId invocation;
        core::SceneId scene;
        core::SceneStepId event;
    };
    core::compiled::AudioAction action = core::compiled::AudioAction::Play;
    core::compiled::AudioPurpose purpose = core::compiled::AudioPurpose::SoundEffect;
    core::compiled::AudioPausePolicy pause_policy = core::compiled::AudioPausePolicy::Gameplay;
    core::PresentationOwner owner;
    std::optional<core::AssetId> asset;
    std::chrono::milliseconds fade{0};
    double gain = 1.0;
    double pan = 0.0;
    std::optional<core::AudioSpatialSource> spatial;
    std::optional<core::AudioFlowCompletion> completion;
    core::AudioOperationTarget target = core::NewAudioPlaybackTarget{};
    core::compiled::AudioCausality causality = core::compiled::AudioCausality::Causal;
    bool synchronized = false;
    core::compiled::AudioSkipBehavior skip_behavior = core::compiled::AudioSkipBehavior::Suppress;
    std::optional<SceneSource> scene_source;
    std::optional<std::uint64_t> start_ms = std::nullopt;
    std::optional<core::CharacterId> speaker = std::nullopt;
    bool speech_sync = true;
    bool duck = true;
};

using PendingPresentationOperation =
    std::variant<PendingSceneTransitionGroupOperation, PendingRoomNavigationOperation,
                 PendingBackgroundOperation, PendingActorOperation, PendingLayoutOperation,
                 PendingMaterialParameterOperation, PendingMotionOperation,
                 PendingDirectTransformOperation, PendingStageMotionOperation,
                 PendingCompositionInputOperation, PendingPlayVideoOperation,
                 PendingCameraSelectionOperation, PendingSpatialCutOperation>;

// A Stage command that a Scene Event, Dialogue cue or script wrote to the Session. The host then
// advances its flow cursor, if it has one, and publishes the change.
struct AppliedStageCommand {
    // Absent when the change is instant. The host adds the completion that it awaits.
    std::optional<std::variant<PendingDirectTransformOperation, PendingCameraSelectionOperation>>
        easing = std::nullopt;
    // False when the picture stays as it is.
    bool publishes = true;

    [[nodiscard]] PendingPresentationOperation
    operation(std::optional<core::PresentationFlowCompletion> completion,
              std::optional<core::ScriptInvocationHandle> script = std::nullopt) &&
    {
        if (!easing)
            return PendingSpatialCutOperation{};
        return std::visit(
            [&](auto& value) -> PendingPresentationOperation {
                value.completion = std::move(completion);
                value.script = std::move(script);
                return std::move(value);
            },
            *easing);
    }
};

struct DialogueInterruptAdmission {
    core::ActiveDialogueInterrupt interrupt;
    bool dismiss_source = false;
};

// Backend-neutral program executor for Scene, Dialogue, Interaction, and Room-transition frames.
// External adapters remain outside this type and communicate through typed runtime ports.
class RuntimeExecutor {
public:
    [[nodiscard]] static core::Result<std::unique_ptr<RuntimeExecutor>, core::Diagnostics> create(
        const core::CompiledProject& project, runtime::ScriptInvocationPort& scripts,
        runtime::PresentationModelPort& presentation_model,
        runtime::CapabilityGeneration generation = *runtime::CapabilityGeneration::from_number(1));
    [[nodiscard]] static core::Result<std::unique_ptr<RuntimeExecutor>, core::Diagnostics> restore(
        const core::CompiledProject& project, runtime::ScriptInvocationPort& scripts,
        runtime::PresentationModelPort& presentation_model, const core::SaveState& save,
        runtime::CapabilityGeneration generation = *runtime::CapabilityGeneration::from_number(1));
    ~RuntimeExecutor() = default;
    RuntimeExecutor(const RuntimeExecutor&) = delete;
    RuntimeExecutor& operator=(const RuntimeExecutor&) = delete;
    RuntimeExecutor(RuntimeExecutor&&) = delete;
    RuntimeExecutor& operator=(RuntimeExecutor&&) = delete;

    [[nodiscard]] core::SessionState& state() noexcept { return m_state; }
    [[nodiscard]] const core::SessionState& state() const noexcept { return m_state; }
    [[nodiscard]] RuntimeWorld& world() noexcept { return m_world; }
    [[nodiscard]] const RuntimeWorld& world() const noexcept { return m_world; }
    [[nodiscard]] core::FlowExecutor& flow() noexcept { return m_flow; }
    void bind_profile(RuntimeProfileProgression& profile) noexcept
    {
        m_primitives.bind_profile(profile);
        m_gateway.bind_profile(profile);
        m_profile = &profile;
    }
    [[nodiscard]] runtime::RuntimeCommandGateway& gateway() noexcept { return m_gateway; }
    [[nodiscard]] const runtime::RuntimeCommandGateway& gateway() const noexcept
    {
        return m_gateway;
    }
    // Projects the runtime-owned flattened Room lifecycle cursor back to the semantic Gameplay
    // Command id used by Flow Prediction metadata. Prediction never re-flattens executable Room
    // programs itself.
    [[nodiscard]] std::optional<core::InteractionInstructionId>
    room_transition_command_id(const core::RoomTransitionFrame& transition) const;
    [[nodiscard]] bool room_committed_for_prediction(const core::RoomId& room) const noexcept;
    [[nodiscard]] core::Result<bool, RuntimeExecutionError>
    evaluate(const core::Condition& condition, core::ConditionEvaluationContext context = {});
    [[nodiscard]] core::Result<RuntimeEffectOutcome, RuntimeExecutionError>
    apply(const core::Effect& effect, std::string_view chunk_name = "typed-effect");
    [[nodiscard]] core::Result<std::string, RuntimeExecutionError>
    resolve(const core::TextSource& source, std::string_view runtime_locale);
    [[nodiscard]] core::Result<runtime::ScriptTextResult, RuntimeExecutionError>
    resolve_causal_text(const core::TextSource& source, std::string_view runtime_locale,
                        core::TextMarkup markup);

    [[nodiscard]] core::Result<core::WaitEvaluation, core::Diagnostics>
    begin(const core::WaitSpec& wait);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    complete(const core::FlowFrameId& owner, const core::AnyFlowBlockerHandle& handle);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    cancel(const core::FlowFrameId& owner, const core::AnyFlowBlockerHandle& handle);
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    advance(const core::FlowFrameId& owner, const core::DurationFlowBlockerHandle& handle,
            std::chrono::milliseconds elapsed);

    [[nodiscard]] core::Result<ScriptInvocationOutcome, ScriptInvocationError>
    resume_script(const core::FlowFrameId& owner, const core::ScriptInvocationHandle& invocation);
    [[nodiscard]] core::Result<void, ScriptInvocationError>
    cancel_script(const core::FlowFrameId& owner, const core::ScriptInvocationHandle& invocation);

    [[nodiscard]] core::FlowRunOutcome run_until_blocked(std::size_t instruction_budget,
                                                         std::string_view runtime_locale = {},
                                                         bool fast_forward = false);
    void bind_scene_event_dependency_checker(
        std::function<bool(const core::FlowFrameId&, const core::SceneId&,
                           const core::SceneStepId&)>
            checker)
    {
        m_scene_event_dependency_checker = std::move(checker);
    }
    void bind_model_playback_source(
        std::function<std::shared_ptr<const core::ModelPoseInputs>(const core::StageNodeKey&)>
            source)
    {
        m_model_playback_source = std::move(source);
    }
    void bind_scene_event_operation_checkers(
        std::function<bool(const core::FlowFrameId&, const core::SceneId&,
                           const core::SceneStepId&)>
            presentation,
        std::function<bool(const core::FlowFrameId&, const core::SceneId&,
                           const core::SceneStepId&)>
            audio)
    {
        m_scene_event_presentation_operation_checker = std::move(presentation);
        m_scene_event_audio_operation_checker = std::move(audio);
    }
    [[nodiscard]] core::Result<bool, core::Diagnostics> resume_scene_semantic_wait_if_ready();
    [[nodiscard]] core::Result<void, core::Diagnostics>
    complete_stage_activity(const core::CompleteStageActivityInput& input);
    [[nodiscard]] core::Result<void, core::Diagnostics> fail_stage_activity_entry();
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    consume_layout_signal_wait(const core::LayoutSignalInput& input);
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    consume_composition_signal_wait(const core::MountedCompositionSignal& signal);
    [[nodiscard]] static core::Result<bool, core::Diagnostics>
    consume_composition_signal_wait(const core::CompiledProject& project, core::SessionState& state,
                                    const core::MountedCompositionSignal& signal);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    choose_scene_option(const core::FlowFrameId& owner, const core::InputFlowBlockerHandle& handle,
                        const core::SceneChoiceOptionId& option);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    choose_dialogue_option(const core::FlowFrameId& owner,
                           const core::InputFlowBlockerHandle& handle,
                           const core::DialogueEdgeId& edge);
    // Selection never changes state. Failure means rejected input; an empty result means that no
    // route or statement is eligible.
    [[nodiscard]] core::Result<std::optional<DialogueInterruptAdmission>, core::Diagnostics>
    select_dialogue_interrupt(const core::DialogueInterruptId& interrupt,
                              std::span<const core::InterruptPayloadInput> payload);
    [[nodiscard]] core::Result<std::optional<core::DialogueSegmentId>, core::Diagnostics>
    select_statement(core::StatementNavigationDirection direction);
    void populate_dialogue_controls(core::DialogueView& view, std::string_view runtime_locale);
    [[nodiscard]] core::Result<void, core::Diagnostics> navigate(const core::RoomExitId& exit);
    [[nodiscard]] core::Result<void, RuntimeExecutionError>
    interact(core::VerbId verb, std::vector<core::InteractionSubjectBinding> bindings);
    [[nodiscard]] core::Result<void, RuntimeExecutionError>
    interact_scripted(core::VerbId verb, std::vector<core::InteractionSubjectBinding> bindings);
    [[nodiscard]] std::optional<core::compiled::Reachability>
    exploration_reachability(const core::compiled::InteractionSubject& subject) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> start_transient(const core::SceneId& scene);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    start_transient(const core::DialogueId& dialogue);
    [[nodiscard]] core::Result<core::SceneView, core::Diagnostics> scene_view() const;
    [[nodiscard]] core::Result<core::DialogueView, core::Diagnostics>
    dialogue_view(std::string_view runtime_locale = {}) const;
    [[nodiscard]] core::Result<core::RoomView, RuntimeExecutionError>
    room_view(std::string_view runtime_locale);
    [[nodiscard]] core::Result<core::InteractionView, RuntimeExecutionError>
    interaction_view(std::string_view runtime_locale);
    [[nodiscard]] core::Result<core::InventoryView, RuntimeExecutionError>
    inventory_view(std::string_view runtime_locale);
    [[nodiscard]] core::Result<void, core::Diagnostics> present_inventory(
        const core::compiled::InventoryRef& inventory,
        std::optional<core::LayoutId> layout = std::nullopt,
        std::optional<core::TriggerContext> trigger_context = std::nullopt,
        std::optional<core::LayoutPresentationParent> presentation_parent = std::nullopt,
        bool coexist = false, bool inherit_trigger_context = true);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    present_verb_menu(const core::compiled::InteractionSubject& subject,
                      std::optional<core::TriggerContext> trigger_context = std::nullopt);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    present_contextual_layout(core::LayoutId layout,
                              std::optional<core::ScopedLayoutInstanceId> instance,
                              std::optional<core::TriggerContext> trigger_context,
                              core::LayoutPresentationParent presentation_parent);
    [[nodiscard]] core::Result<void, core::Diagnostics> dismiss_verb_menu();
    void set_trigger_context(std::optional<core::TriggerContext> context) noexcept
    {
        m_trigger_context = std::move(context);
    }
    void clear_trigger_context() noexcept { m_trigger_context.reset(); }
    void
    set_trigger_presentation_parent(std::optional<core::LayoutPresentationParent> parent) noexcept
    {
        m_trigger_presentation_parent = std::move(parent);
    }
    void clear_trigger_presentation_parent() noexcept { m_trigger_presentation_parent.reset(); }
    [[nodiscard]] core::Result<std::vector<core::VerbOfferView>, RuntimeExecutionError>
    verb_offers(const core::compiled::InteractionSubject& subject, std::string_view runtime_locale);
    [[nodiscard]] core::Result<core::CommandBuilderWatchedReferenceView, RuntimeExecutionError>
    command_builder_reference(const core::compiled::InteractionSubject& subject,
                              std::string_view runtime_locale);
    [[nodiscard]] std::vector<ResidentInteractionPredictionCandidate>
    resident_interaction_candidates(
        const core::RoomId& room,
        std::span<const core::compiled::InteractionSubject> eligible_subjects,
        std::span<const core::VerbId> candidate_verbs) const;
    [[nodiscard]] std::vector<core::InteractionProgramRef>
    resident_interaction_programs(std::span<const core::VerbId> enabled_verbs) const;
    [[nodiscard]] core::Result<core::MapView, RuntimeExecutionError>
    map_view(const core::MapId& map, std::string_view runtime_locale);
    [[nodiscard]] core::Result<void, RuntimeExecutionError>
    activate_map_connection(const core::MapId& map, const core::MapConnectionId& connection,
                            std::string_view runtime_locale = {});
    [[nodiscard]] core::Result<core::TypedRuntimeUIViewState, RuntimeExecutionError>
    runtime_ui_view(std::string_view runtime_locale);
    [[nodiscard]] core::Result<void, RuntimeExecutionError>
    refresh_room_presentation(std::string_view runtime_locale);
    // Detached static tooling supplies a synthetic visit against a freshly
    // created executor. Resolve through the same query and compose authority
    // as gameplay, without committing a visit or advancing any Flow frame.
    [[nodiscard]] core::Result<core::RoomPresentationResolution, core::Diagnostics>
    resolve_room_snapshot(const core::RoomVisitContext& visit, std::string_view runtime_locale);
    [[nodiscard]] core::Result<void, RuntimeExecutionError>
    refresh_scene_stage_presentations(std::string_view runtime_locale);
    [[nodiscard]] const core::RoomPresentationResolution* room_presentation() const noexcept
    {
        return m_room_presentation ? &*m_room_presentation : nullptr;
    }
    [[nodiscard]] const std::vector<core::SceneStageRoomPresentation>&
    scene_stage_presentations() const noexcept
    {
        return m_scene_stage_presentations;
    }
    void invalidate_room_presentation() noexcept { m_room_presentation_dirty = true; }
    [[nodiscard]] core::Diagnostics take_room_presentation_diagnostics() noexcept
    {
        auto diagnostics = std::move(m_room_lifecycle_diagnostics);
        diagnostics.insert(diagnostics.end(),
                           std::make_move_iterator(m_room_presentation_diagnostics.begin()),
                           std::make_move_iterator(m_room_presentation_diagnostics.end()));
        m_room_lifecycle_diagnostics.clear();
        m_room_presentation_diagnostics.clear();
        return diagnostics;
    }
    void set_video_duration_lookup(
        std::function<std::optional<std::uint64_t>(const core::AssetId&, std::string_view)>
            lookup) noexcept
    {
        m_video_duration_lookup = std::move(lookup);
    }
    void report_flow_diagnostic(core::Diagnostic diagnostic)
    {
        m_flow_diagnostics.push_back(std::move(diagnostic));
    }
    // Fixes what a binding means now, before any wait or audio preparation starts.
    [[nodiscard]] core::AudioSpatialSource
    resolve_audio_spatial_source(const core::PresentationOwner& owner,
                                 const core::compiled::AudioSpatialBinding& binding) const;
    [[nodiscard]] core::Diagnostics take_flow_diagnostics() noexcept
    {
        auto diagnostics = std::move(m_flow_diagnostics);
        m_flow_diagnostics.clear();
        return diagnostics;
    }
    [[nodiscard]] std::vector<PendingAudioOperation> take_pending_audio_operations() noexcept
    {
        auto pending = std::move(m_pending_audio_operations);
        m_pending_audio_operations.clear();
        return pending;
    }
    [[nodiscard]] const std::optional<PendingPresentationOperation>&
    pending_presentation_operation() const noexcept
    {
        return m_pending_presentation_operation;
    }
    [[nodiscard]] const core::SessionState* pending_presentation_source_state() const noexcept
    {
        return m_pending_presentation_source_state ? &*m_pending_presentation_source_state
                                                   : nullptr;
    }
    [[nodiscard]] const core::RoomPresentationResolution*
    pending_presentation_source_room() const noexcept
    {
        return m_pending_presentation_source_room ? &*m_pending_presentation_source_room : nullptr;
    }
    void commit_pending_presentation(bool retain_source = false) noexcept;
    void rollback_pending_presentation(bool preserve_flow_stack = false) noexcept;
    [[nodiscard]] bool room_precommit_active() const noexcept
    {
        return m_room_precommit_state.has_value();
    }
    void rollback_room_precommit() noexcept;
    [[nodiscard]] std::uint64_t presentation_rollback_serial() const noexcept
    {
        return m_presentation_rollback_serial;
    }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    fail_pending_presentation(std::string code, std::string message);

private:
    friend class RuntimeSession;

    RuntimeExecutor(const core::CompiledProject& project, ScriptInvocationPort& scripts,
                    PresentationModelPort& presentation_model, core::SessionState state,
                    CapabilityGeneration generation) noexcept;
    [[nodiscard]] core::Result<bool, ScriptInvocationError>
    evaluate_script(const core::LuaPredicate& predicate);
    [[nodiscard]] core::Result<std::string, ScriptInvocationError>
    resolve_script(const core::LuaTextExpression& expression);
    [[nodiscard]] core::Result<ScriptInvocationOutcome, ScriptInvocationError>
    invoke_script(std::string_view source, std::string_view chunk_name);
    [[nodiscard]] std::optional<core::FlowRunOutcome>
    run_dialogue_unit(std::string_view runtime_locale);
    [[nodiscard]] core::Result<core::DialogueView, core::Diagnostics>
    dialogue_view(const core::DialogueFrame& frame, std::string_view runtime_locale) const;
    [[nodiscard]] std::optional<core::FlowRunOutcome>
    run_room_unit(std::string_view runtime_locale);
    [[nodiscard]] std::optional<core::FlowRunOutcome>
    run_interaction_unit(std::string_view runtime_locale);
    [[nodiscard]] core::Result<void, RuntimeExecutionError>
    interact_in_context(core::VerbId verb, std::vector<core::InteractionSubjectBinding> bindings,
                        std::optional<core::SceneFramePosition> scene_next_position,
                        bool scripted = false);
    [[nodiscard]] bool
    interaction_subject_available(const core::compiled::InteractionSubject& subject,
                                  const core::VerbId* verb = nullptr) const;
    [[nodiscard]] bool
    interaction_subject_exists(const core::compiled::InteractionSubject& subject) const;
    [[nodiscard]] bool gameplay_command_is_immediate(const core::GameplayCommand& command) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> apply_immediate_gameplay_command(
        const core::GameplayCommand& command, core::SessionState& state, RuntimeWorld& world,
        core::FlowExecutor& flow, core::SharedPrimitiveEvaluator& primitives,
        std::span<const core::InteractionSubjectBinding> interaction_bindings,
        std::vector<core::CommandResultBinding>& command_results,
        std::span<const core::InterruptPayloadBinding> interrupt_payload = {}) const;
    [[nodiscard]] core::Result<std::size_t, core::Diagnostics> apply_immediate_gameplay_batch(
        std::span<const core::GameplayCommand> commands,
        std::span<const core::InteractionSubjectBinding> interaction_bindings,
        std::vector<core::CommandResultBinding>& command_results);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    call_navigation_command(const core::NavigateExitCommand& command,
                            core::FlowFramePosition caller_next_position);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    call_change_room_command(const core::ChangeRoomCommand& command,
                             core::ConditionEvaluationContext context,
                             core::FlowFramePosition caller_next_position);
    [[nodiscard]] core::Result<std::optional<core::PresentationFlowCompletion>, core::Diagnostics>
    advance_scene_for_presentation(const core::SceneId& scene, const core::SceneStepId& step,
                                   std::optional<core::SceneStepId> next,
                                   const core::PresentationInstructionWait& wait);
    // `invocation` owns the running Scene or Dialogue. A failure leaves the Session unchanged.
    [[nodiscard]] core::Result<AppliedStageCommand, core::Diagnostics>
    apply_stage_command(const core::PresentationOwner& invocation,
                        const core::compiled::StageTransformCommand& command, bool fast_forward);
    [[nodiscard]] core::Result<AppliedStageCommand, core::Diagnostics>
    apply_stage_command(const core::PresentationOwner& invocation,
                        const core::compiled::StageCameraCommand& command, bool fast_forward);
    // The same changes on a resolved target.
    [[nodiscard]] core::Result<AppliedStageCommand, core::Diagnostics>
    apply_stage_transform(const core::StageNodeKey& key,
                          const core::StageTransformChange& requested,
                          const StageChangeTiming& timing, bool fast_forward);
    [[nodiscard]] core::Result<AppliedStageCommand, core::Diagnostics>
    apply_stage_camera(const StageCameraChange& change, const StageChangeTiming& timing,
                       bool fast_forward);
    [[nodiscard]] bool has_current_room_context() const noexcept;
    void stage_pending_presentation(PendingPresentationOperation operation,
                                    core::SessionState source_state,
                                    std::optional<core::RoomPresentationResolution> source_room);

    const core::CompiledProject& m_project;
    core::SessionState m_state;
    RuntimeWorld m_world;
    core::FlowExecutor m_flow;
    core::SharedPrimitiveEvaluator m_primitives;
    RuntimeProfileProgression* m_profile = nullptr;
    RuntimeCommandGateway m_gateway;
    ScriptInvocationPort& m_scripts;
    PresentationModelPort& m_presentation_model;
    RuntimeCapabilitySet m_gameplay_capabilities;
    RuntimeCapabilitySet m_expression_capabilities;
    RuntimeCapabilitySet m_room_lifecycle_capabilities;
    std::function<std::shared_ptr<const core::ModelPoseInputs>(const core::StageNodeKey&)>
        m_model_playback_source;
    std::function<bool(const core::FlowFrameId&, const core::SceneId&, const core::SceneStepId&)>
        m_scene_event_dependency_checker;
    std::function<bool(const core::FlowFrameId&, const core::SceneId&, const core::SceneStepId&)>
        m_scene_event_presentation_operation_checker;
    std::function<bool(const core::FlowFrameId&, const core::SceneId&, const core::SceneStepId&)>
        m_scene_event_audio_operation_checker;
    std::function<std::optional<std::uint64_t>(const core::AssetId&, std::string_view)>
        m_video_duration_lookup;
    std::optional<core::RoomPresentationResolution> m_room_presentation;
    std::optional<core::SessionState> m_room_precommit_state;
    std::uint64_t m_presentation_rollback_serial = 0;
    bool m_controller_room_precommit = false;
    std::vector<core::SceneStageRoomPresentation> m_scene_stage_presentations;
    core::Diagnostics m_room_lifecycle_diagnostics;
    core::Diagnostics m_room_presentation_diagnostics;
    core::Diagnostics m_flow_diagnostics;
    std::string m_room_presentation_locale;
    bool m_room_presentation_dirty = true;
    std::optional<std::pair<core::FlowFrameId, core::SceneStepId>> m_playback_publication_retry;
    std::optional<PendingPresentationOperation> m_pending_presentation_operation;
    std::optional<core::SessionState> m_pending_presentation_source_state;
    std::optional<core::RoomPresentationResolution> m_pending_presentation_source_room;
    std::vector<PendingAudioOperation> m_pending_audio_operations;
    std::optional<core::TriggerContext> m_trigger_context;
    std::optional<core::LayoutPresentationParent> m_trigger_presentation_parent;
    std::string m_pending_presentation_source_locale;
    bool m_pending_presentation_source_dirty = true;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNTIME_EXECUTOR_HPP
