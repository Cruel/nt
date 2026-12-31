#include "localization_semantics.hpp"

#include "dialogue_cue_placement.hpp"
#include "localization_operations.hpp"
#include "character_archetype_semantics.hpp"
#include "room_session.hpp"
#include "yaml_codec.hpp"
#include "yaml_text_projection.hpp"
#include "source_authority.hpp"

#include <jsoncons/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <sstream>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace noveltea::authoring {
struct NativeLocalizationRetainedState {
    std::map<std::string, std::string> observed_revisions;
    std::map<std::string, std::string> localization_overlays;
    std::map<std::string, std::string> record_overlays;
    std::map<std::string, std::pair<std::string, std::string>> source_analyses;
    std::map<std::string, std::string> record_identities;
    std::map<std::string, std::string> structured_contributions;
    std::set<std::string> physical_message_ids;
    jsoncons::ojson normalized_model;
    std::string effective_json;
};

bool rebase_localization_after_verified_room_save(
    NativeStructuredSourcesCache& cache, std::string_view record_path,
    std::string_view working_record_json,
    const std::map<std::string, std::string>& verified_revisions) noexcept
{
    try {
        const auto previous = cache.retained;
        if (!previous || previous->observed_revisions.size() != verified_revisions.size())
            return false;
        const auto path = std::string(record_path);
        if (!path.starts_with("records/rooms/") || !path.ends_with(".yaml") ||
            !previous->record_overlays.contains(path) || !verified_revisions.contains(path))
            return false;
        for (const auto& [source, revision] : previous->observed_revisions) {
            const auto current = verified_revisions.find(source);
            if (current == verified_revisions.end() ||
                (source != path && current->second != revision))
                return false;
        }
        // Save can normalize YAML presentation, but must not change the
        // semantic working Room used to validate this retained model.
        if (jsoncons::ojson::parse(previous->record_overlays.at(path)) !=
            jsoncons::ojson::parse(working_record_json))
            return false;
        auto updated = std::make_shared<NativeLocalizationRetainedState>(*previous);
        updated->observed_revisions = verified_revisions;
        cache.retained = std::move(updated);
        return true;
    } catch (...) {
        // Cache reuse is optional, including after an allocation failure.
        // Never turn an already committed Save into an error here.
        return false;
    }
}
namespace {
using Json = jsoncons::ojson;
using Clock = std::chrono::steady_clock;

std::size_t micros_since(Clock::time_point start)
{
    return static_cast<std::size_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}

// These counters are observational only. A nested localization validation
// restores its caller's profiler; source authority remains in SourceAuthority.
thread_local NativeStructuredSourcesCache* localization_work = nullptr;

struct ScopedLocalizationWork {
    NativeStructuredSourcesCache* previous;
    explicit ScopedLocalizationWork(NativeStructuredSourcesCache* current)
        : previous(std::exchange(localization_work, current))
    {
        if (current) {
            current->physical_yaml_opens = 0;
            current->physical_yaml_reads = 0;
            current->physical_yaml_parses = 0;
            current->exact_disk_hashes = 0;
            current->observed_reuses = 0;
            current->projections = 0;
            current->localization_model_passes = 0;
            current->dialogue_cue_passes = 0;
            current->incremental_message_validations = 0;
            current->incremental_model_passes = 0;
            current->incremental_fallback_reason.clear();
            current->incremental_translation_checks = 0;
            current->full_contract_validations = 0;
            current->structured_projection_micros = 0;
            current->fragment_validation_micros = 0;
            current->merged_model_micros = 0;
            current->contract_serialization_micros = 0;
            current->contract_validation_micros = 0;
            current->dependent_validation_micros = 0;
            current->cue_validation_micros = 0;
        }
    }
    ~ScopedLocalizationWork() { localization_work = previous; }
};

std::optional<std::string> read_physical_yaml(const std::filesystem::path& path)
{
    if (localization_work)
        ++localization_work->physical_yaml_opens;
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return std::nullopt;
    std::string bytes{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
    if (stream.bad())
        return std::nullopt;
    if (localization_work)
        ++localization_work->physical_yaml_reads;
    return bytes;
}

YamlSourceResult decode_physical_yaml(std::string_view bytes)
{
    if (localization_work)
        ++localization_work->physical_yaml_parses;
    return open_yaml_source(bytes);
}

std::string escape(std::string_view name)
{
    std::string result;
    for (const auto c : name) {
        if (c == '/')
            result += "~1";
        else if (c == '~')
            result += "~0";
        else
            result += c;
    }
    return result;
}

void add(ValidationResult& result, std::string path, std::string code, std::string message,
         std::string source)
{
    Diagnostic issue{std::move(path), std::move(code), std::move(message)};
    issue.source_path = std::move(source);
    result.diagnostics.push_back(std::move(issue));
}

std::string owner_for_path(std::string_view path)
{
    if (path.starts_with("/localization/translations/")) {
        auto locale = path.substr(sizeof("/localization/translations/") - 1);
        locale = locale.substr(0, locale.find('/'));
        return "i18n/locales/" + std::string(locale) + ".yaml";
    }
    if (path.starts_with("/localization/assets/")) {
        auto locale = path.substr(sizeof("/localization/assets/") - 1);
        locale = locale.substr(0, locale.find('/'));
        return "i18n/assets/" + std::string(locale) + ".yaml";
    }
    if (path.starts_with("/localization/messages/") ||
        path.starts_with("/localization/structuredMessageIds/"))
        return "i18n/messages.yaml";
    if (path.starts_with("/localization/usageNotes/"))
        return "i18n/usage-notes.yaml";
    if (path.starts_with("/localization/sourceMessageTracking/"))
        return "i18n/tracking.yaml";
    if (path.starts_with("/localization/orphanedMessages/"))
        return "i18n/orphans.yaml";
    return "i18n/project.yaml";
}

std::string derived_message_id(std::string_view path)
{
    // Same four seeded FNV-1a words as structuredMessageId() in the TS oracle.
    // Source paths are semantic JSON pointers, not display text.
    std::string raw;
    for (const std::uint32_t seed : {0x811c9dc5u, 0x9e3779b9u, 0x85ebca6bu, 0xc2b2ae35u}) {
        auto hash = seed;
        for (const auto c : path) {
            hash ^= static_cast<unsigned char>(c);
            hash *= 0x01000193u;
        }
        std::ostringstream hex;
        hex << std::hex << std::setfill('0') << std::setw(8) << hash;
        raw += hex.str();
    }
    const auto version = raw.substr(0, 8) + "-" + raw.substr(8, 4) + "-5" + raw.substr(13, 3) + "-";
    const auto variant = (std::stoul(raw.substr(16, 2), nullptr, 16) & 0x3fu) | 0x80u;
    std::ostringstream result;
    result << version << std::hex << std::setfill('0') << std::setw(2) << variant
           << raw.substr(18, 2) << "-" << raw.substr(20, 12);
    return result.str();
}

void collect_structured_sources(const Json& value, const std::string& path,
                                std::map<std::string, std::string>& messages,
                                std::map<std::string, std::string>* named_references = nullptr,
                                bool active_only = false)
{
    if (value.is_object()) {
        if (!active_only && named_references && value.contains("$message") &&
            value.at("$message").is_string())
            named_references->emplace(path + "/$message", value.at("$message").as<std::string>());
        if (value.contains("markup") &&
            (value.at("markup") == "plain" || value.at("markup") == "active-text") &&
            value.contains("source") && value.at("source").is_object()) {
            if (active_only && value.at("markup") != "active-text")
                return;
            const auto& source = value.at("source");
            if (source.contains("kind") && source.at("kind") == "inline" &&
                source.contains("text") && source.at("text").is_string()) {
                messages.emplace(path, source.at("text").as<std::string>());
                return;
            }
            if (named_references && source.contains("kind") && source.at("kind") == "localized" &&
                source.contains("key") && source.at("key").is_string())
                named_references->emplace(path + "/source/key", source.at("key").as<std::string>());
        }
        for (const auto& entry : value.object_range())
            collect_structured_sources(entry.value(), path + "/" + escape(entry.key()), messages,
                                       named_references, active_only);
    } else if (value.is_array()) {
        for (std::size_t i = 0; i < value.size(); ++i) {
            const auto& child = value.at(i);
            const auto key =
                (path.ends_with("/data/stages") || path.ends_with("/configuration/stages")) &&
                        child.is_object() && child.contains("inline") &&
                        child.at("inline").is_object()
                    ? "@" + escape(child.at("inline").contains("id") &&
                                           child.at("inline").at("id").is_string()
                                       ? child.at("inline").at("id").as<std::string>()
                                       : "default")
                : (path.ends_with("/data/stages") || path.ends_with("/configuration/stages")) &&
                        child.is_object() && child.contains("slotId") &&
                        child.at("slotId").is_string()
                    ? "@" + escape(child.at("slotId").as<std::string>())
                : path.ends_with("/slotClaims") && child.is_object() &&
                        child.contains("placementId") && child.at("placementId").is_string()
                    ? "@" + escape(child.at("placementId").as<std::string>())
                : child.is_object() && child.contains("id") && child.at("id").is_string() &&
                        !child.at("id").as<std::string>().empty()
                    ? "@" + escape(child.at("id").as<std::string>())
                    : std::to_string(i);
            collect_structured_sources(child, path + "/" + key, messages, named_references,
                                       active_only);
        }
    }
}

void collect_top_level_strings(const Json& data, const std::string& base,
                               std::map<std::string, std::string>& messages)
{
    if (!data.is_object())
        return;
    if (data.contains("displayName") && data.at("displayName").is_string())
        messages.emplace(base + "/displayName", data.at("displayName").as<std::string>());
    if (data.contains("dialogue") && data.at("dialogue").is_object() &&
        data.at("dialogue").contains("name") && data.at("dialogue").at("name").is_string())
        messages.emplace(base + "/dialogue/name", data.at("dialogue").at("name").as<std::string>());
    if (data.contains("exits") && data.at("exits").is_array()) {
        std::size_t index = 0;
        for (const auto& exit : data.at("exits").array_range()) {
            if (exit.is_object() && exit.contains("label") && exit.at("label").is_string()) {
                const auto key = exit.contains("id") && exit.at("id").is_string()
                                     ? "@" + escape(exit.at("id").as<std::string>())
                                     : std::to_string(index);
                messages.emplace(base + "/exits/" + key + "/label",
                                 exit.at("label").as<std::string>());
            }
            ++index;
        }
    }
}

std::optional<Json> working_record(const std::filesystem::path& root,
                                   const std::map<std::string, std::string>& overlays,
                                   std::string_view family, std::string_view id)
{
    const auto name = "records/" + std::string(family) + "/" + std::string(id) +
                      (family == "layouts" ? "/layout.yaml" : ".yaml");
    if (const auto it = overlays.find(name); it != overlays.end()) {
        auto value = Json::parse(it->second);
        return value.is_null() ? std::nullopt : std::optional<Json>(std::move(value));
    }
    if (const auto* source = observed_project_source(root / name); source && source->yaml)
        return source->yaml->accepted ? std::optional<Json>(Json::parse(source->yaml->source_json))
                                      : std::nullopt;
    const auto file = root / name;
    if (!std::filesystem::is_regular_file(file))
        return std::nullopt;
    const auto bytes = read_physical_yaml(file);
    if (!bytes)
        return std::nullopt;
    const auto decoded = decode_physical_yaml(*bytes);
    if (!decoded.accepted)
        return std::nullopt;
    return Json::parse(decoded.source_json);
}

std::string tracking_fingerprint(std::string_view value)
{
    std::string result = "fnv1a:";
    for (const std::uint32_t seed : {0x811c9dc5u, 0x9e3779b9u, 0x85ebca6bu, 0xc2b2ae35u}) {
        auto hash = seed;
        for (std::size_t i = 0; i < value.size();) {
            const auto first = static_cast<unsigned char>(value[i++]);
            std::uint32_t codepoint = first;
            if (first >= 0xc2 && first <= 0xf4) {
                const auto count = first < 0xe0 ? 1u : first < 0xf0 ? 2u : 3u;
                if (i + count <= value.size()) {
                    codepoint = first & (count == 1 ? 0x1fu : count == 2 ? 0x0fu : 0x07u);
                    for (unsigned int n = 0; n < count; ++n)
                        codepoint =
                            (codepoint << 6) | (static_cast<unsigned char>(value[i++]) & 0x3fu);
                }
            }
            if (codepoint > 0xffff) {
                const auto u = codepoint - 0x10000;
                hash = (hash ^ (0xd800u + (u >> 10))) * 0x01000193u;
                hash = (hash ^ (0xdc00u + (u & 0x3ffu))) * 0x01000193u;
            } else
                hash = (hash ^ codepoint) * 0x01000193u;
        }
        std::ostringstream hex;
        hex << std::hex << std::setfill('0') << std::setw(8) << hash;
        result += hex.str();
    }
    return result;
}

std::size_t byte_at_utf16(std::string_view text, std::size_t target)
{
    std::size_t units = 0, offset = 0;
    while (offset < text.size() && units < target) {
        const auto first = static_cast<unsigned char>(text[offset]);
        const auto width = first < 0x80 ? 1u : first < 0xe0 ? 2u : first < 0xf0 ? 3u : 4u;
        offset += std::min<std::size_t>(width, text.size() - offset);
        units += width == 4 ? 2 : 1;
    }
    return offset;
}

// ECMAScript RegExp \s and String.trim include Unicode WhiteSpace and
// LineTerminator, not the locale-dependent C isspace() byte classification.
// Match whole UTF-8 codepoint encodings so multi-byte whitespace cannot be
// partially preserved or collapsed. U+0085, U+180E and U+200B are NOT \s.
std::size_t ecmascript_whitespace_width(std::string_view text, std::size_t at)
{
    const auto first = static_cast<unsigned char>(text[at]);
    if (first == 0x20 || (first >= 0x09 && first <= 0x0d))
        return 1;
    if (at + 1 < text.size() && first == 0xc2 && static_cast<unsigned char>(text[at + 1]) == 0xa0)
        return 2; // U+00A0
    if (at + 2 >= text.size())
        return 0;
    const auto second = static_cast<unsigned char>(text[at + 1]);
    const auto third = static_cast<unsigned char>(text[at + 2]);
    if (first == 0xe1 && second == 0x9a && third == 0x80)
        return 3; // U+1680
    if (first == 0xe2 && second == 0x80 &&
        ((third >= 0x80 && third <= 0x8a) || third == 0xa8 || third == 0xa9 || third == 0xaf))
        return 3; // U+2000..U+200A, U+2028, U+2029, U+202F
    if ((first == 0xe2 && second == 0x81 && third == 0x9f) ||
        (first == 0xe3 && second == 0x80 && third == 0x80) ||
        (first == 0xef && second == 0xbb && third == 0xbf))
        return 3; // U+205F, U+3000, U+FEFF
    return 0;
}

std::string collapse_space(std::string_view text)
{
    std::string result;
    bool pending = false;
    for (std::size_t at = 0; at < text.size();) {
        if (const auto width = ecmascript_whitespace_width(text, at)) {
            pending = !result.empty();
            at += width;
            continue;
        }
        if (pending)
            result += ' ';
        result += text[at++];
        pending = false;
    }
    return result;
}

std::string normalize_lua_tracking(const std::string& text)
{
    static const std::regex long_comment(R"(--\[(=*)\[[\s\S]*?\]\1\])");
    static const std::regex line_comment(R"(--[^\r\n]*)");
    const auto stripped =
        std::regex_replace(std::regex_replace(text, long_comment, ""), line_comment, "");
    std::string normalized;
    for (std::size_t at = 0; at < stripped.size();) {
        if (const auto width = ecmascript_whitespace_width(stripped, at))
            at += width;
        else
            normalized += stripped[at++];
    }
    return normalized;
}

std::string normalize_rml_tracking(std::string_view text)
{
    static const std::regex content(R"(>([^<]+)<)");
    const std::string input(text);
    std::string result;
    auto cursor = input.cbegin();
    std::smatch match;
    while (std::regex_search(cursor, input.cend(), match, content)) {
        result.append(cursor, match[0].first);
        result += ">";
        if (!collapse_space(match[1].str()).empty())
            result += "<text>";
        result += "<";
        cursor = match[0].second;
    }
    result.append(cursor, input.cend());
    return collapse_space(result);
}

struct TrackedCandidate {
    const ManagedSourceOccurrence* occurrence;
    std::string structural;
    std::string anchor;
};

std::vector<TrackedCandidate> tracked_candidates(const SourceAnalysis& analyzed,
                                                 std::string_view family)
{
    std::vector<TrackedCandidate> result;
    const auto& source = analyzed.source_text;
    for (const auto& message : analyzed.messages) {
        if (family == "rml" ? message.lua_call || message.kind != "local" : !message.lua_call)
            continue;
        const auto call_start = byte_at_utf16(source, message.call_start_utf16);
        const auto call_end = byte_at_utf16(source, message.call_end_utf16);
        if (call_start >= call_end || call_end > source.size())
            continue;
        const auto window = family == "rml" ? 128u : 96u;
        const auto before = byte_at_utf16(
            source, message.call_start_utf16 > window ? message.call_start_utf16 - window : 0);
        const auto after = byte_at_utf16(source, message.call_end_utf16 + window);
        std::string structural;
        std::string anchor;
        if (family == "rml") {
            if (!message.rml_open_end_utf16 || !message.rml_content_end_utf16)
                continue;
            const auto open_end = byte_at_utf16(source, *message.rml_open_end_utf16);
            const auto content_end = byte_at_utf16(source, *message.rml_content_end_utf16);
            structural = tracking_fingerprint(
                collapse_space(source.substr(call_start, open_end - call_start)) + "|" +
                normalize_rml_tracking(source.substr(open_end, content_end - open_end)));
            anchor = tracking_fingerprint(
                normalize_rml_tracking(source.substr(before, call_start - before)) + "|<nt-tr>|" +
                normalize_rml_tracking(source.substr(call_end, after - call_end)));
        } else {
            std::string call = source.substr(call_start, call_end - call_start);
            std::vector<std::tuple<std::size_t, std::size_t, std::string>> edits;
            if (message.source_start_utf16 && message.source_end_utf16)
                edits.emplace_back(byte_at_utf16(source, *message.source_start_utf16) - call_start,
                                   byte_at_utf16(source, *message.source_end_utf16) - call_start,
                                   "<source>");
            if (message.metadata_start_utf16 && message.metadata_end_utf16)
                edits.emplace_back(
                    byte_at_utf16(source, *message.metadata_start_utf16) - call_start,
                    byte_at_utf16(source, *message.metadata_end_utf16) - call_start, "<metadata>");
            std::sort(edits.begin(), edits.end(), std::greater<>{});
            for (const auto& [start, end, replacement] : edits)
                if (start <= end && end <= call.size())
                    call.replace(start, end - start, replacement);
            structural = tracking_fingerprint(message.kind + "|" + normalize_lua_tracking(call));
            anchor = tracking_fingerprint(
                normalize_lua_tracking(source.substr(before, call_start - before)) + "|<message>|" +
                normalize_lua_tracking(source.substr(call_end, after - call_end)));
        }
        result.push_back({&message, std::move(structural), std::move(anchor)});
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.occurrence->call_start_utf16 < b.occurrence->call_start_utf16;
    });
    return result;
}

std::vector<std::size_t> matching_tracked(const Json& tracked, const TrackedCandidate& candidate)
{
    std::vector<std::size_t> both, structural, anchor;
    std::size_t index = 0;
    for (const auto& occurrence : tracked.at("occurrences").array_range()) {
        const bool shape = occurrence.at("structuralFingerprint") == candidate.structural;
        const bool location = occurrence.at("anchorFingerprint") == candidate.anchor;
        if (shape && location)
            both.push_back(index);
        if (shape)
            structural.push_back(index);
        if (location)
            anchor.push_back(index);
        ++index;
    }
    if (both.size() == 1)
        return both;
    if (structural.size() == 1)
        return structural;
    if (anchor.size() == 1)
        return anchor;
    return {};
}

const ManagedSourceOccurrence* tracked_occurrence(const Json& entry, const Json& previous,
                                                  const SourceAnalysis& source,
                                                  std::string_view family)
{
    const auto candidates = tracked_candidates(source, family);
    const auto ordinal = previous.at("ordinal").as<std::size_t>();
    const auto& old = entry.at("occurrences");
    for (const auto& candidate : candidates) {
        const auto matches = matching_tracked(entry, candidate);
        if (matches.size() != 1 ||
            old.at(matches.front()).at("messageId") != previous.at("messageId"))
            continue;
        const auto reverse =
            std::count_if(candidates.begin(), candidates.end(), [&](const TrackedCandidate& other) {
                const auto links = matching_tracked(entry, other);
                return links.size() == 1 &&
                       old.at(links.front()).at("messageId") == previous.at("messageId");
            });
        if (reverse == 1)
            return candidate.occurrence;
    }
    // Ordinal fallback is safe only if the original entire source is still
    // byte-for-byte identical (matching the TypeScript tracking policy).
    if (entry.at("sourceSnapshotFingerprint") == tracking_fingerprint(source.source_text))
        for (std::size_t index = 0; index < candidates.size(); ++index)
            if (index == ordinal)
                return candidates[index].occurrence;
    return nullptr;
}

std::map<std::string, std::string>
structured_sources(const std::filesystem::path& root,
                   const std::map<std::string, std::string>& record_overlays,
                   NativeStructuredSourcesCache* cache = nullptr,
                   std::map<std::string, std::string>* named_references = nullptr)
{
    std::map<std::string, std::string> messages;
    std::set<std::string> present_records;
    if (cache) {
        cache->reused = 0;
        cache->rechecked = 0;
    }
    for (const auto* family :
         {"characters", "rooms", "interactables", "dialogues", "scenes", "verbs", "interactions",
          "maps", "variables", "archetypes", "stages", "compositions"}) {
        const auto normalized_path = std::string("records/") + family;
        std::set<std::string> ids;
        if (has_observed_project_sources()) {
            for (const auto& file : observed_project_yaml_paths(normalized_path))
                ids.insert(std::filesystem::path(file).stem().string());
        } else {
            const auto dir = root / "records" / family;
            if (std::filesystem::is_directory(dir))
                for (const auto& entry : std::filesystem::directory_iterator(dir))
                    if (entry.is_regular_file() && entry.path().extension() == ".yaml")
                        ids.insert(entry.path().stem().string());
        }
        // Staged new records have no physical path yet. A deletion overlay
        // replaces a still-present disk record with a null working source.
        for (const auto& [path, _] : record_overlays) {
            const auto relative = std::filesystem::path(path);
            if (relative.parent_path().generic_string() == normalized_path &&
                relative.extension() == ".yaml")
                ids.insert(relative.stem().string());
        }
        for (const auto& id : ids) {
            const auto relative = normalized_path + "/" + id + ".yaml";
            if (cache)
                present_records.insert(relative);
            std::optional<Json> record;
            std::string identity;
            std::string disk_bytes;
            const auto overlay = record_overlays.find(relative);
            const VerifiedProjectSource* observed = nullptr;
            if (cache) {
                if (overlay != record_overlays.end()) {
                    identity = "working:" + exact_source_revision(overlay->second);
                } else if ((observed = observed_project_source(root / relative)) &&
                           observed->yaml) {
                    identity = "source:" + observed->revision;
                } else {
                    const auto path = root / relative;
                    if (std::filesystem::is_regular_file(path)) {
                        if (const auto bytes = read_physical_yaml(path)) {
                            disk_bytes = *bytes;
                            if (cache)
                                ++cache->exact_disk_hashes;
                            identity = "source:" + exact_source_revision(disk_bytes);
                        }
                    }
                }
                const auto previous = cache->records.find(relative);
                if (!identity.empty() && previous != cache->records.end() &&
                    previous->second.source_identity == identity) {
                    messages.insert(previous->second.messages.begin(),
                                    previous->second.messages.end());
                    if (named_references)
                        named_references->insert(previous->second.named_references.begin(),
                                                 previous->second.named_references.end());
                    ++cache->reused;
                    if (observed)
                        ++cache->observed_reuses;
                    continue;
                }
                ++cache->rechecked;
                ++cache->projections;
                if (overlay != record_overlays.end())
                    record = Json::parse(overlay->second);
                else if (observed && observed->yaml && observed->yaml->accepted)
                    record = Json::parse(observed->yaml->source_json);
                else if (!identity.empty()) {
                    const auto decoded = decode_physical_yaml(disk_bytes);
                    if (decoded.accepted)
                        record = Json::parse(decoded.source_json);
                }
            } else {
                record = working_record(root, record_overlays, family, id);
            }
            std::map<std::string, std::string> contributions;
            std::map<std::string, std::string> references;
            if (record && record->contains("data") && record->at("data").is_object()) {
                expand_yaml_text_fields(*record, family);
                const auto base = "/" + std::string(family) + "/" + escape(id) + "/data";
                const bool counts_structured = std::string_view(family) != "variables" &&
                                               std::string_view(family) != "archetypes";
                if (counts_structured)
                    collect_top_level_strings(record->at("data"), base, contributions);
                // Variable Message values and Archetype Property defaults must be checked,
                // without contributing independent structured Message IDs.
                std::map<std::string, std::string> ignored_structured;
                collect_structured_sources(*record, "/" + std::string(family) + "/" + escape(id),
                                           counts_structured ? contributions : ignored_structured,
                                           &references);
            }
            if (cache && !identity.empty())
                cache->records.insert_or_assign(
                    relative, NativeStructuredSourcesCache::Entry{std::move(identity),
                                                                  contributions, references});
            messages.insert(contributions.begin(), contributions.end());
            if (named_references)
                named_references->insert(references.begin(), references.end());
        }
    }
    if (cache)
        for (auto it = cache->records.begin(); it != cache->records.end();)
            if (!present_records.contains(it->first))
                it = cache->records.erase(it);
            else
                ++it;
    return messages;
}

std::map<std::string, std::string>
structured_record_identities(const NativeStructuredSourcesCache& cache)
{
    std::map<std::string, std::string> result;
    for (const auto& [path, entry] : cache.records)
        result.emplace(path, entry.source_identity);
    return result;
}

std::map<std::string, std::pair<std::string, std::string>>
analyzed_source_identities(const std::map<std::string, SourceAnalysis>& sources)
{
    std::map<std::string, std::pair<std::string, std::string>> result;
    for (const auto& [path, analysis] : sources)
        result.emplace(path, std::pair{analysis.source_revision, analysis.source_text});
    return result;
}

Json generated_structured_message(const std::string& text)
{
    static const std::regex placeholder(R"(\{([A-Za-z_][A-Za-z0-9_-]*)\})");
    Json message = Json::object();
    message["kind"] = "local";
    message["source"] = text;
    Json arguments = Json::object();
    for (auto it = std::sregex_iterator(text.begin(), text.end(), placeholder);
         it != std::sregex_iterator(); ++it)
        arguments.insert_or_assign((*it)[1].str(), "printable");
    if (!arguments.empty())
        message["arguments"] = std::move(arguments);
    return message;
}

bool only_room_localization_text_changed(const Json& old_record, const Json& new_record)
{
    if (!old_record.is_object() || !new_record.is_object() || !old_record.contains("data") ||
        !new_record.contains("data") || !old_record.at("data").is_object() ||
        !new_record.at("data").is_object())
        return false;
    const auto remove_text = [](Json record) {
        auto& data = record["data"];
        data.erase("displayName");
        if (data.contains("description")) {
            if (data.at("description").is_string())
                data["description"] = "";
            else if (data.at("description").is_object() && data.at("description").contains("text"))
                data["description"].erase("text");
        }
        return record;
    };
    return remove_text(old_record) == remove_text(new_record);
}

// A retained full-validation result is reusable only if every externally
// observed source is still byte-identical, all i18n owners and managed text
// analyses are unchanged, and the only changed record owners are Rooms. Room
// Text cannot alter dialogue-cue references; additions/deletions or changes
// to structured Message identity require the global validator instead.
std::optional<ValidationResult>
validate_incremental_room_messages(NativeStructuredSourcesCache& cache,
                                   const std::filesystem::path& root,
                                   const std::map<std::string, std::string>& sources,
                                   const std::map<std::string, std::string>& localization_overlays,
                                   const std::map<std::string, std::string>& record_overlays,
                                   const std::map<std::string, SourceAnalysis>& working_sources,
                                   const std::map<std::string, std::string>& observed_revisions)
{
    const auto previous = cache.retained;
    const auto fallback = [&](std::string reason) -> std::optional<ValidationResult> {
        cache.incremental_fallback_reason = std::move(reason);
        return std::nullopt;
    };
    if (!previous || previous->observed_revisions != observed_revisions ||
        previous->localization_overlays != localization_overlays ||
        previous->source_analyses != analyzed_source_identities(working_sources))
        return fallback("source generation, i18n overlay, or managed analysis changed");

    // Inspect every dirty owner, not just families represented in the
    // structured-source cache. A Layout, Script, Asset or Dialogue edit can
    // change tracked messages/cues without changing structured Room text.
    std::set<std::string> changed_records;
    for (const auto& [path, json] : record_overlays)
        if (!previous->record_overlays.contains(path) || previous->record_overlays.at(path) != json)
            changed_records.insert(path);
    for (const auto& [path, _] : previous->record_overlays)
        if (!record_overlays.contains(path))
            changed_records.insert(path);
    for (const auto& path : changed_records) {
        if (!path.starts_with("records/rooms/") || !path.ends_with(".yaml") ||
            !record_overlays.contains(path))
            return fallback("non-Room dirty owner or Room removal");
        const auto prior = previous->record_overlays.find(path);
        const auto* observed = observed_project_source(root / path);
        if (prior == previous->record_overlays.end() &&
            (!observed || !observed->yaml || !observed->yaml->accepted))
            return fallback("Room baseline lacks verified source bytes");
        try {
            const auto before =
                Json::parse(prior != previous->record_overlays.end() ? prior->second
                                                                     : observed->yaml->source_json);
            const auto after = Json::parse(record_overlays.at(path));
            if (!only_room_localization_text_changed(before, after))
                return fallback("Room edit affects fields other than localized text");
        } catch (const std::exception&) {
            return fallback("Room record could not be compared structurally");
        }
        const auto room_id =
            path.substr(sizeof("records/rooms/") - 1, path.size() - sizeof("records/rooms/") - 4);
        const auto pointer_prefix = "/rooms/" + escape(room_id) + "/";
        const auto owner_key = "record:rooms:" + room_id;
        for (const auto& tracked :
             previous->normalized_model.at("sourceMessageTracking").object_range()) {
            const auto& tracked_source = tracked.value();
            if (tracked_source.at("ownerKey") == owner_key ||
                tracked_source.at("sourcePath").as<std::string>().starts_with(pointer_prefix))
                return fallback("Room text participates in managed source tracking");
        }
    }

    const auto identities = structured_record_identities(cache);
    for (const auto& [path, identity] : identities)
        if ((!previous->record_identities.contains(path) ||
             previous->record_identities.at(path) != identity) &&
            !path.starts_with("records/rooms/"))
            return fallback("non-Room record changed");
    for (const auto& [path, _] : previous->record_identities)
        if (!identities.contains(path) && !path.starts_with("records/rooms/"))
            return fallback("non-Room record removed");
    if (sources.size() != previous->structured_contributions.size())
        return fallback("structured Message identity count changed");

    std::set<std::string> changed_ids;
    std::set<std::string> all_ids;
    const auto& ids = previous->normalized_model.at("structuredMessageIds");
    for (const auto& [path, text] : sources) {
        const auto prior = previous->structured_contributions.find(path);
        if (prior == previous->structured_contributions.end() || !ids.contains(path))
            return fallback("structured Message path changed");
        const auto id = ids.at(path).as<std::string>();
        if (!all_ids.insert(id).second && prior->second != text)
            return fallback("shared generated Message ID changed");
        if (prior->second != text) {
            if (previous->physical_message_ids.contains(id))
                return fallback("physical Message shadows changed generated Message");
            changed_ids.insert(id);
        }
    }
    // Changed IDs cannot alias another source even when the other source was
    // unchanged; otherwise re-insertion order affects the winning Message.
    if (all_ids.size() != sources.size() && !changed_ids.empty())
        return fallback("generated Message ID collision");

    ValidationResult result;
    ++cache.incremental_model_passes;
    Json updated_model = previous->normalized_model;
    for (const auto& [path, text] : sources) {
        if (previous->structured_contributions.at(path) == text)
            continue;
        const auto id = ids.at(path).as<std::string>();
        Json chunk = Json::object();
        chunk["messages"] = Json::object();
        chunk["messages"].insert_or_assign(id, generated_structured_message(text));
        chunk["structuredMessageIds"] = Json::object();
        chunk["structuredMessageIds"].insert_or_assign(path, id);
        const auto checked = validate_record("WorkspaceLocalizationMessages", chunk.to_string());
        ++cache.incremental_message_validations;
        if (!checked.accepted) {
            for (auto issue : checked.diagnostics) {
                issue.path = "/localization" + issue.path;
                issue.source_path = owner_for_path(issue.path);
                result.diagnostics.push_back(std::move(issue));
            }
            result.accepted = false;
            return result;
        }
        updated_model["messages"].insert_or_assign(
            id, Json::parse(checked.effective_json).at("messages").at(id));
    }
    const auto start = Clock::now();
    std::vector<Diagnostic> diagnostics;
    validate_changed_localization_translations(updated_model, changed_ids, diagnostics);
    cache.dependent_validation_micros += micros_since(start);
    for (const auto& locale : updated_model.at("translations").object_range())
        for (const auto& id : changed_ids)
            if (locale.value().contains(id))
                ++cache.incremental_translation_checks;
    for (auto& issue : diagnostics) {
        issue.path = "/localization" + issue.path;
        issue.source_path = owner_for_path(issue.path);
        result.diagnostics.push_back(std::move(issue));
    }
    result.accepted = result.diagnostics.empty();
    if (!result.accepted)
        return result;

    result.effective_json = previous->effective_json;
    auto retained = std::make_shared<NativeLocalizationRetainedState>(*previous);
    retained->record_overlays = record_overlays;
    retained->record_identities = std::move(identities);
    retained->structured_contributions = sources;
    retained->normalized_model = std::move(updated_model);
    cache.retained = std::move(retained);
    return result;
}

// A managed Message ID is stored in i18n/tracking.yaml rather than in
// i18n/messages.yaml. Its source contract must be projected from the active
// analyzed Lua/RML buffer, falling back to its tracked source snapshot.
std::optional<std::string> record_source_at(const std::filesystem::path& root,
                                            const std::map<std::string, std::string>& records,
                                            std::string_view pointer)
{
    if (!pointer.starts_with('/'))
        return std::nullopt;
    const auto family_end = pointer.find('/', 1);
    const auto id_end = family_end == std::string_view::npos ? std::string_view::npos
                                                             : pointer.find('/', family_end + 1);
    if (id_end == std::string_view::npos)
        return std::nullopt;
    const auto record = working_record(root, records, pointer.substr(1, family_end - 1),
                                       pointer.substr(family_end + 1, id_end - family_end - 1));
    if (!record)
        return std::nullopt;
    const Json* current = &*record;
    for (auto pos = id_end + 1; pos < pointer.size();) {
        const auto end = pointer.find('/', pos);
        const auto token = pointer.substr(pos, end == std::string_view::npos ? end : end - pos);
        if (current->is_object()) {
            if (!current->contains(std::string(token)))
                return std::nullopt;
            current = &current->at(std::string(token));
        } else if (current->is_array()) {
            if (token.empty() || !std::all_of(token.begin(), token.end(),
                                              [](unsigned char c) { return c >= '0' && c <= '9'; }))
                return std::nullopt;
            const auto index = std::stoul(std::string(token));
            if (index >= current->size())
                return std::nullopt;
            current = &current->at(index);
        } else
            return std::nullopt;
        if (end == std::string_view::npos)
            break;
        pos = end + 1;
    }
    return current->is_string() ? std::optional<std::string>(current->as<std::string>())
                                : std::nullopt;
}

std::optional<SourceAnalysis> resolve_tracked_source(
    const std::filesystem::path& root, const std::map<std::string, std::string>& records,
    const std::map<std::string, SourceAnalysis>& working_sources, const Json& tracked)
{
    const auto pointer = tracked.at("sourcePath").as<std::string>();
    const auto owner = tracked.at("ownerKey").as<std::string>();
    std::string physical;
    std::optional<std::string> inline_text;
    if (owner.starts_with("record:layouts:")) {
        const auto id = owner.substr(sizeof("record:layouts:") - 1);
        const auto layout = working_record(root, records, "layouts", id);
        if (layout && layout->contains("data")) {
            const auto channel = pointer.find("/data/rml/") != std::string::npos    ? "rml"
                                 : pointer.find("/data/rcss/") != std::string::npos ? "rcss"
                                                                                    : "lua";
            const auto& data = layout->at("data");
            if (data.contains(channel) && data.at(channel).is_object()) {
                const auto& selector = data.at(channel);
                if (!selector.contains("sourceMode") || !selector.at("sourceMode").is_string())
                    return std::nullopt;
                const auto mode = selector.at("sourceMode").as<std::string>();
                if (mode == "file")
                    physical = "records/layouts/" + id + "/layout." + channel;
                else if (mode == "inline") {
                    physical =
                        "inline/layouts/" + id + "/data/" + channel + "/sourceText." + channel;
                    if (selector.contains("sourceText") && selector.at("sourceText").is_string())
                        inline_text = selector.at("sourceText").as<std::string>();
                } else if (mode == "asset" && selector.contains("sourceAsset")) {
                    const auto& reference = selector.at("sourceAsset");
                    std::string asset_id;
                    if (reference.is_string())
                        asset_id = reference.as<std::string>();
                    else if (reference.is_object() && reference.contains("$ref"))
                        asset_id = reference.at("$ref").at("id").as<std::string>();
                    if (!asset_id.empty()) {
                        const auto asset = working_record(root, records, "assets", asset_id);
                        if (asset && asset->contains("data") && asset->at("data").is_object() &&
                            asset->at("data").contains("source") &&
                            asset->at("data").at("source").is_object()) {
                            const auto& source = asset->at("data").at("source");
                            if (source.contains("type") && source.at("type") == "project-file" &&
                                source.contains("path") && source.at("path").is_string())
                                physical = source.at("path").as<std::string>();
                        }
                    }
                }
            }
        }
    } else if (owner.starts_with("record:scripts:")) {
        const auto id = owner.substr(sizeof("record:scripts:") - 1);
        const auto script = working_record(root, records, "scripts", id);
        if (script && script->contains("data") && script->at("data").is_object() &&
            script->at("data").contains("source") && script->at("data").at("source").is_object()) {
            const auto& source = script->at("data").at("source");
            if (source.contains("kind") && source.at("kind") == "project-file" &&
                source.contains("path") && source.at("path").is_string())
                physical = source.at("path").as<std::string>();
            else
                return std::nullopt;
        }
    }
    if (physical.empty() && pointer.starts_with("/")) {
        physical = "inline/" + pointer.substr(1) + ".lua";
        inline_text = record_source_at(root, records, pointer);
    }
    if (const auto active = working_sources.find(physical); active != working_sources.end())
        return active->second;
    if (!physical.empty() && std::filesystem::is_regular_file(root / physical)) {
        std::ifstream stream(root / physical, std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>{stream},
                                std::istreambuf_iterator<char>{}};
        return analyze_project_text(physical, bytes);
    }
    if (inline_text)
        return analyze_project_text(physical, *inline_text);
    return std::nullopt;
}

void add_tracked_messages(Json& model, const std::filesystem::path& root,
                          const std::map<std::string, std::string>& record_overlays,
                          const std::map<std::string, SourceAnalysis>& working_sources)
{
    const auto& tracking = model.at("sourceMessageTracking");
    std::set<std::string> named_keys;
    for (const auto& entry : model.at("messages").object_range())
        if (entry.value().at("kind") == "named")
            named_keys.insert(entry.value().at("key").as<std::string>());
    static const std::regex placeholder(R"(\{([A-Za-z_][A-Za-z0-9_-]*)\})");
    for (const auto& entry : tracking.object_range()) {
        const auto& tracked = entry.value();
        const auto active = resolve_tracked_source(root, record_overlays, working_sources, tracked);
        const auto& occurrences = tracked.at("occurrences");
        for (const auto& occurrence : occurrences.array_range()) {
            const auto id = occurrence.at("messageId").as<std::string>();
            if (model["messages"].contains(id))
                continue;
            std::string text = occurrence.at("sourceSnapshot").as<std::string>();
            const ManagedSourceOccurrence* current = nullptr;
            if (active)
                current = tracked_occurrence(tracked, occurrence, *active,
                                             tracked.at("family").as<std::string>());
            if (current)
                text = current->source;
            if (named_keys.contains(text) || (current && current->kind == "named"))
                continue;
            Json message = Json::object();
            message["kind"] = "local";
            message["source"] = text;
            Json arguments = Json::object();
            for (auto it = std::sregex_iterator(text.begin(), text.end(), placeholder);
                 it != std::sregex_iterator(); ++it)
                arguments.insert_or_assign((*it)[1].str(), "printable");
            if (current && !current->cases.empty()) {
                Json pattern = Json::object();
                pattern["kind"] = current->kind;
                pattern["argument"] = "value";
                pattern["cases"] = Json::object();
                for (const auto& [branch, value] : current->cases) {
                    Json node = Json::object();
                    node["kind"] = "text";
                    node["text"] = value;
                    pattern["cases"][branch] = std::move(node);
                }
                message["pattern"] = std::move(pattern);
                arguments.insert_or_assign("value",
                                           current->kind == "plural" ? "plural-number" : "string");
            }
            if (!arguments.empty())
                message["arguments"] = std::move(arguments);
            model["messages"].insert_or_assign(id, std::move(message));
        }
    }
}

struct DialogueCueUsage {
    std::string path;
    std::string dialogue;
    std::string message_id;
    std::string markup;
    Json cues;
};

std::vector<DialogueCueUsage>
dialogue_cue_usages(const std::filesystem::path& root, const Json& localization,
                    const std::map<std::string, std::string>& record_overlays)
{
    std::map<std::string, std::string> named_ids;
    for (const auto& message : localization.at("messages").object_range())
        if (message.value().at("kind") == "named")
            named_ids.emplace(message.value().at("key").as<std::string>(),
                              std::string(message.key()));
    std::vector<DialogueCueUsage> usages;
    const auto directory = root / "records/dialogues";
    if (!std::filesystem::is_directory(directory))
        return {};
    const auto token = [](const Json& value, std::size_t index) {
        return value.is_object() && value.contains("id") && value.at("id").is_string() &&
                       !value.at("id").as<std::string>().empty()
                   ? "@" + escape(value.at("id").as<std::string>())
                   : std::to_string(index);
    };
    const auto process = [&](const std::string& id) {
        auto record = working_record(root, record_overlays, "dialogues", id);
        if (!record || !record->contains("data"))
            return;
        // Cue placement is semantic data, not a physical YAML field inventory.
        // Expand omitted positions and orders through the same generated
        // contract used by the editor/compiler, including when the source is
        // supplied as a working overlay. Invalid records have their own
        // structural diagnostics and cannot establish a translation contract.
        const auto normalized = validate_dialogue_source(record->to_string());
        if (!normalized.accepted)
            return;
        record = Json::parse(normalized.effective_json);
        const auto& data = record->at("data");
        if (!data.contains("blocks") || !data.at("blocks").is_array())
            return;
        const auto base = "/dialogues/" + escape(id) + "/data";
        std::size_t block_index = 0;
        for (const auto& block : data.at("blocks").array_range()) {
            const auto block_path = base + "/blocks/" + token(block, block_index++);
            if (!block.is_object() || !block.contains("type") || block.at("type") != "sequence" ||
                !block.contains("segments") || !block.at("segments").is_array())
                continue;
            std::size_t segment_index = 0;
            for (const auto& segment : block.at("segments").array_range()) {
                const auto path =
                    block_path + "/segments/" + token(segment, segment_index++) + "/text";
                if (!segment.is_object() || !segment.contains("type") ||
                    segment.at("type") != "line" || !segment.contains("text") ||
                    !segment.at("text").is_object())
                    continue;
                const auto& text = segment.at("text");
                if (!text.contains("source") || !text.at("source").is_object())
                    continue;
                const auto& source = text.at("source");
                std::string message_id;
                if (source.at("kind") == "inline")
                    message_id =
                        localization.at("structuredMessageIds").contains(path)
                            ? localization.at("structuredMessageIds").at(path).as<std::string>()
                            : derived_message_id(path);
                else if (source.at("kind") == "localized" && source.contains("key")) {
                    const auto found = named_ids.find(source.at("key").as<std::string>());
                    if (found != named_ids.end())
                        message_id = found->second;
                }
                if (message_id.empty() || !segment.contains("cues") ||
                    !segment.at("cues").is_array())
                    continue;
                std::vector<Json> placements;
                for (const auto& cue : segment.at("cues").array_range()) {
                    if (!cue.is_object() || !cue.contains("kind") || !cue.contains("id") ||
                        !cue.contains("position"))
                        continue;
                    Json placement = Json::object();
                    placement["id"] = cue.at("id");
                    placement["kind"] = cue.at("kind");
                    placement["position"] = cue.at("position");
                    placements.push_back(std::move(placement));
                }
                if (placements.empty())
                    continue;
                std::sort(placements.begin(), placements.end(), dialogue_cue_source_order<Json>);
                Json ordered = Json::array();
                for (const auto& placement : placements)
                    ordered.push_back(placement);
                usages.push_back({path, id, message_id,
                                  text.contains("markup") && text.at("markup") == "active-text"
                                      ? "active-text"
                                      : "plain",
                                  std::move(ordered)});
            }
        }
    };
    if (has_observed_project_sources()) {
        for (const auto& file : observed_project_yaml_paths("records/dialogues"))
            process(std::filesystem::path(file).stem().string());
    } else
        for (const auto& entry : std::filesystem::directory_iterator(directory)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".yaml")
                continue;
            process(entry.path().stem().string());
        }
    std::sort(usages.begin(), usages.end(),
              [](const auto& a, const auto& b) { return a.path < b.path; });
    return usages;
}

