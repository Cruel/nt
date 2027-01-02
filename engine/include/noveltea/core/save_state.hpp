#pragma once
#ifndef NOVELTEA_CORE_SAVE_STATE_HPP
#define NOVELTEA_CORE_SAVE_STATE_HPP

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/flow_handles.hpp"
#include "noveltea/core/model_playback.hpp"
#include "noveltea/core/presentation_operation_contracts.hpp"
#include "noveltea/core/property.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/core/runtime_instance.hpp"
#include "noveltea/core/stage_feature_state.hpp"
#include "noveltea/core/stage_node_key.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::core {

class SessionState;

struct SaveStateMetadata {
    ProjectId project;
    std::string project_version;
    std::string save_contract;
};

struct SavedRuntimeRoomConfiguration {
    RoomId id;
    bool declared = false;
    RuntimeConfigurationSource birth_source;
    std::optional<RuntimeConfigurationSource> structural_override_source;
    RuntimeInstanceProvenance provenance;
    std::vector<RuntimeRoomExitTargetOverride> birth_exit_target_overrides;
    std::vector<RuntimeRoomExitTargetOverride> structural_override_exit_target_overrides;
    std::vector<RuntimeRoomExitTargetOverride> exit_target_overrides;
};
struct SavedRuntimeCharacterConfiguration {
    CharacterId id;
    bool declared = false;
    RuntimeConfigurationSource birth_source;
    std::optional<RuntimeConfigurationSource> structural_override_source;
    RuntimeInstanceProvenance provenance;
};
struct SavedRuntimeInteractableConfiguration {
    InteractableInstanceId id;
    bool declared = false;
    RuntimeConfigurationSource birth_source;
    std::optional<RuntimeConfigurationSource> structural_override_source;
    RuntimeInstanceProvenance provenance;
};

struct SavedPropertyOverride {
    PropertyTargetRef target;
    PropertyId property;
    RuntimeValue value;
};

struct SavedRoomVisits {
    RoomId room;
    std::uint64_t count;
};

struct SavedDialogueLineHistory {
    DialogueLineHistoryKey key;
    std::uint64_t count;
};

struct SavedDialogueChoiceHistory {
    DialogueChoiceHistoryKey key;
    std::uint64_t count;
};

// Snapshot-local only: reconnects pending timer completions to their saved timer. It is never a
// live SessionState handle or a project ID.
struct SavedLogicalTimerId {
    std::uint64_t value;
    auto operator<=>(const SavedLogicalTimerId&) const = default;
};

struct SavedLogicalTimer {
    SavedLogicalTimerId id;
    std::chrono::milliseconds remaining;
    std::optional<std::chrono::milliseconds> repeat_interval;
};

struct SavedLogicalTimerCompletion {
    SavedLogicalTimerId id;
    std::uint64_t occurrences;
};

// Snapshot-local only: reconnects a saved blocker to its saved frame. It is never a project ID.
struct SavedFlowFrameId {
    std::uint64_t value;
    auto operator<=>(const SavedFlowFrameId&) const = default;
};

struct SavedDialogueHandoffState {
    SavedFlowFrameId dialogue_frame;
    std::optional<RuntimeValue> payload;
    bool operator==(const SavedDialogueHandoffState&) const = default;
};

struct SavedSceneFrame {
    SavedFlowFrameId snapshot_id;
    SceneId scene;
    SceneFramePosition position;
    ReturnDestination destination;
    std::vector<compiled::SceneInputBinding> inputs;
    std::optional<SceneOutcomeId> last_child_outcome;
    std::optional<SavedDialogueHandoffState> dialogue_handoff;
    std::optional<SavedFlowFrameId> preserved_dialogue_caller;
};
struct SavedDialogueFrame {
    SavedFlowFrameId snapshot_id;
    DialogueId dialogue;
    DialogueFramePosition position;
    std::vector<DialogueStageSlotRuntimeState> stage_slots;
    std::vector<DialogueMediaSlotRuntimeState> media_slots;
    ReturnDestination destination;
    std::vector<CommandResultBinding> command_results;
    DialogueWindow window = {};
    std::vector<InterruptContinuation> interrupt_continuations = {};
    std::optional<ActiveDialogueInterrupt> active_interrupt = std::nullopt;
};
struct SavedInteractionFrame {
    SavedFlowFrameId snapshot_id;
    InteractionInvocationContext invocation;
    InteractionProgramRef program;
    InteractionFramePosition position;
    ReturnDestination destination;
    std::vector<CommandResultBinding> command_results;
};
struct SavedRoomTransitionFrame {
    SavedFlowFrameId snapshot_id;
    std::optional<RoomId> source_room;
    RoomId target_room;
    std::optional<compiled::RoomExitRef> selected_exit;
    RoomTransitionKind kind = RoomTransitionKind::DirectedRoomChange;
    RoomEntryCause entry_cause = RoomEntryCause::DirectedRoomChange;
    std::optional<RoomVisitContext> source_context;
    RoomTransitionPosition position;
    ReturnDestination destination;
    std::optional<RoomRejectionStage> rejection_stage;
    std::vector<CommandResultBinding> command_results;
};
using SavedFlowFrame = std::variant<SavedSceneFrame, SavedDialogueFrame, SavedInteractionFrame,
                                    SavedRoomTransitionFrame>;

