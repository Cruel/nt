#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <noveltea/core/compiled_package.hpp>
#include <noveltea/core/compiled_package_codec.hpp>
#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/json_access.hpp>
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/render/material_contract.hpp>

#include "../support/json_test_utils.hpp"

#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

using namespace noveltea;
using namespace noveltea::core;

namespace {

jsoncons::json read_json(std::string_view name)
{
    const std::string path = std::string(NOVELTEA_SOURCE_DIR) +
                             "/editor/src/renderer/test/fixtures/compiled-project-golden/" +
                             std::string(name) + ".json";
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    auto value = noveltea::core::json_access::parse(text).value();

    return value;
}

CompiledProject decode_project(std::string_view name)
{
    auto decoded = decode_compiled_project(read_json(name), std::string(name) + ".json");
    REQUIRE(decoded.has_value());
    return std::move(decoded).value();
}

jsoncons::json shader_manifest()
{
    return noveltea::core::json_access::parse(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "sprite-shader":{
          "display_name":"Sprite",
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013",
          "roles":["engine-2d"],
          "role_bindings":{},
          "stages":{
            "vertex":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.vs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}},
            "fragment":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}}
          },
          "uniforms":{},
          "samplers":{"s_texColor":{"type":"texture2d","stage":0,"binding":null}}
        },
        "layout-shader":{
          "display_name":"Layout",
          "interface_contract":"noveltea.material-preset:rmlui-decorator:1",
          "interface_fingerprint":"sha256:37a8c2c7376e6990f8eea88cb53906c7bad9fd470f8c062ffafbcda96362a98e",
          "roles":["rmlui-decorator"],
          "role_bindings":{},
          "stages":{
            "vertex":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.vs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}},
            "fragment":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}}
          },
          "uniforms":{},
          "samplers":{"s_texColor":{"type":"texture2d","stage":0,"binding":null}}
        }
      },
      "materials":{
        "sprite-material":{
          "display_name":"Sprite",
          "role":"engine-2d",
          "shader":"sprite-shader",
          "uniforms":{},
          "textures":{}
        },
        "layout-material":{
          "display_name":"Layout",
          "role":"rmlui-decorator",
          "shader":"layout-shader",
          "uniforms":{},
          "textures":{}
        },
        "wrong-hotspot-material":{
          "display_name":"Wrong Hotspot",
          "role":"engine-2d",
          "shader":"sprite-shader",
          "uniforms":{},
          "textures":{}
        }
      }
    })json")
        .value();
}

jsoncons::json package_manifest_for(const CompiledProject& project, bool with_materials)
{
    jsoncons::json entries =
        jsoncons::json::array({jsoncons::json::object({{"path", "game"}, {"size", 10}})});
    for (const auto& asset : project.assets())
        if (asset.kind != compiled::AssetKind::Video)
            entries.push_back(jsoncons::json::object({{"path", asset.path}, {"size", 10}}));
    if (with_materials) {
        entries.push_back(
            jsoncons::json::object({{"path", "shader-materials.json"}, {"size", 10}}));
        entries.push_back(jsoncons::json::object(
            {{"path", "shaders/bgfx/glsl-330/sprite.vs.bin"}, {"size", 10}}));
        entries.push_back(jsoncons::json::object(
            {{"path", "shaders/bgfx/glsl-330/sprite.fs.bin"}, {"size", 10}}));
    }
    jsoncons::json manifest = jsoncons::json::object({
        {"format", "noveltea.runtime-package"},
        {"runtime_api_version", noveltea::core::player_runtime_api_version},
        {"kind", "runtime"},
        {"created_by", "compiled-package-test"},
        {"project", jsoncons::json::object({{"name", project.identity().name},
                                            {"version", project.identity().version}})},
        {"display",
         jsoncons::json::object(
             {{"reference_resolution", jsoncons::json::object({{"width", 1920}, {"height", 1080}})},
              {"world_raster_policy", "capped"},
              {"bar_color", "#000000"}})},
        {"accessibility",
         jsoncons::json::object(
             {{"ui_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})},
              {"text_scale",
               jsoncons::json::object({{"enabled", true}, {"minimum", 1.0}, {"maximum", 2.0}})}})},
        {"shader_variants",
         with_materials ? jsoncons::json::array({"glsl-330"}) : jsoncons::json::array()},
        {"entries", std::move(entries)},
    });
    if (with_materials) {
        manifest["shader_materials"] =
            jsoncons::json::object({{"entry", "shader-materials.json"},
                                    {"schema", "noveltea.shader-materials"},
                                    {"sources_stripped", true}});
    }
    return manifest;
}

std::vector<RuntimePackageFile> inventory_for(const RuntimePackageManifest& manifest)
{
    std::vector<RuntimePackageFile> files;
    for (const auto& entry : manifest.entries)
        files.push_back({entry.path, entry.size, entry.checksum});
    return files;
}

bool has_code(const Diagnostics& diagnostics, std::string_view code)
{
    for (const auto& diagnostic : diagnostics)
        if (diagnostic.code == code)
            return true;
    return false;
}

CompiledProject localized_asset_project(bool use_variant)
{
    auto document = read_json("minimal");
    document["localization"]["sourceLocale"] = "fr";
    document["localization"]["defaultLocale"] = "fr";
    document["localization"]["locales"][0]["locale"] = "fr";
    document["localization"]["catalogs"][0]["locale"] = "fr";
    document["resources"]["assets"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "background"},
             {"kind", "image"},
             {"path", "assets/images/background.png"},
             {"aliases", jsoncons::json::array()},
             {"sampling", "linear"},
             {"width", 1920},
             {"height", 1080},
             {"localized",
              jsoncons::json::array(
                  {use_variant
                       ? jsoncons::json(jsoncons::json::object(
                             {{"locale", "fr"},
                              {"state", "variant"},
                              {"asset", jsoncons::json::object(
                                            {{"kind", "asset"}, {"id", "background-fr"}})}}))
                       : jsoncons::json(
                             jsoncons::json::object({{"locale", "fr"}, {"state", "source"}}))})}}),
        jsoncons::json::object({{"id", "background-fr"},
                                {"kind", "image"},
                                {"path", "assets/images/background-fr.png"},
                                {"aliases", jsoncons::json::array()},
                                {"sampling", "linear"},
                                {"width", 1920},
                                {"height", 1080}}),
    });
    auto decoded = decode_compiled_project(document, "localized-package-test.json");
    REQUIRE(decoded.has_value());
    return std::move(decoded).value();
}

CompiledProject video_animation_project()
{
    auto document = read_json("minimal");
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "video-source"},
                                {"kind", "video"},
                                {"path", "assets/video/source.mov"},
                                {"aliases", jsoncons::json::array()}}));
    document["resources"]["animations"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "video-animation"},
             {"canvas", jsoncons::json::object({{"width", 320}, {"height", 180}})},
             {"defaultMotionId", "idle"},
             {"motions",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "idle"},
                   {"kind", "video"},
                   {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "video-source"}})},
                   {"sourceRange", jsoncons::json::object({{"startMs", 100}, {"endMs", 1100}})},
                   {"markers", jsoncons::json::array()}})})}}),
    });
    auto decoded = decode_compiled_project(document, "video-animation-package-test.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            WARN(diagnostic.code << ": " << diagnostic.message << " @ " << diagnostic.source_path);
    REQUIRE(decoded.has_value());
    return std::move(decoded).value();
}

PreparedMediaCatalog prepared_video_catalog()
{
    const std::string hash(64, 'a');
    return PreparedMediaCatalog{{PreparedVideo{
        AssetId::create("video-source").value(),
        hash,
        PreparedBrowserVideo{"assets/.prepared-media/" + hash + "/opaque.webm", 320, 180},
        {{500}, {500}}}}};
}

void erase_manifest_entry(jsoncons::json& manifest, std::string_view path)
{
    auto& entries = manifest["entries"];
    for (auto iterator = (entries).array_range().begin();
         iterator != (entries).array_range().end();) {
        if (iterator->at("path").as<std::string>() == path)
            iterator = entries.erase(iterator);
        else
            ++iterator;
    }
}

} // namespace

TEST_CASE("strict package and shader manifests decode separately")
{
    auto project = decode_project("minimal");
    const auto package_document = package_manifest_for(project, false);
    auto manifest = decode_runtime_package_manifest(package_document);
    REQUIRE(manifest.has_value());
    CHECK(manifest.value().entries.size() == 1);
    CHECK_FALSE(manifest.value().shader_materials.has_value());

    auto shaders = decode_shader_material_manifest(shader_manifest());
    REQUIRE(shaders.has_value());
    CHECK(shaders.value().shaders.size() == 2);
    CHECK(shaders.value().materials.size() == 3);

    auto unknown_package = package_document;
    unknown_package["future"] = true;
    const auto rejected_package = decode_runtime_package_manifest(unknown_package);
    REQUIRE_FALSE(rejected_package.has_value());
    CHECK(has_code(rejected_package.error(), "runtime_package.unknown_field"));

    auto oversized_display = package_document;
    oversized_display["display"]["reference_resolution"]["width"] =
        compiled::max_reference_resolution_dimension + 1;
    const auto rejected_display = decode_runtime_package_manifest(oversized_display);
    REQUIRE_FALSE(rejected_display.has_value());
    CHECK(has_code(rejected_display.error(), "runtime_package.out_of_range"));

    auto unknown_shader = shader_manifest();
    unknown_shader["materials"]["sprite-material"]["future"] = true;
    const auto rejected_shader = decode_shader_material_manifest(unknown_shader);
    REQUIRE_FALSE(rejected_shader.has_value());
    CHECK(has_code(rejected_shader.error(), "shader_material.unknown_field"));

    auto missing_shader = shader_manifest();
    missing_shader["materials"]["sprite-material"]["shader"] = "missing-shader";
    const auto rejected_reference = decode_shader_material_manifest(missing_shader);
    REQUIRE_FALSE(rejected_reference.has_value());
    CHECK(has_code(rejected_reference.error(), "shader_material.unknown_shader_ref"));

    auto unsafe = package_document;
    unsafe["entries"][0]["path"] = "../game";
    const auto unsafe_result = decode_runtime_package_manifest(unsafe);
    REQUIRE_FALSE(unsafe_result.has_value());
    CHECK(has_code(unsafe_result.error(), "runtime_package.invalid_path"));

    auto checksum = package_document;
    checksum["checksums"] = jsoncons::json::object({{"game", "NOT-CRC"}});
    const auto checksum_result = decode_runtime_package_manifest(checksum);
    REQUIRE_FALSE(checksum_result.has_value());
    CHECK(has_code(checksum_result.error(), "runtime_package.invalid_checksum"));
}

