#include "noveltea/core/prepared_model_codec.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string_view>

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

TEST_CASE("Prepared model image headers reject malformed encoded textures", "[model]")
{
    constexpr char png[] = "\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52"
                           "\x00\x00\x00\x01\x00\x00\x00\x01\x08\x06\x00\x00\x00\x1f\x15\xc4\x89"
                           "\x00\x00\x00\x0d\x49\x44\x41\x54\x78\x9c\x63\xf8\xcf\xc0\xf0\x1f"
                           "\x00\x05\x00\x01\xff\x89\x99\x3d\x1d\x00\x00\x00\x00\x49\x45\x4e\x44"
                           "\xae\x42\x60\x82";
    const auto bytes = std::as_bytes(std::span(png, sizeof(png) - 1));
    const auto info = inspect_model_image_header(bytes, "image/png");
    REQUIRE(info);
    CHECK(info->width == 1);
    CHECK(info->height == 1);
    CHECK(info->has_alpha);
    CHECK_FALSE(inspect_model_image_header(bytes, "image/jpeg"));
    for (std::size_t length = 0; length < bytes.size(); ++length)
        CHECK_FALSE(inspect_model_image_header(bytes.first(length), "image/png"));
    auto model = triangle_model();
    model.images.push_back({"image/png", {bytes.begin(), bytes.end()}});
    const auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    REQUIRE(decode_prepared_model(encoded.value()).value() == model);
    auto corrupted = encoded.value();
    corrupted[corrupted.size() - 25] ^= std::byte{1};
    CHECK_FALSE(decode_prepared_model(corrupted));
    model.images[0].bytes[45] ^= std::byte{1};
    CHECK_FALSE(encode_prepared_model(model));
    constexpr std::array jpeg{std::byte{0xff}, std::byte{0xd8}, std::byte{0xff}, std::byte{0xd9}};
    CHECK_FALSE(inspect_model_image_header(jpeg, "image/jpeg"));
}
