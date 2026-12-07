#pragma once

#include <nlohmann/json.hpp>
#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace noveltea::narrative {
using Json = nlohmann::ordered_json;
struct Location {
    int line = 2;
    int column = 1;
};
struct Record {
    std::string path;
    Json metadata;
    std::string body;
    std::string source_revision;
    std::map<std::string, Location> locations;
};
struct Catalog {
    std::vector<Record> records;
    // Rejected source records are never catalog members or graph vertices.
    // Preserve parsed metadata (or null if unreadable) for Git protection.
    std::vector<Record> rejected_records;
    Json diagnostics = Json::array();
    Json references = Json::array();
    Json located(const Record& record, const std::string& pointer,
                 Json value = Json::object()) const;
    void report(const Record& record, const std::string& code, const std::string& message,
                const std::string& pointer = "");
    const Record* find(const std::string& id) const;
};
// Private author idea storage is never part of the canonical Story catalog.
inline bool is_private_inbox_path(const std::filesystem::path& relative)
{
    const auto first = relative.begin();
    return first != relative.end() && *first == ".story-inbox";
}
inline constexpr auto kUnplacedChronology = std::numeric_limits<std::size_t>::max();
inline Json chronology_json(std::size_t position)
{
    return position == kUnplacedChronology ? Json(nullptr) : Json(position);
}
inline std::size_t chronology_layer(const Json& row)
{
    const auto layer = row.find("chronologyLayer");
    if (layer != row.end()) {
        if (const auto* value = layer->get_ptr<const Json::number_unsigned_t*>())
            return static_cast<std::size_t>(*value);
        if (const auto* value = layer->get_ptr<const Json::number_integer_t*>();
            value && *value >= 0)
            return static_cast<std::size_t>(*value);
    }
    return kUnplacedChronology;
}
inline bool chronology_less(const Json& a, const Json& b)
{
    const auto left = chronology_layer(a);
    const auto right = chronology_layer(b);
    return left != right
               ? left < right
               : a["id"].get_ref<const std::string&>() < b["id"].get_ref<const std::string&>();
}
const Json& parsed_contract();
// An in-memory source snapshot uses the exact same admission and reference parser as disk.
Catalog read_catalog(const std::filesystem::path& root,
                     const std::map<std::string, std::string>* sources = nullptr);
Json analyze(Catalog& catalog, bool include_narrative_state = true);
// Optional bounded route tracing shares the progression solver but retains
// alternative branch histories that ordinary reachability may merge.
Json trace_story_routes(const Catalog& catalog);
Json readiness_from_catalog(const Catalog& source, const std::string& stage,
                            const std::string& view, const std::vector<std::string>& milestones,
                            const Json* analyzed_coverage = nullptr);
Json inspect_git_baseline(const std::filesystem::path& root, const std::string& revision,
                          Catalog& current);
} // namespace noveltea::narrative
