#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <set>
#include <string>

namespace noveltea::authoring {
class ProjectSession;
}

// Dry runs return the same Stage and Asset-binding edits that a commit would
// publish. The Editor can consume the plan without performing disk writes.
nlohmann::json native_project_gltf_stage_import(const nlohmann::json& request,
                                                noveltea::authoring::ProjectSession& session,
                                                const std::filesystem::path& root);

// Physical Model metadata is host-owned and does not enter the runtime wire.
nlohmann::json native_project_model_inspection(const std::filesystem::path& root,
                                               const nlohmann::json& record);

using ModelInspectionCache = std::map<std::string, std::pair<nlohmann::json, nlohmann::json>>;
nlohmann::json
native_project_model_diagnostics(const nlohmann::json& project, const std::filesystem::path& root,
                                 const std::map<std::string, std::string>& revisions,
                                 ModelInspectionCache& cache,
                                 const std::map<std::string, std::string>* overlays = nullptr,
                                 const std::set<std::string>* deletions = nullptr);
