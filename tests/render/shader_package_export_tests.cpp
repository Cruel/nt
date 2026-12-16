#include "../support/json_catch_string_makers.hpp"
#include <catch2/catch_test_macros.hpp>

#include <noveltea/core/json_access.hpp>

#include <noveltea/core/package_export.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/render/material.hpp>
#include <noveltea/render/material_codec.hpp>
#include <noveltea/render/shader_manifest.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <span>
#include <string>
#include <vector>

#define MINIZ_NO_ZLIB_APIS
#if __has_include(<miniz/miniz.h>)
#include <miniz/miniz.h>
#else
#include <miniz.h>
#endif

using namespace noveltea;
using namespace noveltea::core;

namespace {

std::filesystem::path unique_temp_dir(std::string_view prefix)
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    auto path =
        std::filesystem::temp_directory_path() / (std::string(prefix) + "-" + std::to_string(now));
    std::filesystem::create_directories(path);
    return path;
}

void write_file(const std::filesystem::path& path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    REQUIRE(file.good());
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    REQUIRE(file.good());
}

jsoncons::json make_material_metadata()
{
    return noveltea::core::json_access::parse(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "ui/noise_panel":{
          "display_name":"Packaged RmlUi Noise Panel",
          "interface_contract":"noveltea.material-preset:rmlui-decorator:1",
          "interface_fingerprint":"sha256:13861c8862bc8406cc2a3575a6a81e504c8f85943b9fcb5f9b4de8bf075245f8",
          "roles":["rmlui-decorator"],
          "role_bindings":{},
          "stages":{
            "vertex":{
              "source":"shaders/source/noise.vs.sc",
              "source_text":"void main() {}",
              "compiled":{
                "glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/ui/noise_panel.vs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1},
                "essl-300":{"runtimePath":"project:/shaders/bgfx/essl-300/ui/noise_panel.vs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}
              }
            },
            "fragment":{
              "source":"shaders/source/noise.fs.sc",
              "source_text":"void main() {}",
              "compiled":{
                "glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/ui/noise_panel.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1},
                "essl-300":{"runtimePath":"project:/shaders/bgfx/essl-300/ui/noise_panel.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}
              }
            }
          },
          "uniforms":{
            "u_dimensions":{"type":"vec2","binding":"engine.paint_dimensions"}
          }
        }
      },
      "materials":{
        "ui/noise_panel":{"role":"rmlui-decorator","shader":"ui/noise_panel"}
      }
    })json")
        .value();
}

std::set<std::string> required_paths_for(const ShaderMaterialProject& project,
                                         std::initializer_list<std::string_view> variants)
{
    const auto package_path = [](std::string_view logical_path) {
        constexpr std::string_view project_prefix = "project:/";
        REQUIRE(logical_path.starts_with(project_prefix));
        return std::string(logical_path.substr(project_prefix.size()));
    };
    std::set<std::string> required;
    for (const auto& material : project.materials) {
        for (std::string_view variant : variants) {
            auto resolved = resolve_material_shader_program(project, material.id, variant);
            REQUIRE(resolved.program.has_value());
            required.insert(package_path(resolved.program->vertex.path));
            required.insert(package_path(resolved.program->fragment.path));
        }
    }
    return required;
}

void write_required_shader_bins(const std::filesystem::path& root,
                                const std::set<std::string>& required)
{
    for (const std::string& path : required) {
        write_file(root / path, "shader-bytes:" + path);
    }
}

void pin_required_shader_hashes(jsoncons::json& metadata)
{
    constexpr std::string_view prefix = "project:/";
    for (auto& shader_entry : metadata.at("shaders").object_range()) {
        auto& shader = shader_entry.value();
        for (auto& stage_entry : shader.at("stages").object_range()) {
            auto& stage = stage_entry.value();
            for (auto& compiled_entry : stage.at("compiled").object_range()) {
                auto& compiled = compiled_entry.value();
                const auto logical_path = compiled.at("runtimePath").as<std::string>();
                REQUIRE(std::string_view(logical_path).starts_with(prefix));
                const auto bytes = "shader-bytes:" + logical_path.substr(prefix.size());
                compiled["byteHash"] = "sha256:" + noveltea::core::sha256_hex(std::as_bytes(
                                                       std::span(bytes.data(), bytes.size())));
                compiled["byteSize"] = bytes.size();
            }
        }
    }
}

