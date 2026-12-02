#include "noveltea/renderer.hpp"

#include "bgfx_renderer_internal.hpp"
#include "render/bgfx/render_host.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/bgfx_shader_program_cache.hpp"
#include "render/bgfx/bgfx_typed_asset_loader.hpp"
#include "render/bgfx/native_video_texture.hpp"
#include "render/bgfx/web_video_texture.hpp"

#include <SDL3/SDL.h>
#if defined(NOVELTEA_PLATFORM_ANDROID)
#include <android/native_window.h>
#endif

#include <bgfx/bgfx.h>
#if defined(__EMSCRIPTEN__) && NOVELTEA_ENABLE_DEVTOOLS
#include <GLES2/gl2.h>
#endif

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>

namespace noveltea {

using namespace bgfx_backend;

static void make_ortho(float* out, float width, float height)
{
    std::memset(out, 0, sizeof(float) * 16);
    out[0] = 2.0f / width;
    out[5] = -2.0f / height;
    out[10] = 1.0f;
    out[12] = -1.0f;
    out[13] = 1.0f;
    out[15] = 1.0f;
}

namespace {

#if defined(NOVELTEA_PLATFORM_WEB)
[[nodiscard]] int align_backbuffer_dimension(int value)
{
    constexpr int alignment = 64;
    return ((std::max(value, 1) + alignment - 1) / alignment) * alignment;
}
#endif

[[nodiscard]] IntegerSize resolve_backbuffer_size(IntegerSize current, IntegerSize required)
{
#if defined(NOVELTEA_PLATFORM_WEB)
    auto grow_dimension = [](int current_value, int required_value) {
        if (current_value >= required_value)
            return current_value;
        if (current_value <= 0)
            return align_backbuffer_dimension(required_value);
        const int headroom = std::max(64, current_value / 4);
        return align_backbuffer_dimension(std::max(required_value, current_value + headroom));
    };
    return {grow_dimension(current.width, required.width),
            grow_dimension(current.height, required.height)};
#else
    return {std::max(required.width, 1), std::max(required.height, 1)};
#endif
}

} // namespace

#if NOVELTEA_ENABLE_DEVTOOLS
namespace {
RendererDeviceDiagnostics capture_device_diagnostics()
{
    RendererDeviceDiagnostics result;
    const auto capture = [&](auto get_string) {
        if (const auto* vendor = get_string(0x1f00))
            result.vendor = reinterpret_cast<const char*>(vendor);
        if (const auto* device = get_string(0x1f01))
            result.device = reinterpret_cast<const char*>(device);
    };
    const auto renderer = bgfx::getRendererType();
    if (renderer == bgfx::RendererType::OpenGL || renderer == bgfx::RendererType::OpenGLES) {
#if defined(__EMSCRIPTEN__)
        capture(glGetString);
#else
        // Query only bgfx's current context; never create a second context to infer its device.
#if defined(_WIN32)
        const std::array libraries{"opengl32.dll"};
        constexpr const char* current_name = "wglGetCurrentContext";
#elif defined(__ANDROID__)
        const std::array libraries{"libEGL.so"};
        constexpr const char* current_name = "eglGetCurrentContext";
#else
        const std::array libraries{"libEGL.so.1", "libGL.so.1"};
        constexpr const char* current_name = "eglGetCurrentContext";
#endif
        for (const auto* name : libraries) {
            auto* library = SDL_LoadObject(name);
            if (!library)
                continue;
            using Current = void* (*)();
            using GetString = const unsigned char* (*)(unsigned);
            using GetProc = SDL_FunctionPointer (*)(const char*);
            auto current = reinterpret_cast<Current>(SDL_LoadFunction(library, current_name));
            if (!current)
                current =
                    reinterpret_cast<Current>(SDL_LoadFunction(library, "glXGetCurrentContext"));
            if (current && current()) {
                auto get_string =
                    reinterpret_cast<GetString>(SDL_LoadFunction(library, "glGetString"));
                if (!get_string) {
                    auto get_proc =
                        reinterpret_cast<GetProc>(SDL_LoadFunction(library, "eglGetProcAddress"));
                    if (get_proc)
                        get_string = reinterpret_cast<GetString>(get_proc("glGetString"));
                }
                if (get_string)
                    capture(get_string);
            }
            SDL_UnloadObject(library);
            if (!result.device.empty())
                break;
        }
#endif
    }
    result.acceleration = renderer_acceleration(result.vendor, result.device);
    if (result.device.empty()) {
        const auto* caps = bgfx::getCaps();
        char identity[64];
        std::snprintf(identity, sizeof(identity), "PCI vendor 0x%04x / device 0x%04x",
                      caps->vendorId, caps->deviceId);
        result.device = identity;
    }
    return result;
}
} // namespace
#endif

// ---------------------------------------------------------------------------
// Renderer implementation
// ---------------------------------------------------------------------------

Renderer::Renderer() : m_render_host(std::make_unique<RenderHost>()) {}
Renderer::~Renderer() { shutdown(); }

void Renderer::set_shader_material_project(const ShaderMaterialProject* project)
{
    m_shader_materials = project;
    if (m_render_host->typed_asset_loader) {
        m_render_host->typed_asset_loader->set_shader_material_project(project);
    }
}

void Renderer::set_asset_lease_lookup_scope(assets::AssetLeaseLookupScope scope) noexcept
{
    m_asset_lease_lookup_scope = scope;
    if (m_render_host->material_binder)
        m_render_host->material_binder->set_asset_lookup_scope(scope);
}

void Renderer::set_shader_standard_inputs(const ShaderStandardInputs& inputs)
{
    m_shader_standard_inputs = inputs;
}

bool Renderer::initialize(const RendererConfig& config)
{
    if (m_initialized)
        return true;
    const PresentationMetrics presentation = config.presentation;
    const HostSurfaceMetrics host = sanitize_host_surface_metrics(presentation.host);
    const IntegerSize backbuffer_size = resolve_backbuffer_size({}, host.framebuffer_size);
    if (!m_render_host->initialize(config, backbuffer_size))
        return false;
    const auto* caps = bgfx::getCaps();
    if (!caps || caps->limits.maxViews < render_view_capacity) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[renderer] bgfx requires at least %u views (available: %u)",
                     unsigned(render_view_capacity), caps ? unsigned(caps->limits.maxViews) : 0u);
        m_render_host->shutdown();
        return false;
    }
    SDL_Log("[renderer] bgfx core initialized: %s", renderer_name());

    m_presentation = presentation;
    m_backbuffer_size = backbuffer_size;
    m_bar_color_rgba = config.bar_color_rgba;
    m_vsync = config.vsync;
    m_assets = config.assets;
    m_initialized = true;
