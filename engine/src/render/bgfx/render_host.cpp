#include "render/bgfx/render_host.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "render/bgfx/bgfx_world_mesh.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>

#include <SDL3/SDL_log.h>
#if defined(NOVELTEA_PLATFORM_ANDROID)
#include <android/native_window.h>
#endif

namespace noveltea::bgfx_backend {

namespace {
class RendererCallback final : public bgfx::CallbackI {
public:
    void fatal(const char* file_path, uint16_t line, bgfx::Fatal::Enum code,
               const char* message) override
    {
        std::fprintf(stderr, "[bgfx] fatal %s:%u: %s\n", file_path ? file_path : "<unknown>", line,
                     message ? message : "");
        if (code != bgfx::Fatal::DebugCheck) {
            std::abort();
        }
    }

    void traceVargs(const char*, uint16_t, const char*, va_list) override {}
    void profilerBegin(const char*, uint32_t, const char*, uint16_t) override {}
    void profilerBeginLiteral(const char*, uint32_t, const char*, uint16_t) override {}
    void profilerEnd() override {}
    uint32_t cacheReadSize(uint64_t) override { return 0; }
    bool cacheRead(uint64_t, void*, uint32_t) override { return false; }
    void cacheWrite(uint64_t, const void*, uint32_t) override {}

    void screenShot(const char*, uint32_t, uint32_t, uint32_t,
#if BGFX_API_VERSION >= 143
                    bgfx::TextureFormat::Enum,
#endif
                    const void*, uint32_t, bool) override
    {
    }

