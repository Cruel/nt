#pragma once

#include "host/host_lifecycle_contracts.hpp"

#include "noveltea/core/diagnostic.hpp"

namespace noveltea::host {

struct HostRuntimeDiagnosticRecord {
    HostFrameStage stage = HostFrameStage::AdvanceRuntime;
    core::Diagnostic diagnostic;
};

} // namespace noveltea::host
