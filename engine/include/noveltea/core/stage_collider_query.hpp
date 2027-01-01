#pragma once
#ifndef NOVELTEA_CORE_STAGE_COLLIDER_QUERY_HPP
#define NOVELTEA_CORE_STAGE_COLLIDER_QUERY_HPP

#include "noveltea/core/spatial_collider.hpp"
#include "noveltea/core/stage_node_key.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace noveltea::core {

struct MountedStageNode;

// One Collider of one live Node occurrence. Occurrence numbers are never reused.
struct StageColliderKey {
    StageOccurrenceId occurrence;
    ColliderId collider;
    auto operator<=>(const StageColliderKey&) const = default;
};

[[nodiscard]] constexpr std::uint8_t collider_role_bit(ColliderRole role) noexcept
{
    return static_cast<std::uint8_t>(1u << static_cast<unsigned>(role));
}

struct ColliderFilter {
    std::uint32_t layers = 0xffffffffu; // Zero selects nothing.
    std::uint8_t roles = collider_role_bit(ColliderRole::Solid);
    std::vector<StageColliderKey> excluded = {};
};

struct StageColliderHit {
    StageOccurrenceId occurrence;
    const Collider* collider; // Owned by the queried Node.
    std::uint32_t layers;     // With Controller writes.
    ColliderHit geometry;
};

// A selected Collider whose evaluated transform cannot preserve its shape.
struct InvalidColliderTransform {
    StageColliderKey collider;
};
using StageColliderRayResult =
    std::variant<std::monostate, StageColliderHit, InvalidColliderTransform>;
using StageColliderOverlapResult =
    std::variant<std::vector<StageColliderHit>, InvalidColliderTransform>;

// A circle moving across the Stage plane: Canvas XY, or World XZ with a horizontal `delta`.
struct StageMovement {
    Vec3 origin;
    Vec3 delta;
    float radius;               // Positive.
    float y_min = 0, y_max = 0; // World only, ordered, from `origin.y`.
    unsigned max_slides = default_movement_slides;
};

struct StageMovementOutcome {
    Vec3 position;
    Vec3 travel;
    Vec3 remainder;
    std::vector<StageColliderHit> contacts = {}; // In the order met; distance is along the path.
    bool blocked = false;
    bool invalid_start = false;
    std::size_t work = 0; // Against `max_planar_work`.
};
struct NonplanarStageCollider {
    StageColliderKey collider;
};
struct ColliderBudgetExceeded {};

// Where a mover that cannot start at `origin` may stand, at the same height.
struct StageRecovery {
    Vec3 origin;
    float radius;               // Positive.
    double max_distance;        // Positive.
    float y_min = 0, y_max = 0; // As for `StageMovement`.
};
struct StageRecoveryOutcome {
    std::optional<Vec3> position; // `origin` when it is clear, empty when nothing is in range.
    std::size_t work = 0;         // Against `max_planar_work`.
};
using StageRecoveryResult = std::variant<StageRecoveryOutcome, InvalidColliderTransform,
                                         NonplanarStageCollider, ColliderBudgetExceeded>;
using StageMovementResult = std::variant<StageMovementOutcome, InvalidColliderTransform,
                                         NonplanarStageCollider, ColliderBudgetExceeded>;

// Colliders of one physical Stage mount. Nodes come in Stage order and must outlive this object or
// the next rebuild.
// World matrices are evaluated only for selected Colliders and kept until they are invalidated.
class StageColliderQuery final {
public:
    using WorldTransform =
        std::function<std::optional<Mat4>(const MountedStageNode&, const Mat4& parent)>;

    StageColliderQuery(ColliderSpace space, std::span<const MountedStageNode* const> nodes);

    // Takes a changed Node list. Nodes that stay keep their evaluated matrices, and overrides have
    // to be applied again.
    void rebuild(std::span<const MountedStageNode* const> nodes);
    void override_collider(const StageColliderKey& key, const ColliderOverride& value);
    // Drops the matrices of one Node and everything below it.
    void invalidate_transforms(StageOccurrenceId occurrence) noexcept;
    // The nearest hit. Equal distances keep Stage order, then Collider order.
    [[nodiscard]] StageColliderRayResult
    raycast(const ColliderRay& ray, const ColliderFilter& filter, const WorldTransform& transform);
    // Every hit, nearest to the volume's center first. Ties keep Stage order, then Collider order.
    [[nodiscard]] StageColliderOverlapResult overlap(const ColliderVolume& volume,
                                                     const ColliderFilter& filter,
                                                     const WorldTransform& transform);
    // Where the mover would end up; nothing is moved. Solids obstruct and containment holds the
    // mover inside, whatever `filter.roles`.
    [[nodiscard]] StageMovementResult move_and_slide(const StageMovement& movement,
                                                     ColliderFilter filter,
                                                     const WorldTransform& transform);
    // The valid start for `move_and_slide` nearest to `recovery.origin`, by the same Colliders.
    [[nodiscard]] StageRecoveryResult nearest_valid_position(const StageRecovery& recovery,
                                                             ColliderFilter filter,
                                                             const WorldTransform& transform);

private:
    // What obstructs or contains a mover of one height.
    struct MoverGeometry {
        std::vector<PlanarFootprint> footprints;
        std::vector<StageColliderHit> sources; // Beside `footprints`.
        bool excluded = false;                 // Containment is selected, but none at this height.
    };
    std::variant<MoverGeometry, InvalidColliderTransform, NonplanarStageCollider>
    mover_geometry(float elevation, float y_min, float y_max, ColliderFilter filter,
                   const WorldTransform& transform);

    struct Entry {
        std::size_t node;
        const Collider* collider;
        bool enabled;
        std::uint32_t layers;
    };
    struct Placement {
        const MountedStageNode* node;
        StageOccurrenceId occurrence;
        std::optional<std::size_t> parent;
        bool evaluated = false;
        std::optional<Mat4> world = std::nullopt;
    };
    // Calls `use(entry, occurrence, matrix)` for selected Colliders until it returns false.
    template<class Use>
    void select(const ColliderFilter& filter, const WorldTransform& transform, const Use& use);
    // Calls `test(collider, matrix)` for selected Colliders and `accept` for its hits.
    template<class Test, class Accept>
    std::optional<InvalidColliderTransform> visit(const ColliderFilter& filter,
                                                  const WorldTransform& transform, const Test& test,
                                                  const Accept& accept);
    const std::optional<Mat4>& world(std::size_t node, const WorldTransform& transform);

    ColliderSpace m_space;
    std::vector<Entry> m_colliders;
    std::vector<Placement> m_nodes; // Empty without Colliders.
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_COLLIDER_QUERY_HPP
