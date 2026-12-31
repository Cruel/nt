#include "host/stage_draw_plan.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/platform.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/render/material_codec.hpp"
#include "noveltea/render/material_contract.hpp"
#include "noveltea/world_presentation.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/render_host.hpp"
#include "stage_simulation.hpp"

#include <bgfx/bgfx.h>
#include <bx/math.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <regex>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;

namespace {

constexpr std::uint16_t view_size = 64;
constexpr SimulationFloatCapability full_float{true, true, true, true, 4};
constexpr SimulationFloatCapability half_float{false, true, false, true, 4};
constexpr SimulationFloatCapability no_float{};

template<class Id> Id id(const char* value) { return Id::create(value).value(); }

template<class T> struct Pin final : assets::AssetLeaseControl<T> {
    T value;
    assets::AssetCacheKey key;
    void assert_owner_thread() const noexcept override {}
    void retain_pin_on_owner() noexcept override {}
    void release_pin_on_owner() noexcept override {}
    void mark_used_on_owner() noexcept override {}
    const T& asset_on_owner() const noexcept override { return value; }
    const assets::AssetCacheKey& cache_key_on_owner() const noexcept override { return key; }
};
template<class T> assets::AssetLease<T> pin(T value, assets::AssetCacheKey key)
{
    auto control = std::make_shared<Pin<T>>();
    control->value = std::move(value);
    control->key = std::move(key);
    return assets::AssetLease<T>::adopt_existing_pin_on_owner(control);
}

using Value = compiled::MaterialParameterValue;
using Parameters = std::map<std::string, Value>;
using Textures = std::map<std::string, const char*>;

compiled::MaterialApplication application(const char* material, const Parameters& parameters,
                                          const Textures& textures = {})
{
    using Type = compiled::MaterialParameterType;
    constexpr Type types[]{Type::Float, Type::Vec2, Type::Vec3,  Type::Vec4,    Type::Color,
                           Type::Int,   Type::Bool, Type::Curve, Type::Gradient};
    compiled::MaterialApplication result{id<core::MaterialId>(material), {}, {}};
    for (const auto& [name, value] : parameters)
        result.parameters.push_back(
            {name, types[value.index()], compiled::MaterialApplicationLiteralSource{value}});
    for (const auto& [name, asset] : textures)
        result.textures.push_back({name, id<AssetId>(asset)});
    return result;
}

// Every particle leaves the origin the same way and lives for 10 seconds.
Parameters still()
{
    return {{"u_lifetime", std::array{10.0, 10.0}},
            {"u_speed", std::array{0.0, 0.0}},
            {"u_spread", 0.0},
            {"u_startScale", std::array{1.0, 1.0}},
            {"u_startRotation", std::array{0.0, 0.0}}};
}
Parameters operator+(Parameters base, const Parameters& changes)
{
    for (const auto& [name, value] : changes)
        base.insert_or_assign(name, value);
    return base;
}

ParticleEmitter emitter(const Parameters& process, const Parameters& draw,
                        const Textures& process_textures = {}, const Textures& draw_textures = {})
{
    return {.process_material = application("process", process, process_textures),
            .draw_material = application("draw", draw, draw_textures),
            .max_particles = 16};
}

struct Particle {
    Vec3 position;
    float age = 0; // Seconds.
    Vec3 velocity;
    float lifetime = 0;
    std::array<float, 4> extra{};
    [[nodiscard]] bool alive() const { return lifetime > 0 && age < lifetime; }
    bool operator==(const Particle&) const = default;
};
using Particles = std::vector<Particle>;

std::size_t alive(const Particles& particles)
{
    return static_cast<std::size_t>(std::ranges::count_if(particles, &Particle::alive));
}

struct Fixture {
    Platform platform;
    assets::AssetManager assets;
    Renderer renderer;
    std::optional<ShaderMaterialProject> materials;
    std::vector<assets::StructuredAssetLeaseRecord> records;
    std::vector<bgfx::ProgramHandle> programs;
    std::vector<bgfx::TextureHandle> textures;
    WorldPresentationResourceCatalog catalog;
    bgfx::TextureHandle color = BGFX_INVALID_HANDLE, readback = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle target = BGFX_INVALID_HANDLE;
    RenderSurfaceLease panel;
    std::vector<std::array<std::uint8_t, 4>> pixels;

