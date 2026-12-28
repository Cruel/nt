#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/rich_text.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/material_codec.hpp"
#include "noveltea/render/material_contract.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>
#include <variant>

namespace {
using noveltea::MaterialDiagnosticCode;
using noveltea::ShaderMaterialProjectParseResult;

bool has_code(const ShaderMaterialProjectParseResult& result, MaterialDiagnosticCode code)
{
    for (const auto& diagnostic : result.diagnostics) {
        if (diagnostic.code == code)
            return true;
    }
    return false;
}

bool has_code(const noveltea::MaterialIdParseResult& result, MaterialDiagnosticCode code)
{
    for (const auto& diagnostic : result.diagnostics) {
        if (diagnostic.code == code)
            return true;
    }
    return false;
}

bool has_code(const noveltea::ShaderIdParseResult& result, MaterialDiagnosticCode code)
{
    for (const auto& diagnostic : result.diagnostics) {
        if (diagnostic.code == code)
            return true;
    }
    return false;
}

const noveltea::ShaderUniformDeclaration* find_uniform(const noveltea::ShaderDefinition& shader,
                                                       std::string_view name)
{
    for (const auto& uniform : shader.uniforms) {
        if (uniform.name == name)
            return &uniform;
    }
    return nullptr;
}

bool has_code(const std::vector<noveltea::MaterialDiagnostic>& diagnostics,
              MaterialDiagnosticCode code)
{
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.code == code)
            return true;
    }
    return false;
}

noveltea::ShaderMaterialProject active_text_override_project()
{
    noveltea::ShaderDefinition shader;
    shader.id = noveltea::ShaderId("text/effect_shader");
    shader.roles = {noveltea::ShaderRole::ActiveText};
    shader.uniforms = {
        {.name = "u_float", .type = noveltea::ShaderUniformType::Float},
        {.name = "u_vec2", .type = noveltea::ShaderUniformType::Vec2},
        {.name = "u_vec3", .type = noveltea::ShaderUniformType::Vec3},
        {.name = "u_vec4", .type = noveltea::ShaderUniformType::Vec4},
        {.name = "u_color", .type = noveltea::ShaderUniformType::Color},
        {.name = "u_int", .type = noveltea::ShaderUniformType::Int},
        {.name = "u_bool", .type = noveltea::ShaderUniformType::Bool},
        {.name = "u_time",
         .type = noveltea::ShaderUniformType::Float,
         .binding = noveltea::ShaderInputSemantic::EngineTime},
    };
    shader.samplers = {{.name = "s_textAtlas", .stage = 0}};

    noveltea::MaterialDefinition material;
    material.id = noveltea::MaterialId("text/effect");
    material.role = noveltea::ShaderRole::ActiveText;
    material.shader = shader.id;

    noveltea::ShaderDefinition wrong_shader;
    wrong_shader.id = noveltea::ShaderId("world/wrong_shader");
    wrong_shader.roles = {noveltea::ShaderRole::Engine2D};
    noveltea::MaterialDefinition wrong_material;
    wrong_material.id = noveltea::MaterialId("world/wrong");
    wrong_material.role = noveltea::ShaderRole::Engine2D;
    wrong_material.shader = wrong_shader.id;

    return {.shaders = {std::move(shader), std::move(wrong_shader)},
            .materials = {std::move(material), std::move(wrong_material)}};
}

const noveltea::MaterialUniformAssignment*
find_assignment(const noveltea::MaterialDefinition& material, std::string_view name)
{
    for (const auto& uniform : material.uniforms) {
        if (uniform.name == name)
            return &uniform;
    }
    return nullptr;
}
} // namespace

TEST_CASE("shader and material ids are schema ids")
{
    CHECK(noveltea::parse_shader_id("soft_noise").id->value() == "soft_noise");
    CHECK(noveltea::parse_shader_id("text/default").id->value() == "text/default");
    CHECK(noveltea::parse_material_id("ui/noise_panel").id->value() == "ui/noise_panel");

    for (const std::string_view id :
         {"", "/foo", "ui//foo", "project:/materials/foo", "ui/noise_panel.ntmat"}) {
        const auto material_id = noveltea::parse_material_id(id);
        CHECK_FALSE(material_id.ok());
        CHECK(has_code(material_id, MaterialDiagnosticCode::InvalidMaterialId));

        const auto shader_id = noveltea::parse_shader_id(id);
        CHECK_FALSE(shader_id.ok());
        CHECK(has_code(shader_id, MaterialDiagnosticCode::InvalidShaderId));
    }
}

