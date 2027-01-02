#include "viewport_gizmo_3d.hpp"
#include "viewport_edit_overlay.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace noveltea::editor_preview {
namespace {

constexpr float tolerance = 1e-5f;
// Proportions relative to the nominal axis-arrow radius. Keep rendering,
// hit geometry and the rotation sweep on the same dimensions.
constexpr float axis_ring_radius = .72f;
constexpr float view_ring_radius = .85f;
constexpr float axis_ring_thickness = .025f;
constexpr float view_ring_thickness = .0125f;
constexpr float plane_near = .16f;
constexpr float plane_far = .29f;
constexpr float arrow_shaft_start = .03f;
constexpr float arrow_head_base = .94f;
constexpr float arrow_tip = 1.10f;
constexpr float arrow_head_radius = .075f;
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 scaled(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
std::optional<Vec3> unit(Vec3 a)
{
    const auto length = std::sqrt(dot(a, a));
    if (!std::isfinite(length) || length <= 0)
        return std::nullopt;
    return scaled(a, 1 / length);
}
constexpr std::array<Vec3, 3> basis{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
constexpr std::array axes{EditAxis::X, EditAxis::Y, EditAxis::Z};
std::size_t axis_index(EditAxis axis)
{
    return axis == EditAxis::X || axis == EditAxis::XY || axis == EditAxis::XZ ? 0
           : axis == EditAxis::Y || axis == EditAxis::YZ                       ? 1
                                                                               : 2;
}
bool planar(EditAxis axis)
{
    return axis == EditAxis::XY || axis == EditAxis::XZ || axis == EditAxis::YZ;
}
std::size_t second_index(EditAxis axis) { return axis == EditAxis::XY ? 1 : 2; }
EditAxis plane_axis(std::size_t a, std::size_t b)
{
    if (a > b)
        std::swap(a, b);
    return a == 0 ? (b == 1 ? EditAxis::XY : EditAxis::XZ) : EditAxis::YZ;
}
bool similarity(const core::Mat4& m)
{
    const auto x = core::transform_vector(m, basis[0]);
    const auto y = core::transform_vector(m, basis[1]);
    const auto z = core::transform_vector(m, basis[2]);
    const auto length = dot(x, x);
    return std::isfinite(length) && length > 0 &&
           std::abs(dot(y, y) - length) <= tolerance * length &&
           std::abs(dot(z, z) - length) <= tolerance * length &&
           std::abs(dot(x, y)) <= tolerance * length && std::abs(dot(x, z)) <= tolerance * length &&
           std::abs(dot(y, z)) <= tolerance * length;
}
std::optional<std::array<std::size_t, 3>> signed_permutation(const core::Mat4& m)
{
    std::array<std::size_t, 3> world_to_local{};
    std::array<bool, 3> seen{};
    for (std::size_t i = 0; i < 3; ++i) {
        const auto column = unit(core::transform_vector(m, basis[i]));
        if (!column)
            return std::nullopt;
        std::size_t j = 0;
        for (; j < 3; ++j)
            if (std::abs(dot(*column, basis[j])) >= 1 - tolerance &&
                std::sqrt(dot(cross(*column, basis[j]), cross(*column, basis[j]))) <= tolerance)
                break;
        if (j == 3 || seen[j])
            return std::nullopt;
        seen[j] = true;
        world_to_local[j] = i;
    }
    return world_to_local;
}
} // namespace

std::optional<core::Mat4> authored_parent_world(const core::MountedStage& stage,
                                                const core::WorldStageOutputFrame& output,
                                                const core::MountedStageNode& node)
{
    const auto socket_joint = [&](const core::MountedStageNode& current) {
        const auto evaluated = std::ranges::find(output.evaluated_nodes, current.occurrence,
                                                 &core::EvaluatedStageNode::occurrence);
        if (evaluated == output.evaluated_nodes.end() || !evaluated->socket_joint)
            return core::identity_matrix;
        auto joint = *evaluated->socket_joint;
        if (evaluated->socket_owner && evaluated->socket_owner != current.parent) {
            const auto owner = std::ranges::find(output.evaluated_nodes, *evaluated->socket_owner,
                                                 &core::EvaluatedStageNode::occurrence);
            if (owner != output.evaluated_nodes.end())
                if (const auto local = core::local_matrix(owner->transform.local))
                    joint = core::multiply(*local, joint);
        }
        return joint;
    };
    auto world = socket_joint(node);
    auto parent = node.parent;
    std::size_t remaining = stage.nodes.size();
    while (parent) {
        if (remaining-- == 0)
            return std::nullopt;
        const auto mounted =
            std::ranges::find(stage.nodes, *parent, &core::MountedStageNode::occurrence);
        const auto evaluated = std::ranges::find(output.evaluated_nodes, *parent,
                                                 &core::EvaluatedStageNode::occurrence);
        if (mounted == stage.nodes.end() || evaluated == output.evaluated_nodes.end())
            return std::nullopt;
        const auto local = core::local_matrix(evaluated->transform.local);
        if (!local)
            return std::nullopt;
        world = core::multiply(*local, world);
        world = core::multiply(socket_joint(*mounted), world);
        parent = mounted->parent;
    }
    return world;
}

std::optional<WorldGestureFrame> world_gesture_frame(const core::Mat4& parent,
                                                     const core::Transform& local,
                                                     EditOperation operation,
                                                     std::optional<Vec3> view_axis)
{
    const auto inverse = core::inverse_affine(parent);
    if (!inverse)
        return std::nullopt;
    const auto rotation = core::local_matrix(core::Transform{.rotation = local.rotation});
    if (!rotation)
        return std::nullopt;
    const auto authored_frame = core::multiply(parent, *rotation);
    const auto axis = operation.axis == EditAxis::View && view_axis
                          ? *view_axis
                          : basis[axis_index(operation.axis)];
    WorldGestureFrame result{operation, false, axis, axis, operation.axis};
    if (operation.orientation == EditOrientation::World) {
        bool eligible = true;
        if (operation.tool == EditTool::Rotate)
            eligible = similarity(parent);
        else if (operation.tool == EditTool::Scale && operation.axis != EditAxis::Free) {
            const auto permutation =
                similarity(parent) ? signed_permutation(authored_frame) : std::nullopt;
            eligible = permutation.has_value();
            if (permutation) {
                const auto a = (*permutation)[axis_index(operation.axis)];
                result.local_scale_axis =
                    planar(operation.axis)
                        ? plane_axis(a, (*permutation)[second_index(operation.axis)])
                        : axes[a];
            }
        }
        if (!eligible) {
            result.local_fallback = true;
            result.operation.orientation = EditOrientation::Local;
        }
    }
    if (result.operation.orientation == EditOrientation::Local) {
        if (operation.axis == EditAxis::View) {
            const auto inverse_frame = core::inverse_affine(authored_frame);
            const auto direction =
                inverse_frame ? unit(core::transform_vector(*inverse_frame, axis)) : std::nullopt;
            if (!direction)
                return std::nullopt;
            result.local_rotation_axis = *direction;
            return result;
        }
        const auto direction = unit(core::transform_vector(authored_frame, axis));
        if (!direction)
            return std::nullopt;
        result.world_axis = *direction;
        if (planar(operation.axis)) {
            const auto second =
                unit(core::transform_vector(authored_frame, basis[second_index(operation.axis)]));
            if (!second)
                return std::nullopt;
            result.second_world_axis = *second;
        }
    } else if (operation.tool == EditTool::Rotate) {
        const auto direction = unit(core::transform_vector(*inverse, axis));
        if (!direction)
            return std::nullopt;
        // Rotation axes are axial vectors: conjugation by a reflection
        // reverses the handedness, without altering authored signed scales.
        const auto determinant = dot(core::transform_vector(parent, basis[0]),
                                     cross(core::transform_vector(parent, basis[1]),
                                           core::transform_vector(parent, basis[2])));
        result.local_rotation_axis = scaled(*direction, determinant < 0 ? -1.f : 1.f);
    }
    if (planar(operation.axis) && result.operation.orientation == EditOrientation::World)
        result.second_world_axis = basis[second_index(operation.axis)];
    return result;
}

namespace {
Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return add(a, scaled(b, -1)); }
constexpr float pi = std::numbers::pi_v<float>;

} // namespace

std::optional<core::Mat4> world_light_transform(const core::MountedStage& stage,
                                                const core::WorldStageOutputFrame& output,
                                                const core::MountedStageNode& node)
{
    const auto pose = std::ranges::find(output.evaluated_nodes, node.occurrence,
                                        &core::EvaluatedStageNode::occurrence);
    if (pose == output.evaluated_nodes.end())
        return std::nullopt;
    if (pose->transform.local.billboard == core::Billboard::None)
        return pose->transform.world;
    // Lights use the logical pose, never the camera-facing drawable pose.
    const auto parent = authored_parent_world(stage, output, node);
    const auto local = core::local_matrix(pose->transform.local);
    return parent && local ? std::optional{core::multiply(*parent, *local)} : std::nullopt;
}

std::optional<WorldLightMarker> world_light_marker(const core::WorldStageOutputFrame& output,
                                                   const core::Mat4& world, core::LightKind kind,
                                                   float reference_per_logical)
{
    const auto anchor = core::transform_point(world, {});
    const auto center = project_world_point(output, anchor);
    const auto camera = core::inverse_affine(output.matrices.view);
    if (!center || !camera || !std::isfinite(reference_per_logical) || reference_per_logical <= 0 ||
        output.viewport.width <= 0 || output.viewport.height <= 0)
        return std::nullopt;
    const float radius = 12.f * reference_per_logical;
    const auto& p = output.matrices.projection;
    const auto view = core::transform_point(output.matrices.view, anchor);
    const float w = p[11] * view.z + p[15];
    const float sx = 2 * radius * w / (p[0] * output.viewport.width);
    const float sy = 2 * radius * w / (p[5] * output.viewport.height);
    if (!std::isfinite(sx) || !std::isfinite(sy) || sx <= 0 || sy <= 0)
        return std::nullopt;
    WorldLightMarker result{anchor, *center, radius, sy, {}};
    const auto point = [&](Vec2 v) {
        return add(anchor, core::transform_vector(*camera, {v.x * sx, v.y * sy, 0}));
    };
    const auto edge = [&](Vec2 a, Vec2 b) { result.edges.push_back({point(a), point(b), false}); };
    const auto arc = [&](float r, float start, float end, int segments) {
        for (int i = 0; i < segments; ++i) {
            const float a = start + (end - start) * i / segments;
            const float b = start + (end - start) * (i + 1) / segments;
            edge({r * std::cos(a), r * std::sin(a)}, {r * std::cos(b), r * std::sin(b)});
        }
    };
    switch (kind) {
    case core::LightKind::Hemisphere:
        arc(.85f, 0, pi, 12);
        arc(.85f, pi, 2 * pi, 12);
        edge({-.85f, 0}, {.85f, 0});
        break;
    case core::LightKind::Directional:
        for (float y : {-.45f, 0.f, .45f}) {
            edge({-.8f, y}, {.8f, y});
            edge({.8f, y}, {.45f, y + .25f});
            edge({.8f, y}, {.45f, y - .25f});
        }
        break;
    case core::LightKind::Point:
        arc(.45f, 0, 2 * pi, 16);
        for (int i = 0; i < 8; ++i) {
            const float a = i * pi / 4;
            edge({.65f * std::cos(a), .65f * std::sin(a)}, {std::cos(a), std::sin(a)});
        }
        break;
    case core::LightKind::Spot:
        edge({0, .85f}, {-.8f, -.5f});
        edge({0, .85f}, {.8f, -.5f});
        edge({-.8f, -.5f}, {.8f, -.5f});
        edge({0, .85f}, {0, -.5f});
        break;
    }
    return result;
}

std::optional<float> pick_world_light_marker(const core::WorldStageOutputFrame& output,
                                             const WorldLightMarker& marker,
                                             const core::SpatialRay& ray, Vec2 pointer)
{
    if (std::hypot(pointer.x - marker.center.x, pointer.y - marker.center.y) > marker.radius)
        return std::nullopt;
    // The icon lies in the view-space plane through the evaluated light origin.
    const auto origin = core::transform_point(output.matrices.view, ray.origin);
    const auto direction = core::transform_vector(output.matrices.view, ray.direction);
    if (std::abs(direction.z) < tolerance)
        return std::nullopt;
    const float t =
        (core::transform_point(output.matrices.view, marker.anchor).z - origin.z) / direction.z;
    if (!std::isfinite(t) || t < ray.minimum_distance || t > ray.maximum_distance)
        return std::nullopt;
    return t;
}

ParticleEmitterGizmoParams particle_emitter_gizmo_params(const core::ParticleEmitter& emitter)
{
    ParticleEmitterGizmoParams params;
    for (const auto& override : emitter.process_material.parameters) {
        const auto* literal =
            std::get_if<core::compiled::MaterialApplicationLiteralSource>(&override.source);
        if (!literal)
            continue;
        if (override.name == "u_emissionShape") {
            if (const auto* i = std::get_if<std::int64_t>(&literal->value))
                params.shape = static_cast<int>(std::clamp<std::int64_t>(*i, 0, 5));
            else if (const auto* d = std::get_if<double>(&literal->value))
                params.shape = static_cast<int>(std::clamp<double>(std::round(*d), 0.0, 5.0));
        } else if (override.name == "u_emissionSize") {
            if (const auto* v = std::get_if<std::array<double, 3>>(&literal->value))
                params.size = {static_cast<float>((*v)[0]), static_cast<float>((*v)[1]),
                               static_cast<float>((*v)[2])};
        } else if (override.name == "u_direction") {
            if (const auto* v = std::get_if<std::array<double, 3>>(&literal->value))
                params.direction = {static_cast<float>((*v)[0]), static_cast<float>((*v)[1]),
                                    static_cast<float>((*v)[2])};
        }
    }
    return params;
}

std::vector<WorldLightWireEdge> collider_wireframe(const core::Collider& collider,
                                                   core::ColliderSpace space,
                                                   const core::Mat4& world)
{
    std::vector<WorldLightWireEdge> edges;
    const auto& shape = collider.shape;
    const auto center = shape.center;
    const auto edge = [&](Vec3 a, Vec3 b, bool dashed = false) {
        const auto place = [&](Vec3 p) {
            return core::transform_point(world, {p.x + center.x, p.y + center.y, p.z + center.z});
        };
        edges.push_back({place(a), place(b), dashed});
    };
    constexpr float pi = std::numbers::pi_v<float>;
    // An arc around `origin` from axis u toward axis v.
    const auto arc = [&](Vec3 origin, Vec3 u, Vec3 v, float from, float to) {
        const int segments = std::max(1, static_cast<int>(std::lround((to - from) / (pi / 16))));
        const auto at = [&](int i) {
            const float angle = from + (to - from) * static_cast<float>(i) / segments;
            const float c = std::cos(angle) * shape.radius, s = std::sin(angle) * shape.radius;
            return Vec3{origin.x + u.x * c + v.x * s, origin.y + u.y * c + v.y * s,
                        origin.z + u.z * c + v.z * s};
        };
        for (int i = 0; i < segments; ++i)
            edge(at(i), at(i + 1));
    };
    constexpr Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    const bool canvas = space == core::ColliderSpace::Canvas;
    const float hx = shape.size.x / 2, hy = shape.size.y / 2, hz = shape.size.z / 2;
    const auto outline = [&](const std::vector<Vec3>& points) {
        for (std::size_t i = 0; i < points.size(); ++i)
            edge(points[i], points[(i + 1) % points.size()]);
    };
    using Kind = core::ColliderShapeKind;
    switch (shape.kind) {
    case Kind::Rectangle:
        outline({{-hx, -hy, 0}, {hx, -hy, 0}, {hx, hy, 0}, {-hx, hy, 0}});
        break;
    case Kind::Box:
        for (const float side : {-hz, hz})
            outline({{-hx, -hy, side}, {hx, -hy, side}, {hx, hy, side}, {-hx, hy, side}});
        for (const auto& [px, py] : {Vec2{-hx, -hy}, Vec2{hx, -hy}, Vec2{hx, hy}, Vec2{-hx, hy}})
            edge({px, py, -hz}, {px, py, hz});
        break;
    case Kind::Circle:
        arc({}, x, y, 0, 2 * pi);
        break;
    case Kind::Sphere:
        arc({}, x, y, 0, 2 * pi);
        arc({}, y, z, 0, 2 * pi);
        arc({}, z, x, 0, 2 * pi);
        break;
    case Kind::Capsule:
    case Kind::Cylinder: {
        const bool capsule = shape.kind == Kind::Capsule;
        const float half =
            capsule ? std::max(0.f, shape.height / 2 - shape.radius) : shape.height / 2;
        const float r = shape.radius;
        if (!canvas)
            for (const float end : {-half, half})
                arc({0, end, 0}, x, z, 0, 2 * pi);
        for (const Vec3 side : {x, z}) {
            if (canvas && side == z)
                continue;
            edge({side.x * r, -half, side.z * r}, {side.x * r, half, side.z * r});
            edge({-side.x * r, -half, -side.z * r}, {-side.x * r, half, -side.z * r});
            if (capsule) {
                arc({0, half, 0}, side, y, 0, pi);
                arc({0, -half, 0}, side, y, pi, 2 * pi);
            }
        }
        break;
    }
    case Kind::Polygon: {
        if (canvas) {
            std::vector<Vec3> points;
            for (const auto& point : shape.points)
                points.push_back({point.x, point.y, 0});
            outline(points);
            break;
        }
        // Long enough to read as open-ended without leaving every view.
        constexpr float open_reach = 10;
        const bool open = !shape.y_min || !shape.y_max;
        const float low = open ? -open_reach : *shape.y_min;
        const float high = open ? open_reach : *shape.y_max;
        const auto levels = open ? std::vector<float>{0} : std::vector<float>{low, high};
        for (const float level : levels) {
            std::vector<Vec3> points;
            for (const auto& point : shape.points)
                points.push_back({point.x, level, point.y});
            outline(points);
        }
        for (const auto& point : shape.points)
            edge({point.x, low, point.y}, {point.x, high, point.y}, open);
        break;
    }
    }
    return edges;
}

std::vector<WorldLightWireEdge> particle_emitter_wireframe(const core::Mat4& world,
                                                           const ParticleEmitterGizmoParams& params,
                                                           float direction_length)
{
    std::vector<WorldLightWireEdge> edges;
    const auto edge = [&](Vec3 a, Vec3 b, bool dashed = false) {
        const auto wa = core::transform_point(world, a);
        const auto wb = core::transform_point(world, b);
        if (wa != wb)
            edges.push_back({wa, wb, dashed});
    };
    const auto ring = [&](Vec3 a, Vec3 b, float radius, int segments) {
        if (radius <= 0.f)
            return;
        for (int i = 0; i < segments; ++i) {
            const float t0 = 2.f * pi * static_cast<float>(i) / static_cast<float>(segments);
            const float t1 = 2.f * pi * static_cast<float>(i + 1) / static_cast<float>(segments);
            edge(add(scaled(a, radius * std::cos(t0)), scaled(b, radius * std::sin(t0))),
                 add(scaled(a, radius * std::cos(t1)), scaled(b, radius * std::sin(t1))));
        }
    };
    const float sx = std::max(0.f, params.size.x);
    const float sy = std::max(0.f, params.size.y);
    const float sz = std::max(0.f, params.size.z);
    const float max_dim = std::max({sx, sy, sz, 0.f});
    const float arrow_len = std::max(direction_length, 0.25f * max_dim);
    const float head = arrow_len * 0.22f;

    switch (std::clamp(params.shape, 0, 5)) {
    case 0: { // Point
        const float r = std::max(arrow_len * 0.25f, 0.05f);
        edge({-r, 0, 0}, {r, 0, 0});
        edge({0, -r, 0}, {0, r, 0});
        edge({0, 0, -r}, {0, 0, r});
        break;
    }
    case 1: { // Box
        const Vec3 h{sx * 0.5f, sy * 0.5f, sz * 0.5f};
        std::array<Vec3, 8> corners;
        for (int i = 0; i < 8; ++i)
            corners[i] = {i & 1 ? h.x : -h.x, i & 2 ? h.y : -h.y, i & 4 ? h.z : -h.z};
        for (int i = 0; i < 8; ++i)
            for (int bit : {1, 2, 4})
                if ((i ^ bit) > i)
                    edge(corners[i], corners[i ^ bit]);
        break;
    }
    case 2: // Circle (XY)
        ring({1, 0, 0}, {0, 1, 0}, sx * 0.5f, 32);
        break;
    case 3: { // Sphere
        const float r = sx * 0.5f;
        ring({1, 0, 0}, {0, 1, 0}, r, 32);
        ring({1, 0, 0}, {0, 0, 1}, r, 32);
        ring({0, 1, 0}, {0, 0, 1}, r, 32);
        break;
    }
    case 4: { // Edge (X)
        const float hx = sx * 0.5f;
        const float tick = std::max(arrow_len * 0.12f, 0.05f);
        edge({-hx, 0, 0}, {hx, 0, 0});
        edge({-hx, -tick, 0}, {-hx, tick, 0});
        edge({hx, -tick, 0}, {hx, tick, 0});
        break;
    }
    case 5: { // Mask texture rect (XY, dashed)
        const float hx = sx * 0.5f;
        const float hy = sy * 0.5f;
        const std::array<Vec3, 4> corners{{{-hx, -hy, 0}, {hx, -hy, 0}, {hx, hy, 0}, {-hx, hy, 0}}};
        for (std::size_t i = 0; i < 4; ++i)
            edge(corners[i], corners[(i + 1) % 4], true);
        edge(corners[0], corners[2], true);
        edge(corners[1], corners[3], true);
        break;
    }
    }

    // Primary emission direction arrow (matches particle-process-standard default +Y).
    const auto dir = unit(params.direction).value_or(Vec3{0, 1, 0});
    const auto helper = std::abs(dir.z) < 0.9f ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
    const auto side = unit(cross(helper, dir)).value_or(Vec3{1, 0, 0});
    const auto up = cross(dir, side);
    const auto tip = scaled(dir, arrow_len);
    const auto base = scaled(dir, arrow_len - head);
    edge({}, tip);
    for (const auto& radial : {side, scaled(side, -1.f), up, scaled(up, -1.f)})
        edge(tip, add(base, scaled(radial, head * 0.5f)));
    return edges;
}

std::vector<WorldLightWireEdge> world_light_wireframe(const core::Mat4& world,
                                                      const core::Light& light, float icon_radius)
{
    const auto anchor = core::transform_point(world, {});
    // Match lighting's normalized transformed -Z; node scale does not change range.
    const auto z = unit(core::transform_vector(world, {0, 0, -1})).value_or(Vec3{0, 0, -1});
    const auto up = core::transform_vector(world, {0, 1, 0});
    const auto x = unit(cross(z, up)).value_or(Vec3{1, 0, 0});
    const auto y = cross(x, z);
    const auto point = [&](Vec3 p) {
        return add(anchor, add(scaled(x, p.x), add(scaled(y, p.y), scaled(z, p.z))));
    };
    std::vector<WorldLightWireEdge> edges;
    const auto edge = [&](Vec3 a, Vec3 b, bool dashed = false) {
        if (a != b)
            edges.push_back({point(a), point(b), dashed});
    };
    const auto ring = [&](Vec3 center, Vec3 a, Vec3 b, float radius, int segments,
                          float start = 0.f, float end = 2 * pi) {
        const auto at = [&](int i) {
            const float angle = start + (end - start) * i / segments;
            return add(center, add(scaled(a, radius * std::cos(angle)),
                                   scaled(b, radius * std::sin(angle))));
        };
        for (int i = 0; i < segments; ++i)
            edge(at(i), at(i + 1));
    };
    switch (light.kind) {
    case core::LightKind::Hemisphere:
        // Hemisphere irradiance is aligned to global Y, not the node rotation.
        // The selected billboard icon supplies the two arcs instead.
        break;
    case core::LightKind::Directional: {
        const float length = 4 * icon_radius;
        edge({}, {0, 0, length});
        for (const auto side : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}})
            edge({0, 0, length}, add(scaled(side, icon_radius), {0, 0, length - icon_radius}));
        if (light.cast_shadows) {
            const float e = light.shadow_extent;
            std::array<Vec3, 8> corners;
            for (int i = 0; i < 8; ++i)
                corners[i] = {i & 1 ? e : -e, i & 2 ? e : -e,
                              i & 4 ? light.shadow_far : light.shadow_near};
            for (int i = 0; i < 8; ++i)
                for (int bit : {1, 2, 4})
                    if ((i ^ bit) > i)
                        edge(corners[i], corners[i ^ bit], true);
        }
        break;
    }
    case core::LightKind::Point:
        ring({}, basis[0], basis[1], light.range, 32);
        ring({}, basis[0], basis[2], light.range, 32);
        ring({}, basis[1], basis[2], light.range, 32);
        break;
    case core::LightKind::Spot:
        for (const float degrees : {light.inner_cone_angle_deg, light.outer_cone_angle_deg}) {
            const float angle = degrees * pi / 180;
            const float radius = light.range * std::sin(angle);
            const float depth = light.range * std::cos(angle);
            if (radius > 0)
                ring({0, 0, depth}, basis[0], basis[1], radius, 24);
            for (int i = 0; i < (radius > 0 ? 4 : 1); ++i) {
                const float a = i * pi / 2;
                edge({}, {radius * std::cos(a), radius * std::sin(a), depth});
            }
        }
        break;
    }
    return edges;
}