    explicit Fixture(SimulationFloatCapability capability = full_float)
    {
        REQUIRE(platform.initialize(
            {.title = "Particles", .width = view_size, .height = view_size, .vsync = false}));
        assets.mount_directory("system", std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system");
#if defined(NOVELTEA_PARTICLE_FIXTURE_SHADERS)
        assets.mount_directory("system", NOVELTEA_PARTICLE_FIXTURE_SHADERS);
#endif
        const auto handles = platform.native_window_handles();
        const auto presentation = make_presentation_metrics(
            platform.surface(), {.reference = {.size = {view_size, view_size}}});
        REQUIRE(presentation);
        REQUIRE(renderer.initialize({.native_display = handles.display,
                                     .native_window = handles.window,
                                     .native_window_type = handles.type,
                                     .presentation = presentation.value(),
                                     .vsync = false,
                                     .assets = &assets}));
        renderer.set_simulation_capability_for_test(capability);
        color = bgfx::createTexture2D(view_size, view_size, false, 1, bgfx::TextureFormat::RGBA8,
                                      BGFX_TEXTURE_RT);
        readback = bgfx::createTexture2D(view_size, view_size, false, 1, bgfx::TextureFormat::RGBA8,
                                         BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
        target = bgfx::createFrameBuffer(1, &color, false);
        panel = renderer.allocate_stage_surface({0, 0, view_size, view_size}).value();
        add_materials();
        // Two texels wide. Collision and emission masks are open where red is high.
        add_texture("white", 0xffffffff, 0xffffffff);
        add_texture("black", 0xff000000, 0xff000000);
        add_texture("left-open", 0xffffffff, 0xff000000);
        add_texture("red-green", 0xff0000ff, 0xff00ff00);
        assets.set_supplemental_leases_on_owner(assets::StructuredAssetLeaseSet(records));
        renderer.set_shader_material_project(&*materials);
    }
    ~Fixture()
    {
        panel.reset();
        assets.clear_supplemental_leases_on_owner();
        for (const auto program : programs)
            bgfx::destroy(program);
        for (const auto texture : textures)
            bgfx::destroy(texture);
        bgfx::destroy(target);
        bgfx::destroy(color);
        bgfx::destroy(readback);
        renderer.shutdown();
    }

    void add_materials()
    {
        const std::string variant = renderer.active_shader_variant();
        std::string shaders, definitions;
        const auto add = [&](const std::string& name, std::string_view preset_id,
                             const std::string& vertex, const std::string& fragment) {
            const auto* preset = material_preset_contract(preset_id);
            REQUIRE(preset);
            const std::string role(preset->role);
            std::string samplers;
            for (const auto& slot : material_role_contract(role)->samplers)
                samplers += (samplers.empty() ? "\"" : ",\"") + std::string(slot.name) +
                            R"(":{"type":"texture2d","stage":)" + std::to_string(slot.stage) +
                            R"(,"binding":null})";
            // Runtime shader documents have no labels.
            static const std::regex label{R"re(,?"label":"[^"]*")re"};
            const auto uniforms =
                std::regex_replace(std::string(preset->default_parameters_json), label, "");
            const auto stage = [&](const std::string& path) {
                return R"({"compiled":{")" + variant + R"(":{"runtimePath":")" + path + R"("}}})";
            };
            const char* separator = shaders.empty() ? "" : ",";
            shaders += separator + ("\"" + name) + R"(":{"interface_contract":")" +
                       std::string(preset->contract_identity) + R"(","interface_fingerprint":")" +
                       std::string(preset->contract_fingerprint) + R"(","stages":{"vertex":)" +
                       stage(vertex) + R"(,"fragment":)" + stage(fragment) + R"(},"uniforms":)" +
                       uniforms + R"(,"samplers":{)" + samplers + R"(},"roles":[")" + role +
                       R"("],"role_bindings":{")" + role + R"(":{"vertex":")" + name +
                       R"(","fragment":")" + name + R"("}}})";
            definitions += separator + ("\"" + name) + R"(":{"role":")" + role + R"(","shader":")" +
                           name + R"(","uniforms":{},"textures":{}})";
        };
        const auto system = "system:/shaders/bgfx/" + variant + "/";
        const auto standard = [&](const char* name, const char* preset, const char* program) {
            add(name, preset, system + program + ".vs.bin", system + program + ".fs.bin");
        };
        standard("process", "particle-process-standard", "particle_process_standard");
        standard("draw", "particle-draw-standard", "particle_draw_standard");
#if defined(NOVELTEA_PARTICLE_FIXTURE_SHADERS)
        add("custom-process", "particle-process-standard",
            system + "particle_process_standard.vs.bin", "system:/particle_process.fs.bin");
        add("custom-draw", "particle-draw-standard", "system:/particle_draw.vs.bin",
            "system:/particle_draw.fs.bin");
#endif
        auto parsed = parse_shader_material_project_json(
            R"({"schema":"noveltea.shader-materials","shaders":{)" + shaders +
            R"(},"materials":{)" + definitions + "}}");
        for (const auto& diagnostic : parsed.diagnostics)
            UNSCOPED_INFO(diagnostic.message);
        REQUIRE(parsed.project);
        materials = std::move(parsed.project);

        const auto generation = assets.source_generation_on_owner();
        const bgfx_backend::BgfxShaderLoader loader(assets);
        for (const auto& material : materials->materials) {
            const auto resolution =
                resolve_material_shader_program(*materials, material.id, variant);
            REQUIRE(resolution.program);
            const auto program = bgfx::createProgram(
                loader.load_shader_binary_path(resolution.program->vertex.path),
                loader.load_shader_binary_path(resolution.program->fragment.path), true);
            REQUIRE(bgfx::isValid(program));
            programs.push_back(program);
            const assets::MaterialAssetRequest request{.id = material.id.value()};
            const auto key = assets::make_material_cache_key(request, generation);
            records.push_back(
                {{request, key},
                 pin(assets::MaterialAsset{.definition = &material, .id = material.id.value()},
                     key)});
            const assets::ShaderProgramAssetRequest program_request{.resolution =
                                                                        *resolution.program};
            const auto program_key =
                assets::make_shader_program_cache_key(program_request, generation);
            assets::ShaderProgramAsset asset;
            asset.handle = program.idx;
            records.push_back({{program_request, program_key}, pin(std::move(asset), program_key)});
        }
    }

    void add_texture(const char* name, std::uint32_t left, std::uint32_t right)
    {
        const std::array texels{left, right};
        textures.push_back(bgfx::createTexture2D(2, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                                 bgfx::copy(texels.data(), sizeof(texels))));
        const auto path = std::string("project:/") + name + ".png";
        for (const auto sampler :
             {MaterialTextureSampler::ClampLinear, MaterialTextureSampler::ClampNearest}) {
            // The sheet slot of the draw role decodes sRGB. These texels are 0 or 1 either way.
            for (const auto& request :
                 {assets::TextureAssetRequest{.path = path, .sampler = sampler},
                  assets::material_texture_request(ShaderRole::ParticleDraw, "s_texColor", path,
                                                   sampler, TextureColorSpace::Linear)}) {
                const auto key =
                    assets::make_texture_cache_key(request, assets.source_generation_on_owner());
                assets::TextureAsset asset;
                asset.handle = textures.back().idx;
                asset.path = path;
                asset.width = 2;
                asset.height = 1;
                asset.sampler = sampler;
                records.push_back({{request, key}, pin(std::move(asset), key)});
            }
        }
        catalog.images.push_back({.asset_id = id<AssetId>(name),
                                  .logical_path = path,
                                  .sampler = MaterialTextureSampler::ClampNearest,
                                  .width = 2,
                                  .height = 1});
    }

    std::array<std::uint8_t, 4> at(int x, int y) const
    {
        const auto line = bgfx::getCaps()->originBottomLeft ? view_size - 1 - y : y;
        return pixels[static_cast<std::size_t>(line * view_size + x)];
    }
    bool blank() const
    {
        return std::ranges::all_of(pixels, [](const auto& pixel) { return pixel[3] == 0; });
    }
};

// One published Stage with its own clock, driven the way the engine drives it.
struct Room {
    Fixture& fixture;
    AssetWorldPresentationResourceResolver resources;
    StagePresentationBackend backend;
    SpatialDefinitions definitions;
    StageOccurrences occurrences;
    StageId stage;
    RuntimeClockUpdate clock;
    std::uint64_t revision = 0;

