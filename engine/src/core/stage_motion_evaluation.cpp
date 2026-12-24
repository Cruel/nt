#include "noveltea/core/stage_motion.hpp"

#include <algorithm>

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

} // namespace

Result<std::optional<std::pair<MotionTrack, MotionTrackRefKind>>, Diagnostics>
resolve_node_ambient_motion(const StageSnapshot& snapshot, const MountedStage& stage,
                            const MountedStageNode& node)
{
    using Result =
        core::Result<std::optional<std::pair<MotionTrack, MotionTrackRefKind>>, Diagnostics>;
    std::optional<BoundStageNodeMotion> binding;
    if (const auto desired = snapshot.desired_motion.find(node.key);
        desired != snapshot.desired_motion.end()) {
        if (std::holds_alternative<DisabledStageNodeMotion>(desired->second))
            return Result::success(std::nullopt);
        binding = std::get<BoundStageNodeMotion>(desired->second);
    } else if (node.motion && node.motion->track) {
        binding = BoundStageNodeMotion{{MotionTrackRefKind::Record, *node.motion->track},
                                       node.motion->enabled,
                                       node.motion->playback_rate};
    }
    if (binding) {
        const auto& bound = *binding;
        if (!bound.enabled)
            return Result::success(std::nullopt);
        std::optional<MotionTrack> track;
        if (bound.track.kind == MotionTrackRefKind::Record) {
            if (const auto it = snapshot.motion_tracks.find(bound.track.id);
                it != snapshot.motion_tracks.end())
                track = it->second;
        } else if (const auto* comp_id = std::get_if<CompositionId>(&node.authored.record)) {
            if (const auto it = stage.composition_motion_tracks.find(*comp_id);
                it != stage.composition_motion_tracks.end()) {
                const auto found = std::ranges::find(it->second, bound.track.id, &MotionTrack::id);
                if (found != it->second.end())
                    track = *found;
            }
        } else {
            const auto found =
                std::ranges::find(stage.motion_tracks, bound.track.id, &MotionTrack::id);
            if (found != stage.motion_tracks.end())
                track = *found;
        }
        if (!track)
            return Result::failure({{.code = "motion.missing_track",
                                     .message = "Ambient Motion Track could not be resolved: " +
                                                bound.track.id.text()}});
        track->playback_rate = bound.playback_rate;
        auto checked = validate_motion_track(*track);
        if (!checked)
            return Result::failure(std::move(checked).error());
        return Result::success(std::pair{std::move(*track), bound.track.kind});
    }
    if (node.ambient_motion) {
        auto checked = validate_motion_track(*node.ambient_motion);
        if (!checked)
            return Result::failure(std::move(checked).error());
        return Result::success(std::pair{*node.ambient_motion, MotionTrackRefKind::Record});
    }
    return Result::success(std::nullopt);
}

