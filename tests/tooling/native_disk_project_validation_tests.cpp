#include "tooling_native_c.h"
#include "../../tools/editor_tool/tooling_native.hpp"
#include "../../tools/editor_tool/tooling_native_project_localization.hpp"
#include "../../tools/editor_tool/tooling_native_project_bundle.hpp"
#include "../../tools/editor_tool/tooling_native_project_asset.hpp"
#include "../../tools/project_authoring/room_session.hpp"
#include "../../tools/project_authoring/native_compiled_project.hpp"
#include "../../tools/project_authoring/native_compiled_project_save_contract.hpp"
#include "../../tools/project_authoring/source_authority.hpp"
#include "noveltea/core/compiled_project_codec.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace {
using Json = jsoncons::json;

Json disk_validate(const std::filesystem::path& project_root, std::string action = "validate",
                   Json fields = Json::object())
{
    const bool command =
        action == "project-validate" || action == "validation-source-generation-proof";
    fields["projectRoot"] = project_root.string();
    fields["action"] = std::move(action);
    const auto text = noveltea::core::json_access::dump(fields);
    std::vector<std::uint8_t> bytes(16 * 1024 * 1024);
    // The native operation is stateful. A size probe followed by execution
    // would consume cold authority and incorrectly turn one invocation warm.
    const auto invoke = command ? noveltea_tooling_native_project_commands_json
                                : noveltea_tooling_native_disk_project_validation_json;
    const auto count = invoke(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(),
                              bytes.data(), bytes.size());
    REQUIRE(count > 0);
    REQUIRE(count <= bytes.size());
    return noveltea::core::json_access::parse(
               std::string(reinterpret_cast<const char*>(bytes.data()), count))
        .value();
}

std::string read(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.good());
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void write(const std::filesystem::path& path, std::string_view data)
{
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    REQUIRE(stream.good());
    stream.write(data.data(), static_cast<std::streamsize>(data.size()));
    REQUIRE(stream.good());
}

struct Copy {
    std::filesystem::path root;
    explicit Copy(std::string_view relative = "tests/projects/feature-lab")
    {
        root = std::filesystem::temp_directory_path() /
               ("noveltea-native-disk-validation-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::copy(std::filesystem::path(NOVELTEA_SOURCE_DIR) / relative, root,
                              std::filesystem::copy_options::recursive);
    }
    ~Copy()
    {
        // The native disk-validation API retains a resident ProjectSession.
        // Release it while its source tree and validation statics are still
        // alive, before deleting files or letting the test process exit.
        // The standalone CLI performs this same explicit shutdown step.
        noveltea::tooling::release_native_disk_validation_owner();
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
};

constexpr std::string_view kMinimalProject =
    "editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project";
} // namespace

TEST_CASE("Voice ducking default timings retain the native Save Contract")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
            .value();
    const auto baseline = noveltea::cli::compiled_project_save_contract(document);
    CHECK(baseline == "sc2:d10b8a2c1704d33e625412fc2e6cb69a");
    auto& ducking = document["settings"]["audio"]["voiceDucking"];
    ducking["attackMs"] = 80;
    ducking["releaseMs"] = 350;
    ducking["holdMs"] = 100;
    CHECK(noveltea::cli::compiled_project_save_contract(document) == baseline);
    ducking["attackMs"] = 0;
    CHECK(noveltea::cli::compiled_project_save_contract(document) != baseline);
}

TEST_CASE("Instant Composition Input timing preserves the Save Contract", "[composition]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json"))
            .value();
    auto& cue = document["definitions"]["scenes"][1]["program"]["events"][6]["instruction"];
    cue = noveltea::core::json_access::parse(R"({
        "id":"cue","kind":"set-composition-inputs","owner":"invocation",
        "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["a"]}},
        "set":{"count":9},"clear":[],"resetAll":false
    })")
              .value();
    const auto baseline = noveltea::cli::compiled_project_save_contract(document);
    cue["durationMs"] = 0;
    cue["easing"] = "linear";
    cue["clock"] = "gameplay";
    cue["skippable"] = true;
    cue["await"] = false;
    CHECK(noveltea::cli::compiled_project_save_contract(document) == baseline);
    cue["durationMs"] = 100;
    CHECK(noveltea::cli::compiled_project_save_contract(document) != baseline);
}

TEST_CASE("Audio Spatial Bindings retain their pre-cutover Save Contract identities", "[audio]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json"))
            .value();
    // Captured before the field rename. Same fixture and oracle in compiled-project-wire.test.ts.
    CHECK(noveltea::cli::compiled_project_save_contract(document) ==
          "sc2:f298de3ea861a0702d71186ef23d1b54");
    auto& event = document["definitions"]["scenes"][1]["program"]["events"][6]["instruction"];
    REQUIRE(event["kind"] == "audio-cue");
    for (const auto& [binding, expected] : std::array<std::pair<const char*, const char*>, 2>{
             {{R"({"kind":"scene-actor","slotId":"hero-slot"})",
               "sc2:9fe09321ebd02f0ffaa684912a7ed3ab"},
              {R"({"kind":"room-anchor","room":{"id":"start","kind":"room"},"anchorId":"door"})",
               "sc2:ea3c1137247717f9703af4e758f61a6d"}}}) {
        event["spatialBinding"] = noveltea::core::json_access::parse(binding).value();
        CHECK(noveltea::cli::compiled_project_save_contract(document) == expected);
    }
}

TEST_CASE("Stage video volume 1 is the omitted value in the Save Contract", "[audio]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
            .value();
    document["stages"][0]["nodes"].push_back(
        noveltea::core::json_access::parse(R"({"id":"tv","visual":{"kind":"video",
            "video":{"kind":"asset","id":"movie"},"startMs":0,"endMs":null,"autoplay":true,
            "speed":1,"loop":true}})")
            .value());
    auto& visual =
        document["stages"][0]["nodes"][document["stages"][0]["nodes"].size() - 1]["visual"];
    const auto contract = [&](const char* audio) {
        visual["audio"] = noveltea::core::json_access::parse(audio).value();
        return noveltea::cli::compiled_project_save_contract(document);
    };
    const auto silent = noveltea::cli::compiled_project_save_contract(document);
    const auto stereo = contract("{}");
    CHECK(stereo != silent);
    CHECK(contract(R"({"volume":1})") == stereo);
    CHECK(contract(R"({"volume":0.5})") != stereo);
    CHECK(contract(R"({"mode":"pan"})") != stereo);
}

TEST_CASE("Simulation Surface defaults preserve the native Save Contract", "[simulation]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
            .value();
    const auto baseline = noveltea::cli::compiled_project_save_contract(document);
    CHECK(baseline == "sc2:d10b8a2c1704d33e625412fc2e6cb69a");
    document["stages"][0]["nodes"].push_back(
        noveltea::core::json_access::parse(
            R"({"id":"water-sim","simulationSurface":{"material":{"material":"water"},"resolution":{"width":64,"height":64}}})")
            .value());
    auto& sim = document["stages"][0]["nodes"][document["stages"][0]["nodes"].size() - 1]
                        ["simulationSurface"];
    const auto minimal_sim = noveltea::cli::compiled_project_save_contract(document);
    CHECK(minimal_sim != baseline);
    sim["attachmentCount"] = 1;
    sim["fixedFps"] = 60;
    sim["maxSubsteps"] = 4;
    sim["seed"] = 0;
    sim["prewarmSteps"] = 0;
    sim["pausePolicy"] = "gameplay";
    CHECK(noveltea::cli::compiled_project_save_contract(document) == minimal_sim);
    sim["seed"] = 42;
    CHECK(noveltea::cli::compiled_project_save_contract(document) != minimal_sim);
    sim["seed"] = 0;
    sim["pausePolicy"] = "unscaled";
    CHECK(noveltea::cli::compiled_project_save_contract(document) != minimal_sim);
}

TEST_CASE("Particle Emitter defaults preserve the native Save Contract", "[particles]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
            .value();
    document["stages"][0]["nodes"].push_back(
        noveltea::core::json_access::parse(
            R"({"id":"sparks","particleEmitter":{"processMaterial":{"material":"move"},"drawMaterial":{"material":"spark"}}})")
            .value());
    auto& emitter = document["stages"][0]["nodes"][document["stages"][0]["nodes"].size() - 1]
                            ["particleEmitter"];
    const auto minimal = noveltea::cli::compiled_project_save_contract(document);
    const auto defaults =
        noveltea::core::json_access::parse(
            R"({"maxParticles":1024,"emitting":true,"oneShot":false,"burstCount":1024,"rate":60,"localSpace":true,"fixedFps":60,"maxSubsteps":4,"seed":0,"prewarmSteps":0,"pausePolicy":"gameplay"})")
            .value();
    for (const auto& field : defaults.object_range())
        emitter[field.key()] = field.value();
    CHECK(noveltea::cli::compiled_project_save_contract(document) == minimal);
    emitter["maxParticles"] = 2048; // The explicit burst is no longer the default.
    const auto larger = noveltea::cli::compiled_project_save_contract(document);
    CHECK(larger != minimal);
    emitter["burstCount"] = 2048;
    CHECK(noveltea::cli::compiled_project_save_contract(document) != larger);
}

TEST_CASE("World3D lighting defaults preserve the native and editor Save Contract", "[lighting]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
            .value();
    constexpr auto canvas_hash = "sc2:d10b8a2c1704d33e625412fc2e6cb69a";
    CHECK(noveltea::cli::compiled_project_save_contract(document) == canvas_hash);
    for (const auto* curve : {"aces", "none"}) {
        document["stages"][0]["toneMapping"] = curve;
        CHECK(noveltea::cli::compiled_project_save_contract(document) == canvas_hash);
    }
    document["stages"][0].erase("toneMapping");
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
        "id":"world","space":"world-3d","nodes":[{"id":"box","mesh":{"primitive":"box"}}]
    })")
                                     .value());
    const auto baseline = noveltea::cli::compiled_project_save_contract(document);
    // Identical fixture and oracle in compiled-project-wire.test.ts.
    CHECK(baseline == "sc2:ff73a271a0b4153fe14e8c2186332293");
    auto& stage = (document["stages"]).at((document["stages"]).size() - 1);
    stage["toneMapping"] = "aces";
    stage["nodes"][0]["mesh"]["castShadows"] = true;
    stage["nodes"][0]["mesh"]["receiveShadows"] = true;
    CHECK(noveltea::cli::compiled_project_save_contract(document) == baseline);
    stage["toneMapping"] = "none";
    const auto world_neutral = noveltea::cli::compiled_project_save_contract(document);
    CHECK(world_neutral != baseline);
    stage["toneMapping"] = "reinhard";
    const auto world_reinhard = noveltea::cli::compiled_project_save_contract(document);
    CHECK(world_reinhard != baseline);
    CHECK(world_reinhard != world_neutral);
    stage["toneMapping"] = "aces";
    stage["nodes"][0]["light"] = Json::object();
    CHECK(noveltea::cli::compiled_project_save_contract(document) == baseline);
    stage["nodes"][0]["light"] = jsoncons::json::object({{"kind", "point"}});
    CHECK(noveltea::cli::compiled_project_save_contract(document) != baseline);
    stage["nodes"][0].erase("light");
    stage["nodes"][0]["mesh"]["castShadows"] = false;
    CHECK(noveltea::cli::compiled_project_save_contract(document) != baseline);
}

TEST_CASE("Stage tone mapping round-trips through native disk compilation", "[lighting]")
{
    Copy project(kMinimalProject);
    const auto room = project.root / "records/rooms/start.yaml";
    const auto original = read(room);
    const auto marker = std::string_view("    - inline:\n");
    const auto position = original.find(marker);
    REQUIRE(position != std::string::npos);
    const auto write_curve = [&](std::string_view curve) {
        auto edited = original;
        edited.insert(position + marker.size(),
                      "        toneMapping: " + std::string(curve) + "\n");
        write(room, edited);
    };
    const auto compile = [&] {
        std::string error;
        auto session = noveltea::authoring::ProjectSession::open(project.root, error);
        INFO(error);
        REQUIRE(session);
        REQUIRE(session->validate_project().valid);
        const auto prepared =
            session->prepare_complete_working(session->snapshot().working_revision, {}, true);
        REQUIRE(prepared.accepted);
        return noveltea::cli::compile_native_compiled_project(
            noveltea::core::json_access::parse(prepared.complete_project_json).value());
    };
    const auto stage = [](const Json& compiled, std::string_view id) -> const Json& {
        const auto stages = compiled.at("stages").array_range();
        const auto found = std::ranges::find_if(
            stages, [&](const Json& item) { return item.at("id").as<std::string_view>() == id; });
        REQUIRE((found != stages.end()));
        return *found;
    };
    const auto baseline = compile();
    CHECK(baseline.at("saveContract") == "sc2:f4b6017efbd52f48153be8ee359f9c64");
    CHECK_FALSE(stage(baseline, "room:start:default").contains("toneMapping"));
    write_curve("none");
    const auto neutral = compile();
    CHECK(stage(neutral, "room:start:default").at("toneMapping") == "none");
    CHECK(neutral.at("saveContract") == baseline.at("saveContract"));
    for (const auto* curve : {"aces", "reinhard"}) {
        write_curve(curve);
        CHECK(disk_validate(project.root).at("valid") == false);
    }
    write(room, original);

    const auto world = project.root / "records/stages/world.yaml";
    std::filesystem::create_directories(world.parent_path());
    const std::string world_source = "id: world\nlabel: World\ndata:\n  space: world-3d\n"
                                     "  nodes: [{id: box, mesh: {primitive: box}}]\n";
    write(world, world_source);
    const auto world_baseline = compile();
    CHECK(world_baseline.at("saveContract") == "sc2:c210785f8b9cf5ad2fb614efb2d80e41");
    CHECK_FALSE(stage(world_baseline, "world").contains("toneMapping"));
    write(world, world_source + "  toneMapping: aces\n");
    const auto world_aces = compile();
    CHECK(stage(world_aces, "world").at("toneMapping") == "aces");
    CHECK(world_aces.at("saveContract") == world_baseline.at("saveContract"));

    // World outputs strip SDR and hash HDR on both targets.
    std::set<std::string> world_contracts;
    for (const std::string_view target : {"viewport", "surface, surface: feed"})
        for (const std::string_view pipeline :
             {"", ", colorPipeline: sdr", ", colorPipeline: hdr"}) {
            write(world, "id: world\nlabel: World\ndata:\n  space: world-3d\n  nodes:\n"
                         "    - id: cam\n      camera: {projection: perspective-3d, "
                         "fovDeg: 50, near: 0.1, far: 10}\n"
                         "  outputs: [{camera: {compositionInstances: [], terminal: [cam]}, "
                         "target: {kind: " +
                             std::string(target) + "}" + std::string(pipeline) + "}]\n");
            world_contracts.insert(compile().at("saveContract").as<std::string>());
        }
    CHECK(world_contracts.size() == 4);

    // Pure Canvas HDR Stage: accepts viewport + surface colorPipeline and none/aces/reinhard
    // curves, hashes HDR and strips SDR, and adds no compiledFeatures / spatial-3d requirement.
    std::filesystem::remove(world);
    const auto canvas_hdr = project.root / "records/stages/canvas-hdr.yaml";
    const auto write_canvas_hdr = [&](std::string_view pipeline, std::string_view curve) {
        std::string text = "id: canvas-hdr\nlabel: Canvas HDR\ndata:\n  space: canvas-2d\n";
        if (!curve.empty())
            text += "  toneMapping: " + std::string(curve) + "\n";
        text += "  nodes:\n    - id: cam\n      camera: {projection: canvas-2d}\n"
                "  outputs:\n    - camera: {compositionInstances: [], terminal: [cam]}\n";
        if (!pipeline.empty())
            text += "      colorPipeline: " + std::string(pipeline) + "\n";
        text += "      target: {kind: viewport}\n"
                "    - camera: {compositionInstances: [], terminal: [cam]}\n"
                "      target: {kind: surface, surface: feed}\n";
        write(canvas_hdr, text);
    };
    write_canvas_hdr("", "");
    const auto sdr_implicit = compile();
    write_canvas_hdr("sdr", "");
    const auto sdr_explicit = compile();
    CHECK(sdr_explicit.at("saveContract") == sdr_implicit.at("saveContract"));
    write_canvas_hdr("hdr", "");
    const auto hdr_default_curve = compile();
    CHECK(hdr_default_curve.at("saveContract") != sdr_implicit.at("saveContract"));
    if (hdr_default_curve.contains("compiledFeatures")) {
        const auto& features = hdr_default_curve.at("compiledFeatures").array_range();
        CHECK(std::ranges::none_of(features, [](const Json& item) {
            return item.as<std::string_view>() == "spatial-3d";
        }));
    }
    write_canvas_hdr("hdr", "none");
    const auto hdr_none_curve = compile();
    CHECK(hdr_none_curve.at("saveContract") == hdr_default_curve.at("saveContract"));
    write_canvas_hdr("hdr", "aces");
    const auto hdr_aces_curve = compile();
    write_canvas_hdr("hdr", "reinhard");
    const auto hdr_reinhard_curve = compile();
    CHECK(std::set<std::string>{hdr_default_curve.at("saveContract").as<std::string>(),
                                hdr_aces_curve.at("saveContract").as<std::string>(),
                                hdr_reinhard_curve.at("saveContract").as<std::string>()}
              .size() == 3);

    // Bloom: absent and empty differ, explicit defaults equal an empty block.
    const auto write_bloom = [&](std::string_view pipeline, std::string_view bloom) {
        write_canvas_hdr(pipeline, "");
        auto text = read(canvas_hdr);
        const auto at = text.find("      target: {kind: viewport}");
        REQUIRE(at != std::string::npos);
        write(canvas_hdr, text.insert(at, "      bloom: " + std::string(bloom) + "\n"));
    };
    write_bloom("hdr", "{}");
    const auto bloom_empty = compile();
    CHECK(bloom_empty.at("saveContract") != hdr_default_curve.at("saveContract"));
    write_bloom("hdr", "{threshold: 1, softKnee: 0.5, intensity: 0.8, scatter: 0.7}");
    CHECK(compile().at("saveContract") == bloom_empty.at("saveContract"));
    write_bloom("hdr", "{threshold: 0, scatter: 0.7}");
    CHECK(compile().at("saveContract") != bloom_empty.at("saveContract"));
    for (const auto& [pipeline, bloom] :
         std::vector<std::pair<std::string, std::string>>{{"sdr", "{}"},
                                                          {"", "{}"},
                                                          {"hdr", "{threshold: 64.5}"},
                                                          {"hdr", "{softKnee: -0.1}"},
                                                          {"hdr", "{intensity: .inf}"},
                                                          {"hdr", "{scatter: 1.1}"},
                                                          {"hdr", "{radius: 1}"}}) {
        CAPTURE(pipeline, bloom);
        write_bloom(pipeline, bloom);
        std::string error;
        auto session = noveltea::authoring::ProjectSession::open(project.root, error);
        CHECK((!session || !session->validate_project().valid));
    }
}

