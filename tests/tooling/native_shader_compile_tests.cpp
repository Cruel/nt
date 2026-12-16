#include "../support/json_catch_string_makers.hpp"
#include "tooling_native.hpp"
#include "../../tools/editor_tool/tooling_native_project_shader_validation.hpp"
#include "../../tools/project_authoring/source_authority.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {

class TempDirectory {
public:
    explicit TempDirectory(std::string_view name)
        : m_path(std::filesystem::temp_directory_path() /
                 ("noveltea-native-shader-compile-" + std::string(name) + "-" +
                  std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        std::filesystem::create_directories(m_path);
    }

    ~TempDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }

private:
    std::filesystem::path m_path;
};

} // namespace

TEST_CASE("native shader compile rejects an unsupported requested variant")
{
    const TempDirectory temp("invalid-variant");
    const jsoncons::json request = jsoncons::json::object({
        {"shaderProject",
         jsoncons::json::object(
             {{"schema", "noveltea.shader-source-programs"},
              {"programs",
               jsoncons::json::object(
                   {{"sample_effect",
                     jsoncons::json::object(
                         {{"vertexSource", "engine:/vs_quad.sc"},
                          {"fragmentSource", "engine:/fs_quad.sc"},
                          {"varyingDefinition", "engine:/varying.def.sc"},
                          {"interfaceContract", "test:sample-effect:1"},
                          {"interfaceFingerprint", "sha256:"
                                                   "00000000000000000000000000000000000000000000000"
                                                   "00000000000000001"}})}})}})},
        {"options", jsoncons::json::object(
                        {{"projectRoot", (temp.path() / "project").generic_string()},
                         {"outputRoot", (temp.path() / "generated").generic_string()},
                         {"cacheRoot", (temp.path() / "cache").generic_string()},
                         {"shaderVariants", jsoncons::json::array({"glsl-330", "unsupported"})}})},
    });

    const auto result =
        noveltea::tooling::compile_shaders(noveltea::core::json_access::dump(request));
    REQUIRE(result.exit_code == 0);
    const auto response = noveltea::core::json_access::parse(result.response_json).value();

    REQUIRE(noveltea::core::json_access::value_or(response, "ok", false));
    CHECK(noveltea::core::json_access::value_or(response, "success", true) == false);
    REQUIRE(response["outputs"].size() == 2);
    CHECK(response["outputs"][0]["variant"] == "glsl-330");
    CHECK(response["outputs"][1]["variant"] == "glsl-330");
    CHECK(response["outputs"][0]["stage"] != response["outputs"][1]["stage"]);
    REQUIRE(response["diagnostics"].size() == 1);
    CHECK(response["diagnostics"][0]["severity"] == "error");
    CHECK(response["diagnostics"][0]["code"] == "invalid_variant");
    CHECK(response["diagnostics"][0]["variant"] == "unsupported");
}