TEST_CASE("strict package shader manifest admits only valid Engine3D pipeline fields")
{
    auto document = shader_manifest();
    const auto* preset = material_preset_contract("engine-3d-unlit");
    REQUIRE(preset);
    document["shaders"]["world"] =
        jsoncons::json::object({{"interface_contract", preset->contract_identity},
                                {"interface_fingerprint", preset->contract_fingerprint},
                                {"stages", jsoncons::json::object()},
                                {"uniforms", jsoncons::json::object()},
                                {"samplers", jsoncons::json::object()},
                                {"roles", jsoncons::json::array({"engine-3d"})},
                                {"role_bindings", jsoncons::json::object()}});
    document["materials"]["world"] = jsoncons::json::object({{"role", "engine-3d"},
                                                             {"shader", "world"},
                                                             {"shaderOutput", "sdr-and-linear-hdr"},
                                                             {"alphaMode", "mask"},
                                                             {"alphaCutoff", 0.25},
                                                             {"doubleSided", true}});
    document["materials"]["sprite-material"]["shaderOutput"] = "sdr";
    auto decoded = decode_shader_material_manifest(document);
    REQUIRE(decoded.has_value());
    const auto& materials = decoded.value().materials;
    REQUIRE(materials.size() == 4);
    const auto it = std::ranges::find_if(
        materials, [](const auto& material) { return material.id.string() == "world"; });
    REQUIRE(it != materials.end());
    const auto& world = *it;
    CHECK(world.shader_output == MaterialShaderOutput::SdrAndLinearHdr);
    CHECK(world.alpha_mode == MaterialAlphaMode::Mask);
    CHECK(world.alpha_cutoff == 0.25f);
    CHECK(world.double_sided);
    CHECK(world.alpha_mode_authored);
    CHECK(world.alpha_cutoff_authored);
    CHECK(world.double_sided_authored);
    const auto sprite_it = std::ranges::find_if(
        materials, [](const auto& material) { return material.id.string() == "sprite-material"; });
    REQUIRE(sprite_it != materials.end());
    CHECK(sprite_it->shader_output == MaterialShaderOutput::Sdr);

    auto sparse = document;
    sparse["materials"]["world"].erase("shaderOutput");
    sparse["materials"]["world"].erase("alphaMode");
    sparse["materials"]["world"].erase("alphaCutoff");
    sparse["materials"]["world"].erase("doubleSided");
    auto sparse_decoded = decode_shader_material_manifest(sparse);
    REQUIRE(sparse_decoded);
    const auto sparse_world =
        std::ranges::find_if(sparse_decoded.value().materials,
                             [](const auto& material) { return material.id.string() == "world"; });
    REQUIRE(sparse_world != sparse_decoded.value().materials.end());
    CHECK_FALSE(sparse_world->alpha_mode_authored);
    CHECK_FALSE(sparse_world->alpha_cutoff_authored);
    CHECK_FALSE(sparse_world->double_sided_authored);

    SECTION("invalid shaderOutput") { document["materials"]["world"]["shaderOutput"] = "hdr"; }
    SECTION("non-scene role cannot set shaderOutput")
    {
        document["materials"]["layout-material"]["shaderOutput"] = "sdr";
    }
    SECTION("invalid alpha mode") { document["materials"]["world"]["alphaMode"] = "unknown"; }
    SECTION("out of range cutoff") { document["materials"]["world"]["alphaCutoff"] = 1.1; }
    SECTION("invalid sidedness") { document["materials"]["world"]["doubleSided"] = "true"; }
    SECTION("2D role cannot set 3D pipeline fields")
    {
        document["materials"]["sprite-material"]["alphaMode"] = "mask";
    }
    SECTION("unrecognized fields remain rejected")
    {
        document["materials"]["world"]["future"] = true;
    }
    CHECK_FALSE(decode_shader_material_manifest(document).has_value());
}

TEST_CASE("private prepared media decodes strictly and assembles independently of canvas")
{
    const std::string video_hash(64, 'a');
    const std::string alpha_hash(64, 'b');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    const std::string alpha_path = "assets/.prepared-media/" + alpha_hash + "/alpha.webp";
    const auto prepared_json = R"json({
      "schema":"noveltea.private.prepared-media",
      "version":1,
      "videos":[{
        "assetId":"video-source",
        "representation":"opaque-vp9-webm",
        "contentHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        "browserVideo":{"path":"assets/.prepared-media/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/opaque.webm","width":640,"height":360},
        "samples":[
          {"durationMs":500},
          {"durationMs":700}
        ]
      }]
    })json";
    auto decoded = decode_prepared_media_catalog_json(prepared_json, "prepared-media.json");
    REQUIRE(decoded.has_value());
    REQUIRE(decoded.value().videos.size() == 1);
    CHECK(decoded.value().videos.front().samples.size() == 2);
    CHECK_FALSE(decoded.value().videos.front().alpha_webp.has_value());

    // Retired per-motion catalog shape must be rejected.
    const auto legacy_motions_json = R"json({
      "schema":"noveltea.private.prepared-media",
      "version":1,
      "motions":[{
        "animationId":"video-animation",
        "motionId":"idle",
        "representation":"opaque-vp9-webm",
        "contentHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        "browserVideo":{"path":"assets/.prepared-media/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/opaque.webm","width":320,"height":180},
        "frames":[{"durationMs":500}]
      }]
    })json";
    CHECK_FALSE(decode_prepared_media_catalog_json(legacy_motions_json, "prepared-media.json"));

    // Retired per-motion package paths and hash mismatches must be rejected.
    auto legacy_path = noveltea::core::json_access::parse(prepared_json).value();
    legacy_path["videos"][0]["browserVideo"]["path"] =
        "assets/.prepared-media/video-animation/idle/aaaaaaaaaaaaaaaa/opaque.webm";
    auto legacy_rejected = decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(legacy_path), "prepared-media.json");
    REQUIRE_FALSE(legacy_rejected.has_value());
    CHECK(has_code(legacy_rejected.error(), "prepared_media.invalid_path"));

    auto mismatched_hash_path = noveltea::core::json_access::parse(prepared_json).value();
    mismatched_hash_path["videos"][0]["browserVideo"]["path"] =
        "assets/.prepared-media/" + alpha_hash + "/opaque.webm";
    CHECK_FALSE(decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(mismatched_hash_path), "prepared-media.json"));

    auto alpha_json = noveltea::core::json_access::parse(prepared_json).value();
    alpha_json["videos"][0]["alphaWebp"] = jsoncons::json::object(
        {{"contentHash", alpha_hash}, {"path", alpha_path}, {"width", 640}, {"height", 360}});
    auto with_alpha = decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(alpha_json), "prepared-media.json");
    REQUIRE(with_alpha.has_value());
    REQUIRE(with_alpha.value().videos.front().alpha_webp.has_value());
    CHECK(with_alpha.value().videos.front().alpha_webp->content_hash == alpha_hash);
    CHECK(with_alpha.value().videos.front().alpha_webp->path == alpha_path);
    auto malformed_alpha = alpha_json;
    malformed_alpha["videos"][0]["alphaWebp"]["path"] = "../outside.webp";
    CHECK_FALSE(decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(malformed_alpha), "prepared-media.json"));
    malformed_alpha = alpha_json;
    malformed_alpha["videos"][0]["alphaWebp"]["path"] =
        "assets/.prepared-media/" + video_hash + "/alpha.webp";
    CHECK_FALSE(decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(malformed_alpha), "prepared-media.json"));
    malformed_alpha = alpha_json;
    malformed_alpha["videos"][0]["alphaWebp"]["extra"] = true;
    CHECK_FALSE(decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(malformed_alpha), "prepared-media.json"));

    auto obsolete = noveltea::core::json_access::parse(prepared_json).value();
    obsolete.erase("version");
    CHECK_FALSE(decode_prepared_media_catalog_json(noveltea::core::json_access::dump(obsolete),
                                                   "prepared-media.json"));
    obsolete = noveltea::core::json_access::parse(prepared_json).value();
    obsolete["videos"][0].erase("browserVideo");
    CHECK_FALSE(decode_prepared_media_catalog_json(noveltea::core::json_access::dump(obsolete),
                                                   "prepared-media.json"));
    obsolete = noveltea::core::json_access::parse(prepared_json).value();
    obsolete["version"] = 0;
    CHECK_FALSE(decode_prepared_media_catalog_json(noveltea::core::json_access::dump(obsolete),
                                                   "prepared-media.json"));

    auto unknown_representation = noveltea::core::json_access::parse(prepared_json).value();
    unknown_representation["videos"][0]["representation"] = "future-codec";
    auto rejected = decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(unknown_representation), "prepared-media.json");
    REQUIRE_FALSE(rejected.has_value());
    CHECK(has_code(rejected.error(), "prepared_media.unknown_value"));

    auto project = video_animation_project();
    auto manifest_json = package_manifest_for(project, false);
    const auto prepared = decoded.value();
    // Encoded dimensions (640x360) intentionally differ from Animation canvas (320x180).
    CHECK(prepared.videos.front().browser_video.width == 640);
    manifest_json["entries"].push_back(
        jsoncons::json::object({{"path", video_path}, {"size", 10}}));
    auto manifest = decode_runtime_package_manifest(manifest_json);
    REQUIRE(manifest.has_value());
    auto inventory = inventory_for(manifest.value());

    auto missing = assemble_compiled_package(project, manifest.value(), std::nullopt, inventory);
    REQUIRE_FALSE(missing.has_value());
    CHECK(has_code(missing.error(), "runtime_package.missing_prepared_video"));

    auto leaked = manifest_json;
    leaked["entries"].push_back(
        jsoncons::json::object({{"path", "assets/video/source.mov"}, {"size", 10}}));
    auto leaked_manifest = decode_runtime_package_manifest(leaked);
    REQUIRE(leaked_manifest);
    auto rejected_source =
        assemble_compiled_package(project, leaked_manifest.value(), std::nullopt,
                                  inventory_for(leaked_manifest.value()), prepared);
    REQUIRE_FALSE(rejected_source);
    CHECK(has_code(rejected_source.error(), "runtime_package.unexpected_video_source"));

    auto out_of_bounds = prepared;
    out_of_bounds.videos.front().browser_video.width = 9000;
    auto invalid = assemble_compiled_package(project, manifest.value(), std::nullopt, inventory,
                                             out_of_bounds);
    REQUIRE_FALSE(invalid.has_value());
    CHECK(has_code(invalid.error(), "runtime_package.invalid_browser_video"));

    auto missing_browser = manifest_json;
    erase_manifest_entry(missing_browser, video_path);
    auto missing_browser_manifest = decode_runtime_package_manifest(missing_browser);
    REQUIRE(missing_browser_manifest.has_value());
    invalid = assemble_compiled_package(project, missing_browser_manifest.value(), std::nullopt,
                                        inventory_for(missing_browser_manifest.value()), prepared);
    REQUIRE_FALSE(invalid.has_value());
    CHECK(has_code(invalid.error(), "runtime_package.invalid_browser_video"));

    invalid = assemble_compiled_package(project, manifest.value(), std::nullopt, inventory,
                                        with_alpha.value());
    REQUIRE_FALSE(invalid.has_value());
    CHECK(has_code(invalid.error(), "runtime_package.invalid_video_alpha"));
    auto alpha_manifest_json = manifest_json;
    alpha_manifest_json["entries"].push_back(
        jsoncons::json::object({{"path", alpha_path}, {"size", 14}}));
    auto alpha_manifest = decode_runtime_package_manifest(alpha_manifest_json);
    REQUIRE(alpha_manifest.has_value());
    auto orphan = assemble_compiled_package(project, alpha_manifest.value(), std::nullopt,
                                            inventory_for(alpha_manifest.value()), prepared);
    REQUIRE_FALSE(orphan);
    CHECK(has_code(orphan.error(), "runtime_package.unexpected_media_file"));

    auto mismatched_alpha = with_alpha.value();
    mismatched_alpha.videos.front().alpha_webp->width = 320;
    invalid = assemble_compiled_package(project, alpha_manifest.value(), std::nullopt,
                                        inventory_for(alpha_manifest.value()), mismatched_alpha);
    REQUIRE_FALSE(invalid.has_value());
    CHECK(has_code(invalid.error(), "runtime_package.invalid_video_alpha"));

    auto paired =
        assemble_compiled_package(project, alpha_manifest.value(), std::nullopt,
                                  inventory_for(alpha_manifest.value()), with_alpha.value());
    REQUIRE(paired.has_value());
    CHECK(paired.value().prepared_media().videos.front().alpha_webp->path == alpha_path);

    auto assembled = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                               std::nullopt, std::move(inventory), prepared);
    REQUIRE(assembled.has_value());
    CHECK(assembled.value().prepared_media().videos.size() == 1);
}