void validate_dialogue_cue_translations(ValidationResult& result, const std::filesystem::path& root,
                                        const Json& model,
                                        const std::map<std::string, std::string>& record_overlays)
{
    const auto usages = dialogue_cue_usages(root, model, record_overlays);
    std::map<std::string, const DialogueCueUsage*> contracts;
    for (const auto& usage : usages) {
        contracts.emplace(usage.message_id, &usage);
        const auto& messages = model.at("messages");
        // Dialogue validation already measures inline text.
        if (!messages.contains(usage.message_id) ||
            messages.at(usage.message_id).at("kind") != "named")
            continue;
        std::vector<core::DialogueCuePlacementInput> placements;
        for (const auto& cue : usage.cues.array_range())
            placements.push_back(dialogue_cue_placement(cue));
        const auto length =
            dialogue_message_length(messages.at(usage.message_id), "source", usage.markup);
        for (const auto& found : core::validate_dialogue_cue_placements(placements, length, false))
            if (found.error == core::DialogueCuePlacementError::OutOfRange)
                add(result,
                    usage.path.substr(0, usage.path.size() - std::string_view("/text").size()) +
                        "/cues/@" + escape(usage.cues.at(found.index).at("id").as<std::string>()) +
                        "/position",
                    dialogue_cue_placement_code(found.error),
                    std::string(core::dialogue_cue_placement_message(found.error)),
                    "records/dialogues/" + usage.dialogue + ".yaml");
    }
    for (const auto& locale : model.at("translations").object_range())
        for (const auto& entry : locale.value().object_range()) {
            const auto& translation = entry.value();
            if (translation.contains("useSource") && translation.at("useSource") == true)
                continue;
            const auto path = "/localization/translations/" + escape(locale.key()) + "/" +
                              escape(entry.key()) + "/dialogueCues";
            const auto emit = [&](std::string suffix, std::string code, std::string message) {
                add(result, path + suffix, std::move(code), std::move(message),
                    "i18n/locales/" + std::string(locale.key()) + ".yaml");
            };
            const auto source = contracts.find(std::string(entry.key()));
            if (source == contracts.end()) {
                if (translation.contains("dialogueCues"))
                    emit("", "localization.translation.dialogue-cue-unexpected",
                         "Translation cannot introduce Dialogue Cue placements for a Message "
                         "without semantic Cues.");
                continue;
            }
            const auto& required = source->second->cues;
            const auto target = translation.contains("dialogueCues")
                                    ? translation.at("dialogueCues")
                                    : Json::array();
            // Evaluate placements in source order; the translation may list them in any order.
            std::vector<core::DialogueCuePlacementInput> placements;
            std::vector<std::size_t> indices;
            bool complete = required.size() == target.size();
            for (const auto& cue : required.array_range()) {
                std::optional<std::size_t> match;
                for (std::size_t i = 0; i < target.size() && !match; ++i)
                    if (target.at(i).at("id") == cue.at("id"))
                        match = i;
                if (!match) {
                    complete = false;
                    continue;
                }
                auto localized = cue;
                localized["position"] = target.at(*match).at("position");
                if (localized.at("position").contains("end") != cue.at("position").contains("end"))
                    emit("/" + std::to_string(*match) + "/position",
                         "localization.translation.dialogue-cue-form-mismatch",
                         "Localized cue must keep its source point or span form.");
                placements.push_back(dialogue_cue_placement(localized));
                indices.push_back(*match);
            }
            if (!complete)
                emit("", "localization.translation.dialogue-cue-contract-mismatch",
                     "Translation must place every source Dialogue Cue exactly once.");
            const auto length =
                dialogue_message_length(translation, "text", source->second->markup);
            for (const auto& found :
                 core::validate_dialogue_cue_placements(placements, length, true))
                emit("/" + std::to_string(indices[found.index]) + "/position",
                     found.error == core::DialogueCuePlacementError::OutOfRange
                         ? "localization.translation.dialogue-cue-out-of-range"
                     : found.error == core::DialogueCuePlacementError::OutOfOrder
                         ? "localization.translation.dialogue-cue-placement-order"
                         : "localization.translation.dialogue-cue-placement-invalid",
                     std::string(core::dialogue_cue_placement_message(found.error)));
        }
}

