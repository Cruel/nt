#include "noveltea/vrm/humanoid.hpp"
#include "noveltea/vrm/constraints.hpp"
#include "noveltea/vrm/spring_bones.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace noveltea;
using namespace noveltea::core;
using namespace noveltea::vrm;
using Catch::Approx;

namespace {
float rotation_error(Quaternion a, Quaternion b)
{
    const auto ma = *local_matrix(Transform{.rotation = a});
    const auto mb = *local_matrix(Transform{.rotation = b});
    // Compare transformed basis vectors: unlike acos(dot(q1,q2)), this
    // retains precision well below the required 0.1 degree tolerance.
    float max_error = 0;
    for (const auto v : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}}) {
        const auto x = transform_vector(ma, v);
        const auto y = transform_vector(mb, v);
        max_error = std::max(max_error, std::hypot(x.x - y.x, x.y - y.y, x.z - y.z));
    }
    return 2.f * std::asin(std::min(1.f, max_error / 2.f)) * 180.f / std::numbers::pi_v<float>;
}

PreparedModel rig_model(bool animation, float height, float scale, float axes)
{
    PreparedModel model;
    auto& rig = animation ? model.vrma.emplace().humanoid : model.vrm.emplace().humanoid;
    rig.rest_hips_height = height;
    const Transform root{.rotation = euler_yxz_degrees({0, axes, 0}),
                         .scale = {scale, scale, scale}};
    model.nodes.emplace_back();
    model.nodes[0].rest_trs = root;
    model.nodes[0].local = *local_matrix(root);
    std::vector<Mat4> world{model.nodes[0].local};
    std::vector<Mat4> orientations{*local_matrix(Transform{.rotation = root.rotation})};
    for (std::size_t i = 0; i < humanoid_bone_names.size(); ++i) {
        const auto name = humanoid_bone_names[i];
        if (!is_required_bone(name) && !(animation && name == "leftEye"))
            continue;
        auto parent_name = humanoid_bone_parents[i];
        while (!parent_name.empty() && !find_bone(rig, parent_name)) {
            const auto it = std::ranges::find(humanoid_bone_names, parent_name);
            parent_name = humanoid_bone_parents[it - humanoid_bone_names.begin()];
        }
        const auto parent = parent_name.empty() ? 0u : find_bone(rig, parent_name)->node;
        const float k = static_cast<float>(i);
        const auto orientation = euler_yxz_degrees({axes + k * 7, axes - k * 4, axes * 2 + k * 3});
        const auto matrix = *local_matrix(Transform{.rotation = orientation});
        const auto local =
            decompose_model_rest_matrix(multiply(*inverse_affine(orientations[parent]), matrix));
        REQUIRE(local);
        Vec3 p{0, height, 0};
        if (name == "spine")
            p.y *= 1.2f;
        if (name == "head" || name == "leftEye")
            p.y *= 1.6f;
        if (name.ends_with("UpperLeg"))
            p.y *= 0.9f;
        if (name.ends_with("LowerLeg"))
            p.y *= 0.5f;
        if (name.ends_with("Foot"))
            p.y *= 0.1f;
        if (name.ends_with("Leg") || name.ends_with("Foot"))
            p.x = name.starts_with("left") ? height * 0.15f : -height * 0.15f;
        if (name.ends_with("Arm") || name.ends_with("Hand")) {
            p.y *= 1.4f;
            p.x = height * (name.ends_with("UpperArm")   ? 0.25f
                            : name.ends_with("LowerArm") ? 0.55f
                                                         : 0.8f);
            if (name.starts_with("right"))
                p.x = -p.x;
        }
        Transform trs{.position = transform_point(*inverse_affine(world[parent]), p),
                      .rotation = local->rotation};
        const auto node = static_cast<std::uint32_t>(model.nodes.size());
        model.nodes[parent].children.push_back(node);
        model.nodes.emplace_back();
        model.nodes.back().rest_trs = trs;
        model.nodes.back().local = *local_matrix(trs);
        world.push_back(multiply(world[parent], model.nodes.back().local));
        orientations.push_back(matrix);
        rig.bones.emplace(name, PreparedHumanoidBone{node, trs.rotation, orientation});
    }
    return model;
}

