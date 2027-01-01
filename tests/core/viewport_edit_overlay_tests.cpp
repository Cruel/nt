#include "viewport_edit_overlay.hpp"
#include "viewport_zoom_motion.hpp"
#include "viewport_camera_preview.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;
using noveltea::editor_preview::authored_euler;
using noveltea::editor_preview::BoundsCorner;
using noveltea::editor_preview::EditAxis;
using noveltea::editor_preview::EditTool;
using noveltea::editor_preview::marquee_canvas_nodes;
using noveltea::editor_preview::navigate_workspace;
using noveltea::editor_preview::pick_viewport_node;
using noveltea::editor_preview::project_canvas_bounds;
using noveltea::editor_preview::project_canvas_point;
using noveltea::editor_preview::project_world_point;
using noveltea::editor_preview::resize_canvas_rect;
using noveltea::editor_preview::ViewportEditOverlay;
using noveltea::editor_preview::ViewportPickOutput;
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

TEST_CASE("Text bounds resize stays in logical pixels on Canvas and World planes",
          "[viewport-edit][text-preview]")
{
    const Rect bounds{-50, -25, 100, 50};
    const Rect expanded{-50, -25, 150, 75};
    const Rect viewport{0, 0, 400, 400};
    for (const auto space : {StageSpace::Canvas2D, StageSpace::World3D}) {
        SpatialDefinitions source;
        const auto stage_id = id<StageId>("text");
        StageNode camera{.id = id<StageNodeId>("camera")};
        camera.attachments.emplace_back(
            Camera{space == StageSpace::Canvas2D ? CameraProjection{Canvas2D{{400, 400}, 1, 1000}}
                                                 : CameraProjection{Perspective3D{60, .1f, 100}}});
        StageNode caption{.id = id<StageNodeId>("caption")};
        caption.transform.position =
            space == StageSpace::Canvas2D ? Vec3{200, 200, 0} : Vec3{0, 0, -5};
        caption.attachments.emplace_back(
            StageText{.content = {InlineText{"Caption"}, TextMarkup::Plain},
                      .bounds = bounds,
                      .pixels_per_meter = 100});
        const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                                id<StageMountSlotId>("main")},
                               stage_id};
        source.stages.emplace(
            stage_id,
            Stage{stage_id, space, {camera, caption}, {{{{}, {camera.id}}, ViewportOutput{}}}});
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(source, {mount}));
        const auto& snapshot = occurrences.snapshot();
        const auto& stage = snapshot.stages.front();
        const auto& node = stage.nodes[1];
        CHECK_FALSE(node.canvas_bounds);
        ViewportEditOverlay overlay;
        std::optional<editor_preview::CanvasOutline> first, second;
        if (space == StageSpace::Canvas2D) {
            const auto output =
                evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {});
            REQUIRE(output);
            first = project_canvas_bounds(output.value(), node, bounds);
            second = project_canvas_bounds(output.value(), node, expanded);
            REQUIRE(first);
            REQUIRE(overlay.begin_canvas_resize(stage, output.value(), node.occurrence, (*first)[2],
                                                BoundsCorner::SouthEast, 1));
        } else {
            const auto output =
                evaluate_world_output(stage, snapshot.outputs.front(), viewport, {});
            REQUIRE(output);
            first =
                editor_preview::project_world_text_bounds(output.value(), node.occurrence, bounds);
            second = editor_preview::project_world_text_bounds(output.value(), node.occurrence,
                                                               expanded);
            REQUIRE(first);
            REQUIRE(overlay.begin_world_text_resize(stage, output.value(), node.occurrence,
                                                    (*first)[2], BoundsCorner::SouthEast, 1));
        }
        REQUIRE(second);
        REQUIRE(overlay.update((*second)[2], 1));
        const auto sample = overlay.promote_bounds("text-resize", 1);
        REQUIRE(sample);
        CHECK(sample->bounds.x == Approx(expanded.x));
        CHECK(sample->bounds.y == Approx(expanded.y));
        CHECK(sample->bounds.width == Approx(expanded.width));
        CHECK(sample->bounds.height == Approx(expanded.height));
    }
}

TEST_CASE("Standalone Composition scope edits only its own authored subtree", "[viewport-edit]")
{
    SpatialDefinitions source;
    const auto owner = id<CompositionId>("owner");
    const auto nested = id<CompositionId>("nested");
    StageNode leaf{.id = id<StageNodeId>("leaf")};
    leaf.canvas_bounds = Rect{0, 0, 10, 10};
    StageNode instance{.id = id<StageNodeId>("nested-instance")};
    instance.composition = nested;
    source.compositions.emplace(nested, Composition{nested, {leaf}});
    source.compositions.emplace(owner, Composition{owner, {leaf, instance}});
    StageNode camera{.id = id<StageNodeId>("preview-camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode root{.id = id<StageNodeId>("preview-instance")};
    root.composition = owner;
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           id<StageId>("preview-composition")};
    source.stages.emplace(mount.stage, Stage{mount.stage,
                                             StageSpace::Canvas2D,
                                             {camera, root},
                                             {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    REQUIRE(stage.nodes.size() == 5);
    const auto direct = stage.nodes[2].occurrence;
    const auto private_node = stage.nodes[4].occurrence;
    auto output = evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(output);
    ViewportEditOverlay ordinary;
    CHECK_FALSE(ordinary.begin_canvas_move(stage, output.value(), direct, {50, 50}, 1));
    ViewportEditOverlay overlay(owner);
    CHECK_FALSE(overlay.writable(stage, stage.nodes[0]));
    CHECK_FALSE(overlay.writable(stage, stage.nodes[1]));
    CHECK_FALSE(overlay.writable(stage, stage.nodes[4]));
    CHECK_FALSE(overlay.begin_canvas_move(stage, output.value(), private_node, {50, 50}, 1));
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), direct, {50, 50}, 1));
    REQUIRE(overlay.update({60, 55}, 1));
    REQUIRE(overlay.promote("first", 1));
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), direct, {50, 50}, 1));
    REQUIRE(overlay.rebind(snapshot, 1, 2, {"first"}));
    REQUIRE(overlay.update({65, 55}, 2));
    CHECK(overlay.samples(2).contains(direct));
    overlay.cancel();
    REQUIRE(overlay.begin_canvas_resize(stage, output.value(), direct, {50, 50},
                                        BoundsCorner::SouthEast, 2));
    overlay.cancel();
    const noveltea::editor_preview::EditOperation compensated{.tool = EditTool::Pivot,
                                                              .compensated_pivot = true};
    CHECK(overlay.can_transform(stage, stage.nodes[2], compensated));
    CHECK_FALSE(overlay.can_transform(stage, stage.nodes[2], {EditTool::Pivot}));
    CHECK_FALSE(overlay.can_transform(stage, stage.nodes[4], compensated));
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), direct, {50, 50}, 2, compensated));
    REQUIRE(overlay.update({60, 55}, 2));
    const auto pair = overlay.promote("paired", 2);
    REQUIRE(pair);
    CHECK(pair->position == Vec3{10, 5, 0});
    CHECK(pair->pivot == Vec3{10, 5, 0});
    for (const auto* field : {"transform.position", "transform.pivot"}) {
        auto rejected = snapshot;
        auto& bound = rejected.stages.front().nodes[2];
        bound.transform_bindings.emplace(
            field, CompositionTransformBinding{"input", CompositionInputKind::Vec2});
        CHECK_FALSE(overlay.can_transform(rejected.stages.front(), bound, compensated));
        CHECK_FALSE(overlay.begin_canvas_move(rejected.stages.front(), output.value(), direct,
                                              {50, 50}, 2, compensated));
        CHECK_FALSE(overlay.rebind(rejected, 2, 3, {}));
        CHECK(overlay.displayed_samples(2).at(direct) == *pair);
    }
    REQUIRE(overlay.rebind(snapshot, 2, 3, {}));
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), direct, {50, 50}, 3, compensated));
    REQUIRE(overlay.update({65, 55}, 3));
    for (const auto* field : {"transform.position", "transform.pivot"}) {
        auto rejected = snapshot;
        rejected.stages.front().nodes[2].transform_bindings.emplace(
            field, CompositionTransformBinding{"input", CompositionInputKind::Vec2});
        CHECK_FALSE(overlay.rebind(rejected, 3, 4, {"paired"}));
        CHECK(overlay.dragging());
        CHECK(overlay.samples(3).contains(direct));
    }
    REQUIRE(overlay.rebind(snapshot, 3, 4, {"paired"}));
    overlay.cancel();
    const std::array mixed{direct, private_node};
    CHECK_FALSE(overlay.begin_canvas_group_move(stage, output.value(), mixed, {50, 50}, 4));
    const std::array owned{direct, stage.nodes[3].occurrence};
    REQUIRE(overlay.begin_canvas_group_move(stage, output.value(), owned, {50, 50}, 4));
    overlay.set_composition_owner(std::nullopt);
    CHECK_FALSE(overlay.dragging());
    CHECK_FALSE(overlay.writable(stage, stage.nodes[2]));
}

TEST_CASE("Mounted vector input handles preserve private-node and sibling identity",
          "[viewport-edit]")
{
    SpatialDefinitions source;
    const auto composition = id<CompositionId>("panel");
    StageNode leaf{.id = id<StageNodeId>("leaf")};
    leaf.transform.position.z = 3;
    leaf.transform.scale.z = 2;
    leaf.transform.pivot.z = 4;
    leaf.canvas_bounds = Rect{0, 0, 10, 10};
    leaf.bindings = {{"transform.position", "offset"},
                     {"transform.scale", "size"},
                     {"transform.pivot", "origin"}};
    Composition definition{composition, {leaf, StageNode{.id = id<StageNodeId>("private")}}};
    definition.contract.inputs.emplace("offset",
                                       CompositionInput{.type = {CompositionInputKind::Vec2},
                                                        .default_value = Vec2{0, 0},
                                                        .viewport_handle = true});
    definition.contract.inputs.emplace("size",
                                       CompositionInput{.type = {CompositionInputKind::Vec2},
                                                        .default_value = Vec2{1, 1},
                                                        .viewport_handle = true});
    definition.contract.inputs.emplace("origin",
                                       CompositionInput{.type = {CompositionInputKind::Vec2},
                                                        .default_value = Vec2{0, 0},
                                                        .viewport_handle = true});
    source.compositions.emplace(composition, definition);
    REQUIRE(validate_composition_definition(source, definition));
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode first{.id = id<StageNodeId>("first"), .composition = composition};
    StageNode second{.id = id<StageNodeId>("second"), .composition = composition};
    second.inputs.emplace("offset", Vec2{20, 30});
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           id<StageId>("canvas")};
    source.stages.emplace(mount.stage, Stage{mount.stage,
                                             StageSpace::Canvas2D,
                                             {camera, first, second},
                                             {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto& bound = stage.nodes[2];
    const auto& other = stage.nodes[5];
    REQUIRE(bound.authored == other.authored);
    REQUIRE(bound.occurrence != other.occurrence);
    const auto output =
        evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(output);
    ViewportEditOverlay overlay;
    CHECK_FALSE(overlay.writable(stage, bound));
    CHECK_FALSE(
        overlay.can_transform(stage, bound, {.tool = EditTool::Pivot, .compensated_pivot = true}));
    REQUIRE(overlay.input_handle(stage, bound, {EditTool::Move, EditAxis::Free}));
    CHECK(overlay.can_transform(stage, bound, {EditTool::Select, EditAxis::Free}));
    CHECK_FALSE(overlay.can_transform(stage, bound, {EditTool::Move, EditAxis::XZ}));
    CHECK_FALSE(overlay.can_transform(stage, bound, {EditTool::Scale, EditAxis::YZ}));
    StageEvaluationSamples motion;
    motion.motion_replace[bound.occurrence].position = Vec3{1, 2, 3};
    CHECK_FALSE(overlay.can_transform(stage, bound, {EditTool::Move, EditAxis::Free}, &motion));
    CHECK_FALSE(overlay.can_transform(stage, bound, {EditTool::Select, EditAxis::Free}, &motion));
    CHECK(overlay.can_transform(stage, bound, {EditTool::Scale, EditAxis::Free}, &motion));
    CHECK(overlay.can_transform(stage, other, {EditTool::Move, EditAxis::Free}, &motion));
    motion.motion_additive[bound.occurrence].scale = Vec3{1, 2, 1};
    CHECK_FALSE(overlay.can_transform(stage, bound, {EditTool::Scale, EditAxis::Free}, &motion));
    motion.finite[bound.occurrence].pivot = Vec3{1, 2, 3};
    CHECK_FALSE(overlay.can_transform(stage, bound, {EditTool::Pivot, EditAxis::Free}, &motion));
    CHECK_FALSE(overlay.can_transform(stage, bound, {EditTool::Rotate, EditAxis::Free}));
    CHECK_FALSE(overlay.can_transform(stage, bound, {EditTool::Move, EditAxis::Z}));
    CHECK_FALSE(overlay.can_transform(stage, stage.nodes[3], {EditTool::Move, EditAxis::Free}));
    CHECK_FALSE(overlay.begin_canvas_resize(stage, output.value(), bound.occurrence, {50, 50},
                                            BoundsCorner::SouthEast, 1));
    const std::array group{bound.occurrence, other.occurrence};
    CHECK_FALSE(overlay.begin_canvas_group_move(stage, output.value(), group, {50, 50}, 1));
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), bound.occurrence, {50, 50}, 1));
    REQUIRE(overlay.update({60, 55}, 1));
    const auto move = overlay.promote("move", 1);
    REQUIRE(move);
    CHECK(move->position == Vec3{10, 5, 3});
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), other.occurrence, {50, 50}, 1));
    REQUIRE(overlay.update({55, 55}, 1));
    REQUIRE(overlay.rebind(snapshot, 1, 2, {"move"}));
    CHECK(overlay.samples(2).contains(other.occurrence));
    CHECK_FALSE(overlay.samples(2).contains(bound.occurrence));
    overlay.cancel();
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), bound.occurrence, {50, 50}, 2,
                                      {EditTool::Scale, EditAxis::Free}));
    REQUIRE(overlay.update({65, 50}, 2));
    const auto scale = overlay.promote("scale", 2);
    REQUIRE(scale);
    REQUIRE(scale->scale);
    CHECK(scale->scale->z == 2);
    overlay.retire_prefix(1);
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), bound.occurrence, {50, 50}, 2,
                                      {EditTool::Pivot, EditAxis::Free}));
    REQUIRE(overlay.update({60, 55}, 2));
    const auto pivot = overlay.promote("pivot", 2);
    REQUIRE(pivot);
    CHECK(pivot->pivot == Vec3{-10, -5, 4});
    CHECK_FALSE(pivot->position);
    CHECK(overlay.displayed_samples(2).at(bound.occurrence).pivot == pivot->pivot);
}

TEST_CASE("Canvas marquee and bounds resize share projected authored geometry", "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    auto stage = snapshot.stages.front();
    auto& node = *std::ranges::find_if(stage.nodes, [](const auto& n) {
        return n.authored.path == StageNodePath{id<StageNodeId>("instance")};
    });
    node.canvas_bounds = Rect{40, 40, 10, 10};
    const auto output =
        evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(output);
    const auto outline = project_canvas_bounds(output.value(), node, *node.canvas_bounds);
    REQUIRE(outline);
    const auto hits = marquee_canvas_nodes(stage, output.value(), {28, 28}, {52, 52});
    CHECK(std::ranges::find(hits, node.occurrence) != hits.end());
    const auto misses = marquee_canvas_nodes(stage, output.value(), {80, 80}, {90, 90});
    CHECK(std::ranges::find(misses, node.occurrence) == misses.end());
    ViewportEditOverlay overlay;
    const auto start = (*outline)[2];
    REQUIRE(overlay.begin_canvas_resize(stage, output.value(), node.occurrence, start,
                                        BoundsCorner::SouthEast, 1));
    REQUIRE(overlay.readout());
    CHECK(overlay.readout()->handle == "Resize · SE");
    REQUIRE(overlay.update({start.x + 10, start.y + 10}, 1));
    const auto release = overlay.promote_bounds("bounds", 1);
    REQUIRE(release);
    CHECK(release->bounds == Rect{40, 40, 15, 15});
    CHECK(overlay.displayed_bounds(node.occurrence, 1) == release->bounds);
    CHECK(overlay.displayed_bounds_samples(1).at(node.occurrence) == release->bounds);
    REQUIRE(overlay.begin_canvas_resize(stage, output.value(), node.occurrence, start,
                                        BoundsCorner::SouthEast, 1));
    REQUIRE(overlay.update({start.x + 10, start.y}, 1));
    REQUIRE(overlay.bounds_sample(1));
    CHECK(overlay.bounds_sample(1)->bounds == Rect{40, 40, 20, 15});
    CHECK(overlay.displayed_bounds_samples(1).at(node.occurrence) == Rect{40, 40, 20, 15});
    // The first bounds release requires full focused-document admission.
    // Its acknowledgment must not clear the already active second resize.
    auto admitted = snapshot;
    admitted.stages.front() = stage;
    auto admitted_node = std::ranges::find_if(admitted.stages.front().nodes, [&](const auto& n) {
        return n.occurrence == node.occurrence;
    });
    REQUIRE(admitted_node != admitted.stages.front().nodes.end());
    admitted_node->canvas_bounds = release->bounds;
    REQUIRE(overlay.rebind(admitted, 1, 2, {"bounds"}));
    CHECK(overlay.displayed_bounds_samples(1).empty());
    CHECK(overlay.displayed_bounds_samples(2).at(node.occurrence) == Rect{40, 40, 20, 15});
    REQUIRE(overlay.update({start.x + 20, start.y}, 2));
    REQUIRE(overlay.bounds_sample(2));
    CHECK(overlay.bounds_sample(2)->bounds == Rect{40, 40, 25, 15});
    overlay.cancel();
    CHECK_FALSE(overlay.displayed_bounds(node.occurrence, 2));
    CHECK(overlay.displayed_bounds_samples(2).empty());
}

TEST_CASE("All four bounds corners preserve the opposite corner and clamp normalized extents",
          "[viewport-edit]")
{
    const Rect original{.25f, .25f, .5f, .5f};
    CHECK(resize_canvas_rect(original, BoundsCorner::NorthWest, {-1, -1}, true) ==
          Rect{0, 0, .75f, .75f});
    CHECK(resize_canvas_rect(original, BoundsCorner::NorthEast, {1, -1}, true) ==
          Rect{.25f, 0, .75f, .75f});
    CHECK(resize_canvas_rect(original, BoundsCorner::SouthWest, {-1, 1}, true) ==
          Rect{0, .25f, .75f, .75f});
    CHECK(resize_canvas_rect(original, BoundsCorner::SouthEast, {1, 1}, true) ==
          Rect{.25f, .25f, .75f, .75f});
    for (const auto corner : {BoundsCorner::NorthWest, BoundsCorner::NorthEast,
                              BoundsCorner::SouthWest, BoundsCorner::SouthEast}) {
        const auto clamped = resize_canvas_rect(original, corner, {10, 10}, true);
        REQUIRE(clamped);
        CHECK(clamped->width > 0);
        CHECK(clamped->height > 0);
        CHECK(resize_canvas_rect(original, corner, {}, true) == original);
    }
}

TEST_CASE("Canvas edge handles and symmetric aspect resizing preserve anchors", "[viewport-edit]")
{
    const Rect original{10, 20, 40, 20};
    CHECK(resize_canvas_rect(original, BoundsCorner::North, {99, -5}) == Rect{10, 15, 40, 25});
    CHECK(resize_canvas_rect(original, BoundsCorner::East, {10, 99}) == Rect{10, 20, 50, 20});
    CHECK(resize_canvas_rect(original, BoundsCorner::South, {99, 5}) == Rect{10, 20, 40, 25});
    CHECK(resize_canvas_rect(original, BoundsCorner::West, {-10, 99}) == Rect{0, 20, 50, 20});
    CHECK(resize_canvas_rect(original, BoundsCorner::SouthEast, {20, 1}, false, {true, false}) ==
          Rect{10, 20, 60, 30});
    CHECK(resize_canvas_rect(original, BoundsCorner::SouthEast, {10, 5}, false, {true, true}) ==
          Rect{0, 15, 60, 30});
    const auto crossed = resize_canvas_rect(original, BoundsCorner::West, {100, 0});
    REQUIRE(crossed);
    CHECK(crossed->width > 0);
    CHECK(crossed->x + crossed->width == Approx(50));
    const auto normalized = resize_canvas_rect({.25f, .375f, .5f, .25f}, BoundsCorner::SouthEast,
                                               {1, 1}, true, {true, true});
    REQUIRE(normalized);
    CHECK(*normalized == Rect{0, .25f, 1, .5f});
}

TEST_CASE("Canvas selection stroke is centered on projected bounds and clipped to the output",
          "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    const CanvasOutline rect{{{10, 10}, {110, 10}, {110, 60}, {10, 60}}};
    const auto strips = canvas_centered_outline(rect, 4, {0, 0, 200, 100});
    REQUIRE(strips.size() == 8);
    CHECK(strips[0] == CanvasOutline{{{10, 10}, {110, 10}, {112, 8}, {8, 8}}});
    const CanvasOutline shear{{{20, 20}, {100, 40}, {120, 90}, {40, 70}}};
    for (auto outline : {rect, shear}) {
        for (bool mirrored : {false, true}) {
            if (mirrored)
                std::ranges::reverse(outline);
            const auto quads = canvas_centered_outline(outline, 4, {0, 0, 200, 200});
            REQUIRE(quads.size() == 8);
            for (std::size_t i = 0; i < 4; ++i) {
                const auto a = outline[i], b = outline[(i + 1) % 4];
                const float dx = b.x - a.x, dy = b.y - a.y;
                for (auto j : {2, 3}) {
                    const auto p = quads[i][j];
                    const auto signed_distance =
                        (dx * (p.y - a.y) - dy * (p.x - a.x)) / std::hypot(dx, dy);
                    CHECK(signed_distance == Approx(mirrored ? 2.f : -2.f));
                }
            }
        }
    }
    const auto polygon_area = [](const CanvasOutline& quad) {
        float area = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const auto a = quad[i], b = quad[(i + 1) % 4];
            area += a.x * b.y - a.y * b.x;
        }
        return std::abs(area) * .5f;
    };
    float area = 0;
    for (const auto& strip : strips)
        area += polygon_area(strip);
    CHECK(area == Approx(104 * 54 - 96 * 46));
    const CanvasOutline tiny{{{20, 20}, {21, 20}, {21, 21}, {20, 21}}};
    area = 0;
    for (const auto& strip : canvas_centered_outline(tiny, 4, {0, 0, 200, 100}))
        area += polygon_area(strip);
    CHECK(area == Approx(25));
    const auto clipped = canvas_centered_outline(rect, 4, {8, 8, 104, 54});
    REQUIRE_FALSE(clipped.empty());
    for (const auto& quad : clipped)
        for (const auto& p : quad) {
            CHECK(p.x >= 8);
            CHECK(p.x <= 112);
            CHECK(p.y >= 8);
            CHECK(p.y <= 62);
        }
    CHECK(canvas_centered_outline(rect, 0, {0, 0, 200, 100}).empty());
}

