#include "noveltea/core/motion_track.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <twink/easing.hpp>
#include <cmath>
#include <limits>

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

TEST_CASE("All Motion Track easing presets match the pinned Twink equations", "[motion-track]")
{
    using twink::TweenEquations;
    const std::array<const twink::TweenEquation*, 31> equations{
        &TweenEquations::easeInOutLinear, &TweenEquations::easeInQuad,
        &TweenEquations::easeOutQuad,     &TweenEquations::easeInOutQuad,
        &TweenEquations::easeInCubic,     &TweenEquations::easeOutCubic,
        &TweenEquations::easeInOutCubic,  &TweenEquations::easeInQuart,
        &TweenEquations::easeOutQuart,    &TweenEquations::easeInOutQuart,
        &TweenEquations::easeInQuint,     &TweenEquations::easeOutQuint,
        &TweenEquations::easeInOutQuint,  &TweenEquations::easeInSine,
        &TweenEquations::easeOutSine,     &TweenEquations::easeInOutSine,
        &TweenEquations::easeInExpo,      &TweenEquations::easeOutExpo,
        &TweenEquations::easeInOutExpo,   &TweenEquations::easeInCirc,
        &TweenEquations::easeOutCirc,     &TweenEquations::easeInOutCirc,
        &TweenEquations::easeInBack,      &TweenEquations::easeOutBack,
        &TweenEquations::easeInOutBack,   &TweenEquations::easeInBounce,
        &TweenEquations::easeOutBounce,   &TweenEquations::easeInOutBounce,
        &TweenEquations::easeInElastic,   &TweenEquations::easeOutElastic,
        &TweenEquations::easeInOutElastic};
    for (std::size_t preset = 0; preset < equations.size(); ++preset) {
        for (int step = 0; step <= 100; ++step) {
            CAPTURE(preset, step);
            const auto t = step / 100.f;
            CHECK(evaluate_motion_easing(static_cast<MotionEasingPreset>(preset), t) ==
                  Approx(equations[preset]->compute(t)).epsilon(0).margin(1e-5));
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
