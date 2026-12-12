#include "noveltea/core/prepared_model_codec.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>

using namespace noveltea::core;

namespace {
PreparedModel triangle_model()
{
    PreparedModel model;
    model.scenes = {{"first", {0}}, {"second", {1}}};
    model.nodes = {{"triangle", identity_matrix, 0, {}}, {"other", identity_matrix, 0, {}}};
    PreparedModelPrimitive triangle;
    triangle.vertices.resize(3);
    triangle.vertices[1].position = {1, 0, 0};
    triangle.vertices[2].position = {0, 1, 0};
    triangle.indices = {0, 1, 2};
    model.meshes = {{{triangle}}};
    return model;
}
} // namespace

TEST_CASE("Prepared models round trip multiple scenes without a default", "[model]")
{
    const auto model = triangle_model();
    const auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    const auto decoded = decode_prepared_model(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value() == model);
    REQUIRE(prepared_model_mesh_bounds(decoded.value().meshes[0]) ==
            PreparedModelBounds{{0, 0, 0}, {1, 1, 0}});
    for (std::size_t length = 0; length < encoded.value().size(); ++length)
        REQUIRE_FALSE(decode_prepared_model(std::span(encoded.value()).first(length)));
    auto corrupted = encoded.value();
    corrupted.push_back(std::byte{0});
    REQUIRE_FALSE(decode_prepared_model(corrupted));
    corrupted = encoded.value();
    corrupted[4] = std::byte{2};
    REQUIRE_FALSE(decode_prepared_model(corrupted));
    corrupted = encoded.value();
    // Scene count cannot be allocated from an untrusted count.
    for (std::size_t i = 12; i < 16; ++i)
        corrupted[i] = std::byte{0xff};
    REQUIRE_FALSE(decode_prepared_model(corrupted));
}

TEST_CASE("Prepared model validation rejects invalid geometry and scene topology", "[model]")
{
    auto model = triangle_model();
    model.meshes[0].primitives[0].indices[2] = 3;
    REQUIRE_FALSE(encode_prepared_model(model));
    model = triangle_model();
    model.meshes[0].primitives[0].vertices[0].position[0] = std::numeric_limits<float>::infinity();
    REQUIRE_FALSE(encode_prepared_model(model));
    model = triangle_model();
    model.nodes[0].children = {1};
    model.nodes[1].children = {0};
    REQUIRE_FALSE(encode_prepared_model(model));
    model = triangle_model();
    model.default_scene = 2;
    REQUIRE_FALSE(encode_prepared_model(model));
    model = triangle_model();
    model.scenes.clear();
    REQUIRE_FALSE(encode_prepared_model(model));
    model = triangle_model();
    model.meshes[0].primitives[0].vertices.resize(model_limits::primitive_vertices + 1);
    REQUIRE_FALSE(encode_prepared_model(model));
}
