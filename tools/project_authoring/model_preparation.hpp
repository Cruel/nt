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
};

struct ModelImageMetadata {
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

// No project mutation. Source and dependency bytes must stay inside the supplied boundary.
// An importer can stage the exact consumed dependency bytes without reopening the files.
[[nodiscard]] core::DiagnosticResult<ModelPreparation>
prepare_model_source(const std::filesystem::path& source, const std::filesystem::path& boundary);

} // namespace noveltea::authoring
