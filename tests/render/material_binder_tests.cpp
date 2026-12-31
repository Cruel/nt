#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cstring>
#include <regex>

#include "noveltea/render/material_codec.hpp"
#include "noveltea/render/material_contract.hpp"
#include "noveltea/render/quad_batch.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_shader_loader.hpp"
#include "render/bgfx/bgfx_shader_program_cache.hpp"
#include "render/bgfx/bgfx_typed_asset_loader.hpp"
#include "render/bgfx/bgfx_world_mesh.hpp"
#include "render/bgfx/render_host.hpp"

TEST_CASE("Sparse morphs preserve immutable geometry and skin influences", "[model][morph]")
{
    using namespace noveltea::core;
    using noveltea::bgfx_backend::morph_model_vertices;
    PreparedModelPrimitive primitive{};
    PreparedModelVertex vertex{};
    vertex.normal = {0, 0, 1};
    vertex.tangent = {1, 0, 0, -1};
    vertex.joints = {2, 7, 0, 0};
    vertex.weights = {0.25f, 0.75f, 0, 0};
    primitive.vertices = {vertex, vertex};
    primitive.morph_deltas = {
        {{0, {2, 0, 0}, std::array<float, 3>{0, 0, -1}, std::array<float, 3>{-1, 0, 1}}},
        {{0, {0, 4, 0}}}};
    const auto unchanged = morph_model_vertices(primitive, {{0, 0}});
    REQUIRE(unchanged);
    CHECK(*unchanged == primitive.vertices);
    const auto result = morph_model_vertices(primitive, {{0, 1}, {1, -0.5f}});
    REQUIRE(result);
    CHECK((*result)[0].position == std::array<float, 3>{2, -2, 0});
    CHECK((*result)[0].normal == vertex.normal);
    CHECK((*result)[0].tangent == vertex.tangent);
    CHECK((*result)[0].joints == vertex.joints);
    CHECK((*result)[0].weights == vertex.weights);
    CHECK((*result)[1] == vertex);
    CHECK(primitive.vertices[0] == vertex);
    CHECK_FALSE(morph_model_vertices(primitive, {{2, 1}}));

    // Only masked weights are attenuated, and only where the mask covers a vertex.
    primitive.morph_deltas = {{{0, {2, 0, 0}}, {1, {2, 0, 0}}}, {{0, {0, 4, 0}}, {1, {0, 4, 0}}}};
    primitive.mouth_mask = {255, 0};
    const auto masked = morph_model_vertices(primitive, {{0, 1}}, {{0, 1}, {1, 1}}, 0.5f);
    REQUIRE(masked);
    CHECK((*masked)[0].position == std::array<float, 3>{3, 2, 0});
    CHECK((*masked)[1].position == std::array<float, 3>{4, 4, 0});
    CHECK_FALSE(morph_model_vertices(primitive, {}, {{0, 1}}, 1.5f));
}

TEST_CASE("MToon pipeline classifies four alpha tiers and opt-in outlines", "[model][mtoon]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    WorldMeshCommand command{.shape = Rect{}};
    command.model.emplace();
    command.model->mtoon.emplace();
    auto& toon = command.model->mtoon->parameters;
    CHECK(world_material_pipeline(nullptr, command).tier() == 0);
    command.model->alpha_mode = core::ModelAlphaMode::Mask;
    CHECK(world_material_pipeline(nullptr, command).tier() == 1);
    command.model->alpha_mode = core::ModelAlphaMode::Blend;
    toon.transparent_with_z_write = true;
    toon.render_queue_offset = 17;
    CHECK(world_material_pipeline(nullptr, command).tier() == 2);
    CHECK(world_material_pipeline(nullptr, command).queue_offset == 9);
    toon.transparent_with_z_write = false;
    toon.render_queue_offset = -17;
    CHECK(world_material_pipeline(nullptr, command).tier() == 3);
    CHECK(world_material_pipeline(nullptr, command).queue_offset == -9);
    CHECK_FALSE(world_material_pipeline(nullptr, command).outline);
    toon.outline_width = .02f;
    CHECK_FALSE(world_material_pipeline(nullptr, command).outline);
    toon.outline_mode = core::ModelMToonOutlineMode::ScreenCoordinates;
    CHECK(world_material_pipeline(nullptr, command).outline);
    toon.outline_width = 0;
    CHECK_FALSE(world_material_pipeline(nullptr, command).outline);

    ShaderMaterialProject project;
    auto& shader = project.shaders.emplace_back();
    shader.id = ShaderId("mtoon");
    shader.interface_contract = "noveltea.material-preset:engine-3d-mtoon:1";
    auto& material = project.materials.emplace_back();
    material.id = MaterialId("test");
    material.shader = shader.id;
    material.role = ShaderRole::Engine3D;
    material.alpha_mode = MaterialAlphaMode::Blend;
    material.uniforms.push_back({"u_mtoonPipeline", std::array<float, 4>{1, 4, 1, .02f}});
    command.model.reset();
    command.material_binding.emplace().material = material.id;
    CHECK(world_material_pipeline(&project, command).tier() == 2);
    CHECK(world_material_pipeline(&project, command).queue_offset == 4);
    CHECK(world_material_pipeline(&project, command).outline);
    command.material_binding->material_uniform_overrides.push_back(
        {"u_mtoonPipeline", std::array<float, 4>{0, -3, 0, 0}});
    CHECK(world_material_pipeline(&project, command).tier() == 3);
    CHECK(world_material_pipeline(&project, command).queue_offset == -3);
    CHECK_FALSE(world_material_pipeline(&project, command).outline);
}

TEST_CASE("MToon and PBR slot expressions override colors without changing packed controls",
          "[model][mtoon]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    ModelDrawBuffers draw{};
    draw.material_expression.emplace();
    draw.material_expression->colors[0] = std::array<float, 4>{.2f, .3f, .4f, .5f};
    draw.material_expression->colors[5] = std::array<float, 4>{.7f, .6f, .5f, .4f};
    CHECK(model_expression_uniform(&draw, "u_baseColorFactor", {1, 1, 1, 1}) ==
          std::array<float, 4>{.2f, .3f, .4f, .5f});
    CHECK(model_expression_uniform(&draw, "u_mtoonOutlineColor", {0, 0, 0, .9f}) ==
          std::array<float, 4>{.7f, .6f, .5f, .9f});
    CHECK(model_expression_uniform(&draw, "u_emissiveFactor", {1, 2, 3, 4}) ==
          std::array<float, 4>{1, 2, 3, 4});
    CHECK(model_expression_uniform(&draw, "u_pbrParams", {1, 2, 3, 4}) ==
          std::array<float, 4>{1, 2, 3, 4});
}

TEST_CASE("MToon sort keeps alpha tiers, queue offsets, distance and stable ties in order",
          "[model][mtoon]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    using Alpha = core::ModelAlphaMode;
    struct Draw {
        int id;
        WorldMaterialPipeline pipeline;
        float depth;
    };
    const WorldMaterialPipeline opaque{Alpha::Opaque};
    const WorldMaterialPipeline mask{Alpha::Mask};
    const WorldMaterialPipeline blend{Alpha::Blend};
    const WorldMaterialPipeline z_first{Alpha::Blend, true, true, 0};
    const WorldMaterialPipeline z_last{Alpha::Blend, true, true, 9};
    const WorldMaterialPipeline early_blend{Alpha::Blend, true, false, -9};
    std::vector<Draw> draws{{1, blend, 8},    {2, z_last, 10}, {3, mask, 1},    {4, early_blend, 1},
                            {5, opaque, 1},   {6, blend, 8},   {7, z_first, 2}, {8, blend, 9},
                            {9, opaque, 100}, {10, mask, 100}, {11, z_first, 3}};
    std::stable_sort(draws.begin(), draws.end(), [](const Draw& a, const Draw& b) {
        return a.pipeline.precedes(b.pipeline, a.depth, b.depth);
    });
    std::vector<int> result;
    for (const auto& draw : draws)
        result.push_back(draw.id);
    CHECK(result == std::vector<int>{5, 9, 3, 10, 11, 7, 2, 4, 8, 1, 6});
}

namespace {

const noveltea::QuadCommand& only_command(const noveltea::QuadBatch& batch)
{
    REQUIRE(batch.commands().size() == 1);
    return batch.commands().front();
}

noveltea::ShaderMaterialProject make_role_test_project()
{
    noveltea::ShaderDefinition shader;
    shader.id = noveltea::ShaderId("test_shader");
    shader.roles.push_back(noveltea::ShaderRole::Engine2D);

    noveltea::MaterialDefinition material;
    material.id = noveltea::MaterialId("world/water");
    material.role = noveltea::ShaderRole::Engine2D;
    material.shader = shader.id;

    noveltea::ShaderMaterialProject project;
    project.shaders.push_back(std::move(shader));
    project.materials.push_back(std::move(material));
    return project;
}

bool has_program_diagnostic(const std::vector<noveltea::ShaderProgramDiagnostic>& diagnostics,
                            noveltea::ShaderProgramDiagnosticCode code)
{
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.code == code)
            return true;
    }
    return false;
}

} // namespace

