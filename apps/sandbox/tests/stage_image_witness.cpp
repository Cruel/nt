#include "stage_image_witness.hpp"

#include "engine_default_paths.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/platform.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/renderer.hpp"
#include "render/bgfx/render_host.hpp"
#include "ui/rmlui/rmlui_render_interface_bgfx.hpp"
#include "ui/rmlui/stage_image_element.hpp"

#include <RmlUi/Core.h>
#include <SDL3/SDL_timer.h>
#include <bgfx/bgfx.h>
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

#include <array>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace noveltea::sandbox {
namespace {
using namespace ui::rmlui;
using Rgb = std::array<int, 3>;

constexpr int kWidth = 640, kHeight = 360;
constexpr Rgb kPage{32, 64, 96}, kRed{255, 0, 0}, kGreen{0, 255, 0}, kBlue{0, 0, 255};
constexpr Rgb kBar{255, 0, 255}, kYellow{255, 255, 0};

constexpr Rgb over(Rgb premultiplied, double alpha, Rgb below)
{
    Rgb result{};
    for (std::size_t i = 0; i < 3; ++i)
        result[i] = static_cast<int>(premultiplied[i] + below[i] * (1.0 - alpha) + 0.5);
    return result;
}
// The lower right quarter of the picture is white at half coverage.
constexpr Rgb kHalfWhite = over({128, 128, 128}, 0.5, kPage);

// Every .slot receives one image element that fills it.
constexpr const char* kDocument = R"rml(<rml><head><style>
body { width: 640px; height: 360px; background-color: #204060; }
div { position: absolute; }
.slot { width: 100px; height: 50px; }
stage-image { display: block; width: 100%; height: 100%; }
#tint stage-image { image-color: #808080; }
.square { width: 64px; height: 64px; background-color: #ff00ff; }
.over { left: 30px; top: 15px; width: 40px; height: 20px; background-color: #ffff00; }
</style></head><body>
<div id="plain" class="slot" style="left: 10px; top: 10px"/>
<div id="flip-xy" class="slot" style="left: 120px; top: 10px"/>
<div id="flip-y" class="slot" style="left: 230px; top: 10px"/>
<div id="tint" class="slot" style="left: 340px; top: 10px; opacity: 0.5"/>
<div id="stretch" class="square" style="left: 10px; top: 80px"/>
<div id="cover" class="square" style="left: 90px; top: 80px"/>
<div id="contain" class="square" style="left: 170px; top: 80px"/>
<div style="left: 250px; top: 80px; width: 50px; height: 50px; overflow: hidden; clip: always">
  <div id="scissor" class="slot" style="left: 0px; top: 0px"/>
  <div style="left: 0px; top: 40px; width: 100px; height: 10px; background-color: #ffff00"/></div>
<div style="left: 370px; top: 80px; width: 60px; height: 60px; overflow: hidden; border-radius: 30px">
  <div id="stencil" class="slot" style="left: 0px; top: 0px; width: 60px; height: 60px"/></div>
<div id="turned" class="square" style="left: 450px; top: 80px; transform: rotate(90deg)"/>
<div style="left: 10px; top: 170px; width: 100px; height: 50px; background-color: #ffff00"/>
<div id="between" class="slot" style="left: 10px; top: 170px"/>
<div class="over" style="left: 40px; top: 185px"/>
<div id="layer" class="slot" style="left: 120px; top: 170px; filter: opacity(0.5)"/>
<div id="hdr" class="slot" style="left: 230px; top: 170px"/>
<div id="forged" class="slot" style="left: 10px; top: 240px"/>
<div id="foreign" class="slot" style="left: 120px; top: 240px"/>
<div id="empty" class="slot" style="left: 230px; top: 240px"/>
<div class="slot" style="left: 340px; top: 240px; decorator: shader('noveltea-stage-image')"/>
<div class="slot" style="left: 450px; top: 240px; decorator: shader('1')"/>
</body></rml>)rml";

struct Picture {
    RendererScreenshotCapture image;
    [[nodiscard]] Rgb sample(int x, int y) const
    {
        const auto line = image.yflip ? kHeight - 1 - y : y;
        const auto* p = image.pixels.data() + line * static_cast<int>(image.pitch) + x * 4;
        return image.format == RendererScreenshotPixelFormat::Bgra8 ? Rgb{p[2], p[1], p[0]}
                                                                    : Rgb{p[0], p[1], p[2]};
    }
};

struct Cost {
    std::uint32_t passes = 0, allocations = 0, views = 0, draws = 0, blits = 0;
    int textures = 0, framebuffers = 0;
};

struct RmlClock final : Rml::SystemInterface {
    double GetElapsedTime() override { return static_cast<double>(SDL_GetTicks()) / 1000.0; }
};

class Witness {
public:
    ~Witness() { close(); }

    bool start()
    {
#if defined(__EMSCRIPTEN__)
        const std::string assets = "/assets/system";
#else
        const std::string assets = engine_paths::default_runtime_asset_root();
#endif
        m_assets.mount_directory("system", assets);
        if (!m_platform.initialize({.title = "Stage image witness",
                                    .width = kWidth,
                                    .height = kHeight,
                                    .resizable = false,
                                    .vsync = false}))
            return fail("platform");
        if (!open())
            return false;
        plan();
        return true;
    }

    // Returns false when the run is over.
    bool tick()
    {
        if (m_step == m_steps.size() || m_failures != 0)
            return false;
        auto& step = m_steps[m_step];
        if (m_frame == 0 && step.prepare && !step.prepare())
            return fail(step.name);
        constexpr int settle = 4;
        if (m_frame == settle) {
            m_cost = cost();
            if (!m_renderer->request_screenshot_capture(
                    {++m_capture, std::uint32_t(kWidth), std::uint32_t(kHeight)}))
                return fail("capture request");
        }
        if (!draw(step))
            return fail(step.name);
        ++m_frame;
        if (auto image = m_renderer->take_screenshot_capture()) {
            m_picture.image = std::move(*image);
            m_current = step.name;
            step.check();
            m_frame = 0;
            ++m_step;
        } else if (m_frame > 120)
            return fail("capture never completed");
        return true;
    }

    [[nodiscard]] int report() const
    {
        const bool passed = m_failures == 0 && m_step == m_steps.size() && m_step != 0;
        std::printf("[stage-image-witness] %s renderer=%s origin=%s steps=%zu checks=%d\n",
                    passed ? "passed" : "FAILED", m_backend.c_str(),
                    m_bottom_left ? "bottom-left" : "top-left", m_step, m_checks);
        std::fflush(stdout);
        return passed ? 0 : 1;
    }

private:
    struct Step {
        const char* name;
        std::function<bool()> prepare;
        std::function<void()> check;
        // Runs once the captured frame has submitted the UI.
        std::function<void()> submitted = {};
        bool produce = true;
    };

    bool fail(const char* what)
    {
        ++m_failures;
        std::printf("[stage-image-witness] failure: %s\n", what);
        return false;
    }
    void expect(bool value, const char* what)
    {
        ++m_checks;
        if (!value) {
            ++m_failures;
            std::printf("[stage-image-witness] %s: %s\n", m_current, what);
        }
    }
    void pixel(int x, int y, Rgb expected, const char* what, int tolerance = 4)
    {
        ++m_checks;
        const auto actual = m_picture.sample(x, y);
        for (std::size_t i = 0; i < 3; ++i)
            if (std::abs(actual[i] - expected[i]) > tolerance) {
                ++m_failures;
                std::printf("[stage-image-witness] %s: %s at %d,%d is %d,%d,%d, not %d,%d,%d\n",
                            m_current, what, x, y, actual[0], actual[1], actual[2], expected[0],
                            expected[1], expected[2]);
                return;
            }
    }
    // Centers of the four quarters, in reading order.
    void quarters(Rect r, std::array<Rgb, 4> expected, const char* what)
    {
        for (int i = 0; i < 4; ++i)
            pixel(int(r.x + r.width * (i % 2 ? 0.75f : 0.25f)),
                  int(r.y + r.height * (i / 2 ? 0.75f : 0.25f)), expected[std::size_t(i)], what);
    }

    bool open()
    {
        const auto handles = m_platform.native_window_handles();
        auto metrics = make_presentation_metrics(m_platform.surface(),
                                                 {.reference = {.size = {kWidth, kHeight}}});
        if (!metrics)
            return fail("presentation metrics");
        m_presentation = *metrics.value_if();
        m_renderer = std::make_unique<Renderer>();
        if (!m_renderer->initialize({.native_display = handles.display,
                                     .native_window = handles.window,
                                     .native_window_type = handles.type,
                                     .presentation = m_presentation,
                                     .vsync = false,
                                     .assets = &m_assets}))
            return fail("renderer");
        m_backend = bgfx::getRendererName(bgfx::getRendererType());
        m_bottom_left = bgfx::getCaps()->originBottomLeft;

        const auto raster = m_presentation.ui_raster.size;
        m_metrics.layout_size = {kWidth, kHeight};
        m_metrics.media_query_size = {kWidth, kHeight};
        m_metrics.ui_raster_scale = {float(raster.width) / kWidth, float(raster.height) / kHeight};
        m_ui = std::make_unique<BgfxRenderInterface>(m_presentation, m_metrics, m_assets,
                                                     &m_materials);
        if (!*m_ui)
            return fail("RmlUi renderer");
        m_ui->resize(m_presentation, m_metrics);
        m_ui->set_stage_image_host(&m_renderer->render_host());
        Rml::SetSystemInterface(&m_clock);
        if (!Rml::Initialise())
            return fail("RmlUi");
        m_rml_ready = true;
        m_context = Rml::CreateContext("witness", {kWidth, kHeight}, m_ui.get());
        m_other_context = Rml::CreateContext("other", {kWidth, kHeight}, m_ui.get());
        auto* document = m_context ? m_context->LoadDocumentFromMemory(kDocument) : nullptr;
        if (!document || !m_other_context)
            return fail("document");
        m_displays.clear();
        for (const char* id :
             {"plain", "flip-xy", "flip-y", "tint", "stretch", "cover", "contain", "scissor",
              "stencil", "turned", "between", "layer", "hdr", "forged", "foreign", "empty"}) {
            auto element = m_instancer.InstanceElement(nullptr, "stage-image", {});
            element->SetInstancer(&m_instancer);
            m_displays[id] = static_cast<StageImageElement*>(
                document->GetElementById(id)->AppendChild(std::move(element)));
        }
        document->Show();
        return allocate();
    }

    void close()
    {
        m_displays.clear();
        if (m_rml_ready)
            Rml::Shutdown();
        m_rml_ready = false;
        m_ui.reset();
        m_sdr = m_hdr = nullptr;
        if (m_renderer)
            m_renderer->shutdown();
        m_renderer.reset();
    }

    bool allocate()
    {
        auto sdr = m_renderer->allocate_stage_surface({0, 0, 128, 64});
        auto hdr = m_renderer->allocate_stage_surface({0, 0, 128, 64});
        if (!sdr || !hdr)
            return fail("Stage surfaces");
        m_sdr = sdr.value();
        m_hdr = hdr.value();
        return true;
    }

    bool draw(Step& step)
    {
        m_renderer->begin_frame();
        bgfx::setDebug(BGFX_DEBUG_PROFILER);
        if (step.produce && m_sdr && m_hdr) {
            QuadBatch picture;
            const Color first = m_replaced ? Color{0, 1, 1, 1} : Color{1, 0, 0, 1};
            picture.draw_colored_quad({0, 0, 64, 32}, first);
            picture.draw_colored_quad({64, 0, 64, 32}, {0, 1, 0, 1});
            picture.draw_colored_quad({0, 32, 64, 32}, {0, 0, 1, 1});
            picture.draw_colored_quad({64, 32, 64, 32}, {1, 1, 1, 0.5f});
            QuadBatch bright;
            bright.draw_colored_quad({0, 0, 128, 64}, {1, 1, 1, 1});
            StageSurfaceEffect sdr;
            StageSurfaceEffect hdr;
            hdr.requested_pipeline = core::ColorPipeline::Hdr;
            hdr.tone_mapping = core::ToneMapping::Reinhard;
            hdr.scratch_format = RenderSurfaceFormat::Rgba16f;
            const std::array<StageSurfacePass, 2> passes{
                StageSurfacePass{m_sdr, {0, 0, 128, 64}, picture, sdr},
                StageSurfacePass{m_hdr, {0, 0, 128, 64}, bright, hdr}};
            if (!m_renderer->draw_stage_surface_passes(passes))
                return false;
        }
        const bool captured = m_renderer->screenshot_capture_frame_active();
        m_ui->set_output_framebuffer(
            captured ? bgfx::FrameBufferHandle{m_renderer->screenshot_output_framebuffer()}
                     : bgfx::FrameBufferHandle(BGFX_INVALID_HANDLE),
            m_presentation, captured);
        m_ui->begin_frame();
        m_context->Update();
        m_context->Render();
        m_ui->end_frame();
        if (!m_ui->frame_result())
            return false;
        if (captured) {
            if (step.submitted)
                step.submitted();
            m_renderer->finalize_screenshot_capture();
        }
        m_renderer->end_frame();
        return true;
    }

    [[nodiscard]] Cost cost() const
    {
        const auto counters = m_renderer->spatial_render_counters();
        const auto& stats = *bgfx::getStats();
        return {counters.passes,      counters.color_target_allocations,
                stats.numViews,       stats.numDraw,
                stats.numBlit,        stats.numTextures,
                stats.numFrameBuffers};
    }
    static void print(const char* name, const Cost& c)
    {
        std::printf("[stage-image-witness] cost %s: stage_passes=%u target_allocations=%u views=%u "
                    "draws=%u blits=%u textures=%d framebuffers=%d\n",
                    name, c.passes, c.allocations, c.views, c.draws, c.blits, c.textures,
                    c.framebuffers);
    }

    void show(const char* id, StageImageToken token, StageImageView view = {})
    {
        auto* display = m_displays[id];
        display->set_image(token, m_sdr->extent);
        display->set_view(view);
    }

    void show_plain_copies()
    {
        constexpr Rect three_quarters{0, 0, 0.75f, 1};
        show("flip-xy", m_token, {.flip_x = true, .flip_y = true});
        show("flip-y", m_token, {.flip_y = true});
        show("tint", m_token);
        show("stretch", m_token, {.crop = three_quarters});
        show("cover", m_token, {.crop = three_quarters, .fit = StageImageFit::Cover});
        show("contain", m_token, {.crop = three_quarters, .fit = StageImageFit::Contain});
    }

    void check_plain() { quarters({10, 10, 100, 50}, {kRed, kGreen, kBlue, kHalfWhite}, "plain"); }

    void check_everything()
    {
        check_plain();
        quarters({120, 10, 100, 50}, {kHalfWhite, kBlue, kGreen, kRed}, "flip x and y");
        quarters({230, 10, 100, 50}, {kBlue, kHalfWhite, kRed, kGreen}, "flip y");
        const Rgb dim = over({64, 0, 0}, 0.5, kPage);
        pixel(365, 22, dim, "tint and opacity");
        pixel(415, 47, over({32, 32, 32}, 0.25, kPage), "tint over partial alpha");
        // Color changes at 2/3 of the stretched crop and at 3/4 of the covering one.
        pixel(10 + 46, 90, kGreen, "stretch");
        pixel(10 + 38, 90, kRed, "stretch");
        pixel(90 + 46, 90, kRed, "cover");
        pixel(90 + 54, 90, kGreen, "cover");
        pixel(170 + 32, 84, kBar, "upper contain bar");
        pixel(170 + 32, 140, kBar, "lower contain bar");
        pixel(170 + 20, 101, kRed, "contain");
        pixel(170 + 54, 101, kGreen, "contain");
        pixel(262, 92, kRed, "inside scissor");
        pixel(262, 125, kYellow, "ordinary control inside scissor");
        pixel(310, 125, kPage, "ordinary control outside scissor");
        pixel(310, 92, kPage, "outside scissor");
        pixel(373, 83, kPage, "outside stencil");
        pixel(390, 100, kRed, "inside stencil");
        quarters({450, 80, 64, 64}, {kBlue, kRed, over({128, 128, 128}, 0.5, kBar), kGreen},
                 "turned clockwise");
        pixel(20, 180, kRed, "above lower control");
        pixel(100, 212, over({128, 128, 128}, 0.5, kYellow), "blends with lower control");
        pixel(60, 195, kYellow, "below upper control");
        pixel(145, 182, over({128, 0, 0}, 0.5, kPage), "opacity layer");
        // Linear white is 1/2 after Reinhard, which is 188 on display.
        pixel(280, 195, {188, 188, 188}, "resolved HDR");
        for (const int x : {60, 170, 280, 390, 500})
            pixel(x, 265, kPage, "invalid or forged token");
    }

    void plan()
    {
        m_steps.push_back({.name = "no image", .prepare = {}, .check = [this] {
                               pixel(35, 22, kPage, "nothing leased");
                               print("no-display", m_cost);
                           }});
        m_steps.push_back({.name = "one display",
                           .prepare =
                               [this] {
                                   m_token = m_ui->issue_stage_image(*m_context, m_sdr);
                                   show("plain", m_token);
                                   return m_token.serial != 0;
                               },
                           .check =
                               [this] {
                                   check_plain();
                                   m_one = m_cost;
                                   print("one-display", m_one);
                               }});
        m_steps.push_back(
            {.name = "seven displays",
             .prepare =
                 [this] {
                     show_plain_copies();
                     return true;
                 },
             .check =
                 [this] {
                     print("seven-displays", m_cost);
                     expect(m_cost.draws == m_one.draws + 6, "each display adds one draw");
                     expect(m_cost.passes == m_one.passes && m_cost.views == m_one.views,
                            "displays add no pass");
                     expect(m_cost.allocations == m_one.allocations &&
                                m_cost.textures == m_one.textures &&
                                m_cost.framebuffers == m_one.framebuffers,
                            "displays add no image copy");
                     expect(m_cost.blits == 0, "no blit or readback while rendering");
                 }});
        m_steps.push_back(
            {.name = "every display",
             .prepare =
                 [this] {
                     for (const char* id : {"scissor", "stencil", "turned", "between", "layer"})
                         show(id, m_token);
                     show("hdr", m_ui->issue_stage_image(*m_context, m_hdr));
                     show("forged", {m_token.serial + 1000000});
                     show("foreign", m_ui->issue_stage_image(*m_other_context, m_sdr));
                     show("empty", m_ui->issue_stage_image(*m_context, nullptr));
                     const auto linear = m_renderer->allocate_stage_group_surface({0, 0, 16, 16});
                     expect(linear &&
                                (linear.value()->format == RenderSurfaceFormat::Rgba8 ||
                                 m_ui->issue_stage_image(*m_context, linear.value()).serial == 0),
                            "a linear working target is refused");
                     return true;
                 },
             .check = [this] { check_everything(); }});
        m_steps.push_back(
            {.name = "not produced this frame",
             .prepare = {},
             .check = [this] { pixel(35, 22, kPage, "an image without a producer is not shown"); },
             .produce = false});
        m_steps.push_back({.name = "replacement",
                           .prepare =
                               [this] {
                                   m_replaced = true;
                                   return allocate() && m_ui->replace_stage_image(m_token, m_sdr);
                               },
                           .check =
                               [this] {
                                   pixel(35, 22, {0, 255, 255}, "replaced image");
                                   pixel(280, 195, kPage, "the replaced HDR target is gone");
                               }});
        m_steps.push_back({.name = "retired after submission",
                           .prepare = {},
                           .check =
                               [this] {
                                   pixel(35, 22, {0, 255, 255}, "the submitted frame is complete");
                                   expect(!m_ui->replace_stage_image(m_token, m_sdr),
                                          "a retired token stays retired");
                               },
                           .submitted =
                               [this] {
                                   m_ui->retire_stage_image(m_token);
                                   m_stale = m_sdr->surface;
                                   m_sdr.reset();
                                   // A new lease in the same frame must not recycle the target.
                                   auto next = m_renderer->allocate_stage_surface({0, 0, 128, 64});
                                   if (next)
                                       m_sdr = next.value();
                               }});
        m_steps.push_back({.name = "after retirement", .prepare = {}, .check = [this] {
                               pixel(35, 22, kPage, "a retired image is not shown");
                               expect(!m_renderer->render_host().live(m_stale),
                                      "the retired target was released");
                           }});
        m_steps.push_back({.name = "recreated device",
                           .prepare =
                               [this] {
                                   const auto lost = m_sdr;
                                   close();
                                   m_replaced = false;
                                   if (!open())
                                       return false;
                                   const auto old = m_token;
                                   m_token = m_ui->issue_stage_image(*m_context, m_sdr);
                                   show("plain", m_token);
                                   show("flip-y", old);
                                   show("flip-xy", m_ui->issue_stage_image(*m_context, lost));
                                   return m_token.serial != 0;
                               },
                           .check =
                               [this] {
                                   check_plain();
                                   pixel(255, 22, kPage, "a token from the lost device");
                                   pixel(145, 22, kPage, "a lease from the lost device");
                               }});
    }

    Platform m_platform;
    assets::AssetManager m_assets;
    // Empty, so a forged shader() decorator reaches the Material lookup.
    ShaderMaterialProject m_materials;
    RmlClock m_clock;
    Rml::ElementInstancerGeneric<StageImageElement> m_instancer;
    PresentationMetrics m_presentation;
    ResolvedContextMetrics m_metrics;
    std::unique_ptr<Renderer> m_renderer;
    std::unique_ptr<BgfxRenderInterface> m_ui;
    Rml::Context* m_context = nullptr;
    Rml::Context* m_other_context = nullptr;
    std::map<std::string, StageImageElement*> m_displays;
    RenderSurfaceLease m_sdr, m_hdr;
    RenderSurface m_stale;
    StageImageToken m_token;
    std::vector<Step> m_steps;
    Picture m_picture;
    Cost m_cost, m_one;
    std::string m_backend;
    const char* m_current = "start";
    std::uint64_t m_capture = 0;
    std::size_t m_step = 0;
    int m_frame = 0, m_checks = 0, m_failures = 0;
    bool m_rml_ready = false, m_bottom_left = false, m_replaced = false;
};

} // namespace

int run_stage_image_witness()
{
#if defined(__EMSCRIPTEN__)
    static Witness witness;
    if (!witness.start())
        return witness.report();
    emscripten_set_main_loop(
        [] {
            if (!witness.tick()) {
                emscripten_cancel_main_loop();
                (void)witness.report();
            }
        },
        0, false);
    return 0;
#else
    Witness witness;
    if (witness.start())
        while (witness.tick()) {}
    return witness.report();
#endif
}

} // namespace noveltea::sandbox
