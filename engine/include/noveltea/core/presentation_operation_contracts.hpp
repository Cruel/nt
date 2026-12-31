#pragma once
#ifndef NOVELTEA_CORE_PRESENTATION_OPERATION_CONTRACTS_HPP
#define NOVELTEA_CORE_PRESENTATION_OPERATION_CONTRACTS_HPP

#include "noveltea/core/cinematic_playback.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/motion_track.hpp"
#include "noveltea/core/stage_feature_state.hpp"
#include "noveltea/core/stage_node_key.hpp"
#include "noveltea/core/stage_playback.hpp"

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::core {

struct PresentationRevisionBinding {
    PresentationSnapshotRevision source;
    PresentationSnapshotRevision target;
    auto operator<=>(const PresentationRevisionBinding&) const = default;
};

struct WholeStageOperationTarget {
    auto operator<=>(const WholeStageOperationTarget&) const = default;
};
struct RoomNavigationOperationTarget {
    std::optional<RoomId> source_room;
    RoomId target_room;
    auto operator<=>(const RoomNavigationOperationTarget&) const = default;
};
struct StageNodeOperationTarget {
    StageNodeAddress address;
    // Authored Stage operations name their mount explicitly. Room/Scene
    // instructions are lowered relative to the foreground Stage.
    std::optional<StageMountKey> mount = std::nullopt;
    bool operator==(const StageNodeOperationTarget&) const = default;
};
struct CameraOperationTarget {
    auto operator<=>(const CameraOperationTarget&) const = default;
};
struct ActorOperationTarget {
    ActorPresentationKey actor;
    bool operator==(const ActorOperationTarget&) const = default;
};
struct LayoutOperationTarget {
    MountedLayoutPresentationKey layout;
    PresentationOwner owner;
    bool operator==(const LayoutOperationTarget&) const = default;
};
struct MaterialParameterOperationTarget {
    PresentationOwner owner;
    MaterialParameterTarget occurrence;
    MaterialId material;
    std::string parameter;
    bool operator==(const MaterialParameterOperationTarget&) const = default;
};
struct CinematicVideoOperationTarget {
    PresentationOperationId id;
    auto operator<=>(const CinematicVideoOperationTarget&) const = default;
};
// Eases of Composition Inputs and direct transforms take over single channels, so none replaces
// another operation as a whole.
struct StageChannelOperationTarget {
    PresentationOperationId id;
    auto operator<=>(const StageChannelOperationTarget&) const = default;
};
// One output of a physical mount. The position is live only and never saved.
struct StageOutputOperationTarget {
    StageMountKey mount;
    std::uint32_t output = 0; // StageOutputSnapshot::authored_index.
    auto operator<=>(const StageOutputOperationTarget&) const = default;
};
struct EnvironmentMotionOperationTarget {
    PresentationEnvironmentInstanceId environment;
    PresentationOwner owner;
    bool operator==(const EnvironmentMotionOperationTarget&) const = default;
};
struct DynamicInteractableMotionOccurrence {
    InteractableInstanceId interactable;
    bool operator==(const DynamicInteractableMotionOccurrence&) const = default;
};
using InteractableMotionOperationOccurrence =
    std::variant<RoomInteractableEntryId, DynamicInteractableMotionOccurrence>;
struct InteractableMotionOperationTarget {
    InteractableInstanceId interactable;
    compiled::RoomPlacementRef placement;
    std::optional<InteractableMotionOperationOccurrence> occurrence = std::nullopt;
    bool operator==(const InteractableMotionOperationTarget&) const = default;
};
struct ActorLayerMotionOperationTarget {
    ActorPresentationKey actor;
    CharacterPresentationLayerId layer;
    bool operator==(const ActorLayerMotionOperationTarget&) const = default;
};
using MotionOperationTarget =
    std::variant<EnvironmentMotionOperationTarget, InteractableMotionOperationTarget,
                 ActorLayerMotionOperationTarget>;
using FinitePresentationOperationTarget =
    std::variant<WholeStageOperationTarget, StageNodeOperationTarget, CameraOperationTarget,
                 LayoutOperationTarget, MaterialParameterOperationTarget,
                 CinematicVideoOperationTarget, StageChannelOperationTarget,
                 StageOutputOperationTarget>;

using PresentationEasing = compiled::TransitionEasing;

struct FinitePresentationOperationCommon {
    PresentationOperationId id;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    PresentationRevisionBinding revisions;
    PresentationEasing easing = PresentationEasing::Linear;
    bool operator==(const FinitePresentationOperationCommon&) const = default;
};

struct SceneTransitionGroupOperation {
    FinitePresentationOperationCommon common;
    compiled::TransitionKind kind;
    std::optional<std::string> color;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const SceneTransitionGroupOperation&) const = default;
};