TEST_CASE("Colliders round-trip from records to engine data without 3D on a pure Canvas",
          "[spatial][collider]")
{
    namespace core = noveltea::core;
    Copy project(kMinimalProject);
    std::filesystem::create_directories(project.root / "records/compositions");
    std::filesystem::create_directories(project.root / "records/stages");
    const auto compile = [&](std::string_view space, std::string_view node,
                             std::string_view part) -> std::optional<Json> {
        write(project.root / "records/compositions/gate.yaml",
              "id: gate\nlabel: Gate\ndata:\n  nodes:\n    - id: part\n" + std::string(part));
        write(project.root / "records/stages/yard.yaml",
              "id: yard\nlabel: Yard\ndata:\n  space: " + std::string(space) +
                  "\n  nodes:\n    - id: mount\n      composition: gate\n    - id: wall\n" +
                  std::string(node));
        std::string error;
        auto session = noveltea::authoring::ProjectSession::open(project.root, error);
        if (!session || !session->validate_project().valid)
            return std::nullopt;
        const auto prepared =
            session->prepare_complete_working(session->snapshot().working_revision, {}, true);
        REQUIRE(prepared.accepted);
        return noveltea::cli::compile_native_compiled_project(
            core::json_access::parse(prepared.complete_project_json).value());
    };
    const auto colliders = [](const Json& compiled) {
        auto decoded = core::decode_compiled_project(compiled, "colliders.json");
        REQUIRE(decoded);
        std::vector<core::Collider> result;
        const auto collect = [&](const auto& nodes) {
            for (const auto& node : nodes)
                for (const auto& item : node.attachments)
                    if (const auto* collider = std::get_if<core::Collider>(&item))
                        result.push_back(*collider);
        };
        const auto* spatial = decoded.value().spatial();
        REQUIRE(spatial);
        collect(spatial->stages.at(core::StageId::create("yard").value()).nodes);
        collect(spatial->compositions.at(core::CompositionId::create("gate").value()).nodes);
        return result;
    };
    const auto needs_3d = [](const Json& compiled) {
        auto decoded = core::decode_compiled_project(compiled, "colliders.json");
        REQUIRE(decoded);
        return decoded.value().required_features().contains("spatial-3d");
    };
    using Kind = core::ColliderShapeKind;
    using Role = core::ColliderRole;
    const auto id = [](const char* text) { return core::ColliderId::create(text).value(); };
    const std::string shared =
        "      colliders:\n"
        "        - id: floor\n          role: containment\n"
        "          shape: {kind: polygon, points: [[0, 0], [2, 0], [0, 2]]}\n";
    const core::Collider floor{id("floor"),
                               {.kind = Kind::Polygon, .points = {{0, 0}, {2, 0}, {0, 2}}},
                               Role::Containment};

    const auto canvas = compile(
        "canvas-2d",
        "      colliders:\n"
        "        - {id: panel, shape: {kind: rectangle, center: [1, 2], size: [3, 4]}}\n"
        "        - {id: zone, role: trigger, layers: 4294967295, enabled: false, tag: door,\n"
        "           shape: {kind: circle, radius: 5}}\n"
        "        - {id: post, shape: {kind: capsule, center: [1, 2, 0], radius: 1, height: 6}}\n",
        shared);
    REQUIRE(canvas);
    CHECK_FALSE(needs_3d(*canvas));
    CHECK(colliders(*canvas) ==
          std::vector<core::Collider>{
              {id("panel"), {.kind = Kind::Rectangle, .center = {1, 2, 0}, .size = {3, 4, 0}}},
              {id("zone"),
               {.kind = Kind::Circle, .radius = 5},
               Role::Trigger,
               0xffffffffu,
               false,
               "door"},
              {id("post"), {.kind = Kind::Capsule, .center = {1, 2, 0}, .radius = 1, .height = 6}},
              floor});
    const auto world =
        compile("world-3d",
                "      transform: {rotationDeg: [30, 0, 0]}\n"
                "      colliders:\n"
                "        - {id: crate, shape: {kind: box, center: [1, 2, 3], size: [4, 5, 6]}}\n"
                "        - {id: orb, shape: {kind: sphere, radius: 2}}\n"
                "        - {id: drum, shape: {kind: cylinder, radius: 2, height: 3}}\n"
                "        - {id: step, shape: {kind: polygon, points: [[0, 0], [1, 0], [0, 1]], "
                "yMin: -1, yMax: 2}}\n",
                shared);
    REQUIRE(world);
    CHECK(needs_3d(*world));
    CHECK(colliders(*world) ==
          std::vector<core::Collider>{
              {id("crate"), {.kind = Kind::Box, .center = {1, 2, 3}, .size = {4, 5, 6}}},
              {id("orb"), {.kind = Kind::Sphere, .radius = 2}},
              {id("drum"), {.kind = Kind::Cylinder, .radius = 2, .height = 3}},
              {id("step"),
               {.kind = Kind::Polygon,
                .points = {{0, 0}, {1, 0}, {0, 1}},
                .y_min = -1.f,
                .y_max = 2.f}},
              floor});

    // Colliders never reach a save, so editing them keeps old saves valid.
    const auto bare = compile("canvas-2d", "      visible: true\n", "      visible: true\n");
    const auto added =
        compile("canvas-2d", "      visible: true\n" + shared, "      visible: true\n" + shared);
    REQUIRE(bare);
    REQUIRE(added);
    CHECK(bare->at("saveContract") == added->at("saveContract"));

    const auto one = [](std::string_view fields) {
        return "      colliders:\n        - {id: a, " + std::string(fields) + "}\n";
    };
    const std::string box = "shape: {kind: box, size: [1, 1, 1]}";
    const std::string triangle = "shape: {kind: polygon, points: [[0, 0], [2, 0], [0, 2]]}";
    for (const auto& [space, node, part] :
         std::vector<std::tuple<std::string, std::string, std::string>>{
             {"canvas-2d", one(box), ""},
             {"world-3d", one("shape: {kind: circle, radius: 1}"), ""},
             {"world-3d", one(box + ", role: containment"), ""},
             {"world-3d", one(box + ", layers: 0"), ""},
             {"world-3d", one(box + ", tag: ''"), ""},
             {"world-3d", one(box + ", mask: 1"), ""},
             {"world-3d", one(box) + "        - {id: a, " + box + "}\n", ""},
             {"world-3d", one("shape: {kind: polygon, points: [[0, 0], [2, 2], [2, 0], [0, 2]]}"),
              ""},
             {"world-3d", one("shape: {kind: polygon, points: [[0, 0], [2, 0], [0, 2]], yMax: 1}"),
              ""},
             {"world-3d",
              "      transform: {rotationDeg: [5, 0, 0]}\n" + one(triangle + ", role: containment"),
              ""}}) {
        CAPTURE(space, node, part);
        CHECK_FALSE(compile(space, node, part.empty() ? "      visible: true\n" : part));
    }

    // A Composition has no space of its own, so only its mounting Stage can reject the shape.
    auto mounted = compile("world-3d", "      visible: true\n", one(box));
    REQUIRE(mounted);
    (*mounted)["stages"][0]["space"] = "canvas-2d";
    const auto rejected = core::decode_compiled_project(*mounted, "colliders.json");
    REQUIRE_FALSE(rejected);
    CHECK(std::ranges::any_of(rejected.error(), [](const auto& diagnostic) {
        return diagnostic.code == "spatial.invalid_collider";
    }));
}

TEST_CASE("Audio Source records compile on a pure Canvas and reject unsupported fields",
          "[spatial-audio]")
{
    Copy project(kMinimalProject);
    const auto feature_lab =
        std::filesystem::path(NOVELTEA_SOURCE_DIR) / "tests/projects/feature-lab";
    const auto media = feature_lab / "assets/audio/music_loop.mp3";
    std::filesystem::create_directories(project.root / "records/assets");
    std::filesystem::create_directories(project.root / "records/compositions");
    std::filesystem::create_directories(project.root / "records/stages");
    std::filesystem::create_directories(project.root / "assets/audio");
    std::filesystem::copy_file(media, project.root / "assets/audio/music_loop.mp3");
    std::filesystem::copy_file(feature_lab / "records/assets/music-loop.yaml",
                               project.root / "records/assets/music-loop.yaml");
    const auto compile = [&](std::string_view fields,
                             std::string_view playback = "loop") -> std::optional<Json> {
        // The World settings stay inactive on a Canvas.
        write(project.root / "records/compositions/machine.yaml",
              "id: machine\nlabel: Machine\ndata:\n  nodes:\n    - id: hum\n"
              "      audioSource:\n        asset: music-loop\n        playback: " +
                  std::string(playback) + "\n" + std::string(fields));
        write(project.root / "records/stages/street.yaml",
              "id: street\nlabel: Street\ndata:\n  space: canvas-2d\n  nodes:\n"
              "    - id: first\n"
              "      composition: machine\n");
        std::string error;
        auto session = noveltea::authoring::ProjectSession::open(project.root, error);
        if (!session || !session->validate_project().valid)
            return std::nullopt;
        const auto prepared =
            session->prepare_complete_working(session->snapshot().working_revision, {}, true);
        REQUIRE(prepared.accepted);
        return noveltea::cli::compile_native_compiled_project(
            noveltea::core::json_access::parse(prepared.complete_project_json).value());
    };
    const auto neutral = compile("");
    REQUIRE(neutral);
    const auto settings = compile("        attenuation: {minDistance: 2}\n");
    REQUIRE(settings);
    for (const auto* compiled : {&*neutral, &*settings})
        if (compiled->contains("compiledFeatures"))
            CHECK(std::ranges::none_of(
                compiled->at("compiledFeatures").array_range(),
                [](const Json& item) { return item.as<std::string_view>() == "spatial-3d"; }));
    const auto contract = [&](std::string_view fields) {
        const auto compiled = compile(fields);
        REQUIRE(compiled);
        return compiled->at("saveContract").as<std::string>();
    };
    CHECK(contract("        purpose: ambience\n        gain: 1\n"
                   "        pitch: 1\n        playing: true\n        pausePolicy: gameplay\n"
                   "        loopRange: inherit\n"
                   "        mode: spatial\n") == neutral->at("saveContract").as<std::string>());
    CHECK(contract("        pitch: 2\n") != neutral->at("saveContract").as<std::string>());
    CHECK(contract("        loopRange: {startMs: 0, endMs: 1}\n") !=
          neutral->at("saveContract").as<std::string>());
    const std::string interval = "        minIntervalMs: 1\n        maxIntervalMs: 86400000\n";
    const auto one_shot = compile("", "one-shot");
    const auto explicit_one_shot =
        compile("        purpose: sound-effect\n        pitchJitter: 0\n", "one-shot");
    REQUIRE(one_shot);
    REQUIRE(explicit_one_shot);
    CHECK(one_shot->at("saveContract").as<std::string>() ==
          explicit_one_shot->at("saveContract").as<std::string>());
    CHECK(compile(interval + "        playing: false\n        pitchJitter: 12\n", "interval"));
    for (const auto& [playback, rejected] :
         std::initializer_list<std::pair<const char*, std::string>>{
             {"one-shot", "        playing: true\n"},
             {"one-shot", "        loopRange: full\n"},
             {"one-shot", "        pitchJitter: 12.5\n"},
             {"one-shot", interval},
             {"interval", ""},
             {"interval", interval + "        loopRange: full\n"},
             {"interval", "        minIntervalMs: 2\n        maxIntervalMs: 1\n"},
             {"interval", "        minIntervalMs: 0\n        maxIntervalMs: 1\n"},
             {"interval", "        minIntervalMs: 1\n        maxIntervalMs: 1.5\n"},
             {"loop", "        pitchJitter: 1\n"},
             {"loop", interval}}) {
        CAPTURE(playback, rejected);
        CHECK_FALSE(compile(rejected, playback));
    }
    for (const auto* rejected :
         {"        purpose: music\n", "        purpose: voice\n", "        purpose: ui-sound\n",
          "        gain: 1.5\n", "        pitch: 0.2\n",
          "        loopRange: {startMs: 1, endMs: 1}\n", "        loopRange: none\n",
          "        mode: pan\n        attenuation: {minDistance: 2}\n"}) {
        CAPTURE(rejected);
        CHECK_FALSE(compile(rejected));
    }
}

