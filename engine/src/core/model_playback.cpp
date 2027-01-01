#include "noveltea/core/model_playback.hpp"
#include "noveltea/vrm/humanoid.hpp"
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
                               [](auto node) { return node < model_limits::asset_nodes; });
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
    return channel.node < model_limits::asset_nodes && channel.target < model_limits::morph_targets;
}

bool valid_morph_weight(double weight)
{
    return std::isfinite(weight) && weight >= -4.0 && weight <= 4.0;
}

bool valid_expression_weight(double weight)
{
    return std::isfinite(weight) && weight >= 0 && weight <= 1;
}

bool finite_vector(Vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

template<class Target> bool valid_target(const Target& target)
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, ModelWorldPointTarget>)
                return finite_vector(value.position);
            else if constexpr (std::is_same_v<T, ModelStageNodeTarget>)
                return valid_stage_node_address(value.address) &&
                       (!value.offset || finite_vector(*value.offset));
            else if constexpr (std::is_same_v<T, ModelAnchorTarget>)
                return !value.offset || finite_vector(*value.offset);
            else
                return true;
        },
        target);
}

const ModelClipDefinition* find_clip_definition(const ModelPlaybackCatalog& catalog,
                                                const ModelClipRequest& request)
{
    if (request.clip_asset) {
        const auto found = catalog.external_clips.find(*request.clip_asset);
        if (found == catalog.external_clips.end() || request.clip >= found->second.size())
            return nullptr;
        return &found->second[request.clip];
    }
    if (request.clip >= catalog.clips.size() || catalog.excluded.contains(request.clip))
        return nullptr;
    return &catalog.clips[request.clip];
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

double sampled_time(const ModelClipEntry& entry)
{
    return entry.elapsed > entry.definition.duration ? 2 * entry.definition.duration - entry.elapsed
                                                     : entry.elapsed;
}

// Interpolate only the channel owned by the transition. Absence on either
// side means the lower layer (or rest), never an identity transform.
bool fade_channel(TransformOverride& out, const TransformOverride& from,
                  const TransformOverride& to, const PreparedModelNode& node,
                  ModelProperty property, float progress)
{
    const auto rest = node.rest_trs ? node.rest_trs : decompose_model_rest_matrix(node.local);
    if (!rest)
        return false;
    switch (property) {
    case ModelProperty::Translation:
        if (from.position || to.position)
            out.position = lerp_vector(from.position.value_or(rest->position),
                                       to.position.value_or(rest->position), progress);
        break;
    case ModelProperty::Rotation:
        if (from.rotation || to.rotation)
            out.rotation = slerp(from.rotation.value_or(rest->rotation),
                                 to.rotation.value_or(rest->rotation), progress);
        break;
    case ModelProperty::Scale:
        if (from.scale || to.scale)
            out.scale = lerp_vector(from.scale.value_or(rest->scale),
                                    to.scale.value_or(rest->scale), progress);
        break;
    }
    return true;
}

bool channels_overlap(const ModelClipDefinition& clip, const ModelLayerCrossfade& fade)
{
    return std::ranges::any_of(clip.channels,
                               [&](auto ch) { return fade.channels.contains(ch); }) ||
           std::ranges::any_of(clip.morph_channels,
                               [&](auto ch) { return fade.morph_channels.contains(ch); }) ||
           std::ranges::any_of(
               clip.expression_channels,
               [&](const auto& ch) { return fade.expression_channels.contains(ch); }) ||
           (clip.look_at && fade.look_at);
}

} // namespace

bool valid_model_gaze(const ModelAuthoritativeGaze& target) { return valid_target(target); }

bool valid_model_gaze_settings(const ModelGazeSettings& settings)
{
    const auto valid_weight = [](const std::optional<float>& w) {
        return !w || (std::isfinite(*w) && *w >= 0.0f && *w <= 1.0f);
    };
    const auto valid_offset = [](const std::optional<ModelGazeEyeOffset>& o) {
        return !o || (std::isfinite(o->yaw_deg) && std::isfinite(o->pitch_deg) &&
                      o->yaw_deg >= -model_gaze_eye_offset_limit_deg &&
                      o->yaw_deg <= model_gaze_eye_offset_limit_deg &&
                      o->pitch_deg >= -model_gaze_eye_offset_limit_deg &&
                      o->pitch_deg <= model_gaze_eye_offset_limit_deg);
    };
    return valid_weight(settings.head_weight) && valid_weight(settings.neck_weight) &&
           valid_weight(settings.chest_weight) && valid_offset(settings.eye_offset_deg);
}

ModelGazeSettings normalize_model_gaze_settings(const ModelGazeSettings& settings)
{
    ModelGazeSettings out;
    if (settings.head_weight && *settings.head_weight != default_model_gaze_head_weight)
        out.head_weight = *settings.head_weight;
    if (settings.neck_weight && *settings.neck_weight != default_model_gaze_neck_weight)
        out.neck_weight = *settings.neck_weight;
    if (settings.chest_weight && *settings.chest_weight != default_model_gaze_chest_weight)
        out.chest_weight = *settings.chest_weight;
    if (settings.eye_offset_deg &&
        (settings.eye_offset_deg->yaw_deg != 0.0f || settings.eye_offset_deg->pitch_deg != 0.0f))
        out.eye_offset_deg = settings.eye_offset_deg;
    return out;
}

