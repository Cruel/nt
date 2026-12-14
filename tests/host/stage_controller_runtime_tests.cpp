#include "host/stage_controller_clock.hpp"
#include "noveltea/script/stage_controller_context.hpp"

#include <catch2/catch_test_macros.hpp>

namespace noveltea::host {
namespace {

using namespace std::chrono_literals;
using core::LayoutClockDomain;

TEST_CASE("Controller Model channel arbitration follows owner merge order", "[model-controller]")
{
    const auto occurrence = core::StageOccurrenceId::from_number(1);
    script::ControllerSamples parent, child, merged;
    parent[occurrence].model_nodes[0].position = Vec3{1, 0, 0};
    parent[occurrence].model_nodes[0].scale = Vec3{2, 2, 2};
    child[occurrence].model_clip_nodes[0].position = Vec3{3, 0, 0};
    parent[occurrence].model_clip_morphs = {{{0, 0}, .5f}, {{1, 0}, .5f}};
    child[occurrence].model_clip_morphs = {{{1, 0}, -.25f}};
    parent[occurrence].model_node_visibility = {{0, false}, {1, false}};
    child[occurrence].model_node_visibility = {{1, true}};
    script::merge_controller_samples(merged, parent);
    script::merge_controller_samples(merged, child);
    CHECK(merged.at(occurrence).model_nodes.at(0).position == Vec3{3, 0, 0});
    CHECK(merged.at(occurrence).model_nodes.at(0).scale == Vec3{2, 2, 2});
    CHECK(merged.at(occurrence).model_clip_morphs ==
          core::ModelMorphPose{{{0, 0}, .5f}, {{1, 0}, -.25f}});
    CHECK_FALSE(merged.at(occurrence).model_node_visibility.at(0));
    CHECK(merged.at(occurrence).model_node_visibility.at(1));
    child[occurrence].model_nodes[0].position = Vec3{4, 0, 0};
    merged.clear();
    script::merge_controller_samples(merged, parent);
    script::merge_controller_samples(merged, child);
    CHECK(merged.at(occurrence).model_nodes.at(0).position == Vec3{4, 0, 0});
    CHECK(child.at(occurrence).model_clip_nodes.at(0).position == Vec3{3, 0, 0});
}

TEST_CASE("Controller Light samples merge sparsely in owner order", "[lighting]")
{
    const auto occurrence = core::StageOccurrenceId::from_number(1);
    script::ControllerSamples parent, child, merged;
    parent[occurrence].light.intensity = 3.f;
    parent[occurrence].light.range = 7.f;
    child[occurrence].light.enabled = false;
    child[occurrence].light.intensity = 0.f;
    script::merge_controller_samples(merged, parent);
    script::merge_controller_samples(merged, child);
    CHECK(merged.at(occurrence).light.intensity == 0.f);
    CHECK(merged.at(occurrence).light.range == 7.f);
    CHECK(merged.at(occurrence).light.enabled == false);
    CHECK_FALSE(parent.at(occurrence).light.enabled);
}

TEST_CASE("Stage Controller clock clamps variable updates and bounds fixed-step catch-up")
{
    StageControllerClock controller;
    core::RuntimeClock clock;
    const auto frame = [&](double seconds, bool paused = false, bool suspended = false) {
        auto update = clock.advance(seconds, paused, suspended);
        REQUIRE(update);
        return update.value();
    };
    auto first = controller.advance(frame(0.025), LayoutClockDomain::Gameplay, 10);
    CHECK(first.frame_delta == 25ms);
    CHECK(first.fixed_delta == 10ms);
    CHECK(first.fixed_steps == 2);
    auto second = controller.advance(frame(0.005), LayoutClockDomain::Gameplay, 10);
    CHECK(second.fixed_steps == 1);
    auto overload = controller.advance(frame(0.087), LayoutClockDomain::Gameplay, 10);
    CHECK(overload.frame_delta == 50ms);
    CHECK(overload.fixed_steps == 8);
    CHECK(overload.overloaded);
    // The 7 ms remainder from the overloaded frame must not survive.
    CHECK(controller.advance(frame(0.003), LayoutClockDomain::Gameplay, 10).fixed_steps == 0);
    CHECK(controller.advance(frame(0.007), LayoutClockDomain::Gameplay, 10).fixed_steps == 1);

    StageControllerClock gameplay;
    StageControllerClock unscaled;
    const auto paused = frame(0.030, true);
    auto paused_gameplay = gameplay.advance(paused, LayoutClockDomain::Gameplay, 10);
    auto paused_unscaled = unscaled.advance(paused, LayoutClockDomain::UnscaledPresentation, 10);
    CHECK(paused_gameplay.frame_delta == 0ms);
    CHECK(paused_gameplay.fixed_steps == 0);
    CHECK(paused_unscaled.frame_delta == 30ms);
    CHECK(paused_unscaled.fixed_steps == 3);
    const auto resumed = frame(0.020);
    CHECK(gameplay.advance(resumed, LayoutClockDomain::Gameplay, 10).fixed_steps == 2);
    CHECK(unscaled.advance(resumed, LayoutClockDomain::UnscaledPresentation, 10).fixed_steps == 2);
    const auto suspended = frame(0.200, false, true);
    CHECK(unscaled.advance(suspended, LayoutClockDomain::UnscaledPresentation, 10).frame_delta ==
          0ms);
    CHECK(gameplay.advance(frame(0.250), LayoutClockDomain::Gameplay, 250).fixed_steps == 1);
    CHECK(gameplay.advance(frame(0.250), LayoutClockDomain::Gameplay, std::nullopt).fixed_steps ==
          0);
}

} // namespace
} // namespace noveltea::host
