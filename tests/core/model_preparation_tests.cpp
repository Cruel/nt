#include "model_preparation.hpp"
#include "model_mouth_mask.hpp"
#include "model_stage_import.hpp"
#if NOVELTEA_TEST_OZZ
#include "model_ozz_conversion.hpp"
#endif
#include <noveltea/core/prepared_model_codec.hpp>
#include <noveltea/core/prepared_model_paths.hpp>
#include <noveltea/core/model_playback_catalog.hpp>
#include <noveltea/core/model_ozz_evaluator.hpp>
#include <noveltea/core/spatial_stage.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace {
namespace fs = std::filesystem;
using namespace noveltea::authoring;
using namespace noveltea::core;
using Json = jsoncons::json;

struct Fixture {
    fs::path root = fs::temp_directory_path() /
                    ("noveltea-model-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Fixture() { fs::create_directories(root); }
    ~Fixture()
    {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void write(const std::string& path, const std::string& bytes)
    {
        std::ofstream stream(root / path, std::ios::binary);
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        REQUIRE(stream.good());
    }
    auto prepare(const Json& document)
    {
        write("fixture.gltf", noveltea::core::json_access::dump(document));
        return prepare_model_source(root / "fixture.gltf", root);
    }
};

Json basic()
{
    return noveltea::core::json_access::parse(R"({"asset":{"version":"2.0"},
      "scenes":[{"name":"One","nodes":[0]},{"name":"Two","nodes":[1]}],
      "nodes":[{"name":"Root"},{"name":"Other"}]})")
        .value();
}

void append_u32(std::string& bytes, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        bytes.push_back(static_cast<char>((value >> (i * 8)) & 0xff));
}

std::string float_bytes(std::initializer_list<float> values)
{
    std::string bytes;
    for (const auto value : values)
        append_u32(bytes, std::bit_cast<std::uint32_t>(value));
    return bytes;
}
} // namespace

TEST_CASE("Host model preparation accepts multiple scenes without default", "[model]")
{
    Fixture fixture;
    auto source = basic();
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    REQUIRE(prepared.value().model.scenes.size() == 2);
    CHECK_FALSE(prepared.value().model.default_scene.has_value());
    ModelOccurrenceSelectors selectors;
    selectors.scene_ordinal = ModelSceneOrdinal{1, prepared.value().binding_source.source_revision};
    const auto selected = resolve_model_occurrence(prepared.value(), {}, selectors);
    REQUIRE(selected);
    CHECK(selected.value().scene == 1);
    selectors.scene_ordinal->source_revision = "stale";
    CHECK(resolve_model_occurrence(prepared.value(), {}, selectors).error().code ==
          "model.scene_stale");
    source["scene"] = 2;
    CHECK_FALSE(fixture.prepare(source));
    source.erase("scene");
    source["scenes"] = Json::array();
    CHECK_FALSE(fixture.prepare(source));
}

TEST_CASE("Host prepares skinned sparse morph geometry and exact scalar animation", "[model]")
{
    Fixture fixture;
    auto source = noveltea::core::json_access::parse(R"({
      "asset":{"version":"2.0"},"scene":0,
      "scenes":[{"nodes":[0]}],
      "nodes":[{"name":"Face","mesh":0,"skin":0,"children":[1],"weights":[0.25]},
               {"name":"Joint"}],
      "skins":[{"name":"Rig","joints":[1]}],
      "meshes":[{"extras":{"targetNames":["blink"]},"weights":[0.5],
        "primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2,
         "JOINTS_1":6,"WEIGHTS_1":7},"targets":[{"POSITION":3}]}]}],
      "buffers":[{"uri":"fixture.bin","byteLength":208}],
      "bufferViews":[
        {"buffer":0,"byteOffset":0,"byteLength":36},
        {"buffer":0,"byteOffset":36,"byteLength":12},
        {"buffer":0,"byteOffset":48,"byteLength":48},
        {"buffer":0,"byteOffset":96,"byteLength":36},
        {"buffer":0,"byteOffset":132,"byteLength":8},
        {"buffer":0,"byteOffset":140,"byteLength":8},
        {"buffer":0,"byteOffset":148,"byteLength":12},
        {"buffer":0,"byteOffset":160,"byteLength":48}],
      "accessors":[
        {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
        {"bufferView":1,"componentType":5121,"count":3,"type":"VEC4"},
        {"bufferView":2,"componentType":5126,"count":3,"type":"VEC4"},
        {"bufferView":3,"componentType":5126,"count":3,"type":"VEC3"},
        {"bufferView":4,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]},
        {"bufferView":5,"componentType":5126,"count":2,"type":"SCALAR"},
        {"bufferView":6,"componentType":5121,"count":3,"type":"VEC4"},
        {"bufferView":7,"componentType":5126,"count":3,"type":"VEC4"}],
      "animations":[{"name":"Blink","samplers":[{"input":4,"output":5,"interpolation":"STEP"}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"weights"}}]}]})")
                      .value();
    auto bytes = float_bytes({0, 0, 0, 1, 0, 0, 0, 1, 0});
    bytes.append(12, '\0');
    bytes += float_bytes({0.99995f, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0});
    bytes += float_bytes({1e-7f, 0, 0, 2, 0, 0, 0, 0, 0});
    bytes += float_bytes({0, 1, 0, 1});
    bytes.append(12, '\0');
    const auto secondary_offset = bytes.size();
    bytes += float_bytes({0.00005f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    REQUIRE(bytes.size() == 208);
    fixture.write("fixture.bin", bytes);
    const auto result = fixture.prepare(source);
    REQUIRE(result);
    const auto& prepared = result.value();
    REQUIRE(prepared.model.skins.size() == 1);
    CHECK(prepared.model.skins[0].joints[0].node == 1);
    const auto& mesh = prepared.model.meshes[0];
    REQUIRE(mesh.morph_targets.size() == 1);
    CHECK(mesh.morph_targets[0].name == "blink");
    CHECK(mesh.morph_targets[0].default_weight == 0.5f);
    REQUIRE(mesh.primitives[0].morph_deltas[0].size() == 1);
    CHECK(mesh.primitives[0].morph_deltas[0][0].vertex == 1);
    CHECK(mesh.primitives[0].vertices[0].weights == std::array<float, 4>{1, 0, 0, 0});
    REQUIRE(prepared.model.nodes[0].joint_envelopes.size() == 1);
    CHECK(prepared.model.nodes[0].joint_envelopes[0].rest ==
          PreparedModelBounds{{0, 0, 0}, {1, 1, 0}});
    CHECK(prepared.model.nodes[0].morph_weights == std::vector<float>{0.25f});
    CHECK(std::ranges::any_of(prepared.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == "model.skin_weights_pruned";
    }));
    REQUIRE(prepared.clips.size() == 1);
    CHECK(prepared.clips[0].channels.empty());
    REQUIRE(prepared.clips[0].morph_tracks.size() == 1);
    CHECK(prepared.clips[0].morph_tracks[0].interpolation == ModelMorphInterpolation::Step);
    const auto clip =
        encode_morph_only_model_clip(prepared.model.nodes.size(), prepared.clips[0].morph_tracks);
    REQUIRE(clip);
    auto model = prepared.model;
    model.clips.push_back(*clip);
    REQUIRE(encode_prepared_model(model));
    bytes.replace(secondary_offset, 4, float_bytes({0.01f}));
    fixture.write("fixture.bin", bytes);
    const auto rejected = fixture.prepare(source);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().code == "model.skin_secondary_weights");
    bytes.replace(secondary_offset, 4, float_bytes({0.00005f}));
    // The secondary joint index is invalid even though its influence is
    // small enough to prune.
    bytes[secondary_offset - 12] = 1;
    fixture.write("fixture.bin", bytes);
    CHECK_FALSE(fixture.prepare(source));
}

