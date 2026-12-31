#include "render/bgfx/render_surface_pool.hpp"
#include "render/bgfx/render_host.hpp"
#include "render/bgfx/stage_producer_schedule.hpp"

#include <catch2/catch_test_macros.hpp>

#include <set>

using namespace noveltea;
using namespace noveltea::bgfx_backend;

namespace {
auto allocate_surface(RenderSurfaceExtent) { return std::optional{RenderSurfaceResource{42, 13}}; }
} // namespace

TEST_CASE("Render surface logical UVs preserve cropped coordinates on either texture origin",
          "[render][render-surface]")
{
    const Rect uv{.125f, .25f, .5f, .125f};
    CHECK(orient_surface_uv(uv, false) == uv);
    CHECK(orient_surface_uv(uv, true) == Rect{.125f, .75f, .5f, -.125f});
    CHECK(orient_surface_uv({0, 0, 1, 1}, true) == Rect{0, 1, 1, -1});
}

TEST_CASE("Depth attachment ownership follows the same generational surface lease",
          "[render][render-surface]")
{
    RenderSurfacePool pool;
    const auto color = pool.acquire({64, 64}, allocate_surface).value();
    CHECK(pool.resolve(color).value().depth_texture == UINT16_MAX);
    const auto depth = pool.acquire({64, 64},
                                    [](RenderSurfaceExtent) {
                                        return std::optional{RenderSurfaceResource{43, 14, 44}};
                                    })
                           .value();
    CHECK(pool.resolve(depth).value().depth_texture == 44);
    REQUIRE(pool.release(depth));
    CHECK_FALSE(pool.live(depth));
    const auto recycled = pool.acquire({64, 64}, allocate_surface).value();
    CHECK(recycled.slot == depth.slot);
    CHECK(pool.resolve(recycled).value().depth_texture == UINT16_MAX);
}

TEST_CASE("Shadow depth-only surface is shared by ordered camera consumers",
          "[render][render-surface]")
{
    STATIC_REQUIRE(RenderSurfacePool::capacity == 32);
    STATIC_REQUIRE(layout_surface_producer_capacity == 24);
    STATIC_REQUIRE(native_video_view_capacity == 104);
    STATIC_REQUIRE(simulation_view_begin == 104);
    STATIC_REQUIRE(simulation_view_capacity == 64);
    STATIC_REQUIRE(simulation_view_begin + simulation_view_capacity <= stage_producer_begin);
    STATIC_REQUIRE(shadow_producer_begin == 168);
    STATIC_REQUIRE(shadow_producer_capacity == 16);
    STATIC_REQUIRE(layout_surface_view_begin == 184);
    STATIC_REQUIRE(stage_view_capacity == 96);
    STATIC_REQUIRE(stage_producer_capacity == 24);
    STATIC_REQUIRE(stage_producer_intermediate_capacity == 6);
    RenderSurfacePool pool;
    FrameSurfaceProducers frame;
    const auto shadow = pool.acquire({64, 64},
                                     [](RenderSurfaceExtent) {
                                         RenderSurfaceResource resource;
                                         resource.framebuffer = 13;
                                         resource.depth_texture = 42;
                                         return std::optional{resource};
                                     })
                            .value();
    const auto camera_a = pool.acquire({64, 64}, allocate_surface).value();
    const auto camera_b = pool.acquire({64, 64}, allocate_surface).value();
    const auto resource = pool.resolve(shadow).value();
    CHECK(resource.texture == UINT16_MAX);
    CHECK(resource.has_depth());
    CHECK(resource.sampler_texture() == 42);
    const std::array passes{
        RenderPassDeclaration{camera_a, {shadow}, stage_producer_begin, stage_producer_begin},
        RenderPassDeclaration{camera_b,
                              {shadow},
                              static_cast<std::uint16_t>(stage_producer_begin + 1),
                              static_cast<std::uint16_t>(stage_producer_begin + 1)},
        RenderPassDeclaration{shadow, {}, shadow_producer_begin, shadow_producer_begin}};
    REQUIRE(frame.declare_passes(pool, passes));
    CHECK(frame.sample(pool, shadow, stage_producer_begin).value().sampler_texture() == 42);
    CHECK_FALSE(frame.sample(pool, shadow, shadow_producer_begin));
}

