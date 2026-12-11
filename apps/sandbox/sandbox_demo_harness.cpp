#include "sandbox_demo_harness.hpp"

#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/text/bgfx_glyph_atlas.hpp"
#include <noveltea/active_text_layout.hpp>

#include <noveltea/engine.hpp>
#include <noveltea/engine_tooling.hpp>
#include <noveltea/math/geometry.hpp>
#include <noveltea/render/quad_batch.hpp>
#include <noveltea/renderer.hpp>
#include <noveltea/runtime_preview_controller.hpp>
#include <noveltea/text/font.hpp>
#include <noveltea/text/text.hpp>

#include <SDL3/SDL.h>
#include <bgfx/bgfx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <utility>

namespace noveltea::sandbox {
namespace {

constexpr float kTriangleHalfWidth = 48.0f;
constexpr float kTriangleHalfHeight = 42.0f;

struct PosColorVertex {
    float x, y;
    float r, g, b, a;
};

constexpr PosColorVertex kTriangleVertices[3] = {
    {0.0f, -kTriangleHalfHeight, 1.0f, 0.0f, 0.0f, 1.0f},
    {-kTriangleHalfWidth, kTriangleHalfHeight, 0.0f, 1.0f, 0.0f, 1.0f},
    {kTriangleHalfWidth, kTriangleHalfHeight, 0.0f, 0.0f, 1.0f, 1.0f},
};

constexpr std::uint16_t kTriangleIndices[3] = {0, 1, 2};

bool demo_enabled(DemoMode selected, DemoMode queried)
{
    return selected == DemoMode::All || selected == queried;
}

float clamp_logical(float value, float minimum, float maximum)
{
    return std::clamp(value, minimum, maximum);
}

} // namespace

struct SandboxDemoHarness::Impl {
    Impl(Engine& owner, Renderer& renderer_owner, assets::AssetManager& assets_owner)
        : engine(owner), renderer(renderer_owner), assets(assets_owner)
    {
    }

    static bool SDLCALL event_watch(void* userdata, SDL_Event* event)
    {
        auto* self = static_cast<Impl*>(userdata);
        if (self && event)
            self->handle_event(*event);
        return true;
    }

    void create_triangle()
    {
        bgfx_backend::BgfxShaderLoader shaders(assets);
        const bgfx::ProgramHandle program =
            shaders.load_program(bgfx_backend::SystemShader::Triangle);
        if (!bgfx::isValid(program)) {
            std::fprintf(stderr, "[sandbox-demo] triangle shader load failed\n");
            return;
        }

        bgfx::VertexLayout layout;
        layout.begin()
            .add(bgfx::Attrib::Position, 2, bgfx::AttribType::Float)
            .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
            .end();
        triangle_program = program.idx;
        triangle_vb = bgfx::createVertexBuffer(
                          bgfx::copy(kTriangleVertices, sizeof(kTriangleVertices)), layout)
                          .idx;
        triangle_ib =
            bgfx::createIndexBuffer(bgfx::copy(kTriangleIndices, sizeof(kTriangleIndices))).idx;
        if (!bgfx::isValid(bgfx::VertexBufferHandle{triangle_vb}) ||
            !bgfx::isValid(bgfx::IndexBufferHandle{triangle_ib})) {
            destroy_triangle();
            std::fprintf(stderr, "[sandbox-demo] triangle buffer creation failed\n");
        }
    }

    void destroy_triangle()
    {
        if (bgfx::isValid(bgfx::ProgramHandle{triangle_program}))
            bgfx::destroy(bgfx::ProgramHandle{triangle_program});
        if (bgfx::isValid(bgfx::VertexBufferHandle{triangle_vb}))
            bgfx::destroy(bgfx::VertexBufferHandle{triangle_vb});
        if (bgfx::isValid(bgfx::IndexBufferHandle{triangle_ib}))
            bgfx::destroy(bgfx::IndexBufferHandle{triangle_ib});
        triangle_program = bgfx::kInvalidHandle;
        triangle_vb = bgfx::kInvalidHandle;
        triangle_ib = bgfx::kInvalidHandle;
    }

