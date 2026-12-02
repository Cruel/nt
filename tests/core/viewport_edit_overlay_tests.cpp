#include "viewport_edit_overlay.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;
using noveltea::editor_preview::authored_euler;
using noveltea::editor_preview::EditAxis;
using noveltea::editor_preview::EditTool;
using noveltea::editor_preview::navigate_workspace;
using noveltea::editor_preview::project_world_point;
using noveltea::editor_preview::ViewportEditOverlay;
using noveltea::editor_preview::WorkspaceCameraAction;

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

TEST_CASE("Canvas rotation and scale are local under nonuniform parent scale", "[viewport-edit]")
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
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence, {50, 50}, 1,
                                      {EditTool::Rotate, EditAxis::Z}));
    REQUIRE(overlay.update({75, 50}, 1));
    const auto rotation = overlay.samples(1).at(child->occurrence);
    REQUIRE(rotation.rotation);
    CHECK_FALSE(rotation.position);
    const auto angles = authored_euler(*rotation.rotation);
    CHECK(angles.z == Approx(45));
    const auto committed = overlay.release(1);
    REQUIRE(committed);
    REQUIRE(committed->rotation_degrees);
    CHECK(committed->rotation_degrees->z == Approx(45));
    CHECK(child->authored_transform.rotation == Quaternion{});

    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence, {50, 50}, 2,
                                      {EditTool::Scale, EditAxis::X}));
    REQUIRE(overlay.update({75, 50}, 2));
    const auto scale = overlay.samples(2).at(child->occurrence);
    REQUIRE(scale.scale);
    CHECK(scale.scale->x == Approx(std::exp(.5f)));
    CHECK(scale.scale->y == Approx(1));
    CHECK(scale.scale->z == Approx(1));
    CHECK_FALSE(scale.rotation);
    REQUIRE(overlay.release(2));
    CHECK(child->authored_transform.scale == Vec3{1, 1, 1});
}

TEST_CASE("World transform tools preserve authored local transforms and use the evaluated camera",
          "[viewport-edit]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 12};
    camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    StageNode parent{.id = id<StageNodeId>("parent")};
    parent.transform.scale = {2, 3, 4};
    parent.transform.rotation = euler_yxz_degrees({0, 25, 15});
    StageNode mesh{.id = id<StageNodeId>("mesh")};
    mesh.transform.rotation = euler_yxz_degrees({10, 20, 30});
    mesh.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box});
    parent.children.push_back(mesh);
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, parent},
                                          {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto* child = occurrences.resolve(StageNodeKey{mount.key, {{}, {parent.id, mesh.id}}});
    REQUIRE(child);
    const Rect viewport{0, 0, 200, 200};
    auto output = evaluate_world_output(stage, snapshot.outputs.front(), viewport, {});
    REQUIRE(output);
    const auto start = project_world_point(output.value(), {0, 0, 0});
    REQUIRE(start);
    ViewportEditOverlay overlay;
    REQUIRE(overlay.begin_world_move(stage, output.value(), child->occurrence, *start, 1));
    REQUIRE(overlay.update({start->x + 20, start->y + 15}, 1));
    const auto samples = overlay.samples(1);
    auto moved = evaluate_world_output(stage, snapshot.outputs.front(), viewport, {}, {}, samples);
    REQUIRE(moved);
    REQUIRE(moved.value().draws.size() == 1);
    const auto projected =
        project_world_point(moved.value(), transform_point(moved.value().draws.front().world, {}));
    REQUIRE(projected);
    CHECK(projected->x == Approx(start->x + 20));
    CHECK(projected->y == Approx(start->y + 15));
    REQUIRE(overlay.release(1));
    CHECK(child->authored_transform.position == Vec3{});
    for (auto axis : {EditAxis::X, EditAxis::Y, EditAxis::Z}) {
        REQUIRE(overlay.begin_world_move(stage, output.value(), child->occurrence, *start, 2,
                                         {EditTool::Rotate, axis}));
        REQUIRE(overlay.update({start->x + 25, start->y}, 2));
        const auto rotation = overlay.samples(2).at(child->occurrence).rotation;
        REQUIRE(rotation);
        REQUIRE(overlay.release(2));
        Transform original, roundtrip;
        original.rotation = *rotation;
        roundtrip.rotation = euler_yxz_degrees(authored_euler(*rotation));
        const auto a = local_matrix(original), b = local_matrix(roundtrip);
        REQUIRE(a);
        REQUIRE(b);
        for (std::size_t i = 0; i < a->size(); ++i)
            CHECK((*a)[i] == Approx((*b)[i]).margin(1e-5));
        REQUIRE(overlay.begin_world_move(stage, output.value(), child->occurrence, *start, 3,
                                         {EditTool::Scale, axis}));
        REQUIRE(overlay.update({start->x + 25, start->y}, 3));
        const auto scale = overlay.samples(3).at(child->occurrence).scale;
        REQUIRE(scale);
        CHECK(scale->x == Approx(axis == EditAxis::X ? std::exp(.25f) : 1));
        CHECK(scale->y == Approx(axis == EditAxis::Y ? std::exp(.25f) : 1));
        CHECK(scale->z == Approx(axis == EditAxis::Z ? std::exp(.25f) : 1));
        REQUIRE(overlay.release(3));
    }
    CHECK(child->authored_transform.rotation == mesh.transform.rotation);
    CHECK(child->authored_transform.scale == Vec3{1, 1, 1});
}

