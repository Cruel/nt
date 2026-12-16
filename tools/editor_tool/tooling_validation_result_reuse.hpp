#pragma once

#include <jsoncons/json.hpp>
#include <noveltea/core/json_access.hpp>

namespace noveltea::tooling {
namespace json_access = noveltea::core::json_access;

// Exit 6 includes both reproducible authored failures and external tool/runtime
// failures. Only completed font-coverage findings are eligible for the exact
// Project-generation result cache. Never retain a failed font-source read or
// shader/compiler execution just because the Project bytes did not change.
inline bool exact_validation_result_reusable(const jsoncons::json& result)
{
    const auto code = json_access::value_or(result, "exitCode", -1);
    if (code == 0 || code == 4)
        return true;
    if (code != 6 || !result.contains("diagnostics") || !result["diagnostics"].is_array())
        return false;
    bool coverage_gap = false;
    for (const auto& diagnostic : result["diagnostics"].array_range()) {
        if (!diagnostic.is_object())
            return false;
        if (json_access::value_or(diagnostic, "severity", std::string{}) != "error")
            continue;
        const auto kind = json_access::value_or(diagnostic, "code", std::string{});
        if (kind == "localization.font_coverage")
            coverage_gap = true;
        else if (kind != "native.localization.font_coverage" ||
                 json_access::value_or(diagnostic, "message", std::string{}) !=
                     "Font coverage validation failed.")
            return false;
    }
    return coverage_gap;
}

} // namespace noveltea::tooling