TEST_CASE("Canvas resize handles follow authored axes rather than rectangle aspect ratio",
          "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    const CanvasOutline wide{{{0, 0}, {200, 0}, {200, 40}, {0, 40}}};
    const auto handles = canvas_resize_handles(wide);
    REQUIRE(handles.size() == 8);
    CHECK(handles[0].corner == BoundsCorner::NorthWest);
    CHECK(std::string_view(handles[0].cursor) == "nwse-resize");
    CHECK(handles[1].point == Vec2{100, 0});
    CHECK(std::string_view(handles[1].cursor) == "ns-resize");
    CHECK(handles[3].point == Vec2{200, 20});
    CHECK(std::string_view(handles[3].cursor) == "ew-resize");
    for (const auto handle : handles) {
        const auto hit = hit_canvas_resize(wide, handle.point);
        REQUIRE(hit);
        CHECK(hit->corner == handle.corner);
        CHECK_FALSE(hit_canvas_rotation(wide, handle.point));
    }
    for (const auto point : canvas_rotation_handles(wide)) {
        CHECK(hit_canvas_rotation(wide, point));
        CHECK_FALSE(hit_canvas_resize(wide, point));
    }
    const CanvasOutline rotated{{{0, 0}, {0, 200}, {-40, 200}, {-40, 0}}};
    const auto turned = canvas_resize_handles(rotated);
    CHECK(std::string_view(turned[0].cursor) == "nesw-resize");
    CHECK(std::string_view(turned[1].cursor) == "ew-resize");
    CHECK(std::string_view(turned[3].cursor) == "ns-resize");
}

TEST_CASE("Canvas resize admission rejects unbounded, private and singular targets",
          "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    auto stage = snapshot.stages.front();
    auto node = std::ranges::find_if(stage.nodes,
                                     [&](const auto& item) { return item.key == fixture.child; });
    auto private_node = std::ranges::find_if(
        stage.nodes, [&](const auto& item) { return item.key == fixture.inherited; });
    REQUIRE(node != stage.nodes.end());
    REQUIRE(private_node != stage.nodes.end());
    auto output = evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(output);
    ViewportEditOverlay overlay;
    CHECK_FALSE(canvas_resize_basis(output.value(), *node));
    CHECK_FALSE(overlay.begin_canvas_resize(stage, output.value(), node->occurrence, {50, 50},
                                            BoundsCorner::East, 1));
    node->canvas_bounds = Rect{0, 0, 10, 10};
    private_node->canvas_bounds = node->canvas_bounds;
    CHECK_FALSE(overlay.begin_canvas_resize(stage, output.value(), private_node->occurrence,
                                            {50, 50}, BoundsCorner::East, 1));
    REQUIRE(canvas_resize_basis(output.value(), *node));
    const auto pose = std::ranges::find_if(output.value().evaluated_nodes, [&](const auto& item) {
        return item.occurrence == node->occurrence;
    });
    REQUIRE(pose != output.value().evaluated_nodes.end());
    pose->transform.world[0] = pose->transform.world[1] = pose->transform.world[2] = 0;
    CHECK_FALSE(canvas_resize_basis(output.value(), *node));
    CHECK_FALSE(overlay.begin_canvas_resize(stage, output.value(), node->occurrence, {50, 50},
                                            BoundsCorner::East, 1));
    CHECK_FALSE(overlay.dragging());
}

TEST_CASE("Native viewport selects visible visuals through missed foreground outputs",
          "[viewport-edit]")
{
    SpatialDefinitions source;
    const auto lower_id = id<StageId>("lower"), upper_id = id<StageId>("upper");
    const auto composition = id<CompositionId>("shared");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode leaf{.id = id<StageNodeId>("leaf")};
    leaf.attachments.emplace_back(Visual{.color = Color{1, 1, 1, 1}, .bounds = {0, 0, 20, 20}});
    source.compositions.emplace(composition, Composition{composition, {leaf}});
    StageNode instance{.id = id<StageNodeId>("instance")};
    instance.composition = composition;
    StageNode upper{.id = id<StageNodeId>("foreground")};
    upper.attachments.emplace_back(Visual{.color = Color{1, 1, 1, 1}, .bounds = {30, 0, 20, 20}});
    StageNode hidden = upper;
    hidden.id = id<StageNodeId>("hidden");
    hidden.visible = false;
    std::get<Visual>(hidden.attachments.front()).bounds = {0, 0, 20, 20};
    const StageNodeAddress lens{{}, {camera.id}};
    source.stages.emplace(
        lower_id,
        Stage{lower_id, StageSpace::Canvas2D, {camera, instance}, {{lens, ViewportOutput{}}}});
    source.stages.emplace(upper_id, Stage{upper_id,
                                          StageSpace::Canvas2D,
                                          {camera, upper, hidden},
                                          {{lens, ViewportOutput{.admits_input = false}}}});
    const auto owner = ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageMount lower{{owner, id<StageMountSlotId>("lower")}, lower_id};
    StageMount foreground{{owner, id<StageMountSlotId>("upper")}, upper_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {lower, foreground}));
    const auto& snapshot = occurrences.snapshot();
    const Rect viewport{0, 0, 100, 100};
    auto bottom = evaluate_canvas_output(snapshot.stages[0], snapshot.outputs[0], viewport, {});
    auto top = evaluate_canvas_output(snapshot.stages[1], snapshot.outputs[1], viewport, {});
    REQUIRE(bottom);
    REQUIRE(top);
    REQUIRE(bottom.value().sprites.size() == 1);
    REQUIRE(top.value().sprites.size() == 1);
    const auto& low_draw = bottom.value().sprites.front();
    const auto& high_draw = top.value().sprites.front();
    const auto center = [](const CanvasSpriteDraw& draw) {
        return Vec2{(draw.corners[0].x + draw.corners[2].x) / 2,
                    (draw.corners[0].y + draw.corners[2].y) / 2};
    };
    const auto low_point = center(low_draw), high_point = center(high_draw);
    const std::array outputs{ViewportPickOutput{bottom.value()}, ViewportPickOutput{top.value()}};
    const auto* selected = pick_viewport_node(snapshot, outputs, viewport, low_point);
    REQUIRE(selected);
    CHECK(selected->occurrence == low_draw.node);
    CHECK(selected->key.address.composition_instances == std::vector<StageNodePath>{{instance.id}});
    ViewportEditOverlay overlay;
    CHECK_FALSE(overlay.begin_canvas_move(snapshot.stages[0], bottom.value(), selected->occurrence,
                                          low_point, 1));
    selected = pick_viewport_node(snapshot, outputs, viewport, high_point);
    REQUIRE(selected);
    CHECK(selected->occurrence == high_draw.node);
    CHECK_FALSE(pick_canvas_output(top.value(), high_point));

    // Overlapping foreground wins, but an offscreen producer or clipped viewport does not.
    top.value().sprites.front().projected = low_draw.projected;
    top.value().sprites.front().visual.bounds = low_draw.visual.bounds;
    selected = pick_viewport_node(snapshot, outputs, viewport, low_point);
    REQUIRE(selected);
    CHECK(selected->occurrence == high_draw.node);
    const std::array surface_outputs{ViewportPickOutput{bottom.value()},
                                     ViewportPickOutput{top.value(), nullptr, true}};
    selected = pick_viewport_node(snapshot, surface_outputs, viewport, low_point);
    REQUIRE(selected);
    CHECK(selected->occurrence == low_draw.node);
    top.value().viewport = {0, 0, 1, 1};
    selected = pick_viewport_node(snapshot, outputs, viewport, low_point);
    REQUIRE(selected);
    CHECK(selected->occurrence == low_draw.node);
    CHECK_FALSE(pick_viewport_node(snapshot, outputs, {0, 0, 1, 1}, low_point));
}

TEST_CASE("World attachment-only nodes have native authoring pick and marquee geometry",
          "[viewport-edit]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 5};
    camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    StageNode box{.id = id<StageNodeId>("box")};
    box.attachments.emplace_back(
        InputRegion{id<InputRegionId>("region"), InputBox{{-.5f, -.5f, -.5f}, {.5f, .5f, .5f}}});
    StageNode plane{.id = id<StageNodeId>("plane")};
    plane.transform.position.x = 2;
    plane.attachments.emplace_back(DropSurface{WorldDropPlane{DropRegion{{-.5f, -.5f, 1, 1}}}});
    source.stages.emplace(stage_id,
                          Stage{stage_id,
                                StageSpace::World3D,
                                {camera, box, plane},
                                {{{{}, {camera.id}}, ViewportOutput{.admits_input = false}}}});
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const Rect viewport{0, 0, 100, 100};
    const auto& stage = snapshot.stages.front();
    auto world = evaluate_world_output(stage, snapshot.outputs.front(), viewport, {});
    REQUIRE(world);
    CHECK(world.value().draws.empty());
    const CanvasStageOutputFrame canvas{mount.key, world.value().camera, viewport, false, {}, {}};
    std::array outputs{ViewportPickOutput{canvas, &world.value()}};
    const auto* box_hit = pick_viewport_node(snapshot, outputs, viewport, {50, 50});
    REQUIRE(box_hit);
    CHECK(box_hit->key.address.terminal == StageNodePath{box.id});
    const auto plane_point =
        noveltea::editor_preview::project_world_point(world.value(), {2, 0, 0});
    REQUIRE(plane_point);
    const auto* plane_hit = pick_viewport_node(snapshot, outputs, viewport, *plane_point);
    REQUIRE(plane_hit);
    CHECK(plane_hit->key.address.terminal == StageNodePath{plane.id});
    const auto marquee = noveltea::editor_preview::marquee_world_nodes(
        stage, world.value(), {plane_point->x - 5, plane_point->y - 5}, *plane_point);
    CHECK(std::ranges::find(marquee, plane_hit->occurrence) != marquee.end());
    outputs[0].include_markers = false;
    CHECK_FALSE(pick_viewport_node(snapshot, outputs, viewport, *plane_point));
    CHECK_FALSE(pick_world_output(world.value(), *plane_point));

    // The face/edge handles edit attachment-local geometry, not Stage TRS.
    // Select the positive X face/edge in each case, then project the desired
    // world endpoint using the same perspective camera.
    ViewportEditOverlay overlay;
    for (const auto* node : {box_hit, plane_hit}) {
        const auto handles = overlay.attachment_handles(world.value(), *node, 1);
        const auto handle =
            std::ranges::find_if(handles, [](const auto& h) { return h.axis == 0 && h.maximum; });
        REQUIRE(handle != handles.end());
        const auto destination =
            project_world_point(world.value(), {handle->world_point.x + .25f, handle->world_point.y,
                                                handle->world_point.z});
        REQUIRE(destination);
        REQUIRE(overlay.begin_attachment_resize(stage, world.value(), node->occurrence,
                                                handle->point, *handle, 1));
        REQUIRE(overlay.update(*destination, 1));
        CHECK(overlay.displayed_bounds_samples(1).empty());
        CHECK(overlay.displayed_samples(1).empty());
        const auto sample = overlay.promote_bounds(node == box_hit ? "box" : "plane", 1);
        REQUIRE(sample);
        REQUIRE(sample->attachment);
        if (node == box_hit) {
            CHECK(sample->attachment->region == id<InputRegionId>("region"));
            const auto changed = std::get<InputBox>(sample->attachment->geometry);
            CHECK(changed.minimum == Vec3{-.5f, -.5f, -.5f});
            CHECK(changed.maximum.x == Approx(.75f));
            CHECK(changed.maximum.y == Approx(.5f));
            CHECK(changed.maximum.z == Approx(.5f));
        } else {
            CHECK_FALSE(sample->attachment->region);
            const auto changed = std::get<Rect>(sample->attachment->geometry);
            CHECK(changed.x == Approx(-.5f));
            CHECK(changed.width == Approx(1.25f));
            CHECK(changed.height == Approx(1.f));
        }
        CHECK(overlay.displayed_attachment_geometry(node->occurrence, handle->attachment, 1) ==
              sample->attachment->geometry);
        auto removed = snapshot;
        auto& removed_nodes = removed.stages.front().nodes;
        const auto removed_node =
            std::ranges::find(removed_nodes, node->occurrence, &MountedStageNode::occurrence);
        REQUIRE(removed_node != removed_nodes.end());
        removed_node->attachments.clear();
        CHECK_FALSE(overlay.rebind(removed, 1, 2, {}));
        REQUIRE(overlay.rebind(snapshot, 1, 2, {}));
        CHECK(overlay.displayed_attachment_geometry(node->occurrence, handle->attachment, 2) ==
              sample->attachment->geometry);
        CHECK(overlay.discard_from(node == box_hit ? "box" : "plane"));
        CHECK(overlay.displayed_attachment_geometry(node->occurrence, handle->attachment, 2) ==
              handle->attachment.geometry);
    }
}

TEST_CASE("World light markers remain screen sized and are selectable only in Edit",
          "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 5};
    camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    StageNode light{.id = id<StageNodeId>("light")};
    light.attachments.emplace_back(Light{LightKind::Point});
    source.stages.emplace(stage_id,
                          Stage{stage_id,
                                StageSpace::World3D,
                                {camera, light},
                                {{{{}, {camera.id}}, ViewportOutput{.admits_input = false}}}});
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const Rect viewport{0, 0, 200, 200};
    const auto& stage = snapshot.stages.front();
    auto world = evaluate_world_output(stage, snapshot.outputs.front(), viewport, {});
    REQUIRE(world);
    auto& frame = world.value();
    const CanvasStageOutputFrame canvas{mount.key, frame.camera, viewport, false, {}, {}};
    ViewportPickOutput output{canvas, &frame};
    const auto* node = pick_viewport_output(snapshot, output, viewport, {110, 100});
    REQUIRE(node);
    CHECK(node->key.address.terminal == StageNodePath{light.id});
    CHECK_FALSE(pick_viewport_output(snapshot, output, viewport, {113, 100}));
    output.reference_per_logical = 2;
    CHECK(pick_viewport_output(snapshot, output, viewport, {120, 100}) == node);
    output.include_markers = false;
    CHECK_FALSE(pick_viewport_output(snapshot, output, viewport, {100, 100}));
    CHECK_FALSE(pick_world_output(frame, {100, 100}));
    output.include_markers = true;
    output.reference_per_logical = 1;

    for (auto kind :
         {LightKind::Hemisphere, LightKind::Directional, LightKind::Point, LightKind::Spot}) {
        for (float depth : {0.f, -10.f, 4.f}) {
            auto matrix = identity_matrix;
            matrix[14] = depth;
            const auto marker = world_light_marker(frame, matrix, kind);
            REQUIRE(marker);
            CHECK(marker->radius == Approx(12));
            REQUIRE_FALSE(marker->edges.empty());
            for (const auto& edge : marker->edges)
                for (const auto p : {edge.a, edge.b}) {
                    const auto screen = project_world_point(frame, p);
                    REQUIRE(screen);
                    CHECK(std::hypot(screen->x - marker->center.x, screen->y - marker->center.y) <=
                          12.001f);
                }
        }
    }

    // A visible foreground draw blocks the marker, but the same draw behind
    // the marker does not. Picking the proxy never adds a runtime draw.
    auto blocker = identity_matrix;
    blocker[14] = 1;
    frame.draws.push_back({frame.camera, 0, Visual{}, blocker, Rect{-1, -1, 2, 2}, false});
    const auto* foreground = pick_viewport_output(snapshot, output, viewport, {100, 100});
    REQUIRE(foreground);
    CHECK(foreground->occurrence == frame.camera);
    output.front_light_marker = [&](const auto& item) {
        return item.occurrence == node->occurrence;
    };
    CHECK(pick_viewport_output(snapshot, output, viewport, {100, 100}) == node);
    output.front_light_marker = {};
    frame.draws.back().world[14] = -1;
    CHECK(pick_viewport_output(snapshot, output, viewport, {100, 100}) == node);
}

TEST_CASE("World light guides use authored light dimensions rather than node scale",
          "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    auto matrix = identity_matrix;
    matrix[0] = 2;
    matrix[5] = 3;
    matrix[10] = 4;
    matrix[12] = 5;
    const Vec3 anchor{5, 0, 0};
    const auto distance = [&](Vec3 p) {
        return std::hypot(p.x - anchor.x, p.y - anchor.y, p.z - anchor.z);
    };
    const auto point =
        world_light_wireframe(matrix, Light{.kind = LightKind::Point, .range = 3}, .2f);
    REQUIRE(point.size() == 96);
    for (const auto& edge : point) {
        CHECK(distance(edge.a) == Approx(3));
        CHECK(distance(edge.b) == Approx(3));
    }
    const auto spot = world_light_wireframe(matrix,
                                            Light{.kind = LightKind::Spot,
                                                  .range = 4,
                                                  .inner_cone_angle_deg = 15,
                                                  .outer_cone_angle_deg = 45},
                                            .2f);
    REQUIRE(spot.size() == 56);
    for (const auto& edge : spot) {
        CHECK(distance(edge.b) == Approx(4));
        CHECK(edge.b.z < 0);
    }
    const auto directional = world_light_wireframe(matrix,
                                                   Light{.kind = LightKind::Directional,
                                                         .cast_shadows = true,
                                                         .shadow_extent = 2,
                                                         .shadow_near = 1,
                                                         .shadow_far = 6},
                                                   .2f);
    REQUIRE(directional.size() == 17);
    CHECK(directional.front().b.z == Approx(-.8f));
    CHECK(std::ranges::count_if(directional, [](const auto& edge) { return edge.dashed; }) == 12);
    for (const auto& edge : directional)
        if (edge.dashed)
            for (const auto p : {edge.a, edge.b}) {
                CHECK(std::abs(p.x - anchor.x) == Approx(2));
                CHECK(std::abs(p.y) == Approx(2));
                CHECK((p.z == -1 || p.z == -6));
            }
    // A 45-degree roll rotates the square's corners onto the world axes.
    const float c = std::sqrt(.5f);
    matrix[0] = 2 * c;
    matrix[1] = 2 * c;
    matrix[4] = -3 * c;
    matrix[5] = 3 * c;
    const auto rolled = world_light_wireframe(matrix,
                                              Light{.kind = LightKind::Directional,
                                                    .cast_shadows = true,
                                                    .shadow_extent = 2,
                                                    .shadow_near = 1,
                                                    .shadow_far = 6},
                                              .2f);
    REQUIRE(rolled.size() == directional.size());
    for (const auto& edge : rolled)
        if (edge.dashed)
            for (const auto p : {edge.a, edge.b}) {
                CHECK(std::min(std::abs(p.x - anchor.x), std::abs(p.y)) == Approx(0).margin(1e-5));
                CHECK(std::max(std::abs(p.x - anchor.x), std::abs(p.y)) == Approx(2 / c));
            }
}

TEST_CASE("Native viewport World selection favors the later exact depth tie", "[viewport-edit]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 5};
    camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    StageNode first{.id = id<StageNodeId>("first")};
    first.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane});
    auto later = first;
    later.id = id<StageNodeId>("later");
    auto far = first;
    far.id = id<StageNodeId>("far");
    far.transform.position.z = -2;
    source.stages.emplace(stage_id,
                          Stage{stage_id,
                                StageSpace::World3D,
                                {camera, first, later, far},
                                {{{{}, {camera.id}}, ViewportOutput{.admits_input = false}}}});
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const Rect viewport{0, 0, 100, 100};
    auto world =
        evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(), viewport, {});
    REQUIRE(world);
    const CanvasStageOutputFrame canvas{mount.key, world.value().camera, viewport, false, {}, {}};
    const std::array outputs{ViewportPickOutput{canvas, &world.value()}};
    const auto* selected = pick_viewport_node(snapshot, outputs, viewport, {50, 50});
    REQUIRE(selected);
    CHECK(selected->key.address.terminal == StageNodePath{later.id});
    CHECK_FALSE(pick_world_output(world.value(), {50, 50}));
    auto transparent_foreground = world.value();
    transparent_foreground.draws.clear();
    const std::array stacked{ViewportPickOutput{canvas, &world.value()},
                             ViewportPickOutput{canvas, &transparent_foreground}};
    // World3D targets clear to transparent black; empty foreground space must
    // pass through to earlier visible targets and never occlude earlier handles.
    CHECK(pick_viewport_node(snapshot, stacked, viewport, {50, 50}) == selected);
    CHECK_FALSE(
        noveltea::editor_preview::output_occludes_point(snapshot, stacked, 0, viewport, {50, 50}));
    // Opaque foreground coverage in the later World output occludes both the
    // earlier World target and any earlier handles at that point.
    const std::array opaque_stack{ViewportPickOutput{canvas, &world.value()},
                                  ViewportPickOutput{canvas, &world.value()}};
    CHECK(noveltea::editor_preview::output_occludes_point(snapshot, opaque_stack, 0, viewport,
                                                          {50, 50}));
    // A zero-alpha opaque draw still replaces earlier color/depth in its
    // World target; a zero-alpha blended draw does not.
    auto covered = outputs;
    covered[0].alpha = [&](auto occurrence, auto, Vec2) {
        return std::optional{occurrence == selected->occurrence ? 0.f : 1.f};
    };
    CHECK_FALSE(pick_viewport_node(snapshot, covered, viewport, {50, 50}));
    covered[0].world_transparent = [&](auto occurrence, auto) {
        return occurrence == selected->occurrence;
    };
    const auto* behind_alpha = pick_viewport_node(snapshot, covered, viewport, {50, 50});
    REQUIRE(behind_alpha);
    CHECK(behind_alpha->key.address.terminal == StageNodePath{first.id});
    // Alpha hole in a later World output must neither hit nor occlude earlier outputs.
    auto cutout_stack = opaque_stack;
    cutout_stack[1].alpha = [](auto, auto, Vec2) { return std::optional{0.f}; };
    cutout_stack[1].world_transparent = [](auto, auto) { return true; };
    CHECK_FALSE(noveltea::editor_preview::output_occludes_point(snapshot, cutout_stack, 0, viewport,
                                                                {50, 50}));
    CHECK(pick_viewport_node(snapshot, cutout_stack, viewport, {50, 50}) == selected);
    const auto marquee = noveltea::editor_preview::marquee_world_nodes(
        snapshot.stages.front(), world.value(), {50, 50}, {51, 51});
    CHECK(marquee.size() == 3); // Both overlapping planes and the occluded plane.
    CHECK(std::ranges::find(marquee, selected->occurrence) != marquee.end());
    ViewportEditOverlay overlay;
    REQUIRE(overlay.begin_world_group_move(snapshot.stages.front(), world.value(), marquee,
                                           {50, 50}, 1));
    REQUIRE(overlay.update({60, 55}, 1));
    const auto samples = overlay.group_samples(1);
    REQUIRE(samples.size() == 3);
    REQUIRE(samples.front().transform.position);
    for (const auto& sample : samples) {
        REQUIRE(sample.transform.position);
        CHECK(sample.transform.position->x == Approx(samples.front().transform.position->x));
        CHECK(sample.transform.position->y == Approx(samples.front().transform.position->y));
    }
    overlay.cancel();
    auto readonly = snapshot.stages.front();
    auto member = std::ranges::find(readonly.nodes, marquee.back(), &MountedStageNode::occurrence);
    REQUIRE(member != readonly.nodes.end());
    member->key.address.composition_instances.push_back({first.id});
    CHECK_FALSE(overlay.begin_world_group_move(readonly, world.value(), marquee, {50, 50}, 1));
    CHECK_FALSE(overlay.dragging());

    const auto first_node = std::ranges::find_if(snapshot.stages.front().nodes, [&](const auto& n) {
        return n.key.address.terminal == StageNodePath{first.id};
    });
    REQUIRE(first_node != snapshot.stages.front().nodes.end());
    const auto first_id = first_node->occurrence;
    auto clipped = world.value();
    const auto draw = std::ranges::find(clipped.draws, first_id, &WorldDraw::node);
    REQUIRE(draw != clipped.draws.end());
    draw->shape = InputBox{{.01f, -.02f, -.2f}, {.03f, .02f, .2f}};
    draw->world = identity_matrix;
    draw->world[14] = 4.95f;
    auto crossing = noveltea::editor_preview::marquee_world_nodes(snapshot.stages.front(), clipped,
                                                                  {72, 49}, {73, 51});
    CHECK(std::ranges::find(crossing, first_id) != crossing.end());
    draw->world[14] = 5.5f;
    auto behind = noveltea::editor_preview::marquee_world_nodes(snapshot.stages.front(), clipped,
                                                                {0, 0}, {100, 100});
    CHECK(std::ranges::find(behind, first_id) == behind.end());
    std::erase_if(clipped.draws, [&](const auto& d) { return d.node == first_id; });
    auto pivot = noveltea::editor_preview::marquee_world_nodes(snapshot.stages.front(), clipped,
                                                               {49, 49}, {51, 51});
    CHECK(std::ranges::find(pivot, first_id) != pivot.end());
}

