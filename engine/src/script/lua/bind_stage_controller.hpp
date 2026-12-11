#pragma once

#include "noveltea/script/stage_controller_context.hpp"

struct lua_State;

namespace noveltea::script {

void bind_stage_controller_context(lua_State* state, int environment,
                                   const std::shared_ptr<StageControllerContext>& context);

} // namespace noveltea::script
