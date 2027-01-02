#include "viewport_edit_overlay.hpp"
#include "noveltea/vrm/humanoid.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numeric>
#include <numbers>

namespace noveltea::editor_preview {
namespace {
constexpr float degrees = 180.0f / std::numbers::pi_v<float>;
Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 mul(Vec3 a, float b) { return {a.x * b, a.y * b, a.z * b}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
std::optional<Vec3> normalized(Vec3 v)
{
    const float length = std::sqrt(dot(v, v));
    if (!std::isfinite(length) || length < 1e-7f)
        return std::nullopt;
    return mul(v, 1 / length);
}
bool planar(EditAxis axis)
{
    return axis == EditAxis::XY || axis == EditAxis::XZ || axis == EditAxis::YZ;
}
core::Quaternion product(core::Quaternion a, core::Quaternion b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Vec3 axis_vector(EditAxis axis)
{
    switch (axis) {
    case EditAxis::X:
        return {1, 0, 0};
    case EditAxis::Y:
        return {0, 1, 0};
    default:
        return {0, 0, 1};
    }
}
std::optional<Vec3> plane_hit(const core::WorldStageOutputFrame& output, Vec2 pointer, Vec3 anchor,
                              Vec3 normal)
{
    auto ray = core::camera_ray(output.projection, output.camera_world, output.viewport, pointer);
    if (!ray)
        return std::nullopt;
    const float denominator = dot(ray->direction, normal);
    if (std::abs(denominator) < 1e-6f)
        return std::nullopt;
    const float t = dot(sub(anchor, ray->origin), normal) / denominator;
    if (!std::isfinite(t) || t < ray->minimum_distance || t > ray->maximum_distance)
        return std::nullopt;
    return add(ray->origin, mul(ray->direction, t));
}
bool finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
} // namespace

bool valid_snap_config(const ViewportSnapConfig& config)
{
    return std::isfinite(config.move_step) && config.move_step > 0 &&
           std::isfinite(config.rotate_step_degrees) && config.rotate_step_degrees > 0 &&
           std::isfinite(config.scale_step) && config.scale_step > 0;
}

namespace {
float quantize(float value, float step)
{
    // Use double for the ratio so a valid tiny float step cannot overflow.
    return static_cast<float>(std::round(static_cast<double>(value) / step) * step);
}

Vec3 quantize(Vec3 value, float step)
{
    return {quantize(value.x, step), quantize(value.y, step), quantize(value.z, step)};
}
} // namespace

Vec3 authored_euler(core::Quaternion rotation)
{
    core::Transform transform;
    transform.rotation = rotation;
    auto matrix = core::local_matrix(transform);
    if (!matrix)
        return {};
    const auto& m = *matrix;
    const float x = std::asin(std::clamp(-m[9], -1.0f, 1.0f));
    if (std::abs(std::cos(x)) > 1e-5f)
        return {x * degrees, std::atan2(m[8], m[10]) * degrees, std::atan2(m[1], m[5]) * degrees};
    return {x * degrees, std::atan2(-m[2], m[0]) * degrees, 0};
}

namespace {
constexpr float group_tolerance = 1e-5f;
constexpr std::array<Vec3, 3> group_axes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};

struct GroupRootBasis {
    core::Mat4 inverse;
    Vec3 rotation_axis{};
    std::array<bool, 3> scaled{};
};

std::optional<GroupRootBasis> group_root_basis(const core::Mat4& parent,
                                               const core::Transform& local,
                                               const WorldGroupTransformBasis& basis)
{
    const auto inverse = core::inverse_affine(parent);
    const auto rotation = core::local_matrix(core::Transform{.rotation = local.rotation});
    if (!inverse || !rotation || !core::local_matrix(local))
        return std::nullopt;
    GroupRootBasis result{*inverse};
    if (basis.tool == EditTool::Scale && basis.uniform_scale) {
        result.scaled.fill(true);
        return result;
    }
    if (!finite(basis.axis) || std::abs(dot(basis.axis, basis.axis) - 1) > group_tolerance)
        return std::nullopt;
    if (basis.tool == EditTool::Rotate) {
        if (basis.second_axis || basis.uniform_scale)
            return std::nullopt;
        // P^-1 [a]x P must be skew-symmetric for every angle to preserve
        // the local rotation and signed scales, even under reflections.
        std::array<Vec3, 3> columns;
        for (std::size_t i = 0; i < columns.size(); ++i)
            columns[i] = core::transform_vector(
                *inverse, cross(basis.axis, core::transform_vector(parent, group_axes[i])));
        result.rotation_axis = {columns[1].z, columns[2].x, columns[0].y};
        if (!finite(result.rotation_axis) ||
            std::abs(dot(result.rotation_axis, result.rotation_axis) - 1) > group_tolerance)
            return std::nullopt;
        for (std::size_t i = 0; i < columns.size(); ++i) {
            const auto error = sub(columns[i], cross(result.rotation_axis, group_axes[i]));
            if (!finite(error) || dot(error, error) > group_tolerance * group_tolerance)
                return std::nullopt;
        }
        return result;
    }
    if (basis.tool != EditTool::Scale)
        return std::nullopt;
    if (basis.second_axis &&
        (!finite(*basis.second_axis) ||
         std::abs(dot(*basis.second_axis, *basis.second_axis) - 1) > group_tolerance ||
         std::abs(dot(basis.axis, *basis.second_axis)) > group_tolerance))
        return std::nullopt;
    const auto world_rotation = core::multiply(parent, *rotation);
    // Each authored local axis must lie entirely in one eigenspace of the
    // shared scale projector. A mixed axis would acquire shear.
    for (std::size_t i = 0; i < group_axes.size(); ++i) {
        const auto direction = normalized(core::transform_vector(world_rotation, group_axes[i]));
        if (!direction)
            return std::nullopt;
        auto projected = mul(basis.axis, dot(basis.axis, *direction));
        if (basis.second_axis)
            projected =
                add(projected, mul(*basis.second_axis, dot(*basis.second_axis, *direction)));
        const auto residual = sub(*direction, projected);
        if (dot(residual, residual) <= group_tolerance * group_tolerance)
            result.scaled[i] = true;
        else if (dot(projected, projected) > group_tolerance * group_tolerance)
            return std::nullopt;
    }
    return result;
}

Vec3 group_scaled_vector(Vec3 vector, const WorldGroupTransformBasis& basis, float factor)
{
    if (basis.uniform_scale)
        return mul(vector, factor);
    auto projected = mul(basis.axis, dot(basis.axis, vector));
    if (basis.second_axis)
        projected = add(projected, mul(*basis.second_axis, dot(*basis.second_axis, vector)));
    return add(vector, mul(projected, factor - 1));
}
} // namespace

bool world_group_transform_eligible(const core::Mat4& parent, const core::Transform& local,
                                    const WorldGroupTransformBasis& basis)
{
    return group_root_basis(parent, local, basis).has_value();
}

std::optional<core::TransformOverride>
world_group_transform(const core::Mat4& parent, const core::Transform& local, Vec3 centroid,
                      const WorldGroupTransformBasis& basis, float delta)
{
    const auto admitted = group_root_basis(parent, local, basis);
    if (!admitted || !finite(centroid) || !std::isfinite(delta))
        return std::nullopt;
    auto target = local;
    core::TransformOverride sample;
    auto world_delta = core::identity_matrix;
    if (basis.tool == EditTool::Rotate) {
        delta = std::remainder(delta, 360.f);
        const auto half = delta / degrees / 2;
        const auto q = [&](Vec3 axis) {
            const auto v = mul(axis, std::sin(half));
            return core::Quaternion{v.x, v.y, v.z, std::cos(half)};
        };
        target.rotation =
            delta == 0 ? local.rotation : product(q(admitted->rotation_axis), local.rotation);
        sample.rotation = target.rotation;
        const auto matrix = core::local_matrix(core::Transform{.rotation = q(basis.axis)});
        if (!matrix)
            return std::nullopt;
        world_delta = *matrix;
    } else {
        if (delta <= 0)
            return std::nullopt;
        if (admitted->scaled[0])
            target.scale.x *= delta;
        if (admitted->scaled[1])
            target.scale.y *= delta;
        if (admitted->scaled[2])
            target.scale.z *= delta;
        sample.scale = target.scale;
        for (std::size_t i = 0; i < group_axes.size(); ++i) {
            const auto column = group_scaled_vector(group_axes[i], basis, delta);
            world_delta[i * 4] = column.x;
            world_delta[i * 4 + 1] = column.y;
            world_delta[i * 4 + 2] = column.z;
        }
    }
    const auto world_pivot = core::transform_point(parent, local.position);
    const bool identity = basis.tool == EditTool::Rotate ? delta == 0 : delta == 1;
    target.position =
        identity
            ? local.position
            : core::transform_point(
                  admitted->inverse,
                  add(centroid, core::transform_vector(world_delta, sub(world_pivot, centroid))));
    sample.position = target.position;
    const auto original = core::local_matrix(local);
    const auto reconstructed = core::local_matrix(target);
    if (!original || !reconstructed)
        return std::nullopt;
    // Check the actual resulting affine map, not just the eligibility proof.
    // Compare basis vectors relatively, and the authored pivot separately.
    const auto expected = core::multiply(world_delta, core::multiply(parent, *original));
    const auto actual = core::multiply(parent, *reconstructed);
    for (const auto axis : group_axes) {
        const auto a = core::transform_vector(actual, axis);
        const auto b = core::transform_vector(expected, axis);
        const auto error = sub(a, b);
        if (!finite(error) || !finite(b) ||
            dot(error, error) > group_tolerance * group_tolerance * dot(b, b))
            return std::nullopt;
    }
    const auto desired_pivot =
        add(centroid, core::transform_vector(world_delta, sub(world_pivot, centroid)));
    const auto actual_pivot = core::transform_point(parent, target.position);
    const auto error = sub(actual_pivot, desired_pivot);
    if (!finite(error) || !finite(desired_pivot) ||
        dot(error, error) >
            group_tolerance * group_tolerance * std::max(1.f, dot(desired_pivot, desired_pivot)))
        return std::nullopt;
    return sample;
}

std::optional<Vec3> world_translation_delta(const core::WorldStageOutputFrame& scene, Vec3 pivot,
                                            const WorldGestureFrame& constraint, Vec2 screen_delta)
{
    // For the perspective transform P, a world displacement u projects to
    // a pixel displacement J*u / (1 + dW(u)/W), where J is the projection
    // derivative at the original pivot. First invert J in the permitted
    // subspace, then invert the homogeneous depth factor exactly.
    // For an orthographic camera dW is zero, reducing to the affine solve.
    const auto clip = core::multiply(scene.matrices.projection, scene.matrices.view);
    const auto component = [&](Vec3 p, int row, bool point) {
        return static_cast<double>(clip[row]) * p.x + static_cast<double>(clip[4 + row]) * p.y +
               static_cast<double>(clip[8 + row]) * p.z + (point ? clip[12 + row] : 0.);
    };
    const double w = component(pivot, 3, true);
    if (!std::isfinite(w) || w <= 1e-6 || scene.viewport.width <= 0 || scene.viewport.height <= 0 ||
        !std::isfinite(screen_delta.x) || !std::isfinite(screen_delta.y) ||
        !project_world_point(scene, pivot))
        return std::nullopt;
    const double x = component(pivot, 0, true) / w, y = component(pivot, 1, true) / w;
    const double pixels_per_unit =
        scene.viewport.height * std::abs(scene.matrices.projection[5]) / (2 * w);
    if (!std::isfinite(pixels_per_unit) || pixels_per_unit <= 0)
        return std::nullopt;
    struct AxisProjection {
        double x, y, depth;
    };
    const auto project = [&](Vec3 axis) {
        const double dw = component(axis, 3, false);
        return AxisProjection{
            (component(axis, 0, false) - x * dw) * scene.viewport.width / (2 * w),
            -(component(axis, 1, false) - y * dw) * scene.viewport.height / (2 * w), dw / w};
    };
    const auto a = project(constraint.world_axis);
    double u = 0, v = 0, relative_depth = 0;
    if (planar(constraint.operation.axis)) {
        const auto b = project(constraint.second_world_axis);
        const double determinant = a.x * b.y - a.y * b.x;
        // A perspective plane can be nearly edge-on to the pivot ray even
        // when the screen-space gizmo itself looks well conditioned.
        if (!std::isfinite(determinant) ||
            std::abs(determinant) <= .015 * pixels_per_unit * pixels_per_unit)
            return std::nullopt;
        u = (screen_delta.x * b.y - screen_delta.y * b.x) / determinant;
        v = (a.x * screen_delta.y - a.y * screen_delta.x) / determinant;
        relative_depth = u * a.depth + v * b.depth;
    } else {
        const double length = a.x * a.x + a.y * a.y;
        if (!std::isfinite(length) || length <= .0004 * pixels_per_unit * pixels_per_unit)
            return std::nullopt;
        // For an axis, use the nearest point on its actual projected line.
        u = (screen_delta.x * a.x + screen_delta.y * a.y) / length;
        relative_depth = u * a.depth;
    }
    const double denominator = 1 - relative_depth;
    if (!std::isfinite(denominator) || denominator <= .001)
        return std::nullopt; // At or beyond the constraint's vanishing line.
    const auto delta = add(mul(constraint.world_axis, static_cast<float>(u / denominator)),
                           mul(constraint.second_world_axis, static_cast<float>(v / denominator)));
    if (!finite(delta) || !project_world_point(scene, add(pivot, delta)))
        return std::nullopt;
    return delta;
}

std::vector<std::array<Vec3, 2>> world_socket_frame_edges(const core::MountedStage& stage,
                                                          const core::WorldStageOutputFrame& output,
                                                          const core::MountedStageNode& node)
{
    const auto evaluated = std::ranges::find(output.evaluated_nodes, node.occurrence,
                                             &core::EvaluatedStageNode::occurrence);
    if (evaluated == output.evaluated_nodes.end() || !evaluated->socket_joint)
        return {};
    const auto frame = authored_parent_world(stage, output, node);
    if (!frame)
        return {};
    // Joint axes, then the offset to the attached Node.
    const auto origin = core::transform_point(*frame, {});
    constexpr float length = .15f;
    std::vector<std::array<Vec3, 2>> edges;
    for (const Vec3 axis : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}}) {
        const auto direction = core::transform_vector(*frame, axis);
        const auto size = std::hypot(direction.x, direction.y, direction.z);
        if (size > 0)
            edges.push_back({origin, add(origin, mul(direction, length / size))});
    }
    edges.push_back({origin, core::transform_point(evaluated->transform.world, {})});
    return edges;
}

std::vector<std::array<Vec3, 2>> world_humanoid_target_edges(
    const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
    const core::MountedStageNode& node, const core::StageEvaluationSamples& samples,
    const core::StageDesiredState& desired)
{
    std::vector<std::array<Vec3, 2>> edges;
    const auto input = samples.model_pose_inputs.find(node.occurrence);
    const auto pose = output.model_poses.find(node.occurrence);
    if (input == samples.model_pose_inputs.end() || !input->second || !input->second->model ||
        pose == output.model_poses.end() || !core::stage_node_visible(stage, node))
        return edges;
    const auto& source = *input->second;
    // Use the logical transform sample used by the pose solver, not disposable
    // controller/editor transforms in the rendered World output.
    const auto settled = core::evaluate_settled_stage(stage, desired, samples);
    if (!settled)
        return edges;
    const auto context =
        core::model_pose_target_context(stage, settled.value(), node.occurrence, output.camera);
    const auto root = core::transform_point(context.model_to_world, {});
    const auto position = [&](std::uint32_t index) -> std::optional<Vec3> {
        const auto found =
            std::ranges::find(pose->second.nodes, index, &core::PreparedModelNodePose::node);
        if (found == pose->second.nodes.end())
            return std::nullopt;
        return core::transform_point(found->world, {});
    };
    const auto bone = [&](std::string_view name) -> std::optional<std::uint32_t> {
        if (source.model->vrm)
            if (const auto* found = vrm::find_bone(source.model->vrm->humanoid, name))
                return found->node;
        return std::nullopt;
    };
    const auto marker = [&](Vec3 from, Vec3 to) {
        edges.push_back({from, to});
        constexpr float radius = .035f;
        for (const Vec3 axis : {Vec3{radius, 0, 0}, Vec3{0, radius, 0}, Vec3{0, 0, radius}})
            edges.push_back({sub(to, axis), add(to, axis)});
    };
    for (const auto& attachment : node.attachments) {
        const auto* model = std::get_if<core::Model>(&attachment);
        if (!model)
            continue;
        const auto gaze =
            source.gaze   ? std::optional<core::ModelGazeTarget>{std::visit(
                              [](const auto& value) -> core::ModelGazeTarget { return value; },
                              *source.gaze)}
            : model->gaze ? std::optional{model->gaze->target}
                          : std::nullopt;
        if (gaze) {
            const auto target = std::visit(
                [&](const auto& value) -> std::optional<Vec3> {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, core::ModelGazeActiveCamera>)
                        return context.active_camera;
                    else if constexpr (std::is_same_v<T, core::ModelGazeNone> ||
                                       std::is_same_v<T, core::ModelGazePointer>)
                        return std::nullopt;
                    else
                        return context.resolve(core::ModelIkTarget{value});
                },
                *gaze);
            const auto head =
                model->gaze_binding ? std::optional{model->gaze_binding->head} : bone("head");
            if (target)
                marker(head ? position(*head).value_or(root) : root, *target);
        }
        for (const auto& intent : source.ik.empty() ? model->ik : source.ik) {
            const auto& chain = intent.chain;
            const auto start = std::visit(
                [&](const auto& binding) -> std::optional<std::uint32_t> {
                    using T = std::decay_t<decltype(binding)>;
                    if constexpr (std::is_same_v<T, core::ModelIkNodes>)
                        return binding.start;
                    else {
                        switch (binding) {
                        case core::ModelHumanoidLimb::LeftArm:
                            return bone("leftUpperArm");
                        case core::ModelHumanoidLimb::RightArm:
                            return bone("rightUpperArm");
                        case core::ModelHumanoidLimb::LeftLeg:
                            return bone("leftUpperLeg");
                        case core::ModelHumanoidLimb::RightLeg:
                            return bone("rightUpperLeg");
                        }
                        return std::nullopt;
                    }
                },
                chain.binding);
            const auto origin = start ? position(*start) : std::nullopt;
            if (!origin)
                continue;
            if (const auto target = context.resolve(chain.target))
                marker(*origin, *target);
            if (chain.pole)
                marker(*origin,
                       add(*origin, core::transform_vector(context.model_to_world, *chain.pole)));
        }
    }
    return edges;
}

std::optional<Vec2> project_world_point(const core::WorldStageOutputFrame& output, Vec3 world)
{
    const auto clip = core::multiply(output.matrices.projection, output.matrices.view);
    const float w = clip[3] * world.x + clip[7] * world.y + clip[11] * world.z + clip[15];
    if (!std::isfinite(w) || w <= 1e-6f)
        return std::nullopt;
    const auto projected = core::transform_point(clip, world);
    if (!finite(projected) || projected.z / w < -1 || projected.z / w > 1)
        return std::nullopt;
    return Vec2{output.viewport.x + (projected.x / w + 1) * output.viewport.width / 2,
                output.viewport.y + (1 - projected.y / w) * output.viewport.height / 2};
}

std::optional<std::array<Vec2, 2>> project_world_segment(const core::WorldStageOutputFrame& output,
                                                         Vec3 a, Vec3 b,
                                                         std::array<float, 2>* clipped_parameters)
{
    const auto matrix = core::multiply(output.matrices.projection, output.matrices.view);
    const auto clip = [&](Vec3 p) {
        const auto xyz = core::transform_point(matrix, p);
        return std::array{xyz.x, xyz.y, xyz.z,
                          matrix[3] * p.x + matrix[7] * p.y + matrix[11] * p.z + matrix[15]};
    };
    const auto start = clip(a), end = clip(b);
    if (!std::ranges::all_of(start, [](float v) { return std::isfinite(v); }) ||
        !std::ranges::all_of(end, [](float v) { return std::isfinite(v); }))
        return std::nullopt;
    float lo = 0, hi = 1;
    const auto plane = [&](float x, float y) {
        if (x < 0 && y < 0)
            return false;
        if (x < 0)
            lo = std::max(lo, x / (x - y));
        else if (y < 0)
            hi = std::min(hi, x / (x - y));
        return lo <= hi;
    };
    // Canonical camera depth is [-w,w]. Clip before perspective division.
    if (!plane(start[3] + start[2], end[3] + end[2]) ||
        !plane(start[3] - start[2], end[3] - end[2]) || !plane(start[3] - 1e-6f, end[3] - 1e-6f) ||
        !plane(start[3] + start[0], end[3] + end[0]) ||
        !plane(start[3] - start[0], end[3] - end[0]) ||
        !plane(start[3] + start[1], end[3] + end[1]) ||
        !plane(start[3] - start[1], end[3] - end[1]))
        return std::nullopt;
    const auto screen = [&](float t) {
        const auto x = std::lerp(start[0], end[0], t);
        const auto y = std::lerp(start[1], end[1], t);
        const auto w = std::lerp(start[3], end[3], t);
        return Vec2{output.viewport.x + (x / w + 1) * output.viewport.width / 2,
                    output.viewport.y + (1 - y / w) * output.viewport.height / 2};
    };
    const auto first = screen(lo), last = screen(hi);
    if (!std::isfinite(first.x) || !std::isfinite(first.y) || !std::isfinite(last.x) ||
        !std::isfinite(last.y))
        return std::nullopt;
    if (clipped_parameters)
        *clipped_parameters = {lo, hi};
    return std::array{first, last};
}

std::optional<Vec2> project_canvas_point(const core::CanvasStageOutputFrame& output, Vec2 reference)
{
    if (!output.viewport.contains(reference))
        return std::nullopt;
    const auto view =
        core::canvas_view_matrix(output.projection, output.camera_world, output.viewport, 0, true);
    const auto inverse = view ? core::inverse_affine(*view) : std::nullopt;
    if (!inverse)
        return std::nullopt;
    const auto point = core::transform_point(*inverse, {reference.x, reference.y, 0});
    return finite(point) ? std::optional<Vec2>{{point.x, point.y}} : std::nullopt;
}

namespace {
std::optional<CanvasOutline> projected_rectangle(const core::Mat4& matrix, Rect bounds)
{
    const std::array<Vec3, 4> local{{{bounds.x, bounds.y, 0},
                                     {bounds.x + bounds.width, bounds.y, 0},
                                     {bounds.x + bounds.width, bounds.y + bounds.height, 0},
                                     {bounds.x, bounds.y + bounds.height, 0}}};
    CanvasOutline result;
    for (std::size_t i = 0; i < local.size(); ++i) {
        const auto p = core::transform_point(matrix, local[i]);
        if (!finite(p))
            return std::nullopt;
        result[i] = {p.x, p.y};
    }
    return result;
}

// The screen-space AABB alone would incorrectly pick the empty corners of
// rotated/sheared bounds. Test both polygons' separating axes.
bool overlaps(const CanvasOutline& outline, Rect rect)
{
    const CanvasOutline box{{{rect.x, rect.y},
                             {rect.x + rect.width, rect.y},
                             {rect.x + rect.width, rect.y + rect.height},
                             {rect.x, rect.y + rect.height}}};
    const auto separated = [&](Vec2 axis) {
        const auto extent = [&](const CanvasOutline& points) {
            float lo = std::numeric_limits<float>::infinity(), hi = -lo;
            for (const auto point : points) {
                const auto projection = axis.x * point.x + axis.y * point.y;
                lo = std::min(lo, projection);
                hi = std::max(hi, projection);
            }
            return std::pair{lo, hi};
        };
        const auto [a, b] = extent(outline);
        const auto [c, d] = extent(box);
        return b < c || d < a;
    };
    if (separated({1, 0}) || separated({0, 1}))
        return false;
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const auto a = outline[i], b = outline[(i + 1) % outline.size()];
        if (separated({a.y - b.y, b.x - a.x}))
            return false;
    }
    return true;
}
} // namespace

