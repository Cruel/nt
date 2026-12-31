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
    // An earlier development V1 without the mandatory layout discriminator is rejected.
    corrupted.erase(corrupted.begin() + 8, corrupted.begin() + 12);
    REQUIRE_FALSE(decode_prepared_model(corrupted));
    corrupted = encoded.value();
    // Scene count cannot be allocated from an untrusted count.
    for (std::size_t i = 16; i < 20; ++i)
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

TEST_CASE("Prepared Model deformation geometry round trips and expands joint envelopes", "[model]")
{
    auto model = triangle_model();
    auto& mesh = model.meshes[0];
    mesh.morph_targets = {{"blink", 0.5f, PreparedModelBounds{{0, 0, 0}, {2, 0, 0}}}};
    auto& primitive = mesh.primitives[0];
    primitive.has_skin_weights = true;
    primitive.morph_deltas = {{{1, {2, 0, 0}, std::array<float, 3>{0, 1, 0}}}};
    primitive.mouth_mask = {0, 255, 64};
    model.skins = {{"skin", {{2, identity_matrix}}}};
    model.nodes[0].skin = 0;
    model.nodes[0].children = {2};
    model.nodes[0].joint_envelopes = {{0, {{0, 0, 0}, {1, 1, 0}}, {{0, {{0, 0, 0}, {2, 0, 0}}}}}};
    model.nodes.push_back({"joint", *local_matrix(Transform{.position = {5, 0, 0}}), {}, {}});
    const auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    const auto decoded = decode_prepared_model(encoded.value());
    REQUIRE(decoded);
    CHECK(decoded.value() == model);
    auto stale_layout = encoded.value();
    REQUIRE(stale_layout[11] == std::byte{'3'});
    stale_layout[11] = std::byte{'2'};
    CHECK_FALSE(prepared_model_has_current_layout(stale_layout));
    CHECK_FALSE(decode_prepared_model(stale_layout));
    for (const auto& mask : {std::vector<std::uint8_t>{255}, std::vector<std::uint8_t>(3)}) {
        auto invalid = model;
        invalid.meshes[0].primitives[0].mouth_mask = mask;
        CHECK_FALSE(encode_prepared_model(invalid));
    }
    auto unmorphed = triangle_model();
    unmorphed.meshes[0].primitives[0].mouth_mask = {0, 255, 64};
    CHECK_FALSE(encode_prepared_model(unmorphed));
    const auto geometry = prepared_model_geometry_bounds(model);
    const PreparedModelStaticOccurrence occurrence{.scene = 0};
    const auto rest = evaluate_static_model_pose(model, geometry, occurrence, identity_matrix);
    REQUIRE(rest);
    CHECK(rest.value().world_bounds == PreparedModelBounds{{5, 0, 0}, {7, 1, 0}});
    const auto negative = evaluate_model_pose(model, geometry, occurrence, identity_matrix, {}, {},
                                              {}, {}, {}, {{{0, 0}, -1}});
    REQUIRE(negative);
    CHECK(negative.value().world_bounds == PreparedModelBounds{{3, 0, 0}, {6, 1, 0}});
    auto broken = model;
    broken.meshes[0].primitives[0].vertices[0].joints[0] = 1;
    CHECK_FALSE(encode_prepared_model(broken));
    broken = model;
    broken.meshes[0].primitives[0].vertices[0].weights[0] = 0.5f;
    CHECK_FALSE(encode_prepared_model(broken));
    broken = model;
    broken.meshes[0].primitives[0].morph_deltas[0][0].vertex = 3;
    CHECK_FALSE(encode_prepared_model(broken));
    broken = model;
    broken.skins[0].joints[0].inverse_bind[0] = 0;
    CHECK_FALSE(encode_prepared_model(broken));
    broken = model;
    broken.nodes[0].joint_envelopes.clear();
    CHECK_FALSE(encode_prepared_model(broken));
    broken = model;
    broken.nodes[0].joint_envelopes[0].rest.max[0] = 0.25f;
    CHECK_FALSE(encode_prepared_model(broken));
    broken = model;
    broken.nodes[0].joint_envelopes[0].morph_deltas.clear();
    CHECK_FALSE(encode_prepared_model(broken));
    broken = model;
    broken.meshes[0].morph_targets[0].position_deltas.reset();
    CHECK_FALSE(encode_prepared_model(broken));
}

