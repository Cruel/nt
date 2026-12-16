#pragma once

#include <jsoncons/json.hpp>
#include <string_view>

namespace noveltea::cli {

// The export workflow diagnostics need only these three products of native
// message lowering. Retain them with the admitted compiled generation rather
// than rebuilding the lowered Project and all locale catalogs for Play.
struct NativeMessageWorkflowEvidence {
    jsoncons::json ids;
    jsoncons::json managed_lua_local_ids;
    jsoncons::json rml_workflow_fingerprints;
};

// A nonpublishable projection from one native-admitted, normalized Project.
// `ids` maps stable Message identities to package-local numeric identities;
// `sourceEntries` and `translatedEntries` are compiled catalog entries, not
// authoring records. Gameplay lowering consumes the same mapping.
struct NativeMessageProjection {
    jsoncons::json ids;
    jsoncons::json source_entries;
    jsoncons::json translated_entries;
    jsoncons::json compiled_texts;
    jsoncons::json source_text_paths = jsoncons::json::object();
    jsoncons::json lowered_project;
    jsoncons::json rewritten_sources;
    jsoncons::json rewritten_rml;
    // Exact package Message IDs used by each rewritten Lua source; a focused
    // source needs only its own realization table.
    jsoncons::json managed_lua_source_ids = jsoncons::json::object();
    // Lua-local identities participate in compiler lowering but not in the
    // raw authoring packageMessageIds() workflow projection.
    jsoncons::json managed_lua_local_ids = jsoncons::json::array();
    jsoncons::json rml_workflow_fingerprints = jsoncons::json::object();
};

[[nodiscard]] NativeMessageProjection lower_authoring_messages(const jsoncons::json& project,
                                                               bool focused = false);
[[nodiscard]] jsoncons::json lower_authoring_text(const jsoncons::json& project,
                                                  const NativeMessageProjection& messages,
                                                  const jsoncons::json& text,
                                                  std::string_view semantic_path);
[[nodiscard]] jsoncons::json lower_authoring_message_value(const jsoncons::json& project,
                                                           const NativeMessageProjection& messages,
                                                           const jsoncons::json& value);

} // namespace noveltea::cli
