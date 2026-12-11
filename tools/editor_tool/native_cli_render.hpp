#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace noveltea::cli {

struct NativeRenderResult {
    std::string envelope;
    std::string message;
};

// Direct saved-workspace command, independent of daemon/engine linkage.
NativeRenderResult run_native_render(const std::vector<std::string>& command,
                                     const std::string& selected_project,
                                     const std::filesystem::path& project_root);

// Same-build disposable preparation process; never receives a final output path.
int run_native_render_preparation(const std::filesystem::path& input);

} // namespace noveltea::cli
