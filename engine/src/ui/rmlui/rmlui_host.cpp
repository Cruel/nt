#include "ui/rmlui/rmlui_host.hpp"
#include "ui/rmlui/rmlui_input_sdl3.hpp"

#include "host/cursor_presentation.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "ui/rmlui/rmlui_file_interface.hpp"
#include "ui/rmlui/rmlui_render_interface_bgfx.hpp"
#include "ui/rmlui/rmlui_system_interface_sdl3.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include <SDL3/SDL_events.h>
#include <RmlUi/Core.h>
#include <RmlUi/Lua.h>
#if NOVELTEA_ENABLE_DEVTOOLS
#include <RmlUi/Debugger.h>
#endif

namespace noveltea::ui::rmlui {
namespace {

constexpr const char* kRuntimeUiFontAsset = "project:/rmlui/LiberationSans.ttf";
constexpr const char* kRuntimeUiSystemFontAsset = "system:/fonts/LiberationSans.ttf";

#if NOVELTEA_ENABLE_DEVTOOLS
constexpr RmlUiHost::ContextKey debugger_host_key() noexcept
{
    return {
        .plane = core::PresentationPlane::Debug,
        .composition_group = std::numeric_limits<std::uint32_t>::max(),
        .clock = core::LayoutClockDomain::UnscaledPresentation,
        .input = core::LayoutInputMode::Normal,
        .owner = core::MountedLayoutOwner::Shell,
        .scale_domain = LayoutScaleDomain::UiIgnoreTextIgnore,
        .compatibility_group = std::numeric_limits<std::uint32_t>::max(),
    };
}
#endif

std::optional<host::CursorShape> rmlui_cursor_shape(std::string_view name) noexcept
{
    if (name.empty() || name == "auto")
        return std::nullopt;
    if (name == "default" || name == "arrow")
        return host::CursorShape::Default;
    if (name == "pointer")
        return host::CursorShape::Pointer;
    if (name == "text")
        return host::CursorShape::Text;
    if (name == "wait")
        return host::CursorShape::Wait;
    if (name == "progress")
        return host::CursorShape::Progress;
    if (name == "crosshair" || name == "cross")
        return host::CursorShape::Crosshair;
    if (name == "move" || name.starts_with("rmlui-scroll"))
        return host::CursorShape::Move;
    if (name == "not-allowed" || name == "unavailable")
        return host::CursorShape::NotAllowed;
    if (name == "ns-resize")
        return host::CursorShape::NsResize;
    if (name == "ew-resize")
        return host::CursorShape::EwResize;
    if (name == "nesw-resize")
        return host::CursorShape::NeswResize;
    if (name == "nwse-resize" || name == "resize")
        return host::CursorShape::NwseResize;
    if (name == "none")
        return host::CursorShape::Hidden;
    return std::nullopt;
}

class HeadlessRenderInterface final : public Rml::RenderInterface {
public:
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>,
                                                Rml::Span<const int>) override
    {
        return ++m_next_geometry;
    }
    void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override {}
    void ReleaseGeometry(Rml::CompiledGeometryHandle) override {}
    Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String&) override
    {
        texture_dimensions = {0, 0};
        return 0;
    }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override
    {
        return ++m_next_texture;
    }
    void ReleaseTexture(Rml::TextureHandle) override {}
    void EnableScissorRegion(bool) override {}
    void SetScissorRegion(Rml::Rectanglei) override {}

private:
    Rml::CompiledGeometryHandle m_next_geometry = 0;
    Rml::TextureHandle m_next_texture = 0;
};

} // namespace

RmlUiHost::RmlUiHost() = default;
RmlUiHost::~RmlUiHost() { shutdown(); }