namespace {

void face(EditorGizmoMesh& mesh, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Color color)
{
    const auto normal = unit(cross(sub(b, a), sub(c, a)));
    if (!normal)
        return;
    const auto base = static_cast<std::uint16_t>(mesh.vertices.size());
    for (auto p : {a, b, c, d})
        mesh.vertices.push_back({p, *normal, color});
    for (int i : {0, 1, 2, 0, 2, 3})
        mesh.indices.push_back(static_cast<std::uint16_t>(base + i));
}

void box(EditorGizmoMesh& mesh, Vec3 center, Vec3 x, Vec3 y, Vec3 z, Color color)
{
    std::array<Vec3, 8> p;
    for (int i = 0; i < 8; ++i)
        p[i] = add(center, add(scaled(x, i & 1 ? 1 : -1),
                               add(scaled(y, i & 2 ? 1 : -1), scaled(z, i & 4 ? 1 : -1))));
    for (auto f : std::array<std::array<int, 4>, 6>{
             {{0, 4, 6, 2}, {1, 3, 7, 5}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 2, 3, 1}, {4, 5, 7, 6}}})
        face(mesh, p[f[0]], p[f[1]], p[f[2]], p[f[3]], color);
}

void sphere(EditorGizmoMesh& mesh, Vec3 center, float radius, Color color)
{
    constexpr int latitudes = 8, longitudes = 16;
    for (int i = 0; i <= latitudes; ++i) {
        const float latitude = pi * i / latitudes;
        for (int j = 0; j < longitudes; ++j) {
            const float longitude = 2 * pi * j / longitudes;
            const Vec3 normal{std::sin(latitude) * std::cos(longitude), std::cos(latitude),
                              std::sin(latitude) * std::sin(longitude)};
            mesh.vertices.push_back({add(center, scaled(normal, radius)), normal, color});
        }
    }
    for (int i = 0; i < latitudes; ++i)
        for (int j = 0; j < longitudes; ++j) {
            const auto a = i * longitudes + j, b = i * longitudes + (j + 1) % longitudes;
            if (i != 0)
                for (auto index : {a, b, a + longitudes})
                    mesh.indices.push_back(static_cast<std::uint16_t>(index));
            if (i + 1 != latitudes)
                for (auto index : {b, b + longitudes, a + longitudes})
                    mesh.indices.push_back(static_cast<std::uint16_t>(index));
        }
}

