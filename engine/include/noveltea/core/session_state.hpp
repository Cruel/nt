#pragma once
#ifndef NOVELTEA_CORE_SESSION_STATE_HPP
#define NOVELTEA_CORE_SESSION_STATE_HPP

#include "noveltea/core/audio_spatial_source.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/flow_handles.hpp"
#include "noveltea/core/inherited_stage_camera.hpp"
#include "noveltea/core/model_playback.hpp"
#include "noveltea/core/property.hpp"
#include "noveltea/core/presentation_operation_contracts.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/core/runtime_instance.hpp"
#include "noveltea/core/stage_feature_state.hpp"
#include "noveltea/core/stage_node_key.hpp"

#include <cstddef>
#include <chrono>
#include <compare>
#include <cstdint>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <variant>
#include <vector>

namespace noveltea::runtime {
class RuntimeExecutor;
class RuntimeSession;
class RuntimeWorld;
} // namespace noveltea::runtime

namespace noveltea::core {

struct Stage;

struct SaveState;
class LogicalTimerId {
public:
    LogicalTimerId() = delete;
    [[nodiscard]] std::uint64_t number() const noexcept { return m_value; }
    auto operator<=>(const LogicalTimerId&) const = default;

private:
    friend class SessionState;
    friend class FlowExecutor;
    explicit LogicalTimerId(std::uint64_t value) noexcept : m_value(value) {}
    std::uint64_t m_value;
};

struct LogicalTimer {
    LogicalTimerId id;
    std::chrono::milliseconds remaining;
    std::optional<std::chrono::milliseconds> repeat_interval;
};

struct LogicalTimerCompletion {
    LogicalTimerId id;
    std::uint64_t occurrences;
};

struct FlowExecutionContext {
    RuntimeMode mode;
    FlowStack flow_stack;
    std::optional<FlowBlocker> blocker;
    std::optional<Diagnostics> execution_fault;
    bool running = false;
    bool detached = false;
};

struct DetachedFlowExecution {
    compiled::DetachedSceneOwner owner = compiled::DetachedSceneOwner::Flow;
    std::optional<FlowFrameId> flow_owner;
    std::uint64_t room_entry_sequence = 0;
    FlowExecutionContext context;
};

struct ExecutionProvenance {
    FlowFrameId frame;
    std::optional<FlowFrameId> parent;
    FlowFrameId root;
    ExecutionRelationship relationship = ExecutionRelationship::Root;
    std::optional<FlowFrameId> source;
    ExecutionState state = ExecutionState::Running;
    auto operator<=>(const ExecutionProvenance&) const = default;
};

struct MountedStage;
struct StageSnapshot;

namespace session_state_detail {

class FlowState {
protected:
    FlowState(RuntimeMode mode, FlowStack flow_stack, std::uint64_t next_frame_id);

    RuntimeMode m_mode;
    FlowStack m_flow_stack;
    std::optional<FlowBlocker> m_blocker;
    std::optional<Diagnostics> m_execution_fault;
    std::uint64_t m_next_frame_id;
    std::uint64_t m_next_blocker_handle = 1;
    bool m_flow_running = false;
    bool m_detached_flow_active = false;
    std::vector<DetachedFlowExecution> m_detached_flow_executions;
    // While the FlowExecutor temporarily installs a detached stack, retain only
    // the foreground owner identities needed by Audio Filter arbitration.
    std::vector<PresentationOwner> m_audio_filter_foreground_owners;
    std::vector<ExecutionProvenance> m_execution_provenance;
    bool m_game_completed = false;
};

class GameplayState {
protected:
    GameplayState(std::vector<RuntimeRoomConfiguration> rooms,
                  std::vector<RuntimeCharacterConfiguration> character_configurations,
                  std::vector<RuntimeInteractableConfiguration> interactable_configurations,
                  std::vector<CharacterWorldState> characters,
                  std::vector<InteractableState> interactables);

    std::vector<PropertyOverride> m_property_overrides;
    std::vector<RuntimeRoomConfiguration> m_runtime_rooms;
    std::vector<RuntimeCharacterConfiguration> m_runtime_characters;
    std::vector<RuntimeInteractableConfiguration> m_runtime_interactables;
    std::uint64_t m_next_runtime_instance_id = 1;
    std::vector<CharacterWorldState> m_character_world;
    std::vector<InteractableState> m_interactables;
    std::optional<RoomVisitContext> m_room_visit;
    std::optional<RoomVisitInstanceId> m_room_visit_instance;
    std::uint64_t m_room_entry_sequence = 0;
    bool m_gameplay_paused = false;
};

class PresentationState {
protected:
    PresentationState(PresentationSessionId presentation_session,
                      ShellPresentationScopeId shell_presentation_scope);