struct SavedInputBlocker {
    SavedFlowFrameId owner;
};
struct SavedDurationBlocker {
    SavedFlowFrameId owner;
    std::chrono::milliseconds remaining;
};
using SavedFlowBlocker = std::variant<SavedInputBlocker, SavedDurationBlocker>;

struct SavedDetachedFlowExecution {
    compiled::DetachedSceneOwner owner = compiled::DetachedSceneOwner::Flow;
    std::optional<SavedFlowFrameId> flow_owner;
    std::uint64_t room_entry_sequence = 0;
    std::vector<SavedFlowFrame> flow_stack;
    std::optional<SavedFlowBlocker> blocker;
};

struct SavedExecutionProvenance {
    std::uint64_t id = 0;
    std::optional<SavedFlowFrameId> active_frame;
    std::optional<std::uint64_t> parent;
    std::uint64_t root = 0;
    ExecutionRelationship relationship = ExecutionRelationship::Root;
    std::optional<std::uint64_t> source;
    ExecutionState state = ExecutionState::Running;
};

struct SavedScenePresentationOwner {
    SavedFlowFrameId invocation;
    SceneId scene;
    auto operator<=>(const SavedScenePresentationOwner&) const = default;
};
struct SavedDialoguePresentationOwner {
    SavedFlowFrameId invocation;
    DialogueId dialogue;
    auto operator<=>(const SavedDialoguePresentationOwner&) const = default;
};
struct SavedCurrentRoomPresentationOwner {
    RoomId room;
    auto operator<=>(const SavedCurrentRoomPresentationOwner&) const = default;
};
struct SavedRoomPresentationOwner {
    RoomId room;
    auto operator<=>(const SavedRoomPresentationOwner&) const = default;
};
struct SavedSessionPresentationOwner {
    auto operator<=>(const SavedSessionPresentationOwner&) const = default;
};
struct SavedContinuousStagePresentationOwner {
    StageId stage;
    auto operator<=>(const SavedContinuousStagePresentationOwner&) const = default;
};
using SavedPresentationOwner =
    std::variant<SavedScenePresentationOwner, SavedDialoguePresentationOwner,
                 SavedCurrentRoomPresentationOwner, SavedRoomPresentationOwner,
                 SavedSessionPresentationOwner, SavedContinuousStagePresentationOwner>;

struct SavedStageNodeKey {
    SavedPresentationOwner owner;
    StageMountSlotId slot;
    StageNodeAddress address;
    auto operator<=>(const SavedStageNodeKey&) const = default;
};

// Keyed by continuous Stage. A mount that has its authored primary Camera and no offset is omitted.
using SavedInheritedStageCameras = std::map<StageId, InheritedStageCamera>;
struct SavedStageCameraSelectionKey {
    SavedPresentationOwner owner;
    StageMountSlotId slot;
    StageOutputKey output;
    SavedPresentationOwner selection_owner;
    auto operator<=>(const SavedStageCameraSelectionKey&) const = default;
};
using SavedStageCameraSelections = std::map<SavedStageCameraSelectionKey, StageNodeAddress>;
using SavedStageDesiredState = std::map<SavedStageNodeKey, TransformOverride>;
using SavedStageLightState = std::map<SavedStageNodeKey, LightOverride>;
using SavedStageParameterState = std::map<SavedStageNodeKey, StageParameterOverride>;
using SavedStageAudioState = std::map<SavedStageNodeKey, StageAudioOverride>;
using SavedStageCameraLensState = std::map<SavedStageNodeKey, CameraLens>;
using SavedStageParticleEmittingState = std::map<SavedStageNodeKey, bool>;
using SavedControlledStagePlayback = std::map<SavedStageNodeKey, ControlledStagePlayback>;
using SavedStageMotionState = std::map<SavedStageNodeKey, DesiredAmbientMotion>;
using SavedModelMotionPhases = std::map<SavedStageNodeKey, ModelMotionPhases>;
using SavedModelPlaybackState = std::map<SavedStageNodeKey, SavedModelPlayback>;
using SavedStageCompositionInputs = std::map<SavedStageNodeKey, CompositionInputs>;