std::array<Vec3, 2> perpendiculars(Vec3 direction)
{
    const auto tangent = *unit(cross(direction, std::abs(direction.y) < .9f ? basis[1] : basis[0]));
    return {tangent, cross(direction, tangent)};
}

void cylinder(EditorGizmoMesh& mesh, Vec3 start, Vec3 end, float r0, float r1, Color color)
{
    const auto direction = unit(sub(end, start));
    if (!direction)
        return;
    const auto [u, v] = perpendiculars(*direction);
    constexpr int segments = 12;
    for (int i = 0; i < segments; ++i) {
        const auto radial = [&](int j) {
            const float a = 2 * pi * j / segments;
            return add(scaled(u, std::cos(a)), scaled(v, std::sin(a)));
        };
        const auto a = radial(i), b = radial(i + 1);
        face(mesh, add(start, scaled(a, r0)), add(start, scaled(b, r0)), add(end, scaled(b, r1)),
             add(end, scaled(a, r1)), color);
        face(mesh, start, add(start, scaled(b, r0)), add(start, scaled(a, r0)), start, color);
        if (r1 > 0)
            face(mesh, end, add(end, scaled(a, r1)), add(end, scaled(b, r1)), end, color);
    }
}

void ring(EditorGizmoMesh& mesh, Vec3 pivot, Vec3 normal, Vec3 view, float radius, float thickness,
          bool full, Color color, std::vector<GizmoHandle::Capsule>* capsules = nullptr)
{
    auto [u, v] = perpendiculars(normal);
    if (!full) {
        const auto projected = sub(view, scaled(normal, dot(view, normal)));
        if (dot(projected, projected) > 1e-8f) {
            u = *unit(projected);
            v = cross(normal, u);
        }
    }
    constexpr int segments = 48, sides = 8;
    const float start = full ? 0 : -pi / 2, sweep = full ? 2 * pi : pi;
    const auto base = static_cast<std::uint16_t>(mesh.vertices.size());
    const int rows = full ? segments : segments + 1;
    for (int i = 0; i < rows; ++i) {
        const float a = start + sweep * i / segments;
        const auto radial = add(scaled(u, std::cos(a)), scaled(v, std::sin(a)));
        for (int j = 0; j < sides; ++j) {
            const float b = 2 * pi * j / sides;
            const auto tube_normal = add(scaled(radial, std::cos(b)), scaled(normal, std::sin(b)));
            mesh.vertices.push_back(
                {add(pivot, add(scaled(radial, radius), scaled(tube_normal, thickness))),
                 tube_normal, color});
        }
    }
    const auto index = [&](int i, int j) {
        return static_cast<std::uint16_t>(base + (i % rows) * sides + j % sides);
    };
    for (int i = 0; i < segments; ++i)
        for (int j = 0; j < sides; ++j)
            for (const auto k : {index(i, j), index(i + 1, j), index(i + 1, j + 1), index(i, j),
                                 index(i + 1, j + 1), index(i, j + 1)})
                mesh.indices.push_back(k);
    if (capsules) {
        const auto center = [&](int i) {
            const float a = start + sweep * i / segments;
            return add(pivot, scaled(add(scaled(u, std::cos(a)), scaled(v, std::sin(a))), radius));
        };
        for (int i = 0; i < segments; ++i)
            capsules->push_back({center(i), center(i + 1), thickness});
    }
}