TEST_CASE("cached source shader preserves validated sampler reflection")
{
    const TempDirectory temp("sampler-evidence-cache");
    const jsoncons::json request = jsoncons::json::object({
        {"shaderProject",
         jsoncons::json::object(
             {{"schema", "noveltea.shader-source-programs"},
              {"programs",
               jsoncons::json::object(
                   {{"sample_effect",
                     jsoncons::json::object(
                         {{"vertexSource", "engine:/vs_quad.sc"},
                          {"fragmentSource", "engine:/fs_quad.sc"},
                          {"varyingDefinition", "engine:/varying.def.sc"},
                          {"interfaceContract", "test:sample-effect:1"},
                          {"interfaceFingerprint", "sha256:"
                                                   "00000000000000000000000000000000000000000000000"
                                                   "00000000000000001"}})}})}})},
        {"options",
         jsoncons::json::object({{"projectRoot", (temp.path() / "project").generic_string()},
                                 {"outputRoot", (temp.path() / "generated").generic_string()},
                                 {"cacheRoot", (temp.path() / "cache").generic_string()},
                                 {"shaderVariants", jsoncons::json::array({"glsl-330"})}})},
    });
    const auto compile = [&] {
        const auto result =
            noveltea::tooling::compile_shaders(noveltea::core::json_access::dump(request));
        REQUIRE(result.exit_code == 0);
        const auto response = noveltea::core::json_access::parse(result.response_json).value();
        REQUIRE(noveltea::core::json_access::value_or(response, "ok", false));
        REQUIRE(noveltea::core::json_access::value_or(response, "success", false));
        REQUIRE(response.at("outputs").size() == 2);
        return response;
    };

    const auto initial = compile();
    for (const auto& output : (initial.at("outputs")).array_range())
        REQUIRE_FALSE(output.at("cacheHit").as<bool>());

    const auto manifest_path = temp.path() / "cache/shader-cache/manifest.json";
    jsoncons::json manifest;
    {
        std::ifstream in(manifest_path);
        REQUIRE(in.good());
        in >> manifest;
    }
    REQUIRE(manifest.size() == 2);
    for (const auto& [_, entry] : manifest.object_range()) {
        REQUIRE(entry.at("samplerStageSchema") == "preprocessed-v1");
        REQUIRE(entry.at("samplerStages").is_array());
        REQUIRE(entry.at("samplerStageProof").is_string());
    }

    const auto cached = compile();
    for (std::size_t i = 0; i < cached.at("outputs").size(); ++i) {
        REQUIRE(cached.at("outputs").at(i).at("cacheHit") == true);
        REQUIRE(cached.at("outputs").at(i).at("reflectedInputs") ==
                initial.at("outputs").at(i).at("reflectedInputs"));
        REQUIRE(cached.at("outputs").at(i).at("byteHash") ==
                initial.at("outputs").at(i).at("byteHash"));
    }

    // A malformed or old manifest must regenerate sampler evidence rather
    // than silently dropping sampler bindings from the reflected interface.
    for (auto& entry : manifest.object_range())
        entry.value()["samplerStageProof"] = "corrupted";
    {
        std::ofstream out(manifest_path, std::ios::trunc);
        REQUIRE(out.good());
        out << noveltea::core::json_access::dump_pretty(manifest, 2);
    }
    const auto repaired = compile();
    for (std::size_t i = 0; i < repaired.at("outputs").size(); ++i) {
        REQUIRE(repaired.at("outputs").at(i).at("reflectedInputs") ==
                initial.at("outputs").at(i).at("reflectedInputs"));
    }
}