jsoncons::json make_project()
{
    std::ifstream fixture(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                          "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(fixture.good());
    auto project = noveltea::core::json_access::parse(fixture).value();

    return project;
}

std::map<std::string, std::vector<std::byte>> read_package_entries(std::span<const std::byte> bytes)
{
    mz_zip_archive archive{};
    REQUIRE(mz_zip_reader_init_mem(&archive, bytes.data(), bytes.size(), 0));
    std::map<std::string, std::vector<std::byte>> entries;
    const auto count = mz_zip_reader_get_num_files(&archive);
    for (mz_uint index = 0; index < count; ++index) {
        mz_zip_archive_file_stat stat{};
        REQUIRE(mz_zip_reader_file_stat(&archive, index, &stat));
        size_t size = 0;
        void* data = mz_zip_reader_extract_to_heap(&archive, index, &size, 0);
        REQUIRE(data != nullptr);
        const auto* first = static_cast<const std::byte*>(data);
        entries.emplace(stat.m_filename, std::vector<std::byte>(first, first + size));
        mz_free(data);
    }
    REQUIRE(mz_zip_reader_end(&archive));
    return entries;
}

} // namespace

TEST_CASE("ProjectPackageWriter exports runtime shader material metadata and required variants")
{
    jsoncons::json metadata = make_material_metadata();
    pin_required_shader_hashes(metadata);
    const auto parsed = parse_shader_material_project_json_value(metadata);
    REQUIRE(parsed.project.has_value());
    REQUIRE_FALSE(parsed.has_errors());

    const auto temp = unique_temp_dir("material-package-export");
    const auto required = required_paths_for(*parsed.project, {"glsl-330", "essl-300"});
    write_required_shader_bins(temp / "shaders", required);

    PackageExportOptions options;
    options.project_name = "Material Package";
    options.project_version = "1.0";
    options.created_by = "test";
    options.display = jsoncons::json(jsoncons::json::object(
        {{"reference_resolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
         {"world_raster_policy", "capped"},
         {"bar_color", "#000000"}}));
    options.accessibility = jsoncons::json(jsoncons::json::object(
        {{"ui_scale",
          jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
         {"text_scale",
          jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}}));
    options.shader_asset_root = temp / "shaders";
    options.shader_variants = {"glsl-330", "essl-300"};
    options.shader_material_metadata = metadata;
    options.required_shader_binary_paths = required;

    std::vector<std::byte> bytes;
    const auto exported = ProjectPackageWriter::write_to_memory(make_project(), options, bytes);
    REQUIRE(exported.success);
    CHECK(exported.diagnostics.empty());
    CHECK(exported.checksums.contains("shader-materials.json"));
    CHECK(exported.manifest["shader_materials"]["entry"] == "shader-materials.json");
    CHECK(exported.manifest["shader_materials"]["sources_stripped"] == true);

    const auto entries = read_package_entries(bytes);
    REQUIRE(entries.contains("shader-materials.json"));
    for (const std::string& path : required) {
        CHECK(entries.contains(path));
    }

    const auto& metadata_bytes = entries.at("shader-materials.json");
    const std::string metadata_text(reinterpret_cast<const char*>(metadata_bytes.data()),
                                    metadata_bytes.size());
    const auto runtime_metadata = noveltea::core::json_access::parse(metadata_text).value();
    CHECK(runtime_metadata["shaders"]["ui/noise_panel"]["stages"]["vertex"].find("source") ==
          (runtime_metadata["shaders"]["ui/noise_panel"]["stages"]["vertex"]).object_range().end());
    CHECK(runtime_metadata["shaders"]["ui/noise_panel"]["stages"]["vertex"].find("source_text") ==
          (runtime_metadata["shaders"]["ui/noise_panel"]["stages"]["vertex"]).object_range().end());

    const auto reparsed = parse_shader_material_project_json(metadata_text);
    REQUIRE(reparsed.project.has_value());
    CHECK_FALSE(reparsed.has_errors());
    const auto resolved = resolve_material_shader_program(*reparsed.project,
                                                          MaterialId("ui/noise_panel"), "essl-300");
    REQUIRE(resolved.program.has_value());
    CHECK(resolved.program->vertex.path == "project:/shaders/bgfx/essl-300/ui/noise_panel.vs.bin");

    std::filesystem::remove_all(temp);
}

TEST_CASE("ProjectPackageWriter exports required derived source-program shader binaries")
{
    jsoncons::json metadata = make_material_metadata();
    auto& shader = metadata["shaders"]["ui/noise_panel"];
    shader["stages"]["vertex"]["compiled"] = jsoncons::json::object({
        {"glsl-330",
         jsoncons::json::object({
             {"runtimePath", "project:/shaders/derived/glsl-330/program-abc.vs.bin"},
             {"byteHash",
              "sha256:0000000000000000000000000000000000000000000000000000000000000000"},
             {"byteSize", std::uint64_t{1}},
         })},
    });
    shader["stages"]["fragment"]["compiled"] = jsoncons::json::object({
        {"glsl-330",
         jsoncons::json::object({
             {"runtimePath", "project:/shaders/derived/glsl-330/program-abc.fs.bin"},
             {"byteHash",
              "sha256:0000000000000000000000000000000000000000000000000000000000000000"},
             {"byteSize", std::uint64_t{1}},
         })},
    });
    pin_required_shader_hashes(metadata);
    const auto parsed = parse_shader_material_project_json_value(metadata);
    for (const auto& diagnostic : parsed.diagnostics)
        UNSCOPED_INFO(diagnostic.path << ": " << diagnostic.message);
    REQUIRE(parsed.project.has_value());
    REQUIRE_FALSE(parsed.has_errors());

    const auto temp = unique_temp_dir("derived-material-package-export");
    const auto required = required_paths_for(*parsed.project, {"glsl-330"});
    write_required_shader_bins(temp / "shaders", required);

    PackageExportOptions options;
    options.project_name = "Derived Material Package";
    options.project_version = "1.0";
    options.created_by = "test";
    options.display = jsoncons::json(jsoncons::json::object(
        {{"reference_resolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
         {"world_raster_policy", "capped"},
         {"bar_color", "#000000"}}));
    options.accessibility = jsoncons::json(jsoncons::json::object(
        {{"ui_scale",
          jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
         {"text_scale",
          jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}}));
    options.shader_asset_root = temp / "shaders";
    options.shader_variants = {"glsl-330"};
    options.shader_material_metadata = metadata;
    options.required_shader_binary_paths = required;

    std::vector<std::byte> bytes;
    const auto exported = ProjectPackageWriter::write_to_memory(make_project(), options, bytes);
    REQUIRE(exported.success);
    CHECK(exported.diagnostics.empty());

    const auto entries = read_package_entries(bytes);
    CHECK(entries.contains("shaders/derived/glsl-330/program-abc.vs.bin"));
    CHECK(entries.contains("shaders/derived/glsl-330/program-abc.fs.bin"));
    CHECK_FALSE(entries.contains("shaders/bgfx/glsl-330/program-abc.vs.bin"));

    std::filesystem::remove_all(temp);
}

TEST_CASE("ProjectPackageWriter fails when required material shader binaries are missing")
{
    const jsoncons::json metadata = make_material_metadata();
    const auto parsed = parse_shader_material_project_json_value(metadata);
    REQUIRE(parsed.project.has_value());

    const auto temp = unique_temp_dir("material-package-missing");
    const auto required = required_paths_for(*parsed.project, {"glsl-330", "essl-300"});
    for (const std::string& path : required) {
        if (path != "shaders/bgfx/essl-300/ui/noise_panel.fs.bin") {
            write_file(temp / "shaders" / path, "shader-bytes:" + path);
        }
    }

    PackageExportOptions options;
    options.project_name = "Material Package";
    options.project_version = "1.0";
    options.display = jsoncons::json(jsoncons::json::object(
        {{"reference_resolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
         {"world_raster_policy", "capped"},
         {"bar_color", "#000000"}}));
    options.accessibility = jsoncons::json(jsoncons::json::object(
        {{"ui_scale",
          jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
         {"text_scale",
          jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}}));
    options.shader_asset_root = temp / "shaders";
    options.shader_variants = {"glsl-330", "essl-300"};
    options.shader_material_metadata = metadata;
    options.required_shader_binary_paths = required;

    std::vector<std::byte> bytes;
    const auto exported = ProjectPackageWriter::write_to_memory(make_project(), options, bytes);
    CHECK_FALSE(exported.success);
    CHECK(bytes.empty());
    REQUIRE_FALSE(exported.diagnostics.empty());
    CHECK(std::any_of(exported.diagnostics.begin(), exported.diagnostics.end(),
                      [](const auto& diagnostic) {
                          return diagnostic.category == "shader" &&
                                 diagnostic.path == "shaders/bgfx/essl-300/ui/noise_panel.fs.bin";
                      }));

    std::filesystem::remove_all(temp);
}
