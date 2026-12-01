#pragma once

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_residency.hpp"
#include "noveltea/assets/asset_source.hpp"
#include "noveltea/jobs/inline_job_executor.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "script/lua/script_runtime_internal.hpp"
#include "noveltea/text/text_asset_loader.hpp"
#include "text/text_engine.hpp"
#include "ui/rmlui/runtime_ui.hpp"

#include <filesystem>
#include <limits>
#include <memory>

namespace noveltea::test {

class RuntimeUiLifecycleFixture final {
public:
    struct Config {
        bool mount_system_assets = true;
        const script::WallClock* wall_clock = nullptr;
    };

    RuntimeUiLifecycleFixture() : RuntimeUiLifecycleFixture(Config{}) {}

    explicit RuntimeUiLifecycleFixture(Config config)
        : m_project_assets(std::make_shared<assets::MemoryAssetSource>()), m_text_engine(m_assets),
          m_font_loader(m_assets, m_text_engine), m_wall_clock(config.wall_clock)
    {
        m_assets.mount("project", m_project_assets);
        if (config.mount_system_assets)
            mount_system_assets();
    }

    ~RuntimeUiLifecycleFixture() { shutdown(); }

    RuntimeUiLifecycleFixture(const RuntimeUiLifecycleFixture&) = delete;
    RuntimeUiLifecycleFixture& operator=(const RuntimeUiLifecycleFixture&) = delete;
    RuntimeUiLifecycleFixture(RuntimeUiLifecycleFixture&&) = delete;
    RuntimeUiLifecycleFixture& operator=(RuntimeUiLifecycleFixture&&) = delete;

    [[nodiscard]] bool configure_async_assets()
    {
        if (!m_async_assets_configured) {
            m_residency = std::make_shared<assets::AssetResidencyManager>(
                assets::ResidencyBudget{.source_bytes = 64 * 1024 * 1024,
                                        .prepared_cpu_bytes = 64 * 1024 * 1024,
                                        .gpu_bytes = 64 * 1024 * 1024,
                                        .audio_bytes = 64 * 1024 * 1024,
                                        .temporary_bytes = 64 * 1024 * 1024});
            if (!m_assets.configure_async_requests(m_executor, m_residency))
                return false;
            m_async_assets_configured = true;
        }
        return true;
    }

    [[nodiscard]] bool initialize()
    {
        if (!configure_async_assets())
            return false;
        if (!m_scripts.is_initialized()) {
            if (!m_scripts.initialize({&m_assets, m_wall_clock}))
                return false;
            if (m_system_assets_mounted &&
                !m_scripts.execute_asset("system:/scripts/bootstrap.lua"))
                return false;
        }
        m_assets.bind_font_loader(&m_font_loader);
        if (!m_runtime_ui.initialize(
                &m_assets, nullptr, &m_scripts, nullptr,
                [this](const StyledText& text, float raster_scale) {
                    return m_text_engine.layout_text(text, raster_scale);
                },
                true))
            return false;
        return m_executor.run_until_idle(64);
    }

    [[nodiscard]] bool initialize_scripts_only()
    {
        if (!m_scripts.is_initialized()) {
            if (!m_scripts.initialize({&m_assets, m_wall_clock}))
                return false;
            if (m_system_assets_mounted &&
                !m_scripts.execute_asset("system:/scripts/bootstrap.lua"))
                return false;
        }
        return true;
    }

    void shutdown()
    {
        m_runtime_ui.shutdown();
        m_scripts.shutdown();
        if (!m_executor_shutdown) {
            m_executor.begin_shutdown();
            (void)m_executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
            m_executor_shutdown = true;
        }
    }

    void mount_system_assets()
    {
        if (m_system_assets_mounted)
            return;
        m_assets.mount_directory(
            "system", std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/assets/system", false);
        m_system_assets_mounted = true;
    }

    [[nodiscard]] assets::MemoryAssetSource& project_assets() noexcept { return *m_project_assets; }
    [[nodiscard]] assets::AssetManager& assets() noexcept { return m_assets; }
    [[nodiscard]] bool run_asset_jobs_until_idle(std::size_t max_steps = 64)
    {
        return m_executor.run_until_idle(max_steps);
    }
    [[nodiscard]] script::ScriptRuntime& scripts() noexcept { return m_scripts; }
    [[nodiscard]] lua_State* lua_state() noexcept
    {
        return script::detail::ScriptRuntimeAccess::state(m_scripts);
    }
    [[nodiscard]] RuntimeUI& runtime_ui() noexcept { return m_runtime_ui; }

private:
    std::shared_ptr<assets::MemoryAssetSource> m_project_assets;
    jobs::InlineJobExecutor m_executor;
    std::shared_ptr<assets::AssetResidencyManager> m_residency;
    assets::AssetManager m_assets;
    text::TextEngine m_text_engine;
    text::TextFontAssetLoader m_font_loader;
    script::ScriptRuntime m_scripts;
    const script::WallClock* m_wall_clock = nullptr;
    RuntimeUI m_runtime_ui;
    bool m_system_assets_mounted = false;
    bool m_async_assets_configured = false;
    bool m_executor_shutdown = false;
};

} // namespace noveltea::test