TEST_CASE("quad batch default commands do not carry material ids")
{
    noveltea::QuadBatch batch;
    batch.draw_colored_quad({1.0f, 2.0f, 3.0f, 4.0f}, {0.1f, 0.2f, 0.3f, 0.4f});
    CHECK_FALSE(only_command(batch).material.valid());

    batch.clear();
    batch.draw_textured_quad({1.0f, 2.0f, 3.0f, 4.0f}, noveltea::Texture{7},
                             {0.0f, 0.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, 0.0f,
                             noveltea::GameLayer::Main,
                             noveltea::MaterialTextureSampler::ClampNearest);
    CHECK_FALSE(only_command(batch).material.valid());
    CHECK(only_command(batch).texture_sampler == noveltea::MaterialTextureSampler::ClampNearest);
}

TEST_CASE("quad batch material commands preserve material ids and draw texture metadata")
{
    noveltea::QuadBatch batch;
    batch.draw_material_quad({10.0f, 20.0f, 30.0f, 40.0f}, noveltea::MaterialId("world/water"),
                             {0.2f, 0.4f, 0.6f, 1.0f});
    CHECK(only_command(batch).material.value() == "world/water");
    CHECK_FALSE(only_command(batch).texture.valid());

    batch.clear();
    batch.draw_material_textured_quad({10.0f, 20.0f, 30.0f, 40.0f},
                                      noveltea::MaterialId("world/water"), noveltea::Texture{42},
                                      {0.0f, 0.0f, 0.5f, 0.5f}, {1.0f, 1.0f, 1.0f, 1.0f});
    CHECK(only_command(batch).material.value() == "world/water");
    CHECK(only_command(batch).texture.handle == 42);
    CHECK(only_command(batch).uv.width == 0.5f);
}

TEST_CASE("material binder maps sampler policy to bgfx flags")
{
    using noveltea::MaterialTextureSampler;
    using noveltea::bgfx_backend::bgfx_sampler_flags;

    CHECK((bgfx_sampler_flags(MaterialTextureSampler::ClampNearest) & BGFX_SAMPLER_U_CLAMP) != 0);
    CHECK((bgfx_sampler_flags(MaterialTextureSampler::ClampNearest) & BGFX_SAMPLER_MIN_POINT) != 0);
    CHECK((bgfx_sampler_flags(MaterialTextureSampler::ClampLinear) & BGFX_SAMPLER_U_CLAMP) != 0);
    CHECK((bgfx_sampler_flags(MaterialTextureSampler::ClampLinear) & BGFX_SAMPLER_MIN_POINT) == 0);
    CHECK((bgfx_sampler_flags(MaterialTextureSampler::RepeatNearest) & BGFX_SAMPLER_U_CLAMP) == 0);
    CHECK((bgfx_sampler_flags(MaterialTextureSampler::RepeatNearest) & BGFX_SAMPLER_MIN_POINT) !=
          0);
    CHECK(bgfx_sampler_flags(MaterialTextureSampler::RepeatLinear) == 0);
}

TEST_CASE("Engine3D material pipeline respects alpha mode and mirrored culling")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    MaterialDefinition material;
    material.role = ShaderRole::Engine3D;
    auto world = core::identity_matrix;
    world[0] = -2.0f;
    world[5] = 3.0f;
    world[10] = 4.0f;
    CHECK(engine_3d_transform_mirrored(world));
    const auto normal = engine_3d_normal_matrix(world);
    CHECK(normal[0] == -12.0f);
    CHECK(normal[5] == 8.0f);
    CHECK(normal[10] == 6.0f);
    REQUIRE(material_pipeline_state(material, true));
    CHECK((*material_pipeline_state(material, true) & BGFX_STATE_WRITE_Z) != 0);
    CHECK((*material_pipeline_state(material, true) & BGFX_STATE_CULL_CCW) != 0);
    material.alpha_mode = MaterialAlphaMode::Mask;
    CHECK((*material_pipeline_state(material, false) & BGFX_STATE_WRITE_Z) != 0);
    material.alpha_mode = MaterialAlphaMode::Blend;
    material.double_sided = true;
    const auto state = *material_pipeline_state(material, true);
    CHECK((state & BGFX_STATE_WRITE_Z) == 0);
    CHECK((state & BGFX_STATE_CULL_MASK) == 0);
    CHECK((state & BGFX_STATE_BLEND_MASK) ==
          BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
}

TEST_CASE("Engine3D lighting packets are isolated to their World output")
{
    using namespace noveltea;
    using namespace noveltea::core;
    using namespace noveltea::bgfx_backend;
    WorldMeshBatch batch{{identity_matrix, identity_matrix}, {}};
    WorldMeshCommand command{.shape = Rect{0, 0, 1, 1}};
    batch.camera.view[14] = -5;
    batch.tone_mapping = ToneMapping::Reinhard;
    batch.lighting.sky = {0.25f, 0.5f, 1.0f};
    batch.lighting.ground = {0.1f, 0.2f, 0.3f};
    const auto occurrence = StageOccurrenceId::from_number(1);
    Light directional;
    directional.kind = LightKind::Directional;
    Light point;
    point.kind = LightKind::Point;
    point.range = 6;
    Light spot;
    spot.kind = LightKind::Spot;
    spot.inner_cone_angle_deg = 0;
    spot.outer_cone_angle_deg = 60;
    batch.lighting.direct = {
        {occurrence, directional, {2, 3, 4}, {1, 2, 3}, {0, 0, -1}},
        {occurrence, point, {1, 1, 1}, {3, 2, 1}, {0, 0, -1}},
        {occurrence, spot, {1, 0, 0}, {0, 1, 2}, {0, -1, 0}},
    };
    const auto packed = pack_world_material_inputs(batch, command);
    CHECK(packed.camera_world_pos == std::array<float, 4>{0, 0, 5, 1});
    CHECK(packed.hemi_sky == std::array<float, 4>{0.25f, 0.5f, 1, 3});
    CHECK(packed.hemi_ground == std::array<float, 4>{0.1f, 0.2f, 0.3f, 0});
    CHECK(packed.light_pos_type[3] == 0);
    CHECK(packed.light_pos_type[7] == 1);
    CHECK(packed.light_pos_type[11] == 2);
    CHECK(packed.light_dir_range[7] == 6);
    CHECK(packed.light_color_intensity[0] == 2);
    CHECK(packed.light_color_intensity[3] == 1);
    CHECK(packed.light_spot_shadow[8] == 1);
    CHECK(packed.light_spot_shadow[9] > 0.499f);
    CHECK(packed.light_spot_shadow[9] < 0.501f);
    CHECK(packed.light_spot_shadow[10] == -1);
    batch.shadow_maps.push_back({2, {0, 1}, identity_matrix, {.001f, .02f, 1.f / 512, 1}});
    command.shadows.receive = true;
    const auto shadowed = pack_world_material_inputs(batch, command);
    CHECK(shadowed.hemi_ground[3] == 1);
    CHECK(shadowed.light_spot_shadow[2] == -1);
    CHECK(shadowed.light_spot_shadow[10] == 0);
    CHECK(shadowed.shadow_params[2] == 1.f / 512);
    CHECK(shadowed.shadow_matrices[0] == 1);
    CHECK(shadowed.shadow_matrices[15] == 1);
    command.shadows.receive = false;
    const auto unshadowed = pack_world_material_inputs(batch, command);
    CHECK(unshadowed.hemi_ground[3] == 0);
    CHECK(unshadowed.light_spot_shadow[10] == -1);
    const WorldMeshBatch dark{{identity_matrix, identity_matrix}, {}};
    const auto empty = pack_world_material_inputs(dark, command);
    CHECK(empty.hemi_sky == std::array<float, 4>{});
    CHECK(empty.hemi_ground == std::array<float, 4>{});
    CHECK(empty.light_color_intensity == std::array<float, 32>{});
}

TEST_CASE("Transition role uses replacement output and clamps progress")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    REQUIRE(material_pipeline_state(ShaderRole::Transition));
    CHECK(*material_pipeline_state(ShaderRole::Transition) ==
          (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A));
    ShaderStandardInputs inputs;
    inputs.transition_progress = 0.35f;
    CHECK(pack_shader_standard_input(ShaderInputSemantic::EngineTransitionProgress, inputs)[0] ==
          0.35f);
    inputs.transition_progress = 1.5f;
    CHECK(pack_shader_standard_input(ShaderInputSemantic::EngineTransitionProgress, inputs)[0] ==
          1.0f);
    inputs.transition_progress = -0.1f;
    CHECK(pack_shader_standard_input(ShaderInputSemantic::EngineTransitionProgress, inputs)[0] ==
          0.0f);
}

TEST_CASE("renderer system shader registry names both hotspot overlay programs")
{
    using noveltea::bgfx_backend::system_shader_name;
    using noveltea::bgfx_backend::SystemShader;

    CHECK(std::string_view{system_shader_name(SystemShader::PremultipliedQuad)} ==
          "premultiplied_quad");
    CHECK(std::string_view{system_shader_name(SystemShader::HotspotAlpha)} == "hotspot_alpha");
    CHECK(std::string_view{system_shader_name(SystemShader::HotspotCustom)} == "hotspot_custom");
}

TEST_CASE("draw texture sampling applies independent Material address and filter policy")
{
    using noveltea::MaterialTextureSampler;
    using noveltea::bgfx_backend::resolve_draw_texture_sampler;

    CHECK(resolve_draw_texture_sampler(MaterialTextureSampler::ClampLinear, true,
                                       MaterialTextureSampler::ClampNearest) ==
          MaterialTextureSampler::ClampNearest);
    CHECK(resolve_draw_texture_sampler(MaterialTextureSampler::RepeatLinear, true,
                                       MaterialTextureSampler::ClampNearest) ==
          MaterialTextureSampler::RepeatNearest);
    CHECK(resolve_draw_texture_sampler(MaterialTextureSampler::RepeatNearest, true,
                                       MaterialTextureSampler::ClampLinear) ==
          MaterialTextureSampler::RepeatLinear);
    CHECK(resolve_draw_texture_sampler(MaterialTextureSampler::RepeatNearest, false,
                                       MaterialTextureSampler::ClampLinear) ==
          MaterialTextureSampler::RepeatNearest);
    CHECK(resolve_draw_texture_sampler(MaterialTextureSampler::ClampLinear, false,
                                       MaterialTextureSampler::ClampNearest) ==
          MaterialTextureSampler::ClampLinear);
}