std::optional<float> triangle_hit(const core::SpatialRay& ray, Vec3 a, Vec3 b, Vec3 c)
{
    const auto ab = sub(b, a), ac = sub(c, a), p = cross(ray.direction, ac);
    const auto determinant = dot(ab, p);
    // Relative degeneracy threshold keeps picking independent of camera zoom.
    const auto area = std::sqrt(dot(ab, ab) * dot(ac, ac));
    if (std::abs(determinant) <= 1e-7f * area)
        return std::nullopt;
    const auto t = sub(ray.origin, a);
    const float u = dot(t, p) / determinant;
    const auto q = cross(t, ab);
    const float v = dot(ray.direction, q) / determinant;
    const float depth = dot(ac, q) / determinant;
    if (u < 0 || v < 0 || u + v > 1 || !std::isfinite(depth) || depth < ray.minimum_distance ||
        depth > ray.maximum_distance)
        return std::nullopt;
    return depth;
}

std::optional<float> capsule_hit(const core::SpatialRay& ray, const GizmoHandle::Capsule& capsule)
{
    const auto segment = sub(capsule.b, capsule.a), offset = sub(ray.origin, capsule.a);
    const float length = dot(segment, segment), sd = dot(segment, ray.direction);
    const float so = dot(segment, offset), rd = dot(ray.direction, offset);
    const float a = length - sd * sd, b = length * rd - so * sd;
    const float c =
        length * dot(offset, offset) - so * so - capsule.radius * capsule.radius * length;
    float nearest = std::numeric_limits<float>::infinity();
    const auto accept = [&](float t) {
        if (std::isfinite(t) && t >= ray.minimum_distance && t <= ray.maximum_distance)
            nearest = std::min(nearest, t);
    };
    const float discriminant = b * b - a * c;
    if (a > length * 1e-7f && discriminant >= 0) {
        for (float sign : {-1.f, 1.f}) {
            const float t = (-b + sign * std::sqrt(discriminant)) / a;
            const float y = so + t * sd;
            if (y >= 0 && y <= length)
                accept(t);
        }
    }
    for (const auto endpoint : {capsule.a, capsule.b}) {
        const auto o = sub(ray.origin, endpoint);
        const float p = dot(o, ray.direction);
        const float q = p * p - dot(o, o) + capsule.radius * capsule.radius;
        if (q >= 0) {
            accept(-p - std::sqrt(q));
            accept(-p + std::sqrt(q));
        }
    }
    return std::isfinite(nearest) ? std::optional{nearest} : std::nullopt;
}

bool sphere_hit(const core::SpatialRay& ray, const GizmoHandle::Sphere& shape)
{
    // Closest point on the admitted ray segment; also handles a near plane
    // cutting the interior of the proxy.
    const auto offset = sub(shape.center, ray.origin);
    const float depth =
        std::clamp(dot(offset, ray.direction), ray.minimum_distance, ray.maximum_distance);
    const auto closest = sub(offset, scaled(ray.direction, depth));
    const float radius = shape.radius * 1.0001f;
    return dot(closest, closest) <= radius * radius;
}

bool cone_hit(const core::SpatialRay& ray, const GizmoHandle::Cone& shape)
{
    const auto span = sub(shape.base, shape.tip);
    const auto axis = unit(span);
    if (!axis)
        return false;
    const float height = std::sqrt(dot(span, span));
    const auto origin = sub(ray.origin, shape.tip);
    const float z = dot(origin, *axis), dz = dot(ray.direction, *axis);
    const auto radial = sub(origin, scaled(*axis, z));
    const auto dr = sub(ray.direction, scaled(*axis, dz));
    float lo = ray.minimum_distance, hi = ray.maximum_distance;
    if (std::abs(dz) < 1e-7f) {
        if (z < 0 || z > height)
            return false;
    } else {
        const float a = -z / dz, b = (height - z) / dz;
        lo = std::max(lo, std::min(a, b));
        hi = std::min(hi, std::max(a, b));
    }
    if (lo > hi)
        return false;
    // Test the minimum of the finite cone's implicit quadratic on the
    // ray interval. This includes caps and tangent/inside cases.
    const double slope = static_cast<double>(shape.radius) * 1.0001 / height;
    const double k = slope * slope;
    const double a = dot(dr, dr) - k * dz * dz;
    const double b = dot(radial, dr) - k * z * dz;
    const double c = dot(radial, radial) - k * z * z;
    const auto f = [&](double t) { return (a * t + 2 * b) * t + c; };
    const auto minimum =
        a > 0 ? std::clamp(-b / a, static_cast<double>(lo), static_cast<double>(hi)) : lo;
    return std::min({f(lo), f(hi), f(minimum)}) <= 1e-6 * shape.radius * shape.radius;
}

bool ring_band_hit(const core::SpatialRay& ray, const GizmoHandle::RingBand& ring)
{
    const auto offset = sub(ray.origin, ring.center);
    const float z = dot(offset, ring.normal), dz = dot(ray.direction, ring.normal);
    // A polygon chord cuts slightly inside the inner circular boundary.
    // Include that sagitta in the conservative annular proxy.
    const float thickness = ring.thickness * 1.0001f + ring.radius * (1 - std::cos(pi / 48));
    float lo = ray.minimum_distance, hi = ray.maximum_distance;
    if (std::abs(dz) < 1e-7f) {
        if (std::abs(z) > thickness)
            return false;
    } else {
        const float a = (-thickness - z) / dz, b = (thickness - z) / dz;
        lo = std::max(lo, std::min(a, b));
        hi = std::min(hi, std::max(a, b));
    }
    if (lo > hi)
        return false;
    // Intersect the ray-plane band, including its finite tube thickness.
    // Refine against the mesh's front hemisphere below.
    const auto radial = sub(offset, scaled(ring.normal, z));
    const auto direction = sub(ray.direction, scaled(ring.normal, dz));
    const float dd = dot(direction, direction);
    const auto r2 = [&](float t) {
        const auto p = add(radial, scaled(direction, t));
        return dot(p, p);
    };
    const auto closest = dd > 1e-12f ? std::clamp(-dot(radial, direction) / dd, lo, hi) : lo;
    const float inner = std::max(0.f, ring.radius - thickness);
    const float outer = ring.radius + thickness;
    return r2(closest) <= outer * outer && std::max(r2(lo), r2(hi)) >= inner * inner;
}

