#pragma once

#include "native_cli_render.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace noveltea::cli {

// Direct saved-workspace or local-file Avatar Review command, independent of daemon/engine link.
NativeRenderResult run_native_review(const std::vector<std::string>& command,
                                     const std::string& selected_project,
                                     const std::filesystem::path& project_root);

// Same-build disposable preparation process for `noveltea review`; never sees the final path.
int run_native_review_preparation(const std::filesystem::path& input);

// Lightweight self-check confirming the embedded review HTML template inflates and populates.
int verify_native_review_page();

} // namespace noveltea::cli
