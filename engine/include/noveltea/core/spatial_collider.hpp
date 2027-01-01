#pragma once
#ifndef NOVELTEA_CORE_SPATIAL_COLLIDER_HPP
#define NOVELTEA_CORE_SPATIAL_COLLIDER_HPP

#include "noveltea/core/planar_movement.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/strong_id.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core {

using ColliderId = StrongId<struct ColliderIdTag>;

enum class ColliderRole : std::uint8_t {
    Solid,
    Trigger,
    Containment
};

// Shapes are Node-local. Capsules and cylinders run along local Y.
enum class ColliderShapeKind : std::uint8_t {
    Rectangle, // Canvas XY
    Circle,    // Canvas XY
    Capsule,   // Canvas XY or World
    Polygon,   // Canvas XY, or World XZ extruded along Y
    Box,       // World
    Sphere,    // World
    Cylinder   // World
};

struct ColliderShape {
    ColliderShapeKind kind = ColliderShapeKind::Box;
    Vec3 center{};
    Vec3 size{};      // Rectangle (XY) and Box.
    float radius = 0; // Circle, Sphere, Capsule and Cylinder.
    float height = 0; // Capsule (with both caps) and Cylinder.
    std::vector<Vec2> points{};
    // World polygon extrusion. Both or neither; neither is unbounded.
    std::optional<float> y_min = std::nullopt;
    std::optional<float> y_max = std::nullopt;
    bool operator==(const ColliderShape&) const = default;
};

struct Collider {
    ColliderId id;
    ColliderShape shape;
    ColliderRole role = ColliderRole::Solid;
    std::uint32_t layers = 1;
    bool enabled = true;
    std::optional<std::string> tag = std::nullopt;
    bool operator==(const Collider&) const = default;
};

// Disposable Controller writes. Shape, role and tag stay fixed.
struct ColliderOverride {
    std::optional<bool> enabled = std::nullopt;
    std::optional<std::uint32_t> layers = std::nullopt; // Never zero.
    bool operator==(const ColliderOverride&) const = default;
};

inline constexpr std::size_t max_stage_node_colliders = 128;
inline constexpr std::size_t max_collider_polygon_vertices = 128;
inline constexpr float max_collider_coordinate = 1048576;

enum class ColliderSpace : std::uint8_t {
    Canvas,
    World
};

// Returns an author-facing problem, or nullopt when valid. No space means a Composition, whose
// space is known only once it is mounted.
[[nodiscard]] std::optional<std::string> collider_problem(const Collider& collider,
                                                          std::optional<ColliderSpace> space);
// True for a rotation that is not purely about Y.
[[nodiscard]] bool has_pitch_or_roll(const Quaternion& rotation) noexcept;

struct ColliderRay {
    Vec3 origin;
    Vec3 direction; // Finite and nonzero. Any length.
    double maximum_distance;
};

struct ColliderHit {
    Vec3 point;
    Vec3 normal; // Unit, in Stage space.
    double distance = 0;
};

// The evaluated transform cannot preserve the analytic shape.
struct IncompatibleColliderTransform {};
using ColliderQueryResult =
    std::variant<std::monostate, ColliderHit, IncompatibleColliderTransform>;

// Solids and triggers are filled: a ray that starts inside hits at distance 0 with the reversed
// ray direction as normal. A containment polygon is its boundary, seen from either side.
// Canvas rays must lie in XY. The transform is checked before any intersection. The normal faces
// against the ray.
[[nodiscard]] ColliderQueryResult raycast_collider(const Collider& collider, ColliderSpace space,
                                                   const Mat4& world, const ColliderRay& ray);

// A point, a sphere (a circle on Canvas), or a box along the Stage axes.
struct ColliderVolume {
    Vec3 center;
    float radius = 0; // Positive for a sphere.
    Vec3 size{};      // Positive for a box. Canvas leaves z at 0.
};

// Touching counts. Every role is filled here, containment included. The hit is the Collider point
// closest to the volume's center, its distance from that center and the normal from it toward the
// center. A center inside the Collider is its own closest point, with the normal of the nearest
// surface.
[[nodiscard]] ColliderQueryResult overlap_collider(const Collider& collider, ColliderSpace space,
                                                   const Mat4& world, const ColliderVolume& volume);

// World heights a mover occupies. Ignored on Canvas.
struct VerticalSpan {
    double low = 0, high = 0;
};

// A World box, capsule, cylinder or prism whose local Y is not vertical.
struct NonplanarCollider {};
using ColliderFootprintResult =
    std::variant<std::monostate, PlanarFootprint, IncompatibleColliderTransform, NonplanarCollider>;

// What a mover within `span` has to walk around: for spheres and upright capsules, their largest
// section inside it. Empty when the shape is above or below, or when a containment polygon does not
// admit the whole span. `elevation` is the preferred height of contacts.
[[nodiscard]] ColliderFootprintResult collider_footprint(const Collider& collider,
                                                         ColliderSpace space, const Mat4& world,
                                                         VerticalSpan span, double elevation);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SPATIAL_COLLIDER_HPP
