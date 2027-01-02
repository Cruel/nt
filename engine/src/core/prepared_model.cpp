#include "noveltea/core/prepared_model.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace noveltea::core {

std::optional<PreparedModelPrimitiveBounds>
prepared_model_primitive_bounds(const PreparedModelPrimitive& primitive)
{
    if (primitive.vertices.empty())
        return std::nullopt;
    PreparedModelPrimitiveBounds result{
        {primitive.vertices.front().position, primitive.vertices.front().position}, {}};
    for (const auto& vertex : primitive.vertices)
        for (std::size_t axis = 0; axis < 3; ++axis) {
            result.rest.min[axis] = std::min(result.rest.min[axis], vertex.position[axis]);
            result.rest.max[axis] = std::max(result.rest.max[axis], vertex.position[axis]);
        }
    result.morph_deltas.resize(primitive.morph_deltas.size());
    for (std::size_t target = 0; target < primitive.morph_deltas.size(); ++target)
        for (const auto& delta : primitive.morph_deltas[target]) {
            if (delta.position == std::array<float, 3>{})
                continue;
            auto& bounds = result.morph_deltas[target];
            if (!bounds)
                bounds.emplace();
            for (std::size_t axis = 0; axis < 3; ++axis) {
                bounds->min[axis] = std::min(bounds->min[axis], delta.position[axis]);
                bounds->max[axis] = std::max(bounds->max[axis], delta.position[axis]);
            }
        }
    return result;
}

bool prepared_model_requires_vrm(const PreparedModel& model)
{
    return model.vrm || model.vrma || model.spring_bones || !model.constraints.empty() ||
           std::ranges::any_of(model.materials,
                               [](const auto& material) { return material.mtoon.has_value(); });
}

std::optional<PreparedModelBounds> prepared_model_mesh_bounds(const PreparedModelMesh& mesh)
{
    std::optional<PreparedModelBounds> result;
    for (const auto& primitive : mesh.primitives) {
        for (const auto& vertex : primitive.vertices) {
            if (!result)
                result = PreparedModelBounds{vertex.position, vertex.position};
            for (std::size_t axis = 0; axis < vertex.position.size(); ++axis) {
                result->min[axis] = std::min(result->min[axis], vertex.position[axis]);
                result->max[axis] = std::max(result->max[axis], vertex.position[axis]);
            }
        }
    }
    return result;
}

std::vector<std::optional<PreparedModelBounds>>
prepared_model_geometry_bounds(const PreparedModel& model)
{
    std::vector<std::optional<PreparedModelBounds>> result;
    result.reserve(model.meshes.size());
    for (const auto& mesh : model.meshes)
        result.push_back(prepared_model_mesh_bounds(mesh));
    return result;
}

namespace {
void include_bounds(std::optional<PreparedModelBounds>& total, const PreparedModelBounds& bounds)
{
    if (!total) {
        total = bounds;
        return;
    }
    for (std::size_t axis = 0; axis < 3; ++axis) {
        total->min[axis] = std::min(total->min[axis], bounds.min[axis]);
        total->max[axis] = std::max(total->max[axis], bounds.max[axis]);
    }
}

void expand_morph_bounds(PreparedModelBounds& bounds, const PreparedModelBounds& delta,
                         float weight)
{
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const auto a = delta.min[axis] * weight;
        const auto b = delta.max[axis] * weight;
        bounds.min[axis] += std::min(a, b);
        bounds.max[axis] += std::max(a, b);
    }
}

double determinant(const Mat4& m)
{
    const auto at = [&](std::size_t i) { return static_cast<double>(m[i]); };
    return at(0) * (at(5) * at(10) - at(9) * at(6)) - at(4) * (at(1) * at(10) - at(9) * at(2)) +
           at(8) * (at(1) * at(6) - at(5) * at(2));
}

} // namespace

bool model_transform_mirrored(const Mat4& world) { return determinant(world) < 0; }