TEST_CASE("RenderHost allocates depth only for explicit color-depth targets",
          "[gpu][render][render-surface]")
{
    Platform platform;
    REQUIRE(platform.initialize(
        {.title = "Render surface regression", .width = 64, .height = 64, .vsync = false}));
    RenderHost host;
    const auto handles = platform.native_window_handles();
    REQUIRE(host.initialize({.native_display = handles.display,
                             .native_window = handles.window,
                             .native_window_type = handles.type,
                             .vsync = false},
                            {64, 64}));
    const auto color = host.create_color_surface({64, 64});
    REQUIRE(color);
    CHECK(host.spatial_render_counters().color_target_allocations == 1);
    CHECK(host.spatial_render_counters().depth_target_allocations == 0);
    const auto depth = host.create_color_depth_surface({64, 64});
    REQUIRE(depth);
    CHECK(host.spatial_render_counters().color_target_allocations == 2);
    CHECK(host.spatial_render_counters().depth_target_allocations == 1);
    const auto shadow = host.create_shadow_surface({64, 64});
    REQUIRE(shadow);
    CHECK(host.spatial_render_counters().color_target_allocations == 2);
    CHECK(host.spatial_render_counters().depth_target_allocations == 2);
    CHECK(host.texture_index(shadow.value()) == UINT16_MAX);
    CHECK(host.has_depth(shadow.value()));
    host.begin_frame();
    REQUIRE(host.declare_producer(shadow.value(), shadow_producer_begin, shadow_producer_begin));
    auto shadow_pass = host.pass(shadow_producer_begin);
    REQUIRE(shadow_pass.set_target(shadow.value()));
    bgfx::setViewRect(shadow_producer_begin, 0, 0, 64, 64);
    bgfx::setViewClear(shadow_producer_begin, BGFX_CLEAR_DEPTH, 0, 1.f, 0);
    shadow_pass.touch();
    REQUIRE(host.sampler_texture(shadow.value(), layout_surface_view_begin));
    REQUIRE(host.declare_producer(depth.value(), 0, 0));
    auto pass = host.pass(0);
    REQUIRE(pass.set_target(depth.value()));
    bgfx::setViewRect(0, 0, 0, 64, 64);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0, 1.f, 0);
    pass.touch();
    REQUIRE(host.sampler_texture(depth.value(), 1));
    host.frame();
    CHECK(host.release_surface(shadow.value()));
    CHECK(host.release_surface(depth.value()));
    CHECK_FALSE(host.live(depth.value()));
    CHECK(host.live(color.value()));
    CHECK(host.release_surface(color.value()));
    host.frame();
}