std::vector<Mat4> rig_world(const PreparedModel& model,
                            std::span<const TransformOverride> overrides)
{
    std::vector<Mat4> world(model.nodes.size(), identity_matrix);
    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
        auto trs = *model.nodes[i].rest_trs;
        if (!overrides.empty()) {
            if (overrides[i].rotation)
                trs.rotation = *overrides[i].rotation;
            if (overrides[i].position)
                trs.position = *overrides[i].position;
        }
        world[i] = multiply(world[i], *local_matrix(trs));
        for (auto child : model.nodes[i].children)
            world[child] = world[i];
    }
    return world;
}
Quaternion world_delta(const Mat4& rest, const Mat4& animated)
{
    const auto r = *camera_world_pose(rest);
    const auto a = *camera_world_pose(animated);
    const auto rm = *local_matrix(Transform{.rotation = r.rotation});
    const auto am = *local_matrix(Transform{.rotation = a.rotation});
    return decompose_model_rest_matrix(multiply(am, *inverse_affine(rm)))->rotation;
}
} // namespace

TEST_CASE("VRMA transfers normalized world motion across artist axes and scale", "[vrm-core]")
{
    CHECK(humanoid_bone_names.size() == 55);
    CHECK(std::ranges::count_if(humanoid_bone_names, is_required_bone) == 15);
    CHECK(std::ranges::count_if(humanoid_bone_names, is_optional_bone) == 40);
    CHECK_FALSE(is_optional_bone("unknown"));
    auto source = rig_model(true, 1.0f, 0.8f, 17);
    auto target = rig_model(false, 1.6f, 1.3f, -33);
    const auto& src = source.vrma->humanoid;
    const auto& dst = target.vrm->humanoid;
    REQUIRE(has_positive_rest_scales(source, src));
    REQUIRE(has_positive_rest_scales(target, dst));
    CHECK(find_bone(src, "leftEye"));
    CHECK_FALSE(find_bone(dst, "leftEye"));
    std::vector<TransformOverride> sampled(source.nodes.size());
    for (const auto& [name, bone] : src.bones) {
        const float k = static_cast<float>(bone.node);
        sampled[bone.node].rotation = euler_yxz_degrees({k * 8, -k * 5, k * 3});
    }
    const auto sh = find_bone(src, "hips")->node;
    const auto dh = find_bone(dst, "hips")->node;
    const Vec3 movement{0.13f, -0.07f, 0.18f};
    const auto local_delta = transform_vector(*inverse_affine(source.nodes[0].local), movement);
    const auto p = source.nodes[sh].rest_trs->position;
    sampled[sh].position = Vec3{p.x + local_delta.x, p.y + local_delta.y, p.z + local_delta.z};
    const auto mapped = retarget(source, target, sampled);
    REQUIRE(mapped);
    REQUIRE(mapped->size() == target.nodes.size());
    CHECK_FALSE((*mapped)[0].rotation);
    const auto sr = rig_world(source, {}), tr = rig_world(target, {});
    const auto sa = rig_world(source, sampled), ta = rig_world(target, *mapped);
    for (auto name : required_humanoid_bones) {
        CAPTURE(name);
        const auto s = find_bone(src, name)->node, d = find_bone(dst, name)->node;
        CHECK(rotation_error(world_delta(sr[s], sa[s]), world_delta(tr[d], ta[d])) <= 0.1f);
    }
    for (int axis = 0; axis < 3; ++axis)
        CHECK(ta[dh][12 + axis] - tr[dh][12 + axis] ==
              Approx((sa[sh][12 + axis] - sr[sh][12 + axis]) * 1.6f).margin(1e-3));
    source.vrma->humanoid.rest_hips_height = 1e-4f;
    const auto fallback = retarget(source, target, sampled);
    REQUIRE(fallback);
    const auto fa = rig_world(target, *fallback);
    for (int axis = 0; axis < 3; ++axis)
        CHECK(fa[dh][12 + axis] - tr[dh][12 + axis] ==
              Approx(sa[sh][12 + axis] - sr[sh][12 + axis]).margin(1e-3));
    target.nodes[0].rest_trs->scale.x = -1;
    CHECK_FALSE(retarget(source, target, sampled));
}