bool RmlUiHost::initialize(const Config& config)
{
    if (m_rml_initialized)
        return true;
    if (!config.assets || !config.lua_state)
        return false;

    m_assets = config.assets;
    m_window = config.window;
    m_shader_materials = config.shader_materials;
    m_cursor_authority = config.cursor_authority;
    m_presentation = config.presentation;
    const ContextKey primary_key{core::PresentationPlane::GameUi, 0,
                                 core::LayoutClockDomain::Gameplay, core::LayoutInputMode::Normal,
                                 core::MountedLayoutOwner::Gameplay};
    auto context_metrics =
        resolve_context_environment(primary_key, m_presentation, m_user_settings);
    if (!context_metrics) {
        std::fprintf(stderr, "[runtime_ui] invalid context metrics: %s\n",
                     context_metrics.error().c_str());
        return false;
    }
    m_default_context_metrics = std::move(*context_metrics.value_if());
    m_headless_render = config.headless_render;
    m_file_interface = std::make_unique<AssetRmlFileInterface>(*m_assets);
    m_system_interface = std::make_unique<SdlSystemInterface>(m_window);
    m_system_interface->set_cursor_request_sink(
        [this](const Rml::String& cursor_name) { publish_cursor_request(cursor_name); });
    m_system_interface->set_context_projection(m_presentation, m_default_context_metrics);
    Rml::SetFileInterface(m_file_interface.get());
    Rml::SetSystemInterface(m_system_interface.get());

    if (!Rml::Initialise()) {
        std::fprintf(stderr, "[runtime_ui] RmlUi::Initialise() failed\n");
        shutdown();
        return false;
    }
    m_rml_initialized = true;
    Rml::Lua::Initialise(config.lua_state);

    m_primary_context = context_for(primary_key);
    if (!m_primary_context) {
        std::fprintf(stderr, "[runtime_ui] RmlUi::CreateContext failed\n");
        shutdown();
        return false;
    }

    if (!Rml::LoadFontFace(kRuntimeUiSystemFontAsset, false)) {
        std::fprintf(stderr, "[runtime_ui] failed to load font: %s\n", kRuntimeUiSystemFontAsset);
        if (!Rml::LoadFontFace(kRuntimeUiFontAsset, true)) {
            std::fprintf(stderr, "[runtime_ui] (optional) failed to load font: %s\n",
                         kRuntimeUiFontAsset);
        }
    }

#if NOVELTEA_ENABLE_DEVTOOLS
    m_debugger_host_context = context_for(debugger_host_key(), false);
    if (m_debugger_host_context)
        m_debugger_host_context->SetDensityIndependentPixelRatio(m_debugger_scale);
    m_debugger_initialized =
        m_debugger_host_context && Rml::Debugger::Initialise(m_debugger_host_context);
    if (m_debugger_initialized) {
        Rml::Debugger::SetContext(nullptr);
        m_debugger_context = m_primary_context->GetName();
        m_debugger_host_context->Update();
    } else {
        std::fprintf(stderr, "[runtime_ui] RmlUi debugger initialization failed\n");
    }
#endif

    std::fprintf(stderr, "[runtime_ui] RmlUi initialized %s\n",
                 format_resolved_context_metrics(m_default_context_metrics).c_str());
    return true;
}

bool RmlUiHost::prepare_fonts(const assets::FontAssetConfig& config)
{
    if (!m_rml_initialized)
        return false;

    bool ok = true;
    const auto load_family = [&](const assets::FontFamilyAssetDesc& family) {
        const auto load = [&](const FontDesc& face, Rml::Style::FontStyle style,
                              Rml::Style::FontWeight weight) {
            if (!Rml::LoadFontFace(face.asset_path.generic_string(), family.alias, style, weight,
                                   false, static_cast<int>(face.face_index)))
                ok = false;
        };
        load(family.regular, Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal);
        if (family.bold)
            load(*family.bold, Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Bold);
        if (family.italic)
            load(*family.italic, Rml::Style::FontStyle::Italic, Rml::Style::FontWeight::Normal);
        if (family.bold_italic)
            load(*family.bold_italic, Rml::Style::FontStyle::Italic, Rml::Style::FontWeight::Bold);
    };

    for (const auto& family : config.families)
        load_family(family);

    constexpr std::string_view system_fallback_family = "__noveltea_system_fallback";
    if (!Rml::LoadFontFace(kRuntimeUiSystemFontAsset, std::string(system_fallback_family),
                           Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, false))
        ok = false;
    return ok;
}

bool RmlUiHost::activate_font_fallbacks(const assets::FontAssetConfig& config)
{
    if (!m_rml_initialized)
        return false;

    const auto active_stack = [&]() -> const std::vector<std::string>& {
        const auto found =
            std::find_if(config.locale_fallbacks.begin(), config.locale_fallbacks.end(),
                         [&](const assets::LocaleFontStackAssetConfig& stack) {
                             return stack.locale == config.active_locale;
                         });
        return found == config.locale_fallbacks.end() ? config.fallback_aliases : found->aliases;
    }();

    constexpr std::string_view system_fallback_family = "__noveltea_system_fallback";
    Rml::StringList fallback_families;
    fallback_families.reserve(active_stack.size() + 1);
    for (const auto& alias : active_stack)
        fallback_families.push_back(alias);
    fallback_families.emplace_back(system_fallback_family);
    return Rml::SetFallbackFontFamilies(fallback_families);
}

