#include "noveltea/platform.hpp"
#include "noveltea/renderer.hpp"
#include "render/bgfx/render_host.hpp"
#include "render/bgfx/simulation_surface_pool.hpp"

#include <bgfx/bgfx.h>
#include <bx/math.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstring>
#include <filesystem>
#include <fstream>

using namespace noveltea;
using namespace noveltea::bgfx_backend;

TEST_CASE("Simulation storage probes renderability apart from filterability",
          "[render][simulation]")
{
    constexpr auto full = RenderSurfaceFormat::Rgba32f;
    constexpr auto half = RenderSurfaceFormat::Rgba16f;
    struct Row {
        SimulationFloatCapability capability;
        bool linear;
        SimulationStorage expected;
    };
    // Renderable 32F and 16F, then filterable 32F and 16F.
    const Row rows[]{
        {{true, true, false, true, 4}, false, {full, false}},
        {{true, true, false, true, 4}, true, {half, true}},
        {{true, true, true, true, 4}, true, {full, true}},
        {{true, true, false, false, 4}, true, {full, false}},
        {{true, false, false, true, 4}, true, {full, false}},
        {{false, true, false, true, 4}, false, {half, false}},
        {{false, true, false, false, 4}, true, {half, false}},
        {{false, false, true, true, 4}, true, {}},
        {{true, true, true, true, 3}, false, {}},
    };
    for (const auto& row : rows)
        CHECK(select_simulation_storage(row.capability, 4, row.linear) == row.expected);
}

TEST_CASE("Simulation views reserve whole batches inside the pre-Stage band",
          "[render][simulation]")
{
    SimulationViewLedger ledger;
    CHECK(ledger.reserve(40, render_view_capacity).value() == 104);
    const auto refused = ledger.reserve(25, render_view_capacity);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "stage.simulation_view_capacity");
    CHECK(ledger.views() == 40);
    CHECK(ledger.reserve(24, render_view_capacity).value() == 144);
    CHECK(simulation_view_begin + ledger.views() == shadow_producer_begin);
    ledger.reset();
    CHECK(ledger.reserve(4, 107).error().code == "stage.simulation_view_unavailable");
    CHECK(ledger.reserve(4, 108));
}

TEST_CASE("Simulation storage charges published, unpublished and scratch buffers",
          "[render][simulation]")
{
    SimulationSurfaceDesc desc{.extent = {256, 128}, .attachments = 3, .max_substeps = 1};
    constexpr auto format = RenderSurfaceFormat::Rgba32f;
    constexpr std::uint64_t plane = 256 * 128 * 16;
    CHECK(SimulationSurfacePool::slot_allocation({0, 1}, desc, format).bytes() == plane * 6);
    CHECK(SimulationSurfacePool::scratch_allocations(desc, format).empty());
    desc.max_substeps = 2;
    CHECK(SimulationSurfacePool::scratch_allocations(desc, format).size() == 1);
    desc.prewarm_steps = 240;
    const auto scratch = SimulationSurfacePool::scratch_allocations(desc, format);
    REQUIRE(scratch.size() == 2);
    CHECK(scratch[0].bytes() == plane * 3);
}

#if defined(NOVELTEA_SIMULATION_FIXTURE_SHADER)
namespace {

constexpr std::uint16_t extent = 4;
using Pixels = std::vector<float>;

bgfx::ShaderHandle load_shader(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(file), {}};
    REQUIRE_FALSE(bytes.empty());
    return bgfx::createShader(bgfx::copy(bytes.data(), static_cast<std::uint32_t>(bytes.size())));
}

