#include "devtools/debug_ui.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/platform.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/stage_presentation.hpp"
#include "platform/sdl/sdl_platform.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"

#include <bgfx/bgfx.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace {
struct DebugCompositionFixture {
    noveltea::Platform platform;
    noveltea::assets::AssetManager assets;
    noveltea::Renderer renderer;
    noveltea::DebugUI debug_ui;
    bgfx::TextureHandle color = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle readback = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle sprite_texture = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle framebuffer = BGFX_INVALID_HANDLE;
    std::vector<std::array<std::uint8_t, 4>> pixels;

    ~DebugCompositionFixture()
    {
        debug_ui.shutdown();
        if (bgfx::isValid(framebuffer))
            bgfx::destroy(framebuffer);
        if (bgfx::isValid(color))
            bgfx::destroy(color);
        if (bgfx::isValid(readback))
            bgfx::destroy(readback);
        if (bgfx::isValid(sprite_texture))
            bgfx::destroy(sprite_texture);
        renderer.shutdown();
    }
};
} // namespace

TEST_CASE("Canvas Stage outputs retain painter order, clip and quad merging", "[gpu][spatial]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    struct TexturePins final : assets::AssetLeaseControl<assets::TextureAsset> {
        assets::TextureAsset texture;
        assets::AssetCacheKey key;
        int pins = 0;
        void assert_owner_thread() const noexcept override {}
        void retain_pin_on_owner() noexcept override { ++pins; }
        void release_pin_on_owner() noexcept override { --pins; }
        void mark_used_on_owner() noexcept override {}
        const assets::TextureAsset& asset_on_owner() const noexcept override { return texture; }
        const assets::AssetCacheKey& cache_key_on_owner() const noexcept override { return key; }
    };
    struct ColorResources final : SpriteResourceResolver {
        std::map<AssetId, std::shared_ptr<TexturePins>> textures;
        Result<PreparedSpriteVisual, Diagnostics> resolve(std::optional<AssetId> asset,
                                                          std::optional<core::MaterialId>,
                                                          std::string_view) override
        {
            PreparedSpriteVisual visual;
            if (asset) {
                auto control = textures.at(*asset);
                control->retain_pin_on_owner();
                visual.texture_lease =
                    assets::AssetLease<assets::TextureAsset>::adopt_existing_pin_on_owner(control);
                visual.texture = control->texture;
            }
            return Result<PreparedSpriteVisual, Diagnostics>::success(std::move(visual));
        }
    } resources;
    constexpr std::uint16_t size = 128;
    DebugCompositionFixture fixture;
    REQUIRE(fixture.platform.initialize(
        {.title = "Stage Canvas", .width = size, .height = size, .vsync = false}));
    fixture.assets.mount_directory("system",
                                   std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system");
    const auto handles = fixture.platform.native_window_handles();
    const auto presentation = make_presentation_metrics(fixture.platform.surface(),
                                                        {.reference = {.size = {size, size}}});
    REQUIRE(presentation);
    REQUIRE(fixture.renderer.initialize({.native_display = handles.display,
                                         .native_window = handles.window,
                                         .native_window_type = handles.type,
                                         .presentation = presentation.value(),
                                         .vsync = false,
                                         .assets = &fixture.assets}));
    fixture.color =
        bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    fixture.readback = bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8,
                                             BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    REQUIRE(bgfx::isValid(fixture.color));
    REQUIRE(bgfx::isValid(fixture.readback));
    fixture.framebuffer = bgfx::createFrameBuffer(1, &fixture.color, false);
    REQUIRE(bgfx::isValid(fixture.framebuffer));
    const std::uint32_t white = 0xffffffff;
    fixture.sprite_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                   bgfx::copy(&white, sizeof(white)));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    const auto previous_asset = AssetId::create("previous").value();
    const auto current_asset = AssetId::create("current").value();
    const auto candidate_asset = AssetId::create("candidate").value();
    for (const auto& id : {previous_asset, current_asset, candidate_asset}) {
        auto control = std::make_shared<TexturePins>();
        control->texture.handle = fixture.sprite_texture.idx;
        control->texture.width = control->texture.height = 1;
        resources.textures.emplace(id, std::move(control));
    }

    SpatialDefinitions definitions;
    const auto make_stage = [&](const char* name, Color color, Rect viewport, Rect bounds,
                                bool duplicate) {
        StageNode camera{.id = StageNodeId::create("camera").value()};
        camera.attachments.emplace_back(Camera{Canvas2D{{size, size}, 1, 100}});
        StageNode sprite{.id = StageNodeId::create("sprite").value()};
        sprite.attachments.emplace_back(core::Visual{
            .source = std::nullopt, .material = std::nullopt, .color = color, .bounds = bounds});
        if (duplicate)
            sprite.attachments.push_back(sprite.attachments.front());
        return Stage{StageId::create(name).value(),
                     StageSpace::Canvas2D,
                     {camera, sprite},
                     {{{{}, {camera.id}}, ViewportOutput{.bounds = viewport}}}};
    };
    const auto lower = make_stage("lower", {1, 0, 0, 1}, {0, 0, 1, 1}, {0, 0, size, size}, true);
    auto upper = make_stage("upper", {0, 0, 1, 1}, {0.25f, 0.25f, 0.5f, 0.5f},
                            {-size, -size, size * 3, size * 3}, false);
    bool flattened = false;
    bool fail_material = false;
    bool exhaust = false;
    SECTION("direct Canvas")
    {
        SECTION("ordinary submission") {}
        SECTION("candidate geometry exhaustion") { exhaust = true; }
        SECTION("candidate second batch Material failure") { fail_material = true; }
    }
    SECTION("nested flattened Canvas with subdivided mesh")
    {
        flattened = true;
        SECTION("late geometry failure") {}
        SECTION("late Material failure") { fail_material = true; }
        auto sprite = std::move(upper.nodes.back());
        auto* visual = std::get_if<core::Visual>(&sprite.attachments.front());
        REQUIRE(visual);
        visual->color = Color{0, 0, 1, 0.5f};
        StageNode nested{.id = StageNodeId::create("nested").value()};
        nested.flatten = true;
        nested.children.push_back(std::move(sprite));
        StageNode group{.id = StageNodeId::create("group").value()};
        group.flatten = true;
        group.grid_mesh = CanvasGridMesh{4, 3};
        group.children.push_back(std::move(nested));
        upper.nodes.back() = std::move(group);
    }
    definitions.stages.emplace(lower.id, lower);
    definitions.stages.emplace(upper.id, upper);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(
        definitions, {{{owner, StageMountSlotId::create("lower").value()}, lower.id},
                      {{owner, StageMountSlotId::create("upper").value()}, upper.id}}));
    StagePresentationBackend backend(resources, [&](Rect viewport) {
        return fixture.renderer.allocate_stage_surface(viewport);
    });
    const auto prior_allocations =
        fixture.renderer.spatial_render_counters().color_target_allocations;
    const auto admit_direct = [&](const RealizedStageFrame& frame) {
        DirectCanvasDemand demand;
        demand.add_frame(frame);
        return fixture.renderer.admit_direct_canvas(demand.batches, demand.quads);
    };
    auto initial = occurrences.snapshot();
    if (!flattened) {
        auto& attachments = initial.stages.front().nodes.back().attachments;
        for (auto& attachment : attachments)
            std::get<core::Visual>(attachment).source = compiled::ImageVisual{previous_asset};
        attachments.emplace_back(InputRegion{.id = InputRegionId::create("previous").value(),
                                             .shape = Rect{0, 0, size, size}});
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(initial),
                                  PresentationSnapshotRevision::from_number(1), {size, size},
                                  admit_direct));
        for (auto& attachment : attachments)
            if (auto* visual = std::get_if<core::Visual>(&attachment))
                visual->source = compiled::ImageVisual{current_asset};
        std::get<InputRegion>(attachments.back()).id = InputRegionId::create("current").value();
    }
    const auto committed_revision = PresentationSnapshotRevision::from_number(flattened ? 1 : 2);
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(initial), committed_revision,
                              {size, size}, admit_direct));
    CHECK(fixture.renderer.spatial_render_counters().color_target_allocations ==
          prior_allocations + (flattened ? 2 : 0));
    fixture.renderer.begin_frame();
    if (!flattened && (exhaust || fail_material)) {
        const auto generation = backend.generation();
        const auto* committed = backend.frame();
        REQUIRE(committed);
        auto candidate = initial;
        auto& attachments = candidate.stages.front().nodes.back().attachments;
        for (auto& attachment : attachments) {
            if (auto* visual = std::get_if<core::Visual>(&attachment)) {
                visual->color = Color{0, 1, 0, 1};
                visual->source = compiled::ImageVisual{candidate_asset};
            } else if (auto* region = std::get_if<InputRegion>(&attachment)) {
                region->id = InputRegionId::create("candidate").value();
            }
        }
        attachments.push_back(attachments.front());
        const auto hit = backend.pick({8, 8});
        REQUIRE(hit);
        CHECK(hit->region == InputRegionId::create("current").value());
        const auto previous_pins = resources.textures.at(previous_asset)->pins;
        const auto current_pins = resources.textures.at(current_asset)->pins;
        REQUIRE(previous_pins > 0);
        REQUIRE(current_pins > 0);
        bgfx::VertexLayout layout;
        layout.begin()
            .add(bgfx::Attrib::Position, 2, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
            .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
            .end();
        if (exhaust) {
            // Another renderer consumes all unreserved space. The predecessor
            // must remain renderable, while a larger candidate is refused.
            const auto available = bgfx::getAvailTransientVertexBuffer(
                bgfx::getCaps()->limits.maxTransientVbSize / layout.getStride(), layout);
            REQUIRE(available > 0);
            bgfx::TransientVertexBuffer intervening;
            bgfx::allocTransientVertexBuffer(&intervening, available, layout);
        }
        const auto capacity = bgfx::getAvailTransientVertexBuffer(1024, layout);
        for (int attempt = 0; attempt < 2; ++attempt) {
            const auto result = backend.reconcile(
                std::make_shared<const StageSnapshot>(candidate),
                PresentationSnapshotRevision::from_number(3), {size, size},
                [&](const RealizedStageFrame& prepared) {
                    DirectCanvasDemand demand;
                    demand.add_frame(prepared);
                    if (!fail_material)
                        return fixture.renderer.admit_direct_canvas(demand.batches, demand.quads);
                    QuadBatch invalid = prepared.outputs.back().batch;
                    QuadCommand command{.rect = {0, 0, size, size}};
                    command.material = noveltea::MaterialId("missing-material");
                    invalid.draw(std::move(command));
                    demand.batches.back() = &invalid;
                    return fixture.renderer.admit_direct_canvas(demand.batches, demand.quads + 1);
                });
            REQUIRE_FALSE(result);
            REQUIRE_FALSE(result.error().empty());
            CHECK(result.error().front().code ==
                  (exhaust ? "stage.transient_capacity" : "stage.canvas_material_unavailable"));
            CHECK(backend.frame() == committed);
            CHECK(backend.generation() == generation);
            CHECK(backend.revision() == committed_revision);
            CHECK(backend.pick({8, 8}) == hit);
            CHECK(resources.textures.at(previous_asset)->pins == previous_pins);
            CHECK(resources.textures.at(current_asset)->pins == current_pins);
            CHECK(resources.textures.at(candidate_asset)->pins == 0);
            CHECK(bgfx::getAvailTransientVertexBuffer(1024, layout) == capacity);
        }
    }
    if (flattened) {
        auto candidate = occurrences.snapshot();
        for (auto& attachment : candidate.stages.front().nodes.back().attachments)
            std::get<core::Visual>(attachment).color = Color{0, 1, 0, 1};
        const auto result = backend.reconcile(
            std::make_shared<const StageSnapshot>(std::move(candidate)),
            PresentationSnapshotRevision::from_number(2), {size, size},
            [&](const RealizedStageFrame& prepared) -> Result<void, Diagnostics> {
                REQUIRE(prepared.outputs.size() == 2);
                auto composed = compose_canvas_groups(prepared.outputs.back());
                REQUIRE(composed.passes.size() == 2);
                // The nested child submits successfully before the parent fails.
                // Neither target may be promoted, nor may the candidate publish.
                QuadCommand invalid{.rect = {0, 0, size, size}};
                if (fail_material)
                    invalid.material = noveltea::MaterialId("missing-material");
                else
                    invalid.grid = std::array<std::uint16_t, 2>{0, 1};
                std::get<QuadBatch>(composed.passes.back().content).draw(std::move(invalid));
                REQUIRE(fixture.renderer.validate_stage_surface_passes(composed.passes));
                return fixture.renderer.draw_stage_surface_passes(composed.passes, {}, true);
            });
        REQUIRE_FALSE(result);
        REQUIRE_FALSE(result.error().empty());
        CHECK(result.error().front().code == "stage.canvas_submission_failed");
        CHECK(backend.revision() == PresentationSnapshotRevision::from_number(1));
    }
    bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
    bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
    DirectCanvasDemand direct;
    direct.add_frame(*backend.frame());
    auto prepared = fixture.renderer.prepare_direct_canvas(direct.batches);
    REQUIRE(prepared);
    std::size_t direct_index = 0;
    for (const auto& output : backend.frame()->outputs) {
        if (direct_canvas_output(output)) {
            if (!output.batch.empty())
                fixture.renderer.draw_direct_canvas(*prepared.value()[direct_index++],
                                                    output.geometry.viewport,
                                                    WorldCompositionPass::Ordinary);
            continue;
        }
        auto composed = compose_canvas_groups(output);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(composed.passes));
        fixture.renderer.draw_stage_canvas(composed.batch, output.geometry.viewport,
                                           WorldCompositionPass::Ordinary);
    }
    CHECK(fixture.renderer.spatial_render_counters().merged_quads >= 1);
    CHECK(fixture.renderer.spatial_render_counters().depth_target_allocations == 0);
    if (!flattened)
        CHECK(fixture.renderer.spatial_render_counters().color_target_allocations ==
              prior_allocations);
    fixture.renderer.set_direct_canvas_next_budget(direct.quads);
    fixture.renderer.end_frame();

    bgfx::TextureRegion readback_region;
    readback_region.init(fixture.readback, 0, 0, size, size);
    bgfx::TextureRegion color_region;
    color_region.init(fixture.color, 0, 0, size, size);
    bgfx::blit(0, readback_region, color_region);
    fixture.pixels.resize(size * size);
    const auto ready_frame = bgfx::read(readback_region, fixture.pixels.data());
    bool ready = false;
    for (unsigned frame = 0; frame < 16; ++frame) {
        fixture.renderer.end_frame();
        if (fixture.renderer.last_submitted_bgfx_frame() >= ready_frame) {
            ready = true;
            break;
        }
    }
    REQUIRE(ready);
    const auto pixel = [&](unsigned x, unsigned y) { return fixture.pixels[y * size + x]; };
    if (flattened) {
        const auto center = pixel(size / 2, size / 2);
        CHECK(center[0] >= 126);
        CHECK(center[0] <= 129);
        CHECK(center[1] == 0);
        CHECK(center[2] >= 126);
        CHECK(center[2] <= 129);
        CHECK(center[3] == 255);
    } else {
        CHECK(pixel(size / 2, size / 2) == std::array<std::uint8_t, 4>{0, 0, 255, 255});
    }
    CHECK(pixel(8, 8) == std::array<std::uint8_t, 4>{255, 0, 0, 255});
    CHECK(pixel(size - 8, size - 8) == std::array<std::uint8_t, 4>{255, 0, 0, 255});
    if (!flattened && (exhaust || fail_material)) {
        // The next frame can publish and draw a larger valid replacement.
        auto recovery = initial;
        auto& attachments = recovery.stages.front().nodes.back().attachments;
        for (auto& attachment : attachments) {
            if (auto* visual = std::get_if<core::Visual>(&attachment)) {
                visual->color = Color{0, 1, 0, 1};
                visual->source = compiled::ImageVisual{candidate_asset};
            } else if (auto* region = std::get_if<InputRegion>(&attachment)) {
                region->id = InputRegionId::create("candidate").value();
            }
        }
        attachments.push_back(attachments.front());
        fixture.renderer.begin_frame();
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(std::move(recovery)),
                                  PresentationSnapshotRevision::from_number(3), {size, size},
                                  admit_direct));
        REQUIRE(backend.pick({8, 8}));
        CHECK(backend.pick({8, 8})->region == InputRegionId::create("candidate").value());
        CHECK(resources.textures.at(candidate_asset)->pins > 0);
        DirectCanvasDemand demand;
        demand.add_frame(*backend.frame());
        auto packets = fixture.renderer.prepare_direct_canvas(demand.batches);
        REQUIRE(packets);
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
        for (std::size_t i = 0; i < packets.value().size(); ++i)
            fixture.renderer.draw_direct_canvas(*packets.value()[i],
                                                backend.frame()->outputs[i].geometry.viewport,
                                                WorldCompositionPass::Ordinary);
        fixture.renderer.set_direct_canvas_next_budget(demand.quads);
        fixture.renderer.end_frame();
        bgfx::blit(0, readback_region, color_region);
        const auto recovery_ready = bgfx::read(readback_region, fixture.pixels.data());
        for (unsigned frame = 0;
             frame < 16 && fixture.renderer.last_submitted_bgfx_frame() < recovery_ready; ++frame)
            fixture.renderer.end_frame();
        REQUIRE(fixture.renderer.last_submitted_bgfx_frame() >= recovery_ready);
        CHECK(pixel(8, 8) == std::array<std::uint8_t, 4>{0, 255, 0, 255});
        CHECK(pixel(size / 2, size / 2) == std::array<std::uint8_t, 4>{0, 0, 255, 255});
    }
}

