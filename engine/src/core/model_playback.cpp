#include "noveltea/core/model_playback.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace noveltea::core {
namespace {
double period_of(const ModelClipEntry& entry)
{
    const auto duration = entry.definition.duration;
    return entry.request.loop == MotionTrackLoop::PingPong ? 2.0 * duration : duration;
}

double phase(const ModelClipEntry& entry, double seconds)
{
    auto duration = entry.definition.duration;
    if (entry.request.loop == MotionTrackLoop::Once)
        return std::clamp(seconds, 0., duration);
    double period = period_of(entry);
    double offset = std::fmod(seconds, period);
    if (offset < 0)
        offset += period;
    return offset == period || offset == 0 ? 0 : offset;
}

Quaternion multiply_unit_quaternion(Quaternion a, Quaternion b)
{
    Quaternion q{
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
    const double norm =
        std::sqrt(double(q.x) * q.x + double(q.y) * q.y + double(q.z) * q.z + double(q.w) * q.w);
    if (norm > 0.0) {
        q.x = static_cast<float>(q.x / norm);
        q.y = static_cast<float>(q.y / norm);
        q.z = static_cast<float>(q.z / norm);
        q.w = static_cast<float>(q.w / norm);
    }
    return q;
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
        !std::isfinite(request.rate) || request.rate <= 0 || request.rate > 64.0 ||
        !std::isfinite(incoming.duration) || incoming.duration <= 0 ||
        incoming.duration > std::numeric_limits<float>::max() || incoming.channels.empty() ||
        m_last_id == UINT64_MAX)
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

bool ModelPlayback::clear_clips() noexcept
{
    const bool had = !m_entries.empty();
    m_entries.clear();
    return had;
}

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
bool ModelPlayback::skip()
{
    bool changed = false;
    for (auto& [id, e] : m_entries)
        if (e.request.loop == MotionTrackLoop::Once && e.elapsed != e.definition.duration) {
            e.elapsed = e.definition.duration;
            changed = true;
        }
    return changed;
}
std::optional<double> ModelPlayback::time(ModelEntryId id) const
{
    auto it = m_entries.find(id);
    if (it == m_entries.end())
        return {};
    const auto& e = it->second;
    return e.elapsed > e.definition.duration ? 2 * e.definition.duration - e.elapsed : e.elapsed;
}

std::optional<ModelEntryId> ModelPlayback::find_clip(std::uint32_t clip) const noexcept
{
    for (const auto& [id, entry] : m_entries)
        if (entry.request.clip == clip)
            return id;
    return std::nullopt;
}

bool ModelPlayback::override_node(const ModelPlaybackCatalog& catalog, std::uint32_t node,
                                  TransformOverride value, bool additive)
{
    if (node >= catalog.writable.size() || !catalog.writable[node] || value.pivot ||
        value.billboard || !valid_stage_transform_override(value))
        return false;
    if (value == TransformOverride{})
        m_overrides.erase(node);
    else
        m_overrides.insert_or_assign(node, ModelNodeOverride{value, additive});
    return true;
}

SavedModelPlayback ModelPlayback::save_snapshot() const
{
    SavedModelPlayback saved;
    saved.last_id = m_last_id;
    saved.entries.reserve(m_entries.size());
    for (const auto& [id, entry] : m_entries)
        saved.entries.push_back(
            SavedModelClipEntry{id, entry.request, entry.elapsed, entry.definition});
    saved.overrides = m_overrides;
    return saved;
}

DiagnosticResult<ModelPlayback> ModelPlayback::restore(const SavedModelPlayback& saved)
{
    using Result = DiagnosticResult<ModelPlayback>;
    const auto invalid = [](const char* message) {
        return Result::failure({"model.invalid_saved_playback", message});
    };
    ModelPlayback restored;
    restored.m_last_id = saved.last_id;
    std::set<ModelChannel> owned_channels;
    std::uint64_t previous_id = 0;
    for (const auto& item : saved.entries) {
        const auto id_num = item.id.number();
        if (id_num == 0 || id_num <= previous_id || id_num > saved.last_id)
            return invalid("Invalid saved Model Clip entry identity.");
        previous_id = id_num;
        const auto& def = item.definition;
        if (item.request.clock > ModelClock::Ambient ||
            item.request.loop > MotionTrackLoop::PingPong || !std::isfinite(item.request.rate) ||
            item.request.rate <= 0 || item.request.rate > 64.0 || !std::isfinite(def.duration) ||
            def.duration <= 0 || def.duration > std::numeric_limits<float>::max() ||
            item.request.clip >= model_limits::clips || def.channels.empty() ||
            def.channels.size() > model_limits::scene_nodes * 3u)
            return invalid("Saved Model Clip policy is invalid.");
        ModelClipEntry entry{item.request, item.elapsed, def};
        const double max_elapsed = period_of(entry);
        if (!std::isfinite(item.elapsed) || item.elapsed < 0.0 ||
            (item.request.loop == MotionTrackLoop::Once ? item.elapsed > max_elapsed
                                                        : item.elapsed >= max_elapsed))
            return invalid("Saved Model Clip elapsed time is out of range.");
        for (const auto channel : def.channels)
            if (channel.node >= model_limits::scene_nodes ||
                channel.property > ModelProperty::Scale || !owned_channels.insert(channel).second)
                return invalid("Saved Model Clips have invalid or overlapping channels.");
        restored.m_entries.emplace(item.id, std::move(entry));
    }
    for (const auto& [node, override_entry] : saved.overrides) {
        if (node >= model_limits::scene_nodes || override_entry.transform == TransformOverride{} ||
            override_entry.transform.pivot || override_entry.transform.billboard ||
            !valid_stage_transform_override(override_entry.transform))
            return invalid("Saved Model Node override is invalid.");
        restored.m_overrides.emplace(node, override_entry);
    }
    return Result::success(std::move(restored));
}

DiagnosticResult<void> ModelPlayback::validate(const ModelPlaybackCatalog& catalog) const
{
    using Result = DiagnosticResult<void>;
    for (const auto& [id, entry] : m_entries) {
        if (entry.request.clip >= catalog.clips.size() ||
            catalog.excluded.contains(entry.request.clip))
            return Result::failure(
                {"model.clip_unavailable", "Saved Model Clip is unknown or excluded."});
        if (!(entry.definition == catalog.clips[entry.request.clip]))
            return Result::failure(
                {"model.stale_playback", "Saved Model Clip no longer matches the Model."});
        for (const auto channel : entry.definition.channels)
            if (channel.node >= catalog.writable.size() || !catalog.writable[channel.node])
                return Result::failure(
                    {"model.locked_node", "Saved Model Clip targets a locked Model Node."});
    }
    for (const auto& [node, entry] : m_overrides)
        if (node >= catalog.writable.size() || !catalog.writable[node])
            return Result::failure(
                {"model.locked_node", "Saved Model Node override targets a locked node."});
    return Result::success();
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
    for (const auto& [node, entry] : m_overrides) {
        if (node >= pose.size())
            return {};
        const auto& value = entry.transform;
        if (!entry.additive) {
            if (value.position)
                pose[node].position = value.position;
            if (value.rotation)
                pose[node].rotation = value.rotation;
            if (value.scale)
                pose[node].scale = value.scale;
        } else {
            const auto rest = decompose_model_rest_matrix(model.nodes[node].local);
            if (!rest)
                return {};
            if (value.position) {
                const auto base = pose[node].position.value_or(rest->position);
                pose[node].position = Vec3{base.x + value.position->x, base.y + value.position->y,
                                           base.z + value.position->z};
            }
            if (value.rotation) {
                const auto base = pose[node].rotation.value_or(rest->rotation);
                pose[node].rotation = multiply_unit_quaternion(base, *value.rotation);
            }
            if (value.scale) {
                const auto base = pose[node].scale.value_or(rest->scale);
                pose[node].scale =
                    Vec3{base.x * value.scale->x, base.y * value.scale->y, base.z * value.scale->z};
            }
        }
    }
    return pose;
}
} // namespace noveltea::core
