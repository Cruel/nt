#pragma once

#include <jsoncons/json.hpp>
#include <string>
#include <cstddef>

namespace noveltea::cli {
struct NarrativeDetailRequest {
    std::string kind;
    std::string id;
    bool consume(const std::string& option, const std::string& value);
    bool valid(const std::string& operation, bool json, bool compact, bool readiness = false,
               bool baseline = false, std::size_t milestones = 0) const;
};

// Present an already analyzed validation/readiness envelope without changing its verdict.
std::string narrative_result_message(const jsoncons::ojson& result);
void compact_narrative_result(jsoncons::ojson& result, jsoncons::ojson positions = nullptr);
// Preserve analysis diagnostics and verdict; unresolved selectors add an explicit failure.
void select_narrative_detail(jsoncons::ojson& result, const NarrativeDetailRequest& request);
void compact_narrative_metrics(jsoncons::ojson& metrics);
jsoncons::ojson summarize_narrative_position(const jsoncons::ojson& coverage,
                                             const std::string& id);
} // namespace noveltea::cli
