#include "noveltea/core/motion_track.hpp"
#include "../support/twink_legacy_easing_reference.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <barrier>
#include <cmath>
#include <limits>
#include <thread>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;

namespace {
const MotionChannel position{{}, MotionProperty::Position, {}};

MotionSegment translation(std::int64_t duration, float from, float to)
{
    return {duration,
            MotionKeyframes{position, {{0, Vec3{from, 0, 0}}, {duration, Vec3{to, 0, 0}}}}};
}

MotionTrack track(MotionSegment root)
{
    return {MotionTrackId::create("test").value(), root.duration_ms, std::move(root)};
}

float x_at(const MotionTrack& motion, std::int64_t time)
{
    const auto sample = evaluate_motion_track(motion, time);
    REQUIRE(sample);
    return std::get<Vec3>(sample.value().channels.at(position).value).x;
}
} // namespace

TEST_CASE("Motion tracks seek deterministically with once loop and ping-pong endpoints",
          "[motion-track]")
{
    auto motion = track(translation(1000, 0, 20));
    CHECK(x_at(motion, 1000) == 20);
    CHECK(x_at(motion, 250) == 5);
    CHECK(x_at(motion, -100) == 0);
    CHECK(x_at(motion, max_motion_time_ms) == 20);
    motion.loop = MotionTrackLoop::Loop;
    CHECK(x_at(motion, 1000) == 0);
    CHECK(x_at(motion, 1250) == 5);
    motion.loop = MotionTrackLoop::PingPong;
    CHECK(x_at(motion, 1000) == 20);
    CHECK(x_at(motion, 1250) == 15);
    CHECK(x_at(motion, 2000) == 0);
    motion.playback_rate = 2;
    CHECK(x_at(motion, 250) == 10);
    CHECK(x_at(motion, 1250) == 10);
}

TEST_CASE("Motion sequence holds completed channels and rejects overlapping writers",
          "[motion-track]")
{
    auto first = translation(100, 0, 10);
    auto motion = track({200, MotionSequence{{first, translation(100, 10, 20)}}});
    REQUIRE(validate_motion_track(motion));
    CHECK(x_at(motion, 150) == 15);
    CHECK(x_at(motion, 100) == 10);
    CHECK(x_at(motion, 50) == Approx(5));
    motion.root.body = MotionSequence{{first, translation(100, 30, 40)}};
    CHECK(x_at(motion, 99) == Approx(9.9));
    CHECK(x_at(motion, 100) == 30);
    CHECK(x_at(motion, 101) == Approx(30.1));
    CHECK(x_at(motion, 99) == Approx(9.9));
    motion.root.body = MotionParallel{{translation(100, 0, 10), translation(100, 10, 20)}};
    CHECK_FALSE(validate_motion_track(motion));
}

TEST_CASE("Model Motion Track aliases share one resolved timeline channel", "[model-motion]")
{
    auto first = translation(100, 0, 10);
    auto second = translation(100, 30, 40);
    std::get<MotionKeyframes>(first.body).channel.model_node = "door-binding";
    std::get<MotionKeyframes>(second.body).channel.model_node = "Door";
    auto motion = track({200, MotionSequence{{first, second}}});
    const ModelMotionTargetResolver resolve =
        [](const MotionChannel& channel) -> std::optional<std::pair<std::size_t, std::uint32_t>> {
        if (channel.model_node == "Door" || channel.model_node == "door-binding")
            return std::pair{0u, 3u};
        return std::nullopt;
    };
    auto prepared = prepare_motion_track(motion, resolve);
    REQUIRE(prepared);
    for (const auto [time, value] : {std::pair{50, 5.f}, {100, 30.f}, {150, 35.f}, {50, 5.f}}) {
        auto sampled = prepared.value().sample_at(time);
        REQUIRE(sampled);
        REQUIRE(sampled.value().channels.size() == 1);
        CHECK(std::get<Vec3>(sampled.value().channels.front().sample.value).x == Approx(value));
    }
    motion.root.body = MotionParallel{{first, second}};
    CHECK_FALSE(prepare_motion_track(motion, resolve));
    std::get<MotionKeyframes>(second.body).channel.model_node = "missing";
    motion.root.body = MotionSequence{{first, second}};
    CHECK_FALSE(prepare_motion_track(motion, resolve));
    std::get<MotionKeyframes>(first.body).channel.property = MotionProperty::Pivot;
    motion.root.body = MotionSequence{{first, second}};
    CHECK_FALSE(validate_motion_track(motion));
}

TEST_CASE("Model morph Motion Track scrubs and clamps scalar blends", "[model-motion]")
{
    const MotionChannel morph{{}, MotionProperty::ModelMorphWeight, {}, "smile"};
    auto motion = track({1000, MotionKeyframes{morph, {{0, -2.}, {1000, 6.}}}});
    REQUIRE(validate_motion_track(motion));
    for (const auto blend : {MotionBlend::Replace, MotionBlend::Additive}) {
        motion.blend = blend;
        for (const auto time : {750, 250, 1000, 250}) {
            const auto sample = evaluate_motion_track(motion, time);
            REQUIRE(sample);
            CHECK(std::get<double>(sample.value().channels.at(morph).value) ==
                  Approx(-2. + 8. * time / 1000.));
        }
    }
    const auto clamped = blend_motion_value(morph.property, 3., 3., MotionBlend::Additive);
    REQUIRE(clamped);
    CHECK(std::get<double>(clamped.value()) == 4.);
    std::get<MotionKeyframes>(motion.root.body).channel.model_node.reset();
    CHECK_FALSE(validate_motion_track(motion));
}