    void captureBegin(uint32_t, uint32_t, uint32_t, bgfx::TextureFormat::Enum, bool) override {}
    void captureEnd() override {}
    void captureFrame(const void*, uint32_t) override {}
};

RendererCallback s_renderer_callback;

void make_pixel_ortho(float* out, float width, float height)
{
    std::memset(out, 0, sizeof(float) * 16);
    out[0] = 2.0f / width;
    out[5] = -2.0f / height;
    out[10] = 1.0f;
    out[12] = -1.0f;
    out[13] = 1.0f;
    out[15] = 1.0f;
}

void destroy_surface_resource(RenderSurfaceResource resource)
{
    if (resource.framebuffer != UINT16_MAX)
        bgfx::destroy(bgfx::FrameBufferHandle{resource.framebuffer});
    if (resource.texture != UINT16_MAX)
        bgfx::destroy(bgfx::TextureHandle{resource.texture});
    if (resource.depth_texture != UINT16_MAX)
        bgfx::destroy(bgfx::TextureHandle{resource.depth_texture});
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (resource.editor_bounds_texture != UINT16_MAX)
        bgfx::destroy(bgfx::TextureHandle{resource.editor_bounds_texture});
#endif
}

std::optional<RenderSurfaceResource> allocate_shadow_resource(RenderSurfaceExtent size)
{
    const auto* caps = bgfx::getCaps();
    if (!caps || !size.width || !size.height || size.width > caps->limits.maxTextureSize ||
        size.height > caps->limits.maxTextureSize)
        return std::nullopt;
    constexpr auto required = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER | BGFX_CAPS_FORMAT_TEXTURE_2D;
    constexpr auto flags = BGFX_TEXTURE_RT | BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT |
                           BGFX_SAMPLER_MIP_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    for (const auto format : {bgfx::TextureFormat::D32F, bgfx::TextureFormat::D24,
                              bgfx::TextureFormat::D24S8, bgfx::TextureFormat::D16}) {
        if ((caps->formats[format] & required) != required ||
            !bgfx::isTextureValid(0, false, 1, format, flags))
            continue;
        const auto depth = bgfx::createTexture2D(size.width, size.height, false, 1, format, flags);
        if (!bgfx::isValid(depth))
            continue;
        bgfx::Attachment attachment;
        attachment.init(depth, bgfx::Access::Write, 0, 1, 0, BGFX_ATTACHMENT_NONE);
        if (!bgfx::isFrameBufferValid(1, &attachment)) {
            bgfx::destroy(depth);
            continue;
        }
        const auto framebuffer = bgfx::createFrameBuffer(1, &attachment, false);
        if (!bgfx::isValid(framebuffer)) {
            bgfx::destroy(depth);
            continue;
        }
        RenderSurfaceResource resource;
        resource.framebuffer = framebuffer.idx;
        resource.depth_texture = depth.idx;
        resource.depth16 = format == bgfx::TextureFormat::D16;
        return resource;
    }
    return std::nullopt;
}
std::optional<RenderSurfaceResource>
allocate_surface_resource(RenderSurfaceExtent size, bool with_depth,
                          uint64_t target = BGFX_TEXTURE_RT,
                          RenderSurfaceFormat color_format = RenderSurfaceFormat::Rgba8
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                          ,
                          bool editor_mask = false
#endif
)
{
    if (!size.width || !size.height)
        return std::nullopt;
    const auto* caps = bgfx::getCaps();
    if (!caps || size.width > caps->limits.maxTextureSize ||
        size.height > caps->limits.maxTextureSize)
        return std::nullopt;
    const auto bgfx_format = color_format == RenderSurfaceFormat::Rgba16f
                                 ? bgfx::TextureFormat::RGBA16F
                                 : bgfx::TextureFormat::RGBA8;
    constexpr auto required = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER | BGFX_CAPS_FORMAT_TEXTURE_2D;
    if (color_format == RenderSurfaceFormat::Rgba16f &&
        (caps->formats[bgfx_format] & required) != required)
        return std::nullopt;
    const auto flags = target | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    if (!bgfx::isTextureValid(0, false, 1, bgfx_format, flags))
        return std::nullopt;
    const auto texture =
        bgfx::createTexture2D(size.width, size.height, false, 1, bgfx_format, flags);
    if (!bgfx::isValid(texture))
        return std::nullopt;
    bgfx::TextureHandle attachments[]{texture, BGFX_INVALID_HANDLE};
    if (with_depth) {
        const auto depth_flags = target | BGFX_TEXTURE_RT_WRITE_ONLY;
        for (const auto format : {bgfx::TextureFormat::D24S8, bgfx::TextureFormat::D32F,
                                  bgfx::TextureFormat::D24, bgfx::TextureFormat::D16}) {
            if (!(caps->formats[format] & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER) ||
                !bgfx::isTextureValid(0, false, 1, format, depth_flags))
                continue;
            attachments[1] =
                bgfx::createTexture2D(size.width, size.height, false, 1, format, depth_flags);
            if (bgfx::isValid(attachments[1]))
                break;
        }
        if (!bgfx::isValid(attachments[1])) {
            bgfx::destroy(texture);
            return std::nullopt;
        }
    }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    bgfx::TextureHandle bounds = BGFX_INVALID_HANDLE;
    if (editor_mask && caps->limits.maxFBAttachments >= 3)
        bounds = bgfx::createTexture2D(size.width, size.height, false, 1,
                                       bgfx::TextureFormat::RGBA8, flags);
    if (editor_mask && !bgfx::isValid(bounds)) {
        bgfx::destroy(texture);
        if (bgfx::isValid(attachments[1]))
            bgfx::destroy(attachments[1]);
        return std::nullopt;
    }
    const bgfx::TextureHandle editor_attachments[]{texture, bounds, attachments[1]};
    const auto framebuffer = editor_mask
                                 ? bgfx::createFrameBuffer(3, editor_attachments, false)
                                 : bgfx::createFrameBuffer(with_depth ? 2 : 1, attachments, false);
#else
    const auto framebuffer = bgfx::createFrameBuffer(with_depth ? 2 : 1, attachments, false);
#endif
    if (!bgfx::isValid(framebuffer)) {
        bgfx::destroy(texture);
        if (bgfx::isValid(attachments[1]))
            bgfx::destroy(attachments[1]);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        if (bgfx::isValid(bounds))
            bgfx::destroy(bounds);
#endif
        return std::nullopt;
    }
    return RenderSurfaceResource{.texture = texture.idx,
                                 .framebuffer = framebuffer.idx,
                                 .depth_texture = attachments[1].idx,
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                                 .editor_bounds_texture = bounds.idx,
#endif
                                 .format = color_format};
}
} // namespace

RenderHost::~RenderHost() { shutdown(); }

bool DirectCanvasArena::reserve(std::size_t quads, const bgfx::VertexLayout& layout)
{
    if (quads <= m_reserved)
        return true;
    const auto additional = quads - m_reserved;
    const auto* caps = bgfx::getCaps();
    if (!caps || !layout.getStride() || additional > UINT32_MAX / 6 ||
        quads > caps->limits.maxTransientVbSize / layout.getStride() / 4 ||
        quads > caps->limits.maxTransientIbSize / sizeof(std::uint16_t) / 6)
        return false;
    Slice chunk{};
    chunk.quads = static_cast<std::uint32_t>(additional);
    if (!RenderPassContext::allocate_transient(layout, chunk.quads * 4, chunk.quads * 6,
                                               chunk.vertices, chunk.indices))
        return false;
    m_chunks.push_back(chunk);
    m_reserved = quads;
    return true;
}

std::optional<DirectCanvasArena::Slice> DirectCanvasArena::take(std::uint32_t quads)
{
    if (!quads || !remaining())
        return std::nullopt;
    auto offset = m_used;
    for (const auto& chunk : m_chunks) {
        if (offset < chunk.quads) {
            auto slice = chunk;
            slice.first_quad = static_cast<std::uint32_t>(offset);
            slice.quads = std::min(quads, chunk.quads - slice.first_quad);
            m_used += slice.quads;
            return slice;
        }
        offset -= chunk.quads;
    }
    return std::nullopt;
}

bool DirectGridArena::reserve(std::span<const GridSize> grids, const bgfx::VertexLayout& layout)
{
    std::vector<GridSize> budget;
    for (const auto& slice : m_slices)
        budget.push_back(slice.size);
    const auto reserved = budget.size();
    cover_grids(budget, grids);
    const auto missing = std::span(budget).subspan(reserved);
    if (missing.empty())
        return true;
    std::uint64_t vertices = 0, indices = 0;
    for (const auto& grid : missing) {
        const auto demand = grid_demand(grid);
        if (!demand)
            return false;
        vertices += demand->vertices;
        indices += demand->indices;
    }
    if (vertices > UINT32_MAX || indices > UINT32_MAX ||
        bgfx::getAvailTransientVertexBuffer(static_cast<std::uint32_t>(vertices), layout) <
            vertices ||
        bgfx::getAvailTransientIndexBuffer(static_cast<std::uint32_t>(indices)) < indices)
        return false;
    for (const auto& grid : missing) {
        const auto demand = *grid_demand(grid);
        Slice slice{.size = grid, .vertices = {}, .indices = {}};
        if (!RenderPassContext::allocate_transient(layout, demand.vertices, demand.indices,
                                                   slice.vertices, slice.indices))
            return false;
        m_slices.push_back(slice);
    }
    return true;
}

const DirectGridArena::Slice* DirectGridArena::take(GridSize size)
{
    const auto found = std::ranges::find_if(
        m_slices, [&](const auto& slice) { return !slice.used && slice.size == size; });
    if (found == m_slices.end())
        return nullptr;
    found->used = true;
    m_taken.push_back(static_cast<std::size_t>(found - m_slices.begin()));
    return &*found;
}

void RenderPassContext::set_camera(const core::CameraMatrices& camera) const
{
    const auto* caps = bgfx::getCaps();
    const auto range = (caps && caps->homogeneousDepth) ? core::ClipDepthRange::NegativeOneToOne
                                                        : core::ClipDepthRange::ZeroToOne;
    const auto projection = core::projection_for_clip_depth(camera.projection, range);
    bgfx::setViewTransform(m_view, camera.view.data(), projection.data());
}

Rect RenderHost::surface_uv(Rect logical_uv) noexcept
{
    const auto* caps = bgfx::getCaps();
    return orient_surface_uv(logical_uv, caps && caps->originBottomLeft);
}

core::DiagnosticResult<void>
RenderPassContext::set_target(std::optional<RenderSurface> target) const
{
    return m_host.set_view_target(m_view, target);
}

core::DiagnosticResult<void> RenderHost::set_view_target(bgfx::ViewId view,
                                                         std::optional<RenderSurface> target)
{
    using Result = core::DiagnosticResult<void>;
    if (!m_initialized || view >= m_view_targets.size() || view >= bgfx::getCaps()->limits.maxViews)
        return Result::failure({"render_pass.view_unavailable", "Invalid render view"});
    bgfx::FrameBufferHandle framebuffer = BGFX_INVALID_HANDLE;
    if (target) {
        const auto resource = m_frame_producers.target(m_surfaces, *target, view);
        if (!resource)
            return Result::failure(resource.error());
        framebuffer = {resource.value().framebuffer};
    }
    bgfx::setViewFrameBuffer(view, framebuffer);
    m_view_targets[view] = target;
    return Result::success();
}

bool RenderHost::initialize(const RendererConfig& config, IntegerSize backbuffer_size)
{
    if (m_initialized)
        return true;

    if (config.windowless) {
#if (!defined(__linux__) && !defined(_WIN32) && !defined(__APPLE__)) || defined(__ANDROID__) ||    \
    defined(__EMSCRIPTEN__)
        return false;
#endif
        if (config.native_window || config.native_display)
            return false;
    } else if (!config.native_window) {
        std::fprintf(stderr, "[renderer] no native window provided\n");
        return false;
    }

    bgfx::PlatformData pd{};
    pd.type = config.native_window_type == NativeWindowHandleType::Wayland
                  ? bgfx::NativeWindowHandleType::Wayland
                  : bgfx::NativeWindowHandleType::Default;

    bgfx::Init init;
#if defined(__APPLE__) && defined(NOVELTEA_PLATFORM_DESKTOP)
    init.type = bgfx::RendererType::Metal;
    constexpr const char* requested_renderer = "Metal";
#elif defined(NOVELTEA_PLATFORM_DESKTOP)
    init.type = bgfx::RendererType::OpenGL;
    constexpr const char* requested_renderer = "OpenGL";
#else
    init.type = bgfx::RendererType::Count; // auto-detect (Android: GLES, Web: GLES/WebGL)
    constexpr const char* requested_renderer = "auto";
#endif
    init.platformData = pd;
    init.callback = &s_renderer_callback;
    init.swapChain.nwh = config.native_window;
    init.swapChain.ndt = config.native_display;
    init.swapChain.width = config.windowless ? 0 : static_cast<uint32_t>(backbuffer_size.width);
    init.swapChain.height = config.windowless ? 0 : static_cast<uint32_t>(backbuffer_size.height);
    // Keep swapchain MSAA off. RmlUi resolves its own offscreen MSAA before final presentation,
    // matching the upstream GL3 renderer's normal-backbuffer final pass.
    init.reset = (!config.windowless && config.vsync ? BGFX_RESET_VSYNC : 0);

    SDL_Log("[renderer] starting bgfx::init requested=%s window=%p display=%p", requested_renderer,
            config.native_window, config.native_display);
#if defined(NOVELTEA_PLATFORM_ANDROID)
    // SDL's Android window property is borrowed. EGL may still use it after
    // Android calls surfaceDestroyed on the Activity's UI thread.
    ANativeWindow_acquire(static_cast<ANativeWindow*>(config.native_window));
    m_android_native_window = config.native_window;
#endif
    if (!bgfx::init(init)) {
#if defined(NOVELTEA_PLATFORM_ANDROID)
        ANativeWindow_release(static_cast<ANativeWindow*>(m_android_native_window));
        m_android_native_window = nullptr;
#endif
        std::fprintf(stderr, "[renderer] bgfx::init failed\n");
        return false;
    }
    m_initialized = true;
    m_skin_atlases.assign(std::max<std::size_t>(init.swapChain.maxFrameLatency, 2) + 2,
                          bgfx::TextureHandle{UINT16_MAX});
    m_windowless = config.windowless;
    if (m_windowless && bgfx::getRendererType() != init.type) {
        shutdown();
        return false;
    }
    // Two orientations of a unit quad, with white tint. These never compete
    // with candidate mesh or RmlUi work for transient storage.
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
        .end();
    for (std::size_t orientation = 0; orientation < m_surface_quad_vertices.size(); ++orientation) {
        const float top = orientation ? 1.0f : 0.0f;
        const float bottom = 1.0f - top;
        const float vertices[][8] = {{0, 0, 0, top, 1, 1, 1, 1},
                                     {1, 0, 1, top, 1, 1, 1, 1},
                                     {1, 1, 1, bottom, 1, 1, 1, 1},
                                     {0, 1, 0, bottom, 1, 1, 1, 1}};
        m_surface_quad_vertices[orientation] =
            bgfx::createVertexBuffer(bgfx::copy(vertices, sizeof(vertices)), layout);
    }
    constexpr std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    m_surface_quad_indices = bgfx::createIndexBuffer(bgfx::copy(indices, sizeof(indices)));
    if (!bgfx::isValid(m_surface_quad_indices) ||
        !std::ranges::all_of(m_surface_quad_vertices,
                             [](auto handle) { return bgfx::isValid(handle); })) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] resident surface quad unavailable");
        shutdown();
        return false;
    }
    return true;
}