    Room(Fixture& owner, Stage authored)
        : fixture(owner), resources(owner.assets),
          backend(
              resources,
              [&owner](Rect area) { return owner.renderer.allocate_stage_surface(area); },
              [&owner](Rect area) { return owner.renderer.allocate_stage_surface(area, true); },
              [&owner](const StageSurfaceSize& size, bool depth) {
                  return owner.renderer.allocate_stage_output_surface(size, depth);
              },
              [&owner](Rect area, const StageSurfaceSize* size) {
                  return owner.renderer.allocate_stage_group_surface(area, size);
              }),
          stage(authored.id)
    {
        resources.bind_catalog(owner.catalog);
        backend.set_simulation_admitter([this](RealizedStageFrame& candidate) {
            return stage_detail::admit_stage_simulations(candidate, fixture.renderer);
        });
        publish(std::move(authored));
    }

    void publish(Stage authored)
    {
        definitions.stages.insert_or_assign(stage, std::move(authored));
        const PresentationOwner owner =
            ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
        REQUIRE(
            occurrences.recompose(definitions, {{{owner, id<StageMountSlotId>("main")}, stage}}));
        const auto published = backend.reconcile(
            std::make_shared<const StageSnapshot>(occurrences.snapshot()),
            PresentationSnapshotRevision::from_number(++revision), {view_size, view_size});
        if (!published)
            for (const auto& diagnostic : published.error())
                UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        REQUIRE(published);
    }

    // The backend publishes its frame read-only. Tests edit draws and restart simulations in it.
    RealizedStageFrame& frame() { return const_cast<RealizedStageFrame&>(*backend.frame()); }

    StageOccurrenceId node(const char* name)
    {
        for (const auto& candidate : frame().snapshot->stages.front().nodes)
            if (candidate.key.address.terminal == StageNodePath{id<StageNodeId>(name)})
                return candidate.occurrence;
        FAIL("missing node");
        return StageOccurrenceId::from_number(1);
    }
    RealizedStageFrame::StageSimulationCell& cell(const char* name = "emitter")
    {
        return *frame().simulations.at(node(name)).cell;
    }

    // Presents one frame at `seconds`. A late failure rejects it after every draw was submitted.
    void present(double seconds, bool late_failure = false, bool step = true, bool realize = true)
    {
        auto& renderer = fixture.renderer;
        clock.gameplay_time = clock.unscaled_presentation_time =
            std::chrono::microseconds{std::llround(seconds * 1e6)};
        if (realize)
            backend.realize(clock);
        stage_detail::activate_stage_simulations(frame(), renderer);
        REQUIRE(stage_detail::prewarm_stage_simulations(frame(), renderer));
        renderer.begin_frame();
        bgfx::setViewFrameBuffer(bgfx_backend::ViewWorldTargetContent, fixture.target);
        bgfx::setViewClear(bgfx_backend::ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0);
        if (step)
            REQUIRE(stage_detail::step_stage_simulations(frame(), clock, renderer));
        draw(late_failure);
        renderer.end_frame();
    }

    void draw(bool late_failure = false)
    {
        auto plan = make_stage_draw_plan(frame().outputs, {view_size, view_size});
        plan.surfaces.push_back(
            {fixture.panel,
             {0, 0, view_size, view_size},
             LayoutSurfaceBatch{PresentationSnapshotRevision::from_number(1),
                                StageOccurrenceId::from_number(1), id<LayoutId>("panel")}});
        const auto drawn = fixture.renderer.draw_stage_surface_passes(
            plan.surfaces, [&](const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t) {
                using Result = Result<void, Diagnostics>;
                return late_failure ? Result::failure({{.code = "test.late_stage_failure"}})
                                    : Result::success();
            });
        if (!drawn)
            for (const auto& diagnostic : drawn.error())
                UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        REQUIRE(drawn);
        for (const auto& output : plan.outputs)
            fixture.renderer.draw_stage_canvas(output.world, output.viewport,
                                               WorldCompositionPass::Ordinary);
        for (const auto& overlay : plan.overlays)
            fixture.renderer.draw_stage_canvas(overlay.batch, {0, 0, view_size, view_size},
                                               WorldCompositionPass::Ordinary);
    }

    // Presents again without stepping and reads the picture back.
    void capture() { read_picture(true); }
    // The same for draws a test edited, which realizing would rebuild.
    void capture_current() { read_picture(false); }
    void read_picture(bool realize)
    {
        const auto seconds = std::chrono::duration<double>(clock.gameplay_time).count();
        present(seconds, false, false, realize);
        bgfx::TextureRegion to, from;
        to.init(fixture.readback, 0, 0, view_size, view_size);
        from.init(fixture.color, 0, 0, view_size, view_size);
        bgfx::blit(0, to, from);
        fixture.pixels.resize(view_size * view_size);
        wait(bgfx::read(to, fixture.pixels.data()));
    }

    Particles read(const char* name = "emitter")
    {
        const auto& sim = frame().simulations.at(node(name));
        const auto& lease = sim.cell->lease;
        REQUIRE(lease->storage.format);
        // Every attachment of a simulation that never stepped is the same 1x1 zero texture.
        if (fixture.renderer.simulation_texture(lease, 0).texture ==
            fixture.renderer.simulation_texture(lease, 1).texture)
            return Particles(sim.particles->emitter.max_particles);
        const bool full = *lease->storage.format == RenderSurfaceFormat::Rgba32f;
        const auto format = full ? bgfx::TextureFormat::RGBA32F : bgfx::TextureFormat::RGBA16F;
        const auto [width, height] = std::pair{sim.config.width, sim.config.height};
        std::array<std::vector<float>, 3> state;
        for (std::uint8_t i = 0; i < state.size(); ++i) {
            const auto staging = bgfx::createTexture2D(
                width, height, false, 1, format, BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
            bgfx::TextureRegion source, target;
            source.init({fixture.renderer.simulation_texture(lease, i).texture}, 0, 0, width,
                        height);
            target.init(staging, 0, 0, width, height);
            bgfx::blit(0, target, source);
            state[i].resize(std::size_t{width} * height * 4);
            std::vector<std::uint16_t> half(full ? 0 : state[i].size());
            wait(bgfx::read(target, full ? static_cast<void*>(state[i].data()) : half.data()));
            if (!full)
                std::ranges::transform(half, state[i].begin(), bx::halfToFloat);
            bgfx::destroy(staging);
        }
        const float unit = particle_age_unit(lease->storage, sim.config.fixed_fps);
        Particles result(sim.particles->emitter.max_particles);
        for (std::size_t i = 0; i < result.size(); ++i) {
            const auto texel = i * 4;
            const auto *a = &state[0][texel], *b = &state[1][texel], *c = &state[2][texel];
            result[i] = {{a[0], a[1], a[2]},
                         a[3] * unit,
                         {b[0], b[1], b[2]},
                         b[3],
                         {c[0], c[1], c[2], c[3]}};
        }
        return result;
    }

private:
    static void wait(std::uint32_t ready)
    {
        bool complete = false;
        for (int i = 0; i < 16 && !complete; ++i)
            complete = bgfx::frame() >= ready;
        REQUIRE(complete);
    }
};

StageNode emitter_node(ParticleEmitter particles, Vec3 position = {32, 32, 0},
                       const char* name = "emitter")
{
    StageNode node{.id = id<StageNodeId>(name)};
    node.transform.position = position;
    node.attachments.emplace_back(std::move(particles));
    return node;
}

Stage canvas_stage(std::vector<StageNode> nodes)
{
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{view_size, view_size}, 1, 100}});
    std::vector<StageNode> all{camera};
    std::ranges::move(nodes, std::back_inserter(all));
    return {id<StageId>("canvas"),
            StageSpace::Canvas2D,
            std::move(all),
            {{{{}, {camera.id}}, ViewportOutput{}}}};
}

