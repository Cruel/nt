#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "noveltea/animation/tween_service.hpp"
#include "../support/twink_legacy_easing_reference.hpp"

#include <limits>

using namespace noveltea::animation;

TEST_CASE("TweenService advances retained scalar samples through Twink")
{
    TweenService tweens;
    const auto started =
        tweens.start_scalar({.from = 2.0f, .to = 10.0f, .duration = std::chrono::seconds{1}});
    REQUIRE(started);
    const auto handle = *started.value_if();

    tweens.advance(std::chrono::milliseconds{250});
    const auto quarter = tweens.sample(handle);
    REQUIRE(quarter);
    CHECK(quarter->value == Catch::Approx(4.0f));
    CHECK(quarter->normalized_time == Catch::Approx(0.25f));
    CHECK_FALSE(quarter->completed);

    tweens.advance(std::chrono::milliseconds{750});
    const auto complete = tweens.sample(handle);
    REQUIRE(complete);
    CHECK(complete->value == Catch::Approx(10.0f));
    CHECK(complete->normalized_time == Catch::Approx(1.0f));
    CHECK(complete->completed);
    CHECK(tweens.active_count() == 0);
    CHECK(tweens.release(handle));

    tweens.advance(std::chrono::microseconds{0});
    CHECK_FALSE(tweens.sample(handle));
}

TEST_CASE("TweenService supports independent backend-local tracks")
{
    TweenService tweens;
    const auto first =
        tweens.start_scalar({.from = 0.0f, .to = 1.0f, .duration = std::chrono::seconds{1}});
    const auto second =
        tweens.start_scalar({.from = 10.0f, .to = 20.0f, .duration = std::chrono::seconds{2}});
    REQUIRE(first);
    REQUIRE(second);

    tweens.advance(std::chrono::milliseconds{500});
    REQUIRE(tweens.sample(*first.value_if()));
    REQUIRE(tweens.sample(*second.value_if()));
    CHECK(tweens.sample(*first.value_if())->value == Catch::Approx(0.5f));
    CHECK(tweens.sample(*second.value_if())->value == Catch::Approx(12.5f));
    CHECK(tweens.active_count() == 2);

    CHECK(tweens.cancel(*first.value_if()));
    CHECK_FALSE(tweens.sample(*first.value_if()));
    CHECK(tweens.active_count() == 1);
}

TEST_CASE("TweenService rejects invalid endpoints and negative duration")
{
    TweenService tweens;
    const auto invalid_value = tweens.start_scalar({.from = std::numeric_limits<float>::infinity(),
                                                    .to = 1.0f,
                                                    .duration = std::chrono::seconds{1}});
    REQUIRE_FALSE(invalid_value);
    CHECK(invalid_value.error().code == "animation.tween_spec_invalid");

    const auto invalid_duration =
        tweens.start_scalar({.from = 0.0f, .to = 1.0f, .duration = std::chrono::microseconds{-1}});
    REQUIRE_FALSE(invalid_duration);
    CHECK(invalid_duration.error().code == "animation.tween_spec_invalid");
}

TEST_CASE("TweenService resolves zero-duration tracks without a backend tick")
{
    TweenService tweens;
    const auto started = tweens.start_scalar({.from = 3.0f, .to = 7.0f});
    REQUIRE(started);

    const auto sample = tweens.sample(*started.value_if());
    REQUIRE(sample);
    CHECK(sample->value == Catch::Approx(7.0f));
    CHECK(sample->normalized_time == Catch::Approx(1.0f));
    CHECK(sample->completed);
}

TEST_CASE("TweenService exposes Twink easing without exposing Twink types")
{
    TweenService tweens;
    const auto started = tweens.start_scalar({.from = 0.0f,
                                              .to = 1.0f,
                                              .duration = std::chrono::seconds{1},
                                              .easing = TweenEasing::QuadraticIn});
    REQUIRE(started);

    tweens.advance(std::chrono::milliseconds{500});
    const auto sample = tweens.sample(*started.value_if());
    REQUIRE(sample);
    CHECK(sample->value == Catch::Approx(0.25f));
    CHECK(sample->normalized_time == Catch::Approx(0.5f));
}

