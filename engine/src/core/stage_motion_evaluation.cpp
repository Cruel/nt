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
        auto prepared = prepare_motion_track(track);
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
        if (sample.blend == MotionBlend::Replace) {
            auto& target = as_finite ? out.eval.finite[occ] : out.eval.motion_replace[occ];
            if (channel.property == MotionProperty::Position)
                target.position = std::get<Vec3>(ch_sample.value);
            else if (channel.property == MotionProperty::Rotation)
                target.rotation = std::get<Quaternion>(ch_sample.value);
            else if (channel.property == MotionProperty::Scale)
                target.scale = std::get<Vec3>(ch_sample.value);
            else if (channel.property == MotionProperty::Pivot)
                target.pivot = std::get<Vec3>(ch_sample.value);
        } else {
            auto& target = out.eval.motion_additive[occ];
            if (channel.property == MotionProperty::Position) {
                const auto v = std::get<Vec3>(ch_sample.value);
                if (target.position)
                    target.position = Vec3{target.position->x + v.x, target.position->y + v.y,
                                           target.position->z + v.z};
                else
                    target.position = v;
            } else if (channel.property == MotionProperty::Rotation) {
                const auto q = std::get<Quaternion>(ch_sample.value);
                target.rotation = target.rotation ? multiply_quaternions(*target.rotation, q) : q;
            } else if (channel.property == MotionProperty::Scale) {
                const auto s = std::get<Vec3>(ch_sample.value);
                if (target.scale)
                    target.scale =
                        Vec3{target.scale->x * s.x, target.scale->y * s.y, target.scale->z * s.z};
                else
                    target.scale = s;
            }
        }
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
            if (old != previous.end() && old->second.mount == stage.key &&
                old->second.track == track && old->second.kind == kind &&
                now >= old->second.started_at) {
                m_tracks.emplace(node.occurrence, std::move(old->second));
                continue;
            }
            auto prepared = prepare_motion_track(track);
            if (!prepared) {
                append_diagnostics(m_diagnostics, std::move(prepared).error());
                continue;
            }
            m_tracks.emplace(node.occurrence, Entry{stage.key, std::move(track), kind, now,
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
        const auto elapsed = logical_motion_time(clock, entry.track.clock) - entry.started_at;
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