Result<StageMotionNodeSamples, Diagnostics>
sample_static_stage_motion(const StageSnapshot& snapshot, const MountedStage& stage,
                           double elapsed_ms)
{
    using Result = core::Result<StageMotionNodeSamples, Diagnostics>;
    StageMotionNodeSamples samples;
    std::map<StageOccurrenceId, const MountedStageNode*> ordered;
    for (const auto& node : stage.nodes)
        ordered.emplace(node.occurrence, &node);
    for (const auto& [occurrence, node] : ordered) {
        auto resolved = resolve_node_ambient_motion(snapshot, stage, *node);
        if (!resolved)
            return Result::failure(std::move(resolved).error());
        if (!resolved.value())
            continue;
        const auto& [track, kind] = *resolved.value();
        auto targets = validate_text_reveal_targets(stage, occurrence, kind, track);
        if (!targets)
            return Result::failure(std::move(targets).error());
        auto prepared = prepare_mounted_motion_track(stage, occurrence, kind, track);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
        auto sampled = prepared.value().sample_at(elapsed_ms);
        if (!sampled)
            return Result::failure(std::move(sampled).error());
        accumulate_motion_track_sample(stage, occurrence, kind, sampled.value(), false, samples);
    }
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
    for (const auto& channel : channels.value()) {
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

Result<void, Diagnostics>
StageOccurrences::bind_model_motion_phases(const ModelMotionPhaseState& phases)
{
    using R = Result<void, Diagnostics>;
    ModelMotionPhaseState mounted;
    for (const auto& stage : m_snapshot.stages)
        for (const auto& node : stage.nodes) {
            auto resolved = resolve_node_ambient_motion(m_snapshot, stage, node);
            if (!resolved)
                return R::failure(resolved.error());
            if (!resolved.value())
                continue;
            const auto& [track, kind] = *resolved.value();
            const auto channels = motion_track_channels(track);
            if (!channels)
                return R::failure(channels.error());
            bool model_targeted = false;
            for (const auto& channel : channels.value()) {
                if (!channel.model_node)
                    continue;
                model_targeted = true;
                const auto target = resolve_model_channel(stage, node.occurrence, kind, channel);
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
            if (const auto found = phases.find(node.key); found != phases.end()) {
                if (found->second.track != phase.track ||
                    found->second.playback_rate != phase.playback_rate ||
                    found->second.elapsed_us < 0)
                    return R::failure({{"motion.model_phase_invalid",
                                        "Saved Model Motion phase does not match the binding."}});
                phase = found->second;
            }
            mounted.emplace(node.key, std::move(phase));
        }
    m_snapshot.model_motion_phases = std::move(mounted);
    return R::success();
}

void accumulate_motion_track_sample(const MountedStage& stage, StageOccurrenceId binding_node,
                                    MotionTrackRefKind track_kind,
                                    const MotionTrackSampleView& sample, bool as_finite,
                                    StageMotionNodeSamples& out)
{
    for (const auto& [channel_ptr, ch_sample] : sample.channels) {
        const auto& channel = *channel_ptr;
        const auto resolved =
            resolve_motion_target_occurrence(stage, binding_node, track_kind, channel.target);
        if (!resolved)
            continue;
        const auto occ = *resolved;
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
                else
                    out.eval.model_morph_motion_replace[occ][*channel.model_node] = value;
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
            const double val = std::get<double>(ch_sample.value);
            if (sample.blend == MotionBlend::Replace) {
                out.opacity[occ] = {MotionBlend::Replace, val};
            } else if (const auto existing = out.opacity.find(occ); existing != out.opacity.end()) {
                existing->second.second += val;
            } else {
                out.opacity[occ] = {MotionBlend::Additive, val};
            }
            continue;
        }
        if (channel.property == MotionProperty::MaterialParameter) {
            out.material_parameters[occ].push_back(
                {sample.blend, channel.parameter, ch_sample.value});
            continue;
        }
        if (channel.property == MotionProperty::StageParameter) {
            auto& layer = sample.blend == MotionBlend::Additive ? out.eval.parameter_motion_additive
                          : as_finite                           ? out.eval.parameter_motion_finite
                                                                : out.eval.parameter_motion_replace;
            auto value = std::visit(
                [](const auto& v) -> std::optional<StageParameterValue> {
                    using T = std::decay_t<decltype(v)>;
                    if constexpr (std::is_same_v<T, double> ||
                                  std::is_same_v<T, std::array<double, 2>>)
                        return v;
                    else
                        return std::nullopt;
                },
                ch_sample.value);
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
                osc.translation.x += v.x;
                osc.translation.y += v.y;
            } else if (channel.property == MotionProperty::Scale) {
                const auto v = std::get<Vec3>(ch_sample.value);
                osc.scale.x *= v.x;
                osc.scale.y *= v.y;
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
            auto resolved = resolve_node_ambient_motion(*snapshot, stage, node);
            if (!resolved) {
                append_diagnostics(m_diagnostics, std::move(resolved).error());
                continue;
            }
            if (!resolved.value())
                continue;
            auto& [track, kind] = *resolved.value();
            const auto now = logical_motion_time(clock, track.clock);
            const auto old = previous.find(node.occurrence);
            const bool retained = old != previous.end() && old->second.mount == stage.key &&
                                  old->second.track == track && old->second.kind == kind &&
                                  now >= old->second.started_at;
            const auto channels = motion_track_channels(track);
            if (!channels) {
                append_diagnostics(m_diagnostics, channels.error());
                continue;
            }
            const bool model_targeted = std::ranges::any_of(
                channels.value(), [](const auto& c) { return c.model_node.has_value(); });
            if (retained && !model_targeted) {
                auto light_targets =
                    validate_attachment_motion_targets(stage, node.occurrence, kind, track);
                if (!light_targets) {
                    append_diagnostics(m_diagnostics, light_targets.error());
                    continue;
                }
                m_tracks.emplace(node.occurrence, std::move(old->second));
                continue;
            }
            auto prepared = prepare_mounted_motion_track(stage, node.occurrence, kind, track);
            if (!prepared) {
                append_diagnostics(m_diagnostics, std::move(prepared).error());
                continue;
            }
            m_tracks.emplace(node.occurrence, Entry{stage.key, std::move(track), kind,
                                                    retained ? old->second.started_at : now,
                                                    std::move(prepared).value()});
        }
    }
}

Result<StageEvaluationSamples, Diagnostics>
LogicalStageMotionTimeline::sample(const StageSnapshot& snapshot,
                                   const LogicalStageMotionClock& clock) const
{
    using Result = core::Result<StageEvaluationSamples, Diagnostics>;
    if (!m_diagnostics.empty())
        return Result::failure(m_diagnostics);
    StageMotionNodeSamples samples;
    for (const auto& [occurrence, entry] : m_tracks) {
        const auto stage = std::ranges::find(snapshot.stages, entry.mount, &MountedStage::key);
        if (stage == snapshot.stages.end())
            continue;
        auto elapsed = logical_motion_time(clock, entry.track.clock) - entry.started_at;
        const auto node =
            std::ranges::find(stage->nodes, occurrence, &MountedStageNode::occurrence);
        if (node != stage->nodes.end())
            if (const auto phase = snapshot.model_motion_phases.find(node->key);
                phase != snapshot.model_motion_phases.end())
                elapsed = std::chrono::microseconds{phase->second.elapsed_us};
        auto sampled = entry.prepared.sample_at(
            std::max(0.0, std::chrono::duration<double, std::milli>(elapsed).count()));
        if (!sampled)
            return Result::failure(std::move(sampled).error());
        accumulate_motion_track_sample(*stage, occurrence, entry.kind, sampled.value(), false,
                                       samples);
    }
    return Result::success(std::move(samples.eval));
}

} // namespace noveltea::core