TEST_CASE("Text reveal Motion Track is seekable and replace only", "[motion-track][stage-text]")
{
    const MotionChannel reveal{{}, MotionProperty::TextReveal, {}};
    auto motion = track({1000, MotionKeyframes{reveal, {{0, 0.}, {1000, 1.}}}});
    REQUIRE(validate_motion_track(motion));
    const auto sample = evaluate_motion_track(motion, 375);
    REQUIRE(sample);
    CHECK(std::get<double>(sample.value().channels.at(reveal).value) == Approx(0.375));
    const auto replace =
        blend_motion_value(MotionProperty::TextReveal, 0.8, 0.375, MotionBlend::Replace);
    REQUIRE(replace);
    CHECK(std::get<double>(replace.value()) == Approx(0.375));
    CHECK_FALSE(blend_motion_value(MotionProperty::TextReveal, 0.5, 0.2, MotionBlend::Additive));
    motion.blend = MotionBlend::Additive;
    CHECK_FALSE(validate_motion_track(motion));
    motion.blend = MotionBlend::Replace;
    std::get<MotionKeyframes>(motion.root.body).frames.back().value = 1.1;
    CHECK_FALSE(validate_motion_track(motion));
}

TEST_CASE("Avatar keyframes seek by Expression ID and clamp eye offsets", "[motion-track]")
{
    const MotionChannel smile{{}, MotionProperty::CharacterExpression, "smile"};
    const MotionChannel frown{{}, MotionProperty::CharacterExpression, "frown"};
    const MotionChannel gaze{{}, MotionProperty::GazeEyeOffset, {}};
    auto motion = track(
        {100, MotionParallel{{
                  {100, MotionKeyframes{smile, {{0, 0.}, {100, 1.}}}},
                  {100, MotionKeyframes{frown, {{0, 1.}, {100, 0.}}}},
                  {100, MotionKeyframes{gaze,
                                        {{0, std::array{0., 0.}}, {100, std::array{180., -100.}}}}},
              }}});
    auto prepared = prepare_motion_track(motion);
    REQUIRE(prepared);
    for (const auto [time, expected] : {std::pair{75., .75}, {25., .25}, {75., .75}}) {
        const auto result = prepared.value().sample_at(time);
        REQUIRE(result);
        REQUIRE(result.value().channels.size() == 3);
        for (const auto& [channel, sample] : result.value().channels) {
            if (*channel == gaze) {
                const auto& angles = std::get<std::array<double, 2>>(sample.value);
                CHECK(angles[0] == Approx(std::min(60., time * 1.8)));
                CHECK(angles[1] == Approx(std::max(-60., -time)));
            } else {
                CHECK(std::get<double>(sample.value) ==
                      Approx(*channel == smile ? expected : 1. - expected));
            }
        }
    }
}

TEST_CASE("Model Clip segments seek through waits and overlapping fade windows", "[motion-track]")
{
    MotionModelClip first{
        .target = {}, .asset = AssetId::create("idle").value(), .fade_out_ms = 100};
    MotionModelClip second{.target = {},
                           .asset = AssetId::create("talk").value(),
                           .playback_rate = 2,
                           .fade_in_ms = 100};
    auto motion = track({500, MotionParallel{{
                                  {300, first},
                                  {500, MotionSequence{{{200, MotionWait{}}, {300, second}}}},
                              }}});
    auto prepared = prepare_motion_track(motion);
    REQUIRE(prepared);
    for (const auto time : {250., 100., 250.}) {
        auto sample = prepared.value().sample_at(time);
        REQUIRE(sample);
        REQUIRE(sample.value().clips.size() == (time == 250. ? 2 : 1));
        const auto& outgoing = sample.value().clips.front();
        CHECK(outgoing.clip->asset == first.asset);
        CHECK(outgoing.seconds == Approx(time / 1000.));
        CHECK(outgoing.weight == Approx(time == 250. ? .5 : 1.));
        if (time == 250.) {
            const auto& incoming = sample.value().clips.back();
            CHECK(incoming.clip->asset == second.asset);
            CHECK(incoming.seconds == Approx(.1));
            CHECK(incoming.weight == Approx(.5));
        }
    }
    auto end = prepared.value().sample_at(500);
    REQUIRE(end);
    REQUIRE(end.value().clips.size() == 1);
    CHECK(end.value().clips.front().seconds == Approx(.6));
}

