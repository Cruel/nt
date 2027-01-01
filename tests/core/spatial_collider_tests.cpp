#include "noveltea/core/spatial_collider.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_collider_query.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <string>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;

namespace {

constexpr double unlimited = std::numeric_limits<double>::infinity();
constexpr auto canvas = ColliderSpace::Canvas;
constexpr auto world = ColliderSpace::World;

Collider make(ColliderShape shape, ColliderRole role = ColliderRole::Solid)
{
    return {ColliderId::create("shape").value(), std::move(shape), role};
}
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
const std::vector<Vec2> square{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
// A U that opens toward +V. Its notch spans U -1..1 above V -1.
const std::vector<Vec2> notch{{-3, -3}, {3, -3},  {3, 3},  {1, 3},
                              {1, -1},  {-1, -1}, {-1, 3}, {-3, 3}};

Mat4 placed(Transform transform, const Mat4& parent = identity_matrix)
{
    return multiply(parent, *local_matrix(transform));
}

struct RayCase {
    std::string name;
    Collider collider;
    ColliderSpace space;
    Mat4 matrix;
    Vec3 origin, direction;
    std::optional<double> distance; // Absent for a miss.
    Vec3 normal{};
};

} // namespace

TEST_CASE("Collider rays hit analytic shapes under composed transforms", "[spatial][collider]")
{
    const float h = std::sqrt(.5f);
    const auto mirrored = placed({.position = {10, 0, 0}, .scale = {-2, 1, 1}});
    // Parent scale after a child turn shears the XZ plane and keeps Y perpendicular.
    const auto sheared =
        placed({.rotation = euler_yxz_degrees({0, 45, 0})}, placed({.scale = {2, 1, 1}}));
    const auto trigger = ColliderRole::Trigger, containment = ColliderRole::Containment;
    const std::vector<RayCase> cases{
        {"box face",
         make(box({2, 2, 2})),
         world,
         identity_matrix,
         {5, 0, 0},
         {-3, 0, 0},
         4,
         {1, 0, 0}},
        {"box unequal scale",
         make(box({2, 2, 2})),
         world,
         placed({.scale = {3, 1, 1}}),
         {5, 0, 0},
         {-1, 0, 0},
         2,
         {1, 0, 0}},
        {"box tilted",
         make(box({2, 2, 2})),
         world,
         placed({.rotation = euler_yxz_degrees({0, 0, 45})}),
         {.25f, 5, 0},
         {0, -1, 0},
         5 - std::sqrt(2.) + .25,
         {h, h, 0}},
        {"box behind",
         make(box({2, 2, 2})),
         world,
         identity_matrix,
         {5, 0, 0},
         {1, 0, 0},
         std::nullopt},
        {"box started inside",
         make(box({2, 2, 2}), trigger),
         world,
         identity_matrix,
         {.5f, 0, 0},
         {1, 0, 0},
         0,
         {-1, 0, 0}},
        {"box resting and leaving",
         make(box({2, 2, 2})),
         world,
         identity_matrix,
         {1, 0, 0},
         {1, 0, 0},
         std::nullopt},
        {"sphere",
         make(round(ColliderShapeKind::Sphere, 1)),
         world,
         placed({.scale = {2, -2, 2}}),
         {0, 5, 0},
         {0, -1, 0},
         3,
         {0, 1, 0}},
        {"sphere miss",
         make(round(ColliderShapeKind::Sphere, 1)),
         world,
         identity_matrix,
         {1.01f, 5, 0},
         {0, -1, 0},
         std::nullopt},
        {"capsule cap",
         make(round(ColliderShapeKind::Capsule, 1, 4)),
         world,
         identity_matrix,
         {0, 5, 0},
         {0, -1, 0},
         3,
         {0, 1, 0}},
        {"capsule side",
         make(round(ColliderShapeKind::Capsule, 1, 4)),
         world,
         identity_matrix,
         {5, .5f, 0},
         {-1, 0, 0},
         4,
         {1, 0, 0}},
        {"cylinder cap under axial scale",
         make(round(ColliderShapeKind::Cylinder, 1, 2)),
         world,
         placed({.scale = {1, 3, 1}}),
         {.9f, 5, 0},
         {0, -1, 0},
         2,
         {0, 1, 0}},
        {"cylinder side",
         make(round(ColliderShapeKind::Cylinder, 1, 2)),
         world,
         identity_matrix,
         {0, 0, 5},
         {0, 0, -1},
         4,
         {0, 0, 1}},
        {"prism cap",
         make(polygon(square, 0, 2)),
         world,
         identity_matrix,
         {0, 5, 0},
         {0, -1, 0},
         3,
         {0, 1, 0}},
        {"prism above its span",
         make(polygon(square, 0, 2)),
         world,
         identity_matrix,
         {5, 3, 0},
         {-1, 0, 0},
         std::nullopt},
        {"unbounded prism",
         make(polygon(square)),
         world,
         identity_matrix,
         {5, 900, 0},
         {-1, 0, 0},
         4,
         {1, 0, 0}},
        {"unbounded prism seen from above",
         make(polygon(square)),
         world,
         identity_matrix,
         {5, 9, 0},
         {0, -1, 0},
         std::nullopt},
        {"tilted prism",
         make(polygon(square, -1, 1)),
         world,
         placed({.rotation = euler_yxz_degrees({90, 0, 0})}),
         {0, 0, 5},
         {0, 0, -1},
         4,
         {0, 0, 1}},
        // The turned square reaches X = sqrt(2), which the parent doubles.
        {"sheared prism",
         make(polygon(square)),
         world,
         sheared,
         {9, 0, .1f},
         {-1, 0, 0},
         9 - 2 * (std::sqrt(2.) - .1),
         {1 / std::sqrt(5.f), 0, 2 / std::sqrt(5.f)}},
        {"concave notch floor",
         make(polygon(notch)),
         world,
         identity_matrix,
         {0, 0, 9},
         {0, 0, -1},
         10,
         {0, 0, 1}},
        {"concave arm",
         make(polygon(notch)),
         world,
         identity_matrix,
         {0, 0, 1},
         {1, 0, 0},
         1,
         {-1, 0, 0}},
        {"containment from inside",
         make(polygon(square), containment),
         world,
         identity_matrix,
         {0, 0, 0},
         {1, 0, 0},
         1,
         {-1, 0, 0}},
        {"containment from outside",
         make(polygon(square), containment),
         world,
         identity_matrix,
         {5, 0, 0},
         {-1, 0, 0},
         4,
         {1, 0, 0}},
        {"containment floor",
         make(polygon(square, -2, 2), containment),
         world,
         identity_matrix,
         {0, 0, 0},
         {0, -1, 0},
         2,
         {0, 1, 0}},
        {"rectangle turned about Z",
         make(rectangle(2, 2)),
         canvas,
         placed({.rotation = euler_yxz_degrees({0, 0, 45})}),
         {5, .25f, 0},
         {-1, 0, 0},
         5 - std::sqrt(2.) + .25,
         {h, h, 0}},
        {"rectangle ignores Node depth",
         make(rectangle(2, 2)),
         canvas,
         placed({.position = {0, 0, 40}, .scale = {1, 1, 9}}),
         {5, 0, 0},
         {-1, 0, 0},
         4,
         {1, 0, 0}},
        {"circle",
         make(round(ColliderShapeKind::Circle, 1)),
         canvas,
         placed({.scale = {-3, 3, 1}}),
         {0, 9, 0},
         {0, -1, 0},
         6,
         {0, 1, 0}},
        {"canvas capsule",
         make(round(ColliderShapeKind::Capsule, 1, 6)),
         canvas,
         identity_matrix,
         {5, 1.5f, 0},
         {-1, 0, 0},
         4,
         {1, 0, 0}},
        {"mirrored canvas polygon",
         make(polygon({{0, 0}, {2, 0}, {0, 2}})),
         canvas,
         mirrored,
         {0, 1, 0},
         {1, 0, 0},
         8,
         {-1 / std::sqrt(5.f), 2 / std::sqrt(5.f), 0}},
    };
    for (const auto& item : cases) {
        INFO(item.name);
        CHECK_FALSE(collider_problem(item.collider, item.space));
        const auto result = raycast_collider(item.collider, item.space, item.matrix,
                                             {item.origin, item.direction, unlimited});
        CHECK_FALSE(std::holds_alternative<IncompatibleColliderTransform>(result));
        const auto* hit = std::get_if<ColliderHit>(&result);
        CHECK((hit != nullptr) == item.distance.has_value());
        if (!hit || !item.distance)
            continue;
        CHECK(hit->distance == Approx(*item.distance).margin(1e-5));
        CHECK(hit->normal.x == Approx(item.normal.x).margin(1e-5));
        CHECK(hit->normal.y == Approx(item.normal.y).margin(1e-5));
        CHECK(hit->normal.z == Approx(item.normal.z).margin(1e-5));
        if (*item.distance > 0) {
            const auto shorter =
                raycast_collider(item.collider, item.space, item.matrix,
                                 {item.origin, item.direction, *item.distance / 2});
            CHECK(std::holds_alternative<std::monostate>(shorter));
        }
    }
}

TEST_CASE("Collider transforms that break a shape are reported before intersection",
          "[spatial][collider]")
{
    const auto turned = Transform{.rotation = euler_yxz_degrees({0, 0, 30})};
    const auto sheared_xy = placed(turned, placed({.scale = {2, 1, 1}}));
    const auto pitched = placed({.rotation = euler_yxz_degrees({30, 0, 0})});
    struct Case {
        std::string name;
        ColliderShape shape;
        ColliderSpace space;
        Mat4 matrix;
        bool compatible;
    };
    const std::vector<Case> cases{
        {"sheared box", box({1, 1, 1}), world, sheared_xy, false},
        {"uneven sphere", round(ColliderShapeKind::Sphere, 1), world, placed({.scale = {1, 2, 1}}),
         false},
        {"uneven capsule", round(ColliderShapeKind::Capsule, 1, 4), world,
         placed({.scale = {1, 2, 1}}), false},
        {"uneven cylinder radius", round(ColliderShapeKind::Cylinder, 1, 4), world,
         placed({.scale = {2, 1, 1}}), false},
        {"prism with a leaning axis", polygon(square), world, sheared_xy, false},
        {"sheared rectangle", rectangle(1, 1), canvas, sheared_xy, false},
        {"sheared canvas polygon", polygon(square), canvas, sheared_xy, true},
        {"uneven circle", round(ColliderShapeKind::Circle, 1), canvas, placed({.scale = {1, 2, 1}}),
         false},
        {"canvas circle ignores Z scale", round(ColliderShapeKind::Circle, 1), canvas,
         placed({.scale = {2, -2, 7}}), true},
        {"pitched canvas polygon", polygon(square), canvas, pitched, false},
        {"singular", box({1, 1, 1}), world, Mat4{}, false},
    };
    for (const auto& item : cases) {
        INFO(item.name);
        // The ray points away, so only the transform can decide the result.
        const auto result = raycast_collider(make(item.shape), item.space, item.matrix,
                                             {{900, 0, 0}, {1, 0, 0}, unlimited});
        CHECK(std::holds_alternative<IncompatibleColliderTransform>(result) != item.compatible);
    }
}

TEST_CASE("Collider geometry rejects malformed shapes", "[spatial][collider]")
{
    std::vector<Vec2> many;
    for (int i = 0; i < 129; ++i) {
        const float angle = static_cast<float>(i) * 6.2831853f / 129;
        many.push_back({std::cos(angle), std::sin(angle)});
    }
    const std::vector<Vec2> most(many.begin(), many.end() - 1);
    struct Case {
        std::string name;
        ColliderShape shape;
        std::optional<ColliderSpace> space;
        bool valid;
        ColliderRole role = ColliderRole::Solid;
    };
    const auto containment = ColliderRole::Containment;
    const std::vector<Case> cases{
        {"concave clockwise polygon", polygon({notch.rbegin(), notch.rend()}), world, true,
         containment},
        {"straight vertex", polygon({{0, 0}, {1, 0}, {2, 0}, {2, 2}}), canvas, true},
        {"128 points", polygon(most), world, true},
        {"129 points", polygon(many), world, false},
        {"bow tie", polygon({{0, 0}, {2, 2}, {2, 0}, {0, 2}}), world, false},
        {"repeated point", polygon({{0, 0}, {1, 0}, {1, 0}, {0, 1}}), world, false},
        {"touching vertex", polygon({{0, 0}, {4, 0}, {4, 4}, {2, 0}, {0, 4}}), world, false},
        {"spike", polygon({{0, 0}, {2, 0}, {1, 0}, {1, 2}}), world, false},
        {"collinear", polygon({{0, 0}, {1, 1}, {2, 2}}), world, false},
        {"lone Y bound", polygon(square, 1), world, false},
        {"reversed Y bounds", polygon(square, 2, 1), world, false},
        {"Y bounds on Canvas", polygon(square, 1, 2), canvas, false},
        {"Y bounds in a Composition", polygon(square, 1, 2), std::nullopt, true},
        {"box on Canvas", box({1, 1, 1}), canvas, false},
        {"circle in World", round(ColliderShapeKind::Circle, 1), world, false},
        {"box containment", box({1, 1, 1}), world, false, containment},
        {"flat box", box({1, 0, 1}), world, false},
        {"short capsule", round(ColliderShapeKind::Capsule, 1, 1.9f), world, false},
        {"infinite sphere",
         round(ColliderShapeKind::Sphere, std::numeric_limits<float>::infinity()), world, false},
    };
    for (const auto& item : cases) {
        INFO(item.name);
        CHECK(collider_problem(make(item.shape, item.role), item.space).has_value() != item.valid);
    }
    auto unlayered = make(box({1, 1, 1}));
    unlayered.layers = 0;
    CHECK(collider_problem(unlayered, world));
}

TEST_CASE("Collider queries filter before transforms and order ties", "[spatial][collider]")
{
    const auto node = [](std::uint64_t occurrence, std::optional<std::uint64_t> parent, Vec3 scale,
                         std::vector<Collider> colliders) {
        const auto id = StageNodeId::create("n" + std::to_string(occurrence)).value();
        MountedStageNode result{
            .key = {continuous_stage_mount_key(StageId::create("stage").value()), {{}, {id}}},
            .authored = {StageId::create("stage").value(), {id}},
            .occurrence = StageOccurrenceId::from_number(occurrence),
            .parent =
                parent ? std::optional{StageOccurrenceId::from_number(*parent)} : std::nullopt,
            .authored_transform = {.scale = scale},
            .canvas = {},
            .attachments = {}};
        for (auto& collider : colliders)
            result.attachments.emplace_back(std::move(collider));
        return result;
    };
    const auto named = [](const char* id, ColliderRole role, std::uint32_t layers, bool enabled) {
        return Collider{ColliderId::create(id).value(), round(ColliderShapeKind::Sphere, 1), role,
                        layers, enabled};
    };
    using enum ColliderRole;
    const auto root = node(1, std::nullopt, {1, 1, 1}, {});
    const auto first = node(2, 1, {1, 1, 1},
                            {named("off", Solid, 1, false), named("zone", Trigger, 1, true),
                             named("a", Solid, 1, true), named("b", Solid, 1, true)});
    const auto second = node(3, 1, {1, 1, 1}, {named("a", Solid, 6, true)});
    const auto broken = node(4, 1, {1, 5, 1}, {named("bad", Solid, 8, true)});
    const std::vector<const MountedStageNode*> nodes{&root, &first, &second, &broken};
    StageColliderQuery query(world, nodes);
    std::size_t evaluations = 0;
    float offset = 0;
    const auto run = [&](ColliderFilter filter) -> std::string {
        const auto result = query.raycast(
            {{5, 0, 0}, {-1, 0, 0}, unlimited}, filter,
            [&](const MountedStageNode& at, const Mat4& parent) -> std::optional<Mat4> {
                ++evaluations;
                auto transform = at.authored_transform;
                if (&at == &root)
                    transform.position.x = offset;
                const auto local = local_matrix(transform);
                return local ? std::optional{multiply(parent, *local)} : std::nullopt;
            });
        if (std::holds_alternative<InvalidColliderTransform>(result))
            return "invalid";
        const auto* hit = std::get_if<StageColliderHit>(&result);
        return hit ? std::to_string(hit->occurrence.number()) + ":" + hit->collider->id.text() +
                         "@" + std::to_string(static_cast<int>(hit->geometry.distance))
                   : "miss";
    };
    const auto key = [](std::uint64_t occurrence, const char* id) {
        return StageColliderKey{StageOccurrenceId::from_number(occurrence),
                                ColliderId::create(id).value()};
    };
    constexpr auto solid = collider_role_bit(Solid);
    CHECK(run({.layers = 1}) == "2:a@4");
    CHECK(evaluations == 2); // Only the selected Node and its parent.
    CHECK(run({.layers = 1}) == "2:a@4");
    CHECK(evaluations == 2);
    CHECK(run({.layers = 1, .excluded = {key(2, "a")}}) == "2:b@4");
    CHECK(run({.layers = 7, .excluded = {key(2, "a"), key(2, "b")}}) == "3:a@4");
    CHECK(run({.layers = 2}) == "3:a@4");
    CHECK(run({.layers = 0}) == "miss");
    CHECK(run({.layers = 1, .roles = collider_role_bit(Trigger)}) == "2:zone@4");
    CHECK(run({.layers = 1, .roles = 0}) == "miss");
    CHECK(run({}) == "invalid");
    CHECK(run({.excluded = {key(4, "bad")}}) == "2:a@4");
    CHECK(run({.roles = static_cast<std::uint8_t>(~solid)}) == "2:zone@4");
    offset = 2;
    query.invalidate_transforms(root.occurrence);
    CHECK(run({.layers = 1}) == "2:a@2");
}

TEST_CASE("Collider overlaps report the closest point of analytic shapes", "[spatial][collider]")
{
    struct OverlapCase {
        std::string name;
        Collider collider;
        ColliderSpace space;
        Mat4 matrix;
        ColliderVolume volume;
        std::optional<double> distance; // Absent for a miss.
        Vec3 point{}, normal{};
    };
    using Kind = ColliderShapeKind;
    const float half = std::sqrt(0.5f);
    // Turns local Y to world X.
    const Quaternion tipped{0, 0, -half, half};
    const Quaternion eighth{0, 0, std::sin(0.3926990817f), std::cos(0.3926990817f)};
    const auto ball = [](Vec3 center, float radius) { return ColliderVolume{center, radius}; };
    const auto block = [](Vec3 center, Vec3 size) { return ColliderVolume{center, 0, size}; };
    const auto trigger = ColliderRole::Trigger;
    auto room = make(polygon(notch), ColliderRole::Containment);
    const std::vector<OverlapCase> cases{
        {"point in box",
         make(box({2, 4, 2})),
         world,
         identity_matrix,
         {{0.9f, 0, 0}},
         0,
         {0.9f, 0, 0},
         {1, 0, 0}},
        {"point near the lid",
         make(box({4, 2, 4})),
         world,
         identity_matrix,
         {{0, 0.9f, 0}},
         0,
         {0, 0.9f, 0},
         {0, 1, 0}},
        {"point outside box", make(box({2, 2, 2})), world, identity_matrix, {{1.01f, 0, 0}}, {}},
        {"sphere beside box",
         make(box({2, 2, 2})),
         world,
         placed({.position = {5, 0, 0}}),
         ball({3, 0, 0}, 1.5f),
         1,
         {4, 0, 0},
         {-1, 0, 0}},
        {"sphere short of a corner",
         make(box({2, 2, 2})),
         world,
         identity_matrix,
         ball({2, 2, 2}, 1.7f),
         {}},
        {"sphere on mirrored box",
         make(box({2, 2, 2}), trigger),
         world,
         placed({.position = {5, 0, 0}, .scale = {-2, 1, 1}}),
         ball({2, 0, 0}, 1),
         1,
         {3, 0, 0},
         {-1, 0, 0}},
        {"point on a sphere's center",
         make(round(Kind::Sphere, 1)),
         world,
         identity_matrix,
         {{}},
         0,
         {},
         {1, 0, 0}},
        {"sphere on scaled sphere",
         make(round(Kind::Sphere, 1)),
         world,
         placed({.scale = {2, 2, 2}}),
         ball({0, 3, 0}, 1),
         1,
         {0, 2, 0},
         {0, 1, 0}},
        {"box corner misses sphere",
         make(round(Kind::Sphere, 1)),
         world,
         identity_matrix,
         block({2, 2, 0}, {2.5f, 2.5f, 1}),
         {}},
        {"box reaches sphere",
         make(round(Kind::Sphere, 1)),
         world,
         identity_matrix,
         block({2, 2, 0}, {2.7f, 2.7f, 1}),
         std::sqrt(8.0) - 1,
         {half, half, 0},
         {half, half, 0}},
        {"tipped capsule",
         make(round(Kind::Capsule, 1, 6)),
         world,
         placed({.rotation = tipped}),
         ball({2, 2, 0}, 1.1f),
         1,
         {2, 1, 0},
         {0, 1, 0}},
        {"box over the middle of a tipped capsule",
         make(round(Kind::Capsule, 1, 20)),
         world,
         placed({.rotation = eighth}),
         block({3, 3, 0}, {6, 6, 1}),
         std::sqrt(18.0) - 1,
         {half, half, 0},
         {half, half, 0}},
        {"cylinder rim",
         make(round(Kind::Cylinder, 1, 2)),
         world,
         identity_matrix,
         ball({2, 2, 0}, 1.4f),
         {}},
        {"box corner misses cylinder",
         make(round(Kind::Cylinder, 1, 2)),
         world,
         identity_matrix,
         block({1.75f, 0, 1.75f}, {2, 1, 2}),
         {}},
        {"tipped cylinder",
         make(round(Kind::Cylinder, 1, 6)),
         world,
         placed({.rotation = tipped}),
         block({3.5f, 0, 0}, {1.5f, 1, 1}),
         0.5,
         {3, 0, 0},
         {1, 0, 0}},
        {"box in a notch",
         make(polygon(notch)),
         world,
         identity_matrix,
         block({0, 50, 1}, {1.8f, 1, 3.8f}),
         {}},
        {"box larger than a notch",
         make(polygon(notch)),
         world,
         identity_matrix,
         block({0, 50, 1}, {2.2f, 1, 1}),
         1,
         {1, 50, 1},
         {-1, 0, 0}},
        {"finite prism below a box",
         make(polygon(square, 0.f, 1.f)),
         world,
         identity_matrix,
         block({0, 3, 0}, {1, 3, 1}),
         {}},
        {"finite prism under a point",
         make(polygon(square, 0.f, 1.f)),
         world,
         identity_matrix,
         ball({0, 3, 0}, 2),
         2,
         {0, 1, 0},
         {0, 1, 0}},
        // The box spans the slab without having a corner in it.
        {"thin prism through a box",
         make(polygon({{-2, -2}, {2, -2}, {2, 2}, {-2, 2}}, -0.1f, 0.1f)),
         world,
         placed({.position = {1.5f, 0, 0}, .rotation = eighth}),
         block({}, {2, 2, 2}),
         1.5 * half - 0.1,
         {0.5f * (1.5f - 0.2f * half), -0.5f * (1.5f - 0.2f * half), 0},
         {}},
        {"prism inside a box",
         make(polygon(square)),
         world,
         placed({.position = {2, 0, 0}}),
         block({}, {20, 20, 20}),
         1,
         {1, 0, 0},
         {-1, 0, 0}},
        {"containment is filled", room, world, identity_matrix, {{-2, 9, 2}}, 0, {-2, 9, 2}, {}},
        {"containment notch", room, world, identity_matrix, {{0, 9, 2}}, {}},
        {"Canvas circle ignores depth",
         make(round(Kind::Circle, 2)),
         canvas,
         placed({.position = {5, 0, 40}}),
         ball({}, 3),
         3,
         {3, 0, 0},
         {-1, 0, 0}},
        {"Canvas capsule",
         make(round(Kind::Capsule, 1, 6)),
         canvas,
         identity_matrix,
         block({3, 2, 0}, {4.2f, 1, 0}),
         2,
         {1, 2, 0},
         {1, 0, 0}},
        {"turned Canvas rectangle",
         make(rectangle(2, 2)),
         canvas,
         placed({.rotation = eighth}),
         {{1.3f, 0, 0}},
         0,
         {1.3f, 0, 0},
         {}},
        {"turned Canvas rectangle corner",
         make(rectangle(2, 2)),
         canvas,
         placed({.rotation = eighth}),
         block({1.3f, 1.3f, 0}, {1, 1, 0}),
         {}},
        {"sheared Canvas polygon",
         make(polygon(square)),
         canvas,
         multiply(placed({.scale = {3, 1, 1}}), placed({.rotation = eighth})),
         {{4, 0, 0}},
         0,
         {4, 0, 0},
         {}},
        {"Canvas boundary counts",
         make(polygon(square)),
         canvas,
         identity_matrix,
         {{1, 0, 0}},
         0,
         {1, 0, 0},
         {1, 0, 0}},
    };
    for (const auto& item : cases) {
        INFO(item.name);
        const auto result = overlap_collider(item.collider, item.space, item.matrix, item.volume);
        REQUIRE_FALSE(std::holds_alternative<IncompatibleColliderTransform>(result));
        const auto* hit = std::get_if<ColliderHit>(&result);
        CHECK((hit != nullptr) == item.distance.has_value());
        if (!hit || !item.distance)
            continue;
        CHECK(hit->distance == Approx(*item.distance).margin(1e-5));
        CHECK(hit->point.x == Approx(item.point.x).margin(1e-5));
        CHECK(hit->point.y == Approx(item.point.y).margin(1e-5));
        CHECK(hit->point.z == Approx(item.point.z).margin(1e-5));
        const auto& n = hit->normal;
        CHECK(std::hypot(n.x, n.y, n.z) == Approx(1).margin(1e-5));
        if (item.normal == Vec3{})
            continue;
        CHECK(n.x == Approx(item.normal.x).margin(1e-5));
        CHECK(n.y == Approx(item.normal.y).margin(1e-5));
        CHECK(n.z == Approx(item.normal.z).margin(1e-5));
    }
}

TEST_CASE("Collider queries follow overrides and keep unaffected matrices", "[spatial][collider]")
{
    const auto node = [](std::uint64_t occurrence, std::optional<std::uint64_t> parent, float x,
                         std::vector<const char*> ids) {
        const auto stage = StageId::create("stage").value();
        const auto id = StageNodeId::create("n" + std::to_string(occurrence)).value();
        MountedStageNode result{.key = {continuous_stage_mount_key(stage), {{}, {id}}},
                                .authored = {stage, {id}},
                                .occurrence = StageOccurrenceId::from_number(occurrence),
                                .parent =
                                    parent ? std::optional{StageOccurrenceId::from_number(*parent)}
                                           : std::nullopt,
                                .authored_transform = {.position = {x, 0, 0}},
                                .canvas = {},
                                .attachments = {}};
        for (const auto* id : ids) {
            auto collider = make(round(ColliderShapeKind::Sphere, 1));
            collider.id = ColliderId::create(id).value();
            result.attachments.emplace_back(std::move(collider));
        }
        return result;
    };
    const auto rig = node(1, std::nullopt, 0, {"b", "a"});
    const auto arm = node(2, 1, 0, {"hand"});
    const auto far = node(3, std::nullopt, 1.5f, {"far"});
    const auto late = node(4, 1, 0, {"late"});
    std::vector<const MountedStageNode*> nodes{&far, &rig, &arm};
    std::vector<std::uint64_t> evaluated;
    const auto transform = [&](const MountedStageNode& item,
                               const Mat4& parent) -> std::optional<Mat4> {
        evaluated.push_back(item.occurrence.number());
        return multiply(parent, *local_matrix(item.authored_transform));
    };
    StageColliderQuery query(world, nodes);
    const auto found = [&](const ColliderFilter& filter = {}) {
        evaluated.clear();
        const auto result = query.overlap({{}, 1}, filter, transform);
        std::string names;
        for (const auto& hit : std::get<std::vector<StageColliderHit>>(result))
            names += hit.collider->id.text() + " ";
        return names;
    };
    using Visits = std::vector<std::uint64_t>;
    // Nearest first, then Stage and Collider order.
    CHECK(found() == "b a hand far ");
    CHECK(evaluated == Visits{3, 1, 2});

    // Filter writes evaluate nothing again.
    const StageColliderKey b{rig.occurrence, ColliderId::create("b").value()};
    query.override_collider(b, {.enabled = false});
    CHECK(found() == "a hand far ");
    query.override_collider(b, {.enabled = true, .layers = 8});
    CHECK(found({.layers = 8}) == "b ");
    CHECK(evaluated.empty());

    query.invalidate_transforms(rig.occurrence);
    CHECK(found() == "b a hand far ");
    CHECK(evaluated == Visits{1, 2});

    nodes.push_back(&late);
    query.rebuild(nodes);
    CHECK(found() == "b a hand late far ");
    CHECK(evaluated == Visits{4});
}