TEST_CASE("Editor Model picking uses prepared triangles and bounded local geometry",
          "[viewport-edit][model]")
{
    using namespace noveltea::editor_preview;
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 5};
    camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    StageNode owner{.id = id<StageNodeId>("model")};
    Model attachment{id<AssetId>("triangle"), {.scene = 0}, {}, {}};
    attachment.playback_catalog = ModelPlaybackCatalog{{}, {}, {true}};
    attachment.node_keys = {{"triangle", 0}};
    owner.attachments.emplace_back(attachment);
    const auto composition = id<CompositionId>("nested");
    source.compositions.emplace(composition, Composition{composition, {owner}});
    StageNode instance{.id = id<StageNodeId>("instance")};
    instance.composition = composition;
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, owner, instance},
                                          {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto node = std::ranges::find_if(stage.nodes, [&](const auto& n) {
        return n.key.address.terminal == StageNodePath{owner.id};
    });
    REQUIRE(node != stage.nodes.end());
    const Rect viewport{0, 0, 100, 100};
    auto world = evaluate_world_output(stage, snapshot.outputs.front(), viewport, {});
    REQUIRE(world);
    auto model = std::make_shared<PreparedModel>();
    model->scenes = {{"scene", {0}}};
    model->nodes.push_back({.name = "triangle", .mesh = 0});
    model->materials.push_back({});
    PreparedModelPrimitive triangle;
    triangle.material = 0;
    triangle.vertices = {{{-1, -1, 0}}, {{1, -1, 0}}, {{-1, 1, 0}}};
    triangle.indices = {0, 1, 2};
    model->meshes.push_back({{triangle}});
    auto bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(
        prepared_model_geometry_bounds(*model));
    REQUIRE((*bounds)[0]);
    const auto local_bounds = *(*bounds)[0];
    ModelPoseInputMap inputs;
    inputs.emplace(node->occurrence,
                   std::make_shared<ModelPoseInputs>(ModelPoseInputs{model, bounds, {}, {}}));
    StageEvaluationSamples samples;
    samples.model_pose_inputs = inputs;
    ViewportEditOverlay overlay;
    CHECK(overlay.model_gesture_frame(stage, *node, world.value(), samples, 0));
    REQUIRE(overlay.begin_model_move(stage, *node, world.value(), samples, 0, {50, 50}, 1,
                                     {EditTool::Move, EditAxis::Free}));
    REQUIRE(overlay.update({60, 50}, 1));
    CHECK(overlay.displayed_samples(1).empty());
    REQUIRE(overlay.displayed_model_samples(1).at(node->occurrence).at(0).position);
    CHECK(overlay.active_model_key() == "triangle");
    REQUIRE(overlay.promote("model-edit", 1));
    CHECK_FALSE(overlay.displayed_model_samples(1).empty());
    CHECK(overlay.rebind(snapshot, 1, 2, {"model-edit"}));
    CHECK(overlay.displayed_model_samples(2).empty());
    // An additive edit displays an absolute pose but commits only the delta
    // relative to the rest transform. Untouched channels stay sparse.
    auto additive_stage = stage;
    auto additive_owner =
        std::ranges::find(additive_stage.nodes, node->occurrence, &MountedStageNode::occurrence);
    REQUIRE(additive_owner != additive_stage.nodes.end());
    auto& additive_model = std::get<Model>(additive_owner->attachments.front());
    additive_model.occurrence.local_overrides = {
        {0, {.position = Vec3{.25f, 0, 0}, .scale = Vec3{2, 2, 2}}, true}};
    model->nodes[0].rest_trs = Transform{.position = {1, 0, 0}};
    model->nodes[0].local = *local_matrix(*model->nodes[0].rest_trs);
    const auto additive_frame =
        overlay.model_gesture_frame(additive_stage, *additive_owner, world.value(), samples, 0);
    REQUIRE(additive_frame);
    CHECK(additive_frame->local.position.x == Approx(1.25));
    REQUIRE(overlay.begin_model_move(additive_stage, *additive_owner, world.value(), samples, 0,
                                     {50, 50}, 2, {EditTool::Move, EditAxis::Free}));
    REQUIRE(overlay.update({60, 50}, 2));
    const auto commit = overlay.active_model_commit();
    REQUIRE(commit);
    REQUIRE(commit->position);
    const auto visual = overlay.displayed_model_samples(2).at(node->occurrence).at(0);
    REQUIRE(visual.position);
    CHECK(commit->position->x == Approx(visual.position->x - 1));
    CHECK_FALSE(commit->scale);
    overlay.cancel();
    model->nodes[0].rest_trs.reset();
    model->nodes[0].local = identity_matrix;
    const auto nested = std::ranges::find_if(stage.nodes, [&](const auto& n) {
        return !n.key.address.composition_instances.empty() &&
               n.key.address.terminal == StageNodePath{owner.id};
    });
    REQUIRE(nested != stage.nodes.end());
    samples.model_pose_inputs[nested->occurrence] = inputs.at(node->occurrence);
    CHECK_FALSE(overlay.model_gesture_frame(stage, *nested, world.value(), samples, 0));
    CHECK_FALSE(overlay.begin_model_move(stage, *nested, world.value(), samples, 0, {50, 50}, 2,
                                         {EditTool::Move, EditAxis::Free}));
    world.value().draws.push_back(
        {node->occurrence, 0, WorldModelPrimitive{0, 0, 0, identity_matrix, local_bounds, false},
         identity_matrix, InputBox{{-1, -1, 0}, {1, 1, 0}}, false});
    const CanvasStageOutputFrame canvas{mount.key, world.value().camera, viewport, false, {}, {}};
    ViewportPickOutput output{canvas, &world.value()};
    output.model_inputs = &inputs;
    CHECK(pick_viewport_output(snapshot, output, viewport, {45, 55}) == &*node);
    const std::array outputs{output};
    const auto selected = pick_viewport_model_node(snapshot, outputs, viewport, {45, 55});
    REQUIRE(selected);
    CHECK(selected->occurrence == node->occurrence);
    CHECK(selected->model_node == 0);
    CHECK_FALSE(pick_viewport_model_node(snapshot, outputs, viewport, {60, 40}));
    CHECK(frame_world_model_selection(world.value(), node->occurrence, 0));
    CHECK_FALSE(frame_world_model_selection(world.value(), node->occurrence, 1));
    // The empty corner of the AABB is not rendered.
    CHECK_FALSE(pick_viewport_output(snapshot, output, viewport, {60, 40}));
    CHECK_FALSE(pick_world_output(world.value(), {45, 55}));

    const SpatialRay front{{-.25f, -.25f, 5}, {0, 0, -1}, .1f, 100};
    const SpatialRay back{{-.25f, -.25f, -5}, {0, 0, 1}, .1f, 100};
    auto remaining = model_pick_triangle_cap;
    auto hits = pick_model_draws(world.value(), inputs, front, remaining);
    REQUIRE(hits.front());
    CHECK(hits.front()->model_node == 0);
    CHECK(hits.front()->distance == Approx(5));
    CHECK_FALSE(hits.front()->bounds_only);
    CHECK(remaining == model_pick_triangle_cap - 1);
    CHECK_FALSE(pick_model_draws(world.value(), inputs, back, remaining).front());
    model->materials[0].double_sided = true;
    CHECK(pick_model_draws(world.value(), inputs, back, remaining).front());
    model->materials[0].double_sided = false;
    world.value().draws.front().world[0] = -1;
    const SpatialRay mirrored{{.25f, -.25f, 5}, {0, 0, -1}, .1f, 100};
    CHECK(pick_model_draws(world.value(), inputs, mirrored, remaining).front());
    world.value().draws.front().world = identity_matrix;

    // The rendered vertices are morphed first, then skinned in Model-root space.
    // Both translations move the hit outside the rigid mesh bounds.
    auto& part = std::get<WorldModelPrimitive>(world.value().draws.front().attachment);
    auto& primitive = model->meshes[0].primitives[0];
    primitive.has_skin_weights = true;
    primitive.morph_deltas = {{{0, {2, 0, 0}}, {1, {2, 0, 0}}, {2, {2, 0, 0}}}};
    part.morph_weights = {{0, 1}};
    auto palette = std::make_shared<std::vector<Mat4>>(1, identity_matrix);
    (*palette)[0][12] = 3;
    part.skin = 0;
    part.skin_matrices = palette;
    part.bounds = {{4, -1, 0}, {6, 1, 0}};
    ModelPickDeformationCache cache;
    const SpatialRay deformed{{4.75f, -.25f, 5}, {0, 0, -1}, .1f, 100};
    remaining = model_pick_triangle_cap;
    CHECK_FALSE(pick_model_draws(world.value(), inputs, front, remaining, {}, &cache).front());
    CHECK(cache.evaluations() == 0);
    REQUIRE(pick_model_draws(world.value(), inputs, deformed, remaining, {}, &cache).front());
    CHECK(cache.evaluations() == 1);
    part.skin_matrices = std::make_shared<std::vector<Mat4>>(*palette);
    REQUIRE(pick_model_draws(world.value(), inputs, deformed, remaining, {}, &cache).front());
    CHECK(cache.evaluations() == 1);
    // A changed morph sample invalidates the cached positions even if the skin
    // palette and asset stay identical.
    part.morph_weights[0] = .5f;
    part.bounds = {{3, -1, 0}, {5, 1, 0}};
    const SpatialRay changed{{3.75f, -.25f, 5}, {0, 0, -1}, .1f, 100};
    REQUIRE(pick_model_draws(world.value(), inputs, changed, remaining, {}, &cache).front());
    CHECK(cache.evaluations() == 2);
    auto moved_palette = std::make_shared<std::vector<Mat4>>(*palette);
    (*moved_palette)[0][12] = 4;
    part.skin_matrices = moved_palette;
    part.bounds = {{4, -1, 0}, {6, 1, 0}};
    REQUIRE(pick_model_draws(world.value(), inputs, deformed, remaining, {}, &cache).front());
    CHECK(cache.evaluations() == 3);
    const SpatialRay deformed_back{{4.75f, -.25f, -5}, {0, 0, 1}, .1f, 100};
    CHECK_FALSE(
        pick_model_draws(world.value(), inputs, deformed_back, remaining, {}, &cache).front());
    CHECK(pick_model_draws(world.value(), inputs, deformed_back, remaining, {}, &cache,
                           [](std::size_t) { return true; })
              .front());
    CHECK(cache.evaluations() == 3);
    // A replacement Prepared Model must not reuse the previous asset's vertices.
    auto replacement = std::make_shared<PreparedModel>(*model);
    inputs[node->occurrence] =
        std::make_shared<ModelPoseInputs>(ModelPoseInputs{replacement, bounds, {}, {}});
    REQUIRE(pick_model_draws(world.value(), inputs, deformed, remaining, {}, &cache).front());
    CHECK(cache.evaluations() == 4);
    inputs[node->occurrence] =
        std::make_shared<ModelPoseInputs>(ModelPoseInputs{model, bounds, {}, {}});
    part.skin.reset();
    part.skin_matrices.reset();
    model->meshes[0].morph_targets = {{"shift", 0, PreparedModelBounds{{0, 0, 0}, {2, 0, 0}}}};
    part.morph_weights = {{0, 1}};
    part.bounds = PreparedModelBounds{{-1, -1, 0}, {3, 1, 0}};
    const SpatialRay morph_only{{1.75f, -.25f, 5}, {0, 0, -1}, .1f, 100};
    REQUIRE(pick_model_draws(world.value(), inputs, morph_only, remaining, {}, &cache).front());
    CHECK(cache.evaluations() == 5);
    part.morph_weights.clear();
    part.bounds = local_bounds;

    // Broad-phase rejection spends no triangle budget, even with a large mesh.
    model->meshes[0].primitives[0].indices.resize(3 * model_pick_triangle_cap, 0);
    const SpatialRay miss{{2, 2, 5}, {0, 0, -1}, .1f, 100};
    remaining = model_pick_triangle_cap;
    CHECK_FALSE(pick_model_draws(world.value(), inputs, miss, remaining).front());
    CHECK(remaining == model_pick_triangle_cap);
    world.value().draws.push_back(world.value().draws.front());
    int diagnostics = 0;
    hits = pick_model_draws(world.value(), inputs, front, remaining, [&] { ++diagnostics; });
    REQUIRE(hits.size() == 2);
    REQUIRE(hits[0]);
    REQUIRE(hits[1]);
    CHECK(hits[0]->bounds_only);
    CHECK(hits[1]->bounds_only);
    CHECK(remaining == 0);
    CHECK(diagnostics == 1);
}

TEST_CASE("Room viewport selects exact repeated mount and nested Composition without granting edit "
          "authority",
          "[viewport-edit]")
{
    SpatialDefinitions source;
    const auto room = id<RoomId>("hall");
    const auto stage_id = id<StageId>("shared");
    const auto composition = id<CompositionId>("panel");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode leaf{.id = id<StageNodeId>("leaf")};
    leaf.attachments.emplace_back(Visual{.color = Color{1, 1, 1, 1}, .bounds = {0, 0, 20, 20}});
    source.compositions.emplace(composition, Composition{composition, {leaf}});
    StageNode instance{.id = id<StageNodeId>("instance")};
    instance.composition = composition;
    source.stages.emplace(stage_id,
                          Stage{stage_id,
                                StageSpace::Canvas2D,
                                {camera, instance},
                                {{{{}, {camera.id}}, ViewportOutput{.admits_input = false}}}});
    const RoomPresentationOwner owner{room};
    const StageMount back{{owner, id<StageMountSlotId>("back")}, stage_id};
    const StageMount front{{owner, id<StageMountSlotId>("front")}, stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {back, front}));
    const auto& snapshot = occurrences.snapshot();
    const Rect viewport{0, 0, 100, 100};
    auto bottom = evaluate_canvas_output(snapshot.stages[0], snapshot.outputs[0], viewport, {});
    auto top = evaluate_canvas_output(snapshot.stages[1], snapshot.outputs[1], viewport, {});
    REQUIRE(bottom);
    REQUIRE(top);
    const auto& draw = bottom.value().sprites.front();
    const Vec2 point{(draw.corners[0].x + draw.corners[2].x) / 2,
                     (draw.corners[0].y + draw.corners[2].y) / 2};
    const std::array outputs{ViewportPickOutput{bottom.value(), nullptr, false, false},
                             ViewportPickOutput{top.value(), nullptr, false, false}};
    using noveltea::editor_preview::pick_room_mount;
    auto hit = pick_room_mount(snapshot, outputs, viewport, point, room);
    REQUIRE(hit);
    CHECK(hit->slot == front.key.slot);
    CHECK(hit->stage == stage_id);
    CHECK(hit->composition == composition);
    ViewportEditOverlay overlay;
    for (const auto& node : snapshot.stages[1].nodes)
        CHECK_FALSE(overlay.writable(snapshot.stages[1], node));
    CHECK_FALSE(pick_room_mount(snapshot, outputs, viewport, point, id<RoomId>("other")));
    top.value().sprites.clear();
    hit = pick_room_mount(snapshot, outputs, viewport, point, room);
    REQUIRE(hit);
    CHECK(hit->slot == back.key.slot);
    // Raster holes in the front occurrence must not hide the rear slot.
    top.value().sprites =
        evaluate_canvas_output(snapshot.stages[1], snapshot.outputs[1], viewport, {})
            .value()
            .sprites;
    auto alpha_outputs = outputs;
    alpha_outputs[1].alpha = [](auto, auto, Vec2) { return std::optional{0.f}; };
    hit = pick_room_mount(snapshot, alpha_outputs, viewport, point, room);
    REQUIRE(hit);
    CHECK(hit->slot == back.key.slot);
    alpha_outputs[1].alpha = [](auto, auto, Vec2) { return std::optional<float>{}; };
    hit = pick_room_mount(snapshot, alpha_outputs, viewport, point, room);
    REQUIRE(hit);
    CHECK(hit->slot == front.key.slot);
}

TEST_CASE("Transparent World over Canvas2D preserves earlier pick and handle visibility",
          "[viewport-edit]")
{
    SpatialDefinitions source;
    const auto canvas_id = id<StageId>("canvas-bg");
    const auto world_id = id<StageId>("world-fg");
    StageNode canvas_camera{.id = id<StageNodeId>("cam2d")};
    canvas_camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    StageNode sprite{.id = id<StageNodeId>("bg-sprite")};
    sprite.attachments.emplace_back(Visual{.color = Color{1, 1, 1, 1}, .bounds = {0, 0, 100, 100}});
    source.stages.emplace(
        canvas_id, Stage{canvas_id,
                         StageSpace::Canvas2D,
                         {canvas_camera, sprite},
                         {{{{}, {canvas_camera.id}}, ViewportOutput{.admits_input = false}}}});

    StageNode world_camera{.id = id<StageNodeId>("cam3d")};
    world_camera.transform.position = {0, 0, 5};
    world_camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    StageNode cube{.id = id<StageNodeId>("fg-plane")};
    cube.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane});
    source.stages.emplace(
        world_id, Stage{world_id,
                        StageSpace::World3D,
                        {world_camera, cube},
                        {{{{}, {world_camera.id}}, ViewportOutput{.admits_input = false}}}});

    const auto owner = ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {{{owner, id<StageMountSlotId>("bg")}, canvas_id},
                                           {{owner, id<StageMountSlotId>("fg")}, world_id}}));
    const auto& snapshot = occurrences.snapshot();
    const Rect viewport{0, 0, 100, 100};
    auto bg = evaluate_canvas_output(snapshot.stages[0], snapshot.outputs[0], viewport, {});
    auto fg = evaluate_world_output(snapshot.stages[1], snapshot.outputs[1], viewport, {});
    REQUIRE(bg);
    REQUIRE(fg);
    const CanvasStageOutputFrame fg_canvas{
        snapshot.stages[1].key, fg.value().camera, viewport, false, {}, {}};
    std::array outputs{ViewportPickOutput{bg.value()}, ViewportPickOutput{fg_canvas, &fg.value()}};

    // Center hits opaque World plane and occludes earlier Canvas2D target/handles.
    const auto* center_hit = pick_viewport_node(snapshot, outputs, viewport, {50, 50});
    REQUIRE(center_hit);
    CHECK(center_hit->key.address.terminal == StageNodePath{cube.id});
    CHECK(
        noveltea::editor_preview::output_occludes_point(snapshot, outputs, 0, viewport, {50, 50}));

    // Transparent empty corner in World passes through to Canvas2D sprite and handles.
    const auto* corner_hit = pick_viewport_node(snapshot, outputs, viewport, {5, 5});
    REQUIRE(corner_hit);
    CHECK(corner_hit->key.address.terminal == StageNodePath{sprite.id});
    CHECK_FALSE(
        noveltea::editor_preview::output_occludes_point(snapshot, outputs, 0, viewport, {5, 5}));

    // Alpha hole in transparent World plane at center passes through to Canvas2D.
    outputs[1].alpha = [](auto, auto, Vec2) { return std::optional{0.f}; };
    outputs[1].world_transparent = [](auto, auto) { return true; };
    const auto* hole_hit = pick_viewport_node(snapshot, outputs, viewport, {50, 50});
    REQUIRE(hole_hit);
    CHECK(hole_hit->key.address.terminal == StageNodePath{sprite.id});
    CHECK_FALSE(
        noveltea::editor_preview::output_occludes_point(snapshot, outputs, 0, viewport, {50, 50}));
}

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
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence, {50, 50}, 8));
    REQUIRE(overlay.update({70, 60}, 8, {true, false}));
    const auto constrained = evaluate_canvas_output(stage, snapshot.outputs.front(),
                                                    {0, 0, 100, 100}, {}, {}, overlay.samples(8));
    REQUIRE(constrained);
    CHECK(constrained.value().sprites.front().corners[0].x -
              output.value().sprites.front().corners[0].x ==
          Approx(20));
    CHECK(constrained.value().sprites.front().corners[0].y ==
          Approx(output.value().sprites.front().corners[0].y));
}