using SavedFrameMap = std::unordered_map<std::uint64_t, SavedFlowFrameId>;
using RestoredFrameMap = std::unordered_map<std::uint64_t, FlowFrameId>;
[[nodiscard]] Result<std::optional<SavedPresentationOwner>, Diagnostics>
save_presentation_owner(const SessionState& session, const SavedFrameMap& frame_ids,
                        const PresentationOwner& owner);
[[nodiscard]] Result<PresentationOwner, Diagnostics>
restore_presentation_owner(const SavedPresentationOwner& owner, const RestoredFrameMap& frame_ids,
                           const SessionState& state);

struct SavedSceneActorKey {
    SavedScenePresentationOwner owner;
    ActorSlotId slot;
    auto operator<=>(const SavedSceneActorKey&) const = default;
};
using SavedActorPresentationKey =
    std::variant<CharacterActorKey, RoomCastActorKey, SavedSceneActorKey, ScopedActorKey>;

struct SavedBackgroundOverride {
    SavedPresentationOwner owner;
    compiled::BackgroundPresentation background;
};

struct SavedCameraView {
    SavedPresentationOwner owner;
    compiled::CameraView view;
};

struct SavedActorPresentation {
    SavedActorPresentationKey key;
    SavedPresentationOwner owner;
    CharacterId character;
    CharacterPresentationProfileId profile;
    CharacterPoseId pose;
    CharacterExpressionId expression;
    std::optional<CharacterAppearanceId> appearance;
    std::optional<CharacterIdleId> idle;
    ActorLogicalPlacement placement;
    bool visible = false;
    bool presentation_complete = true;
    double expression_weight = 1.0;
};

struct SavedPresentationProp {
    PresentationPropInstanceId instance;
    SavedPresentationOwner owner;
    std::optional<AssetId> asset;
    std::optional<MaterialId> material;
    std::optional<compiled::RoomPlacementRef> placement;
    compiled::NormalizedRect bounds{0.0, 0.0, 0.0, 0.0};
    PresentationPlane plane = PresentationPlane::WorldContent;
    std::int32_t order = 0;
    bool visible = true;
};

struct SavedPresentationEnvironment {
    PresentationEnvironmentInstanceId instance;
    SavedPresentationOwner owner;
    PresentationEnvironmentStopKey stop_key;
    std::optional<AssetId> asset;
    MaterialId material;
    compiled::NormalizedRect bounds{0.0, 0.0, 1.0, 1.0};
    PresentationPlane plane = PresentationPlane::WorldContent;
    std::int32_t order = 0;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    compiled::Vector2 scroll_per_second{0.0, 0.0};
    double opacity = 1.0;
    bool visible = true;
};

using SavedStageFeature =
    std::variant<SavedBackgroundOverride, SavedCameraView, SavedActorPresentation,
                 SavedPresentationProp, SavedPresentationEnvironment>;
using SavedStageFeatureState = std::map<SavedStageNodeKey, SavedStageFeature>;

[[nodiscard]] SavedStageNodeKey saved_stage_feature_key(const SavedStageFeature& feature);

struct SavedMaterialWideMaterialOccurrence {
    auto operator<=>(const SavedMaterialWideMaterialOccurrence&) const = default;
};
struct SavedInteractableDefinitionMaterialOccurrence {
    InteractableDefinitionId definition;
    auto operator<=>(const SavedInteractableDefinitionMaterialOccurrence&) const = default;
};
struct SavedInteractableMaterialOccurrence {
    InteractableInstanceId interactable;
    auto operator<=>(const SavedInteractableMaterialOccurrence&) const = default;
};
struct SavedLayoutMaterialOccurrence {
    MountedLayoutPresentationKey key;
    MaterialId material;
    auto operator<=>(const SavedLayoutMaterialOccurrence&) const = default;
};
struct SavedPostprocessMaterialOccurrence {
    PostprocessEffectInstanceId instance;
    auto operator<=>(const SavedPostprocessMaterialOccurrence&) const = default;
};
using SavedMaterialOccurrence =
    std::variant<SavedMaterialWideMaterialOccurrence, SavedInteractableDefinitionMaterialOccurrence,
                 StageNodeMaterialOccurrence, SavedInteractableMaterialOccurrence,
                 SavedLayoutMaterialOccurrence, SavedPostprocessMaterialOccurrence>;

