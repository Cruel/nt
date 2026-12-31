#pragma once
#ifndef NOVELTEA_CORE_DOMAIN_IDS_HPP
#define NOVELTEA_CORE_DOMAIN_IDS_HPP

#include "noveltea/core/strong_id.hpp"

#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace noveltea::core {

#define NOVELTEA_DOMAIN_ID(name)                                                                   \
    struct name##Tag;                                                                              \
    using name = StrongId<name##Tag>
#define NOVELTEA_DOMAIN_LOCAL_ID(name)                                                             \
    struct name##Tag;                                                                              \
    using name = StrongId<name##Tag, StrongIdSyntax::KebabOrSnakeCase>
NOVELTEA_DOMAIN_ID(ProjectId);
NOVELTEA_DOMAIN_ID(ArchetypeId);
NOVELTEA_DOMAIN_ID(RoomId);
NOVELTEA_DOMAIN_ID(SceneId);
NOVELTEA_DOMAIN_ID(DialogueId);
NOVELTEA_DOMAIN_ID(CharacterId);
NOVELTEA_DOMAIN_ID(InteractableDefinitionId);
NOVELTEA_DOMAIN_ID(InteractableInstanceId);
NOVELTEA_DOMAIN_ID(VerbId);
NOVELTEA_DOMAIN_ID(VerbSlotId);
NOVELTEA_DOMAIN_ID(CommandResultBindingId);
NOVELTEA_DOMAIN_ID(InteractionId);
NOVELTEA_DOMAIN_ID(MapId);
NOVELTEA_DOMAIN_ID(ScriptId);
NOVELTEA_DOMAIN_ID(LayoutId);
NOVELTEA_DOMAIN_LOCAL_ID(LayoutInputId);
NOVELTEA_DOMAIN_LOCAL_ID(LayoutSignalId);
NOVELTEA_DOMAIN_LOCAL_ID(LayoutSignalFieldId);
NOVELTEA_DOMAIN_ID(AssetId);
NOVELTEA_DOMAIN_ID(AnimationId);
NOVELTEA_DOMAIN_LOCAL_ID(AnimationMotionId);
NOVELTEA_DOMAIN_ID(MaterialId);
NOVELTEA_DOMAIN_ID(FontFamilyId);
NOVELTEA_DOMAIN_ID(TextStyleId);
NOVELTEA_DOMAIN_ID(MotionTrackId);
NOVELTEA_DOMAIN_ID(AmbientMotionEntryId);
NOVELTEA_DOMAIN_ID(PropertyId);
NOVELTEA_DOMAIN_ID(TraitId);
NOVELTEA_DOMAIN_ID(FeatureId);
NOVELTEA_DOMAIN_ID(InventoryId);
NOVELTEA_DOMAIN_ID(SceneStepId);
NOVELTEA_DOMAIN_ID(SceneInputId);
NOVELTEA_DOMAIN_ID(SceneOutcomeId);
NOVELTEA_DOMAIN_ID(TransitionGroupChildId);
NOVELTEA_DOMAIN_ID(DialogueBlockId);
NOVELTEA_DOMAIN_ID(DialogueSegmentId);
NOVELTEA_DOMAIN_ID(DialogueEdgeId);
NOVELTEA_DOMAIN_ID(DialogueStageSlotId);
NOVELTEA_DOMAIN_ID(DialogueMediaSlotId);
NOVELTEA_DOMAIN_ID(DialogueCueId);
NOVELTEA_DOMAIN_ID(DialogueInterruptId);
NOVELTEA_DOMAIN_ID(DialogueInterruptRouteId);
NOVELTEA_DOMAIN_LOCAL_ID(DialogueInterruptFieldId);
NOVELTEA_DOMAIN_ID(RoomPlacementId);
NOVELTEA_DOMAIN_ID(RoomAnchorId);
NOVELTEA_DOMAIN_ID(CameraViewId);
NOVELTEA_DOMAIN_ID(RoomExitId);
NOVELTEA_DOMAIN_ID(HotspotId);
NOVELTEA_DOMAIN_ID(ActorSlotId);
NOVELTEA_DOMAIN_ID(CharacterPresentationProfileId);
NOVELTEA_DOMAIN_ID(CharacterPresentationLayerId);
NOVELTEA_DOMAIN_ID(CharacterPoseId);
NOVELTEA_DOMAIN_ID(CharacterExpressionId);
NOVELTEA_DOMAIN_ID(CharacterAppearanceId);
NOVELTEA_DOMAIN_ID(CharacterIdleId);
NOVELTEA_DOMAIN_ID(CharacterAnimationClipId);
NOVELTEA_DOMAIN_ID(CharacterGestureId);
NOVELTEA_DOMAIN_ID(CharacterGestureCueId);
NOVELTEA_DOMAIN_ID(CharacterGestureEventId);
NOVELTEA_DOMAIN_ID(RoomOverlayId);
NOVELTEA_DOMAIN_ID(RoomCastEntryId);
NOVELTEA_DOMAIN_ID(RoomInteractableEntryId);
NOVELTEA_DOMAIN_ID(RoomPropId);
NOVELTEA_DOMAIN_ID(RoomEnvironmentId);
NOVELTEA_DOMAIN_ID(PostprocessEffectInstanceId);
NOVELTEA_DOMAIN_ID(SceneBranchId);
NOVELTEA_DOMAIN_ID(SceneChoiceOptionId);
NOVELTEA_DOMAIN_ID(InteractionRuleId);
NOVELTEA_DOMAIN_ID(VerbOfferId);
NOVELTEA_DOMAIN_ID(InteractionInstructionId);
NOVELTEA_DOMAIN_ID(MapLocationId);
NOVELTEA_DOMAIN_ID(MapConnectionId);
NOVELTEA_DOMAIN_ID(StageId);
NOVELTEA_DOMAIN_ID(StageMountSlotId);
NOVELTEA_DOMAIN_ID(StageNodeId);
NOVELTEA_DOMAIN_ID(StageCastEntryId);
NOVELTEA_DOMAIN_ID(StageOutputId);
NOVELTEA_DOMAIN_ID(CompositionId);
NOVELTEA_DOMAIN_ID(PlayerProfileId);
NOVELTEA_DOMAIN_ID(UnlockId);
NOVELTEA_DOMAIN_ID(ProfilePropertyId);
#undef NOVELTEA_DOMAIN_ID