void read_texture(std::uint16_t texture, std::uint16_t size, bgfx::TextureFormat::Enum format,
                  void* pixels)
{
    const auto staging = bgfx::createTexture2D(size, size, false, 1, format,
                                               BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    REQUIRE(bgfx::isValid(staging));
    bgfx::TextureRegion source, target;
    source.init(bgfx::TextureHandle{texture}, 0, 0, size, size);
    target.init(staging, 0, 0, size, size);
    bgfx::blit(0, target, source);
    const auto ready = bgfx::read(target, pixels);
    bool complete = false;
    for (int frame = 0; frame < 16 && !complete; ++frame)
        complete = bgfx::frame() >= ready;
    REQUIRE(complete);
    bgfx::destroy(staging);
}

struct SimulationFixture {
    Platform platform;
    assets::AssetManager assets;
    Renderer renderer;
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle delta_uniform = BGFX_INVALID_HANDLE;
    std::array<bgfx::UniformHandle, 5> samplers;
    RenderSurfaceLease canvas, panel;

    SimulationFixture()
    {
        REQUIRE(platform.initialize(
            {.title = "Simulation", .width = 64, .height = 64, .vsync = false}));
        const std::string system = std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system";
        assets.mount_directory("system", system);
        const auto handles = platform.native_window_handles();
        const auto presentation =
            make_presentation_metrics(platform.surface(), {.reference = {.size = {64, 64}}});
        REQUIRE(presentation);
        REQUIRE(renderer.initialize({.native_display = handles.display,
                                     .native_window = handles.window,
                                     .native_window_type = handles.type,
                                     .presentation = presentation.value(),
                                     .vsync = false,
                                     .assets = &assets}));
        program = bgfx::createProgram(load_shader(system + "/shaders/bgfx/glsl-330/quad.vs.bin"),
                                      load_shader(NOVELTEA_SIMULATION_FIXTURE_SHADER), true);
        REQUIRE(bgfx::isValid(program));
        delta_uniform = bgfx::createUniform("u_delta", bgfx::UniformType::Vec4);
        const char* names[]{"s_state0", "s_state1", "s_state2", "s_state3", "s_upstream"};
        for (std::size_t i = 0; i < samplers.size(); ++i)
            samplers[i] = bgfx::createUniform(names[i], bgfx::UniformType::Sampler);
        canvas = renderer.allocate_stage_surface({0, 0, 64, 64}).value();
        panel = renderer.allocate_stage_surface({0, 0, 64, 64}).value();
    }
    ~SimulationFixture()
    {
        canvas.reset();
        panel.reset();
        for (const auto sampler : samplers)
            bgfx::destroy(sampler);
        bgfx::destroy(delta_uniform);
        bgfx::destroy(program);
        renderer.shutdown();
    }

    SimulationSurfaceLease admit(SimulationSurfaceDesc desc)
    {
        const SimulationAdmissionEntry entry{desc, {}};
        auto admitted = renderer.admit_simulations(std::span(&entry, 1));
        REQUIRE(admitted);
        return admitted.value().front();
    }

    SimulationStepRequest step(const SimulationSurfaceLease& lease, std::uint16_t substeps,
                               float delta, SimulationSurfaceLease upstream = {})
    {
        return {lease, substeps, [this, delta, upstream](const SimulationSubstep& substep) {
                    for (std::uint8_t i = 0; i < substep.state.size(); ++i)
                        bgfx::setTexture(i, samplers[i], bgfx::TextureHandle{substep.state[i]});
                    if (upstream) {
                        const auto source = renderer.simulation_texture(upstream, 0);
                        bgfx::setTexture(4, samplers[4], bgfx::TextureHandle{source.texture},
                                         source.sampler_flags);
                    }
                    const float value[4]{delta, delta, delta, -delta};
                    bgfx::setUniform(delta_uniform, value);
                    return core::Result<std::uint16_t, core::Diagnostics>::success(program.idx);
                }};
    }

    // Draws an ordinary Canvas pass, then a Layout pass that can fail after it was submitted.
    core::Result<void, core::Diagnostics> draw_stage(bool late_failure)
    {
        QuadBatch quads;
        quads.draw_colored_quad({0, 0, 64, 64}, {1, 0, 0, 1});
        const std::array passes{
            StageSurfacePass{canvas, {0, 0, 64, 64}, quads},
            StageSurfacePass{panel,
                             {0, 0, 64, 64},
                             LayoutSurfaceBatch{core::PresentationSnapshotRevision::from_number(1),
                                                core::StageOccurrenceId::from_number(1),
                                                core::LayoutId::create("panel").value()}},
        };
        return renderer.draw_stage_surface_passes(
            passes, [&](const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t) {
                using Result = core::Result<void, core::Diagnostics>;
                return late_failure ? Result::failure({{.code = "test.late_stage_failure"}})
                                    : Result::success();
            });
    }

    Pixels read(const SimulationSurfaceLease& lease, std::uint8_t attachment)
    {
        const auto source = renderer.simulation_texture(lease, attachment).texture;
        const auto format = lease->storage.format == RenderSurfaceFormat::Rgba32f
                                ? bgfx::TextureFormat::RGBA32F
                                : bgfx::TextureFormat::RGBA16F;
        Pixels pixels(extent * extent * 4);
        std::vector<std::uint16_t> half(pixels.size());
        const bool full = format == bgfx::TextureFormat::RGBA32F;
        read_texture(source, extent, format,
                     full ? static_cast<void*>(pixels.data()) : half.data());
        if (!full)
            std::ranges::transform(half, pixels.begin(), bx::halfToFloat);
        return pixels;
    }

    std::vector<Pixels> read_all(std::span<const SimulationSurfaceLease> leases)
    {
        std::vector<Pixels> result;
        for (const auto& lease : leases)
            for (std::uint8_t i = 0; i < lease->desc.attachments; ++i)
                result.push_back(read(lease, i));
        return result;
    }
};

bool identical(const std::vector<Pixels>& a, const std::vector<Pixels>& b)
{
    return std::ranges::equal(a, b, [](const Pixels& x, const Pixels& y) {
        return x.size() == y.size() &&
               std::memcmp(x.data(), y.data(), x.size() * sizeof(float)) == 0;
    });
}

// `steps` applications of the fixture to state0, in a consistent orientation.
void check_state0(const Pixels& pixels, float steps, float delta)
{
    const bool first_row_is_zero = pixels[2] == 0;
    for (int row = 0; row < extent; ++row)
        for (int column = 0; column < extent; ++column) {
            const auto* pixel = &pixels[static_cast<std::size_t>(row * extent + column) * 4];
            CAPTURE(row, column, steps);
            CHECK(pixel[0] == steps * delta);
            CHECK(pixel[1] == steps * delta * static_cast<float>(column));
            // A flip between substeps would mix rows. Backends may store either row order.
            const int stored = first_row_is_zero ? row : extent - 1 - row;
            CHECK(pixel[2] == steps * delta * static_cast<float>(stored));
            CHECK(pixel[3] == -steps * delta);
        }
}

} // namespace

