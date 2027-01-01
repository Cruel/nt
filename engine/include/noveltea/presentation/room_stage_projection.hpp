#pragma once
#ifndef NOVELTEA_PRESENTATION_ROOM_STAGE_PROJECTION_HPP
#define NOVELTEA_PRESENTATION_ROOM_STAGE_PROJECTION_HPP

#include "noveltea/core/inherited_stage_camera.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/room_presentation_contracts.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"

#include <functional>

namespace noveltea::core {

struct MaterialParameterOperationTarget;

// Legacy Scene-staged records carry invocation-qualified keys. Stage keys use their
// authored identities instead; the mount already qualifies the invocation.
struct RoomStageOrigins {
    std::map<ActorPresentationKey, ActorPresentationKey> actors;
    std::map<PresentationPropKey, PresentationPropKey> props;
    std::map<PresentationEnvironmentInstanceId, PresentationEnvironmentInstanceId> environments;
};

// The focused-preview boundary has a bounded catalog instead of a complete Project.
// Both entry points supply the same immutable geometry and resource lookup contract.
struct RoomStageGeometry {
    const compiled::WorldPresentationSpace* space = nullptr;
    std::span<const compiled::RoomAnchor> anchors;
    std::span<const compiled::RoomPlacement> placements;
    std::span<const compiled::RoomHotspot> hotspots;
    std::span<const compiled::RoomOverlay> overlays;
    // Only the focused editor provides this bounded authored identity map.
    std::map<PresentationEnvironmentInstanceId, RoomEnvironmentId> authoring_environments = {};
};

struct RoomStageCatalog {
    Size reference_size;
    std::function<std::optional<Size>(const compiled::Visual&)> visual_size;
    std::function<std::optional<AssetId>(std::string_view)> texture_asset;
    std::function<const compiled::InteractablePresentation*(const InteractableInstanceId&)>
        interactable_presentation;
    // Binds live Property values to an authored Stage before its resolve hooks apply.
    std::function<void(Stage&)> bind_inputs = {};
    // The live Camera Selection of one output, or null. It replaces the resolved Camera.
    std::function<const StageNodeAddress*(const StageMountKey&, const StageOutputKey&)>
        selected_camera = {};
};

struct SharedStageRoomVisuals {
    RoomId room;
    PresentationLoweringDraft presentation;
    const compiled::RoomDefinition* configuration = nullptr;
};

struct StageCastVisual {
    StageMountSlotId mount;
    StageNodePath node;
    PresentationActor actor;
};

struct StageCastExpressionSample {
    CharacterId character;
    CharacterExpressionId expression;
    double weight;
};

[[nodiscard]] Result<std::vector<StageCastVisual>, Diagnostics>
build_stage_cast_visuals(const CompiledProject& project, const runtime::RuntimeWorld& world,
                         const SessionState& state, const PresentationOwner& owner,
                         std::span<const RoomStageResolveDraft> resolved_stages,
                         const StageCastExpressionSample* expression_sample = nullptr);

// Borrowed, already-resolved Room presentation. Explicit mounts replace the legacy Canvas.
struct RoomStageSource {
    PresentationOwner owner;
    std::optional<RoomId> room;
    const compiled::RoomDefinition* definition;
    const PresentationLoweringDraft& presentation;
    std::span<const RoomOverlayView> overlays;
    std::vector<RoomStageMount> mounts = {};
    bool output_visible = true;
    const RoomStageOrigins* origins = nullptr;
    const RoomStageGeometry* bounded_geometry = nullptr;
    std::optional<RoomVisitInstanceId> continuous_reset = std::nullopt;
    std::span<const RoomStageResolveDraft> stage_drafts = {};
    const StageDesiredState* desired_transforms = nullptr;
    std::span<const ScenePresentationOwner> inherited_overlays = {};
    std::span<const SharedStageRoomVisuals> shared_rooms = {};
    std::span<const ResolvedSubjectReachability> reachability = {};
    std::span<const ResolvedStageRegionTarget> region_targets = {};
    std::span<const StageCastVisual> stage_cast = {};
    bool background_override = false;
    bool camera_override = false;
    // Baselines of the live continuous mounts. Without them each mount is fresh.
    const InheritedStageCameraState* inherited_cameras = nullptr;
    std::optional<RoomVisitInstanceId> visit = std::nullopt;
};

// The caller owns the occurrence lifetime. Failed resolution leaves the old stack intact.
class RoomStageProjection {
public:
    [[nodiscard]] static Result<StageOccurrences, Diagnostics>
    prepare(const StageOccurrences& previous, const CompiledProject& project,
            const runtime::RuntimeWorld& world, const SessionState& state,
            const std::vector<RoomStageSource>& rooms, const SpatialDefinitions& authored = {},
            const CompositionDesiredInputs& composition_inputs = {},
            std::span<const DesiredMountedStage> desired_mounts = {});
    [[nodiscard]] static Result<StageOccurrences, Diagnostics>
    prepare(const StageOccurrences& previous, const RoomStageCatalog& catalog,
            const std::vector<RoomStageSource>& rooms, const SpatialDefinitions& authored = {},
            const CompositionDesiredInputs& composition_inputs = {},
            std::span<const DesiredMountedStage> desired_mounts = {});

    // Resolve an admitted, live Region to the stable gameplay target. Disposable intersection
    // coordinates are deliberately not part of this boundary; replay uses the typed target.
    [[nodiscard]] static std::optional<compiled::ResolvedHotspotTarget>
    semantic_hotspot_target(const StageSnapshot& stages,
                            const RuntimePresentationSnapshot& metadata,
                            const SpatialHitResult& hit);
    [[nodiscard]] static const PresentationHotspot*
    semantic_hotspot(const StageSnapshot& stages, const RuntimePresentationSnapshot& metadata,
                     const SpatialHitResult& hit);
    [[nodiscard]] Result<void, Diagnostics> recompose(const CompiledProject& project,
                                                      const runtime::RuntimeWorld& world,
                                                      const SessionState& state,
                                                      const std::vector<RoomStageSource>& rooms,
                                                      const SpatialDefinitions& authored = {});

    [[nodiscard]] const StageSnapshot& snapshot() const { return m_occurrences.snapshot(); }
    [[nodiscard]] const MountedStageNode* resolve(StageOccurrenceId id) const
    {
        return m_occurrences.resolve(id);
    }
    [[nodiscard]] const MountedStageNode* resolve(const StageNodeKey& key) const
    {
        return m_occurrences.resolve(key);
    }

private:
    StageOccurrences m_occurrences;
};

} // namespace noveltea::core

#endif // NOVELTEA_PRESENTATION_ROOM_STAGE_PROJECTION_HPP
