#include <catch2/catch_test_macros.hpp>

#include "noveltea/render/shader_compiler.hpp"
#include "noveltea/render/material_codec.hpp"
#include "noveltea/render/material_contract.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

std::filesystem::path unique_temp_dir(std::string_view name)
{
    auto path = std::filesystem::temp_directory_path() /
                ("noveltea-shader-compiler-" + std::string(name) + "-" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(path);
    return path;
}

void write_text(const std::filesystem::path& path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    REQUIRE(file);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    REQUIRE(file.good());
}

noveltea::ShaderCompileOptions make_options(const std::filesystem::path& temp)
{
    noveltea::ShaderCompileOptions options;
    options.project_root = temp / "project";
    options.engine_shader_root = temp / "engine-shaders";
    options.output_root = temp / "generated";
    options.cache_root = temp / "cache";
    options.variants = noveltea::shader_compile_variants_from_names({"glsl-330", "essl-300"});
    return options;
}

noveltea::ShaderMaterialProject make_source_project(const std::filesystem::path& project_root)
{
    write_text(project_root / "shaders" / "sample.vs.sc",
               "$input a_position\n#include <bgfx_shader.sh>\n"
               "void main() { gl_Position = vec4(a_position, 0.0, 1.0); }\n");
    write_text(project_root / "shaders" / "sample.fs.sc",
               "#include <bgfx_shader.sh>\nvoid main() { gl_FragColor = vec4(1.0); }\n");

    const auto parsed = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "sample_effect":{
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013",
          "stages":{
            "vertex":{"source":"project:/shaders/sample.vs.sc"},
            "fragment":{"source":"project:/shaders/sample.fs.sc"}
          },
          "uniforms":{"u_amount":{"type":"float","default":1.0}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{"sample":{"role":"engine-2d","shader":"sample_effect"}}
    })json");
    REQUIRE(parsed.ok());
    REQUIRE(parsed.project);
    return *parsed.project;
}

const noveltea::ShaderDefinition* find_shader(const noveltea::ShaderMaterialProject& project,
                                              std::string_view id)
{
    for (const auto& shader : project.shaders) {
        if (shader.id.value() == id)
            return &shader;
    }
    return nullptr;
}

const noveltea::ShaderStageDefinition* find_stage(const noveltea::ShaderDefinition& shader,
                                                  noveltea::ShaderStage stage)
{
    for (const auto& definition : shader.stages) {
        if (definition.stage == stage)
            return &definition;
    }
    return nullptr;
}

bool has_compiled_ref(const noveltea::ShaderStageDefinition& stage, std::string_view variant,
                      std::string_view path)
{
    for (const auto& compiled : stage.compiled) {
        if (compiled.variant == variant && compiled.path == path)
            return true;
    }
    return false;
}

template<typename CompileResult>
bool diagnostic_mentions(const CompileResult& result, std::string_view text)
{
    for (const auto& diagnostic : result.diagnostics) {
        if (diagnostic.message.find(text) != std::string::npos ||
            diagnostic.command_line.find(text) != std::string::npos ||
            diagnostic.source_path.string().find(text) != std::string::npos ||
            diagnostic.output_path.string().find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("shader compiler maps supported NovelTea shader variants")
{
    const auto gl = noveltea::shader_compile_variant_from_name("glsl-330");
    REQUIRE(gl);
    CHECK(gl->platform == "linux");
    CHECK(gl->profile == "330");

    const auto essl = noveltea::shader_compile_variant_from_name("essl-300");
    REQUIRE(essl);
    CHECK(essl->platform == "android");
    CHECK(essl->profile == "300_es");

    const auto metal = noveltea::shader_compile_variant_from_name("metal");
    REQUIRE(metal);
    CHECK(metal->platform == "osx");
    CHECK(metal->profile == "metal");

    CHECK_FALSE(noveltea::shader_compile_variant_from_name("spirv"));
}

TEST_CASE("shader compiler publishes compiled refs and reuses unchanged outputs")
{
    const auto temp = unique_temp_dir("compile");
    const auto options = make_options(temp);
    const auto project = make_source_project(options.project_root);

    const noveltea::ShaderCompilerService compiler;
    const auto result = compiler.compile_shader_project(project, options);

    REQUIRE(result.success());
    REQUIRE(result.outputs.size() == 4);
    for (const auto& output : result.outputs) {
        CHECK_FALSE(output.cache_hit);
        CHECK(std::filesystem::exists(output.output_path));
        CHECK(output.runtime_path.find("project:/shaders/bgfx/") == 0);
        CHECK(output.output_path.lexically_relative(options.output_root)
                  .generic_string()
                  .find("shaders/bgfx/") == 0);
        CHECK(output.byte_hash.starts_with("sha256:"));
        CHECK(output.byte_hash.size() == 71);
        CHECK(output.byte_size > 0);
        CHECK(output.cache_key != output.byte_hash);
    }

    const auto* shader = find_shader(result.project, "sample_effect");
    REQUIRE(shader != nullptr);
    const auto* vertex = find_stage(*shader, noveltea::ShaderStage::Vertex);
    const auto* fragment = find_stage(*shader, noveltea::ShaderStage::Fragment);
    REQUIRE(vertex != nullptr);
    REQUIRE(fragment != nullptr);
    CHECK(has_compiled_ref(*vertex, "glsl-330",
                           "project:/shaders/bgfx/glsl-330/sample_effect.vs.bin"));
    CHECK(has_compiled_ref(*fragment, "essl-300",
                           "project:/shaders/bgfx/essl-300/sample_effect.fs.bin"));

    const auto cached = compiler.compile_shader_project(project, options);
    REQUIRE(cached.success());
    REQUIRE(cached.outputs.size() == result.outputs.size());
    for (std::size_t index = 0; index < cached.outputs.size(); ++index) {
        const auto& output = cached.outputs[index];
        CHECK(output.cache_hit);
        CHECK(output.byte_hash == result.outputs[index].byte_hash);
        CHECK(output.byte_size == result.outputs[index].byte_size);
        CHECK(output.cache_key == result.outputs[index].cache_key);
    }

    std::filesystem::remove_all(temp);
}

TEST_CASE("shader compiler compiles source_text through generated temporary source files")
{
    const auto temp = unique_temp_dir("source-text");
    const auto options = make_options(temp);
    const auto parsed = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "inline_effect":{
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013",
          "stages":{"fragment":{"source_text":"#include <bgfx_shader.sh>\nvoid main() { gl_FragColor = vec4(1.0); }\n"}},
          "roles":["engine-2d"],
          "role_bindings":{}
        }
      },
      "materials":{}
    })json");
    REQUIRE(parsed.ok());
    REQUIRE(parsed.project);

    const noveltea::ShaderCompilerService compiler;
    const auto result = compiler.compile_shader_project(*parsed.project, options);

    REQUIRE(result.success());
    REQUIRE(result.outputs.size() == 2);
    CHECK(result.outputs.front().source_path.string().find("source-text") != std::string::npos);
    CHECK(std::filesystem::exists(options.output_root /
                                  "shaders/bgfx/glsl-330/inline_effect.fs.bin"));

    std::filesystem::remove_all(temp);
}

TEST_CASE("shader compiler failure diagnostics include command context and compiler output")
{
    const auto temp = unique_temp_dir("failure");
    auto options = make_options(temp);
    options.variants = noveltea::shader_compile_variants_from_names({"glsl-330"});
    const auto project = make_source_project(options.project_root);
    write_text(options.project_root / "shaders" / "sample.fs.sc",
               "this is not valid shader code\n");

    const noveltea::ShaderCompilerService compiler;
    const auto result = compiler.compile_shader_project(project, options);

    REQUIRE_FALSE(result.success());
    REQUIRE_FALSE(result.diagnostics.empty());
    CHECK(result.diagnostics.front().code == noveltea::ShaderCompileDiagnosticCode::CompilerFailed);
    CHECK(diagnostic_mentions(result, "sample_effect"));
    CHECK(diagnostic_mentions(result, "glsl-330"));
    CHECK(diagnostic_mentions(result, "sample.fs.sc"));
    CHECK(diagnostic_mentions(result, "--platform"));

    std::filesystem::remove_all(temp);
}

TEST_CASE("shader compiler reports missing source diagnostics without an external tool path")
{
    const auto temp = unique_temp_dir("missing");
    auto options = make_options(temp);
    const auto parsed = noveltea::parse_shader_material_project_json(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "missing_source":{"interface_contract":"noveltea.material-preset:engine-2d:1","interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013","stages":{"fragment":{"source":"project:/shaders/missing.fs.sc"}},"roles":["engine-2d"],"role_bindings":{}}
      },
      "materials":{}
    })json");
    REQUIRE(parsed.ok());
    REQUIRE(parsed.project);

    const noveltea::ShaderCompilerService compiler;
    const auto result = compiler.compile_shader_project(*parsed.project, options);

    REQUIRE_FALSE(result.success());
    REQUIRE_FALSE(result.diagnostics.empty());
    CHECK(diagnostic_mentions(result, "missing.fs.sc"));

    std::filesystem::remove_all(temp);
}

