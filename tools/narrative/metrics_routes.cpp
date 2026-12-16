#include "metrics_routes.hpp"

#include <noveltea/core/fingerprint.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::narrative {
namespace {
Json range_sum(const Json& left, const Json& right)
{
    if (left.is_null() || right.is_null())
        return nullptr;
    const double minimum = left["min_minutes"].as<double>() + right["min_minutes"].as<double>();
    const double maximum = left["max_minutes"].as<double>() + right["max_minutes"].as<double>();
    if (!std::isfinite(minimum) || !std::isfinite(maximum))
        return nullptr;
    return Json::object({{"min_minutes", minimum}, {"max_minutes", maximum}});
}

std::string route_key(const Json& events)
{
    auto sorted = events.as<std::vector<std::string>>();
    std::sort(sorted.begin(), sorted.end());
    return json_access::dump(Json(sorted));
}

bool includes_all(const std::set<std::string>& completed, const Json& ids)
{
    return std::all_of(ids.array_range().begin(), ids.array_range().end(),
                       [&](const Json& id) { return completed.contains(id.as<std::string>()); });
}

Json duration_for(const Json& milestone, std::size_t alternative)
{
    Json result = (milestone.contains("duration_minutes") ? milestone.at("duration_minutes")
                                                          : Json(Json::object()));
    const auto selected = route_key(milestone["fulfillment"]["any_of"][alternative]);
    const Json estimates = milestone.contains("route_estimates") ? milestone.at("route_estimates")
                                                                 : Json(Json::array());
    for (const auto& route : estimates.array_range()) {
        if (route_key(route["events"]) != selected)
            continue;
        if (route.contains("duration_minutes"))
            for (const auto& [key, duration] : route["duration_minutes"].object_range())
                result[key] = duration;
        break;
    }
    return result;
}

Json minutes(const Json& source, const char* category)
{
    return source.contains(category) ? source.at(category) : Json(nullptr);
}

std::set<std::string> ids(const Json& values) { return values.as<std::set<std::string>>(); }

std::size_t body_word_count(std::string_view body)
{
    constexpr std::string_view whitespace = " \t\r\n\f\v";
    std::size_t count = 0;
    auto start = body.find_first_not_of(whitespace);
    while (start != std::string_view::npos) {
        ++count;
        const auto end = body.find_first_of(whitespace, start);
        if (end == std::string_view::npos)
            break;
        start = body.find_first_not_of(whitespace, end);
    }
    return count;
}
} // namespace

