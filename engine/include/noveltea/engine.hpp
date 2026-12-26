#pragma once
#ifndef NOVELTEA_ENGINE_HPP
#define NOVELTEA_ENGINE_HPP

#include "noveltea/assets/asset_residency.hpp"
#include "noveltea/surface.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace noveltea {

struct PlatformConfig;
class EngineTooling;

namespace assets {
class ZipAssetSource;
}

namespace core {
class TypedSaveSlotStore;
class PlayerProfileStorage;
} // namespace core

struct EngineConfig {
    std::filesystem::path system_asset_root;
    std::filesystem::path project_asset_root;
    std::filesystem::path cache_asset_root;
    std::string compiled_project;
    std::shared_ptr<assets::ZipAssetSource> runtime_package_source;
    std::optional<assets::ResolvedAssetMemoryPolicy> asset_memory_policy;
    bool load_title_screen = true;
    bool enable_audio = true;
    core::TypedSaveSlotStore* save_slot_store = nullptr;
    // Optional player-owned persistence root; editor/tooling hosts retain their
    // isolated save store when no profile storage is supplied.
    core::PlayerProfileStorage* profile_storage = nullptr;
};

class Engine final {
public:
    Engine();
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    bool initialize(const PlatformConfig& config, const EngineConfig& engine_config = {});
    int run();
    bool tick();
    void resize(const HostSurfaceMetrics& surface);
    const PresentationMetrics& presentation() const;
    IntegerSize backbuffer_size() const;
    void shutdown();
    void request_stop();
    bool is_running() const;

private:
    friend class EngineTooling;
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace noveltea

#endif // NOVELTEA_ENGINE_HPP
