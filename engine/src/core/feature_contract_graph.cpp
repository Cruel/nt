#include "noveltea/core/feature_contract_graph.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <type_traits>

namespace noveltea::core {
namespace {

template<class T> Result<T, Diagnostics> graph_error(std::string code, std::string message)
{
    return Result<T, Diagnostics>::failure(
        {Diagnostic{.code = std::move(code), .message = std::move(message)}});
}

std::string dependency_text(const FeatureDependency& key)
{
    return std::visit([](const auto& id) { return id.text(); }, key);
}

FeatureDependency dependency(const FeatureResource& resource)
{
    return std::visit([](const auto& id) -> FeatureDependency { return id; }, resource);
}

std::optional<FeatureResource> resource(const FeatureDependency& key)
{
    return std::visit(
        [](const auto& id) -> std::optional<FeatureResource> {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, AssetId> || std::is_same_v<T, AnimationId> ||
                          std::is_same_v<T, MaterialId> || std::is_same_v<T, LayoutId>)
                return FeatureResource{id};
            return std::nullopt;
        },
        key);
}

void append_mounts(std::vector<FeatureDependency>& roots, std::span<const StageMount> mounts)
{
    for (const auto& mount : mounts)
        roots.emplace_back(mount.stage);
}

bool has_local_target(const std::vector<StageNode>& roots, const StageNodePath& path)
{
    if (path.empty())
        return false;
    auto* children = &roots;
    for (const auto& id : path) {
        const auto found = std::ranges::find(*children, id, &StageNode::id);
        if (found == children->end())
            return false;
        children = &found->children;
    }
    return true;
}

Result<void, Diagnostics> validate_inline_tracks(const std::vector<MotionTrack>& tracks,
                                                 const std::vector<StageNode>& nodes)
{
    std::set<MotionTrackId> ids;
    for (const auto& track : tracks) {
        if (!ids.insert(track.id).second)
            return graph_error<void>("motion.duplicate_track", "Duplicate inline Motion Track ID");
        const auto channels = motion_track_channels(track);
        if (!channels)
            return Result<void, Diagnostics>::failure(channels.error());
        for (const auto& channel : channels.value()) {
            if (!has_local_target(nodes, channel.target))
                return graph_error<void>("motion.missing_target",
                                         "Unknown local Motion Track target");
        }
    }
    return Result<void, Diagnostics>::success();
}

} // namespace

FeatureResources
compiled_feature_resources(std::span<const compiled::AssetResource> assets,
                           std::span<const compiled::AnimationResource> animations,
                           std::span<const compiled::LayoutResource> layouts,
                           std::span<const compiled::MaterialInterfaceResource> materials)
{
    FeatureResources result;
    for (const auto& asset : assets)
        result.try_emplace(asset.id);
    for (const auto& material : materials)
        result.try_emplace(material.id);
    for (const auto& animation : animations) {
        auto& edges = result[animation.id];
        for (const auto& motion : animation.motions) {
            for (const auto& frame : motion.frames)
                edges.emplace_back(frame.image);
            if (motion.video)
                edges.emplace_back(*motion.video);
        }
    }
    for (const auto& layout : layouts) {
        auto& edges = result[layout.id];
        for (const auto* source : {&layout.rml, &layout.rcss, &layout.lua})
            if (const auto* asset = std::get_if<compiled::AssetLayoutSource>(source))
                edges.emplace_back(asset->asset);
        for (const auto* dependencies :
             {&layout.dependencies.fonts, &layout.dependencies.images,
              &layout.dependencies.stylesheets, &layout.dependencies.data})
            for (const auto& asset : *dependencies)
                edges.emplace_back(asset);
        for (const auto& application : layout.dependencies.materials) {
            edges.emplace_back(application.material);
            for (const auto& texture : application.textures)
                edges.emplace_back(texture.source);
        }
    }
    return result;
}

std::vector<MotionTrackId>
collect_scene_motion_track_roots(std::span<const compiled::SceneDefinition> scenes)
{
    std::set<MotionTrackId> roots;
    for (const auto& scene : scenes) {
        for (const auto& instruction : scene.program.instructions) {
            const auto* motion = std::get_if<compiled::StageMotionInstruction>(&instruction);
            if (motion && motion->track && motion->track->kind == MotionTrackRefKind::Record)
                roots.insert(motion->track->id);
        }
    }
    return {roots.begin(), roots.end()};
}