using StageNodePath = std::vector<StageNodeId>;

// Each segment is the complete path to a Composition instance within its record.
struct StageNodeAddress {
    std::vector<StageNodePath> composition_instances;
    StageNodePath terminal;
    auto operator<=>(const StageNodeAddress&) const = default;
};

// Durable identity of one Stage output. No ID means the first authored viewport, including when it
// was selected by its own ID.
struct StageOutputKey {
    std::optional<StageOutputId> id = std::nullopt;
    auto operator<=>(const StageOutputKey&) const = default;
};

enum class MotionTrackRefKind : std::uint8_t {
    Record,
    Inline
};
struct MotionTrackRef {
    MotionTrackRefKind kind = MotionTrackRefKind::Record;
    MotionTrackId id;
    auto operator<=>(const MotionTrackRef&) const = default;
};

struct RoomFeatureRef {
    RoomId room;
    FeatureId feature_id;
    auto operator<=>(const RoomFeatureRef&) const = default;
};
struct InteractableFeatureRef {
    InteractableInstanceId interactable;
    FeatureId feature_id;
    auto operator<=>(const InteractableFeatureRef&) const = default;
};
using FeatureRef = std::variant<RoomFeatureRef, InteractableFeatureRef>;

enum class PropertyOwnerKind : std::uint8_t {
    Room,
    Character,
    Interactable,
    Feature
};
using PropertyOwnerRef = std::variant<RoomId, CharacterId, InteractableInstanceId, RoomFeatureRef,
                                      InteractableFeatureRef>;
} // namespace noveltea::core

#endif // NOVELTEA_CORE_DOMAIN_IDS_HPP