bool shape_hit(const core::SpatialRay& ray, const GizmoHandle::HitShape& shape)
{
    return std::visit(
        [&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, GizmoHandle::Sphere>)
                return sphere_hit(ray, value);
            else if constexpr (std::is_same_v<T, GizmoHandle::Capsule>) {
                // The shaft's round capsule bounds the inscribed polygonal
                // cylinder. Use the endpoint spheres for near-clip interiors.
                return capsule_hit(ray, value).has_value() ||
                       sphere_hit(ray, {value.a, value.radius}) ||
                       sphere_hit(ray, {value.b, value.radius});
            } else if constexpr (std::is_same_v<T, GizmoHandle::Cone>)
                return cone_hit(ray, value);
            else if constexpr (std::is_same_v<T, GizmoHandle::Quad>) {
                const auto& c = value.corners;
                return triangle_hit(ray, c[0], c[1], c[2]).has_value() ||
                       triangle_hit(ray, c[0], c[2], c[3]).has_value();
            } else
                return ring_band_hit(ray, value);
        },
        shape);
}
} // namespace

bool valid_world_gizmo_style(const WorldGizmoStyle& style)
{
    const auto within = [](float value, float low, float high) {
        return std::isfinite(value) && value >= low && value <= high;
    };
    return within(style.radius, 36, 200) && within(style.thickness, .25f, 2.5f) &&
           within(style.opacity, .25f, 1) && within(style.pick_tolerance, 0, .25f);
}

bool valid_world_viewport_style(const WorldViewportStyle& style)
{
    const auto& selection = style.selection;
    const auto color = [](Color c) {
        return c.a == 1 && std::ranges::all_of(std::array{c.r, c.g, c.b}, [](float v) {
                   return std::isfinite(v) && v >= 0 && v <= 1;
               });
    };
    return valid_world_gizmo_style(style.gizmo) &&
           (selection.mode == EditorSelectionStyle::Silhouette ||
            selection.mode == EditorSelectionStyle::Bounds ||
            selection.mode == EditorSelectionStyle::Both) &&
           std::isfinite(selection.outline_width) && selection.outline_width >= 1 &&
           selection.outline_width <= 10 && color(selection.editable) && color(selection.read_only);
}

float world_gizmo_reference_radius(Rect viewport, float reference_per_logical,
                                   const WorldGizmoStyle& style)
{
    if (!valid_world_gizmo_style(style) || !std::isfinite(reference_per_logical) ||
        reference_per_logical <= 0)
        return 0;
    // The user's nominal radius is authoritative. Small outputs clip the
    // gizmo instead of silently reducing its configured size.
    if (!std::isfinite(viewport.width) || !std::isfinite(viewport.height) || viewport.width <= 0 ||
        viewport.height <= 0)
        return 0;
    const auto radius = style.radius * reference_per_logical;
    return std::isfinite(radius) ? radius : 0;
}

std::optional<core::WorldStageOutputFrame>
world_gizmo_projection(const core::WorldStageOutputFrame& output, Vec3 pivot)
{
    if (!project_world_point(output, pivot))
        return std::nullopt;
    return core::WorldStageOutputFrame{output.stage,
                                       output.camera,
                                       output.viewport,
                                       output.admits_input,
                                       output.projection,
                                       output.camera_world,
                                       output.matrices,
                                       {},
                                       {},
                                       {}};
}

namespace {
// A perspective handle may grow toward the eye. Uniformly reduce its world
// size about the pivot when necessary, without changing its projected axis.
void fit_perspective_handle(GizmoHandle& handle, const core::WorldStageOutputFrame& output,
                            Vec3 pivot, float limit)
{
    const auto* perspective = std::get_if<core::Perspective3D>(&output.projection);
    if (!perspective)
        return;
    const auto clip = core::multiply(output.matrices.projection, output.matrices.view);
    const auto homogeneous = [&](Vec3 p, int row, bool point) {
        return static_cast<double>(clip[row]) * p.x + static_cast<double>(clip[row + 4]) * p.y +
               static_cast<double>(clip[row + 8]) * p.z + (point ? clip[row + 12] : 0.);
    };
    const double w = homogeneous(pivot, 3, true);
    const double x = homogeneous(pivot, 0, true) / w;
    const double y = homogeneous(pivot, 1, true) / w;
    double scale = 1;
    for (const auto& vertex : handle.mesh.vertices) {
        const auto d = sub(vertex.position, pivot);
        const double dw = homogeneous(d, 3, false);
        const double dx = (homogeneous(d, 0, false) - x * dw) * output.viewport.width / (2 * w);
        const double dy = (homogeneous(d, 1, false) - y * dw) * output.viewport.height / (2 * w);
        // Projected reach at scale s is s * hypot(dx, dy) / (1 + s * dw/w).
        const double denominator = std::hypot(dx, dy) - limit * dw / w;
        if (denominator > limit)
            scale = std::min(scale, limit / denominator);
        // Even a perfectly camera-aligned axis must not cross the eye.
        if (dw < 0)
            scale = std::min(scale, (w - .5 * perspective->near_clip) / -dw);
    }
    if (scale >= 1)
        return;
    const float factor = static_cast<float>(scale);
    const auto point = [&](Vec3 p) { return add(pivot, scaled(sub(p, pivot), factor)); };
    for (auto& vertex : handle.mesh.vertices)
        vertex.position = point(vertex.position);
    const auto capsule = [&](GizmoHandle::Capsule& shape) {
        shape.a = point(shape.a);
        shape.b = point(shape.b);
        shape.radius *= factor;
    };
    for (auto& shape : handle.grazing_capsules)
        capsule(shape);
    for (auto& shape : handle.hit_shapes)
        std::visit(
            [&](auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, GizmoHandle::Capsule>)
                    capsule(value);
                else if constexpr (std::is_same_v<T, GizmoHandle::Cone>) {
                    value.base = point(value.base);
                    value.tip = point(value.tip);
                    value.radius *= factor;
                } else if constexpr (std::is_same_v<T, GizmoHandle::Quad>) {
                    for (auto& corner : value.corners)
                        corner = point(corner);
                } else {
                    value.center = point(value.center);
                    value.radius *= factor;
                    if constexpr (std::is_same_v<T, GizmoHandle::RingBand>)
                        value.thickness *= factor;
                }
            },
            shape);
    if (handle.operation.tool == EditTool::Rotate)
        handle.operation.reference_radius *= factor;
}
} // namespace