TEST_CASE("Model morph buffers reuse publications and isolate simultaneous samples and geometry",
          "[gpu][render][model][morph]")
{
    Platform platform;
    REQUIRE(platform.initialize(
        {.title = "Morph pool regression", .width = 64, .height = 64, .vsync = false}));
    RenderHost host;
    const auto handles = platform.native_window_handles();
    REQUIRE(host.initialize({.native_display = handles.display,
                             .native_window = handles.window,
                             .native_window_type = handles.type,
                             .vsync = false},
                            {64, 64}));
    using namespace core;
    auto source = std::make_shared<PreparedModelPrimitive>();
    source->vertices.resize(3);
    source->morph_deltas = {{{0, {1, 0, 0}}}};
    auto replacement = std::make_shared<PreparedModelPrimitive>(*source);
    replacement->morph_deltas = {{{0, {2, 0, 0}}}};

    // The pre-pass only reads static handle identities and immutable CPU data.
    // Reuse the numeric identities to simulate a replaced asset generation.
    const auto make_pass = [&](std::uint64_t revision, float weight,
                               std::shared_ptr<const PreparedModelPrimitive> primitive) {
        WorldMeshCommand command{};
        command.model = ModelDrawBuffers{17,           18, ModelAlphaMode::Opaque, .5f, false,
                                         {0, 0, 1, 1}, 0,  {{0, weight}}};
        command.model->revision = revision;
        command.model->occurrence = 1;
        command.model->morph_source = std::move(primitive);
        WorldMeshBatch batch{};
        batch.commands.push_back(std::move(command));
        return StageSurfacePass{{}, {0, 0, 64, 64}, std::move(batch)};
    };
    const auto model = [](const StageSurfacePass& pass) -> const ModelDrawBuffers& {
        return *std::get<WorldMeshBatch>(pass.content).commands.front().model;
    };
    const auto count = [&] {
        return host.spatial_render_counters().dynamic_morph_vertex_buffer_allocations;
    };
    const auto prepare = [&](StageSurfacePass& pass) {
        REQUIRE(host.prepare_model_deformation(std::span(&pass, 1)));
    };

    auto rest = make_pass(1, 0, source);
    prepare(rest);
    CHECK(model(rest).vertex_kind == ModelDrawBuffers::VertexKind::Static);
    CHECK(model(rest).vertices == 17);
    CHECK(count() == 0);

    auto active = make_pass(1, 1, source);
    auto second_camera = active;
    prepare(active);
    prepare(second_camera);
    REQUIRE(model(active).vertex_kind == ModelDrawBuffers::VertexKind::Dynamic);
    CHECK(model(active).vertices == model(second_camera).vertices);
    CHECK(count() == 1);

    auto incoming = make_pass(2, .75f, source);
    prepare(incoming);
    CHECK(model(incoming).vertices != model(active).vertices);
    CHECK(count() == 2);

    auto changed_source = make_pass(1, 1, replacement);
    prepare(changed_source);
    CHECK(model(changed_source).vertices != model(active).vertices);
    CHECK(count() == 3);

    host.frame();
    for (std::uint64_t revision = 3; revision < 30; ++revision) {
        auto animated = make_pass(revision, .1f + float(revision) / 100, source);
        prepare(animated);
        CHECK(model(animated).vertices == model(active).vertices);
        CHECK(count() == 3);
        host.frame();
    }
    auto pause = make_pass(1, 0, source);
    prepare(pause);
    CHECK(model(pause).vertex_kind == ModelDrawBuffers::VertexKind::Static);
    CHECK(count() == 3);
    host.frame();
    auto resume = make_pass(1, .5f, source);
    prepare(resume);
    CHECK(model(resume).vertices == model(active).vertices);
    CHECK(count() == 3);
    for (int i = 0; i < 10; ++i)
        host.frame();
    auto after_idle = make_pass(1, .5f, source);
    prepare(after_idle);
    CHECK(count() == 4);

    auto masked_source = std::make_shared<PreparedModelPrimitive>(*source);
    masked_source->mouth_mask = {255, 0, 0};
    const auto make_masked = [&](float mouth_override,
                                 std::shared_ptr<const PreparedModelPrimitive> primitive) {
        auto pass = make_pass(1, 0, std::move(primitive));
        auto& draw = *std::get<WorldMeshBatch>(pass.content).commands.front().model;
        draw.masked_morph_weights = {{0, 1}};
        draw.mouth_override = mouth_override;
        return pass;
    };
    auto expression = make_masked(0, masked_source);
    auto overridden = make_masked(1, masked_source);
    auto repeated = overridden;
    auto unmasked = make_pass(1, 1, masked_source);
    for (auto* pass : {&expression, &overridden, &repeated, &unmasked})
        prepare(*pass);
    CHECK(model(overridden).vertices != model(expression).vertices);
    CHECK(model(repeated).vertices == model(overridden).vertices);
    CHECK(model(unmasked).vertices != model(expression).vertices);
    CHECK(model(unmasked).vertices != model(overridden).vertices);
    CHECK(count() == 7);

    // Without coverage the override cannot change the result, so the buffer is shared.
    auto uncovered = make_masked(0, replacement);
    auto uncovered_overridden = make_masked(1, replacement);
    prepare(uncovered);
    prepare(uncovered_overridden);
    CHECK(model(uncovered).vertices == model(uncovered_overridden).vertices);
    CHECK(count() == 8);
}