TEST_CASE("Canvas move snaps in world and local frames before dominant-axis lock",
          "[viewport-edit]")
{
    using noveltea::editor_preview::EditOrientation;
    using noveltea::editor_preview::valid_snap_config;
    using noveltea::editor_preview::ViewportSnapConfig;
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const Rect viewport{0, 0, 100, 100};
    const auto output = evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {});
    REQUIRE(output);
    const auto* child = fixture.occurrences.resolve(fixture.child);
    REQUIRE(child);
    ViewportEditOverlay overlay;
    CHECK_FALSE(valid_snap_config({true, 0, 15, .1f}));
    CHECK_FALSE(valid_snap_config({true, 8, -1, .1f}));
    CHECK_FALSE(valid_snap_config({true, 8, 15, std::numeric_limits<float>::infinity()}));
    REQUIRE(overlay.set_snap_config(ViewportSnapConfig{true, 8, 15, .1f}));
    const auto check_displacement = [&](float x, float y) {
        const auto moved = evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {}, {},
                                                  overlay.samples(7));
        REQUIRE(moved);
        CHECK(moved.value().sprites.front().corners[0].x -
                  output.value().sprites.front().corners[0].x ==
              Approx(x).margin(.001));
        CHECK(moved.value().sprites.front().corners[0].y -
                  output.value().sprites.front().corners[0].y ==
              Approx(y).margin(.001));
    };
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence, {50, 50}, 7));
    REQUIRE(overlay.update({70, 62}, 7));
    check_displacement(16, 16);
    REQUIRE(overlay.update({70, 62}, 7, {false, false, true}));
    check_displacement(20, 12);
    REQUIRE(overlay.update({70, 62}, 7, {true, false, false}));
    check_displacement(16, 0);
    REQUIRE(overlay.readout());
    CHECK(overlay.readout()->handle == "Move · X");
    overlay.cancel();
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence, {50, 50}, 7,
                                      {EditTool::Move, EditAxis::X, EditOrientation::Local}));
    REQUIRE(overlay.update({70, 62}, 7));
    check_displacement(0, 16);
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

TEST_CASE("Canvas group moves publish and retire as a single speculative release",
          "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto* child = fixture.occurrences.resolve(fixture.child);
    const auto* inherited = fixture.occurrences.resolve(fixture.inherited);
    REQUIRE(child);
    REQUIRE(inherited);
    const auto evaluate = [&](const StageTransformSamples& samples = {}) {
        return evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {}, {},
                                      samples);
    };
    const auto base = evaluate();
    REQUIRE(base);
    const auto other = std::ranges::find_if(stage.nodes, [](const auto& node) {
        return node.authored.path.size() == 1 && node.authored.path.front().text() == "instance";
    });
    REQUIRE(other != stage.nodes.end());
    ViewportEditOverlay overlay;
    const std::array invalid{child->occurrence, inherited->occurrence};
    CHECK_FALSE(overlay.begin_canvas_group_move(stage, base.value(), invalid, {50, 50}, 7));
    CHECK_FALSE(overlay.dragging());
    CHECK(overlay.displayed_samples(7).empty());
    const std::array selected{child->occurrence, other->occurrence};
    auto singular = base.value();
    const auto parent_pose = std::ranges::find_if(singular.evaluated_nodes, [&](const auto& pose) {
        return pose.occurrence == *child->parent;
    });
    REQUIRE(parent_pose != singular.evaluated_nodes.end());
    parent_pose->transform.world[0] = parent_pose->transform.world[1] =
        parent_pose->transform.world[2] = 0;
    CHECK_FALSE(overlay.begin_canvas_group_move(stage, singular, selected, {50, 50}, 7));
    CHECK_FALSE(overlay.dragging());
    CHECK(overlay.displayed_samples(7).empty());
    REQUIRE(overlay.begin_canvas_group_move(stage, base.value(), selected, {50, 50}, 7));
    REQUIRE(overlay.update({70, 60}, 7));
    const auto release = overlay.promote_group("group", 7);
    REQUIRE(release.size() == 2);
    const auto samples = overlay.displayed_samples(7);
    REQUIRE(samples.size() == 2);
    CHECK(samples.at(child->occurrence).position->x == Approx(5.5));
    CHECK(samples.at(child->occurrence).position->y == Approx(2.5));
    CHECK(samples.at(other->occurrence).position->x == Approx(10));
    CHECK(samples.at(other->occurrence).position->y == Approx(5));
    const auto next = evaluate(samples);
    REQUIRE(next);
    REQUIRE(overlay.begin_canvas_group_move(stage, next.value(), selected, {70, 60}, 7));
    REQUIRE(overlay.update({80, 65}, 7));
    REQUIRE(overlay.promote_group("next", 7).size() == 2);
    const auto both = overlay.displayed_samples(7);
    REQUIRE(overlay.rebind(snapshot, 7, 8, {"group"}));
    CHECK(overlay.displayed_samples(8) == both);
    REQUIRE(overlay.discard_from("next"));
    CHECK(overlay.displayed_samples(8).empty());
}

TEST_CASE("Canvas group move never translates a selected descendant twice", "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto* child = fixture.occurrences.resolve(fixture.child);
    REQUIRE(child);
    REQUIRE(child->parent);
    const auto output =
        evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(output);
    const std::array selected{*child->parent, child->occurrence};
    ViewportEditOverlay overlay;
    REQUIRE(overlay.begin_canvas_group_move(stage, output.value(), selected, {50, 50}, 7));
    REQUIRE(overlay.update({70, 60}, 7));
    const auto samples = overlay.samples(7);
    REQUIRE(samples.size() == 1);
    CHECK(samples.contains(*child->parent));
    overlay.cancel();
    CHECK(overlay.displayed_samples(7).empty());
}

TEST_CASE("Canvas drop projection and workspace zoom use the same reference point",
          "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto output =
        evaluate_canvas_output(stage, snapshot.outputs.front(), {10, 20, 100, 100}, {});
    REQUIRE(output);
    auto frame = output.value();
    const Vec2 cursor{35, 95};
    const auto before = project_canvas_point(frame, cursor);
    REQUIRE(before);
    CHECK_FALSE(project_canvas_point(frame, {0, 0}));
    StageViewOverride view{frame.projection, frame.camera_world};
    REQUIRE(navigate_workspace(view, frame.viewport, WorkspaceCameraAction::Zoom,
                               {0, 0, std::log(2.0f)}, std::nullopt, cursor));
    frame.projection = std::get<Canvas2D>(view.projection);
    frame.camera_world = view.world;
    const auto after = project_canvas_point(frame, cursor);
    REQUIRE(after);
    CHECK(after->x == Approx(before->x));
    CHECK(after->y == Approx(before->y));
}

TEST_CASE("Released viewport overlays compose in FIFO order over the displayed pose",
          "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto* child = fixture.occurrences.resolve(fixture.child);
    REQUIRE(child);
    const auto output = [&](const StageTransformSamples& samples) {
        return evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {}, {},
                                      samples);
    };
    ViewportEditOverlay overlay;
    auto base = output({});
    REQUIRE(base);
    REQUIRE(overlay.begin_canvas_move(stage, base.value(), child->occurrence, {50, 50}, 7));
    REQUIRE(overlay.update({70, 60}, 7));
    REQUIRE(overlay.promote("first", 7));
    CHECK_FALSE(overlay.dragging());
    const auto first = overlay.displayed_samples(7);
    auto moved = output(first);
    REQUIRE(moved);
    REQUIRE(overlay.begin_canvas_move(stage, moved.value(), child->occurrence, {70, 60}, 7));
    REQUIRE(overlay.update({80, 65}, 7));
    REQUIRE(overlay.promote("second", 7));
    const auto second = overlay.displayed_samples(7);
    auto twice = output(second);
    REQUIRE(twice);
    CHECK(twice.value().sprites.front().corners[0].x - base.value().sprites.front().corners[0].x ==
          Approx(30));
    CHECK(twice.value().sprites.front().corners[0].y - base.value().sprites.front().corners[0].y ==
          Approx(15));
    CHECK_FALSE(overlay.samples_after_retirement(7, {"second"}));
    REQUIRE(overlay.samples_after_retirement(7, {"first"}) == second);
    REQUIRE(overlay.begin_canvas_move(stage, twice.value(), child->occurrence, {80, 65}, 7));
    REQUIRE(overlay.update({90, 75}, 7));
    const auto active = overlay.displayed_samples(7);
    REQUIRE(overlay.rebind(snapshot, 7, 8, {"first"}));
    CHECK(overlay.displayed_samples(8) == active);
    overlay.cancel();
    CHECK(overlay.displayed_samples(8) == second);
    REQUIRE(overlay.begin_canvas_move(stage, twice.value(), child->occurrence, {80, 65}, 8));
    REQUIRE(overlay.update({80, 65}, 8));
    CHECK_FALSE(overlay.promote("no-effect", 8));
    REQUIRE(overlay.begin_canvas_move(stage, twice.value(), child->occurrence, {80, 65}, 8));
    REQUIRE(overlay.update({100, 75}, 8));
    REQUIRE(overlay.promote("third", 8));
    REQUIRE(overlay.discard_from("third"));
    CHECK(overlay.displayed_samples(8) == second);
    REQUIRE(overlay.samples_after_retirement(8, {"second"})->empty());
    overlay.retire_prefix(1);
    CHECK(overlay.displayed_samples(8).empty());
}

TEST_CASE("Canvas rotation and scale are local under nonuniform parent scale", "[viewport-edit]")
{
    Fixture fixture;
    const auto& snapshot = fixture.occurrences.snapshot();
    auto stage = snapshot.stages.front();
    auto parent = std::ranges::find_if(stage.nodes, [](const auto& node) {
        return node.authored.path == StageNodePath{id<StageNodeId>("parent")};
    });
    REQUIRE(parent != stage.nodes.end());
    parent->authored_transform.position = {70, 44, 0};
    const auto camera = std::ranges::find_if(stage.nodes, [](const auto& node) {
        return node.authored.path == StageNodePath{id<StageNodeId>("camera")};
    });
    REQUIRE(camera != stage.nodes.end());
    camera->authored_transform.position = {3, -4, 0};
    camera->authored_transform.rotation = euler_yxz_degrees({0, 0, 23});
    camera->authored_transform.scale = {2, 2, 1};
    const auto mounted_child = std::ranges::find_if(
        stage.nodes, [&](const auto& node) { return node.key == fixture.child; });
    REQUIRE(mounted_child != stage.nodes.end());
    mounted_child->canvas.zpos = 30;
    mounted_child->canvas.zzoom = false;
    const auto output =
        evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(output);
    const auto* child = &*mounted_child;
    const auto pose = std::ranges::find_if(output.value().evaluated_nodes, [&](const auto& node) {
        return node.occurrence == child->occurrence;
    });
    REQUIRE(pose != output.value().evaluated_nodes.end());
    const auto view =
        canvas_view_matrix(output.value().projection, output.value().camera_world,
                           output.value().viewport, child->canvas.zpos, child->canvas.zzoom);
    REQUIRE(view);
    const auto center =
        transform_point(*view, transform_point(pose->transform.world, pose->transform.local.pivot));
    const auto projected_basis = multiply(*view, pose->transform.world);
    const auto along = [&](Vec3 axis, float distance) {
        const auto direction = transform_vector(projected_basis, axis);
        const auto length = std::hypot(direction.x, direction.y);
        return Vec2{center.x + distance * direction.x / length,
                    center.y + distance * direction.y / length};
    };
    ViewportEditOverlay overlay;
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence,
                                      along({1, 0, 0}, 10), 1, {EditTool::Rotate, EditAxis::Z}));
    REQUIRE(overlay.update(along({0, 1, 0}, 10), 1));
    const auto rotation = overlay.samples(1).at(child->occurrence);
    REQUIRE(rotation.rotation);
    CHECK_FALSE(rotation.position);
    const auto angles = authored_euler(*rotation.rotation);
    CHECK(angles.z == Approx(90));
    REQUIRE(overlay.canvas_rotation_arc());
    CHECK(overlay.canvas_rotation_arc()->radians == Approx(1.5707963f));
    const auto committed = overlay.release(1);
    REQUIRE(committed);
    REQUIRE(committed->rotation_degrees);
    CHECK(committed->rotation_degrees->z == Approx(90));
    CHECK(child->authored_transform.rotation == Quaternion{});

    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence,
                                      {center.x, center.y}, 2, {EditTool::Scale, EditAxis::X}));
    REQUIRE(overlay.update(along({1, 0, 0}, 25), 2));
    const auto scale = overlay.samples(2).at(child->occurrence);
    REQUIRE(scale.scale);
    CHECK(scale.scale->x == Approx(std::exp(.5f)));
    CHECK(scale.scale->y == Approx(1));
    CHECK(scale.scale->z == Approx(1));
    CHECK_FALSE(scale.rotation);
    REQUIRE(overlay.release(2));
    CHECK(child->authored_transform.scale == Vec3{1, 1, 1});

    REQUIRE(
        overlay.set_snap_config(noveltea::editor_preview::ViewportSnapConfig{true, 8, 15, .1f}));
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence,
                                      along({1, 0, 0}, 10), 3, {EditTool::Rotate, EditAxis::Z}));
    REQUIRE(overlay.update(along({0, 1, 0}, 10), 3, {.shift = true}));
    CHECK(authored_euler(*overlay.samples(3).at(child->occurrence).rotation).z == Approx(15));
    REQUIRE(overlay.update(along({0, 1, 0}, 10), 3, {.shift = true, .ctrl_or_cmd = true}));
    CHECK(authored_euler(*overlay.samples(3).at(child->occurrence).rotation).z == Approx(9));
    overlay.cancel();
    REQUIRE(overlay.begin_canvas_move(stage, output.value(), child->occurrence,
                                      {center.x, center.y}, 4, {EditTool::Scale, EditAxis::X}));
    REQUIRE(overlay.update(along({1, 0, 0}, 25), 4));
    CHECK(overlay.samples(4).at(child->occurrence).scale->x == Approx(1.6f));
    REQUIRE(overlay.update(along({1, 0, 0}, 25), 4, {.ctrl_or_cmd = true}));
    CHECK(overlay.samples(4).at(child->occurrence).scale->x == Approx(std::exp(.5f)));
    overlay.cancel();
}

TEST_CASE("Canvas Pivot Edit preserves projected pixels under parallax and pending releases",
          "[viewport-edit]")
{
    Fixture fixture;
    auto snapshot = fixture.occurrences.snapshot();
    auto& stage = snapshot.stages.front();
    const auto camera = std::ranges::find_if(stage.nodes, [](const auto& node) {
        return node.authored.path == StageNodePath{id<StageNodeId>("camera")};
    });
    REQUIRE(camera != stage.nodes.end());
    camera->authored_transform.position = {3, -4, 0};
    camera->authored_transform.rotation = euler_yxz_degrees({0, 0, 23});
    camera->authored_transform.scale = {2, 2, 1};
    const auto parent = std::ranges::find_if(stage.nodes, [](const auto& node) {
        return node.authored.path == StageNodePath{id<StageNodeId>("parent")};
    });
    REQUIRE(parent != stage.nodes.end());
    parent->authored_transform.position = {70, 44, 0};
    auto child = std::ranges::find_if(stage.nodes,
                                      [&](const auto& node) { return node.key == fixture.child; });
    REQUIRE(child != stage.nodes.end());
    child->authored_transform.rotation = euler_yxz_degrees({0, 0, 35});
    child->authored_transform.scale = {2, .5f, 1};
    child->authored_transform.pivot = {3, 4, 0};
    child->canvas.zpos = 30;
    for (bool zoom : {false, true}) {
        child->canvas.zzoom = zoom;
        const auto output = [&](const StageTransformSamples& samples) {
            return evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {}, {},
                                          samples);
        };
        const auto base = output({});
        REQUIRE(base);
        ViewportEditOverlay overlay;
        const auto occurrence = child->occurrence;
        REQUIRE(overlay.begin_canvas_move(stage, base.value(), occurrence, {50, 50}, 1,
                                          {.tool = EditTool::Pivot, .compensated_pivot = true}));
        REQUIRE(overlay.update({65, 58}, 1));
        const auto first = overlay.promote("pivot-a", 1);
        REQUIRE(first);
        REQUIRE(first->position);
        REQUIRE(first->pivot);
        const auto moved = output(overlay.displayed_samples(1));
        REQUIRE(moved);
        REQUIRE(moved.value().sprites.size() == base.value().sprites.size());
        REQUIRE_FALSE(moved.value().sprites.empty());
        const auto assert_anchored = [&](const CanvasStageOutputFrame& frame) {
            for (std::size_t i = 0; i < 4; ++i) {
                CHECK(frame.sprites.front().corners[i].x ==
                      Approx(base.value().sprites.front().corners[i].x).margin(.0001));
                CHECK(frame.sprites.front().corners[i].y ==
                      Approx(base.value().sprites.front().corners[i].y).margin(.0001));
            }
        };
        assert_anchored(moved.value());
        const auto screen_pivot = [&](const CanvasStageOutputFrame& frame) {
            const auto pose = std::ranges::find_if(frame.evaluated_nodes, [&](const auto& node) {
                return node.occurrence == occurrence;
            });
            REQUIRE(pose != frame.evaluated_nodes.end());
            const auto view =
                canvas_view_matrix(frame.projection, frame.camera_world, frame.viewport,
                                   child->canvas.zpos, child->canvas.zzoom);
            REQUIRE(view);
            return transform_point(
                *view, transform_point(pose->transform.world, pose->transform.local.pivot));
        };
        const auto initial_pivot = screen_pivot(base.value());
        const auto moved_pivot = screen_pivot(moved.value());
        CHECK(moved_pivot.x - initial_pivot.x == Approx(15).margin(.0001));
        CHECK(moved_pivot.y - initial_pivot.y == Approx(8).margin(.0001));
        const auto uncompensated = output({{occurrence, TransformOverride{.pivot = first->pivot}}});
        REQUIRE(uncompensated);
        CHECK(uncompensated.value().sprites.front().corners[0] !=
              base.value().sprites.front().corners[0]);
        REQUIRE(overlay.begin_canvas_move(stage, moved.value(), occurrence, {65, 58}, 1,
                                          {.tool = EditTool::Pivot, .compensated_pivot = true}));
        REQUIRE(overlay.update({80, 70}, 1));
        const auto second = overlay.promote("pivot-b", 1);
        REQUIRE(second);
        REQUIRE(second->position);
        REQUIRE(second->pivot);
        const auto twice = output(overlay.displayed_samples(1));
        REQUIRE(twice);
        assert_anchored(twice.value());
        const auto twice_pivot = screen_pivot(twice.value());
        CHECK(twice_pivot.x - initial_pivot.x == Approx(30).margin(.0001));
        CHECK(twice_pivot.y - initial_pivot.y == Approx(20).margin(.0001));
        REQUIRE(overlay.rebind(snapshot, 1, 2, {"pivot-a"}));
        CHECK(overlay.displayed_samples(2).at(occurrence) == *second);
        REQUIRE(overlay.begin_canvas_move(stage, twice.value(), occurrence, {80, 70}, 2,
                                          {.tool = EditTool::Pivot, .compensated_pivot = true}));
        REQUIRE(overlay.update({90, 80}, 2));
        overlay.cancel();
        CHECK(overlay.displayed_samples(2).at(occurrence) == *second);
    }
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
    parent.transform.billboard = Billboard::Full;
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
    const auto authored_parent =
        noveltea::editor_preview::authored_parent_world(stage, output.value(), *child);
    REQUIRE(authored_parent);
    const auto expected_parent = local_matrix(parent.transform);
    REQUIRE(expected_parent);
    for (std::size_t i = 0; i < expected_parent->size(); ++i)
        CHECK((*authored_parent)[i] == Approx((*expected_parent)[i]));
    const auto parent_pose = std::ranges::find(output.value().evaluated_nodes, *child->parent,
                                               &EvaluatedStageNode::occurrence);
    REQUIRE(parent_pose != output.value().evaluated_nodes.end());
    CHECK(parent_pose->transform.world != *authored_parent);
    const auto start = project_world_point(output.value(), {0, 0, 0});
    REQUIRE(start);
    CHECK_FALSE(project_world_point(output.value(), {0, 0, 11.95f}));
    CHECK_FALSE(project_world_point(output.value(), {0, 0, -100}));
    const auto clipped =
        noveltea::editor_preview::project_world_segment(output.value(), {0, 0, 11.95f}, {1, 0, 0});
    REQUIRE(clipped);
    CHECK(std::isfinite((*clipped)[0].x));
    CHECK((*clipped)[1].x > start->x);
    CHECK_FALSE(
        noveltea::editor_preview::project_world_segment(output.value(), {0, 0, 13}, {0, 0, 14}));
    const auto crossing =
        noveltea::editor_preview::project_world_segment(output.value(), {-100, 0, 0}, {1, 0, 0});
    REQUIRE(crossing);
    CHECK((*crossing)[0].x == Approx(viewport.x).margin(.001));
    CHECK((*crossing)[1].x > start->x);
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
        CHECK(overlay.local_fallback());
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
        CHECK(overlay.local_fallback());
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

TEST_CASE("World TRS eligibility is operation-specific, including reflected ancestors",
          "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    const auto nonuniform = local_matrix(Transform{.scale = {2, 1, 1}});
    REQUIRE(nonuniform);
    const auto move = world_gesture_frame(*nonuniform, {}, {EditTool::Move, EditAxis::Z});
    REQUIRE(move);
    CHECK_FALSE(move->local_fallback);
    const auto rotate = world_gesture_frame(*nonuniform, {}, {EditTool::Rotate, EditAxis::Z});
    REQUIRE(rotate);
    CHECK(rotate->local_fallback);
    CHECK(rotate->operation.orientation == EditOrientation::Local);
    const auto uniform = world_gesture_frame(*nonuniform, {}, {EditTool::Scale, EditAxis::Free});
    REQUIRE(uniform);
    CHECK_FALSE(uniform->local_fallback);

    Transform rotated{.rotation = euler_yxz_degrees({0, 0, 45}), .scale = {-1, 2, -3}};
    const auto scale =
        world_gesture_frame(identity_matrix, rotated, {EditTool::Scale, EditAxis::X});
    REQUIRE(scale);
    CHECK(scale->local_fallback);
    CHECK(scale->local_scale_axis == EditAxis::X);
    rotated.rotation = euler_yxz_degrees({0, 0, 90});
    const auto permutation =
        world_gesture_frame(identity_matrix, rotated, {EditTool::Scale, EditAxis::X});
    REQUIRE(permutation);
    CHECK_FALSE(permutation->local_fallback);
    CHECK(permutation->local_scale_axis == EditAxis::Y);

    const auto reflected = local_matrix(Transform{.scale = {-2, 2, 2}});
    REQUIRE(reflected);
    const auto mirrored = world_gesture_frame(*reflected, rotated, {EditTool::Rotate, EditAxis::Z});
    REQUIRE(mirrored);
    CHECK_FALSE(mirrored->local_fallback);
    CHECK(mirrored->local_rotation_axis.z == Approx(-1));
    CHECK(mirrored->local_rotation_axis.x == Approx(0));
    CHECK(mirrored->local_rotation_axis.y == Approx(0));
    auto singular = identity_matrix;
    singular[0] = 0;
    CHECK_FALSE(world_gesture_frame(singular, {}, {EditTool::Move, EditAxis::Free}));
}