std::vector<GizmoHandle> world_gizmo(const core::WorldStageOutputFrame& output, Vec3 pivot,
                                     const core::Mat4& parent, const core::Transform& local,
                                     EditOperation operation, const WorldGizmoStyle& style,
                                     float reference_per_logical, bool group)
{
    operation.reference_radius =
        world_gizmo_reference_radius(output.viewport, reference_per_logical, style);
    if (!std::isfinite(operation.reference_radius) || operation.reference_radius <= 0)
        return {};
    const auto clip = core::multiply(output.matrices.projection, output.matrices.view);
    const float w = clip[3] * pivot.x + clip[7] * pivot.y + clip[11] * pivot.z + clip[15];
    if (!project_world_point(output, pivot) || output.viewport.height <= 0 ||
        std::abs(output.matrices.projection[5]) < tolerance)
        return {};
    // The admitted reference radius is frozen in the operation for rotation math.
    const float size = 2 * operation.reference_radius * w /
                       (output.viewport.height * std::abs(output.matrices.projection[5]));
    if (!std::isfinite(size) || size <= 0)
        return {};
    const auto normal = unit(core::transform_vector(output.camera_world, {0, 0, 1}));
    if (!normal)
        return {};
    const auto view = std::holds_alternative<core::Perspective3D>(output.projection)
                          ? unit(sub(core::transform_point(output.camera_world, {}), pivot))
                          : normal;
    if (!view)
        return {};
    std::vector<GizmoHandle> result;
    const std::array<Color, 3> colors{{{1, .25f, .25f, 1}, {.25f, 1, .35f, 1}, {.3f, .55f, 1, 1}}};
    const auto add_handle = [&](EditTool tool, EditAxis axis, int priority,
                                bool enabled = true) -> GizmoHandle& {
        result.push_back({{tool, axis, operation.orientation, true, operation.reference_radius},
                          {},
                          priority,
                          enabled});
        result.back().projection_pivot = pivot;
        result.back().pick_padding =
            style.pick_tolerance == 0 ? 0
                                      : std::max(3 * reference_per_logical,
                                                 style.pick_tolerance * operation.reference_radius);
        return result.back();
    };
    const auto linear = [&](EditTool tool) {
        std::array<Vec3, 3> directions{};
        for (std::size_t i = 0; i < 3; ++i) {
            const auto frame =
                world_gesture_frame(parent, local, {tool, axes[i], operation.orientation});
            if (!frame)
                return;
            const auto direction = frame->world_axis;
            directions[i] = direction;
            if (operation.axis != EditAxis::Free && operation.axis != axes[i])
                continue;
            // Draw the positive axis at every angle. Only picking is gated
            // when its projection is too short for a reliable gesture.
            const bool enabled = 1 - std::abs(dot(direction, *view)) > .00973193f;
            auto color = colors[i];
            auto& handle = add_handle(tool, axes[i], 4 + static_cast<int>(i), enabled);
            const auto at = [&](float t) { return add(pivot, scaled(direction, t * size)); };
            cylinder(handle.mesh, at(arrow_shaft_start),
                     at(tool == EditTool::Scale ? .81f : arrow_head_base + .005f),
                     .025f * size * style.thickness, .025f * size * style.thickness, color);
            handle.first_pick_index = handle.mesh.indices.size();
            if (tool == EditTool::Scale) {
                const auto [u, v] = perpendiculars(direction);
                box(handle.mesh, at(.9f), scaled(direction, .10f * size),
                    scaled(u, .075f * size * style.thickness),
                    scaled(v, .075f * size * style.thickness), color);
                handle.hit_shapes.emplace_back(
                    GizmoHandle::Sphere{at(.9f), size * std::hypot(.10f, .107f * style.thickness)});
            } else {
                cylinder(handle.mesh, at(arrow_head_base), at(arrow_tip),
                         arrow_head_radius * size * style.thickness, 0, color);
                handle.hit_shapes.emplace_back(
                    GizmoHandle::Cone{at(arrow_head_base), at(arrow_tip),
                                      arrow_head_radius * size * style.thickness});
            }
        }
        if (operation.axis == EditAxis::Free) {
            if (tool != EditTool::Pivot)
                for (auto [a, b] :
                     std::array<std::array<std::size_t, 2>, 3>{{{0, 1}, {0, 2}, {1, 2}}}) {
                    const auto n = unit(cross(directions[a], directions[b]));
                    if (!n)
                        continue;
                    const bool enabled = std::abs(dot(*n, *view)) > .15f;
                    const auto axis = plane_axis(a, b);
                    // The plane is perpendicular to the omitted axis.
                    // Use that axis's hue, not a blend of the other two.
                    const Color color = colors[3 - a - b];
                    const auto corner = [&](float x, float y) {
                        return add(pivot, add(scaled(directions[a], x * size),
                                              scaled(directions[b], y * size)));
                    };
                    auto& handle =
                        add_handle(tool, axis, 1 + (a == 0 ? static_cast<int>(b) - 1 : 2), enabled);
                    face(handle.mesh, corner(plane_near, plane_near), corner(plane_far, plane_near),
                         corner(plane_far, plane_far), corner(plane_near, plane_far), color);
                    // A zero normal is the editor shader's flat/unlit material.
                    for (auto& vertex : handle.mesh.vertices)
                        vertex.normal = {};
                    handle.hit_shapes.emplace_back(GizmoHandle::Quad{
                        {corner(plane_near, plane_near), corner(plane_far, plane_near),
                         corner(plane_far, plane_far), corner(plane_near, plane_far)}});
                }
            // Pivot mode retains its explicit pivot handle. Move and Scale
            // use direct object manipulation for unconstrained gestures.
            if (tool == EditTool::Pivot) {
                auto& center = add_handle(tool, EditAxis::Free, 0);
                center.mesh.foremost = true;
                const float radius = .10f * size * style.thickness;
                sphere(center.mesh, pivot, radius, {1, 1, 1, 1});
                center.hit_shapes.emplace_back(GizmoHandle::Sphere{pivot, radius});
            }
            if (group && tool == EditTool::Scale) {
                auto& center = add_handle(tool, EditAxis::Free, 0);
                center.mesh.foremost = true;
                const float radius = .075f * size * style.thickness;
                box(center.mesh, pivot, {radius, 0, 0}, {0, radius, 0}, {0, 0, radius},
                    {1, 1, 1, 1});
                center.hit_shapes.emplace_back(GizmoHandle::Sphere{pivot, radius * std::sqrt(3.f)});
            }
        }
    };
    if (operation.tool == EditTool::Move || operation.tool == EditTool::Select)
        linear(EditTool::Move);
    if (operation.tool == EditTool::Pivot)
        linear(EditTool::Pivot);
    if (operation.tool == EditTool::Scale)
        linear(EditTool::Scale);
    if (operation.tool == EditTool::Rotate || operation.tool == EditTool::Select) {
        for (std::size_t i = 0; i < 3; ++i) {
            if (operation.axis != EditAxis::Free && operation.axis != axes[i])
                continue;
            const auto frame = world_gesture_frame(
                parent, local, {EditTool::Rotate, axes[i], operation.orientation});
            if (!frame)
                continue;
            auto& handle = add_handle(EditTool::Rotate, axes[i], 4 + static_cast<int>(i));
            const float facing = std::abs(dot(frame->world_axis, *view));
            const float thickness = size * axis_ring_thickness * style.thickness;
            // Every axis ring is a single camera-facing semicircle, even
            // at face-on alignment. Only the view-axis roll ring is full.
            ring(handle.mesh, pivot, frame->world_axis, *view, size * axis_ring_radius, thickness,
                 false, colors[i], facing < .05f ? &handle.grazing_capsules : nullptr);
            handle.hit_shapes.emplace_back(GizmoHandle::RingBand{
                pivot, frame->world_axis, size * axis_ring_radius, thickness});
        }
        if (operation.axis == EditAxis::Free) {
            // The view ring is a camera-parallel circle at the pivot depth.
            // Its nominal screen radius is independent of camera angle and
            // off-axis position; never fit it to the perspective axis arcs.
            auto& handle = add_handle(EditTool::Rotate, EditAxis::View, 7);
            const float radius = size * view_ring_radius;
            const float thickness = size * view_ring_thickness * style.thickness;
            ring(handle.mesh, pivot, *normal, *normal, radius, thickness, true,
                 {.75f, .75f, .75f, .45f});
            for (auto& vertex : handle.mesh.vertices)
                vertex.normal = {};
            handle.hit_shapes.emplace_back(
                GizmoHandle::RingBand{pivot, *normal, radius, thickness});
        }
    }
    for (auto& handle : result) {
        if (handle.operation.axis != EditAxis::View) {
            const float limit = handle.operation.tool == EditTool::Rotate
                                    ? view_ring_radius - view_ring_thickness * style.thickness
                                    : arrow_tip;
            fit_perspective_handle(handle, output, pivot, limit * operation.reference_radius);
        }
        for (auto& vertex : handle.mesh.vertices)
            vertex.color.a *= style.opacity;
    }
    return result;
}

std::vector<GizmoPickEdge> world_gizmo_pick_edges(const GizmoHandle& handle,
                                                  const core::WorldStageOutputFrame& scene_output)
{
    const auto projection = handle.projection_pivot
                                ? world_gizmo_projection(scene_output, *handle.projection_pivot)
                                : std::nullopt;
    if (handle.projection_pivot && !projection)
        return {};
    const auto& output = projection ? *projection : scene_output;
    const auto& mesh = handle.mesh;
    std::vector<std::optional<Vec2>> projected;
    projected.reserve(mesh.vertices.size());
    const auto clip = core::multiply(output.matrices.projection, output.matrices.view);
    const auto clip_w = [&](Vec3 p) {
        return clip[3] * p.x + clip[7] * p.y + clip[11] * p.z + clip[15];
    };
    for (const auto& vertex : mesh.vertices) {
        const auto p = vertex.position;
        const auto xyz = core::transform_point(clip, p);
        const float w = clip_w(p);
        if (!std::isfinite(w) || w <= 1e-6f || !std::isfinite(xyz.x) || !std::isfinite(xyz.y) ||
            !std::isfinite(xyz.z) || xyz.z < -w || xyz.z > w)
            projected.push_back(std::nullopt);
        else
            projected.push_back(
                Vec2{output.viewport.x + (xyz.x / w + 1) * output.viewport.width / 2,
                     output.viewport.y + (1 - xyz.y / w) * output.viewport.height / 2});
    }
    std::vector<GizmoPickEdge> edges;
    edges.reserve(mesh.indices.size() - handle.first_pick_index);
    for (std::size_t i = handle.first_pick_index; i + 2 < mesh.indices.size(); i += 3)
        for (std::size_t j = 0; j < 3; ++j) {
            const auto a = mesh.indices[i + j], b = mesh.indices[i + (j + 1) % 3];
            const auto wa = mesh.vertices[a].position, wb = mesh.vertices[b].position;
            std::array<float, 2> parameters{0, 1};
            const auto segment = projected[a] && projected[b]
                                     ? std::optional{std::array{*projected[a], *projected[b]}}
                                     : project_world_segment(output, wa, wb, &parameters);
            if (segment) {
                const auto first = add(wa, scaled(sub(wb, wa), parameters[0]));
                const auto last = add(wa, scaled(sub(wb, wa), parameters[1]));
                edges.push_back({*segment, {first, last}, {clip_w(first), clip_w(last)}});
            }
        }
    return edges;
}