TEST_CASE("Light Motion Track channels seek and blend without premature clamping",
          "[motion-track][lighting]")
{
    using P = MotionProperty;
    using RGB = std::array<double, 3>;
    for (const auto property : {P::LightColor, P::LightGroundColor}) {
        const MotionChannel channel{{}, property, {}};
        auto motion =
            track({100, MotionKeyframes{channel, {{0, RGB{0, 0, 0}}, {100, RGB{1, 1, 1}}}}});
        REQUIRE(validate_motion_track(motion));
        for (const auto time : {50, 100, 0, 50}) {
            const auto sampled = evaluate_motion_track(motion, time);
            REQUIRE(sampled);
            CHECK(std::get<RGB>(sampled.value().channels.at(channel).value)[0] ==
                  Approx(time / 100.));
        }
        const auto blended =
            blend_motion_value(property, RGB{.75, 0, 0}, RGB{.5, 0, 0}, MotionBlend::Additive);
        REQUIRE(blended);
        CHECK(std::get<RGB>(blended.value())[0] == Approx(1.25));
        std::get<MotionKeyframes>(motion.root.body).frames.back().value = 1.;
        CHECK_FALSE(validate_motion_track(motion));
    }
    for (const auto property :
         {P::LightIntensity, P::LightRange, P::LightInnerConeAngle, P::LightOuterConeAngle}) {
        const MotionChannel channel{{}, property, {}};
        auto motion = track({100, MotionKeyframes{channel, {{0, -2.}, {100, 10.}}}});
        motion.blend = MotionBlend::Additive;
        REQUIRE(validate_motion_track(motion));
        const auto sampled = evaluate_motion_track(motion, 50);
        REQUIRE(sampled);
        CHECK(std::get<double>(sampled.value().channels.at(channel).value) == Approx(4));
        const auto blended = blend_motion_value(property, 1., -2., MotionBlend::Additive);
        REQUIRE(blended);
        CHECK(std::get<double>(blended.value()) == Approx(-1));
    }
}

TEST_CASE("Stage parameter channels interpolate, blend and oscillate by canonical path",
          "[motion-track][compositing]")
{
    using P = MotionProperty;
    using XY = std::array<double, 2>;
    const MotionChannel cutoff{{}, P::StageParameter, "compositing.mask.cutoff"};
    auto motion = track({100, MotionKeyframes{cutoff, {{0, .2}, {100, .6}}}});
    REQUIRE(validate_motion_track(motion));
    for (const auto time : {50, 100, 0, 50}) {
        const auto sampled = evaluate_motion_track(motion, time);
        REQUIRE(sampled);
        CHECK(std::get<double>(sampled.value().channels.at(cutoff).value) ==
              Approx(.2 + .004 * time));
    }
    // Replacement values stay inside the domain. Additive ones are deltas.
    auto& frames = std::get<MotionKeyframes>(motion.root.body).frames;
    frames.back().value = 1.5;
    CHECK_FALSE(validate_motion_track(motion));
    motion.blend = MotionBlend::Additive;
    CHECK(validate_motion_track(motion));
    frames.back().value = XY{1, 1};
    CHECK_FALSE(validate_motion_track(motion));

    const MotionChannel anchor{{}, P::StageParameter, "deformation.sway.anchor"};
    motion = track({100, MotionKeyframes{anchor, {{0, XY{0, 0}}, {100, XY{1, .5}}}}});
    REQUIRE(validate_motion_track(motion));
    const auto sampled = evaluate_motion_track(motion, 50);
    REQUIRE(sampled);
    CHECK(std::get<XY>(sampled.value().channels.at(anchor).value) == XY{.5, .25});

    for (const auto* path :
         {"", "compositing.blendMode", "compositing.colorMatrix", "compositing.mask.invert",
          "deformation.sway.clock", "sway.phase", "particleEmitter.emitting"}) {
        CAPTURE(path);
        CHECK_FALSE(validate_motion_track(
            track({100, MotionKeyframes{{{}, P::StageParameter, path}, {{0, 0.}, {100, 0.}}}})));
    }
    for (const auto* path : {"particleEmitter.rateScale", "particleEmitter.speedScale"}) {
        const MotionChannel channel{{}, P::StageParameter, path};
        auto scale_track = track({100, MotionKeyframes{channel, {{0, 0.}, {100, 16.}}}});
        CHECK(validate_motion_track(scale_track));
        std::get<MotionKeyframes>(scale_track.root.body).frames.back().value = 16.5;
        CHECK_FALSE(validate_motion_track(scale_track));
    }

    MotionOscillate wave{{}, MotionOscillationKind::Parameter, 4, 1000};
    wave.parameter = "compositing.blurRadius";
    motion = track({1000, wave});
    REQUIRE(validate_motion_track(motion));
    const MotionChannel blur{{}, P::StageParameter, "compositing.blurRadius"};
    const auto crest = evaluate_motion_track(motion, 250);
    REQUIRE(crest);
    CHECK(std::get<double>(crest.value().channels.at(blur).value) == Approx(4));
    for (const auto* path : {"", "deformation.sway.anchor", "compositing.blendMode"}) {
        wave.parameter = path;
        CHECK_FALSE(validate_motion_track(track({1000, wave})));
    }
}