TEST_CASE("project shader and material records parse")
{
    const auto result = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{
          "display_name":"Soft Noise",
          "interface_contract":"noveltea.material-preset:rmlui-decorator:1",
          "interface_fingerprint":"sha256:37a8c2c7376e6990f8eea88cb53906c7bad9fd470f8c062ffafbcda96362a98e",
          "stages":{
            "fragment":{
              "source":"project:/shaders/ui/soft_noise.fs.sc",
              "compiled":{
                "glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/soft_noise.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1},
                "essl-300":{"runtimePath":"project:/shaders/bgfx/essl-300/soft_noise.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}
              }
            }
          },
          "uniforms":{
            "u_amount":{"type":"float","default":0.25,"range":[0.0,1.0]},
            "u_tint":{"type":"color","default":[0.4,0.8,1.0,1.0]},
            "u_time":{"type":"float","binding":"engine.time"},
            "u_dims":{"type":"vec2","binding":"engine.paint_dimensions"},
            "u_world_scale":{"type":"vec2","binding":"engine.reference_to_world_raster_scale"},
            "u_raster_scale":{"type":"vec2","binding":"engine.context_logical_to_raster_scale"},
            "u_viewport_pixels":{"type":"vec2","binding":"engine.viewport_pixel_dimensions"},
            "u_rmlui_resolution":{"type":"float","binding":"rmlui.media_query_resolution"},
            "u_pointer":{"type":"vec2","binding":"engine.pointer_position"},
            "u_pointer_valid":{"type":"bool","binding":"engine.pointer_valid"}
          },
          "samplers":{"s_noise":{"type":"texture2d","stage":3,"binding":null}},
          "roles":["rmlui-decorator","engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{
        "ui/noise_panel":{
          "display_name":"Noise Panel",
          "role":"rmlui-decorator",
          "shader":"soft_noise",
          "uniforms":{"u_amount":0.5,"u_tint":{"r":1.0,"g":1.0,"b":1.0,"a":1.0}},
          "textures":{"s_noise":{"source":"project:/textures/noise.png","address":"clamp","filter":"linear","colorSpace":"linear","alphaInterpretation":"straight"}}
        },
        "world/water":{
          "role":"engine-2d",
          "shader":"soft_noise",
          "textures":{"s_noise":{"source":"project:/textures/water-noise.png","address":"clamp","filter":"linear","colorSpace":"linear","alphaInterpretation":"straight"}}
        }
      }
    })json");

    REQUIRE(result.ok());
    REQUIRE(result.project);

    const auto* shader =
        noveltea::find_shader(*result.project, *noveltea::parse_shader_id("soft_noise").id);
    REQUIRE(shader != nullptr);
    CHECK(shader->display_name == "Soft Noise");
    REQUIRE(shader->stages.size() == 1);
    CHECK(shader->stages[0].stage == noveltea::ShaderStage::Fragment);
    CHECK(shader->stages[0].compiled.size() == 2);
    CHECK(shader->roles.size() == 2);
    REQUIRE(find_uniform(*shader, "u_time") != nullptr);
    REQUIRE(find_uniform(*shader, "u_time")->binding);
    CHECK(*find_uniform(*shader, "u_time")->binding == noveltea::ShaderInputSemantic::EngineTime);
    REQUIRE(find_uniform(*shader, "u_dims")->binding);
    CHECK(*find_uniform(*shader, "u_dims")->binding ==
          noveltea::ShaderInputSemantic::EnginePaintDimensions);
    REQUIRE(find_uniform(*shader, "u_world_scale")->binding);
    CHECK(*find_uniform(*shader, "u_world_scale")->binding ==
          noveltea::ShaderInputSemantic::EngineReferenceToWorldRasterScale);
    REQUIRE(find_uniform(*shader, "u_raster_scale")->binding);
    CHECK(*find_uniform(*shader, "u_raster_scale")->binding ==
          noveltea::ShaderInputSemantic::EngineContextLogicalToRasterScale);
    REQUIRE(find_uniform(*shader, "u_viewport_pixels")->binding);
    CHECK(*find_uniform(*shader, "u_viewport_pixels")->binding ==
          noveltea::ShaderInputSemantic::EngineViewportPixelDimensions);
    REQUIRE(find_uniform(*shader, "u_rmlui_resolution")->binding);
    CHECK(*find_uniform(*shader, "u_rmlui_resolution")->binding ==
          noveltea::ShaderInputSemantic::RmlUiMediaQueryResolution);
    REQUIRE(find_uniform(*shader, "u_pointer")->binding);
    CHECK(*find_uniform(*shader, "u_pointer")->binding ==
          noveltea::ShaderInputSemantic::EnginePointerPosition);
    REQUIRE(find_uniform(*shader, "u_pointer_valid")->binding);
    CHECK(*find_uniform(*shader, "u_pointer_valid")->binding ==
          noveltea::ShaderInputSemantic::EnginePointerValid);

    const auto* material =
        noveltea::find_material(*result.project, *noveltea::parse_material_id("ui/noise_panel").id);
    REQUIRE(material != nullptr);
    CHECK(material->role == noveltea::ShaderRole::RmlUiDecorator);
    CHECK(material->shader.value() == "soft_noise");
    REQUIRE(find_assignment(*material, "u_amount") != nullptr);
    CHECK(std::holds_alternative<float>(find_assignment(*material, "u_amount")->value));

    const auto* world_material =
        noveltea::find_material(*result.project, *noveltea::parse_material_id("world/water").id);
    REQUIRE(world_material != nullptr);
    REQUIRE(world_material->textures.size() == 1);
    CHECK(world_material->textures[0].source == "project:/textures/water-noise.png");
}

TEST_CASE("Engine2D renderer sampler accepts source-less independent policy")
{
    const auto parsed = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "fx":{
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013",
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "samplers":{"s_texColor":{"type":"texture2d","stage":0,"binding":null}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{
        "panel":{
          "role":"engine-2d",
          "shader":"fx",
          "textures":{"s_texColor":{"address":"repeat","filter":"nearest"}}
        }
      }
    })json");

    REQUIRE(parsed.ok());
    REQUIRE(parsed.project);
    const auto* material =
        noveltea::find_material(*parsed.project, *noveltea::parse_material_id("panel").id);
    REQUIRE(material != nullptr);
    REQUIRE(material->textures.size() == 1);
    CHECK(material->textures[0].sampler == "s_texColor");
    CHECK(material->textures[0].source.empty());
    CHECK(material->textures[0].filtering == noveltea::MaterialTextureSampler::RepeatNearest);
    CHECK_FALSE(material->textures[0].inherit_filter);
}

namespace {
noveltea::ShaderMaterialProjectParseResult
parse_texture_slot(std::string_view role, std::string_view sampler, std::string_view texture)
{
    auto document = jsoncons::json::parse(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{"fx":{"stages":{"fragment":{"source":"project:/ok.fs.sc"}},"role_bindings":{}}},
      "materials":{"panel":{"shader":"fx"}}
    })json");
    auto& shader = document["shaders"]["fx"];
    const auto* preset = noveltea::material_preset_contract(
        role == "engine-3d" ? "engine-3d-pbr" : std::string_view{role});
    REQUIRE(preset != nullptr);
    shader["interface_contract"] = std::string(preset->contract_identity);
    shader["interface_fingerprint"] = std::string(preset->contract_fingerprint);
    shader["roles"] = jsoncons::json::array({std::string(role)});
    shader["samplers"][std::string(sampler)] =
        jsoncons::json::parse(R"({"type":"texture2d","stage":5,"binding":null})");
    document["materials"]["panel"]["role"] = std::string(role);
    document["materials"]["panel"]["textures"][std::string(sampler)] =
        jsoncons::json::parse(texture);
    return noveltea::parse_shader_material_project_json(document.to_string());
}
} // namespace

TEST_CASE("Material texture slots carry color space and alpha interpretation")
{
    const auto parsed =
        parse_texture_slot("engine-2d", "s_detail",
                           R"({"source":"project:/detail.png","address":"repeat","filter":"nearest",
            "colorSpace":"srgb","alphaInterpretation":"premultiplied"})");
    for (const auto& diagnostic : parsed.diagnostics)
        INFO(diagnostic.path << ": " << diagnostic.message);
    REQUIRE(parsed.project);
    const auto& texture = parsed.project->materials.front().textures.front();
    CHECK(texture.color_space == noveltea::TextureColorSpace::Srgb);
    CHECK(texture.alpha == noveltea::TextureAlphaInterpretation::Premultiplied);
    CHECK(texture.filtering == noveltea::MaterialTextureSampler::RepeatNearest);
}

TEST_CASE("Incompatible Material texture interpretations are rejected with their field")
{
    const auto rejects = [](std::string_view role, std::string_view sampler,
                            std::string_view texture, std::string_view field) {
        const auto parsed = parse_texture_slot(role, sampler, texture);
        INFO(role << " " << sampler << " " << texture);
        CHECK_FALSE(parsed.ok());
        CHECK(std::ranges::any_of(parsed.diagnostics, [&](const auto& diagnostic) {
            return diagnostic.path.ends_with("/" + std::string(field));
        }));
    };
    rejects("engine-2d", "s_detail",
            R"({"source":"project:/a.png","address":"clamp","filter":"linear"})", "colorSpace");
    rejects("engine-2d", "s_detail",
            R"({"source":"project:/a.png","address":"clamp","filter":"linear",
                "colorSpace":"gamma","alphaInterpretation":"straight"})",
            "colorSpace");
    rejects("engine-2d", "s_texColor",
            R"({"address":"clamp","filter":"linear","colorSpace":"srgb"})", "colorSpace");
    rejects("engine-3d", "s_normal",
            R"({"source":"project:/a.png","address":"clamp","filter":"linear",
                "colorSpace":"srgb","alphaInterpretation":"straight"})",
            "colorSpace");
    rejects("engine-3d", "s_detail",
            R"({"source":"project:/a.png","address":"clamp","filter":"linear",
                "colorSpace":"linear","alphaInterpretation":"premultiplied"})",
            "alphaInterpretation");
}

