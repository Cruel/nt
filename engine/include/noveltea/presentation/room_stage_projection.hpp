#pragma once

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"

namespace noveltea::core {

struct RoomStageMount {
    StageMountSlotId slot;
    StageId stage;
};

// Legacy Scene-staged records carry invocation-qualified keys. Stage keys use their
// authored identities instead; the mount already qualifies the invocation.
struct RoomStageOrigins {
    std::map<ActorPresentationKey, ActorPresentationKey> actors;
    std::map<PresentationPropKey, PresentationPropKey> props;
    std::map<PresentationEnvironmentInstanceId, PresentationEnvironmentInstanceId> environments;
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
};

// The caller owns the occurrence lifetime. Failed resolution leaves the old stack intact.
class RoomStageProjection {
public:
    [[nodiscard]] static Result<StageOccurrences, Diagnostics>
    prepare(const StageOccurrences& previous, const CompiledProject& project,
            const runtime::RuntimeWorld& world, const std::vector<RoomStageSource>& rooms,
            const SpatialDefinitions& authored = {});

    // Temporary in-memory adapter: the old records supply semantic/operation metadata and
    // exact legacy geometry, while mounted nodes supply membership, visibility and ordering.
    [[nodiscard]] static Result<RuntimePresentationSnapshot, Diagnostics>
    legacy_snapshot(const MountedStage& stage, RuntimePresentationSnapshot metadata,
                    const RoomStageOrigins* origins = nullptr);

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