    void create_checker_texture()
    {
        constexpr std::uint32_t pixels[4] = {
            0xf4f4f4ffu,
            0x303030ffu,
            0x303030ffu,
            0xf4f4f4ffu,
        };
        const auto texture = bgfx::createTexture2D(2, 2, false, 1, bgfx::TextureFormat::RGBA8,
                                                   BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT |
                                                       BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                                   bgfx::copy(pixels, sizeof(pixels)));
        checker_texture = texture.idx;
    }

    void destroy_checker_texture()
    {
        if (bgfx::isValid(bgfx::TextureHandle{checker_texture}))
            bgfx::destroy(bgfx::TextureHandle{checker_texture});
        checker_texture = bgfx::kInvalidHandle;
    }

    void create_sampling_texture()
    {
        constexpr std::uint8_t pixels[8] = {
            255, 0, 0, 255, 0, 0, 255, 255,
        };
        const auto texture = bgfx::createTexture2D(2, 1, false, 1, bgfx::TextureFormat::RGBA8,
                                                   BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                                   bgfx::copy(pixels, sizeof(pixels)));
        sampling_texture = texture.idx;
    }

    void destroy_sampling_texture()
    {
        if (bgfx::isValid(bgfx::TextureHandle{sampling_texture}))
            bgfx::destroy(bgfx::TextureHandle{sampling_texture});
        sampling_texture = bgfx::kInvalidHandle;
    }

    void submit_triangle()
    {
        if (!renderer.is_initialized() || renderer.reference_width() <= 0 ||
            renderer.reference_height() <= 0 ||
            !bgfx::isValid(bgfx::VertexBufferHandle{triangle_vb}) ||
            !bgfx::isValid(bgfx::IndexBufferHandle{triangle_ib}) ||
            !bgfx::isValid(bgfx::ProgramHandle{triangle_program})) {
            return;
        }

        const float usable_width =
            static_cast<float>(renderer.reference_width()) - kTriangleHalfWidth * 2.0f;
        const float usable_height =
            static_cast<float>(renderer.reference_height()) - kTriangleHalfHeight * 2.0f;
        const float x =
            kTriangleHalfWidth + demo_position.x * (usable_width > 0.0f ? usable_width : 0.0f);
        const float y =
            kTriangleHalfHeight + demo_position.y * (usable_height > 0.0f ? usable_height : 0.0f);
        const float transform[16] = {
            1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f, x,    y,    0.0f, 1.0f,
        };
        bgfx::setTransform(transform);
        bgfx::setVertexBuffer(0, bgfx::VertexBufferHandle{triangle_vb});
        bgfx::setIndexBuffer(bgfx::IndexBufferHandle{triangle_ib});
        bgfx::submit(bgfx_backend::ViewGameLayerUIOverlay, bgfx::ProgramHandle{triangle_program});
    }