TEST_CASE("Stage import preserves Model-owned animation and exact nested rest frames", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["scenes"][0]["nodes"] = jsoncons::json::array({0, 1, 2});
    source["scenes"][1]["nodes"] = Json::array({Json(4)});
    source["nodes"][0]["translation"] = jsoncons::json::array({10, 0, 0});
    source["nodes"].push_back(
        jsoncons::json::object({{"name", "Parent"},
                                {"translation", jsoncons::json::array({2, 3, 4})},
                                {"scale", jsoncons::json::array({2, 2, 2})},
                                {"children", Json::array({Json(3)})}}));
    source["nodes"].push_back(jsoncons::json::object(
        {{"name", "Nested"}, {"translation", jsoncons::json::array({1, 2, 3})}}));
    source["nodes"].push_back(jsoncons::json::object({{"name", "Second"}}));
    fixture.write("clip.bin", float_bytes({0, 1, 10, 0, 0, 12, 0, 0}));
    source["buffers"] =
        noveltea::core::json_access::parse(R"([{"uri":"clip.bin","byteLength":32}])").value();
    source["bufferViews"] = noveltea::core::json_access::parse(R"([{"buffer":0,"byteLength":8},
        {"buffer":0,"byteOffset":8,"byteLength":24}])")
                                .value();
    source["accessors"] =
        noveltea::core::json_access::parse(R"([{"bufferView":0,"componentType":5126,"count":2,
        "type":"SCALAR","min":[0],"max":[1]},
        {"bufferView":1,"componentType":5126,"count":2,"type":"VEC3"}])")
            .value();
    source["animations"] = noveltea::core::json_access::parse(
                               R"([{"name":"Coupled","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}},
                    {"sampler":0,"target":{"node":1,"path":"translation"}}]}])")
                               .value();
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    ModelStageImportRequest request;
    request.scene = "One";
    auto plan = plan_model_stage_import(prepared.value(), request);
    REQUIRE(plan);
    REQUIRE(plan.value().objects.size() == 2);
    REQUIRE(plan.value().lights.size() == 2);
    CHECK(plan.value().lights[0].ground_color == "#38322e");
    CHECK(plan.value().lights[1].rotation_deg == std::array<float, 3>{-35, -45, 0});
    const auto& coupled = plan.value().objects[0];
    CHECK(coupled.roots == std::vector<std::uint32_t>{0, 1});
    CHECK(coupled.mode == ModelRootTransformMode::ModelOwned);
    PreparedModelStaticOccurrence occurrence{0, coupled.roots, false, {}};
    std::vector<TransformOverride> poses(prepared.value().model.nodes.size());
    poses[0].position = noveltea::Vec3{12, 0, 0};
    const auto evaluated = evaluate_model_pose(
        prepared.value().model, prepared_model_geometry_bounds(prepared.value().model), occurrence,
        *local_matrix(coupled.transform), poses);
    REQUIRE(evaluated);
    REQUIRE(evaluated.value().nodes.size() == 2);
    CHECK(evaluated.value().nodes[0].world[12] == Catch::Approx(12));
    request.mode = ModelStageImportMode::Selected;
    request.selected_nodes = {3};
    request.seed_default_lights = false;
    plan = plan_model_stage_import(prepared.value(), request);
    REQUIRE(plan);
    REQUIRE(plan.value().objects.size() == 1);
    CHECK(plan.value().lights.empty());
    const auto& nested = plan.value().objects.front();
    CHECK(nested.mode == ModelRootTransformMode::StageOwned);
    CHECK(*local_matrix(nested.transform) ==
          multiply(prepared.value().model.nodes[2].local, prepared.value().model.nodes[3].local));
}

TEST_CASE("Stage import orthographic camera preserves glTF vertical projection", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["camera"] = 0;
    source["cameras"] =
        noveltea::core::json_access::parse(R"([{"type":"orthographic","orthographic":
        {"xmag":3,"ymag":2,"znear":0.1,"zfar":100}}])")
            .value();
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    ModelStageImportRequest request;
    request.scene = "One";
    request.aspect = 1.5f;
    const auto imported = plan_model_stage_import(prepared.value(), request);
    REQUIRE(imported);
    REQUIRE(imported.value().cameras.size() == 1);
    const auto& camera = imported.value().cameras.front();
    const auto projection = std::get<Orthographic3D>(camera.projection);
    CHECK(projection.vertical_size == 4);
    const auto matrices =
        camera_matrices(camera.projection, *local_matrix(camera.transform), {0, 0, 600, 400});
    REQUIRE(matrices);
    CHECK(matrices->projection[0] == Catch::Approx(1.0f / 3.0f));
    CHECK(matrices->projection[5] == Catch::Approx(1.0f / 2.0f));
}

TEST_CASE("Static Model occurrence admission locks only the promoted root", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["children"] = Json::array({2, 3});
    source["nodes"].push_back(jsoncons::json::object({{"name", "Door"}}));
    source["nodes"].push_back(jsoncons::json::object(
        {{"name", "Sheared"},
         {"matrix", jsoncons::json::array({1, 0, 0, 0, .5, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1})}}));
    fixture.write("clips.bin", float_bytes({0, 1, 0, 0, 0, 1, 0, 0}));
    source["buffers"] =
        noveltea::core::json_access::parse(R"([{"uri":"clips.bin","byteLength":32}])").value();
    source["bufferViews"] = noveltea::core::json_access::parse(R"([{"buffer":0,"byteLength":8},
        {"buffer":0,"byteOffset":8,"byteLength":24}])")
                                .value();
    source["accessors"] =
        noveltea::core::json_access::parse(R"([{"bufferView":0,"componentType":5126,"count":2,
        "type":"SCALAR","min":[0],"max":[1]},
        {"bufferView":1,"componentType":5126,"count":2,"type":"VEC3"}])")
            .value();
    source["animations"] = noveltea::core::json_access::parse(
                               R"([{"name":"MoveRoot","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]},
        {"name":"OpenDoor","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":2,"path":"translation"}}]}])")
                               .value();
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    ModelOccurrenceSelectors selectors;
    const auto admit = [&] { return resolve_model_occurrence(prepared.value(), {}, selectors); };
    CHECK(admit().error().code == "model.scene_selection");
    selectors.scene = "One";
    selectors.roots = std::vector<std::string>{"Root"};
    REQUIRE(admit());
    selectors.root_transform_mode = ModelRootTransformMode::StageOwned;
    CHECK(admit().error().code == "model.stage_owned_root_clip");
    selectors.excluded_clips = {"MoveRoot"};
    selectors.node_overrides = {"Door"};
    const auto admitted = admit();
    REQUIRE(admitted);
    CHECK(admitted.value().locked_root == 0);
    CHECK(admitted.value().excluded_clips == std::vector<std::uint32_t>{0});
    CHECK(admitted.value().node_overrides == std::vector<std::uint32_t>{2});
    selectors.node_overrides = {"Root"};
    CHECK(admit().error().code == "model.stage_owned_root_override");
    selectors.node_overrides = {"Sheared"};
    CHECK(admit().error().code == "model.node_override_matrix");
    selectors.roots = std::vector<std::string>{"Sheared"};
    selectors.node_overrides.clear();
    CHECK(admit().error().code == "model.stage_owned_root_matrix");
    selectors.roots = std::vector<std::string>{"Door", "Sheared"};
    CHECK(admit().error().code == "model.stage_owned_root_count");
    selectors.root_transform_mode = ModelRootTransformMode::ModelOwned;
    selectors.node_overrides = {"Root"};
    CHECK(admit().error().code == "model.node_override_outside_roots");
    selectors.roots = std::vector<std::string>{"Root", "Door"};
    CHECK(admit().error().code == "model.roots_overlap");
}

TEST_CASE("Host static Model overrides retain authored signed TRS axes", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["translation"] = jsoncons::json::array({1, 2, 3});
    source["nodes"][0]["scale"] = jsoncons::json::array({2, -3, 4});
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    ModelOccurrenceSelectors selectors;
    selectors.scene = "One";
    selectors.node_overrides = {"Root"};
    std::vector<AuthoredModelNodeOverride> overrides{
        {"Root", {.scale = noveltea::Vec3{1, 2, 3}}, false}};
    const auto lower = [&] {
        return lower_static_model_occurrence(prepared.value(), {}, selectors, overrides);
    };
    auto occurrence = lower();
    REQUIRE(occurrence);
    REQUIRE(occurrence.value().local_overrides.size() == 1);
    const auto pose = [&] {
        const auto& model = prepared.value().model;
        return evaluate_static_model_pose(model, prepared_model_geometry_bounds(model),
                                          occurrence.value(), identity_matrix);
    };
    REQUIRE(pose());
    CHECK(pose().value().nodes[0].world ==
          *local_matrix(Transform{.position = {1, 2, 3}, .scale = {1, 2, 3}}));
    overrides[0].additive = true;
    overrides[0].transform = {.position = noveltea::Vec3{5, 0, 0},
                              .scale = noveltea::Vec3{1, 2, 1}};
    occurrence = lower();
    REQUIRE(occurrence);
    REQUIRE(pose());
    CHECK(pose().value().nodes[0].world ==
          *local_matrix(Transform{.position = {6, 2, 3}, .scale = {2, -6, 4}}));
    overrides[0].transform.pivot = noveltea::Vec3{};
    CHECK(lower().error().code == "model.node_overrides_invalid");
    overrides[0].transform = {.scale = noveltea::Vec3{1, 0, 1}};
    CHECK(lower().error().code == "model.node_override_matrix");
}

