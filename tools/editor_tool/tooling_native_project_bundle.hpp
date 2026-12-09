#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace noveltea::authoring {
class ProjectSession;
}

// Certification-only portable source bundle transport. It deliberately does
// not publish compiled runtime artifacts or include session-local dirty state.
nlohmann::json native_project_bundle(const nlohmann::json& request,
                                     noveltea::authoring::ProjectSession* session,
                                     const std::filesystem::path& root);

// Working admission supplies effective path membership and overlay bytes.
// Do not reopen a saved ProjectSession or treat a tombstone as a disk file.
nlohmann::json native_working_portable_sources(
    const nlohmann::json& project, const std::filesystem::path& root,
    const std::map<std::string, std::string>& revisions,
    const std::map<std::string, std::string>& overlays,
    const std::set<std::string>& deletions);


// A detached source read must match the admitted exact revision. Missing,
// escaped or changed bytes are not usable diagnostic evidence.
std::optional<std::string> native_read_pinned_working_source(
    const std::filesystem::path& root, const std::string& relative,
    const std::string& revision);
