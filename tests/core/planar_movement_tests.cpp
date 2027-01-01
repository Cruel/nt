#include "noveltea/core/planar_movement.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_collider_query.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <random>
#include <string>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;

namespace {

constexpr auto canvas = ColliderSpace::Canvas;
constexpr auto world = ColliderSpace::World;
constexpr double gap = 2 * world_seam_tolerance;

ColliderShape box(Vec3 size) { return {.kind = ColliderShapeKind::Box, .size = size}; }
ColliderShape rectangle(float width, float height)
{
    return {.kind = ColliderShapeKind::Rectangle, .size = {width, height, 0}};
}
ColliderShape round(ColliderShapeKind kind, float radius, float height = 0)
{
    return {.kind = kind, .radius = radius, .height = height};
}
ColliderShape polygon(std::vector<Vec2> points, std::optional<float> y_min = std::nullopt,
                      std::optional<float> y_max = std::nullopt)
{
    return {.kind = ColliderShapeKind::Polygon,
            .points = std::move(points),
            .y_min = y_min,
            .y_max = y_max};
}
Quaternion about(Vec3 axis, float degrees)
{
    const float half = degrees * 3.14159265f / 360, s = std::sin(half);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(half)};
}

// A flat Stage with one Collider per Node, named "0", "1", ...
struct Scene {
    std::vector<MountedStageNode> nodes;

    Scene& add(ColliderShape shape, Transform transform = {},
               ColliderRole role = ColliderRole::Solid, std::uint32_t layers = 1,
               bool enabled = true)
    {
        const auto number = nodes.size();
        const auto stage = StageId::create("stage").value();
        const auto id = StageNodeId::create("n" + std::to_string(number)).value();
        nodes.push_back(
            {.key = {continuous_stage_mount_key(stage), {{}, {id}}},
             .authored = {stage, {id}},
             .occurrence = StageOccurrenceId::from_number(number + 1),
             .parent = std::nullopt,
             .authored_transform = transform,
             .canvas = {},
             .attachments = {Collider{ColliderId::create("c" + std::to_string(number)).value(),
                                      std::move(shape), role, layers, enabled}}});
        return *this;
    }
    [[nodiscard]] StageMovementResult move(ColliderSpace space, const StageMovement& movement,
                                           ColliderFilter filter = {}) const
    {
        std::vector<const MountedStageNode*> pointers;
        for (const auto& node : nodes)
            pointers.push_back(&node);
        StageColliderQuery query(space, pointers);
        return query.move_and_slide(
            movement, std::move(filter),
            [](const MountedStageNode& node, const Mat4& parent) -> std::optional<Mat4> {
                return multiply(parent, *local_matrix(node.authored_transform));
            });
    }
    [[nodiscard]] StageMovementOutcome go(ColliderSpace space, const StageMovement& movement,
                                          ColliderFilter filter = {}) const
    {
        const auto result = move(space, movement, std::move(filter));
        REQUIRE(std::holds_alternative<StageMovementOutcome>(result));
        return std::get<StageMovementOutcome>(result);
    }
};

std::string names(const StageMovementOutcome& outcome)
{
    std::string text;
    for (const auto& contact : outcome.contacts)
        text += contact.collider->id.text() + " ";
    return text;
}

} // namespace