TEST_CASE("premultiplied textures are reported to shaders by sampler stage")
{
    using namespace noveltea;
    MaterialDefinition material;
    const auto add = [&](std::string name, TextureAlphaInterpretation alpha) {
        material.textures.push_back(
            {.sampler = std::move(name), .source = "project:/a.png", .alpha = alpha});
    };
    add("s_a", TextureAlphaInterpretation::Premultiplied);
    add("s_b", TextureAlphaInterpretation::Straight);
    add("s_c", TextureAlphaInterpretation::Premultiplied);
    add("s_d", TextureAlphaInterpretation::Premultiplied);
    const std::vector<ShaderSamplerDeclaration> samplers{
        {.name = "s_a", .stage = 1},
        {.name = "s_b", .stage = 2},
        {.name = "s_c", .stage = 3},
        {.name = "s_d", .stage = 13},
    };
    CHECK(bgfx_backend::premultiplied_texture_stages(material, samplers) ==
          std::array<float, 4>{10.0f, 0.0f, 0.0f, 2.0f});
}

TEST_CASE("renderer draw texture resolves the current quad texture or neutral source")
{
    noveltea::QuadCommand textured;
    textured.texture = noveltea::Texture{42};
    textured.texture_sampler = noveltea::MaterialTextureSampler::ClampNearest;

    const auto current =
        noveltea::bgfx_backend::resolve_renderer_draw_texture(&textured, bgfx::TextureHandle{77});
    CHECK(current.texture.idx == 42);
    CHECK(current.sampler == noveltea::MaterialTextureSampler::ClampNearest);

    noveltea::QuadCommand untextured;
    const auto neutral =
        noveltea::bgfx_backend::resolve_renderer_draw_texture(&untextured, bgfx::TextureHandle{77});
    CHECK(neutral.texture.idx == 77);
    CHECK(neutral.sampler == noveltea::MaterialTextureSampler::ClampLinear);

    const noveltea::MaterialTextureAssignment explicit_policy{
        .sampler = "s_texColor",
        .filtering = noveltea::MaterialTextureSampler::RepeatNearest,
        .inherit_filter = false,
    };
    const auto specialized = noveltea::bgfx_backend::resolve_renderer_draw_texture(
        &textured, bgfx::TextureHandle{77}, &explicit_policy);
    CHECK(specialized.texture.idx == 42);
    CHECK(specialized.sampler == noveltea::MaterialTextureSampler::RepeatNearest);
}

TEST_CASE("linear texture uploads build a complete averaged RGBA8 mip chain")
{
    using noveltea::bgfx_backend::build_rgba8_mip_chain;
    const std::array<std::uint8_t, 64> pixels = {
        0, 0,   0, 255, 64, 0,   0, 255, 128, 0,   0, 255, 255, 0,   0, 255,
        0, 64,  0, 255, 64, 64,  0, 255, 128, 64,  0, 255, 255, 64,  0, 255,
        0, 128, 0, 255, 64, 128, 0, 255, 128, 128, 0, 255, 255, 128, 0, 255,
        0, 255, 0, 255, 64, 255, 0, 255, 128, 255, 0, 255, 255, 255, 0, 255,
    };

    const auto chain = build_rgba8_mip_chain(pixels, 4, 4);
    REQUIRE(chain.mip_count == 3);
    REQUIRE(chain.bytes.size() == 64 + 16 + 4);
    CHECK(chain.bytes[64] == 32);
    CHECK(chain.bytes[65] == 32);
    CHECK(chain.bytes[80] == 112);
    CHECK(chain.bytes[81] == 112);
    CHECK(chain.bytes[83] == 255);
}

TEST_CASE("linear mip generation includes odd trailing texels")
{
    using noveltea::bgfx_backend::build_rgba8_mip_chain;
    const std::array<std::uint8_t, 12> pixels = {
        0, 0, 0, 255, 90, 0, 0, 255, 180, 0, 0, 255,
    };

    const auto chain = build_rgba8_mip_chain(pixels, 3, 1);
    REQUIRE(chain.mip_count == 2);
    REQUIRE(chain.bytes.size() == 16);
    CHECK(chain.bytes[12] == 90);
    CHECK(chain.bytes[15] == 255);
}

TEST_CASE("Model sampler flags and sRGB mipmaps preserve slot semantics", "[model-render]")
{
    using namespace noveltea;
    const assets::ModelTextureSampling sampling{.wrap_u = core::ModelWrap::MirroredRepeat,
                                                .wrap_v = core::ModelWrap::ClampToEdge,
                                                .min_filter = core::ModelFilter::Nearest,
                                                .mag_filter = core::ModelFilter::Linear,
                                                .mip_filter = core::ModelMipFilter::Nearest};
    CHECK(bgfx_backend::model_texture_sampler_flags(sampling) ==
          (BGFX_SAMPLER_U_MIRROR | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
           BGFX_SAMPLER_MIP_POINT));
    const std::array<std::uint8_t, 8> pixels{0, 0, 0, 0, 255, 255, 255, 255};
    const auto linear = bgfx_backend::build_rgba8_mip_chain(pixels, 2, 1);
    const auto srgb =
        bgfx_backend::build_rgba8_mip_chain(pixels, 2, 1, assets::TextureColorSpace::Srgb);
    REQUIRE(srgb.mip_count == 2);
    REQUIRE(srgb.bytes.size() == 12);
    CHECK(linear.bytes[8] == 128);
    CHECK(srgb.bytes[8] == 188);
    CHECK(srgb.bytes[9] == 188);
    CHECK(srgb.bytes[10] == 188);
    CHECK(srgb.bytes[11] == 128);
}

TEST_CASE("material binder validates requested shader role before bgfx program loading")
{
    noveltea::assets::AssetManager assets;
    noveltea::bgfx_backend::BgfxShaderProgramCache programs(assets);
    noveltea::bgfx_backend::BgfxMaterialBinder binder(assets, programs, BGFX_INVALID_HANDLE);
    std::vector<noveltea::ShaderProgramDiagnostic> diagnostics;

    const auto result = binder.bind_material(
        make_role_test_project(), noveltea::MaterialId("world/water"),
        noveltea::bgfx_backend::BgfxMaterialBindInputs{.role = noveltea::ShaderRole::ActiveText},
        &diagnostics);

    CHECK_FALSE(result.ok);
    CHECK(has_program_diagnostic(diagnostics,
                                 noveltea::ShaderProgramDiagnosticCode::IncompatibleShaderRole));
}

TEST_CASE("material binder reports unknown materials without bgfx program loading")
{
    noveltea::assets::AssetManager assets;
    noveltea::bgfx_backend::BgfxShaderProgramCache programs(assets);
    noveltea::bgfx_backend::BgfxMaterialBinder binder(assets, programs, BGFX_INVALID_HANDLE);
    std::vector<noveltea::ShaderProgramDiagnostic> diagnostics;

    const auto result = binder.bind_material(
        make_role_test_project(), noveltea::MaterialId("missing"),
        noveltea::bgfx_backend::BgfxMaterialBindInputs{.role = noveltea::ShaderRole::ActiveText},
        &diagnostics);

    CHECK_FALSE(result.ok);
    CHECK(has_program_diagnostic(diagnostics,
                                 noveltea::ShaderProgramDiagnosticCode::UnknownMaterial));
}

TEST_CASE("built-in ActiveText Material uses the canonical glyph-atlas contract")
{
    const auto project = noveltea::make_builtin_active_text_material_project();
    REQUIRE(project.materials.size() == 1);
    REQUIRE(project.shaders.size() == 1);

    const auto& material = project.materials.front();
    const auto& shader = project.shaders.front();
    const auto* preset = noveltea::material_preset_contract("active-text");
    REQUIRE(preset != nullptr);

    CHECK(material.id.string() == noveltea::builtin_active_text_material_id);
    CHECK(material.role == noveltea::ShaderRole::ActiveText);
    CHECK(material.shader == shader.id);
    CHECK(shader.interface_contract == preset->contract_identity);
    CHECK(shader.interface_fingerprint == preset->contract_fingerprint);
    REQUIRE(shader.samplers.size() == 1);
    CHECK(shader.samplers.front().name == "s_textAtlas");
    CHECK(shader.samplers.front().stage == 0);
    CHECK_FALSE(shader.samplers.front().binding.has_value());
}

TEST_CASE("ActiveText pipeline state is contract-owned premultiplied alpha")
{
    const auto state =
        noveltea::bgfx_backend::material_pipeline_state(noveltea::ShaderRole::ActiveText);
    REQUIRE(state.has_value());
    CHECK(*state == (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                     BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA)));
}

TEST_CASE("postprocess pipeline state is contract-owned replacement over premultiplied output")
{
    const auto state =
        noveltea::bgfx_backend::material_pipeline_state(noveltea::ShaderRole::Postprocess);
    REQUIRE(state.has_value());
    CHECK(*state == (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A));
}

