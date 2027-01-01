#include "noveltea/core/stage_collider_query.hpp"

#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>
#include <map>

namespace noveltea::core {
namespace {
// Single precision keeps coincident faces tied when rounding differs between them.
bool nearer(const StageColliderHit& a, const StageColliderHit& b)
{
    return static_cast<float>(a.geometry.distance) < static_cast<float>(b.geometry.distance);
}
} // namespace

StageColliderQuery::StageColliderQuery(ColliderSpace space,
                                       std::span<const MountedStageNode* const> nodes)
    : m_space(space)
{
    rebuild(nodes);
}

void StageColliderQuery::rebuild(std::span<const MountedStageNode* const> nodes)
{
    // The old Nodes may already be gone, so only their occurrences are read.
    std::map<StageOccurrenceId, std::optional<Mat4>> evaluated;
    for (auto& placement : m_nodes)
        if (placement.evaluated)
            evaluated.emplace(placement.occurrence, placement.world);
    m_colliders.clear();
    m_nodes.clear();
    for (std::size_t i = 0; i < nodes.size(); ++i)
        for (const auto& attachment : nodes[i]->attachments)
            if (const auto* collider = std::get_if<Collider>(&attachment))
                m_colliders.push_back({i, collider, collider->enabled, collider->layers});
    if (m_colliders.empty())
        return;
    std::map<StageOccurrenceId, std::size_t> indices;
    m_nodes.reserve(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto occurrence = nodes[i]->occurrence;
        std::optional<std::size_t> parent;
        if (nodes[i]->parent)
            if (const auto found = indices.find(*nodes[i]->parent); found != indices.end())
                parent = found->second;
        m_nodes.push_back({nodes[i], occurrence, parent});
        if (const auto known = evaluated.find(occurrence); known != evaluated.end()) {
            m_nodes.back().evaluated = true;
            m_nodes.back().world = known->second;
        }
        indices.emplace(occurrence, i);
    }
}

void StageColliderQuery::override_collider(const StageColliderKey& key,
                                           const ColliderOverride& value)
{
    for (auto& entry : m_colliders)
        if (entry.collider->id == key.collider &&
            m_nodes[entry.node].occurrence == key.occurrence) {
            entry.enabled = value.enabled.value_or(entry.enabled);
            entry.layers = value.layers.value_or(entry.layers);
            return;
        }
}

void StageColliderQuery::invalidate_transforms(StageOccurrenceId occurrence) noexcept
{
    // Parents precede their children, and a cleared parent cannot have an evaluated child.
    for (auto& node : m_nodes)
        if (node.occurrence == occurrence || (node.parent && !m_nodes[*node.parent].evaluated))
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

template<class Use>
void StageColliderQuery::select(const ColliderFilter& filter, const WorldTransform& transform,
                                const Use& use)
{
    for (const auto& entry : m_colliders) {
        const auto& collider = *entry.collider;
        if (!entry.enabled || (entry.layers & filter.layers) == 0 ||
            (collider_role_bit(collider.role) & filter.roles) == 0)
            continue;
        const auto occurrence = m_nodes[entry.node].occurrence;
        if (std::ranges::any_of(filter.excluded, [&](const auto& key) {
                return key.occurrence == occurrence && key.collider == collider.id;
            }))
            continue;
        if (!use(entry, occurrence, world(entry.node, transform)))
            return;
    }
}

template<class Test, class Accept>
std::optional<InvalidColliderTransform>
StageColliderQuery::visit(const ColliderFilter& filter, const WorldTransform& transform,
                          const Test& test, const Accept& accept)
{
    std::optional<InvalidColliderTransform> invalid;
    select(
        filter, transform,
        [&](const Entry& entry, StageOccurrenceId occurrence, const std::optional<Mat4>& matrix) {
            const auto& collider = *entry.collider;
            const auto result = matrix ? test(collider, *matrix)
                                       : ColliderQueryResult{IncompatibleColliderTransform{}};
            if (std::holds_alternative<IncompatibleColliderTransform>(result)) {
                invalid = InvalidColliderTransform{{occurrence, collider.id}};
                return false;
            }
            if (const auto* hit = std::get_if<ColliderHit>(&result))
                accept(StageColliderHit{occurrence, &collider, entry.layers, *hit});
            return true;
        });
    return invalid;
}

StageColliderRayResult StageColliderQuery::raycast(const ColliderRay& ray,
                                                   const ColliderFilter& filter,
                                                   const WorldTransform& transform)
{
    std::optional<StageColliderHit> nearest;
    const auto invalid = visit(
        filter, transform,
        [&](const Collider& collider, const Mat4& matrix) {
            return raycast_collider(collider, m_space, matrix, ray);
        },
        [&](const StageColliderHit& hit) {
            if (!nearest || nearer(hit, *nearest))
                nearest = hit;
        });
    if (invalid)
        return *invalid;
    if (nearest)
        return *nearest;
    return std::monostate{};
}

StageColliderOverlapResult StageColliderQuery::overlap(const ColliderVolume& volume,
                                                       const ColliderFilter& filter,
                                                       const WorldTransform& transform)
{
    std::vector<StageColliderHit> hits;
    const auto invalid = visit(
        filter, transform,
        [&](const Collider& collider, const Mat4& matrix) {
            return overlap_collider(collider, m_space, matrix, volume);
        },
        [&](const StageColliderHit& hit) { hits.push_back(hit); });
    if (invalid)
        return *invalid;
    std::ranges::stable_sort(hits, nearer);
    return hits;
}

StageMovementResult StageColliderQuery::move_and_slide(const StageMovement& movement,
                                                       ColliderFilter filter,
                                                       const WorldTransform& transform)
{
    const bool canvas = m_space == ColliderSpace::Canvas;
    const auto flat = [canvas](Vec3 at) { return PlanarPoint{at.x, canvas ? at.y : at.z}; };
    const double elevation = movement.origin.y;
    const VerticalSpan span{elevation + movement.y_min, elevation + movement.y_max};
    filter.roles =
        collider_role_bit(ColliderRole::Solid) | collider_role_bit(ColliderRole::Containment);

    std::vector<PlanarFootprint> footprints;
    std::vector<StageColliderHit> sources; // Beside `footprints`.
    bool contained = false, admitted = false;
    std::optional<StageMovementResult> failure;
    select(
        filter, transform,
        [&](const Entry& entry, StageOccurrenceId occurrence, const std::optional<Mat4>& matrix) {
            const StageColliderKey key{occurrence, entry.collider->id};
            contained = contained || entry.collider->role == ColliderRole::Containment;
            auto shape =
                matrix ? collider_footprint(*entry.collider, m_space, *matrix, span, elevation)
                       : ColliderFootprintResult{IncompatibleColliderTransform{}};
            if (std::holds_alternative<IncompatibleColliderTransform>(shape))
                failure = InvalidColliderTransform{key};
            else if (std::holds_alternative<NonplanarCollider>(shape))
                failure = NonplanarStageCollider{key};
            else if (auto* footprint = std::get_if<PlanarFootprint>(&shape)) {
                admitted = admitted || footprint->containment;
                footprints.push_back(std::move(*footprint));
                sources.push_back({occurrence, entry.collider, entry.layers, {}});
            }
            return !failure;
        });
    if (failure)
        return *failure;

    StageMovementOutcome outcome{
        .position = movement.origin, .travel = {}, .remainder = movement.delta};
    if (contained && !admitted) {
        outcome.blocked = outcome.invalid_start = true;
        return outcome;
    }
    const auto moved =
        planar_move_and_slide(footprints,
                              {.origin = flat(movement.origin),
                               .delta = flat(movement.delta),
                               .radius = movement.radius,
                               .tolerance = canvas ? canvas_seam_tolerance : world_seam_tolerance,
                               .max_slides = movement.max_slides},
                              outcome.work);
    if (!moved)
        return ColliderBudgetExceeded{};
    outcome.invalid_start = moved->invalid_start;
    outcome.blocked = moved->invalid_start || !moved->contacts.empty();
    if (moved->invalid_start)
        return outcome;

    const auto raise = [canvas](PlanarPoint at, double level) {
        const auto x = static_cast<float>(at.x), y = static_cast<float>(at.y);
        return canvas ? Vec3{x, y, 0} : Vec3{x, static_cast<float>(level), y};
    };
    outcome.position = raise(moved->position, elevation);
    const auto less = [](Vec3 a, Vec3 b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; };
    outcome.travel = less(outcome.position, movement.origin);
    outcome.remainder = outcome.blocked ? less(movement.delta, outcome.travel) : Vec3{};
    for (const auto& contact : moved->contacts) {
        auto hit = sources[contact.footprint];
        hit.geometry = {raise(contact.point, footprints[contact.footprint].level),
                        raise(contact.normal, 0), contact.distance};
        outcome.contacts.push_back(hit);
    }
    return outcome;
}

} // namespace noveltea::core