TEST_CASE("multiple video motions with distinct canvases and timings share one prepared video")
{
    auto document = read_json("minimal");
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "video-source"},
                                {"kind", "video"},
                                {"path", "assets/video/source.mov"},
                                {"aliases", jsoncons::json::array()}}));
    const auto video_motion = [](const char* id, std::uint64_t start_ms, std::uint64_t end_ms) {
        return jsoncons::json::object(
            {{"id", id},
             {"kind", "video"},
             {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "video-source"}})},
             {"sourceRange", jsoncons::json::object({{"startMs", start_ms}, {"endMs", end_ms}})},
             {"markers", jsoncons::json::array()}});
    };
    document["resources"]["animations"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "anim-a"},
             {"canvas", jsoncons::json::object({{"width", 320}, {"height", 180}})},
             {"defaultMotionId", "idle"},
             {"motions", jsoncons::json::array({video_motion("idle", 0, 500)})}}),
        jsoncons::json::object(
            {{"id", "anim-b"},
             {"canvas", jsoncons::json::object({{"width", 120}, {"height", 240}})},
             {"defaultMotionId", "alt"},
             {"motions", jsoncons::json::array({video_motion("alt", 100, 350)})}}),
    });
    auto project = decode_compiled_project(document, "shared-video-project.json");
    REQUIRE(project.has_value());
    const std::string video_hash(64, 'c');
    const std::string alpha_hash(64, 'd');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    const std::string alpha_path = "assets/.prepared-media/" + alpha_hash + "/alpha.webp";
    const jsoncons::json catalog_json = jsoncons::json::object(
        {{"schema", "noveltea.private.prepared-media"},
         {"version", 1},
         {"videos",
          jsoncons::json::array({jsoncons::json::object(
              {{"assetId", "video-source"},
               {"representation", "opaque-vp9-webm"},
               {"contentHash", video_hash},
               {"browserVideo",
                jsoncons::json::object({{"path", video_path}, {"width", 640}, {"height", 360}})},
               {"alphaWebp", jsoncons::json::object({{"contentHash", alpha_hash},
                                                     {"path", alpha_path},
                                                     {"width", 640},
                                                     {"height", 360}})},
               {"samples",
                jsoncons::json::array({jsoncons::json::object({{"durationMs", 250}}),
                                       jsoncons::json::object({{"durationMs", 250}})})}})})}});
    auto decoded = decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(catalog_json), "prepared-media.json");
    REQUIRE(decoded.has_value());
    REQUIRE(decoded.value().videos.size() == 1);

    auto manifest_json = package_manifest_for(project.value(), false);
    manifest_json["entries"].push_back(
        jsoncons::json::object({{"path", video_path}, {"size", 10}}));
    manifest_json["entries"].push_back(
        jsoncons::json::object({{"path", alpha_path}, {"size", 14}}));
    auto manifest = decode_runtime_package_manifest(manifest_json);
    REQUIRE(manifest.has_value());
    auto assembled =
        assemble_compiled_package(std::move(project).value(), manifest.value(), std::nullopt,
                                  inventory_for(manifest.value()), std::move(decoded).value());
    REQUIRE(assembled.has_value());
    CHECK(assembled.value().prepared_media().videos.size() == 1);
    CHECK(assembled.value().prepared_media().videos[0].browser_video.path == video_path);
    CHECK(assembled.value().prepared_media().videos[0].alpha_webp->path == alpha_path);
}

TEST_CASE("compiled package assembles gameplay and prepared resource registries")
{
    auto project = decode_project("comprehensive");
    auto manifest = decode_runtime_package_manifest(package_manifest_for(project, true));
    REQUIRE(manifest.has_value());
    auto shaders = decode_shader_material_manifest(shader_manifest());
    REQUIRE(shaders.has_value());
    auto files = inventory_for(manifest.value());

    auto loaded = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                            std::move(shaders).value(), std::move(files));
    REQUIRE(loaded.has_value());
    auto image_id = AssetId::create("image-main");
    auto layout_id = LayoutId::create("hud-inline");
    auto script_id = ScriptId::create("inline-module");
    auto material_id = noveltea::core::MaterialId::create("sprite-material");
    REQUIRE(image_id.has_value());
    REQUIRE(layout_id.has_value());
    REQUIRE(script_id.has_value());
    REQUIRE(material_id.has_value());
    CHECK(loaded.value().resources().find_asset(image_id.value()) != nullptr);
    CHECK(loaded.value().resources().find_layout(layout_id.value()) != nullptr);
    CHECK(loaded.value().resources().find_script(script_id.value()) != nullptr);
    CHECK(loaded.value().resources().find_material(material_id.value()) != nullptr);
    REQUIRE(loaded.value().resources().find_asset_by_alias("main-image") != nullptr);
    CHECK(loaded.value().resources().find_asset_by_alias("main-image")->id.text() == "image-main");
}

TEST_CASE("compiled package accepts system-owned preset shader binaries outside the package")
{
    auto project = decode_project("comprehensive");
    auto manifest = decode_runtime_package_manifest(package_manifest_for(project, true));
    REQUIRE(manifest.has_value());
    auto shader_document = shader_manifest();
    shader_document["shaders"]["layout-shader"]["stages"]["vertex"]["compiled"]["glsl-330"] =
        jsoncons::json::object(
            {{"runtimePath", "system:/shaders/bgfx/glsl-330/rmlui_noise_panel.vs.bin"}});
    shader_document["shaders"]["layout-shader"]["stages"]["fragment"]["compiled"]["glsl-330"] =
        jsoncons::json::object(
            {{"runtimePath", "system:/shaders/bgfx/glsl-330/rmlui_noise_panel.fs.bin"}});
    auto shaders = decode_shader_material_manifest(shader_document);
    REQUIRE(shaders.has_value());
    auto files = inventory_for(manifest.value());

    auto loaded = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                            std::move(shaders).value(), std::move(files));
    REQUIRE(loaded.has_value());
}

TEST_CASE("runtime package may omit localized base asset unused by supported locales")
{
    auto project = localized_asset_project(true);
    auto document = package_manifest_for(project, false);
    erase_manifest_entry(document, "assets/images/background.png");
    auto manifest = decode_runtime_package_manifest(document);
    REQUIRE(manifest.has_value());
    auto files = inventory_for(manifest.value());

    auto loaded = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                            std::nullopt, std::move(files));
    REQUIRE(loaded.has_value());
    auto background = AssetId::create("background");
    REQUIRE(background.has_value());
    const auto* resolved = loaded.value().project().resolve_asset(background.value(), "fr");
    REQUIRE(resolved != nullptr);
    CHECK(resolved->id.text() == "background-fr");
}

TEST_CASE("runtime package still requires localized base asset used by a supported locale")
{
    auto project = localized_asset_project(false);
    auto document = package_manifest_for(project, false);
    erase_manifest_entry(document, "assets/images/background.png");
    auto manifest = decode_runtime_package_manifest(document);
    REQUIRE(manifest.has_value());
    auto files = inventory_for(manifest.value());

    auto loaded = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                            std::nullopt, std::move(files));
    REQUIRE_FALSE(loaded.has_value());
    CHECK(has_code(loaded.error(), "runtime_package.missing_asset"));
}

