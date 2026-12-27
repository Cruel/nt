#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/engine_tooling.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/runtime_preview_controller.hpp"
#include "noveltea/stage_presentation.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace noveltea;
using core::editor::StageOutputInspectionBlock;
using core::editor::StageOutputInspectionMode;
using Pixel = std::array<int, 3>;

constexpr std::uint32_t width = 960, height = 540;

// The runtime and editor shaders as one system root, the way the preview packages them.
struct SystemRoot {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
                                 ("noveltea-inspection-" + std::to_string(std::random_device{}()));
    SystemRoot()
    {
        const std::filesystem::path runtime{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
        constexpr auto recursive = std::filesystem::copy_options::recursive;
        std::filesystem::copy(runtime / "system", path, recursive);
        std::filesystem::copy(std::filesystem::path{NOVELTEA_TEST_EDITOR_ASSET_ROOT} /
                                  "editor-viewport",
                              path / "editor-viewport", recursive);
    }
    ~SystemRoot()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

struct Shutdown {
    Engine& engine;
    ~Shutdown() { engine.shutdown(); }
};

struct Picture {
    RendererScreenshotCapture image;
    // Positions are in the 1920 x 1080 Stage.
    Pixel at(int x, int y) const
    {
        const auto row = static_cast<std::uint32_t>(y) / 2;
        const auto line = image.yflip ? image.height - 1 - row : row;
        const auto offset = line * image.pitch + static_cast<std::uint32_t>(x) / 2 * 4;
        return {image.pixels[offset], image.pixels[offset + 1], image.pixels[offset + 2]};
    }
};

Picture capture(Engine& engine)
{
    static std::uint64_t id = 0;
    auto& renderer = EngineTooling::renderer(engine);
    // Settle the change that was just requested before its picture is taken.
    REQUIRE(engine.tick());
    REQUIRE(renderer.request_screenshot_capture({++id, width, height}));
    for (int frame = 0; frame < 30; ++frame) {
        REQUIRE(engine.tick());
        if (auto pixels = renderer.take_screenshot_capture()) {
            REQUIRE(pixels->width == width);
            REQUIRE(pixels->height == height);
            return {std::move(*pixels)};
        }
    }
    FAIL("Inspection readback did not complete");
    return {};
}

void check(const Picture& picture, int x, int y, Pixel expected)
{
    const auto actual = picture.at(x, y);
    CAPTURE(x, y, actual, expected);
    for (std::size_t c = 0; c < 3; ++c)
        CHECK(std::abs(actual[c] - expected[c]) <= 3);
}

std::string envelope(const std::string& stage)
{
    return R"({"schema":"noveltea.stage-preview","environment":{
        "profile":{"name":"project","nativeResolution":{"width":1920,"height":1080},
            "scalePolicy":{"ui":"inherit","text":"inherit"}},
        "project":{"referenceResolution":{"width":1920,"height":1080},
            "worldRasterPolicy":"capped","barColor":"#000000","accessibility":{
            "uiScale":{"enabled":true,"minimum":0.75,"maximum":2.0},
            "textScale":{"enabled":true,"minimum":0.75,"maximum":2.0}}}},
        "shaderMaterials":{"schema":"noveltea.shader-materials","shaders":{},"materials":{}},
        "mounts":[{"slotId":"first","stageId":"glow"}],
        "stages":[{"id":"glow",)" +
           stage + R"(}],"sampleTimeMs":750})";
}

// One gray square, then white ones that reach 1.5, 3, 6, 12 and 40 times display white. `feed`
// watches them without the monitor and the masked panel that show it.
std::string canvas_document()
{
    std::string nodes = R"({"id":"camera","camera":{"projection":"canvas-2d",
        "referenceSize":[1920,1080]}})";
    int index = 0;
    for (const char* strength : {"0", "0.5", "2", "5", "11", "39"}) {
        nodes += R"(,{"id":"lamp-)" + std::to_string(index) + R"(","bounds":{"x":)" +
                 std::to_string(60 + 310 * index) +
                 R"(,"y":100,"width":200,"height":200},"visualColor":")" +
                 (index ? "#ffffff" : "#808080") + R"(","compositing":{"emission":{"strength":)" +
                 strength + "}}}";
        ++index;
    }
    nodes += R"(,{"id":"monitor","bounds":{"x":60,"y":600,"width":640,"height":360},
        "visualOutput":{"surface":"feed"}})";
    nodes += R"(,{"id":"masked","bounds":{"x":760,"y":600,"width":640,"height":360},
        "visualColor":"#ffffff","compositing":{"mask":{"output":{"surface":"feed"},
        "channel":"a"}}})";
    const std::string camera = R"("camera":{"compositionInstances":[],"terminal":["camera"]})";
    const std::string hidden =
        R"("exclude":[{"compositionInstances":[],"terminal":["monitor"]},
        {"compositionInstances":[],"terminal":["masked"]}])";
    return envelope(R"("space":"canvas-2d","nodes":[)" + nodes + R"(],"outputs":[{)" + camera +
                    R"(,"target":{"kind":"viewport"},"colorPipeline":"hdr"},{)" + camera +
                    R"(,"target":{"kind":"surface","surface":"feed","scale":0.5,)" + hidden +
                    R"(},"colorPipeline":"hdr","bloom":{"threshold":1,"softKnee":0}},{)" + camera +
                    R"(,"target":{"kind":"surface","surface":"plain",)" + hidden + R"(}}])");
}
// A box above a floor, lit by one shadow-casting light.
std::string world_document()
{
    return envelope(R"("space":"world-3d","nodes":[
        {"id":"camera","transform":{"position":[0,0,10]},
         "camera":{"projection":"orthographic-3d","verticalSize":5.4}},
        {"id":"sun","transform":{"position":[0,0,5]},
         "light":{"kind":"directional","intensity":6,"castShadows":true}},
        {"id":"floor","mesh":{"primitive":"plane","size":[8,4,1]}},
        {"id":"box","transform":{"position":[0,0,1.5]},
         "mesh":{"primitive":"box","size":[1,1,0.2]}}],
        "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},
         "target":{"kind":"viewport"},"colorPipeline":"hdr","bloom":{}}])");
}

