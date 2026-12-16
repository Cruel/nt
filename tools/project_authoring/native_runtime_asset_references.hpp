#pragma once
#include "noveltea/core/json_access.hpp"
#include <set>
#include <string>

namespace noveltea::cli {
namespace runtime_asset_detail {
using Json = jsoncons::json;
namespace json_access = core::json_access;
inline void collect_runtime_asset_references(const Json& value, const std::string& path,
                                             std::set<std::string>& ids)
{
    if (value.is_array()) {
        std::size_t i = 0;
        for (const auto& child : value.array_range())
            collect_runtime_asset_references(child, path + "/" + std::to_string(i++), ids);
        return;
    }
    if (!value.is_object())
        return;
    const auto* reference = json_access::member(value, "$ref");
    if (reference && json_access::member_as<std::string_view>(*reference, "collection") == "assets")
        if (const auto id = json_access::member_as<std::string>(*reference, "id"))
            ids.insert(*id);
    if (json_access::member_as<std::string_view>(value, "kind") == "record" &&
        json_access::member_as<std::string_view>(value, "collection") == "assets")
        if (const auto id = json_access::member_as<std::string>(value, "id"))
            ids.insert(*id);
    for (const auto& entry : value.object_range()) {
        const auto child_path = path + "/" + entry.key();
        // Tests and editor views are tooling-only and never contribute Runtime
        // Package Asset reachability. The existing runtime compiler strips both.
        if ((path.empty() && (entry.key() == "tests" || entry.key() == "editor")) ||
            child_path.starts_with("/tests/") || child_path.starts_with("/editor/"))
            continue;
        // App icon and launch art are platform-assembly inputs, not gameplay
        // Runtime Package dependencies. The existing platform stager reads
        // them independently, so including them here changes .ntpkg contents.
        if (child_path == "/settings/app/icon" || child_path == "/settings/app/launchImage")
            continue;
        // Localization-owned Assets are resolved by the separate export locale closure.
        if (child_path.starts_with("/localization/assets/") ||
            (child_path.starts_with("/localization/locales/") &&
             child_path.find("/fontStack") != std::string::npos))
            continue;
        collect_runtime_asset_references(entry.value(), child_path, ids);
    }
}

} // namespace runtime_asset_detail

// Runtime closure includes dynamically selected audio as well as typed authored edges.
[[nodiscard]] inline jsoncons::json native_runtime_asset_references(const jsoncons::json& project)
{
    std::set<std::string> ids;
    runtime_asset_detail::collect_runtime_asset_references(project, "", ids);
    if (const auto* assets = core::json_access::member(project, "assets");
        assets && assets->is_object())
        for (const auto& entry : assets->object_range())
            if (const auto* data = core::json_access::member(entry.value(), "data");
                data && core::json_access::member_as<std::string_view>(*data, "kind") == "audio")
                ids.insert(entry.key());
    jsoncons::json result = jsoncons::json::array();
    for (const auto& id : ids)
        result.push_back(id);
    return result;
}
} // namespace noveltea::cli
