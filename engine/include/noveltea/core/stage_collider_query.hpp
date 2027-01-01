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

private:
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