#ifndef _WIN32
TEST_CASE("Model preparation accepts a source boundary reached through a symlink", "[model]")
{
    Fixture fixture;
    fixture.write("fixture.gltf", json_access::dump(basic()));
    Fixture links;
    const auto alias = links.root / "alias";
    fs::create_directory_symlink(fixture.root, alias);
    CHECK(prepare_model_source(alias / "fixture.gltf", alias));
}
#endif

TEST_CASE("Host model preparation hashes dependencies and normalizes triangle strips", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["mesh"] = 0;
    source["buffers"] =
        noveltea::core::json_access::parse(R"([{"uri":"data.bin","byteLength":48}])").value();
    source["bufferViews"] =
        noveltea::core::json_access::parse(R"([{"buffer":0,"byteLength":48}])").value();
    source["accessors"] =
        noveltea::core::json_access::parse(R"([{"bufferView":0,"componentType":5126,
      "count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}])")
            .value();
    source["meshes"] = noveltea::core::json_access::parse(
                           R"([{"primitives":[{"attributes":{"POSITION":0},"mode":5}]}])")
                           .value();
    fixture.write("data.bin", float_bytes({0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0}));
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    REQUIRE(prepared.value().dependencies.size() == 1);
    const auto revision = prepared.value().binding_source.source_revision;
    fixture.write("data.bin", float_bytes({0, 0, 0, 1, 0, 0, 0, 1, 0, 0.5f, 1, 0}));
    const auto changed = fixture.prepare(source);
    REQUIRE(changed);
    CHECK(changed.value().binding_source.source_revision != revision);
    source["buffers"][0]["uri"] = "%2e%2e/data.bin";
    CHECK_FALSE(fixture.prepare(source));
    source["buffers"][0]["uri"] = "https://example.com/data.bin";
    CHECK_FALSE(fixture.prepare(source));
}

TEST_CASE("Host model preparation rejects over-budget and unsupported geometry", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["mesh"] = 0;
    source["accessors"] = noveltea::core::json_access::parse(R"([{"componentType":5126,
      "count":65537,"type":"VEC3","min":[0,0,0],"max":[0,0,0]}])")
                              .value();
    source["meshes"] =
        noveltea::core::json_access::parse(R"([{"primitives":[{"attributes":{"POSITION":0}}]}])")
            .value();
    CHECK_FALSE(fixture.prepare(source));
    source["accessors"][0]["count"] = 3;
    source["meshes"][0]["primitives"][0]["mode"] = 1;
    CHECK_FALSE(fixture.prepare(source));
}

TEST_CASE("Host model preparation splits flat normal seams and supplies fallback tangents",
          "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["mesh"] = 0;
    source["buffers"] =
        noveltea::core::json_access::parse(R"([{"uri":"data.bin","byteLength":48}])").value();
    source["bufferViews"] =
        noveltea::core::json_access::parse(R"([{"buffer":0,"byteLength":48}])").value();
    source["accessors"] =
        noveltea::core::json_access::parse(R"([{"bufferView":0,"componentType":5126,
        "count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,1]}])")
            .value();
    source["meshes"] = noveltea::core::json_access::parse(
                           R"([{"primitives":[{"attributes":{"POSITION":0},"mode":6}]}])")
                           .value();
    fixture.write("data.bin", float_bytes({0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1}));
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    const auto& primitive = prepared.value().model.meshes[0].primitives[0];
    REQUIRE(primitive.vertices.size() == 6);
    REQUIRE(primitive.indices.size() == 6);
    for (std::size_t i = 0; i < 3; ++i)
        CHECK(primitive.vertices[primitive.indices[i]].normal == std::array<float, 3>{0, 0, 1});
    for (std::size_t i = 3; i < 6; ++i)
        CHECK(primitive.vertices[primitive.indices[i]].normal == std::array<float, 3>{1, 0, 0});
    for (const auto& vertex : primitive.vertices) {
        const auto& n = vertex.normal;
        const auto& t = vertex.tangent;
        CHECK(n[0] * t[0] + n[1] * t[1] + n[2] * t[2] == Catch::Approx(0));
        CHECK(t[0] * t[0] + t[1] * t[1] + t[2] * t[2] == Catch::Approx(1));
        CHECK(t[3] == 1);
    }
    REQUIRE(primitive.material);
    CHECK(prepared.value().model.materials[*primitive.material].name == "default-material");
}

TEST_CASE("Sparse position accessors and triangle fans normalize to indexed triangles", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["mesh"] = 0;
    source["buffers"] =
        noveltea::core::json_access::parse(R"([{"uri":"sparse.bin","byteLength":52}])").value();
    source["bufferViews"] = noveltea::core::json_access::parse(R"([{"buffer":0,"byteLength":4},
        {"buffer":0,"byteOffset":4,"byteLength":48}])")
                                .value();
    source["accessors"] =
        noveltea::core::json_access::parse(R"([{"componentType":5126,"count":4,"type":"VEC3",
        "min":[0,0,0],"max":[1,1,0],"sparse":{"count":4,
        "indices":{"bufferView":0,"componentType":5121},"values":{"bufferView":1}}}])")
            .value();
    source["meshes"] = noveltea::core::json_access::parse(
                           R"([{"primitives":[{"attributes":{"POSITION":0},"mode":6}]}])")
                           .value();
    fixture.write("sparse.bin",
                  std::string("\0\1\2\3", 4) + float_bytes({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0}));
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    const auto& primitive = prepared.value().model.meshes[0].primitives[0];
    CHECK(primitive.indices == std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3});
    CHECK(primitive.vertices[2].position == std::array<float, 3>{1, 1, 0});
    fixture.write("sparse.bin",
                  std::string("\0\1\1\3", 4) + float_bytes({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0}));
    CHECK_FALSE(fixture.prepare(source));
}

TEST_CASE("Swapped duplicate Open clips invalidate ordinal bindings from actual model bytes",
          "[model]")
{
    Fixture fixture;
    auto source = basic();
    fixture.write("clips.bin", float_bytes({0, 1, 0, 0, 0, 1, 0, 0, 0, 2, 0}));
    source["buffers"] =
        noveltea::core::json_access::parse(R"([{"uri":"clips.bin","byteLength":44}])").value();
    source["bufferViews"] = noveltea::core::json_access::parse(R"([{"buffer":0,"byteLength":8},
        {"buffer":0,"byteOffset":8,"byteLength":24}])")
                                .value();
    source["accessors"] =
        noveltea::core::json_access::parse(R"([{"bufferView":0,"componentType":5126,"count":2,
        "type":"SCALAR","min":[0],"max":[1]},
        {"bufferView":1,"componentType":5126,"count":2,"type":"VEC3"}])")
            .value();
    source["animations"] =
        noveltea::core::json_access::parse(R"([{"name":"Open","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]},
        {"name":"Open","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":1,"path":"translation"}}]}])")
            .value();
    const auto first = fixture.prepare(source);
    REQUIRE(first);
    CHECK_FALSE(prepare_model_files("doors", first.value()));
#if NOVELTEA_TEST_OZZ
    auto prepared = first.value();
    REQUIRE(convert_model_clips(prepared));
    auto files = prepare_model_files("doors", prepared);
    REQUIRE(files);
    auto artifact = decode_prepared_model(files.value().front().bytes);
    REQUIRE(artifact);
    REQUIRE(artifact.value().clips.size() == 2);
    auto pose = sample_model_clip(artifact.value().clips[1], 2, .5f);
    REQUIRE(pose);
    CHECK_FALSE((*pose)[0].position);
    REQUIRE((*pose)[1].position);
    CHECK(std::abs((*pose)[1].position->x - .5f) < .001f);
