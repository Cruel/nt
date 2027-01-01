#include "noveltea/core/stage_motion.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <tuple>

namespace noveltea::core {
namespace {

Quaternion multiply_quaternions(Quaternion a, Quaternion b) noexcept
{
    const Quaternion product{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                             a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                             a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    return slerp(product, product, 0.0f);
}

void accumulate_transform_channel(TransformOverride& target, MotionProperty property,
                                  const MotionValue& value, MotionBlend blend)
{
    const bool add = blend == MotionBlend::Additive;
    if (property == MotionProperty::Position) {
        const auto v = std::get<Vec3>(value);
        if (add && target.position) {
            const auto base = *target.position;
            target.position = Vec3{base.x + v.x, base.y + v.y, base.z + v.z};
        } else
            target.position = v;
    } else if (property == MotionProperty::Rotation) {
        const auto q = std::get<Quaternion>(value);
        target.rotation = add && target.rotation ? multiply_quaternions(*target.rotation, q) : q;
    } else if (property == MotionProperty::Scale) {
        const auto v = std::get<Vec3>(value);
        if (add && target.scale) {
            const auto base = *target.scale;
            target.scale = Vec3{base.x * v.x, base.y * v.y, base.z * v.z};
        } else
            target.scale = v;
    } else if (property == MotionProperty::Pivot && !add) {
        target.pivot = std::get<Vec3>(value);
    }
}

MotionValue add_input_values(const MotionValue& base, const MotionValue& delta) noexcept
{
    if (base.index() != delta.index())
        return base;
    if (const auto* number = std::get_if<double>(&delta))
        return std::get<double>(base) + *number;
    const auto add = [&](const auto& values) -> MotionValue {
        auto sum = std::get<std::decay_t<decltype(values)>>(base);
        for (std::size_t i = 0; i < sum.size(); ++i)
            sum[i] += values[i];
        return sum;
    };
    if (const auto* values = std::get_if<std::array<double, 2>>(&delta))
        return add(*values);
    if (const auto* values = std::get_if<std::array<double, 3>>(&delta))
        return add(*values);
    return base;
}

// Keeps an animated scale away from zero, which has no inverse.
Vec3 nondegenerate_scale(Vec3 scale) noexcept
{
    constexpr float minimum = 1e-4f;
    for (float* component : {&scale.x, &scale.y, &scale.z})
        if (std::abs(*component) < minimum)
            *component = std::copysign(minimum, *component);
    return scale;
}

class StageInputResolver {
public:
    StageInputResolver(const MountedStage& stage, StageMotionNodeSamples& samples)
        : m_stage(stage), m_samples(samples)
    {
    }

    void run()
    {
        for (const auto& [node, inputs] : m_stage.input_routes)
            for (const auto& [name, input] : inputs)
                // An animated outer input reaches this one through its own routes.
                if (motion(node, name) && !animated_source(input))
                    propagate(node, name, input, input.base);
    }

private:
    const StageInputMotion* motion(std::size_t node, const std::string& name) const
    {
        const auto inputs = m_samples.eval.input_motion.find(m_stage.nodes[node].occurrence);
        if (inputs == m_samples.eval.input_motion.end())
            return nullptr;
        const auto found = inputs->second.find(name);
        return found == inputs->second.end() ? nullptr : &found->second;
    }

    const StageInputRoutes* routes(std::size_t node, const std::string& name) const
    {
        const auto mount = m_stage.input_routes.find(node);
        if (mount == m_stage.input_routes.end())
            return nullptr;
        const auto found = mount->second.find(name);
        return found == mount->second.end() ? nullptr : &found->second;
    }

    bool animated_source(const StageInputRoutes& input) const
    {
        for (const auto* source = &input.source; *source;) {
            const auto& [node, name] = **source;
            if (motion(node, name))
                return true;
            const auto* outer = routes(node, name);
            if (!outer)
                return false;
            source = &outer->source;
        }
        return false;
    }

    void propagate(std::size_t node, const std::string& name, const StageInputRoutes& input,
                   MotionValue value)
    {
        if (const auto* layers = motion(node, name))
            value = layers->apply(value);
        for (const auto& route : input.routes) {
            auto routed = value;
            if (route.mapping) {
                const auto mapped =
                    evaluate_response_mapping(*route.mapping, input_composition_value(value));
                if (!mapped)
                    continue;
                routed = input_motion_value(*mapped);
            }
            if (route.property != MotionProperty::CompositionInput)
                write(route, routed);
            else if (const auto* inner = routes(route.node, route.parameter))
                propagate(route.node, route.parameter, *inner, routed);
        }
    }

    void write(const StageInputRoute& route, const MotionValue& value)
    {
        const auto& node = m_stage.nodes[route.node];
        if (route.property == MotionProperty::MaterialParameter) {
            write_material(node.occurrence, route, value);
            return;
        }
        auto& out = m_samples.eval.inputs[node.occurrence];
        const auto* number = std::get_if<double>(&value);
        const auto vector = [&](const Vec3& authored) {
            if (const auto* v = std::get_if<std::array<double, 2>>(&value))
                return Vec3{static_cast<float>((*v)[0]), static_cast<float>((*v)[1]), authored.z};
            if (const auto* v = std::get_if<std::array<double, 3>>(&value))
                return Vec3{static_cast<float>((*v)[0]), static_cast<float>((*v)[1]),
                            static_cast<float>((*v)[2])};
            return authored;
        };
        const auto scalar = [&](double low, double high) {
            return static_cast<float>(std::clamp(number ? *number : low, low, high));
        };
        std::optional<Color> color;
        if (const auto* c = std::get_if<compiled::MaterialColorValue>(&value))
            color = Color{static_cast<float>(c->r), static_cast<float>(c->g),
                          static_cast<float>(c->b), static_cast<float>(c->a)};
        if (!route.property) {
            out.tint = color;
            return;
        }
        constexpr double max_float = std::numeric_limits<float>::max();
        const double max_angle = std::nextafter(90.f, 0.f);
        const auto& authored = node.authored_transform;
        using P = MotionProperty;
        switch (*route.property) {
        case P::Position:
            out.transform.position = vector(authored.position);
            break;
        case P::Rotation:
            out.transform.rotation = euler_yxz_degrees(vector({}));
            break;
        case P::Scale:
            out.transform.scale = nondegenerate_scale(vector(authored.scale));
            break;
        case P::Pivot:
            out.transform.pivot = vector(authored.pivot);
            break;
        case P::TextReveal:
            out.text_reveal = scalar(0, 1);
            break;
        case P::ModelMorphWeight:
            out.morph_weights.insert_or_assign(route.parameter, scalar(-4, 4));
            break;
        case P::LightColor:
            out.light.color = color;
            break;
        case P::LightGroundColor:
            out.light.ground_color = color;
            break;
        case P::LightIntensity:
            out.light.intensity = scalar(0, max_float);
            break;
        case P::LightRange:
            out.light.range = scalar(.001, max_float);
            break;
        case P::LightInnerConeAngle:
            out.light.inner_cone_angle_deg = scalar(0, max_angle);
            break;
        case P::LightOuterConeAngle:
            out.light.outer_cone_angle_deg = scalar(0, max_angle);
            break;
        case P::StageParameter: {
            const auto base = stage_parameter(node.attachments, node.flatten, route.parameter);
            const auto parameter =
                color ? std::optional<StageParameterValue>{StageRgb{color->r, color->g, color->b}}
                      : stage_parameter_value(value);
            if (base && parameter)
                out.parameters.insert_or_assign(
                    route.parameter, constrain_stage_parameter(route.parameter, *parameter, *base));
            break;
        }
        default:
            break;
        }
    }

    void write_material(StageOccurrenceId node, const StageInputRoute& route,
                        const MotionValue& value)
    {
        using Sample = StageMotionNodeSamples::MaterialSample;
        const auto input =
            route.flatten ? Sample::Input::FlattenedGroup : Sample::Input::Attachment;
        auto& parameters = m_samples.material_parameters[node];
        const auto found = std::ranges::find_if(parameters, [&](const Sample& sample) {
            return sample.input == input && sample.parameter == route.parameter;
        });
        if (found != parameters.end())
            found->value = value;
        else
            parameters.insert(parameters.begin(),
                              Sample{MotionBlend::Replace, route.parameter, value, input});
    }

    const MountedStage& m_stage;
    StageMotionNodeSamples& m_samples;
};
} // namespace

MotionValue input_motion_value(const CompositionValue& value) noexcept
{
    if (const auto* number = std::get_if<double>(&value))
        return *number;
    if (const auto* integer = std::get_if<std::int64_t>(&value))
        return static_cast<double>(*integer);
    if (const auto* v = std::get_if<Vec2>(&value))
        return std::array<double, 2>{v->x, v->y};
    if (const auto* v = std::get_if<Vec3>(&value))
        return std::array<double, 3>{v->x, v->y, v->z};
    if (const auto* c = std::get_if<Color>(&value))
        return compiled::MaterialColorValue{c->r, c->g, c->b, c->a};
    return 0.;
}

CompositionValue input_composition_value(const MotionValue& value) noexcept
{
    if (const auto* v = std::get_if<std::array<double, 2>>(&value))
        return Vec2{static_cast<float>((*v)[0]), static_cast<float>((*v)[1])};
    if (const auto* v = std::get_if<std::array<double, 3>>(&value))
        return Vec3{static_cast<float>((*v)[0]), static_cast<float>((*v)[1]),
                    static_cast<float>((*v)[2])};
    if (const auto* c = std::get_if<compiled::MaterialColorValue>(&value))
        return Color{static_cast<float>(c->r), static_cast<float>(c->g), static_cast<float>(c->b),
                     static_cast<float>(c->a)};
    if (const auto* number = std::get_if<double>(&value))
        return *number;
    return 0.;
}

MotionValue StageInputMotion::apply(MotionValue base) const noexcept
{
    for (const auto* layer : {&source, &replace})
        if (*layer)
            base = **layer;
    if (ease)
        base = interpolate_input_value(ease->from, ease->to.value_or(base), ease->progress);
    if (finite)
        base = *finite;
    if (additive)
        base = add_input_values(base, *additive);
    return base;
}

void resolve_stage_input_motion(const MountedStage& stage, StageMotionNodeSamples& samples)
{
    if (!samples.eval.input_motion.empty() && !stage.input_routes.empty())
        StageInputResolver(stage, samples).run();
}

void StageMotionNodeSamples::begin_ambient_sample()
{
    StageMotionNodeSamples fresh;
    fresh.eval.input_motion.swap(eval.input_motion);
    fresh.eval.inputs.swap(eval.inputs);
    fresh.eval.motion_replace.swap(eval.motion_replace);
    fresh.eval.motion_additive.swap(eval.motion_additive);
    fresh.opacity.swap(opacity);
    fresh.material_parameters.swap(material_parameters);
    for (auto& [_, values] : fresh.material_parameters)
        std::erase_if(values,
                      [](const auto& item) { return item.input == MaterialSample::Input::None; });
    for (auto& [_, inputs] : fresh.eval.input_motion)
        for (auto& [name, layers] : inputs)
            layers = {};
    for (auto* layer : {&fresh.eval.motion_replace, &fresh.eval.motion_additive})
        for (auto& [_, transform] : *layer)
            transform = {};
    for (auto& [_, value] : fresh.opacity)
        value = {};
    *this = std::move(fresh);
}

void StageMotionNodeSamples::finish_ambient_sample()
{
    // A seek can remove a channel. Its derived bindings must then fall back to authored values.
    bool removed = false;
    for (auto& [_, inputs] : eval.input_motion)
        removed |= std::erase_if(inputs, [](const auto& item) {
                       return !item.second.replace && !item.second.additive;
                   }) != 0;
    if (removed) {
        eval.inputs.clear();
        for (auto& [_, values] : material_parameters)
            std::erase_if(
                values, [](const auto& item) { return item.input != MaterialSample::Input::None; });
    }
    std::erase_if(material_parameters, [](const auto& item) { return item.second.empty(); });
    std::erase_if(eval.input_motion, [](const auto& item) { return item.second.empty(); });
    for (auto* layer : {&eval.motion_replace, &eval.motion_additive})
        std::erase_if(*layer, [](const auto& item) { return item.second == TransformOverride{}; });
}

double StageMotionNodeSamples::OpacitySample::apply(double base) const noexcept
{
    const double value = replace.value_or(base) + additive;
    return std::isfinite(value) ? std::clamp(value, 0., 1.) : base;
}

std::span<const MotionTrack> inline_motion_tracks(const MountedStage& stage,
                                                  const MountedStageNode& node)
{
    const auto* composition = std::get_if<CompositionId>(&node.authored.record);
    if (!composition)
        return stage.motion_tracks;
    const auto owner = stage.composition_motion_tracks.find(*composition);
    if (owner == stage.composition_motion_tracks.end())
        return {};
    return owner->second;
}

const MotionTrack* find_motion_track(const std::map<MotionTrackId, MotionTrack>& records,
                                     std::span<const MotionTrack> inline_tracks,
                                     const MotionTrackRef& ref)
{
    if (ref.kind == MotionTrackRefKind::Record) {
        const auto found = records.find(ref.id);
        return found == records.end() ? nullptr : &found->second;
    }
    const auto found = std::ranges::find(inline_tracks, ref.id, &MotionTrack::id);
    return found == inline_tracks.end() ? nullptr : &*found;
}

Result<std::vector<ResolvedAmbientMotion>, Diagnostics>
resolve_node_ambient_motions(const StageSnapshot& snapshot, const MountedStage& stage,
                             const MountedStageNode& node)
{
    using Result = core::Result<std::vector<ResolvedAmbientMotion>, Diagnostics>;
    std::vector<ResolvedAmbientMotion> resolved;
    const auto add = [&](const AmbientMotionEntryId& entry,
                         const BoundStageNodeMotion& bound) -> core::Result<void, Diagnostics> {
        if (!bound.enabled)
            return core::Result<void, Diagnostics>::success();
        const auto* source = find_motion_track(snapshot.motion_tracks,
                                               inline_motion_tracks(stage, node), bound.track);
        if (!source)
            return core::Result<void, Diagnostics>::failure(
                {{.code = "motion.missing_track",
                  .message =
                      "Ambient Motion Track could not be resolved: " + bound.track.id.text()}});
        auto track = *source;
        track.playback_rate = bound.playback_rate;
        auto checked = validate_motion_track(track);
        if (checked)
            resolved.push_back({entry, std::move(track), bound.track.kind});
        return checked;
    };
    const auto desired = snapshot.desired_motion.find(node.key);
    const auto* overrides = desired == snapshot.desired_motion.end() ? nullptr : &desired->second;
    for (const auto& entry : node.motion) {
        const auto found =
            overrides ? overrides->find(entry.id) : DesiredAmbientMotion::const_iterator{};
        std::optional<BoundStageNodeMotion> bound;
        if (overrides && found != overrides->end()) {
            if (const auto* replacement = std::get_if<BoundStageNodeMotion>(&found->second))
                bound = *replacement;
        } else if (entry.track)
            bound = BoundStageNodeMotion{*entry.track, entry.enabled, entry.playback_rate};
        if (bound)
            if (auto added = add(entry.id, *bound); !added)
                return Result::failure(std::move(added).error());
    }
    if (overrides)
        for (const auto& [id, value] : *overrides)
            if (const auto* bound = std::get_if<BoundStageNodeMotion>(&value);
                bound &&
                std::ranges::find(node.motion, id, &AmbientMotionEntry::id) == node.motion.end())
                if (auto added = add(id, *bound); !added)
                    return Result::failure(std::move(added).error());
    if (!node.motion.empty() || (overrides && !overrides->empty()))
        return Result::success(std::move(resolved));
    if (node.ambient_motion) {
        auto checked = validate_motion_track(*node.ambient_motion);
        if (!checked)
            return Result::failure(std::move(checked).error());
        resolved.push_back(
            {idle_ambient_motion_entry(), *node.ambient_motion, MotionTrackRefKind::Record});
    }
    return Result::success(std::move(resolved));
}

Result<StageMotionNodeSamples, Diagnostics>
sample_static_stage_motion(const StageSnapshot& snapshot, const MountedStage& stage,
                           double elapsed_ms)
{
    using Result = core::Result<StageMotionNodeSamples, Diagnostics>;
    StageMotionNodeSamples samples;
    for (const auto& node : stage.nodes) {
        const auto occurrence = node.occurrence;
        auto resolved = resolve_node_ambient_motions(snapshot, stage, node);
        if (!resolved)
            return Result::failure(std::move(resolved).error());
        for (const auto& [entry, track, kind] : resolved.value()) {
            auto targets = validate_text_reveal_targets(stage, occurrence, kind, track);
            if (!targets)
                return Result::failure(std::move(targets).error());
            auto prepared = prepare_mounted_motion_track(stage, occurrence, kind, track);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
            auto sampled = prepared.value().sample_at(elapsed_ms);
            if (!sampled)
                return Result::failure(std::move(sampled).error());
            accumulate_motion_track_sample(stage, occurrence, kind, sampled.value(), false,
                                           samples);
        }
    }
    resolve_stage_input_motion(stage, samples);
    return Result::success(std::move(samples));
}

std::optional<StageOccurrenceId> resolve_motion_target_occurrence(const MountedStage& stage,
                                                                  StageOccurrenceId binding_node,
                                                                  MotionTrackRefKind track_kind,
                                                                  const StageNodePath& target)
{
    if (target.empty())
        return binding_node;
    const auto binding = std::ranges::find_if(
        stage.nodes, [&](const auto& node) { return node.occurrence == binding_node; });
    if (binding == stage.nodes.end())
        return std::nullopt;
    if (track_kind == MotionTrackRefKind::Inline) {
        StageNodeAddress address{binding->key.address.composition_instances, target};
        const auto found = std::ranges::find_if(
            stage.nodes, [&](const auto& node) { return node.key.address == address; });
        return found == stage.nodes.end() ? std::nullopt : std::optional{found->occurrence};
    }
    StageOccurrenceId current = binding_node;
    for (const auto& segment : target) {
        const auto found = std::ranges::find_if(stage.nodes, [&](const auto& node) {
            return node.parent == current && !node.key.address.terminal.empty() &&
                   node.key.address.terminal.back() == segment;
        });
        if (found == stage.nodes.end())
            return std::nullopt;
        current = found->occurrence;
    }
    return current;
}

Result<void, Diagnostics> validate_text_reveal_targets(const MountedStage& stage,
                                                       StageOccurrenceId binding_node,
                                                       MotionTrackRefKind track_kind,
                                                       const MotionTrack& track)
{
    using Result = core::Result<void, Diagnostics>;
    auto channels = motion_track_channels(track);
    if (!channels)
        return Result::failure(std::move(channels).error());
    for (const auto& channel : channels.value()) {
        if (channel.property != MotionProperty::TextReveal)
            continue;
        const auto target =
            resolve_motion_target_occurrence(stage, binding_node, track_kind, channel.target);
        const auto found =
            target ? std::ranges::find(stage.nodes, *target, &MountedStageNode::occurrence)
                   : stage.nodes.end();
        if (found == stage.nodes.end() ||
            std::ranges::none_of(found->attachments, [](const auto& attachment) {
                return std::holds_alternative<StageText>(attachment);
            }))
            return Result::failure(
                {{.code = "motion.text_reveal_target",
                  .message = "textReveal requires a mounted Stage Text attachment"}});
    }
    return Result::success();
}

namespace {
const MountedStageNode* avatar_motion_target(const MountedStage& stage, StageOccurrenceId target)
{
    const auto anchor = std::ranges::find(stage.nodes, target, &MountedStageNode::occurrence);
    if (anchor == stage.nodes.end())
        return nullptr;
    const MountedStageNode* lowered = nullptr;
    if (anchor->key.address.composition_instances.empty())
        if (const auto cast = stage.cast_motion_targets.find(anchor->key.address.terminal);
            cast != stage.cast_motion_targets.end())
            for (const auto& address : cast->second) {
                const auto found = std::ranges::find_if(stage.nodes, [&](const auto& node) {
                    return node.parent == target && node.key.address == address;
                });
                if (found != stage.nodes.end()) {
                    if (lowered)
                        return nullptr;
                    lowered = &*found;
                }
            }
    return lowered ? lowered : &*anchor;
}

const Model* avatar_motion_model(const MountedStageNode& node)
{
    for (const auto& attachment : node.attachments)
        if (const auto* model = std::get_if<Model>(&attachment); model && model->playback_catalog)
            return model;
    return nullptr;
}

bool dormant_cast_anchor(const MountedStage& stage, const MountedStageNode* node,
                         std::optional<StageOccurrenceId> anchor)
{
    return node && node->occurrence == anchor && node->key.address.composition_instances.empty() &&
           stage.cast_motion_targets.contains(node->key.address.terminal);
}

std::optional<std::pair<std::size_t, std::uint32_t>>
resolve_model_channel(const MountedStage& stage, StageOccurrenceId binding_node,
                      MotionTrackRefKind track_kind, const MotionChannel& channel)
{
    const auto target =
        resolve_motion_target_occurrence(stage, binding_node, track_kind, channel.target);
    if (!target || !channel.model_node)
        return std::nullopt;
    const auto found = std::ranges::find(stage.nodes, *target, &MountedStageNode::occurrence);
    if (found == stage.nodes.end())
        return std::nullopt;
    for (const auto& attachment : found->attachments)
        if (const auto* model = std::get_if<Model>(&attachment))
            if (const auto index = model->resolve_motion_channel(channel))
                return std::pair{static_cast<std::size_t>(found - stage.nodes.begin()), *index};
    return std::nullopt;
}
} // namespace

DiagnosticResult<ModelClipRequest>
resolve_motion_model_clip(const Model& model, const MotionModelClip& clip, double weight)
{
    using R = DiagnosticResult<ModelClipRequest>;
    const auto index =
        clip.clip ? model.resolve_clip(*clip.clip, clip.asset) : std::optional<std::uint32_t>{0};
    if (!index || !model.clip_definition(*index, clip.asset))
        return R::failure({"motion.clip_target", "Unknown or incompatible VRMA clip in Asset '" +
                                                     clip.asset.text() + "'."});
    ModelLayerSettings layer{clip.additive ? ModelLayerMode::Additive : ModelLayerMode::Override,
                             weight};
    if (clip.layer_mask) {
        if (model.character) {
            const auto mask = model.character->masks.find(*clip.layer_mask);
            if (mask == model.character->masks.end())
                return R::failure({"motion.clip_mask", "Unknown Character Model layer mask."});
            layer.mask = mask->second;
        } else if (const auto node = model.resolve_character_mask_node(*clip.layer_mask)) {
            layer.mask.insert(*node);
        } else {
            return R::failure({"motion.clip_mask", "Unknown Model layer mask node."});
        }
    }
    return R::success({*index, clip.loop, ModelClock::Ambient, 1., false, clip.layer,
                       std::move(layer), clip.asset});
}

std::map<StageOccurrenceId, std::set<AssetId>>
mounted_motion_clip_assets(const StageSnapshot& snapshot, const MountedStage& stage)
{
    std::map<StageOccurrenceId, std::set<AssetId>> assets;
    if (stage.space != StageSpace::World3D)
        return assets;
    for (const auto& node : stage.nodes) {
        if (node.motion.empty() && !snapshot.desired_motion.contains(node.key))
            continue;
        const auto tracks = resolve_node_ambient_motions(snapshot, stage, node);
        if (!tracks)
            continue;
        for (const auto& [id, track, kind] : tracks.value())
            for (const auto& clip : motion_track_clips(track)) {
                const auto occurrence =
                    resolve_motion_target_occurrence(stage, node.occurrence, kind, clip.target);
                if (const auto* avatar =
                        occurrence ? avatar_motion_target(stage, *occurrence) : nullptr;
                    avatar && avatar_motion_model(*avatar))
                    assets[avatar->occurrence].insert(clip.asset);
            }
    }
    return assets;
}

std::pair<std::string, std::string> attachment_motion_error(MotionProperty property)
{
    if (property == MotionProperty::StageParameter)
        return {"motion.parameter_target",
                "Motion Track parameter requires a matching Compositing or Deformation target"};
    return {"motion.light_target", "Light Motion Track requires a compatible Light attachment"};
}

Result<void, Diagnostics> validate_attachment_motion_targets(const MountedStage& stage,
                                                             StageOccurrenceId binding_node,
                                                             MotionTrackRefKind track_kind,
                                                             const MotionTrack& track)
{
    auto channels = motion_track_channels(track);
    if (!channels)
        return Result<void, Diagnostics>::failure(channels.error());
    bool has_inputs = false;
    for (const auto& channel : channels.value()) {
        if (channel.property == MotionProperty::CompositionInput)
            has_inputs = true;
        if (is_avatar_motion_property(channel.property)) {
            const auto occurrence =
                resolve_motion_target_occurrence(stage, binding_node, track_kind, channel.target);
            const auto* node = occurrence ? avatar_motion_target(stage, *occurrence) : nullptr;
            const auto* model = node ? avatar_motion_model(*node) : nullptr;
            if (!model && dormant_cast_anchor(stage, node, occurrence))
                continue;
            if (!model || !model->playback_catalog->vrm_expression_keys)
                return Result<void, Diagnostics>::failure(
                    {{.code = "motion.avatar_target",
                      .message = "Avatar Motion Track needs a VRM Model or a unique active Stage "
                                 "cast Character."}});
            if (channel.property == MotionProperty::CharacterExpression &&
                !(model->character
                      ? model->character->motion_expressions.contains(channel.parameter)
                      : model->playback_catalog->vrm_expression_keys->contains(channel.parameter)))
                return Result<void, Diagnostics>::failure(
                    {{.code = "motion.expression_target",
                      .message = "Unknown Expression '" + channel.parameter +
                                 "' for Motion Track target."}});
            continue;
        }
        if (!is_attachment_motion_property(channel.property))
            continue;
        const auto target =
            resolve_motion_target_occurrence(stage, binding_node, track_kind, channel.target);
        const auto found =
            target ? std::ranges::find(stage.nodes, *target, &MountedStageNode::occurrence)
                   : stage.nodes.end();
        if (found == stage.nodes.end() ||
            !supports_motion_channel(found->attachments, found->flatten, channel)) {
            auto [code, message] = attachment_motion_error(channel.property);
            return Result<void, Diagnostics>::failure({{std::move(code), std::move(message)}});
        }
    }
    if (has_inputs) {
        const auto writers = motion_track_input_writers(track);
        if (!writers)
            return Result<void, Diagnostics>::failure(writers.error());
        for (const auto& writer : writers.value()) {
            const auto target = resolve_motion_target_occurrence(stage, binding_node, track_kind,
                                                                 writer.channel.target);
            std::optional<std::size_t> index;
            if (target)
                index = static_cast<std::size_t>(
                    std::ranges::find(stage.nodes, *target, &MountedStageNode::occurrence) -
                    stage.nodes.begin());
            if (auto checked = validate_motion_input_target(stage.input_routes, index, writer);
                !checked)
                return checked;
        }
    }
    if (std::ranges::any_of(channels.value(), [](const auto& channel) {
            return channel.property == MotionProperty::ModelClip;
        }))
        for (const auto& clip : motion_track_clips(track)) {
            const auto target =
                resolve_motion_target_occurrence(stage, binding_node, track_kind, clip.target);
            const auto* avatar = target ? avatar_motion_target(stage, *target) : nullptr;
            const auto* model = avatar ? avatar_motion_model(*avatar) : nullptr;
            if (!model && dormant_cast_anchor(stage, avatar, target))
                continue;
            if (!model)
                return Result<void, Diagnostics>::failure(
                    {{"motion.clip_target", "Model Clip requires a mounted VRM Model."}});
            auto request = resolve_motion_model_clip(*model, clip, clip.weight);
            if (!request)
                return Result<void, Diagnostics>::failure({request.error()});
            ModelPlayback probe;
            if (auto checked = probe.play(*model->playback_catalog, std::move(request).value());
                !checked)
                return Result<void, Diagnostics>::failure({checked.error()});
        }
    return Result<void, Diagnostics>::success();
}

Result<PreparedMotionTrack, Diagnostics>
prepare_mounted_motion_track(const MountedStage& stage, StageOccurrenceId binding_node,
                             MotionTrackRefKind track_kind, const MotionTrack& track)
{
    auto targets = validate_attachment_motion_targets(stage, binding_node, track_kind, track);
    if (!targets)
        return Result<PreparedMotionTrack, Diagnostics>::failure(targets.error());
    return prepare_motion_track(track, [&](const MotionChannel& channel) {
        return resolve_model_channel(stage, binding_node, track_kind, channel);
    });
}

namespace {
const ModelMotionPhase* find_phase(const ModelMotionPhases& entries, const AmbientMotionEntryId& id)
{
    const auto found = entries.find(id);
    return found == entries.end() ? nullptr : &found->second;
}
} // namespace

std::vector<AmbientMotionConflict> ambient_motion_conflicts(const StageSnapshot& snapshot,
                                                            const MountedStage& stage)
{
    // Model selectors may be aliases, so a Model channel compares by its resolved index.
    using Channel =
        std::tuple<StageOccurrenceId, MotionProperty, std::string, std::optional<std::uint32_t>>;
    std::map<Channel, std::pair<const MountedStageNode*, AmbientMotionEntryId>> writers;
    std::set<AmbientMotionConflict> conflicts;
    for (const auto& node : stage.nodes) {
        const auto resolved = resolve_node_ambient_motions(snapshot, stage, node);
        if (!resolved)
            continue;
        for (const auto& [entry, track, kind] : resolved.value()) {
            const auto channels = motion_track_channels(track);
            if (!channels)
                continue;
            for (const auto& channel : channels.value()) {
                if (track.blend != MotionBlend::Replace &&
                    channel.property != MotionProperty::ModelClip)
                    continue;
                auto target =
                    resolve_motion_target_occurrence(stage, node.occurrence, kind, channel.target);
                if (!target)
                    continue;
                if (is_avatar_motion_property(channel.property)) {
                    const auto* avatar = avatar_motion_target(stage, *target);
                    if (!avatar)
                        continue;
                    target = avatar->occurrence;
                }
                std::optional<std::uint32_t> index;
                if (channel.model_node) {
                    const auto model = resolve_model_channel(stage, node.occurrence, kind, channel);
                    if (!model)
                        continue;
                    index = model->second;
                }
                const std::pair writer{&node, entry};
                const auto [previous, inserted] = writers.try_emplace(
                    {*target, channel.property, channel.parameter, index}, writer);
                if (inserted || previous->second == writer)
                    continue;
                conflicts.insert(
                    {node.key, entry, previous->second.first->key, previous->second.second});
                previous->second = writer;
            }
        }
    }
    return {conflicts.begin(), conflicts.end()};
}

Result<void, Diagnostics>
StageOccurrences::bind_model_motion_phases(const ModelMotionPhaseState& phases)
{
    using R = Result<void, Diagnostics>;
    ModelMotionPhaseState mounted;
    for (const auto& stage : m_snapshot.stages)
        for (const auto& node : stage.nodes) {
            auto resolved = resolve_node_ambient_motions(m_snapshot, stage, node);
            if (!resolved)
                return R::failure(resolved.error());
            const auto saved = phases.find(node.key);
            for (const auto& [entry, track, kind] : resolved.value()) {
                const auto channels = motion_track_channels(track);
                if (!channels)
                    return R::failure(channels.error());
                bool model_targeted = false;
                for (const auto& channel : channels.value()) {
                    if (!channel.model_node)
                        continue;
                    model_targeted = true;
                    const auto target =
                        resolve_model_channel(stage, node.occurrence, kind, channel);
                    if (!target)
                        return R::failure({{"motion.model_target_invalid",
                                            "Model Motion Track target is unavailable."}});
                    if (track.clock != LayoutClockDomain::Gameplay &&
                        channel.property != MotionProperty::ModelMorphWeight)
                        for (const auto& attachment : stage.nodes[target->first].attachments)
                            if (const auto* model = std::get_if<Model>(&attachment);
                                model && model->playback_catalog &&
                                model->playback_catalog->gameplay_tracked_ancestors.contains(
                                    target->second))
                                return R::failure({{"motion.model_ambient_tracked_region",
                                                    "Unscaled Model Motion Track targets "
                                                    "gameplay-tracked ancestry."}});
                }
                if (!model_targeted || track.clock != LayoutClockDomain::Gameplay)
                    continue;
                // Modal activity and Shell mounts have no durable owner in Save V1.
                if ((m_snapshot.activity && m_snapshot.activity->mount == node.key.mount) ||
                    std::holds_alternative<ShellPresentationOwner>(node.key.mount.owner))
                    continue;
                ModelMotionPhase phase{{kind, track.id}, track.playback_rate, 0};
                if (const auto found =
                        saved == phases.end() ? nullptr : find_phase(saved->second, entry)) {
                    if (found->track != phase.track ||
                        found->playback_rate != phase.playback_rate || found->elapsed_us < 0)
                        return R::failure(
                            {{"motion.model_phase_invalid",
                              "Saved Model Motion phase does not match the binding."}});
                    phase = *found;
                }
                mounted[node.key].emplace(entry, std::move(phase));
            }
        }
    m_snapshot.model_motion_phases = std::move(mounted);
    return R::success();
}

std::optional<StageNodeChannel> stage_node_channel(const MotionChannel& channel) noexcept
{
    if (channel.model_node)
        return std::nullopt;
    switch (channel.property) {
    case MotionProperty::Position:
        return StageNodeChannel::Position;
    case MotionProperty::Rotation:
        return StageNodeChannel::Rotation;
    case MotionProperty::Scale:
        return StageNodeChannel::Scale;
    default:
        return std::nullopt;
    }
}

bool motion_channel_superseded(const MountedStage& stage, StageOccurrenceId target,
                               const MotionChannel& channel, std::uint64_t serial) noexcept
{
    const auto written =
        serial == unowned_motion_serial ? std::nullopt : stage_node_channel(channel);
    if (!written)
        return false;
    const auto node = std::ranges::find(stage.nodes, target, &MountedStageNode::occurrence);
    return node != stage.nodes.end() &&
           node->channel_writes.superseded(*written, serial, StageChannelWriter::Motion);
}

void accumulate_motion_track_sample(const MountedStage& stage, StageOccurrenceId binding_node,
                                    MotionTrackRefKind track_kind,
                                    const MotionTrackSampleView& sample, bool as_finite,
                                    StageMotionNodeSamples& out, std::uint64_t serial)
{
    if (!sample.clips.empty()) {
        std::map<StageOccurrenceId, unsigned> seen_layers;
        for (const auto& [clip, seconds, weight] : sample.clips) {
            const auto occurrence =
                resolve_motion_target_occurrence(stage, binding_node, track_kind, clip->target);
            const auto* target = occurrence ? avatar_motion_target(stage, *occurrence) : nullptr;
            if (!target)
                continue;
            auto& clips = out.eval.avatar_motion[target->occurrence].clips;
            auto& seen = seen_layers[target->occurrence];
            const auto bit = 1u << clip->layer;
            if (!(seen & bit)) {
                std::erase_if(clips, [&](const auto& previous) {
                    return previous.finite == as_finite &&
                           previous.sample.clip.layer == clip->layer;
                });
                seen |= bit;
            }
            clips.push_back({{*clip, seconds, weight}, as_finite});
        }
    }
    for (const auto& [channel_ptr, ch_sample] : sample.channels) {
        const auto& channel = *channel_ptr;
        const auto resolved =
            resolve_motion_target_occurrence(stage, binding_node, track_kind, channel.target);
        if (!resolved)
            continue;
        const auto occ = *resolved;
        if (motion_channel_superseded(stage, occ, channel, serial))
            continue;
        if (is_avatar_motion_property(channel.property)) {
            const auto* target = avatar_motion_target(stage, occ);
            if (!target)
                continue;
            auto& avatar = out.eval.avatar_motion[target->occurrence];
            if (channel.property == MotionProperty::CharacterExpression) {
                auto& expression = avatar.expressions[channel.parameter];
                const auto weight = std::get<double>(ch_sample.value);
                if (sample.blend == MotionBlend::Additive)
                    expression.additive += weight;
                else if (as_finite)
                    expression.finite = weight;
                else
                    expression.replace = weight;
            } else {
                const auto& offset = std::get<std::array<double, 2>>(ch_sample.value);
                avatar.eyes.yaw_deg += static_cast<float>(offset[0]);
                avatar.eyes.pitch_deg += static_cast<float>(offset[1]);
                avatar.has_eyes = true;
            }
            continue;
        }
        if (channel.model_node) {
            const auto model = resolve_model_channel(stage, binding_node, track_kind, channel);
            if (!model)
                continue; // Mounted preparation rejects unresolved channels.
            if (channel.property == MotionProperty::ModelMorphWeight) {
                const auto value = std::get<double>(ch_sample.value);
                if (sample.blend == MotionBlend::Additive)
                    out.eval.model_morph_motion_additive[occ][*channel.model_node] += value;
                else if (as_finite)
                    out.eval.model_morph_motion_finite[occ][*channel.model_node] = value;
                else {
                    // resolve_motion_channel returns the first key for this set of morph targets.
                    for (const auto& attachment : stage.nodes[model->first].attachments)
                        if (const auto* target = std::get_if<Model>(&attachment);
                            target && target->playback_catalog) {
                            const auto& keys = target->playback_catalog->morph_keys;
                            const auto& key = std::next(keys.begin(), model->second)->first;
                            out.eval.model_morph_motion_replace[occ][key] = value;
                            break;
                        }
                }
                continue;
            }
            auto& target = sample.blend == MotionBlend::Additive
                               ? out.eval.model_motion_additive[occ][model->second]
                           : as_finite ? out.eval.model_motion_finite[occ][model->second]
                                       : out.eval.model_motion_replace[occ][model->second];
            accumulate_transform_channel(target, channel.property, ch_sample.value, sample.blend);
            continue;
        }
        if (channel.property == MotionProperty::Visible) {
            out.eval.visibility[occ] = std::get<bool>(ch_sample.value);
            continue;
        }
        if (channel.property == MotionProperty::TextReveal) {
            out.text_reveal[occ] = std::get<double>(ch_sample.value);
            continue;
        }
        if (channel.property == MotionProperty::Opacity) {
            const double value = std::get<double>(ch_sample.value);
            auto& opacity = out.opacity[occ];
            if (sample.blend == MotionBlend::Replace)
                opacity.replace = value;
            else
                opacity.additive += value;
            continue;
        }
        if (channel.property == MotionProperty::MaterialParameter) {
            auto& parameters = out.material_parameters[occ];
            const auto position =
                sample.blend == MotionBlend::Additive
                    ? parameters.end()
                    : std::ranges::find(parameters, MotionBlend::Additive,
                                        &StageMotionNodeSamples::MaterialSample::blend);
            parameters.insert(position, {sample.blend, channel.parameter, ch_sample.value});
            continue;
        }
        if (channel.property == MotionProperty::CompositionInput) {
            auto& input = out.eval.input_motion[occ][channel.parameter];
            if (sample.blend == MotionBlend::Additive)
                input.additive = input.additive ? add_input_values(*input.additive, ch_sample.value)
                                                : ch_sample.value;
            else if (as_finite) {
                input.finite = ch_sample.value;
                input.ease.reset();
            } else
                input.replace = ch_sample.value;
            continue;
        }
        if (channel.property == MotionProperty::StageParameter) {
            auto& layer = sample.blend == MotionBlend::Additive ? out.eval.parameter_motion_additive
                          : as_finite                           ? out.eval.parameter_motion_finite
                                                                : out.eval.parameter_motion_replace;
            const auto value = stage_parameter_value(ch_sample.value);
            if (!value)
                continue;
            auto& parameters = layer[occ];
            if (const auto existing = parameters.find(channel.parameter);
                sample.blend == MotionBlend::Additive && existing != parameters.end())
                existing->second = add_stage_parameter(existing->second, *value);
            else
                parameters.insert_or_assign(channel.parameter, *value);
            continue;
        }
        if (is_light_motion_property(channel.property)) {
            auto& layer = sample.blend == MotionBlend::Additive ? out.eval.light_motion_additive
                          : as_finite                           ? out.eval.light_motion_finite
                                                                : out.eval.light_motion_replace;
            auto& channels = layer[occ];
            const auto existing = channels.find(channel.property);
            if (sample.blend == MotionBlend::Additive && existing != channels.end()) {
                auto blended = blend_motion_value(channel.property, existing->second,
                                                  ch_sample.value, sample.blend);
                if (blended)
                    existing->second = std::move(blended).value();
            } else
                channels.insert_or_assign(channel.property, ch_sample.value);
            continue;
        }
        if (ch_sample.space == MotionSpace::Viewport) {
            auto& osc = out.viewport_oscillation[occ];
            if (channel.property == MotionProperty::Position) {
                const auto v = std::get<Vec3>(ch_sample.value);
                if (sample.blend == MotionBlend::Replace)
                    osc.replace_translation = {v.x, v.y};
                else {
                    osc.additive_translation.x += v.x;
                    osc.additive_translation.y += v.y;
                }
            } else if (channel.property == MotionProperty::Scale) {
                const auto v = std::get<Vec3>(ch_sample.value);
                if (sample.blend == MotionBlend::Replace)
                    osc.replace_scale = {v.x, v.y};
                else {
                    osc.additive_scale.x *= v.x;
                    osc.additive_scale.y *= v.y;
                }
            }
            continue;
        }
        auto& target = sample.blend == MotionBlend::Additive ? out.eval.motion_additive[occ]
                       : as_finite                           ? out.eval.finite[occ]
                                                             : out.eval.motion_replace[occ];
        accumulate_transform_channel(target, channel.property, ch_sample.value, sample.blend);
    }
}

namespace {
std::chrono::microseconds logical_motion_time(const LogicalStageMotionClock& clock,
                                              LayoutClockDomain domain)
{
    return domain == LayoutClockDomain::Gameplay ? clock.gameplay_time
                                                 : clock.unscaled_presentation_time;
}
} // namespace

void LogicalStageMotionTimeline::reconcile(const StageSnapshot* snapshot,
                                           const LogicalStageMotionClock& clock)
{
    auto previous = std::move(m_tracks);
    m_tracks.clear();
    m_diagnostics.clear();
    if (!snapshot)
        return;
    for (const auto& stage : snapshot->stages) {
        for (const auto& node : stage.nodes) {
            auto resolved = resolve_node_ambient_motions(*snapshot, stage, node);
            if (!resolved) {
                append_diagnostics(m_diagnostics, std::move(resolved).error());
                continue;
            }
            const auto previous_entries = previous.find(node.occurrence);
            std::vector<Entry> entries;
            entries.reserve(resolved.value().size());
            for (auto& [id, track, kind] : resolved.value()) {
                const auto now = logical_motion_time(clock, track.clock);
                Entry* old = nullptr;
                if (previous_entries != previous.end())
                    if (const auto found =
                            std::ranges::find(previous_entries->second, id, &Entry::id);
                        found != previous_entries->second.end() && found->mount == stage.key &&
                        found->track == track && found->kind == kind && now >= found->started_at)
                        old = &*found;
                const auto channels = motion_track_channels(track);
                if (!channels) {
                    append_diagnostics(m_diagnostics, channels.error());
                    continue;
                }
                const bool model_targeted = std::ranges::any_of(
                    channels.value(), [](const auto& c) { return c.model_node.has_value(); });
                if (old && !model_targeted) {
                    auto light_targets =
                        validate_attachment_motion_targets(stage, node.occurrence, kind, track);
                    if (!light_targets) {
                        append_diagnostics(m_diagnostics, light_targets.error());
                        continue;
                    }
                    entries.push_back(std::move(*old));
                    continue;
                }
                auto prepared = prepare_mounted_motion_track(stage, node.occurrence, kind, track);
                if (!prepared) {
                    append_diagnostics(m_diagnostics, std::move(prepared).error());
                    continue;
                }
                entries.push_back({id, stage.key, std::move(track), kind,
                                   old ? old->started_at : now, std::move(prepared).value()});
            }
            if (!entries.empty())
                m_tracks.emplace(node.occurrence, std::move(entries));
        }
    }
}

Result<StageEvaluationSamples, Diagnostics>
LogicalStageMotionTimeline::sample(const StageSnapshot& snapshot,
                                   const LogicalStageMotionClock& clock) const
{
    using Result = core::Result<StageEvaluationSamples, Diagnostics>;
    StageMotionNodeSamples samples;
    auto result = sample_into(snapshot, clock, samples);
    if (!result)
        return Result::failure(std::move(result).error());
    return Result::success(std::move(samples.eval));
}

Result<void, Diagnostics>
LogicalStageMotionTimeline::sample_into(const StageSnapshot& snapshot,
                                        const LogicalStageMotionClock& clock,
                                        StageMotionNodeSamples& samples) const
{
    using Result = core::Result<void, Diagnostics>;
    if (!m_diagnostics.empty())
        return Result::failure(m_diagnostics);
    samples.begin_ambient_sample();
    // Node order decides which replace track wins. Occurrence IDs do not follow it.
    for (const auto& stage : snapshot.stages) {
        if (m_tracks.empty())
            break;
        for (const auto& node : stage.nodes) {
            const auto found = m_tracks.find(node.occurrence);
            if (found == m_tracks.end())
                continue;
            const auto phases = snapshot.model_motion_phases.find(node.key);
            for (const auto& entry : found->second) {
                auto elapsed = logical_motion_time(clock, entry.track.clock) - entry.started_at;
                if (phases != snapshot.model_motion_phases.end())
                    if (const auto* phase = find_phase(phases->second, entry.id))
                        elapsed = std::chrono::microseconds{phase->elapsed_us};
                auto sampled = entry.prepared.sample_at(
                    std::max(0.0, std::chrono::duration<double, std::milli>(elapsed).count()));
                if (!sampled)
                    return Result::failure(std::move(sampled).error());
                accumulate_motion_track_sample(stage, node.occurrence, entry.kind, sampled.value(),
                                               false, samples);
            }
        }
    }
    samples.finish_ambient_sample();
    for (const auto& stage : snapshot.stages)
        resolve_stage_input_motion(stage, samples);
    return Result::success();
}

} // namespace noveltea::core
