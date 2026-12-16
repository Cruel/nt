#include <noveltea/core/model_playback_catalog.hpp>
#include <noveltea/core/model_ik_evaluator.hpp>
#include <noveltea/core/prepared_model_codec.hpp>
#include "model_ozz_conversion.hpp"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>

namespace {
using namespace noveltea::authoring;
using namespace noveltea::core;

TEST_CASE("Ozz two-bone IK reaches model-space targets with finite local corrections",
          "[model-ozz]")
{
    const auto evaluate = default_model_ik_evaluator();
    REQUIRE(evaluate.two_bone);
    ModelTwoBoneIkInput input{identity_matrix, identity_matrix, identity_matrix, {1, 1, 0}};
    input.mid[12] = 1;
    input.end[12] = 2;
    auto result = evaluate.two_bone(input);
    REQUIRE(result);
    REQUIRE(result->reached);
    const auto start = local_matrix({.rotation = result->start});
    const auto mid = local_matrix({.position = {1, 0, 0}, .rotation = result->mid});
    REQUIRE(start);
    REQUIRE(mid);
    const auto tip = transform_point(multiply(*start, *mid), {1, 0, 0});
    REQUIRE(std::abs(tip.x - 1) < .002f);
    REQUIRE(std::abs(tip.y - 1) < .002f);
    REQUIRE(std::abs(tip.z) < .002f);

    input.weight = 0;
    result = evaluate.two_bone(input);
    REQUIRE(result);
    REQUIRE(result->start == Quaternion{});
    REQUIRE(result->mid == Quaternion{});
    input.weight = 1;
    input.target = {10, 0, 0};
    input.pole = {1, 0, 0};
    input.soften = .5f;
    input.twist_angle_deg = 25;
    result = evaluate.two_bone(input);
    REQUIRE(result);
    REQUIRE_FALSE(result->reached);
    REQUIRE(local_matrix({.rotation = result->start}));
    REQUIRE(local_matrix({.rotation = result->mid}));
    input.mid = input.start;
    result = evaluate.two_bone(input);
    REQUIRE(result);
    REQUIRE_FALSE(result->reached);
    REQUIRE(result->start == Quaternion{});
    REQUIRE(result->mid == Quaternion{});
    input.weight = 2;
    REQUIRE_FALSE(evaluate.two_bone(input));
}

TEST_CASE("Ozz aim distributes bounded yaw across chest, neck and head", "[model-ozz]")
{
    const auto evaluate = default_model_ik_evaluator();
    REQUIRE(evaluate.aim);
    ModelAimInput input{};
    input.target = {10, 0, 0};
    for (auto& joint : input.joints)
        joint = ModelAimJoint{
            .joint = identity_matrix, .weight = .5f, .max_yaw_deg = 20, .max_pitch_deg = 10};
    const auto result = evaluate.aim(input);
    REQUIRE(result);
    Mat4 composed = identity_matrix;
    for (const auto& correction : *result) {
        REQUIRE(correction);
        const auto rotation = local_matrix({.rotation = *correction});
        REQUIRE(rotation);
        const auto forward = transform_vector(*rotation, {0, 0, 1});
        REQUIRE(std::abs(std::atan2(forward.x, forward.z) - .1745329f) < .002f);
        composed = multiply(composed, *rotation);
    }
    const auto forward = transform_vector(composed, {0, 0, 1});
    REQUIRE(std::abs(std::atan2(forward.x, forward.z) - .5235988f) < .002f);
    input.target = {};
    const auto neutral = evaluate.aim(input);
    REQUIRE(neutral);
    for (const auto& correction : *neutral)
        REQUIRE(correction == Quaternion{});
    input.joints[0]->max_pitch_deg = 91;
    REQUIRE_FALSE(evaluate.aim(input));
}

TEST_CASE("Prepared Ozz clips reject malformed inner archives before sampling", "[model-ozz]")
{
    ModelClipMetadata clip{"lid",
                           1,
                           {{0,
                             ModelChannelPath::Translation,
                             ModelInterpolation::Linear,
                             {0, 1},
                             {0, 0, 0, 1, 0, 0}}}};
    auto result = convert_model_clip(clip, 1);
    REQUIRE(result);
    const auto& bytes = result.value();
    auto pose = sample_model_clip(bytes, 1, 0.5f);
    REQUIRE(pose);
    REQUIRE(std::abs(pose->front().position->x - .5f) < .001f);
    REQUIRE_FALSE(pose->front().rotation);
    REQUIRE_FALSE(pose->front().scale);
    // Reusing an Ozz SamplingJob context must handle loop wrap, backwards
    // seeking and replacement of the caller's archive, not just forward ticks.
    auto evaluator = default_model_clip_evaluator();
    auto changed_archive = bytes;
    for (float t : {0.f, .9f, 1.f, 0.f, .5f, .1f, .8f})
        CHECK(evaluator(changed_archive, 1, t) == sample_model_clip(bytes, 1, t));
    changed_archive[0] = std::byte{0};
    CHECK_FALSE(evaluator(changed_archive, 1, .5f));
    changed_archive = bytes;
    CHECK(evaluator(changed_archive, 1, .5f) == pose);
    for (size_t length = 0; length < bytes.size(); ++length)
        REQUIRE_FALSE(sample_model_clip(std::span(bytes).first(length), 1, 0));
    PreparedModel model;
    model.scenes = {{"scene", {0}}};
    model.nodes.resize(1);
    model.clips.push_back(bytes);
    auto framed = encode_prepared_model(model);
    REQUIRE(framed);
    REQUIRE(decode_prepared_model(framed.value()).value() == model);
    // Humanoid metadata follows the clip payload in the prepared V1 layout.
    // Locate the exact framed payload rather than assuming it ends the file.
    const auto clip_start =
        std::search(framed.value().begin(), framed.value().end(), bytes.begin(), bytes.end());
    REQUIRE(clip_start != framed.value().end());
    const auto clip_offset = static_cast<std::size_t>(clip_start - framed.value().begin());
    auto corrupt = bytes;
    corrupt.push_back(std::byte{});
    REQUIRE_FALSE(sample_model_clip(corrupt, 1, 0));
    // Leave outer section sizes untouched. A one-joint skeleton occupies 192 bytes
    // including padding and starts after the header and padded channel mask.
    constexpr size_t skeleton = 20;
    constexpr size_t animation = skeleton + 192;
    for (auto offset :
         {skeleton, skeleton + 14, skeleton + 18, skeleton + 22, skeleton + 26, animation,
          animation + 15, animation + 23, animation + 31, animation + 35, animation + 39,
          animation + 51, animation + 67, animation + 75, animation + 83}) {
        CAPTURE(offset);
        corrupt = bytes;
        corrupt[offset] = std::byte{0xff};
        auto artifact = framed.value();
        artifact[clip_offset + offset] = std::byte{0xff};
        REQUIRE_FALSE(decode_prepared_model(artifact));
        REQUIRE_FALSE(sample_model_clip(corrupt, 1, 0));
    }
}

TEST_CASE("Ozz conversion preserves stepped, cubic and uneven rotation spans", "[model-ozz]")
{
    ModelClipMetadata clip{
        "hinge",
        2,
        {{0,
          ModelChannelPath::Translation,
          ModelInterpolation::Step,
          {0, .25f, 1.5f},
          {0, 0, 0, 1, 0, 0, -1, 0, 0}},
         {0,
          ModelChannelPath::Rotation,
          ModelInterpolation::Linear,
          {0, .25f, 2},
          {0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1}},
         {1,
          ModelChannelPath::Scale,
          ModelInterpolation::CubicSpline,
          {0, 1, 2},
          {0, 0, 0, 1, 1, 1, 4, 0, 0, -4, 0, 0, 1, 1, 1, 2, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0}}}};
    auto result = convert_model_clip(clip, 2);
    if (!result)
        FAIL(result.error());
    auto at = [&](float t) { return sample_model_clip(result.value(), 2, t).value(); };
    for (float key : {.25f, 1.5f}) {
        CHECK(std::abs(at(key - .0001f)[0].position->x - (key == .25f ? 0 : 1)) <= .0001f);
        for (float t : {key, key + .0001f})
            CHECK(std::abs(at(t)[0].position->x - (key == .25f ? 1 : -1)) <= .0001f);
    }
    CHECK(std::abs(at(.5f)[1].scale->x - 2) < .001);
    CHECK(std::abs(at(1.f + 1.f / 3)[1].scale->x - (1 + 8. / 27)) < .001);
    for (int i = 1; i <= 16; ++i) {
        float u = i / 17.f;
        for (float t : {u * .25f, 2 - u * 1.75f}) {
            auto q = *at(t)[0].rotation;
            CHECK(std::abs(2 * std::atan2(q.z, q.w) - u * 3.14159265) < .001746);
        }
    }
    CHECK_FALSE(at(1)[1].position);
    CHECK_FALSE(at(1)[0].scale);
    clip.channels[0].values[3] = 10000.25f;
    const auto corrected = convert_model_clip(clip, 2);
    REQUIRE(corrected);
    for (float t : {.25f, .25f + .0001f, 1.f, 1.5f - .0001f}) {
        const auto pose = sample_model_clip(corrected.value(), 2, t);
        REQUIRE(pose);
        REQUIRE((*pose)[0].position);
        CHECK(std::abs((*pose)[0].position->x - 10000.25f) <= .0001f);
    }
    clip.channels[0].values[3] = 70000.f;
    auto impossible = convert_model_clip(clip, 2);
    REQUIRE_FALSE(impossible);
    CHECK(impossible.error().find("fidelity") != std::string::npos);
}

TEST_CASE("Ozz samples a multi-scene asset with more than 512 total nodes", "[model-ozz]")
{
    constexpr std::uint32_t nodes = 601, animated = 600;
    ModelClipMetadata clip{"door",
                           1,
                           {{animated,
                             ModelChannelPath::Translation,
                             ModelInterpolation::Linear,
                             {0, 1},
                             {0, 0, 0, 1, 0, 0}}}};
    auto converted = convert_model_clip(clip, nodes);
    REQUIRE(converted);
    PreparedModel model;
    model.nodes.resize(nodes);
    model.scenes = {{"first", {}}, {"second", {}}};
    for (std::uint32_t i = 0; i < nodes; ++i)
        model.scenes[i < 300 ? 0 : 1].roots.push_back(i);
    model.clips.push_back(converted.value());
    auto encoded = encode_prepared_model(model);
    REQUIRE(encoded);
    REQUIRE(decode_prepared_model(encoded.value()));
    const auto pose = sample_model_clip(converted.value(), nodes, .5f);
    REQUIRE(pose);
    REQUIRE((*pose)[animated].position);
    CHECK(std::abs((*pose)[animated].position->x - .5f) < .001f);
    CHECK_FALSE(pose->front().position);
    CHECK_FALSE(convert_model_clip(clip, model_limits::asset_nodes + 1));
}
} // namespace