TEST_CASE("World TRS counterexamples latch Local and reflections preserve signed transforms",
          "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    const auto stage_id = id<StageId>("world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 12};
    camera.attachments.emplace_back(Camera{Orthographic3D{10, .1f, 100}});
    StageNode parent{.id = id<StageNodeId>("parent")};
    StageNode mesh{.id = id<StageNodeId>("mesh")};
    mesh.transform.scale = {-1, 2, -3};
    mesh.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box});
    EditOperation operation{EditTool::Rotate, EditAxis::Z};
    bool fallback = true;
    bool reflected = false;
    SECTION("nonuniform parent and a 45 degree World rotation")
    {
        parent.transform.scale = {2, 1, 1};
    }
    SECTION("45 degree child and nonuniform World axis scale")
    {
        mesh.transform.rotation = euler_yxz_degrees({0, 0, 45});
        operation = {EditTool::Scale, EditAxis::X};
    }
    SECTION("reflected similarity and World rotation")
    {
        parent.transform.scale = {-2, 2, 2};
        fallback = false;
        reflected = true;
    }
    SECTION("reflected similarity and uniform World scale")
    {
        parent.transform.scale = {-2, 2, 2};
        operation = {EditTool::Scale, EditAxis::Free};
        fallback = false;
    }
    parent.children.push_back(mesh);
    SpatialDefinitions source;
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
    const auto output =
        evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 200, 200}, {});
    REQUIRE(output);
    ViewportEditOverlay overlay;
    REQUIRE(overlay.begin_world_move(stage, output.value(), child->occurrence, {100, 100}, 1,
                                     operation));
    CHECK(overlay.local_fallback() == fallback);
    // Returning to the identity delta must not change the gesture's admitted frame.
    REQUIRE(overlay.update({100, 100}, 1));
    CHECK(overlay.local_fallback() == fallback);
    REQUIRE(overlay.update({150, 100}, 1));
    CHECK(overlay.local_fallback() == fallback);
    const auto samples = overlay.samples(1);
    const auto& sample = samples.at(child->occurrence);
    if (operation.tool == EditTool::Rotate) {
        REQUIRE(sample.rotation);
        CHECK(authored_euler(*sample.rotation).z == Approx(reflected ? -45.f : 45.f).margin(.01));
        CHECK_FALSE(sample.scale);
    } else {
        REQUIRE(sample.scale);
        CHECK(sample.scale->x == Approx(-std::exp(.5f)));
        CHECK(sample.scale->y == Approx(fallback ? 2.f : 2.f * std::exp(.5f)));
        CHECK(sample.scale->z == Approx(fallback ? -3.f : -3.f * std::exp(.5f)));
        CHECK_FALSE(sample.rotation);
    }
    const auto evaluated =
        evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 200, 200}, {}, {}, samples);
    REQUIRE(evaluated);
    REQUIRE(evaluated.value().draws.size() == 1);
    if (reflected) {
        // A reflected parent's world X direction must rotate counterclockwise
        // by 45 degrees, not clockwise. The signed local scale stays intact.
        const auto direction = transform_vector(evaluated.value().draws.front().world, {1, 0, 0});
        CHECK(direction.x == Approx(std::sqrt(2.f)));
        CHECK(direction.y == Approx(std::sqrt(2.f)));
    }
    REQUIRE(overlay.release(1));
    CHECK(child->authored_transform.scale == mesh.transform.scale);
    CHECK(child->authored_transform.rotation == mesh.transform.rotation);
}

TEST_CASE("World group transform uses one affine operation around a shared centroid",
          "[viewport-edit][group-transform]")
{
    using namespace noveltea::editor_preview;
    const Vec3 centroid{1, 2, -3};
    Transform local{.position = {2, 1, 0},
                    .rotation = euler_yxz_degrees({12, 25, 30}),
                    .scale = {-1, 2, -3},
                    .pivot = {.5f, 1, -1}};
    auto parent = local_matrix(Transform{
        .position = {4, 2, 1}, .rotation = euler_yxz_degrees({0, 30, 0}), .scale = {-2, 2, 2}});
    REQUIRE(parent);
    WorldGroupTransformBasis basis{EditTool::Rotate, {0, 0, 1}};
    float delta = 45;
    Mat4 world_delta = *local_matrix(Transform{.rotation = euler_yxz_degrees({0, 0, delta})});
    SECTION("uniform scale also works with sheared ancestors")
    {
        basis = {EditTool::Scale, {}, {}, true};
        delta = 2;
        world_delta = *local_matrix(Transform{.scale = {2, 2, 2}});
        (*parent)[4] += .6f;
    }
    SECTION("rotation through a full revolution")
    {
        delta = 360;
        world_delta = identity_matrix;
    }
    REQUIRE(world_group_transform_eligible(*parent, local, basis));
    const auto sample = world_group_transform(*parent, local, centroid, basis, delta);
    REQUIRE(sample);
    REQUIRE(sample->position);
    CHECK_FALSE(sample->pivot);
    if (basis.tool == EditTool::Rotate) {
        REQUIRE(sample->rotation);
        CHECK_FALSE(sample->scale);
    } else {
        REQUIRE(sample->scale);
        CHECK(*sample->scale == Vec3{-2, 4, -6});
        CHECK_FALSE(sample->rotation);
    }
    const auto original = evaluate_transform(local, {}, {}, {}, *parent);
    const auto result = evaluate_transform(local, {}, {}, *sample, *parent);
    REQUIRE(original);
    REQUIRE(result);
    for (const auto point : std::array<Vec3, 4>{{{}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}) {
        const auto before = transform_point(original->world, point);
        const auto relative =
            Vec3{before.x - centroid.x, before.y - centroid.y, before.z - centroid.z};
        const auto moved = transform_vector(world_delta, relative);
        const auto actual = transform_point(result->world, point);
        CHECK(actual.x == Approx(centroid.x + moved.x).margin(.0001));
        CHECK(actual.y == Approx(centroid.y + moved.y).margin(.0001));
        CHECK(actual.z == Approx(centroid.z + moved.z).margin(.0001));
    }
}

TEST_CASE("World group handles require exact TRS for the whole gesture",
          "[viewport-edit][group-transform]")
{
    using namespace noveltea::editor_preview;
    const auto parent = *local_matrix(Transform{.scale = {2, 1, 1}});
    Transform local{.position = {2, 3, 4}, .scale = {-1, 2, -3}};
    const WorldGroupTransformBasis rotate_z{EditTool::Rotate, {0, 0, 1}};
    const WorldGroupTransformBasis rotate_x{EditTool::Rotate, {1, 0, 0}};
    const WorldGroupTransformBasis scale_x{EditTool::Scale, {1, 0, 0}};
    const WorldGroupTransformBasis scale_xy{EditTool::Scale, {1, 0, 0}, Vec3{0, 1, 0}};
    CHECK_FALSE(world_group_transform_eligible(parent, local, rotate_z));
    CHECK_FALSE(world_group_transform(parent, local, {}, rotate_z, 0));
    CHECK(world_group_transform_eligible(parent, local, rotate_x));
    REQUIRE(world_group_transform(parent, local, {}, rotate_x, 45));
    REQUIRE(world_group_transform(parent, local, {}, scale_x, 2));
    local.rotation = euler_yxz_degrees({0, 0, 45});
    CHECK_FALSE(world_group_transform_eligible(identity_matrix, local, scale_x));
    REQUIRE(world_group_transform_eligible(parent, local, scale_xy));
    const auto scaled = world_group_transform(parent, local, {}, scale_xy, 2);
    REQUIRE(scaled);
    REQUIRE(scaled->scale);
    CHECK(*scaled->scale == Vec3{-2, 4, -3});
    REQUIRE(scaled->position);
    CHECK(*scaled->position == Vec3{4, 6, 4});
    CHECK_FALSE(world_group_transform(parent, local, {}, scale_xy, 0));
    CHECK_FALSE(world_group_transform(parent, local, {}, scale_xy, -1));
    auto singular = parent;
    singular[0] = 0;
    CHECK_FALSE(world_group_transform_eligible(singular, local, scale_xy));
}

TEST_CASE("World group gestures share a frozen centroid and retire exact sparse root edits",
          "[viewport-edit][group-transform]")
{
    using namespace noveltea::editor_preview;
    const auto stage_id = id<StageId>("group-world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 12};
    camera.attachments.emplace_back(Camera{Orthographic3D{10, .1f, 100}});
    StageNode parent{.id = id<StageNodeId>("parent")};
    parent.transform.position = {-2, 0, 0};
    parent.transform.scale = {-2, 2, 2};
    StageNode child{.id = id<StageNodeId>("child")};
    child.transform.position = {1, 0, 0};
    parent.children.push_back(child);
    StageNode other{.id = id<StageNodeId>("other")};
    other.transform.position = {3, 1, 0};
    SpatialDefinitions source;
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, parent, other},
                                          {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto* a = occurrences.resolve(StageNodeKey{mount.key, {{}, {parent.id}}});
    const auto* b = occurrences.resolve(StageNodeKey{mount.key, {{}, {parent.id, child.id}}});
    const auto* c = occurrences.resolve(StageNodeKey{mount.key, {{}, {other.id}}});
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(c);
    const std::array selected{a->occurrence, b->occurrence, c->occurrence};
    const auto output =
        evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 200, 200}, {});
    REQUIRE(output);
    ViewportEditOverlay overlay;
    const auto group =
        overlay.world_group_selection(stage, output.value(), selected, EditOrientation::World);
    REQUIRE(group);
    REQUIRE(group->roots.size() == 2);
    CHECK(group->centroid.x == Approx(-1));
    CHECK(group->centroid.y == Approx(1.f / 3));
    const EditOperation rotate{EditTool::Rotate, EditAxis::Z};
    REQUIRE(overlay.begin_world_group_transform(stage, output.value(), selected, {100, 100}, 1,
                                                rotate));
    REQUIRE(overlay.update({100, 100}, 1));
    CHECK(overlay.promote_group("identity", 1).empty());
    REQUIRE(overlay.begin_world_group_transform(stage, output.value(), selected, {100, 100}, 1,
                                                rotate));
    REQUIRE(overlay.update({200, 100}, 1));
    const auto rotation = overlay.promote_group("rotate", 1);
    REQUIRE(rotation.size() == 2);
    for (const auto& sample : rotation) {
        CHECK(sample.occurrence != b->occurrence);
        REQUIRE(sample.transform.position);
        REQUIRE(sample.transform.rotation);
        CHECK_FALSE(sample.transform.scale);
    }
    auto rotated = evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 200, 200}, {}, {},
                                         overlay.displayed_samples(1));
    REQUIRE(rotated);
    const auto pose = [](const auto& output, auto occurrence) {
        return std::ranges::find(output.evaluated_nodes, occurrence,
                                 &EvaluatedStageNode::occurrence);
    };
    for (const auto occurrence : selected) {
        const auto original = pose(output.value(), occurrence)->transform;
        const auto current = pose(rotated.value(), occurrence)->transform;
        const auto before = transform_point(original.world, original.local.pivot);
        const auto after = transform_point(current.world, current.local.pivot);
        CHECK(after.x == Approx(group->centroid.x - (before.y - group->centroid.y)).margin(.001));
        CHECK(after.y == Approx(group->centroid.y + (before.x - group->centroid.x)).margin(.001));
    }
    REQUIRE(overlay.begin_world_group_transform(stage, rotated.value(), selected, {100, 100}, 1,
                                                {EditTool::Scale, EditAxis::Free}));
    REQUIRE(overlay.update({150, 100}, 1));
    REQUIRE(overlay.rebind(snapshot, 1, 2, {"rotate"}));
    REQUIRE(overlay.update({150, 100}, 2));
    const auto scale = overlay.promote_group("scale", 2);
    REQUIRE(scale.size() == 2);
    for (const auto& sample : scale) {
        REQUIRE(sample.transform.position);
        REQUIRE(sample.transform.scale);
        CHECK_FALSE(sample.transform.rotation);
        const auto original = pose(rotated.value(), sample.occurrence)->transform.local.scale;
        CHECK(sample.transform.scale->x == Approx(original.x * std::exp(.5f)));
        CHECK(sample.transform.scale->y == Approx(original.y * std::exp(.5f)));
    }
    REQUIRE(overlay.samples_after_retirement(2, {"scale"}));
    CHECK(overlay.samples_after_retirement(2, {"scale"})->empty());
}

TEST_CASE("World selection bounds aggregate visible descendants in root coordinates",
          "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("bounds-world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 12};
    camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    StageNode parent{.id = id<StageNodeId>("parent")};
    parent.transform.rotation = euler_yxz_degrees({0, 0, 30});
    StageNode child{.id = id<StageNodeId>("child")};
    child.transform.position = {2, 0, 0};
    child.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box});
    parent.children.push_back(child);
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
    auto output = evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 300, 300}, {});
    REQUIRE(output);
    auto frame = output.value();
    const auto* root = occurrences.resolve(StageNodeKey{mount.key, {{}, {parent.id}}});
    const auto* leaf = occurrences.resolve(StageNodeKey{mount.key, {{}, {parent.id, child.id}}});
    REQUIRE(root);
    REQUIRE(leaf);
    const std::array selection{root->occurrence, leaf->occurrence};
    const auto boxes = world_selection_bounds(stage, frame, selection);
    REQUIRE(boxes.size() == 1);
    CHECK(boxes.front().root == root->occurrence);
    CHECK(boxes.front().edges.size() == 12);
    REQUIRE(frame.draws.size() == 1);
    frame.draws.front().shape = Rect{-1, -1, 2, 2};
    const auto flat = world_selection_bounds(stage, frame, selection);
    REQUIRE(flat.size() == 1);
    CHECK(flat.front().edges.size() == 4);
    const std::array child_only{leaf->occurrence};
    const auto child_bounds = world_selection_bounds(stage, frame, child_only);
    REQUIRE(child_bounds.size() == 1);
    CHECK(child_bounds.front().root == leaf->occurrence);
    CHECK(child_bounds.front().edges.size() == 4);
    frame.draws.clear();
    CHECK(world_selection_bounds(stage, frame, selection).empty());
}

TEST_CASE("Humanoid viewport helpers resolve authored targets and the model-space pole",
          "[viewport-edit][vrm]")
{
    using namespace noveltea::editor_preview;
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 12};
    camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    StageNode avatar{.id = id<StageNodeId>("avatar")};
    avatar.transform.position = {2, 0, 0};
    StageNode target{.id = id<StageNodeId>("target")};
    target.transform.position = {4, 2, 0};
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, avatar, target},
                                          {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    auto output = evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 300, 300}, {});
    REQUIRE(output);
    const auto* mounted = occurrences.resolve(StageNodeKey{mount.key, {{}, {avatar.id}}});
    REQUIRE(mounted);
    auto selected = *mounted;
    Model model{id<AssetId>("avatar"), {.scene = 0}, {}, {}};
    model.gaze = ModelGazeIntent{ModelStageNodeTarget{{{}, {target.id}}, Vec3{0, 1, 0}}};
    model.gaze_binding = ModelGazeBinding{0};
    model.ik = {
        {ModelIkChain{ModelIkNodes{0, 1, 2}, ModelWorldPointTarget{{5, 1, 0}}, Vec3{0, 0, 1}}}};
    selected.attachments.emplace_back(model);
    auto input = std::make_shared<ModelPoseInputs>();
    input->model = std::make_shared<PreparedModel>();
    StageEvaluationSamples samples;
    samples.model_pose_inputs.emplace(selected.occurrence, input);
    auto& geometry = output.value();
    auto joint = identity_matrix;
    joint[12] = 2;
    joint[13] = 1;
    geometry.model_poses[selected.occurrence].nodes.push_back({0, joint, std::nullopt});
    // Disposable presentation transforms cannot redirect the authoritative target.
    geometry.evaluated_nodes.clear();
    const auto edges = world_humanoid_target_edges(stage, geometry, selected, samples, {});
    REQUIRE(edges.size() == 12);
    CHECK(edges[0][0] == Vec3{2, 1, 0});
    CHECK(edges[0][1] == Vec3{4, 3, 0});
    CHECK(edges[4][0] == Vec3{2, 1, 0});
    CHECK(edges[4][1] == Vec3{5, 1, 0});
    CHECK(edges[8][1] == Vec3{2, 1, 1});
    CHECK(world_humanoid_target_edges(stage, geometry, selected, {}, {}).empty());
}