TEST_CASE("retired Material blend and draw-texture compatibility shapes are rejected")
{
    const auto authored_blend = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "fx":{"stages":{"fragment":{"source":"project:/ok.fs.sc"}},"roles":["engine-2d"],"role_bindings":{}}
      },
      "materials":{
        "bad":{"role":"engine-2d","shader":"fx","blend":"premultiplied-alpha"}
      }
    })json");
    CHECK(has_code(authored_blend, MaterialDiagnosticCode::UnsupportedBlendPolicy));

    const auto draw_texture_alias = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "fx":{
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "samplers":{"s_noise":{"type":"texture2d","stage":3,"binding":null}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{
        "bad":{"role":"engine-2d","shader":"fx","textures":{"s_noise":{"source":"$draw.texture","address":"clamp","filter":"linear","colorSpace":"linear","alphaInterpretation":"straight"}}}
      }
    })json");
    CHECK(has_code(draw_texture_alias, MaterialDiagnosticCode::InvalidTextureSource));

    const auto combined_sampler_policy = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "fx":{
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "samplers":{"s_noise":{"type":"texture2d","stage":3,"binding":null}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{
        "bad":{"role":"engine-2d","shader":"fx","textures":{"s_noise":{"source":"project:/noise.png","sampler":"repeat-nearest"}}}
      }
    })json");
    CHECK(has_code(combined_sampler_policy, MaterialDiagnosticCode::InvalidSchema));
}

TEST_CASE("duplicate RmlUi standard semantic aliases are rejected")
{
    const std::array<std::pair<std::string_view, std::string_view>, 5> aliases{{
        {"engine.context_logical_to_ui_raster_scale", "vec2"},
        {"engine.ui_media_query_resolution", "float"},
        {"rmlui.paint_dimensions", "vec2"},
        {"rmlui.context_logical_to_ui_raster_scale", "vec2"},
        {"rmlui.viewport_pixel_dimensions", "vec2"},
    }};

    for (const auto& [binding, type] : aliases) {
        const jsoncons::json document = jsoncons::json::object({
            {"schema", "noveltea.shader-materials"},
            {"shaders",
             jsoncons::json::object(
                 {{"legacy_alias",
                   jsoncons::json::object(
                       {{"stages", jsoncons::json::object(
                                       {{"fragment", jsoncons::json::object(
                                                         {{"source", "project:/ok.fs.sc"}})}})},
                        {"uniforms",
                         jsoncons::json::object(
                             {{"u_value",
                               jsoncons::json::object({{"type", type}, {"binding", binding}})}})},
                        {"roles", jsoncons::json::array({"rmlui-decorator"})},
                        {"role_bindings", jsoncons::json::object()}})}})},
            {"materials", jsoncons::json::object()},
        });
        CHECK(has_code(noveltea::parse_shader_material_project_json(
                           noveltea::core::json_access::dump(document)),
                       MaterialDiagnosticCode::UnknownInputBinding));
    }
}

TEST_CASE("ambiguous shader dpi bindings are rejected")
{
    const auto result = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "legacy_dpi":{
          "stages":{},
          "uniforms":{
            "u_engine_dpi":{"type":"float","binding":"engine.dpi_scale"},
            "u_rmlui_dpi":{"type":"float","binding":"rmlui.dpi_scale"}
          },
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{}
    })json");

    CHECK_FALSE(result.ok());
    CHECK(has_code(result, MaterialDiagnosticCode::UnknownInputBinding));
}

TEST_CASE("role bindings parse")
{
    const auto result = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{
          "interface_contract":"noveltea.material-preset:rmlui-decorator:1",
          "interface_fingerprint":"sha256:37a8c2c7376e6990f8eea88cb53906c7bad9fd470f8c062ffafbcda96362a98e",
          "stages":{"fragment":{"source":"project:/shaders/ui/soft_noise.fs.sc"}},
          "roles":["rmlui-decorator","engine-2d"],
          "role_bindings":{
            "rmlui-decorator":{"vertex":"rmlui_decorator_default","fragment":"soft_noise"},
            "engine-2d":{"vertex":"engine_2d_default","fragment":"soft_noise"}
          }
        }
      },
      "materials":{"ui/noise_panel":{"role":"rmlui-decorator","shader":"soft_noise"}}
    })json");

    REQUIRE(result.ok());
    REQUIRE(result.project);
    const auto* shader =
        noveltea::find_shader(*result.project, *noveltea::parse_shader_id("soft_noise").id);
    REQUIRE(shader != nullptr);
    CHECK(shader->roles.size() == 2);
    REQUIRE(shader->role_bindings.size() == 2);
    CHECK(shader->role_bindings[0].fragment_shader->value() == "soft_noise");
}

TEST_CASE("runtime shader roles reject noncanonical membership and binding shapes")
{
    const auto rejects = [](jsoncons::json roles, std::optional<jsoncons::json> bindings) {
        jsoncons::json shader = jsoncons::json::object({
            {"stages",
             jsoncons::json::object(
                 {{"fragment", jsoncons::json::object({{"source", "project:/ok.fs.sc"}})}})},
            {"roles", std::move(roles)},
        });
        if (bindings)
            shader["role_bindings"] = std::move(*bindings);
        const jsoncons::json document = jsoncons::json::object({
            {"schema", "noveltea.shader-materials"},
            {"shaders", jsoncons::json::object({{"soft_noise", std::move(shader)}})},
            {"materials", jsoncons::json::object()},
        });
        return !noveltea::parse_shader_material_project_json(
                    noveltea::core::json_access::dump(document))
                    .ok();
    };

    CHECK(rejects(jsoncons::json::object({{"engine-2d", jsoncons::json::object()}}),
                  jsoncons::json::object()));
    CHECK(rejects(jsoncons::json::array({"engine-2d"}), std::nullopt));
    CHECK(rejects(jsoncons::json::array({"engine-2d", "engine-2d"}), jsoncons::json::object()));
    CHECK(rejects(jsoncons::json::array({"engine-2d"}),
                  jsoncons::json::object(
                      {{"active-text", jsoncons::json::object({{"vertex", "soft_noise"}})}})));
    CHECK(rejects(jsoncons::json::array({"engine-2d"}),
                  jsoncons::json::object({{"engine-2d", jsoncons::json::object()}})));
    CHECK(rejects(jsoncons::json::array({"engine-2d"}),
                  jsoncons::json::object(
                      {{"engine-2d", jsoncons::json::object({{"vertex", "bad.shader"}})}})));
    CHECK(rejects(jsoncons::json::array({"engine-2d"}),
                  jsoncons::json::object(
                      {{"engine-2d", jsoncons::json::object({{"geometry", "soft_noise"}})}})));
}