TEST_CASE("TweenService samples independent of clock partition")
{
    TweenService single;
    TweenService partitioned;
    const ScalarTweenSpec spec{.from = 2.0f,
                               .to = 10.0f,
                               .duration = std::chrono::milliseconds{100},
                               .easing = TweenEasing::QuadraticIn};
    const auto a = single.start_scalar(spec);
    const auto b = partitioned.start_scalar(spec);
    REQUIRE(a);
    REQUIRE(b);
    single.advance(std::chrono::milliseconds{25});
    partitioned.advance(std::chrono::milliseconds{10});
    partitioned.advance(std::chrono::milliseconds{15});
    const auto first = single.sample(*a.value_if());
    const auto second = partitioned.sample(*b.value_if());
    REQUIRE(first);
    REQUIRE(second);
    CHECK(first->value == second->value);
    CHECK(first->normalized_time == second->normalized_time);
    single.advance(std::chrono::microseconds{74999});
    partitioned.advance(std::chrono::microseconds{74999});
    CHECK_FALSE(single.sample(*a.value_if())->completed);
    CHECK_FALSE(partitioned.sample(*b.value_if())->completed);
    single.advance(std::chrono::microseconds{1});
    partitioned.advance(std::chrono::microseconds{1});
    CHECK(single.sample(*a.value_if())->completed);
    CHECK(partitioned.sample(*b.value_if())->completed);
    CHECK(single.sample(*a.value_if())->value == spec.to);
    CHECK(partitioned.sample(*b.value_if())->value == spec.to);
}

TEST_CASE("TweenService retains exact completion and invalidates cancelled or reset handles")
{
    TweenService tweens;
    const ScalarTweenSpec spec{
        .from = -3.25f, .to = 7.125f, .duration = std::chrono::microseconds{7}};
    const auto started = tweens.start_scalar(spec);
    REQUIRE(started);
    const auto handle = *started.value_if();
    CHECK_FALSE(tweens.release(handle));
    tweens.advance(std::chrono::microseconds{-100});
    REQUIRE(tweens.sample(handle));
    CHECK(tweens.sample(handle)->value == spec.from);
    tweens.advance(std::chrono::microseconds::max());
    REQUIRE(tweens.sample(handle));
    CHECK(tweens.sample(handle)->value == spec.to);
    CHECK(tweens.sample(handle)->normalized_time == 1);
    CHECK(tweens.sample(handle)->completed);
    tweens.advance(std::chrono::seconds{1});
    REQUIRE(tweens.sample(handle));
    CHECK(tweens.sample(handle)->value == spec.to);
    CHECK(tweens.release(handle));
    CHECK_FALSE(tweens.sample(handle));
    CHECK_FALSE(tweens.release(handle));

    const auto cancelled = tweens.start_scalar(spec);
    REQUIRE(cancelled);
    CHECK(tweens.cancel(*cancelled.value_if()));
    CHECK_FALSE(tweens.sample(*cancelled.value_if()));
    CHECK_FALSE(tweens.cancel(*cancelled.value_if()));
    const auto reset = tweens.start_scalar(spec);
    REQUIRE(reset);
    tweens.reset();
    CHECK_FALSE(tweens.sample(*reset.value_if()));
    const auto fresh = tweens.start_scalar(spec);
    REQUIRE(fresh);
    CHECK_FALSE(tweens.sample(*reset.value_if()));
    CHECK(tweens.active_count() == 1);
}

TEST_CASE("TweenService scalar presets match the independent legacy easing reference")
{
    TweenService tweens;
    for (const auto& reference : noveltea::test::legacy_easing_references<TweenEasing>()) {
        CAPTURE(static_cast<int>(reference.preset));
        const auto started = tweens.start_scalar({.from = 0,
                                                  .to = 1,
                                                  .duration = std::chrono::milliseconds{100},
                                                  .easing = reference.preset});
        REQUIRE(started);
        const auto handle = *started.value_if();
        for (std::size_t step = 0; step < reference.samples.size(); ++step) {
            CAPTURE(step);
            const auto sample = tweens.sample(handle);
            REQUIRE(sample);
            CHECK(sample->value == Catch::Approx(reference.samples[step]).epsilon(0).margin(1e-5));
            CHECK(sample->completed == (step == 100));
            if (step < 100)
                tweens.advance(std::chrono::milliseconds{1});
        }
        CHECK(tweens.release(handle));
    }
}

