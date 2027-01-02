#include "contracts.hpp"

#include <jsoncons/json.hpp>

#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    if (std::string(argv[1]) == "--self-test") {
        using noveltea::authoring::compact_yaml_references;
        using noveltea::authoring::validate_yaml_source;
        for (const auto* contract : {"TextContent", "StageTextContent"}) {
            const auto literal = validate_yaml_source(contract, R"("[Draft]")");
            if (!literal.accepted ||
                compact_yaml_references(contract, literal.effective_json) != R"("[Draft]")" ||
                !validate_yaml_source(contract, R"({"text":"Bold","markup":"active-text"})")
                     .accepted ||
                !validate_yaml_source(contract, R"({"localized":"intro.hello"})").accepted ||
                validate_yaml_source(contract, R"({"text":"Hello"})").accepted ||
                validate_yaml_source(contract, R"({"text":"Hello","markup":"plain"})").accepted ||
                validate_yaml_source(
                    contract, R"({"source":{"kind":"inline","text":"Hello"},"markup":"plain"})")
                    .accepted) {
                std::cerr << contract << " must require canonical flat text: "
                          << noveltea::authoring::validation_result_json(literal) << '\n';
                return 1;
            }
        }
        const auto lua = validate_yaml_source("TextContent", R"({"lua":"return 'hi'"})");
        if (!lua.accepted ||
            compact_yaml_references("TextContent", lua.effective_json) !=
                R"({"lua":"return 'hi'"})" ||
            validate_yaml_source("StageTextContent", R"({"lua":"return 'hi'"})").accepted) {
            std::cerr << "Only ordinary TextContent accepts Lua expressions.\n";
            return 1;
        }
        // A missing optional discriminator selects the declared sparse
        // alternative; it must not make required/unknown tags admissible.
        const auto sparse_character = noveltea::authoring::validate_character_source(
            R"({"id":"guide","label":"Guide","data":{"displayName":"Guide","profiles":[{"id":"stage","label":"Stage","defaultPoseId":"standing","layers":[{"id":"body","label":"Body","role":"body"}],"poses":[{"id":"standing","label":"Standing","layers":[{"layerId":"body","visual":{"kind":"image","image":"sprite"}}]}]}],"defaults":{"profileId":"stage","expressionId":"neutral"},"expressions":[{"id":"neutral","label":"Neutral"}]}})");
        if (!sparse_character.accepted ||
            noveltea::authoring::validate_record("Condition", R"({"conditions":[]})").accepted) {
            std::cerr << "Optional union tags must not become required or weaken required tags.\n"
                      << noveltea::authoring::validation_result_json(sparse_character) << '\n';
            return 1;
        }
        const auto sparse_scene = noveltea::authoring::validate_scene_source(
            R"({"id":"scene","label":"Scene","data":{"stage":{"kind":"inherited"},"events":[{"id":"first","type":"run-lua","source":"return","timeline":{"startMs":12}}],"terminal":{"kind":"return","outcome":null}}})");
        const auto explicit_scene = noveltea::authoring::validate_scene_source(
            R"({"id":"scene","label":"Scene","data":{"stage":{"kind":"inherited"},"events":[{"id":"first","label":"first","type":"run-lua","source":"return","timeline":{"trackId":"main","startMs":12,"durationMs":0}}],"terminal":{"kind":"return","outcome":null}}})");
        if (!sparse_scene.accepted || !explicit_scene.accepted ||
            jsoncons::json::parse(sparse_scene.effective_json) !=
                jsoncons::json::parse(explicit_scene.effective_json)) {
            std::cerr << "Scene sibling labels and partial timelines must expand identically.\n"
                      << noveltea::authoring::validation_result_json(sparse_scene) << '\n'
                      << noveltea::authoring::validation_result_json(explicit_scene) << '\n';
            return 1;
        }
        const auto sparse_dialogue = noveltea::authoring::validate_dialogue_source(
            R"({"id":"dialogue","label":"Dialogue","data":{"entryBlockId":"start","blocks":[{"id":"start","type":"sequence","segments":[{"id":"line","type":"line","text":"Hello","cues":[{"id":"voice","kind":"voice","asset":"voice"},{"id":"sound","kind":"sound-effect","asset":"sound","position":{"start":2},"skipBehavior":"stop"}]}]}],"completion":{"kind":"end"}}})");
        const auto explicit_dialogue = noveltea::authoring::validate_dialogue_source(
            R"({"id":"dialogue","label":"Dialogue","data":{"entryBlockId":"start","blocks":[{"id":"start","label":"start","type":"sequence","segments":[{"id":"line","type":"line","text":"Hello","cues":[{"id":"voice","kind":"voice","asset":"voice","position":{"start":0,"order":0},"skipBehavior":"stop"},{"id":"sound","kind":"sound-effect","asset":"sound","position":{"start":2,"order":0},"skipBehavior":"stop"}]}]}],"completion":{"kind":"end"}}})");
        if (!sparse_dialogue.accepted || !explicit_dialogue.accepted ||
            jsoncons::json::parse(sparse_dialogue.effective_json) !=
                jsoncons::json::parse(explicit_dialogue.effective_json)) {
            std::cerr
                << "Dialogue cue-kind defaults and partial positions must expand identically.\n"
                << noveltea::authoring::validation_result_json(sparse_dialogue) << '\n'
                << noveltea::authoring::validation_result_json(explicit_dialogue) << '\n';
            return 1;
        }
        auto character_source = jsoncons::json::parse(R"({
            "id":"hero","label":"Hero","data":{
              "profiles":[{"id":"stage","label":"Stage","defaultPoseId":"rest",
                "layers":[{"id":"face","label":"Face","role":"face"}],
                "poses":[{"id":"rest","label":"Rest","layers":[{"layerId":"face","visual":{"kind":"image","image":"sprite"}}]}],
                "automaticAnimations":{"blink":{"clipId":"blink","role":"face","intervalMs":1000}},
                "animationClips":[{"id":"blink","label":"Blink","clock":"gameplay","frames":[{"durationMs":100,"layers":[{"layerId":"face","visible":false}]}]}]}],
              "defaults":{"profileId":"stage","expressionId":"neutral"},
              "expressions":[{"id":"neutral","label":"Neutral"}]
            }
        })");
        const auto implicit_character = noveltea::authoring::validate_yaml_source(
            "CharactersRecord", character_source.to_string(), "characters");
        auto& profile = character_source["data"]["profiles"][0];
        profile["kind"] = "layered-2d";
        profile["automaticAnimations"]["blink"]["mode"] = "interval";
        const auto explicit_character = noveltea::authoring::validate_yaml_source(
            "CharactersRecord", character_source.to_string(), "characters");
        profile["kind"] = "unknown";
        const auto invalid_character = noveltea::authoring::validate_yaml_source(
            "CharactersRecord", character_source.to_string(), "characters");
        if (!implicit_character.accepted || !explicit_character.accepted ||
            invalid_character.accepted) {
            std::cerr << noveltea::authoring::validation_result_json(implicit_character) << '\n'
                      << noveltea::authoring::validation_result_json(explicit_character) << '\n'
                      << noveltea::authoring::validation_result_json(invalid_character) << '\n';
            return 1;
        }
        const auto valid = noveltea::authoring::validate_record(
            "Condition",
            R"({"kind":"all","conditions":[{"kind":"lua-predicate","source":"return true"}]})");
        const auto invalid = noveltea::authoring::validate_record(
            "Condition", R"({"kind":"not","condition":{"kind":"lua-predicate","source":5}})");
        const auto malformed = noveltea::authoring::validate_record("Condition", "{");
        const auto unsupported = noveltea::authoring::validate_record("Project", "{}");
        const auto stage = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"camera","camera":{"projection":"perspective-3d","fovDeg":50}},{"id":"instance","composition":"lantern","children":[{"id":"light","visual":{"kind":"image","image":"sprite"}}]}]}})");
        const auto composition = noveltea::authoring::validate_spatial_source(
            "compositions",
            R"({"id":"lantern","label":"Lantern","data":{"inputs":{"title":{"type":"string","default":"hello"},"image":{"type":"asset","allowedKinds":["image"],"default":{"$ref":{"collection":"assets","id":"sprite"}}}},"nodes":[{"id":"body","mesh":{"primitive":"box","size":[1,1,1]}}]}})");
        const auto wrapped_stage = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"canvas-2d","nodes":[{"id":"face","visual":{"kind":"image","image":{"$ref":{"collection":"assets","id":"sprite"}}}}]}})");
        const auto stage_wind = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","springWind":[1,0,-2],"nodes":[]}})");
        const auto canvas_wind = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"canvas-2d","springWind":[0,0,0],"nodes":[]}})");
        const auto listener_node = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"canvas-2d","audioListener":{"compositionInstances":[],"terminal":["ear"]},"nodes":[{"id":"ear"}]}})");
        const auto listener_missing = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"canvas-2d","audioListener":{"compositionInstances":[],"terminal":["gone"]},"nodes":[{"id":"ear"}]}})");
        if (!listener_node.accepted || listener_missing.accepted) {
            std::cerr << noveltea::authoring::validation_result_json(listener_node) << '\n'
                      << noveltea::authoring::validation_result_json(listener_missing) << '\n';
            return 1;
        }
        const auto inline_wind = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","stages":[{"inline":{"space":"world-3d","springWind":[1,0,-2],"nodes":[]}}]}})");
        if (!stage_wind.accepted || canvas_wind.accepted || !inline_wind.accepted) {
            std::cerr << noveltea::authoring::validation_result_json(stage_wind) << '\n'
                      << noveltea::authoring::validation_result_json(canvas_wind) << '\n'
                      << noveltea::authoring::validation_result_json(inline_wind) << '\n';
            return 1;
        }
        if (wrapped_stage.accepted || wrapped_stage.diagnostics.empty() ||
            wrapped_stage.diagnostics.front().code != "authoring.yaml.single_target_ref_wrapper" ||
            wrapped_stage.diagnostics.front().path != "/data/nodes/0/visual/image") {
            std::cerr << noveltea::authoring::validation_result_json(wrapped_stage) << '\n';
            return 1;
        }
        const auto wrapped_asset = noveltea::authoring::validate_yaml_source(
            "WorkspaceLocalizationAssets",
            R"({"original":{"asset":{"$ref":{"collection":"assets","id":"translated"}},"sourceFingerprint":"fnv1a:00000000000000000000000000000000","origin":"human","review":"reviewed"}})");
        const auto bare_asset = noveltea::authoring::validate_yaml_source(
            "WorkspaceLocalizationAssets",
            R"({"original":{"asset":"translated","sourceFingerprint":"fnv1a:00000000000000000000000000000000","origin":"human","review":"reviewed"}})");
        if (wrapped_asset.accepted || wrapped_asset.diagnostics.empty() ||
            wrapped_asset.diagnostics.front().code != "authoring.yaml.single_target_ref_wrapper" ||
            wrapped_asset.diagnostics.front().path != "/original/asset" || !bare_asset.accepted ||
            noveltea::authoring::compact_yaml_references("WorkspaceLocalizationAssets",
                                                         bare_asset.effective_json)
                    .find(R"("asset":"translated")") == std::string::npos) {
            std::cerr << noveltea::authoring::validation_result_json(wrapped_asset) << '\n'
                      << noveltea::authoring::validation_result_json(bare_asset) << '\n';
            return 1;
        }
        const auto compact_stage = noveltea::authoring::compact_yaml_references(
            "StagesRecord",
            R"({"id":"world","label":"World","data":{"space":"canvas-2d","nodes":[{"id":"face","visual":{"kind":"image","image":{"$ref":{"collection":"assets","id":"sprite"}}}}]}})",
            "stages");
        if (compact_stage.find(R"("image":"sprite")") == std::string::npos ||
            !noveltea::authoring::validate_spatial_source("stages", compact_stage).accepted)
            return 1;
        const auto registry = noveltea::authoring::validate_yaml_source(
            "Condition",
            R"({"kind":"trait-presence","owner":{"kind":"interactable","interactable":"key"},"trait":"inspectable","present":true})");
        const auto wrapped_registry = noveltea::authoring::validate_yaml_source(
            "Condition",
            R"({"kind":"trait-presence","owner":{"kind":"interactable","interactable":{"$ref":{"registry":"interactableInstances","id":"key"}}},"trait":"inspectable","present":true})");
        if (!registry.accepted || wrapped_registry.accepted ||
            wrapped_registry.diagnostics.empty() ||
            wrapped_registry.diagnostics.front().code !=
                "authoring.yaml.single_target_ref_wrapper" ||
            wrapped_registry.diagnostics.front().path != "/owner/interactable") {
            std::cerr << noveltea::authoring::validation_result_json(registry) << '\n'
                      << noveltea::authoring::validation_result_json(wrapped_registry) << '\n';
            return 1;
        }
        const auto conflicting_drawables = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"bad","visualColor":"#ffffff","mesh":{"primitive":"plane","size":[1,1,1]}}]}})");
        const auto separate_drawables = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"visual","visualColor":"#ffffff"},{"id":"mesh","mesh":{"primitive":"plane","size":[1,1,1]}}]}})");
        const auto mesh_mat_transparent = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"panel","mesh":{"primitive":"plane","size":[1,1,1],"transparent":true,"materialApplication":{"material":"mat","parameters":{},"textures":{}}}}]}})");
        const auto comp_conflict = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"comp","composition":"card","camera":{"projection":"perspective-3d","fovDeg":50}}]}})");
        const auto comp_valid = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"comp","composition":"card","controller":{"script":"ctrl"}}]}})");
        const auto canvas_overlay = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"canvas","label":"Canvas","data":{"space":"canvas-2d","nodes":[{"id":"panel","bounds":{"x":0,"y":0,"width":100,"height":100},"visualColor":"#ffffff","canvasLayout":{"layout":"hud","mode":"bounds"}}]}})");
        const auto canvas_billboard = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"canvas","label":"Canvas","data":{"space":"canvas-2d","nodes":[{"id":"bill","transform":{"billboard":"full"}}]}})");
        const auto layout_panel_ok = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"screen","mesh":{"primitive":"plane","size":[1,1,1]},"layoutSurface":{"layout":"hud","surface":"screen","width":512,"height":512},"inputRegions":[{"id":"hit","shape":"bounds"}]}]}})");
        const auto layout_panel_bad_box = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"screen","mesh":{"primitive":"box","size":[1,1,1]},"layoutSurface":{"layout":"hud","surface":"screen","width":512,"height":512}}]}})");
        const auto layout_panel_missing_size = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"screen","mesh":{"primitive":"plane","size":[1,1,1]},"layoutSurface":{"layout":"hud","surface":"screen"}}]}})");
        const auto malformed_node_fields = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"bad","transform":"nope","mesh":{"primitive":123},"layoutSurface":{"layout":"hud","surface":"screen","width":0,"height":1.5},"inputRegions":["bad"]}]}})");
        if (conflicting_drawables.accepted || !separate_drawables.accepted ||
            mesh_mat_transparent.accepted || comp_conflict.accepted || !comp_valid.accepted ||
            !canvas_overlay.accepted || canvas_billboard.accepted ||
            canvas_billboard.diagnostics.empty() ||
            canvas_billboard.diagnostics.front().message.ends_with(": ") ||
            !layout_panel_ok.accepted || layout_panel_bad_box.accepted ||
            layout_panel_missing_size.accepted || malformed_node_fields.accepted) {
            std::cerr << noveltea::authoring::validation_result_json(separate_drawables) << '\n'
                      << noveltea::authoring::validation_result_json(canvas_billboard) << '\n'
                      << noveltea::authoring::validation_result_json(layout_panel_ok) << '\n';
            return 1;
        }
        const auto stage_outputs = [](std::string_view first, std::string_view second) {
            std::string source =
                R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"cam","camera":{"projection":"perspective-3d"}}],"outputs":[)";
            const std::string camera = R"("camera":{"compositionInstances":[],"terminal":["cam"]})";
            source += "{" + camera + "," + std::string(first) + "},{" + camera + "," +
                      std::string(second) + "}]}}";
            return noveltea::authoring::validate_spatial_source("stages", source);
        };
        const std::string viewport = R"("target":{"kind":"viewport"})";
        const std::string feed = R"("target":{"kind":"surface","surface":"feed"})";
        const auto named_outputs = stage_outputs(R"("id":"view",)" + viewport, feed);
        const auto duplicate_surface = stage_outputs(R"("id":"feed",)" + viewport, feed);
        const auto duplicate_viewport = stage_outputs(feed, R"("id":"feed",)" + viewport);
        const auto named_surface = stage_outputs(viewport, R"("id":"other",)" + feed);
        const auto rejected_at = [](const auto& result, std::string_view path) {
            return !result.accepted && !result.diagnostics.empty() &&
                   result.diagnostics.front().path == path;
        };
        if (!named_outputs.accepted ||
            !rejected_at(duplicate_surface, "/data/outputs/1/target/surface") ||
            !rejected_at(duplicate_viewport, "/data/outputs/1/id") ||
            !rejected_at(named_surface, "/data/outputs/1/id")) {
            for (const auto* result :
                 {&named_outputs, &duplicate_surface, &duplicate_viewport, &named_surface})
                std::cerr << noveltea::authoring::validation_result_json(*result) << '\n';
            return 1;
        }
        const auto invalid_stage = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"bad","mesh":{"primitive":"sphere"}}]}})");
        const auto reserved_camera = noveltea::authoring::validate_spatial_source(
            "stages",
            R"({"id":"world","label":"World","data":{"space":"world-3d","nodes":[{"id":"inherit","camera":{"projection":"perspective-3d","fovDeg":50}}]}})");
        const auto inline_room = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","stages":[{"inline":{"background":{"visual":{"kind":"image","image":"wall"}},"nodes":[{"id":"note"}]}}]}})");
        const auto duplicate_inline = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","stages":[{"inline":{}},{"slotId":"default","stage":"world"}]}})");
        const auto legacy_room = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","background":{"color":"#101010"}}})");
        const auto mixed_room = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","stages":[{"inline":{}}],"hotspots":[]}})");
        const auto missing_stack = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall"}})");
        if (legacy_room.accepted || mixed_room.accepted || missing_stack.accepted ||
            mixed_room.diagnostics.empty() ||
            mixed_room.diagnostics.front().code != "room.retired_spatial_field" ||
            missing_stack.diagnostics.empty() ||
            missing_stack.diagnostics.front().code != "room.stage_stack_required") {
            return 1;
        }
        const auto backdrop = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","stages":[{"inline":{"nodes":[{"id":"camera","camera":{"projection":"canvas-2d","referenceSize":[1920,1080],"containment":{"x":0,"y":0,"width":1920,"height":1080}}},{"id":"background-color","visualColor":"#151827","bounds":{"x":0,"y":0,"width":1920,"height":1080}},{"id":"background","visual":{"kind":"image","image":"wall"},"bounds":{"x":0,"y":0,"width":1920,"height":1080},"sourceUv":{"x":0.1,"y":0,"width":0.8,"height":1}}]}}]}})");
        const auto invalid_backdrop = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","stages":[{"inline":{"background":{"visualColor":"#xyz"}}}]}})");
        const auto regions = noveltea::authoring::validate_interactable_sparse_source(
            R"({"id":"lamp","label":"Lamp","data":{"displayName":"Lamp","stackable":false,"stackLimit":null,"presentation":{"inputRegions":[]}}})");
        const auto legacy_regions = noveltea::authoring::validate_interactable_sparse_source(
            R"({"id":"lamp","label":"Lamp","data":{"displayName":"Lamp","stackable":false,"stackLimit":null,"presentation":{"hotspots":{"kind":"none"}}}})");
        const auto mixed_regions = noveltea::authoring::validate_interactable_sparse_source(
            R"({"id":"lamp","label":"Lamp","data":{"displayName":"Lamp","stackable":false,"stackLimit":null,"presentation":{"hotspots":{"kind":"none"},"inputRegions":[]}}})");
        if (!backdrop.accepted || invalid_backdrop.accepted || !regions.accepted ||
            legacy_regions.accepted || mixed_regions.accepted) {
            std::cerr << noveltea::authoring::validation_result_json(backdrop) << '\n'
                      << noveltea::authoring::validation_result_json(invalid_backdrop) << '\n'
                      << noveltea::authoring::validation_result_json(regions) << '\n'
                      << noveltea::authoring::validation_result_json(legacy_regions) << '\n'
                      << noveltea::authoring::validation_result_json(mixed_regions) << '\n';
            return 1;
        }
        const auto old_hook = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","stages":[{"inline":{}}],"scriptHooks":[{"hook":"compose","handler":{"module":"hooks","export":"compose"}}]}})");
        const auto resolve_hook = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","stages":[{"inline":{}}],"scriptHooks":[{"hook":"resolve","handler":{"module":"hooks","export":"compose"}}]}})");
        if (old_hook.accepted || !resolve_hook.accepted) {
            std::cerr << noveltea::authoring::validation_result_json(old_hook) << '\n'
                      << noveltea::authoring::validation_result_json(resolve_hook) << '\n';
            return 1;
        }
        const auto invalid_binding = noveltea::authoring::validate_room_source(
            R"({"id":"hall","label":"Hall","data":{"displayName":"Hall","stages":[{"inline":{}}],"regionBindings":[{"slotId":"missing","node":{"compositionInstances":[],"terminal":["zone"]},"regionId":"zone","target":{"kind":"none"}}]}})");
        if (invalid_binding.accepted || invalid_binding.diagnostics.empty() ||
            invalid_binding.diagnostics.front().code != "spatial.invalid_region_binding") {
            std::cerr << noveltea::authoring::validation_result_json(invalid_binding) << '\n';
            return 1;
        }
        if (!inline_room.accepted || duplicate_inline.accepted) {
            std::cerr << noveltea::authoring::validation_result_json(inline_room) << '\n'
                      << noveltea::authoring::validation_result_json(duplicate_inline) << '\n';
            return 1;
        }
        if (!stage.accepted || !composition.accepted || invalid_stage.accepted ||
            reserved_camera.accepted || reserved_camera.diagnostics.empty() ||
            reserved_camera.diagnostics[0].path != "/data/nodes/0/id") {
            std::cerr << noveltea::authoring::validation_result_json(stage) << '\n'
                      << noveltea::authoring::validation_result_json(composition) << '\n'
                      << noveltea::authoring::validation_result_json(invalid_stage) << '\n'
                      << noveltea::authoring::validation_result_json(reserved_camera) << '\n';
            return 1;
        }
        if (!valid.accepted || invalid.accepted || malformed.accepted || unsupported.accepted ||
            invalid.diagnostics.empty() || invalid.diagnostics[0].path != "/condition/source") {
            std::cerr << noveltea::authoring::validation_result_json(valid) << '\n'
                      << noveltea::authoring::validation_result_json(invalid) << '\n';
            return 1;
        }
        return 0;
    }
    const std::string source{std::istreambuf_iterator<char>(std::cin),
                             std::istreambuf_iterator<char>()};
    std::cout << noveltea::authoring::validation_result_json(
                     std::string_view(argv[1]) == "--interactable-source"
                         ? noveltea::authoring::validate_interactable_sparse_source(source)
                     : std::string_view(argv[1]) == "--room-source"
                         ? noveltea::authoring::validate_room_source(source)
                         : noveltea::authoring::validate_record(argv[1], source))
              << '\n';
}