TEST_CASE("parser reports schema and shader diagnostics")
{
    CHECK(has_code(noveltea::parse_shader_material_project_json("{}"),
                   MaterialDiagnosticCode::MissingRequiredField));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({"schema":"wrong"})json"),
                   MaterialDiagnosticCode::InvalidSchema));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({)json"),
                   MaterialDiagnosticCode::InvalidJson));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "bad.shader":{"stages":{"fragment":{"source":"project:/ok.fs.sc"}},"roles":["engine-2d"],"role_bindings":{}}
      }
    })json"),
                   MaterialDiagnosticCode::InvalidShaderId));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{"stages":{"fragment":{"source":"project://bad.fs.sc"}},"roles":["engine-2d"],"role_bindings":{}}
      }
    })json"),
                   MaterialDiagnosticCode::InvalidShaderSourceRef));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{
          "stages":{"fragment":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/soft_noise.vs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      }
    })json"),
                   MaterialDiagnosticCode::InvalidCompiledBinaryRef));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "uniforms":{"amount":{"type":"float"}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      }
    })json"),
                   MaterialDiagnosticCode::InvalidUniformDeclaration));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "uniforms":{"u_time":{"type":"float","binding":"runtime.clock"}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      }
    })json"),
                   MaterialDiagnosticCode::UnknownInputBinding));
}

TEST_CASE("runtime shader compiled outputs reject every noncanonical shape")
{
    const auto rejects = [](jsoncons::json output) {
        jsoncons::json document = jsoncons::json::object({
            {"schema", "noveltea.shader-materials"},
            {"shaders",
             jsoncons::json::object(
                 {{"soft_noise",
                   jsoncons::json::object({
                       {"stages",
                        jsoncons::json::object(
                            {{"fragment",
                              jsoncons::json::object(
                                  {{"compiled", jsoncons::json::object(
                                                    {{"glsl-330", std::move(output)}})}})}})},
                       {"roles", jsoncons::json::array({"engine-2d"})},
                       {"role_bindings", jsoncons::json::object()},
                   })}})},
            {"materials", jsoncons::json::object()},
        });
        return has_code(noveltea::parse_shader_material_project_json(
                            noveltea::core::json_access::dump(document)),
                        MaterialDiagnosticCode::InvalidCompiledBinaryRef);
    };

    const auto valid = jsoncons::json(jsoncons::json::object({
        {"runtimePath", "project:/shaders/bgfx/glsl-330/soft_noise.fs.bin"},
        {"byteHash", "sha256:0000000000000000000000000000000000000000000000000000000000000000"},
        {"byteSize", 1},
    }));
    CHECK(rejects("project:/shaders/bgfx/glsl-330/soft_noise.fs.bin"));
    auto partial = valid;
    partial.erase("byteHash");
    CHECK(rejects(partial));
    auto extra = valid;
    extra["compileInputFingerprint"] =
        "sha256:0000000000000000000000000000000000000000000000000000000000000000";
    CHECK(rejects(extra));
    auto namespace_less = valid;
    namespace_less["runtimePath"] = "shaders/bgfx/glsl-330/soft_noise.fs.bin";
    CHECK(rejects(namespace_less));
    auto invalid_hash = valid;
    invalid_hash["byteHash"] = "sha256:not-a-hash";
    CHECK(rejects(invalid_hash));
    auto invalid_size = valid;
    invalid_size["byteSize"] = -1;
    CHECK(rejects(invalid_size));
}

TEST_CASE("material validation reports refs values and roles")
{
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{"soft_noise":{"stages":{"fragment":{"source":"project:/ok.fs.sc"}},"roles":["engine-2d"],"role_bindings":{}}},
      "materials":{"bad":{"role":"engine-2d","shader":"missing"}}
    })json"),
                   MaterialDiagnosticCode::UnknownShaderRef));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{"soft_noise":{"stages":{"fragment":{"source":"project:/ok.fs.sc"}},"roles":["engine-2d"],"role_bindings":{}}},
      "materials":{"bad":{"role":"rmlui-decorator","shader":"soft_noise"}}
    })json"),
                   MaterialDiagnosticCode::IncompatibleShaderRole));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "uniforms":{"u_amount":{"type":"float"}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{
        "bad":{"role":"engine-2d","shader":"soft_noise","uniforms":{"u_amount":"bad"}}
      }
    })json"),
                   MaterialDiagnosticCode::InvalidUniformValue));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "uniforms":{"u_amount":{"type":"float"}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{
        "bad":{"role":"engine-2d","shader":"soft_noise","uniforms":{"u_missing":1.0}}
      }
    })json"),
                   MaterialDiagnosticCode::UndeclaredUniform));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013",
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "samplers":{"s_noise":{"type":"texture2d","stage":3,"binding":null}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{
        "bad":{"role":"engine-2d","shader":"soft_noise","textures":{"s_noise":{"source":"project://bad.png","address":"clamp","filter":"linear","colorSpace":"linear","alphaInterpretation":"straight"}}}
      }
    })json"),
                   MaterialDiagnosticCode::InvalidTextureSource));
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "soft_noise":{
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013",
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "samplers":{"s_noise":{"type":"texture2d","stage":3,"binding":null}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{
        "bad":{
          "role":"engine-2d",
          "shader":"soft_noise",
          "textures":{"s_missing":{"source":"project:/textures/noise.png","address":"clamp","filter":"linear","colorSpace":"linear","alphaInterpretation":"straight"}}
        }
      }
    })json"),
                   MaterialDiagnosticCode::UndeclaredSampler));
}

TEST_CASE("runtime Material manifest integers preserve the exact Shader range")
{
    const auto document_for = [](std::int64_t value) {
        return jsoncons::json(jsoncons::json::object({
            {"schema", "noveltea.shader-materials"},
            {"shaders",
             jsoncons::json::object(
                 {{"indexed",
                   jsoncons::json::object(
                       {{"stages",
                         jsoncons::json::object(
                             {{"fragment",
                               jsoncons::json::object({{"source", "project:/indexed.fs.sc"}})}})},
                        {"uniforms", jsoncons::json::object(
                                         {{"u_index", jsoncons::json::object({{"type", "int"}})}})},
                        {"roles", jsoncons::json::array({"engine-2d"})},
                        {"role_bindings", jsoncons::json::object()}})}})},
            {"materials",
             jsoncons::json::object(
                 {{"indexed", jsoncons::json::object(
                                  {{"role", "engine-2d"},
                                   {"shader", "indexed"},
                                   {"uniforms", jsoncons::json::object({{"u_index", value}})}})}})},
        }));
    };

    CHECK_FALSE(
        has_code(noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
                     document_for(noveltea::core::compiled::material_int_exact_limit))),
                 MaterialDiagnosticCode::InvalidUniformValue));
    CHECK_FALSE(
        has_code(noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
                     document_for(-noveltea::core::compiled::material_int_exact_limit))),
                 MaterialDiagnosticCode::InvalidUniformValue));
    CHECK(has_code(noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
                       document_for(noveltea::core::compiled::material_int_exact_limit + 1))),
                   MaterialDiagnosticCode::InvalidUniformValue));
    CHECK(has_code(noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
                       document_for(-noveltea::core::compiled::material_int_exact_limit - 1))),
                   MaterialDiagnosticCode::InvalidUniformValue));
}

