#pragma once
#ifndef NOVELTEA_PLATFORM_HPP
#define NOVELTEA_PLATFORM_HPP

#include <cstdint>
#include <memory>

#include "noveltea/surface.hpp"

namespace noveltea {

struct PlatformState;

struct PlatformConfig {
    const char* title = "NovelTea";
    int width = 1280;
    int height = 720;
    bool resizable = true;
    bool vsync = true;
    bool windowless = false;
};

enum class NativeWindowHandleType : std::uint8_t {
    Default,
    Wayland,
};

struct NativeWindowHandles {
    void* display = nullptr;
    void* window = nullptr;
    NativeWindowHandleType type = NativeWindowHandleType::Default;
};

class Platform {
public:
    Platform();
    ~Platform();

    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;

    bool initialize(const PlatformConfig& config);
    void poll_events();
    void request_quit();
    // Relative mouse input hides the cursor and keeps it inside the window.
    [[nodiscard]] bool supports_relative_pointer() const;
    [[nodiscard]] bool has_input_focus() const;
    bool set_relative_pointer(bool enabled);
    void shutdown();

    const HostSurfaceMetrics& surface() const { return m_surface; }
    int host_logical_width() const { return m_surface.logical_size.width; }
    int host_logical_height() const { return m_surface.logical_size.height; }
    int host_framebuffer_width() const { return m_surface.framebuffer_size.width; }
    int host_framebuffer_height() const { return m_surface.framebuffer_size.height; }
    float host_logical_to_framebuffer_scale_x() const
    {
        return m_surface.logical_to_framebuffer_scale.x;
    }
    float host_logical_to_framebuffer_scale_y() const
    {
        return m_surface.logical_to_framebuffer_scale.y;
    }
    void* native_window() const;
    const void* native_events() const;
    NativeWindowHandles native_window_handles() const;
    bool should_quit() const { return m_quit; }
    float delta_time() const { return m_delta_time; }
    void set_surface_metrics(HostSurfaceMetrics surface);
    void refresh_surface_metrics();

private:
    std::unique_ptr<PlatformState> m_state;
    HostSurfaceMetrics m_surface;
    bool m_quit = false;
    float m_delta_time = 0.0f;
    uint64_t m_last_tick = 0;
};

} // namespace noveltea

#endif // NOVELTEA_PLATFORM_HPP