TEST_CASE("Prepared Model scalar morph clips validate exact framing and node target bounds",
          "[model]")
{
    auto model = triangle_model();
    model.meshes[0].morph_targets = {{"blink"}, {"aa"}};
    model.meshes[0].primitives[0].morph_deltas.resize(2);
    const std::vector<ModelMorphTrack> tracks{
        {0, 0, ModelMorphInterpolation::Step, {{0, 0}, {1, 1}}},
        {0, 1, ModelMorphInterpolation::CubicSpline, {{0, 0, 0, 2}, {1, 1, -2, 0}}}};
    const auto clip = encode_morph_only_model_clip(model.nodes.size(), tracks);
    REQUIRE(clip);
    const auto sections = inspect_model_clip(*clip, model.nodes.size(), &model);
    REQUIRE(sections);
    CHECK(sections->animation.empty());
    CHECK(sections->duration == 1);
    CHECK(decode_model_morph_tracks(*sections).value() == tracks);
    for (std::size_t n = 0; n < clip->size(); ++n)
        CHECK_FALSE(inspect_model_clip(std::span(*clip).first(n), model.nodes.size()));
    auto bad = *clip;
    bad.push_back(std::byte{0});
    CHECK_FALSE(inspect_model_clip(bad, model.nodes.size()));
    model.clips = {*clip};
    auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    REQUIRE(decode_prepared_model(encoded.value()));
    CHECK(decode_model_morph_catalog(model).value()[0] == tracks);
    model.meshes[0].morph_targets.pop_back();
    model.meshes[0].primitives[0].morph_deltas.pop_back();
    CHECK_FALSE(encode_prepared_model(model));
    auto duplicate = tracks;
    duplicate[1].target = 0;
    CHECK_FALSE(encode_morph_only_model_clip(model.nodes.size(), duplicate));
    duplicate = tracks;
    duplicate[1].keys[1].time = 0;
    CHECK_FALSE(encode_morph_only_model_clip(model.nodes.size(), duplicate));
}

TEST_CASE("Prepared morph defaults are independent for nodes sharing immutable geometry", "[model]")
{
    auto model = triangle_model();
    model.meshes[0].morph_targets = {{"blink", .5f}};
    model.meshes[0].primitives[0].morph_deltas.resize(1);
    model.nodes[1].morph_weights = {.25f};
    CHECK(prepared_model_morph_defaults(model, {.scene = 0}).value().at({0, 0}) == .5f);
    CHECK(prepared_model_morph_defaults(model, {.scene = 1}).value().at({1, 0}) == .25f);
    model.scenes.push_back({"both", {0, 1}});
    const auto defaults = prepared_model_morph_defaults(model, {.scene = 2});
    REQUIRE(defaults);
    CHECK(*defaults == ModelMorphPose{{{0, 0}, .5f}, {{1, 0}, .25f}});
    model.nodes[0].morph_weights = {8};
    model.nodes[1].morph_weights = {5};
    CHECK(prepared_model_morph_defaults(model, {.scene = 2}).value().at({0, 0}) == 4);
    CHECK(prepared_model_morph_defaults(model, {.scene = 2}).value().at({1, 0}) == 4);
}

