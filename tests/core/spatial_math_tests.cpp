#include "noveltea/core/spatial_math.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;

TEST_CASE("Spatial evaluation layers replace fields before parent composition", "[spatial]")
{
    Transform authored{.position = {1, 2, 0}, .scale = {2, 2, 1}, .pivot = {1, 0, 0}};
    Transform parent{.position = {100, 0, 0}, .scale = {3, 3, 1}};
    auto evaluated = evaluate_transform(authored, {.position = Vec3{4, 5, 0}},
                                        {.position = Vec3{6, 7, 0}, .scale = Vec3{4, 4, 1}},
                                        {.position = Vec3{8, 9, 0}}, *local_matrix(parent));
    REQUIRE(evaluated);
    const auto pivot = transform_point(evaluated->world, {1, 0, 0});
    CHECK(pivot.x == Approx(124));
    CHECK(pivot.y == Approx(27));
    CHECK(transform_point(evaluated->world, {2, 0, 0}).x == Approx(136));
    CHECK_FALSE(local_matrix(Transform{.scale = {1, 0, 1}}));
    CHECK(local_matrix(Transform{.scale = {-1, 1, 1}}));
}

TEST_CASE("Spatial rotation is YXZ and interpolates on the quaternion short arc", "[spatial]")
{
    Transform rotation{.rotation = euler_yxz_degrees({90, 90, 0})};
    auto point = transform_point(*local_matrix(rotation), {0, 1, 0});
    CHECK(point.x == Approx(1));
    CHECK(point.y == Approx(0).margin(0.0001));
    CHECK(point.z == Approx(0).margin(0.0001));
    rotation.rotation = slerp(euler_yxz_degrees({0, 350, 0}), euler_yxz_degrees({0, 10, 0}), .5f);
    point = transform_point(*local_matrix(rotation), {0, 0, -1});
    CHECK(point.x == Approx(0).margin(0.0001));
    CHECK(point.z == Approx(-1));
}

TEST_CASE("Motion replace precedes finite operations and additive follows them", "[spatial]")
{
    const auto evaluated = evaluate_transform(
        Transform{.position = {1, 0, 0}}, {.position = Vec3{2, 0, 0}}, {.position = Vec3{3, 0, 0}},
        {.position = Vec3{4, 0, 0}, .scale = Vec3{2, 3, 1}},
        {.position = Vec3{5, 0, 0},
         .rotation = euler_yxz_degrees({0, 0, 90}),
         .scale = Vec3{3, 2, 1}},
        {}, identity_matrix);
    REQUIRE(evaluated);
    CHECK(evaluated->local.position == Vec3{9, 0, 0});
    CHECK(evaluated->local.scale == Vec3{6, 6, 1});
    CHECK(transform_point(evaluated->world, {1, 0, 0}).y == Approx(6));
    CHECK_FALSE(
        evaluate_transform(Transform{}, {}, {}, {}, {.scale = Vec3{0, 1, 1}}, {}, identity_matrix));
}

TEST_CASE("Motion additive rotation composes base before delta in quaternion order", "[spatial]")
{
    const auto evaluated =
        evaluate_transform(Transform{.rotation = euler_yxz_degrees({90, 0, 0})}, {}, {}, {},
                           {.rotation = euler_yxz_degrees({0, 90, 0})}, {}, identity_matrix);
    REQUIRE(evaluated);
    // The delta rotates +Z to +X; the base X rotation leaves +X unchanged.
    const auto point = transform_point(evaluated->world, {0, 0, 1});
    CHECK(point.x == Approx(1).margin(1e-6));
    CHECK(point.y == Approx(0).margin(1e-6));
    CHECK(point.z == Approx(0).margin(1e-6));
}

TEST_CASE("Perspective and orthographic camera picking share the owning transform", "[spatial]")
{
    const auto world = *local_matrix(Transform{.position = {2, 3, 4}});
    auto ray = camera_ray(Perspective3D{}, world, {0, 0, 800, 600}, {400, 300});
    REQUIRE(ray);
    CHECK(ray->origin.x == 2);
    CHECK(ray->direction.z == Approx(-1));
    auto hit =
        intersect_rectangle(*ray, *local_matrix(Transform{.position = {2, 3, 0}}), {-1, -1, 2, 2});
    REQUIRE(hit);
    CHECK(hit->distance == Approx(4));
    REQUIRE(hit->uv);
    CHECK(hit->uv->x == Approx(.5));
    auto ortho =
        camera_ray(Orthographic3D{.vertical_size = 6}, world, {0, 0, 800, 600}, {600, 300});
    REQUIRE(ortho);
    CHECK(ortho->origin.x == Approx(4));
    CHECK(ortho->direction.z == Approx(-1));
    CHECK_FALSE(camera_ray(Perspective3D{}, world, {0, 0, 800, 600}, {900, 300}));
}

TEST_CASE("Canvas parallax shares forward projection and picking with Y-down coordinates",
          "[spatial]")
{
    const Canvas2D projection{{200, 100}, 1, 100};
    const Rect viewport{0, 0, 200, 100};
    const Vec2 center{100, 50};
    CHECK(canvas_point(projection, identity_matrix, viewport, center, 0, true) == center);
    const auto camera = *local_matrix(Transform{.position = {40, 20, 0}});
    CHECK(canvas_point(projection, camera, viewport, center, 0, true)->x == Approx(140));
    CHECK(canvas_point(projection, camera, viewport, center, 100, true)->x == Approx(120));
    CHECK(canvas_point(projection, camera, viewport, center, 100, true)->y == Approx(60));
    CHECK(canvas_point(projection, identity_matrix, viewport, {0, 0}, 100, true)->x == Approx(0));
    CHECK(canvas_point(projection, identity_matrix, viewport, {0, 0}, 100, false)->x ==
          Approx(-100));
    const auto view = canvas_view_matrix(projection, camera, viewport, 100, true);
    REQUIRE(view);
    const auto pixel = transform_point(*view, {140, 30, 0});
    CHECK(pixel.x == Approx(120));
    CHECK(pixel.y == Approx(20));
    CHECK_FALSE(canvas_point(projection, camera, viewport, center, -100, true));
}

