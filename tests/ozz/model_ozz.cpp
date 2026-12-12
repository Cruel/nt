#include "model_ozz.hpp"
#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/io/archive.h>
#include <ozz/base/io/stream.h>
#include <ozz/base/maths/soa_transform.h>
#include <algorithm>
#include <noveltea/core/prepared_model_codec.hpp>
#include <cmath>

namespace noveltea::core {
namespace {
using Bytes = std::span<const std::byte>;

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
} // namespace

bool visit_model_clip_samples(Bytes bytes, uint32_t nodes, std::span<const float> samples,
                              const std::function<bool(float, const ModelClipPose&)>& visit)
{
    auto checked = inspect_model_clip(bytes, nodes);
    if (!checked || !visit)
        return false;
    auto [masks, skeleton, animation, duration] = *checked;
    auto padded = (nodes + 3) & ~3u;
    ozz::animation::Skeleton joints;
    ozz::animation::Animation clip;
    if (!read_archive(skeleton, joints) || !read_archive(animation, clip))
        return {};
    ozz::animation::SamplingJob::Context context(joints.num_joints());
    std::vector<ozz::math::SoaTransform> output(padded / 4);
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
            return {};
        for (uint32_t i = 0; i < nodes; ++i) {
            const auto& t = output[i / 4];
            auto lane = [i](ozz::math::SimdFloat4 value) {
                float values[4];
                ozz::math::StorePtrU(value, values);
                return values[i % 4];
            };
            auto mask = std::to_integer<unsigned>(masks[i]);
            if (mask & 1)
                pose[i].position =
                    Vec3{lane(t.translation.x), lane(t.translation.y), lane(t.translation.z)};
            if (mask & 2)
                pose[i].rotation = Quaternion{lane(t.rotation.x), lane(t.rotation.y),
                                              lane(t.rotation.z), lane(t.rotation.w)};
            if (mask & 4)
                pose[i].scale = Vec3{lane(t.scale.x), lane(t.scale.y), lane(t.scale.z)};
        }
        if (!visit(seconds, pose))
            return false;
    }
    return true;
}
std::optional<ModelClipPose> sample_model_clip(Bytes bytes, uint32_t nodes, float seconds)
{
    std::optional<ModelClipPose> pose;
    if (!visit_model_clip_samples(bytes, nodes, {&seconds, 1},
                                  [&](float, const ModelClipPose& value) {
                                      pose = value;
                                      return true;
                                  }))
        return {};
    return pose;
}
} // namespace noveltea::core
