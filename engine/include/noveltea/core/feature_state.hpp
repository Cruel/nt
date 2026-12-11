#pragma once

#include "noveltea/core/message_realization.hpp"

#include "noveltea/core/audio_filter_parameters.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/spatial_math.hpp"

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

struct RoomVisitInstanceTag;
struct PresentationSessionTag;
struct ShellPresentationScopeTag;
using RoomVisitInstanceId = SessionSequence<RoomVisitInstanceTag>;
using PresentationSessionId = SessionSequence<PresentationSessionTag>;
using ShellPresentationScopeId = SessionSequence<ShellPresentationScopeTag>;

struct ScenePresentationOwner {
    FlowFrameId invocation;
    SceneId scene;
    auto operator<=>(const ScenePresentationOwner&) const = default;
};

struct DialoguePresentationOwner {
    FlowFrameId invocation;
    DialogueId dialogue;
    auto operator<=>(const DialoguePresentationOwner&) const = default;
};

struct CurrentRoomPresentationOwner {
    RoomVisitInstanceId visit;
    RoomId room;
    auto operator<=>(const CurrentRoomPresentationOwner&) const = default;
};

struct RoomPresentationOwner {
    RoomId room;
    auto operator<=>(const RoomPresentationOwner&) const = default;
};

struct SessionPresentationOwner {
    PresentationSessionId session;
    auto operator<=>(const SessionPresentationOwner&) const = default;
};

struct ShellPresentationOwner {
    ShellPresentationScopeId scope;
    auto operator<=>(const ShellPresentationOwner&) const = default;
};

struct ContinuousStagePresentationOwner {
    StageId stage;
    auto operator<=>(const ContinuousStagePresentationOwner&) const = default;
};

using PresentationOwner =
    std::variant<ScenePresentationOwner, DialoguePresentationOwner, CurrentRoomPresentationOwner,
                 RoomPresentationOwner, SessionPresentationOwner, ShellPresentationOwner,
                 ContinuousStagePresentationOwner>;

struct StageMountKey {
    PresentationOwner owner;
    StageMountSlotId slot;
    auto operator<=>(const StageMountKey&) const = default;
};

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

[[nodiscard]] inline bool valid_dynamic_stage_owner(const PresentationOwner& owner)
{
    return std::holds_alternative<SessionPresentationOwner>(owner) ||
           std::holds_alternative<ScenePresentationOwner>(owner) ||
           std::holds_alternative<CurrentRoomPresentationOwner>(owner) ||
           std::holds_alternative<RoomPresentationOwner>(owner);
}

enum class PresentationAuthority : std::uint8_t {
    Gameplay,
    Shell,
};

inline PresentationAuthority presentation_authority(const PresentationOwner& owner) noexcept
{
    return std::holds_alternative<ShellPresentationOwner>(owner) ? PresentationAuthority::Shell
                                                                 : PresentationAuthority::Gameplay;
}

struct CharacterActorKey {
    CharacterId character;
    auto operator<=>(const CharacterActorKey&) const = default;
};

struct RoomCastActorKey {
    RoomId room;
    RoomCastEntryId entry;
    auto operator<=>(const RoomCastActorKey&) const = default;
};

struct SceneActorKey {
    ScenePresentationOwner owner;
    ActorSlotId slot;
    auto operator<=>(const SceneActorKey&) const = default;
};

struct ScopedActorKey {
    StrongId<struct ScopedActorInstanceTag> instance;
    auto operator<=>(const ScopedActorKey&) const = default;
};

using ActorPresentationKey =
    std::variant<CharacterActorKey, RoomCastActorKey, SceneActorKey, ScopedActorKey>;

[[nodiscard]] inline StageNodeId
stage_qualified_node_id(std::string_view kind, std::span<const std::string_view> components)
{
    std::string name(kind);
    for (const auto component : components) {
        name.push_back('-');
        name += std::to_string(component.size());
        name.push_back('-');
        name.append(component);
    }
    return StageNodeId::create(std::move(name)).value();
}

template<class... Ids>
[[nodiscard]] StageNodeId stage_semantic_node(std::string_view kind, const Ids&... ids)
{
    const std::array<std::string_view, sizeof...(Ids)> components{ids.text()...};
    return stage_qualified_node_id(kind, components);
}

[[nodiscard]] inline StageNodeAddress stage_actor_address(const ActorPresentationKey& key)
{
    const auto node = std::visit(
        [](const auto& value) -> StageNodeId {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, CharacterActorKey>)
                return stage_semantic_node("character", value.character);
            else if constexpr (std::is_same_v<T, RoomCastActorKey>)
                return stage_semantic_node("cast", value.room, value.entry);
            else if constexpr (std::is_same_v<T, SceneActorKey>)
                // The Stage mount owner supplies the invocation identity.
                // Embedding a transient frame number here would invalidate saved paths.
                return stage_semantic_node("scene-actor", value.owner.scene, value.slot);
            else
                return stage_semantic_node("scoped-actor", value.instance);
        },
        key);
    return {{}, {node}};
}

[[nodiscard]] inline StageNodeAddress
stage_actor_layer_address(const ActorPresentationKey& key,
                          const CharacterPresentationLayerId& layer)
{
    auto address = stage_actor_address(key);
    address.terminal.push_back(stage_semantic_node("layer", layer));
    return address;
}

using PresentationPropInstanceId = StrongId<struct PresentationPropInstanceTag>;
using PresentationEnvironmentInstanceId = StrongId<struct PresentationEnvironmentInstanceTag>;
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

[[nodiscard]] inline MaterialParameterTarget
material_parameter_target(const MaterialOccurrence& value)
{
    return std::visit([](const auto& occurrence) -> MaterialParameterTarget { return occurrence; },
                      value);
}
[[nodiscard]] inline std::optional<MaterialOccurrence>
concrete_material_occurrence(const MaterialParameterTarget& value)
{
    return std::visit(
        [](const auto& target) -> std::optional<MaterialOccurrence> {
            if constexpr (std::is_constructible_v<MaterialOccurrence, decltype(target)>)
                return MaterialOccurrence{target};
            else
                return std::nullopt;
        },
        value);
}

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
    std::optional<compiled::AudioPanSource> pan_source;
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

using CharacterWorldLocation = compiled::CharacterInitialWorldLocation;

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
