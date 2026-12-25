#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/platform.hpp"
#include "noveltea/renderer.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "render/bgfx/bgfx_world_mesh.hpp"

#include <bgfx/bgfx.h>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <vector>

namespace {
using namespace noveltea;
using namespace noveltea::core;
constexpr std::uint16_t size = 128;
constexpr Rect viewport{0, 0, size, size};
constexpr Rect right_viewport{size / 2, 0, size / 2, size};
constexpr Rect right_surface{0, 0, size / 2, size};

struct Fixture {
    Platform platform;
    assets::AssetManager assets;
    Renderer renderer;
    bgfx::TextureHandle color = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle readback = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle framebuffer = BGFX_INVALID_HANDLE;

    ~Fixture()
    {
        if (bgfx::isValid(framebuffer))
            bgfx::destroy(framebuffer);
        if (bgfx::isValid(color))
            bgfx::destroy(color);
        if (bgfx::isValid(readback))
            bgfx::destroy(readback);
        renderer.shutdown();
    }

    void initialize()
    {
        REQUIRE(platform.initialize({.title = "Editor World outline readback",
                                     .width = size,
                                     .height = size,
                                     .vsync = false}));
        assets.mount_directory("system", std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system");
        assets.mount_directory("system", NOVELTEA_TEST_EDITOR_ASSET_ROOT);
        const auto handles = platform.native_window_handles();
        const auto presentation =
            make_presentation_metrics(platform.surface(), {.reference = {.size = {size, size}}});
        REQUIRE(presentation);
        REQUIRE(renderer.initialize({.native_display = handles.display,
                                     .native_window = handles.window,
                                     .native_window_type = handles.type,
                                     .presentation = presentation.value(),
                                     .vsync = false,
                                     .assets = &assets}));
        color = bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8,
                                      BGFX_TEXTURE_RT);
        readback = bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8,
                                         BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
        REQUIRE(bgfx::isValid(color));
        REQUIRE(bgfx::isValid(readback));
        framebuffer = bgfx::createFrameBuffer(1, &color, false);
        REQUIRE(bgfx::isValid(framebuffer));
    }

    using Pixel = std::array<std::uint8_t, 4>;
    static unsigned changed_region(const std::vector<Pixel>& before,
                                   const std::vector<Pixel>& after, unsigned x0, unsigned x1,
                                   unsigned y0, unsigned y1)
    {
        unsigned changed = 0;
        for (unsigned y = y0; y < y1; ++y)
            for (unsigned x = x0; x < x1; ++x) {
                const auto i = y * size + x;
                for (unsigned c = 0; c < 3; ++c)
                    if (std::abs(int(before[i][c]) - after[i][c]) > 12) {
                        ++changed;
                        break;
                    }
            }
        return changed;
    }