TEST_CASE("Simulation frames publish every occurrence or none of them", "[gpu][simulation]")
{
    SimulationFixture fixture;
    auto& renderer = fixture.renderer;
    const bool forced_half = GENERATE(false, true);
    CAPTURE(forced_half);
    if (forced_half)
        renderer.set_simulation_capability_for_test(
            SimulationFloatCapability{false, true, false, true, 4});
    const std::array entries{
        SimulationAdmissionEntry{{.extent = {extent, extent}, .attachments = 4}, {}},
        SimulationAdmissionEntry{{.extent = {extent, extent}, .attachments = 4, .max_substeps = 2},
                                 {}},
        SimulationAdmissionEntry{{.extent = {extent, extent}, .attachments = 4, .max_substeps = 5},
                                 {}},
        SimulationAdmissionEntry{{.extent = {extent, extent}, .attachments = 2, .max_substeps = 4},
                                 {}},
    };
    auto admitted = renderer.admit_simulations(entries);
    REQUIRE(admitted);
    const auto leases = std::move(admitted).value();
    renderer.activate_simulations(leases);
    for (const auto& lease : leases)
        CHECK(lease->storage.format ==
              (forced_half ? RenderSurfaceFormat::Rgba16f : RenderSurfaceFormat::Rgba32f));
    // Slots: 3 * 8 + 4 textures. Scratch: two sets of four and two sets of two.
    CHECK(renderer.simulation_diagnostics().float_textures == 40);
    CHECK(renderer.simulation_diagnostics().bytes ==
          40u * extent * extent * (forced_half ? 8 : 16));

    std::vector<SimulationFrameDecision> decisions;
    const auto resolved = [&](SimulationFrameDecision decision) { decisions.push_back(decision); };
    const auto requests = [&] {
        return std::array{fixture.step(leases[0], 1, .25f), fixture.step(leases[1], 2, .5f),
                          fixture.step(leases[2], 5, -.125f, leases[0]),
                          fixture.step(leases[3], 4, 2.f)};
    };
    const auto run = [&](bool late_failure) {
        renderer.begin_frame();
        std::array<std::uint16_t, 4> before{};
        for (std::size_t i = 0; i < leases.size(); ++i)
            before[i] = renderer.simulation_texture(leases[i], 0).texture;
        REQUIRE(renderer.step_simulations(requests(), resolved));
        CHECK(renderer.simulation_diagnostics().frame_views == 12);
        for (std::size_t i = 0; i < leases.size(); ++i)
            CHECK(renderer.simulation_texture(leases[i], 0).texture != before[i]);
        const auto drawn = fixture.draw_stage(late_failure);
        // Replay after the failure samples exactly the previously published textures.
        if (late_failure)
            for (std::size_t i = 0; i < leases.size(); ++i)
                CHECK(renderer.simulation_texture(leases[i], 0).texture == before[i]);
        renderer.end_frame();
        CHECK(renderer.simulation_diagnostics().frame_views == 0);
        return drawn;
    };

    // Without an earlier complete image the Stage draw itself fails, and nothing is published.
    CHECK_FALSE(run(true));
    CHECK(decisions == std::vector{SimulationFrameDecision::Discard});
    REQUIRE(run(false));
    CHECK(decisions.back() == SimulationFrameDecision::Commit);
    const auto first = fixture.read_all(leases);
    check_state0(first[0], 1, .25f);
    check_state0(first[4], 2, .5f);
    check_state0(first[8], 5, -.125f);
    check_state0(first[12], 4, 2.f);
    // state1 = previous state1 / 2 + previous state0, over five substeps of -0.125.
    CHECK(first[9][0] == -.125f * (4 + 3 * .5f + 2 * .25f + 1 * .125f));
    CHECK(first[10][0] == .625f);
    // A chained consumer reads the final state its producer reached this frame.
    CHECK(first[11][0] == 5 * .25f);

    REQUIRE(run(true));
    CHECK(renderer.retained_stage_sample());
    CHECK(decisions.back() == SimulationFrameDecision::Discard);
    CHECK(identical(fixture.read_all(leases), first));

    SECTION("the next frame continues from the published state")
    {
        REQUIRE(run(false));
        check_state0(fixture.read(leases[0], 0), 2, .25f);
        check_state0(fixture.read(leases[2], 0), 10, -.125f);
    }
    SECTION("a failed substep discards occurrences that were already submitted")
    {
        auto broken = requests();
        broken[2].bind = [](const SimulationSubstep& substep) {
            using Result = core::Result<std::uint16_t, core::Diagnostics>;
            return substep.index < 2 ? Result::success(UINT16_MAX)
                                     : Result::failure({{.code = "test.unreachable"}});
        };
        renderer.begin_frame();
        const auto stepped = renderer.step_simulations(broken, resolved);
        REQUIRE_FALSE(stepped);
        CHECK(stepped.error().front().code == "stage.simulation_program_unavailable");
        // The Stage may still draw, from published state.
        REQUIRE(fixture.draw_stage(false));
        renderer.end_frame();
        CHECK(decisions.back() == SimulationFrameDecision::Discard);
        CHECK(identical(fixture.read_all(leases), first));
    }
    SECTION("frames without a complete Stage draw publish nothing")
    {
        renderer.begin_frame();
        REQUIRE(renderer.step_simulations(requests(), resolved));
        renderer.end_frame();
        CHECK(decisions.back() == SimulationFrameDecision::Discard);
        renderer.begin_frame();
        REQUIRE(renderer.step_simulations(requests(), resolved));
        REQUIRE(fixture.draw_stage(false));
        renderer.discard_simulation_frame();
        renderer.end_frame();
        CHECK(decisions.back() == SimulationFrameDecision::Discard);
        CHECK(identical(fixture.read_all(leases), first));
    }
    CHECK(renderer.take_stage_diagnostics().empty());
}