TEST_CASE(
    "source program compiler uses explicit varying inputs and fingerprints transitive includes")
{
    const auto temp = unique_temp_dir("source-program");
    auto options = make_options(temp);
    options.variants =
        noveltea::shader_compile_variants_from_names({"glsl-330", "essl-300", "metal"});
    write_text(options.project_root / "shaders" / "varying.def.sc",
               "vec2 a_position : POSITION;\nvec2 v_uv : TEXCOORD0;\n");
    write_text(options.project_root / "shaders" / "shared.sc",
               "#define NT_TINT vec4(1.0, 0.0, 0.0, 1.0)\n");
    write_text(options.project_root / "shaders" / "main.vs.sc",
               "$input a_position\n$output v_uv\n#include <bgfx_shader.sh>\n"
               "void main() { v_uv = a_position; gl_Position = vec4(a_position, 0.0, 1.0); }\n");
    write_text(options.project_root / "shaders" / "main.fs.sc",
               "$input v_uv\n#include <bgfx_shader.sh>\n#include \"shared.sc\"\n"
               "// #include \"../outside.sc\"\n"
               "void main() { gl_FragColor = NT_TINT; }\n");

    const noveltea::ShaderSourceProgramRequest request{
        .vertex_source = "project:/shaders/main.vs.sc",
        .fragment_source = "project:/shaders/main.fs.sc",
        .varying_definition = "project:/shaders/varying.def.sc",
        .interface_contract = "engine-2d:v1",
        .interface_fingerprint =
            "sha256:0000000000000000000000000000000000000000000000000000000000000001",
    };
    const noveltea::ShaderCompilerService compiler;
    const auto first = compiler.compile_source_program(request, options);
    REQUIRE(first.success());
    REQUIRE(first.outputs.size() == 6);
    CHECK(std::any_of(first.outputs.begin(), first.outputs.end(),
                      [](const auto& output) { return output.variant == "glsl-330"; }));
    CHECK(std::any_of(first.outputs.begin(), first.outputs.end(),
                      [](const auto& output) { return output.variant == "essl-300"; }));
    CHECK(std::any_of(first.outputs.begin(), first.outputs.end(),
                      [](const auto& output) { return output.variant == "metal"; }));
    CHECK_FALSE(first.program_identity.empty());
    CHECK_FALSE(
        std::filesystem::exists(options.project_root / "shaders" / "main" / "varying.def.sc"));

    const auto fragment =
        std::find_if(first.outputs.begin(), first.outputs.end(), [](const auto& output) {
            return output.stage == noveltea::ShaderStage::Fragment && output.variant == "glsl-330";
        });
    REQUIRE(fragment != first.outputs.end());
    CHECK(std::find(fragment->dependencies.begin(), fragment->dependencies.end(),
                    "project:/shaders/shared.sc") != fragment->dependencies.end());
    // Existing includes and negative project-shadow candidates are distinct
    // proofs. Both participate in the cache identity.
    for (const auto& dependency : fragment->dependencies) {
        const auto revision =
            std::ranges::find(fragment->dependency_revisions, dependency,
                              &noveltea::ShaderSourceDependencyRevision::identity);
        REQUIRE(revision != fragment->dependency_revisions.end());
        CHECK(revision->content_hash.starts_with("sha256:"));
        CHECK(revision->content_hash.size() == 71);
    }
    bool has_negative_proof = false;
    for (const auto& revision : fragment->dependency_revisions) {
        if (revision.content_hash == "absent") {
            CHECK(revision.identity.starts_with("project:/shaders/"));
            CHECK(std::ranges::find(fragment->dependencies, revision.identity) ==
                  fragment->dependencies.end());
            has_negative_proof = true;
        } else {
            CHECK(std::ranges::find(fragment->dependencies, revision.identity) !=
                  fragment->dependencies.end());
        }
    }
    CHECK(has_negative_proof);
    const auto first_key = fragment->cache_key;
    const auto first_identity = first.program_identity;

    write_text(options.project_root / "shaders" / "shared.sc",
               "#define NT_TINT vec4(0.0, 1.0, 0.0, 1.0)\n");
    const auto second = compiler.compile_source_program(request, options);
    REQUIRE(second.success());
    CHECK(second.program_identity != first_identity);
    const auto second_fragment =
        std::find_if(second.outputs.begin(), second.outputs.end(), [](const auto& output) {
            return output.stage == noveltea::ShaderStage::Fragment && output.variant == "glsl-330";
        });
    REQUIRE(second_fragment != second.outputs.end());
    CHECK(second_fragment->cache_key != first_key);

    auto changed_contract = request;
    changed_contract.interface_contract = "engine-2d:v2";
    const auto third = compiler.compile_source_program(changed_contract, options);
    REQUIRE(third.success());
    CHECK(third.program_identity != second.program_identity);

    auto changed_fingerprint = request;
    changed_fingerprint.interface_fingerprint =
        "sha256:0000000000000000000000000000000000000000000000000000000000000002";
    const auto fourth = compiler.compile_source_program(changed_fingerprint, options);
    REQUIRE(fourth.success());
    CHECK(fourth.program_identity != second.program_identity);

    std::filesystem::remove_all(temp);
}

TEST_CASE("shipped Material preset programs pass canonical contract certification")
{
    const auto temp = unique_temp_dir("builtin-material-contracts");
    auto options = make_options(temp);
    options.engine_shader_root = std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/shaders/bgfx";
    options.variants =
        noveltea::shader_compile_variants_from_names({"glsl-330", "essl-300", "metal"});
    const noveltea::ShaderCompilerService compiler;

    for (const auto& preset : noveltea::material_preset_contracts()) {
        INFO("preset=" << preset.id);
        const noveltea::ShaderSourceProgramRequest request{
            .vertex_source = std::string(preset.vertex_source),
            .fragment_source = std::string(preset.fragment_source),
            .varying_definition = std::string(preset.varying_definition),
            .interface_contract = std::string(preset.contract_identity),
            .interface_fingerprint = std::string(preset.contract_fingerprint),
            .parameter_lut = preset.role.starts_with("particle-"),
        };
        const auto result = compiler.compile_source_program(request, options);
        for (const auto& diagnostic : result.diagnostics)
            INFO(diagnostic.message);
        CHECK(result.success());
    }

    std::filesystem::remove_all(temp);
}

TEST_CASE("Engine3D custom vertex and fixed sampler ABI certify across shader profiles")
{
    const auto temp = unique_temp_dir("engine-3d-contract");
    auto options = make_options(temp);
    options.engine_shader_root = std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/shaders/bgfx";
    options.variants =
        noveltea::shader_compile_variants_from_names({"glsl-330", "essl-300", "metal"});
    const auto* preset = noveltea::material_preset_contract("engine-3d-pbr");
    REQUIRE(preset != nullptr);
    write_text(
        options.project_root / "shaders/custom.vs.sc",
        R"sc($input a_position, a_normal, a_tangent, a_texcoord0, a_color0, a_indices, a_weight
$output v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent
#include "bgfx_shader.sh"
#include "world/noveltea_3d_lighting.sc"
void main()
{
    vec3 pos = a_position + vec3(0.0, 0.1, 0.0);
    NtWorldVertex vertex = noveltea_3d_world_vertex(pos, a_normal, a_tangent, a_indices, a_weight);
    gl_Position = mul(u_modelViewProj, vec4(vertex.localPosition, 1.0));
    v_texcoord0 = a_texcoord0;
    v_color0 = a_color0;
    v_worldPos = vertex.position;
    v_worldNormal = vertex.normal;
    v_worldTangent = vertex.tangent;
}
)sc");
    noveltea::ShaderSourceProgramRequest request{
        .vertex_source = "project:/shaders/custom.vs.sc",
        .fragment_source = std::string(preset->fragment_source),
        .varying_definition = std::string(preset->varying_definition),
        .interface_contract = std::string(preset->contract_identity),
        .interface_fingerprint = std::string(preset->contract_fingerprint),
    };
    const noveltea::ShaderCompilerService compiler;
    const auto result = compiler.compile_source_program(request, options);
    for (const auto& diagnostic : result.diagnostics)
        INFO(diagnostic.message);
    REQUIRE(result.success());
    for (const auto& output : result.outputs) {
        if (output.stage != noveltea::ShaderStage::Vertex)
            continue;
        CHECK(std::ranges::any_of(output.reflected_inputs, [](const auto& input) {
            return input.name == "s_skinMatrices" && input.register_index == 15;
        }));
        CHECK(std::ranges::any_of(output.reflected_inputs,
                                  [](const auto& input) { return input.name == "u_skinParams"; }));
    }

    // The lighting header declares samplers that this fragment never reads.
    request.fragment_source = "project:/shaders/custom.fs.sc";
    write_text(options.project_root / "shaders/custom.fs.sc",
               R"sc($input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent
#include "bgfx_shader.sh"
#include "world/noveltea_3d_lighting.sc"
void main() { gl_FragColor = noveltea_3d_output(v_color0.rgb, v_color0.a); }
)sc");
    const auto unused = compiler.compile_source_program(request, options);
    for (const auto& diagnostic : unused.diagnostics)
        INFO(diagnostic.message);
    CHECK(unused.success());

    options.variants = noveltea::shader_compile_variants_from_names({"glsl-330"});
    for (const auto stage : {5, 12, 15}) {
        write_text(options.project_root / "shaders/custom.fs.sc",
                   "$input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent\n"
                   "#include \"bgfx_shader.sh\"\nSAMPLER2D(s_custom, " +
                       std::to_string(stage) +
                       ");\nvoid main() { gl_FragColor = texture2D(s_custom, v_texcoord0) * "
                       "v_color0; }\n");
        const auto compiled = compiler.compile_source_program(request, options);
        for (const auto& diagnostic : compiled.diagnostics)
            INFO(diagnostic.message);
        CHECK(compiled.success() == (stage == 5));
    }
    std::filesystem::remove_all(temp);
}