bool RenderHost::bind_surface_quad(const QuadCommand& command) const
{
    if (command.color != Color{} || command.grid || command.affine_corners ||
        command.rotation_degrees != 0 ||
        (command.uv != Rect{0, 0, 1, 1} && command.uv != Rect{0, 1, 1, -1}))
        return false;
    const auto vertex = m_surface_quad_vertices[command.uv.height < 0 ? 1 : 0];
    if (!bgfx::isValid(vertex) || !bgfx::isValid(m_surface_quad_indices))
        return false;
    const auto& rect = command.rect;
    const float model[16]{rect.width, 0, 0, 0, 0,      rect.height, 0, 0,
                          0,          0, 1, 0, rect.x, rect.y,      0, 1};
    bgfx::setTransform(model);
    bgfx::setVertexBuffer(0, vertex);
    bgfx::setIndexBuffer(m_surface_quad_indices);
    return true;
}

#if defined(NOVELTEA_PLATFORM_ANDROID)
bool RenderHost::rebind_android_surface(void* native_window, bool vsync, IntegerSize size)
{
    if (!m_initialized || !native_window)
        return false;
    ANativeWindow_acquire(static_cast<ANativeWindow*>(native_window));
    void* old_native_window = m_android_native_window;
    m_android_native_window = native_window;
    // bgfx::reset accepts a replacement main-window swap chain; the pinned
    // Android EGL context requires the repository's narrow native-window
    // rebind patch to use the new handle when creating the next EGL surface.
    // The existing GL context and application-owned textures survive.
    reset(vsync, size, native_window);
    bgfx::touch(0);
    frame();
    // This project configures bgfx's renderer as single-threaded. The reset
    // and EGL surface replacement have completed before frame() returns.
    if (old_native_window)
        ANativeWindow_release(static_cast<ANativeWindow*>(old_native_window));
    SDL_Log("[renderer] Android EGL surface rebound window=%p", native_window);
    return true;
}
#endif

core::DiagnosticResult<BgfxMaterialBindResult> RenderPassContext::bind_material(
    const ShaderMaterialProject& project, const MaterialId& material, BgfxMaterialBindInputs inputs,
    std::span<const RenderSurfaceSamplerBinding> surfaces, std::optional<RenderSurface> output,
    std::vector<ShaderProgramDiagnostic>* diagnostics) const
{
    using Result = core::DiagnosticResult<BgfxMaterialBindResult>;
    if (!m_host.material_binder)
        return Result::failure({"render_pass.material_unavailable", "Material binder unavailable"});
    std::vector<BgfxMaterialBindInputs::SurfaceSampler> resolved;
    resolved.reserve(surfaces.size());
    for (const auto& binding : surfaces) {
        if (binding.name.empty() || std::ranges::any_of(resolved, [&](const auto& entry) {
                return entry.name == binding.name;
            }))
            return Result::failure(
                {"render_pass.invalid_sampler", "Empty or duplicate surface sampler"});
        const auto texture = m_host.sampler_texture(binding.surface, m_view, output);
        if (!texture)
            return Result::failure(texture.error());
        resolved.push_back({binding.name, texture.value()});
    }
    inputs.surface_samplers = resolved;
    return Result::success(
        m_host.material_binder->bind_material(project, material, inputs, diagnostics));
}

void RenderHost::record_view(bgfx::ViewId view) noexcept
{
    if (view < m_spatial_views.size() && !m_spatial_views[view]) {
        m_spatial_views.set(view);
        ++m_spatial_counters.passes;
    }
}

std::optional<std::size_t>
RenderHost::find_free_screenshot_readback_slot(std::uint16_t preferred_width,
                                               std::uint16_t preferred_height) const noexcept
{
    std::optional<std::size_t> fallback;
    for (std::size_t i = 0; i < m_screenshot_readback_slots.size(); ++i) {
        const auto& slot = m_screenshot_readback_slots[i];
        if (slot.request_id)
            continue;
        if (preferred_width != 0 && preferred_height != 0 &&
            bgfx::isValid(bgfx::TextureHandle{slot.texture}) && slot.width == preferred_width &&
            slot.height == preferred_height)
            return i;
        if (!fallback)
            fallback = i;
    }
    return fallback;
}

bool RenderHost::can_accept_screenshot_capture() const noexcept
{
    return m_initialized && !m_pending_screenshot_capture && !m_active_screenshot_capture &&
           find_free_screenshot_readback_slot().has_value();
}

bool RenderHost::has_pending_screenshot_readback() const noexcept
{
    return std::ranges::any_of(m_screenshot_readback_slots,
                               [](const auto& slot) { return slot.request_id.has_value(); });
}

bool RenderHost::screenshot_capture_in_flight(std::uint64_t request_id) const noexcept
{
    if (request_id == 0)
        return false;
    if (m_pending_screenshot_capture && m_pending_screenshot_capture->request_id == request_id)
        return true;
    if (m_active_screenshot_capture && m_active_screenshot_capture->request_id == request_id)
        return true;
    return std::ranges::any_of(m_screenshot_readback_slots, [request_id](const auto& slot) {
        return slot.request_id && *slot.request_id == request_id;
    });
}

bool RenderHost::request_screenshot_capture(RendererScreenshotRequest request)
{
    const auto valid_uv = [](const Rect& uv) {
        return uv.width > 0.0f && uv.height > 0.0f && uv.x >= 0.0f && uv.y >= 0.0f &&
               uv.x + uv.width <= 1.0f && uv.y + uv.height <= 1.0f;
    };
    if (!can_accept_screenshot_capture() || request.request_id == 0 || !valid_uv(request.source_uv))
        return false;
    const auto readback_bytes = screenshot_rgba8_byte_size(request.width, request.height);
    const auto* caps = bgfx::getCaps();
    if (!readback_bytes || (caps != nullptr && (request.width > caps->limits.maxTextureSize ||
                                                request.height > caps->limits.maxTextureSize)))
        return false;
    m_pending_screenshot_capture = request;
    return true;
}

bool RenderHost::game_viewport_capture_pending() const noexcept
{
    return m_pending_screenshot_capture.has_value() || m_active_screenshot_capture.has_value() ||
           has_pending_screenshot_readback();
}

std::uint16_t RenderHost::screenshot_output_framebuffer() const noexcept
{
    return screenshot_capture_frame_active() ? framebuffer_index(screenshot_scene_surface())
                                             : UINT16_MAX;
}

std::optional<RendererScreenshotCapture> RenderHost::take_screenshot_capture()
{
    std::optional<std::size_t> ready_index;
    for (std::size_t i = 0; i < m_screenshot_readback_slots.size(); ++i) {
        const auto& slot = m_screenshot_readback_slots[i];
        if (!slot.request_id || m_bgfx_frame < slot.ready_frame)
            continue;
        if (!ready_index) {
            ready_index = i;
            continue;
        }
        const auto& best = m_screenshot_readback_slots[*ready_index];
        if (slot.ready_frame < best.ready_frame ||
            (slot.ready_frame == best.ready_frame && *slot.request_id < *best.request_id))
            ready_index = i;
    }
    if (!ready_index)
        return std::nullopt;

    auto& slot = m_screenshot_readback_slots[*ready_index];
    const auto request_id = *slot.request_id;
    const auto* caps = bgfx::getCaps();
    const bool yflip = caps != nullptr && caps->originBottomLeft;
    RendererScreenshotCapture capture{
        request_id,
        slot.width,
        slot.height,
        static_cast<std::uint32_t>(slot.width) * 4u,
        RendererScreenshotPixelFormat::Rgba8,
        yflip,
        std::move(slot.pixels),
    };
    slot.request_id.reset();
    slot.ready_frame = 0;
    return capture;
}

bool RenderHost::allocate_screenshot_surface(RenderSurface& surface, std::uint16_t width,
                                             std::uint16_t height)
{
    const auto result = create_color_surface({width, height});
    if (!result) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s", result.error().code.c_str(),
                     result.error().message.c_str());
        return false;
    }
    surface = result.value();
    return true;
}

