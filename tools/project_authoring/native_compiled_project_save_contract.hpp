#pragma once

#include <jsoncons/json.hpp>
#include <string>
#include <set>

namespace noveltea::cli {

// The same localized mask closure used by the pinned Save Contract. Used by
// the resident compiler to retain exactly the physical evidence it consumes.
[[nodiscard]] std::set<std::string>
compiled_project_drop_mask_sources(const jsoncons::json& compiled_project);

// The persistent runtime Save Contract deliberately excludes editor metadata,
// localization, graphics settings, and nonpersistent source file details.
// Implements the compiled-project wire v1 projection and canonical hashing.
// The optional revisions are the pinned, exact physical source identities from
// native admission. Shape-only compiler probes may omit them; runnable
// artifact preparation must supply them.
[[nodiscard]] std::string
compiled_project_save_contract(const jsoncons::json& compiled_project,
                               const jsoncons::json* source_revisions = nullptr);

} // namespace noveltea::cli