    void submit_2d(float time_seconds)
    {
        const float pulse = 0.5f + 0.5f * std::sin(time_seconds * 2.0f);
        QuadBatch batch;
        batch.draw_colored_quad({72.0f, 96.0f, 220.0f, 132.0f}, {0.15f, 0.65f, 0.95f, 0.88f}, 0.1f,
                                GameLayer::Background);
        if (bgfx::isValid(bgfx::TextureHandle{checker_texture})) {
            batch.draw_textured_quad({330.0f, 116.0f, 160.0f, 160.0f}, Texture{checker_texture},
                                     {0.0f, 0.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, 0.2f,
                                     GameLayer::Main);
        }
        batch.draw_colored_quad({120.0f + pulse * 80.0f, 270.0f, 180.0f, 48.0f},
                                {0.95f, 0.72f, 0.18f, 0.9f}, 0.3f, GameLayer::Foreground);
        renderer.draw_2d(batch);
    }

    void submit_texture_sampling()
    {
        if (!bgfx::isValid(bgfx::TextureHandle{sampling_texture}))
            return;
        QuadBatch batch;
        const Rect uv{0.0f, 0.0f, 1.0f, 1.0f};
        const Color white{1.0f, 1.0f, 1.0f, 1.0f};
        batch.draw_textured_quad({200.0f, 250.0f, 600.0f, 200.0f}, Texture{sampling_texture}, uv,
                                 white, 0.0f, GameLayer::Main,
                                 MaterialTextureSampler::ClampNearest);
        batch.draw_textured_quad({1120.0f, 250.0f, 600.0f, 200.0f}, Texture{sampling_texture}, uv,
                                 white, 0.0f, GameLayer::Main, MaterialTextureSampler::ClampLinear);
        submit_glyph_atlas_samples(batch);
        renderer.draw_2d(batch);
        submit_decoration_samples();
        submit_sdf_style_samples();
        submit_subpixel_text_samples();
    }

    void submit_glyph_atlas_samples(QuadBatch& batch)
    {
        if (!sampling_text_engine) {
            sampling_text_engine = std::make_unique<text::TextEngine>(assets);
            sampling_font = sampling_text_engine->load_font({std::string(kSystemFontAsset)});
            if (!sampling_font)
                sampling_font =
                    sampling_text_engine->load_font({std::string(kSystemFontProjectAsset)});
            sampling_atlas = std::make_unique<bgfx_backend::BgfxGlyphAtlas>(*sampling_text_engine);
        }
        sampling_atlas->begin_frame();
        const auto glyph_id = sampling_text_engine->glyph_index(sampling_font, 'A');
        const auto sample = [&](const bgfx_backend::CachedGlyph& glyph, float x, float y,
                                Rect target) {
            constexpr float texel = 1.0f / text::GlyphAtlasPool::page_extent;
            batch.draw_textured_quad(target, Texture{sampling_atlas->texture(glyph.page).idx},
                                     {glyph.u0 + (x + 0.25f) * texel,
                                      glyph.v0 + (y + 0.25f) * texel, 0.5f * texel, 0.5f * texel},
                                     {1, 1, 1, 1}, 0.0f, GameLayer::Main,
                                     MaterialTextureSampler::ClampNearest);
        };
        for (const auto mode : {text::GlyphRasterMode::Grayscale, text::GlyphRasterMode::Sdf}) {
            const text::GlyphRasterRequest request{24.0f, TextFontRegular, mode, 2};
            const auto bitmap =
                sampling_text_engine->rasterize_glyph(sampling_font, glyph_id, request);
            const auto* glyph = sampling_atlas->ensure(sampling_font, glyph_id, request);
            if (!bitmap || !glyph || bitmap->coverage.empty())
                continue;
            if (mode == text::GlyphRasterMode::Sdf) {
                if (glyph->sdf_px_range != 8.0f || glyph->raster_pixel_size != 48)
                    continue;
                const auto* reused = sampling_atlas->ensure(sampling_font, glyph_id,
                                                            {96.0f, TextFontRegular, mode, 3});
                if (reused != glyph)
                    continue;
            }
            const auto max = std::max_element(bitmap->coverage.begin(), bitmap->coverage.end());
            const auto index = static_cast<size_t>(max - bitmap->coverage.begin());
            const float target_x = mode == text::GlyphRasterMode::Grayscale ? 200.0f : 800.0f;
            sample(*glyph, static_cast<float>(index % bitmap->width),
                   static_cast<float>(index / bitmap->width), {target_x, 650.0f, 160.0f, 100.0f});
            sample(*glyph, -1.0f, -1.0f, {target_x + 300.0f, 650.0f, 160.0f, 100.0f});
        }

        // Compare four actual atlas texels with independent CPU coverage references.
        // Pick an edge texel whose four phase values are well separated, so a
        // cache-key collision or an incorrect texture upload cannot pass the witness.
        std::array<text::GlyphBitmap, 4> phases;
        uint32_t width = UINT32_MAX;
        uint32_t height = UINT32_MAX;
        for (uint8_t phase = 0; phase < phases.size(); ++phase) {
            auto bitmap = sampling_text_engine->rasterize_glyph(
                sampling_font, glyph_id,
                {24.0f, TextFontRegular, text::GlyphRasterMode::Grayscale, phase});
            if (!bitmap || bitmap->coverage.empty())
                return;
            width = std::min(width, bitmap->width);
            height = std::min(height, bitmap->height);
            phases[phase] = std::move(*bitmap);
        }
        int best_score = 0;
        uint32_t best_x = 0;
        uint32_t best_y = 0;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                std::array<int, 4> values{};
                for (size_t phase = 0; phase < phases.size(); ++phase)
                    values[phase] = phases[phase].coverage[y * phases[phase].width + x];
                std::sort(values.begin(), values.end());
                const int score =
                    std::min({values[1] - values[0], values[2] - values[1], values[3] - values[2]});
                if (score > best_score) {
                    best_score = score;
                    best_x = x;
                    best_y = y;
                }
            }
        }
        if (best_score <= 8)
            return;
        for (uint8_t phase = 0; phase < phases.size(); ++phase) {
            const auto* glyph = sampling_atlas->ensure(
                sampling_font, glyph_id,
                {24.0f, TextFontRegular, text::GlyphRasterMode::Grayscale, phase});
            if (!glyph)
                return;
            const float x = 200.0f + 400.0f * phase;
            const auto coverage = phases[phase].coverage[best_y * phases[phase].width + best_x];
            sample(*glyph, static_cast<float>(best_x), static_cast<float>(best_y),
                   {x, 500.0f, 100.0f, 70.0f});
            batch.draw_colored_quad({x + 160.0f, 500.0f, 100.0f, 70.0f},
                                    Color::from_rgba8(coverage, 0, 0), 0.0f, GameLayer::Main);
        }
    }

