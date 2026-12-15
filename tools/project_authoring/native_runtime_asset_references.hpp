#pragma once
#include <nlohmann/json.hpp>
#include <set>
#include <string>

namespace noveltea::cli {
namespace runtime_asset_detail {
using Json = nlohmann::json;
inline void collect_runtime_asset_references(const Json& value, const std::string& path,
                                             std::set<std::string>& ids)
{
    if (value.is_array()) {
        for (std::size_t i = 0; i < value.size(); ++i)
            collect_runtime_asset_references(value[i], path + "/" + std::to_string(i), ids);
        return;
    }
    if (!value.is_object())
        return;
    const auto reference = value.find("$ref");
    if (reference != value.end() && reference->is_object() &&
        reference->value("collection", Json{}) == "assets" && reference->contains("id") &&
        reference->at("id").is_string())
        ids.insert(reference->at("id").get<std::string>());
    if (value.value("kind", Json{}) == "record" && value.value("collection", Json{}) == "assets" &&
        value.contains("id") && value.at("id").is_string())
        ids.insert(value.at("id").get<std::string>());
    for (auto it = value.begin(); it != value.end(); ++it) {
        const auto child_path = path + "/" + it.key();
        // Tests and editor views are tooling-only and never contribute Runtime
        // Package Asset reachability. The existing runtime compiler strips both.
        if ((path.empty() && (it.key() == "tests" || it.key() == "editor")) ||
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
        collect_runtime_asset_references(it.value(), child_path, ids);
    }
}

} // namespace runtime_asset_detail

// Runtime closure includes dynamically selected audio as well as typed authored edges.
[[nodiscard]] inline nlohmann::json native_runtime_asset_references(const nlohmann::json& project)
{
    std::set<std::string> ids;
    runtime_asset_detail::collect_runtime_asset_references(project, "", ids);
    if (project.contains("assets") && project.at("assets").is_object())
        for (const auto& [id, record] : project.at("assets").items())
            if (record.is_object() && record.contains("data") && record.at("data").is_object() &&
                record.at("data").value("kind", std::string{}) == "audio")
                ids.insert(id);
    return ids;
}
} // namespace noveltea::cli