std::optional<CanvasOutline> project_canvas_bounds(const core::CanvasStageOutputFrame& output,
                                                   const core::MountedStageNode& node, Rect bounds)
{
    const auto pose = std::ranges::find_if(output.evaluated_nodes, [&](const auto& evaluated) {
        return evaluated.occurrence == node.occurrence;
    });
    const auto view =
        core::canvas_view_matrix(output.projection, output.camera_world, output.viewport,
                                 node.canvas.zpos, node.canvas.zzoom);
    if (pose == output.evaluated_nodes.end() || !view)
        return std::nullopt;
    return projected_rectangle(core::multiply(*view, pose->transform.world), bounds);
}

namespace {
std::optional<core::Mat4> world_text_basis(const core::WorldStageOutputFrame& output,
                                           core::StageOccurrenceId occurrence)
{
    const auto draw = std::ranges::find_if(output.draws, [&](const auto& item) {
        return item.node == occurrence && std::holds_alternative<core::StageText>(item.attachment);
    });
    if (draw == output.draws.end())
        return std::nullopt;
    const auto& text = std::get<core::StageText>(draw->attachment);
    auto logical_to_world = core::identity_matrix;
    logical_to_world[0] = static_cast<float>(1 / text.pixels_per_meter);
    logical_to_world[5] = -logical_to_world[0];
    return core::multiply(draw->world, logical_to_world);
}

std::optional<Vec3> world_text_pointer(const core::CameraProjection& projection,
                                       const core::Mat4& camera_world, Rect viewport,
                                       const core::Mat4& world_to_local, Vec2 pointer)
{
    const auto ray = core::camera_ray(projection, camera_world, viewport, pointer);
    if (!ray)
        return std::nullopt;
    const auto origin = core::transform_point(world_to_local, ray->origin);
    const auto direction = core::transform_vector(world_to_local, ray->direction);
    if (std::abs(direction.z) < 1e-6f)
        return std::nullopt;
    const auto t = -origin.z / direction.z;
    if (!std::isfinite(t) || t < ray->minimum_distance || t > ray->maximum_distance)
        return std::nullopt;
    const auto local = add(origin, mul(direction, t));
    return finite(local) ? std::optional{local} : std::nullopt;
}
} // namespace

std::optional<CanvasOutline> project_world_text_bounds(const core::WorldStageOutputFrame& output,
                                                       core::StageOccurrenceId occurrence,
                                                       Rect bounds)
{
    const auto basis = world_text_basis(output, occurrence);
    if (!basis)
        return std::nullopt;
    const std::array<Vec3, 4> corners{{{bounds.x, bounds.y, 0},
                                       {bounds.x + bounds.width, bounds.y, 0},
                                       {bounds.x + bounds.width, bounds.y + bounds.height, 0},
                                       {bounds.x, bounds.y + bounds.height, 0}}};
    CanvasOutline outline;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto point = project_world_point(output, core::transform_point(*basis, corners[i]));
        if (!point)
            return std::nullopt;
        outline[i] = *point;
    }
    return outline;
}

std::vector<core::StageOccurrenceId>
marquee_canvas_nodes(const core::MountedStage& stage, const core::CanvasStageOutputFrame& output,
                     Vec2 start, Vec2 end)
{
    if (stage.space != core::StageSpace::Canvas2D || stage.key != output.stage ||
        !std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(end.x) ||
        !std::isfinite(end.y))
        return {};
    const float left = std::max(output.viewport.x, std::min(start.x, end.x));
    const float top = std::max(output.viewport.y, std::min(start.y, end.y));
    const float right =
        std::min(output.viewport.x + output.viewport.width, std::max(start.x, end.x));
    const float bottom =
        std::min(output.viewport.y + output.viewport.height, std::max(start.y, end.y));
    if (left > right || top > bottom)
        return {};
    const Rect box{left, top, right - left, bottom - top};
    std::vector<core::StageOccurrenceId> result;
    const auto add = [&](core::StageOccurrenceId occurrence) {
        if (std::ranges::find(result, occurrence) == result.end())
            result.push_back(occurrence);
    };
    for (const auto& draw : output.sprites)
        if (draw.visual.base_visible && overlaps(draw.corners, box))
            add(draw.node);
    for (const auto& target : output.regions)
        if (const auto* rect = std::get_if<Rect>(&target.region.shape))
            if (auto outline =
                    projected_rectangle(core::multiply(target.view, target.world), *rect);
                outline && overlaps(*outline, box))
                add(target.node);
    for (const auto& node : stage.nodes)
        if (node.canvas_bounds && core::stage_node_visible(stage, node))
            if (auto outline = project_canvas_bounds(output, node, *node.canvas_bounds);
                outline && overlaps(*outline, box))
                add(node.occurrence);
    return result;
}

std::optional<core::WorldPrimitive>
world_attachment_edit_geometry(const core::StageAttachment& attachment)
{
    if (const auto* region = std::get_if<core::InputRegion>(&attachment))
        return region->shape;
    if (const auto* drop = std::get_if<core::DropSurface>(&attachment))
        if (const auto* plane = std::get_if<core::WorldDropPlane>(&drop->geometry))
            return plane->region.bounds;
    return std::nullopt;
}

std::vector<core::StageOccurrenceId> marquee_world_nodes(const core::MountedStage& stage,
                                                         const core::WorldStageOutputFrame& output,
                                                         Vec2 start, Vec2 end)
{
    if (stage.space != core::StageSpace::World3D || stage.key != output.stage ||
        !std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(end.x) ||
        !std::isfinite(end.y))
        return {};
    const float left = std::max(output.viewport.x, std::min(start.x, end.x));
    const float top = std::max(output.viewport.y, std::min(start.y, end.y));
    const float right =
        std::min(output.viewport.x + output.viewport.width, std::max(start.x, end.x));
    const float bottom =
        std::min(output.viewport.y + output.viewport.height, std::max(start.y, end.y));
    if (left > right || top > bottom)
        return {};
    const auto clip = core::multiply(output.matrices.projection, output.matrices.view);
    using ClipPoint = std::array<float, 4>;
    const auto homogeneous = [&](Vec3 p) {
        const auto xyz = core::transform_point(clip, p);
        return ClipPoint{xyz.x, xyz.y, xyz.z,
                         clip[3] * p.x + clip[7] * p.y + clip[11] * p.z + clip[15]};
    };
    std::vector<core::StageOccurrenceId> result;
    for (const auto& node : stage.nodes) {
        if (!core::stage_node_visible(stage, node))
            continue;
        bool has_bounds = false;
        float x0 = std::numeric_limits<float>::infinity(), y0 = x0;
        float x1 = -x0, y1 = -y0;
        const auto include = [&](ClipPoint p) {
            if (p[3] <= 0 || !std::ranges::all_of(p, [](float v) { return std::isfinite(v); }))
                return;
            const float x = output.viewport.x + (p[0] / p[3] + 1) * output.viewport.width / 2;
            const float y = output.viewport.y + (1 - p[1] / p[3]) * output.viewport.height / 2;
            if (!std::isfinite(x) || !std::isfinite(y))
                return;
            x0 = std::min(x0, x);
            y0 = std::min(y0, y);
            x1 = std::max(x1, x);
            y1 = std::max(y1, y);
        };
        const auto include_geometry = [&](const core::Mat4& world,
                                          const core::WorldPrimitive& shape) {
            has_bounds = true;
            Vec3 minimum, maximum;
            if (const auto* rect = std::get_if<Rect>(&shape)) {
                minimum = {rect->x, rect->y, 0};
                maximum = {rect->x + rect->width, rect->y + rect->height, 0};
            } else {
                const auto& box = std::get<core::InputBox>(shape);
                minimum = box.minimum;
                maximum = box.maximum;
            }
            std::array<ClipPoint, 8> corners;
            for (int i = 0; i < 8; ++i)
                corners[i] = homogeneous(core::transform_point(
                    world, {i & 1 ? maximum.x : minimum.x, i & 2 ? maximum.y : minimum.y,
                            i & 4 ? maximum.z : minimum.z}));
            // Clip only depth before projecting. Side clipping would lose the
            // projected AABB of a box which completely encloses the viewport.
            for (int i = 0; i < 8; ++i)
                for (int bit : {1, 2, 4}) {
                    const int j = i ^ bit;
                    if (j <= i)
                        continue;
                    const auto& a = corners[i];
                    const auto& b = corners[j];
                    if (!std::ranges::all_of(a, [](float v) { return std::isfinite(v); }) ||
                        !std::ranges::all_of(b, [](float v) { return std::isfinite(v); }))
                        continue;
                    float lo = 0, hi = 1;
                    const auto plane = [&](float u, float v) {
                        if (u < 0 && v < 0)
                            return false;
                        if (u < 0)
                            lo = std::max(lo, u / (u - v));
                        else if (v < 0)
                            hi = std::min(hi, u / (u - v));
                        return lo <= hi;
                    };
                    if (!plane(a[3] + a[2], b[3] + b[2]) || !plane(a[3] - a[2], b[3] - b[2]))
                        continue;
                    for (float t : {lo, hi}) {
                        ClipPoint p;
                        for (std::size_t k = 0; k < p.size(); ++k)
                            p[k] = std::lerp(a[k], b[k], t);
                        include(p);
                    }
                }
        };
        for (const auto& draw : output.draws)
            if (draw.node == node.occurrence)
                include_geometry(draw.world, draw.shape);
        const auto pose = std::ranges::find(output.evaluated_nodes, node.occurrence,
                                            &core::EvaluatedStageNode::occurrence);
        if (pose != output.evaluated_nodes.end())
            for (const auto& attachment : node.attachments)
                if (const auto shape = world_attachment_edit_geometry(attachment))
                    include_geometry(pose->transform.world, *shape);
        if (!has_bounds) {
            if (pose != output.evaluated_nodes.end()) {
                const auto p = homogeneous(
                    core::transform_point(pose->transform.world, pose->transform.local.pivot));
                if (p[2] >= -p[3] && p[2] <= p[3])
                    include(p);
            }
        }
        if (x0 <= right && x1 >= left && y0 <= bottom && y1 >= top)
            result.push_back(node.occurrence);
    }
    return result;
}

namespace {
Vec3 model_vec(const std::array<float, 3>& v) { return {v[0], v[1], v[2]}; }

// A flat mesh has a zero-thickness AABB; unlike a gameplay Input Box, it is
// valid broad-phase geometry. Keep ray t in world units after affine inversion.
std::optional<float> model_bounds_hit(Vec3 origin, Vec3 direction,
                                      const core::PreparedModelBounds& bounds,
                                      const core::SpatialRay& ray)
{
    const float o[]{origin.x, origin.y, origin.z};
    const float d[]{direction.x, direction.y, direction.z};
    float enter = ray.minimum_distance, exit = ray.maximum_distance;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (d[axis] == 0) {
            if (o[axis] < bounds.min[axis] || o[axis] > bounds.max[axis])
                return std::nullopt;
            continue;
        }
        float a = (bounds.min[axis] - o[axis]) / d[axis];
        float b = (bounds.max[axis] - o[axis]) / d[axis];
        if (a > b)
            std::swap(a, b);
        enter = std::max(enter, a);
        exit = std::min(exit, b);
        if (enter > exit)
            return std::nullopt;
    }
    return enter;
}

std::optional<float> model_triangle_hit(Vec3 origin, Vec3 direction, Vec3 a, Vec3 b, Vec3 c,
                                        bool double_sided, const core::SpatialRay& ray)
{
    const auto e1 = sub(b, a), e2 = sub(c, a);
    const auto p = cross(direction, e2);
    const float det = dot(e1, p);
    // Renderer reverses culling under a mirrored world matrix. Local-space
    // winding therefore remains the authority for both signs of world scale.
    if (!std::isfinite(det) || (double_sided ? det == 0 : det <= 0))
        return std::nullopt;
    const auto s = sub(origin, a);
    const float u = dot(s, p) / det;
    const auto q = cross(s, e1);
    const float v = dot(direction, q) / det;
    const float t = dot(e2, q) / det;
    if (!std::isfinite(u) || !std::isfinite(v) || !std::isfinite(t) || u < 0 || v < 0 ||
        u + v > 1 || t < ray.minimum_distance || t > ray.maximum_distance)
        return std::nullopt;
    return t;
}
} // namespace

std::span<const Vec3>
ModelPickDeformationCache::positions(core::StageOccurrenceId occurrence,
                                     const std::shared_ptr<const core::PreparedModel>& model,
                                     const core::WorldModelPrimitive& part)
{
    const Key key{occurrence, part.node, part.mesh, part.primitive};
    const auto found = m_entries.find(key);
    if (found != m_entries.end()) {
        const auto& entry = found->second;
        const bool same_palette =
            entry.palette == part.skin_matrices ||
            (entry.palette && part.skin_matrices && *entry.palette == *part.skin_matrices);
        if (entry.asset.lock() == model && same_palette && entry.weights == part.morph_weights)
            return entry.positions;
        m_vertex_count -= entry.positions.size();
        m_entries.erase(found);
    }
    const auto& primitive = model->meshes[part.mesh].primitives[part.primitive];
    // Bound retained CPU geometry even when the document contains many occurrences.
    if (m_vertex_count + primitive.vertices.size() > 4 * core::model_limits::vertices)
        clear();
    auto& entry = m_entries[key];
    entry.asset = model;
    entry.palette = part.skin_matrices;
    entry.weights = part.morph_weights;
    entry.positions.reserve(primitive.vertices.size());
    for (const auto& vertex : primitive.vertices)
        entry.positions.push_back(model_vec(vertex.position));
    for (const auto& [target, weight] : part.morph_weights) {
        if (weight == 0 || target >= primitive.morph_deltas.size())
            continue;
        for (const auto& delta : primitive.morph_deltas[target])
            if (delta.vertex < entry.positions.size())
                entry.positions[delta.vertex] =
                    add(entry.positions[delta.vertex], mul(model_vec(delta.position), weight));
    }
    if (part.skin_matrices) {
        const auto& palette = *part.skin_matrices;
        for (std::size_t i = 0; i < primitive.vertices.size(); ++i) {
            const auto& vertex = primitive.vertices[i];
            Vec3 skinned{};
            for (std::size_t j = 0; j < vertex.joints.size(); ++j)
                if (vertex.weights[j] != 0 && vertex.joints[j] < palette.size())
                    skinned = add(skinned, mul(core::transform_point(palette[vertex.joints[j]],
                                                                     entry.positions[i]),
                                               vertex.weights[j]));
            entry.positions[i] = skinned;
        }
    }
    m_vertex_count += entry.positions.size();
    ++m_evaluations;
    return entry.positions;
}

std::vector<std::optional<ModelViewportHit>>
pick_model_draws(const core::WorldStageOutputFrame& output, const core::ModelPoseInputMap& inputs,
                 const core::SpatialRay& ray, std::size_t& remaining_triangles,
                 const std::function<void()>& cap_diagnostic,
                 ModelPickDeformationCache* deformations,
                 const std::function<std::optional<bool>(std::size_t)>& double_sided_override)
{
    struct Candidate {
        std::size_t draw;
        const core::PreparedModelPrimitive* primitive;
        const core::WorldModelPrimitive* part;
        const std::shared_ptr<const core::PreparedModel>* model;
        Vec3 origin, direction;
        bool double_sided;
    };
    std::vector<std::optional<ModelViewportHit>> hits(output.draws.size());
    std::vector<Candidate> candidates;
    std::size_t needed = 0;
    bool capped = false;
    for (std::size_t i = 0; i < output.draws.size(); ++i) {
        const auto& draw = output.draws[i];
        const auto* part = std::get_if<core::WorldModelPrimitive>(&draw.attachment);
        if (!part)
            continue;
        const auto input = inputs.find(draw.node);
        if (input == inputs.end() || !input->second || !input->second->model ||
            !input->second->mesh_bounds)
            continue;
        const auto& model = *input->second->model;
        const auto& bounds = *input->second->mesh_bounds;
        if (part->node >= model.nodes.size() || part->mesh >= model.meshes.size() ||
            part->mesh >= bounds.size() || !bounds[part->mesh] ||
            model.nodes[part->node].mesh != part->mesh)
            continue;
        const auto& primitives = model.meshes[part->mesh].primitives;
        if (part->primitive >= primitives.size())
            continue;
        const auto inverse = core::inverse_affine(draw.world);
        if (!inverse)
            continue;
        const auto origin = core::transform_point(*inverse, ray.origin);
        const auto direction = core::transform_vector(*inverse, ray.direction);
        // The evaluated draw already carries the deformed envelope in the
        // same coordinate space as its vertices (Model-root or mesh-local).
        const auto& local_bounds = part->bounds;
        const auto broad = model_bounds_hit(origin, direction, local_bounds, ray);
        if (!broad)
            continue;
        const auto& primitive = primitives[part->primitive];
        const bool source_double_sided = primitive.material &&
                                         *primitive.material < model.materials.size() &&
                                         model.materials[*primitive.material].double_sided;
        const bool double_sided = double_sided_override
                                      ? double_sided_override(i).value_or(source_double_sided)
                                      : source_double_sided;
        hits[i] = ModelViewportHit{draw.node, part->node, *broad, true};
        candidates.push_back(
            {i, &primitive, part, &input->second->model, origin, direction, double_sided});
        const auto triangles = primitive.indices.size() / 3;
        if (triangles > remaining_triangles - needed)
            capped = true;
        else if (!capped)
            needed += triangles;
    }
    if (capped) {
        remaining_triangles = 0;
        if (cap_diagnostic)
            cap_diagnostic();
        return hits;
    }
    remaining_triangles -= needed;
    ModelPickDeformationCache transient;
    auto& cache = deformations ? *deformations : transient;
    for (const auto& candidate : candidates) {
        auto& hit = hits[candidate.draw];
        const auto fallback = *hit;
        hit.reset();
        const auto& primitive = *candidate.primitive;
        const auto& part = *candidate.part;
        std::span<const Vec3> positions;
        if (part.skin_matrices || std::ranges::any_of(part.morph_weights, [](const auto& weight) {
                return weight.second != 0;
            }))
            positions = cache.positions(fallback.occurrence, *candidate.model, part);
        const auto position = [&](std::uint32_t index) {
            return positions.empty() ? model_vec(primitive.vertices[index].position)
                                     : positions[index];
        };
        for (std::size_t i = 0; i + 2 < primitive.indices.size(); i += 3) {
            const auto a = primitive.indices[i], b = primitive.indices[i + 1],
                       c = primitive.indices[i + 2];
            if (a >= primitive.vertices.size() || b >= primitive.vertices.size() ||
                c >= primitive.vertices.size())
                continue;
            const auto t =
                model_triangle_hit(candidate.origin, candidate.direction, position(a), position(b),
                                   position(c), candidate.double_sided, ray);
            if (t && (!hit || *t <= hit->distance))
                hit = ModelViewportHit{fallback.occurrence, fallback.model_node, *t, false};
        }
    }
    return hits;
}

namespace {
const core::MountedStageNode*
pick_viewport_output_bounded(const core::StageSnapshot& snapshot, const ViewportPickOutput& output,
                             Rect visible_viewport, Vec2 point, std::size_t& remaining_triangles,
                             std::optional<ModelViewportHit>* selected_model = nullptr)
{
    if (selected_model)
        selected_model->reset();
    if (output.surface || !visible_viewport.contains(point) ||
        !output.canvas.viewport.contains(point))
        return nullptr;
    std::optional<core::StageOccurrenceId> hit;
    std::optional<ModelViewportHit> model_hit;
    if (output.world) {
        const auto& geometry = *output.world;
        const auto ray =
            core::camera_ray(geometry.projection, geometry.camera_world, geometry.viewport, point);
        float nearest = std::numeric_limits<float>::infinity();
        float marker_occluder = nearest;
        if (ray) {
            const auto model_hits =
                output.model_inputs
                    ? pick_model_draws(geometry, *output.model_inputs, *ray, remaining_triangles,
                                       output.model_triangle_cap_diagnostic,
                                       output.model_deformations, output.model_double_sided)
                    : std::vector<std::optional<ModelViewportHit>>{};
            for (std::size_t i = 0; i < geometry.draws.size(); ++i) {
                const auto& draw = geometry.draws[i];
                std::optional<core::SpatialIntersection> intersection;
                if (std::holds_alternative<core::WorldModelPrimitive>(draw.attachment) &&
                    output.model_inputs) {
                    if (const auto& model_hit = model_hits[i])
                        intersection = core::SpatialIntersection{
                            {},
                            add(ray->origin, mul(ray->direction, model_hit->distance)),
                            model_hit->distance,
                            {},
                            {}};
                } else if (const auto* rect = std::get_if<Rect>(&draw.shape))
                    intersection = core::intersect_rectangle(*ray, draw.world, *rect);
                else {
                    const auto& box = std::get<core::InputBox>(draw.shape);
                    intersection = core::intersect_box(*ray, draw.world, box.minimum, box.maximum);
                }
                if (!intersection ||
                    (intersection->distance > nearest &&
                     (!output.include_markers || intersection->distance > marker_occluder)))
                    continue;
                float alpha = 1.f;
                if (output.alpha && intersection->uv) {
                    auto uv = *intersection->uv;
                    if (const auto* visual = std::get_if<core::Visual>(&draw.attachment))
                        uv = {visual->source_uv.x + uv.x * visual->source_uv.width,
                              visual->source_uv.y + uv.y * visual->source_uv.height};
                    alpha = output.alpha(draw.node, draw.attachment_index, uv).value_or(1.f);
                }
                const bool transparent =
                    !std::holds_alternative<core::WorldModelPrimitive>(draw.attachment) &&
                            output.world_transparent
                        ? output.world_transparent(draw.node, draw.attachment_index)
                        : draw.transparent;
                // Match the editor mask's alpha-tested depth replay for passive markers.
                if (output.include_markers && alpha >= (transparent ? .5f : .05f))
                    marker_occluder = std::min(marker_occluder, intersection->distance);
                // Match LEQUAL and sequential draw order: the later draw wins exact ties.
                if (intersection->distance <= nearest) {
                    if (output.alpha) {
                        // Opaque geometry replaces both color and depth,
                        // including zero-alpha fragments. Transparent
                        // geometry blends in render order without depth writes.
                        if (!transparent) {
                            nearest = intersection->distance;
                            hit.reset();
                            model_hit.reset();
                        }
                        if (alpha >= 1.f / 255.f) {
                            hit = draw.node;
                            model_hit = model_hits.empty() ? std::nullopt : model_hits[i];
                        }
                    } else {
                        nearest = intersection->distance;
                        hit = draw.node;
                        model_hit = model_hits.empty() ? std::nullopt : model_hits[i];
                    }
                }
            }
        }
        if (ray && output.include_markers) {
            const auto stage = std::ranges::find_if(
                snapshot.stages, [&](const auto& item) { return item.key == geometry.stage; });
            if (stage != snapshot.stages.end()) {
                const bool had_draw_hit = hit.has_value();
                std::optional<core::StageOccurrenceId> front_marker;
                for (const auto& node : stage->nodes) {
                    const bool front = output.front_light_marker && output.front_light_marker(node);
                    if (!front && !core::stage_node_visible(*stage, node))
                        continue;
                    const auto pose = std::ranges::find(geometry.evaluated_nodes, node.occurrence,
                                                        &core::EvaluatedStageNode::occurrence);
                    if (pose == geometry.evaluated_nodes.end())
                        continue;
                    for (const auto& attachment : node.attachments) {
                        if (const auto* light = std::get_if<core::Light>(&attachment)) {
                            const auto world = world_light_transform(*stage, geometry, node);
                            const auto marker =
                                world ? world_light_marker(geometry, *world, light->kind,
                                                           output.reference_per_logical)
                                      : std::nullopt;
                            const auto distance =
                                marker ? pick_world_light_marker(geometry, *marker, *ray, point)
                                       : std::nullopt;
                            if (distance && front) {
                                // The selected icon is painted in front, in node order.
                                front_marker = node.occurrence;
                            } else if (distance && *distance <= marker_occluder) {
                                marker_occluder = *distance;
                                nearest = std::min(nearest, *distance);
                                hit = node.occurrence;
                                model_hit.reset();
                            }
                            continue;
                        }
                        if (had_draw_hit || !core::stage_node_visible(*stage, node))
                            continue;
                        const auto shape = world_attachment_edit_geometry(attachment);
                        if (!shape)
                            continue;
                        std::optional<core::SpatialIntersection> intersection;
                        if (const auto* rect = std::get_if<Rect>(&*shape))
                            intersection =
                                core::intersect_rectangle(*ray, pose->transform.world, *rect);
                        else {
                            const auto& box = std::get<core::InputBox>(*shape);
                            intersection = core::intersect_box(*ray, pose->transform.world,
                                                               box.minimum, box.maximum);
                        }
                        if (intersection && intersection->distance <= nearest) {
                            nearest = intersection->distance;
                            marker_occluder = std::min(marker_occluder, nearest);
                            hit = node.occurrence;
                        }
                    }
                }
                if (front_marker) {
                    hit = front_marker;
                    model_hit.reset();
                }
            }
        }
    } else {
        for (auto draw = output.canvas.sprites.rbegin(); draw != output.canvas.sprites.rend();
             ++draw) {
            if (!draw->visual.base_visible)
                continue;
            const auto inverse = core::inverse_affine(draw->projected);
            if (!inverse)
                continue;
            const auto p = core::transform_point(*inverse, {point.x, point.y, 0});
            if (draw->visual.bounds.contains({p.x, p.y})) {
                const auto& bounds = draw->visual.bounds;
                const auto& uv = draw->visual.source_uv;
                if (output.alpha && bounds.width > 0 && bounds.height > 0) {
                    const auto alpha =
                        output.alpha(draw->node, draw->attachment_index,
                                     {uv.x + (p.x - bounds.x) / bounds.width * uv.width,
                                      uv.y + (p.y - bounds.y) / bounds.height * uv.height});
                    if (alpha && *alpha < 1.f / 255.f)
                        continue;
                }
                hit = draw->node;
                break;
            }
        }
        if (!hit && output.include_markers) {
            const auto stage = std::ranges::find_if(
                snapshot.stages, [&](const auto& item) { return item.key == output.canvas.stage; });
            if (stage != snapshot.stages.end()) {
                const auto candidates = marquee_canvas_nodes(*stage, output.canvas, point, point);
                if (!candidates.empty())
                    hit = candidates.back();
            }
        }
    }
    if (!hit)
        return nullptr;
    for (const auto& stage : snapshot.stages) {
        const auto node =
            std::ranges::find_if(stage.nodes, [&](const auto& n) { return n.occurrence == *hit; });
        if (node != stage.nodes.end()) {
            if (selected_model)
                *selected_model = model_hit;
            return &*node;
        }
    }
    return nullptr;
}
} // namespace