TEST_CASE("Default Compositing preserves the native and editor Save Contract", "[blend-mode]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
            .value();
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
        "id":"world","space":"world-3d","nodes":[{"id":"box","mesh":{"primitive":"box"}}]
    })")
                                     .value());
    // Identical fixture and oracle in compiled-project-wire.test.ts.
    const std::string baseline = "sc2:ff73a271a0b4153fe14e8c2186332293";
    auto& box = document["stages"].at(document["stages"].size() - 1)["nodes"][0];
    box["compositing"] = Json::object();
    CHECK(noveltea::cli::compiled_project_save_contract(document) == baseline);
    box["compositing"]["blendMode"] = "normal";
    CHECK(noveltea::cli::compiled_project_save_contract(document) == baseline);
    std::set<std::string> contracts{baseline};
    for (const auto* mode : {"add", "screen", "multiply"}) {
        box["compositing"]["blendMode"] = mode;
        CHECK(contracts.insert(noveltea::cli::compiled_project_save_contract(document)).second);
    }
}

TEST_CASE("Humanoid Save Contract preserves defaults and authoritative intent",
          "[model][save-contract]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
            .value();
    CHECK(noveltea::cli::compiled_project_save_contract(document) ==
          "sc2:d10b8a2c1704d33e625412fc2e6cb69a");
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
        "id":"world","space":"world-3d","nodes":[{"id":"prop","model":{
          "asset":{"kind":"asset","id":"prop"},"scene":0,"ozzClipCount":0,
          "playbackCatalog":{"nodeCount":1,"writableNodes":[0],"clips":[]}
        }}]
    })")
                                     .value());
    auto& model = (document["stages"]).at((document["stages"]).size() - 1)["nodes"][0]["model"];
    const auto legacy = noveltea::cli::compiled_project_save_contract(document);
    model["expressionWeights"] = Json::object();
    model["ik"] = Json::array();
    model["playbackCatalog"]["externalClips"] = Json::object();
    CHECK(noveltea::cli::compiled_project_save_contract(document) == legacy);
    model["gaze"] = jsoncons::json::object({{"kind", "none"}});
    const auto neutral = noveltea::cli::compiled_project_save_contract(document);
    CHECK(neutral != legacy);
    model["gaze"]["smoothMs"] = 250;
    CHECK(noveltea::cli::compiled_project_save_contract(document) == neutral);
    model["expressionWeights"]["happy"] = .5;
    const auto expressed = noveltea::cli::compiled_project_save_contract(document);
    CHECK(expressed != neutral);
    model["ik"] = noveltea::core::json_access::parse(R"([{"binding":{"limb":"leftArm"},
        "target":{"kind":"worldPoint","position":[1,2,3]}}])")
                      .value();
    const auto ik = noveltea::cli::compiled_project_save_contract(document);
    CHECK(ik != expressed);
    auto& chain = model["ik"][0];
    chain["weight"] = 1;
    chain["soften"] = 1;
    chain["twistAngleDeg"] = 0;
    chain["smoothMs"] = 125;
    CHECK(noveltea::cli::compiled_project_save_contract(document) == ik);
    chain["weight"] = .5;
    CHECK(noveltea::cli::compiled_project_save_contract(document) != ik);
    chain["weight"] = 1;
    model["clips"] = noveltea::core::json_access::parse(
                         R"([{"clip":0,"clipAsset":{"kind":"asset","id":"motion"}}])")
                         .value();
    const auto external = noveltea::cli::compiled_project_save_contract(document);
    CHECK(external != ik);
    model["clips"][0]["clipAsset"]["id"] = "other-motion";
    CHECK(noveltea::cli::compiled_project_save_contract(document) != external);
}

TEST_CASE("Character Profile kind and blink defaults preserve the native and editor Save Contract",
          "[character][save-contract]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json"))
            .value();
    auto& character = document["definitions"]["characters"][0];
    auto& profile = character["profiles"][0];
    profile["animationClips"] = noveltea::core::json_access::parse(R"([
        {"id":"talk","clock":"gameplay","frames":[
          {"durationMs":100,"layers":[{"layerId":"body","visible":true}]}
        ]}
    ])")
                                    .value();
    profile["automaticAnimations"] = noveltea::core::json_access::parse(R"({
        "blink":null,"speaking":{"clipId":"talk","role":"body"}
    })")
                                         .value();
    // Existing layered-2d hash from compiled-project-wire.test.ts.
    CHECK(noveltea::cli::compiled_project_save_contract(document) ==
          "sc2:45125e134c371ed112734043fdb402a5");
    profile["automaticAnimations"] = noveltea::core::json_access::parse(R"({
        "blink":{"clipId":"talk","role":"body","intervalMs":3000},"speaking":null
    })")
                                         .value();
    const auto interval = noveltea::cli::compiled_project_save_contract(document);
    profile["kind"] = "layered-2d";
    profile["automaticAnimations"]["blink"]["mode"] = "interval";
    CHECK(noveltea::cli::compiled_project_save_contract(document) == interval);
    auto& blink = profile["automaticAnimations"]["blink"];
    blink.erase("intervalMs");
    blink["mode"] = "random-range";
    blink["minIntervalMs"] = 1000;
    blink["maxIntervalMs"] = 3000;
    const auto random = noveltea::cli::compiled_project_save_contract(document);
    CHECK(random != interval);
    blink["doubleBlinkChance"] = 0;
    CHECK(noveltea::cli::compiled_project_save_contract(document) == random);
    blink["doubleBlinkChance"] = 0.25;
    CHECK(noveltea::cli::compiled_project_save_contract(document) != random);

    character["profiles"].push_back(noveltea::core::json_access::parse(R"({
        "id":"world","kind":"model-3d","asset":{"kind":"asset","id":"hero-model"},
        "defaultPoseId":"idle","poses":[{"id":"idle","clip":"Idle","morphWeights":{"smile":0.4}}],
        "layerMasks":{"face":["Head"]},
        "automaticAnimations":{"blink":{"intervalMs":3000,"morphWeights":{"eye":1}},
                               "speaking":{"morphWeights":{"jaw":1}}}
    })")
                                        .value());
    auto& model = (character["profiles"]).at((character["profiles"]).size() - 1);
    model["poses"][0]["nodeOverrides"]["Head"]["position"] = jsoncons::json::array({0, 1, 0});
    character["expressions"][0]["profiles"].push_back(
        jsoncons::json::object({{"profileId", "world"}, {"clip", "Smile"}}));
    character["gestures"] = noveltea::core::json_access::parse(R"([
        {"id":"wave","profiles":[{"profileId":"world","clip":"Wave","cues":[]}]}
    ])")
                                .value();
    character["idles"] = noveltea::core::json_access::parse(R"([
        {"id":"idle","kind":"bob","amplitude":0,"periodMs":1000,"clock":"gameplay",
         "profiles":[{"profileId":"world","clip":"Idle"}]}
    ])")
                             .value();
    const auto model_hash = noveltea::cli::compiled_project_save_contract(document);
    model["castShadows"] = true;
    model["receiveShadows"] = true;
    model["poses"][0]["loopMode"] = "loop";
    model["poses"][0]["rate"] = 1;
    model["poses"][0]["fadeMs"] = 0;
    model["poses"][0]["nodeOverrides"]["Head"]["mode"] = "replace";
    model["expressionSmoothing"] =
        noveltea::core::json_access::parse(R"({"mode":"smooth-damp","smoothTimeMs":120})").value();
    character["gestures"][0]["profiles"][0]["fadeInMs"] = 0;
    character["gestures"][0]["profiles"][0]["fadeOutMs"] = 0;
    character["idles"][0]["profiles"][0]["mode"] = "override";
    character["idles"][0]["profiles"][0]["weight"] = 1;
    model["automaticAnimations"]["blink"]["mode"] = "interval";
    model["automaticAnimations"]["blink"]["closeMs"] = 70;
    model["automaticAnimations"]["blink"]["holdMs"] = 50;
    model["automaticAnimations"]["blink"]["openMs"] = 90;
    model["automaticAnimations"]["speaking"]["syncMode"] = "auto";
    model["automaticAnimations"]["speaking"]["voiceThreshold"] = 0.04;
    model["automaticAnimations"]["speaking"]["attackMs"] = 35;
    model["automaticAnimations"]["speaking"]["releaseMs"] = 120;
    model["automaticAnimations"]["speaking"]["gain"] = 1;
    CHECK(noveltea::cli::compiled_project_save_contract(document) == model_hash);
    // Explicit fadeMs: 0 on an Expression overrides Profile smoothing and is distinct from omitted.
    auto& expr_mapping = (character["expressions"][0]["profiles"])
                             .at((character["expressions"][0]["profiles"]).size() - 1);
    expr_mapping["fadeMs"] = 0;
    const auto fade_zero_hash = noveltea::cli::compiled_project_save_contract(document);
    CHECK(fade_zero_hash != model_hash);
    expr_mapping["fadeMs"] = 100;
    CHECK(noveltea::cli::compiled_project_save_contract(document) != fade_zero_hash);
    expr_mapping.erase("fadeMs");
    model["automaticAnimations"]["speaking"]["gain"] = 2;
    CHECK(noveltea::cli::compiled_project_save_contract(document) != model_hash);
}

TEST_CASE("Voice ducking timing bounds are strict in native authoring and compiled decoding")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
            .value();
    const auto defaults = noveltea::core::decode_compiled_project(document);
    REQUIRE(defaults);
    const auto& policy = defaults.value().settings().audio.voice_ducking;
    CHECK(policy.attack_ms == 80);
    CHECK(policy.release_ms == 350);
    CHECK(policy.hold_ms == 100);
    auto& ducking = document["settings"]["audio"]["voiceDucking"];
    ducking["attackMs"] = 5000;
    ducking["releaseMs"] = 10000;
    ducking["holdMs"] = 0;
    const auto bounded = noveltea::core::decode_compiled_project(document);
    REQUIRE(bounded);
    CHECK(bounded.value().settings().audio.voice_ducking.attack_ms == 5000);
    CHECK(bounded.value().settings().audio.voice_ducking.release_ms == 10000);
    CHECK(bounded.value().settings().audio.voice_ducking.hold_ms == 0);

    Copy project(kMinimalProject);
    const auto manifest = project.root / "project.yaml";
    const auto original = read(manifest);
    const auto position = original.find("    voiceDucking:\n");
    REQUIRE(position != std::string::npos);
    const auto insert = position + std::string_view("    voiceDucking:\n").size();
    auto valid = original;
    valid.insert(insert, "      attackMs: 5000\n      releaseMs: 10000\n      holdMs: 0\n");
    write(manifest, valid);
    REQUIRE(disk_validate(project.root)["valid"] == true);
    for (const auto& [field, invalid] :
         std::vector<std::pair<std::string, Json>>{{"attackMs", -1},
                                                   {"attackMs", 5001},
                                                   {"releaseMs", 10001},
                                                   {"holdMs", 5001},
                                                   {"holdMs", 1.5},
                                                   {"releaseMs", "350"}}) {
        CAPTURE(field, invalid);
        auto malformed = document;
        malformed["settings"]["audio"]["voiceDucking"][field] = invalid;
        CHECK_FALSE(noveltea::core::decode_compiled_project(malformed));
        auto edited = original;
        edited.insert(insert,
                      "      " + field + ": " + noveltea::core::json_access::dump(invalid) + "\n");
        write(manifest, edited);
        CHECK(disk_validate(project.root)["valid"] == false);
    }
}

TEST_CASE("Voice cue ducking composes with timed and attributed speech fields")
{
    using namespace noveltea::core;
    using namespace noveltea::core::compiled;
    const auto golden = std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                        "editor/src/renderer/test/fixtures/compiled-project-golden";
    auto scene = noveltea::core::json_access::parse(read(golden / "scene-program.json")).value();
    auto& instruction = scene["definitions"]["scenes"][1]["program"]["events"][6]["instruction"];
    const jsoncons::json instruction_fields = jsoncons::json::object(
        {{"startMs", 125},
         {"speaker", jsoncons::json::object({{"kind", "character"}, {"id", "hero"}})},
         {"speechSync", false},
         {"duck", false}});
    instruction.merge_or_update(instruction_fields);
    const auto project = decode_compiled_project(scene);
    REQUIRE(project);
    const auto* opening = project.value().find_scene(SceneId::create("opening").value());
    REQUIRE(opening);
    const auto& cue = std::get<AudioCueInstruction>(opening->program.instructions[6]);
    CHECK(cue.start_ms == 125);
    CHECK(cue.speaker == CharacterId::create("hero").value());
    CHECK_FALSE(cue.speech_sync);
    CHECK_FALSE(cue.duck);
    instruction.erase("speaker");
    instruction.erase("speechSync");
    instruction["purpose"] = "sound-effect";
    CHECK_FALSE(decode_compiled_project(scene));

    auto dialogue =
        noveltea::core::json_access::parse(read(golden / "canonical-vocabulary.json")).value();
    auto& cues =
        dialogue["definitions"]["dialogues"][0]["program"]["blocks"][0]["segments"][0]["cues"];
    const jsoncons::json cue_fields =
        jsoncons::json::object({{"startMs", 125}, {"speechSync", false}, {"duck", false}});
    for (auto& value : (cues).array_range())
        if (value["kind"] == "voice")
            value.merge_or_update(cue_fields);
    const auto decoded = decode_compiled_project(dialogue);
    REQUIRE(decoded);
    const auto* definition =
        decoded.value().find_dialogue(DialogueId::create("cue-vocabulary").value());
    REQUIRE(definition);
    const auto& block = std::get<DialogueSequenceBlock>(definition->program.blocks[0]);
    const auto& line = std::get<DialogueLineSegment>(block.segments[0]);
    bool found = false;
    for (const auto& value : line.cues) {
        if (const auto* voice = std::get_if<DialogueVoiceCue>(&value)) {
            CHECK(voice->start_ms == 125);
            CHECK_FALSE(voice->speech_sync);
            CHECK_FALSE(voice->duck);
            found = true;
        }
    }
    CHECK(found);
    for (auto& value : (cues).array_range())
        if (value["kind"] == "sound-effect")
            value["duck"] = false;
    CHECK_FALSE(decode_compiled_project(dialogue));
}

