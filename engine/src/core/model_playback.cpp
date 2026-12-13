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

bool valid_layer_settings(const ModelLayerSettings& settings)
{
    return settings.mode <= ModelLayerMode::Additive && std::isfinite(settings.weight) &&
           settings.weight >= 0 && settings.weight <= 1 && settings.mask.size() <= 512 &&
           std::ranges::all_of(settings.mask,
                               [](auto node) { return node < model_limits::scene_nodes; });
}

bool valid_layer_mask(const ModelPlaybackCatalog& catalog, const ModelLayerSettings& settings)
{
    return std::ranges::all_of(settings.mask, [&](auto node) {
        return node < catalog.writable.size() && catalog.writable[node];
    });
}

std::optional<std::set<std::uint32_t>> expand_mask(const PreparedModel& model,
                                                   const ModelLayerSettings& settings)
{
    auto included = settings.mask;
    std::vector<std::uint32_t> pending(included.begin(), included.end());
    while (!pending.empty()) {
        const auto node = pending.back();
        pending.pop_back();
        if (node >= model.nodes.size())
            return std::nullopt;
        for (auto child : model.nodes[node].children)
            if (included.insert(child).second)
                pending.push_back(child);
    }
    return included;
}

bool valid_morph_channel(ModelMorphChannel channel)
{
    return channel.mesh < model_limits::scene_nodes && channel.target < 64;
}

bool valid_morph_weight(double weight)
{
    return std::isfinite(weight) && weight >= -4.0 && weight <= 4.0;
}

Vec3 lerp_vector(Vec3 a, Vec3 b, float t)
{
    return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t)};
}

Quaternion multiply_rotation(Quaternion a, Quaternion b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

// The rest-relative delta uses the same local rotation and scale convention as Motion Tracks.
bool blend_channel(TransformOverride& out, const TransformOverride& value,
                   const PreparedModelNode& node, ModelProperty property,
                   const ModelLayerSettings& settings)
{
    const auto weight = static_cast<float>(settings.weight);
    const bool additive = settings.mode == ModelLayerMode::Additive;
    if (weight == 1 && !additive) {
        switch (property) {
        case ModelProperty::Translation:
            out.position = value.position;
            return out.position.has_value();
        case ModelProperty::Rotation:
            out.rotation = value.rotation;
            return out.rotation.has_value();
        case ModelProperty::Scale:
            out.scale = value.scale;
            return out.scale.has_value();
        }
    }
    const auto rest = node.rest_trs ? node.rest_trs : decompose_model_rest_matrix(node.local);
    if (!rest)
        return false;
    switch (property) {
    case ModelProperty::Translation: {
        if (!value.position)
            return false;
        if (weight == 0)
            return true;
        const auto base = out.position.value_or(rest->position);
        const auto target = *value.position;
        out.position = additive ? Vec3{base.x + (target.x - rest->position.x) * weight,
                                       base.y + (target.y - rest->position.y) * weight,
                                       base.z + (target.z - rest->position.z) * weight}
                                : lerp_vector(base, target, weight);
        return true;
    }
    case ModelProperty::Rotation: {
        if (!value.rotation)
            return false;
        if (weight == 0)
            return true;
        const auto base = out.rotation.value_or(rest->rotation);
        if (additive) {
            const auto r = rest->rotation;
            const auto inverse = Quaternion{-r.x, -r.y, -r.z, r.w};
            const auto delta = multiply_rotation(inverse, *value.rotation);
            out.rotation = multiply_rotation(base, slerp({}, delta, weight));
        } else
            out.rotation = slerp(base, *value.rotation, weight);
        return true;
    }
    case ModelProperty::Scale: {
        if (!value.scale)
            return false;
        if (weight == 0)
            return true;
        const auto base = out.scale.value_or(rest->scale);
        const auto target = *value.scale;
        if (additive) {
            if (rest->scale.x == 0 || rest->scale.y == 0 || rest->scale.z == 0)
                return false;
            out.scale = Vec3{base.x * std::lerp(1.0f, target.x / rest->scale.x, weight),
                             base.y * std::lerp(1.0f, target.y / rest->scale.y, weight),
                             base.z * std::lerp(1.0f, target.z / rest->scale.z, weight)};
        } else
            out.scale = lerp_vector(base, target, weight);
        return true;
    }
    }
    return false;
}

} // namespace

