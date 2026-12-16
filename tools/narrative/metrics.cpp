#include "catalog.hpp"
#include "catalog_internal.hpp"
#include "metrics_routes.hpp"

#include <noveltea/core/fingerprint.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace noveltea::narrative {
namespace {
Json sum_ranges(const Json& a, const Json& b)
{
    if (a.is_null() || b.is_null())
        return nullptr;
    const auto minimum = a["min_minutes"].as<double>() + b["min_minutes"].as<double>();
    const auto maximum = a["max_minutes"].as<double>() + b["max_minutes"].as<double>();
    if (!std::isfinite(minimum) || !std::isfinite(maximum))
        return nullptr;
    return Json::object({{"min_minutes", minimum}, {"max_minutes", maximum}});
}
Json optional_range(const Json& source, const char* key)
{
    return source.contains(key) ? source.at(key) : Json(nullptr);
}
Json summed_duration(const Json& narrative, const Json& exploration)
{
    return sum_ranges(narrative, exploration);
}
} // namespace

Json metrics_report(const std::filesystem::path& root)
{
    auto catalog = read_catalog(root);
    const auto evidence = analyze(catalog);
    const auto& contract = parsed_contract();

    Json revisions = Json::array();
    std::string identity;
    for (const auto& record : catalog.records) {
        revisions.push_back(
            Json::object({{"path", record.path}, {"sourceRevision", record.source_revision}}));
        identity.append(record.path).push_back('\0');
        identity.append(record.source_revision).push_back('\0');
    }
    Json result = Json::object({{"metricsVersion", 1},
                                {"contractRevision", contract["revision"]},
                                {"catalogSourceRevision", core::xxh3_128_revision(identity)},
                                {"sourceRevisions", revisions},
                                {"diagnostics", catalog.diagnostics}});
    // Never publish partial sums for a malformed or semantically invalid catalog.
    if (!catalog.diagnostics.empty())
        return result;

    const Record* direction = nullptr;
    for (const auto& record : catalog.records)
        if (record.metadata["type"] == "creative-direction" &&
            record.metadata["status"] != "superseded") {
            direction = &record;
            break;
        }
    const auto& foundation = direction->metadata;
    const auto planning =
        (foundation.contains("planning") ? foundation.at("planning") : Json(Json::object()));
    const bool approved = foundation["status"] == "approved";
    const Json target = approved ? optional_range(planning, "first_playthrough") : Json(nullptr);
    result["foundation"] = Json::object(
        {{"id", foundation["id"]},
         {"status", foundation["status"]},
         {"pacing", (planning.contains("pacing") ? planning.at("pacing") : Json(nullptr))},
         {"approvedFirstPlaythroughMinutes", target},
         {"targetCoverage", !approved          ? "unapproved"
                            : target.is_null() ? "missing"
                                               : "estimated"},
         {"productionBudget",
          (planning.contains("production") ? planning.at("production") : Json(nullptr))},
         {"illustrationConcepts",
          (planning.contains("illustration_concepts") ? planning.at("illustration_concepts")
                                                      : Json(Json::array()))}});

    const auto layers = event_layers(evidence);
    constexpr auto unplaced = kUnplacedChronology;
    std::map<std::string, std::pair<std::size_t, std::size_t>> milestone_positions;
    Json milestones = Json::array();
    unsigned unknown_narrative = 0, unknown_exploration = 0, unresolved_routes = 0;
    for (const auto& record : catalog.records) {
        const auto& metadata = record.metadata;
        if (metadata["type"] != "milestone" || metadata["status"] == "superseded")
            continue;
        const auto& alternatives = metadata["fulfillment"]["any_of"];
        const bool single = alternatives.size() == 1;
        if (!single)
            ++unresolved_routes;
        Json duration = (metadata.contains("duration_minutes") ? metadata.at("duration_minutes")
                                                               : Json(Json::object()));
        std::string estimate_source =
            metadata.contains("duration_minutes") ? "milestone" : "missing";
        const Json estimates = metadata.contains("route_estimates") ? metadata.at("route_estimates")
                                                                    : Json(Json::array());
        if (single)
            for (const auto& estimate : estimates.array_range())
                if (estimate["events"] == alternatives[0] ||
                    (estimate["events"].size() == alternatives[0].size() && [&] {
                        auto a = estimate["events"].as<std::vector<std::string>>();
                        auto b = alternatives[0].as<std::vector<std::string>>();
                        std::sort(a.begin(), a.end());
                        std::sort(b.begin(), b.end());
                        return a == b;
                    }())) {
                    if (estimate.contains("duration_minutes")) {
                        for (const auto& [key, value] : estimate["duration_minutes"].object_range())
                            duration[key] = value;
                        estimate_source = "route-override";
                    }
                    break;
                }
        const auto narrative = optional_range(duration, "narrative");
        const auto exploration = optional_range(duration, "exploration");
        if (narrative.is_null())
            ++unknown_narrative;
        if (exploration.is_null())
            ++unknown_exploration;
        std::pair position{unplaced, unplaced};
        for (const auto& alternative : alternatives.array_range()) {
            std::size_t first = unplaced, last = 0;
            for (const auto& event : alternative.array_range()) {
                const auto layer = layers.at(event.as<std::string>());
                first = std::min(first, layer);
                last = std::max(last, layer);
            }
            if (first != unplaced)
                position = std::min(position, std::pair{first, last});
        }
        milestone_positions.emplace(metadata["id"].as<std::string>(), position);
        milestones.push_back(
            Json::object({{"id", metadata["id"]},
                          {"chronologyLayer", chronology_json(position.first)},
                          {"path", record.path},
                          {"status", metadata["status"]},
                          {"alternatives", alternatives.size()},
                          {"estimateSource", estimate_source},
                          {"narrativeMinutes", narrative},
                          {"explorationMinutes", exploration},
                          {"totalMinutes", summed_duration(narrative, exploration)}}));
    }
    std::sort(milestones.array_range().begin(), milestones.array_range().end(),
              [&](const Json& a, const Json& b) {
                  const auto& aid = a["id"].as<std::string>();
                  const auto& bid = b["id"].as<std::string>();
                  return std::tie(milestone_positions.at(aid), aid) <
                         std::tie(milestone_positions.at(bid), bid);
              });
    // A Milestone's alternatives are not independent playthroughs; do not
    // combine mutually exclusive alternatives into a falsely precise total.
    const bool simple = !milestones.empty() && unresolved_routes == 0;
    result["milestones"] = milestones;
    result["route"] =
        Json::object({{"status", !simple ? "unresolved" : "provisional-single-alternative"},
                      {"milestoneIds", Json::array()},
                      {"narrativeMinutes", nullptr},
                      {"explorationMinutes", nullptr},
                      {"totalMinutes", nullptr},
                      {"unverified", "Milestone time estimates are additive planning assumptions; "
                                     "shared content, route exclusivity, actual dialogue speed, "
                                     "and Puzzle solving time have not been measured."}});
    for (const auto& milestone : milestones.array_range())
        result["route"]["milestoneIds"].push_back(milestone["id"]);
    result["coverage"] = Json::object({{"milestoneCount", milestones.size()},
                                       {"missingNarrative", unknown_narrative},
                                       {"missingExploration", unknown_exploration},
                                       {"unresolvedAlternatives", unresolved_routes},
                                       {"searchTruncated", evidence["search"]["truncated"]},
                                       {"approvedTargetAvailable", !target.is_null()}});
    const auto route_details = route_metrics(catalog, evidence, layers);
    for (const auto& [name, value] : route_details.object_range())
        result[name] = value;
    // Derive the legacy single-alternative summary exclusively from the same
    // shared-Event accounting as route estimates. Incomplete coverage must
    // never resurrect a naive double-counted sum, even if sampled routes agree.
    if (simple && route_details["routeCoverage"]["status"] == "bounded-complete" &&
        !route_details["routes"].empty()) {
        const auto& first = route_details["routes"].at(0);
        for (const auto* field : {"narrativeMinutes", "explorationMinutes", "totalMinutes"}) {
            const bool common =
                std::all_of(route_details["routes"].array_range().begin(),
                            route_details["routes"].array_range().end(),
                            [&](const Json& route) { return route[field] == first[field]; });
            result["route"][field] = common ? first[field] : Json(nullptr);
        }
    }
    result["coverage"]["routeTotalAvailable"] = !result["route"]["totalMinutes"].is_null();
    return result;
}
} // namespace noveltea::narrative