TEST_CASE("TweenService rejects durations beyond canonical time and clamps large deltas exactly")
{
    using Microseconds = std::chrono::microseconds;
    constexpr auto maximum = Microseconds{std::numeric_limits<std::int64_t>::max() / 1000};
    TweenService tweens;
    const auto oversized = tweens.start_scalar({.duration = maximum + Microseconds{1}});
    REQUIRE_FALSE(oversized);
    CHECK(oversized.error().code == "animation.tween_spec_invalid");
    CHECK(tweens.active_count() == 0);

    const auto started = tweens.start_scalar({.from = -1, .to = 2, .duration = maximum});
    REQUIRE(started);
    const auto handle = *started.value_if();
    tweens.advance(maximum - Microseconds{1});
    REQUIRE(tweens.sample(handle));
    CHECK_FALSE(tweens.sample(handle)->completed);
    tweens.advance(Microseconds::min());
    CHECK_FALSE(tweens.sample(handle)->completed);
    tweens.advance(Microseconds::max());
    CHECK(tweens.sample(handle) == ScalarTweenSample{2, 1, true});
    CHECK(tweens.release(handle));
    CHECK_FALSE(tweens.sample(handle));
}

TEST_CASE("TweenService reconstructs the viewport diagnostic fade at identical elapsed time")
{
    using namespace std::chrono_literals;
    const ScalarTweenSpec fade{
        .from = 1, .to = 0, .duration = 500ms, .easing = TweenEasing::SineInOut};
    TweenService live;
    const auto started = live.start_scalar(fade);
    REQUIRE(started);
    const auto handle = *started.value_if();
    live.advance(125ms);
    REQUIRE(live.sample(handle));
    CHECK(live.sample(handle)->value == Catch::Approx(0.85355339f));
    CHECK(live.sample(handle)->normalized_time == 0.25f);

    TweenService reconstructed;
    const auto replay = reconstructed.start_scalar(fade);
    REQUIRE(replay);
    reconstructed.advance(100ms);
    reconstructed.advance(25ms);
    CHECK(reconstructed.sample(*replay.value_if()) == live.sample(handle));
    live.advance(375ms);
    CHECK(live.sample(handle) == ScalarTweenSample{0, 1, true});
    CHECK(live.release(handle));
    CHECK_FALSE(live.sample(handle));
}

TEST_CASE("TweenService preserves overshoot and saturates only unrepresentable float samples")
{
    using namespace std::chrono_literals;
    TweenService tweens;
    const auto ordinary = tweens.start_scalar(
        {.from = 0, .to = 1, .duration = 100ms, .easing = TweenEasing::BackOut});
    const auto extreme = tweens.start_scalar({.from = 0,
                                              .to = std::numeric_limits<float>::max(),
                                              .duration = 100ms,
                                              .easing = TweenEasing::BackOut});
    REQUIRE(ordinary);
    REQUIRE(extreme);
    tweens.advance(60ms);
    REQUIRE(tweens.sample(*ordinary.value_if()));
    CHECK(tweens.sample(*ordinary.value_if())->value > 1);
    CHECK(tweens.sample(*ordinary.value_if())->normalized_time == 0.6f);
    CHECK_FALSE(tweens.sample(*ordinary.value_if())->completed);
    REQUIRE(tweens.sample(*extreme.value_if()));
    CHECK(tweens.sample(*extreme.value_if())->value == std::numeric_limits<float>::max());
    CHECK_FALSE(tweens.sample(*extreme.value_if())->completed);
    tweens.advance(40ms);
    CHECK(tweens.sample(*ordinary.value_if()) == ScalarTweenSample{1, 1, true});
    CHECK(tweens.sample(*extreme.value_if()) ==
          ScalarTweenSample{std::numeric_limits<float>::max(), 1, true});
}