bool RmlUiHost::configure_fonts(const assets::FontAssetConfig& config)
{
    return prepare_fonts(config) && activate_font_fallbacks(config);
}

void RmlUiHost::shutdown()
{
    reset_pointer_state();
#if NOVELTEA_ENABLE_DEVTOOLS
    // The plugin owns documents and wraps our system interface; release it before either owner.
    if (m_debugger_initialized) {
        const auto selected =
            std::find_if(m_contexts.begin(), m_contexts.end(),
                         [&](const auto& record) { return record.name == m_debugger_context; });
        if (selected != m_contexts.end() && selected->context) {
            // Upstream debugger teardown assumes a live debug context. Hidden debugger state
            // deliberately detaches it to suppress outline rendering, so restore the remembered
            // context only for teardown before unregistering the plugin.
            (void)Rml::Debugger::SetContext(selected->context);
            selected->context->Update();
        }
        Rml::Debugger::Shutdown();
    }
    m_debugger_initialized = false;
    m_debugger_context.clear();
    m_debugger_host_context = nullptr;
    m_debugger_scale = 1.0f;
#endif
    for (auto& record : m_contexts) {
        if (record.context)
            record.context->UnloadAllDocuments();
    }
    for (auto& record : m_contexts)
        Rml::RemoveContext(record.name);
    m_contexts.clear();
    m_primary_context = nullptr;
    m_rendered_contexts.clear();
    m_context_render_observer = {};
    m_cursor_owner_resolver = {};
    m_active_cursor_context = nullptr;
    if (m_cursor_authority) {
        m_cursor_authority->clear_source(host::CursorRequestSource::RmlUi);
        m_cursor_authority->resolve();
    }

    if (m_rml_initialized) {
        Rml::Shutdown();
        m_rml_initialized = false;
    }
    m_plane_renderers.clear();
    m_ui_effect_observation = false;
    Rml::SetSystemInterface(nullptr);
    Rml::SetFileInterface(nullptr);
    m_system_interface.reset();
    m_file_interface.reset();
    m_assets = nullptr;
    m_window = nullptr;
    m_shader_materials = nullptr;
    m_cursor_authority = nullptr;
}

#if NOVELTEA_ENABLE_DEVTOOLS
bool RmlUiHost::set_debugger(bool visible, const std::string& context)
{
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& record) { return record.name == context; });
    if (!m_debugger_initialized || found == m_contexts.end())
        return false;
    const auto previous =
        std::find_if(m_contexts.begin(), m_contexts.end(),
                     [&](const auto& record) { return record.name == m_debugger_context; });
    m_debugger_context = context;
    // Upstream SetVisible controls only the menu, not the independently opened inspectors.
    if (!visible) {
        for (int index = 0;
             m_debugger_host_context && index < m_debugger_host_context->GetNumDocuments();
             ++index) {
            auto* document = m_debugger_host_context->GetDocument(index);
            if (document && document->GetId().starts_with("rmlui-debug-") &&
                document->GetId() != "rmlui-debug-hook")
                document->Hide();
        }
        if (!Rml::Debugger::SetContext(nullptr))
            return false;
    } else if (!Rml::Debugger::SetContext(found->context)) {
        return false;
    }
    // DebuggerPlugin::SetContext unloads the previous debug-hook document, but RmlUi defers its
    // destruction until that context is updated. Flush it while the plugin is still alive so a
    // secondary inspected context cannot retain a hook that outlives Debugger::Shutdown().
    if (previous != m_contexts.end() && previous->context)
        previous->context->Update();
    Rml::Debugger::SetVisible(visible);
    if (m_debugger_host_context)
        m_debugger_host_context->Update();
    if (!visible) {
        SDL_Event leave{};
        leave.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
        (void)process_event(leave, {}, {});
    }
    return true;
}

