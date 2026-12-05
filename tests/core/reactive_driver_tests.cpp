#include "noveltea/core/reactive_driver.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;

namespace {
ReactiveDriver scalar_driver(decltype(ReactiveDriver::filter) filter)
{
    return {ReactiveProperty::MaterialParameter, "strength", LayoutClockDomain::Gameplay,
            std::move(filter)};
}
double sample(const ReactiveDriver& driver, ReactiveFilterState& state, double target, double dt,
              bool scrub = false)
{
    return std::get<double>(step_reactive_driver(driver, state, target, {1, 0}, dt, 17, scrub));
}
} // namespace

TEST_CASE("Reactive driver validation rejects nonfinite and incorrectly typed parameters",
          "[reactive-driver]")
{
    CHECK(valid_reactive_driver(scalar_driver(PointerParallax{2.0, 1, 0})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(PointerParallax{Vec3{1, 1, 1}, 1, 0})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(ReactiveSpring{0, 1, 1})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(ReactiveSpring{1, -1, 1})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(ReactiveSmoothDamp{0, {}})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(NoiseDrift{1, -1.0})));
    CHECK_FALSE(valid_reactive_driver(
        scalar_driver(NoiseDrift{std::numeric_limits<double>::infinity(), 1.0})));
}

TEST_CASE("Reactive filters clamp frame hitches and scrub exactly neutral", "[reactive-driver]")
{
    const ReactiveDriver drivers[]{
        scalar_driver(PointerParallax{2.0, 1, 40}),
        scalar_driver(ReactiveSpring{100, 0.5, 3}),
        scalar_driver(ReactiveSmoothDamp{100, 10}),
        scalar_driver(NoiseDrift{2, 0.5}),
    };
    for (const auto& driver : drivers) {
        ReactiveFilterState a, b;
        CHECK(sample(driver, a, 0, 0) == 0);
        CHECK(sample(driver, b, 0, 0) == 0);
        CHECK(sample(driver, a, 2, 8) == sample(driver, b, 2, 0.1));
        CHECK(sample(driver, a, 2, 0.1, true) == 0);
        CHECK(sample(driver, a, 100, 100, true) == 0);
        CHECK(sample(driver, a, 100, 0.1) == 0);
    }
}

TEST_CASE("Reactive smooth damp obeys speed cap and spring bounds displacement",
          "[reactive-driver]")
{
    ReactiveFilterState state;
    const auto damp = scalar_driver(ReactiveSmoothDamp{50, 2});
    CHECK(sample(damp, state, 0, 0) == 0);
    CHECK(sample(damp, state, 10, 0.1) == Approx(-9.8));
    state = {};
    const auto spring = scalar_driver(ReactiveSpring{100, 1, 2});
    CHECK(sample(spring, state, 0, 0) == 0);
    CHECK(std::abs(sample(spring, state, 100, 0.1)) <= 2);
}

TEST_CASE("Reactive first-order damping retains its time constant and radial vector speed cap",
          "[reactive-driver]")
{
    ReactiveFilterState state;
    const auto scalar = scalar_driver(ReactiveSmoothDamp{100, {}});
    CHECK(sample(scalar, state, 0, 0) == 0);
    CHECK(sample(scalar, state, 10, .1) == Approx(-3.678794411714423).margin(1e-9));
    CHECK(sample(scalar, state, 10, .05) == Approx(-2.231301601484298).margin(1e-9));
    CHECK(sample(scalar, state, 5, 0) == Approx(2.768698398515702).margin(1e-9));
    CHECK(sample(scalar, state, 5, -1) == Approx(2.768698398515702).margin(1e-9));
    CHECK(sample(scalar, state, 5, std::numeric_limits<double>::infinity()) ==
          Approx(2.768698398515702).margin(1e-9));
    CHECK(sample(scalar, state, std::numeric_limits<double>::quiet_NaN(), .1) == 0);
    CHECK(sample(scalar, state, 12, .1) == 0);

    const ReactiveDriver vector{
        ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSmoothDamp{50, 2}};
    const auto step = [&](Vec3 target, double dt, bool scrub = false) {
        return std::get<Vec3>(step_reactive_driver(vector, state, target, {}, dt, 17, scrub));
    };
    state = {};
    CHECK(step({}, 0) == Vec3{});
    auto offset = step({3, 4, 0}, .1);
    CHECK(offset.x == Approx(-2.88).margin(1e-6));
    CHECK(offset.y == Approx(-3.84).margin(1e-6));
    CHECK(offset.z == 0);
    offset = step({3, 4, 0}, .1);
    CHECK(offset.x == Approx(-2.76).margin(1e-6));
    CHECK(offset.y == Approx(-3.68).margin(1e-6));
    CHECK(step({3, 4, 0}, .1, true) == Vec3{});
    CHECK(step({8, 6, 4}, .1) == Vec3{});
}