    void submit_decoration_samples()
    {
        if (!sampling_render_font)
            sampling_render_font = renderer.load_font({std::string(kSystemFontAsset)});
        if (!sampling_render_font)
            sampling_render_font = renderer.load_font({std::string(kSystemFontProjectAsset)});
        if (!sampling_render_font)
            return;
        for (const auto style : {core::FontUnderlined, core::FontStrikeThrough}) {
            Text text;
            text.font = sampling_render_font;
            text.value = "AAAAAA";
            text.style.size = 64.0f;
            text.bounds = {style == core::FontUnderlined ? 200.0f : 1120.0f, 850.0f, 600.0f,
                           150.0f};
            const auto shaped = renderer.layout_text(text);
            ActiveTextLayout active;
            active.bounds = text.bounds;
            for (const auto& line : shaped.lines) {
                for (const auto& run : line.visual_runs) {
                    for (const auto& glyph : run.glyphs) {
                        ActiveTextGlyphVisual visual;
                        visual.font_style = style;
                        visual.color = {0.0f, 1.0f, 0.0f, 1.0f};
                        visual.shaped_glyph = glyph;
                        visual.has_shaped_glyph = true;
                        active.glyphs.push_back(visual);
                    }
                }
            }
            renderer.draw_active_text(active);
        }
    }

    void submit_sdf_style_samples()
    {
        if (!sampling_render_font)
            return;
        ActiveTextLayout active;
        active.bounds = {0, 0, 1920, 240};
        // Two styles use the same default Material and canonical SDF atlas.
        // An intentionally large shadow offset must translate geometry, never atlas UVs.
        const auto append = [&](float x, std::string value, ActiveTextStyleVisual style,
                                float reveal) {
            Text text;
            text.font = sampling_render_font;
            text.value = std::move(value);
            text.style.size = 96.0f;
            text.bounds = {x, 35, 160, 180};
            const auto shaped = renderer.layout_text(text);
            for (const auto& line : shaped.lines)
                for (const auto& run : line.visual_runs)
                    for (const auto& glyph : run.glyphs) {
                        ActiveTextGlyphVisual visual;
                        visual.color = {1, 1, 1, 1};
                        visual.text_style = style;
                        visual.glyph_reveal_progress = reveal;
                        visual.shaped_glyph = glyph;
                        visual.has_shaped_glyph = true;
                        active.glyphs.push_back(std::move(visual));
                    }
        };
        ActiveTextStyleVisual first;
        first.outline = {1, 0, 0, 1};
        first.outline_size = 3;
        first.glow = {0, 0, 1, 1};
        first.glow_radius = 6;
        first.glow_intensity = 1;
        first.shadow = {0, 1, 0, 1};
        first.shadow_offset = {240, 0};
        first.shadow_softness = 1;
        ActiveTextStyleVisual second;
        second.outline = {1, 1, 0, 1};
        second.outline_size = 3;
        second.glow = {1, 0, 1, 1};
        second.glow_radius = 6;
        second.glow_intensity = 1;
        append(200, "A", first, 1);
        append(800, "B", second, 1);
        // The default text shader ignores reveal; zero-progress geometry must be omitted.
        append(1400, "A", first, 0);
        renderer.draw_active_text(active);
    }

