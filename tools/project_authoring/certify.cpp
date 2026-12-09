#include "contracts.hpp"

#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    if (std::string(argv[1]) == "--self-test") {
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