bool RmlUiHost::set_debugger_scale(float scale)
{
    if (!std::isfinite(scale) || scale < 0.5f || scale > 2.5f)
        return false;
    m_debugger_scale = scale;
    if (m_debugger_host_context) {
        m_debugger_host_context->SetDensityIndependentPixelRatio(scale);
        m_debugger_host_context->Update();
    }
    return true;
}

devtools::RmlUiDebuggerSnapshot RmlUiHost::debugger_snapshot() const
{
    return {.available = m_debugger_initialized,
            .visible = m_debugger_initialized && Rml::Debugger::IsVisible(),
            .context = m_debugger_context};
}

Rml::Context* RmlUiHost::debugger_host_context() const noexcept { return m_debugger_host_context; }
#endif

Rml::Context* RmlUiHost::primary_context() const noexcept { return m_primary_context; }

std::optional<UiRenderConfiguration> RmlUiHost::game_ui_render_configuration() const
{
    for (const auto& renderer : m_plane_renderers) {
        if (renderer.plane == core::PresentationPlane::GameUi && renderer.bgfx)
            return renderer.bgfx->render_configuration();
    }
    return std::nullopt;
}

void RmlUiHost::set_game_ui_effect_observation(bool enabled)
{
    m_ui_effect_observation = enabled;
    for (const auto& renderer : m_plane_renderers) {
        if (renderer.plane == core::PresentationPlane::GameUi && renderer.bgfx)
            renderer.bgfx->set_effect_observation(enabled);
    }
}

std::optional<UiEffectActivity> RmlUiHost::game_ui_effect_activity() const
{
    // More than one GameUi backend can exist (e.g. transition-source layers).
    // Never report an idle renderer as evidence that active contexts had no
    // effect submissions.
    std::optional<UiEffectActivity> combined;
    for (const auto& renderer : m_plane_renderers) {
        if (renderer.plane != core::PresentationPlane::GameUi || !renderer.bgfx)
            continue;
        const auto activity = renderer.bgfx->effect_activity();
        if (!combined)
            combined = UiEffectActivity{};
        combined->clipping_calls += activity.clipping_calls;
        combined->transforms += activity.transforms;
        combined->gradient_draws += activity.gradient_draws;
        combined->filtered_composites += activity.filtered_composites;
        combined->mask_saves += activity.mask_saves;
        combined->layer_pushes += activity.layer_pushes;
        combined->max_layer_depth = std::max(combined->max_layer_depth, activity.max_layer_depth);
        combined->backend_errors += activity.backend_errors;
    }
    return combined;
}

Rml::RenderInterface* RmlUiHost::renderer_for(ContextKey key, const ResolvedContextMetrics& metrics)
{
    const bool layout_surface = is_layout_surface_context(key);
    if (layout_surface && key.compatibility_group >= layout_surface_producer_capacity)
        return nullptr;
    const bool world_transition_source =
        is_world_transition_source_context(key, host::kWorldTransitionSourceCompositionGroup);
#if NOVELTEA_ENABLE_DEVTOOLS
    const bool host_surface = key == debugger_host_key();
#else
    const bool host_surface = false;
#endif
    const auto found =
        std::find_if(m_plane_renderers.begin(), m_plane_renderers.end(), [&](const auto& value) {
            return value.plane == key.plane &&
                   value.world_transition_source == world_transition_source &&
                   value.host_surface == host_surface && value.layout_surface == layout_surface &&
                   (!layout_surface || value.layout_surface_slot == key.compatibility_group);
        });
    if (found != m_plane_renderers.end())
        return found->owned.get();

    PlaneRenderer renderer;
    renderer.plane = key.plane;
    renderer.world_transition_source = world_transition_source;
    renderer.host_surface = host_surface;
    renderer.layout_surface = layout_surface;
    renderer.layout_surface_slot = key.compatibility_group;
    if (m_headless_render) {
        renderer.owned = std::make_unique<HeadlessRenderInterface>();
    } else {
        const auto views =
            layout_surface            ? rmlui_bgfx::ViewRange{static_cast<bgfx::ViewId>(
                                                       bgfx_backend::layout_surface_first_view(
                                                           static_cast<std::uint16_t>(
                                                               key.compatibility_group)) +
                                                       1),
                                                   static_cast<bgfx::ViewId>(
                                                       bgfx_backend::layout_surface_last_view(
                                                           static_cast<std::uint16_t>(
                                                               key.compatibility_group)) -
                                                       1)}
            : world_transition_source ? rmlui_bgfx_world_source_overlay_view_range()
                                      : (host_surface ? rmlui_bgfx_debugger_host_view_range()
                                                      : rmlui_bgfx_plane_view_range(key.plane));
        auto bgfx = std::make_unique<BgfxRenderInterface>(
            m_presentation, metrics, *m_assets, views, m_shader_materials,
            host_surface ? RmlUiRenderSurface::HostSurface : RmlUiRenderSurface::GameViewport);
        if (!*bgfx)
            return nullptr;
        bgfx->set_perf_logging_enabled(m_perf_logging);
        bgfx->set_base_direct_compatibility(m_base_direct_compatibility);
        bgfx->set_raster_snapping(m_geometry_raster_snapping, m_text_raster_snapping);
        if (m_stage_image_host && !host_surface && !layout_surface &&
            (key.plane == core::PresentationPlane::GameUi ||
             key.plane == core::PresentationPlane::Modal))
            bgfx->set_stage_image_host(m_stage_image_host);
        if (m_ui_effect_observation && key.plane == core::PresentationPlane::GameUi)
            bgfx->set_effect_observation(true);
        renderer.bgfx = bgfx.get();
        renderer.owned = std::move(bgfx);
    }
    m_plane_renderers.push_back(std::move(renderer));
    return m_plane_renderers.back().owned.get();
}