    void submit_subpixel_text_samples()
    {
        if (!sampling_render_font)
            return;
        ActiveTextLayout active;
        active.bounds = {0, 760, 1920, 80};
        // This goes through the real ActiveText UI-target glyph placement
        // path, not the raw atlas sampling quads above.
        for (int phase = 0; phase < 4; ++phase) {
            Text sample;
            sample.font = sampling_render_font;
            sample.value = "AVAV";
            sample.style.size = 24.0f;
            sample.bounds = {200.0f + 400.0f * phase + 0.25f * phase, 770, 180, 60};
            const auto shaped = renderer.layout_text(sample);
            for (const auto& line : shaped.lines)
                for (const auto& run : line.visual_runs)
                    for (const auto& glyph : run.glyphs) {
                        ActiveTextGlyphVisual visual;
                        visual.color = {1, 1, 1, 1};
                        visual.shaped_glyph = glyph;
                        visual.has_shaped_glyph = true;
                        active.glyphs.push_back(std::move(visual));
                    }
        }
        renderer.draw_active_text(active);
    }

    void submit_text(float time_seconds)
    {
        if (!demo_font)
            return;
        const float title_box_height =
            clamp_logical(static_cast<float>(renderer.reference_height()) * 0.15f, 72.0f, 150.0f);
        const float title_size = clamp_logical(title_box_height * 0.55f, 28.0f, 72.0f);

        auto draw = [&](std::string value, Rect bounds, float size, Color color,
                        TextAlign align = TextAlign::Start, Transform2D transform = {}) {
            Text text;
            text.value = std::move(value);
            text.font = demo_font;
            text.bounds = bounds;
            text.style = TextStyle{size, color, 1.0f};
            text.align = align;
            text.direction = TextDirection::Auto;
            text.language = "en";
            text.transform = transform;
            renderer.draw_text(text);
        };

        draw("Proportional title/header", {64.0f, 24.0f, 620.0f, title_box_height}, title_size,
             Color::from_rgba8(255, 196, 87));
        draw("Grayscale text at 18 logical px", {64.0f, 126.0f, 420.0f, 30.0f}, 18.0f,
             Color::from_rgba8(245, 242, 232));
        draw("Grayscale text at 24 logical px", {64.0f, 164.0f, 420.0f, 36.0f}, 24.0f,
             Color::from_rgba8(245, 242, 232));
        draw("Grayscale text at 36 logical px", {64.0f, 212.0f, 500.0f, 52.0f}, 36.0f,
             Color::from_rgba8(255, 196, 87));
        draw("Wrapped English text uses a boxed Text primitive and keeps shaping/layout separate "
             "from RmlUi.",
             {64.0f, 200.0f, 360.0f, 92.0f}, 22.0f, Color::from_rgba8(212, 230, 255));
        draw("Combining marks: cafe\xCC\x81, A\xCC\x8A, n\xCC\x83", {64.0f, 320.0f, 520.0f, 42.0f},
             24.0f, Color::from_rgba8(176, 224, 188));
        draw("Bidi CPU tests pass; bundled demo font has no Hebrew glyphs",
             {64.0f, 374.0f, 720.0f, 48.0f}, 24.0f, Color::from_rgba8(250, 214, 160));
        draw("Centered boxed text", {500.0f, 64.0f, 300.0f, 44.0f}, 24.0f,
             Color::from_rgba8(160, 214, 250), TextAlign::Center);
        draw("End aligned", {500.0f, 118.0f, 300.0f, 44.0f}, 24.0f,
             Color::from_rgba8(160, 214, 250), TextAlign::End);
        draw("This height-constrained paragraph intentionally overflows after a couple of lines "
             "so clipping and overflow reporting can be exercised by the layout.",
             {500.0f, 186.0f, 320.0f, 58.0f}, 20.0f, Color::from_rgba8(235, 170, 170));

        Transform2D transform;
        transform.scale = {1.0f + 0.2f * std::sin(time_seconds * 2.0f),
                           1.0f + 0.2f * std::sin(time_seconds * 2.0f)};
        transform.rotation_radians = 0.08f;
        draw("Transformed Text", {500.0f, 330.0f, 360.0f, 60.0f}, 30.0f,
             Color::from_rgba8(190, 170, 245), TextAlign::Start, transform);
    }