TEST_CASE("Emission tint channels blend in linear light and only replace",
          "[motion-track][compositing]")
{
    using P = MotionProperty;
    const MotionChannel tint{{}, P::StageParameter, "compositing.emission.tint"};
    const auto at = [](const MotionTrack& motion, const MotionChannel& channel, double time) {
        const auto sampled = evaluate_motion_track(motion, time);
        REQUIRE(sampled);
        return std::get<StageRgb>(sampled.value().channels.at(channel).value);
    };
    const StageRgb from{1, 0, .8}, to{0, 1, .2};
    auto motion = track({100, MotionKeyframes{tint, {{0, from}, {100, to}}}});
    REQUIRE(validate_motion_track(motion));
    // Half of linear 1 encodes to 0.735357. sRGB 0.8 and 0.2 average to linear 0.318466.
    for (const auto time : {50, 0, 50}) {
        const auto color = at(motion, tint, time);
        if (time == 0) {
            CHECK(color == from);
            continue;
        }
        CHECK(color[0] == Approx(.735357).margin(1e-5));
        CHECK(color[1] == Approx(.735357).margin(1e-5));
        CHECK(color[2] == Approx(.599931).margin(1e-5));
    }
    // A held or committed end is the authored color itself.
    CHECK(at(motion, tint, 100) == to);
    CHECK(at(motion, tint, 500) == to);

    // Light colors are already linear, so the same component type blends directly.
    const MotionChannel light{{}, P::LightColor, {}};
    CHECK(
        at(track({100, MotionKeyframes{light, {{0, StageRgb{0, 0, 0}}, {100, StageRgb{1, 1, 1}}}}}),
           light, 50) == StageRgb{.5, .5, .5});

    motion.blend = MotionBlend::Additive;
    const auto additive = validate_motion_track(motion);
    REQUIRE_FALSE(additive);
    CHECK(additive.error().front().code == "motion.invalid_blend");
    const auto rejected = [&](MotionValue value) {
        return !validate_motion_track(track({100, MotionKeyframes{tint, {{0, value}}}}));
    };
    CHECK(rejected(1.));
    CHECK(rejected(std::array<double, 2>{1, 1}));
    CHECK(rejected(std::array<double, 4>{1, 1, 1, 1}));
    CHECK(rejected(compiled::MaterialColorValue{1, 1, 1, 1}));
    CHECK(rejected(StageRgb{1, 1, 1.5}));
    MotionOscillate wave{{}, MotionOscillationKind::Parameter, .5, 1000};
    wave.parameter = tint.parameter;
    CHECK_FALSE(validate_motion_track(track({1000, wave})));
    wave.parameter = "compositing.emission.strength";
    CHECK(validate_motion_track(track({1000, wave})));
}

TEST_CASE("Motion stagger offsets ordered targets without changing the source channel",
          "[motion-track]")
{
    const StageNodePath a{StageNodeId::create("a").value()};
    const StageNodePath b{StageNodeId::create("b").value()};
    const auto motion = track({150, MotionStagger{50, {translation(100, 0, 10)}, {a, b}}});
    const auto sample = evaluate_motion_track(motion, 75);
    REQUIRE(sample);
    CHECK(std::get<Vec3>(sample.value().channels.at({a, MotionProperty::Position, {}}).value).x ==
          Approx(7.5));
    CHECK(std::get<Vec3>(sample.value().channels.at({b, MotionProperty::Position, {}}).value).x ==
          Approx(2.5));
    CHECK(evaluate_motion_track(motion, 25).value().channels.size() == 1);
}

TEST_CASE("Motion oscillation has analytic phase and rejects zero period", "[motion-track]")
{
    auto motion = track({1000, MotionOscillate{{}, MotionOscillationKind::Horizontal, 4, 1000}});
    CHECK(x_at(motion, 250) == Approx(4));
    CHECK(x_at(motion, 750) == Approx(-4));
    CHECK(x_at(motion, 250) == Approx(4));
    std::get<MotionOscillate>(motion.root.body).period_ms = 0;
    CHECK_FALSE(validate_motion_track(motion));
}

TEST_CASE("Scale oscillation remains nondegenerate at both analytic extrema", "[motion-track]")
{
    auto motion = track({1000, MotionOscillate{{}, MotionOscillationKind::Scale, .5, 1000}});
    for (const auto amplitude : {.5, -.5, .999}) {
        std::get<MotionOscillate>(motion.root.body).amplitude = amplitude;
        REQUIRE(validate_motion_track(motion));
        CHECK(evaluate_motion_track(motion, 250));
        CHECK(evaluate_motion_track(motion, 750));
    }
    for (const auto amplitude : {1., -1., 2., -2., .9999999, -.9999999}) {
        std::get<MotionOscillate>(motion.root.body).amplitude = amplitude;
        CHECK_FALSE(validate_motion_track(motion));
    }
}

TEST_CASE("Motion channels interpolate opacity rotation and stepped visibility", "[motion-track]")
{
    const MotionChannel opacity{{}, MotionProperty::Opacity, {}};
    const MotionChannel rotation{{}, MotionProperty::Rotation, {}};
    const MotionChannel visible{{}, MotionProperty::Visible, {}};
    auto motion = track(
        {100,
         MotionParallel{{{100, MotionKeyframes{opacity, {{0, -1.}, {100, 2.}}}},
                         {100, MotionKeyframes{rotation,
                                               {{0, euler_yxz_degrees({0, 350, 0})},
                                                {100, euler_yxz_degrees({0, 10, 0})}}}},
                         {100, MotionKeyframes{visible, {{0, true}, {50, false}, {100, true}}}}}}});
    auto sample = evaluate_motion_track(motion, 50);
    REQUIRE(sample);
    CHECK(std::get<double>(sample.value().channels.at(opacity).value) == Approx(.5));
    CHECK(std::get<bool>(sample.value().channels.at(visible).value));
    const auto q = std::get<Quaternion>(sample.value().channels.at(rotation).value);
    CHECK(transform_point(*local_matrix(Transform{.rotation = q}), {0, 0, -1}).z == Approx(-1));
    CHECK_FALSE(
        std::get<bool>(evaluate_motion_track(motion, 51).value().channels.at(visible).value));
    CHECK(std::get<bool>(evaluate_motion_track(motion, 100).value().channels.at(visible).value));
    motion.blend = MotionBlend::Additive;
    CHECK_FALSE(validate_motion_track(motion));
}