TEST_CASE("Movers sweep and slide against solid footprints", "[spatial][collider][movement]")
{
    const double wide = 2 * canvas_seam_tolerance;
    const auto sheared = [] {
        // U with a notch 2 wide that opens toward +Z.
        return polygon({{-3, -3}, {3, -3}, {3, 3}, {1, 3}, {1, -1}, {-1, -1}, {-1, 3}, {-3, 3}});
    };
    struct Case {
        std::string name;
        Scene scene;
        ColliderSpace space;
        StageMovement movement;
        double x, second; // Y on Canvas, Z in World.
        std::string contacts;
    };
    const std::vector<Case> cases{
        {"fast sweep into a thin wall",
         Scene{}.add(box({.01f, 2, 2})),
         world,
         {{-500, 0, 0}, {1000, 0, 0}, .5f},
         -.505 - gap,
         0,
         "c0 "},
        {"slide along a wall",
         Scene{}.add(box({2, 2, 200})),
         world,
         {{-3, 0, 0}, {10, 0, 10}, .5f},
         -1.5 - gap,
         10,
         "c0 "},
        {"one slide stops at the first contact",
         Scene{}.add(box({2, 2, 200})),
         world,
         {{-3.5002f, 0, 0}, {4, 0, 4}, .5f, 0, 0, 1},
         -1.5 - gap,
         2,
         "c0 "},
        {"right-angled corner",
         Scene{}.add(box({2, 2, 20})).add(box({20, 2, 2}), {.position = {0, 0, 5}}),
         world,
         {{-3, 0, 0}, {10, 0, 20}, .5f},
         -1.5 - gap,
         3.5 - gap,
         "c0 c1 "},
        {"passage wider than the mover",
         Scene{}
             .add(box({2, 2, 4}), {.position = {0, 0, 2.51f}})
             .add(box({2, 2, 4}), {.position = {0, 0, -2.51f}}),
         world,
         {{-5, 0, 0}, {10, 0, 0}, .5f},
         5,
         0,
         ""},
        {"wall tiles have no seams",
         Scene{}
             .add(box({2, 2, 2}))
             .add(box({2, 2, 2}), {.position = {0, 0, 2}})
             .add(box({2, 2, 2}), {.position = {0, 0, 4}}),
         world,
         {{-1.5f - float(gap), 0, 0}, {0, 0, 4}, .5f},
         -1.5 - gap,
         4,
         ""},
        {"concave notch admits the mover",
         Scene{}.add(sheared()),
         world,
         {{0, 0, 10}, {0, 0, -20}, .9f},
         0,
         -.1 + gap,
         "c0 "},
        {"concave notch too narrow",
         Scene{}.add(sheared()),
         world,
         {{0, 0, 10}, {0, 0, -20}, 1.25f},
         0,
         3 + std::sqrt((1.25 + gap) * (1.25 + gap) - 1),
         "c0 c0 "},
        {"mirrored and stretched prism",
         Scene{}.add(polygon({{0, 0}, {4, 0}, {0, 1}}), {.scale = {-1, 1, 2}}),
         world,
         {{-1, 0, -5}, {0, 0, 10}, .5f},
         -1,
         -.5 - gap,
         "c0 "},
        {"rotated Canvas square",
         Scene{}.add(rectangle(2, 2), {.rotation = about({0, 0, 1}, 45)}),
         canvas,
         {{0, 10, 0}, {0, -20, 0}, 1},
         0,
         std::sqrt(2.) + 1 + wide,
         "c0 "},
        {"Canvas capsule on its side",
         Scene{}.add(round(ColliderShapeKind::Capsule, 1, 10), {.rotation = about({0, 0, 1}, 90)}),
         canvas,
         {{3, 10, 0}, {0, -20, 0}, 1},
         3,
         2 + wide,
         "c0 "},
        {"Canvas ignores depth",
         Scene{}.add(round(ColliderShapeKind::Circle, 2), {.position = {0, 0, 9}}),
         canvas,
         {{-50, 0, 0}, {100, 0, 0}, 3},
         -5 - wide,
         0,
         "c0 "},
        {"upright cylinder",
         Scene{}.add(round(ColliderShapeKind::Cylinder, 2, 2)),
         world,
         {{-50, 0, 0}, {100, 0, 0}, 1},
         -3 - gap,
         0,
         "c0 "},
        {"a touching start is eased out to the separation",
         Scene{}.add(box({2, 2, 2})),
         world,
         {{-1.5f, 0, 0}, {-3, 0, 0}, .5f},
         -4.5 - gap,
         0,
         ""},
        {"touching counts as a valid start",
         Scene{}.add(box({2, 2, 2})),
         world,
         {{-1.5f, 0, 0}, {3, 0, 0}, .5f},
         -1.5 - gap,
         0,
         "c0 "},
    };
    for (const auto& item : cases) {
        CAPTURE(item.name);
        const auto outcome = item.scene.go(item.space, item.movement);
        const auto second = item.space == canvas ? outcome.position.y : outcome.position.z;
        CHECK(outcome.position.x == Approx(item.x).margin(5e-6));
        CHECK(second == Approx(item.second).margin(5e-6));
        CHECK(names(outcome) == item.contacts);
        CHECK(outcome.blocked == !item.contacts.empty());
        CHECK_FALSE(outcome.invalid_start);
        CHECK(outcome.travel.x == outcome.position.x - item.movement.origin.x);
        if (outcome.blocked)
            CHECK(outcome.remainder.x == item.movement.delta.x - outcome.travel.x);
        else
            CHECK(outcome.remainder == Vec3{});
    }

    // An acute corner holds the mover instead of bouncing it between both walls.
    const auto wedge = Scene{}
                           .add(polygon({{0, 0}, {20, 2}, {20, 4}, {-1, 4}, {-1, 0}}))
                           .add(polygon({{0, 0}, {20, -2}, {20, -4}, {-1, -4}, {-1, 0}}));
    auto position = Vec3{30, 0, .3f};
    for (int i = 0; i < 20; ++i) {
        const auto outcome = wedge.go(world, {position, {-30, 0, .1f}, .5f});
        REQUIRE_FALSE(outcome.invalid_start);
        position = outcome.position;
    }
    CHECK(position.x == Approx((.5 + gap) * std::sqrt(101.)).margin(1e-3));
    CHECK(position.z == Approx(0).margin(1e-3));
}