TEST_CASE("working shader overlays and include shadowing preserve disk sources")
{
    using Json = jsoncons::json;
    const TempDirectory temp("working-shadow");
    const auto root = temp.path() / "project";
    const auto write = [](const auto& path, std::string_view bytes) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary);
        file << bytes;
        REQUIRE(file.good());
    };
    const std::string fragment = "$input v_texcoord0, v_color0\n"
                                 "#include <bgfx_shader.sh>\n"
                                 "#include \"color.inc\"\n"
                                 "void main() { gl_FragColor = testColor(); }\n";
    const std::string fallback = "vec4 testColor() { return vec4(1.0, 0.0, 0.0, 1.0); }\n";
    const std::string shadow = "vec4 testColor() { return vec4(0.0, 1.0, 0.0, 1.0); }\n";
    write(root / "shaders/nested/main.sc", fragment);
    write(root / "shaders/color.inc", fallback);
    Json request = jsoncons::json::object(
        {{"shaderProject",
          jsoncons::json::object(
              {{"schema", "noveltea.shader-source-programs"},
               {"programs",
                jsoncons::json::object(
                    {{"effect",
                      jsoncons::json::object({{"fragmentSource", "project:/shaders/nested/main.sc"},
                                              {"varyingDefinition", "engine:/varying.def.sc"},
                                              {"interfaceContract", "test:working:1"}})}})}})},
         {"options",
          jsoncons::json::object({{"projectRoot", root.generic_string()},
                                  {"outputRoot", (temp.path() / "output").generic_string()},
                                  {"cacheRoot", (temp.path() / "cache").generic_string()},
                                  {"shaderVariants", Json::array({"glsl-330"})}})}});
    const auto compile = [&] {
        const auto result =
            noveltea::tooling::compile_shaders(noveltea::core::json_access::dump(request));
        REQUIRE(result.exit_code == 0);
        return noveltea::core::json_access::parse(result.response_json).value();
    };
    const auto initial = compile();
    INFO(noveltea::core::json_access::dump(initial));
    REQUIRE(initial.at("success") == true);
    const auto& initial_output = initial.at("outputs").at(0);
    const auto absent = Json(Json::object(
        {{"identity", "project:/shaders/nested/color.inc"}, {"contentHash", "absent"}}));
    const auto& proofs = initial_output.at("dependencyRevisions");
    CHECK(std::find((proofs).array_range().begin(), (proofs).array_range().end(), absent) !=
          (proofs).array_range().end());
    request["options"]["sourceOverlays"] =
        jsoncons::json::object({{"shaders/nested/color.inc", shadow}});
    const auto overlaid = compile();
    INFO(noveltea::core::json_access::dump(overlaid));
    REQUIRE(overlaid.at("success") == true);
    CHECK(overlaid.at("outputs").at(0).at("programIdentity") !=
          initial_output.at("programIdentity"));
    CHECK(overlaid.at("outputs").at(0).at("byteHash") != initial_output.at("byteHash"));
    CHECK_FALSE(std::filesystem::exists(root / "shaders/nested/color.inc"));
    CHECK(std::filesystem::is_empty(temp.path() / "cache/staging"));

    write(root / "shaders/nested/color.inc", shadow);
    request["options"].erase("sourceOverlays");
    const auto disk_shadow = compile();
    REQUIRE(disk_shadow.at("success") == true);
    CHECK(disk_shadow.at("outputs").at(0).at("programIdentity") ==
          overlaid.at("outputs").at(0).at("programIdentity"));
    request["options"]["deletedSources"] = Json::array({"shaders/nested/color.inc"});
    const auto deleted = compile();
    REQUIRE(deleted.at("success") == true);
    CHECK(deleted.at("outputs").at(0).at("programIdentity") ==
          initial_output.at("programIdentity"));
    CHECK(std::filesystem::exists(root / "shaders/nested/color.inc"));
    request["options"]["deletedSources"] =
        Json::array({"shaders/nested/color.inc", "shaders/color.inc"});
    const auto missing = compile();
    REQUIRE(missing.at("success") == false);
    REQUIRE(missing.at("diagnostics").size() == 1);
    CHECK(missing.at("diagnostics").at(0).at("sourcePath") == "project:/shaders/nested/main.sc");
    CHECK(missing.at("diagnostics").at(0).at("line") == 3);
    CHECK(std::filesystem::is_empty(temp.path() / "cache/staging"));

    // Exercise the resident stage cache, not only shaderc's disk manifest.
    // An absent shadow candidate must revoke a previously successful entry,
    // and a negative entry must be revoked by the addition of that include.
    using namespace noveltea::tooling;
    MaterialShaderValidationCache resident;
    const auto programs =
        Json(Json::object({{"effect", request.at("shaderProject").at("programs")}}));
    using noveltea::authoring::exact_source_revision;
    std::map<std::string, std::string> revisions{
        {"shaders/nested/main.sc", exact_source_revision(fragment)},
        {"shaders/color.inc", exact_source_revision(fallback)}};
    std::filesystem::remove(root / "shaders/nested/color.inc");
    WorkingShaderSources working;
    const auto run = [&](std::size_t expected_compiles) {
        MaterialShaderValidationCache::Work work;
        auto result = resident.validate(root, programs, revisions, work, &working);
        INFO(noveltea::core::json_access::dump(result));
        CHECK(work.compiler_runs == expected_compiles);
        return result;
    };
    REQUIRE(run(1).at("success") == true);
    REQUIRE(run(0).at("success") == true);
    working.overlays["shaders/nested/color.inc"] = shadow;
    revisions["shaders/nested/color.inc"] = exact_source_revision(shadow);
    REQUIRE(run(1).at("success") == true);
    REQUIRE(run(0).at("success") == true);
    working.overlays.clear();
    revisions.erase("shaders/nested/color.inc");
    working.deletions.insert("shaders/color.inc");
    revisions["shaders/color.inc"] = "absent";
    REQUIRE(run(1).at("success") == false);
    REQUIRE(run(0).at("success") == false);
    write(root / "shaders/nested/color.inc", shadow);
    revisions["shaders/nested/color.inc"] = exact_source_revision(shadow);
    REQUIRE(run(1).at("success") == true);
    REQUIRE(run(0).at("success") == true);
}