TEST_CASE("VRM expression overrides combine before binary conversion", "[vrm-core]")
{
    PreparedVrm vrm;
    vrm.expressions["neutral"].override_blink = ModelExpressionOverride::Blend;
    vrm.expressions["happy"].override_blink = ModelExpressionOverride::Blend;
    auto& blink = vrm.expressions["blink"];
    blink.override_blink = ModelExpressionOverride::Block;
    blink.is_binary = true;
    blink.morph_binds.push_back({2, 3, 0.8f});
    blink.color_binds.push_back({1, ModelExpressionColor::RimColor, {1, 0, 0, 1}});
    blink.texture_binds.push_back({1, {2, 2}, {0.5f, 0}});
    auto result = evaluate_expressions(vrm, {{"neutral", 0.2f}, {"happy", 0.2f}, {"blink", 1}});
    CHECK(result.weights.at("blink") == 1);
    CHECK(result.weights.at("neutral") == Approx(0.2));
    CHECK(result.morphs.at({2, 3}) == Approx(0.8));
    REQUIRE(result.colors.size() == 1);
    CHECK(result.colors.front().bind == &blink.color_binds.front());
    REQUIRE(result.textures.size() == 1);
    CHECK(result.textures.front().weight == 1);
    result = evaluate_expressions(vrm, {{"neutral", 0.3f}, {"happy", 0.3f}, {"blink", 1}});
    CHECK(result.weights.at("blink") == 0);
    CHECK(result.morphs.empty());
    vrm.expressions["custom"].override_blink = ModelExpressionOverride::Block;
    result = evaluate_expressions(vrm, {{"custom", 0.001f}, {"blink", 1}});
    CHECK(result.weights.at("blink") == 0);
    // Per-Expression blinkPolicy overrides VRM overrideBlink.
    CHECK(blink_blocked(vrm, {{"custom", 1}}, CharacterExpressionBlinkPolicy::Inherit));
    CHECK_FALSE(blink_blocked(vrm, {{"custom", 1}}, CharacterExpressionBlinkPolicy::Allow));
    CHECK(blink_blocked(vrm, {}, CharacterExpressionBlinkPolicy::Block));
    CHECK(evaluate_expressions(vrm, {{"custom", 1}, {"blink", 1}},
                               CharacterExpressionBlinkPolicy::Allow)
              .weights.at("blink") == 1);
    vrm.expressions["calm"].override_blink = ModelExpressionOverride::None;
    CHECK(evaluate_expressions(vrm, {{"calm", 1}, {"blink", 1}},
                               CharacterExpressionBlinkPolicy::Block)
              .weights.at("blink") == 0);

    // Raw Models follow overrideMouth. Characters decide by mouthPolicy instead.
    PreparedVrm mouth;
    mouth.expressions["shock"].override_mouth = ModelExpressionOverride::Block;
    mouth.expressions["shock"].morph_binds.push_back({0, 0, 1});
    mouth.expressions["aa"].morph_binds = {{0, 0, .5f}, {0, 1, 1}};
    const vrm::ExpressionWeights desired{{"shock", 1}, {"aa", 1}};
    CHECK(evaluate_expressions(mouth, desired).morphs == ModelMorphPose{{{0, 0}, 1.f}});
    const auto character = evaluate_expressions(
        mouth, desired, CharacterExpressionBlinkPolicy::Inherit, true, {{"aa", .5f}});
    CHECK(character.morphs == ModelMorphPose{{{0, 0}, 1.5f}, {{0, 1}, 1.f}});
    CHECK(character.automatic_morphs == ModelMorphPose{{{0, 0}, .25f}, {{0, 1}, .5f}});
}