    void handle_event(const SDL_Event& event)
    {
        if (event.type != SDL_EVENT_MOUSE_BUTTON_DOWN || event.button.button != SDL_BUTTON_LEFT ||
            config.mode == DemoMode::None) {
            return;
        }
        const auto viewport_point =
            host_to_viewport_logical({event.button.x, event.button.y}, engine.presentation());
        if (!viewport_point)
            return;
        const auto& presentation = engine.presentation();
        if (presentation.viewport.host_logical_rect.width <= 0 ||
            presentation.viewport.host_logical_rect.height <= 0)
            return;

        const float width = static_cast<float>(presentation.reference.size.width);
        const float height = static_cast<float>(presentation.reference.size.height);
        const Vec2 reference_point{
            viewport_point->x * width / presentation.viewport.host_logical_rect.width,
            viewport_point->y * height / presentation.viewport.host_logical_rect.height,
        };
        const float usable_width = width - kTriangleHalfWidth * 2.0f;
        const float usable_height = height - kTriangleHalfHeight * 2.0f;
        const float center_x =
            kTriangleHalfWidth + demo_position.x * (usable_width > 0.0f ? usable_width : 0.0f);
        const float center_y =
            kTriangleHalfHeight + demo_position.y * (usable_height > 0.0f ? usable_height : 0.0f);
        const Vec2 top{center_x, center_y - kTriangleHalfHeight};
        const Vec2 left{center_x - kTriangleHalfWidth, center_y + kTriangleHalfHeight};
        const Vec2 right{center_x + kTriangleHalfWidth, center_y + kTriangleHalfHeight};
        if (!point_in_triangle(reference_point, top, left, right))
            return;

        preview_bridge::emit_object_clicked(
            "demo-triangle", demo_position,
            {clamp01(reference_point.x / width), clamp01(reference_point.y / height)});
    }

    Engine& engine;
    Renderer& renderer;
    assets::AssetManager& assets;
    SandboxDemoConfig config;
    preview_bridge::NormalizedPosition demo_position{0.5f, 0.5f};
    std::uint16_t triangle_vb = bgfx::kInvalidHandle;
    std::uint16_t triangle_ib = bgfx::kInvalidHandle;
    std::uint16_t triangle_program = bgfx::kInvalidHandle;
    std::uint16_t checker_texture = bgfx::kInvalidHandle;
    std::uint16_t sampling_texture = bgfx::kInvalidHandle;
    std::unique_ptr<text::TextEngine> sampling_text_engine;
    std::unique_ptr<bgfx_backend::BgfxGlyphAtlas> sampling_atlas;
    FontHandle sampling_font{};
    FontHandle sampling_render_font{};
    FontHandle demo_font{};
    std::uint64_t start_counter = 0;
    bool event_watch_installed = false;
    bool initialized = false;
};

