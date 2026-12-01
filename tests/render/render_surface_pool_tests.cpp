#include "render/bgfx/render_surface_pool.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace noveltea;
using namespace noveltea::bgfx_backend;

namespace {
auto allocate_surface(RenderSurfaceExtent) { return std::optional{RenderSurfaceResource{42, 13}}; }
} // namespace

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