bool valid_model_ik_chains(std::span<const ModelIkChain> chains)
{
    if (chains.size() > model_ik_chain_limit)
        return false;
    for (std::size_t i = 0; i < chains.size(); ++i) {
        const auto& chain = chains[i];
        if (!valid_target(chain.target) || !valid_expression_weight(chain.weight) ||
            !valid_expression_weight(chain.soften) || !std::isfinite(chain.twist_angle_deg) ||
            (chain.pole &&
             (!finite_vector(*chain.pole) ||
              std::abs(std::hypot(chain.pole->x, chain.pole->y, chain.pole->z) - 1.f) > 1e-4f)))
            return false;
        if (const auto* limb = std::get_if<ModelHumanoidLimb>(&chain.binding)) {
            if (*limb > ModelHumanoidLimb::RightLeg)
                return false;
        } else if (const auto* nodes = std::get_if<ModelIkNodes>(&chain.binding)) {
            if (nodes->start >= model_limits::asset_nodes ||
                nodes->mid >= model_limits::asset_nodes ||
                nodes->end >= model_limits::asset_nodes || nodes->start == nodes->mid ||
                nodes->start == nodes->end || nodes->mid == nodes->end)
                return false;
        }
        for (std::size_t j = 0; j < i; ++j)
            if (chain.binding == chains[j].binding)
                return false;
    }
    return true;
}

