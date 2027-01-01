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
    [[nodiscard]] StageColliderQuery query(ColliderSpace space) const
    {
        std::vector<const MountedStageNode*> pointers;
        for (const auto& node : nodes)
            pointers.push_back(&node);
        return {space, pointers};
    }
    static std::optional<Mat4> place(const MountedStageNode& node, const Mat4& parent)
    {
        return multiply(parent, *local_matrix(node.authored_transform));
    }
    [[nodiscard]] StageMovementResult move(ColliderSpace space, const StageMovement& movement,
                                           ColliderFilter filter = {}) const
    {
        return query(space).move_and_slide(movement, std::move(filter), place);
    }
    [[nodiscard]] StageRecoveryResult recover(ColliderSpace space, const StageRecovery& recovery,
                                              ColliderFilter filter = {}) const
    {
        return query(space).nearest_valid_position(recovery, std::move(filter), place);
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

    // Triggers do not stop a mover, even when asked for.
    const auto passable =
        Scene{}.add(wall, {}, ColliderRole::Trigger).add(wall, {}, ColliderRole::Solid, 1, false);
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

TEST_CASE("Containment holds movers inside the union of rooms", "[spatial][collider][movement]")
{
    const auto area = [](float left, float top, float right, float bottom,
                         std::optional<float> y_min = std::nullopt,
                         std::optional<float> y_max = std::nullopt) {
        return polygon({{left, top}, {right, top}, {right, bottom}, {left, bottom}}, y_min, y_max);
    };
    const auto rooms = [&](std::vector<ColliderShape> shapes) {
        Scene scene;
        for (auto& shape : shapes)
            scene.add(std::move(shape), {}, ColliderRole::Containment);
        return scene;
    };
    const float tol = canvas_seam_tolerance;
    const auto courtyard =
        rooms({area(-9, -9, 9, -5), area(5, -9, 9, 9), area(-9, 5, 9, 9), area(-9, -9, -5, 9)});
    const auto l_room = rooms({polygon({{0, 0}, {10, 0}, {10, 4}, {4, 4}, {4, 10}, {0, 10}})});
    auto pillar = rooms({area(-5, -5, 0, 5), area(0, -5, 5, 5)});
    pillar.add(box({1, 2, 1}));
    constexpr auto invalid = "invalid";
    struct Case {
        std::string name;
        Scene scene;
        ColliderSpace space;
        StageMovement movement;
        double x, second;
        std::string contacts;
    };
    const double wide = 2 * canvas_seam_tolerance;
    const std::vector<Case> cases{
        {"one room, seen from inside",
         rooms({area(-5, -5, 5, 5)}),
         world,
         {{0, 0, 0}, {100, 0, 0}, .5f},
         4.5 - gap,
         0,
         "c0 "},
        {"either winding",
         rooms({polygon({{-5, 5}, {5, 5}, {5, -5}, {-5, -5}})}),
         world,
         {{0, 0, 0}, {100, 0, 0}, .5f},
         4.5 - gap,
         0,
         "c0 "},
        {"full shared edge",
         rooms({area(-5, -5, 0, 5), area(0, -5, 5, 5)}),
         world,
         {{-3, 0, 0}, {100, 0, 0}, 1},
         4 - gap,
         0,
         "c1 "},
        {"along a wall that changes rooms",
         rooms({area(-5, -5, 0, 5), area(0, -5, 5, 5)}),
         world,
         {{-3, 0, 4.f - float(gap)}, {6, 0, 0}, 1},
         3,
         4 - gap,
         ""},
        {"partly shared edge as a doorway",
         rooms({area(-5, -5, 0, 5), area(0, -1, 5, 1)}),
         world,
         {{-3, 0, 0}, {100, 0, 0}, .9f},
         4.1 - gap,
         0,
         "c1 "},
        {"jamb beside a doorway",
         rooms({area(-5, -5, 0, 5), area(0, -1, 5, 1)}),
         world,
         {{-3, 0, 3}, {100, 0, 0}, .9f},
         -.9 - gap,
         3,
         "c0 "},
        {"doorway shared by two rooms behind it",
         rooms({area(-5, -5, 0, 5), area(0, -5, 5, 0), area(0, 0, 5, 5)}),
         world,
         {{-3, 0, 0}, {100, 0, 0}, 1},
         4 - gap,
         0,
         "c1 "},
        {"overlap",
         rooms({area(-5, -5, 2, 5), area(-2, -5, 5, 5)}),
         world,
         {{-3, 0, 0}, {100, 0, 0}, 1},
         4 - gap,
         0,
         "c1 "},
        {"one room inside another",
         rooms({area(-5, -5, 5, 5), area(-1, -1, 1, 1)}),
         world,
         {{0, 0, 0}, {100, 0, 0}, 1},
         4 - gap,
         0,
         "c0 "},
        {"slit as wide as the tolerance",
         rooms({area(-5, -5, 0, 5), area(tol, -5, 5, 5)}),
         canvas,
         {{-3, 0, 0}, {100, 0, 0}, 1},
         4 - wide,
         0,
         "c1 "},
        {"slits meeting at a staggered junction",
         rooms({area(-5, -5, 0, 0), area(tol, -5, 5, -tol / 4), area(-5, tol, 0, 5),
                area(tol, tol / 2, 5, 5)}),
         canvas,
         {{-3, -3, 0}, {6, 6, 0}, 1},
         3,
         3,
         ""},
        {"deliberate gap",
         rooms({area(-5, -5, 0, 5), area(3 * tol, -5, 5, 5)}),
         canvas,
         {{-3, 0, 0}, {100, 0, 0}, 1},
         -1 - wide,
         0,
         "c0 "},
        {"corner contact does not admit a circle",
         rooms({area(-5, -5, 0, 0), area(0, 0, 5, 5)}),
         world,
         {{-2, 0, -2}, {4, 0, 4}, .01f},
         -.01 - gap,
         -.01 - gap,
         "c0 c0 "},
        {"disconnected rooms",
         rooms({area(-5, -5, 0, 5), area(2, -5, 7, 5)}),
         world,
         {{-3, 0, 0}, {8, 0, 0}, .5f},
         -.5 - gap,
         0,
         "c0 "},
        {"around an emergent courtyard", courtyard, world, {{-7, 0, -7}, {14, 0, 0}, 1}, 7, -7, ""},
        {"into an emergent courtyard",
         courtyard,
         world,
         {{0, 0, -7}, {0, 0, 7}, 1},
         0,
         -6 - gap,
         "c0 "},
        {"concave room", l_room, world, {{2, 0, 8}, {8, 0, 0}, 1}, 3 - gap, 8, "c0 "},
        {"solid inside the union", pillar, world, {{-3, 0, 0}, {6, 0, 0}, 1}, -1.5 - gap, 0, "c2 "},
        {"outside", rooms({area(-5, -5, 5, 5)}), world, {{8, 0, 0}, {-8, 0, 0}, 1}, 8, 0, invalid},
        {"in the courtyard", courtyard, world, {{0, 0, 0}, {9, 0, 0}, 1}, 0, 0, invalid},
        {"too close to the edge",
         rooms({area(-5, -5, 5, 5)}),
         world,
         {{4.5f, 0, 0}, {-8, 0, 0}, 1},
         4.5,
         0,
         invalid},
        {"just behind a wall",
         rooms({area(-5, -5, 5, 5)}),
         world,
         {{5.00005f, 0, 0}, {-8, 0, 0}, .00001f},
         5.00005f,
         0,
         invalid},
        {"center in a closed slit",
         rooms({area(-5, -5, 0, 5), area(tol, -5, 5, 5)}),
         canvas,
         {{tol / 2, 0, 0}, {1, 0, 0}, 1},
         1 + tol / 2,
         0,
         ""},
    };
    for (const auto& item : cases) {
        CAPTURE(item.name);
        const auto outcome = item.scene.go(item.space, item.movement);
        const auto second = item.space == canvas ? outcome.position.y : outcome.position.z;
        CHECK(outcome.position.x == Approx(item.x).margin(5e-6));
        CHECK(second == Approx(item.second).margin(5e-6));
        CHECK(outcome.invalid_start == (item.contacts == invalid));
        CHECK(outcome.blocked == !item.contacts.empty());
        if (outcome.invalid_start) {
            CHECK(outcome.contacts.empty());
            CHECK(outcome.position == item.movement.origin);
        } else {
            CHECK(names(outcome) == item.contacts);
            // The result is a valid start that stays where it is.
            const auto again =
                item.scene.go(item.space, {outcome.position, {}, item.movement.radius});
            CHECK_FALSE(again.invalid_start);
            CHECK(again.position == outcome.position);
        }
    }

    const auto wall = rooms({area(-5, -5, 5, 5)}).go(world, {{0, 0, 0}, {100, 0, 0}, .5f});
    CHECK(wall.contacts.at(0).collider->role == ColliderRole::Containment);
    CHECK(wall.contacts[0].geometry.normal == Vec3{-1, 0, 0});
    CHECK(wall.contacts[0].geometry.point.x == 5);

    // Rotated, mirrored and sheared rooms meet along the same line on Canvas.
    Scene turned;
    const Transform left{.rotation = about({0, 0, 1}, 30)};
    const Transform right{.rotation = about({0, 0, 1}, 30), .scale = {-1, 1, 1}};
    turned.add(polygon({{-50, -50}, {0, -50}, {0, 50}, {-80, 50}}), left,
               ColliderRole::Containment);
    turned.add(polygon({{-50, -50}, {0, -50}, {0, 50}, {-20, 50}}), right,
               ColliderRole::Containment);
    const float cosine = std::cos(3.14159265f / 6);
    const auto through = turned.go(canvas, {{-30 * cosine, -15, 0}, {50 * cosine, 25, 0}, 10});
    CHECK_FALSE(through.blocked);
    CHECK(turned.go(canvas, {{0, 0, 0}, {500, 0, 0}, 10}).contacts.at(0).collider->id.text() ==
          "c1");
}

TEST_CASE("Containment is selected by filters, height and transform",
          "[spatial][collider][movement]")
{
    const auto square = [](std::optional<float> y_min = std::nullopt,
                           std::optional<float> y_max = std::nullopt) {
        return polygon({{-2, -2}, {2, -2}, {2, 2}, {-2, 2}}, y_min, y_max);
    };
    constexpr auto role = ColliderRole::Containment;
    // Two floors; the upper one is shifted so that only its own outline may count.
    const auto floors =
        Scene{}.add(square(0, 3), {}, role).add(square(3, 6), {.position = {3, 0, 0}}, role);
    const auto at = [&](float x, float y, float low, float high) {
        return floors.go(world, {{x, y, 0}, {10, 0, 0}, .5f, low, high});
    };
    CHECK(at(0, 0, 0, 1.8f).position.x == Approx(1.5 - gap));
    CHECK(at(2.5f, 3, 0, 1.8f).position.x == Approx(4.5 - gap));
    CHECK(at(2.5f, 3, 0, 1.8f).contacts.at(0).geometry.point.y == 3);
    CHECK(at(0, 3, 0, 1.8f).invalid_start);    // Above the lower floor only.
    CHECK(at(1.5f, 2, 0, 1.8f).invalid_start); // Each floor holds just a part of the mover.
    CHECK(at(0, 7, 0, 1).invalid_start);       // No selected floor admits this height.
    CHECK(at(0, 7, 0, 1).blocked);
    CHECK(at(0, 7, 0, 1).remainder == Vec3{10, 0, 0});
    CHECK(Scene{}
              .add(square(-1, 1), {.scale = {1, -1, 1}}, role)
              .go(world, {{0, .5f, 0}, {10, 0, 0}, .5f})
              .position.x == Approx(1.5 - gap));

    const StageColliderKey lower{StageOccurrenceId::from_number(1),
                                 ColliderId::create("c0").value()};
    const StageMovement movement{{0, 0, 0}, {10, 0, 0}, .5f};
    const auto masked =
        Scene{}.add(square(), {}, role, 2).add(box({1, 1, 1}), {.position = {6, 0, 0}});
    CHECK(names(masked.go(world, movement)) == "c0 ");
    CHECK(names(masked.go(world, movement, {.layers = 1})) == "c1 ");
    CHECK(names(masked.go(world, movement, {.excluded = {lower}})) == "c1 ");
    CHECK_FALSE(Scene{}.add(square(), {}, role, 1, false).go(world, movement).blocked);
    CHECK_FALSE(Scene{}.add(square(), {}, ColliderRole::Trigger).go(world, movement).blocked);

    // A bad boundary is an error even where its height would not admit the mover.
    const auto fails = [&](Transform transform) {
        const auto scene = Scene{}.add(square(50, 51), transform, role);
        CHECK_FALSE(scene.go(world, movement, {.excluded = {lower}}).blocked);
        return scene.move(world, movement);
    };
    CHECK(
        std::holds_alternative<NonplanarStageCollider>(fails({.rotation = about({1, 0, 0}, 20)})));
    CHECK(std::holds_alternative<InvalidColliderTransform>(fails({.scale = {1, 0, 1}})));
}

TEST_CASE("Repeated moves stay inside random unions", "[spatial][collider][movement]")
{
    std::mt19937 random(7);
    const auto pick = [&](double low, double high) {
        return std::uniform_real_distribution<double>(low, high)(random);
    };
    std::size_t contacts = 0, frames = 0;
    for (int layout = 0; layout < 60; ++layout) {
        CAPTURE(layout);
        const double tolerance = layout % 2 ? canvas_seam_tolerance : world_seam_tolerance;
        const double scale = layout % 2 ? 100 : 1;
        // Grid rooms whose shared edges miss each other by less than the tolerance, turned as a
        // whole, and concave rooms thrown over them.
        const double turn = layout % 3 ? pick(0, 6.28) : 0;
        const auto at = [&](double x, double y) {
            return PlanarPoint{(x * std::cos(turn) - y * std::sin(turn)) * scale,
                               (x * std::sin(turn) + y * std::cos(turn)) * scale};
        };
        std::vector<PlanarFootprint> rooms;
        const double jitter = layout % 4 < 2 ? 0 : .45 * tolerance / scale;
        for (int x = -2; x <= 2; ++x)
            for (int y = -2; y <= 2; ++y) {
                if ((x || y) && pick(0, 1) < .35)
                    continue;
                const double l = 2 * x - 1 + pick(-jitter, jitter),
                             r = 2 * x + 1 + pick(-jitter, jitter),
                             t = 2 * y - 1 + pick(-jitter, jitter),
                             b = 2 * y + 1 + pick(-jitter, jitter);
                rooms.push_back(
                    {.points = {at(l, t), at(r, t), at(r, b), at(l, b)}, .containment = true});
            }
        for (int i = 0; i < layout % 5; ++i) {
            const double x = pick(-4, 4), y = pick(-4, 4);
            PlanarFootprint star{.points = {}, .containment = true};
            for (int k = 0; k < 9; ++k) {
                const double angle = (i % 2 ? -1 : 1) * k * 6.28318 / 9, out = pick(.3, 2.5);
                star.points.push_back(at(x + out * std::cos(angle), y + out * std::sin(angle)));
            }
            rooms.push_back(star);
        }
        // Distance to the nearest room, negative inside one.
        const auto outside = [&](PlanarPoint point) {
            double nearest = 1e9;
            for (const auto& room : rooms)
                nearest = std::min(nearest, planar_clearance(room, point).distance);
            return nearest;
        };
        const auto around = [](PlanarPoint center, double distance, int step) {
            const double angle = step * 6.28318 / 24;
            return PlanarPoint{center.x + distance * std::cos(angle),
                               center.y + distance * std::sin(angle)};
        };
        const double radius = (layout % 6 ? pick(.05, .9) : 1e-3) * scale;
        PlanarPoint position;
        double heading = 0;
        for (int frame = 0; frame < 200; ++frame, ++frames) {
            CAPTURE(frame, position.x, position.y, radius);
            if (frame % 25 == 0)
                heading = pick(0, 6.28);
            const double speed = (frame % 7 == 0 ? 20 : .15) * scale;
            std::size_t work = 0;
            const auto moved =
                planar_move_and_slide(rooms,
                                      {position,
                                       {speed * std::cos(heading), speed * std::sin(heading)},
                                       radius,
                                       tolerance},
                                      work);
            REQUIRE(moved);
            REQUIRE_FALSE(moved->invalid_start);
            position = {float(moved->position.x), float(moved->position.y)};
            double escaped = -1e9;
            for (int step = 0; step < 24; ++step)
                escaped = std::max(escaped, outside(around(position, radius, step)));
            REQUIRE(escaped < tolerance);
            // Every contact is at the edge of space that no room covers.
            for (const auto& contact : moved->contacts) {
                ++contacts;
                bool open = false;
                for (int step = 0; step < 24 * 12 && !open; ++step)
                    open = outside(around(contact.point, (1 + step / 24) * .5 * tolerance, step)) >
                           .45 * tolerance;
                REQUIRE(open);
            }
        }
    }
    CHECK(contacts > frames / 10);
}

TEST_CASE("Slits that meet leave no outline in the open", "[spatial][collider][movement]")
{
    // Four rooms with slits between them, and a wall of a fifth that ends in the junction. Lengths
    // are in tolerances.
    const auto room = [](std::vector<PlanarPoint> points) {
        return PlanarFootprint{.points = std::move(points), .containment = true};
    };
    const double far = 20000;
    const std::vector<PlanarFootprint> junction{
        room({{-far, -far}, {2.26, -far}, {2.26, -.38}, {-far, -.38}}),
        room({{-far, .28}, {1.64, .28}, {1.64, far}, {-far, far}}),
        room({{2.26, -far}, {far, -far}, {far, -.14}, {2.26, -.14}}),
        room({{2.13, -.25}, {far, -.25}, {far, far}, {2.13, far}}),
        room({{4067.58, 10077.78}, {-1737.43, -4304.63}, {-far, far / 2}}),
    };
    std::size_t work = 0;
    const auto boundary = planar_union_boundary(junction, 1, {-100, -100}, {100, 100}, work);
    REQUIRE(boundary);
    CHECK(boundary->empty());
}

TEST_CASE("Movement reports exhausted work instead of a partial result",
          "[spatial][collider][movement]")
{
    const std::vector<PlanarPoint> square{{1, -1}, {2, -1}, {2, 1}, {1, 1}};
    const std::vector<PlanarPoint> room{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    for (const auto& geometry : std::vector<std::vector<PlanarFootprint>>{
             {{.points = square}},
             {{.points = room, .containment = true}, {.points = square, .containment = true}}}) {
        const PlanarMove move{{}, {5, 0}, .5};
        std::size_t work = 0;
        REQUIRE(planar_move_and_slide(geometry, move, work));
        const auto needed = work;
        CHECK(needed > 0);
        work = max_planar_work - needed;
        CHECK(planar_move_and_slide(geometry, move, work));
        CHECK(work == max_planar_work);
        for (std::size_t missing = 1; missing <= needed; ++missing) {
            work = max_planar_work - needed + missing;
            CHECK_FALSE(planar_move_and_slide(geometry, move, work));
        }
    }

    // Overlapping polygons at the vertex limit end in an error, not in a long search.
    std::vector<PlanarFootprint> crowd;
    for (int i = 0; i < 100; ++i) {
        PlanarFootprint ring{.points = {}, .containment = true};
        for (int k = 0; k < 128; ++k)
            ring.points.push_back(
                {i * .01 + 5 * std::cos(k * 6.28318 / 128), 5 * std::sin(k * 6.28318 / 128)});
        crowd.push_back(ring);
    }
    std::size_t work = 0;
    CHECK_FALSE(planar_move_and_slide(crowd, {{}, {20, 0}, .5}, work));
    CHECK(work <= max_planar_work);
}

TEST_CASE("Recovery returns the nearest valid start", "[spatial][collider][movement][recovery]")
{
    const double wide = 2 * canvas_seam_tolerance;
    const auto inside = ColliderRole::Containment;
    const auto room = [](float half, std::optional<float> low = std::nullopt,
                         std::optional<float> high = std::nullopt) {
        return polygon({{-half, -half}, {half, -half}, {half, half}, {-half, half}}, low, high);
    };
    struct Case {
        std::string name;
        Scene scene;
        ColliderSpace space;
        StageRecovery recovery;
        std::optional<PlanarPoint> expected; // Y on Canvas, Z in World.
    };
    const double corner = (1.5 + gap) / std::sqrt(2);
    // Two unit circles whose centers are 2 apart leave a 1.5 circle two crossings on their axis.
    const double crossing = std::sqrt((1.5 + gap) * (1.5 + gap) - 1);
    const std::vector<Case> cases{
        {"no Colliders", {}, world, {{1, 2, 3}, .5f, 1}, {{1, 3}}},
        {"a start within the tolerance stays",
         Scene{}.add(box({2, 2, 2})),
         world,
         {{1.49995f, 0, 0}, .5f, 1},
         {{1.49995f, 0}}},
        {"four ways out tie",
         Scene{}.add(box({4, 2, 4})),
         world,
         {{}, .5f, 1000},
         {{-2.5 - gap, 0}}},
        {"two ways out tie",
         Scene{}.add(box({8, 2, 4})),
         world,
         {{1, 0, 0}, .5f, 1000},
         {{1, -2.5 - gap}}},
        {"nearest side",
         Scene{}.add(box({4, 2, 4})),
         world,
         {{.5f, 0, 0}, .5f, 3},
         {{2.5 + gap, 0}}},
        {"Canvas", Scene{}.add(rectangle(40, 40)), canvas, {{0, 1, 0}, 5, 65536}, {{0, 25 + wide}}},
        {"out of range", Scene{}.add(box({4, 2, 4})), world, {{}, .5f, 2.5}, std::nullopt},
        {"just in range",
         Scene{}.add(box({4, 2, 4})),
         world,
         {{}, .5f, 2.5 + 1.01 * gap},
         {{-2.5 - gap, 0}}},
        {"center of a circle",
         Scene{}.add(round(ColliderShapeKind::Sphere, 1)),
         world,
         {{}, .5f, 9},
         {{-1.5 - gap, 0}}},
        {"curved boundary",
         Scene{}.add(round(ColliderShapeKind::Sphere, 1)),
         world,
         {{.25f, 0, -.25f}, .5f, 9},
         {{corner, -corner}}},
        {"crossing of two curves",
         Scene{}
             .add(round(ColliderShapeKind::Sphere, 1), {.position = {-1, 0, 0}})
             .add(round(ColliderShapeKind::Sphere, 1), {.position = {1, 0, 0}}),
         world,
         {{0, 0, .5f}, .5f, 9},
         {{0, crossing}}},
        // A notch 1.5 wide holds the mover. At 0.9 it does not, and the top is nearest.
        {"into a concavity",
         Scene{}.add(polygon(
             {{-3, -3}, {3, -3}, {3, 3}, {.75f, 3}, {.75f, 0}, {-.75f, 0}, {-.75f, 3}, {-3, 3}})),
         world,
         {{0, 0, .25f}, .5f, 9},
         {{0, .5 + gap}}},
        {"out of a narrow concavity",
         Scene{}.add(polygon(
             {{-3, -3}, {3, -3}, {3, 3}, {.45f, 3}, {.45f, 0}, {-.45f, 0}, {-.45f, 3}, {-3, 3}})),
         world,
         {{0, 0, 2}, .5f, 9},
         {{0, 3 + std::sqrt((.5 + gap) * (.5 + gap) - double{.45f} * .45f)}}},
        {"into a room",
         Scene{}.add(room(3), {}, inside),
         world,
         {{5, 0, 4}, .5f, 9},
         {{2.5 - gap, 2.5 - gap}}},
        {"out of a courtyard",
         Scene{}
             .add(polygon({{-4, -4}, {4, -4}, {4, -1}, {-4, -1}}), {}, inside)
             .add(polygon({{-4, 1}, {4, 1}, {4, 4}, {-4, 4}}), {}, inside)
             .add(polygon({{-4, -1}, {-1, -1}, {-1, 1}, {-4, 1}}), {}, inside)
             .add(polygon({{1, -1}, {4, -1}, {4, 1}, {1, 1}}), {}, inside),
         world,
         {{.25f, 0, 0}, .5f, 9},
         {{1.5 + gap, 0}}},
        {"past a wall of the room",
         Scene{}.add(room(3), {}, inside).add(box({2, 2, 9}), {.position = {2, 0, 0}}),
         world,
         {{2.9f, 0, 0}, .5f, 9},
         {{.5 - gap, 0}}},
        {"room too small",
         Scene{}.add(room(.5f), {}, inside),
         world,
         {{.1f, 0, 0}, .5f, 1000},
         std::nullopt},
        {"solid fills the room",
         Scene{}.add(room(3), {}, inside).add(box({6, 2, 6})),
         world,
         {{}, .5f, 1000},
         std::nullopt},
        {"above the solid", Scene{}.add(box({4, 2, 4})), world, {{0, 3, 0}, .5f, 9}, {{0, 0}}},
        {"reaching down to the solid",
         Scene{}.add(box({4, 2, 4})),
         world,
         {{0, 3, 1}, .5f, 9, -2.5f, 0},
         {{0, 2.5 + gap}}},
        {"no room at this height",
         Scene{}.add(room(3, 0.f, 2.f), {}, inside),
         world,
         {{0, 1, 0}, .5f, 1000, 0, 1.5f},
         std::nullopt},
    };
    for (const auto& item : cases) {
        INFO(item.name);
        const auto result = item.scene.recover(item.space, item.recovery);
        REQUIRE(std::holds_alternative<StageRecoveryOutcome>(result));
        const auto position = std::get<StageRecoveryOutcome>(result).position;
        REQUIRE(position.has_value() == item.expected.has_value());
        if (!position)
            continue;
        CHECK(position->x == Approx(item.expected->x).margin(1e-5));
        CHECK((item.space == canvas ? position->y : position->z) ==
              Approx(item.expected->y).margin(1e-5));
        CHECK((item.space == canvas ? position->z : position->y - item.recovery.origin.y) == 0);
        CHECK_FALSE(item.scene
                        .go(item.space, {*position,
                                         {1, 0, 0},
                                         item.recovery.radius,
                                         item.recovery.y_min,
                                         item.recovery.y_max})
                        .invalid_start);
    }

    const auto tilted = Scene{}.add(box({1, 1, 1}), {.rotation = about({1, 0, 0}, 30)});
    CHECK(std::holds_alternative<NonplanarStageCollider>(tilted.recover(world, {{}, .5f, 1})));
    CHECK(std::holds_alternative<StageRecoveryOutcome>(
        tilted.recover(world, {{}, .5f, 1}, {.layers = 2})));
}

TEST_CASE("No sampled position is nearer than the recovered one",
          "[spatial][collider][movement][recovery]")
{
    int moved = 0, none = 0;
    for (unsigned seed = 0; seed < 300; ++seed) {
        INFO("seed " << seed);
        std::mt19937 random(seed);
        // Standard distributions differ between libraries.
        const auto pick = [&](double low, double high) {
            return low + (high - low) * (random() / 4294967296.0);
        };
        const auto ring = [&](double size) {
            const PlanarPoint center{pick(-4, 4), pick(-4, 4)};
            std::vector<PlanarPoint> points;
            const auto count = 3 + random() % 6;
            const bool reversed = random() % 2 != 0;
            for (unsigned i = 0; i < count; ++i) {
                const double angle = (reversed ? count - i : i) * 6.283185307 / count;
                const double reach = size * pick(.4, 1);
                points.push_back(
                    {center.x + reach * std::cos(angle), center.y + reach * std::sin(angle)});
            }
            return points;
        };
        std::vector<PlanarFootprint> geometry;
        for (unsigned i = 0; i < seed % 4; ++i)
            geometry.push_back({.points = ring(4), .containment = true});
        for (unsigned i = 0; i < 1 + random() % 6; ++i)
            geometry.push_back({.points = random() % 2 != 0
                                              ? ring(3)
                                              : std::vector{PlanarPoint{pick(-4, 4), pick(-4, 4)},
                                                            PlanarPoint{pick(-4, 4), pick(-4, 4)}},
                                .radius = pick(0, 1)});
        for (auto& footprint : geometry)
            if (footprint.containment)
                footprint.radius = 0;
        const PlanarRecovery recovery{
            {static_cast<float>(pick(-4, 4)), static_cast<float>(pick(-4, 4))},
            pick(.05, .8),
            pick(.5, 8)};
        std::size_t work = 0;
        const auto result = planar_nearest_valid_position(geometry, recovery, work);
        REQUIRE(result);
        double distance = recovery.max_distance;
        if (const auto at = result->position) {
            distance = std::hypot(at->x - recovery.origin.x, at->y - recovery.origin.y);
            REQUIRE(distance <= recovery.max_distance + 1e-6);
            auto again = recovery;
            again.origin = *at;
            const auto same = planar_nearest_valid_position(geometry, again, work);
            REQUIRE((same && same->position));
            REQUIRE((same->position->x == at->x && same->position->y == at->y));
            moved += distance > 0;
        } else {
            ++none;
        }
        for (int i = 0; i < 300; ++i) {
            const double angle = pick(0, 6.283185307);
            const double reach = (distance - 1e-5) * std::sqrt(pick(0, 1));
            if (reach <= 0)
                break;
            // Wide enough that only starts with the full separation pass.
            const PlanarMove sample{{recovery.origin.x + reach * std::cos(angle),
                                     recovery.origin.y + reach * std::sin(angle)},
                                    {},
                                    recovery.radius + 2 * gap};
            std::size_t spent = 0;
            const auto start = planar_move_and_slide(geometry, sample, spent);
            REQUIRE(start);
            REQUIRE(start->invalid_start);
        }
    }
    CHECK(moved > 100);
    CHECK(none > 10);
}

TEST_CASE("Recovery reports exhausted work instead of a partial result",
          "[spatial][collider][movement][recovery]")
{
    const std::vector<PlanarFootprint> geometry{
        {.points = {{-3, -3}, {3, -3}, {3, 3}, {-3, 3}}, .containment = true},
        {.points = {{-1, -1}, {2, -1}, {2, 1}, {-1, 1}}},
        {.points = {{-2, 1}}, .radius = 1}};
    const PlanarRecovery recovery{{}, .5, 100};
    std::size_t needed = 0;
    REQUIRE(planar_nearest_valid_position(geometry, recovery, needed)->position);
    auto work = max_planar_work - needed;
    CHECK(planar_nearest_valid_position(geometry, recovery, work)->position);
    for (std::size_t missing = 1; missing <= needed; ++missing) {
        work = max_planar_work - needed + missing;
        REQUIRE_FALSE(planar_nearest_valid_position(geometry, recovery, work));
    }

    const auto ring = [](double x, double y) {
        PlanarFootprint shape;
        for (int i = 0; i < 128; ++i)
            shape.points.push_back(
                {x + 2 * std::cos(i * 6.28318 / 128), y + 2 * std::sin(i * 6.28318 / 128)});
        return shape;
    };
    // Calibration: a few obstacles at the vertex limit fit, a dense pile of them does not.
    std::vector<PlanarFootprint> pile{ring(0, 0), ring(1, 0), ring(0, 1)};
    work = 0;
    const auto found = planar_nearest_valid_position(pile, {{}, .3, 1000}, work);
    CHECK((found && found->position));
    for (int i = 0; i < 64; ++i)
        pile.push_back(ring(i % 8 - 3.5, i / 8 - 3.5));
    work = 0;
    CHECK_FALSE(planar_nearest_valid_position(pile, {{}, .3, 1000}, work));
    CHECK(work <= max_planar_work);
}