Result<FeatureContractGraph, Diagnostics>
FeatureContractGraph::compile(const SpatialDefinitions& definitions,
                              const FeatureResources& resources,
                              std::span<const MotionTrackId> extra_motion_roots)
{
    FeatureContractGraph graph;
    std::vector<FeatureDependency> declared;
    for (const auto& [key, edges] : resources) {
        auto& node = graph.m_nodes[dependency(key)];
        for (const auto& edge : edges)
            node.edges.insert(dependency(edge));
    }

    const auto collect = [&](const auto& self, Node& entry, const std::vector<StageNode>& nodes,
                             std::size_t depth) -> bool {
        if (nodes.empty())
            return true;
        if (depth >= max_stage_node_depth)
            return false;
        std::set<StageNodeId> siblings;
        for (const auto& node : nodes) {
            if (!siblings.insert(node.id).second || !validate_stage_node(node) ||
                ++entry.direct_nodes > max_expanded_stage_nodes)
                return false;
            if (node.transform.billboard != Billboard::None)
                entry.requires_spatial_3d = true;
            if (node.composition) {
                entry.edges.insert(*node.composition);
                ++entry.composition_counts[*node.composition];
            }
            const auto material_edges = [&](const auto& material) {
                if (!material)
                    return;
                entry.edges.insert(material->material);
                for (const auto& texture : material->textures)
                    entry.edges.insert(texture.source);
            };
            material_edges(node.flatten_material);
            for (const auto& attachment : node.attachments) {
                std::visit(
                    [&](const auto& feature) {
                        using T = std::decay_t<decltype(feature)>;
                        if constexpr (std::is_same_v<T, Visual>) {
                            if (feature.source) {
                                std::visit(
                                    [&](const auto& visual) {
                                        using V = std::decay_t<decltype(visual)>;
                                        if constexpr (std::is_same_v<V, compiled::ImageVisual>)
                                            entry.edges.insert(visual.image);
                                        else
                                            entry.edges.insert(visual.animation);
                                    },
                                    *feature.source);
                            }
                            material_edges(feature.material);
                        } else if constexpr (std::is_same_v<T, Mesh>) {
                            entry.requires_spatial_3d = true;
                            if (feature.texture)
                                entry.edges.insert(*feature.texture);
                            material_edges(feature.material);
                        } else if constexpr (std::is_same_v<T, Camera>) {
                            if (!std::holds_alternative<Canvas2D>(feature.projection))
                                entry.requires_spatial_3d = true;
                        } else if constexpr (std::is_same_v<T, InputRegion>) {
                            if (std::holds_alternative<InputBox>(feature.shape))
                                entry.requires_spatial_3d = true;
                            if (feature.alpha_mask)
                                entry.edges.insert(*feature.alpha_mask);
                        } else if constexpr (std::is_same_v<T, LayoutSurface>) {
                            entry.edges.insert(feature.layout);
                            material_edges(feature.material);
                        }
                    },
                    attachment);
            }
            if (!self(self, entry, node.children, depth + 1))
                return false;
        }
        return true;
    };

    for (const auto& [id, stage] : definitions.stages) {
        declared.emplace_back(id);
        auto& entry = graph.m_nodes[id];
        entry.requires_spatial_3d = stage.space == StageSpace::World3D;
        if (id != stage.id || !collect(collect, entry, stage.nodes, 0))
            return graph_error<FeatureContractGraph>("spatial.invalid_stage",
                                                     "Invalid Stage: " + id.text());
        const auto tracks = validate_inline_tracks(stage.motion_tracks, stage.nodes);
        if (!tracks)
            return Result<FeatureContractGraph, Diagnostics>::failure(tracks.error());
    }
    for (const auto& [id, composition] : definitions.compositions) {
        declared.emplace_back(id);
        auto& entry = graph.m_nodes[id];
        if (id != composition.id || !collect(collect, entry, composition.nodes, 0))
            return graph_error<FeatureContractGraph>("spatial.invalid_composition",
                                                     "Invalid Composition: " + id.text());
        const auto tracks = validate_inline_tracks(composition.motion_tracks, composition.nodes);
        if (!tracks)
            return Result<FeatureContractGraph, Diagnostics>::failure(tracks.error());
    }
    for (const auto& [id, track] : definitions.motion_tracks) {
        if (id != track.id)
            return graph_error<FeatureContractGraph>("motion.invalid_track",
                                                     "Motion Track ID mismatch");
        const auto checked = validate_motion_track(track);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(checked.error());
        graph.m_nodes.try_emplace(id);
    }
    for (const auto& [room, mounts] : definitions.room_mounts) {
        std::set<StageMountSlotId> slots;
        for (const auto& mount : mounts) {
            if (!slots.insert(mount.slot).second)
                return graph_error<FeatureContractGraph>("spatial.duplicate_mount",
                                                         "Duplicate Stage mount slot in Room: " +
                                                             room.text());
            if (!definitions.stages.contains(mount.stage))
                return graph_error<FeatureContractGraph>(
                    "spatial.missing_stage", "Unknown mounted Stage: " + mount.stage.text());
        }
    }

    // Validate every declared Composition, not just those currently mounted. Memoized expansion
    // sizes account for repeated instances without allocating the expanded tree.
    struct Expansion {
        std::size_t depth;
        std::size_t count;
    };
    std::map<FeatureDependency, Expansion> expansions;
    std::set<FeatureDependency> active;
    const auto expansion = [&](const auto& self, const FeatureDependency& key,
                               std::size_t stack_depth) -> Result<Expansion, Diagnostics> {
        if (stack_depth > max_composition_depth)
            return graph_error<Expansion>("spatial.composition_depth",
                                          "Composition nesting exceeds its limit");
        if (active.contains(key))
            return graph_error<Expansion>("spatial.composition_cycle",
                                          "Composition cycle: " + dependency_text(key));
        if (const auto cached = expansions.find(key); cached != expansions.end())
            return Result<Expansion, Diagnostics>::success(cached->second);
        const auto node = graph.m_nodes.find(key);
        if (node == graph.m_nodes.end())
            return graph_error<Expansion>("spatial.missing_composition",
                                          "Unknown Composition: " + dependency_text(key));
        active.insert(key);
        Expansion value{0, node->second.direct_nodes};
        for (const auto& [child, occurrences] : node->second.composition_counts) {
            const auto nested = self(self, FeatureDependency{child}, stack_depth + 1);
            if (!nested)
                return nested;
            value.depth = std::max(value.depth, nested.value().depth + 1);
            if (value.depth > max_composition_depth)
                return graph_error<Expansion>("spatial.composition_depth",
                                              "Composition nesting exceeds its limit");
            if (nested.value().count > (max_expanded_stage_nodes - value.count) / occurrences)
                return graph_error<Expansion>(
                    "spatial.node_limit", "Expanded Stage or Composition exceeds its node limit");
            value.count += nested.value().count * occurrences;
        }
        active.erase(key);
        expansions.emplace(key, value);
        return Result<Expansion, Diagnostics>::success(value);
    };
    for (const auto& key : declared) {
        const auto checked = expansion(expansion, key, 0);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(checked.error());
    }

    declared.insert(declared.end(), extra_motion_roots.begin(), extra_motion_roots.end());
    auto closure = graph.closure(declared);
    if (!closure)
        return Result<FeatureContractGraph, Diagnostics>::failure(closure.error());
    graph.m_declared = std::move(closure.value());

    // Use the same Stage expansion validation as mounting, including projection compatibility
    // and output addresses through nested Composition instances.
    for (const auto& [id, stage] : definitions.stages) {
        (void)id;
        const auto checked = validate_stage_definition(definitions, stage);
        if (!checked)
            return Result<FeatureContractGraph, Diagnostics>::failure(checked.error());
    }
    return Result<FeatureContractGraph, Diagnostics>::success(std::move(graph));
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::closure(std::span<const FeatureDependency> roots) const
{
    FeatureClosure result;
    std::vector<FeatureDependency> pending(roots.begin(), roots.end());
    while (!pending.empty()) {
        auto key = std::move(pending.back());
        pending.pop_back();
        if (!result.reachable.insert(key).second)
            continue;
        const auto found = m_nodes.find(key);
        if (found == m_nodes.end())
            return graph_error<FeatureClosure>("spatial.missing_dependency",
                                               "Unknown Feature Contract dependency: " +
                                                   dependency_text(key));
        if (const auto r = resource(key))
            result.resources.insert(*r);
        if (found->second.requires_spatial_3d)
            result.required_features.emplace(spatial_3d_feature);
        pending.insert(pending.end(), found->second.edges.begin(), found->second.edges.end());
    }
    return Result<FeatureClosure, Diagnostics>::success(std::move(result));
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::mandatory_readiness(std::span<const StageMount> mounted) const
{
    std::vector<FeatureDependency> roots;
    append_mounts(roots, mounted);
    return closure(roots);
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::speculative_prefetch(std::span<const StageId> predicted) const
{
    const std::vector<FeatureDependency> roots(predicted.begin(), predicted.end());
    return closure(roots);
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::runtime_demand(std::span<const FeatureDependency> demanded) const
{
    return closure(demanded);
}

Result<FeatureClosure, Diagnostics>
FeatureContractGraph::residency(std::span<const StageMount> current,
                                std::span<const StageMount> candidate,
                                std::span<const StageMount> predecessor) const
{
    std::vector<FeatureDependency> roots;
    append_mounts(roots, current);
    append_mounts(roots, candidate);
    append_mounts(roots, predecessor);
    return closure(roots);
}

std::set<std::string> FeatureContractGraph::missing_compiled_features(
    const std::set<std::string>& compiled_features) const
{
    std::set<std::string> missing;
    std::set_difference(m_declared.required_features.begin(), m_declared.required_features.end(),
                        compiled_features.begin(), compiled_features.end(),
                        std::inserter(missing, missing.end()));
    return missing;
}

} // namespace noveltea::core
