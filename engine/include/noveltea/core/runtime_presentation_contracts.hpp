#pragma once

#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core {

struct StageSnapshot;

enum class PresentationRuntimeMode : std::uint8_t {
    Room,
    Flow,
    Ended
};

struct PresentationMaterialTextureOverride {
    std::string name;
    std::string source;
    bool operator==(const PresentationMaterialTextureOverride&) const = default;
};

struct PresentationMaterialTextureBinding {
    MaterialId material;
    std::string name;
    std::string source;
    bool operator==(const PresentationMaterialTextureBinding&) const = default;
};

struct PresentationBackground {
    std::optional<PresentationOwner> material_owner;
    std::optional<PropertyOwnerRef> material_property_owner;
    std::optional<AssetId> asset;
    std::optional<std::string> color;
    compiled::BackgroundFit fit = compiled::BackgroundFit::Cover;
    std::optional<MaterialId> material;
    std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
    std::vector<PresentationMaterialTextureOverride> material_texture_overrides;
    bool operator==(const PresentationBackground&) const = default;
};

struct PresentationCamera {
    compiled::WorldPresentationSpace space;
    compiled::CameraView view;
    bool operator==(const PresentationCamera&) const = default;
};

struct PresentationActorLayer {
    CharacterPresentationLayerId id;
    std::optional<std::string> role;
    std::optional<compiled::Visual> visual;
    std::optional<MaterialId> material;
    std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
    std::vector<PresentationMaterialTextureOverride> material_texture_overrides;
    compiled::Vector2 anchor;
    compiled::Vector2 offset;
    double scale = 1.0;
    bool visible = true;
    bool operator==(const PresentationActorLayer&) const = default;
};

struct PresentationActor {
    ActorPresentationKey key;
    std::optional<PresentationOwner> material_owner;
    CharacterId character;
    CharacterPresentationProfileId profile;
    CharacterPoseId pose;
    CharacterExpressionId expression;
    std::optional<CharacterAppearanceId> appearance;
    std::optional<compiled::CharacterIdle> idle;
    std::vector<compiled::CharacterAnimationClip> animation_clips;
    compiled::CharacterAutomaticAnimations automatic_animations;
    std::vector<PresentationActorLayer> layers;
    ActorLogicalPlacement placement;
    std::optional<compiled::RoomPlacementRef> room_placement;
    std::optional<compiled::NormalizedRect> room_bounds;
    PresentationPlane plane = PresentationPlane::WorldContent;
    std::int32_t order = 0;
    bool enabled = true;
    bool visible = false;
    bool presentation_complete = true;
    bool speaking = false;
    bool operator==(const PresentationActor&) const = default;
};

struct PresentationInteractable {
    InteractableInstanceId interactable;
    compiled::RoomPlacementRef placement;
    compiled::NormalizedRect bounds;
    std::optional<compiled::Visual> visual;
    std::optional<MaterialId> material;
    std::optional<PresentationOwner> material_owner;
    std::vector<PresentationMaterialTextureOverride> material_texture_overrides;
    PresentationPlane plane = PresentationPlane::WorldContent;
    std::int32_t order = 0;
    bool enabled = true;
    bool visible = true;
    std::optional<ResolvedRoomInteractableOccurrenceId> occurrence = std::nullopt;
    std::optional<InteractableDefinitionId> material_definition = std::nullopt;
    bool operator==(const PresentationInteractable&) const = default;
};

[[nodiscard]] inline StageNodeMaterialOccurrence
stage_interactable_material(const PresentationInteractable& entry)
{
    if (!entry.occurrence)
        return stage_material_occurrence(
            {{},
             {stage_semantic_node("interactable-placement", entry.interactable,
                                  entry.placement.placement_id)}});
    return std::visit(
        [](const auto& occurrence) {
            using T = std::decay_t<decltype(occurrence)>;
            if constexpr (std::is_same_v<T, RoomInteractableEntryId>)
                return stage_material_occurrence(
                    {{}, {stage_semantic_node("interactable-entry", occurrence)}});
            else if constexpr (std::is_same_v<T, DynamicRoomInteractableOccurrenceId>)
                return stage_material_occurrence(
                    {{}, {stage_semantic_node("interactable-dynamic", occurrence.interactable)}});
            else
                return stage_material_occurrence(
                    {{}, {stage_semantic_node("interactable-fallback", occurrence.interactable)}});
        },
        *entry.occurrence);
}

struct RoomPropPresentationKey {
    RoomId room;
    RoomPropId prop;
    auto operator<=>(const RoomPropPresentationKey&) const = default;
};
struct ScopedPropPresentationKey {
    PresentationPropInstanceId instance;
    auto operator<=>(const ScopedPropPresentationKey&) const = default;
};
using PresentationPropKey = std::variant<RoomPropPresentationKey, ScopedPropPresentationKey>;

[[nodiscard]] inline StageNodeMaterialOccurrence stage_prop_material(const PresentationPropKey& key)
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, RoomPropPresentationKey>)
                return stage_room_prop_material(value.room, value.prop);
            else
                return stage_prop_material(value.instance);
        },
        key);
}

struct PresentationProp {
    PresentationPropKey key;
    PresentationOwner owner;
    std::optional<PropertyOwnerRef> material_property_owner;
    std::optional<AssetId> asset;
    std::optional<MaterialId> material;
    std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
    std::vector<PresentationMaterialTextureOverride> material_texture_overrides;
    std::optional<compiled::RoomPlacementRef> placement;
    compiled::NormalizedRect bounds;
    PresentationPlane plane = PresentationPlane::WorldContent;
    std::int32_t order = 0;
    bool visible = true;
    bool operator==(const PresentationProp&) const = default;
};