Rml::Context* RmlUiHost::context_for(ContextKey key) { return context_for(key, true); }

Rml::Context* RmlUiHost::context_for(ContextKey key, bool run_initializer)
{
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& value) { return value.key == key; });
    if (found != m_contexts.end())
        return found->context;

    const std::string name =
        "runtime-" + std::to_string(static_cast<unsigned>(key.plane)) + "-" +
        std::to_string(key.composition_group) + "-" +
        std::to_string(static_cast<unsigned>(key.clock)) + "-" +
        std::to_string(static_cast<unsigned>(key.input)) + "-" +
        std::to_string(static_cast<unsigned>(key.owner)) + "-" +
        std::to_string(static_cast<unsigned>(key.scale_domain)) + "-" +
        std::to_string(key.compatibility_group) +
        (is_layout_surface_context(key)
             ? "-" + std::to_string(key.surface_width) + "x" + std::to_string(key.surface_height)
             : std::string{});
    auto metrics = resolve_context_environment(key, m_presentation, m_user_settings);
    if (!metrics) {
        std::fprintf(stderr, "[runtime_ui] invalid context environment for %s: %s\n", name.c_str(),
                     metrics.error().c_str());
        return nullptr;
    }
    auto* resolved_metrics = metrics.value_if();
    if (!resolved_metrics)
        return nullptr;
    auto* renderer = renderer_for(key, *resolved_metrics);
    if (!renderer)
        return nullptr;
    auto* created = Rml::CreateContext(
        name,
        Rml::Vector2i(resolved_metrics->layout_size.width, resolved_metrics->layout_size.height),
        renderer);
    if (!created)
        return nullptr;
    apply_context_environment(*created, *resolved_metrics);
    if (run_initializer && m_context_initializer && !m_context_initializer(*created)) {
        Rml::RemoveContext(name);
        return nullptr;
    }
    m_contexts.push_back({key,
                          name,
                          created,
                          std::move(*resolved_metrics),
                          std::nullopt,
                          {},
                          {},
                          1.0,
                          std::nullopt,
                          m_next_cursor_source_id++});
    sort_contexts();
    return created;
}

Rml::Context* RmlUiHost::find_context(ContextKey key) const noexcept
{
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& value) { return value.key == key; });
    return found == m_contexts.end() ? nullptr : found->context;
}

const std::vector<RmlUiHost::ContextRecord>& RmlUiHost::contexts() const noexcept
{
    return m_contexts;
}

std::vector<RmlUiHost::ContextRecord>& RmlUiHost::contexts() noexcept { return m_contexts; }

void RmlUiHost::set_error_sink(std::function<void(std::string)> sink, bool include_warnings)
{
    if (m_system_interface)
        m_system_interface->set_error_sink(std::move(sink), include_warnings);
}

std::optional<std::uint64_t> RmlUiHost::layout_error_serial() const noexcept
{
    return m_system_interface ? std::optional{m_system_interface->error_serial()} : std::nullopt;
}