TEST_CASE("Motion tracks enforce timing and complexity bounds", "[motion-track]")
{
    auto motion = track({0, MotionKeyframes{position, {{0, Vec3{3, 0, 0}}}}});
    CHECK(x_at(motion, 0) == 3);
    motion.loop = MotionTrackLoop::Loop;
    CHECK_FALSE(validate_motion_track(motion));
    motion.loop = MotionTrackLoop::PingPong;
    CHECK_FALSE(validate_motion_track(motion));
    motion.loop = MotionTrackLoop::Once;
    motion.playback_rate = 0;
    CHECK_FALSE(validate_motion_track(motion));
    motion.playback_rate = 1;
    motion.markers.resize(33);
    CHECK_FALSE(validate_motion_track(motion));
    motion.markers.clear();
    auto& frames = std::get<MotionKeyframes>(motion.root.body).frames;
    frames.push_back(frames.front());
    CHECK_FALSE(validate_motion_track(motion));
}

TEST_CASE("Motion tracks reject excessive segment keyframe and stagger expansion", "[motion-track]")
{
    auto motion = track(translation(1000, 0, 1));
    motion.playback_rate = std::numeric_limits<double>::infinity();
    CHECK_FALSE(validate_motion_track(motion));
    motion.playback_rate = 64.01;
    CHECK_FALSE(validate_motion_track(motion));
    motion.playback_rate = 1;
    auto& frames = std::get<MotionKeyframes>(motion.root.body).frames;
    frames.clear();
    for (std::int64_t i = 0; i < 256; ++i)
        frames.push_back({i, Vec3{1, 2, 3}});
    CHECK(validate_motion_track(motion));
    frames.push_back({256, Vec3{1, 2, 3}});
    CHECK_FALSE(validate_motion_track(motion));

    auto root = translation(1, 0, 1);
    for (int i = 0; i < 15; ++i)
        root = MotionSegment{1, MotionParallel{{std::move(root)}}};
    CHECK(validate_motion_track(track(root)));
    root = MotionSegment{1, MotionParallel{{std::move(root)}}};
    CHECK_FALSE(validate_motion_track(track(root)));
    std::vector<MotionSegment> children;
    for (int i = 0; i < 64; ++i) {
        auto child = translation(1, 0, 1);
        std::get<MotionKeyframes>(child.body).channel.target = {
            StageNodeId::create("node-" + std::to_string(i)).value()};
        children.push_back(std::move(child));
    }
    CHECK_FALSE(validate_motion_track(track({1, MotionParallel{children}})));
    children.pop_back();
    CHECK(validate_motion_track(track({1, MotionParallel{children}})));
    std::vector<StageNodePath> targets;
    for (int i = 0; i < 64; ++i)
        targets.push_back({StageNodeId::create("node-" + std::to_string(i)).value()});
    CHECK(validate_motion_track(track({64, MotionStagger{1, {translation(1, 0, 1)}, targets}})));
    targets.push_back({StageNodeId::create("overflow").value()});
    CHECK_FALSE(
        validate_motion_track(track({65, MotionStagger{1, {translation(1, 0, 1)}, targets}})));
}

TEST_CASE("Motion color parameters clamp RGBA and degenerate transform samples fail",
          "[motion-track]")
{
    const MotionChannel color{{}, MotionProperty::MaterialParameter, "tint"};
    auto motion = track({100, MotionKeyframes{color,
                                              {{0, compiled::MaterialColorValue{-1, 0, 2, .2}},
                                               {100, compiled::MaterialColorValue{0, 1, 3, .8}}}}});
    auto sample = evaluate_motion_track(motion, 50);
    REQUIRE(sample);
    const auto value =
        std::get<compiled::MaterialColorValue>(sample.value().channels.at(color).value);
    CHECK(value.r == 0);
    CHECK(value.g == Approx(.5));
    CHECK(value.b == 1);
    CHECK(value.a == Approx(.5));
    motion.root.body = MotionKeyframes{{{}, MotionProperty::Scale, {}},
                                       {{0, Vec3{1, 1, 1}}, {100, Vec3{-1, 1, 1}}}};
    auto invalid = evaluate_motion_track(motion, 50);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().code == "spatial.invalid_transform");
}

TEST_CASE("Motion cubic bezier solves time before evaluating value", "[motion-track]")
{
    CHECK(evaluate_motion_easing(MotionBezier{.25, .1, .25, 1}, .5) == Approx(.8024033876));
    CHECK(evaluate_motion_easing(MotionBezier{.42, 0, .58, 1}, .5) == Approx(.5));
    CHECK(evaluate_motion_easing(MotionBezier{.34, 1.56, .64, 1}, .5) ==
          Approx(1.0874).margin(.002));
    CHECK_FALSE(valid_motion_easing(MotionBezier{-.1, 0, .5, 1}));
}