TEST_CASE("material binder packs schema uniform values into vec4 bgfx uniforms")
{
    using noveltea::ShaderColor;
    using noveltea::ShaderUniformValue;
    using noveltea::bgfx_backend::pack_material_uniform;

    auto scalar = pack_material_uniform(ShaderUniformValue{0.75f});
    REQUIRE(scalar.supported);
    CHECK(scalar.value[0] == 0.75f);
    CHECK(scalar.value[1] == 0.0f);

    auto vec3 = pack_material_uniform(ShaderUniformValue{std::array<float, 3>{1.0f, 2.0f, 3.0f}});
    REQUIRE(vec3.supported);
    CHECK(vec3.value[0] == 1.0f);
    CHECK(vec3.value[1] == 2.0f);
    CHECK(vec3.value[2] == 3.0f);
    CHECK(vec3.value[3] == 0.0f);

    auto color = pack_material_uniform(ShaderUniformValue{ShaderColor{0.1f, 0.2f, 0.3f, 0.4f}});
    REQUIRE(color.supported);
    CHECK(color.value[0] == 0.1f);
    CHECK(color.value[3] == 0.4f);

    auto boolean = pack_material_uniform(ShaderUniformValue{true});
    REQUIRE(boolean.supported);
    CHECK(boolean.value[0] == 1.0f);

    auto empty = pack_material_uniform(ShaderUniformValue{});
    CHECK_FALSE(empty.supported);
}

TEST_CASE("material binder packs canonical RmlUi standard inputs")
{
    using noveltea::ShaderInputSemantic;
    using noveltea::ShaderStandardInputs;
    using noveltea::bgfx_backend::pack_shader_standard_input;

    ShaderStandardInputs inputs;
    inputs.reference_to_world_raster_scale = {0.75f, 0.8f};
    inputs.context_logical_to_raster_scale = {2.5f, 2.4f};
    inputs.rmlui_media_query_resolution = 2.5f;
    inputs.viewport_pixel_dimensions = {3840.0f, 2160.0f};

    const auto world =
        pack_shader_standard_input(ShaderInputSemantic::EngineReferenceToWorldRasterScale, inputs);
    CHECK(world == std::array<float, 4>{0.75f, 0.8f, 0.0f, 0.0f});

    const auto ui =
        pack_shader_standard_input(ShaderInputSemantic::EngineContextLogicalToRasterScale, inputs);
    CHECK(ui == std::array<float, 4>{2.5f, 2.4f, 0.0f, 0.0f});

    const auto media =
        pack_shader_standard_input(ShaderInputSemantic::RmlUiMediaQueryResolution, inputs);
    CHECK(media == std::array<float, 4>{2.5f, 0.0f, 0.0f, 0.0f});

    const auto viewport =
        pack_shader_standard_input(ShaderInputSemantic::EngineViewportPixelDimensions, inputs);
    CHECK(viewport == std::array<float, 4>{3840.0f, 2160.0f, 0.0f, 0.0f});
    CHECK(world != ui);
}

TEST_CASE("material binder packs hotspot overlay standard inputs")
{
    // The hotspot draw context is packed through the same standard-input path as other roles.
    using noveltea::ShaderInputSemantic;
    using noveltea::ShaderStandardInputs;
    using noveltea::bgfx_backend::pack_shader_standard_input;

    ShaderStandardInputs inputs;
    inputs.hotspot_bounds = {0.1f, 0.2f, 0.3f, 0.4f};
    inputs.hotspot_hovered = true;
    inputs.hotspot_pressed = true;
    inputs.hotspot_image_dimensions = {1920.0f, 1080.0f};
    inputs.hotspot_mask_dimensions = {640.0f, 360.0f};

    CHECK(pack_shader_standard_input(ShaderInputSemantic::EngineHotspotBounds, inputs) ==
          inputs.hotspot_bounds);
    CHECK(pack_shader_standard_input(ShaderInputSemantic::EngineHotspotHovered, inputs) ==
          std::array<float, 4>{1.0f, 0.0f, 0.0f, 0.0f});
    CHECK(pack_shader_standard_input(ShaderInputSemantic::EngineHotspotPressed, inputs) ==
          std::array<float, 4>{1.0f, 0.0f, 0.0f, 0.0f});
    CHECK(pack_shader_standard_input(ShaderInputSemantic::EngineHotspotImageDimensions, inputs) ==
          std::array<float, 4>{1920.0f, 1080.0f, 0.0f, 0.0f});
    CHECK(pack_shader_standard_input(ShaderInputSemantic::EngineHotspotMaskDimensions, inputs) ==
          std::array<float, 4>{640.0f, 360.0f, 0.0f, 0.0f});
}