void open(Engine& engine, const SystemRoot& system, const std::string& data)
{
    REQUIRE(EngineTooling::initialize(
        engine,
        {.title = "HDR inspection",
         .width = width,
         .height = height,
         .resizable = false,
         .vsync = false},
        {.system_asset_root = system.path, .load_title_screen = false, .enable_audio = false},
        {.fixed_delta_seconds = 1.0 / 60.0, .preview_widget = true}));
    auto& preview = EngineTooling::preview(engine);
    REQUIRE(EngineTooling::renderer(engine).hdr_capability().supported);
    const auto decoded = core::editor::decode_editor_stage_preview_document_text(data);
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.json_pointer << ": " << diagnostic.message);
    REQUIRE(decoded);
    REQUIRE(preview.apply_focused_editor_document(
        {.request_id = "inspection",
         .apply_sequence = 1,
         .project_instance_id = "inspection",
         .resource_stage_generation = 1,
         .kind = core::editor::FocusedEditorDocumentKind::Stage,
         .record_id = "glow",
         .revision = "sha256:" + std::string(64, 'a'),
         .resource_revision = "sha256:" + std::string(64, 'b'),
         .resources = {},
         .data_json = data,
         .room_adapter = false}));
    for (int frame = 0; frame < 240 && !EngineTooling::focused_stage_view(engine); ++frame)
        REQUIRE(engine.tick());
    for (const auto& diagnostic : preview.preview_diagnostics())
        UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(EngineTooling::focused_stage_view(engine));
}
} // namespace

