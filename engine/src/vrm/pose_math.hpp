#pragma once

#include "noveltea/core/prepared_model.hpp"

#include <algorithm>
#include <cmath>

namespace noveltea::vrm::detail {
using namespace core;

inline Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 scaled(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(Vec3 v) { return std::hypot(v.x, v.y, v.z); }
inline Vec3 normalized(Vec3 v, Vec3 fallback = {0, 1, 0})
{
    const float n = length(v);
    return n > 1e-8f && std::isfinite(n) ? scaled(v, 1 / n) : fallback;
}
inline bool finite(Vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline Quaternion conjugate(Quaternion q) { return {-q.x, -q.y, -q.z, q.w}; }
inline bool valid_rotation(Quaternion q)
{
    const float norm = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return std::isfinite(norm) && norm > 1e-16f;
}
inline Quaternion product(Quaternion a, Quaternion b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quaternion unit(Quaternion q)
{
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(n > 1e-8f) || !std::isfinite(n))
        return {};
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}
inline Vec3 rotate(Quaternion q, Vec3 v)
{
    const auto p = product(product(q, {v.x, v.y, v.z, 0}), conjugate(q));
    return {p.x, p.y, p.z};
}
inline Quaternion from_to(Vec3 from, Vec3 to)
{
    from = normalized(from);
    to = normalized(to, from);
    const float cosine = std::clamp(dot(from, to), -1.f, 1.f);
    const auto axis = cross(from, to);
    const float sine = length(axis);
    if (sine < 1e-8f && cosine < 0) {
        const Vec3 basis = std::abs(from.x) < 0.8f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
        const auto axis = normalized(cross(from, basis));
        return {axis.x, axis.y, axis.z, 0};
    }
    if (sine < 1e-8f)
        return {};
    const float half = std::atan2(sine, cosine) * 0.5f;
    const auto vector = scaled(axis, std::sin(half) / sine);
    return {vector.x, vector.y, vector.z, std::cos(half)};
}
inline Quaternion reorient(Quaternion delta, Quaternion from, Quaternion to)
{
    const auto basis = product(conjugate(unit(to)), unit(from));
    return unit(product(product(basis, delta), conjugate(basis)));
}
inline std::optional<Transform> rest_transform(const PreparedModelNode& node)
{
    return node.rest_trs ? node.rest_trs : decompose_model_rest_matrix(node.local);
}
inline Vec3 position(const Mat4& world) { return {world[12], world[13], world[14]}; }
inline float maximum_scale(const Mat4& world)
{
    return std::max({length({world[0], world[1], world[2]}), length({world[4], world[5], world[6]}),
                     length({world[8], world[9], world[10]})});
}
inline Vec3 lerp(Vec3 a, Vec3 b, float t)
{
    return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t)};
}
inline Transform interpolate(const Transform& a, const Transform& b, float t)
{
    return {.position = lerp(a.position, b.position, t),
            .rotation = slerp(a.rotation, b.rotation, t),
            .scale = lerp(a.scale, b.scale, t),
            .pivot = lerp(a.pivot, b.pivot, t)};
}

struct Hierarchy {
    // The sentinel is parents.size(); order is stable and parent-first.
    std::vector<std::size_t> parents;
    std::vector<std::size_t> order;
};
inline std::optional<Hierarchy> hierarchy(const PreparedModel& model)
{
    const auto n = model.nodes.size();
    Hierarchy result{std::vector<std::size_t>(n, n), {}};
    for (std::size_t i = 0; i < n; ++i)
        for (const auto child : model.nodes[i].children) {
            if (child >= n || result.parents[child] != n)
                return std::nullopt;
            result.parents[child] = i;
        }
    result.order.reserve(n);
    for (std::size_t i = 0; i < n; ++i)
        if (result.parents[i] == n)
            result.order.push_back(i);
    for (std::size_t i = 0; i < result.order.size(); ++i)
        for (const auto child : model.nodes[result.order[i]].children)
            result.order.push_back(child);
    if (result.order.size() != n)
        return std::nullopt;
    return result;
}
inline Mat4 rest_parent_world(const PreparedModel& model, const Hierarchy& h, std::size_t node)
{
    Mat4 result = identity_matrix;
    for (auto i = h.parents[node]; i != h.parents.size(); i = h.parents[i])
        result = multiply(model.nodes[i].local, result);
    return result;
}
struct Pose {
    std::vector<Transform> local;
    std::vector<Mat4> world;
    Mat4 root;

    const Mat4& parent_world(const Hierarchy& h, std::size_t node) const
    {
        const auto parent = h.parents[node];
        return parent == h.parents.size() ? root : world[parent];
    }
    bool refresh(const Hierarchy& h, std::size_t node)
    {
        const auto matrix = local_matrix(local[node]);
        if (!matrix)
            return false;
        world[node] = multiply(parent_world(h, node), *matrix);
        return std::ranges::all_of(world[node], [](float x) { return std::isfinite(x); });
    }
    bool refresh_subtree(const PreparedModel& model, const Hierarchy& h, std::size_t node)
    {
        if (!refresh(h, node))
            return false;
        for (const auto child : model.nodes[node].children)
            if (!refresh_subtree(model, h, child))
                return false;
        return true;
    }
};
inline std::optional<Pose> make_pose(const Hierarchy& h, std::span<const Transform> local,
                                     const Mat4& root)
{
    if (local.size() != h.parents.size() ||
        !std::ranges::all_of(root, [](float x) { return std::isfinite(x); }))
        return std::nullopt;
    Pose result{{local.begin(), local.end()}, std::vector<Mat4>(local.size()), root};
    for (const auto node : h.order)
        if (!result.refresh(h, node))
            return std::nullopt;
    return result;
}
} // namespace noveltea::vrm::detail