TEST_CASE("working shader misses cannot publish saved shader artifacts", "[working-validation]")
{
    using Json = jsoncons::json;
    using namespace noveltea::tooling;
    const TempDirectory temp("working-isolation");
    const auto root = temp.path() / "project";
    const auto shader = root / "shaders/main.sc";
    const std::string fragment = "$input v_texcoord0, v_color0\n"
                                 "#include <bgfx_shader.sh>\n"
                                 "void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }\n";
    std::filesystem::create_directories(shader.parent_path());
    {
        std::ofstream out(shader, std::ios::binary);
        out << fragment;
    }
    const auto read = [](const auto& path) {
        std::ifstream in(path, std::ios::binary);
        REQUIRE(in.good());
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto revision = noveltea::authoring::exact_source_revision(fragment);
    const std::map<std::string, std::string> revisions{{"shaders/main.sc", revision}};
    const Json programs = jsoncons::json::object(
        {{"effect",
          jsoncons::json::object(
              {{"effect", jsoncons::json::object({{"fragmentSource", "project:/shaders/main.sc"},
                                                  {"varyingDefinition", "engine:/varying.def.sc"},
                                                  {"interfaceContract", "test:working:1"}})}})}});
    WorkingShaderSources working;
    MaterialShaderValidationCache empty;
    MaterialShaderValidationCache::Work cold_work;
    const auto empty_saved = empty.validate(root, programs, revisions, cold_work, &working);
    INFO(noveltea::core::json_access::dump(empty_saved));
    REQUIRE(empty_saved.at("success") == true);
    REQUIRE(cold_work.compiler_runs == 1);
    CHECK_FALSE(std::filesystem::exists(root / ".noveltea/build"));
    CHECK_FALSE(std::filesystem::exists(root / ".noveltea/cache/shader-cache"));

    MaterialShaderValidationCache saved;
    MaterialShaderValidationCache::Work saved_work;
    const auto original = saved.validate(root, programs, revisions, saved_work);
    INFO(noveltea::core::json_access::dump(original));
    REQUIRE(original.at("success") == true);
    const auto ledger = saved.ledger();
    std::map<std::filesystem::path, std::string> saved_artifacts;
    for (const auto& output : (original.at("outputs")).array_range()) {
        const auto path = std::filesystem::path(output.at("outputPath").as<std::string>());
        saved_artifacts.emplace(path, read(path));
    }
    const auto manifest = root / ".noveltea/cache/shader-cache/manifest.json";
    saved_artifacts.emplace(manifest, read(manifest));

    MaterialShaderValidationCache hydrated;
    REQUIRE(hydrated.restore_ledger(root, ledger));
    MaterialShaderValidationCache::Work reuse;
    REQUIRE(hydrated.validate(root, programs, revisions, reuse, &working).at("success") == true);
    CHECK(reuse.compiler_runs == 0);
    CHECK(reuse.reused_programs == 1);

    working.overlays["shaders/main.sc"] = fragment + "// unsaved overlay\n";
    auto dirty_revisions = revisions;
    dirty_revisions["shaders/main.sc"] =
        noveltea::authoring::exact_source_revision(working.overlays.at("shaders/main.sc"));
    MaterialShaderValidationCache::Work dirty;
    const auto overlaid = hydrated.validate(root, programs, dirty_revisions, dirty, &working);
    INFO(noveltea::core::json_access::dump(overlaid));
    REQUIRE(overlaid.at("success") == true);
    CHECK(dirty.compiler_runs == 1);
    for (const auto& output : (overlaid.at("outputs")).array_range())
        CHECK(output.at("outputPath").as<std::string>().find("editor-working-shaders") !=
              std::string::npos);
    MaterialShaderValidationCache::Work dirty_again;
    REQUIRE(
        hydrated.validate(root, programs, dirty_revisions, dirty_again, &working).at("success") ==
        true);
    CHECK(dirty_again.compiler_runs == 0);
    CHECK(read(shader) == fragment);
    MaterialShaderValidationCache restarted;
    MaterialShaderValidationCache::Work restart_work;
    const auto restarted_result =
        restarted.validate(root, programs, dirty_revisions, restart_work, &working);
    REQUIRE(restarted_result.at("success") == true);
    for (const auto& output : (restarted_result.at("outputs")).array_range())
        CHECK(output.at("cacheHit") == true);

    // A Material-only request change cannot publish saved artifacts either.
    auto new_programs = programs;
    new_programs["effect"]["effect"]["interfaceFingerprint"] = "new-material";
    working.overlays.clear();
    MaterialShaderValidationCache::Work material_edit;
    REQUIRE(
        hydrated.validate(root, new_programs, revisions, material_edit, &working).at("success") ==
        true);
    CHECK(material_edit.compiler_runs == 1);
    for (const auto& [path, bytes] : saved_artifacts)
        CHECK(read(path) == bytes);

    const auto tampered_path =
        std::filesystem::path(original.at("outputs").at(0).at("outputPath").as<std::string>());
    {
        std::ofstream out(tampered_path, std::ios::binary | std::ios::trunc);
        out << "tampered";
    }
    MaterialShaderValidationCache tampered;
    REQUIRE(tampered.restore_ledger(root, ledger));
    MaterialShaderValidationCache::Work repaired;
    const auto isolated = tampered.validate(root, programs, revisions, repaired, &working);
    INFO(noveltea::core::json_access::dump(isolated));
    REQUIRE(isolated.at("success") == true);
    CHECK(repaired.compiler_runs == 1);
    CHECK(read(tampered_path) == "tampered");
    CHECK(read(manifest) == saved_artifacts.at(manifest));
}