#if NOVELTEA_ENABLE_DEVTOOLS
    m_device_diagnostics = capture_device_diagnostics();
#endif

    bgfx::setDebug(BGFX_DEBUG_TEXT);
    bgfx::setViewClear(ViewPresentationClear, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, m_bar_color_rgba,
                       1.0f, 0);

    create_2d();
    SDL_Log("[renderer] 2d resources initialized");
    if (!prepare_ordinary_world_surface()) {
        std::fprintf(stderr, "[renderer] failed to create ordinary world color target\n");
        shutdown();
        return false;
    }
    SDL_Log("[renderer] ordinary world surface initialized");
    create_text();
    SDL_Log("[renderer] text resources initialized");

    SDL_Log("[renderer] bgfx initialized: %s %s", renderer_name(),
            format_presentation_metrics(m_presentation).c_str());
    return true;
}

void Renderer::begin_frame()
{
    m_render_host->begin_frame();
    m_render_host->begin_screenshot(m_presentation.ui_raster.size);
    const auto& host = m_presentation.host;
    const auto& viewport = m_presentation.viewport.host_framebuffer_rect;
    const bool capture_frame = screenshot_capture_frame_active();
    const auto capture_extent = m_render_host->screenshot_scene_extent();
    const auto fb_x = static_cast<uint16_t>(capture_frame ? 0 : viewport.x);
    const auto fb_y = static_cast<uint16_t>(capture_frame ? 0 : viewport.y);
    const auto fb_w = static_cast<uint16_t>(capture_frame ? capture_extent.width : viewport.width);
    const auto fb_h =
        static_cast<uint16_t>(capture_frame ? capture_extent.height : viewport.height);
    const auto clear_w =
        static_cast<uint16_t>(capture_frame ? capture_extent.width : host.framebuffer_size.width);
    const auto clear_h =
        static_cast<uint16_t>(capture_frame ? capture_extent.height : host.framebuffer_size.height);
    const std::optional<RenderSurface> final_surface =
        capture_frame ? std::optional{m_render_host->screenshot_scene_surface()} : std::nullopt;

    if (!bind_surface_target(ViewPresentationClear, final_surface))
        return;
    bgfx::setViewClear(ViewPresentationClear, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, m_bar_color_rgba,
                       1.0f, 0);
    bgfx::setViewRect(ViewPresentationClear, 0, 0, clear_w, clear_h);
    touch_spatial_view(ViewPresentationClear);

    bgfx::setViewClear(ViewWorldSourceBackground, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x20242cff,
                       1.0f, 0);
    bgfx::setViewClear(ViewWorldSourceSceneComposite, BGFX_CLEAR_NONE);
    bgfx::setViewClear(ViewWorldTargetSceneComposite, BGFX_CLEAR_NONE);
    if (!prepare_ordinary_world_surface() ||
        !declare_surface_producer(m_world_color_target, ViewWorldTargetBackground,
                                  ViewWorldTargetContent) ||
        !configure_ordinary_world_surface())
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[renderer] ordinary world color target is unavailable");
    for (const auto view :
         {ViewWorldSourceBackground, ViewWorldSourceContent, ViewWorldSourceSceneComposite,
          ViewWorldTargetSceneComposite, ViewWorldNativeOverlay, ViewWorldTransitionSourceComposite,
          ViewWorldTransitionTargetComposite, ViewGameTransition, ViewWorldPostprocessComposite,
          ViewGameUiUnderlay, ViewFullGamePostprocessComposite})
        bgfx::setViewRect(view, fb_x, fb_y, fb_w, fb_h);
    for (const auto view :
         {ViewWorldSourceBackground, ViewWorldSourceContent, ViewWorldTargetBackground,
          ViewWorldTargetContent, ViewWorldSourceSceneComposite, ViewWorldTargetSceneComposite,
          ViewWorldNativeOverlay, ViewWorldTransitionSourceComposite,
          ViewWorldTransitionTargetComposite, ViewGameTransition, ViewWorldPostprocessComposite,
          ViewGameUiUnderlay, ViewFullGamePostprocessComposite})
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
    for (const auto view :
         {ViewWorldSourceBackground, ViewWorldSourceContent, ViewWorldSourceSceneComposite,
          ViewWorldTargetSceneComposite, ViewWorldNativeOverlay, ViewWorldTransitionSourceComposite,
          ViewWorldTransitionTargetComposite, ViewGameTransition, ViewWorldPostprocessComposite,
          ViewGameUiUnderlay, ViewActiveText, ViewFullGamePostprocessComposite})
        if (!bind_surface_target(view, final_surface))
            return;
    if (!bind_surface_target(ViewPostprocessSceneClear, std::nullopt))
        return;
    bgfx::setViewClear(ViewPostprocessSceneClear, BGFX_CLEAR_NONE);

    bgfx::setViewRect(ViewTextLab, fb_x, fb_y, fb_w, fb_h);
    bgfx::setViewRect(ViewActiveText, fb_x, fb_y, fb_w, fb_h);
    bgfx::setViewRect(ViewDebugUI, 0, 0, static_cast<uint16_t>(host.framebuffer_size.width),
                      static_cast<uint16_t>(host.framebuffer_size.height));

    float ortho[16];
    make_ortho(ortho, static_cast<float>(m_presentation.reference.size.width),
               static_cast<float>(m_presentation.reference.size.height));
    for (const auto view :
         {ViewWorldSourceBackground, ViewWorldSourceContent, ViewWorldTargetBackground,
          ViewWorldTargetContent, ViewWorldSourceSceneComposite, ViewWorldTargetSceneComposite,
          ViewWorldNativeOverlay, ViewWorldTransitionSourceComposite,
          ViewWorldTransitionTargetComposite, ViewGameTransition, ViewWorldPostprocessComposite,
          ViewGameUiUnderlay, ViewFullGamePostprocessComposite})
        bgfx::setViewTransform(view, nullptr, ortho);
    bgfx::setViewTransform(ViewPostprocessSceneClear, nullptr, ortho);
    bgfx::setViewTransform(ViewTextLab, nullptr, ortho);
    bgfx::setViewTransform(ViewActiveText, nullptr, ortho);

    bgfx::setDebug(BGFX_DEBUG_TEXT);
    bgfx::dbgTextClear();

    // Reset scissor stack at the start of each frame.
    m_scissor_stack.clear();
}

