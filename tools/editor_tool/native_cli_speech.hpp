#pragma once

#include "native_cli_render.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::cli {

// `noveltea speech export|import|generate|generate-visemes|validate` on saved Project sources. Uses
// no engine graphics, audio device or daemon.
NativeRenderResult run_native_speech(const std::vector<std::string>& command,
                                     const std::filesystem::path& project_root);

// Editor-only analysis of a verified, private copy of the recording.
std::string generate_editor_visemes(std::string_view request);

} // namespace noveltea::cli
