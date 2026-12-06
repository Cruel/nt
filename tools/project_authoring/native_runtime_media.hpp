#pragma once

#include <nlohmann/json.hpp>
#include <filesystem>
#include <functional>

namespace noveltea::cli {

// The render supervisor owns this unique cache work directory's lifetime,
// including termination before the media compiler can unwind its RAII.
[[nodiscard]] std::filesystem::path
focused_media_work_directory(const std::filesystem::path& cache_root,
                             const std::filesystem::path& private_root);

// Prepare the private runtime representation of semantic video Animation
// motions. Failure is an exception; the caller discards the candidate artifact.
void prepare_native_runtime_media(nlohmann::json& artifact, const nlohmann::json& project,
                                  const nlohmann::json& source_revisions,
                                  const std::filesystem::path& root,
                                  const std::function<bool()>& cancelled,
                                  const std::filesystem::path& cache_root = {});

} // namespace noveltea::cli