bool fragment(ValidationResult& result, const std::filesystem::path& root,
              const std::map<std::string, std::string>& overlays, std::string_view file,
              std::string_view contract, std::string_view logical, Json& target)
{
    const std::string name(file);
    std::string value;
    if (const auto found = overlays.find(name); found != overlays.end()) {
        value = found->second;
    } else {
        if (const auto* observed = observed_project_source(root / name);
            observed && observed->yaml) {
            if (!observed->yaml->accepted) {
                add(result, std::string(logical), "localization.source.yaml", observed->yaml->error,
                    name);
                return false;
            }
            value = observed->yaml->source_json;
        } else {
            const auto bytes = read_physical_yaml(root / name);
            if (!bytes) {
                add(result, std::string(logical), "localization.source.missing",
                    "Required localization source is missing or unreadable: " + name, name);
                return false;
            }
            const auto opened = decode_physical_yaml(*bytes);
            if (!opened.accepted) {
                add(result, std::string(logical), "localization.source.yaml", opened.error, name);
                return false;
            }
            value = opened.source_json;
        }
    }
    const auto valid = validate_yaml_source(contract, value, name);
    if (!valid.accepted) {
        for (const auto& issue : valid.diagnostics)
            add(result, std::string(logical) + issue.path, issue.code, issue.message, name);
        return false;
    }
    target = Json::parse(valid.effective_json);
    return true;
}

