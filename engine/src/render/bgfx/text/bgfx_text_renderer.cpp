#include "noveltea/renderer.hpp"
#include "render/bgfx/render_host.hpp"
#include "render/bgfx/bgfx_geometry_submission.hpp"

#include "noveltea/core/rich_text.hpp"
#include "noveltea/render/shader_manifest.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/bgfx_shader_program_cache.hpp"
#include "render/bgfx/text/bgfx_glyph_atlas.hpp"
#include "render/bgfx/text/bgfx_text_vertex_layout.hpp"
#include "noveltea/text/text_asset_loader.hpp"
#include "text/text_engine.hpp"

#include <SDL3/SDL_log.h>
#include <bgfx/bgfx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace noveltea {
namespace {

struct TextVertex {
    float x, y, z = 0.0f;
    float u, v;
    float r, g, b, a;
    float cluster = 0.0f, normalized_cluster = 0.0f, line = 0.0f, reveal = 1.0f;
    float local_u = 0.0f, local_v = 0.0f, baseline = 0.0f, sdf_range = 0.0f;

    TextVertex(float x, float y, float u, float v, float r, float g, float b, float a)
        : x(x), y(y), u(u), v(v), r(r), g(g), b(b), a(a)
    {
    }
};

using bgfx_backend::CachedGlyph;

void set_quad_metadata(std::vector<TextVertex>& vertices, float baseline, float sdf_range,
                       float cluster = 0.0f, float normalized_cluster = 0.0f, float line = 0.0f,
                       float reveal = 1.0f)
{
    for (size_t i = 0; i < 4; ++i) {
        auto& vertex = vertices[vertices.size() - 4 + i];
        vertex.cluster = cluster;
        vertex.normalized_cluster = normalized_cluster;
        vertex.line = line;
        vertex.reveal = reveal;
        vertex.local_u = i == 1 || i == 2 ? 1.0f : 0.0f;
        vertex.local_v = i >= 2 ? 1.0f : 0.0f;
        vertex.baseline = baseline;
        vertex.sdf_range = sdf_range;
    }
}

constexpr uint16_t kDecorationPage = UINT16_MAX;

enum class ActiveTextBindingKind {
    Default,
    Material,
};

ShaderUniformValue to_shader_uniform_value(const core::RichTextMaterialValue& value)
{
    return std::visit(
        [](const auto& item) -> ShaderUniformValue {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, core::RichTextMaterialColor>)
                return ShaderColor{item.r, item.g, item.b, item.a};
            else
                return item;
        },
        value);
}

struct ActiveTextBatchKey {
    ActiveTextBindingKind kind = ActiveTextBindingKind::Default;
    uint16_t page = 0;
    std::string material_id;
    std::vector<MaterialUniformOverride> material_overrides;
    std::vector<MaterialTextureOverride> material_texture_overrides;
    ActiveTextStyleVisual style{};
    bool shadow = false;

    [[nodiscard]] friend bool operator==(const ActiveTextBatchKey&,
                                         const ActiveTextBatchKey&) = default;
};

constexpr std::array<const char*, 4> kTextStyleUniformNames = {
    "u_textStyleOutline", "u_textStyleShadow", "u_textStyleGlow", "u_textStyleParams"};

std::array<std::array<float, 4>, 4> pack_text_style(const ActiveTextBatchKey& key)
{
    const auto pack_color = [](Color color) -> std::array<float, 4> {
        return {color.r, color.g, color.b, color.a};
    };
    const auto& style = key.style;
    return {pack_color(style.outline), pack_color(style.shadow), pack_color(style.glow),
            std::array<float, 4>{
                std::clamp(style.outline_size, 0.0f, 6.0f),
                std::clamp(style.glow_radius, 0.0f, 6.0f), std::max(style.glow_intensity, 0.0f),
                key.shadow ? 1.0f + std::clamp(style.shadow_softness, 0.0f, 6.0f) : 0.0f}};
}

bool has_sdf_style(const ActiveTextStyleVisual& style)
{
    return style.outline_size > 0.0f || style.shadow.a > 0.0f || style.glow_radius > 0.0f;
}

struct ActiveTextDrawBatch {
    ActiveTextBatchKey key;
    std::unique_ptr<QuadCommand> icon;
    std::vector<TextVertex> vertices;
    std::vector<uint16_t> indices;
};

float effective_alpha(const TextStyle& style)
{
    return std::clamp(style.color.a * style.alpha, 0.0f, 1.0f);
}

bool has_font_style(unsigned int style, unsigned int flag) noexcept { return (style & flag) != 0; }

Vec2 transform_point(Vec2 point, Vec2 origin, const Transform2D& transform)
{
    const float local_x = (point.x - origin.x) * transform.scale.x;
    const float local_y = (point.y - origin.y) * transform.scale.y;
    const float c = std::cos(transform.rotation_radians);
    const float s = std::sin(transform.rotation_radians);
    return {
        origin.x + transform.position.x + local_x * c - local_y * s,
        origin.y + transform.position.y + local_x * s + local_y * c,
    };
}