std::optional<EditOperation> pick_world_gizmo(std::span<const GizmoHandle> handles,
                                              const core::WorldStageOutputFrame& scene_output,
                                              Vec2 pointer)
{
    if (handles.empty())
        return std::nullopt;
    const auto& pivot = handles.front().projection_pivot;
    const auto projection = pivot ? world_gizmo_projection(scene_output, *pivot) : std::nullopt;
    if (pivot && !projection)
        return std::nullopt;
    const auto& output = projection ? *projection : scene_output;
    const auto admitted_ray =
        core::camera_ray(output.projection, output.camera_world, output.viewport, pointer);
    if (!admitted_ray)
        return std::nullopt;
    const auto& ray = *admitted_ray;
    const GizmoHandle* best = nullptr;
    float nearest = std::numeric_limits<float>::infinity();
    for (const auto& handle : handles) {
        if (!handle.enabled)
            continue;
        const auto consider = [&](std::optional<float> depth) {
            if (!depth)
                return;
            const float epsilon = 1e-5f * std::max(1.f, std::abs(*depth));
            if (!best || (handle.mesh.foremost && !best->mesh.foremost) ||
                (handle.mesh.foremost == best->mesh.foremost &&
                 (*depth < nearest - epsilon ||
                  (std::abs(*depth - nearest) <= epsilon && handle.priority < best->priority)))) {
                nearest = *depth;
                best = &handle;
            }
        };
        if (!handle.hit_shapes.empty() &&
            !std::ranges::any_of(handle.hit_shapes,
                                 [&](const auto& shape) { return shape_hit(ray, shape); }))
            continue;
        for (std::size_t i = handle.first_pick_index; i + 2 < handle.mesh.indices.size(); i += 3) {
            const auto& mesh = handle.mesh;
            consider(triangle_hit(ray, mesh.vertices[mesh.indices[i]].position,
                                  mesh.vertices[mesh.indices[i + 1]].position,
                                  mesh.vertices[mesh.indices[i + 2]].position));
        }
    }
    if (best)
        return best->operation;

    // Only consider forgiving regions after all visible interactive triangles.
    // Distances are measured in the fitted output's screen coordinates, not
    // world units; the same conversion supplies each handle's padding.
    float nearest_screen = std::numeric_limits<float>::infinity();
    for (const auto& handle : handles) {
        if (!handle.enabled)
            continue;
        const auto consider = [&](float distance, float depth) {
            if (!std::isfinite(distance) || !std::isfinite(depth) ||
                distance > handle.pick_padding || depth < ray.minimum_distance ||
                depth > ray.maximum_distance)
                return;
            constexpr float screen_epsilon = 1e-4f;
            const float depth_epsilon = 1e-5f * std::max(1.f, std::abs(depth));
            if (!best || distance < nearest_screen - screen_epsilon ||
                (std::abs(distance - nearest_screen) <= screen_epsilon &&
                 (depth < nearest - depth_epsilon || (std::abs(depth - nearest) <= depth_epsilon &&
                                                      handle.priority < best->priority)))) {
                nearest_screen = distance;
                nearest = depth;
                best = &handle;
            }
        };
        for (const auto& capsule : handle.grazing_capsules)
            if (const auto depth = capsule_hit(ray, capsule))
                consider(0, *depth);
        if (handle.pick_padding <= 0)
            continue;
        for (const auto& edge : world_gizmo_pick_edges(handle, output)) {
            const auto [wa, wb] = edge.world;
            const auto [start, end] = edge.screen;
            if (pointer.x < std::min(start.x, end.x) - handle.pick_padding ||
                pointer.x > std::max(start.x, end.x) + handle.pick_padding ||
                pointer.y < std::min(start.y, end.y) - handle.pick_padding ||
                pointer.y > std::max(start.y, end.y) + handle.pick_padding)
                continue;
            const float dx = end.x - start.x, dy = end.y - start.y;
            const float length = dx * dx + dy * dy;
            const float t =
                length > 0
                    ? std::clamp(((pointer.x - start.x) * dx + (pointer.y - start.y) * dy) / length,
                                 0.f, 1.f)
                    : 0.f;
            const float distance =
                std::hypot(pointer.x - start.x - t * dx, pointer.y - start.y - t * dy);
            // Screen interpolation is not affine in world space for perspective.
            // Recover the point on the clipped 3D edge before comparing depth.
            const float denominator = std::lerp(edge.clip_w[1], edge.clip_w[0], t);
            if (denominator <= 0)
                continue;
            const float world_t = t * edge.clip_w[0] / denominator;
            const float depth =
                dot(sub(add(wa, scaled(sub(wb, wa), world_t)), ray.origin), ray.direction);
            consider(distance, depth);
        }
    }
    return best ? std::optional{best->operation} : std::nullopt;
}

std::vector<Rect> world_gizmo_hit_regions(const GizmoHandle& handle,
                                          const core::WorldStageOutputFrame& scene_output,
                                          float reference_per_logical)
{
    const auto projection = handle.projection_pivot
                                ? world_gizmo_projection(scene_output, *handle.projection_pivot)
                                : std::nullopt;
    if (handle.projection_pivot && !projection)
        return {};
    const auto& output = projection ? *projection : scene_output;
    const auto viewport = output.viewport;
    if (!std::isfinite(reference_per_logical) || reference_per_logical <= 0 ||
        viewport.width <= 0 || viewport.height <= 0)
        return {};
    const float step = reference_per_logical;
    const auto rows_float = std::ceil(viewport.height / step);
    // Diagnostic work is bounded independently of the authored reference size.
    const auto columns_float = std::ceil(viewport.width / step);
    if (!std::isfinite(rows_float) || rows_float > 16384 || !std::isfinite(columns_float) ||
        columns_float > 16384)
        return {};
    const auto row_count = static_cast<std::size_t>(rows_float);
    using Interval = std::array<float, 2>;
    std::vector<std::vector<Interval>> rows(row_count);
    const auto scan = [&](float min_y, float max_y, const auto& sample) {
        if (!std::isfinite(min_y) || !std::isfinite(max_y))
            return;
        const auto first = static_cast<std::size_t>(std::clamp(
            std::floor((min_y - viewport.y) / step), 0.f, static_cast<float>(row_count)));
        const auto last = static_cast<std::size_t>(
            std::clamp(std::ceil((max_y - viewport.y) / step), 0.f, static_cast<float>(row_count)));
        for (auto row = first; row < last; ++row) {
            const float y = viewport.y + (static_cast<float>(row) + .5f) * step;
            if (const auto interval = sample(y)) {
                const auto lo = std::max((*interval)[0], viewport.x);
                const auto hi = std::min((*interval)[1], viewport.x + viewport.width);
                if (hi > lo)
                    rows[row].push_back({lo, hi});
            }
        }
    };
    const auto polygon = [&](std::span<const Vec2> points) {
        if (points.size() < 3)
            return;
        const auto [lo, hi] = std::ranges::minmax(points, {}, &Vec2::y);
        scan(lo.y, hi.y, [&](float y) -> std::optional<Interval> {
            float left = std::numeric_limits<float>::infinity(), right = -left;
            for (std::size_t i = 0; i < points.size(); ++i) {
                const auto a = points[i], b = points[(i + 1) % points.size()];
                if (y < std::min(a.y, b.y) || y >= std::max(a.y, b.y))
                    continue;
                const auto x = std::lerp(a.x, b.x, (y - a.y) / (b.y - a.y));
                left = std::min(left, x);
                right = std::max(right, x);
            }
            return right > left ? std::optional{Interval{left, right}} : std::nullopt;
        });
    };
    const auto disc = [&](Vec2 center, float radius) {
        scan(center.y - radius, center.y + radius, [&](float y) -> std::optional<Interval> {
            const float dy = y - center.y;
            const float width_squared = radius * radius - dy * dy;
            if (width_squared <= 0)
                return std::nullopt;
            const float width = std::sqrt(width_squared);
            return Interval{center.x - width, center.x + width};
        });
    };

    // Clip triangles in homogeneous camera depth before perspective division.
    // The scanline union includes their interiors, not just tessellation edges.
    using ClipPoint = std::array<float, 4>;
    const auto matrix = core::multiply(output.matrices.projection, output.matrices.view);
    std::vector<ClipPoint> vertices;
    vertices.reserve(handle.mesh.vertices.size());
    for (const auto& vertex : handle.mesh.vertices) {
        const auto p = vertex.position;
        const auto xyz = core::transform_point(matrix, p);
        vertices.push_back({xyz.x, xyz.y, xyz.z,
                            matrix[3] * p.x + matrix[7] * p.y + matrix[11] * p.z + matrix[15]});
    }
    for (std::size_t i = handle.first_pick_index; i + 2 < handle.mesh.indices.size(); i += 3) {
        std::array<ClipPoint, 8> clipped{vertices[handle.mesh.indices[i]],
                                         vertices[handle.mesh.indices[i + 1]],
                                         vertices[handle.mesh.indices[i + 2]]};
        std::size_t count = 3;
        for (const auto plane : {0, 1, 2}) {
            const auto distance = [plane](ClipPoint p) {
                return plane == 0 ? p[3] - 1e-6f : plane == 1 ? p[3] + p[2] : p[3] - p[2];
            };
            std::array<ClipPoint, 8> next{};
            std::size_t next_count = 0;
            for (std::size_t j = 0; j < count; ++j) {
                const auto a = clipped[j], b = clipped[(j + 1) % count];
                const auto da = distance(a), db = distance(b);
                if (da >= 0)
                    next[next_count++] = a;
                if ((da >= 0) != (db >= 0)) {
                    ClipPoint crossing;
                    const auto t = da / (da - db);
                    for (std::size_t k = 0; k < crossing.size(); ++k)
                        crossing[k] = std::lerp(a[k], b[k], t);
                    next[next_count++] = crossing;
                }
            }
            clipped = next;
            count = next_count;
        }
        std::array<Vec2, 8> projected{};
        std::size_t projected_count = 0;
        for (std::size_t j = 0; j < count; ++j) {
            const auto p = clipped[j];
            if (p[3] > 0)
                projected[projected_count++] = {viewport.x + (p[0] / p[3] + 1) * viewport.width / 2,
                                                viewport.y +
                                                    (1 - p[1] / p[3]) * viewport.height / 2};
        }
        polygon(std::span(projected).first(projected_count));
    }
    const auto padding = handle.enabled ? handle.pick_padding : 0.f;
    if (padding > 0)
        for (const auto& edge : world_gizmo_pick_edges(handle, output)) {
            const auto [a, b] = edge.screen;
            const auto length = std::hypot(b.x - a.x, b.y - a.y);
            if (length > 0) {
                const Vec2 n{-(b.y - a.y) * padding / length, (b.x - a.x) * padding / length};
                const std::array<Vec2, 4> rectangle{{{a.x + n.x, a.y + n.y},
                                                     {b.x + n.x, b.y + n.y},
                                                     {b.x - n.x, b.y - n.y},
                                                     {a.x - n.x, a.y - n.y}}};
                polygon(rectangle);
            }
            disc(a, padding);
            disc(b, padding);
        }
    // The grazing fallback is an analytic capsule, rather than its tessellated
    // ring. Sample that same ray predicate in its projected conservative box.
    if (handle.enabled)
        for (const auto& capsule : handle.grazing_capsules) {
            const auto lo = Vec3{std::min(capsule.a.x, capsule.b.x) - capsule.radius,
                                 std::min(capsule.a.y, capsule.b.y) - capsule.radius,
                                 std::min(capsule.a.z, capsule.b.z) - capsule.radius};
            const auto hi = Vec3{std::max(capsule.a.x, capsule.b.x) + capsule.radius,
                                 std::max(capsule.a.y, capsule.b.y) + capsule.radius,
                                 std::max(capsule.a.z, capsule.b.z) + capsule.radius};
            Vec2 minimum{std::numeric_limits<float>::infinity(),
                         std::numeric_limits<float>::infinity()};
            Vec2 maximum{-minimum.x, -minimum.y};
            bool clipped = false;
            for (int i = 0; i < 8; ++i) {
                const auto point = project_world_point(
                    output, {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z});
                if (!point) {
                    clipped = true;
                    break;
                }
                minimum = {std::min(minimum.x, point->x), std::min(minimum.y, point->y)};
                maximum = {std::max(maximum.x, point->x), std::max(maximum.y, point->y)};
            }
            // A depth-clipped capsule is already represented by its clipped
            // ring triangles. Do not scan the entire output for a diagnostic.
            if (clipped)
                continue;
            scan(minimum.y, maximum.y, [&](float y) -> std::optional<Interval> {
                float left = std::numeric_limits<float>::infinity(), right = -left;
                const auto start = std::max(viewport.x, minimum.x);
                const auto end = std::min(viewport.x + viewport.width, maximum.x);
                for (float x = start + .5f * step; x < end; x += step) {
                    const auto ray =
                        core::camera_ray(output.projection, output.camera_world, viewport, {x, y});
                    if (ray && capsule_hit(*ray, capsule)) {
                        left = std::min(left, x - .5f * step);
                        right = std::max(right, x + .5f * step);
                    }
                }
                return right > left ? std::optional{Interval{left, right}} : std::nullopt;
            });
        }
    std::vector<Rect> result;
    for (std::size_t row = 0; row < row_count; ++row) {
        auto& intervals = rows[row];
        std::ranges::sort(intervals);
        const float y = viewport.y + row * step;
        const float height = std::min(step, viewport.y + viewport.height - y);
        for (const auto& interval : intervals) {
            if (!result.empty() && result.back().y == y &&
                result.back().x + result.back().width >= interval[0]) {
                auto& span = result.back();
                span.width = std::max(span.x + span.width, interval[1]) - span.x;
            } else
                result.push_back({interval[0], y, interval[1] - interval[0], height});
        }
    }
    return result;
}