bool valid_model_morph_track(const ModelMorphTrack& track)
{
    if (!valid_morph_channel({track.mesh, track.target}) ||
        track.interpolation > ModelMorphInterpolation::CubicSpline || track.keys.empty() ||
        track.keys.size() > 16384)
        return false;
    float previous = -1.0f;
    for (const auto& key : track.keys) {
        if (!std::isfinite(key.time) || key.time < 0 || key.time <= previous ||
            !std::isfinite(key.value) || !std::isfinite(key.in_tangent) ||
            !std::isfinite(key.out_tangent))
            return false;
        previous = key.time;
    }
    return true;
}

std::optional<float> sample_model_morph_track(const ModelMorphTrack& track, float time)
{
    if (track.keys.empty() || !std::isfinite(time) ||
        track.interpolation > ModelMorphInterpolation::CubicSpline)
        return std::nullopt;
    if (time <= track.keys.front().time)
        return track.keys.front().value;
    if (time >= track.keys.back().time)
        return track.keys.back().value;
    const auto next = std::ranges::upper_bound(track.keys, time, {}, &ModelMorphKeyframe::time);
    const auto& a = *(next - 1);
    const auto& b = *next;
    if (track.interpolation == ModelMorphInterpolation::Step)
        return a.value;
    const double duration = static_cast<double>(b.time) - a.time;
    const double t = (static_cast<double>(time) - a.time) / duration;
    if (track.interpolation == ModelMorphInterpolation::Linear)
        return static_cast<float>(
            std::lerp(static_cast<double>(a.value), static_cast<double>(b.value), t));
    const double t2 = t * t, t3 = t2 * t;
    const double result = (2 * t3 - 3 * t2 + 1) * a.value +
                          (t3 - 2 * t2 + t) * duration * a.out_tangent +
                          (-2 * t3 + 3 * t2) * b.value + (t3 - t2) * duration * b.in_tangent;
    if (!std::isfinite(result) || std::abs(result) > std::numeric_limits<float>::max())
        return std::nullopt;
    return static_cast<float>(result);
}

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
    if (request.layer >= model_layer_count || request.clock > ModelClock::Ambient ||
        request.loop > MotionTrackLoop::PingPong || !std::isfinite(request.rate) ||
        request.rate <= 0 || request.rate > 64.0 || !std::isfinite(incoming.duration) ||
        incoming.duration <= 0 || incoming.duration > std::numeric_limits<float>::max() ||
        (incoming.channels.empty() && incoming.morph_channels.empty()) || m_last_id == UINT64_MAX)
        return Result::failure(
            {"model.invalid_playback", "Invalid Model Clip or playback policy."});
    if (request.layer_settings && (!valid_layer_settings(*request.layer_settings) ||
                                   !valid_layer_mask(catalog, *request.layer_settings)))
        return Result::failure({"model.invalid_layer", "Invalid Model layer policy or mask."});
    for (auto channel : incoming.channels)
        if (channel.node >= catalog.writable.size() || !catalog.writable[channel.node])
            return Result::failure(
                {"model.locked_node", "Model Clip targets a locked Model Node."});
        else if (request.clock == ModelClock::Ambient &&
                 catalog.gameplay_tracked_ancestors.contains(channel.node))
            return Result::failure({"model.ambient_tracked_region",
                                    "Ambient Model Clip targets gameplay-tracked ancestry."});
    for (auto channel : incoming.morph_channels)
        if (!valid_morph_channel(channel) || !catalog.morph_channels.contains(channel))
            return Result::failure({"model.morph_unavailable", "Unknown Model morph target."});
    std::vector<ModelEntryId> conflicts;
    for (const auto& [id, entry] : m_entries)
        if (entry.request.layer == request.layer &&
            (request.layer != 0 ||
             std::ranges::any_of(
                 incoming.channels,
                 [&](auto channel) { return entry.definition.channels.contains(channel); }) ||
             std::ranges::any_of(incoming.morph_channels, [&](auto channel) {
                 return entry.definition.morph_channels.contains(channel);
             }))) {
            if (!replace)
                return Result::failure(
                    {"model.clip_conflict", "Model channel already has a writer."});
            conflicts.push_back(id);
        }
    for (auto id : conflicts)
        m_entries.erase(id);
    if (request.layer_settings) {
        if (*request.layer_settings == ModelLayerSettings{})
            m_layers.erase(request.layer);
        else
            m_layers.insert_or_assign(request.layer, *request.layer_settings);
        request.layer_settings.reset();
    }
    auto id = ModelEntryId::from_number(++m_last_id);
    m_entries.emplace(id, ModelClipEntry{request, 0, incoming});
    return Result::success(id);
}