TEST_CASE(
    "material binder binds u_outputPipeline per draw without mode leakage and rejects overrides",
    "[gpu][render][shader-output]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;

    Platform platform;
    REQUIRE(platform.initialize(
        {.title = "Shader output binder regression", .width = 64, .height = 64, .vsync = false}));
    RenderHost host;
    const auto handles = platform.native_window_handles();
    REQUIRE(host.initialize({.native_display = handles.display,
                             .native_window = handles.window,
                             .native_window_type = handles.type,
                             .vsync = false},
                            {64, 64}));

    assets::AssetManager assets;
    assets.mount_directory("system",
                           std::filesystem::path(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) / "system");
    const std::string variant = shader_variant_for_renderer(bgfx::getRendererType());
    REQUIRE_FALSE(variant.empty());
    const auto* preset_2d = material_preset_contract("engine-2d");
    const auto* preset_3d = material_preset_contract("engine-3d-unlit");
    REQUIRE(preset_2d != nullptr);
    REQUIRE(preset_3d != nullptr);

    const auto make_stage = [&](noveltea::ShaderStage stage, const std::string& path) {
        ShaderStageDefinition def;
        def.stage = stage;
        def.compiled.push_back(ShaderCompiledBinaryRef::trusted_system(variant, path));
        return def;
    };

    ShaderMaterialProject project;
    project.shaders.reserve(2);
    project.materials.reserve(4);
    auto& shader_2d = project.shaders.emplace_back();
    shader_2d.id = ShaderId("dual_2d");
    shader_2d.interface_contract = std::string(preset_2d->contract_identity);
    shader_2d.interface_fingerprint = std::string(preset_2d->contract_fingerprint);
    shader_2d.roles = {ShaderRole::Engine2D};
    shader_2d.stages.push_back(make_stage(noveltea::ShaderStage::Vertex,
                                          "system:/shaders/bgfx/" + variant + "/quad.vs.bin"));
    shader_2d.stages.push_back(make_stage(noveltea::ShaderStage::Fragment,
                                          "system:/shaders/bgfx/" + variant + "/quad.fs.bin"));
    shader_2d.samplers = {
        ShaderSamplerDeclaration{.name = "s_texColor", .stage = 0},
        ShaderSamplerDeclaration{.name = "s_detail", .stage = 12},
    };

    auto& mat_2d_dual = project.materials.emplace_back();
    mat_2d_dual.id = MaterialId("dual_2d");
    mat_2d_dual.role = ShaderRole::Engine2D;
    mat_2d_dual.shader = shader_2d.id;
    mat_2d_dual.shader_output = MaterialShaderOutput::SdrAndLinearHdr;

    auto& mat_2d_sdr = project.materials.emplace_back();
    mat_2d_sdr.id = MaterialId("sdr_2d");
    mat_2d_sdr.role = ShaderRole::Engine2D;
    mat_2d_sdr.shader = shader_2d.id;
    mat_2d_sdr.shader_output = MaterialShaderOutput::Sdr;

    auto& shader_3d = project.shaders.emplace_back();
    shader_3d.id = ShaderId("dual_3d");
    shader_3d.interface_contract = std::string(preset_3d->contract_identity);
    shader_3d.interface_fingerprint = std::string(preset_3d->contract_fingerprint);
    shader_3d.roles = {ShaderRole::Engine3D};
    shader_3d.stages.push_back(
        make_stage(noveltea::ShaderStage::Vertex,
                   "system:/shaders/bgfx/" + variant + "/engine_3d_unlit.vs.bin"));
    shader_3d.stages.push_back(
        make_stage(noveltea::ShaderStage::Fragment,
                   "system:/shaders/bgfx/" + variant + "/engine_3d_unlit.fs.bin"));
    auto& mat_3d_dual = project.materials.emplace_back();
    mat_3d_dual.id = MaterialId("dual_3d");
    mat_3d_dual.role = ShaderRole::Engine3D;
    mat_3d_dual.shader = shader_3d.id;
    mat_3d_dual.shader_output = MaterialShaderOutput::SdrAndLinearHdr;

    auto& mat_3d_sdr = project.materials.emplace_back();
    mat_3d_sdr.id = MaterialId("sdr_3d");
    mat_3d_sdr.role = ShaderRole::Engine3D;
    mat_3d_sdr.shader = shader_3d.id;
    mat_3d_sdr.shader_output = MaterialShaderOutput::Sdr;

    const std::uint32_t white_pixel = 0xffffffffu;
    const auto white = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                             bgfx::copy(&white_pixel, sizeof(white_pixel)));
    REQUIRE(bgfx::isValid(white));

    {
        BgfxShaderLoader loader(assets);
        const auto prog_2d = loader.load_system_program(SystemShader::Quad);
        const auto prog_3d = loader.load_system_program(SystemShader::Engine3DUnlit);
        REQUIRE(bgfx::isValid(prog_2d));
        REQUIRE(bgfx::isValid(prog_3d));

        BgfxShaderProgramCache programs(assets);
        BgfxMaterialBinder binder(assets, programs, white, white);

        const auto find_uniform_2d =
            [&](const PreparedMaterialBindings& prepared) -> std::optional<std::array<float, 4>> {
            for (const auto& item : prepared.uniforms) {
                bgfx::UniformInfo info{};
                bgfx::getUniformInfo(item.handle, info);
                if (std::string_view(info.name) == "u_outputPipeline")
                    return item.value;
            }
            return std::nullopt;
        };
        const auto find_uniform_3d =
            [&](const PreparedMaterialBindings& prepared) -> std::optional<std::array<float, 4>> {
            for (const auto& item : prepared.renderer_uniforms) {
                bgfx::UniformInfo info{};
                bgfx::getUniformInfo(item.handle, info);
                if (std::string_view(info.name) == "u_outputPipeline")
                    return std::array<float, 4>{item.value[0], item.value[1], item.value[2],
                                                item.value[3]};
            }
            return std::nullopt;
        };

        // Alternate SDR -> HDR -> SDR draws with the SAME Engine2D program and custom stage 12.
        const std::array<BgfxMaterialBindInputs::SurfaceSampler, 1> detail_sampler{
            {{"s_detail", white}}};
        PreparedMaterialBindings draw1_sdr;
        PreparedMaterialBindings draw2_hdr;
        PreparedMaterialBindings draw3_sdr;
        std::vector<ShaderProgramDiagnostic> diagnostics;
        const auto r1 = binder.bind_system_material(
            project, mat_2d_dual.id, prog_2d,
            BgfxMaterialBindInputs{.role = ShaderRole::Engine2D,
                                   .output_pipeline = MaterialOutputPipeline::Sdr,
                                   .surface_samplers = detail_sampler,
                                   .prepared = &draw1_sdr},
            &diagnostics);
        QuadCommand linear_group;
        linear_group.linear_texture = true;
        linear_group.blend_mode = stage_node_registry::BlendMode::screen;
        const auto r2 = binder.bind_system_material(
            project, mat_2d_dual.id, prog_2d,
            BgfxMaterialBindInputs{.role = ShaderRole::Engine2D,
                                   .output_pipeline = MaterialOutputPipeline::LinearHdr,
                                   .quad_command = &linear_group,
                                   .surface_samplers = detail_sampler,
                                   .prepared = &draw2_hdr},
            &diagnostics);
        const auto r3 = binder.bind_system_material(
            project, mat_2d_dual.id, prog_2d,
            BgfxMaterialBindInputs{.role = ShaderRole::Engine2D,
                                   .output_pipeline = MaterialOutputPipeline::Sdr,
                                   .surface_samplers = detail_sampler,
                                   .prepared = &draw3_sdr},
            &diagnostics);
        REQUIRE(r1.ok);
        REQUIRE(r2.ok);
        REQUIRE(r3.ok);
        CHECK(r1.program.idx == prog_2d.idx);
        CHECK(r1.program.idx == r2.program.idx);
        CHECK(r2.program.idx == r3.program.idx);
        CHECK(find_uniform_2d(draw1_sdr) == std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f});
        CHECK(find_uniform_2d(draw2_hdr) == std::array<float, 4>{1.0f, 1.0f, 1.0f, 0.0f});
        CHECK(find_uniform_2d(draw3_sdr) == std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f});
        CHECK(std::any_of(draw2_hdr.samplers.begin(), draw2_hdr.samplers.end(),
                          [](const auto& s) { return s.stage == 12; }));

        // SDR-only Engine2D Material succeeds in SDR and is rejected in linear HDR.
        diagnostics.clear();
        PreparedMaterialBindings sdr_ok;
        CHECK(binder
                  .bind_system_material(
                      project, mat_2d_sdr.id, prog_2d,
                      BgfxMaterialBindInputs{.role = ShaderRole::Engine2D,
                                             .output_pipeline = MaterialOutputPipeline::Sdr,
                                             .surface_samplers = detail_sampler,
                                             .prepared = &sdr_ok},
                      &diagnostics)
                  .ok);
        CHECK_FALSE(
            binder
                .bind_system_material(
                    project, mat_2d_sdr.id, prog_2d,
                    BgfxMaterialBindInputs{.role = ShaderRole::Engine2D,
                                           .output_pipeline = MaterialOutputPipeline::LinearHdr,
                                           .surface_samplers = detail_sampler,
                                           .prepared = &sdr_ok},
                    &diagnostics)
                .ok);
        CHECK(has_program_diagnostic(diagnostics,
                                     ShaderProgramDiagnosticCode::IncompatibleShaderRole));

        // Reject Engine2D runtime override of u_outputPipeline.
        diagnostics.clear();
        const std::array<MaterialUniformOverride, 1> bad_override{MaterialUniformOverride{
            .name = "u_outputPipeline", .value = std::array<float, 4>{1, 0, 0, 0}}};
        CHECK_FALSE(binder
                        .bind_system_material(
                            project, mat_2d_dual.id, prog_2d,
                            BgfxMaterialBindInputs{.role = ShaderRole::Engine2D,
                                                   .occurrence_uniform_overrides = bad_override,
                                                   .surface_samplers = detail_sampler,
                                                   .prepared = &sdr_ok},
                            &diagnostics)
                        .ok);
        CHECK(has_program_diagnostic(diagnostics,
                                     ShaderProgramDiagnosticCode::IncompatibleShaderRole));

        // Alternate SDR -> HDR -> SDR draws with the SAME Engine3D program.
        Engine3DMaterialInputs world{};
        world.neutral_normal = white;
        PreparedMaterialBindings d3_sdr;
        PreparedMaterialBindings d3_hdr;
        PreparedMaterialBindings d3_sdr_again;
        const auto w1 = binder.bind_system_material(
            project, mat_3d_dual.id, prog_3d,
            BgfxMaterialBindInputs{.role = ShaderRole::Engine3D,
                                   .output_pipeline = MaterialOutputPipeline::Sdr,
                                   .prepared = &d3_sdr,
                                   .engine_3d = &world});
        const auto w2 = binder.bind_system_material(
            project, mat_3d_dual.id, prog_3d,
            BgfxMaterialBindInputs{.role = ShaderRole::Engine3D,
                                   .output_pipeline = MaterialOutputPipeline::LinearHdr,
                                   .prepared = &d3_hdr,
                                   .engine_3d = &world});
        const auto w3 = binder.bind_system_material(
            project, mat_3d_dual.id, prog_3d,
            BgfxMaterialBindInputs{.role = ShaderRole::Engine3D,
                                   .output_pipeline = MaterialOutputPipeline::Sdr,
                                   .prepared = &d3_sdr_again,
                                   .engine_3d = &world});
        REQUIRE(w1.ok);
        REQUIRE(w2.ok);
        REQUIRE(w3.ok);
        CHECK(w1.program.idx == prog_3d.idx);
        CHECK(w1.program.idx == w2.program.idx);
        CHECK(w2.program.idx == w3.program.idx);
        CHECK(find_uniform_3d(d3_sdr) == std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f});
        CHECK(find_uniform_3d(d3_hdr) == std::array<float, 4>{1.0f, 0.0f, 0.0f, 0.0f});
        CHECK(find_uniform_3d(d3_sdr_again) == std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f});

        // Reject SDR-only Engine3D Material in linear HDR and reject runtime override.
        diagnostics.clear();
        CHECK_FALSE(
            binder
                .bind_system_material(
                    project, mat_3d_sdr.id, prog_3d,
                    BgfxMaterialBindInputs{.role = ShaderRole::Engine3D,
                                           .output_pipeline = MaterialOutputPipeline::LinearHdr,
                                           .prepared = &d3_hdr,
                                           .engine_3d = &world},
                    &diagnostics)
                .ok);
        CHECK(has_program_diagnostic(diagnostics,
                                     ShaderProgramDiagnosticCode::IncompatibleShaderRole));

        diagnostics.clear();
        CHECK_FALSE(binder
                        .bind_system_material(
                            project, mat_3d_dual.id, prog_3d,
                            BgfxMaterialBindInputs{.role = ShaderRole::Engine3D,
                                                   .occurrence_uniform_overrides = bad_override,
                                                   .prepared = &d3_hdr,
                                                   .engine_3d = &world},
                            &diagnostics)
                        .ok);
        CHECK(has_program_diagnostic(diagnostics,
                                     ShaderProgramDiagnosticCode::IncompatibleShaderRole));

        bgfx::destroy(prog_2d);
        bgfx::destroy(prog_3d);
        binder.clear();
        programs.clear();
    }

    bgfx::destroy(white);
    host.shutdown();
    platform.shutdown();
}