TEST_CASE("runtime package retains source audio for explicit voice-only Source realizations")
{
    auto document = read_json("minimal");
    auto& localization = document["localization"];
    localization["sourceLocale"] = "fr";
    localization["defaultLocale"] = "fr";
    localization["locales"][0]["locale"] = "fr";
    localization["catalogs"][0]["locale"] = "fr";
    localization["audioLocales"] = jsoncons::json::array({"ja"});
    auto& assets = document["resources"]["assets"];
    for (const auto* id : {"voice", "voice-fr", "other", "other-fr", "other-ja"})
        assets.push_back(
            jsoncons::json::object({{"id", id},
                                    {"kind", "audio"},
                                    {"path", std::string("assets/audio/") + id + ".ogg"},
                                    {"aliases", jsoncons::json::array()}}));
    const auto variant = [](const char* locale, const char* id) {
        return jsoncons::json(jsoncons::json::object(
            {{"locale", locale},
             {"state", "variant"},
             {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", id}})}}));
    };
    for (auto& asset : (assets).array_range()) {
        if (asset["id"] == "voice")
            asset["localized"] = jsoncons::json::array({variant("fr", "voice-fr")});
        else if (asset["id"] == "other")
            asset["localized"] =
                jsoncons::json::array({variant("fr", "other-fr"), variant("ja", "other-ja")});
    }
    const bool explicit_source = GENERATE(false, true);
    if (explicit_source)
        for (auto& asset : (assets).array_range())
            if (asset["id"] == "voice")
                asset["localized"].push_back(
                    jsoncons::json::object({{"locale", "ja"}, {"state", "source"}}));
    auto decoded = decode_compiled_project(document, "voice-localized-package.json");
    REQUIRE(decoded);
    auto project = std::move(decoded).value();
    const auto voice = AssetId::create("voice").value();
    CHECK(
        project.resolve_audio_asset(voice, compiled::AudioPurpose::Voice, "fr", "ja")->id.text() ==
        (explicit_source ? "voice" : "voice-fr"));
    CHECK(project.resolve_audio_asset(voice, compiled::AudioPurpose::SoundEffect, "fr", "ja")
              ->id.text() == "voice-fr");
    auto manifest_document = package_manifest_for(project, false);
    erase_manifest_entry(manifest_document, "assets/audio/voice.ogg");
    auto manifest = decode_runtime_package_manifest(manifest_document);
    REQUIRE(manifest);
    auto files = inventory_for(manifest.value());
    auto assembled = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                               std::nullopt, std::move(files));
    if (explicit_source) {
        REQUIRE_FALSE(assembled);
        CHECK(has_code(assembled.error(), "runtime_package.missing_asset"));
    } else {
        REQUIRE(assembled);
    }
}

TEST_CASE("runtime package requires speech timing exactly where the project declares it")
{
    struct Case {
        const char* path;
        bool declared;
        bool present;
        bool accepted;
    };
    const auto test = GENERATE(Case{"assets/.prepared-audio/voice.ogg", true, true, true},
                               Case{"assets/audio/voice.ogg", false, false, true},
                               Case{"assets/.prepared-audio/voice.ogg", true, false, false},
                               Case{"assets/.prepared-audio/voice.ogg", false, true, false},
                               Case{"assets/audio/voice.ogg", true, true, false});
    CAPTURE(test.path, test.declared, test.present);
    auto document = read_json("minimal");
    jsoncons::json asset = jsoncons::json::object({{"id", "voice"},
                                                   {"kind", "audio"},
                                                   {"path", test.path},
                                                   {"aliases", jsoncons::json::array()}});
    if (test.declared)
        asset["speechTiming"] = true;
    document["resources"]["assets"].push_back(asset);
    auto project = decode_compiled_project(document, "speech-timing-package.json");
    REQUIRE(project);
    auto manifest_document = package_manifest_for(project.value(), false);
    if (test.present)
        manifest_document["entries"].push_back(jsoncons::json::object(
            {{"path", "assets/.prepared-audio/voice/speech.ntsp"}, {"size", 10}}));
    auto manifest = decode_runtime_package_manifest(manifest_document);
    REQUIRE(manifest);
    auto files = inventory_for(manifest.value());
    const auto assembled = assemble_compiled_package(
        std::move(project).value(), std::move(manifest).value(), std::nullopt, std::move(files));
    REQUIRE(static_cast<bool>(assembled) == test.accepted);
    if (!test.accepted)
        CHECK(has_code(assembled.error(), "runtime_package.invalid_speech_timing"));
}

TEST_CASE("compiled package validates every localized ActiveText Material occurrence")
{
    auto document = read_json("minimal");
    document["definitions"]["rooms"][0]["description"]["markup"] = "active-text";
    auto french_locale = jsoncons::json(document["localization"]["locales"][0]);
    french_locale["locale"] = "fr";
    french_locale["nativeName"] = "Français";
    french_locale["displayName"] = "French";
    document["localization"]["locales"].push_back(std::move(french_locale));
    auto french_catalog = jsoncons::json(document["localization"]["catalogs"][0]);
    french_catalog["locale"] = "fr";
    french_catalog["entries"][0]["value"] = "[fx=missing/material]Texte[/fx]";
    document["localization"]["catalogs"].push_back(std::move(french_catalog));

    auto decoded = decode_compiled_project(document, "localized-active-text.json");
    REQUIRE_FALSE(decoded.has_value());
    CHECK(has_code(decoded.error(), "rich_text.invalid_material_tag"));
}

TEST_CASE("compiled project distinguishes escaped brackets from unresolved object links")
{
    auto document = read_json("minimal");
    document["definitions"]["rooms"][0]["description"]["markup"] = "active-text";
    auto& value = document["localization"]["catalogs"][0]["entries"][0]["value"];
    value = "[[label|undeclared]]";
    REQUIRE(decode_compiled_project(document, "escaped-active-text.json").has_value());
    value = "[obj=undeclared]label[/obj]";
    const auto invalid = decode_compiled_project(document, "invalid-active-text.json");
    REQUIRE_FALSE(invalid.has_value());
    CHECK(has_code(invalid.error(), "rich_text.invalid_tag"));
}

TEST_CASE("compiled project validates localized inline icon Image references")
{
    auto document = read_json("minimal");
    document["definitions"]["rooms"][0]["description"]["markup"] = "active-text";
    auto& assets = document["resources"]["assets"];
    assets.push_back(jsoncons::json::object({{"id", "icon-image"},
                                             {"kind", "image"},
                                             {"path", "assets/images/icon.png"},
                                             {"aliases", jsoncons::json::array()},
                                             {"sampling", "linear"},
                                             {"width", 16},
                                             {"height", 16}}));
    assets.push_back(jsoncons::json::object({{"id", "icon-audio"},
                                             {"kind", "audio"},
                                             {"path", "assets/audio/icon.ogg"},
                                             {"aliases", jsoncons::json::array()}}));
    auto& localization = document["localization"];
    auto locale = jsoncons::json(localization["locales"][0]);
    locale["locale"] = "fr";
    locale["nativeName"] = "Français";
    locale["displayName"] = "French";
    localization["locales"].push_back(locale);
    auto catalog = jsoncons::json(localization["catalogs"][0]);
    catalog["locale"] = "fr";
    catalog["entries"][0]["value"] = "[icon=icon-image]";
    localization["catalogs"].push_back(catalog);
    auto valid = decode_compiled_project(document, "valid-localized-icon.json");
    REQUIRE(valid);
    CHECK(valid.value().active_text_icon_assets().contains(AssetId::create("icon-image").value()));
    auto lazy_document = document;
    (lazy_document["localization"]["catalogs"])
        .erase((lazy_document["localization"]["catalogs"]).array_range().begin() + (1));
    lazy_document["localization"]["locales"][1]["catalogPath"] = "localization/fr.json";
    auto lazy = decode_compiled_project(lazy_document, "lazy-localized-icon.json");
    REQUIRE(lazy);
    CHECK(lazy.value().active_text_icon_assets().empty());
    for (const auto* tag : {"[icon=missing]", "[icon=icon-audio]"}) {
        localization["catalogs"][1]["entries"][0]["value"] = tag;
        auto invalid = decode_compiled_project(document, "invalid-localized-icon.json");
        REQUIRE_FALSE(invalid);
        CHECK(has_code(invalid.error(), "rich_text.invalid_tag"));
        auto invalid_catalog = decode_localization_catalog_json(
            noveltea::core::json_access::dump(localization["catalogs"][1]), "localization/fr.json");
        REQUIRE(invalid_catalog);
        auto rejected =
            lazy.value().install_runtime_localization_catalog(std::move(invalid_catalog).value());
        REQUIRE_FALSE(rejected);
        CHECK(has_code(rejected.error(), "rich_text.invalid_tag"));
        CHECK(lazy.value().find_localization_catalog("fr") == nullptr);
    }
    auto valid_catalog = decode_localization_catalog_json(
        noveltea::core::json_access::dump(catalog), "localization/fr.json");
    REQUIRE(valid_catalog);
    REQUIRE(lazy.value().install_runtime_localization_catalog(std::move(valid_catalog).value()));
    CHECK(lazy.value().active_text_icon_assets().contains(AssetId::create("icon-image").value()));
}

TEST_CASE("compiled package rejects inventory and cross-document reference failures")
{
    SECTION("checksum mismatch")
    {
        auto project = decode_project("minimal");
        auto document = package_manifest_for(project, false);
        document["checksums"] = jsoncons::json::object({{"game", "1234abcd"}});
        auto manifest = decode_runtime_package_manifest(document);
        REQUIRE(manifest.has_value());
        auto files = inventory_for(manifest.value());
        files[0].checksum = "deadbeef";
        auto loaded = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                                std::nullopt, std::move(files));
        REQUIRE_FALSE(loaded.has_value());
        CHECK(has_code(loaded.error(), "runtime_package.checksum_mismatch"));
    }

    SECTION("missing gameplay material")
    {
        auto project = decode_project("comprehensive");
        auto manifest = decode_runtime_package_manifest(package_manifest_for(project, false));
        REQUIRE(manifest.has_value());
        auto files = inventory_for(manifest.value());
        auto loaded = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                                std::nullopt, std::move(files));
        REQUIRE_FALSE(loaded.has_value());
        CHECK(has_code(loaded.error(), "runtime_package.missing_gameplay_material"));
    }

    SECTION("missing Stage output postprocess Material")
    {
        auto document = read_json("minimal");
        document["resources"]["materialInterfaces"].push_back(
            json_access::parse(R"({"id":"tint","role":"postprocess","parameters":[]})").value());
        document["stages"][0]["outputs"][0]["postprocess"] =
            json_access::parse(
                R"([{"material":{"kind":"material","id":"tint"},"parameters":[],"textures":[]}])")
                .value();
        auto project = decode_compiled_project(document, "stage-postprocess.json");
        REQUIRE(project.has_value());
        auto manifest =
            decode_runtime_package_manifest(package_manifest_for(project.value(), false));
        REQUIRE(manifest.has_value());
        auto files = inventory_for(manifest.value());
        auto loaded =
            assemble_compiled_package(std::move(project).value(), std::move(manifest).value(),
                                      std::nullopt, std::move(files));
        REQUIRE_FALSE(loaded.has_value());
        CHECK(has_code(loaded.error(), "runtime_package.stage_postprocess_material"));

        auto& chain = document["stages"][0]["outputs"][0]["postprocess"];
        const auto original = chain;
        chain[0]["id"] = "pass";
        CHECK_FALSE(decode_compiled_project(document, "stage-postprocess.json"));
        chain = original;
        chain[0]["textures"] =
            json_access::parse(
                R"([{"name":"s_texColor","source":{"kind":"asset","id":"missing"}}])")
                .value();
        CHECK_FALSE(decode_compiled_project(document, "stage-postprocess.json"));
        chain = original;
        for (int i = 0; i < 4; ++i)
            chain.push_back(original.at(0));
        CHECK_FALSE(decode_compiled_project(document, "stage-postprocess.json"));
    }

    SECTION("missing compiled shader binary")
    {
        auto project = decode_project("minimal");
        auto manifest = decode_runtime_package_manifest(package_manifest_for(project, true));
        REQUIRE(manifest.has_value());
        auto shaders = decode_shader_material_manifest(shader_manifest());
        REQUIRE(shaders.has_value());
        auto files = inventory_for(manifest.value());
        files.erase(files.end() - 1);
        auto loaded = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                                std::move(shaders).value(), std::move(files));
        REQUIRE_FALSE(loaded.has_value());
        CHECK(has_code(loaded.error(), "runtime_package.missing_entry"));
    }

    SECTION("hotspot highlight material has the wrong role")
    {
        auto document = read_json("interaction-program");
        auto* coin =
            test_support::json_object_by_id(document["definitions"]["interactables"], "coin");
        REQUIRE(coin != nullptr);
        (*coin)["presentation"]["inputRegions"][0]["highlight"]["material"]["id"] =
            "wrong-hotspot-material";
        document["resources"]["materialInterfaces"].push_back(
            jsoncons::json::object({{"id", "wrong-hotspot-material"},
                                    {"role", "hotspot-overlay"},
                                    {"parameters", jsoncons::json::array()}}));
        auto decoded = decode_compiled_project(document, "interaction-program.json");
        REQUIRE(decoded.has_value());
        auto project = std::move(decoded).value();
        auto manifest = decode_runtime_package_manifest(package_manifest_for(project, true));
        REQUIRE(manifest.has_value());
        auto shaders = decode_shader_material_manifest(shader_manifest());
        REQUIRE(shaders.has_value());
        auto files = inventory_for(manifest.value());
        auto loaded = assemble_compiled_package(std::move(project), std::move(manifest).value(),
                                                std::move(shaders).value(), std::move(files));
        REQUIRE_FALSE(loaded.has_value());
        CHECK(has_code(loaded.error(), "runtime_package.invalid_hotspot_material_role"));
    }
}