void append_locales(ValidationResult& result, const std::filesystem::path& root,
                    const std::map<std::string, std::string>& overlays, std::string_view directory,
                    std::string_view contract, std::string_view logical, Json& target)
{
    const auto folder = root / std::string(directory);
    std::set<std::string> files;
    std::error_code error;
    const auto kind = std::filesystem::symlink_status(folder, error);
    if (kind.type() != std::filesystem::file_type::not_found) {
        if (error || kind.type() != std::filesystem::file_type::directory) {
            add(result, std::string(logical), "localization.source.kind",
                "Localization chunk owner must be a directory.", std::string(directory));
            return;
        }
        for (const auto& item : std::filesystem::directory_iterator(folder)) {
            if (!item.is_regular_file()) {
                add(result, std::string(logical), "localization.source.kind",
                    "Localization chunk must be a regular YAML source.",
                    item.path().lexically_relative(root).generic_string());
                continue;
            }
            files.insert(item.path().filename().generic_string());
        }
    }
    // Missing chunk directories encode the same empty sources as empty
    // directories. The public Project scaffold does not create them eagerly.
    for (const auto& [name, _] : overlays)
        if (name.starts_with(std::string(directory) + "/") &&
            name.substr(std::string(directory).size() + 1).find('/') == std::string::npos)
            files.insert(name.substr(std::string(directory).size() + 1));
    for (const auto& leaf : files) {
        const auto owner = std::string(directory) + "/" + leaf;
        if (!leaf.ends_with(".yaml") || leaf.size() <= 5 ||
            !is_canonical_localization_locale(std::string_view(leaf).substr(0, leaf.size() - 5))) {
            add(result, std::string(logical), "localization.source.locale",
                "Localization chunk filename must contain a canonical BCP 47 locale.", owner);
            continue;
        }
        const auto locale = leaf.substr(0, leaf.size() - 5);
        const auto base = std::string(logical) + "/" + escape(locale);
        Json normalized;
        if (!fragment(result, root, overlays, owner, contract, base, normalized))
            continue;
        if (normalized.empty()) {
            add(result, base, "localization.source.empty",
                "Empty localization chunk is not a valid tracked source.", owner);
            continue;
        }
        target.insert_or_assign(locale, std::move(normalized));
    }
}
} // namespace

