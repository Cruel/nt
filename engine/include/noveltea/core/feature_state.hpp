#pragma once
#ifndef NOVELTEA_CORE_FEATURE_STATE_HPP
#define NOVELTEA_CORE_FEATURE_STATE_HPP

#include "noveltea/core/message_realization.hpp"

#include "noveltea/core/audio_filter_parameters.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/presentation_keys.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stage_node_key.hpp"

#include <chrono>
#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace noveltea::core {

struct DesiredMountedStage {
    StageMountKey key;
    StageId stage;
    std::int32_t order = 0;
    std::optional<compiled::NormalizedRect> bounds;
    bool visible = true;
    bool admits_input = true;
    StageDuringModalActivity during_modal_activity = StageDuringModalActivity::Hide;
    std::uint64_t mount_sequence = 0;
    bool operator==(const DesiredMountedStage&) const = default;
};

[[nodiscard]] inline bool valid_stage_mount_bounds(const compiled::NormalizedRect& bounds)
{
    return bounds.x >= 0 && bounds.y >= 0 && bounds.width > 0 && bounds.height > 0 &&
           bounds.x + bounds.width <= 1 && bounds.y + bounds.height <= 1;
}

[[nodiscard]] StageNodeId stage_qualified_node_id(std::string_view kind,
                                                  std::span<const std::string_view> components);

template<class... Ids>
[[nodiscard]] StageNodeId stage_semantic_node(std::string_view kind, const Ids&... ids)
{
    const std::array<std::string_view, sizeof...(Ids)> components{ids.text()...};
    return stage_qualified_node_id(kind, components);
}

[[nodiscard]] StageNodeAddress stage_actor_address(const ActorPresentationKey& key);

[[nodiscard]] StageNodeAddress stage_actor_layer_address(const ActorPresentationKey& key,
                                                         const CharacterPresentationLayerId& layer);

using PresentationPropInstanceId = StrongId<struct PresentationPropInstanceTag>;
using PresentationEnvironmentStopKey = StrongId<struct PresentationEnvironmentStopKeyTag>;
using DesiredAudioReplacementKey = StrongId<struct DesiredAudioReplacementKeyTag>;
using ScopedLayoutInstanceId = StrongId<struct ScopedLayoutInstanceTag>;

struct ReservedLayoutMountKey {
    compiled::LayoutSlot slot;
    auto operator<=>(const ReservedLayoutMountKey&) const = default;
};

struct RoomOverlayLayoutMountKey {
    RoomId room;
    RoomOverlayId overlay;
    auto operator<=>(const RoomOverlayLayoutMountKey&) const = default;
};

struct RoomPlacementLayoutMountKey {
    RoomId room;
    RoomPlacementId placement;
    auto operator<=>(const RoomPlacementLayoutMountKey&) const = default;
};

struct ScopedLayoutMountKey {
    ScopedLayoutInstanceId instance;
    auto operator<=>(const ScopedLayoutMountKey&) const = default;
};

using MountedLayoutPresentationKey =
    std::variant<ReservedLayoutMountKey, RoomOverlayLayoutMountKey, RoomPlacementLayoutMountKey,
                 ScopedLayoutMountKey>;

using LayoutReplacementGroupId = StrongId<struct LayoutReplacementGroupTag>;

struct LayoutPresentationParent {
    PresentationOwner owner;
    MountedLayoutPresentationKey key;
    LayoutMountOccurrenceId occurrence;
    bool operator==(const LayoutPresentationParent&) const = default;
};

