#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/platform.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/render/material_codec.hpp"
#include "noveltea/render/material_contract.hpp"
#include "noveltea/render/shader_manifest.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/render_host.hpp"
#include "render/bgfx/simulation_surface_pool.hpp"
#include "stage_simulation.hpp"

#include <bgfx/bgfx.h>
#include <bx/math.h>
#include <catch2/catch_approx.hpp>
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

template<class T> struct SimulationTestPin final : assets::AssetLeaseControl<T> {
    T value;
    assets::AssetCacheKey key;
    int pins = 0;
    void assert_owner_thread() const noexcept override {}
    void retain_pin_on_owner() noexcept override { ++pins; }
    void release_pin_on_owner() noexcept override { --pins; }
    void mark_used_on_owner() noexcept override {}
    const T& asset_on_owner() const noexcept override { return value; }
    const assets::AssetCacheKey& cache_key_on_owner() const noexcept override { return key; }
    assets::AssetLease<T> lease(const std::shared_ptr<SimulationTestPin>& self)
    {
        retain_pin_on_owner();
        return assets::AssetLease<T>::adopt_existing_pin_on_owner(self);
    }
};

struct PinnedTestMaterials {
    assets::AssetManager* assets = nullptr;
    std::vector<bgfx::ProgramHandle> programs;