class BgfxTextRenderer {
public:
    explicit BgfxTextRenderer(const assets::AssetManager& assets)
        : m_assets(assets), m_text(assets), m_atlas(m_text)
    {
    }
    bool initialize();
    void shutdown();
    void begin_frame();
    FontHandle load_font(const FontDesc& desc) { return m_text.load_font(desc); }
    FontFamilyHandle register_font_family(const FontFamilyDesc& desc)
    {
        return m_text.register_font_family(desc);
    }
    ResolvedFont resolve_font(std::string_view alias, uint32_t style) const
    {
        return m_text.resolve_font(alias, style);
    }
    void resize(const PresentationMetrics& presentation) { m_presentation = presentation; }
    void set_standard_inputs(ShaderStandardInputs inputs) { m_standard_inputs = inputs; }
    TextLayout layout_text(const Text& text) const
    {
        return m_text.layout_text(text, effective_scale());
    }
    TextLayout layout_text(const StyledText& text) const
    {
        return m_text.layout_text(text, effective_scale());
    }
    TextLayout layout_text(const StyledText& text, float raster_scale) const
    {
        return m_text.layout_text(text, raster_scale);
    }
    TextMetrics measure(const Text& text) const
    {
        return m_text.layout_text(text, effective_scale()).metrics;
    }
    TextMetrics measure(FontHandle font, std::string_view value, float size) const;
    void draw_text(const Text& text, bool viewport_local_target)
    {
        draw_text(m_text.layout_text(text, effective_scale()), viewport_local_target);
    }
    void draw_text(const TextLayout& layout, bool viewport_local_target);
    std::optional<PreparedStageTextDraw> prepare_active_text(
        const ActiveTextLayout& layout, FontHandle font, const ShaderMaterialProject* materials,
        bgfx_backend::BgfxMaterialBinder* material_binder,
        const bgfx_backend::GeometrySubmission& geometry, bool viewport_local_target,
        const StageTextPaint* stage = nullptr, bool validation_only = false,
        bgfx_backend::DirectCanvasArena* reserved = nullptr,
        std::optional<StageTextRasterTarget> target = std::nullopt);

private:
    const CachedGlyph* ensure_glyph(const PositionedGlyph& glyph, uint8_t phase, bool requires_sdf)
    {
        const auto mode = text::select_glyph_raster_mode(glyph.raster_pixel_size, requires_sdf);
        return m_atlas.ensure(glyph.font, glyph.glyph_id,
                              {glyph.raster_pixel_size, glyph.synthetic_font_style, mode, phase});
    }
    struct GlyphOrigin {
        float x = 0.0f;
        uint8_t phase = 0;
    };
    GlyphOrigin glyph_origin(float x, float logical_size, bool requires_sdf,
                             bool viewport_local_target) const
    {
        const float display_scale = reference_to_ui_raster_scale().x;
        if (text::select_glyph_raster_mode(logical_size * effective_scale(), requires_sdf) !=
                text::GlyphRasterMode::Grayscale ||
            !std::isfinite(display_scale) || display_scale <= 0.0f)
            return {x, 0};
        const float physical_x =
            reference_to_text_target_raster({x, 0.0f, 0.0f, 0.0f}, viewport_local_target).x;
        if (!std::isfinite(physical_x))
            return {x, 0};
        return {x - (physical_x - std::floor(physical_x)) / display_scale,
                text::physical_subpixel_phase(physical_x)};
    }
    AxisScale reference_to_ui_raster_scale() const
    {
        return {
            static_cast<float>(m_presentation.ui_raster.size.width) /
                m_presentation.reference.size.width,
            static_cast<float>(m_presentation.ui_raster.size.height) /
                m_presentation.reference.size.height,
        };
    }
    Rect reference_to_text_target_raster(Rect bounds, bool viewport_local_target) const
    {
        const PresentationTransform transform(m_presentation);
        return viewport_local_target ? transform.reference_to_native_ui_raster(bounds)
                                     : transform.reference_to_host_framebuffer(bounds);
    }
    IntegerSize text_target_raster_size(bool viewport_local_target) const
    {
        return viewport_local_target ? m_presentation.ui_raster.size
                                     : m_presentation.host.framebuffer_size;
    }
    float effective_scale() const
    {
        const AxisScale scale = reference_to_ui_raster_scale();
        return std::max(scale.x, scale.y);
    }

    const assets::AssetManager& m_assets;
    text::TextEngine m_text;
    std::unique_ptr<text::TextFontAssetLoader> m_font_loader;
    PresentationMetrics m_presentation{};
    ShaderStandardInputs m_standard_inputs{};
    bgfx_backend::BgfxGlyphAtlas m_atlas;
    bgfx::ProgramHandle m_program = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle m_sampler = BGFX_INVALID_HANDLE;
    std::array<bgfx::UniformHandle, 4> m_style_uniforms = {
        {BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE}};
    bgfx::UniformHandle m_output_pipeline_uniform = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle m_decoration_texture = BGFX_INVALID_HANDLE;
    ShaderMaterialProject m_builtin_active_text_materials =
        make_builtin_active_text_material_project();
    std::unordered_set<std::string> m_active_text_diagnostics;
};

bool BgfxTextRenderer::initialize()
{
    if (!m_text.valid()) {
        return false;
    }
    m_program =
        bgfx_backend::BgfxShaderLoader(m_assets).load_program(bgfx_backend::SystemShader::Text);
    if (!bgfx::isValid(m_program)) {
        return false;
    }
    m_sampler = bgfx::createUniform("s_textAtlas", bgfx::UniformType::Sampler);
    if (!bgfx::isValid(m_sampler))
        return false;
    for (size_t i = 0; i < m_style_uniforms.size(); ++i) {
        m_style_uniforms[i] =
            bgfx::createUniform(kTextStyleUniformNames[i], bgfx::UniformType::Vec4);
        if (!bgfx::isValid(m_style_uniforms[i]))
            return false;
    }
    m_output_pipeline_uniform = bgfx::createUniform("u_outputPipeline", bgfx::UniformType::Vec4);
    if (!bgfx::isValid(m_output_pipeline_uniform))
        return false;
    constexpr uint8_t white = 0xffu;
    m_decoration_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::R8,
                                                 BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                                 bgfx::copy(&white, sizeof(white)));
    if (!bgfx::isValid(m_decoration_texture))
        return false;
    m_font_loader = std::make_unique<text::TextFontAssetLoader>(m_assets, m_text);
    m_assets.bind_font_loader(m_font_loader.get());
    return true;
}

void BgfxTextRenderer::shutdown()
{
    m_font_loader.reset();
    m_atlas.clear();
    if (bgfx::isValid(m_decoration_texture))
        bgfx::destroy(m_decoration_texture);
    m_decoration_texture = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(m_sampler)) {
        bgfx::destroy(m_sampler);
    }
    for (auto& uniform : m_style_uniforms) {
        if (bgfx::isValid(uniform))
            bgfx::destroy(uniform);
        uniform = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(m_output_pipeline_uniform))
        bgfx::destroy(m_output_pipeline_uniform);
    m_output_pipeline_uniform = BGFX_INVALID_HANDLE;
    if (bgfx::isValid(m_program)) {
        bgfx::destroy(m_program);
    }
    m_sampler = BGFX_INVALID_HANDLE;
    m_program = BGFX_INVALID_HANDLE;
}

TextMetrics BgfxTextRenderer::measure(FontHandle font, std::string_view value, float size) const
{
    Text text;
    text.font = font;
    text.value = std::string(value);
    text.style.size = size;
    text.wrap = TextWrap::NoWrap;
    return m_text.layout_text(text, effective_scale()).metrics;
}

