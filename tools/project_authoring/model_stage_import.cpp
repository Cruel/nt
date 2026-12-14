#include "model_stage_import.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <set>

namespace noveltea::authoring {
namespace {
using namespace core;
using Index = std::uint32_t;
using Indices = std::set<Index>;
using Result = DiagnosticResult<ModelStageImportPlan>;

struct SceneHierarchy {
    std::vector<std::optional<Index>> parents;
    std::vector<Mat4> world;
    Indices reachable;

    SceneHierarchy(const PreparedModel& model, Index scene)
        : parents(model.nodes.size()), world(model.nodes.size(), identity_matrix)
    {
        for (const auto root : model.scenes[scene].roots)
            visit(model, root, std::nullopt);
    }

    void visit(const PreparedModel& model, Index node, std::optional<Index> parent)
    {
        parents[node] = parent;
        reachable.insert(node);
        world[node] = multiply(parent ? world[*parent] : identity_matrix, model.nodes[node].local);
        for (const auto child : model.nodes[node].children)
            visit(model, child, node);
    }

    bool includes(Index root, Index node) const
    {
        if (!reachable.contains(node))
            return false;
        for (std::optional<Index> at = node; at; at = parents[*at])
            if (*at == root)
                return true;
        return false;
    }

    Index root_of(Index node) const
    {
        while (parents[node])
            node = *parents[node];
        return node;
    }
};

bool targets(const ModelClipMetadata& clip, Index node)
{
    return std::any_of(clip.channels.begin(), clip.channels.end(),
                       [node](const auto& channel) { return channel.node == node; });
}

Result fail(std::string code, std::string message)
{
    return Result::failure({std::move(code), std::move(message)});
}

} // namespace

core::DiagnosticResult<ModelStageImportPlan>
plan_model_stage_import(const ModelPreparation& model, const ModelStageImportRequest& request)
{
    if (model.model.animation_only)
        return fail("model.animation_only_asset", "Animation-only VRMA cannot be mounted.");
    const auto scene = resolve_model_scene(model.binding_source, model.model.default_scene,
                                           request.scene, request.scene_ordinal);
    if (!scene)
        return fail("model.scene_selection", "Select a unique glTF scene.");
    if (!std::isfinite(request.aspect) || request.aspect <= 0)
        return fail("model.import_aspect", "Stage viewport aspect must be positive and finite.");
    ModelStageImportPlan plan{};
    plan.scene = scene.value();
    const SceneHierarchy hierarchy(model.model, plan.scene);
    const auto& roots = model.model.scenes[plan.scene].roots;
    const auto& scene_clips = model.binding_source.scenes[plan.scene].clips;
    const Indices excluded(request.excluded_clips.begin(), request.excluded_clips.end());
    if (excluded.size() != request.excluded_clips.size())
        return fail("model.import_clip_selection", "Duplicate excluded Model Clip.");
    for (const auto clip : excluded)
        if (std::find(scene_clips.begin(), scene_clips.end(), clip) == scene_clips.end())
            return fail("model.import_clip_selection", "Excluded Model Clip is outside the scene.");
    const auto active_target = [&](Index node) {
        return std::any_of(scene_clips.begin(), scene_clips.end(), [&](Index clip) {
            return !excluded.contains(clip) && targets(model.clips[clip], node);
        });
    };
    const auto add_object = [&](std::vector<Index> selected, bool whole_scene) {
        ModelStageObject object;
        object.roots = std::move(selected);
        object.excluded_clips = request.excluded_clips;
        if (!whole_scene && object.roots.size() == 1) {
            const auto node = object.roots.front();
            const auto parent = hierarchy.parents[node];
            const auto ancestor = parent ? hierarchy.world[*parent] : identity_matrix;
            const auto ancestor_trs = decompose_model_rest_matrix(ancestor);
            if (!ancestor_trs)
                return false;
            object.transform = *ancestor_trs;
            if (!active_target(node) && model.nodes[node].decomposable) {
                const auto lifted = decompose_model_rest_matrix(hierarchy.world[node]);
                if (lifted) {
                    object.mode = ModelRootTransformMode::StageOwned;
                    object.transform =
                        parent ? *lifted : model.nodes[node].rest_transform.value_or(*lifted);
                }
            }
        }
        plan.objects.push_back(std::move(object));
        return true;
    };

    if (request.mode == ModelStageImportMode::WholeScene) {
        add_object(roots, true);
    } else if (request.mode == ModelStageImportMode::TopLevel) {
        // Union all root groups joined by a non-excluded clip, including transitive coupling.
        std::vector<std::size_t> group(roots.size());
        std::iota(group.begin(), group.end(), 0);
        const auto unite = [&](std::size_t first, std::size_t second) {
            const auto old = group[second];
            const auto replacement = group[first];
            std::replace(group.begin(), group.end(), old, replacement);
        };
        std::map<Index, std::size_t> root_indices;
        for (std::size_t i = 0; i < roots.size(); ++i)
            root_indices.emplace(roots[i], i);
        // Skin dependencies couple roots even when there are no animation clips.
        for (const auto node : hierarchy.reachable) {
            const auto skin = model.model.nodes[node].skin;
            if (!skin)
                continue;
            for (const auto& joint : model.model.skins[*skin].joints) {
                if (!hierarchy.reachable.contains(joint.node))
                    return fail("model.skin_joint_outside_roots",
                                "Model scene omits a skin joint.");
                unite(root_indices.at(hierarchy.root_of(node)),
                      root_indices.at(hierarchy.root_of(joint.node)));
            }
        }
        for (const auto clip : scene_clips) {
            if (excluded.contains(clip))
                continue;
            std::optional<std::size_t> first;
            for (std::size_t i = 0; i < roots.size(); ++i) {
                const auto& coupled = model.clips[clip].scene_roots[plan.scene];
                if (std::find(coupled.begin(), coupled.end(), roots[i]) == coupled.end())
                    continue;
                if (!first)
                    first = i;
                else
                    unite(*first, i);
            }
        }
        std::map<std::size_t, std::vector<Index>> groups;
        for (std::size_t i = 0; i < roots.size(); ++i)
            groups[group[i]].push_back(roots[i]);
        for (auto& [_, members] : groups)
            add_object(std::move(members), false);
    } else {
        if (request.selected_nodes.empty())
            return fail("model.import_empty_selection", "Select at least one Model Node.");
        for (const auto node : request.selected_nodes)
            if (!hierarchy.reachable.contains(node))
                return fail("model.import_node_selection",
                            "Selected Model Node is outside the scene.");
        for (std::size_t i = 0; i < request.selected_nodes.size(); ++i)
            for (std::size_t j = i + 1; j < request.selected_nodes.size(); ++j)
                if (hierarchy.includes(request.selected_nodes[i], request.selected_nodes[j]) ||
                    hierarchy.includes(request.selected_nodes[j], request.selected_nodes[i]))
                    return fail("model.roots_overlap", "Selected Model Nodes overlap.");
        for (const auto node : request.selected_nodes) {
            for (const auto member : hierarchy.reachable) {
                const auto skin = model.model.nodes[member].skin;
                if (!skin || !hierarchy.includes(node, member))
                    continue;
                for (const auto& joint : model.model.skins[*skin].joints)
                    if (!hierarchy.includes(node, joint.node))
                        return fail("model.skin_joint_outside_roots",
                                    "Selected subtree omits a skin joint; import the coupled roots "
                                    "together.");
            }
            for (const auto clip : scene_clips) {
                if (excluded.contains(clip))
                    continue;
                bool inside = false, outside = false, ancestor = false;
                for (const auto& channel : model.clips[clip].channels) {
                    if (!hierarchy.reachable.contains(channel.node))
                        continue;
                    if (hierarchy.includes(node, channel.node))
                        inside = true;
                    else {
                        outside = true;
                        ancestor |= hierarchy.includes(channel.node, node);
                    }
                }
                for (const auto member : hierarchy.reachable) {
                    if (std::ranges::none_of(
                            model.clips[clip].morph_tracks,
                            [&](const auto& track) { return track.node == member; }))
                        continue;
                    if (hierarchy.includes(node, member))
                        inside = true;
                    else
                        outside = true;
                }
                if (ancestor || (inside && outside))
                    return fail("model.import_split_clip",
                                "Explicitly exclude split Model Clip: " + model.clips[clip].name +
                                    " (index " + std::to_string(clip) + ").");
            }
            if (!add_object({node}, false))
                return fail("model.import_ancestor_matrix",
                            "Omitted ancestor rest matrix is not decomposable to TRS.");
        }
    }

    if (request.import_cameras) {
        for (const auto node : hierarchy.reachable) {
            if (!model.nodes[node].camera)
                continue;
            const auto& camera = model.cameras[*model.nodes[node].camera];
            for (std::optional<Index> at = node; at; at = hierarchy.parents[*at]) {
                if (std::any_of(scene_clips.begin(), scene_clips.end(),
                                [&](Index clip) { return targets(model.clips[clip], *at); })) {
                    plan.warnings.push_back(
                        {"model.import_still_camera",
                         "Animated camera imported at rest: " + model.model.nodes[node].name});
                    break;
                }
            }
            const auto pose = camera_world_pose(hierarchy.world[node]);
            if (!pose) {
                plan.warnings.push_back(
                    {"model.import_camera_pose", "Skipped invalid camera pose."});
                continue;
            }
            const auto far_clip = camera.zfar.value_or(1000.0f);
            if (!camera.zfar)
                plan.warnings.push_back(
                    {"model.import_camera_far", "Infinite camera far plane replaced with 1000 m."});
            const auto authored_aspect = camera.perspective
                                             ? camera.aspect_ratio
                                             : std::optional<float>(camera.xmag / camera.ymag);
            if (authored_aspect && std::abs(*authored_aspect / request.aspect - 1) > 0.001f)
                plan.warnings.push_back(
                    {"model.import_camera_aspect", "Camera aspect differs from Stage viewport."});
            const CameraProjection projection =
                camera.perspective
                    ? CameraProjection(Perspective3D{
                          camera.yfov * 180.0f / std::numbers::pi_v<float>, camera.znear, far_clip})
                    : CameraProjection(Orthographic3D{2 * camera.ymag, camera.znear, far_clip});
            if (!valid_projection(projection)) {
                plan.warnings.push_back(
                    {"model.import_camera_projection", "Skipped invalid camera projection."});
                continue;
            }
            plan.cameras.push_back({node, *pose, projection});
        }
    }
    if (request.primary_camera_node) {
        const auto chosen =
            std::find_if(plan.cameras.begin(), plan.cameras.end(), [&](const auto& camera) {
                return camera.source_node == request.primary_camera_node;
            });
        if (chosen == plan.cameras.end())
            return fail("model.import_camera_selection", "Selected camera could not be imported.");
        plan.primary_camera = static_cast<std::size_t>(chosen - plan.cameras.begin());
    }
    if (plan.cameras.empty()) {
        std::optional<PreparedModelBounds> bounds;
        for (const auto node : hierarchy.reachable) {
            if (!model.nodes[node].local_bounds ||
                !std::any_of(plan.objects.begin(), plan.objects.end(), [&](const auto& object) {
                    return std::any_of(object.roots.begin(), object.roots.end(),
                                       [&](Index root) { return hierarchy.includes(root, node); });
                }))
                continue;
            const auto world =
                transform_model_bounds(*model.nodes[node].local_bounds, hierarchy.world[node]);
            if (!world)
                continue;
            if (!bounds)
                bounds = world;
            else
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    bounds->min[axis] = std::min(bounds->min[axis], world->min[axis]);
                    bounds->max[axis] = std::max(bounds->max[axis], world->max[axis]);
                }
        }
        Transform camera;
        float far_clip = 1000;
        if (bounds) {
            const auto& lo = bounds->min;
            const auto& hi = bounds->max;
            const float tan_half = std::tan(std::numbers::pi_v<float> / 6);
            const float distance = std::max({(hi[0] - lo[0]) / (2 * tan_half * request.aspect),
                                             (hi[1] - lo[1]) / (2 * tan_half), 0.1f}) *
                                       1.1f +
                                   0.1f;
            camera.position = {(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, hi[2] + distance};
            far_clip = std::max(far_clip, (hi[2] - lo[2] + distance) * 1.1f);
        } else {
            camera.position.z = 5;
        }
        plan.cameras.push_back({{}, camera, Perspective3D{60, 0.1f, far_clip}});
    }
    if (request.seed_default_lights) {
        plan.lights = {{"default-ambient-light", "#b8d0ff", "#38322e", 0.65f},
                       {"default-key-light", "#fff6e8", std::nullopt, 1.8f, {-35, -45, 0}}};
    }
    return Result::success(std::move(plan));
}

} // namespace noveltea::authoring