struct MaterialWideMaterialOccurrence {
    auto operator<=>(const MaterialWideMaterialOccurrence&) const = default;
};
struct InteractableDefinitionMaterialOccurrence {
    InteractableDefinitionId definition;
    auto operator<=>(const InteractableDefinitionMaterialOccurrence&) const = default;
};
struct StageNodeMaterialOccurrence {
    StageMountSlotId slot;
    StageNodeAddress address;
    auto operator<=>(const StageNodeMaterialOccurrence&) const = default;
};
struct InteractableMaterialOccurrence {
    InteractableInstanceId interactable;
    auto operator<=>(const InteractableMaterialOccurrence&) const = default;
};
struct LayoutMaterialOccurrence {
    MountedLayoutPresentationKey key;
    MaterialId material;
    auto operator<=>(const LayoutMaterialOccurrence&) const = default;
};
struct PostprocessMaterialOccurrence {
    PostprocessEffectInstanceId instance;
    auto operator<=>(const PostprocessMaterialOccurrence&) const = default;
};
using MaterialParameterTarget =
    std::variant<MaterialWideMaterialOccurrence, InteractableDefinitionMaterialOccurrence,
                 StageNodeMaterialOccurrence, InteractableMaterialOccurrence,
                 LayoutMaterialOccurrence, PostprocessMaterialOccurrence>;
// Concrete, realized applications. Definition/instance/material-wide selectors
// are authoring scopes, not occurrences, and cannot reach a rendering backend.
using MaterialOccurrence = std::variant<StageNodeMaterialOccurrence, LayoutMaterialOccurrence,
                                        PostprocessMaterialOccurrence>;

[[nodiscard]] MaterialParameterTarget material_parameter_target(const MaterialOccurrence& value);
[[nodiscard]] std::optional<MaterialOccurrence>
concrete_material_occurrence(const MaterialParameterTarget& value);

// Semantic authoring instructions lower at the state boundary. These helpers
// create the same addresses as the Room projection, not a second occurrence family.
[[nodiscard]] inline StageNodeMaterialOccurrence stage_material_occurrence(StageNodeAddress address)
{
    return {StageMountSlotId::create("default").value(), std::move(address)};
}
[[nodiscard]] inline StageNodeMaterialOccurrence stage_background_material()
{
    return stage_material_occurrence({{}, {StageNodeId::create("background").value()}});
}
[[nodiscard]] inline StageNodeMaterialOccurrence
stage_actor_material(const ActorPresentationKey& key, const CharacterPresentationLayerId& layer)
{
    return stage_material_occurrence(stage_actor_layer_address(key, layer));
}
[[nodiscard]] inline StageNodeMaterialOccurrence
stage_prop_material(const PresentationPropInstanceId& instance)
{
    return stage_material_occurrence({{}, {stage_semantic_node("scoped-prop", instance)}});
}
[[nodiscard]] inline StageNodeMaterialOccurrence stage_room_prop_material(const RoomId& room,
                                                                          const RoomPropId& prop)
{
    return stage_material_occurrence({{}, {stage_semantic_node("prop", room, prop)}});
}
[[nodiscard]] inline StageNodeMaterialOccurrence
stage_environment_material(const PresentationEnvironmentInstanceId& instance)
{
    return stage_material_occurrence({{}, {stage_semantic_node("environment", instance)}});
}

enum class MaterialClockPolicy : std::uint8_t {
    Gameplay,
    UnscaledPresentation,
};
enum class MaterialStandardFacet : std::uint8_t {
    OccurrenceTime,
    PaintWidth,
    PaintHeight,
    ViewportWidth,
    ViewportHeight,
    CameraZoom,
};
struct MaterialPropertyBinding {
    PropertyTargetRef target;
    PropertyId property;
    bool operator==(const MaterialPropertyBinding&) const = default;
};
struct MaterialStandardFacetBinding {
    MaterialStandardFacet facet = MaterialStandardFacet::OccurrenceTime;
    bool operator==(const MaterialStandardFacetBinding&) const = default;
};
using MaterialParameterBinding =
    std::variant<MaterialPropertyBinding, MaterialStandardFacetBinding>;
struct DesiredMaterialParameter {
    PresentationOwner owner;
    MaterialParameterTarget occurrence;
    MaterialId material;
    std::string parameter;
    std::optional<compiled::MaterialParameterValue> value;
    std::optional<MaterialParameterBinding> binding;
    MaterialClockPolicy clock = MaterialClockPolicy::Gameplay;
    bool operator==(const DesiredMaterialParameter&) const = default;
};

using MaterialSelectionTarget =
    std::variant<InteractableDefinitionMaterialOccurrence, InteractableMaterialOccurrence>;