TEST_CASE("Simulation admission is atomic and counts retained slots", "[gpu][simulation]")
{
    SimulationFixture fixture;
    auto& renderer = fixture.renderer;
    const SimulationSurfaceDesc desc{
        .extent = {extent, extent}, .attachments = 2, .max_substeps = 30};
    auto live = fixture.admit(desc);
    renderer.activate_simulations(std::span(&live, 1));
    renderer.begin_frame();
    REQUIRE(renderer.step_simulations(std::array{fixture.step(live, 3, 1.f)}));
    REQUIRE(fixture.draw_stage(false));
    renderer.end_frame();
    const auto published = fixture.read_all(std::span(&live, 1));
    const auto before = renderer.simulation_diagnostics();
    const auto refuse = [&](std::span<const SimulationAdmissionEntry> entries,
                            std::string_view code) {
        const auto refused = renderer.admit_simulations(entries);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().front().code == code);
        const auto after = renderer.simulation_diagnostics();
        CHECK(after.slots == before.slots);
        CHECK(after.float_textures == before.float_textures);
        CHECK(after.bytes == before.bytes);
        CHECK(identical(fixture.read_all(std::span(&live, 1)), published));
    };
    auto smaller = desc;
    smaller.max_substeps = 5;
    auto larger = desc;
    larger.max_substeps = 34;

    SECTION("worst-case views")
    {
        auto over = larger;
        over.max_substeps = 35;
        refuse(std::array{SimulationAdmissionEntry{{}, live}, SimulationAdmissionEntry{over, {}}},
               "stage.simulation_view_capacity");
        // A continuing mount listed twice counts once: 30 + 34 fits exactly.
        CHECK(renderer.admit_simulations(std::array{SimulationAdmissionEntry{{}, live},
                                                    SimulationAdmissionEntry{{}, live},
                                                    SimulationAdmissionEntry{larger, {}}}));
        // The outgoing occurrence is not in the next set, so it costs no views.
        auto whole = desc;
        whole.max_substeps = 64;
        auto next = fixture.admit(whole);
        renderer.activate_simulations(std::span(&next, 1));
        renderer.begin_frame();
        REQUIRE(renderer.step_simulations(std::array{fixture.step(next, 64, 1.f)}));
        CHECK(renderer.simulation_diagnostics().frame_views == 64);
        REQUIRE(fixture.draw_stage(false));
        renderer.end_frame();
        check_state0(fixture.read(next, 0), 64, 1.f);
        CHECK(identical(fixture.read_all(std::span(&live, 1)), published));
        renderer.begin_frame();
        CHECK_FALSE(renderer.step_simulations(std::array{fixture.step(live, 1, 1.f)}));
        renderer.end_frame();
    }
    SECTION("pool slots")
    {
        smaller.max_substeps = 1;
        std::vector<SimulationAdmissionEntry> entries(SimulationSurfacePool::capacity,
                                                      SimulationAdmissionEntry{smaller, {}});
        refuse(entries, "stage.simulation_pool_capacity");
        entries.pop_back();
        auto admitted = renderer.admit_simulations(entries);
        REQUIRE(admitted);
        CHECK(renderer.simulation_diagnostics().slots == SimulationSurfacePool::capacity);
        // The public surface pool is independent of the simulation pool.
        CHECK(renderer.allocate_stage_surface({0, 0, 8, 8}));
    }
    SECTION("effect memory during overlap")
    {
        smaller.extent = {64, 64};
        const auto plane = std::uint64_t{64} * 64 * 16;
        const auto demand = before.bytes + plane * (4 + 4);
        const std::array entry{SimulationAdmissionEntry{smaller, {}}};
        renderer.set_effect_memory_limit_for_test(demand - 1);
        refuse(entry, "stage.effect_memory_capacity");
        const auto message = renderer.admit_simulations(entry).error().front().message;
        CHECK(message.find("simulations=") != std::string::npos);
        CHECK(message.find("RGBA32F") != std::string::npos);
        CHECK(message.find(std::to_string(demand - 1)) != std::string::npos);
        renderer.set_effect_memory_limit_for_test(demand);
        REQUIRE(renderer.admit_simulations(entry));
        // Dropping the admission returned its storage and its charge.
        CHECK(renderer.simulation_diagnostics().bytes == before.bytes);
        CHECK(renderer.admit_simulations(entry));
        // Named Stage outputs share the ceiling, before their texture is created.
        const auto output = [&] {
            return renderer.allocate_stage_output_surface(core::StageSurfaceExtent{64, 64}, false);
        };
        renderer.set_effect_memory_limit_for_test(before.bytes + 64 * 64 * 4 - 1);
        CHECK_FALSE(output());
        renderer.set_effect_memory_limit_for_test(before.bytes + 64 * 64 * 4);
        CHECK(output());
    }
    SECTION("invalid descriptions")
    {
        auto invalid = desc;
        invalid.attachments = 5;
        refuse(std::array{SimulationAdmissionEntry{smaller, {}},
                          SimulationAdmissionEntry{invalid, {}}},
               "stage.simulation_invalid");
        invalid = desc;
        invalid.prewarm_steps = 241;
        refuse(std::array{SimulationAdmissionEntry{invalid, {}}}, "stage.simulation_invalid");
    }
}