TEST_CASE("Mixed Prepared Model clip retains exact scalar morph curves", "[model-ozz]")
{
    ModelClipMetadata clip{"mixed",
                           2,
                           {{0,
                             ModelChannelPath::Translation,
                             ModelInterpolation::Linear,
                             {0, 1},
                             {0, 0, 0, 1, 0, 0}}}};
    clip.morph_tracks = {
        {0, 0, ModelMorphInterpolation::Step, {{0, 0}, {.25f, 1}, {2, 0}}},
        {0, 1, ModelMorphInterpolation::Linear, {{0, 0}, {2, 1}}},
        {0, 2, ModelMorphInterpolation::CubicSpline, {{0, 0, 0, 2}, {2, 1, -2, 0}}}};
    auto encoded = convert_model_clip(clip, 1);
    REQUIRE(encoded);
    auto sections = inspect_model_clip(encoded.value(), 1);
    REQUIRE(sections);
    CHECK_FALSE(sections->animation.empty());
    CHECK(sections->duration == 2);
    CHECK(decode_model_morph_tracks(*sections).value() == clip.morph_tracks);
    auto sample = sample_model_clip(encoded.value(), 1, .5f);
    REQUIRE(sample);
    REQUIRE(sample->front().position);
    CHECK(std::abs(sample->front().position->x - .5f) < .001f);
}

