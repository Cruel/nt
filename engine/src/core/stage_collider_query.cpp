#include "noveltea/core/stage_collider_query.hpp"

#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>
#include <map>

namespace noveltea::core {

StageColliderQuery::StageColliderQuery(ColliderSpace space,
                                       std::span<const MountedStageNode* const> nodes)
    : m_space(space)
{
    for (std::size_t i = 0; i < nodes.size(); ++i)
        for (const auto& attachment : nodes[i]->attachments)
            if (const auto* collider = std::get_if<Collider>(&attachment))
                m_colliders.push_back({i, collider});
    if (m_colliders.empty())
        return;
    std::map<StageOccurrenceId, std::size_t> indices;
    m_nodes.reserve(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        std::optional<std::size_t> parent;
        if (nodes[i]->parent)
            if (const auto found = indices.find(*nodes[i]->parent); found != indices.end())
                parent = found->second;
        m_nodes.push_back({nodes[i], parent});
        indices.emplace(nodes[i]->occurrence, i);
    }
}

void StageColliderQuery::invalidate_transforms() noexcept
{
    for (auto& node : m_nodes)
        node.evaluated = false;
}

const std::optional<Mat4>& StageColliderQuery::world(std::size_t node,
                                                     const WorldTransform& transform)
{
    auto& placement = m_nodes[node];
    if (placement.evaluated)
        return placement.world;
    placement.evaluated = true;
    placement.world.reset();
    const auto* parent = &identity_matrix;
    if (placement.node->parent) {
        // Parents precede their children, so this recursion ends.
        if (!placement.parent)
            return placement.world;
        const auto& evaluated = world(*placement.parent, transform);
        if (!evaluated)
            return placement.world;
        parent = &*evaluated;
    }
    placement.world = transform(*placement.node, *parent);
    return placement.world;
}

StageColliderRayResult StageColliderQuery::raycast(const ColliderRay& ray,
                                                   const ColliderFilter& filter,
                                                   const WorldTransform& transform)
{
    std::optional<StageColliderHit> nearest;
    for (const auto& entry : m_colliders) {
        const auto& collider = *entry.collider;
        if (!collider.enabled || (collider.layers & filter.layers) == 0 ||
            (collider_role_bit(collider.role) & filter.roles) == 0)
            continue;
        const auto occurrence = m_nodes[entry.node].node->occurrence;
        if (std::ranges::any_of(filter.excluded, [&](const auto& key) {
                return key.occurrence == occurrence && key.collider == collider.id;
            }))
            continue;
        const auto& matrix = world(entry.node, transform);
        const auto result = matrix ? raycast_collider(collider, m_space, *matrix, ray)
                                   : ColliderRayResult{IncompatibleColliderTransform{}};
        if (std::holds_alternative<IncompatibleColliderTransform>(result))
            return InvalidColliderTransform{{occurrence, collider.id}};
        // Single precision keeps coincident faces tied when rounding differs between them.
        if (const auto* hit = std::get_if<ColliderRayHit>(&result);
            hit && (!nearest || static_cast<float>(hit->distance) <
                                    static_cast<float>(nearest->geometry.distance)))
            nearest = StageColliderHit{occurrence, &collider, *hit};
    }
    if (nearest)
        return *nearest;
    return std::monostate{};
}

} // namespace noveltea::core
