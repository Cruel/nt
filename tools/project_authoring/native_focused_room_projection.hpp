#pragma once

#include <jsoncons/json.hpp>
#include <functional>
#include <set>
#include <string>

namespace noveltea::cli {
struct NativeMessageProjection;

// Semantic projection only. A complete interactive Room also needs restricted
// Lua admission/query state, mounted Layouts, prepared animations and resources.
// None of those may be fabricated from the static initial-world executor.
struct FocusedRoomSemantics {
    jsoncons::json room;
    jsoncons::json world;
    jsoncons::json ui;
    // Ordered authored mounts, distinct from the standalone Layout document
    // catalog (which can also contain Stage LayoutSurface definitions).
    jsoncons::json layout_mounts;
    jsoncons::json explicit_lua_targets = jsoncons::json::array();
    std::set<std::string> animation_ids;
    std::set<std::string> condition_variable_ids;
};

[[nodiscard]] FocusedRoomSemantics lower_focused_room_semantics(const jsoncons::json& project,
                                                                const std::string& room_id,
                                                                const std::string& locale);
[[nodiscard]] jsoncons::json
lower_focused_room_layout_mounts(const jsoncons::json& mounts,
                                 const jsoncons::json& layout_documents,
                                 const std::set<std::string>& executable_rml_layouts);

// All source reads come from the revision-pinned private source tree.
// The selected compose source and admitted queries share the same scope.
struct FocusedRoomExecution {
    jsoncons::json admission;
    jsoncons::json query_state;
    jsoncons::json composition;
    std::set<std::string> executable_rml_layouts;
};
[[nodiscard]] FocusedRoomExecution lower_focused_room_execution(
    const jsoncons::json& project, const std::string& room_id,
    const FocusedRoomSemantics& semantics,
    const std::function<std::string(const std::string&)>& read_pinned_source,
    const jsoncons::json* localized_inline_sources = nullptr);

[[nodiscard]] jsoncons::json lower_focused_room_managed_lua(const jsoncons::json& project,
                                                            const NativeMessageProjection& messages,
                                                            const std::string& locale);

} // namespace noveltea::cli