TEST_CASE("postprocess scope belongs to the effect occurrence and source texture is renderer-owned")
{
    const auto parsed = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "fx":{
          "interface_contract":"noveltea.material-preset:postprocess-tint:1",
          "interface_fingerprint":"sha256:ce60650020e025de9f92f131f05782eeba1c2f9754d9132009cc2f8d9e98a875",
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "samplers":{"s_texColor":{"type":"texture2d","stage":0,"binding":null}},
          "roles":["postprocess"],
          "role_bindings":{}
        }
      },
      "materials":{
        "grade":{"role":"postprocess","shader":"fx"}
      }
    })json");
    REQUIRE(parsed.ok());
    REQUIRE(parsed.project);
    const auto grade_id = noveltea::parse_material_id("grade");
    REQUIRE(grade_id.id);
    const auto* grade = noveltea::find_material(*parsed.project, *grade_id.id);
    REQUIRE(grade != nullptr);
    CHECK(grade->textures.empty());

    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "fx":{"stages":{"fragment":{"source":"project:/ok.fs.sc"}},"roles":["postprocess"],"role_bindings":{}}
      },
      "materials":{
        "bad":{"role":"postprocess","postprocess_scope":"world","shader":"fx"}
      }
    })json"),
                   MaterialDiagnosticCode::InvalidPostprocessScope));

    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "fx":{
          "interface_contract":"noveltea.material-preset:postprocess-tint:1",
          "interface_fingerprint":"sha256:ce60650020e025de9f92f131f05782eeba1c2f9754d9132009cc2f8d9e98a875",
          "stages":{"fragment":{"source":"project:/ok.fs.sc"}},
          "samplers":{"s_texColor":{"type":"texture2d","stage":0,"binding":null}},
          "roles":["postprocess"],
          "role_bindings":{}
        }
      },
      "materials":{
        "bad":{
          "role":"postprocess",
          "shader":"fx",
          "textures":{"s_texColor":{"source":"project:/textures/source.png","address":"clamp","filter":"linear","colorSpace":"linear","alphaInterpretation":"straight"}}
        }
      }
    })json"),
                   MaterialDiagnosticCode::InvalidTextureSource));

    const auto* role = noveltea::material_role_contract("postprocess");
    REQUIRE(role != nullptr);
    REQUIRE(role->samplers.size() == 1);
    CHECK(role->samplers[0].name == "s_texColor");
    CHECK(role->samplers[0].semantic == "engine.postprocess_source");
    CHECK(role->samplers[0].stage == 0);
    CHECK(role->samplers[0].source_ownership == "renderer");
    CHECK(role->pipeline_state.blend == "replace");
    CHECK(role->pipeline_state.output_alpha == "premultiplied");
}

TEST_CASE("remaining deferred roles and fallback records are explicit")
{
    CHECK(has_code(noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "fx":{"stages":{"fragment":{"source":"project:/ok.fs.sc"}},"roles":["rmlui-filter"],"role_bindings":{}}
      }
    })json"),
                   MaterialDiagnosticCode::DeferredShaderRole));

    const auto engine_fallback = noveltea::make_engine_2d_fallback_material();
    CHECK(engine_fallback.fallback);
    CHECK(engine_fallback.id.value() == "system/fallback/engine_2d_error");
    CHECK(engine_fallback.role == noveltea::ShaderRole::Engine2D);

    const auto rmlui_fallback = noveltea::make_rmlui_decorator_fallback_material();
    CHECK(rmlui_fallback.fallback);
    CHECK(rmlui_fallback.id.value() == "system/fallback/rmlui_decorator_error");
    CHECK(rmlui_fallback.role == noveltea::ShaderRole::RmlUiDecorator);
}

TEST_CASE("RmlUi decorator contract owns transforms texture sampling and premultiplied composition")
{
    const auto* role = noveltea::material_role_contract("rmlui-decorator");
    REQUIRE(role != nullptr);
    REQUIRE(role->renderer_uniforms.size() == 3);
    CHECK(role->renderer_uniforms[0].name == "u_projection");
    CHECK(role->renderer_uniforms[0].semantic == "rmlui.projection");
    CHECK(role->renderer_uniforms[1].name == "u_transform");
    CHECK(role->renderer_uniforms[1].semantic == "rmlui.transform");
    CHECK(role->renderer_uniforms[2].name == "u_translate");
    CHECK(role->renderer_uniforms[2].semantic == "rmlui.translation");
    REQUIRE(role->samplers.size() == 1);
    CHECK(role->samplers[0].name == "s_texColor");
    CHECK(role->samplers[0].semantic == "rmlui.decorator_texture");
    CHECK(role->samplers[0].stage == 0);
    CHECK(role->samplers[0].source_ownership == "renderer");
    REQUIRE(role->samplers[0].address_policy.count == 1);
    CHECK(role->samplers[0].address_policy.values[0] == "clamp");
    REQUIRE(role->samplers[0].filter_policy.count == 1);
    CHECK(role->samplers[0].filter_policy.values[0] == "linear");
    CHECK(role->pipeline_state.blend == "premultiplied-alpha");
    CHECK(role->pipeline_state.output_alpha == "premultiplied");
}

TEST_CASE("RmlUi decorator renderer texture cannot be authored")
{
    const auto parsed = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "ui/decorator":{
          "interface_contract":"noveltea.material-preset:rmlui-decorator:1",
          "interface_fingerprint":"sha256:37a8c2c7376e6990f8eea88cb53906c7bad9fd470f8c062ffafbcda96362a98e",
          "stages":{"fragment":{"source":"project:/decorator.fs.sc"}},
          "samplers":{"s_texColor":{"type":"texture2d","stage":0,"binding":null}},
          "roles":["rmlui-decorator"],
          "role_bindings":{}
        }
      },
      "materials":{
        "ui/panel":{
          "role":"rmlui-decorator",
          "shader":"ui/decorator",
          "textures":{"s_texColor":{"source":"project:/textures/panel.png","address":"clamp","filter":"linear","colorSpace":"linear","alphaInterpretation":"straight"}}
        }
      }
    })json");

    CHECK_FALSE(parsed.ok());
    CHECK(has_code(parsed, MaterialDiagnosticCode::InvalidTextureSource));
}