struct RoomNavigationTransitionOperation {
    FinitePresentationOperationCommon common;
    RoomNavigationOperationTarget target;
    compiled::TransitionKind kind;
    std::optional<std::string> color;
    PresentationFlowCompletion completion;
    std::optional<MaterialId> material = std::nullopt;
    std::optional<StageId> camera_stage = std::nullopt;
    std::optional<MotionTrackId> camera_track = std::nullopt;
    bool operator==(const RoomNavigationTransitionOperation&) const = default;
};

enum class BackgroundOperationKind : std::uint8_t {
    CrossFade,
};
struct BackgroundPresentationOperation {
    FinitePresentationOperationCommon common;
    BackgroundOperationKind kind = BackgroundOperationKind::CrossFade;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const BackgroundPresentationOperation&) const = default;
};

struct RoomAnchorFocusSource {
    RoomId room;
    RoomAnchorId anchor;
    auto operator<=>(const RoomAnchorFocusSource&) const = default;
};
using CameraFocusSource =
    std::variant<ActorPresentationKey, compiled::RoomPlacementRef, RoomAnchorFocusSource>;
struct CameraFocusCapture {
    CameraFocusSource source;
    compiled::WorldPresentationRect bounds;
    bool operator==(const CameraFocusCapture&) const = default;
};

struct CameraPanOperation {
    FinitePresentationOperationCommon common;
    CameraOperationTarget target;
    compiled::CameraView source_view;
    compiled::CameraView target_view;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const CameraPanOperation&) const = default;
};
struct CameraZoomOperation {
    FinitePresentationOperationCommon common;
    CameraOperationTarget target;
    compiled::CameraView source_view;
    compiled::CameraView target_view;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const CameraZoomOperation&) const = default;
};
struct CameraRotationOperation {
    FinitePresentationOperationCommon common;
    CameraOperationTarget target;
    compiled::CameraView source_view;
    compiled::CameraView target_view;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const CameraRotationOperation&) const = default;
};
struct CameraFocusOperation {
    FinitePresentationOperationCommon common;
    CameraOperationTarget target;
    CameraFocusCapture capture;
    compiled::CameraView return_view;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const CameraFocusOperation&) const = default;
};
struct CameraShakeOperation {
    FinitePresentationOperationCommon common;
    CameraOperationTarget target;
    compiled::Vector2 amplitude;
    double frequency_hz = 12.0;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const CameraShakeOperation&) const = default;
};
struct CameraPunchOperation {
    FinitePresentationOperationCommon common;
    CameraOperationTarget target;
    compiled::Vector2 translation;
    double zoom_delta = 0.0;
    double rotation_degrees = 0.0;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const CameraPunchOperation&) const = default;
};
struct CameraFlashOperation {
    FinitePresentationOperationCommon common;
    CameraOperationTarget target;
    std::string color;
    double opacity = 1.0;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const CameraFlashOperation&) const = default;
};

