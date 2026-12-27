#include "noveltea/core/acoustic_evaluator.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

namespace noveltea::core {
namespace {

using Catch::Approx;

constexpr Rect square{0, 0, 100, 100};

AcousticListener perspective(float near_clip = 0.1F, Quaternion rotation = {})
{
    // 90 degrees and a square viewport make projected X equal x / depth.
    return {
        {{}, rotation}, Perspective3D{.vertical_fov_degrees = 90, .near_clip = near_clip}, square};
}

AcousticResult evaluate(const AcousticSource& source, const AcousticListener& listener)
{
    const auto result = evaluate_acoustics(source, listener);
    REQUIRE(result);
    return *result;
}

TEST_CASE("Acoustic projected pan covers depth, lens and Canvas boundaries")
{
    struct Row {
        Vec3 position;
        float near_clip;
        double pan;
    };
    for (const auto& row : {
             Row{{0, 0, -5}, 0.1F, 0},
             Row{{1, 0, -2}, 0.1F, 0.5},
             Row{{-1, 0, -2}, 0.1F, -0.5},
             Row{{9, 0, -2}, 0.1F, 1},
             // Behind and beside the Camera: x / max(d, R), never a projection.
             Row{{3, 0, 4}, 0.1F, 0.6},
             Row{{2, 0, 0}, 0.1F, 1},
             Row{{0.1F, 0, 0}, 0.1F, 0.4},
             Row{{1, 0, 0}, 2, 0.5},
             Row{{0, 0, 0}, 0.1F, 0},
             // Half the near clip: the unclamped projection would be 2.
             Row{{2, 0, -1}, 2, (2 / std::sqrt(5.0) + 1) / 2},
             Row{{2, 0, -1e-30F}, 2, 1},
             Row{{1, 0, -2}, 2, 0.5},
         }) {
        CAPTURE(row.position.x, row.position.z, row.near_clip);
        const auto result = evaluate({.pose = {row.position}, .mode = AcousticMode::Pan},
                                     perspective(row.near_clip));
        CHECK(result.pan == Approx(row.pan).margin(1e-6));
        CHECK(result.gains.left == Approx(std::min(1.0, 1 - row.pan)).margin(1e-6));
        CHECK(result.gains.right == Approx(std::min(1.0, 1 + row.pan)).margin(1e-6));
    }

    // Orthographic Cameras project behind the eye too. Numeric pan adds after clamping.
    const AcousticListener ortho{{}, Orthographic3D{.vertical_size = 10}, {0, 0, 200, 100}};
    AcousticSource source{.pose = {{5, 0, 8}}, .mode = AcousticMode::Pan};
    CHECK(evaluate(source, ortho).pan == Approx(0.5));
    source.numeric_pan = 0.75F;
    CHECK(evaluate(source, ortho).pan == 1);
    source.pose.position.x = 50;
    source.numeric_pan = -0.25F;
    CHECK(evaluate(source, ortho).pan == Approx(0.75));

    // Canvas forces Pan, and applies live zoom and parallax.
    const Canvas2D canvas{.reference_size = {1000, 500}, .zoom = 2};
    AcousticSource drawn{.pose = {{625, 250, 0}},
                         .attenuation = {.max_distance = 2},
                         .canvas = AcousticCanvasPlacement{}};
    const AcousticListener canvas_listener{{}, canvas, {10, 0, 200, 100}};
    const auto flat = evaluate(drawn, canvas_listener);
    CHECK(flat.effective_mode == AcousticMode::Pan);
    CHECK_FALSE(flat.distance);
    CHECK(flat.pan == Approx(0.5));
    CHECK(flat.gains.right == 1);
    drawn.canvas->zpos = 1000;
    CHECK(evaluate(drawn, canvas_listener).pan == Approx(0.25));
    drawn.canvas->zzoom = true;
    CHECK(evaluate(drawn, canvas_listener).pan == Approx(0.5));
    const auto muted = evaluate_acoustics(drawn, std::nullopt);
    REQUIRE(muted);
    CHECK(muted->effective_mode == AcousticMode::Pan);
    CHECK_FALSE(evaluate_acoustics(drawn, ortho));
}

TEST_CASE("Acoustic spatial balance follows the listener frame, not scale")
{
    const auto left_turn = euler_yxz_degrees({0, 90, 0});
    AcousticSource source{.pose = {{1, 0, 0}}, .attenuation = {.min_distance = 1}};
    const auto side = evaluate(source, perspective());
    CHECK(side.gains.left == Approx(0.2));
    CHECK(side.gains.right == 1);
    source.pose.position = {0, 0, -1};
    const auto center = evaluate(source, perspective());
    CHECK(center.gains == StereoGains{1, 1});
    // Facing -X, a source toward -Z is on the right.
    CHECK(evaluate(source, perspective(0.1F, left_turn)).pan == Approx(0.8));
    // Inside minDistance the balance tapers through the listener.
    for (const float x : {-0.5F, -0.01F, 0.0F, 0.01F, 0.5F}) {
        source.pose.position = {x, 0, 0};
        CHECK(evaluate(source, perspective()).pan == Approx(0.8 * x).margin(1e-7));
    }

    const auto world =
        local_matrix({.position = {3, 4, 5}, .rotation = left_turn, .scale = {2, 7, 0.5F}});
    REQUIRE(world);
    const auto pose = acoustic_pose(*world, {0, 1, 0});
    REQUIRE(pose);
    CHECK(pose->position.y == Approx(11));
    CHECK(pose->rotation.y == Approx(left_turn.y));
    CHECK(pose->rotation.w == Approx(left_turn.w));
}

TEST_CASE("Acoustic falloff and cutoff match every boundary")
{
    using enum AcousticFalloff;
    struct Row {
        AcousticFalloff model;
        float rolloff, distance;
        double gain;
    };
    // minDistance 2, maxDistance 10.
    for (const auto& row : {
             Row{Inverse, 1, 0, 1},
             Row{Inverse, 1, 2, 1},
             Row{Inverse, 1, 4, 0.5},
             Row{Inverse, 1, 10, 0.2},
             Row{Inverse, 1, 50, 0.2},
             Row{Inverse, 0, 50, 1},
             Row{Linear, 1, 2, 1},
             Row{Linear, 1, 6, 0.5},
             Row{Linear, 1, 10, 0},
             Row{Linear, 0.5F, 50, 0.5},
             Row{Linear, 16, 6, 0},
             Row{Linear, 0, 50, 1},
             Row{Exponential, 1, 1, 1},
             Row{Exponential, 2, 4, 0.25},
             Row{Exponential, 1, 50, 0.2},
             Row{Exponential, 0, 50, 1},
         }) {
        CAPTURE(static_cast<int>(row.model), row.rolloff, row.distance);
        const auto result = evaluate({.pose = {{0, 0, -row.distance}},
                                      .attenuation = {.model = row.model,
                                                      .min_distance = 2,
                                                      .max_distance = 10,
                                                      .rolloff = row.rolloff}},
                                     perspective());
        CHECK(result.distance == row.distance);
        CHECK(result.gains.left == Approx(row.gain).margin(1e-6));
        CHECK(result.gains.right == Approx(row.gain).margin(1e-6));
    }
    for (const auto& [distance, gain] :
         {std::pair{10.F, 1.}, {12.5F, 0.84375}, {15.F, 0.5}, {20.F, 0.}, {99.F, 0.}}) {
        CAPTURE(distance);
        CHECK(evaluate({.pose = {{0, 0, -distance}},
                        .attenuation = {.max_distance = 10, .silence_distance = 20, .rolloff = 0}},
                       perspective())
                  .cutoff_gain == Approx(gain).margin(1e-6));
    }
}

TEST_CASE("Acoustic cones use full opening angles and taper near the source")
{
    struct Row {
        AcousticCone cone;
        float listener_angle, distance;
        double gain;
    };
    for (const auto& row : {
             Row{{}, 180, 2, 1},
             Row{{90, 180, 0.2F}, 0, 2, 1},
             Row{{90, 180, 0.2F}, 44.9F, 2, 1},
             Row{{90, 180, 0.2F}, 67.5F, 2, 0.6},
             Row{{90, 180, 0.2F}, 90.1F, 2, 0.2},
             Row{{90, 180, 0.2F}, 180, 2, 0.2},
             Row{{180, 180, 0}, 89.9F, 2, 1},
             Row{{180, 180, 0}, 90.1F, 2, 0},
             Row{{0, 0, 0}, 180, 0, 1},
             Row{{0, 0, 0}, 180, 0.5F, 0.5},
             Row{{0, 0, 0}, 180, 1, 0},
         }) {
        CAPTURE(row.cone.inner_degrees, row.listener_angle, row.distance);
        // The source sits ahead of the listener, turned away from facing it.
        const auto result = evaluate(
            {.pose = {{0, 0, -row.distance}, euler_yxz_degrees({0, 180 + row.listener_angle, 0})},
             .attenuation = {.rolloff = 0},
             .cone = row.cone},
            perspective());
        CHECK(result.gains.left == Approx(row.gain).margin(1e-5));
    }
    // An exactly axis-aligned hard boundary belongs to the inside.
    CHECK(evaluate({.pose = {{2, 0, 0}}, .cone = {180, 180, 0}}, perspective()).cone_gain == 1);
}

TEST_CASE("Acoustic weights, silence and invalid input")
{
    const AcousticSource source{.pose = {{1, 0, 0}}};
    const auto weighted = evaluate_acoustics(source, perspective(), 0.5F, 0.5F);
    REQUIRE(weighted);
    CHECK(weighted->gains.left == Approx(0.05));
    CHECK(weighted->gains.right == Approx(0.25));
    const auto unheard = evaluate_acoustics(source, std::nullopt);
    REQUIRE(unheard);
    CHECK(unheard->gains == StereoGains{0, 0});

    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(evaluate_acoustics(source, perspective(), nan));
    CHECK_FALSE(evaluate_acoustics(source, perspective(), 1, 1.1F));
    CHECK_FALSE(evaluate_acoustics({.numeric_pan = 0.1F}, perspective()));
    CHECK_FALSE(evaluate_acoustics({.pose = {{nan, 0, 0}}}, perspective()));
    CHECK_FALSE(evaluate_acoustics({.pose = {{}, {0, 0, 0, 0}}}, perspective()));
    for (const AcousticAttenuation& invalid :
         {AcousticAttenuation{.min_distance = 0}, AcousticAttenuation{.min_distance = 100},
          AcousticAttenuation{.max_distance = 100'001}, AcousticAttenuation{.rolloff = 16.1F},
          AcousticAttenuation{.rolloff = nan}, AcousticAttenuation{.silence_distance = 100}})
        CHECK_FALSE(valid_attenuation(invalid));
    CHECK(valid_attenuation({.max_distance = 100'000, .rolloff = 16}));
    for (const AcousticCone& invalid : {AcousticCone{-1, 360, 0}, AcousticCone{91, 90, 0},
                                        AcousticCone{0, 361, 0}, AcousticCone{0, 90, nan}})
        CHECK_FALSE(valid_cone(invalid));
}

} // namespace
} // namespace noveltea::core