TEST_CASE("Material contract registry exposes stable V1 identities and renderer-owned inputs")
{
    const auto roles = noveltea::material_role_contracts();
    const auto presets = noveltea::material_preset_contracts();
    REQUIRE(roles.size() == 10);
    REQUIRE(presets.size() == 28);

    const auto* transition_role = noveltea::material_role_contract("transition");
    REQUIRE(transition_role != nullptr);
    REQUIRE(transition_role->samplers.size() == 3);
    CHECK(transition_role->samplers[0].name == "s_source");
    CHECK(transition_role->samplers[0].stage == 0);
    CHECK(transition_role->samplers[0].source_ownership == "renderer");
    CHECK(transition_role->samplers[1].name == "s_target");
    CHECK(transition_role->samplers[1].stage == 1);
    CHECK(transition_role->samplers[1].source_ownership == "renderer");
    CHECK(transition_role->samplers[2].stage == 2);
    CHECK(transition_role->samplers[2].source_ownership == "author");

    const auto* engine_role = noveltea::material_role_contract("engine-2d");
    REQUIRE(engine_role != nullptr);
    REQUIRE(engine_role->samplers.size() == 4);
    CHECK(engine_role->samplers[0].name == "s_texColor");
    CHECK(engine_role->samplers[0].semantic == "engine.draw_texture");
    CHECK(engine_role->samplers[0].stage == 0);
    CHECK(engine_role->samplers[0].source_ownership == "renderer");
    constexpr std::array<std::pair<std::string_view, std::uint8_t>, 3> reserved{
        {{"s_videoAlpha", 13}, {"s_visualMask", 14}, {"s_deformWeights", 15}}};
    for (std::size_t i = 0; i < reserved.size(); ++i) {
        CHECK(engine_role->samplers[i + 1].name == reserved[i].first);
        CHECK(engine_role->samplers[i + 1].stage == reserved[i].second);
        CHECK(engine_role->samplers[i + 1].source_ownership == "renderer");
    }

    const auto* active_text_role = noveltea::material_role_contract("active-text");
    REQUIRE(active_text_role != nullptr);
    REQUIRE(active_text_role->attributes.size() == 5);
    CHECK(active_text_role->attributes[0].physical_type == "vec3");
    CHECK(active_text_role->attributes[3].name == "a_texcoord1");
    CHECK(active_text_role->attributes[4].name == "a_texcoord2");
    REQUIRE(active_text_role->varyings.size() == 4);
    REQUIRE(active_text_role->renderer_uniforms.size() == 4);
    REQUIRE(active_text_role->samplers.size() == 1);
    CHECK(active_text_role->samplers[0].name == "s_textAtlas");
    CHECK(active_text_role->samplers[0].semantic == "engine.glyph_atlas");
    CHECK(active_text_role->samplers[0].stage == 0);
    CHECK(active_text_role->samplers[0].source_ownership == "renderer");
    CHECK(active_text_role->samplers[0].observation == "r8-hybrid-coverage-sdf");
    REQUIRE(active_text_role->samplers[0].address_policy.count == 1);
    CHECK(active_text_role->samplers[0].address_policy.values[0] == "clamp");
    REQUIRE(active_text_role->samplers[0].filter_policy.count == 1);
    CHECK(active_text_role->samplers[0].filter_policy.values[0] == "linear");

    const auto* engine_preset = noveltea::material_preset_contract("engine-2d");
    REQUIRE(engine_preset != nullptr);
    CHECK(engine_preset->contract_identity == "noveltea.material-preset:engine-2d:1");
    CHECK(engine_preset->contract_fingerprint.starts_with("sha256:"));
    CHECK(engine_preset->contract_fingerprint.size() == 71);
    CHECK(engine_preset->default_parameters_json == "{}");
    CHECK(engine_role->pipeline_state.blend == "premultiplied-alpha");
    CHECK(engine_role->pipeline_state.output_alpha == "premultiplied");
    CHECK(noveltea::material_contract_fingerprint_algorithm() == "sha256");
    CHECK(noveltea::material_contract_fingerprint_encoding() == "canonical-json-v1");
}

TEST_CASE("Engine3D runtime material metadata enforces fixed ownership and pipeline fields")
{
    using namespace noveltea;
    auto document = noveltea::core::json_access::parse(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "model":{
          "stages":{},
          "uniforms":{},
          "samplers":{"s_baseColor":{"type":"texture2d","stage":0,"binding":null}},
          "roles":["engine-3d"],
          "role_bindings":{}
        }
      },
      "materials":{"model":{"role":"engine-3d","shader":"model",
                            "alphaMode":"mask","alphaCutoff":0.25,"doubleSided":true}}
    })json")
                        .value();
    const auto* preset = material_preset_contract("engine-3d-unlit");
    REQUIRE(preset);
    auto& shader = document["shaders"]["model"];
    shader["interface_contract"] = preset->contract_identity;
    shader["interface_fingerprint"] = preset->contract_fingerprint;
    const auto parsed =
        parse_shader_material_project_json(noveltea::core::json_access::dump(document));
    REQUIRE(parsed.ok());
    REQUIRE(parsed.project->materials.size() == 1);
    CHECK(parsed.project->materials.front().alpha_mode == MaterialAlphaMode::Mask);
    CHECK(parsed.project->materials.front().alpha_cutoff == 0.25f);
    CHECK(parsed.project->materials.front().double_sided);
    SECTION("rejects out-of-range and occupied sampler stages")
    {
        shader["samplers"]["s_custom"] =
            jsoncons::json::object({{"type", "texture2d"}, {"stage", 15}, {"binding", nullptr}});
        CHECK_FALSE(
            parse_shader_material_project_json(noveltea::core::json_access::dump(document)).ok());
        shader["samplers"]["s_custom"]["stage"] = 12;
        CHECK_FALSE(
            parse_shader_material_project_json(noveltea::core::json_access::dump(document)).ok());
        shader["samplers"]["s_custom"]["stage"] = 5;
        CHECK(parse_shader_material_project_json(noveltea::core::json_access::dump(document)).ok());
    }
    SECTION("rejects disabled samplers and authored renderer uniforms")
    {
        shader["samplers"]["s_shadowMap0"] =
            jsoncons::json::object({{"type", "texture2d"}, {"stage", 12}, {"binding", nullptr}});
        CHECK_FALSE(
            parse_shader_material_project_json(noveltea::core::json_access::dump(document)).ok());
        shader["samplers"].erase("s_shadowMap0");
        shader["uniforms"]["u_worldTransform"] = jsoncons::json::object(
            {{"type", "vec4"}, {"default", jsoncons::json::array({1, 1, 1, 1})}});
        CHECK_FALSE(
            parse_shader_material_project_json(noveltea::core::json_access::dump(document)).ok());
    }
    SECTION("rejects pipeline fields on 2D materials")
    {
        const auto* engine2d = material_preset_contract("engine-2d");
        REQUIRE(engine2d);
        shader["interface_contract"] = engine2d->contract_identity;
        shader["interface_fingerprint"] = engine2d->contract_fingerprint;
        shader["roles"] = jsoncons::json::array({"engine-2d"});
        shader["samplers"] = jsoncons::json::object();
        document["materials"]["model"]["role"] = "engine-2d";
        CHECK_FALSE(
            parse_shader_material_project_json(noveltea::core::json_access::dump(document)).ok());
    }
}

