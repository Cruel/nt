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
#include <list>
#include <memory>
#include <mutex>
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
class ClipSampler {
public:
    bool prepare(Bytes bytes, std::uint32_t nodes)
    {
        auto checked = inspect_model_clip(bytes, nodes);
        if (!checked || checked->animation.empty())
            return false;
        const auto& [masks, skeleton, animation, duration, morph_section, corrections] = *checked;
        ozz::animation::Skeleton joints;
        if (!read_archive(skeleton, joints) || !read_archive(animation, m_clip))
            return false;
        m_nodes = nodes;
        m_masks.assign(masks.begin(), masks.end());
        m_duration = duration;
        m_corrections = corrections;
        m_context.Resize(joints.num_joints());
        m_output.resize((nodes + corrections.size() + 3u) / 4u);
        return true;
    }

    [[nodiscard]] std::size_t retained_bytes() const noexcept
    {
        // Animation::size() includes the decoded Ozz archive. Context has three
        // interpolation buffers and three key-index caches per aligned track;
        // reserve a conservative 512 bytes per track for those allocations and
        // their alignment rather than treating compressed archive bytes as RAM.
        const auto tracks = static_cast<std::size_t>(m_context.max_tracks());
        return m_clip.size() + m_masks.capacity() +
               m_corrections.capacity() * sizeof(ModelClipCorrection) +
               m_output.capacity() * sizeof(ozz::math::SoaTransform) + tracks * 512;
    }

    std::optional<ModelClipPose> sample(float seconds)
    {
        if (!std::isfinite(seconds))
            return std::nullopt;
        ozz::animation::SamplingJob job;
        job.animation = &m_clip;
        job.context = &m_context;
        job.ratio = std::clamp(seconds, 0.f, m_duration) / m_duration;
        job.output = ozz::make_span(m_output);
        if (!job.Run())
            return std::nullopt;
        const auto nodes = m_nodes;
        const auto& masks = m_masks;
        const auto& corrections = m_corrections;
        const auto& output = m_output;
        ModelClipPose pose(nodes);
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
        return pose;
    }

private:
    std::uint32_t m_nodes = 0;
    float m_duration = 0;
    std::vector<std::byte> m_masks;
    std::vector<ModelClipCorrection> m_corrections;
    ozz::animation::Animation m_clip;
    ozz::animation::SamplingJob::Context m_context;
    std::vector<ozz::math::SoaTransform> m_output;
};

// Copyable evaluator instances share this bounded, content-checked cache.
// No pointer identity survives an asset replacement, and there is no global
// cache that can hold model archives after a Stage or Project is retired.
class ClipSamplerCache {
public:
    std::optional<ModelClipPose> sample(Bytes bytes, std::uint32_t nodes, float seconds)
    {
        std::lock_guard lock(m_mutex);
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            if (it->nodes == nodes && std::ranges::equal(it->bytes, bytes)) {
                m_entries.splice(m_entries.begin(), m_entries, it);
                return m_entries.front().sampler->sample(seconds);
            }
        }
        constexpr std::size_t byte_limit = 8 * 1024 * 1024;
        constexpr std::size_t entry_limit = 8;
        // Prepare before eviction: malformed clips must not flush useful cache
        // entries. Oversized decoded clips are sampled but never retained.
        auto sampler = std::make_unique<ClipSampler>();
        if (!sampler->prepare(bytes, nodes))
            return std::nullopt;
        const auto weight = bytes.size() + sampler->retained_bytes();
        if (weight > byte_limit)
            return sampler->sample(seconds);
        while (!m_entries.empty() &&
               (m_entries.size() >= entry_limit || m_bytes + weight > byte_limit)) {
            m_bytes -= m_entries.back().weight;
            m_entries.pop_back();
        }
        m_entries.emplace_front();
        auto& entry = m_entries.front();
        entry.sampler = std::move(sampler);
        entry.nodes = nodes;
        entry.bytes.assign(bytes.begin(), bytes.end());
        entry.weight = weight;
        m_bytes += weight;
        return entry.sampler->sample(seconds);
    }

private:
    struct Entry {
        std::uint32_t nodes = 0;
        std::vector<std::byte> bytes;
        std::unique_ptr<ClipSampler> sampler;
        std::size_t weight = 0;
    };
    std::mutex m_mutex;
    std::list<Entry> m_entries;
    std::size_t m_bytes = 0;
};
#endif
} // namespace

bool visit_model_clip_samples(Bytes bytes, std::uint32_t nodes, std::span<const float> samples,
                              const std::function<bool(float, const ModelClipPose&)>& visit)
{
#if NOVELTEA_ENABLE_OZZ_ANIMATION
    ClipSampler sampler;
    if (!visit || !sampler.prepare(bytes, nodes))
        return false;
    for (float seconds : samples) {
        auto pose = sampler.sample(seconds);
        if (!pose || !visit(seconds, *pose))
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
    auto cache = std::make_shared<ClipSamplerCache>();
    return [cache = std::move(cache)](Bytes bytes, std::uint32_t nodes, float seconds) {
        return cache->sample(bytes, nodes, seconds);
    };
#else
    return {};
#endif
}

} // namespace noveltea::core