enum class ActorOperationKind : std::uint8_t {
    Fade,
    Slide,
};
struct ActorPresentationOperation {
    FinitePresentationOperationCommon common;
    ActorOperationTarget target;
    ActorOperationKind kind = ActorOperationKind::Fade;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const ActorPresentationOperation&) const = default;
};

struct ModelGesturePlayback {
    std::uint32_t clip;
    std::set<std::uint32_t> mask;
    std::uint64_t fade_in_ms = 0;
    std::uint64_t fade_out_ms = 0;
    std::optional<AssetId> clip_asset = std::nullopt;
    bool operator==(const ModelGesturePlayback&) const = default;
};

struct CharacterGestureOperation {
    FinitePresentationOperationCommon common;
    ActorOperationTarget target;
    CharacterId character;
    CharacterGestureId gesture;
    std::optional<CharacterAnimationClipId> clip;
    std::vector<compiled::CharacterGestureCue> cues;
    std::optional<PresentationFlowCompletion> completion;
    std::optional<ModelGesturePlayback> model = std::nullopt;
    // The initiating runtime scope owns disposable audio cues, independently
    // of the Stage mount that happens to contain the Actor.
    std::optional<PresentationOwner> audio_owner = std::nullopt;
    bool operator==(const CharacterGestureOperation&) const = default;
};

struct PlayMotionOperation {
    FinitePresentationOperationCommon common;
    MotionOperationTarget target;
    AnimationMotionId motion;
    MotionPlaybackPolicy playback;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const PlayMotionOperation&) const = default;
};

struct TransitionMotionOperation {
    FinitePresentationOperationCommon common;
    MotionOperationTarget target;
    AnimationMotionId motion;
    AnimationMotionId target_motion;
    MotionPlaybackPolicy playback;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const TransitionMotionOperation&) const = default;
};

enum class LayoutOperationKind : std::uint8_t {
    Fade,
};
struct LayoutFinitePresentationOperation {
    FinitePresentationOperationCommon common;
    LayoutOperationTarget target;
    LayoutOperationKind kind = LayoutOperationKind::Fade;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const LayoutFinitePresentationOperation&) const = default;
};

struct MaterialParameterTransitionOperation {
    FinitePresentationOperationCommon common;
    MaterialParameterOperationTarget target;
    compiled::MaterialParameterValue source_value;
    compiled::MaterialParameterValue target_value;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const MaterialParameterTransitionOperation&) const = default;
};

// Eases the picture of a Stage Node toward the transform that its target revision already holds. It
// starts at the finite layer on screen at admission.
struct DirectTransformOperation {
    FinitePresentationOperationCommon common;
    StageNodeOperationTarget target;
    StageDirectWrite write;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const DirectTransformOperation&) const = default;
};

// Blends one output's picture toward the Camera that its target revision already selects. It starts
// at the neutral view on screen at admission.
struct CameraSelectionOperation {
    FinitePresentationOperationCommon common;
    StageOutputOperationTarget target;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const CameraSelectionOperation&) const = default;
};

struct StageMotionOperation {
    FinitePresentationOperationCommon common;
    StageNodeOperationTarget target;
    MotionTrack track;
    MotionTrackRefKind track_kind = MotionTrackRefKind::Record;
    compiled::StageMotionPersistence persistence = compiled::StageMotionPersistence::Transient;
    std::optional<PresentationFlowCompletion> completion;
    // The channel write serial of this admission.
    std::uint64_t serial = 0;
    bool operator==(const StageMotionOperation&) const = default;
};

struct CompositionInputEasing {
    struct Input {
        // Names the change that started the easing. A later change takes the input over.
        std::uint64_t serial = 0;
        // Absent when the input was cleared.
        std::optional<CompositionValue> to = std::nullopt;
        bool operator==(const Input&) const = default;
    };
    std::map<std::string, Input> inputs;
    bool operator==(const CompositionInputEasing&) const = default;
};
// Eases the picture of the target mount. Its saved inputs already hold the final state.
struct CompositionInputOperation {
    FinitePresentationOperationCommon common;
    StageNodeOperationTarget target;
    CompositionInputEasing easing;
    std::optional<PresentationFlowCompletion> completion;
    bool operator==(const CompositionInputOperation&) const = default;
};

