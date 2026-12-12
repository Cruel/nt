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
    return std::get<ModelTextureSelector>(selector).material.occurrence.has_value();
}

ModelBindingResult finish(const IndexResult& index, ModelBindingKind kind,
                          std::optional<std::uint32_t> scene = {})
{
    if (!index)
        return ModelBindingResult::failure(index.error());
    return ModelBindingResult::success({kind, index.value(), scene});
}
} // namespace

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
    const auto& texture = std::get<ModelTextureSelector>(binding.selector);
    const auto index = select_all(texture.material, source.materials.size(),
                                  [&](auto i) { return source.materials[i]; });
    if (index && (index.value() >= source.material_has_texture.size() ||
                  !source.material_has_texture[index.value()]))
        return ModelBindingResult::failure(ModelBindingError::Missing);
    return finish(index, ModelBindingKind::Texture);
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
            const auto& indices = kind == ModelBindingKind::Clip
                                      ? source.scenes[scene].clips
                                      : source.scenes[scene].texture_materials;
            if (std::find(indices.begin(), indices.end(), result.value().index) == indices.end())
                return ModelBindingResult::failure(ModelBindingError::WrongScene);
        }
        return result;
    }
    if (scene >= source.scenes.size())
        return ModelBindingResult::failure(ModelBindingError::WrongScene);
    const ModelNameSelector selector{std::string(key_or_name), {}};
    if (kind != ModelBindingKind::Node) {
        const auto& indices = kind == ModelBindingKind::Clip
                                  ? source.scenes[scene].clips
                                  : source.scenes[scene].texture_materials;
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

} // namespace noveltea::core