std::uint16_t RenderHost::sample_screenshot_surface(RenderSurface surface, bgfx::ViewId view,
                                                    std::optional<RenderSurface> output) const
{
    const auto result = sampler_texture(surface, view, output);
    if (!result) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[renderer] %s: %s", result.error().code.c_str(),
                     result.error().message.c_str());
        return UINT16_MAX;
    }
    return result.value().idx;
}

void RenderHost::begin_screenshot(IntegerSize raster)
{
    if (m_pending_screenshot_capture && !m_active_screenshot_capture &&
        find_free_screenshot_readback_slot().has_value()) {
        auto request = *m_pending_screenshot_capture;
        m_pending_screenshot_capture.reset();
        if (prepare_screenshot_capture_surfaces(request, raster))
            m_active_screenshot_capture = request;
    }
    if (m_active_screenshot_capture &&
        (!declare_producer(m_screenshot_scene_target, ViewPresentationClear,
                           ViewFullGamePostprocessEnd) ||
         !declare_producer(m_screenshot_output_target, ViewScreenshotResize,
                           ViewScreenshotResize))) {
        m_active_screenshot_capture.reset();
    }
    if (m_windowless && !m_active_screenshot_capture) {
        const auto width = static_cast<std::uint32_t>(raster.width);
        const auto height = static_cast<std::uint32_t>(raster.height);
        if (!screenshot_rgba8_byte_size(width, height))
            return;
        const RenderSurfaceExtent extent{static_cast<std::uint16_t>(width),
                                         static_cast<std::uint16_t>(height)};
        if (!m_surfaces.live(m_windowless_target) || m_windowless_extent != extent) {
            (void)release_surface(m_windowless_target);
            m_windowless_target = {};
            m_windowless_extent = {};
            if (!allocate_screenshot_surface(m_windowless_target, extent.width, extent.height))
                return;
            m_windowless_extent = extent;
        }
        (void)declare_producer(m_windowless_target, ViewPresentationClear,
                               ViewFullGamePostprocessEnd);
    }
}

bool RenderHost::prepare_screenshot_capture_surfaces(const RendererScreenshotRequest& request,
                                                     IntegerSize raster)
{
    if (!m_initialized || !screenshot_rgba8_byte_size(request.width, request.height))
        return false;
    const auto* caps = bgfx::getCaps();
    if (caps == nullptr ||
        !bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::RGBA8,
                              BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK) ||
        request.width > caps->limits.maxTextureSize || request.height > caps->limits.maxTextureSize)
        return false;

    const auto scene_width_value = static_cast<std::uint32_t>(std::max(raster.width, 1));
    const auto scene_height_value = static_cast<std::uint32_t>(std::max(raster.height, 1));
    if (!screenshot_rgba8_byte_size(scene_width_value, scene_height_value) ||
        scene_width_value > caps->limits.maxTextureSize ||
        scene_height_value > caps->limits.maxTextureSize)
        return false;

    const auto scene_width = static_cast<std::uint16_t>(scene_width_value);
    const auto scene_height = static_cast<std::uint16_t>(scene_height_value);
    const auto output_width = static_cast<std::uint16_t>(request.width);
    const auto output_height = static_cast<std::uint16_t>(request.height);
    const auto free_slot = find_free_screenshot_readback_slot(output_width, output_height);
    if (!free_slot)
        return false;

    const auto valid_target = [this](RenderSurface target) { return live(target); };
    const bool scene_reusable = valid_target(m_screenshot_scene_target) &&
                                m_screenshot_scene_width == scene_width &&
                                m_screenshot_scene_height == scene_height;
    const bool output_reusable = valid_target(m_screenshot_output_target) &&
                                 m_screenshot_output_width == output_width &&
                                 m_screenshot_output_height == output_height;
    if (!scene_reusable) {
        (void)release_surface(m_screenshot_scene_target);
        m_screenshot_scene_target = {};
        m_screenshot_scene_width = 0;
        m_screenshot_scene_height = 0;
        if (!allocate_screenshot_surface(m_screenshot_scene_target, scene_width, scene_height))
            return false;
        m_screenshot_scene_width = scene_width;
        m_screenshot_scene_height = scene_height;
    }
    if (!output_reusable) {
        (void)release_surface(m_screenshot_output_target);
        m_screenshot_output_target = {};
        m_screenshot_output_width = 0;
        m_screenshot_output_height = 0;
        if (!allocate_screenshot_surface(m_screenshot_output_target, output_width, output_height))
            return false;
        m_screenshot_output_width = output_width;
        m_screenshot_output_height = output_height;
    }

    auto& slot = m_screenshot_readback_slots[*free_slot];
    const bool slot_reusable = bgfx::isValid(bgfx::TextureHandle{slot.texture}) &&
                               slot.width == output_width && slot.height == output_height;
    if (!slot_reusable) {
        if (bgfx::isValid(bgfx::TextureHandle{slot.texture}))
            bgfx::destroy(bgfx::TextureHandle{slot.texture});
        slot.texture = UINT16_MAX;
        slot.width = 0;
        slot.height = 0;
        const auto readback =
            bgfx::createTexture2D(output_width, output_height, false, 1, bgfx::TextureFormat::RGBA8,
                                  BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
        if (!bgfx::isValid(readback))
            return false;
        slot.texture = readback.idx;
        slot.width = output_width;
        slot.height = output_height;
    }
    m_active_screenshot_slot = *free_slot;
    return true;
}

void RenderHost::destroy_screenshot_capture_surfaces()
{
    (void)release_surface(m_screenshot_scene_target);
    m_screenshot_scene_target = {};
    (void)release_surface(m_screenshot_output_target);
    m_screenshot_output_target = {};
    for (auto& slot : m_screenshot_readback_slots) {
        if (bgfx::isValid(bgfx::TextureHandle{slot.texture}))
            bgfx::destroy(bgfx::TextureHandle{slot.texture});
        slot = {};
    }
    m_active_screenshot_slot = 0;
    m_screenshot_scene_width = 0;
    m_screenshot_scene_height = 0;
    m_screenshot_output_width = 0;
    m_screenshot_output_height = 0;
}