void Renderer::record_spatial_view(std::uint16_t view) noexcept
{
    m_render_host->record_view(view);
}

SpatialRenderCounters Renderer::spatial_render_counters() const noexcept
{
    return m_render_host->spatial_render_counters();
}

void Renderer::touch_spatial_view(std::uint16_t view)
{
    record_spatial_view(view);
    m_render_host->pass(view).touch();
}

void Renderer::push_scissor(int16_t x, int16_t y, uint16_t w, uint16_t h)
{
    m_scissor_stack.push_back({x, y, w, h, true});
}

void Renderer::pop_scissor()
{
    if (!m_scissor_stack.empty()) {
        m_scissor_stack.pop_back();
    }
}

Renderer::ScissorRect Renderer::current_scissor() const
{
    return m_scissor_stack.empty() ? ScissorRect{} : m_scissor_stack.back();
}

void Renderer::end_frame()
{
    m_render_host->frame();
    renew_direct_canvas_reservation();
    m_render_host->reset_frame_producers();
    m_stage_producer_count = 0;
    m_stage_surface_submissions.clear();
    std::erase_if(m_initialized_stage_surfaces,
                  [this](RenderSurface surface) { return !m_render_host->live(surface); });
    m_layout_surface_submissions.clear();
    m_render_host->retire_idle_layout_surface_scratch();
    std::erase_if(m_initialized_layout_surfaces,
                  [this](RenderSurface surface) { return !m_render_host->live(surface); });
    reset_native_video_upload_views();
    advance_web_video_render_epoch();
}