Stage world_stage(std::vector<StageNode> nodes, std::optional<StageBloom> bloom)
{
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 4};
    camera.attachments.emplace_back(Camera{Perspective3D{}});
    std::vector<StageNode> all{camera};
    std::ranges::move(nodes, std::back_inserter(all));
    StageOutput output{{{}, {camera.id}}, ViewportOutput{}};
    output.color_pipeline = core::ColorPipeline::Hdr;
    output.bloom = bloom;
    return {id<StageId>("world"), StageSpace::World3D, std::move(all), {output}};
}

const Parameters solid{{"u_softness", 0.0}, {"u_opacityOverLife", MaterialCurveValue{{{0, 1}}}}};

} // namespace

TEST_CASE("Particle spawn windows, bursts and buffers commit together", "[gpu][particles]")
{
    Fixture fixture;
    auto particles = emitter(still() + Parameters{{"u_speed", std::array{5.0, 9.0}},
                                                  {"u_spread", 180.0},
                                                  {"u_lifetime", std::array{.2, .4}}},
                             solid);
    particles.max_particles = 10;
    particles.rate = 100; // Every third frame below wraps the ring.
    particles.burst_count = 3;
    particles.seed = 4'000'000'001u;
    Room reference(fixture, canvas_stage({emitter_node(particles)}));
    Room retried(fixture, canvas_stage({emitter_node(particles)}));

    constexpr double frame_seconds = 2.0 / 60;
    bool wrapped = false;
    for (int i = 0; i <= 8; ++i) {
        CAPTURE(i);
        const double time = i * frame_seconds;
        if (i == 5)
            for (auto* room : {&reference, &retried})
                REQUIRE(stage_detail::request_particle_burst(room->frame(), room->node("emitter")));
        const auto before = retried.cell().spawn;
        reference.present(time);
        for (int attempt = 0; attempt < (i >= 3 ? 2 : 0); ++attempt) {
            retried.present(time, true);
            CHECK(retried.cell().spawn == before);
        }
        retried.present(time);
        wrapped |= retried.cell().spawn.cursor < before.cursor;
        CHECK(retried.cell().spawn == reference.cell().spawn);
        CHECK(retried.read() == reference.read());
    }
    CHECK(wrapped);
    CHECK(reference.cell().spawn.pending_bursts == 0);
    CHECK(alive(reference.read()) > 0);

    // A burst that arrives while a frame is in flight waits for the next one.
    auto& cell = reference.cell();
    const auto settled = cell.spawn;
    auto& renderer = fixture.renderer;
    reference.clock.gameplay_time += std::chrono::microseconds{16'700};
    stage_detail::activate_stage_simulations(reference.frame(), renderer);
    renderer.begin_frame();
    REQUIRE(stage_detail::step_stage_simulations(reference.frame(), reference.clock, renderer));
    REQUIRE(stage_detail::request_particle_burst(reference.frame(), reference.node("emitter")));
    reference.draw();
    renderer.end_frame();
    CHECK(cell.spawn.tick > settled.tick);
    CHECK(cell.spawn.pending_bursts == 3);
}

TEST_CASE("A late Stage failure retries every simulation of the Stage as one", "[gpu][particles]")
{
    Fixture fixture;
    const auto moving = still() + Parameters{{"u_speed", std::array{5.0, 9.0}},
                                             {"u_spread", 180.0},
                                             {"u_lifetime", std::array{.2, .4}}};
    // Each one steps at its own rate, and only one of them starts prewarmed.
    auto slow = emitter(moving, solid), fast = slow, pushed = slow;
    slow.fixed_fps = 24;
    slow.rate = 40;
    fast.rate = 100;
    fast.seed = 7;
    fast.prewarm_steps = 5;
    pushed.one_shot = true;
    pushed.burst_count = 6;
    pushed.fixed_fps = 30;
    pushed.pointer_brush =
        PointerBrush{.interaction_bounds = Rect{-10, -10, 20, 20}, .radius = .5f, .strength = 1};
    const auto stage = [&] {
        return canvas_stage({emitter_node(slow, {16, 32, 0}, "slow"),
                             emitter_node(fast, {32, 32, 0}, "fast"),
                             emitter_node(pushed, {48, 32, 0}, "pushed")});
    };
    Room reference(fixture, stage()), retried(fixture, stage());
    constexpr std::array names{"slow", "fast", "pushed"};

    std::array<std::uint64_t, names.size()> stepped{};
    for (int i = 0; i <= 8; ++i) {
        CAPTURE(i);
        const double time = i * 2.0 / 60;
        if (i == 4)
            for (auto* room : {&reference, &retried}) {
                room->cell("pushed").impulses.push({.5f, .5f, .5f, 1.5f}, {0, -1, 0, 0});
                REQUIRE(stage_detail::request_particle_burst(room->frame(), room->node("slow")));
            }
        reference.present(time);
        if (i >= 3)
            for (int attempt = 0; attempt < 2; ++attempt) {
                retried.present(time, true);
                if (i == 4) {
                    CHECK(retried.cell("pushed").impulses.count == 1);
                    CHECK(retried.cell("slow").spawn.pending_bursts == slow.max_particles);
                }
            }
        retried.present(time);
        for (std::size_t n = 0; n < names.size(); ++n) {
            CAPTURE(names[n]);
            const auto &expected = reference.cell(names[n]), &actual = retried.cell(names[n]);
            CHECK(actual.step_index == expected.step_index);
            CHECK(actual.accumulator_steps == expected.accumulator_steps);
            CHECK(actual.sampled_at == expected.sampled_at);
            CHECK(actual.impulses.count == expected.impulses.count);
            CHECK(actual.spawn == expected.spawn);
            if (expected.step_index > 0) // Nothing is published before the first step.
                CHECK(retried.read(names[n]) == reference.read(names[n]));
            stepped[n] = expected.step_index;
        }
        reference.capture();
        const auto picture = fixture.pixels;
        retried.capture();
        CHECK(fixture.pixels == picture);
        CHECK_FALSE(fixture.blank());
    }
    // The occurrences really ran at different rates.
    CHECK(stepped[0] < stepped[2]);
    CHECK(stepped[2] < stepped[1]);
}

TEST_CASE("Particle emission follows emitting, oneShot, bursts and pause", "[gpu][particles]")
{
    Fixture fixture;
    const auto make = [](bool emitting, bool one_shot, std::uint16_t prewarm = 0) {
        auto particles = emitter(still(), solid);
        particles.emitting = emitting;
        particles.one_shot = one_shot;
        particles.burst_count = 5;
        particles.prewarm_steps = prewarm;
        return particles;
    };
    Room room(fixture, canvas_stage({emitter_node(make(true, true), {}, "shot"),
                                     emitter_node(make(true, true, 3), {}, "warm-shot"),
                                     emitter_node(make(false, true), {}, "idle-shot"),
                                     emitter_node(make(false, false), {}, "idle"),
                                     emitter_node(make(true, false), {}, "stream")}));
    const auto counts = [&] {
        std::array<std::size_t, 5> result{};
        std::size_t i = 0;
        for (const char* name : {"shot", "warm-shot", "idle-shot", "idle", "stream"})
            result[i++] = alive(room.read(name));
        return result;
    };
    const auto burst = [&](const char* name) {
        REQUIRE(stage_detail::request_particle_burst(room.frame(), room.node(name)));
    };
    room.present(0);
    CHECK(counts() == std::array<std::size_t, 5>{0, 5, 0, 0, 0});
    room.present(2.1 / 60);
    room.present(4.1 / 60);
    CHECK(counts() == std::array<std::size_t, 5>{5, 5, 0, 0, 4});

    burst("shot");
    burst("idle-shot");
    burst("idle");
    room.clock.gameplay_paused = true;
    room.present(4.1 / 60);
    CHECK(counts() == std::array<std::size_t, 5>{5, 5, 0, 0, 4});
    room.clock.gameplay_paused = false;
    room.present(6.1 / 60);
    room.present(8.1 / 60);
    CHECK(counts() == std::array<std::size_t, 5>{10, 5, 5, 5, 8});

    // A restore starts over: enabled one-shots fire again, and nothing else is remembered.
    stage_detail::mark_simulations_reset(room.frame());
    room.present(10.1 / 60);
    room.present(12.1 / 60);
    CHECK(counts() == std::array<std::size_t, 5>{5, 5, 0, 0, 2});

    CHECK_FALSE(stage_detail::request_particle_burst(room.frame(), room.node("camera")));
}

#if defined(NOVELTEA_PARTICLE_FIXTURE_SHADERS)
TEST_CASE("Custom particle shaders see seconds in both float formats", "[gpu][particles]")
{
    struct Sample {
        Particles state;
        std::array<std::uint8_t, 4> pixel;
    };
    std::array<std::vector<Sample>, 2> runs;
    for (std::size_t run = 0; run < runs.size(); ++run) {
        Fixture fixture(run ? half_float : full_float);
        ParticleEmitter particles{
            .process_material =
                application("custom-process", {{"u_lifetime", std::array{.5, .75}},
                                               {"u_direction", std::array{1.0, 0.0, 0.0}},
                                               {"u_speed", std::array{8.0, 0.0}}}),
            .draw_material = application("custom-draw", {{"u_size", std::array{16.0, 16.0}}}),
            .max_particles = 1,
            .one_shot = true,
            .fixed_fps = 50};
        Room room(fixture, canvas_stage({emitter_node(particles)}));
        room.present(0);
        // Steps 1 (spawn), 11, 21, 31, 38 and 39.
        for (const int step : {1, 11, 21, 31, 38, 39}) {
            for (int next = static_cast<int>(room.cell().step_index) + 1; next <= step; ++next)
                room.present((next + .25) / 50);
            REQUIRE(room.cell().step_index == static_cast<std::uint64_t>(step));
            const auto state = room.read();
            room.capture();
            runs[run].push_back({state, fixture.at(32 + (step - 1) * 8 / 50, 32)});
            const float age = (step - 1) / 50.f;
            CAPTURE(run, step);
            CHECK(state[0].alive() == (age < .75f - 1e-4f));
            if (!state[0].alive())
                continue;
            CHECK(state[0].age == Approx(age).margin(2e-3));
            CHECK(state[0].extra[3] == Approx(age).margin(2e-3));
            CHECK(state[0].lifetime == Approx(age < .25f ? .5f : .75f));
            CHECK(state[0].position.x == Approx(8 * age).margin(.05));
            const auto light = [](std::uint8_t value) {
                return std::pow((value / 255.0 + .055) / 1.055, 2.4);
            };
            const auto pixel = runs[run].back().pixel;
            if (age > .1f)
                CHECK(light(pixel[0]) == Approx(age).margin(.02));
            CHECK(light(pixel[1]) == Approx(state[0].lifetime).margin(.02));
        }
        CHECK(fixture.blank()); // The last step killed the particle.
    }
    for (std::size_t i = 0; i < runs[0].size(); ++i) {
        CAPTURE(i);
        CHECK(runs[0][i].state[0].alive() == runs[1][i].state[0].alive());
        for (std::size_t channel = 0; channel < 4; ++channel)
            CHECK(std::abs(int{runs[0][i].pixel[channel]} - int{runs[1][i].pixel[channel]}) <= 3);
    }
}

TEST_CASE("Half-float particles keep their lifetime at every step rate", "[gpu][particles]")
{
    Fixture fixture(half_float);
    constexpr int first_rate = 15, last_rate = 60, batch = 8;
    constexpr double lifetime = 16;
    for (int first = first_rate; first <= last_rate; first += batch) {
        std::vector<StageNode> nodes;
        std::vector<std::string> names;
        for (int fps = first; fps < first + batch && fps <= last_rate; ++fps) {
            names.push_back("fps-" + std::to_string(fps));
            // The slowest speed that moves a half float at 512, whose neighbors are 0.5 apart.
            const double speed = .26 * fps;
            ParticleEmitter particles{
                .process_material =
                    application("custom-process", {{"u_lifetime", std::array{lifetime, 0.0}},
                                                   {"u_direction", std::array{1.0, 0.0, 0.0}},
                                                   {"u_speed", std::array{speed, 0.0}}}),
                .draw_material = application("custom-draw", {}),
                .max_particles = 1,
                .one_shot = true,
                .local_space = false,
                .fixed_fps = static_cast<std::uint16_t>(fps),
                .max_substeps = 8};
            nodes.push_back(emitter_node(particles, {600, 0, 0}, names.back().c_str()));
        }
        Room room(fixture, canvas_stage(std::move(nodes)));
        // Just short of the largest step count one frame accepts, so nothing is dropped.
        constexpr double frame_seconds = 7.0 / last_rate;
        double time = 0;
        const auto advance = [&](double until) {
            for (; time < until - 1e-9; time = std::min(until, time + frame_seconds))
                room.present(time);
            room.present(time = until);
        };
        room.present(0);
        advance(8);
        for (std::size_t i = 0; i < names.size(); ++i) {
            CAPTURE(names[i]);
            const auto particle = room.read(names[i].c_str())[0];
            const auto ticks = room.cell(names[i].c_str()).step_index;
            CHECK(particle.age * (first + static_cast<int>(i)) == Approx(ticks - 1).margin(.01));
            CHECK(particle.position.x > 600 + 8 * .26 * (first + static_cast<int>(i)) * .5);
        }
        // One step of the slowest rate is 0.067 seconds, and the spawn took the first step.
        advance(lifetime - .01);
        for (const auto& name : names) {
            CAPTURE(name);
            CHECK(room.read(name.c_str())[0].alive());
        }
        advance(lifetime + .15);
        for (const auto& name : names) {
            CAPTURE(name);
            CHECK_FALSE(room.read(name.c_str())[0].alive());
        }
    }
}
#endif

TEST_CASE("Canvas particles honor emission masks, collision masks, sheets and LUTs",
          "[gpu][particles]")
{
    Fixture fixture;
    const auto run = [&](Room& room, int steps) {
        for (int i = 0; i <= steps; ++i)
            room.present((i + .25) / 60);
    };

    SECTION("a sparse emission mask places particles, and an empty one leaves every slot dead")
    {
        const auto process = still() + Parameters{{"u_emissionShape", std::int64_t{5}},
                                                  {"u_emissionSize", std::array{40.0, 40.0, 0.0}}};
        for (const char* mask : {"left-open", "black"}) {
            CAPTURE(mask);
            auto particles = emitter(process, solid + Parameters{{"u_size", std::array{4.0, 4.0}}},
                                     {{"s_emissionMask", mask}});
            particles.max_particles = 64;
            particles.one_shot = true;
            Room room(fixture, canvas_stage({emitter_node(particles)}));
            run(room, 2);
            const auto state = room.read();
            room.capture();
            if (std::string_view(mask) == "black") {
                CHECK(alive(state) == 0);
                CHECK(fixture.blank());
                continue;
            }
            CHECK(alive(state) >= 60);
            for (const auto& particle : state)
                if (particle.alive())
                    CHECK(particle.position.x < 0);
            CHECK_FALSE(fixture.blank());
            for (int y = 0; y < view_size; ++y)
                CHECK(fixture.at(40, y)[3] == 0);
        }
    }

    SECTION("a collision mask bounces or kills")
    {
        // Open for x below 0, solid to the right of it.
        const auto process =
            still() + Parameters{{"u_emissionShape", std::int64_t{0}},
                                 {"u_acceleration", std::array{0.0, 0.0, 0.0}},
                                 {"u_direction", std::array{1.0, 0.0, 0.0}},
                                 {"u_speed", std::array{120.0, 120.0}},
                                 {"u_restitution", 1.0},
                                 {"u_collisionRect", std::array{-10.0, -10.0, 30.0, 20.0}}};
        for (const std::int64_t mode : {0, 1, 2}) {
            CAPTURE(mode);
            auto particles = emitter(process + Parameters{{"u_collisionMode", mode}}, solid,
                                     {{"s_collisionMask", "left-open"}});
            particles.max_particles = 1;
            particles.one_shot = true;
            Room room(fixture, canvas_stage({emitter_node(particles)}));
            run(room, 9);
            const auto particle = room.read()[0];
            CHECK(particle.alive() == (mode != 2));
            if (mode == 0)
                CHECK(particle.position.x == Approx(16));
            if (mode == 1) {
                CHECK(particle.velocity.x == Approx(-120).epsilon(.01));
                CHECK(particle.position.x < 5);
            }
        }
    }

    SECTION("sheets, gradients and curves follow the age of a particle")
    {
        auto particles = emitter(
            still() + Parameters{{"u_lifetime", std::array{1.0, 1.0}}},
            {{"u_softness", 0.0},
             {"u_size", std::array{32.0, 32.0}},
             {"u_flipbookGrid", std::array{2.0, 1.0}},
             {"u_colorOverLife", MaterialGradientValue{{{0, {1, 1, 1, 1}}, {.5, {1, 0, 0, 1}}}}},
             {"u_opacityOverLife", MaterialCurveValue{{{0, 1}, {.5, 1}, {1, 0}}}}},
            {}, {{"s_texColor", "red-green"}});
        particles.max_particles = 1;
        particles.one_shot = true;
        Room room(fixture, canvas_stage({emitter_node(particles)}));
        run(room, 2);
        room.capture();
        auto pixel = fixture.at(26, 32); // First cell, white to red.
        CHECK(pixel[0] > 250);
        CHECK(pixel[1] < 5);
        CHECK(pixel[3] > 250);
        CHECK(fixture.at(10, 32)[3] == 0);
        for (int i = 3; i <= 46; ++i)
            room.present((i + .25) / 60);
        room.capture();
        pixel = fixture.at(26, 32); // The second cell is green, which the gradient removed.
        CHECK(pixel[1] < 5);
        CHECK(int{pixel[3]} == Approx(128).margin(8));
    }
}

TEST_CASE("Canvas emitters apply opacity, Visual Masks, blending and simulation space",
          "[gpu][particles]")
{
    Fixture fixture;
    const auto sized = [](double size) {
        return solid + Parameters{{"u_size", std::array{size, size}}};
    };
    const auto once = [](ParticleEmitter particles) {
        particles.max_particles = 1;
        particles.one_shot = true;
        return particles;
    };
    const auto settle = [](Room& room) {
        for (int i = 0; i < 4; ++i)
            room.present(i / 60.0 + .001);
    };

    SECTION("opacity and a node-wide mask")
    {
        auto node = emitter_node(once(emitter(still(), sized(32))));
        Room faded(fixture, canvas_stage({node}));
        settle(faded);
        faded.present(.1);
        for (const bool batch : {true, false}) {
            // A presentation opacity, such as a motion's, and the opacity of the whole draw.
            auto draws = faded.frame().outputs.front().batch.commands();
            REQUIRE(draws.size() == 1);
            draws[0].particles->opacity = batch ? 1.f : .5f;
            draws[0].color.a = batch ? .5f : 1.f;
            QuadBatch replaced;
            replaced.draw(draws[0]);
            faded.frame().outputs.front().batch = replaced;
            faded.capture_current();
            CHECK(int{fixture.at(32, 32)[3]} == Approx(128).margin(2));
        }

        Compositing compositing;
        compositing.mask = VisualMask{.source = id<AssetId>("left-open"),
                                      .channel = stage_node_registry::VisualMaskChannel::r};
        node.attachments.emplace_back(compositing);
        Room masked(fixture, canvas_stage({node}));
        settle(masked);
        masked.capture();
        CHECK(fixture.at(20, 32)[3] > 250);
        CHECK(fixture.at(44, 32)[3] < 5);
    }

    SECTION("direct Canvas packets show the steps of their own frame")
    {
        Room room(fixture, canvas_stage({emitter_node(once(emitter(still(), sized(32))))}));
        auto& renderer = fixture.renderer;
        room.present(0);
        room.clock.gameplay_time = std::chrono::microseconds{20'000};
        room.backend.realize(room.clock);
        renderer.begin_frame();
        bgfx::setViewFrameBuffer(bgfx_backend::ViewWorldTargetContent, fixture.target);
        bgfx::setViewClear(bgfx_backend::ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0);
        const QuadBatch* batches[]{&room.frame().outputs.front().batch};
        REQUIRE(renderer.admit_direct_canvas(batches, 0));
        const auto packets = renderer.prepare_direct_canvas(batches);
        REQUIRE(packets);
        REQUIRE(stage_detail::step_stage_simulations(room.frame(), room.clock, renderer));
        REQUIRE(renderer.draw_stage_surface_passes({}));
        renderer.draw_direct_canvas(*packets.value().front(), {0, 0, view_size, view_size},
                                    WorldCompositionPass::Ordinary);
        renderer.end_frame();
        bgfx::TextureRegion to, from;
        to.init(fixture.readback, 0, 0, view_size, view_size);
        from.init(fixture.color, 0, 0, view_size, view_size);
        bgfx::blit(0, to, from);
        fixture.pixels.resize(view_size * view_size);
        const auto ready = bgfx::read(to, fixture.pixels.data());
        for (int i = 0; i < 16 && bgfx::frame() < ready; ++i) {}
        CHECK(fixture.at(32, 32)[3] > 250);
    }

    SECTION("local particles follow their Node and world particles stay behind")
    {
        for (const bool local : {true, false}) {
            CAPTURE(local);
            auto particles = once(emitter(still(), sized(8)));
            particles.local_space = local;
            Room room(fixture, canvas_stage({emitter_node(particles, {16, 32, 0})}));
            settle(room);
            const auto position = room.read()[0].position;
            CHECK(position.x == Approx(local ? 0 : 16));
            room.publish(canvas_stage({emitter_node(particles, {48, 32, 0})}));
            room.capture();
            CHECK((fixture.at(16, 32)[3] > 250) == !local);
            CHECK((fixture.at(48, 32)[3] > 250) == local);
        }
    }
}

TEST_CASE("Spatial Impulses push particles in the space of their emitter", "[gpu][particles]")
{
    Fixture fixture;
    for (const bool world : {false, true})
        for (const bool local : {true, false}) {
            CAPTURE(world, local);
            auto particles = emitter(still(), solid);
            particles.max_particles = 1;
            particles.one_shot = true;
            particles.local_space = local;
            particles.pointer_brush = PointerBrush{
                .interaction_bounds = Rect{-10, -10, 20, 20}, .radius = .5f, .strength = 1};
            const Vec3 place{4, 6, 0};
            Room room(fixture, world ? world_stage({emitter_node(particles, place)}, std::nullopt)
                                     : canvas_stage({emitter_node(particles, place)}));
            room.present(0);
            room.present(1.1 / 60);
            // The center of the bounds, pushed toward the top of the picture.
            room.cell().impulses.push({.5f, .5f, .5f, 1.5f}, {0, -1, 0, 0});
            room.present(2.2 / 60);
            const auto velocity = room.read()[0].velocity;
            CHECK(velocity.x == Approx(0).margin(1e-4));
            CHECK(velocity.y == Approx(world ? 30 : -30));
            CHECK(room.cell().impulses.count == 0);
        }
}

TEST_CASE("Stretched sparks bloom in a World Stage", "[gpu][particles][hdr]")
{
    Fixture fixture;
    REQUIRE(fixture.renderer.hdr_capability().supported);
    auto particles = emitter(still() + Parameters{{"u_planar", false},
                                                  {"u_direction", std::array{1.0, 0.0, 0.0}},
                                                  {"u_speed", std::array{.5, .5}}},
                             solid + Parameters{{"u_orientation", std::int64_t{1}},
                                                {"u_size", std::array{.25, .25}},
                                                {"u_stretch", 4.0},
                                                {"u_emission", 16.0}});
    particles.max_particles = 1;
    particles.one_shot = true;
    std::array<int, 2> halo{};
    for (const bool bloom : {false, true}) {
        Room room(fixture,
                  world_stage({emitter_node(particles, {})},
                              bloom ? std::optional{StageBloom{.threshold = 1, .intensity = 2}}
                                    : std::nullopt));
        for (int i = 0; i < 4; ++i)
            room.present(i / 60.0 + .001);
        room.capture();
        CHECK(fixture.at(32, 32)[0] > 200);
        // About 14 pixels per unit: 2.25 long along the travel, 0.25 across.
        CHECK(fixture.at(43, 32)[0] > 200);
        if (!bloom)
            CHECK(fixture.at(32, 43)[0] < 5);
        halo[bloom] = fixture.at(32, 37)[0];
    }
    CHECK(halo[1] > halo[0] + 10);
}

TEST_CASE("Particle prewarm matches the same number of live steps", "[gpu][particles]")
{
    Fixture fixture;
    auto particles = emitter(still() + Parameters{{"u_speed", std::array{5.0, 9.0}},
                                                  {"u_spread", 180.0},
                                                  {"u_turbulence", 20.0},
                                                  {"u_lifetime", std::array{.5, 1.0}}},
                             solid);
    particles.max_particles = 50;
    particles.seed = 11;
    constexpr int steps = 100;
    Room live(fixture, canvas_stage({emitter_node(particles)}));
    for (int i = 0; i <= steps; ++i)
        live.present(i * 1.001 / 60);
    REQUIRE(live.cell().step_index == steps);
    particles.prewarm_steps = steps;
    Room first(fixture, canvas_stage({emitter_node(particles)}));
    Room second(fixture, canvas_stage({emitter_node(particles)}));
    first.present(0);
    second.present(0);
    CHECK(alive(first.read()) > 20);
    CHECK(first.read() == second.read());
    CHECK(first.read() == live.read());
    CHECK(first.cell().spawn == live.cell().spawn);
}

TEST_CASE("An outgoing Room keeps drawing its frozen particles", "[gpu][particles]")
{
    Fixture fixture;
    auto particles = emitter(still(), solid + Parameters{{"u_size", std::array{16.0, 16.0}}});
    particles.max_particles = 4;
    Room source(fixture, canvas_stage({emitter_node(particles, {16, 32, 0})}));
    Room target(fixture, canvas_stage({emitter_node(particles, {48, 32, 0})}));
    for (int i = 0; i < 4; ++i)
        source.present(i / 60.0 + .001);
    const auto frozen = source.read();
    REQUIRE(alive(frozen) > 0);
    for (int i = 0; i < 4; ++i)
        target.present(i / 60.0 + .001);
    CHECK(source.read() == frozen);
    source.present(1, false, false);
    source.capture();
    CHECK(fixture.at(16, 32)[3] > 250);
    CHECK(source.read() == frozen);
}

TEST_CASE("Devices without float targets draw a Stage without its particles", "[gpu][particles]")
{
    Fixture fixture(no_float);
    auto particles = emitter(still(), solid + Parameters{{"u_size", std::array{16.0, 16.0}}});
    particles.prewarm_steps = 4;
    Room canvas(fixture, canvas_stage({emitter_node(particles)}));
    Room world(fixture, world_stage({emitter_node(particles, {})}, std::nullopt));
    for (auto* room : {&canvas, &world}) {
        for (int i = 0; i < 4; ++i)
            room->present(i / 60.0 + .001);
        room->capture();
        CHECK(fixture.blank());
    }
}

TEST_CASE("Particle emitting transitions rearm oneShot strictly, exact bursts never rearm, and "
          "rate/speed scales apply",
          "[gpu][particles]")
{
    Fixture fixture;
    auto shot = emitter(still(), solid);
    shot.emitting = false;
    shot.one_shot = true;
    shot.burst_count = 6;
    shot.prewarm_steps = 3;
    shot.max_particles = 16;

    auto stream = emitter(still(), solid);
    stream.emitting = true;
    stream.one_shot = false;
    stream.rate = 60;
    stream.max_particles = 32;

    Room room(fixture,
              canvas_stage({emitter_node(shot, {}, "shot"), emitter_node(stream, {}, "stream")}));
    const auto shot_id = room.node("shot");
    const auto stream_id = room.node("stream");

    // Disabled oneShot skips prewarm and stays idle across restore.
    room.present(0);
    CHECK(alive(room.read("shot")) == 0);
    stage_detail::mark_simulations_reset(room.frame());
    room.present(1.1 / 60);
    CHECK(alive(room.read("shot")) == 0);

    // Exact requested burst count works while emitting = false and rejects invalid counts.
    CHECK_FALSE(stage_detail::request_particle_burst(room.frame(), shot_id, 0));
    CHECK_FALSE(stage_detail::request_particle_burst(room.frame(), shot_id, 17));
    REQUIRE(stage_detail::request_particle_burst(room.frame(), shot_id, 3));
    room.present(2.1 / 60);
    room.present(3.1 / 60);
    CHECK(alive(room.read("shot")) == 3);

    // Transition emitting: false -> true rearms oneShot strictly once.
    auto set_emitter_emitting = [&](StageOccurrenceId node_id, bool emitting) {
        auto* snapshot = const_cast<StageSnapshot*>(room.frame().snapshot.get());
        for (auto& stage : snapshot->stages)
            for (auto& node : stage.nodes)
                if (node.occurrence == node_id)
                    for (auto& attachment : node.attachments)
                        if (auto* pe = std::get_if<ParticleEmitter>(&attachment))
                            pe->emitting = emitting;
        stage_detail::refresh_stage_simulation_time_scales(room.frame());
    };
    auto set_stream_scales = [&](double rate_scale, double speed_scale) {
        auto* snapshot = const_cast<StageSnapshot*>(room.frame().snapshot.get());
        for (auto& stage : snapshot->stages)
            for (auto& node : stage.nodes)
                if (node.occurrence == stream_id) {
                    node.desired_parameters["particleEmitter.rateScale"] = rate_scale;
                    node.desired_parameters["particleEmitter.speedScale"] = speed_scale;
                }
        stage_detail::refresh_stage_simulation_time_scales(room.frame());
    };

    set_emitter_emitting(shot_id, true);
    room.present(4.1 / 60);
    room.present(5.1 / 60);
    CHECK(alive(room.read("shot")) == 9);

    // Unchanged refresh (true -> true) and explicit bursts never rearm burstCount.
    set_emitter_emitting(shot_id, true);
    room.present(6.1 / 60);
    CHECK(alive(room.read("shot")) == 9);
    REQUIRE(stage_detail::request_particle_burst(room.frame(), shot_id, 2));
    room.present(7.1 / 60);
    room.present(8.1 / 60);
    CHECK(alive(room.read("shot")) == 11);

    // rateScale = 0 stops continuous spawning while speedScale = 0 freezes particle age.
    const auto before_freeze = alive(room.read("stream"));
    REQUIRE(before_freeze > 0);
    const auto age_before = room.read("stream")[0].age;
    set_stream_scales(0.0, 0.0);
    room.present(9.1 / 60);
    room.present(10.1 / 60);
    CHECK(alive(room.read("stream")) == before_freeze);
    CHECK(room.read("stream")[0].age == age_before);

    // rateScale = 2 doubles spawn rate; speedScale = 2 advances age twice as fast per step.
    set_stream_scales(2.0, 2.0);
    room.present(11.1 / 60);
    CHECK(alive(room.read("stream")) == before_freeze + 2);
    CHECK(room.read("stream")[0].age > age_before + (1.5f / 60.0f));
}