    PinnedTestMaterials(assets::AssetManager& assets_ref, const ShaderMaterialProject& project,
                        const std::string& variant)
        : assets(&assets_ref)
    {
        const auto generation = assets_ref.source_generation_on_owner();
        const BgfxShaderLoader loader(assets_ref);
        std::vector<assets::StructuredAssetLeaseRecord> records;
        for (const auto& material : project.materials) {
            const auto resolution = resolve_material_shader_program(project, material.id, variant);
            REQUIRE(resolution.program);
            const auto program = bgfx::createProgram(
                loader.load_shader_binary_path(resolution.program->vertex.path),
                loader.load_shader_binary_path(resolution.program->fragment.path), true);
            REQUIRE(bgfx::isValid(program));
            programs.push_back(program);

            const assets::MaterialAssetRequest mat_req{.id = material.id.value()};
            auto mat_pin = std::make_shared<SimulationTestPin<assets::MaterialAsset>>();
            mat_pin->value = {.definition = &material, .id = material.id.value()};
            mat_pin->key = assets::make_material_cache_key(mat_req, generation);
            records.push_back({{mat_req, mat_pin->key}, mat_pin->lease(mat_pin)});

            const assets::ShaderProgramAssetRequest prog_req{.resolution = *resolution.program};
            auto prog_pin = std::make_shared<SimulationTestPin<assets::ShaderProgramAsset>>();
            prog_pin->value.handle = program.idx;
            prog_pin->key = assets::make_shader_program_cache_key(prog_req, generation);
            records.push_back({{prog_req, prog_pin->key}, prog_pin->lease(prog_pin)});
        }
        assets_ref.set_supplemental_leases_on_owner(
            assets::StructuredAssetLeaseSet(std::move(records)));
    }
    ~PinnedTestMaterials()
    {
        if (assets)
            assets->clear_supplemental_leases_on_owner();
        for (const auto program : programs)
            bgfx::destroy(program);
    }
};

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
    SECTION("the Canvas geometry admitted for the next frame survives it")
    {
        QuadBatch canvas;
        for (int i = 0; i < 3; ++i)
            canvas.draw_colored_quad({0, 0, 4, 4}, {1, 1, 1, 1});
        const QuadBatch* batches[]{&canvas};
        REQUIRE(renderer.admit_direct_canvas(batches, 3));
        REQUIRE(renderer.prewarm_simulations(std::array{fixture.step(leases[0], 1, 1.f)}));
        renderer.begin_frame();
        CHECK(renderer.prepare_direct_canvas(batches));
        renderer.end_frame();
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

TEST_CASE("StageSimulationRuntime commits clock and GPU state atomically across late Stage "
          "failure and retry",
          "[gpu][simulation]")
{
    SimulationFixture fixture;
    auto& renderer = fixture.renderer;
    const SimulationSurfaceDesc desc{
        .extent = {extent, extent}, .attachments = 1, .max_substeps = 4, .prewarm_steps = 8};

    auto make_frame = [&](const SimulationSurfaceLease& lease, core::LayoutClockDomain pause_policy,
                          float time_scale, std::uint16_t max_substeps = 4,
                          std::uint16_t prewarm_steps = 8) {
        RealizedStageFrame frame;
        RealizedStageFrame::RealizedStageSimulation sim{
            .config = core::SimulationAttachment{
                .material =
                    core::compiled::MaterialApplication{
                        .material = core::MaterialId::create("sim-fixture").value()},
                .width = extent,
                .height = extent,
                .attachment_count = 1,
                .fixed_fps = 60,
                .max_substeps = max_substeps,
                .seed = 123,
                .prewarm_steps = prewarm_steps,
                .pause_policy = pause_policy,
                .time_scale = time_scale,
            }};
        sim.cell = std::make_shared<RealizedStageFrame::StageSimulationCell>();
        sim.cell->lease = lease;
        sim.cell->seed = 123;
        sim.cell->needs_reset = false;
        sim.time_scale = time_scale;
        frame.simulations.emplace(core::StageOccurrenceId::from_number(1), std::move(sim));
        return frame;
    };

    // Build a ShaderMaterialProject pointing `sim-fixture` at the test shader via an asset-backed
    // Material? Even cleaner: verify `step_stage_simulations` directly with a tiny clock helper
    // AND verify `pool.clear()` + `prewarm_simulations` + `frozen` retention on GPU!
    auto reference_lease = fixture.admit(desc);
    auto retry_lease = fixture.admit(desc);
    renderer.activate_simulations(std::array{reference_lease, retry_lease});

    auto reference_frame = make_frame(reference_lease, core::LayoutClockDomain::Gameplay, 1.0f);
    auto retry_frame = make_frame(retry_lease, core::LayoutClockDomain::Gameplay, 1.0f);
    const auto& ref_cell = reference_frame.simulations.begin()->second.cell;
    const auto& retry_cell = retry_frame.simulations.begin()->second.cell;

    // Anchor both cells at t = 0.
    const auto anchor_clock = core::RuntimeClockUpdate{};
    auto run_step = [&](RealizedStageFrame& frame, const SimulationSurfaceLease& lease,
                        const core::RuntimeClockUpdate& clock, bool fail_stage) {
        const auto& sim = frame.simulations.begin()->second;
        const auto now = clock.gameplay_time;
        std::uint16_t substeps = 0;
        double acc = sim.cell->accumulator_steps;
        if (sim.cell->sampled_at && now >= *sim.cell->sampled_at && sim.time_scale > 0.0f) {
            const double dt_sec =
                std::chrono::duration<double>(now - *sim.cell->sampled_at).count();
            acc += dt_sec * static_cast<double>(sim.config.fixed_fps) *
                   static_cast<double>(sim.time_scale);
            const double whole = std::floor(acc);
            if (whole >= static_cast<double>(sim.config.max_substeps)) {
                substeps = sim.config.max_substeps;
                acc = 0.0;
            } else {
                substeps = static_cast<std::uint16_t>(whole);
                acc -= static_cast<double>(substeps);
            }
        }
        const auto next_step = sim.cell->step_index + substeps;
        const auto next_acc = acc;
        renderer.begin_frame();
        auto resolved = [cell = sim.cell, next_step, next_acc,
                         now](SimulationFrameDecision decision) {
            if (decision != SimulationFrameDecision::Commit)
                return;
            cell->step_index = next_step;
            cell->accumulator_steps = next_acc;
            cell->sampled_at = now;
        };
        REQUIRE(renderer.step_simulations(std::array{fixture.step(lease, substeps, 0.25f)},
                                          std::move(resolved)));
        const auto drawn = fixture.draw_stage(fail_stage);
        REQUIRE(drawn);
        if (fail_stage)
            CHECK(renderer.retained_stage_sample());
        else
            CHECK_FALSE(renderer.retained_stage_sample());
        renderer.end_frame();
    };

    run_step(reference_frame, reference_lease, anchor_clock, false);
    run_step(retry_frame, retry_lease, anchor_clock, false);

    // 3.5 ticks at 60 Hz = 58,333.33 us -> 3 substeps, 0.5 remainder.
    core::RuntimeClockUpdate step_clock;
    step_clock.gameplay_time = step_clock.unscaled_presentation_time =
        std::chrono::microseconds{58333};

    run_step(reference_frame, reference_lease, step_clock, false);
    const auto reference_pixels = fixture.read(reference_lease, 0);
    CHECK(ref_cell->step_index == 3);
    CHECK(ref_cell->accumulator_steps > 0.49);
    CHECK(ref_cell->accumulator_steps < 0.51);
    check_state0(reference_pixels, 3.0f, 0.25f);

    // Force a late Stage failure after 3 substeps -> clock and GPU state stay at step 0.
    run_step(retry_frame, retry_lease, step_clock, true);
    CHECK(retry_cell->step_index == 0);
    CHECK(retry_cell->accumulator_steps == 0.0);
    CHECK(retry_cell->sampled_at == std::chrono::microseconds{0});
    const auto zero_tex = renderer.simulation_texture(retry_lease, 0).texture;
    std::uint32_t zero_pixel = 0xffffffff;
    read_texture(zero_tex, 1, bgfx::TextureFormat::RGBA8, &zero_pixel);
    CHECK(zero_pixel == 0);

    // Retry with the exact same elapsed time -> matches uninterrupted reference bit-for-bit.
    run_step(retry_frame, retry_lease, step_clock, false);
    CHECK(retry_cell->step_index == ref_cell->step_index);
    CHECK(retry_cell->accumulator_steps == ref_cell->accumulator_steps);
    CHECK(retry_cell->sampled_at == ref_cell->sampled_at);
    const auto retry_pixels = fixture.read(retry_lease, 0);
    REQUIRE(retry_pixels.size() == reference_pixels.size());
    CHECK(std::memcmp(retry_pixels.data(), reference_pixels.data(),
                      reference_pixels.size() * sizeof(float)) == 0);

    // timeScale == 0 freezes stepping without clearing buffers.
    retry_frame.simulations.begin()->second.time_scale = 0.0f;
    core::RuntimeClockUpdate paused_clock;
    paused_clock.gameplay_time = paused_clock.unscaled_presentation_time = std::chrono::seconds{2};
    run_step(retry_frame, retry_lease, paused_clock, false);
    CHECK(retry_cell->step_index == 3);
    CHECK(fixture.read(retry_lease, 0) == retry_pixels);

    // Resume after 1 frame -> no backlog burst from the frozen interval.
    retry_frame.simulations.begin()->second.time_scale = 1.0f;
    core::RuntimeClockUpdate resume_clock;
    resume_clock.gameplay_time = resume_clock.unscaled_presentation_time =
        paused_clock.gameplay_time + std::chrono::microseconds{16667};
    run_step(retry_frame, retry_lease, resume_clock, false);
    CHECK(retry_cell->step_index == 4);
    check_state0(fixture.read(retry_lease, 0), 4.0f, 0.25f);

    // Excess dt beyond maxSubsteps drops excess accumulator cleanly.
    core::RuntimeClockUpdate spike_clock;
    spike_clock.gameplay_time = spike_clock.unscaled_presentation_time =
        resume_clock.gameplay_time + std::chrono::seconds{1};
    run_step(retry_frame, retry_lease, spike_clock, false);
    CHECK(retry_cell->step_index == 8);
    CHECK(retry_cell->accumulator_steps == 0.0);
    check_state0(fixture.read(retry_lease, 0), 8.0f, 0.25f);

    // Outgoing Room transition: freezing reference_lease costs 0 views while retry_lease keeps
    // stepping smoothly and reference_lease preserves its last-stepped buffer.
    renderer.activate_simulations(std::array{retry_lease});
    renderer.begin_frame();
    CHECK_FALSE(renderer.step_simulations(std::array{fixture.step(reference_lease, 1, 0.25f)}));
    renderer.end_frame();
    renderer.begin_frame();
    REQUIRE(renderer.step_simulations(std::array{fixture.step(retry_lease, 1, 0.25f)}));
    CHECK(renderer.simulation_diagnostics().frame_views == 1);
    REQUIRE(fixture.draw_stage(false));
    renderer.end_frame();
    check_state0(fixture.read(reference_lease, 0), 3.0f, 0.25f);
    check_state0(fixture.read(retry_lease, 0), 9.0f, 0.25f);

    // Reset + deterministic prewarm reproduces the exact same readback.
    renderer.activate_simulations(std::array{reference_lease, retry_lease});
    renderer.clear_simulation(reference_lease);
    renderer.clear_simulation(retry_lease);
    REQUIRE(renderer.prewarm_simulations(std::array{fixture.step(reference_lease, 5, 0.25f)}));
    REQUIRE(renderer.prewarm_simulations(std::array{fixture.step(retry_lease, 5, 0.25f)}));
    const auto prewarm_a = fixture.read(reference_lease, 0);
    const auto prewarm_b = fixture.read(retry_lease, 0);
    check_state0(prewarm_a, 5.0f, 0.25f);
    CHECK(std::memcmp(prewarm_a.data(), prewarm_b.data(), prewarm_a.size() * sizeof(float)) == 0);
}

TEST_CASE("Built-in simulation-shallow-water and simulation-trail-fade shaders step on GPU",
          "[gpu][simulation]")
{
    SimulationFixture fixture;
    auto& renderer = fixture.renderer;
    const std::string shader_dir =
        std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system/shaders/bgfx/glsl-330/";
    constexpr std::uint16_t size = 16;
    const SimulationSurfaceDesc desc{
        .extent = {size, size}, .attachments = 1, .max_substeps = 4, .prewarm_steps = 0};

    auto read_sized = [&](const SimulationSurfaceLease& lease) {
        const auto source = renderer.simulation_texture(lease, 0).texture;
        Pixels pixels(size * size * 4);
        read_texture(source, size, bgfx::TextureFormat::RGBA32F, pixels.data());
        return pixels;
    };

    const auto u_dt = bgfx::createUniform("u_simDeltaTime", bgfx::UniformType::Vec4);
    const auto u_res = bgfx::createUniform("u_simResolution", bgfx::UniformType::Vec4);
    const auto u_params = bgfx::createUniform("u_simParams", bgfx::UniformType::Vec4);
    const auto u_impulse_pos = bgfx::createUniform("u_impulsePos", bgfx::UniformType::Vec4, 8);
    const auto u_impulse_dir = bgfx::createUniform("u_impulseDir", bgfx::UniformType::Vec4, 8);
    const auto u_impulse_count = bgfx::createUniform("u_impulseCount", bgfx::UniformType::Vec4);
    const auto s_prev = bgfx::createUniform("s_prevState0", bgfx::UniformType::Sampler);
    const auto s_mask = bgfx::createUniform("s_boundaryMask", bgfx::UniformType::Sampler);
    const auto u_wave = bgfx::createUniform("u_waveSpeed", bgfx::UniformType::Vec4);
    const auto u_damp = bgfx::createUniform("u_damping", bgfx::UniformType::Vec4);
    const auto u_strength = bgfx::createUniform("u_impulseStrength", bgfx::UniformType::Vec4);
    const auto u_rain = bgfx::createUniform("u_rainRate", bgfx::UniformType::Vec4);
    const auto u_decay = bgfx::createUniform("u_decay", bgfx::UniformType::Vec4);
    const auto u_adv = bgfx::createUniform("u_advection", bgfx::UniformType::Vec4);
    const auto u_diff = bgfx::createUniform("u_diffusion", bgfx::UniformType::Vec4);

    // Shoreline boundaryMask: left half water (255), right half land (0).
    std::vector<std::uint8_t> mask_bytes(size * size * 4, 0);
    for (std::uint16_t y = 0; y < size; ++y)
        for (std::uint16_t x = 0; x < size / 2; ++x)
            for (std::size_t c = 0; c < 4; ++c)
                mask_bytes[(y * size + x) * 4 + c] = 255;
    const auto mask_tex = bgfx::createTexture2D(
        size, size, false, 1, bgfx::TextureFormat::RGBA8,
        BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
        bgfx::copy(mask_bytes.data(), static_cast<std::uint32_t>(mask_bytes.size())));

    const auto water_prog =
        bgfx::createProgram(load_shader(shader_dir + "simulation_shallow_water.vs.bin"),
                            load_shader(shader_dir + "simulation_shallow_water.fs.bin"), true);
    const auto trail_prog =
        bgfx::createProgram(load_shader(shader_dir + "simulation_trail_fade.vs.bin"),
                            load_shader(shader_dir + "simulation_trail_fade.fs.bin"), true);
    REQUIRE(bgfx::isValid(water_prog));
    REQUIRE(bgfx::isValid(trail_prog));

    const auto water_lease = fixture.admit(desc);
    const auto trail_lease = fixture.admit(desc);
    renderer.activate_simulations(std::array{water_lease, trail_lease});

    auto step_water = [&](float impulse_amount, std::uint16_t substeps) {
        renderer.begin_frame();
        REQUIRE(renderer.step_simulations(std::array{SimulationStepRequest{
            water_lease, substeps, [&](const SimulationSubstep& substep) {
                const float dt[4]{1.0f / 60.0f, 0, 0, 0};
                const float res[4]{size, size, 1.0f / size, 1.0f / size};
                const float params[4]{substep.index / 60.0f, static_cast<float>(substep.index),
                                      7.0f, 0.0f};
                std::array<float, 32> pos{};
                pos[0] = 0.25f;
                pos[1] = 0.5f;
                pos[2] = 0.25f;
                pos[3] = impulse_amount;
                const std::array<float, 32> dir{};
                const float count[4]{impulse_amount > 0.0f ? 1.0f : 0.0f, 0, 0, 0};
                const float wave[4]{12.0f, 0, 0, 0};
                const float damp[4]{0.2f, 0, 0, 0};
                const float strength[4]{1.0f, 0, 0, 0};
                const float rain[4]{0.0f, 0, 0, 0};
                bgfx::setTexture(0, s_prev, bgfx::TextureHandle{substep.state[0]});
                bgfx::setTexture(4, s_mask, mask_tex);
                bgfx::setUniform(u_dt, dt);
                bgfx::setUniform(u_res, res);
                bgfx::setUniform(u_params, params);
                bgfx::setUniform(u_impulse_pos, pos.data(), 8);
                bgfx::setUniform(u_impulse_dir, dir.data(), 8);
                bgfx::setUniform(u_impulse_count, count);
                bgfx::setUniform(u_wave, wave);
                bgfx::setUniform(u_damp, damp);
                bgfx::setUniform(u_strength, strength);
                bgfx::setUniform(u_rain, rain);
                return core::Result<std::uint16_t, core::Diagnostics>::success(water_prog.idx);
            }}}));
        REQUIRE(fixture.draw_stage(false));
        renderer.end_frame();
    };

    step_water(1.0f, 1);
    step_water(0.0f, 3);
    const auto water_pixels = read_sized(water_lease);
    float max_open_water = 0.0f;
    float max_land = 0.0f;
    for (std::uint16_t y = 0; y < size; ++y)
        for (std::uint16_t x = 0; x < size; ++x) {
            const float h = std::abs(water_pixels[(y * size + x) * 4]);
            if (x < size / 2)
                max_open_water = std::max(max_open_water, h);
            else
                max_land = std::max(max_land, h);
        }
    CHECK(max_open_water > 0.01f);
    CHECK(max_land == 0.0f);

    auto step_trail = [&](float impulse_amount, std::uint16_t substeps) {
        renderer.begin_frame();
        REQUIRE(renderer.step_simulations(std::array{SimulationStepRequest{
            trail_lease, substeps, [&](const SimulationSubstep& substep) {
                const float dt[4]{1.0f / 60.0f, 0, 0, 0};
                const float res[4]{size, size, 1.0f / size, 1.0f / size};
                std::array<float, 32> pos{};
                pos[0] = 0.5f;
                pos[1] = 0.5f;
                pos[2] = 0.25f;
                pos[3] = impulse_amount;
                const std::array<float, 32> dir{};
                const float count[4]{impulse_amount > 0.0f ? 1.0f : 0.0f, 0, 0, 0};
                const float decay[4]{10.0f, 0, 0, 0};
                const float adv[4]{0, 0, 0, 0};
                const float diff[4]{0, 0, 0, 0};
                const float strength[4]{1.0f, 0, 0, 0};
                bgfx::setTexture(0, s_prev, bgfx::TextureHandle{substep.state[0]});
                bgfx::setUniform(u_dt, dt);
                bgfx::setUniform(u_res, res);
                bgfx::setUniform(u_impulse_pos, pos.data(), 8);
                bgfx::setUniform(u_impulse_dir, dir.data(), 8);
                bgfx::setUniform(u_impulse_count, count);
                bgfx::setUniform(u_decay, decay);
                bgfx::setUniform(u_adv, adv);
                bgfx::setUniform(u_diff, diff);
                bgfx::setUniform(u_strength, strength);
                return core::Result<std::uint16_t, core::Diagnostics>::success(trail_prog.idx);
            }}}));
        REQUIRE(fixture.draw_stage(false));
        renderer.end_frame();
    };

    step_trail(1.0f, 1);
    const auto peak_pixels = read_sized(trail_lease);
    float peak = 0.0f;
    for (std::size_t i = 0; i < size * size; ++i)
        peak = std::max(peak, peak_pixels[i * 4]);
    REQUIRE(peak > 0.5f);

    step_trail(0.0f, 4);
    const auto faded_pixels = read_sized(trail_lease);
    float faded = 0.0f;
    for (std::size_t i = 0; i < size * size; ++i)
        faded = std::max(faded, faded_pixels[i * 4]);
    CHECK(faded > 0.0f);
    CHECK(faded < peak);

    bgfx::destroy(trail_prog);
    bgfx::destroy(water_prog);
    bgfx::destroy(mask_tex);
    for (const auto u :
         {u_dt, u_res, u_params, u_impulse_pos, u_impulse_dir, u_impulse_count, s_prev, s_mask,
          u_wave, u_damp, u_strength, u_rain, u_decay, u_adv, u_diff})
        bgfx::destroy(u);
}

TEST_CASE("step_stage_simulations runs fixed-step, atomic retry, Reactive Driver timeScale, and "
          "pausePolicy on GPU",
          "[gpu][simulation]")
{
    SimulationFixture fixture;
    auto& renderer = fixture.renderer;
    const auto* preset = material_preset_contract("simulation-shallow-water");
    REQUIRE(preset != nullptr);
    const std::string variant = renderer.active_shader_variant();
    const std::string paths =
        "system:/shaders/bgfx/" + variant + "/" + std::string(preset->program_name);
    const std::string document =
        R"({"schema":"noveltea.shader-materials","shaders":{"water":{
        "interface_contract":")" +
        std::string(preset->contract_identity) + R"(","interface_fingerprint":")" +
        std::string(preset->contract_fingerprint) + R"(","stages":{"vertex":{"compiled":{")" +
        variant + R"(":{"runtimePath":")" + paths + R"(.vs.bin"}}},"fragment":{"compiled":{")" +
        variant + R"(":{"runtimePath":")" + paths + R"(.fs.bin"}}}},
        "uniforms":{"u_waveSpeed":{"type":"float","default":12.0},
                    "u_damping":{"type":"float","default":0.2},
                    "u_impulseStrength":{"type":"float","default":1.0},
                    "u_rainRate":{"type":"float","default":60.0}},
        "samplers":{"s_prevState0":{"type":"texture2d","stage":0,"binding":null},
                    "s_boundaryMask":{"type":"texture2d","stage":4,"binding":null}},
        "roles":["simulation"],
        "role_bindings":{"simulation":{"vertex":"water","fragment":"water"}}}},
        "materials":{"water":{"role":"simulation","shader":"water","uniforms":{},"textures":{}}}})";
    const auto parsed = parse_shader_material_project_json(document);
    REQUIRE(parsed.project);
    PinnedTestMaterials pinned(fixture.assets, *parsed.project, variant);
    renderer.set_shader_material_project(&*parsed.project);

    constexpr std::uint16_t size = 16;
    auto read_water = [&](const SimulationSurfaceLease& lease) {
        const auto source = renderer.simulation_texture(lease, 0).texture;
        Pixels pixels(size * size * 4);
        read_texture(source, size, bgfx::TextureFormat::RGBA32F, pixels.data());
        return pixels;
    };
    auto max_height = [](const Pixels& pixels) {
        float peak = 0.0f;
        for (std::size_t i = 0; i < pixels.size(); i += 4)
            peak = std::max(peak, std::abs(pixels[i]));
        return peak;
    };
    auto make_sim_entry = [&](core::LayoutClockDomain pause_policy, std::uint16_t prewarm_steps) {
        RealizedStageFrame::RealizedStageSimulation sim{
            .config = core::SimulationAttachment{
                .material =
                    core::compiled::MaterialApplication{
                        .material = core::MaterialId::create("water").value()},
                .width = size,
                .height = size,
                .attachment_count = 1,
                .fixed_fps = 60,
                .max_substeps = 4,
                .seed = 77,
                .prewarm_steps = prewarm_steps,
                .pause_policy = pause_policy,
                .time_scale = 1.0f,
            }};
        sim.cell = std::make_shared<RealizedStageFrame::StageSimulationCell>();
        sim.cell->seed = 77;
        sim.cell->needs_reset = true;
        sim.time_scale = 1.0f;
        return sim;
    };

    const auto occ_ref = core::StageOccurrenceId::from_number(1);
    const auto occ_retry = core::StageOccurrenceId::from_number(2);
    RealizedStageFrame ref_frame;
    RealizedStageFrame retry_frame;
    ref_frame.simulations.emplace(occ_ref, make_sim_entry(core::LayoutClockDomain::Gameplay, 0));
    retry_frame.simulations.emplace(occ_retry,
                                    make_sim_entry(core::LayoutClockDomain::Gameplay, 0));
    REQUIRE(stage_detail::admit_stage_simulations(ref_frame, renderer));
    REQUIRE(stage_detail::admit_stage_simulations(retry_frame, renderer));
    const auto ref_lease = ref_frame.simulations.at(occ_ref).cell->lease;
    const auto retry_lease = retry_frame.simulations.at(occ_retry).cell->lease;
    renderer.activate_simulations(std::array{ref_lease, retry_lease});
    REQUIRE(stage_detail::prewarm_stage_simulations(ref_frame, renderer));
    REQUIRE(stage_detail::prewarm_stage_simulations(retry_frame, renderer));
    CHECK_FALSE(ref_frame.simulations.at(occ_ref).cell->needs_reset);
    CHECK_FALSE(retry_frame.simulations.at(occ_retry).cell->needs_reset);

    auto run_real_step =
        [&](const RealizedStageFrame& frame, const core::RuntimeClockUpdate& clock, bool fail_stage,
            const std::map<core::StageOccurrenceId, float>* reactive_scales = nullptr) {
            renderer.begin_frame();
            auto stepped =
                stage_detail::step_stage_simulations(frame, clock, renderer, reactive_scales);
            if (!stepped) {
                for (const auto& diagnostic : stepped.error())
                    UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
            }
            REQUIRE(stepped);
            REQUIRE(fixture.draw_stage(fail_stage));
            renderer.end_frame();
        };

    // Anchor both frames at t = 0.
    const core::RuntimeClockUpdate anchor{};
    run_real_step(ref_frame, anchor, false);
    run_real_step(retry_frame, anchor, false);

    // A pointer brush sample at 144 Hz queues an impulse without stepping the 60 Hz field.
    const core::LocalPointerSample pointer{{.25f, .5f, .1f, 0.f}, {1.f, 1.f, 1.f, 1.f}};
    auto& ref_sim = ref_frame.simulations.at(occ_ref);
    auto& retry_sim = retry_frame.simulations.at(occ_retry);
    ref_frame.ambient_samples.local_pointer.emplace(occ_ref, pointer);
    retry_frame.ambient_samples.local_pointer.emplace(occ_retry, pointer);
    ref_sim.config.pointer_brush.emplace();
    retry_sim.config.pointer_brush.emplace();
    core::RuntimeClockUpdate pointer_clock;
    pointer_clock.gameplay_time = pointer_clock.unscaled_presentation_time =
        std::chrono::microseconds{6944};
    run_real_step(ref_frame, pointer_clock, false);
    run_real_step(retry_frame, pointer_clock, false);
    CHECK(retry_sim.cell->step_index == 0);
    REQUIRE(retry_sim.cell->impulses.count == 1);
    CHECK(retry_sim.cell->impulses.positions[0] == .25f);
    CHECK(retry_sim.cell->impulses.directions[0] == .1f);

    // The next sample has no admitted pointer, as when UI takes capture.
    ref_frame.ambient_samples.local_pointer.clear();
    retry_frame.ambient_samples.local_pointer.clear();
    for (int i = 1; i <= 8; ++i) {
        const std::array position{.125f * i, .5f, .08f, .08f};
        ref_sim.cell->impulses.push(position, {});
        retry_sim.cell->impulses.push(position, {});
    }
    REQUIRE(retry_sim.cell->impulses.count == 8);
    CHECK(retry_sim.cell->impulses.positions[28] == .875f);

    // 3.5 ticks at 60 Hz = 58,333 us -> 3 substeps, ~0.5 accumulator remainder.
    core::RuntimeClockUpdate step_clock;
    step_clock.gameplay_time = step_clock.unscaled_presentation_time =
        std::chrono::microseconds{58333};
    run_real_step(ref_frame, step_clock, false);
    const auto ref_pixels = read_water(ref_lease);
    CHECK(ref_frame.simulations.at(occ_ref).cell->step_index == 3);
    CHECK(max_height(ref_pixels) > 0.001f);

    // Late Stage failure discards both GPU buffers and clock state.
    run_real_step(retry_frame, step_clock, true);
    CHECK(retry_frame.simulations.at(occ_retry).cell->step_index == 0);
    CHECK(retry_sim.cell->accumulator_steps == Catch::Approx(.41664));
    CHECK(retry_sim.cell->impulses.count == 8);
    CHECK(retry_frame.simulations.at(occ_retry).cell->sampled_at == pointer_clock.gameplay_time);
    {
        const auto zero_tex = renderer.simulation_texture(retry_lease, 0).texture;
        std::uint32_t zero_pixel = 0xffffffff;
        read_texture(zero_tex, 1, bgfx::TextureFormat::RGBA8, &zero_pixel);
        CHECK(zero_pixel == 0);
    }

    // Retry with the exact same elapsed time matches uninterrupted reference bit-for-bit.
    run_real_step(retry_frame, step_clock, false);
    const auto retry_pixels = read_water(retry_lease);
    CHECK(retry_frame.simulations.at(occ_retry).cell->step_index ==
          ref_frame.simulations.at(occ_ref).cell->step_index);
    CHECK(retry_frame.simulations.at(occ_retry).cell->accumulator_steps ==
          ref_frame.simulations.at(occ_ref).cell->accumulator_steps);
    CHECK(retry_frame.simulations.at(occ_retry).cell->sampled_at ==
          ref_frame.simulations.at(occ_ref).cell->sampled_at);
    CHECK(std::memcmp(retry_pixels.data(), ref_pixels.data(),
                      retry_pixels.size() * sizeof(float)) == 0);

    CHECK(retry_sim.cell->impulses.count == 0);
    core::RuntimeClockUpdate next_clock = step_clock;
    next_clock.gameplay_time = next_clock.unscaled_presentation_time =
        std::chrono::microseconds{75000};
    run_real_step(ref_frame, next_clock, false);
    run_real_step(retry_frame, next_clock, false);
    REQUIRE(retry_sim.cell->step_index == 4);
    const auto next_pixels = read_water(retry_lease);
    CHECK(next_pixels == read_water(ref_lease));

    // Reactive Driver timeScale override: 0 freezes without clearing, 2 doubles step rate.
    const std::map<core::StageOccurrenceId, float> reactive_freeze{{occ_retry, 0.0f}};
    core::RuntimeClockUpdate frozen_clock;
    frozen_clock.gameplay_time = frozen_clock.unscaled_presentation_time = std::chrono::seconds{2};
    retry_sim.cell->impulses.push({.5f, .5f, .1f, .1f}, {});
    run_real_step(retry_frame, frozen_clock, false, &reactive_freeze);
    CHECK(retry_sim.cell->impulses.count == 0);
    CHECK(retry_sim.cell->step_index == 4);
    CHECK(read_water(retry_lease) == next_pixels);

    const std::map<core::StageOccurrenceId, float> reactive_double{{occ_retry, 2.0f}};
    core::RuntimeClockUpdate doubled_clock;
    doubled_clock.gameplay_time = doubled_clock.unscaled_presentation_time =
        frozen_clock.gameplay_time + std::chrono::microseconds{16667};
    run_real_step(retry_frame, doubled_clock, false, &reactive_double);
    // 0.5 remainder + 1 frame * 2.0 = 2.5 -> 2 substeps (4 -> 6), no backlog from frozen interval.
    CHECK(retry_frame.simulations.at(occ_retry).cell->step_index == 6);

    // Gameplay vs. Unscaled pausePolicy in one frame.
    const auto occ_gameplay = core::StageOccurrenceId::from_number(10);
    const auto occ_unscaled = core::StageOccurrenceId::from_number(11);
    RealizedStageFrame pause_frame;
    pause_frame.simulations.emplace(occ_gameplay,
                                    make_sim_entry(core::LayoutClockDomain::Gameplay, 0));
    pause_frame.simulations.emplace(
        occ_unscaled, make_sim_entry(core::LayoutClockDomain::UnscaledPresentation, 0));
    REQUIRE(stage_detail::admit_stage_simulations(pause_frame, renderer));
    stage_detail::activate_stage_simulations(pause_frame, renderer);
    REQUIRE(stage_detail::prewarm_stage_simulations(pause_frame, renderer));

    for (auto& [occurrence, sim] : pause_frame.simulations) {
        sim.uniforms.push_back({"u_rainRate", 0.f});
        sim.config.pointer_brush.emplace();
    }
    run_real_step(pause_frame, anchor, false);
    pause_frame.ambient_samples.local_pointer.emplace(occ_gameplay, pointer);
    pause_frame.ambient_samples.local_pointer.emplace(occ_unscaled, pointer);
    core::RuntimeClockUpdate paused_gameplay_clock;
    paused_gameplay_clock.gameplay_time = std::chrono::microseconds{0};
    paused_gameplay_clock.gameplay_paused = true;
    pause_frame.simulations.at(occ_gameplay).cell->impulses.push({.5f, .5f, .1f, .1f}, {});
    paused_gameplay_clock.unscaled_presentation_time = std::chrono::microseconds{50000};
    run_real_step(pause_frame, paused_gameplay_clock, false);
    CHECK(pause_frame.simulations.at(occ_gameplay).cell->step_index == 0);
    CHECK(pause_frame.simulations.at(occ_gameplay).cell->impulses.count == 0);
    {
        const auto zero_tex =
            renderer.simulation_texture(pause_frame.simulations.at(occ_gameplay).cell->lease, 0)
                .texture;
        std::uint32_t zero_pixel = 0xffffffff;
        read_texture(zero_tex, 1, bgfx::TextureFormat::RGBA8, &zero_pixel);
        CHECK(zero_pixel == 0);
    }
    CHECK(pause_frame.simulations.at(occ_unscaled).cell->step_index == 3);
    CHECK(max_height(read_water(pause_frame.simulations.at(occ_unscaled).cell->lease)) > 0.001f);

    // Deterministic seeded prewarm via prewarm_stage_simulations.
    RealizedStageFrame prewarm_frame;
    prewarm_frame.simulations.emplace(occ_gameplay,
                                      make_sim_entry(core::LayoutClockDomain::Gameplay, 4));
    prewarm_frame.simulations.emplace(
        occ_unscaled, make_sim_entry(core::LayoutClockDomain::UnscaledPresentation, 4));
    REQUIRE(stage_detail::admit_stage_simulations(prewarm_frame, renderer, 240));
    stage_detail::activate_stage_simulations(prewarm_frame, renderer);
    REQUIRE(stage_detail::prewarm_stage_simulations(prewarm_frame, renderer));
    CHECK(prewarm_frame.simulations.at(occ_gameplay).cell->step_index == 4);
    CHECK(prewarm_frame.simulations.at(occ_unscaled).cell->step_index == 4);
    const auto prewarm_a = read_water(prewarm_frame.simulations.at(occ_gameplay).cell->lease);
    const auto prewarm_b = read_water(prewarm_frame.simulations.at(occ_unscaled).cell->lease);
    CHECK(max_height(prewarm_a) > 0.001f);
    CHECK(std::memcmp(prewarm_a.data(), prewarm_b.data(), prewarm_a.size() * sizeof(float)) == 0);

    stage_detail::mark_simulations_reset(prewarm_frame);
    REQUIRE(stage_detail::prewarm_stage_simulations(prewarm_frame, renderer, 6, 1234));
    const auto& preview_cell = *prewarm_frame.simulations.at(occ_gameplay).cell;
    REQUIRE(preview_cell.step_index == 6);
    CHECK(preview_cell.seed == 1234);

    bool committed = false;
    const stage_detail::SimulationPreviewStep step{.speed = 2.0f,
                                                   .committed_step = [&] { committed = true; }};
    core::RuntimeClockUpdate preview_clock;
    preview_clock.unscaled_presentation_delta = std::chrono::seconds{1};
    renderer.begin_frame();
    REQUIRE(stage_detail::step_stage_simulations(prewarm_frame, preview_clock, renderer, nullptr,
                                                 &step));
    REQUIRE(fixture.draw_stage(false));
    renderer.end_frame();
    REQUIRE(committed);
    CHECK(preview_cell.step_index == 7);
    const auto stepped = read_water(preview_cell.lease);

    renderer.begin_frame();
    REQUIRE(fixture.draw_stage(false));
    renderer.draw_simulation_inspection(preview_cell.lease, 0, true);
    renderer.end_frame();
    CHECK(preview_cell.step_index == 7);
    CHECK(read_water(preview_cell.lease) == stepped);

    renderer.set_shader_material_project(nullptr);
}

