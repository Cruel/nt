#include "noveltea/core/reactive_driver.hpp"
#include "../support/count_cpp_allocations.hpp"

#include <cmath>
#include <cstdio>

int main()
{
    using namespace noveltea;
    using namespace noveltea::core;
    const ReactiveDriver drivers[]{
        {ReactiveProperty::Position,
         {},
         LayoutClockDomain::Gameplay,
         PointerParallax{Vec3{3, 4, 5}, 2, 100}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, .5, 2}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, 1, 2}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, 2, 2}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSmoothDamp{50, 2}},
        {ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, NoiseDrift{3, Vec3{1, 2, 3}}},
        {ReactiveProperty::MaterialParameter, "a_long_material_parameter",
         LayoutClockDomain::Gameplay, PointerParallax{3., 2, 100}},
        {ReactiveProperty::MaterialParameter, "a_long_material_parameter",
         LayoutClockDomain::Gameplay, ReactiveSpring{100, .5, 2}},
        {ReactiveProperty::MaterialParameter, "a_long_material_parameter",
         LayoutClockDomain::Gameplay, ReactiveSmoothDamp{50, 2}},
        {ReactiveProperty::MaterialParameter, "a_long_material_parameter",
         LayoutClockDomain::Gameplay, NoiseDrift{3, 1.}},
        {ReactiveProperty::Position,
         {},
         LayoutClockDomain::Gameplay,
         SpeechReactive{SpeechSyncMode::Auto, {}, .03, 1, 35, 140, Vec3{1, 2, 3}}},
        {ReactiveProperty::MaterialParameter, "a_long_material_parameter",
         LayoutClockDomain::Gameplay,
         SpeechReactive{SpeechSyncMode::Voice, {}, .03, 1, 35, 140, 1.}},
    };

    double checksum = 0;
    for (const auto& driver : drivers) {
        ReactiveFilterState state;
        count_allocations = true;
        for (int i = 0; i < 1024; ++i) {
            const auto input = static_cast<float>(i % 13 - 6);
            const ReactiveValue target = driver.property == ReactiveProperty::MaterialParameter
                                             ? ReactiveValue{static_cast<double>(input)}
                                             : ReactiveValue{Vec3{input, 2 * input, -input}};
            const auto sample =
                step_reactive_driver(driver, state, target, {1, -1}, .016, 17, i % 127 == 0,
                                     {true, std::abs(input) / 6., 0, i % 113 == 0});
            checksum += std::holds_alternative<double>(sample) ? std::get<double>(sample)
                                                               : std::get<Vec3>(sample).x;
        }
        count_allocations = false;
    }
    if (allocations != 0 || !std::isfinite(checksum) || checksum == 0) {
        std::fprintf(stderr, "Reactive update allocations: %zu, checksum: %g\n", allocations,
                     checksum);
        return 1;
    }
    std::printf("12,288 reactive driver samples, zero C++ heap allocations\n");
    return 0;
}
