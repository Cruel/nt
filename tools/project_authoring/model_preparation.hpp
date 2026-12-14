#pragma once

#include <noveltea/core/model_binding.hpp>
#include <noveltea/core/prepared_model.hpp>

#include <filesystem>

namespace noveltea::authoring {

struct ModelSourceDependency {
    // URI-decoded path relative to the source file's parent directory.
    std::string relative_path;
    std::string content_hash;
    std::vector<std::byte> bytes;
    std::vector<std::uint32_t> images;
};

enum class ModelChannelPath {
    Translation,
    Rotation,
    Scale
};
enum class ModelInterpolation {
    Step,
    Linear,
    CubicSpline
};

struct ModelClipChannel {
    std::uint32_t node;
    ModelChannelPath path;
    ModelInterpolation interpolation;
    std::vector<float> times;
    std::vector<float> values;
};

struct ModelClipMetadata {
    std::string name;
    float duration = 0;
    std::vector<ModelClipChannel> channels;
    // Scene-indexed sets of roots targeted by this clip; multiple roots are coupled.
    std::vector<std::vector<std::uint32_t>> scene_roots;
    std::vector<core::ModelMorphTrack> morph_tracks = {};
};

struct ModelCameraMetadata {
    std::string name;
    bool perspective = true;
    float yfov = 0;
    std::optional<float> aspect_ratio;
    float xmag = 0;
    float ymag = 0;
    float znear = 0;
    std::optional<float> zfar;
};

struct ModelNodeMetadata {
    std::optional<std::uint32_t> camera;
    std::optional<core::PreparedModelBounds> local_bounds;
    bool decomposable = true;
    std::optional<core::Transform> rest_transform;
};

struct ModelImageMetadata {
    std::vector<std::byte> bytes;
    std::string name;
    std::optional<std::string> dependency;
    bool has_alpha = false;
};

struct ModelPreparation {
    core::PreparedModel model;
    core::ModelBindingSource binding_source;
    std::vector<ModelNodeMetadata> nodes;
    std::vector<ModelClipMetadata> clips;
    std::vector<ModelCameraMetadata> cameras;
    std::vector<ModelImageMetadata> images;
    std::vector<ModelSourceDependency> dependencies;
    std::string source_hash;
    core::Diagnostics diagnostics;
};

struct PreparedModelFile {
    std::string path;
    std::vector<std::byte> bytes;
};

// Emit the immutable geometry artifact and each encoded image as an
// independently addressable file. The first entry is always the Model.
[[nodiscard]] core::DiagnosticResult<std::vector<PreparedModelFile>>
prepare_model_files(std::string_view asset_id, const ModelPreparation& prepared);

enum class ModelRootTransformMode {
    ModelOwned,
    StageOwned
};

// Authoring selectors are resolved once against the host preparation metadata.
// The runtime will consume resolved indices, not glTF names or ordinals.
struct ModelOccurrenceSelectors {
    std::optional<std::string> scene;
    std::optional<std::vector<std::string>> roots;
    ModelRootTransformMode root_transform_mode = ModelRootTransformMode::ModelOwned;
    std::vector<std::string> excluded_clips;
    std::vector<std::string> node_overrides;
    std::vector<std::string> texture_overrides;
    // Host-only, source-revision-pinned scene selection for standalone inspection.
    std::optional<std::uint32_t> preview_scene = std::nullopt;
    std::optional<core::ModelSceneOrdinal> scene_ordinal;
};

struct ResolvedModelOccurrence {
    std::uint32_t scene;
    core::ResolvedModelSubtrees subtrees;
    std::optional<std::uint32_t> locked_root;
    std::vector<std::uint32_t> excluded_clips;
    std::vector<std::uint32_t> node_overrides;
    std::vector<std::uint32_t> texture_overrides;
};

[[nodiscard]] core::DiagnosticResult<ResolvedModelOccurrence>
resolve_model_occurrence(const ModelPreparation& model,
                         std::span<const core::ModelBinding> bindings,
                         const ModelOccurrenceSelectors& selectors);

struct AuthoredModelNodeOverride {
    std::string selector;
    core::TransformOverride transform;
    bool additive = false;
};

// Converts the already-admitted selectors and local TRS overrides into the
// exact static runtime occurrence. The named values must match the selectors.
[[nodiscard]] core::DiagnosticResult<core::PreparedModelStaticOccurrence>
lower_static_model_occurrence(const ModelPreparation& model,
                              std::span<const core::ModelBinding> bindings,
                              const ModelOccurrenceSelectors& selectors,
                              std::span<const AuthoredModelNodeOverride> overrides);

// No project mutation. Source and dependency bytes must stay inside the supplied boundary.
// An importer can stage the exact consumed dependency bytes without reopening the files.
[[nodiscard]] core::DiagnosticResult<ModelPreparation>
prepare_model_source(const std::filesystem::path& source, const std::filesystem::path& boundary);

} // namespace noveltea::authoring
