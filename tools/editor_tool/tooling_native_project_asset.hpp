#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <set>
#include <optional>
#include <string>

namespace noveltea::authoring {
class ProjectSession;
}

nlohmann::json native_project_disk_safety(const std::filesystem::path& root,
                                          bool agent_sync = false);
nlohmann::json native_project_workspace_preflight(const std::filesystem::path& root,
                                                  bool agent_sync = false,
                                                  bool include_export = false);

// Scoped read-only asset inventory: it deliberately does not admit unrelated
// Project record families, unlike mutation and full-Project validation.
nlohmann::json native_project_asset_audit(const std::filesystem::path& root);
// Native Asset import owns source checks, metadata projection and a single
// revision-checked YAML transaction. File installation is staged beforehand.
nlohmann::json native_project_asset_import(const nlohmann::json& request,
                                           noveltea::authoring::ProjectSession& session,
                                           const std::filesystem::path& root);
std::optional<std::string> native_project_asset_recover(const std::filesystem::path& root);

// One read-only physical inspection per admitted mask source revision. Cache
// entries are scoped to a resident Project and contain no source bytes.
using DropMaskInspectionCache = std::map<std::string, std::pair<std::string, nlohmann::json>>;
nlohmann::json native_project_drop_mask_diagnostics(
    const nlohmann::json& project, const std::filesystem::path& root,
    const std::map<std::string, std::string>& revisions, DropMaskInspectionCache* cache = nullptr,
    std::size_t* inspections = nullptr,
    const std::map<std::string, std::string>* overlays = nullptr,
    const std::set<std::string>* deletions = nullptr);
