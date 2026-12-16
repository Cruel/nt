#include "noveltea/core/model_ozz_evaluator.hpp"

#include "noveltea/core/prepared_model_codec.hpp"

#if NOVELTEA_ENABLE_OZZ_ANIMATION
#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/io/archive.h>
#include <ozz/base/io/stream.h>
#include <ozz/base/maths/soa_transform.h>
#endif

#include <algorithm>
#include <cmath>
#include <vector>

namespace noveltea::core {
namespace {
using Bytes = std::span<const std::byte>;

#if NOVELTEA_ENABLE_OZZ_ANIMATION
template<class T> bool read_archive(Bytes bytes, T& value)
{
    ozz::io::MemoryStream stream;
    if (stream.Write(bytes.data(), bytes.size()) != bytes.size() ||
        stream.Seek(0, ozz::io::Stream::kSet) != 0)
        return false;
    ozz::io::IArchive archive(&stream);
    archive >> value;
    return stream.Tell() == static_cast<int>(bytes.size());
}
#endif
} // namespace

bool visit_model_clip_samples(Bytes bytes, std::uint32_t nodes, std::span<const float> samples,
                              const std::function<bool(float, const ModelClipPose&)>& visit)
{
#if NOVELTEA_ENABLE_OZZ_ANIMATION
    auto checked = inspect_model_clip(bytes, nodes);
    if (!checked || !visit)
        return false;
    if (checked->animation.empty())
        return false;
    const auto& [masks, skeleton, animation, duration, morph_section, corrections] = *checked;
    const auto padded = (nodes + corrections.size() + 3u) & ~std::size_t{3u};
    ozz::animation::Skeleton joints;
    ozz::animation::Animation clip;
    if (!read_archive(skeleton, joints) || !read_archive(animation, clip))
        return false;
    ozz::animation::SamplingJob::Context context(joints.num_joints());
    std::vector<ozz::math::SoaTransform> output(padded / 4u);
    ozz::animation::SamplingJob job;
    job.animation = &clip;
    job.context = &context;
    ModelClipPose pose(nodes);
    for (float seconds : samples) {
        if (!std::isfinite(seconds))
            return false;
        job.ratio = std::clamp(seconds, 0.f, duration) / duration;
        job.output = ozz::make_span(output);
        if (!job.Run())
            return false;
        const auto lane = [](ozz::math::SimdFloat4 value, std::size_t i) {
            float values[4];
            ozz::math::StorePtrU(value, values);
            return values[i % 4u];
        };
        for (std::uint32_t i = 0; i < nodes; ++i) {
            pose[i] = {};
            const auto& t = output[i / 4u];
            const auto mask = std::to_integer<unsigned>(masks[i]);
            if (mask & 1u)
                pose[i].position = Vec3{lane(t.translation.x, i), lane(t.translation.y, i),
                                        lane(t.translation.z, i)};
            if (mask & 2u)
                pose[i].rotation = Quaternion{lane(t.rotation.x, i), lane(t.rotation.y, i),
                                              lane(t.rotation.z, i), lane(t.rotation.w, i)};
            if (mask & 4u)
                pose[i].scale = Vec3{lane(t.scale.x, i), lane(t.scale.y, i), lane(t.scale.z, i)};
        }
        for (std::size_t i = 0; i < corrections.size(); ++i) {
            const auto& correction = corrections[i];
            const auto track = nodes + i;
            const auto& t = output[track / 4u];
            auto& node = pose[correction.node];
            if (correction.mask & 1u) {
                node.position->x += lane(t.translation.x, track);
                node.position->y += lane(t.translation.y, track);
                node.position->z += lane(t.translation.z, track);
            }
            if (correction.mask & 4u) {
                node.scale->x += lane(t.scale.x, track);
                node.scale->y += lane(t.scale.y, track);
                node.scale->z += lane(t.scale.z, track);
            }
        }
        if (!visit(seconds, pose))
            return false;
    }
    return true;
#else
    (void)bytes;
    (void)nodes;
    (void)samples;
    (void)visit;
    return false;
#endif
}

std::optional<ModelClipPose> sample_model_clip(Bytes bytes, std::uint32_t nodes, float seconds)
{
    std::optional<ModelClipPose> pose;
    if (!visit_model_clip_samples(bytes, nodes, {&seconds, 1},
                                  [&](float, const ModelClipPose& value) {
                                      pose = value;
                                      return true;
                                  }))
        return std::nullopt;
    return pose;
}

ModelClipEvaluator default_model_clip_evaluator()
{
#if NOVELTEA_ENABLE_OZZ_ANIMATION
    return [](Bytes bytes, std::uint32_t nodes, float seconds) {
        return sample_model_clip(bytes, nodes, seconds);
    };
#else
    return {};
#endif
}

} // namespace noveltea::core
