#include "material_semantics.hpp"
#include "room_session.hpp"

#include <jsoncons/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using namespace noveltea::authoring;
using Json = jsoncons::ojson;

void require(bool condition, std::string_view message)
{
    if (!condition)
        throw std::runtime_error(std::string(message));
}

bool has(const std::vector<Diagnostic>& diagnostics, std::string_view path)
{
    for (const auto& diagnostic : diagnostics)
        if (diagnostic.path == path)
            return true;
    return false;
}

std::string read(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    require(static_cast<bool>(input), "Cannot read Material fixture.");
    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

struct ProjectFixture {
    std::filesystem::path root;
    explicit ProjectFixture(const std::filesystem::path& source)
    {
        root = std::filesystem::temp_directory_path() /
               ("nt-489-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::copy(source, root, std::filesystem::copy_options::recursive);
    }
    ~ProjectFixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
};

void certify(const std::filesystem::path& fixture_root)
{
    ProjectFixture fixture(fixture_root);
    std::string error;
    const auto lookup = [&](std::string_view family,
                            std::string_view id) -> std::optional<std::string> {
        auto record =
            RoomSession::open_record(fixture.root, std::string(family), std::string(id), error);
        if (!record || !record->snapshot().valid)
            return std::nullopt;
        return record->snapshot().normalized_json;
    };
    auto material = RoomSession::open_record(fixture.root, "materials", "lab-inherited", error);
    require(material != nullptr && material->snapshot().valid,
            "Native generated Material contract admits sparse inheritance");
    const auto inherited = resolve_material("lab-inherited", material->snapshot().normalized_json,
                                            lookup, fixture.root);
    require(inherited.accepted, "Derived Material resolves a valid ancestor chain");
    const auto resolved = Json::parse(inherited.effective_json);
    require(resolved.at("preset") == "engine-2d" && resolved.at("role") == "engine-2d" &&
                resolved.at("shader").at("fragmentSource") ==
                    "project:/shaders/engine2d-draw-contract.fs.sc" &&
                resolved.at("parameters").at("u_strength").at("value") == 0.25,
            "Derived Material inherits role, shader stage and typed parameter values");

    auto preset = RoomSession::open_record(fixture.root, "materials", "lab-invert", error);
    require(preset && preset->snapshot().valid,
            "Custom shader Material normalizes sparse defaults");
    const auto custom =
        resolve_material("lab-invert", preset->snapshot().normalized_json, lookup, fixture.root);
    require(custom.accepted && Json::parse(custom.effective_json).at("custom") == true,
            "Project shader override inherits Preset vertex/varying and custom fragment");
    const auto missing_source =
        preset->patch(0, {{RoomPatch::Operation::Replace, "/data/shader/fragment/path",
                           "\"shaders/does-not-exist.fs.sc\""}});
    require(missing_source.accepted && missing_source.snapshot.valid,
            "Representable source-path edits remain editable during draft authoring");
    const auto missing_resolved = resolve_material(
        "lab-invert", missing_source.snapshot.normalized_json, lookup, fixture.root);
    require(!missing_resolved.accepted &&
                has(missing_resolved.diagnostics, "/data/shader/fragment/path"),
            "Missing Material shader source diagnoses the owning source path");

    auto invalid = Json::parse(material->snapshot().normalized_json);
    invalid.at("data").at("base")["material"] =
        Json::parse(R"({"$ref":{"collection":"materials","id":"lab-inherited"}})");
    const auto cyclic =
        resolve_material("lab-inherited", invalid.to_string(), lookup, fixture.root);
    require(!cyclic.accepted && has(cyclic.diagnostics, "/data/base/material/$ref"),
            "Self-inheritance is rejected without recursive traversal");

    invalid = Json::parse(material->snapshot().normalized_json);
    invalid.at("data")["parameters"] =
        Json::parse(R"({"u_strength":{"type":"vec3","value":[1,2,3]}})");
    const auto mismatch =
        resolve_material("lab-inherited", invalid.to_string(), lookup, fixture.root);
    require(!mismatch.accepted && has(mismatch.diagnostics, "/data/parameters/u_strength/type"),
            "Child cannot reinterpret inherited parameter logical type");

    invalid = Json::parse(preset->snapshot().normalized_json);
    invalid.at("data")["shader"] = Json::object();
    auto invalid_override = validate_record("MaterialsRecord", invalid.to_string());
    require(!invalid_override.accepted && has(invalid_override.diagnostics, "/data/shader"),
            "Empty shader override is rejected by generated native operation");
    invalid.at("data").erase("shader");
    invalid.at("data")["textures"] = Json::parse(R"({"s_texColor":{}})");
    invalid_override = validate_record("MaterialsRecord", invalid.to_string());
    require(!invalid_override.accepted &&
                has(invalid_override.diagnostics, "/data/textures/s_texColor"),
            "Empty texture override is rejected by native refinement");

    const auto resolve_textures = [&](const char* id, const RoomSession& session,
                                      const char* textures, const char* parameters = "{}") {
        auto record = Json::parse(session.snapshot().normalized_json);
        record.at("data")["textures"] = Json::parse(textures);
        record.at("data")["parameters"] = Json::parse(parameters);
        require(validate_record("MaterialsRecord", record.to_string()).accepted,
                "Texture interpretation fields are part of the Material schema");
        return resolve_material(id, record.to_string(), lookup, fixture.root);
    };
    constexpr const char* alpha_input =
        R"({"u_alpha":{"type":"vec4","binding":"engine.premultiplied_textures"}})";
    constexpr const char* premultiplied =
        R"({"s_detail":{"colorSpace":"srgb","alphaInterpretation":"premultiplied"},
            "s_data":{"address":"repeat"}})";
    const auto interpreted =
        resolve_textures("lab-inherited", *material, premultiplied, alpha_input);
    require(interpreted.accepted, "Custom slots choose color space and alpha interpretation");
    const auto slots = Json::parse(interpreted.effective_json).at("textures");
    require(
        slots.at("s_detail").at("colorSpace") == "srgb" &&
            slots.at("s_detail").at("alphaInterpretation") == "premultiplied" &&
            slots.at("s_data").at("colorSpace") == "linear" &&
            slots.at("s_data").at("alphaInterpretation") == "straight" &&
            !slots.at("s_texColor").contains("colorSpace"),
        "Author slots default to linear straight texels; renderer slots have no interpretation");
    const auto luts = resolve_textures("lab-inherited", *material, "{}",
                                       R"({"u_curve":{"type":"curve","value":
            [{"t":0,"value":-2,"mode":"smooth"},{"t":1,"value":3,"mode":"linear"}]},
            "u_ramp":{"type":"gradient","value":[{"t":0,"rgba":[1,0.5,0,1]}]}})");
    require(luts.accepted && Json::parse(luts.effective_json).at("parameterLut") == true &&
                !Json::parse(interpreted.effective_json).contains("parameterLut"),
            "Only Materials with a Curve or Gradient request the parameter strip");
    const auto unordered = resolve_textures("lab-inherited", *material, "{}",
                                            R"({"u_curve":{"type":"curve","value":
            [{"t":1,"value":0,"mode":"linear"},{"t":0,"value":1,"mode":"linear"}]}})");
    require(!unordered.accepted && has(unordered.diagnostics, "/data/parameters/u_curve/value"),
            "Curve stops must be in ascending order");
    auto mtoon = Json::parse(preset->snapshot().normalized_json);
    mtoon.at("data")["base"] = Json::parse(R"({"kind":"preset","preset":"engine-3d-mtoon"})");
    mtoon.at("data")["textures"] = Json::object();
    mtoon.at("data")["parameters"] =
        Json::parse(R"({"u_ramp":{"type":"gradient","value":[{"t":0,"rgba":[1,0,0,1]}]}})");
    const auto full = resolve_material("lab-toon", mtoon.to_string(), lookup, fixture.root);
    require(!full.accepted && has(full.diagnostics, "/data/parameters/u_ramp/type"),
            "MToon has no sampler stage left for the parameter strip");
    const auto unread = resolve_textures("lab-inherited", *material, premultiplied);
    require(unread.accepted &&
                has(unread.diagnostics, "/data/textures/s_detail/alphaInterpretation"),
            "A shader that cannot see premultiplied alpha is reported as a warning");
    const auto reinterpreted =
        resolve_textures("lab-inherited", *material, R"({"s_texColor":{"colorSpace":"srgb"}})");
    require(!reinterpreted.accepted &&
                has(reinterpreted.diagnostics, "/data/textures/s_texColor/colorSpace"),
            "Renderer-owned textures cannot be reinterpreted");

    auto project = ProjectSession::open(fixture.root, error);
    require(project != nullptr, error);
    auto inspected = project->inspect_record("materials/lab-inherited");
    require(inspected.accepted && inspected.snapshot.valid,
            "Project session cross-record Material resolution validates existing fixture");
    const auto shader_request = project->material_compiler_request("lab-inherited");
    require(shader_request.has_value(), "Native session prepares a compiler-program request");
    const auto program = Json::parse(*shader_request).at("programs").at("lab-inherited");
    require(
        program.at("vertexSource") == "engine:/vs_quad.sc" &&
            program.at("fragmentSource") == "project:/shaders/engine2d-draw-contract.fs.sc" &&
            program.at("interfaceContract") == "noveltea.material-preset:engine-2d:1" &&
            program.at("interfaceFingerprint").as<std::string>().starts_with("sha256:"),
        "Native program request uses the actual generated compiler contract and inherited stages");
    const auto initial_revision = project->snapshot().working_revision;
    auto edited =
        project->patch(initial_revision, {{RoomPatch::Operation::Add,
                                           "/materials/lab-inherited/data/parameters/u_strength",
                                           R"({"value":0.5})"}});
    require(edited.accepted && edited.snapshot.valid && edited.snapshot.dirty,
            "Material edit is admitted as an atomic working Project batch");
    const auto before_save = read(fixture.root / "records/materials/lab-inherited.yaml");
    const auto saved =
        project->save_owners(edited.snapshot.working_revision, {"materials/lab-inherited"}, false,
                             TransactionDecision::UseEditDecisions);
    require(saved.accepted && !saved.snapshot.dirty &&
                read(fixture.root / "records/materials/lab-inherited.yaml") != before_save,
            "Scoped Material Save changes only selected tracked YAML");
    auto reopened = RoomSession::open_record(fixture.root, "materials", "lab-inherited", error);
    require(reopened && reopened->snapshot().valid &&
                Json::parse(reopened->snapshot().normalized_json)
                        .at("data")
                        .at("parameters")
                        .at("u_strength")
                        .at("value") == 0.5,
            "Reopened Material preserves sparse override semantics");

    const auto shader_path = fixture.root / "shaders/engine2d-draw-contract.fs.sc";
    const auto source_before = read(shader_path);
    auto staged = project->stage_shader_source(project->snapshot().working_revision,
                                               "shaders/engine2d-draw-contract.fs.sc",
                                               source_before + "\n// unsaved test\n");
    require(
        staged.accepted && staged.snapshot.dirty &&
            project->shader_source_overlays().contains("shaders/engine2d-draw-contract.fs.sc") &&
            read(shader_path) == source_before,
        "Dirty shader overlay is revisioned and does not rewrite source bytes");
    auto obsolete = project->publish_material_compiler_result(initial_revision, "lab-inherited",
                                                              R"({"ok":true,"diagnostics":[]})");
    require(!obsolete.accepted, "Late compiler results cannot validate a newer shader revision");
    const auto compile_failure = project->publish_material_compiler_result(
        staged.snapshot.working_revision, "lab-inherited",
        R"({"ok":true,"success":false,"diagnostics":[{"severity":"error","code":"compiler_failed","sourcePath":"shaders/engine2d-draw-contract.fs.sc","message":"syntax failure"}]})");
    require(compile_failure.accepted && !compile_failure.snapshot.valid &&
                has(compile_failure.snapshot.diagnostics, "/materials/lab-inherited/data/shader") &&
                compile_failure.snapshot.diagnostics.back().source_path ==
                    "shaders/engine2d-draw-contract.fs.sc",
            "Existing native compiler diagnostics carry physical source provenance");
    const auto reflection = validate_material_shader_compiler_result(
        R"({"ok":true,"success":true,"diagnostics":[],"outputs":[{"reflectedInputs":[{"name":"u_strength","kind":"uniform","type":"vec2","arraySize":1,"registerIndex":0,"registerCount":1}]}]})",
        "lab-inherited", inherited.effective_json);
    require(!reflection.accepted &&
                has(reflection.diagnostics, "/materials/lab-inherited/data/parameters/u_strength"),
            "Native shader compiler reflection cannot redefine an author uniform as vec2");
    auto restored =
        project->stage_shader_source(project->snapshot().working_revision,
                                     "shaders/engine2d-draw-contract.fs.sc", source_before);
    require(restored.accepted && project->shader_source_overlays().empty() &&
                restored.snapshot.valid && read(shader_path) == source_before,
            "Removing dirty overlay invalidates stale compiler diagnostics");
    const auto new_shader = std::string("shaders/new-unsaved.fs.sc");
    const auto new_source = project->stage_shader_source(project->snapshot().working_revision,
                                                         new_shader, "// unsaved shader draft");
    require(new_source.accepted && new_source.snapshot.dirty &&
                !std::filesystem::exists(fixture.root / new_shader) &&
                project->shader_source_overlays().contains(new_shader),
            "New unsaved shader source can be staged without creating physical bytes");
    const auto removed_source =
        project->stage_shader_source(new_source.snapshot.working_revision, new_shader, "");
    require(removed_source.accepted && removed_source.snapshot.valid &&
                !removed_source.snapshot.dirty && project->shader_source_overlays().empty(),
            "Discarding an unsaved shader draft restores the clean Project source generation");

    // Verify role-aware u_outputPipeline ownership, shaderOutput inheritance, replacement
    // recertification, single-missing-variant rejection, and SDR-only postprocess preservation.
    const auto resolve_with = [&](const std::map<std::string, std::string>& records,
                                  const std::string& id) {
        return resolve_material(id, records.at(id),
                                [&](std::string_view collection,
                                    std::string_view target) -> std::optional<std::string> {
                                    if (collection != "materials")
                                        return std::nullopt;
                                    const auto it = records.find(std::string(target));
                                    return it == records.end()
                                               ? std::nullopt
                                               : std::optional<std::string>(it->second);
                                },
                                fixture.root, {});
    };
    std::map<std::string, std::string> dual_records;
    dual_records["dual-parent"] = R"({
      "id":"dual-parent","label":"Dual Parent","data":{
        "kind":"material","base":{"kind":"preset","preset":"engine-2d"},
        "shaderOutput":"sdr-and-linear-hdr",
        "shader":{"fragment":{"kind":"project","path":"shaders/engine2d-draw-contract.fs.sc"}},
        "parameters":{},"textures":{}
      }})";
    dual_records["dual-child"] = R"({
      "id":"dual-child","label":"Dual Child","data":{
        "kind":"material","base":{"kind":"material","material":{"$ref":{"collection":"materials","id":"dual-parent"}}},
        "parameters":{},"textures":{}
      }})";
    dual_records["sdr-child"] = R"({
      "id":"sdr-child","label":"SDR Child","data":{
        "kind":"material","base":{"kind":"material","material":{"$ref":{"collection":"materials","id":"dual-parent"}}},
        "shaderOutput":"sdr",
        "parameters":{},"textures":{}
      }})";
    dual_records["bad-2d-override"] = R"({
      "id":"bad-2d-override","label":"Bad 2D Override","data":{
        "kind":"material","base":{"kind":"preset","preset":"engine-2d"},
        "shaderOutput":"sdr-and-linear-hdr",
        "shader":{"fragment":{"kind":"project","path":"shaders/engine2d-draw-contract.fs.sc"}},
        "parameters":{"u_outputPipeline":{"type":"vec4","value":[1,0,0,0]}},"textures":{}
      }})";
    dual_records["bad-postprocess"] = R"({
      "id":"bad-postprocess","label":"Bad Postprocess","data":{
        "kind":"material","base":{"kind":"preset","preset":"postprocess-tint"},
        "shaderOutput":"sdr-and-linear-hdr",
        "parameters":{},"textures":{}
      }})";

    const auto dual_child = resolve_with(dual_records, "dual-child");
    require(dual_child.accepted &&
                Json::parse(dual_child.effective_json).at("shaderOutput") == "sdr-and-linear-hdr",
            "Inherited dual-mode shaderOutput resolves from parent Material");
    const auto dual_req =
        Json::parse(material_shader_program_request("dual-child", dual_child.effective_json))
            .at("programs")
            .at("dual-child");
    require(dual_req.at("shaderOutput") == "sdr-and-linear-hdr",
            "Dual-mode custom fragment carries shaderOutput in compiler request");

    const auto sdr_child = resolve_with(dual_records, "sdr-child");
    require(sdr_child.accepted && Json::parse(sdr_child.effective_json).at("shaderOutput") == "sdr",
            "Child Material can override inherited dual-mode back to sdr");

    const auto bad_2d = resolve_with(dual_records, "bad-2d-override");
    require(!bad_2d.accepted && has(bad_2d.diagnostics, "/data/parameters/u_outputPipeline") &&
                std::none_of(bad_2d.diagnostics.begin(), bad_2d.diagnostics.end(),
                             [](const auto& d) { return d.code == "material.parameter.orphan"; }),
            "Engine2D rejects authored u_outputPipeline override without orphan warning");

    const auto bad_post = resolve_with(dual_records, "bad-postprocess");
    require(!bad_post.accepted && has(bad_post.diagnostics, "/data/shaderOutput"),
            "Postprocess rejects shaderOutput");

    // Reflecting u_outputPipeline cleanly on all variants succeeds without orphan warnings.
    const auto ok_dual_reflection = validate_material_shader_compiler_result(
        R"({"ok":true,"success":true,"diagnostics":[],"outputs":[
          {"stage":"fragment","variant":"glsl-330","reflectedInputs":[{"name":"u_outputPipeline","kind":"uniform","type":"vec4","arraySize":1,"registerIndex":0,"registerCount":1}]},
          {"stage":"fragment","variant":"essl-300","reflectedInputs":[{"name":"u_outputPipeline","kind":"uniform","type":"vec4","arraySize":1,"registerIndex":0,"registerCount":1}]},
          {"stage":"fragment","variant":"metal","reflectedInputs":[{"name":"u_outputPipeline","kind":"uniform","type":"vec4","arraySize":1,"registerIndex":0,"registerCount":1}]}
        ]})",
        "dual-child", dual_child.effective_json);
    require(ok_dual_reflection.accepted && ok_dual_reflection.diagnostics.empty(),
            "Dual-mode reflection accepts u_outputPipeline as renderer-owned across all variants");

    // Missing u_outputPipeline in just ONE variant (essl-300) must be rejected before merging.
    const auto broken_variant_reflection = validate_material_shader_compiler_result(
        R"({"ok":true,"success":true,"diagnostics":[],"outputs":[
          {"stage":"fragment","variant":"glsl-330","reflectedInputs":[{"name":"u_outputPipeline","kind":"uniform","type":"vec4","arraySize":1,"registerIndex":0,"registerCount":1}]},
          {"stage":"fragment","variant":"essl-300","reflectedInputs":[]},
          {"stage":"fragment","variant":"metal","reflectedInputs":[{"name":"u_outputPipeline","kind":"uniform","type":"vec4","arraySize":1,"registerIndex":0,"registerCount":1}]}
        ]})",
        "dual-child", dual_child.effective_json);
    require(!broken_variant_reflection.accepted &&
                std::any_of(
                    broken_variant_reflection.diagnostics.begin(),
                    broken_variant_reflection.diagnostics.end(),
                    [](const auto& d) { return d.message.find("essl-300") != std::string::npos; }),
            "Dual-mode reflection rejects one missing variant even when siblings have "
            "u_outputPipeline");
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    try {
        certify(argv[1]);
        std::cout << "Native Material certification passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