TEST_CASE("Workspace cameras are view-only and orbit around a fixed target", "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const Rect viewport{0, 0, 100, 100};
    const auto original = evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {});
    REQUIRE(original);
    StageViewOverride camera{original.value().projection, original.value().camera_world};
    REQUIRE(navigate_workspace(camera, viewport, WorkspaceCameraAction::Pan, {.2f, .1f, 0}));
    const auto panned =
        evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {}, {}, {}, &camera);
    REQUIRE(panned);
    CHECK(panned.value().sprites.front().corners[0].x -
              original.value().sprites.front().corners[0].x ==
          Approx(20));
    CHECK(panned.value().sprites.front().corners[0].y -
              original.value().sprites.front().corners[0].y ==
          Approx(10));
    REQUIRE(
        navigate_workspace(camera, viewport, WorkspaceCameraAction::Zoom, {0, 0, std::log(2.0f)}));
    CHECK(std::get<Canvas2D>(camera.projection).zoom == Approx(4));
    CHECK(stage.nodes.front().authored_transform.position == Vec3{});

    auto world = identity_matrix;
    world[14] = 10;
    StageViewOverride world_camera{Perspective3D{}, world};
    REQUIRE(navigate_workspace(world_camera, viewport, WorkspaceCameraAction::Orbit, {.25f, .1f, 0},
                               Vec3{}));
    const auto eye = transform_point(world_camera.world, {});
    CHECK(std::sqrt(eye.x * eye.x + eye.y * eye.y + eye.z * eye.z) == Approx(10));
    const auto matrices = camera_matrices(world_camera.projection, world_camera.world, viewport);
    REQUIRE(matrices);
    const auto target = transform_point(matrices->view, {});
    CHECK(target.x == Approx(0).margin(1e-4));
    CHECK(target.y == Approx(0).margin(1e-4));
    CHECK(target.z == Approx(-10));
    const auto before_fly = world_camera.world;
    REQUIRE(navigate_workspace(world_camera, viewport, WorkspaceCameraAction::Fly, {0, 0, -1}));
    CHECK(world_camera.world != before_fly);
}

TEST_CASE("An authored Camera can move without moving its workspace lens", "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const Rect viewport{0, 0, 100, 100};
    const auto output = evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {});
    REQUIRE(output);
    const auto& geometry = output.value();
    const StageViewOverride workspace{geometry.projection, geometry.camera_world};
    ViewportEditOverlay overlay;
    REQUIRE(overlay.begin_canvas_move(stage, geometry, geometry.camera, {50, 50}, 1));
    REQUIRE(overlay.update({60, 55}, 1));
    const auto sample = overlay.samples(1);
    REQUIRE(sample.at(geometry.camera).position);
    const auto edited = evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {}, {},
                                               sample, &workspace);
    REQUIRE(edited);
    CHECK(edited.value().camera_world == geometry.camera_world);
    CHECK(edited.value().sprites.front().corners == geometry.sprites.front().corners);
    REQUIRE(overlay.release(1));
}