#if NOVELTEA_ENABLE_DEVTOOLS
void RmlUiHost::set_devtools_log_sink(DevtoolsLogSink sink)
{
    if (m_system_interface)
        m_system_interface->set_devtools_log_sink(std::move(sink));
}
#endif

const ResolvedContextMetrics* RmlUiHost::context_metrics(Rml::Context* context) const noexcept
{
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& value) { return value.context == context; });
    return found == m_contexts.end() ? nullptr : &found->metrics;
}

void RmlUiHost::sort_contexts()
{
    std::stable_sort(m_contexts.begin(), m_contexts.end(), [](const auto& lhs, const auto& rhs) {
        return lifecycle_context_presentation_less(lhs.key, rhs.key);
    });
}

AssetRmlFileInterface* RmlUiHost::file_interface() const noexcept { return m_file_interface.get(); }

core::Result<ResolvedContextMetrics, std::string>
RmlUiHost::resolve_context_environment(ContextKey key, const PresentationMetrics& presentation,
                                       const core::RuntimeUserSettings& settings) const
{
#if NOVELTEA_ENABLE_DEVTOOLS
    if (key == debugger_host_key()) {
        const HostSurfaceMetrics host = sanitize_host_surface_metrics(presentation.host);
        ResolvedContextMetrics metrics;
        metrics.requested_ui_scale = m_debugger_scale;
        metrics.text_scale_factor = 1.0f;
        metrics.layout_size = host.logical_size;
        metrics.media_query_size = host.logical_size;
        metrics.reference_to_context_scale = {
            static_cast<float>(host.logical_size.width) / presentation.reference.size.width,
            static_cast<float>(host.logical_size.height) / presentation.reference.size.height,
        };
        metrics.context_to_reference_scale = {
            static_cast<float>(presentation.reference.size.width) / host.logical_size.width,
            static_cast<float>(presentation.reference.size.height) / host.logical_size.height,
        };
        metrics.ui_raster_scale = host.logical_to_framebuffer_scale;
        metrics.font_raster_scale = host.logical_to_framebuffer_scale.x;
        return core::Result<ResolvedContextMetrics, std::string>::success(std::move(metrics));
    }
#endif

    if (is_layout_surface_context(key)) {
        if (!core::valid_layout_surface_size(key.surface_width, key.surface_height))
            return core::Result<ResolvedContextMetrics, std::string>::failure(
                "LayoutSurface requires integral positive width and height within 8192 per axis "
                "and 16777216 pixels");
        const float text_scale = static_cast<float>(settings.text_scale());
        if (!std::isfinite(text_scale) || text_scale <= 0.0f)
            return core::Result<ResolvedContextMetrics, std::string>::failure(
                "effective runtime text scale must fit a positive finite float value");
        ResolvedContextMetrics metrics;
        metrics.requested_ui_scale = 1.0f;
        metrics.text_scale_factor = inherits_text_scale(key.scale_domain) ? text_scale : 1.0f;
        metrics.layout_size = {static_cast<int>(key.surface_width),
                               static_cast<int>(key.surface_height)};
        metrics.media_query_size = metrics.layout_size;
        metrics.reference_to_context_scale = {1.0f, 1.0f};
        metrics.context_to_reference_scale = {1.0f, 1.0f};
        metrics.ui_raster_scale = {1.0f, 1.0f};
        metrics.font_raster_scale = 1.0f;
        return core::Result<ResolvedContextMetrics, std::string>::success(std::move(metrics));
    }

    const float ui_scale = static_cast<float>(settings.ui_scale());
    const float text_scale = static_cast<float>(settings.text_scale());
    if (!std::isfinite(ui_scale) || ui_scale <= 0.0f)
        return core::Result<ResolvedContextMetrics, std::string>::failure(
            "effective runtime UI scale must fit a positive finite float value");
    if (!std::isfinite(text_scale) || text_scale <= 0.0f)
        return core::Result<ResolvedContextMetrics, std::string>::failure(
            "effective runtime text scale must fit a positive finite float value");

    auto resolved =
        resolve_context_metrics(presentation, ui_scale, inherits_ui_scale(key.scale_domain));
    if (!resolved)
        return resolved;
    auto metrics = std::move(*resolved.value_if());
    metrics.text_scale_factor = inherits_text_scale(key.scale_domain) ? text_scale : 1.0f;
    return core::Result<ResolvedContextMetrics, std::string>::success(std::move(metrics));
}