std::string native_localization_tracking_fingerprint(std::string_view text)
{
    return tracking_fingerprint(text);
}

std::map<std::string, std::string>
native_localization_record_structured_sources(const std::filesystem::path& root,
                                              std::string_view family, std::string_view id)
{
    std::map<std::string, std::string> sources;
    auto authored = working_record(root, {}, family, id);
    if (!authored || !authored->contains("data") || !authored->at("data").is_object())
        return sources;
    expand_yaml_text_fields(*authored, family);
    const auto base = "/" + std::string(family) + "/" + escape(id) + "/data";
    collect_top_level_strings(authored->at("data"), base, sources);
    collect_structured_sources(authored->at("data"), base, sources);
    // The workspace projects schema defaults before scanning structured Text.
    // For a sparse Room with no authored description, that still yields an
    // inline empty TextContent at /data/description and therefore a stable
    // source-Message ID that must survive identity remapping.
    if (family == "rooms") {
        const auto path = base + "/description";
        if (!sources.contains(path)) {
            std::string error;
            auto record =
                RoomSession::open_record(root, std::string(family), std::string(id), error);
            if (record && record->snapshot().valid) {
                const auto normalized = Json::parse(record->snapshot().normalized_json);
                const auto& data = normalized.at("data");
                if (data.contains("description") && data.at("description").is_object()) {
                    const auto& description = data.at("description");
                    if (description.contains("source") && description.at("source").is_object() &&
                        description.at("source").at("kind") == "inline" &&
                        description.at("source").contains("text") &&
                        description.at("source").at("text").is_string())
                        sources.emplace(path,
                                        description.at("source").at("text").as<std::string>());
                }
            }
        }
    }
    return sources;
}

