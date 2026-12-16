#pragma once

#include <filesystem>
#include <optional>
#include <jsoncons/json.hpp>

namespace noveltea::cli {

// Render IPC is private to the native CLI. No public destination or mutable
// Project workspace path is accepted by this worker.
int run_engine_worker_render(const jsoncons::json& request,
                             const std::filesystem::path& request_path,
                             const std::filesystem::path& response_path,
                             const std::optional<std::filesystem::path>& system_root);

} // namespace noveltea::cli