TEST_CASE("packaged shader contract fingerprints must match the runtime registry")
{
    auto document = noveltea::core::json_access::parse(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "quad":{
          "display_name":"Quad",
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013",
          "stages":{},
          "uniforms":{},
          "samplers":{},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{}
    })json")
                        .value();

    CHECK(noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(document))
              .ok());

    document["shaders"]["quad"]["interface_fingerprint"] =
        "sha256:0000000000000000000000000000000000000000000000000000000000000000";
    const auto stale =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(document));
    CHECK_FALSE(stale.ok());
    CHECK(has_code(stale, MaterialDiagnosticCode::InvalidSchema));

    document["shaders"]["quad"]["interface_fingerprint"] = "";
    const auto empty_fingerprint =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(document));
    CHECK_FALSE(empty_fingerprint.ok());
    CHECK(has_code(empty_fingerprint, MaterialDiagnosticCode::MissingRequiredField));

    document["shaders"]["quad"]["interface_fingerprint"] =
        "sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013";
    document["shaders"]["quad"]["interface_contract"] = "";
    const auto empty_contract =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(document));
    CHECK_FALSE(empty_contract.ok());
    CHECK(has_code(empty_contract, MaterialDiagnosticCode::MissingRequiredField));

    document["shaders"]["quad"]["interface_contract"] = "noveltea.material-preset:engine-2d:1";
    document["shaders"]["quad"]["interface_fingerprint"] = "sha256:ABC";
    const auto malformed_fingerprint =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(document));
    CHECK_FALSE(malformed_fingerprint.ok());
    CHECK(has_code(malformed_fingerprint, MaterialDiagnosticCode::InvalidSchema));
}

TEST_CASE("hotspot Materials use contract-owned samplers and premultiplied composition")
{
    const auto* role = noveltea::material_role_contract("hotspot-overlay");
    const auto* alpha = noveltea::material_preset_contract("hotspot-overlay-alpha");
    const auto* custom = noveltea::material_preset_contract("hotspot-overlay-custom");
    REQUIRE(role != nullptr);
    REQUIRE(alpha != nullptr);
    REQUIRE(custom != nullptr);
    REQUIRE(role->samplers.size() == 2);
    CHECK(role->samplers[0].semantic == "engine.hotspot_image");
    CHECK(role->samplers[0].stage == 0);
    CHECK(role->samplers[0].source_ownership == "renderer");
    REQUIRE(role->samplers[0].address_policy.count == 1);
    CHECK(role->samplers[0].address_policy.values[0] == "clamp");
    REQUIRE(role->samplers[0].filter_policy.count == 1);
    CHECK(role->samplers[0].filter_policy.values[0] == "inherit");
    CHECK(role->samplers[1].semantic == "engine.hotspot_mask");
    CHECK(role->samplers[1].stage == 1);
    CHECK(role->samplers[1].source_ownership == "renderer");
    REQUIRE(role->samplers[1].address_policy.count == 1);
    CHECK(role->samplers[1].address_policy.values[0] == "clamp");
    REQUIRE(role->samplers[1].filter_policy.count == 1);
    CHECK(role->samplers[1].filter_policy.values[0] == "nearest");
    CHECK(role->pipeline_state.blend == "premultiplied-alpha");
    CHECK(role->pipeline_state.output_alpha == "premultiplied");

    REQUIRE(alpha->sampler_capabilities.size() == 2);
    CHECK(alpha->sampler_capabilities[0].slot == "s_hotspotImage");
    CHECK(alpha->sampler_capabilities[0].state == "required");
    CHECK(alpha->sampler_capabilities[1].slot == "s_hotspotMask");
    CHECK(alpha->sampler_capabilities[1].state == "disabled");
    REQUIRE(custom->sampler_capabilities.size() == 2);
    CHECK(custom->sampler_capabilities[0].state == "required");
    CHECK(custom->sampler_capabilities[1].state == "required");

    const auto project = noveltea::make_builtin_hotspot_material_project();
    REQUIRE(project.shaders.size() == 2);
    REQUIRE(project.materials.size() == 2);
    CHECK(project.materials[0].fallback);
    CHECK(project.materials[1].fallback);
    CHECK(project.materials[0].textures.empty());
    CHECK(project.materials[1].textures.empty());
}

TEST_CASE("ActiveText Material occurrence overrides resolve and canonicalize typed values")
{
    auto project = active_text_override_project();
    auto document = noveltea::core::parse_rich_text(
        "[fx=text/effect u_vec3=1,2,3 u_bool=true u_float=1.5 u_int=-4 "
        "u_color=#ff008080 u_vec4=4,3,2,1 u_vec2=9,8]typed[/fx]");
    REQUIRE(document.diagnostics.empty());

    const auto diagnostics = noveltea::resolve_active_text_material_occurrences(project, document);
    REQUIRE(diagnostics.empty());
    const auto run = std::find_if(document.runs.begin(), document.runs.end(),
                                  [](const auto& value) { return value.text == "typed"; });
    REQUIRE(run != document.runs.end());
    const auto& overrides = run->style.material_overrides;
    REQUIRE(overrides.size() == 7u);
    CHECK(overrides[0].name == "u_bool");
    CHECK(std::get<bool>(overrides[0].value));
    CHECK(overrides[1].name == "u_color");
    const auto color = std::get<noveltea::core::RichTextMaterialColor>(overrides[1].value);
    CHECK(color.r == 1.0f);
    CHECK(color.g == 0.0f);
    CHECK(color.b == Catch::Approx(128.0f / 255.0f));
    CHECK(color.a == Catch::Approx(128.0f / 255.0f));
    CHECK(overrides[2].name == "u_float");
    CHECK(std::get<float>(overrides[2].value) == Catch::Approx(1.5f));
    CHECK(overrides[3].name == "u_int");
    CHECK(std::get<int>(overrides[3].value) == -4);
    CHECK(overrides[4].name == "u_vec2");
    CHECK(std::get<std::array<float, 2>>(overrides[4].value) == std::array<float, 2>{9.0f, 8.0f});
    CHECK(overrides[5].name == "u_vec3");
    CHECK(std::get<std::array<float, 3>>(overrides[5].value) ==
          std::array<float, 3>{1.0f, 2.0f, 3.0f});
    CHECK(overrides[6].name == "u_vec4");
}

