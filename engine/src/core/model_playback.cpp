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

} // namespace

std::optional<std::set<std::uint32_t>> model_tracking_ancestry(const ModelPlaybackCatalog& catalog,
                                                               std::uint32_t node)
{
    if (!catalog.parents || catalog.parents->size() != catalog.writable.size())
        return std::nullopt;
    std::set<std::uint32_t> ancestry;
    while (true) {
        if (node >= catalog.parents->size() || !ancestry.insert(node).second)
            return std::nullopt;
        const auto parent = (*catalog.parents)[node];
        if (!parent)
            return ancestry;
        node = *parent;
    }
}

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
        else if (request.clock == ModelClock::Ambient &&
                 catalog.gameplay_tracked_ancestors.contains(channel.node))
            return Result::failure({"model.ambient_tracked_region",
                                    "Ambient Model Clip targets gameplay-tracked ancestry."});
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

bool ModelPlayback::commit_node_motion(const ModelPlaybackCatalog& catalog, std::uint32_t node,
                                       const TransformOverride& sample, bool additive)
{
    if (node >= catalog.writable.size() || !catalog.writable[node] || sample.pivot ||
        sample.billboard || !valid_stage_transform_override(sample))
        return false;
    if (sample == TransformOverride{})
        return true;
    ModelNodeOverride result;
    if (const auto found = m_overrides.find(node); found != m_overrides.end())
        result = found->second;
    if (result.additive) {
        result.additive_delta = result.transform;
        result.transform = {};
        result.additive = false;
    }
    auto& replacement = result.transform;
    auto& delta = result.additive_delta;
    if (additive) {
        // Compose additive samples onto the existing policy per channel.
        // Quaternion multiplication and signed scale use the same evaluator
        // as a live Model Node, avoiding a distinct commit math convention.
        const auto composed_replace = evaluate_transform({}, replacement, {}, {}, sample, {});
        const auto composed_delta = evaluate_transform({}, delta, {}, {}, sample, {});
        if (!composed_replace || !composed_delta)
            return false;
        if (sample.position) {
            if (replacement.position) {
                replacement.position = composed_replace->local.position;
                delta.position.reset();
            } else
                delta.position = composed_delta->local.position;
        }
        if (sample.rotation) {
            if (replacement.rotation) {
                replacement.rotation = composed_replace->local.rotation;
                delta.rotation.reset();
            } else
                delta.rotation = composed_delta->local.rotation;
        }
        if (sample.scale) {
            if (replacement.scale) {
                replacement.scale = composed_replace->local.scale;
                delta.scale.reset();
            } else
                delta.scale = composed_delta->local.scale;
        }
    } else {
        if (sample.position) {
            replacement.position = sample.position;
            delta.position.reset();
        }
        if (sample.rotation) {
            replacement.rotation = sample.rotation;
            delta.rotation.reset();
        }
        if (sample.scale) {
            replacement.scale = sample.scale;
            delta.scale.reset();
        }
    }
    if (replacement == TransformOverride{}) {
        result.transform = delta;
        result.additive = true;
        result.additive_delta = {};
    }
    m_overrides.insert_or_assign(node, std::move(result));
    return true;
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
        const auto& delta = override_entry.additive_delta;
        if (node >= model_limits::scene_nodes || override_entry.transform == TransformOverride{} ||
            override_entry.transform.pivot || override_entry.transform.billboard ||
            !valid_stage_transform_override(override_entry.transform) || delta.pivot ||
            delta.billboard || !valid_stage_transform_override(delta) ||
            (override_entry.additive && delta != TransformOverride{}) ||
            (override_entry.transform.position && delta.position) ||
            (override_entry.transform.rotation && delta.rotation) ||
            (override_entry.transform.scale && delta.scale))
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
            else if (entry.request.clock == ModelClock::Ambient &&
                     catalog.gameplay_tracked_ancestors.contains(channel.node))
                return Result::failure(
                    {"model.ambient_tracked_region",
                     "Saved ambient Model Clip targets gameplay-tracked ancestry."});
    }
    for (const auto& [node, entry] : m_overrides)
        if (node >= catalog.writable.size() || !catalog.writable[node])
            return Result::failure(
                {"model.locked_node", "Saved Model Node override targets a locked node."});
    return Result::success();
}

std::optional<ModelClipPose> ModelPlayback::sample_clips(const PreparedModel& model,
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
    return pose;
}
} // namespace noveltea::core