std::optional<ModelMorphPose>
prepared_model_morph_defaults(const PreparedModel& model,
                              const PreparedModelStaticOccurrence& occurrence)
{
    if (occurrence.scene >= model.scenes.size())
        return {};
    ModelMorphPose selected;
    std::set<std::uint32_t> visited;
    auto pending = occurrence.roots.value_or(model.scenes[occurrence.scene].roots);
    while (!pending.empty()) {
        const auto index = pending.back();
        pending.pop_back();
        if (index >= model.nodes.size() || !visited.insert(index).second)
            return {};
        const auto& node = model.nodes[index];
        pending.insert(pending.end(), node.children.begin(), node.children.end());
        if (!node.mesh)
            continue;
        if (*node.mesh >= model.meshes.size())
            return {};
        const auto& mesh = model.meshes[*node.mesh];
        if (!node.morph_weights.empty() && node.morph_weights.size() != mesh.morph_targets.size())
            return {};
        for (std::uint32_t t = 0; t < mesh.morph_targets.size(); ++t) {
            const auto weight = node.morph_weights.empty() ? mesh.morph_targets[t].default_weight
                                                           : node.morph_weights[t];
            if (!std::isfinite(weight))
                return {};
            const auto clamped = std::clamp(weight, -4.0f, 4.0f);
            selected.emplace(ModelMorphChannel{index, t}, clamped);
        }
    }
    return selected;
}

std::optional<Transform> decompose_model_rest_matrix(const Mat4& matrix)
{
    if (!inverse_affine(matrix))
        return std::nullopt;
    const auto dot = [&](std::size_t a, std::size_t b) {
        double result = 0;
        for (std::size_t i = 0; i < 3; ++i)
            result += static_cast<double>(matrix[a * 4 + i]) * matrix[b * 4 + i];
        return result;
    };
    for (std::size_t a = 0; a < 3; ++a)
        for (std::size_t b = a + 1; b < 3; ++b)
            if (std::abs(dot(a, b)) > 1e-5 * std::sqrt(dot(a, a) * dot(b, b)))
                return std::nullopt;
    Vec3 scale{static_cast<float>(std::sqrt(dot(0, 0))), static_cast<float>(std::sqrt(dot(1, 1))),
               static_cast<float>(std::sqrt(dot(2, 2)))};
    if (determinant(matrix) < 0)
        scale.x = -scale.x;
    auto rotation = matrix;
    const std::array<float, 3> factors{scale.x, scale.y, scale.z};
    for (std::size_t c = 0; c < 3; ++c)
        for (std::size_t r = 0; r < 3; ++r)
            rotation[c * 4 + r] /= factors[c];
    auto result = camera_world_pose(rotation);
    if (!result)
        return std::nullopt;
    result->scale = scale;
    const auto recomposed = local_matrix(*result);
    if (!recomposed)
        return std::nullopt;
    for (std::size_t i = 0; i < matrix.size(); ++i)
        if (std::abs(static_cast<double>((*recomposed)[i]) - matrix[i]) >
            1e-5 * std::max(1.0, std::abs(static_cast<double>(matrix[i]))))
            return std::nullopt;
    return result;
}

std::optional<PreparedModelBounds> transform_model_bounds(const PreparedModelBounds& bounds,
                                                          const Mat4& world)
{
    if (!inverse_affine(world))
        return std::nullopt;
    for (std::size_t axis = 0; axis < 3; ++axis)
        if (!std::isfinite(bounds.min[axis]) || !std::isfinite(bounds.max[axis]) ||
            bounds.min[axis] > bounds.max[axis])
            return std::nullopt;
    std::optional<PreparedModelBounds> result;
    for (unsigned corner = 0; corner < 8; ++corner) {
        const auto point = transform_point(world, {corner & 1 ? bounds.max[0] : bounds.min[0],
                                                   corner & 2 ? bounds.max[1] : bounds.min[1],
                                                   corner & 4 ? bounds.max[2] : bounds.min[2]});
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
            return std::nullopt;
        const std::array<float, 3> p{point.x, point.y, point.z};
        include_bounds(result, {p, p});
    }
    return result;
}