EditorGizmoMesh world_rotation_sweep(const core::WorldStageOutputFrame& output, Vec3 pivot,
                                     Vec3 axis, Vec3 start_radial, float angle_degrees,
                                     bool view_ring, float reference_radius)
{
    EditorGizmoMesh mesh;
    const auto radial = unit(sub(start_radial, scaled(axis, dot(start_radial, axis))));
    const auto clip = core::multiply(output.matrices.projection, output.matrices.view);
    const float w = clip[3] * pivot.x + clip[7] * pivot.y + clip[11] * pivot.z + clip[15];
    const float size = 2 * reference_radius * w /
                       (output.viewport.height * std::abs(output.matrices.projection[5]));
    if (!radial || !std::isfinite(size) || size <= 0 || !std::isfinite(angle_degrees))
        return mesh;
    const auto tangent = cross(axis, *radial);
    const auto angle = std::fmod(angle_degrees, 360.f) * pi / 180;
    if (angle == 0)
        return mesh;
    const auto radius = (view_ring ? view_ring_radius : axis_ring_radius) * size;
    constexpr int segments = 64;
    const auto point = [&](int i, float r) {
        const float a = angle * i / segments;
        return add(pivot,
                   scaled(add(scaled(*radial, std::cos(a)), scaled(tangent, std::sin(a))), r));
    };
    for (int i = 0; i < segments; ++i)
        face(mesh, point(i, radius - .09f * size), point(i + 1, radius - .09f * size),
             point(i + 1, radius - .03f * size), point(i, radius - .03f * size),
             {1, .8f, .2f, .7f});
    mesh.foremost = true;
    return mesh;
}

std::vector<Rect> subtract_gizmo_viewport(std::span<const Rect> clips, Rect cover)
{
    std::vector<Rect> result;
    for (const auto& clip : clips) {
        const float l = std::max(clip.x, cover.x), t = std::max(clip.y, cover.y);
        const float r = std::min(clip.x + clip.width, cover.x + cover.width);
        const float b = std::min(clip.y + clip.height, cover.y + cover.height);
        if (l >= r || t >= b) {
            result.push_back(clip);
            continue;
        }
        const auto append = [&](Rect rect) {
            if (rect.width > 0 && rect.height > 0)
                result.push_back(rect);
        };
        append({clip.x, clip.y, clip.width, t - clip.y});
        append({clip.x, b, clip.width, clip.y + clip.height - b});
        append({clip.x, t, l - clip.x, b - t});
        append({r, t, clip.x + clip.width - r, b - t});
    }
    return result;
}

std::vector<WorldSelectionBounds>
world_selection_bounds(const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
                       std::span<const core::StageOccurrenceId> selection)
{
    if (selection.empty() || output.draws.empty())
        return {};
    struct Aggregate {
        core::Mat4 world;
        core::Mat4 inverse;
        std::optional<Vec3> minimum;
        Vec3 maximum{};
    };
    std::map<core::StageOccurrenceId, std::optional<core::StageOccurrenceId>> parents;
    for (const auto& node : stage.nodes)
        parents.emplace(node.occurrence, node.parent);
    const auto parent = [&](core::StageOccurrenceId id) {
        const auto it = parents.find(id);
        return it == parents.end() ? std::optional<core::StageOccurrenceId>{} : it->second;
    };
    const auto selected = [&](core::StageOccurrenceId id) {
        return std::ranges::find(selection, id) != selection.end();
    };
    std::map<core::StageOccurrenceId, Aggregate> roots;
    for (const auto id : selection) {
        bool covered = false;
        for (auto ancestor = parent(id); ancestor; ancestor = parent(*ancestor))
            if (selected(*ancestor)) {
                covered = true;
                break;
            }
        if (covered)
            continue;
        const auto pose =
            std::ranges::find(output.evaluated_nodes, id, &core::EvaluatedStageNode::occurrence);
        if (pose == output.evaluated_nodes.end())
            continue;
        const auto inverse = core::inverse_affine(pose->transform.world);
        if (inverse)
            roots.emplace(id, Aggregate{pose->transform.world, *inverse});
    }
    for (const auto& draw : output.draws) {
        auto root = roots.end();
        for (auto occurrence = std::optional{draw.node}; occurrence;
             occurrence = parent(*occurrence)) {
            root = roots.find(*occurrence);
            if (root != roots.end())
                break;
        }
        if (root == roots.end())
            continue;
        auto& bounds = root->second;
        const auto local = core::multiply(bounds.inverse, draw.world);
        Vec3 lo, hi;
        if (const auto* rect = std::get_if<Rect>(&draw.shape)) {
            lo = {rect->x, rect->y, 0};
            hi = {rect->x + rect->width, rect->y + rect->height, 0};
        } else {
            const auto& box = std::get<core::InputBox>(draw.shape);
            lo = box.minimum;
            hi = box.maximum;
        }
        for (int i = 0; i < 8; ++i) {
            const auto p = core::transform_point(
                local, {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z});
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                continue;
            if (!bounds.minimum) {
                bounds.minimum = p;
                bounds.maximum = p;
            } else {
                const auto a = *bounds.minimum, b = bounds.maximum;
                bounds.minimum = Vec3{std::min(a.x, p.x), std::min(a.y, p.y), std::min(a.z, p.z)};
                bounds.maximum = {std::max(b.x, p.x), std::max(b.y, p.y), std::max(b.z, p.z)};
            }
        }
    }
    std::vector<WorldSelectionBounds> result;
    for (const auto& [id, bounds] : roots) {
        if (!bounds.minimum)
            continue;
        const auto lo = *bounds.minimum;
        auto hi = bounds.maximum;
        const auto extent = sub(hi, lo);
        const float epsilon = 1e-6f * std::max({extent.x, extent.y, extent.z});
        int dimensions = 0;
        if (extent.x > epsilon)
            dimensions |= 1;
        else
            hi.x = lo.x;
        if (extent.y > epsilon)
            dimensions |= 2;
        else
            hi.y = lo.y;
        if (extent.z > epsilon)
            dimensions |= 4;
        else
            hi.z = lo.z;
        WorldSelectionBounds box{id, {}};
        std::array<Vec3, 8> corners;
        for (int i = 0; i < 8; ++i)
            corners[i] = core::transform_point(
                bounds.world, {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z});
        for (int i = 0; i < 8; ++i) {
            if (i & ~dimensions)
                continue;
            for (int bit : {1, 2, 4})
                if ((dimensions & bit) && !(i & bit) && corners[i] != corners[i | bit])
                    box.edges.push_back({corners[i], corners[i | bit]});
        }
        if (!box.edges.empty())
            result.push_back(std::move(box));
    }
    return result;
}

} // namespace noveltea::editor_preview
