#pragma once

#include <filesystem>
#include <jsoncons/json.hpp>
#include <string>
#include <vector>

namespace noveltea::narrative {
// Read-only standalone catalog admission and bounded structural evidence, never gameplay proof.
struct ReadinessRequest {
    std::string stage = "review";
    std::string view = "design";
    std::vector<std::string> milestones;
};
jsoncons::ojson validate(const std::filesystem::path& root, const std::string& base = "",
                         const ReadinessRequest* readiness = nullptr);
// Deterministic task-scoped file discovery over the same canonical parsed catalog.
jsoncons::ojson context_manifest(const std::filesystem::path& root, const std::string& kind,
                                 const std::vector<std::string>& ids, const std::string& position,
                                 const std::string& scope);
// Status-scoped five-stage minimums and bounded Milestone implementation handoff.
jsoncons::ojson readiness_report(const std::filesystem::path& root, const std::string& stage,
                                 const std::string& view,
                                 const std::vector<std::string>& milestones);
// Optional planning estimates; not part of ordinary validation's hot path.
jsoncons::ojson metrics_report(const std::filesystem::path& root);
} // namespace noveltea::narrative