TEST_CASE("Disjoint Ozz writers preserve each other and respect occurrence locks", "[model-ozz]")
{
    PreparedModel model;
    model.nodes.resize(2);
    model.nodes[0].children = {1};
    model.nodes[1].local[4] = .5f;
    model.scenes = {{"world", {0}}};
    ModelClipMetadata move{"move",
                           1,
                           {{0,
                             ModelChannelPath::Translation,
                             ModelInterpolation::Linear,
                             {0, 1},
                             {0, 0, 0, 1, 0, 0}}}};
    ModelClipMetadata grow{
        "grow",
        1,
        {{0, ModelChannelPath::Scale, ModelInterpolation::Linear, {0, 1}, {1, 1, 1, 2, 2, 2}}}};
    for (auto& clip : {move, grow}) {
        auto converted = convert_model_clip(clip, 2);
        REQUIRE(converted);
        model.clips.push_back(std::move(converted).value());
    }
    PreparedModelStaticOccurrence occurrence{.scene = 0};
    auto catalog = model_playback_catalog(model, occurrence, {});
    REQUIRE(catalog);
    ModelPlayback playback;
    REQUIRE(playback.play(catalog.value(), {0}));
    REQUIRE(playback.play(catalog.value(), {1}));
    REQUIRE(playback.advance(.5, 0));
    auto pose = playback.sample_clips(model, sample_model_clip);
    REQUIRE(pose);
    CHECK(std::abs(pose->front().scale->x - 1.5) < .001);
    CHECK(std::abs(pose->front().position->x - .5) < .001);
    TransformOverride desired{.position = noveltea::Vec3{3, 2, 1}};
    REQUIRE(playback.override_node(catalog.value(), 0, desired));
    CHECK_FALSE(playback.override_node(catalog.value(), 1, desired));
    const auto composed =
        evaluate_model_pose(model, {}, occurrence, identity_matrix, *pose, playback.overrides());
    REQUIRE(composed);
    CHECK(transform_point(composed.value().nodes.front().world, {}) == *desired.position);
    occurrence.stage_owned_root = true;
    auto locked = model_playback_catalog(model, occurrence, {});
    REQUIRE(locked);
    CHECK_FALSE(playback.override_node(locked.value(), 0, desired));
    CHECK_FALSE(playback.play(locked.value(), {0}, true));
}
