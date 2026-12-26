#pragma once
#ifndef NOVELTEA_SCRIPT_SCRIPT_RESULT_HPP
#define NOVELTEA_SCRIPT_SCRIPT_RESULT_HPP

#include "noveltea/runtime/runtime_ports.hpp"

namespace noveltea::script {

using ScriptErrorCode = runtime::ScriptInvocationErrorCode;
using ScriptError = runtime::ScriptInvocationError;
using ScriptInvocationCompleted = runtime::ScriptInvocationCompleted;
using ScriptInvocationSuspended = runtime::ScriptInvocationSuspended;
using ScriptInvocationOutcome = runtime::ScriptInvocationOutcome;

} // namespace noveltea::script

#endif // NOVELTEA_SCRIPT_SCRIPT_RESULT_HPP
