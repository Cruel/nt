#pragma once

#include "noveltea/script/stage_controller_context.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/stage_transition.hpp"

#include <functional>

namespace noveltea::host {

// Answers Controller projection and picking from one Stage backend. Both backends must outlive it.
class StageControllerOutputSource final : public script::StageControllerOutputs {
public:
    // `input_blocked` is true while Screen UI above the Stage takes all gameplay input. A preview
    // has no transitions.
    explicit StageControllerOutputSource(const StagePresentationBackend& stages,
                                         const StageTransitionBackend* transitions = nullptr,
                                         std::function<bool()> input_blocked = {});

    [[nodiscard]] std::optional<Rect>
    viewport(const core::StageOutputSnapshot& output) const override;
    [[nodiscard]] bool animates_view(const core::StageOutputSnapshot& output) const override;
    [[nodiscard]] std::optional<core::StageViewOverride>
    displayed_view(const core::StageOutputSnapshot& output, const core::StageViewOverride& live,
                   const core::StageEvaluationSamples& samples) const override;
    [[nodiscard]] std::optional<Hit> pick(const core::StageSnapshot& snapshot,
                                          const core::StageEvaluationSamples& samples,
                                          Vec2 position) const override;

private:
    const StagePresentationBackend& m_stages;
    const StageTransitionBackend* m_transitions;
    std::function<bool()> m_input_blocked;
};

} // namespace noveltea::host