#endif
    const auto& old = first.value().binding_source;
    const ModelBinding binding{"door-open", ModelClipSelector{{"Open", 0}}, old.source_revision};
    CHECK(resolve_model_binding(old, binding).value().index == 0);
    CHECK(resolve_model_name(old, {}, ModelBindingKind::Clip, 1, "Open").value().index == 1);
    CHECK(first.value().clips[0].scene_roots[0] == std::vector<std::uint32_t>{0});
    CHECK(first.value().clips[0].scene_roots[1].empty());
    std::swap(source["animations"][0], source["animations"][1]);
    const auto swapped = fixture.prepare(source);
    REQUIRE(swapped);
    CHECK(swapped.value().binding_source.source_revision != old.source_revision);
    CHECK(resolve_model_binding(swapped.value().binding_source, binding).error() ==
          ModelBindingError::StaleRevision);
    ModelOccurrenceSelectors selectors;
    selectors.scene = "One";
    selectors.excluded_clips = {"door-open"};
    CHECK(
        resolve_model_occurrence(swapped.value(), std::span(&binding, 1), selectors).error().code ==
        "model.binding_stale");
    CHECK(resolve_model_name(swapped.value().binding_source, {}, ModelBindingKind::Clip, 1, "Open")
              .value()
              .index == 0);
}

TEST_CASE("Model geometry limits accept the boundary and reject the next primitive", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["mesh"] = 0;
    source["accessors"] = noveltea::core::json_access::parse(R"([
        {"componentType":5126,"count":65536,"type":"VEC3","min":[0,0,0],"max":[0,0,0]},
        {"componentType":5125,"count":196608,"type":"SCALAR"}])")
                              .value();
    const Json primitive =
        noveltea::core::json_access::parse(R"({"attributes":{"POSITION":0},"indices":1})").value();
    source["meshes"] = Json::array({jsoncons::json::object(
        {{"primitives", Json::array({primitive, primitive, primitive, primitive})}})});
    {
        const auto accepted = fixture.prepare(source);
        REQUIRE(accepted);
        CHECK(accepted.value().model.meshes[0].primitives.size() == 4);
        CHECK(accepted.value().model.meshes[0].primitives[0].vertices.size() ==
              model_limits::primitive_vertices);
        CHECK(accepted.value().model.meshes[0].primitives[0].indices.size() ==
              model_limits::indices / 4);
    }
    source["accessors"][0]["count"] = model_limits::primitive_vertices + 1;
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
    source["accessors"][0]["count"] = model_limits::primitive_vertices;
    source["accessors"][1]["count"] = model_limits::indices / 4 + 3;
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
    source["accessors"][1]["count"] = model_limits::indices / 4;
    source["meshes"][0]["primitives"].push_back(primitive);
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
}

