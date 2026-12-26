#pragma once
#ifndef NOVELTEA_CORE_SPATIAL_STAGE_PERSISTENCE_HPP
#define NOVELTEA_CORE_SPATIAL_STAGE_PERSISTENCE_HPP

#include "noveltea/core/save_state.hpp"
#include "noveltea/core/spatial_stage.hpp"

namespace noveltea::core {

class SessionState;

[[nodiscard]] Result<SavedStageDesiredState, Diagnostics>
save_stage_desired_state(const StageDesiredState& desired, const SessionState& session,
                         const SavedFrameMap& frames);

struct RestoredStageDesiredState {
    StageDesiredState desired;
    Diagnostics diagnostics;
};

[[nodiscard]] RestoredStageDesiredState
restore_stage_desired_state(const SavedStageDesiredState& saved, const StageOccurrences& mounted,
                            const SessionState& session, const RestoredFrameMap& frames);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SPATIAL_STAGE_PERSISTENCE_HPP
