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

enum class RelativePointerStatus : std::uint8_t {
    Released,
    Pending, // Web only: waits for a user gesture or the browser's answer.
    Active,
    Refused,
    Lost, // The browser ended it.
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
    // Relative mouse input hides the cursor and keeps it inside the window. Each request stands
    // alone: once refused, lost or released it never becomes active again.
    [[nodiscard]] bool supports_relative_pointer() const;
    [[nodiscard]] bool has_input_focus() const;
    void request_relative_pointer();
    void release_relative_pointer();
    [[nodiscard]] RelativePointerStatus relative_pointer_status() const;
    // True when the browser held the pointer at this event time, even if it has let go since.
    // Mouse positions from then are meaningless.
    [[nodiscard]] bool browser_locked_pointer_at(std::uint64_t event_time_ns) const;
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