struct DesiredMaterialSelection {
    PresentationOwner owner;
    MaterialSelectionTarget target;
    MaterialId material;
    bool operator==(const DesiredMaterialSelection&) const = default;
};

struct InteractableDefinitionMotionTarget {
    InteractableDefinitionId definition;
    auto operator<=>(const InteractableDefinitionMotionTarget&) const = default;
};
struct InteractableMotionTarget {
    InteractableInstanceId interactable;
    auto operator<=>(const InteractableMotionTarget&) const = default;
};
using MotionSelectionTarget =
    std::variant<InteractableDefinitionMotionTarget, InteractableMotionTarget>;
struct DesiredMotionSelection {
    PresentationOwner owner;
    MotionSelectionTarget target;
    AnimationMotionId motion;
    MotionPlaybackPolicy policy;
    bool operator==(const DesiredMotionSelection&) const = default;
};

inline constexpr std::size_t max_postprocess_effects_per_scope = 4;
struct DesiredPostprocessEffect {
    PostprocessEffectInstanceId instance;
    PresentationOwner owner;
    MaterialId material;
    compiled::MaterialPostprocessScope scope = compiled::MaterialPostprocessScope::World;
    std::int32_t order = 0;
    MaterialClockPolicy clock = MaterialClockPolicy::Gameplay;
    std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
    std::vector<compiled::MaterialApplicationTextureOverride> material_textures;
    bool visible = true;
    bool operator==(const DesiredPostprocessEffect&) const = default;
};

enum class LayoutStateScope : std::uint8_t {
    Visit,
    Room,
    Flow,
    Session,
};

struct LayoutVisitStateOwner {
    RoomVisitInstanceId visit;
    auto operator<=>(const LayoutVisitStateOwner&) const = default;
};
struct LayoutRoomStateOwner {
    RoomId room;
    auto operator<=>(const LayoutRoomStateOwner&) const = default;
};
struct LayoutFlowStateOwner {
    FlowFrameId flow;
    auto operator<=>(const LayoutFlowStateOwner&) const = default;
};
struct LayoutSessionStateOwner {
    PresentationSessionId session;
    auto operator<=>(const LayoutSessionStateOwner&) const = default;
};
using LayoutStateScopeOwner = std::variant<LayoutVisitStateOwner, LayoutRoomStateOwner,
                                           LayoutFlowStateOwner, LayoutSessionStateOwner>;

struct LayoutStateSlot {
    LayoutStateScopeOwner scope_owner;
    MountedLayoutPresentationKey key;
    LayoutId layout;
    PersistableValue value;
    bool operator==(const LayoutStateSlot&) const = default;
};

inline constexpr std::uint32_t max_stage_surface_axis = 8192;
inline constexpr std::uint64_t max_stage_surface_pixels = 16'777'216;

struct LayoutSurfaceSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool operator==(const LayoutSurfaceSize&) const = default;
};

[[nodiscard]] constexpr bool valid_layout_surface_size(std::uint32_t width,
                                                       std::uint32_t height) noexcept
{
    return width > 0 && height > 0 && width <= max_stage_surface_axis &&
           height <= max_stage_surface_axis &&
           std::uint64_t{width} * height <= max_stage_surface_pixels;
}

[[nodiscard]] constexpr bool valid_layout_surface_size(LayoutSurfaceSize size) noexcept
{
    return valid_layout_surface_size(size.width, size.height);
}

enum class PresentationCompositionGroup : std::uint8_t {
    World,
    Interface,
    Shell,
    Debug,
    // Derived host-only mount, never persisted in DesiredPresentationState.
    LayoutSurface,
};

struct ActorLogicalPlacement {
    compiled::ActorPosition position = compiled::ActorPosition::Center;
    compiled::Vector2 offset{0.0, 0.0};
    double scale = 1.0;
    bool operator==(const ActorLogicalPlacement&) const = default;
};

struct DesiredActorPresentation {
    ActorPresentationKey key;
    PresentationOwner owner;
    CharacterId character;
    CharacterPresentationProfileId profile;
    CharacterPoseId pose;
    CharacterExpressionId expression;
    std::optional<CharacterAppearanceId> appearance;
    std::optional<CharacterIdleId> idle;
    ActorLogicalPlacement placement;
    bool visible = false;
    bool presentation_complete = true;
    bool speaking = false;
    double expression_weight = 1.0;
    bool operator==(const DesiredActorPresentation&) const = default;
};