TEST_CASE("Motion continuous time preserves fractional samples and exact discrete boundaries",
          "[motion-track]")
{
    const MotionChannel visible{{}, MotionProperty::Visible, {}};
    auto motion = track(
        {100,
         MotionParallel{{translation(100, 0, 10),
                         {100, MotionKeyframes{visible, {{0, true}, {50, false}, {100, true}}}}}}});
    const auto sample_at = [&](double time) {
        auto sample = evaluate_motion_track_at(motion, time);
        REQUIRE(sample);
        return sample.value();
    };
    CHECK(std::get<Vec3>(sample_at(12.125).channels.at(position).value).x ==
          Approx(1.2125).margin(1e-6));
    CHECK(std::get<bool>(sample_at(49.999998).channels.at(visible).value));
    CHECK(std::get<bool>(sample_at(50).channels.at(visible).value));
    CHECK_FALSE(std::get<bool>(sample_at(50.000002).channels.at(visible).value));
    CHECK(std::get<bool>(sample_at(100).channels.at(visible).value));
    CHECK(sample_at(-.125) == sample_at(0));
    CHECK(sample_at(1e12) == sample_at(100));
    motion.loop = MotionTrackLoop::Loop;
    CHECK(sample_at(1000000000.125) == sample_at(.125));
    CHECK(sample_at(1e13 + 25) == sample_at(25));
    CHECK(evaluate_motion_track(motion, max_motion_time_ms + 1).value() == sample_at(0));
    CHECK(sample_at(max_motion_time_ms + 1.) != sample_at(0));
    motion.playback_rate = 1e-12;
    REQUIRE(validate_motion_track(motion));
    CHECK(std::get<Vec3>(sample_at(1e12).channels.at(position).value).x == Approx(.1).margin(1e-6));
    motion.playback_rate = 1;
    motion.loop = MotionTrackLoop::PingPong;
    CHECK(sample_at(125.125) == sample_at(74.875));
    motion.playback_rate = .5;
    CHECK(std::get<Vec3>(sample_at(24.25).channels.at(position).value).x ==
          Approx(1.2125).margin(1e-6));
    for (const auto invalid :
         {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
          std::numeric_limits<double>::quiet_NaN()}) {
        const auto result = evaluate_motion_track_at(motion, invalid);
        REQUIRE_FALSE(result);
        CHECK(result.error().front().code == "motion.invalid_time");
    }
}

TEST_CASE("Motion keyframes preserve segment holds and outgoing easing", "[motion-track]")
{
    const MotionChannel gain{{}, MotionProperty::MaterialParameter, "gain"};
    const auto motion = track({100, MotionKeyframes{gain,
                                                    {{10, 2., MotionEasingPreset::QuadraticIn},
                                                     {50, 10., MotionEasingPreset::QuadraticOut},
                                                     {90, 18.}}}});
    const auto value_at = [&](double time) {
        const auto result = evaluate_motion_track_at(motion, time);
        REQUIRE(result);
        return std::get<double>(result.value().channels.at(gain).value);
    };
    CHECK(value_at(0) == 2);
    CHECK(value_at(10) == 2);
    CHECK(value_at(30) == Approx(4));
    CHECK(value_at(50) == 10);
    CHECK(value_at(70) == Approx(16));
    CHECK(value_at(90) == 18);
    CHECK(value_at(100) == 18);
}

TEST_CASE("Motion rejects same-channel instantaneous writers at occupied boundaries",
          "[motion-track]")
{
    const MotionSegment instant{0, MotionKeyframes{position, {{0, Vec3{1, 0, 0}}}}};
    const auto simultaneous = track({0, MotionSequence{{instant, instant}}});
    const auto adjacent = track({100, MotionSequence{{instant, translation(100, 2, 3)}}});
    for (const auto& motion : {simultaneous, adjacent}) {
        const auto result = validate_motion_track(motion);
        REQUIRE_FALSE(result);
        CHECK(result.error().front().code == "motion.simultaneous_writers");
    }
}

TEST_CASE("Nested Motion scheduling distinguishes absent, held and later writers", "[motion-track]")
{
    const MotionChannel opacity{{}, MotionProperty::Opacity, {}};
    const MotionChannel pivot{{}, MotionProperty::Pivot, {}};
    const MotionSegment pivot_leaf{100, MotionKeyframes{pivot, {{0, Vec3{1, 0, 0}}}}};
    const MotionSegment opacity_leaf{100, MotionKeyframes{opacity, {{0, .2}, {100, .8}}}};
    const MotionSegment delayed{200, MotionSequence{{pivot_leaf, opacity_leaf}}};
    const MotionSegment parallel{200, MotionParallel{{translation(100, 0, 10), delayed}}};
    const auto motion = track({300, MotionSequence{{parallel, translation(100, 30, 40)}}});
    REQUIRE(validate_motion_track(motion));
    const auto before = evaluate_motion_track_at(motion, 99.5);
    REQUIRE(before);
    CHECK_FALSE(before.value().channels.contains(opacity));
    CHECK(x_at(motion, 150) == 10);
    CHECK(std::get<double>(evaluate_motion_track(motion, 150).value().channels.at(opacity).value) ==
          Approx(.5));
    CHECK(x_at(motion, 200) == 30);
    CHECK(x_at(motion, 250) == 35);
    CHECK(std::get<double>(evaluate_motion_track(motion, 250).value().channels.at(opacity).value) ==
          Approx(.8));
}

TEST_CASE("Finite Motion marker queries preserve authored ties and forward-only windows",
          "[motion-track]")
{
    auto motion = track(translation(100, 0, 1));
    motion.markers = {{50, "first", {}, "signal"},
                      {0, "start", {}, "signal"},
                      {50, "annotation", {}},
                      {50, "second", {}, "signal"},
                      {100, "end", {}, "signal"}};
    REQUIRE(validate_motion_track(motion));
    const auto crossings = collect_motion_marker_crossings(motion, 0, 50, true);
    REQUIRE(crossings.size() == 3);
    CHECK(crossings[0].authored_index == 1);
    CHECK(crossings[1].authored_index == 0);
    CHECK(crossings[2].authored_index == 3);
    const auto tail = collect_motion_marker_crossings(motion, 50, 100, false);
    REQUIRE(tail.size() == 1);
    CHECK(tail[0].authored_index == 4);
    CHECK(collect_motion_marker_crossings(motion, 50, 50, false).empty());
    CHECK(collect_motion_marker_crossings(motion, 100, 0, false).empty());
}

