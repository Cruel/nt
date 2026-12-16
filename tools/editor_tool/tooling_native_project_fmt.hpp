#pragma once

#include <jsoncons/json.hpp>

#include <filesystem>

namespace noveltea::authoring {
class ProjectSession;
}

// Certification-only, conservative sparse-default compaction through the
// native YAML transaction owner. Never rewrites annotated or unknown fields.
jsoncons::json native_project_strip_defaults(const jsoncons::json& request,
                                             noveltea::authoring::ProjectSession& session,
                                             const std::filesystem::path& root);
jsoncons::json native_project_format(const jsoncons::json& request,
                                     noveltea::authoring::ProjectSession& session,
                                     const std::filesystem::path& root);