struct PresentationEnvironment {
    PresentationEnvironmentInstanceId instance;
    PresentationOwner owner;
    std::optional<PropertyOwnerRef> material_property_owner;
    PresentationEnvironmentStopKey stop_key;
    std::optional<AssetId> asset;
    std::optional<compiled::Visual> visual;
    MaterialId material;
    std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
    std::vector<PresentationMaterialTextureOverride> material_texture_overrides;
    compiled::NormalizedRect bounds{0.0, 0.0, 1.0, 1.0};
    PresentationPlane plane = PresentationPlane::WorldContent;
    std::int32_t order = 0;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    compiled::Vector2 scroll_per_second{0.0, 0.0};
    double opacity = 1.0;
    bool visible = true;
    bool operator==(const PresentationEnvironment&) const = default;
};

struct PresentationLayoutStateValue {
    LayoutStateScope scope = LayoutStateScope::Session;
    std::optional<PersistableValue> value;
    bool operator==(const PresentationLayoutStateValue&) const = default;
};

struct PresentationLayoutRoomGeometry {
    compiled::NormalizedRect bounds;
    PresentationCamera camera;
    bool operator==(const PresentationLayoutRoomGeometry&) const = default;
};

struct PresentationMountedLayout {
    MountedLayoutPresentationKey key;
    PresentationOwner owner;
    LayoutId layout;
    MountedLayoutPolicy policy;
    LayoutScaleOverrides scale_overrides{};
    PresentationCompositionGroup composition_group = PresentationCompositionGroup::Interface;
    std::optional<LayoutMountOccurrenceId> occurrence;
    std::vector<LayoutResolvedInput> inputs;
    std::vector<LayoutSignalId> connected_signals;
    std::optional<LayoutStateShape> state_shape;
    std::vector<PresentationLayoutStateValue> state_values;
    std::vector<PresentationMaterialTextureBinding> material_textures;
    std::optional<TriggerContext> trigger_context;
    std::optional<PresentationLayoutRoomGeometry> room_geometry;
    bool operator==(const PresentationMountedLayout&) const = default;
};

struct PresentationTextAndChoice {
    std::optional<PresentedTextState> text;
    std::optional<ActiveChoiceState> choice;
    bool operator==(const PresentationTextAndChoice&) const = default;
};

struct PresentationDesiredAudio {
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
    bool operator==(const PresentationDesiredAudio&) const = default;
};

struct PresentationMaterialParameter {
    PresentationOwner owner;
    MaterialOccurrence occurrence;
    MaterialId material;
    std::string parameter;
    std::optional<compiled::MaterialParameterValue> value;
    std::optional<MaterialStandardFacet> standard_facet;
    MaterialClockPolicy clock = MaterialClockPolicy::Gameplay;
    bool operator==(const PresentationMaterialParameter&) const = default;
};

struct AlphaHotspotShape {
    bool operator==(const AlphaHotspotShape&) const = default;
};

struct PresentationHotspotMaterialParameter {
    std::string name;
    std::optional<compiled::MaterialParameterValue> value;
    std::optional<MaterialStandardFacet> standard_facet;
    MaterialClockPolicy clock = MaterialClockPolicy::Gameplay;
    bool operator==(const PresentationHotspotMaterialParameter&) const = default;
};

struct PresentationHotspot {
    compiled::HotspotRef ref;
    std::string label;
    bool condition_eligible = false;
    bool target_available = false;
    compiled::ResolvedHotspotTarget target;
    std::variant<AlphaHotspotShape, compiled::RectHotspotShape> shape;
    std::int32_t input_order = 0;
    compiled::HotspotHighlight highlight;
    std::optional<AssetId> source_image;
    std::uint16_t source_width = 0;
    std::uint16_t source_height = 0;
    std::optional<compiled::RoomPlacementRef> interactable_placement;
    std::optional<compiled::NormalizedRect> interactable_bounds;
    PresentationPlane owner_plane = PresentationPlane::WorldBackground;
    std::int32_t owner_order = 0;
    std::optional<compiled::CursorTarget> cursor;
    std::vector<PresentationHotspotMaterialParameter> material_parameters{};
    std::vector<PresentationMaterialTextureOverride> material_texture_overrides{};
    std::optional<ResolvedRoomInteractableOccurrenceId> interactable_occurrence = std::nullopt;
    bool operator==(const PresentationHotspot&) const = default;
};

struct RuntimePresentationSnapshot {
    PresentationSnapshotRevision revision = PresentationSnapshotRevision::from_number(0);
    PresentationRuntimeMode mode = PresentationRuntimeMode::Flow;
    std::optional<RoomId> current_room;
    std::optional<PresentationBackground> background;
    std::optional<PresentationCamera> camera;
    std::vector<PresentationActor> actors;
    std::vector<PresentationInteractable> interactables;
    std::vector<PresentationProp> props;
    std::vector<PresentationEnvironment> environments;
    std::vector<PresentationMaterialParameter> material_parameters;
    std::vector<DesiredPostprocessEffect> postprocess_effects;
    std::vector<PresentationMountedLayout> layouts;
    PresentationTextAndChoice text_and_choice;
    std::vector<PresentationOwner> active_audio_owners;
    std::vector<PresentationDesiredAudio> desired_audio;
    std::vector<PresentationHotspot> hotspots;
    // Candidate Stage structure travels with the same presentation revision
    // through mandatory asset readiness, predecessor retention and host admission.
    // RuntimeSession interns unchanged snapshots, so equality is inexpensive.
    std::shared_ptr<const StageSnapshot> stages = nullptr;
    bool operator==(const RuntimePresentationSnapshot&) const = default;
};

} // namespace noveltea::core