TEST_CASE("Simulation prewarm runs in bounded silent frames", "[gpu][simulation]")
{
    SimulationFixture fixture;
    auto& renderer = fixture.renderer;
    const SimulationSurfaceDesc desc{
        .extent = {extent, extent}, .attachments = 4, .max_substeps = 2, .prewarm_steps = 240};
    const std::array leases{fixture.admit(desc), fixture.admit(desc)};
    std::uint16_t highest_view = 0;
    auto first = fixture.step(leases[0], 240, .125f);
    first.bind = [&, inner = first.bind](const SimulationSubstep& substep) {
        CHECK(substep.view >= simulation_view_begin);
        highest_view = std::max(highest_view, substep.view);
        return inner(substep);
    };
    // The second one starts inside the first one's last chunk and reads its settled state.
    const auto frames = renderer.prewarm_simulations(
        std::array{first, fixture.step(leases[1], 20, .5f, leases[0])});
    REQUIRE(frames);
    CHECK(frames.value() == 5);
    CHECK(highest_view == simulation_view_begin + simulation_view_capacity - 1);
    CHECK(renderer.simulation_diagnostics().frame_views == 0);
    const auto published = fixture.read_all(leases);
    check_state0(published[0], 240, .125f);
    check_state0(published[4], 20, .5f);
    CHECK(published[7][0] == 20 * 240 * .125f);

    SECTION("a failure publishes nothing and leaves no queued view behind")
    {
        auto broken = fixture.step(leases[0], 100, 1.f);
        broken.bind = [inner = broken.bind](const SimulationSubstep& substep) {
            return substep.index < 70 ? inner(substep)
                                      : core::Result<std::uint16_t, core::Diagnostics>::failure(
                                            {{.code = "test.prewarm"}});
        };
        const auto failed = renderer.prewarm_simulations(std::array{broken});
        REQUIRE_FALSE(failed);
        CHECK(failed.error().front().code == "test.prewarm");
        CHECK(identical(fixture.read_all(leases), published));
        renderer.begin_frame();
        REQUIRE(renderer.step_simulations(std::array{fixture.step(leases[0], 2, .125f)}));
        REQUIRE(fixture.draw_stage(false));
        renderer.end_frame();
        check_state0(fixture.read(leases[0], 0), 242, .125f);
    }
    SECTION("an open frame refuses it")
    {
        renderer.begin_frame();
        CHECK_FALSE(renderer.prewarm_simulations(std::array{fixture.step(leases[0], 1, 1.f)}));
        renderer.end_frame();
        CHECK(identical(fixture.read_all(leases), published));
    }
}

