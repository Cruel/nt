#include "model_preparation.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <bit>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace {
namespace fs = std::filesystem;
using namespace noveltea::authoring;
using namespace noveltea::core;
using Json = nlohmann::json;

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
        write("fixture.gltf", document.dump());
        return prepare_model_source(root / "fixture.gltf", root);
    }
};

Json basic()
{
    return Json::parse(R"({"asset":{"version":"2.0"},
      "scenes":[{"name":"One","nodes":[0]},{"name":"Two","nodes":[1]}],
      "nodes":[{"name":"Root"},{"name":"Other"}]})");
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
    source["scene"] = 2;
    CHECK_FALSE(fixture.prepare(source));
    source.erase("scene");
    source["scenes"] = Json::array();
    CHECK_FALSE(fixture.prepare(source));
}

TEST_CASE("Host model preparation hashes dependencies and normalizes triangle strips", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["mesh"] = 0;
    source["buffers"] = Json::parse(R"([{"uri":"data.bin","byteLength":48}])");
    source["bufferViews"] = Json::parse(R"([{"buffer":0,"byteLength":48}])");
    source["accessors"] = Json::parse(R"([{"bufferView":0,"componentType":5126,
      "count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}])");
    source["meshes"] = Json::parse(R"([{"primitives":[{"attributes":{"POSITION":0},"mode":5}]}])");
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
    source["accessors"] = Json::parse(R"([{"componentType":5126,
      "count":65537,"type":"VEC3","min":[0,0,0],"max":[0,0,0]}])");
    source["meshes"] = Json::parse(R"([{"primitives":[{"attributes":{"POSITION":0}}]}])");
    CHECK_FALSE(fixture.prepare(source));
    source["accessors"][0]["count"] = 3;
    source["meshes"][0]["primitives"][0]["mode"] = 1;
    CHECK_FALSE(fixture.prepare(source));
}

TEST_CASE("Sparse position accessors and triangle fans normalize to indexed triangles", "[model]")
{
    Fixture fixture;
    auto source = basic();
    source["nodes"][0]["mesh"] = 0;
    source["buffers"] = Json::parse(R"([{"uri":"sparse.bin","byteLength":52}])");
    source["bufferViews"] = Json::parse(R"([{"buffer":0,"byteLength":4},
        {"buffer":0,"byteOffset":4,"byteLength":48}])");
    source["accessors"] = Json::parse(R"([{"componentType":5126,"count":4,"type":"VEC3",
        "min":[0,0,0],"max":[1,1,0],"sparse":{"count":4,
        "indices":{"bufferView":0,"componentType":5121},"values":{"bufferView":1}}}])");
    source["meshes"] = Json::parse(R"([{"primitives":[{"attributes":{"POSITION":0},"mode":6}]}])");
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
    source["buffers"] = Json::parse(R"([{"uri":"clips.bin","byteLength":44}])");
    source["bufferViews"] = Json::parse(R"([{"buffer":0,"byteLength":8},
        {"buffer":0,"byteOffset":8,"byteLength":24}])");
    source["accessors"] = Json::parse(R"([{"bufferView":0,"componentType":5126,"count":2,
        "type":"SCALAR","min":[0],"max":[1]},
        {"bufferView":1,"componentType":5126,"count":2,"type":"VEC3"}])");
    source["animations"] = Json::parse(R"([{"name":"Open","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]},
        {"name":"Open","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":1,"path":"translation"}}]}])");
    const auto first = fixture.prepare(source);
    REQUIRE(first);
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
    CHECK(resolve_model_name(swapped.value().binding_source, {}, ModelBindingKind::Clip, 1, "Open")
              .value()
              .index == 0);
}