void RenderHost::finalize_screenshot_capture(const PresentationMetrics& presentation,
                                             std::uint32_t bar_color, const ScreenshotCopy& copy)
{
    if (!m_active_screenshot_capture)
        return;
    const auto request = *m_active_screenshot_capture;
    if (m_active_screenshot_slot >= m_screenshot_readback_slots.size()) {
        m_active_screenshot_capture.reset();
        return;
    }
    auto& slot = m_screenshot_readback_slots[m_active_screenshot_slot];
    const bool valid_scene =
        bgfx::isValid(bgfx::TextureHandle{texture_index(m_screenshot_scene_target)}) &&
        bgfx::isValid(bgfx::FrameBufferHandle{framebuffer_index(m_screenshot_scene_target)});
    const bool valid_output =
        bgfx::isValid(bgfx::TextureHandle{texture_index(m_screenshot_output_target)}) &&
        bgfx::isValid(bgfx::FrameBufferHandle{framebuffer_index(m_screenshot_output_target)});
    const bool valid_readback =
        !slot.request_id && bgfx::isValid(bgfx::TextureHandle{slot.texture}) &&
        slot.width == m_screenshot_output_width && slot.height == m_screenshot_output_height;
    if (!valid_scene || !valid_output || !valid_readback) {
        m_active_screenshot_capture.reset();
        return;
    }

    if (!m_windowless) {
        const auto& host = presentation.host;
        const auto& viewport = presentation.viewport.host_framebuffer_rect;
        const auto present_view = static_cast<bgfx::ViewId>(ViewScreenshotPresent);
        if (!pass(present_view).set_target(std::nullopt)) {
            m_active_screenshot_capture.reset();
            return;
        }
        bgfx::setViewMode(present_view, bgfx::ViewMode::Sequential);
        bgfx::setViewRect(present_view, 0, 0,
                          static_cast<std::uint16_t>(host.framebuffer_size.width),
                          static_cast<std::uint16_t>(host.framebuffer_size.height));
        bgfx::setViewClear(present_view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, bar_color, 1.0f, 0);
        float present_ortho[16];
        make_pixel_ortho(present_ortho, static_cast<float>(host.framebuffer_size.width),
                         static_cast<float>(host.framebuffer_size.height));
        bgfx::setViewTransform(present_view, nullptr, present_ortho);
        touch(present_view);

        QuadCommand present;
        present.rect = {static_cast<float>(viewport.x), static_cast<float>(viewport.y),
                        static_cast<float>(viewport.width), static_cast<float>(viewport.height)};
        present.texture =
            Texture{sample_screenshot_surface(m_screenshot_scene_target, present_view)};
        if (!present.texture.valid()) {
            m_active_screenshot_capture.reset();
            return;
        }
        present.texture_sampler = MaterialTextureSampler::ClampLinear;
        present.uv = surface_uv();
        present.color = {1.0f, 1.0f, 1.0f, 1.0f};
        copy(present, present_view);
    }

    const auto capture_view = static_cast<bgfx::ViewId>(ViewScreenshotResize);
    if (!pass(capture_view).set_target(m_screenshot_output_target)) {
        m_active_screenshot_capture.reset();
        return;
    }
    bgfx::setViewMode(capture_view, bgfx::ViewMode::Sequential);
    bgfx::setViewRect(capture_view, 0, 0, m_screenshot_output_width, m_screenshot_output_height);
    bgfx::setViewClear(capture_view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x000000ff, 1.0f, 0);
    float capture_ortho[16];
    make_pixel_ortho(capture_ortho, static_cast<float>(m_screenshot_output_width),
                     static_cast<float>(m_screenshot_output_height));
    bgfx::setViewTransform(capture_view, nullptr, capture_ortho);
    touch(capture_view);

    QuadCommand capture;
    capture.rect = {0.0f, 0.0f, static_cast<float>(m_screenshot_output_width),
                    static_cast<float>(m_screenshot_output_height)};
    capture.texture = Texture{sample_screenshot_surface(m_screenshot_scene_target, capture_view,
                                                        m_screenshot_output_target)};
    if (!capture.texture.valid()) {
        m_active_screenshot_capture.reset();
        return;
    }
    capture.texture_sampler = MaterialTextureSampler::ClampLinear;
    capture.uv = surface_uv(request.source_uv);
    capture.color = {1.0f, 1.0f, 1.0f, 1.0f};
    copy(capture, capture_view);

    const auto readback_texture = bgfx::TextureHandle{slot.texture};
    const auto output_texture = bgfx::TextureHandle{
        sample_screenshot_surface(m_screenshot_output_target, ViewScreenshotReadback)};
    if (!bgfx::isValid(output_texture)) {
        m_active_screenshot_capture.reset();
        return;
    }
    bgfx::TextureRegion readback_region;
    readback_region.init(readback_texture, 0, 0, slot.width, slot.height);
    bgfx::TextureRegion output_region;
    output_region.init(output_texture, 0, 0, m_screenshot_output_width, m_screenshot_output_height);
    bgfx::blit(static_cast<bgfx::ViewId>(ViewScreenshotReadback), readback_region, output_region);
    const auto readback_bytes = screenshot_rgba8_byte_size(slot.width, slot.height);
    if (!readback_bytes) {
        m_active_screenshot_capture.reset();
        return;
    }
    slot.pixels.resize(*readback_bytes);
    slot.ready_frame = bgfx::read(readback_region, slot.pixels.data());
    if (slot.ready_frame == UINT32_MAX) {
        slot.pixels.clear();
        slot.ready_frame = 0;
        m_active_screenshot_capture.reset();
        return;
    }
    slot.request_id = request.request_id;
    m_active_screenshot_capture.reset();
}

core::DiagnosticResult<RenderSurface> RenderHost::create_color_surface(RenderSurfaceExtent extent)
{
    return create_surface(extent, false);
}

core::DiagnosticResult<RenderSurface>
RenderHost::create_color_depth_surface(RenderSurfaceExtent extent)
{
    return create_surface(extent, true);
}

