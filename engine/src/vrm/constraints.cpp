#include "noveltea/vrm/constraints.hpp"

#include "pose_math.hpp"

namespace noveltea::vrm {
using namespace core;
using namespace detail;
namespace {
struct ConstraintPlan {
    Hierarchy hierarchy;
    std::vector<std::vector<std::size_t>> inputs;
    std::vector<std::size_t> order;
};

std::optional<ConstraintPlan> make_plan(const PreparedModel& model)
{
    auto h = hierarchy(model);
    if (!h)
        return std::nullopt;
    const auto n = model.nodes.size(), count = model.constraints.size();
    if (count > model_limits::constraints)
        return std::nullopt;
    ConstraintPlan plan{std::move(*h), std::vector<std::vector<std::size_t>>(count), {}};
    std::vector<std::size_t> owner(n, count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& c = model.constraints[i];
        if (c.node >= n || c.source >= n || c.node == c.source || owner[c.node] != count ||
            !std::isfinite(c.weight) || c.weight < 0 || c.weight > 1 ||
            c.type > ModelConstraintType::Rotation || c.axis > ModelConstraintAxis::NegativeZ)
            return std::nullopt;
        owner[c.node] = i;
        auto& inputs = plan.inputs[i];
        inputs.push_back(c.source);
        if (c.type == ModelConstraintType::Aim) {
            for (auto p = plan.hierarchy.parents[c.source]; p != n; p = plan.hierarchy.parents[p])
                inputs.push_back(p);
            for (auto p = plan.hierarchy.parents[c.node]; p != n; p = plan.hierarchy.parents[p])
                inputs.push_back(p);
        }
        std::ranges::sort(inputs);
        inputs.erase(std::unique(inputs.begin(), inputs.end()), inputs.end());
    }
    std::vector<unsigned char> visited(count);
    const auto visit = [&](auto&& self, std::size_t i) -> bool {
        if (visited[i] == 2)
            return true;
        if (visited[i] == 1)
            return false;
        visited[i] = 1;
        for (const auto node : plan.inputs[i])
            if (owner[node] != count && !self(self, owner[node]))
                return false;
        visited[i] = 2;
        plan.order.push_back(i);
        return true;
    };
    for (const auto i : owner)
        if (i != count && !visit(visit, i))
            return std::nullopt;
    return plan;
}

Vec3 axis_vector(ModelConstraintAxis axis)
{
    switch (axis) {
    case ModelConstraintAxis::PositiveX:
        return {1, 0, 0};
    case ModelConstraintAxis::PositiveY:
        return {0, 1, 0};
    case ModelConstraintAxis::PositiveZ:
        return {0, 0, 1};
    case ModelConstraintAxis::NegativeX:
        return {-1, 0, 0};
    case ModelConstraintAxis::NegativeY:
        return {0, -1, 0};
    case ModelConstraintAxis::NegativeZ:
        return {0, 0, -1};
    }
    return {};
}

bool apply_constraint(const PreparedModel& model, const Hierarchy& h, Pose& pose,
                      const PreparedModelConstraint& c)
{
    const auto rest = rest_transform(model.nodes[c.node]);
    if (!rest)
        return false;
    const auto dst = unit(rest->rotation);
    Quaternion target = dst;
    if (c.type == ModelConstraintType::Aim) {
        const auto inverse = inverse_affine(pose.parent_world(h, c.node));
        if (!inverse)
            return false;
        const auto direction = transform_vector(
            *inverse, sub(position(pose.world[c.source]), position(pose.world[c.node])));
        if (length(direction) > 1e-8f)
            target = product(from_to(rotate(dst, axis_vector(c.axis)), direction), dst);
    } else {
        const auto source = rest_transform(model.nodes[c.source]);
        if (!source)
            return false;
        const auto src = unit(source->rotation);
        auto delta = product(conjugate(src), unit(pose.local[c.source].rotation));
        if (c.type == ModelConstraintType::Roll) {
            delta = reorient(delta, src, dst);
            const auto axis = axis_vector(c.axis);
            // Remove swing before transferring twist in the destination's rest basis.
            delta = product(conjugate(from_to(axis, rotate(delta, axis))), delta);
        }
        target = product(dst, delta);
    }
    pose.local[c.node].rotation = slerp(dst, target, c.weight);
    return pose.refresh_subtree(model, h, c.node);
}
} // namespace

std::optional<std::vector<Transform>>
evaluate_constraints(const PreparedModel& model, std::span<const Transform> pre_constraint,
                     const Mat4& model_to_world)
{
    const auto plan = make_plan(model);
    if (!plan)
        return std::nullopt;
    auto pose = make_pose(plan->hierarchy, pre_constraint, model_to_world);
    if (!pose)
        return std::nullopt;
    for (const auto i : plan->order)
        if (!apply_constraint(model, plan->hierarchy, *pose, model.constraints[i]))
            return std::nullopt;
    return std::move(pose->local);
}

std::optional<std::vector<Transform>> reevaluate_visual_constraints(
    const PreparedModel& model, std::span<const Transform> pre_constraint_visual,
    std::span<const Transform> visual, std::span<const std::uint32_t> changed_nodes,
    const Mat4& model_to_world)
{
    const auto plan = make_plan(model);
    if (!plan || pre_constraint_visual.size() != model.nodes.size())
        return std::nullopt;
    auto pose = make_pose(plan->hierarchy, visual, model_to_world);
    if (!pose)
        return std::nullopt;
    std::vector<bool> changed(model.nodes.size());
    for (const auto node : changed_nodes) {
        if (node >= changed.size())
            return std::nullopt;
        changed[node] = true;
    }
    for (const auto i : plan->order) {
        const auto& c = model.constraints[i];
        const bool affected =
            std::ranges::any_of(plan->inputs[i], [&](auto node) { return changed[node]; });
        if (!affected && !(c.type == ModelConstraintType::Aim && changed[c.node]))
            continue;
        pose->local[c.node].rotation = pre_constraint_visual[c.node].rotation;
        if (!pose->refresh_subtree(model, plan->hierarchy, c.node) ||
            !apply_constraint(model, plan->hierarchy, *pose, c))
            return std::nullopt;
        changed[c.node] = true;
    }
    return std::move(pose->local);
}
} // namespace noveltea::vrm