const core::MountedStageNode* pick_viewport_output(const core::StageSnapshot& snapshot,
                                                   const ViewportPickOutput& output,
                                                   Rect visible_viewport, Vec2 point,
                                                   std::size_t* remaining_triangles)
{
    auto remaining = model_pick_triangle_cap;
    return pick_viewport_output_bounded(snapshot, output, visible_viewport, point,
                                        remaining_triangles ? *remaining_triangles : remaining);
}

const core::MountedStageNode* pick_viewport_node(const core::StageSnapshot& snapshot,
                                                 std::span<const ViewportPickOutput> outputs,
                                                 Rect visible_viewport, Vec2 point)
{
    if (!visible_viewport.contains(point))
        return nullptr;
    auto remaining = model_pick_triangle_cap;
    for (auto output = outputs.rbegin(); output != outputs.rend(); ++output)
        if (const auto* node =
                pick_viewport_output_bounded(snapshot, *output, visible_viewport, point, remaining))
            return node;
    return nullptr;
}

std::optional<ModelViewportHit>
pick_viewport_model_node(const core::StageSnapshot& snapshot,
                         std::span<const ViewportPickOutput> outputs, Rect visible_viewport,
                         Vec2 point)
{
    if (!visible_viewport.contains(point))
        return std::nullopt;
    auto remaining = model_pick_triangle_cap;
    for (auto output = outputs.rbegin(); output != outputs.rend(); ++output) {
        std::optional<ModelViewportHit> hit;
        if (pick_viewport_output_bounded(snapshot, *output, visible_viewport, point, remaining,
                                         &hit))
            return hit;
    }
    return std::nullopt;
}

bool output_occludes_point(const core::StageSnapshot& snapshot,
                           std::span<const ViewportPickOutput> outputs, std::size_t output_index,
                           Rect visible_viewport, Vec2 point)
{
    if (!visible_viewport.contains(point))
        return false;
    auto remaining = model_pick_triangle_cap;
    for (std::size_t j = output_index + 1; j < outputs.size(); ++j)
        if (pick_viewport_output_bounded(snapshot, outputs[j], visible_viewport, point,
                                         remaining) != nullptr)
            return true;
    return false;
}

std::optional<RoomMountPick> pick_room_mount(const core::StageSnapshot& snapshot,
                                             std::span<const ViewportPickOutput> outputs,
                                             Rect visible_viewport, Vec2 point,
                                             const core::RoomId& room)
{
    const auto* node = pick_viewport_node(snapshot, outputs, visible_viewport, point);
    if (!node)
        return std::nullopt;
    const auto* owner = std::get_if<core::RoomPresentationOwner>(&node->key.mount.owner);
    if (!owner || owner->room != room)
        return std::nullopt;
    const auto stage =
        std::ranges::find(snapshot.stages, node->key.mount, &core::MountedStage::key);
    if (stage == snapshot.stages.end())
        return std::nullopt;
    std::optional<core::CompositionId> composition = node->composition;
    if (const auto* source = std::get_if<core::CompositionId>(&node->authored.record))
        composition = *source;
    return RoomMountPick{stage->key.slot, stage->stage, std::move(composition)};
}

core::StageViewOverride fit_canvas_workspace(core::Canvas2D projection)
{
    projection.zoom = 1;
    return {projection, core::identity_matrix};
}

bool frame_workspace(core::StageViewOverride& view, Rect viewport, std::span<const Vec3> points)
{
    if (points.empty() || viewport.width <= 0 || viewport.height <= 0 ||
        !std::ranges::all_of(points, [](Vec3 point) { return finite(point); }))
        return false;
    constexpr float interior = .7f; // 15% inset on each edge.
    auto candidate = view;
    const auto bounds = [&](const core::Mat4& basis) {
        auto minimum = core::transform_point(basis, points.front());
        auto maximum = minimum;
        for (const auto point : points) {
            const auto p = core::transform_point(basis, point);
            minimum = {std::min(minimum.x, p.x), std::min(minimum.y, p.y),
                       std::min(minimum.z, p.z)};
            maximum = {std::max(maximum.x, p.x), std::max(maximum.y, p.y),
                       std::max(maximum.z, p.z)};
        }
        return std::pair{minimum, maximum};
    };
    if (auto* lens = std::get_if<core::Canvas2D>(&candidate.projection)) {
        const auto [lo, hi] = bounds(core::identity_matrix);
        const auto center = mul(add(lo, hi), .5f);
        const auto extent = sub(hi, lo);
        const float fit = std::min(viewport.width / lens->reference_size.width,
                                   viewport.height / lens->reference_size.height);
        const Size visible = lens->workspace_uniform_scale
                                 ? Size{viewport.width / fit, viewport.height / fit}
                                 : lens->reference_size;
        lens->zoom = std::min(interior * visible.width / std::max(extent.x, .001f),
                              interior * visible.height / std::max(extent.y, .001f));
        candidate.world = core::identity_matrix;
        candidate.world[12] = center.x - lens->reference_size.width / 2;
        candidate.world[13] = center.y - lens->reference_size.height / 2;
        if (!core::canvas_view_matrix(*lens, candidate.world, viewport, 0, true))
            return false;
    } else {
        const auto matrices =
            core::camera_matrices(candidate.projection, candidate.world, viewport);
        auto pose = matrices ? core::inverse_affine(matrices->view) : std::nullopt;
        if (!pose)
            return false;
        (*pose)[12] = (*pose)[13] = (*pose)[14] = 0;
        const auto basis = core::inverse_affine(*pose);
        if (!basis)
            return false;
        const auto [lo, hi] = bounds(*basis);
        const auto center = mul(add(lo, hi), .5f);
        const auto extent = sub(hi, lo);
        const float aspect = viewport.width / viewport.height;
        float distance;
        if (auto* lens = std::get_if<core::Orthographic3D>(&candidate.projection)) {
            lens->vertical_size = std::max({extent.y, extent.x / aspect, .001f}) / interior;
            distance = extent.z / 2 + lens->near_clip * 1.05f;
            lens->far_clip = std::max(lens->far_clip, distance + extent.z / 2 + lens->near_clip);
        } else {
            auto& perspective = std::get<core::Perspective3D>(candidate.projection);
            const float tangent = std::tan(perspective.vertical_fov_degrees / degrees / 2);
            distance = extent.z / 2 + perspective.near_clip * 1.05f;
            for (const auto point : points) {
                const auto p = sub(core::transform_point(*basis, point), center);
                distance =
                    std::max(distance, p.z + std::max(std::abs(p.x) / (interior * tangent * aspect),
                                                      std::abs(p.y) / (interior * tangent)));
            }
            perspective.far_clip =
                std::max(perspective.far_clip, distance + extent.z / 2 + perspective.near_clip);
        }
        const auto eye = core::transform_point(*pose, add(center, {0, 0, distance}));
        candidate.world = *pose;
        candidate.world[12] = eye.x;
        candidate.world[13] = eye.y;
        candidate.world[14] = eye.z;
        if (!core::camera_matrices(candidate.projection, candidate.world, viewport))
            return false;
    }
    view = std::move(candidate);
    return true;
}

namespace {
bool frame_node(const core::MountedStage& stage, const core::MountedStageNode& node,
                std::span<const core::StageNodeAddress> selection,
                const std::map<core::StageOccurrenceId, bool>& visibility)
{
    if (!selection.empty())
        return std::ranges::find(selection, node.key.address) != selection.end();
    // The sampled motion visibility overrides authoring visibility at every
    // ancestor, exactly as evaluate_canvas_output/evaluate_world_output do.
    const auto* current = &node;
    while (current) {
        const auto override = visibility.find(current->occurrence);
        if (!(override == visibility.end() ? current->visible : override->second))
            return false;
        if (!current->parent)
            return true;
        const auto parent =
            std::ranges::find(stage.nodes, *current->parent, &core::MountedStageNode::occurrence);
        if (parent == stage.nodes.end())
            return false;
        current = &*parent;
    }
    return false;
}

void append_box(std::vector<Vec3>& points, const core::Mat4& world, Vec3 lo, Vec3 hi)
{
    for (int i = 0; i < 8; ++i)
        points.push_back(core::transform_point(
            world, {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z}));
}

void append_shape(std::vector<Vec3>& points, const core::Mat4& world,
                  const core::WorldPrimitive& shape)
{
    if (const auto* rect = std::get_if<Rect>(&shape))
        append_box(points, world, {rect->x, rect->y, 0},
                   {rect->x + rect->width, rect->y + rect->height, 0});
    else {
        const auto& box = std::get<core::InputBox>(shape);
        append_box(points, world, box.minimum, box.maximum);
    }
}

void ensure_extent(std::vector<Vec3>& points, const core::EvaluatedStageNode& pose, float radius,
                   bool canvas)
{
    if (!points.empty()) {
        const auto first = points.front();
        if (std::ranges::any_of(points, [&](Vec3 p) {
                return std::abs(p.x - first.x) > 1e-5f || std::abs(p.y - first.y) > 1e-5f ||
                       (!canvas && std::abs(p.z - first.z) > 1e-5f);
            }))
            return;
    }
    const auto center = core::transform_point(pose.transform.world, pose.transform.local.pivot);
    const Vec3 half{radius, radius, canvas ? 0.f : radius};
    append_box(points, core::identity_matrix, sub(center, half), add(center, half));
}
} // namespace

std::optional<core::StageViewOverride>
frame_canvas_selection(const core::MountedStage& stage, const core::CanvasStageOutputFrame& output,
                       std::span<const core::StageNodeAddress> selection,
                       const std::map<core::StageOccurrenceId, bool>& visibility)
{
    struct Point {
        Vec3 world;
        float parallax;
        float zoom_factor;
    };
    std::vector<Point> points;
    const auto& lens = output.projection;
    const float fit = std::min(output.viewport.width / lens.reference_size.width,
                               output.viewport.height / lens.reference_size.height);
    const Size visible = lens.workspace_uniform_scale
                             ? Size{output.viewport.width / fit, output.viewport.height / fit}
                             : lens.reference_size;
    for (const auto& node : stage.nodes) {
        if (!frame_node(stage, node, selection, visibility))
            continue;
        const auto pose = std::ranges::find(output.evaluated_nodes, node.occurrence,
                                            &core::EvaluatedStageNode::occurrence);
        if (pose == output.evaluated_nodes.end())
            continue;
        std::vector<Vec3> extent;
        for (const auto& draw : output.sprites) {
            if (draw.node != node.occurrence || !draw.visual.base_visible)
                continue;
            const auto view = core::canvas_view_matrix(lens, output.camera_world, output.viewport,
                                                       draw.canvas.zpos, draw.canvas.zzoom);
            const auto inverse = view ? core::inverse_affine(*view) : std::nullopt;
            if (inverse)
                for (const auto p : draw.corners)
                    extent.push_back(core::transform_point(*inverse, {p.x, p.y, 0}));
        }
        if (node.canvas_bounds)
            append_shape(extent, pose->transform.world, *node.canvas_bounds);
        for (const auto& attachment : node.attachments)
            if (const auto* region = std::get_if<core::InputRegion>(&attachment))
                append_shape(extent, pose->transform.world, region->shape);
        ensure_extent(extent, *pose, 64, true);
        const float parallax = lens.parallax_reference_distance /
                               (lens.parallax_reference_distance + node.canvas.zpos);
        if (!std::isfinite(parallax) || parallax <= 0)
            return std::nullopt;
        for (const auto p : extent)
            points.push_back({p, parallax, node.canvas.zzoom ? 1.f : parallax});
    }
    if (points.empty())
        return std::nullopt;
    // Each projected point imposes an interval on camera pan for a given
    // zoom. Intersect intervals, including nodes on different parallax planes.
    const auto feasible = [&](float zoom) -> std::optional<Vec2> {
        float min_x = -std::numeric_limits<float>::infinity(), min_y = min_x;
        float max_x = -min_x, max_y = max_x;
        for (const auto& p : points) {
            const float x = (p.world.x - lens.reference_size.width / 2) / p.parallax;
            const float y = (p.world.y - lens.reference_size.height / 2) / p.parallax;
            const float factor = .35f / (zoom * p.zoom_factor * p.parallax);
            min_x = std::max(min_x, x - visible.width * factor);
            max_x = std::min(max_x, x + visible.width * factor);
            min_y = std::max(min_y, y - visible.height * factor);
            max_y = std::min(max_y, y + visible.height * factor);
        }
        if (min_x > max_x || min_y > max_y)
            return std::nullopt;
        return Vec2{std::midpoint(min_x, max_x), std::midpoint(min_y, max_y)};
    };
    float low = 0, high = 64;
    for (int i = 0; i < 48; ++i) {
        const auto middle = std::midpoint(low, high);
        if (feasible(middle))
            low = middle;
        else
            high = middle;
    }
    const auto center = feasible(low);
    if (!center || low <= 0)
        return std::nullopt;
    auto projection = lens;
    projection.zoom = low;
    auto world = core::identity_matrix;
    world[12] = center->x;
    world[13] = center->y;
    if (!core::canvas_view_matrix(projection, world, output.viewport, 0, true))
        return std::nullopt;
    return core::StageViewOverride{projection, world};
}

std::optional<core::StageViewOverride>
frame_world_selection(const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
                      std::span<const core::StageNodeAddress> selection,
                      const std::map<core::StageOccurrenceId, bool>& visibility)
{
    std::vector<Vec3> points;
    for (const auto& node : stage.nodes) {
        if (!frame_node(stage, node, selection, visibility))
            continue;
        const auto pose = std::ranges::find(output.evaluated_nodes, node.occurrence,
                                            &core::EvaluatedStageNode::occurrence);
        if (pose == output.evaluated_nodes.end())
            continue;
        std::vector<Vec3> extent;
        for (const auto& draw : output.draws)
            if (draw.node == node.occurrence)
                append_shape(extent, draw.world, draw.shape);
        for (const auto& attachment : node.attachments)
            if (const auto shape = world_attachment_edit_geometry(attachment))
                append_shape(extent, pose->transform.world, *shape);
        ensure_extent(extent, *pose, 1, false);
        points.insert(points.end(), extent.begin(), extent.end());
    }
    core::StageViewOverride view{output.projection, output.camera_world};
    return frame_workspace(view, output.viewport, points) ? std::optional{view} : std::nullopt;
}

std::optional<core::StageViewOverride>
frame_world_model_selection(const core::WorldStageOutputFrame& output,
                            core::StageOccurrenceId occurrence, std::uint32_t model_node)
{
    std::vector<Vec3> points;
    for (const auto& draw : output.draws)
        if (const auto* part = std::get_if<core::WorldModelPrimitive>(&draw.attachment);
            draw.node == occurrence && part && part->node == model_node)
            append_shape(points, draw.world, draw.shape);
    core::StageViewOverride view{output.projection, output.camera_world};
    return frame_workspace(view, output.viewport, points) ? std::optional{view} : std::nullopt;
}

namespace {
std::optional<Vec3> points_center(std::span<const Vec3> points)
{
    if (points.empty())
        return std::nullopt;
    Vec3 minimum = points.front();
    Vec3 maximum = minimum;
    for (const auto point : points) {
        if (!finite(point))
            return std::nullopt;
        minimum = {std::min(minimum.x, point.x), std::min(minimum.y, point.y),
                   std::min(minimum.z, point.z)};
        maximum = {std::max(maximum.x, point.x), std::max(maximum.y, point.y),
                   std::max(maximum.z, point.z)};
    }
    return mul(add(minimum, maximum), .5f);
}
} // namespace

std::optional<Vec3>
world_selection_center(const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
                       std::span<const core::StageNodeAddress> selection,
                       const std::map<core::StageOccurrenceId, bool>& visibility,
                       std::optional<core::StageOccurrenceId> excluded_occurrence)
{
    std::vector<Vec3> draw_points;
    std::vector<Vec3> fallback_points;
    for (const auto& node : stage.nodes) {
        if (excluded_occurrence && node.occurrence == *excluded_occurrence)
            continue;
        if (!frame_node(stage, node, selection, visibility))
            continue;
        const auto pose = std::ranges::find(output.evaluated_nodes, node.occurrence,
                                            &core::EvaluatedStageNode::occurrence);
        if (pose == output.evaluated_nodes.end())
            continue;
        const auto before_draws = draw_points.size();
        for (const auto& draw : output.draws)
            if (draw.node == node.occurrence)
                append_shape(draw_points, draw.world, draw.shape);
        const auto before_fallback = fallback_points.size();
        for (const auto& attachment : node.attachments)
            if (const auto shape = world_attachment_edit_geometry(attachment))
                append_shape(fallback_points, pose->transform.world, *shape);
        if (draw_points.size() == before_draws && fallback_points.size() == before_fallback)
            fallback_points.push_back(
                core::transform_point(pose->transform.world, pose->transform.local.pivot));
    }
    // Prefer rendered geometry bounds so distant lights/helpers don't pull the default orbit pivot.
    if (!draw_points.empty())
        return points_center(draw_points);
    return points_center(fallback_points);
}

std::optional<Vec3> world_model_selection_center(const core::WorldStageOutputFrame& output,
                                                 core::StageOccurrenceId occurrence,
                                                 std::uint32_t model_node)
{
    std::vector<Vec3> points;
    for (const auto& draw : output.draws)
        if (const auto* part = std::get_if<core::WorldModelPrimitive>(&draw.attachment);
            draw.node == occurrence && part && part->node == model_node)
            append_shape(points, draw.world, draw.shape);
    return points_center(points);
}

bool ensure_perspective_workspace(core::StageViewOverride& view, Rect viewport,
                                  std::optional<Vec3> focus_target)
{
    const auto* ortho = std::get_if<core::Orthographic3D>(&view.projection);
    if (!ortho)
        return true;
    const auto matrices = core::camera_matrices(view.projection, view.world, viewport);
    const auto pose = matrices ? core::inverse_affine(matrices->view) : std::nullopt;
    if (!pose)
        return false;
    constexpr float workspace_fov_degrees = 50.0f;
    const float desired_distance = std::max(
        0.1f, ortho->vertical_size / (2.0f * std::tan(workspace_fov_degrees / degrees / 2.0f)));
    const Vec3 eye{(*pose)[12], (*pose)[13], (*pose)[14]};
    const Vec3 forward = core::transform_vector(*pose, {0, 0, -1});
    const Vec3 target = focus_target.value_or(add(eye, mul(forward, desired_distance)));
    const float depth = -dot(sub(eye, target), forward);
    const Vec3 next_eye = std::isfinite(depth) ? add(eye, mul(forward, depth - desired_distance))
                                               : sub(target, mul(forward, desired_distance));
    auto next_world = *pose;
    next_world[12] = next_eye.x;
    next_world[13] = next_eye.y;
    next_world[14] = next_eye.z;
    const core::Perspective3D perspective{
        .vertical_fov_degrees = workspace_fov_degrees,
        .near_clip = std::clamp(ortho->near_clip, 0.01f, 0.1f),
        .far_clip = std::max({ortho->far_clip, desired_distance * 20.0f, 100.0f}),
    };
    if (!core::camera_matrices(perspective, next_world, viewport))
        return false;
    view.projection = perspective;
    view.world = next_world;
    return true;
}