TEST_CASE("World gizmo geometry and picking share camera depth and screen size", "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 12};
    camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    StageNode mesh{.id = id<StageNodeId>("mesh")};
    mesh.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box});
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, mesh},
                                          {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    auto output = evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 300, 300}, {});
    REQUIRE(output);
    auto frame = output.value();
    const auto handle_at = [](const auto& handles, EditTool tool, EditAxis axis) {
        return std::ranges::find_if(handles, [&](const auto& h) {
            return h.operation.tool == tool && h.operation.axis == axis;
        });
    };
    const auto pick = [&](const auto& handles, Vec2 point) {
        return pick_world_gizmo(handles, frame, point);
    };
    const auto check_size = [&] {
        const auto handles = world_gizmo(frame, {}, identity_matrix, {}, {EditTool::Move});
        const auto x = handle_at(handles, EditTool::Move, EditAxis::X);
        REQUIRE(x != handles.end());
        const auto z = handle_at(handles, EditTool::Move, EditAxis::Z);
        const auto xz = handle_at(handles, EditTool::Move, EditAxis::XZ);
        REQUIRE(z != handles.end());
        REQUIRE(xz != handles.end());
        CHECK_FALSE(z->enabled);
        CHECK_FALSE(xz->enabled);
        CHECK(z->mesh.vertices.front().color.a == 1);
        const auto gizmo = world_gizmo_projection(frame, {});
        REQUIRE(gizmo);
        float right = 0;
        for (const auto& vertex : x->mesh.vertices) {
            const auto p = project_world_point(*gizmo, vertex.position);
            REQUIRE(p);
            right = std::max(right, p->x);
        }
        CHECK(right == Approx(238).margin(2));
        const auto axis = pick(handles, {230, 150});
        REQUIRE(axis);
        CHECK(axis->axis == EditAxis::X);
        CHECK(handle_at(handles, EditTool::Move, EditAxis::Free) == handles.end());
        CHECK_FALSE(pick(handles, {150, 150}));
        const auto scale = world_gizmo(frame, {}, identity_matrix, {}, {EditTool::Scale});
        CHECK(handle_at(scale, EditTool::Scale, EditAxis::Free) == scale.end());
        CHECK_FALSE(pick(scale, {150, 150}));
        const auto plane = pick(handles, {168, 132});
        REQUIRE(plane);
        CHECK(plane->axis == EditAxis::XY);
    };
    check_size();
    frame.camera_world[14] = 24;
    auto matrices = camera_matrices(frame.projection, frame.camera_world, frame.viewport);
    REQUIRE(matrices);
    frame.matrices = *matrices;
    check_size();
    // Recover known world displacements through the true scene projection,
    // rather than treating the camera as frozen orthographic during a Move.
    {
        auto perspective = frame;
        perspective.projection = Perspective3D{100, .1f, 100};
        perspective.matrices = *camera_matrices(perspective.projection, perspective.camera_world,
                                                perspective.viewport);
        const Vec3 pivot{7, 3, 12};
        const Transform local{.rotation = euler_yxz_degrees({-20, 35, 10})};
        const auto center = project_world_point(perspective, pivot);
        REQUIRE(center);
        for (const auto axis : {EditAxis::X, EditAxis::XY, EditAxis::XZ, EditAxis::YZ}) {
            const auto constraint = world_gesture_frame(
                identity_matrix, local, {EditTool::Move, axis, EditOrientation::Local, true});
            REQUIRE(constraint);
            const auto a = constraint->world_axis;
            const auto b = constraint->second_world_axis;
            const Vec3 expected{a.x * 2 + b.x, a.y * 2 + b.y, a.z * 2 + b.z};
            const auto end = project_world_point(
                perspective, {pivot.x + expected.x, pivot.y + expected.y, pivot.z + expected.z});
            REQUIRE(end);
            const auto delta = world_translation_delta(perspective, pivot, *constraint,
                                                       {end->x - center->x, end->y - center->y});
            REQUIRE(delta);
            CHECK(delta->x == Approx(expected.x).margin(.0001f));
            CHECK(delta->y == Approx(expected.y).margin(.0001f));
            CHECK(delta->z == Approx(expected.z).margin(.0001f));
        }
    }
    // Under perspective, handles, picking and translation use the same
    // scene projection. Vary field of view, pivot position/depth and local axes.
    {
        // A world Z axis parallel to the camera's optical axis is still
        // visibly projected when its pivot is off-center.
        const Vec3 pivot{7, 3, 12};
        const auto handles = world_gizmo(frame, pivot, identity_matrix, {}, {EditTool::Move});
        const auto z = handle_at(handles, EditTool::Move, EditAxis::Z);
        REQUIRE(z != handles.end());
        CHECK(z->enabled);
        const auto* cone = std::get_if<GizmoHandle::Cone>(&z->hit_shapes.front());
        REQUIRE(cone);
        const auto gizmo = world_gizmo_projection(frame, pivot);
        REQUIRE(gizmo);
        const auto center = project_world_point(frame, pivot);
        const auto tip = project_world_point(*gizmo, cone->tip);
        REQUIRE(center);
        REQUIRE(tip);
        CHECK(tip->x > center->x);
        CHECK(tip->y < center->y);
        const auto constraint = world_gesture_frame(identity_matrix, {}, z->operation);
        REQUIRE(constraint);
        const auto delta = world_translation_delta(frame, pivot, *constraint,
                                                   {tip->x - center->x, tip->y - center->y});
        REQUIRE(delta);
        CHECK(delta->x == Approx(0));
        CHECK(delta->y == Approx(0));
        CHECK(pivot.z + delta->z == Approx(cone->tip.z).margin(.002f));
    }
    for (const float fov : {35.f, 60.f, 100.f}) {
        auto perspective = frame;
        perspective.projection = Perspective3D{fov, .1f, 100};
        const auto camera =
            camera_matrices(perspective.projection, perspective.camera_world, perspective.viewport);
        REQUIRE(camera);
        perspective.matrices = *camera;
        for (const Vec3 pivot :
             std::array<Vec3, 5>{{{0, 0, 0}, {7, 0, 0}, {-7, 3, 0}, {2, -3, 12}, {-2, 1, -12}}}) {
            const auto center = project_world_point(perspective, pivot);
            REQUIRE(center);
            const auto gizmo = world_gizmo_projection(perspective, pivot);
            REQUIRE(gizmo);
            REQUIRE(std::holds_alternative<Perspective3D>(gizmo->projection));
            CHECK(gizmo->draws.empty());
            CHECK(gizmo->evaluated_nodes.empty());
            const auto projected_center = project_world_point(*gizmo, pivot);
            REQUIRE(projected_center);
            CHECK(projected_center->x == Approx(center->x).margin(.001f));
            CHECK(projected_center->y == Approx(center->y).margin(.001f));
            const Transform local{.rotation = euler_yxz_degrees({-25, 45, 15})};
            const auto handles =
                world_gizmo(perspective, pivot, identity_matrix, local,
                            {EditTool::Select, EditAxis::Free, EditOrientation::Local},
                            {.radius = 120, .thickness = 2.5f});
            for (const auto axis : {EditAxis::X, EditAxis::Y, EditAxis::Z}) {
                const auto arrow = handle_at(handles, EditTool::Move, axis);
                REQUIRE(arrow != handles.end());
                const auto* cone = std::get_if<GizmoHandle::Cone>(&arrow->hit_shapes.front());
                REQUIRE(cone);
                const auto visible_tip = project_world_point(*gizmo, cone->tip);
                const auto scene_tip = project_world_point(perspective, cone->tip);
                REQUIRE(visible_tip);
                REQUIRE(scene_tip);
                const Vec2 shown{visible_tip->x - center->x, visible_tip->y - center->y};
                const Vec2 actual{scene_tip->x - center->x, scene_tip->y - center->y};
                CHECK(shown.x == Approx(actual.x).margin(.002f));
                CHECK(shown.y == Approx(actual.y).margin(.002f));
                if (arrow->enabled) {
                    const auto constraint =
                        world_gesture_frame(identity_matrix, local, arrow->operation);
                    REQUIRE(constraint);
                    const auto delta =
                        world_translation_delta(perspective, pivot, *constraint, shown);
                    REQUIRE(delta);
                    CHECK(pivot.x + delta->x == Approx(cone->tip.x).margin(.002f));
                    CHECK(pivot.y + delta->y == Approx(cone->tip.y).margin(.002f));
                    CHECK(pivot.z + delta->z == Approx(cone->tip.z).margin(.002f));
                }
            }
            const auto roll = handle_at(handles, EditTool::Rotate, EditAxis::View);
            REQUIRE(roll != handles.end());
            const auto* band = std::get_if<GizmoHandle::RingBand>(&roll->hit_shapes.front());
            REQUIRE(band);
            CHECK(roll->operation.reference_radius == Approx(120));
            for (const auto direction :
                 std::array<Vec3, 4>{{{1, 0, 0}, {0, 1, 0}, {-1, 0, 0}, {0, -1, 0}}}) {
                const auto edge =
                    project_world_point(*gizmo, {pivot.x + direction.x * band->radius,
                                                 pivot.y + direction.y * band->radius,
                                                 pivot.z + direction.z * band->radius});
                REQUIRE(edge);
                CHECK(std::hypot(edge->x - center->x, edge->y - center->y) ==
                      Approx(102.f).margin(.01f));
            }
            for (const auto& handle : handles) {
                for (const auto& vertex : handle.mesh.vertices) {
                    if (const auto point = project_world_point(*gizmo, vertex.position)) {
                        const float reach = std::hypot(point->x - center->x, point->y - center->y);
                        if (handle.operation.tool == EditTool::Rotate &&
                            handle.operation.axis != EditAxis::View)
                            CHECK(reach <
                                  102.f); // All colored ring geometry is inside the roll ring.
                        if (handle.operation.tool == EditTool::Move)
                            CHECK(reach <= 132.01f); // No oversized perspective arrows.
                    }
                }
            }
            // Picking and diagnostic edges must agree with the scene frame.
            const auto x = handle_at(handles, EditTool::Move, EditAxis::X);
            REQUIRE(x != handles.end());
            REQUIRE(x->enabled);
            const auto edges = world_gizmo_pick_edges(*x, perspective);
            const auto expected = world_gizmo_pick_edges(*x, *gizmo);
            REQUIRE_FALSE(edges.empty());
            REQUIRE(edges.size() == expected.size());
            for (std::size_t i = 0; i < edges.size(); ++i) {
                CHECK(edges[i].screen == expected[i].screen);
                CHECK(edges[i].clip_w == expected[i].clip_w);
            }
            // An offscreen arrow remains clipped, not pickable outside the
            // output. Check admission for a visible projected edge.
            const auto visible = std::ranges::find_if(edges, [&](const auto& edge) {
                return perspective.viewport.contains(edge.screen[0]);
            });
            if (visible != edges.end()) {
                const auto picked =
                    pick_world_gizmo(std::span{&*x, 1}, perspective, visible->screen[0]);
                REQUIRE(picked);
                CHECK(picked->axis == EditAxis::X);
            }
        }
    }
    frame.projection = Orthographic3D{10, .1f, 100};
    matrices = camera_matrices(frame.projection, frame.camera_world, frame.viewport);
    REQUIRE(matrices);
    frame.matrices = *matrices;
    check_size();
    // A new revolution starts a fresh visual sweep in either direction.
    for (const float angle : {90.f, -90.f}) {
        const auto first = world_rotation_sweep(frame, {}, {0, 0, 1}, {1, 0, 0}, angle, false);
        const auto next = world_rotation_sweep(frame, {}, {0, 0, 1}, {1, 0, 0},
                                               angle > 0 ? angle + 360 : angle - 360, false);
        REQUIRE(!first.vertices.empty());
        REQUIRE(first.vertices.size() == next.vertices.size());
        for (std::size_t i = 0; i < first.vertices.size(); ++i)
            CHECK(first.vertices[i].position == next.vertices[i].position);
    }
    CHECK(world_rotation_sweep(frame, {}, {0, 0, 1}, {1, 0, 0}, 360, false).indices.empty());
    CHECK(world_rotation_sweep(frame, {}, {0, 0, 1}, {1, 0, 0}, -720, false).indices.empty());
    const auto select = world_gizmo(frame, {}, identity_matrix, {}, {EditTool::Select});
    CHECK(handle_at(select, EditTool::Move, EditAxis::X) != select.end());
    CHECK(handle_at(select, EditTool::Rotate, EditAxis::X) != select.end());
    CHECK(handle_at(select, EditTool::Rotate, EditAxis::View) != select.end());
    CHECK(handle_at(select, EditTool::Move, EditAxis::Free) == select.end());
    const auto roll = pick(select, {150 + 68 / std::sqrt(2.f), 150 - 68 / std::sqrt(2.f)});
    REQUIRE(roll);
    CHECK(roll->tool == EditTool::Rotate);
    CHECK(roll->axis == EditAxis::View);
    // The reduced outer ring shares its visible dimensions with the picker.
    for (auto [plane, perpendicular] :
         std::array{std::pair{EditAxis::XY, EditAxis::Z}, std::pair{EditAxis::XZ, EditAxis::Y},
                    std::pair{EditAxis::YZ, EditAxis::X}}) {
        const auto handle = handle_at(select, EditTool::Move, plane);
        const auto arrow = handle_at(select, EditTool::Move, perpendicular);
        REQUIRE(handle != select.end());
        REQUIRE(arrow != select.end());
        for (const auto& vertex : handle->mesh.vertices) {
            CHECK(vertex.color == arrow->mesh.vertices.front().color);
            CHECK(vertex.normal == Vec3{});
        }
    }
    const auto view_handle = handle_at(select, EditTool::Rotate, EditAxis::View);
    REQUIRE(view_handle != select.end());
    const auto* band = std::get_if<GizmoHandle::RingBand>(&view_handle->hit_shapes.front());
    REQUIRE(band);
    CHECK(band->radius == Approx(10.f * 68.f / 300.f));
    CHECK(band->thickness == Approx(10.f * 80.f / 300.f * .0125f * 1.5f));

    // Camera alignment changes picking eligibility, not visible geometry.
    // All three axis rings remain single semicircles (49 rows of 8 vertices)
    // and only the view roll ring is a full circle.
    for (float degrees : {-20.f, -12.f, -8.f, -1.f, 0.f, 1.f, 8.f, 12.f, 20.f}) {
        auto camera_frame = frame;
        const auto rotation =
            local_matrix(Transform{.rotation = euler_yxz_degrees({0, degrees, 0})});
        REQUIRE(rotation);
        camera_frame.camera_world = *rotation;
        const auto position = transform_vector(*rotation, {0, 0, 24});
        camera_frame.camera_world[12] = position.x;
        camera_frame.camera_world[13] = position.y;
        camera_frame.camera_world[14] = position.z;
        const auto camera = camera_matrices(camera_frame.projection, camera_frame.camera_world,
                                            camera_frame.viewport);
        REQUIRE(camera);
        camera_frame.matrices = *camera;
        const auto combined =
            world_gizmo(camera_frame, {}, identity_matrix, {}, {EditTool::Select});
        for (auto axis : {EditAxis::X, EditAxis::Y, EditAxis::Z}) {
            const auto arrow = handle_at(combined, EditTool::Move, axis);
            REQUIRE(arrow != combined.end());
            CHECK(std::ranges::all_of(arrow->mesh.vertices,
                                      [](const auto& v) { return v.color.a == 1; }));
            const auto ring = handle_at(combined, EditTool::Rotate, axis);
            REQUIRE(ring != combined.end());
            CHECK(ring->mesh.vertices.size() == 49 * 8);
            CHECK(std::ranges::all_of(ring->mesh.vertices,
                                      [](const auto& v) { return v.color.a == 1; }));
            CHECK(std::ranges::count_if(combined, [&](const auto& h) {
                      return h.operation.tool == EditTool::Rotate && h.operation.axis == axis;
                  }) == 1);
        }
        const auto roll = handle_at(combined, EditTool::Rotate, EditAxis::View);
        REQUIRE(roll != combined.end());
        CHECK(roll->mesh.vertices.size() == 48 * 8);
        const auto z = handle_at(combined, EditTool::Move, EditAxis::Z);
        if (std::abs(degrees) < 8)
            CHECK_FALSE(z->enabled);
        if (std::abs(degrees) > 8)
            CHECK(z->enabled);
    }
    const auto move = world_gizmo(frame, {}, identity_matrix, {}, {EditTool::Move});
    CHECK_FALSE(pick(move, {190, 150})); // Shaft only.
    const auto forgiving = pick(move, {243, 150});
    REQUIRE(forgiving);
    CHECK(forgiving->axis == EditAxis::X);
    CHECK_FALSE(pick(move, {248, 150}));
    const auto x_handle = handle_at(move, EditTool::Move, EditAxis::X);
    REQUIRE(x_handle != move.end());
    const auto regions = world_gizmo_hit_regions(*x_handle, frame, 1);
    const auto covers = [](const auto& spans, Vec2 point) {
        return std::ranges::any_of(spans, [&](const auto& span) { return span.contains(point); });
    };
    CHECK(covers(regions, {230, 150}));
    CHECK(covers(regions, {243, 150}));
    CHECK_FALSE(covers(regions, {248, 150}));
    CHECK_FALSE(covers(regions, {190, 150}));
    for (const auto& span : regions) {
        CHECK(span.x >= frame.viewport.x);
        CHECK(span.y >= frame.viewport.y);
        CHECK(span.x + span.width <= frame.viewport.x + frame.viewport.width);
        CHECK(span.y + span.height <= frame.viewport.y + frame.viewport.height);
    }
    WorldGizmoStyle precise_style;
    precise_style.pick_tolerance = 0;
    const auto precise =
        world_gizmo(frame, {}, identity_matrix, {}, {EditTool::Move}, precise_style);
    CHECK_FALSE(pick(precise, {243, 150}));
    REQUIRE(pick(precise, {230, 150}));
    CHECK(pick(precise, {230, 150})->axis == EditAxis::X);
    const auto precise_x = handle_at(precise, EditTool::Move, EditAxis::X);
    REQUIRE(precise_x != precise.end());
    const auto precise_regions = world_gizmo_hit_regions(*precise_x, frame, 1);
    CHECK(covers(precise_regions, {230, 150}));
    CHECK_FALSE(covers(precise_regions, {243, 150}));
    // A padded region with a stronger priority cannot steal a direct hit.
    auto proximity = *x_handle;
    proximity.operation.axis = EditAxis::Y;
    proximity.priority = 0;
    proximity.hit_shapes.clear();
    for (auto& vertex : proximity.mesh.vertices)
        vertex.position.x -= 15.f / 30;
    const std::array proximity_only{proximity};
    REQUIRE(pick(proximity_only, {230, 150}));
    const std::array overlap{proximity, *x_handle};
    REQUIRE(pick(overlap, {230, 150}));
    CHECK(pick(overlap, {230, 150})->axis == EditAxis::X);
    // Among direct hits the foremost handle wins, then depth, then priority.
    auto nearer = *x_handle;
    nearer.operation.axis = EditAxis::Y;
    nearer.priority = x_handle->priority + 1;
    nearer.hit_shapes.clear();
    for (auto& vertex : nearer.mesh.vertices)
        vertex.position.z += .5f;
    std::array depth_overlap{*x_handle, nearer};
    REQUIRE(pick(depth_overlap, {230, 150}));
    CHECK(pick(depth_overlap, {230, 150})->axis == EditAxis::Y);
    depth_overlap[0].mesh.foremost = true;
    CHECK(pick(depth_overlap, {230, 150})->axis == EditAxis::X);
    depth_overlap[0].mesh.foremost = false;
    depth_overlap[1] = *x_handle;
    depth_overlap[1].operation.axis = EditAxis::Y;
    depth_overlap[1].priority = x_handle->priority - 1;
    CHECK(pick(depth_overlap, {230, 150})->axis == EditAxis::Y);
    CHECK(world_gizmo_reference_radius({0, 0, 300, 300}, 1, {}) == Approx(80));
    CHECK(world_gizmo_reference_radius({0, 0, 600, 600}, 2, {}) == Approx(160));
    CHECK(world_gizmo_reference_radius({0, 0, 100, 100}, 1, {}) == Approx(80));
    CHECK(world_gizmo_reference_radius({0, 0, 300, 300}, 1, {.radius = 200}) == Approx(200));
    CHECK(world_gizmo_reference_radius({0, 0, 600, 600}, 2, {.radius = 200}) == Approx(400));
    CHECK(world_gizmo_reference_radius({0, 0, 0, 300}, 1, {}) == 0);
    CHECK(valid_world_gizmo_style({.radius = 200, .thickness = .25f}));
    CHECK_FALSE(valid_world_gizmo_style({.radius = 201}));
    CHECK_FALSE(valid_world_gizmo_style({.thickness = .24f}));
    CHECK(world_gizmo_reference_radius({0, 0, 1000, 1000}, 1, {.radius = 200}) == Approx(200));
    CHECK_FALSE(valid_world_gizmo_style({.pick_tolerance = -.01f}));
    CHECK_FALSE(valid_world_gizmo_style({.opacity = std::numeric_limits<float>::quiet_NaN()}));
    CHECK(valid_world_viewport_style({}));
    WorldViewportStyle invalid;
    invalid.selection.outline_width = 10.f;
    CHECK(valid_world_viewport_style(invalid));
    invalid.selection.outline_width = 10.1f;
    CHECK_FALSE(valid_world_viewport_style(invalid));
    WorldGizmoStyle translucent_style;
    translucent_style.opacity = .25f;
    const auto translucent =
        world_gizmo(frame, {}, identity_matrix, {}, {EditTool::Move}, translucent_style);
    REQUIRE(translucent.size() == move.size());
    for (std::size_t h = 0; h < move.size(); ++h) {
        CHECK(translucent[h].pick_padding == move[h].pick_padding);
        REQUIRE(translucent[h].mesh.vertices.size() == move[h].mesh.vertices.size());
        for (std::size_t v = 0; v < move[h].mesh.vertices.size(); ++v) {
            CHECK(translucent[h].mesh.vertices[v].position == move[h].mesh.vertices[v].position);
            CHECK(translucent[h].mesh.vertices[v].color.a ==
                  Approx(.25f * move[h].mesh.vertices[v].color.a));
        }
    }
    const auto pivot = world_gizmo(frame, {}, identity_matrix, {}, {EditTool::Pivot});
    CHECK(handle_at(pivot, EditTool::Pivot, EditAxis::X) != pivot.end());
    CHECK(handle_at(pivot, EditTool::Pivot, EditAxis::Free) != pivot.end());
    CHECK(handle_at(pivot, EditTool::Pivot, EditAxis::XY) == pivot.end());
    const auto pivot_pick = pick(pivot, {150, 150});
    REQUIRE(pivot_pick);
    CHECK(pivot_pick->tool == EditTool::Pivot);
    const auto rotate = world_gizmo(frame, {}, identity_matrix, {}, {EditTool::Rotate});
    CHECK(handle_at(rotate, EditTool::Rotate, EditAxis::View) != rotate.end());
    const auto grazing = handle_at(rotate, EditTool::Rotate, EditAxis::X);
    REQUIRE(grazing != rotate.end());
    CHECK_FALSE(grazing->grazing_capsules.empty());
    const auto face_on = pick(rotate, {208, 150});
    REQUIRE(face_on);
    CHECK(face_on->tool == EditTool::Rotate);
    // Analytic primitive filters must not reject a rendered triangle.
    // Exercise the non-grazing ray path in every mode on a pitched/orbited camera.
    auto angled = frame;
    Transform camera_pose{.position = {8, 6, 12}, .rotation = euler_yxz_degrees({-20, 33, 0})};
    const auto camera_matrix = local_matrix(camera_pose);
    REQUIRE(camera_matrix);
    angled.camera_world = *camera_matrix;
    const auto angled_matrices =
        camera_matrices(angled.projection, angled.camera_world, angled.viewport);
    REQUIRE(angled_matrices);
    angled.matrices = *angled_matrices;
    for (auto tool : {EditTool::Select, EditTool::Move, EditTool::Rotate, EditTool::Scale}) {
        const auto handles = world_gizmo(angled, {}, identity_matrix, {}, {tool}, precise_style);
        REQUIRE_FALSE(handles.empty());
        auto exact = handles;
        for (auto& h : exact)
            h.hit_shapes.clear();
        const auto pivot = project_world_point(angled, {});
        REQUIRE(pivot);
        for (int x = -85; x <= 85; x += 5)
            for (int y = -85; y <= 85; y += 5) {
                const Vec2 point{pivot->x + x, pivot->y + y};
                const auto a = pick_world_gizmo(handles, angled, point),
                           b = pick_world_gizmo(exact, angled, point);
                REQUIRE(a.has_value() == b.has_value());
                if (a) {
                    CHECK(a->tool == b->tool);
                    CHECK(a->axis == b->axis);
                }
            }
    }
    const auto front = world_gizmo(angled, {}, identity_matrix, {}, {EditTool::Move});
    const auto x_axis = handle_at(front, EditTool::Move, EditAxis::X);
    REQUIRE(x_axis != front.end());
    CHECK(
        std::ranges::all_of(x_axis->mesh.vertices, [](const auto& v) { return v.position.x > 0; }));
    camera_pose.position.x = -8;
    camera_pose.rotation = euler_yxz_degrees({-20, -33, 0});
    angled.camera_world = *local_matrix(camera_pose);
    angled.matrices = *camera_matrices(angled.projection, angled.camera_world, angled.viewport);
    const auto from_behind = world_gizmo(angled, {}, identity_matrix, {}, {EditTool::Move});
    const auto positive_x = handle_at(from_behind, EditTool::Move, EditAxis::X);
    REQUIRE(positive_x != from_behind.end());
    CHECK(std::ranges::all_of(positive_x->mesh.vertices,
                              [](const auto& v) { return v.position.x > 0; }));
    const auto ring = pick(rotate, {150, 150});
    // The camera-facing part of a grazing ring projects through the pivot.
    REQUIRE(ring);
    CHECK(ring->tool == EditTool::Rotate);
    for (const auto& h : select) {
        CHECK_FALSE(h.mesh.vertices.empty());
        CHECK_FALSE(h.mesh.indices.empty());
        CHECK(h.mesh.indices.size() % 3 == 0);
        for (const auto index : h.mesh.indices)
            REQUIRE(index < h.mesh.vertices.size());
    }
    // Same geometric depth is resolved deterministically, then a closer
    // handle wins regardless of priority, and the center wins unconditionally.
    const auto make = [&](float z, int priority, EditAxis axis, bool foremost = false) {
        GizmoHandle h{{EditTool::Move, axis}, {}, priority};
        h.mesh.foremost = foremost;
        h.mesh.vertices = {
            {{-1, -1, z}, {0, 0, 1}, {}}, {{1, -1, z}, {0, 0, 1}, {}}, {{0, 1, z}, {0, 0, 1}, {}}};
        h.mesh.indices = {0, 1, 2};
        return h;
    };
    std::array overlapping{make(0, 5, EditAxis::Y), make(0, 4, EditAxis::X)};
    REQUIRE(pick(overlapping, {150, 150}));
    CHECK(pick(overlapping, {150, 150})->axis == EditAxis::X);
    overlapping[0] = make(1, 5, EditAxis::Y);
    CHECK(pick(overlapping, {150, 150})->axis == EditAxis::Y);
    overlapping[1] = make(-1, 0, EditAxis::Free, true);
    CHECK(pick(overlapping, {150, 150})->axis == EditAxis::Free);

    const auto* node = occurrences.resolve(StageNodeKey{mount.key, {{}, {mesh.id}}});
    REQUIRE(node);
    ViewportEditOverlay overlay;
    REQUIRE(overlay.begin_world_move(stage, frame, node->occurrence, {168, 132}, 1,
                                     {EditTool::Move, EditAxis::XY, EditOrientation::World, true}));
    REQUIRE(overlay.update({204, 96}, 1));
    const auto moved = overlay.samples(1).at(node->occurrence).position;
    REQUIRE(moved);
    CHECK(moved->x == Approx(1.2f));
    CHECK(moved->y == Approx(1.2f));
    CHECK(moved->z == Approx(0));
    REQUIRE(
        overlay.set_snap_config(noveltea::editor_preview::ViewportSnapConfig{true, .25f, 15, .1f}));
    REQUIRE(overlay.update({210, 90}, 1));
    CHECK(overlay.samples(1).at(node->occurrence).position->x == Approx(1.5f));
    REQUIRE(overlay.update({204, 96}, 1, {.shift = true}));
    CHECK(overlay.samples(1).at(node->occurrence).position->x == Approx(0));
    REQUIRE(overlay.update({204, 96}, 1, {.shift = true, .ctrl_or_cmd = true}));
    CHECK(overlay.samples(1).at(node->occurrence).position->x == Approx(.12f));
    REQUIRE(overlay.set_snap_config(std::nullopt));
    overlay.cancel();
    REQUIRE(
        overlay.begin_world_move(stage, frame, node->occurrence, {202, 150}, 2,
                                 {EditTool::Rotate, EditAxis::Z, EditOrientation::World, true}));
    REQUIRE(overlay.update({150, 98}, 2));
    const auto rotation = overlay.samples(2).at(node->occurrence).rotation;
    REQUIRE(rotation);
    CHECK(authored_euler(*rotation).z == Approx(90).margin(.01));
    const auto sweep = overlay.rotation_sweep(frame);
    REQUIRE(sweep);
    CHECK_FALSE(sweep->indices.empty());
    CHECK(sweep->foremost);
    const std::array clips{Rect{0, 0, 300, 300}};
    const auto visible = subtract_gizmo_viewport(clips, {100, 100, 100, 100});
    REQUIRE(visible.size() == 4);
    float area = 0;
    for (const auto& clip : visible) {
        CHECK_FALSE(clip.contains({150, 150}));
        area += clip.width * clip.height;
    }
    CHECK(area == Approx(80000));
    CHECK(subtract_gizmo_viewport(clips, {0, 0, 300, 300}).empty());
    overlay.cancel();
    REQUIRE(
        overlay.begin_world_move(stage, frame, node->occurrence, {150, 150}, 3,
                                 {EditTool::Rotate, EditAxis::X, EditOrientation::World, true}));
    REQUIRE(overlay.update({150, 175}, 3));
    REQUIRE(overlay.samples(3).at(node->occurrence).rotation);
    const auto grazing_angle = authored_euler(*overlay.samples(3).at(node->occurrence).rotation);
    CHECK(std::isfinite(grazing_angle.x));
    CHECK(std::abs(grazing_angle.x) < 90);
    overlay.cancel();
    // Changing the reference-to-logical scale changes the reference radius,
    // not the desired logical handle size.
    auto compact = world_gizmo(frame, {}, identity_matrix, {}, {EditTool::Move},
                               WorldGizmoStyle{.radius = 36});
    const auto compact_axis = pick(compact, {186, 150});
    REQUIRE(compact_axis);
    CHECK(compact_axis->axis == EditAxis::X);
    CHECK_FALSE(pick(compact, {210, 150}));
}

