#include "noveltea/core/deferred_video.hpp"
#include "noveltea/world_presentation.hpp"
#include "noveltea/stage_transition.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/assets/prepared_video_texture.hpp"
#include "noveltea/assets/structured_prefetch.hpp"
#include "noveltea/core/compiled_package_codec.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/feature_contract_graph.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/core/player_bootstrap.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "noveltea/jobs/inline_job_executor.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/runtime/flow_prediction.hpp"
#include "noveltea/runtime_presentation_bridge.hpp"
#include "noveltea/render/material_contract.hpp"
#include "../support/json_test_utils.hpp"
#include "../support/json_catch_string_makers.hpp"

#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using namespace noveltea;

template<class Id> Id id(std::string value)
{
    auto parsed = Id::create(std::move(value));
    REQUIRE(parsed);
    return std::move(parsed).value();
}

bool has_code(const core::Diagnostics& diagnostics, std::string_view code)
{
    return std::any_of(
        diagnostics.begin(), diagnostics.end(),
        [code](const core::Diagnostic& diagnostic) { return diagnostic.code == code; });
}

jsoncons::json read_compiled_project_golden(std::string_view name)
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

jsoncons::json read_comprehensive_project()
{
    return read_compiled_project_golden("comprehensive");
}

jsoncons::json scene_prediction_test_document()
{
    auto document = read_compiled_project_golden("scene-program");
    const auto asset_ref = [](std::string_view value) {
        return jsoncons::json(jsoncons::json::object({{"kind", "asset"}, {"id", value}}));
    };
    const auto scene_ref = [](std::string_view value) {
        return jsoncons::json(jsoncons::json::object({{"kind", "scene"}, {"id", value}}));
    };
    const auto point = [&](std::string_view scene,
                           std::optional<std::string_view> step = std::nullopt,
                           bool terminal = false) {
        if (step)
            return jsoncons::json(jsoncons::json::object(
                {{"kind", "scene-step"}, {"scene", scene_ref(scene)}, {"stepId", *step}}));
        return jsoncons::json(jsoncons::json::object(
            {{"kind", terminal ? "scene-terminal" : "scene-entry"}, {"scene", scene_ref(scene)}}));
    };
    const auto sequential = [](std::optional<std::size_t> successor) {
        return jsoncons::json(jsoncons::json::object(
            {{"kind", "sequential"},
             {"successor", successor ? jsoncons::json(*successor) : jsoncons::json(nullptr)}}));
    };

    for (const auto scene_id :
         {"prediction-child", "prediction-detached", "prediction-horizon", "prediction-decision"}) {
        auto scene = jsoncons::json(document["definitions"]["scenes"][0]);
        scene["id"] = scene_id;
        scene["program"]["events"] = jsoncons::json::array();
        scene["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
        document["definitions"]["scenes"].push_back(std::move(scene));
    }

    const std::vector<std::string> assets = {
        "image-prediction-parent-stage",       "image-prediction-child-stage",
        "image-prediction-child-late",         "image-prediction-caller-after",
        "image-prediction-after-short",        "image-prediction-detached-stage",
        "image-prediction-detached-deep",      "image-prediction-foreground",
        "image-prediction-after-strong",       "image-prediction-branch-expected",
        "image-prediction-branch-alternative", "image-prediction-choice-a",
        "image-prediction-choice-b",           "image-prediction-after-lua"};
    jsoncons::json dependency_groups = jsoncons::json::array();
    for (const auto& asset : assets) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                    {"id", asset},
                                    {"kind", "image"},
                                    {"path", "assets/images/" + asset + ".png"},
                                    {"sampling", "linear"},
                                    {"width", 64},
                                    {"height", 64}}));
        dependency_groups.push_back(jsoncons::json::array(
            {jsoncons::json::object({{"kind", "asset"}, {"asset", asset_ref(asset)}})}));
    }
    const auto group = [&](std::string_view asset) {
        return static_cast<std::size_t>(
            std::distance(assets.begin(), std::find(assets.begin(), assets.end(), asset)));
    };
    const auto slice = [&](jsoncons::json prediction_point, std::optional<std::string_view> asset,
                           jsoncons::json control, std::string_view frontier = "normal",
                           jsoncons::json program = jsoncons::json::array()) {
        return jsoncons::json(jsoncons::json::object(
            {{"point", std::move(prediction_point)},
             {"dependencyGroups", asset ? jsoncons::json::array({jsoncons::json(group(*asset))})
                                        : jsoncons::json::array()},
             {"conditionFalseSuccessor", nullptr},
             {"control", std::move(control)},
             {"frontier", frontier},
             {"program", std::move(program)}}));
    };

    jsoncons::json slices = jsoncons::json::array();
    slices.push_back(
        slice(point("prediction-child"), "image-prediction-child-stage", sequential(1)));
    slices.push_back(slice(point("prediction-child", "child-late"), "image-prediction-child-late",
                           sequential(2)));
    slices.push_back(slice(point("prediction-child", std::nullopt, true), std::nullopt,
                           sequential(std::nullopt)));
    slices.push_back(
        slice(point("prediction-detached"), "image-prediction-detached-stage", sequential(4)));
    slices.push_back(slice(point("prediction-detached", "detached-deep"),
                           "image-prediction-detached-deep", sequential(5)));
    slices.push_back(slice(point("prediction-detached", std::nullopt, true), std::nullopt,
                           sequential(std::nullopt)));
    slices.push_back(
        slice(point("prediction-horizon"), "image-prediction-parent-stage", sequential(7)));
    slices.push_back(
        slice(point("prediction-horizon", "await-child"), std::nullopt, sequential(8), "normal",
              jsoncons::json::array({jsoncons::json::object(
                  {{"kind", "call-scene"}, {"scene", scene_ref("prediction-child")}})})));
    slices.push_back(slice(point("prediction-horizon", "caller-after"),
                           "image-prediction-caller-after", sequential(9)));
    slices.push_back(slice(point("prediction-horizon", "short-wait"), std::nullopt, sequential(10),
                           "short-wait"));
    slices.push_back(slice(point("prediction-horizon", "after-short"),
                           "image-prediction-after-short", sequential(11)));
    slices.push_back(slice(
        point("prediction-horizon", "start-detached"), std::nullopt, sequential(12), "normal",
        jsoncons::json::array({jsoncons::json::object(
            {{"kind", "start-detached-scene"}, {"scene", scene_ref("prediction-detached")}})})));
    slices.push_back(slice(point("prediction-horizon", "foreground-after-detached"),
                           "image-prediction-foreground", sequential(13)));
    slices.push_back(slice(point("prediction-horizon", "strong-wait"), std::nullopt, sequential(14),
                           "strong-wait"));
    slices.push_back(slice(point("prediction-horizon", "after-strong"),
                           "image-prediction-after-strong", sequential(15)));
    slices.push_back(slice(point("prediction-horizon", std::nullopt, true), std::nullopt,
                           sequential(std::nullopt)));
    slices.push_back(slice(point("prediction-decision"), std::nullopt, sequential(17)));
    const auto count_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "global-property-comparison"},
         {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
         {"operator", "greater-equal"},
         {"value", 2}}));
    const auto lua_condition = jsoncons::json(
        jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "prediction_branch()"}}));
    slices.push_back(
        slice(point("prediction-decision", "decision-branch"), std::nullopt,
              jsoncons::json::object(
                  {{"kind", "branch"},
                   {"branches",
                    jsoncons::json::array(
                        {jsoncons::json::object({{"condition", count_condition}, {"target", 19}}),
                         jsoncons::json::object({{"condition", lua_condition}, {"target", 18}})})},
                   {"fallback", 19}})));
    slices.push_back(slice(point("prediction-decision", "branch-alternative"),
                           "image-prediction-branch-alternative", sequential(19)));
    slices.push_back(slice(point("prediction-decision", "branch-expected"),
                           "image-prediction-branch-expected", sequential(20)));
    const auto flag_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "global-property-comparison"},
         {"property", jsoncons::json::object({{"kind", "property"}, {"id", "flag"}})},
         {"operator", "truthy"}}));
    slices.push_back(slice(
        point("prediction-decision", "decision-choice"), std::nullopt,
        jsoncons::json::object(
            {{"kind", "choice"},
             {"options",
              jsoncons::json::array({jsoncons::json::object({{"optionId", "choice-a"},
                                                             {"condition", flag_condition},
                                                             {"programs", jsoncons::json::array()},
                                                             {"target", 21}}),
                                     jsoncons::json::object(
                                         {{"optionId", "choice-b"},
                                          {"condition", jsoncons::json::object(
                                                            {{"kind", "lua-predicate"},
                                                             {"source", "prediction_choice_b()"}})},
                                          {"programs", jsoncons::json::array()},
                                          {"target", 22}})})}}),
        "decision"));
    slices.push_back(slice(point("prediction-decision", "choice-a-target"),
                           "image-prediction-choice-a", sequential(23)));
    slices.push_back(slice(point("prediction-decision", "choice-b-target"),
                           "image-prediction-choice-b", sequential(23)));
    slices.push_back(slice(point("prediction-decision", "opaque-lua"), std::nullopt, sequential(24),
                           "normal",
                           jsoncons::json::array({jsoncons::json::object({{"kind", "opaque"}})})));
    slices.push_back(slice(point("prediction-decision", "after-lua"), "image-prediction-after-lua",
                           sequential(25)));
    slices.push_back(slice(point("prediction-decision", std::nullopt, true), std::nullopt,
                           sequential(std::nullopt)));

    document["flowPrediction"] = jsoncons::json::object(
        {{"dependencyGroups", std::move(dependency_groups)}, {"slices", std::move(slices)}});
    return document;
}

jsoncons::json dialogue_prediction_test_document()
{
    auto document = read_compiled_project_golden("dialogue-program");
    auto& groups = document["flowPrediction"]["dependencyGroups"];
    auto& slices = document["flowPrediction"]["slices"];

    const auto add_marker = [&](std::string_view name) {
        const std::string asset{name};
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                    {"id", asset},
                                    {"kind", "image"},
                                    {"path", "assets/images/" + asset + ".png"},
                                    {"sampling", "linear"},
                                    {"width", 64},
                                    {"height", 64}}));
        const auto index = groups.size();
        groups.push_back(jsoncons::json::array({jsoncons::json::object(
            {{"kind", "asset"},
             {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", asset}})}})}));
        return index;
    };
    const auto attach = [&](std::string_view stage, std::optional<std::string_view> segment,
                            std::optional<std::string_view> edge, std::size_t cursor,
                            std::string_view marker) {
        const auto group = add_marker(marker);
        for (auto& slice : (slices).array_range()) {
            const auto& point = slice["point"];
            if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                    "dialogue-position" ||
                noveltea::core::json_access::value_or(point["dialogue"], "id", std::string("")) !=
                    "intro" ||
                noveltea::core::json_access::value_or(point, "stage", std::string("")) != stage ||
                noveltea::core::json_access::value_or(point, "cursor", 0U) != cursor)
                continue;
            if (segment && noveltea::core::json_access::value_or(point, "segmentId",
                                                                 std::string("")) != *segment)
                continue;
            if (edge &&
                noveltea::core::json_access::value_or(point, "edgeId", std::string("")) != *edge)
                continue;
            slice["dependencyGroups"].push_back(group);
            return;
        }
        FAIL("Dialogue prediction fixture point not found for marker " << marker);
    };

    attach("present-segment", "inline-line", std::nullopt, 0, "image-dialogue-before");
    attach("present-segment", "localized-line", std::nullopt, 0, "image-dialogue-current");
    attach("present-segment", "lua-line", std::nullopt, 0, "image-dialogue-after");
    attach("apply-segment-effects", "inline-line", std::nullopt, 0, "image-dialogue-effect-zero");
    attach("apply-segment-effects", "inline-line", std::nullopt, 1, "image-dialogue-effect-one");
    attach("apply-choice-effects", std::nullopt, "choice-redirect", 0,
           "image-dialogue-choice-redirect");
    attach("apply-choice-effects", std::nullopt, "choice-final", 0, "image-dialogue-choice-final");
    attach("follow-edge", std::nullopt, "start-choice", 0, "image-dialogue-continuation");

    const auto child_group = add_marker("image-dialogue-child");
    for (auto& slice : (slices).array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-entry" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "opening") {
            slice["dependencyGroups"].push_back(child_group);
            break;
        }
    }
    const auto room_completion_group = add_marker("image-dialogue-room-completion");
    for (auto& slice : (slices).array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "room-lifecycle" &&
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) ==
                "start" &&
            noveltea::core::json_access::value_or(point, "stage", std::string("")) ==
                "presentation") {
            slice["dependencyGroups"].push_back(room_completion_group);
            break;
        }
    }
    for (auto& slice : (slices).array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "dialogue-position" &&
            noveltea::core::json_access::value_or(point["dialogue"], "id", std::string("")) ==
                "intro" &&
            noveltea::core::json_access::value_or(point, "stage", std::string("")) ==
                "present-segment" &&
            noveltea::core::json_access::value_or(point, "segmentId", std::string("")) ==
                "dialogue-lua") {
            slice["program"] = jsoncons::json::array({jsoncons::json::object(
                {{"kind", "call-scene"},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}})});
            slice["frontier"] = "normal";
            break;
        }
    }
    return document;
}

jsoncons::json shader_material_manifest()
{
    return noveltea::core::json_access::parse(R"json({
      "schema":"noveltea.shader-materials",
      "shaders":{
        "sprite-shader":{
          "display_name":"Sprite",
          "interface_contract":"noveltea.material-preset:engine-2d:1",
          "interface_fingerprint":"sha256:84825af836a723228d478628981262446dec4cf82b3f4007173809528973c013",
          "roles":["engine-2d","postprocess"],
          "role_bindings":{},
          "stages":{
            "vertex":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.vs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}},
            "fragment":{"compiled":{"glsl-330":{"runtimePath":"project:/shaders/bgfx/glsl-330/sprite.fs.bin","byteHash":"sha256:0000000000000000000000000000000000000000000000000000000000000000","byteSize":1}}}
          },
          "uniforms":{},
          "samplers":{
            "s_static":{"type":"texture2d","stage":3,"binding":null}
          }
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
          "textures":{
            "s_static":{"source":"project:/assets/images/main.png",
                        "address":"repeat","filter":"nearest","colorSpace":"linear","alphaInterpretation":"straight"}
          }
        },
        "scene-postprocess-material":{
          "display_name":"Scene Postprocess",
          "role":"postprocess",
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
        }
      }
    })json")
        .value();
}

jsoncons::json package_manifest_for(const core::CompiledProject& project)
{
    jsoncons::json entries =
        jsoncons::json::array({jsoncons::json::object({{"path", "game"}, {"size", 10}})});
    for (const auto& asset : project.assets())
        if (asset.kind != core::compiled::AssetKind::Video)
            entries.push_back(jsoncons::json::object({{"path", asset.path}, {"size", 10}}));
    entries.push_back(jsoncons::json::object({{"path", "shader-materials.json"}, {"size", 10}}));
    entries.push_back(
        jsoncons::json::object({{"path", "shaders/bgfx/glsl-330/sprite.vs.bin"}, {"size", 10}}));
    entries.push_back(
        jsoncons::json::object({{"path", "shaders/bgfx/glsl-330/sprite.fs.bin"}, {"size", 10}}));
    jsoncons::json manifest = jsoncons::json::object({
        {"format", "noveltea.runtime-package"},
        {"runtime_api_version", noveltea::core::player_runtime_api_version},
        {"kind", "runtime"},
        {"created_by", "structured-prefetch-test"},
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
        {"shader_variants", jsoncons::json::array({"glsl-330"})},
        {"shader_materials", jsoncons::json::object({{"entry", "shader-materials.json"},
                                                     {"schema", "noveltea.shader-materials"},
                                                     {"sources_stripped", true}})},
        {"entries", std::move(entries)},
    });
    if (!project.required_features().empty())
        manifest["required_features"] = project.required_features();
    return manifest;
}

std::vector<core::RuntimePackageFile> inventory_for(const core::RuntimePackageManifest& manifest)
{
    std::vector<core::RuntimePackageFile> files;
    for (const auto& entry : manifest.entries)
        files.push_back({entry.path, entry.size, entry.checksum});
    return files;
}

core::LoadedCompiledPackage package_from_document(jsoncons::json document, std::string source_path,
                                                  bool include_active_text = false,
                                                  bool include_text_sampler = false)
{
    auto project = core::decode_compiled_project(document, std::move(source_path));
    if (!project) {
        for (const auto& diagnostic : project.error())
            WARN(diagnostic.code << ": " << diagnostic.message);
    }
    REQUIRE(project);
    auto manifest = core::decode_runtime_package_manifest(package_manifest_for(project.value()));
    REQUIRE(manifest);
    auto material_manifest = shader_material_manifest();
    if (include_active_text) {
        const auto* preset = material_preset_contract("active-text");
        REQUIRE(preset);
        auto shader = jsoncons::json(material_manifest["shaders"]["sprite-shader"]);
        shader["interface_contract"] = preset->contract_identity;
        shader["interface_fingerprint"] = preset->contract_fingerprint;
        shader["roles"] = jsoncons::json::array({"active-text"});
        shader["samplers"] = jsoncons::json::object(
            {{"s_textAtlas", jsoncons::json::object(
                                 {{"type", "texture2d"}, {"stage", 0u}, {"binding", nullptr}})}});
        if (include_text_sampler)
            shader["samplers"]["s_pattern"] = jsoncons::json::object(
                {{"type", "texture2d"}, {"stage", 1u}, {"binding", nullptr}});
        material_manifest["shaders"]["text-shader"] = std::move(shader);
        material_manifest["materials"]["text-material"] =
            jsoncons::json::object({{"display_name", "Text"},
                                    {"role", "active-text"},
                                    {"shader", "text-shader"},
                                    {"uniforms", jsoncons::json::object()},
                                    {"textures", jsoncons::json::object()}});
        if (include_text_sampler)
            material_manifest["materials"]["text-material"]["textures"]["s_pattern"] =
                jsoncons::json::object({{"source", "project:/assets/images/main.png"},
                                        {"address", "clamp"},
                                        {"filter", "linear"},
                                        {"colorSpace", "linear"},
                                        {"alphaInterpretation", "straight"}});
    }
    auto shader_materials = core::decode_shader_material_manifest(material_manifest);
    if (!shader_materials) {
        for (const auto& diagnostic : shader_materials.error())
            WARN(diagnostic.code << ": " << diagnostic.message);
    }
    REQUIRE(shader_materials);
    auto inventory = inventory_for(manifest.value());
    auto package =
        core::assemble_compiled_package(std::move(project).value(), std::move(manifest).value(),
                                        std::move(shader_materials).value(), std::move(inventory));
    if (!package) {
        for (const auto& diagnostic : package.error())
            WARN(diagnostic.code << ": " << diagnostic.message);
    }
    REQUIRE(package);
    return std::move(package).value();
}

core::LoadedCompiledPackage collector_package(bool include_text_style = false,
                                              bool include_stage = false)
{
    auto document = read_comprehensive_project();
    auto french_locale = (document["localization"]["locales"]).at(0);
    french_locale["locale"] = "fr";
    french_locale["parentLocale"] = nullptr;
    french_locale["supported"] = true;
    french_locale["nativeName"] = "français";
    french_locale["displayName"] = "français";
    french_locale["fontStack"] = jsoncons::json::array();
    document["localization"]["locales"].push_back(std::move(french_locale));
    document["localization"]["catalogs"].push_back(
        jsoncons::json::object({{"locale", "fr"}, {"entries", jsoncons::json::array()}}));
    document["resources"]["assets"].push_back(jsoncons::json::object(
        {{"aliases", jsoncons::json::array()},
         {"id", "image-current"},
         {"kind", "image"},
         {"path", "assets/images/current.png"},
         {"sampling", "linear"},
         {"width", 64},
         {"height", 64},
         {"localized", jsoncons::json::array({
                           jsoncons::json::object(
                               {{"locale", "fr"},
                                {"state", "variant"},
                                {"asset", jsoncons::json::object(
                                              {{"kind", "asset"}, {"id", "image-current-fr"}})}}),
                       })}}));
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                {"id", "image-current-fr"},
                                {"kind", "image"},
                                {"path", "assets/images/current-fr.png"},
                                {"sampling", "linear"},
                                {"width", 64},
                                {"height", 64}}));
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                {"id", "image-alt"},
                                {"kind", "image"},
                                {"path", "assets/images/alt.png"},
                                {"sampling", "nearest"},
                                {"width", 64},
                                {"height", 64}}));
    auto* tower = test_support::json_object_by_id(document["stages"], "room:tower:default");
    REQUIRE(tower);
    (*tower)["nodes"].push_back(noveltea::core::json_access::parse(R"({
        "id":"background","plane":"world-background",
        "bounds":{"x":0,"y":0,"width":1920,"height":1080},
        "visual":{"kind":"image","image":{"kind":"asset","id":"image-alt"}}
    })")
                                    .value());
    document["definitions"]["scenes"][0]["stage"]["background"]["asset"] =
        jsoncons::json::object({{"id", "image-main"}, {"kind", "asset"}});
    document["definitions"]["scenes"][0]["terminal"] = jsoncons::json::object(
        {{"kind", "continue-dialogue"},
         {"dialogue", jsoncons::json::object({{"id", "intro"}, {"kind", "dialogue"}})}});
    document["definitions"]["dialogues"][0]["completion"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"id", "opening"}, {"kind", "scene"}})}});
    auto use_verb = jsoncons::json(document["definitions"]["verbs"][0]);
    use_verb["id"] = "use";
    use_verb["slots"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "target"},
         {"label",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Target"}})}})},
         {"prompt",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Target"}})}})},
         {"selectors",
          jsoncons::json::array({jsoncons::json::object({{"kind", "any-subject"}})})}})});
    use_verb["bindingOrder"] = jsoncons::json::array({"target"});
    use_verb["offers"] = jsoncons::json::array();
    document["definitions"]["verbs"].push_back(std::move(use_verb));
    const auto alpha_hotspot = jsoncons::json::array({jsoncons::json::object(
        {{"target", jsoncons::json::object({{"kind", "owner"}})},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"highlight", jsoncons::json::object({{"kind", "default"}})},
         {"id", "shared-alpha"},
         {"inputOrder", 0},
         {"label", "Shared alpha"},
         {"cursor", nullptr},
         {"sampleVisualAlpha", true},
         {"shape", jsoncons::json::object(
                       {{"kind", "rect"},
                        {"bounds",
                         jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}})},
                        {"motionTracks", jsoncons::json::array()}})}})});
    auto* coin = test_support::json_object_by_id(document["definitions"]["interactables"], "coin");
    REQUIRE(coin != nullptr);
    (*coin)["presentation"]["inputRegions"] = jsoncons::json::array({jsoncons::json::object(
        {{"target", jsoncons::json::object({{"kind", "owner"}})},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"highlight", jsoncons::json::object({{"kind", "none"}})},
         {"id", "coin-none"},
         {"inputOrder", 0},
         {"label", "Coin none"},
         {"cursor", nullptr},
         {"shape", jsoncons::json::object(
                       {{"kind", "rect"},
                        {"bounds", jsoncons::json::object(
                                       {{"x", 0.0}, {"y", 0.0}, {"width", 1.0}, {"height", 1.0}})},
                        {"motionTracks", jsoncons::json::array()}})}})});
    auto* key = test_support::json_object_by_id(document["definitions"]["interactables"], "key");
    REQUIRE(key != nullptr);
    (*key)["presentation"]["inputRegions"] = alpha_hotspot;
    auto* hall = test_support::json_object_by_id(document["stages"], "room:hall:default");
    REQUIRE(hall);
    auto* background = test_support::json_object_by_id((*hall)["nodes"], "background");
    REQUIRE(background);
    (*background)["inputRegions"] = noveltea::core::json_access::parse(R"([
        {"id":"hall-door","shape":"normalized-rect",
         "rect":{"x":0.25,"y":0.25,"width":0.5,"height":0.5},
         "alphaMask":{"kind":"asset","id":"image-main"},
         "highlight":{"kind":"default"}}
    ])")
                                        .value();
    document["roomStageMounts"]["hall"][0]["regionBindings"] =
        noveltea::core::json_access::parse(R"([
        {"node":{"compositionInstances":[],"terminal":["background"]},"regionId":"hall-door",
         "target":{"kind":"exit","exitId":"south-exit"}}
    ])")
            .value();

    if (include_text_style) {
        document["resources"]["materialInterfaces"].push_back(
            jsoncons::json::object({{"id", "text-material"},
                                    {"role", "active-text"},
                                    {"parameters", jsoncons::json::array()}}));
        document["typography"]["styles"]["pattern"] = jsoncons::json::object(
            {{"localeOverrides", jsoncons::json::object()},
             {"material",
              jsoncons::json::object(
                  {{"material",
                    jsoncons::json::object({{"kind", "material"}, {"id", "text-material"}})},
                   {"parameters", jsoncons::json::array()},
                   {"textures",
                    jsoncons::json::array({jsoncons::json::object(
                        {{"name", "s_pattern"},
                         {"source", jsoncons::json::object(
                                        {{"kind", "asset"}, {"id", "image-current"}})}})})}})}});
        document["typography"]["defaultStyle"] = "pattern";
    }
    if (include_stage) {
        document["roomStageMounts"]["start"] =
            noveltea::core::json_access::parse(
                R"([{"slotId":"stage","stage":{"kind":"stage","id":"stage"},"regionBindings":[{"node":{"compositionInstances":[],"terminal":["sprite"]},"regionId":"hit","target":{"kind":"exit","exitId":"north-exit"}}]}])")
                .value();
        auto& stages = document["stages"];
        stages.erase(
            std::remove_if((stages).array_range().begin(), (stages).array_range().end(),
                           [](const auto& stage) { return stage["id"] == "room:start:default"; }),
            (stages).array_range().end());
        document["stages"].push_back(noveltea::core::json_access::parse(R"(
          {"id":"stage","space":"canvas-2d","nodes":[
            {"id":"camera","camera":{"projection":"canvas-2d"}},
            {"id":"sprite","bounds":{"x":0,"y":0,"width":1,"height":1},
             "visual":{"kind":"image","image":{"kind":"asset","id":"image-main"}},
             "inputRegions":[{"id":"hit","shape":"bounds",
                 "alphaMask":{"kind":"asset","id":"image-current"}}]}]}
        )")
                                         .value());
    }
    return package_from_document(std::move(document), "structured-prefetch-project.json",
                                 include_text_style, include_text_style);
}

core::LoadedCompiledPackage animation_collector_package()
{
    auto document = read_comprehensive_project();
    for (const auto& id : {"animation-frame-a", "animation-frame-b", "animation-frame-c"})
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                    {"id", id},
                                    {"kind", "image"},
                                    {"path", std::string("assets/images/") + id + ".png"},
                                    {"sampling", "linear"},
                                    {"width", 32},
                                    {"height", 32}}));
    document["resources"]["animations"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "rain-loop"},
         {"canvas", jsoncons::json::object({{"width", 64}, {"height", 32}})},
         {"defaultMotionId", "fall"},
         {"motions",
          jsoncons::json::array(
              {jsoncons::json::object(
                   {{"id", "fall"},
                    {"kind", "sprite-sequence"},
                    {"markers", jsoncons::json::array(
                                    {jsoncons::json::object({{"id", "quarter"}, {"timeMs", 25}})})},
                    {"frames",
                     jsoncons::json::array(
                         {jsoncons::json::object(
                              {{"image", jsoncons::json::object(
                                             {{"kind", "asset"}, {"id", "animation-frame-a"}})},
                               {"durationMs", 50}}),
                          jsoncons::json::object(
                              {{"image", jsoncons::json::object(
                                             {{"kind", "asset"}, {"id", "animation-frame-b"}})},
                               {"durationMs", 100}})})}}),
               jsoncons::json::object(
                   {{"id", "inspect"},
                    {"kind", "sprite-sequence"},
                    {"markers", jsoncons::json::array()},
                    {"frames",
                     jsoncons::json::array({jsoncons::json::object(
                         {{"image", jsoncons::json::object(
                                        {{"kind", "asset"}, {"id", "animation-frame-c"}})},
                          {"durationMs", 100}})})}})})}})});
    auto* hall = test_support::json_object_by_id(document["stages"], "room:hall:default");
    REQUIRE(hall);
    (*hall)["nodes"].push_back(noveltea::core::json_access::parse(R"({
        "id":"rain","plane":"world-background",
        "bounds":{"x":0,"y":0,"width":1920,"height":1080},
        "visual":{"kind":"animation","animation":{"kind":"animation","id":"rain-loop"},
                  "motionId":null,"playback":null},
        "materialApplication":{"material":{"kind":"material","id":"sprite-material"},
                               "parameters":[],"textures":[]},
        "visualClock":"gameplay"
    })")
                                   .value());
    auto* key = test_support::json_object_by_id(document["definitions"]["interactables"], "key");
    REQUIRE(key != nullptr);
    (*key)["presentation"]["visual"] = jsoncons::json::object(
        {{"kind", "animation"},
         {"animation", jsoncons::json::object({{"kind", "animation"}, {"id", "rain-loop"}})},
         {"motionId", nullptr},
         {"playback", nullptr}});
    (*key)["presentation"]["inputRegions"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "alpha"},
         {"label", "Key"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"inputOrder", 0},
         {"highlight", jsoncons::json::object({{"kind", "none"}})},
         {"target", jsoncons::json::object({{"kind", "owner"}})},
         {"cursor", nullptr},
         {"sampleVisualAlpha", true},
         {"shape", jsoncons::json::object(
                       {{"kind", "rect"},
                        {"bounds",
                         jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}})},
                        {"motionTracks", jsoncons::json::array()}})}})});
    return package_from_document(std::move(document), "structured-prefetch-animation-project.json");
}

core::LoadedCompiledPackage video_animation_collector_package(bool defer_english = false)
{
    auto document = read_comprehensive_project();
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                {"id", "video-source"},
                                {"kind", "video"},
                                {"path", "assets/video/source.mov"}}));
    auto& videos = document["resources"]["assets"];
    videos[videos.size() - 1]["markers"] =
        core::json_access::parse(R"([{"id":"shared","timeMs":50},{"id":"middle","timeMs":10}])")
            .value();
    videos[videos.size() - 1]["markerOverrides"] =
        core::json_access::parse(R"([{"locale":"es","markers":[{"id":"shared","timeMs":100}]}])")
            .value();
    videos[videos.size() - 1]["localized"] = core::json_access::parse(R"([
        {"locale":"en","state":"variant","asset":{"kind":"asset","id":"video-en"}},
        {"locale":"es","state":"source"}
    ])")
                                                 .value();
    videos.push_back(jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                             {"id", "video-en"},
                                             {"kind", "video"},
                                             {"path", "assets/video/en.mov"}}));
    jsoncons::json video_motion = jsoncons::json::object({
        {"id", "idle"},
        {"kind", "video"},
        {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "video-source"}})},
        {"sourceRange", jsoncons::json::object({{"startMs", 0}, {"endMs", 150}})},
        {"markers",
         jsoncons::json::array({jsoncons::json::object({{"id", "middle"}, {"timeMs", 50}})})},
    });
    document["resources"]["animations"] = jsoncons::json::array({
        jsoncons::json::object({{"id", "video-loop"},
                                {"canvas", jsoncons::json::object({{"width", 64}, {"height", 32}})},
                                {"defaultMotionId", "idle"},
                                {"motions", jsoncons::json::array({std::move(video_motion)})}}),
    });
    auto project =
        core::decode_compiled_project(document, "structured-prefetch-video-project.json");
    REQUIRE(project);
    auto manifest_json = package_manifest_for(project.value());
    constexpr std::string_view video_path =
        "assets/.prepared-media/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/"
        "opaque.webm";
    if (!defer_english)
        manifest_json["entries"].push_back(
            jsoncons::json::object({{"path", video_path}, {"size", 10}}));
    const auto fallback_path = "assets/.prepared-media/" + std::string(64, 'b') + "/opaque.webm";
    manifest_json["entries"].push_back(
        jsoncons::json::object({{"path", fallback_path}, {"size", 10}}));
    auto manifest = core::decode_runtime_package_manifest(manifest_json);
    REQUIRE(manifest);
    auto shader_materials = core::decode_shader_material_manifest(shader_material_manifest());
    REQUIRE(shader_materials);
    core::PreparedMediaCatalog prepared{
        {core::PreparedVideo{id<core::AssetId>("video-source"),
                             std::string(64, 'b'),
                             core::PreparedBrowserVideo{fallback_path, 64, 32},
                             {{80}, {120}}},
         core::PreparedVideo{id<core::AssetId>("video-en"),
                             std::string(64, 'a'),
                             core::PreparedBrowserVideo{std::string(video_path), 64, 32},
                             {{50}, {100}}}}};
    if (defer_english)
        prepared.videos.pop_back();
    auto inventory = inventory_for(manifest.value());
    auto package = core::assemble_compiled_package(
        std::move(project).value(), std::move(manifest).value(),
        std::move(shader_materials).value(), std::move(inventory), std::move(prepared),
        {.allow_deferred_videos = defer_english});
    REQUIRE(package);
    return std::move(package).value();
}

template<class Request, class Predicate>
std::optional<std::size_t>
find_request(const std::vector<assets::StructuredAssetRequestDescriptor>& list, Predicate predicate)
{
    for (std::size_t index = 0; index < list.size(); ++index) {
        const auto* request = std::get_if<Request>(&list[index].request);
        if (request != nullptr && predicate(*request))
            return index;
    }
    return std::nullopt;
}

template<class Request>
assets::StructuredAssetRequestDescriptor descriptor(Request request,
                                                    assets::AssetSourceGeneration generation)
{
    assets::AssetCacheKey key;
    if constexpr (std::is_same_v<Request, assets::FontAssetRequest>)
        key = assets::make_font_cache_key(request, generation);
    else if constexpr (std::is_same_v<Request, assets::TextureAssetRequest>)
        key = assets::make_texture_cache_key(request, generation);
    else if constexpr (std::is_same_v<Request, assets::HotspotMaskAssetRequest>)
        key = assets::make_hotspot_mask_cache_key(request, generation);
    else if constexpr (std::is_same_v<Request, assets::ShaderProgramAssetRequest>)
        key = assets::make_shader_program_cache_key(request, generation);
    else if constexpr (std::is_same_v<Request, assets::MaterialAssetRequest>)
        key = assets::make_material_cache_key(request, generation);
    else
        key = assets::make_audio_cache_key(request, generation);
    return {.request = std::move(request), .cache_key = std::move(key)};
}

assets::ResidencyBudget generous_budget()
{
    constexpr std::uint64_t generous = 64u * 1024u * 1024u;
    return {.source_bytes = generous,
            .prepared_cpu_bytes = generous,
            .gpu_bytes = generous,
            .audio_bytes = generous,
            .temporary_bytes = generous,
            .warm_prepared_cpu_bytes = generous,
            .warm_gpu_bytes = generous,
            .warm_audio_bytes = generous};
}

template<class T> class ImmediatePreparationTask final : public assets::AssetPreparationTask<T> {
public:
    explicit ImmediatePreparationTask(T asset, std::size_t* steps = nullptr)
        : m_asset(std::move(asset)), m_steps(steps)
    {
    }

    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override
    {
        return {.prepared_cpu_bytes = 1};
    }

    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override
    {
        if (m_steps != nullptr)
            ++*m_steps;
        m_ready = !context.cancellation_requested();
        return {.status = jobs::JobStepStatus::Completed, .diagnostics = {}};
    }

    [[nodiscard]] core::Result<assets::PreparedAsset<T>, core::Diagnostics>
    finalize_on_owner() noexcept override
    {
        if (!m_ready) {
            return core::Result<assets::PreparedAsset<T>, core::Diagnostics>::failure(
                {{.code = "test.prefetch_not_ready", .message = "test task was canceled"}});
        }
        return core::Result<assets::PreparedAsset<T>, core::Diagnostics>::success(
            {.asset = std::move(m_asset),
             .cost = {.prepared_cpu_bytes = 1},
             .destroy_on_owner = {}});
    }

private:
    T m_asset;
    std::size_t* m_steps = nullptr;
    bool m_ready = false;
};

struct DispatchRecorder {
    std::vector<std::string> calls;
    std::size_t preparation_steps = 0;
    bool reject_material = false;
};

class PrefetchGenerationCaptureSink final : public core::AssetTelemetrySink {
public:
    void record(core::AssetTelemetryEvent event) noexcept override
    {
        events.push_back(std::move(event));
    }

    [[nodiscard]] core::AssetTelemetrySnapshot snapshot_on_owner() const override { return {}; }

    void record_prefetch_generation(
        const core::AssetProfilerPrefetchGenerationRecord& record) noexcept override
    {
        generations.push_back(record);
    }

    void
    record_prefetch_generation_released(assets::PrefetchGenerationId generation) noexcept override
    {
        released.push_back(generation);
    }

    void record_asset_wait_started(const core::AssetWaitStart& wait) noexcept override
    {
        wait_starts.push_back(wait);
    }

    void record_asset_wait_finished(const core::AssetWaitFinish& wait) noexcept override
    {
        wait_finishes.push_back(wait);
    }

    std::vector<core::AssetProfilerPrefetchGenerationRecord> generations;
    std::vector<assets::PrefetchGenerationId> released;
    std::vector<core::AssetWaitStart> wait_starts;
    std::vector<core::AssetWaitFinish> wait_finishes;
    std::vector<core::AssetTelemetryEvent> events;
};

class RecordingFontLoader final : public assets::FontAssetLoader {
public:
    explicit RecordingFontLoader(DispatchRecorder& recorder) : m_recorder(recorder) {}
    std::unique_ptr<assets::AssetPreparationTask<assets::FontAsset>>
    create_font_preparation_task(const assets::FontAssetRequest& request) override
    {
        m_recorder.calls.push_back("font:" + request.alias);
        if (request.alias == rejected_alias)
            return {};
        return std::make_unique<ImmediatePreparationTask<assets::FontAsset>>(
            assets::FontAsset{.resolved_alias = request.alias}, &m_recorder.preparation_steps);
    }

    std::string rejected_alias;

private:
    DispatchRecorder& m_recorder;
};

class RecordingVideoSession final : public assets::VideoTextureSession {
public:
    explicit RecordingVideoSession(assets::TextureAssetLoader& loader)
        : m_loader(loader), m_id(next_id++)
    {
    }
    std::uint64_t identity() const noexcept override { return m_id; }
    const char* backend() const noexcept override { return "recording-video"; }
    std::uint64_t uploads_on_owner() const noexcept override { return m_uploads; }
    void set_presented_texture_on_owner(std::uint16_t) noexcept override {}
    std::shared_ptr<assets::VideoTextureResidencyPin>
    retain_residency(const assets::AssetLease<assets::TextureAsset>&) override
    {
        return nullptr;
    }
    std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
    create_texture_preparation_task(assets::TextureAssetRequest request) override
    {
        ++m_uploads;
        return m_loader.create_texture_preparation_task(request);
    }

private:
    assets::TextureAssetLoader& m_loader;
    inline static std::uint64_t next_id = 1;
    std::uint64_t m_id;
    std::uint64_t m_uploads = 0;
};
class RecordingVideoSource final : public assets::VideoTextureSource {
public:
    explicit RecordingVideoSource(assets::TextureAssetLoader& loader) : m_loader(loader) {}
    std::shared_ptr<assets::VideoTextureSession> create_session() override
    {
        return std::make_shared<RecordingVideoSession>(m_loader);
    }

private:
    assets::TextureAssetLoader& m_loader;
};

class RecordingTextureLoader final : public assets::TextureAssetLoader {
public:
    explicit RecordingTextureLoader(DispatchRecorder& recorder) : m_recorder(recorder) {}
    std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
    create_texture_preparation_task(const assets::TextureAssetRequest& request) override
    {
        requests.push_back(request);
        m_recorder.calls.push_back("texture:" + request.path);
        if ((!rejected_path.empty() && request.path == rejected_path) ||
            (rejected_video_time_ms && request.video_sample &&
             request.video_sample->time_ms == *rejected_video_time_ms))
            return {};
        assets::TextureAsset texture{
            .handle =
                static_cast<std::uint16_t>(request.path.ends_with("animation-frame-b.png") ? 2 : 1),
            .path = request.path,
            .width = static_cast<std::uint16_t>(
                request.path.ends_with("animation-frame-b.png") ? 48 : 24),
            .height = 32,
            .sampler = request.sampler,
            .video_source = request.video_sample && !request.video_session
                                ? std::make_shared<RecordingVideoSource>(*this)
                                : nullptr,
            .video_session = request.video_session,
            .region_highlight = request.region_highlight};
        if (request.retain_alpha_coverage) {
            const auto stride = (texture.width + 7) / 8;
            texture.alpha_coverage = assets::TextureAlphaCoverage{
                .width = texture.width,
                .height = texture.height,
                .row_stride_bytes = static_cast<std::uint32_t>(stride),
                .occupancy_bits = std::vector<std::uint8_t>(stride * texture.height, 255)};
        }
        return std::make_unique<ImmediatePreparationTask<assets::TextureAsset>>(
            std::move(texture), &m_recorder.preparation_steps);
    }

    std::vector<assets::TextureAssetRequest> requests;
    std::string rejected_path;
    std::optional<double> rejected_video_time_ms;

private:
    DispatchRecorder& m_recorder;
};

class RecordingHotspotMaskLoader final : public assets::HotspotMaskAssetLoader {
public:
    explicit RecordingHotspotMaskLoader(DispatchRecorder& recorder) : m_recorder(recorder) {}
    std::unique_ptr<assets::AssetPreparationTask<assets::HotspotMaskAsset>>
    create_hotspot_mask_preparation_task(const assets::HotspotMaskAssetRequest& request) override
    {
        m_recorder.calls.push_back("hotspot-mask");
        return std::make_unique<ImmediatePreparationTask<assets::HotspotMaskAsset>>(
            assets::HotspotMaskAsset{.owner = request.owner,
                                     .handle = 3,
                                     .width = request.width,
                                     .height = request.height},
            &m_recorder.preparation_steps);
    }

private:
    DispatchRecorder& m_recorder;
};

class RecordingShaderLoader final : public assets::ShaderProgramAssetLoader {
public:
    explicit RecordingShaderLoader(DispatchRecorder& recorder) : m_recorder(recorder) {}
    std::unique_ptr<assets::AssetPreparationTask<assets::ShaderProgramAsset>>
    create_shader_program_preparation_task(
        const assets::ShaderProgramAssetRequest& request) override
    {
        m_recorder.calls.push_back("shader:" + request.resolution.key.material_id);
        return std::make_unique<ImmediatePreparationTask<assets::ShaderProgramAsset>>(
            assets::ShaderProgramAsset{.handle = 2, .key = request.resolution.key},
            &m_recorder.preparation_steps);
    }

private:
    DispatchRecorder& m_recorder;
};

class RecordingMaterialLoader final : public assets::MaterialAssetLoader {
public:
    explicit RecordingMaterialLoader(DispatchRecorder& recorder) : m_recorder(recorder) {}
    std::unique_ptr<assets::AssetPreparationTask<assets::MaterialAsset>>
    create_material_preparation_task(const assets::MaterialAssetRequest& request) override
    {
        m_recorder.calls.push_back("material:" + request.id);
        if (m_recorder.reject_material)
            return {};
        return std::make_unique<ImmediatePreparationTask<assets::MaterialAsset>>(
            assets::MaterialAsset{.definition = definition, .id = request.id},
            &m_recorder.preparation_steps);
    }

    const MaterialDefinition* definition = nullptr;

private:
    DispatchRecorder& m_recorder;
};

class RecordingAudioLoader final : public assets::AudioAssetLoader {
public:
    explicit RecordingAudioLoader(DispatchRecorder& recorder) : m_recorder(recorder) {}
    std::unique_ptr<assets::AssetPreparationTask<assets::AudioAsset>>
    create_audio_preparation_task(const assets::AudioAssetRequest& request) override
    {
        m_recorder.calls.push_back("audio:" + request.path);
        return std::make_unique<ImmediatePreparationTask<assets::AudioAsset>>(
            assets::AudioAsset{.clip = AudioClipHandle{1},
                               .path = request.path,
                               .mode = request.mode,
                               .kind = request.kind},
            &m_recorder.preparation_steps);
    }

private:
    DispatchRecorder& m_recorder;
};

struct PlannerFixture {
    jobs::InlineJobExecutor executor;
    std::shared_ptr<assets::AssetResidencyManager> residency;
    assets::AssetManager manager;
    DispatchRecorder recorder;
    RecordingFontLoader fonts{recorder};
    RecordingTextureLoader textures{recorder};
    RecordingHotspotMaskLoader hotspot_masks{recorder};
    RecordingShaderLoader shaders{recorder};
    RecordingMaterialLoader materials{recorder};
    RecordingAudioLoader audio{recorder};

    explicit PlannerFixture(core::AssetTelemetrySink* telemetry = nullptr,
                            assets::ResidencyBudget budget = generous_budget())
        : residency(std::make_shared<assets::AssetResidencyManager>(budget))
    {
        REQUIRE(manager.configure_async_requests(executor, residency, telemetry));
        manager.bind_font_loader(&fonts);
        manager.bind_texture_loader(&textures);
        manager.bind_hotspot_mask_loader(&hotspot_masks);
        manager.bind_shader_program_loader(&shaders);
        manager.bind_material_loader(&materials);
        manager.bind_audio_loader(&audio);
    }

    ~PlannerFixture()
    {
        executor.begin_shutdown();
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    }

    void run_until_idle()
    {
        for (std::size_t iteration = 0; iteration < 256; ++iteration) {
            (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
            if (!executor.advance_one_step()) {
                (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
                return;
            }
        }
        FAIL("inline executor did not become idle");
    }
};

assets::ShaderProgramAssetRequest shader_request(std::string material)
{
    assets::ShaderProgramAssetRequest request;
    request.resolution.key.material_id = std::move(material);
    request.resolution.key.variant = "glsl-330";
    request.resolution.key.vertex_path = "project:/shaders/test.vs.bin";
    request.resolution.key.fragment_path = "project:/shaders/test.fs.bin";
    return request;
}

// Mandatory readiness consumes the mounted graph, even in isolated asset tests.
// No production Room-family projection is needed to construct these witnesses.
core::StageNode sprite_node(core::StageNodeId node_id, core::compiled::Visual source,
                            std::optional<core::MaterialId> material = std::nullopt,
                            bool alpha = false)
{
    core::StageNode node{.id = std::move(node_id)};
    core::Visual visual{.source = std::move(source)};
    if (material)
        visual.material = core::compiled::MaterialApplication{*material, {}, {}};
    node.attachments.emplace_back(std::move(visual));
    if (alpha)
        node.attachments.emplace_back(core::InputRegion{.id = id<core::InputRegionId>("alpha"),
                                                        .shape = Rect{0, 0, 1, 1},
                                                        .sample_visual_alpha = true});
    return node;
}

void mount_asset_stage(core::RuntimePresentationSnapshot& snapshot,
                       std::vector<core::StageNode> nodes,
                       core::StageOccurrences* retained = nullptr)
{
    const auto stage_id = id<core::StageId>("asset-stage");
    core::StageNode camera{.id = id<core::StageNodeId>("camera")};
    camera.attachments.emplace_back(core::Camera{core::Canvas2D{}});
    const auto camera_id = camera.id;
    nodes.insert(nodes.begin(), std::move(camera));
    core::SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id,
                               core::Stage{stage_id,
                                           core::StageSpace::Canvas2D,
                                           std::move(nodes),
                                           {{{{}, {camera_id}}, core::ViewportOutput{}}}});
    const core::StageMount mount{
        {core::RoomPresentationOwner{snapshot.current_room.value_or(id<core::RoomId>("hall"))},
         id<core::StageMountSlotId>("asset-stage")},
        stage_id};
    core::StageOccurrences local;
    auto& occurrences = retained ? *retained : local;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
}

void mount_image_stage(core::RuntimePresentationSnapshot& snapshot, std::string image,
                       bool alpha = false)
{
    mount_asset_stage(snapshot,
                      {sprite_node(id<core::StageNodeId>("sprite"),
                                   core::compiled::ImageVisual{id<core::AssetId>(std::move(image))},
                                   std::nullopt, alpha)});
}

} // namespace

TEST_CASE("mandatory collector builds typed publication closure without speculative traversal",
          "[assets][structured-prefetch][mandatory-assets]")
{
    auto package = collector_package();
    const assets::AssetSourceGeneration generation{41};
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    CHECK_FALSE(has_code(index.diagnostics(), "assets.prefetch_shader_resolution_failed"));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.current_room = id<core::RoomId>("start");
    mount_image_stage(snapshot, "image-current");
    snapshot.desired_audio.push_back(core::PresentationDesiredAudio{
        .instance = id<core::DesiredAudioInstanceId>("voice-current"),
        .owner = core::RoomPresentationOwner{id<core::RoomId>("start")},
        .purpose = core::compiled::AudioPurpose::Voice,
        .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
        .asset = id<core::AssetId>("audio-voice")});

    assets::MandatoryAssetDependencyContext context;
    context.current_presentation = &snapshot;

    const assets::MandatoryAssetDependencyCollector collector(index);
    const auto collected = collector.collect(context);

    REQUIRE(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/current.png";
    }));
    REQUIRE(find_request<assets::AudioAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/audio/voice.ogg" &&
               request.kind == AudioClipKind::Voice;
    }));

    std::vector<assets::AssetCacheKey> keys;
    for (const auto& item : collected.requests) {
        CHECK(item.cache_key.source_generation == generation);
        CHECK(std::find(keys.begin(), keys.end(), item.cache_key) == keys.end());
        keys.push_back(item.cache_key);
    }
}

TEST_CASE("ActiveText mandatory admission collects explicit Materials and preserves predecessor "
          "leases on failure",
          "[assets][structured-prefetch][mandatory-assets][active-text]")
{
    auto document = read_comprehensive_project();
    auto* font = test_support::json_object_by_id(document["resources"]["assets"], "font-main");
    REQUIRE(font);
    auto late_font = *font;
    late_font["id"] = "late-font";
    late_font["path"] = "assets/fonts/late-font.ttf";
    late_font["aliases"] = jsoncons::json::array();
    document["resources"]["assets"].push_back(std::move(late_font));
    document["typography"]["fontFamilies"]["late-font"] = jsoncons::json::object(
        {{"regular", jsoncons::json::object({{"kind", "asset"}, {"id", "late-font"}})},
         {"syntheticStyles", true}});
    auto package = package_from_document(std::move(document), "active-text-admission.json", true);
    PlannerFixture fixture;
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    const assets::MandatoryAssetDependencyCollector collector(index);
    core::RuntimePresentationSnapshot source;
    source.revision = core::PresentationSnapshotRevision::from_number(1);
    source.text_and_choice.active_text_body = "Previously committed text";
    core::RuntimePresentationSnapshot target = source;
    target.revision = core::PresentationSnapshotRevision::from_number(2);
    target.text_and_choice.active_text_body = "[font=late-font][fx=text-material]Next[/fx][/font]";
    const auto collected = collector.collect({.current_presentation = &target});
    REQUIRE(collected.diagnostics.empty());
    REQUIRE(find_request<assets::MaterialAssetRequest>(
        collected.requests, [](const auto& request) { return request.id == "text-material"; }));
    REQUIRE(find_request<assets::ShaderProgramAssetRequest>(
        collected.requests,
        [](const auto& request) { return request.resolution.key.material_id == "text-material"; }));
    REQUIRE(find_request<assets::FontAssetRequest>(collected.requests, [](const auto& request) {
        return request.alias == "late-font" && !request.source_path;
    }));

    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
    REQUIRE(gate.begin_on_owner(source).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto committed = gate.take_ready_transaction_on_owner();
    REQUIRE(committed);
    REQUIRE(committed->commit_on_owner(false));
    const assets::FontAssetRequest system{.alias = "sys", .source_path = std::nullopt};
    const assets::MaterialAssetRequest material{.id = "text-material"};
    REQUIRE(fixture.manager.leased_font_on_owner(system));
    CHECK_FALSE(fixture.manager.leased_material_on_owner(material));

    SECTION("late Material failure") { fixture.recorder.reject_material = true; }
    SECTION("late regular face failure") { fixture.fonts.rejected_alias = "late-font"; }
    auto begun = gate.begin_on_owner(target);
    fixture.run_until_idle();
    if (begun.disposition != assets::MandatoryAssetGateDisposition::Failed)
        begun = gate.poll_on_owner();
    REQUIRE(begun.disposition == assets::MandatoryAssetGateDisposition::Failed);
    gate.rollback_candidate_on_owner();
    CHECK(fixture.manager.leased_font_on_owner(system));
    CHECK_FALSE(fixture.manager.leased_material_on_owner(material));
    CHECK_FALSE(gate.take_ready_transaction_on_owner());
}

TEST_CASE("ActiveText mandatory admission rejects unknown or wrong-role inline resources",
          "[assets][structured-prefetch][mandatory-assets][active-text]")
{
    auto package = collector_package();
    const auto index = assets::StructuredAssetDependencyIndex::build(package, "glsl-330", {41});
    const assets::MandatoryAssetDependencyCollector collector(index);
    core::RuntimePresentationSnapshot snapshot;
    snapshot.text_and_choice.active_text_body = "[fx=sprite-material]Wrong role[/fx]";
    CHECK(has_code(collector.collect({.current_presentation = &snapshot}).diagnostics,
                   "assets.active_text_material_invalid"));
    snapshot.text_and_choice.active_text_body = "[fx=missing-material]Missing[/fx]";
    CHECK(has_code(collector.collect({.current_presentation = &snapshot}).diagnostics,
                   "assets.prefetch_missing_material"));
    snapshot.text_and_choice.active_text_body = "[font=missing-font]Missing[/font]";
    CHECK(has_code(collector.collect({.current_presentation = &snapshot}).diagnostics,
                   "assets.active_text_font_unknown"));
}

TEST_CASE("mandatory Stage Text retains span Materials in candidate and predecessor",
          "[assets][structured-prefetch][mandatory-assets][stage-text]")
{
    auto package =
        package_from_document(read_comprehensive_project(), "stage-text-admission.json", true);
    const auto index = assets::StructuredAssetDependencyIndex::build(package, "glsl-330", {42});
    const assets::MandatoryAssetDependencyCollector collector(index);
    core::SpatialDefinitions definitions;
    const auto stage_id = id<core::StageId>("stage");
    core::StageNode camera{.id = id<core::StageNodeId>("camera")};
    camera.attachments.emplace_back(core::Camera{core::Canvas2D{}});
    core::StageNode label{.id = id<core::StageNodeId>("label")};
    label.attachments.emplace_back(
        core::StageText{.content = {core::InlineText{"[fx=text-material]Hidden[/fx]"},
                                    core::TextMarkup::ActiveText},
                        .reveal = 0.0});
    definitions.stages.emplace(stage_id,
                               core::Stage{stage_id,
                                           core::StageSpace::Canvas2D,
                                           {camera, label},
                                           {{{{}, {camera.id}}, core::ViewportOutput{}}}});
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         id<core::StageMountSlotId>("stage")},
        stage_id};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto predecessor = occurrences.snapshot();
    core::RuntimePresentationSnapshot snapshot;
    snapshot.stages = std::make_shared<const core::StageSnapshot>(predecessor);
    const auto collected = collector.collect({.current_presentation = &snapshot});
    REQUIRE(collected.diagnostics.empty());
    const auto has_material = [](const auto& closure) {
        return find_request<assets::MaterialAssetRequest>(
            closure.requests, [](const auto& request) { return request.id == "text-material"; });
    };
    REQUIRE(has_material(collected));
    REQUIRE(find_request<assets::ShaderProgramAssetRequest>(
        collected.requests,
        [](const auto& request) { return request.resolution.key.material_id == "text-material"; }));
    auto plain = predecessor;
    for (auto& stage : plain.stages)
        for (auto& node : stage.nodes)
            for (auto& attachment : node.attachments)
                if (auto* text = std::get_if<core::StageText>(&attachment))
                    text->content.markup = core::TextMarkup::Plain;
    CHECK_FALSE(has_material(collector.collect_spatial_residency(&plain, nullptr)));
    const auto residency = collector.collect_spatial_residency(&plain, &predecessor);
    REQUIRE(residency.diagnostics.empty());
    CHECK(has_material(residency));
}

TEST_CASE("mandatory Stage Sprite tracks prepare Animation overrides before activation",
          "[assets][structured-prefetch][animation]")
{
    const auto package = animation_collector_package();
    const auto index = assets::StructuredAssetDependencyIndex::build(package, "glsl-330", {42});
    core::RuntimePresentationSnapshot snapshot;
    core::SpatialDefinitions definitions;
    const auto stage_id = id<core::StageId>("stage");
    core::StageNode camera{.id = id<core::StageNodeId>("camera")};
    camera.attachments.emplace_back(core::Camera{core::Canvas2D{}});
    core::StageNode sprite{.id = id<core::StageNodeId>("body")};
    sprite.attachments.emplace_back(core::Visual{
        .source = core::compiled::ImageVisual{id<core::AssetId>("image-main")},
        .material = std::nullopt,
        .color = std::nullopt,
        .tracks = {
            {"blink",
             core::LayoutClockDomain::Gameplay,
             {{100,
               {0, 0, 1, 1},
               true,
               true,
               false,
               core::compiled::AnimationVisual{id<core::AnimationId>("rain-loop"), std::nullopt},
               std::nullopt}}}}});
    definitions.stages.emplace(stage_id,
                               core::Stage{stage_id,
                                           core::StageSpace::Canvas2D,
                                           {camera, sprite},
                                           {{{{}, {camera.id}}, core::ViewportOutput{}}}});
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         id<core::StageMountSlotId>("stage")},
        stage_id};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    assets::MandatoryAssetDependencyContext context;
    context.current_presentation = &snapshot;
    const auto collected = assets::MandatoryAssetDependencyCollector(index).collect(context);
    CHECK(collected.diagnostics.empty());
    CHECK(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/animation-frame-a.png";
    }));
    CHECK(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/animation-frame-b.png";
    }));
}

TEST_CASE("mandatory collector retains every frame of a selected raster Animation motion",
          "[assets][structured-prefetch][animation]")
{
    PlannerFixture fixture;
    MaterialDefinition material;
    material.role = ShaderRole::Engine2D;
    fixture.materials.definition = &material;
    auto package = animation_collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    CHECK_FALSE(has_code(index.diagnostics(), "assets.prefetch_missing_animation"));

    core::RuntimePresentationSnapshot snapshot;
    const auto room = id<core::RoomId>("hall");
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    snapshot.current_room = room;
    const core::compiled::AnimationVisual rain{id<core::AnimationId>("rain-loop"), std::nullopt};
    auto visual = rain;
    const auto mount = [&] {
        mount_asset_stage(snapshot, {sprite_node(id<core::StageNodeId>("rain"), rain,
                                                 id<core::MaterialId>("sprite-material")),
                                     sprite_node(id<core::StageNodeId>("key"), visual,
                                                 id<core::MaterialId>("sprite-material"), true)});
    };
    snapshot.hotspots.push_back(
        {core::compiled::InteractableHotspotRef{id<core::InteractableInstanceId>("key"),
                                                id<core::HotspotId>("alpha")},
         "Key", true, true,
         core::compiled::InteractableInteractionSubject{id<core::InteractableInstanceId>("key")},
         core::AlphaHotspotShape{}, 0, core::compiled::NoHotspotHighlight{}, std::nullopt, 64, 32});
    mount();
    assets::MandatoryAssetDependencyContext context;
    context.current_presentation = &snapshot;

    const auto collected = assets::MandatoryAssetDependencyCollector(index).collect(context);

    REQUIRE(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/animation-frame-a.png" &&
               request.retain_alpha_coverage;
    }));
    REQUIRE(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/animation-frame-b.png" &&
               request.retain_alpha_coverage;
    }));

    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
    REQUIRE(gate.begin_on_owner(snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    AssetWorldPresentationResourceResolver resources(fixture.manager);
    resources.bind_project(package.project());
    StagePresentationBackend world(resources);
    REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
    REQUIRE(world.frame()->sprites.size() == 2);
    const auto& draw = world.frame()->sprites.rbegin()->second.resource;
    REQUIRE(draw.animation_frames.size() == 2);
    CHECK(draw.material_lease.has_value());
    REQUIRE(draw.animation_frames[0].texture_lease.has_value());
    REQUIRE(draw.animation_frames[1].texture_lease.has_value());
    CHECK((*draw.animation_frames[0].texture_lease)->alpha_coverage.has_value());
    CHECK((*draw.animation_frames[1].texture_lease)->alpha_coverage.has_value());
    const auto handle = [&](bool key) {
        const auto& sprites = world.frame()->sprites;
        const auto& sprite = key ? sprites.rbegin()->second : sprites.begin()->second;
        REQUIRE(sprite.displayed_lease);
        return sprite.displayed_lease->asset().handle;
    };
    core::RuntimeClockUpdate clock;
    world.realize(clock);
    CHECK(handle(false) == 1);
    clock.gameplay_time = std::chrono::milliseconds{75};
    world.realize(clock);
    CHECK(handle(false) == 2);
    visual.playback = core::MotionPlaybackPolicy{
        core::MotionRepeat::Once, 2.0, core::LayoutClockDomain::UnscaledPresentation, "quarter"};
    snapshot.revision = core::PresentationSnapshotRevision::from_number(2);
    mount();
    REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
    world.realize(clock);
    CHECK(handle(true) == 1);
    clock.unscaled_presentation_time += std::chrono::milliseconds{13};
    world.realize(clock);
    CHECK(handle(true) == 2);
    clock.unscaled_presentation_time += std::chrono::milliseconds{200};
    world.realize(clock);
    snapshot.revision = core::PresentationSnapshotRevision::from_number(3);
    REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
    world.realize(clock);
    CHECK(handle(true) == 2);
    world.reset();
    REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
    world.realize(clock);
    CHECK(handle(true) == 1);
    visual.playback = core::MotionPlaybackPolicy{
        core::MotionRepeat::Loop, 1.0, core::LayoutClockDomain::UnscaledPresentation, std::nullopt,
        core::MotionLoopRange{"quarter", "end"}};
    snapshot.revision = core::PresentationSnapshotRevision::from_number(4);
    mount();
    REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
    world.realize(clock);
    clock.unscaled_presentation_time += std::chrono::milliseconds{150};
    world.realize(clock);
    CHECK(handle(true) == 1);
    clock.unscaled_presentation_time += std::chrono::milliseconds{25};
    world.realize(clock);
    CHECK(handle(true) == 2);
    clock.unscaled_presentation_time += std::chrono::milliseconds{100};
    world.realize(clock);
    CHECK(handle(true) == 1);
    visual.playback->loop_range = core::MotionLoopRange{"end", "quarter"};
    snapshot.revision = core::PresentationSnapshotRevision::from_number(5);
    mount();
    REQUIRE_FALSE(world.reconcile(snapshot, {640.0f, 360.0f}));
    CHECK(world.revision()->number() == 4);
    gate.clear_package_on_owner();
}

TEST_CASE("Play waits only for the demanded localized video and cancels stale waits",
          "[assets][mandatory-assets][video]")
{
    PlannerFixture fixture;
    MaterialDefinition material;
    material.role = ShaderRole::Engine2D;
    fixture.materials.definition = &material;
    auto package = video_animation_collector_package(true);
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       fixture.manager.source_generation_on_owner()));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto initial = gate.take_ready_transaction_on_owner();
    REQUIRE(initial);
    REQUIRE(initial->commit_on_owner(false));
    REQUIRE(gate.deferred_videos_on_owner().empty());

    snapshot.revision = core::PresentationSnapshotRevision::from_number(2);
    mount_asset_stage(snapshot, {sprite_node(id<core::StageNodeId>("video"),
                                             core::compiled::AnimationVisual{
                                                 id<core::AnimationId>("video-loop"), std::nullopt},
                                             id<core::MaterialId>("sprite-material"))});
    const auto asset = id<core::AssetId>("video-en");
    REQUIRE(gate.begin_on_owner(snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    REQUIRE(gate.deferred_videos_on_owner() == std::vector{asset});
    const auto wait = gate.deferred_video_wait_generation_on_owner();
    fixture.run_until_idle();
    CHECK(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Pending);
    CHECK_FALSE(gate.take_ready_transaction_on_owner());
    gate.cancel_on_owner();
    CHECK_FALSE(gate.active_on_owner());
    REQUIRE(gate.begin_on_owner(snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    CHECK(gate.deferred_video_wait_generation_on_owner() != wait);
    auto ready = video_animation_collector_package();
    REQUIRE(package.install_prepared_video(*ready.prepared_media().find_video(asset)));
    REQUIRE(gate.notify_prepared_video_installed_on_owner(asset));
    CHECK(gate.deferred_videos_on_owner().empty());
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto resumed = gate.take_ready_transaction_on_owner();
    REQUIRE(resumed);
    REQUIRE(resumed->commit_on_owner(false));
    CHECK_FALSE(gate.take_ready_transaction_on_owner());
    gate.clear_package_on_owner();
}

TEST_CASE("preparing a deferred video keeps every movie admitted with the same restore (#891)",
          "[assets][mandatory-assets][video][cinematic]")
{
    PlannerFixture fixture;
    MaterialDefinition material;
    material.role = ShaderRole::Engine2D;
    fixture.materials.definition = &material;
    auto package = video_animation_collector_package(true);
    assets::MandatoryAssetGate gate(fixture.manager);
    // In Spanish "video-source" stays on its own prepared picture instead of the English variant.
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       fixture.manager.source_generation_on_owner(), "es"));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto initial = gate.take_ready_transaction_on_owner();
    REQUIRE(initial);
    REQUIRE(initial->commit_on_owner(false));

    const auto committed = snapshot.revision;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(2);
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    const auto prepared = id<core::AssetId>("video-source");
    const auto deferred = id<core::AssetId>("video-en");
    const auto movie = [&](std::uint64_t number, const core::AssetId& video) {
        return core::PresentationOperation{core::PlayVideoOperation{
            .common = {.id = core::PresentationOperationId::from_number(number),
                       .duration = std::chrono::milliseconds{150},
                       .skippable = true,
                       .revisions = {committed, snapshot.revision}},
            .owner = core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
            .video = video}};
    };
    REQUIRE(gate.include_presentation_operation_on_owner(movie(7, prepared)));
    REQUIRE(gate.include_presentation_operation_on_owner(movie(8, deferred)));
    REQUIRE(gate.deferred_videos_on_owner() == std::vector{deferred});
    fixture.run_until_idle();
    CHECK(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Pending);

    auto ready = video_animation_collector_package();
    const auto* real = ready.prepared_media().find_video(deferred);
    REQUIRE(real);
    REQUIRE(package.install_prepared_video(*real));
    REQUIRE(gate.notify_prepared_video_installed_on_owner(deferred));
    CHECK(gate.deferred_videos_on_owner().empty());
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto resumed = gate.take_ready_transaction_on_owner();
    REQUIRE(resumed);
    REQUIRE(resumed->commit_on_owner(false));
    for (const auto& video : {prepared, deferred}) {
        INFO(video.text());
        const auto motion =
            core::resolve_prepared_video_motion(*package.prepared_media().find_video(video));
        REQUIRE(motion);
        CHECK(fixture.manager.leased_texture_on_owner(
            assets::prepared_video_texture_request(*motion, 0)));
    }
    gate.clear_package_on_owner();
}

TEST_CASE("placeholder video satisfies deferred gate with fallback texture and clears on real "
          "media install",
          "[assets][structured-prefetch][video][placeholder]")
{
    PlannerFixture fixture;
    MaterialDefinition material;
    material.role = ShaderRole::Engine2D;
    fixture.materials.definition = &material;
    auto package = video_animation_collector_package(true);
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       fixture.manager.source_generation_on_owner()));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    mount_asset_stage(snapshot, {sprite_node(id<core::StageNodeId>("video"),
                                             core::compiled::AnimationVisual{
                                                 id<core::AnimationId>("video-loop"), std::nullopt},
                                             id<core::MaterialId>("sprite-material"))});
    const auto asset = id<core::AssetId>("video-en");
    REQUIRE(gate.begin_on_owner(snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    REQUIRE(gate.deferred_videos_on_owner() == std::vector{asset});

    auto ready = video_animation_collector_package();
    const auto* real_video = ready.prepared_media().find_video(asset);
    REQUIRE(real_video != nullptr);
    const auto real_duration = core::prepared_video_duration_ms(*real_video);
    REQUIRE(real_duration.has_value());

    REQUIRE(package.install_placeholder_video({.asset = asset,
                                               .width = real_video->browser_video.width,
                                               .height = real_video->browser_video.height,
                                               .duration_ms = *real_duration,
                                               .samples = real_video->samples}));
    auto notified = gate.notify_placeholder_video_installed_on_owner(asset);
    INFO((notified ? std::string{} : notified.error().code + ": " + notified.error().message));
    REQUIRE(notified);
    CHECK(gate.deferred_videos_on_owner().empty());
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto tx = gate.take_ready_transaction_on_owner();
    REQUIRE(tx);
    REQUIRE(tx->commit_on_owner(false));

    // Upgrading to real media clears placeholder simulation cleanly.
    REQUIRE(package.install_prepared_video(*real_video));
    CHECK(package.find_placeholder_video(asset) == nullptr);
    REQUIRE(gate.notify_prepared_video_installed_on_owner(asset));
    CHECK(gate.deferred_videos_on_owner().empty());
    gate.clear_package_on_owner();
}

TEST_CASE("an audible Stage video demands the soundtrack of the active language",
          "[assets][structured-prefetch][video][stage-video-audio]")
{
    auto package = video_animation_collector_package();
    const assets::AssetSourceGeneration generation{41};
    const auto collect = [&](std::optional<core::VideoAudio> audio, const char* locale) {
        core::RuntimePresentationSnapshot snapshot;
        snapshot.current_room = id<core::RoomId>("hall");
        core::StageNode node{.id = id<core::StageNodeId>("tv")};
        core::Visual visual;
        visual.source = core::compiled::VideoVisual{.video = id<core::AssetId>("video-source")};
        visual.video_audio = audio;
        node.attachments.emplace_back(std::move(visual));
        mount_asset_stage(snapshot, {std::move(node)});
        assets::MandatoryAssetDependencyContext context;
        context.current_presentation = &snapshot;
        const auto index =
            assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation, locale);
        return assets::MandatoryAssetDependencyCollector(index).collect(context);
    };
    const auto soundtrack = [&](const auto& collected, char hash) {
        return find_request<assets::AudioAssetRequest>(
                   collected.requests,
                   [&](const auto& audio) {
                       return audio.path == "project:/assets/.prepared-media/" +
                                                std::string(64, hash) + "/audio.flac";
                   })
            .has_value();
    };
    auto& videos = const_cast<core::PreparedMediaCatalog&>(package.prepared_media()).videos;
    const auto missing = collect(core::VideoAudio{}, "en");
    CHECK(has_code(missing.diagnostics, "assets.prefetch_missing_video_soundtrack"));
    videos[0].cinematic_audio = {std::string(64, 'c'),
                                 "assets/.prepared-media/" + std::string(64, 'c') + "/audio.flac",
                                 200};
    videos[1].cinematic_audio = {std::string(64, 'd'),
                                 "assets/.prepared-media/" + std::string(64, 'd') + "/audio.flac",
                                 150};
    const auto english = collect(core::VideoAudio{}, "en");
    CHECK(soundtrack(english, 'd'));
    CHECK_FALSE(soundtrack(english, 'c'));
    CHECK(soundtrack(collect(core::VideoAudio{}, "es"), 'c'));
    CHECK_FALSE(soundtrack(collect(std::nullopt, "en"), 'd'));
    videos[1].cinematic_audio.reset();
    videos[1].no_source_audio = true;
    CHECK_FALSE(has_code(collect(core::VideoAudio{}, "en").diagnostics,
                         "assets.prefetch_missing_video_soundtrack"));
}

TEST_CASE("opaque video Animation uses prepared frames through mandatory world realization",
          "[assets][structured-prefetch][animation][video]")
{
    PlannerFixture fixture;
    MaterialDefinition material;
    material.role = ShaderRole::Engine2D;
    fixture.materials.definition = &material;
    auto package = video_animation_collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    CHECK_FALSE(has_code(index.diagnostics(), "assets.prefetch_missing_prepared_video_motion"));

    core::RuntimePresentationSnapshot snapshot;
    const auto room = id<core::RoomId>("hall");
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    snapshot.current_room = room;
    core::compiled::AnimationVisual video_visual{id<core::AnimationId>("video-loop"), std::nullopt};
    core::StageOccurrences occurrences;
    const auto mount = [&](bool visible = true) {
        auto sprite = sprite_node(id<core::StageNodeId>("video"), video_visual,
                                  id<core::MaterialId>("sprite-material"));
        sprite.visible = visible;
        mount_asset_stage(snapshot, {std::move(sprite)}, &occurrences);
    };
    mount();
    assets::MandatoryAssetDependencyContext context;
    context.current_presentation = &snapshot;
    const auto collected = assets::MandatoryAssetDependencyCollector(index).collect(context);
    const auto fallback_index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation, "es");
    const auto fallback =
        assets::MandatoryAssetDependencyCollector(fallback_index).collect(context);
    REQUIRE(find_request<assets::TextureAssetRequest>(fallback.requests, [](const auto& request) {
        return request.path ==
                   "project:/assets/.prepared-media/" + std::string(64, 'b') + "/opaque.webm" &&
               request.video_sample && request.video_sample->time_ms == 40.0;
    }));
    constexpr std::string_view frame_a =
        "project:/assets/.prepared-media/"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/opaque.webm";
    REQUIRE(find_request<assets::TextureAssetRequest>(
        collected.requests, [frame_a](const auto& request) {
            return request.path == frame_a && request.video_sample &&
                   request.video_sample->time_ms == 25.0;
        }));
    CHECK_FALSE(find_request<assets::TextureAssetRequest>(
        collected.requests, [frame_a](const auto& request) {
            return request.path == frame_a && request.video_sample &&
                   request.video_sample->time_ms == 100.0;
        }));

    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
    REQUIRE(gate.begin_on_owner(snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    AssetWorldPresentationResourceResolver resources(fixture.manager);
    resources.bind_package(package);
    StagePresentationBackend world(resources);
    StageTransitionBackend transitions(world);
    REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
    REQUIRE(world.frame()->sprites.size() == 1);
    const auto& draw = world.frame()->sprites.begin()->second.resource;
    REQUIRE(draw.animation_frames.size() == 2);
    REQUIRE(draw.animation_frames[0].texture_lease.has_value());
    CHECK_FALSE(draw.animation_frames[1].texture_lease.has_value());
    CHECK((*draw.animation_frames[0].texture_lease)->path == frame_a);

    core::RuntimeClockUpdate clock;
    world.realize(clock);
    REQUIRE(world.frame()->outputs.front().batch.commands().size() == 1);
    CHECK(world.frame()->outputs.front().batch.commands().front().texture.handle ==
          draw.animation_frames[0].texture.handle);
    REQUIRE(world.frame()->sprites.begin()->second.resource.video_stream);
    const auto video_decode_count = [&] {
        return std::ranges::count_if(fixture.textures.requests, [frame_a](const auto& request) {
            return request.path == frame_a && request.video_sample.has_value();
        });
    };
    CHECK(video_decode_count() == 1);

    SECTION("time-directed decoding skips eager loading and loops on NovelTea time")
    {
        clock.gameplay_time = std::chrono::milliseconds{75};
        world.realize(clock);
        CHECK(world.frame()->sprites.begin()->second.resource.video_stream->state() ==
              assets::AssetRequestState::Pending);
        // A loop returning to the current image must not starve an unfinished browser seek.
        clock.gameplay_time = std::chrono::milliseconds{175};
        world.realize(clock);
        fixture.run_until_idle();
        clock.gameplay_time = std::chrono::milliseconds{250};
        world.realize(clock);
        fixture.run_until_idle();
        world.realize(clock);
        REQUIRE(world.frame()->sprites.begin()->second.displayed_lease.has_value());
        CHECK((*world.frame()->sprites.begin()->second.displayed_lease)->path == frame_a);
        CHECK(std::ranges::any_of(fixture.textures.requests, [](const auto& request) {
            return request.video_sample && request.video_sample->time_ms == 100.0;
        }));
        clock.gameplay_time = std::chrono::milliseconds{175};
        world.realize(clock);
        fixture.run_until_idle();
        world.realize(clock);
        CHECK((*world.frame()->sprites.begin()->second.displayed_lease)->path == frame_a);
    }
    SECTION("video uses marker-bounded loops and prepared frame addressing")
    {
        snapshot.revision = core::PresentationSnapshotRevision::from_number(2);
        video_visual.playback =
            core::MotionPlaybackPolicy{.repeat = core::MotionRepeat::Loop,
                                       .rate = 1.0,
                                       .clock = core::LayoutClockDomain::Gameplay,
                                       .initial_marker = "shared",
                                       .loop_range = core::MotionLoopRange{"middle", "end"}};
        mount();
        const auto localized =
            assets::MandatoryAssetDependencyCollector(fallback_index).collect(context);
        REQUIRE(
            find_request<assets::TextureAssetRequest>(localized.requests, [](const auto& request) {
                return request.video_sample && request.video_sample->time_ms == 140.0;
            }));
        REQUIRE(gate.begin_on_owner(snapshot).disposition ==
                assets::MandatoryAssetGateDisposition::Pending);
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto marker_transaction = gate.take_ready_transaction_on_owner();
        REQUIRE(marker_transaction);
        REQUIRE(marker_transaction->commit_on_owner(false));
        REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
        const auto occurrence = world.frame()->sprites.begin()->first;
        REQUIRE(world.motion_position(occurrence, clock));
        CHECK(world.motion_position(occurrence, clock).value().time_ms == 50);
        CHECK(world.motion_position(occurrence, clock).value().frame_count == 2);
        clock.gameplay_time = std::chrono::milliseconds{120};
        world.realize(clock);
        clock.gameplay_time = std::chrono::milliseconds{140};
        world.realize(clock);
        CHECK(world.motion_position(occurrence, clock).value().time_ms == 70);
        REQUIRE(transitions.control_motion(occurrence, StageMotionSeekFrame{0}, clock));
        CHECK(world.motion_position(occurrence, clock).value().time_ms == 0);
        REQUIRE(transitions.control_motion(occurrence, StageMotionSeekTime{100}, clock));
        CHECK(world.motion_position(occurrence, clock).value().frame_index == 1);
        CHECK(world.motion_position(occurrence, clock).value().time_ms == 100);
    }
    SECTION("hidden occurrences suspend decode and catch up without restarting their epoch")
    {
        snapshot.revision = core::PresentationSnapshotRevision::from_number(2);
        mount(false);
        REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
        world.retain_only({});
        clock.gameplay_time = std::chrono::milliseconds{75};
        world.realize(clock);
        fixture.run_until_idle();
        CHECK(video_decode_count() == 1);
        snapshot.revision = core::PresentationSnapshotRevision::from_number(3);
        mount();
        REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
        world.retain_only({});
        clock.gameplay_time = std::chrono::milliseconds{125};
        world.realize(clock);
        REQUIRE(world.frame()->sprites.size() == 1);
        CHECK(world.motion_position(world.frame()->sprites.begin()->first, clock).value().time_ms ==
              125);
        fixture.run_until_idle();
        world.realize(clock);
        CHECK((*world.frame()->sprites.begin()->second.displayed_lease)->path == frame_a);
    }
    SECTION("hiding cancels an in-flight decode even when a tooling observer retains the stream")
    {
        const auto stream = world.frame()->sprites.begin()->second.resource.video_stream;
        clock.gameplay_time = std::chrono::milliseconds{75};
        world.realize(clock);
        REQUIRE(stream->state() == assets::AssetRequestState::Pending);
        snapshot.revision = core::PresentationSnapshotRevision::from_number(2);
        mount(false);
        REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
        world.retain_only({});
        CHECK(stream->state() == assets::AssetRequestState::Ready);
        fixture.run_until_idle();
        CHECK(world.take_diagnostics().empty());
    }
    SECTION("reset reconstructs a fresh video stream and phase")
    {
        world.reset();
        REQUIRE(world.reconcile(snapshot, {640.0f, 360.0f}));
        clock.gameplay_time = std::chrono::milliseconds{175};
        world.realize(clock);
        CHECK((*world.frame()->sprites.begin()->second.displayed_lease)->path == frame_a);
        CHECK(video_decode_count() == 1);
    }
    SECTION("frame failure is terminal and diagnosed once without repeated decode requests")
    {
        fixture.textures.rejected_video_time_ms = 100.0;
        clock.gameplay_time = std::chrono::milliseconds{75};
        world.realize(clock);
        fixture.run_until_idle();
        world.realize(clock);
        CHECK(world.frame()->sprites.begin()->second.resource.video_stream->state() ==
              assets::AssetRequestState::Failed);
        CHECK_FALSE(world.take_diagnostics().empty());
        world.realize(clock);
        CHECK(world.take_diagnostics().empty());
        CHECK(video_decode_count() == 2);
        CHECK((*world.frame()->sprites.begin()->second.displayed_lease)->path == frame_a);
    }
    gate.clear_package_on_owner();
}

TEST_CASE("finite video motion prepares only its initial sample before causal startup",
          "[assets][mandatory-assets][animation][video][presentation-operation]")
{
    PlannerFixture fixture;
    MaterialDefinition material;
    material.role = ShaderRole::Engine2D;
    fixture.materials.definition = &material;
    auto package = video_animation_collector_package();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       fixture.manager.source_generation_on_owner()));

    core::RuntimePresentationSnapshot desired;
    desired.revision = core::PresentationSnapshotRevision::from_number(1);
    const core::InteractableMotionOperationTarget motion_target{
        id<core::InteractableInstanceId>("key"),
        {id<core::RoomId>("hall"), id<core::RoomPlacementId>("placement")}};
    mount_asset_stage(
        desired, {sprite_node(core::stage_motion_address(motion_target).terminal.front(),
                              core::compiled::AnimationVisual{id<core::AnimationId>("video-loop"),
                                                              id<core::AnimationMotionId>("idle"),
                                                              std::nullopt},
                              id<core::MaterialId>("sprite-material"))});
    REQUIRE(gate.begin_on_owner(desired).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto initial = gate.take_ready_transaction_on_owner();
    REQUIRE(initial);
    REQUIRE(initial->commit_on_owner(false));
    const auto* selected = package.prepared_media().find_video(id<core::AssetId>("video-en"));
    REQUIRE(selected);
    const auto resolved_video = core::resolve_prepared_video_motion(
        *selected, core::compiled::VideoAnimationSourceRange{0, 150});
    REQUIRE(resolved_video);
    const auto final_request = assets::prepared_video_texture_request(*resolved_video, 1);
    CHECK(fixture.manager.leased_texture_on_owner(final_request) == nullptr);

    desired.revision = core::PresentationSnapshotRevision::from_number(2);
    REQUIRE(gate.begin_on_owner(desired).disposition ==
            assets::MandatoryAssetGateDisposition::Ready);
    const core::MotionPlaybackPolicy playback{.repeat = core::MotionRepeat::Once,
                                              .rate = 1.0,
                                              .clock = core::LayoutClockDomain::Gameplay};
    const core::PresentationOperation operation{core::PlayMotionOperation{
        {.id = core::PresentationOperationId::from_number(42),
         .duration = std::chrono::milliseconds{150},
         .skippable = true,
         .clock = core::LayoutClockDomain::Gameplay,
         .revisions = {core::PresentationSnapshotRevision::from_number(1), desired.revision}},
        motion_target,
        id<core::AnimationMotionId>("idle"),
        playback,
        std::nullopt}};
    SECTION("startup does not request or pin later samples")
    {
        REQUIRE(gate.include_presentation_operation_on_owner(operation));
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto ready = gate.take_ready_transaction_on_owner();
        REQUIRE(ready);
        CHECK(fixture.manager.leased_texture_on_owner(final_request) == nullptr);
        REQUIRE(ready->commit_on_owner(false));
        CHECK(fixture.manager.leased_texture_on_owner(final_request) == nullptr);
    }
    SECTION("a missing later sample does not fail startup")
    {
        fixture.textures.rejected_video_time_ms = 100.0;
        REQUIRE(gate.include_presentation_operation_on_owner(operation));
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto ready = gate.take_ready_transaction_on_owner();
        REQUIRE(ready);
        REQUIRE(ready->commit_on_owner(false));
        CHECK(fixture.manager.leased_texture_on_owner(final_request) == nullptr);
    }
    SECTION("the operation marker selects its own mandatory initial sample")
    {
        auto marked_operation = operation;
        marked_operation.get<core::PlayMotionOperation>().playback.initial_marker = "middle";
        REQUIRE(gate.include_presentation_operation_on_owner(marked_operation));
        CHECK(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Pending);
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto ready = gate.take_ready_transaction_on_owner();
        REQUIRE(ready);
        REQUIRE(fixture.manager.leased_texture_on_owner(final_request));
        REQUIRE(fixture.manager.leased_material_on_owner({.id = "sprite-material"}));
        REQUIRE(ready->commit_on_owner(false));
    }
    SECTION("an unavailable operation initial sample still fails startup atomically")
    {
        auto marked_operation = operation;
        marked_operation.get<core::PlayMotionOperation>().playback.initial_marker = "middle";
        fixture.textures.rejected_video_time_ms = 100.0;
        REQUIRE(gate.include_presentation_operation_on_owner(marked_operation));
        fixture.run_until_idle();
        CHECK(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Failed);
        CHECK_FALSE(gate.take_ready_transaction_on_owner());
        CHECK(fixture.manager.leased_texture_on_owner(final_request) == nullptr);
        CHECK(fixture.manager.leased_material_on_owner({.id = "sprite-material"}));
    }
    gate.clear_package_on_owner();
}

TEST_CASE("native finite video play and transition realize prepared endpoints",
          "[assets][presentation-operation][animation][video]")
{
    PlannerFixture fixture;
    MaterialDefinition material;
    material.role = ShaderRole::Engine2D;
    fixture.materials.definition = &material;
    auto package = video_animation_collector_package();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       fixture.manager.source_generation_on_owner()));

    core::RuntimePresentationSnapshot source;
    source.revision = core::PresentationSnapshotRevision::from_number(1);
    const core::MotionPlaybackPolicy desired_policy{.repeat = core::MotionRepeat::Loop,
                                                    .rate = 1.0,
                                                    .clock = core::LayoutClockDomain::Gameplay};
    const core::InteractableMotionOperationTarget motion_target{
        id<core::InteractableInstanceId>("key"),
        {id<core::RoomId>("hall"), id<core::RoomPlacementId>("placement")}};
    mount_asset_stage(
        source, {sprite_node(core::stage_motion_address(motion_target).terminal.front(),
                             core::compiled::AnimationVisual{id<core::AnimationId>("video-loop"),
                                                             id<core::AnimationMotionId>("idle"),
                                                             desired_policy},
                             id<core::MaterialId>("sprite-material"))});
    REQUIRE(gate.begin_on_owner(source).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto initial = gate.take_ready_transaction_on_owner();
    REQUIRE(initial);
    REQUIRE(initial->commit_on_owner(false));

    auto target = source;
    target.revision = core::PresentationSnapshotRevision::from_number(2);
    REQUIRE(gate.begin_on_owner(target).disposition ==
            assets::MandatoryAssetGateDisposition::Ready);
    const core::MotionPlaybackPolicy finite_policy{.repeat = core::MotionRepeat::Once,
                                                   .rate = 1.0,
                                                   .clock = core::LayoutClockDomain::Gameplay};
    core::FinitePresentationOperationCommon common{
        .id = core::PresentationOperationId::from_number(100),
        .duration = std::chrono::milliseconds{150},
        .skippable = true,
        .clock = core::LayoutClockDomain::Gameplay,
        .revisions = {source.revision, target.revision}};
    const auto motion = id<core::AnimationMotionId>("idle");

    bool transition_motion = false;
    bool terminal_failure = false;
    SECTION("deferred motion resolves its 150 ms endpoint before starting the clock")
    {
        common.duration = core::deferred_video_duration;
    }
    SECTION("temporary play-motion returns to desired video") { transition_motion = false; }
    SECTION("transition-motion binds the committed video revision") { transition_motion = true; }
    SECTION("a terminal sample failure fails the running operation") { terminal_failure = true; }
    {
        const core::PresentationOperation operation =
            transition_motion
                ? core::PresentationOperation{core::TransitionMotionOperation{
                      common, motion_target, motion, motion, finite_policy, std::nullopt}}
                : core::PresentationOperation{core::PlayMotionOperation{
                      common, motion_target, motion, finite_policy, std::nullopt}};
        REQUIRE(gate.include_presentation_operation_on_owner(operation));
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto ready = gate.take_ready_transaction_on_owner();
        REQUIRE(ready);
        REQUIRE(ready->commit_on_owner(false));

        AssetWorldPresentationResourceResolver resources(fixture.manager);
        resources.bind_package(package);
        StagePresentationBackend world(resources);
        REQUIRE(world.reconcile(source, {640.0f, 360.0f}));
        REQUIRE(world.reconcile(target, {640.0f, 360.0f}));
        StageTransitionBackend transitions(world);
        const core::CoordinatedOperationDelivery delivery{
            {common.id, core::PresentationOperationSequence::from_number(100),
             core::PresentationOperationOwner::GameplayRuntime, core::CheckpointClass::Disposable,
             core::NoPresentationCompletion{}},
            core::lower_finite_operation(operation)};
        REQUIRE(transitions.realize(delivery));
        auto composed = transitions.compose(target.revision);
        REQUIRE(composed);
        REQUIRE(composed.value().front().batch.commands().size() == 1);
        REQUIRE(composed.value().front().motion_samples.size() == 1);
        const auto& first_sample = composed.value().front().motion_samples.begin()->second;
        REQUIRE(first_sample.texture);
        const auto first_path = first_sample.texture->asset().path;
        CHECK(first_path.ends_with("opaque.webm"));

        core::RuntimeClockUpdate clocks;
        auto acknowledged = transitions.take_acknowledgements();
        REQUIRE(acknowledged.size() == 1);
        CHECK(std::holds_alternative<core::BackendOperationRunning>(acknowledged.front().fact));
        if (common.duration == core::deferred_video_duration) {
            clocks.unscaled_presentation_delta = std::chrono::seconds{2};
            transitions.advance(clocks);
            CHECK(transitions.take_motion_markers().empty());
            CHECK(transitions.take_acknowledgements().empty());
            clocks.unscaled_presentation_delta = {};
        }
        if (terminal_failure)
            fixture.textures.rejected_video_time_ms = 100.0;
        clocks.gameplay_delta = std::chrono::milliseconds{150};
        transitions.advance(clocks);
        if (terminal_failure) {
            acknowledged = transitions.take_acknowledgements();
            if (acknowledged.empty()) {
                fixture.run_until_idle();
                clocks.gameplay_delta = std::chrono::milliseconds{0};
                transitions.advance(clocks);
                acknowledged = transitions.take_acknowledgements();
            }
            REQUIRE(acknowledged.size() == 1);
            const auto* failed =
                std::get_if<core::BackendOperationFailed>(&acknowledged.front().fact);
            REQUIRE(failed);
            CHECK(failed->diagnostic.code == "presentation.finite_motion_media_failed");
            CHECK_FALSE(transitions.has_targeted_operations());
            gate.clear_package_on_owner();
            return;
        }
        composed = transitions.compose(target.revision);
        REQUIRE(composed);
        CHECK(transitions.take_acknowledgements().empty());
        REQUIRE(composed.value().front().motion_samples.begin()->second.texture);
        CHECK(composed.value().front().motion_samples.begin()->second.texture->asset().path ==
              first_path);
        fixture.run_until_idle();
        clocks.gameplay_delta = std::chrono::milliseconds{0};
        transitions.advance(clocks);
        composed = transitions.compose(target.revision);
        REQUIRE(composed);
        REQUIRE(composed.value().front().motion_samples.begin()->second.texture);
        const auto final_path =
            composed.value().front().motion_samples.begin()->second.texture->asset().path;
        CHECK(final_path == first_path);
        CHECK(std::ranges::any_of(fixture.textures.requests, [](const auto& request) {
            return request.video_sample && request.video_sample->time_ms == 100.0;
        }));
        transitions.advance(clocks);
        acknowledged = transitions.take_acknowledgements();
        REQUIRE(acknowledged.size() == 1);
        CHECK(std::holds_alternative<core::BackendOperationCompleted>(acknowledged.back().fact));
        REQUIRE(world.frame()->sprites.begin()->second.displayed_lease);
        CHECK(world.frame()->sprites.begin()->second.displayed_lease->asset().path == final_path);
    }
    gate.clear_package_on_owner();
}

TEST_CASE("mandatory collector resolves localized physical Assets before residency keys are formed",
          "[assets][structured-prefetch][localization]")
{
    auto package = collector_package();
    const assets::AssetSourceGeneration generation{42};
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation, "fr");

    core::RuntimePresentationSnapshot snapshot;
    mount_image_stage(snapshot, "image-current");
    assets::MandatoryAssetDependencyContext context;
    context.current_presentation = &snapshot;

    const assets::MandatoryAssetDependencyCollector collector(index);
    const auto collected = collector.collect(context);
    REQUIRE(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/current-fr.png";
    }));
    CHECK_FALSE(
        find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
            return request.path == "project:/assets/images/current.png";
        }));
}

TEST_CASE("Text Style sampler residency and projection resolve the same localized image",
          "[assets][structured-prefetch][stage-text][localization]")
{
    auto package = collector_package(true);
    auto config = assets::project_font_config(package.project(), "fr");
    const auto& sources = config.active_text_texture_sources();
    REQUIRE(sources.contains("image-current"));
    CHECK(sources.at("image-current").first == "project:/assets/images/current-fr.png");
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", {42}, "fr");
    const assets::MandatoryAssetDependencyCollector collector(index);
    core::RuntimePresentationSnapshot snapshot;
    snapshot.text_and_choice.active_text_body = "[style=pattern]Sampler[/style]";
    const auto collected = collector.collect({.current_presentation = &snapshot});
    REQUIRE(collected.diagnostics.empty());
    CHECK(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/current-fr.png";
    }));
    CHECK_FALSE(
        find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
            return request.path == "project:/assets/images/current.png";
        }));
}

TEST_CASE(
    "Inline icon residency resolves localized textures and reports missing dynamic icons once",
    "[assets][structured-prefetch][mandatory-assets][active-text][localization]")
{
    auto package = collector_package();
    PlannerFixture fixture;
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation, "fr");
    const assets::MandatoryAssetDependencyCollector collector(index);
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    snapshot.text_and_choice.active_text_body = "[icon=image-current][icon=missing][icon=missing]";
    const auto collected = collector.collect({.current_presentation = &snapshot});
    REQUIRE(collected.diagnostics.empty());
    CHECK(collected.unavailable_text_icons == std::set{id<core::AssetId>("missing")});
    CHECK(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/current-fr.png";
    }));
    CHECK_FALSE(
        find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
            return request.path == "project:/assets/images/current.png";
        }));

    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation, "fr"));
    struct EmptyAudioResolver final : RuntimeAudioAssetResolver {
        std::optional<std::string> resolve(const core::AssetId&,
                                           core::compiled::AudioPurpose) const override
        {
            return std::nullopt;
        }
    } resolver;
    AudioSystem audio;
    RuntimeAudioAdapter adapter(audio, resolver, fixture.manager);
    RuntimePresentationBridge bridge(adapter);
    bridge.bind_mandatory_asset_gate(&gate);
    std::vector<core::PresentationSnapshotRevision> published;
    REQUIRE(
        bridge.bind_snapshot_backend([&](const core::RuntimePresentationSnapshot& candidate,
                                         const RuntimePresentationBridge::SnapshotAdmission& admit,
                                         const core::CoordinatedOperationDelivery*) {
            if (admit) {
                auto result = admit();
                if (!result)
                    return result;
            }
            published.push_back(candidate.revision);
            return core::Result<void, core::Diagnostics>::success();
        }));
    REQUIRE(bridge.reconcile_snapshot(snapshot));
    fixture.run_until_idle();
    const auto delivery = bridge.flush();
    CHECK(delivery.diagnostics.empty());
    REQUIRE(delivery.advisories.size() == 1);
    CHECK(delivery.advisories.front().code == "assets.active_text_icon_unavailable");
    CHECK(delivery.advisories.front().severity == core::ErrorSeverity::Warning);
    CHECK_FALSE(bridge.mandatory_assets_pending());
    CHECK_FALSE(bridge.mandatory_assets_failed());
    CHECK(published == std::vector{snapshot.revision});
    snapshot.revision = core::PresentationSnapshotRevision::from_number(2);
    REQUIRE(bridge.reconcile_snapshot(snapshot));
    fixture.run_until_idle();
    const auto repeated = bridge.flush();
    CHECK(repeated.diagnostics.empty());
    CHECK(repeated.advisories.empty());
    CHECK_FALSE(bridge.mandatory_assets_pending());
    REQUIRE(published.size() == 2);
    CHECK(published.back() == snapshot.revision);
    bridge.bind_mandatory_asset_gate(nullptr);
}

TEST_CASE("Model textures resolve occurrence and asset bindings before slot sampling", "[model]")
{
    auto package = collector_package(true);
    const auto& project = package.project();
    const auto current = id<core::AssetId>("image-current");
    const auto main = id<core::AssetId>("image-main");
    core::PreparedModelTextureSlot slot{.image = 0,
                                        .wrap_u = core::ModelWrap::MirroredRepeat,
                                        .wrap_v = core::ModelWrap::ClampToEdge,
                                        .min_filter = core::ModelFilter::Nearest,
                                        .mag_filter = core::ModelFilter::Linear,
                                        .mip_filter = core::ModelMipFilter::Nearest};
    const auto embedded = assets::resolve_model_texture_request(
        project, "fr", slot, "assets/.prepared-models/example/texture.png", {}, {});
    REQUIRE(embedded);
    CHECK(embedded.value().model_sampling == assets::model_texture_sampling(slot));
    const auto bound = assets::resolve_model_texture_request(project, "fr", slot, "", current, {});
    REQUIRE(bound);
    CHECK(bound.value().path == "project:/assets/images/current-fr.png");
    REQUIRE(project.resolve_asset(current, "fr")->sampling);
    CHECK(bound.value().model_sampling ==
          assets::model_texture_sampling(slot, project.resolve_asset(current, "fr")->sampling));
    const auto overridden =
        assets::resolve_model_texture_request(project, "fr", slot, "", current, main);
    REQUIRE(overridden);
    CHECK(overridden.value().path == "project:/assets/images/main.png");
    const auto missing = id<core::AssetId>("missing-image");
    CHECK_FALSE(assets::resolve_model_texture_request(project, "fr", slot, "", current, missing));
    const auto linear = assets::resolve_model_texture_request(project, "fr", slot, "", current, {},
                                                              assets::TextureColorSpace::Linear);
    REQUIRE(linear);
    CHECK(assets::make_texture_cache_key(bound.value(), {42}) !=
          assets::make_texture_cache_key(linear.value(), {42}));
    slot.wrap_v = core::ModelWrap::Repeat;
    const auto wrapped =
        assets::resolve_model_texture_request(project, "fr", slot, "", current, {});
    REQUIRE(wrapped);
    CHECK(assets::make_texture_cache_key(bound.value(), {42}) !=
          assets::make_texture_cache_key(wrapped.value(), {42}));
}

TEST_CASE("Authored Engine3D texture requests preserve filtering and color space", "[model]")
{
    using namespace noveltea;
    const auto nearest = assets::material_texture_request(
        ShaderRole::Engine3D, "s_baseColor", "project:/gray.png",
        MaterialTextureSampler::ClampNearest, assets::TextureColorSpace::Linear);
    const auto linear = assets::material_texture_request(
        ShaderRole::Engine3D, "s_baseColor", "project:/gray.png",
        MaterialTextureSampler::ClampLinear, assets::TextureColorSpace::Linear);
    const auto data = assets::material_texture_request(
        ShaderRole::Engine3D, "s_normal", "project:/gray.png", MaterialTextureSampler::ClampNearest,
        assets::TextureColorSpace::Linear);
    const auto emissive = assets::material_texture_request(
        ShaderRole::Engine3D, "s_emissive", "project:/gray.png",
        MaterialTextureSampler::ClampNearest, assets::TextureColorSpace::Linear);
    REQUIRE(nearest.model_sampling);
    CHECK(nearest.model_sampling->color_space == assets::TextureColorSpace::Srgb);
    CHECK(nearest.model_sampling->min_filter == core::ModelFilter::Nearest);
    CHECK(nearest.model_sampling->wrap_u == core::ModelWrap::ClampToEdge);
    CHECK_FALSE(data.model_sampling);
    CHECK(assets::make_texture_cache_key(nearest, {42}) !=
          assets::make_texture_cache_key(linear, {42}));
    CHECK(assets::make_texture_cache_key(nearest, {42}) !=
          assets::make_texture_cache_key(data, {42}));
    CHECK(assets::make_texture_cache_key(nearest, {42}) ==
          assets::make_texture_cache_key(emissive, {42}));
}

TEST_CASE("Material texture requests separate uploads only when the texture itself differs",
          "[material-texture]")
{
    using enum MaterialTextureSampler;
    const auto key = [](ShaderRole role, std::string_view slot, MaterialTextureSampler sampler,
                        TextureColorSpace color_space) {
        return assets::make_texture_cache_key(
            assets::material_texture_request(role, slot, "project:/packed.png", sampler,
                                             color_space),
            {42});
    };
    const auto linear = key(ShaderRole::Engine2D, "s_mask", ClampLinear, TextureColorSpace::Linear);
    const auto srgb = key(ShaderRole::Engine2D, "s_mask", ClampLinear, TextureColorSpace::Srgb);
    CHECK(linear ==
          key(ShaderRole::Transition, "s_other", RepeatLinear, TextureColorSpace::Linear));
    CHECK(srgb == key(ShaderRole::Postprocess, "s_other", RepeatLinear, TextureColorSpace::Srgb));
    CHECK(srgb == key(ShaderRole::Engine3D, "s_baseColor", RepeatLinear, TextureColorSpace::Srgb));
    CHECK(linear != srgb);
    // Linear filtering uploads a mip chain; nearest filtering does not.
    CHECK(linear != key(ShaderRole::Engine2D, "s_mask", ClampNearest, TextureColorSpace::Linear));
    // Sprites and Materials reach one realization for the same image.
    CHECK(linear == assets::make_texture_cache_key({.path = "project:/packed.png"}, {42}));
}

TEST_CASE("Texture overrides keep the slot color space and the image's own mip chain",
          "[material-texture]")
{
    MaterialDefinition material;
    material.role = ShaderRole::Engine2D;
    material.textures.push_back({.sampler = "s_art",
                                 .source = "project:/default.png",
                                 .filtering = MaterialTextureSampler::RepeatNearest,
                                 .color_space = TextureColorSpace::Srgb});
    const auto request = assets::material_texture_override_request(
        material, "s_art", "project:/fr/art.png", MaterialTextureSampler::ClampLinear);
    CHECK(request.path == "project:/fr/art.png");
    CHECK(request.sampler == MaterialTextureSampler::ClampLinear);
    REQUIRE(request.model_sampling);
    CHECK(request.model_sampling->color_space == TextureColorSpace::Srgb);
    CHECK(request.model_sampling->mip_filter == core::ModelMipFilter::Linear);
}

TEST_CASE("Model material channels select independent color spaces and overrides", "[model]")
{
    assets::ModelAsset asset;
    asset.path = "assets/.prepared-models/probe/model.ntpm";
    asset.model.scenes.push_back({"Scene", {0}});
    asset.model.nodes.push_back({.name = "Mesh", .mesh = 0});
    core::PreparedModelPrimitive primitive;
    primitive.material = 0;
    primitive.vertices.resize(3);
    primitive.vertices[1].position = {1, 0, 0};
    primitive.vertices[2].position = {0, 1, 0};
    primitive.indices = {0, 1, 2};
    asset.model.meshes.push_back({{primitive}});
    asset.mesh_bounds.push_back(core::prepared_model_mesh_bounds(asset.model.meshes[0]));
    asset.model.images.push_back({"image/png", 1, 1});
    core::PreparedModelMaterial material;
    for (auto channel : core::model_texture_channels)
        material.texture(channel) = core::PreparedModelTextureSlot{.image = 0};
    asset.model.materials.push_back(material);
    assets::ModelTextureDemand demand{.selection = {.scene = 0}};
    using Channel = core::ModelTextureChannel;
    demand.images.emplace(core::ModelTextureKey{0, Channel::Normal},
                          assets::TextureAssetRequest{.path = "assets/normal.png"});
    const auto requests = assets::model_texture_requests(asset, demand);
    REQUIRE(requests);
    REQUIRE(requests.value().size() == 5);
    for (auto channel : core::model_texture_channels) {
        const auto& request = requests.value().at({0, channel});
        REQUIRE(request.model_sampling);
        CHECK(request.model_sampling->color_space ==
              (channel == Channel::BaseColor || channel == Channel::Emissive
                   ? assets::TextureColorSpace::Srgb
                   : assets::TextureColorSpace::Linear));
        if (channel == Channel::Normal)
            CHECK(request.path == "assets/normal.png");
    }
    asset.model.materials[0].unlit = true;
    // A declared binding may be used by an effective lit Material override
    // even when the embedded glTF material is unlit.
    const auto overridden = assets::model_texture_requests(asset, demand);
    REQUIRE(overridden);
    REQUIRE(overridden.value().size() == 2);
    CHECK(overridden.value().at({0, Channel::Normal}).path == "assets/normal.png");
    demand.images.clear();
    const auto unlit = assets::model_texture_requests(asset, demand);
    REQUIRE(unlit);
    CHECK(unlit.value().size() == 1);

    asset.model.materials[0].unlit = false;
    auto& mtoon = asset.model.materials[0].mtoon.emplace();
    for (const auto member : core::PreparedModelMToon::texture_members)
        mtoon.*member = core::PreparedModelTextureSlot{.image = 0};
    const auto toon_requests = assets::model_texture_requests(asset, demand);
    REQUIRE(toon_requests);
    REQUIRE(toon_requests.value().size() == 11);
    for (const auto channel : core::model_mtoon_texture_channels) {
        const auto& request = toon_requests.value().at({0, channel});
        REQUIRE(request.model_sampling);
        CHECK(request.model_sampling->color_space ==
              (channel == Channel::MToonShade || channel == Channel::MToonMatcap ||
                       channel == Channel::MToonRim
                   ? assets::TextureColorSpace::Srgb
                   : assets::TextureColorSpace::Linear));
    }
}

TEST_CASE("Model geometry participates in mounted readiness and speculative prefetch", "[model]")
{
    auto document = read_comprehensive_project();
    for (const auto* asset : {"prop", "unused-model"}) {
        document["resources"]["assets"].push_back(jsoncons::json::object(
            {{"aliases", jsoncons::json::array()},
             {"id", asset},
             {"kind", "model"},
             {"path", "assets/.prepared-models/" + std::string(asset) + "/model.ntpm"}}));
    }
    document["roomStageMounts"] =
        noveltea::core::json_access::parse(
            R"({"hall":[],"tower":[],"start":[{"slotId":"mounted","stage":{"kind":"stage","id":"world"}}]})")
            .value();
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"world","space":"world-3d","nodes":[
        {"id":"cam","camera":{"projection":"perspective-3d"}},
        {"id":"first","model":{"asset":{"kind":"asset","id":"prop"},"scene":0,"ozzClipCount":0,
          "structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}},
        {"id":"second","model":{"asset":{"kind":"asset","id":"prop"},"scene":1,"ozzClipCount":0,
          "structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}}
      ]}
    ])")
                             .value();
    auto package = package_from_document(std::move(document), "model-admission.json");
    const auto index = assets::StructuredAssetDependencyIndex::build(package, "glsl-330", {42});
    const assets::MandatoryAssetDependencyCollector collector(index);
    core::StageOccurrences occurrences;
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         id<core::StageMountSlotId>("mounted")},
        id<core::StageId>("world")};
    REQUIRE(occurrences.recompose(*package.project().spatial(), {mount}));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    const auto mandatory = collector.collect({.current_presentation = &snapshot});
    REQUIRE(mandatory.diagnostics.empty());
    const auto residency = collector.collect_spatial_residency(nullptr, snapshot.stages.get());
    REQUIRE(residency.diagnostics.empty());
    runtime::FlowPredictionProjection projection;
    projection.entries.push_back(
        {.dependency =
             core::compiled::FlowPredictionRoomDependency{.room = id<core::RoomId>("start")},
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::FlowExecution}});
    const auto speculative = assets::resolve_flow_prediction(index, projection);
    const auto verify = [](const auto& descriptors) {
        std::size_t count = 0;
        for (const auto& descriptor : descriptors)
            if (const auto* model = std::get_if<assets::ModelAssetRequest>(&descriptor.request)) {
                ++count;
                CHECK(model->path == "project:/assets/.prepared-models/prop/model.ntpm");
                CHECK(descriptor.cache_key == assets::make_model_cache_key(*model, {42}));
            }
        CHECK(count == 1);
    };
    verify(mandatory.requests);
    verify(residency.requests);
    std::vector<assets::StructuredAssetRequestDescriptor> descriptors;
    for (const auto& candidate : speculative.candidates)
        descriptors.push_back(candidate.descriptor);
    verify(descriptors);
}

TEST_CASE("An upcoming cinematic does not report a prediction problem",
          "[flow-prediction][structured-prefetch][video]")
{
    auto document = read_comprehensive_project();
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                {"id", "movie"},
                                {"kind", "video"},
                                {"path", "assets/movie.mp4"}}));
    auto package = package_from_document(std::move(document), "cinematic-prediction.json");
    const auto index = assets::StructuredAssetDependencyIndex::build(package, "glsl-330", {42});
    runtime::FlowPredictionProjection projection;
    projection.entries.push_back(
        {.dependency = core::compiled::FlowPredictionAssetDependency{id<core::AssetId>("movie")},
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::FlowExecution}});
    const auto plan = assets::resolve_flow_prediction(index, projection);
    CHECK(plan.diagnostics.empty());
    CHECK(plan.candidates.empty());
}

TEST_CASE("Declared VRMA library is admitted only while playing and has no Model texture demands",
          "[model][vrm][assets][structured-prefetch]")
{
    auto document = read_comprehensive_project();
    for (const auto* asset : {"avatar", "library"})
        document["resources"]["assets"].push_back(jsoncons::json::object(
            {{"aliases", jsoncons::json::array()},
             {"id", asset},
             {"kind", "model"},
             {"path", "assets/.prepared-models/" + std::string(asset) + "/model.ntpm"}}));
    document.at("resources")
        .at("assets")
        .at(document.at("resources").at("assets").size() - 1)["modelVrm"] =
        jsoncons::json::object({{"animationOnly", true}, {"hasBoneTracks", true}});
    document["roomStageMounts"] =
        noveltea::core::json_access::parse(
            R"({"hall":[],"tower":[],"start":[{"slotId":"mounted","stage":{"kind":"stage","id":"world"}}]})")
            .value();
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"world","space":"world-3d","nodes":[
        {"id":"cam","camera":{"projection":"perspective-3d"}},
        {"id":"avatar","model":{"asset":{"kind":"asset","id":"avatar"},"scene":0,
          "ozzClipCount":0,"structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
          "playbackCatalog":{"nodeCount":1,"writableNodes":[0],"clips":[],
            "externalClips":{"library":[{"duration":2,"channels":[{"node":0,"property":"rotation"}]}]},
            "externalClipKeys":{"library":{"Mixed":0}},
            "externalClipDependencies":["library"]}}}
      ]}
    ])")
                             .value();
    auto package = package_from_document(std::move(document), "vrma-admission.json");
    const auto index = assets::StructuredAssetDependencyIndex::build(package, "glsl-330", {42});
    const assets::MandatoryAssetDependencyCollector collector(index);
    core::StageOccurrences occurrences;
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         id<core::StageMountSlotId>("mounted")},
        id<core::StageId>("world")};
    REQUIRE(occurrences.recompose(*package.project().spatial(), {mount}));
    const core::StageNodeKey key{mount.key, {{}, {id<core::StageNodeId>("avatar")}}};
    const auto* node = occurrences.resolve(key);
    REQUIRE(node);
    const auto& model = std::get<core::Model>(node->attachments.front());
    const auto cold = occurrences.snapshot();
    core::compiled::ModelPlaybackCommand command{.target = {key.mount.slot, key.address},
                                                 .clip = std::string("Mixed"),
                                                 .clip_asset = id<core::AssetId>("library")};
    auto playback = core::apply_model_playback_command(model, nullptr, command);
    REQUIRE(playback);
    REQUIRE(occurrences.bind_model_playback({{key, playback.value()}}));
    const auto active = occurrences.snapshot();
    const auto verify = [&](const core::StageSnapshot* candidate,
                            const core::StageSnapshot* predecessor, bool library_expected) {
        auto closure = collector.collect_spatial_residency(candidate, predecessor);
        REQUIRE(closure.diagnostics.empty());
        unsigned libraries = 0;
        unsigned avatars = 0;
        for (const auto& descriptor : closure.requests)
            if (const auto* request = std::get_if<assets::ModelAssetRequest>(&descriptor.request)) {
                if (request->path.ends_with("/library/model.ntpm")) {
                    ++libraries;
                    CHECK(descriptor.model_demands.empty());
                } else if (request->path.ends_with("/avatar/model.ntpm")) {
                    ++avatars;
                    CHECK_FALSE(descriptor.model_demands.empty());
                }
            }
        CHECK(libraries == (library_expected ? 1u : 0u));
        CHECK(avatars == 1);
    };
    verify(&cold, nullptr, false);
    verify(&active, &cold, true);
    verify(&cold, &active, true); // The predecessor lease survives the admission cut.
    verify(&cold, nullptr, false);
}

TEST_CASE("mandatory readiness includes Stage-only Visual and Input Region dependencies",
          "[assets][structured-prefetch][spatial]")
{
    auto package = collector_package(false, true);
    const auto index = assets::StructuredAssetDependencyIndex::build(
        package, "glsl-330", assets::AssetSourceGeneration{42});
    const auto stage_id = id<core::StageId>("stage");
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         id<core::StageMountSlotId>("stage")},
        stage_id};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(*package.project().spatial(), {mount}));
    REQUIRE(occurrences.bind_region_target(
        {mount.key, {{}, {id<core::StageNodeId>("sprite")}}}, id<core::InputRegionId>("hit"),
        core::compiled::RoomExitRef{id<core::RoomId>("start"), id<core::RoomExitId>("north-exit")},
        true));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    // Readiness must not depend on unreferenced Project assets.
    assets::MandatoryAssetDependencyContext context;
    context.current_presentation = &snapshot;
    const auto collected = assets::MandatoryAssetDependencyCollector(index).collect(context);
    REQUIRE(collected.diagnostics.empty());
    REQUIRE(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/main.png";
    }));
    REQUIRE(find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
        return request.path == "project:/assets/images/current.png" &&
               request.retain_alpha_coverage;
    }));
    CHECK_FALSE(
        find_request<assets::TextureAssetRequest>(collected.requests, [](const auto& request) {
            return request.path == "project:/assets/images/alt.png";
        }));
}

TEST_CASE("Deformation and zero-strength emission images participate in readiness, prefetch and "
          "residency",
          "[assets][structured-prefetch][spatial][deformation]")
{
    auto document = read_comprehensive_project();
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                {"id", "weights"},
                                {"kind", "image"},
                                {"path", "assets/images/weights.png"},
                                {"sampling", "linear"},
                                {"width", 32},
                                {"height", 32}}));
    document["roomStageMounts"] =
        noveltea::core::json_access::parse(
            R"({"hall":[],"tower":[],"start":[{"slotId":"mounted","stage":{"kind":"stage","id":"canvas"}}]})")
            .value();
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"canvas","space":"canvas-2d","nodes":[
        {"id":"cam","camera":{"projection":"canvas-2d"}},
        {"id":"sprite","bounds":{"x":0,"y":0,"width":100,"height":100},
         "visual":{"kind":"image","image":{"kind":"asset","id":"image-main"}},
         "gridMesh":{"columns":4,"rows":4},
         "deformation":{"kind":"sway","amplitude":4,
                        "influence":{"image":{"kind":"asset","id":"weights"},"channel":"g"}}}]}
    ])")
                             .value();
    SECTION("Emission reserves its own mask at zero")
    {
        auto& node = document["stages"][0]["nodes"][1];
        node.erase("deformation");
        node["compositing"] =
            noveltea::core::json_access::parse(
                R"({"emission":{"strength":0,"mask":{"image":{"kind":"asset","id":"weights"}}}})")
                .value();
    }
    SECTION("Deformation uses the same residency path") {}
    auto package = package_from_document(std::move(document), "deformation-influence.json");
    const auto index = assets::StructuredAssetDependencyIndex::build(package, "glsl-330", {42});
    const assets::MandatoryAssetDependencyCollector collector(index);
    core::StageOccurrences occurrences;
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         id<core::StageMountSlotId>("mounted")},
        id<core::StageId>("canvas")};
    REQUIRE(occurrences.recompose(*package.project().spatial(), {mount}));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    const auto is_weights = [](const auto& request) {
        return request.path == "project:/assets/images/weights.png";
    };
    const auto mandatory = collector.collect({.current_presentation = &snapshot});
    REQUIRE(mandatory.diagnostics.empty());
    CHECK(find_request<assets::TextureAssetRequest>(mandatory.requests, is_weights));
    const auto residency = collector.collect_spatial_residency(nullptr, snapshot.stages.get());
    REQUIRE(residency.diagnostics.empty());
    CHECK(find_request<assets::TextureAssetRequest>(residency.requests, is_weights));
    runtime::FlowPredictionProjection projection;
    projection.entries.push_back(
        {.dependency =
             core::compiled::FlowPredictionRoomDependency{.room = id<core::RoomId>("start")},
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::FlowExecution}});
    const auto speculative = assets::resolve_flow_prediction(index, projection);
    CHECK(std::ranges::any_of(speculative.candidates, [&](const auto& candidate) {
        const auto* texture =
            std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
        return texture && is_weights(*texture);
    }));
}

TEST_CASE("Input Region exact mask realizations participate in readiness, prefetch and residency",
          "[assets][structured-prefetch][spatial][input-region]")
{
    auto document = read_comprehensive_project();
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                {"id", "region-mask"},
                                {"kind", "image"},
                                {"path", "assets/images/region-mask.png"},
                                {"sampling", "nearest"},
                                {"width", 32},
                                {"height", 32}}));
    document["roomStageMounts"] =
        noveltea::core::json_access::parse(
            R"({"hall":[],"tower":[],"start":[{"slotId":"mounted","stage":{"kind":"stage","id":"canvas"}}]})")
            .value();
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"canvas","space":"canvas-2d","nodes":[
        {"id":"cam","camera":{"projection":"canvas-2d"}},
        {"id":"sprite","bounds":{"x":0,"y":0,"width":100,"height":100},
         "visual":{"kind":"image","image":{"kind":"asset","id":"image-main"}},
         "inputRegions":[
           {"id":"first","shape":"bounds","alphaMask":{"kind":"asset","id":"region-mask"},
            "maskMode":"indexed","maskIndex":2,"hitTolerance":4,"highlight":{"kind":"default"}},
           {"id":"second","shape":"bounds","alphaMask":{"kind":"asset","id":"region-mask"},
            "maskMode":"indexed","maskIndex":3,"highlight":{"kind":"default"}}
         ]}]}
    ])")
                             .value();
    auto package = package_from_document(std::move(document), "region-mask-admission.json");
    const auto index = assets::StructuredAssetDependencyIndex::build(package, "glsl-330", {42});
    const assets::MandatoryAssetDependencyCollector collector(index);
    core::StageOccurrences occurrences;
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         id<core::StageMountSlotId>("mounted")},
        id<core::StageId>("canvas")};
    REQUIRE(occurrences.recompose(*package.project().spatial(), {mount}));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    const auto mandatory = collector.collect({.current_presentation = &snapshot});
    REQUIRE(mandatory.diagnostics.empty());
    const auto residency = collector.collect_spatial_residency(nullptr, snapshot.stages.get());
    REQUIRE(residency.diagnostics.empty());
    runtime::FlowPredictionProjection projection;
    projection.entries.push_back(
        {.dependency =
             core::compiled::FlowPredictionRoomDependency{.room = id<core::RoomId>("start")},
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::FlowExecution}});
    const auto speculative = assets::resolve_flow_prediction(index, projection);
    const auto verify = [&](const auto& contains) {
        CHECK(contains([](const auto& request) {
            return request.path == "project:/assets/images/region-mask.png" &&
                   request.retain_region_mask_coverage && !request.region_highlight;
        }));
        for (const auto key : {std::uint8_t{2}, std::uint8_t{3}})
            CHECK(contains([&](const auto& request) {
                return request.path == "project:/assets/images/region-mask.png" &&
                       request.sampler == MaterialTextureSampler::ClampNearest &&
                       request.region_highlight ==
                           core::InputRegionMaskSelection{core::InputMaskMode::Indexed, .5f, key};
            }));
    };
    for (const auto* closure : {&mandatory, &residency})
        verify([&](const auto& predicate) {
            return find_request<assets::TextureAssetRequest>(closure->requests, predicate)
                .has_value();
        });
    verify([&](const auto& predicate) {
        return std::ranges::any_of(speculative.candidates, [&](const auto& candidate) {
            const auto* texture =
                std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
            return texture && predicate(*texture);
        });
    });
}

TEST_CASE("Stage readiness and Room prefetch use mounted nested Composition dependencies",
          "[assets][structured-prefetch][spatial]")
{
    auto document = read_comprehensive_project();
    for (const auto* asset : {"nested", "unmounted"}) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                    {"id", asset},
                                    {"kind", "image"},
                                    {"path", "assets/images/" + std::string(asset) + ".png"},
                                    {"sampling", "nearest"},
                                    {"width", 16},
                                    {"height", 16}}));
    }
    document["roomStageMounts"] =
        noveltea::core::json_access::parse(
            R"({"hall":[],"tower":[],"start":[{"slotId":"mounted","stage":{"kind":"stage","id":"canvas"}}]})")
            .value();
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"canvas","space":"canvas-2d","nodes":[
        {"id":"outer","composition":{"kind":"composition","id":"outer"}}]},
      {"id":"unmounted","space":"canvas-2d","nodes":[
        {"id":"sprite","visual":{"kind":"image","image":{"kind":"asset","id":"unmounted"}}}]}
    ])")
                             .value();
    document["compositions"] = noveltea::core::json_access::parse(R"([
      {"id":"outer","nodes":[{"id":"inner","composition":{"kind":"composition","id":"inner"}}]},
      {"id":"inner","nodes":[
        {"id":"sprite","visual":{"kind":"image","image":{"kind":"asset","id":"nested"}}}]}
    ])")
                                   .value();
    auto package = package_from_document(std::move(document), "nested-stage-test");
    const auto index = assets::StructuredAssetDependencyIndex::build(
        package, "glsl-330", assets::AssetSourceGeneration{42});

    core::StageOccurrences occurrences;
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         id<core::StageMountSlotId>("mounted")},
        id<core::StageId>("canvas")};
    REQUIRE(occurrences.recompose(*package.project().spatial(), {mount}));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    const auto mandatory = assets::MandatoryAssetDependencyCollector(index).collect(
        {.current_presentation = &snapshot, .required_system_layouts = {}});

    runtime::FlowPredictionProjection projection;
    projection.entries.push_back(
        {.dependency =
             core::compiled::FlowPredictionRoomDependency{.room = id<core::RoomId>("start")},
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::FlowExecution}});
    const auto speculative = assets::resolve_flow_prediction(index, projection);
    for (const auto* asset : {"nested", "unmounted"}) {
        const auto path = "project:/assets/images/" + std::string(asset) + ".png";
        const auto matches = [&](const auto& request) { return request.path == path; };
        const bool expected = std::string_view(asset) == "nested";
        CHECK(find_request<assets::TextureAssetRequest>(mandatory.requests, matches).has_value() ==
              expected);
        CHECK(std::ranges::any_of(speculative.candidates, [&](const auto& candidate) {
                  const auto* texture =
                      std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
                  return texture && matches(*texture);
              }) == expected);
    }

    // Rotate two disjoint authored Stage closures. The outgoing Stage stays resident
    // through the new publication and leaves lookup when the predecessor is released.
    PlannerFixture fixture;
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       fixture.manager.source_generation_on_owner()));
    snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
    snapshot.mode = core::PresentationRuntimeMode::Ended;
    const auto publish = [&](const core::RuntimePresentationSnapshot& candidate,
                             bool retain_predecessor) {
        REQUIRE(gate.begin_on_owner(candidate).disposition !=
                assets::MandatoryAssetGateDisposition::Failed);
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto transaction = gate.take_ready_transaction_on_owner();
        REQUIRE(transaction);
        REQUIRE(transaction->commit_on_owner(retain_predecessor));
    };
    publish(snapshot, false);
    auto next_mount = mount;
    next_mount.stage = id<core::StageId>("unmounted");
    REQUIRE(occurrences.recompose(*package.project().spatial(), {next_mount}));
    snapshot.revision = core::PresentationSnapshotRevision::from_number(2);
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    publish(snapshot, true);

    const assets::TextureAssetRequest predecessor{.path = "project:/assets/images/nested.png",
                                                  .sampler = MaterialTextureSampler::ClampNearest};
    const assets::TextureAssetRequest current{.path = "project:/assets/images/unmounted.png",
                                              .sampler = MaterialTextureSampler::ClampNearest};
    CHECK(fixture.manager.leased_texture_on_owner(predecessor));
    CHECK(fixture.manager.leased_texture_on_owner(current));
    gate.release_previous_publication_on_owner();
    CHECK_FALSE(fixture.manager.leased_texture_on_owner(predecessor));
    CHECK(fixture.manager.leased_texture_on_owner(current));
}

TEST_CASE(
    "Scene-only Composition resources participate in atomic mandatory lease admission and restore",
    "[assets][mandatory-assets][composition][spatial]")
{
    auto document = read_comprehensive_project();
    for (const auto* asset : {"composition-default", "composition-cue", "composition-outside"}) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                    {"id", asset},
                                    {"kind", "image"},
                                    {"path", "assets/images/" + std::string(asset) + ".png"},
                                    {"sampling", "nearest"},
                                    {"width", 16},
                                    {"height", 16}}));
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}});
    auto& scene = document["definitions"]["scenes"][0];
    scene["stage"] = jsoncons::json::object(
        {{"kind", "staged-room"},
         {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
    auto cue = jsoncons::json(scene["program"]["events"][0]);
    cue["id"] = "composition-cue";
    cue["instruction"] = noveltea::core::json_access::parse(R"json({
        "id":"composition-cue","kind":"set-composition-inputs","owner":"invocation",
        "target":{"slotId":"mounted","address":{"compositionInstances":[],"terminal":["instance"]}},
        "set":{"image":{"kind":"asset","id":"composition-cue"}},"clear":[],"resetAll":false,
         "durationMs":0,"easing":"linear","clock":"gameplay","skippable":true,"await":false
    })json")
                             .value();
    scene["program"]["events"].insert((scene["program"]["events"]).array_range().begin(), cue);
    document["roomStageMounts"] =
        noveltea::core::json_access::parse(
            R"json({"hall":[],"tower":[],"start":[{"slotId":"mounted","stage":{"kind":"stage","id":"world"}}]})json")
            .value();
    document["stages"] = noveltea::core::json_access::parse(R"json([{
        "id":"world","space":"world-3d","nodes":[
            {"id":"camera","camera":{"projection":"perspective-3d"}},
            {"id":"instance","composition":{"kind":"composition","id":"portrait"}}
        ]
    }])json")
                             .value();
    document["compositions"] = noveltea::core::json_access::parse(R"json([{
        "id":"portrait","inputs":{"image":{"type":"asset","allowedKinds":["image"],
            "default":{"kind":"asset","id":"composition-default"}}},
        "nodes":[{"id":"sprite","visual":{"kind":"image","image":{"kind":"asset","id":"composition-default"}},
            "bindings":{"visual.source":"image"}}]
    }])json")
                                   .value();
    auto package = package_from_document(std::move(document), "composition-gate.json");
    const auto& project = package.project();
    REQUIRE(project.required_features().contains("spatial-3d"));
    const auto cue_asset = id<core::AssetId>("composition-cue");
    const auto outside_asset = id<core::AssetId>("composition-outside");
    REQUIRE(project.feature_contract());
    CHECK(project.feature_contract()->package_inclusion().resources.contains(
        core::FeatureResource{cue_asset}));
    CHECK_FALSE(project.feature_contract()->package_inclusion().resources.contains(
        core::FeatureResource{outside_asset}));

    auto state = core::SessionState::create(project);
    REQUIRE(state);
    const auto& frame = std::get<core::SceneFrame>(state.value().flow_stack().back());
    const core::StageMount mount{{core::ScenePresentationOwner{frame.frame_id, frame.scene},
                                  id<core::StageMountSlotId>("mounted")},
                                 id<core::StageId>("world")};
    const core::StageNodeKey key{mount.key, {{}, {id<core::StageNodeId>("instance")}}};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(*project.spatial(), {mount}));
    core::RuntimePresentationSnapshot source;
    source.mode = core::PresentationRuntimeMode::Ended;
    source.revision = core::PresentationSnapshotRevision::from_number(1);
    source.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());

    PlannerFixture fixture;
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       fixture.manager.source_generation_on_owner()));
    const assets::TextureAssetRequest default_request{
        .path = "project:/assets/images/composition-default.png",
        .sampler = MaterialTextureSampler::ClampNearest};
    const assets::TextureAssetRequest cue_request{.path =
                                                      "project:/assets/images/composition-cue.png",
                                                  .sampler = MaterialTextureSampler::ClampNearest};
    const auto publish = [&](const core::RuntimePresentationSnapshot& snapshot) {
        REQUIRE(gate.begin_on_owner(snapshot).disposition !=
                assets::MandatoryAssetGateDisposition::Failed);
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto transaction = gate.take_ready_transaction_on_owner();
        REQUIRE(transaction);
        REQUIRE(transaction->commit_on_owner(false));
    };
    publish(source);
    REQUIRE(fixture.manager.leased_texture_on_owner(default_request));
    CHECK_FALSE(fixture.manager.leased_texture_on_owner(cue_request));
    CHECK_FALSE(
        state.value().set_stage_composition_inputs(project, key, {{"image", outside_asset}}));
    REQUIRE(state.value().set_stage_composition_inputs(project, key, {{"image", cue_asset}}));
    auto candidate = occurrences.prepare_with_composition_inputs(
        *project.spatial(), {mount}, {}, state.value().stage_composition_inputs());
    REQUIRE(candidate);
    auto target = source;
    target.revision = core::PresentationSnapshotRevision::from_number(2);
    target.stages = std::make_shared<const core::StageSnapshot>(candidate.value().snapshot());

    // Failed resource preparation must not replace the already published lease set.
    fixture.textures.rejected_path = cue_request.path;
    auto begun = gate.begin_on_owner(target);
    fixture.run_until_idle();
    if (begun.disposition != assets::MandatoryAssetGateDisposition::Failed)
        begun = gate.poll_on_owner();
    REQUIRE(begun.disposition == assets::MandatoryAssetGateDisposition::Failed);
    gate.rollback_candidate_on_owner();
    CHECK(fixture.manager.leased_texture_on_owner(default_request));
    CHECK_FALSE(fixture.manager.leased_texture_on_owner(cue_request));
    CHECK(occurrences.resolve(key)->composition_inputs.at("image") ==
          core::CompositionValue{id<core::AssetId>("composition-default")});

    // A cold finite operation can require two revisions before either has
    // been published. In particular, its predecessor-only image must be
    // available to the renderer during candidate admission.
    {
        PlannerFixture cold_assets;
        assets::MandatoryAssetGate cold_gate(cold_assets.manager);
        REQUIRE(cold_gate.bind_package_on_owner(package, "glsl-330",
                                                cold_assets.manager.source_generation_on_owner()));
        REQUIRE(
            cold_gate
                .begin_on_owner(target, assets::MandatoryAssetRequestGroup::Clock::now(), &source)
                .disposition != assets::MandatoryAssetGateDisposition::Failed);
        cold_assets.run_until_idle();
        REQUIRE(cold_gate.poll_on_owner().disposition ==
                assets::MandatoryAssetGateDisposition::Ready);
        auto transaction = cold_gate.take_ready_transaction_on_owner();
        REQUIRE(transaction);
        CHECK(cold_assets.manager.leased_texture_on_owner(default_request));
        CHECK(cold_assets.manager.leased_texture_on_owner(cue_request));
        transaction->rollback_on_owner();
        CHECK_FALSE(cold_assets.manager.leased_texture_on_owner(default_request));
        CHECK_FALSE(cold_assets.manager.leased_texture_on_owner(cue_request));
    }

    // A separate restored session must require the Scene-only operand, not the
    // authored default. Use a fresh asset generation, as a new game load does.
    auto save = core::make_save_state(project, state.value());
    REQUIRE(save);
    auto encoded = core::encode_save_state(project, save.value());
    REQUIRE(encoded);
    auto decoded = core::decode_save_state(project, encoded.value(), "composition-restore.json");
    REQUIRE(decoded);
    auto restored = core::FlowExecutor::restore_session(project, decoded.value());
    REQUIRE(restored);
    const auto& restored_frame = std::get<core::SceneFrame>(restored.value().flow_stack().back());
    auto restored_mount = mount;
    restored_mount.key.owner =
        core::ScenePresentationOwner{restored_frame.frame_id, restored_frame.scene};
    core::StageOccurrences restored_occurrences;
    auto restored_candidate = restored_occurrences.prepare_with_composition_inputs(
        *project.spatial(), {restored_mount}, {}, restored.value().stage_composition_inputs());
    REQUIRE(restored_candidate);
    target.revision = core::PresentationSnapshotRevision::from_number(3);
    target.stages =
        std::make_shared<const core::StageSnapshot>(restored_candidate.value().snapshot());
    PlannerFixture restored_assets;
    assets::MandatoryAssetGate restored_gate(restored_assets.manager);
    REQUIRE(restored_gate.bind_package_on_owner(
        package, "glsl-330", restored_assets.manager.source_generation_on_owner()));
    REQUIRE(restored_gate.begin_on_owner(target).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    restored_assets.run_until_idle();
    REQUIRE(restored_gate.poll_on_owner().disposition ==
            assets::MandatoryAssetGateDisposition::Ready);
    auto restored_transaction = restored_gate.take_ready_transaction_on_owner();
    REQUIRE(restored_transaction);
    REQUIRE(restored_transaction->commit_on_owner(false));
    CHECK(restored_assets.manager.leased_texture_on_owner(cue_request));
    CHECK_FALSE(restored_assets.manager.leased_texture_on_owner(default_request));
}

TEST_CASE("structured texture dependencies carry alpha coverage into mandatory and prefetch work",
          "[assets][structured-prefetch][texture-alpha]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    const assets::MandatoryAssetDependencyCollector collector(index);

    core::RuntimePresentationSnapshot snapshot;
    mount_asset_stage(snapshot,
                      {sprite_node(id<core::StageNodeId>("background"),
                                   core::compiled::ImageVisual{id<core::AssetId>("image-main")}),
                       sprite_node(id<core::StageNodeId>("key"),
                                   core::compiled::ImageVisual{id<core::AssetId>("image-main")},
                                   std::nullopt, true)});
    assets::MandatoryAssetDependencyContext mandatory_context;
    mandatory_context.current_presentation = &snapshot;
    const auto mandatory = collector.collect(mandatory_context);
    const auto mandatory_texture =
        find_request<assets::TextureAssetRequest>(mandatory.requests, [](const auto& request) {
            return request.path == "project:/assets/images/main.png" &&
                   request.sampler == MaterialTextureSampler::ClampLinear;
        });
    REQUIRE(mandatory_texture);
    CHECK(std::get<assets::TextureAssetRequest>(mandatory.requests[*mandatory_texture].request)
              .retain_alpha_coverage);

    assets::MandatoryAssetRequestGroup mandatory_group(
        fixture.manager, {mandatory.requests[*mandatory_texture]},
        {.reason = assets::AssetRequestReason::Demand, .show_overlay_immediately = true});
    fixture.run_until_idle();
    mandatory_group.poll_on_owner();
    REQUIRE(mandatory_group.state_on_owner() == assets::MandatoryAssetGroupState::Ready);
    REQUIRE_FALSE(fixture.textures.requests.empty());
    CHECK(fixture.textures.requests.back().retain_alpha_coverage);

    fixture.textures.requests.clear();
    runtime::FlowPredictionProjection projection;
    projection.entries.push_back(
        {.dependency =
             core::compiled::FlowPredictionRoomDependency{.room = id<core::RoomId>("start")},
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::FlowExecution}});
    const auto speculative = assets::resolve_flow_prediction(index, projection);
    const auto speculative_texture = std::find_if(
        speculative.candidates.begin(), speculative.candidates.end(), [](const auto& candidate) {
            const auto* request =
                std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
            return request != nullptr && request->path == "project:/assets/images/main.png" &&
                   request->sampler == MaterialTextureSampler::ClampLinear;
        });
    REQUIRE(speculative_texture != speculative.candidates.end());
    CHECK(std::get<assets::TextureAssetRequest>(speculative_texture->descriptor.request)
              .retain_alpha_coverage);

    assets::PrefetchPlanner planner(fixture.manager);
    REQUIRE(planner.replace_generation_on_owner(speculative));
    fixture.run_until_idle();
    const auto submitted =
        std::find_if(fixture.textures.requests.begin(), fixture.textures.requests.end(),
                     [](const auto& request) {
                         return request.path == "project:/assets/images/main.png" &&
                                request.sampler == MaterialTextureSampler::ClampLinear;
                     });
    REQUIRE(submitted != fixture.textures.requests.end());
    CHECK(submitted->retain_alpha_coverage);
}

TEST_CASE("speculative index diagnostics do not become mandatory publication failures",
          "[assets][structured-prefetch][mandatory-assets][flow-prediction]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "missing-variant", generation);

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(9);
    snapshot.mode = core::PresentationRuntimeMode::Ended;
    snapshot.current_room = id<core::RoomId>("start");
    mount_image_stage(snapshot, "image-current");

    assets::MandatoryAssetDependencyContext context;
    context.current_presentation = &snapshot;
    const assets::MandatoryAssetDependencyCollector collector(index);
    const auto collected = collector.collect(context);
    CHECK_FALSE(has_code(collected.diagnostics, "assets.prefetch_shader_resolution_failed"));

    runtime::FlowPredictionProjection projection;
    projection.entries.push_back(
        {.dependency =
             core::compiled::FlowPredictionRoomDependency{.room = id<core::RoomId>("hall")},
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::FlowExecution}});
    const auto speculative = assets::resolve_flow_prediction(index, projection);
    CHECK(has_code(speculative.diagnostics, "assets.prefetch_shader_resolution_failed"));

    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "missing-variant", generation));
    const auto begun = gate.begin_on_owner(snapshot);
    REQUIRE(begun.disposition == assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    const auto ready = gate.poll_on_owner();
    REQUIRE(ready.disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));
    CHECK(fixture.manager.has_published_leases_on_owner());
    gate.clear_package_on_owner();
}

TEST_CASE("built-in contextual Layouts do not block mandatory publication",
          "[assets][structured-prefetch][mandatory-assets][layouts]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    const assets::MandatoryAssetDependencyCollector collector(index);

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(10);
    snapshot.current_room = id<core::RoomId>("start");
    snapshot.layouts.push_back(core::PresentationMountedLayout{
        .key = core::ScopedLayoutMountKey{id<core::ScopedLayoutInstanceId>("inventory-ui")},
        .owner = core::RoomPresentationOwner{id<core::RoomId>("start")},
        .layout = id<core::LayoutId>(std::string(core::compiled::builtin_inventory_layout_id)),
    });
    snapshot.layouts.push_back(core::PresentationMountedLayout{
        .key = core::ScopedLayoutMountKey{id<core::ScopedLayoutInstanceId>("verb-menu-ui")},
        .owner = core::RoomPresentationOwner{id<core::RoomId>("start")},
        .layout = id<core::LayoutId>(std::string(core::compiled::builtin_verb_menu_layout_id)),
    });

    assets::MandatoryAssetDependencyContext context;
    context.current_presentation = &snapshot;
    const auto collected = collector.collect(context);

    CHECK_FALSE(has_code(collected.diagnostics, "assets.prefetch_missing_layout"));

    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
    const auto begun = gate.begin_on_owner(snapshot);
    CHECK(begun.disposition != assets::MandatoryAssetGateDisposition::Failed);
    gate.clear_package_on_owner();
}

TEST_CASE("mandatory package rebinding reuses self-describing texture dependencies",
          "[assets][structured-prefetch][mandatory-assets][texture-alpha]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);

    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
    gate.clear_package_on_owner();
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
}

TEST_CASE("mandatory package binding submits compiled Scene-entry prediction through real prefetch",
          "[assets][flow-prediction][mandatory-assets][structured-prefetch]")
{
    PlannerFixture fixture;
    auto document = read_compiled_project_golden("scene-program");
    for (auto& system_layout : (document["settings"]["systemLayouts"]).array_range())
        system_layout["layout"] = nullptr;
    auto package = package_from_document(std::move(document), "scene-program.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);

    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
    CHECK(fixture.recorder.calls.empty());

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(149);
    snapshot.mode = core::PresentationRuntimeMode::Flow;
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));
    CHECK(std::ranges::find(fixture.recorder.calls, "texture:project:/assets/images/main.png") !=
          fixture.recorder.calls.end());
    CHECK(fixture.recorder.calls.size() > 1);

    fixture.run_until_idle();
    gate.clear_package_on_owner();
}

TEST_CASE(
    "mandatory Room publication submits adjacent lifecycle Flow prediction through real prefetch",
    "[assets][flow-prediction][mandatory-assets][structured-prefetch][room-lifecycle]")
{
    PlannerFixture fixture;
    auto document = read_compiled_project_golden("scene-program");
    for (auto& system_layout : (document["settings"]["systemLayouts"]).array_range())
        system_layout["layout"] = nullptr;
    auto package = package_from_document(std::move(document), "scene-program.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);

    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(151);
    snapshot.mode = core::PresentationRuntimeMode::Room;
    snapshot.current_room = id<core::RoomId>("hall");

    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    runtime::FlowPredictionContext prediction_context{
        .prospective_room_entries = {runtime::ProspectiveRoomEntryPredictionRoot{
            .source_room = id<core::RoomId>("hall"), .target_room = id<core::RoomId>("tower")}}};
    CHECK(gate.update_active_scene_prediction_on_owner(nullptr, prediction_context).empty());

    CHECK(std::ranges::find(fixture.recorder.calls, "texture:project:/assets/images/main.png") !=
          fixture.recorder.calls.end());
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/arrival-dialogue.png") !=
          fixture.recorder.calls.end());

    fixture.run_until_idle();
    gate.clear_package_on_owner();
}

TEST_CASE("resident Room actions are excluded prospectively and admitted only after Room commit",
          "[assets][flow-prediction][mandatory-assets][structured-prefetch][resident-room]")
{
    PlannerFixture fixture;
    auto document = read_compiled_project_golden("scene-program");
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                {"height", 64},
                                {"id", "resident-image"},
                                {"kind", "image"},
                                {"path", "assets/images/resident.png"},
                                {"sampling", "linear"},
                                {"width", 64}}));
    const auto dependency_group = document["flowPrediction"]["dependencyGroups"].size();
    document["flowPrediction"]["dependencyGroups"].push_back(
        jsoncons::json::array({jsoncons::json::object(
            {{"kind", "asset"},
             {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "resident-image"}})}})}));
    const auto interaction_slice = document["flowPrediction"]["slices"].size();
    document["flowPrediction"]["slices"].push_back(jsoncons::json::object(
        {{"conditionFalseSuccessor", nullptr},
         {"control", jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}})},
         {"dependencyGroups", jsoncons::json::array({jsoncons::json(dependency_group)})},
         {"frontier", "normal"},
         {"point",
          jsoncons::json::object(
              {{"kind", "interaction-rule"},
               {"interaction", jsoncons::json::object({{"kind", "interaction"}, {"id", "look"}})},
               {"ruleId", "resident-click"}})},
         {"program", jsoncons::json::array()}}));
    document["flowPrediction"]["supplementalHints"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "resident-click-hint"},
         {"target",
          jsoncons::json::object(
              {{"kind", "asset"},
               {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "resident-image"}})}})},
         {"attachment",
          jsoncons::json::object({{"kind", "point"}, {"slice", interaction_slice}})}})});
    auto package = package_from_document(std::move(document), "resident-room-prediction.json");

    runtime::FlowPredictor predictor(package.project());
    const auto prospective = predictor.predict(runtime::ProspectiveRoomEntryPredictionRoot{
        .source_room = id<core::RoomId>("hall"), .target_room = id<core::RoomId>("tower")});
    CHECK_FALSE(std::ranges::any_of(prospective.entries, [](const auto& entry) {
        const auto* asset =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return asset != nullptr && asset->asset == id<core::AssetId>("resident-image");
    }));

    const runtime::ResidentRoomPredictionRoot resident_root{
        .room = id<core::RoomId>("hall"),
        .actions = {runtime::ResidentActionPredictionCandidate{
            .program =
                core::InteractionRuleProgramRef{id<core::InteractionId>("look"),
                                                id<core::InteractionRuleId>("resident-click")},
            .verb = id<core::VerbId>("look"),
            .binding_count = 1,
            .primary = true}},
        .layouts = {}};
    const auto resident = predictor.predict(resident_root);
    const auto resident_entry = std::ranges::find_if(resident.entries, [](const auto& entry) {
        const auto* asset =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return asset != nullptr && asset->asset == id<core::AssetId>("resident-image");
    });
    REQUIRE(resident_entry != resident.entries.end());
    CHECK(resident_entry->confidence == runtime::FlowPredictionConfidence::Alternative);
    CHECK(resident_entry->provenance.root_kind ==
          runtime::FlowPredictionRootKind::ResidentRoomContext);
    CHECK(resident_entry->provenance.room == id<core::RoomId>("hall"));
    CHECK(std::ranges::any_of(resident.entries, [](const auto& entry) {
        const auto* asset =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return asset != nullptr && asset->asset == id<core::AssetId>("resident-image") &&
               entry.provenance.supplemental_hint_id == "resident-click-hint";
    }));

    const auto generation = fixture.manager.source_generation_on_owner();
    const auto dependency_index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    const auto resident_plan = assets::resolve_flow_prediction(dependency_index, resident);
    const auto resident_candidate =
        std::ranges::find_if(resident_plan.candidates, [](const auto& candidate) {
            const auto* texture =
                std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
            return texture != nullptr && texture->path == "project:/assets/images/resident.png";
        });
    REQUIRE(resident_candidate != resident_plan.candidates.end());
    CHECK(resident_candidate->prediction == assets::PrefetchPredictionKind::PossibleNext);

    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(155);
    snapshot.mode = core::PresentationRuntimeMode::Room;
    snapshot.current_room = id<core::RoomId>("hall");
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));
    CHECK(
        std::ranges::find(fixture.recorder.calls, "texture:project:/assets/images/resident.png") ==
        fixture.recorder.calls.end());

    const auto before_resident = gate.active_prefetch_generation_on_owner();
    CHECK(gate.update_resident_room_prediction_on_owner(&resident_root).empty());
    const auto after_resident = gate.active_prefetch_generation_on_owner();
    REQUIRE(after_resident);
    CHECK(after_resident != before_resident);
    CHECK(
        std::ranges::find(fixture.recorder.calls, "texture:project:/assets/images/resident.png") !=
        fixture.recorder.calls.end());
    CHECK(gate.update_resident_room_prediction_on_owner(&resident_root).empty());
    CHECK(gate.active_prefetch_generation_on_owner() == after_resident);

    fixture.run_until_idle();
    gate.clear_package_on_owner();
}

TEST_CASE("mandatory publication remains correct when Flow Prediction metadata is unavailable",
          "[assets][flow-prediction][mandatory-assets][structured-prefetch]")
{
    PlannerFixture fixture;
    auto document = read_compiled_project_golden("scene-program");

    SECTION("prediction metadata is disabled") { document.erase("flowPrediction"); }
    SECTION("prediction metadata degrades at an invalid successor")
    {
        REQUIRE(document.contains("flowPrediction"));
        document["flowPrediction"]["slices"][1]["control"]["successor"] = 999999;
    }
    SECTION("malformed prediction metadata degrades without invalidating gameplay")
    {
        REQUIRE(document.contains("flowPrediction"));
        document["flowPrediction"]["slices"] = "not-an-array";
    }

    auto package = package_from_document(std::move(document), "scene-program-no-prediction.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
    CHECK(fixture.recorder.calls.empty());

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(150);
    snapshot.mode = core::PresentationRuntimeMode::Ended;
    mount_image_stage(snapshot, "image-main");
    REQUIRE(gate.begin_on_owner(snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    CHECK(fixture.recorder.calls ==
          std::vector<std::string>{"font:font-main", "texture:project:/assets/images/main.png"});
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));
    CHECK(fixture.manager.has_published_leases_on_owner());
    gate.clear_package_on_owner();
}

TEST_CASE("mandatory package binding rejects a stale source generation",
          "[assets][structured-prefetch][mandatory-assets][source-generation]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    const auto stale_generation = fixture.manager.source_generation_on_owner();
    fixture.manager.mount("project", std::make_shared<assets::MemoryAssetSource>());
    REQUIRE(fixture.manager.source_generation_on_owner() != stale_generation);

    assets::MandatoryAssetGate gate(fixture.manager);
    const auto bound = gate.bind_package_on_owner(package, "glsl-330", stale_generation);
    REQUIRE_FALSE(bound);
    CHECK(bound.error().code == "assets.mandatory_gate_stale_source_generation");
}

TEST_CASE("mandatory gate rebuilds generation-scoped dependency keys after project source refresh",
          "[assets][structured-prefetch][mandatory-assets][source-generation]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    const auto bound_generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", bound_generation));

    fixture.manager.mount("project", std::make_shared<assets::MemoryAssetSource>());
    const auto refreshed_generation = fixture.manager.source_generation_on_owner();
    REQUIRE(refreshed_generation != bound_generation);

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(10);
    snapshot.mode = core::PresentationRuntimeMode::Room;
    snapshot.current_room = id<core::RoomId>("start");
    mount_image_stage(snapshot, "image-current");

    const auto begun = gate.begin_on_owner(snapshot);
    REQUIRE(begun.disposition == assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    const auto ready = gate.poll_on_owner();
    REQUIRE(ready.disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);

    const assets::TextureAssetRequest background{
        .path = "project:/assets/images/current.png",
        .sampler = MaterialTextureSampler::ClampLinear,
    };
    CHECK(fixture.manager.leased_texture_on_owner(background) != nullptr);
    REQUIRE(transaction->commit_on_owner(false));
    CHECK(fixture.manager.leased_texture_on_owner(background) != nullptr);
    gate.clear_package_on_owner();
}

TEST_CASE("Flow prediction resolves semantic dependencies against the current source generation",
          "[assets][structured-prefetch][flow-prediction][source-generation]")
{
    auto package =
        package_from_document(read_compiled_project_golden("scene-program"), "scene-program.json");
    const auto projection = runtime::FlowPredictor(package.project())
                                .predict(core::compiled::Entrypoint{id<core::SceneId>("opening")});
    REQUIRE(projection.diagnostics.empty());

    const assets::AssetSourceGeneration first_generation{41};
    const assets::AssetSourceGeneration second_generation{42};
    const auto first_index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", first_generation);
    const auto second_index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", second_generation);
    const auto first_plan = assets::resolve_flow_prediction(first_index, projection);
    const auto second_plan = assets::resolve_flow_prediction(second_index, projection);
    REQUIRE(first_plan.diagnostics.empty());
    REQUIRE(second_plan.diagnostics.empty());

    const auto find_main = [](const assets::PrefetchPlan& plan) {
        return std::ranges::find_if(plan.candidates, [](const auto& candidate) {
            const auto* texture =
                std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
            return texture != nullptr && texture->path == "project:/assets/images/main.png";
        });
    };
    const auto first = find_main(first_plan);
    const auto second = find_main(second_plan);
    REQUIRE(first != first_plan.candidates.end());
    REQUIRE(second != second_plan.candidates.end());
    CHECK(first->descriptor.cache_key.stable_identity ==
          second->descriptor.cache_key.stable_identity);
    CHECK(first->descriptor.cache_key.source_generation == first_generation);
    CHECK(second->descriptor.cache_key.source_generation == second_generation);
}

TEST_CASE("mandatory gate restarts pending requests after a project source refresh",
          "[assets][structured-prefetch][mandatory-assets][source-generation]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    auto project_source = std::make_shared<assets::MemoryAssetSource>();
    fixture.manager.mount("project", project_source);
    const auto initial_generation = fixture.manager.source_generation_on_owner();

    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", initial_generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(31);
    snapshot.mode = core::PresentationRuntimeMode::Room;
    snapshot.current_room = id<core::RoomId>("start");
    mount_image_stage(snapshot, "image-current");

    const auto begun = gate.begin_on_owner(snapshot);
    REQUIRE(begun.disposition == assets::MandatoryAssetGateDisposition::Pending);

    auto refreshed = fixture.manager.refresh_namespace_on_owner("project");
    REQUIRE(refreshed);
    const auto refreshed_generation = *refreshed.value_if();
    REQUIRE(refreshed_generation != initial_generation);

    const auto restarted = gate.poll_on_owner();
    REQUIRE(restarted.disposition == assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    const auto ready = gate.poll_on_owner();
    REQUIRE(ready.disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);

    const assets::TextureAssetRequest request{
        .path = "project:/assets/images/current.png",
        .sampler = MaterialTextureSampler::ClampLinear,
    };
    REQUIRE(fixture.manager.leased_texture_on_owner(request) != nullptr);
    REQUIRE(transaction->commit_on_owner(false));
    REQUIRE(fixture.manager.leased_texture_on_owner(request) != nullptr);
    gate.clear_package_on_owner();
}

TEST_CASE(
    "runtime prefetch generation advances only after a current publication transaction commits",
    "[assets][structured-prefetch][mandatory-assets][transaction][source-generation]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(41);
    snapshot.mode = core::PresentationRuntimeMode::Room;
    snapshot.current_room = id<core::RoomId>("start");
    mount_image_stage(snapshot, "image-current");

    REQUIRE(gate.begin_on_owner(snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto stale_transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(stale_transaction);
    CHECK_FALSE(gate.active_prefetch_generation_on_owner());

    fixture.manager.mount("project", std::make_shared<assets::MemoryAssetSource>());
    REQUIRE(fixture.manager.source_generation_on_owner() != generation);
    auto stale_commit = stale_transaction->commit_on_owner(false);
    REQUIRE_FALSE(stale_commit);
    CHECK(stale_commit.error().code == "assets.mandatory_publication_stale_source_generation");
    CHECK_FALSE(gate.active_prefetch_generation_on_owner());
    CHECK_FALSE(fixture.manager.has_published_leases_on_owner());

    REQUIRE(gate.begin_on_owner(snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto current_transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(current_transaction);
    REQUIRE(current_transaction->commit_on_owner(false));
    CHECK(gate.active_prefetch_generation_on_owner().has_value());
    CHECK(fixture.manager.has_published_leases_on_owner());
    const auto committed_generation = gate.active_prefetch_generation_on_owner();
    snapshot.revision = core::PresentationSnapshotRevision::from_number(42);
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto equivalent_transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(equivalent_transaction);
    REQUIRE(equivalent_transaction->commit_on_owner(false));
    CHECK(gate.active_prefetch_generation_on_owner() == committed_generation);
    gate.clear_package_on_owner();
}

TEST_CASE(
    "structured lease lookup uses the ready lease cache key rather than stale descriptor metadata",
    "[assets][structured-prefetch][mandatory-assets][source-generation]")
{
    PlannerFixture fixture;
    const assets::TextureAssetRequest request{
        .path = "project:/assets/images/current.png",
        .sampler = MaterialTextureSampler::ClampLinear,
    };
    const auto descriptor_generation = fixture.manager.source_generation_on_owner();
    const auto stale_descriptor = descriptor(request, descriptor_generation);

    fixture.manager.mount("project", std::make_shared<assets::MemoryAssetSource>());
    const auto request_generation = fixture.manager.source_generation_on_owner();
    REQUIRE(request_generation != descriptor_generation);

    assets::MandatoryAssetRequestGroup group(
        fixture.manager, {stale_descriptor},
        {.reason = assets::AssetRequestReason::Demand, .show_overlay_immediately = true});
    fixture.run_until_idle();
    group.poll_on_owner();
    REQUIRE(group.state_on_owner() == assets::MandatoryAssetGroupState::Ready);
    auto leases = group.take_ready_leases_on_owner();
    REQUIRE(leases);

    const auto current_key = assets::make_texture_cache_key(request, request_generation);
    REQUIRE(leases->find_texture(current_key) != nullptr);
    CHECK(leases->find_texture(stale_descriptor.cache_key) == nullptr);

    assets::MandatoryPublicationScope publication(fixture.manager,
                                                  assets::AssetLeaseLookupScope::Runtime);
    auto transaction =
        publication.begin_transaction_on_owner(std::move(*leases), request_generation);
    CHECK(fixture.manager.leased_texture_on_owner(request) != nullptr);
    transaction.rollback_on_owner();
}

TEST_CASE("Flow-predicted Room hotspot mask is ready for later mandatory Demand",
          "[assets][structured-prefetch][flow-prediction][hotspot-mask]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    runtime::FlowPredictionProjection projection;
    projection.entries.push_back(
        {.dependency =
             core::compiled::FlowPredictionRoomDependency{.room = id<core::RoomId>("hall")},
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::FlowExecution}});
    const auto plan = assets::resolve_flow_prediction(index, projection);
    const auto mask =
        std::find_if(plan.candidates.begin(), plan.candidates.end(), [](const auto& candidate) {
            const auto* request =
                std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
            return request && request->path == "project:/assets/images/main.png" &&
                   request->region_highlight == core::InputRegionMaskSelection{
                                                    core::InputMaskMode::Alpha, .5f, std::nullopt};
        });
    REQUIRE(mask != plan.candidates.end());

    assets::PrefetchPlanner planner(fixture.manager);
    const auto report = planner.replace_generation_on_owner(plan);
    REQUIRE(report);
    fixture.run_until_idle();
    const auto loads = [&] {
        return std::ranges::count_if(fixture.textures.requests, [&](const auto& request) {
            return assets::make_texture_cache_key(request, generation) ==
                   mask->descriptor.cache_key;
        });
    };
    CHECK(loads() == 1);

    const auto prepared_steps = fixture.recorder.preparation_steps;
    assets::MandatoryAssetRequestGroup mandatory(
        fixture.manager, {mask->descriptor},
        {.reason = assets::AssetRequestReason::Demand, .show_overlay_immediately = true});
    mandatory.poll_on_owner();
    CHECK(mandatory.state_on_owner() == assets::MandatoryAssetGroupState::Ready);
    auto leases = mandatory.take_ready_leases_on_owner();
    REQUIRE(leases);
    CHECK(leases->find_texture(mask->descriptor.cache_key) != nullptr);
    // The loader may create a task eagerly even for a cache hit. No second
    // preparation step may execute, and mandatory Demand must be immediately ready.
    fixture.run_until_idle();
    CHECK(fixture.recorder.preparation_steps == prepared_steps);
}

TEST_CASE("mandatory gate advances speculative Scene prediction from the live execution position",
          "[assets][flow-prediction][mandatory-assets][structured-prefetch][scene]")
{
    PlannerFixture fixture;
    auto document = scene_prediction_test_document();
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    for (auto& scene : document["definitions"]["scenes"].array_range()) {
        if (scene["id"] == "prediction-horizon") {
            scene["terminal"] = jsoncons::json::object(
                {{"kind", "continue-scene"},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                 {"inputs", jsoncons::json::array()}});
            break;
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "prediction-horizon"}})}});
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        if (slice["point"]["kind"] == "scene-entry" &&
            slice["point"]["scene"]["id"] == "prediction-horizon") {
            slice["control"]["successor"] = nullptr;
            break;
        }
    }
    auto package = package_from_document(std::move(document), "scene-prediction-test.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(152);
    snapshot.mode = core::PresentationRuntimeMode::Flow;
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/image-prediction-parent-stage.png") !=
          fixture.recorder.calls.end());
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/image-prediction-after-short.png") ==
          fixture.recorder.calls.end());
    const auto entry_generation = gate.active_prefetch_generation_on_owner();
    REQUIRE(entry_generation);

    runtime::ActiveScenePredictionRoot root{
        .scene = id<core::SceneId>("prediction-horizon"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("after-short"),
                                             core::SceneStepReady{}, true}};
    const auto diagnostics = gate.update_active_scene_prediction_on_owner(&root);
    CHECK(diagnostics.empty());
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/image-prediction-after-short.png") !=
          fixture.recorder.calls.end());
    REQUIRE(gate.active_prefetch_generation_on_owner());
    CHECK(*gate.active_prefetch_generation_on_owner() != *entry_generation);
    const auto live_generation = gate.active_prefetch_generation_on_owner();
    REQUIRE(live_generation);
    CHECK(gate.update_active_scene_prediction_on_owner(&root).empty());
    CHECK(gate.active_prefetch_generation_on_owner() == live_generation);

    gate.clear_package_on_owner();
}

TEST_CASE("mandatory gate includes live detached Flow positions in the speculative plan",
          "[assets][flow-prediction][mandatory-assets][structured-prefetch][detached]")
{
    PrefetchGenerationCaptureSink sink;
    PlannerFixture fixture(&sink);
    auto document = scene_prediction_test_document();
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    for (auto& scene : document["definitions"]["scenes"].array_range()) {
        if (scene["id"] == "prediction-horizon") {
            scene["terminal"] = jsoncons::json::object(
                {{"kind", "continue-scene"},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                 {"inputs", jsoncons::json::array()}});
            break;
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "prediction-horizon"}})}});
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        if (slice["point"]["kind"] == "scene-entry" &&
            slice["point"]["scene"]["id"] == "prediction-horizon") {
            slice["control"]["successor"] = nullptr;
            break;
        }
    }

    auto package = package_from_document(std::move(document), "detached-live-prediction.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(154);
    snapshot.mode = core::PresentationRuntimeMode::Flow;
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    runtime::ActiveScenePredictionRoot foreground{
        .scene = id<core::SceneId>("prediction-horizon"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("after-short"),
                                             core::SceneStepReady{}, true}};
    runtime::FlowPredictionContext context;
    context.detached_scenes.push_back({.scene = id<core::SceneId>("prediction-detached"),
                                       .position = core::SceneFramePosition{}});
    context.detached_suspended_scenes.push_back(
        {.scene = id<core::SceneId>("prediction-horizon"),
         .position = core::SceneFramePosition{id<core::SceneStepId>("caller-after"),
                                              core::SceneStepReady{}, true}});
    CHECK(gate.update_active_scene_prediction_on_owner(&foreground, context).empty());
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/image-prediction-after-short.png") !=
          fixture.recorder.calls.end());
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/image-prediction-detached-stage.png") !=
          fixture.recorder.calls.end());
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/image-prediction-detached-deep.png") !=
          fixture.recorder.calls.end());
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/image-prediction-caller-after.png") !=
          fixture.recorder.calls.end());
    const auto with_detached = gate.active_prefetch_generation_on_owner();
    REQUIRE(with_detached);
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    REQUIRE_FALSE(sink.generations.empty());
    const auto& detached_generation = sink.generations.back();
    const auto detached_plan =
        std::ranges::find_if(detached_generation.prediction_plan, [](const auto& entry) {
            return std::ranges::any_of(entry.provenance, [](const auto& provenance) {
                return provenance.root == core::AssetProfilerPredictionRoot::DetachedFlowExecution;
            });
        });
    REQUIRE(detached_plan != detached_generation.prediction_plan.end());
    CHECK(std::ranges::any_of(detached_plan->provenance, [](const auto& provenance) {
        return provenance.root == core::AssetProfilerPredictionRoot::DetachedFlowExecution;
    }));
    const auto detached_current_plan =
        std::ranges::find_if(detached_generation.prediction_plan, [](const auto& entry) {
            return entry.cache_key.stable_identity.find("image-prediction-detached-stage.png") !=
                   std::string::npos;
        });
    const auto detached_deep_plan =
        std::ranges::find_if(detached_generation.prediction_plan, [](const auto& entry) {
            return entry.cache_key.stable_identity.find("image-prediction-detached-deep.png") !=
                   std::string::npos;
        });
    const auto detached_caller_plan =
        std::ranges::find_if(detached_generation.prediction_plan, [](const auto& entry) {
            return entry.cache_key.stable_identity.find("image-prediction-caller-after.png") !=
                   std::string::npos;
        });
    REQUIRE(detached_current_plan != detached_generation.prediction_plan.end());
    REQUIRE(detached_deep_plan != detached_generation.prediction_plan.end());
    REQUIRE(detached_caller_plan != detached_generation.prediction_plan.end());
    CHECK(detached_current_plan->prediction == core::PrefetchPredictionKind::ExpectedNext);
    CHECK(detached_deep_plan->prediction == core::PrefetchPredictionKind::PossibleNext);
    CHECK(detached_deep_plan->execution_distance >= detached_current_plan->execution_distance + 2);
    CHECK(detached_caller_plan->prediction == core::PrefetchPredictionKind::PossibleNext);
    CHECK(detached_caller_plan->execution_distance >=
          detached_current_plan->execution_distance + 3);
    CHECK(std::ranges::any_of(detached_caller_plan->provenance, [](const auto& provenance) {
        return provenance.root == core::AssetProfilerPredictionRoot::DetachedFlowExecution;
    }));
#endif

    // Publishing the same detached semantic frontier again is a no-op; its runtime bookkeeping
    // does not create a second speculative generation.
    CHECK(gate.update_active_scene_prediction_on_owner(&foreground, context).empty());
    CHECK(gate.active_prefetch_generation_on_owner() == with_detached);

    context.detached_scenes.clear();
    context.detached_suspended_scenes.clear();
    CHECK(gate.update_active_scene_prediction_on_owner(&foreground, context).empty());
    REQUIRE(gate.active_prefetch_generation_on_owner());
    CHECK(gate.active_prefetch_generation_on_owner() != with_detached);

    gate.clear_package_on_owner();
}

TEST_CASE(
    "mandatory gate consumes context-only active Room transition prediction",
    "[assets][flow-prediction][mandatory-assets][structured-prefetch][active][room-lifecycle]")
{
    PlannerFixture fixture;
    auto document = read_compiled_project_golden("scene-program");
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-entry" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "opening") {
            slice["dependencyGroups"] = jsoncons::json::array();
            slice["control"]["successor"] = nullptr;
        } else if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                       "room-lifecycle" &&
                   noveltea::core::json_access::value_or(point["room"], "id", std::string("")) ==
                       "tower" &&
                   noveltea::core::json_access::value_or(point, "stage", std::string("")) ==
                       "after-enter") {
            slice["program"] = jsoncons::json::array({jsoncons::json::object(
                {{"commandId", "active-dialogue"},
                 {"kind", "call-dialogue"},
                 {"dialogue",
                  jsoncons::json::object({{"kind", "dialogue"}, {"id", "arrival"}})}})});
        }
    }

    auto package = package_from_document(std::move(document), "active-room-gate.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(155);
    snapshot.mode = core::PresentationRuntimeMode::Flow;
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    runtime::FlowPredictionContext context;
    context.active_room_transition = runtime::ActiveRoomTransitionPredictionRoot{
        .source_room = id<core::RoomId>("hall"),
        .target_room = id<core::RoomId>("tower"),
        .source_exit = id<core::RoomExitId>("east-exit"),
        .stage = core::RoomTransitionStage::AfterEnter,
        .command_id = id<core::InteractionInstructionId>("active-dialogue")};
    CHECK(gate.update_active_scene_prediction_on_owner(nullptr, context).empty());
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/arrival-dialogue.png") !=
          fixture.recorder.calls.end());
    const auto active_generation = gate.active_prefetch_generation_on_owner();
    REQUIRE(active_generation);

    CHECK(gate.update_active_scene_prediction_on_owner(nullptr, context).empty());
    CHECK(gate.active_prefetch_generation_on_owner() == active_generation);

    gate.clear_package_on_owner();
}

TEST_CASE(
    "mandatory gate combines committed target Room speculation with active transition continuation",
    "[assets][flow-prediction][mandatory-assets][structured-prefetch][resident-room][room-"
    "lifecycle]")
{
    PlannerFixture fixture;
    auto document = read_compiled_project_golden("scene-program");
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                {"height", 64},
                                {"id", "resident-image"},
                                {"kind", "image"},
                                {"path", "assets/images/resident.png"},
                                {"sampling", "linear"},
                                {"width", 64}}));
    const auto dependency_group = document["flowPrediction"]["dependencyGroups"].size();
    document["flowPrediction"]["dependencyGroups"].push_back(
        jsoncons::json::array({jsoncons::json::object(
            {{"kind", "asset"},
             {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "resident-image"}})}})}));
    const auto interaction_slice = document["flowPrediction"]["slices"].size();
    document["flowPrediction"]["slices"].push_back(jsoncons::json::object(
        {{"conditionFalseSuccessor", nullptr},
         {"control", jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}})},
         {"dependencyGroups", jsoncons::json::array({jsoncons::json(dependency_group)})},
         {"frontier", "normal"},
         {"point",
          jsoncons::json::object(
              {{"kind", "interaction-rule"},
               {"interaction", jsoncons::json::object({{"kind", "interaction"}, {"id", "look"}})},
               {"ruleId", "resident-click"}})},
         {"program", jsoncons::json::array()}}));
    document["flowPrediction"]["supplementalHints"].push_back(jsoncons::json::object(
        {{"id", "resident-click-hint"},
         {"target",
          jsoncons::json::object(
              {{"kind", "asset"},
               {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "resident-image"}})}})},
         {"attachment",
          jsoncons::json::object({{"kind", "point"}, {"slice", interaction_slice}})}}));
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "room-lifecycle" &&
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) ==
                "tower" &&
            noveltea::core::json_access::value_or(point, "stage", std::string("")) ==
                "after-enter") {
            slice["program"] = jsoncons::json::array({jsoncons::json::object(
                {{"commandId", "active-dialogue"},
                 {"kind", "call-dialogue"},
                 {"dialogue",
                  jsoncons::json::object({{"kind", "dialogue"}, {"id", "arrival"}})}})});
        }
    }

    auto package =
        package_from_document(std::move(document), "committed-room-transition-gate.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(156);
    snapshot.mode = core::PresentationRuntimeMode::Room;
    snapshot.current_room = id<core::RoomId>("tower");
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    runtime::FlowPredictionContext context;
    context.current_room = id<core::RoomId>("tower");
    context.active_room_transition = runtime::ActiveRoomTransitionPredictionRoot{
        .source_room = id<core::RoomId>("hall"),
        .target_room = id<core::RoomId>("tower"),
        .source_exit = id<core::RoomExitId>("east-exit"),
        .stage = core::RoomTransitionStage::CommitRoomSwitch,
        .awaiting_completion = true};
    context.prospective_room_entries.push_back(runtime::ProspectiveRoomEntryPredictionRoot{
        .source_room = id<core::RoomId>("tower"), .target_room = id<core::RoomId>("hall")});
    const runtime::ResidentRoomPredictionRoot resident_root{
        .room = id<core::RoomId>("tower"),
        .actions = {runtime::ResidentActionPredictionCandidate{
            .program =
                core::InteractionRuleProgramRef{id<core::InteractionId>("look"),
                                                id<core::InteractionRuleId>("resident-click")},
            .verb = id<core::VerbId>("look"),
            .binding_count = 1,
            .primary = true}},
        .layouts = {}};

    CHECK(gate.update_resident_room_prediction_on_owner(&resident_root, context).empty());
    REQUIRE(gate.active_prefetch_generation_on_owner());
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/assets/images/arrival-dialogue.png") !=
          fixture.recorder.calls.end());
    CHECK(
        std::ranges::find(fixture.recorder.calls, "texture:project:/assets/images/resident.png") !=
        fixture.recorder.calls.end());

    fixture.run_until_idle();
    gate.clear_package_on_owner();
}

TEST_CASE(
    "mandatory gate keeps suspended Room continuation below foreground Flow and refreshes its "
    "cursor",
    "[assets][flow-prediction][mandatory-assets][structured-prefetch][suspended][room-lifecycle]")
{
    PrefetchGenerationCaptureSink sink;
    PlannerFixture fixture(&sink);
    auto document = read_compiled_project_golden("scene-program");
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) == "scene-step" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "opening" &&
            noveltea::core::json_access::value_or(point, "stepId", std::string("")) ==
                "background") {
            slice["control"]["successor"] = nullptr;
        } else if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                       "room-lifecycle" &&
                   noveltea::core::json_access::value_or(point["room"], "id", std::string("")) ==
                       "tower" &&
                   noveltea::core::json_access::value_or(point, "stage", std::string("")) ==
                       "after-enter") {
            slice["program"] = jsoncons::json::array({jsoncons::json::object(
                {{"commandId", "suspended-dialogue"},
                 {"kind", "call-dialogue"},
                 {"dialogue",
                  jsoncons::json::object({{"kind", "dialogue"}, {"id", "arrival"}})}})});
        }
    }

    auto package = package_from_document(std::move(document), "suspended-room-gate.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(155);
    snapshot.mode = core::PresentationRuntimeMode::Flow;
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    runtime::ActiveScenePredictionRoot foreground{
        .scene = id<core::SceneId>("opening"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("background"),
                                             core::SceneStepReady{}, true}};
    runtime::FlowPredictionContext context;
    context.suspended_room_transitions.push_back(runtime::ActiveRoomTransitionPredictionRoot{
        .source_room = id<core::RoomId>("hall"),
        .target_room = id<core::RoomId>("tower"),
        .source_exit = id<core::RoomExitId>("east-exit"),
        .stage = core::RoomTransitionStage::AfterEnter,
        .command_id = id<core::InteractionInstructionId>("suspended-dialogue")});
    const auto suspended_projection = runtime::FlowPredictor(package.project())
                                          .predict(context.suspended_room_transitions.front());
    REQUIRE(std::ranges::any_of(suspended_projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-arrival-dialogue");
    }));
    CHECK(gate.update_active_scene_prediction_on_owner(&foreground, context).empty());
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    REQUIRE_FALSE(sink.generations.empty());

    const auto foreground_key = assets::make_texture_cache_key(
        assets::TextureAssetRequest{.path = "project:/assets/images/main.png",
                                    .sampler = MaterialTextureSampler::ClampLinear},
        generation);
    const auto suspended_key = assets::make_texture_cache_key(
        assets::TextureAssetRequest{.path = "project:/assets/images/arrival-dialogue.png",
                                    .sampler = MaterialTextureSampler::ClampLinear},
        generation);
    const auto& with_suspended = sink.generations.back();
    const auto foreground_entry =
        std::ranges::find_if(with_suspended.prediction_plan,
                             [&](const auto& entry) { return entry.cache_key == foreground_key; });
    const auto suspended_entry =
        std::ranges::find_if(with_suspended.prediction_plan,
                             [&](const auto& entry) { return entry.cache_key == suspended_key; });
    REQUIRE(foreground_entry != with_suspended.prediction_plan.end());
    REQUIRE(suspended_entry != with_suspended.prediction_plan.end());
    CHECK(foreground_entry->prediction == core::PrefetchPredictionKind::ExpectedNext);
    CHECK(suspended_entry->prediction == core::PrefetchPredictionKind::PossibleNext);
    const auto first_generation = with_suspended.generation;

    context.suspended_room_transitions.front().command_id.reset();
    CHECK(gate.update_active_scene_prediction_on_owner(&foreground, context).empty());
    REQUIRE(gate.active_prefetch_generation_on_owner());
    CHECK(*gate.active_prefetch_generation_on_owner() != first_generation);
    REQUIRE(sink.generations.size() >= 2);
    CHECK(std::ranges::none_of(sink.generations.back().prediction_plan, [&](const auto& entry) {
        return entry.cache_key == suspended_key;
    }));
#else
    const auto first_generation = gate.active_prefetch_generation_on_owner();
    REQUIRE(first_generation);
    context.suspended_room_transitions.front().command_id.reset();
    CHECK(gate.update_active_scene_prediction_on_owner(&foreground, context).empty());
    REQUIRE(gate.active_prefetch_generation_on_owner());
    CHECK(gate.active_prefetch_generation_on_owner() != first_generation);
#endif

    gate.clear_package_on_owner();
}

TEST_CASE("mandatory gate refreshes the same live prediction root when typed state changes",
          "[assets][flow-prediction][mandatory-assets][structured-prefetch][context]")
{
    PlannerFixture fixture;
    auto document = scene_prediction_test_document();
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    for (auto& scene : document["definitions"]["scenes"].array_range()) {
        if (scene["id"] == "prediction-decision") {
            scene["terminal"] = jsoncons::json::object(
                {{"kind", "continue-scene"},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                 {"inputs", jsoncons::json::array()}});
            break;
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "prediction-decision"}})}});
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        if (slice["point"]["kind"] == "scene-entry" &&
            slice["point"]["scene"]["id"] == "prediction-decision") {
            slice["control"]["successor"] = nullptr;
            break;
        }
    }

    auto package = package_from_document(std::move(document), "prediction-context-gate.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(153);
    snapshot.mode = core::PresentationRuntimeMode::Flow;
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    runtime::ActiveScenePredictionRoot root{
        .scene = id<core::SceneId>("prediction-decision"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("decision-branch"),
                                             core::SceneStepReady{}, true}};
    runtime::FlowPredictionContext selected_context{
        .global_properties = {
            {id<core::PropertyId>("count"), core::RuntimeValue{std::int64_t{3}}}}};
    CHECK(gate.update_active_scene_prediction_on_owner(&root, selected_context).empty());
    const auto selected_generation = gate.active_prefetch_generation_on_owner();
    REQUIRE(selected_generation);
    CHECK(
        std::ranges::find(fixture.recorder.calls,
                          "texture:project:/assets/images/image-prediction-branch-expected.png") !=
        fixture.recorder.calls.end());
    CHECK(std::ranges::find(
              fixture.recorder.calls,
              "texture:project:/assets/images/image-prediction-branch-alternative.png") ==
          fixture.recorder.calls.end());

    runtime::FlowPredictionContext unrelated_context = selected_context;
    unrelated_context.global_properties.push_back(
        {id<core::PropertyId>("unrelated"), core::RuntimeValue{true}});
    CHECK(gate.update_active_scene_prediction_on_owner(&root, unrelated_context).empty());
    CHECK(gate.active_prefetch_generation_on_owner() == selected_generation);

    runtime::FlowPredictionContext widened_context{
        .global_properties = {
            {id<core::PropertyId>("count"), core::RuntimeValue{std::int64_t{0}}}}};
    CHECK(gate.update_active_scene_prediction_on_owner(&root, widened_context).empty());
    REQUIRE(gate.active_prefetch_generation_on_owner());
    CHECK(*gate.active_prefetch_generation_on_owner() != *selected_generation);
    CHECK(std::ranges::find(
              fixture.recorder.calls,
              "texture:project:/assets/images/image-prediction-branch-alternative.png") !=
          fixture.recorder.calls.end());

    gate.clear_package_on_owner();
}

TEST_CASE("mandatory gate ignores Dialogue reveal microstate when reconciling prediction",
          "[assets][flow-prediction][mandatory-assets][structured-prefetch][dialogue]")
{
    PlannerFixture fixture;
    auto document = dialogue_prediction_test_document();
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}});
    auto package = package_from_document(std::move(document), "dialogue-prediction-gate.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(153);
    snapshot.mode = core::PresentationRuntimeMode::Flow;
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    runtime::ActiveDialoguePredictionRoot root{
        .dialogue = id<core::DialogueId>("intro"),
        .position = core::DialogueFramePosition{
            id<core::DialogueBlockId>("start"), id<core::DialogueSegmentId>("localized-line"),
            std::nullopt, core::DialogueFramePosition::Stage::PresentSegment, 0, false, 0, 1}};
    CHECK(gate.update_active_dialogue_prediction_on_owner(&root).empty());
    const auto live_generation = gate.active_prefetch_generation_on_owner();
    REQUIRE(live_generation);

    root.position.reveal_progress = 0.4;
    CHECK(gate.update_active_dialogue_prediction_on_owner(&root).empty());
    CHECK(gate.active_prefetch_generation_on_owner() == live_generation);

    gate.clear_package_on_owner();
}

#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
TEST_CASE("mandatory gate publishes bucket-aware prefetch generation reports",
          "[assets][structured-prefetch][mandatory-assets][profiler]")
{
    PrefetchGenerationCaptureSink sink;
    PlannerFixture fixture(&sink);
    auto package = collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(23);
    snapshot.mode = core::PresentationRuntimeMode::Ended;
    snapshot.current_room = id<core::RoomId>("start");
    mount_image_stage(snapshot, "image-current");
    auto begun = gate.begin_on_owner(snapshot);
    REQUIRE(begun.disposition == assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    auto ready = gate.poll_on_owner();
    REQUIRE(ready.disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    const auto* current_room = package.project().find_room(id<core::RoomId>("start"));
    REQUIRE(current_room);
    REQUIRE_FALSE(current_room->exits.empty());
    runtime::FlowPredictionContext prediction_context{
        .prospective_room_entries = {runtime::ProspectiveRoomEntryPredictionRoot{
            .source_room = id<core::RoomId>("start"),
            .target_room = current_room->exits.front().target}}};
    CHECK(gate.update_active_scene_prediction_on_owner(nullptr, prediction_context).empty());

    REQUIRE_FALSE(sink.generations.empty());
    const auto& record = sink.generations.back();
    CHECK(record.generation.valid());
    CHECK(record.presentation_revision == snapshot.revision);
    CHECK(record.expected_next_count + record.possible_next_count ==
          record.submitted_entries.size() + record.submission_failures.size());
    CHECK(record.possible_next_count > 0);
    CHECK(record.horizon_outcome ==
          core::AssetProfilerPredictionHorizonOutcome::UsefulFrontierExhausted);
    CHECK(record.prediction_plan.size() == record.expected_next_count + record.possible_next_count);
    CHECK(std::ranges::all_of(record.submitted_entries, [](const auto& entry) {
        return entry.prediction == core::PrefetchPredictionKind::ExpectedNext ||
               entry.prediction == core::PrefetchPredictionKind::PossibleNext;
    }));
    CHECK(gate.active_prefetch_generation_on_owner() == record.generation);

    gate.clear_package_on_owner();
    REQUIRE_FALSE(sink.released.empty());
    CHECK(sink.released.back() == record.generation);
}

TEST_CASE("mandatory gate profiler advances logical Flow generations while retaining shared work",
          "[assets][structured-prefetch][flow-prediction][mandatory-assets][profiler][reconcile]")
{
    PrefetchGenerationCaptureSink sink;
    PlannerFixture fixture(&sink);
    auto document = scene_prediction_test_document();
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    for (auto& scene : document["definitions"]["scenes"].array_range()) {
        if (scene["id"] == "prediction-horizon") {
            scene["terminal"] = jsoncons::json::object(
                {{"kind", "continue-scene"},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                 {"inputs", jsoncons::json::array()}});
            break;
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "prediction-horizon"}})}});

    std::optional<std::size_t> shared_group;
    for (const auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-entry" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "prediction-horizon") {
            REQUIRE(slice["dependencyGroups"].size() == 1);
            shared_group = slice["dependencyGroups"][0].as<std::size_t>();
            break;
        }
    }
    REQUIRE(shared_group);
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) == "scene-step" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "prediction-horizon" &&
            noveltea::core::json_access::value_or(point, "stepId", std::string("")) ==
                "after-short") {
            slice["dependencyGroups"].push_back(*shared_group);
            break;
        }
    }

    auto package = package_from_document(std::move(document), "profiler-reconcile.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(154);
    snapshot.mode = core::PresentationRuntimeMode::Flow;
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));
    REQUIRE(sink.generations.size() == 1);
    const auto entry_generation = sink.generations.front().generation;

    const assets::TextureAssetRequest shared_request{
        .path = "project:/assets/images/image-prediction-parent-stage.png",
        .sampler = MaterialTextureSampler::ClampLinear,
    };
    const auto shared_key = assets::make_texture_cache_key(shared_request, generation);
    REQUIRE(
        std::ranges::find_if(sink.generations.front().submitted_entries, [&](const auto& entry) {
            return entry.cache_key == shared_key;
        }) != sink.generations.front().submitted_entries.end());
    CHECK(std::count(fixture.recorder.calls.begin(), fixture.recorder.calls.end(),
                     "texture:project:/assets/images/image-prediction-parent-stage.png") == 1);

    runtime::ActiveScenePredictionRoot root{
        .scene = id<core::SceneId>("prediction-horizon"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("after-short"),
                                             core::SceneStepReady{}, true}};
    CHECK(gate.update_active_scene_prediction_on_owner(&root).empty());
    REQUIRE(sink.generations.size() == 2);
    REQUIRE(sink.released.size() == 1);
    CHECK(sink.released.front() == entry_generation);
    const auto& replacement = sink.generations.back();
    CHECK(replacement.generation != entry_generation);
    REQUIRE_FALSE(replacement.prediction_plan.empty());
    CHECK(std::ranges::any_of(replacement.prediction_plan, [&](const auto& entry) {
        return entry.cache_key == shared_key && !entry.provenance.empty() &&
               !entry.provenance.front().reason_chain.empty();
    }));
    CHECK(std::ranges::find_if(replacement.submitted_entries, [&](const auto& entry) {
              return entry.cache_key == shared_key;
          }) != replacement.submitted_entries.end());
    CHECK(std::count(fixture.recorder.calls.begin(), fixture.recorder.calls.end(),
                     "texture:project:/assets/images/image-prediction-parent-stage.png") == 1);
    CHECK(gate.active_prefetch_generation_on_owner() == replacement.generation);

    gate.clear_package_on_owner();
    REQUIRE(sink.released.size() == 2);
    CHECK(sink.released.back() == replacement.generation);
}

TEST_CASE("mandatory gate profiler reports planner Warm admission rejection",
          "[assets][structured-prefetch][flow-prediction][mandatory-assets][profiler][budget]")
{
    PrefetchGenerationCaptureSink sink;
    auto budget = generous_budget();
    budget.gpu_bytes = 1;
    budget.warm_gpu_bytes = 1;
    PlannerFixture fixture(&sink, budget);
    auto document = scene_prediction_test_document();
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    for (auto& scene : document["definitions"]["scenes"].array_range()) {
        if (scene["id"] == "prediction-horizon") {
            scene["terminal"] = jsoncons::json::object(
                {{"kind", "continue-scene"},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                 {"inputs", jsoncons::json::array()}});
            break;
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "prediction-horizon"}})}});
    auto package = package_from_document(std::move(document), "profiler-budget.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(155);
    snapshot.mode = core::PresentationRuntimeMode::Flow;
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    REQUIRE(transaction->commit_on_owner(false));

    REQUIRE(sink.generations.size() == 1);
    const auto& record = sink.generations.front();
    CHECK(record.expected_next_count + record.possible_next_count > 0);
    CHECK(record.horizon_outcome ==
          core::AssetProfilerPredictionHorizonOutcome::WarmBudgetExhausted);
    CHECK_FALSE(record.prediction_plan.empty());
    CHECK(record.submitted_entries.empty());
    REQUIRE_FALSE(record.submission_failures.empty());
    CHECK(std::ranges::any_of(record.submission_failures, [](const auto& failure) {
        return failure.diagnostic.code == "assets.prefetch_plan_warm_budget";
    }));
    CHECK(fixture.recorder.calls.empty());

    gate.clear_package_on_owner();
}

TEST_CASE("mandatory wait ownership closes once across rollback replacement and destruction",
          "[assets][structured-prefetch][mandatory-assets][profiler][wait]")
{
    PrefetchGenerationCaptureSink sink;
    PlannerFixture fixture(&sink);
    auto package = collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto snapshot_for = [](std::uint64_t revision) {
        core::RuntimePresentationSnapshot snapshot;
        snapshot.revision = core::PresentationSnapshotRevision::from_number(revision);
        snapshot.mode = core::PresentationRuntimeMode::Ended;
        snapshot.current_room = id<core::RoomId>("start");
        mount_image_stage(snapshot, "image-current");
        return snapshot;
    };

    {
        assets::MandatoryAssetGate gate(fixture.manager);
        REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

        REQUIRE(gate.begin_on_owner(snapshot_for(31)).disposition ==
                assets::MandatoryAssetGateDisposition::Pending);
        REQUIRE(sink.wait_starts.size() == 1);
        gate.cancel_on_owner();
        gate.cancel_on_owner();
        REQUIRE(sink.wait_finishes.size() == 1);
        CHECK(sink.wait_finishes.back().operation == sink.wait_starts[0].operation);
        CHECK(sink.wait_finishes.back().result == core::AssetWaitResult::Canceled);

        REQUIRE(gate.begin_on_owner(snapshot_for(32)).disposition ==
                assets::MandatoryAssetGateDisposition::Pending);
        REQUIRE(sink.wait_starts.size() == 2);
        REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));
        REQUIRE(sink.wait_finishes.size() == 2);
        CHECK(sink.wait_finishes.back().operation == sink.wait_starts[1].operation);
        CHECK(sink.wait_finishes.back().result == core::AssetWaitResult::Canceled);

        REQUIRE(gate.begin_on_owner(snapshot_for(33)).disposition ==
                assets::MandatoryAssetGateDisposition::Pending);
        REQUIRE(sink.wait_starts.size() == 3);
    }
    REQUIRE(sink.wait_finishes.size() == 3);
    CHECK(sink.wait_finishes.back().operation == sink.wait_starts[2].operation);
    CHECK(sink.wait_finishes.back().result == core::AssetWaitResult::Canceled);

    const auto standalone = descriptor(
        assets::TextureAssetRequest{.path = "project:/textures/shutdown-wait.png"}, generation);
    {
        assets::MandatoryAssetRequestGroup group(fixture.manager, {standalone});
        group.poll_on_owner();
        REQUIRE(group.state_on_owner() == assets::MandatoryAssetGroupState::Pending);
        REQUIRE(sink.wait_starts.size() == 4);
    }
    REQUIRE(sink.wait_finishes.size() == 4);
    CHECK(sink.wait_finishes.back().operation == sink.wait_starts[3].operation);
    CHECK(sink.wait_finishes.back().result == core::AssetWaitResult::Canceled);

    const auto replaced = descriptor(
        assets::TextureAssetRequest{.path = "project:/textures/replaced-wait.png"}, generation);
    const auto replacing = descriptor(
        assets::TextureAssetRequest{.path = "project:/textures/replacing-wait.png"}, generation);
    {
        assets::MandatoryAssetRequestGroup target(fixture.manager, {replaced});
        target.poll_on_owner();
        assets::MandatoryAssetRequestGroup source(fixture.manager, {replacing});
        source.poll_on_owner();
        REQUIRE(sink.wait_starts.size() == 6);
        target = std::move(source);
        REQUIRE(sink.wait_finishes.size() == 5);
        CHECK(sink.wait_finishes.back().operation == sink.wait_starts[4].operation);
        CHECK(sink.wait_finishes.back().result == core::AssetWaitResult::Canceled);
    }
    REQUIRE(sink.wait_finishes.size() == 6);
    CHECK(sink.wait_finishes.back().operation == sink.wait_starts[5].operation);
    CHECK(sink.wait_finishes.back().result == core::AssetWaitResult::Canceled);
    CHECK(std::ranges::all_of(sink.wait_starts, [](const auto& wait) {
        return wait.operation.valid() && !wait.waiting_requests.empty();
    }));
}
#endif

TEST_CASE("prefetch planner dispatches ranked Flow candidates deterministically",
          "[assets][structured-prefetch][flow-prediction]")
{
    PlannerFixture fixture;
    assets::PrefetchPlanner planner(fixture.manager);
    const auto generation = fixture.manager.source_generation_on_owner();

    const auto font = descriptor(
        assets::FontAssetRequest{.alias = "body", .source_path = std::nullopt}, generation);
    const auto texture =
        descriptor(assets::TextureAssetRequest{.path = "project:/textures/direct.png"}, generation);
    const auto shader = descriptor(shader_request("direct-material"), generation);
    const auto material =
        descriptor(assets::MaterialAssetRequest{.id = "adjacent-material"}, generation);
    const auto audio = descriptor(assets::AudioAssetRequest{.path = "project:/audio/adjacent.ogg",
                                                            .mode = AudioLoadMode::Stream,
                                                            .kind = AudioClipKind::Music},
                                  generation);

    assets::PrefetchPlan plan;
    const auto add = [&](const assets::StructuredAssetRequestDescriptor& descriptor,
                         assets::PrefetchPredictionKind prediction, std::size_t order) {
        plan.candidates.push_back(
            {.descriptor = descriptor, .prediction = prediction, .execution_order = order});
    };
    add(font, assets::PrefetchPredictionKind::ExpectedNext, 0);
    add(texture, assets::PrefetchPredictionKind::ExpectedNext, 1);
    add(texture, assets::PrefetchPredictionKind::ExpectedNext, 1);
    add(shader, assets::PrefetchPredictionKind::ExpectedNext, 2);
    add(material, assets::PrefetchPredictionKind::PossibleNext, 3);
    add(font, assets::PrefetchPredictionKind::PossibleNext, 4);
    add(audio, assets::PrefetchPredictionKind::PossibleNext, 5);
    auto submitted = planner.replace_generation_on_owner(plan);
    REQUIRE(submitted);
    CHECK(submitted.value().expected_submitted == 3);
    CHECK(submitted.value().possible_submitted == 2);
    CHECK(submitted.value().failures.empty());
    CHECK(planner.retained_ticket_count_on_owner() == 5);
    CHECK(fixture.recorder.calls ==
          std::vector<std::string>{"font:body", "texture:project:/textures/direct.png",
                                   "shader:direct-material", "audio:project:/audio/adjacent.ogg",
                                   "material:adjacent-material"});
    fixture.run_until_idle();
    planner.clear_on_owner();
}

TEST_CASE("compiled Flow Prediction Index drives semantic prediction into real prefetch",
          "[assets][structured-prefetch][flow-prediction]")
{
    PlannerFixture fixture;
    auto package =
        package_from_document(read_compiled_project_golden("scene-program"), "scene-program.json");
    REQUIRE(package.project().flow_prediction().has_value());

    runtime::FlowPredictor predictor(package.project());
    const auto projection =
        predictor.predict(core::compiled::Entrypoint{id<core::SceneId>("opening")});
    REQUIRE(projection.diagnostics.empty());
    const auto predicted_main = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr && dependency->asset == id<core::AssetId>("image-main");
    });
    REQUIRE(predicted_main != projection.entries.end());
    CHECK(predicted_main->execution_distance == 1);

    const auto generation = fixture.manager.source_generation_on_owner();
    const auto dependency_index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    const auto plan = assets::resolve_flow_prediction(dependency_index, projection);
    REQUIRE(plan.diagnostics.empty());
    const auto planned_main = std::ranges::find_if(plan.candidates, [](const auto& candidate) {
        const auto* texture =
            std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
        return texture != nullptr && texture->path == "project:/assets/images/main.png";
    });
    REQUIRE(planned_main != plan.candidates.end());
    CHECK(planned_main->execution_distance == 0);

    assets::PrefetchPlanner planner(fixture.manager);
    const auto submitted = planner.replace_generation_on_owner(plan);
    REQUIRE(submitted);
    CHECK(submitted.value().expected_submitted >= 1);
    CHECK(submitted.value().possible_submitted >= 1);
    CHECK(submitted.value().failures.empty());
    CHECK(std::ranges::find(fixture.recorder.calls, "texture:project:/assets/images/main.png") !=
          fixture.recorder.calls.end());
    std::vector<std::string> main_texture_keys;
    for (const auto& candidate : plan.candidates) {
        const auto* texture =
            std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
        if (texture != nullptr && texture->path == "project:/assets/images/main.png")
            main_texture_keys.push_back(candidate.descriptor.cache_key.stable_identity);
    }
    CHECK(std::set(main_texture_keys.begin(), main_texture_keys.end()).size() ==
          main_texture_keys.size());
    CHECK(std::ranges::count(fixture.recorder.calls, "texture:project:/assets/images/main.png") ==
          main_texture_keys.size());
    fixture.run_until_idle();
    planner.clear_on_owner();
}

TEST_CASE(
    "supplemental prefetch hints enter ordinary Flow prediction and preserve authored provenance",
    "[assets][structured-prefetch][flow-prediction][prefetch-hint]")
{
    PlannerFixture fixture;
    auto document = read_compiled_project_golden("scene-program");
    document["flowPrediction"]["supplementalHints"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "opening-image"},
              {"target",
               jsoncons::json::object(
                   {{"kind", "asset"},
                    {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})},
              {"attachment", jsoncons::json::object({{"kind", "point"}, {"slice", 3}})}}),
         jsoncons::json::object(
             {{"id", "opening-closing-scene"},
              {"target",
               jsoncons::json::object(
                   {{"kind", "scene"},
                    {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})}})},
              {"attachment", jsoncons::json::object({{"kind", "point"}, {"slice", 3}})}})});
    auto package = package_from_document(document, "scene-program-with-hints.json");

    runtime::FlowPredictor predictor(package.project());
    const auto projection =
        predictor.predict(core::compiled::Entrypoint{id<core::SceneId>("opening")});
    REQUIRE(projection.diagnostics.empty());

    const auto direct = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr && dependency->asset == id<core::AssetId>("image-main") &&
               entry.provenance.supplemental_hint_id == "opening-image";
    });
    REQUIRE(direct != projection.entries.end());
    CHECK(direct->execution_distance == 0);
    CHECK(direct->confidence == runtime::FlowPredictionConfidence::Expected);

    const auto semantic = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr && dependency->asset == id<core::AssetId>("image-main") &&
               entry.provenance.supplemental_hint_id == "opening-closing-scene";
    });
    REQUIRE(semantic != projection.entries.end());
    CHECK(semantic->execution_distance == 0);
    CHECK_FALSE(semantic->provenance.points.empty());

    const auto dependency_index = assets::StructuredAssetDependencyIndex::build(
        package, "glsl-330", fixture.manager.source_generation_on_owner());
    const auto plan = assets::resolve_flow_prediction(dependency_index, projection);
    REQUIRE(plan.diagnostics.empty());
    const auto merged = std::ranges::find_if(plan.candidates, [](const auto& candidate) {
        const auto* texture =
            std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
        return texture != nullptr && texture->path == "project:/assets/images/main.png";
    });
    REQUIRE(merged != plan.candidates.end());
    CHECK(std::ranges::any_of(merged->provenance, [](const auto& path) {
        return path.supplemental_hint_id == "opening-image";
    }));
    CHECK(std::ranges::any_of(merged->provenance,
                              [](const auto& path) { return !path.supplemental_hint_id; }));
}

TEST_CASE("explicit Asset hints remain speculative and obey Warm admission",
          "[assets][structured-prefetch][flow-prediction][prefetch-hint][budget]")
{
    auto budget = generous_budget();
    budget.prepared_cpu_bytes = 0;
    budget.gpu_bytes = 0;
    budget.audio_bytes = 0;
    budget.warm_prepared_cpu_bytes = 0;
    budget.warm_gpu_bytes = 0;
    budget.warm_audio_bytes = 0;
    PlannerFixture fixture(nullptr, budget);

    auto document = read_compiled_project_golden("scene-program");
    auto& prediction = document["flowPrediction"];
    std::size_t opening_entry = 0;
    for (std::size_t index = 0; index < prediction["slices"].size(); ++index) {
        const auto& point = prediction["slices"][index]["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-entry" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "opening") {
            opening_entry = index;
            break;
        }
    }
    prediction["supplementalHints"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "budgeted-explicit-image"},
              {"target",
               jsoncons::json::object(
                   {{"kind", "asset"},
                    {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})},
              {"attachment",
               jsoncons::json::object({{"kind", "point"}, {"slice", opening_entry}})}}),
         jsoncons::json::object(
             {{"id", "budgeted-explicit-audio"},
              {"target", jsoncons::json::object(
                             {{"kind", "asset"},
                              {"asset", jsoncons::json::object(
                                            {{"kind", "asset"}, {"id", "audio-voice"}})}})},
              {"attachment",
               jsoncons::json::object({{"kind", "point"}, {"slice", opening_entry}})}})});
    auto package = package_from_document(std::move(document), "explicit-hint-warm-budget.json");

    const auto projection = runtime::FlowPredictor(package.project())
                                .predict(core::compiled::Entrypoint{id<core::SceneId>("opening")});
    const auto hinted = std::ranges::find_if(projection.entries, [](const auto& entry) {
        return entry.provenance.supplemental_hint_id == "budgeted-explicit-image";
    });
    REQUIRE(hinted != projection.entries.end());

    const auto dependency_index = assets::StructuredAssetDependencyIndex::build(
        package, "glsl-330", fixture.manager.source_generation_on_owner());
    const auto plan = assets::resolve_flow_prediction(dependency_index, projection);
    REQUIRE(plan.diagnostics.empty());
    CHECK(std::ranges::any_of(plan.candidates, [](const auto& candidate) {
        const auto* audio = std::get_if<assets::AudioAssetRequest>(&candidate.descriptor.request);
        return audio != nullptr && audio->path == "project:/assets/audio/voice.ogg" &&
               audio->mode == AudioLoadMode::Auto && audio->kind == AudioClipKind::Auto;
    }));
    assets::PrefetchPlanner planner(fixture.manager);
    const auto report = planner.replace_generation_on_owner(plan);
    REQUIRE(report);
    CHECK(report.value().submitted_entries.empty());
    CHECK_FALSE(report.value().admission_rejections.empty());
    CHECK(fixture.recorder.calls.empty());

    PlannerFixture admitted_fixture;
    const auto admitted_index = assets::StructuredAssetDependencyIndex::build(
        package, "glsl-330", admitted_fixture.manager.source_generation_on_owner());
    const auto admitted_plan = assets::resolve_flow_prediction(admitted_index, projection);
    assets::PrefetchPlanner admitted_planner(admitted_fixture.manager);
    const auto admitted_report = admitted_planner.replace_generation_on_owner(admitted_plan);
    REQUIRE(admitted_report);
    CHECK(std::ranges::find(admitted_fixture.recorder.calls,
                            "audio:project:/assets/audio/voice.ogg") !=
          admitted_fixture.recorder.calls.end());
}

TEST_CASE("semantic Scene hints enter ordinary prediction horizons instead of eager closure",
          "[assets][structured-prefetch][flow-prediction][prefetch-hint][scene][horizon]")
{
    auto document = scene_prediction_test_document();
    document["flowPrediction"]["supplementalHints"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "decision-prefetch-horizon"},
         {"target", jsoncons::json::object(
                        {{"kind", "scene"},
                         {"scene", jsoncons::json::object(
                                       {{"kind", "scene"}, {"id", "prediction-horizon"}})}})},
         {"attachment", jsoncons::json::object({{"kind", "point"}, {"slice", 16}})}})});
    auto package = package_from_document(std::move(document), "scene-hint-horizon.json");
    runtime::FlowPredictor predictor(package.project());
    const auto projection = predictor.predict(
        core::compiled::Entrypoint{id<core::SceneId>("prediction-decision")},
        runtime::FlowPredictionContext{
            .global_properties = {
                {id<core::PropertyId>("count"), core::RuntimeValue{std::int64_t{3}}},
                {id<core::PropertyId>("flag"), core::RuntimeValue{true}},
            }});
    REQUIRE(projection.diagnostics.empty());

    const auto find_hinted = [&](std::string_view asset) {
        return std::ranges::find_if(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset)) &&
                   entry.provenance.supplemental_hint_id == "decision-prefetch-horizon";
        });
    };
    const auto near = find_hinted("image-prediction-parent-stage");
    const auto after_short = find_hinted("image-prediction-after-short");
    const auto after_strong = find_hinted("image-prediction-after-strong");
    REQUIRE(near != projection.entries.end());
    REQUIRE(after_short != projection.entries.end());
    REQUIRE(after_strong != projection.entries.end());
    CHECK(near->confidence == runtime::FlowPredictionConfidence::Expected);
    CHECK(after_short->confidence == runtime::FlowPredictionConfidence::Expected);
    CHECK(after_strong->confidence == runtime::FlowPredictionConfidence::Alternative);
    CHECK(near->execution_distance < after_short->execution_distance);
    CHECK(after_short->execution_distance < after_strong->execution_distance);
}

TEST_CASE("semantic Room hints compose Current Room lifecycle and entry-path hints",
          "[assets][structured-prefetch][flow-prediction][prefetch-hint][room][current-room]")
{
    auto document = read_compiled_project_golden("scene-program");
    auto& prediction = document["flowPrediction"];
    const auto source_group = prediction["dependencyGroups"].size();
    prediction["dependencyGroups"].push_back(jsoncons::json::array({jsoncons::json::object(
        {{"kind", "asset"},
         {"asset",
          jsoncons::json::object({{"kind", "asset"}, {"id", "image-arrival-dialogue"}})}})}));
    std::optional<std::size_t> opening_entry;
    for (std::size_t index = 0; index < prediction["slices"].size(); ++index) {
        auto& slice = prediction["slices"][index];
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-entry" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "opening")
            opening_entry = index;
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "room-lifecycle" &&
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) == "hall" &&
            noveltea::core::json_access::value_or(point, "stage", std::string("")) ==
                "before-leave") {
            slice["dependencyGroups"] = jsoncons::json::array({jsoncons::json(source_group)});
        }
    }
    REQUIRE(opening_entry);
    prediction["supplementalHints"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "decision-enter-tower"},
              {"target",
               jsoncons::json::object(
                   {{"kind", "room"},
                    {"room", jsoncons::json::object({{"kind", "room"}, {"id", "tower"}})}})},
              {"attachment",
               jsoncons::json::object({{"kind", "point"}, {"slice", *opening_entry}})}}),
         jsoncons::json::object(
             {{"id", "tower-entry-extra"},
              {"target",
               jsoncons::json::object(
                   {{"kind", "asset"},
                    {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})},
              {"attachment",
               jsoncons::json::object(
                   {{"kind", "room"},
                    {"room", jsoncons::json::object({{"kind", "room"}, {"id", "tower"}})},
                    {"scope", "entry-path"}})}})});
    auto package = package_from_document(std::move(document), "room-hint-current-room.json");
    runtime::FlowPredictor predictor(package.project());
    const auto projection = predictor.predict(
        core::compiled::Entrypoint{id<core::SceneId>("opening")},
        runtime::FlowPredictionContext{
            .current_room = id<core::RoomId>("hall"),
            .global_properties = {{id<core::PropertyId>("flag"), core::RuntimeValue{true}}}});
    REQUIRE(projection.diagnostics.empty());

    const auto source_lifecycle = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-arrival-dialogue") &&
               entry.provenance.supplemental_hint_id == "decision-enter-tower";
    });
    REQUIRE(source_lifecycle != projection.entries.end());
    CHECK(std::ranges::any_of(source_lifecycle->provenance.points, [](const auto& point) {
        const auto* lifecycle = std::get_if<core::compiled::RoomLifecyclePredictionPoint>(&point);
        return lifecycle != nullptr && lifecycle->room == id<core::RoomId>("hall") &&
               lifecycle->stage == core::compiled::RoomLifecyclePredictionStage::BeforeLeave;
    }));

    const auto broad_entry = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr && dependency->asset == id<core::AssetId>("image-main") &&
               entry.provenance.supplemental_hint_id == "tower-entry-extra";
    });
    REQUIRE(broad_entry != projection.entries.end());
    CHECK(broad_entry->confidence == runtime::FlowPredictionConfidence::Expected);
}

TEST_CASE("prospective after-enter opacity can be covered by a semantic Scene hint",
          "[assets][structured-prefetch][flow-prediction][prefetch-hint][room][opaque]")
{
    auto document = read_compiled_project_golden("scene-program");
    auto& prediction = document["flowPrediction"];
    std::optional<std::size_t> after_enter;
    for (std::size_t index = 0; index < prediction["slices"].size(); ++index) {
        auto& slice = prediction["slices"][index];
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                "room-lifecycle" ||
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) !=
                "tower" ||
            noveltea::core::json_access::value_or(point, "stage", std::string("")) != "after-enter")
            continue;
        after_enter = index;
        slice["program"] = jsoncons::json::array({jsoncons::json::object({{"kind", "opaque"}})});
        break;
    }
    REQUIRE(after_enter);
    prediction["supplementalHints"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "tower-after-enter-closing"},
         {"target",
          jsoncons::json::object(
              {{"kind", "scene"},
               {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})}})},
         {"attachment", jsoncons::json::object({{"kind", "point"}, {"slice", *after_enter}})}})});
    auto package = package_from_document(std::move(document), "room-after-enter-opaque-hint.json");

    const auto projection =
        runtime::FlowPredictor(package.project())
            .predict(runtime::ProspectiveRoomEntryPredictionRoot{
                .source_room = id<core::RoomId>("hall"), .target_room = id<core::RoomId>("tower")});
    CHECK(std::ranges::any_of(projection.opaque_frontiers, [](const auto& frontier) {
        const auto* point =
            std::get_if<core::compiled::RoomLifecyclePredictionPoint>(&frontier.attachment_point);
        return point != nullptr && point->room == id<core::RoomId>("tower") &&
               point->stage == core::compiled::RoomLifecyclePredictionStage::AfterEnter;
    }));
    const auto hinted = std::ranges::find_if(projection.entries, [](const auto& entry) {
        return entry.provenance.supplemental_hint_id == "tower-after-enter-closing";
    });
    REQUIRE(hinted != projection.entries.end());
    CHECK(std::ranges::any_of(hinted->provenance.points, [](const auto& point) {
        const auto* lifecycle = std::get_if<core::compiled::RoomLifecyclePredictionPoint>(&point);
        return lifecycle != nullptr && lifecycle->room == id<core::RoomId>("tower") &&
               lifecycle->stage == core::compiled::RoomLifecyclePredictionStage::AfterEnter;
    }));
}

TEST_CASE("broad Room supplemental hints honor entry and resident scopes",
          "[assets][structured-prefetch][flow-prediction][prefetch-hint][room]")
{
    auto document = read_compiled_project_golden("scene-program");
    document["flowPrediction"]["supplementalHints"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "tower-entry-image"},
              {"target",
               jsoncons::json::object(
                   {{"kind", "asset"},
                    {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})},
              {"attachment",
               jsoncons::json::object(
                   {{"kind", "room"},
                    {"room", jsoncons::json::object({{"kind", "room"}, {"id", "tower"}})},
                    {"scope", "entry-path"}})}}),
         jsoncons::json::object(
             {{"id", "tower-resident-image"},
              {"target",
               jsoncons::json::object(
                   {{"kind", "asset"},
                    {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})},
              {"attachment",
               jsoncons::json::object(
                   {{"kind", "room"},
                    {"room", jsoncons::json::object({{"kind", "room"}, {"id", "tower"}})},
                    {"scope", "resident"}})}})});
    auto package = package_from_document(document, "scene-program-with-room-hints.json");
    runtime::FlowPredictor predictor(package.project());

    const auto entry = predictor.predict(runtime::ProspectiveRoomEntryPredictionRoot{
        .source_room = id<core::RoomId>("hall"), .target_room = id<core::RoomId>("tower")});
    CHECK(std::ranges::any_of(entry.entries, [](const auto& item) {
        return item.provenance.supplemental_hint_id == "tower-entry-image";
    }));
    CHECK_FALSE(std::ranges::any_of(entry.entries, [](const auto& item) {
        return item.provenance.supplemental_hint_id == "tower-resident-image";
    }));

    const runtime::ResidentRoomPredictionRoot resident{.room = id<core::RoomId>("tower")};
    const auto current = predictor.predict(resident);
    CHECK(std::ranges::any_of(current.entries, [](const auto& item) {
        return item.provenance.supplemental_hint_id == "tower-resident-image";
    }));
    CHECK_FALSE(std::ranges::any_of(current.entries, [](const auto& item) {
        return item.provenance.supplemental_hint_id == "tower-entry-image";
    }));
}

TEST_CASE("prospective Room entry predicts successful lifecycle Flow and widens opaque branches",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle]")
{
    PlannerFixture fixture;
    auto package =
        package_from_document(read_compiled_project_golden("scene-program"), "scene-program.json");
    REQUIRE(package.project().flow_prediction().has_value());

    runtime::FlowPredictor predictor(package.project());
    const auto projection = predictor.predict(runtime::ProspectiveRoomEntryPredictionRoot{
        .source_room = id<core::RoomId>("hall"), .target_room = id<core::RoomId>("tower")});
    REQUIRE(projection.diagnostics.empty());

    const auto room_dependency = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* room =
            std::get_if<core::compiled::FlowPredictionRoomDependency>(&entry.dependency);
        return room != nullptr && room->room == id<core::RoomId>("tower");
    });
    REQUIRE(room_dependency != projection.entries.end());
    CHECK(room_dependency->confidence == runtime::FlowPredictionConfidence::Expected);

    const auto has_asset = [&](std::string_view asset,
                               runtime::FlowPredictionConfidence confidence) {
        return std::ranges::any_of(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset)) &&
                   entry.confidence == confidence;
        });
    };
    // The direct after-enter Scene call and the typed branch selected after the projected flag
    // mutation are expected. The Lua-predicate branch widens without executing Lua.
    CHECK(has_asset("image-main", runtime::FlowPredictionConfidence::Expected));
    const auto expected_scene_entries =
        std::ranges::count_if(projection.entries, [](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr && dependency->asset == id<core::AssetId>("image-main") &&
                   entry.confidence == runtime::FlowPredictionConfidence::Expected;
        });
    // Three expected Scene entries prove the source before-leave, target before-enter, and source
    // after-leave projected mutations made the first after-enter condition fully decidable, in
    // addition to the direct handoff and the later locally projected typed branch.
    CHECK(expected_scene_entries == 3);
    CHECK(has_asset("image-arrival-dialogue", runtime::FlowPredictionConfidence::Alternative));
    // onEnterRejected also calls the Dialogue, but successful prospective entry must exclude the
    // rejection lifecycle entirely.
    CHECK_FALSE(has_asset("image-arrival-dialogue", runtime::FlowPredictionConfidence::Expected));

    const auto generation = fixture.manager.source_generation_on_owner();
    const auto dependency_index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    const auto plan = assets::resolve_flow_prediction(dependency_index, projection);
    REQUIRE(plan.diagnostics.empty());
    const auto dialogue_prefetch = std::ranges::find_if(plan.candidates, [](const auto& candidate) {
        const auto* texture =
            std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
        return texture != nullptr && texture->path == "project:/assets/images/arrival-dialogue.png";
    });
    REQUIRE(dialogue_prefetch != plan.candidates.end());
    CHECK(dialogue_prefetch->prediction == assets::PrefetchPredictionKind::PossibleNext);

    assets::PrefetchPlanner planner(fixture.manager);
    const auto submitted = planner.replace_generation_on_owner(plan);
    REQUIRE(submitted);
    CHECK(submitted.value().possible_submitted >= 1);
    fixture.run_until_idle();
    planner.clear_on_owner();

    const auto context_projection = predictor.predict(
        runtime::ProspectiveRoomEntryPredictionRoot{
            .source_room = std::nullopt,
            .target_room = id<core::RoomId>("hall"),
        },
        runtime::FlowPredictionContext{
            .global_properties = {
                {id<core::PropertyId>("player-name"), core::RuntimeValue{std::string{"Ada"}}}}});
    CHECK(std::ranges::any_of(context_projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr && dependency->asset == id<core::AssetId>("image-main") &&
               entry.confidence == runtime::FlowPredictionConfidence::Expected;
    }));
    CHECK(std::ranges::any_of(context_projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-arrival-dialogue") &&
               entry.confidence == runtime::FlowPredictionConfidence::Alternative;
    }));
}

TEST_CASE("active Room transition prediction resumes the exact lifecycle command cursor",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle][active]")
{
    auto document = read_compiled_project_golden("scene-program");
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                "room-lifecycle" ||
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) !=
                "tower" ||
            noveltea::core::json_access::value_or(point, "stage", std::string("")) != "after-enter")
            continue;
        slice["program"] = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"kind", "call-dialogue"},
                  {"commandId", "already-consumed-dialogue"},
                  {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "arrival"}})}}),
             jsoncons::json::object(
                 {{"kind", "call-scene"},
                  {"commandId", "next-scene"},
                  {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})}})});
        break;
    }
    auto package = package_from_document(std::move(document), "active-room-transition.json");
    runtime::FlowPredictor predictor(package.project());
    const runtime::ActiveRoomTransitionPredictionRoot root{
        .source_room = id<core::RoomId>("hall"),
        .target_room = id<core::RoomId>("tower"),
        .source_exit = id<core::RoomExitId>("north-exit"),
        .stage = core::RoomTransitionStage::AfterEnter,
        .command_id = id<core::InteractionInstructionId>("next-scene")};

    const auto projection = predictor.predict(
        root, runtime::FlowPredictionContext{.current_room = id<core::RoomId>("tower")});
    REQUIRE(projection.diagnostics.empty());
    CHECK(std::ranges::any_of(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr && dependency->asset == id<core::AssetId>("image-main") &&
               entry.confidence == runtime::FlowPredictionConfidence::Expected;
    }));
    CHECK_FALSE(std::ranges::any_of(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-arrival-dialogue");
    }));

    auto completed = root;
    completed.command_id.reset();
    const auto completed_projection = predictor.predict(
        completed, runtime::FlowPredictionContext{.current_room = id<core::RoomId>("tower")});
    CHECK(completed_projection.entries.empty());
}

TEST_CASE("committed Room transition wait retains authoritative typed facts for post-commit Flow",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle][condition][active]")
{
    auto document = read_compiled_project_golden("scene-program");
    const auto trait_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "trait-presence"},
         {"owner", jsoncons::json::object(
                       {{"kind", "interactable"},
                        {"interactable",
                         jsoncons::json::object({{"kind", "interactable"}, {"id", "wallet"}})}})},
         {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
         {"present", true}}));
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                "room-lifecycle" ||
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) !=
                "tower" ||
            noveltea::core::json_access::value_or(point, "stage", std::string("")) != "after-enter")
            continue;
        slice["program"] = jsoncons::json::array({jsoncons::json::object(
            {{"commandId", "post-commit-branch"},
             {"kind", "if"},
             {"condition", trait_condition},
             {"thenCommands", jsoncons::json::array({jsoncons::json::object(
                                  {{"commandId", "post-commit-dialogue"},
                                   {"kind", "call-dialogue"},
                                   {"dialogue", jsoncons::json::object({{"kind", "dialogue"},
                                                                        {"id", "arrival"}})}})})},
             {"elseCommands", jsoncons::json::array({jsoncons::json::object(
                                  {{"commandId", "post-commit-scene"},
                                   {"kind", "call-scene"},
                                   {"scene", jsoncons::json::object(
                                                 {{"kind", "scene"}, {"id", "closing"}})}})})}})});
        break;
    }
    auto package = package_from_document(std::move(document), "active-room-transition-facts.json");
    REQUIRE(package.project().flow_prediction());

    std::optional<core::Condition> condition;
    for (const auto& slice : package.project().flow_prediction()->slices) {
        const auto* point = std::get_if<core::compiled::RoomLifecyclePredictionPoint>(&slice.point);
        if (point == nullptr || point->room != id<core::RoomId>("tower") ||
            point->stage != core::compiled::RoomLifecyclePredictionStage::AfterEnter ||
            slice.program.empty())
            continue;
        const auto* branch =
            std::get_if<core::compiled::FlowPredictionIf>(&slice.program.front().value);
        REQUIRE(branch);
        condition = branch->condition;
        break;
    }
    REQUIRE(condition);

    const runtime::ActiveRoomTransitionPredictionRoot root{
        .source_room = std::nullopt,
        .target_room = id<core::RoomId>("tower"),
        .stage = core::RoomTransitionStage::CommitRoomSwitch,
        .awaiting_completion = true,
        .condition_facts = {{*condition, true}}};
    const auto projection = runtime::FlowPredictor(package.project()).predict(root);
    REQUIRE(projection.diagnostics.empty());
    CHECK(std::ranges::any_of(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-arrival-dialogue") &&
               entry.confidence == runtime::FlowPredictionConfidence::Alternative;
    }));
    CHECK_FALSE(std::ranges::any_of(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr && dependency->asset == id<core::AssetId>("image-main");
    }));
}

TEST_CASE("prospective Room prediction honors authoritative navigation guards",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle][guard]")
{
    auto package =
        package_from_document(read_compiled_project_golden("scene-program"), "scene-program.json");
    runtime::FlowPredictor predictor(package.project());
    const auto flag_truthy =
        core::Condition{core::GlobalPropertyComparison{core::GlobalPropertyTruthiness{
            id<core::PropertyId>("flag"), core::TruthinessOperator::Truthy}}};
    const runtime::ProspectiveRoomEntryPredictionRoot guarded{
        .source_room = id<core::RoomId>("hall"),
        .target_room = id<core::RoomId>("tower"),
        .source_exit = id<core::RoomExitId>("north-exit"),
        .source_can_leave = core::Condition{core::Always{}},
        .exit_condition = flag_truthy,
        .target_can_enter = core::Condition{core::Always{}},
    };

    const auto blocked = predictor.predict(
        guarded,
        runtime::FlowPredictionContext{
            .global_properties = {{id<core::PropertyId>("flag"), core::RuntimeValue{false}}}});
    CHECK(blocked.entries.empty());

    auto opaque_root = guarded;
    opaque_root.exit_condition = core::Condition{core::LuaPredicate{"dynamic_exit_open()"}};
    const auto uncertain = predictor.predict(
        opaque_root,
        runtime::FlowPredictionContext{
            .global_properties = {{id<core::PropertyId>("flag"), core::RuntimeValue{false}}}});
    const auto room_dependency = std::ranges::find_if(uncertain.entries, [](const auto& entry) {
        const auto* room =
            std::get_if<core::compiled::FlowPredictionRoomDependency>(&entry.dependency);
        return room != nullptr && room->room == id<core::RoomId>("tower");
    });
    REQUIRE(room_dependency != uncertain.entries.end());
    CHECK(room_dependency->confidence == runtime::FlowPredictionConfidence::Alternative);
    REQUIRE(room_dependency->provenance.exit);
    CHECK(*room_dependency->provenance.exit == id<core::RoomExitId>("north-exit"));
    const auto guard_frontier =
        std::ranges::find_if(uncertain.opaque_frontiers, [](const auto& frontier) {
            const auto* point = std::get_if<core::compiled::RoomLifecyclePredictionPoint>(
                &frontier.attachment_point);
            return point != nullptr && point->room == id<core::RoomId>("hall") &&
                   point->stage == core::compiled::RoomLifecyclePredictionStage::BeforeLeave &&
                   frontier.provenance.exit &&
                   *frontier.provenance.exit == id<core::RoomExitId>("north-exit");
        });
    REQUIRE(guard_frontier != uncertain.opaque_frontiers.end());
    const auto* guard_point = std::get_if<core::compiled::RoomLifecyclePredictionPoint>(
        &guard_frontier->attachment_point);
    REQUIRE(guard_point != nullptr);
    CHECK(guard_point->room == id<core::RoomId>("hall"));
    CHECK(guard_point->stage == core::compiled::RoomLifecyclePredictionStage::BeforeLeave);
    REQUIRE(guard_frontier->provenance.exit);
    CHECK(*guard_frontier->provenance.exit == id<core::RoomExitId>("north-exit"));
}

TEST_CASE("Room entrypoint prediction honors the target can-enter guard",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle][entrypoint][guard]")
{
    auto document = read_compiled_project_golden("scene-program");
    for (auto& room : document["definitions"]["rooms"].array_range()) {
        if (room["id"] != "start")
            continue;
        room["lifecycle"]["canEnter"] = jsoncons::json::object({
            {"kind", "global-property-comparison"},
            {"property", jsoncons::json::object({{"kind", "property"}, {"id", "flag"}})},
            {"operator", "truthy"},
        });
        break;
    }
    auto package = package_from_document(std::move(document), "room-entrypoint-guard.json");
    runtime::FlowPredictor predictor(package.project());
    const core::compiled::Entrypoint entry{id<core::RoomId>("start")};

    const auto blocked = predictor.predict(
        entry, runtime::FlowPredictionContext{.global_properties = {{id<core::PropertyId>("flag"),
                                                                     core::RuntimeValue{false}}}});
    CHECK(blocked.entries.empty());

    const auto allowed = predictor.predict(
        entry, runtime::FlowPredictionContext{.global_properties = {{id<core::PropertyId>("flag"),
                                                                     core::RuntimeValue{true}}}});
    CHECK(std::ranges::any_of(allowed.entries, [](const auto& entry_item) {
        const auto* room =
            std::get_if<core::compiled::FlowPredictionRoomDependency>(&entry_item.dependency);
        return room != nullptr && room->room == id<core::RoomId>("start");
    }));
}

TEST_CASE("opaque prospective Room guards invalidate projected facts before lifecycle Flow",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle][guard][opaque]")
{
    auto document = read_compiled_project_golden("scene-program");
    const auto player_name_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "global-property-comparison"},
         {"property", jsoncons::json::object({{"kind", "property"}, {"id", "player-name"}})},
         {"operator", "equal"},
         {"value", "Ada"}}));
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                "room-lifecycle" ||
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) !=
                "tower" ||
            noveltea::core::json_access::value_or(point, "stage", std::string("")) != "after-enter")
            continue;
        slice["program"] = jsoncons::json::array({jsoncons::json::object(
            {{"kind", "if"},
             {"condition", player_name_condition},
             {"thenCommands", jsoncons::json::array({jsoncons::json::object(
                                  {{"kind", "call-dialogue"},
                                   {"dialogue", jsoncons::json::object({{"kind", "dialogue"},
                                                                        {"id", "arrival"}})}})})},
             {"elseCommands", jsoncons::json::array({jsoncons::json::object(
                                  {{"kind", "call-scene"},
                                   {"scene", jsoncons::json::object(
                                                 {{"kind", "scene"}, {"id", "closing"}})}})})}})});
        break;
    }
    auto package = package_from_document(std::move(document), "room-opaque-guard-facts.json");
    runtime::FlowPredictor predictor(package.project());
    const runtime::ProspectiveRoomEntryPredictionRoot root{
        .source_room = id<core::RoomId>("hall"),
        .target_room = id<core::RoomId>("tower"),
        .source_exit = id<core::RoomExitId>("north-exit"),
        .exit_condition = core::Condition{core::LuaPredicate{"dynamic_exit_open()"}},
    };
    const auto projection = predictor.predict(
        root, runtime::FlowPredictionContext{
                  .global_properties = {{id<core::PropertyId>("player-name"),
                                         core::RuntimeValue{std::string{"Ada"}}}}});
    REQUIRE(projection.diagnostics.empty());

    const auto has_asset = [&](std::string_view asset) {
        return std::ranges::any_of(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset)) &&
                   entry.confidence == runtime::FlowPredictionConfidence::Alternative;
        });
    };
    const auto has_asset_at_any_confidence = [&](std::string_view asset) {
        return std::ranges::any_of(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    CHECK(has_asset("image-arrival-dialogue"));
    CHECK(has_asset_at_any_confidence("image-main"));
    CHECK(std::ranges::find(projection.context_requirements.global_properties,
                            id<core::PropertyId>("player-name")) !=
          projection.context_requirements.global_properties.end());
}

TEST_CASE("opaque compound Conditions invalidate facts even when their final truth is known",
          "[assets][structured-prefetch][flow-prediction][condition][opaque]")
{
    auto document = read_compiled_project_golden("scene-program");
    const auto player_name_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "global-property-comparison"},
         {"property", jsoncons::json::object({{"kind", "property"}, {"id", "player-name"}})},
         {"operator", "equal"},
         {"value", "Ada"}}));
    const auto opaque_but_true = jsoncons::json(jsoncons::json::object(
        {{"kind", "any"},
         {"conditions",
          jsoncons::json::array(
              {jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "mutating_probe()"}}),
               jsoncons::json::object({{"kind", "always"}})})}}));
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                "room-lifecycle" ||
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) !=
                "tower" ||
            noveltea::core::json_access::value_or(point, "stage", std::string("")) != "after-enter")
            continue;
        slice["program"] = jsoncons::json::array(
            {jsoncons::json::object({{"kind", "if"},
                                     {"condition", opaque_but_true},
                                     {"thenCommands", jsoncons::json::array()},
                                     {"elseCommands", jsoncons::json::array()}}),
             jsoncons::json::object(
                 {{"kind", "if"},
                  {"condition", player_name_condition},
                  {"thenCommands",
                   jsoncons::json::array({jsoncons::json::object(
                       {{"kind", "call-dialogue"},
                        {"dialogue",
                         jsoncons::json::object({{"kind", "dialogue"}, {"id", "arrival"}})}})})},
                  {"elseCommands",
                   jsoncons::json::array({jsoncons::json::object(
                       {{"kind", "call-scene"},
                        {"scene",
                         jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})}})})}})});
        break;
    }
    auto package = package_from_document(std::move(document), "opaque-known-condition-facts.json");
    runtime::FlowPredictor predictor(package.project());
    const runtime::ActiveRoomTransitionPredictionRoot root{
        .source_room = id<core::RoomId>("hall"),
        .target_room = id<core::RoomId>("tower"),
        .stage = core::RoomTransitionStage::AfterEnter,
    };
    const auto projection = predictor.predict(
        root, runtime::FlowPredictionContext{
                  .global_properties = {{id<core::PropertyId>("player-name"),
                                         core::RuntimeValue{std::string{"Ada"}}}}});
    REQUIRE(projection.diagnostics.empty());
    CHECK_FALSE(projection.opaque_frontiers.empty());
    const auto has_asset = [&](std::string_view asset) {
        return std::ranges::any_of(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset)) &&
                   entry.confidence == runtime::FlowPredictionConfidence::Alternative;
        });
    };
    CHECK(has_asset("image-arrival-dialogue"));
    CHECK(has_asset("image-main"));
    CHECK(std::ranges::find(projection.context_requirements.global_properties,
                            id<core::PropertyId>("player-name")) !=
          projection.context_requirements.global_properties.end());
}

TEST_CASE("prospective Room commit invalidates source-context typed facts before post-commit Flow",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle][condition]")
{
    auto document = read_compiled_project_golden("scene-program");
    const auto trait_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "trait-presence"},
         {"owner", jsoncons::json::object(
                       {{"kind", "interactable"},
                        {"interactable",
                         jsoncons::json::object({{"kind", "interactable"}, {"id", "wallet"}})}})},
         {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
         {"present", true}}));
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                "room-lifecycle" ||
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) !=
                "tower" ||
            noveltea::core::json_access::value_or(point, "stage", std::string("")) != "after-enter")
            continue;
        slice["program"] = jsoncons::json::array({jsoncons::json::object(
            {{"kind", "if"},
             {"condition", trait_condition},
             {"thenCommands", jsoncons::json::array({jsoncons::json::object(
                                  {{"kind", "call-dialogue"},
                                   {"dialogue", jsoncons::json::object({{"kind", "dialogue"},
                                                                        {"id", "arrival"}})}})})},
             {"elseCommands", jsoncons::json::array()}})});
        break;
    }
    auto package = package_from_document(std::move(document), "room-post-commit-facts.json");
    REQUIRE(package.project().flow_prediction());

    std::optional<core::Condition> condition;
    for (const auto& slice : package.project().flow_prediction()->slices) {
        const auto* point = std::get_if<core::compiled::RoomLifecyclePredictionPoint>(&slice.point);
        if (point == nullptr || point->room != id<core::RoomId>("tower") ||
            point->stage != core::compiled::RoomLifecyclePredictionStage::AfterEnter ||
            slice.program.empty())
            continue;
        const auto* conditional =
            std::get_if<core::compiled::FlowPredictionIf>(&slice.program.front().value);
        REQUIRE(conditional);
        condition = conditional->condition;
        break;
    }
    REQUIRE(condition);

    runtime::FlowPredictor predictor(package.project());
    const auto projection = predictor.predict(
        runtime::ProspectiveRoomEntryPredictionRoot{.source_room = id<core::RoomId>("hall"),
                                                    .target_room = id<core::RoomId>("tower")},
        runtime::FlowPredictionContext{.condition_facts = {{*condition, true}}});
    const auto arrival = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-arrival-dialogue");
    });
    REQUIRE(arrival != projection.entries.end());
    CHECK(arrival->confidence == runtime::FlowPredictionConfidence::Alternative);
}

TEST_CASE("typed EnterRoom prediction composes source and target lifecycle from Current Room",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle][current-room]")
{
    auto document = read_compiled_project_golden("scene-program");
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-entry" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "opening") {
            slice["dependencyGroups"] = jsoncons::json::array();
            slice["program"] = jsoncons::json::array({jsoncons::json::object(
                {{"kind", "enter-room"},
                 {"room", jsoncons::json::object({{"kind", "room"}, {"id", "tower"}})}})});
            slice["control"] =
                jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}});
        }
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "room-lifecycle" &&
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) == "hall" &&
            noveltea::core::json_access::value_or(point, "stage", std::string("")) ==
                "before-leave") {
            slice["program"].push_back(jsoncons::json::object(
                {{"kind", "call-scene"},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})}}));
        }
    }

    auto package = package_from_document(std::move(document), "enter-room-current-room.json");
    runtime::FlowPredictor predictor(package.project());
    const auto with_source =
        predictor.predict(core::compiled::Entrypoint{id<core::SceneId>("opening")},
                          runtime::FlowPredictionContext{.current_room = id<core::RoomId>("hall")});
    REQUIRE(with_source.diagnostics.empty());

    const auto has_source_before_leave = [](const auto& projection) {
        return std::ranges::any_of(projection.entries, [](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            if (dependency == nullptr || dependency->asset != id<core::AssetId>("image-main"))
                return false;
            return std::ranges::any_of(entry.provenance.points, [](const auto& point) {
                const auto* lifecycle =
                    std::get_if<core::compiled::RoomLifecyclePredictionPoint>(&point);
                return lifecycle != nullptr && lifecycle->room == id<core::RoomId>("hall") &&
                       lifecycle->stage ==
                           core::compiled::RoomLifecyclePredictionStage::BeforeLeave;
            });
        });
    };
    CHECK(has_source_before_leave(with_source));

    const auto without_source =
        predictor.predict(core::compiled::Entrypoint{id<core::SceneId>("opening")});
    REQUIRE(without_source.diagnostics.empty());
    CHECK_FALSE(has_source_before_leave(without_source));
}

TEST_CASE(
    "projected typed locations survive Room commit and resolve current-room conditions",
    "[assets][structured-prefetch][flow-prediction][room-lifecycle][current-room][projection]")
{
    auto document = read_compiled_project_golden("scene-program");
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                "room-lifecycle" ||
            noveltea::core::json_access::value_or(point["room"], "id", std::string("")) !=
                "tower" ||
            noveltea::core::json_access::value_or(point, "stage", std::string("")) != "after-enter")
            continue;
        // This regression isolates Room-commit projection. The shared golden also exercises an
        // opaque Lua predicate in tower.after_enter; that opacity is allowed to mutate arbitrary
        // gameplay state and therefore correctly invalidates the projected facts asserted here.
        auto& program = slice["program"];
        for (auto command = program.array_range().begin();
             command != program.array_range().end();) {
            if (noveltea::core::json_access::value_or(*command, "kind", std::string("")) == "if" &&
                command->contains("condition") &&
                noveltea::core::json_access::value_or((*command)["condition"], "kind",
                                                      std::string("")) == "lua-predicate")
                command = program.erase(command);
            else
                ++command;
        }
        break;
    }
    const auto scene_ref = [](std::string_view value) {
        return jsoncons::json(jsoncons::json::object({{"kind", "scene"}, {"id", value}}));
    };
    const auto room_ref = [](std::string_view value) {
        return jsoncons::json(jsoncons::json::object({{"kind", "room"}, {"id", value}}));
    };
    for (const auto [scene_id, asset_id] : {std::pair{"location-true", "image-location-true"},
                                            std::pair{"location-false", "image-location-false"}}) {
        auto scene = jsoncons::json(document["definitions"]["scenes"][0]);
        scene["id"] = scene_id;
        scene["program"]["events"] = jsoncons::json::array();
        scene["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
        document["definitions"]["scenes"].push_back(std::move(scene));
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                    {"id", asset_id},
                                    {"kind", "image"},
                                    {"path", "assets/images/" + std::string(asset_id) + ".png"},
                                    {"sampling", "linear"},
                                    {"width", 64},
                                    {"height", 64}}));
        const auto group = document["flowPrediction"]["dependencyGroups"].size();
        document["flowPrediction"]["dependencyGroups"].push_back(
            jsoncons::json::array({jsoncons::json::object(
                {{"kind", "asset"},
                 {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", asset_id}})}})}));
        document["flowPrediction"]["slices"].push_back(jsoncons::json::object(
            {{"point",
              jsoncons::json::object({{"kind", "scene-entry"}, {"scene", scene_ref(scene_id)}})},
             {"dependencyGroups", jsoncons::json::array({jsoncons::json(group)})},
             {"conditionFalseSuccessor", nullptr},
             {"control", jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}})},
             {"frontier", "normal"},
             {"program", jsoncons::json::array()}}));
    }

    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                "scene-entry" ||
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) !=
                "opening")
            continue;
        slice["dependencyGroups"] = jsoncons::json::array();
        slice["program"] = jsoncons::json::array(
            {jsoncons::json::object({{"kind", "set-identity-property"},
                                     {"owner", jsoncons::json::object({{"kind", "current-room"}})},
                                     {"property", jsoncons::json::object({{"kind", "property"},
                                                                          {"id", "visit-count"}})},
                                     {"value", 9}}),
             jsoncons::json::object(
                 {{"kind", "set-location"},
                  {"subject",
                   jsoncons::json::object(
                       {{"kind", "interactable"},
                        {"interactable",
                         jsoncons::json::object({{"kind", "interactable"}, {"id", "wallet"}})}})},
                  {"location",
                   jsoncons::json::object(
                       {{"kind", "room"},
                        {"room", jsoncons::json::object(
                                     {{"kind", "room"}, {"room", room_ref("tower")}})}})}}),
             jsoncons::json::object({{"kind", "enter-room"}, {"room", room_ref("tower")}}),
             jsoncons::json::object(
                 {{"kind", "if"},
                  {"condition",
                   jsoncons::json::object(
                       {{"kind", "all"},
                        {"conditions",
                         jsoncons::json::array(
                             {jsoncons::json::object(
                                  {{"kind", "location-comparison"},
                                   {"subject", jsoncons::json::object(
                                                   {{"kind", "interactable"},
                                                    {"interactable", jsoncons::json::object(
                                                                         {{"kind", "interactable"},
                                                                          {"id", "wallet"}})}})},
                                   {"operator", "equal"},
                                   {"location", jsoncons::json::object(
                                                    {{"kind", "room"},
                                                     {"room", jsoncons::json::object(
                                                                  {{"kind", "current-room"}})}})}}),
                              jsoncons::json::object(
                                  {{"kind", "property-comparison"},
                                   {"owner",
                                    jsoncons::json::object(
                                        {{"kind", "room"},
                                         {"room", jsoncons::json::object(
                                                      {{"kind", "room"}, {"id", "hall"}})}})},
                                   {"propertyId", "visit-count"},
                                   {"operator", "equal"},
                                   {"value", 9}})})}})},
                  {"thenCommands",
                   jsoncons::json::array({jsoncons::json::object(
                       {{"kind", "call-scene"}, {"scene", scene_ref("location-true")}})})},
                  {"elseCommands",
                   jsoncons::json::array({jsoncons::json::object(
                       {{"kind", "call-scene"}, {"scene", scene_ref("location-false")}})})}})});
        slice["control"] = jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}});
        break;
    }

    auto package =
        package_from_document(std::move(document), "current-room-location-projection.json");
    const auto projection =
        runtime::FlowPredictor(package.project())
            .predict(core::compiled::Entrypoint{id<core::SceneId>("opening")},
                     runtime::FlowPredictionContext{.current_room = id<core::RoomId>("hall")});
    REQUIRE(projection.diagnostics.empty());
    CHECK(projection.context_requirements.condition_facts.empty());
    const auto has_asset = [&](std::string_view asset) {
        return std::ranges::any_of(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    CHECK(has_asset("image-location-true"));
    CHECK_FALSE(has_asset("image-location-false"));
}

TEST_CASE("Scene prediction starts at the requested execution slice and ranks semantic horizons",
          "[assets][structured-prefetch][flow-prediction][scene]")
{
    auto package =
        package_from_document(scene_prediction_test_document(), "scene-prediction-test.json");
    runtime::FlowPredictor predictor(package.project());

    const auto prospective =
        predictor.predict(core::compiled::Entrypoint{id<core::SceneId>("prediction-horizon")});
    REQUIRE(prospective.diagnostics.empty());

    const auto find_asset = [](const runtime::FlowPredictionProjection& projection,
                               std::string_view asset) {
        return std::ranges::find_if(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };

    const auto parent_stage = find_asset(prospective, "image-prediction-parent-stage");
    const auto child_stage = find_asset(prospective, "image-prediction-child-stage");
    const auto child_late = find_asset(prospective, "image-prediction-child-late");
    const auto caller_after = find_asset(prospective, "image-prediction-caller-after");
    const auto after_short = find_asset(prospective, "image-prediction-after-short");
    const auto detached_stage = find_asset(prospective, "image-prediction-detached-stage");
    const auto detached_deep = find_asset(prospective, "image-prediction-detached-deep");
    const auto foreground = find_asset(prospective, "image-prediction-foreground");
    const auto after_strong = find_asset(prospective, "image-prediction-after-strong");
    REQUIRE(parent_stage != prospective.entries.end());
    REQUIRE(child_stage != prospective.entries.end());
    REQUIRE(child_late != prospective.entries.end());
    REQUIRE(caller_after != prospective.entries.end());
    REQUIRE(after_short != prospective.entries.end());
    REQUIRE(detached_stage != prospective.entries.end());
    REQUIRE(detached_deep != prospective.entries.end());
    REQUIRE(foreground != prospective.entries.end());
    REQUIRE(after_strong != prospective.entries.end());

    CHECK(parent_stage->execution_distance == 0);
    CHECK(child_stage->execution_distance < caller_after->execution_distance);
    CHECK(child_late->execution_distance < caller_after->execution_distance);
    CHECK(caller_after->execution_distance < after_short->execution_distance);
    CHECK(after_short->confidence == runtime::FlowPredictionConfidence::Expected);
    // Detached Flow starts immediately alongside the foreground path, but its deeper closure is
    // demoted so it cannot outrank the caller's own continuation.
    CHECK(detached_stage->confidence == runtime::FlowPredictionConfidence::Expected);
    CHECK(detached_stage->execution_distance <= foreground->execution_distance);
    CHECK(detached_deep->confidence == runtime::FlowPredictionConfidence::Alternative);
    CHECK(detached_deep->execution_distance > foreground->execution_distance);
    // Player input is a strong semantic frontier: later deterministic content remains reachable,
    // but it is no longer treated as the expected immediate path.
    CHECK(after_strong->confidence == runtime::FlowPredictionConfidence::Alternative);

    const auto active = predictor.predict(runtime::ActiveScenePredictionRoot{
        .scene = id<core::SceneId>("prediction-horizon"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("caller-after"),
                                             core::SceneStepReady{}, true}});
    REQUIRE(active.diagnostics.empty());
    CHECK(find_asset(active, "image-prediction-caller-after") != active.entries.end());
    CHECK(find_asset(active, "image-prediction-parent-stage") == active.entries.end());
    CHECK(find_asset(active, "image-prediction-child-stage") == active.entries.end());
}

TEST_CASE("awaited child Flow returns deterministic projected state to caller continuation",
          "[assets][structured-prefetch][flow-prediction][scene][projection][child]")
{
    auto document = scene_prediction_test_document();
    auto& slices = document["flowPrediction"]["slices"];
    slices[2]["program"] = jsoncons::json::array({jsoncons::json::object(
        {{"kind", "set-global-property"},
         {"property", jsoncons::json::object({{"kind", "property"}, {"id", "flag"}})},
         {"value", true}})});
    slices[8]["condition"] = jsoncons::json(jsoncons::json::object(
        {{"kind", "global-property-comparison"},
         {"property", jsoncons::json::object({{"kind", "property"}, {"id", "flag"}})},
         {"operator", "truthy"}}));
    slices[8]["conditionFalseSuccessor"] = 18;

    auto package = package_from_document(std::move(document), "scene-child-projection.json");
    runtime::FlowPredictor predictor(package.project());
    const auto projection = predictor.predict(
        core::compiled::Entrypoint{id<core::SceneId>("prediction-horizon")},
        runtime::FlowPredictionContext{
            .global_properties = {{id<core::PropertyId>("flag"), core::RuntimeValue{false}}}});
    REQUIRE(projection.diagnostics.empty());

    const auto caller = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-prediction-caller-after");
    });
    REQUIRE(caller != projection.entries.end());
    CHECK(caller->confidence == runtime::FlowPredictionConfidence::Expected);
}

TEST_CASE("active Scene prediction preserves an aliased resume point in provenance",
          "[assets][structured-prefetch][flow-prediction][scene][provenance]")
{
    auto document = scene_prediction_test_document();
    document["flowPrediction"]["slices"][8]["resumePoints"] =
        jsoncons::json::array({jsoncons::json::object(
            {{"kind", "scene-step"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "prediction-horizon"}})},
             {"stepId", "caller-after-resume"}})});
    auto package = package_from_document(std::move(document), "scene-resume-provenance.json");
    runtime::FlowPredictor predictor(package.project());

    const auto projection = predictor.predict(runtime::ActiveScenePredictionRoot{
        .scene = id<core::SceneId>("prediction-horizon"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("caller-after-resume"),
                                             core::SceneStepReady{}, true}});
    REQUIRE(projection.diagnostics.empty());
    const auto caller = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-prediction-caller-after");
    });
    REQUIRE(caller != projection.entries.end());
    REQUIRE_FALSE(caller->provenance.points.empty());
    const auto* root_point =
        std::get_if<core::compiled::SceneStepPredictionPoint>(&caller->provenance.points.front());
    REQUIRE(root_point);
    CHECK(root_point->scene == id<core::SceneId>("prediction-horizon"));
    CHECK(root_point->step == id<core::SceneStepId>("caller-after-resume"));
}

TEST_CASE("Scene prediction selects known branches, widens choices, and continues past opaque Lua",
          "[assets][structured-prefetch][flow-prediction][scene][condition]")
{
    auto package =
        package_from_document(scene_prediction_test_document(), "scene-prediction-test.json");
    runtime::FlowPredictor predictor(package.project());
    const auto find_asset = [](const runtime::FlowPredictionProjection& projection,
                               std::string_view asset) {
        return std::ranges::find_if(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };

    const auto projection = predictor.predict(
        core::compiled::Entrypoint{id<core::SceneId>("prediction-decision")},
        runtime::FlowPredictionContext{
            .global_properties = {
                {id<core::PropertyId>("count"), core::RuntimeValue{std::int64_t{3}}},
                {id<core::PropertyId>("flag"), core::RuntimeValue{true}},
            }});
    REQUIRE(projection.diagnostics.empty());
    const auto branch_expected = find_asset(projection, "image-prediction-branch-expected");
    REQUIRE(branch_expected != projection.entries.end());
    CHECK(branch_expected->confidence == runtime::FlowPredictionConfidence::Expected);
    CHECK(find_asset(projection, "image-prediction-branch-alternative") ==
          projection.entries.end());
    CHECK_FALSE(std::ranges::any_of(projection.opaque_frontiers, [](const auto& frontier) {
        const auto* point =
            std::get_if<core::compiled::SceneStepPredictionPoint>(&frontier.attachment_point);
        return point != nullptr && point->scene == id<core::SceneId>("prediction-decision") &&
               point->step == id<core::SceneStepId>("decision-branch");
    }));

    const auto choice_a = find_asset(projection, "image-prediction-choice-a");
    const auto choice_b = find_asset(projection, "image-prediction-choice-b");
    REQUIRE(choice_a != projection.entries.end());
    REQUIRE(choice_b != projection.entries.end());
    CHECK(choice_a->confidence == runtime::FlowPredictionConfidence::Alternative);
    CHECK(choice_b->confidence == runtime::FlowPredictionConfidence::Alternative);

    const auto opaque_root = predictor.predict(runtime::ActiveScenePredictionRoot{
        .scene = id<core::SceneId>("prediction-decision"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("opaque-lua"),
                                             core::SceneStepReady{}, true}});
    REQUIRE(opaque_root.diagnostics.empty());
    const auto after_lua = find_asset(opaque_root, "image-prediction-after-lua");
    REQUIRE(after_lua != opaque_root.entries.end());
    CHECK(after_lua->confidence == runtime::FlowPredictionConfidence::Expected);
    REQUIRE(opaque_root.opaque_frontiers.size() == 1);
    const auto* opaque_point = std::get_if<core::compiled::SceneStepPredictionPoint>(
        &opaque_root.opaque_frontiers.front().attachment_point);
    REQUIRE(opaque_point != nullptr);
    CHECK(opaque_point->scene == id<core::SceneId>("prediction-decision"));
    CHECK(opaque_point->step == id<core::SceneStepId>("opaque-lua"));
    CHECK(opaque_root.opaque_frontiers.front().provenance.supplemental_hint_id == std::nullopt);
    CHECK(find_asset(opaque_root, "image-prediction-branch-alternative") ==
          opaque_root.entries.end());

    auto hinted_document = scene_prediction_test_document();
    hinted_document["flowPrediction"]["supplementalHints"] =
        jsoncons::json::array({jsoncons::json::object(
            {{"id", "opaque-dynamic-image"},
             {"target", jsoncons::json::object(
                            {{"kind", "asset"},
                             {"asset", jsoncons::json::object(
                                           {{"kind", "asset"},
                                            {"id", "image-prediction-branch-alternative"}})}})},
             {"attachment", jsoncons::json::object({{"kind", "point"}, {"slice", 23}})}})});
    auto hinted_package =
        package_from_document(hinted_document, "scene-prediction-test-with-opaque-hint.json");
    runtime::FlowPredictor hinted_predictor(hinted_package.project());
    const auto hinted = hinted_predictor.predict(runtime::ActiveScenePredictionRoot{
        .scene = id<core::SceneId>("prediction-decision"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("opaque-lua"),
                                             core::SceneStepReady{}, true}});
    REQUIRE(hinted.diagnostics.empty());
    const auto dynamic = find_asset(hinted, "image-prediction-branch-alternative");
    REQUIRE(dynamic != hinted.entries.end());
    CHECK(dynamic->provenance.supplemental_hint_id == "opaque-dynamic-image");
}

TEST_CASE("Lua predicates in Flow Conditions publish opaque frontiers without executing Lua",
          "[assets][structured-prefetch][flow-prediction][condition][opaque]")
{
    auto document = scene_prediction_test_document();
    auto& slices = document["flowPrediction"]["slices"];
    auto decision = std::ranges::find_if(
        slices.array_range().begin(), slices.array_range().end(), [](const auto& slice) {
            return slice["point"]["kind"] == "scene-step" &&
                   slice["point"]["scene"]["id"] == "prediction-decision" &&
                   slice["point"]["stepId"] == "decision-branch";
        });
    REQUIRE(decision != slices.array_range().end());
    (*decision)["condition"] = jsoncons::json::object({
        {"kind", "not"},
        {"condition",
         jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "dynamic_slice_gate()"}})},
    });
    (*decision)["control"]["branches"][0]["condition"] = jsoncons::json::object({
        {"kind", "all"},
        {"conditions",
         jsoncons::json::array({jsoncons::json::object({{"kind", "always"}}),
                                jsoncons::json::object({{"kind", "lua-predicate"},
                                                        {"source", "dynamic_branch_gate()"}})})},
    });

    auto package = package_from_document(std::move(document), "scene-lua-condition-opacity.json");
    runtime::FlowPredictor predictor(package.project());
    const auto projection = predictor.predict(runtime::ActiveScenePredictionRoot{
        .scene = id<core::SceneId>("prediction-decision"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("decision-branch"),
                                             core::SceneStepReady{}, true}});

    REQUIRE(projection.diagnostics.empty());
    CHECK(std::ranges::any_of(projection.opaque_frontiers, [](const auto& frontier) {
        const auto* point =
            std::get_if<core::compiled::SceneStepPredictionPoint>(&frontier.attachment_point);
        return point != nullptr && point->scene == id<core::SceneId>("prediction-decision") &&
               point->step == id<core::SceneStepId>("decision-branch");
    }));
}

TEST_CASE("active Scene choice prediction resumes after an awaited effect frontier",
          "[assets][structured-prefetch][flow-prediction][scene][choice][wait]")
{
    auto document = scene_prediction_test_document();
    auto& option = document["flowPrediction"]["slices"][20]["control"]["options"][0];
    option["programs"] = jsoncons::json::array(
        {jsoncons::json(jsoncons::json::array({jsoncons::json::object({{"kind", "opaque"}})}))});
    auto package = package_from_document(std::move(document), "scene-choice-wait-prediction.json");
    runtime::FlowPredictor predictor(package.project());

    const auto root = [&](bool awaiting_completion) {
        return runtime::ActiveScenePredictionRoot{
            .scene = id<core::SceneId>("prediction-decision"),
            .position = core::SceneFramePosition{
                id<core::SceneStepId>("decision-choice"),
                core::SceneChoiceEffectPosition{id<core::SceneChoiceOptionId>("choice-a"), 0,
                                                awaiting_completion},
                true}};
    };
    const auto active = predictor.predict(root(false));
    CHECK(std::ranges::any_of(active.opaque_frontiers, [](const auto& frontier) {
        const auto* point =
            std::get_if<core::compiled::SceneStepPredictionPoint>(&frontier.attachment_point);
        return point != nullptr && point->step == id<core::SceneStepId>("decision-choice");
    }));

    const auto waiting = predictor.predict(root(true));
    CHECK_FALSE(std::ranges::any_of(waiting.opaque_frontiers, [](const auto& frontier) {
        const auto* point =
            std::get_if<core::compiled::SceneStepPredictionPoint>(&frontier.attachment_point);
        return point != nullptr && point->step == id<core::SceneStepId>("decision-choice");
    }));
    const auto target = std::ranges::find_if(waiting.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-prediction-choice-a");
    });
    REQUIRE(target != waiting.entries.end());
    CHECK(target->confidence == runtime::FlowPredictionConfidence::Alternative);
    CHECK(target->execution_distance >= 3);
}

TEST_CASE(
    "typed gameplay mutations invalidate non-global prediction facts before downstream branches",
    "[assets][structured-prefetch][flow-prediction][condition][projection]")
{
    const auto trait_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "trait-presence"},
         {"owner", jsoncons::json::object(
                       {{"kind", "interactable"},
                        {"interactable",
                         jsoncons::json::object({{"kind", "interactable"}, {"id", "wallet"}})}})},
         {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
         {"present", true}}));
    const auto amend_branch = [&](jsoncons::json& document, bool invalidate) {
        for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
            if (slice["point"]["kind"] != "scene-step" ||
                slice["point"]["scene"]["id"] != "prediction-decision" ||
                slice["point"]["stepId"] != "decision-branch")
                continue;
            slice["control"]["branches"][0]["condition"] = trait_condition;
            slice["program"] =
                invalidate ? jsoncons::json::array(
                                 {jsoncons::json::object({{"kind", "invalidate-condition-facts"}})})
                           : jsoncons::json::array();
            return;
        }
        FAIL("prediction decision branch slice is missing");
    };
    const auto branch_condition = [](const core::CompiledProject& project) -> core::Condition {
        REQUIRE(project.flow_prediction());
        for (const auto& slice : project.flow_prediction()->slices) {
            const auto* point = std::get_if<core::compiled::SceneStepPredictionPoint>(&slice.point);
            if (point == nullptr || point->scene != id<core::SceneId>("prediction-decision") ||
                point->step != id<core::SceneStepId>("decision-branch"))
                continue;
            const auto* control =
                std::get_if<core::compiled::FlowPredictionBranchControl>(&slice.control);
            REQUIRE(control != nullptr);
            REQUIRE_FALSE(control->branches.empty());
            return control->branches.front().condition;
        }
        FAIL("decoded prediction decision branch slice is missing");
        return core::Condition{core::Always{}};
    };
    const auto has_asset = [](const runtime::FlowPredictionProjection& projection,
                              std::string_view asset) {
        return std::ranges::any_of(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    const runtime::ActiveScenePredictionRoot root{
        .scene = id<core::SceneId>("prediction-decision"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("decision-branch"),
                                             core::SceneStepReady{}, true}};

    auto known_document = scene_prediction_test_document();
    amend_branch(known_document, false);
    auto known_package = package_from_document(std::move(known_document), "known-typed-fact.json");
    const auto known_condition = branch_condition(known_package.project());
    const auto known_projection =
        runtime::FlowPredictor(known_package.project())
            .predict(root,
                     runtime::FlowPredictionContext{.condition_facts = {{known_condition, true}}});
    REQUIRE(known_projection.diagnostics.empty());
    CHECK(has_asset(known_projection, "image-prediction-branch-expected"));
    CHECK_FALSE(has_asset(known_projection, "image-prediction-branch-alternative"));

    auto invalidated_document = scene_prediction_test_document();
    amend_branch(invalidated_document, true);
    auto invalidated_package =
        package_from_document(std::move(invalidated_document), "invalidated-typed-fact.json");
    const auto invalidated_condition = branch_condition(invalidated_package.project());
    const auto invalidated_projection =
        runtime::FlowPredictor(invalidated_package.project())
            .predict(root, runtime::FlowPredictionContext{
                               .condition_facts = {{invalidated_condition, true}}});
    REQUIRE(invalidated_projection.diagnostics.empty());
    CHECK(has_asset(invalidated_projection, "image-prediction-branch-expected"));
    CHECK(has_asset(invalidated_projection, "image-prediction-branch-alternative"));
}

TEST_CASE("deterministic typed mutation projects a changed non-global fact into a later branch",
          "[assets][structured-prefetch][flow-prediction][condition][projection][typed]")
{
    const auto trait_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "trait-presence"},
         {"owner", jsoncons::json::object(
                       {{"kind", "interactable"},
                        {"interactable",
                         jsoncons::json::object({{"kind", "interactable"}, {"id", "wallet"}})}})},
         {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
         {"present", true}}));
    auto document = scene_prediction_test_document();
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        if (slice["point"]["kind"] != "scene-step" ||
            slice["point"]["scene"]["id"] != "prediction-decision" ||
            slice["point"]["stepId"] != "decision-branch")
            continue;
        slice["control"]["branches"][0]["condition"] = trait_condition;
        slice["program"] = jsoncons::json::array({jsoncons::json::object(
            {{"kind", "set-trait-presence"},
             {"owner", jsoncons::json::object(
                           {{"kind", "interactable"},
                            {"interactable", jsoncons::json::object(
                                                 {{"kind", "interactable"}, {"id", "wallet"}})}})},
             {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
             {"present", true}})});
        break;
    }

    auto package = package_from_document(std::move(document), "projected-typed-fact.json");
    REQUIRE(package.project().flow_prediction());
    const auto branch =
        std::ranges::find_if(package.project().flow_prediction()->slices, [](const auto& slice) {
            const auto* point = std::get_if<core::compiled::SceneStepPredictionPoint>(&slice.point);
            return point != nullptr && point->scene == id<core::SceneId>("prediction-decision") &&
                   point->step == id<core::SceneStepId>("decision-branch");
        });
    REQUIRE(branch != package.project().flow_prediction()->slices.end());
    const auto* control =
        std::get_if<core::compiled::FlowPredictionBranchControl>(&branch->control);
    REQUIRE(control != nullptr);
    REQUIRE_FALSE(control->branches.empty());
    const auto projection =
        runtime::FlowPredictor(package.project())
            .predict(runtime::ActiveScenePredictionRoot{
                .scene = id<core::SceneId>("prediction-decision"),
                .position = core::SceneFramePosition{id<core::SceneStepId>("decision-branch"),
                                                     core::SceneStepReady{}, true}});
    REQUIRE(projection.diagnostics.empty());
    const auto has_asset = [&](std::string_view asset) {
        return std::ranges::any_of(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    CHECK(has_asset("image-prediction-branch-expected"));
    CHECK_FALSE(has_asset("image-prediction-branch-alternative"));
}

TEST_CASE("context-bound typed mutation operands widen without a binding environment",
          "[assets][structured-prefetch][flow-prediction][condition][projection][binding]")
{
    const auto slot_owner = jsoncons::json(
        jsoncons::json::object({{"kind", "interaction-slot"}, {"slotId", "target"}}));
    const auto trait_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "trait-presence"},
         {"owner", slot_owner},
         {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
         {"present", true}}));
    auto document = scene_prediction_test_document();
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        if (noveltea::core::json_access::value_or(slice["point"], "kind", std::string("")) !=
                "scene-step" ||
            noveltea::core::json_access::value_or(slice["point"]["scene"], "id", std::string("")) !=
                "prediction-decision" ||
            noveltea::core::json_access::value_or(slice["point"], "stepId", std::string("")) !=
                "decision-branch")
            continue;
        slice["control"]["branches"][0]["condition"] = trait_condition;
        slice["program"] = jsoncons::json::array({jsoncons::json::object(
            {{"kind", "set-trait-presence"},
             {"owner", slot_owner},
             {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
             {"present", true}})});
        break;
    }

    auto package = package_from_document(std::move(document), "context-bound-projection.json");
    const auto projection =
        runtime::FlowPredictor(package.project())
            .predict(runtime::ActiveScenePredictionRoot{
                .scene = id<core::SceneId>("prediction-decision"),
                .position = core::SceneFramePosition{id<core::SceneStepId>("decision-branch"),
                                                     core::SceneStepReady{}, true}});
    REQUIRE(projection.diagnostics.empty());
    const auto find_asset = [&](std::string_view asset) {
        return std::ranges::find_if(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    const auto expected = find_asset("image-prediction-branch-expected");
    const auto alternative = find_asset("image-prediction-branch-alternative");
    REQUIRE(expected != projection.entries.end());
    REQUIRE(alternative != projection.entries.end());
    CHECK(expected->confidence == runtime::FlowPredictionConfidence::Alternative);
    CHECK(alternative->confidence == runtime::FlowPredictionConfidence::Alternative);
}

TEST_CASE("active Interaction bindings project slot-targeted mutations into later Conditions",
          "[assets][structured-prefetch][flow-prediction][condition][projection][binding]")
{
    auto document = read_compiled_project_golden("interaction-program");
    const auto slot_owner = jsoncons::json(
        jsoncons::json::object({{"kind", "interaction-slot"}, {"slotId", "target"}}));
    const auto trait_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "trait-presence"},
         {"owner", slot_owner},
         {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
         {"present", true}}));
    auto& groups = document["flowPrediction"]["dependencyGroups"];
    const auto scene_group = groups.size();
    groups.push_back(jsoncons::json::array({jsoncons::json::object(
        {{"kind", "asset"},
         {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})}));
    const auto dialogue_group = groups.size();
    groups.push_back(jsoncons::json::array({jsoncons::json::object(
        {{"kind", "asset"},
         {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})}})}));

    for (auto& verb : document["definitions"]["verbs"].array_range()) {
        if (verb["id"] != "unlock")
            continue;
        verb["defaultProgram"]["instructions"] = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "slot-trait"},
                  {"kind", "add-trait"},
                  {"owner", slot_owner},
                  {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})}}),
             jsoncons::json::object(
                 {{"id", "slot-branch"},
                  {"kind", "if"},
                  {"condition", trait_condition},
                  {"then", jsoncons::json::array({jsoncons::json::object(
                               {{"id", "slot-true"},
                                {"kind", "call-scene"},
                                {"scene", jsoncons::json::object(
                                              {{"kind", "scene"}, {"id", "opening"}})}})})},
                  {"else", jsoncons::json::array({jsoncons::json::object(
                               {{"id", "slot-false"},
                                {"kind", "call-dialogue"},
                                {"dialogue", jsoncons::json::object(
                                                 {{"kind", "dialogue"}, {"id", "intro"}})}})})}})});
    }

    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-entry" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "opening")
            slice["dependencyGroups"] = jsoncons::json::array({jsoncons::json(scene_group)});
        else if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                     "dialogue-entry" &&
                 noveltea::core::json_access::value_or(point["dialogue"], "id", std::string("")) ==
                     "intro")
            slice["dependencyGroups"] = jsoncons::json::array({jsoncons::json(dialogue_group)});
        else if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                     "verb-default" &&
                 noveltea::core::json_access::value_or(point["verb"], "id", std::string("")) ==
                     "unlock") {
            slice["program"] = jsoncons::json::array(
                {jsoncons::json::object(
                     {{"commandId", "slot-trait"},
                      {"kind", "set-trait-presence"},
                      {"owner", slot_owner},
                      {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
                      {"present", true}}),
                 jsoncons::json::object(
                     {{"commandId", "slot-branch"},
                      {"kind", "if"},
                      {"condition", trait_condition},
                      {"thenCommands",
                       jsoncons::json::array({jsoncons::json::object(
                           {{"kind", "call-scene"},
                            {"scene",
                             jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}})})},
                      {"elseCommands",
                       jsoncons::json::array({jsoncons::json::object(
                           {{"kind", "call-dialogue"},
                            {"dialogue", jsoncons::json::object(
                                             {{"kind", "dialogue"}, {"id", "intro"}})}})})}})});
        }
    }

    auto decoded = core::decode_compiled_project(document, "interaction-slot-projection.json");
    REQUIRE(decoded);
    auto project = std::move(decoded).value();
    const runtime::ActiveInteractionPredictionRoot root{
        .program = core::VerbDefaultProgramRef{id<core::VerbId>("unlock")},
        .position =
            core::InteractionFramePosition{
                .next_instruction = id<core::InteractionInstructionId>("slot-trait"),
                .fallback_stage = core::InteractionFallbackStage::VerbDefault,
                .outcome = core::InteractionExecutionOutcome::Pending,
                .awaiting_completion = false},
        .interaction_bindings = {{id<core::VerbSlotId>("target"),
                                  core::compiled::InteractableInteractionSubject{
                                      id<core::InteractableInstanceId>("key")}}},
        .command_results = {},
        .condition_facts = {}};
    const auto projection = runtime::FlowPredictor(project).predict(root);
    REQUIRE(projection.diagnostics.empty());
    const auto has_asset = [&](std::string_view asset) {
        return std::ranges::any_of(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    CHECK(has_asset("image-main"));
    CHECK_FALSE(has_asset("audio-voice"));
    CHECK(projection.context_requirements.condition_facts.empty());
}

TEST_CASE("typed identity mutations invalidate inventory quantity facts they may change",
          "[assets][structured-prefetch][flow-prediction][condition][projection][inventory]")
{
    auto document = scene_prediction_test_document();
    const auto inventory_condition = jsoncons::json(jsoncons::json::object(
        {{"kind", "inventory-quantity-comparison"},
         {"inventory",
          jsoncons::json::object(
              {{"kind", "inventory"},
               {"inventory",
                jsoncons::json::object({{"owner", jsoncons::json::object({{"kind", "project"}})},
                                        {"inventoryId", "player"}})}})},
         {"matcher",
          jsoncons::json::object(
              {{"traits", jsoncons::json::array()},
               {"properties", jsoncons::json::array()},
               {"exact", jsoncons::json::object(
                             {{"kind", "interactable"},
                              {"interactable", jsoncons::json::object({{"kind", "interactable"},
                                                                       {"id", "key"}})}})}})},
         {"operator", "greater-equal"},
         {"quantity", 1}}));
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        if (noveltea::core::json_access::value_or(slice["point"], "kind", std::string("")) !=
                "scene-step" ||
            noveltea::core::json_access::value_or(slice["point"]["scene"], "id", std::string("")) !=
                "prediction-decision" ||
            noveltea::core::json_access::value_or(slice["point"], "stepId", std::string("")) !=
                "decision-branch")
            continue;
        slice["control"]["branches"][0]["condition"] = inventory_condition;
        slice["program"] = jsoncons::json::array({jsoncons::json::object(
            {{"kind", "set-location"},
             {"subject", jsoncons::json::object(
                             {{"kind", "interactable"},
                              {"interactable", jsoncons::json::object(
                                                   {{"kind", "interactable"}, {"id", "key"}})}})},
             {"location",
              jsoncons::json::object(
                  {{"kind", "room"},
                   {"room", jsoncons::json::object(
                                {{"kind", "room"},
                                 {"room", jsoncons::json::object(
                                              {{"kind", "room"}, {"id", "start"}})}})}})}})});
        break;
    }
    auto package = package_from_document(std::move(document), "inventory-fact-invalidation.json");
    REQUIRE(package.project().flow_prediction());

    std::optional<core::Condition> condition;
    for (const auto& slice : package.project().flow_prediction()->slices) {
        const auto* point = std::get_if<core::compiled::SceneStepPredictionPoint>(&slice.point);
        if (point == nullptr || point->scene != id<core::SceneId>("prediction-decision") ||
            point->step != id<core::SceneStepId>("decision-branch"))
            continue;
        const auto* control =
            std::get_if<core::compiled::FlowPredictionBranchControl>(&slice.control);
        REQUIRE(control);
        REQUIRE_FALSE(control->branches.empty());
        condition = control->branches.front().condition;
        break;
    }
    REQUIRE(condition);

    const runtime::ActiveScenePredictionRoot root{
        .scene = id<core::SceneId>("prediction-decision"),
        .position = core::SceneFramePosition{id<core::SceneStepId>("decision-branch"),
                                             core::SceneStepReady{}, true}};
    const auto projection =
        runtime::FlowPredictor(package.project())
            .predict(root, runtime::FlowPredictionContext{.condition_facts = {{*condition, true}}});
    const auto has_asset = [&](std::string_view asset) {
        return std::ranges::any_of(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    CHECK(has_asset("image-prediction-branch-expected"));
    CHECK(has_asset("image-prediction-branch-alternative"));
}

TEST_CASE("Ordered prediction branches do not retain fallback after a definitely true branch",
          "[assets][structured-prefetch][flow-prediction][scene][condition][ordered]")
{
    auto document = scene_prediction_test_document();
    auto& control = document["flowPrediction"]["slices"][17]["control"];
    control["branches"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"condition",
               jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "unknown_first()"}})},
              {"target", 18}}),
         jsoncons::json::object(
             {{"condition", jsoncons::json::object({{"kind", "always"}})}, {"target", 19}})});
    // Slice 0 has a unique child-stage dependency. It is impossible once the second ordered branch
    // is statically true, even though the first branch remains an alternative.
    control["fallback"] = 0;

    auto package = package_from_document(std::move(document), "ordered-prediction-branch.json");
    runtime::FlowPredictor predictor(package.project());
    const auto projection =
        predictor.predict(core::compiled::Entrypoint{id<core::SceneId>("prediction-decision")});

    const auto find_asset = [&](std::string_view asset) {
        return std::ranges::find_if(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    CHECK(find_asset("image-prediction-branch-alternative") != projection.entries.end());
    CHECK(find_asset("image-prediction-branch-expected") != projection.entries.end());
    CHECK(find_asset("image-prediction-child-stage") == projection.entries.end());
}

TEST_CASE("Flow prediction bounds pathological acyclic expansion before planner resolution",
          "[assets][structured-prefetch][flow-prediction][ceiling]")
{
    auto document = read_compiled_project_golden("scene-program");
    jsoncons::json slices = jsoncons::json::array();
    constexpr std::size_t slice_count = 4100;
    for (std::size_t index = 0; index < slice_count; ++index) {
        jsoncons::json point =
            index == 0
                ? jsoncons::json(jsoncons::json::object(
                      {{"kind", "scene-entry"},
                       {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}}))
                : jsoncons::json(jsoncons::json::object(
                      {{"kind", "scene-step"},
                       {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})},
                       {"stepId", "bounded-" + std::to_string(index)}}));
        slices.push_back(jsoncons::json::object(
            {{"point", std::move(point)},
             {"dependencyGroups", jsoncons::json::array({jsoncons::json(0)})},
             {"conditionFalseSuccessor", nullptr},
             {"control", jsoncons::json::object(
                             {{"kind", "sequential"},
                              {"successor", index + 1 < slice_count ? jsoncons::json(index + 1)
                                                                    : jsoncons::json(nullptr)}})},
             {"frontier", "normal"},
             {"program", jsoncons::json::array()}}));
    }
    document["flowPrediction"] = jsoncons::json::object({
        {"dependencyGroups",
         jsoncons::json::array({jsoncons::json(jsoncons::json::array({jsoncons::json::object(
             {{"kind", "asset"},
              {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})}))})},
        {"slices", std::move(slices)},
    });

    auto package = package_from_document(std::move(document), "bounded-flow-prediction.json");
    runtime::FlowPredictor predictor(package.project());
    const auto projection =
        predictor.predict(core::compiled::Entrypoint{id<core::SceneId>("opening")});
    CHECK_FALSE(projection.entries.empty());
    CHECK(projection.entries.size() <= runtime::FlowPredictor::structural_ceiling);
    CHECK(std::ranges::any_of(projection.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == "assets.flow_prediction_structural_limit";
    }));
}

TEST_CASE("Dialogue prediction starts at the live execution slice and preserves semantic horizons",
          "[assets][structured-prefetch][flow-prediction][dialogue]")
{
    auto package =
        package_from_document(dialogue_prediction_test_document(), "dialogue-prediction-test.json");
    runtime::FlowPredictor predictor(package.project());
    const auto find_asset = [](const runtime::FlowPredictionProjection& projection,
                               std::string_view asset) {
        return std::ranges::find_if(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };

    const auto prospective =
        predictor.predict(core::compiled::Entrypoint{id<core::DialogueId>("intro")});
    REQUIRE(prospective.diagnostics.empty());
    CHECK(find_asset(prospective, "image-dialogue-before") != prospective.entries.end());

    const auto active = predictor.predict(
        runtime::ActiveDialoguePredictionRoot{
            .dialogue = id<core::DialogueId>("intro"),
            .position =
                core::DialogueFramePosition{id<core::DialogueBlockId>("start"),
                                            id<core::DialogueSegmentId>("localized-line"),
                                            std::nullopt,
                                            core::DialogueFramePosition::Stage::PresentSegment}},
        runtime::FlowPredictionContext{
            .global_properties = {
                {id<core::PropertyId>("count"), core::RuntimeValue{std::int64_t{0}}}}});
    REQUIRE(active.diagnostics.empty());
    const auto current = find_asset(active, "image-dialogue-current");
    const auto after = find_asset(active, "image-dialogue-after");
    REQUIRE(current != active.entries.end());
    REQUIRE(after != active.entries.end());
    CHECK(current->execution_distance == 0);
    CHECK(current->confidence == runtime::FlowPredictionConfidence::Expected);
    CHECK(after->execution_distance > current->execution_distance);
    CHECK(after->confidence == runtime::FlowPredictionConfidence::Alternative);
    CHECK(find_asset(active, "image-dialogue-before") == active.entries.end());

    const auto active_effect = predictor.predict(runtime::ActiveDialoguePredictionRoot{
        .dialogue = id<core::DialogueId>("intro"),
        .position = core::DialogueFramePosition{
            id<core::DialogueBlockId>("start"), id<core::DialogueSegmentId>("inline-line"),
            std::nullopt, core::DialogueFramePosition::Stage::ApplySegmentEffects, 1}});
    REQUIRE(active_effect.diagnostics.empty());
    CHECK(find_asset(active_effect, "image-dialogue-effect-zero") == active_effect.entries.end());
    const auto effect_one = find_asset(active_effect, "image-dialogue-effect-one");
    REQUIRE(effect_one != active_effect.entries.end());
    CHECK(effect_one->execution_distance == 0);
}

TEST_CASE("Dialogue nested effect prediction resumes from the exact generated command cursor",
          "[assets][structured-prefetch][flow-prediction][dialogue][effects]")
{
    auto document = dialogue_prediction_test_document();
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) !=
                "dialogue-position" ||
            noveltea::core::json_access::value_or(point["dialogue"], "id", std::string("")) !=
                "intro" ||
            noveltea::core::json_access::value_or(point, "stage", std::string("")) !=
                "apply-segment-effects" ||
            noveltea::core::json_access::value_or(point, "segmentId", std::string("")) !=
                "inline-line" ||
            noveltea::core::json_access::value_or(point, "cursor", 0U) != 0U)
            continue;
        slice["program"] = jsoncons::json::array({
            jsoncons::json::object(
                {{"commandId", "outer-if"},
                 {"kind", "if"},
                 {"condition", jsoncons::json::object(
                                   {{"kind", "lua-predicate"}, {"source", "unknown_branch()"}})},
                 {"thenCommands", jsoncons::json::array({jsoncons::json::object(
                                      {{"commandId", "nested-call"},
                                       {"kind", "call-scene"},
                                       {"scene", jsoncons::json::object(
                                                     {{"kind", "scene"}, {"id", "opening"}})}})})},
                 {"elseCommands", jsoncons::json::array()}}),
        });
        break;
    }
    auto package = package_from_document(std::move(document), "dialogue-nested-effect.json");
    runtime::FlowPredictor predictor(package.project());
    const auto projection = predictor.predict(runtime::ActiveDialoguePredictionRoot{
        .dialogue = id<core::DialogueId>("intro"),
        .position = core::DialogueFramePosition{
            id<core::DialogueBlockId>("start"), id<core::DialogueSegmentId>("inline-line"),
            std::nullopt, core::DialogueFramePosition::Stage::ApplySegmentEffects, 0, false, 0, 0,
            id<core::InteractionInstructionId>("nested-call")}});
    REQUIRE(projection.diagnostics.empty());
    const auto child = std::ranges::find_if(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-dialogue-child");
    });
    REQUIRE(child != projection.entries.end());
    CHECK(child->confidence == runtime::FlowPredictionConfidence::Expected);
}

TEST_CASE("Dialogue choices expose enabled outcomes as alternatives without guessing selection",
          "[assets][structured-prefetch][flow-prediction][dialogue][choice]")
{
    auto package = package_from_document(dialogue_prediction_test_document(),
                                         "dialogue-choice-prediction.json");
    runtime::FlowPredictor predictor(package.project());
    const auto has_asset = [](const runtime::FlowPredictionProjection& projection,
                              std::string_view asset) {
        return std::ranges::find_if(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    const runtime::ActiveDialoguePredictionRoot choice_root{
        .dialogue = id<core::DialogueId>("intro"),
        .position = core::DialogueFramePosition{
            id<core::DialogueBlockId>("choice"), std::nullopt, std::nullopt,
            core::DialogueFramePosition::Stage::PresentChoices}};

    const auto enabled = predictor.predict(
        choice_root,
        runtime::FlowPredictionContext{
            .global_properties = {{id<core::PropertyId>("flag"), core::RuntimeValue{true}}}});
    REQUIRE(enabled.diagnostics.empty());
    const auto redirect = has_asset(enabled, "image-dialogue-choice-redirect");
    const auto opaque = has_asset(enabled, "image-dialogue-choice-final");
    REQUIRE(redirect != enabled.entries.end());
    REQUIRE(opaque != enabled.entries.end());
    CHECK(redirect->confidence == runtime::FlowPredictionConfidence::Alternative);
    CHECK(opaque->confidence == runtime::FlowPredictionConfidence::Alternative);

    const auto disabled = predictor.predict(
        choice_root,
        runtime::FlowPredictionContext{
            .global_properties = {{id<core::PropertyId>("flag"), core::RuntimeValue{false}}}});
    REQUIRE(disabled.diagnostics.empty());
    CHECK(has_asset(disabled, "image-dialogue-choice-redirect") == disabled.entries.end());
    CHECK(has_asset(disabled, "image-dialogue-choice-final") != disabled.entries.end());
}

TEST_CASE(
    "Dialogue child Flow runs before retained continuation and cyclic child topology terminates",
    "[assets][structured-prefetch][flow-prediction][dialogue][cycle]")
{
    auto document = dialogue_prediction_test_document();
    for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
        const auto& point = slice["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-terminal" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "opening") {
            slice["program"] = jsoncons::json::array({jsoncons::json::object(
                {{"kind", "call-dialogue"},
                 {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}})});
            break;
        }
    }
    auto package = package_from_document(std::move(document), "dialogue-child-cycle.json");
    runtime::FlowPredictor predictor(package.project());
    const auto projection = predictor.predict(runtime::ActiveDialoguePredictionRoot{
        .dialogue = id<core::DialogueId>("intro"),
        .position = core::DialogueFramePosition{
            id<core::DialogueBlockId>("start"), id<core::DialogueSegmentId>("dialogue-lua"),
            std::nullopt, core::DialogueFramePosition::Stage::PresentSegment}});
    REQUIRE(projection.diagnostics.empty());
    const auto find_asset = [&](std::string_view asset) {
        return std::ranges::find_if(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>(std::string(asset));
        });
    };
    const auto child = find_asset("image-dialogue-child");
    const auto continuation = find_asset("image-dialogue-continuation");
    REQUIRE(child != projection.entries.end());
    REQUIRE(continuation != projection.entries.end());
    CHECK(child->execution_distance < continuation->execution_distance);
    CHECK(projection.entries.size() < 128);
}

TEST_CASE("Dialogue completion follows Dialogue and Room targets through the generated index",
          "[assets][structured-prefetch][flow-prediction][dialogue][completion]")
{
    auto package =
        package_from_document(dialogue_prediction_test_document(), "dialogue-completion.json");
    runtime::FlowPredictor predictor(package.project());
    const auto direct = predictor.predict(runtime::ActiveDialoguePredictionRoot{
        .dialogue = id<core::DialogueId>("epilogue"),
        .position = core::DialogueFramePosition{id<core::DialogueBlockId>("epilogue-block"),
                                                std::nullopt, std::nullopt,
                                                core::DialogueFramePosition::Stage::Complete}});
    REQUIRE(direct.diagnostics.empty());
    const auto find_room = [](const runtime::FlowPredictionProjection& projection) {
        return std::ranges::find_if(projection.entries, [](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>("image-dialogue-room-completion");
        });
    };
    const auto direct_room = find_room(direct);
    REQUIRE(direct_room != direct.entries.end());
    CHECK(direct_room->confidence == runtime::FlowPredictionConfidence::Expected);

    const auto transitive = predictor.predict(runtime::ActiveDialoguePredictionRoot{
        .dialogue = id<core::DialogueId>("intro"),
        .position = core::DialogueFramePosition{id<core::DialogueBlockId>("choice"), std::nullopt,
                                                std::nullopt,
                                                core::DialogueFramePosition::Stage::Complete}});
    REQUIRE(transitive.diagnostics.empty());
    const auto transitive_room = find_room(transitive);
    REQUIRE(transitive_room != transitive.entries.end());
    CHECK(transitive_room->confidence == runtime::FlowPredictionConfidence::Alternative);
}

TEST_CASE("Scene prediction terminates cyclic generated topology without executing gameplay",
          "[assets][structured-prefetch][flow-prediction][scene][cycle]")
{
    auto document = scene_prediction_test_document();
    auto& slices = document["flowPrediction"]["slices"];
    std::optional<std::size_t> entry_index;
    std::optional<std::size_t> terminal_index;
    for (std::size_t index = 0; index < slices.size(); ++index) {
        const auto& point = slices[index]["point"];
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-entry" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "prediction-horizon")
            entry_index = index;
        if (noveltea::core::json_access::value_or(point, "kind", std::string("")) ==
                "scene-terminal" &&
            noveltea::core::json_access::value_or(point["scene"], "id", std::string("")) ==
                "prediction-horizon")
            terminal_index = index;
    }
    REQUIRE(entry_index);
    REQUIRE(terminal_index);
    slices[*terminal_index]["control"] = jsoncons::json(
        jsoncons::json::object({{"kind", "sequential"}, {"successor", *entry_index}}));

    auto package = package_from_document(std::move(document), "scene-program-cycle.json");
    runtime::FlowPredictor predictor(package.project());
    const auto projection =
        predictor.predict(core::compiled::Entrypoint{id<core::SceneId>("prediction-horizon")});
    REQUIRE(projection.diagnostics.empty());
    CHECK(projection.entries.size() < 32);
}

TEST_CASE("prefetch generation replacement releases stale tickets but preserves shared demand",
          "[assets][structured-prefetch]")
{
    PlannerFixture fixture;
    assets::PrefetchPlanner planner(fixture.manager);
    const auto source_generation = fixture.manager.source_generation_on_owner();
    const assets::TextureAssetRequest first{.path = "project:/textures/first.png"};
    const assets::TextureAssetRequest second{.path = "project:/textures/second.png"};

    assets::PrefetchPlan first_plan;
    first_plan.candidates.push_back({.descriptor = descriptor(first, source_generation),
                                     .prediction = assets::PrefetchPredictionKind::ExpectedNext});
    auto first_report = planner.replace_generation_on_owner(first_plan);
    REQUIRE(first_report);
    const auto first_generation = first_report.value().generation;

    auto demand = fixture.manager.request_texture(first, assets::AssetRequestReason::Demand);
    REQUIRE(demand);

    assets::PrefetchPlan second_plan;
    second_plan.candidates.push_back({.descriptor = descriptor(second, source_generation),
                                      .prediction = assets::PrefetchPredictionKind::ExpectedNext});
    auto second_report = planner.replace_generation_on_owner(second_plan);
    REQUIRE(second_report);
    CHECK(second_report.value().generation.valid());
    CHECK(second_report.value().generation != first_generation);
    CHECK(planner.active_generation_on_owner() == second_report.value().generation);
    CHECK(planner.retained_ticket_count_on_owner() == 1);

    fixture.run_until_idle();
    CHECK(demand.value().state() == assets::AssetRequestState::Ready);
    auto lease = std::move(demand).value().take_ready();
    REQUIRE(lease);

    const auto second_key = assets::make_texture_cache_key(second, source_generation);
    CHECK(fixture.residency->classification_on_owner(second_key) == assets::ResidencyClass::Warm);
    planner.clear_on_owner();
    CHECK(fixture.residency->classification_on_owner(second_key) == assets::ResidencyClass::Cold);
}

TEST_CASE("prefetch generation replacement can reuse Warm capacity from obsolete interests",
          "[assets][structured-prefetch][budget][replacement]")
{
    auto budget = generous_budget();
    budget.prepared_cpu_bytes = 1;
    budget.gpu_bytes = 0;
    budget.audio_bytes = 0;
    budget.warm_prepared_cpu_bytes = 1;
    budget.warm_gpu_bytes = 0;
    budget.warm_audio_bytes = 0;
    PlannerFixture fixture(nullptr, budget);
    assets::PrefetchPlanner planner(fixture.manager);
    const auto generation = fixture.manager.source_generation_on_owner();
    const assets::TextureAssetRequest first{.path = "project:/textures/replaced-first.png"};
    const assets::TextureAssetRequest second{.path = "project:/textures/replaced-second.png"};
    const auto candidate = [&](const assets::TextureAssetRequest& request) {
        return assets::PrefetchCandidate{.descriptor = descriptor(request, generation),
                                         .prediction = assets::PrefetchPredictionKind::ExpectedNext,
                                         .estimated_cost = {.prepared_cpu_bytes = 1},
                                         .cost_estimate =
                                             assets::PrefetchCostEstimateKind::Metadata};
    };

    assets::PrefetchPlan first_plan;
    first_plan.candidates.push_back(candidate(first));
    auto first_report = planner.replace_generation_on_owner(first_plan);
    REQUIRE(first_report);
    REQUIRE(first_report.value().submitted_entries.size() == 1);
    fixture.run_until_idle();

    assets::PrefetchPlan second_plan;
    second_plan.candidates.push_back(candidate(second));
    auto second_report = planner.replace_generation_on_owner(second_plan);
    REQUIRE(second_report);
    CHECK(second_report.value().admission_rejections.empty());
    CHECK(second_report.value().submitted_entries.size() == 1);
    CHECK(planner.retained_ticket_count_on_owner() == 1);
    CHECK(std::ranges::find(fixture.recorder.calls,
                            "texture:project:/textures/replaced-second.png") !=
          fixture.recorder.calls.end());
    fixture.run_until_idle();
    CHECK(fixture.manager.prefetch_residency_class_on_owner(
              assets::make_texture_cache_key(second, generation)) == assets::ResidencyClass::Warm);
}

TEST_CASE("Flow prefetch planner ranks usefulness before cost and admits only the Warm fit",
          "[assets][structured-prefetch][flow-prediction][budget]")
{
    auto budget = generous_budget();
    budget.gpu_bytes = 100;
    budget.warm_gpu_bytes = 50;
    PlannerFixture fixture(nullptr, budget);
    assets::PrefetchPlanner planner(fixture.manager);
    const auto generation = fixture.manager.source_generation_on_owner();

    const auto candidate = [&](std::string path, std::size_t distance, std::size_t execution_order,
                               std::size_t dependency_priority, std::uint64_t gpu_bytes) {
        return assets::PrefetchCandidate{
            .descriptor =
                descriptor(assets::TextureAssetRequest{.path = std::move(path)}, generation),
            .prediction = assets::PrefetchPredictionKind::ExpectedNext,
            .execution_distance = distance,
            .execution_order = execution_order,
            .dependency_priority = dependency_priority,
            .estimated_cost = {.gpu_bytes = gpu_bytes},
            .cost_estimate = assets::PrefetchCostEstimateKind::Metadata,
        };
    };

    assets::PrefetchPlan plan;
    plan.candidates = {
        candidate("project:/textures/far-cheap.png", 3, 2, 0, 1),
        candidate("project:/textures/near-expensive.png", 0, 0, 0, 30),
        candidate("project:/textures/near-cheap.png", 0, 0, 0, 10),
        candidate("project:/textures/near-too-large.png", 0, 0, 0, 20),
    };

    const auto report = planner.replace_generation_on_owner(plan);
    REQUIRE(report);
    CHECK(fixture.recorder.calls ==
          std::vector<std::string>{"texture:project:/textures/near-cheap.png",
                                   "texture:project:/textures/near-too-large.png",
                                   "texture:project:/textures/far-cheap.png"});
    REQUIRE(report.value().admission_rejections.size() == 1);
    CHECK(report.value().admission_rejections.front().cache_key ==
          assets::make_texture_cache_key(
              assets::TextureAssetRequest{.path = "project:/textures/near-expensive.png"},
              generation));
    CHECK(report.value().budget_exhausted == false);
    planner.clear_on_owner();
}

TEST_CASE("Flow prefetch planner uses conservative prediction cost without preparing rejected work",
          "[assets][structured-prefetch][flow-prediction][budget]")
{
    auto constrained = generous_budget();
    constrained.prepared_cpu_bytes = 64u * 1024u - 1u;
    constrained.warm_prepared_cpu_bytes = constrained.prepared_cpu_bytes;
    PlannerFixture fixture(nullptr, constrained);
    auto package =
        package_from_document(scene_prediction_test_document(), "unknown-prediction-cost.json");
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto dependency_index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    runtime::FlowPredictionProjection projection;
    projection.entries.push_back({.dependency =
                                      core::compiled::FlowPredictionMaterialDependency{
                                          id<core::MaterialId>("sprite-material")},
                                  .execution_distance = 0,
                                  .confidence = runtime::FlowPredictionConfidence::Expected,
                                  .execution_order = 0,
                                  .dependency_priority = 0,
                                  .provenance = {{core::compiled::SceneEntryPredictionPoint{
                                      id<core::SceneId>("prediction-horizon")}}}});
    const auto plan = assets::resolve_flow_prediction(dependency_index, projection);
    const auto unknown = std::ranges::find_if(plan.candidates, [](const auto& candidate) {
        const auto* material =
            std::get_if<assets::MaterialAssetRequest>(&candidate.descriptor.request);
        return material != nullptr && material->id == "sprite-material";
    });
    REQUIRE(unknown != plan.candidates.end());
    CHECK(unknown->cost_estimate == assets::PrefetchCostEstimateKind::Conservative);
    CHECK(unknown->estimated_cost.prepared_cpu_bytes > 0);
    CHECK_FALSE(unknown->provenance.empty());

    REQUIRE(unknown->estimated_cost.prepared_cpu_bytes > constrained.prepared_cpu_bytes);
    assets::PrefetchPlanner planner(fixture.manager);
    assets::PrefetchPlan one_candidate;
    one_candidate.candidates.push_back(*unknown);
    const auto report = planner.replace_generation_on_owner(one_candidate);
    REQUIRE(report);
    CHECK(report.value().submitted_entries.empty());
    REQUIRE(report.value().admission_rejections.size() == 1);
    CHECK(fixture.recorder.calls.empty());
}

TEST_CASE("mandatory gate expands Flow prediction in Warm-budget-aware waves",
          "[assets][structured-prefetch][flow-prediction][budget][horizon]")
{
    const auto make_document = [] {
        auto document = scene_prediction_test_document();
        for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
            system_layout["layout"] = nullptr;

        auto idle = jsoncons::json(document["definitions"]["scenes"][0]);
        idle["id"] = "prediction-idle";
        idle["program"]["events"] = jsoncons::json::array();
        idle["terminal"] = jsoncons::json::object(
            {{"kind", "continue-dialogue"},
             {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}});
        document["definitions"]["scenes"].push_back(std::move(idle));

        auto wave = jsoncons::json(document["definitions"]["scenes"][0]);
        wave["id"] = "prediction-wave";
        wave["program"]["events"] = jsoncons::json::array();
        wave["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
        document["definitions"]["scenes"].push_back(std::move(wave));
        document["entrypoint"] = jsoncons::json::object({
            {"kind", "scene"},
            {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "prediction-idle"}})},
        });

        auto& prediction = document["flowPrediction"];
        const auto idle_slice = prediction["slices"].size();
        prediction["slices"].push_back(jsoncons::json::object(
            {{"point", jsoncons::json::object(
                           {{"kind", "scene-entry"},
                            {"scene", jsoncons::json::object(
                                          {{"kind", "scene"}, {"id", "prediction-idle"}})}})},
             {"dependencyGroups", jsoncons::json::array()},
             {"conditionFalseSuccessor", nullptr},
             {"control", jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}})},
             {"frontier", "normal"},
             {"program", jsoncons::json::array()}}));
        (void)idle_slice;

        constexpr std::size_t candidate_count = 80;
        const auto first_group = prediction["dependencyGroups"].size();
        const auto first_slice = prediction["slices"].size();
        for (std::size_t index = 0; index < candidate_count; ++index) {
            const auto id = "prediction-wave-" + std::to_string(index);
            document["resources"]["assets"].push_back(
                jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                        {"id", id},
                                        {"kind", "image"},
                                        {"path", "assets/images/" + id + ".png"},
                                        {"sampling", "linear"},
                                        {"width", 64},
                                        {"height", 64}}));
            prediction["dependencyGroups"].push_back(jsoncons::json::array({jsoncons::json::object(
                {{"kind", "asset"},
                 {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", id}})}})}));

            jsoncons::json point =
                index == 0
                    ? jsoncons::json(jsoncons::json::object(
                          {{"kind", "scene-entry"},
                           {"scene", jsoncons::json::object(
                                         {{"kind", "scene"}, {"id", "prediction-wave"}})}}))
                    : jsoncons::json(jsoncons::json::object(
                          {{"kind", "scene-step"},
                           {"scene",
                            jsoncons::json::object({{"kind", "scene"}, {"id", "prediction-wave"}})},
                           {"stepId", "wave-" + std::to_string(index)}}));
            prediction["slices"].push_back(jsoncons::json::object(
                {{"point", std::move(point)},
                 {"dependencyGroups", jsoncons::json::array({jsoncons::json(first_group + index)})},
                 {"conditionFalseSuccessor", nullptr},
                 {"control", jsoncons::json::object(
                                 {{"kind", "sequential"},
                                  {"successor", index + 1 < candidate_count
                                                    ? jsoncons::json(first_slice + index + 1)
                                                    : jsoncons::json(nullptr)}})},
                 {"frontier", "normal"},
                 {"program", jsoncons::json::array()}}));
        }
        return document;
    };

    const auto run = [&](assets::ResidencyBudget budget) {
        PlannerFixture fixture(nullptr, budget);
        auto package = package_from_document(make_document(), "prediction-wave-budget.json");
        const auto generation = fixture.manager.source_generation_on_owner();
        assets::MandatoryAssetGate gate(fixture.manager);
        REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

        core::RuntimePresentationSnapshot snapshot;
        snapshot.revision = core::PresentationSnapshotRevision::from_number(154);
        snapshot.mode = core::PresentationRuntimeMode::Ended;
        REQUIRE(gate.begin_on_owner(snapshot).disposition !=
                assets::MandatoryAssetGateDisposition::Failed);
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto transaction = gate.take_ready_transaction_on_owner();
        REQUIRE(transaction);
        REQUIRE(transaction->commit_on_owner(false));
        fixture.recorder.calls.clear();

        const runtime::ActiveScenePredictionRoot root{.scene = id<core::SceneId>("prediction-wave"),
                                                      .position = core::SceneFramePosition{}};
        CHECK(gate.update_active_scene_prediction_on_owner(&root).empty());
        return fixture.recorder.calls;
    };

    SECTION("a saturated Warm allowance stops after the first prediction wave")
    {
        auto budget = generous_budget();
        budget.prepared_cpu_bytes = 512u * 1024u * 1024u;
        budget.gpu_bytes = 64u * 64u * 4u;
        budget.audio_bytes = 512u * 1024u * 1024u;
        budget.warm_prepared_cpu_bytes = budget.prepared_cpu_bytes;
        budget.warm_gpu_bytes = budget.gpu_bytes;
        budget.warm_audio_bytes = budget.audio_bytes;
        const auto calls = run(budget);
        CHECK(std::ranges::find(calls, "texture:project:/assets/images/prediction-wave-0.png") !=
              calls.end());
        CHECK(std::ranges::find(calls, "texture:project:/assets/images/prediction-wave-64.png") ==
              calls.end());
    }

    SECTION("available Warm capacity expands into later prediction waves")
    {
        const auto calls = run(generous_budget());
        CHECK(std::ranges::find(calls, "texture:project:/assets/images/prediction-wave-79.png") !=
              calls.end());
    }
}

TEST_CASE("mandatory gate deepens ordinary Room exits through Warm-budget-aware prediction waves",
          "[assets][structured-prefetch][flow-prediction][budget][horizon][room-lifecycle]")
{
    const auto make_document = [] {
        auto document = read_compiled_project_golden("interaction-program");
        for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
            system_layout["layout"] = nullptr;
        for (auto& interactable : document["definitions"]["interactables"].array_range()) {
            for (auto& region : interactable["presentation"]["inputRegions"].array_range())
                region["highlight"] = jsoncons::json::object({{"kind", "none"}});
        }

        const auto room_template =
            document["definitions"]["rooms"][document["definitions"]["rooms"].size() - 1];
        auto& prediction = document["flowPrediction"];

        constexpr std::size_t room_count = 70;
        for (std::size_t index = 0; index < room_count; ++index) {
            const auto room_id = "topology-room-" + std::to_string(index);
            const auto asset_id = "topology-image-" + std::to_string(index);
            document["resources"]["assets"].push_back(
                jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                        {"id", asset_id},
                                        {"kind", "image"},
                                        {"path", "assets/images/" + asset_id + ".png"},
                                        {"sampling", "linear"},
                                        {"width", 64},
                                        {"height", 64}}));

            auto room = room_template;
            room["id"] = room_id;
            document["roomStageMounts"][room_id] = jsoncons::json::array();
            const auto exit_condition =
                index == 2
                    ? jsoncons::json(jsoncons::json::object(
                          {{"kind", "global-property-comparison"},
                           {"operator", "truthy"},
                           {"property",
                            jsoncons::json::object({{"kind", "property"}, {"id", "flag"}})}}))
                    : jsoncons::json(jsoncons::json::object({{"kind", "always"}}));
            room["exits"] = jsoncons::json::array({jsoncons::json::object(
                {{"condition", std::move(exit_condition)},
                 {"direction", "east"},
                 {"id", "next-exit"},
                 {"label", jsoncons::json::object(
                               {{"markup", "plain"},
                                {"source",
                                 jsoncons::json::object({{"kind", "inline"}, {"text", "Next"}})}})},
                 {"onRejected", jsoncons::json::array()},
                 {"target",
                  jsoncons::json::object(
                      {{"kind", "room"},
                       {"id", "topology-room-" + std::to_string((index + 1) % room_count)}})},
                 {"transition", nullptr}})});
            if (index == 1) {
                room["exits"].push_back(jsoncons::json::object(
                    {{"condition", jsoncons::json::object({{"kind", "always"}})},
                     {"direction", "west"},
                     {"id", "sibling-exit"},
                     {"label", jsoncons::json::object(
                                   {{"markup", "plain"},
                                    {"source", jsoncons::json::object(
                                                   {{"kind", "inline"}, {"text", "Sibling"}})}})},
                     {"onRejected", jsoncons::json::array()},
                     {"target",
                      jsoncons::json::object({{"kind", "room"}, {"id", "topology-room-0"}})},
                     {"transition", nullptr}}));
            }
            document["definitions"]["rooms"].push_back(std::move(room));

            const auto group = prediction["dependencyGroups"].size();
            prediction["dependencyGroups"].push_back(jsoncons::json::array({jsoncons::json::object(
                {{"kind", "asset"},
                 {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", asset_id}})}})}));
            prediction["slices"].push_back(jsoncons::json::object(
                {{"point",
                  jsoncons::json::object(
                      {{"kind", "room-lifecycle"},
                       {"room", jsoncons::json::object({{"kind", "room"}, {"id", room_id}})},
                       {"stage", "presentation"}})},
                 {"dependencyGroups", jsoncons::json::array({jsoncons::json(group)})},
                 {"conditionFalseSuccessor", nullptr},
                 {"control",
                  jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}})},
                 {"frontier", "normal"},
                 {"program", jsoncons::json::array()}}));
        }
        return document;
    };

    const auto run = [&](assets::ResidencyBudget budget) {
        PlannerFixture fixture(nullptr, budget);
        auto package = package_from_document(make_document(), "room-topology-waves.json");
        const auto generation = fixture.manager.source_generation_on_owner();
        assets::MandatoryAssetGate gate(fixture.manager);
        REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

        core::RuntimePresentationSnapshot snapshot;
        snapshot.revision = core::PresentationSnapshotRevision::from_number(157);
        snapshot.mode = core::PresentationRuntimeMode::Room;
        snapshot.current_room = id<core::RoomId>("topology-room-0");
        REQUIRE(gate.begin_on_owner(snapshot).disposition !=
                assets::MandatoryAssetGateDisposition::Failed);
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto transaction = gate.take_ready_transaction_on_owner();
        REQUIRE(transaction);
        REQUIRE(transaction->commit_on_owner(false));
        fixture.recorder.calls.clear();

        runtime::FlowPredictionContext context;
        context.current_room = id<core::RoomId>("topology-room-0");
        context.prospective_room_entries.push_back(runtime::ProspectiveRoomEntryPredictionRoot{
            .source_room = id<core::RoomId>("topology-room-0"),
            .target_room = id<core::RoomId>("topology-room-1"),
            .source_exit = id<core::RoomExitId>("next-exit"),
            .source_can_leave = core::Condition{},
            .exit_condition = core::Condition{},
            .target_can_enter = core::Condition{}});
        const auto first_wave = runtime::FlowPredictor(package.project(), 64)
                                    .predict(context.prospective_room_entries.front(), context);
        CHECK(std::ranges::any_of(first_wave.diagnostics, [](const auto& diagnostic) {
            return diagnostic.code == "assets.flow_prediction_structural_limit";
        }));
        CHECK(std::ranges::any_of(first_wave.entries, [](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>("topology-image-0");
        }));
        const auto direct_projection =
            runtime::FlowPredictor(package.project(), 128)
                .predict(context.prospective_room_entries.front(), context);
        CHECK(std::ranges::any_of(direct_projection.entries, [](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr &&
                   dependency->asset == id<core::AssetId>("topology-image-69");
        }));
        CHECK(std::ranges::none_of(direct_projection.diagnostics, [](const auto& diagnostic) {
            return diagnostic.code == "assets.flow_prediction_structural_limit";
        }));
        CHECK(std::ranges::find(direct_projection.context_requirements.global_properties,
                                id<core::PropertyId>("flag")) ==
              direct_projection.context_requirements.global_properties.end());
        const auto diagnostics = gate.update_resident_room_prediction_on_owner(nullptr, context);
        CHECK(std::ranges::none_of(diagnostics, [](const auto& diagnostic) {
            return diagnostic.code == "assets.flow_prediction_structural_limit";
        }));
        return fixture.recorder.calls;
    };

    SECTION("saturated Warm capacity prunes before a later Room wave")
    {
        auto budget = generous_budget();
        budget.prepared_cpu_bytes = 512u * 1024u * 1024u;
        budget.gpu_bytes = 64u * 64u * 4u;
        budget.audio_bytes = 512u * 1024u * 1024u;
        budget.warm_prepared_cpu_bytes = budget.prepared_cpu_bytes;
        budget.warm_gpu_bytes = budget.gpu_bytes;
        budget.warm_audio_bytes = budget.audio_bytes;
        const auto calls = run(budget);
        CHECK(std::ranges::find(calls, "texture:project:/assets/images/topology-image-1.png") !=
              calls.end());
        CHECK(std::ranges::find(calls, "texture:project:/assets/images/topology-image-69.png") ==
              calls.end());
    }

    SECTION("available Warm capacity reaches a later ordinary Room hop")
    {
        const auto calls = run(generous_budget());
        CHECK(std::ranges::find(calls, "texture:project:/assets/images/topology-image-69.png") !=
              calls.end());
    }
}

TEST_CASE("ordinary Room topology memoizes redundant states without distorting distance or "
          "carried facts",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle]")
{
    const auto make_base_document = []() {
        auto document = read_compiled_project_golden("interaction-program");
        for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
            system_layout["layout"] = nullptr;
        for (auto& interactable : document["definitions"]["interactables"].array_range()) {
            for (auto& region : interactable["presentation"]["inputRegions"].array_range())
                region["highlight"] = jsoncons::json::object({{"kind", "none"}});
        }
        document["flowPrediction"]["dependencyGroups"] = jsoncons::json::array();
        document["flowPrediction"]["slices"] = jsoncons::json::array();
        document["flowPrediction"]["supplementalHints"] = jsoncons::json::array();
        return document;
    };

    const auto add_image_asset = [](jsoncons::json& document, const std::string& asset_id) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                    {"id", asset_id},
                                    {"kind", "image"},
                                    {"path", "assets/images/" + asset_id + ".png"},
                                    {"sampling", "linear"},
                                    {"width", 64},
                                    {"height", 64}}));
    };

    const auto make_exit = [](std::string exit_id, std::string direction, std::string target_id,
                              jsoncons::json condition =
                                  jsoncons::json::object({{"kind", "always"}})) {
        return jsoncons::json::object(
            {{"condition", std::move(condition)},
             {"direction", std::move(direction)},
             {"id", std::move(exit_id)},
             {"label",
              jsoncons::json::object(
                  {{"markup", "plain"},
                   {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Go"}})}})},
             {"onRejected", jsoncons::json::array()},
             {"target", jsoncons::json::object({{"kind", "room"}, {"id", std::move(target_id)}})},
             {"transition", nullptr}});
    };

    const auto append_room_lifecycle_slices =
        [](jsoncons::json& prediction, const std::string& room_id, const std::string& asset_id,
           jsoncons::json after_enter_program = jsoncons::json::array()) {
            const auto group = prediction["dependencyGroups"].size();
            prediction["dependencyGroups"].push_back(jsoncons::json::array({jsoncons::json::object(
                {{"kind", "asset"},
                 {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", asset_id}})}})}));
            for (const char* stage :
                 {"before-leave", "before-enter", "presentation", "after-leave", "after-enter"}) {
                const bool is_presentation = std::string_view(stage) == "presentation";
                const bool is_after_enter = std::string_view(stage) == "after-enter";
                prediction["slices"].push_back(jsoncons::json::object(
                    {{"point",
                      jsoncons::json::object(
                          {{"kind", "room-lifecycle"},
                           {"room", jsoncons::json::object({{"kind", "room"}, {"id", room_id}})},
                           {"stage", stage}})},
                     {"dependencyGroups", is_presentation
                                              ? jsoncons::json::array({jsoncons::json(group)})
                                              : jsoncons::json::array()},
                     {"conditionFalseSuccessor", nullptr},
                     {"control",
                      jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}})},
                     {"frontier", "normal"},
                     {"program",
                      is_after_enter ? std::move(after_enter_program) : jsoncons::json::array()}}));
            }
        };

    SECTION("dense interconnected cyclic Room graph finishes well below structural_ceiling "
            "without warnings")
    {
        auto document = make_base_document();
        const auto room_template =
            document["definitions"]["rooms"][document["definitions"]["rooms"].size() - 1];
        auto& prediction = document["flowPrediction"];

        constexpr std::size_t room_count = 9;
        constexpr std::array directions{"north", "northeast", "east", "southeast",
                                        "south", "southwest", "west", "northwest"};
        for (std::size_t index = 0; index < room_count; ++index) {
            const auto room_id = "dense-room-" + std::to_string(index);
            const auto asset_id = "dense-image-" + std::to_string(index);
            add_image_asset(document, asset_id);

            auto room = room_template;
            room["id"] = room_id;
            room["exits"] = jsoncons::json::array();
            for (std::size_t target = 0; target < room_count; ++target) {
                if (target == index)
                    continue;
                room["exits"].push_back(make_exit("to-" + std::to_string(target),
                                                  directions[room["exits"].size()],
                                                  "dense-room-" + std::to_string(target)));
            }
            document["definitions"]["rooms"].push_back(std::move(room));
            document["roomStageMounts"][room_id] = jsoncons::json::array();
            append_room_lifecycle_slices(prediction, room_id, asset_id);
        }

        PlannerFixture fixture(nullptr, generous_budget());
        auto package = package_from_document(std::move(document), "dense-room-topology.json");
        const auto generation = fixture.manager.source_generation_on_owner();
        assets::MandatoryAssetGate gate(fixture.manager);
        REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

        core::RuntimePresentationSnapshot snapshot;
        snapshot.revision = core::PresentationSnapshotRevision::from_number(1);
        snapshot.mode = core::PresentationRuntimeMode::Room;
        snapshot.current_room = id<core::RoomId>("dense-room-0");
        REQUIRE(gate.begin_on_owner(snapshot).disposition !=
                assets::MandatoryAssetGateDisposition::Failed);
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto transaction = gate.take_ready_transaction_on_owner();
        REQUIRE(transaction);
        REQUIRE(transaction->commit_on_owner(false));
        fixture.recorder.calls.clear();

        runtime::FlowPredictionContext context;
        context.current_room = id<core::RoomId>("dense-room-0");
        context.prospective_room_entries.push_back(runtime::ProspectiveRoomEntryPredictionRoot{
            .source_room = id<core::RoomId>("dense-room-0"),
            .target_room = id<core::RoomId>("dense-room-1"),
            .source_exit = id<core::RoomExitId>("to-1"),
            .source_can_leave = core::Condition{},
            .exit_condition = core::Condition{},
            .target_can_enter = core::Condition{}});

        const auto projection = runtime::FlowPredictor(package.project(), 64)
                                    .predict(context.prospective_room_entries.front(), context);
        CHECK_FALSE(projection.wave_limit_reached);
        CHECK_FALSE(projection.structural_ceiling_reached);
        CHECK(std::ranges::none_of(projection.diagnostics, [](const auto& diagnostic) {
            return diagnostic.code == "assets.flow_prediction_structural_limit";
        }));
        for (std::size_t index = 0; index < room_count; ++index) {
            const auto expected_asset = id<core::AssetId>("dense-image-" + std::to_string(index));
            CHECK(std::ranges::any_of(projection.entries, [&](const auto& entry) {
                const auto* dependency =
                    std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
                return dependency != nullptr && dependency->asset == expected_asset;
            }));
        }

        const auto diagnostics = gate.update_resident_room_prediction_on_owner(nullptr, context);
        CHECK(std::ranges::none_of(diagnostics, [](const auto& diagnostic) {
            return diagnostic.code == "assets.flow_prediction_structural_limit";
        }));
        CHECK(std::ranges::find(fixture.recorder.calls,
                                "texture:project:/assets/images/dense-image-8.png") !=
              fixture.recorder.calls.end());
    }

    SECTION("distinct carried Global Property states reaching the same Room explore separate exit "
            "branches")
    {
        auto document = make_base_document();
        const auto room_template =
            document["definitions"]["rooms"][document["definitions"]["rooms"].size() - 1];
        auto& prediction = document["flowPrediction"];

        const auto add_room = [&](const std::string& room_id, const std::string& asset_id,
                                  jsoncons::json exits,
                                  jsoncons::json after_enter_program = jsoncons::json::array()) {
            add_image_asset(document, asset_id);
            auto room = room_template;
            room["id"] = room_id;
            room["exits"] = std::move(exits);
            document["definitions"]["rooms"].push_back(std::move(room));
            document["roomStageMounts"][room_id] = jsoncons::json::array();
            append_room_lifecycle_slices(prediction, room_id, asset_id,
                                         std::move(after_enter_program));
        };

        const auto set_flag_program = [](bool value) {
            return jsoncons::json::array({jsoncons::json::object(
                {{"kind", "set-global-property"},
                 {"property", jsoncons::json::object({{"kind", "property"}, {"id", "flag"}})},
                 {"value", jsoncons::json::object({{"kind", "boolean"}, {"value", value}})}})});
        };

        add_room("state-start", "state-img-start",
                 jsoncons::json::array({make_exit("to-hub", "east", "state-hub")}));
        add_room("state-hub", "state-img-hub",
                 jsoncons::json::array({make_exit("to-branch-a", "north", "state-branch-a"),
                                        make_exit("to-branch-b", "south", "state-branch-b")}));
        add_room("state-branch-a", "state-img-a",
                 jsoncons::json::array({make_exit("to-converge", "east", "state-converge")}),
                 set_flag_program(false));
        add_room("state-branch-b", "state-img-b",
                 jsoncons::json::array({make_exit("to-converge", "east", "state-converge")}),
                 set_flag_program(true));
        add_room("state-converge", "state-img-converge",
                 jsoncons::json::array(
                     {make_exit("to-vault-false", "north", "state-vault-false",
                                jsoncons::json::object(
                                    {{"kind", "global-property-comparison"},
                                     {"operator", "falsy"},
                                     {"property", jsoncons::json::object(
                                                      {{"kind", "property"}, {"id", "flag"}})}})),
                      make_exit("to-vault-true", "south", "state-vault-true",
                                jsoncons::json::object(
                                    {{"kind", "global-property-comparison"},
                                     {"operator", "truthy"},
                                     {"property", jsoncons::json::object({{"kind", "property"},
                                                                          {"id", "flag"}})}}))}));
        add_room("state-vault-false", "state-img-vault-false", jsoncons::json::array());
        add_room("state-vault-true", "state-img-vault-true", jsoncons::json::array());

        auto package = package_from_document(std::move(document), "state-sensitive-topology.json");
        runtime::FlowPredictionContext context;
        context.current_room = id<core::RoomId>("state-start");
        const runtime::ProspectiveRoomEntryPredictionRoot root{
            .source_room = id<core::RoomId>("state-start"),
            .target_room = id<core::RoomId>("state-hub"),
            .source_exit = id<core::RoomExitId>("to-hub"),
            .source_can_leave = core::Condition{},
            .exit_condition = core::Condition{},
            .target_can_enter = core::Condition{}};

        const auto projection =
            runtime::FlowPredictor(package.project(), 64).predict(root, context);
        CHECK(std::ranges::none_of(projection.diagnostics, [](const auto& diagnostic) {
            return diagnostic.code == "assets.flow_prediction_structural_limit";
        }));
        const auto has_asset = [&](const char* asset_name) {
            return std::ranges::any_of(projection.entries, [&](const auto& entry) {
                const auto* dependency =
                    std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
                return dependency != nullptr && dependency->asset == id<core::AssetId>(asset_name);
            });
        };
        CHECK(has_asset("state-img-vault-false"));
        CHECK(has_asset("state-img-vault-true"));
    }

    SECTION("shorter direct Room path is not suppressed by an earlier longer path")
    {
        auto document = make_base_document();
        const auto room_template =
            document["definitions"]["rooms"][document["definitions"]["rooms"].size() - 1];
        auto& prediction = document["flowPrediction"];

        const auto add_room = [&](const std::string& room_id, const std::string& asset_id,
                                  jsoncons::json exits) {
            add_image_asset(document, asset_id);
            auto room = room_template;
            room["id"] = room_id;
            room["exits"] = std::move(exits);
            document["definitions"]["rooms"].push_back(std::move(room));
            document["roomStageMounts"][room_id] = jsoncons::json::array();
            append_room_lifecycle_slices(prediction, room_id, asset_id);
        };

        // List the longer detour exit BEFORE the direct shortcut to ensure best-first expansion
        // preserves minimum execution distance for both the target and rooms beyond it.
        add_room("dist-start", "dist-img-start",
                 jsoncons::json::array({make_exit("to-hub", "east", "dist-hub")}));
        add_room("dist-hub", "dist-img-hub",
                 jsoncons::json::array({make_exit("to-detour-1", "north", "dist-detour-1"),
                                        make_exit("to-target", "east", "dist-target")}));
        add_room("dist-detour-1", "dist-img-detour-1",
                 jsoncons::json::array({make_exit("to-detour-2", "east", "dist-detour-2")}));
        add_room("dist-detour-2", "dist-img-detour-2",
                 jsoncons::json::array({make_exit("to-target", "south", "dist-target")}));
        add_room("dist-target", "dist-img-target",
                 jsoncons::json::array({make_exit("to-beyond", "east", "dist-beyond")}));
        add_room("dist-beyond", "dist-img-beyond", jsoncons::json::array());

        auto package =
            package_from_document(std::move(document), "distance-accurate-topology.json");
        runtime::FlowPredictionContext context;
        context.current_room = id<core::RoomId>("dist-start");
        const runtime::ProspectiveRoomEntryPredictionRoot root{
            .source_room = id<core::RoomId>("dist-start"),
            .target_room = id<core::RoomId>("dist-hub"),
            .source_exit = id<core::RoomExitId>("to-hub"),
            .source_can_leave = core::Condition{},
            .exit_condition = core::Condition{},
            .target_can_enter = core::Condition{}};

        const auto projection =
            runtime::FlowPredictor(package.project(), 64).predict(root, context);
        CHECK(std::ranges::none_of(projection.diagnostics, [](const auto& diagnostic) {
            return diagnostic.code == "assets.flow_prediction_structural_limit";
        }));
        const auto min_distance = [&](const char* asset_name) -> std::optional<std::size_t> {
            std::optional<std::size_t> best;
            for (const auto& entry : projection.entries) {
                const auto* dependency =
                    std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
                if (dependency != nullptr && dependency->asset == id<core::AssetId>(asset_name))
                    best =
                        best ? std::min(*best, entry.execution_distance) : entry.execution_distance;
            }
            return best;
        };
        const auto detour_1 = min_distance("dist-img-detour-1");
        const auto detour_2 = min_distance("dist-img-detour-2");
        const auto target = min_distance("dist-img-target");
        const auto beyond = min_distance("dist-img-beyond");
        REQUIRE(detour_1);
        REQUIRE(detour_2);
        REQUIRE(target);
        REQUIRE(beyond);
        CHECK(*target == *detour_1);
        CHECK(*beyond == *detour_2);
        CHECK(*target < *detour_2);
    }
}

TEST_CASE("rapid Room actions rank against multi-hop presentation on execution distance",
          "[assets][structured-prefetch][flow-prediction][room-lifecycle][resident-room][ranking]")
{
    auto document = read_compiled_project_golden("interaction-program");
    for (auto& system_layout : document["settings"]["systemLayouts"].array_range())
        system_layout["layout"] = nullptr;
    for (auto& interactable : document["definitions"]["interactables"].array_range()) {
        for (auto& region : interactable["presentation"]["inputRegions"].array_range())
            region["highlight"] = jsoncons::json::object({{"kind", "none"}});
    }

    const auto add_asset = [&](std::string id_value) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"aliases", jsoncons::json::array()},
                                    {"id", id_value},
                                    {"kind", "image"},
                                    {"path", "assets/images/" + id_value + ".png"},
                                    {"sampling", "linear"},
                                    {"width", 64},
                                    {"height", 64}}));
    };
    for (const auto* asset :
         {"rank-b-presentation", "rank-c-presentation", "rank-primary", "rank-secondary",
          "rank-multistep", "rank-entry-hint", "rank-resident-hint"})
        add_asset(asset);

    const auto room_template =
        document["definitions"]["rooms"][document["definitions"]["rooms"].size() - 1];
    const auto add_room = [&](std::string room_id, std::optional<std::string> target) {
        auto room = room_template;
        room["id"] = room_id;
        document["roomStageMounts"][room_id] = jsoncons::json::array();
        room["features"] = jsoncons::json::array();
        room["exits"] = jsoncons::json::array();
        if (target) {
            room["exits"].push_back(jsoncons::json::object(
                {{"condition", jsoncons::json::object({{"kind", "always"}})},
                 {"direction", "east"},
                 {"id", "next-exit"},
                 {"label", jsoncons::json::object(
                               {{"markup", "plain"},
                                {"source",
                                 jsoncons::json::object({{"kind", "inline"}, {"text", "Next"}})}})},
                 {"onRejected", jsoncons::json::array()},
                 {"target", jsoncons::json::object({{"kind", "room"}, {"id", *target}})},
                 {"transition", nullptr}}));
        }
        document["definitions"]["rooms"].push_back(std::move(room));
    };
    add_room("rank-room-a", "rank-room-b");
    add_room("rank-room-b", "rank-room-c");
    add_room("rank-room-c", std::nullopt);

    auto& prediction = document["flowPrediction"];
    prediction["dependencyGroups"] = jsoncons::json::array();
    prediction["slices"] = jsoncons::json::array();
    prediction["supplementalHints"] = jsoncons::json::array();
    const auto add_slice = [&](jsoncons::json point, std::string asset_id) {
        const auto group = prediction["dependencyGroups"].size();
        prediction["dependencyGroups"].push_back(jsoncons::json::array({jsoncons::json::object(
            {{"kind", "asset"},
             {"asset",
              jsoncons::json::object({{"kind", "asset"}, {"id", std::move(asset_id)}})}})}));
        prediction["slices"].push_back(jsoncons::json::object(
            {{"point", std::move(point)},
             {"dependencyGroups", jsoncons::json::array({jsoncons::json(group)})},
             {"conditionFalseSuccessor", nullptr},
             {"control", jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}})},
             {"frontier", "normal"},
             {"program", jsoncons::json::array()}}));
    };
    add_slice(jsoncons::json::object(
                  {{"kind", "room-lifecycle"},
                   {"room", jsoncons::json::object({{"kind", "room"}, {"id", "rank-room-b"}})},
                   {"stage", "presentation"}}),
              "rank-b-presentation");
    add_slice(jsoncons::json::object(
                  {{"kind", "room-lifecycle"},
                   {"room", jsoncons::json::object({{"kind", "room"}, {"id", "rank-room-c"}})},
                   {"stage", "presentation"}}),
              "rank-c-presentation");
    add_slice(jsoncons::json::object(
                  {{"kind", "verb-default"},
                   {"verb", jsoncons::json::object({{"kind", "verb"}, {"id", "use"}})}}),
              "rank-primary");
    add_slice(jsoncons::json::object(
                  {{"kind", "verb-default"},
                   {"verb", jsoncons::json::object({{"kind", "verb"}, {"id", "inspect"}})}}),
              "rank-secondary");
    add_slice(jsoncons::json::object(
                  {{"kind", "verb-default"},
                   {"verb", jsoncons::json::object({{"kind", "verb"}, {"id", "combine"}})}}),
              "rank-multistep");
    prediction["supplementalHints"].push_back(jsoncons::json::object(
        {{"id", "rank-entry"},
         {"target",
          jsoncons::json::object(
              {{"kind", "asset"},
               {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "rank-entry-hint"}})}})},
         {"attachment",
          jsoncons::json::object(
              {{"kind", "room"},
               {"room", jsoncons::json::object({{"kind", "room"}, {"id", "rank-room-b"}})},
               {"scope", "entry-path"}})}}));
    prediction["supplementalHints"].push_back(jsoncons::json::object(
        {{"id", "rank-resident"},
         {"target", jsoncons::json::object(
                        {{"kind", "asset"},
                         {"asset", jsoncons::json::object(
                                       {{"kind", "asset"}, {"id", "rank-resident-hint"}})}})},
         {"attachment",
          jsoncons::json::object(
              {{"kind", "room"},
               {"room", jsoncons::json::object({{"kind", "room"}, {"id", "rank-room-b"}})},
               {"scope", "resident"}})}}));

    auto package = package_from_document(std::move(document), "rapid-room-action-ranking.json");
    runtime::FlowPredictionContext context;
    context.current_room = id<core::RoomId>("rank-room-a");
    runtime::ResidentRoomPredictionRoot resident{
        .room = id<core::RoomId>("rank-room-b"),
        .actions = {runtime::ResidentActionPredictionCandidate{
                        .program = core::VerbDefaultProgramRef{id<core::VerbId>("use")},
                        .verb = id<core::VerbId>("use"),
                        .binding_count = 1,
                        .primary = true},
                    runtime::ResidentActionPredictionCandidate{
                        .program = core::VerbDefaultProgramRef{id<core::VerbId>("inspect")},
                        .verb = id<core::VerbId>("inspect"),
                        .binding_count = 1,
                        .primary = false},
                    runtime::ResidentActionPredictionCandidate{
                        .program = core::VerbDefaultProgramRef{id<core::VerbId>("combine")},
                        .verb = id<core::VerbId>("combine"),
                        .binding_count = 2,
                        .primary = false}},
        .layouts = {}};
    context.future_resident_rooms.push_back(resident);

    runtime::FlowPredictor predictor(package.project());
    const auto future = predictor.predict(
        runtime::ProspectiveRoomEntryPredictionRoot{.source_room = id<core::RoomId>("rank-room-a"),
                                                    .target_room = id<core::RoomId>("rank-room-b"),
                                                    .source_exit =
                                                        id<core::RoomExitId>("next-exit")},
        context);
    const auto distance_for = [](const runtime::FlowPredictionProjection& projection,
                                 const core::AssetId& asset) {
        const auto found = std::ranges::find_if(projection.entries, [&](const auto& entry) {
            const auto* dependency =
                std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
            return dependency != nullptr && dependency->asset == asset;
        });
        REQUIRE(found != projection.entries.end());
        return found->execution_distance;
    };

    const auto b_presentation = distance_for(future, id<core::AssetId>("rank-b-presentation"));
    const auto primary = distance_for(future, id<core::AssetId>("rank-primary"));
    const auto c_presentation = distance_for(future, id<core::AssetId>("rank-c-presentation"));
    const auto secondary = distance_for(future, id<core::AssetId>("rank-secondary"));
    const auto multistep = distance_for(future, id<core::AssetId>("rank-multistep"));
    const auto entry_hint = distance_for(future, id<core::AssetId>("rank-entry-hint"));
    const auto resident_hint = distance_for(future, id<core::AssetId>("rank-resident-hint"));

    CHECK(b_presentation < primary);
    CHECK(primary < c_presentation);
    CHECK(c_presentation < secondary);
    CHECK(secondary < multistep);
    CHECK(entry_hint < resident_hint);
    CHECK(resident_hint == primary);

    const auto current = predictor.predict(resident, context);
    const auto current_primary = distance_for(current, id<core::AssetId>("rank-primary"));
    const auto current_secondary = distance_for(current, id<core::AssetId>("rank-secondary"));
    const auto current_multistep = distance_for(current, id<core::AssetId>("rank-multistep"));
    const auto current_resident_hint =
        distance_for(current, id<core::AssetId>("rank-resident-hint"));
    CHECK(current_primary < primary);
    CHECK(current_primary < current_secondary);
    CHECK(current_secondary < current_multistep);
    CHECK(current_resident_hint == current_primary);

    PlannerFixture fixture;
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto dependency_index =
        assets::StructuredAssetDependencyIndex::build(package, "glsl-330", generation);
    runtime::FlowPredictionProjection duplicate_paths;
    duplicate_paths.entries.push_back(
        {.dependency =
             core::compiled::FlowPredictionAssetDependency{id<core::AssetId>("rank-primary")},
         .execution_distance = primary,
         .confidence = runtime::FlowPredictionConfidence::Alternative,
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::ProspectiveRoomEntry,
                        .room = id<core::RoomId>("rank-room-b"),
                        .exit = id<core::RoomExitId>("next-exit")}});
    duplicate_paths.entries.push_back(
        {.dependency =
             core::compiled::FlowPredictionAssetDependency{id<core::AssetId>("rank-primary")},
         .execution_distance = current_primary,
         .confidence = runtime::FlowPredictionConfidence::Alternative,
         .provenance = {.root_kind = runtime::FlowPredictionRootKind::ResidentRoomContext,
                        .room = id<core::RoomId>("rank-room-b")}});
    const auto duplicate_plan = assets::resolve_flow_prediction(dependency_index, duplicate_paths);
    const auto duplicate_candidate =
        std::ranges::find_if(duplicate_plan.candidates, [](const auto& candidate) {
            const auto* texture =
                std::get_if<assets::TextureAssetRequest>(&candidate.descriptor.request);
            return texture != nullptr && texture->path == "project:/assets/images/rank-primary.png";
        });
    REQUIRE(duplicate_candidate != duplicate_plan.candidates.end());
    CHECK(duplicate_candidate->execution_distance == current_primary);
    CHECK(duplicate_candidate->provenance.size() == 2);
}

TEST_CASE("prediction waves give uncertain sibling branches equal path-depth opportunity",
          "[assets][structured-prefetch][flow-prediction][budget][horizon][branch]")
{
    auto document = read_compiled_project_golden("scene-program");
    auto& prediction = document["flowPrediction"];
    prediction["dependencyGroups"] =
        jsoncons::json::array({jsoncons::json(jsoncons::json::array({jsoncons::json::object(
            {{"kind", "asset"},
             {"asset",
              jsoncons::json::object({{"kind", "asset"}, {"id", "image-arrival-dialogue"}})}})}))});
    prediction["supplementalHints"] = jsoncons::json::array();

    jsoncons::json slices = jsoncons::json::array();
    constexpr std::size_t deep_count = 70;
    const auto sibling = deep_count + 1;
    slices.push_back(jsoncons::json::object(
        {{"point",
          jsoncons::json::object(
              {{"kind", "scene-entry"},
               {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}})},
         {"dependencyGroups", jsoncons::json::array()},
         {"conditionFalseSuccessor", nullptr},
         {"control",
          jsoncons::json::object(
              {{"kind", "branch"},
               {"branches",
                jsoncons::json::array(
                    {jsoncons::json::object(
                         {{"condition", jsoncons::json::object({{"kind", "lua-predicate"},
                                                                {"source", "unknown_first()"}})},
                          {"target", 1}}),
                     jsoncons::json::object(
                         {{"condition", jsoncons::json::object({{"kind", "always"}})},
                          {"target", sibling}})})},
               {"fallback", sibling}})},
         {"frontier", "normal"},
         {"program", jsoncons::json::array()}}));
    for (std::size_t index = 0; index < deep_count; ++index) {
        slices.push_back(jsoncons::json::object(
            {{"point",
              jsoncons::json::object(
                  {{"kind", "scene-step"},
                   {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})},
                   {"stepId", "deep-wave-" + std::to_string(index)}})},
             {"dependencyGroups", jsoncons::json::array()},
             {"conditionFalseSuccessor", nullptr},
             {"control", jsoncons::json::object(
                             {{"kind", "sequential"},
                              {"successor", index + 1 < deep_count ? jsoncons::json(index + 2)
                                                                   : jsoncons::json(nullptr)}})},
             {"frontier", "normal"},
             {"program", jsoncons::json::array()}}));
    }
    slices.push_back(jsoncons::json::object(
        {{"point", jsoncons::json::object(
                       {{"kind", "scene-step"},
                        {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})},
                        {"stepId", "fair-sibling"}})},
         {"dependencyGroups", jsoncons::json::array({jsoncons::json(0)})},
         {"conditionFalseSuccessor", nullptr},
         {"control", jsoncons::json::object({{"kind", "sequential"}, {"successor", nullptr}})},
         {"frontier", "normal"},
         {"program", jsoncons::json::array()}}));
    prediction["slices"] = std::move(slices);

    auto package =
        package_from_document(std::move(document), "prediction-wave-branch-fairness.json");
    const auto projection = runtime::FlowPredictor(package.project(), 64)
                                .predict(core::compiled::Entrypoint{id<core::SceneId>("opening")});
    CHECK(std::ranges::any_of(projection.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == "assets.flow_prediction_structural_limit";
    }));
    CHECK(std::ranges::any_of(projection.entries, [](const auto& entry) {
        const auto* dependency =
            std::get_if<core::compiled::FlowPredictionAssetDependency>(&entry.dependency);
        return dependency != nullptr &&
               dependency->asset == id<core::AssetId>("image-arrival-dialogue");
    }));
}

TEST_CASE("Flow prefetch plan replacement retains equivalent work across logical generations",
          "[assets][structured-prefetch][flow-prediction][reconcile]")
{
    PrefetchGenerationCaptureSink sink;
    PlannerFixture fixture(&sink);
    assets::PrefetchPlanner planner(fixture.manager);
    const auto generation = fixture.manager.source_generation_on_owner();
    const assets::TextureAssetRequest request{.path = "project:/textures/retained.png"};

    assets::PrefetchPlan plan;
    plan.candidates.push_back({
        .descriptor = descriptor(request, generation),
        .prediction = assets::PrefetchPredictionKind::ExpectedNext,
        .execution_distance = 0,
        .execution_order = 0,
        .dependency_priority = 0,
        .estimated_cost = {.gpu_bytes = 1},
        .cost_estimate = assets::PrefetchCostEstimateKind::Metadata,
        .provenance = {{.points = {core::compiled::SceneEntryPredictionPoint{
                            id<core::SceneId>("prediction-horizon")}}}},
    });
    const auto first = planner.replace_generation_on_owner(plan);
    REQUIRE(first);
    REQUIRE(first.value().submitted_entries.size() == 1);
    REQUIRE(fixture.recorder.calls.size() == 1);

    const auto second = planner.replace_generation_on_owner(plan);
    REQUIRE(second);
    CHECK(second.value().generation != first.value().generation);
    CHECK(second.value().submitted_entries.empty());
    REQUIRE(second.value().retained_entries.size() == 1);
    CHECK(second.value().retained_entries.front().provenance == plan.candidates.front().provenance);
    CHECK(fixture.recorder.calls.size() == 1);
    CHECK(planner.retained_ticket_count_on_owner() == 1);

    auto demand = fixture.manager.request_texture(request, assets::AssetRequestReason::Demand);
    REQUIRE(demand);
    fixture.run_until_idle();
    CHECK(demand.value().state() == assets::AssetRequestState::Ready);
    CHECK(fixture.recorder.preparation_steps == 1);
    auto lease = std::move(demand).value().take_ready();
    REQUIRE(lease);
    const auto late = std::ranges::find_if(sink.events, [](const auto& event) {
        return event.kind == core::AssetTelemetryEventKind::PrefetchLate;
    });
    REQUIRE(late != sink.events.end());
    CHECK(late->prefetch_generation == second.value().generation);
    planner.clear_on_owner();
}

TEST_CASE("Flow prefetch plan replacement retags completed work for later Demand attribution",
          "[assets][structured-prefetch][flow-prediction][reconcile]")
{
    PrefetchGenerationCaptureSink sink;
    PlannerFixture fixture(&sink);
    assets::PrefetchPlanner planner(fixture.manager);
    const auto generation = fixture.manager.source_generation_on_owner();
    const assets::TextureAssetRequest request{.path = "project:/textures/retained-ready.png"};

    assets::PrefetchPlan plan;
    plan.candidates.push_back({
        .descriptor = descriptor(request, generation),
        .prediction = assets::PrefetchPredictionKind::ExpectedNext,
        .execution_distance = 0,
        .estimated_cost = {.gpu_bytes = 1},
        .cost_estimate = assets::PrefetchCostEstimateKind::Metadata,
    });
    const auto first = planner.replace_generation_on_owner(plan);
    REQUIRE(first);
    fixture.run_until_idle();
    CHECK(fixture.recorder.preparation_steps == 1);

    const auto second = planner.replace_generation_on_owner(plan);
    REQUIRE(second);
    CHECK(second.value().generation != first.value().generation);
    REQUIRE(second.value().retained_entries.size() == 1);
    CHECK(fixture.recorder.calls.size() == 1);

    auto demand = fixture.manager.request_texture(request, assets::AssetRequestReason::Demand);
    REQUIRE(demand);
    CHECK(demand.value().state() == assets::AssetRequestState::Ready);
    auto lease = std::move(demand).value().take_ready();
    REQUIRE(lease);
    const auto used = std::ranges::find_if(sink.events, [](const auto& event) {
        return event.kind == core::AssetTelemetryEventKind::PrefetchUsed;
    });
    REQUIRE(used != sink.events.end());
    CHECK(used->prefetch_generation == second.value().generation);
    CHECK(fixture.recorder.preparation_steps == 1);
    planner.clear_on_owner();
}

TEST_CASE("Flow prefetch alternative peers do not inherit traversal-order priority",
          "[assets][structured-prefetch][flow-prediction][budget][alternative]")
{
    auto budget = generous_budget();
    budget.gpu_bytes = 10;
    budget.warm_gpu_bytes = 10;
    PlannerFixture fixture(nullptr, budget);
    assets::PrefetchPlanner planner(fixture.manager);
    const auto generation = fixture.manager.source_generation_on_owner();

    assets::PrefetchPlan plan;
    plan.candidates = {
        {.descriptor = descriptor(
             assets::TextureAssetRequest{.path = "project:/textures/first-branch.png"}, generation),
         .prediction = assets::PrefetchPredictionKind::PossibleNext,
         .execution_distance = 1,
         .execution_order = 1,
         .estimated_cost = {.gpu_bytes = 10},
         .cost_estimate = assets::PrefetchCostEstimateKind::Metadata},
        {.descriptor =
             descriptor(assets::TextureAssetRequest{.path = "project:/textures/second-branch.png"},
                        generation),
         .prediction = assets::PrefetchPredictionKind::PossibleNext,
         .execution_distance = 1,
         .execution_order = 999,
         .estimated_cost = {.gpu_bytes = 1},
         .cost_estimate = assets::PrefetchCostEstimateKind::Metadata},
    };

    const auto report = planner.replace_generation_on_owner(plan);
    REQUIRE(report);
    REQUIRE(report.value().submitted_entries.size() == 1);
    CHECK(report.value().submitted_entries.front().cache_key ==
          plan.candidates[1].descriptor.cache_key);
    REQUIRE(report.value().admission_rejections.size() == 1);
    CHECK(report.value().admission_rejections.front().cache_key ==
          plan.candidates[0].descriptor.cache_key);
    planner.clear_on_owner();
}

TEST_CASE("Flow prefetch planner caps pathological candidate sets before dispatch",
          "[assets][structured-prefetch][flow-prediction][budget][ceiling]")
{
    auto budget = generous_budget();
    budget.gpu_bytes = 0;
    budget.warm_gpu_bytes = 0;
    PlannerFixture fixture(nullptr, budget);
    assets::PrefetchPlanner planner(fixture.manager);
    const auto generation = fixture.manager.source_generation_on_owner();

    assets::PrefetchPlan plan;
    for (std::size_t index = 0; index < 4100; ++index) {
        const auto path = "project:/textures/pathological-" + std::to_string(index) + ".png";
        plan.candidates.push_back(
            {.descriptor = descriptor(assets::TextureAssetRequest{.path = path}, generation),
             .prediction = assets::PrefetchPredictionKind::PossibleNext,
             .execution_distance = 1,
             .execution_order = index,
             .estimated_cost = {.gpu_bytes = 1},
             .cost_estimate = assets::PrefetchCostEstimateKind::Metadata});
    }

    const auto report = planner.replace_generation_on_owner(plan);
    REQUIRE(report);
    CHECK(report.value().structural_limit_reached);
    CHECK(report.value().budget_exhausted);
    CHECK(report.value().submitted_entries.empty());
    CHECK(fixture.recorder.calls.empty());
    planner.clear_on_owner();
}

TEST_CASE("prefetch planner reports rejected typed submissions without retaining tickets",
          "[assets][structured-prefetch]")
{
    PlannerFixture fixture;
    fixture.recorder.reject_material = true;
    assets::PrefetchPlanner planner(fixture.manager);
    const auto source_generation = fixture.manager.source_generation_on_owner();

    assets::PrefetchPlan plan;
    plan.candidates.push_back(
        {.descriptor =
             descriptor(assets::MaterialAssetRequest{.id = "rejected"}, source_generation),
         .prediction = assets::PrefetchPredictionKind::ExpectedNext});
    auto report = planner.replace_generation_on_owner(plan);
    REQUIRE(report);
    REQUIRE(report.value().failures.size() == 1);
    CHECK(report.value().failures[0].diagnostic.code == "assets.material_preparation_unavailable");
    CHECK(report.value().expected_count == 1);
    CHECK(report.value().possible_count == 0);
    CHECK(report.value().submitted_keys.empty());
    CHECK(report.value().expected_count + report.value().possible_count ==
          report.value().submitted_entries.size() + report.value().failures.size());
    CHECK(planner.retained_ticket_count_on_owner() == 0);
}

TEST_CASE("prefetch planner counts deduplicated prediction confidence before submission",
          "[assets][structured-prefetch][flow-prediction]")
{
    PlannerFixture fixture;
    assets::PrefetchPlanner planner(fixture.manager);
    const auto generation = fixture.manager.source_generation_on_owner();
    const auto expected = descriptor(
        assets::TextureAssetRequest{.path = "project:/textures/expected.png"}, generation);
    const auto possible = descriptor(
        assets::TextureAssetRequest{.path = "project:/textures/possible.png"}, generation);

    assets::PrefetchPlan plan;
    plan.candidates = {
        {.descriptor = expected, .prediction = assets::PrefetchPredictionKind::ExpectedNext},
        {.descriptor = expected, .prediction = assets::PrefetchPredictionKind::ExpectedNext},
        {.descriptor = expected, .prediction = assets::PrefetchPredictionKind::PossibleNext},
        {.descriptor = possible, .prediction = assets::PrefetchPredictionKind::PossibleNext},
        {.descriptor = possible, .prediction = assets::PrefetchPredictionKind::PossibleNext},
    };
    auto report = planner.replace_generation_on_owner(plan);
    REQUIRE(report);
    CHECK(report.value().expected_count == 1);
    CHECK(report.value().possible_count == 1);
    CHECK(report.value().submitted_entries.size() == 2);
    CHECK(report.value().failures.empty());
    CHECK(report.value().expected_count + report.value().possible_count ==
          report.value().submitted_entries.size() + report.value().failures.size());
    CHECK(report.value().submitted_entries[0].prediction ==
          assets::PrefetchPredictionKind::ExpectedNext);
    CHECK(report.value().submitted_entries[1].prediction ==
          assets::PrefetchPredictionKind::PossibleNext);
}

TEST_CASE("mandatory gate leases the clips of playing Audio Sources on hidden Stages",
          "[assets][mandatory-assets][spatial-audio]")
{
    using enum core::AudioSourcePlayback;
    const auto playback = GENERATE(Loop, OneShot, Interval);
    const std::uint32_t interval = playback == Interval ? 5 : 0;
    const core::AudioSource muted{.asset = id<core::AssetId>("audio-voice"),
                                  .playback = playback,
                                  .gain = 0,
                                  .min_interval_ms = interval,
                                  .max_interval_ms = interval};
    PlannerFixture fixture;
    auto package = collector_package();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       fixture.manager.source_generation_on_owner()));
    const auto source = [](const char* name, core::AudioSource value) {
        core::StageNode node{.id = id<core::StageNodeId>(name)};
        node.attachments.emplace_back(std::move(value));
        return node;
    };
    const auto asset = id<core::AssetId>("audio-voice");
    const auto stage = id<core::StageId>("hum");
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(
        {.stages = {{stage,
                     {stage,
                      core::StageSpace::Canvas2D,
                      {source("muted", muted),
                       source("stopped", {.asset = asset,
                                          .playback = core::AudioSourcePlayback::Interval,
                                          .purpose = core::compiled::AudioPurpose::SoundEffect,
                                          .playing = false,
                                          .min_interval_ms = 1,
                                          .max_interval_ms = 1})},
                      {}}}},
         .compositions = {}},
        std::vector<core::StageMount>{
            {{core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
              id<core::StageMountSlotId>("main")},
             stage}}));
    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(7);
    snapshot.mode = core::PresentationRuntimeMode::Ended;
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    REQUIRE(gate.begin_on_owner(snapshot).disposition !=
            assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    const auto leased = [&](AudioClipKind kind) {
        return fixture.manager.leased_audio_on_owner({.path = "project:/assets/audio/voice.ogg",
                                                      .mode = AudioLoadMode::Auto,
                                                      .kind = kind}) != nullptr;
    };
    CHECK(leased(AudioClipKind::Ambience));
    CHECK_FALSE(leased(AudioClipKind::Sfx));
    REQUIRE(transaction->commit_on_owner(false));
    gate.clear_package_on_owner();
}

TEST_CASE("mandatory gate includes transient audio in publication leases",
          "[assets][mandatory-assets][audio]")
{
    PlannerFixture fixture;
    auto package = collector_package();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330",
                                       fixture.manager.source_generation_on_owner()));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(7);
    snapshot.mode = core::PresentationRuntimeMode::Ended;
    auto begun = gate.begin_on_owner(snapshot);
    REQUIRE(begun.disposition != assets::MandatoryAssetGateDisposition::Failed);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);

    const core::AudioOperation operation{
        .id = core::AudioOperationId::from_number(17),
        .action = core::compiled::AudioAction::Play,
        .purpose = core::compiled::AudioPurpose::Voice,
        .pause_policy = core::compiled::AudioPausePolicy::Gameplay,
        .audio_owner = core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
        .asset = id<core::AssetId>("audio-voice"),
        .fade = std::chrono::milliseconds{0},
        .gain = 1.0,
        .causality = core::compiled::AudioCausality::Causal};
    auto included = gate.include_audio_operation_on_owner(operation);
    REQUIRE(included);
    REQUIRE(gate.overlay_visible_on_owner());

    fixture.run_until_idle();
    auto polled = gate.poll_on_owner();
    REQUIRE(polled.disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto transaction = gate.take_ready_transaction_on_owner();
    REQUIRE(transaction);
    const assets::AudioAssetRequest request{.path = "project:/assets/audio/voice.ogg",
                                            .mode = AudioLoadMode::Auto,
                                            .kind = AudioClipKind::Voice};
    REQUIRE(fixture.manager.leased_audio_on_owner(request));
    REQUIRE(transaction->commit_on_owner(false));
    REQUIRE(fixture.manager.has_published_leases_on_owner());
    gate.clear_package_on_owner();
}

TEST_CASE(
    "voice locale separates shared audio Asset purposes in readiness and prefetch",
    "[assets][structured-prefetch][mandatory-assets][audio][localization][phase5a][voice-locale]")
{
    // The same dual-purpose Asset must resolve through independent Voice
    // and SFX cache keys for a direct variant, missing variant or explicit Source.
    for (const auto& [text_locale, voice_locale, explicit_source] :
         std::array{std::tuple{"en", "es", false}, std::tuple{"es", "ja", false},
                    std::tuple{"es", "ja", true}}) {
        CAPTURE(text_locale, voice_locale, explicit_source);
        auto document = read_comprehensive_project();
        document["localization"]["audioLocales"] = jsoncons::json::array({"ja"});
        auto& resources = document["resources"]["assets"];
        auto* base = test_support::json_object_by_id(resources, "audio-voice");
        REQUIRE(base);
        (*base)["localized"] = noveltea::core::json_access::parse(R"([
        {"locale":"es","state":"variant","asset":{"kind":"asset","id":"audio-voice-es"}}
    ])")
                                   .value();
        if (explicit_source)
            (*base)["localized"].push_back(
                jsoncons::json::object({{"locale", "ja"}, {"state", "source"}}));
        resources.push_back(jsoncons::json::object({{"id", "audio-voice-es"},
                                                    {"kind", "audio"},
                                                    {"path", "assets/audio/voice-es.ogg"},
                                                    {"aliases", jsoncons::json::array()}}));
        // Declare a real Japanese variant on another Asset: a voice-only
        // locale must have at least one variant, while the tested shared Asset
        // deliberately has no Japanese mapping in the fallback case.
        resources.push_back(jsoncons::json::object(
            {{"id", "audio-other"},
             {"kind", "audio"},
             {"path", "assets/audio/other.ogg"},
             {"aliases", jsoncons::json::array()},
             {"localized",
              jsoncons::json::array({jsoncons::json::object(
                  {{"locale", "ja"},
                   {"state", "variant"},
                   {"asset",
                    jsoncons::json::object({{"kind", "asset"}, {"id", "audio-other-ja"}})}})})}}));
        resources.push_back(jsoncons::json::object({{"id", "audio-other-ja"},
                                                    {"kind", "audio"},
                                                    {"path", "assets/audio/other-ja.ogg"},
                                                    {"aliases", jsoncons::json::array()}}));
        auto package = package_from_document(std::move(document), "audio-purpose-locales.json");
        PlannerFixture fixture;
        const auto generation = fixture.manager.source_generation_on_owner();
        const auto asset = id<core::AssetId>("audio-voice");
        using Purpose = core::compiled::AudioPurpose;
        const auto index = assets::StructuredAssetDependencyIndex::build(
            package, "glsl-330", generation, text_locale, voice_locale);
        runtime::FlowPredictionProjection projection;
        projection.entries.push_back({.dependency = core::compiled::FlowPredictionAudioDependency{
                                          .asset = asset, .purpose = Purpose::Voice}});
        projection.entries.push_back({.dependency = core::compiled::FlowPredictionAudioDependency{
                                          .asset = asset, .purpose = Purpose::SoundEffect}});
        const auto plan = assets::resolve_flow_prediction(index, projection);
        REQUIRE(plan.diagnostics.empty());
        REQUIRE(plan.candidates.size() == 2);
        const auto expected_voice = assets::AudioAssetRequest{
            .path = explicit_source ? "project:/assets/audio/voice.ogg"
                                    : "project:/assets/audio/voice-es.ogg",
            .mode = AudioLoadMode::Auto,
            .kind = AudioClipKind::Voice};
        const auto expected_sfx = assets::AudioAssetRequest{
            .path = std::string_view(text_locale) == "es" ? "project:/assets/audio/voice-es.ogg"
                                                          : "project:/assets/audio/voice.ogg",
            .mode = AudioLoadMode::Auto,
            .kind = AudioClipKind::Sfx};
        for (const auto& expected : {expected_voice, expected_sfx}) {
            CHECK(std::ranges::any_of(plan.candidates, [&](const auto& candidate) {
                return candidate.descriptor.cache_key ==
                       assets::make_audio_cache_key(expected, generation);
            }));
        }

        core::RuntimePresentationSnapshot snapshot;
        snapshot.revision = core::PresentationSnapshotRevision::from_number(17);
        snapshot.mode = core::PresentationRuntimeMode::Ended;
        assets::MandatoryAssetGate gate(fixture.manager);
        REQUIRE(
            gate.bind_package_on_owner(package, "glsl-330", generation, text_locale, voice_locale));
        REQUIRE(gate.begin_on_owner(snapshot).disposition !=
                assets::MandatoryAssetGateDisposition::Failed);
        CHECK_FALSE(gate.set_voice_locale_on_owner(std::nullopt));
        core::AudioOperation operation{
            .id = core::AudioOperationId::from_number(17),
            .action = core::compiled::AudioAction::Play,
            .purpose = Purpose::Voice,
            .audio_owner =
                core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
            .asset = asset,
            .gain = 1.0};
        REQUIRE(gate.include_audio_operation_on_owner(operation));
        operation.id = core::AudioOperationId::from_number(18);
        operation.purpose = Purpose::SoundEffect;
        REQUIRE(gate.include_audio_operation_on_owner(operation));
        fixture.run_until_idle();
        REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
        auto transaction = gate.take_ready_transaction_on_owner();
        REQUIRE(transaction);
        REQUIRE(fixture.manager.leased_audio_on_owner(expected_voice));
        REQUIRE(fixture.manager.leased_audio_on_owner(expected_sfx));
        REQUIRE(transaction->commit_on_owner(false));
        REQUIRE(gate.set_voice_locale_on_owner(std::nullopt));
        CHECK(fixture.manager.leased_audio_on_owner(expected_voice));
        CHECK(fixture.manager.leased_audio_on_owner(expected_sfx));
        gate.clear_package_on_owner();
    }
}

TEST_CASE("mandatory gate prepares finite motion frames before operation delivery",
          "[assets][mandatory-assets][animation][presentation-operation]")
{
    PlannerFixture fixture;
    MaterialDefinition material;
    material.role = ShaderRole::Engine2D;
    fixture.materials.definition = &material;
    auto package = animation_collector_package();
    const auto generation = fixture.manager.source_generation_on_owner();
    assets::MandatoryAssetGate gate(fixture.manager);
    REQUIRE(gate.bind_package_on_owner(package, "glsl-330", generation));

    core::RuntimePresentationSnapshot snapshot;
    snapshot.revision = core::PresentationSnapshotRevision::from_number(9);
    const core::InteractableMotionOperationTarget motion_target{
        id<core::InteractableInstanceId>("key"),
        {id<core::RoomId>("hall"), id<core::RoomPlacementId>("key-placement")}};
    core::SpatialDefinitions definitions;
    const auto stage_id = id<core::StageId>("stage");
    core::StageNode camera{.id = id<core::StageNodeId>("camera")};
    camera.attachments.emplace_back(core::Camera{core::Canvas2D{}});
    core::StageNode sprite{.id = core::stage_motion_address(motion_target).terminal.front()};
    sprite.attachments.emplace_back(core::Visual{
        .source =
            core::compiled::AnimationVisual{id<core::AnimationId>("rain-loop"),
                                            id<core::AnimationMotionId>("fall"), std::nullopt},
        .material =
            core::compiled::MaterialApplication{id<core::MaterialId>("sprite-material"), {}, {}},
        .color = std::nullopt});
    definitions.stages.emplace(stage_id,
                               core::Stage{stage_id,
                                           core::StageSpace::Canvas2D,
                                           {camera, sprite},
                                           {{{{}, {camera.id}}, core::ViewportOutput{}}}});
    const core::StageMount mount{{core::RoomPresentationOwner{id<core::RoomId>("hall")},
                                  id<core::StageMountSlotId>("stage")},
                                 stage_id};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    snapshot.stages = std::make_shared<const core::StageSnapshot>(occurrences.snapshot());
    REQUIRE(gate.begin_on_owner(snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Pending);
    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto initial = gate.take_ready_transaction_on_owner();
    REQUIRE(initial);
    REQUIRE(initial->commit_on_owner(false));

    const assets::TextureAssetRequest extra{.path = "project:/assets/images/animation-frame-c.png",
                                            .sampler = MaterialTextureSampler::ClampLinear};
    CHECK(fixture.manager.leased_texture_on_owner(extra) == nullptr);

    auto target_snapshot = snapshot;
    target_snapshot.revision = core::PresentationSnapshotRevision::from_number(10);
    REQUIRE(gate.begin_on_owner(target_snapshot).disposition ==
            assets::MandatoryAssetGateDisposition::Ready);

    const core::MotionPlaybackPolicy playback{.repeat = core::MotionRepeat::Once,
                                              .rate = 1.0,
                                              .clock = core::LayoutClockDomain::Gameplay,
                                              .initial_marker = std::nullopt,
                                              .loop_range = std::nullopt};
    const core::PresentationOperation operation{core::PlayMotionOperation{
        {.id = core::PresentationOperationId::from_number(17),
         .duration = std::chrono::milliseconds{100},
         .skippable = true,
         .clock = core::LayoutClockDomain::Gameplay,
         .revisions = {snapshot.revision, core::PresentationSnapshotRevision::from_number(10)},
         .easing = core::PresentationEasing::Linear},
        motion_target,
        id<core::AnimationMotionId>("inspect"),
        playback,
        std::nullopt}};
    auto missing = operation;
    missing.get<core::PlayMotionOperation>().motion = id<core::AnimationMotionId>("missing-motion");
    const auto rejected = gate.include_presentation_operation_on_owner(missing);
    REQUIRE_FALSE(rejected);
    REQUIRE_FALSE(rejected.error().empty());
    CHECK(rejected.error().front().code == "assets.prefetch_missing_animation_motion");
    CHECK(gate.active_on_owner());

    REQUIRE(gate.include_presentation_operation_on_owner(operation));
    REQUIRE(gate.active_on_owner());
    CHECK(fixture.manager.leased_texture_on_owner(extra) == nullptr);

    fixture.run_until_idle();
    REQUIRE(gate.poll_on_owner().disposition == assets::MandatoryAssetGateDisposition::Ready);
    auto prepared = gate.take_ready_transaction_on_owner();
    REQUIRE(prepared);
    REQUIRE(fixture.manager.leased_texture_on_owner(extra) != nullptr);
    REQUIRE(prepared->commit_on_owner(false));
    REQUIRE(fixture.manager.leased_texture_on_owner(extra) != nullptr);
    // The operation's temporary resource projection must not mutate the
    // committed mounted source (the selected motion is still fall).
    const auto& original =
        std::get<core::Visual>(snapshot.stages->stages.front().nodes.back().attachments.front());
    CHECK(std::get<core::compiled::AnimationVisual>(*original.source).motion ==
          id<core::AnimationMotionId>("fall"));
    gate.clear_package_on_owner();
}