TEST_CASE("HDR inspection shows one Stage output and leaves the game picture and its feeds alone",
          "[gpu][spatial][hdr][bloom][focused-preview]")
{
    SystemRoot system;
    Engine engine;
    Shutdown shutdown{engine};
    open(engine, system, canvas_document());
    auto& renderer = EngineTooling::renderer(engine);

    // A live consumer outside the Stage picture. It samples the public feed in every frame.
    const Rect tile{1440, 600, 400, 225};
    const auto edit = [&] {
        const auto view = EngineTooling::focused_stage_view(engine);
        REQUIRE(view);
        REQUIRE(EngineTooling::set_focused_stage_overlay(
            engine, view->generation, "lease", [tile](const RealizedStageFrame& frame) {
                QuadBatch overlay;
                overlay.draw_colored_quad(tile, {0, 0, 0, 1});
                for (const auto& output : frame.outputs)
                    if (output.surface_id && output.surface_id->text() == "feed") {
                        QuadCommand quad;
                        quad.rect = tile;
                        quad.color = {1, 1, 1, 1};
                        quad.surface_source = output.surface->surface;
                        overlay.draw(quad);
                    }
                return overlay;
            }));
    };
    edit();
    const auto feed_lease = [&]() -> RenderSurfaceLease {
        const auto view = EngineTooling::focused_stage_view(engine);
        REQUIRE(view);
        for (const auto& output : view->frame->outputs)
            if (output.surface_id && output.surface_id->text() == "feed")
                return output.surface;
        return {};
    };
    core::editor::StageViewportInspectionRequest request{.project_instance_id = "inspection",
                                                         .record_id = "glow",
                                                         .revision =
                                                             "sha256:" + std::string(64, 'a'),
                                                         .request_seq = 1};
    const auto inspect = [&](std::uint32_t output, StageOutputInspectionMode mode) {
        const auto view = EngineTooling::focused_stage_view(engine);
        REQUIRE(view);
        request.output = {output, mode};
        REQUIRE(EngineTooling::set_focused_stage_inspection(engine, view->generation, request));
    };
    const auto report = [&] {
        auto result = EngineTooling::focused_stage_output_report(engine, request);
        REQUIRE(result);
        return *result;
    };
    const auto block = [&](StageOutputInspectionMode mode) {
        return report().blocks[static_cast<std::size_t>(mode)];
    };
    const auto check_tile = [&](const Picture& before, const Picture& after) {
        for (int y = 610; y < 820; y += 6)
            for (int x = 1444; x < 1836; x += 6)
                if (before.at(x, y) != after.at(x, y)) {
                    CAPTURE(x, y);
                    CHECK(before.at(x, y) == after.at(x, y));
                    return;
                }
    };

    const auto before = capture(engine);
    const auto lease = feed_lease();
    REQUIRE(lease);
    const auto idle = renderer.spatial_render_counters();
    // The feed glows between its lamps, both on the monitor and in the masked panel.
    CHECK(before.at(60 + (60 + 2 * 310 + 215) / 3, 600 + 200 / 3)[0] > 8);
    CHECK(before.at(760 + (60 + 2 * 310 + 215) / 3, 600 + 200 / 3)[0] > 8);

    // Squares keep their places, because the feed has the shape of the viewport.
    const auto lamp = [](int index) { return 160 + 310 * index; };
    const std::array<Pixel, 6> bands{Pixel{128, 128, 128}, {0, 64, 255}, {0, 255, 0},
                                     {255, 255, 0},        {255, 0, 0},  {255, 0, 255}};
    for (const std::uint32_t output : {0u, 1u}) {
        CAPTURE(output);
        inspect(output, StageOutputInspectionMode::HdrIntensity);
        const auto intensity = capture(engine);
        CHECK(report().failure.empty());
        for (int i = 0; i < 6; ++i)
            check(intensity, lamp(i), 200, bands[static_cast<std::size_t>(i)]);
        // Halos are not part of the scene.
        check(intensity, lamp(2) + 115, 200, {0, 0, 0});
        // The viewport output still shows the finished SDR feed on its monitor.
        if (output == 0)
            check(intensity, 60 + lamp(4) / 3, 600 + 200 / 3, {255, 255, 255});
        check_tile(before, intensity);
    }

    inspect(1, StageOutputInspectionMode::BloomThreshold);
    const auto threshold = capture(engine);
    check(threshold, lamp(0), 200, {0, 0, 0});
    check(threshold, lamp(1), 200, {188, 188, 188});
    check(threshold, lamp(2), 200, {255, 255, 255});
    check(threshold, lamp(2) + 115, 200, {0, 0, 0});
    check_tile(before, threshold);

    // Pausing neither moves the sample nor blocks the change.
    EngineTooling::set_preview_running(engine, false);
    inspect(1, StageOutputInspectionMode::Bloom);
    const auto bloom = capture(engine);
    CHECK(bloom.at(lamp(2) + 115, 200)[0] > 8);
    check_tile(before, bloom);
    EngineTooling::set_preview_running(engine, true);

    auto described = report();
    CHECK(described.resolved);
    CHECK(described.width == width / 2);
    CHECK(described.height == height / 2);
    CHECK(described.requested_pipeline == "hdr");
    CHECK(described.effective_pipeline == "hdr");
    CHECK(described.format == "rgba16f");
    CHECK(described.passes == 2 + stage_bloom_views);
    // RGBA8 output, RGBA16F scene and four RGBA16F levels.
    std::uint64_t bytes = 480 * 270 * (4 + 8);
    for (std::uint16_t level = 0; level < stage_bloom_levels; ++level) {
        const auto extent = stage_bloom_level_extent({480, 270}, level);
        bytes += std::uint64_t{extent.width} * extent.height * 8;
    }
    CHECK(described.bytes == bytes);
    CHECK(block(StageOutputInspectionMode::NoPostprocess) ==
          StageOutputInspectionBlock::NoPostprocess);

    // Blocked modes keep the whole picture instead of turning anything on.
    const auto same = [&](const Picture& picture) {
        return picture.image.pixels == before.image.pixels;
    };
    inspect(0, StageOutputInspectionMode::Bloom);
    CHECK(block(StageOutputInspectionMode::Bloom) == StageOutputInspectionBlock::BloomDisabled);
    CHECK(same(capture(engine)));
    inspect(2, StageOutputInspectionMode::HdrIntensity);
    CHECK(block(StageOutputInspectionMode::HdrIntensity) == StageOutputInspectionBlock::SdrOutput);
    CHECK(report().effective_pipeline == "sdr");
    CHECK(same(capture(engine)));
    inspect(7, StageOutputInspectionMode::Bloom);
    CHECK_FALSE(report().resolved);
    CHECK(same(capture(engine)));

    // Without room for the private image the public one stays, and the report says why.
    std::vector<RenderSurfaceLease> occupied;
    while (auto filler = renderer.allocate_stage_surface({0, 0, 2, 2}))
        occupied.push_back(std::move(filler).value());
    inspect(1, StageOutputInspectionMode::Bloom);
    CHECK(same(capture(engine)));
    CHECK_FALSE(report().failure.empty());
    occupied.clear();
    CHECK_FALSE(same(capture(engine)));
    CHECK(report().failure.empty());

    // A seek republishes the frame. The selected image follows it.
    REQUIRE(EngineTooling::set_focused_preview_sample_time(
        engine, {.generation = 1, .request_seq = 1, .sample_time_ms = 1500}));
    REQUIRE(engine.tick());
    edit();
    inspect(1, StageOutputInspectionMode::Bloom);
    CHECK(capture(engine).image.pixels == bloom.image.pixels);

    renderer.set_force_hdr_unsupported_for_test("No float targets.");
    CHECK(block(StageOutputInspectionMode::Bloom) == StageOutputInspectionBlock::HdrFallback);
    CHECK(report().fallback_reason == "No float targets.");
    CHECK(report().requested_pipeline == "hdr");
    CHECK(report().format == "rgba8");
    renderer.set_force_hdr_unsupported_for_test(std::nullopt);

    EngineTooling::clear_focused_stage_inspection(engine);
    CHECK(same(capture(engine)));
    CHECK(feed_lease() == lease);
    // Turning inspection off gives back every pass it added.
    CHECK(renderer.spatial_render_counters().passes == idle.passes);
}