TEST_CASE("Morph target budget admits 256 per mesh and rejects 257", "[model][morph]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["mesh"] = 0;
    source["accessors"] = noveltea::core::json_access::parse(R"([
        {"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[0,0,0]}])")
                              .value();
    auto primitive =
        noveltea::core::json_access::parse(R"({"attributes":{"POSITION":0},"targets":[]})").value();
    for (std::uint32_t target = 0; target < model_limits::morph_targets; ++target)
        primitive["targets"].push_back(Json::object({{"POSITION", 0}}));
    source["meshes"] = Json::array({Json::object({{"primitives", Json::array({primitive})}})});
    const auto accepted = fixture.prepare(source);
    REQUIRE(accepted);
    auto model = accepted.value().model;
    REQUIRE(model.meshes[0].morph_targets.size() == 256);
    const auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    const auto decoded = decode_prepared_model(encoded.value());
    REQUIRE(decoded);
    CHECK(decoded.value() == model);

    model.meshes[0].morph_targets.emplace_back();
    model.meshes[0].primitives[0].morph_deltas.emplace_back();
    CHECK_FALSE(encode_prepared_model(model));
    source["meshes"][0]["primitives"][0]["targets"].push_back(Json::object({{"POSITION", 0}}));
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
}

TEST_CASE("Mouth masks exclude blink vertices, feather one ring and preserve seams",
          "[model][morph]")
{
    // A strip whose column x runs from the mouth (0) past the eye (3, 4).
    PreparedModel model;
    model.meshes.resize(2);
    auto& mesh = model.meshes[0];
    mesh.primitives.resize(2);
    auto& primitive = mesh.primitives[0];
    for (std::uint32_t x = 0; x < 6; ++x)
        for (std::uint32_t y = 0; y < 2; ++y)
            primitive.vertices.push_back({.position = {float(x), float(y), 0}});
    for (std::uint32_t i = 0; i < 10; i += 2)
        primitive.indices.insert(primitive.indices.end(), {i, i + 1, i + 2, i + 2, i + 1, i + 3});
    const auto displace = [](std::initializer_list<std::uint32_t> columns) {
        std::vector<PreparedModelMorphDelta> deltas;
        for (const auto x : columns)
            for (std::uint32_t y = 0; y < 2; ++y)
                deltas.push_back({2 * x + y, {0, 0, 1}});
        return deltas;
    };
    // The vowel also drags the eyelid at column 3.
    mesh.morph_targets = {{"Face.Fcl_MTH_A"}, {"eyeBlinkLeft"}, {"Fcl_ALL_Joy"}};
    primitive.morph_deltas = {displace({0, 1, 3}), displace({3, 4}), displace({0, 1, 2, 3, 4, 5})};
    // A seam duplicate on another primitive that no morph displaces.
    auto& seam = mesh.primitives[1];
    seam.vertices = {primitive.vertices[0], primitive.vertices[1], {.position = {-1, 0, 0}}};
    seam.indices = {0, 1, 2};
    seam.morph_deltas.resize(3);
    model.meshes[1].primitives.push_back({.vertices = seam.vertices, .indices = seam.indices});

    prepare_mouth_masks(model);
    const auto& mask = model.meshes[0].primitives[0].mouth_mask;
    REQUIRE(mask.size() == 12);
    for (std::uint32_t y = 0; y < 2; ++y) {
        CHECK(mask[0 + y] == 255);
        CHECK(mask[2 + y] == 255);
        CHECK((mask[4 + y] > 0 && mask[4 + y] < 255));
        CHECK(mask[6 + y] == 0);
        CHECK(mask[8 + y] == 0);
        CHECK(mask[10 + y] == 0);
    }
    const auto& seam_mask = model.meshes[0].primitives[1].mouth_mask;
    REQUIRE(seam_mask.size() == 3);
    CHECK(seam_mask[0] == mask[0]);
    CHECK(seam_mask[1] == mask[1]);
    CHECK(model.meshes[1].primitives[0].mouth_mask.empty());
}

// Hidden: needs the pinned corpus. CTest runs it under NOVELTEA_ENABLE_EXTERNAL_MODEL_TESTS.
TEST_CASE("Corpus VRM avatars receive blink-safe mouth masks", "[.external-model]")
{
    const auto* directory = std::getenv("NOVELTEA_TEST_MODEL_DIR");
    REQUIRE(directory);
    struct Avatar {
        const char* file;
        const char* whole_face;
        std::size_t targets;
    };
    const auto avatar = GENERATE(
        Avatar{"VRM1_Constraint_Twist_Sample.vrm", "Face_Blendshape.Fcl_ALL_Joy", 57},
        Avatar{"Seed-san.vrm", "face_happy", 43}, Avatar{"pink_vtuber.vrm", "Fcl_ALL_Joy", 115});
    CAPTURE(avatar.file);
    const fs::path root(directory);
    const auto prepared = prepare_model_source(root / avatar.file, root);
    INFO((prepared ? std::string{} : prepared.error().code + ": " + prepared.error().message));
    REQUIRE(prepared);
    const auto& model = prepared.value().model;
    REQUIRE(model.vrm);
    CHECK(model.vrm->meta.allow_redistribution);
    const auto bind = model.vrm->expressions.at("blink").morph_binds.at(0);
    const auto& mesh = model.meshes[*model.nodes[bind.node].mesh];
    REQUIRE(mesh.morph_targets.size() == avatar.targets);
    const auto whole_face =
        std::ranges::find(mesh.morph_targets, avatar.whole_face, &PreparedModelMorphTarget::name);
    REQUIRE(whole_face != mesh.morph_targets.end());

    const auto displacements = [&](const char* expression) {
        std::vector<std::vector<float>> result;
        for (const auto& primitive : mesh.primitives)
            result.emplace_back(primitive.vertices.size());
        for (const auto& item : model.vrm->expressions.at(expression).morph_binds)
            for (std::size_t p = 0; p < mesh.primitives.size(); ++p)
                for (const auto& delta : mesh.primitives[p].morph_deltas[item.target])
                    result[p][delta.vertex] = std::max(
                        result[p][delta.vertex],
                        std::hypot(delta.position[0], delta.position[1], delta.position[2]));
        return result;
    };
    const auto largest = [](const auto& values) {
        float result = 0;
        for (const auto& primitive : values)
            for (const auto value : primitive)
                result = std::max(result, value);
        return result;
    };
    const auto blink = displacements("blink"), open = displacements("aa");
    const auto blink_max = largest(blink), open_max = largest(open);
    std::size_t eyelid = 0, eyelid_masked = 0, mouth = 0, mouth_uncovered = 0;
    for (std::size_t p = 0; p < mesh.primitives.size(); ++p) {
        const auto& primitive = mesh.primitives[p];
        for (const auto& delta :
             primitive
                 .morph_deltas[static_cast<std::size_t>(whole_face - mesh.morph_targets.begin())]) {
            const auto coverage =
                primitive.mouth_mask.empty() ? 0 : int(primitive.mouth_mask[delta.vertex]);
            if (blink[p][delta.vertex] > 0.1f * blink_max) {
                ++eyelid;
                eyelid_masked += coverage != 0;
            } else if (open[p][delta.vertex] > 0.25f * open_max) {
                ++mouth;
                mouth_uncovered += coverage < 128;
            }
        }
    }
    CHECK(eyelid > 50);
    CHECK(eyelid_masked == 0);
    CHECK(mouth > 20);
    CHECK(mouth_uncovered == 0);

    // The whole-face shape under speech: eyelids keep all of it, the closed mouth none.
    const ModelMorphChannel face{
        bind.node, static_cast<std::uint32_t>(whole_face - mesh.morph_targets.begin())};
    Model attachment{AssetId::create("avatar").value(), {0, std::nullopt, false, {}}, {}, {}};
    attachment.playback_catalog.emplace();
    attachment.character.emplace(
        CharacterModelPresentation{CharacterId::create("hero").value(),
                                   CharacterPresentationProfileId::create("world").value()});
    ModelPoseInputs inputs{std::make_shared<const PreparedModel>(model), {}, {}, {}, {}};
    for (std::uint32_t target = 0; target < mesh.morph_targets.size(); ++target)
        inputs.morph_defaults[{bind.node, target}] = 0;
    inputs.clip_morphs[face] = 1;
    inputs.mouth = {.amount = 1, .expression_morphs = {{face, 1}}};
    StageEvaluationSamples samples;
    const auto occurrence = StageOccurrenceId::from_number(1);
    samples.model_pose_inputs.emplace(occurrence, std::make_shared<const ModelPoseInputs>(inputs));
    ModelMorphPose masked;
    const auto total = evaluate_sampled_model_morphs(attachment, occurrence, samples, true, nullptr,
                                                     nullptr, &masked);
    REQUIRE(total);
    REQUIRE(masked.contains(face));
    for (std::size_t p = 0; p < mesh.primitives.size(); ++p) {
        const auto& primitive = mesh.primitives[p];
        for (const auto& delta : primitive.morph_deltas[face.target]) {
            const auto coverage =
                primitive.mouth_mask.empty() ? 0.f : primitive.mouth_mask[delta.vertex] / 255.f;
            const auto weight = total.value().at(face) - masked.at(face) * coverage;
            if (blink[p][delta.vertex] > 0.1f * blink_max)
                CHECK(weight == 1);
            else if (coverage == 1)
                CHECK(weight == 0);
        }
    }
    const auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    const auto decoded = decode_prepared_model(encoded.value());
    REQUIRE(decoded);
    CHECK(decoded.value() == model);
}

TEST_CASE("Model scene and hierarchy budgets reject over-limit valid trees", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"] = Json::array();
    source["scenes"] = Json::array({jsoncons::json::object({{"nodes", Json::array()}})});
    for (std::uint32_t i = 0; i < model_limits::scene_nodes; ++i) {
        source["nodes"].push_back(Json::object());
        source["scenes"][0]["nodes"].push_back(i);
    }
    REQUIRE(fixture.prepare(source));
    source["scenes"][0]["nodes"].push_back(model_limits::scene_nodes);
    source["nodes"].push_back(Json::object());
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");

    source["scenes"][0]["nodes"] = Json::array({Json(0)});
    source["nodes"] = Json::array();
    for (std::uint32_t i = 0; i < model_limits::hierarchy_depth; ++i) {
        Json node = Json::object();
        if (i + 1 < model_limits::hierarchy_depth)
            node["children"] = Json::array({Json(i + 1)});
        source["nodes"].push_back(node);
    }
    REQUIRE(fixture.prepare(source));
    (source["nodes"]).at((source["nodes"]).size() - 1)["children"] =
        Json::array({Json(model_limits::hierarchy_depth)});
    source["nodes"].push_back(Json::object());
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
}

TEST_CASE("Host and prepared Model scene-count limits agree", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["scenes"] = Json::array();
    for (std::uint32_t i = 0; i < model_limits::asset_scenes; ++i)
        source["scenes"].push_back(jsoncons::json::object({{"nodes", Json::array({Json(0)})}}));
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    REQUIRE(prepared.value().model.scenes.size() == model_limits::asset_scenes);
    const auto encoded = encode_prepared_model(prepared.value().model);
    REQUIRE(encoded);
    REQUIRE(decode_prepared_model(encoded.value()));
    source["scenes"].push_back(jsoncons::json::object({{"nodes", Json::array({Json(0)})}}));
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
    auto oversized = prepared.value().model;
    oversized.scenes.push_back(oversized.scenes.front());
    CHECK_FALSE(encode_prepared_model(oversized));
}

TEST_CASE("Model clip count and keyframe budgets are independent", "[model]")
{
    Fixture fixture;
    auto source = basic();
    std::string times;
    for (std::uint32_t i = 0; i <= model_limits::channel_keys; ++i)
        append_u32(times, std::bit_cast<std::uint32_t>(static_cast<float>(i)));
    fixture.write("times.bin", times);
    source["buffers"] =
        Json::array({jsoncons::json::object({{"uri", "times.bin"}, {"byteLength", times.size()}})});
    source["bufferViews"] =
        Json::array({jsoncons::json::object({{"buffer", 0}, {"byteLength", times.size()}})});
    source["accessors"] = noveltea::core::json_access::parse(R"([
        {"bufferView":0,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]},
        {"componentType":5126,"count":2,"type":"VEC3"}])")
                              .value();
    const auto clip =
        noveltea::core::json_access::parse(R"({"name":"Move","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]})")
            .value();
    source["animations"] = Json::array();
    for (std::uint32_t i = 0; i < model_limits::clips; ++i)
        source["animations"].push_back(clip);
    REQUIRE(fixture.prepare(source));
    source["animations"].push_back(clip);
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
    (source["animations"])
        .erase((source["animations"]).array_range().begin() + (source["animations"].size() - 1));
    // 8193 scenes x 128 clips exceeds the independent scene/clip metadata cap.
    source["scenes"] = Json::array();
    for (std::size_t i = 0; i < 8193; ++i)
        source["scenes"].push_back(jsoncons::json::object({{"nodes", Json::array({Json(0)})}}));
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
    source["scenes"] = basic()["scenes"];
    source["animations"] = Json::array({clip});
    for (auto& accessor : (source["accessors"]).array_range())
        accessor["count"] = model_limits::channel_keys;
    source["accessors"][0]["max"] = Json::array({Json(model_limits::channel_keys - 1)});
    REQUIRE(fixture.prepare(source));
    for (auto& accessor : (source["accessors"]).array_range())
        accessor["count"] = model_limits::channel_keys + 1;
    source["accessors"][0]["max"] = Json::array({Json(model_limits::channel_keys)});
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
}

