#pragma once

#include "noveltea/core/presentation_operation_contracts.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/runtime/runtime_command_types.hpp"

#include <map>
#include <optional>
#include <string>

namespace noveltea::runtime {

struct PreparedCompositionInputChange {
    core::CompositionInputs saved;
    // The named inputs whose picture can ease, without serials.
    core::CompositionInputEasing easing;
};

[[nodiscard]] core::CompositionInputs
merge_composition_inputs(core::CompositionInputs current, const CompositionInputChange& change);

// Expands `stage` with the changed inputs, which checks every value against the parameters it
// reaches. Changes nothing.
[[nodiscard]] core::Result<PreparedCompositionInputChange, core::Diagnostics>
prepare_composition_input_change(const core::SpatialDefinitions& spatial,
                                 const std::map<core::StageMountKey, core::Stage>& bound,
                                 const core::StageId& stage, const core::StageNodeKey& key,
                                 core::CompositionInputs current,
                                 const CompositionInputChange& change);

// Saves the change and gives its inputs and easing a new serial. A failure changes nothing.
[[nodiscard]] core::Result<core::CompositionInputEasing, core::Diagnostics>
commit_composition_input_change(const core::CompiledProject& project, core::SessionState& state,
                                const core::StageNodeKey& key, const CompositionInputChange& change,
                                PreparedCompositionInputChange prepared);

// Types script values by the contract of the mounted Composition.
[[nodiscard]] core::Result<CompositionInputChange, core::Diagnostics>
type_composition_input_change(const core::SpatialDefinitions& spatial, const core::StageNode& mount,
                              const CompositionInputArguments& arguments);

} // namespace noveltea::runtime