TEST_CASE("Render surface leases expire and bounded allocation fails without recycling live slots",
          "[render][render-surface]")
{
    RenderSurfacePool pool;
    REQUIRE_FALSE(pool.acquire({0, 64}, allocate_surface));
    REQUIRE_FALSE(pool.acquire(
        {64, 64}, [](RenderSurfaceExtent) { return std::optional<RenderSurfaceResource>{}; }));
    std::vector<RenderSurface> leases;
    for (std::size_t i = 0; i < RenderSurfacePool::capacity; ++i) {
        const auto lease = pool.acquire({64, 64}, allocate_surface);
        REQUIRE(lease);
        leases.push_back(lease.value());
    }
    const auto exhausted = pool.acquire({64, 64}, allocate_surface);
    REQUIRE_FALSE(exhausted);
    CHECK(exhausted.error().code == "render_surface.pool_exhausted");
    REQUIRE(pool.release(leases.front()));
    REQUIRE_FALSE(pool.resolve(leases.front()));
    const auto recycled = pool.acquire({128, 128}, allocate_surface);
    REQUIRE(recycled);
    CHECK(recycled.value().slot == leases.front().slot);
    CHECK(recycled.value().generation != leases.front().generation);
    CHECK(pool.resolve(recycled.value()).value().texture == 42);
    RenderSurfacePool other;
    const auto foreign = other.acquire({128, 128}, allocate_surface).value();
    CHECK_FALSE(pool.live(foreign));
    CHECK_FALSE(other.live(recycled.value()));
    std::size_t retired = 0;
    pool.invalidate([&](RenderSurfaceResource) { ++retired; });
    CHECK(retired == RenderSurfacePool::capacity);
    CHECK_FALSE(pool.live(recycled.value()));
}

TEST_CASE("Render surface scheduling rejects invalid producers and sampler dependencies",
          "[render][render-surface]")
{
    RenderSurfacePool pool;
    const auto a = pool.acquire({64, 64}, allocate_surface).value();
    const auto b = pool.acquire({64, 64}, allocate_surface).value();
    const auto c = pool.acquire({64, 64}, allocate_surface).value();
    const auto schedule = [&](std::vector<RenderPassDeclaration> passes) {
        return schedule_render_passes(pool, passes);
    };
    const auto valid = schedule({{b, {a}}, {a, {}}, {c, {}}, {std::nullopt, {b, c}}});
    REQUIRE(valid);
    CHECK(valid.value() == std::vector<std::size_t>{1, 0, 2, 3});
    const auto feedback = schedule({{a, {a}}});
    REQUIRE_FALSE(feedback);
    CHECK(feedback.error().code == "render_pass.feedback");
    const auto cycle = schedule({{a, {b}}, {b, {a}}});
    REQUIRE_FALSE(cycle);
    CHECK(cycle.error().code == "render_pass.cycle");
    const auto missing = schedule({{a, {b}}});
    REQUIRE_FALSE(missing);
    CHECK(missing.error().code == "render_pass.missing_producer");
    const auto duplicate = schedule({{a, {}}, {a, {}}});
    REQUIRE_FALSE(duplicate);
    CHECK(duplicate.error().code == "render_pass.multiple_producers");
    REQUIRE(pool.release(b));
    const auto stale = schedule({{a, {b}}});
    REQUIRE_FALSE(stale);
    CHECK(stale.error().code == "render_surface.stale");
}

TEST_CASE("Frame sampler binding enforces producer ownership and view order",
          "[render][render-surface]")
{
    RenderSurfacePool pool;
    FrameSurfaceProducers frame;
    const auto a = pool.acquire({64, 64}, allocate_surface).value();
    const auto b = pool.acquire({64, 64}, allocate_surface).value();
    REQUIRE(frame.declare(pool, a, 10));
    REQUIRE(frame.declare(pool, b, 20));
    const auto sampled = frame.sample(pool, a, 20, b);
    REQUIRE(sampled);
    CHECK(sampled.value().texture == 42);
    CHECK(frame.sample(pool, a, 10, a).error().code == "render_pass.feedback");
    CHECK(frame.sample(pool, b, 10, a).error().code == "render_pass.order");
    CHECK(frame.declare(pool, a, 30).error().code == "render_pass.multiple_producers");
    REQUIRE(pool.release(a));
    const auto recycled = pool.acquire({128, 128}, allocate_surface).value();
    CHECK(frame.sample(pool, a, 30).error().code == "render_surface.stale");
    CHECK(frame.sample(pool, recycled, 30).error().code == "render_pass.missing_producer");
    frame.begin_frame();
    CHECK(frame.sample(pool, b, 30).error().code == "render_pass.missing_producer");
    REQUIRE(frame.declare(pool, recycled, 10));
    CHECK(frame.sample(pool, recycled, 20));
}