TEST_CASE("Model texture slot and source byte budgets fail closed", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["images"] = Json::array({jsoncons::json::object(
        {{"uri",
          "data:image/"
          "png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/"
          "iZk9HQAAAABJRU5ErkJggg=="}})});
    source["textures"] = Json::array({jsoncons::json::object({{"source", 0}})});
    const auto material = noveltea::core::json_access::parse(
                              R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}})")
                              .value();
    source["materials"] = Json::array();
    for (std::uint32_t i = 0; i < model_limits::texture_slots; ++i)
        source["materials"].push_back(material);
    const auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    const auto files = prepare_model_files("test-model", prepared.value());
    REQUIRE(files);
    REQUIRE(files.value().size() == 2);
    CHECK(files.value()[0].path == "assets/.prepared-models/test-model/model.ntpm");
    CHECK(files.value()[1].path == "assets/.prepared-models/test-model/image-0.png");
    CHECK(files.value()[1].bytes == prepared.value().images[0].bytes);
    const auto decoded = decode_prepared_model(files.value()[0].bytes);
    REQUIRE(decoded);
    CHECK(decoded.value() == prepared.value().model);
    const auto repeated = prepare_model_files("test-model", prepared.value());
    REQUIRE(repeated);
    CHECK(repeated.value()[0].bytes == files.value()[0].bytes);
    CHECK(repeated.value()[1].bytes == files.value()[1].bytes);
    source["materials"].push_back(material);
    CHECK(fixture.prepare(source).error().code == "model.budget_exceeded");
    fixture.write("oversize.gltf", "{}");
    fs::resize_file(fixture.root / "oversize.gltf", model_limits::source_bytes + 1);
    const auto oversized = prepare_model_source(fixture.root / "oversize.gltf", fixture.root);
    REQUIRE_FALSE(oversized);
    CHECK(oversized.error().code == "model.budget_exceeded");
}

TEST_CASE("Model animation accepts normalized short rotation accessors", "[model]")
{
    Fixture fixture;
    auto source = basic();
    auto bytes = float_bytes({0, 1});
    // Identity and an approximately 90-degree rotation about Z.
    append_u32(bytes, 0);
    append_u32(bytes, 32767u << 16);
    append_u32(bytes, 0);
    append_u32(bytes, 23170u | (23170u << 16));
    fixture.write("rotation.bin", bytes);
    source["buffers"] = json_access::parse(R"([{"uri":"rotation.bin","byteLength":24}])").value();
    source["bufferViews"] = json_access::parse(R"([{"buffer":0,"byteOffset":0,"byteLength":8},
        {"buffer":0,"byteOffset":8,"byteLength":16}])")
                                .value();
    source["accessors"] =
        json_access::parse(R"([{"bufferView":0,"componentType":5126,"count":2,"type":"SCALAR"},
        {"bufferView":1,"componentType":5122,"normalized":true,"count":2,"type":"VEC4"}])")
            .value();
    source["animations"] =
        json_access::parse(R"([{"name":"Turn","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"rotation"}}]}])")
            .value();
    auto prepared = fixture.prepare(source);
    REQUIRE(prepared);
    const auto& values = prepared.value().clips.at(0).channels.at(0).values;
    REQUIRE(values.size() == 8);
    CHECK(values[3] == 1.f);
    CHECK(values[6] == Catch::Approx(0.70710678f));
    CHECK(values[7] == Catch::Approx(0.70710678f));
#if NOVELTEA_TEST_OZZ
    REQUIRE(convert_model_clips(prepared.value()));
#endif
    source["accessors"][1]["normalized"] = false;
    CHECK_FALSE(fixture.prepare(source));
}

TEST_CASE("Host model preparation compares decoded image MIME declarations", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["images"] = Json::array({Json::object(
        {{"mimeType", "image/png"},
         {"uri",
          "data:image/"
          "png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/"
          "iZk9HQAAAABJRU5ErkJggg=="}})});
    auto document = json_access::dump(source);
    const std::string declaration = R"("mimeType":"image/png")";
    const auto start = document.find(declaration);
    REQUIRE(start != std::string::npos);
    document.replace(start, declaration.size(), R"("mimeType":"image\/png")");
    fixture.write("fixture.gltf", document);
    const auto prepared = prepare_model_source(fixture.root / "fixture.gltf", fixture.root);
    REQUIRE(prepared);
    REQUIRE(prepared.value().model.images.size() == 1);
    source["images"][0]["mimeType"] = "image/jpeg";
    CHECK_FALSE(fixture.prepare(source));
}

#if NOVELTEA_TEST_OZZ
TEST_CASE("Ozz vector correction tracks preserve large source translations", "[model][ozz]")
{
    ModelClipMetadata clip;
    clip.name = "large-vector";
    clip.duration = 1;
    // Typical centimeter-authored glTF values (e.g. Khronos Fox). A single
    // half-float track loses much more than the existing one-millimeter bound.
    clip.channels = {
        {0,
         ModelChannelPath::Translation,
         ModelInterpolation::Linear,
         {0, 1},
         {0.00123f, 24.551624f, 40.23827f, -1.12345f, 32.91034f, 44.64813f}},
        {0,
         ModelChannelPath::Scale,
         ModelInterpolation::Linear,
         {0, 1},
         {1, 12.12345f, 1, 1, 15.98765f, 1}},
        {1, ModelChannelPath::Translation, ModelInterpolation::Linear, {0, 1}, {0, 0, 0, 1, 0, 0}}};
    const auto converted = convert_model_clip(clip, 2);
    REQUIRE(converted);
    const auto sections = inspect_model_clip(converted.value(), 2);
    REQUIRE(sections);
    REQUIRE(sections->corrections == std::vector<ModelClipCorrection>{{0, 5}});
    CHECK(sections->masks[0] == std::byte{5});
    CHECK(sections->masks[1] == std::byte{1});
    for (const float t : {0.f, .125f, .5f, .875f, 1.f}) {
        const auto sampled = sample_model_clip(converted.value(), 2, t);
        REQUIRE(sampled);
        REQUIRE((*sampled)[0].position);
        REQUIRE((*sampled)[0].scale);
        REQUIRE((*sampled)[1].position);
        CHECK((*sampled)[0].position->z ==
              Catch::Approx(std::lerp(40.23827, 44.64813, t)).margin(.001));
        CHECK((*sampled)[0].position->y ==
              Catch::Approx(std::lerp(24.551624, 32.91034, t)).margin(.001));
        CHECK((*sampled)[0].scale->y ==
              Catch::Approx(std::lerp(12.12345, 15.98765, t)).margin(.001));
        CHECK((*sampled)[1].position->x == Catch::Approx(t).margin(.001));
        CHECK_FALSE((*sampled)[1].scale);
    }
    // OZ2 header has 20 bytes, then the padded authored mask (4 bytes),
    // followed by correction node and mask. Neither may refer to an
    // unauthored channel or auxiliary node.
    auto corrupt = converted.value();
    corrupt[24] = std::byte{2};
    CHECK_FALSE(inspect_model_clip(corrupt, 2));
    corrupt = converted.value();
    corrupt[28] = std::byte{2};
    CHECK_FALSE(inspect_model_clip(corrupt, 2));
    corrupt = converted.value();
    corrupt[16] = std::byte{0};
    CHECK_FALSE(inspect_model_clip(corrupt, 2));
    // No extra Ozz track is allocated for ordinary exactly represented keys.
    clip.channels.erase(clip.channels.begin(), clip.channels.begin() + 2);
    const auto ordinary = convert_model_clip(clip, 2);
    REQUIRE(ordinary);
    CHECK(inspect_model_clip(ordinary.value(), 2)->corrections.empty());
}
#endif