bool navigate_workspace(core::StageViewOverride& view, Rect viewport, WorkspaceCameraAction action,
                        Vec3 delta, std::optional<Vec3> orbit_target,
                        std::optional<Vec2> zoom_anchor)
{
    if (!finite(delta) || viewport.width <= 0 || viewport.height <= 0)
        return false;
    auto candidate = view;
    auto& world = candidate.world;
    const auto translate = [&](Vec3 v) {
        world[12] += v.x;
        world[13] += v.y;
        world[14] += v.z;
    };
    if (auto* lens = std::get_if<core::Canvas2D>(&candidate.projection)) {
        if (action == WorkspaceCameraAction::Zoom) {
            const auto anchor = zoom_anchor.value_or(
                Vec2{viewport.x + viewport.width / 2, viewport.y + viewport.height / 2});
            const auto before = core::canvas_view_matrix(*lens, world, viewport, 0, true);
            const auto old_inverse = before ? core::inverse_affine(*before) : std::nullopt;
            lens->zoom =
                std::clamp(lens->zoom * std::exp(std::clamp(delta.z, -4.0f, 4.0f)), 0.025f, 64.0f);
            const auto after = core::canvas_view_matrix(*lens, world, viewport, 0, true);
            const auto new_inverse = after ? core::inverse_affine(*after) : std::nullopt;
            if (!old_inverse || !new_inverse)
                return false;
            const Vec3 reference{anchor.x, anchor.y, 0};
            translate(sub(core::transform_point(*old_inverse, reference),
                          core::transform_point(*new_inverse, reference)));
        } else if (action == WorkspaceCameraAction::Pan) {
            const auto matrix = core::canvas_view_matrix(*lens, world, viewport, 0, true);
            const auto inverse = matrix ? core::inverse_affine(*matrix) : std::nullopt;
            if (!inverse)
                return false;
            translate(core::transform_vector(
                *inverse, {-delta.x * viewport.width, -delta.y * viewport.height, 0}));
        } else
            return false;
        if (!core::canvas_view_matrix(*lens, world, viewport, 0, true))
            return false;
    } else {
        const auto matrices = core::camera_matrices(candidate.projection, world, viewport);
        const auto pose = matrices ? core::inverse_affine(matrices->view) : std::nullopt;
        if (!pose)
            return false;
        world = *pose; // orthonormal camera frame, independent of authored parent scale
        const Vec3 eye{world[12], world[13], world[14]};
        const Vec3 forward = core::transform_vector(world, {0, 0, -1});
        const auto target = orbit_target.value_or(add(eye, mul(forward, 10)));
        const auto offset = sub(eye, target);
        const float distance = std::max(.01f, std::sqrt(dot(offset, offset)));
        const auto* orthographic = std::get_if<core::Orthographic3D>(&candidate.projection);
        const float extent =
            orthographic
                ? orthographic->vertical_size
                : 2 * distance *
                      std::tan(
                          std::get<core::Perspective3D>(candidate.projection).vertical_fov_degrees /
                          degrees / 2);
        if (action == WorkspaceCameraAction::Pan) {
            translate(
                core::transform_vector(world, {-delta.x * extent * viewport.width / viewport.height,
                                               delta.y * extent, 0}));
        } else if (action == WorkspaceCameraAction::Zoom) {
            if (auto* ortho = std::get_if<core::Orthographic3D>(&candidate.projection))
                ortho->vertical_size =
                    std::clamp(ortho->vertical_size * std::exp(-delta.z), .01f, 100000.0f);
            else {
                // Dolly along the view axis, not toward the Euclidean orbit
                // radius. Exponential motion alone stalls near the pivot and
                // becomes unstable after crossing it. Use a continuous,
                // invertible depth coordinate: logarithmic far from the target,
                // linear at and behind it with a useful minimum travel rate.
                const auto& perspective = std::get<core::Perspective3D>(candidate.projection);
                const double minimum = std::max(.1, 10.0 * perspective.near_clip);
                const double depth = -static_cast<double>(dot(offset, forward));
                const double coordinate =
                    depth > minimum ? std::log(depth / minimum) : depth / minimum - 1.;
                const double next = coordinate - std::clamp(double(delta.z), -2., 2.);
                const double next_depth = minimum * (next > 0. ? std::exp(next) : 1. + next);
                translate(mul(forward, static_cast<float>(depth - next_depth)));
            }
        } else if (action == WorkspaceCameraAction::Fly) {
            translate(core::transform_vector(world, mul(delta, std::max(1.0f, extent) * .04f)));
        } else {
            // World-up yaw followed by camera-local pitch. Apply the exact
            // same rotation to the orbit offset to keep the target fixed.
            // Scale both axes against the larger viewport span so horizontal
            // and vertical drags rotate isotropically in screen pixels.
            constexpr float orbit_degrees_per_span = 120.0f;
            const float span = std::max(viewport.width, viewport.height);
            const float yaw_deg = -delta.x * (viewport.width / span) * orbit_degrees_per_span;
            const float pitch_deg = -delta.y * (viewport.height / span) * orbit_degrees_per_span;
            core::Transform yaw, pitch;
            yaw.rotation = core::euler_yxz_degrees({0, yaw_deg, 0});
            pitch.rotation = core::euler_yxz_degrees({pitch_deg, 0, 0});
            const auto y = core::local_matrix(yaw), p = core::local_matrix(pitch);
            if (!y || !p)
                return false;
            auto rotated = core::multiply(core::multiply(*y, world), *p);
            Vec3 next_eye = eye;
            if (action == WorkspaceCameraAction::Orbit) {
                auto inverse = core::inverse_affine(world);
                if (!inverse)
                    return false;
                next_eye =
                    add(target,
                        core::transform_vector(rotated, core::transform_vector(*inverse, offset)));
            }
            world = rotated;
            world[12] = next_eye.x;
            world[13] = next_eye.y;
            world[14] = next_eye.z;
        }
        if (!core::camera_matrices(candidate.projection, world, viewport))
            return false;
    }
    view = std::move(candidate);
    return true;
}

bool ViewportEditOverlay::writable(const core::MountedStage& stage,
                                   const core::MountedStageNode& node) const
{
    // Stage tooling may only mutate its own focused Shell record. A Room
    // semantic target needs a separate Room-owned CommandBus transaction.
    if (!std::holds_alternative<core::ShellPresentationOwner>(stage.key.owner) ||
        node.room_authoring_target)
        return false;
    if (m_composition_owner) {
        const auto& instances = node.key.address.composition_instances;
        return node.authored.record ==
                   std::variant<core::StageId, core::CompositionId>{*m_composition_owner} &&
               instances.size() == 1 && instances.front().size() == 1 &&
               instances.front().front().text() == "preview-instance" &&
               stage.stage.text() == "preview-composition";
    }
    return node.key.address.composition_instances.empty() &&
           node.authored.record == std::variant<core::StageId, core::CompositionId>{stage.stage};
}

namespace {
std::string_view transform_field(EditTool tool)
{
    switch (tool) {
    case EditTool::Select:
    case EditTool::Move:
        return "transform.position";
    case EditTool::Rotate:
        return "transform.rotationDeg";
    case EditTool::Scale:
        return "transform.scale";
    case EditTool::Pivot:
        return "transform.pivot";
    }
    return "";
}
} // namespace

const core::CompositionTransformBinding*
ViewportEditOverlay::input_handle(const core::MountedStage& stage,
                                  const core::MountedStageNode& node, EditOperation operation) const
{
    if (m_composition_owner || node.key.address.composition_instances.size() != 1)
        return nullptr;
    const auto& path = node.key.address.composition_instances.front();
    const auto mount = std::ranges::find_if(stage.nodes, [&](const auto& candidate) {
        return writable(stage, candidate) && candidate.key.address.terminal == path &&
               candidate.composition &&
               node.authored.record ==
                   std::variant<core::StageId, core::CompositionId>{*candidate.composition};
    });
    const auto found = node.transform_bindings.find(std::string(transform_field(operation.tool)));
    if (mount == stage.nodes.end() || found == node.transform_bindings.end() ||
        !found->second.viewport_handle || operation.tool == EditTool::Rotate ||
        (found->second.kind != core::CompositionInputKind::Vec2 &&
         found->second.kind != core::CompositionInputKind::Vec3) ||
        (found->second.kind == core::CompositionInputKind::Vec2 &&
         (operation.axis == EditAxis::Z || operation.axis == EditAxis::XZ ||
          operation.axis == EditAxis::YZ)))
        return nullptr;
    return &found->second;
}

bool ViewportEditOverlay::can_transform(const core::MountedStage& stage,
                                        const core::MountedStageNode& node, EditOperation operation,
                                        const core::StageEvaluationSamples* samples) const
{
    if (operation.compensated_pivot)
        return stage.space == core::StageSpace::Canvas2D && operation.tool == EditTool::Pivot &&
               writable(stage, node) && !node.transform_bindings.contains("transform.position") &&
               !node.transform_bindings.contains("transform.pivot");
    if (stage.space == core::StageSpace::Canvas2D && operation.tool == EditTool::Pivot &&
        writable(stage, node))
        return false; // Direct Canvas2D handles must use the compensated operation.
    if (operation.tool == EditTool::Select) {
        operation.tool = EditTool::Move;
        if (can_transform(stage, node, operation, samples))
            return true;
        operation.tool = EditTool::Rotate;
        return can_transform(stage, node, operation, samples);
    }
    if (writable(stage, node))
        return !node.transform_bindings.contains(std::string(transform_field(operation.tool)));
    if (!input_handle(stage, node, operation))
        return false;
    // The sampled pose is not an inverse of a replaced or additively driven
    // input. Do not bake motion into a persistent Stage override. Disposable
    // samples from earlier gestures, on the other hand, are valid bases.
    const auto writes_channel = [&](const auto& layer) {
        const auto found = layer.find(node.occurrence);
        if (found == layer.end())
            return false;
        switch (operation.tool) {
        case EditTool::Select:
        case EditTool::Move:
            return found->second.position.has_value();
        case EditTool::Scale:
            return found->second.scale.has_value();
        case EditTool::Pivot:
            return found->second.pivot.has_value();
        case EditTool::Rotate:
            return found->second.rotation.has_value();
        }
        return false;
    };
    return !samples ||
           (!writes_channel(samples->motion_replace) && !writes_channel(samples->motion_additive) &&
            !writes_channel(samples->finite));
}

bool ViewportEditOverlay::can_edit_stage_parameter(
    const core::MountedStage& stage, const core::MountedStageNode& node, std::string_view parameter,
    const core::StageEvaluationSamples* samples) const
{
    if (!writable(stage, node))
        return false;
    if (node.transform_bindings.contains(std::string(parameter)))
        return false;
    if (!core::stage_parameter(node.attachments, node.flatten, parameter))
        return false;
    for (const auto& driver : node.reactive_drivers)
        if (driver.property == core::ReactiveProperty::StageParameter &&
            driver.parameter == parameter)
            return false;
    if (!samples)
        return true;
    const auto writes_parameter =
        [&](const core::StageEvaluationSamples::StageParameterSamples& layer) {
            const auto found = layer.find(node.occurrence);
            return found != layer.end() && found->second.contains(std::string(parameter));
        };
    if (writes_parameter(samples->parameter_motion_replace) ||
        writes_parameter(samples->parameter_motion_finite) ||
        writes_parameter(samples->parameter_motion_additive))
        return false;
    if (const auto controller = samples->controllers.find(node.occurrence);
        controller != samples->controllers.end() &&
        controller->second.stage_parameters.contains(std::string(parameter)))
        return false;
    return true;
}

bool ViewportEditOverlay::begin_canvas_move(const core::MountedStage& stage,
                                            const core::CanvasStageOutputFrame& output,
                                            core::StageOccurrenceId occurrence, Vec2 pointer,
                                            std::uint64_t generation, EditOperation operation)
{
    if (dragging() || stage.space != core::StageSpace::Canvas2D || stage.key != output.stage ||
        !output.viewport.contains(pointer))
        return false;
    const auto node = std::ranges::find_if(
        stage.nodes, [&](const auto& item) { return item.occurrence == occurrence; });
    if (node == stage.nodes.end() || !can_transform(stage, *node, operation))
        return false;
    const auto camera = std::ranges::find_if(
        stage.nodes, [&](const auto& item) { return item.occurrence == output.camera; });
    const auto evaluated = [&](core::StageOccurrenceId id) {
        return std::ranges::find_if(output.evaluated_nodes,
                                    [&](const auto& item) { return item.occurrence == id; });
    };
    const auto camera_pose = evaluated(output.camera);
    const auto node_pose = evaluated(occurrence);
    if (camera == stage.nodes.end() || camera_pose == output.evaluated_nodes.end() ||
        node_pose == output.evaluated_nodes.end())
        return false;
    auto view = core::canvas_view_matrix(output.projection, output.camera_world, output.viewport,
                                         node->canvas.zpos, node->canvas.zzoom);
    if (!view)
        return false;
    const auto reference_to_world = core::inverse_affine(*view);
    if (!reference_to_world)
        return false;
    core::Mat4 parent_world = core::identity_matrix;
    if (node->parent) {
        const auto parent = evaluated(*node->parent);
        if (parent == output.evaluated_nodes.end())
            return false;
        parent_world = parent->transform.world;
        *view = core::multiply(*view, parent_world);
    }
    const auto inverse = core::inverse_affine(*view);
    if (!inverse)
        return false;
    if (operation.tool == EditTool::Pivot && !core::inverse_affine(node_pose->transform.world))
        return false;
    const auto position = node_pose->transform.local.position;
    if (operation.tool == EditTool::Rotate)
        operation.axis = EditAxis::Z;
    if ((operation.tool == EditTool::Move || operation.tool == EditTool::Pivot) &&
        operation.axis == EditAxis::Z)
        return false;
    m_drags.push_back(Drag{{node->authored, occurrence, position},
                           position,
                           node_pose->transform.local,
                           pointer,
                           *inverse,
                           generation,
                           operation,
                           output.viewport.height});
    m_drags.back().parent_world = parent_world;
    m_drags.back().reference_to_world = *reference_to_world;
    if (const auto* binding = input_handle(stage, *node, operation))
        m_drags.back().planar_handle = binding->kind == core::CompositionInputKind::Vec2;
    auto& drag = m_drags.back();
    if (operation.compensated_pivot)
        drag.move.pivot = drag.original_transform.pivot;
    const auto center = core::transform_point(*view, position);
    if (operation.tool == EditTool::Rotate &&
        std::hypot(pointer.x - center.x, pointer.y - center.y) > 1e-5f) {
        drag.arc = CanvasRotationArc{{center.x, center.y}, pointer, 0, occurrence, output.camera};
        drag.arc_camera_source = camera->authored;
    }
    if (operation.tool == EditTool::Scale && operation.axis != EditAxis::Free) {
        const auto local = core::local_matrix(node_pose->transform.local);
        if (!local) {
            cancel();
            return false;
        }
        const auto direction =
            core::transform_vector(core::multiply(*view, *local), axis_vector(operation.axis));
        const auto length = std::hypot(direction.x, direction.y);
        if (!std::isfinite(length) || length < 1e-5f) {
            cancel();
            return false;
        }
        drag.canvas_scale_direction = Vec2{direction.x / length, direction.y / length};
    }
    return true;
}

bool ViewportEditOverlay::begin_canvas_group_move(
    const core::MountedStage& stage, const core::CanvasStageOutputFrame& output,
    std::span<const core::StageOccurrenceId> occurrences, Vec2 pointer, std::uint64_t generation,
    EditAxis axis)
{
    if (dragging() || occurrences.empty())
        return false;
    std::vector<Drag> candidates;
    for (const auto occurrence : occurrences) {
        // Validate every selected node before pruning descendants, including private
        // Composition children and nodes whose parent transform is singular.
        const auto node = std::ranges::find_if(
            stage.nodes, [&](const auto& item) { return item.occurrence == occurrence; });
        if (node == stage.nodes.end() || !writable(stage, *node))
            return false;
        ViewportEditOverlay candidate(m_composition_owner);
        if (!candidate.begin_canvas_move(stage, output, occurrence, pointer, generation,
                                         {EditTool::Move, axis}))
            return false;
        if (std::ranges::none_of(
                candidates, [&](const auto& drag) { return drag.move.occurrence == occurrence; }))
            candidates.push_back(std::move(candidate.m_drags.front()));
    }
    m_drags = group_roots(stage, occurrences, std::move(candidates));
    return dragging();
}

std::vector<ViewportEditOverlay::Drag>
ViewportEditOverlay::group_roots(const core::MountedStage& stage,
                                 std::span<const core::StageOccurrenceId> occurrences,
                                 std::vector<Drag> candidates)
{
    std::vector<Drag> roots;
    for (const auto& candidate : candidates) {
        auto node = std::ranges::find_if(stage.nodes, [&](const auto& item) {
            return item.occurrence == candidate.move.occurrence;
        });
        bool covered = false;
        while (node != stage.nodes.end() && node->parent) {
            const auto parent = *node->parent;
            if (std::ranges::find(occurrences, parent) != occurrences.end()) {
                covered = true;
                break;
            }
            node = std::ranges::find_if(
                stage.nodes, [&](const auto& item) { return item.occurrence == parent; });
        }
        if (!covered)
            roots.push_back(candidate);
    }
    return roots;
}

bool ViewportEditOverlay::begin_canvas_resize(const core::MountedStage& stage,
                                              const core::CanvasStageOutputFrame& output,
                                              core::StageOccurrenceId occurrence, Vec2 pointer,
                                              BoundsCorner corner, std::uint64_t generation,
                                              bool normalized)
{
    if (dragging() || stage.space != core::StageSpace::Canvas2D || stage.key != output.stage ||
        !output.viewport.contains(pointer))
        return false;
    const auto node = std::ranges::find_if(
        stage.nodes, [&](const auto& item) { return item.occurrence == occurrence; });
    if (node == stage.nodes.end() || !editable_canvas_bounds(*node) || !writable(stage, *node))
        return false;
    const auto inverse = canvas_resize_basis(output, *node);
    const auto bounds =
        displayed_bounds(occurrence, generation).value_or(*editable_canvas_bounds(*node));
    if (!inverse || !resize_canvas_rect(bounds, corner, {}, normalized))
        return false;
    Vec2 snap_units_per_local{1, 1};
    if (normalized) {
        // A normalized rectangle is dimensionless. Convert its local axes
        // to logical Canvas units before quantizing the pointer displacement.
        const auto pose = std::ranges::find(output.evaluated_nodes, occurrence,
                                            &core::EvaluatedStageNode::occurrence);
        if (pose == output.evaluated_nodes.end())
            return false;
        const auto x = core::transform_vector(pose->transform.world, {1, 0, 0});
        const auto y = core::transform_vector(pose->transform.world, {0, 1, 0});
        snap_units_per_local = {std::hypot(x.x, x.y), std::hypot(y.x, y.y)};
        if (!std::isfinite(snap_units_per_local.x) || snap_units_per_local.x <= 0 ||
            !std::isfinite(snap_units_per_local.y) || snap_units_per_local.y <= 0)
            return false;
    }
    m_resize = Resize{{node->authored, occurrence, bounds},
                      bounds,
                      pointer,
                      *inverse,
                      corner,
                      generation,
                      normalized,
                      snap_units_per_local};
    return true;
}

std::optional<ViewportEditOverlay::BoundsSample>
ViewportEditOverlay::bounds_sample(std::uint64_t generation) const
{
    return m_resize && m_resize->generation == generation ? std::optional{m_resize->sample}
                                                          : std::nullopt;
}

namespace {
using AttachmentGeometry = ViewportEditOverlay::BoundsSample::Attachment;

std::optional<AttachmentGeometry> editable_attachment(const core::StageAttachment& attachment)
{
    if (const auto* region = std::get_if<core::InputRegion>(&attachment)) {
        if (std::holds_alternative<core::InputBox>(region->shape))
            return AttachmentGeometry{region->id, region->shape};
    } else if (const auto* drop = std::get_if<core::DropSurface>(&attachment)) {
        if (const auto* plane = std::get_if<core::WorldDropPlane>(&drop->geometry))
            return AttachmentGeometry{std::nullopt, plane->region.bounds};
    }
    return std::nullopt;
}

float axis_component(Vec3 value, unsigned axis)
{
    return axis == 0 ? value.x : axis == 1 ? value.y : value.z;
}

void set_axis_component(Vec3& value, unsigned axis, float component)
{
    (axis == 0 ? value.x : axis == 1 ? value.y : value.z) = component;
}
} // namespace

core::WorldPrimitive
ViewportEditOverlay::displayed_attachment_geometry(core::StageOccurrenceId occurrence,
                                                   const BoundsSample::Attachment& authored,
                                                   std::uint64_t generation) const
{
    const auto matches = [&](const BoundsSample& sample) {
        return sample.occurrence == occurrence && sample.attachment &&
               sample.attachment->region == authored.region &&
               sample.attachment->geometry.index() == authored.geometry.index();
    };
    if (const auto active = bounds_sample(generation); active && matches(*active))
        return active->attachment->geometry;
    for (auto it = m_released.rbegin(); it != m_released.rend(); ++it)
        if (it->generation == generation && it->bounds && matches(*it->bounds))
            return it->bounds->attachment->geometry;
    return authored.geometry;
}

std::vector<ViewportEditOverlay::AttachmentHandle>
ViewportEditOverlay::attachment_handles(const core::WorldStageOutputFrame& output,
                                        const core::MountedStageNode& node,
                                        std::uint64_t generation) const
{
    const auto pose = std::ranges::find(output.evaluated_nodes, node.occurrence,
                                        &core::EvaluatedStageNode::occurrence);
    if (pose == output.evaluated_nodes.end())
        return {};
    const auto& world = pose->transform.world;
    std::vector<AttachmentHandle> handles;
    for (const auto& attachment : node.attachments) {
        auto target = editable_attachment(attachment);
        if (!target)
            continue;
        target->geometry = displayed_attachment_geometry(node.occurrence, *target, generation);
        Vec3 lo, hi;
        unsigned dimensions;
        if (const auto* box = std::get_if<core::InputBox>(&target->geometry)) {
            lo = box->minimum;
            hi = box->maximum;
            dimensions = 3;
        } else {
            const auto r = std::get<Rect>(target->geometry);
            lo = {r.x, r.y, 0};
            hi = {r.x + r.width, r.y + r.height, 0};
            dimensions = 2;
        }
        for (unsigned axis = 0; axis < dimensions; ++axis) {
            Vec3 local_axis{};
            set_axis_component(local_axis, axis, 1);
            const auto world_axis = core::transform_vector(world, local_axis);
            const WorldGestureFrame constraint{.operation = {EditTool::Move, EditAxis::X},
                                               .world_axis = world_axis};
            for (const bool maximum : {false, true}) {
                auto center = mul(add(lo, hi), .5f);
                set_axis_component(center, axis, axis_component(maximum ? hi : lo, axis));
                const auto anchor = core::transform_point(world, center);
                const auto point = project_world_point(output, anchor);
                // Face-on axes have no stable screen-space inverse.
                if (point && output.viewport.contains(*point) &&
                    world_translation_delta(output, anchor, constraint, {}))
                    handles.push_back({*target, *point, anchor, world_axis, axis, maximum});
            }
        }
    }
    return handles;
}

std::optional<ViewportEditOverlay::AttachmentHandle> ViewportEditOverlay::hit_attachment_handle(
    const core::WorldStageOutputFrame& output, const core::MountedStageNode& node,
    std::uint64_t generation, Vec2 pointer, float radius) const
{
    std::optional<AttachmentHandle> result;
    float distance = radius;
    for (const auto& handle : attachment_handles(output, node, generation)) {
        const auto candidate = std::hypot(pointer.x - handle.point.x, pointer.y - handle.point.y);
        if (candidate < distance) {
            result = handle;
            distance = candidate;
        }
    }
    return result;
}

bool ViewportEditOverlay::begin_attachment_resize(const core::MountedStage& stage,
                                                  const core::WorldStageOutputFrame& output,
                                                  core::StageOccurrenceId occurrence, Vec2 pointer,
                                                  const AttachmentHandle& handle,
                                                  std::uint64_t generation)
{
    if (dragging() || stage.space != core::StageSpace::World3D || stage.key != output.stage ||
        !output.viewport.contains(pointer))
        return false;
    const auto node =
        std::ranges::find(stage.nodes, occurrence, &core::MountedStageNode::occurrence);
    if (node == stage.nodes.end() || !writable(stage, *node))
        return false;
    const auto handles = attachment_handles(output, *node, generation);
    const auto admitted = std::ranges::find_if(handles, [&](const auto& h) {
        return h.attachment == handle.attachment && h.axis == handle.axis &&
               h.maximum == handle.maximum && h.point == handle.point;
    });
    if (admitted == handles.end())
        return false;
    m_resize = Resize{{node->authored, occurrence, {}, admitted->attachment},
                      {},
                      pointer,
                      core::identity_matrix,
                      BoundsCorner::NorthWest,
                      generation,
                      false};
    m_resize->attachment =
        Resize::AttachmentProjection{*admitted, core::WorldStageOutputFrame{output.stage,
                                                                            output.camera,
                                                                            output.viewport,
                                                                            output.admits_input,
                                                                            output.projection,
                                                                            output.camera_world,
                                                                            output.matrices,
                                                                            {},
                                                                            {},
                                                                            {}}};
    return true;
}

bool ViewportEditOverlay::begin_world_text_resize(const core::MountedStage& stage,
                                                  const core::WorldStageOutputFrame& output,
                                                  core::StageOccurrenceId occurrence, Vec2 pointer,
                                                  BoundsCorner corner, std::uint64_t generation)
{
    if (dragging() || stage.space != core::StageSpace::World3D || stage.key != output.stage ||
        !output.viewport.contains(pointer))
        return false;
    const auto node =
        std::ranges::find(stage.nodes, occurrence, &core::MountedStageNode::occurrence);
    if (node == stage.nodes.end() || !writable(stage, *node))
        return false;
    const auto bounds = editable_canvas_bounds(*node);
    const auto basis = world_text_basis(output, occurrence);
    const auto inverse = basis ? core::inverse_affine(*basis) : std::nullopt;
    if (!bounds || !inverse)
        return false;
    const auto local = world_text_pointer(output.projection, output.camera_world, output.viewport,
                                          *inverse, pointer);
    if (!local)
        return false;
    const auto original = displayed_bounds(occurrence, generation).value_or(*bounds);
    if (!resize_canvas_rect(original, corner, {}, false))
        return false;
    const auto x = core::transform_vector(*basis, {1, 0, 0});
    const auto y = core::transform_vector(*basis, {0, 1, 0});
    const Vec2 units{std::sqrt(dot(x, x)), std::sqrt(dot(y, y))};
    if (!std::isfinite(units.x) || !std::isfinite(units.y) || units.x <= 0 || units.y <= 0)
        return false;
    m_resize = Resize{
        {node->authored, occurrence, original},
        original,
        pointer,
        *inverse,
        corner,
        generation,
        false,
        units,
        Resize::WorldProjection{output.projection, output.camera_world, output.viewport, *local}};
    return true;
}