TEST_CASE("Only a root group with markers may have no channels", "[motion-track]")
{
    for (const auto& root : {MotionSegment{100, MotionSequence{}}, {100, MotionParallel{}}}) {
        auto motion = track(root);
        CHECK_FALSE(validate_motion_track(motion));
        motion.markers = {{100, "end", {}, "signal"}, {0, "start", {}, "signal"}};
        REQUIRE(validate_motion_track(motion));
        CHECK(motion_track_channels(motion).value().empty());
        const auto sample = evaluate_motion_track(motion, 50);
        REQUIRE(sample);
        CHECK(sample.value().channels.empty());
        const auto crossings = collect_motion_marker_crossings(motion, 0, 100, true);
        REQUIRE(crossings.size() == 2);
        CHECK(crossings[0].authored_index == 1);
        CHECK(crossings[1].authored_index == 0);

        motion.root = {100, MotionSequence{{root}}};
        CHECK_FALSE(validate_motion_track(motion));
        motion.root = {100, MotionStagger{}};
        CHECK_FALSE(validate_motion_track(motion));
    }
}

TEST_CASE("Prepared Motion definitions isolate instances and survive authored edits",
          "[motion-track]")
{
    std::vector<StageNodePath> targets;
    for (int i = 0; i < 64; ++i)
        targets.push_back({StageNodeId::create("target-" + std::to_string(i)).value()});
    auto motion = track({163, MotionStagger{1, {translation(100, 0, 10)}, targets}});
    auto prepared = prepare_motion_track(motion);
    REQUIRE(prepared);
    std::vector<PreparedMotionTrack> instances(64, prepared.value());
    auto late = instances.front().sample_at(163);
    REQUIRE(late);
    REQUIRE(late.value().channels.size() == 64);
    const auto* storage = late.value().channels.data();
    for (auto& instance : instances) {
        auto early = instance.sample_at(0);
        REQUIRE(early);
        REQUIRE(early.value().channels.size() == 1);
        CHECK(std::get<Vec3>(early.value().channels.front().sample.value).x == 0);
    }
    auto repeated = instances.front().sample_at(163);
    REQUIRE(repeated);
    CHECK(repeated.value().channels.data() == storage);
    REQUIRE(repeated.value().channels.size() == 64);
    for (const auto& entry : repeated.value().channels)
        CHECK(std::get<Vec3>(entry.sample.value).x == 10);
    motion = track(translation(100, 0, 50));
    auto rebuilt = prepare_motion_track(motion);
    REQUIRE(rebuilt);
    auto changed = rebuilt.value().sample_at(100);
    REQUIRE(changed);
    REQUIRE(changed.value().channels.size() == 1);
    CHECK(std::get<Vec3>(changed.value().channels.front().sample.value).x == 50);
    CHECK(instances.back().sample_at(163).value().channels.size() == 64);
}

TEST_CASE("Prepared Motion copies concurrently seek a shared immutable definition",
          "[motion-track]")
{
    auto motion = track({200, MotionSequence{{translation(100, 0, 10), translation(100, 20, 30)}}});
    auto prepared = prepare_motion_track(motion);
    REQUIRE(prepared);
    constexpr std::size_t reader_count = 8;
    std::array<bool, reader_count> passed{};
    std::array<std::thread, reader_count> readers;
    std::barrier start(static_cast<std::ptrdiff_t>(reader_count));
    for (std::size_t i = 0; i < reader_count; ++i) {
        readers[i] = std::thread([&, i, evaluator = prepared.value()] {
            start.arrive_and_wait();
            constexpr double times[]{0, 50, 100, 150, 200};
            constexpr float expected[]{0, 5, 20, 25, 30};
            for (std::size_t j = 0; j < 512; ++j) {
                const auto index = (i + j * 3) % 5;
                const auto sample = evaluator.sample_at(times[index]);
                if (!sample || sample.value().channels.size() != 1 ||
                    std::get<Vec3>(sample.value().channels.front().sample.value).x !=
                        expected[index])
                    return;
            }
            passed[i] = true;
        });
    }
    for (auto& reader : readers)
        reader.join();
    for (const auto success : passed)
        CHECK(success);
}

TEST_CASE("Prepared Motion samples use checked canonical time and recover after invalid seeks",
          "[motion-track]")
{
    const MotionChannel opacity{{}, MotionProperty::Opacity, {}};
    auto motion = track({100, MotionKeyframes{opacity, {{0, 0.}, {100, 1.}}}});
    auto prepared = prepare_motion_track(motion);
    REQUIRE(prepared);
    auto& evaluator = prepared.value();
    const auto at = [&](double time) {
        const auto sample = evaluator.sample_at(time);
        REQUIRE(sample);
        return std::get<double>(sample.value().channels.front().sample.value);
    };
    CHECK(at(12.1250004) == at(12.125));
    CHECK(at(12.125002) > at(12.125));
    CHECK(at(-1) == 0);
    CHECK_FALSE(evaluator.sample_at(std::numeric_limits<double>::quiet_NaN()));
    CHECK(at(100) == 1);
    motion.loop = MotionTrackLoop::Loop;
    motion.playback_rate = 2;
    auto looping = prepare_motion_track(motion);
    REQUIRE(looping);
    const auto overflow = looping.value().sample_at(std::numeric_limits<double>::max());
    REQUIRE_FALSE(overflow);
    CHECK(overflow.error().front().code == "motion.invalid_time");
    auto large = looping.value().sample_at(1e13 + 25);
    REQUIRE(large);
    CHECK(std::get<double>(large.value().channels.front().sample.value) == Approx(.5));
}

