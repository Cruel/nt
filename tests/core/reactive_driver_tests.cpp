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