std::optional<Rect> ViewportEditOverlay::displayed_bounds(core::StageOccurrenceId occurrence,
                                                          std::uint64_t generation) const
{
    if (const auto active = bounds_sample(generation);
        active && !active->attachment && active->occurrence == occurrence)
        return active->bounds;
    for (auto it = m_released.rbegin(); it != m_released.rend(); ++it)
        if (it->generation == generation && it->bounds && !it->bounds->attachment &&
            it->bounds->occurrence == occurrence)
            return it->bounds->bounds;
    return std::nullopt;
}

core::StageBoundsSamples
ViewportEditOverlay::displayed_bounds_samples(std::uint64_t generation) const
{
    core::StageBoundsSamples result;
    for (const auto& entry : m_released)
        if (entry.generation == generation && entry.bounds && !entry.bounds->attachment)
            result.insert_or_assign(entry.bounds->occurrence, entry.bounds->bounds);
    if (const auto active = bounds_sample(generation); active && !active->attachment)
        result.insert_or_assign(active->occurrence, active->bounds);
    return result;
}

std::optional<ViewportEditOverlay::BoundsSample>
ViewportEditOverlay::promote_bounds(std::string id, std::uint64_t generation)
{
    auto resize = std::exchange(m_resize, std::nullopt);
    if (!resize || resize->generation != generation ||
        (resize->attachment ? resize->sample.attachment == resize->attachment->handle.attachment
                            : resize->sample.bounds == resize->original) ||
        id.empty() || std::ranges::any_of(m_released, [&](const auto& entry) {
            return entry.id == id || entry.generation != generation;
        }))
        return std::nullopt;
    m_released.push_back({std::move(id), generation, {}, resize->sample});
    return resize->sample;
}

bool ViewportEditOverlay::begin_world_move(const core::MountedStage& stage,
                                           const core::WorldStageOutputFrame& output,
                                           core::StageOccurrenceId occurrence, Vec2 pointer,
                                           std::uint64_t generation, EditOperation operation,
                                           std::optional<Vec3> shared_anchor)
{
    if (dragging() || stage.space != core::StageSpace::World3D || stage.key != output.stage ||
        !output.viewport.contains(pointer))
        return false;
    const auto node = std::ranges::find_if(
        stage.nodes, [&](const auto& n) { return n.occurrence == occurrence; });
    if (node == stage.nodes.end() || !can_transform(stage, *node, operation))
        return false;
    const auto evaluated = [&](core::StageOccurrenceId id) {
        return std::ranges::find_if(output.evaluated_nodes,
                                    [&](const auto& n) { return n.occurrence == id; });
    };
    const auto pose = evaluated(occurrence);
    if (pose == output.evaluated_nodes.end())
        return false;
    const auto authored_parent = authored_parent_world(stage, output, *node);
    if (!authored_parent)
        return false;
    const auto parent = *authored_parent;
    const auto local = pose->transform.local;
    const auto anchor = operation.tool == EditTool::Pivot
                            ? core::transform_point(pose->transform.world, {})
                            : shared_anchor.value_or(core::transform_point(parent, local.position));
    auto drag = make_world_drag({node->authored, occurrence, local.position}, local, parent, output,
                                pointer, generation, operation, anchor);
    if (!drag)
        return false;
    if (const auto* binding = input_handle(stage, *node, operation))
        drag->planar_handle = binding->kind == core::CompositionInputKind::Vec2;
    m_drags.push_back(std::move(*drag));
    return true;
}

std::optional<ViewportEditOverlay::ModelGestureFrame> ViewportEditOverlay::model_gesture_frame(
    const core::MountedStage& stage, const core::MountedStageNode& node,
    const core::WorldStageOutputFrame& output, const core::StageEvaluationSamples& samples,
    std::uint32_t index) const
{
    if (stage.space != core::StageSpace::World3D || stage.key != output.stage ||
        !writable(stage, node) || !core::stage_node_visible(stage, node))
        return std::nullopt;
    const core::Model* model = nullptr;
    for (const auto& attachment : node.attachments)
        if (const auto* value = std::get_if<core::Model>(&attachment))
            model = value;
    if (!model)
        return std::nullopt;
    const auto key = std::ranges::find_if(model->node_keys, [&](const auto& item) {
        return item.second == index && model->resolve_writable_node(item.first) == index;
    });
    if (key == model->node_keys.end())
        return std::nullopt;
    // A sampled Motion Track may replace or multiply the very channel that
    // an authored override would write. Never bake a transient scrub pose
    // back into an authored value. Neutral restores the writable rest basis.
    const auto motion_driven = [&](const auto& layer) {
        const auto occurrence = layer.find(node.occurrence);
        return occurrence != layer.end() && occurrence->second.contains(index);
    };
    if (motion_driven(samples.model_motion_replace) || motion_driven(samples.model_motion_finite) ||
        motion_driven(samples.model_motion_additive))
        return std::nullopt;
    std::optional<core::TransformOverride> additive;
    for (const auto& entry : model->occurrence.local_overrides)
        if (entry.node == index && entry.additive)
            additive = entry.transform;
    const auto owner = std::ranges::find(output.evaluated_nodes, node.occurrence,
                                         &core::EvaluatedStageNode::occurrence);
    const auto input = samples.model_pose_inputs.find(node.occurrence);
    if (owner == output.evaluated_nodes.end() || input == samples.model_pose_inputs.end() ||
        !input->second || !input->second->model)
        return std::nullopt;
    const auto& input_pose = *input->second;
    if ((index < input_pose.clips.size() && input_pose.clips[index] != core::TransformOverride{}) ||
        input_pose.desired.contains(index) || samples.controllers.contains(node.occurrence))
        return std::nullopt;
    const auto disposable = samples.model_disposable.find(node.occurrence);
    const auto cached = output.model_poses.find(node.occurrence);
    std::optional<core::PreparedModelStaticPose> temporary;
    const core::PreparedModelStaticPose* pose = nullptr;
    if (cached != output.model_poses.end() && disposable == samples.model_disposable.end()) {
        // Reuse the exact evaluated output. A stationary selection must not
        // recompute the entire hierarchy on every hover and gizmo draw.
        pose = &cached->second;
    } else {
        auto evaluated = core::evaluate_sampled_model_pose(
            *model, node.occurrence, samples, owner->transform.world,
            disposable == samples.model_disposable.end()
                ? std::map<std::uint32_t, core::TransformOverride>{}
                : disposable->second);
        if (!evaluated)
            return std::nullopt;
        temporary = std::move(evaluated).value();
        pose = &*temporary;
    }
    const auto target = std::ranges::find(pose->nodes, index, &core::PreparedModelNodePose::node);
    if (target == pose->nodes.end())
        return std::nullopt;
    const auto local =
        target->local_trs ? target->local_trs : core::decompose_model_rest_matrix(target->local);
    if (!local)
        return std::nullopt;
    const auto inverse = core::inverse_affine(target->local);
    if (!inverse)
        return std::nullopt;
    auto parent = core::multiply(target->world, *inverse);
    if (!core::inverse_affine(parent))
        return std::nullopt;
    return ModelGestureFrame{key->first, parent, *local, additive};
}

bool ViewportEditOverlay::begin_model_move(const core::MountedStage& stage,
                                           const core::MountedStageNode& node,
                                           const core::WorldStageOutputFrame& output,
                                           const core::StageEvaluationSamples& samples,
                                           std::uint32_t index, Vec2 pointer,
                                           std::uint64_t generation, EditOperation operation)
{
    if (dragging() || operation.tool == EditTool::Pivot || !output.viewport.contains(pointer))
        return false;
    // Model ordinals are tied to the current document. Wait for the previous
    // Model release to be acknowledged before taking another Model baseline.
    if (std::ranges::any_of(m_released, [](const auto& entry) {
            return std::ranges::any_of(
                entry.samples, [](const auto& sample) { return sample.model_node.has_value(); });
        }))
        return false;
    const auto frame = model_gesture_frame(stage, node, output, samples, index);
    if (!frame)
        return false;
    auto drag = make_world_drag({node.authored, node.occurrence, frame->local.position},
                                frame->local, frame->parent, output, pointer, generation, operation,
                                core::transform_point(frame->parent, frame->local.position));
    if (!drag)
        return false;
    drag->model_node = index;
    drag->model_key = frame->key;
    drag->model_additive = frame->additive;
    m_drags.push_back(std::move(*drag));
    return true;
}

std::optional<std::string> ViewportEditOverlay::active_model_key() const
{
    if (m_drags.size() == 1 && m_drags.front().model_node)
        return m_drags.front().model_key;
    return std::nullopt;
}

std::optional<core::TransformOverride> ViewportEditOverlay::active_model_commit() const
{
    if (m_drags.size() != 1 || !m_drags.front().model_node)
        return std::nullopt;
    const auto& drag = m_drags.front();
    auto sample = sample_drag(drag);
    if (!drag.model_additive)
        return sample;
    const auto& old = *drag.model_additive;
    const auto& initial = drag.original_transform;
    // The preview is an absolute final sample; the durable edit stays in the
    // authored additive basis. Preserve every untouched sparse channel.
    if (sample.position)
        sample.position =
            add(old.position.value_or(Vec3{}), sub(*sample.position, initial.position));
    if (sample.scale) {
        const auto base = old.scale.value_or(Vec3{1, 1, 1});
        const auto value = *sample.scale;
        sample.scale = Vec3{base.x * value.x / initial.scale.x, base.y * value.y / initial.scale.y,
                            base.z * value.z / initial.scale.z};
    }
    if (sample.rotation) {
        const auto q = initial.rotation;
        const core::Quaternion inverse{-q.x, -q.y, -q.z, q.w};
        sample.rotation =
            product(product(old.rotation.value_or(core::Quaternion{}), inverse), *sample.rotation);
    }
    return sample;
}

core::StageEvaluationSamples::ModelMotionSamples
ViewportEditOverlay::displayed_model_samples(std::uint64_t generation) const
{
    core::StageEvaluationSamples::ModelMotionSamples result;
    const auto merge = [&](core::StageOccurrenceId owner, std::uint32_t index,
                           const core::TransformOverride& sample) {
        auto& target = result[owner][index];
        if (sample.position)
            target.position = sample.position;
        if (sample.rotation)
            target.rotation = sample.rotation;
        if (sample.scale)
            target.scale = sample.scale;
    };
    for (const auto& entry : m_released)
        if (entry.generation == generation)
            for (const auto& sample : entry.samples)
                if (sample.model_node)
                    merge(sample.occurrence, *sample.model_node, sample.transform);
    for (const auto& drag : m_drags)
        if (drag.generation == generation && drag.model_node)
            merge(drag.move.occurrence, *drag.model_node, sample_drag(drag));
    return result;
}

std::optional<ViewportEditOverlay::Drag>
ViewportEditOverlay::make_world_drag(Move move, const core::Transform& local,
                                     const core::Mat4& parent,
                                     const core::WorldStageOutputFrame& output, Vec2 pointer,
                                     std::uint64_t generation, EditOperation operation, Vec3 anchor)
{
    const auto inverse = core::inverse_affine(parent);
    if (!inverse)
        return std::nullopt;
    const auto view_normal =
        Vec3{output.matrices.view[2], output.matrices.view[6], output.matrices.view[10]};
    const auto pivot_view =
        std::holds_alternative<core::Perspective3D>(output.projection)
            ? normalized(sub(core::transform_point(output.camera_world, {}), anchor))
            : normalized(view_normal);
    if (!pivot_view)
        return std::nullopt;
    const auto gesture_frame = world_gesture_frame(parent, local, operation, view_normal);
    if (!gesture_frame)
        return std::nullopt;
    // Constrained translation inverts the scene projection at the pivot;
    // all other geometric gestures use rays from that same scene camera.
    const bool screen_translation =
        operation.geometric &&
        (operation.tool == EditTool::Move || operation.tool == EditTool::Pivot) &&
        operation.axis != EditAxis::Free;
    if (screen_translation && !world_translation_delta(output, anchor, *gesture_frame, {}))
        return std::nullopt;
    auto gizmo_frame = operation.geometric && !screen_translation
                           ? world_gizmo_projection(output, anchor)
                           : std::nullopt;
    if (operation.geometric && !screen_translation && !gizmo_frame)
        return std::nullopt;
    const auto& input_frame = gizmo_frame ? *gizmo_frame : output;
    auto normal = view_normal;
    bool grazing_rotation = false;
    if (planar(operation.axis)) {
        const auto n =
            normalized(cross(gesture_frame->world_axis, gesture_frame->second_world_axis));
        if (!n)
            return std::nullopt;
        normal = *n;
    } else if (operation.geometric && (screen_translation || operation.tool == EditTool::Scale) &&
               operation.axis != EditAxis::Free) {
        const auto n =
            normalized(sub(*pivot_view, mul(gesture_frame->world_axis,
                                            dot(*pivot_view, gesture_frame->world_axis))));
        if (!n)
            return std::nullopt;
        normal = *n;
    } else if (operation.geometric && operation.tool == EditTool::Rotate) {
        normal = gesture_frame->world_axis;
        const auto ray = core::camera_ray(input_frame.projection, input_frame.camera_world,
                                          input_frame.viewport, pointer);
        if (!ray)
            return std::nullopt;
        grazing_rotation = std::abs(dot(ray->direction, normal)) < .05f;
        if (grazing_rotation)
            normal = *pivot_view;
    }
    const auto hit = screen_translation ? std::optional{anchor}
                                        : plane_hit(input_frame, pointer, anchor, normal);
    if (!hit && (operation.tool == EditTool::Move || operation.tool == EditTool::Pivot ||
                 operation.geometric))
        return std::nullopt;
    Drag drag{std::move(move),
              local.position,
              local,
              pointer,
              *inverse,
              generation,
              operation,
              output.viewport.height,
              core::WorldStageOutputFrame{output.stage,
                                          output.camera,
                                          output.viewport,
                                          output.admits_input,
                                          input_frame.projection,
                                          input_frame.camera_world,
                                          input_frame.matrices,
                                          {},
                                          {},
                                          {}},
              anchor,
              normal,
              hit.value_or(anchor),
              parent};
    drag.world_frame = gesture_frame;
    drag.grazing_rotation = grazing_rotation;
    return drag;
}

bool ViewportEditOverlay::begin_world_group_move(
    const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
    std::span<const core::StageOccurrenceId> occurrences, Vec2 pointer, std::uint64_t generation,
    EditAxis axis, bool geometric)
{
    return begin_world_group_transform(stage, output, occurrences, pointer, generation,
                                       {EditTool::Move, axis, EditOrientation::World, geometric});
}

std::optional<ViewportEditOverlay::WorldGroupSelection> ViewportEditOverlay::world_group_selection(
    const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
    std::span<const core::StageOccurrenceId> occurrences, EditOrientation orientation) const
{
    if (stage.space != core::StageSpace::World3D || stage.key != output.stage ||
        occurrences.empty())
        return std::nullopt;
    WorldGroupSelection selection{{}, core::identity_matrix, {}};
    std::vector<core::StageOccurrenceId> unique;
    for (const auto occurrence : occurrences) {
        if (std::ranges::find(unique, occurrence) != unique.end())
            continue;
        const auto pose = std::ranges::find(output.evaluated_nodes, occurrence,
                                            &core::EvaluatedStageNode::occurrence);
        if (pose == output.evaluated_nodes.end())
            return std::nullopt;
        const auto node =
            std::ranges::find(stage.nodes, occurrence, &core::MountedStageNode::occurrence);
        if (node == stage.nodes.end() || !writable(stage, *node) ||
            !can_transform(stage, *node, {EditTool::Move}) ||
            !core::stage_node_visible(stage, *node))
            return std::nullopt;
        const auto parent = authored_parent_world(stage, output, *node);
        if (!parent || !core::inverse_affine(*parent))
            return std::nullopt;
        const auto& local = pose->transform.local;
        selection.centroid =
            add(selection.centroid, core::transform_point(*parent, local.position));
        selection.rotate_writable &= can_transform(stage, *node, {EditTool::Rotate});
        selection.scale_writable &= can_transform(stage, *node, {EditTool::Scale});
        selection.roots.push_back({node->authored, occurrence, *parent, local});
        unique.push_back(occurrence);
    }
    selection.centroid = mul(selection.centroid, 1.f / static_cast<float>(unique.size()));
    if (!finite(selection.centroid))
        return std::nullopt;
    if (m_group_driver && m_group_driver->world && m_group_driver->world->stage == output.stage &&
        m_group_driver->world->camera == output.camera &&
        m_group_driver->operation.orientation == orientation) {
        selection.frame = m_group_driver->parent_world;
    } else if (orientation == EditOrientation::Local) {
        // The last selected node supplies one right-handed frame. Under
        // shear use its authored X and orthogonalized Y, never per-root axes.
        const auto& active = selection.roots.back();
        const auto rotation =
            core::local_matrix(core::Transform{.rotation = active.local.rotation});
        if (!rotation)
            return std::nullopt;
        const auto world = core::multiply(active.parent, *rotation);
        const auto x = normalized(core::transform_vector(world, {1, 0, 0}));
        if (!x)
            return std::nullopt;
        const auto y_axis = core::transform_vector(world, {0, 1, 0});
        const auto y = normalized(sub(y_axis, mul(*x, dot(*x, y_axis))));
        if (!y)
            return std::nullopt;
        const auto z = cross(*x, *y);
        selection.frame = {x->x, x->y, x->z, 0, y->x, y->y, y->z, 0, z.x, z.y, z.z, 0, 0, 0, 0, 1};
    }
    // Validate every member first; only then remove roots covered by a
    // selected ancestor. Descendant pivots still contribute to the centroid.
    std::erase_if(selection.roots, [&](const auto& root) {
        auto node =
            std::ranges::find(stage.nodes, root.occurrence, &core::MountedStageNode::occurrence);
        while (node != stage.nodes.end() && node->parent) {
            if (std::ranges::find(unique, *node->parent) != unique.end())
                return true;
            node =
                std::ranges::find(stage.nodes, *node->parent, &core::MountedStageNode::occurrence);
        }
        return false;
    });
    return selection;
}

namespace {
WorldGroupTransformBasis group_basis(const WorldGestureFrame& frame)
{
    return {frame.operation.tool, frame.world_axis,
            planar(frame.operation.axis) ? std::optional{frame.second_world_axis} : std::nullopt,
            frame.operation.tool == EditTool::Scale && frame.operation.axis == EditAxis::Free};
}
} // namespace

bool ViewportEditOverlay::world_group_operation_eligible(const WorldGroupSelection& selection,
                                                         const core::WorldStageOutputFrame& output,
                                                         EditOperation operation)
{
    if (selection.roots.empty())
        return false;
    if (operation.tool == EditTool::Move)
        return true;
    if ((operation.tool == EditTool::Rotate && !selection.rotate_writable) ||
        (operation.tool == EditTool::Scale && !selection.scale_writable) ||
        (operation.tool != EditTool::Rotate && operation.tool != EditTool::Scale))
        return false;
    const auto view = normalized(
        Vec3{output.matrices.view[2], output.matrices.view[6], output.matrices.view[10]});
    const auto frame = world_gesture_frame(selection.frame, {}, operation, view);
    if (!frame || frame->local_fallback)
        return false;
    const auto basis = group_basis(*frame);
    return std::ranges::all_of(selection.roots, [&](const auto& root) {
        return world_group_transform_eligible(root.parent, root.local, basis);
    });
}

bool ViewportEditOverlay::begin_world_group_transform(
    const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
    std::span<const core::StageOccurrenceId> occurrences, Vec2 pointer, std::uint64_t generation,
    EditOperation operation)
{
    if (dragging() || !output.viewport.contains(pointer))
        return false;
    const auto selection = world_group_selection(stage, output, occurrences, operation.orientation);
    if (!selection || !world_group_operation_eligible(*selection, output, operation))
        return false;
    const auto& first = selection->roots.front();
    auto driver = make_world_drag({first.source, first.occurrence, {}}, {}, selection->frame,
                                  output, pointer, generation, operation, selection->centroid);
    if (!driver || !driver->world_frame || driver->world_frame->local_fallback)
        return false;
    std::vector<Drag> roots;
    for (const auto& root : selection->roots) {
        const auto inverse = core::inverse_affine(root.parent);
        if (!inverse)
            return false;
        Drag drag{{root.source, root.occurrence, root.local.position},
                  root.local.position,
                  root.local,
                  pointer,
                  *inverse,
                  generation,
                  operation,
                  output.viewport.height};
        drag.parent_world = root.parent;
        drag.group_transform = true;
        if (operation.tool == EditTool::Rotate)
            drag.rotation = root.local.rotation;
        if (operation.tool == EditTool::Scale)
            drag.move.scale = root.local.scale;
        roots.push_back(std::move(drag));
    }
    m_group_driver = std::move(driver);
    m_drags = std::move(roots);
    return true;
}

std::optional<ViewportEditOverlay::Readout> ViewportEditOverlay::readout() const
{
    char summary[192];
    if (m_effect) {
        const auto found = m_effect->sample.parameters.find(m_effect->parameter);
        if (found != m_effect->sample.parameters.end()) {
            if (const auto* number = std::get_if<double>(&found->second)) {
                const bool angle = m_effect->kind == EffectHandleKind::MaskRotation ||
                                   m_effect->kind == EffectHandleKind::DeformAngle ||
                                   m_effect->kind == EffectHandleKind::WeightedRotation;
                std::snprintf(summary, sizeof(summary), angle ? "%.1f°" : "%.2f", *number);
            } else if (const auto* vec = std::get_if<std::array<double, 2>>(&found->second)) {
                std::snprintf(summary, sizeof(summary), "%.2f, %.2f", (*vec)[0], (*vec)[1]);
            } else {
                summary[0] = '\0';
            }
            return Readout{m_effect->label, summary, false};
        }
    }
    if (m_resize) {
        if (const auto& attachment = m_resize->sample.attachment) {
            if (const auto* box = std::get_if<core::InputBox>(&attachment->geometry)) {
                const auto size = sub(box->maximum, box->minimum);
                std::snprintf(summary, sizeof(summary), "%.2f × %.2f × %.2f", size.x, size.y,
                              size.z);
            } else {
                const auto r = std::get<Rect>(attachment->geometry);
                std::snprintf(summary, sizeof(summary), "%.2f × %.2f", r.width, r.height);
            }
            return Readout{attachment->region ? "Resize Input Region" : "Resize Drop Surface",
                           summary, false};
        }
        const auto& r = m_resize->sample.bounds;
        constexpr std::array corners{"NW", "NE", "SW", "SE", "N", "E", "S", "W"};
        std::snprintf(summary, sizeof(summary), "%.2f × %.2f", r.width, r.height);
        return Readout{std::string("Resize · ") + corners[static_cast<int>(m_resize->corner)],
                       summary, false};
    }
    if (m_drags.empty())
        return std::nullopt;
    const auto& d = m_group_driver ? *m_group_driver : m_drags.front();
    const auto operation = d.world_frame ? d.world_frame->operation : d.operation;
    constexpr std::array axes{"Free", "X", "Y", "Z", "XY", "XZ", "YZ", "View"};
    constexpr std::array tools{"Select", "Move", "Rotate", "Scale", "Pivot"};
    auto handle = std::string(tools[static_cast<int>(operation.tool)]) + " · " +
                  axes[static_cast<int>(d.readout_axis.value_or(operation.axis))];
    if (operation.tool == EditTool::Rotate)
        std::snprintf(summary, sizeof(summary), "%+.2f°", d.angle_degrees);
    else if (operation.tool == EditTool::Scale) {
        const auto s = d.move.scale.value_or(d.original_transform.scale);
        if (m_group_driver) {
            const auto factor = operation.axis == EditAxis::Z ? s.z
                                : operation.axis == EditAxis::Y || operation.axis == EditAxis::YZ
                                    ? s.y
                                    : s.x;
            std::snprintf(summary, sizeof(summary), "×%.3f", factor);
        } else
            std::snprintf(summary, sizeof(summary), "%.3f / %.3f / %.3f", s.x, s.y, s.z);
    } else {
        const auto v =
            operation.tool == EditTool::Pivot
                ? sub(d.move.pivot.value_or(d.original_transform.pivot), d.original_transform.pivot)
                : core::transform_vector(d.parent_world, sub(d.move.position, d.original));
        std::snprintf(summary, sizeof(summary), "%+.2f / %+.2f / %+.2f", v.x, v.y, v.z);
    }
    return Readout{std::move(handle), summary, local_fallback()};
}