TEST_CASE("Render host groups publish only complete valid dependency plans",
          "[render][render-surface]")
{
    RenderSurfacePool pool;
    FrameSurfaceProducers frame;
    const auto a = pool.acquire({64, 64}, allocate_surface).value();
    const auto b = pool.acquire({64, 64}, allocate_surface).value();
    const auto c = pool.acquire({64, 64}, allocate_surface).value();
    REQUIRE(frame.declare(pool, a, 10));
    const std::array invalid = {RenderPassDeclaration{b, {c}, 20, 20},
                                RenderPassDeclaration{c, {b}, 30, 30}};
    const auto cycle = frame.declare_passes(pool, invalid);
    REQUIRE_FALSE(cycle);
    CHECK(cycle.error().code == "render_pass.cycle");
    CHECK(frame.sample(pool, b, 40).error().code == "render_pass.missing_producer");
    const std::array inverted = {RenderPassDeclaration{b, {a}, 9, 20}};
    REQUIRE_FALSE(frame.declare_passes(pool, inverted));
    CHECK(frame.sample(pool, b, 40).error().code == "render_pass.missing_producer");
    const std::array valid = {RenderPassDeclaration{c, {b}, 30, 30},
                              RenderPassDeclaration{b, {a}, 20, 20},
                              RenderPassDeclaration{std::nullopt, {c}, 40, 40}};
    REQUIRE(frame.declare_passes(pool, valid));
    CHECK(frame.sample(pool, c, 40));
    CHECK(frame.target(pool, b, 20));
    CHECK(frame.target(pool, b, 21).error().code == "render_pass.output_view");
    REQUIRE(pool.release(b));
    const auto replacement = pool.acquire({128, 128}, allocate_surface).value();
    REQUIRE(frame.declare(pool, replacement, 50));
    CHECK(frame.sample(pool, replacement, 60));
    CHECK(frame.sample(pool, b, 60).error().code == "render_surface.stale");
}

TEST_CASE("Render surface intervals share one view window without tying slots to views",
          "[render][render-surface]")
{
    // Retained samples sit directly before the Stage window.
    STATIC_REQUIRE(stage_retained_sample_view == 663);
    STATIC_REQUIRE(stage_producer_begin == 664);
    STATIC_REQUIRE(presentation_view_base == 760);
    constexpr std::uint32_t device_views = 1024;

    StageProducerLedger mixed;
    CHECK(mixed.reserve(2, device_views).value() == StageProducerInterval{0, 664, 665});
    CHECK(mixed.reserve(4, device_views).value() == StageProducerInterval{1, 666, 669});
    CHECK(mixed.reserve(1, device_views).value() == StageProducerInterval{2, 670, 670});
    CHECK(mixed.reserve(14, device_views).value() == StageProducerInterval{3, 671, 684});
    CHECK(mixed.reserve(0, device_views).error().code == "stage.surface_interval_invalid");

    StageProducerLedger producers;
    for (std::uint16_t i = 0; i < stage_producer_capacity; ++i)
        REQUIRE(producers.reserve(1, device_views));
    CHECK(producers.reserve(1, device_views).error().code == "stage.surface_pass_capacity");
    CHECK(producers.views() == 24);

    StageProducerLedger views;
    for (int i = 0; i < 15; ++i)
        REQUIRE(views.reserve(6, device_views));
    CHECK(views.views() == 90);
    CHECK(views.reserve(7, device_views).error().code == "stage.surface_view_capacity");
    // The refused interval left room for one that fits exactly at 96 views.
    CHECK(views.reserve(6, device_views).value().final_view == ViewPresentationClear - 1);
    CHECK(views.views() == 96);
    CHECK(views.reserve(1, device_views).error().code == "stage.surface_view_capacity");
    CHECK(views.producers() == 16);

    // The last view of a long interval must exist, not only its first.
    StageProducerLedger device;
    CHECK(device.reserve(4, 667).error().code == "stage.surface_view_unavailable");
    CHECK(device.views() == 0);
    CHECK(device.producers() == 0);
    CHECK(device.reserve(4, 668));
}