TEST_CASE("Prepared Motion rejects invalid samples without exposing partial contributions",
          "[motion-track]")
{
    const MotionChannel scale{{}, MotionProperty::Scale, {}};
    const MotionSegment scale_leaf{
        100, MotionKeyframes{scale, {{0, Vec3{1, 1, 1}}, {100, Vec3{-1, 1, 1}}}}};
    auto motion = track({100, MotionParallel{{translation(100, 0, 10), scale_leaf}}});
    auto prepared = prepare_motion_track(motion);
    REQUIRE(prepared);
    REQUIRE(prepared.value().sample_at(25));
    auto invalid = prepared.value().sample_at(50);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().code == "spatial.invalid_transform");
    auto recovered = prepared.value().sample_at(75);
    REQUIRE(recovered);
    CHECK(recovered.value().channels.size() == 2);

    // The old evaluator validated held contributions before selecting the later
    // writer, so an invalid oscillator terminal cannot be masked by precedence.
    auto hold = track(
        {200,
         MotionSequence{{{100, MotionOscillate{{}, MotionOscillationKind::Horizontal, 1e100, 400}},
                         translation(100, 0, 10)}}});
    auto held = prepare_motion_track(hold);
    REQUIRE(held);
    REQUIRE(held.value().sample_at(0));
    CHECK_FALSE(held.value().sample_at(150));
    CHECK(held.value().sample_at(0));
}

TEST_CASE("Prepared marker crossings retain all markers at the authored capacity", "[motion-track]")
{
    auto motion = track(translation(100, 0, 1));
    for (int i = 0; i < 32; ++i)
        motion.markers.push_back({50, "marker-" + std::to_string(i), {}, "signal"});
    auto prepared = prepare_motion_track(motion);
    REQUIRE(prepared);
    auto crossings = prepared.value().marker_crossings(0, 100, true);
    REQUIRE(crossings);
    REQUIRE(crossings.value().size() == 32);
    for (std::size_t i = 0; i < crossings.value().size(); ++i)
        CHECK(crossings.value()[i].authored_index == i);
    auto empty = prepared.value().marker_crossings(100, 0, false);
    REQUIRE(empty);
    CHECK(empty.value().empty());
    motion.markers.push_back({50, "overflow", {}, "signal"});
    CHECK_FALSE(prepare_motion_track(motion));
}

TEST_CASE("Motion additive numeric channels compose offsets before opacity clamping",
          "[motion-track]")
{
    const MotionChannel opacity{{}, MotionProperty::Opacity, {}};
    auto motion = track({100, MotionKeyframes{opacity, {{0, 0.}, {100, -.8}}}});
    motion.blend = MotionBlend::Additive;
    auto sample = evaluate_motion_track(motion, 50);
    REQUIRE(sample);
    auto blended =
        blend_motion_value(MotionProperty::Opacity, .6, sample.value().channels.at(opacity).value,
                           MotionBlend::Additive);
    REQUIRE(blended);
    CHECK(std::get<double>(blended.value()) == Approx(.2));
    blended = blend_motion_value(MotionProperty::Opacity, .8, .6, MotionBlend::Additive);
    REQUIRE(blended);
    CHECK(std::get<double>(blended.value()) == 1);
    blended = blend_motion_value(MotionProperty::MaterialParameter, std::array<double, 3>{2, 3, 4},
                                 std::array<double, 3>{1, -2, .5}, MotionBlend::Additive);
    REQUIRE(blended);
    CHECK(std::get<std::array<double, 3>>(blended.value()) == std::array<double, 3>{3, 1, 4.5});
    CHECK_FALSE(blend_motion_value(MotionProperty::Visible, true, false, MotionBlend::Additive));
}

TEST_CASE("All Motion Track easing presets match the legacy reference samples", "[motion-track]")
{
    for (const auto& reference : noveltea::test::legacy_easing_references<MotionEasingPreset>()) {
        for (std::size_t step = 0; step < reference.samples.size(); ++step) {
            CAPTURE(static_cast<int>(reference.preset), step);
            CHECK(evaluate_motion_easing(reference.preset, step / 100.f) ==
                  Approx(reference.samples[step]).epsilon(0).margin(1e-5));
        }
    }
}

TEST_CASE("Corrected easing presets match independent mathematical references", "[motion-track]")
{
    using E = MotionEasingPreset;
    for (int step = 0; step <= 100; ++step) {
        const float t = step / 100.f;
        const double u = t;
        CAPTURE(step);
        CHECK(evaluate_motion_easing(E::QuinticOut, t) ==
              Approx(1 - std::pow(1 - u, 5)).epsilon(0).margin(1e-5));
        CHECK(evaluate_motion_easing(E::QuinticInOut, t) ==
              Approx(u < .5 ? 16 * std::pow(u, 5) : 1 - 16 * std::pow(1 - u, 5))
                  .epsilon(0)
                  .margin(1e-5));
        CHECK(evaluate_motion_easing(E::CircularIn, t) ==
              Approx(1 - std::sqrt(1 - u * u)).epsilon(0).margin(1e-5));
    }
}
