#include "noveltea/core/reactive_driver.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "../support/count_cpp_allocations.hpp"

#include <cmath>
#include <cstdio>

namespace {
// Two ambient entries with different periods, sampled into one retained Node.
bool ambient_entries_allocate_nothing()
{
    using namespace noveltea;
    using namespace noveltea::core;
    const auto prepare = [](const char* name, std::int64_t period, MotionBlend blend) {
        const auto leaf = [&](MotionProperty property, MotionValue from, MotionValue to) {
            return MotionSegment{period,
                                 MotionKeyframes{{{}, property, {}}, {{0, from}, {period, to}}}};
        };
        return prepare_motion_track(
            {.id = MotionTrackId::create(name).value(),
             .duration_ms = period,
             .root = {period,
                      MotionParallel{{leaf(MotionProperty::Opacity, 0., .5),
                                      leaf(MotionProperty::Position, Vec3{}, Vec3{1, 2, 3})}}},
             .loop = MotionTrackLoop::Loop,
             .blend = blend});
    };
    auto additive = prepare("additive", 400, MotionBlend::Additive);
    auto replace = prepare("replace", 1000, MotionBlend::Replace);
    if (!additive || !replace)
        return false;
    const MountedStage stage{continuous_stage_mount_key(StageId::create("stage").value()),
                             StageId::create("stage").value(), StageSpace::Canvas2D};
    const auto node = StageOccurrenceId::from_number(1);
    StageMotionNodeSamples samples;
    const auto evaluate = [&](double time) {
        samples.begin_ambient_sample();
        for (const auto* track : {&additive.value(), &replace.value()}) {
            const auto sample = track->sample_at(time);
            if (!sample)
                return false;
            accumulate_motion_track_sample(stage, node, MotionTrackRefKind::Record, sample.value(),
                                           false, samples);
        }
        samples.finish_ambient_sample();
        return samples.opacity.at(node).additive <= .5 &&
               samples.eval.motion_additive.at(node).position->x <= 1;
    };
    bool valid = evaluate(0);
    allocations = 0;
    count_allocations = true;
    for (int i = 0; i < 1024; ++i)
        valid = evaluate(i * 17.) && valid;
    count_allocations = false;
    if (allocations != 0)
        std::fprintf(stderr, "Ambient entry evaluation allocations: %zu\n", allocations);
    return valid && allocations == 0;
}

// An animated input that reaches a transform and a mapped Stage parameter.
bool animated_inputs_allocate_nothing()
{
    using namespace noveltea;
    using namespace noveltea::core;
    const std::string input = "a_long_composition_input_name";
    const MotionTrack track{
        .id = MotionTrackId::create("input").value(),
        .duration_ms = 1000,
        .root = {1000, MotionKeyframes{{{}, MotionProperty::CompositionInput, input},
                                       {{0, 0.}, {1000, 1.}}}},
        .loop = MotionTrackLoop::Loop};
    MountedStage stage{continuous_stage_mount_key(StageId::create("stage").value()),
                       StageId::create("stage").value(), StageSpace::Canvas2D};
    const auto occurrence = StageOccurrenceId::from_number(1);
    MountedStageNode node{.key = {stage.key, {}},
                          .authored = {StageId::create("stage").value(), {}},
                          .occurrence = occurrence};
    node.attachments.emplace_back(Compositing{});
    node.flatten = true;
    node.motion.push_back({AmbientMotionEntryId::create("entry").value(),
                           MotionTrackRef{MotionTrackRefKind::Record, track.id}});
    stage.nodes.push_back(std::move(node));
    stage.input_routes[0].emplace(
        input, StageInputRoutes{
                   .routes = {{.property = MotionProperty::StageParameter,
                               .parameter = std::string(stage_blur_parameter),
                               .mapping = CompositionResponseMapping{input, {0, 1}, {0., 32.}}},
                              {.property = MotionProperty::MaterialParameter,
                               .parameter = "a_long_material_parameter"},
                              {.property = MotionProperty::Position,
                               .mapping = CompositionResponseMapping{
                                   input, {0, 1}, {Vec3{}, Vec3{1, 2, 3}}}}}});
    StageSnapshot snapshot;
    snapshot.motion_tracks.emplace(track.id, track);
    snapshot.stages.push_back(std::move(stage));
    LogicalStageMotionTimeline timeline;
    timeline.reconcile(&snapshot, {});
    StageMotionNodeSamples samples;
    const auto evaluate = [&](int time) {
        if (!timeline.sample_into(snapshot, {.gameplay_time = std::chrono::milliseconds{time}},
                                  samples) ||
            !samples.eval.inputs.contains(occurrence))
            return false;
        const auto& values = samples.eval.inputs.at(occurrence);
        return values.transform.position && values.parameters.size() == 1 &&
               samples.material_parameters.at(occurrence).size() == 1;
    };
    bool valid = evaluate(0);
    allocations = 0;
    count_allocations = true;
    for (int i = 0; i < 1024; ++i)
        valid = evaluate(i * 17) && valid;
    count_allocations = false;
    samples.begin_ambient_sample();
    samples.finish_ambient_sample();
    valid = valid && samples.eval.inputs.empty() && samples.eval.input_motion.empty() &&
            samples.material_parameters.empty();
    if (!valid || allocations != 0)
        std::fprintf(stderr, "Animated input evaluation allocations: %zu, valid: %d\n", allocations,
                     valid);
    return valid && allocations == 0;
}
} // namespace

int main()
{
    if (!animated_inputs_allocate_nothing())
        return 1;
    if (!ambient_entries_allocate_nothing())
        return 1;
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