TEST_CASE("Orthographic Edit depth covers gizmos and drags past the authored near plane",
          "[viewport-edit]")
{
    using namespace noveltea::editor_preview;
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0, 12};
    camera.transform.rotation = euler_yxz_degrees({-30, 45, 0});
    camera.attachments.emplace_back(Camera{Orthographic3D{9, .1f, 100}});
    StageNode mesh{.id = id<StageNodeId>("mesh")};
    mesh.transform.position = {0, 0, 10};
    mesh.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box});
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, mesh},
                                          {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage_id};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto* node = occurrences.resolve(StageNodeKey{mount.key, {{}, {mesh.id}}});
    REQUIRE(node);
    const Rect viewport{0, 0, 600, 400};
    const auto authored = evaluate_world_output(stage, snapshot.outputs.front(), viewport, {});
    REQUIRE(authored);
    StageViewOverride view{authored.value().projection, authored.value().camera_world};
    REQUIRE(
        navigate_workspace(view, viewport, WorkspaceCameraAction::Zoom, {0, 0, -std::log(5.f)}));
    const auto workspace =
        evaluate_world_output(stage, snapshot.outputs.front(), viewport, {},
                              StageEvaluationSamples{}, &view, nullptr, nullptr, true);
    const auto preview = evaluate_world_output(stage, snapshot.outputs.front(), viewport, {},
                                               StageEvaluationSamples{}, &view);
    REQUIRE(workspace);
    REQUIRE(preview);
    const auto& frame = workspace.value();
    const auto pivot = mesh.transform.position;
    const Vec3 destination{10, 0, 10};
    const auto start = project_world_point(frame, pivot);
    const auto end = project_world_point(frame, destination);
    REQUIRE(start);
    REQUIRE(end);
    CHECK(project_world_point(preview.value(), pivot) == start);
    CHECK_FALSE(project_world_point(preview.value(), destination));
    const auto handles = world_gizmo(frame, pivot, identity_matrix, {}, {EditTool::Rotate});
    REQUIRE_FALSE(handles.empty());
    for (const auto& handle : handles)
        for (const auto& vertex : handle.mesh.vertices)
            CHECK(project_world_point(frame, vertex.position).has_value());
    const auto ray = camera_ray(frame.projection, frame.camera_world, viewport, *end);
    REQUIRE(ray);
    const auto displacement = Vec3{destination.x - ray->origin.x, destination.y - ray->origin.y,
                                   destination.z - ray->origin.z};
    const auto depth = displacement.x * ray->direction.x + displacement.y * ray->direction.y +
                       displacement.z * ray->direction.z;
    CHECK(depth >= ray->minimum_distance);
    CHECK(depth <= ray->maximum_distance);
    const auto hit =
        Vec3{ray->origin.x + depth * ray->direction.x, ray->origin.y + depth * ray->direction.y,
             ray->origin.z + depth * ray->direction.z};
    CHECK(hit.x == Approx(destination.x).margin(.001f));
    CHECK(hit.y == Approx(destination.y).margin(.001f));
    CHECK(hit.z == Approx(destination.z).margin(.001f));

    ViewportEditOverlay overlay;
    REQUIRE(overlay.begin_world_move(stage, frame, node->occurrence, *start, 1,
                                     {EditTool::Move, EditAxis::X, EditOrientation::World, true}));
    REQUIRE(overlay.update(*end, 1));
    const auto moved = overlay.samples(1).at(node->occurrence).position;
    REQUIRE(moved);
    CHECK(moved->x == Approx(destination.x).margin(.001f));
    CHECK(moved->y == Approx(destination.y).margin(.001f));
    CHECK(moved->z == Approx(destination.z).margin(.001f));
    CHECK(std::get<Orthographic3D>(authored.value().projection).near_clip == .1f);
    CHECK_FALSE(std::get<Orthographic3D>(preview.value().projection).workspace_depth);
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
    const auto panned = evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {},
                                               StageEvaluationSamples{}, &camera);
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
    const auto fit =
        noveltea::editor_preview::fit_canvas_workspace(std::get<Canvas2D>(camera.projection));
    CHECK(std::get<Canvas2D>(fit.projection).zoom == 1);
    CHECK(std::get<Canvas2D>(fit.projection).reference_size == Size{100, 100});
    CHECK(fit.world == identity_matrix);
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

TEST_CASE("Frame selection fits points behind the camera with a fifteen percent inset",
          "[viewport-edit]")
{
    const Rect viewport{0, 0, 200, 100};
    const std::array<Vec3, 2> points{{{20, 10, 50}, {60, 30, 60}}};
    using noveltea::editor_preview::frame_workspace;
    for (CameraProjection projection :
         {CameraProjection{Perspective3D{}}, CameraProjection{Orthographic3D{}}}) {
        StageViewOverride camera{projection, identity_matrix};
        REQUIRE(frame_workspace(camera, viewport, points));
        const auto matrices = camera_matrices(camera.projection, camera.world, viewport);
        REQUIRE(matrices);
        for (auto point : points) {
            const auto in_view = transform_point(matrices->view, point);
            CHECK(in_view.z < -.1f);
            const auto clip = transform_point(matrices->projection, in_view);
            const auto w = matrices->projection[3] * in_view.x +
                           matrices->projection[7] * in_view.y +
                           matrices->projection[11] * in_view.z + matrices->projection[15];
            REQUIRE(w > 0);
            CHECK(std::abs(clip.x / w) <= .701f);
            CHECK(std::abs(clip.y / w) <= .701f);
        }
    }
    StageViewOverride canvas{Canvas2D{.reference_size = {100, 100}}, identity_matrix};
    REQUIRE(frame_workspace(canvas, viewport, points));
    const auto view =
        canvas_view_matrix(std::get<Canvas2D>(canvas.projection), canvas.world, viewport, 0, true);
    REQUIRE(view);
    CHECK(transform_point(*view, {20, 10, 0}).x == Approx(30));
    CHECK(transform_point(*view, {60, 30, 0}).x == Approx(170));
    CHECK_FALSE(frame_workspace(canvas, viewport, {}));
}

TEST_CASE("Frame selection consumes evaluated bounds, parallax and sampled visibility",
          "[viewport-edit]")
{
    using noveltea::editor_preview::frame_canvas_selection;
    using noveltea::editor_preview::frame_world_selection;
    const Rect viewport{10, 20, 200, 100};
    Fixture fixture;
    auto snapshot = fixture.occurrences.snapshot();
    auto& stage = snapshot.stages.front();
    auto child = std::ranges::find(stage.nodes, fixture.child, &MountedStageNode::key);
    REQUIRE(child != stage.nodes.end());
    auto camera = std::ranges::find(stage.nodes, snapshot.outputs.front().camera,
                                    &MountedStageNode::occurrence);
    REQUIRE(camera != stage.nodes.end());
    auto& visual = std::get<Visual>(child->attachments.front());
    visual.bounds = {-50, -30, 100, 60};
    child->canvas.zpos = 70;
    child->canvas.zzoom = false;
    auto output = evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {});
    REQUIRE(output);
    const std::array selection{child->key.address};
    const auto fitted = frame_canvas_selection(stage, output.value(), selection);
    REQUIRE(fitted);
    auto reframed = evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {},
                                           StageEvaluationSamples{}, &*fitted);
    REQUIRE(reframed);
    REQUIRE(reframed.value().sprites.size() == 1);
    for (auto p : reframed.value().sprites.front().corners) {
        CHECK(p.x >= viewport.x + .15f * viewport.width - .001f);
        CHECK(p.x <= viewport.x + .85f * viewport.width + .001f);
        CHECK(p.y >= viewport.y + .15f * viewport.height - .001f);
        CHECK(p.y <= viewport.y + .85f * viewport.height + .001f);
    }
    const std::array group{child->key.address, camera->key.address};
    REQUIRE(frame_canvas_selection(stage, output.value(), group));
    // A Camera with no renderable bounds has the deterministic 64-unit radius.
    const std::array camera_only{camera->key.address};
    const auto camera_fit = frame_canvas_selection(stage, output.value(), camera_only);
    REQUIRE(camera_fit);
    CHECK(std::get<Canvas2D>(camera_fit->projection).zoom == Approx(70.f / 128.f));
    // Motion visibility, including inherited hiding, determines empty-selection
    // framing; an explicit selection still remains frameable.
    StageEvaluationSamples samples;
    for (const auto& node : stage.nodes)
        samples.visibility[node.occurrence] = false;
    output = evaluate_canvas_output(stage, snapshot.outputs.front(), viewport, {}, samples);
    REQUIRE(output);
    CHECK_FALSE(frame_canvas_selection(stage, output.value(), {}, samples.visibility));
    REQUIRE(frame_canvas_selection(stage, output.value(), camera_only, samples.visibility));

    SpatialDefinitions source;
    const auto stage_id = id<StageId>("frame-world");
    StageNode world_camera{.id = id<StageNodeId>("camera")};
    StageNode mesh{.id = id<StageNodeId>("mesh")};
    mesh.transform.position = {40, 20, 100};
    mesh.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box, .size = {4, 8, 6}});
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage_id};
    for (const CameraProjection projection : {CameraProjection{Perspective3D{60, .1f, 10}},
                                              CameraProjection{Orthographic3D{10, .1f, 10}}}) {
        world_camera.attachments = {Camera{projection}};
        source.stages.insert_or_assign(stage_id,
                                       Stage{stage_id,
                                             StageSpace::World3D,
                                             {world_camera, mesh},
                                             {{{{}, {world_camera.id}}, ViewportOutput{}}}});
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(source, {mount}));
        const auto& world_snapshot = occurrences.snapshot();
        const auto& world_stage = world_snapshot.stages.front();
        const auto* mounted_mesh = occurrences.resolve(StageNodeKey{mount.key, {{}, {mesh.id}}});
        REQUIRE(mounted_mesh);
        const auto world_output =
            evaluate_world_output(world_stage, world_snapshot.outputs.front(), viewport, {});
        REQUIRE(world_output);
        const std::array world_selection{mounted_mesh->key.address};
        const auto world_fit =
            frame_world_selection(world_stage, world_output.value(), world_selection);
        REQUIRE(world_fit);
        const auto framed = evaluate_world_output(world_stage, world_snapshot.outputs.front(),
                                                  viewport, {}, {}, {}, &*world_fit);
        REQUIRE(framed);
        for (int i = 0; i < 8; ++i) {
            const Vec3 point{40 + (i & 1 ? 2.f : -2.f), 20 + (i & 2 ? 4.f : -4.f),
                             100 + (i & 4 ? 3.f : -3.f)};
            const auto p = project_world_point(framed.value(), point);
            REQUIRE(p);
            CHECK(p->x >= viewport.x + .15f * viewport.width - .001f);
            CHECK(p->x <= viewport.x + .85f * viewport.width + .001f);
            CHECK(p->y >= viewport.y + .15f * viewport.height - .001f);
            CHECK(p->y <= viewport.y + .85f * viewport.height + .001f);
        }
        std::map<StageOccurrenceId, bool> invisible;
        for (const auto& node : world_stage.nodes)
            invisible[node.occurrence] = false;
        CHECK_FALSE(frame_world_selection(world_stage, world_output.value(), {}, invisible));
    }
}

