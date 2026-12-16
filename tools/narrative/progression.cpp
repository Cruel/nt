#include "catalog_internal.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace noveltea::narrative {
namespace {
using Graph = std::map<std::string, std::vector<std::string>>;
using ValueId = std::uint32_t;
constexpr ValueId kAbsentValue = 0;
const Json empty = Json::array();

const Json& state_domains()
{
    static const Json domains = parsed_contract()["record"]["x-stateDomains"];
    return domains;
}

bool contains(const Json& list, const Json& value)
{
    return std::find(list.array_range().begin(), list.array_range().end(), value) !=
           list.array_range().end();
}

bool partial(const Json& m)
{
    return json_access::value_or(m, "completeness", std::string("complete")) == "partial";
}

std::string slot(const Json& predicate)
{
    jsoncons::json sorted = json_access::to_sorted(predicate);
    sorted.erase("value");
    return json_access::dump(sorted);
}

bool reaches(const Graph& graph, const std::string& from, const std::string& target)
{
    std::set<std::string> seen;
    std::vector<std::string> pending{from};
    while (!pending.empty()) {
        auto id = std::move(pending.back());
        pending.pop_back();
        if (id == target)
            return true;
        if (!seen.insert(id).second)
            continue;
        const auto next = graph.find(id);
        if (next != graph.end())
            pending.insert(pending.end(), next->second.begin(), next->second.end());
    }
    return false;
}

// Compact runtime-sized bitset with inline storage for <= 256 bits (zero heap allocations for
// ordinary Stories while remaining unbounded for larger catalogs).
struct Bitset {
    static constexpr std::uint32_t kInlineWords = 4;
    std::uint32_t words = 0;
    std::array<std::uint64_t, kInlineWords> inline_data{};
    std::vector<std::uint64_t> heap_data;

    explicit Bitset(std::size_t bit_count = 0)
    {
        words = static_cast<std::uint32_t>((bit_count + 63) / 64);
        if (words > kInlineWords)
            heap_data.assign(words, 0);
    }

    std::uint64_t* data() noexcept
    {
        return words <= kInlineWords ? inline_data.data() : heap_data.data();
    }
    const std::uint64_t* data() const noexcept
    {
        return words <= kInlineWords ? inline_data.data() : heap_data.data();
    }

    void set(std::size_t bit) noexcept { data()[bit >> 6] |= (std::uint64_t{1} << (bit & 63)); }
    void clear(std::size_t bit) noexcept { data()[bit >> 6] &= ~(std::uint64_t{1} << (bit & 63)); }
    bool test(std::size_t bit) const noexcept
    {
        return (data()[bit >> 6] & (std::uint64_t{1} << (bit & 63))) != 0;
    }

    void clear_all() noexcept { std::fill_n(data(), words, std::uint64_t{0}); }

    template<typename Visitor> void for_each_set(Visitor visit) const
    {
        for (std::uint32_t i = 0; i < words; ++i) {
            auto word = data()[i];
            while (word) {
                visit(std::size_t{i} * 64 + std::countr_zero(word));
                word &= word - 1;
            }
        }
    }

    bool any() const noexcept
    {
        const auto* ptr = data();
        for (std::uint32_t i = 0; i < words; ++i)
            if (ptr[i] != 0)
                return true;
        return false;
    }

    bool intersects(const Bitset& other) const noexcept
    {
        const auto* a = data();
        const auto* b = other.data();
        for (std::uint32_t i = 0; i < words; ++i)
            if ((a[i] & b[i]) != 0)
                return true;
        return false;
    }

    bool contains_all(const Bitset& required) const noexcept
    {
        const auto* a = data();
        const auto* r = required.data();
        for (std::uint32_t i = 0; i < words; ++i)
            if ((a[i] & r[i]) != r[i])
                return false;
        return true;
    }