SandboxDemoHarness::SandboxDemoHarness(Engine& engine)
    : m_impl(std::make_unique<Impl>(engine, EngineTooling::renderer(engine),
                                    EngineTooling::assets(engine)))
{
}

SandboxDemoHarness::~SandboxDemoHarness() { shutdown(); }

bool SandboxDemoHarness::initialize(SandboxDemoConfig config)
{
    shutdown();
    m_impl->config = std::move(config);
    m_impl->start_counter = SDL_GetPerformanceCounter();
    if (m_impl->config.mode != DemoMode::None) {
        m_impl->create_triangle();
        m_impl->event_watch_installed = SDL_AddEventWatch(&Impl::event_watch, m_impl.get());
    }
    if (demo_enabled(m_impl->config.mode, DemoMode::Render2D))
        m_impl->create_checker_texture();
    if (m_impl->config.mode == DemoMode::TextureSampling)
        m_impl->create_sampling_texture();
    if (demo_enabled(m_impl->config.mode, DemoMode::Text)) {
        m_impl->demo_font = m_impl->renderer.load_font({std::string(kSystemFontAsset)});
        if (!m_impl->demo_font)
            m_impl->demo_font = m_impl->renderer.load_font({std::string(kSystemFontProjectAsset)});
    }
    for (const auto& path : m_impl->config.audio_sfx_paths)
        (void)EngineTooling::preview(m_impl->engine).play_audio_sfx(path);
    for (const auto& spec : m_impl->config.audio_track_specs) {
        const auto equals = spec.find('=');
        if (equals == std::string::npos || equals == 0 || equals + 1 >= spec.size()) {
            std::fprintf(stderr, "[sandbox-demo] invalid --audio-track spec: %s\n", spec.c_str());
            continue;
        }
        (void)EngineTooling::preview(m_impl->engine)
            .play_audio_track(spec.substr(0, equals), spec.substr(equals + 1));
    }
    m_impl->initialized = true;
    preview_bridge::emit_ready(m_impl->demo_position,
                               EngineTooling::preview_running(m_impl->engine));
    return true;
}

void SandboxDemoHarness::shutdown()
{
    if (!m_impl || !m_impl->initialized)
        return;
    if (m_impl->event_watch_installed) {
        SDL_RemoveEventWatch(&Impl::event_watch, m_impl.get());
        m_impl->event_watch_installed = false;
    }
    m_impl->destroy_checker_texture();
    m_impl->destroy_sampling_texture();
    m_impl->sampling_atlas.reset();
    m_impl->sampling_text_engine.reset();
    m_impl->sampling_font = {};
    m_impl->sampling_render_font = {};
    m_impl->destroy_triangle();
    EngineTooling::preview(m_impl->engine).stop_all_preview_audio();
    m_impl->demo_font = {};
    m_impl->initialized = false;
}

void SandboxDemoHarness::submit_frame()
{
    if (!m_impl->initialized || m_impl->config.mode == DemoMode::None)
        return;
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    const float time_seconds =
        frequency == 0 ? 0.0f
                       : static_cast<float>(SDL_GetPerformanceCounter() - m_impl->start_counter) /
                             static_cast<float>(frequency);
    m_impl->submit_triangle();
    if (demo_enabled(m_impl->config.mode, DemoMode::Render2D))
        m_impl->submit_2d(time_seconds);
    if (m_impl->config.mode == DemoMode::TextureSampling)
        m_impl->submit_texture_sampling();
    if (demo_enabled(m_impl->config.mode, DemoMode::Text))
        m_impl->submit_text(time_seconds);
}

void SandboxDemoHarness::set_position(float normalized_x, float normalized_y)
{
    m_impl->demo_position = {clamp01(normalized_x), clamp01(normalized_y)};
    preview_bridge::emit_state_changed(m_impl->demo_position,
                                       EngineTooling::preview_running(m_impl->engine));
}

void SandboxDemoHarness::reset_position() { set_position(0.5f, 0.5f); }

preview_bridge::NormalizedPosition SandboxDemoHarness::position() const noexcept
{
    return m_impl->demo_position;
}

} // namespace noveltea::sandbox