void RmlUiHost::apply_context_environment(Rml::Context& context,
                                          const ResolvedContextMetrics& metrics,
                                          bool force_media_query_refresh) const
{
    context.SetDimensions(Rml::Vector2i(metrics.layout_size.width, metrics.layout_size.height));
    if (force_media_query_refresh)
        context.ClearMediaQueryDimensions();
    context.SetMediaQueryDimensions(
        Rml::Vector2i(metrics.media_query_size.width, metrics.media_query_size.height));
#if NOVELTEA_ENABLE_DEVTOOLS
    const float density_ratio =
        &context == m_debugger_host_context ? m_debugger_scale : metrics.ui_raster_scale.x;
#else
    const float density_ratio = metrics.ui_raster_scale.x;
#endif
    context.SetDensityIndependentPixelRatio(density_ratio);
    context.SetTextScaleFactor(metrics.text_scale_factor);
    context.SetFontRasterScale(metrics.font_raster_scale);
}

void RmlUiHost::set_perf_logging_enabled(bool enabled)
{
    if (m_perf_logging != enabled)
        m_last_context_perf_log_ms = 0;
    m_perf_logging = enabled;
    for (auto& renderer : m_plane_renderers)
        if (renderer.bgfx)
            renderer.bgfx->set_perf_logging_enabled(enabled);
}

void RmlUiHost::set_base_direct_compatibility(bool enabled)
{
    m_base_direct_compatibility = enabled;
    for (auto& renderer : m_plane_renderers)
        if (renderer.bgfx)
            renderer.bgfx->set_base_direct_compatibility(enabled);
}

void RmlUiHost::set_raster_snapping(bool geometry_enabled, bool text_enabled)
{
    m_geometry_raster_snapping = geometry_enabled;
    m_text_raster_snapping = text_enabled;
    for (auto& renderer : m_plane_renderers)
        if (renderer.bgfx)
            renderer.bgfx->set_raster_snapping(geometry_enabled, text_enabled);
}

void RmlUiHost::set_context_render_observer(ContextRenderObserver observer)
{
    m_context_render_observer = std::move(observer);
}

void RmlUiHost::set_context_initializer(ContextInitializer initializer)
{
    m_context_initializer = std::move(initializer);
}

void RmlUiHost::set_cursor_owner_resolver(CursorOwnerResolver resolver)
{
    m_cursor_owner_resolver = std::move(resolver);
}

void RmlUiHost::set_cursor_presentation_resolver(CursorPresentationResolver resolver)
{
    m_cursor_presentation_resolver = std::move(resolver);
}

void RmlUiHost::publish_cursor_request(std::string_view cursor_name)
{
    if (!m_cursor_authority || !m_active_cursor_context)
        return;

    const auto record = std::find_if(m_contexts.begin(), m_contexts.end(), [&](const auto& value) {
        return value.context == m_active_cursor_context;
    });
    if (record == m_contexts.end())
        return;

    if (cursor_name.empty() || cursor_name == "auto") {
        m_cursor_authority->clear(host::CursorRequestSource::RmlUi, record->cursor_source_id);
        return;
    }

    std::optional<host::CursorPresentation> presentation;
    if (m_cursor_presentation_resolver)
        presentation = m_cursor_presentation_resolver(record->context, cursor_name);
    if (!presentation) {
        if (const auto shape = rmlui_cursor_shape(cursor_name))
            presentation = host::CursorPresentation{.shape = *shape, .custom = std::nullopt};
    }
    if (!presentation) {
        m_cursor_authority->clear(host::CursorRequestSource::RmlUi, record->cursor_source_id);
        return;
    }

    std::string owner =
        m_cursor_owner_resolver ? m_cursor_owner_resolver(record->context) : std::string{};
    if (owner.empty())
        owner = record->name;
    m_cursor_authority->publish(host::CursorRequestSource::RmlUi, record->cursor_source_id,
                                std::move(*presentation), std::move(owner));
}

void RmlUiHost::resolve_cursor_requests(const std::vector<std::uint64_t>& front_to_back)
{
    if (!m_cursor_authority)
        return;
    m_cursor_authority->set_eligible_order(host::CursorRequestSource::RmlUi, front_to_back);
    m_cursor_authority->resolve();
}