TEST_CASE("Reactive pointer parallax clamps before first-order smoothing", "[reactive-driver]")
{
    ReactiveFilterState state;
    const ReactiveDriver driver{ReactiveProperty::Position,
                                {},
                                LayoutClockDomain::Gameplay,
                                PointerParallax{Vec3{3, 4, 9}, 2, 100}};
    const auto step = [&](double dt) {
        return std::get<Vec3>(step_reactive_driver(driver, state, Vec3{}, {1, 1}, dt, 17));
    };
    CHECK(step(0) == Vec3{});
    const auto offset = step(.1);
    CHECK(offset.x == Approx(.7585446705942692).margin(1e-6));
    CHECK(offset.y == Approx(1.0113928941256922).margin(1e-6));
    CHECK(offset.z == 0);
    CHECK(step(0) == offset);
    state = {};
    const auto immediate = scalar_driver(PointerParallax{3., 2, 0});
    CHECK(sample(immediate, state, 0, 0) == 0);
    CHECK(sample(immediate, state, 0, .01) == 2);
}

TEST_CASE("Reactive springs retain analytical responses and vector displacement constraints",
          "[reactive-driver]")
{
    // Unit step from rest, natural frequency 10 rad/s, evaluated after 0.1 s.
    const std::array<std::pair<double, double>, 4> references{{
        {.5, -.6597001533917017},
        {1, -.7357588823428847},
        {1.0000001, -.7357588823428847},
        {2, -.8222634239018094},
    }};
    for (const auto& [ratio, expected] : references) {
        CAPTURE(ratio);
        ReactiveFilterState state;
        const auto driver = scalar_driver(ReactiveSpring{100, ratio, 10});
        CHECK(sample(driver, state, 0, 0) == 0);
        CHECK(sample(driver, state, 1, .1) == Approx(expected).margin(1e-7));
    }
    ReactiveFilterState state;
    const ReactiveDriver driver{
        ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, 1, 2}};
    const auto step = [&](Vec3 target, double dt) {
        return std::get<Vec3>(step_reactive_driver(driver, state, target, {}, dt, 17));
    };
    CHECK(step({}, 0) == Vec3{});
    auto offset = step({3, 4, 0}, .1);
    CHECK(offset.x == Approx(-1.2).margin(1e-6));
    CHECK(offset.y == Approx(-1.6).margin(1e-6));
    offset = step({3, 4, 0}, .1);
    CHECK(offset.x == Approx(-.8829106588114616).margin(1e-6));
    CHECK(offset.y == Approx(-1.1772142117486155).margin(1e-6));
    CHECK(offset.z == 0);
}

TEST_CASE("Reactive drift is deterministic and bounded with an occurrence-independent seed",
          "[reactive-driver]")
{
    const StageNodeKey key{{RoomPresentationOwner{RoomId::create("room").value()},
                            StageMountSlotId::create("slot").value()},
                           {{}, {StageNodeId::create("node").value()}}};
    auto other = key;
    other.address.terminal.push_back(StageNodeId::create("child").value());
    const auto seed = reactive_driver_seed(key, 0);
    CHECK(seed == reactive_driver_seed(key, 0));
    CHECK(seed != reactive_driver_seed(key, 1));
    CHECK(seed != reactive_driver_seed(other, 0));
    ReactiveFilterState a, b, distinct;
    const auto driver = scalar_driver(NoiseDrift{3, 0.5});
    bool different = false;
    for (int i = 0; i < 100; ++i) {
        const auto first = std::get<double>(step_reactive_driver(driver, a, 0.0, {}, 0.016, seed));
        CHECK(first == std::get<double>(step_reactive_driver(driver, b, 0.0, {}, 0.016, seed)));
        const auto alternative = std::get<double>(
            step_reactive_driver(driver, distinct, 0.0, {}, 0.016, reactive_driver_seed(key, 1)));
        different |= first != alternative;
        CHECK(std::abs(first) <= 0.5);
    }
    CHECK(different);
}