TEST_CASE("Engine2D and Engine3D consumers sample live simulation textures, share one step across "
          "Cameras, and fall back to zero",
          "[gpu][simulation]")
{
    SimulationFixture fixture;
    auto& renderer = fixture.renderer;
    const std::string variant = renderer.active_shader_variant();
    const std::string base = "system:/shaders/bgfx/" + variant + "/";
    const auto* unlit_preset = material_preset_contract("engine-3d-unlit");
    REQUIRE(unlit_preset != nullptr);

    fixture.assets.mount_directory(
        "fixture", std::filesystem::path(NOVELTEA_SIMULATION_FIXTURE_SHADER).parent_path());

    ShaderMaterialProject materials;
    {
        ShaderDefinition shader2d;
        shader2d.id = ShaderId("sim-consume-2d");
        shader2d.roles = {ShaderRole::Engine2D};
        shader2d.stages = {
            {.stage = noveltea::ShaderStage::Vertex,
             .compiled = {ShaderCompiledBinaryRef::trusted_system(variant, base + "quad.vs.bin")}},
            {.stage = noveltea::ShaderStage::Fragment,
             .compiled = {ShaderCompiledBinaryRef::trusted_system(
                 variant, "fixture:/" + std::filesystem::path(NOVELTEA_SIMULATION_FIXTURE_SHADER)
                                            .filename()
                                            .string())}}};
        shader2d.uniforms = {{.name = "u_delta",
                              .type = ShaderUniformType::Vec4,
                              .default_value = std::array<float, 4>{0, 0, 0, 1.75f}}};
        shader2d.samplers = {{.name = "s_state0", .stage = 0}};
        MaterialDefinition mat2d;
        mat2d.id = MaterialId("consume-2d");
        mat2d.role = ShaderRole::Engine2D;
        mat2d.shader = shader2d.id;
        materials.shaders.push_back(std::move(shader2d));
        materials.materials.push_back(std::move(mat2d));
    }
    {
        ShaderDefinition shader3d;
        shader3d.id = ShaderId("sim-consume-3d");
        shader3d.roles = {ShaderRole::Engine3D};
        shader3d.interface_contract = std::string(unlit_preset->contract_identity);
        shader3d.interface_fingerprint = std::string(unlit_preset->contract_fingerprint);
        shader3d.stages = {{.stage = noveltea::ShaderStage::Vertex,
                            .compiled = {ShaderCompiledBinaryRef::trusted_system(
                                variant, base + "engine_3d_unlit.vs.bin")}},
                           {.stage = noveltea::ShaderStage::Fragment,
                            .compiled = {ShaderCompiledBinaryRef::trusted_system(
                                variant, base + "engine_3d_unlit.fs.bin")}}};
        shader3d.uniforms = {{.name = "u_baseColorFactor",
                              .type = ShaderUniformType::Vec4,
                              .default_value = std::array<float, 4>{0, 0, 0, 1}},
                             {.name = "u_emissiveFactor",
                              .type = ShaderUniformType::Vec4,
                              .default_value = std::array<float, 4>{1, 1, 1, 1}}};
        shader3d.samplers = {{.name = "s_baseColor", .stage = 0},
                             {.name = "s_emissive", .stage = 4}};
        MaterialDefinition mat3d;
        mat3d.id = MaterialId("consume-3d");
        mat3d.role = ShaderRole::Engine3D;
        mat3d.shader = shader3d.id;
        materials.shaders.push_back(std::move(shader3d));
        materials.materials.push_back(std::move(mat3d));
    }
    PinnedTestMaterials pinned(fixture.assets, materials, variant);
    renderer.set_shader_material_project(&materials);

    const auto readback_color =
        bgfx::createTexture2D(64, 64, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    REQUIRE(bgfx::isValid(readback_color));
    const auto readback_fb = bgfx::createFrameBuffer(1, &readback_color, false);
    REQUIRE(bgfx::isValid(readback_fb));

    auto compose_surfaces_to_readback = [&](std::span<const RenderSurface> surfaces) {
        QuadBatch copy;
        for (std::size_t i = 0; i < surfaces.size(); ++i) {
            QuadCommand cmd;
            cmd.rect = {static_cast<float>(i * 20), 0, 20, 64};
            cmd.uv = {0, 0, 1, 1};
            cmd.color = {1, 1, 1, 1};
            cmd.surface_source = surfaces[i];
            copy.draw(std::move(cmd));
        }
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, readback_fb);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x00000000);
        renderer.draw_stage_canvas(copy, {0, 0, 64, 64}, WorldCompositionPass::Ordinary);
    };
    auto read_readback_pixel = [&](std::size_t x, std::size_t y) {
        std::vector<std::uint8_t> bytes(64 * 64 * 4, 0);
        read_texture(readback_color.idx, 64, bgfx::TextureFormat::RGBA8, bytes.data());
        const std::size_t idx = (y * 64 + x) * 4;
        return std::array<std::uint8_t, 4>{bytes[idx], bytes[idx + 1], bytes[idx + 2],
                                           bytes[idx + 3]};
    };

    auto cam2 = renderer.allocate_stage_surface({0, 0, 64, 64}).value();
    auto world_surface = renderer.allocate_stage_surface({0, 0, 64, 64}, true).value();

    const SimulationSurfaceDesc desc{
        .extent = {extent, extent}, .attachments = 1, .max_substeps = 2, .linear_consumer = true};
    auto lease = fixture.admit(desc);
    renderer.activate_simulations(std::span(&lease, 1));

    const auto make_2d_batch = [](const SimulationSurfaceLease& sim) {
        QuadBatch batch;
        QuadCommand cmd;
        cmd.rect = {0, 0, 64, 64};
        cmd.uv = {0, 0, 1, 1};
        cmd.color = {1, 1, 1, 1};
        cmd.material = MaterialId("consume-2d");
        cmd.material_texture_overrides.push_back(MaterialTextureOverride{
            .name = "s_state0", .simulation = SimulationTextureSource{sim, 0, true}});
        batch.draw(std::move(cmd));
        return batch;
    };
    const auto make_3d_batch = [](const SimulationSurfaceLease& sim) {
        const auto camera =
            core::camera_matrices(core::Perspective3D{}, core::identity_matrix, Rect{0, 0, 64, 64});
        REQUIRE(camera);
        auto matrix = core::identity_matrix;
        matrix[14] = -2.0f;
        QuadCommand binding;
        binding.material = MaterialId("consume-3d");
        binding.material_texture_overrides.push_back(MaterialTextureOverride{
            .name = "s_emissive", .simulation = SimulationTextureSource{sim, 0, true}});
        WorldMeshCommand mesh_cmd{.shape = Rect{-4, -4, 8, 8},
                                  .world = matrix,
                                  .color = {1, 1, 1, 1},
                                  .material_binding = std::move(binding),
                                  .primitive_mesh = true};
        return WorldMeshBatch{*camera, {std::move(mesh_cmd)}};
    };

    // Single step -> shared across two 2D Camera outputs and one 3D World output in the same frame.
    renderer.begin_frame();
    REQUIRE(renderer.step_simulations(std::array{fixture.step(lease, 1, 0.75f)}));
    CHECK(renderer.simulation_diagnostics().frame_views == 1);
    const std::array passes{
        StageSurfacePass{fixture.canvas, {0, 0, 64, 64}, make_2d_batch(lease)},
        StageSurfacePass{cam2, {0, 0, 64, 64}, make_2d_batch(lease)},
        StageSurfacePass{world_surface, {0, 0, 64, 64}, make_3d_batch(lease)},
    };
    REQUIRE(renderer.draw_stage_surface_passes(passes));
    CHECK(renderer.simulation_diagnostics().frame_views == 1);
    const std::array live_surfaces{fixture.canvas->surface, cam2->surface, world_surface->surface};
    compose_surfaces_to_readback(live_surfaces);
    renderer.end_frame();

    const auto px_cam1 = read_readback_pixel(10, 32);
    const auto px_cam2 = read_readback_pixel(30, 32);
    const auto px_3d = read_readback_pixel(50, 32);
    CHECK(px_cam1[0] > 128);
    CHECK(px_cam1 == px_cam2);
    CHECK(px_3d[0] > 128);

    // Zero-float-RT fallback: consumers read 1x1 zero texture cleanly.
    renderer.set_simulation_capability_for_test(SimulationFloatCapability{});
    auto fallback_lease = fixture.admit(desc);
    renderer.activate_simulations(std::span(&fallback_lease, 1));
    renderer.begin_frame();
    REQUIRE(renderer.step_simulations(std::array{fixture.step(fallback_lease, 1, 0.75f)}));
    CHECK(renderer.simulation_diagnostics().frame_views == 0);
    const std::array fallback_passes{
        StageSurfacePass{fixture.canvas, {0, 0, 64, 64}, make_2d_batch(fallback_lease)},
        StageSurfacePass{world_surface, {0, 0, 64, 64}, make_3d_batch(fallback_lease)},
    };
    REQUIRE(renderer.draw_stage_surface_passes(fallback_passes));
    const std::array fallback_surfaces{fixture.canvas->surface, world_surface->surface};
    compose_surfaces_to_readback(fallback_surfaces);
    renderer.end_frame();

    CHECK(read_readback_pixel(10, 32)[0] == 0);
    CHECK(read_readback_pixel(30, 32)[0] == 0);

    bgfx::destroy(readback_fb);
    bgfx::destroy(readback_color);
    cam2.reset();
    world_surface.reset();
    renderer.set_shader_material_project(nullptr);
}