void BgfxTextRenderer::begin_frame() { m_atlas.begin_frame(); }

void BgfxTextRenderer::draw_text(const TextLayout& layout, bool viewport_local_target)
{
    if (!bgfx::isValid(m_program) || layout.lines.empty()) {
        return;
    }
    const auto pipeline_state = bgfx_backend::material_pipeline_state(ShaderRole::ActiveText);
    if (!pipeline_state)
        return;

    std::vector<std::vector<TextVertex>> page_vertices(m_atlas.slot_count() + 1);
    std::vector<std::vector<uint16_t>> page_indices(m_atlas.slot_count() + 1);
    const Color color = layout.style.color;
    const float alpha = effective_alpha(layout.style);
    const Vec2 origin{layout.bounds.x, layout.bounds.y};
    const bool transformed = layout.transform.scale.x != 1.0f || layout.transform.scale.y != 1.0f ||
                             layout.transform.rotation_radians != 0.0f;

    for (const auto& line : layout.lines) {
        for (const auto& run : line.visual_runs) {
            for (const auto& positioned : run.glyphs) {
                if (positioned.is_icon)
                    continue;
                const auto placement = glyph_origin(
                    positioned.position.x + positioned.offset.x + layout.transform.position.x,
                    positioned.logical_pixel_size, transformed, viewport_local_target);
                const CachedGlyph* glyph = ensure_glyph(positioned, placement.phase, transformed);
                const float glyph_scale =
                    glyph && positioned.logical_pixel_size > 0.0f
                        ? glyph->raster_pixel_size / positioned.logical_pixel_size
                        : effective_scale();
                const float inv_glyph_scale = 1.0f / std::max(glyph_scale, 0.0001f);
                const float glyph_width = glyph ? glyph->width * inv_glyph_scale : 0.0f;
                const float glyph_height = glyph ? glyph->height * inv_glyph_scale : 0.0f;
                const float glyph_bearing_x = glyph ? glyph->bearing_x * inv_glyph_scale : 0.0f;
                const float glyph_bearing_y = glyph ? glyph->bearing_y * inv_glyph_scale : 0.0f;
                if (!glyph || glyph_width <= 0.0f || glyph_height <= 0.0f) {
                    continue;
                }
                if (page_vertices.size() <= glyph->page) {
                    page_vertices.resize(static_cast<size_t>(glyph->page) + 1u);
                    page_indices.resize(static_cast<size_t>(glyph->page) + 1u);
                }
                auto& vertices = page_vertices[glyph->page];
                auto& indices = page_indices[glyph->page];
                if (vertices.size() > std::numeric_limits<uint16_t>::max() - 4u) {
                    continue;
                }

                const float x0 = placement.x - layout.transform.position.x + glyph_bearing_x;
                const float y0 = positioned.position.y + positioned.offset.y - glyph_bearing_y;
                const float x1 = x0 + glyph_width;
                const float y1 = y0 + glyph_height;
                const uint16_t base = static_cast<uint16_t>(vertices.size());
                const Vec2 p0 = transform_point({x0, y0}, origin, layout.transform);
                const Vec2 p1 = transform_point({x1, y0}, origin, layout.transform);
                const Vec2 p2 = transform_point({x1, y1}, origin, layout.transform);
                const Vec2 p3 = transform_point({x0, y1}, origin, layout.transform);
                vertices.push_back(
                    {p0.x, p0.y, glyph->u0, glyph->v0, color.r, color.g, color.b, alpha});
                vertices.push_back(
                    {p1.x, p1.y, glyph->u1, glyph->v0, color.r, color.g, color.b, alpha});
                vertices.push_back(
                    {p2.x, p2.y, glyph->u1, glyph->v1, color.r, color.g, color.b, alpha});
                vertices.push_back(
                    {p3.x, p3.y, glyph->u0, glyph->v1, color.r, color.g, color.b, alpha});
                set_quad_metadata(vertices, positioned.position.y, glyph->sdf_px_range);
                indices.insert(indices.end(),
                               {base, static_cast<uint16_t>(base + 1),
                                static_cast<uint16_t>(base + 2), base,
                                static_cast<uint16_t>(base + 2), static_cast<uint16_t>(base + 3)});
            }
        }
    }
    const auto vertex_layout = bgfx_backend::active_text_vertex_layout();

    const Rect physical_bounds =
        reference_to_text_target_raster(layout.bounds, viewport_local_target);
    const IntegerSize target_size = text_target_raster_size(viewport_local_target);
    const RasterScissor raster_scissor = RasterizationPolicy::clip_scissor(
        RasterizationPolicy::contain_transformed_scissor(physical_bounds), target_size.width,
        target_size.height);
    const uint16_t scissor = (layout.bounds.width > 0.0f && layout.bounds.height > 0.0f)
                                 ? bgfx::setScissor(static_cast<uint16_t>(raster_scissor.x),
                                                    static_cast<uint16_t>(raster_scissor.y),
                                                    static_cast<uint16_t>(raster_scissor.width),
                                                    static_cast<uint16_t>(raster_scissor.height))
                                 : UINT16_MAX;

    for (size_t page_index = 0; page_index < page_vertices.size(); ++page_index) {
        const auto& vertices = page_vertices[page_index];
        const auto& indices = page_indices[page_index];
        if (vertices.empty() || indices.empty() || !bgfx::isValid(m_atlas.texture(page_index))) {
            continue;
        }
        bgfx::TransientVertexBuffer tvb;
        bgfx::TransientIndexBuffer tib;
        if (!bgfx::allocTransientBuffers(&tvb, vertex_layout,
                                         static_cast<uint32_t>(vertices.size()), &tib,
                                         static_cast<uint32_t>(indices.size()))) {
            continue;
        }
        std::memcpy(tvb.data, vertices.data(), vertices.size() * sizeof(TextVertex));
        std::memcpy(tib.data, indices.data(), indices.size() * sizeof(uint16_t));
        if (scissor != UINT16_MAX) {
            bgfx::setScissor(scissor);
        }
        const float identity[16] = {
            1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
        };
        bgfx::setTransform(identity);
        bgfx::setTexture(0, m_sampler, m_atlas.texture(page_index));
        constexpr std::array<float, 4> neutral_style{};
        for (const auto uniform : m_style_uniforms)
            bgfx::setUniform(uniform, neutral_style.data());
        bgfx::setVertexBuffer(0, &tvb);
        bgfx::setIndexBuffer(&tib);
        bgfx::setState(*pipeline_state);
        bgfx::submit(bgfx_backend::ViewTextLab, m_program);
    }
}

