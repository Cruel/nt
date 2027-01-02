#pragma once

#include "noveltea/script/stage_controller_context.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/stage_transition.hpp"

#include <functional>

namespace noveltea::host {

// Answers Controller projection and picking from one Stage backend. Both backends must outlive it.
class StageControllerOutputSource final : public script::StageControllerOutputs {
public:
    // `input_blocked` is true while Screen UI above the Stage takes all gameplay input. `displayed`
    // is true while an admitted display shows a surface at one of its pixels. A preview has no
    // transitions and no displays.
    using Displayed = std::function<bool(const core::StageOutputSnapshot&, Vec2 pixel, Rect)>;
    explicit StageControllerOutputSource(const StagePresentationBackend& stages,
                                         const StageTransitionBackend* transitions = nullptr,
                                         std::function<bool()> input_blocked = {},
                                         Displayed displayed = {});

    [[nodiscard]] std::optional<Rect>
    viewport(const core::StageOutputSnapshot& output) const override;
    [[nodiscard]] bool animates_view(const core::StageOutputSnapshot& output) const override;
    [[nodiscard]] std::optional<core::StageViewOverride>
    displayed_view(const core::StageOutputSnapshot& output, const core::StageViewOverride& live,
                   const core::StageEvaluationSamples& samples) const override;
    [[nodiscard]] std::optional<Hit> pick(const core::StageSnapshot& snapshot,
                                          const core::StageEvaluationSamples& samples,
                                          const core::StageOutputSnapshot& output,
                                          Vec2 position) const override;

private:
    const StagePresentationBackend& m_stages;
    const StageTransitionBackend* m_transitions;
    std::function<bool()> m_input_blocked;
    Displayed m_displayed;
};

} // namespace noveltea::host
