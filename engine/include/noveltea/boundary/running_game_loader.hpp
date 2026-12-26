#pragma once
#ifndef NOVELTEA_BOUNDARY_RUNNING_GAME_LOADER_HPP
#define NOVELTEA_BOUNDARY_RUNNING_GAME_LOADER_HPP

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/compiled_package.hpp"
#include "noveltea/runtime/running_game.hpp"

#include <set>
#include <string>
#include <string_view>

namespace noveltea::runtime {

class ScriptRuntimePort;

struct RunningGameLoadInput {
    core::LoadedCompiledPackage package;
    std::string runtime_locale;
    core::PersistableValue startup_context{core::PersistableValue::Object{}};
    std::set<std::string> compiled_features{};
};

struct ResolvedRunningGameSource {
    RunningGameLoadInput input;
    assets::AssetManager::NamespaceMounts project_mounts;
    bool replaces_project_namespace = false;
};

[[nodiscard]] core::Result<ResolvedRunningGameSource, core::Diagnostics>
resolve_running_game_source(assets::AssetManager& assets, std::string_view logical_path,
                            std::string runtime_locale = {},
                            const std::set<std::string>& compiled_features = {},
                            bool allow_deferred_videos = false);

[[nodiscard]] core::Result<ResolvedRunningGameSource, core::Diagnostics>
resolve_running_game_package_source(std::shared_ptr<assets::ZipAssetSource> package_source,
                                    std::string_view logical_path, std::string runtime_locale = {},
                                    const std::set<std::string>& compiled_features = {});

[[nodiscard]] core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>
load_running_game(RunningGameLoadInput input, ScriptCertificationPort& script_certifier,
                  ScriptInvocationPort& scripts, PresentationRuntimePort& presentation,
                  core::TypedSaveSlotStore& saves, RuntimeProfileContext profile = {});

[[nodiscard]] core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>
load_running_game(RunningGameLoadInput input, ScriptRuntimePort& scripts,
                  PresentationRuntimePort& presentation, core::TypedSaveSlotStore& saves,
                  RuntimeProfileContext profile = {});

} // namespace noveltea::runtime

#endif // NOVELTEA_BOUNDARY_RUNNING_GAME_LOADER_HPP