struct SavedMotionSelection {
    SavedPresentationOwner owner;
    MotionSelectionTarget target;
    AnimationMotionId motion;
    MotionPlaybackPolicy policy;
};

struct SavedMaterialSelection {
    SavedPresentationOwner owner;
    MaterialSelectionTarget target;
    MaterialId material;
};

struct SavedMaterialParameter {
    SavedPresentationOwner owner;
    SavedMaterialOccurrence occurrence;
    MaterialId material;
    std::string parameter;
    std::optional<compiled::MaterialParameterValue> value;
    std::optional<MaterialParameterBinding> binding;
    MaterialClockPolicy clock = MaterialClockPolicy::Gameplay;
};

struct SavedPostprocessEffect {
    PostprocessEffectInstanceId instance;
    SavedPresentationOwner owner;
    MaterialId material;
    compiled::MaterialPostprocessScope scope = compiled::MaterialPostprocessScope::World;
    std::int32_t order = 0;
    MaterialClockPolicy clock = MaterialClockPolicy::Gameplay;
    std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
    std::vector<compiled::MaterialApplicationTextureOverride> material_textures;
    bool visible = true;
};

struct SavedMountedStage {
    SavedPresentationOwner owner;
    StageMountSlotId slot;
    StageId stage;
    std::int32_t order = 0;
    std::optional<compiled::NormalizedRect> bounds;
    bool visible = true;
    bool admits_input = true;
    StageDuringModalActivity during_modal_activity = StageDuringModalActivity::Hide;
};

struct SavedLayoutFeedBinding {
    std::string port;
    SavedPresentationOwner owner;
    StageMountSlotId slot;
    RenderSurfaceId surface;
    auto operator<=>(const SavedLayoutFeedBinding&) const = default;
};

struct SavedMountedLayout {
    MountedLayoutPresentationKey key;
    SavedPresentationOwner owner;
    LayoutId layout;
    MountedLayoutPolicy policy;
    LayoutScaleOverrides scale_overrides{};
    PresentationCompositionGroup composition_group = PresentationCompositionGroup::Interface;
    std::vector<LayoutInputAssignment> inputs;
    std::vector<LayoutSignalId> connected_signals;
    std::optional<SavedStageNodeKey> hud_controller = std::nullopt;
    std::vector<SavedLayoutFeedBinding> feed_bindings = {};
};

struct SavedVisitLayoutStateOwner {
    RoomId room;
    auto operator<=>(const SavedVisitLayoutStateOwner&) const = default;
};
struct SavedRoomLayoutStateOwner {
    RoomId room;
    auto operator<=>(const SavedRoomLayoutStateOwner&) const = default;
};
struct SavedFlowLayoutStateOwner {
    SavedFlowFrameId flow;
    auto operator<=>(const SavedFlowLayoutStateOwner&) const = default;
};
struct SavedSessionLayoutStateOwner {
    auto operator<=>(const SavedSessionLayoutStateOwner&) const = default;
};
using SavedLayoutStateScopeOwner =
    std::variant<SavedVisitLayoutStateOwner, SavedRoomLayoutStateOwner, SavedFlowLayoutStateOwner,
                 SavedSessionLayoutStateOwner>;

struct SavedLayoutStateSlot {
    SavedLayoutStateScopeOwner scope_owner;
    MountedLayoutPresentationKey key;
    LayoutId layout;
    PersistableValue value;
    bool operator==(const SavedLayoutStateSlot&) const = default;
};

struct SavedDesiredAudio {
    DesiredAudioInstanceId instance;
    SavedPresentationOwner owner;
    compiled::AudioPurpose purpose = compiled::AudioPurpose::Music;
    compiled::AudioPausePolicy pause_policy = compiled::AudioPausePolicy::Gameplay;
    AssetId asset;
    double gain = 1.0;
    double pan = 0.0;
    std::optional<compiled::AudioSpatialBinding> spatial_binding;
    std::chrono::milliseconds fade_in{0};
    std::chrono::milliseconds fade_out{0};
    std::optional<DesiredAudioReplacementKey> replacement_key;
    compiled::AudioLoopOverride loop_range{};
};

struct SavedAudioFilterInstanceTarget {
    SavedPresentationOwner instance_owner;
    DesiredAudioInstanceId instance_id;
    auto operator<=>(const SavedAudioFilterInstanceTarget&) const = default;
};

using SavedAudioFilterTarget = std::variant<AudioFilterBusTarget, SavedAudioFilterInstanceTarget>;