TEST_CASE("prepared media validates separate cinematic audio and keeps silent uses audio-free")
{
    const std::string video_hash(64, 'a');
    const std::string audio_hash(64, 'b');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    const std::string audio_path = "assets/.prepared-media/" + audio_hash + "/audio.flac";

    const auto make_catalog = [&](const std::optional<jsoncons::json>& cinematic_audio) {
        jsoncons::json video = jsoncons::json::object(
            {{"assetId", "video-source"},
             {"representation", "opaque-vp9-webm"},
             {"contentHash", video_hash},
             {"browserVideo",
              jsoncons::json::object({{"path", video_path}, {"width", 640}, {"height", 360}})},
             {"samples", jsoncons::json::array({jsoncons::json::object({{"durationMs", 250}}),
                                                jsoncons::json::object({{"durationMs", 250}})})}});
        if (cinematic_audio)
            video["cinematicAudio"] = *cinematic_audio;
        return jsoncons::json(
            jsoncons::json::object({{"schema", "noveltea.private.prepared-media"},
                                    {"version", 1},
                                    {"videos", jsoncons::json::array({std::move(video)})}}));
    };

    const jsoncons::json valid_audio = jsoncons::json::object(
        {{"contentHash", audio_hash}, {"path", audio_path}, {"durationMs", 500}});

    SECTION("codec rejects malformed cinematicAudio entries")
    {
        auto bad_hash = valid_audio;
        bad_hash["contentHash"] = "not-a-sha256";
        CHECK_FALSE(
            decode_prepared_media_catalog_json(
                noveltea::core::json_access::dump(make_catalog(bad_hash)), "prepared-media.json")
                .has_value());

        auto bad_path = valid_audio;
        bad_path["path"] = "assets/.prepared-media/" + audio_hash + "/wrong.ogg";
        CHECK_FALSE(
            decode_prepared_media_catalog_json(
                noveltea::core::json_access::dump(make_catalog(bad_path)), "prepared-media.json")
                .has_value());

        auto zero_duration = valid_audio;
        zero_duration["durationMs"] = 0;
        CHECK_FALSE(decode_prepared_media_catalog_json(
                        noveltea::core::json_access::dump(make_catalog(zero_duration)),
                        "prepared-media.json")
                        .has_value());
    }

    SECTION("silent-only Animation video rejects unexpected cinematicAudio")
    {
        auto document = read_json("minimal");
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "video-source"},
                                    {"kind", "video"},
                                    {"path", "assets/video/source.mov"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["animations"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "anim-a"},
             {"canvas", jsoncons::json::object({{"width", 320}, {"height", 180}})},
             {"defaultMotionId", "idle"},
             {"motions",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "idle"},
                   {"kind", "video"},
                   {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "video-source"}})},
                   {"sourceRange", jsoncons::json::object({{"startMs", 0}, {"endMs", 500}})},
                   {"markers", jsoncons::json::array()}})})}})});
        auto project = decode_compiled_project(document, "silent-anim-video.json");
        REQUIRE(project.has_value());
        auto catalog = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(valid_audio)), "prepared-media.json");
        REQUIRE(catalog.has_value());

        auto manifest_json = package_manifest_for(project.value(), false);
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", audio_path}, {"size", 20}}));
        auto manifest = decode_runtime_package_manifest(manifest_json);
        REQUIRE(manifest.has_value());

        auto assembled =
            assemble_compiled_package(std::move(project).value(), manifest.value(), std::nullopt,
                                      inventory_for(manifest.value()), std::move(catalog).value());
        REQUIRE_FALSE(assembled.has_value());
        CHECK(has_code(assembled.error(), "runtime_package.unexpected_cinematic_audio"));
    }

    SECTION("cinematic Scene play-video accepts shared picture + separate audio and silent sources")
    {
        auto document = read_json("minimal");
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "video-source"},
                                    {"kind", "video"},
                                    {"path", "assets/video/source.mov"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["animations"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "anim-a"},
             {"canvas", jsoncons::json::object({{"width", 320}, {"height", 180}})},
             {"defaultMotionId", "idle"},
             {"motions",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "idle"},
                   {"kind", "video"},
                   {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "video-source"}})},
                   {"sourceRange", jsoncons::json::object({{"startMs", 0}, {"endMs", 500}})},
                   {"markers", jsoncons::json::array()}})})}})});
        document["definitions"]["scenes"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "opening"},
             {"displayName",
              jsoncons::json::object(
                  {{"markup", "plain"},
                   {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Opening"}})}})},
             {"stage",
              jsoncons::json::object({{"kind", "blank"},
                                      {"background", jsoncons::json::object({{"asset", nullptr},
                                                                             {"material", nullptr},
                                                                             {"color", nullptr},
                                                                             {"fit", "cover"}})},
                                      {"layout", nullptr}})},
             {"inputs", jsoncons::json::array()},
             {"outcomes", jsoncons::json::array()},
             {"terminal", jsoncons::json::object({{"kind", "complete-game"}})},
             {"program",
              jsoncons::json::object(
                  {{"events", jsoncons::json::array({jsoncons::json::object(
                                  {{"id", "play-intro"},
                                   {"timeline",
                                    jsoncons::json::object(
                                        {{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
                                   {"completionDependencies", jsoncons::json::array()},
                                   {"instruction", jsoncons::json::object(
                                                       {{"id", "play-intro"},
                                                        {"kind", "play-video"},
                                                        {"owner", "invocation"},
                                                        {"video", jsoncons::json::object(
                                                                      {{"kind", "asset"},
                                                                       {"id", "video-source"}})},
                                                        {"audioSource", "embedded"},
                                                        {"volume", 1.0},
                                                        {"muted", false},
                                                        {"backgroundAudioMix", "pause"},
                                                        {"fit", "fit"},
                                                        {"targetRect", nullptr},
                                                        {"background", nullptr},
                                                        {"skipPolicy", "never"},
                                                        {"allowPlayerControls", false},
                                                        {"order", 0},
                                                        {"waitForCompletion", true}})}})})}})}})});
        document["flowPrediction"] = nullptr;

        auto project = decode_compiled_project(document, "cinematic-scene-video.json");
        REQUIRE(project.has_value());

        // With separate cinematicAudio artifact:
        auto with_audio = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(valid_audio)), "prepared-media.json");
        REQUIRE(with_audio.has_value());
        auto manifest_json = package_manifest_for(project.value(), false);
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", audio_path}, {"size", 20}}));
        auto manifest = decode_runtime_package_manifest(manifest_json);
        REQUIRE(manifest.has_value());

        auto assembled =
            assemble_compiled_package(project.value(), manifest.value(), std::nullopt,
                                      inventory_for(manifest.value()), with_audio.value());
        REQUIRE(assembled.has_value());
        REQUIRE(assembled.value().prepared_media().videos.size() == 1);
        REQUIRE(assembled.value().prepared_media().videos[0].cinematic_audio.has_value());
        CHECK(assembled.value().prepared_media().videos[0].cinematic_audio->path == audio_path);
        CHECK(assembled.value().prepared_media().videos[0].cinematic_audio->duration_ms == 500);

        // Silent cinematic source (no cinematicAudio):
        auto silent = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(std::nullopt)), "prepared-media.json");
        REQUIRE(silent.has_value());
        auto silent_manifest_json = package_manifest_for(project.value(), false);
        silent_manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        auto silent_manifest = decode_runtime_package_manifest(silent_manifest_json);
        REQUIRE(silent_manifest.has_value());
        auto assembled_silent =
            assemble_compiled_package(project.value(), silent_manifest.value(), std::nullopt,
                                      inventory_for(silent_manifest.value()), silent.value());
        REQUIRE(assembled_silent.has_value());
        CHECK_FALSE(
            assembled_silent.value().prepared_media().videos[0].cinematic_audio.has_value());
    }

    SECTION("direct Stage video shares one silent picture without Animations")
    {
        auto document = read_json("minimal");
        document["resources"]["assets"].push_back(json_access::parse(R"({
            "id":"video-source","kind":"video","path":"assets/video/source.mov",
            "aliases":[],"directVideo":true})")
                                                      .value());
        auto node = json_access::parse(R"({
            "id":"first","bounds":{"x":0,"y":0,"width":640,"height":360},
            "visual":{"kind":"video","video":{"kind":"asset","id":"video-source"},
                      "startMs":0,"endMs":250,"speed":1,"loop":false,"autoplay":true}})")
                        .value();
        document["stages"][0]["nodes"].push_back(node);
        node["id"] = "second";
        node["visual"]["startMs"] = 250;
        node["visual"]["endMs"] = nullptr;
        document["stages"][0]["nodes"].push_back(node);
        auto project = decode_compiled_project(document, "direct-video.json");
        REQUIRE(project);
        CHECK(project.value().animations().empty());
        auto catalog = decode_prepared_media_catalog_json(
            json_access::dump(make_catalog(std::nullopt)), "prepared-media.json");
        REQUIRE(catalog);
        auto entries = package_manifest_for(project.value(), false);
        entries["entries"].push_back(jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        auto manifest = decode_runtime_package_manifest(entries);
        REQUIRE(manifest);
        auto assembled =
            assemble_compiled_package(std::move(project).value(), manifest.value(), std::nullopt,
                                      inventory_for(manifest.value()), std::move(catalog).value());
        REQUIRE(assembled);
        REQUIRE(assembled.value().prepared_media().videos.size() == 1);
        CHECK_FALSE(assembled.value().prepared_media().videos.front().cinematic_audio);
        document["stages"][0]["nodes"][1]["visual"]["endMs"] = 0;
        CHECK_FALSE(decode_compiled_project(document, "invalid-trim.json"));
    }

    SECTION("audible Stage video ships the shared soundtrack or states that there is none")
    {
        auto document = read_json("minimal");
        document["resources"]["assets"].push_back(json_access::parse(R"({
            "id":"video-source","kind":"video","path":"assets/video/source.mov",
            "aliases":[],"directVideo":true,"stageVideoAudio":true})")
                                                      .value());
        document["stages"][0]["nodes"].push_back(json_access::parse(R"({
            "id":"tv","bounds":{"x":0,"y":0,"width":640,"height":360},
            "visual":{"kind":"video","video":{"kind":"asset","id":"video-source"},
                      "startMs":0,"endMs":250,"speed":1,"loop":true,"autoplay":true,
                      "audio":{"volume":0.5,"mode":"pan"}}})")
                                                     .value());
        const auto decode = [&](std::string_view audio) {
            auto changed = document;
            changed["stages"][0]["nodes"][changed["stages"][0]["nodes"].size() - 1]["visual"]
                   ["audio"] = json_access::parse(audio).value();
            return decode_compiled_project(changed, "stage-audio.json");
        };
        for (const auto* valid :
             {"{}", R"({"volume":0})", R"({"mode":"pan"})",
              R"({"mode":"spatial","cone":{"innerDegrees":60,"outerDegrees":120,"outerGain":0}})"})
            CHECK(decode(valid));
        for (const auto* invalid :
             {"null", R"({"volume":1.5})", R"({"volume":-1})", R"({"mode":"stereo"})",
              R"({"mode":"pan","cone":{"innerDegrees":60,"outerDegrees":120,"outerGain":0}})",
              R"({"cone":{"innerDegrees":60,"outerDegrees":120,"outerGain":0}})", R"({"pitch":1})"})
            CHECK_FALSE(decode(invalid));

        const auto assemble = [&](const std::optional<jsoncons::json>& audio, bool ship) {
            auto project = decode_compiled_project(document, "stage-audio.json");
            REQUIRE(project);
            auto catalog = decode_prepared_media_catalog_json(
                json_access::dump(make_catalog(audio)), "prepared-media.json");
            REQUIRE(catalog);
            auto entries = package_manifest_for(project.value(), false);
            entries["entries"].push_back(
                jsoncons::json::object({{"path", video_path}, {"size", 10}}));
            if (ship)
                entries["entries"].push_back(
                    jsoncons::json::object({{"path", audio_path}, {"size", 20}}));
            auto manifest = decode_runtime_package_manifest(entries);
            REQUIRE(manifest);
            return assemble_compiled_package(std::move(project).value(), manifest.value(),
                                             std::nullopt, inventory_for(manifest.value()),
                                             std::move(catalog).value());
        };
        const auto shipped = assemble(valid_audio, true);
        REQUIRE(shipped);
        CHECK(shipped.value().prepared_media().videos.front().cinematic_audio->path == audio_path);
        const auto trackless = assemble(jsoncons::json::null(), false);
        REQUIRE(trackless);
        CHECK(trackless.value().prepared_media().videos.front().no_source_audio);
        const auto missing = assemble(std::nullopt, false);
        REQUIRE_FALSE(missing);
        CHECK(has_code(missing.error(), "runtime_package.missing_video_soundtrack"));
        CHECK_FALSE(assemble(valid_audio, false));
    }

    SECTION("external-audio cinematic play-video shares one picture across localized dubs and "
            "rejects embedded cinematicAudio")
    {
        auto document = read_json("minimal");
        auto pt_br_locale = document["localization"]["locales"][0];
        pt_br_locale["locale"] = "pt-BR";
        pt_br_locale["displayName"] = "Português (Brasil)";
        pt_br_locale["nativeName"] = "Português (Brasil)";
        pt_br_locale["parentLocale"] = "en";
        document["localization"]["locales"].push_back(std::move(pt_br_locale));
        auto pt_br_catalog = document["localization"]["catalogs"][0];
        pt_br_catalog["locale"] = "pt-BR";
        document["localization"]["catalogs"].push_back(std::move(pt_br_catalog));
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "video-source"},
                                    {"kind", "video"},
                                    {"path", "assets/video/source.mov"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["assets"].push_back(jsoncons::json::object(
            {{"id", "dub-audio"},
             {"kind", "audio"},
             {"path", "assets/audio/dub-en.flac"},
             {"aliases", jsoncons::json::array()},
             {"localized",
              jsoncons::json::array(
                  {jsoncons::json::object({{"locale", "en"}, {"state", "source"}}),
                   jsoncons::json::object(
                       {{"locale", "pt-BR"},
                        {"state", "variant"},
                        {"asset", jsoncons::json::object(
                                      {{"kind", "asset"}, {"id", "dub-audio-pt-br"}})}})})}}));
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "dub-audio-pt-br"},
                                    {"kind", "audio"},
                                    {"path", "assets/audio/dub-pt-br.flac"},
                                    {"aliases", jsoncons::json::array()}}));
        document["definitions"]["scenes"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "opening"},
             {"displayName",
              jsoncons::json::object(
                  {{"markup", "plain"},
                   {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Opening"}})}})},
             {"stage",
              jsoncons::json::object({{"kind", "blank"},
                                      {"background", jsoncons::json::object({{"asset", nullptr},
                                                                             {"material", nullptr},
                                                                             {"color", nullptr},
                                                                             {"fit", "cover"}})},
                                      {"layout", nullptr}})},
             {"inputs", jsoncons::json::array()},
             {"outcomes", jsoncons::json::array()},
             {"terminal", jsoncons::json::object({{"kind", "complete-game"}})},
             {"program",
              jsoncons::json::object(
                  {{"events",
                    jsoncons::json::array({jsoncons::json::object(
                        {{"id", "play-intro"},
                         {"timeline",
                          jsoncons::json::object(
                              {{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
                         {"completionDependencies", jsoncons::json::array()},
                         {"instruction",
                          jsoncons::json::object(
                              {{"id", "play-intro"},
                               {"kind", "play-video"},
                               {"owner", "invocation"},
                               {"video", jsoncons::json::object(
                                             {{"kind", "asset"}, {"id", "video-source"}})},
                               {"audioSource", "external"},
                               {"audioAsset",
                                jsoncons::json::object({{"kind", "asset"}, {"id", "dub-audio"}})},
                               {"volume", 0.75},
                               {"muted", false},
                               {"backgroundAudioMix", "duck"},
                               {"fit", "fit"},
                               {"targetRect", nullptr},
                               {"background", nullptr},
                               {"skipPolicy", "never"},
                               {"allowPlayerControls", false},
                               {"order", 0},
                               {"waitForCompletion", true}})}})})}})}})});
        document["flowPrediction"] = nullptr;

        auto project = decode_compiled_project(document, "external-cinematic-dub.json");
        REQUIRE(project.has_value());

        // Unexpected embedded cinematicAudio is rejected when only external audio is used.
        auto with_embedded = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(valid_audio)), "prepared-media.json");
        REQUIRE(with_embedded.has_value());
        auto bad_manifest_json = package_manifest_for(project.value(), false);
        bad_manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        bad_manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", audio_path}, {"size", 20}}));
        auto bad_manifest = decode_runtime_package_manifest(bad_manifest_json);
        REQUIRE(bad_manifest.has_value());
        auto bad_assembled =
            assemble_compiled_package(project.value(), bad_manifest.value(), std::nullopt,
                                      inventory_for(bad_manifest.value()), with_embedded.value());
        REQUIRE_FALSE(bad_assembled.has_value());
        CHECK(has_code(bad_assembled.error(), "runtime_package.unexpected_cinematic_audio"));

        // Picture-only prepared media + both localized Audio Assets pass cleanly.
        auto picture_only = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(std::nullopt)), "prepared-media.json");
        REQUIRE(picture_only.has_value());
        auto ok_manifest_json = package_manifest_for(project.value(), false);
        ok_manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        auto ok_manifest = decode_runtime_package_manifest(ok_manifest_json);
        REQUIRE(ok_manifest.has_value());
        auto ok_assembled =
            assemble_compiled_package(project.value(), ok_manifest.value(), std::nullopt,
                                      inventory_for(ok_manifest.value()), picture_only.value());
        REQUIRE(ok_assembled.has_value());
        REQUIRE(ok_assembled.value().prepared_media().videos.size() == 1);
        CHECK_FALSE(ok_assembled.value().prepared_media().videos[0].cinematic_audio.has_value());
        const auto dub_id = AssetId::create("dub-audio").value();
        const auto* en_dub = ok_assembled.value().project().resolve_audio_asset(
            dub_id, compiled::AudioPurpose::Voice, "en");
        const auto* pt_dub = ok_assembled.value().project().resolve_audio_asset(
            dub_id, compiled::AudioPurpose::Voice, "pt-BR");
        REQUIRE(en_dub != nullptr);
        REQUIRE(pt_dub != nullptr);
        CHECK(en_dub->path == "assets/audio/dub-en.flac");
        CHECK(pt_dub->path == "assets/audio/dub-pt-br.flac");
    }

    SECTION("Lua-referenced cinematic video asset flag requires prepared media and allows audio")
    {
        auto document = read_json("minimal");
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "video-source"},
                                    {"kind", "video"},
                                    {"path", "assets/video/source.mov"},
                                    {"aliases", jsoncons::json::array()},
                                    {"cinematic", true}}));
        auto project = decode_compiled_project(document, "lua-cinematic-video.json");
        REQUIRE(project.has_value());
        auto catalog = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(valid_audio)), "prepared-media.json");
        REQUIRE(catalog.has_value());

        auto manifest_json = package_manifest_for(project.value(), false);
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", audio_path}, {"size", 20}}));
        auto manifest = decode_runtime_package_manifest(manifest_json);
        REQUIRE(manifest.has_value());
        auto assembled =
            assemble_compiled_package(std::move(project).value(), manifest.value(), std::nullopt,
                                      inventory_for(manifest.value()), std::move(catalog).value());
        REQUIRE(assembled.has_value());
        CHECK(assembled.value().prepared_media().videos[0].cinematic_audio->path == audio_path);
    }

    SECTION("Wait-when-needed Play allows deferred pending videos and hot-install while exports "
            "stay strict")
    {
        auto document = read_json("minimal");
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "ready-video"},
                                    {"kind", "video"},
                                    {"path", "assets/video/ready.mov"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "pending-video"},
                                    {"kind", "video"},
                                    {"path", "assets/video/pending.mov"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "unused-video"},
                                    {"kind", "video"},
                                    {"path", "assets/video/unused.mov"},
                                    {"aliases", jsoncons::json::array()}}));
        document["definitions"]["scenes"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "intro-scene"},
             {"displayName",
              jsoncons::json::object(
                  {{"markup", "plain"},
                   {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Intro"}})}})},
             {"stage",
              jsoncons::json::object({{"kind", "blank"},
                                      {"background", jsoncons::json::object({{"asset", nullptr},
                                                                             {"material", nullptr},
                                                                             {"color", nullptr},
                                                                             {"fit", "cover"}})},
                                      {"layout", nullptr}})},
             {"inputs", jsoncons::json::array()},
             {"outcomes", jsoncons::json::array()},
             {"terminal", jsoncons::json::object({{"kind", "complete-game"}})},
             {"program",
              jsoncons::json::object(
                  {{"events",
                    jsoncons::json::array(
                        {jsoncons::json::object(
                             {{"id", "step-1"},
                              {"timeline",
                               jsoncons::json::object(
                                   {{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
                              {"completionDependencies", jsoncons::json::array()},
                              {"instruction",
                               jsoncons::json::object(
                                   {{"id", "step-1"},
                                    {"kind", "play-video"},
                                    {"owner", "invocation"},
                                    {"video", jsoncons::json::object(
                                                  {{"kind", "asset"}, {"id", "ready-video"}})},
                                    {"audioSource", "embedded"},
                                    {"volume", 1.0},
                                    {"muted", false},
                                    {"backgroundAudioMix", "pause"},
                                    {"fit", "fit"},
                                    {"targetRect", nullptr},
                                    {"background", nullptr},
                                    {"skipPolicy", "never"},
                                    {"allowPlayerControls", false},
                                    {"order", 0},
                                    {"waitForCompletion", true}})}}),
                         jsoncons::json::object(
                             {{"id", "step-2"},
                              {"timeline",
                               jsoncons::json::object(
                                   {{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
                              {"completionDependencies", jsoncons::json::array()},
                              {"instruction",
                               jsoncons::json::object(
                                   {{"id", "step-2"},
                                    {"kind", "play-video"},
                                    {"owner", "invocation"},
                                    {"video", jsoncons::json::object(
                                                  {{"kind", "asset"}, {"id", "pending-video"}})},
                                    {"audioSource", "embedded"},
                                    {"volume", 1.0},
                                    {"muted", false},
                                    {"backgroundAudioMix", "pause"},
                                    {"fit", "fit"},
                                    {"targetRect", nullptr},
                                    {"background", nullptr},
                                    {"skipPolicy", "never"},
                                    {"allowPlayerControls", false},
                                    {"order", 0},
                                    {"waitForCompletion", true}})}})})}})}})});
        document["flowPrediction"] = nullptr;

        auto project = decode_compiled_project(document, "deferred-play-videos.json");
        REQUIRE(project.has_value());

        const std::string ready_hash(64, 'a');
        const std::string pending_hash(64, 'b');
        const std::string ready_path = "assets/.prepared-media/" + ready_hash + "/opaque.webm";
        const std::string pending_path = "assets/.prepared-media/" + pending_hash + "/opaque.webm";
        const auto partial_catalog_json = jsoncons::json::object(
            {{"schema", "noveltea.private.prepared-media"},
             {"version", 1},
             {"videos",
              jsoncons::json::array({jsoncons::json::object(
                  {{"assetId", "ready-video"},
                   {"representation", "opaque-vp9-webm"},
                   {"contentHash", ready_hash},
                   {"browserVideo", jsoncons::json::object(
                                        {{"path", ready_path}, {"width", 640}, {"height", 360}})},
                   {"samples",
                    jsoncons::json::array({jsoncons::json::object({{"durationMs", 500}})})}})})}});
        auto partial_catalog = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(partial_catalog_json), "prepared-media.json");
        REQUIRE(partial_catalog.has_value());

        auto manifest_json = package_manifest_for(project.value(), false);
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", ready_path}, {"size", 10}}));
        auto manifest = decode_runtime_package_manifest(manifest_json);
        REQUIRE(manifest.has_value());

        // Strict export/package validation must reject missing required pending-video.
        auto strict =
            assemble_compiled_package(project.value(), manifest.value(), std::nullopt,
                                      inventory_for(manifest.value()), partial_catalog.value());
        REQUIRE_FALSE(strict.has_value());
        CHECK(std::ranges::any_of(strict.error(), [](const auto& diag) {
            return diag.code == "runtime_package.missing_prepared_video";
        }));

        // Editor Play with allow_deferred_videos=true starts with ready-video only.
        auto deferred = assemble_compiled_package(
            project.value(), manifest.value(), std::nullopt, inventory_for(manifest.value()),
            partial_catalog.value(),
            noveltea::core::AssembleCompiledPackageOptions{.allow_deferred_videos = true});
        REQUIRE(deferred.has_value());
        CHECK(deferred.value().allow_deferred_videos());
        CHECK(deferred.value().prepared_media().find_video(
                  noveltea::core::AssetId::create("ready-video").value()) != nullptr);
        CHECK(deferred.value().prepared_media().find_video(
                  noveltea::core::AssetId::create("pending-video").value()) == nullptr);

        // Hot-installing pending-video on demand succeeds and registers its manifest entry.
        noveltea::core::PreparedVideo pending_prepared{
            .asset = noveltea::core::AssetId::create("pending-video").value(),
            .content_hash = pending_hash,
            .browser_video = {.path = pending_path, .width = 640, .height = 360},
            .samples = {{.duration_ms = 750}},
            .alpha_webp = std::nullopt,
            .cinematic_audio = std::nullopt,
        };
        auto installed = deferred.value().install_prepared_video(pending_prepared);
        REQUIRE(installed.has_value());
        CHECK(deferred.value().prepared_media().find_video(
                  noveltea::core::AssetId::create("pending-video").value()) != nullptr);
    }
}

TEST_CASE("placeholder video simulation is editor-only, validates metadata, and never satisfies "
          "prepared media")
{
    const std::string ready_hash(64, 'a');
    const std::string pending_hash(64, 'b');
    const std::string ready_path = "assets/.prepared-media/" + ready_hash + "/opaque.webm";
    const std::string pending_path = "assets/.prepared-media/" + pending_hash + "/opaque.webm";

    auto document = read_json("minimal");
    document["resources"]["assets"].push_back(jsoncons::json::object({
        {"id", "ready-video"},
        {"kind", "video"},
        {"path", "assets/video/ready.mp4"},
        {"aliases", jsoncons::json::array()},
    }));
    document["resources"]["assets"].push_back(jsoncons::json::object({
        {"id", "pending-video"},
        {"kind", "video"},
        {"path", "assets/video/pending.mp4"},
        {"aliases", jsoncons::json::array()},
        {"markers",
         jsoncons::json::array({jsoncons::json::object({{"id", "cue"}, {"timeMs", 500}})})},
    }));
    document["resources"]["animations"] = jsoncons::json::array({
        jsoncons::json::object({
            {"id", "ready-anim"},
            {"canvas", jsoncons::json::object({{"width", 640}, {"height", 360}})},
            {"defaultMotionId", "idle"},
            {"motions",
             jsoncons::json::array({jsoncons::json::object({
                 {"id", "idle"},
                 {"kind", "video"},
                 {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "ready-video"}})},
                 {"markers", jsoncons::json::array()},
             })})},
        }),
        jsoncons::json::object({
            {"id", "pending-anim"},
            {"canvas", jsoncons::json::object({{"width", 640}, {"height", 360}})},
            {"defaultMotionId", "idle"},
            {"motions",
             jsoncons::json::array({jsoncons::json::object({
                 {"id", "idle"},
                 {"kind", "video"},
                 {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "pending-video"}})},
                 {"sourceRange", jsoncons::json::object({{"startMs", 0}, {"endMs", 700}})},
                 {"markers", jsoncons::json::array()},
             })})},
        }),
    });
    document["flowPrediction"] = nullptr;
    auto project = decode_compiled_project(document, "compiled.json");
    INFO((project ? std::string{} : project.error().front().message));
    REQUIRE(project.has_value());

    auto full_manifest_json = package_manifest_for(project.value(), false);
    full_manifest_json["entries"].push_back(
        jsoncons::json::object({{"path", ready_path}, {"size", 20}}));
    full_manifest_json["entries"].push_back(
        jsoncons::json::object({{"path", pending_path}, {"size", 20}}));
    auto full_manifest = decode_runtime_package_manifest(full_manifest_json);
    REQUIRE(full_manifest.has_value());

    const auto full_catalog_json = jsoncons::json::object({
        {"schema", "noveltea.private.prepared-media"},
        {"version", 1},
        {"videos",
         jsoncons::json::array({
             jsoncons::json::object({
                 {"assetId", "ready-video"},
                 {"representation", "opaque-vp9-webm"},
                 {"contentHash", ready_hash},
                 {"browserVideo",
                  jsoncons::json::object({{"path", ready_path}, {"width", 640}, {"height", 360}})},
                 {"samples",
                  jsoncons::json::array({jsoncons::json::object({{"durationMs", 500}})})},
             }),
             jsoncons::json::object({
                 {"assetId", "pending-video"},
                 {"representation", "opaque-vp9-webm"},
                 {"contentHash", pending_hash},
                 {"browserVideo", jsoncons::json::object(
                                      {{"path", pending_path}, {"width", 640}, {"height", 360}})},
                 {"samples",
                  jsoncons::json::array({jsoncons::json::object({{"durationMs", 750}})})},
             }),
         })},
    });
    auto full_catalog = decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(full_catalog_json), "prepared-media.json");
    REQUIRE(full_catalog.has_value());

    const auto ready_id = noveltea::core::AssetId::create("ready-video").value();
    const auto pending_id = noveltea::core::AssetId::create("pending-video").value();

    // Non-deferred (export/package) mode unconditionally rejects placeholder simulation.
    auto strict =
        assemble_compiled_package(project.value(), full_manifest.value(), std::nullopt,
                                  inventory_for(full_manifest.value()), full_catalog.value());
    REQUIRE(strict.has_value());
    auto strict_placeholder =
        strict.value().install_placeholder_video({.asset = pending_id,
                                                  .width = 640,
                                                  .height = 360,
                                                  .duration_ms = 750,
                                                  .samples = {{.duration_ms = 750}}});
    REQUIRE_FALSE(strict_placeholder.has_value());
    CHECK(strict_placeholder.error().front().code ==
          "runtime_package.placeholder_video_disallowed");

    // Editor Play mode accepts only unavailable videos with valid timing, markers, and trims.
    const auto partial_catalog_json = jsoncons::json::object({
        {"schema", "noveltea.private.prepared-media"},
        {"version", 1},
        {"videos",
         jsoncons::json::array({jsoncons::json::object({
             {"assetId", "ready-video"},
             {"representation", "opaque-vp9-webm"},
             {"contentHash", ready_hash},
             {"browserVideo",
              jsoncons::json::object({{"path", ready_path}, {"width", 640}, {"height", 360}})},
             {"samples", jsoncons::json::array({jsoncons::json::object({{"durationMs", 500}})})},
         })})},
    });
    auto partial_catalog = decode_prepared_media_catalog_json(
        noveltea::core::json_access::dump(partial_catalog_json), "prepared-media.json");
    REQUIRE(partial_catalog.has_value());

    auto partial_manifest_json = package_manifest_for(project.value(), false);
    partial_manifest_json["entries"].push_back(
        jsoncons::json::object({{"path", ready_path}, {"size", 20}}));
    auto partial_manifest = decode_runtime_package_manifest(partial_manifest_json);
    REQUIRE(partial_manifest.has_value());

    auto deferred = assemble_compiled_package(
        project.value(), partial_manifest.value(), std::nullopt,
        inventory_for(partial_manifest.value()), partial_catalog.value(),
        noveltea::core::AssembleCompiledPackageOptions{.allow_deferred_videos = true});
    REQUIRE(deferred.has_value());

    // Ready videos cannot be simulated.
    auto simulate_ready =
        deferred.value().install_placeholder_video({.asset = ready_id,
                                                    .width = 640,
                                                    .height = 360,
                                                    .duration_ms = 500,
                                                    .samples = {{.duration_ms = 500}}});
    REQUIRE_FALSE(simulate_ready.has_value());
    CHECK(simulate_ready.error().front().code == "runtime_package.placeholder_video_already_ready");

    // Mismatched duration/sample sum rejected.
    auto bad_timing =
        deferred.value().install_placeholder_video({.asset = pending_id,
                                                    .width = 640,
                                                    .height = 360,
                                                    .duration_ms = 800,
                                                    .samples = {{.duration_ms = 750}}});
    REQUIRE_FALSE(bad_timing.has_value());
    CHECK(bad_timing.error().front().code == "runtime_package.invalid_placeholder_timing");

    // Marker past duration rejected.
    auto bad_marker =
        deferred.value().install_placeholder_video({.asset = pending_id,
                                                    .width = 640,
                                                    .height = 360,
                                                    .duration_ms = 400,
                                                    .samples = {{.duration_ms = 400}}});
    REQUIRE_FALSE(bad_marker.has_value());
    CHECK(bad_marker.error().front().code == "runtime_package.invalid_placeholder_markers");

    // Trim past duration rejected.
    auto bad_trim = deferred.value().install_placeholder_video({.asset = pending_id,
                                                                .width = 640,
                                                                .height = 360,
                                                                .duration_ms = 600,
                                                                .samples = {{.duration_ms = 600}}});
    REQUIRE_FALSE(bad_trim.has_value());
    CHECK(bad_trim.error().front().code == "runtime_package.invalid_placeholder_trim");

    // Valid placeholder is stored separately from prepared_media.
    auto valid = deferred.value().install_placeholder_video(
        {.asset = pending_id,
         .width = 640,
         .height = 360,
         .duration_ms = 750,
         .samples = {{.duration_ms = 250}, {.duration_ms = 500}}});
    REQUIRE(valid.has_value());
    CHECK(deferred.value().find_placeholder_video(pending_id) != nullptr);
    CHECK(deferred.value().prepared_media().find_video(pending_id) == nullptr);

    // Installing real media clears the placeholder automatically.
    noveltea::core::PreparedVideo real_pending{
        .asset = pending_id,
        .content_hash = pending_hash,
        .browser_video = {.path = pending_path, .width = 640, .height = 360},
        .samples = {{.duration_ms = 250}, {.duration_ms = 500}},
    };
    REQUIRE(deferred.value().install_prepared_video(real_pending).has_value());
    CHECK(deferred.value().find_placeholder_video(pending_id) == nullptr);
    CHECK(deferred.value().prepared_media().find_video(pending_id) != nullptr);
}