std::string native_localization_structured_message_id(std::string_view semantic_path)
{
    return derived_message_id(semantic_path);
}

NativeActiveTextBindings native_active_text_bindings(std::string_view normalized_json,
                                                     std::string_view root_pointer)
{
    std::map<std::string, std::string> inline_sources, named_sources;
    collect_structured_sources(Json::parse(normalized_json), std::string(root_pointer),
                               inline_sources, &named_sources, true);
    NativeActiveTextBindings bindings;
    for (const auto& [path, text] : inline_sources)
        bindings.structured_paths.insert(path);
    for (const auto& [path, key] : named_sources)
        bindings.named_keys.insert(key);
    return bindings;
}

std::set<std::string> native_active_text_message_ids(const NativeActiveTextBindings& bindings,
                                                     std::string_view catalog_json)
{
    const auto catalog = Json::parse(catalog_json);
    std::set<std::string> ids;
    if (catalog.contains("messages") && catalog.at("messages").is_object())
        for (const auto& message : catalog.at("messages").object_range())
            if (message.value().is_object() && message.value().contains("key") &&
                message.value().at("key").is_string() &&
                bindings.named_keys.contains(message.value().at("key").as<std::string>()))
                ids.insert(message.key());
    for (const auto& path : bindings.structured_paths)
        ids.insert(catalog.contains("structuredMessageIds") &&
                           catalog.at("structuredMessageIds").is_object() &&
                           catalog.at("structuredMessageIds").contains(path) &&
                           catalog.at("structuredMessageIds").at(path).is_string()
                       ? catalog.at("structuredMessageIds").at(path).as<std::string>()
                       : derived_message_id(path));
    return ids;
}

