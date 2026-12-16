#include "noveltea/core/editor_preview_contracts.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/active_text_layout.hpp"
#include "noveltea/engine_tooling.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/render/stage_text_resources.hpp"
#include "noveltea/runtime_preview_controller.hpp"
#include "noveltea/stage_presentation.hpp"

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>

namespace noveltea::host {
namespace {
using Json = jsoncons::json;

Json load_json(const std::filesystem::path& path)
{
    std::ifstream input(path);
    REQUIRE(input.good());
    return noveltea::core::json_access::parse(input).value();
}

struct EngineShutdown {
    Engine& engine;
    ~EngineShutdown() { engine.shutdown(); }
};

RendererScreenshotCapture capture(Engine& engine, std::uint64_t id,
                                  const std::function<void()>& first_tick = {})
{
    auto& renderer = EngineTooling::renderer(engine);
    REQUIRE(renderer.request_screenshot_capture({id, 1280, 720}));
    for (int frame = 0; frame < 30; ++frame) {
        REQUIRE(engine.tick());
        if (frame == 0 && first_tick)
            first_tick();
        if (auto pixels = renderer.take_screenshot_capture()) {
            REQUIRE(pixels->request_id == id);
            REQUIRE(pixels->width == 1280);
            REQUIRE(pixels->height == 720);
            REQUIRE(pixels->format == RendererScreenshotPixelFormat::Rgba8);
            REQUIRE(pixels->pixels.size() == pixels->pitch * pixels->height);
            return std::move(*pixels);
        }
    }
    FAIL("Focused Stage pixel readback did not complete");
    return {};
}

void check_region(const RendererScreenshotCapture& image, int x, int y, std::array<int, 3> expected)
{
    for (int row = y - 2; row <= y + 2; ++row)
        for (int column = x - 2; column <= x + 2; ++column) {
            const auto scanline = image.yflip ? image.height - 1 - row : row;
            const auto offset = scanline * image.pitch + column * 4;
            for (std::size_t channel = 0; channel < expected.size(); ++channel) {
                INFO("Region (" << x << "," << y << "), pixel (" << column << "," << row
                                << "), channel " << channel);
                CHECK(std::abs(static_cast<int>(image.pixels[offset + channel]) -
                               expected[channel]) <= 12);
            }
        }
}

TEST_CASE("Fixture C focused presenter random access pixel readback", "[fixture-c][gpu]")
{
    // The fixture harness extracts the compiled package and its manifest
    // projection. Do not substitute synthetic Stage definitions or assets.
    const auto* directory = std::getenv("NOVELTEA_FIXTURE_C_COMPILED");
    REQUIRE(directory != nullptr);
    const std::filesystem::path root(directory);
    const auto game = load_json(root / "game");
    const auto materials = load_json(root / "shader-materials.json");
    const auto resources = load_json(root / "focused-resources.json");
    const auto& settings = game.at("settings");
    Json display = settings.at("display");
    display["accessibility"] = settings.at("accessibility");
    Json mounts = Json::array();
    for (const auto& mount : (game.at("roomStageMounts").at("hall")).array_range())
        mounts.push_back(jsoncons::json::object(
            {{"slotId", mount.at("slotId")}, {"stageId", mount.at("stage").at("id")}}));
    const Json document = jsoncons::json::object(
        {{"schema", "noveltea.stage-preview"},
         {"environment",
          jsoncons::json::object(
              {{"profile", jsoncons::json::object(
                               {{"name", "project"},
                                {"nativeResolution",
                                 jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
                                {"scalePolicy", jsoncons::json::object(
                                                    {{"ui", "inherit"}, {"text", "inherit"}})}})},
               {"project", display}})},
         {"stages", game.at("stages")},
         {"compositions", game.at("compositions")},
         {"mounts", mounts},
         {"motionTracks", game.at("motionTracks")},
         {"animations", game.at("resources").at("animations")},
         {"layouts", Json::array()},
         {"shaderMaterials", materials},
         {"sampleTimeMs", 0}});
    core::editor::FocusedEditorDocumentRequest request{
        .request_id = "fixture-c",
        .apply_sequence = 1,
        .project_instance_id = "fixture-c",
        .resource_stage_generation = 1,
        .kind = core::editor::FocusedEditorDocumentKind::Stage,
        .record_id = "hall",
        .revision = "sha256:" + std::string(64, 'a'),
        .resource_revision = "sha256:" + std::string(64, 'b'),
        .resources = {},
        .data_json = noveltea::core::json_access::dump(document),
        .room_adapter = false};
    for (const auto& resource : (resources).array_range()) {
        core::editor::FocusedEditorManifestProjection entry{
            .resource_id = resource.at("resourceId").as<std::string>(),
            .source_kind = resource.at("sourceKind").as<std::string>(),
            .logical_path = resource.at("logicalPath").as<std::string>(),
            .content_hash = resource.at("contentHash").as<std::string>(),
            .byte_size = resource.at("byteSize").as<std::uint64_t>(),
            .kind = resource.at("kind").as<std::string>()};
        if (entry.source_kind == "authoring-asset") {
            entry.asset_id = resource.at("assetId").as<std::string>();
            entry.sampling = resource.at("sampling").as<std::string>();
            entry.width = resource.at("width").as<std::uint32_t>();
            entry.height = resource.at("height").as<std::uint32_t>();
        } else {
            entry.shader_id = resource.at("shaderId").as<std::string>();
            entry.shader_stage = resource.at("shaderStage").as<std::string>();
            entry.shader_variant = core::editor::EditorPreviewShaderVariant::Glsl330;
        }
        request.resources.push_back(std::move(entry));
    }
    Engine engine;
    EngineShutdown shutdown{engine};
    const std::filesystem::path runtime_assets{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
    REQUIRE(EngineTooling::initialize(engine,
                                      {.title = "Fixture C focused scrub",
                                       .width = 1280,
                                       .height = 720,
                                       .resizable = false,
                                       .vsync = false},
                                      {.system_asset_root = runtime_assets / "system",
                                       .project_asset_root = root,
                                       .load_title_screen = false,
                                       .enable_audio = false},
                                      {.fixed_delta_seconds = 1.0 / 60.0, .preview_widget = true}));
    auto& preview = EngineTooling::preview(engine);
    auto neutral_request = request;
    REQUIRE(preview.apply_focused_editor_document(std::move(request)));
    for (int frame = 0; frame < 120 && !EngineTooling::focused_stage_view(engine); ++frame)
        REQUIRE(engine.tick());
    for (const auto& diagnostic : preview.preview_diagnostics())
        INFO(diagnostic.code << ": " << diagnostic.message);
    auto view = EngineTooling::focused_stage_view(engine);
    REQUIRE(view);
    REQUIRE(view->frame->snapshot->stages.size() == 2);
    std::size_t drivers = 0;
    for (const auto& stage : view->frame->snapshot->stages)
        for (const auto& node : stage.nodes)
            drivers += node.reactive_drivers.size();
    REQUIRE(drivers == 6);
    // Sample requests use the admitted document apply sequence, not the
    // Stage backend's independent occurrence generation.
    constexpr std::uint64_t generation = 1;
    // A deliberately non-neutral pointer is held across the samples.
    SDL_Event pointer{};
    pointer.type = SDL_EVENT_MOUSE_MOTION;
    pointer.motion.x = 1200;
    pointer.motion.y = 80;
    REQUIRE(SDL_PushEvent(&pointer));

    std::optional<RendererScreenshotCapture> repeated;
    const std::array<std::uint64_t, 4> times{1250, 250, 750, 250};
    const std::array<int, 4> left_x{310, 190, 250, 190};
    const std::array<int, 4> right_x{768, 708, 738, 708};
    std::array<RendererScreenshotCapture, 4> driver_samples;
    for (std::size_t i = 0; i < times.size(); ++i) {
        INFO("Absolute sample " << times[i] << " ms");
        REQUIRE(
            EngineTooling::set_focused_preview_sample_time(engine, {generation, i + 1, times[i]}));
        REQUIRE(engine.tick());
        const auto image = capture(engine, i + 1);
        check_region(image, 640, 480, {224, 32, 32});
        // Mid-track RGB values are derived from the authored opacity and
        // strength interpolation (not from a renderer-generated golden).
        const std::array<std::array<int, 3>, 4> left_colors{
            {{22, 181, 34}, {32, 143, 37}, {28, 163, 35}, {32, 143, 37}}};
        check_region(image, left_x[i], 120, left_colors[i]);
        // The right instance uses the half-rate and white/pink input.
        const std::array<std::array<int, 3>, 4> right_colors{
            {{151, 90, 96}, {143, 81, 85}, {151, 86, 90}, {143, 81, 85}}};
        check_region(image, right_x[i], 120, right_colors[i]);
        const auto* sample = EngineTooling::focused_stage_sampled_frame(engine);
        REQUIRE(sample);
        for (const auto& output : sample->outputs)
            CHECK_FALSE(output.reactive_visual_only);
        CHECK(preview.events().empty());
        if (times[i] == 250) {
            if (repeated)
                CHECK(image.pixels == repeated->pixels);
            else
                repeated = image;
        }
        driver_samples[i] = image;
    }

    // Render a control with exactly the same authored track, attachments,
    // resources and mount inputs, removing only the three driver definitions.
    // Equality of every byte is stronger than the RGB-region tolerance.
    auto neutral_document = document;
    for (auto& composition : (neutral_document["compositions"]).array_range())
        for (auto& node : (composition["nodes"]).array_range())
            node.erase("reactiveDrivers");
    neutral_request.request_id = "fixture-c-neutral-control";
    neutral_request.apply_sequence = 2;
    neutral_request.revision = "sha256:" + std::string(64, 'c');
    neutral_request.data_json = noveltea::core::json_access::dump(neutral_document);
    REQUIRE(preview.apply_focused_editor_document(std::move(neutral_request)));
    for (int frame = 0; frame < 120; ++frame) {
        REQUIRE(engine.tick());
        const auto current = EngineTooling::focused_stage_view(engine);
        if (current && current->revision == "sha256:" + std::string(64, 'c'))
            break;
    }
    const auto control = EngineTooling::focused_stage_view(engine);
    REQUIRE(control);
    REQUIRE(control->revision == "sha256:" + std::string(64, 'c'));
    for (const auto& stage : control->frame->snapshot->stages)
        for (const auto& node : stage.nodes)
            CHECK(node.reactive_drivers.empty());
    for (std::size_t i = 0; i < times.size(); ++i) {
        REQUIRE(EngineTooling::set_focused_preview_sample_time(engine, {2, i + 1, times[i]}));
        REQUIRE(engine.tick());
        const auto image = capture(engine, i + 5);
        CHECK(image.pixels == driver_samples[i].pixels);
        CHECK(preview.events().empty());
    }
}

TEST_CASE("Fixture E inline and standalone Stage absolute scrub", "[.][fixture-e][gpu]")
{
    const auto* directory = std::getenv("NOVELTEA_FIXTURE_E_FOCUSED");
    const auto* output = std::getenv("NOVELTEA_FIXTURE_E_SAMPLES");
    REQUIRE(directory);
    REQUIRE(output);
    const std::filesystem::path root(directory);
    auto decoded = core::editor::decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(load_json(root / "focused-document.json")));
    REQUIRE(decoded);
    auto request = std::move(decoded).value();
    REQUIRE_FALSE(request.static_only);
    REQUIRE_FALSE(request.room_adapter);
    const auto generation = request.apply_sequence;
    Engine engine;
    EngineShutdown shutdown{engine};
    const std::filesystem::path runtime_assets{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
    REQUIRE(EngineTooling::initialize(engine,
                                      {.title = "Fixture E focused scrub",
                                       .width = 1280,
                                       .height = 720,
                                       .resizable = false,
                                       .vsync = false},
                                      {.system_asset_root = runtime_assets / "system",
                                       .project_asset_root = root,
                                       .load_title_screen = false,
                                       .enable_audio = false},
                                      {.fixed_delta_seconds = 1.0 / 60.0, .preview_widget = true}));
    auto& preview = EngineTooling::preview(engine);
    REQUIRE(preview.apply_focused_editor_document(std::move(request)));
    for (int frame = 0; frame < 240 && !EngineTooling::focused_stage_view(engine); ++frame)
        REQUIRE(engine.tick());
    for (const auto& diagnostic : preview.preview_diagnostics())
        INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(EngineTooling::focused_stage_view(engine));
    SDL_Event pointer{};
    pointer.type = SDL_EVENT_MOUSE_MOTION;
    pointer.motion.x = 1200;
    pointer.motion.y = 80;
    REQUIRE(SDL_PushEvent(&pointer));
    const std::array<std::uint64_t, 4> times{0, 1000, 500, 1000};
    std::optional<RendererScreenshotCapture> endpoint;
    for (std::size_t i = 0; i < times.size(); ++i) {
        REQUIRE(
            EngineTooling::set_focused_preview_sample_time(engine, {generation, i + 1, times[i]}));
        REQUIRE(engine.tick());
        const auto image = capture(engine, i + 1);
        REQUIRE(EngineTooling::focused_stage_sampled_frame(engine));
        for (const auto& sampled : EngineTooling::focused_stage_sampled_frame(engine)->outputs)
            CHECK_FALSE(sampled.reactive_visual_only);
        CHECK(preview.events().empty());
        if (times[i] == 1000) {
            if (endpoint)
                CHECK(image.pixels == endpoint->pixels);
            else
                endpoint = image;
        }
        std::ofstream file(std::filesystem::path(output) / (std::to_string(i) + ".rgba"),
                           std::ios::binary);
        for (std::uint32_t row = 0; row < image.height; ++row) {
            const auto source = image.yflip ? image.height - 1 - row : row;
            file.write(reinterpret_cast<const char*>(image.pixels.data() + source * image.pitch),
                       image.width * 4);
        }
        REQUIRE(file.good());
    }
}

TEST_CASE("Focused Typography playback uses native page and hard-wait state",
          "[.][typography-preview][gpu]")
{
    const auto* directory = std::getenv("NOVELTEA_STAGE_TEXT_FOCUSED");
    REQUIRE(directory);
    const std::filesystem::path root(directory);
    auto decoded = core::editor::decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(load_json(root / "focused-document.json")));
    REQUIRE(decoded);
    auto request = std::move(decoded).value();
    REQUIRE(request.text_style_adapter);
    const auto generation = request.apply_sequence;
    Engine engine;
    EngineShutdown shutdown{engine};
    const std::filesystem::path runtime_assets{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
    REQUIRE(EngineTooling::initialize(engine,
                                      {.title = "Typography playback",
                                       .width = 1280,
                                       .height = 720,
                                       .resizable = false,
                                       .vsync = false},
                                      {.system_asset_root = runtime_assets / "system",
                                       .project_asset_root = root,
                                       .load_title_screen = false,
                                       .enable_audio = false},
                                      {.fixed_delta_seconds = 0.025, .preview_widget = true}));
    auto& preview = EngineTooling::preview(engine);
    REQUIRE(preview.apply_focused_editor_document(std::move(request)));
    for (int frame = 0; frame < 240 && !EngineTooling::focused_stage_view(engine); ++frame)
        REQUIRE(engine.tick());
    for (const auto& diagnostic : preview.preview_diagnostics())
        INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(EngineTooling::focused_stage_view(engine));
    const auto text = [&]() -> const PreparedStageText& {
        const auto view = EngineTooling::focused_stage_view(engine);
        REQUIRE(view);
        REQUIRE(view->frame->texts.size() == 1);
        return view->frame->texts.begin()->second;
    };
    REQUIRE(text().preview_pages);
    CHECK(text().preview_pages->layouts.size() == 2);
    using Action = core::editor::FocusedPreviewSampleTimeRequest::TextPlaybackAction;
    std::uint64_t sequence = 0;
    const auto sample = [&](std::uint64_t ms, Action action) {
        REQUIRE(EngineTooling::set_focused_preview_sample_time(
            engine, {generation, ++sequence, ms, action}));
        REQUIRE(engine.tick());
    };
    sample(1000, Action::Advance);
    CHECK(text().preview_playback.state.inline_wait);
    sample(1000, Action::Click);
    sample(1000, Action::Click);
    CHECK(text().preview_playback.state.locked);
    sample(1100, Action::Click);
    CHECK(text().preview_playback.state.locked);
    sample(1800, Action::Advance);
    CHECK(text().preview_playback.state.pacing_complete);
    sample(1800, Action::Click);
    CHECK(text().preview_playback.page == 1);
    sample(2800, Action::Advance);
    CHECK(text().preview_playback.state.pacing_complete);
    CHECK(text().layout->visible_text == "Next page");
    const auto image = capture(engine, 1);
    if (const auto* parity = std::getenv("NOVELTEA_STAGE_TEXT_PARITY")) {
        std::ofstream out(parity, std::ios::binary);
        for (std::uint32_t row = 0; row < image.height; ++row) {
            const auto source = image.yflip ? image.height - 1 - row : row;
            out.write(reinterpret_cast<const char*>(image.pixels.data() + source * image.pitch),
                      image.width * 4);
        }
        REQUIRE(out.good());
    }
    CHECK_FALSE(EngineTooling::set_focused_preview_sample_time(
        engine, {generation, sequence, 0, Action::Replay}));
    sample(0, Action::Replay);
    CHECK(text().preview_playback.page == 0);
    CHECK(text().preview_playback.state.reveal_progress == 0.f);
    sample(2800, Action::Sample);
    CHECK(text().preview_playback.state.inline_wait);
}

TEST_CASE("Focused Stage Text admits localized private fonts and scrubs reveal",
          "[.][stage-text][gpu]")
{
    const auto* directory = std::getenv("NOVELTEA_STAGE_TEXT_FOCUSED");
    REQUIRE(directory != nullptr);
    const std::filesystem::path root(directory);
    const auto envelope = load_json(root / "focused-document.json");
    auto decoded = core::editor::decode_focused_editor_document_request_text(
        noveltea::core::json_access::dump(envelope));
    REQUIRE(decoded);
    auto request = std::move(decoded).value();
    REQUIRE_FALSE(request.static_only);
    auto rejected = request;
    const auto generation = request.apply_sequence;
    Engine engine;
    EngineShutdown shutdown{engine};
    const std::filesystem::path runtime_assets{NOVELTEA_TEST_RUNTIME_ASSET_ROOT};
    REQUIRE(EngineTooling::initialize(engine,
                                      {.title = "Stage Text focused scrub",
                                       .width = 1280,
                                       .height = 720,
                                       .resizable = false,
                                       .vsync = false},
                                      {.system_asset_root = runtime_assets / "system",
                                       .project_asset_root = root,
                                       .load_title_screen = false,
                                       .enable_audio = false},
                                      {.fixed_delta_seconds = 0.025, .preview_widget = true}));
    auto& preview = EngineTooling::preview(engine);
    REQUIRE(preview.apply_focused_editor_document(std::move(request)));
    for (int frame = 0; frame < 240 && !EngineTooling::focused_stage_view(engine); ++frame)
        REQUIRE(engine.tick());
    for (const auto& diagnostic : preview.preview_diagnostics())
        INFO(diagnostic.code << ": " << diagnostic.message);
    const auto view = EngineTooling::focused_stage_view(engine);
    REQUIRE(view);
    const auto revision = std::string(view->revision);
    REQUIRE(view->frame->texts.size() == 1);
    const auto& text = view->frame->texts.begin()->second;
    REQUIRE(text.fonts.size() == 1);
    REQUIRE(text.layout);
    REQUIRE_FALSE(text.layout->glyphs.empty());
    REQUIRE(text.material_resources);
    const auto binding_key =
        std::pair{std::string("caption-fx"), std::vector<MaterialTextureOverride>{}};
    REQUIRE(text.material_resources->bindings.contains(binding_key));
    const auto retained_text = text;
    const auto retained_program = text.material_resources->bindings.at(binding_key).program->handle;
    CHECK(text.layout->visible_text == "\xef\xbf\xbc Localized Stage Text");
    const auto icon_id = core::AssetId::create("red").value();
    REQUIRE(text.material_resources->icons.contains(icon_id));
    const auto retained_icon = text.material_resources->icons.at(icon_id)->handle;
    CHECK(text.fonts.front()->resolved_alias.starts_with("__focused-text/"));
    for (const auto& glyph : text.layout->glyphs) {
        if (glyph.icon) {
            CHECK(glyph.icon->asset_id == icon_id);
            CHECK(glyph.icon->texture.handle == retained_icon);
            continue;
        }
        CHECK(glyph.has_shaped_glyph);
        CHECK(glyph.shaped_glyph.font != text.fonts.front()->face);
        CHECK((glyph.shaped_glyph.synthetic_font_style & TextFontBold) == 0u);
    }
    const auto count_white = [](const RendererScreenshotCapture& image) {
        std::size_t count = 0;
        for (std::uint32_t row = 0; row < image.height; ++row)
            for (std::uint32_t col = 0; col < image.width; ++col) {
                const auto p = row * image.pitch + col * 4;
                if (image.pixels[p] > 180 && image.pixels[p + 1] > 180 && image.pixels[p + 2] > 180)
                    ++count;
            }
        return count;
    };
    const auto count_red = [](const RendererScreenshotCapture& image) {
        std::size_t count = 0;
        const bool rgba = image.format == RendererScreenshotPixelFormat::Rgba8;
        for (std::uint32_t row = 0; row < image.height; ++row)
            for (std::uint32_t col = 0; col < image.width; ++col) {
                const auto p = row * image.pitch + col * 4;
                if (image.pixels[p + (rgba ? 0 : 2)] > 180 && image.pixels[p + 1] < 40 &&
                    image.pixels[p + (rgba ? 2 : 0)] < 40)
                    ++count;
            }
        return count;
    };
    const auto live_reveal = [&]() -> double {
        const auto current = EngineTooling::focused_stage_view(engine);
        REQUIRE(current);
        for (const auto& output : current->frame->outputs)
            for (const auto& command : output.batch.commands())
                if (command.text)
                    return command.text->reveal;
        FAIL("Stage Text paint missing from live output");
        return 0;
    };
    // At 25 ms fixed steps, capture the next rendered sample at exactly 500 ms.
    for (int frame = 0; frame < 40 && live_reveal() < 0.475 - 1e-6; ++frame)
        REQUIRE(engine.tick());
    std::uint64_t live_ms = 0;
    const auto live = capture(engine, 10, [&] {
        live_ms = static_cast<std::uint64_t>(std::llround(live_reveal() * 1000));
    });
    REQUIRE(live_ms == 500);
    REQUIRE(EngineTooling::set_focused_preview_sample_time(engine, {generation, 1, live_ms}));
    REQUIRE(engine.tick());
    CHECK(capture(engine, 11).pixels == live.pixels);

    const std::array<std::uint64_t, 4> times{0, 1000, 500, 1000};
    std::array<RendererScreenshotCapture, 4> images;
    for (std::size_t i = 0; i < times.size(); ++i) {
        REQUIRE(
            EngineTooling::set_focused_preview_sample_time(engine, {generation, i + 2, times[i]}));
        REQUIRE(engine.tick());
        images[i] = capture(engine, i + 1);
    }
    CHECK(count_white(images[0]) == 0);
    CHECK(count_white(images[1]) > 100);
    CHECK(count_white(images[2]) > 0);
    CHECK(count_white(images[2]) < count_white(images[1]));
    CHECK(count_red(images[0]) == 0);
    CHECK(count_red(images[1]) > 100);
    CHECK(count_red(images[2]) == count_red(images[1]));
    CHECK(images[1].pixels == images[3].pixels);
    // Transport the matched sample to the CLI comparison without persisting
    // generated images or changing the project fixture.
    if (const auto* parity = std::getenv("NOVELTEA_STAGE_TEXT_PARITY")) {
        std::ofstream out(parity, std::ios::binary);
        const auto& image = images[2];
        for (std::uint32_t row = 0; row < image.height; ++row) {
            const auto source = image.yflip ? image.height - 1 - row : row;
            out.write(reinterpret_cast<const char*>(image.pixels.data() + source * image.pitch),
                      image.width * 4);
        }
        REQUIRE(out.good());
    }

    // A candidate referencing a missing Font Family must not replace the
    // previously admitted text or its resource lease set.
    auto data = noveltea::core::json_access::parse(rejected.data_json).value();
    data["typography"]["styles"]["caption-style"]["fontFamily"] = "not-admitted";
    rejected.apply_sequence = generation + 1;
    rejected.request_id = "invalid-text-candidate";
    rejected.revision = "sha256:" + std::string(64, 'c');
    rejected.data_json = noveltea::core::json_access::dump(data);
    (void)preview.apply_focused_editor_document(std::move(rejected));
    for (int frame = 0; frame < 20; ++frame)
        REQUIRE(engine.tick());
    REQUIRE(EngineTooling::focused_stage_view(engine));
    CHECK(EngineTooling::focused_stage_view(engine)->revision == revision);
    CHECK(capture(engine, 5).pixels == images[1].pixels);

    // Rebind a catalog that cannot resolve the previous Material. An admitted
    // replay must bind the exact previous program and Material leases.
    ShaderMaterialProject replacement;
    auto& renderer = EngineTooling::renderer(engine);
    renderer.set_shader_material_project(&replacement);
    const StageTextPaint replay{.layout = retained_text.layout,
                                .transform = core::identity_matrix,
                                .material_resources = retained_text.material_resources};
    CHECK(renderer.prepare_stage_text_draw(replay, true).has_value());
    CHECK(retained_text.material_resources->bindings.at(binding_key).program->handle ==
          retained_program);
    CHECK(retained_text.material_resources->icons.at(icon_id)->handle == retained_icon);

    // The retained packet needs neither a current catalog nor fresh transient
    // allocation. A rejected larger budget leaves its previous reservation
    // intact. A failure after preparing the first batch must rewind both
    // arenas, including the glyph slices, before the replay is attempted.
    QuadBatch valid;
    valid.draw(QuadCommand{.text = replay});
    auto invalid_paint = replay;
    auto invalid_layout = std::make_shared<ActiveTextLayout>(*replay.layout);
    REQUIRE(invalid_layout->glyphs.front().icon);
    invalid_layout->glyphs.front().icon->texture = {};
    invalid_paint.layout = invalid_layout;
    QuadBatch invalid;
    invalid.draw(QuadCommand{.rect = {0, 0, 10, 10}});
    invalid.draw(QuadCommand{.text = invalid_paint});
    const QuadBatch* candidate_batches[] = {&valid, &invalid};
    REQUIRE(renderer.admit_direct_canvas(candidate_batches, 3));
    const QuadBatch* replay_batches[] = {&valid};
    auto replay_packets = renderer.retain_direct_canvas(replay_batches);
    REQUIRE(replay_packets);
    CHECK_FALSE(renderer.admit_direct_canvas(candidate_batches, 3, nullptr, SIZE_MAX));
    for (int attempt = 0; attempt < 10; ++attempt) {
        auto failed = renderer.prepare_direct_canvas(candidate_batches);
        REQUIRE_FALSE(failed);
        CHECK(failed.error().front().code == "stage.text_submission_failed");
    }
    CHECK(renderer.prepare_direct_canvas(replay_packets.value()));
    renderer.set_shader_material_project(nullptr);
}
} // namespace
} // namespace noveltea::host
