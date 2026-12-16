#pragma once

#include <jsoncons/json.hpp>

#include <filesystem>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>

namespace noveltea::authoring {
class ProjectSession;
}

// Dry runs return the same Stage and Asset-binding edits that a commit would
// publish. The Editor can consume the plan without performing disk writes.
jsoncons::json native_project_gltf_stage_import(const jsoncons::json& request,
                                                noveltea::authoring::ProjectSession& session,
                                                const std::filesystem::path& root);

// Plan against an admitted working record, without writing any Project files.
jsoncons::json native_project_plan_gltf_stage_import(const jsoncons::json& request,
                                                     const jsoncons::json& record,
                                                     const jsoncons::json& resolution,
                                                     const std::filesystem::path& root);

// Physical Model metadata is host-owned and does not enter the runtime wire.
jsoncons::json native_project_model_inspection(const std::filesystem::path& root,
                                               const jsoncons::json& record);

// Copy an inspected embedded image into a main-owned private temporary file.
jsoncons::json native_project_extract_model_texture(const std::filesystem::path& root,
                                                    const jsoncons::json& record,
                                                    std::string_view revision, std::size_t material,
                                                    const std::filesystem::path& output);

using ModelInspectionCache = std::map<std::string, std::pair<jsoncons::json, jsoncons::json>>;
jsoncons::json
native_project_model_diagnostics(const jsoncons::json& project, const std::filesystem::path& root,
                                 const std::map<std::string, std::string>& revisions,
                                 ModelInspectionCache& cache,
                                 const std::map<std::string, std::string>* overlays = nullptr,
                                 const std::set<std::string>* deletions = nullptr);