void Renderer::set_vsync(bool enabled)
{
    if (m_vsync == enabled)
        return;
    m_vsync = enabled;
    if (!m_initialized)
        return;

    m_render_host->reset(m_vsync, m_backbuffer_size);
}

bool Renderer::request_screenshot_capture(RendererScreenshotRequest request)
{
    return m_render_host->request_screenshot_capture(request);
}
bool Renderer::game_viewport_capture_pending() const noexcept
{
    return m_render_host->game_viewport_capture_pending();
}
bool Renderer::screenshot_capture_frame_active() const noexcept
{
    return m_render_host->screenshot_capture_frame_active();
}
std::uint16_t Renderer::screenshot_output_framebuffer() const noexcept
{
    return m_render_host->screenshot_output_framebuffer();
}
std::optional<RendererScreenshotCapture> Renderer::take_screenshot_capture()
{
    return m_render_host->take_screenshot_capture();
}
std::uint32_t Renderer::last_submitted_bgfx_frame() const noexcept
{
    return m_render_host->last_submitted_bgfx_frame();
}

void Renderer::resize(const PresentationMetrics& presentation)
{
    if (!m_initialized)
        return;

    m_presentation = presentation;
    destroy_world_transition_surfaces();
    destroy_postprocess_surface();
    const HostSurfaceMetrics& host = m_presentation.host;
    const IntegerSize next_backbuffer_size =
        resolve_backbuffer_size(m_backbuffer_size, host.framebuffer_size);
    if (next_backbuffer_size != m_backbuffer_size) {
        m_render_host->reset(m_vsync, next_backbuffer_size);
        m_backbuffer_size = next_backbuffer_size;
    }
    bgfx::setViewRect(ViewPresentationClear, 0, 0,
                      static_cast<uint16_t>(host.framebuffer_size.width),
                      static_cast<uint16_t>(host.framebuffer_size.height));
    if (!prepare_ordinary_world_surface())
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[renderer] failed to resize ordinary world color target");
    SDL_Log("[renderer] resized %s backbuffer=%dx%d",
            format_presentation_metrics(m_presentation).c_str(), m_backbuffer_size.width,
            m_backbuffer_size.height);
    resize_text();
}

#if defined(NOVELTEA_PLATFORM_ANDROID)
bool Renderer::matches_android_surface(void* native_window) const noexcept
{
    return m_render_host->matches_android_surface(native_window);
}

bool Renderer::rebind_android_surface(void* native_window)
{
    const bool rebound =
        m_render_host->rebind_android_surface(native_window, m_vsync, m_backbuffer_size);
    renew_direct_canvas_reservation();
    return rebound;
}

#endif

void Renderer::shutdown()
{
    m_direct_canvas_next_budget = 0;
    m_render_host->direct_canvas.reset();
    m_stage_producer_count = 0;
    m_stage_surface_submissions.clear();
    m_initialized_stage_surfaces.clear();
    m_layout_surface_submissions.clear();
    m_initialized_layout_surfaces.clear();
    m_surface_lifetime.reset();
    if (m_initialized) {
        destroy_text();
        destroy_world_transition_surfaces();
        destroy_postprocess_surface();
        destroy_ordinary_world_surface();
        destroy_2d();
        drain_web_video_textures_on_owner();
        m_render_host->shutdown();
        m_backbuffer_size = {};
        m_initialized = false;
        m_device_diagnostics = {};
        std::printf("[renderer] bgfx shutdown\n");
    }
}

const char* Renderer::renderer_name() const
{
    if (!m_initialized)
        return "uninitialized";
    return bgfx::getRendererName(bgfx::getRendererType());
}

const char* Renderer::active_shader_variant() const
{
    return m_render_host->shader_program_cache
               ? m_render_host->shader_program_cache->active_variant()
               : "";
}

void Renderer::debug_printf(uint16_t x, uint16_t y, uint8_t color, const char* fmt, ...)
{
    if (!m_initialized)
        return;
    char buf[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    bgfx::dbgTextPrintf(x, y, color, "%s", buf);
}

} // namespace noveltea
