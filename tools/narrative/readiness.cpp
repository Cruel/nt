#include "catalog.hpp"
#include "catalog_internal.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace noveltea::narrative {
namespace {
constexpr std::array<const char*, 5> stage_names{"foundation", "architecture", "interactive",
                                                 "composition", "review"};
constexpr std::size_t cluster_limit = 128;
constexpr int no_depth_limit = 0;
bool partial(const Record& r)
{
    return json_access::value_or(r.metadata, "completeness", std::string("complete")) == "partial";
}
std::string id(const Record& r) { return r.metadata["id"].as<std::string>(); }
std::string type(const Record& r) { return r.metadata["type"].as<std::string>(); }
bool has(const Json& arr, const Json& value)
{
    return std::find(arr.array_range().begin(), arr.array_range().end(), value) !=
           arr.array_range().end();
}
bool has_id(const Json& arr, const std::string& value) { return has(arr, value); }
const Json* coverage_item(const Json& items, const std::string& key, const std::string& value)
{
    for (const auto& item : items.array_range())
        if (item.at(key) == value)
            return &item;
    return nullptr;
}
std::string state_status(const Json& finding)
{
    const auto status = json_access::value_or(finding, "status", std::string("unverified"));
    if (status == "reachable")
        return "satisfied";
    if (status == "incomplete")
        return "missing";
    if (status == "impossible")
        return "blocked";
    return "unverified";
}
std::string route_status(const Json& routes)
{
    bool unknown = false, incomplete = false;
    for (const auto& route : routes.array_range()) {
        const auto status = state_status(route);
        if (status == "satisfied")
            return status;
        unknown = unknown || status == "unverified";
        incomplete = incomplete || status == "missing";
    }
    return unknown ? "unverified" : incomplete || routes.empty() ? "missing" : "blocked";
}
std::string message_for(std::string_view status)
{
    if (status == "satisfied")
        return "Declared structural evidence is reachable; presentation and gameplay remain "
               "unverified.";
    if (status == "missing")
        return "Complete the declared narrative requirements before handoff.";
    if (status == "blocked")
        return "No declared reachable route satisfies this requirement; revise its dependencies.";
    return "Insufficient structural proof; investigate unknown conditions, invalid inputs or "
           "search limits.";
}
std::string due_by(const Record& r)
{
    const auto t = type(r);
    if (t == "creative-direction")
        return "foundation";
    if (t == "milestone" || t == "event" || t == "puzzle" || t == "choice-point" ||
        t == "revelation" || t == "narrative-position")
        return "interactive";
    if (t == "authored-content")
        return "composition";
    return "architecture";
}
std::string pointer_field(std::string field)
{
    std::replace(field.begin(), field.end(), '.', '/');
    return "/" + field;
}
Json outstanding(const Catalog& catalog)
{
    Json items = Json::array();
    for (const auto& r : catalog.records) {
        if (!partial(r))
            continue;
        const auto& m = r.metadata;
        auto add = [&](const std::string& field, const std::string& code,
                       const std::string& required_by, const std::string& message) {
            items.push_back(catalog.located(r, pointer_field(field),
                                            Json::object({{"id", id(r)},
                                                          {"type", type(r)},
                                                          {"field", field},
                                                          {"code", code},
                                                          {"requiredBy", required_by},
                                                          {"message", message}})));
        };
        if (type(r) == "milestone" && m["fulfillment"]["any_of"].empty())
            add("fulfillment.any_of", "supply-relationship", "interactive",
                "Bind a nonempty Event fulfillment alternative.");
        if (type(r) == "event") {
            if (m["consequences"].empty())
                add("consequences", "supply-content", "interactive",
                    "Describe a consequence of this Event.");
            if (m["prerequisites"]["any_of"].empty())
                add("prerequisites.any_of", "supply-alternatives", "interactive",
                    "Declare an enabling alternative; an empty list is unfinished.");
            for (std::size_t i = 0; i < m["steps"].size(); ++i)
                if (m["steps"][i]["branches"].empty())
                    add("steps." + std::to_string(i) + ".branches", "supply-alternatives",
                        "interactive", "Define an executable branch or remove the step.");
        }
        if (type(r) == "choice-point" && m["outcomes"].size() < 2)
            add("outcomes", "supply-alternatives", "interactive",
                "Declare at least two distinct meaningful outcomes.");
        if (type(r) == "puzzle") {
            if (m["clues"].empty())
                add("clues", "supply-relationship", "interactive", "Link authored clue content.");
            if (m["solutions"].empty())
                add("solutions", "supply-relationship", "interactive", "Link a resolution Event.");
        }
        if (type(r) == "authored-content" && m["events"].empty())
            add("events", "supply-relationship", "composition",
                "Bind this Authored Content to an Event.");
        bool owed = false;
        for (const auto& item : items.array_range())
            if (item["id"] == id(r))
                owed = true;
        if (!owed)
            add("completeness", "confirm-completion", due_by(r),
                "Review the partial record and explicitly mark it complete.");
    }
    return items;
}

struct Gate {
    Catalog source;
    Json evidence;
    Json obligations;
    Json stages = Json::object();
    std::map<std::string, Json> findings;
};
Json finding(const Catalog& catalog, const Record* record, const std::string& stage,
             const std::string& code, const std::string& status, const std::string& message,
             const std::string& pointer = "", Json witnesses = Json::array(),
             const std::string& subject = "")
{
    const auto subject_id = subject.empty() ? (record ? id(*record) : "catalog") : subject;
    Json result = Json::object({{"requirementId", stage + "/" + code + "/" + subject_id + pointer},
                                {"code", code},
                                {"status", status},
                                {"requiredBy", stage},
                                {"subjectId", subject_id},
                                {"message", message},
                                {"witnesses", witnesses}});
    if (record)
        return catalog.located(*record, pointer, std::move(result));
    return catalog.located(Record{".", Json::null(), {}, {}, {{"", {1, 1}}}}, "",
                           std::move(result));
}
Json witness(const std::string& source, const std::string& target, const std::string& pointer)
{
    return Json::object({{"sourceId", source}, {"targetId", target}, {"pointer", pointer}});
}
Json evidence_witness(const Json& item)
{
    Json witnesses = Json::array();
    if (item.contains("witness"))
        for (const auto& predecessor : item["witness"].array_range())
            witnesses.push_back(
                Json::object({{"sourceId", predecessor}, {"code", "completed-event"}}));
    if (item.contains("branches"))
        for (const auto& branch : item["branches"].array_range())
            witnesses.push_back(Json::object({{"sourceId", branch}, {"code", "event-branch"}}));
    return witnesses;
}
Gate assess(const Catalog& source, bool approved, const Json* analyzed_coverage = nullptr)
{
    Gate out;
    for (const auto& r : source.records)
        if ((!approved && r.metadata["status"] != "superseded") ||
            (approved && r.metadata["status"] == "approved"))
            out.source.records.push_back(r);
    std::set<std::string> paths, ids;
    for (const auto& r : out.source.records) {
        paths.insert(r.path);
        ids.insert(id(r));
    }
    std::set<std::string> admitted_paths;
    for (const auto& r : source.records)
        admitted_paths.insert(r.path);
    // Rejected records have no trustworthy status; only admitted out-of-scope
    // records can safely have their diagnostics excluded from readiness.
    const std::set<std::string> computed{"chronology-cycle",        "required-predecessor-cycle",
                                         "impossible-prerequisite", "impossible-fulfillment",
                                         "impossible-branch",       "unobtainable-puzzle-solution",
                                         "unobtainable-puzzle-clue"};
    for (const auto& d : source.diagnostics.array_range())
        if (!computed.contains(d.at("code").as<std::string>()) &&
            (paths.contains(d["path"].as<std::string>()) ||
             (d["path"] != "." && !admitted_paths.contains(d["path"].as<std::string>())) ||
             (d["path"] == "." && d["code"] == "io")))
            out.source.diagnostics.push_back(d);
    for (const auto& ref : source.references.array_range())
        if (ids.contains(ref["source"].as<std::string>())) {
            out.source.references.push_back(ref);
            if (!ids.contains(ref["target"].as<std::string>())) {
                Json d = ref;
                d["code"] = "scope-reference-missing";
                d["severity"] = "error";
                d["message"] = "Typed dependency " + ref["target"].as<std::string>() +
                               " is unavailable in this status scope.";
                out.source.diagnostics.push_back(std::move(d));
            }
        }
    // Reuse the full-catalog analysis only when this status scope retains every
    // record in the same order and both source and scoped diagnostics are empty.
    if (analyzed_coverage && out.source.records.size() == source.records.size() &&
        source.diagnostics.empty() && out.source.diagnostics.empty())
        out.evidence = *analyzed_coverage;
    else
        out.evidence = analyze(out.source);
    out.obligations = outstanding(out.source);
    std::map<std::string, const Record*> by_id;
    for (const auto& r : out.source.records)
        by_id[id(r)] = &r;
    auto get = [&](const std::string& name) -> const Record* {
        const auto it = by_id.find(name);
        return it == by_id.end() ? nullptr : it->second;
    };
    auto add = [&](const std::string& stage, const std::string& code, const std::string& status,
                   const std::string& message, const Record* r = nullptr,
                   const std::string& pointer = "", Json witnesses = Json::array(),
                   const std::string& subject = "") {
        auto& items = out.findings[stage];
        if (!items.is_array())
            items = Json::array();
        items.push_back(finding(out.source, r, stage, code, status, message, pointer,
                                std::move(witnesses), subject));
    };
    const auto records_of_type = [&](const std::string& t) {
        std::vector<const Record*> found;
        for (const auto& r : out.source.records)
            if (type(r) == t)
                found.push_back(&r);
        return found;
    };
    const auto directions = records_of_type("creative-direction");
    if (directions.size() != 1)
        add("foundation", "creative-direction-required", "missing",
            "Establish exactly one current Creative Direction.");
    else
        add("foundation", "creative-direction-present",
            partial(*directions.front()) ? "missing" : "satisfied",
            partial(*directions.front()) ? "Complete the Creative Direction."
                                         : "One current Creative Direction is declared.",
            directions.front(), "/id");
    for (const auto& obligation : out.obligations.array_range()) {
        const auto stage = obligation["requiredBy"].as<std::string>();
        const auto* r = get(obligation["id"].as<std::string>());
        add(stage, obligation["code"].as<std::string>(), "missing",
            obligation["message"].as<std::string>(), r, obligation["pointer"].as<std::string>(),
            Json::array());
    }
    const auto arcs = records_of_type("arc");
    const auto milestones = records_of_type("milestone");
    if (arcs.empty())
        add("architecture", "arc-required", "missing", "Declare a Story Arc.");
    if (milestones.empty())
        add("architecture", "milestone-required", "missing", "Declare a Milestone.");
    for (const auto* arc : arcs) {
        Json edges = Json::array();
        for (const auto* milestone : milestones)
            if (has_id(milestone->metadata["arcs"], id(*arc)))
                edges.push_back(witness(id(*milestone), id(*arc), "/arcs"));
        add("architecture", "arc-milestone-binding", edges.empty() ? "missing" : "satisfied",
            edges.empty() ? "Bind an affecting Milestone to this Arc."
                          : "A declared Milestone affects this Arc.",
            arc, "/id", edges);
    }
    for (const auto* milestone : milestones) {
        const auto* coverage = coverage_item(out.evidence["milestoneRoutes"], "id", id(*milestone));
        const auto fulfillment_status =
            coverage ? route_status((*coverage)["routes"]) : "unverified";
        const bool realized = fulfillment_status == "satisfied";
        const auto status = partial(*milestone) ? std::string("satisfied") : fulfillment_status;
        add("architecture", "milestone-route", status,
            realized ? "A declared fulfillment alternative is reachable."
            : partial(*milestone)
                ? "Partial Milestone binding may be deferred to interactive design."
                : "Complete Milestone lacks a proven fulfillment alternative.",
            milestone, "/fulfillment", coverage ? (*coverage)["routes"] : Json::array());
        add("interactive", "milestone-fulfillment", fulfillment_status,
            realized ? "A fulfillment alternative is structurally reachable."
                     : "Complete a reachable fulfillment alternative.",
            milestone, "/fulfillment", coverage ? (*coverage)["routes"] : Json::array());
        if (coverage)
            for (const auto& route : (*coverage)["routes"].array_range())
                add("interactive", "milestone-alternative", state_status(route),
                    message_for(state_status(route)), milestone,
                    json_access::value_or(route, "pointer", std::string("/fulfillment")),
                    evidence_witness(route),
                    id(*milestone) + "#" + std::to_string(route["alternative"].as<int>()));
    }
    for (const auto& event : out.evidence["eventProgress"].array_range()) {
        const auto* r = get(event["id"].as<std::string>());
        add("interactive", "event-access", state_status(event), message_for(state_status(event)), r,
            json_access::value_or(event, "pointer", std::string("/prerequisites")),
            evidence_witness(event));
    }
    for (const auto& branch : out.evidence["branchProgress"].array_range()) {
        const auto* r = get(branch["event"].as<std::string>());
        add("interactive", "event-branch", state_status(branch), message_for(state_status(branch)),
            r, json_access::value_or(branch, "pointer", std::string("/steps")),
            evidence_witness(branch),
            branch["event"].as<std::string>() + "#" + branch["step"].as<std::string>() + "/" +
                branch["branch"].as<std::string>());
    }
    for (const auto& puzzle : out.evidence["puzzleSolutions"].array_range()) {
        const auto* r = get(puzzle["id"].as<std::string>());
        for (const auto& solution : puzzle["solutions"].array_range()) {
            const auto target = solution["event"].as<std::string>();
            add("interactive", "puzzle-solution", state_status(solution),
                message_for(state_status(solution)), r,
                json_access::value_or(solution, "pointer", std::string("/solutions")),
                Json::array({witness(id(*r), target, "/solutions")}), id(*r) + "#" + target);
            const auto& access = solution["clueAccess"];
            Json refs = Json::array();
            for (const auto& clue : access["availableClues"].array_range())
                refs.push_back(witness(id(*r), clue.as<std::string>(), "/clues"));
            add("interactive", "puzzle-clue-access", state_status(access),
                message_for(state_status(access)), r, "/clues", refs, id(*r) + "#" + target);
        }
    }
    const auto events = records_of_type("event");
    std::map<std::tuple<std::string, std::string, std::string>, std::size_t> reachable_branches;
    for (const auto& evidence : out.evidence["branchProgress"].array_range())
        if (evidence["status"] == "reachable")
            ++reachable_branches[{evidence["event"].as<std::string>(),
                                  evidence["step"].as<std::string>(),
                                  evidence["branch"].as<std::string>()}];
    for (const auto* choice : records_of_type("choice-point")) {
        const auto choice_id = id(*choice);
        for (const auto& outcome : choice->metadata["outcomes"].array_range()) {
            bool found = false;
            Json witnesses = Json::array();
            for (const auto* event : events) {
                const auto event_id = id(*event);
                for (const auto& step : event->metadata["steps"].array_range()) {
                    const auto& step_id = step["id"].as<std::string>();
                    for (const auto& branch : step["branches"].array_range()) {
                        const auto& branch_id = branch["id"].as<std::string>();
                        for (const auto& effect : branch["effects"].array_range())
                            if (effect["kind"] == "outcome" &&
                                effect["choice_point"] == choice_id && effect["value"] == outcome) {
                                const auto it =
                                    reachable_branches.find({event_id, step_id, branch_id});
                                if (it != reachable_branches.end()) {
                                    found = true;
                                    for (std::size_t n = 0; n < it->second; ++n)
                                        witnesses.push_back(witness(event_id, choice_id, "/steps"));
                                }
                            }
                    }
                }
            }
            add("interactive", "choice-outcome",
                found                            ? "satisfied"
                : out.source.diagnostics.empty() ? "missing"
                                                 : "unverified",
                found ? "A reachable Event branch assigns this outcome."
                      : "Realize this Choice Point outcome in a reachable Event branch.",
                choice, "/outcomes", witnesses, choice_id + "#" + outcome.as<std::string>());
        }
    }
    for (const auto& position : out.evidence["narrativeState"].array_range()) {
        const auto* r = get(position["id"].as<std::string>());
        bool unknown = position["status"] != "reachable";
        for (const auto& state : position["state"].array_range())
            unknown = unknown || state["status"] == "unverified";
        add("interactive", "position-continuity", unknown ? "unverified" : "satisfied",
            unknown ? "Narrative Position includes unverified state or reachability."
                    : "Declared Narrative Position predicates are structurally classified.",
            r, "/at");
    }
    for (const auto* event : records_of_type("event")) {
        Json witnesses = Json::array();
        for (const auto* content : records_of_type("authored-content"))
            if (!partial(*content) && has_id(content->metadata["events"], id(*event)))
                witnesses.push_back(witness(id(*content), id(*event), "/events"));
        add("composition", "event-authored-content", witnesses.empty() ? "missing" : "satisfied",
            witnesses.empty() ? "Supply completed linked Authored Content for this Event."
                              : "The Event has completed linked Authored Content.",
            event, "/id", witnesses);
    }
    // Scope diagnostics cannot certify any graph-dependent stage; foundation
    // remains independently evaluable when a later Event fails validation.
    for (const auto& d : out.source.diagnostics.array_range()) {
        const bool foundational =
            d["code"] != "scope-reference-missing" &&
            (d["path"] == "." || !admitted_paths.contains(d["path"].as<std::string>()) ||
             std::any_of(directions.begin(), directions.end(),
                         [&](const Record* r) { return r->path == d["path"].as<std::string>(); }));
        const std::string due = foundational ? "foundation" : "architecture";
        auto issue = finding(out.source, nullptr, due, d["code"].as<std::string>(), "blocked",
                             d["message"].as<std::string>(),
                             json_access::value_or(d, "pointer", std::string("")), Json::array(),
                             json_access::value_or(d, "path", std::string("")) + ":" +
                                 std::to_string(json_access::value_or(d, "line", 1)));
        issue["path"] = d["path"];
        issue["line"] = json_access::value_or(d, "line", 1);
        issue["column"] = json_access::value_or(d, "column", 1);
        auto& issues = out.findings[due];
        if (!issues.is_array())
            issues = Json::array();
        issues.push_back(std::move(issue));
    }
    if (out.evidence["search"]["truncated"].as<bool>())
        add("interactive", "search-limit", "unverified",
            "State exploration exceeded its bound; no readiness guarantee is possible.");
    const std::map<std::string, Json> qualitative{
        {"foundation", Json::array({"foundation-coherence"})},
        {"architecture", Json::array({"creative-direction-alignment", "arc-payoff-and-pacing"})},
        {"interactive", Json::array({"puzzle-fairness", "player-agency", "prose-only-intent"})},
        {"composition", Json::array({"prose-continuity-and-voice", "revelation-wording",
                                     "vn-presentation-feasibility"})},
        {"review", Json::array({"independent-editorial-review", "agreed-story-scope-completeness",
                                "engine-behavior"})}};
    const std::map<std::string, std::string> requirements{
        {"foundation", "One complete, valid Creative Direction."},
        {"architecture", "At least one Arc and Milestone; every Arc is covered and complete "
                         "Milestones have reachable routes."},
        {"interactive", "Every declared Event, Milestone alternative, branch, Choice outcome, "
                        "Puzzle clue/solution and Position is structurally assessed."},
        {"composition", "Every declared Event has completed linked Authored Content."},
        {"review", "Independent editorial and VN production feasibility review remains required."}};
    Json cumulative = Json::array();
    for (const auto* stage : stage_names) {
        Json own = out.findings.contains(stage) ? out.findings.at(stage) : Json(Json::array());
        for (const auto& item : own.array_range())
            if (item["status"] != "satisfied")
                cumulative.push_back(item);
        const std::string minimum = !cumulative.empty()              ? "needs-work"
                                    : std::string(stage) == "review" ? "unverified"
                                                                     : "passed";
        out.stages[stage] = Json::object({{"minimum", minimum},
                                          {"requirements", Json::array({requirements.at(stage)})},
                                          {"findings", own},
                                          {"blockingGaps", cumulative},
                                          {"unverified", qualitative.at(stage)}});
    }
    return out;
}

struct Cluster {
    std::set<std::string> ids;
    bool truncated = false;
};
Cluster cluster(const Catalog& source, const std::string& milestone)
{
    Cluster result;
    std::map<std::string, const Record*> records;
    for (const auto& record : source.records)
        records[id(record)] = &record;
    const auto slot = [](Json predicate) {
        predicate.erase("value");
        return json_access::dump(json_access::to_sorted(predicate));
    };
    std::map<std::string, std::set<std::string>> producers;
    for (const auto& record : source.records)
        if (type(record) == "event")
            for (const auto& step : record.metadata["steps"].array_range())
                for (const auto& branch : step["branches"].array_range())
                    for (const auto& effect : branch["effects"].array_range())
                        producers[slot(effect)].insert(id(record));
    std::vector<std::string> queue;
    auto enqueue = [&](const std::string& key) {
        if (!records.contains(key) || result.ids.contains(key))
            return;
        if (result.ids.size() >= cluster_limit) {
            result.truncated = true;
            return;
        }
        result.ids.insert(key);
        queue.push_back(key);
    };
    enqueue(milestone);
    for (const auto& r : source.records)
        if (type(r) == "creative-direction" && r.metadata["status"] != "superseded")
            enqueue(id(r));
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const auto current = queue[i];
        const auto* record = records.at(current);
        if (type(*record) == "event") {
            // Typed state requirements depend on writers, not just on the Fact
            // or Relationship record that declares the initial state.
            const auto include_producers = [&](const Json& conditions) {
                for (const auto& condition : conditions.array_range())
                    for (const auto& producer : producers[slot(condition)])
                        enqueue(producer);
            };
            for (const auto& route : record->metadata["prerequisites"]["any_of"].array_range())
                include_producers(
                    (route.contains("conditions") ? route.at("conditions") : Json(Json::array())));
            for (const auto& step : record->metadata["steps"].array_range())
                for (const auto& branch : step["branches"].array_range())
                    include_producers(branch["conditions"]);
        }
        for (const auto& ref : source.references.array_range())
            if (ref["source"] == current)
                enqueue(ref["target"].as<std::string>());
        // Content and Puzzle are reverse links, but other reverse edges (e.g.
        // all Events sharing an Arc) would pull unrelated future Story branches.
        if (type(*record) == "event")
            for (const auto& ref : source.references.array_range())
                if (ref["target"] == current &&
                    (records.contains(ref["source"].as<std::string>()) &&
                     (type(*records.at(ref["source"].as<std::string>())) == "authored-content" ||
                      type(*records.at(ref["source"].as<std::string>())) == "puzzle")))
                    enqueue(ref["source"].as<std::string>());
    }
    return result;
}