TEST_CASE("Host model preparation preserves PBR channels and emissive strength", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["images"] = Json::array({jsoncons::json::object(
        {{"uri",
          "data:image/"
          "png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/"
          "iZk9HQAAAABJRU5ErkJggg=="}})});
    source["textures"] = Json::array({jsoncons::json::object({{"source", 0}})});
    source["extensionsUsed"] =
        Json::array({"KHR_materials_emissive_strength", "KHR_texture_transform"});
    source["extensionsRequired"] = Json::array({"KHR_materials_emissive_strength"});
    source["materials"] = noveltea::core::json_access::parse(R"([{
      "name":"Metal", "pbrMetallicRoughness":{
        "metallicFactor":0.25,"roughnessFactor":0.75,
        "baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0.1,0.2]}}},
        "metallicRoughnessTexture":{"index":0}},
      "normalTexture":{"index":0,"scale":2},
      "occlusionTexture":{"index":0,"strength":0.5},
      "emissiveTexture":{"index":0},"emissiveFactor":[0.5,0.25,0],
      "extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":4}}}])")
                              .value();
    const auto result = fixture.prepare(source);
    REQUIRE(result);
    const auto& material = result.value().model.materials[0];
    CHECK_FALSE(material.unlit);
    CHECK(material.metallic_factor == 0.25f);
    CHECK(material.roughness_factor == 0.75f);
    CHECK(material.normal_scale == 2);
    CHECK(material.occlusion_strength == 0.5f);
    CHECK(material.emissive_factor == std::array<float, 3>{2, 1, 0});
    for (const auto channel : model_texture_channels) {
        REQUIRE(material.texture(channel));
        CHECK(material.texture(channel)->image == 0);
    }
    CHECK(material.base_color_texture->offset == std::array<float, 2>{0.1f, 0.2f});
    source["materials"][0]["normalTexture"]["texCoord"] = 1;
    const auto invalid = fixture.prepare(source);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().code == "model.texture_texcoord");
}