struct PlayVideoOperation {
    FinitePresentationOperationCommon common;
    PresentationOwner owner;
    AssetId video;
    compiled::CinematicAudioSource audio_source = compiled::CinematicAudioSource::Embedded;
    std::optional<AssetId> audio_asset = std::nullopt;
    double volume = 1.0;
    bool muted = false;
    compiled::CinematicBackgroundAudioMix background_audio_mix =
        compiled::CinematicBackgroundAudioMix::Pause;
    CinematicPresentationOptions presentation{};
    std::optional<PresentationFlowCompletion> completion;
    std::shared_ptr<const PlaybackIdentity> identity = {};
    std::vector<StageMotionControl> initial_controls = {};
    // Set when Save, Load or Rollback reconstructs this playback instead of starting it.
    std::optional<CinematicPlaybackState> restored = std::nullopt;
    bool operator==(const PlayVideoOperation&) const = default;
};

// The Play Video Event that started a cinematic. Later Events in the same Scene invocation target
// the playback through it.
struct CinematicSceneEvent {
    FlowFrameId invocation;
    SceneId scene;
    SceneStepId event;
    bool operator==(const CinematicSceneEvent&) const = default;
};

// A live cinematic as logical session state. List order is start order, which breaks ties between
// equal presentation orders.
struct ActiveCinematic {
    // Session-local and never serialized. Empty until a restored cinematic is readmitted.
    std::optional<PresentationOperationId> operation;
    PresentationOwner owner;
    AssetId video;
    compiled::CinematicAudioSource audio_source = compiled::CinematicAudioSource::Embedded;
    std::optional<AssetId> audio_asset = std::nullopt;
    compiled::CinematicBackgroundAudioMix background_audio_mix =
        compiled::CinematicBackgroundAudioMix::Pause;
    CinematicPresentationOptions presentation{};
    double volume = 1.0;
    bool muted = false;
    CinematicPlaybackState playback{};
    std::optional<CinematicSceneEvent> source_event = std::nullopt;
    bool operator==(const ActiveCinematic&) const = default;
};

// Semantic requests produced by the instruction executor. These are lowered
// at admission; the coordinator and live backend do not retain this variant.
using AuthoredPresentationOperationVariant =
    std::variant<SceneTransitionGroupOperation, RoomNavigationTransitionOperation,
                 BackgroundPresentationOperation, CameraPanOperation, CameraZoomOperation,
                 CameraRotationOperation, CameraFocusOperation, CameraShakeOperation,
                 CameraPunchOperation, CameraFlashOperation, ActorPresentationOperation,
                 CharacterGestureOperation, PlayMotionOperation, TransitionMotionOperation,
                 LayoutFinitePresentationOperation, MaterialParameterTransitionOperation,
                 DirectTransformOperation, StageMotionOperation, CompositionInputOperation,
                 CameraSelectionOperation, PlayVideoOperation>;

struct AuthoredPresentationOperation {
    AuthoredPresentationOperationVariant value;

    ~AuthoredPresentationOperation();
    AuthoredPresentationOperation(const AuthoredPresentationOperation&);
    AuthoredPresentationOperation& operator=(const AuthoredPresentationOperation&);
    AuthoredPresentationOperation(AuthoredPresentationOperation&&) noexcept;
    AuthoredPresentationOperation& operator=(AuthoredPresentationOperation&&) noexcept;

    template<class T>
        requires(!std::same_as<std::remove_cvref_t<T>, AuthoredPresentationOperation>) &&
                std::constructible_from<AuthoredPresentationOperationVariant, T>
    AuthoredPresentationOperation(T&& alternative) : value(std::forward<T>(alternative))
    {
    }