bool ViewportEditOverlay::update(Vec2 pointer, std::uint64_t generation, CanvasModifiers modifiers)
{
    if (m_effect) {
        if (m_effect->generation != generation) {
            cancel();
            return false;
        }
        auto& e = *m_effect;
        std::optional<Vec2> cur_local;
        if (e.world) {
            const auto local =
                world_text_pointer(e.world->projection, e.world->camera_world, e.world->viewport,
                                   e.world->world_to_local, pointer);
            if (local)
                cur_local = Vec2{local->x, local->y};
        } else {
            const auto local =
                core::transform_point(e.reference_to_local, {pointer.x, pointer.y, 0});
            if (std::isfinite(local.x) && std::isfinite(local.y))
                cur_local = Vec2{local.x, local.y};
        }
        if (!cur_local)
            return false;
        const auto snap = m_snap.value_or(ViewportSnapConfig{false, 8, 15, .1f});
        const bool do_snap = snap.enabled != modifiers.ctrl_or_cmd;
        const auto snap_val = [&](double v, double step) {
            return do_snap && step > 0 ? std::round(v / step) * step : v;
        };
        const Vec2 delta_local{cur_local->x - e.start_local.x, cur_local->y - e.start_local.y};
        const double w = e.rect.width;
        const double h = e.rect.height;
        const double up = e.y_up ? -1.0 : 1.0;
        const auto local_to_uv = [&](Vec2 p) -> std::array<double, 2> {
            return {
                (static_cast<double>(p.x) - e.rect.x) / w,
                e.y_up ? 1.0 - (static_cast<double>(p.y) - e.rect.y) / h
                       : (static_cast<double>(p.y) - e.rect.y) / h,
            };
        };
        core::StageParameterValue next = e.original;
        switch (e.kind) {
        case EffectHandleKind::MaskOffset: {
            const auto orig = std::get<std::array<double, 2>>(e.original);
            if (e.mask_local_coords) {
                next = std::array<double, 2>{
                    snap_val(orig[0] + delta_local.x, snap.move_step),
                    snap_val(orig[1] + delta_local.y, snap.move_step),
                };
            } else {
                const double du = static_cast<double>(delta_local.x) / w;
                const double dv = up * static_cast<double>(delta_local.y) / h;
                next = std::array<double, 2>{
                    snap_val(orig[0] + du, 0.05),
                    snap_val(orig[1] + dv, 0.05),
                };
            }
            break;
        }
        case EffectHandleKind::MaskRotation:
        case EffectHandleKind::DeformAngle:
        case EffectHandleKind::WeightedRotation: {
            const double dx = static_cast<double>(cur_local->x) - e.origin_local.x;
            const double dy = static_cast<double>(cur_local->y) - e.origin_local.y;
            if (std::hypot(dx, dy) < 1e-4)
                return false;
            const float cur_angle = static_cast<float>(std::atan2(dy, dx));
            float step = cur_angle - e.previous_pointer_angle;
            while (step > std::numbers::pi_v<float>)
                step -= 2.f * std::numbers::pi_v<float>;
            while (step < -std::numbers::pi_v<float>)
                step += 2.f * std::numbers::pi_v<float>;
            e.previous_pointer_angle = cur_angle;
            e.accumulated_angle_degrees += step * 180.f / std::numbers::pi_v<float>;
            const double orig = std::get<double>(e.original);
            double angle = orig + e.accumulated_angle_degrees;
            if (do_snap)
                angle = std::round(angle / snap.rotate_step_degrees) * snap.rotate_step_degrees;
            next = angle;
            break;
        }
        case EffectHandleKind::MaskScale: {
            const double rad =
                static_cast<double>(e.reference_angle_degrees) * std::numbers::pi / 180.0;
            const double c = std::cos(rad), s = std::sin(rad);
            const double dx = static_cast<double>(cur_local->x) - e.origin_local.x;
            const double dy = static_cast<double>(cur_local->y) - e.origin_local.y;
            const double mx = c * dx + s * dy;
            const double my = -s * dx + c * dy;
            double sx = 2.0 * e.corner_sign.x * mx / w;
            double sy = 2.0 * e.corner_sign.y * my / h;
            if (modifiers.shift) {
                const auto orig = std::get<std::array<double, 2>>(e.original);
                const double ratio =
                    std::max(sx / std::max(orig[0], 1e-4), sy / std::max(orig[1], 1e-4));
                sx = orig[0] * ratio;
                sy = orig[1] * ratio;
            }
            sx = std::max(0.01, snap_val(sx, snap.scale_step));
            sy = std::max(0.01, snap_val(sy, snap.scale_step));
            next = std::array<double, 2>{sx, sy};
            break;
        }
        case EffectHandleKind::DeformPivot:
        case EffectHandleKind::RippleCenter:
        case EffectHandleKind::WeightedPivot: {
            const auto orig = std::get<std::array<double, 2>>(e.original);
            const auto start_uv = local_to_uv(e.start_local);
            const auto cur_uv = local_to_uv(*cur_local);
            next = std::array<double, 2>{
                snap_val(orig[0] + (cur_uv[0] - start_uv[0]), 0.05),
                snap_val(orig[1] + (cur_uv[1] - start_uv[1]), 0.05),
            };
            break;
        }
        case EffectHandleKind::DeformDirection: {
            const double dx = static_cast<double>(cur_local->x) - e.origin_local.x;
            const double dy = static_cast<double>(cur_local->y) - e.origin_local.y;
            const double len = std::hypot(dx, dy);
            if (!(len > 1e-4))
                return false;
            double angle = std::atan2(dy, dx);
            if (do_snap && snap.rotate_step_degrees > 0) {
                const double step_rad = snap.rotate_step_degrees * std::numbers::pi / 180.0;
                angle = std::round(angle / step_rad) * step_rad;
            }
            next = std::array<double, 2>{std::cos(angle), std::sin(angle)};
            break;
        }
        case EffectHandleKind::DeformAmplitude: {
            if (std::holds_alternative<std::array<double, 2>>(e.original)) {
                const auto orig = std::get<std::array<double, 2>>(e.original);
                next = std::array<double, 2>{
                    snap_val(orig[0] + delta_local.x, snap.move_step),
                    snap_val(orig[1] + delta_local.y, snap.move_step),
                };
            } else {
                const double proj =
                    (static_cast<double>(cur_local->x) - e.origin_local.x) * e.direction_unit.x +
                    (static_cast<double>(cur_local->y) - e.origin_local.y) * e.direction_unit.y;
                next = std::max(0.0, snap_val(proj, snap.move_step));
            }
            break;
        }
        case EffectHandleKind::RippleRadius: {
            const double dist = std::hypot(static_cast<double>(cur_local->x) - e.origin_local.x,
                                           static_cast<double>(cur_local->y) - e.origin_local.y);
            next = std::max(0.0, snap_val(dist, snap.move_step));
            break;
        }
        case EffectHandleKind::DeformScale: {
            double sx = 2.0 * (static_cast<double>(cur_local->x) - e.origin_local.x) / w;
            double sy = 2.0 * (static_cast<double>(cur_local->y) - e.origin_local.y) / h;
            if (modifiers.shift) {
                const double u = std::max(sx, sy);
                sx = sy = u;
            }
            sx = std::max(0.0, snap_val(sx, snap.scale_step));
            sy = std::max(0.0, snap_val(sy, snap.scale_step));
            next = std::array<double, 2>{sx, sy};
            break;
        }
        case EffectHandleKind::WeightedTranslation: {
            const auto orig = std::get<std::array<double, 2>>(e.original);
            next = std::array<double, 2>{
                snap_val(orig[0] + delta_local.x, snap.move_step),
                snap_val(orig[1] + delta_local.y, snap.move_step),
            };
            break;
        }
        case EffectHandleKind::WeightedScale: {
            const double rad =
                static_cast<double>(e.reference_angle_degrees) * std::numbers::pi / 180.0;
            const double c = std::cos(rad), s = std::sin(rad);
            const double dx = static_cast<double>(cur_local->x) - e.origin_local.x;
            const double dy = static_cast<double>(cur_local->y) - e.origin_local.y;
            const double mx = c * dx + s * dy;
            const double my = -s * dx + c * dy;
            double sx = 4.0 * mx / w;
            double sy = 4.0 * my / h;
            if (modifiers.shift) {
                const double u = std::abs(sx) >= std::abs(sy) ? sx : sy;
                sx = sy = u;
            }
            sx = snap_val(sx, snap.scale_step);
            sy = snap_val(sy, snap.scale_step);
            next = std::array<double, 2>{sx, sy};
            break;
        }
        }
        next = core::constrain_stage_parameter(e.parameter, next, e.original);
        e.sample.parameters.insert_or_assign(e.parameter, next);
        return true;
    }
    if (m_resize) {
        if (m_resize->generation != generation) {
            cancel();
            return false;
        }
        if (const auto& attachment = m_resize->attachment) {
            const auto& h = attachment->handle;
            const WorldGestureFrame constraint{.operation = {EditTool::Move, EditAxis::X},
                                               .world_axis = h.world_axis};
            const auto delta = world_translation_delta(
                attachment->output, h.world_point, constraint,
                {pointer.x - m_resize->start.x, pointer.y - m_resize->start.y});
            if (!delta)
                return false;
            const float length_squared = dot(h.world_axis, h.world_axis);
            if (!std::isfinite(length_squared) || length_squared <= 0)
                return false;
            float amount = dot(*delta, h.world_axis) / length_squared;
            const auto snap = m_snap.value_or(ViewportSnapConfig{false, 8, 15, .1f});
            if (snap.enabled != modifiers.ctrl_or_cmd) {
                const auto units = std::sqrt(length_squared);
                amount = static_cast<float>(
                    std::round(static_cast<double>(amount) * units / snap.move_step) *
                    snap.move_step / units);
            }
            if (!std::isfinite(amount))
                return false;
            auto shape = h.attachment.geometry;
            constexpr float minimum_size = .0001f;
            const auto resize_axis = [&](Vec3& lo, Vec3& hi) {
                const float minimum = axis_component(lo, h.axis);
                const float maximum = axis_component(hi, h.axis);
                const float extent = std::min(minimum_size, maximum - minimum);
                if (h.maximum)
                    set_axis_component(hi, h.axis, std::max(minimum + extent, maximum + amount));
                else
                    set_axis_component(lo, h.axis, std::min(maximum - extent, minimum + amount));
                return finite(lo) && finite(hi) &&
                       axis_component(lo, h.axis) < axis_component(hi, h.axis);
            };
            if (auto* box = std::get_if<core::InputBox>(&shape)) {
                if (!resize_axis(box->minimum, box->maximum))
                    return false;
            } else {
                auto& r = std::get<Rect>(shape);
                Vec3 lo{r.x, r.y, 0}, hi{r.x + r.width, r.y + r.height, 0};
                if (!resize_axis(lo, hi))
                    return false;
                r = {lo.x, lo.y, hi.x - lo.x, hi.y - lo.y};
                if (!std::isfinite(r.width) || !std::isfinite(r.height))
                    return false;
            }
            m_resize->sample.attachment->geometry = shape;
            return true;
        }
        auto delta = core::transform_vector(
            m_resize->reference_to_local,
            {pointer.x - m_resize->start.x, pointer.y - m_resize->start.y, 0});
        if (const auto& world = m_resize->world) {
            const auto local =
                world_text_pointer(world->projection, world->camera_world, world->viewport,
                                   m_resize->reference_to_local, pointer);
            if (!local)
                return false;
            delta = sub(*local, world->start_local);
        }
        const auto snap = m_snap.value_or(ViewportSnapConfig{false, 8, 15, .1f});
        if (snap.enabled != modifiers.ctrl_or_cmd) {
            const auto snap_axis = [&](float value, float units) {
                // Keep the unit conversion in double so tiny positive steps
                // and large evaluated axes cannot overflow the ratio.
                return static_cast<float>(
                    std::round(static_cast<double>(value) * units / snap.move_step) *
                    snap.move_step / units);
            };
            delta.x = snap_axis(delta.x, m_resize->snap_units_per_local.x);
            delta.y = snap_axis(delta.y, m_resize->snap_units_per_local.y);
        }
        const auto bounds = resize_canvas_rect(m_resize->original, m_resize->corner,
                                               {delta.x, delta.y}, m_resize->normalized, modifiers);
        if (!bounds)
            return false;
        m_resize->sample.bounds = *bounds;
        return true;
    }
    if (m_drags.empty() || m_drags.front().generation != generation) {
        cancel();
        return false;
    }
    if (m_group_driver)
        return update_world_group(pointer, modifiers);
    if (m_drags.size() == 1)
        return update_drag(m_drags.front(), pointer, modifiers);
    auto candidate = m_drags;
    for (auto& drag : candidate)
        if (!update_drag(drag, pointer, modifiers))
            return false;
    m_drags = std::move(candidate);
    return true;
}

bool ViewportEditOverlay::update_world_group(Vec2 pointer, CanvasModifiers modifiers)
{
    auto driver = *m_group_driver;
    if (!update_drag(driver, pointer, modifiers))
        return false;
    const auto basis = group_basis(*driver.world_frame);
    auto candidates = m_drags;
    for (auto& root : candidates) {
        if (driver.operation.tool == EditTool::Move) {
            const auto world_delta = core::transform_vector(
                driver.parent_world, sub(driver.move.position, driver.original));
            root.move.position =
                add(root.original, core::transform_vector(root.reference_to_parent, world_delta));
            if (!finite(root.move.position))
                return false;
            continue;
        }
        const auto s = driver.move.scale.value_or(Vec3{1, 1, 1});
        const auto axis = driver.world_frame->local_scale_axis;
        const float factor = axis == EditAxis::Z                           ? s.z
                             : axis == EditAxis::Y || axis == EditAxis::YZ ? s.y
                                                                           : s.x;
        const auto sample = world_group_transform(
            root.parent_world, root.original_transform, driver.world_anchor, basis,
            driver.operation.tool == EditTool::Rotate ? driver.angle_degrees : factor);
        if (!sample)
            return false;
        root.move.position = *sample->position;
        root.rotation = sample->rotation;
        root.move.rotation_degrees =
            sample->rotation ? std::optional{authored_euler(*sample->rotation)} : std::nullopt;
        root.move.scale = sample->scale;
    }
    m_drags = std::move(candidates);
    m_group_driver = std::move(driver);
    return true;
}

std::optional<EditorGizmoMesh>
ViewportEditOverlay::rotation_sweep(const core::WorldStageOutputFrame& output) const
{
    if (m_drags.empty())
        return std::nullopt;
    const auto& d = m_group_driver ? *m_group_driver : m_drags.front();
    if (!d.world || !d.world_frame || !d.operation.geometric ||
        d.operation.tool != EditTool::Rotate || d.world->stage != output.stage ||
        d.world->camera != output.camera)
        return std::nullopt;
    return world_rotation_sweep(
        output, d.world_anchor, d.world_frame->world_axis,
        d.grazing_rotation ? d.world_normal : sub(d.initial_hit, d.world_anchor), d.angle_degrees,
        d.operation.axis == EditAxis::View, d.operation.reference_radius);
}

bool ViewportEditOverlay::update_drag(Drag& d, Vec2 pointer, CanvasModifiers modifiers)
{
    const auto dx = pointer.x - d.start.x;
    const auto dy = pointer.y - d.start.y;
    if (!std::isfinite(dx) || !std::isfinite(dy) || d.viewport_height <= 0)
        return false;
    const auto snap = m_snap.value_or(ViewportSnapConfig{false, d.world ? .25f : 8.f, 15, .1f});
    const bool snapping = snap.enabled != modifiers.ctrl_or_cmd;
    const bool fine = modifiers.shift && (d.operation.tool == EditTool::Rotate ||
                                          (d.world && d.operation.axis != EditAxis::Free));
    d.readout_axis.reset();
    if (d.operation.compensated_pivot) {
        if (d.world)
            return false;
        const auto parent_delta = core::transform_vector(d.reference_to_parent, {dx, dy, 0});
        const auto sample = canvas_pivot_sample(d.original_transform, parent_delta);
        if (!sample)
            return false;
        d.move.pivot = sample->pivot;
        d.move.position = *sample->position;
        return true;
    }
    if (d.operation.tool == EditTool::Rotate) {
        const auto axis = axis_vector(d.operation.axis);
        auto angle = (dx - dy) * 180.0f / d.viewport_height;
        if (d.arc) {
            const auto start =
                sub(core::transform_point(d.reference_to_parent, {d.start.x, d.start.y, 0}),
                    d.original);
            const auto end =
                sub(core::transform_point(d.reference_to_parent, {pointer.x, pointer.y, 0}),
                    d.original);
            if (std::hypot(start.x, start.y) <= 1e-5f || std::hypot(end.x, end.y) <= 1e-5f)
                return true;
            const auto raw_angle =
                std::atan2(start.x * end.y - start.y * end.x, start.x * end.x + start.y * end.y);
            d.canvas_angle +=
                std::remainder(raw_angle - d.previous_canvas_angle, 2 * std::numbers::pi_v<float>);
            d.previous_canvas_angle = raw_angle;
            angle = d.canvas_angle * degrees;
            const auto a = d.arc->start, c = d.arc->center;
            const auto screen_angle =
                std::atan2((a.x - c.x) * (pointer.y - c.y) - (a.y - c.y) * (pointer.x - c.x),
                           (a.x - c.x) * (pointer.x - c.x) + (a.y - c.y) * (pointer.y - c.y));
            d.arc->radians +=
                std::remainder(screen_angle - d.arc->radians, 2 * std::numbers::pi_v<float>);
        }
        if (d.world_frame && d.operation.geometric && d.world) {
            const auto world_axis = d.world_frame->world_axis;
            if (d.grazing_rotation) {
                // The ring lies almost edge-on. Its projected tangent is well
                // conditioned even when the rotation-plane intersection is not.
                const auto radial = normalized(
                    sub(d.world_normal, mul(world_axis, dot(d.world_normal, world_axis))));
                if (!radial)
                    return false;
                const auto tangent = cross(world_axis, *radial);
                const auto origin = project_world_point(*d.world, d.world_anchor);
                const auto tip = project_world_point(*d.world, add(d.world_anchor, tangent));
                if (!origin || !tip)
                    return false;
                const float tx = tip->x - origin->x, ty = tip->y - origin->y;
                const float length = std::hypot(tx, ty);
                if (length < 1e-5f)
                    return false;
                angle =
                    (dx * tx + dy * ty) / length / (d.operation.reference_radius * .72f) * degrees;
            } else {
                const auto hit = plane_hit(*d.world, pointer, d.world_anchor, d.world_normal);
                if (!hit)
                    return false;
                const auto a = normalized(sub(d.initial_hit, d.world_anchor));
                const auto b = normalized(sub(*hit, d.world_anchor));
                if (!a || !b)
                    return true;
                const float principal =
                    std::atan2(dot(world_axis, cross(*a, *b)), dot(*a, *b)) * degrees;
                angle =
                    d.raw_angle_degrees + std::remainder(principal - d.raw_angle_degrees, 360.f);
            }
        }
        d.raw_angle_degrees = angle;
        if (fine)
            angle *= .1f;
        if (snapping)
            angle = quantize(angle, snap.rotate_step_degrees);
        if (d.arc)
            d.arc->radians = angle / degrees;
        d.angle_degrees = angle;
        if (d.world_frame && d.world_frame->operation.orientation == EditOrientation::World) {
            const auto half = angle / degrees / 2;
            const auto v = mul(d.world_frame->local_rotation_axis, std::sin(half));
            d.rotation = product({v.x, v.y, v.z, std::cos(half)}, d.original_transform.rotation);
        } else if (d.world_frame && d.operation.axis == EditAxis::View) {
            const auto half = angle / degrees / 2;
            const auto v = mul(d.world_frame->local_rotation_axis, std::sin(half));
            d.rotation = product(d.original_transform.rotation, {v.x, v.y, v.z, std::cos(half)});
        } else
            d.rotation =
                product(d.original_transform.rotation, core::euler_yxz_degrees(mul(axis, angle)));
        d.move.rotation_degrees = authored_euler(*d.rotation);
        return true;
    }
    if (d.operation.tool == EditTool::Scale) {
        const float distance = d.canvas_scale_direction ? dx * d.canvas_scale_direction->x +
                                                              dy * d.canvas_scale_direction->y
                                                        : dx - dy;
        auto factor = std::exp(std::clamp(distance * 2.0f / d.viewport_height, -8.0f, 8.0f));
        if (d.world && d.world_frame && d.operation.geometric &&
            d.operation.axis != EditAxis::Free) {
            const auto hit = plane_hit(*d.world, pointer, d.world_anchor, d.world_normal);
            if (!hit)
                return false;
            auto initial = sub(d.initial_hit, d.world_anchor);
            auto current = sub(*hit, d.world_anchor);
            if (!planar(d.operation.axis)) {
                const auto direction = d.world_frame->world_axis;
                const auto projected =
                    sub(direction, mul(d.world_normal, dot(direction, d.world_normal)));
                const auto start = dot(initial, projected);
                if (std::abs(start) < 1e-6f)
                    return false;
                factor = dot(current, projected) / start;
            } else {
                const auto length = dot(initial, initial);
                if (length < 1e-10f)
                    return false;
                factor = dot(current, initial) / length;
            }
        }
        if (fine)
            factor = 1 + (factor - 1) * .1f;
        factor = std::clamp(factor, 1e-4f, 1e4f);
        auto scale = d.original_transform.scale;
        const auto axis = d.world_frame ? d.world_frame->local_scale_axis : d.operation.axis;
        if (axis == EditAxis::Free || axis == EditAxis::X || axis == EditAxis::XY ||
            axis == EditAxis::XZ)
            scale.x *= factor;
        if (axis == EditAxis::Free || axis == EditAxis::Y || axis == EditAxis::XY ||
            axis == EditAxis::YZ)
            scale.y *= factor;
        if (!d.planar_handle && ((d.world && axis == EditAxis::Free) || axis == EditAxis::Z ||
                                 axis == EditAxis::XZ || axis == EditAxis::YZ))
            scale.z *= factor;
        const auto clamp_axis = [&](float value, float original) {
            if (snapping)
                value = original + quantize(value - original, snap.scale_step);
            const auto sign = std::copysign(1.f, original);
            return sign * std::max(sign * value, 1e-6f);
        };
        if (axis == EditAxis::Free || axis == EditAxis::X || axis == EditAxis::XY ||
            axis == EditAxis::XZ)
            scale.x = clamp_axis(scale.x, d.original_transform.scale.x);
        if (axis == EditAxis::Free || axis == EditAxis::Y || axis == EditAxis::XY ||
            axis == EditAxis::YZ)
            scale.y = clamp_axis(scale.y, d.original_transform.scale.y);
        if (!d.planar_handle && ((d.world && axis == EditAxis::Free) || axis == EditAxis::Z ||
                                 axis == EditAxis::XZ || axis == EditAxis::YZ))
            scale.z = clamp_axis(scale.z, d.original_transform.scale.z);
        if (!finite(scale) || !core::local_matrix(core::Transform{.scale = scale}))
            return false;
        d.move.scale = scale;
        return true;
    }
    Vec3 delta;
    if (d.world && d.world_frame && d.operation.geometric &&
        (d.operation.tool == EditTool::Move || d.operation.tool == EditTool::Pivot) &&
        d.operation.axis != EditAxis::Free) {
        const auto world_delta =
            world_translation_delta(*d.world, d.world_anchor, *d.world_frame, {dx, dy});
        // A cursor can cross the vanishing line or clip depth of the
        // constraint. Keep the last finite sample and let it recover when
        // the pointer returns; do not cancel the captured gesture.
        if (!world_delta)
            return true;
        delta = core::transform_vector(d.reference_to_parent, *world_delta);
    } else if (d.world) {
        const auto hit = plane_hit(*d.world, pointer, d.world_anchor, d.world_normal);
        if (!hit)
            return false;
        delta = core::transform_vector(d.reference_to_parent, sub(*hit, d.initial_hit));
        if (d.operation.axis != EditAxis::Free && !planar(d.operation.axis) &&
            d.operation.tool != EditTool::Pivot) {
            // Project the screen-plane displacement onto the selected world axis
            // and convert the resulting world displacement through the parent inverse.
            auto axis = d.world_frame ? d.world_frame->world_axis : axis_vector(d.operation.axis);
            auto direction = axis;
            const auto projected =
                sub(direction, mul(d.world_normal, dot(direction, d.world_normal)));
            const auto length = dot(projected, projected);
            if (length < 1e-8f) {
                // A camera-aligned axis has no screen projection: use vertical drag.
                const auto step = std::sqrt(dot(direction, direction));
                if (step < 1e-6f)
                    return false;
                const Vec3 eye{d.world->camera_world[12], d.world->camera_world[13],
                               d.world->camera_world[14]};
                const auto offset = sub(d.world_anchor, eye);
                const auto distance = std::max(1.0f, std::sqrt(dot(offset, offset)));
                delta = core::transform_vector(
                    d.reference_to_parent, mul(axis, -dy / d.viewport_height * distance / step));
            } else
                delta = core::transform_vector(
                    d.reference_to_parent,
                    mul(axis, dot(sub(*hit, d.initial_hit), projected) / length));
        }
    } else
        delta = core::transform_vector(d.reference_to_parent, {dx, dy, 0});
    if (fine)
        delta = mul(delta, .1f);
    if (d.operation.tool != EditTool::Pivot &&
        (snapping || (!d.world && (d.operation.axis != EditAxis::Free || modifiers.shift)))) {
        const auto local = d.world_frame
                               ? d.world_frame->operation.orientation == EditOrientation::Local
                               : d.operation.orientation == EditOrientation::Local;
        auto basis = core::identity_matrix;
        if (local) {
            const auto rotation =
                core::local_matrix(core::Transform{.rotation = d.original_transform.rotation});
            if (!rotation)
                return false;
            basis = core::multiply(d.parent_world, *rotation);
            for (int i = 0; i < 3; ++i) {
                const auto v = normalized({basis[i * 4], basis[i * 4 + 1], basis[i * 4 + 2]});
                if (!v)
                    return false;
                basis[i * 4] = v->x;
                basis[i * 4 + 1] = v->y;
                basis[i * 4 + 2] = v->z;
            }
        }
        const auto inverse_basis = core::inverse_affine(basis);
        const auto inverse_parent = core::inverse_affine(d.parent_world);
        if (!inverse_basis || !inverse_parent)
            return false;
        auto components =
            core::transform_vector(*inverse_basis, core::transform_vector(d.parent_world, delta));
        if (snapping)
            components = quantize(components, snap.move_step);
        auto axis = d.operation.axis;
        if (!d.world && axis == EditAxis::Free && modifiers.shift)
            axis = std::abs(components.x) >= std::abs(components.y) ? EditAxis::X : EditAxis::Y;
        d.readout_axis = axis;
        if (axis == EditAxis::X || axis == EditAxis::XZ || axis == EditAxis::Z)
            components.y = 0;
        if (axis == EditAxis::Y || axis == EditAxis::YZ || axis == EditAxis::Z)
            components.x = 0;
        if (!d.world || axis == EditAxis::X || axis == EditAxis::Y || axis == EditAxis::XY)
            components.z = 0;
        delta = core::transform_vector(*inverse_parent, core::transform_vector(basis, components));
    }
    if (d.operation.tool == EditTool::Pivot) {
        const auto local = core::local_matrix(d.original_transform);
        const auto inverse = local ? core::inverse_affine(*local) : std::nullopt;
        if (!inverse)
            return false;
        auto local_delta = core::transform_vector(*inverse, delta);
        if (d.operation.axis != EditAxis::Free) {
            if (d.operation.axis != EditAxis::X)
                local_delta.x = 0;
            if (d.operation.axis != EditAxis::Y)
                local_delta.y = 0;
            if (d.operation.axis != EditAxis::Z)
                local_delta.z = 0;
        }
        if (d.planar_handle)
            local_delta.z = 0;
        d.move.pivot = sub(d.original_transform.pivot, local_delta);
        return finite(*d.move.pivot);
    }
    if (d.planar_handle)
        delta.z = 0;
    const Vec3 position = add(d.original, delta);
    if (!finite(position))
        return false;
    d.move.position = position;
    return true;
}