TEST_CASE("simulation presets decode and bind previous state with replacement writes",
          "[gpu][render][simulation]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    Platform platform;
    REQUIRE(platform.initialize(
        {.title = "Simulation material binding", .width = 32, .height = 32, .vsync = false}));
    RenderHost host;
    const auto handles = platform.native_window_handles();
    REQUIRE(host.initialize({.native_display = handles.display,
                             .native_window = handles.window,
                             .native_window_type = handles.type,
                             .vsync = false},
                            {32, 32}));

    assets::AssetManager assets;
    assets.mount_directory("system",
                           std::filesystem::path(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) / "system");
    const auto white_pixel = std::uint32_t{0xffffffff};
    const auto white = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                             bgfx::copy(&white_pixel, sizeof(white_pixel)));
    REQUIRE(bgfx::isValid(white));
    {
        BgfxShaderProgramCache programs(assets);
        const std::string variant = programs.active_variant();
        BgfxMaterialBinder binder(assets, programs, white, white);
        for (const auto* id : {"simulation-shallow-water", "simulation-trail-fade"}) {
            CAPTURE(id);
            const auto* preset = material_preset_contract(id);
            REQUIRE(preset != nullptr);
            const auto paths =
                "system:/shaders/bgfx/" + variant + "/" + std::string(preset->program_name);
            const bool water = preset->id == "simulation-shallow-water";
            const std::string document =
                R"({"schema":"noveltea.shader-materials","shaders":{"field":{
                "interface_contract":")" +
                std::string(preset->contract_identity) + R"(","interface_fingerprint":")" +
                std::string(preset->contract_fingerprint) +
                R"(","stages":{"vertex":{"compiled":{")" + variant + R"(":{"runtimePath":")" +
                paths + R"(.vs.bin"}}},"fragment":{"compiled":{")" + variant +
                R"(":{"runtimePath":")" + paths + R"(.fs.bin"}}}},
                "uniforms":{},"samplers":{"s_prevState0":{"type":"texture2d","stage":0,"binding":null})" +
                (water ? R"(,"s_boundaryMask":{"type":"texture2d","stage":4,"binding":null})"
                       : "") +
                R"(},"roles":["simulation"],"role_bindings":{"simulation":{"vertex":"field","fragment":"field"}}}},
                "materials":{"field":{"role":"simulation","shader":"field","uniforms":{},"textures":{}}}})";
            const auto parsed = parse_shader_material_project_json(document);
            for (const auto& diagnostic : parsed.diagnostics)
                UNSCOPED_INFO(diagnostic.message);
            REQUIRE(parsed.project);
            const auto& project = *parsed.project;
            const MaterialId material("field");
            const auto resolution = resolve_material_shader_program(project, material, variant);
            REQUIRE(resolution.program);
            const auto program = programs.load_program(*resolution.program);
            REQUIRE(bgfx::isValid(program));

            SimulationMaterialInputs inputs{.delta_seconds = 1.0f / 60.0f,
                                            .resolution = {32, 32, 1.f / 32, 1.f / 32},
                                            .impulse_count = 8};
            inputs.previous_state[0] = white;
            PreparedMaterialBindings prepared;
            std::vector<ShaderProgramDiagnostic> diagnostics;
            const auto bound = binder.bind_system_material(
                project, material, program,
                {.role = ShaderRole::Simulation, .prepared = &prepared, .simulation = &inputs},
                &diagnostics);
            for (const auto& diagnostic : diagnostics)
                UNSCOPED_INFO(diagnostic.message);
            REQUIRE(bound.ok);
            CHECK(bound.pipeline_state == (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A));
            REQUIRE(prepared.samplers.size() == (water ? 2 : 1));
            const auto state =
                std::ranges::find(prepared.samplers, 0, &PreparedMaterialBindings::Sampler::stage);
            REQUIRE(state != prepared.samplers.end());
            CHECK(state->texture.idx == white.idx);
            CHECK(state->flags ==
                  (BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP));
            CHECK(std::ranges::count_if(prepared.renderer_uniforms, [](const auto& uniform) {
                      return uniform.count == 8;
                  }) == 2);
            CHECK_FALSE(binder
                            .bind_system_material(project, material, program,
                                                  {.role = ShaderRole::Engine2D})
                            .ok);
        }
    }
    bgfx::destroy(white);
    host.shutdown();
}

namespace {
constexpr std::uint16_t particle_pool_extent = 8;
constexpr float particle_step_seconds = 1.0f / 50.0f;

// Runs the standard particle presets through the decoder, the binder and the GPU.
struct ParticlePresetHarness {
    using State = std::array<std::vector<float>, 3>;
    using Attachments = std::array<bgfx::TextureHandle, 3>;

    noveltea::assets::AssetManager& assets;
    noveltea::bgfx_backend::BgfxShaderProgramCache programs{assets};
    noveltea::bgfx_backend::BgfxMaterialBinder binder;
    std::array<Attachments, 2> pool{};
    std::array<bgfx::FrameBufferHandle, 2> targets{};
    std::size_t current = 0;

    ParticlePresetHarness(noveltea::assets::AssetManager& asset_manager, bgfx::TextureHandle white)
        : assets(asset_manager), binder(assets, programs, white, white)
    {
        for (std::size_t side = 0; side < 2; ++side) {
            for (auto& texture : pool[side])
                texture = bgfx::createTexture2D(particle_pool_extent, particle_pool_extent, false,
                                                1, bgfx::TextureFormat::RGBA32F,
                                                BGFX_TEXTURE_RT | BGFX_SAMPLER_POINT);
            targets[side] = bgfx::createFrameBuffer(3, pool[side].data());
            REQUIRE(bgfx::isValid(targets[side]));
        }
    }
    ~ParticlePresetHarness()
    {
        for (std::size_t side = 0; side < 2; ++side) {
            bgfx::destroy(targets[side]);
            for (const auto texture : pool[side])
                bgfx::destroy(texture);
        }
    }