TEST_CASE("HDR inspection of a World output reuses its shadows",
          "[gpu][spatial][hdr][bloom][focused-preview]")
{
    SystemRoot system;
    Engine engine;
    Shutdown shutdown{engine};
    open(engine, system, world_document());
    REQUIRE(EngineTooling::set_focused_stage_overlay(
        engine, EngineTooling::focused_stage_view(engine)->generation, "lease",
        [](const RealizedStageFrame&) { return QuadBatch{}; }));
    const auto before = capture(engine);
    // The camera and its shadow map.
    const auto passes = EngineTooling::renderer(engine).spatial_render_counters().passes;
    REQUIRE(passes >= 2);
    core::editor::StageViewportInspectionRequest request{.project_instance_id = "inspection",
                                                         .record_id = "glow",
                                                         .revision =
                                                             "sha256:" + std::string(64, 'a'),
                                                         .request_seq = 1};
    for (const auto mode :
         {StageOutputInspectionMode::HdrIntensity, StageOutputInspectionMode::Bloom}) {
        request.output = {0, mode};
        REQUIRE(EngineTooling::set_focused_stage_inspection(
            engine, EngineTooling::focused_stage_view(engine)->generation, request));
        const auto shown = capture(engine);
        const auto report = EngineTooling::focused_stage_output_report(engine, request);
        REQUIRE(report);
        CHECK(report->failure.empty());
        CHECK(shown.image.pixels != before.image.pixels);
        // One more camera draw and its bloom, but no second shadow map.
        const auto extra = 1 + (mode == StageOutputInspectionMode::Bloom ? stage_bloom_views : 0);
        CHECK(EngineTooling::renderer(engine).spatial_render_counters().passes == passes + extra);
    }
    EngineTooling::clear_focused_stage_inspection(engine);
    CHECK(capture(engine).image.pixels == before.image.pixels);
}