    PresentationSessionId m_presentation_session;
    ShellPresentationScopeId m_shell_presentation_scope;
    StageDesiredState m_stage_desired;
    StageLightState m_stage_lights;
    StageParameterState m_stage_parameters;
    StageAudioState m_stage_audio;
    StageParticleEmittingState m_stage_particle_emitting;
    StageAudioTriggers m_stage_audio_triggers;
    // Disposable: groups a running finite operation may blur. Never saved.
    std::set<StageNodeKey> m_stage_blur_reservations;
    std::set<StageId> m_continuous_stages;
    InheritedStageCameraState m_inherited_stage_cameras;
    StageCameraSelections m_stage_cameras;
    StageCameraLensState m_stage_camera_lenses;
    std::optional<RoomVisitInstanceId> m_continuous_reset;
    StageFeatureState m_stage_features;
    StageMotionState m_stage_motion;
    ControlledStagePlaybackState m_controlled_playback;
    std::vector<ActiveCinematic> m_cinematics;
    ModelMotionPhaseState m_model_motion_phases;
    ModelPlaybackState m_model_playback;
    CompositionDesiredInputs m_stage_composition_inputs;
    StageCompositionInputWrites m_stage_composition_input_writes;
    StageNodeChannelWrites m_stage_channel_writes;
    std::vector<DesiredMotionSelection> m_motion_selections;
    std::vector<DesiredMaterialSelection> m_material_selections;
    std::vector<DesiredMaterialParameter> m_material_parameters;
    std::vector<DesiredPostprocessEffect> m_postprocess_effects;
    std::vector<DesiredMountedLayout> m_mounted_layouts;
    std::vector<DesiredMountedStage> m_desired_mounted_stages;
    std::vector<LayoutStateSlot> m_layout_state_slots;
    std::uint64_t m_next_layout_mount_occurrence = 1;
    std::vector<DesiredAudioInstance> m_desired_audio;
    std::vector<DesiredAudioFilter> m_desired_audio_filters;
    std::vector<AudioFilterTransitionHint> m_audio_filter_transitions;
    std::optional<PresentedTextState> m_presented_text;
    std::optional<ActiveChoiceState> m_active_choice;
};

class HistoryState {
protected:
    std::unordered_map<RoomId, std::uint64_t> m_room_visits;
    std::vector<std::pair<DialogueLineHistoryKey, std::uint64_t>> m_dialogue_line_history;
    std::vector<std::pair<DialogueChoiceHistoryKey, std::uint64_t>> m_dialogue_choice_history;
    std::vector<TextLogEntry> m_text_log;
    std::uint64_t m_next_text_log_occurrence_id = 1;
};

class TimeState {
protected:
    std::chrono::milliseconds m_play_time{0};
    std::uint64_t m_random_state = 0x4e6f76656c546561ULL;
    std::vector<LogicalTimer> m_logical_timers;
    std::vector<LogicalTimerCompletion> m_pending_timer_completions;
    std::uint64_t m_next_logical_timer_id = 1;
};

} // namespace session_state_detail

// SessionState remains the singular public runtime-state authority. Its private value-owned base
// families organize mutation by responsibility without exposing independently orchestrated state.
class SessionState : private session_state_detail::FlowState,
                     private session_state_detail::GameplayState,
                     private session_state_detail::PresentationState,
                     private session_state_detail::HistoryState,
                     private session_state_detail::TimeState {
public:
    SessionState() = delete;
    ~SessionState();
    SessionState(const SessionState&);
    SessionState& operator=(const SessionState&);
    SessionState(SessionState&&) noexcept;
    SessionState& operator=(SessionState&&) noexcept;

    [[nodiscard]] static Result<SessionState, Diagnostics> create(const CompiledProject& project);

    [[nodiscard]] const RuntimeMode& mode() const noexcept { return m_mode; }
    [[nodiscard]] bool game_completed() const noexcept { return m_game_completed; }
    [[nodiscard]] const FlowStack& flow_stack() const noexcept { return m_flow_stack; }
    [[nodiscard]] const std::optional<FlowBlocker>& blocker() const noexcept { return m_blocker; }
    [[nodiscard]] const std::vector<DetachedFlowExecution>&
    detached_flow_executions() const noexcept
    {
        return m_detached_flow_executions;
    }
    [[nodiscard]] const std::vector<ExecutionProvenance>& execution_provenance() const noexcept
    {
        return m_execution_provenance;
    }
    [[nodiscard]] const std::optional<Diagnostics>& execution_fault() const noexcept
    {
        return m_execution_fault;
    }
    [[nodiscard]] std::chrono::milliseconds play_time() const noexcept { return m_play_time; }
    [[nodiscard]] std::uint64_t random_state() const noexcept { return m_random_state; }
    void seed_random(std::uint64_t seed) noexcept { m_random_state = seed; }
    [[nodiscard]] std::uint64_t next_random_u64() noexcept;
    [[nodiscard]] double next_random_unit() noexcept;
    [[nodiscard]] Result<std::int64_t, Diagnostics> next_random_integer(std::int64_t minimum,
                                                                        std::int64_t maximum);
    [[nodiscard]] bool gameplay_paused() const noexcept { return m_gameplay_paused; }
    void set_gameplay_paused(bool paused) noexcept { m_gameplay_paused = paused; }
    [[nodiscard]] Result<void, Diagnostics> advance_time(std::chrono::milliseconds elapsed);
    [[nodiscard]] Result<LogicalTimerId, Diagnostics>
    start_logical_timer(std::chrono::milliseconds initial_duration,
                        std::optional<std::chrono::milliseconds> repeat_interval = std::nullopt);
    [[nodiscard]] bool cancel_logical_timer(const LogicalTimerId& id) noexcept;
    [[nodiscard]] const std::vector<LogicalTimer>& logical_timers() const noexcept
    {
        return m_logical_timers;
    }
    [[nodiscard]] const std::vector<LogicalTimerCompletion>&
    pending_timer_completions() const noexcept
    {
        return m_pending_timer_completions;
    }
    [[nodiscard]] std::vector<LogicalTimerCompletion> take_timer_completions() noexcept;

    [[nodiscard]] const RuntimeValue* property_override(const PropertyTargetRef& target,
                                                        const PropertyId& property) const noexcept;
    [[nodiscard]] std::size_t property_override_count() const noexcept
    {
        return m_property_overrides.size();
    }

    [[nodiscard]] PresentationSessionId presentation_session_id() const noexcept
    {
        return m_presentation_session;
    }
    [[nodiscard]] SessionPresentationOwner session_presentation_owner() const noexcept
    {
        return SessionPresentationOwner{m_presentation_session};
    }
    [[nodiscard]] ShellPresentationOwner shell_presentation_owner() const noexcept
    {
        return ShellPresentationOwner{m_shell_presentation_scope};
    }
    [[nodiscard]] std::optional<CurrentRoomPresentationOwner>
    current_room_presentation_owner() const noexcept;
    [[nodiscard]] std::optional<RoomVisitInstanceId> continuous_stage_reset() const noexcept
    {
        return m_continuous_reset;
    }
    [[nodiscard]] bool presentation_owner_is_active(const PresentationOwner& owner) const noexcept;
    [[nodiscard]] Result<void, Diagnostics>
    validate_presentation_owner(const PresentationOwner& owner) const;
    [[nodiscard]] Result<void, Diagnostics>
    validate_presentation_owner(const CompiledProject& project,
                                const PresentationOwner& owner) const;
    void remove_presentation_owned_by(const PresentationOwner& owner) noexcept;
    void remove_scene_presentation(const FlowFrame& frame) noexcept;

    [[nodiscard]] auto background_overrides() const noexcept
    {
        return stage_features<DesiredBackgroundOverride>(m_stage_features);
    }
    [[nodiscard]] Result<void, Diagnostics>
    upsert_background_override(const CompiledProject& project, DesiredBackgroundOverride value);
    [[nodiscard]] Result<void, Diagnostics>
    remove_background_override(const PresentationOwner& owner);
    [[nodiscard]] auto camera_views() const noexcept
    {
        return stage_features<DesiredCameraView>(m_stage_features);
    }
    [[nodiscard]] const DesiredCameraView*
    camera_view(const PresentationOwner& owner) const noexcept;
    [[nodiscard]] Result<void, Diagnostics> set_camera_view(const CompiledProject& project,
                                                            DesiredCameraView value);
    [[nodiscard]] Result<void, Diagnostics> remove_camera_view(const PresentationOwner& owner);
    [[nodiscard]] Result<void, Diagnostics>
    set_background(const CompiledProject& project, PresentationOwner owner,
                   compiled::BackgroundPresentation background);
    [[nodiscard]] Result<void, Diagnostics>
    set_background(const CompiledProject& project, compiled::BackgroundPresentation background)
    {
        return set_background(project, session_presentation_owner(), std::move(background));
    }

    [[nodiscard]] auto actors() const noexcept
    {
        return stage_features<DesiredActorPresentation>(m_stage_features);
    }
    [[nodiscard]] const DesiredActorPresentation*
    actor(const ActorPresentationKey& key, const PresentationOwner& owner) const noexcept;
    [[nodiscard]] Result<void, Diagnostics> set_actor(const CompiledProject& project,
                                                      DesiredActorPresentation actor);
    [[nodiscard]] Result<void, Diagnostics> remove_actor(const CompiledProject& project,
                                                         const ActorPresentationKey& key,
                                                         const PresentationOwner& owner);
    [[nodiscard]] Result<void, Diagnostics>
    set_actor_presentation_complete(const CompiledProject& project, const ActorPresentationKey& key,
                                    const PresentationOwner& owner, bool complete);
    [[nodiscard]] Result<void, Diagnostics> set_actor_speaking(const CompiledProject& project,
                                                               const ActorPresentationKey& key,
                                                               const PresentationOwner& owner,
                                                               bool speaking);
    [[nodiscard]] auto presentation_props() const noexcept
    {
        return stage_features<DesiredPresentationProp>(m_stage_features);
    }
    [[nodiscard]] Result<void, Diagnostics> upsert_presentation_prop(const CompiledProject& project,
                                                                     DesiredPresentationProp value);
    [[nodiscard]] Result<void, Diagnostics>
    remove_presentation_prop(const PresentationPropInstanceId& instance,
                             const PresentationOwner& owner);
    [[nodiscard]] auto presentation_environments() const noexcept
    {
        return stage_features<DesiredPresentationEnvironment>(m_stage_features);
    }
    [[nodiscard]] const StageFeatureState& stage_feature_state() const noexcept
    {
        return m_stage_features;
    }
    [[nodiscard]] Result<void, Diagnostics>
    upsert_presentation_environment(const CompiledProject& project,
                                    DesiredPresentationEnvironment value);
    [[nodiscard]] Result<void, Diagnostics>
    remove_presentation_environment(const PresentationEnvironmentInstanceId& instance,
                                    const PresentationOwner& owner);
    [[nodiscard]] Result<void, Diagnostics>
    remove_presentation_environments(const PresentationEnvironmentStopKey& stop_key,
                                     const PresentationOwner& owner);
    [[nodiscard]] const std::vector<DesiredMotionSelection>& motion_selections() const noexcept
    {
        return m_motion_selections;
    }
    [[nodiscard]] const DesiredMotionSelection*
    motion_selection(const MotionSelectionTarget& target,
                     const PresentationOwner& owner) const noexcept;
    [[nodiscard]] Result<void, Diagnostics> upsert_motion_selection(const CompiledProject& project,
                                                                    DesiredMotionSelection value);
    [[nodiscard]] Result<void, Diagnostics>
    remove_motion_selection(const MotionSelectionTarget& target, const PresentationOwner& owner);

    [[nodiscard]] const std::vector<DesiredMaterialSelection>& material_selections() const noexcept
    {
        return m_material_selections;
    }
    [[nodiscard]] const DesiredMaterialSelection*
    material_selection(const MaterialSelectionTarget& target,
                       const PresentationOwner& owner) const noexcept;
    [[nodiscard]] Result<void, Diagnostics>
    upsert_material_selection(const CompiledProject& project, DesiredMaterialSelection value);
    [[nodiscard]] Result<void, Diagnostics>
    remove_material_selection(const MaterialSelectionTarget& target,
                              const PresentationOwner& owner);
    [[nodiscard]] const std::vector<DesiredMaterialParameter>& material_parameters() const noexcept
    {
        return m_material_parameters;
    }
    [[nodiscard]] const StageDesiredState& stage_desired_state() const noexcept
    {
        return m_stage_desired;
    }
    [[nodiscard]] const InheritedStageCameraState& inherited_stage_cameras() const noexcept
    {
        return m_inherited_stage_cameras;
    }
    [[nodiscard]] const StageCameraSelections& stage_cameras() const noexcept
    {
        return m_stage_cameras;
    }
    // The winning Camera Selection of one output, or null when the resolved mount decides. A
    // Dialogue suspended by a Handoff keeps its layer but does not take part.
    [[nodiscard]] const StageNodeAddress* selected_stage_camera(const StageMountKey& mount,
                                                                const StageOutputKey& output) const;
    // Selects a public Camera for one output of a live mount, or clears the owner's layer without
    // one. Without a selector the output is the first authored viewport. Returns whether the
    // winning selection changed. A failure changes nothing.
    [[nodiscard]] Result<bool, Diagnostics>
    set_stage_camera(const CompiledProject& project, const PresentationOwner& selection_owner,
                     const StageMountKey& mount, const std::optional<StageOutputId>& output,
                     std::optional<StageNodeAddress> camera);
    // Zero unless `key` is a baseline Camera with an unconsumed offset.
    [[nodiscard]] Vec3 inherited_camera_offset(const StageNodeKey& key) const;
    // Stores the baselines of an accepted Stage publication. Returns whether a Save File changes.
    bool adopt_inherited_stage_cameras(const StageSnapshot& published);
    // Supplies the outgoing baseline when the source of a first operation was never published.
    void seed_outgoing_inherited_camera(const MountedStage& source);
    [[nodiscard]] const ControlledStagePlaybackState& controlled_playback() const noexcept
    {
        return m_controlled_playback;
    }
    [[nodiscard]] const std::vector<ActiveCinematic>& cinematics() const noexcept
    {
        return m_cinematics;
    }
    void control_stage_playback(const StageNodeKey& key, const StageMotionPosition& position)
    {
        m_controlled_playback.insert_or_assign(key, position.snapshot());
    }
    [[nodiscard]] const StageMotionState& stage_motion_state() const noexcept
    {
        return m_stage_motion;
    }
    [[nodiscard]] const StageParameterState& stage_parameter_state() const noexcept
    {
        return m_stage_parameters;
    }
    // Merges a sparse patch. An empty patch clears every override of the Node.
    [[nodiscard]] Result<void, Diagnostics>
    set_stage_node_parameters(const CompiledProject& project, StageNodeKey key,
                              const StageParameterOverride& patch);
    [[nodiscard]] const StageAudioState& stage_audio_state() const noexcept
    {
        return m_stage_audio;
    }
    [[nodiscard]] const StageAudioTriggers& stage_audio_triggers() const noexcept
    {
        return m_stage_audio_triggers;
    }
    [[nodiscard]] Result<void, Diagnostics> set_stage_node_audio(const CompiledProject& project,
                                                                 StageNodeKey key,
                                                                 const StageAudioWrite& write);
    [[nodiscard]] const StageCameraLensState& stage_camera_lens_state() const noexcept
    {
        return m_stage_camera_lenses;
    }
    // Sets or clears the lens override of a Camera Node. It takes no channel over.
    [[nodiscard]] Result<void, Diagnostics> set_stage_camera_lens(const CompiledProject& project,
                                                                  StageNodeKey key,
                                                                  std::optional<CameraLens> lens);
    [[nodiscard]] const StageParticleEmittingState& stage_particle_emitting_state() const noexcept
    {
        return m_stage_particle_emitting;
    }
    [[nodiscard]] Result<void, Diagnostics>
    set_stage_node_particle_emitting(const CompiledProject& project, StageNodeKey key,
                                     std::optional<bool> emitting);
    [[nodiscard]] Result<void, Diagnostics> validate_particle_burst(const CompiledProject& project,
                                                                    const StageNodeKey& key,
                                                                    std::uint32_t count) const;
    [[nodiscard]] const std::set<StageNodeKey>& stage_blur_reservations() const noexcept
    {
        return m_stage_blur_reservations;
    }
    void reserve_stage_blur(StageNodeKey key) { m_stage_blur_reservations.insert(std::move(key)); }
    void release_stage_blur_reservations() noexcept { m_stage_blur_reservations.clear(); }
    [[nodiscard]] const StageLightState& stage_light_state() const noexcept
    {
        return m_stage_lights;
    }
    [[nodiscard]] Result<void, Diagnostics>
    set_stage_node_light(const CompiledProject& project, StageNodeKey key, LightOverride patch);
    [[nodiscard]] Result<void, Diagnostics> set_stage_node_light(const CompiledProject& project,
                                                                 StageNodeKey key,
                                                                 LightOverride patch,
                                                                 LightOverridePolicy policy);
    [[nodiscard]] const ModelPlaybackState& model_playback_state() const noexcept
    {
        return m_model_playback;
    }
    [[nodiscard]] const ModelMotionPhaseState& model_motion_phases() const noexcept
    {
        return m_model_motion_phases;
    }
    bool advance_model_motion_phases(std::chrono::microseconds elapsed);
    // Null erases the record; stopped entries retain their identity sequence.
    // Catalog validation happens against the mounted Model.
    [[nodiscard]] Result<void, Diagnostics> set_model_playback(const CompiledProject& project,
                                                               StageNodeKey key,
                                                               std::optional<ModelPlayback> value);
    // Returns true when any durable clip time changed. Gameplay and ambient deltas are seconds.
    bool advance_model_playback(double gameplay_seconds, double ambient_seconds);
    // Semantic Skip: snaps finite once clips to their terminal pose without touching loops.
    bool skip_model_playback();
    [[nodiscard]] const CompositionDesiredInputs& stage_composition_inputs() const noexcept
    {
        return m_stage_composition_inputs;
    }
    [[nodiscard]] Result<void, Diagnostics>
    set_stage_composition_inputs(const CompiledProject& project, StageNodeKey key,
                                 CompositionInputs inputs);
    [[nodiscard]] const StageNodeChannelWrites& stage_channel_writes() const noexcept
    {
        return m_stage_channel_writes;
    }
    // Returns the serial of this write.
    std::uint64_t
    mark_stage_channel_writes(const std::map<StageNodeKey, std::set<StageNodeChannel>>& channels,
                              StageChannelWriter writer);
    // An instant or eased direct change: replaces the whole override and takes over the channels
    // that it sets or clears.
    [[nodiscard]] Result<StageDirectWrite, Diagnostics>
    write_stage_node_transform(const CompiledProject& project, const StageNodeKey& key,
                               const TransformOverride& value);
    // Changes and takes over only the channels that the change names, on a public Node of a live
    // mount, including the lens of a Camera. A named position consumes the inherited Camera offset.
    // A failure changes nothing.
    [[nodiscard]] Result<StageDirectWrite, Diagnostics>
    change_stage_node_transform(const CompiledProject& project, const StageNodeKey& key,
                                const StageTransformChange& change);
    [[nodiscard]] const StageCompositionInputWrites& stage_composition_input_writes() const noexcept
    {
        return m_stage_composition_input_writes;
    }
    // Takes the named inputs over from any easing and returns the serial of this change. `all` also
    // takes over every input changed before.
    std::uint64_t mark_stage_composition_input_writes(const StageNodeKey& key,
                                                      const std::set<std::string>& names,
                                                      bool all = false);
    // Replaces the whole override. Setting or clearing a position, or resetting the override,
    // consumes an inherited Camera offset. A caller that merges other channels into an existing
    // override passes `keep_inherited_offset`.
    [[nodiscard]] Result<void, Diagnostics>
    set_stage_node_transform(const CompiledProject& project, StageNodeKey key,
                             TransformOverride value, bool keep_inherited_offset = false);
    // Without a value this clears the override. Without an entry it applies to every entry, which
    // only clearing and disabling can do.
    [[nodiscard]] Result<void, Diagnostics>
    set_stage_node_motion(const CompiledProject& project, StageNodeKey key,
                          std::optional<AmbientMotionEntryId> entry,
                          std::optional<DesiredStageNodeMotion> value);
    [[nodiscard]] const DesiredMaterialParameter*
    material_parameter(const MaterialParameterTarget& occurrence, const PresentationOwner& owner,
                       const MaterialId& material, std::string_view parameter) const noexcept;
    [[nodiscard]] Result<void, Diagnostics>
    upsert_material_parameter(const CompiledProject& project, DesiredMaterialParameter value);
    [[nodiscard]] Result<void, Diagnostics>
    remove_material_parameter(const MaterialParameterTarget& occurrence,
                              const PresentationOwner& owner, const MaterialId& material,
                              std::string_view parameter);
    [[nodiscard]] const std::vector<DesiredPostprocessEffect>& postprocess_effects() const noexcept
    {
        return m_postprocess_effects;
    }
    [[nodiscard]] const DesiredPostprocessEffect*
    postprocess_effect(const PostprocessEffectInstanceId& instance,
                       const PresentationOwner& owner) const noexcept;
    [[nodiscard]] Result<void, Diagnostics>
    upsert_postprocess_effect(const CompiledProject& project, DesiredPostprocessEffect value);
    [[nodiscard]] Result<void, Diagnostics>
    remove_postprocess_effect(const PostprocessEffectInstanceId& instance,
                              const PresentationOwner& owner);

    [[nodiscard]] const std::vector<RuntimeRoomConfiguration>& runtime_rooms() const noexcept
    {
        return m_runtime_rooms;
    }
    [[nodiscard]] const std::vector<RuntimeCharacterConfiguration>&
    runtime_characters() const noexcept
    {
        return m_runtime_characters;
    }
    [[nodiscard]] const std::vector<RuntimeInteractableConfiguration>&
    runtime_interactables() const noexcept
    {
        return m_runtime_interactables;
    }
    [[nodiscard]] std::uint64_t next_runtime_instance_id() const noexcept
    {
        return m_next_runtime_instance_id;
    }
    [[nodiscard]] const std::vector<InteractableState>& interactables() const noexcept
    {
        return m_interactables;
    }
    [[nodiscard]] const InteractableState*
    interactable(const InteractableInstanceId& id) const noexcept;
    [[nodiscard]] const std::vector<CharacterWorldState>& character_world() const noexcept
    {
        return m_character_world;
    }
    [[nodiscard]] const CharacterWorldState* character_world(const CharacterId& id) const noexcept;
    [[nodiscard]] std::optional<RoomId> effective_room(const CompiledProject& project,
                                                       const CharacterId& id) const noexcept;
    [[nodiscard]] std::optional<RoomId>
    effective_room(const CompiledProject& project, const InteractableInstanceId& id) const noexcept;
    [[nodiscard]] std::vector<InteractableInstanceId>
    inventory_members(const compiled::InventoryRef& inventory) const;
    [[nodiscard]] Result<void, Diagnostics> move_character(const CompiledProject& project,
                                                           const CharacterId& id,
                                                           CharacterWorldLocation location);
    [[nodiscard]] Result<void, Diagnostics>
    set_character_enabled(const CompiledProject& project, const CharacterId& id, bool enabled);
    [[nodiscard]] Result<void, Diagnostics>
    set_character_visible(const CompiledProject& project, const CharacterId& id, bool visible);
    [[nodiscard]] const std::optional<RoomVisitContext>& room_visit() const noexcept
    {
        return m_room_visit;
    }
    [[nodiscard]] std::uint64_t room_entry_sequence() const noexcept
    {
        return m_room_entry_sequence;
    }
    [[nodiscard]] Result<void, Diagnostics>
    move_interactable(const CompiledProject& project, const InteractableInstanceId& id,
                      compiled::InteractableLocation location);
    [[nodiscard]] Result<void, Diagnostics>
    set_interactable_enabled(const CompiledProject& project, const InteractableInstanceId& id,
                             bool enabled);
    [[nodiscard]] Result<void, Diagnostics>
    set_interactable_visible(const CompiledProject& project, const InteractableInstanceId& id,
                             bool visible);

    [[nodiscard]] std::uint64_t room_visits(const RoomId& room) const noexcept;
    [[nodiscard]] Result<void, Diagnostics> record_room_visit(const CompiledProject& project,
                                                              const RoomId& room);
    [[nodiscard]] Result<void, Diagnostics>
    commit_room_entry(const CompiledProject& project, const RoomId& room,
                      std::optional<compiled::RoomExitRef> entry_exit = std::nullopt,
                      bool reset_continuous = false);
    [[nodiscard]] Result<void, Diagnostics>
    commit_room_navigation(const CompiledProject& project, const RoomPresentationResolution& target,
                           bool reset_continuous = false);
    [[nodiscard]] std::uint64_t
    dialogue_line_visits(const DialogueLineHistoryKey& key) const noexcept;
    [[nodiscard]] std::uint64_t
    dialogue_choice_visits(const DialogueChoiceHistoryKey& key) const noexcept;
    [[nodiscard]] Result<void, Diagnostics> record_dialogue_line(const CompiledProject& project,
                                                                 const DialogueLineHistoryKey& key);
    [[nodiscard]] Result<void, Diagnostics>
    record_dialogue_choice(const CompiledProject& project, const DialogueChoiceHistoryKey& key);

    [[nodiscard]] const std::vector<TextLogEntry>& text_log() const noexcept { return m_text_log; }
    [[nodiscard]] Result<void, Diagnostics> append_text_log(const CompiledProject& project,
                                                            TextLogEntry entry);
    void clear_text_log() noexcept { m_text_log.clear(); }
    [[nodiscard]] std::uint64_t next_text_log_occurrence_id() const noexcept
    {
        return m_next_text_log_occurrence_id;
    }
    void reserve_text_log_occurrence_ids(std::uint64_t next) noexcept
    {
        if (next > m_next_text_log_occurrence_id)
            m_next_text_log_occurrence_id = next;
    }

    [[nodiscard]] const std::vector<DesiredMountedStage>& desired_mounted_stages() const noexcept
    {
        return m_desired_mounted_stages;
    }
    [[nodiscard]] Result<void, Diagnostics> upsert_mounted_stage(const CompiledProject& project,
                                                                 DesiredMountedStage mount);
    [[nodiscard]] Result<void, Diagnostics> remove_mounted_stage(const StageMountKey& key);
    [[nodiscard]] const DesiredMountedStage* mounted_stage(const StageMountKey& key) const;

    [[nodiscard]] const std::vector<DesiredMountedLayout>& mounted_layouts() const noexcept
    {
        return m_mounted_layouts;
    }
    [[nodiscard]] Result<std::optional<LayoutId>, Diagnostics>
    layout(compiled::LayoutSlot slot) const;
    [[nodiscard]] Result<void, Diagnostics> upsert_mounted_layout(const CompiledProject& project,
                                                                  DesiredMountedLayout layout);
    [[nodiscard]] Result<std::vector<LayoutResolvedInput>, Diagnostics>
    resolve_layout_inputs(const CompiledProject& project, const DesiredMountedLayout& layout) const;
    [[nodiscard]] Result<void, Diagnostics>
    validate_layout_signal(const CompiledProject& project, const PresentationOwner& owner,
                           const MountedLayoutPresentationKey& key,
                           LayoutMountOccurrenceId occurrence, const LayoutSignalId& signal,
                           const std::vector<LayoutSignalFieldValue>& fields) const;
    [[nodiscard]] const std::vector<LayoutStateSlot>& layout_state_slots() const noexcept
    {
        return m_layout_state_slots;
    }
    [[nodiscard]] Result<std::optional<PersistableValue>, Diagnostics>
    layout_state(const CompiledProject& project, const PresentationOwner& owner,
                 const MountedLayoutPresentationKey& key, LayoutMountOccurrenceId occurrence,
                 LayoutStateScope scope) const;
    [[nodiscard]] Result<void, Diagnostics>
    commit_layout_state(const CompiledProject& project, const PresentationOwner& owner,
                        const MountedLayoutPresentationKey& key, LayoutMountOccurrenceId occurrence,
                        LayoutStateScope scope, PersistableValue value);
    [[nodiscard]] Result<void, Diagnostics>
    clear_layout_state(const CompiledProject& project, const PresentationOwner& owner,
                       const MountedLayoutPresentationKey& key, LayoutMountOccurrenceId occurrence,
                       LayoutStateScope scope);
    [[nodiscard]] Result<void, Diagnostics>
    remove_mounted_layout(const MountedLayoutPresentationKey& key, const PresentationOwner& owner);
    [[nodiscard]] Result<void, Diagnostics> set_layout(const CompiledProject& project,
                                                       compiled::LayoutSlot slot, LayoutId layout,
                                                       LayoutScaleOverrides scale_overrides = {});
    [[nodiscard]] Result<void, Diagnostics> set_layout(const CompiledProject& project,
                                                       PresentationOwner owner,
                                                       compiled::LayoutSlot slot, LayoutId layout,
                                                       LayoutScaleOverrides scale_overrides = {});
    [[nodiscard]] Result<void, Diagnostics> clear_layout(compiled::LayoutSlot slot);
    [[nodiscard]] Result<void, Diagnostics> clear_layout(const PresentationOwner& owner,
                                                         compiled::LayoutSlot slot);
    [[nodiscard]] const std::vector<DesiredAudioInstance>& desired_audio() const noexcept
    {
        return m_desired_audio;
    }
    [[nodiscard]] const DesiredAudioInstance*
    desired_audio(const DesiredAudioInstanceId& instance,
                  const PresentationOwner& owner) const noexcept;
    // Starts or replaces a loop. A spatial target must be presented now or able to return for as
    // long as the loop lives. `active-room` becomes the Room itself.
    [[nodiscard]] Result<void, Diagnostics>
    admit_desired_audio(const CompiledProject& project, DesiredAudioInstance value,
                        const ResolvedRoomPresentation* room = nullptr);
    [[nodiscard]] Result<void, Diagnostics> upsert_desired_audio(const CompiledProject& project,
                                                                 DesiredAudioInstance value);
    [[nodiscard]] Result<void, Diagnostics>
    remove_desired_audio(const DesiredAudioInstanceId& instance, const PresentationOwner& owner);
    [[nodiscard]] Result<void, Diagnostics>
    remove_desired_audio_purpose(compiled::AudioPurpose purpose, const PresentationOwner& owner);
    [[nodiscard]] const std::vector<DesiredAudioFilter>& desired_audio_filters() const noexcept
    {
        return m_desired_audio_filters;
    }
    [[nodiscard]] const DesiredAudioFilter*
    desired_audio_filter(const PresentationOwner& owner, const AudioFilterTarget& target,
                         AudioFilterKind kind) const noexcept;
    [[nodiscard]] const DesiredAudioFilter*
    effective_audio_filter(const AudioFilterTarget& target, AudioFilterKind kind) const noexcept;
    [[nodiscard]] Result<void, Diagnostics>
    upsert_desired_audio_filter(const CompiledProject& project, DesiredAudioFilter value,
                                std::uint32_t fade_ms = 0);
    [[nodiscard]] Result<void, Diagnostics>
    remove_desired_audio_filter(const CompiledProject& project, const PresentationOwner& owner,
                                const AudioFilterTarget& target,
                                std::optional<AudioFilterKind> kind, std::uint32_t fade_ms = 0);
    [[nodiscard]] const std::vector<AudioFilterTransitionHint>&
    audio_filter_transitions() const noexcept
    {
        return m_audio_filter_transitions;
    }
    void clear_audio_filter_transitions() noexcept { m_audio_filter_transitions.clear(); }
    [[nodiscard]] Result<void, Diagnostics>
    validate_audio_filter_target(const CompiledProject& project, const PresentationOwner& owner,
                                 const AudioFilterTarget& target) const;
    [[nodiscard]] Result<void, Diagnostics>
    apply_audio_filter_mutation(const CompiledProject& project, const PresentationOwner& owner,
                                const compiled::AudioFilterMutation& mutation, bool skipping);
    // The exact thing `target` means for playback of `owner` in the committed state, or null when
    // it is missing or ambiguous. Poses are resolved from the Stages projected out of the same
    // state. Pass `room` when it is current, so that a Character the Room is not showing is
    // missing.
    [[nodiscard]] std::optional<AudioSpatialOrigin>
    resolve_audio_spatial_origin(const CompiledProject& project, const PresentationOwner& owner,
                                 const compiled::AudioSpatialTarget& target,
                                 const ResolvedRoomPresentation* room = nullptr) const;
    [[nodiscard]] Result<void, Diagnostics>
    apply_presentation_target(const CompiledProject& project,
                              const PresentationTargetDraft& target);
    [[nodiscard]] Result<void, Diagnostics> set_overlay(const CompiledProject& project, RoomId room,
                                                        RoomOverlayId overlay, bool visible);
    [[nodiscard]] const std::optional<PresentedTextState>& presented_text() const noexcept
    {
        return m_presented_text;
    }
    [[nodiscard]] Result<void, Diagnostics> present_text(const CompiledProject& project,
                                                         PresentedTextState text);
    void clear_presented_text() noexcept { m_presented_text.reset(); }
    [[nodiscard]] const std::optional<ActiveChoiceState>& active_choice() const noexcept
    {
        return m_active_choice;
    }
    [[nodiscard]] Result<void, Diagnostics> present_choice(const CompiledProject& project,
                                                           ActiveChoiceState choice);
    void clear_choice() noexcept { m_active_choice.reset(); }

private:
    void consume_inherited_camera_offset(const StageNodeKey& key);
    friend class FlowExecutor;
    friend class PropertyResolver;
    friend class runtime::RuntimeExecutor;
    friend class runtime::RuntimeSession;
    friend class runtime::RuntimeWorld;
    friend Result<SaveState, Diagnostics> make_save_state(const CompiledProject&,
                                                          const SessionState&);

    SessionState(RuntimeMode mode, FlowStack flow_stack,
                 std::vector<RuntimeRoomConfiguration> rooms,
                 std::vector<RuntimeCharacterConfiguration> character_configurations,
                 std::vector<RuntimeInteractableConfiguration> interactable_configurations,
                 std::vector<CharacterWorldState> characters,
                 std::vector<InteractableState> interactables, std::uint64_t next_frame_id,
                 PresentationSessionId presentation_session,
                 ShellPresentationScopeId shell_presentation_scope);

    [[nodiscard]] static Result<RoomVisitInstanceId, Diagnostics> allocate_room_visit_instance_id();
    void reconcile_continuous_stages(const CompiledProject& project, const RoomId& room,
                                     bool reset = false);

    void store_property_override(PropertyOverride value);
    void record_audio_filter_transition(const AudioFilterTarget& target, AudioFilterKind kind,
                                        std::optional<DesiredAudioFilter> before,
                                        std::uint32_t fade_ms);
    void erase_property_override(const PropertyTargetRef& target,
                                 const PropertyId& property) noexcept;
};

// Puts the current Global Property values under every other input layer. Call it on the Stage
// before resolve hooks and saved overrides apply. A null value reveals the Composition default.
void bind_property_inputs(const CompiledProject& project, const SessionState& state, Stage& stage);
// The bound definition of one authored mount, for `prepare_with_composition_inputs`. Empty when the
// Stage reads no Property.
[[nodiscard]] std::map<StageMountKey, Stage> property_bound_stage(const CompiledProject& project,
                                                                  const SessionState& state,
                                                                  const StageMountKey& mount,
                                                                  const StageId& stage);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SESSION_STATE_HPP