TEST_CASE("Native video view ledger enforces 104-slot boundary and device caps",
          "[render][render-surface]")
{
    NativeVideoViewLedger ledger;
    for (std::uint16_t i = 0; i < native_video_view_capacity; ++i) {
        const auto view = ledger.reserve(render_view_capacity);
        REQUIRE(view);
        CHECK(view.value() == i);
    }
    CHECK(ledger.views() == 104);
    CHECK(ledger.peek(render_view_capacity).error().code == "upload_capacity");
    CHECK(ledger.reserve(render_view_capacity).error().code == "upload_capacity");
    CHECK(ledger.views() == 104);

    ledger.reset();
    CHECK(ledger.views() == 0);
    for (std::uint16_t i = 0; i < 64; ++i)
        REQUIRE(ledger.reserve(64));
    CHECK(ledger.reserve(64).error().code == "upload_capacity");
    CHECK(ledger.views() == 64);
}

TEST_CASE("Render surface budget admits full dual-endpoint HDR and blur graph at 96 views",
          "[render][render-surface]")
{
    // Two endpoints each with a 14-view World, 14-view Canvas and four 5-view shaded blurs
    // consume 2 * (14 + 14 + 4 * 5) = 96 views exactly.
    StageProducerLedger ledger;
    for (int endpoint = 0; endpoint < 2; ++endpoint) {
        REQUIRE(ledger.reserve(14, render_view_capacity));
        REQUIRE(ledger.reserve(14, render_view_capacity));
        for (int group = 0; group < 4; ++group)
            REQUIRE(ledger.reserve(5, render_view_capacity));
    }
    CHECK(ledger.producers() == 12);
    CHECK(ledger.views() == 96);
    CHECK(ledger.reserve(1, render_view_capacity).error().code == "stage.surface_view_capacity");
}

