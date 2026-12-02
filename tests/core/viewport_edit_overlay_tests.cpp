#include "viewport_edit_overlay.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;
using noveltea::editor_preview::ViewportEditOverlay;

namespace {
template<class T> T id(const char* value) { return T::create(value).value(); }

struct Fixture {
    StageOccurrences occurrences;
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     id<StageId>("canvas")};
    StageNodeKey child{mount.key, {{}, {id<StageNodeId>("parent"), id<StageNodeId>("sprite")}}};
    StageNodeKey inherited{mount.key, {{{id<StageNodeId>("instance")}}, {id<StageNodeId>("leaf")}}};

    Fixture()
    {
        SpatialDefinitions source;
        StageNode camera{.id = id<StageNodeId>("camera")};
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 2, 100}});
        StageNode parent{.id = id<StageNodeId>("parent")};
        parent.transform.scale = {2, 4, 1};
        parent.transform.rotation = euler_yxz_degrees({0, 0, 90});
        StageNode sprite{.id = id<StageNodeId>("sprite")};
        sprite.transform.position = {3, 5, 0};
        sprite.attachments.emplace_back(Visual{.color = Color{1, 1, 1, 1}});
        parent.children.push_back(sprite);
        const auto composition = id<CompositionId>("shared");
        source.compositions.emplace(
            composition, Composition{composition, {StageNode{.id = id<StageNodeId>("leaf")}}});
        StageNode instance{.id = id<StageNodeId>("instance")};
        instance.composition = composition;
        source.stages.emplace(mount.stage, Stage{mount.stage,
                                                 StageSpace::Canvas2D,
                                                 {camera, parent, instance},
                                                 {{{{}, {camera.id}}, ViewportOutput{}}}});
        REQUIRE(occurrences.recompose(source, {mount}));
    }
};
} // namespace

TEST_CASE("Native viewport move is a disposable parent-local transform", "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto output =
        evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(output);
    const auto* child = fixture.occurrences.resolve(fixture.child);
    REQUIRE(child);
    ViewportEditOverlay overlay;
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence, {50, 50}, 7));
    REQUIRE(overlay.update({70, 60}, 7));
    const auto sample = overlay.samples(7);
    REQUIRE(sample.size() == 1);
    const auto moved =
        evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {}, {}, sample);
    REQUIRE(moved);
    REQUIRE(output.value().sprites.size() == 1);
    REQUIRE(moved.value().sprites.size() == 1);
    CHECK(moved.value().sprites.front().corners[0].x -
              output.value().sprites.front().corners[0].x ==
          Approx(20));
    CHECK(moved.value().sprites.front().corners[0].y -
              output.value().sprites.front().corners[0].y ==
          Approx(10));
    CHECK(child->authored_transform.position == Vec3{3, 5, 0});
    const auto committed = overlay.release(7);
    REQUIRE(committed);
    CHECK(committed->source == child->authored);
    CHECK(committed->position == *sample.at(child->occurrence).position);
    CHECK(overlay.samples(7).empty());
    CHECK_FALSE(overlay.release(7));
}

TEST_CASE("Native viewport rejects inherited, canceled and superseded moves", "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto output =
        evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(output);
    const auto* child = fixture.occurrences.resolve(fixture.child);
    const auto* inherited = fixture.occurrences.resolve(fixture.inherited);
    REQUIRE(child);
    REQUIRE(inherited);
    ViewportEditOverlay overlay;
    CHECK_FALSE(
        overlay.begin_canvas_move(stage, output.value(), inherited->occurrence, {50, 50}, 1));
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence, {50, 50}, 1));
    CHECK_FALSE(overlay.begin_canvas_move(stage, output.value(), child->occurrence, {50, 50}, 1));
    REQUIRE(overlay.update({60, 50}, 1));
    CHECK(overlay.samples(2).empty());
    CHECK_FALSE(overlay.release(2));
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence, {50, 50}, 3));
    REQUIRE(overlay.update({60, 50}, 3));
    overlay.cancel();
    CHECK(overlay.samples(3).empty());
    CHECK_FALSE(overlay.release(3));
}