TEST_CASE("Normalized bounds snap in logical units before constraints and clamping",
          "[viewport-edit]")
{
    Fixture fixture;
    auto snapshot = fixture.occurrences.snapshot();
    auto& stage = snapshot.stages.front();
    auto node = std::ranges::find_if(stage.nodes, [](const auto& n) {
        return n.authored.path == StageNodePath{id<StageNodeId>("instance")};
    });
    REQUIRE(node != stage.nodes.end());
    node->canvas_bounds = Rect{.2f, .2f, .3f, .3f};
    node->authored_transform.scale = {100, 100, 1};
    const auto output =
        evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(output);
    const auto outline = project_canvas_bounds(output.value(), *node, *node->canvas_bounds);
    REQUIRE(outline);
    const auto start = (*outline)[2];
    ViewportEditOverlay overlay;
    REQUIRE(
        overlay.set_snap_config(noveltea::editor_preview::ViewportSnapConfig{true, 8, 15, .1f}));
    REQUIRE(overlay.begin_canvas_resize(stage, output.value(), node->occurrence, start,
                                        BoundsCorner::SouthEast, 1, true));
    REQUIRE(overlay.update({start.x + 20, start.y + 20}, 1));
    REQUIRE(overlay.bounds_sample(1));
    CHECK(overlay.bounds_sample(1)->bounds.width == Approx(.38f));
    CHECK(overlay.bounds_sample(1)->bounds.height == Approx(.38f));
    REQUIRE(overlay.update({start.x + 20, start.y + 20}, 1, {.ctrl_or_cmd = true}));
    CHECK(overlay.bounds_sample(1)->bounds.width == Approx(.4f));
    REQUIRE(overlay.update({start.x + 20, start.y + 2}, 1, {.shift = true, .alt = true}));
    CHECK(overlay.bounds_sample(1)->bounds.width == Approx(.46f));
    CHECK(overlay.bounds_sample(1)->bounds.height == Approx(.46f));
    REQUIRE(overlay.update({start.x + 1000, start.y + 1000}, 1));
    CHECK(overlay.bounds_sample(1)->bounds.width == Approx(.8f));
    CHECK(overlay.bounds_sample(1)->bounds.height == Approx(.8f));
    overlay.cancel();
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

TEST_CASE("Workspace wheel zoom accumulates input and preserves velocity when retargeted",
          "[viewport-edit][workspace-zoom]")
{
    using namespace std::chrono_literals;
    using noveltea::editor_preview::WorkspaceZoomMotion;
    auto motion = WorkspaceZoomMotion::create();
    REQUIRE(motion);
    REQUIRE(motion->add(.2));
    const auto first = motion->advance(16ms);
    REQUIRE(first);
    CHECK(*first > 0);
    CHECK(*first < .2);
    const auto before = motion->value();
    const auto velocity = motion->velocity();
    // A high-resolution wheel can send many events between rendered frames.
    for (int i = 0; i < 100; ++i)
        REQUIRE(motion->add(.002));
    CHECK(motion->value() == before);
    CHECK(motion->velocity() == velocity);
    CHECK(motion->target() == Approx(.4));
    REQUIRE(motion->advance(16ms));
    REQUIRE(motion->add(-.6));
    CHECK(motion->target() == Approx(-.2));
    double total = motion->value();
    for (int i = 0; i < 120 && !motion->settled(); ++i) {
        const auto step = motion->advance(8ms);
        REQUIRE(step);
        total += *step;
    }
    REQUIRE(motion->settled());
    CHECK(total == Approx(-.2));
    CHECK(motion->velocity() == 0);
    CHECK_FALSE(motion->add(std::numeric_limits<double>::infinity()));

    // The logarithmic endpoint is independent of frame cadence.
    for (const auto cadence : {8ms, 16ms, 33ms}) {
        auto zoom = WorkspaceZoomMotion::create();
        REQUIRE(zoom);
        REQUIRE(zoom->add(std::log(2.)));
        StageViewOverride camera{Canvas2D{{100, 100}}, identity_matrix};
        const Rect viewport{0, 0, 100, 100};
        for (int i = 0; i < 200 && !zoom->settled(); ++i) {
            const auto step = zoom->advance(cadence);
            REQUIRE(step);
            REQUIRE(navigate_workspace(camera, viewport, WorkspaceCameraAction::Zoom,
                                       {0, 0, static_cast<float>(*step)}, {}, Vec2{25, 35}));
        }
        REQUIRE(zoom->settled());
        CHECK(std::get<Canvas2D>(camera.projection).zoom == Approx(2).margin(.0001));
    }
}

TEST_CASE("Camera preview native placement owns drag, snap and responsive geometry",
          "[viewport-edit][camera-preview]")
{
    using namespace noveltea::editor_preview;
    ViewportCameraPreview preview;
    preview.configure(CameraPreviewPreferences{});
    const Size authored{1920, 1080};
    for (const auto viewport : {Size{1600, 400}, Size{300, 900}, Size{960, 540}, Size{100, 50}}) {
        const auto r = preview.rect(viewport, authored);
        CHECK(r.x + r.width == Approx(1));
        CHECK(r.y + r.height == Approx(1));
        CHECK(r.width * viewport.width / (r.height * viewport.height) == Approx(1920. / 1080));
        CHECK(r.width * viewport.width ==
              Approx(std::min(viewport.width, viewport.height * 1920 / 1080) * .3));
    }
    const Size viewport{1000, 600};
    const auto r = preview.rect(viewport, authored);
    const Vec2 center{r.x + r.width / 2, r.y + r.height / 2};
    REQUIRE(preview.begin(center, viewport, authored, true));
    preview.move({.01f, .5f}, viewport, authored);
    CHECK(preview.rect(viewport, authored).x == 0);
    CHECK(preview.preferences()->edge == CameraPreviewEdge::Bottom);
    REQUIRE(preview.finish({.01f, .5f}, viewport, authored));
    CHECK(preview.preferences()->edge == CameraPreviewEdge::Left);
    CHECK(preview.rect(viewport, authored).x == 0);
    const auto saved = preview.preferences();
    const auto placed = preview.rect(viewport, authored);
    REQUIRE(preview.begin({placed.x + placed.width / 2, placed.y + placed.height / 2}, viewport,
                          authored, true));
    preview.move({.9f, .9f}, viewport, authored);
    preview.cancel();
    CHECK(preview.preferences() == saved);
    CHECK(preview.rect(viewport, authored) == placed);
}
TEST_CASE("Camera preview wheel retargets native Twink scaling without moving its edge",
          "[viewport-edit][camera-preview]")
{
    using namespace noveltea::editor_preview;
    using namespace std::chrono_literals;
    ViewportCameraPreview preview;
    const Size viewport{960, 540}, authored{1920, 1080};
    preview.configure(CameraPreviewPreferences{});
    CHECK_FALSE(preview.wheel({.1f, .1f}, viewport, authored, -100));
    REQUIRE(preview.wheel({.9f, .9f}, viewport, authored, -100));
    CHECK(preview.preferences()->size == 35);
    CHECK(preview.rect(viewport, authored).width == Approx(.3));
    preview.advance(16ms);
    const auto first = preview.rect(viewport, authored);
    CHECK(first.width > .3f);
    CHECK(first.width < .35f);
    CHECK(first.x + first.width == Approx(1));
    REQUIRE(preview.wheel({.9f, .9f}, viewport, authored, 100));
    CHECK(preview.preferences()->size == 30);
    CHECK(preview.rect(viewport, authored) == first);
    for (int i = 0; i < 120; ++i)
        preview.advance(8ms);
    CHECK(preview.rect(viewport, authored).width == Approx(.3));
    REQUIRE(preview.wheel({.9f, .9f}, viewport, authored, -10000));
    CHECK(preview.preferences()->size == 50);
    REQUIRE(preview.wheel({.9f, .9f}, viewport, authored, 10000));
    CHECK(preview.preferences()->size == 15);
    preview.settle();
    CHECK(preview.rect(viewport, authored).width == Approx(.15));
    preview.configure(std::nullopt);
    CHECK_FALSE(preview.hit({.9f, .9f}, viewport, authored));
}

TEST_CASE("Perspective workspace wheel dolly stays responsive through the orbit depth",
          "[viewport-edit][workspace-zoom]")
{
    using namespace std::chrono_literals;
    using noveltea::editor_preview::WorkspaceZoomMotion;
    const Rect viewport{0, 0, 960, 540};
    for (const auto cadence : {8ms, 16ms, 33ms}) {
        auto world = identity_matrix;
        world[14] = 10;
        StageViewOverride camera{Perspective3D{}, world};
        auto zoom = WorkspaceZoomMotion::create();
        REQUIRE(zoom);
        auto burst = [&](double direction) {
            for (int i = 0; i < 60; ++i)
                REQUIRE(zoom->add(direction * .2));
            for (int i = 0; i < 1000 && !zoom->settled(); ++i) {
                const auto step = zoom->advance(cadence);
                REQUIRE(step);
                REQUIRE(navigate_workspace(camera, viewport, WorkspaceCameraAction::Zoom,
                                           {0, 0, static_cast<float>(*step)}, Vec3{}));
            }
            REQUIRE(zoom->settled());
        };
        burst(1);
        // The target is not a hard stop or an exponentially slow region.
        CHECK(camera.world[14] < -5.f);
        const auto after = camera.world[14];
        REQUIRE(
            navigate_workspace(camera, viewport, WorkspaceCameraAction::Zoom, {0, 0, .2f}, Vec3{}));
        CHECK(after - camera.world[14] == Approx(.2).margin(.001));
        REQUIRE(navigate_workspace(camera, viewport, WorkspaceCameraAction::Zoom, {0, 0, -.2f},
                                   Vec3{}));
        burst(-1);
        CHECK(camera.world[14] == Approx(10).margin(.002));
    }
}

TEST_CASE("Perspective workspace wheel dolly uses signed view depth for an off-axis target",
          "[viewport-edit][workspace-zoom]")
{
    const Rect viewport{0, 0, 960, 540};
    auto world = identity_matrix;
    world[14] = 10;
    StageViewOverride camera{Perspective3D{}, world};
    REQUIRE(navigate_workspace(camera, viewport, WorkspaceCameraAction::Zoom, {0, 0, std::log(2.f)},
                               Vec3{100, 0, 0}));
    CHECK(camera.world[14] == Approx(5));
    CHECK(camera.world[12] == 0);
    CHECK(camera.world[13] == 0);
}

TEST_CASE("World3D workspace orbit scales isotropically across widescreen viewports",
          "[viewport-edit]")
{
    constexpr float to_rad = std::numbers::pi_v<float> / 180.0f;
    const Rect viewport{0, 0, 960, 540};
    auto world = identity_matrix;
    world[14] = 5;

    // Dragging horizontally by 1/4 of the viewport width (240px on a 960px major span)
    // rotates yaw by 30 degrees (120 * 240/960).
    StageViewOverride yaw_camera{Orthographic3D{.vertical_size = 2.25f}, world};
    REQUIRE(navigate_workspace(yaw_camera, viewport, WorkspaceCameraAction::Orbit, {.25f, 0, 0},
                               Vec3{0, 0, 0}));
    const auto yaw_eye = transform_point(yaw_camera.world, {});
    CHECK(yaw_eye.x == Approx(-5.0f * std::sin(30.0f * to_rad)).margin(1e-3f));
    CHECK(yaw_eye.y == Approx(0.0f).margin(1e-4f));
    CHECK(yaw_eye.z == Approx(5.0f * std::cos(30.0f * to_rad)).margin(1e-3f));

    // Dragging vertically by the same 240px (240/540 of height) rotates pitch by the same
    // 30 degrees rather than being amplified by the viewport aspect ratio.
    StageViewOverride pitch_camera{Orthographic3D{.vertical_size = 2.25f}, world};
    REQUIRE(navigate_workspace(pitch_camera, viewport, WorkspaceCameraAction::Orbit,
                               {0, 240.0f / 540.0f, 0}, Vec3{0, 0, 0}));
    const auto pitch_eye = transform_point(pitch_camera.world, {});
    CHECK(pitch_eye.x == Approx(0.0f).margin(1e-4f));
    CHECK(pitch_eye.y == Approx(5.0f * std::sin(30.0f * to_rad)).margin(1e-3f));
    CHECK(pitch_eye.z == Approx(5.0f * std::cos(30.0f * to_rad)).margin(1e-3f));
}

TEST_CASE("World3D default orbit center prefers rendered draws and excludes the active camera",
          "[viewport-edit]")
{
    using noveltea::editor_preview::world_selection_center;
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("humanoid-orbit");
    StageNode camera{.id = id<StageNodeId>("camera")};
    camera.transform.position = {0, 0.85f, 5};
    camera.attachments.emplace_back(Camera{Orthographic3D{.vertical_size = 2.25f}});

    StageNode light{.id = id<StageNodeId>("key")};
    light.transform.position = {20, 30, 40};

    StageNode left{.id = id<StageNodeId>("left")};
    left.transform.position = {-0.9f, 0.8f, 0};
    left.attachments.emplace_back(
        Mesh{.primitive = MeshPrimitive::Box, .size = {0.6f, 1.6f, 0.4f}});

    StageNode right{.id = id<StageNodeId>("right")};
    right.transform.position = {0.9f, 0.8f, 0};
    right.attachments.emplace_back(
        Mesh{.primitive = MeshPrimitive::Box, .size = {0.6f, 1.6f, 0.4f}});

    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, light, left, right},
                                          {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage_id};
    REQUIRE(occurrences.recompose(source, {mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto output =
        evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 960, 540}, {});
    REQUIRE(output);

    const auto camera_occ = output.value().camera;
    const auto center = world_selection_center(stage, output.value(), {}, {}, camera_occ);
    REQUIRE(center.has_value());
    CHECK(center->x == Approx(0.0f).margin(1e-4f));
    CHECK(center->y == Approx(0.8f).margin(1e-4f));
    CHECK(center->z == Approx(0.0f).margin(1e-4f));

    // Selecting only the active camera excludes it so callers fall back to the scene center.
    const std::array<StageNodeAddress, 1> camera_selection{StageNodeAddress{{}, {camera.id}}};
    CHECK_FALSE(world_selection_center(stage, output.value(), camera_selection, {}, camera_occ)
                    .has_value());
}

TEST_CASE("3D navigation switches orthographic workspace cameras to framing-matched perspective",
          "[viewport-edit]")
{
    using noveltea::editor_preview::ensure_perspective_workspace;
    const Rect viewport{0, 0, 960, 540};
    auto world = identity_matrix;
    world[13] = 0.85f;
    world[14] = 5.0f;
    StageViewOverride view{
        Orthographic3D{.vertical_size = 2.25f, .near_clip = 0.1f, .far_clip = 100.0f}, world};
    const Vec3 focus{0.0f, 0.8f, 0.0f};

    REQUIRE(ensure_perspective_workspace(view, viewport, focus));
    const auto* perspective = std::get_if<Perspective3D>(&view.projection);
    REQUIRE(perspective != nullptr);
    const float expected_distance =
        2.25f /
        (2.0f * std::tan(perspective->vertical_fov_degrees * std::numbers::pi_v<float> / 360.0f));
    CHECK(view.world[12] == Approx(0.0f).margin(1e-4f));
    CHECK(view.world[13] == Approx(0.85f).margin(1e-4f));
    CHECK(view.world[14] == Approx(expected_distance).margin(1e-3f));
}

TEST_CASE("ViewportEditOverlay edits mask, deformation, ripple and Weighted Transform slots on "
          "Canvas artwork, flattened groups and World planes",
          "[viewport-edit]")
{
    using noveltea::editor_preview::ViewportEditOverlay;
    const auto find_handle = [](const std::vector<ViewportEditOverlay::EffectHandle>& handles,
                                std::string_view parameter) {
        return std::ranges::find_if(handles,
                                    [&](const auto& h) { return h.parameter == parameter; });
    };

    // 1. Canvas artwork with mirrored scale (-2, 1) and Camera offset: Visual Mask +
    // WeightedTransform
    {
        SpatialDefinitions source;
        const auto stage_id = id<StageId>("canvas-fx");
        StageNode camera{.id = id<StageNodeId>("cam")};
        camera.transform.position = {100.f, 50.f, 0.f};
        camera.attachments.emplace_back(Camera{Canvas2D{{640.f, 360.f}}});

        StageNode hero{.id = id<StageNodeId>("hero")};
        hero.transform.position = {320.f, 180.f, 0.f};
        hero.transform.scale = {-2.f, 1.f, 1.f}; // Mirrored horizontally!
        hero.grid_mesh = GridMesh{4, 4};
        hero.attachments.emplace_back(
            Visual{.source = compiled::ImageVisual{id<AssetId>("mask-img")},
                   .bounds = {0.f, 0.f, 200.f, 100.f}});
        Compositing comp{};
        comp.mask =
            VisualMask{.source = id<AssetId>("mask-img"),
                       .coordinates = noveltea::stage_node_registry::VisualMaskCoordinates::artwork,
                       .offset = {0.f, 0.f},
                       .scale = {1.f, 1.f},
                       .rotation = 0.f};
        hero.attachments.emplace_back(comp);
        WeightedTransformDeformation wt{};
        wt.slots[0] = WeightedTransformSlot{
            .pivot = {0.5f, 0.5f}, .translation = {0.f, 0.f}, .scale = {1.f, 1.f}, .rotation = 0.f};
        wt.slots[1] = WeightedTransformSlot{.pivot = {0.25f, 0.25f},
                                            .translation = {10.f, 5.f},
                                            .scale = {1.5f, 1.5f},
                                            .rotation = 30.f};
        hero.attachments.emplace_back(Deformation{
            .behavior = wt, .influence = DeformationInfluence{.image = id<AssetId>("mask-img")}});

        source.stages.emplace(stage_id, Stage{stage_id,
                                              StageSpace::Canvas2D,
                                              {camera, hero},
                                              {{{{}, {camera.id}}, ViewportOutput{}}}});
        StageOccurrences occurrences;
        const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                                id<StageMountSlotId>("main")},
                               stage_id};
        REQUIRE(occurrences.recompose(source, {mount}));
        const auto& snapshot = occurrences.snapshot();
        const auto& stage = snapshot.stages.front();
        const auto out =
            evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 640, 360}, {});
        REQUIRE(out);
        const auto& node = stage.nodes[1];

        ViewportEditOverlay overlay;
        const auto handles = overlay.effect_handles(stage, out.value(), node, 1);
        const auto mask_off = find_handle(handles, "compositing.mask.offset");
        const auto mask_rot = find_handle(handles, "compositing.mask.rotation");
        const auto mask_scale = find_handle(handles, "compositing.mask.scale");
        const auto wt_r_trans = find_handle(handles, "deformation.weightedTransform.r.translation");
        const auto wt_g_pivot = find_handle(handles, "deformation.weightedTransform.g.pivot");
        REQUIRE(mask_off != handles.end());
        REQUIRE(mask_rot != handles.end());
        REQUIRE(mask_scale != handles.end());
        REQUIRE(wt_r_trans != handles.end());
        REQUIRE(wt_g_pivot != handles.end());
        // Unpopulated slots B and A must not emit handles.
        CHECK(find_handle(handles, "deformation.weightedTransform.b.pivot") == handles.end());
        CHECK(find_handle(handles, "deformation.weightedTransform.a.pivot") == handles.end());

        // Drag MaskOffset +40px in screen X. Because hero has scale.x = -2 and width = 200,
        // +40 screen px = -20 local px = -0.10 artwork offset.x!
        REQUIRE(overlay.begin_effect_drag(stage, out.value(), node.occurrence, mask_off->point,
                                          *mask_off, 1));
        REQUIRE(overlay.update({mask_off->point.x + 40.f, mask_off->point.y}, 1));
        const auto sample = overlay.effect_sample(1);
        REQUIRE(sample.has_value());
        const auto off_val =
            std::get<std::array<double, 2>>(sample->parameters.at("compositing.mask.offset"));
        CHECK(off_val[0] == Approx(-0.1).margin(1e-3));
        CHECK(off_val[1] == Approx(0.0).margin(1e-3));
        CHECK(overlay.readout().has_value());

        // Authored node is never mutated during speculative drag.
        CHECK(stage_visual_mask(node.attachments)->offset.x == Approx(0.f));

        // Disposable StageParameterSamples flow into evaluate_stage_parameters.
        StageEvaluationSamples eval_samples{};
        eval_samples.parameter_disposable = overlay.displayed_parameter_samples(1);
        const auto evaluated_params = evaluate_stage_parameters(node, eval_samples);
        CHECK(std::get<std::array<double, 2>>(evaluated_params.at("compositing.mask.offset"))[0] ==
              Approx(-0.1).margin(1e-3));

        // Cancel drops speculative state cleanly.
        overlay.cancel();
        CHECK_FALSE(overlay.editing_effect());
        CHECK(overlay.displayed_parameter_samples(1).empty());

        // Drag WeightedTransform slot R translation and promote; slot G stays untouched.
        REQUIRE(overlay.begin_effect_drag(stage, out.value(), node.occurrence, wt_r_trans->point,
                                          *wt_r_trans, 1));
        REQUIRE(overlay.update({wt_r_trans->point.x - 40.f, wt_r_trans->point.y + 15.f}, 1));
        const auto promoted = overlay.promote_effect("fx-1", 1);
        REQUIRE(promoted.has_value());
        const auto tr = std::get<std::array<double, 2>>(
            promoted->parameters.at("deformation.weightedTransform.r.translation"));
        CHECK(tr[0] == Approx(20.0).margin(1e-3)); // -40 screen px / -2 scale = +20 local!
        CHECK(tr[1] == Approx(15.0).margin(1e-3));
        CHECK_FALSE(overlay.displayed_parameter_samples(1).empty());

        // Rebind to generation 2, then retire "fx-1".
        REQUIRE(overlay.rebind(snapshot, 1, 2, {}));
        CHECK_FALSE(overlay.displayed_parameter_samples(2).empty());
        REQUIRE(overlay.rebind(snapshot, 2, 3, {"fx-1"}));
        CHECK(overlay.displayed_parameter_samples(3).empty());
    }

    // 2. Canvas flattened group + InteractiveRipple (parameter vs pointer mode) + binding guards
    {
        SpatialDefinitions source;
        const auto stage_id = id<StageId>("flatten-fx");
        StageNode camera{.id = id<StageNodeId>("cam")};
        camera.attachments.emplace_back(Camera{Canvas2D{{640.f, 360.f}}});

        StageNode group{.id = id<StageNodeId>("grp")};
        group.flatten = true;
        group.flatten_bounds = Rect{100.f, 50.f, 200.f, 100.f};
        group.grid_mesh = GridMesh{4, 4};
        group.attachments.emplace_back(Deformation{.behavior = InteractiveRippleDeformation{
                                                       .center_mode = RippleCenterMode::parameter,
                                                       .center = {0.5f, 0.5f},
                                                       .radius = 60.f,
                                                       .amplitude = 12.f,
                                                   }});
        StageNode child{.id = id<StageNodeId>("child")};
        child.attachments.emplace_back(
            Visual{.source = compiled::ImageVisual{id<AssetId>("mask-img")},
                   .bounds = {100.f, 50.f, 200.f, 100.f}});
        group.children.push_back(child);

        source.stages.emplace(stage_id, Stage{stage_id,
                                              StageSpace::Canvas2D,
                                              {camera, group},
                                              {{{{}, {camera.id}}, ViewportOutput{}}}});
        StageOccurrences occurrences;
        const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                                id<StageMountSlotId>("main")},
                               stage_id};
        REQUIRE(occurrences.recompose(source, {mount}));
        const auto& snapshot = occurrences.snapshot();
        const auto& stage = snapshot.stages.front();
        const auto out =
            evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 640, 360}, {});
        REQUIRE(out);
        const auto& grp_node = stage.nodes[1];

        ViewportEditOverlay overlay;
        const auto handles = overlay.effect_handles(stage, out.value(), grp_node, 1);
        const auto center = find_handle(handles, "deformation.interactiveRipple.center");
        const auto radius = find_handle(handles, "deformation.interactiveRipple.radius");
        REQUIRE(center != handles.end());
        REQUIRE(radius != handles.end());
        CHECK(center->point.x == Approx(200.f).margin(1e-3f));
        CHECK(center->point.y == Approx(100.f).margin(1e-3f));

        // Motion-driven parameter must not expose a handle or start a drag.
        StageEvaluationSamples driven{};
        driven
            .parameter_motion_replace[grp_node.occurrence]["deformation.interactiveRipple.center"] =
            std::array<double, 2>{0.2, 0.8};
        const auto filtered = overlay.effect_handles(stage, out.value(), grp_node, 1, 1.f, &driven);
        CHECK(find_handle(filtered, "deformation.interactiveRipple.center") == filtered.end());
        CHECK(find_handle(filtered, "deformation.interactiveRipple.radius") != filtered.end());
        CHECK_FALSE(overlay.begin_effect_drag(stage, out.value(), grp_node.occurrence,
                                              center->point, *center, 1, &driven));
    }

    // 3. World3D plane: Bend pivot/axis/angle + VisualMask local y_up coordinates
    {
        SpatialDefinitions source;
        const auto stage_id = id<StageId>("world-fx");
        StageNode camera{.id = id<StageNodeId>("cam")};
        camera.transform.position = {0.f, 0.f, 5.f};
        camera.attachments.emplace_back(Camera{Perspective3D{45.f, 0.1f, 100.f}});

        StageNode plane{.id = id<StageNodeId>("plane")};
        plane.grid_mesh = GridMesh{4, 4};
        Mesh plane_mesh{};
        plane_mesh.primitive = MeshPrimitive::Plane;
        plane_mesh.size = {2.f, 2.f, 1.f};
        plane_mesh.transparent = true;
        plane.attachments.emplace_back(plane_mesh);
        Compositing comp{};
        comp.mask =
            VisualMask{.source = id<AssetId>("mask-img"),
                       .coordinates = noveltea::stage_node_registry::VisualMaskCoordinates::local,
                       .offset = {0.f, 0.f},
                       .scale = {1.f, 1.f},
                       .rotation = 0.f};
        plane.attachments.emplace_back(comp);
        plane.attachments.emplace_back(Deformation{
            .behavior = BendDeformation{.axis = {0.f, 1.f}, .pivot = {0.5f, 0.5f}, .angle = 0.f}});

        source.stages.emplace(stage_id, Stage{stage_id,
                                              StageSpace::World3D,
                                              {camera, plane},
                                              {{{{}, {camera.id}}, ViewportOutput{}}}});
        StageOccurrences occurrences;
        const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                                id<StageMountSlotId>("main")},
                               stage_id};
        REQUIRE(occurrences.recompose(source, {mount}));
        const auto& snapshot = occurrences.snapshot();
        const auto& stage = snapshot.stages.front();
        const auto out =
            evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 960, 540}, {});
        REQUIRE(out);
        const auto& plane_node = stage.nodes[1];

        ViewportEditOverlay overlay;
        const auto handles = overlay.effect_handles(stage, out.value(), plane_node, 1);
        const auto mask_off = find_handle(handles, "compositing.mask.offset");
        const auto bend_pivot = find_handle(handles, "deformation.bend.pivot");
        const auto bend_axis = find_handle(handles, "deformation.bend.axis");
        const auto bend_angle = find_handle(handles, "deformation.bend.angle");
        REQUIRE(mask_off != handles.end());
        REQUIRE(bend_pivot != handles.end());
        REQUIRE(bend_axis != handles.end());
        REQUIRE(bend_angle != handles.end());

        // Dragging UP on screen (-Y in screen space) on a y_up World plane moves local
        // mask.offset.y POSITIVE!
        REQUIRE(overlay.begin_effect_drag(stage, out.value(), plane_node.occurrence,
                                          mask_off->point, *mask_off, 1));
        REQUIRE(overlay.update({mask_off->point.x + 25.f, mask_off->point.y - 25.f}, 1));
        const auto sample = overlay.effect_sample(1);
        REQUIRE(sample.has_value());
        const auto off =
            std::get<std::array<double, 2>>(sample->parameters.at("compositing.mask.offset"));
        CHECK(off[0] > 0.0);
        CHECK(off[1] > 0.0);
    }
}

TEST_CASE("Particle emitter wireframe gizmos cover every emission shape and direction",
          "[editor-viewport][particles]")
{
    using noveltea::editor_preview::particle_emitter_gizmo_params;
    using noveltea::editor_preview::particle_emitter_wireframe;

    ParticleEmitter emitter{.process_material = {.material = id<MaterialId>("move")},
                            .draw_material = {.material = id<MaterialId>("spark")}};
    emitter.process_material.parameters = {
        {"u_emissionShape", compiled::MaterialParameterType::Int,
         compiled::MaterialApplicationLiteralSource{std::int64_t{1}}},
        {"u_emissionSize", compiled::MaterialParameterType::Vec3,
         compiled::MaterialApplicationLiteralSource{std::array<double, 3>{4.0, 2.0, 6.0}}},
        {"u_direction", compiled::MaterialParameterType::Vec3,
         compiled::MaterialApplicationLiteralSource{std::array<double, 3>{0.0, 0.0, 1.0}}},
    };
    const auto parsed = particle_emitter_gizmo_params(emitter);
    CHECK(parsed.shape == 1);
    CHECK(parsed.size.x == Approx(4.0f));
    CHECK(parsed.size.y == Approx(2.0f));
    CHECK(parsed.size.z == Approx(6.0f));
    CHECK(parsed.direction.z == Approx(1.0f));

    // Shape edge counts: box (12), circle (32), sphere (96), edge (3), mask rect (6 dashed),
    // point (3), plus 5 segments for the emission direction arrow.
    const std::array<std::pair<int, std::size_t>, 6> cases{{
        {0, 3 + 5},
        {1, 12 + 5},
        {2, 32 + 5},
        {3, 96 + 5},
        {4, 3 + 5},
        {5, 6 + 5},
    }};
    for (const auto [shape, expected] : cases) {
        auto params = parsed;
        params.shape = shape;
        const auto edges = particle_emitter_wireframe(identity_matrix, params, 1.0f);
        CHECK(edges.size() == expected);
        if (shape == 5)
            CHECK(std::ranges::count_if(edges, [](const auto& e) { return e.dashed; }) == 6);
    }
}

TEST_CASE("Collider wireframes trace each shape in Stage space", "[editor][collider]")
{
    using namespace noveltea::core;
    using Kind = ColliderShapeKind;
    const auto outline = [](ColliderShape shape, ColliderSpace space, const Mat4& world) {
        const Collider collider{ColliderId::create("shape").value(), std::move(shape)};
        return noveltea::editor_preview::collider_wireframe(collider, space, world);
    };
    const auto moved = *local_matrix(Transform{.position = {10, 0, 0}, .scale = {2, 2, 2}});
    struct Case {
        ColliderShape shape;
        ColliderSpace space;
        Vec3 low, high; // Extent after scaling by two and moving X by ten.
    };
    const std::vector<Case> cases{
        {{.kind = Kind::Rectangle, .center = {1, 0, 0}, .size = {2, 4, 0}},
         ColliderSpace::Canvas,
         {10, -4, 0},
         {14, 4, 0}},
        {{.kind = Kind::Circle, .radius = 1}, ColliderSpace::Canvas, {8, -2, 0}, {12, 2, 0}},
        {{.kind = Kind::Capsule, .radius = 1, .height = 6},
         ColliderSpace::Canvas,
         {8, -6, 0},
         {12, 6, 0}},
        {{.kind = Kind::Capsule, .radius = 1, .height = 6},
         ColliderSpace::World,
         {8, -6, -2},
         {12, 6, 2}},
        {{.kind = Kind::Box, .size = {2, 4, 6}}, ColliderSpace::World, {8, -4, -6}, {12, 4, 6}},
        {{.kind = Kind::Sphere, .radius = 1}, ColliderSpace::World, {8, -2, -2}, {12, 2, 2}},
        {{.kind = Kind::Cylinder, .radius = 1, .height = 4},
         ColliderSpace::World,
         {8, -4, -2},
         {12, 4, 2}},
        {{.kind = Kind::Polygon, .points = {{0, 0}, {1, 0}, {0, 3}}},
         ColliderSpace::Canvas,
         {10, 0, 0},
         {12, 6, 0}},
        {{.kind = Kind::Polygon, .points = {{0, 0}, {1, 0}, {0, 3}}, .y_min = 1, .y_max = 2},
         ColliderSpace::World,
         {10, 2, 0},
         {12, 4, 6}},
    };
    for (const auto& item : cases) {
        INFO("kind " << static_cast<int>(item.shape.kind));
        Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
        for (const auto& edge : outline(item.shape, item.space, moved))
            for (const auto& p : {edge.a, edge.b}) {
                CHECK_FALSE(edge.dashed);
                low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            }
        for (const auto& [actual, expected] : {std::pair{low, item.low}, {high, item.high}}) {
            CHECK(actual.x == Approx(expected.x).margin(1e-4));
            CHECK(actual.y == Approx(expected.y).margin(1e-4));
            CHECK(actual.z == Approx(expected.z).margin(1e-4));
        }
    }
    const auto open = outline({.kind = Kind::Polygon, .points = {{0, 0}, {1, 0}, {0, 3}}},
                              ColliderSpace::World, identity_matrix);
    CHECK(std::ranges::count_if(open, [](const auto& edge) { return edge.dashed; }) == 3);
}