TEST_CASE("VRM lookAt uses normalized head axes and asymmetric ranges", "[vrm-core]")
{
    PreparedVrm vrm;
    vrm.humanoid.bones["head"] = {0, {}, {}};
    vrm.humanoid.bones["leftEye"] = {1, {}, {}};
    vrm.humanoid.bones["rightEye"] = {2, {}, {}};
    vrm.look_at.emplace();
    auto& look = *vrm.look_at;
    look.horizontal_outer = {45, 30};
    look.horizontal_inner = {90, 10};
    look.vertical_up = {45, 15};
    look.offset_from_head = {0, 1, 0};
    auto result = evaluate_look_at(vrm, identity_matrix, {}, {1, 1, 1});
    REQUIRE(result);
    CHECK(result->yaw_degrees == Approx(45));
    CHECK(result->pitch_degrees == Approx(0));
    CHECK(result->eye_rotations.at(1).y == Approx(euler_yxz_degrees({0, 30, 0}).y));
    CHECK(result->eye_rotations.at(2).y == Approx(euler_yxz_degrees({0, 5, 0}).y));
    look.type = ModelLookAtType::Expression;
    look.horizontal_outer = {30, 0.8f};
    look.vertical_up = {0, 0.6f};
    result = evaluate_look_at(vrm, identity_matrix, {}, {-1, 2, 1});
    REQUIRE(result);
    CHECK(result->expressions.at("lookRight") == Approx(0.8));
    CHECK(result->expressions.at("lookUp") == Approx(0.6));
    CHECK(result->expressions.at("lookLeft") == 0);
    look.vertical_down = {45, 0.4f};
    result = evaluate_look_at(vrm, identity_matrix, {}, {0, 0, 1});
    REQUIRE(result);
    CHECK(result->expressions.at("lookDown") == Approx(0.4f));
    CHECK(result->expressions.at("lookUp") == 0);

    // A head with arbitrary artist axes, animated in model space, is normalized
    // by its rest orientation. The offset still uses its full scaled matrix.
    const auto rest = euler_yxz_degrees({0, 30, 0});
    const auto animated = euler_yxz_degrees({0, 90, 0});
    vrm.humanoid.bones["head"].rest_world_orientation = rest;
    const auto head =
        *local_matrix(Transform{.position = {3, 4, 5}, .rotation = animated, .scale = {2, 3, 4}});
    const auto origin = transform_point(head, look.offset_from_head);
    const auto direction = transform_vector(
        *local_matrix(Transform{.rotation = euler_yxz_degrees({0, 60, 0})}), {1, 0, 1});
    result =
        evaluate_look_at(vrm, head, animated,
                         {origin.x + direction.x, origin.y + direction.y, origin.z + direction.z});
    REQUIRE(result);
    CHECK(result->yaw_degrees == Approx(45).margin(1e-4));
    CHECK(result->pitch_degrees == Approx(0).margin(1e-4));
    CHECK(result->expressions.at("lookLeft") == Approx(0.8f));

    // Additive eyeOffsetDeg applies before asymmetric RangeMap limits and clamps to [-60, 60].
    vrm.humanoid.bones["head"].rest_world_orientation = {};
    look.offset_from_head = {0, 0, 0};
    look.type = ModelLookAtType::Expression;
    look.horizontal_outer = {30, 1.0f};
    look.vertical_up = {20, 0.5f};
    look.vertical_down = {40, 0.8f};
    result = evaluate_look_at(vrm, identity_matrix, {}, {0, 0, 1}, {15, 20});
    REQUIRE(result);
    CHECK(result->yaw_degrees == Approx(15).margin(1e-4));
    CHECK(result->pitch_degrees == Approx(20).margin(1e-4));
    CHECK(result->expressions.at("lookLeft") == Approx(0.5f));
    CHECK(result->expressions.at("lookDown") == Approx(0.4f));
    result = evaluate_look_at(vrm, identity_matrix, {}, {0, 0, 1}, {120, -90});
    REQUIRE(result);
    CHECK(result->yaw_degrees == Approx(60).margin(1e-4));
    CHECK(result->pitch_degrees == Approx(-60).margin(1e-4));
    CHECK(result->expressions.at("lookLeft") == Approx(1.0f));
    CHECK(result->expressions.at("lookUp") == Approx(0.5f));
    CHECK_FALSE(evaluate_look_at(vrm, identity_matrix, {}, {0, 0, 1},
                                 {std::numeric_limits<float>::quiet_NaN(), 0}));
    look.type = ModelLookAtType::Bone;
    look.horizontal_outer = {45, 30};
    look.horizontal_inner = {90, 10};
    result = evaluate_look_at(vrm, identity_matrix, {}, {0, 0, 1}, {45, 0});
    REQUIRE(result);
    CHECK(result->eye_rotations.at(1).y == Approx(euler_yxz_degrees({0, 30, 0}).y));
    CHECK(result->eye_rotations.at(2).y == Approx(euler_yxz_degrees({0, 5, 0}).y));
}