TEST_CASE("Render surface effect memory counts physical formats once up to its ceiling",
          "[render][render-surface]")
{
    using Allocation = EffectSurfaceAllocation;
    using Kind = Allocation::Kind;
    constexpr std::uint64_t mib = 1024 * 1024;
    const Allocation output{
        .kind = Kind::Output, .surface = {0, 1}, .extent = {1024, 1024}, .depth = true};
    CHECK(output.bytes() == 8 * mib);
    auto scratch =
        Allocation{.kind = Kind::Scratch, .extent = {1024, 1024}, .samples = 4, .depth = true};
    // Resolve texture, four color samples and four depth samples (RGBA8 + 32-bit depth).
    CHECK(scratch.bytes() == 36 * mib);
    const Allocation hdr_scratch{.kind = Kind::Scratch,
                                 .scratch_slot = 1,
                                 .extent = {1024, 1024},
                                 .format = RenderSurfaceFormat::Rgba16f,
                                 .samples = 1,
                                 .depth = true};
    // 8 B/px RGBA16F color + 4 B/px depth = 12 MiB.
    CHECK(hdr_scratch.bytes() == 12 * mib);

    EffectWorkingSet memory;
    REQUIRE(memory.charge(output));
    REQUIRE(memory.charge(output));
    REQUIRE(memory.charge(scratch));
    REQUIRE(memory.charge(hdr_scratch));
    CHECK(memory.bytes() == 56 * mib);
    // A recycled slot is a new revision, and a resized scratch overlaps the old one.
    auto revision = output;
    revision.surface.generation = 2;
    REQUIRE(memory.charge(revision));
    scratch.extent = {1024, 512};
    REQUIRE(memory.charge(scratch));
    CHECK(memory.bytes() == 82 * mib);
    memory.release_if([&](const Allocation& entry) { return entry == output; });
    CHECK(memory.bytes() == 74 * mib);

    // Exact 768 MiB ceiling and over-ceiling rejection with demand, limit and contributors.
    Allocation step{
        .kind = Kind::Intermediate, .extent = {8192, 4096}, .format = RenderSurfaceFormat::Rgba16f};
    // 8192 * 4096 * 8 = 256 MiB each; 3 intermediates = 768 MiB exact.
    EffectWorkingSet full;
    for (std::uint16_t i = 0; i < 3; ++i) {
        step.index = i;
        REQUIRE(full.charge(step));
    }
    CHECK(full.bytes() == EffectWorkingSet::capacity);
    step.index = 3;
    step.extent = {1, 1};
    step.format = RenderSurfaceFormat::Rgba8;
    const auto rejected = full.charge(step);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().code == "stage.effect_memory_capacity");
    CHECK(rejected.error().message.find("demand") != std::string::npos);
    CHECK(rejected.error().message.find("limit") != std::string::npos);
    CHECK(rejected.error().message.find("contributors") != std::string::npos);
    CHECK(full.bytes() == EffectWorkingSet::capacity);
    CHECK(full.allocations().size() == 3);

    // Lower device limit: exact limit succeeds, one byte over fails atomically.
    const Allocation small{
        .kind = Kind::Intermediate, .extent = {64, 64}, .format = RenderSurfaceFormat::Rgba16f};
    const std::uint64_t exact = small.bytes();
    CHECK(exact == 64ull * 64 * 8);
    CHECK(EffectWorkingSet{exact}.charge(small));
    EffectWorkingSet one_byte_short{exact - 1};
    const auto short_fail = one_byte_short.charge(small);
    REQUIRE_FALSE(short_fail);
    CHECK(short_fail.error().code == "stage.effect_memory_capacity");
    CHECK(short_fail.error().message.find(std::to_string(exact)) != std::string::npos);
    CHECK(short_fail.error().message.find(std::to_string(exact - 1)) != std::string::npos);
    CHECK(one_byte_short.bytes() == 0);
    CHECK(one_byte_short.allocations().empty());

    // Independent 4K HDR World footprint (~242.5 MiB) and dual-endpoint pair (~485 MiB).
    const auto charge_4k_hdr_world = [](EffectWorkingSet& set, std::uint16_t slot,
                                        std::uint64_t generation) {
        REQUIRE(set.charge({.kind = Kind::Output,
                            .surface = {slot, generation},
                            .extent = {3840, 2160},
                            .format = RenderSurfaceFormat::Rgba8,
                            .depth = true}));
        REQUIRE(set.charge({.kind = Kind::Scratch,
                            .scratch_slot = slot,
                            .extent = {3840, 2160},
                            .format = RenderSurfaceFormat::Rgba16f,
                            .samples = 1,
                            .depth = true}));
        const std::array<RenderSurfaceExtent, 4> bloom_levels{
            {{1920, 1080}, {960, 540}, {480, 270}, {240, 135}}};
        for (std::uint16_t i = 0; i < 4; ++i)
            REQUIRE(set.charge({.kind = Kind::Intermediate,
                                .scratch_slot = slot,
                                .index = i,
                                .extent = bloom_levels[i],
                                .format = RenderSurfaceFormat::Rgba16f}));
        for (std::uint16_t i = 4; i < 6; ++i)
            REQUIRE(set.charge({.kind = Kind::Intermediate,
                                .scratch_slot = slot,
                                .index = i,
                                .extent = {3840, 2160},
                                .format = RenderSurfaceFormat::Rgba8}));
    };
    const std::uint64_t expected_4k_world =
        (3840ull * 2160 * (8 + 4)) + (3840ull * 2160 * (4 + 4)) + (2 * 3840ull * 2160 * 4) +
        (1920ull * 1080 + 960ull * 540 + 480ull * 270 + 240ull * 135) * 8;
    CHECK(expected_4k_world == 254'275'200ull);
    EffectWorkingSet world_4k;
    charge_4k_hdr_world(world_4k, 0, 1);
    CHECK(world_4k.bytes() == expected_4k_world);
    charge_4k_hdr_world(world_4k, 1, 2);
    CHECK(world_4k.bytes() == 2 * expected_4k_world);
    CHECK(world_4k.bytes() <= EffectWorkingSet::capacity);
}