Json project_truncated_stages(Json stages, const Catalog& source, const Cluster& bounds)
{
    std::set<std::string> omitted_paths;
    for (const auto& record : source.records)
        if (!bounds.ids.contains(id(record)))
            omitted_paths.insert(record.path);
    for (auto& entry : stages.object_range()) {
        auto& stage = entry.value();
        for (const auto* key : {"findings", "blockingGaps"}) {
            auto& items = stage[key];
            items.erase(std::remove_if(items.array_range().begin(), items.array_range().end(),
                                       [&](const Json& item) {
                                           return omitted_paths.contains(
                                               item.at("path").as<std::string>());
                                       }),
                        items.array_range().end());
        }
        stage["minimum"] = "unverified";
    }
    return stages;
}
} // namespace

Json readiness_from_catalog(const Catalog& source, const std::string& stage,
                            const std::string& view, const std::vector<std::string>& milestones,
                            const Json* analyzed_coverage)
{
    const auto& contract = parsed_contract();
    auto design = assess(source, false, analyzed_coverage);
    auto approved = assess(source, true, analyzed_coverage);
    const auto& focus = view == "approved" ? approved : design;
    Json results = Json::array();
    std::set<std::string> selected;
    for (const auto& target : milestones) {
        const auto* record = source.find(target);
        if (!record || type(*record) != "milestone" ||
            std::count_if(source.records.begin(), source.records.end(),
                          [&](const Record& r) { return id(r) == target; }) != 1 ||
            !selected.insert(target).second) {
            results.push_back(Json::object({{"id", target},
                                            {"minimum", "unverified"},
                                            {"diagnostic", "invalid-milestone-id"}}));
            continue;
        }
        auto bounds = cluster(source, target);
        Json stages;
        if (bounds.truncated) {
            // A capped record list is not a closed graph. Report evidence from the
            // full status view instead of treating omitted records as missing.
            stages = project_truncated_stages(focus.stages, source, bounds);
        } else {
            Catalog scoped;
            for (const auto& r : source.records)
                if (bounds.ids.contains(id(r)))
                    scoped.records.push_back(r);
            for (const auto& ref : source.references.array_range())
                if (bounds.ids.contains(ref["source"].as<std::string>()))
                    scoped.references.push_back(ref);
            for (const auto& d : source.diagnostics.array_range())
                if (d["path"] == "." ||
                    std::none_of(
                        source.records.begin(), source.records.end(),
                        [&](const Record& r) { return r.path == d["path"].as<std::string>(); }) ||
                    std::any_of(scoped.records.begin(), scoped.records.end(), [&](const Record& r) {
                        return r.path == d["path"].as<std::string>();
                    }))
                    scoped.diagnostics.push_back(d);
            const Json* scoped_coverage =
                (analyzed_coverage && scoped.records.size() == source.records.size() &&
                 source.diagnostics.empty() && scoped.diagnostics.empty())
                    ? analyzed_coverage
                    : nullptr;
            stages = assess(scoped, view == "approved", scoped_coverage).stages;
        }
        Json ids = Json::array();
        for (const auto& value : bounds.ids)
            ids.push_back(value);
        results.push_back(
            Json::object({{"id", target},
                          {"minimum", stages[stage]["minimum"]},
                          {"recordIds", ids},
                          {"bounded", Json::object({{"maxDepth", no_depth_limit},
                                                    {"maxRecords", cluster_limit},
                                                    {"truncated", bounds.truncated}})},
                          {"findings", stages[stage]["blockingGaps"]},
                          {"stages", std::move(stages)}}));
    }
    return Json::object(
        {{"contractRevision", contract["revision"]},
         {"stage", stage},
         {"view", view},
         {"enrichmentAllowed", true},
         {"design", Json::object({{"stages", design.stages}})},
         {"approved", Json::object({{"stages", approved.stages}})},
         {"focus", focus.stages[stage]},
         {"clusters", results},
         {"outstanding", outstanding(source)},
         {"diagnostics", source.diagnostics},
         {"qualitative",
          Json::object(
              {{"status", "not-assessed"},
               {"unverified", Json::array({"editorial-quality", "vn-presentation-feasibility",
                                           "asset-availability", "engine-playability"})}})},
         {"authorization", Json::object({{"status", "not-assessed"}})}});
}

Json readiness_report(const std::filesystem::path& root, const std::string& stage,
                      const std::string& view, const std::vector<std::string>& milestones)
{
    auto source = read_catalog(root);
    // One full-catalog analysis precedes each independently scoped readiness view.
    const auto coverage = analyze(source);
    return readiness_from_catalog(source, stage, view, milestones, &coverage);
}
} // namespace noveltea::narrative