TEST_CASE("VRM expression groups and all preset and material bind types are independent",
          "[vrm-core]")
{
    PreparedVrm vrm;
    ExpressionWeights weights;
    for (auto name : {"happy", "angry", "sad", "relaxed", "surprised", "neutral", "aa", "ih", "ou",
                      "ee", "oh", "blink", "blinkLeft", "blinkRight", "lookUp", "lookDown",
                      "lookLeft", "lookRight", "custom"}) {
        vrm.expressions[name];
        weights[name] = 0.5f;
    }
    auto& custom = vrm.expressions["custom"];
    for (auto color : {ModelExpressionColor::Color, ModelExpressionColor::EmissionColor,
                       ModelExpressionColor::ShadeColor, ModelExpressionColor::MatcapColor,
                       ModelExpressionColor::RimColor, ModelExpressionColor::OutlineColor})
        custom.color_binds.push_back({0, color, {1, 1, 1, 1}});
    auto result = evaluate_expressions(vrm, weights);
    CHECK(result.weights == weights);
    REQUIRE(result.colors.size() == 6);
    for (std::size_t i = 0; i < result.colors.size(); ++i) {
        CHECK(result.colors[i].bind == &custom.color_binds[i]);
        CHECK(result.colors[i].weight == 0.5f);
    }
    vrm.expressions["aa"].override_mouth = ModelExpressionOverride::Block;
    vrm.expressions["lookLeft"].override_look_at = ModelExpressionOverride::Block;
    vrm.expressions["happy"].override_mouth = ModelExpressionOverride::Blend;
    vrm.expressions["angry"].override_mouth = ModelExpressionOverride::Blend;
    vrm.expressions["sad"].override_look_at = ModelExpressionOverride::Blend;
    vrm.expressions["blink"].is_binary = true;
    custom.override_blink = ModelExpressionOverride::Block;
    result = evaluate_expressions(vrm, weights);
    CHECK(result.weights.at("blink") == 0);
    CHECK(result.weights.at("aa") == 0);
    CHECK(result.weights.at("oh") == 0);
    CHECK(result.weights.at("lookRight") == Approx(0.25f));
    CHECK(result.weights.at("lookLeft") == Approx(0.25f));
    custom.override_blink = ModelExpressionOverride::None;
    result = evaluate_expressions(vrm, weights);
    CHECK(result.weights.at("blink") == 1);
}

TEST_CASE("VRM material binds share expression arbitration and immutable slot bases", "[vrm-core]")
{
    PreparedModel model;
    auto& vrm = model.vrm.emplace();
    model.materials.resize(2);
    auto& material = model.materials[1];
    material.base_color = {.2f, .4f, .6f, .8f};
    material.emissive_factor = {0, .2f, .4f};
    material.base_color_texture = PreparedModelTextureSlot{0};
    material.base_color_texture->offset = {.1f, .2f};
    material.base_color_texture->scale = {2, 3};
    material.mtoon.emplace().shade_color = {.2f, .4f, .6f};
    auto& happy = vrm.expressions["happy"];
    happy.color_binds = {{1, ModelExpressionColor::Color, {.6f, .8f, .2f, .4f}},
                         {1, ModelExpressionColor::EmissionColor, {2, .6f, 0, 0}},
                         {1, ModelExpressionColor::ShadeColor, {.6f, .8f, .2f, 0}}};
    happy.texture_binds = {{1, {4, 5}, {.5f, .6f}}};
    auto& angry = vrm.expressions["angry"];
    angry.color_binds = {{1, ModelExpressionColor::Color, {0, 0, 1, 1}}};
    auto& blink = vrm.expressions["blink"];
    blink.is_binary = true;
    blink.texture_binds = {{1, {100, 100}, {10, 10}}};
    happy.override_blink = ModelExpressionOverride::Block;
    auto result = sample_expression_materials(
        model, evaluate_expressions(vrm, {{"happy", .5f}, {"angry", .25f}, {"blink", 1.f}}));
    REQUIRE(result);
    REQUIRE(result->size() == 1);
    const auto& sample = result->at(1);
    REQUIRE(sample.uv_transform);
    CHECK((*sample.uv_transform)[0] == Approx(.3f));
    CHECK((*sample.uv_transform)[1] == Approx(.4f));
    CHECK((*sample.uv_transform)[2] == Approx(3.f));
    CHECK((*sample.uv_transform)[3] == Approx(4.f));
    REQUIRE(sample.colors[0]);
    CHECK((*sample.colors[0])[0] == Approx(.35f));
    CHECK((*sample.colors[0])[1] == Approx(.5f));
    CHECK((*sample.colors[0])[2] == Approx(.5f));
    CHECK((*sample.colors[0])[3] == Approx(.65f));
    REQUIRE(sample.colors[1]);
    CHECK((*sample.colors[1])[0] == Approx(1.f));
    REQUIRE(sample.colors[2]);
    CHECK((*sample.colors[2])[0] == Approx(.4f));
    CHECK(material.base_color == std::array<float, 4>{.2f, .4f, .6f, .8f});
    REQUIRE(sample_expression_materials(model, evaluate_expressions(vrm, {}))->empty());
}