TEST_CASE("Simulation float tiers fall back without stepping unsupported devices",
          "[gpu][simulation]")
{
    SimulationFixture fixture;
    auto& renderer = fixture.renderer;
    SimulationSurfaceDesc desc{.extent = {extent, extent}, .attachments = 4, .max_substeps = 2};

    SECTION("ordinary frames allocate and consume nothing")
    {
        renderer.begin_frame();
        REQUIRE(fixture.draw_stage(false));
        const auto diagnostics = renderer.simulation_diagnostics();
        CHECK(diagnostics.slots == 0);
        CHECK(diagnostics.float_textures == 0);
        CHECK(diagnostics.bytes == 0);
        CHECK(diagnostics.frame_views == 0);
        renderer.end_frame();
    }
    SECTION("a linear consumer selects filterable RGBA16F")
    {
        CHECK(fixture.admit(desc)->storage ==
              SimulationStorage{RenderSurfaceFormat::Rgba32f, false});
        desc.linear_consumer = true;
        const auto linear = fixture.admit(desc);
        CHECK(linear->storage == SimulationStorage{RenderSurfaceFormat::Rgba16f, true});
        CHECK((renderer.simulation_texture(linear, 0).sampler_flags & BGFX_SAMPLER_POINT) == 0);
        CHECK(renderer.take_stage_diagnostics().empty());
    }
    SECTION("missing linear filtering falls back to points with one warning")
    {
        renderer.set_simulation_capability_for_test(
            SimulationFloatCapability{false, true, false, false, 4});
        desc.linear_consumer = true;
        const std::array leases{fixture.admit(desc), fixture.admit(desc)};
        CHECK(leases[1]->storage == SimulationStorage{RenderSurfaceFormat::Rgba16f, false});
        CHECK((renderer.simulation_texture(leases[0], 0).sampler_flags & BGFX_SAMPLER_POINT) ==
              BGFX_SAMPLER_POINT);
        const auto diagnostics = renderer.take_stage_diagnostics();
        REQUIRE(diagnostics.size() == 1);
        CHECK(diagnostics.front().code == "stage.simulation_linear_filter_unavailable");
        CHECK(diagnostics.front().severity == core::ErrorSeverity::Warning);
    }
    SECTION("no float rendering skips stepping and reads as zero")
    {
        renderer.set_simulation_capability_for_test(SimulationFloatCapability{});
        desc.prewarm_steps = 10;
        const std::array leases{fixture.admit(desc), fixture.admit(desc)};
        const auto diagnostics = renderer.take_stage_diagnostics();
        REQUIRE(diagnostics.size() == 1);
        CHECK(diagnostics.front().code == "stage.simulation_float_unavailable");
        CHECK(renderer.simulation_diagnostics().float_textures == 0);
        bool ran = false;
        auto request = fixture.step(leases[0], 2, 1.f);
        request.bind = [&](const SimulationSubstep&) {
            ran = true;
            return core::Result<std::uint16_t, core::Diagnostics>::success(UINT16_MAX);
        };
        CHECK(renderer.prewarm_simulations(std::array{request}).value() == 0);
        renderer.begin_frame();
        REQUIRE(renderer.step_simulations(std::array{request}));
        CHECK(renderer.simulation_diagnostics().frame_views == 0);
        REQUIRE(fixture.draw_stage(false));
        renderer.end_frame();
        CHECK_FALSE(ran);

        const auto zero = renderer.simulation_texture(leases[1], 3).texture;
        std::uint32_t pixel = 0xffffffff;
        read_texture(zero, 1, bgfx::TextureFormat::RGBA8, &pixel);
        CHECK(pixel == 0);
    }
}
#endif