    std::vector<Pixel> draw(const StageSurfacePass& pass,
                            std::vector<EditorWorldOutlineTarget> targets, bool expect_outline,
                            bool exhaust_pool = false, QuadBatch fallback = {},
                            bool assert_no_allocations = false,
                            std::optional<CameraMatrices> grid_camera = std::nullopt,
                            const StageSurfacePass* right_output = nullptr,
                            WorldSelectionStyle style = {},
                            std::vector<EditorWorldBoundsEdge> bounds = {},
                            std::vector<EditorWorldBoundsEdge> light_markers = {})
    {
        const auto allocations_before = renderer.spatial_render_counters();
        renderer.begin_frame();
        bgfx::setViewFrameBuffer(bgfx_backend::ViewWorldTargetContent, framebuffer);
        bgfx::setViewClear(bgfx_backend::ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x20242cff);
        std::vector<RenderSurfaceLease> occupied;
        if (exhaust_pool)
            while (auto lease = renderer.allocate_stage_surface({0, 0, 1, 1}))
                occupied.push_back(std::move(lease).value());
        if (!targets.empty() || grid_camera || !bounds.empty() || !light_markers.empty())
            renderer.set_editor_world_overlays(
                {{pass.target->surface, std::move(targets), grid_camera, std::move(fallback), style,
                  std::move(bounds), std::move(light_markers)}});
        if (right_output) {
            const std::array passes{pass, *right_output};
            REQUIRE(renderer.draw_stage_surface_passes(passes, {}));
        } else
            REQUIRE(renderer.draw_stage_surface_passes(std::span{&pass, 1}, {}));
        QuadBatch composite;
        composite.draw({.rect = viewport, .surface_source = pass.target->surface});
        renderer.draw_editor_world_grid(pass.target->surface, viewport,
                                        WorldCompositionPass::Ordinary);
        renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        renderer.draw_editor_world_outline(pass.target->surface, viewport,
                                           WorldCompositionPass::Ordinary);
        if (right_output) {
            QuadBatch later;
            later.draw({.rect = right_viewport, .surface_source = right_output->target->surface});
            renderer.draw_stage_canvas(later, right_viewport, WorldCompositionPass::Ordinary);
        }
        CHECK(renderer.editor_world_outlined_outputs().empty() == !expect_outline);
        if (assert_no_allocations) {
            CHECK(renderer.spatial_render_counters().color_target_allocations ==
                  allocations_before.color_target_allocations);
            CHECK(renderer.spatial_render_counters().depth_target_allocations ==
                  allocations_before.depth_target_allocations);
        }
        renderer.end_frame();
        bgfx::TextureRegion source, destination;
        source.init(color, 0, 0, size, size);
        destination.init(readback, 0, 0, size, size);
        bgfx::blit(0, destination, source);
        std::vector<Pixel> pixels(size * size);
        const auto ready = bgfx::read(destination, pixels.data());
        for (unsigned frame = 0; frame < 16; ++frame)
            if (bgfx::frame() >= ready)
                return pixels;
        FAIL("Editor outline readback did not complete");
        return {};
    }
};
} // namespace

TEST_CASE("Editor selection outline replays the same morphed and skinned Model triangles",
          "[gpu][editor-viewport][model]")
{
    Fixture fixture;
    fixture.initialize();
    const auto target = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(target);
    const auto camera = camera_matrices(Orthographic3D{4, .1f, 20}, identity_matrix, viewport);
    REQUIRE(camera);
    const auto selected = StageOccurrenceId::from_number(1);
    auto primitive = std::make_shared<PreparedModelPrimitive>();
    primitive->vertices = {{{-1.4f, -.4f, 0}}, {{-.6f, -.4f, 0}}, {{-1, .4f, 0}}};
    for (auto& vertex : primitive->vertices) {
        vertex.normal = {0, 0, 1};
        vertex.joints[0] = 1;
    }
    primitive->indices = {0, 1, 2};
    primitive->morph_deltas = {{{0, {.75f, 0, 0}}, {1, {.75f, 0, 0}}, {2, {.75f, 0, 0}}}};
    struct Buffers {
        bgfx::VertexBufferHandle vertices = BGFX_INVALID_HANDLE;
        bgfx::IndexBufferHandle indices = BGFX_INVALID_HANDLE;
        ~Buffers()
        {
            if (bgfx::isValid(vertices))
                bgfx::destroy(vertices);
            if (bgfx::isValid(indices))
                bgfx::destroy(indices);
        }
    } buffers;
    buffers.vertices = bgfx::createVertexBuffer(
        bgfx::copy(
            primitive->vertices.data(),
            static_cast<std::uint32_t>(primitive->vertices.size() * sizeof(PreparedModelVertex))),
        bgfx_backend::engine_3d_vertex_layout());
    buffers.indices = bgfx::createIndexBuffer(
        bgfx::copy(primitive->indices.data(),
                   static_cast<std::uint32_t>(primitive->indices.size() * sizeof(std::uint32_t))),
        BGFX_BUFFER_INDEX32);
    REQUIRE(bgfx::isValid(buffers.vertices));
    REQUIRE(bgfx::isValid(buffers.indices));
    auto world = identity_matrix;
    world[14] = -4;
    StageSurfacePass pass{target.value(), viewport,
                          WorldMeshBatch{*camera,
                                         {{.shape = Rect{-1.4f, -.4f, .8f, .8f},
                                           .world = world,
                                           .model = ModelDrawBuffers{buffers.vertices.idx,
                                                                     buffers.indices.idx,
                                                                     ModelAlphaMode::Opaque,
                                                                     .5f,
                                                                     true,
                                                                     {0, 0, 1, 1},
                                                                     0},
                                           .editor_occurrence = selected}}}};
    auto& model = *std::get<WorldMeshBatch>(pass.content).commands.front().model;
    model.morph_source = primitive;
    model.occurrence = selected.number();
    const auto rest = fixture.draw(pass, {}, false);
    const auto rest_outline = fixture.draw(pass, {{selected, true, false, false}}, true);
    CHECK(Fixture::changed_region(rest, rest_outline, 12, 52, 40, 88) > 20);
    auto joint = identity_matrix;
    joint[12] = 1.25f;
    model.skin = 0;
    model.skin_matrices =
        std::make_shared<const std::vector<Mat4>>(std::vector<Mat4>{identity_matrix, joint});
    model.morph_weights = {{0, 1}};
    const auto deformed = fixture.draw(pass, {}, false);
    const auto deformed_outline = fixture.draw(pass, {{selected, true, false, false}}, true);
    CHECK(Fixture::changed_region(rest, deformed, 76, 116, 40, 88) > 100);
    CHECK(Fixture::changed_region(deformed, deformed_outline, 76, 116, 40, 88) > 20);
    CHECK(Fixture::changed_region(deformed, deformed_outline, 12, 52, 40, 88) == 0);
    CHECK(fixture.draw(pass, {{selected, true, false, false}}, true) == deformed_outline);
}