Json route_metrics(const Catalog& catalog, const Json& coverage, const EventLayers& layers)
{
    const auto traced = trace_story_routes(catalog);
    const Record* direction = nullptr;
    std::vector<const Record*> milestones;
    std::vector<std::pair<const Record*, std::size_t>> content;
    std::map<std::string, std::vector<std::string>> character_tiers;
    for (const auto& tier : {"main", "supporting", "extra", "none", "unclassified"})
        character_tiers[tier] = {};
    for (const auto& record : catalog.records) {
        const auto& metadata = record.metadata;
        const auto type = metadata["type"].as<std::string>();
        if (metadata["status"] == "superseded")
            continue;
        if (type == "creative-direction")
            direction = &record;
        else if (type == "milestone")
            milestones.push_back(&record);
        else if (type == "authored-content")
            content.emplace_back(&record, body_word_count(record.body));
        else if (type == "character") {
            const auto tier =
                json_access::value_or(metadata, "artwork_tier", std::string("unclassified"));
            character_tiers[tier].push_back(metadata["id"].as<std::string>());
        }
    }

    const auto foundation = direction->metadata;
    const auto planning =
        (foundation.contains("planning") ? foundation.at("planning") : Json(Json::object()));
    const bool approved = foundation["status"] == "approved";
    const auto target = approved ? minutes(planning, "first_playthrough") : Json(nullptr);
    Json routes = Json::array();
    std::set<std::string> signatures;
    std::size_t ambiguous_histories = 0;
    for (const auto& history : traced["histories"].array_range()) {
        const auto completed = ids(history["events"]);
        EventLayers positions;
        for (std::size_t i = 0; i < history["events"].size(); ++i)
            positions.emplace(history["events"][i].as<std::string>(), i);
        Json selections = Json::array();
        Json duration_issues = Json::array();
        Json narrative = Json::object({{"min_minutes", 0.0}, {"max_minutes", 0.0}});
        Json exploration = narrative;
        std::map<std::string, std::set<std::string>> accounted_events;
        std::map<std::string, Json> accounted_selectors;
        bool supported = true;
        for (const auto* record : milestones) {
            const auto& milestone = record->metadata;
            const auto& alternatives = milestone["fulfillment"]["any_of"];
            std::vector<std::size_t> matched;
            for (std::size_t i = 0; i < alternatives.size(); ++i)
                if (includes_all(completed, alternatives[i]))
                    matched.push_back(i);
            if (matched.size() != 1) {
                supported = false;
                break;
            }
            const auto duration = duration_for(milestone, matched.front());
            const auto& selected_events = alternatives[matched.front()];
            const auto selector = route_key(selected_events);
            Json overlap = Json::array();
            std::set<std::string> earlier_milestones;
            for (const auto& id : selected_events.array_range()) {
                const auto event = id.as<std::string>();
                if (const auto found = accounted_events.find(event);
                    found != accounted_events.end()) {
                    overlap.push_back(event);
                    earlier_milestones.insert(found->second.begin(), found->second.end());
                }
            }
            const bool overlaps = !overlap.empty();
            const bool shared = overlaps && accounted_selectors.contains(selector) &&
                                accounted_selectors.at(selector) == duration;
            const auto accounting = shared     ? "shared-deduplicated"
                                    : overlaps ? "unverified-overlap"
                                               : "counted";
            if (!shared && overlaps) {
                // Distinct Milestones can describe the same Event's time. A
                // partial overlap cannot be apportioned from Milestone ranges.
                duration_issues.push_back(Json::object({{"code", "overlapping-milestone-events"},
                                                        {"milestoneId", milestone["id"]},
                                                        {"otherMilestoneIds", earlier_milestones},
                                                        {"eventIds", overlap}}));
                narrative = nullptr;
                exploration = nullptr;
            } else if (!shared) {
                narrative = range_sum(narrative, minutes(duration, "narrative"));
                exploration = range_sum(exploration, minutes(duration, "exploration"));
            }
            if (!shared)
                for (const auto* category : {"narrative", "exploration"})
                    if (minutes(duration, category).is_null())
                        duration_issues.push_back(
                            Json::object({{"code", "missing-duration-estimate"},
                                          {"milestoneId", milestone["id"]},
                                          {"category", category}}));
            for (const auto& id : selected_events.array_range())
                accounted_events[id.as<std::string>()].insert(milestone["id"].as<std::string>());
            accounted_selectors.try_emplace(selector, duration);
            selections.push_back(Json::object(
                {{"milestoneId", milestone["id"]},
                 {"alternative", matched.front()},
                 {"events", selected_events},
                 {"accounting", accounting},
                 {"narrativeMinutes", minutes(duration, "narrative")},
                 {"explorationMinutes", minutes(duration, "exploration")},
                 {"difference", [&]() -> Json {
                      const auto key = route_key(alternatives[matched.front()]);
                      const Json estimates = milestone.contains("route_estimates")
                                                 ? milestone.at("route_estimates")
                                                 : Json(Json::array());
                      for (const auto& estimate : estimates.array_range())
                          if (route_key(estimate["events"]) == key)
                              return (estimate.contains("difference") ? estimate.at("difference")
                                                                      : Json(nullptr));
                      return nullptr;
                  }()}}));
        }
        if (!supported) {
            ++ambiguous_histories;
            continue;
        }
        // Histories from different Event execution orders can still represent
        // the same route; identity includes branches and typed state, not order.
        Json selected_alternatives = Json::array();
        for (const auto& selection : selections.array_range())
            selected_alternatives.push_back(
                Json::array({selection["milestoneId"], selection["alternative"]}));
        // Duration estimates and editorial difference prose can change at a
        // new source revision without changing which causal route was chosen.
        auto sorted_events = Json(history["events"]);
        auto sorted_branches = Json(history["branches"]);
        std::sort(sorted_events.array_range().begin(), sorted_events.array_range().end());
        std::sort(sorted_branches.array_range().begin(), sorted_branches.array_range().end());
        const auto signature = json_access::dump(
            Json::array({sorted_events, sorted_branches, history["state"], selected_alternatives}));
        if (!signatures.insert(signature).second)
            continue;
        // Sort only presentation; the original accounting and signature remain unchanged.
        std::sort(
            selections.array_range().begin(), selections.array_range().end(),
            [&](const Json& a, const Json& b) {
                return std::tuple{earliest_position(positions, a["events"]), a["milestoneId"]} <
                       std::tuple{earliest_position(positions, b["events"]), b["milestoneId"]};
            });
        std::vector<std::pair<std::size_t, std::string>> ordered_content;
        std::size_t route_words = 0;
        for (const auto& [record, words] : content) {
            const auto& linked = record->metadata["events"];
            const auto position = earliest_position(positions, linked);
            if (position != kUnplacedChronology) {
                ordered_content.emplace_back(position, record->metadata["id"].as<std::string>());
                route_words += words;
            }
        }
        std::sort(ordered_content.begin(), ordered_content.end());
        Json content_ids = Json::array();
        for (const auto& [position, id] : ordered_content)
            content_ids.push_back(id);
        routes.push_back(Json::object({{"id", core::xxh3_128_revision(signature)},
                                       {"status", "structurally-reachable"},
                                       {"completedEvents", history["events"]},
                                       {"chosenBranches", history["branches"]},
                                       {"state", history["state"]},
                                       {"milestones", selections},
                                       {"authoredContentIds", content_ids},
                                       {"wordCount", route_words},
                                       {"narrativeMinutes", narrative},
                                       {"explorationMinutes", exploration},
                                       {"totalMinutes", range_sum(narrative, exploration)},
                                       {"durationIssues", duration_issues}}));
    }
    std::sort(routes.array_range().begin(), routes.array_range().end(),
              [](const Json& a, const Json& b) {
                  return a["id"].as<std::string>() < b["id"].as<std::string>();
              });

    bool incomplete = traced["truncated"].as<bool>() ||
                      coverage["search"]["truncated"].as<bool>() ||
                      !coverage["unverifiedBranches"].empty() || ambiguous_histories != 0;
    for (const auto& record : catalog.records)
        if (record.metadata["status"] != "superseded" &&
            json_access::value_or(record.metadata, "completeness", std::string("complete")) ==
                "partial")
            incomplete = true;
    for (const auto& finding : coverage["milestoneRoutes"].array_range())
        for (const auto& route : finding["routes"].array_range())
            if (route["status"] != "reachable")
                incomplete = true;
    // A route is never a gameplay-certified or editorially complete path;
    // bounded structural exhaustiveness refers only to the declared model.
    const bool complete_search = !incomplete && !routes.empty();

    Json observed_bounds = nullptr;
    std::size_t min_words = routes.empty() ? 0 : routes.at(0)["wordCount"].as<std::size_t>();
    std::size_t max_words = min_words;
    bool all_measured = !routes.empty();
    std::map<std::string, std::size_t> duration_issue_counts;
    std::set<std::string> distinct_duration_issues;
    Json duration_issue_sample = Json::array();
    for (const auto& route : routes.array_range()) {
        const auto words = route["wordCount"].as<std::size_t>();
        min_words = std::min(min_words, words);
        max_words = std::max(max_words, words);
        for (const auto& issue : route["durationIssues"].array_range()) {
            ++duration_issue_counts[issue["code"].as<std::string>()];
            if (distinct_duration_issues.insert(json_access::dump(issue)).second &&
                duration_issue_sample.size() < 8)
                duration_issue_sample.push_back(issue);
        }
        const auto& duration = route["totalMinutes"];
        if (duration.is_null()) {
            all_measured = false;
            continue;
        }
        if (observed_bounds.is_null()) {
            observed_bounds = duration;
        } else {
            observed_bounds["min_minutes"] = std::min(observed_bounds["min_minutes"].as<double>(),
                                                      duration["min_minutes"].as<double>());
            observed_bounds["max_minutes"] = std::max(observed_bounds["max_minutes"].as<double>(),
                                                      duration["max_minutes"].as<double>());
        }
    }

    Json content_records = Json::array();
    Json shared = Json::array(), exclusive = Json::array(), unassigned = Json::array();
    std::size_t total_words = 0, shared_words = 0, exclusive_words = 0;
    for (const auto& [record, words] : content) {
        total_words += words;
        const auto id = record->metadata["id"].as<std::string>();
        std::size_t present = 0;
        for (const auto& route : routes.array_range())
            if (std::find(route["authoredContentIds"].array_range().begin(),
                          route["authoredContentIds"].array_range().end(),
                          id) != route["authoredContentIds"].array_range().end())
                ++present;
        const auto classification = !complete_search           ? "unverified"
                                    : present == routes.size() ? "shared"
                                    : present == 0             ? "unassigned"
                                                               : "route-exclusive";
        content_records.push_back(
            Json::object({{"id", id},
                          {"chronologyLayer",
                           chronology_json(earliest_position(layers, record->metadata["events"]))},
                          {"path", record->path},
                          {"events", record->metadata["events"]},
                          {"witnessedRoutes", present},
                          {"classification", classification},
                          {"wordCount", words}}));
        if (complete_search) {
            if (present == routes.size()) {
                shared.push_back(id);
                shared_words += words;
            } else if (present == 0) {
                unassigned.push_back(id);
            } else {
                exclusive.push_back(id);
                exclusive_words += words;
            }
        }
    }

    std::sort(content_records.array_range().begin(), content_records.array_range().end(),
              chronology_less);

    const auto concepts =
        (planning.contains("illustration_concepts") ? planning.at("illustration_concepts")
                                                    : Json::null());
    Json illustrations = Json::array();
    std::size_t variants = 0;
    if (concepts.is_array())
        for (const auto& illustration : concepts.array_range()) {
            Json variant_ids = Json::array();
            const Json illustration_variants = illustration.contains("variants")
                                                   ? illustration.at("variants")
                                                   : Json(Json::array());
            for (const auto& variant : illustration_variants.array_range()) {
                variant_ids.push_back(illustration["id"].as<std::string>() + "/" +
                                      variant["id"].as<std::string>());
                ++variants;
            }
            illustrations.push_back(Json::object({{"id", illustration["id"]},
                                                  {"variants", variant_ids},
                                                  {"source", direction->path}}));
        }

    Json tier_summary = Json::object();
    for (const auto& [tier, members] : character_tiers)
        tier_summary[tier] = Json::object({{"count", members.size()}, {"characterIds", members}});

    Json findings = Json::array();
    const auto report_budget = [&](const std::string& dimension, const Json& budget, Json observed,
                                   bool uncertain, const std::string& pointer) {
        if (budget.is_null())
            return;
        const bool hard = budget["firmness"] == "hard";
        const bool exceeded = !observed.is_null() && observed.as<std::uint64_t>() >
                                                         budget["count"]["max"].as<std::uint64_t>();
        const std::string_view status = !approved   ? "unapproved"
                                        : exceeded  ? hard ? "hard-violation" : "soft-overage"
                                        : uncertain ? "unverified"
                                                    : "within-budget";
        const auto severity = exceeded && approved     ? hard ? "error" : "warning"
                              : uncertain || !approved ? "unverified"
                                                       : "info";
        findings.push_back(catalog.located(
            *direction, pointer,
            Json::object(
                {{"dimension", dimension},
                 {"code", status == "hard-violation" ? "budget-hard-violation"
                          : status == "soft-overage" ? "budget-soft-overage"
                          : status == "unverified"   ? "budget-unverified"
                          : status == "unapproved"   ? "budget-unapproved"
                                                     : "budget-within-target"},
                 {"status", status},
                 {"severity", severity},
                 {"firmness", budget["firmness"]},
                 {"count", observed},
                 {"limit", budget["count"]["max"]},
                 {"evidence", uncertain ? "incomplete-declaration" : "declared-metadata"}})));
    };
    const auto production =
        (planning.contains("production") ? planning.at("production") : Json(Json::object()));
    if (production.contains("illustrated_backgrounds"))
        report_budget("illustrated-backgrounds", production["illustrated_backgrounds"],
                      concepts.is_array() ? Json(concepts.size()) : Json(nullptr),
                      !concepts.is_array(), "/planning/production/illustrated_backgrounds");
    if (production.contains("background_variants"))
        report_budget("background-variants", production["background_variants"],
                      concepts.is_array() ? Json(variants) : Json(nullptr), !concepts.is_array(),
                      "/planning/production/background_variants");
    if (production.contains("character_artwork"))
        for (const auto& tier : {"main", "supporting", "extra"})
            if (production["character_artwork"].contains(tier))
                report_budget("character-artwork-" + std::string(tier),
                              production["character_artwork"][tier], character_tiers[tier].size(),
                              !character_tiers["unclassified"].empty(),
                              "/planning/production/character_artwork/" + std::string(tier));
    if (!target.is_null()) {
        for (const auto& route : routes.array_range()) {
            const auto& duration = route["totalMinutes"];
            std::string status = "within-target";
            if (duration.is_null() || !complete_search)
                status = "unverified";
            else if (duration["min_minutes"].as<double>() > target["max_minutes"].as<double>())
                status = "target-overrun";
            else if (duration["max_minutes"].as<double>() < target["min_minutes"].as<double>())
                status = "target-underrun";
            else if (duration["min_minutes"].as<double>() < target["min_minutes"].as<double>() ||
                     duration["max_minutes"].as<double>() > target["max_minutes"].as<double>())
                status = "target-risk";
            findings.push_back(
                catalog.located(*direction, "/planning/first_playthrough",
                                Json::object({{"dimension", "first-playthrough"},
                                              {"code", "duration-" + status},
                                              {"routeId", route["id"]},
                                              {"status", status},
                                              {"severity", status == "unverified" ? "unverified"
                                                           : status == "within-target" ? "info"
                                                                                       : "warning"},
                                              {"targetMinutes", target},
                                              {"estimatedMinutes", duration},
                                              {"durationIssues", route["durationIssues"]}})));
        }
    }

    // Contradictory post-branch Facts/Relationships must survive reconvergence;
    // compare source-grounded typed state, never infer distinct Scenes from Choices.
    std::map<std::string, std::set<std::string>> state_values;
    for (const auto& route : routes.array_range())
        for (const auto& value : route["state"].array_range())
            state_values[json_access::dump(value["predicate"])].insert(
                json_access::dump(value["value"]));
    Json divergences = Json::array();
    for (const auto& [predicate, values] : state_values)
        if (values.size() > 1) {
            Json variants = Json::array();
            for (const auto& value : values)
                variants.push_back(json_access::parse_ordered(value).value());
            divergences.push_back(
                Json::object({{"predicate", json_access::parse_ordered(predicate).value()},
                              {"values", variants}}));
        }

    return Json::object(
        {{"routes", routes},
         {"routeBounds",
          Json::object(
              {{"status", !complete_search || !all_measured ? "unverified" : "declared-exhaustive"},
               {"observedMinutes", observed_bounds},
               {"durationIssues", Json::object({{"byCode", duration_issue_counts},
                                                {"distinctCount", distinct_duration_issues.size()},
                                                {"sample", duration_issue_sample},
                                                {"truncated", distinct_duration_issues.size() >
                                                                  duration_issue_sample.size()}})},
               {"observedWordCount",
                routes.empty() ? Json(nullptr)
                               : Json(Json::object({{"min", min_words}, {"max", max_words}}))},
               {"guaranteedMinutes",
                complete_search && all_measured ? observed_bounds : Json(nullptr)}})},
         {"routeCoverage",
          Json::object(
              {{"status", complete_search ? "bounded-complete" : "unverified"},
               {"stateLimit", traced["stateLimit"]},
               {"outputLimit", traced["outputLimit"]},
               {"truncated", traced["truncated"]},
               {"unsupportedHistories", ambiguous_histories},
               {"supportedRoutes", routes.size()},
               {"unverified", "Undeclared endings, optional Events, prose "
                              "conditions and actual player routes are not measured. Raw Markdown "
                              "body word counts include branch-local sections and do not measure "
                              "reading speed or playtime."}})},
         {"contentFootprint",
          Json::object(
              {{"distinctAuthoredContentCount", content.size()},
               {"authoredContent", content_records},
               {"totalWordCount", total_words},
               {"sharedWordCount", complete_search ? Json(shared_words) : Json(nullptr)},
               {"routeExclusiveWordCount", complete_search ? Json(exclusive_words) : Json(nullptr)},
               {"sharedContentIds", shared},
               {"routeExclusiveContentIds", exclusive},
               {"unassignedContentIds", unassigned},
               {"illustrationConceptCount",
                concepts.is_array() ? Json(concepts.size()) : Json(nullptr)},
               {"illustrationVariantCount", concepts.is_array() ? Json(variants) : Json(nullptr)},
               {"illustrationConcepts", illustrations},
               {"characterArtworkTiers", tier_summary},
               {"routeIllustrationAssignment", "unverified"},
               {"classificationCoverage",
                complete_search ? "declared-exhaustive" : "unverified"}})},
         {"stateDivergences", divergences},
         {"budgetFindings", findings}});
}
} // namespace noveltea::narrative