TEST_CASE("3D projection and picking agree at viewport edges and clip planes", "[spatial]")
{
    const Rect viewport{0, 0, 800, 400};
    const Perspective3D projection{90, 1, 10};
    const auto matrices = camera_matrices(projection, identity_matrix, viewport);
    REQUIRE(matrices);
    auto ray = camera_ray(projection, identity_matrix, viewport, {800, 200});
    REQUIRE(ray);
    CHECK(ray->direction.x / -ray->direction.z == Approx(2));
    CHECK(ray->minimum_distance == Approx(std::sqrt(5.f)));
    const auto point = Vec3{4, 0, -2};
    const auto& m = matrices->projection;
    CHECK((m[0] * point.x) / (-point.z) == Approx(1));
    CHECK_FALSE(intersect_rectangle(*ray, *local_matrix(Transform{.position = {1, 0, -.5f}}),
                                    {-1, -1, 2, 2}));
    CHECK_FALSE(intersect_rectangle(*ray, *local_matrix(Transform{.position = {22, 0, -11}}),
                                    {-1, -1, 2, 2}));
    const auto mirrored = *local_matrix(Transform{.position = {4, 0, -2}, .scale = {-2, 3, 1}});
    const auto hit = intersect_rectangle(*ray, mirrored, {-1, -1, 2, 2});
    REQUIRE(hit);
    CHECK(hit->distance == Approx(2 * std::sqrt(5.f)));
    CHECK(hit->normal->z == Approx(1));
}

TEST_CASE("Canonical 3D camera clip depth adapts to both graphics conventions", "[spatial]")
{
    const std::array<CameraProjection, 2> projections{Perspective3D{90, 1, 10},
                                                      Orthographic3D{4, 1, 10}};
    const auto clip = [](const Mat4& m, Vec3 p) {
        const auto w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        return Vec3{(m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12]) / w,
                    (m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13]) / w,
                    (m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]) / w};
    };
    for (const auto& projection : projections) {
        const auto camera = camera_matrices(projection, identity_matrix, {0, 0, 800, 400});
        REQUIRE(camera);
        const auto& canonical = camera->projection;
        CHECK(projection_for_clip_depth(canonical, ClipDepthRange::NegativeOneToOne) == canonical);
        const auto adapted = projection_for_clip_depth(canonical, ClipDepthRange::ZeroToOne);
        CHECK(clip(canonical, {0, 0, -1}).z == Approx(-1));
        CHECK(clip(canonical, {0, 0, -10}).z == Approx(1));
        CHECK(clip(adapted, {0, 0, -1}).z == Approx(0).margin(0.000001));
        CHECK(clip(adapted, {0, 0, -10}).z == Approx(1));
        CHECK(clip(adapted, {0, 0, -.5f}).z < 0);
        CHECK(clip(adapted, {0, 0, -11}).z > 1);
        const auto point = Vec3{.2f, .3f, -3};
        CHECK(clip(adapted, point).x == clip(canonical, point).x);
        CHECK(clip(adapted, point).y == clip(canonical, point).y);
    }
}

TEST_CASE("Billboards retain the pivot and orient toward perspective or orthographic Cameras",
          "[spatial]")
{
    const Transform transform{.position = {1, 2, 3}, .scale = {2, 3, 1}, .pivot = {1, 0, 0}};
    const auto world = *local_matrix(transform);
    const auto camera = *local_matrix(Transform{.position = {11, 7, 3}});
    const auto y =
        billboard_matrix(world, Billboard::YAxis, camera, Perspective3D{}, transform.pivot);
    REQUIRE(y);
    CHECK(transform_point(*y, transform.pivot).x == Approx(1));
    CHECK(transform_point(*y, transform.pivot).y == Approx(2));
    CHECK(transform_vector(*y, {0, 0, 1}).x == Approx(1));
    CHECK(transform_vector(*y, {0, 1, 0}).y == Approx(3));
    const auto full =
        billboard_matrix(world, Billboard::Full, camera, Orthographic3D{}, transform.pivot);
    REQUIRE(full);
    CHECK(transform_vector(*full, {0, 0, 1}).z == Approx(1));
    CHECK_FALSE(billboard_matrix(world, Billboard::Full, camera, Canvas2D{}));
    const auto overhead = *local_matrix(
        Transform{.position = {1, 12, 3}, .rotation = euler_yxz_degrees({-90, 0, 0})});
    for (const CameraProjection projection :
         {CameraProjection{Perspective3D{}}, CameraProjection{Orthographic3D{}}}) {
        const auto locked =
            billboard_matrix(world, Billboard::YAxis, overhead, projection, transform.pivot);
        REQUIRE(locked);
        CHECK(transform_point(*locked, transform.pivot).x == Approx(1));
        CHECK(transform_point(*locked, transform.pivot).y == Approx(2));
        CHECK(transform_vector(*locked, {0, 1, 0}).y == Approx(3));
        CHECK(transform_vector(*locked, {0, 0, 1}).z == Approx(1));
    }
}
