#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <filesystem>
#include <string>
#include <vector>

namespace noveltea::cli {

// Reuse the runtime shader compiler/reflection and revision checks without
// requiring a gameplay package. All project:/ inputs must be pinned under
// pinned_root; output_root and cache_root use the existing derived cache.
void prepare_native_shader_metadata(nlohmann::json& metadata, const nlohmann::json& project,
                                    const nlohmann::json& effective_materials,
                                    const nlohmann::json& revisions,
                                    const std::filesystem::path& pinned_root,
                                    const std::filesystem::path& cache_root,
                                    const std::filesystem::path& output_root,
                                    const std::vector<std::string>& variants,
                                    const std::function<bool()>& cancelled = {});

[[nodiscard]] nlohmann::json prepare_editor_models(const nlohmann::json& request);

// Physical preparation is deliberately separate from pure artifact assembly.
// The caller owns the admitted Project generation and must prove it remains
// current before and after this operation, including before publication.
[[nodiscard]] nlohmann::json
prepare_native_runtime_physical(const nlohmann::json& artifact, const nlohmann::json& admitted,
                                const std::string& project_root,
                                const std::function<bool()>& cancelled = {});

} // namespace noveltea::cli
