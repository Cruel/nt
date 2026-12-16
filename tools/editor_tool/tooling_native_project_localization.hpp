#pragma once

#include "../project_authoring/localization_semantics.hpp"

#include <jsoncons/json.hpp>

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::authoring {
class ProjectSession;
}

struct WorkingFontLocalizationCache {
    struct RecordProjection {
        std::string identity;
        std::map<std::string, jsoncons::json> messages;
        std::map<std::string, std::set<std::string>> usages;
        jsoncons::json usage_formats = jsoncons::json::object();
        std::vector<noveltea::authoring::NativeLocalizationTrackingSource> inline_sources;
    };
    std::string dependencies_hash;
    std::map<std::string, RecordProjection> records;
    std::map<std::string, RecordProjection> archetypes;

    void clear()
    {
        dependencies_hash.clear();
        records.clear();
        archetypes.clear();
    }
};

// Certification-only native workflow for named Message targets. Structured,
// free-form and ambiguous Message identity stays a separately certified source
// reconciliation responsibility.
jsoncons::json native_project_localization(const jsoncons::json& request,
                                           noveltea::authoring::ProjectSession& session,
                                           const std::filesystem::path& root);
jsoncons::json native_project_localization_view(const jsoncons::json& request,
                                                noveltea::authoring::ProjectSession& session,
                                                bool validated_preparation = false);
jsoncons::json native_working_localization_view(const jsoncons::json& project);
jsoncons::json
native_working_font_localization_view(const jsoncons::json& project,
                                      const std::map<std::string, std::string>* fragment_identities,
                                      WorkingFontLocalizationCache* cache);

// Pure authoring Message freshness contract shared by native localization
// editing and cold runtime export diagnostics.
std::string native_authoring_message_semantic_fingerprint(const jsoncons::json& message);
std::string native_authoring_rml_semantic_fingerprint(std::string_view text);