TEST_CASE("ActiveText Material occurrence resolver rejects non-authorable inputs")
{
    auto project = active_text_override_project();

    SECTION("unknown parameter")
    {
        auto document = noveltea::core::parse_rich_text("[fx=text/effect u_missing=1]x[/fx]");
        const auto diagnostics =
            noveltea::resolve_active_text_material_occurrences(project, document);
        CHECK(has_code(diagnostics, MaterialDiagnosticCode::UndeclaredUniform));
    }
    SECTION("renderer semantic uniform")
    {
        auto document = noveltea::core::parse_rich_text("[fx=text/effect u_time=1]x[/fx]");
        const auto diagnostics =
            noveltea::resolve_active_text_material_occurrences(project, document);
        CHECK(has_code(diagnostics, MaterialDiagnosticCode::RendererOwnedOverride));
    }
    SECTION("sampler")
    {
        auto document =
            noveltea::core::parse_rich_text("[fx=text/effect s_textAtlas=anything]x[/fx]");
        const auto diagnostics =
            noveltea::resolve_active_text_material_occurrences(project, document);
        CHECK(has_code(diagnostics, MaterialDiagnosticCode::InvalidMaterialOverride));
    }
    SECTION("malformed typed value")
    {
        auto document = noveltea::core::parse_rich_text("[fx=text/effect u_bool=1]x[/fx]");
        const auto diagnostics =
            noveltea::resolve_active_text_material_occurrences(project, document);
        CHECK(has_code(diagnostics, MaterialDiagnosticCode::InvalidMaterialOverride));
    }
    SECTION("wrong role")
    {
        auto document = noveltea::core::parse_rich_text("[fx=world/wrong]x[/fx]");
        const auto diagnostics =
            noveltea::resolve_active_text_material_occurrences(project, document);
        CHECK(has_code(diagnostics, MaterialDiagnosticCode::IncompatibleShaderRole));
    }
}

TEST_CASE("material documents reject authored sources for contract-owned hotspot samplers")
{
    const auto parsed = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "hotspot/test":{
          "interface_contract":"noveltea.material-preset:hotspot-overlay-alpha:1",
          "interface_fingerprint":"sha256:7c171e541dbad21afd516d21d0028999ebf0c58e13ffd534fcdc880316ca2513",
          "stages":{"fragment":{"source":"project:/hotspot.fs.sc"}},
          "samplers":{"s_hotspotImage":{"type":"texture2d","stage":0,"binding":null}},
          "roles":["hotspot-overlay"],
          "role_bindings":{}
        }
      },
      "materials":{
        "hotspot/test":{
          "role":"hotspot-overlay",
          "shader":"hotspot/test",
          "textures":{"s_hotspotImage":{"source":"project:/image.png","address":"clamp","filter":"inherit","colorSpace":"linear","alphaInterpretation":"straight"}}
        }
      }
    })json");
    CHECK_FALSE(parsed.ok());
    CHECK(has_code(parsed, MaterialDiagnosticCode::InvalidTextureSource));
}

TEST_CASE("material documents decode scene shaderOutput and reject renderer-owned u_outputPipeline "
          "overrides")
{
    const auto* engine2d = noveltea::material_preset_contract("engine-2d");
    const auto* engine3d = noveltea::material_preset_contract("engine-3d-unlit");
    const auto* post = noveltea::material_preset_contract("postprocess-tint");
    REQUIRE(engine2d != nullptr);
    REQUIRE(engine3d != nullptr);
    REQUIRE(post != nullptr);

    const auto make_doc = [&](const noveltea::MaterialPresetContract& preset,
                              const std::string& role, bool custom_fragment,
                              std::optional<std::string> shader_output,
                              bool include_renderer_uniform) {
        jsoncons::json stage =
            custom_fragment
                ? jsoncons::json::object({{"source", "project:/shaders/custom.fs.sc"}})
                : jsoncons::json::object(
                      {{"compiled",
                        jsoncons::json::object(
                            {{"glsl-330",
                              jsoncons::json::object(
                                  {{"runtimePath",
                                    "system:/shaders/bgfx/glsl-330/quad.fs.bin"}})}})}});
        jsoncons::json uniforms = jsoncons::json::object();
        if (include_renderer_uniform)
            uniforms["u_outputPipeline"] = jsoncons::json::object({{"type", "vec4"}});
        jsoncons::json material =
            jsoncons::json::object({{"role", role}, {"shader", "mat_shader"}});
        if (shader_output)
            material["shaderOutput"] = *shader_output;
        return jsoncons::json::object(
            {{"schema", "noveltea.shader-materials"},
             {"shaders",
              jsoncons::json::object(
                  {{"mat_shader", jsoncons::json::object(
                                      {{"interface_contract", preset.contract_identity},
                                       {"interface_fingerprint", preset.contract_fingerprint},
                                       {"stages", jsoncons::json::object({{"fragment", stage}})},
                                       {"uniforms", uniforms},
                                       {"samplers", jsoncons::json::object()},
                                       {"roles", jsoncons::json::array({role})},
                                       {"role_bindings", jsoncons::json::object()}})}})},
             {"materials", jsoncons::json::object({{"mat", material}})}});
    };

    // Built-in Engine2D fragment defaults to sdr-and-linear-hdr; custom fragment defaults to sdr.
    const auto builtin_2d =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
            make_doc(*engine2d, "engine-2d", false, std::nullopt, false)));
    REQUIRE(builtin_2d.ok());
    CHECK(builtin_2d.project->materials.front().shader_output ==
          noveltea::MaterialShaderOutput::SdrAndLinearHdr);

    const auto custom_sdr =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
            make_doc(*engine2d, "engine-2d", true, std::nullopt, false)));
    REQUIRE(custom_sdr.ok());
    CHECK(custom_sdr.project->materials.front().shader_output ==
          noveltea::MaterialShaderOutput::Sdr);

    const auto custom_hdr_2d =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
            make_doc(*engine2d, "engine-2d", true, "sdr-and-linear-hdr", false)));
    REQUIRE(custom_hdr_2d.ok());
    CHECK(custom_hdr_2d.project->materials.front().shader_output ==
          noveltea::MaterialShaderOutput::SdrAndLinearHdr);

    const auto custom_hdr_3d =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
            make_doc(*engine3d, "engine-3d", true, "sdr-and-linear-hdr", false)));
    REQUIRE(custom_hdr_3d.ok());
    CHECK(custom_hdr_3d.project->materials.front().shader_output ==
          noveltea::MaterialShaderOutput::SdrAndLinearHdr);

    // Non-scene role (postprocess) rejects shaderOutput.
    const auto bad_post =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
            make_doc(*post, "postprocess", true, "sdr-and-linear-hdr", false)));
    CHECK_FALSE(bad_post.ok());
    CHECK(has_code(bad_post, MaterialDiagnosticCode::IncompatibleShaderRole));

    // Engine2D and Engine3D reject u_outputPipeline declared as an author uniform.
    const auto bad_2d_uniform =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
            make_doc(*engine2d, "engine-2d", true, "sdr-and-linear-hdr", true)));
    CHECK_FALSE(bad_2d_uniform.ok());
    CHECK(has_code(bad_2d_uniform, MaterialDiagnosticCode::InvalidUniformDeclaration));

    const auto bad_3d_uniform =
        noveltea::parse_shader_material_project_json(noveltea::core::json_access::dump(
            make_doc(*engine3d, "engine-3d", true, "sdr-and-linear-hdr", true)));
    CHECK_FALSE(bad_3d_uniform.ok());
    CHECK(has_code(bad_3d_uniform, MaterialDiagnosticCode::InvalidUniformDeclaration));
}
