#include "native_cli_narrative_report.hpp"

#include <algorithm>
#include <set>
#include <iterator>
#include <sstream>

namespace noveltea::cli {
namespace {
using Json = nlohmann::ordered_json;

Json sample(const Json& rows)
{
    Json items = Json::array();
    for (const auto& row : rows) {
        if (items.size() == 8)
            break;
        items.push_back(row);
        if (items.back().is_object())
            items.back().erase("witnesses");
    }
    return {{"total", rows.size()}, {"truncated", items.size() < rows.size()}, {"items", items}};
}

Json budget_summary(const Json& findings)
{
    Json by_severity = Json::object(), by_code = Json::object();
    for (const auto& finding : findings) {
        const auto severity = finding.at("severity").get<std::string>();
        const auto code = finding.at("code").get<std::string>();
        by_severity[severity] = by_severity.value(severity, 0u) + 1;
        by_code[code] = by_code.value(code, 0u) + 1;
    }
    return {{"totalCount", findings.size()},
            {"bySeverity", std::move(by_severity)},
            {"byCode", std::move(by_code)},
            {"detailsOmitted", !findings.empty()}};
}

Json coverage_summary(const Json& coverage)
{
    Json counts = Json::object();
    auto count = [&](const char* category, const Json& row) {
        auto& group = counts[category];
        const auto status = row.at("status").get<std::string>();
        group[status] = group.value(status, 0u) + 1;
    };
    for (auto key : {"eventProgress", "branchProgress", "routes", "solutions", "clueAccess",
                     "narrativeState", "predicates"})
        counts[key] = Json::object();
    for (auto key : {"eventProgress", "branchProgress"})
        for (const auto& row : coverage.at(key))
            count(key, row);
    for (const auto& milestone : coverage.at("milestoneRoutes"))
        for (const auto& route : milestone.at("routes"))
            count("routes", route);
    for (const auto& puzzle : coverage.at("puzzleSolutions"))
        for (const auto& solution : puzzle.at("solutions")) {
            count("solutions", solution);
            count("clueAccess", solution.at("clueAccess"));
        }
    for (const auto& position : coverage.at("narrativeState")) {
        count("narrativeState", position);
        for (const auto& state : position.at("state"))
            count("predicates", state);
    }
    return {{"statusCounts", counts},
            {"minimumProgress", coverage.at("minimumProgress")},
            {"search", coverage.at("search")},
            {"unverified", coverage.at("unverified")},
            {"unverifiedBranches", sample(coverage.at("unverifiedBranches"))}};
}

Json readiness_summary(const Json& report)
{
    Json minima = Json::object();
    for (auto view : {"design", "approved"})
        for (const auto& [stage, gate] : report.at(view).at("stages").items())
            minima[view][stage] = gate.at("minimum");
    Json clusters = Json::array();
    for (const auto& cluster : report.at("clusters")) {
        Json row = {{"id", cluster.at("id")}, {"minimum", cluster.at("minimum")}};
        if (cluster.contains("diagnostic"))
            row["diagnostic"] = cluster.at("diagnostic");
        else {
            row["bounded"] = cluster.at("bounded");
            row["blockingGaps"] = sample(cluster.at("findings"));
        }
        clusters.push_back(std::move(row));
    }
    const auto& focus = report.at("focus");
    return {{"stage", report.at("stage")},
            {"view", report.at("view")},
            {"wholeStoryMinima", minima},
            {"wholeStoryFocus",
             {{"minimum", focus.at("minimum")},
              {"blockingGaps", sample(focus.at("blockingGaps"))},
              {"unverified", focus.at("unverified")}}},
            {"clusters", clusters},
            {"outstanding", sample(report.at("outstanding"))},
            {"qualitative", report.at("qualitative")}};
}
} // namespace

Json summarize_narrative_position(const Json& coverage, const std::string& id)
{
    const auto& positions = coverage.at("narrativeState");
    const auto matches = [&](const Json& row) { return row.at("id") == id; };
    const auto row = std::find_if(positions.begin(), positions.end(), matches);
    if (row == positions.end() || std::any_of(std::next(row), positions.end(), matches))
        return nullptr;
    return {{"id", row->at("id")}, {"status", row->at("status")}, {"state", row->at("state")}};
}

void compact_narrative_result(Json& result, Json positions)
{
    Json summary = {
        {"fullDetail",
         result.contains("catalog")
             ? "Use --position for predicate state; --detail event, milestone-routes or "
               "puzzle --id <typed-id> for progression evidence; --detail impact-index "
               "or impact --id <typed-id> with --base (omit --readiness for these detail "
               "queries); --detail obligations or outstanding with --readiness."
             : "Use --detail obligations [--id <subject-id>] with optional --milestone "
               "for blocking gaps; --detail outstanding [--id <record-id>] for planning."}};
    if (result.contains("catalog")) {
        const auto& catalog = result.at("catalog");
        summary["contractRevision"] = catalog.at("contractRevision");
        summary["recordCount"] = catalog.at("records").size();
        summary["authorization"] = catalog.at("authorization");
        summary["coverage"] = coverage_summary(catalog.at("coverage"));
        if (!positions.is_null())
            summary["coverage"]["positions"] = std::move(positions);
        if (catalog.contains("protection")) {
            const auto& protection = catalog.at("protection");
            auto& compact = summary["protection"];
            for (const auto& [key, value] : protection.items()) {
                if (key != "impact")
                    compact[key] = value;
                else
                    compact[key] = {{"changed", sample(value.at("changed"))},
                                    {"moved", sample(value.at("moved"))},
                                    {"affectedCount", value.at("affected").size()},
                                    {"bounded", value.at("bounded")},
                                    {"unverified", value.at("unverified")}};
            }
        }
        result.erase("catalog");
    }
    if (result.contains("readiness")) {
        const auto& report = result.at("readiness");
        summary["contractRevision"] = report.at("contractRevision");
        if (!summary.contains("authorization"))
            summary["authorization"] = report.at("authorization");
        summary["readiness"] = readiness_summary(report);
        result.erase("readiness");
    }
    result["summary"] = std::move(summary);
}

void compact_narrative_metrics(Json& metrics)
{
    metrics.erase("routes");
    metrics.erase("sourceRevisions");
    // Invalid catalogs have no planning aggregates or findings to summarize.
    if (metrics.contains("budgetFindings")) {
        const auto& findings = metrics.at("budgetFindings");
        auto summary = budget_summary(findings);
        metrics.erase("budgetFindings");
        metrics["budgetFindingsSummary"] = std::move(summary);
    }
    metrics["fullDetail"] =
        "Use --detail route-index [--id <event-or-branch-id>] to discover witnessed routes; "
        "--detail route --id <route-id> for a route; "
        "--detail budget [--id <dimension-or-route-id>] for findings.";
}

bool NarrativeDetailRequest::consume(const std::string& option, const std::string& value)
{
    if (value.empty())
        return false;
    if (option == "--detail" && kind.empty()) {
        kind = value;
        return true;
    }
    if (option == "--id" && id.empty()) {
        id = value;
        return true;
    }
    return false;
}

bool NarrativeDetailRequest::valid(const std::string& operation, bool json, bool compact,
                                   bool readiness, bool baseline, std::size_t milestones) const
{
    if (kind.empty())
        return id.empty();
    if (!json || !compact)
        return false;
    if (operation == "metrics")
        return kind == "route-index" || (kind == "route" && !id.empty()) || kind == "budget";
    if (kind == "obligations" || kind == "outstanding")
        return (operation == "readiness" || readiness) &&
               (kind == "obligations" ? milestones <= 1 : milestones == 0);
    if (operation != "validate" || readiness)
        return false;
    if (kind == "impact-index" || kind == "impact")
        return baseline && (kind == "impact-index" ? id.empty() : !id.empty());
    return !id.empty() && (kind == "event" || kind == "milestone-routes" || kind == "puzzle");
}

namespace {
Json matching_rows(const Json& rows, const std::string& key, const std::string& id)
{
    Json selected = Json::array();
    for (const auto& row : rows)
        if (id.empty() || (row.contains(key) && row.at(key) == id))
            selected.push_back(row);
    return selected;
}

void select_metrics_detail(Json& detail, const Json& metrics, const NarrativeDetailRequest& request)
{
    for (const auto* key : {"metricsVersion", "contractRevision", "catalogSourceRevision"})
        detail[key] = metrics.at(key);
    if (!metrics.contains("routes")) {
        detail["selection"]["status"] = "unavailable";
        return;
    }
    detail["routeCoverage"] = metrics.at("routeCoverage");
    detail["routeBounds"] = metrics.at("routeBounds");
    const auto& findings = metrics.at("budgetFindings");
    detail["budgetFindingsSummary"] = budget_summary(findings);
    const auto& routes = metrics.at("routes");
    detail["selection"]["total"] = request.kind == "budget" ? findings.size() : routes.size();
    if (request.kind == "route-index") {
        for (const auto& route : routes) {
            const auto& events = route.at("completedEvents");
            const auto& branches = route.at("chosenBranches");
            if (!request.id.empty() &&
                std::find(events.begin(), events.end(), request.id) == events.end() &&
                std::find(branches.begin(), branches.end(), request.id) == branches.end())
                continue;
            Json row = Json::object();
            for (const auto* key : {"id", "status", "wordCount", "narrativeMinutes",
                                    "explorationMinutes", "totalMinutes"})
                row[key] = route.at(key);
            std::set<std::string> codes;
            for (const auto& issue : route.at("durationIssues"))
                codes.insert(issue.at("code").get<std::string>());
            row["durationIssueCodes"] = codes;
            detail["items"].push_back(std::move(row));
        }
    } else if (request.kind == "route") {
        detail["items"] = matching_rows(routes, "id", request.id);
        if (detail["items"].size() > 1)
            detail["selection"]["status"] = "ambiguous";
    } else {
        for (const auto& finding : findings)
            if (request.id.empty() || finding.at("dimension") == request.id ||
                (finding.contains("routeId") && finding.at("routeId") == request.id))
                detail["items"].push_back(finding);
        detail["budgetFindingsSummary"]["detailsOmitted"] =
            detail["items"].size() != findings.size();
    }
}

void select_readiness_detail(Json& detail, const Json& report,
                             const NarrativeDetailRequest& request)
{
    for (const auto* key : {"contractRevision", "stage", "view", "qualitative"})
        detail[key] = report.at(key);
    if (!detail.contains("authorization"))
        detail["authorization"] = report.at("authorization");
    const auto& focus = report.at("focus");
    detail["wholeStoryMinimum"] = focus.at("minimum");
    detail["unverified"] = focus.at("unverified");
    detail["wholeStoryBlockingCount"] = focus.at("blockingGaps").size();
    if (request.kind == "outstanding") {
        detail["scope"] = "whole-story";
        detail["selection"]["total"] = report.at("outstanding").size();
        detail["items"] = matching_rows(report.at("outstanding"), "id", request.id);
        return;
    }
    if (report.at("clusters").empty()) {
        detail["minimum"] = focus.at("minimum");
        detail["selection"]["total"] = focus.at("blockingGaps").size();
        detail["items"] = matching_rows(focus.at("blockingGaps"), "subjectId", request.id);
        detail["scope"] = "whole-story";
    } else {
        const auto& cluster = report.at("clusters").front();
        detail["scope"] = cluster.at("id");
        detail["minimum"] = cluster.at("minimum");
        if (cluster.contains("diagnostic")) {
            detail["selection"]["status"] = "unavailable";
            return;
        }
        detail["bounded"] = cluster.at("bounded");
        detail["selection"]["total"] = cluster.at("findings").size();
        detail["items"] = matching_rows(cluster.at("findings"), "subjectId", request.id);
    }
}

void select_catalog_detail(Json& detail, const Json& catalog, const NarrativeDetailRequest& request)
{
    detail["contractRevision"] = catalog.at("contractRevision");
    detail["authorization"] = catalog.at("authorization");
    const auto& coverage = catalog.at("coverage");
    detail["search"] = coverage.at("search");
    detail["progressionUnverified"] = coverage.at("unverified");
    detail["minimumProgress"] = coverage.at("minimumProgress");
    if (catalog.contains("protection")) {
        const auto& protection = catalog.at("protection");
        auto& retained = detail["protection"];
        for (const auto& [key, value] : protection.items())
            if (key != "impact")
                retained[key] = value;
        if (protection.contains("impact")) {
            const auto& impact = protection.at("impact");
            retained["impact"] = {{"bounded", impact.at("bounded")},
                                  {"unverified", impact.at("unverified")},
                                  {"changedCount", impact.at("changed").size()},
                                  {"movedCount", impact.at("moved").size()},
                                  {"affectedCount", impact.at("affected").size()}};
        }
    }
    if (request.kind == "obligations" || request.kind == "outstanding")
        return;
    if (!request.id.empty() && std::count_if(catalog.at("records").begin(),
                                             catalog.at("records").end(), [&](const Json& record) {
                                                 return record.at("metadata").at("id") ==
                                                        request.id;
                                             }) > 1) {
        detail["selection"]["status"] = "ambiguous";
        return;
    }
    if (request.kind == "impact" || request.kind == "impact-index") {
        if (!catalog.contains("protection") || !catalog.at("protection").contains("impact")) {
            detail["selection"]["status"] = "unavailable";
            return;
        }
        const auto& impact = catalog.at("protection").at("impact");
        detail["selection"]["total"] = impact.at("affected").size();
        detail["changed"] = Json::array();
        for (const auto& id : impact.at("changed"))
            if (request.id.empty() || id == request.id)
                detail["changed"].push_back(id);
        detail["moved"] = matching_rows(impact.at("moved"), "id", request.id);
        for (const auto& row : impact.at("affected")) {
            if (request.kind == "impact-index")
                detail["items"].push_back({{"id", row.at("id")}, {"reason", row.at("reason")}});
            else if (row.at("id") == request.id)
                detail["items"].push_back(row);
        }
        if (!request.id.empty() && detail["items"].empty() && detail["changed"].empty() &&
            detail["moved"].empty())
            detail["selection"]["status"] = "no-match";
        return;
    }
    const char* group = request.kind == "event"              ? "eventProgress"
                        : request.kind == "milestone-routes" ? "milestoneRoutes"
                                                             : "puzzleSolutions";
    detail["selection"]["total"] = coverage.at(group).size();
    detail["items"] = matching_rows(coverage.at(group), "id", request.id);
    if (detail["items"].size() > 1)
        detail["selection"]["status"] = "ambiguous";
    if (request.kind == "event") {
        detail["branchProgress"] =
            matching_rows(coverage.at("branchProgress"), "event", request.id);
        detail["unverifiedBranches"] =
            matching_rows(coverage.at("unverifiedBranches"), "id", request.id);
    }
}
} // namespace

void select_narrative_detail(Json& result, const NarrativeDetailRequest& request)
{
    Json detail = {{"selection",
                    {{"kind", request.kind},
                     {"id", request.id.empty() ? Json(nullptr) : Json(request.id)},
                     {"status", "matched"},
                     {"total", nullptr},
                     {"truncated", false}}},
                   {"items", Json::array()}};
    if (result.contains("metrics")) {
        select_metrics_detail(detail, result.at("metrics"), request);
        result.erase("metrics");
    }
    if (result.contains("catalog")) {
        select_catalog_detail(detail, result.at("catalog"), request);
        result.erase("catalog");
    }
    if (result.contains("readiness")) {
        select_readiness_detail(detail, result.at("readiness"), request);
        result.erase("readiness");
    }
    auto& selection = detail["selection"];
    if (selection["status"] == "matched" && !request.id.empty() && detail["items"].empty() &&
        request.kind != "impact")
        selection["status"] = "no-match";
    if (selection["status"] == "ambiguous") {
        detail["items"] = Json::array();
        detail.erase("branchProgress");
        detail.erase("unverifiedBranches");
    }
    selection["count"] = detail["items"].size();
    if (selection["status"] != "matched") {
        // Missing witnessed evidence does not establish impossibility or absence from the Story.
        result["diagnostics"].push_back(
            {{"code", "invalid-detail-selection"},
             {"severity", "error"},
             {"path", "/"},
             {"message", "Narrative detail selection " + request.kind + " " + request.id + " is " +
                             selection.at("status").get<std::string>() +
                             "; inspect diagnostics and analysis bounds. No matching evidence "
                             "does not establish unreachability."}});
        result["success"] = false;
        result["exitCode"] = 1;
    }
    result["detail"] = std::move(detail);
}

std::string narrative_result_message(const Json& result)
{
    std::ostringstream out;
    out << "Diagnostics: " << result.at("diagnostics").size();
    if (result.contains("catalog")) {
        const auto& catalog = result.at("catalog");
        out << "; authorization: " << catalog.at("authorization").at("status").get<std::string>();
        if (catalog.contains("protection")) {
            const auto& protection = catalog.at("protection");
            out << "; protection: " << protection.at("status").get<std::string>();
            for (const auto& f : protection.at("findings"))
                out << "\n  " << f.at("decisionId").get<std::string>() << ": "
                    << f.at("category").get<std::string>() << " (approval required)";
        }
    }
    if (result.contains("readiness")) {
        const auto& r = result.at("readiness");
        out << "\nReadiness (" << r.at("view").get<std::string>() << ", "
            << r.at("stage").get<std::string>()
            << ") whole Story: " << r.at("focus").at("minimum").get<std::string>();
        for (const auto& cluster : r.at("clusters"))
            out << "\n  " << cluster.at("id").get<std::string>() << ": "
                << cluster.at("minimum").get<std::string>();
    }
    return out.str();
}
} // namespace noveltea::cli
