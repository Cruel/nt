#pragma once

#include <noveltea/core/json_access.hpp>

#include <string>

namespace noveltea::cli {

// One profile projection for saved platform preflight, staging, and editor readiness.
template<typename Json>
[[nodiscard]] Json platform_runtime_profile(Json runtime, const Json& platform,
                                            bool include_unused_assets = false,
                                            bool include_shader_sources = false)
{
    const auto target = core::json_access::value_or(platform, "target", std::string{});
    runtime["shaderVariants"] =
        Json(typename Json::array{target == "web" || target == "android" ? "essl-300"
                                  : target == "macos"                    ? "metal"
                                                                         : "glsl-330"});
    runtime["localization"] = platform.at("localization");
    runtime["excludeUnusedAssets"] =
        include_unused_assets ? false
                              : core::json_access::value_or(platform, "excludeUnusedAssets", true);
    runtime["includeShaderSources"] =
        include_shader_sources ||
        core::json_access::value_or(platform, "includeShaderSources", false);
    runtime["stripShaderSources"] = !runtime.at("includeShaderSources").template as<bool>();
    if (platform.contains("video") && platform.at("video").is_object())
        runtime["video"] = platform.at("video");
    else
        runtime.erase("video");
    return runtime;
}

struct NativeMessageWorkflowEvidence;
// Assemble an artifact from exactly one native-admitted Project and its freshly
// compiled wire. No filesystem reads, shader compilation or cache publication
// occur at this boundary; physical preparation is owned by the next stage.
// Failure returns diagnostics without a partially usable artifact.
[[nodiscard]] jsoncons::json prepare_native_runtime_artifact(
    const jsoncons::json& project, const jsoncons::json& compiled_project,
    const jsoncons::json& referenced_asset_ids, const jsoncons::json& profile,
    const jsoncons::json& effective_materials, const std::string& project_root = {},
    const jsoncons::json& recovery = nullptr, const std::string& retained_identity = {},
    const std::string& preview_locale = {},
    const NativeMessageWorkflowEvidence* message_workflow = nullptr);

} // namespace noveltea::cli