std::optional<PreparedStageTextDraw> BgfxTextRenderer::prepare_active_text(
    const ActiveTextLayout& layout, FontHandle font, const ShaderMaterialProject* materials,
    bgfx_backend::BgfxMaterialBinder* material_binder,
    const bgfx_backend::GeometrySubmission& geometry, bool viewport_local_target,
    const StageTextPaint* stage, bool validation_only, bgfx_backend::DirectCanvasArena* reserved,
    std::optional<StageTextRasterTarget> target)
{
    if (!bgfx::isValid(m_program) || material_binder == nullptr) {
        return std::nullopt;
    }
    const auto pipeline_state = bgfx_backend::material_pipeline_state(ShaderRole::ActiveText);
    if (!pipeline_state)
        return std::nullopt;

    std::vector<ActiveTextDrawBatch> batches;
    std::vector<ActiveTextDrawBatch> shadow_batches;
    std::vector<ActiveTextDrawBatch> decorations;
    bool missing_glyph = false;

    const auto binding_key_for = [&](const ActiveTextGlyphVisual& glyph, uint16_t page,
                                     bool shadow) {
        ActiveTextBatchKey key;
        key.page = page;
        key.shadow = shadow;
        if (page != kDecorationPage)
            key.style = glyph.text_style;
        // Both passes share the same vertex deformation and reveal effect.
        // Only the renderer-owned style pass selector differs.
        if (!glyph.material_id.empty()) {
            key.kind = ActiveTextBindingKind::Material;
            key.material_id = glyph.material_id;
            key.material_texture_overrides = glyph.material_texture_overrides;
            key.material_overrides.reserve(glyph.material_overrides.size());
            for (const auto& override_value : glyph.material_overrides) {
                key.material_overrides.push_back(MaterialUniformOverride{
                    override_value.name, to_shader_uniform_value(override_value.value)});
            }
        }
        return key;
    };

    const auto batch_for = [&](const ActiveTextGlyphVisual& visual, uint16_t page,
                               bool shadow = false) -> ActiveTextDrawBatch& {
        auto& target_batches = shadow                    ? shadow_batches
                               : page == kDecorationPage ? decorations
                                                         : batches;
        const ActiveTextBatchKey key = binding_key_for(visual, page, shadow);
        if (!target_batches.empty() && !target_batches.back().icon &&
            target_batches.back().key == key &&
            target_batches.back().vertices.size() <= std::numeric_limits<uint16_t>::max() - 4u) {
            return target_batches.back();
        }
        ActiveTextDrawBatch batch;
        batch.key = key;
        target_batches.push_back(std::move(batch));
        return target_batches.back();
    };

    const auto append_positioned_glyph = [&](const ActiveTextGlyphVisual& visual,
                                             PositionedGlyph positioned) {
        // ActiveText shaping and rasterization use this same TextEngine, so the font handle and
        // glyph index are guaranteed to refer to the same authoritative face registry.
        const bool transformed =
            stage &&
            (stage->world_depth || std::abs(stage->transform[0] - 1.0f) > 1e-5f ||
             std::abs(stage->transform[5] - 1.0f) > 1e-5f ||
             std::abs(stage->transform[1]) > 1e-5f || std::abs(stage->transform[4]) > 1e-5f);
        const bool requires_sdf = transformed || visual.scale != 1.0f ||
                                  !visual.material_id.empty() || has_sdf_style(visual.text_style);
        GlyphOrigin placement{positioned.position.x + positioned.offset.x, 0};
        if (stage && !transformed) {
            // Stage shaping is retained in reference coordinates at scale 1.
            // Rasterize eligible labels at the actual Canvas target density,
            // including the projected translation in the physical X phase.
            const auto sx = target
                                ? static_cast<float>(target->extent.width) / target->viewport.width
                                : static_cast<float>(m_presentation.world_raster.size.width) /
                                      m_presentation.reference.size.width;
            const auto sy =
                target ? static_cast<float>(target->extent.height) / target->viewport.height
                       : static_cast<float>(m_presentation.world_raster.size.height) /
                             m_presentation.reference.size.height;
            if (std::isfinite(sx) && std::isfinite(sy) && sx > 0 && sy > 0) {
                positioned.raster_pixel_size = static_cast<float>(text::normalize_raster_pixel_size(
                    positioned.logical_pixel_size * std::max(sx, sy)));
                if (text::select_glyph_raster_mode(positioned.raster_pixel_size, requires_sdf) ==
                    text::GlyphRasterMode::Grayscale) {
                    const float physical_x = (placement.x + stage->transform[12] -
                                              (target ? target->viewport.x : 0.0f)) *
                                             sx;
                    if (std::isfinite(physical_x)) {
                        placement.phase = text::physical_subpixel_phase(physical_x);
                        placement.x -= (physical_x - std::floor(physical_x)) / sx;
                    }
                }
            }
        } else if (!stage) {
            placement = glyph_origin(placement.x, positioned.logical_pixel_size, requires_sdf,
                                     viewport_local_target);
        }
        const CachedGlyph* glyph = ensure_glyph(positioned, placement.phase, requires_sdf);
        if (!glyph && stage) {
            // Empty glyphs (spaces) need no atlas allocation. A visible glyph
            // that could not acquire coverage must reject candidate admission.
            const auto bitmap = m_text.rasterize_glyph(
                positioned.font, positioned.glyph_id,
                {positioned.raster_pixel_size, positioned.synthetic_font_style,
                 text::select_glyph_raster_mode(positioned.raster_pixel_size, requires_sdf),
                 placement.phase});
            missing_glyph |= !bitmap || (bitmap->width > 0 && bitmap->height > 0);
        }
        const float glyph_scale = glyph && positioned.logical_pixel_size > 0.0f
                                      ? glyph->raster_pixel_size / positioned.logical_pixel_size
                                      : effective_scale();
        const float inv_glyph_scale = 1.0f / std::max(glyph_scale, 0.0001f);
        const float visual_scale = std::max(visual.scale, 0.0001f);
        const float base_width = glyph ? glyph->width * inv_glyph_scale : 0.0f;
        const float base_height = glyph ? glyph->height * inv_glyph_scale : 0.0f;
        const float glyph_width = base_width * visual_scale;
        const float glyph_height = base_height * visual_scale;
        const float glyph_bearing_x = glyph ? glyph->bearing_x * inv_glyph_scale : 0.0f;
        const float glyph_bearing_y = glyph ? glyph->bearing_y * inv_glyph_scale : 0.0f;
        if (!glyph || glyph_width <= 0.0f || glyph_height <= 0.0f) {
            return;
        }
        auto& batch = batch_for(visual, glyph->page);
        auto& vertices = batch.vertices;
        auto& indices = batch.indices;
        if (vertices.size() > std::numeric_limits<uint16_t>::max() - 4u) {
            return;
        }

        const float base_x0 = placement.x + glyph_bearing_x;
        const float base_y0 = positioned.position.y + positioned.offset.y - glyph_bearing_y;
        const float pivot_x = base_x0 + base_width * 0.5f;
        const float pivot_y = base_y0 + base_height * 0.5f;
        const float x0 = pivot_x + (base_x0 - pivot_x) * visual_scale;
        const float y0 = pivot_y + (base_y0 - pivot_y) * visual_scale;
        const float x1 = x0 + glyph_width;
        const float y1 = y0 + glyph_height;
        const Color color = visual.diff ? Color::from_rgba8(255, 214, 92) : visual.color;
        const float alpha = std::clamp(visual.alpha * color.a, 0.0f, 1.0f);
        const uint16_t base = static_cast<uint16_t>(vertices.size());
        vertices.push_back({x0, y0, glyph->u0, glyph->v0, color.r, color.g, color.b, alpha});
        vertices.push_back({x1, y0, glyph->u1, glyph->v0, color.r, color.g, color.b, alpha});
        vertices.push_back({x1, y1, glyph->u1, glyph->v1, color.r, color.g, color.b, alpha});
        vertices.push_back({x0, y1, glyph->u0, glyph->v1, color.r, color.g, color.b, alpha});
        set_quad_metadata(vertices, positioned.position.y, glyph->sdf_px_range,
                          static_cast<float>(visual.cluster_index), visual.normalized_cluster_index,
                          static_cast<float>(visual.line_index), visual.glyph_reveal_progress);
        indices.insert(indices.end(),
                       {base, static_cast<uint16_t>(base + 1), static_cast<uint16_t>(base + 2),
                        base, static_cast<uint16_t>(base + 2), static_cast<uint16_t>(base + 3)});
        if (visual.text_style.shadow.a > 0.0f) {
            auto& shadow = batch_for(visual, glyph->page, true);
            const auto shadow_base = static_cast<uint16_t>(shadow.vertices.size());
            for (size_t i = base; i < vertices.size(); ++i) {
                auto vertex = vertices[i];
                vertex.x += visual.text_style.shadow_offset.x;
                vertex.y += visual.text_style.shadow_offset.y;
                shadow.vertices.push_back(vertex);
            }
            shadow.indices.insert(shadow.indices.end(),
                                  {shadow_base, static_cast<uint16_t>(shadow_base + 1),
                                   static_cast<uint16_t>(shadow_base + 2), shadow_base,
                                   static_cast<uint16_t>(shadow_base + 2),
                                   static_cast<uint16_t>(shadow_base + 3)});
        }
    };

    const auto append_decorations = [&](const ActiveTextGlyphVisual& visual,
                                        const PositionedGlyph& positioned) {
        if (!has_font_style(visual.font_style, core::FontUnderlined) &&
            !has_font_style(visual.font_style, core::FontStrikeThrough)) {
            return;
        }
        const float scale = std::max(visual.scale, 0.0001f);
        const float advance_width = positioned.advance.x * scale;
        if (advance_width <= 0.0f)
            return;
        const auto metrics = m_text.metrics(positioned.font, positioned.raster_pixel_size);
        const float logical_per_pixel =
            positioned.logical_pixel_size / std::max(positioned.raster_pixel_size, 1.0f);
        const float x0 = positioned.position.x;
        const float baseline = positioned.position.y;
        const auto append_decoration = [&](float position, float thickness) {
            const float height = thickness * logical_per_pixel * scale;
            if (height <= 0.0f)
                return;
            const float y0 = baseline - position * logical_per_pixel * scale - height * 0.5f;
            const float x1 = x0 + advance_width;
            const float y1 = y0 + height;
            auto& batch = batch_for(visual, kDecorationPage);
            auto& vertices = batch.vertices;
            if (vertices.size() > std::numeric_limits<uint16_t>::max() - 4u)
                return;
            const Color color = visual.diff ? Color::from_rgba8(255, 214, 92) : visual.color;
            const float alpha = std::clamp(visual.alpha * color.a, 0.0f, 1.0f);
            const uint16_t base = static_cast<uint16_t>(vertices.size());
            vertices.push_back({x0, y0, 0.5f, 0.5f, color.r, color.g, color.b, alpha});
            vertices.push_back({x1, y0, 0.5f, 0.5f, color.r, color.g, color.b, alpha});
            vertices.push_back({x1, y1, 0.5f, 0.5f, color.r, color.g, color.b, alpha});
            vertices.push_back({x0, y1, 0.5f, 0.5f, color.r, color.g, color.b, alpha});
            set_quad_metadata(vertices, baseline, 0.0f, static_cast<float>(visual.cluster_index),
                              visual.normalized_cluster_index,
                              static_cast<float>(visual.line_index), visual.glyph_reveal_progress);
            batch.indices.insert(batch.indices.end(), {base, static_cast<uint16_t>(base + 1),
                                                       static_cast<uint16_t>(base + 2), base,
                                                       static_cast<uint16_t>(base + 2),
                                                       static_cast<uint16_t>(base + 3)});
        };
        if (has_font_style(visual.font_style, core::FontUnderlined)) {
            append_decoration(metrics.underline_position, metrics.underline_thickness);
        }
        if (has_font_style(visual.font_style, core::FontStrikeThrough)) {
            append_decoration(metrics.strike_position, metrics.strike_thickness);
        }
    };

    for (const auto& original : layout.glyphs) {
        auto glyph = original;
        if (stage) {
            glyph.glyph_reveal_progress =
                stage->source_range_reveal
                    ? active_text_source_reveal(stage->reveal, layout.source_grapheme_count,
                                                glyph.source_grapheme_begin,
                                                glyph.source_grapheme_end)
                    : active_text_cluster_reveal(stage->reveal, stage->feather,
                                                 layout.logical_cluster_count, glyph.cluster_index);
            glyph.alpha *= stage->opacity;
        }
        if (glyph.glyph_reveal_progress <= 0.0f)
            continue;
        if (glyph.icon) {
            if (stage) {
                if (!stage->material_resources)
                    return std::nullopt;
                const auto lease = stage->material_resources->icons.find(glyph.icon->asset_id);
                if (lease == stage->material_resources->icons.end() ||
                    lease->second->handle != glyph.icon->texture.handle ||
                    !glyph.icon->texture.valid())
                    return std::nullopt;
                lease->second.mark_used_on_owner();
            }
            Color tint = glyph.icon->tint;
            tint.a *= glyph.alpha * glyph.glyph_reveal_progress;
            if (glyph.icon->texture.valid() && tint.a > 0) {
                auto& batch = batches.emplace_back();
                auto& command = batch.icon;
                command = std::make_unique<QuadCommand>();
                command->rect = glyph.bounds;
                command->color = tint;
                command->texture = glyph.icon->texture;
                command->texture_sampler = glyph.icon->sampler;
                // Use the text arena's vertex layout for straight-RGBA quads too.
                // The quad shader reads only position, UV and color.
                const auto& rect = glyph.bounds;
                const auto x = rect.x, y = rect.y;
                const auto right = x + rect.width, bottom = y + rect.height;
                batch.vertices = {{x, y, 0, 0, tint.r, tint.g, tint.b, tint.a},
                                  {right, y, 1, 0, tint.r, tint.g, tint.b, tint.a},
                                  {right, bottom, 1, 1, tint.r, tint.g, tint.b, tint.a},
                                  {x, bottom, 0, 1, tint.r, tint.g, tint.b, tint.a}};
                batch.indices = {0, 1, 2, 0, 2, 3};
            }
            if (glyph.has_shaped_glyph)
                append_decorations(glyph, glyph.shaped_glyph);
            continue;
        }
        if (glyph.has_shaped_glyph) {
            append_positioned_glyph(glyph, glyph.shaped_glyph);
            append_decorations(glyph, glyph.shaped_glyph);
            continue;
        }

        if (stage)
            return std::nullopt;
        StyledText text;
        text.value = glyph.text;
        text.bounds = glyph.bounds;
        TextSpan span;
        span.source_byte_end = static_cast<uint32_t>(glyph.text.size());
        span.font_alias = glyph.font_alias;
        span.font_style = glyph.font_style;
        span.size = std::max(glyph.bounds.height / 1.2f, 1.0f);
        text.spans.push_back(std::move(span));
        text.wrap = TextWrap::NoWrap;
        auto shaped = m_text.layout_text(text, effective_scale());
        for (const auto& line : shaped.lines) {
            for (const auto& run : line.visual_runs) {
                for (const auto& positioned : run.glyphs) {
                    append_positioned_glyph(glyph, positioned);
                    append_decorations(glyph, positioned);
                }
            }
        }
    }

    if (missing_glyph)
        return std::nullopt;
    if (!stage && layout.prompt.visible && layout.prompt.alpha > 0.0f) {
        ActiveTextGlyphVisual prompt_visual;
        prompt_visual.text = std::string(1, layout.prompt.page_break ? 'v' : '>');
        prompt_visual.bounds = layout.prompt.bounds;
        prompt_visual.color = Color::from_rgba8(255, 228, 128);
        prompt_visual.alpha = std::clamp(layout.prompt.alpha, 0.0f, 1.0f);
        prompt_visual.font_size = static_cast<unsigned int>(
            std::max(std::round(std::max(layout.prompt.bounds.height, 1.0f)), 1.0f));

        Text text;
        text.value = prompt_visual.text;
        text.font = font;
        text.bounds = prompt_visual.bounds;
        text.style.size = std::max(layout.prompt.bounds.height, 1.0f);
        text.style.color = prompt_visual.color;
        text.style.alpha = prompt_visual.alpha;
        text.wrap = TextWrap::NoWrap;
        auto shaped = m_text.layout_text(text, effective_scale());
        for (const auto& line : shaped.lines) {
            for (const auto& run : line.visual_runs) {
                for (const auto& positioned : run.glyphs) {
                    append_positioned_glyph(prompt_visual, positioned);
                }
            }
        }
    }

    const auto vertex_layout = bgfx_backend::active_text_vertex_layout();

    const Rect physical_bounds =
        reference_to_text_target_raster(layout.bounds, viewport_local_target);
    const IntegerSize target_size = text_target_raster_size(viewport_local_target);
    const RasterScissor raster_scissor = RasterizationPolicy::clip_scissor(
        RasterizationPolicy::contain_transformed_scissor(physical_bounds), target_size.width,
        target_size.height);
    const auto default_clip = !stage && layout.bounds.width > 0.0f && layout.bounds.height > 0.0f
                                  ? std::optional{raster_scissor}
                                  : std::nullopt;

    const auto log_diagnostics = [&](const std::string& key_prefix,
                                     const std::vector<ShaderProgramDiagnostic>& diagnostics) {
        for (const auto& diagnostic : diagnostics) {
            const std::string key =
                key_prefix + ":" + diagnostic.context + ":" + diagnostic.message;
            if (m_active_text_diagnostics.insert(key).second) {
                std::fprintf(stderr,
                             "[active_text] Material path fell back to default ActiveText "
                             "Material: %s: %s\n",
                             diagnostic.context.c_str(), diagnostic.message.c_str());
            }
        }
    };

    const auto resolve_batch_program = [&](const ActiveTextDrawBatch& batch,
                                           bgfx::TextureHandle atlas,
                                           bgfx_backend::PreparedMaterialBindings& prepared) {
        const auto bind_inputs = bgfx_backend::BgfxMaterialBindInputs{
            .role = ShaderRole::ActiveText,
            .quad_command = nullptr,
            .occurrence_uniform_overrides = batch.key.material_overrides,
            .occurrence_texture_overrides = batch.key.material_texture_overrides,
            .glyph_atlas = atlas,
            .standard_inputs = m_standard_inputs,
            .first_texture_stage = 0,
            .prepared = &prepared,
            .text_style_uniforms = pack_text_style(batch.key),
        };
        if (batch.key.kind == ActiveTextBindingKind::Material && (materials || stage)) {
            const auto parsed = parse_material_id(batch.key.material_id);
            if (parsed.ok()) {
                std::vector<ShaderProgramDiagnostic> diagnostics;
                const auto bound =
                    stage
                        ? (stage->material_resources ? material_binder->bind_stage_text_material(
                                                           materials, *parsed.id, bind_inputs,
                                                           *stage->material_resources, &diagnostics)
                                                     : bgfx_backend::BgfxMaterialBindResult{})
                        : material_binder->bind_material(*materials, *parsed.id, bind_inputs,
                                                         &diagnostics);
                log_diagnostics("mat:" + batch.key.material_id, diagnostics);
                if (bound.ok && bgfx::isValid(bound.program))
                    return bound.program;
            } else if (m_active_text_diagnostics.insert("mat:" + batch.key.material_id).second) {
                std::fprintf(stderr,
                             "[active_text] invalid Material id '%s'; using default ActiveText "
                             "Material\n",
                             batch.key.material_id.c_str());
            }
        }

        if (stage && batch.key.kind == ActiveTextBindingKind::Material)
            return bgfx::ProgramHandle{bgfx::kInvalidHandle};
        prepared = {};

        std::vector<ShaderProgramDiagnostic> diagnostics;
        const auto fallback = material_binder->bind_system_material(
            m_builtin_active_text_materials,
            MaterialId(std::string(builtin_active_text_material_id)), m_program, bind_inputs,
            &diagnostics);
        log_diagnostics("default", diagnostics);
        return fallback.ok ? fallback.program : bgfx::ProgramHandle{bgfx::kInvalidHandle};
    };

    struct Draw {
        bgfx::TransientVertexBuffer vertices;
        bgfx::TransientIndexBuffer indices;
        bgfx::ProgramHandle program;
        bgfx_backend::PreparedMaterialBindings bindings;
        std::uint32_t first_quad;
        std::uint32_t quads;
    };
    std::vector<Draw> draws;
    const auto prepare_batches = [&](const std::vector<ActiveTextDrawBatch>& ordered_batches) {
        for (const auto& batch : ordered_batches) {
            const auto& vertices = batch.vertices;
            const auto& indices = batch.indices;
            if (vertices.empty() || indices.empty()) {
                continue;
            }
            bgfx_backend::PreparedMaterialBindings bindings;
            bgfx::ProgramHandle program{bgfx::kInvalidHandle};
            if (batch.icon) {
                if (!geometry.bind_straight_quad(*batch.icon, program, bindings)) {
                    if (stage)
                        return false;
                    continue;
                }
            } else {
                const size_t page_index = batch.key.page;
                const bgfx::TextureHandle atlas = page_index == kDecorationPage
                                                      ? m_decoration_texture
                                                      : m_atlas.texture(page_index);
                if (!bgfx::isValid(atlas)) {
                    if (stage)
                        return false;
                    continue;
                }
                program = resolve_batch_program(batch, atlas, bindings);
            }
            if (!bgfx::isValid(program)) {
                if (stage)
                    return false;
                continue;
            }
            // Admission warms the complete shaped layout and captures its exact
            // Material resources without consuming transient draw buffers.
            if (validation_only)
                continue;
            const auto quads = static_cast<std::uint32_t>(vertices.size() / 4);
            if (reserved) {
                // Each batch consists of independent quads. Split at arena
                // chunk boundaries and rebase the local 16-bit indices.
                std::uint32_t first = 0;
                while (first < quads) {
                    const auto slice = reserved->take(quads - first);
                    if (!slice)
                        return false;
                    auto* dst_vertices =
                        reinterpret_cast<TextVertex*>(slice->vertices.data) + slice->first_quad * 4;
                    auto* dst_indices = reinterpret_cast<std::uint16_t*>(slice->indices.data) +
                                        slice->first_quad * 6;
                    std::memcpy(dst_vertices, vertices.data() + first * 4,
                                slice->quads * 4 * sizeof(TextVertex));
                    for (std::uint32_t i = 0; i < slice->quads * 6; ++i)
                        dst_indices[i] =
                            static_cast<std::uint16_t>(indices[first * 6 + i] - first * 4);
                    draws.push_back({slice->vertices, slice->indices, program, bindings,
                                     slice->first_quad, slice->quads});
                    first += slice->quads;
                }
                continue;
            }
            bgfx::TransientVertexBuffer tvb;
            bgfx::TransientIndexBuffer tib;
            if (!bgfx::allocTransientBuffers(&tvb, vertex_layout,
                                             static_cast<uint32_t>(vertices.size()), &tib,
                                             static_cast<uint32_t>(indices.size()))) {
                if (stage)
                    return false;
                continue;
            }
            std::memcpy(tvb.data, vertices.data(), vertices.size() * sizeof(TextVertex));
            std::memcpy(tib.data, indices.data(), indices.size() * sizeof(uint16_t));
            draws.push_back({tvb, tib, program, std::move(bindings), 0, quads});
        }
        return true;
    };
    if (!prepare_batches(shadow_batches) || !prepare_batches(batches) ||
        !prepare_batches(decorations))
        return std::nullopt;
    const auto transform = stage ? stage->transform : core::identity_matrix;
    const auto state =
        *pipeline_state | (stage && stage->world_depth ? BGFX_STATE_DEPTH_TEST_LEQUAL : 0);
    const bgfx::UniformHandle output_pipeline_uniform = m_output_pipeline_uniform;
    const float output_pipeline[4]{stage && stage->linear_hdr ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    return PreparedStageTextDraw{
        [draws = std::move(draws), transform, state, default_clip, output_pipeline_uniform,
         output_pipeline](std::uint16_t view, std::optional<RasterScissor> clip) {
            if (!clip)
                clip = default_clip;
            for (const auto& draw : draws) {
                if (clip)
                    bgfx::setScissor(static_cast<uint16_t>(clip->x), static_cast<uint16_t>(clip->y),
                                     static_cast<uint16_t>(clip->width),
                                     static_cast<uint16_t>(clip->height));
                else
                    bgfx::setScissor(UINT16_MAX);
                bgfx::setTransform(transform.data());
                draw.bindings.bind();
                if (bgfx::isValid(output_pipeline_uniform))
                    bgfx::setUniform(output_pipeline_uniform, output_pipeline);
                bgfx::setVertexBuffer(0, &draw.vertices, draw.first_quad * 4, draw.quads * 4);
                bgfx::setIndexBuffer(&draw.indices, draw.first_quad * 6, draw.quads * 6);
                bgfx::setState(state);
                bgfx::submit(view, draw.program);
            }
        }};
}

} // namespace

