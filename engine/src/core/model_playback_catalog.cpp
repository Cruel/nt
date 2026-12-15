#include "noveltea/core/model_playback_catalog.hpp"
#include "noveltea/core/prepared_model_codec.hpp"

namespace noveltea::core {
DiagnosticResult<ModelPlaybackCatalog>
model_playback_catalog(const PreparedModel& model, const PreparedModelStaticOccurrence& occurrence,
                       std::span<const std::uint32_t> excluded)
{
    using Output = DiagnosticResult<ModelPlaybackCatalog>;
    auto pose = evaluate_static_model_pose(model, prepared_model_geometry_bounds(model), occurrence,
                                           identity_matrix);
    if (!pose)
        return Output::failure(pose.error());
    ModelPlaybackCatalog result;
    result.blocked_tracking_nodes = model_spring_tracking_nodes(model);
    result.writable.resize(model.nodes.size());
    result.parents.emplace(model.nodes.size());
    std::set<std::uint32_t> included;
    for (const auto& node : pose.value().nodes)
        included.insert(node.node);
    for (const auto node : included)
        for (const auto child : model.nodes[node].children)
            if (included.contains(child))
                (*result.parents)[child] = node;
    for (const auto node : included)
        if (const auto mesh = model.nodes[node].mesh)
            for (std::uint32_t target = 0; target < model.meshes[*mesh].morph_targets.size();
                 ++target)
                result.morph_channels.insert({node, target});
    for (const auto& node : pose.value().nodes)
        result.writable[node.node] =
            decompose_model_rest_matrix(model.nodes[node.node].local).has_value();
    if (occurrence.stage_owned_root)
        result.writable[pose.value().nodes.front().node] = false;
    for (auto index : excluded)
        if (index >= model.clips.size() || !result.excluded.insert(index).second)
            return Output::failure({"model.invalid_exclusion", "Invalid excluded Model Clip."});
    for (const auto& bytes : model.clips) {
        auto sections = inspect_model_clip(bytes, model.nodes.size(), &model);
        if (!sections)
            return Output::failure({"model.invalid_clip", "Invalid prepared Model Clip."});
        ModelClipDefinition clip{sections->duration, {}};
        const auto tracks = decode_model_morph_tracks(*sections);
        if (!tracks)
            return Output::failure({"model.invalid_clip", "Invalid prepared Model morph tracks."});
        for (const auto& track : *tracks) {
            clip.morph_channels.insert({track.node, track.target});
        }
        for (std::uint32_t i = 0; i < sections->masks.size(); ++i) {
            auto mask = std::to_integer<unsigned>(sections->masks[i]);
            for (unsigned bit = 0; bit < 3; ++bit)
                if (mask & (1u << bit))
                    clip.channels.insert({i, static_cast<ModelProperty>(bit)});
        }
        result.clips.push_back(std::move(clip));
    }
    return Output::success(std::move(result));
}
} // namespace noveltea::core
