#pragma once

#include "noveltea/core/spatial_stage.hpp"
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
};

struct RoomStageCatalog {
    Size reference_size;
    std::function<std::optional<Size>(const compiled::Visual&)> visual_size;
    std::function<std::optional<AssetId>(std::string_view)> texture_asset;
    std::function<const compiled::InteractablePresentation*(const InteractableInstanceId&)>
        interactable_presentation;
};

// Borrowed, already-resolved Room presentation. Explicit mounts replace the legacy Canvas.
struct RoomStageSource {
    PresentationOwner owner;
    std::optional<RoomId> room;
    const compiled::RoomDefinition* definition;
    const RuntimePresentationSnapshot& presentation;
    std::span<const RoomOverlayView> overlays;
    std::vector<RoomStageMount> mounts = {};
    bool output_visible = true;
    const RoomStageOrigins* origins = nullptr;
    const RoomStageGeometry* bounded_geometry = nullptr;
};

// The caller owns the occurrence lifetime. Failed resolution leaves the old stack intact.
class RoomStageProjection {
public:
    [[nodiscard]] static Result<StageOccurrences, Diagnostics>
    prepare(const StageOccurrences& previous, const CompiledProject& project,
            const runtime::RuntimeWorld& world, const std::vector<RoomStageSource>& rooms,
            const SpatialDefinitions& authored = {});
    [[nodiscard]] static Result<StageOccurrences, Diagnostics>
    prepare(const StageOccurrences& previous, const RoomStageCatalog& catalog,
            const std::vector<RoomStageSource>& rooms, const SpatialDefinitions& authored = {});

    // Temporary in-memory adapter: the old records supply semantic/operation metadata and
    // exact legacy geometry, while mounted nodes supply membership, visibility and ordering.
    [[nodiscard]] static Result<RuntimePresentationSnapshot, Diagnostics>
    legacy_snapshot(const MountedStage& stage, RuntimePresentationSnapshot metadata,
                    const RoomStageOrigins* origins = nullptr);

    // Resolve an admitted, live Region to the stable gameplay target. Disposable intersection
    // coordinates are deliberately not part of this boundary; replay uses the typed target.
    [[nodiscard]] static std::optional<compiled::ResolvedHotspotTarget>
    semantic_hotspot_target(const StageSnapshot& stages,
                            const RuntimePresentationSnapshot& metadata,
                            const SpatialHitResult& hit);
    [[nodiscard]] static const PresentationHotspot*
    semantic_hotspot(const StageSnapshot& stages, const RuntimePresentationSnapshot& metadata,
                     const SpatialHitResult& hit);
    // Resolve semantic instruction selectors once at the lowering boundary.
    // Finite material sampling thereafter uses only concrete Stage Node keys.
    [[nodiscard]] static std::vector<StageNodeKey>
    material_operation_nodes(const StageSnapshot& stages,
                             const RuntimePresentationSnapshot& metadata,
                             const MaterialParameterOperationTarget& target);

    [[nodiscard]] Result<void, Diagnostics> recompose(const CompiledProject& project,
                                                      const runtime::RuntimeWorld& world,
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