core::DiagnosticResult<RenderSurface> RenderHost::create_shadow_surface(RenderSurfaceExtent extent)
{
    using Result = core::DiagnosticResult<RenderSurface>;
    if (!m_initialized)
        return Result::failure({"render_host.uninitialized", "Render host is not initialized"});
    auto result = m_surfaces.acquire(extent, allocate_shadow_resource);
    if (result)
        ++m_spatial_counters.depth_target_allocations;
    return result;
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
core::DiagnosticResult<RenderSurface>
RenderHost::create_editor_mask_surface(RenderSurfaceExtent extent)
{
    if (!m_initialized)
        return core::DiagnosticResult<RenderSurface>::failure(
            {"render_host.uninitialized", "Render host is not initialized"});
    auto result = m_surfaces.acquire(extent, [](RenderSurfaceExtent size) {
        return allocate_surface_resource(size, true, BGFX_TEXTURE_RT, RenderSurfaceFormat::Rgba8,
                                         true);
    });
    if (result) {
        m_spatial_counters.color_target_allocations += 2;
        ++m_spatial_counters.depth_target_allocations;
    }
    return result;
}

std::uint16_t RenderHost::editor_bounds_texture(RenderSurface surface) const
{
    const auto resource = m_surfaces.resolve(surface);
    return resource ? resource.value().editor_bounds_texture : UINT16_MAX;
}
#endif

bool RenderHost::layout_surface_scratch_matches(std::uint16_t slot,
                                                RenderSurfaceExtent extent) const noexcept
{
    if (!m_initialized || slot >= m_layout_surface_scratch.size())
        return false;
    const auto& scratch = m_layout_surface_scratch[slot];
    return scratch.resource.has_value() && scratch.extent == extent;
}

core::DiagnosticResult<RenderSurfaceResource>
RenderHost::layout_surface_scratch(std::uint16_t slot, RenderSurfaceExtent extent)
{
    using Result = core::DiagnosticResult<RenderSurfaceResource>;
    if (!m_initialized || slot >= m_layout_surface_scratch.size() ||
        !core::valid_layout_surface_size(extent.width, extent.height))
        return Result::failure(
            {"stage.layout_surface_scratch_invalid", "Invalid LayoutSurface scratch reservation"});
    auto& scratch = m_layout_surface_scratch[slot];
    if (!scratch.resource || scratch.extent != extent) {
        const auto* caps = bgfx::getCaps();
        if (!caps || extent.width > caps->limits.maxTextureSize ||
            extent.height > caps->limits.maxTextureSize)
            return Result::failure({"stage.layout_surface_scratch_invalid",
                                    "LayoutSurface scratch extent unavailable"});
        const auto texture =
            bgfx::createTexture2D(extent.width, extent.height, false, 1, bgfx::TextureFormat::RGBA8,
                                  BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
        if (!bgfx::isValid(texture))
            return Result::failure({"stage.layout_surface_scratch_failed",
                                    "LayoutSurface scratch texture allocation failed"});
        const auto framebuffer = bgfx::createFrameBuffer(1, &texture, false);
        if (!bgfx::isValid(framebuffer)) {
            bgfx::destroy(texture);
            return Result::failure({"stage.layout_surface_scratch_failed",
                                    "LayoutSurface scratch framebuffer allocation failed"});
        }
        if (scratch.resource)
            destroy_surface_resource(*scratch.resource);
        scratch.resource = RenderSurfaceResource{texture.idx, framebuffer.idx};
        scratch.extent = extent;
        ++m_spatial_counters.color_target_allocations;
    }
    scratch.used = true;
    return Result::success(*scratch.resource);
}

void RenderHost::retire_idle_layout_surface_scratch()
{
    const auto retire = [](auto& cache) {
        for (auto& scratch : cache) {
            if (!scratch.used && scratch.resource) {
                destroy_surface_resource(*scratch.resource);
                scratch.resource.reset();
            }
            scratch.used = false;
        }
    };
    retire(m_layout_surface_scratch);
    retire(m_stage_surface_scratch);
    retire(m_stage_intermediates);
}

std::uint16_t RenderHost::world_scratch_samples()
{
    const auto* samples = std::getenv("NOVELTEA_WORLD_MSAA_SAMPLES");
    if (samples && std::string_view(samples) == "4")
        return 4;
    return samples && std::string_view(samples) == "2" ? 2 : 1;
}

std::uint64_t RenderHost::effect_memory_limit() const noexcept
{
    if (m_effect_memory_limit_for_test)
        return *m_effect_memory_limit_for_test;
    const auto* stats = m_initialized ? bgfx::getStats() : nullptr;
    // bgfx reports a negative maximum when the backend cannot tell.
    return stats && stats->gpuMemoryMax > 0 ? static_cast<std::uint64_t>(stats->gpuMemoryMax)
                                            : UINT64_MAX;
}

HdrCapabilityDiagnostics RenderHost::probe_hdr_capability() const
{
    if (m_force_hdr_unsupported_reason)
        return {.supported = false, .reason = *m_force_hdr_unsupported_reason};
    const auto* caps = bgfx::getCaps();
    if (!m_initialized || !caps)
        return {.supported = false, .reason = "Graphics device capabilities are unavailable."};
    if (caps->limits.maxFBAttachments < 1)
        return {.supported = false,
                .reason = "Device does not support framebuffer color attachments."};
    if (caps->limits.maxTextureSize < 1)
        return {.supported = false, .reason = "Device does not support 2D render textures."};
    const auto format_caps = caps->formats[bgfx::TextureFormat::RGBA16F];
    if ((format_caps & BGFX_CAPS_FORMAT_TEXTURE_2D) == 0)
        return {.supported = false,
                .reason = "RGBA16F 2D texture sampling is unsupported on this device."};
    if ((format_caps & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER) == 0)
        return {.supported = false,
                .reason = "RGBA16F framebuffer rendering is unsupported on this device."};
    const uint64_t rt_flags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    if (!bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::RGBA16F, rt_flags))
        return {.supported = false,
                .reason =
                    "RGBA16F single-sample render target with linear clamp sampling is invalid."};
    return {.supported = true, .reason = {}};
}

SimulationFloatCapability RenderHost::probe_simulation_capability() const
{
    if (m_simulation_capability_for_test)
        return *m_simulation_capability_for_test;
    const auto* caps = bgfx::getCaps();
    if (!m_initialized || !caps)
        return {};
    const auto renderable = [&](bgfx::TextureFormat::Enum format) {
        constexpr auto required =
            BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER | BGFX_CAPS_FORMAT_TEXTURE_2D;
        return (caps->formats[format] & required) == required &&
               bgfx::isTextureValid(0, false, 1, format, BGFX_TEXTURE_RT | BGFX_SAMPLER_POINT);
    };
    // bgfx has no signal for float filtering, and isTextureValid() does not imply it. RGBA16F is
    // filterable in core WebGL 2, GLES 3.0, OpenGL 3.3 and Metal. RGBA32F is not, so it stays
    // off until a backend signal or a sampling probe proves it.
    return {.rgba32f = renderable(bgfx::TextureFormat::RGBA32F),
            .rgba16f = renderable(bgfx::TextureFormat::RGBA16F),
            .rgba32f_linear = false,
            .rgba16f_linear = true,
            .max_attachments = static_cast<std::uint8_t>(std::min<std::uint32_t>(
                caps->limits.maxFBAttachments, simulation_max_attachments))};
}

core::DiagnosticResult<RenderSurfaceResource>
RenderHost::stage_surface_scratch(std::uint16_t slot, RenderSurfaceExtent extent, bool depth,
                                  RenderSurfaceFormat format, std::uint16_t samples)
{
    using Result = core::DiagnosticResult<RenderSurfaceResource>;
    if (slot >= m_stage_surface_scratch.size())
        return Result::failure({"stage.scratch_capacity", "Stage scratch slot unavailable"});
    const std::uint16_t effective_samples =
        format == RenderSurfaceFormat::Rgba16f
            ? std::uint16_t{1}
            : (samples ? samples : (depth ? world_scratch_samples() : std::uint16_t{1}));
    const StageSurfaceStorageKey key{extent, format, depth, effective_samples};
    auto& scratch = m_stage_surface_scratch[slot];
    if (scratch.used && scratch.resource && scratch.key != key)
        return Result::failure(
            {"stage.surface_aliasing", "Stage scratch target is already in use this frame"});
    if (!scratch.resource || scratch.key != key) {
        // Scratch storage must not consume an admission slot in the public pool.
        // Resolve World SDR geometry before promotion. HDR and retained outputs stay
        // single-sampled.
        std::optional<RenderSurfaceResource> resource;
        if (format == RenderSurfaceFormat::Rgba8 && effective_samples > 1) {
            if (effective_samples == 4)
                resource =
                    allocate_surface_resource(extent, depth, BGFX_TEXTURE_RT_MSAA_X4, format);
            else if (effective_samples == 2)
                resource =
                    allocate_surface_resource(extent, depth, BGFX_TEXTURE_RT_MSAA_X2, format);
        }
        if (!resource)
            resource = allocate_surface_resource(extent, depth, BGFX_TEXTURE_RT, format);
        if (!resource)
            return Result::failure(
                {"stage.scratch_allocation_failed", "Stage scratch framebuffer unavailable"});
        if (scratch.resource)
            destroy_surface_resource(*scratch.resource);
        scratch.resource = resource.value();
        scratch.key = key;
        ++m_spatial_counters.color_target_allocations;
        if (depth)
            ++m_spatial_counters.depth_target_allocations;
    }
    scratch.used = true;
    return Result::success(*scratch.resource);
}

core::DiagnosticResult<RenderSurfaceResource>
RenderHost::stage_surface_intermediate(std::uint16_t slot, std::uint16_t index,
                                       RenderSurfaceExtent extent, RenderSurfaceFormat format,
                                       bool depth, std::uint16_t samples)
{
    using Result = core::DiagnosticResult<RenderSurfaceResource>;
    if (slot >= stage_producer_capacity || index >= stage_producer_intermediate_capacity)
        return Result::failure({"stage.scratch_capacity", "Stage filter slot unavailable"});
    const std::uint16_t effective_samples = format == RenderSurfaceFormat::Rgba16f
                                                ? std::uint16_t{1}
                                                : std::max<std::uint16_t>(samples, 1);
    const StageSurfaceStorageKey key{extent, format, depth, effective_samples};
    auto& target =
        m_stage_intermediates[std::size_t{slot} * stage_producer_intermediate_capacity + index];
    if (target.used && target.resource && target.key != key)
        return Result::failure(
            {"stage.surface_aliasing", "Stage intermediate target is already in use this frame"});
    if (!target.resource || target.key != key) {
        std::optional<RenderSurfaceResource> resource;
        if (format == RenderSurfaceFormat::Rgba8 && effective_samples > 1) {
            if (effective_samples == 4)
                resource =
                    allocate_surface_resource(extent, depth, BGFX_TEXTURE_RT_MSAA_X4, format);
            else if (effective_samples == 2)
                resource =
                    allocate_surface_resource(extent, depth, BGFX_TEXTURE_RT_MSAA_X2, format);
        }
        if (!resource)
            resource = allocate_surface_resource(extent, depth, BGFX_TEXTURE_RT, format);
        if (!resource)
            return Result::failure(
                {"stage.scratch_allocation_failed", "Stage filter framebuffer unavailable"});
        if (target.resource)
            destroy_surface_resource(*target.resource);
        target.resource = *resource;
        target.key = key;
        ++m_spatial_counters.color_target_allocations;
        if (depth)
            ++m_spatial_counters.depth_target_allocations;
    }
    target.used = true;
    return Result::success(*target.resource);
}

core::DiagnosticResult<RenderSurface>
RenderHost::create_surface(RenderSurfaceExtent extent, bool with_depth, RenderSurfaceFormat format)
{
    using Result = core::DiagnosticResult<RenderSurface>;
    if (!m_initialized)
        return Result::failure({"render_host.uninitialized", "Render host is not initialized"});
    auto result = m_surfaces.acquire(extent, [with_depth, format](RenderSurfaceExtent size) {
        return allocate_surface_resource(size, with_depth, BGFX_TEXTURE_RT, format);
    });
    if (result) {
        ++m_spatial_counters.color_target_allocations;
        if (with_depth)
            ++m_spatial_counters.depth_target_allocations;
    }
    return result;
}

core::DiagnosticResult<RenderSurface> RenderHost::create_stage_surface(RenderSurfaceExtent extent,
                                                                       bool with_depth,
                                                                       RenderSurfaceFormat format)
{
    using Result = core::DiagnosticResult<RenderSurface>;
    if (!m_initialized)
        return Result::failure({"render_host.uninitialized", "Render host is not initialized"});
    const auto reusable = std::ranges::find_if(m_idle_stage_surfaces, [&](const auto& item) {
        return item.extent == extent && item.resource.has_depth() == with_depth &&
               item.resource.format == format && item.retired_frame != m_bgfx_frame;
    });
    if (reusable == m_idle_stage_surfaces.end())
        return create_surface(extent, with_depth, format);
    auto acquired = m_surfaces.acquire(
        extent, [&](RenderSurfaceExtent) { return std::optional{reusable->resource}; });
    if (acquired)
        m_idle_stage_surfaces.erase(reusable);
    return acquired;
}

bool RenderHost::release_stage_surface(RenderSurface surface, RenderSurfaceExtent extent)
{
    const auto released = m_surfaces.release(surface);
    if (!released)
        return false;
    // Invalidate the logical generation immediately. Keep at most four
    // recently retired physical targets (and at most 64 MiB of backing).
    // Reacquisition waits for a frame boundary and always creates a new
    // generation, so preflight cannot mistake reused pixels for admission.
    const auto bytes = [](RenderSurfaceExtent e, RenderSurfaceFormat format) {
        // Color plus up to 32 bits of depth.
        return std::uint64_t{e.width} * e.height * (render_surface_bytes_per_pixel(format) + 4);
    };
    constexpr std::uint64_t budget = 64 * 1024 * 1024;
    const auto size = bytes(extent, released.value().format);
    if (size > budget) {
        destroy_surface_resource(released.value());
        return true;
    }
    std::uint64_t total = size;
    for (const auto& item : m_idle_stage_surfaces)
        total += bytes(item.extent, item.resource.format);
    while (!m_idle_stage_surfaces.empty() &&
           (m_idle_stage_surfaces.size() >= 4 || total > budget)) {
        total -= bytes(m_idle_stage_surfaces.front().extent,
                       m_idle_stage_surfaces.front().resource.format);
        destroy_surface_resource(m_idle_stage_surfaces.front().resource);
        m_idle_stage_surfaces.erase(m_idle_stage_surfaces.begin());
    }
    m_idle_stage_surfaces.push_back({released.value(), extent, m_bgfx_frame});
    return true;
}

bool RenderHost::release_surface(RenderSurface surface)
{
    const auto result = m_surfaces.release(surface);
    if (!result)
        return false;
    destroy_surface_resource(result.value());
    return true;
}

std::uint16_t RenderHost::texture_index(RenderSurface surface) const
{
    const auto resource = m_surfaces.resolve(surface);
    return resource ? resource.value().texture : UINT16_MAX;
}

std::uint16_t RenderHost::framebuffer_index(RenderSurface surface) const
{
    const auto resource = m_surfaces.resolve(surface);
    return resource ? resource.value().framebuffer : UINT16_MAX;
}

core::DiagnosticResult<bgfx::TextureHandle>
RenderHost::sampler_texture(RenderSurface surface, bgfx::ViewId view,
                            std::optional<RenderSurface> output) const
{
    using Result = core::DiagnosticResult<bgfx::TextureHandle>;
    if (view >= m_view_targets.size())
        return Result::failure({"render_pass.view_unavailable", "Invalid render view"});
    if (m_view_targets[view]) {
        if (output && output != m_view_targets[view])
            return Result::failure(
                {"render_pass.output_mismatch", "Sampler output differs from bound target"});
        output = m_view_targets[view];
        if (!m_surfaces.live(*output))
            return Result::failure({"render_surface.stale", "Expired bound render target"});
    }
    const auto resource = m_frame_producers.sample(m_surfaces, surface, view, output);
    if (!resource)
        return Result::failure(resource.error());
    const auto texture = resource.value().sampler_texture();
    if (texture == UINT16_MAX)
        return Result::failure({"render_surface.no_sampler", "Surface has no readable texture"});
    return Result::success(bgfx::TextureHandle{texture});
}

void RenderHost::reset(bool vsync, IntegerSize size, void* native_window)
{
    if (m_windowless)
        return;
    bgfx::SwapChain swap_chain;
    swap_chain.nwh = native_window;
    swap_chain.width = static_cast<std::uint32_t>(size.width);
    swap_chain.height = static_cast<std::uint32_t>(size.height);
    bgfx::reset(vsync ? BGFX_RESET_VSYNC : 0, &swap_chain);
}

std::uint32_t RenderHost::submit_frame(std::uint8_t flags)
{
    m_frame_open = false;
    direct_canvas.reset();
    direct_grids.reset();
    direct_stage_text.reset();
    m_bgfx_frame = bgfx::frame(flags);
    std::erase_if(m_idle_stage_surfaces, [&](const auto& item) {
        if (m_bgfx_frame - item.retired_frame <= 8)
            return false;
        destroy_surface_resource(item.resource);
        return true;
    });
    std::erase_if(m_morph_buffers, [&](const auto& entry) {
        if (m_bgfx_frame - entry.last_frame <= 8)
            return false;
        bgfx::destroy(entry.handle);
        return true;
    });
    return m_bgfx_frame;
}

core::Result<void, core::Diagnostics>
RenderHost::prepare_model_deformation(std::span<StageSurfacePass> passes)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto fail = [](const char* code, const char* message) {
        return Result::failure({{.code = code, .message = message}});
    };
    std::vector<ModelDrawBuffers*> models;
    for (auto& pass : passes) {
        auto collect = [&](auto& batch) {
            for (auto& command : batch.commands)
                if (command.model)
                    models.push_back(&*command.model);
        };
        if (auto* world = std::get_if<WorldMeshBatch>(&pass.content))
            collect(*world);
        else if (auto* shadow = std::get_if<ShadowDepthBatch>(&pass.content))
            collect(*shadow);
    }
    if (std::ranges::any_of(models, [](const auto* model) { return model->skin.has_value(); })) {
        constexpr std::uint16_t width = 768;
        constexpr std::size_t row_floats = width * 4;
        const auto* caps = bgfx::getCaps();
        // The pinned bgfx GL backend doesn't populate TEXTURE_VERTEX. The
        // supported GL 3.3 / GLES 3.0 profiles guarantee vertex texture access
        // to supported RGBA32F textures with nearest filtering.
        const auto format = caps ? caps->formats[bgfx::TextureFormat::RGBA32F] : 0;
        const bool gl_profile = caps && (caps->rendererType == bgfx::RendererType::OpenGL ||
                                         caps->rendererType == bgfx::RendererType::OpenGLES);
        if (!caps || caps->limits.maxTextureSize < width || caps->limits.maxTextureSamplers < 16 ||
            !(format & BGFX_CAPS_FORMAT_TEXTURE_2D) ||
            (!gl_profile && !(format & BGFX_CAPS_FORMAT_TEXTURE_VERTEX))
#ifdef BGFX_CAPS_VERTEX_TEXTURE
            || !(caps->supported & BGFX_CAPS_VERTEX_TEXTURE)
#endif
        )
            return fail("stage.skin_capability", "RGBA32F vertex skin texture is unavailable.");
        if (m_skin_frame != m_bgfx_frame) {
            m_skin_frame = m_bgfx_frame;
            m_skin_rows.clear();
        }
        const auto height =
            static_cast<std::uint16_t>(std::min<std::uint32_t>(256, caps->limits.maxTextureSize));
        auto& atlas = m_skin_atlases[m_bgfx_frame % m_skin_atlases.size()];
        if (!bgfx::isValid(atlas)) {
            atlas = bgfx::createTexture2D(width, height, false, 1, bgfx::TextureFormat::RGBA32F,
                                          BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP |
                                              BGFX_SAMPLER_V_CLAMP);
            if (!bgfx::isValid(atlas))
                return fail("stage.skin_texture", "Could not allocate skin matrix atlas.");
        }
        // Never rewrite a row referenced by a draw already queued this bgfx frame.
        const auto first_new = m_skin_rows.size();
        auto rows = m_skin_rows;
        for (auto* model : models) {
            if (!model->skin)
                continue;
            if (!model->skin_matrices || model->skin_matrices->empty() ||
                model->skin_matrices->size() > core::model_limits::skin_joints)
                return fail("stage.skin_palette", "Invalid Model skin matrix palette.");
            const auto key = std::tuple{model->revision, model->occurrence, *model->skin};
            const auto found = std::ranges::find_if(rows, [&](const auto& row) {
                return row.key == key && *row.matrices == *model->skin_matrices;
            });
            const auto index = static_cast<std::size_t>(found - rows.begin());
            if (found == rows.end()) {
                if (rows.size() + 1 >= height)
                    return fail("stage.skin_capacity", "Skin matrix atlas scanlines exhausted.");
                rows.push_back({key, model->skin_matrices});
            }
            model->skin_texture = Texture{atlas.idx};
            model->skin_params = {(static_cast<float>(index + 1) + 0.5f) / height, 1.f / width, 1,
                                  0};
        }
        if (rows.size() != first_new) {
            const auto start = first_new == 0 ? 0 : first_new + 1;
            const auto count = rows.size() + 1 - start;
            std::vector<float> texels(count * row_floats, 0.f);
            const auto pack = [&](std::size_t row, std::size_t joint, const core::Mat4& matrix) {
                for (std::size_t r = 0; r < 3; ++r)
                    for (std::size_t c = 0; c < 4; ++c)
                        texels[(row - start) * row_floats + joint * 12 + r * 4 + c] =
                            matrix[c * 4 + r];
            };
            if (start == 0)
                for (std::size_t joint = 0; joint < core::model_limits::skin_joints; ++joint)
                    pack(0, joint, core::identity_matrix);
            for (std::size_t index = first_new; index < rows.size(); ++index)
                for (std::size_t joint = 0; joint < rows[index].matrices->size(); ++joint)
                    pack(index + 1, joint, (*rows[index].matrices)[joint]);
            bgfx::updateTexture2D(atlas, 0, 0, 0, static_cast<std::uint16_t>(start), width,
                                  static_cast<std::uint16_t>(count),
                                  bgfx::copy(texels.data(), static_cast<std::uint32_t>(
                                                                texels.size() * sizeof(float))));
            m_skin_rows = std::move(rows);
        }
        for (auto* model : models)
            if (!model->skin) {
                model->skin_texture = Texture{atlas.idx};
                model->skin_params[0] = 0.5f / height;
            }
    }
    for (auto* model : models) {
        auto weights = model->morph_weights;
        auto masked_weights = model->masked_morph_weights;
        for (auto* channel : {&weights, &masked_weights})
            std::erase_if(*channel, [](const auto& entry) { return entry.second == 0; });
        if (weights.empty() && masked_weights.empty())
            continue;
        if (!model->morph_source)
            return fail("stage.morph_source", "Missing immutable Model morph geometry.");
        // The override only affects masked weights on covered geometry. Elsewhere it
        // must not split otherwise identical buffers.
        const auto mouth_override =
            masked_weights.empty() || model->morph_source->mouth_mask.empty()
                ? 0.0f
                : model->mouth_override;
        // Snapshot revisions change during animation. Geometry and occurrence
        // identity are stable, and a buffer already used this frame cannot be
        // overwritten for a different transition surface or camera sample.
        const auto key =
            std::tuple{model->occurrence, model->node, model->vertices, model->indices};
        const auto same_geometry = [&](const auto& entry) {
            return entry.key == key && entry.source == model->morph_source;
        };
        auto found = std::ranges::find_if(m_morph_buffers, [&](const auto& entry) {
            return same_geometry(entry) && entry.weights == weights &&
                   entry.masked_weights == masked_weights && entry.mouth_override == mouth_override;
        });
        if (found == m_morph_buffers.end()) {
            const auto deformed =
                morph_model_vertices(*model->morph_source, weights, masked_weights, mouth_override);
            if (!deformed)
                return fail("stage.morph_invalid", "Invalid sparse Model morph deformation.");
            const auto bytes = bgfx::copy(
                deformed->data(),
                static_cast<std::uint32_t>(deformed->size() * sizeof(core::PreparedModelVertex)));
            found = std::ranges::find_if(m_morph_buffers, [&](const auto& entry) {
                return same_geometry(entry) && entry.last_frame != m_bgfx_frame;
            });
            if (found == m_morph_buffers.end()) {
                const auto handle =
                    bgfx::createDynamicVertexBuffer(bytes, engine_3d_vertex_layout());
                if (!bgfx::isValid(handle))
                    return fail("stage.morph_buffer", "Could not allocate dynamic morph geometry.");
                ++m_spatial_counters.dynamic_morph_vertex_buffer_allocations;
                m_morph_buffers.push_back({key, model->morph_source, handle, std::move(weights),
                                           std::move(masked_weights), mouth_override,
                                           m_bgfx_frame});
                found = std::prev(m_morph_buffers.end());
            } else {
                bgfx::update(found->handle, 0, bytes);
                found->weights = std::move(weights);
                found->masked_weights = std::move(masked_weights);
                found->mouth_override = mouth_override;
            }
        }
        found->last_frame = m_bgfx_frame;
        model->vertex_kind = ModelDrawBuffers::VertexKind::Dynamic;
        model->vertices = found->handle.idx;
    }
    return Result::success();
}