struct DesiredBackgroundOverride {
    PresentationOwner owner;
    compiled::BackgroundPresentation background;
    bool operator==(const DesiredBackgroundOverride&) const = default;
};

struct DesiredCameraView {
    PresentationOwner owner;
    compiled::CameraView view;
    bool operator==(const DesiredCameraView&) const = default;
};

struct DesiredPresentationProp {
    PresentationPropInstanceId instance;
    PresentationOwner owner;
    std::optional<AssetId> asset;
    std::optional<MaterialId> material;
    std::optional<compiled::RoomPlacementRef> placement;
    compiled::NormalizedRect bounds{0.0, 0.0, 0.0, 0.0};
    PresentationPlane plane = PresentationPlane::WorldContent;
    std::int32_t order = 0;
    bool visible = true;
    bool operator==(const DesiredPresentationProp&) const = default;
};

struct DesiredPresentationEnvironment {
    PresentationEnvironmentInstanceId instance;
    PresentationOwner owner;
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
    bool operator==(const DesiredPresentationEnvironment&) const = default;
};

struct LayoutFeedBinding {
    std::string port;
    StageMountKey mount;
    RenderSurfaceId surface;
    auto operator<=>(const LayoutFeedBinding&) const = default;
};

struct DesiredMountedLayout {
    MountedLayoutPresentationKey key;
    PresentationOwner owner;
    LayoutId layout;
    MountedLayoutPolicy policy;
    LayoutScaleOverrides scale_overrides{};
    PresentationCompositionGroup composition_group = PresentationCompositionGroup::Interface;
    std::optional<LayoutMountOccurrenceId> occurrence;
    std::vector<LayoutInputAssignment> inputs;
    std::vector<LayoutSignalId> connected_signals;
    std::optional<TriggerContext> trigger_context = std::nullopt;
    std::optional<LayoutPresentationParent> presentation_parent = std::nullopt;
    std::optional<LayoutReplacementGroupId> replacement_group = std::nullopt;
    // Public Controller Node of the physical Stage Mount that supplies this Mount's HUD Channel.
    std::optional<StageNodeKey> hud_controller = std::nullopt;
    // Durable camera feed port connections to public Stage Surface Outputs.
    std::vector<LayoutFeedBinding> feed_bindings = {};
    bool operator==(const DesiredMountedLayout&) const = default;
};

struct DesiredAudioInstance {
    DesiredAudioInstanceId instance;
    PresentationOwner owner;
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
    std::optional<std::uint64_t> start_ms = std::nullopt;
    bool operator==(const DesiredAudioInstance&) const = default;
};

struct AudioFilterBusTarget {
    compiled::AudioPurpose purpose;
    auto operator<=>(const AudioFilterBusTarget&) const = default;
};

struct AudioFilterInstanceTarget {
    PresentationOwner instance_owner;
    DesiredAudioInstanceId instance_id;
    auto operator<=>(const AudioFilterInstanceTarget&) const = default;
};

using AudioFilterTarget = std::variant<AudioFilterBusTarget, AudioFilterInstanceTarget>;

[[nodiscard]] inline bool filterable_audio_purpose(compiled::AudioPurpose purpose) noexcept
{
    return purpose <= compiled::AudioPurpose::SoundEffect;
}

struct DesiredAudioFilter {
    PresentationOwner owner;
    AudioFilterTarget target;
    AudioFilterKind kind;
    AudioFilterParameters params;
    bool operator==(const DesiredAudioFilter&) const = default;
};

// Publication-local transition intent, never serialized with desired state.
struct AudioFilterTransitionHint {
    AudioFilterTarget target;
    AudioFilterKind kind;
    std::optional<DesiredAudioFilter> from;
    std::optional<DesiredAudioFilter> to;
    std::uint32_t fade_ms = 0;
    bool operator==(const AudioFilterTransitionHint&) const = default;
};

