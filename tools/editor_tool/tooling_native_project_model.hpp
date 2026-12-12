#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <set>
#include <string>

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