core::TransformOverride ViewportEditOverlay::sample_drag(const Drag& drag)
{
    core::TransformOverride transform;
    if (drag.group_transform)
        transform.position = drag.move.position;
    switch (drag.operation.tool) {
    case EditTool::Select:
    case EditTool::Move:
        transform.position = drag.move.position;
        break;
    case EditTool::Rotate:
        transform.rotation = drag.rotation;
        break;
    case EditTool::Scale:
        transform.scale = drag.move.scale;
        break;
    case EditTool::Pivot:
        transform.pivot = drag.move.pivot;
        if (drag.operation.compensated_pivot)
            transform.position = drag.move.position;
        break;
    }
    return transform;
}

std::optional<ViewportEditOverlay::CanvasRotationArc>
ViewportEditOverlay::canvas_rotation_arc() const
{
    return m_drags.size() == 1 ? m_drags.front().arc : std::nullopt;
}

core::StageTransformSamples ViewportEditOverlay::samples(std::uint64_t generation) const
{
    core::StageTransformSamples result;
    for (const auto& drag : m_drags)
        if (drag.generation == generation && !drag.model_node)
            result.emplace(drag.move.occurrence, sample_drag(drag));
    return result;
}

std::vector<ViewportEditOverlay::GroupSample>
ViewportEditOverlay::group_samples(std::uint64_t generation) const
{
    std::vector<GroupSample> result;
    for (const auto& drag : m_drags)
        if (drag.generation == generation)
            result.push_back(
                {drag.move.source, drag.move.occurrence, sample_drag(drag), drag.model_node});
    return result;
}

bool ViewportEditOverlay::changed(const Drag& drag)
{
    return drag.move.position != drag.original ||
           (drag.rotation && *drag.rotation != drag.original_transform.rotation) ||
           (drag.move.scale && *drag.move.scale != drag.original_transform.scale) ||
           (drag.move.pivot && *drag.move.pivot != drag.original_transform.pivot);
}

std::optional<ViewportEditOverlay::Move> ViewportEditOverlay::release(std::uint64_t generation)
{
    m_group_driver.reset();
    auto drags = std::exchange(m_drags, {});
    if (drags.size() != 1 || drags.front().generation != generation || !changed(drags.front()))
        return std::nullopt;
    return std::move(drags.front().move);
}

std::optional<core::TransformOverride> ViewportEditOverlay::promote(std::string id,
                                                                    std::uint64_t generation)
{
    if (m_drags.size() != 1) {
        cancel();
        return std::nullopt;
    }
    auto group = promote_group(std::move(id), generation);
    return group.empty() ? std::nullopt : std::optional{group.front().transform};
}

std::vector<ViewportEditOverlay::GroupSample>
ViewportEditOverlay::promote_group(std::string id, std::uint64_t generation)
{
    if (id.empty() || std::ranges::any_of(m_released, [&](const auto& entry) {
            return entry.id == id || entry.generation != generation;
        })) {
        cancel();
        return {};
    }
    m_group_driver.reset();
    auto drags = std::exchange(m_drags, {});
    std::vector<GroupSample> result;
    bool any_changed = false;
    for (const auto& drag : drags) {
        if (drag.generation != generation)
            return {};
        any_changed |= changed(drag);
        result.push_back(
            {drag.move.source, drag.move.occurrence, sample_drag(drag), drag.model_node});
    }
    if (!any_changed)
        return {};
    if (!result.empty())
        m_released.push_back({std::move(id), generation, result});
    return result;
}

std::optional<core::StageTransformSamples>
ViewportEditOverlay::samples_after_retirement(std::uint64_t generation,
                                              const std::vector<std::string>& ids) const
{
    if (ids.size() > m_released.size())
        return std::nullopt;
    for (std::size_t i = 0; i < ids.size(); ++i)
        if (m_released[i].id != ids[i] || m_released[i].generation != generation)
            return std::nullopt;
    core::StageTransformSamples result;
    const auto compose = [&](core::StageOccurrenceId occurrence,
                             const core::TransformOverride& sample) {
        auto& target = result[occurrence];
        if (sample.position)
            target.position = sample.position;
        if (sample.rotation)
            target.rotation = sample.rotation;
        if (sample.scale)
            target.scale = sample.scale;
        if (sample.pivot)
            target.pivot = sample.pivot;
    };
    for (std::size_t i = ids.size(); i < m_released.size(); ++i) {
        const auto& entry = m_released[i];
        if (entry.generation != generation)
            return std::nullopt;
        for (const auto& sample : entry.samples)
            if (!sample.model_node)
                compose(sample.occurrence, sample.transform);
    }
    for (const auto& [occurrence, sample] : samples(generation))
        compose(occurrence, sample);
    return result;
}

core::StageTransformSamples ViewportEditOverlay::displayed_samples(std::uint64_t generation) const
{
    return samples_after_retirement(generation, {}).value_or(core::StageTransformSamples{});
}

void ViewportEditOverlay::retire_prefix(std::size_t count)
{
    if (count <= m_released.size())
        m_released.erase(m_released.begin(), m_released.begin() + count);
}

bool ViewportEditOverlay::discard_from(std::string_view id)
{
    const auto entry =
        std::ranges::find_if(m_released, [&](const auto& item) { return item.id == id; });
    if (entry == m_released.end())
        return false;
    m_released.erase(entry, m_released.end());
    cancel();
    return true;
}

bool ViewportEditOverlay::rebind(const core::StageSnapshot& snapshot, std::uint64_t previous,
                                 std::uint64_t next, const std::vector<std::string>& retired)
{
    if (!samples_after_retirement(previous, retired))
        return false;
    auto released = m_released;
    released.erase(released.begin(), released.begin() + retired.size());
    auto drags = m_drags;
    auto resize = m_resize;
    auto effect = m_effect;
    const auto resolve = [&](const core::AuthoredStageNodeId& source, core::StageOccurrenceId prior,
                             std::optional<EditOperation> operation = std::nullopt,
                             bool group = false) -> std::optional<core::StageOccurrenceId> {
        std::optional<core::StageOccurrenceId> occurrence;
        for (const auto& stage : snapshot.stages)
            for (const auto& node : stage.nodes)
                if (node.authored == source &&
                    (operation ? can_transform(stage, node, *operation) : writable(stage, node)) &&
                    (!group ||
                     (writable(stage, node) && can_transform(stage, node, {EditTool::Move}))) &&
                    (writable(stage, node) || node.occurrence == prior)) {
                    if (occurrence)
                        return std::nullopt;
                    occurrence = node.occurrence;
                }
        return occurrence;
    };
    const auto attachment_exists = [&](const BoundsSample& sample,
                                       core::StageOccurrenceId occurrence) {
        if (!sample.attachment)
            return true;
        for (const auto& stage : snapshot.stages)
            for (const auto& node : stage.nodes)
                if (node.occurrence == occurrence)
                    return std::ranges::any_of(node.attachments, [&](const auto& attachment) {
                        const auto target = editable_attachment(attachment);
                        return target && target->region == sample.attachment->region &&
                               target->geometry.index() == sample.attachment->geometry.index();
                    });
        return false;
    };
    for (auto& entry : released) {
        for (auto& sample : entry.samples) {
            // Ordinals are generation-local. Only acknowledged Model edits
            // can retire across a replacement; cancel other speculative edits.
            if (sample.model_node)
                return false;
            const auto tool = sample.transform.rotation   ? EditTool::Rotate
                              : sample.transform.scale    ? EditTool::Scale
                              : sample.transform.position ? EditTool::Move
                                                          : EditTool::Pivot;
            const auto operation =
                sample.transform.position && sample.transform.pivot
                    ? EditOperation{.tool = EditTool::Pivot, .compensated_pivot = true}
                    : EditOperation{tool, EditAxis::Free};
            auto occurrence = resolve(sample.source, sample.occurrence, operation,
                                      sample.transform.position &&
                                          (sample.transform.rotation || sample.transform.scale));
            if (!occurrence)
                return false;
            sample.occurrence = *occurrence;
        }
        if (entry.bounds) {
            auto occurrence = resolve(entry.bounds->source, entry.bounds->occurrence);
            if (!occurrence || !attachment_exists(*entry.bounds, *occurrence))
                return false;
            entry.bounds->occurrence = *occurrence;
        }
        if (entry.effect) {
            auto occurrence = resolve(entry.effect->source, entry.effect->occurrence);
            if (!occurrence)
                return false;
            bool all_editable = false;
            for (const auto& stage : snapshot.stages)
                for (const auto& node : stage.nodes)
                    if (node.occurrence == *occurrence) {
                        all_editable =
                            std::ranges::all_of(entry.effect->parameters, [&](const auto& item) {
                                return can_edit_stage_parameter(stage, node, item.first);
                            });
                    }
            if (!all_editable)
                return false;
            entry.effect->occurrence = *occurrence;
        }
        entry.generation = next;
    }
    for (auto& drag : drags) {
        if (drag.model_node)
            return false;
        auto occurrence =
            resolve(drag.move.source, drag.move.occurrence, drag.operation, drag.group_transform);
        if (!occurrence || drag.generation != previous)
            return false;
        drag.move.occurrence = *occurrence;
        if (drag.arc) {
            drag.arc->occurrence = *occurrence;
            // The synthetic standalone Composition camera is not writable;
            // resolve it within the same mounted stage as the active target.
            const auto owner = std::ranges::find_if(snapshot.stages, [&](const auto& stage) {
                return std::ranges::any_of(
                    stage.nodes, [&](const auto& node) { return node.occurrence == *occurrence; });
            });
            if (owner == snapshot.stages.end())
                return false;
            const auto camera = std::ranges::find_if(owner->nodes, [&](const auto& node) {
                return node.authored == *drag.arc_camera_source;
            });
            if (camera == owner->nodes.end())
                return false;
            drag.arc->camera = camera->occurrence;
        }
        drag.generation = next;
    }
    if (resize) {
        auto occurrence = resolve(resize->sample.source, resize->sample.occurrence);
        if (!occurrence || resize->generation != previous ||
            !attachment_exists(resize->sample, *occurrence))
            return false;
        resize->sample.occurrence = *occurrence;
        resize->generation = next;
    }
    if (effect) {
        auto occurrence = resolve(effect->sample.source, effect->sample.occurrence);
        if (!occurrence || effect->generation != previous)
            return false;
        bool editable = false;
        for (const auto& stage : snapshot.stages)
            for (const auto& node : stage.nodes)
                if (node.occurrence == *occurrence)
                    editable = can_edit_stage_parameter(stage, node, effect->parameter);
        if (!editable)
            return false;
        effect->sample.occurrence = *occurrence;
        effect->generation = next;
    }
    m_released = std::move(released);
    m_drags = std::move(drags);
    m_resize = std::move(resize);
    m_effect = std::move(effect);
    if (m_group_driver)
        m_group_driver->generation = next;
    return true;
}

namespace {
struct EffectSurface {
    Rect rect{};
    bool y_up = false;
    core::Mat4 local_to_reference = core::identity_matrix;
    core::Mat4 reference_to_local = core::identity_matrix;
    const core::WorldStageOutputFrame* world_output = nullptr;
    core::Mat4 local_to_world = core::identity_matrix;
    core::Mat4 world_to_local = core::identity_matrix;