void RmlUiHost::set_context_clock(ContextKey key)
{
    if (!m_system_interface)
        return;
    m_system_interface->set_elapsed_time(domain_time(m_clocks, key.clock));
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& value) { return value.key == key; });
    if (found != m_contexts.end())
        m_system_interface->set_context_projection(m_presentation, found->metrics);
}

void RmlUiHost::set_context_material_parameters(
    Rml::Context* context, std::optional<core::LayoutMountOccurrenceId> occurrence,
    std::vector<core::PresentationMaterialParameter> parameters,
    std::vector<core::PresentationMaterialTextureBinding> textures, double camera_zoom)
{
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& value) { return value.context == context; });
    if (found == m_contexts.end())
        return;
    found->material_occurrence = occurrence;
    found->material_parameters = std::move(parameters);
    found->material_textures = std::move(textures);
    found->material_camera_zoom = camera_zoom;
}

void RmlUiHost::set_context_input_suspended(Rml::Context* context, bool suspended)
{
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& value) { return value.context == context; });
    if (!context || found == m_contexts.end() || found->input_suspended == suspended)
        return;
    if (suspended) {
        // Leave before release, so the release cannot click the button under the pointer.
        context->ProcessMouseLeave();
        for (const auto button : m_active_mouse_buttons)
            context->ProcessMouseButtonUp(convert_mouse_button(button), 0);
        if (!m_active_touches.empty() && !is_layout_surface_context(found->key))
            context->ProcessMouseButtonUp(0, 0);
        if (m_cursor_authority) {
            m_cursor_authority->clear(host::CursorRequestSource::RmlUi, found->cursor_source_id);
            m_cursor_authority->resolve();
        }
    }
    found->input_suspended = suspended;
}

bool RmlUiHost::is_context_input_suspended(Rml::Context* context) const noexcept
{
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& value) { return value.context == context; });
    return found != m_contexts.end() && found->input_suspended;
}

void RmlUiHost::set_stage_image_host(const bgfx_backend::RenderHost* host)
{
    m_stage_image_host = host;
    for (auto& renderer : m_plane_renderers) {
        if (!renderer.bgfx)
            continue;
        const bool eligible = !renderer.host_surface && !renderer.layout_surface &&
                              (renderer.plane == core::PresentationPlane::GameUi ||
                               renderer.plane == core::PresentationPlane::Modal);
        renderer.bgfx->set_stage_image_host(eligible ? host : nullptr);
    }
}

BgfxRenderInterface* RmlUiHost::eligible_stage_image_renderer(Rml::Context* context) const
{
    if (!context)
        return nullptr;
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& record) { return record.context == context; });
    if (found == m_contexts.end() || is_layout_surface_context(found->key) ||
        (found->key.plane != core::PresentationPlane::GameUi &&
         found->key.plane != core::PresentationPlane::Modal))
        return nullptr;
    const auto renderer =
        std::find_if(m_plane_renderers.begin(), m_plane_renderers.end(), [&](const auto& value) {
            return value.plane == found->key.plane && !value.world_transition_source &&
                   !value.host_surface && !value.layout_surface;
        });
    return renderer != m_plane_renderers.end() ? renderer->bgfx : nullptr;
}

StageImageToken RmlUiHost::issue_stage_image(Rml::Context* context, RenderSurfaceLease image)
{
    auto* bgfx = eligible_stage_image_renderer(context);
    return bgfx ? bgfx->issue_stage_image(*context, std::move(image)) : StageImageToken{};
}

bool RmlUiHost::replace_stage_image(Rml::Context* context, StageImageToken token,
                                    RenderSurfaceLease image)
{
    auto* bgfx = eligible_stage_image_renderer(context);
    return bgfx && bgfx->replace_stage_image(token, std::move(image));
}

void RmlUiHost::retire_stage_image(Rml::Context* context, StageImageToken token)
{
    if (auto* bgfx = eligible_stage_image_renderer(context))
        bgfx->retire_stage_image(token);
}

void RmlUiHost::set_context_presentation_order(Rml::Context* context,
                                               std::optional<std::int32_t> order) noexcept
{
    const auto found = std::find_if(m_contexts.begin(), m_contexts.end(),
                                    [&](const auto& value) { return value.context == context; });
    if (found == m_contexts.end())
        return;
    found->presentation_order = order;
}

const PresentationMetrics& RmlUiHost::presentation() const noexcept { return m_presentation; }

} // namespace noveltea::ui::rmlui