TEST_CASE("Prepared Model V1 preserves PBR texture channels and tangent handedness", "[model]")
{
    auto model = triangle_model();
    model.meshes[0].primitives[0].vertices[0].tangent = {0, 1, 0, -1};
    model.meshes[0].primitives[0].material = 0;
    model.images.push_back({"image/png", 1, 1});
    PreparedModelMaterial material;
    material.name = "PBR";
    material.metallic_factor = 0.25f;
    material.roughness_factor = 0.75f;
    material.normal_scale = 2;
    material.occlusion_strength = 0.5f;
    material.emissive_factor = {2, 1, 0};
    material.alpha_mode = ModelAlphaMode::Mask;
    material.double_sided = true;
    for (auto channel : model_texture_channels)
        material.texture(channel) = PreparedModelTextureSlot{.image = 0, .rotation = 0.25f};
    model.materials.push_back(material);
    const auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    REQUIRE(decode_prepared_model(encoded.value()).value() == model);
    auto old = encoded.value();
    old[8] = std::byte{0x4e};
    old[9] = std::byte{0x54};
    old[10] = std::byte{0x52};
    old[11] = std::byte{0x53};
    CHECK_FALSE(decode_prepared_model(old));
    model.materials[0].normal_texture->image = 1;
    CHECK_FALSE(encode_prepared_model(model));
    model.materials[0] = material;
    model.materials[0].unlit = true;
    const auto unlit = encode_prepared_model(model);
    REQUIRE(unlit);
    CHECK(decode_prepared_model(unlit.value()).value() == model);
    model.meshes[0].primitives[0].vertices[0].tangent[3] = 0;
    CHECK_FALSE(encode_prepared_model(model));
}

TEST_CASE("Prepared Model preserves signed rest TRS and rejects inconsistent metadata", "[model]")
{
    auto model = triangle_model();
    model.nodes[0].rest_trs = Transform{.position = {1, 2, 3}, .scale = {2, -3, 4}};
    model.nodes[0].local = *local_matrix(*model.nodes[0].rest_trs);
    const auto bytes = encode_prepared_model(model);
    REQUIRE(bytes);
    const auto decoded = decode_prepared_model(bytes.value());
    REQUIRE(decoded);
    CHECK(decoded.value() == model);
    model.nodes[0].rest_trs->scale.x = 9;
    CHECK_FALSE(encode_prepared_model(model));
}

TEST_CASE("Static Model poses compose world bounds and mirrored winding once", "[model]")
{
    auto model = triangle_model();
    model.nodes[0].local = *local_matrix(Transform{.position = {3, 0, 0}});
    model.nodes[0].children = {2};
    model.nodes.push_back({"child", *local_matrix(Transform{.position = {0, 2, 0}}), 0, {}});
    const auto bounds = prepared_model_geometry_bounds(model);
    const auto stage = *local_matrix(Transform{.position = {10, 0, 0}, .scale = {-2, 1, 1}});
    PreparedModelStaticOccurrence occurrence{.scene = 0};
    const auto pose = evaluate_static_model_pose(model, bounds, occurrence, stage);
    REQUIRE(pose);
    REQUIRE(pose.value().nodes.size() == 2);
    CHECK(pose.value().nodes[0].node == 0);
    CHECK(pose.value().nodes[1].node == 2);
    CHECK(pose.value().nodes[0].mirrored);
    CHECK(pose.value().nodes[1].mirrored);
    CHECK(pose.value().world_bounds == PreparedModelBounds{{2, 0, 0}, {4, 3, 0}});
    occurrence.stage_owned_root = true;
    const auto promoted = evaluate_static_model_pose(model, bounds, occurrence, stage);
    REQUIRE(promoted);
    CHECK(promoted.value().nodes[0].world == stage);
    CHECK(promoted.value().world_bounds == PreparedModelBounds{{8, 0, 0}, {10, 3, 0}});
    occurrence.local_overrides = {{2, {.position = noveltea::Vec3{0, 4, 0}}}};
    const auto overridden = evaluate_static_model_pose(model, bounds, occurrence, stage);
    REQUIRE(overridden);
    CHECK(overridden.value().world_bounds == PreparedModelBounds{{8, 0, 0}, {10, 5, 0}});
    occurrence.local_overrides = {{0, {.position = noveltea::Vec3{}}}};
    CHECK(evaluate_static_model_pose(model, bounds, occurrence, stage).error().code ==
          "model.stage_owned_root_override");
}