TEST_CASE("World editor depth replay retains visible and hidden coverage and releases mask leases",
          "[gpu][editor-viewport]")
{
    Fixture fixture;
    fixture.initialize();
    const auto world = fixture.renderer.allocate_stage_surface(viewport, true);
    REQUIRE(world);
    const auto camera = camera_matrices(Orthographic3D{4, .1f, 20}, identity_matrix, viewport);
    REQUIRE(camera);
    const auto selected = StageOccurrenceId::from_number(1);
    const auto foreground = StageOccurrenceId::from_number(2);
    const auto at = [](float x, float z) {
        auto matrix = identity_matrix;
        matrix[12] = x;
        matrix[14] = z;
        return matrix;
    };
    StageSurfacePass pass{
        world.value(), viewport,
        WorldMeshBatch{
            *camera,
            {{.shape = Rect{-1, -1, 2, 2}, .world = at(0, -4), .editor_occurrence = selected},
             {.shape = Rect{-.4f, -1.5f, .8f, 3},
              .world = at(.9f, -3),
              .editor_occurrence = foreground}}}};
    const auto neutral = fixture.draw(pass, {}, false);
    const auto outline = fixture.draw(pass, {{selected, true, false, false}}, true);
    unsigned visible = 0, inner = 0, outer = 0, hidden = 0, hidden_solid = 0;
    for (unsigned y = 48; y < 80; ++y)
        for (unsigned x = 28; x < 100; ++x) {
            const auto& p = outline[y * size + x];
            if (p == neutral[y * size + x])
                continue;
            const int difference = int(p[0]) - p[2];
            if (x < 36 && difference > 95) {
                ++visible;
                const auto& base = neutral[y * size + x];
                if (base[0] > 200 && base[1] > 200 && base[2] > 200)
                    ++inner;
                else
                    ++outer;
            }
            if (x > 92 && difference > 12 && difference < 95)
                ++hidden;
            if (x > 92 && difference > 95)
                ++hidden_solid;
        }
    CHECK(visible > 20);
    CHECK(inner == 0);
    CHECK(outer > 20);
    CHECK(hidden > 10);
    CHECK(hidden_solid == 0);
    const auto violet = fixture.draw(pass, {{selected, true, false, true}}, true);
    const auto combined =
        fixture.draw(pass, {{selected, true, true, true}, {foreground, false, true, false}}, true);
    unsigned violet_visible = 0, violet_hidden = 0, brighter = 0, orange_hover = 0;
    for (unsigned y = 48; y < 80; ++y)
        for (unsigned x = 28; x < 110; ++x) {
            const auto i = y * size + x;
            const auto& p = violet[i];
            if (x < 36 && int(p[2]) - p[1] > 75) {
                ++violet_visible;
                if (combined[i][2] > p[2] && combined[i][2] > combined[i][1])
                    ++brighter;
            }
            if (x > 92 && x < 100 && p != neutral[i] && int(p[2]) - p[1] > 10 &&
                int(p[2]) - p[1] < 75)
                ++violet_hidden;
            if (x > 103 && combined[i] != neutral[i] && int(combined[i][0]) - combined[i][2] > 12)
                ++orange_hover;
        }
    CHECK(violet_visible > 20);
    CHECK(violet_hidden > 10);
    CHECK(brighter > 20);
    CHECK(orange_hover > 20);

    WorldSelectionStyle bounds_style;
    bounds_style.mode = EditorSelectionStyle::Bounds;
    const std::vector<EditorWorldBoundsEdge> bounds{{{-1, 0, -4}, {1, 0, -4}, false}};
    const auto bounds_on =
        fixture.draw(pass, {}, true, false, {}, false, std::nullopt, nullptr, bounds_style, bounds);
    bounds_style.occluded_bounds = false;
    const auto bounds_visible =
        fixture.draw(pass, {}, true, false, {}, false, std::nullopt, nullptr, bounds_style, bounds);
    CHECK(Fixture::changed_region(neutral, bounds_on, 36, 76, 62, 66) > 20);
    CHECK(Fixture::changed_region(bounds_on, bounds_visible, 82, 96, 62, 66) > 5);
    CHECK(Fixture::changed_region(neutral, bounds_visible, 82, 96, 62, 66) == 0);

    // Passive light icons must not use the x-ray bounds channel, even when
    // the user enables occluded selection bounds.
    bounds_style.occluded_bounds = true;
    const auto passive = fixture.draw(pass, {}, true, false, {}, false, std::nullopt, nullptr,
                                      bounds_style, {}, bounds);
    CHECK(Fixture::changed_region(neutral, passive, 36, 76, 62, 66) > 20);
    CHECK(Fixture::changed_region(neutral, passive, 82, 96, 62, 66) == 0);
    const auto suppressed = fixture.draw(pass, {}, false);
    CHECK(Fixture::changed_region(neutral, suppressed, 0, size, 0, size) == 0);

    // Humanoid markers use selected world edges rather than scene primitives.
    // Suppressing Edit overlays must remove their lines and target cross.
    const std::vector<EditorWorldBoundsEdge> humanoid_markers{
        {{-1.4f, .6f, -3}, {-.7f, 1.3f, -3}, false},
        {{-.8f, 1.3f, -3}, {-.6f, 1.3f, -3}, false},
        {{-.7f, 1.2f, -3}, {-.7f, 1.4f, -3}, false}};
    const auto markers_on = fixture.draw(pass, {}, true, false, {}, false, std::nullopt, nullptr,
                                         bounds_style, humanoid_markers);
    const auto markers_off = fixture.draw(pass, {}, false);
    CHECK(Fixture::changed_region(neutral, markers_on, 0, size, 0, size) > 10);
    CHECK(Fixture::changed_region(neutral, markers_off, 0, size, 0, size) == 0);

    // A blended foreground mesh is normally depth-write disabled, but opaque
    // portions still conceal the rear silhouette in the presented image.
    struct CutoutTexture {
        bgfx::TextureHandle handle = BGFX_INVALID_HANDLE;
        ~CutoutTexture()
        {
            if (bgfx::isValid(handle))
                bgfx::destroy(handle);
        }
    } cutout;
    std::array<std::uint32_t, 16 * 16> texels{};
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x)
            if (x < 4 || x >= 12 || y < 4 || y >= 12)
                texels[y * 16 + x] = 0xffffffff;
    cutout.handle =
        bgfx::createTexture2D(16, 16, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_POINT,
                              bgfx::copy(texels.data(), sizeof(texels)));
    REQUIRE(bgfx::isValid(cutout.handle));
    auto cutout_pass = pass;
    auto& occluder = std::get<WorldMeshBatch>(cutout_pass.content).commands.back();
    occluder.shape = Rect{-.4f, -1.2f, .8f, 2.4f};
    occluder.texture = Texture{cutout.handle.idx};
    occluder.transparent = true;
    const auto cutout_neutral = fixture.draw(cutout_pass, {}, false);
    const auto cutout_outline = fixture.draw(cutout_pass, {{selected, true, false, false}}, true);
    unsigned hole_visible = 0, stripe_hidden = 0, stripe_solid = 0;
    for (unsigned y = 36; y < 92; ++y)
        for (unsigned x = 94; x < 100; ++x) {
            const auto i = y * size + x;
            if (cutout_outline[i] == cutout_neutral[i])
                continue;
            const int difference = int(cutout_outline[i][0]) - cutout_outline[i][2];
            if (y >= 52 && y < 76 && difference > 95)
                ++hole_visible;
            // The hole begins near y=45. Leave the two-pixel silhouette
            // dilation/filter footprint out of the opaque-interior sample.
            if (y < 41 && difference > 12 && difference < 95)
                ++stripe_hidden;
            if (y < 41 && difference > 95)
                ++stripe_solid;
        }
    CHECK(hole_visible > 20);
    CHECK(stripe_hidden > 5);
    CHECK(stripe_solid == 0);

    // Ordered output composition is distinct from same-output depth replay:
    // the later World target has its own depth and a transparent clear.
    const auto right = fixture.renderer.allocate_stage_surface(right_surface, true);
    REQUIRE(right);
    const auto right_camera =
        camera_matrices(Orthographic3D{4, .1f, 20}, identity_matrix, right_surface);
    REQUIRE(right_camera);
    StageSurfacePass later{right.value(), right_surface, WorldMeshBatch{*right_camera, {}}};
    const auto stack = [&](bool edit) {
        std::vector<EditorWorldOutlineTarget> targets;
        if (edit)
            targets.push_back({selected, true, false, false});
        return fixture.draw(pass, std::move(targets), edit, false, {}, false, std::nullopt, &later);
    };
    const auto clear_base = stack(false);
    const auto clear_edit = stack(true);
    const auto hole_region = [](const auto& before, const auto& after) {
        return Fixture::changed_region(before, after, 94, 100, 52, 76);
    };
    const auto stripe_region = [](const auto& before, const auto& after) {
        return Fixture::changed_region(before, after, 94, 100, 35, 41);
    };
    CHECK(hole_region(neutral, clear_base) == 0);
    CHECK(hole_region(clear_base, clear_edit) > 20);
    CHECK(stripe_region(clear_base, clear_edit) > 5);
    auto& commands = std::get<WorldMeshBatch>(later.content).commands;
    commands.push_back(
        {.shape = Rect{-1, -2, 2, 4}, .world = at(0, -3), .color = {.3f, .4f, .5f, 1}});
    const auto opaque_base = stack(false);
    CHECK(hole_region(clear_base, opaque_base) > 20);
    CHECK(hole_region(opaque_base, stack(true)) == 0);
    commands.front().shape = Rect{-1, -1.2f, 2, 2.4f};
    commands.front().texture = Texture{cutout.handle.idx};
    commands.front().transparent = true;
    const auto stacked_cutout_base = stack(false);
    const auto stacked_cutout_edit = stack(true);
    CHECK(hole_region(clear_base, stacked_cutout_base) == 0);
    CHECK(hole_region(stacked_cutout_base, stacked_cutout_edit) > 20);
    CHECK(stripe_region(clear_base, stacked_cutout_base) > 5);
    CHECK(stripe_region(stacked_cutout_base, stacked_cutout_edit) == 0);
    CHECK(hole_region(stacked_cutout_base, stack(false)) == 0);

    CHECK(fixture.draw(pass, {}, false, false, {}, true) == neutral);
    CHECK(fixture.draw(pass, {{selected, true, false, false}}, false, true) == neutral);
    QuadBatch fallback;
    fallback.draw_colored_quad({31, 48, 2, 32}, {.25f, .8f, 1, 1});
    const auto fallback_pixels =
        fixture.draw(pass, {{selected, true, false, false}}, false, true, fallback);
    unsigned wire_pixels = 0;
    for (unsigned y = 48; y < 80; ++y)
        for (unsigned x = 30; x < 35; ++x)
            if (int(fallback_pixels[y * size + x][2]) - fallback_pixels[y * size + x][0] > 95)
                ++wire_pixels;
    CHECK(wire_pixels > 20);
    CHECK(fixture.draw(pass, {}, false, false, {}, true) == neutral);

    // Grid-only Edit must not lease a mask. Camera height does not affect
    // orthographic spacing; a decade of zoom changes the world subdivision.
    auto empty = pass;
    std::get<WorldMeshBatch>(empty.content).commands.clear();
    const auto empty_pixels = fixture.draw(empty, {}, false);
    const auto grid_pixels = [&](float height, float zoom, bool perspective = false,
                                 float extent = 4.f) {
        const auto pose = local_matrix(Transform{.position = {9 * zoom, height, 5 * zoom},
                                                 .rotation = euler_yxz_degrees({-90, 0, 0})});
        REQUIRE(pose);
        const CameraProjection projection =
            perspective ? CameraProjection{Perspective3D{90, .1f, 120}}
                        : CameraProjection{Orthographic3D{extent * zoom, .1f, 120}};
        const auto matrices = camera_matrices(projection, *pose, viewport);
        REQUIRE(matrices);
        std::get<WorldMeshBatch>(empty.content).camera = *matrices;
        return fixture.draw(empty, {}, false, false, {}, true, matrices);
    };
    const auto difference = [](const auto& a, const auto& b) {
        unsigned energy = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            for (unsigned c = 0; c < 3; ++c)
                energy += std::abs(int(a[i][c]) - b[i][c]);
        return energy;
    };
    const auto near_pixels = grid_pixels(5, 1);
    const auto energy = difference(near_pixels, empty_pixels);
    REQUIRE(energy > 1000);
    // Beyond both the former 80-unit cutoff and the authored far clip.
    CHECK(difference(near_pixels, grid_pixels(1500, 1)) < energy / 10);
    // Identical screen-space subdivisions at a 10x and 100x world extent.
    CHECK(difference(near_pixels, grid_pixels(5, 10)) < energy / 10);
    CHECK(difference(near_pixels, grid_pixels(5, 100)) < energy / 10);
    const auto perspective = grid_pixels(2.f, 1, true);
    const auto perspective_energy = difference(perspective, empty_pixels);
    REQUIRE(perspective_energy > 1000);
    CHECK(difference(perspective, grid_pixels(200, 100, true)) < perspective_energy / 10);

    // The non-axis primary line at X=10 is brighter than the secondary X=9.
    // Sample a row between horizontal grid lines and a two-pixel line footprint.
    const auto line_energy = [&](const auto& pixels, unsigned x) {
        unsigned result = 0;
        for (unsigned column = x - 1; column <= x; ++column)
            for (unsigned c = 0; c < 3; ++c)
                result += std::abs(int(pixels[68 * size + column][c]) -
                                   empty_pixels[68 * size + column][c]);
        return result;
    };
    const auto secondary = line_energy(near_pixels, 64);
    REQUIRE(secondary > 10);
    CHECK(line_energy(near_pixels, 96) > 2 * secondary);
    // At ten pixels per unit the minor line has disappeared, but the
    // next decimal subdivision is still a visible reference.
    const auto crowded = grid_pixels(5, 1, false, 12.8f);
    CHECK(line_energy(crowded, 64) < secondary / 4);
    CHECK(line_energy(crowded, 74) > 10);
    CHECK(fixture.draw(empty, {}, false, false, {}, true) == empty_pixels);
}