struct SavedDesiredAudioFilter {
    SavedPresentationOwner owner;
    SavedAudioFilterTarget target;
    AudioFilterKind kind;
    AudioFilterParameters params;
    bool operator==(const SavedDesiredAudioFilter&) const = default;
};

struct SavedCinematicSceneEvent {
    SavedFlowFrameId invocation;
    SceneId scene;
    SceneStepId event;
};

struct SavedCinematic {
    SavedPresentationOwner owner;
    AssetId video;
    compiled::CinematicAudioSource audio_source = compiled::CinematicAudioSource::Embedded;
    std::optional<AssetId> audio_asset;
    compiled::CinematicBackgroundAudioMix background_audio_mix =
        compiled::CinematicBackgroundAudioMix::Pause;
    CinematicPresentationOptions presentation;
    double volume = 1.0;
    bool muted = false;
    CinematicPlaybackState playback;
    std::optional<SavedCinematicSceneEvent> source_event;
};

struct SaveState {
    explicit SaveState(SaveStateMetadata metadata, RuntimeMode mode = FlowMode{});
    ~SaveState();
    SaveState(const SaveState&);
    SaveState& operator=(const SaveState&);
    SaveState(SaveState&&) noexcept;
    SaveState& operator=(SaveState&&) noexcept;

    SaveStateMetadata metadata;
    std::chrono::milliseconds play_time{0};
    std::uint64_t random_state = 0;
    std::uint64_t next_runtime_instance_id = 1;
    std::uint64_t room_entry_sequence = 0;
    std::vector<SavedRuntimeRoomConfiguration> runtime_rooms;
    std::vector<SavedRuntimeCharacterConfiguration> runtime_characters;
    std::vector<SavedRuntimeInteractableConfiguration> runtime_interactables;
    std::vector<SavedPropertyOverride> property_overrides;
    std::vector<CharacterWorldState> characters;
    std::vector<InteractableState> interactables;
    std::optional<RoomVisitContext> active_room_visit;
    std::vector<SavedRoomVisits> room_visits;
    std::vector<SavedDialogueLineHistory> dialogue_line_history;
    std::vector<SavedDialogueChoiceHistory> dialogue_choice_history;
    std::vector<TextLogEntry> text_log;
    std::vector<SavedLogicalTimer> logical_timers;
    std::vector<SavedLogicalTimerCompletion> pending_timer_completions;
    SavedStageDesiredState stage_desired;
    SavedStageFeatureState stage_features;
    SavedStageMotionState stage_motion;
    SavedModelMotionPhases model_motion_phases;
    // Raw Model desired playback, expression weights and authoritative gaze/IK.
    // Pointer gaze, damping and semantic Character loop phases are disposable.
    SavedModelPlaybackState model_playback;
    SavedStageCompositionInputs stage_composition_inputs;
    std::vector<SavedMotionSelection> motion_selections;
    std::vector<SavedMaterialSelection> material_selections;
    std::vector<SavedMaterialParameter> material_parameters;
    std::vector<SavedPostprocessEffect> postprocess_effects;
    std::vector<SavedMountedStage> desired_mounted_stages;
    std::vector<SavedMountedLayout> mounted_layouts;
    std::vector<SavedLayoutStateSlot> layout_state_slots;
    std::vector<SavedDesiredAudio> desired_audio;
    std::vector<SavedDesiredAudioFilter> desired_audio_filters;
    std::optional<PresentedTextState> presented_text;
    std::optional<ActiveChoiceState> active_choice;
    RuntimeMode mode;
    std::vector<SavedFlowFrame> flow_stack;
    std::optional<SavedFlowBlocker> blocker;
    std::vector<SavedDetachedFlowExecution> detached_flows;
    std::vector<SavedExecutionProvenance> execution_provenance;
    SavedStageLightState stage_lights = {};
    SavedStageParameterState stage_parameters = {};
    SavedStageAudioState stage_audio = {};
    SavedStageParticleEmittingState stage_particle_emitting = {};
    SavedControlledStagePlayback controlled_playback = {};
    // Every live cinematic, in stacking order.
    std::vector<SavedCinematic> cinematics = {};
    SavedInheritedStageCameras inherited_stage_cameras = {};
    SavedStageCameraSelections stage_cameras = {};
    SavedStageCameraLensState stage_camera_lenses = {};
};

[[nodiscard]] Result<SaveState, Diagnostics> make_save_state(const CompiledProject& project,
                                                             const SessionState& session);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SAVE_STATE_HPP