    template<class T> [[nodiscard]] bool holds() const noexcept
    {
        return std::holds_alternative<T>(value);
    }
    template<class T> [[nodiscard]] T* get_if() noexcept { return std::get_if<T>(&value); }
    template<class T> [[nodiscard]] const T* get_if() const noexcept
    {
        return std::get_if<T>(&value);
    }
    template<class T> [[nodiscard]] T& get() & { return std::get<T>(value); }
    template<class T> [[nodiscard]] const T& get() const& { return std::get<T>(value); }
    template<class T> [[nodiscard]] T&& get() && { return std::get<T>(std::move(value)); }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) &
    {
        return std::visit(std::forward<Visitor>(visitor), value);
    }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) const&
    {
        return std::visit(std::forward<Visitor>(visitor), value);
    }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) &&
    {
        return std::visit(std::forward<Visitor>(visitor), std::move(value));
    }
    [[nodiscard]] std::size_t index() const noexcept { return value.index(); }

    [[nodiscard]] bool operator==(const AuthoredPresentationOperation&) const;
};

struct WholeStageFiniteEffect {
    compiled::TransitionKind kind;
    std::optional<std::string> color;
    std::optional<MaterialId> material = std::nullopt;
    std::optional<StageId> camera_stage = std::nullopt;
    std::optional<MotionTrackId> camera_track = std::nullopt;
    bool operator==(const WholeStageFiniteEffect&) const = default;
};

enum class StageNodeBlendKind : std::uint8_t {
    CrossFade,
    Slide
};
struct SpriteTrackPlayback {
    std::optional<CharacterAnimationClipId> clip;
    std::vector<compiled::CharacterGestureCue> cues;
    std::optional<ModelGesturePlayback> model = std::nullopt;
    std::optional<PresentationOwner> audio_owner = std::nullopt;
    bool operator==(const SpriteTrackPlayback&) const = default;
};
struct RasterMotionPlayback {
    AnimationMotionId motion;
    MotionPlaybackPolicy playback;
    // Transition Motion requires this durable motion in the target revision.
    // Play Motion instead requires the underlying Visual to be unchanged.
    std::optional<AnimationMotionId> target_motion = std::nullopt;
    bool operator==(const RasterMotionPlayback&) const = default;
};
struct StageMotionTrackPlayback {
    MotionTrack track;
    MotionTrackRefKind track_kind = MotionTrackRefKind::Record;
    compiled::StageMotionPersistence persistence = compiled::StageMotionPersistence::Transient;
    std::uint64_t serial = 0;
    bool operator==(const StageMotionTrackPlayback&) const = default;
};
struct StageNodeFiniteEffect {
    StageNodeOperationTarget target;
    std::variant<StageNodeBlendKind, SpriteTrackPlayback, RasterMotionPlayback, StageDirectWrite,
                 StageMotionTrackPlayback, CompositionInputEasing>
        effect;
    bool operator==(const StageNodeFiniteEffect&) const = default;
};

