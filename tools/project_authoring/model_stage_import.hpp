#pragma once

#include "model_preparation.hpp"

namespace noveltea::authoring {

enum class ModelStageImportMode {
    TopLevel,
    WholeScene,
    Selected
};

// Indices refer to one inspected source revision, not to durable authoring selectors.
struct ModelStageImportRequest {
    std::optional<std::string> scene;
    ModelStageImportMode mode = ModelStageImportMode::TopLevel;
    std::vector<std::uint32_t> selected_nodes;
    std::vector<std::uint32_t> excluded_clips;
    bool import_cameras = true;
    bool seed_default_lights = true;
    std::optional<std::uint32_t> primary_camera_node;
    float aspect = 16.0f / 9.0f;
    std::optional<core::ModelSceneOrdinal> scene_ordinal;
};

struct ModelStageObject {
    std::vector<std::uint32_t> roots;
    ModelRootTransformMode mode = ModelRootTransformMode::ModelOwned;
    core::Transform transform;
    std::vector<std::uint32_t> excluded_clips;
};

struct ModelStageCamera {
    std::optional<std::uint32_t> source_node;
    core::Transform transform;
    core::CameraProjection projection;
};

struct ModelStageLight {
    std::string id;
    std::string color;
    std::optional<std::string> ground_color;
    float intensity;
    std::array<float, 3> rotation_deg{};
};

struct ModelStageImportPlan {
    std::uint32_t scene;
    std::vector<ModelStageObject> objects;
    std::vector<ModelStageCamera> cameras;
    std::vector<ModelStageLight> lights;
    std::size_t primary_camera = 0;
    core::Diagnostics warnings;
};

[[nodiscard]] core::DiagnosticResult<ModelStageImportPlan>
plan_model_stage_import(const ModelPreparation& model, const ModelStageImportRequest& request);

} // namespace noveltea::authoring