void Renderer::create_text()
{
    if (!m_assets) {
        std::fprintf(stderr, "[text] no AssetManager for text renderer\n");
        return;
    }
    auto* text = new BgfxTextRenderer(*m_assets);
    text->resize(m_presentation);
    if (!text->initialize()) {
        text->shutdown();
        delete text;
        m_text_renderer = nullptr;
        std::fprintf(stderr, "[text] failed to initialize bgfx text renderer\n");
        return;
    }
    m_text_renderer = text;

    FontDesc desc;
    desc.asset_path = std::string(kSystemFontAsset);
    FontFamilyDesc family;
    family.alias = std::string(kSystemFontAlias);
    family.regular = desc;
    family.synthetic_styles = true;
    if (!text->register_font_family(family)) {
        desc.asset_path = std::string(kSystemFontProjectAsset);
        family.regular = desc;
        text->register_font_family(family);
    }
    m_default_text_font = text->resolve_font(kSystemFontAlias, TextFontRegular).face.id;
    SDL_Log("[text] bgfx hybrid glyph atlas renderer initialized");
}

void Renderer::destroy_text()
{
    auto* text = static_cast<BgfxTextRenderer*>(m_text_renderer);
    if (text) {
        text->shutdown();
        delete text;
    }
    m_text_renderer = nullptr;
    m_default_text_font = 0;
}

