#include "noveltea/core/model_ik_evaluator.hpp"

#if NOVELTEA_ENABLE_OZZ_ANIMATION
#include <ozz/animation/runtime/ik_aim_job.h>
#include <ozz/animation/runtime/ik_two_bone_job.h>
#include <ozz/base/maths/simd_quaternion.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#endif

namespace noveltea::core {
#if NOVELTEA_ENABLE_OZZ_ANIMATION
namespace {
using ozz::math::Float4x4;
using ozz::math::SimdFloat4;
using ozz::math::SimdQuaternion;
constexpr float radians = std::numbers::pi_v<float> / 180.f;

bool finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
std::optional<Vec3> unit(Vec3 v)
{
    const float length = std::hypot(v.x, v.y, v.z);
    if (!std::isfinite(length) || length < 1e-7f)
        return std::nullopt;
    return scale(v, 1.f / length);
}
bool ratio(float v) { return std::isfinite(v) && v >= 0 && v <= 1; }
SimdFloat4 simd(Vec3 v) { return ozz::math::simd_float4::Load(v.x, v.y, v.z, 0); }
Vec3 vec(SimdFloat4 v)
{
    float lanes[4];
    ozz::math::StorePtrU(v, lanes);
    return {lanes[0], lanes[1], lanes[2]};
}
std::optional<Quaternion> quaternion(SimdQuaternion q)
{
    float lanes[4];
    ozz::math::StorePtrU(q.xyzw, lanes);
    if (!std::ranges::all_of(lanes, [](float v) { return std::isfinite(v); }))
        return std::nullopt;
    const float length = std::sqrt(lanes[0] * lanes[0] + lanes[1] * lanes[1] + lanes[2] * lanes[2] +
                                   lanes[3] * lanes[3]);
    if (!std::isfinite(length) || length < 1e-7f)
        return std::nullopt;
    return Quaternion{lanes[0] / length, lanes[1] / length, lanes[2] / length, lanes[3] / length};
}
std::optional<Float4x4> matrix(const Mat4& value)
{
    if (!std::ranges::all_of(value, [](float v) { return std::isfinite(v); }) || value[3] != 0 ||
        value[7] != 0 || value[11] != 0 || value[15] != 1)
        return std::nullopt;
    Float4x4 m;
    for (std::size_t i = 0; i < 4; ++i)
        m.cols[i] = ozz::math::simd_float4::LoadPtrU(value.data() + i * 4);
    return m;
}
std::optional<Float4x4> inverse(const Float4x4& m)
{
    ozz::math::SimdInt4 invertible;
    auto result = ozz::math::Invert(m, &invertible);
    if (!ozz::math::AreAllTrue1(invertible))
        return std::nullopt;
    return result;
}
Vec3 stable_pole(Vec3 direction, Vec3 preferred, Vec3 fallback)
{
    const auto axis = unit(direction);
    if (!axis)
        return {0, 1, 0};
    const auto reject = [&](Vec3 v) { return unit(sub(v, scale(*axis, dot(v, *axis)))); };
    if (const auto pole = reject(preferred))
        return *pole;
    if (const auto pole = reject(fallback))
        return *pole;
    const Vec3 least_aligned = std::abs(axis->x) < .8f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
    return reject(least_aligned).value_or(Vec3{0, 0, 1});
}

std::optional<ModelTwoBoneIkResult> two_bone(const ModelTwoBoneIkInput& in)
{
    const auto start = matrix(in.start), mid = matrix(in.mid), end = matrix(in.end);
    const auto mid_axis = unit(in.mid_axis);
    if (!start || !mid || !end || !mid_axis || !finite(in.target) || !finite(in.pole) ||
        !ratio(in.weight) || !ratio(in.soften) || !std::isfinite(in.twist_angle_deg))
        return std::nullopt;
    const Vec3 a = vec(start->cols[3]), b = vec(mid->cols[3]), c = vec(end->cols[3]);
    if (!inverse(*start) || !inverse(*mid) || !unit(sub(b, a)) || !unit(sub(c, b)) ||
        !unit(sub(in.target, a)) || in.weight == 0)
        return ModelTwoBoneIkResult{};
    SimdQuaternion start_correction, mid_correction;
    bool reached = false;
    ozz::animation::IKTwoBoneJob job;
    job.start_joint = &*start;
    job.mid_joint = &*mid;
    job.end_joint = &*end;
    job.target = simd(in.target);
    job.mid_axis = simd(*mid_axis);
    job.pole_vector = simd(stable_pole(sub(in.target, a), in.pole, sub(b, a)));
    job.weight = in.weight;
    job.soften = in.soften;
    job.twist_angle = std::remainder(in.twist_angle_deg, 360.f) * radians;
    job.start_joint_correction = &start_correction;
    job.mid_joint_correction = &mid_correction;
    job.reached = &reached;
    if (!job.Run())
        return std::nullopt;
    const auto first = quaternion(start_correction), second = quaternion(mid_correction);
    if (!first || !second)
        return ModelTwoBoneIkResult{};
    return ModelTwoBoneIkResult{*first, *second, reached};
}

std::optional<ModelAimResult> aim(const ModelAimInput& in)
{
    if (!finite(in.target) || !finite(in.pole))
        return std::nullopt;
    ModelAimResult result{};
    auto accumulated = Float4x4::identity();
    for (std::size_t i = 0; i < in.joints.size(); ++i) {
        if (!in.joints[i])
            continue;
        const auto& input = *in.joints[i];
        const auto base = matrix(input.joint);
        const auto forward = unit(input.forward);
        const auto right = forward ? unit(cross(input.up, *forward)) : std::nullopt;
        if (!base || !forward || !right || !ratio(input.weight) ||
            !std::isfinite(input.max_yaw_deg) || input.max_yaw_deg < 0 || input.max_yaw_deg > 180 ||
            !std::isfinite(input.max_pitch_deg) || input.max_pitch_deg < 0 ||
            input.max_pitch_deg > 90)
            return std::nullopt;
        const Vec3 up = cross(*forward, *right);
        const auto joint = accumulated * *base;
        const auto inv = inverse(joint);
        result[i] = Quaternion{};
        if (!inv || input.weight == 0)
            continue;
        const auto direction = unit(vec(ozz::math::TransformPoint(*inv, simd(in.target))));
        if (!direction)
            continue;
        const float x = dot(*direction, *right), y = dot(*direction, up),
                    z = dot(*direction, *forward);
        const float yaw = std::clamp(std::atan2(x, z), -input.max_yaw_deg * radians,
                                     input.max_yaw_deg * radians) *
                          input.weight;
        const float pitch =
            std::clamp(std::atan2(y, std::hypot(x, z)), -input.max_pitch_deg * radians,
                       input.max_pitch_deg * radians) *
            input.weight;
        const Vec3 clamped =
            add(add(scale(*right, std::sin(yaw) * std::cos(pitch)), scale(up, std::sin(pitch))),
                scale(*forward, std::cos(yaw) * std::cos(pitch)));
        const auto target = ozz::math::TransformPoint(joint, simd(clamped));
        const Vec3 world_direction = sub(vec(target), vec(joint.cols[3]));
        SimdQuaternion correction;
        ozz::animation::IKAimJob job;
        job.joint = &joint;
        job.target = target;
        job.forward = simd(*forward);
        job.up = simd(up);
        job.pole_vector = simd(stable_pole(world_direction, in.pole,
                                           vec(ozz::math::TransformVector(joint, simd(up)))));
        job.joint_correction = &correction;
        if (!job.Run())
            return std::nullopt;
        const auto checked = quaternion(correction);
        if (!checked)
            continue;
        result[i] = *checked;
        accumulated = joint * Float4x4::FromQuaternion(correction.xyzw) * *inv * accumulated;
    }
    return result;
}
} // namespace
#endif

ModelIkEvaluator default_model_ik_evaluator()
{
#if NOVELTEA_ENABLE_OZZ_ANIMATION
    return {two_bone, aim};
#else
    return {};
#endif
}
} // namespace noveltea::core