bool RenderHost::bind_model_skin(const ModelDrawBuffers* model, bgfx::TextureHandle fallback)
{
    if (!bgfx::isValid(m_skin_params))
        m_skin_params = bgfx::createUniform("u_skinParams", bgfx::UniformType::Vec4);
    if (!bgfx::isValid(m_skin_sampler))
        m_skin_sampler = bgfx::createUniform("s_skinMatrices", bgfx::UniformType::Sampler);
    if (!bgfx::isValid(m_skin_params) || !bgfx::isValid(m_skin_sampler) ||
        bgfx::getCaps()->limits.maxTextureSamplers < 16)
        return false;
    const std::array<float, 4> identity{0.5f, 1.f / 768.f, 0, 0};
    const auto texture = model && model->skin_texture.valid()
                             ? bgfx::TextureHandle{model->skin_texture.handle}
                             : fallback;
    if (!bgfx::isValid(texture) || (model && model->skin && !model->skin_texture.valid()))
        return false;
    bgfx::setUniform(m_skin_params, model ? model->skin_params.data() : identity.data());
    bgfx::setTexture(15, m_skin_sampler, texture,
                     BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
    return true;
}

void RenderHost::shutdown()
{
    if (!m_initialized)
        return;
    material_binder.reset();
    typed_asset_loader.reset();
    shader_program_cache.reset();
    for (auto& entry : m_morph_buffers)
        bgfx::destroy(entry.handle);
    m_morph_buffers.clear();
    for (const auto atlas : m_skin_atlases)
        if (bgfx::isValid(atlas))
            bgfx::destroy(atlas);
    m_skin_atlases.clear();
    m_skin_rows.clear();
    m_skin_frame = UINT32_MAX;
    if (bgfx::isValid(m_skin_params))
        bgfx::destroy(m_skin_params);
    if (bgfx::isValid(m_skin_sampler))
        bgfx::destroy(m_skin_sampler);
    m_skin_params = m_skin_sampler = BGFX_INVALID_HANDLE;
    // Retain every CPU destination until bgfx has finished all outstanding reads.
    std::uint32_t max_ready_frame = 0;
    bool has_outstanding = false;
    for (const auto& slot : m_screenshot_readback_slots) {
        if (slot.request_id) {
            has_outstanding = true;
            max_ready_frame = std::max(max_ready_frame, slot.ready_frame);
        }
    }
    if (has_outstanding) {
        while (m_bgfx_frame < max_ready_frame)
            frame();
    }
    destroy_screenshot_capture_surfaces();
    (void)release_surface(m_windowless_target);
    m_windowless_target = {};
    m_windowless_extent = {};
    m_pending_screenshot_capture.reset();
    m_active_screenshot_capture.reset();
    m_bgfx_frame = 0;
    m_spatial_counters = {};
    m_spatial_views.reset();
    for (const auto& item : m_idle_stage_surfaces)
        destroy_surface_resource(item.resource);
    m_idle_stage_surfaces.clear();
    simulations.shutdown();
    m_surfaces.invalidate(destroy_surface_resource);
    for (auto& scratch : m_layout_surface_scratch) {
        if (scratch.resource)
            destroy_surface_resource(*scratch.resource);
        scratch = {};
    }
    for (auto& scratch : m_stage_surface_scratch) {
        if (scratch.resource)
            destroy_surface_resource(*scratch.resource);
        scratch = {};
    }
    for (auto& intermediate : m_stage_intermediates) {
        if (intermediate.resource)
            destroy_surface_resource(*intermediate.resource);
        intermediate = {};
    }
    for (auto& vertex : m_surface_quad_vertices) {
        if (bgfx::isValid(vertex))
            bgfx::destroy(vertex);
        vertex = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(m_surface_quad_indices))
        bgfx::destroy(m_surface_quad_indices);
    m_surface_quad_indices = BGFX_INVALID_HANDLE;
    bgfx::shutdown();
    m_initialized = false;
    m_windowless = false;
#if defined(NOVELTEA_PLATFORM_ANDROID)
    if (m_android_native_window) {
        ANativeWindow_release(static_cast<ANativeWindow*>(m_android_native_window));
        m_android_native_window = nullptr;
    }
#endif
}

} // namespace noveltea::bgfx_backend
