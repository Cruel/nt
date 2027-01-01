#include "devtools/debug_ui.hpp"
#include "host/stage_draw_plan.hpp"
#include "media/video_alpha_session.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/stage_viewport_inspection.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_residency.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/jobs/inline_job_executor.hpp"
#include "noveltea/platform.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/runtime_presentation_bridge.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/world_presentation.hpp"
#include "noveltea/stage_transition.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "platform/sdl/sdl_platform.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_geometry_submission.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/bgfx_world_mesh.hpp"
#include "render/bgfx/render_surface_pool.hpp"

#include <bgfx/bgfx.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <array>
#include <numbers>
#include <bit>
#include <cmath>
#include <functional>
#include <fstream>
#include <ranges>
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
    bgfx::ProgramHandle replay_program = BGFX_INVALID_HANDLE;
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
        if (bgfx::isValid(replay_program))
            bgfx::destroy(replay_program);
        renderer.shutdown();
    }
};

template<class T> struct ReplayAssetPins final : noveltea::assets::AssetLeaseControl<T> {
    T value;
    noveltea::assets::AssetCacheKey key;
    int pins = 0;
    void assert_owner_thread() const noexcept override {}
    void retain_pin_on_owner() noexcept override { ++pins; }
    void release_pin_on_owner() noexcept override { --pins; }
    void mark_used_on_owner() noexcept override {}
    const T& asset_on_owner() const noexcept override { return value; }
    const noveltea::assets::AssetCacheKey& cache_key_on_owner() const noexcept override
    {
        return key;
    }
    noveltea::assets::AssetLease<T> lease(const std::shared_ptr<ReplayAssetPins>& self)
    {
        retain_pin_on_owner();
        return noveltea::assets::AssetLease<T>::adopt_existing_pin_on_owner(self);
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
        std::vector<StageNode> nodes{camera, sprite};
        if (duplicate) {
            // A node holds one drawable, so the mergeable second quad is a sibling.
            sprite.id = StageNodeId::create("sprite-copy").value();
            nodes.push_back(sprite);
        }
        return Stage{StageId::create(name).value(),
                     StageSpace::Canvas2D,
                     std::move(nodes),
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
        group.grid_mesh = GridMesh{4, 3};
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
    // Visit the drawable on every sprite node of a Stage.
    const auto for_each_visual = [](auto& stage, const auto& apply) {
        for (auto& node : stage.nodes)
            for (auto& attachment : node.attachments)
                if (auto* visual = std::get_if<core::Visual>(&attachment))
                    apply(*visual);
    };
    auto initial = occurrences.snapshot();
    if (!flattened) {
        auto& attachments = initial.stages.front().nodes.back().attachments;
        for_each_visual(initial.stages.front(), [&](core::Visual& visual) {
            visual.source = compiled::ImageVisual{previous_asset};
        });
        attachments.emplace_back(InputRegion{.id = InputRegionId::create("previous").value(),
                                             .shape = Rect{0, 0, size, size}});
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(initial),
                                  PresentationSnapshotRevision::from_number(1), {size, size},
                                  admit_direct));
        for_each_visual(initial.stages.front(), [&](core::Visual& visual) {
            visual.source = compiled::ImageVisual{current_asset};
        });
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
        auto& nodes = candidate.stages.front().nodes;
        for_each_visual(candidate.stages.front(), [&](core::Visual& visual) {
            visual.color = Color{0, 1, 0, 1};
            visual.source = compiled::ImageVisual{candidate_asset};
        });
        for (auto& attachment : nodes.back().attachments)
            if (auto* region = std::get_if<InputRegion>(&attachment))
                region->id = InputRegionId::create("candidate").value();
        // One more quad than the committed frame, so exhaustion refuses the candidate.
        auto extra = nodes.back();
        std::erase_if(extra.attachments, [](const auto& attachment) {
            return std::holds_alternative<InputRegion>(attachment);
        });
        extra.occurrence = StageOccurrenceId::from_number(1000);
        extra.key.address.terminal.back() = StageNodeId::create("sprite-extra").value();
        nodes.push_back(std::move(extra));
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
            .skip(20)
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
        for_each_visual(candidate.stages.front(),
                        [](core::Visual& visual) { visual.color = Color{0, 1, 0, 1}; });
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
                    invalid.video_alpha_required = true;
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

TEST_CASE("Input Region R8 highlights remain undilated on Canvas and occluded World planes",
          "[gpu][spatial][region-mask]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    constexpr std::uint16_t size = 128;
    jobs::InlineJobExecutor executor;
    DebugCompositionFixture fixture;
    const auto residency = std::make_shared<assets::AssetResidencyManager>(
        assets::ResidencyBudget{.source_bytes = 16 * 1024 * 1024,
                                .prepared_cpu_bytes = 16 * 1024 * 1024,
                                .gpu_bytes = 16 * 1024 * 1024,
                                .temporary_bytes = 16 * 1024 * 1024});
    REQUIRE(fixture.assets.configure_async_requests(executor, residency));
    fixture.assets.mount_directory("system",
                                   std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system");
    auto images = std::make_shared<assets::MemoryAssetSource>();
    // Two 4x1 RGBA PNGs: opaque white owner and discrete keys 2,3,transparent,0.
    const std::vector<std::uint8_t> owner_bytes{
        137, 80,  78,  71, 13,  10, 26, 10,  0,   0,  0,   13,  73,  72,  68,  82,  0,
        0,   0,   4,   0,  0,   0,  1,  8,   6,   0,  0,   0,   249, 60,  15,  205, 0,
        0,   0,   11,  73, 68,  65, 84, 120, 156, 99, 248, 143, 6,   0,   135, 137, 15,
        241, 193, 112, 94, 195, 0,  0,  0,   0,   73, 69,  78,  68,  174, 66,  96,  130};
    images->add("owner.png", owner_bytes);
    images->add("owner-b.png", owner_bytes);
    // White RGB; different coverage at the .75 alpha threshold.
    images->add("alpha-a.png",
                {137, 80,  78,  71, 13,  10, 26, 10, 0,  0,   0,   13,  73,  72,  68,
                 82,  0,   0,   0,  4,   0,  0,  0,  1,  8,   6,   0,   0,   0,   249,
                 60,  15,  205, 0,  0,   0,  17, 73, 68, 65,  84,  120, 156, 99,  248,
                 15,  1,   245, 64, 204, 0,  98, 0,  0,  126, 14,  14,  114, 222, 57,
                 13,  232, 0,   0,  0,   0,  73, 69, 78, 68,  174, 66,  96,  130});
    images->add("alpha-b.png",
                {137, 80,  78,  71,  13,  10, 26, 10,  0,  0,  0,   13,  73,  72,  68,
                 82,  0,   0,   0,   4,   0,  0,  0,   1,  8,  6,   0,   0,   0,   249,
                 60,  15,  205, 0,   0,   0,  18, 73,  68, 65, 84,  120, 156, 99,  248,
                 255, 255, 127, 253, 127, 8,  0,  209, 12, 0,  125, 138, 13,  242, 255,
                 103, 232, 172, 0,   0,   0,  0,  73,  69, 78, 68,  174, 66,  96,  130});
    images->add("mask.png",
                {137, 80,  78,  71,  13, 10, 26, 10, 0,   0,   0,   13,  73,  72,  68, 82,
                 0,   0,   0,   4,   0,  0,  0,  1,  8,   6,   0,   0,   0,   249, 60, 15,
                 205, 0,   0,   0,   22, 73, 68, 65, 84,  120, 156, 99,  96,  98,  98, 250,
                 207, 204, 204, 252, 31, 72, 51, 0,  193, 127, 0,   23,  225, 3,   19, 252,
                 212, 210, 204, 0,   0,  0,  0,  73, 69,  78,  68,  174, 66,  96,  130});
    fixture.assets.mount("project", images);
    REQUIRE(fixture.platform.initialize(
        {.title = "Input Region highlight", .width = size, .height = size, .vsync = false}));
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
    struct AsyncShutdown {
        jobs::InlineJobExecutor& executor;
        ~AsyncShutdown()
        {
            executor.begin_shutdown();
            (void)executor.dispatch_owner_completions(1024);
        }
    } shutdown{executor};
    fixture.color =
        bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    fixture.readback = bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8,
                                             BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    REQUIRE(bgfx::isValid(fixture.color));
    REQUIRE(bgfx::isValid(fixture.readback));
    fixture.framebuffer = bgfx::createFrameBuffer(1, &fixture.color, false);
    REQUIRE(bgfx::isValid(fixture.framebuffer));
    const auto generation = fixture.assets.source_generation_on_owner();
    const auto sampler = MaterialTextureSampler::ClampNearest;
    std::vector<assets::StructuredAssetRequestDescriptor> requests;
    const auto add = [&](assets::TextureAssetRequest request) {
        requests.push_back(
            {.request = request, .cache_key = assets::make_texture_cache_key(request, generation)});
    };
    add({.path = "project:/owner.png", .sampler = sampler});
    add({.path = "project:/owner-b.png", .sampler = sampler});
    for (const auto* path : {"project:/alpha-a.png", "project:/alpha-b.png"}) {
        add({.path = path, .sampler = sampler, .retain_alpha_coverage = true});
        add({.path = path,
             .sampler = sampler,
             .region_highlight =
                 InputRegionMaskSelection{InputMaskMode::Alpha, .75f, std::nullopt}});
    }
    add({.path = "project:/mask.png", .sampler = sampler, .retain_region_mask_coverage = true});
    for (const auto index : {std::uint8_t{2}, std::uint8_t{3}})
        add({.path = "project:/mask.png",
             .sampler = sampler,
             .region_highlight = InputRegionMaskSelection{InputMaskMode::Indexed, .5f, index}});
    // Exercise the authored Material path, not only the renderer's reserved
    // default material. Reuse the system shader binaries under a project ID.
    auto materials =
        std::make_shared<ShaderMaterialProject>(make_builtin_hotspot_material_project());
    auto shader = materials->shaders.back();
    shader.id = ShaderId("region-overlay-test-shader");
    auto material = materials->materials.back();
    material.id = noveltea::MaterialId("region-overlay-test");
    material.shader = shader.id;
    material.fallback = false;
    materials->shaders = {std::move(shader)};
    materials->materials = {std::move(material)};
    fixture.renderer.set_shader_material_project(materials.get());
    const auto resolution = resolve_material_shader_program(
        *materials, materials->materials.front().id, fixture.renderer.active_shader_variant());
    REQUIRE(resolution.program);
    const assets::MaterialAssetRequest material_request{.id = "region-overlay-test"};
    const assets::ShaderProgramAssetRequest program_request{.resolution = *resolution.program};
    requests.push_back(
        {.request = material_request,
         .cache_key = assets::make_material_cache_key(material_request, generation)});
    requests.push_back(
        {.request = program_request,
         .cache_key = assets::make_shader_program_cache_key(program_request, generation)});
    assets::MandatoryAssetRequestGroup group(fixture.assets, std::move(requests));
    REQUIRE(executor.run_until_idle(1024));
    group.poll_on_owner();
    auto leases = group.take_ready_leases_on_owner();
    REQUIRE(leases);
    fixture.assets.set_supplemental_leases_on_owner(std::move(*leases));
    const auto owner = AssetId::create("owner").value(), mask = AssetId::create("mask").value();
    const auto owner_b = AssetId::create("owner-b").value();
    const auto alpha_a = AssetId::create("alpha-a").value();
    const auto alpha_b = AssetId::create("alpha-b").value();
    const auto alpha_animation = AnimationId::create("alpha-animation").value();
    const auto animation = AnimationId::create("owner-animation").value();
    const auto motion = AnimationMotionId::create("idle").value();
    AssetWorldPresentationResourceResolver resources(fixture.assets);
    WorldPresentationResourceCatalog catalog;
    catalog.images = {{owner, "project:/owner.png", sampler},
                      {mask, "project:/mask.png", sampler},
                      {owner_b, "project:/owner-b.png", sampler},
                      {alpha_a, "project:/alpha-a.png", sampler},
                      {alpha_b, "project:/alpha-b.png", sampler}};
    catalog.animations = {
        {animation, {4, 1}, motion, {{motion, {{owner, 50}, {owner_b, 100}}}}},
        {alpha_animation, {4, 1}, motion, {{motion, {{alpha_a, 50}, {alpha_b, 100}}}}}};
    catalog.text_materials = materials;
    resources.bind_catalog(std::move(catalog));
    StagePresentationBackend backend(resources, {}, [&](Rect viewport) {
        return fixture.renderer.allocate_stage_surface(viewport, true);
    });
    bool world = false;
    bool animated_crop = false;
    bool polygon = false;
    bool visual_alpha = false;
    bool analytic = false;
    bool subregion = false;
    bool video_alpha = false;
    SECTION("Canvas") {}
    SECTION("World") { world = true; }
    SECTION("Animated cropped Canvas") { animated_crop = true; }
    SECTION("Concave Canvas polygon") { polygon = true; }
    SECTION("Concave World polygon")
    {
        world = true;
        polygon = true;
    }
    SECTION("Visual-alpha cropped Animation")
    {
        animated_crop = true;
        visual_alpha = true;
    }
    SECTION("Visual-alpha World plane")
    {
        world = true;
        visual_alpha = true;
    }
    SECTION("Analytic Canvas rectangle on a sub-envelope") { analytic = subregion = true; }
    SECTION("Analytic World polygon on a sub-envelope")
    {
        world = polygon = analytic = subregion = true;
    }
    SECTION("Indexed Canvas mask on a sub-envelope") { subregion = true; }
    SECTION("Video threshold pages retain exact coverage across decoder advancement")
    {
        video_alpha = true;
    }
    if (video_alpha) {
        // The lossless animated WebP sidecar is the same two-page fixture
        // used by the persistent video-alpha decoder test: [255,0], [0,128].
        constexpr std::string_view hex =
            "524946468a00000057454250565038580a00000012000000010000000000"
            "414e494d06000000ffffffff0000"
            "414e4d462a00000000000000000001000000000064000002"
            "5650384c120000002f010000100f30fff33ffff31ff0c888fe07"
            "414e4d462c000000000000000000010000000000c8000002"
            "5650384c130000002f010000100f30fff33fff0318f0a84044ff0300";
        std::vector<std::uint8_t> webp;
        const auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        for (std::size_t i = 0; i < hex.size(); i += 2)
            webp.push_back(static_cast<std::uint8_t>(16 * nibble(hex[i]) + nibble(hex[i + 1])));
        std::string error;
        auto session = media::make_video_alpha_session(webp, 2, 1, 300, error);
        REQUIRE(session);
        REQUIRE(session->sample(0, error));
        const auto before = residency->accounting_on_owner().current.gpu_bytes;
        auto high = session->prepare_highlight(.75f, fixture.assets, error);
        auto low = session->prepare_highlight(.5f, fixture.assets, error);
        REQUIRE(high);
        REQUIRE(low);
        CHECK(session->prepare_highlight(128.f / 255.f, fixture.assets, error) == low);
        CHECK(residency->accounting_on_owner().current.gpu_bytes == before + 12);
        const auto first_alpha = session->retain_sample();
        REQUIRE(first_alpha);
        const auto first_mask = high->mask(first_alpha->texture());
        REQUIRE(first_mask);
        CHECK(first_alpha->alpha_at(.25f, .5f) == 1.f);
        CHECK(first_alpha->alpha_at(.75f, .5f) == 0.f);
        REQUIRE(session->sample(150, error));
        const auto second_alpha = session->retain_sample();
        REQUIRE(second_alpha);
        CHECK(second_alpha->alpha_at(.25f, .5f) == 0.f);
        CHECK(second_alpha->alpha_at(.75f, .5f) == 128.f / 255.f);
        REQUIRE(high->mask(second_alpha->texture()));
        CHECK(high->mask(second_alpha->texture())->handle != first_mask->handle);
        REQUIRE(high->mask(first_alpha->texture()));
        CHECK(high->mask(first_alpha->texture())->handle == first_mask->handle);
        const auto* color = fixture.assets.leased_texture_on_owner(
            {.path = "project:/owner.png", .sampler = sampler});
        REQUIRE(color);
        const auto render = [&](const SpriteVideoAlphaSample& page,
                                const SpriteVideoAlphaHighlight& threshold) {
            QuadCommand base;
            base.rect = {0, 0, size, size};
            base.uv = {0, 0, 1, 1};
            base.color = {1, 1, 1, 1};
            base.texture = Texture{color->asset().handle};
            base.texture_sampler = sampler;
            base.video_alpha_required = true;
            base.video_alpha_mask = page.texture();
            auto overlay = base;
            overlay.material = noveltea::MaterialId("region-overlay-test");
            overlay.hotspot_image_dimensions = {4, 1};
            overlay.hotspot_mask_dimensions = {2, 1};
            overlay.hotspot_bounds = {0, 0, 1, 1};
            overlay.hotspot_mask = threshold.mask(page.texture());
            REQUIRE(overlay.hotspot_mask);
            overlay.hotspot_hovered = true;
            QuadBatch batch;
            batch.draw(base);
            batch.draw(overlay);
            fixture.renderer.begin_frame();
            bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
            bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
            fixture.renderer.draw_stage_canvas(batch, {0, 0, size, size},
                                               WorldCompositionPass::Ordinary);
            fixture.renderer.end_frame();
            bgfx::TextureRegion dst, src;
            dst.init(fixture.readback, 0, 0, size, size);
            src.init(fixture.color, 0, 0, size, size);
            bgfx::blit(0, dst, src);
            fixture.pixels.resize(size * size);
            const auto ready = bgfx::read(dst, fixture.pixels.data());
            for (int i = 0; i < 16 && fixture.renderer.last_submitted_bgfx_frame() < ready; ++i)
                fixture.renderer.end_frame();
            REQUIRE(fixture.renderer.last_submitted_bgfx_frame() >= ready);
            return std::array{fixture.pixels[64 * size + 32], fixture.pixels[64 * size + 96]};
        };
        const auto held = render(*first_alpha, *high);
        CHECK(held[0][2] > held[0][0]);
        CHECK(held[1][0] == 0);
        CHECK(held[1][2] == 0);
        const auto rejected = render(*second_alpha, *high);
        CHECK(rejected[0][0] == 0);
        CHECK(rejected[1][0] == rejected[1][2]);
        CHECK(rejected[1][0] > 100);
        const auto admitted = render(*second_alpha, *low);
        CHECK(admitted[0][2] == 0);
        CHECK(admitted[1][2] > admitted[1][0]);
        CHECK(render(*first_alpha, *high) == held);
        high.reset();
        low.reset();
        CHECK(residency->accounting_on_owner().current.gpu_bytes == before);
        backend.reset();
        fixture.assets.clear_supplemental_leases_on_owner();
        fixture.renderer.set_shader_material_project(nullptr);
        return;
    }
    const Rect uv = animated_crop ? Rect{.125f, 0, .75f, 1} : Rect{0, 0, 1, 1};
    const auto stage_id = StageId::create("stage").value();
    StageNode camera{.id = StageNodeId::create("camera").value()};
    camera.attachments.emplace_back(Camera{world
                                               ? CameraProjection{Orthographic3D{10, .1f, 20}}
                                               : CameraProjection{Canvas2D{{size, size}, 1, 100}}});
    StageNode visual{.id = StageNodeId::create("visual").value()};
    const auto bounds = world ? Rect{-5, -5, 10, 10} : Rect{0, 0, size, size};
    if (world) {
        visual.transform.position.z = -6;
        visual.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane,
                                             .texture = visual_alpha ? alpha_b : owner,
                                             .transparent = visual_alpha,
                                             .size = {10, 10, 1}});
    } else {
        const compiled::Visual source =
            animated_crop ? compiled::Visual{compiled::AnimationVisual{
                                visual_alpha ? alpha_animation : animation, motion}}
                          : compiled::Visual{compiled::ImageVisual{owner}};
        visual.attachments.emplace_back(
            core::Visual{.source = source, .bounds = bounds, .source_uv = uv});
    }
    const auto first = InputRegionId::create("first").value();
    const auto second = InputRegionId::create("second").value();
    if (!visual_alpha && !analytic)
        visual.attachments.emplace_back(
            InputRegion{.id = first,
                        .shape = bounds,
                        .alpha_mask = mask,
                        .input_order = 10,
                        .source_uv = uv,
                        .hit_tolerance_px = 4,
                        .mask_mode = InputMaskMode::Indexed,
                        .mask_index = 2,
                        .highlight = compiled::DefaultHotspotHighlight{}});
    visual.attachments.emplace_back(InputRegion{
        .id = second,
        .shape = subregion ? Rect{bounds.x + bounds.width * .25f, bounds.y, bounds.width * .25f,
                                  bounds.height}
                           : bounds,
        .alpha_mask = visual_alpha || analytic ? std::nullopt : std::optional{mask},
        .alpha_threshold = visual_alpha ? .75f : .5f,
        .sample_visual_alpha = visual_alpha,
        .source_uv = subregion ? Rect{.25f, 0, .25f, 1} : uv,
        .polygon =
            polygon
                ? std::vector<Vec2>{{0, 0}, {1, 0}, {1, .65f}, {.375f, .65f}, {.375f, 1}, {0, 1}}
                : std::vector<Vec2>{},
        .hit_tolerance_px = 4,
        .mask_mode = visual_alpha || analytic ? InputMaskMode::Alpha : InputMaskMode::Indexed,
        .mask_index = visual_alpha || analytic ? std::nullopt : std::optional<std::uint8_t>{3},
        .highlight = compiled::MaterialHotspotHighlight{
            core::MaterialId::create("region-overlay-test").value(), {}, {}}});
    Stage definition{stage_id,
                     world ? StageSpace::World3D : StageSpace::Canvas2D,
                     {camera, visual},
                     {{{{}, {camera.id}}, ViewportOutput{}}}};
    if (world) {
        StageNode occluder{.id = StageNodeId::create("occluder").value()};
        occluder.transform.position.z = -3;
        occluder.attachments.emplace_back(core::Visual{
            .transparent = false, .color = Color{1, 0, 0, 1}, .bounds = {-2.5f, -2.5f, 1, 5}});
        definition.nodes.push_back(occluder);
    }
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, definition);
    StageOccurrences occurrences;
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            StageMountSlotId::create("stage").value()},
                           stage_id};
    REQUIRE(occurrences.recompose(definitions, {mount}));
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              PresentationSnapshotRevision::from_number(1), {size, size}));
    if (animated_crop) {
        RuntimeClockUpdate clock;
        backend.realize(clock);
        if (visual_alpha) {
            REQUIRE(backend.pick({10, 64}));
            CHECK_FALSE(backend.pick({50, 64}));
        }
        const auto first_texture =
            backend.frame()->outputs.front().batch.commands().front().texture.handle;
        clock.gameplay_time = std::chrono::milliseconds{75};
        backend.realize(clock);
        CHECK(backend.frame()->outputs.front().batch.commands().front().texture.handle !=
              first_texture);
        REQUIRE(backend.pick({25, 64}));
        CHECK(backend.pick({25, 64})->region == second);
    }
    REQUIRE(backend.pick({34, 8}));
    CHECK(backend.pick({34, 8})->region == second); // Exact beats higher-priority tolerance.
    const auto selected = backend.pick({66, 64});
    REQUIRE(selected);
    CHECK(selected->region == second); // Pointer is just outside the exact region.
    if (world)
        CHECK_FALSE(backend.pick({39, 64}));
    if (polygon) {
        CHECK_FALSE(backend.pick({56, 110}));
        const float x = subregion ? 36.f : 44.f;
        REQUIRE(backend.pick({x, 110}));
        CHECK(backend.pick({x, 110})->region == second);
    }
    const auto* frame = backend.frame();
    REQUIRE(frame);
    auto plan = make_stage_draw_plan(frame->outputs, {size, size}, [&](const auto& output) {
        return backend.highlight(backend.revision().value(), output,
                                 {selected->node, selected->region}, false);
    });
    fixture.renderer.begin_frame();
    REQUIRE(fixture.renderer.draw_stage_surface_passes(plan.surfaces));
    if (polygon && !world) {
        DirectCanvasDemand demand;
        demand.add_frame(*frame);
        REQUIRE(demand.quads >= plan.outputs.front().world.commands().size());
        const auto samples = backend.direct_canvas_binding_samples(demand);
        REQUIRE(samples);
        REQUIRE(
            fixture.renderer.admit_direct_canvas(demand.batches, demand.quads, &samples.value()));
    }
    bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
    bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
    for (const auto& output : plan.outputs) {
        if (polygon && !world) {
            const QuadBatch* batch = &output.world;
            const auto prepared = fixture.renderer.prepare_direct_canvas(
                std::span<const QuadBatch* const>{&batch, 1});
            REQUIRE(prepared);
            fixture.renderer.draw_direct_canvas(*prepared.value().front(), output.viewport,
                                                WorldCompositionPass::Ordinary);
        } else {
            fixture.renderer.draw_stage_canvas(output.world, output.viewport,
                                               WorldCompositionPass::Ordinary);
        }
    }
    fixture.renderer.end_frame();
    bgfx::TextureRegion dst, src;
    dst.init(fixture.readback, 0, 0, size, size);
    src.init(fixture.color, 0, 0, size, size);
    bgfx::blit(0, dst, src);
    fixture.pixels.resize(size * size);
    const auto ready = bgfx::read(dst, fixture.pixels.data());
    for (int i = 0; i < 16 && fixture.renderer.last_submitted_bgfx_frame() < ready; ++i)
        fixture.renderer.end_frame();
    REQUIRE(fixture.renderer.last_submitted_bgfx_frame() >= ready);
    const auto pixel = [&](unsigned x, unsigned y) {
        const auto row = bgfx::getCaps()->originBottomLeft ? size - 1 - y : y;
        return fixture.pixels[row * size + x];
    };
    const std::array<std::uint8_t, 4> white{255, 255, 255, 255};
    if (!visual_alpha)
        CHECK(pixel(16, 64) == white);
    else {
        CHECK(pixel(16, 64)[0] == pixel(16, 64)[2]);
        CHECK(pixel(16, 64)[0] > 0);
    }
    if (animated_crop)
        CHECK(pixel(25, 64)[2] > pixel(25, 64)[0]);
    CHECK(pixel(56, 64) != white);
    CHECK(pixel(56, 64)[2] > pixel(56, 64)[0]);
    if (!visual_alpha) {
        CHECK(pixel(66, 64) == white); // No dilation of rendered coverage.
        CHECK(pixel(96, 64) == white);
    } else {
        CHECK(pixel(66, 64)[0] == pixel(66, 64)[2]); // Below threshold, despite tolerance.
        CHECK(pixel(66, 64)[0] > 0);
        CHECK(pixel(96, 64)[0] == pixel(96, 64)[2]);
    }
    if (polygon) {
        CHECK(pixel(56, 110) == white);
        const unsigned x = subregion ? 36 : 44;
        CHECK(pixel(x, 110)[2] > pixel(x, 110)[0]);
        CHECK(pixel(56, 18)[2] > pixel(56, 18)[0]);
    }
    if (world)
        CHECK(pixel(39, 64) == std::array<std::uint8_t, 4>{255, 0, 0, 255});
    backend.reset();
    fixture.assets.clear_supplemental_leases_on_owner();
    fixture.renderer.set_shader_material_project(nullptr);
}

TEST_CASE("Direct Canvas replays exact committed pixels after post-admission binding failure",
          "[gpu][spatial]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    constexpr std::uint16_t size = 128;
    constexpr Size viewport{size, size};
    DebugCompositionFixture fixture;
    REQUIRE(fixture.platform.initialize(
        {.title = "Canvas replay", .width = size, .height = size, .vsync = false}));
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
    fixture.replay_program =
        BgfxShaderLoader(fixture.assets).load_system_program(SystemShader::Quad);
    REQUIRE(bgfx::isValid(fixture.replay_program));

    ShaderMaterialProject materials;
    const std::string variant = fixture.renderer.active_shader_variant();
    const auto binary = [&](std::string_view suffix) {
        return ShaderCompiledBinaryRef::trusted_system(
            variant, "system:/shaders/bgfx/" + variant + "/quad." + std::string(suffix) + ".bin");
    };
    ShaderDefinition shader;
    shader.id = ShaderId("replay-quad");
    shader.roles = {ShaderRole::Engine2D};
    ShaderStageDefinition vertex;
    vertex.stage = noveltea::ShaderStage::Vertex;
    vertex.compiled = {binary("vs")};
    ShaderStageDefinition fragment;
    fragment.stage = noveltea::ShaderStage::Fragment;
    fragment.compiled = {binary("fs")};
    shader.stages = {std::move(vertex), std::move(fragment)};
    shader.samplers.push_back({.name = "s_texColor"});
    shader.samplers.push_back({.name = "s_replayTexture", .stage = 2});
    MaterialDefinition material;
    material.id = noveltea::MaterialId("replay-material");
    material.shader = shader.id;
    material.textures.push_back({.sampler = "s_replayTexture", .source = "project:/replay.png"});
    materials.shaders.push_back(std::move(shader));
    materials.materials.push_back(std::move(material));
    fixture.renderer.set_shader_material_project(&materials);
    const auto resolution = resolve_material_shader_program(
        materials, noveltea::MaterialId("replay-material"), variant);
    REQUIRE(resolution.program);
    const auto generation = fixture.assets.source_generation_on_owner();
    const assets::MaterialAssetRequest material_request{.id = "replay-material"};
    const assets::ShaderProgramAssetRequest program_request{.resolution = *resolution.program};
    const assets::TextureAssetRequest texture_request{.path = "project:/replay.png"};
    auto material_pin = std::make_shared<ReplayAssetPins<assets::MaterialAsset>>();
    material_pin->value = {.definition = &materials.materials.front(), .id = "replay-material"};
    material_pin->key = assets::make_material_cache_key(material_request, generation);
    auto program_pin = std::make_shared<ReplayAssetPins<assets::ShaderProgramAsset>>();
    program_pin->value.handle = fixture.replay_program.idx;
    program_pin->key = assets::make_shader_program_cache_key(program_request, generation);
    auto sampler_pin = std::make_shared<ReplayAssetPins<assets::TextureAsset>>();
    sampler_pin->value = {.handle = fixture.sprite_texture.idx,
                          .path = texture_request.path,
                          .width = 1,
                          .height = 1};
    sampler_pin->key = assets::make_texture_cache_key(texture_request, generation);
    const auto supply = [&](bool sampler, bool program) {
        std::vector<assets::StructuredAssetLeaseRecord> records;
        records.push_back(
            {{material_request, material_pin->key}, material_pin->lease(material_pin)});
        if (program)
            records.push_back(
                {{program_request, program_pin->key}, program_pin->lease(program_pin)});
        if (sampler)
            records.push_back(
                {{texture_request, sampler_pin->key}, sampler_pin->lease(sampler_pin)});
        fixture.assets.set_supplemental_leases_on_owner(
            assets::StructuredAssetLeaseSet(std::move(records)));
    };
    supply(true, true);
    struct Resources final : SpriteResourceResolver {
        std::shared_ptr<ReplayAssetPins<assets::TextureAsset>> texture;
        Result<PreparedSpriteVisual, Diagnostics> resolve(std::optional<AssetId> asset,
                                                          std::optional<core::MaterialId> material,
                                                          std::string_view) override
        {
            PreparedSpriteVisual visual;
            if (material)
                visual.material = noveltea::MaterialId(material->text());
            if (asset) {
                visual.texture_lease = texture->lease(texture);
                visual.texture = texture->value;
            }
            return Result<PreparedSpriteVisual, Diagnostics>::success(std::move(visual));
        }
    } resources;
    resources.texture = std::make_shared<ReplayAssetPins<assets::TextureAsset>>();
    resources.texture->value = sampler_pin->value;

    const auto make_stage = [&](const char* name, Color color, Rect viewport_bounds,
                                bool authored) {
        StageNode camera{.id = StageNodeId::create("camera").value()};
        camera.attachments.emplace_back(Camera{Canvas2D{{size, size}, 1, 100}});
        StageNode sprite{.id = StageNodeId::create("sprite").value()};
        core::Visual visual{.source = std::nullopt,
                            .material = std::nullopt,
                            .color = color,
                            .bounds = {0, 0, size / 4, size}};
        if (authored) {
            visual.material = compiled::MaterialApplication{
                core::MaterialId::create("replay-material").value(), {}, {}};
            visual.bounds = {0, 0, size, size};
        } else {
            visual.source = compiled::ImageVisual{AssetId::create("base-image").value()};
            sprite.ambient_motion = core::MotionTrack{
                .id = core::MotionTrackId::create("sway").value(),
                .duration_ms = 1000,
                .root =
                    core::MotionSegment{
                        1000, core::MotionOscillate{.target = {},
                                                    .kind = core::MotionOscillationKind::Horizontal,
                                                    .amplitude = 0.5,
                                                    .period_ms = 1000,
                                                    .space = core::MotionSpace::Viewport,
                                                    .clock = LayoutClockDomain::Gameplay}},
                .loop = core::MotionTrackLoop::Loop,
                .blend = core::MotionBlend::Additive,
                .clock = LayoutClockDomain::Gameplay,
            };
            sprite.attachments.emplace_back(
                InputRegion{.id = InputRegionId::create("hit").value(), .shape = visual.bounds});
        }
        sprite.attachments.emplace_back(std::move(visual));
        return Stage{StageId::create(name).value(),
                     StageSpace::Canvas2D,
                     {camera, sprite},
                     {{{{}, {camera.id}}, ViewportOutput{.bounds = viewport_bounds}}}};
    };
    auto lower = make_stage("lower", {1, 0, 0, 1}, {0, 0, 1, 1}, false);
    auto upper = make_stage("upper", {0, 0, 1, 1}, {0.5f, 0.25f, 0.5f, 0.5f}, true);
    SpatialDefinitions definitions;
    definitions.stages.emplace(lower.id, lower);
    definitions.stages.emplace(upper.id, upper);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(
        definitions, {{{owner, StageMountSlotId::create("lower").value()}, lower.id},
                      {{owner, StageMountSlotId::create("upper").value()}, upper.id}}));
    StagePresentationBackend backend(resources);
    const auto revision = PresentationSnapshotRevision::from_number(1);
    const auto admit = [&](const RealizedStageFrame& frame) -> Result<void, Diagnostics> {
        DirectCanvasDemand demand;
        demand.add_frame(frame);
        auto admitted = fixture.renderer.admit_direct_canvas(demand.batches, demand.quads + 2);
        if (!admitted)
            return admitted;
        auto replay = capture_admitted_stage_replay(fixture.renderer, frame);
        if (!replay)
            return Result<void, Diagnostics>::failure(std::move(replay).error());
        install_stage_replay(frame, std::move(replay).value());
        return Result<void, Diagnostics>::success();
    };
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              revision, viewport, admit));
    const auto* frame = backend.frame();
    REQUIRE(frame);
    REQUIRE(frame->direct_replay);
    const auto committed_generation = backend.generation();
    const auto hit = backend.pick({8, 8});
    REQUIRE(hit);
    const auto allocations = fixture.renderer.spatial_render_counters();

    const auto draw_and_read = [&](StageDrawPlan plan, bool expect_replay) {
        fixture.renderer.begin_frame();
        Diagnostics diagnostics;
        auto prepared = prepare_stage_direct_or_replay(fixture.renderer, plan, frame, nullptr,
                                                       nullptr, diagnostics);
        REQUIRE(prepared);
        CHECK(prepared.value() == expect_replay);
        if (expect_replay) {
            REQUIRE_FALSE(diagnostics.empty());
            CHECK(diagnostics.front().code == "stage.canvas_material_unavailable");
        } else {
            CHECK(diagnostics.empty());
            install_stage_replay(*frame, retain_stage_replay(plan));
        }
        REQUIRE(plan.input_frame);
        backend.set_input_sample(plan.input_frame->outputs, plan.input_frame);
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
        for (const auto& output : plan.outputs) {
            REQUIRE(output.prepared_world);
            fixture.renderer.draw_direct_canvas(*output.prepared_world, output.viewport,
                                                WorldCompositionPass::Ordinary);
        }
        CHECK(fixture.renderer.spatial_render_counters().color_target_allocations ==
              allocations.color_target_allocations);
        CHECK(fixture.renderer.spatial_render_counters().depth_target_allocations ==
              allocations.depth_target_allocations);
        fixture.renderer.set_direct_canvas_next_budget(4);
        fixture.renderer.end_frame();
        bgfx::TextureRegion readback_region;
        readback_region.init(fixture.readback, 0, 0, size, size);
        bgfx::TextureRegion color_region;
        color_region.init(fixture.color, 0, 0, size, size);
        bgfx::blit(0, readback_region, color_region);
        fixture.pixels.resize(size * size);
        const auto ready = bgfx::read(readback_region, fixture.pixels.data());
        for (int i = 0; i < 16 && fixture.renderer.last_submitted_bgfx_frame() < ready; ++i)
            fixture.renderer.end_frame();
        REQUIRE(fixture.renderer.last_submitted_bgfx_frame() >= ready);
        return fixture.pixels;
    };
    const auto current_plan = [&] {
        auto plan = make_stage_draw_plan(frame->outputs, viewport);
        plan.input_frame = snapshot_stage_draw_resources(*frame, frame->outputs);
        return plan;
    };
    // Even the first draw after successful publication must be replayable if
    // the catalog has already changed. No successful draw is needed to seed it.
    bool first_frame = false;
    bool remove_program = false;
    bool transition_sample = false;
    SECTION("first frame after admission loses the Material program")
    {
        first_frame = true;
        remove_program = true;
    }
    SECTION("clock sample loses a required custom sampler after a good frame") {}
    SECTION("clock sample loses the entire Material catalog after a good frame")
    {
        remove_program = true;
    }
    SECTION("targeted transition loses a required sampler") { transition_sample = true; }
    std::vector<std::array<std::uint8_t, 4>> baseline;
    if (!first_frame)
        baseline = draw_and_read(current_plan(), false);
    RuntimeClockUpdate clock;
    backend.realize(clock);
    clock.gameplay_time = clock.unscaled_presentation_time = std::chrono::milliseconds(250);
    backend.realize(clock);
    REQUIRE(frame->outputs.front().batch.commands().front().rect.x > 32);
    CHECK(backend.pick({8, 8}) == hit);
    StageTransitionBackend transitions(backend);
    if (transition_sample) {
        const auto id = PresentationOperationId::from_number(42);
        CameraFlashOperation flash{.common = {.id = id,
                                              .duration = std::chrono::milliseconds{100},
                                              .clock = LayoutClockDomain::Gameplay,
                                              .revisions = {revision, revision}},
                                   .target = {},
                                   .color = "#ffffff",
                                   .opacity = 0.8};
        REQUIRE(transitions.realize({{id, PresentationOperationSequence::from_number(42),
                                      PresentationOperationOwner::GameplayRuntime,
                                      CheckpointClass::Disposable, NoPresentationCompletion{}},
                                     lower_finite_operation(flash)}));
        clock.gameplay_delta = std::chrono::milliseconds{50};
        transitions.advance(clock);
    }
    supply(false, !remove_program);
    if (remove_program && !first_frame)
        fixture.renderer.set_shader_material_project(nullptr);
    CHECK(program_pin->pins > 0);
    CHECK(sampler_pin->pins > 0);
    for (int i = 0; i < 2; ++i) {
        auto plan = current_plan();
        if (transition_sample) {
            auto sampled = transitions.compose(revision);
            REQUIRE(sampled);
            REQUIRE(sampled.value().front().batch.commands().size() >
                    frame->outputs.front().batch.commands().size());
            plan = make_stage_draw_plan(sampled.value(), viewport);
            plan.input_frame = snapshot_stage_draw_resources(*frame, sampled.value());
        }
        const auto pixels = draw_and_read(std::move(plan), true);
        if (baseline.empty())
            baseline = pixels;
        CHECK(pixels == baseline);
        CHECK(pixels[8 * size + 8] == std::array<std::uint8_t, 4>{255, 0, 0, 255});
        CHECK(pixels[64 * size + 96] == std::array<std::uint8_t, 4>{0, 0, 255, 255});
        CHECK(backend.pick({8, 8}) == hit);
        CHECK(backend.revision() == revision);
        CHECK(backend.generation() == committed_generation);
        CHECK(program_pin->pins > 0);
        CHECK(sampler_pin->pins > 0);
    }
    fixture.renderer.set_shader_material_project(&materials);
    supply(true, true);
    const auto recovered = draw_and_read(current_plan(), false);
    CHECK(recovered != baseline);
    CHECK(recovered[8 * size + 8] == std::array<std::uint8_t, 4>{0, 0, 0, 255});
    CHECK_FALSE(backend.pick({8, 8}));
    transitions.reset(PresentationCancellationReason::RuntimeReset);
    backend.reset();
    fixture.assets.clear_supplemental_leases_on_owner();
    CHECK(program_pin->pins == 0);
    CHECK(sampler_pin->pins == 0);
}

TEST_CASE("Room rule-mask Material composites two live retained Stage revisions", "[gpu][spatial]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    constexpr std::uint16_t size = 128;
    ShaderMaterialProject materials;
    DebugCompositionFixture fixture;
    REQUIRE(fixture.platform.initialize(
        {.title = "Room rule mask", .width = size, .height = size, .vsync = false}));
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
    const std::string variant = fixture.renderer.active_shader_variant();
    const auto base = "system:/shaders/bgfx/" + variant + "/transition_rule_mask";
    fixture.replay_program =
        bgfx_backend::BgfxShaderLoader(fixture.assets).load_resolved_program(base);
    REQUIRE(bgfx::isValid(fixture.replay_program));
    const std::array<std::uint8_t, 8> mask{192, 192, 192, 255, 64, 64, 64, 255};
    fixture.sprite_texture = bgfx::createTexture2D(2, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                   bgfx::copy(mask.data(), mask.size()));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    ShaderDefinition shader;
    shader.id = ShaderId("room-rule-mask");
    shader.roles = {ShaderRole::Transition};
    ShaderStageDefinition vertex;
    vertex.stage = ShaderStage::Vertex;
    vertex.compiled = {ShaderCompiledBinaryRef::trusted_system(variant, base + ".vs.bin")};
    ShaderStageDefinition fragment;
    fragment.stage = ShaderStage::Fragment;
    fragment.compiled = {ShaderCompiledBinaryRef::trusted_system(variant, base + ".fs.bin")};
    shader.stages = {std::move(vertex), std::move(fragment)};
    shader.samplers = {
        {.name = "s_source", .stage = 0, .binding = ShaderSamplerSemantic::EngineTransitionSource},
        {.name = "s_target", .stage = 1, .binding = ShaderSamplerSemantic::EngineTransitionTarget},
        {.name = "s_rule", .stage = 2}};
    shader.uniforms = {{.name = "u_progress",
                        .type = ShaderUniformType::Float,
                        .default_value = 0.0f,
                        .binding = ShaderInputSemantic::EngineTransitionProgress}};
    MaterialDefinition material;
    material.id = noveltea::MaterialId("room-rule-mask");
    material.role = ShaderRole::Transition;
    material.shader = shader.id;
    material.textures = {{.sampler = "s_rule", .source = "project:/rule-mask.png"}};
    materials.shaders.push_back(std::move(shader));
    materials.materials.push_back(std::move(material));
    fixture.renderer.set_shader_material_project(&materials);
    const auto material_id = materials.materials.front().id;
    const auto resolution = resolve_material_shader_program(materials, material_id, variant);
    REQUIRE(resolution.program);
    const auto generation = fixture.assets.source_generation_on_owner();
    const assets::MaterialAssetRequest material_request{.id = "room-rule-mask"};
    const assets::ShaderProgramAssetRequest program_request{.resolution = *resolution.program};
    const assets::TextureAssetRequest texture_request{.path = "project:/rule-mask.png"};
    auto material_pin = std::make_shared<ReplayAssetPins<assets::MaterialAsset>>();
    material_pin->value = {.definition = &materials.materials.front(), .id = "room-rule-mask"};
    material_pin->key = assets::make_material_cache_key(material_request, generation);
    auto program_pin = std::make_shared<ReplayAssetPins<assets::ShaderProgramAsset>>();
    program_pin->value.handle = fixture.replay_program.idx;
    program_pin->key = assets::make_shader_program_cache_key(program_request, generation);
    auto mask_pin = std::make_shared<ReplayAssetPins<assets::TextureAsset>>();
    mask_pin->value = {.handle = fixture.sprite_texture.idx,
                       .path = texture_request.path,
                       .width = 2,
                       .height = 1};
    mask_pin->key = assets::make_texture_cache_key(texture_request, generation);
    const auto supply = [&](bool with_mask) {
        std::vector<assets::StructuredAssetLeaseRecord> records{
            {{material_request, material_pin->key}, material_pin->lease(material_pin)},
            {{program_request, program_pin->key}, program_pin->lease(program_pin)}};
        if (with_mask)
            records.push_back({{texture_request, mask_pin->key}, mask_pin->lease(mask_pin)});
        fixture.assets.set_supplemental_leases_on_owner(
            assets::StructuredAssetLeaseSet(std::move(records)));
    };
    supply(true);

    struct Resources final : SpriteResourceResolver {
        Result<PreparedSpriteVisual, Diagnostics>
        resolve(std::optional<AssetId>, std::optional<core::MaterialId>, std::string_view) override
        {
            return Result<PreparedSpriteVisual, Diagnostics>::success({});
        }
    } resources;
    const auto stage_id = StageId::create("shared").value();
    const auto room_a = RoomId::create("a").value();
    const auto room_b = RoomId::create("b").value();
    const auto slot = StageMountSlotId::create("shared").value();
    StageNode from{.id = StageNodeId::create("from").value()};
    StageNode to{.id = StageNodeId::create("to").value()};
    from.attachments.emplace_back(Camera{Canvas2D{{size, size}, 1, 100}});
    to.attachments = from.attachments;
    to.transform.position = {0, 12, 0};
    StageNode backdrop{.id = StageNodeId::create("backdrop").value()};
    backdrop.attachments.emplace_back(
        core::Visual{.color = Color{1, 0, 0, 1}, .bounds = {-size, -size, size * 3, size * 3}});
    StageNode blue = backdrop;
    blue.id = StageNodeId::create("blue-backdrop").value();
    std::get<core::Visual>(blue.attachments.front()).color = Color{0, 0, 1, 1};
    StageNode stripe{.id = StageNodeId::create("stripe").value()};
    stripe.attachments.emplace_back(
        core::Visual{.color = Color{1, 1, 1, 1}, .bounds = {-size, 0, size * 3, 12}});
    stripe.ambient_motion =
        MotionTrack{.id = MotionTrackId::create("move").value(),
                    .duration_ms = 1000,
                    .root = MotionSegment{
                        1000, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                              {{0, Vec3{0, 20, 0}}, {1000, Vec3{0, 100, 0}}}}}};
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::Canvas2D,
                                               {from, to, backdrop, blue, stripe},
                                               {{{{}, {from.id}}, ViewportOutput{}}},
                                               {},
                                               StageContinuity::Continuous});
    definitions.room_mounts.emplace(room_a,
                                    std::vector<RoomStageMount>{{slot, stage_id, {}, from.id}});
    definitions.room_mounts.emplace(room_b,
                                    std::vector<RoomStageMount>{{slot, stage_id, {}, to.id}});
    StageOccurrences occurrences;
    const RoomStageCatalog catalog{{size, size}, {}, {}, {}};
    const RoomStageGeometry geometry{};
    const PresentationLoweringDraft draft{};
    const auto project_room = [&](const RoomId& room, unsigned visit, bool show_blue) {
        const std::array<RoomStageResolveDraft, 1> overrides{RoomStageResolveDraft{
            stage_id,
            slot,
            {{{backdrop.id}, {.visible = !show_blue, .position = std::nullopt}},
             {{blue.id}, {.visible = show_blue, .position = std::nullopt}}}}};
        const RoomStageSource source{
            .owner = CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(visit), room},
            .room = room,
            .definition = nullptr,
            .presentation = draft,
            .overlays = {},
            .bounded_geometry = &geometry,
            .stage_drafts = overrides};
        auto projected = RoomStageProjection::prepare(occurrences, catalog, {source}, definitions);
        REQUIRE(projected);
        occurrences = std::move(projected).value();
    };
    StagePresentationBackend stages(resources);
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    project_room(room_a, 1, false);
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()), first,
                             {size, size}));
    stages.realize({});
    project_room(room_b, 2, true);
    REQUIRE(stages.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()), second,
                             {size, size}));
    StageTransitionBackend transitions(stages);
    PresentationCoordinator coordinator(nullptr, &transitions);
    const auto operation = PresentationOperationId::from_number(1);
    REQUIRE(coordinator.accept(RoomNavigationTransitionOperation{
        .common = {.id = operation,
                   .duration = std::chrono::milliseconds{1000},
                   .revisions = {first, second}},
        .target = {room_a, room_b},
        .kind = compiled::TransitionKind::Material,
        .color = std::nullopt,
        .completion = {std::bit_cast<FlowFrameId>(std::uint64_t{4}),
                       std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{5})},
        .material = core::MaterialId::create("room-rule-mask").value()}));
    REQUIRE(coordinator.deliver_pending());
    const auto read_pixels = [&](std::uint64_t request, bool expect_material = true) {
        REQUIRE(transitions.render_state());
        REQUIRE(fixture.renderer.request_screenshot_capture({request, size, size}));
        std::optional<RendererScreenshotCapture> capture;
        for (unsigned frame = 0; frame < 32 && !capture; ++frame) {
            fixture.renderer.begin_frame();
            REQUIRE(
                fixture.renderer.prepare_world_transition_surfaces(WorldTransitionSceneMode::Dual));
            for (const auto pass : {WorldCompositionPass::Source, WorldCompositionPass::Target}) {
                const auto revision = pass == WorldCompositionPass::Source ? first : second;
                auto outputs = transitions.compose(revision);
                REQUIRE(outputs);
                REQUIRE(outputs.value().size() == 1);
                const auto& output = outputs.value().front();
                fixture.renderer.draw_stage_canvas(output.batch, output.geometry.viewport, pass);
                fixture.renderer.composite_world_surface_to_transition_scene(pass);
            }
            const bool composited = fixture.renderer.composite_world_transition_material(
                material_id, transitions.render_state()->progress);
            REQUIRE(composited == expect_material);
            if (!composited)
                fixture.renderer.composite_world_transition_scene(WorldCompositionPass::Target);
            fixture.renderer.finalize_screenshot_capture();
            fixture.renderer.end_frame();
            capture = fixture.renderer.take_screenshot_capture();
        }
        REQUIRE(capture);
        return capture->pixels;
    };
    const auto sample = [&](const std::vector<std::uint8_t>& pixels, unsigned x) {
        unsigned rows = 0;
        unsigned sum = 0;
        for (unsigned y = 0; y < size; ++y) {
            const auto i = 4 * (y * size + x);
            if (pixels[i] > 220 && pixels[i + 1] > 220 && pixels[i + 2] > 220) {
                ++rows;
                sum += y;
            }
        }
        REQUIRE(rows > 4);
        return static_cast<int>(sum / rows);
    };
    RuntimeClockUpdate clocks;
    clocks.gameplay_time = clocks.gameplay_delta = std::chrono::milliseconds{400};
    stages.realize(clocks);
    transitions.advance(clocks);
    const auto early = read_pixels(1);
    REQUIRE(early.size() == size * size * 4);
    CHECK(early[4 * 16] > 220);
    CHECK(early[4 * 112 + 2] > 220);
    const auto early_source = sample(early, 16);
    const auto early_target = sample(early, 112);
    CHECK(early_source != early_target);
    clocks.gameplay_delta = std::chrono::milliseconds{200};
    clocks.gameplay_time += clocks.gameplay_delta;
    stages.realize(clocks);
    transitions.advance(clocks);
    const auto late = read_pixels(2);
    REQUIRE(late.size() == early.size());
    CHECK(sample(late, 16) != early_source);
    CHECK(sample(late, 112) != early_target);
    CHECK(fixture.renderer.world_transition_surface_diagnostics().active_native_scene_targets == 2);
    SECTION("Skip releases the outgoing revision") { transitions.skip_operation(operation); }
    SECTION("A missing author-owned rule mask fails closed")
    {
        supply(false);
        const auto failed = read_pixels(3, false);
        REQUIRE(failed.size() == late.size());
        CHECK(failed[4 * 16 + 2] > 220);
        CHECK(failed[4 * 112 + 2] > 220);
        transitions.fail_operation(operation, {.code = "presentation.transition_material_failed",
                                               .message = "Rule mask is not resident"});
        const auto facts = transitions.take_acknowledgements();
        REQUIRE_FALSE(facts.empty());
        CHECK(std::holds_alternative<BackendOperationFailed>(facts.back().fact));
    }
    CHECK(transitions.active_revisions().empty());
    stages.retain_only({});
    CHECK_FALSE(stages.frame(first));
    CHECK(stages.frame(second));
    fixture.renderer.retire_world_transition_surfaces();
    CHECK(fixture.renderer.world_transition_surface_diagnostics().active_native_scene_targets == 0);
    fixture.assets.clear_supplemental_leases_on_owner();
    CHECK(mask_pin->pins == 0);
    CHECK(program_pin->pins == 0);
    fixture.renderer.set_shader_material_project(nullptr);
}

namespace {
void initialize_text_renderer(DebugCompositionFixture& fixture, std::uint16_t size)
{
    using namespace noveltea;
    fixture.assets.mount_directory("system",
                                   std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system");
    REQUIRE(fixture.platform.initialize(
        {.title = "ActiveText admission", .width = size, .height = size, .vsync = false}));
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
}

noveltea::RendererScreenshotCapture
capture_active_text(DebugCompositionFixture& fixture, const noveltea::ActiveTextLayout& live_layout,
                    std::uint16_t size, std::uint64_t request)
{
    using namespace noveltea;
    REQUIRE(fixture.renderer.request_screenshot_capture({request, size, size}));
    std::optional<RendererScreenshotCapture> capture;
    for (unsigned frame = 0; frame < 32 && !capture; ++frame) {
        fixture.renderer.begin_frame();
        fixture.renderer.composite_ordinary_world_surface();
        fixture.renderer.draw_active_text(live_layout);
        fixture.renderer.finalize_screenshot_capture();
        fixture.renderer.end_frame();
        capture = fixture.renderer.take_screenshot_capture();
    }
    REQUIRE(capture);
    return std::move(*capture);
}
} // namespace

TEST_CASE("ActiveText icons blend straight RGBA beneath decorations and respect the text clip",
          "[gpu][active-text][inline-icon]")
{
    using namespace noveltea;
    constexpr std::uint16_t size = 128;
    DebugCompositionFixture fixture;
    initialize_text_renderer(fixture, size);
    const std::uint8_t texel[] = {200, 128, 255, 128};
    fixture.sprite_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                   bgfx::copy(texel, sizeof(texel)));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    ActiveTextLayoutOptions options;
    options.bounds = {16, 16, 40, 96};
    options.default_font_alias = "sys";
    options.default_text_size = 40;
    options.icon_dimensions = [](const auto&) { return Vec2{2, 1}; };
    auto layout = build_active_text_layout(
        core::parse_rich_text("[s][icon=flag tint=#f00][/s]"), options,
        [&](const StyledText& text) { return fixture.renderer.layout_text(text); });
    REQUIRE(layout.glyphs.size() == 1);
    auto& glyph = layout.glyphs.front();
    REQUIRE(glyph.icon);
    glyph.icon->texture.handle = fixture.sprite_texture.idx;
    const auto capture = [&](float reveal, std::uint64_t id) {
        glyph.glyph_reveal_progress = reveal;
        return capture_active_text(fixture, layout, size, id);
    };
    const auto blank = capture(0, 1);
    const auto half = capture(0.5f, 2);
    const auto full = capture(1, 3);
    const auto pixel = [&](const RendererScreenshotCapture& frame, unsigned x, unsigned y) {
        const auto offset = (frame.yflip ? size - y - 1 : y) * frame.pitch + x * 4;
        const bool rgba = frame.format == RendererScreenshotPixelFormat::Rgba8;
        return std::array<int, 3>{frame.pixels.at(offset + (rgba ? 0 : 2)),
                                  frame.pixels.at(offset + 1),
                                  frame.pixels.at(offset + (rgba ? 2 : 0))};
    };
    const auto y = static_cast<unsigned>(glyph.bounds.y + 5);
    const auto bg = pixel(blank, 24, y);
    const auto result = pixel(full, 24, y);
    CHECK(std::abs(result[0] - (200 + bg[0]) / 2) <= 2);
    CHECK(std::abs(result[1] - bg[1] / 2) <= 2);
    CHECK(std::abs(result[2] - bg[2] / 2) <= 2);
    CHECK(std::abs(pixel(half, 24, y)[0] - (result[0] + bg[0]) / 2) <= 2);
    CHECK(pixel(full, 60, y) == pixel(blank, 60, y));
    bool strike = false;
    for (unsigned row = y; row < y + 35; ++row)
        strike |= pixel(full, 24, row)[1] > 180;
    CHECK(strike);
}

TEST_CASE("ActiveText retains committed GPU pixels when explicit Material admission fails",
          "[gpu][active-text]")
{
    using namespace noveltea;
    constexpr std::uint16_t size = 128;
    jobs::InlineJobExecutor executor;
    DebugCompositionFixture fixture;
    const auto residency = std::make_shared<assets::AssetResidencyManager>(assets::ResidencyBudget{
        .source_bytes = 64 * 1024 * 1024,
        .prepared_cpu_bytes = 64 * 1024 * 1024,
        .gpu_bytes = 64 * 1024 * 1024,
        .temporary_bytes = 64 * 1024 * 1024,
    });
    REQUIRE(fixture.assets.configure_async_requests(executor, residency));
    initialize_text_renderer(fixture, size);
    struct AsyncShutdown {
        jobs::InlineJobExecutor& executor;
        ~AsyncShutdown()
        {
            executor.begin_shutdown();
            (void)executor.dispatch_owner_completions(1024);
        }
    } shutdown{executor};

    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(input.good());
    auto project = core::decode_compiled_project(noveltea::core::json_access::parse(input).value());
    REQUIRE(project);
    const std::string variant = fixture.renderer.active_shader_variant();
    auto materials = make_builtin_active_text_material_project();
    auto& shader = materials.shaders.front();
    auto& material = materials.materials.front();
    shader.id = ShaderId("late-text");
    material.id = MaterialId("late-text");
    material.shader = shader.id;
    material.fallback = false;
    // Resolve a valid role and interface, but fail the actual asynchronous binary load.
    shader.stages.back().compiled = {ShaderCompiledBinaryRef::trusted_system(
        variant, "system:/shaders/bgfx/" + variant + "/missing-active-text.fs.bin")};
    const auto& settings = project.value().settings();
    core::RuntimePackageManifest manifest;
    manifest.project = {project.value().identity().name, project.value().identity().version};
    manifest.display = core::RuntimePackageDisplay{settings.display.reference_resolution,
                                                   settings.display.world_raster_policy,
                                                   settings.display.bar_color};
    manifest.accessibility = core::RuntimePackageAccessibility{settings.accessibility.ui_scale,
                                                               settings.accessibility.text_scale};
    manifest.shader_variants = {variant};
    manifest.shader_materials =
        core::RuntimePackageShaderMaterials{"shader-materials.json", "noveltea.shader-materials"};
    manifest.entries = {{"game", 1}, {"shader-materials.json", 1}};
    auto package = core::assemble_compiled_package(std::move(project).value(), std::move(manifest),
                                                   std::move(materials),
                                                   {{"game", 1}, {"shader-materials.json", 1}});
    REQUIRE(package);
    fixture.renderer.set_shader_material_project(&*package.value().shader_materials());
    fixture.assets.configure_fonts(assets::project_font_config(package.value().project(), "en"));
    assets::MandatoryAssetGate gate(fixture.assets);
    REQUIRE(gate.bind_package_on_owner(package.value(), variant,
                                       fixture.assets.source_generation_on_owner(), "en"));
    struct NoAudio final : RuntimeAudioAssetResolver {
        std::optional<std::string> resolve(const core::AssetId&,
                                           core::compiled::AudioPurpose) const override
        {
            return {};
        }
    } audio_assets;
    AudioSystem audio;
    RuntimeAudioAdapter adapter(audio, audio_assets, fixture.assets);
    RuntimePresentationBridge bridge(adapter);
    bridge.bind_mandatory_asset_gate(&gate);
    ActiveTextLayout live_layout;
    std::optional<core::PresentationSnapshotRevision> live_revision;
    REQUIRE(
        bridge.bind_snapshot_backend([&](const core::RuntimePresentationSnapshot& snapshot,
                                         const RuntimePresentationBridge::SnapshotAdmission& admit,
                                         const core::CoordinatedOperationDelivery*) {
            auto result = admit();
            if (!result)
                return result;
            auto document = core::parse_rich_text(*snapshot.text_and_choice.active_text_body);
            (void)resolve_active_text_material_occurrences(*package.value().shader_materials(),
                                                           document);
            ActiveTextLayoutOptions options;
            options.bounds = {8, 8, 112, 112};
            options.default_font_alias = "sys";
            options.default_text_size = 32;
            options.text_style.outline = {1, 0, 0, 1};
            options.text_style.outline_size = 3;
            live_layout = build_active_text_layout(document, options, [&](const StyledText& text) {
                return fixture.renderer.layout_text(text);
            });
            live_revision = snapshot.revision;
            return result;
        }));
    core::RuntimePresentationSnapshot source;
    source.revision = core::PresentationSnapshotRevision::from_number(1);
    source.text_and_choice.active_text_body = "AAAA";
    REQUIRE(bridge.reconcile_publication(source).empty());
    REQUIRE(executor.run_until_idle(1024));
    REQUIRE(bridge.flush().diagnostics.empty());
    REQUIRE_FALSE(bridge.mandatory_assets_pending());
    REQUIRE(live_revision == source.revision);
    REQUIRE(live_layout.used_shaped_layout);
    REQUIRE_FALSE(live_layout.glyphs.empty());
    const assets::FontAssetRequest font{.alias = "sys", .source_path = std::nullopt};
    REQUIRE(fixture.assets.leased_font_on_owner(font));
    const auto read_pixels = [&](std::uint64_t request) {
        return capture_active_text(fixture, live_layout, size, request).pixels;
    };
    const auto before = read_pixels(1);
    REQUIRE_FALSE(before.empty());
    unsigned white_pixels = 0;
    for (std::size_t pixel = 0; pixel + 3 < before.size(); pixel += 4)
        if (before[pixel] > 200 && before[pixel + 1] > 200 && before[pixel + 2] > 200)
            ++white_pixels;
    REQUIRE(white_pixels > 20);

    auto target = source;
    target.revision = core::PresentationSnapshotRevision::from_number(2);
    target.text_and_choice.active_text_body = "[fx=late-text]BBBB[/fx]";
    REQUIRE(bridge.reconcile_publication(target).empty());
    REQUIRE(bridge.mandatory_assets_pending());
    REQUIRE(executor.run_until_idle(1024));
    (void)bridge.flush();
    REQUIRE(bridge.mandatory_assets_failed());
    CHECK(live_revision == source.revision);
    CHECK(fixture.assets.leased_font_on_owner(font));
    CHECK_FALSE(fixture.assets.leased_material_on_owner({.id = "late-text"}));
    CHECK(read_pixels(2) == before);
    bridge.bind_mandatory_asset_gate(nullptr);
    gate.clear_package_on_owner();
    fixture.renderer.set_shader_material_project(nullptr);
}

TEST_CASE("World Stage surfaces depth test indexed primitives and composite with Canvas",
          "[gpu][spatial][model-render]")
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
    bool model = false, mirrored = false, double_sided = false, mask = false, blend = false;
    bool authored_material = false, dark = false, directional = false, model_pbr = false;
    bool pbr_back_face = false, pbr_front_face = false;
    bool spot_hard_edge = false, spot_penumbra = false, short_range = false;
    bool shadow = false, shadow_spot = false, shadow_model = false, shadow_masked_out = false;
    bool mtoon_shadow = false;
    bool shadow_blend = false, shadow_no_receive = false;
    bool shadow_rollback = false;
    bool skin_caster = false, morph_caster = false, opaque_caster = false, skin_rollback = false;
    SECTION("orthographic") {}
    SECTION("perspective") { projection = Perspective3D{60, 0.1f, 100}; }
    SECTION("opaque Model honors vertex color, factor, transformed UV and ignores alpha")
    {
        model = true;
    }
    SECTION("mirrored Model reverses winding") { model = mirrored = true; }
    SECTION("double-sided Model admits back faces") { model = double_sided = true; }
    SECTION("masked Model discards coverage below cutoff") { model = mask = true; }
    SECTION("blended Model uses premultiplied alpha") { model = blend = true; }
    SECTION("Imported PBR Model preserves emissive-only lighting in an unlit Stage")
    {
        model = model_pbr = true;
    }
    SECTION("Double-sided PBR Model lights its back face")
    {
        model = model_pbr = double_sided = pbr_back_face = true;
    }
    SECTION("Mirrored double-sided PBR Model lights its back face")
    {
        model = model_pbr = double_sided = pbr_back_face = mirrored = true;
    }
    SECTION("Mirrored double-sided PBR Model preserves front face lighting")
    {
        model = model_pbr = double_sided = pbr_front_face = mirrored = true;
    }
    SECTION("Engine3D equal-angle spotlight illuminates inside the hard cone")
    {
        authored_material = spot_hard_edge = true;
    }
    SECTION("Engine3D spotlight penumbra uses smoothstep")
    {
        authored_material = spot_penumbra = true;
    }
    SECTION("Engine3D short-range point light preserves range and unit direction")
    {
        authored_material = short_range = true;
        projection = Orthographic3D{0.02f, 0.1f, 100};
    }
    SECTION("Engine3D hemisphere illuminates a primitive in linear RGB")
    {
        authored_material = true;
    }
    SECTION("Engine3D Mesh without lights remains dark") { authored_material = dark = true; }
    SECTION("Engine3D Box lights its outward front face")
    {
        authored_material = directional = true;
    }
    SECTION("Directional depth map darkens an otherwise lit receiver")
    {
        authored_material = directional = shadow = true;
    }
#if NOVELTEA_ENABLE_MODEL_VRM
    SECTION("Directional PCF shadow shifts MToon to its shade color")
    {
        authored_material = directional = shadow = mtoon_shadow = true;
    }
#endif
    SECTION("Spot depth map darkens an otherwise lit receiver")
    {
        authored_material = directional = shadow = shadow_spot = true;
    }
    SECTION("Masked Model casts with surviving alpha coverage")
    {
        authored_material = directional = shadow = shadow_model = true;
    }
    SECTION("Skinned masked Model casts at the deformed location")
    {
        authored_material = directional = shadow = shadow_model = skin_caster = true;
    }
    SECTION("Morphed opaque Model casts at the deformed location")
    {
        authored_material = directional = shadow = shadow_model = morph_caster = true;
        opaque_caster = true;
    }
    SECTION("Combined skin and morph Model shares its deformed shadow across cameras")
    {
        authored_material = directional = shadow = shadow_model = skin_caster = morph_caster = true;
    }
    SECTION("Skin atlas exhaustion retains the previous complete camera sample")
    {
        authored_material = directional = shadow = shadow_model = skin_caster = skin_rollback =
            true;
    }
    SECTION("Masked Model does not cast below alpha cutoff")
    {
        authored_material = directional = shadow = shadow_model = shadow_masked_out = true;
    }
    SECTION("Blend Model cannot cast even with explicit participation")
    {
        authored_material = directional = shadow = shadow_model = shadow_blend = true;
    }
    SECTION("Receiver opt-out ignores a live map")
    {
        authored_material = directional = shadow = shadow_no_receive = true;
    }
    SECTION("Shadow pool exhaustion preserves the previous camera sample")
    {
        authored_material = directional = shadow = shadow_rollback = true;
    }
    SECTION("Engine3D mirrored primitive preserves outward lighting")
    {
        authored_material = mirrored = true;
    }
    std::optional<GridSize> plane_grid;
    SECTION("subdivided planes keep depth order, color and blending") { plane_grid = {16, 9}; }
    SECTION("subdivided Engine3D plane preserves lighting")
    {
        authored_material = true;
        plane_grid = {254, 254};
    }
    SECTION("subdivided mirrored Engine3D plane preserves outward lighting")
    {
        authored_material = mirrored = true;
        plane_grid = {255, 254};
    }
    SECTION("subdivided plane still receives a directional shadow")
    {
        authored_material = directional = shadow = true;
        plane_grid = {16, 9};
    }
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
    for (auto& command : mesh.commands)
        command.primitive_mesh = true;
    ShaderMaterialProject materials;
    if (authored_material) {
        const std::string variant = fixture.renderer.active_shader_variant();
        const auto base = "system:/shaders/bgfx/" + variant +
                          (mtoon_shadow ? "/engine_3d_mtoon" : "/engine_3d_pbr");
        fixture.replay_program = BgfxShaderLoader(fixture.assets).load_resolved_program(base);
        REQUIRE(bgfx::isValid(fixture.replay_program));
        ShaderDefinition shader;
        shader.id = ShaderId("test-world-pbr");
        shader.roles = {ShaderRole::Engine3D};
        ShaderStageDefinition vertex;
        vertex.stage = noveltea::ShaderStage::Vertex;
        vertex.source.path = "engine:/world/vs_engine_3d.sc";
        vertex.compiled = {ShaderCompiledBinaryRef::trusted_system(variant, base + ".vs.bin")};
        ShaderStageDefinition fragment;
        fragment.stage = noveltea::ShaderStage::Fragment;
        fragment.compiled = {ShaderCompiledBinaryRef::trusted_system(variant, base + ".fs.bin")};
        shader.stages = {std::move(vertex), std::move(fragment)};
        shader.uniforms = {{.name = "u_baseColorFactor",
                            .type = ShaderUniformType::Vec4,
                            .default_value = std::array<float, 4>{1, 1, 1, 1}},
                           {.name = "u_pbrParams",
                            .type = ShaderUniformType::Vec4,
                            .default_value = std::array<float, 4>{0, 1, 0, 1}},
                           {.name = "u_emissiveFactor",
                            .type = ShaderUniformType::Vec4,
                            .default_value = std::array<float, 4>{0, 0, 0, 1}}};
        shader.samplers = {
            {.name = "s_baseColor", .stage = 0},     {.name = "s_metallicRoughness", .stage = 1},
            {.name = "s_normal", .stage = 2},        {.name = "s_occlusion", .stage = 3},
            {.name = "s_emissive", .stage = 4},      {.name = "s_shadowMap0", .stage = 12},
            {.name = "s_shadowMap1", .stage = 13},   {.name = "s_shadowMap2", .stage = 14},
            {.name = "s_skinMatrices", .stage = 15}, {.name = "s_visualMask", .stage = 11}};
        if (mtoon_shadow) {
            shader.interface_contract = "noveltea.material-preset:engine-3d-mtoon:1";
            std::erase_if(shader.uniforms,
                          [](const auto& uniform) { return uniform.name == "u_pbrParams"; });
            const std::array<std::pair<std::string_view, std::array<float, 4>>, 8> defaults{
                {{"u_mtoonShadeColor", {0, 0, 0, 1}},
                 {"u_mtoonShading", {0, 1, .9f, .9f}},
                 {"u_mtoonMatcapColor", {1, 1, 1, 1}},
                 {"u_mtoonRimColor", {0, 0, 0, 1}},
                 {"u_mtoonRimParams", {5, 0, 1, 0}},
                 {"u_mtoonUvAnimation", {0, 0, 0, 0}},
                 {"u_mtoonOutlineColor", {0, 0, 0, 1}},
                 {"u_mtoonPipeline", {0, 0, 0, 0}}}};
            for (const auto& [name, value] : defaults)
                shader.uniforms.push_back({.name = std::string(name),
                                           .type = ShaderUniformType::Vec4,
                                           .default_value = value});
            std::erase_if(shader.samplers, [](const auto& sampler) {
                return sampler.stage == 1 || sampler.stage == 3;
            });
            constexpr std::array names{"s_mtoonShade", "s_mtoonShadingShift", "s_mtoonMatcap",
                                       "s_mtoonRim",   "s_mtoonOutlineWidth", "s_mtoonUvMask"};
            for (std::uint8_t i = 0; i < names.size(); ++i)
                shader.samplers.push_back(
                    {.name = names[i], .stage = static_cast<std::uint8_t>(5 + i)});
        }
        MaterialDefinition material;
        material.id = noveltea::MaterialId("test-world-pbr");
        material.role = ShaderRole::Engine3D;
        material.shader = shader.id;
        materials.shaders.push_back(std::move(shader));
        materials.materials.push_back(std::move(material));
        fixture.renderer.set_shader_material_project(&materials);
        const auto material_id = materials.materials.front().id;
        const auto resolution = resolve_material_shader_program(materials, material_id, variant);
        REQUIRE(resolution.program);
        const auto generation = fixture.assets.source_generation_on_owner();
        const assets::MaterialAssetRequest material_request{.id = "test-world-pbr"};
        const assets::ShaderProgramAssetRequest program_request{.resolution = *resolution.program};
        auto material_pin = std::make_shared<ReplayAssetPins<assets::MaterialAsset>>();
        material_pin->value = {.definition = &materials.materials.front(), .id = "test-world-pbr"};
        material_pin->key = assets::make_material_cache_key(material_request, generation);
        auto program_pin = std::make_shared<ReplayAssetPins<assets::ShaderProgramAsset>>();
        program_pin->value.handle = fixture.replay_program.idx;
        program_pin->key = assets::make_shader_program_cache_key(program_request, generation);
        fixture.assets.set_supplemental_leases_on_owner(assets::StructuredAssetLeaseSet(
            {{{material_request, material_pin->key}, material_pin->lease(material_pin)},
             {{program_request, program_pin->key}, program_pin->lease(program_pin)}}));
        mesh.commands.resize(1);
        auto& command = mesh.commands.front();
        command.color = {1, 1, 1, 1};
        if (!directional)
            command.shape = Rect{-1, -1, 2, 2};
        if (mirrored)
            command.world[0] = -1;
        command.material_binding.emplace();
        command.material_binding->material = material_id;
        mesh.tone_mapping = ToneMapping::None;
        if (directional)
            mesh.lighting.direct.push_back({StageOccurrenceId::from_number(1),
                                            Light{.kind = LightKind::Directional},
                                            {1, 1, 1},
                                            {},
                                            {0, 0, -1}});
        else if (!dark)
            mesh.lighting.sky = mesh.lighting.ground = {0.25f, 0.25f, 0.25f};
        if (spot_hard_edge || spot_penumbra || short_range) {
            mesh.lighting = {};
            Light light{.kind = short_range ? LightKind::Point : LightKind::Spot};
            light.range = short_range ? .005f : 10.f;
            light.inner_cone_angle_deg = spot_hard_edge ? 30.f : 0.f;
            light.outer_cone_angle_deg = spot_hard_edge ? 30.f : 60.f;
            const float intensity = short_range ? .0001f : 1.f;
            const Vec3 direction =
                spot_penumbra ? Vec3{std::sqrt(1.f - .75f * .75f), 0, -.75f} : Vec3{0, 0, -1};
            mesh.lighting.direct.push_back({StageOccurrenceId::from_number(1),
                                            light,
                                            {intensity, intensity, intensity},
                                            {0, 0, short_range ? -2.997f : -2.f},
                                            direction});
        }
        if (shadow) {
            command.shape = Rect{-2, -2, 4, 4};
            command.world = at(-5);
            command.shadows.receive = !shadow_no_receive;
            mesh.shadow_stage =
                StageMountKey{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              StageMountSlotId::create("shadow-stage").value()};
            mesh.shadow_revision = PresentationSnapshotRevision::from_number(1);
            auto& light = mesh.lighting.direct.front();
            light.direction = {.6f, 0, -.8f};
            light.position = {-3.75f, 0, 0};
            light.light.cast_shadows = true;
            light.light.shadow_resolution = 512;
            light.light.shadow_extent = 8;
            if (shadow_spot) {
                light.light.kind = LightKind::Spot;
                light.light.range = 20;
                light.light.inner_cone_angle_deg = 35;
                light.light.outer_cone_angle_deg = 45;
                light.linear_rgb = {60, 60, 60};
            }
            auto caster_world = at(-3);
            caster_world[12] = -1.5f;
            mesh.commands.push_back({.shape = Rect{-.4f, -.4f, .8f, .8f},
                                     .world = caster_world,
                                     .primitive_mesh = true,
                                     .shadows = {.cast = true}});
        }
    }
    struct StaticGeometry {
        bgfx::VertexBufferHandle vertices = BGFX_INVALID_HANDLE;
        bgfx::IndexBufferHandle indices = BGFX_INVALID_HANDLE;
        ~StaticGeometry()
        {
            if (bgfx::isValid(vertices))
                bgfx::destroy(vertices);
            if (bgfx::isValid(indices))
                bgfx::destroy(indices);
        }
    } geometry;
    if (model || shadow_model) {
        const auto layout = engine_3d_vertex_layout();
        PreparedModelVertex vertices[3]{{{-1, -1, 0}}, {{1, -1, 0}}, {{0, 1, 0}}};
        for (auto& vertex : vertices) {
            vertex.normal = {0, 0, 1};
            vertex.color = {0, 1, 1, 0.5f};
            if (shadow_model) {
                vertex.position[0] *= .4f;
                vertex.position[1] *= .4f;
            }
        }
        std::uint16_t indices[]{0, 1, 2};
        if (double_sided && !pbr_front_face)
            std::swap(indices[0], indices[1]);
        if (pbr_back_face || pbr_front_face)
            for (auto& vertex : vertices) {
                vertex.normal = {0, 0, pbr_back_face ? -1.f : 1.f};
                vertex.color = {1, 1, 1, 1};
            }
        geometry.vertices =
            bgfx::createVertexBuffer(bgfx::copy(vertices, sizeof(vertices)), layout);
        geometry.indices = bgfx::createIndexBuffer(bgfx::copy(indices, sizeof(indices)));
        const std::uint8_t pixels[]{0, 0, 0, 255, 255, 255, 255, 255};
        fixture.sprite_texture =
            bgfx::createTexture2D(2, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_POINT,
                                  bgfx::copy(pixels, sizeof(pixels)));
        auto& command = shadow_model ? mesh.commands.back() : mesh.commands.front();
        command.color = {1, 1, 0, 1};
        command.texture = Texture{fixture.sprite_texture.idx};
        command.model = ModelDrawBuffers{geometry.vertices.idx,
                                         geometry.indices.idx,
                                         mask    ? ModelAlphaMode::Mask
                                         : blend ? ModelAlphaMode::Blend
                                                 : ModelAlphaMode::Opaque,
                                         0.6f,
                                         double_sided,
                                         {0.75f, 0.5f, 1, 1},
                                         0};
        if (shadow_model) {
            command.model->alpha_mode = shadow_blend    ? ModelAlphaMode::Blend
                                        : opaque_caster ? ModelAlphaMode::Opaque
                                                        : ModelAlphaMode::Mask;
            command.model->alpha_cutoff = shadow_masked_out ? .6f : .3f;
            command.model->double_sided = true;
            command.model->pbr = ModelPbrDraw{};
            command.model->pbr->textures[0] = command.texture;
            command.transparent = shadow_blend;
            if (skin_caster) {
                command.world[12] -= 1.f;
                auto joint = identity_matrix;
                joint[12] = 1.f;
                command.model->skin = 0;
                command.model->skin_matrices =
                    std::make_shared<const std::vector<Mat4>>(std::vector<Mat4>{joint});
            }
            if (morph_caster) {
                command.world[12] -= 1.f;
                auto primitive = std::make_shared<PreparedModelPrimitive>();
                primitive->vertices.assign(std::begin(vertices), std::end(vertices));
                primitive->morph_deltas = {{{0, {1, 0, 0}}, {1, {1, 0, 0}}, {2, {1, 0, 0}}}};
                command.model->morph_source = primitive;
                command.model->morph_weights = {{0, 1.f}};
            }
        }
        if (model_pbr) {
            command.model->pbr = ModelPbrDraw{.emissive = {0.25f, 0.0f, 0.0f}};
            if (pbr_back_face || pbr_front_face) {
                command.color = {1, 1, 1, 1};
                command.model->pbr = ModelPbrDraw{.factors = {0, 1, 0, 1}};
                mesh.lighting.direct.push_back({StageOccurrenceId::from_number(1),
                                                Light{.kind = LightKind::Directional},
                                                {1, 1, 1},
                                                {},
                                                {0, 0, -1}});
            }
            mesh.commands.resize(1);
            mesh.tone_mapping = ToneMapping::None;
        }
        if (mirrored)
            command.world[0] = -1;
        if (blend) {
            command.transparent = true;
            std::swap(mesh.commands[0], mesh.commands[1]);
        }
    }
    const auto color_only = fixture.renderer.allocate_stage_surface(viewport);
    REQUIRE(color_only);
    if (plane_grid)
        for (auto& command : mesh.commands)
            command.grid = plane_grid;
    StageSurfacePass pass{color_only.value(), viewport, mesh};
    CHECK_FALSE(fixture.renderer.validate_stage_surface_passes(std::span(&pass, 1)));
    const auto depth = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(depth);
    pass.target = depth.value();
    REQUIRE(fixture.renderer.validate_stage_surface_passes(std::span(&pass, 1)));
    std::vector<StageSurfacePass> passes{pass};
    if (shadow) {
        const auto second = fixture.renderer.allocate_stage_surface(viewport, true);
        REQUIRE(second);
        passes.push_back({second.value(), viewport, mesh});
    }
    fixture.renderer.begin_frame();
    bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
    bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
    const auto depth_before = fixture.renderer.spatial_render_counters().depth_target_allocations;
    const auto submitted = fixture.renderer.draw_stage_surface_passes(passes);
    if (!submitted)
        for (const auto& diagnostic : submitted.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(submitted);
    CHECK(fixture.renderer.spatial_render_counters().dynamic_morph_vertex_buffer_allocations ==
          (morph_caster ? 1 : 0));
    if (shadow) {
        // Two camera scratch targets plus one shared directional depth map.
        CHECK(fixture.renderer.spatial_render_counters().depth_target_allocations - depth_before ==
              3);
    } else {
        // Only the camera scratch target: no shadow map is allocated.
        CHECK(fixture.renderer.spatial_render_counters().depth_target_allocations - depth_before ==
              1);
    }
    QuadBatch composite;
    composite.draw({.rect = viewport, .surface_source = pass.target->surface});
    composite.draw_colored_quad({0, 0, 8, size}, {1, 1, 1, 1});
    fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
    fixture.renderer.end_frame();
    if (shadow) {
        fixture.renderer.begin_frame();
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
        const auto before = fixture.renderer.spatial_render_counters().depth_target_allocations;
        if (morph_caster) {
            for (auto& camera_pass : passes) {
                auto& caster = std::get<WorldMeshBatch>(camera_pass.content).commands.back();
                caster.world[12] -= 1.f;
                caster.model->morph_weights[0] = 2.f;
            }
        }
        REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
        CHECK(fixture.renderer.spatial_render_counters().dynamic_morph_vertex_buffer_allocations ==
              (morph_caster ? 1 : 0));
        // Scratch camera targets and the depth map are reused after the previous
        // GPU frame has completed submission, with no new pool allocations.
        CHECK(fixture.renderer.spatial_render_counters().depth_target_allocations == before);
        fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        fixture.renderer.end_frame();
    }
    if (skin_rollback) {
        auto candidate = pass;
        auto& commands = std::get<WorldMeshBatch>(candidate.content).commands;
        const auto caster = commands.back();
        for (std::uint64_t i = 1; i <= 256; ++i) {
            auto duplicate = caster;
            duplicate.model->occurrence = i;
            commands.push_back(std::move(duplicate));
        }
        fixture.renderer.begin_frame();
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(std::span(&candidate, 1)));
        CHECK(fixture.renderer.retained_stage_sample());
        fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        fixture.renderer.end_frame();
    }
    if (shadow_rollback) {
        auto replacement = fixture.renderer.allocate_stage_surface(viewport, true);
        REQUIRE(replacement);
        auto candidate = pass;
        candidate.target = replacement.value();
        // Completely occupy the pool with public leases. Idle depth maps
        // must yield to admitted targets, not mask actual pool exhaustion.
        std::vector<RenderSurfaceLease> occupied;
        for (std::size_t i = 0; i < RenderSurfacePool::capacity; ++i) {
            auto target = fixture.renderer.allocate_stage_surface(viewport);
            if (!target) {
                REQUIRE(target.error().front().code == "render_surface.pool_exhausted");
                break;
            }
            occupied.push_back(std::move(target).value());
        }
        fixture.renderer.begin_frame();
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
        const auto refused =
            fixture.renderer.draw_stage_surface_passes(std::span(&candidate, 1), {}, true);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().front().code == "render_surface.pool_exhausted");
        REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
        CHECK(fixture.renderer.retained_stage_sample());
        fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        fixture.renderer.end_frame();
    }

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
    if (model_pbr) {
        if (pbr_back_face || pbr_front_face) {
            for (std::size_t channel = 0; channel < 3; ++channel)
                CHECK(center[channel] > 100);
            CHECK(center[3] == 255);
            return;
        }
        CHECK(std::abs(int(center[0]) - 137) <= 2);
        CHECK(center[1] <= 2);
        CHECK(center[2] <= 2);
        CHECK(center[3] == 255);
        return;
    }
    if (authored_material) {
        // A quarter linear irradiance encodes to approximately 137/255.
        if (shadow) {
            for (std::size_t channel = 0; channel < 3; ++channel) {
                if (shadow_masked_out || shadow_blend || shadow_no_receive)
                    CHECK(center[channel] > 100);
                else
                    CHECK(center[channel] < 20);
            }
            const auto lit = pixel(96, size / 2);
            CHECK(lit[0] > 100);
            CHECK(lit[1] > 100);
            CHECK(lit[2] > 100);
        } else if (spot_hard_edge || spot_penumbra || short_range) {
            for (std::size_t channel = 0; channel < 3; ++channel) {
                if (spot_penumbra) {
                    // At the center, cosine is approximately .75, halfway through
                    // the penumbra. Smoothstep gives .5 radiance, not .25.
                    CHECK(center[channel] >= 100);
                    CHECK(center[channel] <= 120);
                } else
                    CHECK(center[channel] > 105);
                if (short_range)
                    CHECK(pixel(size / 2 + 40, size / 2)[channel] <= 2);
            }
        } else if (directional) {
            for (std::size_t channel = 0; channel < 3; ++channel)
                CHECK(center[channel] > 100);
        } else {
            const int expected = dark ? 0 : 137;
            for (std::size_t channel = 0; channel < 3; ++channel)
                CHECK(std::abs(int(center[channel]) - expected) <= 2);
        }
        CHECK(center[3] == 255);
        fixture.renderer.set_shader_material_project(nullptr);
        fixture.assets.clear_supplemental_leases_on_owner();
        return;
    }
    const int expected_red = mask ? 128 : blend ? 64 : 0;
    const int expected_green = mask ? 0 : blend ? 64 : 128;
    CHECK(std::abs(int(center[0]) - expected_red) <= 2);
    CHECK(std::abs(int(center[1]) - expected_green) <= 2);
    CHECK(center[2] >= 126);
    CHECK(center[2] <= 129);
    CHECK(center[3] == 255);
    CHECK(pixel(4, size / 2) == std::array<std::uint8_t, 4>{255, 255, 255, 255});
}

#if NOVELTEA_ENABLE_MODEL_VRM
TEST_CASE("Grid meshes match ordinary Canvas and World draws up to the 16-bit limit",
          "[gpu][spatial][grid-mesh]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    constexpr std::uint16_t size = 128;
    const Rect viewport{0, 0, size, size};
    DebugCompositionFixture fixture;
    REQUIRE(fixture.platform.initialize(
        {.title = "Grid mesh", .width = size, .height = size, .vsync = false}));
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
    fixture.framebuffer = bgfx::createFrameBuffer(1, &fixture.color, false);
    REQUIRE(bgfx::isValid(fixture.framebuffer));
    // Four distinct texels expose any swapped, mirrored or uncropped UV.
    const std::uint32_t texels[]{0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff};
    fixture.sprite_texture =
        bgfx::createTexture2D(2, 2, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_POINT,
                              bgfx::copy(texels, sizeof(texels)));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    auto depth = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(depth);

    const auto capture = [&](const auto& draw) {
        fixture.renderer.begin_frame();
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
        draw();
        fixture.renderer.end_frame();
        bgfx::TextureRegion dst, src;
        dst.init(fixture.readback, 0, 0, size, size);
        src.init(fixture.color, 0, 0, size, size);
        bgfx::blit(0, dst, src);
        std::vector<std::array<std::uint8_t, 4>> pixels(size * size);
        const auto ready = bgfx::read(dst, pixels.data());
        for (unsigned frame = 0; frame < 16 && fixture.renderer.last_submitted_bgfx_frame() < ready;
             ++frame)
            fixture.renderer.end_frame();
        REQUIRE(fixture.renderer.last_submitted_bgfx_frame() >= ready);
        return pixels;
    };
    const auto same = [](const auto& a, const auto& b) {
        // Independently interpolated edges may round one texel boundary differently.
        std::size_t different = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            for (std::size_t channel = 0; channel < 4; ++channel)
                if (std::abs(int(a[i][channel]) - int(b[i][channel])) > 1) {
                    ++different;
                    break;
                }
        return different <= 2 * size;
    };
    const std::array<std::uint8_t, 4> black{0, 0, 0, 255};
    // Render-target readback keeps the device's own row order.
    const std::size_t corner =
        bgfx::getCaps()->originBottomLeft ? size - 1u : std::size_t{size} * size - 1;

    QuadCommand artwork{.rect = viewport, .uv = {.25f, .25f, .5f, .5f}};
    artwork.texture = Texture{fixture.sprite_texture.idx};
    artwork.texture_sampler = MaterialTextureSampler::ClampNearest;
    const auto screen = [&](const QuadCommand& command) {
        return capture([&] {
            QuadBatch batch;
            batch.draw(command);
            const QuadBatch* batches[]{&batch};
            REQUIRE(fixture.renderer.admit_direct_canvas(batches, 1));
            auto prepared = fixture.renderer.prepare_direct_canvas(batches);
            REQUIRE(prepared);
            fixture.renderer.draw_direct_canvas(*prepared.value().front(), viewport,
                                                WorldCompositionPass::Ordinary);
        });
    };

    SECTION("direct Canvas Visual")
    {
        const auto ordinary = screen(artwork);
        REQUIRE(ordinary[corner] == std::array<std::uint8_t, 4>{255, 255, 255, 255});
        for (const auto grid : {GridSize{1, 1}, GridSize{7, 3}, GridSize{254, 254},
                                GridSize{255, 254}, GridSize{254, 255}}) {
            CAPTURE(grid[0], grid[1]);
            auto subdivided = artwork;
            subdivided.grid = grid;
            const auto pixels = screen(subdivided);
            // Only the last two triangles cover the bottom-right pixel.
            CHECK(pixels[corner] == ordinary[corner]);
            CHECK(std::ranges::find(pixels, black) == pixels.end());
            CHECK(same(pixels, ordinary));
        }
    }
    SECTION("direct Canvas refuses invalid and oversized demand without consuming geometry")
    {
        fixture.renderer.begin_frame();
        const auto layout = engine_3d_vertex_layout();
        QuadBatch committed;
        committed.draw(artwork);
        const QuadBatch* committed_batches[]{&committed};
        REQUIRE(fixture.renderer.admit_direct_canvas(committed_batches, 8));
        const auto capacity = bgfx::getAvailTransientVertexBuffer(UINT32_MAX / 128, layout);
        auto subdivided = artwork;
        subdivided.grid = {255, 255};
        QuadBatch invalid;
        invalid.draw(subdivided);
        const QuadBatch* invalid_batches[]{&invalid};
        auto result = fixture.renderer.admit_direct_canvas(invalid_batches, 1);
        REQUIRE_FALSE(result);
        CHECK(result.error().front().code == "stage.direct_canvas_geometry_invalid");
        const std::vector<GridSize> exhausting(8, GridSize{254, 254});
        result = fixture.renderer.admit_direct_canvas(committed_batches, 1, nullptr, 0, exhausting);
        REQUIRE_FALSE(result);
        CHECK(result.error().front().code == "stage.transient_capacity");
        CHECK(bgfx::getAvailTransientVertexBuffer(UINT32_MAX / 128, layout) == capacity);
        CHECK(fixture.renderer.prepare_direct_canvas(committed_batches));
        fixture.renderer.end_frame();
    }
    SECTION("World plane")
    {
        const auto camera = camera_matrices(Perspective3D{60, .1f, 100}, identity_matrix, viewport);
        REQUIRE(camera);
        WorldMeshCommand plane{.shape = Rect{-1, -1, 2, 2},
                               .uv = {.25f, .25f, .5f, .5f},
                               .texture = Texture{fixture.sprite_texture.idx},
                               .texture_sampler = MaterialTextureSampler::ClampNearest,
                               .surface_source = std::nullopt};
        plane.world[14] = -1.5f;
        plane.primitive_mesh = true;
        const bool mirrored = GENERATE(false, true);
        if (mirrored)
            plane.world[0] = -1;
        QuadBatch composite;
        composite.draw({.rect = viewport, .surface_source = depth.value()->surface});
        const auto world = [&](const WorldMeshCommand& command) {
            return capture([&] {
                WorldMeshBatch mesh{*camera, {command}};
                StageSurfacePass pass{depth.value(), viewport, mesh};
                REQUIRE(fixture.renderer.draw_stage_surface_passes(std::span(&pass, 1)));
                fixture.renderer.draw_stage_canvas(composite, viewport,
                                                   WorldCompositionPass::Ordinary);
            });
        };
        const auto ordinary = world(plane);
        REQUIRE(ordinary[corner] != black);
        auto subdivided = plane;
        subdivided.grid = {255, 254};
        const auto pixels = world(subdivided);
        CHECK(pixels[corner] == ordinary[corner]);
        CHECK(same(pixels, ordinary));

        const auto refuse = [&](std::vector<WorldMeshCommand> commands, std::string_view code) {
            fixture.renderer.begin_frame();
            const auto capacity =
                bgfx::getAvailTransientVertexBuffer(UINT32_MAX / 128, engine_3d_vertex_layout());
            // Preflight reuses an already drawn target, so offer a new candidate.
            auto candidate = fixture.renderer.allocate_stage_surface(viewport, true);
            REQUIRE(candidate);
            StageSurfacePass pass{candidate.value(), viewport,
                                  WorldMeshBatch{*camera, std::move(commands)}};
            const auto result =
                fixture.renderer.draw_stage_surface_passes(std::span(&pass, 1), {}, true);
            REQUIRE_FALSE(result);
            CHECK(result.error().front().code == code);
            CHECK(bgfx::getAvailTransientVertexBuffer(UINT32_MAX / 128,
                                                      engine_3d_vertex_layout()) == capacity);
            fixture.renderer.end_frame();
        };
        refuse(std::vector(8, subdivided), "stage.transient_capacity");
        subdivided.grid = {255, 255};
        refuse({subdivided}, "stage.grid_mesh_invalid");
        // The refused candidates left the committed image in place.
        const auto retained = capture([&] {
            subdivided.grid = {255, 255};
            StageSurfacePass pass{depth.value(), viewport, WorldMeshBatch{*camera, {subdivided}}};
            REQUIRE(fixture.renderer.draw_stage_surface_passes(std::span(&pass, 1)));
            CHECK(fixture.renderer.retained_stage_sample());
            fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        });
        CHECK(same(retained, ordinary));
    }
}

TEST_CASE("MToon hull uses the surface deformation and submits only when enabled",
          "[gpu][spatial][model-render][mtoon]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    constexpr std::uint16_t size = 128;
    const Rect viewport{0, 0, size, size};
    DebugCompositionFixture fixture;
    REQUIRE(fixture.platform.initialize(
        {.title = "MToon hull", .width = size, .height = size, .vsync = false}));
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

    auto projection = CameraProjection{Orthographic3D{4, .1f, 100}};
    auto mode = ModelMToonOutlineMode::WorldCoordinates;
    bool mirrored = false, deformed = false;
    SECTION("world coordinates") {}
    SECTION("screen coordinates orthographic") { mode = ModelMToonOutlineMode::ScreenCoordinates; }
    SECTION("screen coordinates perspective")
    {
        projection = Perspective3D{60, .1f, 100};
        mode = ModelMToonOutlineMode::ScreenCoordinates;
    }
    SECTION("mirrored skin and morph") { mirrored = deformed = true; }
    const auto camera = camera_matrices(projection, identity_matrix, viewport);
    REQUIRE(camera);
    const std::array<std::array<float, 3>, 8> positions{{{-1, -1, -1},
                                                         {1, -1, -1},
                                                         {1, 1, -1},
                                                         {-1, 1, -1},
                                                         {-1, -1, 1},
                                                         {1, -1, 1},
                                                         {1, 1, 1},
                                                         {-1, 1, 1}}};
    auto source = std::make_shared<PreparedModelPrimitive>();
    for (const auto& position : positions) {
        PreparedModelVertex vertex;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            vertex.position[axis] = position[axis] * .6f;
            vertex.normal[axis] = position[axis] / std::sqrt(3.f);
        }
        source->vertices.push_back(vertex);
    }
    const std::uint16_t indices[]{4, 5, 6, 4, 6, 7, 0, 3, 2, 0, 2, 1, 1, 2, 6, 1, 6, 5,
                                  0, 4, 7, 0, 7, 3, 3, 7, 6, 3, 6, 2, 0, 1, 5, 0, 5, 4};
    struct Geometry {
        bgfx::VertexBufferHandle vertices;
        bgfx::IndexBufferHandle indices;
        ~Geometry()
        {
            if (bgfx::isValid(vertices))
                bgfx::destroy(vertices);
            if (bgfx::isValid(indices))
                bgfx::destroy(indices);
        }
    } geometry{bgfx::createVertexBuffer(
                   bgfx::copy(source->vertices.data(),
                              static_cast<std::uint32_t>(source->vertices.size() *
                                                         sizeof(PreparedModelVertex))),
                   engine_3d_vertex_layout()),
               bgfx::createIndexBuffer(bgfx::copy(indices, sizeof(indices)))};
    REQUIRE(bgfx::isValid(geometry.vertices));
    REQUIRE(bgfx::isValid(geometry.indices));

    WorldMeshCommand command{.shape = InputBox{{-.6f, -.6f, -.6f}, {.6f, .6f, .6f}},
                             .color = {1, 1, 1, 1}};
    command.world[14] = -3;
    if (mirrored)
        command.world[0] = -1;
    command.model = ModelDrawBuffers{geometry.vertices.idx,
                                     geometry.indices.idx,
                                     ModelAlphaMode::Opaque,
                                     .5f,
                                     false,
                                     {0, 0, 1, 1},
                                     0};
    command.model->pbr.emplace();
    command.model->mtoon.emplace();
    auto& toon = command.model->mtoon->parameters;
    toon.outline_width = mode == ModelMToonOutlineMode::WorldCoordinates ? .25f : .08f;
    toon.outline_color = {0, 0, 1};
    toon.outline_lighting_mix = 0;
    if (deformed) {
        source->morph_deltas.emplace_back();
        for (std::uint32_t vertex = 0; vertex < source->vertices.size(); ++vertex)
            source->morph_deltas.back().push_back({vertex, {.15f, 0, 0}});
        command.model->morph_source = source;
        command.model->morph_weights = {{0, 1}};
        command.model->skin = 0;
        auto joint = identity_matrix;
        joint[12] = .1f;
        command.model->skin_matrices =
            std::make_shared<const std::vector<Mat4>>(std::vector<Mat4>{joint});
    }
    WorldMeshBatch mesh{*camera, {command}};
    mesh.tone_mapping = ToneMapping::None;
    mesh.lighting.sky = mesh.lighting.ground = {.25f, .25f, .25f};
    auto depth = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(depth);
    StageSurfacePass pass{depth.value(), viewport, mesh};
    QuadBatch composite;
    composite.draw({.rect = viewport, .surface_source = pass.target->surface});
    auto& part = *std::get<WorldMeshBatch>(pass.content).commands.front().model;
    const auto render = [&](std::uint32_t expected_outlines) {
        fixture.renderer.begin_frame();
        const auto outlines_before =
            fixture.renderer.spatial_render_counters().mtoon_outline_submissions;
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(std::span(&pass, 1)));
        CHECK(fixture.renderer.spatial_render_counters().mtoon_outline_submissions -
                  outlines_before ==
              expected_outlines);
        fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        fixture.renderer.end_frame();
        bgfx::TextureRegion dst, src;
        dst.init(fixture.readback, 0, 0, size, size);
        src.init(fixture.color, 0, 0, size, size);
        bgfx::blit(0, dst, src);
        std::vector<std::array<std::uint8_t, 4>> pixels(size * size);
        const auto ready_frame = bgfx::read(dst, pixels.data());
        bool ready = false;
        for (unsigned frame = 0; frame < 16; ++frame)
            if (bgfx::frame() >= ready_frame) {
                ready = true;
                break;
            }
        REQUIRE(ready);
        return pixels;
    };
    const auto no_outline = render(0);
    const auto center = no_outline[size * (size / 2) + size / 2];
    for (unsigned channel = 0; channel < 3; ++channel)
        CHECK(std::abs(int(center[channel]) - 137) <= 4);
    part.mtoon->parameters.outline_mode = mode;
    const auto outlined = render(1);
    CHECK(outlined[size * (size / 2) + size / 2] == center);
    CHECK(std::ranges::any_of(outlined, [](const auto& pixel) {
        return pixel[0] <= 2 && pixel[1] <= 2 && pixel[2] >= 253;
    }));
    if (mode == ModelMToonOutlineMode::WorldCoordinates) {
        const auto original_width = part.mtoon->parameters.outline_width;
        // At 32 pixels per unit, a 0.64-pixel hull must blend even without MSAA.
        part.mtoon->parameters.outline_width = .02f;
        const auto thin = render(1);
        CHECK(std::ranges::any_of(
            thin, [](const auto& pixel) { return pixel[2] > pixel[0] + 10 && pixel[2] < 250; }));
        CHECK(std::ranges::none_of(thin, [](const auto& pixel) { return pixel[2] >= 250; }));
        part.mtoon->parameters.outline_width = .005f;
        CHECK(render(1) == no_outline);
        part.mtoon->parameters.outline_width = original_width;
    }
    const std::array<std::uint8_t, 4> black{0, 0, 0, 255};
    fixture.sprite_texture =
        bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_POINT,
                              bgfx::copy(black.data(), black.size()));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    part.mtoon->textures[4] = {fixture.sprite_texture.idx};
    CHECK(render(1) == no_outline);
    part.mtoon->parameters.outline_width = 0;
    CHECK(render(0) == no_outline);

    // With a single light behind the surface, the shade term rather than
    // the base color must receive the radiance.
    auto& draw_batch = std::get<WorldMeshBatch>(pass.content);
    auto& parameters = part.mtoon->parameters;
    draw_batch.lighting = {};
    draw_batch.lighting.direct.push_back({StageOccurrenceId::from_number(1),
                                          Light{.kind = LightKind::Directional},
                                          {.25f, .25f, .25f},
                                          {},
                                          {0, 0, 1}});
    parameters.shade_color = {1, 0, 0};
    parameters.shading_shift = 0;
    parameters.shading_toony = .9f;
    const auto center_pixel = [&](const auto& pixels) {
        return pixels[size * (size / 2) + size / 2];
    };
    const auto expect_pixel = [&](const auto& pixels, std::array<int, 3> expected) {
        int total_delta = 0, max_delta = 0;
        for (unsigned y = size / 2 - 2; y <= size / 2 + 2; ++y)
            for (unsigned x = size / 2 - 2; x <= size / 2 + 2; ++x)
                for (unsigned channel = 0; channel < 3; ++channel) {
                    const int delta =
                        std::abs(int(pixels[y * size + x][channel]) - expected[channel]);
                    total_delta += delta;
                    max_delta = std::max(max_delta, delta);
                }
        CHECK(total_delta <= 5 * 5 * 3 * 4);
        CHECK(max_delta <= 12);
    };
    expect_pixel(render(0), {137, 0, 0});
    draw_batch.lighting.direct.front().direction = {0, 0, -1};
    expect_pixel(render(0), {137, 137, 137});
    parameters.shading_shift = -1;
    // The cube's interpolated front normal is nearly +Z at its center,
    // so a shift of -1 cannot retain the fully lit base color.
    const auto shifted = center_pixel(render(0));
    CHECK(shifted[0] >= 133);
    CHECK(shifted[1] < 125);
    CHECK(shifted[2] < 125);

    struct TestTextures {
        std::vector<bgfx::TextureHandle> handles;
        ~TestTextures()
        {
            for (const auto handle : handles)
                bgfx::destroy(handle);
        }
        Texture make(std::uint16_t width, std::span<const std::uint8_t> bytes)
        {
            const auto handle = bgfx::createTexture2D(
                width, 1, false, 1, bgfx::TextureFormat::RGBA8,
                BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                bgfx::copy(bytes.data(), static_cast<std::uint32_t>(bytes.size())));
            REQUIRE(bgfx::isValid(handle));
            handles.push_back(handle);
            return {handle.idx};
        }
    };
    TestTextures textures;
    const std::array<std::uint8_t, 4> white_pixel{255, 255, 255, 255};
    const auto white = textures.make(1, white_pixel);
    part.mtoon->textures[1] = white;
    parameters.shading_shift_texture_scale = 1;
    expect_pixel(render(0), {137, 137, 137});
    part.mtoon->textures[1] = {};
    // Shade texture and factor multiply in linear RGB.
    const std::array<std::uint8_t, 4> green_pixel{0, 255, 0, 255};
    part.mtoon->textures[0] = textures.make(1, green_pixel);
    parameters.shade_color = {1, 1, 1};
    parameters.shading_shift = 0;
    draw_batch.lighting.direct.front().direction = {0, 0, 1};
    expect_pixel(render(0), {0, 137, 0});
    part.mtoon->textures[0] = {};
    draw_batch.lighting = {};
    parameters.shading_shift = 0;
    parameters.matcap_factor = {0, .25f, 0};
    parameters.rim_lighting_mix = 0;
    part.mtoon->textures[2] = white;
    expect_pixel(render(0), {0, 137, 0});
    part.mtoon->textures[2] = {};
    parameters.parametric_rim_color = {0, 0, .25f};
    parameters.parametric_rim_fresnel_power = 0;
    expect_pixel(render(0), {0, 0, 137});
    parameters.parametric_rim_color = {};

    // Equalization must remove normal-dependent variation from the Stage's
    // hemisphere fill, including on a skinned or morphed silhouette.
    draw_batch.lighting.sky = {1, 0, 0};
    draw_batch.lighting.ground = {0, 0, 1};
    parameters.gi_equalization = 1;
    const auto equalized = render(0);
    expect_pixel(equalized, {188, 0, 188});
    parameters.gi_equalization = 0;
    const auto unequalized = render(0);
    CHECK(
        std::ranges::any_of(std::views::iota(std::size_t{0}, equalized.size()), [&](std::size_t i) {
            return equalized[i][0] >= 184 && equalized[i][0] <= 192 && equalized[i][2] >= 184 &&
                   equalized[i][2] <= 192 &&
                   std::abs(int(equalized[i][0]) - int(unequalized[i][0])) > 20;
        }));

    // Static sampling is neutral even when an authored scroll is nonzero.
    draw_batch.lighting.sky = draw_batch.lighting.ground = {.25f, .25f, .25f};
    const std::array<std::uint8_t, 8> scroll_pixels{255, 0, 0, 255, 0, 255, 0, 255};
    part.pbr->textures[0] = textures.make(2, scroll_pixels);
    part.uv_transform = {.25f, .5f, .5f, 1};
    parameters.uv_animation_scroll_x = 1.f;
    draw_batch.mtoon_elapsed_seconds = 0;
    expect_pixel(render(0), {137, 0, 0});
    draw_batch.mtoon_elapsed_seconds = 1;
    expect_pixel(render(0), {0, 137, 0});
    part.mtoon->textures[5] = {fixture.sprite_texture.idx};
    expect_pixel(render(0), {137, 0, 0});
    draw_batch.tone_mapping = ToneMapping::Reinhard;
    expect_pixel(render(0), {124, 0, 0});

    // Final per-slot expression values must reach the same shader bindings
    // as the imported material factors, without modifying the source slot.
    draw_batch.tone_mapping = ToneMapping::None;
    part.pbr->textures[0] = {};
    part.material_expression.emplace();
    part.material_expression->colors[static_cast<std::size_t>(ModelExpressionColor::Color)] =
        std::array<float, 4>{0, 1, 0, 1};
    part.material_expression
        ->colors[static_cast<std::size_t>(ModelExpressionColor::EmissionColor)] =
        std::array<float, 4>{.25f, 0, 0, 1};
    expect_pixel(render(0), {137, 137, 0});
    part.material_expression.reset();
    expect_pixel(render(0), {137, 137, 137});

    // Fill, emission, rim and hull above white reach one Stage curve in either pipeline, and
    // the skinned and morphed silhouette stays put.
    {
        auto& draw = draw_batch.commands.front();
        const auto saved = draw;
        const auto saved_lighting = draw_batch.lighting;
        part.uv_transform = {0, 0, 1, 1};
        part.pbr->emissive = {0, 0, 2};
        part.mtoon->textures = {};
        parameters.parametric_rim_color = {0, 2, 0};
        parameters.outline_mode = mode;
        parameters.outline_width = mode == ModelMToonOutlineMode::WorldCoordinates ? .25f : .08f;
        parameters.outline_color = {0, 0, 4};
        parameters.outline_lighting_mix = 0;
        parameters.transparent_with_z_write = true;
        draw_batch.lighting.sky = draw_batch.lighting.ground = {4, 4, 4};
        draw_batch.tone_mapping = ToneMapping::Reinhard;
        struct Tier {
            ModelAlphaMode mode;
            float alpha;
            float coverage;
        };
        for (const auto& tier :
             {Tier{ModelAlphaMode::Opaque, 1, 1}, Tier{ModelAlphaMode::Mask, .6f, 1},
              Tier{ModelAlphaMode::Mask, .4f, 0}, Tier{ModelAlphaMode::Blend, .5f, .5f}}) {
            CAPTURE(static_cast<int>(tier.mode), tier.alpha);
            part.alpha_mode = tier.mode;
            draw.color = {.5f, .5f, .5f, tier.alpha};
            draw.transparent = tier.mode == ModelAlphaMode::Blend;
            pass.effect.reset();
            const auto sdr = render(1);
            pass.effect.emplace();
            pass.effect->requested_pipeline = ColorPipeline::Hdr;
            pass.effect->scratch_format = RenderSurfaceFormat::Rgba16f;
            pass.effect->tone_mapping = ToneMapping::Reinhard;
            const auto hdr = render(1);
            // Linear (2, 4, 4) through Reinhard and sRGB.
            for (const auto& [channel, value] : {std::pair{0, 213.f}, {1, 231.f}, {2, 231.f}})
                CHECK(std::abs(center_pixel(hdr)[channel] - value * tier.coverage) <= 3);
            const auto hull = std::ranges::count_if(hdr, [&](const auto& pixel) {
                return pixel[0] <= 2 && pixel[1] <= 2 && pixel[2] > 100 &&
                       std::abs(pixel[2] - 231 * tier.coverage) <= 3;
            });
            CHECK((hull > 0) == (tier.coverage > 0));
            int difference = 0;
            for (std::size_t pixel = 0; pixel < sdr.size(); ++pixel)
                for (std::size_t channel = 0; channel < 4; ++channel)
                    difference = std::max(
                        difference, std::abs(int(sdr[pixel][channel]) - int(hdr[pixel][channel])));
            CHECK(difference <= 3);
        }
        pass.effect.reset();
        draw = saved;
        draw_batch.lighting = saved_lighting;
        draw_batch.tone_mapping = ToneMapping::None;
    }

    // Draw the translucent layers deliberately out of order. The green
    // Z-writing layer must occlude the farther ordinary red blend even though
    // the latter is in an earlier ordinary-blend queue. The two nearer
    // ordinary blends then compose in ascending queue order.
    const auto prototype = draw_batch.commands.front();
    const auto layer = [&](float depth, std::array<float, 3> emission, float alpha,
                           ModelAlphaMode alpha_mode, bool mtoon, bool z_write, int queue) {
        auto result = prototype;
        result.world = identity_matrix;
        result.world[14] = -depth;
        result.color = {1, 1, 1, alpha};
        result.transparent = alpha_mode == ModelAlphaMode::Blend;
        auto& buffers = *result.model;
        buffers.alpha_mode = alpha_mode;
        buffers.alpha_cutoff = .5f;
        buffers.skin.reset();
        buffers.skin_matrices.reset();
        buffers.morph_source.reset();
        buffers.morph_weights.clear();
        buffers.pbr = ModelPbrDraw{.emissive = emission};
        buffers.mtoon = std::nullopt;
        if (mtoon) {
            buffers.mtoon.emplace();
            buffers.mtoon->parameters.transparent_with_z_write = z_write;
            buffers.mtoon->parameters.render_queue_offset = queue;
        }
        return result;
    };
    draw_batch.lighting = {};
    draw_batch.tone_mapping = ToneMapping::None;
    draw_batch.commands = {layer(1.8f, {0, 0, 1}, .5f, ModelAlphaMode::Blend, false, false, 0),
                           layer(4.f, {1, 0, 0}, .5f, ModelAlphaMode::Blend, true, false, -9),
                           layer(3.f, {0, 1, 0}, .5f, ModelAlphaMode::Blend, true, true, 0),
                           layer(2.f, {1, 0, 0}, .5f, ModelAlphaMode::Blend, true, false, -9),
                           layer(5.f, {0, 0, 1}, 1.f, ModelAlphaMode::Opaque, true, false, 0),
                           layer(4.5f, {1, 0, 0}, .1f, ModelAlphaMode::Mask, true, false, 0)};
    expect_pixel(render(0), {64, 32, 160});
}
#endif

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

TEST_CASE("A screenshot capture leaves later frames visible under hidden ImGui", "[gpu][imgui]")
{
    using namespace noveltea;
    constexpr std::uint16_t size = 64;
    DebugCompositionFixture fixture;
    REQUIRE(fixture.platform.initialize(
        {.title = "Capture Clear Regression", .width = size, .height = size, .vsync = false}));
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
    fixture.color =
        bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    fixture.readback = bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8,
                                             BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    REQUIRE(bgfx::isValid(fixture.color));
    REQUIRE(bgfx::isValid(fixture.readback));
    fixture.framebuffer = bgfx::createFrameBuffer(1, &fixture.color, false);
    REQUIRE(bgfx::isValid(fixture.framebuffer));

    const auto draw_game = [&] {
        fixture.renderer.draw_fullscreen_color({0.0f, 1.0f, 0.0f, 1.0f});
    };
    REQUIRE(fixture.renderer.request_screenshot_capture(
        {.request_id = 1, .width = size, .height = size}));
    fixture.renderer.begin_frame();
    REQUIRE(fixture.renderer.screenshot_capture_frame_active());
    draw_game();
    fixture.renderer.finalize_screenshot_capture();
    fixture.renderer.end_frame();

    fixture.renderer.begin_frame();
    REQUIRE_FALSE(fixture.renderer.screenshot_capture_frame_active());
    // Only the targets change, so each view keeps the clear state the renderer gave it.
    for (std::uint16_t view = 0; view < bgfx::getCaps()->limits.maxViews; ++view)
        bgfx::setViewFrameBuffer(view, fixture.framebuffer);
    draw_game();
    fixture.debug_ui.begin_frame(fixture.platform.surface());
    (void)fixture.debug_ui.end_frame({}, {}, {}, 0);
    fixture.renderer.end_frame();

    bgfx::TextureRegion readback_region;
    readback_region.init(fixture.readback, 0, 0, size, size);
    bgfx::TextureRegion color_region;
    color_region.init(fixture.color, 0, 0, size, size);
    bgfx::blit(0, readback_region, color_region);
    fixture.pixels.resize(size * size);
    const auto ready_frame = bgfx::read(readback_region, fixture.pixels.data());
    bool ready = false;
    for (unsigned frame = 0; frame < 16 && !ready; ++frame)
        ready = bgfx::frame() >= ready_frame;
    REQUIRE(ready);
    CHECK(fixture.pixels[size * size / 2 + size / 2] ==
          std::array<std::uint8_t, 4>{0x00, 0xff, 0x00, 0xff});
}

namespace {
// Multiplies a finished Stage image by u_tint.
struct OutputTint {
    const noveltea::MaterialId id{"output-tint"};
    noveltea::ShaderMaterialProject materials;
    noveltea::assets::AssetLease<noveltea::assets::MaterialAsset> lease;

    void install(DebugCompositionFixture& fixture)
    {
        using namespace noveltea;
        const std::string variant = fixture.renderer.active_shader_variant();
        const auto binary = "system:/shaders/bgfx/" + variant + "/postprocess_tint";
        fixture.replay_program =
            bgfx_backend::BgfxShaderLoader(fixture.assets).load_resolved_program(binary);
        REQUIRE(bgfx::isValid(fixture.replay_program));
        const ShaderId shader_id("output-tint-shader");
        materials.shaders.push_back({
            .id = shader_id,
            .stages = {{.stage = noveltea::ShaderStage::Vertex,
                        .compiled = {ShaderCompiledBinaryRef::trusted_system(variant,
                                                                             binary + ".vs.bin")}},
                       {.stage = noveltea::ShaderStage::Fragment,
                        .compiled = {ShaderCompiledBinaryRef::trusted_system(variant,
                                                                             binary + ".fs.bin")}}},
            .uniforms = {{.name = "u_tint",
                          .type = ShaderUniformType::Color,
                          .default_value = ShaderColor{1, 1, 1, 1}}},
            .samplers = {{.name = "s_texColor"}},
            .roles = {ShaderRole::Postprocess},
        });
        materials.materials.push_back(
            {.id = id, .role = ShaderRole::Postprocess, .shader = shader_id});
        const auto resolved = resolve_material_shader_program(materials, id, variant);
        REQUIRE(resolved.program);
        const auto generation = fixture.assets.source_generation_on_owner();
        const assets::MaterialAssetRequest material_request{.id = id.string()};
        const assets::ShaderProgramAssetRequest program_request{.resolution = *resolved.program};
        auto material_pin = std::make_shared<ReplayAssetPins<assets::MaterialAsset>>();
        material_pin->value = {.definition = &materials.materials.front(), .id = id.string()};
        material_pin->key = assets::make_material_cache_key(material_request, generation);
        auto program_pin = std::make_shared<ReplayAssetPins<assets::ShaderProgramAsset>>();
        program_pin->value.handle = fixture.replay_program.idx;
        program_pin->key = assets::make_shader_program_cache_key(program_request, generation);
        fixture.assets.set_supplemental_leases_on_owner(assets::StructuredAssetLeaseSet(
            {{{material_request, material_pin->key}, material_pin->lease(material_pin)},
             {{program_request, program_pin->key}, program_pin->lease(program_pin)}}));
        lease = material_pin->lease(material_pin);
        fixture.renderer.set_shader_material_project(&materials);
    }
};

} // namespace

TEST_CASE("Render surface executor schedules mixed intervals and retains complete images",
          "[gpu][render][render-surface]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    constexpr std::uint16_t size = 32;
    DebugCompositionFixture fixture;
    REQUIRE(fixture.platform.initialize(
        {.title = "Stage intervals", .width = size, .height = size, .vsync = false}));
    fixture.assets.mount_directory("system",
                                   std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system");
    const auto handles = fixture.platform.native_window_handles();
    const auto presentation = make_presentation_metrics(fixture.platform.surface(),
                                                        {.reference = {.size = {size, size}}});
    REQUIRE(presentation);
    auto& renderer = fixture.renderer;
    REQUIRE(renderer.initialize({.native_display = handles.display,
                                 .native_window = handles.window,
                                 .native_window_type = handles.type,
                                 .presentation = presentation.value(),
                                 .vsync = false,
                                 .assets = &fixture.assets}));
    fixture.color =
        bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    fixture.readback = bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8,
                                             BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    fixture.framebuffer = bgfx::createFrameBuffer(1, &fixture.color, false);
    REQUIRE(bgfx::isValid(fixture.framebuffer));
    REQUIRE(bgfx::isValid(fixture.readback));

    const Rect viewport{0, 0, size, size};
    const Color green{0, 1, 0, 1};
    const Color red{1, 0, 0, 1};
    const auto colored = [&](Color color, std::optional<StageSurfaceEffect> effect = {},
                             Rect area = Rect{0, 0, 32, 32}) {
        QuadBatch batch;
        batch.draw_colored_quad(area, color);
        auto target = renderer.allocate_stage_surface(area);
        REQUIRE(target);
        return StageSurfacePass{std::move(target).value(), area, std::move(batch), effect};
    };
    const auto many = [&](int count, std::uint16_t filter_views) {
        std::vector<StageSurfacePass> passes;
        for (int i = 0; i < count; ++i)
            passes.push_back(colored(green, StageSurfaceEffect{filter_views, {}}));
        return passes;
    };
    const auto begin = [&] {
        renderer.begin_frame();
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, fixture.framebuffer);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
    };
    const auto finish = [&](const RenderSurfaceLease& surface) {
        QuadBatch composite;
        composite.draw({.rect = viewport, .surface_source = surface->surface});
        renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        renderer.end_frame();
        bgfx::TextureRegion to;
        to.init(fixture.readback, 0, 0, size, size);
        bgfx::TextureRegion from;
        from.init(fixture.color, 0, 0, size, size);
        bgfx::blit(0, to, from);
        fixture.pixels.assign(size * size, {});
        const auto ready = bgfx::read(to, fixture.pixels.data());
        for (int i = 0; i < 16 && bgfx::frame() < ready; ++i) {}
        return fixture.pixels[size * size / 2 + size / 2];
    };
    using Pixel = std::array<std::uint8_t, 4>;
    const auto code = [](const auto& result) {
        return result ? std::string{} : result.error().front().code;
    };

    SECTION("Canvas and World monitors sample one cropped top-left image")
    {
        // Red top-left and blue bottom-right quarters on a transparent field.
        auto producer = colored(green, StageSurfaceEffect{});
        QuadBatch image;
        image.draw_colored_quad({0, 0, 16, 16}, red);
        image.draw_colored_quad({16, 16, 16, 16}, {0, 0, 1, 1});
        producer.content = std::move(image);
        const auto source = producer.target->surface;
        const bool world = GENERATE(false, true);
        const bool flip_x = GENERATE(false, true);
        const bool flip_y = GENERATE(false, true);
        const bool graded = GENERATE(false, true);
        CAPTURE(world, flip_x, flip_y, graded);
        // Red becomes green and blue becomes red; the black backing stays black.
        const auto grade = graded ? std::optional{core::ColorMatrix{0, 0, 1, 0, 0, 1, 0, 0, 0, 0,
                                                                    0, 1, 0, 0, 0, 0, 0, 0, 1, 0}}
                                  : std::nullopt;
        // Crop to the left three quarters, optionally mirrored.
        const auto uv = core::reflect_surface_uv(
            {core::RenderSurfaceId::create("feed").value(), flip_x, flip_y}, {0, 0, 0.75f, 1});
        auto target = renderer.allocate_stage_surface(viewport, world);
        REQUIRE(target);
        StageSurfacePass consumer{target.value(), viewport, QuadBatch{}};
        if (world) {
            const auto camera = core::camera_matrices(core::Orthographic3D{2, 0.1, 10},
                                                      core::identity_matrix, viewport);
            REQUIRE(camera);
            WorldMeshBatch batch{*camera, {}};
            auto plane = core::identity_matrix;
            plane[14] = -4;
            WorldMeshCommand monitor{.shape = Rect{-1, -1, 2, 2},
                                     .world = plane,
                                     .uv = uv,
                                     .color = {1, 1, 1, 1},
                                     .surface_source = source};
            monitor.primitive_mesh = true;
            monitor.color_matrix = grade;
            // Its shadow is drawn before the image exists.
            monitor.shadows.cast = true;
            core::Light sun;
            sun.kind = core::LightKind::Directional;
            sun.cast_shadows = true;
            sun.shadow_resolution = 64;
            sun.shadow_extent = 8;
            batch.lighting.direct.push_back(
                {core::StageOccurrenceId::from_number(1), sun, {1, 1, 1}, {}, {0, 0, -1}});
            batch.commands.push_back(monitor);
            // Farther geometry drawn later must stay behind the monitor.
            plane[14] = -6;
            batch.commands.push_back({.shape = Rect{-1, -1, 2, 2},
                                      .world = plane,
                                      .color = {0, 1, 0, 1},
                                      .surface_source = std::nullopt});
            consumer.content = std::move(batch);
        } else {
            QuadBatch batch;
            batch.draw(
                {.rect = viewport, .uv = uv, .surface_source = source, .color_matrix = grade});
            consumer.content = std::move(batch);
        }
        const std::vector<StageSurfacePass> passes{producer, consumer};
        begin();
        const auto before = renderer.spatial_render_counters().passes;
        REQUIRE(renderer.draw_stage_surface_passes(passes));
        CHECK(renderer.spatial_render_counters().passes - before == (world ? 3 : 2));
        (void)finish(consumer.target);
        // Raw readback starts at the backend's own first row.
        const bool bottom_left = bgfx::getCaps()->originBottomLeft;
        for (const int y : {4, 28})
            for (const int x : {8, 28}) {
                CAPTURE(x, y);
                const float across = (x + .5f) / size, down = (y + .5f) / size;
                const float u = .75f * (flip_x ? 1 - across : across);
                const float v = flip_y ? 1 - down : down;
                const Pixel expected =
                    u < .5f && v < .5f   ? (graded ? Pixel{0, 255, 0, 255} : Pixel{255, 0, 0, 255})
                    : u > .5f && v > .5f ? (graded ? Pixel{255, 0, 0, 255} : Pixel{0, 0, 255, 255})
                                         : Pixel{0, 0, 0, 255};
                CHECK(fixture.pixels[(bottom_left ? size - 1 - y : y) * size + x] == expected);
            }
    }

    SECTION(
        "output postprocess uses ordered private images and retains a complete output on failure")
    {
        OutputTint output_tint;
        output_tint.install(fixture);
        const auto& tint = output_tint.id;
        const auto pass = [&](float red, float green) {
            QuadCommand command;
            command.material = tint;
            command.material_uniform_overrides = {{"u_tint", ShaderColor{red, green, 1, 1}}};
            return command;
        };
        // Exact byte factors avoid GPU UNORM half-integer rounding differences while
        // clamping >1 between RGBA8 passes still makes pass order observable (102 vs 204).
        const Color source{1, 1, 0, 1};
        auto filtered = colored(source, StageSurfaceEffect{});
        filtered.effect->postprocess = {pass(2.f, 1.f / 3), pass(.4f, .2f)};
        filtered.effect->reserve_postprocess(filtered.target->extent);
        auto sibling = colored(source);
        for (const bool reversed : {false, true}) {
            if (reversed)
                std::ranges::reverse(filtered.effect->postprocess);
            begin();
            const std::array outputs{filtered, sibling};
            REQUIRE(renderer.draw_stage_surface_passes(outputs));
            CHECK(finish(filtered.target) ==
                  Pixel{static_cast<uint8_t>(reversed ? 204 : 102), 17, 0, 255});
        }
        begin();
        REQUIRE(renderer.draw_stage_surface_passes(std::span{&sibling, 1}));
        CHECK(finish(sibling.target) == Pixel{255, 255, 0, 255});
        filtered.effect->postprocess.back().material = MaterialId("unavailable");
        begin();
        REQUIRE(renderer.draw_stage_surface_passes(std::span{&filtered, 1}));
        CHECK(renderer.retained_stage_sample());
        CHECK(finish(filtered.target) == Pixel{204, 17, 0, 255});
        // Bloom resolves before the chain. Gray 0.5 is linear 0.214, doubled by its own glow.
        QuadBatch gray;
        gray.draw({.rect = filtered.viewport, .color = {.5f, .5f, .5f, 1}});
        StageSurfacePass glowing{filtered.target, filtered.viewport, gray, StageSurfaceEffect{}};
        glowing.effect->requested_pipeline = core::ColorPipeline::Hdr;
        glowing.effect->scratch_format = RenderSurfaceFormat::Rgba16f;
        glowing.effect->bloom =
            core::StageBloom{.threshold = 0, .soft_knee = 0, .intensity = 1, .scatter = 0};
        glowing.effect->postprocess = {pass(1, .5f), pass(1, .5f)};
        glowing.effect->reserve_postprocess(glowing.target->extent);
        begin();
        REQUIRE(renderer.draw_stage_surface_passes(std::span{&glowing, 1}));
        CHECK_FALSE(renderer.retained_stage_sample());
        const auto bloomed = finish(glowing.target);
        CHECK(std::abs(int{bloomed[0]} - 175) <= 2);
        CHECK(std::abs(int{bloomed[1]} - 44) <= 2);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        // Inspection without the chain keeps the bloom and curve, and the public image its tints.
        core::editor::StageOutputInspectionTarget target{
            0, core::editor::StageOutputInspectionMode::NoPostprocess};
        RenderSurfaceLease inspected;
        for (const bool show_private : {true, false}) {
            begin();
            REQUIRE(renderer.draw_stage_surface_passes(std::span{&glowing, 1}));
            auto plain = glowing;
            editor_inspection::set_inspected_image(plain, target);
            REQUIRE(renderer.draw_stage_output_inspection(plain, inspected));
            CHECK_FALSE(renderer.retained_stage_sample());
            CHECK(renderer.stage_output_color_pipeline_diagnostics().size() == 1);
            const auto shown = finish(show_private ? inspected : glowing.target);
            CHECK(std::abs(int{shown[0]} - 175) <= 2);
            CHECK(std::abs(int{shown[1]} - (show_private ? 175 : 44)) <= 2);
        }
#endif
        renderer.set_shader_material_project(nullptr);
    }

    SECTION("named output surfaces are refused before they exceed the effect budget")
    {
        // 4096 x 4096 color + depth is 128 MiB, so six of them fill the 768 MiB ceiling.
        std::vector<RenderSurfaceLease> held;
        for (int i = 0; i < 6; ++i) {
            auto lease =
                renderer.allocate_stage_output_surface(core::StageSurfaceExtent{4096, 4096}, true);
            REQUIRE(lease);
            held.push_back(std::move(lease).value());
        }
        const core::StageSurfaceExtent one{1, 1};
        const auto refused = renderer.allocate_stage_output_surface(one, false);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().front().code == "stage.effect_memory_capacity");
        CHECK(refused.error().front().message.find("demand") != std::string::npos);
        CHECK(refused.error().front().message.find("limit") != std::string::npos);
        CHECK(refused.error().front().message.find("contributors") != std::string::npos);
        held.pop_back();
        CHECK(renderer.allocate_stage_output_surface(one, false));
        CHECK(code(renderer.allocate_stage_output_surface(core::StageSurfaceScale{3}, false)) ==
              "stage.surface_size_invalid");
    }

    SECTION("nested consumers follow a longer producer and repeats add no work")
    {
        std::vector<StageSurfacePass> passes{colored(green)};
        for (const std::uint16_t filter_views : {2, 0}) {
            auto pass = colored(red);
            QuadBatch batch;
            batch.draw({.rect = viewport, .surface_source = passes.back().target->surface});
            pass.content = std::move(batch);
            if (filter_views)
                pass.effect = StageSurfaceEffect{filter_views, {}};
            passes.push_back(std::move(pass));
        }
        REQUIRE(renderer.validate_stage_surface_passes(passes));
        begin();
        const auto before = renderer.spatial_render_counters().passes;
        REQUIRE(renderer.draw_stage_surface_passes(passes, {}, true));
        const auto once = renderer.spatial_render_counters();
        CHECK(once.passes - before == 3);
        REQUIRE(renderer.draw_stage_surface_passes(passes));
        CHECK_FALSE(renderer.retained_stage_sample());
        const auto twice = renderer.spatial_render_counters();
        CHECK(twice.passes == once.passes);
        CHECK(twice.color_target_allocations == once.color_target_allocations);
        CHECK(finish(passes.back().target) == Pixel{0, 255, 0, 255});
    }

    SECTION("producer, view, intermediate and transition budgets fail independently")
    {
        CHECK(code(renderer.validate_stage_surface_passes(many(24, 0))).empty());
        CHECK(code(renderer.validate_stage_surface_passes(many(25, 0))) ==
              "stage.surface_pass_capacity");
        // 16 producers * (2 + 4) = 96 views exact; one more filter view (97) fails.
        auto exact_views = many(16, 4);
        CHECK(code(renderer.validate_stage_surface_passes(exact_views)).empty());
        exact_views.back().effect->filter_views = 5;
        CHECK(code(renderer.validate_stage_surface_passes(exact_views)) ==
              "stage.surface_view_capacity");
        // Two endpoints each with 14 + 14 + 4 * 5 = 96 views exact; 97 fails.
        for (const std::uint16_t extra_view : {0, 1}) {
            std::vector<StageSurfacePass> endpoints;
            for (int endpoint = 0; endpoint < 2; ++endpoint) {
                endpoints.push_back(colored(green, StageSurfaceEffect{12, {}}));
                endpoints.push_back(colored(green, StageSurfaceEffect{12, {}}));
                for (auto& blur : many(4, 3))
                    endpoints.push_back(std::move(blur));
            }
            endpoints.back().effect->filter_views += extra_view;
            CHECK(code(renderer.validate_stage_surface_passes(endpoints)) ==
                  (extra_view == 0 ? "" : "stage.surface_view_capacity"));
        }
        // Up to six private intermediates per producer are admitted; seven are rejected.
        auto six = colored(green, StageSurfaceEffect{});
        six.effect->intermediates.assign(6, {16, 16});
        CHECK(code(renderer.validate_stage_surface_passes(std::span{&six, 1})).empty());
        six.effect->intermediates.push_back({16, 16});
        CHECK(code(renderer.validate_stage_surface_passes(std::span{&six, 1})) ==
              "stage.scratch_capacity");
    }

    SECTION("retained samples cost no views and survive an exhausted live frame")
    {
        // 12 producers * (2 + 6) = 96 views exact.
        auto source = many(12, 6);
        begin();
        REQUIRE(renderer.draw_stage_surface_passes(source));
        CHECK(finish(source.back().target) == Pixel{0, 255, 0, 255});

        auto transition = source;
        for (auto& pass : many(12, 6))
            transition.push_back(std::move(pass));
        // Drawing both endpoints needs 192 views. Admission draws only the new one (96 views).
        CHECK(code(renderer.validate_stage_surface_passes(transition)) ==
              "stage.surface_view_capacity");
        begin();
        const auto before = renderer.spatial_render_counters().passes;
        REQUIRE(renderer.draw_stage_surface_passes(transition, {}, true));
        CHECK(renderer.spatial_render_counters().passes - before == 12);
        CHECK(code(renderer.draw_stage_surface_passes(many(1, 0), {}, true)) ==
              "stage.surface_view_capacity");
        QuadBatch changed;
        changed.draw_colored_quad(viewport, red);
        source.back().content = std::move(changed);
        REQUIRE(renderer.draw_stage_surface_passes(source));
        CHECK(renderer.retained_stage_sample());
        CHECK(finish(source.back().target) == Pixel{0, 255, 0, 255});
    }

    SECTION("a late submission failure promotes nothing")
    {
        std::vector<StageSurfacePass> passes{colored(green, StageSurfaceEffect{2, {}}),
                                             colored(green)};
        begin();
        REQUIRE(renderer.draw_stage_surface_passes(passes));
        CHECK(finish(passes.front().target) == Pixel{0, 255, 0, 255});
        QuadBatch changed;
        changed.draw_colored_quad(viewport, red);
        passes.front().content = std::move(changed);
        // A Material panel without a source fails only when it is submitted.
        QuadBatch incomplete;
        incomplete.draw_colored_quad(viewport, red);
        passes.back().content = LayoutSurfaceMaterialBatch{incomplete};
        begin();
        REQUIRE(renderer.draw_stage_surface_passes(passes));
        CHECK(renderer.retained_stage_sample());
        CHECK(finish(passes.front().target) == Pixel{0, 255, 0, 255});

        auto candidate = passes;
        for (auto& pass : candidate)
            pass.target = colored(green).target;
        begin();
        CHECK(code(renderer.draw_stage_surface_passes(candidate, {}, true)) ==
              "stage.layout_surface_material_invalid");
        CHECK(code(renderer.draw_stage_surface_passes(candidate)) ==
              "stage.surface_submission_failed");
        REQUIRE(renderer.draw_stage_surface_passes(passes));
        CHECK(finish(passes.front().target) == Pixel{0, 255, 0, 255});
    }

    SECTION("only opt-in surfaces use the effect working set")
    {
        // Each RGBA8 output and its scratch take 64 MiB together; 12 fill the 768 MiB ceiling.
        const Rect large{0, 0, 4096, 2048};
        std::vector<StageSurfacePass> passes;
        for (int i = 0; i < 12; ++i)
            passes.push_back(colored(green, StageSurfaceEffect{}, large));
        CHECK(code(renderer.validate_stage_surface_passes(passes)).empty());
        passes.push_back(colored(green, std::nullopt, large));
        CHECK(code(renderer.validate_stage_surface_passes(passes)).empty());
        passes.front().effect->intermediates.push_back({1, 1});
        CHECK(code(renderer.validate_stage_surface_passes(passes)) ==
              "stage.effect_memory_capacity");
    }
}

namespace {
using Rgba = std::array<double, 4>;

// Premultiplied source over premultiplied destination, written from the published factor table.
Rgba expected_blend(noveltea::core::StageBlendMode mode, const Rgba& source, const Rgba& target)
{
    using Mode = noveltea::core::StageBlendMode;
    Rgba result{};
    for (std::size_t i = 0; i < 3; ++i) {
        const double s = source[i], d = target[i];
        result[i] = mode == Mode::normal   ? s + d * (1 - source[3])
                    : mode == Mode::add    ? s + d
                    : mode == Mode::screen ? s + d * (1 - s)
                                           : s * d + d * (1 - source[3]);
    }
    result[3] = mode == Mode::add        ? source[3] + target[3]
                : mode == Mode::multiply ? target[3]
                                         : source[3] + target[3] * (1 - source[3]);
    for (auto& channel : result)
        channel = std::min(channel, 1.0);
    return result;
}

constexpr std::uint16_t blend_size = 128;
constexpr std::array blend_test_modes{
    noveltea::core::StageBlendMode::normal, noveltea::core::StageBlendMode::add,
    noveltea::core::StageBlendMode::screen, noveltea::core::StageBlendMode::multiply};
constexpr std::array blend_test_alphas{0.0, 0.5, 1.0};

void initialize_blend_fixture(DebugCompositionFixture& fixture)
{
    using namespace noveltea;
    constexpr auto size = blend_size;
    REQUIRE(fixture.platform.initialize(
        {.title = "Blend Modes", .width = size, .height = size, .vsync = false}));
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
    fixture.framebuffer = bgfx::createFrameBuffer(1, &fixture.color, false);
    REQUIRE(bgfx::isValid(fixture.framebuffer));
    REQUIRE(bgfx::isValid(fixture.readback));
}

void begin_blend_frame(DebugCompositionFixture& fixture)
{
    fixture.renderer.begin_frame();
    bgfx::setViewFrameBuffer(noveltea::bgfx_backend::ViewWorldTargetContent, fixture.framebuffer);
    bgfx::setViewClear(noveltea::bgfx_backend::ViewWorldTargetContent, BGFX_CLEAR_COLOR,
                       0x00000000);
}

void read_blend_pixels(DebugCompositionFixture& fixture)
{
    fixture.renderer.end_frame();
    bgfx::TextureRegion to, from;
    to.init(fixture.readback, 0, 0, blend_size, blend_size);
    from.init(fixture.color, 0, 0, blend_size, blend_size);
    bgfx::blit(0, to, from);
    fixture.pixels.resize(blend_size * blend_size);
    const auto ready = bgfx::read(to, fixture.pixels.data());
    for (unsigned i = 0; i < 16 && fixture.renderer.last_submitted_bgfx_frame() < ready; ++i)
        fixture.renderer.end_frame();
    REQUIRE(fixture.renderer.last_submitted_bgfx_frame() >= ready);
}

Rgba blend_cell(const DebugCompositionFixture& fixture, std::size_t column, std::size_t row,
                std::size_t columns)
{
    const auto x = (2 * column + 1) * blend_size / (2 * columns);
    const auto y = (2 * row + 1) * blend_size / (2 * blend_test_alphas.size());
    const auto line = bgfx::getCaps()->originBottomLeft ? blend_size - 1 - y : y;
    const auto& pixel = fixture.pixels[line * blend_size + x];
    return {pixel[0] / 255.0, pixel[1] / 255.0, pixel[2] / 255.0, pixel[3] / 255.0};
}

void check_blend(const Rgba& actual, const Rgba& expected)
{
    for (std::size_t i = 0; i < 4; ++i) {
        CAPTURE(i, actual[i], expected[i]);
        CHECK(std::abs(actual[i] - expected[i]) <= 3.0 / 255.0);
        CHECK(actual[i] <= actual[3] + 1.0 / 255.0);
    }
}
} // namespace

TEST_CASE("Canvas Stage outputs combine every Blend Mode over partial coverage",
          "[gpu][spatial][blend-mode]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    struct ColorResources final : SpriteResourceResolver {
        Result<PreparedSpriteVisual, Diagnostics>
        resolve(std::optional<AssetId>, std::optional<core::MaterialId>, std::string_view) override
        {
            return Result<PreparedSpriteVisual, Diagnostics>::success({});
        }
    } resources;
    bool isolated = false, grouped_sources = false, second_composite = false;
    SECTION("adjacent direct draws") {}
    SECTION("inside a flattened group") { isolated = true; }
    SECTION("flattened sources nested in a flattened group") { isolated = grouped_sources = true; }
    SECTION("group composited again over opaque artwork") { isolated = second_composite = true; }

    constexpr auto size = blend_size;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);

    const auto node = [](std::string id) {
        return StageNode{.id = StageNodeId::create(id).value()};
    };
    const auto visual = [](Rect bounds, Color color) {
        return core::Visual{
            .source = std::nullopt, .material = std::nullopt, .color = color, .bounds = bounds};
    };
    const float width = size / float(blend_test_modes.size());
    const float height = size / float(blend_test_alphas.size());
    std::vector<StageNode> artwork;
    for (std::size_t row = 1; row < blend_test_alphas.size(); ++row) {
        auto backdrop = node("backdrop-" + std::to_string(row));
        backdrop.attachments.emplace_back(
            visual({0, row * height, size, height},
                   {0.8f, 0.4f, 0.2f, static_cast<float>(blend_test_alphas[row])}));
        artwork.push_back(std::move(backdrop));
    }
    for (std::size_t row = 0; row < blend_test_alphas.size(); ++row)
        for (std::size_t column = 0; column < blend_test_modes.size(); ++column) {
            const auto name = std::to_string(row) + "-" + std::to_string(column);
            auto source = node("source-" + name);
            source.attachments.emplace_back(Compositing{blend_test_modes[column]});
            const auto drawable =
                visual({column * width, row * height, width, height}, {0.5f, 1, 0.25f, 0.5f});
            if (grouped_sources) {
                source.flatten = true;
                auto child = node("child-" + name);
                child.attachments.emplace_back(drawable);
                source.children.push_back(std::move(child));
            } else {
                source.attachments.emplace_back(drawable);
            }
            artwork.push_back(std::move(source));
        }
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Canvas2D{{size, size}, 1, 100}});
    std::vector<StageNode> nodes{camera};
    if (second_composite) {
        auto underlay = node("underlay");
        underlay.attachments.emplace_back(visual({0, 0, size, size}, {0, 0, 1, 1}));
        nodes.push_back(std::move(underlay));
    }
    if (isolated) {
        auto group = node("group");
        group.flatten = true;
        group.children = std::move(artwork);
        nodes.push_back(std::move(group));
    } else {
        std::ranges::move(artwork, std::back_inserter(nodes));
    }
    const Stage stage{StageId::create("blend").value(),
                      StageSpace::Canvas2D,
                      std::move(nodes),
                      {{{{}, {camera.id}}, ViewportOutput{}}}};
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage.id, stage);
    const PresentationOwner owner =
        ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(
        definitions, {{{owner, StageMountSlotId::create("blend").value()}, stage.id}}));
    StagePresentationBackend backend(resources, [&](Rect viewport) {
        return fixture.renderer.allocate_stage_surface(viewport);
    });
    const auto allocations = fixture.renderer.spatial_render_counters().color_target_allocations;
    REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              PresentationSnapshotRevision::from_number(1), {size, size},
                              [&](const RealizedStageFrame& frame) {
                                  DirectCanvasDemand demand;
                                  demand.add_frame(frame);
                                  return fixture.renderer.admit_direct_canvas(demand.batches,
                                                                              demand.quads);
                              }));
    // Only authored groups own a surface; a Blend Mode never adds one.
    CHECK(fixture.renderer.spatial_render_counters().color_target_allocations - allocations ==
          (isolated ? 1u : 0u) + (grouped_sources ? 12u : 0u));

    begin_blend_frame(fixture);
    const auto& output = backend.frame()->outputs.front();
    if (direct_canvas_output(output)) {
        CHECK_FALSE(isolated);
        const QuadBatch* batches[] = {&output.batch};
        auto prepared = fixture.renderer.prepare_direct_canvas(batches);
        REQUIRE(prepared);
        fixture.renderer.draw_direct_canvas(*prepared.value().front(), output.geometry.viewport,
                                            WorldCompositionPass::Ordinary);
    } else {
        auto composed = compose_canvas_groups(output);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(composed.passes));
        fixture.renderer.draw_stage_canvas(composed.batch, output.geometry.viewport,
                                           WorldCompositionPass::Ordinary);
    }
    read_blend_pixels(fixture);

    const Rgba source{0.25, 0.5, 0.125, 0.5};
    for (std::size_t row = 0; row < blend_test_alphas.size(); ++row)
        for (std::size_t column = 0; column < blend_test_modes.size(); ++column) {
            CAPTURE(row, column);
            const double alpha = blend_test_alphas[row];
            const Rgba target{0.8 * alpha, 0.4 * alpha, 0.2 * alpha, alpha};
            auto expected = expected_blend(blend_test_modes[column], source, target);
            if (second_composite)
                expected = expected_blend(StageBlendMode::normal, expected, {0, 0, 1, 1});
            check_blend(blend_cell(fixture, column, row, blend_test_modes.size()), expected);
        }
}

namespace {
struct ColorResources final : noveltea::SpriteResourceResolver {
    std::optional<noveltea::core::MaterialId> material;
    noveltea::Texture image{};
    noveltea::Texture weights{};
    noveltea::core::Result<noveltea::PreparedSpriteVisual, noveltea::core::Diagnostics>
    resolve(std::optional<noveltea::core::AssetId> asset,
            std::optional<noveltea::core::MaterialId> requested, std::string_view) override
    {
        noveltea::PreparedSpriteVisual prepared;
        if (requested)
            prepared.material = noveltea::MaterialId(requested->text());
        if (asset && image.valid())
            prepared.texture = noveltea::assets::TextureAsset{
                .handle = asset->text() == "weights" ? weights.handle : image.handle};
        return noveltea::core::Result<noveltea::PreparedSpriteVisual,
                                      noveltea::core::Diagnostics>::success(std::move(prepared));
    }
};

using CanvasNode = noveltea::core::StageNode;

CanvasNode canvas_node(std::string id)
{
    return {.id = noveltea::core::StageNodeId::create(id).value()};
}

CanvasNode canvas_artwork(std::string id, noveltea::Rect bounds, noveltea::Color color)
{
    auto result = canvas_node(std::move(id));
    result.attachments.emplace_back(noveltea::core::Visual{
        .source = std::nullopt, .material = std::nullopt, .color = color, .bounds = bounds});
    return result;
}

noveltea::core::SpatialDefinitions canvas_definitions(std::vector<CanvasNode> nodes,
                                                      noveltea::core::Transform view = {})
{
    using namespace noveltea::core;
    auto camera = canvas_node("camera");
    camera.transform = view;
    camera.attachments.emplace_back(Camera{Canvas2D{{blend_size, blend_size}, 1, 100}});
    const auto camera_id = camera.id;
    nodes.insert(nodes.begin(), std::move(camera));
    const auto id = StageId::create("canvas").value();
    SpatialDefinitions result;
    result.stages.emplace(
        id,
        Stage{id, StageSpace::Canvas2D, std::move(nodes), {{{{}, {camera_id}}, ViewportOutput{}}}});
    return result;
}

// Realizes one Canvas Stage and leaves its composited pixels in the fixture.
struct CanvasRender {
    DebugCompositionFixture& fixture;
    ColorResources resources = {};
    std::uint64_t surfaces = 0;
    std::vector<noveltea::QuadCommand> composites = {};
    // Runs on the composed output before it is drawn.
    std::function<void(noveltea::CanvasOutputComposition&)> inspect = {};
    // Renders a linear HDR output resolved with this curve.
    std::optional<noveltea::core::ToneMapping> hdr = {};

    void operator()(std::vector<CanvasNode> nodes, noveltea::core::Transform view = {})
    {
        using namespace noveltea;
        using namespace noveltea::core;
        auto definitions = canvas_definitions(std::move(nodes), view);
        if (hdr) {
            auto& stage = definitions.stages.begin()->second;
            stage.tone_mapping = *hdr;
            stage.outputs.front().color_pipeline = ColorPipeline::Hdr;
        }
        const PresentationOwner owner =
            ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
        StageOccurrences occurrences;
        REQUIRE(
            occurrences.recompose(definitions, {{{owner, StageMountSlotId::create("main").value()},
                                                 definitions.stages.begin()->first}}));
        StagePresentationBackend backend(
            resources,
            [&](Rect viewport) { return fixture.renderer.allocate_stage_surface(viewport); }, {},
            {},
            [&](Rect area, const StageSurfaceSize* size) {
                return fixture.renderer.allocate_stage_group_surface(area, size);
            });
        const auto before = fixture.renderer.spatial_render_counters().color_target_allocations;
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                  PresentationSnapshotRevision::from_number(1),
                                  {blend_size, blend_size}, [&](const RealizedStageFrame& frame) {
                                      DirectCanvasDemand demand;
                                      demand.add_frame(frame);
                                      return fixture.renderer.admit_direct_canvas(demand.batches,
                                                                                  demand.quads);
                                  }));
        surfaces = fixture.renderer.spatial_render_counters().color_target_allocations - before;
        begin_blend_frame(fixture);
        const auto& output = backend.frame()->outputs.front();
        composites.clear();
        if (direct_canvas_output(output)) {
            const QuadBatch* batches[] = {&output.batch};
            auto prepared = fixture.renderer.prepare_direct_canvas(batches);
            REQUIRE(prepared);
            fixture.renderer.draw_direct_canvas(*prepared.value().front(), output.geometry.viewport,
                                                WorldCompositionPass::Ordinary);
        } else {
            auto composed = compose_canvas_groups(output);
            if (inspect)
                inspect(composed);
            composites.assign(composed.batch.commands().begin(), composed.batch.commands().end());
            REQUIRE(fixture.renderer.draw_stage_surface_passes(composed.passes));
            fixture.renderer.draw_stage_canvas(composed.batch, output.geometry.viewport,
                                               WorldCompositionPass::Ordinary);
        }
        read_blend_pixels(fixture);
    }
};

Rgba canvas_pixel(const DebugCompositionFixture& fixture, int x, int y)
{
    const auto line = bgfx::getCaps()->originBottomLeft ? blend_size - 1 - y : y;
    const auto& pixel = fixture.pixels[line * blend_size + x];
    return {pixel[0] / 255.0, pixel[1] / 255.0, pixel[2] / 255.0, pixel[3] / 255.0};
}

void check_pixel(const DebugCompositionFixture& fixture, int x, int y, const Rgba& expected)
{
    CAPTURE(x, y);
    check_blend(canvas_pixel(fixture, x, y), expected);
}

// Straight RGBA in, premultiplied RGBA out, written from the published processing order.
Rgba expected_grade(const noveltea::core::ColorMatrix& matrix, const Rgba& straight,
                    double opacity = 1)
{
    if (straight[3] <= 0.000001)
        return {};
    Rgba result{};
    for (std::size_t row = 0; row < 4; ++row) {
        result[row] = matrix[row * 5 + 4];
        for (std::size_t column = 0; column < 4; ++column)
            result[row] += matrix[row * 5 + column] * straight[column];
        result[row] = std::clamp(result[row], 0.0, 1.0);
    }
    for (std::size_t i = 0; i < 3; ++i)
        result[i] *= result[3] * opacity;
    result[3] *= opacity;
    return result;
}

const std::array<noveltea::core::ColorMatrix, 4> grade_matrices{{
    // Channel mix with offsets that leave the unit range on both sides.
    {.2f, .7f, .1f, 0, .1f, -1, .5f, 0, .5f, 0, 0, 0, 2, 0, .3f, 0, 0, 0, 1, 0},
    // Raises alpha, which must not reveal color where nothing was drawn.
    {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1},
    // Alpha from a color channel.
    {0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, .5f, 0},
    // Inversion.
    {-1, 0, 0, 0, 1, 0, -1, 0, 0, 1, 0, 0, -1, 0, 1, 0, 0, 0, 1, 0},
}};
constexpr noveltea::Color empty_color{0, 0, 0, 0};
} // namespace

namespace {
// Lends the renderer a blended Engine3D Material whose base color has half alpha.
void bind_blend_pbr(DebugCompositionFixture& fixture, noveltea::ShaderMaterialProject& materials,
                    const std::string& preset = "pbr",
                    noveltea::MaterialAlphaMode alpha_mode = noveltea::MaterialAlphaMode::Blend,
                    bgfx::TextureHandle base_color = BGFX_INVALID_HANDLE,
                    bgfx::TextureHandle normal_map = BGFX_INVALID_HANDLE)
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    const noveltea::MaterialId material_id("blend-pbr");
    const std::string variant = fixture.renderer.active_shader_variant();
    const auto base = "system:/shaders/bgfx/" + variant + "/engine_3d_" + preset;
    fixture.replay_program = BgfxShaderLoader(fixture.assets).load_resolved_program(base);
    REQUIRE(bgfx::isValid(fixture.replay_program));
    ShaderDefinition shader;
    shader.id = ShaderId("blend-pbr");
    shader.roles = {ShaderRole::Engine3D};
    ShaderStageDefinition vertex, fragment;
    vertex.stage = noveltea::ShaderStage::Vertex;
    vertex.source.path = "engine:/world/vs_engine_3d.sc";
    vertex.compiled = {ShaderCompiledBinaryRef::trusted_system(variant, base + ".vs.bin")};
    fragment.stage = noveltea::ShaderStage::Fragment;
    fragment.compiled = {ShaderCompiledBinaryRef::trusted_system(variant, base + ".fs.bin")};
    shader.stages = {std::move(vertex), std::move(fragment)};
    shader.uniforms = {{.name = "u_baseColorFactor",
                        .type = ShaderUniformType::Vec4,
                        .default_value = std::array<float, 4>{1, 1, 1, .5f}},
                       {.name = "u_pbrParams",
                        .type = ShaderUniformType::Vec4,
                        .default_value = std::array<float, 4>{0, 1, 0, 1}},
                       {.name = "u_emissiveFactor",
                        .type = ShaderUniformType::Vec4,
                        .default_value = std::array<float, 4>{.2f, .6f, .05f, 1}}};
    shader.samplers = {
        {.name = "s_baseColor", .stage = 0},     {.name = "s_metallicRoughness", .stage = 1},
        {.name = "s_normal", .stage = 2},        {.name = "s_occlusion", .stage = 3},
        {.name = "s_emissive", .stage = 4},      {.name = "s_shadowMap0", .stage = 12},
        {.name = "s_shadowMap1", .stage = 13},   {.name = "s_shadowMap2", .stage = 14},
        {.name = "s_skinMatrices", .stage = 15}, {.name = "s_visualMask", .stage = 11}};
    if (preset != "pbr") {
        std::erase_if(shader.uniforms,
                      [](const auto& uniform) { return uniform.name == "u_pbrParams"; });
        std::erase_if(shader.samplers, [&](const auto& sampler) {
            return sampler.stage == 1 || sampler.stage == 3 ||
                   (preset == "toon" && sampler.stage == 2);
        });
        std::vector<std::pair<std::string, std::array<float, 4>>> defaults;
        if (preset == "toon")
            defaults = {{"u_shadowTint", {.5f, .5f, .5f, 1}},
                        {"u_toonBands", {2, .5f, 0, 0}},
                        {"u_toonSpecRim", {0, 1, 0, 1}},
                        {"u_rimColor", {0, 0, 0, 1}}};
        else {
            shader.interface_contract = "noveltea.material-preset:engine-3d-mtoon:1";
            defaults = {{"u_mtoonShadeColor", {0, 0, 0, 1}},   {"u_mtoonShading", {0, 1, .9f, .9f}},
                        {"u_mtoonMatcapColor", {1, 1, 1, 1}},  {"u_mtoonRimColor", {0, 0, 0, 1}},
                        {"u_mtoonRimParams", {5, 0, 1, 0}},    {"u_mtoonUvAnimation", {0, 0, 0, 0}},
                        {"u_mtoonOutlineColor", {0, 0, 0, 1}}, {"u_mtoonPipeline", {0, 0, 0, 0}}};
            std::uint8_t stage = 5;
            for (const auto* name : {"s_mtoonShade", "s_mtoonShadingShift", "s_mtoonMatcap",
                                     "s_mtoonRim", "s_mtoonOutlineWidth", "s_mtoonUvMask"})
                shader.samplers.push_back({.name = name, .stage = stage++});
        }
        for (const auto& [name, value] : defaults)
            shader.uniforms.push_back(
                {.name = name, .type = ShaderUniformType::Vec4, .default_value = value});
    }
    MaterialDefinition material;
    material.id = material_id;
    material.role = ShaderRole::Engine3D;
    material.shader = shader.id;
    material.alpha_mode = alpha_mode;
    material.alpha_cutoff = .25f;
    // Compiled Materials repeat the contract filter of every renderer-owned sampler.
    material.textures = {{.sampler = "s_visualMask", .source = {}},
                         {.sampler = "s_shadowMap0",
                          .source = {},
                          .filtering = MaterialTextureSampler::ClampNearest},
                         {.sampler = "s_skinMatrices",
                          .source = {},
                          .filtering = MaterialTextureSampler::ClampNearest}};
    const auto base_request = assets::material_texture_request(
        ShaderRole::Engine3D, "s_baseColor", "project:/base.png",
        MaterialTextureSampler::ClampLinear, TextureColorSpace::Srgb);
    if (bgfx::isValid(base_color))
        material.textures.push_back({.sampler = "s_baseColor", .source = base_request.path});
    const auto normal_request = assets::material_texture_request(
        ShaderRole::Engine3D, "s_normal", "project:/normal.png",
        MaterialTextureSampler::ClampLinear, TextureColorSpace::Linear);
    if (bgfx::isValid(normal_map))
        material.textures.push_back({.sampler = "s_normal", .source = normal_request.path});
    materials.shaders.push_back(std::move(shader));
    materials.materials.push_back(std::move(material));
    fixture.renderer.set_shader_material_project(&materials);
    const auto resolution = resolve_material_shader_program(materials, material_id, variant);
    REQUIRE(resolution.program);
    const auto generation = fixture.assets.source_generation_on_owner();
    const assets::MaterialAssetRequest material_request{.id = "blend-pbr"};
    const assets::ShaderProgramAssetRequest program_request{.resolution = *resolution.program};
    auto material_pin = std::make_shared<ReplayAssetPins<assets::MaterialAsset>>();
    material_pin->value = {.definition = &materials.materials.front(), .id = "blend-pbr"};
    material_pin->key = assets::make_material_cache_key(material_request, generation);
    auto program_pin = std::make_shared<ReplayAssetPins<assets::ShaderProgramAsset>>();
    program_pin->value.handle = fixture.replay_program.idx;
    program_pin->key = assets::make_shader_program_cache_key(program_request, generation);
    std::vector<assets::StructuredAssetLeaseRecord> records;
    records.push_back({{material_request, material_pin->key}, material_pin->lease(material_pin)});
    records.push_back({{program_request, program_pin->key}, program_pin->lease(program_pin)});
    for (const auto& [request, handle] :
         {std::pair{base_request, base_color}, std::pair{normal_request, normal_map}}) {
        if (!bgfx::isValid(handle))
            continue;
        auto pin = std::make_shared<ReplayAssetPins<assets::TextureAsset>>();
        pin->value = {.handle = handle.idx, .path = request.path, .width = 64, .height = 64};
        pin->key = assets::make_texture_cache_key(request, generation);
        records.push_back({{request, pin->key}, pin->lease(pin)});
    }
    fixture.assets.set_supplemental_leases_on_owner(
        assets::StructuredAssetLeaseSet(std::move(records)));
}
} // namespace

TEST_CASE("Canvas child clips scissor descendants and leave the owner whole",
          "[gpu][spatial][compositing]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    CanvasRender render{fixture};
    const Rgba red{1, 0, 0, 1}, green{0, 1, 0, 1}, none{};
    const auto clipped = [](CanvasNode node, Rect clip) {
        node.attachments.emplace_back(Compositing{.clip = clip});
        return node;
    };
    const Rect everything{-64, -64, 256, 256};

    // Top-left rectangles at asymmetric positions expose any extra vertical flip.
    auto owner = clipped(canvas_artwork("owner", {0, 0, 40, 128}, {1, 0, 0, 1}), {8, 4, 60, 40});
    auto inner = clipped(canvas_node("inner"), {20, 20, 100, 100});
    inner.children.push_back(canvas_artwork("leaf", everything, {0, 1, 0, 1}));
    SECTION("nested clips on direct draws")
    {
        owner.children.push_back(inner);
        render({owner});
        CHECK(render.surfaces == 0);
    }
    SECTION("nested clips around a flattened descendant")
    {
        inner.children.front().flatten = true;
        owner.children.push_back(inner);
        render({owner});
        CHECK(render.surfaces == 1);
    }
    SECTION("nested clips inside a bounded group")
    {
        owner.children.push_back(inner);
        auto group = canvas_node("group");
        group.flatten = true;
        group.flatten_bounds = Rect{0, 0, 128, 128};
        group.children.push_back(owner);
        render({group});
        CHECK(render.surfaces == 1);
    }
    check_pixel(fixture, 21, 21, green);
    check_pixel(fixture, 66, 42, green);
    check_pixel(fixture, 18, 21, red);
    check_pixel(fixture, 21, 18, red);
    check_pixel(fixture, 21, 46, red);
    check_pixel(fixture, 4, 120, red);
    check_pixel(fixture, 70, 30, none);
    check_pixel(fixture, 60, 46, none);
    check_pixel(fixture, 60, 100, none);
}

TEST_CASE("A bounded Canvas group composites one local image under rotation and camera motion",
          "[gpu][spatial][compositing]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    CanvasRender render{fixture};
    const Rgba red{1, 0, 0, 1}, green{0, 1, 0, 1}, blue{0, 0, 1, 1}, none{};

    // Quadrant colors, a clip and artwork that overflows the explicit bounds.
    auto group = canvas_node("group");
    group.flatten = true;
    group.flatten_bounds = Rect{-32, -16, 64, 32};
    group.attachments.emplace_back(Compositing{.clip = Rect{-32, -16, 56, 64}});
    group.children = {canvas_artwork("left", {-100, -100, 100, 200}, {1, 0, 0, 1}),
                      canvas_artwork("right", {0, -100, 100, 100}, {0, 1, 0, 1}),
                      canvas_artwork("lower", {0, 0, 100, 100}, {0, 0, 1, 1})};
    const auto at = [&](Vec3 position, float degrees) {
        auto result = group;
        result.transform = {.position = position, .rotation = euler_yxz_degrees({0, 0, degrees})};
        return result;
    };
    const auto check_group = [&](Vec2 center, float degrees) {
        const float angle = degrees * std::numbers::pi_v<float> / 180;
        const auto pixel = [&](float x, float y, const Rgba& expected) {
            const float px = center.x + x * std::cos(angle) - y * std::sin(angle);
            const float py = center.y + x * std::sin(angle) + y * std::cos(angle);
            if (px < 1 || py < 1 || px > blend_size - 2 || py > blend_size - 2)
                return;
            CAPTURE(x, y);
            check_pixel(fixture, static_cast<int>(px), static_cast<int>(py), expected);
        };
        pixel(-28, 0, red);
        pixel(-4, -12, red);
        pixel(5, -11, green);
        pixel(19, -5, green);
        pixel(5, 11, blue);
        pixel(19, 5, blue);
        // Cropped by the clip, then by the bounds.
        pixel(28, 0, none);
        pixel(-37, 0, none);
        pixel(0, -21, none);
        pixel(0, 21, none);
    };
    render({at({64, 64, 0}, 0)});
    check_group({64, 64}, 0);
    render({at({64, 64, 0}, 30)});
    check_group({64, 64}, 30);
    REQUIRE(render.composites.size() == 1);
    const auto rest = render.composites.front();
    CHECK(rest.rect.width == 64);
    CHECK(rest.rect.height == 32);

    // Half of the group leaves the viewport. The local image and its UVs stay complete.
    for (const Vec2 camera : {Vec2{0, 0}, Vec2{40, -30}, Vec2{-50, 0}, Vec2{70, 10}}) {
        CAPTURE(camera.x, camera.y);
        render({at({64, 64, 0}, 30)}, {.position = {camera.x, camera.y, 0}});
        check_group({64 - camera.x, 64 - camera.y}, 30);
        const auto& composite = render.composites.front();
        CHECK(composite.rect.width == rest.rect.width);
        CHECK(composite.rect.height == rest.rect.height);
        CHECK(composite.uv == rest.uv);
    }

    // Nested frames: the outer group turns an already turned, clipped group.
    auto outer = canvas_node("outer");
    outer.flatten = true;
    outer.flatten_bounds = Rect{-60, -60, 120, 120};
    outer.transform = {.position = {64, 64, 0}, .rotation = euler_yxz_degrees({0, 0, 20})};
    outer.children = {at({0, 0, 0}, 25)};
    render({outer});
    check_group({64, 64}, 45);
}

TEST_CASE("Canvas Color Matrix grades straight color once and stays premultiplied",
          "[gpu][spatial][compositing]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    constexpr std::array<Color, 4> colors{
        {{.8f, .3f, .1f, 1}, {.2f, .9f, .6f, .5f}, {1, 1, 1, .25f}, empty_color}};
    bool grouped = false, second_composite = false;
    SECTION("direct draws") {}
    SECTION("flattened groups are graded once") { grouped = true; }
    SECTION("graded groups inside a parent composite") { grouped = second_composite = true; }

    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    CanvasRender render{fixture};
    constexpr int cell = blend_size / 4;
    std::vector<CanvasNode> nodes;
    for (std::size_t row = 0; row < grade_matrices.size(); ++row)
        for (std::size_t column = 0; column < colors.size(); ++column) {
            const auto name = std::to_string(row) + "-" + std::to_string(column);
            const Rect bounds{float(column * cell), float(row * cell), cell, cell};
            const Compositing grade{.color_matrix = grade_matrices[row]};
            auto artwork = canvas_artwork("draw-" + name, bounds, colors[column]);
            if (grouped) {
                // A child covering half the cell leaves the other half truly empty.
                std::get<core::Visual>(artwork.attachments.front()).bounds.width = cell / 2;
                auto group = canvas_node("group-" + name);
                group.flatten = true;
                group.flatten_bounds = bounds;
                group.attachments.emplace_back(grade);
                group.children.push_back(std::move(artwork));
                nodes.push_back(std::move(group));
            } else {
                artwork.attachments.emplace_back(grade);
                nodes.push_back(std::move(artwork));
            }
        }
    if (second_composite) {
        auto parent = canvas_node("parent");
        parent.flatten = true;
        parent.flatten_bounds = Rect{0, 0, blend_size, blend_size};
        parent.children = std::move(nodes);
        nodes = {std::move(parent)};
    }
    render(std::move(nodes));
    // Direct grading needs no target of its own.
    CHECK(render.surfaces == (grouped ? 16u : 0u) + (second_composite ? 1u : 0u));
    for (std::size_t row = 0; row < grade_matrices.size(); ++row)
        for (std::size_t column = 0; column < colors.size(); ++column) {
            CAPTURE(row, column);
            const auto& color = colors[column];
            const int x = static_cast<int>(column) * cell, y = static_cast<int>(row) * cell + 16;
            // Direct opacity follows the grade; a group receives it as part of its content.
            const auto expected =
                grouped
                    ? expected_grade(grade_matrices[row], {color.r, color.g, color.b, color.a})
                    : expected_grade(grade_matrices[row], {color.r, color.g, color.b, 1}, color.a);
            check_pixel(fixture, x + 8, y, expected);
            if (grouped)
                check_pixel(fixture, x + 24, y, {});
        }
}

// Engine2D Material "tone". Any fragment except the system quad counts as authored output code.
void bind_tone_material(DebugCompositionFixture& fixture,
                        noveltea::ShaderMaterialProject& materials,
                        std::string_view fragment_shader, std::string_view vertex_shader = "quad")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    const std::string variant = fixture.renderer.active_shader_variant();
    const auto base = "system:/shaders/bgfx/" + variant + "/quad";
    fixture.replay_program = BgfxShaderLoader(fixture.assets)
                                 .load_resolved_program("system:/shaders/bgfx/" + variant + "/" +
                                                        std::string(fragment_shader));
    REQUIRE(bgfx::isValid(fixture.replay_program));
    ShaderDefinition shader;
    shader.id = ShaderId("tone");
    shader.roles = {ShaderRole::Engine2D};
    ShaderStageDefinition vertex, fragment;
    vertex.stage = noveltea::ShaderStage::Vertex;
    vertex.compiled = {ShaderCompiledBinaryRef::trusted_system(
        variant, "system:/shaders/bgfx/" + variant + "/" + std::string(vertex_shader) + ".vs.bin")};
    fragment.stage = noveltea::ShaderStage::Fragment;
    fragment.compiled = {ShaderCompiledBinaryRef::trusted_system(
        variant,
        "system:/shaders/bgfx/" + variant + "/" + std::string(fragment_shader) + ".fs.bin")};
    shader.stages = {std::move(vertex), std::move(fragment)};
    shader.samplers.push_back({.name = "s_texColor"});
    MaterialDefinition material;
    material.id = noveltea::MaterialId("tone");
    material.shader = shader.id;
    materials.shaders.push_back(std::move(shader));
    materials.materials.push_back(std::move(material));
    fixture.renderer.set_shader_material_project(&materials);
    const auto resolution =
        resolve_material_shader_program(materials, noveltea::MaterialId("tone"), variant);
    REQUIRE(resolution.program);
    const auto generation = fixture.assets.source_generation_on_owner();
    const assets::MaterialAssetRequest material_request{.id = "tone"};
    const assets::ShaderProgramAssetRequest program_request{.resolution = *resolution.program};
    auto material_pin = std::make_shared<ReplayAssetPins<assets::MaterialAsset>>();
    material_pin->value = {.definition = &materials.materials.front(), .id = "tone"};
    material_pin->key = assets::make_material_cache_key(material_request, generation);
    auto program_pin = std::make_shared<ReplayAssetPins<assets::ShaderProgramAsset>>();
    program_pin->value.handle = fixture.replay_program.idx;
    program_pin->key = assets::make_shader_program_cache_key(program_request, generation);
    fixture.assets.set_supplemental_leases_on_owner(assets::StructuredAssetLeaseSet(
        {{{material_request, material_pin->key}, material_pin->lease(material_pin)},
         {{program_request, program_pin->key}, program_pin->lease(program_pin)}}));
}

TEST_CASE("Canvas effects accept engine shader stages and reject custom ones",
          "[gpu][spatial][compositing][deformation]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    bool custom = false, custom_vertex = false;
    SECTION("preset fragment") {}
    SECTION("custom fragment") { custom = true; }
    SECTION("custom vertex") { custom_vertex = true; }
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    ShaderMaterialProject materials;
    bind_tone_material(fixture, materials, custom ? "premultiplied_quad" : "quad",
                       custom_vertex ? "video_alpha" : "quad");

    const Rect viewport{0, 0, blend_size, blend_size};
    const auto command = [&](bool materialed, bool graded) {
        QuadCommand result{.rect = viewport, .color = {.8f, .3f, .1f, 1}};
        if (materialed)
            result.material = noveltea::MaterialId("tone");
        if (graded)
            result.color_matrix = grade_matrices.front();
        return result;
    };
    const auto direct = [&](const QuadCommand& value) {
        QuadBatch batch;
        batch.draw(value);
        const QuadBatch* batches[] = {&batch};
        if (const auto admitted = fixture.renderer.admit_direct_canvas(batches, 1); !admitted)
            return admitted.error().front().code;
        const auto prepared = fixture.renderer.prepare_direct_canvas(batches);
        return prepared ? std::string{} : prepared.error().front().code;
    };
    const auto surface = fixture.renderer.allocate_stage_surface(viewport);
    REQUIRE(surface);
    const auto offscreen = [&](const QuadCommand& value) {
        QuadBatch batch;
        batch.draw(value);
        const std::vector<StageSurfacePass> passes{{surface.value(), viewport, batch}};
        const auto valid = fixture.renderer.validate_stage_surface_passes(passes);
        return valid ? std::string{} : valid.error().front().code;
    };
    begin_blend_frame(fixture);
    const std::string expected = custom ? "stage.color_matrix_custom_fragment" : "";
    CHECK(direct(command(true, true)) == expected);
    CHECK(offscreen(command(true, true)) == expected);
    CHECK(offscreen(command(true, false)).empty());
    auto emitting = command(true, false);
    emitting.emission.emplace();
    const std::string emission_expected = custom ? "stage.emission_material" : "";
    fixture.renderer.end_frame();
    begin_blend_frame(fixture);
    CHECK(direct(emitting) == emission_expected);
    CHECK(offscreen(emitting) == emission_expected);
    emitting.emission->strength = 0;
    emitting.emission->mask.emplace();
    CHECK(offscreen(emitting) == (custom ? emission_expected : "stage.emission_mask_missing"));
    auto masked = command(true, false);
    fixture.sprite_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                   bgfx::copy("\xff\xff\xff\xff", 4));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    masked.visual_mask =
        VisualMaskDraw{.texture = {fixture.sprite_texture.idx}, .u = {1, 0, 0}, .v = {0, 1, 0}};
    const std::string mask_expected = custom ? "stage.visual_mask_custom_fragment" : "";
    // The admitted reservation holds one draw per frame.
    fixture.renderer.end_frame();
    begin_blend_frame(fixture);
    CHECK(direct(masked) == mask_expected);
    CHECK(offscreen(masked) == mask_expected);
    masked.material = {};
    fixture.renderer.end_frame();
    begin_blend_frame(fixture);
    CHECK(direct(masked).empty());
    masked.visual_mask->texture = {};
    CHECK(direct(masked) == "stage.visual_mask_missing");
    CHECK(offscreen(masked) == "stage.visual_mask_missing");

    // Deformation replaces the vertex stage only, so a custom fragment keeps shading.
    auto swaying = command(true, false);
    swaying.grid = GridSize{4, 4};
    swaying.deformation = DeformationDraw{.weighted = true,
                                          .weights = {fixture.sprite_texture.idx},
                                          .offset = {.25f, 0},
                                          .lever = {0, 1, 0}};
    const std::string sway_expected = custom_vertex ? "stage.deformation_custom_vertex" : "";
    CHECK(offscreen(swaying) == sway_expected);
    const auto shaded_sway = swaying;
    swaying.material = {};
    CHECK(offscreen(swaying).empty());
    swaying.deformation->weights = {};
    CHECK(offscreen(swaying) == "stage.deformation_weights_missing");
    swaying.deformation->weighted = false;
    CHECK(offscreen(swaying).empty());
    swaying.grid.reset();
    CHECK(offscreen(swaying) == "stage.deformation_grid_missing");

    // The engine composite of a custom-shaded group stays gradable.
    QuadCommand composite = command(false, true);
    const auto child = fixture.renderer.allocate_stage_surface(viewport);
    REQUIRE(child);
    composite.surface_source = child.value()->surface;
    QuadBatch shaded, graded;
    shaded.draw(command(true, false));
    graded.draw(composite);
    CHECK(fixture.renderer.validate_stage_surface_passes(std::vector<StageSurfacePass>{
        {child.value(), viewport, shaded}, {surface.value(), viewport, graded}}));
    if (!custom_vertex) {
        QuadBatch batch;
        batch.draw(custom ? shaded_sway : command(true, true));
        const std::vector<StageSurfacePass> passes{{surface.value(), viewport, batch}};
        REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
        QuadBatch final;
        final.draw({.rect = viewport, .surface_source = surface.value()->surface});
        fixture.renderer.draw_stage_canvas(final, viewport, WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
        if (custom) {
            // The bottom rows moved right by almost a quarter of the surface.
            check_pixel(fixture, 20, 122, {});
            check_pixel(fixture, 40, 122, {.8, .3, .1, 1});
            check_pixel(fixture, 4, 4, {.8, .3, .1, 1});
        } else {
            check_pixel(fixture, 64, 64, expected_grade(grade_matrices.front(), {.8, .3, .1, 1}));
        }
    }
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("World Visual and Mesh draws grade display color before opacity",
          "[gpu][spatial][compositing]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    bool primitive_mesh = false, material_mesh = false;
    SECTION("World Visual") {}
    SECTION("primitive Mesh") { primitive_mesh = true; }
    SECTION("Mesh with a blended Engine3D Material") { primitive_mesh = material_mesh = true; }
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    ShaderMaterialProject materials;
    if (material_mesh)
        bind_blend_pbr(fixture, materials);
    const Rect viewport{0, 0, blend_size, blend_size};
    const auto camera =
        camera_matrices(CameraProjection{Orthographic3D{4, 0.1f, 100}}, identity_matrix, viewport);
    REQUIRE(camera);
    auto world = identity_matrix;
    world[14] = -3;
    // Rows: matrices. Columns: opaque, half, then empty output, each beside an ungraded draw.
    constexpr std::array alphas{1.f, .5f, 0.f};
    WorldMeshBatch mesh{*camera, {}};
    mesh.tone_mapping = ToneMapping::None;
    const auto place = [&](std::size_t row, std::size_t column, bool graded) {
        WorldMeshCommand command{.shape = Rect{-2 + column * 1.f, 1.f - row * 1.f, 1, 1},
                                 .world = world,
                                 .color = {.8f, .3f, .1f, column < 3 ? alphas[column] : 1.f},
                                 .transparent = column < 3 && alphas[column] < 1};
        command.primitive_mesh = primitive_mesh;
        if (material_mesh) {
            command.color = {1, 1, 1, command.color.a};
            command.transparent = true;
            command.material_binding.emplace().material = noveltea::MaterialId("blend-pbr");
        }
        if (graded)
            command.color_matrix = grade_matrices[row];
        mesh.commands.push_back(std::move(command));
    };
    for (std::size_t row = 0; row < 4; ++row)
        for (std::size_t column = 0; column < 4; ++column)
            place(row, column, column < 3);
    const auto surface = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(surface);
    const std::vector<StageSurfacePass> passes{{surface.value(), viewport, mesh}};
    REQUIRE(fixture.renderer.validate_stage_surface_passes(passes));
    begin_blend_frame(fixture);
    REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
    QuadBatch composite;
    composite.draw({.rect = viewport, .surface_source = surface.value()->surface});
    fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
    read_blend_pixels(fixture);
    for (std::size_t row = 0; row < 4; ++row) {
        const int y = static_cast<int>(row) * 32 + 16;
        // Lighting may change the ungraded color, so the oracle starts from what it produced.
        auto plain = canvas_pixel(fixture, 3 * 32 + 16, y);
        CHECK(std::abs(plain[3] - (material_mesh ? 0.5 : 1.0)) <= 1.0 / 255.0);
        for (std::size_t i = 0; i < 3; ++i)
            plain[i] /= plain[3];
        for (std::size_t column = 0; column < 3; ++column) {
            CAPTURE(row, column);
            auto matrix = grade_matrices[row];
            if (alphas[column] == 1.f && !material_mesh) {
                // Opaque draws keep their coverage whatever the alpha row says.
                matrix[15] = matrix[16] = matrix[17] = matrix[19] = 0;
                matrix[18] = 1;
            }
            check_pixel(fixture, static_cast<int>(column) * 32 + 16, y,
                        expected_grade(matrix, plain, alphas[column]));
        }
    }
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

namespace {
// Quadrants TL, TR, BL, BR of each packed channel. Alpha stays off its default to expose any
// premultiplied or converted sampling.
constexpr std::array<std::array<std::uint8_t, 4>, 4> mask_channels{
    {{255, 0, 0, 0}, {0, 255, 0, 0}, {64, 128, 191, 255}, {255, 255, 255, 128}}};

struct MaskTexture {
    bgfx::TextureHandle handle = BGFX_INVALID_HANDLE;
    MaskTexture()
    {
        constexpr std::uint16_t size = 64;
        std::vector<std::uint8_t> texels(size * size * 4);
        for (std::size_t y = 0; y < size; ++y)
            for (std::size_t x = 0; x < size; ++x)
                for (std::size_t channel = 0; channel < 4; ++channel)
                    texels[(y * size + x) * 4 + channel] =
                        mask_channels[channel][(y >= size / 2) * 2 + (x >= size / 2)];
        handle = bgfx::createTexture2D(
            size, size, false, 1, bgfx::TextureFormat::RGBA8, 0,
            bgfx::copy(texels.data(), static_cast<std::uint32_t>(texels.size())));
        REQUIRE(bgfx::isValid(handle));
    }
    ~MaskTexture() { bgfx::destroy(handle); }
    MaskTexture(const MaskTexture&) = delete;
    MaskTexture& operator=(const MaskTexture&) = delete;
};

noveltea::core::VisualMask visual_mask(noveltea::stage_node_registry::VisualMaskChannel channel)
{
    return {.source = noveltea::core::AssetId::create("mask").value(), .channel = channel};
}

void check_mask_quadrants(const DebugCompositionFixture& fixture, noveltea::Rect area,
                          const std::array<double, 4>& coverage, const Rgba& color)
{
    for (std::size_t quadrant = 0; quadrant < 4; ++quadrant) {
        CAPTURE(quadrant);
        Rgba expected = color;
        for (auto& value : expected)
            value *= coverage[quadrant];
        check_pixel(fixture, static_cast<int>(area.x + area.width * (quadrant % 2 ? .75f : .25f)),
                    static_cast<int>(area.y + area.height * (quadrant / 2 ? .75f : .25f)),
                    expected);
    }
}
} // namespace

TEST_CASE("Canvas Visual Masks follow the artwork, cut moving holes and need no surface",
          "[gpu][spatial][compositing][visual-mask]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using Channel = stage_node_registry::VisualMaskChannel;
    using Coordinates = stage_node_registry::VisualMaskCoordinates;
    using Coverage = stage_node_registry::VisualMaskCoverage;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    const MaskTexture image;
    CanvasRender render{fixture};
    render.resources.image = {image.handle.idx};
    const Color source{.8f, .4f, .2f, .5f};
    const Rgba shown{.4, .2, .1, .5};
    const Rect full{0, 0, blend_size, blend_size};
    const auto masked = [&](std::string id, Rect bounds, const VisualMask& mask) {
        auto node = canvas_artwork(std::move(id), bounds, source);
        node.attachments.emplace_back(Compositing{.mask = mask});
        return node;
    };

    SECTION("each channel reads its own stored value")
    {
        std::vector<CanvasNode> nodes;
        for (std::size_t channel = 0; channel < 4; ++channel)
            nodes.push_back(masked("channel-" + std::to_string(channel),
                                   {float(channel % 2 * 64), float(channel / 2 * 64), 64, 64},
                                   visual_mask(static_cast<Channel>(channel))));
        // Cropping and subdividing the artwork must not move the mask.
        std::get<core::Visual>(nodes[1].attachments.front()).source_uv = {.25f, .5f, .5f, .25f};
        nodes[2].grid_mesh = GridMesh{5, 3};
        render(std::move(nodes));
        CHECK(render.surfaces == 0);
        for (std::size_t channel = 0; channel < 4; ++channel) {
            CAPTURE(channel);
            std::array<double, 4> coverage;
            for (std::size_t i = 0; i < 4; ++i)
                coverage[i] = mask_channels[channel][i] / 255.0;
            check_mask_quadrants(fixture,
                                 {float(channel % 2 * 64), float(channel / 2 * 64), 64, 64},
                                 coverage, shown);
        }
    }
    SECTION("an inverted, offset and turned mask cuts a hole")
    {
        auto mask = visual_mask(Channel::a);
        mask.invert = true;
        mask.scale = {.25f, .25f};
        const bool local = GENERATE(false, true);
        CAPTURE(local);
        mask.coordinates = local ? Coordinates::local : Coordinates::artwork;
        mask.offset = local ? Vec2{32, -16} : Vec2{.25f, -.125f};
        // Center 96,48 with a half size of 16. The BR quadrant hides half.
        render({masked("hole", full, mask)});
        CHECK(render.surfaces == 0);
        check_mask_quadrants(fixture, {80, 32, 32, 32}, {0, 0, 0, 127 / 255.0}, shown);
        for (const auto& [x, y] : {std::pair{76, 48}, {116, 48}, {96, 28}, {96, 68}, {10, 120}})
            check_pixel(fixture, x, y, shown);
        // A quarter turn clockwise on screen moves BR to BL.
        mask.rotation = 90;
        render({masked("hole", full, mask)});
        check_mask_quadrants(fixture, {80, 32, 32, 32}, {0, 0, 127 / 255.0, 0}, shown);
        check_pixel(fixture, 116, 48, shown);
    }
    SECTION("threshold is inclusive and feather is centered on the cutoff")
    {
        auto hard = visual_mask(Channel::b);
        hard.coverage = Coverage::threshold;
        auto exact = hard;
        exact.cutoff = 1;
        // Outside the mask the raw sample is zero, which a zero cutoff includes.
        auto outside = hard;
        outside.cutoff = 0;
        outside.offset = {4, 0};
        auto feather = hard;
        feather.feather = 1;
        render({masked("hard", {0, 0, 64, 64}, hard), masked("exact", {64, 0, 64, 64}, exact),
                masked("outside", {0, 64, 64, 64}, outside),
                masked("feather", {64, 64, 64, 64}, feather)});
        check_mask_quadrants(fixture, {0, 0, 64, 64}, {0, 1, 1, 1}, shown);
        check_mask_quadrants(fixture, {64, 0, 64, 64}, {0, 0, 0, 1}, shown);
        check_mask_quadrants(fixture, {0, 64, 64, 64}, {1, 1, 1, 1}, shown);
        std::array<double, 4> soft;
        for (std::size_t i = 0; i < 4; ++i) {
            const double value = mask_channels[2][i] / 255.0;
            soft[i] = value * value * (3 - 2 * value);
        }
        check_mask_quadrants(fixture, {64, 64, 64, 64}, soft, shown);
    }
    SECTION("color grading runs before the mask")
    {
        auto node = masked("graded", full, visual_mask(Channel::a));
        std::get<Compositing>(node.attachments.back()).color_matrix = grade_matrices.back();
        render({node});
        CHECK(render.surfaces == 0);
        check_mask_quadrants(
            fixture, full, {1, 1, 1, 128 / 255.0},
            expected_grade(grade_matrices.back(), {source.r, source.g, source.b, 1}, source.a));
    }
    SECTION("a flattened group is masked once in its own frame")
    {
        const bool local = GENERATE(false, true);
        const bool graded = GENERATE(false, true);
        const bool nested = GENERATE(false, true);
        CAPTURE(local, graded, nested);
        auto mask = visual_mask(Channel::b);
        if (local) {
            // The left half of the group carries the whole mask.
            mask.coordinates = Coordinates::local;
            mask.scale = {.5f, 1};
            mask.offset = {-16, 0};
        }
        auto group = canvas_node("group");
        group.flatten = true;
        group.flatten_bounds = Rect{-32, -16, 64, 32};
        group.transform.position = {64, 64, 0};
        Compositing effect{.mask = mask};
        if (graded)
            effect.color_matrix = grade_matrices.back();
        group.attachments.emplace_back(effect);
        group.children = {canvas_artwork("child", {-100, -100, 200, 200}, source)};
        if (nested) {
            auto parent = canvas_node("parent");
            parent.flatten = true;
            parent.flatten_bounds = full;
            parent.children = {group};
            group = std::move(parent);
        }
        const auto color =
            graded ? expected_grade(grade_matrices.back(), {source.r, source.g, source.b, source.a})
                   : shown;
        for (const float camera : {0.f, 40.f}) {
            CAPTURE(camera);
            if (nested && camera != 0)
                break;
            render({group}, {.position = {camera, 0, 0}});
            CHECK(render.surfaces == (nested ? 2 : 1));
            check_mask_quadrants(fixture, {32 - camera, 48, local ? 32.f : 64.f, 32},
                                 {64 / 255.0, 128 / 255.0, 191 / 255.0, 1}, color);
            if (local)
                check_pixel(fixture, static_cast<int>(80 - camera), 56, {});
        }
    }
}

TEST_CASE("Live masks read the stored channels of a sibling Stage surface",
          "[gpu][spatial][compositing][visual-mask]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using Channel = stage_node_registry::VisualMaskChannel;
    const bool world = GENERATE(false, true);
    CAPTURE(world);
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    ColorResources resources;
    const auto feed = RenderSurfaceId::create("feed").value();
    const auto slot = [](const char* name) { return StageMountSlotId::create(name).value(); };
    SpatialDefinitions definitions;

    // Half-transparent white top left and opaque green bottom right.
    constexpr float half = blend_size / 2.f;
    auto feed_camera = canvas_node("camera");
    feed_camera.attachments.emplace_back(Camera{Canvas2D{{blend_size, blend_size}, 1, 100}});
    const auto feed_stage = StageId::create("feed").value();
    definitions.stages.emplace(
        feed_stage, Stage{feed_stage,
                          StageSpace::Canvas2D,
                          {feed_camera, canvas_artwork("white", {0, 0, half, half}, {1, 1, 1, .5f}),
                           canvas_artwork("green", {half, half, half, half}, {0, 1, 0, 1})},
                          {{{{}, {feed_camera.id}}, SurfaceOutput{feed, StageSurfaceScale{.5}}}}});

    // The mask rectangle covers the middle half of the artwork.
    const auto draw = [&](std::optional<Channel> channel, bool flip_x = false, bool flip_y = false,
                          bool invert = false) {
        auto camera = canvas_node("camera");
        auto art = canvas_artwork("art", {0, 0, blend_size, blend_size}, {.8f, .4f, .2f, 1});
        if (world) {
            camera.attachments.emplace_back(Camera{Orthographic3D{2, .1f, 10}});
            std::get<core::Visual>(art.attachments.front()).bounds = {-1, -1, 2, 2};
            art.transform.position = {0, 0, -4};
        } else {
            camera.attachments.emplace_back(Camera{Canvas2D{{blend_size, blend_size}, 1, 100}});
        }
        if (channel)
            art.attachments.emplace_back(Compositing{
                .mask = VisualMask{.source = StageSurfaceSource{feed, flip_x, flip_y, slot("cam")},
                                   .channel = *channel,
                                   .scale = {.5f, .5f},
                                   .invert = invert}});
        const auto id = StageId::create("main").value();
        definitions.stages.insert_or_assign(
            id, Stage{id,
                      world ? StageSpace::World3D : StageSpace::Canvas2D,
                      {camera, art},
                      {{{{}, {camera.id}}, ViewportOutput{}}}});
        const PresentationOwner owner =
            ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(
            definitions, {{{owner, slot("main")}, id}, {{owner, slot("cam")}, feed_stage}}));
        const auto allocate = [&](Rect viewport) {
            return fixture.renderer.allocate_stage_surface(viewport);
        };
        StagePresentationBackend backend(
            resources, allocate,
            [&](Rect viewport) { return fixture.renderer.allocate_stage_surface(viewport, true); },
            [&](const StageSurfaceSize& size, bool depth) {
                return fixture.renderer.allocate_stage_output_surface(size, depth);
            });
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                  PresentationSnapshotRevision::from_number(1),
                                  {blend_size, blend_size}));
        auto plan = make_stage_draw_plan(backend.frame()->outputs, {blend_size, blend_size});
        REQUIRE(plan.outputs.size() == 1);
        CHECK_FALSE((channel && plan.has_direct));
        begin_blend_frame(fixture);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(plan.surfaces));
        fixture.renderer.draw_stage_canvas(plan.outputs.front().world,
                                           plan.outputs.front().viewport,
                                           WorldCompositionPass::Ordinary);
        for (const auto& overlay : plan.overlays)
            fixture.renderer.draw_stage_canvas(overlay.batch, plan.outputs.front().viewport,
                                               WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
    };
    const auto center = static_cast<int>(half);
    const std::array<std::pair<int, int>, 5> points{{{center - 16, center - 16},
                                                     {center + 16, center - 16},
                                                     {center - 16, center + 16},
                                                     {center + 16, center + 16},
                                                     {8, 8}}};
    // The same artwork without a mask is the color oracle.
    draw(std::nullopt);
    const auto plain = canvas_pixel(fixture, center, center);
    CHECK(plain[0] > .5);
    for (unsigned variant = 0; variant < 8; ++variant)
        for (const auto channel : {Channel::r, Channel::g, Channel::a}) {
            const bool flip_x = variant & 1, flip_y = variant & 2, invert = variant & 4;
            CAPTURE(flip_x, flip_y, invert, channel);
            draw(channel, flip_x, flip_y, invert);
            std::array<double, 5> coverage{.5, 0, 0, channel == Channel::r ? 0. : 1., 0};
            if (flip_x) {
                std::swap(coverage[0], coverage[1]);
                std::swap(coverage[2], coverage[3]);
            }
            if (flip_y) {
                std::swap(coverage[0], coverage[2]);
                std::swap(coverage[1], coverage[3]);
            }
            for (std::size_t i = 0; i < points.size(); ++i) {
                auto expected = plain;
                for (auto& value : expected)
                    value *= invert ? 1 - coverage[i] : coverage[i];
                check_pixel(fixture, points[i].first, points[i].second, expected);
            }
        }
}

namespace {
struct FilteredResources final : noveltea::SpriteResourceResolver {
    explicit FilteredResources(const OutputTint& tint) : m_tint(tint) {}
    noveltea::core::Result<noveltea::PreparedSpriteVisual, noveltea::core::Diagnostics>
    resolve(std::optional<noveltea::core::AssetId>, std::optional<noveltea::core::MaterialId>,
            std::string_view) override
    {
        return noveltea::core::Result<noveltea::PreparedSpriteVisual,
                                      noveltea::core::Diagnostics>::success({});
    }
    noveltea::core::Result<noveltea::PreparedSpriteVisual, noveltea::core::Diagnostics>
    resolve_postprocess(noveltea::core::MaterialId, std::string_view) override
    {
        noveltea::PreparedSpriteVisual prepared;
        prepared.material = m_tint.id;
        prepared.material_lease = m_tint.lease;
        return noveltea::core::Result<noveltea::PreparedSpriteVisual,
                                      noveltea::core::Diagnostics>::success(std::move(prepared));
    }

private:
    const OutputTint& m_tint;
};

noveltea::core::StageOutputPass tint_pass(noveltea::Color tint)
{
    using namespace noveltea::core;
    return {{.material = MaterialId::create("output-tint").value(),
             .parameters = {{"u_tint", compiled::MaterialParameterType::Color,
                             compiled::MaterialApplicationLiteralSource{
                                 compiled::MaterialColorValue{tint.r, tint.g, tint.b, tint.a}}}},
             .textures = {}}};
}

noveltea::core::StageMountKey shell_mount(const char* slot)
{
    using namespace noveltea::core;
    return {ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
            StageMountSlotId::create(slot).value()};
}

CanvasNode canvas_camera()
{
    using namespace noveltea::core;
    auto camera = canvas_node("camera");
    camera.attachments.emplace_back(Camera{Canvas2D{{blend_size, blend_size}, 1, 100}});
    return camera;
}
} // namespace

TEST_CASE("Stage transitions show each Room endpoint its own sibling feed",
          "[gpu][spatial][compositing][visual-mask]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    const bool masked = GENERATE(false, true);
    const bool blend = GENERATE(false, true);
    // Processed: every image is HDR with bloom and a chain that halves red after the resolve.
    const bool processed = GENERATE(false, true);
    CAPTURE(masked, blend, processed);
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    OutputTint tint;
    if (processed)
        tint.install(fixture);
    FilteredResources resources(tint);
    const auto process = [&](StageOutput output, Color color) {
        if (processed) {
            output.postprocess = {tint_pass(color)};
            output.color_pipeline = ColorPipeline::Hdr;
            output.bloom = StageBloom{.threshold = 4, .soft_knee = 0}; // Nothing glows.
        }
        return output;
    };
    const auto feed = RenderSurfaceId::create("feed").value();
    const auto slot = [](const char* name) { return StageMountSlotId::create(name).value(); };
    const Rect full{0, 0, blend_size, blend_size};
    SpatialDefinitions definitions;
    // A continuous Stage that names a slot, never a Stage.
    auto camera = canvas_node("camera");
    camera.attachments.emplace_back(Camera{Canvas2D{{blend_size, blend_size}, 1, 100}});
    auto art = canvas_artwork("art", full, {1, 1, 1, 1});
    const StageSurfaceSource source{.surface = feed, .mount = slot("cam")};
    if (masked)
        art.attachments.emplace_back(
            Compositing{.mask = VisualMask{.source = source,
                                           .channel = stage_node_registry::VisualMaskChannel::r}});
    else
        std::get<core::Visual>(art.attachments.front()) = core::Visual{.source = std::nullopt,
                                                                       .material = std::nullopt,
                                                                       .color = std::nullopt,
                                                                       .bounds = full,
                                                                       .surface = source};
    const auto wall = StageId::create("wall").value();
    definitions.stages.emplace(wall,
                               Stage{wall,
                                     StageSpace::Canvas2D,
                                     {camera, art},
                                     {process({{{}, {camera.id}}, ViewportOutput{}}, {1, 1, 1, 1})},
                                     {},
                                     StageContinuity::Continuous});
    const auto producer = [&](const char* name, Color color) {
        const auto id = StageId::create(name).value();
        definitions.stages.emplace(
            id, Stage{id,
                      StageSpace::Canvas2D,
                      {camera, canvas_artwork("fill", full, color)},
                      {process({{{}, {camera.id}}, SurfaceOutput{feed}}, {.5f, 1, 1, 1})}});
        return id;
    };
    const auto red = producer("red", {1, 0, 0, 1});
    const auto blue = producer("blue", {.2f, 0, 1, 1});
    const auto room_a = RoomId::create("a").value();
    const auto room_b = RoomId::create("b").value();
    // The destination also mounts the shared Stage under another alias.
    definitions.room_mounts.emplace(
        room_a, std::vector<RoomStageMount>{{slot("view"), wall}, {slot("cam"), red}});
    definitions.room_mounts.emplace(
        room_b, std::vector<RoomStageMount>{{slot("panel"), wall}, {slot("cam"), blue}});

    StageOccurrences occurrences;
    const RoomStageCatalog catalog{{blend_size, blend_size}, {}, {}, {}};
    const RoomStageGeometry geometry{};
    const PresentationLoweringDraft draft{};
    const auto enter = [&](const RoomId& room, unsigned visit) {
        const RoomStageSource entry{
            .owner = CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(visit), room},
            .room = room,
            .definition = nullptr,
            .presentation = draft,
            .overlays = {},
            .bounded_geometry = &geometry,
            .stage_drafts = {}};
        auto projected = RoomStageProjection::prepare(occurrences, catalog, {entry}, definitions);
        REQUIRE(projected);
        occurrences = std::move(projected).value();
        return std::make_shared<const StageSnapshot>(occurrences.snapshot());
    };
    const auto allocate = [&](Rect viewport) {
        return fixture.renderer.allocate_stage_surface(viewport);
    };
    StagePresentationBackend stages(
        resources, allocate, allocate, [&](const StageSurfaceSize& size, bool depth) {
            return fixture.renderer.allocate_stage_output_surface(size, depth);
        });
    const auto first = PresentationSnapshotRevision::from_number(1);
    const auto second = PresentationSnapshotRevision::from_number(2);
    REQUIRE(stages.reconcile(enter(room_a, 1), first, {blend_size, blend_size}));
    REQUIRE(stages.reconcile(enter(room_b, 2), second, {blend_size, blend_size}));

    StageTransitionBackend transitions(stages);
    PresentationCoordinator coordinator(nullptr, &transitions);
    const auto operation = PresentationOperationId::from_number(1);
    REQUIRE(coordinator.accept(RoomNavigationTransitionOperation{
        .common = {.id = operation,
                   .duration = std::chrono::milliseconds{1000},
                   .revisions = {first, second}},
        .target = {room_a, room_b},
        .kind = blend ? compiled::TransitionKind::Dissolve : compiled::TransitionKind::Fade,
        .color = std::nullopt,
        .completion = {std::bit_cast<FlowFrameId>(std::uint64_t{4}),
                       std::bit_cast<PresentationFlowBlockerHandle>(std::uint64_t{5})},
        .material = std::nullopt}));
    REQUIRE(coordinator.deliver_pending());
    const auto check_endpoint = [&](PresentationSnapshotRevision revision, const Rgba& expected) {
        auto outputs = transitions.compose(revision);
        REQUIRE(outputs);
        auto plan = make_stage_draw_plan(outputs.value(), {blend_size, blend_size});
        REQUIRE(plan.outputs.size() == 1);
        begin_blend_frame(fixture);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(plan.surfaces));
        fixture.renderer.draw_stage_canvas(plan.outputs.front().world, full,
                                           WorldCompositionPass::Ordinary);
        for (const auto& overlay : plan.overlays)
            fixture.renderer.draw_stage_canvas(overlay.batch, full, WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
        check_pixel(fixture, 30, 90, expected);
    };
    const double red_scale = processed ? .5 : 1;
    const auto shown = [&](double red_value, double blue_value) {
        const double r = red_value * red_scale;
        return masked ? Rgba{r, r, r, r} : Rgba{r, 0, blue_value, 1};
    };
    const Rgba from = shown(1, 0);
    const Rgba to = shown(.2, 1);
    RuntimeClockUpdate clocks;
    for (int step = 0; step < 2; ++step) {
        CAPTURE(step);
        check_endpoint(first, from);
        check_endpoint(second, to);
        clocks.gameplay_time += std::chrono::milliseconds{400};
        clocks.gameplay_delta = std::chrono::milliseconds{400};
        stages.realize(clocks);
        transitions.advance(clocks);
        CHECK(transitions.active_revisions() == std::vector{first, second});
    }
    transitions.advance(clocks);
    CHECK(transitions.active_revisions().empty());
    stages.retain_only({});
    check_endpoint(second, to);
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("Canvas Sway moves gridded artwork by its weights, mask and group frame",
          "[gpu][spatial][deformation]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using Influence = stage_node_registry::InfluenceChannel;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    const MaskTexture image;
    // Red moves fully, green halfway and blue not at all.
    fixture.sprite_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                   bgfx::copy("\xff\x80\x00\xff", 4));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    CanvasRender render{fixture};
    render.resources.image = {image.handle.idx};
    render.resources.weights = {fixture.sprite_texture.idx};
    const Color source{.8f, .4f, .2f, .5f};
    const Rgba shown{.4, .2, .1, .5};
    // Held at its peak, so the bottom edge sits a whole amplitude to the right.
    const auto peak = [](float amplitude, std::optional<Influence> channel = std::nullopt) {
        Deformation result{
            .behavior = SwayDeformation{.amplitude = amplitude, .frequency = 0, .phase = 90}};
        if (channel)
            result.influence = {.image = AssetId::create("weights").value(), .channel = *channel};
        return result;
    };
    const auto swaying = [&](std::string id, Rect bounds, const Deformation& deformation) {
        auto node = canvas_artwork(std::move(id), bounds, source);
        node.grid_mesh = GridMesh{4, 32};
        node.attachments.emplace_back(deformation);
        return node;
    };
    // Samples just inside and outside both moved edges of one row.
    const auto check_row = [&](int y, float left, float right, const Rgba& first,
                               const Rgba& last) {
        check_pixel(fixture, static_cast<int>(left) - 3, y, {});
        check_pixel(fixture, static_cast<int>(left) + 3, y, first);
        check_pixel(fixture, static_cast<int>(right) - 3, y, last);
        check_pixel(fixture, static_cast<int>(right) + 3, y, {});
    };
    const Rect tall{24, 16, 64, 96};
    const auto moved = [](float y, float amplitude) {
        const float v = (y + .5f - 16) / 96;
        return amplitude * v * v;
    };

    SECTION("influence channels scale the displacement and ignore cropping")
    {
        const auto [channel, factor] =
            GENERATE(table<std::optional<Influence>, float>({{std::nullopt, 1.f},
                                                             {Influence::r, 1.f},
                                                             {Influence::g, 128 / 255.f},
                                                             {Influence::b, 0.f}}));
        CAPTURE(factor);
        auto node = swaying("hair", tall, peak(24, channel));
        std::get<core::Visual>(node.attachments.front()).source_uv = {.25f, .5f, .5f, .25f};
        render({node});
        CHECK(render.surfaces == 0);
        for (const int y : {18, 64, 108}) {
            const float shift = moved(static_cast<float>(y), 24 * factor);
            check_row(y, 24 + shift, 88 + shift, shown, shown);
        }
    }
    SECTION("a mask and a weight texture keep their own samplers")
    {
        auto node = swaying("hair", tall, peak(24, Influence::g));
        // Blue is dark in the weight texture and varies in the mask.
        node.attachments.emplace_back(
            Compositing{.mask = visual_mask(stage_node_registry::VisualMaskChannel::b)});
        render({node});
        CHECK(render.surfaces == 0);
        const auto covered = [&](int value) {
            auto result = shown;
            for (auto& component : result)
                component *= value / 255.0;
            return result;
        };
        const float shift = moved(100, 24 * 128 / 255.f);
        check_row(100, 24 + shift, 88 + shift, covered(191), covered(255));
        check_row(18, 24, 88, covered(64), covered(128));
    }
    SECTION("local masks hold still as artwork moves through them")
    {
        const bool local = GENERATE(false, true);
        const bool weighted = GENERATE(false, true);
        auto node =
            swaying("hair", tall, peak(24, weighted ? std::optional{Influence::r} : std::nullopt));
        auto mask = visual_mask(stage_node_registry::VisualMaskChannel::a);
        mask.scale = {.5f, 1};
        if (local)
            mask.coordinates = stage_node_registry::VisualMaskCoordinates::local;
        node.attachments.emplace_back(Compositing{.mask = mask});
        render({node});
        const auto left = local ? 40 : 40 + moved(100, 24);
        check_pixel(fixture, static_cast<int>(left) - 4, 100, {});
        check_pixel(fixture, static_cast<int>(left) + 4, 100, shown);
        check_pixel(fixture, static_cast<int>(left) + 36, 100, {});
    }
    SECTION("a group moves in its own frame, whatever the camera does")
    {
        const bool weighted = GENERATE(false, true);
        auto group = canvas_node("group");
        group.flatten = true;
        group.flatten_bounds = Rect{-16, -32, 32, 64};
        group.grid_mesh = GridMesh{4, 32};
        group.transform.position = {64, 64, 0};
        group.attachments.emplace_back(
            peak(12, weighted ? std::optional{Influence::r} : std::nullopt));
        group.children = {canvas_artwork("child", {-100, -100, 200, 200}, source)};
        for (const float camera : {0.f, 30.f}) {
            CAPTURE(weighted, camera);
            render({group}, {.position = {camera, 0, 0}});
            CHECK(render.surfaces == 1);
            check_row(34, 48 - camera, 80 - camera, shown, shown);
            // One row above the bottom edge: 12 * (62.5 / 64)^2.
            check_row(94, 59.4f - camera, 91.4f - camera, shown, shown);
        }
    }
    SECTION("an enclosing group captures the moved artwork, and its clip still cuts it")
    {
        const bool clipped = GENERATE(false, true);
        auto parent = canvas_node("parent");
        parent.flatten = true;
        parent.children = {swaying("hair", tall, peak(24))};
        if (clipped)
            parent.attachments.emplace_back(Compositing{.clip = Rect{0, 0, 100, 128}});
        render({parent});
        const float shift = moved(108, 24);
        if (clipped)
            check_row(108, 24 + shift, 100, shown, shown);
        else
            check_row(108, 24 + shift, 88 + shift, shown, shown);
    }
}

TEST_CASE("A Canvas weighted transform blends its slots from the rest shape",
          "[gpu][spatial][deformation]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    CanvasRender render{fixture};
    const auto upload = [&](std::uint16_t width, std::vector<std::uint8_t> texels) {
        fixture.sprite_texture = bgfx::createTexture2D(
            width, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
            bgfx::copy(texels.data(), static_cast<std::uint32_t>(texels.size())));
        REQUIRE(bgfx::isValid(fixture.sprite_texture));
        render.resources.image = render.resources.weights = {fixture.sprite_texture.idx};
    };
    const Color source{.8f, .4f, .2f, .5f};
    const Rgba shown{.4, .2, .1, .5};
    const auto moving = [&](WeightedTransformDeformation slots) {
        auto node = canvas_artwork("face", {24, 16, 64, 64}, source);
        node.grid_mesh = GridMesh{16, 16};
        node.attachments.emplace_back(Deformation{
            .behavior = std::move(slots),
            .influence = DeformationInfluence{.image = AssetId::create("weights").value()}});
        return node;
    };
    const auto check_box = [&](float left, float top, float right, float bottom) {
        const auto at = [&](float x, float y, const Rgba& expected) {
            check_pixel(fixture, static_cast<int>(x), static_cast<int>(y), expected);
        };
        const float x = (left + right) / 2, y = (top + bottom) / 2;
        at(left - 3, y, {});
        at(left + 3, y, shown);
        at(right - 3, y, shown);
        at(right + 3, y, {});
        at(x, top - 3, {});
        at(x, top + 3, shown);
        at(x, bottom - 3, shown);
        at(x, bottom + 3, {});
    };
    SECTION("totals below, at and above one")
    {
        // Alpha is always full here and has no slot, so it takes no part in the sum.
        const auto [r, g] = GENERATE(table<int, int>(
            {{0, 0}, {255, 0}, {0, 255}, {64, 64}, {128, 32}, {128, 127}, {255, 255}, {255, 128}}));
        CAPTURE(r, g);
        upload(1, {static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g), 0, 255});
        WeightedTransformDeformation slots;
        slots.slots[0] = WeightedTransformSlot{.translation = {30, 0}};
        slots.slots[1] = WeightedTransformSlot{.translation = {0, 40}};
        render({moving(slots)});
        CHECK(render.surfaces == 0);
        const float total = std::max(1.f, static_cast<float>(r + g) / 255);
        const float x = 24 + 30 * static_cast<float>(r) / 255 / total;
        const float y = 16 + 40 * static_cast<float>(g) / 255 / total;
        check_box(x, y, x + 64, y + 64);
    }
    SECTION("an unweighted edge rests while the other edge moves")
    {
        upload(2, {0, 0, 0, 255, 255, 0, 0, 255});
        WeightedTransformDeformation slots;
        slots.slots[0] = WeightedTransformSlot{.translation = {30, 0}};
        render({moving(slots)});
        check_box(24, 16, 118, 80);
    }
    SECTION("an enclosing group captures a slot that leaves the artwork")
    {
        upload(1, {0, 0, 255, 255});
        WeightedTransformDeformation slots;
        // Halves the artwork about its top left corner, then moves it.
        slots.slots[2] =
            WeightedTransformSlot{.pivot = {0, 0}, .translation = {60, 70}, .scale = {.5f, .5f}};
        auto parent = canvas_node("parent");
        parent.flatten = true;
        parent.children = {moving(slots)};
        render({parent});
        check_box(84, 86, 116, 118);
    }
}

TEST_CASE("Canvas curves and maps move gridded artwork where geometry says",
          "[gpu][spatial][deformation]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    CanvasRender render{fixture};
    const auto upload = [&](std::vector<std::uint8_t> texels) {
        fixture.sprite_texture = bgfx::createTexture2D(
            static_cast<std::uint16_t>(texels.size() / 4), 1, false, 1, bgfx::TextureFormat::RGBA8,
            0, bgfx::copy(texels.data(), static_cast<std::uint32_t>(texels.size())));
        REQUIRE(bgfx::isValid(fixture.sprite_texture));
        render.resources.image = render.resources.weights = {fixture.sprite_texture.idx};
    };
    const Color source{.8f, .4f, .2f, .5f};
    const Rgba shown{.4, .2, .1, .5};
    // An enclosing group has to capture everything that moved.
    const bool grouped = GENERATE(false, true);
    const auto draw = [&](Rect bounds, Deformation deformation) {
        auto node = canvas_artwork("shape", bounds, source);
        node.grid_mesh = GridMesh{32, 32};
        // Cropping changes the picture, never the shape.
        std::get<core::Visual>(node.attachments.front()).source_uv = {.25f, .5f, .5f, .25f};
        node.attachments.emplace_back(std::move(deformation));
        if (!grouped) {
            render({node});
            return;
        }
        auto parent = canvas_node("parent");
        parent.flatten = true;
        parent.children = {node};
        render({parent});
    };
    const auto at = [&](float x, float y, const Rgba& expected) {
        CAPTURE(x, y, grouped);
        check_pixel(fixture, static_cast<int>(x), static_cast<int>(y), expected);
    };
    const auto influenced = [&](auto behavior, stage_node_registry::InfluenceChannel channel) {
        return Deformation{.behavior = behavior,
                           .influence = DeformationInfluence{
                               .image = AssetId::create("weights").value(), .channel = channel}};
    };
    using Influence = stage_node_registry::InfluenceChannel;
    const auto box = [&](float left, float top, float right, float bottom) {
        const float x = (left + right) / 2, y = (top + bottom) / 2;
        at(left - 3, y, {});
        at(left + 3, y, shown);
        at(right - 3, y, shown);
        at(right + 3, y, {});
        at(x, top - 3, {});
        at(x, top + 3, shown);
        at(x, bottom - 3, shown);
        at(x, bottom + 3, {});
    };
    upload({255, 128, 0, 255});

    SECTION("wave")
    {
        const float phase = GENERATE(0.f, 180.f);
        const auto channel = GENERATE(std::optional<Influence>{}, std::optional{Influence::g},
                                      std::optional{Influence::b});
        const WaveDeformation wave{.amplitude = 16, .wavelength = 128, .phase = phase};
        draw({24, 32, 64, 64},
             channel ? influenced(wave, *channel) : Deformation{.behavior = wave});
        const float peak = (phase == 0 ? 16.f : -16.f) * (!channel                   ? 1
                                                          : *channel == Influence::g ? 128 / 255.f
                                                                                     : 0);
        // The middle rests, and both edges are a quarter wavelength away.
        for (const auto [x, moved] : {std::pair{26.f, -peak}, {56.f, 0.f}, {85.f, peak}}) {
            at(x, 32 + moved - 3, {});
            at(x, 32 + moved + 3, shown);
            at(x, 96 + moved - 3, shown);
            at(x, 96 + moved + 3, {});
        }
    }
    SECTION("bend")
    {
        const float side = GENERATE(1.f, -1.f);
        // Hangs from the top middle and curls a quarter turn, clockwise when positive.
        draw({56, 16, 16, 60},
             Deformation{.behavior = BendDeformation{.angle = side * 90, .falloff = 1}});
        for (const float v : {.1f, .5f, .9f}) {
            const float turn = v * std::numbers::pi_v<float> / 2;
            const float x = 64 - side * v * 60 * std::sin(turn), y = 16 + v * 60 * std::cos(turn);
            const float ax = std::cos(turn), ay = side * std::sin(turn);
            at(x, y, shown);
            for (const float across : {-4.f, 4.f})
                at(x + across * ax, y + across * ay, shown);
            for (const float across : {-13.f, 13.f})
                at(x + across * ax, y + across * ay, {});
        }
        at(64, 70, {});
    }
    SECTION("expand")
    {
        const float strength = GENERATE(0.f, .5f, 1.f);
        const ExpandDeformation breath{.pivot = {0, 1}, .scale = {2, 1.5f}, .strength = strength};
        draw({24, 56, 40, 40}, Deformation{.behavior = breath});
        box(24, 56 - 20 * strength, 64 + 40 * strength, 96);
        // Half the weight moves half as far.
        draw({24, 56, 40, 40}, influenced(breath, Influence::g));
        box(24, 56 - 10 * strength, 64 + 20 * strength, 96);
    }
    SECTION("interactive ripple")
    {
        const auto channel = GENERATE(std::optional<Influence>{}, std::optional{Influence::g},
                                      std::optional{Influence::b});
        // Center at middle of 64x64 quad ({32, 32, 64, 64} -> center (64, 64)).
        // At radius=32, wavelength=64, phase=0, amplitude=16:
        // dist=16 (quarter wavelength) has t=0.5, env=0.5, sin(pi/2)=1 -> moves +8 radially.
        // Outside radius (edges at dist=32) stays fixed at (32..96).
        const InteractiveRippleDeformation ripple{.center_mode = RippleCenterMode::parameter,
                                                  .center = {.5f, .5f},
                                                  .radius = 64,
                                                  .amplitude = 16,
                                                  .wavelength = 128,
                                                  .phase = 0};
        draw({32, 32, 64, 64},
             channel ? influenced(ripple, *channel) : Deformation{.behavior = ripple});
        // Right edge is dist=32 -> t=0.5, env=0.5, sin(pi/2)=1 -> moves +8 * weight outward.
        const float edge_shift = 8.f * (!channel                   ? 1.f
                                        : *channel == Influence::g ? 128.f / 255.f
                                                                   : 0.f);
        at(96 + edge_shift - 2, 64, shown);
        at(96 + edge_shift + 3, 64, {});
        at(32 - edge_shift + 2, 64, shown);
        at(32 - edge_shift - 3, 64, {});
        // Pointer mode with no pointer draws the flat undeformed box.
        auto pointer_ripple = ripple;
        pointer_ripple.center_mode = RippleCenterMode::pointer;
        draw({32, 32, 64, 64}, Deformation{.behavior = pointer_ripple});
        box(32, 32, 96, 96);
    }
    SECTION("displacement map")
    {
        const auto map = [&](DisplacementMapDeformation value) {
            draw({40, 40, 40, 40}, influenced(value, Influence::r));
        };
        const auto moved = [&](float x, float y) { box(40 + x, 40 + y, 80 + x, 80 + y); };
        SECTION("extrema, neutral amplitude and shared channels")
        {
            upload({255, 0, 0, 255});
            map({.amplitude = {20, 12}});
            moved(20, -12);
            map({.amplitude = {20, 12}, .channels = {1, 0, 0}});
            moved(-20, 12);
            map({.depth = 50});
            moved(0, 0);
        }
        SECTION("the two steps around the middle")
        {
            upload({127, 128, 0, 0});
            map({.amplitude = {2550, 2550}});
            moved(-10, 10);
        }
        SECTION("alpha scales the decoded value")
        {
            upload({255, 0, 0, 51});
            map({.amplitude = {20, 20}, .alpha_influence = true});
            moved(4, -4);
        }
        SECTION("the map is placed on the artwork and clamps at its edge")
        {
            upload({0, 0, 0, 255, 255, 255, 0, 255});
            map({.amplitude = {20, 10}, .uv_offset = {2, 0}});
            moved(-20, -10);
            map({.amplitude = {20, 10}, .uv_offset = {-2, 0}});
            moved(20, 10);
            // Turned clockwise, its right end comes from above.
            map({.amplitude = {20, 10}, .uv_offset = {0, -2}, .uv_rotation = 90});
            moved(20, 10);
        }
    }
}

namespace {
constexpr noveltea::Vec2 deformed_plane_size{1.2f, 1.6f};

// A deformation that moves a World plane exactly like the matrix `local` does.
struct DeformedPlaneCase {
    noveltea::core::Deformation deformation;
    noveltea::core::Mat4 local;
    std::array<std::uint8_t, 4> texel{255, 0, 0, 255};
    noveltea::GridSize grid{8, 8};
    float x = 0;
    bool turned = false, double_sided = false, shadow = false, outline = false;
    noveltea::Vec3 shadow_direction{0, 0, -1};
    bool visible = true;
};

// Draws both and compares every pixel, so light, shadow and outline have to follow the shape.
void check_deformed_plane(const DeformedPlaneCase& plane_case)
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    fixture.sprite_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                   bgfx::copy(plane_case.texel.data(), 4));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    struct Texture2D {
        bgfx::TextureHandle handle;
        ~Texture2D() { bgfx::destroy(handle); }
    };
    // Leans along both tangent axes, so a wrong axis or handedness changes the light.
    const Texture2D normal_map{bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                     bgfx::copy("\xc0\xa8\xdc\xff", 4))};
    REQUIRE(bgfx::isValid(normal_map.handle));
    ShaderMaterialProject materials;
    bind_blend_pbr(fixture, materials, plane_case.outline ? "mtoon" : "pbr",
                   MaterialAlphaMode::Opaque, BGFX_INVALID_HANDLE, normal_map.handle);
    materials.materials.front().double_sided = plane_case.double_sided;
    const Rect viewport{0, 0, blend_size, blend_size};
    const auto camera =
        camera_matrices(CameraProjection{Orthographic3D{4, 0.1f, 100}}, identity_matrix, viewport);
    REQUIRE(camera);
    const auto [width, height] = deformed_plane_size;
    const bool shadow = plane_case.shadow;
    const auto draw = [&](bool deformed) {
        WorldMeshBatch mesh{*camera, {}};
        mesh.tone_mapping = ToneMapping::None;
        Light light;
        light.kind = LightKind::Directional;
        light.cast_shadows = shadow;
        light.shadow_resolution = 1024;
        light.shadow_extent = 8;
        light.shadow_far = 50;
        const Vec3 direction = shadow ? plane_case.shadow_direction : Vec3{-.48f, -.36f, -.8f};
        mesh.lighting.direct.push_back(
            {StageOccurrenceId::from_number(9), light, {1, 1, 1}, {0, 0, 5}, direction});
        const auto material = [](WorldMeshCommand& command) {
            command.color = {1, 1, 1, 1};
            command.primitive_mesh = true;
            command.material_binding.emplace().material = noveltea::MaterialId("blend-pbr");
        };
        if (shadow) {
            auto& receiver = mesh.commands.emplace_back(
                WorldMeshCommand{.shape = Rect{-2, -2, 4, 4}, .surface_source = std::nullopt});
            material(receiver);
            receiver.shadows.receive = true;
            receiver.world[14] = -3;
        }
        WorldMeshCommand plane{.shape = Rect{-width / 2, -height / 2, width, height},
                               .surface_source = std::nullopt};
        material(plane);
        plane.grid = plane_case.grid;
        // A caster behind the camera shows only its shadow.
        plane.world[14] = shadow ? 2.f : -2.f;
        plane.world[12] = plane_case.x;
        plane.shadows.cast = shadow;
        plane.shadows.receive = false;
        if (plane_case.turned)
            plane.world[0] = plane.world[10] = -1;
        if (plane_case.outline)
            plane.material_binding->material_uniform_overrides = {
                {"u_mtoonPipeline", std::array<float, 4>{0, 0, 1, .05f}},
                {"u_mtoonOutlineColor", std::array<float, 4>{0, 0, 1, 0}}};
        if (deformed) {
            const auto sample =
                sample_deformation(plane_case.deformation, {width, height}, 0, true);
            plane.deformation = DeformationDraw{.weighted = true,
                                                .weights = {fixture.sprite_texture.idx},
                                                .reach = sample.reach,
                                                .transform = sample.transform,
                                                .curve = sample.curve};
        } else {
            plane.world = multiply(plane.world, plane_case.local);
        }
        mesh.commands.push_back(std::move(plane));
        const auto surface = fixture.renderer.allocate_stage_surface(viewport, true);
        REQUIRE(surface);
        StageSurfacePass pass{surface.value(), viewport, mesh};
        REQUIRE(fixture.renderer.validate_stage_surface_passes(std::span(&pass, 1)));
        begin_blend_frame(fixture);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(std::span(&pass, 1)));
        QuadBatch composite;
        composite.draw({.rect = viewport, .surface_source = pass.target->surface});
        fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
        std::vector<Rgba> pixels;
        for (int y = 0; y < blend_size; ++y)
            for (int x = 0; x < blend_size; ++x)
                pixels.push_back(canvas_pixel(fixture, x, y));
        return pixels;
    };
    const auto expected = draw(false), actual = draw(true);
    const auto differs = [](const Rgba& a, const Rgba& b) {
        double worst = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            worst = std::max(worst, std::abs(a[i] - b[i]));
        return worst > 3 / 255.0;
    };
    std::size_t covered = 0, wrong = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        covered += differs(expected[i], expected.front());
        wrong += differs(expected[i], actual[i]);
    }
    CAPTURE(covered);
    if (plane_case.visible)
        CHECK(covered > 500);
    else
        CHECK(covered == 0);
    // Rasterization may round some of the edge differently.
    CHECK(wrong < 40);
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}
} // namespace

TEST_CASE("A World weighted transform looks like the same transform of the whole plane",
          "[gpu][spatial][deformation][shadow]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    const float mirror = GENERATE(1.f, -1.f);
    const bool turned = GENERATE(false, true);
    const bool double_sided = GENERATE(false, true);
    bool shadow = false, outline = false;
    SECTION("lit with a normal map") {}
    SECTION("shadow") { shadow = true; }
#if NOVELTEA_ENABLE_MODEL_VRM
    SECTION("MToon outline") { outline = true; }
#endif
    CAPTURE(mirror, turned, double_sided);
    constexpr float angle = 30;
    const Vec2 move{.4f, .3f}, scale{mirror * .8f, 1.3f};
    WeightedTransformDeformation slots;
    slots.slots[0] = WeightedTransformSlot{.translation = move, .scale = scale, .rotation = angle};
    // Never weighted here, so it must not show.
    slots.slots[1] = WeightedTransformSlot{.translation = {5, 5}};
    const float c = std::cos(angle * std::numbers::pi_v<float> / 180);
    const float s = std::sin(angle * std::numbers::pi_v<float> / 180);
    auto local = identity_matrix;
    local[0] = c * scale.x;
    local[1] = s * scale.x;
    local[4] = -s * scale.y;
    local[5] = c * scale.y;
    local[12] = move.x;
    local[13] = move.y;
    // Single-sided planes show and cast from the front only. The hull shows from behind.
    check_deformed_plane({.deformation = {.behavior = slots},
                          .local = local,
                          .turned = turned,
                          .double_sided = double_sided,
                          .shadow = shadow,
                          .outline = outline,
                          .visible = !turned || double_sided || outline});
}

TEST_CASE("World planes bend, wave and shift out of their plane like a moved plane",
          "[gpu][spatial][deformation][shadow]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    const auto [width, height] = deformed_plane_size;
    // The right edge moves to (x, z) while the left edge stays.
    const auto hinged = [&](float x, float z) {
        const float length = std::hypot(x, z);
        auto local = identity_matrix;
        local[0] = x / width;
        local[2] = z / width;
        local[8] = -z / length;
        local[10] = x / length;
        local[12] = x / 2 - width / 2;
        local[14] = z / 2;
        return local;
    };
    const auto shifted = [](float x, float y, float z) {
        auto local = identity_matrix;
        local[12] = x;
        local[13] = y;
        local[14] = z;
        return local;
    };
    const float side = GENERATE(1.f, -1.f);
    // Camera with light, shadow, and MToon outline.
    const int pass = GENERATE(0, 1, 2);
    DeformedPlaneCase plane_case{.deformation = {}, .local = identity_matrix};
    // One cell puts vertices only on the edges, where the hinge is exact.
    SECTION("bend")
    {
        plane_case.grid = {1, 1};
        plane_case.deformation = {
            .behavior = BendDeformation{
                .axis = {1, 0}, .pivot = {0, .5f}, .angle = side * 50, .falloff = 3, .tilt = 90}};
        const float turn = side * 50 * std::numbers::pi_v<float> / 180;
        plane_case.local = hinged(width * std::cos(turn), width * std::sin(turn));
    }
    SECTION("wave")
    {
        // The edges are an eighth of a cycle either side of the phase.
        plane_case.grid = {1, 1};
        plane_case.deformation = {
            .behavior = WaveDeformation{
                .amplitude = .7f, .wavelength = 4 * width, .phase = side * 45, .tilt = 90}};
        // They run from 0 to 1, or from -1 to 0.
        plane_case.local = hinged(width, .7f);
        if (side < 0)
            plane_case.local[14] -= .7f;
    }
    SECTION("expand")
    {
        plane_case.deformation = {
            .behavior = ExpandDeformation{.pivot = {0, 1}, .scale = {1.5f, 1 + side * .25f}}};
        plane_case.local[0] = 1.5f;
        plane_case.local[5] = 1 + side * .25f;
        plane_case.local[12] = width * .25f;
        plane_case.local[13] = height * side * .125f;
    }
    SECTION("displacement map")
    {
        plane_case.deformation = {
            .behavior = DisplacementMapDeformation{.amplitude = {.4f, .3f}, .depth = side * .8f}};
        plane_case.texel = {255, 0, 255, 0};
        plane_case.local = shifted(.4f, -.3f, side * .8f);
    }
    SECTION("displacement map brings a plane in from outside the camera")
    {
        plane_case.x = -side * 4;
        plane_case.deformation = {.behavior = DisplacementMapDeformation{.amplitude = {side * 4, 0},
                                                                         .channels = {1, 0, 2}}};
        plane_case.texel = {0, 255, 0, 255};
        plane_case.local = shifted(side * 4, 0, 0);
    }
    if (pass == 1) {
        // Slanted light moves the shadow sideways when the caster moves toward it.
        plane_case.shadow = true;
        plane_case.x += 1;
        plane_case.shadow_direction = {-.28f, 0, -.96f};
    } else if (pass == 2) {
#if NOVELTEA_ENABLE_MODEL_VRM
        plane_case.outline = plane_case.turned = true;
        // A turned plane moves the other way.
        plane_case.x = -plane_case.x;
#else
        // SKIP throws, which ends this no-exceptions program.
        SUCCEED("MToon is not built");
        return;
#endif
    }
    CAPTURE(side, pass);
    check_deformed_plane(plane_case);
}

TEST_CASE("Weighted deformation needs sixteen samplers and vertex texture access",
          "[render][deformation]")
{
    using noveltea::bgfx_backend::GeometrySubmission;
    bgfx::Caps caps{};
    caps.rendererType = bgfx::RendererType::Metal;
    caps.limits.maxTextureSamplers = 16;
    caps.formats[bgfx::TextureFormat::RGBA8] =
        BGFX_CAPS_FORMAT_TEXTURE_2D | BGFX_CAPS_FORMAT_TEXTURE_VERTEX;
    CHECK(GeometrySubmission::supports_deformation_weights(caps));
    caps.limits.maxTextureSamplers = 15;
    CHECK_FALSE(GeometrySubmission::supports_deformation_weights(caps));
    caps.limits.maxTextureSamplers = 16;
    caps.formats[bgfx::TextureFormat::RGBA8] = BGFX_CAPS_FORMAT_TEXTURE_2D;
    CHECK_FALSE(GeometrySubmission::supports_deformation_weights(caps));
    // The GL profiles guarantee access that the backend does not report.
    caps.rendererType = bgfx::RendererType::OpenGLES;
    CHECK(GeometrySubmission::supports_deformation_weights(caps));
}

TEST_CASE("World Sway keeps one shape in every shading path, with its mask, shadows and outline",
          "[gpu][spatial][deformation][mtoon]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using Influence = stage_node_registry::InfluenceChannel;
    const bool mirrored = GENERATE(false, true);
    const bool masked = GENERATE(false, true);
    std::string preset;
    bool primitive_mesh = true, surface_source = false, shadows = false, outline = false;
#if NOVELTEA_ENABLE_MODEL_VRM
    // Every sampler stage is in use: base, MToon, mask, three shadow maps and the weights.
    SECTION("MToon with three shadow maps")
    {
        preset = "mtoon";
        shadows = true;
    }
    SECTION("MToon outline")
    {
        preset = "mtoon";
        shadows = outline = true;
    }
#endif
    SECTION("primitive Mesh") {}
    SECTION("display Mesh") { primitive_mesh = false; }
    SECTION("live surface") { surface_source = true; }
    SECTION("PBR") { preset = "pbr"; }
    SECTION("PBR with three shadow maps")
    {
        preset = "pbr";
        shadows = true;
    }
    SECTION("toon with three shadow maps")
    {
        preset = "toon";
        shadows = true;
    }
    CAPTURE(preset, shadows, mirrored, masked);
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    const MaskTexture image;
    // Red moves fully, green halfway and blue not at all.
    fixture.sprite_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                   bgfx::copy("\xff\x80\x00\xff", 4));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    ShaderMaterialProject materials;
    if (!preset.empty()) {
        bind_blend_pbr(fixture, materials, preset);
        materials.materials.front().shader_output = MaterialShaderOutput::SdrAndLinearHdr;
    }
    const Rect viewport{0, 0, blend_size, blend_size};
    const auto camera =
        camera_matrices(CameraProjection{Orthographic3D{4, 0.1f, 100}}, identity_matrix, viewport);
    REQUIRE(camera);
    WorldMeshBatch mesh{*camera, {}};
    mesh.tone_mapping = ToneMapping::None;
    std::optional<StageSurfacePass> producer;
    if (surface_source) {
        auto lease = fixture.renderer.allocate_stage_surface(viewport);
        REQUIRE(lease);
        QuadBatch content;
        content.draw_colored_quad(viewport, {.8f, .3f, .1f, .5f});
        producer = StageSurfacePass{std::move(lease).value(), viewport, std::move(content)};
    }
    constexpr float width = .8f, still_left = 1.f, left = -1.6f;
    const auto place = [&](float x) -> WorldMeshCommand& {
        auto& command =
            mesh.commands.emplace_back(WorldMeshCommand{.shape = Rect{x, -1, width, 2},
                                                        .color = {.8f, .3f, .1f, .5f},
                                                        .transparent = true,
                                                        .surface_source = std::nullopt});
        command.world[14] = -3;
        if (mirrored)
            command.world[0] = -1;
        command.grid = GridSize{4, 32};
        command.primitive_mesh = primitive_mesh;
        if (producer) {
            command.color = {1, 1, 1, 1};
            command.surface_source = producer->target->surface;
        }
        if (!preset.empty()) {
            command.color = {1, 1, 1, 1};
            command.material_binding.emplace().material = noveltea::MaterialId("blend-pbr");
            command.shadows.receive = shadows;
        }
        if (outline) {
            // Turned away, so only the hull shows.
            command.world[0] = -command.world[0];
            command.world[10] = -1;
            command.material_binding->material_uniform_overrides = {
                {"u_mtoonPipeline", std::array<float, 4>{0, 0, 1, .05f}},
                {"u_mtoonOutlineColor", std::array<float, 4>{0, 0, 1, 0}}};
        }
        return command;
    };
    place(still_left);
    auto& swaying = place(left);
    swaying.deformation = DeformationDraw{.weighted = true,
                                          .weights = {fixture.sprite_texture.idx},
                                          .channel = Influence::g,
                                          .offset = {1, 0},
                                          .reach = {1, 0},
                                          .lever = {0, 1, 0}};
    if (masked)
        swaying.visual_mask = VisualMaskDraw{.texture = {image.handle.idx},
                                             .u = {1, 0, 0},
                                             .v = {0, 1, 0},
                                             .channel = stage_node_registry::VisualMaskChannel::b};
    if (shadows) {
        for (std::uint64_t light = 1; light <= 3; ++light) {
            Light sun;
            sun.kind = LightKind::Directional;
            sun.cast_shadows = true;
            sun.shadow_resolution = 64;
            sun.shadow_extent = 8;
            mesh.lighting.direct.push_back(
                {StageOccurrenceId::from_number(light), sun, {.05f, .05f, .05f}, {}, {0, 0, -1}});
        }
        WorldMeshCommand caster{
            .shape = Rect{-2, -2, .1f, .1f}, .color = {0, 0, 0, 1}, .surface_source = std::nullopt};
        caster.world[14] = -6;
        caster.shadows.cast = true;
        mesh.commands.push_back(std::move(caster));
    }
    const auto surface = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(surface);
    std::vector<StageSurfacePass> passes;
    if (producer)
        passes.push_back(*producer);
    // The same commands and Material feed an HDR output and its SDR sibling in one frame.
    const auto hdr_surface = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(hdr_surface);
    StageSurfaceEffect effect;
    effect.requested_pipeline = ColorPipeline::Hdr;
    effect.scratch_format = RenderSurfaceFormat::Rgba16f;
    effect.tone_mapping = ToneMapping::None;
    passes.push_back({hdr_surface.value(), viewport, mesh, effect});
    passes.push_back({surface.value(), viewport, mesh});
    REQUIRE(fixture.renderer.validate_stage_surface_passes(passes));
    const auto render = [&](const RenderSurfaceLease& shown) {
        begin_blend_frame(fixture);
        const auto outlines = fixture.renderer.spatial_render_counters().mtoon_outline_submissions;
        REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
        CHECK(fixture.renderer.spatial_render_counters().mtoon_outline_submissions - outlines ==
              (outline ? 4u : 0u));
        QuadBatch composite;
        composite.draw({.rect = viewport, .surface_source = shown->surface});
        fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
    };
    const auto column = [&](float x) {
        return static_cast<int>(((mirrored != outline ? -x : x) + 2) * 32);
    };
    std::vector<std::array<std::uint8_t, 4>> sdr_pixels;
    for (const auto& shown : {surface.value(), hdr_surface.value()}) {
        const bool hdr = shown == hdr_surface.value();
        CAPTURE(hdr);
        render(shown);
        for (const float v : {.2f, .45f, .55f, .9f}) {
            const int y = 32 + static_cast<int>(v * 64);
            const float moved = left + width * v * v * 128 / 255;
            for (const float u : {.2f, .8f}) {
                CAPTURE(u, v);
                auto expected = canvas_pixel(fixture, column(still_left + u * width), y);
                CHECK(expected[3] > .4);
                CHECK(expected[0] + expected[1] + expected[2] > .1);
                if (masked)
                    for (auto& value : expected)
                        value *=
                            mask_channels[2][static_cast<std::size_t>(v > .5f) * 2 + (u > .5f)] /
                            255.0;
                check_pixel(fixture, column(moved + u * width), y, expected);
            }
            check_pixel(fixture, column(moved - .1f), y, {});
            check_pixel(fixture, column(moved + width + .1f), y, {});
        }
        if (!hdr) {
            sdr_pixels = fixture.pixels;
            continue;
        }
        // One layer over nothing resolves to its SDR color, with the same silhouette.
        int difference = 0;
        for (std::size_t pixel = 0; pixel < sdr_pixels.size(); ++pixel)
            for (std::size_t channel = 0; channel < 4; ++channel)
                difference = std::max(difference, std::abs(int(sdr_pixels[pixel][channel]) -
                                                           int(fixture.pixels[pixel][channel])));
        CHECK(difference <= 3);
    }

    const auto rejection = [&](auto change) {
        auto invalid = passes;
        change(std::get<WorldMeshBatch>(invalid.back().content).commands[1]);
        const auto result = fixture.renderer.validate_stage_surface_passes(invalid);
        return result ? std::string{} : result.error().front().code;
    };
    CHECK(rejection([](auto& command) { command.deformation->weights = {}; }) ==
          "stage.deformation_weights_missing");
    CHECK(rejection([](auto& command) { command.grid.reset(); }) ==
          "stage.deformation_grid_missing");
    CHECK(rejection([](auto& command) { command.shape = InputBox{{0, 0, 0}, {1, 1, 1}}; }) ==
          "stage.deformation_grid_missing");
    if (!preset.empty()) {
        auto& vertex = materials.shaders.front().stages.front();
        vertex.compiled = {noveltea::ShaderCompiledBinaryRef::trusted_system(
            fixture.renderer.active_shader_variant(), std::string("system:/shaders/bgfx/") +
                                                          fixture.renderer.active_shader_variant() +
                                                          "/world_mesh.vs.bin")};
        CHECK(rejection([](auto&) {}) == "stage.deformation_custom_vertex");
    }
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("World Sway casts its displaced shape beside skinned Models",
          "[gpu][spatial][deformation][shadow]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    using Influence = stage_node_registry::InfluenceChannel;
    bool seen = false, spot = false, cutout = false, blended = false;
    SECTION("in the camera") { seen = true; }
    SECTION("directional shadow") {}
    SECTION("spot shadow") { spot = true; }
    SECTION("alpha-tested shadow") { cutout = true; }
    SECTION("blended planes never cast") { blended = true; }
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    fixture.sprite_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                   bgfx::copy("\xff\x80\x00\xff", 4));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    struct Resources {
        bgfx::VertexBufferHandle vertices;
        bgfx::IndexBufferHandle indices;
        bgfx::TextureHandle cutout;
        ~Resources()
        {
            bgfx::destroy(vertices);
            bgfx::destroy(indices);
            bgfx::destroy(cutout);
        }
    };
    std::vector<PreparedModelVertex> quad(4);
    for (std::size_t i = 0; i < quad.size(); ++i) {
        quad[i].position = {i == 1 || i == 2 ? .5f : 0.f, i > 1 ? 1.f : 0.f, 0};
        quad[i].normal = {0, 0, 1};
    }
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    // Opaque on the left half of the artwork only.
    std::vector<std::uint8_t> texels(64 * 64 * 4, 255);
    for (std::size_t i = 0; i < 64 * 64; ++i)
        texels[i * 4 + 3] = i % 64 < 32 ? 255 : 0;
    const Resources resources{
        bgfx::createVertexBuffer(
            bgfx::copy(quad.data(), static_cast<std::uint32_t>(quad.size() * sizeof(quad[0]))),
            engine_3d_vertex_layout()),
        bgfx::createIndexBuffer(bgfx::copy(indices, sizeof(indices))),
        bgfx::createTexture2D(
            64, 64, false, 1, bgfx::TextureFormat::RGBA8, 0,
            bgfx::copy(texels.data(), static_cast<std::uint32_t>(texels.size())))};
    REQUIRE(bgfx::isValid(resources.vertices));
    REQUIRE(bgfx::isValid(resources.indices));
    REQUIRE(bgfx::isValid(resources.cutout));
    ShaderMaterialProject materials;
    bind_blend_pbr(fixture, materials, "pbr",
                   cutout ? MaterialAlphaMode::Mask : MaterialAlphaMode::Opaque, resources.cutout);
    const Rect viewport{0, 0, blend_size, blend_size};
    const auto camera =
        camera_matrices(CameraProjection{Orthographic3D{4, 0.1f, 100}}, identity_matrix, viewport);
    REQUIRE(camera);
    WorldMeshBatch mesh{*camera, {}};
    mesh.tone_mapping = ToneMapping::None;
    WorldMeshCommand receiver{.shape = Rect{-2, -2, 4, 4},
                              .uv = {0, 0, .25f, 1},
                              .color = {1, 1, 1, 1},
                              .surface_source = std::nullopt};
    receiver.world[14] = -3;
    receiver.primitive_mesh = true;
    receiver.material_binding.emplace().material = noveltea::MaterialId("blend-pbr");
    receiver.shadows.receive = !seen;
    mesh.commands.push_back(receiver);
    // Behind the camera only the shadow shows. A spot doubles the casters' size on the receiver.
    const auto add = [&](WorldMeshCommand command) {
        command.color = {1, 1, 1, 1};
        command.world[14] = seen ? -2.f : 2.f;
        if (spot)
            command.world[0] = command.world[5] = .5f;
        command.shadows.cast = !seen;
        mesh.commands.push_back(std::move(command));
    };
    const auto swaying = [&](float x, float width, float offset, Influence channel) {
        WorldMeshCommand command{.shape = Rect{x, -1, width, 2}, .surface_source = std::nullopt};
        command.grid = GridSize{4, 32};
        command.primitive_mesh = true;
        command.transparent = blended;
        if (cutout)
            command.material_binding.emplace().material = noveltea::MaterialId("blend-pbr");
        command.deformation = DeformationDraw{.weighted = true,
                                              .weights = {fixture.sprite_texture.idx},
                                              .channel = channel,
                                              .offset = {offset / width, 0},
                                              .reach = {offset / width, 0},
                                              .lever = {0, 1, 0}};
        add(std::move(command));
    };
    const auto skinned = [&](std::uint64_t occurrence, float y, float shift) {
        WorldMeshCommand command{.shape = InputBox{{0, 0, 0}, {.5f, 1, .1f}},
                                 .surface_source = std::nullopt};
        command.model = ModelDrawBuffers{resources.vertices.idx,
                                         resources.indices.idx,
                                         ModelAlphaMode::Opaque,
                                         .5f,
                                         true,
                                         {0, 0, 1, 1},
                                         0};
        command.model->occurrence = occurrence;
        command.model->skin = 0;
        auto joint = identity_matrix;
        joint[12] = shift;
        joint[13] = y;
        command.model->skin_matrices =
            std::make_shared<const std::vector<Mat4>>(std::vector<Mat4>{joint});
        add(std::move(command));
    };
    // Both kinds own stage 15 in turn, each with its own data.
    swaying(-1.8f, .8f, .6f, Influence::r);
    skinned(1, .3f, .2f);
    swaying(.9f, .6f, .6f, Influence::g);
    skinned(2, -1.3f, -.1f);
    if (!seen) {
        Light light;
        light.kind = spot ? LightKind::Spot : LightKind::Directional;
        light.cast_shadows = true;
        light.shadow_resolution = 1024;
        light.shadow_extent = 4;
        light.shadow_far = 50;
        light.range = 100;
        light.inner_cone_angle_deg = light.outer_cone_angle_deg = 40;
        const float radiance = spot ? 100.f : 1.f;
        mesh.lighting.direct.push_back({StageOccurrenceId::from_number(9),
                                        light,
                                        {radiance, radiance, radiance},
                                        {0, 0, spot ? 7.f : 5.f},
                                        {0, 0, -1}});
    }
    const auto surface = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(surface);
    StageSurfacePass pass{surface.value(), viewport, mesh};
    REQUIRE(fixture.renderer.validate_stage_surface_passes(std::span(&pass, 1)));
    begin_blend_frame(fixture);
    REQUIRE(fixture.renderer.draw_stage_surface_passes(std::span(&pass, 1)));
    QuadBatch composite;
    composite.draw({.rect = viewport, .surface_source = pass.target->surface});
    fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
    read_blend_pixels(fixture);
    const auto red = [&](float x, float y) {
        return canvas_pixel(fixture, static_cast<int>((x + 2) * 32),
                            static_cast<int>((2 - y) * 32))[0];
    };
    const double open = red(-1.9f, 1.9f);
    const auto covers = [&](float x, float y) { return std::abs(red(x, y) - open) > .1; };
    for (const float y : {.8f, 0.f, -.9f}) {
        const float v = (1 - y) / 2;
        for (const auto [x, width, offset] :
             {std::array{-1.8f, .8f, .6f}, std::array{.9f, .6f, .6f * 128 / 255}}) {
            const float moved = x + offset * v * v;
            CAPTURE(x, y);
            CHECK_FALSE(covers(moved - .1f, y));
            CHECK(covers(moved + .1f, y) == !blended);
            CHECK(covers(moved + width - .1f, y) == (!blended && !cutout));
            CHECK_FALSE(covers(moved + width + .1f, y));
        }
    }
    for (const auto [x, y] : {std::array{.2f, .3f}, std::array{-.1f, -1.3f}}) {
        CAPTURE(x, y);
        CHECK_FALSE(covers(x - .08f, y + .5f));
        CHECK(covers(x + .1f, y + .5f));
        CHECK(covers(x + .4f, y + .5f));
        CHECK_FALSE(covers(x + .58f, y + .5f));
    }
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("World draws ask for the samplers their programs declare", "[render][deformation]")
{
    using namespace noveltea;
    using bgfx_backend::required_world_samplers;
    WorldMeshCommand plane{.shape = Rect{0, 0, 1, 1}, .surface_source = std::nullopt};
    CHECK(required_world_samplers(plane, nullptr, "glsl-330") == 1);
    plane.emission.emplace();
    CHECK(required_world_samplers(plane, nullptr, "glsl-330") == 14);
    plane.visual_mask.emplace();
    CHECK(required_world_samplers(plane, nullptr, "glsl-330") == 15);
    // No shadow is involved in any of these.
    auto swaying = plane;
    swaying.deformation.emplace();
    CHECK(required_world_samplers(swaying, nullptr, "glsl-330") == 16);
    auto shaded = plane;
    shaded.primitive_mesh = true;
    CHECK(required_world_samplers(shaded, nullptr, "glsl-330") == 16);
    shaded.surface_source.emplace();
    CHECK(required_world_samplers(shaded, nullptr, "glsl-330") == 15);
    auto model = plane;
    model.model = ModelDrawBuffers{};
    CHECK(required_world_samplers(model, nullptr, "glsl-330") == 16);
}

TEST_CASE("World Visual Masks cover every engine shading path with and without shadows",
          "[gpu][spatial][compositing][visual-mask]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    using Channel = stage_node_registry::VisualMaskChannel;
    std::string preset;
    bool primitive_mesh = true, surface_source = false, box = false, shadows = false;
    SECTION("World Visual") { primitive_mesh = false; }
    SECTION("primitive Mesh") {}
    SECTION("primitive box Mesh") { box = true; }
    SECTION("live surface") { surface_source = true; }
    SECTION("transparent PBR") { preset = "pbr"; }
    SECTION("transparent PBR with three shadow maps")
    {
        preset = "pbr";
        shadows = true;
    }
    SECTION("toon") { preset = "toon"; }
    SECTION("toon with three shadow maps")
    {
        preset = "toon";
        shadows = true;
    }
#if NOVELTEA_ENABLE_MODEL_VRM
    SECTION("MToon") { preset = "mtoon"; }
    SECTION("MToon with three shadow maps")
    {
        preset = "mtoon";
        shadows = true;
    }
#endif
    CAPTURE(preset, shadows);
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    const MaskTexture image;
    ShaderMaterialProject materials;
    if (!preset.empty())
        bind_blend_pbr(fixture, materials, preset);
    const Rect viewport{0, 0, blend_size, blend_size};
    const auto camera =
        camera_matrices(CameraProjection{Orthographic3D{4, 0.1f, 100}}, identity_matrix, viewport);
    REQUIRE(camera);

    // Left column: plain. Right column: masked by artwork UV, then by Node-local position.
    WorldMeshBatch mesh{*camera, {}};
    mesh.tone_mapping = ToneMapping::None;
    std::optional<StageSurfacePass> producer;
    if (surface_source) {
        auto lease = fixture.renderer.allocate_stage_surface(viewport);
        REQUIRE(lease);
        QuadBatch content;
        content.draw_colored_quad(viewport, {.8f, .3f, .1f, .5f});
        producer = StageSurfacePass{std::move(lease).value(), viewport, std::move(content)};
    }
    // A Node moved and scaled away from its local origin.
    auto world = identity_matrix;
    world[0] = world[5] = 2;
    world[14] = -3;
    // Local position rows for bounds 0..1 (x) by -1..0 or 0..1 (y): u = x, v = top - y.
    const auto place = [&](std::size_t row, std::size_t column) {
        const Rect shape{column ? 0.f : -1.f, row ? -1.f : 0.f, 1, 1};
        WorldMeshCommand command{.shape = shape,
                                 .world = world,
                                 .color = {.8f, .3f, .1f, .5f},
                                 .transparent = true,
                                 .surface_source = std::nullopt};
        if (box)
            command.shape = InputBox{{shape.x, shape.y, -.1f}, {shape.x + 1, shape.y + 1, 0}};
        command.primitive_mesh = primitive_mesh;
        if (producer) {
            command.color = {1, 1, 1, 1};
            command.surface_source = producer->target->surface;
        }
        if (!preset.empty()) {
            command.color = {1, 1, 1, 1};
            command.material_binding.emplace().material = noveltea::MaterialId("blend-pbr");
            command.shadows.receive = shadows;
        }
        if (column) {
            VisualMaskDraw mask{.texture = {image.handle.idx},
                                .u = {1, 0, 0},
                                .v = {0, 1, 0},
                                .channel = Channel::b};
            if (row) {
                mask.from_position = true;
                mask.v = {0, -1, 0};
            }
            command.visual_mask = mask;
        }
        mesh.commands.push_back(std::move(command));
    };
    for (std::size_t row = 0; row < 2; ++row)
        for (std::size_t column = 0; column < 2; ++column)
            place(row, column);
    if (shadows)
        for (std::uint64_t light = 1; light <= 3; ++light) {
            Light sun;
            sun.kind = LightKind::Directional;
            sun.cast_shadows = true;
            sun.shadow_resolution = 64;
            sun.shadow_extent = 8;
            mesh.lighting.direct.push_back(
                {StageOccurrenceId::from_number(light), sun, {.05f, .05f, .05f}, {}, {0, 0, -1}});
        }
    if (shadows) {
        // Behind the draws, so the maps are filled without shading them.
        auto far = identity_matrix;
        far[14] = -6;
        WorldMeshCommand caster{.shape = Rect{-2, -2, .1f, .1f},
                                .world = far,
                                .color = {0, 0, 0, 1},
                                .surface_source = std::nullopt};
        caster.shadows.cast = true;
        mesh.commands.push_back(std::move(caster));
    }
    const auto surface = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(surface);
    std::vector<StageSurfacePass> passes;
    if (producer)
        passes.push_back(*producer);
    passes.push_back({surface.value(), viewport, mesh});
    REQUIRE(fixture.renderer.validate_stage_surface_passes(passes));
    begin_blend_frame(fixture);
    const auto before = fixture.renderer.spatial_render_counters().passes;
    REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
    CHECK(fixture.renderer.spatial_render_counters().passes - before ==
          1u + (producer ? 1u : 0u) + (shadows ? 3u : 0u));
    QuadBatch composite;
    composite.draw({.rect = viewport, .surface_source = surface.value()->surface});
    fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
    read_blend_pixels(fixture);
    for (int row = 0; row < 2; ++row)
        for (int quadrant = 0; quadrant < 4; ++quadrant) {
            CAPTURE(row, quadrant);
            const int x = 16 + quadrant % 2 * 32, y = row * 64 + 16 + quadrant / 2 * 32;
            auto expected = canvas_pixel(fixture, x, y);
            CHECK(expected[3] > .4);
            CHECK(expected[0] + expected[1] > .1);
            const auto coverage = [](int cell) {
                return mask_channels[2][static_cast<std::size_t>(cell)] / 255.0;
            };
            double factor = coverage(quadrant);
            if (box) {
                // Front and back faces both blend. Back-face artwork UVs run the other way.
                const double back = coverage(row ? quadrant : quadrant ^ 1);
                factor = (1 - (1 - .5 * factor) * (1 - .5 * back)) / .75;
            }
            for (auto& value : expected)
                value *= factor;
            check_pixel(fixture, x + 64, y, expected);
        }
    // A mask whose image is not resident is refused, never drawn unmasked.
    std::get<WorldMeshBatch>(passes.back().content).commands[1].visual_mask->texture = {};
    const auto missing = fixture.renderer.validate_stage_surface_passes(passes);
    REQUIRE_FALSE(missing);
    CHECK(missing.error().front().code == "stage.visual_mask_missing");
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("World Mesh Material and Visual draws combine every Blend Mode",
          "[gpu][spatial][blend-mode]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    constexpr auto size = blend_size;
    const Rect viewport{0, 0, size, size};
    bool primitive_mesh = false, material_mesh = false;
    SECTION("World Visual") {}
    SECTION("transparent Mesh") { primitive_mesh = true; }
    SECTION("Mesh with a blended Engine3D Material") { primitive_mesh = material_mesh = true; }

    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    ShaderMaterialProject materials;
    const noveltea::MaterialId material_id("blend-pbr");
    if (material_mesh)
        bind_blend_pbr(fixture, materials);

    const auto camera =
        camera_matrices(CameraProjection{Orthographic3D{4, 0.1f, 100}}, identity_matrix, viewport);
    REQUIRE(camera);
    const auto at = [](float z) {
        auto matrix = identity_matrix;
        matrix[14] = z;
        return matrix;
    };
    // The fifth column carries no source and measures the bare target.
    constexpr std::size_t columns = blend_test_modes.size() + 1;
    const float width = 4.f / columns, height = 4.f / blend_test_alphas.size();
    const auto cell = [&](std::size_t column, std::size_t row) {
        return Rect{-2 + column * width, 2 - (row + 1) * height, width, height};
    };
    WorldMeshBatch mesh{*camera, {}};
    mesh.tone_mapping = ToneMapping::None;
    for (std::size_t row = 1; row < blend_test_alphas.size(); ++row)
        mesh.commands.push_back(
            {.shape = Rect{-2, 2 - (row + 1) * height, 4, height},
             .world = at(-5),
             .color = {.8f, .4f, .2f, static_cast<float>(blend_test_alphas[row])},
             .transparent = blend_test_alphas[row] < 1});
    for (std::size_t row = 0; row < blend_test_alphas.size(); ++row)
        for (std::size_t column = 0; column < blend_test_modes.size(); ++column) {
            WorldMeshCommand command{.shape = cell(column, row),
                                     .world = at(-3),
                                     .color = {.5f, 1, .25f, .5f},
                                     .transparent = true,
                                     .blend_mode = blend_test_modes[column]};
            command.primitive_mesh = primitive_mesh;
            if (material_mesh) {
                command.color = {1, 1, 1, 1};
                command.material_binding.emplace().material = material_id;
            }
            mesh.commands.push_back(std::move(command));
        }
    // An opaque draw keeps its coverage even if a mode reaches it.
    mesh.commands.push_back({.shape = Rect{-2, 1.9f, 4, .1f},
                             .world = at(-2),
                             .color = {1, 0, 0, 1},
                             .blend_mode = StageBlendMode::multiply});
    const auto surface = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(surface);
    const std::vector<StageSurfacePass> passes{{surface.value(), viewport, mesh}};
    REQUIRE(fixture.renderer.validate_stage_surface_passes(passes));
    begin_blend_frame(fixture);
    const auto allocations = fixture.renderer.spatial_render_counters().depth_target_allocations;
    REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
    CHECK(fixture.renderer.spatial_render_counters().depth_target_allocations - allocations == 1);
    QuadBatch composite;
    composite.draw({.rect = viewport, .surface_source = surface.value()->surface});
    fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
    read_blend_pixels(fixture);

    const auto source = blend_cell(fixture, 0, 0, columns);
    CHECK(std::abs(source[3] - 0.5) <= 2.0 / 255.0);
    CHECK(source[1] > 0.2);
    if (!material_mesh)
        check_blend(source, {0.25, 0.5, 0.125, 0.5});
    for (std::size_t row = 0; row < blend_test_alphas.size(); ++row) {
        const auto target = blend_cell(fixture, columns - 1, row, columns);
        CHECK(std::abs(target[3] - blend_test_alphas[row]) <= 2.0 / 255.0);
        for (std::size_t column = 0; column < blend_test_modes.size(); ++column) {
            CAPTURE(row, column);
            check_blend(blend_cell(fixture, column, row, columns),
                        expected_blend(blend_test_modes[column], source, target));
        }
    }
    const auto top = bgfx::getCaps()->originBottomLeft ? blend_size - 2 : 1;
    CHECK(fixture.pixels[top * blend_size + blend_size / 2] ==
          std::array<std::uint8_t, 4>{255, 0, 0, 255});
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

namespace {
// Coverage of the pixel centered at `x + 0.5` by the span [from, to) after a Gaussian of sigma
// radius / 3 cut off at the radius. Written from the specification, one raster pixel per tap.
double blurred_span(double x, double from, double to, double radius)
{
    double sum = 0, total = 0;
    for (int offset = -static_cast<int>(radius); offset <= static_cast<int>(radius); ++offset) {
        const double weight = std::exp(-4.5 * offset * offset / (radius * radius));
        const double at = x + 0.5 + offset;
        total += weight;
        sum += at >= from && at < to ? weight : 0;
    }
    return sum / total;
}

double blurred_rect(double x, double y, noveltea::Rect rect, double radius)
{
    return blurred_span(x, rect.x, rect.x + rect.width, radius) *
           blurred_span(y, rect.y, rect.y + rect.height, radius);
}

Rgba scaled(Rgba color, double amount)
{
    for (auto& channel : color)
        channel *= amount;
    return color;
}

void check_near(const DebugCompositionFixture& fixture, int x, int y, const Rgba& expected,
                double tolerance)
{
    const auto actual = canvas_pixel(fixture, x, y);
    CAPTURE(x, y, actual[0], actual[1], actual[2], actual[3], expected[0], expected[1], expected[2],
            expected[3]);
    for (std::size_t channel = 0; channel < 4; ++channel)
        CHECK(std::abs(actual[channel] - expected[channel]) <= tolerance);
}

CanvasNode blurred_group(std::vector<CanvasNode> children, float radius)
{
    auto group = canvas_node("group");
    group.flatten = true;
    group.attachments.emplace_back(noveltea::core::Compositing{.blur_radius = radius});
    group.children = std::move(children);
    return group;
}
} // namespace

TEST_CASE("Flatten surface blur keeps its footprint across filter scales and transparent edges",
          "[gpu][spatial][compositing][blur]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    CanvasRender render{fixture};
    const Color source{.8f, .4f, .2f, .5f};
    const Rgba shown{.4, .2, .1, .5};
    std::vector<StageSurfaceEffect> effects;
    render.inspect = [&](CanvasOutputComposition& composed) {
        effects.clear();
        for (const auto& pass : composed.passes)
            effects.push_back(pass.effect.value_or(StageSurfaceEffect{}));
    };
    SECTION("grading before blur preserves the mesh and its unpadded displacement")
    {
        auto group = blurred_group({canvas_artwork("marker", {44, 12, 8, 104}, source)}, 12);
        group.flatten_bounds = Rect{16, 16, 64, 96};
        group.grid_mesh = GridMesh{8, 32};
        std::get<Compositing>(group.attachments.front()).color_matrix = grade_matrices.front();
        group.attachments.emplace_back(
            Deformation{.behavior = SwayDeformation{.amplitude = 48, .frequency = 0, .phase = 90}});
        render({group});
        REQUIRE(effects.size() == 1);
        REQUIRE(effects[0].blur);
        REQUIRE(effects[0].blur->shade);
        CHECK_FALSE(effects[0].blur->shade->grid);
        CHECK_FALSE(effects[0].blur->shade->deformation);
        double mass = 0, moment = 0;
        for (int y : {63, 64})
            for (int x = 0; x < 128; ++x) {
                const auto a = canvas_pixel(fixture, x, y)[3];
                mass += a;
                moment += a * (x + .5);
            }
        REQUIRE(mass > 0);
        CHECK(std::abs(moment / mass - (48 + 48 * .25)) < .75);
        return;
    }
    const auto check_blur = [&](Rect rect, double radius, double tolerance) {
        for (int y = 2; y < static_cast<int>(blend_size); y += 9)
            for (int x = 1; x < static_cast<int>(blend_size); x += 7)
                check_near(fixture, x, y, scaled(shown, blurred_rect(x, y, rect, radius)),
                           tolerance);
    };

    SECTION("each side of both resolution thresholds, off center")
    {
        const auto [radius, scale] =
            GENERATE(std::pair{1.f, 1}, std::pair{8.f, 1}, std::pair{8.25f, 2}, std::pair{16.f, 2},
                     std::pair{16.25f, 4}, std::pair{40.f, 4});
        CAPTURE(radius, scale);
        const Rect rect{18, 37, 44, 20};
        render({blurred_group({canvas_artwork("child", rect, source)}, radius)});
        REQUIRE(effects.size() == 1);
        REQUIRE(effects.front().blur);
        CHECK(effects.front().blur->scale == scale);
        CHECK(effects.front().filter_views == 2);
        REQUIRE(effects.front().intermediates.size() == 2);
        check_blur(rect, radius, scale == 1 ? .006 : scale == 2 ? .01 : .015);
        // Nothing is left past the footprint and its last reduced texel.
        const int reach = static_cast<int>(std::ceil(radius)) + 2 * scale;
        for (const auto& [x, y] : {std::pair{40, 57 + reach}, {62 + reach, 47}, {40, 36 - reach}})
            if (x >= 0 && y >= 0 && x < static_cast<int>(blend_size) &&
                y < static_cast<int>(blend_size))
                check_pixel(fixture, x, y, {});
    }
    SECTION("content just outside the output still spreads into it")
    {
        const float radius = GENERATE(8.f, 24.f);
        const bool nested = GENERATE(false, true);
        CAPTURE(radius, nested);
        const Rect rect{-60, 20, 58, 80};
        auto child = canvas_artwork("child", rect, source);
        if (nested) {
            auto inner = canvas_node("inner");
            inner.flatten = true;
            inner.children = {child};
            child = inner;
        }
        render({blurred_group({child}, radius)});
        check_blur(rect, radius, .015);
        CHECK(canvas_pixel(fixture, 0, 60)[3] > .05);
    }
    SECTION("a bounded group cuts its content, then blurs in its own scaled frame")
    {
        const float radius = GENERATE(4.f, 6.f);
        auto group =
            blurred_group({canvas_artwork("child", {-100, -100, 200, 200}, source)}, radius);
        group.flatten_bounds = Rect{-10, -8, 20, 16};
        group.transform = {.position = {64, 60, 0}, .scale = {2, 2, 1}};
        render({group});
        // The projected radius picks the scale. Poses can change it, so full size is reserved.
        CHECK(effects.front().blur->scale == (radius == 4.f ? 1 : 2));
        CHECK(effects.front().intermediates.front().width >= blend_size);
        check_blur({44, 44, 40, 32}, 2 * radius, .02);
    }
    SECTION("a group Material shades the sharp group once before the blur")
    {
        const bool custom = GENERATE(false, true);
        CAPTURE(custom);
        ShaderMaterialProject materials;
        bind_tone_material(fixture, materials, custom ? "premultiplied_quad" : "quad");
        const Rect rect{18, 37, 44, 20};
        auto group = blurred_group({canvas_artwork("child", rect, source)}, 8);
        group.flatten_material =
            compiled::MaterialApplication{.material = core::MaterialId::create("tone").value()};
        render({group});
        CHECK(effects.front().filter_views == 3);
        REQUIRE(effects.front().blur);
        CHECK(effects.front().blur->shade->material == noveltea::MaterialId("tone"));
        CHECK_FALSE(render.composites.front().material.valid());
        check_blur(rect, 8, .02);
        fixture.renderer.set_shader_material_project(nullptr);
        fixture.assets.clear_supplemental_leases_on_owner();
    }
    SECTION("a desired radius reserves capacity before it leaves zero")
    {
        const Rect rect{18, 37, 44, 20};
        const auto group = blurred_group({canvas_artwork("child", rect, source)}, 0);
        const auto definitions = canvas_definitions({group});
        const StageMountKey mount{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                                  StageMountSlotId::create("main").value()};
        const StageNodeKey key{mount, {{}, {group.id}}};
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(definitions, {{mount, definitions.stages.begin()->first}}));
        StagePresentationBackend backend(render.resources, [&](Rect viewport) {
            return fixture.renderer.allocate_stage_surface(viewport);
        });
        std::uint64_t revision = 0;
        const auto draw = [&](std::optional<double> radius) {
            StageParameterState desired;
            if (radius)
                desired[key] = {{std::string{stage_blur_parameter}, *radius}};
            REQUIRE(occurrences.bind_desired_parameters(desired));
            REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                      PresentationSnapshotRevision::from_number(++revision),
                                      {blend_size, blend_size},
                                      [&](const RealizedStageFrame& frame) {
                                          return fixture.renderer.validate_stage_surface_passes(
                                              compose_canvas_groups(frame.outputs.front()).passes);
                                      }));

            const auto& output = backend.frame()->outputs.front();
            const auto composed = compose_canvas_groups(output);
            REQUIRE(composed.passes.size() == 1);
            begin_blend_frame(fixture);
            REQUIRE(fixture.renderer.draw_stage_surface_passes(composed.passes));
            fixture.renderer.draw_stage_canvas(composed.batch, output.geometry.viewport,
                                               WorldCompositionPass::Ordinary);
            read_blend_pixels(fixture);
            return composed.passes.front().effect.value_or(StageSurfaceEffect{});
        };

        const auto absent = draw({});
        CHECK(absent.filter_views == 0);
        CHECK(absent.intermediates.empty());
        CHECK_FALSE(absent.blur);
        const auto sharp = fixture.pixels;
        const auto passes = fixture.renderer.spatial_render_counters().passes;

        const auto idle = draw(0);
        CHECK(idle.filter_views == 2);
        REQUIRE(idle.intermediates.size() == 2);
        CHECK_FALSE(idle.blur);
        CHECK(fixture.renderer.spatial_render_counters().passes == passes);
        CHECK(fixture.pixels == sharp);

        const auto active = draw(64);
        REQUIRE(active.blur);
        CHECK(active.intermediates == idle.intermediates);
        CHECK(active.filter_views == idle.filter_views);
        check_near(fixture, 14, 47, scaled(shown, blurred_rect(14, 47, rect, 64)), .015);
    }
    SECTION("the grade runs before the blur, and the mask does not move or leak")
    {
        const MaskTexture image;
        render.resources.image = {image.handle.idx};
        const bool local = GENERATE(false, true);
        const float radius = GENERATE(8.f, 20.f);
        CAPTURE(local, radius);
        auto group =
            blurred_group({canvas_artwork("child", {-100, -100, 100, 200}, source)}, radius);
        group.flatten_bounds = Rect{-32, -16, 64, 32};
        group.transform.position = {64, 64, 0};
        auto& effect = std::get<Compositing>(group.attachments.back());
        effect.color_matrix = grade_matrices.back();
        // Shows only the lower right quadrant of the group.
        auto mask = visual_mask(stage_node_registry::VisualMaskChannel::b);
        mask.coverage = stage_node_registry::VisualMaskCoverage::threshold;
        mask.cutoff = .9f;
        if (local)
            mask.coordinates = stage_node_registry::VisualMaskCoordinates::local;
        effect.mask = mask;
        render({group});
        CHECK(effects.front().filter_views == 3);
        const auto graded =
            expected_grade(grade_matrices.back(), {source.r, source.g, source.b, source.a});
        for (int y = 44; y < 90; y += 5)
            for (int x = 30; x < 110; x += 5) {
                const bool visible = x >= 64 && x < 96 && y >= 64 && y < 80;
                check_near(fixture, x, y,
                           visible ? scaled(graded, blurred_rect(x, y, {32, 48, 32, 32}, radius))
                                   : Rgba{},
                           .015);
            }
    }
}

TEST_CASE("Flatten surface blur demand covers the worst reachable radius",
          "[render][render-surface][blur]")
{
    using namespace noveltea;
    const RenderSurfaceExtent surface{101, 50};
    const auto demand = [&](StageBlurRange range, float projection, bool shaded = false) {
        return stage_blur_demand(surface, range, projection, shaded);
    };
    CHECK(stage_blur_scale(8) == 1);
    CHECK(stage_blur_scale(8.01f) == 2);
    CHECK(stage_blur_scale(16) == 2);
    CHECK(stage_blur_scale(16.01f) == 4);
    const auto none = demand({0, 0}, 1);
    CHECK(none.views == 2);
    CHECK(none.effect.intermediates.empty());
    CHECK(none.bytes == 2 * 101 * 50 * 4);
    const auto quarter = demand({20, 64}, 1);
    CHECK(quarter.views == 4);
    CHECK(quarter.leases == 1);
    CHECK(quarter.effect.intermediates == std::vector<RenderSurfaceExtent>{{26, 13}, {26, 13}});
    CHECK(quarter.bytes == 4 * (2 * 101 * 50 + 2 * 26 * 13));
    // A range that crosses thresholds needs its largest intermediates, not its last ones.
    CHECK(demand({10, 64}, 1).effect.intermediates.front() == RenderSurfaceExtent{51, 25});
    for (const auto& full :
         {demand(unbounded_stage_blur, 1), demand({20, 64}, 0), demand({8, 64}, 1)})
        CHECK(full.bytes == 4 * 4 * 101 * 50);
    const auto shaded = demand({20, 20}, 1, true);
    CHECK(shaded.views == 5);
    CHECK(shaded.effect.intermediates == std::vector<RenderSurfaceExtent>{surface, {26, 13}});

    // HDR (RGBA16F) blur doubles every surface byte count to 8 B/px.
    const auto hdr_none =
        stage_blur_demand(surface, {0, 0}, 1, false, RenderSurfaceFormat::Rgba16f);
    CHECK(hdr_none.bytes == 2 * none.bytes);
    CHECK(hdr_none.effect.scratch_format == RenderSurfaceFormat::Rgba16f);
    const auto hdr_quarter =
        stage_blur_demand(surface, {20, 64}, 1, false, RenderSurfaceFormat::Rgba16f);
    CHECK(hdr_quarter.bytes == 2 * quarter.bytes);
    CHECK(hdr_quarter.effect.intermediate_format(0) == RenderSurfaceFormat::Rgba16f);
    CHECK(hdr_quarter.effect.intermediate_format(1) == RenderSurfaceFormat::Rgba16f);
    const auto hdr_shaded =
        stage_blur_demand(surface, {20, 20}, 1, true, RenderSurfaceFormat::Rgba16f);
    CHECK(hdr_shaded.bytes == 2 * shaded.bytes);
}

TEST_CASE("Flatten surface admission limits nesting and blurred groups per output",
          "[gpu][spatial][compositing][blur]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    const auto admit = [&](std::vector<CanvasNode> nodes) {
        ColorResources resources;
        const auto definitions = canvas_definitions(std::move(nodes));
        const PresentationOwner owner =
            ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
        StageOccurrences occurrences;
        REQUIRE(
            occurrences.recompose(definitions, {{{owner, StageMountSlotId::create("main").value()},
                                                 definitions.stages.begin()->first}}));
        StagePresentationBackend backend(resources, [&](Rect viewport) {
            return fixture.renderer.allocate_stage_surface(viewport);
        });
        const auto result =
            backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                              PresentationSnapshotRevision::from_number(1),
                              {blend_size, blend_size}, [&](const RealizedStageFrame& frame) {
                                  return fixture.renderer.validate_stage_surface_passes(
                                      compose_canvas_groups(frame.outputs.front()).passes);
                              });
        if (!result)
            CHECK_FALSE(backend.frame());
        return result ? std::string{} : result.error().front().code;
    };
    const auto artwork = canvas_artwork("child", {10, 10, 60, 60}, {1, 1, 1, 1});
    const auto nested = [&](int depth) {
        auto node = artwork;
        for (int i = 0; i < depth; ++i) {
            auto group = canvas_node("group-" + std::to_string(i));
            group.flatten = true;
            group.children = {std::move(node)};
            node = std::move(group);
        }
        return std::vector{node};
    };
    CHECK(admit(nested(4)).empty());
    CHECK(admit(nested(5)) == "stage.flatten_depth_capacity");
    const auto blurred = [&](int count, bool last_visible) {
        std::vector<CanvasNode> nodes;
        for (int i = 0; i < count; ++i) {
            auto group = blurred_group({artwork}, 12);
            group.id = StageNodeId::create("blur-" + std::to_string(i)).value();
            group.visible = i + 1 < count || last_visible;
            nodes.push_back(std::move(group));
        }
        return nodes;
    };
    CHECK(admit(blurred(4, true)).empty());
    CHECK(admit(blurred(5, true)) == "stage.blur_group_capacity");
    CHECK(admit(blurred(5, false)).empty());
}

// Reused by the assembled compositing certification: every contribution in one image, during a
// transition and after a failed live update.
TEST_CASE("Flatten surface effects combine once and survive Stage transitions and failed updates",
          "[gpu][spatial][compositing][blur]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    ShaderMaterialProject materials;
    bind_tone_material(fixture, materials, "premultiplied_quad");
    fixture.sprite_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                   bgfx::copy("\xff\x80\x00\xff", 4));
    REQUIRE(bgfx::isValid(fixture.sprite_texture));
    const MaskTexture image;
    CanvasRender render{fixture};
    render.resources.image = {image.handle.idx};
    const Rgba texel{1, 128 / 255.0, 0, 1};
    const Rgba backdrop{0, 0, .2, 1};
    const Rect clip{40, 36, 40, 48};
    constexpr float radius = 12;

    auto group = blurred_group({canvas_artwork("child", {0, 0, 128, 128}, {1, 1, 1, 1})}, radius);
    group.flatten_bounds = Rect{0, 0, 128, 128};
    auto& effect = std::get<Compositing>(group.attachments.back());
    effect.clip = clip;
    effect.color_matrix = grade_matrices.back();
    effect.blend_mode = stage_node_registry::BlendMode::add;
    // Threshold on alpha: a square hole of half size 16 around 64,64.
    auto mask = visual_mask(stage_node_registry::VisualMaskChannel::a);
    mask.coverage = stage_node_registry::VisualMaskCoverage::threshold;
    mask.cutoff = .75f;
    mask.scale = {.25f, .25f};
    mask.invert = true;
    effect.mask = mask;
    std::vector<StageSurfacePass> passes;
    QuadBatch batch;
    render.inspect = [&](CanvasOutputComposition& composed) {
        REQUIRE(composed.passes.size() == 1);
        // The authored fragment draws the clipped child.
        const auto commands = std::get<QuadBatch>(composed.passes.front().content).commands();
        REQUIRE(commands.size() == 1);
        auto child = commands.front();
        child.material = noveltea::MaterialId("tone");
        child.texture = {fixture.sprite_texture.idx};
        QuadBatch shaded;
        shaded.draw(child);
        composed.passes.front().content = std::move(shaded);
        passes = composed.passes;
        batch = composed.batch;
    };
    render({canvas_artwork("backdrop", {0, 0, 128, 128}, {0, 0, .2f, 1}), group});

    const auto graded = expected_grade(grade_matrices.back(), texel);
    const auto expected = [&](int x, int y, double amount) {
        const bool hole = x >= 48 && x < 80 && y >= 48 && y < 80;
        Rgba result = backdrop;
        for (std::size_t channel = 0; channel < 4; ++channel)
            result[channel] =
                std::min(1.0, result[channel] + (hole ? 0 : amount) * graded[channel] *
                                                    blurred_rect(x, y, clip, radius));
        return result;
    };
    const auto check_image = [&](double amount) {
        for (int y = 14; y < 112; y += 6)
            for (int x = 16; x < 112; x += 6)
                check_near(fixture, x, y, expected(x, y, amount), .02);
    };
    check_image(1);
    const auto complete = fixture.pixels;

    const Rect viewport{0, 0, blend_size, blend_size};
    const auto draw = [&](const QuadBatch& commands) {
        fixture.renderer.draw_stage_canvas(commands, viewport, WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
    };
    // The outgoing endpoint keeps its image while the incoming one renders its own.
    auto incoming = passes;
    const auto size = passes.front().target->extent;
    const Rect surface{0, 0, float(size.width), float(size.height)};
    for (auto& pass : incoming) {
        auto target = fixture.renderer.allocate_stage_surface(surface);
        REQUIRE(target);
        pass.target = std::move(target).value();
    }
    auto endpoints = passes;
    endpoints.insert(endpoints.end(), incoming.begin(), incoming.end());
    REQUIRE(fixture.renderer.validate_stage_surface_passes(endpoints));
    QuadBatch crossfade;
    for (auto command : batch.commands()) {
        if (!command.surface_source) {
            crossfade.draw(command);
            continue;
        }
        command.color.a = .5f;
        crossfade.draw(command);
        command.surface_source = incoming.front().target->surface;
        crossfade.draw(command);
    }
    begin_blend_frame(fixture);
    REQUIRE(fixture.renderer.draw_stage_surface_passes(endpoints));
    CHECK_FALSE(fixture.renderer.retained_stage_sample());
    draw(crossfade);
    check_image(1);

    // A live sample that no longer fits its reservation keeps the finished image.
    auto broken = passes;
    broken.front().effect->intermediates.back() = {1, 1};
    begin_blend_frame(fixture);
    REQUIRE(fixture.renderer.draw_stage_surface_passes(broken));
    CHECK(fixture.renderer.retained_stage_sample());
    draw(batch);
    CHECK(fixture.pixels == complete);
    // The same sample on a new image is refused, not published.
    broken.front().target = fixture.renderer.allocate_stage_surface(surface).value();
    begin_blend_frame(fixture);
    const auto refused = fixture.renderer.draw_stage_surface_passes(broken, {}, true);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().front().code == "stage.blur_reservation");
    fixture.renderer.end_frame();
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("HDR Canvas Stage outputs render in linear RGBA16F, resolve with Stage curve, "
          "share Materials with SDR, and fall back cleanly",
          "[gpu][spatial][hdr]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;

    const auto srgb_to_linear = [](double s) {
        const double c = std::max(s, 0.0);
        return c < 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    const auto linear_to_srgb = [](double l) {
        const double c = std::clamp(l, 0.0, 1.0);
        return c < 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
    };
    const auto tone_map = [](double l, ToneMapping curve) {
        const double c = std::max(l, 0.0);
        if (curve == ToneMapping::Aces)
            return std::clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
        if (curve == ToneMapping::Reinhard)
            return c / (1.0 + c);
        return c;
    };

    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    REQUIRE(fixture.renderer.hdr_capability().supported);

    // 1. Half-float linear blending above 1.0 + transparent resolve (B = 0) + matched SDR sibling
    // from the same Camera sharing a dual-mode Material.
    ShaderMaterialProject materials;
    bind_tone_material(fixture, materials, "quad");
    // Built-in quad fragment supports both SDR and linear HDR.
    materials.materials.front().shader_output = MaterialShaderOutput::SdrAndLinearHdr;
    const noveltea::MaterialId shared_mat = materials.materials.front().id;

    const Rect viewport{0, 0, blend_size, blend_size};
    auto hdr_surface = fixture.renderer.allocate_stage_surface(viewport);
    auto sdr_surface = fixture.renderer.allocate_stage_surface(viewport);
    REQUIRE(hdr_surface);
    REQUIRE(sdr_surface);

    // Build one Canvas batch with 4 quadrants:
    //   [0,0]: opaque mid-gray (sRGB 0.5) using shared dual-mode Material
    //   [1,0]: two additive white quads -> linear 2.0 (exceeds 1.0 in RGBA16F!)
    //   [0,1]: single opaque white quad -> linear 1.0
    //   [1,1]: semi-transparent white (alpha 0.5) over empty transparent backdrop
    const float half = blend_size * 0.5f;
    QuadBatch scene;
    {
        QuadCommand mid;
        mid.rect = {0, 0, half, half};
        mid.color = {0.5f, 0.5f, 0.5f, 1.0f};
        mid.material = shared_mat;
        scene.draw(mid);

        QuadCommand add_base;
        add_base.rect = {half, 0, half, half};
        add_base.color = {1.0f, 1.0f, 1.0f, 1.0f};
        scene.draw(add_base);

        QuadCommand add_over;
        add_over.rect = {half, 0, half, half};
        add_over.color = {1.0f, 1.0f, 1.0f, 1.0f};
        add_over.blend_mode = StageBlendMode::add;
        scene.draw(add_over);

        QuadCommand white;
        white.rect = {0, half, half, half};
        white.color = {1.0f, 1.0f, 1.0f, 1.0f};
        scene.draw(white);

        QuadCommand translucent;
        translucent.rect = {half, half, half, half};
        translucent.color = {1.0f, 1.0f, 1.0f, 0.5f};
        scene.draw(translucent);
    }

    const auto render_pair = [&](ToneMapping curve, bool sample_hdr) {
        StageSurfaceEffect hdr_effect;
        hdr_effect.requested_pipeline = ColorPipeline::Hdr;
        hdr_effect.tone_mapping = curve;
        hdr_effect.scratch_format = RenderSurfaceFormat::Rgba16f;
        StageSurfaceEffect sdr_effect;
        sdr_effect.requested_pipeline = ColorPipeline::Sdr;
        sdr_effect.scratch_format = RenderSurfaceFormat::Rgba8;

        const std::array<StageSurfacePass, 2> passes{
            StageSurfacePass{hdr_surface.value(), viewport, scene, hdr_effect},
            StageSurfacePass{sdr_surface.value(), viewport, scene, sdr_effect},
        };
        REQUIRE(fixture.renderer.validate_stage_surface_passes(passes));
        begin_blend_frame(fixture);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
        QuadBatch present;
        QuadCommand quad;
        quad.rect = viewport;
        quad.surface_source =
            sample_hdr ? hdr_surface.value()->surface : sdr_surface.value()->surface;
        quad.premultiplied_texture = true;
        quad.color = {1, 1, 1, 1};
        present.draw(quad);
        fixture.renderer.draw_stage_canvas(present, viewport, WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
    };

    const auto sample_quadrant = [&](int col, int row) -> Rgba {
        const auto x = static_cast<std::size_t>((2 * col + 1) * blend_size / 4);
        const auto y = static_cast<std::size_t>((2 * row + 1) * blend_size / 4);
        const auto line = bgfx::getCaps()->originBottomLeft ? blend_size - 1 - y : y;
        const auto& pixel = fixture.pixels[line * blend_size + x];
        return {pixel[0] / 255.0, pixel[1] / 255.0, pixel[2] / 255.0, pixel[3] / 255.0};
    };

    // Reinhard curve on HDR output:
    render_pair(ToneMapping::Reinhard, true);
    {
        const auto diags = fixture.renderer.stage_output_color_pipeline_diagnostics();
        REQUIRE(diags.size() == 2);
        CHECK(diags[0].requested == "hdr");
        CHECK(diags[0].effective == "hdr");
        CHECK(diags[0].fallback_reason.empty());
        CHECK(diags[1].requested == "sdr");
        CHECK(diags[1].effective == "sdr");

        const auto mid_px = sample_quadrant(0, 0);
        const auto add_px = sample_quadrant(1, 0);
        const auto white_px = sample_quadrant(0, 1);
        const auto trans_px = sample_quadrant(1, 1);

        const double expected_mid =
            linear_to_srgb(tone_map(srgb_to_linear(0.5), ToneMapping::Reinhard));
        const double expected_add = linear_to_srgb(tone_map(2.0, ToneMapping::Reinhard));
        const double expected_white = linear_to_srgb(tone_map(1.0, ToneMapping::Reinhard));
        CHECK(std::abs(mid_px[0] - expected_mid) <= 0.02);
        CHECK(std::abs(white_px[0] - expected_white) <= 0.02);
        // 2.0 linear survives in RGBA16F and resolves visibly brighter than 1.0 linear!
        CHECK(std::abs(add_px[0] - expected_add) <= 0.02);
        CHECK(add_px[0] > white_px[0] + 0.05);
        // Transparent resolve with B = 0 preserves alpha = 0.5 and premultiplied bound RGB <= A.
        CHECK(std::abs(trans_px[3] - 0.5) <= 0.02);
        CHECK(std::abs(trans_px[0] - 0.5 * expected_white) <= 0.02);
        CHECK(trans_px[0] <= trans_px[3] + 1e-3);
    }

    // ACES curve on HDR output:
    render_pair(ToneMapping::Aces, true);
    {
        const auto white_px = sample_quadrant(0, 1);
        const double expected_aces = linear_to_srgb(tone_map(1.0, ToneMapping::Aces));
        CHECK(std::abs(white_px[0] - expected_aces) <= 0.02);
    }

    // Neutral ("none") curve on HDR output round-trips sRGB mid-gray cleanly:
    render_pair(ToneMapping::None, true);
    {
        const auto mid_px = sample_quadrant(0, 0);
        CHECK(std::abs(mid_px[0] - 0.5) <= 0.02);
    }

    // Matched SDR sibling output stays untouched SDR even when Stage curve is Reinhard:
    render_pair(ToneMapping::Reinhard, false);
    {
        const auto mid_px = sample_quadrant(0, 0);
        const auto white_px = sample_quadrant(0, 1);
        CHECK(std::abs(mid_px[0] - 0.5) <= 0.02);
        CHECK(std::abs(white_px[0] - 1.0) <= 0.02);
    }

    // 2. Forced unsupported HDR capability: falls back to SDR with deduplicated warning and
    // compatible promotion, while STILL rejecting incompatible SDR-only custom fragments.
    fixture.renderer.set_force_hdr_unsupported_for_test("Forced RGBA16F capability absence");
    CHECK_FALSE(fixture.renderer.hdr_capability().supported);
    CHECK(fixture.renderer.hdr_capability().reason == "Forced RGBA16F capability absence");

    (void)fixture.renderer.take_stage_diagnostics();
    render_pair(ToneMapping::Reinhard, true);
    {
        // Under fallback, HDR output renders via SDR (white = 1.0, not Reinhard 0.735).
        const auto white_px = sample_quadrant(0, 1);
        CHECK(std::abs(white_px[0] - 1.0) <= 0.02);
        const auto diags = fixture.renderer.stage_output_color_pipeline_diagnostics();
        REQUIRE(diags.size() == 2);
        CHECK(diags[0].requested == "hdr");
        CHECK(diags[0].effective == "sdr");
        CHECK(diags[0].fallback_reason == "Forced RGBA16F capability absence");
        const auto warnings = fixture.renderer.take_stage_diagnostics();
        CHECK(warnings.size() == 1);
        CHECK(warnings.front().code == "stage.hdr_fallback");
    }
    // Second frame with the same fallback reason does NOT emit a duplicate warning.
    render_pair(ToneMapping::Reinhard, true);
    CHECK(fixture.renderer.take_stage_diagnostics().empty());

    // 3. Incompatible SDR-only custom fragment is rejected BOTH on fallback and capable devices!
    materials.materials.front().shader_output = MaterialShaderOutput::Sdr;
    {
        StageSurfaceEffect hdr_effect;
        hdr_effect.requested_pipeline = ColorPipeline::Hdr;
        hdr_effect.tone_mapping = ToneMapping::Reinhard;
        hdr_effect.scratch_format = RenderSurfaceFormat::Rgba16f;
        const std::array<StageSurfacePass, 1> bad_passes{
            StageSurfacePass{hdr_surface.value(), viewport, scene, hdr_effect},
        };
        const auto validated_on_fallback =
            fixture.renderer.validate_stage_surface_passes(bad_passes);
        REQUIRE_FALSE(validated_on_fallback);
        CHECK(validated_on_fallback.error().front().code == "stage.hdr_incompatible_material");

        fixture.renderer.set_force_hdr_unsupported_for_test(std::nullopt);
        const auto validated_on_capable =
            fixture.renderer.validate_stage_surface_passes(bad_passes);
        REQUIRE_FALSE(validated_on_capable);
        CHECK(validated_on_capable.error().front().code == "stage.hdr_incompatible_material");
    }

    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

namespace {
double decode_srgb(double value)
{
    return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

// Premultiplied linear light in, resolved premultiplied display color out.
Rgba resolved_reinhard(const Rgba& linear)
{
    const double alpha = linear[3];
    Rgba result{0, 0, 0, alpha};
    for (std::size_t i = 0; i < 3 && alpha > 1e-6; ++i) {
        const double straight = linear[i] / alpha, mapped = straight / (1 + straight);
        result[i] = alpha * (mapped <= 0.0031308 ? mapped * 12.92
                                                 : 1.055 * std::pow(mapped, 1 / 2.4) - 0.055);
    }
    return result;
}

// Lifts red and green far above white, drives blue negative and halves alpha. The red offset and
// alpha row must not reveal anything where nothing was drawn.
const noveltea::core::ColorMatrix hdr_gain{4, 0, 0, 0, .25f, 0, 3, 0, 0,   0,
                                           0, 0, 1, 0, -2,   0, 0, 0, .5f, 0};

// The same grade on a straight display color, premultiplied in linear light.
Rgba hdr_graded(const noveltea::Color& color)
{
    const double alpha = color.a * .5;
    return {(4 * decode_srgb(color.r) + .25) * alpha, 3 * decode_srgb(color.g) * alpha, 0, alpha};
}
} // namespace

TEST_CASE("Canvas emission follows deformed artwork and shades sharp groups once",
          "[gpu][spatial][compositing][hdr][emission]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using Channel = stage_node_registry::VisualMaskChannel;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    const MaskTexture packed;
    CanvasRender render{fixture};
    render.resources.image = {packed.handle.idx};
    render.hdr = ToneMapping::Reinhard;
    const Color color{.25f, .4f, .6f, .8f};
    const auto id = AssetId::create("mask").value();
    for (std::size_t channel = 0; channel < 4; ++channel) {
        CAPTURE(channel);
        auto art = canvas_artwork("art", {0, 0, 96, 128}, color);
        art.grid_mesh = GridMesh{4, 32};
        art.attachments.emplace_back(
            Deformation{.behavior = SwayDeformation{.amplitude = 32, .frequency = 0, .phase = 90}});
        art.attachments.emplace_back(Compositing{
            .color_matrix = hdr_gain,
            .emission = Emission{.tint = {.5f, 1, 1, 1},
                                 .strength = 4,
                                 .mask = EmissionMask{id, static_cast<Channel>(channel)}}});
        render({art});
        for (int q = 0; q < 4; ++q) {
            // The lower left sample has moved across the original vertical seam.
            const double mask = mask_channels[channel][q] / 255.;
            auto expected = hdr_graded(color);
            expected[0] *= 1 + 4 * decode_srgb(.5) * mask;
            expected[1] *= 1 + 4 * mask;
            check_near(fixture, (q % 2 ? 72 : 36) + (q >= 2 ? 18 : 2), q >= 2 ? 96 : 32,
                       resolved_reinhard(expected), .012);
        }
    }
    for (const float strength : {0.f, 2.f}) {
        auto group = blurred_group({canvas_artwork("label", {0, 0, 128, 128}, color)}, 8);
        auto& composite = std::get<Compositing>(group.attachments.back());
        composite.emission = Emission{.strength = strength};
        render.inspect = [](CanvasOutputComposition& composed) {
            REQUIRE_FALSE(composed.passes.empty());
            const auto& effect = composed.passes.front().effect;
            REQUIRE(effect);
            REQUIRE(effect->blur);
            REQUIRE(effect->blur->shade);
            CHECK(effect->blur->shade->emission.has_value());
        };
        render({group});
        const auto gain = color.a * (1 + strength);
        check_near(fixture, 64, 64,
                   resolved_reinhard({decode_srgb(color.r) * gain, decode_srgb(color.g) * gain,
                                      decode_srgb(color.b) * gain, color.a}),
                   .012);
    }
}

TEST_CASE("HDR Canvas groups blend graded highlights in linear light",
          "[gpu][spatial][compositing][hdr]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    enum class Isolation {
        Direct,
        Group,
        Nested
    };
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    CanvasRender render{fixture};
    render.hdr = ToneMapping::Reinhard;
    const auto mode = blend_test_modes[GENERATE(0u, 1u, 2u, 3u)];
    const auto isolation = GENERATE(Isolation::Direct, Isolation::Group, Isolation::Nested);
    CAPTURE(static_cast<int>(mode), static_cast<int>(isolation));

    const Color source{.8f, .6f, .9f, .8f};
    const Rect left{16, 16, 64, 96};
    auto art = canvas_artwork("art", left, source);
    Compositing grade{.color_matrix = hdr_gain};
    if (isolation == Isolation::Direct) {
        grade.blend_mode = mode;
        art.attachments.emplace_back(grade);
    } else {
        auto group = canvas_node("group");
        group.flatten = true;
        if (isolation == Isolation::Group)
            grade.blend_mode = mode;
        group.attachments.emplace_back(grade);
        group.children = {std::move(art)};
        art = std::move(group);
        if (isolation == Isolation::Nested) {
            auto outer = canvas_node("outer");
            outer.flatten = true;
            outer.attachments.emplace_back(Compositing{.blend_mode = mode});
            outer.children = {std::move(art)};
            art = std::move(outer);
        }
    }
    // Two layers put the lower half of the destination above white.
    const Rect lower{0, 64, 128, 64};
    auto lift = canvas_artwork("lift", lower, {.9f, .7f, .5f, 1});
    lift.attachments.emplace_back(Compositing{.blend_mode = stage_node_registry::BlendMode::add});
    render({canvas_artwork("white", lower, {1, 1, 1, 1}), lift, art});
    CHECK_FALSE(fixture.renderer.retained_stage_sample());

    const auto over = [&](const Rgba& destination) {
        using Mode = stage_node_registry::BlendMode;
        auto shaded = hdr_graded(source);
        const double alpha = shaded[3];
        Rgba result{0, 0, 0,
                    mode == Mode::multiply ? destination[3] : alpha + destination[3] * (1 - alpha)};
        for (std::size_t i = 0; i < 3; ++i) {
            const double d = destination[i];
            const double limited = std::min(shaded[i] / alpha, 1.0) * alpha;
            result[i] = mode == Mode::normal   ? shaded[i] + d * (1 - alpha)
                        : mode == Mode::add    ? shaded[i] + d
                        : mode == Mode::screen ? limited + d * (1 - limited)
                                               : limited * d + d * (1 - alpha);
        }
        return result;
    };
    const Rgba bright{1 + decode_srgb(.9f), 1 + decode_srgb(.7f), 1 + decode_srgb(.5f), 1};
    check_near(fixture, 48, 32, resolved_reinhard(over({})), .012);
    check_near(fixture, 48, 96, resolved_reinhard(over(bright)), .012);
    // Empty pixels of the group stay empty whatever the matrix offsets are.
    check_near(fixture, 104, 32, {}, .001);
    check_near(fixture, 104, 96, resolved_reinhard(bright), .012);
}

TEST_CASE("HDR Canvas groups shade once, blur, mask and deform in linear light",
          "[gpu][spatial][compositing][blur][deformation][hdr]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    ShaderMaterialProject materials;
    const MaskTexture image;
    CanvasRender render{fixture};
    render.resources.image = {image.handle.idx};
    render.hdr = ToneMapping::Reinhard;
    std::vector<StageSurfacePass> passes;
    render.inspect = [&](CanvasOutputComposition& composed) { passes = composed.passes; };

    const Color source{.8f, .6f, .9f, .8f};
    const auto shown = hdr_graded(source);
    const auto highlight = [&](Rect rect) {
        auto art = canvas_artwork("art", rect, source);
        art.attachments.emplace_back(Compositing{.color_matrix = hdr_gain});
        return art;
    };

    SECTION("nested maximum emission saturates at the half-float storage boundary")
    {
        auto light = canvas_artwork("light", {0, 0, 128, 128}, {1, 1, 1, 1});
        const Compositing glow{.emission = Emission{.strength = 64}};
        light.attachments.emplace_back(glow);
        for (const auto* name : {"inner", "outer", "meter"}) {
            auto parent = canvas_node(name);
            parent.flatten = true;
            parent.children = {std::move(light)};
            parent.attachments.emplace_back(glow);
            light = std::move(parent);
        }
        // 65 cubed overflows half. Bring the stored value back down before tone mapping.
        constexpr float scale = 1.f / 65504.f;
        std::get<Compositing>(light.attachments.back()) =
            Compositing{.color_matrix = ColorMatrix{scale, 0, 0,     0, 0, 0, scale, 0, 0, 0,
                                                    0,     0, scale, 0, 0, 0, 0,     0, 1, 0}};
        render({light});
        check_near(fixture, 64, 64, resolved_reinhard({1, 1, 1, 1}), .012);
    }

    SECTION("nested blur keeps the mask on the artwork and leaks nothing past it")
    {
        enum class Shade {
            None,
            Preset,
            Custom
        };
        const auto shade = GENERATE(Shade::None, Shade::Preset, Shade::Custom);
        const float radius = GENERATE(8.f, 20.f);
        CAPTURE(static_cast<int>(shade), radius);
        auto inner = canvas_node("inner");
        inner.flatten = true;
        inner.children = {highlight({-100, -100, 100, 200})};
        auto group = blurred_group({inner}, radius);
        group.flatten_bounds = Rect{-32, -16, 64, 32};
        group.transform.position = {64, 64, 0};
        std::get<Compositing>(group.attachments.back()).mask =
            visual_mask(stage_node_registry::VisualMaskChannel::b);
        if (shade != Shade::None) {
            bind_tone_material(fixture, materials,
                               shade == Shade::Custom ? "premultiplied_quad" : "quad");
            materials.materials.front().shader_output = MaterialShaderOutput::SdrAndLinearHdr;
            group.flatten_material =
                compiled::MaterialApplication{.material = core::MaterialId::create("tone").value()};
        }
        render({group});
        CHECK_FALSE(fixture.renderer.retained_stage_sample());
        REQUIRE(passes.size() == 3);
        CHECK(passes[1].effect->filter_views == (shade == Shade::None ? 2 : 3));
        for (int y = 44; y < 90; y += 5)
            for (int x = 30; x < 110; x += 5) {
                const bool inside = x >= 32 && x < 96 && y >= 48 && y < 80;
                const auto quadrant = static_cast<std::size_t>((y >= 64) * 2 + (x >= 64));
                const double coverage = inside ? mask_channels[2][quadrant] / 255.0 : 0;
                check_near(fixture, x, y,
                           resolved_reinhard(scaled(
                               shown, coverage * blurred_rect(x, y, {32, 48, 32, 32}, radius))),
                           .02);
            }
    }
    SECTION("a deformed group moves its finished highlights")
    {
        auto group = canvas_node("group");
        group.flatten = true;
        group.flatten_bounds = Rect{24, 16, 64, 96};
        group.grid_mesh = GridMesh{4, 32};
        // Held at its peak, so row v moves right by 24 v squared.
        group.attachments.emplace_back(
            Deformation{.behavior = SwayDeformation{.amplitude = 24, .frequency = 0, .phase = 90}});
        group.children = {highlight({24, 16, 64, 96})};
        render({group});
        for (const int y : {18, 64, 108}) {
            const float v = (static_cast<float>(y) + .5f - 16) / 96;
            const int shift = static_cast<int>(24 * v * v);
            check_near(fixture, 24 + shift - 3, y, {}, .001);
            check_near(fixture, 24 + shift + 4, y, resolved_reinhard(shown), .012);
            check_near(fixture, 88 + shift - 3, y, resolved_reinhard(shown), .012);
            check_near(fixture, 88 + shift + 4, y, {}, .001);
        }
    }
    SECTION("Stage Text and video alpha inside a group match the SDR control")
    {
        ActiveTextLayoutOptions options;
        options.bounds = {8, 8, 112, 60};
        options.default_font_alias = "sys";
        options.default_text_size = 48;
        options.default_color = {.8f, .4f, .2f, .75f};
        const auto layout = std::make_shared<const ActiveTextLayout>(
            build_active_text_layout(parse_rich_text("HI"), options, [&](const StyledText& text) {
                return fixture.renderer.layout_text(text);
            }));
        const std::uint8_t color[] = {200, 100, 50, 255}, coverage[] = {128, 0, 0, 255};
        const auto pixel = [](const std::uint8_t* bytes) {
            return bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                         bgfx::copy(bytes, 4));
        };
        const auto frame = pixel(color), alpha = pixel(coverage);
        render.inspect = [&](CanvasOutputComposition& composed) {
            QuadBatch content;
            QuadCommand text;
            text.rect = {0, 0, 128, 128};
            text.color = {1, 1, 1, 1};
            text.text = StageTextPaint{.layout = layout, .transform = identity_matrix};
            content.draw(text);
            QuadCommand video;
            video.rect = {16, 80, 96, 32};
            video.color = {1, 1, 1, 1};
            video.texture = {frame.idx};
            video.video_alpha_mask = Texture{alpha.idx};
            video.video_alpha_required = true;
            content.draw(video);
            composed.passes.front().content = std::move(content);
        };
        auto group = canvas_node("group");
        group.flatten = true;
        group.children = {canvas_artwork("full", {0, 0, 128, 128}, {1, 1, 1, 1})};
        render.hdr.reset();
        render({group});
        const auto control = fixture.pixels;
        // An identity curve resolves a single linear layer back to its display color.
        render.hdr = ToneMapping::None;
        render({group});
        int worst = 0, drawn = 0;
        for (std::size_t i = 0; i < control.size(); ++i) {
            drawn += control[i][3] > 128;
            for (std::size_t channel = 0; channel < 4; ++channel)
                worst = std::max(
                    worst, std::abs(int(control[i][channel]) - int(fixture.pixels[i][channel])));
        }
        CHECK(drawn > 300);
        CHECK(worst <= 3);
        check_near(fixture, 64, 96, scaled({200 / 255.0, 100 / 255.0, 50 / 255.0, 1}, 128 / 255.0),
                   .01);
        group.attachments.emplace_back(Compositing{.emission = Emission{}});
        render({group});
        int brighter = 0;
        for (std::size_t i = 0; i < control.size(); ++i)
            if (control[i][3] > 150 && fixture.pixels[i][1] > control[i][1] + 10 &&
                std::abs(int(control[i][3]) - int(fixture.pixels[i][3])) <= 2)
                ++brighter;
        CHECK(brighter > 100);
        fixture.renderer.set_force_hdr_unsupported_for_test("no float targets");
        render({group});
        CHECK(fixture.pixels == control);
        bgfx::destroy(frame);
        bgfx::destroy(alpha);
    }
    SECTION("four blurred groups reserve the same views as SDR at twice the bytes")
    {
        std::vector<CanvasNode> groups;
        for (int i = 0; i < 4; ++i) {
            auto group =
                blurred_group({canvas_artwork("child", {float(30 * i), 20, 20, 60}, source)}, 8);
            group.id = StageNodeId::create("group-" + std::to_string(i)).value();
            if (i % 2)
                std::get<Compositing>(group.attachments.back()).color_matrix = hdr_gain;
            groups.push_back(std::move(group));
        }
        const auto measure = [&] {
            render(groups);
            CHECK_FALSE(fixture.renderer.retained_stage_sample());
            std::pair<std::uint32_t, std::uint64_t> total{};
            for (const auto& pass : std::span(passes).first(4)) {
                const auto bytes = [](RenderSurfaceExtent extent, RenderSurfaceFormat format) {
                    return std::uint64_t{extent.width} * extent.height *
                           render_surface_bytes_per_pixel(format);
                };
                const auto& effect = pass.effect.value();
                total.first += 2 + effect.filter_views;
                total.second += bytes(pass.target->extent, pass.target->format) +
                                bytes(pass.target->extent, effect.scratch_format);
                for (std::size_t i = 0; i < effect.intermediates.size(); ++i)
                    total.second += bytes(effect.intermediates[i], effect.intermediate_format(i));
            }
            return total;
        };
        const auto linear = measure();
        CHECK(linear.first == 18);
        CHECK(passes.front().target->format == RenderSurfaceFormat::Rgba16f);
        render.hdr.reset();
        const auto display = measure();
        CHECK(display.first == linear.first);
        CHECK(2 * display.second == linear.second);
        const auto control = fixture.pixels;

        // Without float targets the same groups draw exactly like SDR.
        render.hdr = ToneMapping::Reinhard;
        fixture.renderer.set_force_hdr_unsupported_for_test("no float targets");
        render(groups);
        CHECK(passes.front().target->format == RenderSurfaceFormat::Rgba8);
        CHECK(fixture.pixels == control);
        fixture.renderer.set_force_hdr_unsupported_for_test(std::nullopt);
    }
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("World HDR Stage outputs keep lit highlights until one Stage curve",
          "[gpu][spatial][lighting][hdr]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    std::string preset;
    SECTION("PBR") { preset = "pbr"; }
    SECTION("toon") { preset = "toon"; }
#if NOVELTEA_ENABLE_MODEL_VRM
    SECTION("MToon") { preset = "mtoon"; }
#endif
    CAPTURE(preset);

    const auto encode = [](double value, ToneMapping curve) {
        double c = std::max(value, 0.0);
        if (curve == ToneMapping::Aces)
            c = (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14);
        else if (curve == ToneMapping::Reinhard)
            c /= 1 + c;
        c = std::clamp(c, 0.0, 1.0);
        return c < 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
    };
    const auto decode = [](double c) {
        return c < 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    constexpr double tolerance = 3.0 / 255.0;

    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    REQUIRE(fixture.renderer.hdr_capability().supported);
    ShaderMaterialProject materials;
    bind_blend_pbr(fixture, materials, preset); // Alpha 0.5, blended.
    materials.materials.front().shader_output = MaterialShaderOutput::SdrAndLinearHdr;

    std::array<PreparedModelVertex, 4> vertices{};
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        vertices[i].position = {i == 1 || i == 2 ? 1.f : 0.f, i >= 2 ? 1.f : 0.f, 0};
        vertices[i].normal = {0, 0, 1};
    }
    constexpr std::array<std::uint16_t, 6> indices{0, 1, 2, 0, 2, 3};
    struct Geometry {
        bgfx::VertexBufferHandle vertices;
        bgfx::IndexBufferHandle indices;
        ~Geometry()
        {
            bgfx::destroy(vertices);
            bgfx::destroy(indices);
        }
    } geometry{bgfx::createVertexBuffer(bgfx::copy(vertices.data(), sizeof(vertices)),
                                        engine_3d_vertex_layout()),
               bgfx::createIndexBuffer(bgfx::copy(indices.data(), sizeof(indices)))};

    const Rect viewport{0, 0, blend_size, blend_size};
    const auto camera =
        camera_matrices(CameraProjection{Orthographic3D{4, 0.1f, 100}}, identity_matrix, viewport);
    REQUIRE(camera);
    using Emission = std::array<float, 3>;
    const auto place = [](WorldMeshCommand command, float x, float z) {
        command.world[12] = x;
        command.world[14] = z;
        return command;
    };
    // Unit squares, one per column, from x = -2.
    const auto model = [&](float x, float z, Emission emission) {
        WorldMeshCommand command{.shape = InputBox{{0, 0, 0}, {1, 1, 0}},
                                 .color = {1, 1, 1, 1},
                                 .surface_source = std::nullopt};
        command.model = ModelDrawBuffers{geometry.vertices.idx,
                                         geometry.indices.idx,
                                         ModelAlphaMode::Opaque,
                                         .5f,
                                         true,
                                         {0, 0, 1, 1},
                                         0};
        command.model->pbr = ModelPbrDraw{.factors = {0, 1, 0, 1}, .emissive = emission};
        if (preset == "mtoon")
            command.model->mtoon.emplace();
        return place(std::move(command), x, z);
    };
    const auto primitive = [&](float x, float z, Emission emission) {
        WorldMeshCommand command{.shape = Rect{0, 0, 1, 1},
                                 .color = {1, 1, 1, 1},
                                 .transparent = true,
                                 .surface_source = std::nullopt};
        command.primitive_mesh = true;
        auto& binding = command.material_binding.emplace();
        binding.material = noveltea::MaterialId("blend-pbr");
        binding.material_uniform_overrides.push_back(
            {"u_emissiveFactor", std::array<float, 4>{emission[0], emission[1], emission[2], 1}});
        return place(std::move(command), x, z);
    };
    constexpr Emission bright{4, 1, .25f}, green{0, 2, 0};
    WorldMeshBatch emissive{*camera, {}};
    emissive.commands = {
        primitive(-2, -3, bright),
        model(-1, -3, green),
        model(-1, -5, bright), // Nearer Model occludes a later one.
        primitive(0, -3, green),
        model(0, -5, bright), // Blends over a later opaque Model.
        place({.shape = Rect{0, 0, 1, 1}, .color = {.5f, .5f, .5f, 1}}, 1, -3),
    };
    WorldMeshBatch lit{*camera, {}};
    lit.commands = {primitive(-2, -3, {}), model(-1, -3, {})};

    const auto hdr_surface = fixture.renderer.allocate_stage_surface(viewport, true);
    const auto sdr_surface = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(hdr_surface);
    REQUIRE(sdr_surface);
    // One frame draws the same commands for an HDR output and an SDR sibling.
    const auto passes_for = [&](WorldMeshBatch batch, ToneMapping curve) {
        batch.tone_mapping = curve;
        StageSurfaceEffect effect;
        effect.requested_pipeline = ColorPipeline::Hdr;
        effect.tone_mapping = curve;
        effect.scratch_format = RenderSurfaceFormat::Rgba16f;
        return std::vector<StageSurfacePass>{{hdr_surface.value(), viewport, batch, effect},
                                             {sdr_surface.value(), viewport, batch}};
    };
    const auto render = [&](const WorldMeshBatch& batch, ToneMapping curve, bool hdr) {
        const auto passes = passes_for(batch, curve);
        REQUIRE(fixture.renderer.validate_stage_surface_passes(passes));
        begin_blend_frame(fixture);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
        QuadBatch composite;
        composite.draw({.rect = viewport,
                        .surface_source = (hdr ? hdr_surface : sdr_surface).value()->surface});
        fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
        std::array<Rgba, 4> columns;
        for (int column = 0; column < 4; ++column)
            columns[column] = canvas_pixel(fixture, 16 + 32 * column, 48);
        return columns;
    };
    const auto check = [&](const Rgba& actual, const Rgba& expected) {
        for (std::size_t channel = 0; channel < 4; ++channel) {
            CAPTURE(channel, actual[channel], expected[channel]);
            CHECK(std::abs(actual[channel] - expected[channel]) <= tolerance);
        }
    };

    for (const auto curve : {ToneMapping::None, ToneMapping::Reinhard, ToneMapping::Aces}) {
        CAPTURE(static_cast<int>(curve));
        const auto shade = [&](double r, double g, double b, double alpha) {
            return Rgba{alpha * encode(r, curve), alpha * encode(g, curve),
                        alpha * encode(b, curve), alpha};
        };
        const auto hdr = render(emissive, curve, true);
        check(hdr[0], shade(4, 1, .25, .5));
        check(hdr[1], shade(0, 2, 0, 1));
        check(hdr[2], shade(2, 1.5, .125, 1)); // Mixed in linear light, then mapped once.
        check(hdr[3], shade(decode(.5), decode(.5), decode(.5), 1));

        // SDR maps each draw before blending, and leaves unlit artwork alone.
        const auto sdr = render(emissive, curve, false);
        auto direct = shade(4, 1, .25, .5);
        if (curve == ToneMapping::None) // The target clamps only after premultiplication.
            direct[0] = .5 * (1.055 * std::pow(4, 1 / 2.4) - .055);
        check(sdr[0], direct);
        check(sdr[1], shade(0, 2, 0, 1));
        check(sdr[2], {.5 * encode(4, curve), .5 * (encode(1, curve) + encode(2, curve)),
                       .5 * encode(.25, curve), 1});
        check(sdr[3], {.5, .5, .5, 1});

        // Reflected light sixteen times brighter reaches the curve sixteen times brighter.
        lit.lighting.sky = lit.lighting.ground = {.25f, .25f, .25f};
        const auto dim = render(lit, ToneMapping::None, true);
        lit.lighting.sky = lit.lighting.ground = {4, 4, 4};
        const auto lamp = render(lit, curve, true);
        for (std::size_t column = 0; column < 2; ++column) {
            const double alpha = column ? 1 : .5;
            const double radiance = 16 * decode(dim[column][0] / alpha);
            CAPTURE(column, radiance);
            CHECK(radiance > 1);
            check(lamp[column], shade(radiance, radiance, radiance, alpha));
        }
    }

    // World MSAA replaces only the SDR sibling's scratch: HDR scratch stays single-sampled.
    // Consecutive frames, because an idle frame retires scratch.
    {
        struct Msaa {
            ~Msaa() { SDL_unsetenv_unsafe("NOVELTEA_WORLD_MSAA_SAMPLES"); }
        } restore;
        const auto passes = passes_for(emissive, ToneMapping::Aces);
        constexpr std::array<std::uint32_t, 3> expected{2, 0, 1};
        for (std::size_t frame = 0; frame < expected.size(); ++frame) {
            CAPTURE(frame);
            if (frame == 2)
                SDL_setenv_unsafe("NOVELTEA_WORLD_MSAA_SAMPLES", "4", 1);
            begin_blend_frame(fixture);
            const auto before = fixture.renderer.spatial_render_counters();
            REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
            const auto& after = fixture.renderer.spatial_render_counters();
            CHECK(after.color_target_allocations - before.color_target_allocations ==
                  expected[frame]);
            CHECK(after.depth_target_allocations - before.depth_target_allocations ==
                  expected[frame]);
            fixture.renderer.end_frame();
        }
        check(render(emissive, ToneMapping::Aces, true)[1],
              {0, encode(2, ToneMapping::Aces), 0, 1});
    }

    // Without the capability the HDR output matches its SDR sibling, emission included.
    const auto control = render(emissive, ToneMapping::Aces, false);
    fixture.renderer.set_force_hdr_unsupported_for_test("Forced RGBA16F capability absence");
    const auto fallback = render(emissive, ToneMapping::Aces, true);
    for (std::size_t column = 0; column < 4; ++column)
        check(fallback[column], control[column]);
    const auto pipelines = fixture.renderer.stage_output_color_pipeline_diagnostics();
    REQUIRE(pipelines.size() == 2);
    CHECK(pipelines[0].requested == "hdr");
    CHECK(pipelines[0].effective == "sdr");

    // An SDR-only fragment is refused with and without the capability.
    materials.materials.front().shader_output = MaterialShaderOutput::Sdr;
    const auto incompatible = passes_for(emissive, ToneMapping::Aces);
    for (const bool supported : {false, true}) {
        if (supported)
            fixture.renderer.set_force_hdr_unsupported_for_test(std::nullopt);
        const auto refused = fixture.renderer.validate_stage_surface_passes(incompatible);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().front().code == "stage.hdr_incompatible_material");
    }
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("World Visual and Mesh artwork decodes once for HDR and leaves SDR siblings alone",
          "[gpu][spatial][compositing][hdr]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    using Mode = StageBlendMode;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    REQUIRE(fixture.renderer.hdr_capability().supported);
    ShaderMaterialProject materials;
    bind_blend_pbr(fixture, materials); // Alpha 0.5, blended.
    materials.materials.front().shader_output = MaterialShaderOutput::SdrAndLinearHdr;

    struct Resources {
        bgfx::TextureHandle texture;
        bgfx::VertexBufferHandle vertices;
        bgfx::IndexBufferHandle indices;
        ~Resources()
        {
            bgfx::destroy(texture);
            bgfx::destroy(vertices);
            bgfx::destroy(indices);
        }
    };
    constexpr std::array<std::uint8_t, 4> texel{204, 102, 51, 255};
    std::array<PreparedModelVertex, 4> vertices{};
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        vertices[i].position = {i == 1 || i == 2 ? 1.f : 0.f, i >= 2 ? 1.f : 0.f, 0};
        vertices[i].normal = {0, 0, 1};
    }
    constexpr std::array<std::uint16_t, 6> indices{0, 1, 2, 0, 2, 3};
    const Resources gpu{bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                              bgfx::copy(texel.data(), sizeof(texel))),
                        bgfx::createVertexBuffer(bgfx::copy(vertices.data(), sizeof(vertices)),
                                                 engine_3d_vertex_layout()),
                        bgfx::createIndexBuffer(bgfx::copy(indices.data(), sizeof(indices)))};
    const Texture image{gpu.texture.idx};

    const Rect viewport{0, 0, blend_size, blend_size};
    constexpr float half = blend_size / 2.f;
    const auto camera =
        camera_matrices(CameraProjection{Orthographic3D{4, 0.1f, 100}}, identity_matrix, viewport);
    REQUIRE(camera);
    const auto feed = fixture.renderer.allocate_stage_surface(viewport);
    const auto hdr_surface = fixture.renderer.allocate_stage_surface(viewport, true);
    const auto sdr_surface = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(feed);
    REQUIRE(hdr_surface);
    REQUIRE(sdr_surface);
    // The live feed, by quadrant: the image's color, half-transparent white, nothing, faint red.
    QuadBatch feed_batch;
    feed_batch.draw({.rect = {0, 0, half, half}, .color = {.8f, .4f, .2f, 1}});
    feed_batch.draw({.rect = {half, 0, half, half}, .color = {1, 1, 1, .5f}});
    feed_batch.draw({.rect = {half, half, half, half}, .color = {1, 0, 0, .25f}});
    constexpr Rect top_left{0, 0, .5f, .5f}, top_right{.5f, 0, .5f, .5f},
        bottom_left{0, .5f, .5f, .5f};
    constexpr noveltea::Color tint{1, .8f, .5f, .6f};

    enum class Source {
        Visual,
        Primitive,
        Surface
    };
    const auto place = [](WorldMeshCommand command, std::size_t column, std::size_t row, float z) {
        command.world[12] = -2.f + static_cast<float>(column);
        command.world[13] = 1.f - static_cast<float>(row);
        command.world[14] = z;
        return command;
    };
    const auto artwork = [&](Source source) {
        WorldMeshCommand command{
            .shape = Rect{0, 0, 1, 1}, .color = tint, .texture = image, .transparent = true};
        command.primitive_mesh = source == Source::Primitive;
        if (source == Source::Surface) {
            command.texture = {};
            command.surface_source = feed.value()->surface;
            command.uv = top_left;
        }
        return command;
    };
    const auto solid = [](noveltea::Color color) {
        return WorldMeshCommand{.shape = Rect{0, 0, 1, 1}, .color = color};
    };

    bool hdr = false;
    ToneMapping curve = ToneMapping::None;
    const auto render = [&](WorldMeshBatch batch) {
        batch.tone_mapping = curve;
        StageSurfaceEffect effect;
        effect.requested_pipeline = ColorPipeline::Hdr;
        effect.tone_mapping = curve;
        effect.scratch_format = RenderSurfaceFormat::Rgba16f;
        const std::vector<StageSurfacePass> passes{{feed.value(), viewport, feed_batch},
                                                   {hdr_surface.value(), viewport, batch, effect},
                                                   {sdr_surface.value(), viewport, batch}};
        REQUIRE(fixture.renderer.validate_stage_surface_passes(passes));
        begin_blend_frame(fixture);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
        QuadBatch composite;
        composite.draw({.rect = viewport,
                        .surface_source = (hdr ? hdr_surface : sdr_surface).value()->surface});
        fixture.renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
    };
    // The oracle blends straight colors in the output's own domain.
    const auto light = [&](Rgba color) {
        for (std::size_t i = 0; hdr && i < 3; ++i)
            color[i] = decode_srgb(color[i]);
        return color;
    };
    const auto encode = [](double c) {
        c = std::clamp(c, 0.0, 1.0);
        return c < 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
    };
    const auto grade = [&](Rgba color) {
        color = {4 * color[0] + .25, 3 * color[1], 0, color[3] * .5};
        for (std::size_t i = 0; !hdr && i < 3; ++i)
            color[i] = std::min(color[i], 1.0);
        return color;
    };
    const auto over = [](const Rgba& straight, const Rgba& backdrop) {
        Rgba result;
        for (std::size_t i = 0; i < 4; ++i)
            result[i] =
                (i < 3 ? straight[i] * straight[3] : straight[3]) + backdrop[i] * (1 - straight[3]);
        return result;
    };
    const auto check = [&](std::size_t column, std::size_t row, Rgba premultiplied) {
        CAPTURE(hdr, static_cast<int>(curve), column, row);
        for (std::size_t i = 0; hdr && i < 3; ++i) {
            double c = premultiplied[3] > 0 ? premultiplied[i] / premultiplied[3] : 0;
            if (curve == ToneMapping::Reinhard)
                c /= 1 + c;
            premultiplied[i] = premultiplied[3] * encode(c);
        }
        check_pixel(fixture, static_cast<int>(column) * 32 + 16, static_cast<int>(row) * 32 + 16,
                    premultiplied);
    };

    for (const bool linear : {true, false})
        for (const auto mapping : {ToneMapping::None, ToneMapping::Reinhard}) {
            hdr = linear;
            curve = mapping;
            const auto shade = light({.8, .4, .2, 1}), wash = light({1, .8, .5, 1});
            const Rgba color{shade[0] * wash[0], shade[1] * wash[1], shade[2] * wash[2], 1};
            const Rgba empty{};

            // Emission alone, after grading, with a Visual Mask, and on both effects together.
            for (const bool deformed : {false, true}) {
                WorldMeshBatch emitting{*camera, {}};
                for (std::size_t row = 0; row < 4; ++row)
                    for (std::size_t column = 0; column < 4; ++column) {
                        auto draw = artwork(column == 0   ? Source::Visual
                                            : column == 2 ? Source::Surface
                                                          : Source::Primitive);
                        if (column == 2)
                            draw.primitive_mesh = true;
                        if (column != 3)
                            draw.emission =
                                EmissionDraw{.strength = 5,
                                             .mask = image,
                                             .channel = stage_node_registry::VisualMaskChannel::g};
                        if (row % 2)
                            draw.color_matrix = hdr_gain;
                        if (row >= 2)
                            draw.visual_mask = VisualMaskDraw{
                                .texture = image,
                                .channel = stage_node_registry::VisualMaskChannel::r};
                        if (deformed) {
                            draw.grid = GridSize{4, 4};
                            draw.deformation.emplace();
                        }
                        emitting.commands.push_back(place(draw, column, row, -3));
                    }
                render(emitting);
                for (std::size_t row = 0; row < 4; ++row) {
                    auto shown = row % 2 ? grade(color) : color;
                    shown[3] *= tint.a * (row >= 2 ? .8 : 1.);
                    check(3, row, over(shown, empty));
                    if (hdr)
                        for (std::size_t i = 0; i < 3; ++i)
                            shown[i] *= 1 + 5 * .4;
                    for (std::size_t col = 0; col < 3; ++col)
                        check(col, row, over(shown, empty));
                }
            }

            // Columns: Visual, primitive Mesh, live feed, opaque feed backed by black.
            // Rows: plain, graded, masked by stored red, graded and masked by alpha.
            for (const bool deformed : {false, true}) {
                CAPTURE(deformed);
                WorldMeshBatch batch{*camera, {}};
                for (std::size_t row = 0; row < 4; ++row)
                    for (std::size_t column = 0; column < 4; ++column) {
                        auto command =
                            artwork(static_cast<Source>(std::min<std::size_t>(column, 2)));
                        if (column == 3) {
                            command.uv = top_right;
                            command.color.a = 1;
                            command.transparent = false;
                        }
                        if (row % 2)
                            command.color_matrix = hdr_gain;
                        if (row >= 2)
                            command.visual_mask = VisualMaskDraw{
                                .surface = feed.value()->surface,
                                .u = {0, 0, .25f},
                                .v = {0, 0, .25f},
                                .channel = row == 2 ? stage_node_registry::VisualMaskChannel::r
                                                    : stage_node_registry::VisualMaskChannel::a};
                        if (deformed) {
                            command.grid = GridSize{4, 4};
                            command.deformation = DeformationDraw{};
                        }
                        batch.commands.push_back(place(std::move(command), column, row, -3));
                    }
                render(batch);
                for (std::size_t row = 0; row < 4; ++row) {
                    const double mask = row == 2 ? .8 : 1;
                    auto shown = row % 2 ? grade(color) : color;
                    shown[3] *= tint.a * mask;
                    for (std::size_t column = 0; column < 3; ++column)
                        check(column, row, over(shown, empty));
                    // An opaque draw keeps the feed's coverage whatever the alpha row says.
                    auto backed = row % 2 ? grade(wash) : wash;
                    backed[3] = .5 * mask;
                    check(3, row, over(backed, {0, 0, 0, mask}));
                }
            }

            const noveltea::Color orange{1, .5f, .1f, 1}, gray{.5f, .5f, .5f, 1};
            WorldMeshBatch batch{*camera, {}};
            const auto add = [&](std::size_t column, std::size_t row, noveltea::Color backdrop,
                                 WorldMeshCommand command) {
                batch.commands.push_back(place(solid(backdrop), column, row, -5));
                batch.commands.push_back(place(std::move(command), column, row, -3));
            };
            auto white = artwork(Source::Surface);
            white.color = {1, 1, 1, 1};
            white.uv = top_right;
            add(0, 0, {0, 0, 0, 1}, white);
            add(1, 0, orange, white);
            white.uv = bottom_left;
            add(2, 0, orange, white);
            WorldMeshCommand model{.shape = InputBox{{0, 0, 0}, {1, 1, 0}},
                                   .color = {.25f, 2, .05f, 1}};
            model.model = ModelDrawBuffers{gpu.vertices.idx,
                                           gpu.indices.idx,
                                           ModelAlphaMode::Opaque,
                                           .5f,
                                           true,
                                           {0, 0, 1, 1},
                                           0};
            add(3, 0, orange, model);
            for (std::size_t column = 0; column < 3; ++column) {
                auto command = artwork(static_cast<Source>(column));
                command.color_matrix = hdr_gain;
                command.blend_mode = Mode::screen;
                add(column, 1, gray, command);
            }
            auto emissive = solid({1, 1, 1, 1});
            emissive.primitive_mesh = emissive.transparent = true;
            emissive.blend_mode = Mode::screen;
            auto& binding = emissive.material_binding.emplace();
            binding.material = noveltea::MaterialId("blend-pbr");
            binding.material_uniform_overrides.push_back(
                {"u_emissiveFactor", std::array<float, 4>{4, 4, 4, 1}});
            add(3, 1, gray, emissive);
            // An opaque draw ignores its mode, so nothing bounds it.
            auto opaque = solid({.8f, .4f, .2f, 1});
            opaque.color_matrix = hdr_gain;
            opaque.blend_mode = Mode::screen;
            add(0, 2, gray, opaque);
            // A zero UV rectangle holds the highlight's sweep at one half.
            auto highlight = artwork(Source::Visual);
            highlight.color = {1, 1, 1, 1};
            highlight.uv = {};
            auto& overlay = highlight.hotspot_overlay.emplace();
            overlay.material = noveltea::MaterialId(std::string(builtin_hotspot_alpha_material_id));
            overlay.texture = image;
            overlay.hotspot_image_dimensions = {1, 1};
            overlay.hotspot_hovered = true;
            add(1, 2, {0, 0, 0, 1}, highlight);
            // Cross the stage 4 boundary in both directions within one pass.
            auto sign = artwork(Source::Primitive);
            sign.emission = EmissionDraw{.strength = 2, .mask = image};
            add(0, 3, gray, sign);
            add(1, 3, gray, emissive);
            sign.emission.reset();
            add(2, 3, gray, sign);
            render(batch);

            const auto backdrop = light({1, .5, .1, 1});
            check(0, 0, over({1, 1, 1, .5}, {0, 0, 0, 1}));
            check(1, 0, over({1, 1, 1, .5}, backdrop));
            check(2, 0, backdrop);
            check(3, 0, hdr ? Rgba{.25, 2, .05, 1} : Rgba{encode(.25), 1, encode(.05), 1});
            const auto dim = light({.5, .5, .5, 1});
            const auto screen = [&](const Rgba& source) {
                auto result = dim;
                for (std::size_t i = 0; i < 3; ++i)
                    result[i] += std::min(source[i], 1.0) * source[3] * (1 - dim[i]);
                return result;
            };
            auto glowing = color;
            glowing[3] = tint.a;
            check(2, 3, over(glowing, dim));
            if (hdr) {
                check(1, 3, screen({4, 4, 4, .5}));
                for (std::size_t i = 0; i < 3; ++i)
                    glowing[i] *= 1 + 2 * .8;
            }
            check(0, 3, over(glowing, dim));
            auto graded = grade(color);
            graded[3] *= tint.a;
            for (std::size_t column = 0; column < 3; ++column)
                check(column, 1, screen(graded));
            if (hdr) // An SDR lit draw maps its own light.
                check(3, 1, screen({4, 4, 4, .5}));
            auto plain = grade(shade);
            plain[3] = 1;
            check(0, 2, plain);
            check(1, 2, over(light({.15, .643, .934, .32}), {0, 0, 0, 1}));
        }
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("HDR Stage outputs bloom visible highlights and keep transparent halo coverage",
          "[gpu][spatial][hdr][bloom]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;

    const auto encode = [](double l) {
        const double c = std::clamp(l, 0.0, 1.0);
        return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
    };
    const auto decode = [](double s) {
        return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
    };
    // Reinhard keeps light above one distinguishable after the resolve.
    const auto display = [&](double l) { return encode(l / (1 + l)); };

    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    auto& renderer = fixture.renderer;
    REQUIRE(renderer.hdr_capability().supported);

    const auto make_pass = [&](Rect area, const QuadBatch& scene, std::optional<StageBloom> bloom,
                               StageOutputInspection inspection = StageOutputInspection::Final) {
        auto target = renderer.allocate_stage_surface(area);
        REQUIRE(target);
        StageSurfacePass pass{target.value(), area, scene, StageSurfaceEffect{}};
        pass.effect->requested_pipeline = ColorPipeline::Hdr;
        pass.effect->tone_mapping = ToneMapping::Reinhard;
        pass.effect->scratch_format = RenderSurfaceFormat::Rgba16f;
        pass.effect->bloom = bloom;
        pass.effect->inspection = inspection;
        return pass;
    };
    // Draws the pass and copies its surface 1:1 over an optional opaque backdrop.
    const auto render = [&](const StageSurfacePass& pass,
                            std::optional<Color> backdrop = std::nullopt) {
        begin_blend_frame(fixture);
        REQUIRE(renderer.draw_stage_surface_passes(std::span{&pass, 1}));
        QuadBatch present;
        if (backdrop)
            present.draw({.rect = pass.viewport, .color = *backdrop});
        QuadCommand quad;
        quad.rect = pass.viewport;
        quad.surface_source = pass.target->surface;
        quad.premultiplied_texture = true;
        present.draw(quad);
        renderer.draw_stage_canvas(present, {0, 0, blend_size, blend_size},
                                   WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
    };
    const auto at = [&](std::size_t x, std::size_t y) -> Rgba {
        const auto line = bgfx::getCaps()->originBottomLeft ? blend_size - 1 - y : y;
        const auto& pixel = fixture.pixels[line * blend_size + x];
        return {pixel[0] / 255.0, pixel[1] / 255.0, pixel[2] / 255.0, pixel[3] / 255.0};
    };
    const auto near = [](double actual, double expected) {
        CAPTURE(actual, expected);
        CHECK(std::abs(actual - expected) <= 2.5 / 255);
    };
    // `layers` additive copies of an sRGB color reach that multiple of its linear light.
    const auto light = [](QuadBatch& scene, Rect rect, Color color, int layers) {
        for (int i = 0; i < layers; ++i)
            scene.draw({.rect = rect,
                        .color = color,
                        .blend_mode = i ? StageBlendMode::add : StageBlendMode::normal});
    };

    SECTION("uniform light matches the extraction, level sum and resolve in closed form")
    {
        struct Case {
            Rect area;
            Color color;
            int layers;
            StageBloom bloom;
            std::array<double, 3> extracted;
        };
        const double half = decode(.5);
        const std::array cases{
            // Hard threshold above, at and below the light. k = 0 never divides.
            Case{{0, 0, 32, 32}, {1, 1, 1, 1}, 2, {1, 0, .5f, .7f}, {1, 1, 1}},
            Case{{0, 0, 32, 32}, {1, 1, 1, 1}, 1, {1, 0, .5f, .7f}, {0, 0, 0}},
            // Soft knee at the threshold: q = k = 0.5, so soft = 0.25 / 2.
            Case{{0, 0, 32, 32}, {1, 1, 1, 1}, 1, {}, {.125, .125, .125}},
            // The knee starts at t - k = 1.
            Case{{0, 0, 32, 32}, {1, 1, 1, 1}, 1, {2, .5f, .5f, .7f}, {0, 0, 0}},
            Case{{0, 0, 32, 32}, {.5f, .5f, .5f, 1}, 1, {0, 1, .5f, .7f}, {half, half, half}},
            // The brightest channel decides, so the hue survives.
            Case{{0, 0, 32, 32}, {1, .5f, 0, 1}, 2, {1, 0, .5f, .7f}, {1, half, 0}},
            // Odd and tiny surfaces keep normalized weights at their clamped edges.
            Case{{0, 0, 1, 1}, {1, 1, 1, 1}, 2, {1, 0, .5f, 1}, {1, 1, 1}},
            Case{{0, 0, 3, 1}, {1, 1, 1, 1}, 2, {1, 0, .5f, .7f}, {1, 1, 1}},
            Case{{0, 0, 37, 21}, {1, 1, 1, 1}, 2, {1, 0, .5f, .7f}, {1, 1, 1}},
            Case{{0, 0, 32, 32}, {1, 1, 1, 1}, 2, {1, 0, 16, 1}, {1, 1, 1}},
        };
        for (std::size_t i = 0; i < cases.size(); ++i) {
            CAPTURE(i);
            const auto& test = cases[i];
            QuadBatch scene;
            light(scene, test.area, test.color, test.layers);
            const double s = test.bloom.scatter;
            const double levels = 1 + s + s * s + s * s * s;
            const std::array color{test.color.r, test.color.g, test.color.b};
            for (const auto inspection :
                 {StageOutputInspection::Final, StageOutputInspection::BloomThreshold,
                  StageOutputInspection::Bloom}) {
                CAPTURE(static_cast<int>(inspection));
                render(make_pass(test.area, scene, test.bloom, inspection));
                for (const auto [x, y] :
                     {std::pair{0.f, 0.f}, {test.area.width - 1, test.area.height - 1}}) {
                    const auto pixel = at(static_cast<std::size_t>(x), static_cast<std::size_t>(y));
                    for (std::size_t c = 0; c < 3; ++c) {
                        const double bloom = test.extracted[c] * levels * test.bloom.intensity;
                        near(pixel[c], display(inspection == StageOutputInspection::BloomThreshold
                                                   ? test.extracted[c]
                                               : inspection == StageOutputInspection::Bloom
                                                   ? bloom
                                                   : decode(color[c]) * test.layers + bloom));
                    }
                }
            }
        }
    }

    SECTION("a single bright texel is extracted before it is averaged")
    {
        // Linear 4 averaged over the 4 x 4 footprint would stay below the threshold.
        const Rect area{0, 0, 16, 16};
        QuadBatch scene;
        light(scene, {4, 4, 1, 1}, {1, 1, 1, 1}, 4);
        // Without scatter only the first level remains. On an even size its weights are 5/32
        // for the texel's own block and 1/32 around it, then bilinear on the way up.
        render(make_pass(area, scene, StageBloom{1, 0, 1, 0}, StageOutputInspection::Bloom));
        const auto level = [](int x, int y) {
            if (x < 1 || x > 2 || y < 1 || y > 2)
                return 0.0;
            return x == 2 && y == 2 ? 3 * 5.0 / 32 : 3 * 1.0 / 32;
        };
        for (const auto [x, y] : {std::pair{4, 4}, {5, 5}, {3, 4}, {2, 2}, {6, 4}, {9, 9}}) {
            CAPTURE(x, y);
            // Pixel centers fall a quarter texel from the nearest level texel.
            const int left = (x - 1) >> 1, top = (y - 1) >> 1;
            const double fx = x % 2 ? .25 : .75, fy = y % 2 ? .25 : .75;
            const double expected =
                (level(left, top) * (1 - fx) + level(left + 1, top) * fx) * (1 - fy) +
                (level(left, top + 1) * (1 - fx) + level(left + 1, top + 1) * fx) * fy;
            near(at(x, y)[0], display(expected));
            near(at(x, y)[3], display(expected));
        }
    }

    SECTION("halos cover empty space without exceeding their alpha")
    {
        const Rect area{0, 0, 64, 64};
        const Rect sign{24, 24, 8, 8};
        const StageBloom bloom{1, .5f, 4, .7f};
        for (const Color color : {Color{1, 1, 1, 1}, Color{1, .3f, .1f, 1}}) {
            const bool neutral = color.g == 1;
            CAPTURE(neutral);
            QuadBatch scene;
            light(scene, sign, color, 4);
            const auto pass = make_pass(area, scene, bloom);
            render(pass);
            std::size_t halo = 0;
            bool bounded = true, covered = true;
            for (std::size_t y = 0; y < 64; ++y)
                for (std::size_t x = 0; x < 64; ++x) {
                    const auto p = at(x, y);
                    const double brightest = std::max({p[0], p[1], p[2]});
                    bounded &= brightest <= p[3];
                    if (x >= 24 && x < 32 && y >= 24 && y < 32)
                        continue;
                    covered &= brightest == p[3];
                    halo += p[3] > 0;
                }
            CHECK(bounded);
            CHECK(covered);
            CHECK(halo > 500);
            const auto transparent = at(36, 28);
            render(pass, Color{0, 0, 0, 1});
            for (std::size_t c = 0; c < 3; ++c)
                near(at(36, 28)[c], transparent[c]);
            render(pass, Color{1, 1, 1, 1});
            near(at(36, 28)[0], 1);
            near(at(36, 28)[2], 1 - transparent[3] + transparent[2]);
            if (neutral)
                near(at(36, 28)[2], 1);
            else
                CHECK(at(36, 28)[2] < .95);
        }
    }

    SECTION("only visible light glows")
    {
        const Rect area{0, 0, 32, 32};
        const Rect sign{8, 8, 16, 16};
        const StageBloom bloom{0, 0, 1, .7f};
        QuadBatch occluded;
        light(occluded, sign, {1, 1, 1, 1}, 4);
        occluded.draw({.rect = sign, .color = {0, 0, 0, 1}});
        render(make_pass(area, occluded, bloom));
        CHECK(at(16, 16) == Rgba{0, 0, 0, 1});
        CHECK(at(4, 16) == Rgba{0, 0, 0, 0});

        QuadBatch empty;
        light(empty, sign, {1, 1, 1, 0}, 4);
        render(make_pass(area, empty, bloom));
        CHECK(at(16, 16) == Rgba{0, 0, 0, 0});

        // An inverted mask over the 1 x 1 white texture hides the whole sign.
        const std::uint32_t white = 0xffffffff;
        fixture.sprite_texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8,
                                                       0, bgfx::copy(&white, sizeof(white)));
        for (const bool inverted : {false, true}) {
            QuadBatch masked;
            QuadCommand quad{.rect = sign, .color = {1, 1, 1, 1}};
            quad.visual_mask = VisualMaskDraw{.texture = {fixture.sprite_texture.idx},
                                              .u = {1, 0, 0},
                                              .v = {0, 1, 0},
                                              .invert = inverted};
            masked.draw(quad);
            render(make_pass(area, masked, bloom));
            CHECK((at(4, 16)[3] > 0) == !inverted);
        }

        // A low-alpha Add core over empty space never exceeds its own coverage.
        QuadBatch core;
        core.draw({.rect = sign, .color = {1, 1, 1, .25f}, .blend_mode = StageBlendMode::add});
        auto weak = make_pass(area, core, StageBloom{0, 0, 0, .7f});
        weak.effect->tone_mapping = ToneMapping::None;
        render(weak);
        near(at(16, 16)[3], .25);
        near(at(16, 16)[0], .25);
    }

    SECTION("bloom allocates and reserves only while it is effective")
    {
        const Rect area{0, 0, 32, 32};
        QuadBatch scene;
        light(scene, area, {1, 1, 1, 1}, 2);
        // Readback frames release idle targets, so every render allocates its own again.
        const auto allocated = [&](const StageSurfacePass& pass) {
            const auto before = renderer.spatial_render_counters().color_target_allocations;
            render(pass);
            return renderer.spatial_render_counters().color_target_allocations - before;
        };
        const auto plain = make_pass(area, scene, std::nullopt);
        const auto glowing = make_pass(area, scene, StageBloom{});
        CHECK(allocated(plain) == 1);
        CHECK(allocated(glowing) == 1 + stage_bloom_levels);
        renderer.set_force_hdr_unsupported_for_test("no half float");
        CHECK(allocated(glowing) == 1);
        near(at(16, 16)[0], 1);
        renderer.set_force_hdr_unsupported_for_test(std::nullopt);

        // Nine views each: ten fit into the 96 Stage views, the eleventh does not.
        std::vector<StageSurfacePass> many;
        for (int i = 0; i < 11; ++i)
            many.push_back(make_pass(area, scene, StageBloom{}));
        CHECK(renderer.validate_stage_surface_passes(std::span{many}.first(10)));
        const auto rejected = renderer.validate_stage_surface_passes(many);
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().front().code == "stage.surface_view_capacity");
        for (auto& pass : many)
            pass.effect->bloom.reset();
        CHECK(renderer.validate_stage_surface_passes(many));
    }
}

TEST_CASE("An authored HDR Canvas viewport reaches the screen with its bloom",
          "[gpu][spatial][hdr][bloom]")
{
    using namespace noveltea;
    using namespace noveltea::core;

    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    ColorResources resources;
    auto camera = canvas_node("camera");
    camera.attachments.emplace_back(Camera{Canvas2D{{blend_size, blend_size}, 1, 100}});
    const auto id = StageId::create("main").value();
    const StageMountKey mount{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                              StageMountSlotId::create("main").value()};
    const auto draw = [&](std::optional<StageBloom> bloom) {
        SpatialDefinitions definitions;
        definitions.stages.emplace(
            id, Stage{id,
                      StageSpace::Canvas2D,
                      {camera, canvas_artwork("sign", {48, 48, 32, 32}, {1, 1, 1, 1})},
                      {{{{}, {camera.id}}, ViewportOutput{}, {}, ColorPipeline::Hdr, bloom}}});
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(definitions, {{mount, id}}));
        const auto allocate = [&](Rect viewport) {
            return fixture.renderer.allocate_stage_surface(viewport);
        };
        StagePresentationBackend backend(resources, allocate, allocate);
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                  PresentationSnapshotRevision::from_number(1),
                                  {blend_size, blend_size}));
        auto plan = make_stage_draw_plan(backend.frame()->outputs, {blend_size, blend_size});
        REQUIRE(plan.outputs.size() == 1);
        begin_blend_frame(fixture);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(plan.surfaces));
        const auto& output = plan.outputs.front();
        fixture.renderer.draw_stage_canvas(output.world, output.viewport,
                                           WorldCompositionPass::Ordinary);
        for (const auto& overlay : plan.overlays)
            fixture.renderer.draw_stage_canvas(overlay.batch, output.viewport,
                                               WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
    };
    draw(std::nullopt);
    CHECK(canvas_pixel(fixture, 64, 64)[0] > .9);
    CHECK(canvas_pixel(fixture, 40, 64)[3] == 0);
    draw(StageBloom{.threshold = .5f});
    CHECK(canvas_pixel(fixture, 64, 64)[0] > .9);
    CHECK(canvas_pixel(fixture, 40, 64)[3] > .05);
}

TEST_CASE("Finished Stage images are stacked, sampled and masked, and failures keep one sample",
          "[gpu][spatial][hdr][bloom][postprocess]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    OutputTint tint;
    tint.install(fixture);
    FilteredResources resources(tint);
    const Rect full{0, 0, blend_size, blend_size};
    const auto feed = RenderSurfaceId::create("feed").value();
    const auto allocate = [&](Rect viewport) {
        return fixture.renderer.allocate_stage_surface(viewport);
    };
    const auto allocate_output = [&](const StageSurfaceSize& size, bool depth) {
        return fixture.renderer.allocate_stage_output_surface(size, depth);
    };
    StagePresentationBackend backend(resources, allocate, allocate, allocate_output);
    StageOccurrences occurrences;
    std::uint64_t revision = 0;
    const auto admit = [&](const RealizedStageFrame& frame) {
        DirectCanvasDemand demand;
        demand.add_frame(frame);
        fixture.renderer.set_direct_canvas_next_budget(demand.quads);
        return fixture.renderer.admit_direct_canvas(demand.batches, demand.quads);
    };
    const auto publish = [&](const SpatialDefinitions& definitions,
                             const std::vector<StageMount>& mounts) {
        REQUIRE(occurrences.recompose(definitions, mounts));
        REQUIRE(backend.reconcile(std::make_shared<const StageSnapshot>(occurrences.snapshot()),
                                  PresentationSnapshotRevision::from_number(++revision),
                                  {blend_size, blend_size}, admit));
    };
    // The live path: a retained image is shown only with the Canvas and input of its own sample.
    const auto show = [&]() -> Result<void, Diagnostics> {
        const auto* frame = backend.frame();
        auto plan = make_stage_draw_plan(frame->outputs, {blend_size, blend_size});
        plan.input_frame = snapshot_stage_draw_resources(*frame, frame->outputs);
        begin_blend_frame(fixture);
        const auto mark = fixture.renderer.mark_direct_canvas();
        REQUIRE(prepare_stage_direct_plans(fixture.renderer, plan));
        auto drawn = fixture.renderer.draw_stage_surface_passes(plan.surfaces);
        if (drawn && fixture.renderer.retained_stage_sample())
            drawn = restore_complete_stage_sample(fixture.renderer, mark, plan, frame, nullptr,
                                                  nullptr);
        else if (drawn) {
            install_complete_stage_sample(*frame, plan);
            backend.set_input_sample(plan.input_frame->outputs, plan.input_frame);
        }
        if (drawn)
            for (const auto& output : plan.outputs)
                if (output.prepared_world)
                    fixture.renderer.draw_direct_canvas(*output.prepared_world, output.viewport,
                                                        WorldCompositionPass::Ordinary);
                else
                    fixture.renderer.draw_stage_canvas(output.world, output.viewport,
                                                       WorldCompositionPass::Ordinary);
        if (drawn)
            for (const auto& overlay : plan.overlays)
                fixture.renderer.draw_stage_canvas(overlay.batch, full,
                                                   WorldCompositionPass::Ordinary);
        read_blend_pixels(fixture);
        return drawn;
    };

    // Asymmetric: a sign in the top left with an emissive gray face, dark to the chain's green.
    const auto camera = canvas_camera();
    auto sign = canvas_artwork("sign", {24, 16, 32, 32}, {.5f, .5f, .5f, 1});
    sign.attachments.emplace_back(Compositing{.emission = Emission{.strength = 3}});
    const auto sign_id = StageId::create("sign").value();
    const auto sign_stage = [&](std::variant<ViewportOutput, SurfaceOutput> target) {
        return Stage{sign_id,
                     StageSpace::Canvas2D,
                     {camera, sign},
                     {{{{}, {camera.id}},
                       std::move(target),
                       {tint_pass({1, .5f, 1, 1}), tint_pass({1, .5f, 1, 1})},
                       ColorPipeline::Hdr,
                       StageBloom{.threshold = .25f, .soft_knee = 0}}}};
    };
    const auto main_id = StageId::create("main").value();
    const auto main_stage = [&](std::vector<CanvasNode> nodes,
                                ColorPipeline pipeline = ColorPipeline::Sdr) {
        nodes.insert(nodes.begin(), camera);
        return Stage{main_id,
                     StageSpace::Canvas2D,
                     std::move(nodes),
                     {{{{}, {camera.id}}, ViewportOutput{}, {}, pipeline}}};
    };
    const StageSurfaceSource source{.surface = feed,
                                    .mount = StageMountSlotId::create("sign").value()};
    const auto monitor = [&](const char* id, Rect bounds) {
        auto node = canvas_node(id);
        node.attachments.emplace_back(Visual{.source = std::nullopt,
                                             .material = std::nullopt,
                                             .color = std::nullopt,
                                             .bounds = bounds,
                                             .surface = source});
        return node;
    };
    const std::vector<StageMount> mounts{{shell_mount("sign"), sign_id},
                                         {shell_mount("main"), main_id}};
    // Center of the sign, its glow, the mirrored empty corner.
    const std::array<std::pair<int, int>, 3> points{{{40, 32}, {64, 32}, {120, 120}}};
    const auto finished = [&] {
        SpatialDefinitions definitions;
        definitions.stages.emplace(sign_id, sign_stage(ViewportOutput{}));
        publish(definitions, {{shell_mount("sign"), sign_id}});
        REQUIRE(show());
        std::array<Rgba, 3> result;
        for (std::size_t i = 0; i < points.size(); ++i)
            result[i] = canvas_pixel(fixture, points[i].first, points[i].second);
        return result;
    };

    SECTION("one finished image serves the screen, a color feed and a live mask")
    {
        const auto image = finished();
        // The chain runs after the resolve, so it quarters green without changing coverage.
        CHECK(image[0][0] > .95);
        CHECK(std::abs(image[0][1] - image[0][0] / 4) <= 2.0 / 255);
        CHECK(image[1][3] > .05); // Halo coverage outside the sign.
        CHECK(image[1][3] < .95);
        CHECK(std::abs(image[1][1] - image[1][0] / 4) <= 2.0 / 255);
        CHECK(image[2][3] < image[1][3] / 4);

        // Stacked over blue.
        SpatialDefinitions stacked;
        stacked.stages.emplace(sign_id, sign_stage(ViewportOutput{}));
        stacked.stages.emplace(main_id, main_stage({canvas_artwork("wall", full, {0, 0, .5f, 1})}));
        publish(stacked, {{shell_mount("a-main"), main_id}, {shell_mount("b-sign"), sign_id}});
        REQUIRE(show());
        for (std::size_t i = 0; i < points.size(); ++i) {
            auto expected = image[i];
            expected[2] += .5 * (1 - image[i][3]);
            expected[3] = 1;
            check_pixel(fixture, points[i].first, points[i].second, expected);
        }
        // Without a chain the HDR output draws last, and its linear decode must not reach the wall.
        stacked.stages.at(sign_id).outputs.front().postprocess.clear();
        publish(stacked, {{shell_mount("a-main"), main_id}, {shell_mount("b-sign"), sign_id}});
        REQUIRE(show());
        check_pixel(fixture, points[2].first, points[2].second, {0, 0, .5, 1});

        for (const auto pipeline : {ColorPipeline::Sdr, ColorPipeline::Hdr}) {
            CAPTURE(pipeline == ColorPipeline::Hdr);
            SpatialDefinitions shared;
            shared.stages.emplace(sign_id, sign_stage(SurfaceOutput{feed}));
            auto color = main_stage({monitor("monitor", full)}, pipeline);
            shared.stages.insert_or_assign(main_id, color);
            publish(shared, mounts);
            REQUIRE(show());
            for (std::size_t i = 0; i < points.size(); ++i)
                check_pixel(fixture, points[i].first, points[i].second, image[i]);

            // Alpha masks white by the finished coverage, halo included. Both consumers share
            // one producer.
            auto masked = canvas_artwork("masked", full, {1, 1, 1, 1});
            masked.attachments.emplace_back(Compositing{
                .mask = VisualMask{.source = source,
                                   .channel = stage_node_registry::VisualMaskChannel::a}});
            shared.stages.insert_or_assign(
                main_id, main_stage({masked, monitor("second", {120, 0, 8, 8})}, pipeline));
            publish(shared, mounts);
            CHECK(make_stage_draw_plan(backend.frame()->outputs, {blend_size, blend_size})
                      .surfaces.size() == (pipeline == ColorPipeline::Hdr ? 2 : 1));
            REQUIRE(show());
            for (std::size_t i = 0; i < points.size(); ++i) {
                const auto a = image[i][3];
                check_pixel(fixture, points[i].first, points[i].second, {a, a, a, a});
            }
        }
    }

    SECTION("capability fallback drops the glow and Compositing emission but keeps the chain")
    {
        fixture.renderer.set_force_hdr_unsupported_for_test("forced for composition");
        (void)fixture.renderer.take_stage_diagnostics();
        for (int frame = 0; frame < 2; ++frame) {
            const auto image = finished();
            check_blend(image[0], {.5, .125, .5, 1});
            check_blend(image[1], {});
        }
        const auto warnings = fixture.renderer.take_stage_diagnostics();
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().code == "stage.hdr_fallback");
    }

    SECTION("a failed feed keeps the Canvas placement and input it was shown with")
    {
        auto moving = monitor("monitor", {0, 0, 64, 64});
        moving.attachments.emplace_back(
            InputRegion{.id = InputRegionId::create("hit").value(), .shape = Rect{0, 0, 64, 64}});
        moving.ambient_motion = MotionTrack{
            .id = MotionTrackId::create("ambient").value(),
            .duration_ms = 1000,
            .root = MotionSegment{1000, MotionOscillate{.target = {},
                                                        .kind = MotionOscillationKind::Horizontal,
                                                        .amplitude = .5,
                                                        .period_ms = 1000,
                                                        .space = MotionSpace::Viewport,
                                                        .clock = LayoutClockDomain::Gameplay}},
            .loop = MotionTrackLoop::Loop,
            .blend = MotionBlend::Additive,
            .clock = LayoutClockDomain::Gameplay};
        SpatialDefinitions definitions;
        definitions.stages.emplace(sign_id, sign_stage(SurfaceOutput{feed}));
        definitions.stages.emplace(main_id, main_stage({moving}));
        publish(definitions, mounts);
        RuntimeClockUpdate clock;
        backend.realize(clock);
        REQUIRE(show());
        const auto baseline = fixture.pixels;
        const auto hit = backend.pick({8, 8});
        REQUIRE(hit);

        clock.gameplay_time = clock.unscaled_presentation_time = std::chrono::milliseconds(250);
        backend.realize(clock);
        fixture.renderer.set_shader_material_project(nullptr);
        for (int attempt = 0; attempt < 2; ++attempt) {
            REQUIRE(show());
            CHECK(fixture.renderer.retained_stage_sample());
            CHECK(fixture.pixels == baseline);
            CHECK(backend.pick({8, 8}) == hit);
        }
        // A new revision owns new surfaces, so the previous image cannot stand in for it.
        const auto generation = backend.generation();
        publish(definitions, {{shell_mount("sign"), sign_id}, {shell_mount("other"), main_id}});
        CHECK(backend.generation() != generation);
        CHECK_FALSE(backend.frame()->complete_sample);
        CHECK_FALSE(show());

        fixture.renderer.set_shader_material_project(&tint.materials);
        backend.realize(clock);
        REQUIRE(show());
        CHECK_FALSE(fixture.renderer.retained_stage_sample());
    }
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}

TEST_CASE("Two processed Room endpoints fill the Stage views and share one memory budget",
          "[gpu][spatial][hdr][bloom][postprocess]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    DebugCompositionFixture fixture;
    initialize_blend_fixture(fixture);
    OutputTint tint;
    tint.install(fixture);
    FilteredResources resources(tint);
    const auto allocate = [&](Rect viewport) {
        return fixture.renderer.allocate_stage_surface(viewport);
    };
    const auto allocate_depth = [&](Rect viewport) {
        return fixture.renderer.allocate_stage_surface(viewport, true);
    };
    StagePresentationBackend backend(
        resources, allocate, allocate_depth,
        [&](const StageSurfaceSize& size, bool depth) {
            return fixture.renderer.allocate_stage_output_surface(size, depth);
        },
        [&](Rect area, const StageSurfaceSize* size) {
            return fixture.renderer.allocate_stage_group_surface(area, size);
        });
    const std::vector<StageOutputPass> chain(4, tint_pass({1, 1, 1, 1}));
    const auto world_id = StageId::create("world").value();
    const auto canvas_id = StageId::create("canvas").value();
    const auto world_stage = [&](StageSurfaceSize size) {
        auto camera = canvas_node("camera");
        camera.attachments.emplace_back(Camera{Orthographic3D{2, .1f, 10}});
        auto art = canvas_artwork("art", {-1, -1, 2, 2}, {1, 1, 1, 1});
        art.transform.position = {0, 0, -4};
        return Stage{world_id,
                     StageSpace::World3D,
                     {camera, art},
                     {{{{}, {camera.id}},
                       SurfaceOutput{RenderSurfaceId::create("world").value(), size},
                       chain,
                       ColorPipeline::Hdr,
                       StageBloom{}}}};
    };
    const auto canvas_stage = [&](StageSurfaceSize size) {
        const auto camera = canvas_camera();
        std::vector<CanvasNode> nodes{camera};
        for (int i = 0; i < 4; ++i) {
            auto group = blurred_group(
                {canvas_artwork("child", {float(30 * i), 20, 20, 60}, {1, 1, 1, 1})}, 8);
            group.id = StageNodeId::create("group-" + std::to_string(i)).value();
            std::get<Compositing>(group.attachments.back()).emission = Emission{.strength = 2};
            nodes.push_back(std::move(group));
        }
        return Stage{canvas_id,
                     StageSpace::Canvas2D,
                     std::move(nodes),
                     {{{{}, {camera.id}},
                       SurfaceOutput{RenderSurfaceId::create("canvas").value(), size},
                       chain,
                       ColorPipeline::Hdr,
                       StageBloom{}}}};
    };
    StageOccurrences occurrences;
    std::uint64_t revision = 0;
    // Each endpoint is its own revision with its own surfaces.
    const auto endpoint = [&](std::vector<Stage> stages) {
        SpatialDefinitions definitions;
        std::vector<StageMount> mounts;
        for (auto& stage : stages) {
            mounts.push_back({shell_mount(stage.id.text().c_str()), stage.id});
            definitions.stages.emplace(stage.id, std::move(stage));
        }
        REQUIRE(occurrences.recompose(definitions, mounts));
        const auto published = backend.reconcile(
            std::make_shared<const StageSnapshot>(occurrences.snapshot()),
            PresentationSnapshotRevision::from_number(++revision), {blend_size, blend_size});
        REQUIRE(published);
        return make_stage_draw_plan(backend.frame()->outputs, {blend_size, blend_size}).surfaces;
    };
    const auto join = [](std::vector<StageSurfacePass> first,
                         const std::vector<StageSurfacePass>& second) {
        first.insert(first.end(), second.begin(), second.end());
        return first;
    };
    const auto code = [](const auto& result) {
        return result ? std::string{} : result.error().front().code;
    };
    const auto bytes = [](std::span<const StageSurfacePass> passes) {
        std::uint64_t total = 0;
        for (const auto& pass : passes) {
            const auto pixels = [](RenderSurfaceExtent extent) {
                return std::uint64_t{extent.width} * extent.height;
            };
            const auto extent = pass.target->extent;
            const auto& effect = pass.effect.value();
            const std::uint64_t depth =
                std::holds_alternative<WorldMeshBatch>(pass.content) ? 4 : 0;
            total += pixels(extent) *
                     (render_surface_bytes_per_pixel(pass.target->format) + 8 + 2 * depth);
            for (std::size_t i = 0; i < effect.intermediates.size(); ++i)
                total += pixels(effect.intermediates[i]) *
                         render_surface_bytes_per_pixel(effect.intermediate_format(i));
            auto level = extent;
            for (int i = 0; effect.bloom && i < 4; ++i) {
                level = {static_cast<std::uint16_t>((level.width + 1) / 2),
                         static_cast<std::uint16_t>((level.height + 1) / 2)};
                total += pixels(level) * 8;
            }
        }
        return total;
    };

    SECTION("one fallback pass needs only one RGBA8 intermediate and no resolve view")
    {
        fixture.renderer.set_force_hdr_unsupported_for_test("No float targets");
        auto canvas = canvas_stage(StageSurfaceExtent{128, 128});
        canvas.nodes.erase(canvas.nodes.begin() + 1, canvas.nodes.end());
        canvas.outputs.front().postprocess = {chain.front()};
        const auto passes = endpoint({canvas});
        REQUIRE(passes.size() == 1);
        constexpr std::uint64_t needed = 3u * 128 * 128 * 4;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        const auto cost = fixture.renderer.stage_output_cost(passes.front());
        CHECK(cost.pipeline.effective == "sdr");
        CHECK(cost.passes == 3);
        CHECK(cost.bytes == needed);
#endif
        fixture.renderer.set_effect_memory_limit_for_test(needed - 1);
        CHECK(code(fixture.renderer.validate_stage_surface_passes(passes)) ==
              "stage.effect_memory_capacity");
        fixture.renderer.set_effect_memory_limit_for_test(needed);
        REQUIRE(fixture.renderer.validate_stage_surface_passes(passes));
        begin_blend_frame(fixture);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(passes));
        CHECK_FALSE(fixture.renderer.retained_stage_sample());
        read_blend_pixels(fixture);
    }

    SECTION("exactly 96 views, then retained endpoints that cost none")
    {
        const StageSurfaceScale scale{};
        const auto source = endpoint({world_stage(scale), canvas_stage(scale)});
        const auto target = endpoint({world_stage(scale), canvas_stage(scale)});
        REQUIRE(source.size() == 6);
        std::uint32_t views = 0;
        for (const auto& pass : source)
            views += 2 + pass.effect->filter_views + (pass.effect->bloom ? 7 : 0);
        CHECK(views == 14 + 14 + 4 * 5);

        const auto both = join(source, target);
        CHECK(code(fixture.renderer.validate_stage_surface_passes(both)).empty());
        // Producers and leases still have room, so only the views reject one more producer.
        auto spare = allocate({0, 0, 8, 8});
        REQUIRE(spare);
        QuadBatch white;
        white.draw_colored_quad({0, 0, 8, 8}, {1, 1, 1, 1});
        const std::vector<StageSurfacePass> extra{{spare.value(), {0, 0, 8, 8}, white}};
        begin_blend_frame(fixture);
        const auto before = fixture.renderer.spatial_render_counters();
        CHECK(code(fixture.renderer.draw_stage_surface_passes(join(both, extra), {}, true)) ==
              "stage.surface_view_capacity");
        CHECK(fixture.renderer.spatial_render_counters().passes == before.passes);
        CHECK(fixture.renderer.spatial_render_counters().color_target_allocations ==
              before.color_target_allocations);
        REQUIRE(fixture.renderer.draw_stage_surface_passes(both));
        CHECK_FALSE(fixture.renderer.retained_stage_sample());
        read_blend_pixels(fixture);

        // Next frame: both endpoints are complete, so admission has every view free again.
        begin_blend_frame(fixture);
        CHECK(fixture.renderer.draw_stage_surface_passes(join(both, extra), {}, true));
        read_blend_pixels(fixture);

        // Resizing keeps the old revision leased until its replacement is admitted.
        const auto resized =
            endpoint({world_stage(StageSurfaceScale{.5}), canvas_stage(StageSurfaceScale{.5})});
        std::uint64_t needed = bytes(resized);
        for (const auto& pass : both)
            needed += std::uint64_t{pass.target->extent.width} * pass.target->extent.height *
                      (render_surface_bytes_per_pixel(pass.target->format) +
                       (std::holds_alternative<WorldMeshBatch>(pass.content) ? 4 : 0));
        fixture.renderer.set_effect_memory_limit_for_test(needed - 1);
        const auto refused = fixture.renderer.validate_stage_surface_passes(resized);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().front().code == "stage.effect_memory_capacity");
        fixture.renderer.set_effect_memory_limit_for_test(needed);
        CHECK(code(fixture.renderer.validate_stage_surface_passes(resized)).empty());
    }

    SECTION("a 4K World pair fits, and a lower device limit names what filled it")
    {
        const StageSurfaceExtent uhd{3840, 2160};
        const auto source = endpoint({world_stage(uhd)});
        const auto target = endpoint({world_stage(uhd)});
        const auto pair = join(source, target);
        // Per World: scratch 8 + 4, public 4 + 4, chain 2 * 4 bytes and four bloom levels.
        constexpr std::uint64_t world =
            3840ull * 2160 * 28 + 8 * (1920ull * 1080 + 960 * 540 + 480 * 270 + 240 * 135);
        CHECK(bytes(pair) == 2 * world);
        CHECK(code(fixture.renderer.validate_stage_surface_passes(pair)).empty());

        // A 4K Canvas with padded groups does not fit beside the pair.
        const auto feeds = endpoint({canvas_stage(uhd)});
        CHECK(bytes(join(pair, feeds)) > 768ull * 1024 * 1024);
        CHECK(code(fixture.renderer.validate_stage_surface_passes(join(pair, feeds))) ==
              "stage.effect_memory_capacity");
        CHECK(code(fixture.renderer.validate_stage_surface_passes(pair)).empty());

        fixture.renderer.set_effect_memory_limit_for_test(2 * world);
        CHECK(code(fixture.renderer.validate_stage_surface_passes(pair)).empty());
        fixture.renderer.set_effect_memory_limit_for_test(2 * world - 1);
        const auto refused = fixture.renderer.validate_stage_surface_passes(pair);
        REQUIRE_FALSE(refused);
        const auto& message = refused.error().front().message;
        CAPTURE(message);
        CHECK(message.find("demand " + std::to_string(2 * world)) != std::string::npos);
        CHECK(message.find("limit " + std::to_string(2 * world - 1)) != std::string::npos);
        CHECK(message.find("outputs=2") != std::string::npos);
    }
    fixture.renderer.set_shader_material_project(nullptr);
    fixture.assets.clear_supplemental_leases_on_owner();
}