TEST_CASE("Controller compilation closes literal imports against pinned sources",
          "[stage][controller]")
{
    auto document =
        noveltea::core::json_access::parse(
            read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                 "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
            .value();
    const auto baseline = noveltea::cli::compiled_project_save_contract(document);
    // The unchanged Phase 3 golden retains its exact pre-Controller identity.
    CHECK(baseline == "sc2:d10b8a2c1704d33e625412fc2e6cb69a");
    const auto unchanged = document;
    noveltea::cli::infer_stage_controller_resources(document,
                                                    document.at("resources").at("scripts"));
    CHECK(document == unchanged);
    CHECK(noveltea::cli::compiled_project_save_contract(document) == baseline);

    auto& scripts = document["resources"]["scripts"];
    scripts.push_back(jsoncons::json::object(
        {{"id", "controller"},
         {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", R"lua(
        local helper = import("helper")
        ctx:spawn_sprite({asset = "entry-image"})
        ctx:spawn_sprite({asset = computed_asset})
        )lua"}})}}));
    scripts.push_back(jsoncons::json::object(
        {{"id", "helper"},
         {"source", jsoncons::json::object(
                        {{"kind", "project-file"}, {"path", "project:/scripts/helper.lua"}})}}));
    document["stages"].push_back(noveltea::core::json_access::parse(R"json({
        "id":"probe","space":"canvas-2d","nodes":[{"id":"root","controller":{
        "script":{"kind":"script","id":"controller"},
        "dependencies":{"assets":[{"kind":"asset","id":"dynamic-image"}]}}}]
    })json")
                                     .value());
    Copy project(kMinimalProject);
    const std::string helper = R"lua(
        local parent = import("controller")
        ctx:spawn_sprite({asset = "helper-image"})
        ctx:spawn_mesh({primitive = "plane"})
        ctx:play_sfx("helper-audio")
        ctx.input:is_action_down("continue")
        ctx.input:is_action_down("move_left")
        ctx.input:is_action_down(computed_action)
    )lua";
    write(project.root / "scripts/helper.lua", helper);
    Json revisions =
        Json::object({{"scripts/helper.lua", noveltea::authoring::exact_source_revision(helper)}});
    const auto reader = noveltea::cli::pinned_controller_source_reader(project.root, revisions);
    const Json actions = Json::object(
        {{"move_left", jsoncons::json::object({{"keyboard", jsoncons::json::array({"left"})}})}});
    noveltea::cli::infer_stage_controller_resources(document, scripts, reader, actions);
    const auto& controller =
        (document["stages"]).at((document["stages"]).size() - 1)["nodes"][0]["controller"];
    CHECK(controller.at("requiresSpatial3D") == true);
    CHECK(controller.at("inferredDependencies") == (noveltea::core::json_access::parse(R"([
        {"assets":[{"kind":"asset","id":"entry-image"},{"kind":"asset","id":"helper-image"}],
         "audio":[{"kind":"asset","id":"helper-audio"}]}
    ])")
                                                        .value())
                                                       .at(0));
    CHECK(
        controller.at("dependencies") ==
        noveltea::core::json_access::parse(R"({"assets":[{"kind":"asset","id":"dynamic-image"}]})")
            .value());
    CHECK(noveltea::cli::compiled_project_save_contract(document) != baseline);
    const std::string neutral = "return {}";
    write(project.root / "scripts/helper.lua", neutral);
    revisions["scripts/helper.lua"] = noveltea::authoring::exact_source_revision(neutral);
    noveltea::cli::infer_stage_controller_resources(document, scripts, reader);
    CHECK_FALSE(controller.contains("requiresSpatial3D"));
    CHECK(controller.at("inferredDependencies") ==
          noveltea::core::json_access::parse(R"({"assets":[{"kind":"asset","id":"entry-image"}]})")
              .value());
}

TEST_CASE("native project validation rejects unknown Controller action literals",
          "[stage][controller][input-actions]")
{
    Copy project("tests/projects/spatial-reference-f");
    const auto script = project.root / "scripts/compass.lua";
    const auto manifest = project.root / "project.yaml";
    const auto source = read(script);
    const auto original_manifest = read(manifest);
    write(script, "local function probe(ctx)\n"
                  "  return ctx.input:is_action_down('move_left')\n"
                  "end\n" +
                      source);
    const auto validate = [&] {
        return disk_validate(project.root, "project-validate",
                             jsoncons::json::object({{"includeFontCoverageInputs", true},
                                                     {"compactValidationResponse", true},
                                                     {"finalizeSourceGenerationProof", true}}));
    };
    const auto unknown = validate();
    REQUIRE(noveltea::core::json_access::value_or(unknown, "ok", false));
    CHECK(unknown["valid"] == false);
    REQUIRE(unknown.contains("downstreamDiagnostics"));
    CHECK(noveltea::core::json_access::dump(unknown["downstreamDiagnostics"])
              .find("Unknown Input Action 'move_left'") != std::string::npos);
    write(manifest, original_manifest + "\ninputActions:\n  move_left:\n    keyboard: [left]\n");
    const auto declared = validate();
    REQUIRE(noveltea::core::json_access::value_or(declared, "ok", false));
    REQUIRE(declared.contains("downstreamDiagnostics"));
    CHECK(noveltea::core::json_access::dump(declared["downstreamDiagnostics"])
              .find("Unknown Input Action 'move_left'") == std::string::npos);
    CHECK(declared["valid"] == true);
}

TEST_CASE("native project validation checks Controller HUD Layouts and literal fields",
          "[stage][controller][layout]")
{
    Copy project("tests/projects/spatial-reference-f");
    const auto stage = project.root / "records/stages/compass.yaml";
    const auto layout = project.root / "records/layouts/ui-probe/layout.yaml";
    const auto script = project.root / "scripts/compass.lua";
    auto text = read(stage);
    const std::string attachment = "        script: compass\n";
    REQUIRE(text.find(attachment) != std::string::npos);
    text.insert(text.find(attachment) + attachment.size(), "        hudLayout: ui-probe\n");
    const auto source = read(script);
    const auto use = [&](std::string_view calls) {
        write(script, "local function probe(ctx, name)\n  ctx:set_hud_value(name, 1)\n" +
                          std::string(calls) + "end\n" + source);
    };
    const auto validate = [&] {
        auto result =
            disk_validate(project.root, "project-validate",
                          jsoncons::json::object({{"includeFontCoverageInputs", true},
                                                  {"compactValidationResponse", true},
                                                  {"finalizeSourceGenerationProof", true}}));
        REQUIRE(noveltea::core::json_access::value_or(result, "ok", false));
        return result;
    };
    const auto reports = [&](std::string_view message) {
        return noveltea::core::json_access::dump(validate()).find(message) != std::string::npos;
    };
    use("  ctx:set_hud_value('heading', 1)\n");
    CHECK(reports("HUD field 'heading' requires a hudLayout on the Controller"));
    write(stage, text);
    CHECK(reports("HUD field 'heading' is not declared by the Controller's hudLayout"));
    use("");
    const auto undeclared = validate();
    INFO(noveltea::core::json_access::dump(undeclared));
    CHECK(undeclared["valid"] == false);
    write(layout, read(layout) + R"(  contract:
    hud:
      fields:
        heading: {type: integer, nullable: false, defaultValue: 0}
      events: {}
)");
    use("  ctx:set_hud_value('heading', 1)\n  ctx:patch_hud({heading = 2, ['heading'] = 3})\n");
    const auto valid = validate();
    INFO(noveltea::core::json_access::dump(valid));
    CHECK(valid["valid"] == true);
    use("  ctx:patch_hud({heading = 2, ['speed'] = 3})\n");
    CHECK(reports("HUD field 'speed' is not declared by the Controller's hudLayout"));
}

TEST_CASE("Group bounds, child clips and Color Matrices enter the Save Contract sparsely",
          "[blend-mode][compositing]")
{
    const auto contract = [](std::string_view fields) {
        auto document =
            noveltea::core::json_access::parse(
                read(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                     "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"))
                .value();
        document["stages"].push_back(
            noveltea::core::json_access::parse(
                R"({"id":"canvas","space":"canvas-2d","nodes":[{"id":"group","flatten":true)" +
                std::string(fields) + "}]}")
                .value());
        return noveltea::cli::compiled_project_save_contract(document);
    };
    const std::string rect = R"({"x":0,"y":0,"width":10,"height":10})";
    const std::string identity = "[1,0,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0,0,1,0]";
    const std::string graded = "[1,0,0,0,0.25,0,1,0,0,0,0,0,1,0,0,0,0,0,1,0]";
    // Shared oracle with compiled-project-wire.test.ts.
    const std::string baseline = "sc2:d0d5caf125eb7ba38d7306e19ead163f";
    const auto clipped = contract(R"(,"compositing":{"clip":)" + rect + "}");
    CHECK(contract("") == baseline);
    const auto emitted = contract(R"(,"compositing":{"emission":{}})");
    CHECK(emitted == "sc2:b41962c051a0250234fe3890954b1a86");
    CHECK(contract(R"(,"compositing":{"emission":{"strength":1,"tint":"#fff"}})") == emitted);
    const auto dark = contract(R"(,"compositing":{"emission":{"strength":0}})");
    CHECK(dark == "sc2:521608b35ee63e8967265e836eb4cbd5");
    CHECK(
        contract(
            R"(,"compositing":{"emission":{"mask":{"image":{"kind":"asset","id":"mask"},"channel":"r"}}})") ==
        "sc2:75e40e2cd7ba9fa6a90c00fcd7903afa");
    CHECK(contract(R"(,"compositing":{"blendMode":"normal","colorMatrix":)" + identity + "}") ==
          baseline);
    CHECK(contract(R"(,"compositing":{"colorMatrix":)" + identity + R"(,"clip":)" + rect + "}") ==
          clipped);
    const std::set<std::string> contracts{
        baseline, clipped, contract(R"(,"compositing":{"colorMatrix":)" + graded + "}"),
        contract(R"(,"flattenBounds":)" + rect)};
    CHECK(contracts.size() == 4);

    CHECK(contract(R"(,"compositing":{"blurRadius":0})") == baseline);
    CHECK_FALSE(contracts.contains(contract(R"(,"compositing":{"blurRadius":8})")));

    const auto mask = [&](std::string_view fields) {
        return contract(R"(,"compositing":{"mask":{"image":{"kind":"asset","id":"mask"})" +
                        std::string(fields) + "}}");
    };
    CHECK(mask("") != baseline);
    CHECK(mask(R"(,"channel":"a","coordinates":"artwork","coverage":"continuous","offset":[0,0],)"
               R"("scale":[1,1],"rotation":0,"invert":false,"cutoff":0.5,"feather":0)") ==
          mask(""));
    CHECK(mask(R"(,"channel":"r")") != mask(""));
    CHECK(mask(R"(,"cutoff":0)") != mask(""));

    const auto sway = [&](std::string_view fields) {
        return contract(R"(,"deformation":{"kind":"sway")" + std::string(fields) + "}");
    };
    CHECK(sway("") == baseline);
    CHECK(sway(R"(,"direction":[1,0],"amplitude":0,"frequency":0.5,"phase":0,"anchor":[0.5,0],)"
               R"("clock":"gameplay")") == baseline);
    CHECK(sway(R"(,"amplitude":4)") != baseline);
    CHECK(sway(R"(,"frequency":0)") != baseline);
    const auto weighted = [&](std::string_view fields) {
        return sway(R"(,"influence":{"image":{"kind":"asset","id":"weights"})" +
                    std::string(fields) + "}");
    };
    CHECK(weighted("") != baseline);
    CHECK(weighted(R"(,"channel":"r")") == weighted(""));
    CHECK(weighted(R"(,"channel":"g")") != weighted(""));

    const auto slots = [&](std::string_view fields) {
        return contract(R"(,"deformation":{"kind":"weightedTransform","influence":{"image":)"
                        R"({"kind":"asset","id":"weights"}})" +
                        std::string(fields) + "}");
    };
    CHECK(slots("") == baseline);
    CHECK(slots(R"(,"r":{},"a":{"pivot":[0.5,0.5],"translation":[0,0],"scale":[1,1],)"
                R"("rotation":0})") == baseline);
    const auto turned = slots(R"(,"r":{"rotation":5})");
    CHECK(turned != baseline);
    CHECK(slots(R"(,"r":{"rotation":5,"scale":[1,1]})") == turned);
    // The same number on another slot, or a resting slot that shares the weight, differs.
    CHECK(slots(R"(,"g":{"rotation":5})") != turned);
    CHECK(slots(R"(,"r":{"rotation":5},"g":{})") != turned);
}

TEST_CASE("native project validation bounds local rectangles and refuses to grade custom shaders",
          "[stage][compositing]")
{
    Copy project(kMinimalProject);
    std::filesystem::create_directories(project.root / "records/stages");
    std::filesystem::create_directories(project.root / "records/materials");
    std::filesystem::create_directories(project.root / "shaders");
    write(project.root / "shaders/tone.sc",
          "$input v_texcoord0, v_color0\n#include <bgfx_shader.sh>\n"
          "SAMPLER2D(s_texColor, 0);\nvoid main() { gl_FragColor = "
          "texture2D(s_texColor, v_texcoord0) * v_color0; }\n");
    write(project.root / "records/materials/plain.yaml",
          "id: plain\nlabel: Plain\ndata:\n  base: {kind: preset, preset: engine-2d}\n");
    write(project.root / "records/materials/custom.yaml",
          "id: custom\nlabel: Custom\ndata:\n  base: {kind: preset, preset: engine-2d}\n"
          "  shader: {fragment: {kind: project, path: shaders/tone.sc}}\n");
    // Inherits its fragment.
    write(project.root / "records/materials/derived.yaml",
          "id: derived\nlabel: Derived\ndata:\n  base: {kind: material, material: custom}\n");
    for (const std::string id : {"particle-process", "particle-draw"})
        write(project.root / ("records/materials/" + id + ".yaml"),
              "id: " + id + "\nlabel: " + id + "\ndata:\n  base: {kind: preset, preset: " + id +
                  "-standard}\n");
    const auto validate = [&](std::string_view node, std::string_view space = "canvas-2d") {
        write(project.root / "records/stages/lantern.yaml",
              "id: lantern\nlabel: Lantern\ndata:\n  space: " + std::string(space) +
                  "\n  nodes:\n    - {id: node, " + std::string(node) + "}\n");
        const auto result = noveltea::core::json_access::dump(
            disk_validate(project.root, "project-validate",
                          jsoncons::json::object({{"includeFontCoverageInputs", true},
                                                  {"compactValidationResponse", true},
                                                  {"finalizeSourceGenerationProof", true}})));
        INFO(result);
        for (const auto* code :
             {"spatial.emission_limited", "spatial.emission_material",
              "spatial.color_matrix_custom_fragment", "spatial.visual_mask_custom_fragment",
              "spatial.visual_mask_requires_transparency", "spatial.deformation_custom_vertex",
              "Deformation requires gridMesh", "requires flattenBounds", "is outside its domain",
              "Visual Mask on a Mesh requires a transparent Mesh", "Local bounds must stay within",
              "Flatten bounds require a flattened group", "Blur requires a flattened group",
              "A child clip requires a Canvas Stage", "spatial.attachment_conflict",
              "burstCount must not exceed maxParticles", "brush requires interactionBounds",
              "supports only Blend Mode and Visual Mask"})
            if (result.find(code) != std::string::npos)
                return std::string(code);
        return result.find("\"valid\":true") != std::string::npos ? std::string("valid") : result;
    };
    const std::string matrix = "colorMatrix: [1,0,0,0,0.25,0,1,0,0,0,0,0,1,0,0,0,0,0,1,0]";
    const std::string rejected = "spatial.color_matrix_custom_fragment";
    const auto draw = [&](std::string_view material, std::string_view compositing) {
        return "visualColor: '#ffffff', materialApplication: {material: " + std::string(material) +
               "}, compositing: {" + std::string(compositing) + "}";
    };
    const auto group = [&](std::string_view material) {
        return "flatten: true, flattenMaterialApplication: {material: " + std::string(material) +
               "}, compositing: {" + matrix + "}";
    };
    CHECK(validate(draw("plain", matrix)) == "valid");
    CHECK(validate(draw("custom", matrix)) == rejected);
    CHECK(validate(draw("derived", matrix)) == rejected);
    CHECK(validate(draw("custom", "colorMatrix: "
                                  "[1,0,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0,0,1,0]")) == "valid");
    CHECK(validate(group("plain")) == "valid");
    CHECK(validate(group("custom")) == rejected);
    CHECK(validate("flatten: true, compositing: {" + matrix + "}, children: [{id: child, " +
                   draw("custom", "") + "}]") == "valid");

    const auto emitter = [](std::string_view fields, std::string_view node = "") {
        return "particleEmitter: {processMaterial: {material: particle-process}, "
               "drawMaterial: {material: particle-draw}" +
               std::string(fields) + "}" + std::string(node);
    };
    for (const auto* space : {"canvas-2d", "world-3d"})
        CHECK(
            validate(emitter(", maxParticles: 8, burstCount: 8", ", compositing: {blendMode: add}"),
                     space) == "valid");
    CHECK(validate(emitter(", maxParticles: 8, burstCount: 9")) ==
          "burstCount must not exceed maxParticles");
    CHECK(validate(emitter(", pointerBrush: {}")) == "brush requires interactionBounds");
    CHECK(validate(emitter("", ", compositing: {" + matrix + "}")) ==
          "supports only Blend Mode and Visual Mask");

    // The mask image is a mandatory, typed dependency, and only engine fragments accept one.
    const auto feature_lab =
        std::filesystem::path(NOVELTEA_SOURCE_DIR) / "tests/projects/feature-lab";
    std::filesystem::create_directories(project.root / "records/assets");
    std::filesystem::create_directories(project.root / "assets/images");
    std::filesystem::copy_file(feature_lab / "assets/images/cursor-marked.png",
                               project.root / "assets/images/cursor-marked.png");
    std::filesystem::copy_file(feature_lab / "records/assets/cursor-marked.yaml",
                               project.root / "records/assets/cursor-marked.yaml");
    const std::string mask = "mask: {image: cursor-marked, channel: r, invert: true}";
    const std::string local = "mask: {image: cursor-marked, coordinates: local}";
    const std::string emission =
        "emission: {strength: 0, tint: '#ffcc80', mask: {image: cursor-marked, channel: b}}";
    CHECK(validate(draw("plain", emission)) == "valid");
    CHECK(validate(draw("plain", "emission: {}, blendMode: screen")) == "spatial.emission_limited");
    CHECK(validate(draw("plain", "emission: {}, blendMode: multiply")) ==
          "spatial.emission_limited");
    CHECK(validate(draw("plain", "emission: {strength: 0, mask: {image: absent}}")) != "valid");
    CHECK(validate(draw("derived", emission)) == "spatial.emission_material");
    CHECK(validate("flatten: true, flattenMaterialApplication: {material: custom}, compositing: "
                   "{emission: {}}") == "spatial.emission_material");
    CHECK(validate("flatten: true, compositing: {" + emission + "}, children: [{id: child, " +
                   draw("custom", "") + "}]") == "valid");
    CHECK(validate(draw("plain", mask)) == "valid");
    CHECK(validate(draw("plain", "mask: {image: absent}")) != "valid");
    CHECK(validate(draw("custom", mask)) == "spatial.visual_mask_custom_fragment");
    CHECK(validate("flatten: true, compositing: {" + mask + "}, children: [{id: child, " +
                   draw("custom", "") + "}]") == "valid");
    CHECK(validate("flatten: true, compositing: {" + local + "}") == "requires flattenBounds");
    CHECK(validate("flatten: true, compositing: {blurRadius: 12}") == "valid");
    CHECK(validate(draw("plain", "blurRadius: 12")) == "Blur requires a flattened group");
    CHECK(validate("flatten: true, flattenBounds: {x: 0, 'y': 0, width: 10, height: 10}, "
                   "compositing: {" +
                   local + "}") == "valid");
    const auto sway = [&](std::string_view fields) {
        return "gridMesh: {columns: 4, rows: 4}, deformation: {kind: sway" + std::string(fields) +
               "}";
    };
    const std::string visual = "visualColor: '#ffffff', ";
    write(project.root / "shaders/bend.sc",
          "$input a_position, a_texcoord0, a_color0\n$output v_texcoord0, v_color0\n"
          "#include <bgfx_shader.sh>\nvoid main() { gl_Position = mul(u_modelViewProj, "
          "vec4(a_position.xy, 0.0, 1.0)); v_texcoord0 = a_texcoord0; v_color0 = a_color0; }\n");
    write(project.root / "records/materials/bent.yaml",
          "id: bent\nlabel: Bent\ndata:\n  base: {kind: preset, preset: engine-2d}\n"
          "  shader: {vertex: {kind: project, path: shaders/bend.sc}}\n");
    CHECK(validate(visual + sway(", amplitude: 4")) == "valid");
    CHECK(validate(visual + sway(", influence: {image: cursor-marked, channel: g}")) == "valid");
    CHECK(validate(visual + sway(", influence: {image: absent}")) != "valid");
    CHECK(validate(draw("custom", "") + ", " + sway("")) == "valid");
    CHECK(validate(draw("bent", "") + ", " + sway("")) == "spatial.deformation_custom_vertex");
    CHECK(validate(visual + "deformation: {kind: sway}") == "Deformation requires gridMesh");
    CHECK(validate("flatten: true, " + sway("")) == "requires flattenBounds");
    CHECK(validate(visual + sway(", direction: [0, 0]")) == "is outside its domain");
    CHECK(validate(visual + sway(", anchor: [0, 1.5]")) != "valid");
    const auto slots = [&](std::string_view fields) {
        return validate(visual +
                        "gridMesh: {columns: 4, rows: 4}, deformation: "
                        "{kind: weightedTransform" +
                        std::string(fields) + "}");
    };
    const std::string weights = ", influence: {image: cursor-marked}";
    CHECK(slots(weights + ", r: {rotation: 5}, a: {scale: [-1, 2], pivot: [0, 1.5]}") == "valid");
    CHECK(slots(", r: {rotation: 5}") != "valid");
    CHECK(slots(", influence: {image: absent}, r: {}") != "valid");
    CHECK(slots(", influence: {image: cursor-marked, channel: g}") != "valid");
    CHECK(slots(weights + ", clock: unscaled") != "valid");
    CHECK(slots(weights + ", x: {}") != "valid");
    CHECK(slots(weights + ", g: {scale: [1, 2000]}") != "valid");

    const auto shape = [&](std::string_view fields) {
        return validate(visual + "gridMesh: {columns: 4, rows: 4}, deformation: {kind: " +
                        std::string(fields) + "}");
    };
    CHECK(shape("bend, axis: [1, 0], angle: -90, tilt: 90, influence: {image: cursor-marked}") ==
          "valid");
    CHECK(shape("wave, amplitude: 4, wavelength: 20, speed: -5, clock: unscaled") == "valid");
    CHECK(shape("expand, scale: [1.5, 0], strength: 0.5") == "valid");
    CHECK(shape("displacementMap, amplitude: [4, -4], channels: [b, g, r], alphaInfluence: true" +
                weights) == "valid");
    CHECK(shape("bend, angle: 400") != "valid");
    CHECK(shape("wave, wavelength: 0") != "valid");
    CHECK(shape("expand, strength: 2") != "valid");
    CHECK(shape("displacementMap, amplitude: [4, -4]") != "valid");
    CHECK(shape("displacementMap, channels: [r, g, a]" + weights) != "valid");
    CHECK(shape("displacementMap, influence: {image: absent}") != "valid");
    const auto mesh = [&](std::string_view fields) {
        return validate("mesh: {primitive: plane" + std::string(fields) + "}, compositing: {" +
                            mask + "}",
                        "world-3d");
    };
    CHECK(mesh("") == "Visual Mask on a Mesh requires a transparent Mesh");
    CHECK(mesh(", transparent: true") == "valid");

    // A World Mesh owns its Material, so its vertex shader counts too.
    write(project.root / "shaders/bend-world.sc",
          "$input a_position, a_normal, a_tangent, a_texcoord0, a_color0, a_indices, a_weight\n"
          "$output v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent\n"
          "#include <bgfx_shader.sh>\nvoid main() { gl_Position = mul(u_modelViewProj, "
          "vec4(a_position, 1.0)); v_texcoord0 = a_texcoord0; v_color0 = a_color0 + a_indices * "
          "a_weight; "
          "v_worldPos = a_position; v_worldNormal = a_normal; v_worldTangent = a_tangent; }\n");
    write(project.root / "records/materials/bent-world.yaml",
          "id: bent-world\nlabel: Bent World\ndata:\n  base: {kind: preset, preset: "
          "engine-3d-unlit}\n"
          "  shader: {vertex: {kind: project, path: shaders/bend-world.sc}}\n");
    const auto swaying_mesh = [&](std::string_view fields) {
        return validate("mesh: {" + std::string(fields) + "}, " + sway(", amplitude: 0.1"),
                        "world-3d");
    };
    CHECK(validate(visual + sway("") + ", compositing: {" + emission + "}", "world-3d") == "valid");
    CHECK(validate("mesh: {primitive: plane, materialApplication: {material: bent-world}}, "
                   "compositing: {emission: {}}",
                   "world-3d") != "valid");
    CHECK(swaying_mesh("primitive: plane") == "valid");
    CHECK(swaying_mesh("primitive: box") != "valid");
    CHECK(swaying_mesh("primitive: plane, materialApplication: {material: bent-world}") ==
          "spatial.deformation_custom_vertex");

    CHECK(validate("compositing: {clip: {x: 0, 'y': 0, width: 10, height: 10}}") == "valid");
    CHECK(validate("compositing: {clip: {x: 0, 'y': 0, width: 10, height: 10}, blendMode: add}") ==
          "spatial.attachment_conflict");
    CHECK(validate("visualColor: '#ffffff', compositing: {clip: {x: 0, 'y': 0, width: 1, height: "
                   "1}}",
                   "world-3d") == "A child clip requires a Canvas Stage");
    CHECK(validate("compositing: {clip: {x: 1048570, 'y': 0, width: 10, height: 10}}") ==
          "Local bounds must stay within");
    CHECK(validate("flatten: true, flattenBounds: {x: 0, 'y': -1048577, width: 1, height: 1}") ==
          "Local bounds must stay within");
    CHECK(validate("flattenBounds: {x: 0, 'y': 0, width: 1, height: 1}") ==
          "Flatten bounds require a flattened group");
    CHECK(validate("flatten: true, flattenBounds: {x: 0, 'y': 0, width: 1, height: 1}") == "valid");
}

TEST_CASE("native project validation resolves sibling Stage outputs in each Room",
          "[spatial][working-validation]")
{
    Copy project(kMinimalProject);
    std::filesystem::create_directories(project.root / "records/stages");
    const auto stage = [&](const std::string& id, std::string_view node, bool produces) {
        write(project.root / "records/stages" / (id + ".yaml"),
              "id: " + id + "\nlabel: " + id +
                  "\ndata:\n  space: canvas-2d\n  nodes:\n"
                  "    - {id: camera, camera: {projection: canvas-2d}}\n    - {id: node" +
                  std::string(node) + "}\n" +
                  (produces ? "  outputs:\n    - camera: {compositionInstances: [], terminal: "
                              "[camera]}\n      target: {kind: surface, surface: feed}\n"
                            : ""));
    };
    const auto validate = [&](std::string_view mounts) {
        write(project.root / "records/rooms/unrelated.yaml",
              "id: unrelated\nlabel: Unrelated\ndata:\n  displayName: Unrelated\n"
              "  description: Sibling Stages.\n  stages: [" +
                  std::string(mounts) + "]\n");
        const auto result = noveltea::core::json_access::dump(
            disk_validate(project.root, "project-validate",
                          jsoncons::json::object({{"includeFontCoverageInputs", true},
                                                  {"compactValidationResponse", true},
                                                  {"finalizeSourceGenerationProof", true}})));
        for (const auto* code : {"spatial.missing_surface_producer", "spatial.surface_cycle",
                                 "either an image or a Stage Output"})
            if (result.find(code) != std::string::npos)
                return std::string(code);
        return result.find("\"valid\":true") != std::string::npos ? std::string("valid") : result;
    };
    const std::string wall = "{slotId: view, stage: wall}";
    const std::string source = "{surface: feed, mount: cam}";
    const std::string masked =
        ", visualColor: '#ffffff', compositing: {mask: {output: " + source + ", channel: r}}";
    stage("street", ", visualColor: '#ff0000'", true);
    for (const auto& consumer : {", visualOutput: " + source, masked}) {
        CAPTURE(consumer);
        stage("wall", consumer, false);
        CHECK(validate(wall + ", {slotId: cam, stage: street}") == "valid");
        CHECK(validate(wall + ", {slotId: other, stage: street}") ==
              "spatial.missing_surface_producer");
        CHECK(validate(wall) == "spatial.missing_surface_producer");
    }
    stage("wall", ", visualColor: '#ffffff', compositing: {mask: {channel: r}}", false);
    CHECK(validate(wall) == "either an image or a Stage Output");
    // Two cameras that show each other never settle.
    stage("wall", ", visualOutput: " + source, true);
    stage("street", ", visualOutput: {surface: feed, mount: view}", true);
    CHECK(validate(wall + ", {slotId: cam, stage: street}") == "spatial.surface_cycle");
}

TEST_CASE("native project validation requires a blended Material under an artistic Blend Mode",
          "[stage][blend-mode]")
{
    Copy project(kMinimalProject);
    std::filesystem::create_directories(project.root / "records/stages");
    std::filesystem::create_directories(project.root / "records/materials");
    const auto material = [&](std::string_view alpha) {
        write(project.root / "records/materials/glow.yaml",
              "id: glow\nlabel: Glow\ndata:\n  base: {kind: preset, preset: engine-3d-pbr}\n" +
                  std::string(alpha));
    };
    const auto stage = [&](std::string_view mesh, std::string_view mode) {
        write(project.root / "records/stages/lantern.yaml",
              "id: lantern\nlabel: Lantern\ndata:\n  space: world-3d\n  nodes:\n"
              "    - id: glass\n      mesh: {primitive: plane" +
                  std::string(mesh) + "}\n      compositing: {blendMode: " + std::string(mode) +
                  "}\n");
    };
    const auto validate = [&] {
        return noveltea::core::json_access::dump(
            disk_validate(project.root, "project-validate",
                          jsoncons::json::object({{"includeFontCoverageInputs", true},
                                                  {"compactValidationResponse", true},
                                                  {"finalizeSourceGenerationProof", true}})));
    };
    const auto rejected = [&] {
        const auto result = validate();
        INFO(result);
        return result.find("Blend Mode") != std::string::npos;
    };
    material("");
    stage(", materialApplication: {material: glow}", "add");
    CHECK(rejected());
    stage(", materialApplication: {material: glow}", "normal");
    CHECK_FALSE(rejected());
    material("  alphaMode: blend\n");
    stage(", materialApplication: {material: glow}", "add");
    CHECK_FALSE(rejected());
    CHECK(validate().find("\"valid\":true") != std::string::npos);
    stage("", "multiply");
    CHECK(rejected());
    stage(", transparent: true", "multiply");
    CHECK_FALSE(rejected());
}

TEST_CASE("working Drop Surface mask proofs follow overlays and tombstones", "[working-validation]")
{
    Copy project("tests/projects/spatial-reference-a");
    const std::string relative = "assets/images/white.png";
    const auto bytes = read(project.root / relative);
    const auto revision = noveltea::authoring::exact_source_revision(bytes);
    Json effective = Json::object();
    effective["assets"]["white"]["data"] = jsoncons::json::object(
        {{"kind", "image"}, {"source", jsoncons::json::object({{"path", relative}})}});
    effective["stages"]["stage"]["data"]["nodes"] = Json::array({jsoncons::json::object(
        {{"dropSurface",
          jsoncons::json::object(
              {{"mask", jsoncons::json::object(
                            {{"$ref", jsoncons::json::object({{"id", "white"}})}})}})}})});
    std::map<std::string, std::string> revisions{{relative, revision}}, overlays;
    std::set<std::string> deletions;
    DropMaskInspectionCache cache;
    std::size_t inspections = 0;
    const auto check = [&] {
        inspections = 0;
        return native_project_drop_mask_diagnostics(effective, project.root, revisions, &cache,
                                                    &inspections, &overlays, &deletions);
    };
    CHECK(check().empty());
    CHECK(inspections == 1);
    CHECK(check().empty());
    CHECK(inspections == 0);
    overlays[relative] = "not an image";
    revisions[relative] = noveltea::authoring::exact_source_revision(overlays.at(relative));
    REQUIRE(check().size() == 1);
    CHECK(inspections == 1);
    REQUIRE(check().size() == 1);
    CHECK(inspections == 0);
    overlays.clear();
    deletions.insert(relative);
    revisions[relative] = "absent";
    REQUIRE(check().size() == 1);
    CHECK(inspections == 0);
    // Active overlay wins even if its previous source is a tombstone.
    overlays[relative] = bytes;
    revisions[relative] = revision;
    CHECK(check().empty());
    CHECK(inspections == 1);
    CHECK(read(project.root / relative) == bytes);
}

TEST_CASE("native disk validation stays resident and proves edits without mutating YAML",
          "[native-disk-validation]")
{
    Copy project;
    const auto source = project.root / "scripts/notice-board.lua";
    const auto room = project.root / "records/rooms/room-lifecycle-roundtrip.yaml";
    const auto original_script = read(source);
    const auto original_room = read(room);
    const auto original_manifest = read(project.root / "project.yaml");

    const auto cold = disk_validate(project.root);
    REQUIRE(cold["ok"] == true);
    REQUIRE(cold["valid"] == true);
    REQUIRE(cold["warm"] == false);
    // Independently captured Feature Lab TypeScript CLI oracle: the compiler
    // publishes its AUTHORING_* identity as well as the author's source
    // diagnostic. Internal conditional-selector hints are not CLI findings.
    REQUIRE(cold["cliDiagnostics"].size() == 2);
    REQUIRE(cold["cliDiagnostics"][0]["code"] == "AUTHORING_HOTSPOT_AUTHORING_TARGET_NONE");
    REQUIRE(cold["cliDiagnostics"][1]["code"] == "hotspot.authoring.target.none");
    for (const auto& diagnostic : (cold["cliDiagnostics"]).array_range()) {
        REQUIRE(diagnostic["severity"] == "info");
        REQUIRE(diagnostic["path"] ==
                "/interactables/custom-board/data/presentation/inputRegions/5/target");
        REQUIRE(diagnostic["sourceUrl"] == "project:/records/interactables/custom-board.yaml");
        REQUIRE(diagnostic["line"] == 154);
        REQUIRE(diagnostic["column"] == 11);
    }
    const auto warm = disk_validate(project.root / ".");
    REQUIRE(warm["ok"] == true);
    REQUIRE(warm["valid"] == true);
    REQUIRE(warm["warm"] == true);
    REQUIRE(warm["diagnostics"] == cold["diagnostics"]);
    REQUIRE(warm["cliDiagnostics"] == cold["cliDiagnostics"]);
    REQUIRE(warm["work"]["recheckedRecords"] == 0);
    REQUIRE(warm["work"]["retainedRecords"] > 0);
    REQUIRE(warm["work"]["globalStageExecutions"] == 0);
    REQUIRE(warm["work"]["diagnosticAssemblies"] == 0);
    REQUIRE(warm["work"]["sourceLocationRebuilds"] == 0);

    // A change is observed by content revision even when no watcher event
    // is delivered to the request. The changed source cannot reuse the proof.
    write(source, original_script + "\nText.tr(dynamic)\n");
    const auto bad_lua = disk_validate(project.root);
    REQUIRE(bad_lua["ok"] == true);
    REQUIRE(bad_lua["valid"] == false);
    REQUIRE(bad_lua["warm"] == true);
    REQUIRE(bad_lua["work"]["recheckedRecords"] == 0);
    const auto retained_bad_lua = disk_validate(project.root);
    REQUIRE(retained_bad_lua["diagnostics"] == bad_lua["diagnostics"]);
    REQUIRE(retained_bad_lua["work"]["globalStageExecutions"] == 0);
    REQUIRE(retained_bad_lua["work"]["diagnosticAssemblies"] == 0);
    auto relabeled = original_room;
    const auto label = relabeled.find("label: ");
    REQUIRE(label != std::string::npos);
    const auto line_end = relabeled.find('\n', label);
    relabeled.replace(label, line_end - label, "label: Retained invalid-result check");
    write(room, relabeled);
    const auto retained_invalid = disk_validate(project.root);
    REQUIRE(retained_invalid["valid"] == false);
    REQUIRE(retained_invalid["diagnostics"] == bad_lua["diagnostics"]);
    // The named-Message/translation stage is separately invalidated here;
    // this conservative path must still retain the same invalid answer.
    REQUIRE(retained_invalid["work"]["recheckedRecords"] == 1);
    REQUIRE(retained_invalid["work"]["globalStageExecutions"] == 1);
    REQUIRE(retained_invalid["work"]["localizationRebuilds"] == 1);
    REQUIRE(disk_validate(project.root, "release")["ok"] == true);
    const auto independently_rebuilt = disk_validate(project.root);
    REQUIRE(independently_rebuilt["diagnostics"] == retained_invalid["diagnostics"]);
    REQUIRE(independently_rebuilt["cliDiagnostics"] == retained_invalid["cliDiagnostics"]);
    write(room, original_room);
    write(source, original_script);
    REQUIRE(disk_validate(project.root)["valid"] == true);
    const auto has_code = [](const Json& snapshot, std::string_view code) {
        return std::any_of((snapshot.at("diagnostics")).array_range().begin(),
                           (snapshot.at("diagnostics")).array_range().end(), [&](const Json& item) {
                               return noveltea::core::json_access::value_or(item, "code",
                                                                            std::string{}) == code;
                           });
    };
    write(source, original_script + "\nText.msg('missing.cache.test')\n");
    const auto missing_message = disk_validate(project.root);
    REQUIRE(missing_message["valid"] == false);
    REQUIRE(has_code(missing_message, "authoring.localization.lua_named_message_missing"));
    const auto retained_missing = disk_validate(project.root);
    REQUIRE(retained_missing["diagnostics"] == missing_message["diagnostics"]);
    REQUIRE(retained_missing["work"]["diagnosticAssemblies"] == 0);
    write(source, original_script + "\nText.msg('lab.greeting')\n");
    const auto missing_arguments = disk_validate(project.root);
    REQUIRE(missing_arguments["valid"] == false);
    REQUIRE(has_code(missing_arguments, "authoring.localization.lua_message_arguments_missing"));
    REQUIRE(disk_validate(project.root, "release")["ok"] == true);
    REQUIRE(disk_validate(project.root)["diagnostics"] == missing_arguments["diagnostics"]);
    write(source, original_script);
    REQUIRE(disk_validate(project.root)["valid"] == true);

    write(room, "not: [valid\n");
    const auto invalid_yaml = disk_validate(project.root);
    REQUIRE(invalid_yaml["valid"] == false);
    bool attributed = false;
    for (const auto& diagnostic : (invalid_yaml["diagnostics"]).array_range())
        attributed |=
            noveltea::core::json_access::value_or(diagnostic, "sourcePath", std::string("")) ==
            "records/rooms/room-lifecycle-roundtrip.yaml";
    REQUIRE(attributed);
    const auto repeated_invalid = disk_validate(project.root);
    REQUIRE(repeated_invalid["diagnostics"] == invalid_yaml["diagnostics"]);
    REQUIRE(repeated_invalid["work"]["recheckedRecords"] == 0);
    REQUIRE(repeated_invalid["work"]["globalStageExecutions"] == 0);
    REQUIRE(repeated_invalid["work"]["diagnosticAssemblies"] == 0);
    write(room, original_room);
    REQUIRE(disk_validate(project.root)["valid"] == true);
    REQUIRE(read(project.root / "project.yaml") == original_manifest);
    REQUIRE(read(room) == original_room);
    REQUIRE(read(source) == original_script);

    // Physical removal/recreation changes authoritative source inventory.
    // The resident now handles attributable membership deltas without a
    // cold readmission; the public result must stay valid and exact.
    REQUIRE(std::filesystem::remove(room));
    const auto deleted_record = disk_validate(project.root);
    REQUIRE(deleted_record["ok"] == true);
    REQUIRE(deleted_record["warm"] == true);
    for (const auto& diagnostic : (deleted_record["diagnostics"]).array_range())
        REQUIRE(noveltea::core::json_access::value_or(diagnostic, "code", std::string("")) !=
                "WORKSPACE_SOURCE_READ");
    write(room, original_room);
    const auto recreated_record = disk_validate(project.root);
    REQUIRE(recreated_record["ok"] == true);
    REQUIRE(recreated_record["valid"] == true);
    REQUIRE(recreated_record["warm"] == true);

    REQUIRE(disk_validate(project.root, "release")["ok"] == true);
    const auto restarted = disk_validate(project.root);
    REQUIRE(restarted["ok"] == true);
    REQUIRE(restarted["warm"] == false);
    REQUIRE(restarted["valid"] == true);
    REQUIRE(disk_validate(project.root, "release")["ok"] == true);
}

TEST_CASE("validation final proof reuses admission and rejects intervening disk changes",
          "[native-disk-validation]")
{
    Copy project;
    const auto room = project.root / "records/rooms/feature-lab-home.yaml";
    const auto original = read(room);
    const auto cold = disk_validate(project.root, "project-validate",
                                    jsoncons::json::object({{"includeFontCoverageInputs", true}}));
    REQUIRE(cold["valid"] == true);
    auto edited = original;
    const auto label = edited.find("label: Feature Lab Home");
    REQUIRE(label != std::string::npos);
    edited.replace(label, std::string("label: Feature Lab Home").size(), "label: Edited Home");
    write(room, edited);
    const auto changed =
        disk_validate(project.root, "project-validate",
                      jsoncons::json::object({{"includeFontCoverageInputs", true}}));
    REQUIRE(changed["valid"] == true);
    REQUIRE(changed["warm"] == true);
    REQUIRE(changed["work"]["sessionAdmissions"] == cold["work"]["sessionAdmissions"]);
    REQUIRE(changed["work"]["recheckedRecords"] == 1);
    // Reference indexing must not ask every retained record for another
    // normalized snapshot when just one Room's label changed.
    REQUIRE(changed["work"]["referenceIndexedRecords"] == 1);
    REQUIRE(changed["work"]["localizationRebuilds"] == 0);
    REQUIRE(changed["work"]["globalStageExecutions"] == 0);
    REQUIRE(changed["work"]["globalStageReuses"] == 1);
    // A diagnostics-only source location update can reuse prior findings;
    // at most one diagnostic assembly is permitted for this single edit.
    REQUIRE(changed.at("work").contains("diagnosticAssemblies"));
    REQUIRE(changed["work"]["diagnosticAssemblies"].as<unsigned>() <= 1);
    // The optimized resident now retains independently certified external
    // projections and skips the entire complete-Project assembly. No
    // assembly counters are emitted when that stage does not run.
    if (changed["work"].contains("completeProjectProjected")) {
        REQUIRE(changed["work"]["completeProjectProjected"] <= 1);
        REQUIRE(changed["work"]["completeProjectReused"] > 0);
    } else {
        REQUIRE(changed["work"]["retainedStageProjections"] == 1);
        REQUIRE(changed["work"]["endToEnd"]["completeProjectPreparations"] == 0);
    }
    REQUIRE(changed["work"]["fontInputReuses"] == 1);
    REQUIRE(changed["work"]["fontCoverageRuns"] == 0);
    REQUIRE(changed["work"]["fontCoverageReusedLocales"] > 0);
    REQUIRE(changed["diagnostics"] == cold["diagnostics"]);
    REQUIRE(changed["cliDiagnostics"] == cold["cliDiagnostics"]);
    // An unrelated label edit must not admit a fresh Project or recursively
    // multiply source scans through nested full Project preparation.
    REQUIRE(changed["work"]["sourceCaptures"].as<std::uint64_t>() <= 5);
    REQUIRE(changed["fontCoverageInputs"] == cold["fontCoverageInputs"]);
    REQUIRE(changed["materialCompilerPrograms"] == cold["materialCompilerPrograms"]);
    REQUIRE(changed["materialEffectiveInputs"] == cold["materialEffectiveInputs"]);
    const auto proof = [&]() {
        return disk_validate(
            project.root, "validation-source-generation-proof",
            jsoncons::json::object({{"expectedSourceGeneration", changed.at("sourceGeneration")}}));
    };
    const auto current = proof();
    REQUIRE(current["ok"] == true);
    REQUIRE(current["sessionAdmissions"] == cold["work"]["sessionAdmissions"]);

    // Rich Feature Lab integration witness: warm admission reuse across font
    // and material stages, plus non-presentation Room edit localization rebuild.
    // Individual intervening-change rejection cases run on the minimal fixture
    // below so each mutation gets a fresh baseline without replaying nine full
    // Feature Lab cold copies.
    auto contents = read(room);
    const auto display_name = contents.find("displayName: Feature Lab");
    REQUIRE(display_name != std::string::npos);
    contents.replace(display_name, std::string("displayName: Feature Lab").size(),
                     "displayName: Changed Feature Lab");
    write(room, contents);
    const auto semantic =
        disk_validate(project.root, "project-validate",
                      jsoncons::json::object({{"includeFontCoverageInputs", true}}));
    REQUIRE(semantic["valid"] == true);
    REQUIRE(semantic["work"]["localizationRebuilds"] == 1);
    REQUIRE(proof()["ok"] == false);
    REQUIRE(disk_validate(project.root, "release")["ok"] == true);
}

TEST_CASE("validation final proof rejects intervening disk changes on a minimal fixture",
          "[native-disk-validation]")
{
    Copy project(kMinimalProject);
    const auto room = project.root / "records/rooms/start.yaml";
    const auto original = read(room);
    const auto cold = disk_validate(project.root, "project-validate");
    REQUIRE(cold["valid"] == true);
    auto edited = original;
    const auto label = edited.find("label: ");
    REQUIRE(label != std::string::npos);
    const auto line_end = edited.find('\n', label);
    edited.replace(label, line_end - label, "label: Edited Start");
    write(room, edited);
    const auto changed = disk_validate(project.root, "project-validate");
    REQUIRE(changed["valid"] == true);
    REQUIRE(changed["warm"] == true);
    REQUIRE(changed["work"]["sessionAdmissions"] == cold["work"]["sessionAdmissions"]);
    const auto proof = [&]() {
        return disk_validate(
            project.root, "validation-source-generation-proof",
            jsoncons::json::object({{"expectedSourceGeneration", changed.at("sourceGeneration")}}));
    };
    const auto current = proof();
    REQUIRE(current["ok"] == true);
    REQUIRE(current["sessionAdmissions"] == cold["work"]["sessionAdmissions"]);

    SECTION("same size Asset edit with restored timestamp")
    {
        const auto asset = project.root / "assets/data/probe.txt";
        auto bytes = read(asset);
        REQUIRE(!bytes.empty());
        const auto time = std::filesystem::last_write_time(asset);
        bytes.back() ^= 1;
        write(asset, bytes);
        std::filesystem::last_write_time(asset, time);
    }
    SECTION("changed valid record") { write(room, original); }
    SECTION("invalid record") { write(room, "not: [valid\n"); }
    SECTION("removed record") { REQUIRE(std::filesystem::remove(room)); }
    SECTION("added record")
    {
        write(project.root / "records/rooms/added.yaml", "id: added\nlabel: Added\n");
    }
    SECTION("pending transaction")
    {
        std::filesystem::create_directories(project.root / ".noveltea/transactions/pending");
    }
    SECTION("external Asset directory symlink with identical bytes")
    {
        std::filesystem::remove_all(project.root / "assets/data");
        std::filesystem::create_directory_symlink(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                                                      kMinimalProject / "assets/data",
                                                  project.root / "assets/data");
    }
    SECTION("external symlink")
    {
        REQUIRE(std::filesystem::remove(room));
        std::filesystem::create_symlink(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                                            kMinimalProject / "records/rooms/start.yaml",
                                        room);
    }
    REQUIRE(proof()["ok"] == false);
    REQUIRE(disk_validate(project.root, "release")["ok"] == true);
}

TEST_CASE("downstream validation aggregates independent failures and retains exact mask proofs",
          "[native-disk-validation][validation]")
{
    Copy project("tests/projects/spatial-reference-a");
    const auto validate = [&] {
        return disk_validate(project.root, "project-validate",
                             jsoncons::json::object({{"includeFontCoverageInputs", true},
                                                     {"compactValidationResponse", true}}));
    };
    const auto has = [](const Json& result, std::string_view code) {
        for (const auto& finding : (result.at("downstreamDiagnostics")).array_range())
            if (finding.at("code") == code)
                return true;
        return false;
    };
    const auto stage = project.root / "records/stages/layered.yaml";
    const auto stage_text = read(stage);
    write(stage, stage_text + R"(    - id: drop
      dropSurface:
        kind: canvas-region
        bounds: {x: 0, "y": 0, width: 100, height: 100}
        mask: white
)");
    const auto image = project.root / "assets/images/white.png";
    const auto image_bytes = read(image);
    const auto manifest = project.root / "project.yaml";
    const auto manifest_text = read(manifest);
    auto missing_notice = manifest_text;
    const auto notices = missing_notice.find("distributionNotices: []");
    if (notices != std::string::npos) {
        missing_notice.replace(notices, std::string("distributionNotices: []").size(),
                               "distributionNotices:\n    - path: notes/missing.md");
    } else {
        const auto settings = missing_notice.find("\nsettings:\n");
        REQUIRE(settings != std::string::npos);
        missing_notice.insert(settings + std::string("\nsettings:\n").size(),
                              "  distributionNotices:\n    - path: notes/missing.md\n");
    }
    const auto clean = validate();
    INFO(noveltea::core::json_access::dump(clean));
    REQUIRE(clean.at("semanticValid") == true);
    REQUIRE(clean.at("compiledEligible") == true);
    REQUIRE(clean.at("downstreamDiagnostics").empty());
    const auto room = project.root / "records/rooms/hall.yaml";
    auto room_text = read(room);
    const auto label = room_text.find("label: Room hall");
    REQUIRE(label != std::string::npos);
    room_text.replace(label, std::string("label: Room hall").size(), "label: Relabeled hall");
    write(room, room_text);
    const auto relabeled = validate();
    REQUIRE(relabeled.at("downstreamDiagnostics").empty());
    CHECK(relabeled["work"]["spatialCompilerReuses"] == 1);
    CHECK(relabeled["work"]["dropMaskInspections"] == 0);
    CHECK(relabeled["work"]["fontCoverageRuns"] == 0);
    CHECK(relabeled["work"]["shaderCompileRuns"] == 0);
    CHECK(relabeled["work"]["portableSourceReuses"] == 1);
    CHECK(relabeled["work"]["noticeValidationRuns"] == 0);

    const auto clean_stage = read(stage);
    write(stage, clean_stage + R"(    - id: bad-text
      text:
        content: {text: "[f=sys]Sample[/f]", markup: active-text}
        bounds: {x: 0, "y": 0, width: 400, height: 100}
)");
    const auto invalid_markup = validate();
    REQUIRE(invalid_markup.at("semanticValid") == true);
    CHECK(has(invalid_markup, "rich_text.invalid_tag"));
    CHECK(invalid_markup["work"]["spatialCompilerReuses"] == 0);
    CHECK(validate()["work"]["spatialCompilerReuses"] == 1);
    REQUIRE(
        noveltea::core::json_access::value_or(disk_validate(project.root, "release"), "ok", false));
    CHECK(validate().at("downstreamDiagnostics") == invalid_markup.at("downstreamDiagnostics"));
    write(manifest, missing_notice);
    const auto mixed_markup = validate();
    CHECK(has(mixed_markup, "rich_text.invalid_tag"));
    CHECK(has(mixed_markup, "source.portable"));
    write(stage, clean_stage);

    write(image, "corrupt but present");
    const auto mixed = validate();
    INFO(noveltea::core::json_access::dump(mixed));
    REQUIRE(mixed.at("semanticValid") == true);
    REQUIRE(mixed.at("compiledEligible") == true);
    CHECK(has(mixed, "source.portable"));
    CHECK(has(mixed, "authoring.distribution-notice.invalid"));
    CHECK(has(mixed, "spatial.drop_mask_invalid"));
    const auto repeated = validate();
    CHECK(repeated.at("downstreamDiagnostics") == mixed.at("downstreamDiagnostics"));
    CHECK(repeated["work"]["dropMaskInspections"] == 0);

    const auto entrypoint = missing_notice.find("\nentrypoint:");
    REQUIRE(entrypoint != std::string::npos);
    write(manifest, missing_notice.substr(0, entrypoint));
    const auto without_entrypoint = validate();
    INFO(noveltea::core::json_access::dump(without_entrypoint));
    REQUIRE(without_entrypoint.at("semanticValid") == true);
    REQUIRE(without_entrypoint.at("compiledEligible") == false);
    CHECK(has(without_entrypoint, "COMPILER_ENTRYPOINT_REQUIRED"));
    CHECK(has(without_entrypoint, "source.portable"));
    CHECK(has(without_entrypoint, "spatial.drop_mask_invalid"));
    CHECK_FALSE(without_entrypoint.contains("spatialDiagnostics"));

    std::filesystem::remove(image);
    const auto missing_image = validate();
    REQUIRE(missing_image.at("semanticValid") == false);
    CHECK_FALSE(missing_image.contains("downstreamDiagnostics"));

    write(image, image_bytes);
    write(manifest, manifest_text);
    const auto repaired = validate();
    INFO(noveltea::core::json_access::dump(repaired));
    REQUIRE(repaired.at("semanticValid") == true);
    CHECK(repaired.at("downstreamDiagnostics").empty());
    CHECK(repaired["work"]["dropMaskInspections"] == 1);
    REQUIRE(
        noveltea::core::json_access::value_or(disk_validate(project.root, "release"), "ok", false));
    const auto cold = validate();
    CHECK(cold.at("downstreamDiagnostics") == repaired.at("downstreamDiagnostics"));
}

TEST_CASE("warm font coverage matches cold recomputation after a translation edit",
          "[native-disk-validation]")
{
    Copy project;
    const auto validate = [&]() {
        return disk_validate(project.root, "project-validate",
                             jsoncons::json::object({{"includeFontCoverageInputs", true}}));
    };
    const auto initial = validate();
    REQUIRE(noveltea::core::json_access::value_or(initial, "valid", false));
    const auto unchanged = validate();
    REQUIRE(noveltea::core::json_access::value_or(unchanged, "valid", false));
    REQUIRE(unchanged.at("fontCoverageInputs") == initial.at("fontCoverageInputs"));
    REQUIRE(unchanged["work"]["fontInputReuses"] == 1);
    REQUIRE(unchanged["work"]["fontCoverageRuns"] == 0);
    REQUIRE(unchanged["fontCoverageResult"]["diagnostics"] ==
            initial["fontCoverageResult"]["diagnostics"]);

    const auto locale = project.root / "i18n/locales/fr.yaml";
    auto text = read(locale);
    const auto before = text.find("Bonjour, {name} !");
    REQUIRE(before != std::string::npos);
    text.replace(before, std::string("Bonjour, {name} !").size(), "Salut, {name} !");
    write(locale, text);

    const auto changed = validate();
    REQUIRE(noveltea::core::json_access::value_or(changed, "valid", false));
    REQUIRE(changed["work"]["localizationRebuilds"] == 1);
    REQUIRE(changed["work"]["fontInputReuses"] == 0);
    // fr-CA inherits fr translations, so both locales consume this change.
    REQUIRE(changed["work"]["fontCoverageRuns"] == 2);
    REQUIRE(changed["work"]["fontCoverageReusedLocales"] > 0);
    REQUIRE(changed.at("fontCoverageInputs") != initial.at("fontCoverageInputs"));
    REQUIRE(noveltea::core::json_access::dump(changed.at("fontCoverageInputs"))
                .find("Salut, {name} !") != std::string::npos);

    REQUIRE(
        noveltea::core::json_access::value_or(disk_validate(project.root, "release"), "ok", false));
    const auto cold = validate();
    REQUIRE(noveltea::core::json_access::value_or(cold, "valid", false));
    REQUIRE(cold.at("warm") == false);
    for (const auto* field :
         {"fontCoverageInputs", "materialCompilerPrograms", "materialEffectiveInputs",
          "diagnostics", "cliDiagnostics", "sourceGeneration"})
        REQUIRE(changed.at(field) == cold.at(field));
    REQUIRE(changed.at("fontCoverageResult").at("diagnostics") ==
            cold.at("fontCoverageResult").at("diagnostics"));

    // Validation without font inputs still advances the same resident
    // localization generation; a later request must not borrow the old
    // projection just because the second request itself is unchanged.
    const auto changed_back = text.find("Salut, {name} !");
    REQUIRE(changed_back != std::string::npos);
    text.replace(changed_back, std::string("Salut, {name} !").size(), "Bonjour, {name} !");
    write(locale, text);
    const auto without_font_inputs = disk_validate(project.root, "project-validate");
    REQUIRE(without_font_inputs["valid"] == true);
    REQUIRE(without_font_inputs["work"]["localizationRebuilds"] == 1);
    const auto after_skipped_coverage = validate();
    REQUIRE(after_skipped_coverage["fontCoverageInputs"] == initial["fontCoverageInputs"]);
    REQUIRE(after_skipped_coverage["work"]["fontInputReuses"] == 0);
}

TEST_CASE("same-size binary Asset edits cannot reuse exact generation evidence",
          "[native-disk-validation]")
{
    Copy project(kMinimalProject);
    const auto first = disk_validate(project.root, "project-validate");
    REQUIRE(first["ok"] == true);
    REQUIRE(first["valid"] == true);
    const auto generation = first.at("sourceGeneration");

    const auto asset = project.root / "assets/data/probe.txt";
    const auto modified = std::filesystem::last_write_time(asset);
    auto contents = read(asset);
    REQUIRE(!contents.empty());
    contents.back() ^= 1;
    write(asset, contents);
    std::filesystem::last_write_time(asset, modified);

    const auto changed = disk_validate(project.root, "project-validate");
    REQUIRE(changed["ok"] == true);
    REQUIRE(changed["valid"] == true);
    REQUIRE(changed["sourceGeneration"] != generation);
    REQUIRE(disk_validate(
                project.root, "validation-source-generation-proof",
                jsoncons::json::object({{"expectedSourceGeneration", generation}}))["ok"] == false);
}

TEST_CASE("portable validation checks source paths without exporting unused revision maps",
          "[native-disk-validation]")
{
    Copy project(kMinimalProject);
    std::string error;
    auto session = noveltea::authoring::ProjectSession::open(project.root, error);
    REQUIRE(session != nullptr);
    REQUIRE(session->validate_project().valid);
    const auto prepared =
        session->prepare_complete_working(session->snapshot().working_revision, {}, true);
    REQUIRE(prepared.accepted);
    const auto admitted =
        noveltea::core::json_access::parse(prepared.complete_project_json).value();
    const auto check = [&] {
        return native_project_bundle(jsoncons::json::object({{"action", "validation-source-check"},
                                                             {"admittedProject", admitted}}),
                                     session.get(), project.root);
    };
    const auto valid = check();
    REQUIRE(noveltea::core::json_access::value_or(valid, "ok", false));
    REQUIRE_FALSE(valid.contains("sourceRevisions"));
    // Portable validation now returns its proven source-path membership
    // (without a revision map) so the resident can independently cache
    // exact per-source proof and recheck changed paths.
    REQUIRE(valid.contains("sourcePaths"));
    REQUIRE(valid.at("sourcePaths").is_array());
    REQUIRE_FALSE(valid.at("sourcePaths").empty());
    REQUIRE_FALSE(valid.contains("project"));
    const auto pinned =
        native_project_bundle(jsoncons::json::object({{"action", "test-source-preparation"},
                                                      {"admittedProject", admitted}}),
                              session.get(), project.root);
    REQUIRE(noveltea::core::json_access::value_or(pinned, "ok", false));
    REQUIRE(pinned.contains("sourceRevisions"));
    REQUIRE(pinned.at("sourceRevisions").contains("project.yaml"));

    const auto referenced_path = (valid.at("sourcePaths")).at(0).as<std::string>();
    REQUIRE(std::filesystem::remove(project.root / referenced_path));
    REQUIRE_FALSE(noveltea::core::json_access::value_or(check(), "ok", false));
}

TEST_CASE("localization projections reuse unchanged records and refresh changed Message inputs",
          "[native-disk-validation]")
{
    Copy project;
    std::string error;
    auto session = noveltea::authoring::ProjectSession::open(project.root, error);
    REQUIRE(session != nullptr);
    REQUIRE(session->validate_project().valid);
    const Json request = Json::object({{"locale", "fr"}});
    // Font-coverage mode must use a distinct per-record cache key so it never
    // poisons subsequent full localization views on the same session.
    const auto font_only = native_project_localization_view(
        jsoncons::json::object({{"locale", "fr"}, {"forFontCoverage", true}}), *session, true);
    REQUIRE(noveltea::core::json_access::value_or(font_only, "ok", false));
    const auto initial = native_project_localization_view(request, *session, true);
    REQUIRE(noveltea::core::json_access::value_or(initial, "ok", false));
    REQUIRE(native_project_localization_view(request, *session, true) == initial);
    REQUIRE(session->localization_record_cache_hits() >= 200);
    REQUIRE(session->localization_source_path_cache_hits() >= 200);

    const auto room = project.root / "records/rooms/feature-lab-home.yaml";
    auto contents = read(room);
    const auto original_label = contents.find("label: Feature Lab Home");
    REQUIRE(original_label != std::string::npos);
    contents.replace(original_label, std::string("label: Feature Lab Home").size(),
                     "label: Localization Cache Probe");
    write(room, contents);
    REQUIRE(session->validate_project().valid);
    const auto hits = session->localization_record_cache_hits();
    const auto unchanged = native_project_localization_view(request, *session, true);
    REQUIRE(unchanged == initial);
    REQUIRE(session->localization_record_cache_hits() >= hits + 200);

    const auto previous_key = contents.find("localized: feature_lab.empty");
    REQUIRE(previous_key != std::string::npos);
    contents.replace(previous_key, std::string("localized: feature_lab.empty").size(),
                     "localized: lab.sample");
    write(room, contents);
    REQUIRE(session->validate_project().valid);
    const auto changed = native_project_localization_view(request, *session, true);
    REQUIRE(noveltea::core::json_access::value_or(changed, "ok", false));
    REQUIRE(changed != initial);

    // A fresh Project must produce the identical projection, not a stale
    // cached usage/fingerprint from before the record's localization edit.
    auto fresh = noveltea::authoring::ProjectSession::open(project.root, error);
    REQUIRE(fresh != nullptr);
    REQUIRE(fresh->validate_project().valid);
    REQUIRE(native_project_localization_view(request, *fresh, true) == changed);

    const auto& lua = session->localization_inline_analysis(
        "inline/rooms/cache-probe/data/source.lua", "Text.msg('lab.read')");
    const auto lua_revision = lua.source_revision;
    REQUIRE(&lua == &session->localization_inline_analysis(
                        "inline/rooms/cache-probe/data/source.lua", "Text.msg('lab.read')"));
    REQUIRE(session
                ->localization_inline_analysis("inline/rooms/cache-probe/data/source.lua",
                                               "Text.msg('lab.sample')")
                .source_revision != lua_revision);
}

TEST_CASE("complete Project assembly reuses unchanged contributors across an external Room edit",
          "[native-disk-validation]")
{
    Copy project;
    std::string error;
    auto session = noveltea::authoring::ProjectSession::open(project.root, error);
    REQUIRE(session != nullptr);
    REQUIRE(session->validate_project().valid);
    const auto prepare = [&](noveltea::authoring::ProjectSession& owner) {
        return owner.prepare_complete_working(owner.snapshot().working_revision, {}, true);
    };
    const auto cold = prepare(*session);
    REQUIRE(cold.accepted);
    REQUIRE(session->complete_project_assembly_work().second >= 200);
    REQUIRE(session->complete_project_assembly_work().first == 0);
    REQUIRE(session->complete_project_snapshot_reads() >= 200);
    const auto unchanged = prepare(*session);
    REQUIRE(unchanged.accepted);
    REQUIRE(unchanged.complete_project_json == cold.complete_project_json);
    REQUIRE(session->complete_project_assembly_work().second == 0);
    REQUIRE(session->complete_project_assembly_work().first >= 200);
    REQUIRE(session->complete_project_snapshot_reads() == 0);

    // The disk CLI has an explicit outer final source observation after all
    // downstream preparation. Deferring only the redundant *intermediate*
    // observation must not initiate another full source capture.
    const auto captures_before = session->source_capture_count();
    const auto deferred =
        session->prepare_complete_working(session->working_revision(), {}, true, true);
    REQUIRE(deferred.accepted);
    REQUIRE(deferred.complete_project_json == unchanged.complete_project_json);
    REQUIRE(session->source_capture_count() == captures_before);

    const auto path = project.root / "records/rooms/feature-lab-home.yaml";
    auto contents = read(path);
    const auto before = contents.find("label: Feature Lab Home");
    REQUIRE(before != std::string::npos);
    contents.replace(before, std::string("label: Feature Lab Home").size(),
                     "label: Complete Project Cache Edit");
    write(path, contents);
    // An edit following deferred preparation remains detectable by the
    // caller's mandatory final authoritative observation.
    REQUIRE_FALSE(session->observe_sources().unchanged);
    REQUIRE(session->validate_project().valid);
    const auto changed = prepare(*session);
    REQUIRE(changed.accepted);
    REQUIRE(session->complete_project_assembly_work().second == 1);
    REQUIRE(session->complete_project_assembly_work().first >= 200);
    REQUIRE(session->complete_project_snapshot_reads() == 1);
    const auto parsed = noveltea::core::json_access::parse(changed.complete_project_json).value();
    REQUIRE(parsed["rooms"]["feature-lab-home"]["label"] == "Complete Project Cache Edit");
    REQUIRE(changed.complete_project_json != cold.complete_project_json);
    auto fresh = noveltea::authoring::ProjectSession::open(project.root, error);
    REQUIRE(fresh != nullptr);
    REQUIRE(fresh->validate_project().valid);
    const auto rebuilt = prepare(*fresh);
    REQUIRE(rebuilt.accepted);
    REQUIRE(noveltea::core::json_access::parse(rebuilt.complete_project_json).value() == parsed);
}

TEST_CASE("saved validation stage ledger reader scans header/stages and rejects corruption",
          "[native-disk-validation]")
{
    Copy project(kMinimalProject);
    const auto initial =
        disk_validate(project.root, "project-validate",
                      jsoncons::json::object({{"includeFontCoverageInputs", true},
                                              {"compactValidationResponse", true}}));
    REQUIRE(noveltea::core::json_access::value_or(initial, "ok", false));
    REQUIRE(noveltea::core::json_access::value_or(initial, "valid", false));
    REQUIRE(
        noveltea::core::json_access::value_or(disk_validate(project.root, "release"), "ok", false));

    const auto cache_path = project.root / ".noveltea/cache/authoring/native-clean-current.json";
    REQUIRE(std::filesystem::is_regular_file(cache_path));
    const auto original = read(cache_path);

    const auto loaded = noveltea::authoring::read_saved_validation_stage_ledger(project.root);
    REQUIRE(loaded.has_value());
    const auto parsed_stages = noveltea::core::json_access::parse(*loaded).value();
    REQUIRE(parsed_stages.is_object());
    REQUIRE(parsed_stages.contains("fonts"));
    REQUIRE(parsed_stages.contains("shaders"));
    REQUIRE(parsed_stages.at("projection").contains("fontCoverageKeys"));
    REQUIRE_FALSE(parsed_stages.at("projection").contains("fontCoverageInputs"));

    // Pretty-printed but semantically intact JSON still validates via fallback.
    auto parsed_full = noveltea::core::json_access::parse(original).value();
    write(cache_path, noveltea::core::json_access::dump_pretty(parsed_full, 2) + "\n");
    const auto pretty_loaded =
        noveltea::authoring::read_saved_validation_stage_ledger(project.root);
    REQUIRE(pretty_loaded.has_value());
    REQUIRE(noveltea::core::json_access::parse(*pretty_loaded).value() == parsed_stages);

    // Corrupted stageRevision is rejected.
    auto bad_stage_rev = parsed_full;
    bad_stage_rev["stageRevision"] = "xxh3-128:00000000000000000000000000000000";
    write(cache_path, noveltea::core::json_access::dump(bad_stage_rev) + "\n");
    REQUIRE_FALSE(
        noveltea::authoring::read_saved_validation_stage_ledger(project.root).has_value());

    // Wrong projectRoot is rejected.
    auto wrong_root = parsed_full;
    wrong_root["projectRoot"] = project.root.parent_path().generic_string();
    write(cache_path, noveltea::core::json_access::dump(wrong_root) + "\n");
    REQUIRE_FALSE(
        noveltea::authoring::read_saved_validation_stage_ledger(project.root).has_value());

    // Extra top-level key is rejected.
    auto extra_key = parsed_full;
    extra_key["unexpected"] = true;
    write(cache_path, noveltea::core::json_access::dump(extra_key) + "\n");
    REQUIRE_FALSE(
        noveltea::authoring::read_saved_validation_stage_ledger(project.root).has_value());

    // Corrupted JSON syntax inside skipped resident section is rejected.
    auto bad_resident = original;
    const auto pos = bad_resident.find("\"resident\":");
    REQUIRE(pos != std::string::npos);
    bad_resident.insert(pos + std::string("\"resident\":").size(), "{invalid");
    write(cache_path, bad_resident);
    REQUIRE_FALSE(
        noveltea::authoring::read_saved_validation_stage_ledger(project.root).has_value());

    // Truncated file is rejected.
    write(cache_path, original.substr(0, original.size() / 2));
    REQUIRE_FALSE(
        noveltea::authoring::read_saved_validation_stage_ledger(project.root).has_value());

    // Restoring original ledger works again.
    write(cache_path, original);
    REQUIRE(noveltea::authoring::read_saved_validation_stage_ledger(project.root).has_value());
}

TEST_CASE("working validation hydrates cold Stage 1 read-only and reuses equivalent Save",
          "[native-disk-validation]")
{
    Copy project(kMinimalProject);
    const auto initial =
        disk_validate(project.root, "project-validate",
                      jsoncons::json::object({{"includeFontCoverageInputs", true},
                                              {"compactValidationResponse", true}}));
    REQUIRE(noveltea::core::json_access::value_or(initial, "ok", false));
    REQUIRE(noveltea::core::json_access::value_or(initial, "valid", false));
    REQUIRE(
        noveltea::core::json_access::value_or(disk_validate(project.root, "release"), "ok", false));

    const auto cache_path = project.root / ".noveltea/cache/authoring/native-clean-current.json";
    REQUIRE(std::filesystem::is_regular_file(cache_path));
    const auto cache_before = read(cache_path);

    // Cold editor session hydrates Stage 1 read-only from the saved ledger
    // without acquiring the clean-cache writer lease or rewriting the cache.
    std::string error;
    auto editor = noveltea::authoring::ProjectSession::open_editor(project.root, error);
    REQUIRE(editor != nullptr);
    REQUIRE_FALSE(editor->owns_clean_cache_lease());
    const auto cold = editor->validate_working_project();
    REQUIRE(cold.valid);
    REQUIRE_FALSE(cold.dirty);
    REQUIRE(editor->validation_work().rechecked_records == 0);
    REQUIRE(editor->validation_work().rechecked_contributions == 0);
    REQUIRE(editor->validation_work().global_stage_executions == 0);
    REQUIRE_FALSE(editor->owns_clean_cache_lease());
    REQUIRE(read(cache_path) == cache_before);

    // Edit an existing Room, validate while dirty, then save equivalently:
    // Save must preserve the watcher epoch and reuse contributions + global stage.
    const auto opened = editor->inspect_record("rooms/start");
    REQUIRE(opened.accepted);
    const auto patched = editor->patch(editor->working_revision(),
                                       {{noveltea::authoring::RoomPatch::Operation::Replace,
                                         "/rooms/start/label", "\"Saved Equiv Room\""}});
    REQUIRE(patched.accepted);
    const auto dirty = editor->validate_working_project();
    REQUIRE(dirty.valid);
    REQUIRE(dirty.dirty);
    const auto epoch_before_save = editor->source_watch_epoch();
    const auto saved = editor->save_owners(editor->working_revision(), {"rooms/start"}, false,
                                           noveltea::authoring::TransactionDecision::KeepComments);
    REQUIRE(saved.accepted);
    const auto after_save = editor->validate_working_project();
    REQUIRE(after_save.valid);
    REQUIRE_FALSE(after_save.dirty);
    REQUIRE(editor->source_watch_epoch() == epoch_before_save);
    REQUIRE(editor->validation_work().rechecked_records == 0);
    REQUIRE(editor->validation_work().rechecked_contributions == 0);
    REQUIRE(editor->validation_work().global_stage_executions == 0);
    REQUIRE(editor->validation_work().global_stage_reuses == 1);

    // External disk edit while dirty must still report source.conflict.
    const auto dirty_again = editor->patch(editor->working_revision(),
                                           {{noveltea::authoring::RoomPatch::Operation::Replace,
                                             "/rooms/start/label", "\"Local Dirty Room\""}});
    REQUIRE(dirty_again.accepted);
    const auto room_path = project.root / "records/rooms/start.yaml";
    auto room_yaml = read(room_path);
    const auto label_pos = room_yaml.find("Saved Equiv Room");
    REQUIRE(label_pos != std::string::npos);
    room_yaml.replace(label_pos, std::string("Saved Equiv Room").size(), "External Disk Room");
    write(room_path, room_yaml);
    const auto conflict = editor->validate_working_project();
    REQUIRE_FALSE(conflict.valid);
    bool saw_conflict = false;
    for (const auto& diagnostic : conflict.diagnostics)
        saw_conflict |= diagnostic.code == "source.conflict";
    REQUIRE(saw_conflict);

    // Cold working hydration must not mask external project.yaml drift even
    // when an updated clean-cache ledger already matches the new disk bytes.
    auto stale_editor = noveltea::authoring::ProjectSession::open_editor(project.root, error);
    REQUIRE(stale_editor != nullptr);
    stale_editor->enable_editor_source_observation();
    const auto manifest_path = project.root / "project.yaml";
    auto manifest_yaml = read(manifest_path);
    const auto name_pos = manifest_yaml.find("name:");
    REQUIRE(name_pos != std::string::npos);
    const auto line_end = manifest_yaml.find('\n', name_pos);
    REQUIRE(line_end != std::string::npos);
    manifest_yaml.replace(name_pos, line_end - name_pos, "name: Drifted External Manifest");
    write(manifest_path, manifest_yaml);
    const auto republished =
        disk_validate(project.root, "project-validate",
                      jsoncons::json::object({{"includeFontCoverageInputs", true},
                                              {"compactValidationResponse", true}}));
    REQUIRE(noveltea::core::json_access::value_or(republished, "ok", false));
    REQUIRE(noveltea::core::json_access::value_or(republished, "valid", false));
    REQUIRE(
        noveltea::core::json_access::value_or(disk_validate(project.root, "release"), "ok", false));
    const auto drifted = stale_editor->validate_working_project();
    REQUIRE_FALSE(drifted.valid);
    bool saw_manifest_conflict = false;
    for (const auto& diagnostic : drifted.diagnostics)
        saw_manifest_conflict |= diagnostic.code == "source.conflict";
    REQUIRE(saw_manifest_conflict);
}