bool valid_model_morph_track(const ModelMorphTrack& track)
{
    if (!valid_morph_channel({track.node, track.target}) ||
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

template<class ScalarTrack>
std::optional<float> sample_scalar_track(const ScalarTrack& track, float time)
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

std::optional<float> sample_model_morph_track(const ModelMorphTrack& track, float time)
{
    return sample_scalar_track(track, time);
}

static std::optional<Quaternion> sample_vrma_look_at(const PreparedVrmaLookAtTrack& track,
                                                     float time)
{
    if (track.keys.empty() || !std::isfinite(time))
        return std::nullopt;
    if (time <= track.keys.front().time)
        return track.keys.front().value;
    if (time >= track.keys.back().time)
        return track.keys.back().value;
    const auto next =
        std::ranges::upper_bound(track.keys, time, {}, &PreparedVrmaRotationKey::time);
    const auto& a = *(next - 1);
    const auto& b = *next;
    if (track.interpolation == ModelMorphInterpolation::Step)
        return a.value;
    const float dt = b.time - a.time;
    const float t = (time - a.time) / dt;
    if (track.interpolation == ModelMorphInterpolation::Linear)
        return slerp(a.value, b.value, t);
    const float t2 = t * t, t3 = t2 * t;
    const std::array<float, 4> av{a.value.x, a.value.y, a.value.z, a.value.w};
    const std::array<float, 4> bv{b.value.x, b.value.y, b.value.z, b.value.w};
    std::array<float, 4> result{};
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = (2 * t3 - 3 * t2 + 1) * av[i] + (t3 - 2 * t2 + t) * dt * a.out_tangent[i] +
                    (-2 * t3 + 3 * t2) * bv[i] + (t3 - t2) * dt * b.in_tangent[i];
    const auto length =
        std::hypot(std::hypot(result[0], result[1]), std::hypot(result[2], result[3]));
    if (!std::isfinite(length) || length <= 1e-8f)
        return std::nullopt;
    return Quaternion{result[0] / length, result[1] / length, result[2] / length,
                      result[3] / length};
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

std::set<std::uint32_t> model_spring_tracking_nodes(const PreparedModel& model)
{
    std::set<std::uint32_t> blocked;
    if (!model.spring_bones)
        return blocked;
    std::vector<std::uint32_t> pending;
    for (const auto& spring : model.spring_bones->springs)
        for (const auto& joint : spring.joints)
            pending.push_back(joint.node);
    while (!pending.empty()) {
        const auto node = pending.back();
        pending.pop_back();
        if (node >= model.nodes.size() || !blocked.insert(node).second)
            continue;
        const auto& children = model.nodes[node].children;
        pending.insert(pending.end(), children.begin(), children.end());
    }
    return blocked;
}

DiagnosticResult<ModelEntryId> ModelPlayback::play(const ModelPlaybackCatalog& catalog,
                                                   ModelClipRequest request, bool replace,
                                                   std::uint32_t fade_ms,
                                                   const ModelPlaybackSampleSource* source)
{
    using Result = DiagnosticResult<ModelEntryId>;
    const auto* definition = find_clip_definition(catalog, request);
    if (!definition)
        return Result::failure({"model.clip_unavailable", "Unknown or excluded Model Clip."});
    const auto& incoming = *definition;
    if (request.clip >= model_limits::clips || fade_ms > 10000 ||
        request.layer >= model_layer_count || request.clock > ModelClock::Ambient ||
        request.loop > MotionTrackLoop::PingPong || !std::isfinite(request.rate) ||
        request.rate <= 0 || request.rate > 64.0 || !std::isfinite(incoming.duration) ||
        incoming.duration <= 0 || incoming.duration > std::numeric_limits<float>::max() ||
        (incoming.empty() && !request.clip_asset) ||
        (!request.clip_asset && (!incoming.expression_channels.empty() || incoming.look_at)) ||
        (request.clip_asset && !incoming.morph_channels.empty()) ||
        incoming.expression_channels.size() > model_limits::asset_nodes ||
        std::ranges::any_of(incoming.expression_channels,
                            [](const auto& name) { return name.empty(); }) ||
        m_last_id == UINT64_MAX)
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
             std::ranges::any_of(
                 incoming.morph_channels,
                 [&](auto channel) { return entry.definition.morph_channels.contains(channel); }) ||
             std::ranges::any_of(incoming.expression_channels,
                                 [&](const auto& channel) {
                                     return entry.definition.expression_channels.contains(channel);
                                 }) ||
             (incoming.look_at && entry.definition.look_at))) {
            if (!replace)
                return Result::failure(
                    {"model.clip_conflict", "Model channel already has a writer."});
            conflicts.push_back(id);
        }
    // A transition owns only its sparse channels. Layer 0 can have independent
    // transitions, but an outgoing-only channel must not retain a second writer
    // when a new clip claims it.
    ModelLayerCrossfade fade;
    fade.layer = request.layer;
    fade.clock = request.clock;
    fade.duration = static_cast<double>(fade_ms) / 1000.0;
    if (const auto settings = m_layers.find(request.layer); settings != m_layers.end())
        fade.outgoing_settings = settings->second;
    fade.channels = incoming.channels;
    fade.morph_channels = incoming.morph_channels;
    fade.expression_channels = incoming.expression_channels;
    fade.look_at = incoming.look_at;
    for (const auto id : conflicts) {
        const auto it = m_entries.find(id);
        fade.outgoing.push_back(it->second);
        fade.channels.insert(it->second.definition.channels.begin(),
                             it->second.definition.channels.end());
        fade.morph_channels.insert(it->second.definition.morph_channels.begin(),
                                   it->second.definition.morph_channels.end());
        fade.expression_channels.insert(it->second.definition.expression_channels.begin(),
                                        it->second.definition.expression_channels.end());
        fade.look_at |= it->second.definition.look_at;
    }
    std::vector<ModelEntryId> interrupted;
    for (const auto& [id, old] : m_crossfades) {
        if (old.layer != request.layer)
            continue;
        const bool displaced =
            request.layer != 0 || std::ranges::find(conflicts, id) != conflicts.end();
        if (!displaced && !channels_overlap(incoming, old))
            continue;
        interrupted.push_back(id);
        if (displaced) {
            fade.channels.insert(old.channels.begin(), old.channels.end());
            fade.morph_channels.insert(old.morph_channels.begin(), old.morph_channels.end());
            fade.expression_channels.insert(old.expression_channels.begin(),
                                            old.expression_channels.end());
            fade.look_at |= old.look_at;
        }
    }
    const bool fading = fade_ms && (!conflicts.empty() || !interrupted.empty());
    if (fading && !interrupted.empty()) {
        // Snapshot at the exact current phases before changing the writer map.
        // No nested transition descriptors or chains are retained.
        if (!source || !capture_fade(fade, *source))
            return Result::failure(
                {"model.fade_source_unavailable", "Unable to sample interrupted Model fade."});
    }
    for (const auto id : interrupted) {
        auto old = m_crossfades.find(id);
        if (request.layer != 0 || std::ranges::find(conflicts, id) != conflicts.end()) {
            m_crossfades.erase(old);
        } else {
            for (const auto channel : fade.channels)
                old->second.channels.erase(channel);
            for (const auto channel : fade.morph_channels)
                old->second.morph_channels.erase(channel);
            for (const auto& channel : fade.expression_channels)
                old->second.expression_channels.erase(channel);
            if (fade.look_at)
                old->second.look_at = false;
            if (old->second.channels.empty() && old->second.morph_channels.empty() &&
                old->second.expression_channels.empty() && !old->second.look_at)
                m_crossfades.erase(old);
        }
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
    if (fading)
        m_crossfades.emplace(id, std::move(fade));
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

bool ModelPlayback::set_expression_weight(std::string expression, std::optional<double> weight)
{
    if (expression.empty() || (weight && !valid_expression_weight(*weight)))
        return false;
    if (weight)
        m_expression_weights.insert_or_assign(std::move(expression), *weight);
    else
        m_expression_weights.erase(expression);
    return true;
}

bool ModelPlayback::set_gaze(std::optional<ModelGazeIntent> intent)
{
    if (!intent) {
        m_gaze.reset();
        m_gaze_settings.reset();
        m_gaze_smooth_ms.reset();
        return true;
    }
    if (!valid_target(intent->target) || !valid_model_gaze_settings(intent->settings()))
        return false;
    const auto normalized = normalize_model_gaze_settings(intent->settings());
    if (std::holds_alternative<ModelGazePointer>(intent->target)) {
        auto copy = std::move(*intent);
        copy.set_settings(normalized);
        m_pointer_gaze = std::move(copy);
        return true;
    }
    std::visit(
        [&](const auto& target) {
            using T = std::decay_t<decltype(target)>;
            if constexpr (!std::is_same_v<T, ModelGazePointer>)
                m_gaze = target;
        },
        intent->target);
    m_gaze_settings = normalized.empty() ? std::nullopt : std::optional{normalized};
    m_gaze_smooth_ms = intent->smooth_ms;
    return true;
}

bool ModelPlayback::set_ik(std::vector<ModelIkIntent> intents)
{
    if (intents.size() > model_ik_chain_limit)
        return false;
    std::vector<ModelIkChain> chains;
    for (const auto& intent : intents)
        chains.push_back(intent.chain);
    if (!valid_model_ik_chains(chains))
        return false;
    m_ik = std::move(intents);
    return true;
}

void ModelPlayback::snap_humanoid_disposable() noexcept
{
    m_pointer_gaze.reset();
    m_gaze_smooth_ms.reset();
    for (auto& intent : m_ik)
        intent.smooth_ms.reset();
}

bool ModelPlayback::pause(ModelEntryId id, bool paused)
{
    auto it = m_entries.find(id);
    if (it == m_entries.end())
        return false;
    it->second.request.paused = paused;
    return true;
}
bool ModelPlayback::resume_at(ModelEntryId id, double seconds)
{
    auto it = m_entries.find(id);
    if (it == m_entries.end() || !std::isfinite(seconds))
        return false;
    it->second.elapsed = phase(it->second, seconds);
    return true;
}
bool ModelPlayback::seek(ModelEntryId id, double seconds)
{
    if (!resume_at(id, seconds))
        return false;
    m_crossfades.erase(id);
    return true;
}
bool ModelPlayback::stop(ModelEntryId id)
{
    const bool faded = m_crossfades.erase(id) != 0;
    return m_entries.erase(id) != 0 || faded;
}

bool ModelPlayback::capture_fade(ModelLayerCrossfade& fade,
                                 const ModelPlaybackSampleSource& source) const
{
    ModelClipPose pose(source.model.nodes.size());
    ModelMorphPose morphs;
    if (source.capture_layer) {
        auto captured = source.capture_layer(fade.layer);
        if (!captured || captured->trs.size() != pose.size())
            return false;
        pose = std::move(captured->trs);
        morphs = std::move(captured->morphs);
    } else
        for (std::uint8_t layer = 0; layer <= fade.layer; ++layer) {
            auto next = compose_clip_layer(source.model, source.evaluator, layer, std::move(pose),
                                           true, source.libraries);
            auto next_morphs =
                compose_morph_layer(source.model, source.morph_tracks, source.morph_defaults, layer,
                                    std::move(morphs), true);
            if (!next || !next_morphs)
                return false;
            pose = std::move(*next);
            morphs = std::move(*next_morphs);
        }
    fade.snapshot = std::move(pose);
    std::erase_if(morphs,
                  [&](const auto& entry) { return !fade.morph_channels.contains(entry.first); });
    fade.morph_snapshot = std::move(morphs);
    if (!fade.expression_channels.empty() || fade.look_at) {
        auto humanoid = sample_humanoid(source.model, source.libraries, true, fade.layer);
        if (!humanoid)
            return false;
        std::erase_if(humanoid->expressions, [&](const auto& item) {
            return !fade.expression_channels.contains(item.first);
        });
        if (!fade.look_at)
            humanoid->look_at.reset();
        fade.humanoid_snapshot = std::move(*humanoid);
    }
    fade.outgoing.clear();
    return true;
}

bool ModelPlayback::fade_out(ModelEntryId id, std::uint32_t fade_ms,
                             const ModelPlaybackSampleSource* source)
{
    if (fade_ms == 0)
        return stop(id);
    const auto entry = m_entries.find(id);
    if (entry == m_entries.end() || fade_ms > 10000)
        return false;
    ModelLayerCrossfade fade;
    fade.layer = entry->second.request.layer;
    fade.clock = entry->second.request.clock;
    fade.duration = static_cast<double>(fade_ms) / 1000.0;
    fade.channels = entry->second.definition.channels;
    fade.morph_channels = entry->second.definition.morph_channels;
    fade.expression_channels = entry->second.definition.expression_channels;
    fade.look_at = entry->second.definition.look_at;
    fade.outgoing.push_back(entry->second);
    if (const auto policy = m_layers.find(fade.layer); policy != m_layers.end())
        fade.outgoing_settings = policy->second;
    if (const auto old = m_crossfades.find(id); old != m_crossfades.end()) {
        fade.channels.insert(old->second.channels.begin(), old->second.channels.end());
        fade.morph_channels.insert(old->second.morph_channels.begin(),
                                   old->second.morph_channels.end());
        fade.expression_channels.insert(old->second.expression_channels.begin(),
                                        old->second.expression_channels.end());
        fade.look_at |= old->second.look_at;
        if (!source || !capture_fade(fade, *source))
            return false;
    }
    m_entries.erase(entry);
    m_crossfades.insert_or_assign(id, std::move(fade));
    return true;
}

void ModelPlayback::ease_fade(ModelEntryId id, std::uint32_t fade_ms,
                              compiled::TransitionEasing easing)
{
    if (fade_ms == 0)
        return;
    auto fade = m_crossfades.find(id);
    if (fade == m_crossfades.end()) {
        const auto entry = m_entries.find(id);
        if (entry == m_entries.end())
            return;
        const auto& definition = entry->second.definition;
        ModelLayerCrossfade incoming;
        incoming.layer = entry->second.request.layer;
        incoming.clock = entry->second.request.clock;
        incoming.duration = static_cast<double>(fade_ms) / 1000.0;
        incoming.channels = definition.channels;
        incoming.morph_channels = definition.morph_channels;
        incoming.expression_channels = definition.expression_channels;
        incoming.look_at = definition.look_at;
        fade = m_crossfades.emplace(id, std::move(incoming)).first;
    }
    fade->second.easing = easing;
}

bool ModelPlayback::clear_clips() noexcept
{
    const bool had = !m_entries.empty() || !m_crossfades.empty();
    m_entries.clear();
    m_crossfades.clear();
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
    for (const auto& [id, fade] : m_crossfades)
        for (const auto& outgoing : fade.outgoing)
            if (!std::isfinite(next(outgoing)))
                return false;
    for (auto& [id, e] : m_entries)
        e.elapsed = phase(e, next(e));
    for (auto it = m_crossfades.begin(); it != m_crossfades.end();) {
        auto& fade = it->second;
        const auto delta = fade.clock == ModelClock::Gameplay ? gameplay : ambient;
        fade.elapsed += std::min(delta, fade.duration - fade.elapsed);
        if (fade.elapsed >= fade.duration) {
            it = m_crossfades.erase(it);
            continue;
        }
        for (auto& outgoing : fade.outgoing)
            outgoing.elapsed = phase(outgoing, next(outgoing));
        ++it;
    }
    return true;
}
bool ModelPlayback::skip()
{
    bool changed =
        !m_crossfades.empty() || m_pointer_gaze || m_gaze_smooth_ms ||
        std::ranges::any_of(m_ik, [](const auto& intent) { return intent.smooth_ms.has_value(); });
    snap_crossfades();
    snap_humanoid_disposable();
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

std::optional<ModelEntryId>
ModelPlayback::find_clip(std::uint32_t clip, std::uint8_t layer,
                         const std::optional<AssetId>& asset) const noexcept
{
    for (const auto& [id, entry] : m_entries)
        if (entry.request.clip == clip && entry.request.layer == layer &&
            entry.request.clip_asset == asset)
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
    saved.expression_weights = m_expression_weights;
    saved.gaze = m_gaze;
    saved.gaze_settings = m_gaze_settings;
    for (const auto& intent : m_ik)
        saved.ik.push_back(intent.chain);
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
    std::set<std::string> owned_expressions;
    bool owned_look_at = false;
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
            item.request.clip >= model_limits::clips || (def.empty() && !item.request.clip_asset) ||
            (!item.request.clip_asset && (!def.expression_channels.empty() || def.look_at)) ||
            (item.request.clip_asset && !def.morph_channels.empty()) ||
            def.expression_channels.size() > model_limits::asset_nodes ||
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
            if (channel.node >= model_limits::asset_nodes ||
                channel.property > ModelProperty::Scale ||
                (item.request.layer == 0 && !owned_channels.insert(channel).second))
                return invalid("Saved Model Clips have invalid or overlapping channels.");
        for (const auto channel : def.morph_channels)
            if (!valid_morph_channel(channel) ||
                (item.request.layer == 0 && !owned_morph_channels.insert(channel).second))
                return invalid("Saved Model Clips have invalid or overlapping morph channels.");
        for (const auto& channel : def.expression_channels)
            if (channel.empty() ||
                (item.request.layer == 0 && !owned_expressions.insert(channel).second))
                return invalid(
                    "Saved Model Clips have invalid or overlapping expression channels.");
        if (def.look_at && item.request.layer == 0) {
            if (owned_look_at)
                return invalid("Saved Model Clips have overlapping look-at channels.");
            owned_look_at = true;
        }
        restored.m_entries.emplace(item.id, std::move(entry));
    }
    for (const auto& [node, override_entry] : saved.overrides) {
        const auto& delta = override_entry.additive_delta;
        if (node >= model_limits::asset_nodes || override_entry.transform == TransformOverride{} ||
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
        if (node >= model_limits::asset_nodes)
            return invalid("Invalid saved Model visibility override.");
        restored.m_node_visibility.emplace(node, visible);
    }
    for (const auto& [name, weight] : saved.expression_weights)
        if (!restored.set_expression_weight(name, weight))
            return invalid("Invalid saved Model expression weight.");
    if (saved.gaze && !valid_model_gaze(*saved.gaze))
        return invalid("Invalid saved Model gaze target.");
    if (saved.gaze_settings && (!saved.gaze || !valid_model_gaze_settings(*saved.gaze_settings)))
        return invalid("Invalid saved Model gaze settings.");
    restored.m_gaze = saved.gaze;
    if (saved.gaze_settings) {
        const auto normalized = normalize_model_gaze_settings(*saved.gaze_settings);
        if (!normalized.empty())
            restored.m_gaze_settings = normalized;
    }
    if (!valid_model_ik_chains(saved.ik))
        return invalid("Invalid saved Model IK chains.");
    for (const auto& chain : saved.ik)
        restored.m_ik.push_back({chain});
    return Result::success(std::move(restored));
}

DiagnosticResult<void> ModelPlayback::validate(const ModelPlaybackCatalog& catalog) const
{
    using Result = DiagnosticResult<void>;
    for (const auto& [layer, settings] : m_layers)
        if (!valid_layer_mask(catalog, settings))
            return Result::failure({"model.locked_node", "Saved Model layer has an invalid mask."});
    for (const auto& [id, entry] : m_entries) {
        const auto* definition = find_clip_definition(catalog, entry.request);
        if (!definition)
            return Result::failure(
                {"model.clip_unavailable", "Saved Model Clip is unknown or excluded."});
        if (!(entry.definition == *definition))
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
    for (const auto& [name, weight] : m_expression_weights)
        if (!catalog.vrm_expression_keys || !catalog.vrm_expression_keys->contains(name))
            return Result::failure(
                {"model.invalid_expression", "Unknown or unavailable saved VRM expression."});
    for (const auto& intent : m_ik) {
        const auto* nodes = std::get_if<ModelIkNodes>(&intent.chain.binding);
        if (!nodes) {
            if (!catalog.vrm_expression_keys)
                return Result::failure(
                    {"model.invalid_ik", "Canonical IK requires a VRM humanoid."});
            continue;
        }
        for (const auto node : {nodes->start, nodes->mid, nodes->end})
            if (node >= catalog.writable.size() || !catalog.writable[node])
                return Result::failure({"model.locked_node", "Model IK targets a locked node."});
        const auto mid = model_tracking_ancestry(catalog, nodes->mid);
        const auto end = model_tracking_ancestry(catalog, nodes->end);
        if (!mid || !end || !mid->contains(nodes->start) || !end->contains(nodes->mid))
            return Result::failure(
                {"model.invalid_ik", "Model IK nodes must form an ancestral chain."});
    }
    return Result::success();
}

std::optional<ModelClipPose>
ModelPlayback::sample_clips(const PreparedModel& model, const ModelClipEvaluator& evaluate,
                            bool visual, const ModelAnimationLibraries& libraries) const
{
    ModelClipPose pose(model.nodes.size());
    for (std::uint8_t layer = 0; layer < model_layer_count; ++layer) {
        auto blended =
            compose_clip_layer(model, evaluate, layer, std::move(pose), visual, libraries);
        if (!blended)
            return std::nullopt;
        pose = std::move(*blended);
    }
    return pose;
}

std::optional<ModelClipPose>
ModelPlayback::compose_clip_layer(const PreparedModel& model, const ModelClipEvaluator& evaluate,
                                  std::uint8_t layer, ModelClipPose pose, bool visual,
                                  const ModelAnimationLibraries& libraries) const
{
    if (layer >= model_layer_count || pose.size() != model.nodes.size())
        return std::nullopt;
    const auto found = m_layers.find(layer);
    const auto settings = found == m_layers.end() ? ModelLayerSettings{} : found->second;
    const auto lower = visual && !m_crossfades.empty() ? pose : ModelClipPose{};
    const auto compose = [&](ModelClipPose& output, const ModelClipEntry& entry,
                             const ModelLayerSettings& policy,
                             const std::set<std::uint32_t>& included) {
        if (entry.definition.channels.empty())
            return true;
        std::optional<ModelClipPose> values;
        const auto time = static_cast<float>(sampled_time(entry));
        if (entry.request.clip_asset) {
            const auto found = libraries.find(*entry.request.clip_asset);
            if (!evaluate || found == libraries.end() || !found->second)
                return false;
            const auto& library = *found->second;
            if (!library.animation_only || !library.vrma ||
                entry.request.clip >= library.vrma->clips.size())
                return false;
            const auto& clip = library.vrma->clips[entry.request.clip];
            if (!clip.model_clip || *clip.model_clip >= library.clips.size() ||
                clip.duration != entry.definition.duration)
                return false;
            const auto source =
                evaluate(library.clips[*clip.model_clip], library.nodes.size(), time);
            if (!source)
                return false;
            values = vrm::retarget(library, model, *source);
            if (!values)
                return false;
            std::set<ModelChannel> actual;
            for (std::uint32_t node = 0; node < values->size(); ++node) {
                if ((*values)[node].position)
                    actual.insert({node, ModelProperty::Translation});
                if ((*values)[node].rotation)
                    actual.insert({node, ModelProperty::Rotation});
                if ((*values)[node].scale)
                    actual.insert({node, ModelProperty::Scale});
            }
            if (actual != entry.definition.channels)
                return false;
        } else {
            if (!evaluate || entry.request.clip >= model.clips.size())
                return false;
            values = evaluate(model.clips[entry.request.clip], model.nodes.size(), time);
        }
        if (!values || values->size() != pose.size())
            return false;
        for (auto channel : entry.definition.channels) {
            if (channel.node >= output.size())
                return false;
            if (!policy.mask.empty() && !included.contains(channel.node))
                continue;
            if (!blend_channel(output[channel.node], (*values)[channel.node],
                               model.nodes[channel.node], channel.property, policy))
                return false;
        }
        return true;
    };
    const auto included = expand_mask(model, settings);
    if (!included)
        return std::nullopt;
    for (const auto& [id, entry] : m_entries)
        if (entry.request.layer == layer && !compose(pose, entry, settings, *included))
            return std::nullopt;
    if (visual) {
        for (const auto& [id, fade] : m_crossfades) {
            if (fade.layer != layer || fade.channels.empty())
                continue;
            ModelClipPose outgoing;
            if (fade.snapshot) {
                outgoing = *fade.snapshot;
            } else {
                outgoing = lower;
                const auto mask = expand_mask(model, fade.outgoing_settings);
                if (!mask)
                    return std::nullopt;
                for (const auto& entry : fade.outgoing)
                    if (!compose(outgoing, entry, fade.outgoing_settings, *mask))
                        return std::nullopt;
            }
            if (outgoing.size() != pose.size())
                return std::nullopt;
            const auto progress = fade.progress();
            for (const auto channel : fade.channels) {
                if (channel.node >= pose.size() ||
                    !fade_channel(pose[channel.node], outgoing[channel.node], pose[channel.node],
                                  model.nodes[channel.node], channel.property, progress))
                    return std::nullopt;
            }
        }
    }
    return pose;
}

std::optional<ModelMorphPose> ModelPlayback::compose_morph_layer(
    const PreparedModel& model, std::span<const std::vector<ModelMorphTrack>> tracks,
    const ModelMorphPose& defaults, std::uint8_t layer, ModelMorphPose pose, bool visual) const
{
    if (layer >= model_layer_count)
        return std::nullopt;
    const auto found = m_layers.find(layer);
    const auto settings = found == m_layers.end() ? ModelLayerSettings{} : found->second;
    const auto lower = visual && !m_crossfades.empty() ? pose : ModelMorphPose{};
    const auto compose = [&](ModelMorphPose& output, const ModelClipEntry& entry,
                             const ModelLayerSettings& policy,
                             const std::set<std::uint32_t>& masked_nodes) {
        if (entry.definition.morph_channels.empty())
            return true;
        if (entry.request.clip_asset || entry.request.clip >= tracks.size())
            return false;
        std::set<ModelMorphChannel> sampled;
        for (const auto& track : tracks[entry.request.clip]) {
            const ModelMorphChannel channel{track.node, track.target};
            if (!entry.definition.morph_channels.contains(channel) ||
                !sampled.insert(channel).second)
                return false;
            if (!policy.mask.empty() && !masked_nodes.contains(channel.node))
                continue;
            const auto rest = defaults.find(channel);
            const auto value =
                sample_model_morph_track(track, static_cast<float>(sampled_time(entry)));
            if (rest == defaults.end() || !std::isfinite(rest->second) || !value ||
                !std::isfinite(*value))
                return false;
            if (policy.weight == 0)
                continue;
            const auto previous = output.find(channel);
            const double base = previous != output.end() ? previous->second : rest->second;
            if (!std::isfinite(base))
                return false;
            const double blended =
                policy.mode == ModelLayerMode::Additive
                    ? base + (static_cast<double>(*value) - rest->second) * policy.weight
                    : std::lerp(base, static_cast<double>(*value), policy.weight);
            output.insert_or_assign(channel, static_cast<float>(std::clamp(blended, -4.0, 4.0)));
        }
        return sampled == entry.definition.morph_channels;
    };
    const auto masked_nodes = expand_mask(model, settings);
    if (!masked_nodes)
        return std::nullopt;
    for (const auto& [id, entry] : m_entries)
        if (entry.request.layer == layer && !compose(pose, entry, settings, *masked_nodes))
            return std::nullopt;
    if (visual) {
        for (const auto& [id, fade] : m_crossfades) {
            if (fade.layer != layer || fade.morph_channels.empty())
                continue;
            ModelMorphPose outgoing;
            if (fade.morph_snapshot)
                outgoing = *fade.morph_snapshot;
            else {
                outgoing = lower;
                const auto mask = expand_mask(model, fade.outgoing_settings);
                if (!mask)
                    return std::nullopt;
                for (const auto& entry : fade.outgoing)
                    if (!compose(outgoing, entry, fade.outgoing_settings, *mask))
                        return std::nullopt;
            }
            const auto progress = fade.progress();
            for (const auto channel : fade.morph_channels) {
                const auto from = outgoing.find(channel);
                const auto to = pose.find(channel);
                if (from == outgoing.end() && to == pose.end())
                    continue;
                const auto rest = defaults.find(channel);
                if (rest == defaults.end() || !std::isfinite(rest->second))
                    return std::nullopt;
                pose.insert_or_assign(
                    channel,
                    std::clamp(std::lerp(from == outgoing.end() ? rest->second : from->second,
                                         to == pose.end() ? rest->second : to->second, progress),
                               -4.0f, 4.0f));
            }
        }
    }
    return pose;
}

std::optional<ModelHumanoidChannels>
ModelPlayback::sample_humanoid(const PreparedModel& model, const ModelAnimationLibraries& libraries,
                               bool visual, std::uint8_t last_layer,
                               ModelHumanoidChannels pose) const
{
    if (last_layer >= model_layer_count)
        return std::nullopt;
    const auto compose = [&](ModelHumanoidChannels& output, const ModelClipEntry& entry,
                             const ModelLayerSettings& settings) {
        if (!entry.request.clip_asset)
            return true;
        const auto found = libraries.find(*entry.request.clip_asset);
        if (!model.vrm || found == libraries.end() || !found->second)
            return false;
        const auto& library = *found->second;
        if (!library.animation_only || !library.vrma ||
            entry.request.clip >= library.vrma->clips.size())
            return false;
        const auto& clip = library.vrma->clips[entry.request.clip];
        if (clip.duration != entry.definition.duration ||
            clip.look_at.has_value() != entry.definition.look_at)
            return false;
        const float time = static_cast<float>(sampled_time(entry));
        std::set<std::string> actual;
        for (const auto& track : clip.expressions) {
            if (!model.vrm->expressions.contains(track.expression))
                continue;
            if (!actual.insert(track.expression).second)
                return false;
            const auto value = sample_scalar_track(track, time);
            if (!value)
                return false;
            const auto previous = output.expressions.find(track.expression);
            const auto base = previous == output.expressions.end() ? 0.f : previous->second;
            const auto weighted = settings.mode == ModelLayerMode::Additive
                                      ? base + *value * settings.weight
                                      : std::lerp(static_cast<double>(base),
                                                  static_cast<double>(*value), settings.weight);
            if (settings.weight > 0)
                output.expressions.insert_or_assign(
                    track.expression, static_cast<float>(std::clamp(weighted, 0., 1.)));
        }
        if (actual != entry.definition.expression_channels)
            return false;
        if (clip.look_at) {
            const auto value = sample_vrma_look_at(*clip.look_at, time);
            if (!value)
                return false;
            if (settings.weight > 0) {
                const auto base = output.look_at.value_or(Quaternion{});
                const auto fraction = static_cast<float>(settings.weight);
                output.look_at =
                    settings.mode == ModelLayerMode::Additive
                        ? multiply_rotation(base, slerp(Quaternion{}, *value, fraction))
                        : slerp(base, *value, fraction);
            }
        }
        return true;
    };
    for (std::uint8_t layer = 0; layer <= last_layer; ++layer) {
        const auto policy = m_layers.find(layer);
        const auto settings = policy == m_layers.end() ? ModelLayerSettings{} : policy->second;
        const auto lower = pose;
        for (const auto& [id, entry] : m_entries)
            if (entry.request.layer == layer && !compose(pose, entry, settings))
                return std::nullopt;
        if (!visual)
            continue;
        for (const auto& [id, fade] : m_crossfades) {
            if (fade.layer != layer || (fade.expression_channels.empty() && !fade.look_at))
                continue;
            auto outgoing = fade.humanoid_snapshot.value_or(lower);
            if (!fade.humanoid_snapshot)
                for (const auto& entry : fade.outgoing)
                    if (!compose(outgoing, entry, fade.outgoing_settings))
                        return std::nullopt;
            const auto progress = fade.progress();
            for (const auto& channel : fade.expression_channels) {
                const auto from = outgoing.expressions.find(channel);
                const auto to = pose.expressions.find(channel);
                if (from == outgoing.expressions.end() && to == pose.expressions.end())
                    continue;
                pose.expressions.insert_or_assign(
                    channel, std::lerp(from == outgoing.expressions.end() ? 0.f : from->second,
                                       to == pose.expressions.end() ? 0.f : to->second, progress));
            }
            if (fade.look_at && (outgoing.look_at || pose.look_at))
                pose.look_at = slerp(outgoing.look_at.value_or(Quaternion{}),
                                     pose.look_at.value_or(Quaternion{}), progress);
        }
    }
    return pose;
}

std::optional<ModelMorphPose>
ModelPlayback::sample_morphs(const PreparedModel& model,
                             std::span<const std::vector<ModelMorphTrack>> tracks,
                             const ModelMorphPose& defaults, bool visual) const
{
    ModelMorphPose pose;
    for (std::uint8_t layer = 0; layer < model_layer_count; ++layer) {
        auto blended = compose_morph_layer(model, tracks, defaults, layer, std::move(pose), visual);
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

namespace {
bool apply_morph_overrides(const ModelPlaybackSampleSource& source,
                           const ModelPoseOverrideStep& overrides, ModelMorphPose& morphs)
{
    for (const auto& [channel, weight] : overrides.morphs) {
        const auto rest = source.morph_defaults.find(channel);
        if (rest == source.morph_defaults.end() || !std::isfinite(weight))
            return false;
        auto value = weight;
        if (const auto blend = overrides.morph_blends.find(channel);
            blend != overrides.morph_blends.end()) {
            const auto beneath = morphs.find(channel);
            value = std::lerp(beneath == morphs.end() ? rest->second : beneath->second, weight,
                              blend->second);
        }
        morphs.insert_or_assign(channel, std::clamp(value, -4.0f, 4.0f));
    }
    return true;
}
} // namespace

std::optional<ModelComposedChannels>
ModelPlayback::compose_steps(const ModelPlaybackSampleSource& source,
                             std::span<const ModelPoseCompositionStep> steps, bool visual) const
{
    ModelComposedChannels result{ModelClipPose(source.model.nodes.size()), {}};
    for (const auto& step : steps) {
        if (const auto* layer = std::get_if<ModelPoseLayerStep>(&step)) {
            auto trs = compose_clip_layer(source.model, source.evaluator, layer->layer,
                                          std::move(result.trs), visual, source.libraries);
            auto morphs =
                compose_morph_layer(source.model, source.morph_tracks, source.morph_defaults,
                                    layer->layer, std::move(result.morphs), visual);
            if (!trs || !morphs)
                return std::nullopt;
            result.trs = std::move(*trs);
            result.morphs = std::move(*morphs);
            continue;
        }
        const auto& overrides = std::get<ModelPoseOverrideStep>(step);
        for (const auto& [index, entry] : overrides.nodes) {
            if (index >= source.model.nodes.size() || entry.transform.pivot ||
                entry.transform.billboard || entry.additive_delta.pivot ||
                entry.additive_delta.billboard)
                return std::nullopt;
            const auto& node = source.model.nodes[index];
            const auto rest =
                node.rest_trs ? node.rest_trs : decompose_model_rest_matrix(node.local);
            if (!rest)
                return std::nullopt;
            auto& channels = result.trs[index];
            auto base = evaluate_transform(*rest, channels, {}, {});
            if (!base)
                return std::nullopt;
            auto next = entry.additive
                            ? evaluate_transform(base->local, {}, {}, {}, entry.transform, {})
                            : evaluate_transform(base->local, entry.transform, {}, {});
            if (next)
                next = evaluate_transform(next->local, {}, {}, {}, entry.additive_delta, {});
            if (!next)
                return std::nullopt;
            if (entry.transform.position || entry.additive_delta.position)
                channels.position = next->local.position;
            if (entry.transform.rotation || entry.additive_delta.rotation)
                channels.rotation = next->local.rotation;
            if (entry.transform.scale || entry.additive_delta.scale)
                channels.scale = next->local.scale;
        }
        if (!apply_morph_overrides(source, overrides, result.morphs))
            return std::nullopt;
    }
    return result;
}

std::optional<ModelMorphPose>
ModelPlayback::compose_morph_steps(const ModelPlaybackSampleSource& source,
                                   std::span<const ModelPoseCompositionStep> steps,
                                   bool visual) const
{
    ModelMorphPose result;
    for (const auto& step : steps) {
        if (const auto* layer = std::get_if<ModelPoseLayerStep>(&step)) {
            auto morphs =
                compose_morph_layer(source.model, source.morph_tracks, source.morph_defaults,
                                    layer->layer, std::move(result), visual);
            if (!morphs)
                return std::nullopt;
            result = std::move(*morphs);
        } else if (!apply_morph_overrides(source, std::get<ModelPoseOverrideStep>(step), result)) {
            return std::nullopt;
        }
    }
    return result;
}
} // namespace noveltea::core