std::map<std::string, std::string>
native_localization_effective_structured_sources(std::string_view family, std::string_view id,
                                                 std::string_view normalized_record_json)
{
    std::map<std::string, std::string> sources;
    const auto record = Json::parse(normalized_record_json);
    if (!record.contains("data") || !record.at("data").is_object())
        return sources;
    const auto path = "/" + std::string(family) + "/" + escape(id) + "/data";
    collect_top_level_strings(record.at("data"), path, sources);
    collect_structured_sources(record.at("data"), path, sources);
    return sources;
}

std::size_t native_localization_structured_message_count(const std::filesystem::path& root)
{
    auto messages = structured_sources(root, {});
    std::string error;
    const auto manifest = RoomSession::open_project_source(root, error);
    if (!manifest || !manifest->snapshot().valid)
        throw std::runtime_error("Cannot count structured Messages in invalid Project manifest.");
    const auto project = Json::parse(manifest->snapshot().normalized_json);
    const auto& settings = project.at("settings").at("titleScreen");
    messages.insert_or_assign("/settings/titleScreen/subtitle",
                              settings.at("subtitle").as<std::string>());
    messages.insert_or_assign("/settings/titleScreen/startLabel",
                              settings.at("startLabel").as<std::string>());
    collect_structured_sources(project.at("undefinedInteractionProgram"),
                               "/undefinedInteractionProgram", messages);

    std::map<std::string, std::string> records;
    for (const auto* family : {"archetypes", "characters", "rooms", "interactables"}) {
        const auto directory = root / "records" / family;
        if (!std::filesystem::is_directory(directory))
            continue;
        for (const auto& entry : std::filesystem::directory_iterator(directory)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".yaml")
                continue;
            auto record =
                RoomSession::open_record(root, family, entry.path().stem().string(), error);
            if (!record || !record->snapshot().valid)
                continue;
            records.emplace(std::string(family) + "/" + entry.path().stem().string(),
                            record->snapshot().normalized_json);
        }
    }
    // Sparse TextContent omits declared markup defaults. Counting raw Room
    // fragments without native schema normalization misses valid Messages.
    for (const auto& [owner, raw] : records) {
        if (!owner.starts_with("rooms/"))
            continue;
        const auto data = Json::parse(raw).at("data");
        const auto base = "/" + owner + "/data";
        collect_top_level_strings(data, base, messages);
        collect_structured_sources(data, base, messages);
    }
    const AuthoringRecordResolver resolve = [&](std::string_view family,
                                                std::string_view id) -> std::optional<std::string> {
        const auto found = records.find(std::string(family) + "/" + std::string(id));
        return found == records.end() ? std::nullopt : std::optional<std::string>(found->second);
    };
    for (const auto& [owner, raw] : records) {
        if (owner.starts_with("archetypes/")) {
            const auto id = owner.substr(sizeof("archetypes/") - 1);
            const auto resolved = validate_archetype_dependencies(id, raw, resolve);
            if (!resolved.accepted || resolved.effective_json.empty())
                continue;
            const auto data = Json::parse(resolved.effective_json).at("data");
            const auto base = "/archetypes/" + escape(id) + "/configuration";
            collect_top_level_strings(data, base, messages);
            collect_structured_sources(data, base, messages);
            continue;
        }
        if (!owner.starts_with("characters/") && !owner.starts_with("rooms/") &&
            !owner.starts_with("interactables/"))
            continue;
        const auto value = Json::parse(raw);
        if (!value.contains("archetype") || value.at("archetype").is_null())
            continue;
        const auto family = owner.substr(0, owner.find('/'));
        const auto resolved = validate_archetype_owner(family, raw, resolve);
        if (!resolved.accepted || resolved.effective_json.empty())
            continue;
        const auto base = "/" + owner + "/data";
        for (auto it = messages.begin(); it != messages.end();) {
            if (it->first.starts_with(base + "/"))
                it = messages.erase(it);
            else
                ++it;
        }
        const auto data = Json::parse(resolved.effective_json).at("data");
        collect_top_level_strings(data, base, messages);
        collect_structured_sources(data, base, messages);
    }
    return messages.size();
}