TEST_CASE("A Model Socket follows a bone of an imported VRM avatar", "[model][vrm][model-socket]")
{
    const fs::path root = NOVELTEA_VRM_FIXTURE_DIR;
    auto avatar = prepare_model_source(root / "avatar.vrm", root);
    REQUIRE(avatar);
    const auto model = std::make_shared<const PreparedModel>(std::move(avatar.value().model));
    const auto head = model->vrm->humanoid.bones.at("head").node;
    std::vector<std::uint32_t> chain{head};
    for (bool found = true; found;) {
        found = false;
        for (std::uint32_t i = 0; i < model->nodes.size(); ++i)
            if (const auto& children = model->nodes[i].children;
                std::ranges::find(children, chain.back()) != children.end()) {
                chain.push_back(i);
                found = true;
                break;
            }
    }
    REQUIRE(chain.size() > 1);
    Mat4 expected = model->nodes[chain.back()].local;
    for (std::size_t i = chain.size() - 1; i-- > 0;)
        expected = multiply(expected, model->nodes[chain[i]].local);

    auto catalog = model_playback_catalog(*model, {.scene = 0}, {});
    REQUIRE(catalog);
    catalog.value().socket_nodes = {head};
    catalog.value().gameplay_tracked_ancestors = {chain.begin(), chain.end()};
    Model attachment{AssetId::create("avatar").value(), {.scene = 0}, {}, {}};
    attachment.playback_catalog = std::move(catalog).value();
    StageNode owner{.id = StageNodeId::create("owner").value()};
    owner.transform.position = {2, 0, -4};
    owner.attachments.emplace_back(std::move(attachment));
    StageNode halo{.id = StageNodeId::create("halo").value()};
    halo.transform.position = {0, .5f, 0};
    halo.model_socket = ModelSocket{ModelSocket::Target::Bone, "head", head};
    owner.children.push_back(halo);
    StageNode camera{.id = StageNodeId::create("camera").value()};
    camera.attachments.emplace_back(Camera{Perspective3D{}});
    const auto stage_id = StageId::create("world").value();
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id,
                               Stage{stage_id,
                                     StageSpace::World3D,
                                     {camera, owner},
                                     {{StageNodeAddress{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(
        definitions, {{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                        StageMountSlotId::create("main").value()},
                       stage_id}}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    StageEvaluationSamples samples;
    const auto bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(
        model->meshes.size(), PreparedModelBounds{{-1, -1, -1}, {1, 1, 1}});
    for (const auto& node : stage.nodes)
        if (node.authored.path.back().text() == "owner") {
            auto input = sample_model_pose_inputs(snapshot, node, model, bounds, {});
            REQUIRE(input);
            samples.model_pose_inputs.emplace(node.occurrence, std::move(input).value());
        }
    const auto evaluated = evaluate_settled_stage(stage, snapshot.desired, samples);
    REQUIRE(evaluated);
    const auto& world = evaluated.value().back().transform.world;
    REQUIRE_FALSE(evaluated.value().back().socket_unresolved);
    const auto point = transform_point(expected, {0, .5f, 0});
    CHECK(world[12] == Catch::Approx(point.x + 2).margin(1e-4));
    CHECK(world[13] == Catch::Approx(point.y).margin(1e-4));
    CHECK(world[14] == Catch::Approx(point.z - 4).margin(1e-4));
}

TEST_CASE("Procedural VRM and VRMA share the prepared model contract", "[model][vrm]")
{
    const fs::path root = NOVELTEA_VRM_FIXTURE_DIR;
    const auto avatar = prepare_model_source(root / "avatar.vrm", root);
    REQUIRE(avatar);
    const auto& model = avatar.value().model;
    REQUIRE(model.vrm);
    CHECK(model.vrm->humanoid.bones.size() == 15);
    CHECK(model.vrm->meta.name == "Procedural Avatar");
    CHECK(model.vrm->meta.thumbnail_image == 0);
    CHECK(model.vrm->expressions.at("happy").morph_binds.size() == 1);
    CHECK(model.vrm->look_at->type == ModelLookAtType::Expression);
    REQUIRE(model.materials.at(0).mtoon);
    for (const auto member : PreparedModelMToon::texture_members) {
        REQUIRE((*model.materials.at(0).mtoon).*member);
        CHECK(((*model.materials.at(0).mtoon).*member)->image == 0);
    }
    CHECK_FALSE(model.materials.at(0).unlit);
    REQUIRE(model.spring_bones);
    CHECK(model.spring_bones->springs.at(0).joints.size() == 2);
    CHECK(model.constraints.size() == 1);
    auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    CHECK(prepared_model_has_current_layout(encoded.value()));
    auto decoded = decode_prepared_model(encoded.value());
    REQUIRE(decoded);
    CHECK(decoded.value() == model);
    auto obsolete = encoded.value();
    obsolete[8] = std::byte{'N'};
    obsolete[9] = std::byte{'D'};
    obsolete[10] = std::byte{'E'};
    obsolete[11] = std::byte{'F'};
    CHECK_FALSE(prepared_model_has_current_layout(obsolete));
    CHECK_FALSE(decode_prepared_model(obsolete));
    // V1 with the preceding humanoid (NVRM) layout is also incompatible
    // with the new vector-track correction payload, even at the same version.
    obsolete[9] = std::byte{'V'};
    obsolete[10] = std::byte{'R'};
    obsolete[11] = std::byte{'M'};
    CHECK_FALSE(prepared_model_has_current_layout(obsolete));
    CHECK_FALSE(decode_prepared_model(obsolete));
    encoded.value().pop_back();
    CHECK_FALSE(decode_prepared_model(encoded.value()));
    CHECK(std::ranges::any_of(avatar.value().diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == "model.vrm_first_person_ignored";
    }));
    auto invalid = model;
    invalid.vrm->humanoid.bones.erase("hips");
    CHECK_FALSE(encode_prepared_model(invalid));
    invalid = model;
    invalid.constraints.push_back({2, 18});
    CHECK_FALSE(encode_prepared_model(invalid));
    invalid = model;
    invalid.materials[0].mtoon->render_queue_offset = 1;
    CHECK_FALSE(encode_prepared_model(invalid));
    invalid = model;
    invalid.spring_bones->springs.resize(model_limits::springs + 1);
    CHECK_FALSE(encode_prepared_model(invalid));

    auto animation = prepare_model_source(root / "animation.vrma", root);
    REQUIRE(animation);
    auto& prepared = animation.value();
    REQUIRE(prepared.model.vrma);
    CHECK(prepared.model.animation_only);
    CHECK(prepared.model.scenes.empty());
    CHECK(prepared.model.meshes.empty());
    const auto& clips = prepared.model.vrma->clips;
    REQUIRE(clips.size() == 3);
    CHECK_FALSE(clips[0].model_clip);
    CHECK(clips[0].expressions.at(0).interpolation == ModelMorphInterpolation::Step);
    CHECK(clips[1].expressions.at(0).interpolation == ModelMorphInterpolation::CubicSpline);
    CHECK(clips[1].expressions.at(0).keys.at(0).out_tangent == 0.5f);
    CHECK(clips[2].model_clip == 0);
    REQUIRE(clips[2].look_at);
    CHECK(prepared.clips.size() == 1);
    const auto selected = resolve_model_occurrence(prepared, {}, {});
    REQUIRE_FALSE(selected);
    CHECK(selected.error().code == "model.animation_only_asset");
    const auto stage_plan = plan_model_stage_import(prepared, {});
    REQUIRE_FALSE(stage_plan);
    CHECK(stage_plan.error().code == "model.animation_only_asset");
#if NOVELTEA_TEST_OZZ
    REQUIRE(convert_model_clips(prepared));
    const auto motion = encode_prepared_model(prepared.model);
    REQUIRE(motion);
    const auto restored = decode_prepared_model(motion.value());
    REQUIRE(restored);
    CHECK(restored.value() == prepared.model);
#endif
}

#if NOVELTEA_TEST_OZZ
TEST_CASE("Prepared VRMA libraries share Model layers and durable clip identity", "[model][vrm]")
{
    const fs::path root = NOVELTEA_VRM_FIXTURE_DIR;
    auto avatar = prepare_model_source(root / "avatar.vrm", root);
    auto animation = prepare_model_source(root / "animation.vrma", root);
    REQUIRE(avatar);
    REQUIRE(animation);
    REQUIRE(convert_model_clips(animation.value()));
    const auto& target = avatar.value().model;
    auto library = std::make_shared<const PreparedModel>(std::move(animation.value().model));
    auto definitions = model_vrma_clip_catalog(*library, target);
    REQUIRE(definitions);
    REQUIRE(definitions.value().size() == 3);
    CHECK(definitions.value()[0].channels.empty());
    CHECK(definitions.value()[0].expression_channels == std::set<std::string>{"happy"});
    CHECK(definitions.value()[2].look_at);
    CHECK_FALSE(definitions.value()[2].channels.empty());
    const auto id = AssetId::create("motion").value();
    const ModelAnimationLibraries libraries{{id, library}};
    auto catalog = model_playback_catalog(target, {.scene = 0}, {});
    REQUIRE(catalog);
    catalog.value().external_clips.emplace(id, definitions.value());
    const auto evaluator = default_model_clip_evaluator();
    for (std::uint8_t layer = 0; layer < model_layer_count; ++layer) {
        ModelPlayback playback;
        const auto entry =
            playback.play(catalog.value(), {.clip = 2, .layer = layer, .clip_asset = id});
        REQUIRE(entry);
        REQUIRE(playback.advance(.5, 0));
        const auto bones = playback.sample_clips(target, evaluator, false, libraries);
        REQUIRE(bones);
        CHECK((*bones)[2].rotation.has_value());
        const auto humanoid = playback.sample_humanoid(target, libraries);
        REQUIRE(humanoid);
        CHECK(humanoid->expressions.at("happy") == Catch::Approx(.5f));
        CHECK(humanoid->look_at.has_value());
        const auto restored = ModelPlayback::restore(playback.save_snapshot());
        REQUIRE(restored);
        CHECK(restored.value().sample_clips(target, evaluator, false, libraries) == bones);
        CHECK(restored.value().sample_humanoid(target, libraries) == humanoid);
        CHECK_FALSE(playback.sample_clips(target, evaluator));
        CHECK_FALSE(playback.sample_humanoid(target, {}));
    }
    ModelPlayback expressions;
    const auto step = expressions.play(catalog.value(), {.clip = 0, .layer = 1, .clip_asset = id});
    REQUIRE(step);
    REQUIRE(expressions.advance(.5, 0));
    CHECK(expressions.sample_humanoid(target, libraries)->expressions.at("happy") == 0.f);
    REQUIRE(expressions.pause(step.value(), true));
    REQUIRE(
        expressions.play(catalog.value(), {.clip = 1, .layer = 1, .clip_asset = id}, true, 1000));
    REQUIRE(expressions.advance(.5, 0));
    REQUIRE(expressions.sample_humanoid(target, libraries, true));
    CHECK(expressions.sample_humanoid(target, libraries)->expressions.at("happy") ==
          Catch::Approx(.5f));
    CHECK(expressions.sample_humanoid(target, libraries, true)->expressions.at("happy") ==
          Catch::Approx(.25f));
    auto incompatible = target;
    incompatible.vrm.reset();
    CHECK_FALSE(model_vrma_clip_catalog(*library, incompatible));
    CHECK_FALSE(expressions.sample_humanoid(incompatible, libraries));
}
#endif

TEST_CASE("VRM source admission rejects unsupported extensions and invalid rig or spring data",
          "[model][vrm]")
{
    std::ifstream stream(fs::path(NOVELTEA_VRM_FIXTURE_DIR) / "avatar.vrm", std::ios::binary);
    REQUIRE(stream.good());
    const std::string bytes{std::istreambuf_iterator<char>(stream), {}};
    REQUIRE(bytes.size() >= 28);
    const auto word = [&](std::size_t offset) {
        std::uint32_t value = 0;
        for (unsigned i = 0; i < 4; ++i)
            value |= std::uint32_t(static_cast<unsigned char>(bytes.at(offset + i))) << (8 * i);
        return value;
    };
    const auto json_size = word(12);
    REQUIRE(json_size <= bytes.size() - 28);
    const auto document = noveltea::core::json_access::parse(bytes.substr(20, json_size)).value();
    const auto payload = bytes.substr(28 + json_size);
    Fixture fixture;
    const auto prepare = [&](const Json& variant) {
        auto json = noveltea::core::json_access::dump(variant);
        json.append((4 - json.size() % 4) % 4, ' ');
        std::string glb;
        append_u32(glb, 0x46546c67);
        append_u32(glb, 2);
        append_u32(glb, static_cast<std::uint32_t>(28 + json.size() + payload.size()));
        append_u32(glb, static_cast<std::uint32_t>(json.size()));
        append_u32(glb, 0x4e4f534a);
        glb += json;
        append_u32(glb, static_cast<std::uint32_t>(payload.size()));
        append_u32(glb, 0x004e4942);
        glb += payload;
        fixture.write("variant.vrm", glb);
        return prepare_model_source(fixture.root / "variant.vrm", fixture.root);
    };
    const auto rejected = [&](const Json& variant, std::string_view code) {
        const auto result = prepare(variant);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == code);
    };
    auto variant = document;
    variant["extensions"]["VRMC_vrm"]["specVersion"] = "0.0";
    rejected(variant, "model.unsupported_vrm_version");
    variant = document;
    variant["extensions"]["VRM"] = Json::object();
    rejected(variant, "model.unsupported_vrm_version");
    variant = document;
    variant["extensionsUsed"].push_back("VRMC_springBone_limit");
    const auto optional = prepare(variant);
    REQUIRE(optional);
    CHECK(std::ranges::any_of(optional.value().diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == "model.ignored_extension";
    }));
    variant["extensionsRequired"] = Json::array({"VRMC_springBone_limit"});
    rejected(variant, "model.unsupported_extension");
    variant = document;
    variant["nodes"][0]["scale"] = jsoncons::json::array({0, 1, 1});
    rejected(variant, "model.invalid_source");
    variant = document;
    variant["extensions"]["VRMC_vrm"]["humanoid"]["humanBones"].erase("hips");
    rejected(variant, "model.invalid_source");
    variant = document;
    variant["nodes"][2]["extensions"]["VRMC_node_constraint"] = jsoncons::json::object(
        {{"specVersion", "1.0"},
         {"constraint",
          jsoncons::json::object({{"rotation", jsoncons::json::object({{"source", 18}})}})}});
    rejected(variant, "model.invalid_source");
    variant = document;
    auto& spring = variant["extensions"]["VRMC_springBone"];
    const auto collider = spring["colliders"].at(0);
    const auto joint = spring["springs"][0]["joints"].at(0);
    for (unsigned i = 1; i < 65; ++i) {
        spring["colliders"].push_back(collider);
        spring["colliderGroups"][0]["colliders"].push_back(i);
    }
    for (unsigned i = 2; i < 64; ++i)
        spring["springs"][0]["joints"].push_back(joint);
    rejected(variant, "model.budget_exceeded");
}