TEST_CASE("prepared cinematic subtitles validate, resolve independently, and preserve picture hash")
{
    const std::string video_hash(64, 'a');
    const std::string sub_en_hash(64, 'c');
    const std::string sub_pt_hash(64, 'd');
    const std::string sub_en_v2_hash(64, 'e');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    const std::string sub_en_path = "assets/.prepared-media/" + sub_en_hash + "/subtitles.json";
    const std::string sub_pt_path = "assets/.prepared-media/" + sub_pt_hash + "/subtitles.json";
    const std::string sub_en_v2_path =
        "assets/.prepared-media/" + sub_en_v2_hash + "/subtitles.json";

    const auto make_sub_entry = [](const std::string& locale, const std::string& hash,
                                   const std::string& path, std::string_view format = "srt",
                                   std::uint64_t count = 1) {
        return jsoncons::json::object({{"locale", locale},
                                       {"contentHash", hash},
                                       {"path", path},
                                       {"format", format},
                                       {"cueCount", count}});
    };
    const auto make_catalog = [&](jsoncons::json subs) {
        jsoncons::json video = jsoncons::json::object(
            {{"assetId", "video-source"},
             {"representation", "opaque-vp9-webm"},
             {"contentHash", video_hash},
             {"browserVideo",
              jsoncons::json::object({{"path", video_path}, {"width", 640}, {"height", 360}})},
             {"samples", jsoncons::json::array({jsoncons::json::object({{"durationMs", 500}})})}});
        if (!subs.is_null())
            video["cinematicSubtitles"] = std::move(subs);
        return jsoncons::json::object({{"schema", "noveltea.private.prepared-media"},
                                       {"version", 1},
                                       {"videos", jsoncons::json::array({std::move(video)})}});
    };

    SECTION("prepared subtitle JSON round-trips and rejects malformed input")
    {
        SubtitleTrack track{
            .format = SubtitleFormat::WebVtt,
            .cues =
                {{.start_ms = 0, .end_ms = 1200, .text = "[i]Hello[/i]", .plain_text = "Hello"}},
        };
        const auto json_text = serialize_prepared_subtitles_json(track);
        auto decoded = decode_prepared_subtitles_json(json_text, sub_en_path);
        REQUIRE(decoded.has_value());
        CHECK(decoded.value() == track);

        CHECK_FALSE(decode_prepared_subtitles_json(R"({"format":"ass","cues":[]})"));
        CHECK_FALSE(decode_prepared_subtitles_json(
            R"({"format":"srt","cues":[{"startMs":10,"endMs":10,"text":"x","plainText":"x"}]})"));
        CHECK_FALSE(decode_prepared_subtitles_json(R"({"format":"srt","cues":[],"extra":1})"));
    }

    SECTION("codec rejects malformed cinematicSubtitles entries")
    {
        CHECK_FALSE(decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(
                make_catalog(jsoncons::json::array({make_sub_entry("en", "bad", sub_en_path)}))),
            "prepared-media.json"));
        CHECK_FALSE(decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(jsoncons::json::array({make_sub_entry(
                "en", sub_en_hash, "assets/.prepared-media/" + sub_en_hash + "/wrong.srt")}))),
            "prepared-media.json"));
        CHECK_FALSE(decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(
                jsoncons::json::array({make_sub_entry("en", sub_en_hash, sub_en_path),
                                       make_sub_entry("en", sub_pt_hash, sub_pt_path)}))),
            "prepared-media.json"));
        CHECK_FALSE(decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(
                jsoncons::json::array({make_sub_entry("en", sub_en_hash, sub_en_path, "ass")}))),
            "prepared-media.json"));
    }

    SECTION("silent-only Animation video rejects unexpected cinematicSubtitles")
    {
        auto document = read_json("minimal");
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "video-source"},
                                    {"kind", "video"},
                                    {"path", "assets/video/source.mov"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["animations"].push_back(jsoncons::json::object(
            {{"id", "intro-video"},
             {"canvas", jsoncons::json::object({{"width", 640}, {"height", 360}})},
             {"defaultMotionId", "play"},
             {"motions",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "play"},
                   {"kind", "video"},
                   {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "video-source"}})},
                   {"markers", jsoncons::json::array()}})})}}));
        auto project = decode_compiled_project(document, "silent-video-subs.json");
        REQUIRE(project.has_value());
        auto catalog = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(
                jsoncons::json::array({make_sub_entry("en", sub_en_hash, sub_en_path)}))),
            "prepared-media.json");
        REQUIRE(catalog.has_value());
        auto manifest_json = package_manifest_for(project.value(), false);
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", sub_en_path}, {"size", 20}}));
        auto manifest = decode_runtime_package_manifest(manifest_json);
        REQUIRE(manifest.has_value());
        auto assembled =
            assemble_compiled_package(std::move(project).value(), manifest.value(), std::nullopt,
                                      inventory_for(manifest.value()), std::move(catalog).value());
        REQUIRE_FALSE(assembled.has_value());
        CHECK(has_code(assembled.error(), "runtime_package.unexpected_cinematic_subtitles"));
    }

    SECTION(
        "cinematic video verifies required tracks, resolves locale fallback, and reuses picture")
    {
        auto document = read_json("minimal");
        auto pt_locale = document["localization"]["locales"][0];
        pt_locale["locale"] = "pt";
        pt_locale["displayName"] = "Portuguese";
        pt_locale["nativeName"] = "Português";
        pt_locale["parentLocale"] = "en";
        auto pt_br_locale = pt_locale;
        pt_br_locale["locale"] = "pt-BR";
        pt_br_locale["displayName"] = "Brazilian Portuguese";
        pt_br_locale["parentLocale"] = "pt";
        document["localization"]["locales"].push_back(pt_locale);
        document["localization"]["locales"].push_back(pt_br_locale);
        auto pt_catalog = document["localization"]["catalogs"][0];
        pt_catalog["locale"] = "pt";
        auto pt_br_catalog = pt_catalog;
        pt_br_catalog["locale"] = "pt-BR";
        document["localization"]["catalogs"].push_back(pt_catalog);
        document["localization"]["catalogs"].push_back(pt_br_catalog);
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "sub-en"},
                                    {"kind", "text"},
                                    {"path", "assets/text/intro.en.srt"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "sub-pt"},
                                    {"kind", "text"},
                                    {"path", "assets/text/intro.pt.vtt"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["assets"].push_back(jsoncons::json::object(
            {{"id", "video-source"},
             {"kind", "video"},
             {"path", "assets/video/source.mov"},
             {"aliases", jsoncons::json::array()},
             {"cinematic", true},
             {"subtitles",
              jsoncons::json::array(
                  {jsoncons::json::object(
                       {{"locale", "en"},
                        {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "sub-en"}})}}),
                   jsoncons::json::object(
                       {{"locale", "pt"},
                        {"asset",
                         jsoncons::json::object({{"kind", "asset"}, {"id", "sub-pt"}})}})})}}));
        auto project = decode_compiled_project(document, "cinematic-subs.json");
        REQUIRE(project.has_value());

        // Independent locale fallback: pt-BR -> pt, unknown -> en sourceLocale.
        const auto video_id = AssetId::create("video-source").value();
        auto resolved_br = project.value().resolve_video_subtitle_asset(video_id, "pt-BR");
        REQUIRE(resolved_br.has_value());
        CHECK(resolved_br->first == "pt");
        CHECK(resolved_br->second->id.text() == "sub-pt");
        auto resolved_fallback = project.value().resolve_video_subtitle_asset(video_id, "ja");
        REQUIRE(resolved_fallback.has_value());
        CHECK(resolved_fallback->first == "en");
        CHECK(resolved_fallback->second->id.text() == "sub-en");

        // Missing required subtitle track fails assembly.
        auto missing_catalog = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(
                jsoncons::json::array({make_sub_entry("en", sub_en_hash, sub_en_path)}))),
            "prepared-media.json");
        REQUIRE(missing_catalog.has_value());
        auto missing_manifest_json = package_manifest_for(project.value(), false);
        missing_manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        missing_manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", sub_en_path}, {"size", 20}}));
        auto missing_manifest = decode_runtime_package_manifest(missing_manifest_json);
        REQUIRE(missing_manifest.has_value());
        auto missing_assembled = assemble_compiled_package(
            project.value(), missing_manifest.value(), std::nullopt,
            inventory_for(missing_manifest.value()), missing_catalog.value());
        REQUIRE_FALSE(missing_assembled.has_value());
        CHECK(has_code(missing_assembled.error(), "runtime_package.missing_cinematic_subtitle"));

        // Complete package v1 and subtitle-only update v2 reuse the exact same picture hash.
        auto catalog_v1 = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(jsoncons::json::array(
                {make_sub_entry("en", sub_en_hash, sub_en_path, "srt", 2),
                 make_sub_entry("pt", sub_pt_hash, sub_pt_path, "webvtt", 2)}))),
            "prepared-media.json");
        REQUIRE(catalog_v1.has_value());
        auto manifest_v1_json = package_manifest_for(project.value(), false);
        manifest_v1_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        manifest_v1_json["entries"].push_back(
            jsoncons::json::object({{"path", sub_en_path}, {"size", 20}}));
        manifest_v1_json["entries"].push_back(
            jsoncons::json::object({{"path", sub_pt_path}, {"size", 20}}));
        auto manifest_v1 = decode_runtime_package_manifest(manifest_v1_json);
        REQUIRE(manifest_v1.has_value());
        auto assembled_v1 =
            assemble_compiled_package(project.value(), manifest_v1.value(), std::nullopt,
                                      inventory_for(manifest_v1.value()), catalog_v1.value());
        REQUIRE(assembled_v1.has_value());

        auto catalog_v2 = decode_prepared_media_catalog_json(
            noveltea::core::json_access::dump(make_catalog(jsoncons::json::array(
                {make_sub_entry("en", sub_en_v2_hash, sub_en_v2_path, "srt", 3),
                 make_sub_entry("pt", sub_pt_hash, sub_pt_path, "webvtt", 2)}))),
            "prepared-media.json");
        REQUIRE(catalog_v2.has_value());
        auto manifest_v2_json = package_manifest_for(project.value(), false);
        manifest_v2_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
        manifest_v2_json["entries"].push_back(
            jsoncons::json::object({{"path", sub_en_v2_path}, {"size", 25}}));
        manifest_v2_json["entries"].push_back(
            jsoncons::json::object({{"path", sub_pt_path}, {"size", 20}}));
        auto manifest_v2 = decode_runtime_package_manifest(manifest_v2_json);
        REQUIRE(manifest_v2.has_value());
        auto assembled_v2 =
            assemble_compiled_package(project.value(), manifest_v2.value(), std::nullopt,
                                      inventory_for(manifest_v2.value()), catalog_v2.value());
        REQUIRE(assembled_v2.has_value());
        CHECK(assembled_v1.value().prepared_media().videos[0].content_hash ==
              assembled_v2.value().prepared_media().videos[0].content_hash);
        CHECK(assembled_v1.value().prepared_media().videos[0].browser_video.path ==
              assembled_v2.value().prepared_media().videos[0].browser_video.path);
        CHECK(assembled_v1.value().prepared_media().videos[0].find_subtitle("en")->content_hash !=
              assembled_v2.value().prepared_media().videos[0].find_subtitle("en")->content_hash);
    }
}