    noveltea::ShaderMaterialProject material(std::string_view preset_id,
                                             const std::string& uniforms) const
    {
        const auto* preset = noveltea::material_preset_contract(preset_id);
        REQUIRE(preset != nullptr);
        const auto* role = noveltea::material_role_contract(preset->role);
        REQUIRE(role != nullptr);
        std::string samplers;
        for (const auto& slot : role->samplers)
            samplers += (samplers.empty() ? "\"" : ",\"") + std::string(slot.name) +
                        R"(":{"type":"texture2d","stage":)" + std::to_string(slot.stage) +
                        R"(,"binding":null})";
        const auto variant = programs.active_variant();
        const auto path = std::string("system:/shaders/bgfx/") + variant + "/" +
                          std::string(preset->program_name);
        const auto role_id = std::string(preset->role);
        const auto document =
            R"({"schema":"noveltea.shader-materials","shaders":{"particle":{"interface_contract":")" +
            std::string(preset->contract_identity) + R"(","interface_fingerprint":")" +
            std::string(preset->contract_fingerprint) + R"(","stages":{"vertex":{"compiled":{")" +
            variant + R"(":{"runtimePath":")" + path + R"(.vs.bin"}}},"fragment":{"compiled":{")" +
            variant + R"(":{"runtimePath":")" + path + R"(.fs.bin"}}}},"uniforms":)" +
            declared_uniforms(*preset) + R"(,"samplers":{)" + samplers + R"(},"roles":[")" +
            role_id + R"("],"role_bindings":{")" + role_id +
            R"(":{"vertex":"particle","fragment":"particle"}}}},"materials":{"particle":{"role":")" +
            role_id + R"(","shader":"particle","uniforms":)" + uniforms + R"(,"textures":{}}}})";
        auto parsed = noveltea::parse_shader_material_project_json(document);
        for (const auto& diagnostic : parsed.diagnostics)
            UNSCOPED_INFO(diagnostic.message);
        REQUIRE(parsed.project);
        return std::move(*parsed.project);
    }

    static std::string declared_uniforms(const noveltea::MaterialPresetContract& preset)
    {
        // Runtime shader documents have no labels.
        static const std::regex label{R"re(,?"label":"[^"]*")re"};
        return std::regex_replace(std::string(preset.default_parameters_json), label, "");
    }

    noveltea::bgfx_backend::BgfxMaterialBindResult
    bind(const noveltea::ShaderMaterialProject& project,
         const noveltea::bgfx_backend::BgfxMaterialBindInputs& inputs)
    {
        const noveltea::MaterialId id("particle");
        const auto resolution =
            noveltea::resolve_material_shader_program(project, id, programs.active_variant());
        REQUIRE(resolution.program);
        const auto program = programs.load_program(*resolution.program);
        REQUIRE(bgfx::isValid(program));
        std::vector<noveltea::ShaderProgramDiagnostic> diagnostics;
        const auto bound = binder.bind_system_material(project, id, program, inputs, &diagnostics);
        for (const auto& diagnostic : diagnostics)
            UNSCOPED_INFO(diagnostic.message);
        REQUIRE(bound.ok);
        return bound;
    }

    static void submit(bgfx::ViewId view, bgfx::FrameBufferHandle target, std::uint16_t size,
                       const bgfx::VertexLayout& layout, std::span<const float> vertices,
                       std::uint32_t vertex_count,
                       const noveltea::bgfx_backend::BgfxMaterialBindResult& bound)
    {
        bgfx::TransientVertexBuffer buffer;
        REQUIRE(bgfx::getAvailTransientVertexBuffer(vertex_count, layout) == vertex_count);
        bgfx::allocTransientVertexBuffer(&buffer, vertex_count, layout);
        std::memcpy(buffer.data, vertices.data(), vertices.size_bytes());
        bgfx::setViewFrameBuffer(view, target);
        bgfx::setViewRect(view, 0, 0, size, size);
        bgfx::setViewTransform(view, nullptr, nullptr);
        bgfx::setVertexBuffer(0, &buffer);
        bgfx::setState(*bound.pipeline_state);
        bgfx::submit(view, bound.program);
    }

    void step(const noveltea::ShaderMaterialProject& project,
              noveltea::bgfx_backend::ParticleProcessMaterialInputs inputs,
              bgfx::TextureHandle mask, std::string_view mask_name)
    {
        inputs.simulation.delta_seconds = particle_step_seconds;
        inputs.simulation.resolution = {particle_pool_extent, particle_pool_extent,
                                        1.0f / particle_pool_extent, 1.0f / particle_pool_extent};
        std::ranges::copy(pool[current], inputs.simulation.previous_state.begin());
        const noveltea::bgfx_backend::BgfxMaterialBindInputs::SurfaceSampler surface{
            mask_name, mask, noveltea::MaterialTextureSampler::ClampLinear};
        noveltea::bgfx_backend::BgfxMaterialBindInputs bind_inputs{
            .role = noveltea::ShaderRole::ParticleProcess, .particle_process = &inputs};
        if (!mask_name.empty())
            bind_inputs.surface_samplers = std::span(&surface, 1);
        const auto bound = bind(project, bind_inputs);
        CHECK(bound.pipeline_state == (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A));
        bgfx::VertexLayout layout;
        layout.begin()
            .add(bgfx::Attrib::Position, 2, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
            .end();
        constexpr std::array<float, 12> triangle{-1, -1, 0, 0, 3, -1, 2, 0, -1, 3, 0, 2};
        submit(0, targets[1 - current], particle_pool_extent, layout, triangle, 3, bound);
        bgfx::frame();
        current = 1 - current;
    }

    template<typename Pixel>
    static std::vector<Pixel> read(bgfx::TextureHandle texture, std::uint16_t size,
                                   bgfx::TextureFormat::Enum format)
    {
        const auto staging = bgfx::createTexture2D(size, size, false, 1, format,
                                                   BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
        REQUIRE(bgfx::isValid(staging));
        bgfx::TextureRegion source, target;
        source.init(texture, 0, 0, size, size);
        target.init(staging, 0, 0, size, size);
        bgfx::blit(1, target, source);
        std::vector<Pixel> pixels(static_cast<std::size_t>(size) * size * 4);
        const auto ready = bgfx::read(target, pixels.data());
        bool complete = false;
        for (int frame = 0; frame < 16 && !complete; ++frame)
            complete = bgfx::frame() >= ready;
        REQUIRE(complete);
        bgfx::destroy(staging);
        return pixels;
    }

    State state() const
    {
        State result;
        for (std::size_t i = 0; i < result.size(); ++i)
            result[i] =
                read<float>(pool[current][i], particle_pool_extent, bgfx::TextureFormat::RGBA32F);
        return result;
    }
};
} // namespace

TEST_CASE("standard particle presets spawn, step, collide and draw on the GPU",
          "[gpu][render][particles]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    using Catch::Matchers::WithinAbs;
    Platform platform;
    REQUIRE(platform.initialize(
        {.title = "Particle presets", .width = 32, .height = 32, .vsync = false}));
    RenderHost host;
    const auto handles = platform.native_window_handles();
    REQUIRE(host.initialize({.native_display = handles.display,
                             .native_window = handles.window,
                             .native_window_type = handles.type,
                             .vsync = false},
                            {32, 32}));
    assets::AssetManager assets;
    assets.mount_directory("system",
                           std::filesystem::path(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) / "system");
    const auto solid_texture = [](std::uint32_t left, std::uint32_t right) {
        const std::array pixels{left, right};
        return bgfx::createTexture2D(2, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                     bgfx::copy(pixels.data(), sizeof(pixels)));
    };
    const auto white = solid_texture(0xffffffff, 0xffffffff);
    const auto empty = solid_texture(0xff000000, 0xff000000);
    const auto left_open = solid_texture(0xffffffff, 0xff000000);
    {
        constexpr std::size_t slots = particle_pool_extent * particle_pool_extent;
        constexpr std::size_t capacity = 60;
        ParticlePresetHarness harness(assets, white);
        ParticleProcessMaterialInputs spawn;
        spawn.simulation.params = {0, 0, 7, 0};
        // The window wraps past the last slot.
        spawn.spawn_window = {50, capacity, capacity, 11};
        auto idle = spawn;
        idle.spawn_window[1] = 0;

        SECTION("mask emission stays inside the mask and gives up on an empty one")
        {
            const auto material = harness.material("particle-process-standard",
                                                   R"({"u_emissionShape":5,"u_speed":[0,0]})");
            harness.step(material, spawn, left_open, "s_emissionMask");
            auto state = harness.state();
            std::size_t alive = 0;
            for (std::size_t slot = 0; slot < slots; ++slot) {
                CAPTURE(slot);
                const bool live = state[1][slot * 4 + 3] > 0;
                alive += live;
                if (slot >= capacity)
                    CHECK_FALSE(live);
                else if (live)
                    CHECK(state[0][slot * 4] < 1.0f);
            }
            CHECK(alive >= capacity - 2);

            harness.step(material, spawn, empty, "s_emissionMask");
            state = harness.state();
            for (std::size_t slot = 0; slot < slots; ++slot)
                CHECK(state[1][slot * 4 + 3] == 0.0f);
        }
        SECTION("age and lifetime are seconds whatever unit storage uses")
        {
            const auto material = harness.material(
                "particle-process-standard",
                R"({"u_lifetime":[0.1,0.1],"u_speed":[10,10],"u_spread":0,"u_direction":[1,0,0]})");
            for (const float unit : {1.0f, particle_step_seconds}) {
                CAPTURE(unit);
                spawn.simulation.params[3] = idle.simulation.params[3] = unit;
                harness.step(material, spawn, white, {});
                for (int tick = 0; tick < 3; ++tick)
                    harness.step(material, idle, white, {});
                auto state = harness.state();
                CHECK_THAT(state[0][3] * unit, WithinAbs(3 * particle_step_seconds, 1e-5));
                if (unit != 1.0f)
                    CHECK(state[0][3] == 3.0f);
                CHECK_THAT(state[1][3], WithinAbs(0.1, 1e-5));
                CHECK_THAT(state[0][0], WithinAbs(10 * 3 * particle_step_seconds, 1e-4));
                // Two more ticks reach the lifetime, and dead particles stop moving.
                for (int tick = 0; tick < 5; ++tick)
                    harness.step(material, idle, white, {});
                state = harness.state();
                const bool dead = state[1][3] <= 0 || state[0][3] * unit >= state[1][3] - 1e-5f;
                CHECK(dead);
                CHECK(state[0][0] < 10 * 6 * particle_step_seconds);
            }
        }
        SECTION("collision masks bounce or kill")
        {
            // Emission starts at x = -3 and moves 2 units per step toward the solid half at x > 0,
            // ending on its far edge, where the mask slope points away from the entry side.
            spawn.emitter_transform[12] = -3;
            for (const int mode : {1, 2}) {
                CAPTURE(mode);
                const auto material = harness.material(
                    "particle-process-standard",
                    R"({"u_speed":[100,100],"u_spread":0,"u_direction":[1,0,0],"u_restitution":0.5,
                        "u_collisionRect":[-1,-1,2,2],"u_collisionMode":)" +
                        std::to_string(mode) + "}");
                harness.step(material, spawn, left_open, "s_collisionMask");
                for (int tick = 0; tick < 2; ++tick)
                    harness.step(material, idle, left_open, "s_collisionMask");
                const auto state = harness.state();
                if (mode == 1) {
                    CHECK_THAT(state[1][0], WithinAbs(-50, 0.01));
                    CHECK(state[0][0] < 0);
                } else {
                    CHECK(state[1][3] == 0.0f);
                }
            }
        }
        SECTION("turbulence and impulses move particles by finite amounts")
        {
            const auto material = harness.material(
                "particle-process-standard",
                R"({"u_emissionShape":1,"u_speed":[0,0],"u_turbulence":50,"u_turbulenceScale":0.1,
                    "u_planar":false})");
            harness.step(material, spawn, white, {});
            idle.simulation.impulse_count = 1;
            idle.simulation.impulse_positions[3] = 1000;
            idle.simulation.impulse_directions = {0, 1, 0, 40};
            harness.step(material, idle, white, {});
            const auto state = harness.state();
            bool swirled = false;
            for (std::size_t slot = 0; slot < capacity; ++slot) {
                for (std::size_t axis = 0; axis < 3; ++axis)
                    REQUIRE(std::isfinite(state[1][slot * 4 + axis]));
                CHECK(state[1][slot * 4 + 1] > 30);
                swirled |= std::abs(state[1][slot * 4]) > 0.01f;
            }
            CHECK(swirled);
        }
        SECTION("the draw preset shows live particles only, in both output pipelines")
        {
            // Particle 0 is alive at the center. Particle 1 would cover everything, but is dead.
            const std::array<float, 8> positions{0, 0, 0, 0, 0, 0, 0, 5};
            const std::array<float, 8> velocities{0, 0, 0, 1, 0, 0, 0, 1};
            const std::array<float, 8> extras{0, 1, 0, 0, 0, 2, 0, 0};
            ParticleDrawMaterialInputs inputs{.params = {2, 1, 2, 0}};
            std::size_t index = 0;
            for (const auto* data : {&positions, &velocities, &extras})
                inputs.state[index++] = bgfx::createTexture2D(
                    2, 1, false, 1, bgfx::TextureFormat::RGBA32F, BGFX_SAMPLER_POINT,
                    bgfx::copy(data->data(), sizeof(*data)));
            const auto material = harness.material(
                "particle-draw-standard", R"({"u_softness":0,"u_tint":[1,0,0,1],"u_emission":3})");
            bgfx::VertexLayout layout;
            layout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).end();
            std::vector<float> vertices;
            for (const float particle : {0.0f, 1.0f})
                for (const auto& corner : std::array<std::array<float, 2>, 6>{{{-.5f, -.5f},
                                                                               {.5f, -.5f},
                                                                               {.5f, .5f},
                                                                               {-.5f, -.5f},
                                                                               {.5f, .5f},
                                                                               {-.5f, .5f}}})
                    vertices.insert(vertices.end(), {corner[0], corner[1], particle});
            constexpr std::uint16_t size = 16;
            for (const auto pipeline :
                 {MaterialOutputPipeline::Sdr, MaterialOutputPipeline::LinearHdr}) {
                const auto color = bgfx::createTexture2D(
                    size, size, false, 1, bgfx::TextureFormat::RGBA32F, BGFX_TEXTURE_RT);
                const auto target = bgfx::createFrameBuffer(1, &color);
                REQUIRE(bgfx::isValid(target));
                bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0);
                const auto bound = harness.bind(material, {.role = ShaderRole::ParticleDraw,
                                                           .output_pipeline = pipeline,
                                                           .particle_draw = &inputs});
                ParticlePresetHarness::submit(0, target, size, layout, vertices, 12, bound);
                bgfx::frame();
                bgfx::setViewClear(0, BGFX_CLEAR_NONE);
                const auto pixels =
                    ParticlePresetHarness::read<float>(color, size, bgfx::TextureFormat::RGBA32F);
                const auto* center = &pixels[(size / 2 * size + size / 2) * 4];
                const bool hdr = pipeline == MaterialOutputPipeline::LinearHdr;
                CHECK_THAT(center[0], WithinAbs(hdr ? 3 : 1, 0.01));
                CHECK_THAT(center[1], WithinAbs(0, 0.01));
                CHECK_THAT(center[3], WithinAbs(1, 0.01));
                CHECK(pixels[3] == 0.0f);
                bgfx::destroy(target);
                bgfx::destroy(color);
            }
            for (const auto texture : inputs.state)
                bgfx::destroy(texture);
        }
    }
    bgfx::destroy(left_open);
    bgfx::destroy(empty);
    bgfx::destroy(white);
    host.shutdown();
}