TEST_CASE("Engine3D MToon outline certifies the shared skin and texture ABI")
{
    const auto temp = unique_temp_dir("mtoon-outline-contract");
    auto options = make_options(temp);
    options.engine_shader_root = std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/shaders/bgfx";
    options.variants =
        noveltea::shader_compile_variants_from_names({"glsl-330", "essl-300", "metal"});
    const auto* preset = noveltea::material_preset_contract("engine-3d-mtoon");
    REQUIRE(preset);
    const noveltea::ShaderSourceProgramRequest request{
        .vertex_source = "engine:/world/vs_engine_3d_mtoon_outline.sc",
        .fragment_source = "engine:/world/fs_engine_3d_mtoon_outline.sc",
        .varying_definition = std::string(preset->varying_definition),
        .interface_contract = std::string(preset->contract_identity),
        .interface_fingerprint = std::string(preset->contract_fingerprint),
    };
    const auto result = noveltea::ShaderCompilerService{}.compile_source_program(request, options);
    for (const auto& diagnostic : result.diagnostics)
        INFO(diagnostic.message);
    REQUIRE(result.success());
    for (const auto& output : result.outputs) {
        if (output.stage != noveltea::ShaderStage::Vertex)
            continue;
        for (const auto& [name, stage] : std::array<std::pair<std::string_view, int>, 3>{
                 {{"s_skinMatrices", 15}, {"s_mtoonOutlineWidth", 9}, {"s_mtoonUvMask", 10}}}) {
            CHECK(std::ranges::any_of(output.reflected_inputs, [&](const auto& input) {
                return input.name == name && input.register_index == stage;
            }));
        }
    }
    std::filesystem::remove_all(temp);
}

