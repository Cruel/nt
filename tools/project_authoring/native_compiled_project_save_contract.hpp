#pragma once

#include <nlohmann/json.hpp>
#include <string>

namespace noveltea::cli {

// The persistent runtime Save Contract deliberately excludes editor metadata,
// localization, graphics settings, and nonpersistent source file details.
// Implements the compiled-project wire v1 projection and canonical hashing.
// The optional revisions are the pinned, exact physical source identities from
// native admission. Shape-only compiler probes may omit them; runnable
// artifact preparation must supply them.
[[nodiscard]] std::string
compiled_project_save_contract(const nlohmann::json& compiled_project,
                               const nlohmann::json* source_revisions = nullptr);

} // namespace noveltea::cli
