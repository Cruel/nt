#pragma once

#include <nlohmann/json.hpp>
#include <string_view>

namespace noveltea::cli {

// The export workflow diagnostics need only these three products of native
// message lowering. Retain them with the admitted compiled generation rather
// than rebuilding the lowered Project and all locale catalogs for Play.
struct NativeMessageWorkflowEvidence {
    nlohmann::json ids;
    nlohmann::json managed_lua_local_ids;
    nlohmann::json rml_workflow_fingerprints;
};

// A nonpublishable projection from one native-admitted, normalized Project.
// `ids` maps stable Message identities to package-local numeric identities;
// `sourceEntries` and `translatedEntries` are compiled catalog entries, not
// authoring records. Gameplay lowering consumes the same mapping.
struct NativeMessageProjection {
    nlohmann::json ids;
    nlohmann::json source_entries;
    nlohmann::json translated_entries;
    nlohmann::json compiled_texts;
    nlohmann::json source_text_paths = nlohmann::json::object();
    nlohmann::json lowered_project;
    nlohmann::json rewritten_sources;
    nlohmann::json rewritten_rml;
    // Exact package Message IDs used by each rewritten Lua source; a focused
    // source needs only its own realization table.
    nlohmann::json managed_lua_source_ids = nlohmann::json::object();
    // Lua-local identities participate in compiler lowering but not in the
    // raw authoring packageMessageIds() workflow projection.
    nlohmann::json managed_lua_local_ids = nlohmann::json::array();
    nlohmann::json rml_workflow_fingerprints = nlohmann::json::object();
};

[[nodiscard]] NativeMessageProjection lower_authoring_messages(const nlohmann::json& project,
                                                               bool focused = false);
[[nodiscard]] nlohmann::json lower_authoring_text(const nlohmann::json& project,
                                                  const NativeMessageProjection& messages,
                                                  const nlohmann::json& text,
                                                  std::string_view semantic_path);
[[nodiscard]] nlohmann::json lower_authoring_message_value(const nlohmann::json& project,
                                                           const NativeMessageProjection& messages,
                                                           const nlohmann::json& value);

} // namespace noveltea::cli