TEST_CASE("material LUT rows bake curve modes, hard steps and linear-light gradients")
{
    using namespace noveltea;
    using enum core::MaterialCurveMode;
    const ShaderUniformValue curve{
        core::MaterialCurveValue{{{0.0, -2.0, Linear}, {0.5, 2.0, Smooth}, {1.0, 0.0, Linear}}}};
    const ShaderUniformValue step{core::MaterialCurveValue{{{0.5, 1.0}, {0.5, 3.0}}}};
    const ShaderUniformValue gradient{
        core::MaterialGradientValue{{{0.0, {0, 0, 0, 0}}, {1.0, {1, 0.5, 0, 1}}}}};
    const ShaderUniformValue constant{core::MaterialCurveValue{{{0.3, 7.0}}}};
    const ShaderUniformValue missing{};
    const std::array values{&curve, &step, &gradient, &constant, &missing};
    const auto lut = bake_material_lut(values);

    REQUIRE(lut.rows == 5);
    REQUIRE(lut.texels.size() == 5u * 128u * 4u);
    CHECK(lut.parameters[0] == std::array<float, 4>{0.1f, -2.0f, 2.0f, 1.0f});
    CHECK(lut.parameters[2] == std::array<float, 4>{0.5f, 0.0f, 1.0f, 1.0f});
    CHECK(lut.parameters[3] == std::array<float, 4>{0.7f, 7.0f, 7.0f, 1.0f});
    CHECK(lut.parameters[4][3] == 0.0f);
    const auto sample = [&](std::size_t row, std::size_t column, std::size_t channel = 0) {
        const auto& parameter = lut.parameters[row];
        return parameter[1] + (parameter[2] - parameter[1]) *
                                  lut.texels[(row * material_lut_width + column) * 4 + channel];
    };
    const auto near = [](float left, double right) { return std::abs(left - right) < 1e-4; };
    CHECK(near(sample(0, 0), -2.0));
    CHECK(near(sample(0, 32), -2.0 + 4.0 * (32.0 / 127.0) / 0.5));
    const double u = (96.0 / 127.0 - 0.5) / 0.5;
    CHECK(near(sample(0, 96), 2.0 - 2.0 * u * u * (3.0 - 2.0 * u)));
    CHECK(near(sample(0, 127), 0.0));
    CHECK(near(sample(1, 63), 1.0));
    CHECK(near(sample(1, 64), 3.0));
    CHECK(near(sample(2, 127, 1), 0.21404114));
    CHECK(near(sample(2, 64, 1), 0.21404114 * 64.0 / 127.0));
    CHECK(near(sample(2, 64, 3), 64.0 / 127.0));
    CHECK(near(sample(3, 50), 7.0));

    const auto bytes = bgfx_backend::encode_material_lut(lut, false);
    REQUIRE(bytes.size() == lut.texels.size());
    CHECK(bytes[0] == 0);
    CHECK(bytes[(2 * 128 + 127) * 4] == 255);
    CHECK(bgfx_backend::encode_material_lut(lut, true).size() == lut.texels.size() * 2);
}

TEST_CASE("material binder shares one parameter strip per distinct Curve and Gradient set",
          "[gpu][render]")
{
    using namespace noveltea;
    using namespace noveltea::bgfx_backend;
    Platform platform;
    REQUIRE(platform.initialize(
        {.title = "Material parameter LUT", .width = 32, .height = 32, .vsync = false}));
    RenderHost host;
    const auto handles = platform.native_window_handles();
    REQUIRE(host.initialize({.native_display = handles.display,
                             .native_window = handles.window,
                             .native_window_type = handles.type,
                             .vsync = false},
                            {32, 32}));
    assets::AssetManager assets;
    assets.mount_directory("system",
                           std::filesystem::path(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) / "system");
    const std::uint32_t white_pixel = 0xffffffffu;
    const auto white = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                                             bgfx::copy(&white_pixel, sizeof(white_pixel)));
    {
        BgfxShaderLoader loader(assets);
        const auto program = loader.load_system_program(SystemShader::Quad);
        REQUIRE(bgfx::isValid(program));
        BgfxShaderProgramCache programs(assets);
        BgfxMaterialBinder binder(assets, programs, white, white);
        const std::string variant = programs.active_variant();
        const auto* preset = material_preset_contract("engine-2d");
        REQUIRE(preset != nullptr);
        const auto stage = [&](const std::string& suffix) {
            return R"({"compiled":{")" + variant + R"(":{"runtimePath":"system:/shaders/bgfx/)" +
                   variant + "/quad." + suffix + R"(.bin"}}})";
        };
        const auto parsed = parse_shader_material_project_json(
            R"({"schema":"noveltea.shader-materials","shaders":{"lut":{"interface_contract":")" +
            std::string(preset->contract_identity) + R"(","interface_fingerprint":")" +
            std::string(preset->contract_fingerprint) + R"(","stages":{"vertex":)" + stage("vs") +
            R"(,"fragment":)" + stage("fs") + R"(},"uniforms":{
              "u_curve":{"type":"curve","default":[{"t":0,"value":0,"mode":"linear"}]},
              "u_ramp":{"type":"gradient","default":[{"t":0,"rgba":[1,0,0,1]}]}},
              "samplers":{},"roles":["engine-2d"],
              "role_bindings":{"engine-2d":{"vertex":"lut","fragment":"lut"}}}},
              "materials":{"lut":{"role":"engine-2d","shader":"lut","textures":{},"uniforms":{
              "u_curve":[{"t":0,"value":2,"mode":"smooth"},{"t":1,"value":6,"mode":"linear"}]}}}})");
        for (const auto& diagnostic : parsed.diagnostics)
            UNSCOPED_INFO(diagnostic.message);
        REQUIRE(parsed.project);

        const auto bind = [&](std::span<const MaterialUniformOverride> overrides) {
            PreparedMaterialBindings prepared;
            std::vector<ShaderProgramDiagnostic> diagnostics;
            const auto bound =
                binder.bind_system_material(*parsed.project, MaterialId("lut"), program,
                                            {.role = ShaderRole::Engine2D,
                                             .occurrence_uniform_overrides = overrides,
                                             .prepared = &prepared},
                                            &diagnostics);
            for (const auto& diagnostic : diagnostics)
                UNSCOPED_INFO(diagnostic.message);
            REQUIRE(bound.ok);
            return prepared;
        };
        const auto first = bind({});
        const auto repeated = bind({});
        const std::array overrides{MaterialUniformOverride{
            "u_curve", ShaderUniformValue{core::MaterialCurveValue{{{0.0, 9.0}, {1.0, 3.0}}}}}};
        const auto overridden = bind(overrides);

        const auto strip =
            std::ranges::find(first.samplers, 12, &PreparedMaterialBindings::Sampler::stage);
        REQUIRE(strip != first.samplers.end());
        CHECK(strip->flags == (BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP));
        REQUIRE(first.parameter_lut);
        CHECK(strip->texture.idx == first.parameter_lut->texture.idx);
        CHECK(first.parameter_lut == repeated.parameter_lut);
        CHECK(first.parameter_lut != overridden.parameter_lut);
        const auto uniform = [](const PreparedMaterialBindings& prepared, std::string_view name) {
            for (const auto& item : prepared.uniforms) {
                bgfx::UniformInfo info{};
                bgfx::getUniformInfo(item.handle, info);
                if (std::string_view(info.name) == name)
                    return item.value;
            }
            return std::array<float, 4>{};
        };
        CHECK(uniform(first, "u_curve") == std::array<float, 4>{0.25f, 2.0f, 6.0f, 1.0f});
        CHECK(uniform(first, "u_ramp") == std::array<float, 4>{0.75f, 0.0f, 1.0f, 1.0f});
        CHECK(uniform(overridden, "u_curve") == std::array<float, 4>{0.25f, 3.0f, 9.0f, 1.0f});
    }
    bgfx::destroy(white);
    host.shutdown();
}