TEST_CASE("RenderHost keys private stage scratch and intermediates by format, extent and depth",
          "[gpu][render][render-surface]")
{
    Platform platform;
    REQUIRE(platform.initialize(
        {.title = "Stage intermediate keying", .width = 64, .height = 64, .vsync = false}));
    RenderHost host;
    const auto handles = platform.native_window_handles();
    REQUIRE(host.initialize({.native_display = handles.display,
                             .native_window = handles.window,
                             .native_window_type = handles.type,
                             .vsync = false},
                            {64, 64}));

    // Index bounds: 0..5 allowed, 6 and slot 24 rejected.
    CHECK(host.stage_surface_intermediate(0, stage_producer_intermediate_capacity, {16, 16})
              .error()
              .code == "stage.scratch_capacity");
    CHECK(host.stage_surface_intermediate(stage_producer_capacity, 0, {16, 16}).error().code ==
          "stage.scratch_capacity");
    CHECK(host.stage_surface_scratch(stage_producer_capacity, {16, 16}, false).error().code ==
          "stage.scratch_capacity");

    // Ordinary SDR scratch allocates no intermediates on demand.
    const auto before = host.spatial_render_counters().color_target_allocations;
    const auto scratch = host.stage_surface_scratch(0, {32, 32}, false);
    REQUIRE(scratch);
    CHECK(host.spatial_render_counters().color_target_allocations == before + 1);
    // Mid-frame aliasing with a different extent or depth is rejected.
    CHECK(host.stage_surface_scratch(0, {64, 32}, false).error().code == "stage.surface_aliasing");
    CHECK(host.stage_surface_scratch(0, {32, 32}, true).error().code == "stage.surface_aliasing");
    // Same key in the same frame reuses cleanly.
    CHECK(host.stage_surface_scratch(0, {32, 32}, false).value().texture ==
          scratch.value().texture);

    // All six intermediates allocate on demand and stay distinct.
    std::array<std::uint16_t, stage_producer_intermediate_capacity> handles_rgba8{};
    for (std::uint16_t i = 0; i < stage_producer_intermediate_capacity; ++i) {
        const auto target = host.stage_surface_intermediate(0, i, {32, 32});
        REQUIRE(target);
        handles_rgba8[i] = target.value().texture;
    }
    CHECK(host.spatial_render_counters().color_target_allocations ==
          before + 1 + stage_producer_intermediate_capacity);
    CHECK(std::set(handles_rgba8.begin(), handles_rgba8.end()).size() == handles_rgba8.size());
    // Mid-frame incompatible reuse on an intermediate is rejected.
    CHECK(host.stage_surface_intermediate(0, 0, {16, 16}).error().code == "stage.surface_aliasing");

    // Next frame: matching key reuses without reallocating; incompatible key reallocates.
    host.retire_idle_layout_surface_scratch();
    const auto after_first = host.spatial_render_counters().color_target_allocations;
    CHECK(host.stage_surface_intermediate(0, 0, {32, 32}).value().texture == handles_rgba8[0]);
    CHECK(host.spatial_render_counters().color_target_allocations == after_first);
    const auto resized = host.stage_surface_intermediate(0, 1, {16, 16});
    REQUIRE(resized);
    CHECK(host.spatial_render_counters().color_target_allocations == after_first + 1);
    const auto with_depth =
        host.stage_surface_intermediate(0, 2, {32, 32}, RenderSurfaceFormat::Rgba8, true);
    REQUIRE(with_depth);
    CHECK(with_depth.value().has_depth());
    CHECK(host.spatial_render_counters().color_target_allocations == after_first + 2);

    const auto* caps = bgfx::getCaps();
    constexpr auto hdr_caps = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER | BGFX_CAPS_FORMAT_TEXTURE_2D;
    if (caps && (caps->formats[bgfx::TextureFormat::RGBA16F] & hdr_caps) == hdr_caps &&
        bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::RGBA16F,
                             BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP)) {
        const auto before_hdr = host.spatial_render_counters().color_target_allocations;
        const auto hdr =
            host.stage_surface_intermediate(0, 3, {32, 32}, RenderSurfaceFormat::Rgba16f);
        REQUIRE(hdr);
        CHECK(host.spatial_render_counters().color_target_allocations == before_hdr + 1);
        host.retire_idle_layout_surface_scratch();
        CHECK(host.stage_surface_intermediate(0, 3, {32, 32}, RenderSurfaceFormat::Rgba16f)
                  .value()
                  .texture == hdr.value().texture);
        CHECK(host.spatial_render_counters().color_target_allocations == before_hdr + 1);
    }

    host.shutdown();
    platform.shutdown();
}