TEST_CASE("VRM rotation constraints order dependencies and re-evaluate affected visual poses",
          "[vrm-core]")
{
    PreparedModel model;
    model.nodes.resize(5);
    model.constraints = {
        {2, 1, ModelConstraintType::Rotation, ModelConstraintAxis::PositiveX, 0.5f},
        {1, 0, ModelConstraintType::Rotation, ModelConstraintAxis::PositiveX, 0.5f},
        {4, 3, ModelConstraintType::Rotation, ModelConstraintAxis::PositiveX, 0.5f}};
    std::vector<Transform> upstream(5);
    upstream[0].rotation = euler_yxz_degrees({0, 60, 0});
    upstream[3].rotation = euler_yxz_degrees({0, 20, 0});
    const auto authoritative = evaluate_constraints(model, upstream);
    REQUIRE(authoritative);
    CHECK(rotation_error((*authoritative)[1].rotation, euler_yxz_degrees({0, 30, 0})) <= 0.1f);
    CHECK(rotation_error((*authoritative)[2].rotation, euler_yxz_degrees({0, 15, 0})) <= 0.1f);
    auto visual = *authoritative;
    upstream[0].rotation = visual[0].rotation = euler_yxz_degrees({0, 100, 0});
    upstream[4].rotation = visual[4].rotation = euler_yxz_degrees({0, 80, 0});
    const std::array<std::uint32_t, 2> changed{0, 4};
    const auto result = reevaluate_visual_constraints(model, upstream, visual, changed);
    REQUIRE(result);
    CHECK(rotation_error((*result)[1].rotation, euler_yxz_degrees({0, 50, 0})) <= 0.1f);
    CHECK(rotation_error((*result)[2].rotation, euler_yxz_degrees({0, 25, 0})) <= 0.1f);
    CHECK((*result)[4].rotation == visual[4].rotation);
    model.constraints.push_back({0, 2});
    CHECK_FALSE(evaluate_constraints(model, upstream));
    CHECK_FALSE(reevaluate_visual_constraints(model, upstream, visual, changed));
}

TEST_CASE("VRM aim constraints depend on source ancestors and roll isolates twist", "[vrm-core]")
{
    PreparedModel model;
    model.nodes.resize(5);
    model.nodes[1].children = {2};
    std::vector<Transform> upstream(5);
    upstream[0].rotation = euler_yxz_degrees({0, 90, 0});
    upstream[2].position = {0, 0, 1};
    model.constraints = {{3, 2, ModelConstraintType::Aim, ModelConstraintAxis::PositiveZ, 1},
                         {1, 0, ModelConstraintType::Rotation, ModelConstraintAxis::PositiveX, 1},
                         {4, 0, ModelConstraintType::Roll, ModelConstraintAxis::PositiveY, 0.5f}};
    const auto pose = evaluate_constraints(model, upstream);
    REQUIRE(pose);
    CHECK(rotation_error((*pose)[3].rotation, euler_yxz_degrees({0, 90, 0})) <= 0.1f);
    CHECK(rotation_error((*pose)[4].rotation, euler_yxz_degrees({0, 45, 0})) <= 0.1f);
    model.constraints[0].node = 1;
    model.constraints.erase(model.constraints.begin() + 1);
    CHECK_FALSE(evaluate_constraints(model, upstream)); // Aims at its own descendant.
}