DiagnosticResult<PreparedModelStaticPose>
evaluate_model_pose(const PreparedModel& model,
                    std::span<const std::optional<PreparedModelBounds>> mesh_bounds,
                    const PreparedModelStaticOccurrence& occurrence, const Mat4& stage_world,
                    std::span<const TransformOverride> clip_poses,
                    const std::map<std::uint32_t, ModelNodeOverride>& desired,
                    const std::map<std::uint32_t, TransformOverride>& motion_replace,
                    const std::map<std::uint32_t, TransformOverride>& motion_additive,
                    const std::map<std::uint32_t, TransformOverride>& disposable,
                    const ModelMorphPose& morphs, bool compute_bounds)
{
    using Output = DiagnosticResult<PreparedModelStaticPose>;
    const auto fail = [](std::string code, std::string message) {
        return Output::failure({std::move(code), std::move(message)});
    };
    if (model.animation_only)
        return fail("model.animation_only_asset", "Animation-only VRMA cannot be mounted.");
    if (occurrence.scene >= model.scenes.size() || mesh_bounds.size() != model.meshes.size() ||
        !inverse_affine(stage_world) ||
        (!clip_poses.empty() && clip_poses.size() != model.nodes.size()))
        return fail("model.pose_invalid",
                    "Invalid Model scene, geometry bounds or Stage transform.");
    const auto& scene = model.scenes[occurrence.scene];
    const auto& roots = occurrence.roots ? *occurrence.roots : scene.roots;
    if ((occurrence.roots && roots.empty()) || roots.size() > model_limits::scene_nodes)
        return fail("model.roots_invalid", "Invalid Model root selection.");

    // Establish scene membership even when the occurrence selects only a nested subtree.
    std::set<std::uint32_t> scene_nodes;
    auto pending = scene.roots;
    while (!pending.empty()) {
        const auto node = pending.back();
        pending.pop_back();
        if (node >= model.nodes.size() || !scene_nodes.insert(node).second ||
            scene_nodes.size() > model_limits::scene_nodes)
            return fail("model.pose_invalid", "Invalid Model scene hierarchy.");
        const auto& children = model.nodes[node].children;
        if (children.size() > model_limits::scene_nodes)
            return fail("model.pose_invalid", "Invalid Model scene hierarchy.");
        pending.insert(pending.end(), children.begin(), children.end());
    }
    for (const auto root : roots)
        if (!scene_nodes.contains(root))
            return fail("model.roots_invalid", "Model root is outside the selected scene.");
    if (occurrence.stage_owned_root && roots.size() != 1)
        return fail("model.stage_owned_root_count", "Stage-owned Model requires exactly one root.");
    if (occurrence.stage_owned_root &&
        !decompose_model_rest_matrix(model.nodes[roots.front()].local))
        return fail("model.stage_owned_root_matrix",
                    "Stage-owned Model requires one decomposable root.");

    const auto valid_channels = [](const TransformOverride& value) {
        return !value.pivot && !value.billboard && evaluate_transform({}, value, {}, {});
    };
    std::map<std::uint32_t, ModelNodeOverride> overrides;
    for (const auto& entry : occurrence.local_overrides) {
        if (!scene_nodes.contains(entry.node) ||
            !overrides.emplace(entry.node, ModelNodeOverride{entry.transform, entry.additive})
                 .second)
            return fail("model.node_overrides_invalid",
                        "Invalid or duplicate Model Node override.");
        if (occurrence.stage_owned_root && entry.node == roots.front())
            return fail("model.stage_owned_root_override", "Cannot override a stage-owned root.");
        if (!decompose_model_rest_matrix(model.nodes[entry.node].local) ||
            !valid_channels(entry.transform))
            return fail("model.node_override_matrix", "Model Node override requires valid TRS.");
    }

    struct PendingNode {
        std::uint32_t node;
        Mat4 parent;
        std::uint32_t depth;
    };
    std::vector<PendingNode> work;
    for (auto it = roots.rbegin(); it != roots.rend(); ++it)
        work.push_back({*it, stage_world, 1});
    std::set<std::uint32_t> visited;
    PreparedModelStaticPose pose;
    while (!work.empty()) {
        const auto current = work.back();
        work.pop_back();
        if (!visited.insert(current.node).second)
            return fail("model.roots_overlap", "Model root selections overlap.");
        if (current.depth > model_limits::hierarchy_depth)
            return fail("model.pose_invalid", "Model hierarchy exceeds the depth limit.");
        const auto& node = model.nodes[current.node];
        const auto authored = overrides.find(current.node);
        const auto wanted = desired.find(current.node);
        const auto replace = motion_replace.find(current.node);
        const auto additive = motion_additive.find(current.node);
        const auto visual = disposable.find(current.node);
        const auto clips = clip_poses.empty() ? TransformOverride{} : clip_poses[current.node];
        const bool locked = occurrence.stage_owned_root && current.depth == 1;
        Mat4 local = locked ? identity_matrix : node.local;
        std::optional<Transform> local_trs = locked ? std::optional{Transform{}} : node.rest_trs;
        if (clips != TransformOverride{} || authored != overrides.end() ||
            wanted != desired.end() || replace != motion_replace.end() ||
            additive != motion_additive.end() || visual != disposable.end()) {
            if (locked)
                return fail("model.stage_owned_root_override",
                            "Cannot animate or override a stage-owned root.");
            const auto rest =
                node.rest_trs ? node.rest_trs : decompose_model_rest_matrix(node.local);
            if (!rest)
                return fail("model.locked_node",
                            "Cannot apply TRS channels to a sheared Model Node.");
            if (!valid_channels(clips))
                return fail("model.pose_invalid", "Invalid Model Clip pose sample.");
            auto evaluated = evaluate_transform(*rest, clips, {}, {});
            const auto apply = [&](const ModelNodeOverride& entry) {
                if (!evaluated || !valid_channels(entry.transform) ||
                    !valid_channels(entry.additive_delta))
                    return false;
                evaluated =
                    entry.additive
                        ? evaluate_transform(evaluated->local, {}, {}, {}, entry.transform, {})
                        : evaluate_transform(evaluated->local, entry.transform, {}, {});
                if (evaluated && entry.additive_delta != TransformOverride{})
                    evaluated =
                        evaluate_transform(evaluated->local, {}, {}, {}, entry.additive_delta, {});
                return evaluated.has_value();
            };
            if (authored != overrides.end() && !apply(authored->second))
                return fail("model.pose_invalid", "Invalid authored Model Node override.");
            if (wanted != desired.end() && !apply(wanted->second))
                return fail("model.pose_invalid", "Invalid desired Model Node override.");
            const auto replacement =
                replace == motion_replace.end() ? TransformOverride{} : replace->second;
            const auto delta =
                additive == motion_additive.end() ? TransformOverride{} : additive->second;
            if (!evaluated || !valid_channels(replacement) || !valid_channels(delta))
                return fail("model.pose_invalid", "Invalid Model Node Motion Track sample.");
            evaluated = evaluate_transform(evaluated->local, {}, replacement, {}, delta, {});
            if (!evaluated)
                return fail("model.pose_invalid", "Invalid recomposed Model Node matrix.");
            if (visual != disposable.end()) {
                if (!valid_channels(visual->second))
                    return fail("model.pose_invalid", "Invalid disposable Model Node override.");
                evaluated = evaluate_transform(evaluated->local, visual->second, {}, {});
                if (!evaluated)
                    return fail("model.pose_invalid", "Invalid disposable Model Node matrix.");
            }
            local = evaluated->world;
            local_trs = evaluated->local;
        }
        const auto world = multiply(current.parent, local);
        if (!inverse_affine(world))
            return fail("model.pose_invalid", "Model Node world transform is invalid.");
        PreparedModelNodePose sample{current.node, world,    {}, model_transform_mirrored(world),
                                     local,        local_trs};
        if (node.mesh) {
            if (*node.mesh >= mesh_bounds.size() || !mesh_bounds[*node.mesh])
                return fail("model.pose_invalid", "Model Node has no prepared geometry bounds.");
        }
        pose.nodes.push_back(std::move(sample));
        for (auto it = node.children.rbegin(); it != node.children.rend(); ++it)
            work.push_back({*it, world, current.depth + 1});
    }
    // Joints may be siblings or later descendants. Resolve all worlds before
    // evaluating envelopes; no vertex data is traversed in this pass.
    if (compute_bounds) {
        std::vector<const PreparedModelNodePose*> worlds(model.nodes.size(), nullptr);
        for (const auto& sample : pose.nodes)
            worlds[sample.node] = &sample;
        std::vector<float> weights;
        for (auto& sample : pose.nodes) {
            const auto& node = model.nodes[sample.node];
            if (!node.mesh)
                continue;
            const auto mesh_index = *node.mesh;
            const auto& mesh = model.meshes[mesh_index];
            std::vector<std::pair<std::uint32_t, float>> active;
            weights.assign(mesh.morph_targets.size(), 0.0f);
            for (std::uint32_t target = 0; target < mesh.morph_targets.size(); ++target) {
                const auto found = morphs.find({sample.node, target});
                const auto weight = found != morphs.end() ? found->second
                                    : !node.morph_weights.empty()
                                        ? node.morph_weights[target]
                                        : mesh.morph_targets[target].default_weight;
                if (!std::isfinite(weight))
                    return fail("model.pose_invalid", "Model morph weight is non-finite.");
                weights[target] = std::clamp(weight, -4.0f, 4.0f);
                if (weights[target] != 0)
                    active.emplace_back(target, weights[target]);
            }
            if (node.skin) {
                const auto& skin = model.skins[*node.skin];
                for (const auto& envelope : node.joint_envelopes) {
                    const auto joint = skin.joints[envelope.joint].node;
                    if (!worlds[joint])
                        return fail("model.skin_joint_outside_roots",
                                    "An influencing skin joint is outside the selected subtrees.");
                    auto local = envelope.rest;
                    // Visit the smaller of the active list and this joint's sparse
                    // incidence list. Sparse facial targets do not scan every
                    // active target for every joint.
                    if (active.size() < envelope.morph_deltas.size()) {
                        for (const auto& [target, weight] : active)
                            if (const auto it = envelope.morph_deltas.find(target);
                                it != envelope.morph_deltas.end())
                                expand_morph_bounds(local, it->second, weight);
                    } else {
                        for (const auto& [target, delta] : envelope.morph_deltas)
                            if (weights[target] != 0)
                                expand_morph_bounds(local, delta, weights[target]);
                    }
                    const auto bound = transform_model_bounds(local, worlds[joint]->world);
                    if (!bound)
                        return fail("model.pose_invalid", "Model joint world bounds are invalid.");
                    include_bounds(sample.world_bounds, *bound);
                }
            } else {
                auto local = *mesh_bounds[mesh_index];
                for (const auto& [target, weight] : active)
                    if (const auto& delta = mesh.morph_targets[target].position_deltas)
                        expand_morph_bounds(local, *delta, weight);
                sample.world_bounds = transform_model_bounds(local, sample.world);
            }
            if (!sample.world_bounds)
                return fail("model.pose_invalid", "Model Node world bounds are invalid.");
            include_bounds(pose.world_bounds, *sample.world_bounds);
        }
    }
    for (const auto& entry : overrides)
        if (!visited.contains(entry.first))
            return fail("model.node_override_outside_roots",
                        "Model Node override is outside the selected subtrees.");
    for (const auto& [node, _] : desired)
        if (!visited.contains(node))
            return fail("model.node_override_outside_roots",
                        "Desired Model Node override is outside the selected subtrees.");
    for (const auto* layer : {&motion_replace, &motion_additive})
        for (const auto& [node, _] : *layer)
            if (!visited.contains(node))
                return fail("model.motion_target_invalid",
                            "Model Node Motion Track targets outside the selected subtrees.");
    for (const auto& [node, _] : disposable)
        if (!visited.contains(node))
            return fail("model.node_override_outside_roots",
                        "Disposable Model Node override is outside the selected subtrees.");
    for (std::uint32_t node = 0; node < clip_poses.size(); ++node)
        if (clip_poses[node] != TransformOverride{} && !visited.contains(node))
            return fail("model.clip_target_invalid",
                        "Model Clip targets outside the selected subtrees.");
    return Output::success(std::move(pose));
}

DiagnosticResult<PreparedModelStaticPose>
evaluate_static_model_pose(const PreparedModel& model,
                           std::span<const std::optional<PreparedModelBounds>> mesh_bounds,
                           const PreparedModelStaticOccurrence& occurrence, const Mat4& stage_world)
{
    return evaluate_model_pose(model, mesh_bounds, occurrence, stage_world, {});
}

} // namespace noveltea::core