TEST_CASE("Multi-instance Composition isolation, exported surface sampling and chained "
          "simulation DAG readback",
          "[gpu][simulation]")
{
    SimulationFixture fixture;
    auto& renderer = fixture.renderer;
    const std::string variant = renderer.active_shader_variant();
    const std::string base = "system:/shaders/bgfx/" + variant + "/";
    const auto* water_preset = material_preset_contract("simulation-shallow-water");
    REQUIRE(water_preset != nullptr);

    fixture.assets.mount_directory(
        "fixture", std::filesystem::path(NOVELTEA_SIMULATION_FIXTURE_SHADER).parent_path());
    const std::string fixture_fs =
        "fixture:/" + std::filesystem::path(NOVELTEA_SIMULATION_FIXTURE_SHADER).filename().string();

    ShaderMaterialProject materials;
    // 1. Raw-data DAG simulation fixture shader (state0 += u_delta, state3 += s_upstream).
    // Producer declares only s_state0..3; consumer also declares s_upstream on stage 4.
    {
        ShaderDefinition prod_shader;
        prod_shader.id = ShaderId("sim-dag-producer");
        prod_shader.roles = {ShaderRole::Simulation};
        prod_shader.stages = {
            {.stage = noveltea::ShaderStage::Vertex,
             .compiled = {ShaderCompiledBinaryRef::trusted_system(variant, base + "quad.vs.bin")}},
            {.stage = noveltea::ShaderStage::Fragment,
             .compiled = {ShaderCompiledBinaryRef::trusted_system(variant, fixture_fs)}}};
        prod_shader.uniforms = {{.name = "u_delta",
                                 .type = ShaderUniformType::Vec4,
                                 .default_value = std::array<float, 4>{1.0f, 0.0f, 0.0f, 0.0f}}};
        prod_shader.samplers = {{.name = "s_prevState0", .stage = 0},
                                {.name = "s_prevState1", .stage = 1},
                                {.name = "s_prevState2", .stage = 2},
                                {.name = "s_prevState3", .stage = 3}};
        MaterialDefinition prod_mat;
        prod_mat.id = MaterialId("sim-dag-producer");
        prod_mat.role = ShaderRole::Simulation;
        prod_mat.shader = prod_shader.id;

        ShaderDefinition cons_shader = prod_shader;
        cons_shader.id = ShaderId("sim-dag-consumer");
        cons_shader.uniforms[0].default_value = std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f};
        cons_shader.samplers.push_back({.name = "s_upstream", .stage = 4});
        MaterialDefinition cons_mat;
        cons_mat.id = MaterialId("sim-dag-consumer");
        cons_mat.role = ShaderRole::Simulation;
        cons_mat.shader = cons_shader.id;

        materials.shaders.push_back(std::move(prod_shader));
        materials.materials.push_back(std::move(prod_mat));
        materials.shaders.push_back(std::move(cons_shader));
        materials.materials.push_back(std::move(cons_mat));
    }
    // 2. Shallow-water preset for multi-instance Composition isolation.
    {
        const std::string water_paths = base + std::string(water_preset->program_name);
        ShaderDefinition water_shader;
        water_shader.id = ShaderId("sim-water");
        water_shader.roles = {ShaderRole::Simulation};
        water_shader.interface_contract = std::string(water_preset->contract_identity);
        water_shader.interface_fingerprint = std::string(water_preset->contract_fingerprint);
        water_shader.stages = {{.stage = noveltea::ShaderStage::Vertex,
                                .compiled = {ShaderCompiledBinaryRef::trusted_system(
                                    variant, water_paths + ".vs.bin")}},
                               {.stage = noveltea::ShaderStage::Fragment,
                                .compiled = {ShaderCompiledBinaryRef::trusted_system(
                                    variant, water_paths + ".fs.bin")}}};
        water_shader.uniforms = {
            {.name = "u_waveSpeed", .type = ShaderUniformType::Float, .default_value = 12.0f},
            {.name = "u_damping", .type = ShaderUniformType::Float, .default_value = 0.2f},
            {.name = "u_impulseStrength", .type = ShaderUniformType::Float, .default_value = 1.0f},
            {.name = "u_rainRate", .type = ShaderUniformType::Float, .default_value = 60.0f},
        };
        water_shader.samplers = {{.name = "s_prevState0", .stage = 0},
                                 {.name = "s_boundaryMask", .stage = 4}};
        MaterialDefinition mat;
        mat.id = MaterialId("sim-water");
        mat.role = ShaderRole::Simulation;
        mat.shader = water_shader.id;
        materials.shaders.push_back(std::move(water_shader));
        materials.materials.push_back(std::move(mat));
    }
    // 3. 2D display material sampling an exported simulation surface via s_state0.
    {
        ShaderDefinition display_shader;
        display_shader.id = ShaderId("display-dag");
        display_shader.roles = {ShaderRole::Engine2D};
        display_shader.stages = {
            {.stage = noveltea::ShaderStage::Vertex,
             .compiled = {ShaderCompiledBinaryRef::trusted_system(variant, base + "quad.vs.bin")}},
            {.stage = noveltea::ShaderStage::Fragment,
             .compiled = {ShaderCompiledBinaryRef::trusted_system(variant, fixture_fs)}}};
        display_shader.uniforms = {{.name = "u_delta",
                                    .type = ShaderUniformType::Vec4,
                                    .default_value = std::array<float, 4>{0, 0, 0, 1.0f}}};
        display_shader.samplers = {{.name = "s_state0", .stage = 0}};
        MaterialDefinition mat;
        mat.id = MaterialId("display-2d");
        mat.role = ShaderRole::Engine2D;
        mat.shader = display_shader.id;
        materials.shaders.push_back(std::move(display_shader));
        materials.materials.push_back(std::move(mat));
    }

    PinnedTestMaterials pinned(fixture.assets, materials, variant);
    renderer.set_shader_material_project(&materials);

    constexpr std::uint16_t size = 16;
    const auto shell_owner = []() -> core::PresentationOwner {
        return core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)};
    };
    auto read_attachment_center = [&](const SimulationSurfaceLease& lease, std::uint8_t att) {
        const auto tex = renderer.simulation_texture(lease, att).texture;
        Pixels pixels(size * size * 4, -1.0f);
        read_texture(tex, size, bgfx::TextureFormat::RGBA32F, pixels.data());
        const std::size_t center = ((size / 2) * size + (size / 2)) * 4;
        return std::array<float, 4>{pixels[center], pixels[center + 1], pixels[center + 2],
                                    pixels[center + 3]};
    };
    auto max_height = [&](const SimulationSurfaceLease& lease) {
        const auto tex = renderer.simulation_texture(lease, 0).texture;
        Pixels pixels(size * size * 4, 0.0f);
        read_texture(tex, size, bgfx::TextureFormat::RGBA32F, pixels.data());
        float peak = 0.0f;
        for (std::size_t i = 0; i < pixels.size(); i += 4)
            peak = std::max(peak, std::abs(pixels[i]));
        return peak;
    };

    auto make_sim_attachment = [&](const char* mat_id, std::uint8_t attachments, std::uint16_t fps,
                                   std::uint16_t max_sub, std::uint32_t seed, std::uint16_t prewarm,
                                   core::LayoutClockDomain policy, float time_scale = 1.0f) {
        return core::SimulationAttachment{
            .material =
                core::compiled::MaterialApplication{.material =
                                                        core::MaterialId::create(mat_id).value()},
            .width = size,
            .height = size,
            .attachment_count = attachments,
            .fixed_fps = fps,
            .max_substeps = max_sub,
            .seed = seed,
            .prewarm_steps = prewarm,
            .pause_policy = policy,
            .time_scale = time_scale,
        };
    };

    // Part A: Two mounted instances of the same shallow-water Composition maintain completely
    // independent wave states with zero cross-instance bleed.
    {
        core::SpatialDefinitions defs;
        core::Composition water_comp{core::CompositionId::create("water-puddle").value(), {}};
        core::StageNode sim_node{.id = core::StageNodeId::create("sim").value()};
        sim_node.attachments.emplace_back(make_sim_attachment(
            "sim-water", 1, 60, 4, 77, 0, core::LayoutClockDomain::Gameplay, 1.0f));
        water_comp.nodes.push_back(std::move(sim_node));
        water_comp.contract.surfaces.emplace(
            "water",
            core::CompositionSurfaceExport{.node = {core::StageNodeId::create("sim").value()}});
        defs.compositions.emplace(water_comp.id, std::move(water_comp));

        core::Stage stage{
            core::StageId::create("two-puddles").value(), core::StageSpace::Canvas2D, {}, {}};
        core::StageNode mount_a{.id = core::StageNodeId::create("puddle-a").value()};
        mount_a.composition = core::CompositionId::create("water-puddle").value();
        core::StageNode mount_b{.id = core::StageNodeId::create("puddle-b").value()};
        mount_b.composition = core::CompositionId::create("water-puddle").value();
        stage.nodes.push_back(std::move(mount_a));
        stage.nodes.push_back(std::move(mount_b));
        defs.stages.emplace(stage.id, stage);

        core::StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(
            defs, {core::StageMount{
                      .key = core::StageMountKey{shell_owner(),
                                                 core::StageMountSlotId::create("main").value()},
                      .stage = stage.id}}));

        RealizedStageFrame frame;
        frame.snapshot = std::make_shared<core::StageSnapshot>(occurrences.snapshot());
        std::optional<core::StageOccurrenceId> occ_a;
        std::optional<core::StageOccurrenceId> occ_b;
        for (const auto& node : frame.snapshot->stages.front().nodes) {
            const auto* sim = core::stage_simulation(node.attachments);
            if (!sim)
                continue;
            RealizedStageFrame::RealizedStageSimulation realized{.config = *sim};
            realized.cell = std::make_shared<RealizedStageFrame::StageSimulationCell>();
            realized.cell->seed = sim->seed;
            realized.cell->needs_reset = true;
            if (node.key.address.composition_instances.front() ==
                core::StageNodePath{core::StageNodeId::create("puddle-a").value()}) {
                occ_a = node.occurrence;
                realized.time_scale = 1.0f;
            } else {
                occ_b = node.occurrence;
                // Keep puddle-b frozen at timeScale=0 to prove zero bleed from puddle-a.
                realized.time_scale = 0.0f;
            }
            frame.simulations.emplace(node.occurrence, std::move(realized));
        }
        REQUIRE(occ_a.has_value());
        REQUIRE(occ_b.has_value());
        CHECK(*occ_a != *occ_b);
        REQUIRE(stage_detail::admit_stage_simulations(frame, renderer));
        stage_detail::activate_stage_simulations(frame, renderer);
        const auto prewarm_res = stage_detail::prewarm_stage_simulations(frame, renderer);
        if (!prewarm_res) {
            for (const auto& d : prewarm_res.error())
                UNSCOPED_INFO(d.code << ": " << d.message);
        }
        REQUIRE(prewarm_res);

        auto run_water_tick = [&](const core::RuntimeClockUpdate& clock) {
            renderer.begin_frame();
            REQUIRE(stage_detail::step_stage_simulations(frame, clock, renderer));
            REQUIRE(fixture.draw_stage(false));
            renderer.end_frame();
        };
        core::RuntimeClockUpdate clock{};
        run_water_tick(clock);
        clock.gameplay_time = clock.unscaled_presentation_time = std::chrono::microseconds{58333};
        run_water_tick(clock);

        CHECK(frame.simulations.at(*occ_a).cell->step_index == 3);
        CHECK(frame.simulations.at(*occ_b).cell->step_index == 0);
        CHECK(max_height(frame.simulations.at(*occ_a).cell->lease) > 0.001f);
        // Frozen puddle-b still holds its zero initial texture with zero bleed from puddle-a.
        const auto b_tex =
            renderer.simulation_texture(frame.simulations.at(*occ_b).cell->lease, 0).texture;
        std::uint32_t b_zero = 0xffffffff;
        read_texture(b_tex, 1, bgfx::TextureFormat::RGBA8, &b_zero);
        CHECK(b_zero == 0);
    }

    // Part B: Grandchild re-export sampling + chained Simulation Surface DAG execution
    // (unequal prewarmSteps topological order, producer final-tick-state visibility,
    // mixed gameplay/unscaled pausePolicy, timeScale == 0 frozen producer reads,
    // parent drawable zero-extra-step sampling, and atomic candidate cycle rejection).
    core::SpatialDefinitions defs;
    {
        core::Composition core_comp{core::CompositionId::create("dag-core").value(), {}};
        core::StageNode sim_node{.id = core::StageNodeId::create("sim").value()};
        sim_node.attachments.emplace_back(make_sim_attachment(
            "sim-dag-producer", 4, 120, 4, 10, 4, core::LayoutClockDomain::Gameplay, 1.0f));
        core_comp.nodes.push_back(std::move(sim_node));
        core_comp.contract.surfaces.emplace(
            "height",
            core::CompositionSurfaceExport{.node = {core::StageNodeId::create("sim").value()}});
        defs.compositions.emplace(core_comp.id, std::move(core_comp));
    }
    {
        core::Composition wrapper{core::CompositionId::create("dag-wrapper").value(), {}};
        core::StageNode inner{.id = core::StageNodeId::create("inner").value()};
        inner.composition = core::CompositionId::create("dag-core").value();
        wrapper.nodes.push_back(std::move(inner));
        wrapper.contract.surfaces.emplace(
            "surface",
            core::CompositionSurfaceExport{.node = {core::StageNodeId::create("inner").value()},
                                           .export_name = "height"});
        defs.compositions.emplace(wrapper.id, std::move(wrapper));
    }

    core::Stage stage{
        core::StageId::create("dag-stage").value(), core::StageSpace::Canvas2D, {}, {}};
    {
        core::StageNode mount_a{.id = core::StageNodeId::create("producer-mount").value()};
        mount_a.composition = core::CompositionId::create("dag-wrapper").value();
        stage.nodes.push_back(std::move(mount_a));

        // Downstream consumer at 30 Hz (1 substep per 33.3 ms) reading producer-mount's
        // 120 Hz producer (4 substeps per 33.3 ms) through grandchild re-export.
        core::StageNode downstream{.id = core::StageNodeId::create("downstream").value()};
        auto consumer_sim =
            make_sim_attachment("sim-dag-consumer", 4, 30, 1, 99, 1,
                                core::LayoutClockDomain::UnscaledPresentation, 1.0f);
        consumer_sim.material.simulations.push_back(
            core::compiled::MaterialApplicationSimulationOverride{
                .name = "s_upstream",
                .node = {core::StageNodeId::create("producer-mount").value()},
                .export_name = "surface",
                .attachment = 0,
                .linear = false});
        downstream.attachments.emplace_back(std::move(consumer_sim));
        stage.nodes.push_back(std::move(downstream));

        // Parent drawable sampling producer-mount's exported surface.
        core::StageNode draw_a{.id = core::StageNodeId::create("draw-a").value()};
        core::Visual vis;
        vis.bounds = {0, 0, 64, 64};
        vis.material = core::compiled::MaterialApplication{
            .material = core::MaterialId::create("display-2d").value()};
        vis.material->simulations.push_back(core::compiled::MaterialApplicationSimulationOverride{
            .name = "s_state0",
            .node = {core::StageNodeId::create("producer-mount").value()},
            .export_name = "surface",
            .attachment = 0,
            .linear = false});
        draw_a.attachments.emplace_back(std::move(vis));
        stage.nodes.push_back(std::move(draw_a));
    }
    defs.stages.emplace(stage.id, stage);

    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(
        defs, {core::StageMount{
                  .key = core::StageMountKey{shell_owner(),
                                             core::StageMountSlotId::create("main").value()},
                  .stage = stage.id}}));

    RealizedStageFrame frame;
    frame.snapshot = std::make_shared<core::StageSnapshot>(occurrences.snapshot());

    std::optional<core::StageOccurrenceId> occ_prod;
    std::optional<core::StageOccurrenceId> occ_down;
    std::optional<core::StageOccurrenceId> occ_draw;
    for (const auto& node : frame.snapshot->stages.front().nodes) {
        if (const auto* sim = core::stage_simulation(node.attachments)) {
            RealizedStageFrame::RealizedStageSimulation realized{.config = *sim};
            realized.cell = std::make_shared<RealizedStageFrame::StageSimulationCell>();
            realized.cell->seed = sim->seed;
            realized.cell->needs_reset = true;
            realized.time_scale = sim->time_scale;
            if (!node.key.address.composition_instances.empty())
                occ_prod = node.occurrence;
            else
                occ_down = node.occurrence;
            frame.simulations.emplace(node.occurrence, std::move(realized));
        }
        if (node.key.address.composition_instances.empty() &&
            node.key.address.terminal ==
                core::StageNodePath{core::StageNodeId::create("draw-a").value()}) {
            occ_draw = node.occurrence;
            (void)frame.sprites[StageSpriteKey{node.occurrence, 0}];
        }
    }
    REQUIRE(occ_prod.has_value());
    REQUIRE(occ_down.has_value());
    REQUIRE(occ_draw.has_value());
    REQUIRE(frame.simulations.size() == 2);

    // Admit + activate: exactly 2 live slots (no extra slot for grandchild re-export).
    REQUIRE(stage_detail::admit_stage_simulations(frame, renderer));
    stage_detail::activate_stage_simulations(frame, renderer);
    CHECK(renderer.simulation_diagnostics().slots == 2);

    // Verify topological order puts producer before downstream.
    const auto pos_prod = std::ranges::find(frame.simulation_order, *occ_prod);
    const auto pos_down = std::ranges::find(frame.simulation_order, *occ_down);
    REQUIRE(pos_prod != frame.simulation_order.end());
    REQUIRE(pos_down != frame.simulation_order.end());
    CHECK(pos_prod < pos_down);

    // Verify parent drawable bound to the exact same lease as producer's terminal occurrence.
    const auto& draw_bindings = frame.sprites.at({*occ_draw, 0}).texture_bindings;
    REQUIRE(draw_bindings.size() == 1);
    REQUIRE(draw_bindings[0].simulation.has_value());
    CHECK(draw_bindings[0].simulation->lease == frame.simulations.at(*occ_prod).cell->lease);

    const auto near = [](float value, float expected) {
        return std::abs(value - expected) < 1e-3f;
    };

    // 1. Unequal prewarmSteps topological ordering:
    //    producer prewarms 4 steps -> state0.r == 4.0 BEFORE downstream prewarms 1 step.
    //    downstream runs 1 step -> state0.a == 1.0, state3.r == 4.0.
    const auto prewarm_res = stage_detail::prewarm_stage_simulations(frame, renderer);
    if (!prewarm_res) {
        for (const auto& d : prewarm_res.error())
            UNSCOPED_INFO(d.code << ": " << d.message);
    }
    REQUIRE(prewarm_res);
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_prod).cell->lease, 0)[0], 4.0f));
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_down).cell->lease, 0)[3], 1.0f));
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_down).cell->lease, 3)[0], 4.0f));

    auto run_tick = [&](const core::RuntimeClockUpdate& clock) {
        renderer.begin_frame();
        auto stepped = stage_detail::step_stage_simulations(frame, clock, renderer);
        if (!stepped) {
            for (const auto& d : stepped.error())
                UNSCOPED_INFO(d.code << ": " << d.message);
        }
        REQUIRE(stepped);
        REQUIRE(fixture.draw_stage(false));
        renderer.end_frame();
    };

    core::RuntimeClockUpdate clock{};
    run_tick(clock);

    // 2. Producer final-tick-state visibility:
    //    Advance both clocks by 33,334 us (1/30 s):
    //    - producer (120 Hz, maxSubsteps=4) runs 4 substeps -> state0.r == 8.0.
    //    - downstream (30 Hz, maxSubsteps=1) runs 1 substep -> state0.a == 2.0, reads producer's
    //      final settled 8.0 (never intermediate substeps 5, 6, or 7) -> state3.r == 8.0.
    clock.gameplay_time = std::chrono::microseconds{33334};
    clock.unscaled_presentation_time = std::chrono::microseconds{33334};
    run_tick(clock);
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_prod).cell->lease, 0)[0], 8.0f));
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_down).cell->lease, 0)[3], 2.0f));
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_down).cell->lease, 3)[0], 8.0f));

    // 3. Mixed gameplay / unscaled pause policy:
    //    Freeze gameplay_time while advancing unscaled_presentation_time by another 33,334 us:
    //    - producer (Gameplay) runs 0 substeps and holds 8.0.
    //    - downstream (UnscaledPresentation) runs 1 substep -> state0.a == 3.0, state3.r == 8.0.
    clock.unscaled_presentation_time = std::chrono::microseconds{66668};
    run_tick(clock);
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_prod).cell->lease, 0)[0], 8.0f));
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_down).cell->lease, 0)[3], 3.0f));
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_down).cell->lease, 3)[0], 8.0f));

    // 4. timeScale == 0 frozen producer reads:
    //    Freeze producer via timeScale = 0 while advancing BOTH clocks by 33,334 us:
    //    - producer runs 0 substeps and holds 8.0 without clearing.
    //    - downstream runs 1 substep -> state0.a == 4.0, state3.r == 8.0.
    frame.simulations.at(*occ_prod).time_scale = 0.0f;
    clock.gameplay_time = std::chrono::microseconds{66668};
    clock.unscaled_presentation_time = std::chrono::microseconds{100002};
    run_tick(clock);
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_prod).cell->lease, 0)[0], 8.0f));
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_down).cell->lease, 0)[3], 4.0f));
    CHECK(near(read_attachment_center(frame.simulations.at(*occ_down).cell->lease, 3)[0], 8.0f));

    // 5. Parent drawable renders exported Composition surface with zero extra simulation step.
    const auto readback_color =
        bgfx::createTexture2D(64, 64, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    REQUIRE(bgfx::isValid(readback_color));
    const auto readback_fb = bgfx::createFrameBuffer(1, &readback_color, false);
    REQUIRE(bgfx::isValid(readback_fb));
    renderer.begin_frame();
    {
        QuadBatch batch;
        QuadCommand cmd;
        cmd.rect = {0, 0, 64, 64};
        cmd.uv = {0, 0, 1, 1};
        cmd.color = {1, 1, 1, 1};
        cmd.material = MaterialId("display-2d");
        cmd.material_texture_overrides = draw_bindings;
        batch.draw(std::move(cmd));
        bgfx::setViewFrameBuffer(ViewWorldTargetContent, readback_fb);
        bgfx::setViewClear(ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x00000000);
        renderer.draw_stage_canvas(batch, {0, 0, 64, 64}, WorldCompositionPass::Ordinary);
    }
    CHECK(renderer.simulation_diagnostics().frame_views == 0);
    renderer.end_frame();
    {
        std::vector<std::uint8_t> bytes(64 * 64 * 4, 0);
        read_texture(readback_color.idx, 64, bgfx::TextureFormat::RGBA8, bytes.data());
        const std::size_t idx = (32 * 64 + 32) * 4;
        // state0.r == 8.0 clamps to 255 in RGBA8.
        CHECK(bytes[idx] == 255);
    }
    bgfx::destroy(readback_fb);
    bgfx::destroy(readback_color);

    // 6. Candidate admission rejects a cyclic simulation DAG atomically without touching the pool.
    {
        const auto active_before = renderer.simulation_diagnostics().slots;
        RealizedStageFrame cyclic;
        auto snap = std::make_shared<core::StageSnapshot>();
        core::MountedStage ms{
            core::StageMountKey{shell_owner(), core::StageMountSlotId::create("cyc").value()},
            core::StageId::create("cyc").value(), core::StageSpace::Canvas2D};
        auto sim_a = make_sim_attachment("sim-dag-consumer", 4, 60, 1, 1, 0,
                                         core::LayoutClockDomain::Gameplay);
        sim_a.material.simulations.push_back(core::compiled::MaterialApplicationSimulationOverride{
            .name = "s_upstream", .node = {core::StageNodeId::create("b").value()}});
        auto sim_b = make_sim_attachment("sim-dag-consumer", 4, 60, 1, 2, 0,
                                         core::LayoutClockDomain::Gameplay);
        sim_b.material.simulations.push_back(core::compiled::MaterialApplicationSimulationOverride{
            .name = "s_upstream", .node = {core::StageNodeId::create("a").value()}});
        const auto occ1 = core::StageOccurrenceId::from_number(9001);
        const auto occ2 = core::StageOccurrenceId::from_number(9002);
        ms.nodes.push_back(
            core::MountedStageNode{.key = {ms.key, {{}, {core::StageNodeId::create("a").value()}}},
                                   .authored = {ms.stage, {core::StageNodeId::create("a").value()}},
                                   .occurrence = occ1,
                                   .attachments = {sim_a}});
        ms.nodes.push_back(
            core::MountedStageNode{.key = {ms.key, {{}, {core::StageNodeId::create("b").value()}}},
                                   .authored = {ms.stage, {core::StageNodeId::create("b").value()}},
                                   .occurrence = occ2,
                                   .attachments = {sim_b}});
        snap->stages.push_back(std::move(ms));
        cyclic.snapshot = std::move(snap);
        cyclic.simulations.emplace(occ1,
                                   RealizedStageFrame::RealizedStageSimulation{.config = sim_a});
        cyclic.simulations.emplace(occ2,
                                   RealizedStageFrame::RealizedStageSimulation{.config = sim_b});
        const auto rejected = stage_detail::admit_stage_simulations(cyclic, renderer);
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().front().code == "stage.simulation_cycle");
        CHECK(renderer.simulation_diagnostics().slots == active_before);
    }

    renderer.set_shader_material_project(nullptr);
}
#endif