    bool operator==(const Bitset& other) const noexcept
    {
        if (words != other.words)
            return false;
        const auto* a = data();
        const auto* b = other.data();
        for (std::uint32_t i = 0; i < words; ++i)
            if (a[i] != b[i])
                return false;
        return true;
    }
};

std::size_t hash_combine(std::size_t seed, std::uint64_t value) noexcept
{
    value += 0x9e3779b97f4a7c15ULL;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    value ^= (value >> 31);
    return seed ^
           static_cast<std::size_t>(value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

struct StringInterner {
    std::unordered_map<std::string, std::uint32_t> by_text;
    std::vector<std::string> texts;

    std::uint32_t intern(const std::string& text)
    {
        const auto [it, inserted] =
            by_text.try_emplace(text, static_cast<std::uint32_t>(texts.size()));
        if (inserted)
            texts.push_back(text);
        return it->second;
    }

    std::int32_t find(const std::string& text) const
    {
        const auto it = by_text.find(text);
        return it == by_text.end() ? -1 : static_cast<std::int32_t>(it->second);
    }
};

void validate_state(Catalog& catalog)
{
    std::unordered_map<std::string_view, const Record*> by_id;
    by_id.reserve(catalog.records.size());
    for (const auto& record : catalog.records)
        by_id.try_emplace(record.metadata["id"].as_string_view(), &record);
    auto find_record = [&](const Json& id_json) -> const Record* {
        if (!id_json.is_string())
            return nullptr;
        const auto it = by_id.find(id_json.as_string_view());
        return it == by_id.end() ? nullptr : it->second;
    };

    for (const auto& record : catalog.records) {
        const auto& m = record.metadata;
        auto check = [&](const Json& predicates, const std::string& path) {
            std::unordered_map<std::string, const Json*> seen;
            seen.reserve(predicates.size());
            for (std::size_t i = 0; i < predicates.size(); ++i) {
                const auto& p = predicates[i];
                const auto key = slot(p);
                const auto location = path + "/" + std::to_string(i);
                const auto it = seen.find(key);
                if (it != seen.end() && *it->second != p["value"])
                    catalog.report(record, "contradictory-state",
                                   "Simultaneous conditions/effects conflict on one slot; split "
                                   "them into ordered steps or alternatives.",
                                   location);
                seen[key] = &p["value"];
                if (p["kind"] == "outcome") {
                    const auto* choice = find_record(p["choice_point"]);
                    if (choice && choice->metadata["type"] == "choice-point" &&
                        p["value"] != "undecided" &&
                        !contains(choice->metadata["outcomes"], p["value"]))
                        catalog.report(record, "invalid-outcome",
                                       "Use an outcome declared by " +
                                           p["choice_point"].as<std::string>(),
                                       location + "/value");
                }
            }
        };
        if (m["type"] == "character") {
            std::set<std::string> facts;
            const Json initial_knowledge_values =
                m.contains("initial_knowledge") ? m.at("initial_knowledge") : empty;
            for (const auto& k : initial_knowledge_values.array_range())
                if (!facts.insert(k["fact"].as<std::string>()).second)
                    catalog.report(record, "contradictory-state",
                                   "Declare each initial Character/Fact knowledge slot once.",
                                   "/initial_knowledge");
        }
        if (m["type"] == "event") {
            const auto& routes = m["prerequisites"]["any_of"];
            for (std::size_t i = 0; i < routes.size(); ++i)
                check((routes[i].contains("conditions") ? routes[i].at("conditions") : empty),
                      "/prerequisites/any_of/" + std::to_string(i) + "/conditions");
            for (std::size_t i = 0; i < m["steps"].size(); ++i) {
                const auto& branches = m["steps"][i]["branches"];
                for (std::size_t j = 0; j < branches.size(); ++j)
                    for (const auto* field : {"conditions", "effects"})
                        check(branches[j][field], "/steps/" + std::to_string(i) + "/branches/" +
                                                      std::to_string(j) + "/" + field);
            }
        }
        if (m["type"] == "narrative-position") {
            const auto* event = find_record(m["event"]);
            const Json* step = nullptr;
            if (event && event->metadata["type"] == "event")
                for (const auto& s : event->metadata["steps"].array_range())
                    if (s["id"] == json_access::value_or(m, "step", std::string("")))
                        step = &s;
            bool branch_found = !m.contains("branch");
            if (step)
                for (const auto& b : (*step)["branches"].array_range())
                    branch_found = branch_found ||
                                   b["id"] == json_access::value_or(m, "branch", std::string(""));
            if ((m["at"] != "step" && (m.contains("step") || m.contains("branch"))) ||
                (m["at"] == "step" && (!step || !branch_found)))
                catalog.report(record, "invalid-position",
                               "Use entry/exit without step/branch, or name an existing Event step "
                               "and optional branch.",
                               "/at");
        }
    }
}

struct DomainPredicate {
    Json predicate;
    std::uint32_t slot_id = 0;
    ValueId value_id = kAbsentValue;
};

struct SlotValue {
    std::uint32_t slot_id = 0;
    ValueId value_id = kAbsentValue;
    bool is_outcome_pred = false;
};

struct CompiledRoute {
    bool unverified = false;
    bool impossible = false;
    Bitset req_completed;
    Bitset forbid_completed;
    std::vector<SlotValue> conditions;
};

struct CompiledBranch {
    std::uint32_t branch_name = 0;
    std::uint32_t full_branch_id = 0;
    bool unverified = false;
    std::vector<SlotValue> conditions;
    std::vector<SlotValue> effects;
};

struct CompiledStep {
    std::uint32_t step_name = 0;
    std::vector<CompiledBranch> branches;
};

struct CompiledEvent {
    const Record* record = nullptr;
    std::uint32_t event_id = 0;
    bool is_partial = false;
    bool in_chronology_cycle = false;
    std::vector<CompiledRoute> prerequisites;
    std::vector<CompiledStep> steps;
};

struct PreparedModel {
    std::unordered_map<std::string, std::uint32_t> slot_index;
    std::vector<std::string> slot_keys;
    std::vector<ValueId> initial_values;
    std::vector<bool> initial_outcomes;
    std::uint32_t domain_slot_count = 0;
    std::vector<DomainPredicate> domain;

    std::unordered_map<std::string, ValueId> value_by_dump;
    std::vector<Json> value_json;
    ValueId undecided_value_id = kAbsentValue;

    StringInterner event_ids;
    StringInterner step_names;
    StringInterner branch_names;
    StringInterner full_branch_names;

    std::vector<CompiledEvent> events;
    // Maps each unique EventId to the first CompiledEvent with that ID, matching std::find_if.
    std::vector<std::size_t> first_event_for_id;
    // blocked_by_completed[v] contains every event u such that reaches(chronology, u, v).
    std::vector<Bitset> blocked_by_completed;

    bool has_unverified = false;
    bool has_partial = false;

    PreparedModel()
    {
        // Reserve index 0 for kAbsentValue.
        value_json.emplace_back(nullptr);
        undecided_value_id = intern_value(Json("undecided"));
    }

    ValueId intern_value(const Json& val)
    {
        const auto dumped = json_access::dump(val);
        const auto [it, inserted] =
            value_by_dump.try_emplace(dumped, static_cast<ValueId>(value_json.size()));
        if (inserted)
            value_json.push_back(val);
        return it->second;
    }

    std::uint32_t intern_slot(const Json& predicate)
    {
        const auto key = slot(predicate);
        const auto [it, inserted] =
            slot_index.try_emplace(key, static_cast<std::uint32_t>(slot_keys.size()));
        if (inserted) {
            slot_keys.push_back(key);
            initial_values.push_back(kAbsentValue);
            initial_outcomes.push_back(false);
        }
        return it->second;
    }
};

PreparedModel prepare_model(const Catalog& catalog, const std::vector<const Record*>& event_records,
                            const Graph& chronology)
{
    PreparedModel model;
    const auto& domains = state_domains();

    auto add_baseline = [&](Json p, const Json& dom) {
        const auto s = model.intern_slot(p);
        model.initial_values[s] = model.intern_value(p["value"]);
        if (p["kind"] == "outcome")
            model.initial_outcomes[s] = true;
        for (const auto& value : dom.array_range()) {
            p["value"] = value;
            const auto vid = model.intern_value(value);
            model.domain.push_back({p, s, vid});
        }
    };

    std::vector<const Record*> facts;
    for (const auto& r : catalog.records)
        if (r.metadata["type"] == "fact")
            facts.push_back(&r);

    for (const auto& r : catalog.records) {
        const auto& m = r.metadata;
        const auto& id = m["id"];
        const auto& type = m["type"].as<std::string>();
        if (type == "fact")
            add_baseline(Json::object({{"kind", "truth"}, {"fact", id}, {"value", m["initial"]}}),
                         Json::array({true, false}));
        else if (type == "relationship")
            add_baseline(
                Json::object(
                    {{"kind", "relationship"}, {"relationship", id}, {"value", m["initial"]}}),
                domains["relationship"]);
        else if (type == "revelation")
            add_baseline(Json::object({{"kind", "revealed"}, {"revelation", id}, {"value", false}}),
                         Json::array({true, false}));
        else if (type == "choice-point") {
            Json dom = Json::array({"undecided"});
            for (const auto& value : m["outcomes"].array_range())
                dom.push_back(value);
            add_baseline(
                Json::object({{"kind", "outcome"}, {"choice_point", id}, {"value", "undecided"}}),
                dom);
        } else if (type == "character") {
            std::unordered_map<std::string_view, const Json*> initial_knowledge;
            if (m.contains("initial_knowledge"))
                for (const auto& k : m["initial_knowledge"].array_range())
                    initial_knowledge[k["fact"].as_string_view()] = &k["value"];
            for (const auto* fact : facts) {
                const auto& fact_id = fact->metadata["id"];
                const auto it = initial_knowledge.find(fact_id.as<std::string>());
                const Json value = it != initial_knowledge.end() ? *it->second : Json("unknown");
                add_baseline(Json::object({{"kind", "knowledge"},
                                           {"character", id},
                                           {"fact", fact_id},
                                           {"value", value}}),
                             domains["knowledge"]);
            }
        }
    }
    model.domain_slot_count = static_cast<std::uint32_t>(model.slot_keys.size());

    // Intern event IDs and record first event record index per unique ID.
    model.events.reserve(event_records.size());
    for (std::size_t idx = 0; idx < event_records.size(); ++idx) {
        const auto* r = event_records[idx];
        const auto& id_str = r->metadata["id"].as<std::string>();
        const auto existing = model.event_ids.find(id_str);
        const auto eid = model.event_ids.intern(id_str);
        if (existing < 0)
            model.first_event_for_id.push_back(idx);
        CompiledEvent ce;
        ce.record = r;
        ce.event_id = eid;
        ce.is_partial = partial(r->metadata);
        model.has_partial = model.has_partial || ce.is_partial;
        model.events.push_back(std::move(ce));
    }

    const std::size_t num_event_ids = model.event_ids.texts.size();

    // Precompute transitive chronology reachability across all event IDs.
    std::vector<std::vector<std::uint32_t>> chron_adj(num_event_ids);
    for (std::size_t u = 0; u < num_event_ids; ++u) {
        const auto it = chronology.find(model.event_ids.texts[u]);
        if (it == chronology.end())
            continue;
        for (const auto& nxt : it->second) {
            const auto v = model.event_ids.find(nxt);
            if (v >= 0)
                chron_adj[u].push_back(static_cast<std::uint32_t>(v));
        }
    }
    model.blocked_by_completed.assign(num_event_ids, Bitset(num_event_ids));
    std::vector<std::uint32_t> stack;
    for (std::size_t start = 0; start < num_event_ids; ++start) {
        Bitset visited(num_event_ids);
        stack.clear();
        stack.push_back(static_cast<std::uint32_t>(start));
        while (!stack.empty()) {
            const auto cur = stack.back();
            stack.pop_back();
            if (visited.test(cur))
                continue;
            visited.set(cur);
            model.blocked_by_completed[cur].set(start);
            for (const auto nxt : chron_adj[cur])
                if (!visited.test(nxt))
                    stack.push_back(nxt);
        }
    }

    auto compile_predicates = [&](const Json& list) {
        std::vector<SlotValue> out;
        out.reserve(list.size());
        for (const auto& p : list.array_range()) {
            const auto sid = model.intern_slot(p);
            const auto vid = model.intern_value(p["value"]);
            const bool is_outcome = p["kind"] == "outcome";
            out.push_back({sid, vid, is_outcome});
        }
        return out;
    };

    for (auto& ce : model.events) {
        const auto& e = ce.record->metadata;
        const auto& id_str = model.event_ids.texts[ce.event_id];
        for (const auto& earlier : e["after"].array_range()) {
            const auto u = model.event_ids.find(earlier.as<std::string>());
            if (u >= 0 &&
                model.blocked_by_completed[ce.event_id].test(static_cast<std::size_t>(u))) {
                ce.in_chronology_cycle = true;
                break;
            }
        }
        const auto& routes = e["prerequisites"]["any_of"];
        ce.prerequisites.reserve(routes.size());
        for (const auto& route : routes.array_range()) {
            CompiledRoute cr;
            cr.unverified = route.contains("unverified");
            model.has_unverified = model.has_unverified || cr.unverified;
            cr.req_completed = Bitset(num_event_ids);
            cr.forbid_completed = Bitset(num_event_ids);
            for (const auto& req : route["completed"].array_range()) {
                const auto eid = model.event_ids.find(req.as<std::string>());
                if (eid < 0)
                    cr.impossible = true;
                else
                    cr.req_completed.set(static_cast<std::size_t>(eid));
            }
            for (const auto& forbid : route["not_completed"].array_range()) {
                const auto eid = model.event_ids.find(forbid.as<std::string>());
                if (eid >= 0)
                    cr.forbid_completed.set(static_cast<std::size_t>(eid));
            }
            if (route.contains("conditions"))
                cr.conditions = compile_predicates(route["conditions"]);
            ce.prerequisites.push_back(std::move(cr));
        }

        const auto& steps = e["steps"];
        ce.steps.reserve(steps.size());
        for (const auto& s : steps.array_range()) {
            CompiledStep cs;
            const auto& step_id = s["id"].as<std::string>();
            cs.step_name = model.step_names.intern(step_id);
            const auto& branches = s["branches"];
            cs.branches.reserve(branches.size());
            for (const auto& b : branches.array_range()) {
                CompiledBranch cb;
                const auto& branch_id = b["id"].as<std::string>();
                cb.branch_name = model.branch_names.intern(branch_id);
                cb.full_branch_id =
                    model.full_branch_names.intern(id_str + "#" + step_id + "/" + branch_id);
                cb.unverified = b.contains("unverified");
                model.has_unverified = model.has_unverified || cb.unverified;
                cb.conditions = compile_predicates(b["conditions"]);
                cb.effects = compile_predicates(b["effects"]);
                cs.branches.push_back(std::move(cb));
            }
            ce.steps.push_back(std::move(cs));
        }
    }

    return model;
}

enum class At : std::uint8_t {
    None = 0,
    Entry = 1,
    Exit = 2,
    Step = 3
};

struct CompactNode {
    Bitset completed_mask;
    std::vector<std::uint32_t> completed_order;
    std::vector<ValueId> values;
    Bitset unknown_mask;
    std::int32_t active = -1;
    std::size_t step = 0;
    std::vector<std::uint32_t> branches;
};

struct NodeKey {
    Bitset completed_mask;
    std::vector<ValueId> values;
    Bitset unknown_mask;
    std::int32_t active = -1;
    std::size_t step = 0;
    std::vector<std::uint32_t> sorted_branches;

    bool operator==(const NodeKey& other) const noexcept
    {
        return active == other.active && step == other.step &&
               completed_mask == other.completed_mask && unknown_mask == other.unknown_mask &&
               values == other.values && sorted_branches == other.sorted_branches;
    }
};

struct NodeKeyHash {
    std::size_t operator()(const NodeKey& k) const noexcept
    {
        std::size_t h = hash_combine(0, static_cast<std::uint64_t>(k.active));
        h = hash_combine(h, static_cast<std::uint64_t>(k.step));
        const auto* cm = k.completed_mask.data();
        for (std::uint32_t i = 0; i < k.completed_mask.words; ++i)
            h = hash_combine(h, cm[i]);
        const auto* um = k.unknown_mask.data();
        for (std::uint32_t i = 0; i < k.unknown_mask.words; ++i)
            h = hash_combine(h, um[i]);
        for (ValueId v : k.values)
            h = hash_combine(h, v);
        for (std::uint32_t b : k.sorted_branches)
            h = hash_combine(h, b);
        return h;
    }
};

struct StepKey {
    std::uint32_t event_id = 0;
    std::uint32_t step_name = 0;
    bool operator==(const StepKey& other) const noexcept = default;
};

struct StepKeyHash {
    std::size_t operator()(const StepKey& k) const noexcept
    {
        return hash_combine(static_cast<std::size_t>(k.event_id), k.step_name);
    }
};

struct StepBranchKey {
    std::uint32_t event_id = 0;
    std::uint32_t step_name = 0;
    std::uint32_t branch_name = 0;
    bool operator==(const StepBranchKey& other) const noexcept = default;
};

struct StepBranchKeyHash {
    std::size_t operator()(const StepBranchKey& k) const noexcept
    {
        return hash_combine(hash_combine(static_cast<std::size_t>(k.event_id), k.step_name),
                            k.branch_name);
    }
};

struct Observation {
    std::uint32_t node_idx = 0;
    std::size_t prerequisite = 0;
    std::vector<std::uint32_t> completed_order;
    std::vector<std::uint32_t> branches;
};

struct Search {
    std::vector<CompactNode> nodes;
    std::vector<std::uint32_t> histories;
    std::vector<Observation> observations;
    std::vector<std::vector<std::uint32_t>> entry_obs;
    std::vector<std::vector<std::uint32_t>> exit_obs;
    std::vector<bool> can_finish_event;
    std::unordered_map<StepKey, std::vector<std::uint32_t>, StepKeyHash> step_obs;
    std::unordered_map<StepBranchKey, std::vector<std::uint32_t>, StepBranchKeyHash>
        step_branch_obs;
    bool truncated = false;
};

bool constrain(CompactNode& node, const std::vector<SlotValue>& conditions)
{
    for (const auto& c : conditions) {
        if (node.unknown_mask.test(c.slot_id)) {
            node.unknown_mask.clear(c.slot_id);
            node.values[c.slot_id] = c.value_id;
        } else if (node.values[c.slot_id] != c.value_id) {
            return false;
        }
    }
    return true;
}

Search explore(const PreparedModel& model, bool allow_unknown, bool allow_incomplete,
               bool preserve_branches, bool capture_witness, bool record_observations)
{
    constexpr std::size_t limit = 4096;
    const std::size_t num_event_ids = model.event_ids.texts.size();
    const std::size_t num_slots = model.slot_keys.size();
    const bool keep_path_vectors = capture_witness || preserve_branches;

    Search result;
    result.nodes.reserve(256);
    if (record_observations) {
        result.entry_obs.resize(num_event_ids);
        result.exit_obs.resize(num_event_ids);
        result.can_finish_event.resize(limit);
    }

    CompactNode root;
    root.completed_mask = Bitset(num_event_ids);
    root.values = model.initial_values;
    root.unknown_mask = Bitset(num_slots);
    result.nodes.push_back(std::move(root));

    auto make_key = [preserve_branches](const CompactNode& n) {
        NodeKey k;
        k.completed_mask = n.completed_mask;
        k.values = n.values;
        k.unknown_mask = n.unknown_mask;
        k.active = n.active;
        k.step = n.step;
        if (preserve_branches) {
            k.sorted_branches = n.branches;
            std::sort(k.sorted_branches.begin(), k.sorted_branches.end());
        }
        return k;
    };

    std::unordered_map<NodeKey, std::uint32_t, NodeKeyHash> seen;
    seen.reserve(512);
    seen.emplace(make_key(result.nodes.front()), 0);

    std::vector<std::pair<std::uint32_t, std::uint32_t>> event_continuations;
    std::uint32_t current = 0;
    auto enqueue = [&](CompactNode node, std::uint32_t event_id, At at, std::uint32_t step_name = 0,
                       std::uint32_t branch_name = 0, std::size_t prerequisite = 0) {
        auto identity = make_key(node);
        const auto it = seen.find(identity);
        std::uint32_t node_idx = 0;
        if (it == seen.end()) {
            if (result.nodes.size() >= limit) {
                result.truncated = true;
                return;
            }
            node_idx = static_cast<std::uint32_t>(result.nodes.size());
            seen.emplace(std::move(identity), node_idx);
            if (record_observations && at != At::None && capture_witness)
                result.nodes.push_back(node);
            else
                result.nodes.push_back(std::move(node));
        } else {
            node_idx = it->second;
        }
        if (record_observations && result.nodes[current].active >= 0) {
            if (at == At::Exit)
                result.can_finish_event[current] = true;
            else
                event_continuations.emplace_back(current, node_idx);
        }
        if (record_observations && at != At::None) {
            Observation obs;
            obs.node_idx = node_idx;
            obs.prerequisite = prerequisite;
            if (capture_witness) {
                obs.completed_order = std::move(node.completed_order);
                obs.branches = std::move(node.branches);
            }
            const auto obs_idx = static_cast<std::uint32_t>(result.observations.size());
            result.observations.push_back(std::move(obs));
            if (at == At::Entry) {
                result.entry_obs[event_id].push_back(obs_idx);
            } else if (at == At::Exit) {
                result.exit_obs[event_id].push_back(obs_idx);
            } else if (at == At::Step) {
                result.step_obs[{event_id, step_name}].push_back(obs_idx);
                result.step_branch_obs[{event_id, step_name, branch_name}].push_back(obs_idx);
            }
        }
    };

    auto defer = [&](CompactNode& node) {
        const Bitset previous = node.unknown_mask;
        node.unknown_mask.clear_all();
        for (std::size_t s = 0; s < num_slots; ++s) {
            const ValueId v = node.values[s];
            if (v == kAbsentValue)
                continue;
            if (!model.initial_outcomes[s] || previous.test(s) || v == model.undecided_value_id)
                node.unknown_mask.set(s);
        }
    };

    for (std::size_t cursor = 0; cursor < result.nodes.size(); ++cursor) {
        // Enqueue may reallocate result.nodes; this copy is the current transition source.
        current = static_cast<std::uint32_t>(cursor);
        const CompactNode n = result.nodes[cursor];
        if (n.active < 0) {
            result.histories.push_back(static_cast<std::uint32_t>(cursor));
            for (const auto& ev : model.events) {
                if (ev.in_chronology_cycle ||
                    n.completed_mask.intersects(model.blocked_by_completed[ev.event_id]))
                    continue;
                if (allow_incomplete && ev.is_partial && ev.prerequisites.empty()) {
                    CompactNode next = n;
                    next.active = static_cast<std::int32_t>(ev.event_id);
                    next.step = 0;
                    enqueue(std::move(next), ev.event_id, At::Entry);
                    continue;
                }
                for (std::size_t route_idx = 0; route_idx < ev.prerequisites.size(); ++route_idx) {
                    const auto& route = ev.prerequisites[route_idx];
                    if (route.impossible || (!allow_unknown && route.unverified) ||
                        !n.completed_mask.contains_all(route.req_completed) ||
                        n.completed_mask.intersects(route.forbid_completed))
                        continue;
                    CompactNode next = n;
                    if (!constrain(next, route.conditions))
                        continue;
                    next.active = static_cast<std::int32_t>(ev.event_id);
                    next.step = 0;
                    enqueue(std::move(next), ev.event_id, At::Entry, 0, 0, route_idx);
                }
            }
            continue;
        }

        const auto active_id = static_cast<std::uint32_t>(n.active);
        const auto& ev = model.events[model.first_event_for_id[active_id]];
        if (n.step >= ev.steps.size()) {
            CompactNode next = n;
            if (allow_incomplete && ev.is_partial)
                defer(next);
            next.active = -1;
            next.step = 0;
            next.completed_mask.set(active_id);
            if (keep_path_vectors)
                next.completed_order.push_back(active_id);
            enqueue(std::move(next), active_id, At::Exit);
            continue;
        }

        const auto& step = ev.steps[n.step];
        if (allow_incomplete && ev.is_partial && step.branches.empty()) {
            CompactNode next = n;
            defer(next);
            ++next.step;
            enqueue(std::move(next), active_id, At::None);
            continue;
        }

        for (const auto& branch : step.branches) {
            if (!allow_unknown && branch.unverified)
                continue;
            CompactNode next = n;
            if (!constrain(next, branch.conditions))
                continue;
            bool conflict = false;
            for (const auto& eff : branch.effects) {
                if (eff.is_outcome_pred && !next.unknown_mask.test(eff.slot_id) &&
                    next.values[eff.slot_id] != model.undecided_value_id &&
                    next.values[eff.slot_id] != eff.value_id) {
                    conflict = true;
                    break;
                }
            }
            if (conflict)
                continue;
            for (const auto& eff : branch.effects) {
                next.values[eff.slot_id] = eff.value_id;
                next.unknown_mask.clear(eff.slot_id);
            }
            ++next.step;
            if (keep_path_vectors)
                next.branches.push_back(branch.full_branch_id);
            enqueue(std::move(next), active_id, At::Step, step.step_name, branch.branch_name);
        }
    }
    // Within an Event every transition advances one step. BFS visits these
    // sources in step order even when equivalent histories merge, so a reverse
    // pass distinguishes successful entry alternatives from dead ends.
    for (auto it = event_continuations.rbegin(); it != event_continuations.rend(); ++it)
        if (result.can_finish_event[it->second])
            result.can_finish_event[it->first] = true;
    return result;
}

// The outline combines optional chronology edges with disjunctive enabling
// prerequisites. A least finite solution avoids inventing positions in cycles.
std::vector<std::size_t> chronology_layers(const PreparedModel& model, const Search& definite,
                                           const Search& possible, const Search& optimistic,
                                           bool invalid)
{
    constexpr auto unplaced = kUnplacedChronology;
    const auto count = model.event_ids.texts.size();
    std::vector<std::size_t> layers(count, unplaced);
    if (invalid)
        return layers;

    // For state-free alternatives, only declared completions contribute to
    // depth. State-dependent alternatives inherit prior layers from complete
    // explorer witnesses, not the arbitrary order of the first observed path.
    const Bitset no_requirements(count);
    struct Alternative {
        std::uint32_t event;
        std::size_t remaining;
    };
    std::vector<Alternative> alternatives;
    std::vector<std::vector<std::size_t>> dependents(count);
    std::set<std::pair<std::size_t, std::uint32_t>> ready;

    for (const auto& ev : model.events) {
        if (ev.in_chronology_cycle)
            continue;
        std::vector<std::uint32_t> after;
        for (const auto& predecessor : ev.record->metadata["after"].array_range()) {
            const auto id = model.event_ids.find(predecessor.as<std::string>());
            if (id >= 0)
                after.push_back(static_cast<std::uint32_t>(id));
        }
        if (after.size() != ev.record->metadata["after"].size())
            continue;
        const bool state_in_steps =
            std::any_of(ev.steps.begin(), ev.steps.end(), [](const CompiledStep& step) {
                return std::any_of(step.branches.begin(), step.branches.end(),
                                   [](const CompiledBranch& b) { return !b.conditions.empty(); });
            });
        std::set<const Bitset*> unique;
        const auto add_alternative = [&](const Bitset& requirements) {
            if (!unique.insert(&requirements).second)
                return;

            // Each alternative is a conjunction of its required completions
            // and all declared (possibly optional) after edges.
            const auto index = alternatives.size();
            std::size_t remaining = 0;
            const auto dependency = [&](std::size_t id) {
                dependents[id].push_back(index);
                ++remaining;
            };
            requirements.for_each_set(dependency);
            for (const auto id : after)
                if (!requirements.test(id))
                    dependency(id);
            alternatives.push_back({ev.event_id, remaining});
            if (remaining == 0)
                ready.emplace(0, ev.event_id);
        };

        const std::array searches{&definite, &possible, &optimistic};
        for (std::size_t i = 0; i < searches.size(); ++i) {
            const auto* search = searches[i];
            if (std::find(searches.begin(), searches.begin() + i, search) != searches.begin() + i)
                continue;
            for (const auto obs_idx : search->entry_obs[ev.event_id]) {
                const auto& obs = search->observations[obs_idx];
                if (!search->can_finish_event[obs.node_idx])
                    continue;
                const auto* route =
                    ev.prerequisites.empty() ? nullptr : &ev.prerequisites[obs.prerequisite];
                if (state_in_steps || (route && !route->conditions.empty()))
                    add_alternative(search->nodes[obs.node_idx].completed_mask);
                else
                    add_alternative(route ? route->req_completed : no_requirements);
            }
        }

        // A bounded search is not an impossibility proof. Preserve declared
        // state-free outline edges even where their witness was not enumerated.
        if (!state_in_steps && (definite.truncated || possible.truncated || optimistic.truncated)) {
            if (ev.is_partial && ev.prerequisites.empty())
                add_alternative(no_requirements);
            for (const auto& route : ev.prerequisites)
                if (!route.impossible && route.conditions.empty() &&
                    !route.req_completed.intersects(route.forbid_completed) &&
                    !route.req_completed.intersects(model.blocked_by_completed[ev.event_id]))
                    add_alternative(route.req_completed);
        }
    }

    // Process layers in ascending order. The last predecessor to resolve a
    // conjunction fixes its maximum depth; the first ready alternative for
    // an Event fixes the minimum across alternatives. Cycles stay unplaced.
    while (!ready.empty()) {
        const auto [layer, id] = *ready.begin();
        ready.erase(ready.begin());
        if (layers[id] != unplaced)
            continue;
        layers[id] = layer;
        for (const auto index : dependents[id]) {
            auto& alternative = alternatives[index];
            if (--alternative.remaining == 0 && layers[alternative.event] == unplaced)
                ready.emplace(layer + 1, alternative.event);
        }
    }
    return layers;
}

const CompactNode* witness(const Search& search, const PreparedModel& model, const Json& ids)
{
    Bitset required(model.event_ids.texts.size());
    for (const auto& id : ids.array_range()) {
        const auto eid = model.event_ids.find(id.as<std::string>());
        if (eid < 0)
            return nullptr;
        required.set(static_cast<std::size_t>(eid));
    }
    for (const auto node_idx : search.histories) {
        const auto& n = search.nodes[node_idx];
        if (n.completed_mask.contains_all(required))
            return &n;
    }
    return nullptr;
}

struct ObservedSlotValues {
    std::uint32_t count = 0;
    std::array<ValueId, 4> small{};
    std::vector<ValueId> extra;

    void reset()
    {
        count = 0;
        extra.clear();
    }

    void insert(ValueId v)
    {
        const std::uint32_t n = count < 4 ? count : 4;
        for (std::uint32_t i = 0; i < n; ++i)
            if (small[i] == v)
                return;
        if (count < 4) {
            small[count++] = v;
            return;
        }
        for (ValueId e : extra)
            if (e == v)
                return;
        extra.push_back(v);
        ++count;
    }

    bool has_match(ValueId v) const noexcept
    {
        const std::uint32_t n = count < 4 ? count : 4;
        for (std::uint32_t i = 0; i < n; ++i)
            if (small[i] == v)
                return true;
        for (ValueId e : extra)
            if (e == v)
                return true;
        return false;
    }

    bool has_mismatch(ValueId v) const noexcept
    {
        if (count == 0)
            return false;
        return count > 1 || small[0] != v;
    }
};

const std::vector<std::uint32_t>&
matching_observations(const Search& search, const PreparedModel& model, const Json& metadata)
{
    static const std::vector<std::uint32_t> none;
    const auto eid = model.event_ids.find(metadata["event"].as<std::string>());
    if (eid < 0)
        return none;
    const auto& at = metadata["at"].as<std::string>();
    if (at == "entry" || at == "exit") {
        // Non-step observations always have an empty branch string.
        if (metadata.contains("branch") && !metadata["branch"].as<std::string>().empty())
            return none;
        return at == "entry" ? search.entry_obs[static_cast<std::size_t>(eid)]
                             : search.exit_obs[static_cast<std::size_t>(eid)];
    }
    if (at == "step") {
        const auto step_str = json_access::value_or(metadata, "step", std::string(""));
        const auto sid = model.step_names.find(step_str);
        if (sid < 0)
            return none;
        if (metadata.contains("branch")) {
            const auto bid = model.branch_names.find(metadata["branch"].as<std::string>());
            if (bid < 0)
                return none;
            const auto it = search.step_branch_obs.find({static_cast<std::uint32_t>(eid),
                                                         static_cast<std::uint32_t>(sid),
                                                         static_cast<std::uint32_t>(bid)});
            return it == search.step_branch_obs.end() ? none : it->second;
        }
        const auto it = search.step_obs.find(
            {static_cast<std::uint32_t>(eid), static_cast<std::uint32_t>(sid)});
        return it == search.step_obs.end() ? none : it->second;
    }
    return none;
}

Json to_id_array(const std::vector<std::uint32_t>& ids, const StringInterner& interner)
{
    Json out = Json::array();
    for (const auto id : ids)
        out.push_back(interner.texts[id]);
    return out;
}
} // namespace

Json trace_story_routes(const Catalog& catalog)
{
    std::vector<const Record*> events;
    std::vector<const Record*> milestones;
    Graph chronology;
    for (const auto& record : catalog.records)
        if (record.metadata["type"] == "event") {
            events.push_back(&record);
            chronology[record.metadata["id"].as<std::string>()] =
                record.metadata["after"].as<std::vector<std::string>>();
        } else if (record.metadata["type"] == "milestone" &&
                   record.metadata["status"] != "superseded") {
            milestones.push_back(&record);
        }

    const auto model = prepare_model(catalog, events, chronology);
    const std::size_t num_event_ids = model.event_ids.texts.size();

    struct MilestoneAlts {
        std::vector<Bitset> alternatives;
    };
    std::vector<MilestoneAlts> compiled_milestones;
    compiled_milestones.reserve(milestones.size());
    for (const auto* record : milestones) {
        MilestoneAlts ma;
        for (const auto& alt : record->metadata["fulfillment"]["any_of"].array_range()) {
            Bitset mask(num_event_ids);
            bool valid = true;
            for (const auto& id : alt.array_range()) {
                const auto eid = model.event_ids.find(id.as<std::string>());
                if (eid < 0) {
                    valid = false;
                    break;
                }
                mask.set(static_cast<std::size_t>(eid));
            }
            if (valid)
                ma.alternatives.push_back(std::move(mask));
        }
        compiled_milestones.push_back(std::move(ma));
    }

    // Trace only declared/known paths; prose-dependent and partial paths are
    // reported as unknown by the existing broader coverage analysis.
    const auto search = explore(model, false, false, true, false, false);

    // Emit state slots in lexicographical slot-key order, matching std::map<std::string, Json>.
    std::vector<std::uint32_t> sorted_slots(model.slot_keys.size());
    for (std::size_t i = 0; i < sorted_slots.size(); ++i)
        sorted_slots[i] = static_cast<std::uint32_t>(i);
    std::sort(sorted_slots.begin(), sorted_slots.end(), [&](std::uint32_t a, std::uint32_t b) {
        return model.slot_keys[a] < model.slot_keys[b];
    });
    std::vector<Json> slot_predicates(model.slot_keys.size());
    for (const auto s : sorted_slots)
        slot_predicates[s] = json_access::parse_ordered(model.slot_keys[s]).value();

    Json paths = Json::array();
    std::unordered_map<NodeKey, bool, NodeKeyHash> seen_routes;
    seen_routes.reserve(search.histories.size());
    constexpr std::size_t output_limit = 128;
    bool output_truncated = false;
    for (const auto node_idx : search.histories) {
        const auto& history = search.nodes[node_idx];
        if (compiled_milestones.empty() ||
            !std::all_of(compiled_milestones.begin(), compiled_milestones.end(),
                         [&](const MilestoneAlts& ma) {
                             return std::any_of(ma.alternatives.begin(), ma.alternatives.end(),
                                                [&](const Bitset& mask) {
                                                    return history.completed_mask.contains_all(
                                                        mask);
                                                });
                         }))
            continue;

        NodeKey route_key;
        route_key.completed_mask = history.completed_mask;
        route_key.values = history.values;
        route_key.sorted_branches = history.branches;
        std::sort(route_key.sorted_branches.begin(), route_key.sorted_branches.end());
        if (!seen_routes.emplace(std::move(route_key), true).second)
            continue;
        if (paths.size() == output_limit) {
            output_truncated = true;
            break;
        }

        std::vector<std::string> completed;
        completed.reserve(history.completed_order.size());
        for (const auto eid : history.completed_order)
            completed.push_back(model.event_ids.texts[eid]);

        std::vector<std::string> branches;
        branches.reserve(history.branches.size());
        for (const auto bid : history.branches)
            branches.push_back(model.full_branch_names.texts[bid]);

        Json state = Json::array();
        for (const auto s : sorted_slots)
            if (history.values[s] != kAbsentValue)
                state.push_back(Json::object({{"predicate", slot_predicates[s]},
                                              {"value", model.value_json[history.values[s]]}}));
        paths.push_back(
            Json::object({{"events", completed}, {"branches", branches}, {"state", state}}));
    }
    return Json::object({{"histories", paths},
                         {"truncated", search.truncated || output_truncated},
                         {"stateLimit", 4096},
                         {"outputLimit", output_limit}});
}

Json analyze(Catalog& catalog, bool include_narrative_state)
{
    validate_state(catalog);
    const bool invalid = !catalog.diagnostics.empty();
    std::vector<const Record*> events;
    Graph chronology, required;
    std::unordered_map<std::string_view, const Record*> by_id;
    std::unordered_map<std::string_view, std::size_t> event_id_counts;
    by_id.reserve(catalog.records.size());
    for (const auto& r : catalog.records) {
        const auto& e = r.metadata;
        const auto id_str = e["id"].as<std::string>();
        by_id.try_emplace(e["id"].as_string_view(), &r);
        if (e["type"] != "event")
            continue;
        events.push_back(&r);
        ++event_id_counts[e["id"].as_string_view()];
        chronology[id_str] = e["after"].as<std::vector<std::string>>();
        const auto& routes = e["prerequisites"]["any_of"];
        if (!routes.empty())
            for (const auto& predecessor : routes[0]["completed"].array_range())
                if (std::all_of(routes.array_range().begin(), routes.array_range().end(),
                                [&](const Json& route) {
                                    return contains(route["completed"], predecessor);
                                }))
                    required[id_str].push_back(predecessor.as<std::string>());
    }
    for (const auto* r : events) {
        const auto id = r->metadata["id"].as<std::string>();
        for (const auto& [graph, field, code] :
             {std::tuple{&chronology, "after", "chronology-cycle"},
              std::tuple{&required, "prerequisites", "required-predecessor-cycle"}})
            for (const auto& predecessor : (*graph)[id])
                if (reaches(*graph, predecessor, id))
                    catalog.report(*r, code,
                                   id + " and " + predecessor +
                                       " form a cycle; revise the cyclic edge.",
                                   "/" + std::string(field));
    }

    const auto model = prepare_model(catalog, events, chronology);
    const auto definite = explore(model, false, false, false, true, true);
    std::optional<Search> possible_storage;
    if (model.has_unverified)
        possible_storage = explore(model, true, false, false, false, true);
    const Search& possible = possible_storage ? *possible_storage : definite;
    std::optional<Search> optimistic_storage;
    if (model.has_partial)
        optimistic_storage = explore(model, true, true, false, false, true);
    const Search& optimistic = optimistic_storage ? *optimistic_storage : possible;
    const bool truncated = definite.truncated || possible.truncated || optimistic.truncated;
    const auto layers =
        chronology_layers(model, definite, possible, optimistic, !catalog.diagnostics.empty());

    auto find_record = [&](const Json& id_json) -> const Record* {
        if (!id_json.is_string())
            return nullptr;
        const auto it = by_id.find(id_json.as_string_view());
        return it == by_id.end() ? nullptr : it->second;
    };

    auto finding_from_vectors = [&](std::string status,
                                    const std::vector<std::uint32_t>* completed_order,
                                    const std::vector<std::uint32_t>* branch_order) {
        Json value = Json::object(
            {{"status", status},
             {"action", status == "reachable" ? "Review this structural witness against prose "
                                                "intent; engine behavior is not proven."
                        : status == "impossible"
                            ? "Revise contradictory prerequisites, chronology or effects; no "
                              "declared history can fulfill this requirement."
                        : status == "incomplete"
                            ? "Complete the partial Event dependencies before claiming coverage."
                            : "Repair invalid input, resolve unverified conditions, or reduce the "
                              "cluster below the 4096-state budget."}});
        if (completed_order && !invalid) {
            value["witness"] = to_id_array(*completed_order, model.event_ids);
            value["branches"] = to_id_array(*branch_order, model.full_branch_names);
        }
        return value;
    };
    auto finding = [&](std::string status, const CompactNode* proof = nullptr) {
        return finding_from_vectors(std::move(status), proof ? &proof->completed_order : nullptr,
                                    proof ? &proof->branches : nullptr);
    };
    auto finding_obs = [&](std::string status, const Observation* proof) {
        return finding_from_vectors(std::move(status), proof ? &proof->completed_order : nullptr,
                                    proof ? &proof->branches : nullptr);
    };

    auto assess = [&](const Json& ids) {
        if (invalid)
            return finding("unverified");
        if (const auto* proof = witness(definite, model, ids)) {
            const bool pending = std::any_of(ids.array_range().begin(), ids.array_range().end(),
                                             [&](const Json& id) {
                                                 const auto* r = find_record(id);
                                                 return r && partial(r->metadata);
                                             });
            return finding(pending ? "incomplete" : "reachable", proof);
        }
        if (&possible != &definite && witness(possible, model, ids))
            return finding("unverified");
        if (&optimistic != &possible && witness(optimistic, model, ids))
            return finding("incomplete");
        return finding(truncated ? "unverified" : "impossible");
    };

    Json result =
        Json::object({{"level", "event-progression"},
                      {"eventProgress", empty},
                      {"milestoneRoutes", empty},
                      {"branchProgress", empty},
                      {"puzzleSolutions", empty},
                      {"narrativeState", empty},
                      {"unverifiedBranches", empty},
                      {"search", Json::object({{"limit", 4096}, {"truncated", truncated}})},
                      {"unverified", Json::array({"prose-only-conditions", "narrative-quality",
                                                  "story-completeness", "engine-behavior"})}});

    auto publish = [&](const Record& r, const std::string& pointer, Json value,
                       const std::string& code) {
        if (value["status"] == "impossible")
            catalog.report(r, code,
                           r.metadata["id"].as<std::string>() + ": " +
                               value["action"].as<std::string>(),
                           pointer);
        return catalog.located(r, pointer, std::move(value));
    };

    auto first_branch_obs = [&](const Search& search,
                                const StepBranchKey& key) -> const Observation* {
        const auto it = search.step_branch_obs.find(key);
        if (it == search.step_branch_obs.end() || it->second.empty())
            return nullptr;
        return &search.observations[it->second.front()];
    };

    for (std::size_t ev_idx = 0; ev_idx < events.size(); ++ev_idx) {
        const auto* r = events[ev_idx];
        const auto& ce = model.events[ev_idx];
        const auto& e = r->metadata;
        auto event = assess(Json::array({e["id"]}));
        event["id"] = e["id"];
        event["chronologyLayer"] = chronology_json(layers[ce.event_id]);
        result["eventProgress"].push_back(
            publish(*r, "/prerequisites", event, "impossible-prerequisite"));
        auto unknown = [&](const Json& branch, const std::string& path) {
            if (branch.contains("unverified"))
                result["unverifiedBranches"].push_back(catalog.located(
                    *r, path + "/unverified",
                    Json::object({{"id", e["id"]},
                                  {"condition", branch["unverified"]},
                                  {"action", "Model this condition or obtain narrative review; "
                                             "this branch is not proven."}})));
        };
        for (std::size_t i = 0; i < e["prerequisites"]["any_of"].size(); ++i)
            unknown(e["prerequisites"]["any_of"][i], "/prerequisites/any_of/" + std::to_string(i));
        for (std::size_t i = 0; i < e["steps"].size(); ++i) {
            const auto& s = e["steps"][i];
            const auto& cs = ce.steps[i];
            for (std::size_t j = 0; j < s["branches"].size(); ++j) {
                const auto& b = s["branches"][j];
                const auto& cb = cs.branches[j];
                const auto path = "/steps/" + std::to_string(i) + "/branches/" + std::to_string(j);
                unknown(b, path);
                const StepBranchKey key{ce.event_id, cs.step_name, cb.branch_name};
                const auto* proof = first_branch_obs(definite, key);
                const auto status =
                    invalid ? "unverified"
                    : proof ? ce.is_partial ? "incomplete" : "reachable"
                    : (&possible != &definite && first_branch_obs(possible, key))     ? "unverified"
                    : (&optimistic != &possible && first_branch_obs(optimistic, key)) ? "incomplete"
                    : truncated                                                       ? "unverified"
                                : "impossible";
                auto branch = finding_obs(status, proof);
                branch["event"] = e["id"];
                branch["step"] = s["id"];
                branch["branch"] = b["id"];
                result["branchProgress"].push_back(publish(*r, path, branch, "impossible-branch"));
            }
        }
    }

    // Reusable buffers for narrative-position value aggregation.
    std::vector<ObservedSlotValues> def_agg(model.domain_slot_count);
    std::vector<ObservedSlotValues> pos_agg(model.domain_slot_count);
    std::vector<std::uint32_t> def_seen_node(definite.nodes.size(), 0);
    std::vector<std::uint32_t> pos_seen_node(possible.nodes.size(), 0);
    std::uint32_t agg_generation = 0;

    auto aggregate_values = [&](const Search& search, const std::vector<std::uint32_t>& obs_list,
                                std::vector<ObservedSlotValues>& agg,
                                std::vector<std::uint32_t>& seen_node, std::uint32_t gen) {
        for (auto& slot_vals : agg)
            slot_vals.reset();
        for (const auto obs_idx : obs_list) {
            const auto node_idx = search.observations[obs_idx].node_idx;
            if (seen_node[node_idx] == gen)
                continue;
            seen_node[node_idx] = gen;
            const auto& values = search.nodes[node_idx].values;
            for (std::uint32_t s = 0; s < model.domain_slot_count; ++s)
                agg[s].insert(values[s]);
        }
    };

    for (const auto& r : catalog.records) {
        const auto& m = r.metadata;
        const auto& type = m["type"].as<std::string>();
        if (type == "milestone") {
            Json routes = empty;
            bool resolved = true;
            for (std::size_t i = 0; i < m["fulfillment"]["any_of"].size(); ++i) {
                const auto& ids = m["fulfillment"]["any_of"][i];
                for (const auto& id : ids.array_range()) {
                    const auto it = event_id_counts.find(id.as<std::string>());
                    resolved = resolved && it != event_id_counts.end() && it->second == 1;
                }
                auto route = assess(ids);
                route["alternative"] = i;
                routes.push_back(publish(r, "/fulfillment/any_of/" + std::to_string(i), route,
                                         "impossible-fulfillment"));
            }
            result["milestoneRoutes"].push_back(Json::object({{"id", m["id"]},
                                                              {"alternatives", routes.size()},
                                                              {"referencesResolved", resolved},
                                                              {"routes", routes}}));
        } else if (type == "puzzle") {
            Json solutions = empty;
            std::vector<std::pair<std::string, std::string>> sources;
            Bitset source_events_mask(model.event_ids.texts.size());
            bool pending_clues = false;
            for (const auto& clue : m["clues"].array_range()) {
                const auto* content = find_record(clue);
                if (!content || content->metadata["type"] != "authored-content")
                    continue;
                pending_clues = pending_clues ||
                                (partial(content->metadata) && content->metadata["events"].empty());
                for (const auto& event : content->metadata["events"].array_range()) {
                    const auto& event_str = event.as<std::string>();
                    sources.emplace_back(clue.as<std::string>(), event_str);
                    const auto eid = model.event_ids.find(event_str);
                    if (eid >= 0)
                        source_events_mask.set(static_cast<std::size_t>(eid));
                }
            }
            auto find_prior_obs = [&](const Search& search,
                                      std::int32_t solution_eid) -> const Observation* {
                if (solution_eid < 0)
                    return nullptr;
                for (const auto obs_idx :
                     search.entry_obs[static_cast<std::size_t>(solution_eid)]) {
                    const auto& obs = search.observations[obs_idx];
                    if (search.nodes[obs.node_idx].completed_mask.intersects(source_events_mask))
                        return &obs;
                }
                return nullptr;
            };
            for (std::size_t i = 0; i < m["solutions"].size(); ++i) {
                const auto id = m["solutions"][i].as<std::string>();
                auto solution = assess(Json::array({id}));
                solution["event"] = id;
                solution = publish(r, "/solutions/" + std::to_string(i), solution,
                                   "unobtainable-puzzle-solution");
                const auto solution_eid = model.event_ids.find(id);
                const auto* proof = find_prior_obs(definite, solution_eid);
                const bool in_solution =
                    std::any_of(sources.begin(), sources.end(),
                                [&](const auto& source) { return source.second == id; });
                const auto status =
                    invalid                                        ? "unverified"
                    : m["clues"].empty() || m["solutions"].empty() ? "incomplete"
                    : proof                                        ? "reachable"
                    : ((&possible != &definite && find_prior_obs(possible, solution_eid)) ||
                       in_solution)
                        ? "unverified"
                    : ((&optimistic != &possible && find_prior_obs(optimistic, solution_eid)) ||
                       pending_clues)
                        ? "incomplete"
                    : truncated ? "unverified"
                                : "impossible";
                auto access = finding_obs(status, proof);
                access["availableClues"] = empty;
                if (proof) {
                    const auto& completed_mask = definite.nodes[proof->node_idx].completed_mask;
                    for (const auto& [clue, event] : sources) {
                        const auto eid = model.event_ids.find(event);
                        if (eid >= 0 && completed_mask.test(static_cast<std::size_t>(eid)) &&
                            !contains(access["availableClues"], clue))
                            access["availableClues"].push_back(clue);
                    }
                }
                if (access["status"] == "impossible")
                    catalog.report(r, "unobtainable-puzzle-clue",
                                   m["id"].as<std::string>() +
                                       ": no declared clue can precede solution " + id +
                                       "; link clue content to an earlier obtainable Event.",
                                   "/clues");
                solution["clueAccess"] = access;
                solutions.push_back(solution);
            }
            result["puzzleSolutions"].push_back(
                Json::object({{"id", m["id"]}, {"solutions", solutions}}));
        } else if (type == "narrative-position" && include_narrative_state) {
            const auto& def_obs = matching_observations(definite, model, m);
            const auto& pos_obs =
                (&possible == &definite) ? def_obs : matching_observations(possible, model, m);
            const auto& opt_obs =
                (&optimistic == &possible) ? pos_obs : matching_observations(optimistic, model, m);

            const auto* target = find_record(m["event"]);
            const bool incomplete = partial(m) || (target && partial(target->metadata));
            bool incomplete_path = opt_obs.size() > pos_obs.size();
            if (!incomplete_path && (&optimistic != &possible || model.has_partial)) {
                for (const auto obs_idx : opt_obs) {
                    if (optimistic.nodes[optimistic.observations[obs_idx].node_idx]
                            .unknown_mask.any()) {
                        incomplete_path = true;
                        break;
                    }
                }
            }
            const bool known = !def_obs.empty();
            const auto status = invalid                                     ? "unverified"
                                : incomplete || (!known && incomplete_path) ? "incomplete"
                                : known                                     ? "reachable"
                                : !pos_obs.empty() || truncated             ? "unverified"
                                                                            : "impossible";
            Json state = empty;
            const bool all_unverified = invalid || incomplete || incomplete_path || !known;
            if (all_unverified) {
                for (const auto& dp : model.domain)
                    state.push_back(
                        Json::object({{"predicate", dp.predicate}, {"status", "unverified"}}));
            } else {
                ++agg_generation;
                aggregate_values(definite, def_obs, def_agg, def_seen_node, agg_generation);
                const bool need_possible = !truncated && (&possible != &definite);
                if (need_possible)
                    aggregate_values(possible, pos_obs, pos_agg, pos_seen_node, agg_generation);
                for (const auto& dp : model.domain) {
                    const auto& def_slot = def_agg[dp.slot_id];
                    const bool yes = def_slot.has_match(dp.value_id);
                    const bool no = def_slot.has_mismatch(dp.value_id);
                    const char* classification = nullptr;
                    if (yes && no) {
                        classification = "conditional";
                    } else if (truncated) {
                        classification = "unverified";
                    } else if (need_possible &&
                               (yes ? pos_agg[dp.slot_id].has_mismatch(dp.value_id)
                                    : pos_agg[dp.slot_id].has_match(dp.value_id))) {
                        classification = "unverified";
                    } else {
                        classification = yes ? "guaranteed" : "unavailable";
                    }
                    state.push_back(
                        Json::object({{"predicate", dp.predicate}, {"status", classification}}));
                }
            }
            result["narrativeState"].push_back(catalog.located(
                r, "/at", Json::object({{"id", m["id"]}, {"status", status}, {"state", state}})));
        }
    }

    if (!catalog.diagnostics.empty())
        for (auto& event : result["eventProgress"].array_range())
            event["chronologyLayer"] = nullptr;
    std::stable_sort(result["eventProgress"].array_range().begin(),
                     result["eventProgress"].array_range().end(), chronology_less);

    bool minimum = !result["milestoneRoutes"].empty();
    for (const auto& milestone : result["milestoneRoutes"].array_range())
        minimum = minimum && std::any_of(milestone["routes"].array_range().begin(),
                                         milestone["routes"].array_range().end(),
                                         [](const Json& r) { return r["status"] == "reachable"; });
    result["minimumProgress"] = minimum ? "declared-milestones-reachable" : "needs-work";
    return result;
}
} // namespace noveltea::narrative
