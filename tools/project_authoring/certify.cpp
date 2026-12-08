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
                     noveltea::authoring::validate_record(argv[1], source))
              << '\n';
}