    [[nodiscard]] Vec2 uv_to_local(Vec2 uv) const noexcept
    {
        return {
            rect.x + uv.x * rect.width,
            y_up ? rect.y + (1.f - uv.y) * rect.height : rect.y + uv.y * rect.height,
        };
    }
    [[nodiscard]] std::optional<Vec2> project(Vec2 local) const noexcept
    {
        if (world_output) {
            const auto world_pos = core::transform_point(local_to_world, {local.x, local.y, 0});
            return project_world_point(*world_output, world_pos);
        }
        const auto ref = core::transform_point(local_to_reference, {local.x, local.y, 0});
        if (!std::isfinite(ref.x) || !std::isfinite(ref.y))
            return std::nullopt;
        return Vec2{ref.x, ref.y};
    }
    [[nodiscard]] std::optional<Vec2> unproject(Vec2 pointer) const noexcept
    {
        if (world_output) {
            const auto local =
                world_text_pointer(world_output->projection, world_output->camera_world,
                                   world_output->viewport, world_to_local, pointer);
            return local ? std::optional<Vec2>{Vec2{local->x, local->y}} : std::nullopt;
        }
        const auto local = core::transform_point(reference_to_local, {pointer.x, pointer.y, 0});
        if (!std::isfinite(local.x) || !std::isfinite(local.y))
            return std::nullopt;
        return Vec2{local.x, local.y};
    }
};

std::optional<EffectSurface>
resolve_canvas_effect_surface(const core::CanvasStageOutputFrame& output,
                              const core::MountedStageNode& node)
{
    if (node.flatten) {
        const auto group = output.groups.find(node.occurrence);
        if (group == output.groups.end() || !group->second.frame_inverse)
            return std::nullopt;
        const Rect rect =
            group->second.bounds.value_or(group->second.shared_bounds.value_or(output.viewport));
        if (!(rect.width > 0) || !(rect.height > 0))
            return std::nullopt;
        return EffectSurface{rect, false, group->second.frame, *group->second.frame_inverse};
    }
    for (const auto& sprite : output.sprites) {
        if (sprite.node != node.occurrence)
            continue;
        const Rect rect = sprite.visual.bounds;
        if (!(rect.width > 0) || !(rect.height > 0))
            continue;
        const auto inverse = core::inverse_affine(sprite.projected);
        if (!inverse)
            continue;
        return EffectSurface{rect, false, sprite.projected, *inverse};
    }
    return std::nullopt;
}

std::optional<EffectSurface> resolve_world_effect_surface(const core::WorldStageOutputFrame& output,
                                                          const core::MountedStageNode& node)
{
    for (const auto& draw : output.draws) {
        if (draw.node != node.occurrence)
            continue;
        const auto* rect = std::get_if<Rect>(&draw.shape);
        if (!rect || !(rect->width > 0) || !(rect->height > 0))
            continue;
        const auto inverse = core::inverse_affine(draw.world);
        if (!inverse)
            continue;
        EffectSurface surface{};
        surface.rect = *rect;
        surface.y_up = true;
        surface.world_output = &output;
        surface.local_to_world = draw.world;
        surface.world_to_local = *inverse;
        return surface;
    }
    return std::nullopt;
}

Vec2 normalize_or(Vec2 v, Vec2 fallback) noexcept
{
    const float len = std::hypot(v.x, v.y);
    return len > 1e-5f && std::isfinite(len) ? Vec2{v.x / len, v.y / len} : fallback;
}

std::vector<ViewportEditOverlay::EffectHandle>
build_effect_handles(const ViewportEditOverlay& overlay, const core::MountedStage& stage,
                     const EffectSurface& surface, const core::MountedStageNode& node,
                     std::uint64_t generation, float reference_per_logical,
                     const core::StageEvaluationSamples* samples)
{
    std::vector<ViewportEditOverlay::EffectHandle> handles;
    if (!overlay.writable(stage, node))
        return handles;

    const auto displayed = overlay.displayed_parameter_samples(generation);
    const auto displayed_it = displayed.find(node.occurrence);
    const auto eval_params =
        samples ? core::evaluate_stage_parameters(node, *samples) : node.desired_parameters;

    const auto apply_effective = [&](auto& target) {
        core::apply_stage_parameters(target, eval_params);
        if (displayed_it != displayed.end())
            core::apply_stage_parameters(target, displayed_it->second);
    };
    const auto can_edit = [&](std::string_view parameter) {
        return overlay.can_edit_stage_parameter(stage, node, parameter, samples);
    };
    const float w = surface.rect.width;
    const float h = surface.rect.height;
    const float min_dim = std::min(w, h);
    const float up = surface.y_up ? -1.f : 1.f;
    const auto add_segment = [&](std::vector<std::array<Vec2, 2>>& guides, Vec2 a, Vec2 b) {
        const auto pa = surface.project(a);
        const auto pb = surface.project(b);
        if (pa && pb)
            guides.push_back({*pa, *pb});
    };

    // 1. Visual Mask handles
    if (const auto* authored_mask = core::stage_visual_mask(node.attachments)) {
        auto mask = *authored_mask;
        apply_effective(mask);
        const bool local_coords =
            mask.coordinates == stage_node_registry::VisualMaskCoordinates::local;
        const Vec2 center_base = surface.uv_to_local({0.5f, 0.5f});
        const Vec2 mask_center{
            center_base.x + (local_coords ? mask.offset.x : mask.offset.x * w),
            center_base.y + (local_coords ? mask.offset.y : up * mask.offset.y * h),
        };
        const float rad = mask.rotation * std::numbers::pi_v<float> / 180.f;
        const float c = std::cos(rad), s = std::sin(rad);
        const auto mask_pt = [&](Vec2 m) -> Vec2 {
            return {mask_center.x + c * m.x - s * m.y, mask_center.y + s * m.x + c * m.y};
        };
        const float hw = 0.5f * w * mask.scale.x;
        const float hh = 0.5f * h * mask.scale.y;
        const std::array<Vec2, 4> corners{
            mask_pt({-hw, -hh}),
            mask_pt({hw, -hh}),
            mask_pt({hw, hh}),
            mask_pt({-hw, hh}),
        };
        const std::array<Vec2, 4> corner_signs{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
        if (can_edit("compositing.mask.offset")) {
            if (const auto pt = surface.project(mask_center)) {
                ViewportEditOverlay::EffectHandle handle{
                    ViewportEditOverlay::EffectHandleKind::MaskOffset,
                    "compositing.mask.offset",
                    "Mask Offset",
                    *pt,
                    "move",
                };
                for (std::size_t i = 0; i < 4; ++i)
                    add_segment(handle.guide_segments, corners[i], corners[(i + 1) % 4]);
                handles.push_back(std::move(handle));
            }
        }
        if (can_edit("compositing.mask.scale")) {
            for (std::size_t i = 0; i < 4; ++i) {
                if (const auto pt = surface.project(corners[i])) {
                    handles.push_back({
                        ViewportEditOverlay::EffectHandleKind::MaskScale,
                        "compositing.mask.scale",
                        "Mask Scale",
                        *pt,
                        (i == 0 || i == 2) ? "nwse-resize" : "nesw-resize",
                        {},
                        -1,
                        corner_signs[i],
                    });
                }
            }
        }
        if (can_edit("compositing.mask.rotation")) {
            const Vec2 top_mid = mask_pt({0, surface.y_up ? hh : -hh});
            const auto p_center = surface.project(mask_center);
            const auto p_top = surface.project(top_mid);
            if (p_center && p_top) {
                Vec2 screen_dir{p_top->x - p_center->x, p_top->y - p_center->y};
                screen_dir = normalize_or(screen_dir, {0.f, -1.f});
                const float stalk = 22.f * reference_per_logical;
                const Vec2 rot_pt{p_top->x + screen_dir.x * stalk, p_top->y + screen_dir.y * stalk};
                handles.push_back({
                    ViewportEditOverlay::EffectHandleKind::MaskRotation,
                    "compositing.mask.rotation",
                    "Mask Rotation",
                    rot_pt,
                    "grab",
                    {{*p_top, rot_pt}},
                });
            }
        }
    }

    // 2. Deformation handles
    if (const auto* authored_deform = core::stage_deformation(node.attachments)) {
        auto deform = *authored_deform;
        apply_effective(deform);
        const float guide_len = std::max(0.25f * min_dim, 1e-3f);
        if (const auto* sway = std::get_if<core::SwayDeformation>(&deform.behavior)) {
            const Vec2 anchor = surface.uv_to_local(sway->anchor);
            const Vec2 dir = normalize_or(sway->direction, {1, 0});
            const Vec2 perp{-dir.y, dir.x};
            if (can_edit("deformation.sway.anchor")) {
                if (const auto pt = surface.project(anchor))
                    handles.push_back({ViewportEditOverlay::EffectHandleKind::DeformPivot,
                                       "deformation.sway.anchor", "Sway Anchor", *pt, "move"});
            }
            if (can_edit("deformation.sway.direction")) {
                const Vec2 tip{anchor.x + dir.x * guide_len, anchor.y + dir.y * guide_len};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::DeformDirection,
                        "deformation.sway.direction", "Sway Direction", *pt, "grab"};
                    add_segment(h.guide_segments, anchor, tip);
                    handles.push_back(std::move(h));
                }
            }
            if (can_edit("deformation.sway.amplitude")) {
                const float dist = sway->amplitude > 0 ? sway->amplitude : 0.15f * min_dim;
                const Vec2 tip{anchor.x + perp.x * dist, anchor.y + perp.y * dist};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::DeformAmplitude,
                        "deformation.sway.amplitude", "Sway Amplitude", *pt, "grab"};
                    add_segment(h.guide_segments, anchor, tip);
                    handles.push_back(std::move(h));
                }
            }
        } else if (const auto* bend = std::get_if<core::BendDeformation>(&deform.behavior)) {
            const Vec2 pivot = surface.uv_to_local(bend->pivot);
            const Vec2 axis = normalize_or(bend->axis, {0, 1});
            if (can_edit("deformation.bend.pivot")) {
                if (const auto pt = surface.project(pivot))
                    handles.push_back({ViewportEditOverlay::EffectHandleKind::DeformPivot,
                                       "deformation.bend.pivot", "Bend Pivot", *pt, "move"});
            }
            if (can_edit("deformation.bend.axis")) {
                const Vec2 tip{pivot.x + axis.x * guide_len, pivot.y + axis.y * guide_len};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::DeformDirection,
                        "deformation.bend.axis", "Bend Axis", *pt, "grab"};
                    add_segment(h.guide_segments, pivot, tip);
                    handles.push_back(std::move(h));
                }
            }
            if (can_edit("deformation.bend.angle")) {
                const float rad = bend->angle * std::numbers::pi_v<float> / 180.f;
                const float c = std::cos(rad), s = std::sin(rad);
                const Vec2 rot_axis{c * axis.x - s * axis.y, s * axis.x + c * axis.y};
                const float r = guide_len * 1.15f;
                const Vec2 tip{pivot.x + rot_axis.x * r, pivot.y + rot_axis.y * r};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::DeformAngle,
                        "deformation.bend.angle", "Bend Angle", *pt, "grab"};
                    add_segment(h.guide_segments, pivot, tip);
                    handles.push_back(std::move(h));
                }
            }
        } else if (const auto* wave = std::get_if<core::WaveDeformation>(&deform.behavior)) {
            const Vec2 center = surface.uv_to_local({0.5f, 0.5f});
            const Vec2 dir = normalize_or(wave->direction, {1, 0});
            const Vec2 perp{-dir.y, dir.x};
            if (can_edit("deformation.wave.direction")) {
                const Vec2 tip{center.x + dir.x * guide_len, center.y + dir.y * guide_len};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::DeformDirection,
                        "deformation.wave.direction", "Wave Direction", *pt, "grab"};
                    add_segment(h.guide_segments, center, tip);
                    handles.push_back(std::move(h));
                }
            }
            if (can_edit("deformation.wave.amplitude")) {
                const float dist = wave->amplitude > 0 ? wave->amplitude : 0.15f * min_dim;
                const Vec2 tip{center.x + perp.x * dist, center.y + perp.y * dist};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::DeformAmplitude,
                        "deformation.wave.amplitude", "Wave Amplitude", *pt, "grab"};
                    add_segment(h.guide_segments, center, tip);
                    handles.push_back(std::move(h));
                }
            }
        } else if (const auto* expand = std::get_if<core::ExpandDeformation>(&deform.behavior)) {
            const Vec2 pivot = surface.uv_to_local(expand->pivot);
            if (can_edit("deformation.expand.pivot")) {
                if (const auto pt = surface.project(pivot))
                    handles.push_back({ViewportEditOverlay::EffectHandleKind::DeformPivot,
                                       "deformation.expand.pivot", "Expand Pivot", *pt, "move"});
            }
            if (can_edit("deformation.expand.scale")) {
                const Vec2 tip{pivot.x + 0.5f * w * expand->scale.x,
                               pivot.y + 0.5f * h * expand->scale.y};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::DeformScale,
                        "deformation.expand.scale", "Expand Scale", *pt, "nwse-resize"};
                    add_segment(h.guide_segments, pivot, tip);
                    handles.push_back(std::move(h));
                }
            }
        } else if (const auto* map =
                       std::get_if<core::DisplacementMapDeformation>(&deform.behavior)) {
            const Vec2 center = surface.uv_to_local({0.5f, 0.5f});
            if (can_edit("deformation.displacementMap.amplitude")) {
                const bool zero = std::hypot(map->amplitude.x, map->amplitude.y) < 1e-4f;
                const Vec2 tip{center.x + (zero ? 0.2f * w : map->amplitude.x),
                               center.y + (zero ? 0.f : map->amplitude.y)};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::DeformAmplitude,
                        "deformation.displacementMap.amplitude", "Displacement Amplitude", *pt,
                        "move"};
                    add_segment(h.guide_segments, center, tip);
                    handles.push_back(std::move(h));
                }
            }
        } else if (const auto* ripple =
                       std::get_if<core::InteractiveRippleDeformation>(&deform.behavior)) {
            const bool param_center = ripple->center_mode == core::RippleCenterMode::parameter;
            const Vec2 center =
                surface.uv_to_local(param_center ? ripple->center : Vec2{0.5f, 0.5f});
            if (param_center && can_edit("deformation.interactiveRipple.center")) {
                if (const auto pt = surface.project(center)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::RippleCenter,
                        "deformation.interactiveRipple.center", "Ripple Center", *pt, "move"};
                    if (ripple->radius > 0) {
                        constexpr int segments = 24;
                        for (int i = 0; i < segments; ++i) {
                            const float a0 = 2.f * std::numbers::pi_v<float> * i / segments;
                            const float a1 = 2.f * std::numbers::pi_v<float> * (i + 1) / segments;
                            add_segment(h.guide_segments,
                                        {center.x + ripple->radius * std::cos(a0),
                                         center.y + ripple->radius * std::sin(a0)},
                                        {center.x + ripple->radius * std::cos(a1),
                                         center.y + ripple->radius * std::sin(a1)});
                        }
                    }
                    handles.push_back(std::move(h));
                }
            }
            if (can_edit("deformation.interactiveRipple.radius")) {
                const float r = ripple->radius > 0 ? ripple->radius : 0.2f * min_dim;
                const Vec2 tip{center.x + r, center.y};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::RippleRadius,
                        "deformation.interactiveRipple.radius", "Ripple Radius", *pt, "ew-resize"};
                    add_segment(h.guide_segments, center, tip);
                    handles.push_back(std::move(h));
                }
            }
            if (can_edit("deformation.interactiveRipple.amplitude")) {
                const float amp = ripple->amplitude > 0 ? ripple->amplitude : 0.15f * min_dim;
                const Vec2 tip{center.x, center.y + (surface.y_up ? amp : -amp)};
                if (const auto pt = surface.project(tip)) {
                    ViewportEditOverlay::EffectHandle h{
                        ViewportEditOverlay::EffectHandleKind::DeformAmplitude,
                        "deformation.interactiveRipple.amplitude", "Ripple Amplitude", *pt,
                        "ns-resize"};
                    add_segment(h.guide_segments, center, tip);
                    handles.push_back(std::move(h));
                }
            }
        } else if (const auto* weighted =
                       std::get_if<core::WeightedTransformDeformation>(&deform.behavior)) {
            constexpr std::array<char, 4> channel_names{'r', 'g', 'b', 'a'};
            constexpr std::array<const char*, 4> channel_labels{"R", "G", "B", "A"};
            for (std::size_t slot_index = 0; slot_index < weighted->slots.size(); ++slot_index) {
                if (!weighted->slots[slot_index])
                    continue;
                const auto& slot = *weighted->slots[slot_index];
                const std::string prefix =
                    std::string("deformation.weightedTransform.") + channel_names[slot_index] + ".";
                const std::string slot_tag = std::string("Slot ") + channel_labels[slot_index];
                const Vec2 pivot = surface.uv_to_local(slot.pivot);
                const Vec2 translated{pivot.x + slot.translation.x, pivot.y + slot.translation.y};
                const float rad = slot.rotation * std::numbers::pi_v<float> / 180.f;
                const float c = std::cos(rad), s = std::sin(rad);
                if (can_edit(prefix + "pivot")) {
                    if (const auto pt = surface.project(pivot))
                        handles.push_back({ViewportEditOverlay::EffectHandleKind::WeightedPivot,
                                           prefix + "pivot",
                                           slot_tag + " Pivot",
                                           *pt,
                                           "move",
                                           {},
                                           static_cast<std::int8_t>(slot_index)});
                }
                if (can_edit(prefix + "translation")) {
                    const bool zero = std::hypot(slot.translation.x, slot.translation.y) < 1e-3f;
                    const auto p_pivot = surface.project(pivot);
                    const auto p_trans = surface.project(translated);
                    if (p_pivot && p_trans) {
                        Vec2 pt = *p_trans;
                        if (zero)
                            pt.x += 18.f * reference_per_logical;
                        handles.push_back(
                            {ViewportEditOverlay::EffectHandleKind::WeightedTranslation,
                             prefix + "translation",
                             slot_tag + " Translation",
                             pt,
                             "move",
                             {{*p_pivot, pt}},
                             static_cast<std::int8_t>(slot_index)});
                    }
                }
                if (can_edit(prefix + "rotation")) {
                    const Vec2 up_local{surface.y_up ? -s : s, surface.y_up ? c : -c};
                    const Vec2 tip{translated.x + up_local.x * 0.2f * min_dim,
                                   translated.y + up_local.y * 0.2f * min_dim};
                    if (const auto pt = surface.project(tip)) {
                        ViewportEditOverlay::EffectHandle h{
                            ViewportEditOverlay::EffectHandleKind::WeightedRotation,
                            prefix + "rotation",
                            slot_tag + " Rotation",
                            *pt,
                            "grab",
                            {},
                            static_cast<std::int8_t>(slot_index)};
                        add_segment(h.guide_segments, translated, tip);
                        handles.push_back(std::move(h));
                    }
                }
                if (can_edit(prefix + "scale")) {
                    const Vec2 local_off{0.25f * w * slot.scale.x, 0.25f * h * slot.scale.y};
                    const Vec2 tip{translated.x + c * local_off.x - s * local_off.y,
                                   translated.y + s * local_off.x + c * local_off.y};
                    if (const auto pt = surface.project(tip)) {
                        ViewportEditOverlay::EffectHandle h{
                            ViewportEditOverlay::EffectHandleKind::WeightedScale,
                            prefix + "scale",
                            slot_tag + " Scale",
                            *pt,
                            "nwse-resize",
                            {},
                            static_cast<std::int8_t>(slot_index)};
                        add_segment(h.guide_segments, translated, tip);
                        handles.push_back(std::move(h));
                    }
                }
            }
        }
    }

    return handles;
}
} // namespace

std::vector<ViewportEditOverlay::EffectHandle> ViewportEditOverlay::effect_handles(
    const core::MountedStage& stage, const core::CanvasStageOutputFrame& output,
    const core::MountedStageNode& node, std::uint64_t generation, float reference_per_logical,
    const core::StageEvaluationSamples* samples) const
{
    if (stage.space != core::StageSpace::Canvas2D || stage.key != output.stage)
        return {};
    const auto surface = resolve_canvas_effect_surface(output, node);
    if (!surface)
        return {};
    return build_effect_handles(*this, stage, *surface, node, generation, reference_per_logical,
                                samples);
}

std::vector<ViewportEditOverlay::EffectHandle> ViewportEditOverlay::effect_handles(
    const core::MountedStage& stage, const core::WorldStageOutputFrame& output,
    const core::MountedStageNode& node, std::uint64_t generation, float reference_per_logical,
    const core::StageEvaluationSamples* samples) const
{
    if (stage.space != core::StageSpace::World3D || stage.key != output.stage)
        return {};
    const auto surface = resolve_world_effect_surface(output, node);
    if (!surface)
        return {};
    return build_effect_handles(*this, stage, *surface, node, generation, reference_per_logical,
                                samples);
}

std::optional<ViewportEditOverlay::EffectHandle>
ViewportEditOverlay::hit_effect_handle(std::span<const EffectHandle> handles, Vec2 pointer,
                                       float radius) const
{
    const float limit = radius * radius;
    std::optional<EffectHandle> best;
    float best_distance = limit;
    for (const auto& handle : handles) {
        const float dx = pointer.x - handle.point.x;
        const float dy = pointer.y - handle.point.y;
        const float dist = dx * dx + dy * dy;
        if (dist <= best_distance) {
            best_distance = dist;
            best = handle;
        }
    }
    return best;
}

bool ViewportEditOverlay::begin_effect_drag(const core::MountedStage& stage,
                                            const core::CanvasStageOutputFrame& output,
                                            core::StageOccurrenceId occurrence, Vec2 pointer,
                                            const EffectHandle& handle, std::uint64_t generation,
                                            const core::StageEvaluationSamples* samples)
{
    if (dragging() || stage.space != core::StageSpace::Canvas2D || stage.key != output.stage ||
        !output.viewport.contains(pointer))
        return false;
    const auto node =
        std::ranges::find(stage.nodes, occurrence, &core::MountedStageNode::occurrence);
    if (node == stage.nodes.end() ||
        !can_edit_stage_parameter(stage, *node, handle.parameter, samples))
        return false;
    const auto surface = resolve_canvas_effect_surface(output, *node);
    if (!surface)
        return false;
    const auto start_local = surface->unproject(pointer);
    if (!start_local)
        return false;
    const auto displayed = displayed_parameter_samples(generation);
    const auto displayed_it = displayed.find(occurrence);
    const auto eval_params =
        samples ? core::evaluate_stage_parameters(*node, *samples) : node->desired_parameters;
    auto orig = core::stage_parameter(node->attachments, node->flatten, handle.parameter);
    if (const auto it = eval_params.find(handle.parameter); it != eval_params.end())
        orig = it->second;
    if (displayed_it != displayed.end())
        if (const auto it = displayed_it->second.find(handle.parameter);
            it != displayed_it->second.end())
            orig = it->second;
    if (!orig)
        return false;

    EffectDrag drag{
        .sample = {node->authored, occurrence, {{handle.parameter, *orig}}},
        .kind = handle.kind,
        .parameter = handle.parameter,
        .label = handle.label,
        .original = *orig,
        .rect = surface->rect,
        .y_up = false,
        .reference_to_local = surface->reference_to_local,
        .start_local = *start_local,
        .corner_sign = handle.corner_sign,
        .generation = generation,
    };

    const auto apply_effective = [&](auto& target) {
        core::apply_stage_parameters(target, eval_params);
        if (displayed_it != displayed.end())
            core::apply_stage_parameters(target, displayed_it->second);
    };
    if (const auto* authored_mask = core::stage_visual_mask(node->attachments);
        authored_mask && (handle.kind == EffectHandleKind::MaskOffset ||
                          handle.kind == EffectHandleKind::MaskRotation ||
                          handle.kind == EffectHandleKind::MaskScale)) {
        auto mask = *authored_mask;
        apply_effective(mask);
        drag.mask_local_coords =
            mask.coordinates == stage_node_registry::VisualMaskCoordinates::local;
        const Vec2 base = surface->uv_to_local({0.5f, 0.5f});
        drag.origin_local = {
            base.x + (drag.mask_local_coords ? mask.offset.x : mask.offset.x * surface->rect.width),
            base.y +
                (drag.mask_local_coords ? mask.offset.y : mask.offset.y * surface->rect.height),
        };
        drag.reference_angle_degrees = mask.rotation;
    } else if (const auto* authored_deform = core::stage_deformation(node->attachments)) {
        auto deform = *authored_deform;
        apply_effective(deform);
        if (const auto* sway = std::get_if<core::SwayDeformation>(&deform.behavior)) {
            drag.origin_local = surface->uv_to_local(sway->anchor);
            const Vec2 dir = normalize_or(sway->direction, {1, 0});
            drag.direction_unit = {-dir.y, dir.x};
        } else if (const auto* bend = std::get_if<core::BendDeformation>(&deform.behavior)) {
            drag.origin_local = surface->uv_to_local(bend->pivot);
        } else if (const auto* wave = std::get_if<core::WaveDeformation>(&deform.behavior)) {
            drag.origin_local = surface->uv_to_local({0.5f, 0.5f});
            const Vec2 dir = normalize_or(wave->direction, {1, 0});
            drag.direction_unit = {-dir.y, dir.x};
        } else if (const auto* expand = std::get_if<core::ExpandDeformation>(&deform.behavior)) {
            drag.origin_local = surface->uv_to_local(expand->pivot);
        } else if (const auto* ripple =
                       std::get_if<core::InteractiveRippleDeformation>(&deform.behavior)) {
            const bool param_center = ripple->center_mode == core::RippleCenterMode::parameter;
            drag.origin_local =
                surface->uv_to_local(param_center ? ripple->center : Vec2{0.5f, 0.5f});
            drag.direction_unit = {0.f, -1.f};
        } else if (const auto* weighted =
                       std::get_if<core::WeightedTransformDeformation>(&deform.behavior);
                   weighted && handle.slot >= 0 && handle.slot < 4 &&
                   weighted->slots[static_cast<std::size_t>(handle.slot)]) {
            const auto& slot = *weighted->slots[static_cast<std::size_t>(handle.slot)];
            const Vec2 pivot = surface->uv_to_local(slot.pivot);
            drag.origin_local = {pivot.x + slot.translation.x, pivot.y + slot.translation.y};
            drag.reference_angle_degrees = slot.rotation;
        }
    }
    drag.previous_pointer_angle =
        static_cast<float>(std::atan2(static_cast<double>(start_local->y) - drag.origin_local.y,
                                      static_cast<double>(start_local->x) - drag.origin_local.x));
    m_effect = std::move(drag);
    return true;
}

bool ViewportEditOverlay::begin_effect_drag(const core::MountedStage& stage,
                                            const core::WorldStageOutputFrame& output,
                                            core::StageOccurrenceId occurrence, Vec2 pointer,
                                            const EffectHandle& handle, std::uint64_t generation,
                                            const core::StageEvaluationSamples* samples)
{
    if (dragging() || stage.space != core::StageSpace::World3D || stage.key != output.stage ||
        !output.viewport.contains(pointer))
        return false;
    const auto node =
        std::ranges::find(stage.nodes, occurrence, &core::MountedStageNode::occurrence);
    if (node == stage.nodes.end() ||
        !can_edit_stage_parameter(stage, *node, handle.parameter, samples))
        return false;
    const auto surface = resolve_world_effect_surface(output, *node);
    if (!surface)
        return false;
    const auto start_local = surface->unproject(pointer);
    if (!start_local)
        return false;
    const auto displayed = displayed_parameter_samples(generation);
    const auto displayed_it = displayed.find(occurrence);
    const auto eval_params =
        samples ? core::evaluate_stage_parameters(*node, *samples) : node->desired_parameters;
    auto orig = core::stage_parameter(node->attachments, node->flatten, handle.parameter);
    if (const auto it = eval_params.find(handle.parameter); it != eval_params.end())
        orig = it->second;
    if (displayed_it != displayed.end())
        if (const auto it = displayed_it->second.find(handle.parameter);
            it != displayed_it->second.end())
            orig = it->second;
    if (!orig)
        return false;

    EffectDrag drag{
        .sample = {node->authored, occurrence, {{handle.parameter, *orig}}},
        .kind = handle.kind,
        .parameter = handle.parameter,
        .label = handle.label,
        .original = *orig,
        .rect = surface->rect,
        .y_up = true,
        .world = EffectDrag::WorldProjection{output.projection, output.camera_world,
                                             output.viewport, surface->world_to_local},
        .start_local = *start_local,
        .corner_sign = handle.corner_sign,
        .generation = generation,
    };

    const auto apply_effective = [&](auto& target) {
        core::apply_stage_parameters(target, eval_params);
        if (displayed_it != displayed.end())
            core::apply_stage_parameters(target, displayed_it->second);
    };
    if (const auto* authored_mask = core::stage_visual_mask(node->attachments);
        authored_mask && (handle.kind == EffectHandleKind::MaskOffset ||
                          handle.kind == EffectHandleKind::MaskRotation ||
                          handle.kind == EffectHandleKind::MaskScale)) {
        auto mask = *authored_mask;
        apply_effective(mask);
        drag.mask_local_coords =
            mask.coordinates == stage_node_registry::VisualMaskCoordinates::local;
        const Vec2 base = surface->uv_to_local({0.5f, 0.5f});
        drag.origin_local = {
            base.x + (drag.mask_local_coords ? mask.offset.x : mask.offset.x * surface->rect.width),
            base.y +
                (drag.mask_local_coords ? mask.offset.y : -mask.offset.y * surface->rect.height),
        };
        drag.reference_angle_degrees = mask.rotation;
    } else if (const auto* authored_deform = core::stage_deformation(node->attachments)) {
        auto deform = *authored_deform;
        apply_effective(deform);
        if (const auto* sway = std::get_if<core::SwayDeformation>(&deform.behavior)) {
            drag.origin_local = surface->uv_to_local(sway->anchor);
            const Vec2 dir = normalize_or(sway->direction, {1, 0});
            drag.direction_unit = {-dir.y, dir.x};
        } else if (const auto* bend = std::get_if<core::BendDeformation>(&deform.behavior)) {
            drag.origin_local = surface->uv_to_local(bend->pivot);
        } else if (const auto* wave = std::get_if<core::WaveDeformation>(&deform.behavior)) {
            drag.origin_local = surface->uv_to_local({0.5f, 0.5f});
            const Vec2 dir = normalize_or(wave->direction, {1, 0});
            drag.direction_unit = {-dir.y, dir.x};
        } else if (const auto* expand = std::get_if<core::ExpandDeformation>(&deform.behavior)) {
            drag.origin_local = surface->uv_to_local(expand->pivot);
        } else if (const auto* ripple =
                       std::get_if<core::InteractiveRippleDeformation>(&deform.behavior)) {
            const bool param_center = ripple->center_mode == core::RippleCenterMode::parameter;
            drag.origin_local =
                surface->uv_to_local(param_center ? ripple->center : Vec2{0.5f, 0.5f});
            drag.direction_unit = {0.f, 1.f};
        } else if (const auto* weighted =
                       std::get_if<core::WeightedTransformDeformation>(&deform.behavior);
                   weighted && handle.slot >= 0 && handle.slot < 4 &&
                   weighted->slots[static_cast<std::size_t>(handle.slot)]) {
            const auto& slot = *weighted->slots[static_cast<std::size_t>(handle.slot)];
            const Vec2 pivot = surface->uv_to_local(slot.pivot);
            drag.origin_local = {pivot.x + slot.translation.x, pivot.y + slot.translation.y};
            drag.reference_angle_degrees = slot.rotation;
        }
    }
    drag.previous_pointer_angle =
        static_cast<float>(std::atan2(static_cast<double>(start_local->y) - drag.origin_local.y,
                                      static_cast<double>(start_local->x) - drag.origin_local.x));
    m_effect = std::move(drag);
    return true;
}

std::optional<ViewportEditOverlay::EffectSample>
ViewportEditOverlay::effect_sample(std::uint64_t generation) const
{
    if (!m_effect || m_effect->generation != generation)
        return std::nullopt;
    return m_effect->sample;
}

std::optional<ViewportEditOverlay::EffectSample>
ViewportEditOverlay::promote_effect(std::string id, std::uint64_t generation)
{
    if (!m_effect || m_effect->generation != generation || id.empty())
        return std::nullopt;
    auto sample = m_effect->sample;
    m_released.push_back(Released{std::move(id), generation, {}, std::nullopt, sample});
    m_effect.reset();
    return sample;
}

core::StageEvaluationSamples::StageParameterSamples
ViewportEditOverlay::displayed_parameter_samples(std::uint64_t generation) const
{
    core::StageEvaluationSamples::StageParameterSamples result;
    const auto merge = [&](const EffectSample& sample) {
        auto& target = result[sample.occurrence];
        for (const auto& [path, value] : sample.parameters)
            target.insert_or_assign(path, value);
    };
    for (const auto& entry : m_released)
        if (entry.generation == generation && entry.effect)
            merge(*entry.effect);
    if (m_effect && m_effect->generation == generation)
        merge(m_effect->sample);
    return result;
}

} // namespace noveltea::editor_preview