// A committed drop is independent of the Drop Surface node's subsequent motion.
// Room-local mounts use the durable Room owner, continuous mounts the Stage owner.
struct StageRootDropPlacement {
    StageMountKey mount_key;
    Vec3 stage_position;
    Quaternion stage_rotation;
    float scale = 1;
    std::int32_t painter_order = 0;
    float zpos = 0;
    bool operator==(const StageRootDropPlacement&) const = default;
};

struct InteractableState {
    struct DynamicRoomOccurrence {
        RoomId room;
        std::variant<RoomPlacementId, StageRootDropPlacement> placement;
        bool operator==(const DynamicRoomOccurrence&) const = default;
    };

    InteractableInstanceId interactable;
    compiled::InteractableLocation location;
    bool enabled = true;
    bool visible = true;
    std::uint64_t quantity = 1;
    std::optional<DynamicRoomOccurrence> dynamic_room_occurrence;
};

struct CharacterWorldState {
    CharacterId character;
    CharacterWorldLocation location;
    bool enabled = true;
    bool visible = true;
    bool operator==(const CharacterWorldState&) const = default;
};

struct DialogueLineHistoryKey {
    DialogueId dialogue;
    DialogueSegmentId segment;
    auto operator<=>(const DialogueLineHistoryKey&) const = default;
};

struct DialogueChoiceHistoryKey {
    DialogueId dialogue;
    DialogueEdgeId edge;
    auto operator<=>(const DialogueChoiceHistoryKey&) const = default;
};

struct SceneTextLogOrigin {
    SceneId scene;
    SceneStepId step;
};
struct DialogueLineTextLogOrigin {
    DialogueId dialogue;
    DialogueSegmentId segment;
};
struct DialogueChoiceTextLogOrigin {
    DialogueId dialogue;
    DialogueEdgeId edge;
};
struct InteractionTextLogOrigin {
    InteractionId interaction;
    InteractionInstructionId instruction;
};
struct SystemTextLogOrigin {};
using TextLogOrigin =
    std::variant<SceneTextLogOrigin, DialogueLineTextLogOrigin, DialogueChoiceTextLogOrigin,
                 InteractionTextLogOrigin, SystemTextLogOrigin>;

enum class TextLogEntryKind : std::uint8_t {
    Line,
    Choice,
    Notification
};

struct TextLogEntry {
    TextLogEntryKind kind;
    TextLogOrigin origin;
    std::optional<CharacterId> speaker;
    std::string text;
    TextMarkup markup = TextMarkup::Plain;
    std::optional<CapturedMessageOccurrence> localized_message;
    // Session-local identity; disk saves deliberately omit it.
    std::uint64_t occurrence_id = 0;
};

struct PresentedTextState {
    std::optional<CharacterId> speaker;
    std::string text;
    TextMarkup markup = TextMarkup::Plain;
    std::optional<CapturedMessageOccurrence> localized_message;
    bool operator==(const PresentedTextState&) const = default;
};

struct SceneChoiceOptionState {
    SceneChoiceOptionId option;
    std::string label;
    bool enabled = true;
    std::optional<CapturedMessageOccurrence> localized_message;
    bool operator==(const SceneChoiceOptionState&) const = default;
};
struct SceneChoiceState {
    SceneId scene;
    SceneStepId step;
    std::optional<std::string> prompt;
    std::vector<SceneChoiceOptionState> options;
    std::optional<CapturedMessageOccurrence> localized_prompt;
    bool operator==(const SceneChoiceState&) const = default;
};

struct DialogueChoiceOptionState {
    DialogueEdgeId edge;
    std::string label;
    bool enabled = true;
    TextMarkup markup = TextMarkup::Plain;
    std::optional<CapturedMessageOccurrence> localized_message;
    bool operator==(const DialogueChoiceOptionState&) const = default;
};
struct DialogueChoiceState {
    DialogueId dialogue;
    DialogueBlockId block;
    std::vector<DialogueChoiceOptionState> options;
    bool operator==(const DialogueChoiceState&) const = default;
};

using ActiveChoiceState = std::variant<SceneChoiceState, DialogueChoiceState>;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_FEATURE_STATE_HPP