NativeLocalizationTrackingSource native_localization_tracking_source(const SourceAnalysis& analysis,
                                                                     std::string family,
                                                                     std::string owner_key,
                                                                     std::string source_path)
{
    NativeLocalizationTrackingSource source;
    source.family = std::move(family);
    source.owner_key = std::move(owner_key);
    source.source_path = std::move(source_path);
    source.source_snapshot_fingerprint = tracking_fingerprint(analysis.source_text);
    const auto found = tracked_candidates(analysis, source.family);
    for (std::size_t index = 0; index < found.size(); ++index) {
        const auto& candidate = found[index];
        const auto& original = *candidate.occurrence;
        source.occurrences.push_back(NativeLocalizationTrackingOccurrence{
            index, candidate.structural, candidate.anchor, tracking_fingerprint(original.source),
            original.source, original.context, original.translator_note, original.kind,
            original.cases});
    }
    return source;
}

ValidationResult
validate_project_localization(const std::filesystem::path& project_root,
                              const std::map<std::string, std::string>& source_overlays,
                              const std::map<std::string, std::string>& record_overlays,
                              const std::map<std::string, SourceAnalysis>& working_sources,
                              NativeStructuredSourcesCache* structured_cache)
{
    ValidationResult result;
    ScopedLocalizationWork measuring(structured_cache);
    try {
        const auto* observed_revisions = observed_project_revisions();
        std::optional<std::map<std::string, std::string>> projected_sources;
        std::map<std::string, std::string> named_references;
        if (structured_cache && structured_cache->retained && observed_revisions) {
            const auto started = Clock::now();
            projected_sources = structured_sources(project_root, record_overlays, structured_cache,
                                                   &named_references);
            structured_cache->structured_projection_micros += micros_since(started);
            if (auto incremental = validate_incremental_room_messages(
                    *structured_cache, project_root, *projected_sources, source_overlays,
                    record_overlays, working_sources, *observed_revisions))
                return std::move(*incremental);
        } else if (structured_cache && structured_cache->retained && !observed_revisions) {
            structured_cache->incremental_fallback_reason = "no complete verified SourceAuthority";
        }
        const auto fragments_started = Clock::now();
        Json policy, messages, usage, tracking, orphans;
        bool complete = true;
        complete &= fragment(result, project_root, source_overlays, "i18n/project.yaml",
                             "WorkspaceLocalizationPolicy", "/localization", policy);
        complete &= fragment(result, project_root, source_overlays, "i18n/messages.yaml",
                             "WorkspaceLocalizationMessages", "/localization", messages);
        complete &= fragment(result, project_root, source_overlays, "i18n/usage-notes.yaml",
                             "WorkspaceLocalizationUsageNotes", "/localization/usageNotes", usage);
        complete &= fragment(result, project_root, source_overlays, "i18n/tracking.yaml",
                             "WorkspaceLocalizationTracking", "/localization/sourceMessageTracking",
                             tracking);
        complete &=
            fragment(result, project_root, source_overlays, "i18n/orphans.yaml",
                     "WorkspaceLocalizationOrphans", "/localization/orphanedMessages", orphans);
        Json translations = Json::object();
        Json assets = Json::object();
        append_locales(result, project_root, source_overlays, "i18n/locales",
                       "WorkspaceLocalizationLocale", "/localization/translations", translations);
        append_locales(result, project_root, source_overlays, "i18n/assets",
                       "WorkspaceLocalizationAssets", "/localization/assets", assets);
        if (structured_cache)
            structured_cache->fragment_validation_micros += micros_since(fragments_started);
        if (!complete || !result.diagnostics.empty())
            return result;
        const auto merged_started = Clock::now();
        Json model = policy;
        for (const auto& entry : messages.object_range())
            model.insert_or_assign(entry.key(), entry.value());
        model.insert_or_assign("usageNotes", usage);
        model.insert_or_assign("sourceMessageTracking", tracking);
        model.insert_or_assign("orphanedMessages", orphans);
        model.insert_or_assign("translations", translations);
        model.insert_or_assign("assets", assets);
        // Structured source Messages are owned by gameplay records, not the
        // split i18n/messages.yaml file. Resolve their semantic-path IDs before
        // translation checking, then discard this validation-only projection.
        const auto physical_messages = model.at("messages");
        const auto physical_ids = model.at("structuredMessageIds");
        const auto projection_started = Clock::now();
        if (!projected_sources)
            projected_sources = structured_sources(project_root, record_overlays, structured_cache,
                                                   &named_references);
        if (structured_cache)
            structured_cache->structured_projection_micros += micros_since(projection_started);
        for (const auto& [path, source_text] : *projected_sources) {
            const auto id = physical_ids.contains(path) ? physical_ids.at(path).as<std::string>()
                                                        : derived_message_id(path);
            model["structuredMessageIds"].insert_or_assign(path, id);
            if (model["messages"].contains(id))
                continue;
            model["messages"].insert_or_assign(id, generated_structured_message(source_text));
        }
        add_tracked_messages(model, project_root, record_overlays, working_sources);
        if (structured_cache) {
            ++structured_cache->localization_model_passes;
            structured_cache->merged_model_micros += micros_since(merged_started);
        }
        const auto serialization_started = Clock::now();
        const auto model_json = model.to_string();
        if (structured_cache)
            structured_cache->contract_serialization_micros += micros_since(serialization_started);
        const auto validation_started = Clock::now();
        const auto validation = validate_record("WorkspaceLocalization", model_json);
        if (structured_cache) {
            ++structured_cache->full_contract_validations;
            structured_cache->contract_validation_micros += micros_since(validation_started);
        }
        for (const auto& issue : validation.diagnostics) {
            auto diagnostic = issue;
            diagnostic.path = "/localization" + diagnostic.path;
            diagnostic.source_path = owner_for_path(diagnostic.path);
            result.diagnostics.push_back(std::move(diagnostic));
        }
        if (validation.accepted) {
            // Catalog schema validation checks key syntax, not the existence of
            // referenced named Messages. Keep owner-specific diagnostics so an
            // invalid Project remains editable without reaching runtime lowering.
            std::set<std::string> named_keys;
            for (const auto& message : model.at("messages").object_range())
                if (message.value().at("kind") == "named")
                    named_keys.insert(message.value().at("key").as<std::string>());
            for (const auto& [path, key] : named_references) {
                if (named_keys.contains(key) || is_localization_system_message_key(key))
                    continue;
                const auto collection_end = path.find('/', 1);
                const auto id_end = path.find('/', collection_end + 1);
                if (collection_end == std::string::npos || id_end == std::string::npos)
                    continue;
                const auto collection = path.substr(1, collection_end - 1);
                const auto id = path.substr(collection_end + 1, id_end - collection_end - 1);
                add(result, path, "authoring.localization.named_message_missing",
                    "Named Message '" + key +
                        "' does not exist. Create it or choose an existing key.",
                    "records/" + collection + "/" + id + ".yaml");
            }
            if (structured_cache)
                ++structured_cache->dialogue_cue_passes;
            const auto cue_started = Clock::now();
            validate_dialogue_cue_translations(result, project_root, model, record_overlays);
            if (structured_cache)
                structured_cache->cue_validation_micros += micros_since(cue_started);
        }
        result.accepted = result.diagnostics.empty();
        // Preserve the structurally validated catalog for editor-only projection
        // even when cross-record localization references are invalid. The
        // diagnostics still reject runtime/Test/export preparation; the editor
        // needs this model to open the invalid Project and repair its sources.
        if (validation.accepted) {
            auto effective = Json::parse(validation.effective_json);
            if (structured_cache && observed_revisions && result.accepted) {
                auto retained = std::make_shared<NativeLocalizationRetainedState>();
                retained->observed_revisions = *observed_revisions;
                retained->localization_overlays = source_overlays;
                retained->record_overlays = record_overlays;
                retained->source_analyses = analyzed_source_identities(working_sources);
                retained->record_identities = structured_record_identities(*structured_cache);
                retained->structured_contributions = *projected_sources;
                for (const auto& entry : physical_messages.object_range())
                    retained->physical_message_ids.insert(std::string(entry.key()));
                retained->normalized_model = effective;
                // The working compiled model excludes validation-only
                // structured contributions, whose authority is the Room YAML.
                structured_cache->retained = std::move(retained);
            }
            effective.insert_or_assign("messages", physical_messages);
            effective.insert_or_assign("structuredMessageIds", physical_ids);
            result.effective_json = effective.to_string();
            if (structured_cache && structured_cache->retained && observed_revisions) {
                if (structured_cache->retained.use_count() != 1)
                    structured_cache->retained = std::make_shared<NativeLocalizationRetainedState>(
                        *structured_cache->retained);
                structured_cache->retained->effective_json = result.effective_json;
            }
        }
    } catch (const std::exception& error) {
        add(result, "/localization", "localization.source.failure", error.what(),
            "i18n/project.yaml");
    }
    return result;
}
} // namespace noveltea::authoring
