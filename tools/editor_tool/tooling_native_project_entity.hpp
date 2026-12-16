#pragma once

#include <jsoncons/json.hpp>

#include <filesystem>

namespace noveltea::authoring {
class ProjectSession;
}

// Native disk-authoritative entity transaction seam. Never called by the
// production CLI until the #474 coordinated cutover.
jsoncons::json native_project_entity(const jsoncons::json& request,
                                     noveltea::authoring::ProjectSession& session,
                                     const std::filesystem::path& root);
jsoncons::json native_project_entity_usages(const jsoncons::json& request,
                                            noveltea::authoring::ProjectSession& session,
                                            const std::filesystem::path& root,
                                            bool already_validated = false);
