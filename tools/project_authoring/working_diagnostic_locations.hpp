#pragma once

#include "contracts.hpp"
#include "yaml_codec.hpp"

#include <functional>

namespace noveltea::authoring {

// Both the resident authoring owner and the detached validation process use
// the same source routing rules. Only the caller's admitted source view and
// read authority differ. Keep normalized text pointers intact until the
// DiagnosticLocationIndex resolves them against that exact YAML generation.
struct WorkingDiagnosticSources {
    std::function<bool(const std::string&)> known;
    std::function<bool(const std::string&, const std::string&)> dirty;
    std::function<bool(const std::string&, const std::string&)> deleted;
    std::function<bool(const std::string&)> present;
    std::function<YamlSourceResult(const std::string&, const std::string&)> yaml;
};

void locate_working_diagnostic_sources(std::vector<Diagnostic>& diagnostics,
                                       const WorkingDiagnosticSources& sources,
                                       bool only_unlocated_working = false);

} // namespace noveltea::authoring