TEST_CASE("Compiled Video Asset Playback Markers resolve locale overrides with base fallback")
{
    auto document = read_json("minimal");
    auto pt_locale = document["localization"]["locales"][0];
    pt_locale["locale"] = "pt";
    pt_locale["displayName"] = "Portuguese";
    pt_locale["nativeName"] = "Português";
    pt_locale["parentLocale"] = "en";
    auto pt_br_locale = pt_locale;
    pt_br_locale["locale"] = "pt-BR";
    pt_br_locale["displayName"] = "Brazilian Portuguese";
    pt_br_locale["parentLocale"] = "pt";
    document["localization"]["locales"].push_back(pt_locale);
    document["localization"]["locales"].push_back(pt_br_locale);
    auto pt_catalog = document["localization"]["catalogs"][0];
    pt_catalog["locale"] = "pt";
    auto pt_br_catalog = pt_catalog;
    pt_br_catalog["locale"] = "pt-BR";
    document["localization"]["catalogs"].push_back(pt_catalog);
    document["localization"]["catalogs"].push_back(pt_br_catalog);
    document["resources"]["assets"].push_back(jsoncons::json::object(
        {{"id", "video-marked"},
         {"kind", "video"},
         {"path", "assets/video/marked.mov"},
         {"aliases", jsoncons::json::array()},
         {"directVideo", true},
         {"markers",
          jsoncons::json::array({jsoncons::json::object({{"id", "intro"}, {"timeMs", 500}}),
                                 jsoncons::json::object({{"id", "beat"}, {"timeMs", 2000}})})},
         {"markerOverrides",
          jsoncons::json::array(
              {jsoncons::json::object({{"locale", "pt"},
                                       {"markers", jsoncons::json::array({jsoncons::json::object(
                                                       {{"id", "beat"}, {"timeMs", 1800}})})}}),
               jsoncons::json::object(
                   {{"locale", "pt-BR"},
                    {"markers", jsoncons::json::array({jsoncons::json::object(
                                    {{"id", "intro"}, {"timeMs", 650}})})}})})}}));

    auto project = decode_compiled_project(document, "video-markers.json");
    REQUIRE(project.has_value());
    const auto video_id = AssetId::create("video-marked").value();

    // pt-BR overrides intro directly and inherits beat from pt.
    CHECK(project.value().resolve_video_marker_time(video_id, "intro", "pt-BR") == 650u);
    CHECK(project.value().resolve_video_marker_time(video_id, "beat", "pt-BR") == 1800u);
    // pt overrides beat and falls back to base for intro.
    CHECK(project.value().resolve_video_marker_time(video_id, "intro", "pt") == 500u);
    CHECK(project.value().resolve_video_marker_time(video_id, "beat", "pt") == 1800u);
    // en (sourceLocale) and unknown locales use base timings.
    CHECK(project.value().resolve_video_marker_time(video_id, "beat", "en") == 2000u);
    CHECK(project.value().resolve_video_marker_time(video_id, "beat", "ja") == 2000u);
    CHECK_FALSE(project.value().resolve_video_marker_time(video_id, "missing", "en").has_value());

    const auto resolved_br = project.value().resolve_video_markers(video_id, "pt-BR");
    REQUIRE(resolved_br.size() == 2u);
    CHECK(resolved_br[0].id == "intro");
    CHECK(resolved_br[0].time_ms == 650u);
    CHECK(resolved_br[1].id == "beat");
    CHECK(resolved_br[1].time_ms == 1800u);

    // Motion-local markers are preserved while shared Video Asset markers project into
    // source_range.
    compiled::SpriteAnimationMotion video_motion{
        .id = AnimationMotionId::create("play").value(),
        .frames = {},
        .markers = {compiled::AnimationMarker{"local-cue", 250}},
        .kind = compiled::AnimationMotionKind::Video,
        .video = video_id,
        .source_range = compiled::VideoAnimationSourceRange{1000, 3000},
    };
    CHECK(compiled::motion_marker_time(video_motion, "local-cue", std::nullopt, &resolved_br) ==
          250u);
    CHECK(compiled::motion_marker_time(video_motion, "beat", std::nullopt, &resolved_br) == 800u);
    CHECK_FALSE(compiled::motion_marker_time(video_motion, "intro", std::nullopt, &resolved_br)
                    .has_value());

    // Missing base marker for an override is rejected by compiled project validation.
    auto invalid_doc = document;
    auto& invalid_assets = invalid_doc["resources"]["assets"];
    invalid_assets[invalid_assets.size() - 1]["markerOverrides"].push_back(jsoncons::json::object(
        {{"locale", "ja"},
         {"markers",
          jsoncons::json::array({jsoncons::json::object({{"id", "orphan"}, {"timeMs", 100}})})}}));
    auto invalid = decode_compiled_project(invalid_doc, "video-markers-invalid.json");
    REQUIRE_FALSE(invalid.has_value());
    CHECK(has_code(invalid.error(), "compiled_project.missing_video_marker_base"));
}
