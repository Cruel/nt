#include "host/stage_controller_outputs.hpp"

#include <algorithm>

namespace noveltea::host {

StageControllerOutputSource::StageControllerOutputSource(const StagePresentationBackend& stages,
                                                         const StageTransitionBackend* transitions,
                                                         std::function<bool()> input_blocked)
    : m_stages(stages), m_transitions(transitions), m_input_blocked(std::move(input_blocked))
{
}

std::optional<Rect>
StageControllerOutputSource::viewport(const core::StageOutputSnapshot& output) const
{
    const auto* frame = m_stages.frame();
    if (!frame)
        return std::nullopt;
    const auto realized = std::ranges::find_if(frame->outputs, [&](const auto& item) {
        return item.geometry.stage == output.stage && item.authored_index == output.authored_index;
    });
    return realized == frame->outputs.end() ? std::nullopt
                                            : std::optional{realized->geometry.viewport};
}

bool StageControllerOutputSource::animates_view(const core::StageOutputSnapshot& output) const
{
    return m_transitions && m_transitions->animates_view(output);
}

std::optional<core::StageViewOverride>
StageControllerOutputSource::displayed_view(const core::StageOutputSnapshot& output,
                                            const core::StageViewOverride& live,
                                            const core::StageEvaluationSamples& samples) const
{
    return m_transitions ? m_transitions->logical_view(output, live, samples) : std::nullopt;
}

std::optional<script::StageControllerOutputs::Hit>
StageControllerOutputSource::pick(const core::StageSnapshot& snapshot,
                                  const core::StageEvaluationSamples& samples, Vec2 position) const
{
    if (m_input_blocked && m_input_blocked())
        return std::nullopt;
    const auto view =
        [&](const core::StageOutputSnapshot& output) -> std::optional<core::StageViewOverride> {
        if (!animates_view(output))
            return std::nullopt;
        const auto stage =
            std::ranges::find(snapshot.stages, output.stage, &core::MountedStage::key);
        if (stage == snapshot.stages.end())
            return std::nullopt;
        const auto nodes = core::evaluate_stage(*stage, snapshot.desired, samples);
        if (!nodes)
            return std::nullopt;
        const auto camera =
            std::ranges::find(nodes.value(), output.camera, &core::EvaluatedStageNode::occurrence);
        if (camera == nodes.value().end())
            return std::nullopt;
        const auto lens =
            core::sample_camera_lens(*stage, output, samples, camera->transform.world);
        return lens ? displayed_view(output, {lens->projection, lens->world}, samples)
                    : std::nullopt;
    };
    auto hit = m_stages.pick_logical(snapshot, samples, view, position);
    return hit ? std::optional{Hit{hit->stage, hit->output, std::move(hit->hit)}} : std::nullopt;
}

} // namespace noveltea::host
