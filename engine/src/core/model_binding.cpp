#include "noveltea/core/model_binding.hpp"

#include <algorithm>
#include <set>

namespace noveltea::core {
namespace {
using IndexResult = Result<std::uint32_t, ModelBindingError>;

template<class Name>
IndexResult select(const ModelNameSelector& selector, std::span<const std::uint32_t> indices,
                   Name name)
{
    std::size_t count = 0;
    std::uint32_t chosen = 0;
    for (const auto index : indices) {
        if (name(index) != selector.name)
            continue;
        if (count == selector.occurrence.value_or(0))
            chosen = index;
        ++count;
    }
    if (count == 0)
        return IndexResult::failure(ModelBindingError::Missing);
    if (selector.occurrence) {
        if (*selector.occurrence >= count || (count == 1 && !selector.name.empty()))
            return IndexResult::failure(ModelBindingError::InvalidOccurrence);
    } else if (count != 1 || selector.name.empty()) {
        return IndexResult::failure(ModelBindingError::Ambiguous);
    }
    return IndexResult::success(chosen);
}

template<class Name>
IndexResult select_all(const ModelNameSelector& selector, std::size_t count, Name name)
{
    std::vector<std::uint32_t> indices;
    indices.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
        indices.push_back(i);
    return select(selector, indices, name);
}

bool ordinal(const ModelBindingSelector& selector)
{
    if (const auto* node = std::get_if<ModelNodeSelector>(&selector))
        return node->scene.occurrence.has_value() ||
               std::any_of(node->path.begin(), node->path.end(),
                           [](const auto& part) { return part.occurrence.has_value(); });
    if (const auto* clip = std::get_if<ModelClipSelector>(&selector))
        return clip->clip.occurrence.has_value();
    if (const auto* morph = std::get_if<ModelMorphSelector>(&selector))
        return morph->ordinal.has_value() || morph->mesh.has_value() || morph->node.has_value();
    return std::get<ModelMaterialSelector>(selector).material.occurrence.has_value();
}

ModelBindingResult finish(const IndexResult& index, ModelBindingKind kind,
                          std::optional<std::uint32_t> scene = {})
{
    if (!index)
        return ModelBindingResult::failure(index.error());
    return ModelBindingResult::success({kind, index.value(), scene});
}

ModelBindingResult resolve_morph(const ModelBindingSource& source,
                                 const ModelMorphSelector& selector,
                                 const std::set<std::uint32_t>& nodes)
{
    const auto fail = [](ModelBindingError error) { return ModelBindingResult::failure(error); };
    ResolvedModelBinding result{ModelBindingKind::Morph, 0, {}};
    if (selector.ordinal) {
        if (!selector.name.empty() || selector.mesh.has_value() == selector.node.has_value())
            return fail(ModelBindingError::InvalidOccurrence);
        for (const auto node : nodes) {
            const auto mesh = source.nodes[node].mesh;
            if (!mesh || (selector.node && *selector.node != node) ||
                (selector.mesh && *selector.mesh != *mesh))
                continue;
            if (*mesh >= source.morph_targets.size() ||
                *selector.ordinal >= source.morph_targets[*mesh].size())
                return fail(ModelBindingError::Missing);
            result.morph_targets.push_back({node, *selector.ordinal});
        }
    } else {
        if (selector.name.empty() || selector.mesh || selector.node)
            return fail(ModelBindingError::InvalidOccurrence);
        for (const auto node : nodes) {
            const auto selected_mesh = source.nodes[node].mesh;
            if (!selected_mesh)
                continue;
            const auto mesh = *selected_mesh;
            if (mesh >= source.morph_targets.size())
                return fail(ModelBindingError::Missing);
            const auto& targets = source.morph_targets[mesh];
            std::optional<std::uint32_t> match;
            for (std::uint32_t i = 0; i < targets.size(); ++i) {
                if (targets[i] != selector.name)
                    continue;
                if (match)
                    return fail(ModelBindingError::Ambiguous);
                match = i;
            }
            if (match)
                result.morph_targets.push_back({node, *match});
        }
    }
    if (result.morph_targets.empty())
        return fail(ModelBindingError::Missing);
    return ModelBindingResult::success(std::move(result));
}
} // namespace

Diagnostic model_binding_diagnostic(ModelBindingError error)
{
    switch (error) {
    case ModelBindingError::StaleRevision:
        return {"model.binding_stale",
                "Ordinal Model Binding needs review after source revision change."};
    case ModelBindingError::Missing:
        return {"model.binding_missing",
                "Model Binding target no longer exists; repair its selector."};
    case ModelBindingError::Ambiguous:
        return {"model.binding_ambiguous",
                "Model Binding selector matches multiple or unnamed targets."};
    case ModelBindingError::InvalidOccurrence:
        return {"model.binding_occurrence",
                "Model Binding occurrence no longer identifies a duplicate or unnamed target."};
    case ModelBindingError::InvalidKey:
        return {"model.binding_key", "Invalid or duplicate Model Binding key."};
    case ModelBindingError::WrongKind:
    case ModelBindingError::WrongScene:
        return {"model.binding_target", "Model Binding target has the wrong kind or scene."};
    case ModelBindingError::OverlappingRoots:
        return {"model.roots_overlap", "Model root selections overlap."};
    }
    return {"model.binding_invalid", "Invalid Model Binding."};
}

ModelBindingResult resolve_model_binding(const ModelBindingSource& source,
                                         const ModelBinding& binding)
{
    if (binding.key.empty())
        return ModelBindingResult::failure(ModelBindingError::InvalidKey);
    if (ordinal(binding.selector) &&
        (source.source_revision.empty() || binding.source_revision != source.source_revision))
        return ModelBindingResult::failure(ModelBindingError::StaleRevision);
    if (const auto* node = std::get_if<ModelNodeSelector>(&binding.selector)) {
        const auto scene = select_all(node->scene, source.scenes.size(),
                                      [&](auto i) { return source.scenes[i].name; });
        if (!scene)
            return ModelBindingResult::failure(scene.error());
        if (node->path.empty())
            return ModelBindingResult::failure(ModelBindingError::Missing);
        std::span<const std::uint32_t> siblings = source.scenes[scene.value()].roots;
        auto current = IndexResult::failure(ModelBindingError::Missing);
        for (const auto& part : node->path) {
            if (std::any_of(siblings.begin(), siblings.end(),
                            [&](auto i) { return i >= source.nodes.size(); }))
                return ModelBindingResult::failure(ModelBindingError::Missing);
            current = select(part, siblings, [&](auto i) { return source.nodes[i].name; });
            if (!current)
                return ModelBindingResult::failure(current.error());
            siblings = source.nodes[current.value()].children;
        }
        return finish(current, ModelBindingKind::Node, scene.value());
    }
    if (const auto* clip = std::get_if<ModelClipSelector>(&binding.selector))
        return finish(
            select_all(clip->clip, source.clips.size(), [&](auto i) { return source.clips[i]; }),
            ModelBindingKind::Clip);
    if (const auto* morph = std::get_if<ModelMorphSelector>(&binding.selector)) {
        std::set<std::uint32_t> nodes;
        for (std::uint32_t i = 0; i < source.nodes.size(); ++i)
            nodes.insert(i);
        return resolve_morph(source, *morph, nodes);
    }
    const auto& material = std::get<ModelMaterialSelector>(binding.selector);
    const auto index = select_all(material.material, source.materials.size(),
                                  [&](auto i) { return source.materials[i]; });
    return finish(index, ModelBindingKind::Material);
}

Result<void, ModelBindingError> validate_model_bindings(const ModelBindingSource& source,
                                                        std::span<const ModelBinding> bindings)
{
    std::set<std::string_view> keys;
    for (const auto& binding : bindings) {
        if (!keys.insert(binding.key).second)
            return Result<void, ModelBindingError>::failure(ModelBindingError::InvalidKey);
        const auto resolved = resolve_model_binding(source, binding);
        if (!resolved)
            return Result<void, ModelBindingError>::failure(resolved.error());
    }
    return Result<void, ModelBindingError>::success();
}

ModelBindingResult resolve_model_name(const ModelBindingSource& source,
                                      std::span<const ModelBinding> bindings, ModelBindingKind kind,
                                      std::uint32_t scene, std::string_view key_or_name)
{
    if (kind == ModelBindingKind::Morph) {
        const auto selected = resolve_model_subtrees(source, bindings, scene, std::nullopt);
        if (!selected)
            return ModelBindingResult::failure(selected.error());
        return resolve_model_morph_name(source, bindings, selected.value().nodes, key_or_name);
    }
    const ModelBinding* matched = nullptr;
    for (const auto& binding : bindings) {
        if (binding.key != key_or_name)
            continue;
        if (matched)
            return ModelBindingResult::failure(ModelBindingError::InvalidKey);
        matched = &binding;
    }
    if (matched) {
        auto result = resolve_model_binding(source, *matched);
        if (!result)
            return result;
        if (result && result.value().kind != kind)
            return ModelBindingResult::failure(ModelBindingError::WrongKind);
        if (scene >= source.scenes.size() ||
            (result.value().scene && *result.value().scene != scene))
            return ModelBindingResult::failure(ModelBindingError::WrongScene);
        if (kind != ModelBindingKind::Node) {
            const auto& indices = kind == ModelBindingKind::Clip ? source.scenes[scene].clips
                                                                 : source.scenes[scene].materials;
            if (std::find(indices.begin(), indices.end(), result.value().index) == indices.end())
                return ModelBindingResult::failure(ModelBindingError::WrongScene);
        }
        return result;
    }
    if (scene >= source.scenes.size())
        return ModelBindingResult::failure(ModelBindingError::WrongScene);
    const ModelNameSelector selector{std::string(key_or_name), {}};
    if (kind != ModelBindingKind::Node) {
        const auto& indices = kind == ModelBindingKind::Clip ? source.scenes[scene].clips
                                                             : source.scenes[scene].materials;
        const auto& names = kind == ModelBindingKind::Clip ? source.clips : source.materials;
        if (std::any_of(indices.begin(), indices.end(), [&](auto i) { return i >= names.size(); }))
            return ModelBindingResult::failure(ModelBindingError::Missing);
        return finish(select(selector, indices, [&](auto i) { return names[i]; }), kind);
    }
    std::vector<std::uint32_t> nodes;
    std::set<std::uint32_t> visited;
    auto pending = source.scenes[scene].roots;
    while (!pending.empty()) {
        const auto index = pending.back();
        pending.pop_back();
        if (index >= source.nodes.size())
            return ModelBindingResult::failure(ModelBindingError::Missing);
        if (!visited.insert(index).second)
            continue;
        nodes.push_back(index);
        const auto& children = source.nodes[index].children;
        pending.insert(pending.end(), children.begin(), children.end());
    }
    return finish(select(selector, nodes, [&](auto i) { return source.nodes[i].name; }), kind,
                  scene);
}

ModelBindingResult resolve_model_morph_name(const ModelBindingSource& source,
                                            std::span<const ModelBinding> bindings,
                                            std::span<const std::uint32_t> selected_nodes,
                                            std::string_view key_or_name)
{
    std::set<std::uint32_t> nodes;
    for (const auto node : selected_nodes) {
        if (node >= source.nodes.size())
            return ModelBindingResult::failure(ModelBindingError::Missing);
        nodes.insert(node);
    }
    const ModelBinding* matched = nullptr;
    for (const auto& binding : bindings)
        if (binding.key == key_or_name) {
            if (matched)
                return ModelBindingResult::failure(ModelBindingError::InvalidKey);
            matched = &binding;
        }
    if (!matched)
        return resolve_morph(source, ModelMorphSelector{std::string(key_or_name)}, nodes);
    const auto* morph = std::get_if<ModelMorphSelector>(&matched->selector);
    if (!morph)
        return ModelBindingResult::failure(ModelBindingError::WrongKind);
    if (ordinal(matched->selector) &&
        (source.source_revision.empty() || matched->source_revision != source.source_revision))
        return ModelBindingResult::failure(ModelBindingError::StaleRevision);
    if (morph->node && std::ranges::find(selected_nodes, *morph->node) == selected_nodes.end())
        return ModelBindingResult::failure(ModelBindingError::WrongScene);
    return resolve_morph(source, *morph, nodes);
}

Result<std::uint32_t, ModelBindingError>
resolve_model_scene(const ModelBindingSource& source, std::optional<std::uint32_t> default_scene,
                    std::optional<std::string_view> scene,
                    const std::optional<ModelSceneOrdinal>& ordinal)
{
    if (ordinal) {
        if (scene || ordinal->index >= source.scenes.size())
            return IndexResult::failure(ModelBindingError::WrongScene);
        if (source.source_revision.empty() || ordinal->source_revision != source.source_revision)
            return IndexResult::failure(ModelBindingError::StaleRevision);
        return IndexResult::success(ordinal->index);
    }
    if (scene)
        return select_all({std::string(*scene), {}}, source.scenes.size(),
                          [&](auto i) { return source.scenes[i].name; });
    if (default_scene) {
        if (*default_scene >= source.scenes.size())
            return IndexResult::failure(ModelBindingError::WrongScene);
        return IndexResult::success(*default_scene);
    }
    if (source.scenes.size() == 1)
        return IndexResult::success(0);
    return IndexResult::failure(source.scenes.empty() ? ModelBindingError::Missing
                                                      : ModelBindingError::Ambiguous);
}

Result<ResolvedModelSubtrees, ModelBindingError>
resolve_model_subtrees(const ModelBindingSource& source, std::span<const ModelBinding> bindings,
                       std::uint32_t scene, const std::optional<std::vector<std::string>>& roots)
{
    using SubtreeResult = Result<ResolvedModelSubtrees, ModelBindingError>;
    if (scene >= source.scenes.size())
        return SubtreeResult::failure(ModelBindingError::WrongScene);
    ResolvedModelSubtrees selection;
    if (roots) {
        if (roots->empty())
            return SubtreeResult::failure(ModelBindingError::Missing);
        for (const auto& root : *roots) {
            const auto resolved =
                resolve_model_name(source, bindings, ModelBindingKind::Node, scene, root);
            if (!resolved)
                return SubtreeResult::failure(resolved.error());
            selection.roots.push_back(resolved.value().index);
        }
    } else {
        selection.roots = source.scenes[scene].roots;
    }
    std::set<std::uint32_t> visited;
    // One traversal catches duplicate aliases, ancestor/descendant overlap, and malformed cycles.
    auto pending = std::vector<std::uint32_t>(selection.roots.rbegin(), selection.roots.rend());
    while (!pending.empty()) {
        const auto node = pending.back();
        pending.pop_back();
        if (node >= source.nodes.size())
            return SubtreeResult::failure(ModelBindingError::Missing);
        if (!visited.insert(node).second)
            return SubtreeResult::failure(ModelBindingError::OverlappingRoots);
        selection.nodes.push_back(node);
        const auto& children = source.nodes[node].children;
        pending.insert(pending.end(), children.rbegin(), children.rend());
    }
    return SubtreeResult::success(std::move(selection));
}

} // namespace noveltea::core