void Renderer::resize_text()
{
    auto* text = static_cast<BgfxTextRenderer*>(m_text_renderer);
    if (text) {
        text->resize(m_presentation);
    }
}

void Renderer::begin_text_frame()
{
    if (auto* text = static_cast<BgfxTextRenderer*>(m_text_renderer))
        text->begin_frame();
}

FontHandle Renderer::load_font(const FontDesc& desc)
{
    auto* text = static_cast<BgfxTextRenderer*>(m_text_renderer);
    return text ? text->load_font(desc) : FontHandle{};
}

TextLayout Renderer::layout_text(const Text& value) const
{
    auto* text = static_cast<const BgfxTextRenderer*>(m_text_renderer);
    return text ? text->layout_text(value) : TextLayout{};
}

TextLayout Renderer::layout_text(const StyledText& value) const
{
    auto* text = static_cast<const BgfxTextRenderer*>(m_text_renderer);
    return text ? text->layout_text(value) : TextLayout{};
}

TextLayout Renderer::layout_text(const StyledText& value, float raster_scale) const
{
    auto* text = static_cast<const BgfxTextRenderer*>(m_text_renderer);
    return text ? text->layout_text(value, raster_scale) : TextLayout{};
}

TextMetrics Renderer::measure_text(const Text& value) const
{
    auto* text = static_cast<const BgfxTextRenderer*>(m_text_renderer);
    return text ? text->measure(value) : TextMetrics{};
}