TEST_CASE("World movers meet the section at their own height", "[spatial][collider][movement]")
{
    const auto sphere = round(ColliderShapeKind::Sphere, 1);
    const auto pill = round(ColliderShapeKind::Capsule, 1, 4);
    const auto prism = polygon({{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}, 0.f, 1.f);
    struct Case {
        std::string name;
        ColliderShape shape;
        float y, low, high;
        std::optional<double> reach; // Footprint half width, or absent when it passes.
        double contact_y = 0;
    };
    const double grazed = std::sqrt(1 - .64);
    const std::vector<Case> cases{
        {"origin elevation at the equator", sphere, 0, 0, 0, 1, 0},
        {"origin elevation above the equator", sphere, .8f, 0, 0, grazed, .8},
        {"largest section inside the span", sphere, -5, 0, 10, 1, 0},
        {"head grazes the underside", sphere, -5, 0, 4.2f, grazed, -.8},
        {"span only touches the sphere", sphere, -5, 0, 4, std::nullopt},
        {"capsule body", pill, -5, 4.5f, 5.5f, 1, -.5},
        {"capsule cap", pill, 1.8f, 0, 1, grazed, 1.8},
        {"box below the feet", box({2, 2, 2}), 1, 0, 2, std::nullopt},
        {"box above the head", box({2, 2, 2}), -3, 0, 2, std::nullopt},
        {"elevation at the top of a box", box({2, 2, 2}), 1, 0, 0, std::nullopt},
        {"box reached by the offset span", box({2, 2, 2}), 5, -4.5f, -2, 1, 1},
        {"bounded prism", prism, .5f, 0, 0, 1, .5},
        {"bounded prism missed", prism, 1, 0, 2, std::nullopt},
        {"thin sheet inside the span", box({2, .00005f, 2}), -1, 0, 2, 1, 0},
        {"unbounded prism", polygon({{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}), 900, 0, 2, 1, 900},
    };
    for (const auto& item : cases) {
        CAPTURE(item.name);
        const auto outcome =
            Scene{}
                .add(item.shape)
                .go(world, {{-5, item.y, 0}, {10, 0, 0}, .5f, item.low, item.high});
        CHECK(outcome.position.y == item.y);
        CHECK(outcome.position.x == Approx(item.reach ? -*item.reach - .5 - gap : 5).margin(1e-5));
        if (!item.reach) {
            CHECK(outcome.contacts.empty());
            continue;
        }
        REQUIRE(outcome.contacts.size() == 1);
        const auto& contact = outcome.contacts[0].geometry;
        CHECK(contact.point.x == Approx(-*item.reach).margin(1e-5));
        CHECK(contact.point.y == Approx(item.contact_y).margin(3e-5));
        CHECK(contact.normal.x == Approx(-1));
        CHECK(contact.normal.y == 0);
        CHECK(contact.distance == Approx(5 - *item.reach - .5 - gap).margin(1e-5));
    }
}

TEST_CASE("Movement filters before it rejects a Collider", "[spatial][collider][movement]")
{
    const StageMovement movement{{-5, 0, 0}, {10, 0, 0}, .5f};
    const auto wall = box({2, 2, 2});
    const auto far = Vec3{0, 0, 500};

    // Triggers and containment do not stop a mover, even when asked for.
    const auto passable =
        Scene{}
            .add(wall, {}, ColliderRole::Trigger)
            .add(polygon({{-1, -1}, {1, -1}, {1, 1}}), {}, ColliderRole::Containment)
            .add(wall, {}, ColliderRole::Solid, 1, false);
    CHECK_FALSE(passable.go(world, movement, {.roles = 0xff}).blocked);

    const auto layered = Scene{}.add(wall, {}, ColliderRole::Solid, 0x80000000u);
    CHECK(layered.go(world, movement).contacts.at(0).layers == 0x80000000u);
    CHECK_FALSE(layered.go(world, movement, {.layers = 0}).blocked);
    CHECK_FALSE(layered.go(world, movement, {.layers = 1}).blocked);
    const StageColliderKey key{StageOccurrenceId::from_number(1), ColliderId::create("c0").value()};
    CHECK_FALSE(layered.go(world, movement, {.excluded = {key}}).blocked);

    // Distance is no excuse for a selected bad transform; filters are.
    const auto skewed =
        Scene{}.add(round(ColliderShapeKind::Sphere, 1), {.position = far, .scale = {1, 2, 1}});
    CHECK(std::holds_alternative<InvalidColliderTransform>(skewed.move(world, movement)));
    CHECK_FALSE(skewed.go(world, movement, {.layers = 2}).blocked);

    for (const auto& shape :
         {wall, round(ColliderShapeKind::Capsule, 1, 4), round(ColliderShapeKind::Cylinder, 1, 1),
          polygon({{-1, -1}, {1, -1}, {1, 1}}, 0.f, 1.f)}) {
        const auto tilted = Scene{}.add(shape, {.position = far, .rotation = about({1, 0, 0}, 20)});
        const auto result = tilted.move(world, movement);
        REQUIRE(std::holds_alternative<NonplanarStageCollider>(result));
        CHECK(std::get<NonplanarStageCollider>(result).collider == key);
        CHECK_FALSE(tilted.go(world, movement, {.excluded = {key}}).blocked);
        CHECK_FALSE(Scene{}
                        .add(shape, {.position = far, .rotation = about({0, 1, 0}, 20)})
                        .go(world, movement)
                        .blocked);
    }
    CHECK(Scene{}
              .add(round(ColliderShapeKind::Sphere, 1), {.rotation = about({1, 0, 0}, 20)})
              .go(world, movement)
              .blocked);

    // Stuck movers stay exactly where they are, with or without a displacement.
    for (const auto origin : {Vec3{0, 0, 0}, Vec3{-1.499f, 0, 0}})
        for (const auto delta : {Vec3{}, Vec3{-9, 0, 0}}) {
            const auto stuck = Scene{}.add(wall).go(world, {origin, delta, .5f});
            CHECK(stuck.invalid_start);
            CHECK(stuck.blocked);
            CHECK(stuck.position == origin);
            CHECK(stuck.travel == Vec3{});
            CHECK(stuck.remainder == delta);
            CHECK(stuck.contacts.empty());
        }
    // Equal distances keep Stage order.
    CHECK(names(Scene{}.add(wall).add(wall).go(world, movement)) == "c0 ");
}

TEST_CASE("Repeated movement never sinks into or crosses a solid", "[spatial][collider][movement]")
{
    std::mt19937 random(1095);
    const auto pick = [&](double low, double high) {
        return low + (high - low) * (random() / double(std::mt19937::max()));
    };
    for (int layout = 0; layout < 60; ++layout) {
        CAPTURE(layout);
        const double tolerance = layout % 2 ? canvas_seam_tolerance : world_seam_tolerance;
        const double scale = layout % 2 ? 100 : 1;
        const PlanarPoint base{layout % 3 * 300. * scale, layout % 5 * -40. * scale};
        const auto at = [&](double x, double y) {
            return PlanarPoint{base.x + x * scale, base.y + y * scale};
        };
        // A thin closed room, then random obstacles away from its center.
        std::vector<PlanarFootprint> solids;
        for (const double side : {-1., 1.}) {
            solids.push_back(
                {{at(-9, 8 * side), at(9, 8 * side), at(9, 8.001 * side), at(-9, 8.001 * side)}});
            solids.push_back(
                {{at(8 * side, -9), at(8 * side, 9), at(8.001 * side, 9), at(8.001 * side, -9)}});
        }
        for (int i = 0; i < 10; ++i) {
            const double angle = pick(0, 6.28), distance = pick(3, 7);
            const auto center = at(distance * std::cos(angle), distance * std::sin(angle));
            PlanarFootprint solid;
            const int corners = i % 3 == 0 ? 1 : i % 3 == 1 ? 2 : 5;
            for (int k = 0; k < corners; ++k) {
                const double turn = angle + k * 6.28318 / corners, out = pick(.3, 1.2) * scale;
                solid.points.push_back(
                    {center.x + out * std::cos(turn), center.y + out * std::sin(turn)});
            }
            solid.radius = corners < 3 ? pick(.1, .6) * scale : 0;
            solids.push_back(solid);
        }
        const double radius = (layout % 4 ? pick(.05, .6) : 1e-3) * scale;
        auto position = at(0, 0);
        auto heading = pick(0, 6.28);
        for (int frame = 0; frame < 600; ++frame) {
            if (frame % 40 == 0)
                heading = pick(0, 6.28);
            const double speed = (frame % 7 == 0 ? 50 : .15) * scale;
            std::size_t work = 0;
            const auto moved =
                planar_move_and_slide(solids,
                                      {position,
                                       {speed * std::cos(heading), speed * std::sin(heading)},
                                       radius,
                                       tolerance},
                                      work);
            REQUIRE(moved);
            REQUIRE_FALSE(moved->invalid_start);
            REQUIRE(moved->contacts.size() <= default_movement_slides);
            // Rounded like the position a Controller stores.
            position = {float(moved->position.x), float(moved->position.y)};
            REQUIRE(std::abs(position.x - base.x) < 8 * scale);
            REQUIRE(std::abs(position.y - base.y) < 8 * scale);
            for (const auto& solid : solids)
                REQUIRE(planar_clearance(solid, position).distance > radius - tolerance);
        }
    }

    // A passage exactly as wide as the mover still lets it through, call after call.
    const std::vector<PlanarFootprint> passage{{{{-5, 1}, {500, 1}, {500, 2}, {-5, 2}}},
                                               {{{-5, -1}, {500, -1}, {500, -2}, {-5, -2}}}};
    PlanarPoint position;
    for (int frame = 0; frame < 2000; ++frame) {
        std::size_t work = 0;
        const auto moved = planar_move_and_slide(passage, {position, {.1, .01}, 1}, work);
        REQUIRE(moved);
        REQUIRE_FALSE(moved->invalid_start);
        position = {float(moved->position.x), float(moved->position.y)};
    }
    CHECK(position.x == Approx(200).margin(.1));
}

TEST_CASE("Movement reports exhausted work instead of a partial result",
          "[spatial][collider][movement]")
{
    const std::vector<PlanarFootprint> solid{{{{1, -1}, {2, -1}, {2, 1}, {1, 1}}}};
    const PlanarMove move{{}, {5, 0}, .5};
    std::size_t work = 0;
    REQUIRE(planar_move_and_slide(solid, move, work));
    const auto needed = work;
    CHECK(needed > 0);
    work = max_planar_work - needed;
    CHECK(planar_move_and_slide(solid, move, work));
    CHECK(work == max_planar_work);
    work = max_planar_work - needed + 1;
    CHECK_FALSE(planar_move_and_slide(solid, move, work));
}
