#include "noveltea/animation/tween_service.hpp"
#include "noveltea/core/motion_track.hpp"
#include "noveltea/core/reactive_driver.hpp"
#include "../support/count_cpp_allocations.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>

using namespace noveltea;
using namespace noveltea::core;
using namespace noveltea::animation;
using namespace std::chrono_literals;

namespace {
template<typename F>
void measure(const char* name, int iterations, F operation, bool require_no_allocations = false)
{
    allocations = 0;
    double checksum = 0;
    const auto start = std::chrono::steady_clock::now();
    count_allocations = true;
    for (int i = 0; i < iterations; ++i)
        checksum += operation(i);
    count_allocations = false;
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto ns = std::chrono::duration<double, std::nano>(elapsed).count();
    std::printf("%s,%d,%.3f,%zu,%.12g\n", name, iterations, ns / iterations, allocations, checksum);
    if (!std::isfinite(checksum) || (require_no_allocations && allocations != 0))
        std::abort();
}

void scalar()
{
    TweenService service;
    std::array<TweenHandle, 64> handles;
    measure("scalar-start", static_cast<int>(handles.size()), [&](int i) {
        auto handle = service.start_scalar({0, 1, 60s, static_cast<TweenEasing>(i % 31)});
        if (!handle)
            std::abort();
        handles[i] = handle.value();
        return 1.;
    });
    measure("scalar-frame-64", 1024, [&](int) {
        service.advance(16ms);
        double total = 0;
        for (const auto handle : handles) {
            auto sample = service.sample(handle);
            if (!sample || sample->completed)
                std::abort();
            total += sample->value;
        }
        return total;
    });
}

void reactive(const char* name, bool springs, bool damping_drivers)
{
    const ReactiveDriver spring{
        ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, .5, 2}};
    const ReactiveDriver damping{
        ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSmoothDamp{50, 2}};
    std::array<ReactiveFilterState, 64> states{};
    measure(
        name, 4096,
        [&](int frame) {
            double total = 0;
            for (std::size_t i = 0; i < states.size(); ++i) {
                const auto input = static_cast<float>((frame + static_cast<int>(i)) % 13 - 6);
                const bool use_spring = springs && (!damping_drivers || i % 2);
                const auto sample = step_reactive_driver(use_spring ? spring : damping, states[i],
                                                         Vec3{input, 2 * input, -input}, {1, -1},
                                                         .016, 17, frame % 127 == 0);
                total += std::get<Vec3>(sample).x;
            }
            return total;
        },
        true);
}

MotionTrack nested_track(int count)
{
    const MotionChannel channel{{}, MotionProperty::Position, {}};
    const MotionSegment leaf{
        100,
        MotionKeyframes{channel, {{0, Vec3{0, 0, 0}}, {50, Vec3{5, 0, 0}}, {100, Vec3{10, 0, 0}}}}};
    std::vector<StageNodePath> targets;
    for (int i = 0; i < count; ++i)
        targets.push_back({StageNodeId::create("target-" + std::to_string(i)).value()});
    const auto duration = 100 + count - 1;
    const MotionSegment stagger{duration, MotionStagger{1, {leaf}, targets}};
    return {MotionTrackId::create("benchmark").value(),
            duration * 2,
            {duration * 2, MotionSequence{{stagger, stagger}}}};
}

void motion(int count, const char* owning_name, const char* prepare_name, const char* first_name,
            const char* prepared_name)
{
    const auto track = nested_track(count);
    constexpr int samples = 5000;
    const auto time = [&](int i) { return (i * 97 % (track.duration_ms + 1)) + .125; };
    measure(owning_name, samples, [&](int i) {
        const auto result = evaluate_motion_track_at(track, time(i));
        if (!result)
            std::abort();
        double total = 0;
        for (const auto& [channel, contribution] : result.value().channels)
            total += 1 + std::get<Vec3>(contribution.value).x;
        return total;
    });
#ifndef NOVELTEA_BENCH_LEGACY
    measure(prepare_name, 200, [&](int) {
        const auto definition = prepare_motion_track(track);
        if (!definition)
            std::abort();
        return 1.;
    });
    const auto definition = prepare_motion_track(track);
    if (!definition)
        std::abort();
    measure(first_name, 200, [&](int i) {
        auto evaluator = definition.value();
        const auto result = evaluator.sample_at(time(i));
        if (!result)
            std::abort();
        return static_cast<double>(result.value().channels.size());
    });
    auto evaluator = definition.value();
    if (!evaluator.sample_at(0))
        std::abort();
    measure(
        prepared_name, samples,
        [&](int i) {
            const auto result = evaluator.sample_at(time(i));
            if (!result)
                std::abort();
            double total = 0;
            for (const auto& contribution : result.value().channels)
                total += 1 + std::get<Vec3>(contribution.sample.value).x;
            return total;
        },
        true);
#endif
}
} // namespace

int main(int argc, char** argv)
{
    std::puts("workload,iterations,ns_per_iteration,cpp_allocations,checksum");
    if (argc == 2 && std::string_view(argv[1]) == "reactive") {
        reactive("reactive-frame-64", true, true);
        reactive("reactive-spring-frame-64", true, false);
        reactive("reactive-damp-frame-64", false, true);
        return 0;
    }
    scalar();
    reactive("reactive-frame-64", true, true);
    reactive("reactive-spring-frame-64", true, false);
    reactive("reactive-damp-frame-64", false, true);
    motion(2, "motion-small-owning", "motion-small-prepare", "motion-small-first",
           "motion-small-prepared");
    motion(64, "motion-large-owning", "motion-large-prepare", "motion-large-first",
           "motion-large-prepared");
}