TEST_CASE("Material source programs certify renderer ABI and reflected sampler stages")
{
    const auto temp = unique_temp_dir("material-contract");
    auto options = make_options(temp);
    options.variants = noveltea::shader_compile_variants_from_names({"glsl-330"});
    write_text(options.engine_shader_root / "varying.def.sc", "vec2 a_position : POSITION;\n"
                                                              "vec2 a_texcoord0 : TEXCOORD0;\n"
                                                              "vec4 a_color0 : COLOR0;\n"
                                                              "vec2 v_texcoord0 : TEXCOORD0;\n"
                                                              "vec4 v_color0 : COLOR0;\n");
    write_text(options.engine_shader_root / "vs_quad.sc",
               "$input a_position, a_texcoord0, a_color0\n"
               "$output v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "void main() { v_texcoord0 = a_texcoord0; v_color0 = a_color0; "
               "gl_Position = mul(u_modelViewProj, vec4(a_position, 0.0, 1.0)); }\n");
    write_text(options.project_root / "shaders" / "effect.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "uniform vec4 u_amount;\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "void main() { gl_FragColor = texture2D(s_texColor, v_texcoord0) * "
               "v_color0 * u_amount; }\n");

    const auto* preset = noveltea::material_preset_contract("engine-2d");
    REQUIRE(preset != nullptr);
    const noveltea::ShaderSourceProgramRequest request{
        .vertex_source = "engine:/vs_quad.sc",
        .fragment_source = "project:/shaders/effect.fs.sc",
        .varying_definition = "engine:/varying.def.sc",
        .interface_contract = std::string(preset->contract_identity),
        .interface_fingerprint = std::string(preset->contract_fingerprint),
    };
    const noveltea::ShaderCompilerService compiler;
    const auto result = compiler.compile_source_program(request, options);
    REQUIRE(result.success());
    const auto fragment =
        std::find_if(result.outputs.begin(), result.outputs.end(), [](const auto& output) {
            return output.stage == noveltea::ShaderStage::Fragment;
        });
    REQUIRE(fragment != result.outputs.end());
    const auto sampler =
        std::find_if(fragment->reflected_inputs.begin(), fragment->reflected_inputs.end(),
                     [](const auto& input) { return input.name == "s_texColor"; });
    REQUIRE(sampler != fragment->reflected_inputs.end());
    CHECK(sampler->register_index == 0);
    CHECK(sampler->register_count == 1);
    // The Video alpha sampler is renderer-owned and deliberately invisible to
    // authored Material parameters and reflected input contracts.
    CHECK(std::ranges::none_of(fragment->reflected_inputs,
                               [](const auto& input) { return input.name == "s_videoAlpha"; }));
    const auto masked_source = options.cache_root / "shader-cache" / "video-alpha-fragments";
    CHECK(std::filesystem::is_directory(masked_source));
    bool compositor_found = false;
    for (const auto& entry : std::filesystem::directory_iterator(masked_source)) {
        std::ifstream file(entry.path(), std::ios::binary);
        const std::string wrapped((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>{});
        compositor_found =
            compositor_found ||
            wrapped.find("gl_FragColor *= texture2D(s_videoAlpha,") != std::string::npos;
    }
    CHECK(compositor_found);

    write_text(options.project_root / "shaders" / "effect.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "uniform mat4 u_authorMatrix;\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "void main() { gl_FragColor = u_authorMatrix[0] + "
               "texture2D(s_texColor, v_texcoord0) * v_color0; }\n");
    const auto matrix = compiler.compile_source_program(request, options);
    CHECK_FALSE(matrix.success());
    CHECK(std::any_of(matrix.diagnostics.begin(), matrix.diagnostics.end(), [](const auto& item) {
        return item.code == noveltea::ShaderCompileDiagnosticCode::ContractViolation &&
               item.message.find("physical vec4") != std::string::npos;
    }));

    write_text(options.project_root / "shaders" / "effect.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "uniform vec4 u_authorArray[2];\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "void main() { gl_FragColor = u_authorArray[0] + "
               "texture2D(s_texColor, v_texcoord0) * v_color0; }\n");
    const auto array = compiler.compile_source_program(request, options);
    CHECK_FALSE(array.success());
    CHECK(std::any_of(array.diagnostics.begin(), array.diagnostics.end(), [](const auto& item) {
        return item.code == noveltea::ShaderCompileDiagnosticCode::ContractViolation &&
               item.message.find("array size 1") != std::string::npos;
    }));

    write_text(options.project_root / "shaders" / "effect.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "// SAMPLER2D(s_texColor, 0);\n"
               "SAMPLER2D(s_texColor, 1);\n"
               "void main() { gl_FragColor = texture2D(s_texColor, v_texcoord0) * v_color0; }\n");
    auto invalid_stage = request;
    const auto rejected = compiler.compile_source_program(invalid_stage, options);
    CHECK_FALSE(rejected.success());
    CHECK(
        std::any_of(rejected.diagnostics.begin(), rejected.diagnostics.end(), [](const auto& item) {
            return item.code == noveltea::ShaderCompileDiagnosticCode::ContractViolation &&
                   item.message.find("reserved stage 0") != std::string::npos;
        }));

    write_text(options.project_root / "shaders" / "effect.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "#if 0\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "#endif\n"
               "SAMPLER2D(s_texColor, 2);\n"
               "void main() { gl_FragColor = texture2D(s_texColor, v_texcoord0) * v_color0; }\n");
    const auto inactive_stage = compiler.compile_source_program(request, options);
    CHECK_FALSE(inactive_stage.success());
    CHECK(std::any_of(
        inactive_stage.diagnostics.begin(), inactive_stage.diagnostics.end(), [](const auto& item) {
            return item.code == noveltea::ShaderCompileDiagnosticCode::ContractViolation &&
                   item.message.find("reserved stage 0") != std::string::npos &&
                   item.message.find("stage 2") != std::string::npos;
        }));

    // Stages 13-15 belong to video alpha, the Visual Mask and deformation weights.
    for (const auto* stage : {"13", "14", "15"}) {
        write_text(options.project_root / "shaders" / "effect.fs.sc",
                   std::string("$input v_texcoord0, v_color0\n"
                               "#include <bgfx_shader.sh>\n"
                               "SAMPLER2D(s_texColor, 0);\n"
                               "SAMPLER2D(s_author, ") +
                       stage +
                       ");\n"
                       "void main() { gl_FragColor = texture2D(s_texColor, v_texcoord0) * "
                       "texture2D(s_author, v_texcoord0) * v_color0; }\n");
        const auto collision = compiler.compile_source_program(request, options);
        CAPTURE(stage);
        CHECK_FALSE(collision.success());
        CHECK(std::ranges::any_of(collision.diagnostics, [&](const auto& item) {
            return item.code == noveltea::ShaderCompileDiagnosticCode::ContractViolation &&
                   item.message.find("'s_author' uses renderer-reserved stage " +
                                     std::string(stage)) != std::string::npos;
        }));
    }

    auto stale_contract = request;
    stale_contract.interface_fingerprint =
        "sha256:0000000000000000000000000000000000000000000000000000000000000000";
    const auto stale = compiler.compile_source_program(stale_contract, options);
    CHECK_FALSE(stale.success());
    CHECK(std::any_of(stale.diagnostics.begin(), stale.diagnostics.end(), [](const auto& item) {
        return item.code == noveltea::ShaderCompileDiagnosticCode::ContractViolation &&
               item.message.find("fingerprint") != std::string::npos;
    }));

    std::filesystem::remove_all(temp);
}

TEST_CASE(
    "hotspot Material presets enforce renderer samplers while standard semantics stay optional")
{
    const auto temp = unique_temp_dir("hotspot-material-contract");
    auto options = make_options(temp);
    options.variants = noveltea::shader_compile_variants_from_names({"glsl-330"});
    write_text(options.engine_shader_root / "varying.def.sc", "vec2 a_position : POSITION;\n"
                                                              "vec2 a_texcoord0 : TEXCOORD0;\n"
                                                              "vec4 a_color0 : COLOR0;\n"
                                                              "vec2 v_texcoord0 : TEXCOORD0;\n"
                                                              "vec4 v_color0 : COLOR0;\n");
    write_text(options.engine_shader_root / "vs_quad.sc",
               "$input a_position, a_texcoord0, a_color0\n"
               "$output v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "void main() { v_texcoord0 = a_texcoord0; v_color0 = a_color0; "
               "gl_Position = mul(u_modelViewProj, vec4(a_position, 0.0, 1.0)); }\n");

    const auto* alpha = noveltea::material_preset_contract("hotspot-overlay-alpha");
    const auto* custom = noveltea::material_preset_contract("hotspot-overlay-custom");
    REQUIRE(alpha != nullptr);
    REQUIRE(custom != nullptr);
    const noveltea::ShaderCompilerService compiler;

    noveltea::ShaderSourceProgramRequest request{
        .vertex_source = "engine:/vs_quad.sc",
        .fragment_source = "project:/shaders/hotspot.fs.sc",
        .varying_definition = "engine:/varying.def.sc",
        .interface_contract = std::string(alpha->contract_identity),
        .interface_fingerprint = std::string(alpha->contract_fingerprint),
    };
    write_text(
        options.project_root / "shaders" / "hotspot.fs.sc",
        "$input v_texcoord0, v_color0\n"
        "#include <bgfx_shader.sh>\n"
        "SAMPLER2D(s_hotspotImage, 0);\n"
        "void main() { gl_FragColor = texture2D(s_hotspotImage, v_texcoord0) * v_color0; }\n");
    const auto alpha_without_optional_semantics = compiler.compile_source_program(request, options);
    CHECK(alpha_without_optional_semantics.success());

    write_text(options.project_root / "shaders" / "hotspot.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "SAMPLER2D(s_hotspotImage, 0);\n"
               "SAMPLER2D(s_hotspotMask, 1);\n"
               "void main() { gl_FragColor = texture2D(s_hotspotImage, v_texcoord0) * "
               "texture2D(s_hotspotMask, v_texcoord0).r * v_color0; }\n");
    const auto alpha_with_mask = compiler.compile_source_program(request, options);
    CHECK_FALSE(alpha_with_mask.success());
    CHECK(diagnostic_mentions(alpha_with_mask, "disabled sampler 's_hotspotMask'"));

    request.interface_contract = std::string(custom->contract_identity);
    request.interface_fingerprint = std::string(custom->contract_fingerprint);
    write_text(
        options.project_root / "shaders" / "hotspot.fs.sc",
        "$input v_texcoord0, v_color0\n"
        "#include <bgfx_shader.sh>\n"
        "SAMPLER2D(s_hotspotImage, 0);\n"
        "void main() { gl_FragColor = texture2D(s_hotspotImage, v_texcoord0) * v_color0; }\n");
    const auto custom_without_mask = compiler.compile_source_program(request, options);
    CHECK_FALSE(custom_without_mask.success());
    CHECK(diagnostic_mentions(custom_without_mask, "missing required sampler 's_hotspotMask'"));

    write_text(options.project_root / "shaders" / "hotspot.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "SAMPLER2D(s_hotspotImage, 0);\n"
               "SAMPLER2D(s_hotspotMask, 1);\n"
               "void main() { gl_FragColor = texture2D(s_hotspotImage, v_texcoord0) * "
               "texture2D(s_hotspotMask, v_texcoord0).r * v_color0; }\n");
    const auto custom_valid = compiler.compile_source_program(request, options);
    CHECK(custom_valid.success());

    write_text(options.project_root / "shaders" / "hotspot.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "SAMPLER2D(s_hotspotImage, 0);\n"
               "SAMPLER2D(s_hotspotMask, 2);\n"
               "void main() { gl_FragColor = texture2D(s_hotspotImage, v_texcoord0) * "
               "texture2D(s_hotspotMask, v_texcoord0).r * v_color0; }\n");
    const auto custom_wrong_stage = compiler.compile_source_program(request, options);
    CHECK_FALSE(custom_wrong_stage.success());
    CHECK(diagnostic_mentions(custom_wrong_stage, "reserved stage 1"));

    std::filesystem::remove_all(temp);
}

TEST_CASE("Material additional varyings extend but cannot collide with the renderer contract")
{
    const auto temp = unique_temp_dir("material-varying-extension");
    auto options = make_options(temp);
    options.variants = noveltea::shader_compile_variants_from_names({"glsl-330"});
    write_text(options.engine_shader_root / "varying.def.sc", "vec2 a_position : POSITION;\n"
                                                              "vec2 a_texcoord0 : TEXCOORD0;\n"
                                                              "vec4 a_color0 : COLOR0;\n"
                                                              "vec2 v_texcoord0 : TEXCOORD0;\n"
                                                              "vec4 v_color0 : COLOR0;\n");
    write_text(options.project_root / "shaders" / "extra.def.sc", "vec2 v_extra : TEXCOORD1;\n");
    write_text(options.project_root / "shaders" / "effect.vs.sc",
               "$input a_position, a_texcoord0, a_color0\n"
               "$output v_texcoord0, v_color0, v_extra\n"
               "#include <bgfx_shader.sh>\n"
               "void main() { v_texcoord0 = a_texcoord0; v_color0 = a_color0; "
               "v_extra = a_texcoord0; gl_Position = mul(u_modelViewProj, "
               "vec4(a_position, 0.0, 1.0)); }\n");
    write_text(options.project_root / "shaders" / "effect.fs.sc",
               "$input v_texcoord0, v_color0, v_extra\n"
               "#include <bgfx_shader.sh>\nSAMPLER2D(s_texColor, 0);\n"
               "void main() { gl_FragColor = texture2D(s_texColor, v_extra) * v_color0; }\n");
    const auto* preset = noveltea::material_preset_contract("engine-2d");
    REQUIRE(preset != nullptr);
    noveltea::ShaderSourceProgramRequest request{
        .vertex_source = "project:/shaders/effect.vs.sc",
        .fragment_source = "project:/shaders/effect.fs.sc",
        .varying_definition = "project:/shaders/extra.def.sc",
        .interface_contract = std::string(preset->contract_identity),
        .interface_fingerprint = std::string(preset->contract_fingerprint),
    };
    const noveltea::ShaderCompilerService compiler;
    const auto valid = compiler.compile_source_program(request, options);
    REQUIRE(valid.success());
    CHECK(std::any_of(
        valid.outputs.front().dependencies.begin(), valid.outputs.front().dependencies.end(),
        [](const auto& dependency) { return dependency == "engine:/varying.def.sc"; }));
    CHECK(std::any_of(
        valid.outputs.front().dependencies.begin(), valid.outputs.front().dependencies.end(),
        [](const auto& dependency) { return dependency == "project:/shaders/extra.def.sc"; }));

    write_text(options.project_root / "shaders" / "extra.def.sc", "vec2 v_extra : TEXCOORD0;\n");
    const auto collision = compiler.compile_source_program(request, options);
    CHECK_FALSE(collision.success());
    CHECK(std::any_of(
        collision.diagnostics.begin(), collision.diagnostics.end(), [](const auto& item) {
            return item.code == noveltea::ShaderCompileDiagnosticCode::ContractViolation &&
                   item.message.find("collides") != std::string::npos;
        }));

    std::filesystem::remove_all(temp);
}

TEST_CASE("source program reflection normalizes Metal sampler bindings to logical inputs")
{
    const auto temp = unique_temp_dir("metal-sampler-reflection");
    auto options = make_options(temp);
    options.variants = noveltea::shader_compile_variants_from_names({"essl-300", "metal"});
    write_text(options.engine_shader_root / "varying.def.sc",
               "vec2 a_position : POSITION;\nvec2 v_uv : TEXCOORD0;\n");
    write_text(options.engine_shader_root / "default.vs.sc",
               "$input a_position\n$output v_uv\n#include <bgfx_shader.sh>\n"
               "void main() { v_uv = a_position; gl_Position = vec4(a_position, 0.0, 1.0); }\n");
    write_text(options.project_root / "shaders" / "custom.fs.sc",
               "$input v_uv\n#include <bgfx_shader.sh>\nuniform vec4 u_tint;\n"
               "SAMPLER2D(s_tex, 0);\n"
               "void main() { gl_FragColor = u_tint + texture2D(s_tex, v_uv); }\n");

    const noveltea::ShaderSourceProgramRequest request{
        .vertex_source = "engine:/default.vs.sc",
        .fragment_source = "project:/shaders/custom.fs.sc",
        .varying_definition = "engine:/varying.def.sc",
        .interface_contract = "preview:test",
    };
    const noveltea::ShaderCompilerService compiler;
    const auto result = compiler.compile_source_program(request, options);
    REQUIRE(result.success());

    const auto metal_fragment =
        std::find_if(result.outputs.begin(), result.outputs.end(), [](const auto& output) {
            return output.stage == noveltea::ShaderStage::Fragment && output.variant == "metal";
        });
    REQUIRE(metal_fragment != result.outputs.end());
    CHECK(std::none_of(metal_fragment->reflected_inputs.begin(),
                       metal_fragment->reflected_inputs.end(), [](const auto& input) {
                           return input.name == "s_texSampler" || input.name == "s_texTexture";
                       }));
    const auto sampler = std::find_if(metal_fragment->reflected_inputs.begin(),
                                      metal_fragment->reflected_inputs.end(),
                                      [](const auto& input) { return input.name == "s_tex"; });
    REQUIRE(sampler != metal_fragment->reflected_inputs.end());
    CHECK(sampler->kind == noveltea::ShaderReflectedInputKind::SampledImage);
    CHECK(sampler->array_size == 1);

    std::filesystem::remove_all(temp);
}

TEST_CASE("source program compiler rejects project include escapes")
{
    const auto temp = unique_temp_dir("include-escape");
    auto options = make_options(temp);
    options.variants = noveltea::shader_compile_variants_from_names({"glsl-330"});
    write_text(options.project_root / "shaders" / "varying.def.sc", "vec2 v_uv : TEXCOORD0;\n");
    write_text(options.project_root / "outside.sc", "#define ESCAPED 1\n");
    write_text(options.project_root / "shaders" / "main.fs.sc",
               "#include <bgfx_shader.sh>\n#include \"../outside.sc\"\n"
               "void main() { gl_FragColor = vec4(1.0); }\n");

    const noveltea::ShaderSourceProgramRequest request{
        .fragment_source = "project:/shaders/main.fs.sc",
        .varying_definition = "project:/shaders/varying.def.sc",
    };
    const noveltea::ShaderCompilerService compiler;
    const auto result = compiler.compile_source_program(request, options);
    REQUIRE_FALSE(result.success());
    CHECK(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(), [](const auto& diagnostic) {
            return diagnostic.code == noveltea::ShaderCompileDiagnosticCode::UnsafeIncludePath;
        }));

    std::filesystem::remove_all(temp);
}

TEST_CASE(
    "source program compiler supports engine stages and exposes reflection and browser payload")
{
    const auto temp = unique_temp_dir("engine-stage");
    auto options = make_options(temp);
    options.variants = noveltea::shader_compile_variants_from_names({"essl-300"});
    write_text(options.engine_shader_root / "varying.def.sc",
               "vec2 a_position : POSITION;\nvec2 v_uv : TEXCOORD0;\n");
    write_text(options.engine_shader_root / "default.vs.sc",
               "$input a_position\n$output v_uv\n#include <bgfx_shader.sh>\n"
               "void main() { v_uv = a_position; gl_Position = vec4(a_position, 0.0, 1.0); }\n");
    write_text(options.engine_shader_root / "preview-common.sc",
               "#define NT_PREVIEW_BIAS vec4(0.0)\n");
    write_text(
        options.project_root / "shaders" / "custom.fs.sc",
        "$input v_uv\n#include <bgfx_shader.sh>\n# include \"preview-common.sc\"\n"
        "uniform vec4 u_tint;\nSAMPLER2D(s_tex, 0);\n"
        "void main() { gl_FragColor = u_tint + texture2D(s_tex, v_uv) + NT_PREVIEW_BIAS; }\n");

    const noveltea::ShaderSourceProgramRequest request{
        .vertex_source = "engine:/default.vs.sc",
        .fragment_source = "project:/shaders/custom.fs.sc",
        .varying_definition = "engine:/varying.def.sc",
        .interface_contract = "preview:test",
    };
    const noveltea::ShaderCompilerService compiler;
    const auto result = compiler.compile_source_program(request, options);
    REQUIRE(result.success());
    REQUIRE(result.outputs.size() == 2);
    const auto fragment =
        std::find_if(result.outputs.begin(), result.outputs.end(), [](const auto& output) {
            return output.stage == noveltea::ShaderStage::Fragment;
        });
    REQUIRE(fragment != result.outputs.end());
    REQUIRE(fragment->browser_payload);
    CHECK(fragment->browser_payload->find("void main") != std::string::npos);
    CHECK(std::find(fragment->dependencies.begin(), fragment->dependencies.end(),
                    "engine:/preview-common.sc") != fragment->dependencies.end());
    CHECK(std::any_of(fragment->reflected_inputs.begin(), fragment->reflected_inputs.end(),
                      [](const auto& input) {
                          return input.name == "u_tint" &&
                                 input.kind == noveltea::ShaderReflectedInputKind::Uniform;
                      }));
    CHECK(std::any_of(fragment->reflected_inputs.begin(), fragment->reflected_inputs.end(),
                      [](const auto& input) {
                          return input.name == "s_tex" &&
                                 input.kind == noveltea::ShaderReflectedInputKind::SampledImage;
                      }));

    const auto repeated = compiler.compile_source_program(request, options);
    REQUIRE(repeated.success());
    CHECK(repeated.program_identity == result.program_identity);
    CHECK(std::all_of(repeated.outputs.begin(), repeated.outputs.end(),
                      [](const auto& output) { return output.cache_hit; }));

    std::filesystem::remove_all(temp);
}

TEST_CASE("shader compiler compiles dual-mode SDR and linear HDR scene fragments per variant")
{
    const auto temp = unique_temp_dir("dual-mode-shader-output");
    auto options = make_options(temp);
    options.engine_shader_root = std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/shaders/bgfx";
    options.variants =
        noveltea::shader_compile_variants_from_names({"glsl-330", "essl-300", "metal"});

    const auto* preset_2d = noveltea::material_preset_contract("engine-2d");
    const auto* preset_3d = noveltea::material_preset_contract("engine-3d-unlit");
    const auto* preset_post = noveltea::material_preset_contract("postprocess-tint");
    REQUIRE(preset_2d != nullptr);
    REQUIRE(preset_3d != nullptr);
    REQUIRE(preset_post != nullptr);

    // Conforming dual-mode Engine2D fragment using shared transfer/output helpers and custom
    // stage 12.
    write_text(options.project_root / "shaders" / "dual_2d.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "#include \"noveltea_shader.sc\"\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "SAMPLER2D(s_detail, 12);\n"
               "uniform vec4 u_outputPipeline;\n"
               "void main()\n"
               "{\n"
               "    vec4 base = texture2D(s_texColor, v_texcoord0) * v_color0;\n"
               "    vec4 detail = texture2D(s_detail, v_texcoord0);\n"
               "    vec4 mixed = vec4(mix(base.rgb, detail.rgb, 0.25), base.a);\n"
               "    gl_FragColor = noveltea_output_from_srgb(mixed, u_outputPipeline);\n"
               "}\n");

    // Conforming dual-mode Engine3D fragment using linear output helper.
    write_text(options.project_root / "shaders" / "dual_3d.fs.sc",
               "$input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent\n"
               "#include <bgfx_shader.sh>\n"
               "#include \"noveltea_shader.sc\"\n"
               "SAMPLER2D(s_baseColor, 0);\n"
               "uniform vec4 u_outputPipeline;\n"
               "void main()\n"
               "{\n"
               "    vec4 base = texture2D(s_baseColor, v_texcoord0) * v_color0;\n"
               "    gl_FragColor = noveltea_output_from_linear(base, u_outputPipeline);\n"
               "}\n");

    // SDR-only Engine2D fragment (no u_outputPipeline).
    write_text(options.project_root / "shaders" / "sdr_only_2d.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "#include \"noveltea_shader.sc\"\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "void main()\n"
               "{\n"
               "    gl_FragColor = noveltea_premultiply_alpha(texture2D(s_texColor, v_texcoord0) * "
               "v_color0);\n"
               "}\n");

    // Optimized-out (dead) u_outputPipeline in all variants.
    write_text(options.project_root / "shaders" / "dead_pipeline_2d.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "#include \"noveltea_shader.sc\"\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "uniform vec4 u_outputPipeline;\n"
               "void main()\n"
               "{\n"
               "    gl_FragColor = noveltea_premultiply_alpha(texture2D(s_texColor, v_texcoord0) * "
               "v_color0);\n"
               "}\n");

    // Broken in just ONE variant (essl-300 omits u_outputPipeline while glsl-330 and metal use it).
    write_text(options.project_root / "shaders" / "one_variant_missing_2d.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "#include \"noveltea_shader.sc\"\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "uniform vec4 u_outputPipeline;\n"
               "void main()\n"
               "{\n"
               "    vec4 c = texture2D(s_texColor, v_texcoord0) * v_color0;\n"
               "#if !BGFX_SHADER_LANGUAGE_ESSL\n"
               "    gl_FragColor = noveltea_output_from_srgb(c, u_outputPipeline);\n"
               "#else\n"
               "    gl_FragColor = noveltea_premultiply_alpha(c);\n"
               "#endif\n"
               "}\n");

    // Vertex-only u_outputPipeline declaration (wrong stage).
    write_text(options.project_root / "shaders" / "vertex_pipeline_2d.vs.sc",
               "$input a_position, a_texcoord0, a_color0\n"
               "$output v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "uniform vec4 u_outputPipeline;\n"
               "void main()\n"
               "{\n"
               "    v_texcoord0 = a_texcoord0;\n"
               "    v_color0 = a_color0 + u_outputPipeline * 0.001;\n"
               "    gl_Position = mul(u_modelViewProj, vec4(a_position, 0.0, 1.0));\n"
               "}\n");

    // Wrong physical type (mat4) for u_outputPipeline.
    write_text(
        options.project_root / "shaders" / "wrong_type_2d.fs.sc",
        "$input v_texcoord0, v_color0\n"
        "#include <bgfx_shader.sh>\n"
        "#include \"noveltea_shader.sc\"\n"
        "SAMPLER2D(s_texColor, 0);\n"
        "uniform mat4 u_outputPipeline;\n"
        "void main()\n"
        "{\n"
        "    vec4 c = mul(u_outputPipeline, texture2D(s_texColor, v_texcoord0) * v_color0);\n"
        "    gl_FragColor = noveltea_premultiply_alpha(c);\n"
        "}\n");

    write_text(options.project_root / "shaders" / "singleton_pipeline_2d.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "#define PIPELINE_SIZE 1\n"
               "uniform vec4 u_outputPipeline [PIPELINE_SIZE];\n"
               "void main() { gl_FragColor = texture2D(s_texColor, v_texcoord0) * v_color0 * "
               "u_outputPipeline[0].x; }\n");

    // Array declaration u_outputPipeline[2].
    write_text(options.project_root / "shaders" / "array_pipeline_2d.fs.sc",
               "$input v_texcoord0, v_color0\n"
               "#include <bgfx_shader.sh>\n"
               "#include \"noveltea_shader.sc\"\n"
               "SAMPLER2D(s_texColor, 0);\n"
               "uniform vec4 u_outputPipeline[2];\n"
               "void main()\n"
               "{\n"
               "    vec4 c = texture2D(s_texColor, v_texcoord0) * v_color0;\n"
               "    gl_FragColor = noveltea_output_from_srgb(c, u_outputPipeline[0] + "
               "u_outputPipeline[1]);\n"
               "}\n");

    const noveltea::ShaderCompilerService compiler;

    // 1. Conforming dual-mode Engine2D compiles across glsl-330, essl-300 and metal with custom
    // stage 12.
    const noveltea::ShaderSourceProgramRequest dual_2d_req{
        .vertex_source = std::string(preset_2d->vertex_source),
        .fragment_source = "project:/shaders/dual_2d.fs.sc",
        .varying_definition = std::string(preset_2d->varying_definition),
        .interface_contract = std::string(preset_2d->contract_identity),
        .interface_fingerprint = std::string(preset_2d->contract_fingerprint),
        .shader_output = noveltea::MaterialShaderOutput::SdrAndLinearHdr,
    };
    const auto dual_2d_res = compiler.compile_source_program(dual_2d_req, options);
    REQUIRE(dual_2d_res.success());
    CHECK(dual_2d_res.outputs.size() == 6);
    for (const auto& output : dual_2d_res.outputs) {
        if (output.stage != noveltea::ShaderStage::Fragment)
            continue;
        CHECK(std::any_of(output.reflected_inputs.begin(), output.reflected_inputs.end(),
                          [](const auto& input) {
                              return input.name == "u_outputPipeline" &&
                                     input.kind == noveltea::ShaderReflectedInputKind::Uniform &&
                                     input.type == "vec4" && input.array_size == 1;
                          }));
        CHECK(std::any_of(
            output.reflected_inputs.begin(), output.reflected_inputs.end(), [](const auto& input) {
                return input.name == "s_detail" &&
                       input.kind == noveltea::ShaderReflectedInputKind::SampledImage &&
                       input.register_index == 12;
            }));
    }

    // 2. Conforming dual-mode Engine3D compiles across glsl-330, essl-300 and metal.
    const noveltea::ShaderSourceProgramRequest dual_3d_req{
        .vertex_source = std::string(preset_3d->vertex_source),
        .fragment_source = "project:/shaders/dual_3d.fs.sc",
        .varying_definition = std::string(preset_3d->varying_definition),
        .interface_contract = std::string(preset_3d->contract_identity),
        .interface_fingerprint = std::string(preset_3d->contract_fingerprint),
        .shader_output = noveltea::MaterialShaderOutput::SdrAndLinearHdr,
    };
    const auto dual_3d_res = compiler.compile_source_program(dual_3d_req, options);
    REQUIRE(dual_3d_res.success());
    CHECK(dual_3d_res.outputs.size() == 6);

    // 3. SDR-only custom Engine2D compiles as SDR, but fails dual-mode certification for all 3
    // variants.
    auto sdr_req = dual_2d_req;
    sdr_req.fragment_source = "project:/shaders/sdr_only_2d.fs.sc";
    sdr_req.shader_output = noveltea::MaterialShaderOutput::Sdr;
    CHECK(compiler.compile_source_program(sdr_req, options).success());
    sdr_req.shader_output = noveltea::MaterialShaderOutput::SdrAndLinearHdr;
    const auto missing_res = compiler.compile_source_program(sdr_req, options);
    CHECK_FALSE(missing_res.success());
    for (const auto* target : {"glsl-330", "essl-300", "metal"})
        CHECK(std::any_of(
            missing_res.diagnostics.begin(), missing_res.diagnostics.end(), [&](const auto& d) {
                return d.code == noveltea::ShaderCompileDiagnosticCode::ContractViolation &&
                       d.variant == target;
            }));

    // 4. Optimized-out (dead) u_outputPipeline fails dual-mode certification.
    auto dead_req = dual_2d_req;
    dead_req.fragment_source = "project:/shaders/dead_pipeline_2d.fs.sc";
    CHECK_FALSE(compiler.compile_source_program(dead_req, options).success());

    // 5. Missing in JUST ONE variant (essl-300) fails and identifies essl-300.
    auto one_missing_req = dual_2d_req;
    one_missing_req.fragment_source = "project:/shaders/one_variant_missing_2d.fs.sc";
    const auto one_missing_res = compiler.compile_source_program(one_missing_req, options);
    CHECK_FALSE(one_missing_res.success());
    CHECK(std::any_of(
        one_missing_res.diagnostics.begin(), one_missing_res.diagnostics.end(), [](const auto& d) {
            return d.code == noveltea::ShaderCompileDiagnosticCode::ContractViolation &&
                   d.variant == "essl-300" && d.message.find("essl-300") != std::string::npos;
        }));
    CHECK(std::none_of(
        one_missing_res.diagnostics.begin(), one_missing_res.diagnostics.end(),
        [](const auto& d) { return d.variant == "glsl-330" || d.variant == "metal"; }));

    // 6. Vertex-only u_outputPipeline is rejected.
    auto vertex_req = dual_2d_req;
    vertex_req.vertex_source = "project:/shaders/vertex_pipeline_2d.vs.sc";
    vertex_req.fragment_source = "project:/shaders/sdr_only_2d.fs.sc";
    CHECK_FALSE(compiler.compile_source_program(vertex_req, options).success());

    // 7. Wrong type (mat4) and array (vec4[2]) u_outputPipeline are rejected.
    auto wrong_type_req = dual_2d_req;
    wrong_type_req.fragment_source = "project:/shaders/wrong_type_2d.fs.sc";
    CHECK_FALSE(compiler.compile_source_program(wrong_type_req, options).success());

    auto array_req = dual_2d_req;
    array_req.fragment_source = "project:/shaders/array_pipeline_2d.fs.sc";
    CHECK_FALSE(compiler.compile_source_program(array_req, options).success());
    array_req.fragment_source = "project:/shaders/singleton_pipeline_2d.fs.sc";
    const auto singleton = compiler.compile_source_program(array_req, options);
    CHECK_FALSE(singleton.success());
    CHECK(std::count_if(
              singleton.diagnostics.begin(), singleton.diagnostics.end(), [](const auto& item) {
                  return item.message.find("non-array vec4 u_outputPipeline") != std::string::npos;
              }) == 3);

    // 8. Non-scene role (postprocess) rejects dual-mode shaderOutput.
    const noveltea::ShaderSourceProgramRequest post_req{
        .vertex_source = std::string(preset_post->vertex_source),
        .fragment_source = std::string(preset_post->fragment_source),
        .varying_definition = std::string(preset_post->varying_definition),
        .interface_contract = std::string(preset_post->contract_identity),
        .interface_fingerprint = std::string(preset_post->contract_fingerprint),
        .shader_output = noveltea::MaterialShaderOutput::SdrAndLinearHdr,
    };
    CHECK_FALSE(compiler.compile_source_program(post_req, options).success());

    std::filesystem::remove_all(temp);
}

TEST_CASE("simulation fragments certify raw MRT and renderer impulse arrays across profiles")
{
    using namespace noveltea;
    const auto temp = unique_temp_dir("simulation-contract");
    auto options = make_options(temp);
    options.engine_shader_root = std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/shaders/bgfx";
    options.variants = shader_compile_variants_from_names({"glsl-330", "essl-300", "metal"});
    const auto* preset = material_preset_contract("simulation-trail-fade");
    REQUIRE(preset != nullptr);
    const auto fragment = options.project_root / "shaders/field.fs.sc";
    ShaderSourceProgramRequest request{
        .vertex_source = std::string(preset->vertex_source),
        .fragment_source = "project:/shaders/field.fs.sc",
        .varying_definition = std::string(preset->varying_definition),
        .interface_contract = std::string(preset->contract_identity),
        .interface_fingerprint = std::string(preset->contract_fingerprint),
    };
    const auto source = [](int stage, std::string_view author_array, std::string_view amount,
                           int last_attachment) {
        return "$input v_texcoord0\n"
               "#include \"bgfx_shader.sh\"\n"
               "#include \"simulation/simulation_inputs.sc\"\n"
               "SAMPLER2D(s_prevState2, 2);\n"
               "SAMPLER2D(s_custom, " +
               std::to_string(stage) +
               ");\n"
               "uniform vec4 u_amount" +
               std::string(author_array) +
               ";\n"
               "void main() {\n"
               "  vec4 field = texture2D(s_prevState0, v_texcoord0) - "
               "texture2D(s_prevState2, v_texcoord0) + texture2D(s_custom, v_texcoord0);\n"
               "  gl_FragData[0] = field * -2.0;\n"
               "  gl_FragData[1] = field + simulationImpulse(v_texcoord0) + u_impulseDir[0];\n"
               "  gl_FragData[2] = field * " +
               std::string(amount) +
               ";\n"
               "  gl_FragData[" +
               std::to_string(last_attachment) +
               "] = field * 10.0;\n"
               "}\n";
    };
    const ShaderCompilerService compiler;
    write_text(fragment, source(14, "", "u_amount", 3));
    const auto accepted = compiler.compile_source_program(request, options);
    for (const auto& diagnostic : accepted.diagnostics)
        INFO(diagnostic.message);
    REQUIRE(accepted.success());
    REQUIRE(accepted.outputs.size() == 6);
    for (const auto& output : accepted.outputs) {
        if (output.stage != ShaderStage::Fragment)
            continue;
        for (const auto* name : {"u_impulsePos", "u_impulseDir", "u_impulseCount"}) {
            const auto input =
                std::ranges::find(output.reflected_inputs, name, &ShaderReflectedInput::name);
            REQUIRE(input != output.reflected_inputs.end());
            CHECK(input->type == "vec4");
            CHECK(input->array_size == (std::string_view(name) == "u_impulseCount" ? 1 : 8));
        }
        CHECK(std::ranges::none_of(output.reflected_inputs,
                                   [](const auto& input) { return input.name == "s_videoAlpha"; }));
    }

    for (const int stage : {0, 1, 2, 3, 15}) {
        CAPTURE(stage);
        write_text(fragment, source(stage, "", "u_amount", 3));
        CHECK_FALSE(compiler.compile_source_program(request, options).success());
    }
    for (const auto* length : {"[1]", "[2]"}) {
        write_text(fragment, source(14, length, "u_amount[0]", 3));
        CHECK_FALSE(compiler.compile_source_program(request, options).success());
    }
    write_text(fragment, source(14, "", "u_amount", 4));
    for (const auto& variant : options.variants) {
        auto target = options;
        target.variants = {variant};
        CAPTURE(variant.name);
        CHECK_FALSE(compiler.compile_source_program(request, target).success());
    }
    write_text(fragment, source(14, "", "u_amount", 3));
    request.shader_output = MaterialShaderOutput::SdrAndLinearHdr;
    CHECK_FALSE(compiler.compile_source_program(request, options).success());
    std::filesystem::remove_all(temp);
}

TEST_CASE("particle shaders certify their presets and custom hooks across profiles")
{
    using namespace noveltea;
    const auto temp = unique_temp_dir("particle-contract");
    auto options = make_options(temp);
    options.engine_shader_root = std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/shaders/bgfx";
    options.variants = shader_compile_variants_from_names({"glsl-330", "essl-300", "metal"});
    const ShaderCompilerService compiler;
    const auto request_for = [](std::string_view id) {
        const auto* preset = material_preset_contract(id);
        REQUIRE(preset != nullptr);
        return ShaderSourceProgramRequest{
            .vertex_source = std::string(preset->vertex_source),
            .fragment_source = std::string(preset->fragment_source),
            .varying_definition = std::string(preset->varying_definition),
            .interface_contract = std::string(preset->contract_identity),
            .interface_fingerprint = std::string(preset->contract_fingerprint),
            .parameter_lut = true,
        };
    };
    const auto check_success = [&](const ShaderSourceProgramRequest& request) {
        const auto compiled = compiler.compile_source_program(request, options);
        for (const auto& diagnostic : compiled.diagnostics)
            UNSCOPED_INFO(diagnostic.message);
        CHECK(compiled.success());
        CHECK(compiled.outputs.size() == 6);
        return compiled;
    };

    auto draw = request_for("particle-draw-standard");
    draw.shader_output = MaterialShaderOutput::SdrAndLinearHdr;
    check_success(draw);
    auto process = request_for("particle-process-standard");
    const auto standard = check_success(process);
    for (const auto& output : standard.outputs)
        if (output.stage == ShaderStage::Fragment) {
            const auto impulse = std::ranges::find(output.reflected_inputs, "u_impulsePos",
                                                   &ShaderReflectedInput::name);
            REQUIRE(impulse != output.reflected_inputs.end());
            CHECK(impulse->array_size == 8);
        }

    const auto fragment = options.project_root / "shaders/custom.fs.sc";
    process.fragment_source = "project:/shaders/custom.fs.sc";
    process.parameter_lut = false;
    // The comment proves that only live code after preprocessing is checked.
    const auto hooks = [](std::string_view statement, std::string_view outputs, int stage = 3) {
        return "$input v_texcoord0\n#include \"bgfx_shader.sh\"\n"
               "#include \"nt_particle_process.sh\"\n"
               "SAMPLER2D(s_wind, " +
               std::to_string(stage) +
               ");\nuniform vec4 u_push;\nuniform vec4 u_pointer;\n"
               "#define NT_EDGE(x) dFdx(x)\n"
               "// discard, dFdx and gl_FragCoord are unavailable here.\n"
               "NtParticle nt_particle_spawn(NtParticle particle) {\n"
               "  particle.lifetime = 2.0; return particle; }\n"
               "NtParticle nt_particle_step(NtParticle particle, float dt) {\n"
               "  particle.velocity += (u_push.xyz + u_pointer.xyz + "
               "nt_particle_mask(s_wind, particle.position.xy, 0.0).xyz) * dt;\n  " +
               std::string(statement) +
               "\n  return particle; }\n"
               "void main() {\n  NtParticle particle = nt_particle_process(v_texcoord0);\n" +
               std::string(outputs) + "}\n";
    };
    constexpr std::string_view all = "  gl_FragData[0] = nt_particle_state0(particle);\n"
                                     "  gl_FragData[1] = nt_particle_state1(particle);\n"
                                     "  gl_FragData[2] = nt_particle_state2(particle);\n";
    write_text(fragment, hooks("", all));
    check_success(process);

    const auto check_rejected = [&](const std::string& source, std::string_view message) {
        write_text(fragment, source);
        for (const auto& variant : options.variants) {
            auto target = options;
            target.variants = {variant};
            CAPTURE(variant.name, message);
            const auto rejected = compiler.compile_source_program(process, target);
            CHECK_FALSE(rejected.success());
            CHECK(diagnostic_mentions(rejected, std::string(message)));
        }
    };
    check_rejected(hooks("particle.custom = NT_EDGE(particle.age);", all), "'dFdx'");
    check_rejected(hooks("particle.custom = dFdy(particle.age);", all), "'dFdy'");
    check_rejected(hooks("particle.custom = fwidth(particle.age);", all), "'fwidth'");
    check_rejected(hooks("if (particle.age > 1.0) discard;", all), "'discard'");
    check_rejected(hooks("", "  particle.custom = gl_FragCoord.x;\n" + std::string(all)),
                   "'gl_FragCoord'");
    check_rejected(hooks("", all.substr(0, all.find("  gl_FragData[2]"))), "must write");
    check_rejected(hooks("", std::string(all) + "  gl_FragData[3] = vec4_splat(1.0);\n"),
                   "attachments 0 through 2");
    check_rejected(hooks("", all, 2), "stage 2");
    check_rejected(hooks("", all, 15), "stage 15");
    process.parameter_lut = true;
    check_rejected(hooks("", all, 15), "reserved for s_paramLut");
    process.shader_output = MaterialShaderOutput::SdrAndLinearHdr;
    CHECK_FALSE(compiler.compile_source_program(process, options).success());

    // Custom particle-draw fragments: a live output pipeline is required for HDR.
    const auto sprite = [](std::string_view color, int stage) {
        return "$input v_color0, v_texcoord0, v_particle, v_worldPos\n"
               "#include \"bgfx_shader.sh\"\n#include \"nt_particle_draw.sh\"\n"
               "SAMPLER2D(s_detail, " +
               std::to_string(stage) +
               ");\nvoid main() {\n"
               "  vec4 color = texture2D(s_detail, v_texcoord0.xy) * v_color0 * v_particle.x;\n"
               "  gl_FragColor = " +
               std::string(color) + ";\n}\n";
    };
    constexpr std::string_view output = "nt_particle_output(color, v_texcoord0.zw, v_worldPos)";
    draw.fragment_source = "project:/shaders/custom.fs.sc";
    write_text(fragment, sprite(output, 13));
    check_success(draw);
    write_text(fragment, sprite("color", 13));
    CHECK_FALSE(compiler.compile_source_program(draw, options).success());
    draw.shader_output = MaterialShaderOutput::Sdr;
    check_success(draw);
    for (const int stage : {0, 1, 3, 14, 15}) {
        CAPTURE(stage);
        write_text(fragment, sprite(output, stage));
        CHECK_FALSE(compiler.compile_source_program(draw, options).success());
    }
    std::filesystem::remove_all(temp);
}

TEST_CASE("Curve and Gradient parameters reserve the role parameter LUT stage conditionally")
{
    const auto temp = unique_temp_dir("parameter-lut");
    auto options = make_options(temp);
    options.engine_shader_root = std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/shaders/bgfx";
    options.variants =
        noveltea::shader_compile_variants_from_names({"glsl-330", "essl-300", "metal"});
    const noveltea::ShaderCompilerService compiler;

    // A sampled curve, a gradient and an author sampler on `stage`.
    const auto write_effect = [&](const std::string& name, const std::string& inputs,
                                  const std::string& samplers, unsigned stage, bool lut) {
        // Certified roles require their renderer inputs to stay live.
        std::string sampled;
        for (const auto* live : {"s_texColor", "s_source", "s_target"})
            if (samplers.find(live) != std::string::npos)
                sampled += std::string("color += texture2D(") + live + ", v_texcoord0);\n";
        if (samplers.find("u_progress") != std::string::npos)
            sampled += "color *= u_progress.x;\n";
        write_text(options.project_root / "shaders" / name,
                   "$input " + inputs +
                       "\n#include <bgfx_shader.sh>\n#include \"noveltea_shader.sc\"\n" + samplers +
                       "SAMPLER2D(s_author, " + std::to_string(stage) +
                       ");\nuniform vec4 u_curve;\nuniform vec4 u_ramp;\nvoid main() {\n"
                       "vec4 color = texture2D(s_author, v_texcoord0);\n" +
                       sampled +
                       (lut ? "color *= noveltea_sample_curve(u_curve, color.x);\n"
                              "color += noveltea_sample_gradient(u_ramp, color.y);\n"
                            : "color += u_curve + u_ramp;\n") +
                       "gl_FragColor = color;\n}\n");
    };
    const auto request_for = [](std::string_view preset_id, const std::string& name, bool lut) {
        const auto* preset = noveltea::material_preset_contract(preset_id);
        REQUIRE(preset != nullptr);
        return noveltea::ShaderSourceProgramRequest{
            .fragment_source = "project:/shaders/" + name,
            .varying_definition = std::string(preset->varying_definition),
            .interface_contract = std::string(preset->contract_identity),
            .interface_fingerprint = std::string(preset->contract_fingerprint),
            .parameter_lut = lut,
        };
    };

    struct Case {
        const char* preset;
        const char* inputs;
        unsigned stage;
        const char* renderer_samplers;
    };
    for (const auto& item :
         {Case{"engine-2d", "v_texcoord0, v_color0", 12, "SAMPLER2D(s_texColor, 0);\n"},
          Case{"postprocess-tint", "v_texcoord0", 12, "SAMPLER2D(s_texColor, 0);\n"},
          Case{"transition-dissolve", "v_texcoord0", 12,
               "SAMPLER2D(s_source, 0);\nSAMPLER2D(s_target, 1);\n"
               "uniform vec4 u_progress;\n"},
          Case{"engine-3d-unlit",
               "v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent", 10, ""},
          Case{"engine-3d-pbr", "v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent",
               10, ""}}) {
        CAPTURE(item.preset);
        const std::string id = item.preset;
        write_effect(id + "-plain.fs.sc", item.inputs, item.renderer_samplers, item.stage, false);
        write_effect(id + "-lut.fs.sc", item.inputs, item.renderer_samplers, item.stage - 1, true);
        write_effect(id + "-clash.fs.sc", item.inputs, item.renderer_samplers, item.stage, true);

        const auto plain =
            compiler.compile_source_program(request_for(id, id + "-plain.fs.sc", false), options);
        for (const auto& diagnostic : plain.diagnostics)
            UNSCOPED_INFO(diagnostic.message);
        CHECK(plain.success());

        // Stage 9 is a disabled MToon slot on the other Engine3D presets.
        const auto lut_request = request_for(id, id + "-lut.fs.sc", true);
        for (int pass = 0; pass < 2; ++pass) {
            const auto lut = compiler.compile_source_program(lut_request, options);
            for (const auto& diagnostic : lut.diagnostics)
                UNSCOPED_INFO(diagnostic.message);
            REQUIRE(lut.success());
            CHECK(lut.outputs.size() == 3);
            for (const auto& output : lut.outputs) {
                CHECK(output.cache_hit == (pass == 1));
                CHECK(std::ranges::none_of(output.reflected_inputs, [](const auto& input) {
                    return input.name == "s_paramLut";
                }));
            }
        }

        const auto clash =
            compiler.compile_source_program(request_for(id, id + "-clash.fs.sc", true), options);
        CHECK_FALSE(clash.success());
        CHECK(diagnostic_mentions(clash, "reserved for s_paramLut"));
    }

    const auto mtoon = compiler.compile_source_program(
        request_for("engine-3d-mtoon", "engine-3d-pbr-lut.fs.sc", true), options);
    CHECK_FALSE(mtoon.success());
    CHECK(diagnostic_mentions(mtoon, "does not support Curve or Gradient"));
    std::filesystem::remove_all(temp);
}