struct CameraViewBlend {
    compiled::CameraView source_view;
    compiled::CameraView target_view;
    bool operator==(const CameraViewBlend&) const = default;
};
struct CameraFocusEffect {
    compiled::WorldPresentationRect bounds;
    bool operator==(const CameraFocusEffect&) const = default;
};
struct CameraShakeEffect {
    compiled::Vector2 amplitude;
    double frequency_hz;
    bool operator==(const CameraShakeEffect&) const = default;
};
struct CameraPunchEffect {
    compiled::Vector2 translation;
    double zoom_delta;
    double rotation_degrees;
    bool operator==(const CameraPunchEffect&) const = default;
};
struct CameraFlashEffect {
    std::string color;
    double opacity;
    bool operator==(const CameraFlashEffect&) const = default;
};
struct CameraFiniteEffect {
    std::variant<CameraViewBlend, CameraFocusEffect, CameraShakeEffect, CameraPunchEffect,
                 CameraFlashEffect>
        effect;
    bool operator==(const CameraFiniteEffect&) const = default;
};
struct CameraSelectionFiniteEffect {
    StageOutputOperationTarget target;
    bool operator==(const CameraSelectionFiniteEffect&) const = default;
};
struct LayoutFiniteEffect {
    LayoutOperationTarget target;
    bool operator==(const LayoutFiniteEffect&) const = default;
};
struct MaterialParameterFiniteEffect {
    MaterialParameterOperationTarget target;
    compiled::MaterialParameterValue source_value;
    compiled::MaterialParameterValue target_value;
    bool operator==(const MaterialParameterFiniteEffect&) const = default;
};
struct CinematicVideoFiniteEffect {
    PresentationOperationId id;
    PresentationOwner owner;
    AssetId video;
    compiled::CinematicAudioSource audio_source = compiled::CinematicAudioSource::Embedded;
    std::optional<AssetId> audio_asset = std::nullopt;
    double volume = 1.0;
    bool muted = false;
    compiled::CinematicBackgroundAudioMix background_audio_mix =
        compiled::CinematicBackgroundAudioMix::Pause;
    CinematicPresentationOptions presentation{};
    std::shared_ptr<const PlaybackIdentity> identity = {};
    std::vector<StageMotionControl> initial_controls = {};
    // Set when Save, Load or Rollback reconstructs this playback instead of starting it.
    std::optional<CinematicPlaybackState> restored = std::nullopt;
    bool operator==(const CinematicVideoFiniteEffect&) const = default;
};

struct CinematicPlaybackFilter {
    std::optional<PresentationOperationId> operation = std::nullopt;
    std::optional<AssetId> video = std::nullopt;
    std::optional<PresentationOwner> owner = std::nullopt;
};

struct CinematicPlaybackStatus {
    PresentationOperationId operation;
    StageMotionPosition position;
    float volume = 1.0F;
    bool muted = false;
    bool autoplay_blocked = false;
    CinematicMasterClock master_clock = CinematicMasterClock::Gameplay;
};

struct CinematicPlaybackTerminal {
    PresentationOperationId operation;
    std::shared_ptr<const PlaybackIdentity> identity;
    StageMotionPosition final_position;
    PlaybackWaitOutcomeKind outcome = PlaybackWaitOutcomeKind::Completed;
    std::optional<Diagnostic> failure = std::nullopt;
};

// Finite operation domains. The common lifecycle, revision binding, easing and
// clock are independent of the feature-specific sample.
using FinitePresentationEffect =
    std::variant<WholeStageFiniteEffect, StageNodeFiniteEffect, CameraFiniteEffect,
                 LayoutFiniteEffect, MaterialParameterFiniteEffect, CinematicVideoFiniteEffect,
                 CameraSelectionFiniteEffect>;
struct FinitePresentationOperation {
    FinitePresentationOperationCommon common;
    FinitePresentationEffect effect;
    bool operator==(const FinitePresentationOperation&) const = default;
};

struct PresentationTargetDraft {
    StageFeatureState nodes;
    std::vector<DesiredMountedLayout> layouts;
    bool operator==(const PresentationTargetDraft&) const = default;
};

struct TransitionGroupStageNodeMutation {
    StageNodeKey target;
    std::optional<DesiredStageFeature> replacement;
};
struct TransitionGroupLayoutMutation {
    LayoutOperationTarget target;
    std::optional<DesiredMountedLayout> replacement;
};
using TransitionGroupTargetMutation =
    std::variant<TransitionGroupStageNodeMutation, TransitionGroupLayoutMutation>;

[[nodiscard]] TransitionGroupStageNodeMutation stage_node_mutation(DesiredStageFeature replacement);
[[nodiscard]] TransitionGroupLayoutMutation layout_mutation(DesiredMountedLayout replacement);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PRESENTATION_OPERATION_CONTRACTS_HPP
