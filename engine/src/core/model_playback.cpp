#include "noveltea/core/model_playback.hpp"
#include <algorithm>
#include <cmath>

namespace noveltea::core {
namespace {
double phase(const ModelClipEntry& entry, double seconds)
{
    auto duration = entry.definition.duration;
    if (entry.request.loop == MotionTrackLoop::Once)
        return std::clamp(seconds, 0., duration);
    double period = entry.request.loop == MotionTrackLoop::PingPong ? 2 * duration : duration;
    double offset = std::fmod(seconds, period);
    if (offset < 0)
        offset += period;
    return offset == period || offset == 0 ? 0 : offset;
}
} // namespace

DiagnosticResult<ModelEntryId> ModelPlayback::play(const ModelPlaybackCatalog& catalog,
                                                   ModelClipRequest request, bool replace)
{
    using Result = DiagnosticResult<ModelEntryId>;
    if (request.clip >= catalog.clips.size() || catalog.excluded.contains(request.clip))
        return Result::failure({"model.clip_unavailable", "Unknown or excluded Model Clip."});
    const auto& incoming = catalog.clips[request.clip];
    if (request.clock > ModelClock::Ambient || request.loop > MotionTrackLoop::PingPong ||
        !std::isfinite(request.rate) || request.rate <= 0 || !std::isfinite(incoming.duration) ||
        incoming.duration <= 0 || incoming.duration > std::numeric_limits<float>::max() ||
        incoming.channels.empty() || m_last_id == UINT64_MAX)
        return Result::failure(
            {"model.invalid_playback", "Invalid Model Clip or playback policy."});
    for (auto channel : incoming.channels)
        if (channel.node >= catalog.writable.size() || !catalog.writable[channel.node])
            return Result::failure(
                {"model.locked_node", "Model Clip targets a locked Model Node."});
    std::vector<ModelEntryId> conflicts;
    for (const auto& [id, entry] : m_entries)
        if (std::ranges::any_of(incoming.channels, [&](auto channel) {
                return entry.definition.channels.contains(channel);
            })) {
            if (!replace)
                return Result::failure(
                    {"model.clip_conflict", "Model channel already has a writer."});
            conflicts.push_back(id);
        }
    for (auto id : conflicts)
        m_entries.erase(id);
    auto id = ModelEntryId::from_number(++m_last_id);
    m_entries.emplace(id, ModelClipEntry{request, 0, incoming});
    return Result::success(id);
}

bool ModelPlayback::pause(ModelEntryId id, bool paused)
{
    auto it = m_entries.find(id);
    if (it == m_entries.end())
        return false;
    it->second.request.paused = paused;
    return true;
}
bool ModelPlayback::seek(ModelEntryId id, double seconds)
{
    auto it = m_entries.find(id);
    if (it == m_entries.end() || !std::isfinite(seconds))
        return false;
    it->second.elapsed = phase(it->second, seconds);
    return true;
}
bool ModelPlayback::stop(ModelEntryId id) { return m_entries.erase(id) != 0; }

bool ModelPlayback::advance(double gameplay, double ambient)
{
    if (!std::isfinite(gameplay) || gameplay < 0 || !std::isfinite(ambient) || ambient < 0)
        return false;
    auto next = [&](const ModelClipEntry& e) {
        auto delta = e.request.clock == ModelClock::Gameplay ? gameplay : ambient;
        return e.request.paused ? e.elapsed : e.elapsed + delta * e.request.rate;
    };
    for (const auto& [id, e] : m_entries)
        if (!std::isfinite(next(e)))
            return false;
    for (auto& [id, e] : m_entries)
        e.elapsed = phase(e, next(e));
    return true;
}
void ModelPlayback::skip()
{
    for (auto& [id, e] : m_entries)
        if (e.request.loop == MotionTrackLoop::Once)
            e.elapsed = e.definition.duration;
}
std::optional<double> ModelPlayback::time(ModelEntryId id) const
{
    auto it = m_entries.find(id);
    if (it == m_entries.end())
        return {};
    const auto& e = it->second;
    return e.elapsed > e.definition.duration ? 2 * e.definition.duration - e.elapsed : e.elapsed;
}

bool ModelPlayback::override_node(const ModelPlaybackCatalog& catalog, std::uint32_t node,
                                  TransformOverride value)
{
    if (node >= catalog.writable.size() || !catalog.writable[node] || value.pivot ||
        value.billboard || !valid_stage_transform_override(value))
        return false;
    if (value == TransformOverride{})
        m_overrides.erase(node);
    else
        m_overrides.insert_or_assign(node, value);
    return true;
}

std::optional<ModelClipPose> ModelPlayback::sample(const PreparedModel& model,
                                                   const ModelClipEvaluator& evaluate) const
{
    ModelClipPose pose(model.nodes.size());
    for (const auto& [id, entry] : m_entries) {
        if (!evaluate || entry.request.clip >= model.clips.size())
            return {};
        auto values = evaluate(model.clips[entry.request.clip], model.nodes.size(),
                               static_cast<float>(*time(id)));
        if (!values || values->size() != pose.size())
            return {};
        for (auto channel : entry.definition.channels) {
            if (channel.node >= pose.size())
                return {};
            auto& out = pose[channel.node];
            const auto& value = (*values)[channel.node];
            switch (channel.property) {
            case ModelProperty::Translation:
                if (!value.position)
                    return {};
                out.position = value.position;
                break;
            case ModelProperty::Rotation:
                if (!value.rotation)
                    return {};
                out.rotation = value.rotation;
                break;
            case ModelProperty::Scale:
                if (!value.scale)
                    return {};
                out.scale = value.scale;
                break;
            }
        }
    }
    for (const auto& [node, value] : m_overrides) {
        if (node >= pose.size())
            return {};
        if (value.position)
            pose[node].position = value.position;
        if (value.rotation)
            pose[node].rotation = value.rotation;
        if (value.scale)
            pose[node].scale = value.scale;
    }
    return pose;
}
} // namespace noveltea::core