TEST_CASE("Static Model pose admission rejects cross-scene and overlapping roots", "[model]")
{
    auto model = triangle_model();
    model.nodes[0].children = {2};
    model.nodes.push_back({"sheared", identity_matrix, 0, {}});
    model.nodes[2].local[4] = 0.5f;
    const auto bounds = prepared_model_geometry_bounds(model);
    PreparedModelStaticOccurrence occurrence{.scene = 0};
    REQUIRE(evaluate_static_model_pose(model, bounds, occurrence, identity_matrix));
    occurrence.roots = std::vector<std::uint32_t>{1};
    CHECK(evaluate_static_model_pose(model, bounds, occurrence, identity_matrix).error().code ==
          "model.roots_invalid");
    occurrence.roots = std::vector<std::uint32_t>{0, 2};
    CHECK(evaluate_static_model_pose(model, bounds, occurrence, identity_matrix).error().code ==
          "model.roots_overlap");
    occurrence.roots = std::vector<std::uint32_t>{2};
    REQUIRE(evaluate_static_model_pose(model, bounds, occurrence, identity_matrix));
    occurrence.stage_owned_root = true;
    CHECK(evaluate_static_model_pose(model, bounds, occurrence, identity_matrix).error().code ==
          "model.stage_owned_root_matrix");
    occurrence.stage_owned_root = false;
    occurrence.local_overrides = {{2, {.position = noveltea::Vec3{}}}};
    CHECK(evaluate_static_model_pose(model, bounds, occurrence, identity_matrix).error().code ==
          "model.node_override_matrix");
    occurrence.local_overrides = {{0, {.position = noveltea::Vec3{}}}};
    CHECK(evaluate_static_model_pose(model, bounds, occurrence, identity_matrix).error().code ==
          "model.node_override_outside_roots");
}

TEST_CASE("Model matrix decomposition retains reflected matrices and rejects shear", "[model]")
{
    const auto original = *local_matrix(Transform{
        .position = {4, 5, 6}, .rotation = euler_yxz_degrees({20, 40, 60}), .scale = {2, -3, 4}});
    const auto rest = decompose_model_rest_matrix(original);
    REQUIRE(rest);
    const auto recomposed = local_matrix(*rest);
    REQUIRE(recomposed);
    for (std::size_t i = 0; i < original.size(); ++i)
        CHECK(std::abs(original[i] - (*recomposed)[i]) < 1e-5);
    auto shear = identity_matrix;
    shear[4] = 0.5f;
    CHECK_FALSE(decompose_model_rest_matrix(shear));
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
    model.images.push_back({"image/png", 1, 1});
    const auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    REQUIRE(decode_prepared_model(encoded.value()).value() == model);
    auto corrupted = encoded.value();
    corrupted[corrupted.size() - 4] ^= std::byte{1};
    CHECK_FALSE(decode_prepared_model(corrupted));
    // V1 has only one shape. The former length-prefixed raster is invalid.
    auto inline_image = encoded.value();
    inline_image.resize(inline_image.size() - 8);
    REQUIRE(bytes.size() < 256);
    inline_image.insert(inline_image.end(),
                        {std::byte(bytes.size()), std::byte{}, std::byte{}, std::byte{}});
    inline_image.insert(inline_image.end(), bytes.begin(), bytes.end());
    CHECK_FALSE(decode_prepared_model(inline_image));
    model.images[0].width = 0;
    CHECK_FALSE(encode_prepared_model(model));
    constexpr std::array jpeg{std::byte{0xff}, std::byte{0xd8}, std::byte{0xff}, std::byte{0xd9}};
    CHECK_FALSE(inspect_model_image_header(jpeg, "image/jpeg"));
}
