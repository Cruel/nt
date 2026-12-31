#pragma once
#ifndef NOVELTEA_PRESENTATION_RUNTIME_PRESENTATION_HPP
#define NOVELTEA_PRESENTATION_RUNTIME_PRESENTATION_HPP

#include "noveltea/core/line_voice_position.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/runtime/runtime_world.hpp"

#include <optional>
#include <vector>

namespace noveltea::core {

class SessionState;
struct StageProjectionTransaction;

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

struct PresentationActorModel {
    Model attachment;
    Transform alignment;
    bool operator==(const PresentationActorModel&) const = default;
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
    std::optional<PresentationActorModel> model = std::nullopt;
    double expression_weight = 1.0;
    // Present on occurrences that a speaker Expression span can cover.
    std::optional<ExpressionChannel> expression_channel = std::nullopt;
    // False on a Dialogue Stage Slot that does not follow the speaker.
    bool speaker_sync = true;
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
            else
                return stage_material_occurrence(
                    {{}, {stage_semantic_node("interactable-dynamic", occurrence.interactable)}});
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

// Resolved authoring inputs are short-lived lowering data, never part of a
// published RuntimePresentationSnapshot. Stage construction consumes these
// once; layout, audio and text state travel separately in the publication.
struct RoomVisualLoweringDraft {
    std::optional<PresentationBackground> background;
    std::optional<PresentationCamera> camera;
    std::vector<PresentationActor> actors;
    std::vector<PresentationInteractable> interactables;
    std::vector<PresentationProp> props;
    std::vector<PresentationEnvironment> environments;
    bool operator==(const RoomVisualLoweringDraft&) const = default;
};

struct PresentationLoweringDraft : RoomVisualLoweringDraft {
    RuntimePresentationSnapshot publication;
    // Spatial drops have no legacy Room bounds or placement ID.
    std::vector<ResolvedRoomInteractable> stage_drops = {};
    bool operator==(const PresentationLoweringDraft&) const = default;
};

struct RoomPresentationVisualCatalog {
    struct Placement {
        RoomPlacementId placement;
        compiled::NormalizedRect bounds{};
    };
    struct CharacterVisual {
        CharacterId character;
        CharacterPresentationProfileId profile;
        CharacterPoseId pose;
        CharacterExpressionId expression;
        std::optional<CharacterAppearanceId> appearance;
        std::optional<CharacterIdleId> idle_id;
        std::vector<PresentationActorLayer> layers;
        std::optional<compiled::CharacterIdle> idle;
        std::optional<PresentationActorModel> model = std::nullopt;
    };
    struct InteractableVisual {
        InteractableInstanceId interactable;
        std::optional<compiled::Visual> visual;
        std::optional<compiled::MaterialApplication> material_application;
        std::optional<InteractableDefinitionId> definition = std::nullopt;
    };
    struct HotspotVisual {
        compiled::HotspotRef ref;
        std::optional<AssetId> source_image;
        std::uint16_t source_width = 0;
        std::uint16_t source_height = 0;
    };

    std::vector<Placement> placements;
    std::vector<CharacterVisual> characters;
    std::vector<InteractableVisual> interactables;
    std::vector<HotspotVisual> hotspots;
};

// Resolve a Model Character using already admitted presentation resources,
// without a gameplay Project or script authority.
[[nodiscard]] Result<PresentationActorModel, Diagnostics> resolve_focused_character_model(
    const compiled::AssetResource& asset, const compiled::CharacterDefinition& character,
    const compiled::CharacterPresentationProfile& profile, const CharacterPoseId& pose,
    const CharacterExpressionId& expression, const std::optional<CharacterAppearanceId>& appearance,
    const std::optional<compiled::CharacterIdle>& idle, double expression_weight = 1.0);

[[nodiscard]] RoomPresentationVisualCatalog
build_room_presentation_visual_catalog(const runtime::RuntimeWorld& world,
                                       const RoomPresentationResolution& resolution);
[[nodiscard]] RoomPresentationVisualCatalog
build_room_presentation_visual_catalog(const CompiledProject& project,
                                       const runtime::RuntimeWorld& world,
                                       const RoomPresentationResolution& resolution);

class RoomLoweringDraftBuilder final {
public:
    // Focused preview projects hotspot geometry from its bounded visual catalog without requiring a
    // complete compiled Project.
    [[nodiscard]] static Result<PresentationLoweringDraft, Diagnostics>
    prepare(const RoomPresentationResolution& resolution,
            const RoomPresentationVisualCatalog& visuals);
    [[nodiscard]] static Result<PresentationLoweringDraft, Diagnostics>
    prepare(const CompiledProject& project, const RoomPresentationResolution& resolution,
            const RoomPresentationVisualCatalog& visuals);
};

// Turns the Global Property bindings of one output pass into literals. A binding without a
// usable value is dropped, which reveals the next parameter layer.
void bind_output_pass_properties(const CompiledProject& project, const SessionState& state,
                                 StageOutputPassSnapshot& pass);

class PresentationProjector {
public:
    [[nodiscard]] static Result<PresentationLoweringDraft, Diagnostics>
    prepare(const CompiledProject& project, const runtime::RuntimeWorld& world,
            const SessionState& state, const ResolvedRoomPresentation* room_presentation = nullptr,
            const std::vector<SceneStageRoomPresentation>* scene_stages = nullptr,
            StageProjectionTransaction* stages = nullptr, std::string_view locale = {},
            const LineVoicePosition* line_voice = nullptr);
};

} // namespace noveltea::core

#endif // NOVELTEA_PRESENTATION_RUNTIME_PRESENTATION_HPP