namespace {
PreparedModel spring_model()
{
    PreparedModel model;
    model.nodes.resize(4);
    model.nodes[0].children = {1, 3};
    model.nodes[1].children = {2};
    model.nodes[2].rest_trs = Transform{.position = {0, -0.3f, 0}};
    model.nodes[2].local = *local_matrix(*model.nodes[2].rest_trs);
    model.spring_bones.emplace();
    PreparedSpring spring;
    spring.joints = {{.node = 1, .hit_radius = 0.02f, .stiffness = 0, .drag_force = 0.5f},
                     {.node = 2}};
    model.spring_bones->springs.push_back(spring);
    return model;
}
std::vector<Transform> spring_pose()
{
    std::vector<Transform> pose(4);
    pose[2].position = {0, -0.3f, 0};
    return pose;
}
Vec3 tip(std::span<const Transform> pose, Transform root = {})
{
    return transform_point(multiply(multiply(multiply(*local_matrix(root), *local_matrix(pose[0])),
                                             *local_matrix(pose[1])),
                                    *local_matrix(pose[2])),
                           {});
}
float distance(Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
void attach_collider(PreparedModel& model, PreparedSpringCollider collider)
{
    model.spring_bones->colliders = {collider};
    model.spring_bones->collider_groups = {{.colliders = {0}}};
    model.spring_bones->springs[0].collider_groups = {0};
}
} // namespace

TEST_CASE("VRM spring time is fixed and paused state is retained", "[vrm-core]")
{
    auto model = spring_model();
    auto pose = spring_pose();
    pose[1].rotation = euler_yxz_degrees({0, 0, 35});
    SpringSimulation sim;
    REQUIRE(sim.reset(model, pose));
    const auto reset = sim.advance(model, pose, 0);
    REQUIRE(reset);
    CHECK(reset->substeps == 0);
    CHECK(distance(tip(reset->local_pose), tip(pose)) < 1e-6f);
    const auto moving = sim.advance(model, pose, 1. / 60, {1, 0, 0});
    REQUIRE(moving);
    CHECK(moving->substeps == 2);
    CHECK(distance(tip(moving->local_pose), tip(pose)) > 0.005f);
    auto unpaused = sim;
    for (int i = 0; i < 10; ++i) {
        const auto paused = sim.advance(model, pose, 0, {0, 10, 0});
        REQUIRE(paused);
        CHECK(paused->substeps == 0);
        CHECK(distance(tip(paused->local_pose), tip(moving->local_pose)) < 1e-6f);
    }
    const auto next = sim.advance(model, pose, 1. / 120, {1, 0, 0});
    const auto control = unpaused.advance(model, pose, 1. / 120, {1, 0, 0});
    REQUIRE(next);
    REQUIRE(control);
    CHECK(next->local_pose == control->local_pose);
    auto clamped = sim;
    const auto excess = sim.advance(model, pose, 0.5, {1, 0, 0});
    const auto capped = clamped.advance(model, pose, 0.05, {1, 0, 0});
    REQUIRE(excess);
    REQUIRE(capped);
    CHECK(excess->substeps == 6);
    CHECK(excess->local_pose == capped->local_pose);
    const auto zero_catchup = sim.advance(model, pose, 1. / 240);
    REQUIRE(zero_catchup);
    CHECK(zero_catchup->substeps == 0);
    pose[1].rotation = euler_yxz_degrees({30, 0, 0});
    Transform root{.position = {2.01f, 0, 0}};
    const auto teleported = sim.advance(model, pose, 1. / 60, {1, 0, 0}, root);
    REQUIRE(teleported);
    CHECK(teleported->reset);
    CHECK(teleported->substeps == 0);
    CHECK(teleported->local_pose == pose);
    auto paused_teleport = unpaused.advance(model, pose, 0, {}, root);
    REQUIRE(paused_teleport);
    CHECK(paused_teleport->reset);
    CHECK(paused_teleport->local_pose == pose);
    SpringSimulation fresh;
    REQUIRE(fresh.reset(model, pose, root));
    const auto first = sim.advance(model, pose, 1. / 120, {}, root);
    const auto expected = fresh.advance(model, pose, 1. / 120, {}, root);
    REQUIRE(first);
    REQUIRE(expected);
    CHECK(first->local_pose == expected->local_pose);
}

TEST_CASE("VRM spring colliders support all five shapes and world scale", "[vrm-core]")
{
    auto model = spring_model();
    const auto pose = spring_pose();
    PreparedSpringCollider collider{.node = 3, .offset = {0, -0.25f, 0}, .radius = 0.1f};
    SECTION("sphere") {}
    SECTION("capsule")
    {
        collider.type = ModelSpringColliderType::Capsule;
        collider.offset.x = -0.1f;
        collider.tail = {0.1f, -0.25f, 0};
    }
    SECTION("plane") { collider.type = ModelSpringColliderType::Plane; }
    SECTION("inside sphere")
    {
        collider.inside = true;
        collider.offset = {0.2f, -0.1f, 0};
        collider.radius = 0.18f;
    }
    SECTION("inside capsule")
    {
        collider.type = ModelSpringColliderType::Capsule;
        collider.inside = true;
        collider.offset = {0.15f, -0.1f, -0.1f};
        collider.tail = {0.15f, -0.1f, 0.1f};
        collider.radius = 0.18f;
    }
    attach_collider(model, collider);
    Vec3 original{};
    for (const float scale : {1.f, 2.f}) {
        const Transform root{.scale = {scale, scale, scale}};
        SpringSimulation sim;
        REQUIRE(sim.reset(model, pose, root));
        const auto result = sim.advance(model, pose, 1. / 120, {}, root);
        REQUIRE(result);
        const auto p = tip(result->local_pose, root);
        CHECK(distance(p, {}) == Approx(0.3f * scale).margin(1e-5));
        CHECK(distance(p, tip(pose, root)) > 0.01f * scale);
        const Vec3 unscaled{p.x / scale, p.y / scale, p.z / scale};
        if (scale == 1)
            original = unscaled;
        else
            CHECK(distance(unscaled, original) < 1e-5f);
        if (collider.type == ModelSpringColliderType::Plane) {
            CHECK(unscaled.y >= collider.offset.y + 0.02f - 1e-5f);
        } else {
            Vec3 closest = collider.offset;
            if (collider.type == ModelSpringColliderType::Capsule) {
                const Vec3 a = collider.offset, b = collider.tail;
                const Vec3 d{b.x - a.x, b.y - a.y, b.z - a.z};
                const float t = std::clamp(((unscaled.x - a.x) * d.x + (unscaled.y - a.y) * d.y +
                                            (unscaled.z - a.z) * d.z) /
                                               (d.x * d.x + d.y * d.y + d.z * d.z),
                                           0.f, 1.f);
                closest = {a.x + t * d.x, a.y + t * d.y, a.z + t * d.z};
            }
            if (collider.inside)
                CHECK(distance(unscaled, closest) <= collider.radius - 0.02f + 1e-4f);
            else
                CHECK(distance(unscaled, closest) >= collider.radius + 0.02f - 1e-4f);
        }
    }
}

TEST_CASE("VRM spring ticks interpolate animated colliders and center at 30 60 and 144 FPS",
          "[vrm-core]")
{
    auto model = spring_model();
    auto& spring = model.spring_bones->springs[0];
    spring.center = 0;
    spring.joints[0].stiffness = 1.2f;
    spring.joints[0].gravity_power = 0.2f;
    spring.joints[0].drag_force = 0.2f;
    attach_collider(model, {.node = 3, .offset = {0, -0.25f, 0}, .radius = 0.11f});
    const auto input = [](float t) {
        auto pose = spring_pose();
        const float angle = 2.f * std::numbers::pi_v<float> * t;
        pose[0].position = {0.04f * std::sin(angle), 0, 0};
        pose[0].rotation = euler_yxz_degrees({0, 20 * std::sin(angle), 10 * std::sin(angle)});
        pose[1].rotation = euler_yxz_degrees({0, 0, 8 * std::sin(angle)});
        pose[3].position = {0.08f * std::sin(angle), 0.02f * std::sin(angle),
                            0.04f * std::cos(angle)};
        Transform root{.position = {0.1f * t, 0.02f * std::sin(angle), 0}};
        return std::pair{pose, root};
    };
    std::vector<Vec3> reference;
    for (int fps : {30, 60, 144}) {
        SpringSimulation sim;
        const auto [initial, root] = input(0);
        REQUIRE(sim.reset(model, initial, root));
        int ticks = 0;
        float max_difference = 0;
        for (int i = 1; i <= fps * 2; ++i) {
            const auto [pose, world] = input(static_cast<float>(i) / fps);
            const auto frame = sim.advance(model, pose, 1. / fps, {0.05f, 0, 0.02f}, world);
            REQUIRE(frame);
            ticks += frame->substeps;
            if (i % (fps / 6) != 0)
                continue;
            const auto p = tip(frame->local_pose, world);
            if (fps == 30)
                reference.push_back(p);
            else
                max_difference =
                    std::max(max_difference, distance(p, reference[i / (fps / 6) - 1]));
        }
        CAPTURE(fps, max_difference);
        CHECK(ticks == 240);
        CHECK(max_difference <= 0.015f);
    }
}

TEST_CASE("VRM spring center transports inertia with no phantom velocity", "[vrm-core]")
{
    auto model = spring_model();
    model.spring_bones->springs[0].center = 0;
    const auto pose = spring_pose();
    SpringSimulation sim;
    REQUIRE(sim.reset(model, pose));
    const Transform root{.position = {0.25f, 0.1f, 0}, .rotation = euler_yxz_degrees({0, 0, 50})};
    const auto moved = sim.advance(model, pose, 1. / 60, {}, root);
    REQUIRE(moved);
    CHECK(distance(tip(moved->local_pose, root), tip(pose, root)) < 1e-5f);
    const auto windy = sim.advance(model, pose, 1. / 60, {1, 0, 0}, root);
    REQUIRE(windy);
    CHECK(tip(windy->local_pose, root).x > tip(moved->local_pose, root).x);
    REQUIRE(sim.reset(model, pose, root));
    const auto reset = sim.advance(model, pose, 0, {}, root);
    REQUIRE(reset);
    CHECK(distance(tip(reset->local_pose, root), tip(pose, root)) < 1e-5f);
}