void Renderer::draw_text(const Text& value)
{
    auto* text = static_cast<BgfxTextRenderer*>(m_text_renderer);
    if (text) {
        text->draw_text(value, active_postprocess_scope() == PostprocessScope::FullGameViewport);
    }
}

void Renderer::draw_text(const TextLayout& layout)
{
    auto* text = static_cast<BgfxTextRenderer*>(m_text_renderer);
    if (text) {
        text->draw_text(layout, active_postprocess_scope() == PostprocessScope::FullGameViewport);
    }
}

void Renderer::draw_text(const TextRun& run) { draw_text(to_text(run)); }

TextMetrics Renderer::measure_text(FontHandle font, std::string_view text_value, float size) const
{
    auto* text = static_cast<const BgfxTextRenderer*>(m_text_renderer);
    return text ? text->measure(font, text_value, size) : TextMetrics{};
}

void Renderer::draw_active_text(const ActiveTextLayout& layout)
{
    auto* text = static_cast<BgfxTextRenderer*>(m_text_renderer);
    if (text) {
        auto inputs = m_shader_standard_inputs;
        inputs.paint_dimensions = {layout.bounds.width, layout.bounds.height};
        inputs.time_seconds = static_cast<float>(layout.time_seconds);
        text->set_standard_inputs(inputs);
        auto prepared = text->prepare_active_text(
            layout, FontHandle{m_default_text_font}, m_shader_materials,
            m_render_host->material_binder.get(), *m_geometry,
            active_postprocess_scope() == PostprocessScope::FullGameViewport);
        if (prepared)
            (*prepared)(bgfx_backend::ViewActiveText, std::nullopt);
    }
}

std::optional<PreparedStageTextDraw>
Renderer::prepare_stage_text_draw(const StageTextPaint& paint, bool validation_only,
                                  bool direct_canvas, std::optional<StageTextRasterTarget> target)
{
    auto* text = static_cast<BgfxTextRenderer*>(m_text_renderer);
    if (!text || !paint.layout)
        return std::nullopt;
    if (paint.culled && !validation_only)
        return PreparedStageTextDraw{[](std::uint16_t, std::optional<RasterScissor>) {}};
    auto inputs = m_shader_standard_inputs;
    inputs.paint_dimensions = {paint.layout->bounds.width, paint.layout->bounds.height};
    inputs.time_seconds = static_cast<float>(paint.time_seconds);
    text->set_standard_inputs(inputs);
    return text->prepare_active_text(
        *paint.layout, FontHandle{m_default_text_font}, m_shader_materials,
        m_render_host->material_binder.get(), *m_geometry, false, &paint, validation_only,
        direct_canvas ? &m_render_host->direct_stage_text : nullptr, target);
}

} // namespace noveltea
