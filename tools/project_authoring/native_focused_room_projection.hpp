#pragma once

#include <nlohmann/json.hpp>
#include <set>
#include <string>

namespace noveltea::cli {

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

} // namespace noveltea::cli