TEST_CASE("World Stage surfaces depth test indexed primitives and composite with Canvas",
          "[gpu][spatial]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    constexpr std::uint16_t size = 128;
    const Rect viewport{0, 0, size, size};
    DebugCompositionFixture fixture;
    REQUIRE(fixture.platform.initialize(
        {.title = "Stage World", .width = size, .height = size, .vsync = false}));
    fixture.assets.mount_directory("system",
                                   std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system");
    const auto handles = fixture.platform.native_window_handles();
    const auto presentation = make_presentation_metrics(fixture.platform.surface(),
                                                        {.reference = {.size = {size, size}}});
    REQUIRE(presentation);
    REQUIRE(fixture.renderer.initialize({.native_display = handles.display,
                                         .native_window = handles.window,
                                         .native_window_type = handles.type,
                                         .presentation = presentation.value(),
                                         .vsync = false,
                                         .assets = &fixture.assets}));
    fixture.color =
        bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    fixture.readback = bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8,
                                             BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    REQUIRE(bgfx::isValid(fixture.color));
    REQUIRE(bgfx::isValid(fixture.readback));
    fixture.framebuffer = bgfx::createFrameBuffer(1, &fixture.color, false);
    REQUIRE(bgfx::isValid(fixture.framebuffer));

    CameraProjection projection = Orthographic3D{4, 0.1f, 100};
    SECTION("orthographic") {}
    SECTION("perspective") { projection = Perspective3D{60, 0.1f, 100}; }
    const auto camera = camera_matrices(projection, identity_matrix, viewport);
    REQUIRE(camera);
    const auto at = [](float z) {
        auto matrix = identity_matrix;
        matrix[14] = z;
        return matrix;
    };
    WorldMeshBatch mesh{*camera,
                        {{.shape = InputBox{{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}},
                          .world = at(-3),
                          .color = {0, 1, 0, 1}},
                         {.shape = Rect{-4, -4, 8, 8}, .world = at(-5), .color = {1, 0, 0, 1}},
                         {.shape = Rect{-1, -1, 2, 2},
                          .world = at(-2),
                          .color = {0, 0, 1, 0.5f},
                          .transparent = true}}};
    const auto color_only = fixture.renderer.allocate_stage_surface(viewport);
    REQUIRE(color_only);
    StageSurfacePass pass{color_only.value(), viewport, mesh};
    CHECK_FALSE(fixture.renderer.validate_stage_surface_passes(std::span(&pass, 1)));
    const auto depth = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(depth);
    pass.target = depth.value();
    REQUIRE(fixture.renderer.validate_stage_surface_passes(std::span(&pass, 1)));
    fixture.renderer.begin_frame();
    bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
    bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
    REQUIRE(fixture.renderer.draw_stage_surface_passes(std::span(&pass, 1)));
    QuadBatch composite;
    composite.draw({.rect = viewport, .surface_source = pass.target->surface});
    composite.draw_colored_quad({0, 0, 8, size}, {1, 1, 1, 1});
    fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
    fixture.renderer.end_frame();

    bgfx::TextureRegion readback_region;
    readback_region.init(fixture.readback, 0, 0, size, size);
    bgfx::TextureRegion color_region;
    color_region.init(fixture.color, 0, 0, size, size);
    bgfx::blit(0, readback_region, color_region);
    fixture.pixels.resize(size * size);
    const auto ready_frame = bgfx::read(readback_region, fixture.pixels.data());
    bool ready = false;
    for (unsigned frame = 0; frame < 16; ++frame) {
        if (bgfx::frame() >= ready_frame) {
            ready = true;
            break;
        }
    }
    REQUIRE(ready);
    const auto pixel = [&](unsigned x, unsigned y) { return fixture.pixels[y * size + x]; };
    const auto center = pixel(size / 2, size / 2);
    CHECK(center[0] == 0);
    CHECK(center[1] >= 126);
    CHECK(center[1] <= 129);
    CHECK(center[2] >= 126);
    CHECK(center[2] <= 129);
    CHECK(center[3] == 255);
    CHECK(pixel(4, size / 2) == std::array<std::uint8_t, 4>{255, 255, 255, 255});
}

TEST_CASE("Native ImGui remains visible after presentation clear", "[gpu][imgui]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    constexpr std::uint16_t size = 512;
    DebugCompositionFixture fixture;
    REQUIRE(fixture.platform.initialize(
        {.title = "ImGui Composition Regression", .width = size, .height = size, .vsync = false}));
    fixture.assets.mount_directory("system",
                                   std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system");
    const auto handles = fixture.platform.native_window_handles();
    const auto presentation = make_presentation_metrics(fixture.platform.surface(),
                                                        {.reference = {.size = {size, size}}});
    REQUIRE(presentation);
    REQUIRE(fixture.renderer.initialize({.native_display = handles.display,
                                         .native_window = handles.window,
                                         .native_window_type = handles.type,
                                         .presentation = presentation.value(),
                                         .vsync = false,
                                         .assets = &fixture.assets}));
    REQUIRE(fixture.debug_ui.initialize(sdl_platform::native_window(fixture.platform),
                                        &fixture.assets));
    fixture.debug_ui.toggle_visibility();
    fixture.debug_ui.reset_window_rect();

    fixture.color =
        bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    fixture.readback = bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8,
                                             BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    REQUIRE(bgfx::isValid(fixture.color));
    REQUIRE(bgfx::isValid(fixture.readback));
    fixture.framebuffer = bgfx::createFrameBuffer(1, &fixture.color, false);
    REQUIRE(bgfx::isValid(fixture.framebuffer));

    for (unsigned frame = 0; frame < 4; ++frame) {
        fixture.renderer.begin_frame();
        // All presentation views share one target, as on the ordinary host backbuffer.
        for (std::uint16_t view = 0; view < bgfx::getCaps()->limits.maxViews; ++view) {
            bgfx::setViewFrameBuffer(view, fixture.framebuffer);
            bgfx::setViewClear(view, BGFX_CLEAR_NONE);
        }
        bgfx::setViewClear(ViewPresentationClear, BGFX_CLEAR_COLOR, 0x123456ff);
        bgfx::touch(ViewPresentationClear);
        fixture.debug_ui.begin_frame(fixture.platform.surface());
        (void)fixture.debug_ui.end_frame({}, {}, {}, 0);
        fixture.renderer.end_frame();
        if (frame == 1) {
            // A live VSync switch must not invalidate the active render targets.
            fixture.renderer.set_vsync(true);
            CHECK(fixture.renderer.vsync_enabled());
            fixture.renderer.set_vsync(true);
        } else if (frame == 2) {
            fixture.renderer.set_vsync(false);
            CHECK_FALSE(fixture.renderer.vsync_enabled());
            fixture.renderer.set_vsync(false);
        }
    }

    // Copy in the following frame so readback cannot precede the debugger's final view.
    bgfx::TextureRegion readback_region;
    readback_region.init(fixture.readback, 0, 0, size, size);
    bgfx::TextureRegion color_region;
    color_region.init(fixture.color, 0, 0, size, size);
    bgfx::blit(0, readback_region, color_region);
    fixture.pixels.resize(size * size);
    const auto ready_frame = bgfx::read(readback_region, fixture.pixels.data());
    bool ready = false;
    for (unsigned frame = 0; frame < 16; ++frame) {
        if (bgfx::frame() >= ready_frame) {
            ready = true;
            break;
        }
    }
    REQUIRE(ready);
    const std::array<std::uint8_t, 4> clear{0x12, 0x34, 0x56, 0xff};
    const auto visible_pixels = std::count_if(fixture.pixels.begin(), fixture.pixels.end(),
                                              [&](const auto& pixel) { return pixel != clear; });
    CHECK(visible_pixels > 1000);
}
