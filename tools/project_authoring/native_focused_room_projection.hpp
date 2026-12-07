#pragma once

#include <nlohmann/json.hpp>
#include <functional>
#include <set>
#include <string>

namespace noveltea::cli {
struct NativeMessageProjection;

// Semantic projection only. A complete interactive Room also needs restricted
// Lua admission/query state, mounted Layouts, prepared animations and resources.
// None of those may be fabricated from the static initial-world executor.
struct FocusedRoomSemantics {
    nlohmann::json room;
    nlohmann::json world;
    nlohmann::json ui;
    // Ordered authored mounts, distinct from the standalone Layout document
    // catalog (which can also contain Stage LayoutSurface definitions).
    nlohmann::json layout_mounts;
    nlohmann::json explicit_lua_targets = nlohmann::json::array();
    std::set<std::string> animation_ids;
    std::set<std::string> condition_variable_ids;
};

[[nodiscard]] FocusedRoomSemantics lower_focused_room_semantics(const nlohmann::json& project,
                                                                const std::string& room_id,
                                                                const std::string& locale);
[[nodiscard]] nlohmann::json
lower_focused_room_layout_mounts(const nlohmann::json& mounts,
                                 const nlohmann::json& layout_documents,
                                 const std::set<std::string>& executable_rml_layouts);

// All source reads come from the revision-pinned private source tree.
// The selected compose source and admitted queries share the same scope.
struct FocusedRoomExecution {
    nlohmann::json admission;
    nlohmann::json query_state;
    nlohmann::json composition;
    std::set<std::string> executable_rml_layouts;
};
[[nodiscard]] FocusedRoomExecution lower_focused_room_execution(
    const nlohmann::json& project, const std::string& room_id,
    const FocusedRoomSemantics& semantics,
    const std::function<std::string(const std::string&)>& read_pinned_source,
    const nlohmann::json* localized_inline_sources = nullptr);

[[nodiscard]] nlohmann::json lower_focused_room_managed_lua(const nlohmann::json& project,
                                                            const NativeMessageProjection& messages,
                                                            const std::string& locale);

} // namespace noveltea::cli
