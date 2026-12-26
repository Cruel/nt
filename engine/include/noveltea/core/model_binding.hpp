#pragma once
#ifndef NOVELTEA_CORE_MODEL_BINDING_HPP
#define NOVELTEA_CORE_MODEL_BINDING_HPP

#include "noveltea/core/result.hpp"
#include "noveltea/core/prepared_model.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace noveltea::core {

// Occurrence is zero-based within the matching name group, never a glTF array index.
struct ModelNameSelector {
    std::string name;
    std::optional<std::uint32_t> occurrence;
};

struct ModelNodeSelector {
    ModelNameSelector scene;
    std::vector<ModelNameSelector> path;
};

struct ModelClipSelector {
    ModelNameSelector clip;
};

struct ModelMaterialSelector {
    ModelNameSelector material;
};

struct ModelMorphSelector {
    std::string name;
    std::optional<std::uint32_t> mesh = std::nullopt;
    std::optional<std::uint32_t> node = std::nullopt;
    std::optional<std::uint32_t> ordinal = std::nullopt;
};

using ModelBindingSelector =
    std::variant<ModelNodeSelector, ModelClipSelector, ModelMaterialSelector, ModelMorphSelector>;

struct ModelBinding {
    std::string key;
    ModelBindingSelector selector;
    std::optional<std::string> source_revision;
};

struct ModelNamedNode {
    std::string name;
    std::vector<std::uint32_t> children;
    std::optional<std::uint32_t> mesh = std::nullopt;
};

struct ModelNamedScene {
    std::string name;
    std::vector<std::uint32_t> roots;
    // Asset-wide clip and material indices reachable from this scene.
    std::vector<std::uint32_t> clips{};
    std::vector<std::uint32_t> materials{};
};

// Populated from structurally validated model metadata, independent of the source parser.
struct ModelBindingSource {
    std::string source_revision;
    std::vector<ModelNamedScene> scenes;
    std::vector<ModelNamedNode> nodes;
    std::vector<std::string> clips;
    // One entry per material, including texture-free and synthesized default slots.
    std::vector<std::string> materials;
    std::vector<std::vector<std::string>> morph_targets = {};
};

enum class ModelBindingKind {
    Node,
    Clip,
    Material,
    Morph
};
enum class ModelBindingError {
    StaleRevision,
    Missing,
    Ambiguous,
    InvalidOccurrence,
    InvalidKey,
    WrongKind,
    WrongScene,
    OverlappingRoots
};

struct ResolvedModelBinding {
    ModelBindingKind kind;
    std::uint32_t index;
    std::optional<std::uint32_t> scene;
    std::vector<ModelMorphChannel> morph_targets = {};
};

using ModelBindingResult = Result<ResolvedModelBinding, ModelBindingError>;

[[nodiscard]] Diagnostic model_binding_diagnostic(ModelBindingError error);
[[nodiscard]] ModelBindingResult resolve_model_binding(const ModelBindingSource& source,
                                                       const ModelBinding& binding);
[[nodiscard]] Result<void, ModelBindingError>
validate_model_bindings(const ModelBindingSource& source, std::span<const ModelBinding> bindings);
[[nodiscard]] ModelBindingResult resolve_model_name(const ModelBindingSource& source,
                                                    std::span<const ModelBinding> bindings,
                                                    ModelBindingKind kind, std::uint32_t scene,
                                                    std::string_view key_or_name);

struct ModelSceneOrdinal {
    std::uint32_t index;
    std::string source_revision;
};

// An explicit scene name or pinned ordinal never falls back to the declared default.
[[nodiscard]] Result<std::uint32_t, ModelBindingError>
resolve_model_scene(const ModelBindingSource& source, std::optional<std::uint32_t> default_scene,
                    std::optional<std::string_view> scene,
                    const std::optional<ModelSceneOrdinal>& ordinal = {});

struct ResolvedModelSubtrees {
    std::vector<std::uint32_t> roots;
    std::vector<std::uint32_t> nodes;
};

// An omitted selection means the whole scene; an explicitly empty selection is invalid.
[[nodiscard]] Result<ResolvedModelSubtrees, ModelBindingError>
resolve_model_subtrees(const ModelBindingSource& source, std::span<const ModelBinding> bindings,
                       std::uint32_t scene, const std::optional<std::vector<std::string>>& roots);

[[nodiscard]] ModelBindingResult
resolve_model_morph_name(const ModelBindingSource& source, std::span<const ModelBinding> bindings,
                         std::span<const std::uint32_t> selected_nodes,
                         std::string_view key_or_name);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MODEL_BINDING_HPP