bool ModelPlayback::set_layer(const ModelPlaybackCatalog& catalog, std::uint8_t layer,
                              ModelLayerSettings settings)
{
    if (layer >= model_layer_count || !valid_layer_settings(settings) ||
        !valid_layer_mask(catalog, settings))
        return false;
    if (settings == ModelLayerSettings{})
        m_layers.erase(layer);
    else
        m_layers.insert_or_assign(layer, std::move(settings));
    return true;
}

bool ModelPlayback::set_morph_weight(const ModelPlaybackCatalog& catalog, std::string target,
                                     std::optional<double> weight)
{
    const auto found = catalog.morph_keys.find(target);
    if (target.empty() || found == catalog.morph_keys.end() || found->second.empty() ||
        !std::ranges::all_of(
            found->second,
            [&](auto channel) { return catalog.morph_channels.contains(channel); }) ||
        (weight && !valid_morph_weight(*weight)))
        return false;
    if (weight)
        m_morph_weights.insert_or_assign(std::move(target), *weight);
    else
        m_morph_weights.erase(target);
    return true;
}

bool ModelPlayback::set_node_visibility(const ModelPlaybackCatalog& catalog, std::uint32_t node,
                                        std::optional<bool> visible)
{
    if (node >= catalog.writable.size() || !catalog.writable[node])
        return false;
    if (visible)
        m_node_visibility.insert_or_assign(node, *visible);
    else
        m_node_visibility.erase(node);
    return true;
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

std::optional<ModelEntryId> ModelPlayback::find_clip(std::uint32_t clip,
                                                     std::uint8_t layer) const noexcept
{
    for (const auto& [id, entry] : m_entries)
        if (entry.request.clip == clip && entry.request.layer == layer)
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
    saved.layers = m_layers;
    saved.morph_weights = m_morph_weights;
    saved.node_visibility = m_node_visibility;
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
    std::set<ModelMorphChannel> owned_morph_channels;
    std::set<std::uint8_t> occupied_layers;
    for (const auto& [layer, settings] : saved.layers) {
        if (layer >= model_layer_count || !valid_layer_settings(settings) ||
            settings == ModelLayerSettings{})
            return invalid("Invalid saved Model layer settings.");
        restored.m_layers.emplace(layer, settings);
    }
    std::uint64_t previous_id = 0;
    for (const auto& item : saved.entries) {
        const auto id_num = item.id.number();
        if (id_num == 0 || id_num <= previous_id || id_num > saved.last_id)
            return invalid("Invalid saved Model Clip entry identity.");
        previous_id = id_num;
        const auto& def = item.definition;
        if (item.request.layer >= model_layer_count || item.request.layer_settings ||
            (item.request.layer != 0 && !occupied_layers.insert(item.request.layer).second) ||
            item.request.clock > ModelClock::Ambient ||
            item.request.loop > MotionTrackLoop::PingPong || !std::isfinite(item.request.rate) ||
            item.request.rate <= 0 || item.request.rate > 64.0 || !std::isfinite(def.duration) ||
            def.duration <= 0 || def.duration > std::numeric_limits<float>::max() ||
            item.request.clip >= model_limits::clips ||
            (def.channels.empty() && def.morph_channels.empty()) ||
            def.channels.size() > model_limits::scene_nodes * 3u ||
            def.morph_channels.size() > model_limits::scene_nodes * 64u)
            return invalid("Saved Model Clip policy is invalid.");
        ModelClipEntry entry{item.request, item.elapsed, def};
        const double max_elapsed = period_of(entry);
        if (!std::isfinite(item.elapsed) || item.elapsed < 0.0 ||
            (item.request.loop == MotionTrackLoop::Once ? item.elapsed > max_elapsed
                                                        : item.elapsed >= max_elapsed))
            return invalid("Saved Model Clip elapsed time is out of range.");
        for (const auto channel : def.channels)
            if (channel.node >= model_limits::scene_nodes ||
                channel.property > ModelProperty::Scale ||
                (item.request.layer == 0 && !owned_channels.insert(channel).second))
                return invalid("Saved Model Clips have invalid or overlapping channels.");
        for (const auto channel : def.morph_channels)
            if (!valid_morph_channel(channel) ||
                (item.request.layer == 0 && !owned_morph_channels.insert(channel).second))
                return invalid("Saved Model Clips have invalid or overlapping morph channels.");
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
    for (const auto& [target, weight] : saved.morph_weights) {
        if (target.empty() || !valid_morph_weight(weight))
            return invalid("Invalid saved Model morph override.");
        restored.m_morph_weights.emplace(target, weight);
    }
    for (const auto& [node, visible] : saved.node_visibility) {
        if (node >= model_limits::scene_nodes)
            return invalid("Invalid saved Model visibility override.");
        restored.m_node_visibility.emplace(node, visible);
    }
    return Result::success(std::move(restored));
}

DiagnosticResult<void> ModelPlayback::validate(const ModelPlaybackCatalog& catalog) const
{
    using Result = DiagnosticResult<void>;
    for (const auto& [layer, settings] : m_layers)
        if (!valid_layer_mask(catalog, settings))
            return Result::failure({"model.locked_node", "Saved Model layer has an invalid mask."});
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
        for (const auto channel : entry.definition.morph_channels)
            if (!catalog.morph_channels.contains(channel))
                return Result::failure(
                    {"model.morph_unavailable", "Saved Model morph target is unavailable."});
    }
    for (const auto& [node, entry] : m_overrides)
        if (node >= catalog.writable.size() || !catalog.writable[node])
            return Result::failure(
                {"model.locked_node", "Saved Model Node override targets a locked node."});
    for (const auto& [target, weight] : m_morph_weights) {
        const auto found = catalog.morph_keys.find(target);
        if (found == catalog.morph_keys.end() || found->second.empty() ||
            !std::ranges::all_of(found->second, [&](auto channel) {
                return catalog.morph_channels.contains(channel);
            }))
            return Result::failure(
                {"model.morph_unavailable", "Saved Model morph binding is unavailable."});
    }
    for (const auto& [node, visible] : m_node_visibility)
        if (node >= catalog.writable.size() || !catalog.writable[node])
            return Result::failure(
                {"model.locked_node", "Saved Model visibility targets a locked node."});
    return Result::success();
}

std::optional<ModelClipPose> ModelPlayback::sample_clips(const PreparedModel& model,
                                                         const ModelClipEvaluator& evaluate) const
{
    ModelClipPose pose(model.nodes.size());
    for (std::uint8_t layer = 0; layer < model_layer_count; ++layer) {
        auto blended = compose_clip_layer(model, evaluate, layer, std::move(pose));
        if (!blended)
            return std::nullopt;
        pose = std::move(*blended);
    }
    return pose;
}

std::optional<ModelClipPose> ModelPlayback::compose_clip_layer(const PreparedModel& model,
                                                               const ModelClipEvaluator& evaluate,
                                                               std::uint8_t layer,
                                                               ModelClipPose pose) const
{
    if (layer >= model_layer_count || pose.size() != model.nodes.size())
        return std::nullopt;
    const auto found = m_layers.find(layer);
    const auto settings = found == m_layers.end() ? ModelLayerSettings{} : found->second;
    const auto included = expand_mask(model, settings);
    if (!included)
        return std::nullopt;
    for (const auto& [id, entry] : m_entries) {
        if (entry.request.layer != layer)
            continue;
        if (entry.definition.channels.empty())
            continue;
        if (!evaluate || entry.request.clip >= model.clips.size())
            return {};
        auto values = evaluate(model.clips[entry.request.clip], model.nodes.size(),
                               static_cast<float>(*time(id)));
        if (!values || values->size() != pose.size())
            return {};
        for (auto channel : entry.definition.channels) {
            if (channel.node >= pose.size())
                return {};
            if (!settings.mask.empty() && !included->contains(channel.node))
                continue;
            if (!blend_channel(pose[channel.node], (*values)[channel.node],
                               model.nodes[channel.node], channel.property, settings))
                return {};
        }
    }
    return pose;
}

std::optional<ModelMorphPose> ModelPlayback::compose_morph_layer(
    const PreparedModel& model, std::span<const std::vector<ModelMorphTrack>> tracks,
    const ModelMorphPose& defaults, std::uint8_t layer, ModelMorphPose pose) const
{
    if (layer >= model_layer_count)
        return std::nullopt;
    const auto found = m_layers.find(layer);
    const auto settings = found == m_layers.end() ? ModelLayerSettings{} : found->second;
    const auto included = expand_mask(model, settings);
    if (!included)
        return std::nullopt;
    std::set<std::uint32_t> masked_meshes;
    for (const auto node : *included)
        if (model.nodes[node].mesh)
            masked_meshes.insert(*model.nodes[node].mesh);
    for (const auto& [id, entry] : m_entries) {
        if (entry.request.layer != layer || entry.definition.morph_channels.empty())
            continue;
        if (entry.request.clip >= tracks.size())
            return std::nullopt;
        std::set<ModelMorphChannel> sampled;
        for (const auto& track : tracks[entry.request.clip]) {
            const ModelMorphChannel channel{track.mesh, track.target};
            if (!entry.definition.morph_channels.contains(channel) ||
                !sampled.insert(channel).second)
                return std::nullopt;
            if (!settings.mask.empty() && !masked_meshes.contains(channel.mesh))
                continue;
            const auto rest = defaults.find(channel);
            const auto value = sample_model_morph_track(track, static_cast<float>(*time(id)));
            if (rest == defaults.end() || !std::isfinite(rest->second) || !value ||
                !std::isfinite(*value))
                return std::nullopt;
            if (settings.weight == 0)
                continue;
            const auto previous = pose.find(channel);
            const double base = previous != pose.end() ? previous->second : rest->second;
            if (!std::isfinite(base))
                return std::nullopt;
            const double blended =
                settings.mode == ModelLayerMode::Additive
                    ? base + (static_cast<double>(*value) - rest->second) * settings.weight
                    : std::lerp(base, static_cast<double>(*value), settings.weight);
            pose.insert_or_assign(channel, static_cast<float>(std::clamp(blended, -4.0, 4.0)));
        }
        if (sampled != entry.definition.morph_channels)
            return std::nullopt;
    }
    return pose;
}

std::optional<ModelMorphPose>
ModelPlayback::sample_morphs(const PreparedModel& model,
                             std::span<const std::vector<ModelMorphTrack>> tracks,
                             const ModelMorphPose& defaults) const
{
    ModelMorphPose pose;
    for (std::uint8_t layer = 0; layer < model_layer_count; ++layer) {
        auto blended = compose_morph_layer(model, tracks, defaults, layer, std::move(pose));
        if (!blended)
            return std::nullopt;
        pose = std::move(*blended);
    }
    return pose;
}
std::optional<ModelMorphPose>
ModelPlayback::compose_morph_overrides(const ModelPlaybackCatalog& catalog,
                                       ModelMorphPose pose) const
{
    for (const auto& [key, weight] : m_morph_weights) {
        const auto targets = catalog.morph_keys.find(key);
        if (targets == catalog.morph_keys.end() || targets->second.empty())
            return std::nullopt;
        for (const auto target : targets->second) {
            if (!catalog.morph_channels.contains(target))
                return std::nullopt;
            pose.insert_or_assign(target, static_cast<float>(weight));
        }
    }
    return pose;
}
} // namespace noveltea::core
