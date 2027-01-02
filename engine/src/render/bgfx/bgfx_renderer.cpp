#include "noveltea/renderer.hpp"

#include "bgfx_renderer_internal.hpp"
#include "bgfx_geometry_submission.hpp"
#include "bgfx_stage_surface_executor.hpp"
#include "bgfx_world_composition.hpp"
#include "render/bgfx/render_host.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/bgfx_shader_program_cache.hpp"
#include "render/bgfx/bgfx_typed_asset_loader.hpp"
#include "render/bgfx/native_video_texture.hpp"
#include "render/bgfx/web_video_texture.hpp"

#include <SDL3/SDL.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#if defined(NOVELTEA_PLATFORM_ANDROID)
#include <android/native_window.h>
#endif

#include <bgfx/bgfx.h>
#if defined(__APPLE__) && defined(NOVELTEA_PLATFORM_DESKTOP)
#include <objc/message.h>
#include <objc/runtime.h>
#endif
#if defined(__EMSCRIPTEN__) && NOVELTEA_ENABLE_DEVTOOLS
#include <GLES2/gl2.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>

namespace noveltea {

using namespace bgfx_backend;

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

namespace {
#if defined(__APPLE__) && defined(NOVELTEA_PLATFORM_DESKTOP)
RendererDeviceDiagnostics capture_metal_device()
{
    RendererDeviceDiagnostics result;
    // bgfx owns this MTLDevice; querying a new default device could report a
    // different adapter from the one that actually produced the pixels.
    const auto* internal = bgfx::getInternalData();
    if (!internal || !internal->context)
        return result;
    const auto device = reinterpret_cast<id>(internal->context);
    const auto name =
        reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(device, sel_registerName("name"));
    if (!name)
        return result;
    const auto utf8 = reinterpret_cast<const char* (*)(id, SEL)>(objc_msgSend)(
        name, sel_registerName("UTF8String"));
    if (!utf8 || !*utf8)
        return result;
    result.device = utf8;
    const auto* caps = bgfx::getCaps();
    if (caps->vendorId == 0x106b || result.device.starts_with("Apple"))
        result.vendor = "Apple";
    else {
        char vendor[32];
        std::snprintf(vendor, sizeof(vendor), "PCI vendor 0x%04x", caps->vendorId);
        result.vendor = vendor;
    }
    // MTLGPUFamily values from the platform SDK (NSInteger ABI). Metal
    // exposes capabilities, not an OpenGL-style driver version string.
    const auto supports = reinterpret_cast<BOOL (*)(id, SEL, long)>(objc_msgSend);
    const auto family = sel_registerName("supportsFamily:");
    if (supports(device, family, 5001))
        result.version = "Metal GPU family Metal3";
    else if (supports(device, family, 2002))
        result.version = "Metal GPU family Mac2";
    else if (supports(device, family, 1007))
        result.version = "Metal GPU family Apple7";
    // No CPU Metal device is admitted. This establishes a GPU-capable
    // Metal device, not physical GPU ownership (VM devices are possible).
    if (!result.version.empty())
        result.acceleration = "hardware";
    return result;
}
#endif

RendererDeviceDiagnostics capture_device_diagnostics()
{
    RendererDeviceDiagnostics result;
    const auto capture = [&](auto get_string) {
        if (const auto* vendor = get_string(0x1f00))
            result.vendor = reinterpret_cast<const char*>(vendor);
        if (const auto* device = get_string(0x1f01))
            result.device = reinterpret_cast<const char*>(device);
        if (const auto* version = get_string(0x1f02))
            result.version = reinterpret_cast<const char*>(version);
    };
    const auto renderer = bgfx::getRendererType();
#if defined(__APPLE__) && defined(NOVELTEA_PLATFORM_DESKTOP)
    if (renderer == bgfx::RendererType::Metal)
        return capture_metal_device();
#endif
    if (renderer == bgfx::RendererType::OpenGL || renderer == bgfx::RendererType::OpenGLES) {
#if defined(__EMSCRIPTEN__) && NOVELTEA_ENABLE_DEVTOOLS
        capture(glGetString);
#elif defined(__EMSCRIPTEN__)
        (void)capture;
#elif defined(_WIN32)
        // Query the actual WGL module/context chosen by bgfx, not a second
        // library load that could resolve a different driver.
        if (const auto module = GetModuleHandleW(L"opengl32.dll")) {
            using Current = HGLRC(WINAPI*)();
            using GetString = const unsigned char*(WINAPI*)(unsigned);
            const auto current =
                std::bit_cast<Current>(GetProcAddress(module, "wglGetCurrentContext"));
            const auto get_string = std::bit_cast<GetString>(GetProcAddress(module, "glGetString"));
            if (current && current() && get_string)
                capture(get_string);
        }
#else
        // Query only bgfx's current context; never create a second context to infer its device.
#if defined(__ANDROID__)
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

// ---------------------------------------------------------------------------
// Renderer implementation
// ---------------------------------------------------------------------------

Renderer::Renderer()
    : m_render_host(std::make_unique<RenderHost>()),
      m_geometry(std::make_unique<GeometrySubmission>(*m_render_host, m_initialized,
                                                      m_shader_materials, m_shader_standard_inputs,
                                                      m_builtin_hotspot_materials)),
      m_stage_surfaces(std::make_unique<StageSurfaceExecutor>(
          *m_render_host, *m_geometry, m_initialized, m_presentation, m_shader_materials)),
      m_world_composition(std::make_unique<WorldComposition>(
          *m_render_host, *m_geometry, m_initialized, m_presentation, m_shader_materials,
          m_shader_standard_inputs))
{
    m_geometry->set_stage_text_preparer([this](const StageTextPaint& paint, bool direct,
                                               std::optional<StageTextRasterTarget> target) {
        return prepare_stage_text_draw(paint, false, direct, target);
    });
}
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
    if (config.windowless || NOVELTEA_ENABLE_DEVTOOLS)
        m_device_diagnostics = capture_device_diagnostics();

    bgfx::setDebug(config.windowless ? BGFX_DEBUG_NONE : BGFX_DEBUG_TEXT);
    bgfx::setViewClear(ViewPresentationClear, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, m_bar_color_rgba,
                       1.0f, 0);

    m_geometry->initialize(m_assets, m_asset_lease_lookup_scope);
    SDL_Log("[renderer] 2d resources initialized");
    if (!m_world_composition->prepare_ordinary_world_surface()) {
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
    begin_text_frame();
    m_render_host->begin_screenshot(m_presentation.ui_raster.size);
    if (!m_world_composition->configure_frame(m_bar_color_rgba))
        return;

    if (!m_render_host->windowless()) {
        bgfx::setDebug(BGFX_DEBUG_TEXT);
        bgfx::dbgTextClear();
    }

    // Reset scissor stack at the start of each frame.
    m_scissor_stack.clear();
}

SpatialRenderCounters Renderer::spatial_render_counters() const noexcept
{
    return m_render_host->spatial_render_counters();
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
    m_geometry->renew_direct_canvas_reservation();
    m_render_host->reset_frame_producers();
    m_stage_surfaces->end_frame();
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
bool Renderer::can_accept_screenshot_capture() const noexcept
{
    return m_render_host->can_accept_screenshot_capture();
}
bool Renderer::game_viewport_capture_pending() const noexcept
{
    return m_render_host->game_viewport_capture_pending();
}
bool Renderer::has_pending_screenshot_readback() const noexcept
{
    return m_render_host->has_pending_screenshot_readback();
}
bool Renderer::screenshot_capture_in_flight(std::uint64_t request_id) const noexcept
{
    return m_render_host->screenshot_capture_in_flight(request_id);
}
void Renderer::pump_screenshot_readback_frame()
{
    if (m_initialized && !m_render_host->frame_open())
        (void)m_render_host->silent_frame();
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
    m_world_composition->retire_world_transition_surfaces();
    m_world_composition->retire_postprocess_surface();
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
    if (!m_world_composition->prepare_ordinary_world_surface())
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
    m_geometry->renew_direct_canvas_reservation();
    return rebound;
}

#endif

void Renderer::shutdown()
{
    m_geometry->reset_direct_canvas();
    m_stage_surfaces->shutdown();
    if (m_initialized) {
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        if (bgfx::isValid(bgfx::ProgramHandle{m_editor_gizmo_program}))
            bgfx::destroy(bgfx::ProgramHandle{m_editor_gizmo_program});
        m_editor_gizmo_program = UINT16_MAX;
#endif
        destroy_text();
        m_world_composition->shutdown();
        m_geometry->shutdown(m_assets);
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
    if (!m_initialized || m_render_host->windowless())
        return;
    char buf[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    bgfx::dbgTextPrintf(x, y, color, "%s", buf);
}

} // namespace noveltea
