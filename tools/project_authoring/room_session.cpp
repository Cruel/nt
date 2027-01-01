#include "room_session.hpp"
#include "speech_semantics.hpp"
#include "yaml_text_projection.hpp"
#include "diagnostic_location_index.hpp"
#include "working_diagnostic_locations.hpp"
#include "working_validation_error.hpp"
#include "validation_work_instrumentation.hpp"
#include "property_semantics.hpp"
#include "character_archetype_semantics.hpp"
#include "asset_animation_semantics.hpp"
#include "material_semantics.hpp"
#include "interactable_inventory_semantics.hpp"
#include "dialogue_scene_semantics.hpp"
#include "verb_interaction_semantics.hpp"
#include "test_semantics.hpp"
#include "localization_semantics.hpp"
#include "localization_operations.hpp"
#include "room_map_semantics_internal.hpp"

#include <jsoncons/json.hpp>
#include <jsoncons_ext/jsonpointer/jsonpointer.hpp>
#include <noveltea/core/fingerprint.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <chrono>
#include <random>
#include <set>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace noveltea::authoring {
namespace {
using Json = jsoncons::ojson;
std::string pointer_token(std::string_view token);
bool is_id(std::string_view id) noexcept;

// `speech/<audio-asset-id>` owns the Speech Sidecar of one Audio Asset.
constexpr std::string_view speech_owner_prefix = "speech/";

bool speech_owner(std::string_view owner)
{
    return owner.starts_with(speech_owner_prefix) &&
           is_id(owner.substr(speech_owner_prefix.size()));
}

std::string speech_owner_path(std::string_view owner)
{
    return speech_sidecar_path(owner.substr(speech_owner_prefix.size()));
}

// The bytes a Save writes. Working content that is not a valid sidecar yet has no such form, but
// validation still has to locate its problems.
std::string speech_working_text(std::string_view working_json, bool& valid)
{
    const auto parsed = parse_speech_sidecar(working_json);
    valid = parsed.sidecar.has_value();
    if (valid)
        return speech_sidecar_text(*parsed.sidecar);
    std::string text;
    Json::parse(working_json).dump_pretty(text);
    return text + "\n";
}

std::string read_bytes(const std::filesystem::path& path)
{
    count_validation_work<WorkCounter::FileByteReads>();
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot read Room source: " + path.string());
    const auto size = std::filesystem::file_size(path);
    if (size > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max()))
        throw std::runtime_error("Room source is too large: " + path.string());
    std::string result(static_cast<std::size_t>(size), '\0');
    if (!input.read(result.data(), static_cast<std::streamsize>(result.size())) ||
        input.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("Cannot finish reading Room source: " + path.string());
    count_validation_work<WorkCounter::FileBytesRead>(result.size());
    return result;
}

// Only admission/semantic readers consume a verified generation. Persistence,
// mutation and transaction precondition checks continue to read disk directly.
std::string admitted_bytes(const std::filesystem::path& path)
{
    if (const auto* observed = observed_project_source(path))
        return observed->bytes;
    return read_bytes(path);
}

YamlSourceResult admitted_yaml(const std::filesystem::path& path, std::string_view bytes)
{
    if (const auto* observed = observed_project_source(path);
        observed && observed->yaml && observed->bytes == bytes)
        return *observed->yaml;
    return open_yaml_source(bytes);
}

std::string review_comment(const std::string& source, std::string_view path)
{
    const auto first_comment = [&]() -> std::string {
        std::istringstream input(source);
        std::string line;
        while (std::getline(input, line)) {
            const auto hash = line.find('#');
            if (hash != std::string::npos &&
                (hash == 0 || std::isspace(static_cast<unsigned char>(line[hash - 1]))))
                return line.substr(hash);
        }
        return {};
    };
    const auto decoded = open_yaml_source(source);
    if (!decoded.accepted)
        return first_comment();
    std::size_t line = 0;
    for (const auto& location : decoded.locations)
        if (location.path == path && location.has_comment) {
            line = location.line;
            break;
        }
    std::vector<std::string> lines;
    std::istringstream stream(source);
    std::string value;
    while (std::getline(stream, value))
        lines.push_back(value);
    if (line == 0 || line > lines.size())
        return first_comment();
    std::string comments;
    if (const auto hash = lines[line - 1].find('#'); hash != std::string::npos)
        comments = lines[line - 1].substr(hash);
    for (std::size_t i = line - 1; i > 0;) {
        const auto& previous = lines[--i];
        const auto first = previous.find_first_not_of(" \t");
        if (first == std::string::npos || previous[first] != '#')
            break;
        comments = previous.substr(first) + (comments.empty() ? "" : "\n" + comments);
    }
    return comments.empty() ? first_comment() : comments;
}

bool analyzable_text_path(std::string_view path)
{
    return (path.ends_with(".lua") || path.ends_with(".rml") || path.ends_with(".rcss")) &&
           !path.starts_with(".noveltea/");
}

bool text_affects_localization(const SourceAnalysis& source)
{
    // Only managed local/plural/select calls contribute to localization
    // tracking. Text.msg references are checked by the separate text stage.
    // Incomplete analysis cannot prove that no managed call was hidden.
    return !source.complete ||
           std::any_of(source.messages.begin(), source.messages.end(),
                       [](const auto& message) { return message.kind != "named"; });
}

bool indexed_text_owner(std::string_view owner)
{
    for (const auto* family : {"scripts/", "layouts/", "rooms/", "scenes/", "dialogues/", "verbs/",
                               "interactions/", "maps/"})
        if (owner.starts_with(family))
            return true;
    return false;
}

std::optional<std::string_view> inferred_record_kind(std::string_view family)
{
    static const std::map<std::string_view, std::string_view> kinds{
        {"rooms", "room"},
        {"stages", "stage"},
        {"compositions", "composition"},
        {"motion-tracks", "motion-track"},
        {"maps", "map"},
        {"characters", "character"},
        {"archetypes", "archetype"},
        {"scripts", "script-module"},
        {"animations", "animation"},
        {"materials", "material"},
        {"interactables", "interactable"},
        {"dialogues", "dialogue"},
        {"scenes", "scene"},
        {"verbs", "verb"},
        {"interactions", "interaction"},
        {"tests", "test"},
        {"variables", "variable"},
    };
    if (const auto found = kinds.find(family); found != kinds.end())
        return found->second;
    return std::nullopt;
}

bool localization_record_owner(std::string_view owner)
{
    // Character and Interactable records contain structured TextContent but
    // do not own Lua/RML source analyses. Keep the two indexes independent.
    return indexed_text_owner(owner) || owner.starts_with("characters/") ||
           owner.starts_with("interactables/") || owner.starts_with("variables/") ||
           owner.starts_with("archetypes/");
}

// Search decoded semantic scalar values, never physical YAML substrings:
// quoted escapes, block scalars and aliases can encode a canonical ID without
// spelling its bytes in the source file.
bool references_any(const Json& value, const std::set<std::string>& ids)
{
    if (ids.empty())
        return false;
    if (value.is_string())
        return ids.contains(value.as<std::string>());
    if (value.is_array())
        return std::any_of(value.array_range().begin(), value.array_range().end(),
                           [&](const Json& member) { return references_any(member, ids); });
    if (value.is_object())
        for (const auto& field : value.object_range())
            if (ids.contains(std::string(field.key())) || references_any(field.value(), ids))
                return true;
    return false;
}

void changed_semantic_paths(const Json& before, const Json& after, const std::string& path,
                            std::set<std::string>& changed)
{
    if (before == after)
        return;
    if (before.is_object() && after.is_object()) {
        for (const auto& field : before.object_range()) {
            const auto child = path + "/" + pointer_token(field.key());
            if (!after.contains(field.key()))
                changed.insert(child);
            else
                changed_semantic_paths(field.value(), after.at(field.key()), child, changed);
        }
        for (const auto& field : after.object_range())
            if (!before.contains(field.key()))
                changed.insert(path + "/" + pointer_token(field.key()));
    } else if (before.is_array() && after.is_array()) {
        if (before.size() != after.size()) {
            changed.insert(path);
            return;
        }
        for (std::size_t i = 0; i < before.size(); ++i)
            changed_semantic_paths(before.at(i), after.at(i), path + "/" + std::to_string(i),
                                   changed);
    } else
        changed.insert(path);
}

std::set<std::string> semantic_changed_paths(const std::string& owner, const std::string& before,
                                             const std::string& after)
{
    const auto path = "/" + owner;
    if (before.empty() || after.empty())
        return before == after ? std::set<std::string>{} : std::set<std::string>{path};
    std::set<std::string> changed;
    changed_semantic_paths(Json::parse(before), Json::parse(after), path, changed);
    return changed;
}

bool record_presentation_only_change(std::string_view owner, const std::set<std::string>& changed)
{
    if (changed.empty() || (!owner.starts_with("rooms/") && !owner.starts_with("maps/")))
        return false;
    // Room/Map presentation changes affect their own diagnostics, localized
    // text, and serialized working values, but not the reference-dependent
    // *semantics* of another record. In particular, a broad explicit-ref edge
    // to /data must not turn /data/displayName into a transitive graph change.
    // The Project's independent text/localization and resource stages still
    // run when those inputs change.
    const auto root = "/" + std::string(owner);
    const auto under = [](std::string_view child, std::string_view parent) {
        return child == parent || (child.size() > parent.size() && child.starts_with(parent) &&
                                   child[parent.size()] == '/');
    };
    for (const auto& path : changed)
        if (!under(path, root + "/label") && !under(path, root + "/description") &&
            !under(path, root + "/data/displayName") && !under(path, root + "/data/description"))
            return false;
    return true;
}

bool overlapping_semantic_paths(std::string_view changed, std::string_view consumed)
{
    const auto ancestor = [](std::string_view path, std::string_view other) {
        return other == path ||
               (other.size() > path.size() && other.starts_with(path) && other[path.size()] == '/');
    };
    return ancestor(changed, consumed) || ancestor(consumed, changed);
}

std::optional<Json> decoded_record(const std::filesystem::path& path)
{
    const auto opened = open_yaml_source(read_bytes(path));
    if (!opened.accepted)
        return std::nullopt;
    return Json::parse(opened.source_json);
}

void collect_inline_lua(const Json& value, const std::string& pointer,
                        std::map<std::string, std::string>& sources)
{
    if (value.is_array()) {
        for (std::size_t index = 0; index < value.size(); ++index)
            collect_inline_lua(value.at(index), pointer + "/" + std::to_string(index), sources);
        return;
    }
    if (!value.is_object())
        return;
    const auto is = [&](std::string_view key, std::string_view expected) {
        return value.contains(key) && value.at(key).is_string() && value.at(key) == expected;
    };
    // These are the authored execution surfaces registered by the TS source
    // registry. Do not analyze incidental strings or non-Lua inline content.
    if ((is("kind", "lua-expression") || is("kind", "lua-predicate") ||
         is("kind", "run-lua-effect") || is("kind", "run-lua") || is("type", "run-lua")) &&
        value.contains("source") && value.at("source").is_string())
        sources.emplace(pointer + "/source", value.at("source").as<std::string>());
    for (const auto& entry : value.object_range())
        collect_inline_lua(entry.value(), pointer + "/" + pointer_token(entry.key()), sources);
}

std::string source_diagnostic_owner(std::string_view path, std::string_view owner = {})
{
    if (owner.starts_with("scripts/"))
        return "/" + pointer_token(owner.substr(0, 7)) + "/" + pointer_token(owner.substr(8)) +
               "/data/source/path";
    if (owner.starts_with("layouts/")) {
        const auto id = owner.substr(8);
        const auto stem = "records/layouts/" + std::string(id) + "/layout.";
        if (path.starts_with(stem)) {
            const auto channel = path.substr(stem.size());
            if (channel == "lua" || channel == "rml" || channel == "rcss")
                return "/layouts/" + pointer_token(id) + "/data/" + std::string(channel) +
                       "/sourceText";
        }
        // Asset-backed RML/RCSS has a source Asset selector, not a
        // Layout-local companion or a script dependency.
        if (path.starts_with("assets/") && (path.ends_with(".rml") || path.ends_with(".rcss")))
            return "/layouts/" + pointer_token(id) + "/data/" +
                   (path.ends_with(".rml") ? "rml" : "rcss") + "/sourceAsset/$ref";
        return "/layouts/" + pointer_token(id) + "/data/dependencies/scripts";
    }
    const auto name = std::string(path);
    if (name.starts_with("records/layouts/")) {
        const auto rest = name.substr(sizeof("records/layouts/") - 1);
        const auto split = rest.find('/');
        if (split != std::string::npos && rest.substr(split + 1).starts_with("layout.")) {
            const auto suffix = rest.substr(split + sizeof("/layout.") - 1);
            if (suffix == "rml" || suffix == "rcss" || suffix == "lua")
                return "/layouts/" + pointer_token(rest.substr(0, split)) + "/data/" + suffix +
                       "/sourceText";
        }
    }
    if (name.starts_with("scripts/") && name.ends_with(".lua")) {
        const auto id =
            name.substr(sizeof("scripts/") - 1, name.size() - (sizeof("scripts/") - 1) - 4);
        return "/scripts/" + pointer_token(id) + "/data/source/path";
    }
    return "/sources/" + pointer_token(path);
}

} // namespace

SourceRevisionAlgorithm source_revision_algorithm(std::string_view revision) noexcept
{
    if (revision == "absent")
        return SourceRevisionAlgorithm::Absent;
    const auto valid_hex = [](std::string_view value) {
        return std::all_of(value.begin(), value.end(),
                           [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
    };
    if (revision.starts_with("xxh3-128:") && revision.size() == 41 && valid_hex(revision.substr(9)))
        return SourceRevisionAlgorithm::Xxh3_128;
    return SourceRevisionAlgorithm::Invalid;
}

std::string source_revision_for(std::string_view bytes, SourceRevisionAlgorithm algorithm)
{
    switch (algorithm) {
    case SourceRevisionAlgorithm::Xxh3_128:
        count_validation_work<WorkCounter::ContentHashes>();
        count_validation_work<WorkCounter::ContentBytesHashed>(bytes.size());
        return noveltea::core::xxh3_128_revision(bytes);
    case SourceRevisionAlgorithm::Absent:
    case SourceRevisionAlgorithm::Invalid:
        throw std::invalid_argument("Cannot hash an absent or invalid source revision.");
    }
    throw std::invalid_argument("Unknown source revision algorithm.");
}

bool source_revision_matches(std::string_view bytes, std::string_view revision)
{
    const auto algorithm = source_revision_algorithm(revision);
    return algorithm != SourceRevisionAlgorithm::Absent &&
           algorithm != SourceRevisionAlgorithm::Invalid &&
           source_revision_for(bytes, algorithm) == revision;
}

std::string exact_source_revision(std::string_view source)
{
    return source_revision_for(source, SourceRevisionAlgorithm::Xxh3_128);
}

namespace {

std::string source_revision_or_absent(const std::filesystem::path& path)
{
    if (!std::filesystem::exists(path) && !std::filesystem::is_symlink(path))
        return "absent";
    return exact_source_revision(read_bytes(path));
}

std::string parse_pointer_token(std::string_view token)
{
    std::string decoded;
    for (std::size_t i = 0; i < token.size(); ++i) {
        if (token[i] == '~') {
            if (++i == token.size() || (token[i] != '0' && token[i] != '1'))
                throw std::runtime_error("Invalid RFC 6901 escape in Room patch.");
            decoded += token[i] == '0' ? '~' : '/';
        } else {
            decoded += token[i];
        }
    }
    return decoded;
}

void check_pointer(std::string_view pointer)
{
    if (pointer.empty() || pointer[0] != '/')
        throw std::runtime_error("A Room patch requires a non-root JSON Pointer.");
    for (std::size_t start = 1; start <= pointer.size();) {
        const auto end = pointer.find('/', start);
        parse_pointer_token(
            pointer.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos)
            break;
        start = end + 1;
    }
}

std::string pointer_token(std::string_view token);

std::string resolve_id_pointer(const Json& document, std::string_view path)
{
    check_pointer(path);
    const Json* current = &document;
    std::string resolved;
    for (std::size_t start = 1; start <= path.size();) {
        const auto end = path.find('/', start);
        const auto raw = path.substr(start, end == std::string_view::npos ? end : end - start);
        auto token = parse_pointer_token(raw);
        if (current && current->is_array() && token.starts_with('@')) {
            const auto id = token.substr(1);
            std::optional<std::size_t> index;
            for (std::size_t i = 0; i < current->size(); ++i) {
                const auto& entry = current->at(i);
                if (entry.is_object() && entry.contains("id") && entry.at("id") == id) {
                    if (index)
                        throw std::runtime_error("Ambiguous ID-keyed JSON Pointer: " + id);
                    index = i;
                }
            }
            if (!index)
                throw std::runtime_error("Missing ID-keyed JSON Pointer target: " + id);
            token = std::to_string(*index);
        }
        resolved += "/" + pointer_token(token);
        try {
            current = &jsoncons::jsonpointer::get(document,
                                                  jsoncons::jsonpointer::json_pointer(resolved));
        } catch (...) {
            current = nullptr;
        }
        if (end == std::string_view::npos)
            break;
        start = end + 1;
    }
    return resolved;
}

void apply_patch(Json& value, const RoomPatch& patch)
{
    check_pointer(patch.path);
    const jsoncons::jsonpointer::json_pointer pointer(patch.path);
    const auto last_slash = patch.path.rfind('/');
    const auto parent = jsoncons::jsonpointer::json_pointer(patch.path.substr(0, last_slash));
    const auto key = parse_pointer_token(patch.path.substr(last_slash + 1));
    const auto& container = jsoncons::jsonpointer::get(value, parent);
    if (patch.operation == RoomPatch::Operation::Add && container.is_object() &&
        container.contains(key))
        throw std::runtime_error("Object key already exists for add operation.");
    if (patch.operation == RoomPatch::Operation::Remove) {
        if (!patch.value_json.empty())
            throw std::runtime_error("Remove must not include a value.");
        jsoncons::jsonpointer::remove(value, pointer);
    } else {
        if (patch.value_json.empty())
            throw std::runtime_error("Add/replace requires a JSON value.");
        const auto replacement = Json::parse(patch.value_json);
        if (patch.operation == RoomPatch::Operation::Add)
            jsoncons::jsonpointer::add(value, pointer, replacement);
        else
            jsoncons::jsonpointer::replace(value, pointer, replacement);
    }
}

void diagnostic_delta(RoomSessionResult& result, const RoomSessionSnapshot& prior)
{
    const auto& next = result.snapshot.diagnostics;
    if (prior.diagnostics == next)
        return;
    // Exact multiset differences, retaining the publication order of each
    // side. The previous nested identity scans were quadratic and ignored
    // severity and physical provenance changes.
    const auto key = [](const Diagnostic& issue) {
        return std::tuple{std::string_view(issue.path),
                          std::string_view(issue.code),
                          std::string_view(issue.message),
                          std::string_view(issue.severity),
                          std::string_view(issue.source_path),
                          issue.line,
                          issue.column};
    };
    const auto difference = [&](const auto& from, const auto& against, auto& output) {
        std::map<decltype(key(Diagnostic{})), std::size_t> counts;
        for (const auto& issue : against)
            ++counts[key(issue)];
        for (const auto& issue : from) {
            const auto found = counts.find(key(issue));
            if (found != counts.end() && found->second)
                --found->second;
            else
                output.push_back(issue);
        }
    };
    difference(next, prior.diagnostics, result.diagnostics_added);
    difference(prior.diagnostics, next, result.diagnostics_removed);
}

std::string pointer_token(std::string_view token)
{
    std::string escaped;
    for (char c : token) {
        if (c == '~')
            escaped += "~0";
        else if (c == '/')
            escaped += "~1";
        else
            escaped += c;
    }
    return escaped;
}

void source_diff(const Json* before, const Json* after, const std::string& pointer,
                 const std::vector<RoomPatch>& patches, std::vector<YamlValueEdit>& edits)
{
    if (before && after && *before == *after)
        return;
    // Inserting children into a compact '{}' flow mapping is deliberately
    // rejected by the YAML writer. Replace that empty mapping at its owned
    // path instead, without rewriting any sibling YAML entries.
    if (before && after && before->is_object() && after->is_object() &&
        (pointer.empty() || !before->empty())) {
        for (const auto& member : before->object_range()) {
            const auto child = pointer + "/" + pointer_token(member.key());
            source_diff(&member.value(),
                        after->contains(member.key()) ? &after->at(member.key()) : nullptr, child,
                        patches, edits);
        }
        for (const auto& member : after->object_range())
            if (!before->contains(member.key()))
                source_diff(nullptr, &member.value(), pointer + "/" + pointer_token(member.key()),
                            patches, edits);
        return;
    }
    if (before && after && before->is_array() && after->is_array() &&
        before->size() == after->size()) {
        for (std::size_t i = 0; i < before->size(); ++i)
            source_diff(&before->at(i), &after->at(i), pointer + "/" + std::to_string(i), patches,
                        edits);
        return;
    }
    // For a pure insertion retain the source-backed entries and their comments.
    // Only edit the sequence as a whole when its existing order cannot be retained.
    if (before && after && before->is_array() && after->is_array() && !before->empty() &&
        before->size() < after->size()) {
        std::vector<std::size_t> inserted;
        std::size_t prior = 0;
        for (std::size_t i = 0; i < after->size(); ++i) {
            if (prior < before->size() && before->at(prior) == after->at(i))
                ++prior;
            else
                inserted.push_back(i);
        }
        if (prior == before->size()) {
            for (const auto i : inserted)
                source_diff(nullptr, &after->at(i), pointer + "/" + std::to_string(i), patches,
                            edits);
            return;
        }
    }
    if (pointer.empty())
        throw std::runtime_error("Cannot replace the Room document root.");
    YamlValueEdit edit{pointer, after ? after->to_string() : ""};
    edit.operation = !before  ? YamlEditOperation::Add
                     : !after ? YamlEditOperation::Remove
                              : YamlEditOperation::Replace;
    for (auto it = patches.rbegin(); it != patches.rend(); ++it)
        if (it->path == pointer) {
            edit.comments = it->comments;
            break;
        }
    edits.push_back(std::move(edit));
}

std::optional<Json> at_pointer(const Json& value, std::string_view pointer)
{
    try {
        return Json(
            jsoncons::jsonpointer::get(value, jsoncons::jsonpointer::json_pointer(pointer)));
    } catch (...) {
        return std::nullopt;
    }
}

bool normalized_text_value(const Json& value)
{
    if (!value.is_object() || value.size() != 2 || !value.contains("markup") ||
        !value.contains("source"))
        return false;
    const auto& source = value.at("source");
    return source.is_object() && source.contains("kind") &&
           (source.at("kind") == "inline" || source.at("kind") == "localized" ||
            source.at("kind") == "lua-expression");
}

// A broad editor Replace contains an effective value, including schema defaults
// that are omitted from authored YAML. Retain the existing source representation
// of every effectively unchanged field instead of manufacturing those defaults.
// This is deliberately not used for an explicit Add/Remove or a scalar Replace:
// those operations express source-field intent, including an explicit default.
std::optional<Json> preserve_authored_effective_fields(const Json* authored, const Json* effective,
                                                       const Json& replacement,
                                                       const Json* baseline_authored = nullptr,
                                                       const Json* baseline_effective = nullptr)
{
    if (effective && *effective == replacement)
        return authored ? std::optional<Json>(*authored) : std::nullopt;
    if (!effective)
        return replacement;
    // A TextContent field is one atomic physical value, not a collection of
    // independently omittable normalized children.
    if (normalized_text_value(*effective) && normalized_text_value(replacement)) {
        if (!baseline_authored && baseline_effective && *baseline_effective == replacement)
            return std::nullopt;
        return replacement;
    }

    if (effective->is_object() && replacement.is_object()) {
        Json projected = authored && authored->is_object() ? *authored : Json::object();
        if (authored && !authored->is_object())
            return replacement;
        if (authored && authored->is_object()) {
            for (const auto& field : authored->object_range())
                if (!replacement.contains(field.key()))
                    projected.erase(field.key());
        }
        for (const auto& field : replacement.object_range()) {
            const auto* prior_effective =
                effective->contains(field.key()) ? &effective->at(field.key()) : nullptr;
            const auto* prior_authored =
                authored && authored->is_object() && authored->contains(field.key())
                    ? &authored->at(field.key())
                    : nullptr;
            const auto* baseline_field = baseline_authored && baseline_authored->is_object() &&
                                                 baseline_authored->contains(field.key())
                                             ? &baseline_authored->at(field.key())
                                             : nullptr;
            const auto* effective_baseline_field = baseline_effective &&
                                                           baseline_effective->is_object() &&
                                                           baseline_effective->contains(field.key())
                                                       ? &baseline_effective->at(field.key())
                                                       : nullptr;
            const auto value =
                preserve_authored_effective_fields(prior_authored, prior_effective, field.value(),
                                                   baseline_field, effective_baseline_field);
            if (value)
                projected.insert_or_assign(field.key(), *value);
            else
                projected.erase(field.key());
        }
        return projected.empty() && !authored ? std::nullopt : std::optional<Json>(projected);
    }

    if (effective->is_array() && replacement.is_array() && authored && authored->is_array()) {
        const auto entry_id = [](const Json& entry) -> std::optional<std::string> {
            if (entry.is_object() && entry.contains("id") && entry.at("id").is_string())
                return entry.at("id").as<std::string>();
            return std::nullopt;
        };
        std::map<std::string, std::size_t> positions;
        bool keyed = effective->size() == authored->size();
        for (std::size_t i = 0; keyed && i < effective->size(); ++i) {
            const auto id = entry_id(effective->at(i));
            keyed = id && id == entry_id(authored->at(i)) && positions.emplace(*id, i).second;
        }
        if (keyed) {
            std::set<std::string> new_ids;
            for (const auto& entry : replacement.array_range()) {
                const auto id = entry_id(entry);
                if (!id || !new_ids.insert(*id).second) {
                    keyed = false;
                    break;
                }
            }
        }
        std::map<std::string, std::size_t> baseline_positions;
        if (baseline_authored && baseline_effective && baseline_authored->is_array() &&
            baseline_effective->is_array() &&
            baseline_authored->size() == baseline_effective->size()) {
            for (std::size_t i = 0; i < baseline_authored->size(); ++i) {
                const auto id = entry_id(baseline_authored->at(i));
                if (!id || id != entry_id(baseline_effective->at(i)) ||
                    !baseline_positions.emplace(*id, i).second) {
                    baseline_positions.clear();
                    break;
                }
            }
        }
        Json projected = Json::array();
        for (std::size_t i = 0; i < replacement.size(); ++i) {
            const Json* prior_effective = nullptr;
            const Json* prior_authored = nullptr;
            if (keyed) {
                const auto id = entry_id(replacement.at(i));
                if (const auto old = positions.find(*id); old != positions.end()) {
                    prior_effective = &effective->at(old->second);
                    prior_authored = &authored->at(old->second);
                }
            } else if (replacement.size() == effective->size() &&
                       authored->size() == effective->size()) {
                const auto old_id = entry_id(effective->at(i));
                const auto new_id = entry_id(replacement.at(i));
                if (!old_id || !new_id || old_id == new_id) {
                    prior_effective = &effective->at(i);
                    prior_authored = &authored->at(i);
                }
            }
            const auto id = entry_id(replacement.at(i));
            // Undoing removal of an existing ID must restore its authored
            // presence from the saved baseline. Otherwise reintroducing the
            // same normalized item would materialize all its implicit fields.
            if (!prior_authored && !prior_effective && id && baseline_authored &&
                baseline_effective) {
                if (const auto old = baseline_positions.find(*id);
                    old != baseline_positions.end()) {
                    prior_authored = &baseline_authored->at(old->second);
                    prior_effective = &baseline_effective->at(old->second);
                }
            }
            const auto value = preserve_authored_effective_fields(prior_authored, prior_effective,
                                                                  replacement.at(i));
            if (value)
                projected.push_back(*value);
            else
                projected.push_back(replacement.at(i));
        }
        return projected;
    }
    return replacement;
}

void json_delta(const Json* base, const Json* next, const std::string& path,
                std::vector<RoomPatch>& result)
{
    if (base && next && *base == *next)
        return;
    if (base && next && base->is_object() && next->is_object()) {
        for (const auto& item : base->object_range()) {
            const auto child = path + "/" + pointer_token(item.key());
            json_delta(&item.value(), next->contains(item.key()) ? &next->at(item.key()) : nullptr,
                       child, result);
        }
        for (const auto& item : next->object_range())
            if (!base->contains(item.key()))
                json_delta(nullptr, &item.value(), path + "/" + pointer_token(item.key()), result);
        return;
    }
    if (path.empty())
        throw std::runtime_error("Cannot replace the Project source root.");
    RoomPatch patch;
    patch.operation = !base   ? RoomPatch::Operation::Add
                      : !next ? RoomPatch::Operation::Remove
                              : RoomPatch::Operation::Replace;
    patch.path = path;
    patch.value_json = next ? next->to_string() : "";
    result.push_back(std::move(patch));
}

// Only for an already source-projected effective Replace: traverse stable
// array members instead of replacing the whole collection when their order
// and identities did not change. Structural insert/delete/reorder still uses
// one atomic array replacement, with each old item's authored shape retained.
void projected_authored_delta(const Json* base, const Json* next, const std::string& path,
                              std::vector<RoomPatch>& result)
{
    if (base && next && *base == *next)
        return;
    if (base && next && normalized_text_value(*base) && normalized_text_value(*next) &&
        base->at("source").at("kind") != next->at("source").at("kind")) {
        // Switching a discriminated TextContent variant is atomic, even
        // when the editor sent a broad effective record replacement.
        result.push_back({RoomPatch::Operation::Replace, path, next->to_string()});
        return;
    }
    if (base && next && base->is_object() && next->is_object()) {
        for (const auto& field : base->object_range()) {
            const auto child = path + "/" + pointer_token(field.key());
            projected_authored_delta(&field.value(),
                                     next->contains(field.key()) ? &next->at(field.key()) : nullptr,
                                     child, result);
        }
        for (const auto& field : next->object_range())
            if (!base->contains(field.key()))
                projected_authored_delta(nullptr, &field.value(),
                                         path + "/" + pointer_token(field.key()), result);
        return;
    }
    if (base && next && base->is_array() && next->is_array() && base->size() == next->size()) {
        bool same_order = true;
        for (std::size_t i = 0; i < base->size(); ++i) {
            const auto& old_item = base->at(i);
            const auto& new_item = next->at(i);
            if (old_item.is_object() && new_item.is_object() && old_item.contains("id") &&
                new_item.contains("id") && old_item.at("id") != new_item.at("id")) {
                same_order = false;
                break;
            }
        }
        if (same_order) {
            for (std::size_t i = 0; i < base->size(); ++i)
                projected_authored_delta(&base->at(i), &next->at(i), path + "/" + std::to_string(i),
                                         result);
            return;
        }
    }
    json_delta(base, next, path, result);
}

// Editor patches target an effective record: a container supplied by schema
// defaults can be absent from its sparse YAML source. Materialize only the
// missing container shells needed to reach an Add target. Never copy unrelated
// normalized defaults into the authored source, and fail closed when the
// requested parent is not a known implicit object or array.
void materialize_implicit_parents(Json& working, const Json& effective, const RoomPatch& operation,
                                  std::vector<RoomPatch>& resolved,
                                  bool copy_default_parent = false)
{
    const auto parent_end = operation.path.rfind('/');
    for (std::size_t end = operation.path.find('/', 1);
         end != std::string::npos && end <= parent_end; end = operation.path.find('/', end + 1)) {
        const auto path = operation.path.substr(0, end);
        if (at_pointer(working, path))
            continue;
        const auto normalized = at_pointer(effective, path);
        if (!normalized || (!normalized->is_array() && !normalized->is_object()))
            throw std::runtime_error("Normalized Add parent is not an implicit container.");
        // The required source discriminator and markup form one YAML value.
        // Creating only shells would leave an omitted default text unencodable.
        const bool text = normalized_text_value(*normalized);
        RoomPatch create{RoomPatch::Operation::Add, path,
                         (text || copy_default_parent) ? normalized->to_string()
                         : normalized->is_array()      ? "[]"
                                                       : "{}",
                         operation.comments};
        apply_patch(working, create);
        resolved.push_back(std::move(create));
    }
}

// recordMetadata is a dynamic map, so its new collection/record keys do not
// appear in the normalized baseline. Create only the explicitly addressed
// mapping shells; other editor containers must be proven schema defaults.
void materialize_editor_metadata_parents(Json& working, const RoomPatch& operation,
                                         std::vector<RoomPatch>& resolved)
{
    constexpr std::string_view prefix = "/recordMetadata/";
    if (!operation.path.starts_with(prefix))
        return;
    auto next_slash = operation.path.find('/', prefix.size());
    if (next_slash == std::string::npos)
        return;
    for (int level = 0; level < 2 && next_slash != std::string::npos; ++level) {
        const auto path = operation.path.substr(0, next_slash);
        if (!at_pointer(working, path)) {
            RoomPatch create{RoomPatch::Operation::Add, path, "{}", operation.comments};
            apply_patch(working, create);
            resolved.push_back(std::move(create));
        }
        next_slash = operation.path.find('/', next_slash + 1);
    }
}

// When an inverse removes the last element of a defaulted collection, return
// to the original omission instead of leaving a new explicit empty YAML key.
void omit_restored_default_parents(Json& working, const Json& baseline_source,
                                   const Json& baseline_effective, std::string_view operation_path)
{
    std::vector<std::string> ancestors;
    for (std::size_t end = operation_path.find('/', 1); end != std::string_view::npos;
         end = operation_path.find('/', end + 1)) {
        ancestors.emplace_back(operation_path.substr(0, end));
        // Text is a single source value. Its required children cannot be
        // omitted separately when undo restores an implicit text default.
        if (!at_pointer(baseline_source, ancestors.back())) {
            const auto owner = at_pointer(baseline_effective, ancestors.back());
            if (owner && normalized_text_value(*owner))
                break;
        }
    }
    for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it) {
        if (at_pointer(baseline_source, *it))
            continue;
        const auto effective = at_pointer(baseline_effective, *it);
        const auto current = at_pointer(working, *it);
        if (!effective || !current)
            continue;
        // Generated defaults have canonical sorted keys, whereas expansion
        // preserves the logical source/markup insertion order. Ordered JSON
        // equality must not turn a semantically restored TextContent default
        // into an explicitly authored YAML value merely due to key order.
        const bool restored_text = normalized_text_value(*effective) &&
                                   normalized_text_value(*current) &&
                                   jsoncons::json::parse(effective->to_string()) ==
                                       jsoncons::json::parse(current->to_string());
        if (*effective == *current || restored_text)
            jsoncons::jsonpointer::remove(working, jsoncons::jsonpointer::json_pointer(*it));
    }
}

void omit_empty_editor_metadata_parents(Json& working, const Json& baseline_source,
                                        std::string_view operation_path)
{
    constexpr std::string_view prefix = "/recordMetadata/";
    if (!operation_path.starts_with(prefix))
        return;
    std::vector<std::string> ancestors;
    for (auto end = operation_path.find('/', prefix.size()); end != std::string_view::npos;
         end = operation_path.find('/', end + 1))
        ancestors.emplace_back(operation_path.substr(0, end));
    for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it) {
        const auto current = at_pointer(working, *it);
        if (!at_pointer(baseline_source, *it) && current && current->empty() &&
            (current->is_object() || (it->ends_with("/tags") && current->is_array())))
            jsoncons::jsonpointer::remove(working, jsoncons::jsonpointer::json_pointer(*it));
    }
}

bool paths_overlap(std::string_view a, std::string_view b)
{
    return a == b || (a.size() > b.size() && a.starts_with(b) && a[b.size()] == '/') ||
           (b.size() > a.size() && b.starts_with(a) && b[a.size()] == '/');
}

// Source-space selection: never replace an entire shared physical source just
// because one logical save unit owns a descendant of a compact '{}' mapping.
void select_path(Json& destination, const Json& desired, std::string_view path)
{
    check_pointer(path);
    const auto last = path.rfind('/');
    const auto parent_path = path.substr(0, last);
    const auto key = parse_pointer_token(path.substr(last + 1));
    const auto value = at_pointer(desired, path);
    Json* parent = &destination;
    for (std::size_t start = 1; start < parent_path.size();) {
        const auto slash = parent_path.find('/', start);
        const auto token = parse_pointer_token(
            parent_path.substr(start, slash == std::string_view::npos ? slash : slash - start));
        if (!parent->is_object())
            throw std::runtime_error("Logical Save path traverses a non-object source.");
        if (!parent->contains(token) && !value)
            return;
        if (!parent->contains(token))
            parent->insert_or_assign(token, Json::object());
        parent = &parent->at(token);
        if (slash == std::string_view::npos)
            break;
        start = slash + 1;
    }
    if (!parent->is_object())
        throw std::runtime_error("Logical Save path parent is not a mapping.");
    if (value)
        parent->insert_or_assign(key, *value);
    else if (parent->contains(key))
        parent->erase(key);
}

bool is_id(std::string_view id) noexcept
{
    const auto is_lower_alnum = [](char c) noexcept {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (id.empty() || id[0] < 'a' || id[0] > 'z')
        return false;
    bool prev_hyphen = false;
    for (std::size_t i = 1; i < id.size(); ++i) {
        if (id[i] == '-') {
            if (prev_hyphen)
                return false;
            prev_hyphen = true;
        } else if (is_lower_alnum(id[i])) {
            prev_hyphen = false;
        } else {
            return false;
        }
    }
    return !prev_hyphen;
}

bool tracked_fragment(std::string_view name)
{
    static const std::set<std::string> fixed{
        "typography.yaml",       "project.yaml",       "traits.yaml",
        "editor.yaml",           "i18n/project.yaml",  "i18n/messages.yaml",
        "i18n/usage-notes.yaml", "i18n/tracking.yaml", "i18n/orphans.yaml"};
    if (fixed.contains(std::string(name)))
        return true;
    for (const auto prefix :
         {std::string_view{"i18n/locales/"}, std::string_view{"i18n/assets/"}}) {
        if (name.starts_with(prefix)) {
            const auto leaf = name.substr(prefix.size());
            return leaf.size() > 5 && leaf.ends_with(".yaml") &&
                   leaf.find('/') == std::string_view::npos;
        }
    }
    return false;
}

struct LocalizationPatchTarget {
    std::string owner;
    std::string relative_path;
};

std::optional<LocalizationPatchTarget> localization_patch_target(std::string_view path)
{
    if (!path.starts_with("/localization/"))
        return std::nullopt;
    const auto tail = path.substr(sizeof("/localization/") - 1);
    const auto slash = tail.find('/');
    const auto field = tail.substr(0, slash);
    const auto suffix = slash == std::string_view::npos ? std::string_view{} : tail.substr(slash);
    if (field == "messages" || field == "structuredMessageIds")
        return LocalizationPatchTarget{"i18n/messages.yaml", "/" + std::string(tail)};
    if (field == "usageNotes" || field == "sourceMessageTracking" || field == "orphanedMessages") {
        return LocalizationPatchTarget{field == "usageNotes"              ? "i18n/usage-notes.yaml"
                                       : field == "sourceMessageTracking" ? "i18n/tracking.yaml"
                                                                          : "i18n/orphans.yaml",
                                       suffix.empty() ? "/" : std::string(suffix)};
    }
    if (field == "translations" || field == "assets") {
        if (suffix.empty())
            return std::nullopt;
        const auto end = suffix.find('/', 1);
        const auto locale =
            end == std::string_view::npos ? suffix.substr(1) : suffix.substr(1, end - 1);
        if (!is_canonical_localization_locale(locale))
            return std::nullopt;
        return LocalizationPatchTarget{
            "i18n/" + std::string(field == "translations" ? "locales" : "assets") + "/" +
                std::string(locale) + ".yaml",
            end == std::string_view::npos ? "/" : std::string(suffix.substr(end))};
    }
    if (field == "sourceLocale" || field == "sourceLocaleLock" || field == "defaultLocale" ||
        field == "locales" || field == "audioLocales")
        return LocalizationPatchTarget{"i18n/project.yaml", "/" + std::string(tail)};
    return std::nullopt;
}

std::optional<std::vector<ProjectFile>> inventory_project(const std::filesystem::path& root,
                                                          const Json& manifest, std::string& error,
                                                          bool validation_only = false,
                                                          bool repairable_records = false)
{
    static const std::set<std::string> collections{
        "animations",    "archetypes",   "assets",       "characters",   "dialogues",
        "interactables", "interactions", "layouts",      "maps",         "materials",
        "rooms",         "scenes",       "scripts",      "tests",        "variables",
        "verbs",         "stages",       "compositions", "motion-tracks"};
    static const std::set<std::string> retired{
        "project.json",       "traits.json",           "editor.json",        "i18n/project.json",
        "i18n/messages.json", "i18n/usage-notes.json", "i18n/tracking.json", "i18n/orphans.json"};
    const auto canonical_root = std::filesystem::canonical(root);
    std::set<std::string> referenced_sources;
    if (manifest.contains("settings") && manifest.at("settings").is_object()) {
        const auto& settings = manifest.at("settings");
        if (settings.contains("distributionNotices") &&
            settings.at("distributionNotices").is_array()) {
            for (const auto& notice : settings.at("distributionNotices").array_range())
                if (notice.is_object() && notice.contains("path") && notice.at("path").is_string())
                    referenced_sources.insert(notice.at("path").as<std::string>());
        }
    }
    for (const auto* required :
         {"project.yaml", "traits.yaml", "editor.yaml", "i18n/project.yaml", "i18n/messages.yaml",
          "i18n/usage-notes.yaml", "i18n/tracking.yaml", "i18n/orphans.yaml"})
        if (!std::filesystem::is_regular_file(root / required) && !validation_only)
            throw std::runtime_error("Required Project source is absent: " + std::string(required));

    std::vector<ProjectFile> files;
    std::vector<std::filesystem::path> active_directories{canonical_root};
    std::filesystem::recursive_directory_iterator it(
        root, std::filesystem::directory_options::follow_directory_symlink),
        end;
    for (; it != end; ++it) {
        const auto relative = it->path().lexically_relative(root).generic_string();
        const auto first = relative.substr(0, relative.find('/'));
        // Don't descend into unrelated machine state or Git/build caches; these are not authoring.
        if (first == ".git" || first == "node_modules" || first == "build" || first == ".cache") {
            if (it->is_directory())
                it.disable_recursion_pending();
            files.push_back({relative, ProjectFileKind::IgnoredState});
            continue;
        }
        if (it->is_symlink()) {
            // A source path must not escape the admitted canonical Project root, even via symlinks.
            const auto target = std::filesystem::weakly_canonical(it->path());
            const auto subpath = target.lexically_relative(canonical_root);
            if (subpath.empty() || subpath == ".." || *subpath.begin() == "..") {
                // An escaped authored source is an invalid Project, not an
                // exceptional worker failure. Return through the session's
                // ordinary admission error channel even on macOS, where
                // throwing across the resident worker boundary can terminate
                // the process before a public diagnostic is emitted.
                error = "Project source escapes root: " + relative;
                return std::nullopt;
            }
        }
        if (it->is_directory()) {
            const auto canonical_directory = std::filesystem::canonical(it->path());
            const auto ancestor_count = static_cast<std::size_t>(it.depth()) + 1;
            if (std::find(active_directories.begin(),
                          active_directories.begin() + static_cast<std::ptrdiff_t>(ancestor_count),
                          canonical_directory) !=
                active_directories.begin() + static_cast<std::ptrdiff_t>(ancestor_count))
                throw std::runtime_error("Project source directory symlink cycle: " + relative);
            active_directories.resize(ancestor_count + 1);
            active_directories[ancestor_count] = canonical_directory;
            if (relative.starts_with("records/") && relative.find('/', 8) == std::string::npos &&
                !collections.contains(relative.substr(8)))
                throw std::runtime_error("Unknown record collection: " + relative);
            if (it->path().parent_path().lexically_relative(root) == "records/layouts" &&
                (!is_id(it->path().filename().string()) ||
                 (!std::filesystem::is_regular_file(it->path() / "layout.yaml") &&
                  !std::filesystem::is_empty(it->path()))))
                throw std::runtime_error("Layout requires canonical layout.yaml: " + relative);
            const auto parent = it->path().parent_path().lexically_relative(root).generic_string();
            if (relative.starts_with("records/") && parent != "records" &&
                parent != "records/layouts")
                throw std::runtime_error("Nested record directories are not canonical: " +
                                         relative);
            continue;
        }
        if (!it->is_regular_file())
            throw std::runtime_error("Non-regular Project source: " + relative);
        if (retired.contains(relative) ||
            (relative.starts_with("records/") && relative.ends_with(".json")))
            throw std::runtime_error("Retired Project source format: " + relative);
        if (relative.starts_with(".noveltea/") || relative.starts_with("workflows/")) {
            files.push_back({relative, ProjectFileKind::IgnoredState});
            continue;
        }
        if (tracked_fragment(relative)) {
            if (!validation_only) {
                const auto opened = open_yaml_source(read_bytes(it->path()));
                if (!opened.accepted) {
                    error = "Invalid tracked YAML " + relative + ": " + opened.error;
                    return std::nullopt;
                }
                if (!Json::parse(opened.source_json).is_object()) {
                    error = "Tracked Project YAML must be an object: " + relative;
                    return std::nullopt;
                }
            }
            files.push_back({relative, ProjectFileKind::TrackedSource});
        } else if (relative.starts_with("records/")) {
            const auto parts = std::filesystem::path(relative);
            auto component = parts.begin();
            ++component; // records/
            if (component == parts.end() || !collections.contains(component->string()))
                throw std::runtime_error("Unknown record collection: " + relative);
            const auto collection = component->string();
            ++component;
            if (component == parts.end())
                throw std::runtime_error("Invalid record path: " + relative);
            if (collection != "layouts") {
                const auto leaf = component->string();
                ++component;
                if (component != parts.end() || !relative.ends_with(".yaml") ||
                    !is_id(leaf.substr(0, leaf.size() - 5)))
                    throw std::runtime_error("Noncanonical record path: " + relative);
                const auto decoded = open_yaml_source(read_bytes(it->path()));
                if (!decoded.accepted && (validation_only || repairable_records)) {
                    files.push_back({relative, ProjectFileKind::TrackedSource});
                    continue;
                }
                if (!decoded.accepted) {
                    // A malformed sibling must reject full Project admission,
                    // but a CLI scoped read can still open its own valid
                    // record. Never throw across the macOS ScriptC boundary.
                    error = "Invalid record YAML: " + relative + ": " + decoded.error;
                    return std::nullopt;
                }
                const auto value = Json::parse(decoded.source_json);
                if (!value.is_object() || !value.contains("id") || !value.at("id").is_string() ||
                    value.at("id") != leaf.substr(0, leaf.size() - 5)) {
                    if (validation_only || repairable_records) {
                        files.push_back({relative, ProjectFileKind::TrackedSource});
                        continue;
                    }
                    error = "Record ID does not match filename: " + relative;
                    return std::nullopt;
                }
                if (collection == "assets" && value.contains("data") &&
                    value.at("data").is_object()) {
                    const auto& data = value.at("data");
                    if (data.contains("source") && data.at("source").is_object() &&
                        data.at("source").contains("path") &&
                        data.at("source").at("path").is_string())
                        referenced_sources.insert(data.at("source").at("path").as<std::string>());
                    if (data.contains("attachments") && data.at("attachments").is_array())
                        for (const auto& attachment : data.at("attachments").array_range())
                            if (attachment.is_object() && attachment.contains("path") &&
                                attachment.at("path").is_string())
                                referenced_sources.insert(attachment.at("path").as<std::string>());
                }
                files.push_back({relative, ProjectFileKind::TrackedSource});
            } else {
                const auto id = component->string();
                ++component;
                if (!is_id(id) || component == parts.end())
                    throw std::runtime_error("Invalid Layout source: " + relative);
                const auto leaf = component->string();
                ++component;
                if (component != parts.end() || (leaf != "layout.yaml" && leaf != "layout.rml" &&
                                                 leaf != "layout.rcss" && leaf != "layout.lua"))
                    throw std::runtime_error("Invalid Layout companion path: " + relative);
                if (leaf == "layout.yaml") {
                    const auto decoded = open_yaml_source(read_bytes(it->path()));
                    if (validation_only || repairable_records) {
                        files.push_back({relative, ProjectFileKind::TrackedSource});
                        continue;
                    }
                    if (!decoded.accepted) {
                        error = "Invalid record YAML: " + relative + ": " + decoded.error;
                        return std::nullopt;
                    }
                    const auto layout = Json::parse(decoded.source_json);
                    if (!layout.is_object() || !layout.contains("id") ||
                        !layout.at("id").is_string() || layout.at("id") != id)
                        throw std::runtime_error("Layout ID does not match directory: " + relative);
                    if (!layout.contains("data") || !layout.at("data").is_object())
                        throw std::runtime_error("Layout metadata requires data: " + relative);
                    for (const auto* channel : {"rml", "rcss", "lua"}) {
                        const auto& data = layout.at("data");
                        if (!data.contains(channel) || !data.at(channel).is_object() ||
                            !data.at(channel).contains("sourceMode") ||
                            !data.at(channel).at("sourceMode").is_string())
                            throw std::runtime_error("Layout source selector is malformed: " +
                                                     relative);
                        const auto mode = data.at(channel).at("sourceMode").as<std::string>();
                        const auto& selector = data.at(channel);
                        const bool file_mode = mode == "file";
                        const bool asset_mode =
                            mode == "asset" && std::string_view(channel) != "lua";
                        const bool none_mode = mode == "none" && std::string_view(channel) == "lua";
                        if ((!file_mode && !asset_mode && !none_mode) ||
                            selector.size() != (asset_mode ? 2u : 1u) ||
                            (asset_mode && !selector.contains("sourceAsset")))
                            throw std::runtime_error("Unsupported Layout selector shape: " +
                                                     relative + ": data." + channel);
                        const auto companion =
                            it->path().parent_path() / (std::string("layout.") + channel);
                        if (file_mode != std::filesystem::is_regular_file(companion))
                            throw std::runtime_error(
                                "Layout companion and source selector disagree: " +
                                companion.string());
                        if (!file_mode && std::filesystem::exists(companion))
                            throw std::runtime_error("Orphan Layout companion source: " +
                                                     companion.string());
                    }
                }
                files.push_back({relative, ProjectFileKind::TrackedSource});
            }
        } else if (relative.starts_with("scripts/") || relative.starts_with("shaders/") ||
                   relative.starts_with("assets/") || !speech_sidecar_asset(relative).empty()) {
            files.push_back({relative, ProjectFileKind::ProjectSource});
        } else {
            files.push_back({relative, ProjectFileKind::UntrackedFile});
        }
    }
    for (auto& file : files)
        if (file.kind == ProjectFileKind::UntrackedFile && referenced_sources.contains(file.path))
            file.kind = ProjectFileKind::ProjectSource;
    std::sort(files.begin(), files.end(),
              [](const auto& a, const auto& b) { return a.path < b.path; });
    return files;
}
} // namespace

RoomSession::RoomSession(std::filesystem::path path, std::string room_id, std::string source,
                         std::string source_json)
    : path_(std::move(path)), room_id_(std::move(room_id)), disk_source_(std::move(source)),
      disk_revision_(exact_source_revision(disk_source_)), disk_json_(source_json),
      working_json_(std::move(source_json))
{
}

std::unique_ptr<RoomSession> RoomSession::open(const std::filesystem::path& project_root,
                                               std::string room_id, std::string& error)
{
    try {
        // Never permit a Room ID to escape the Project Workspace record directory.
        if (room_id.empty() || room_id == "." || room_id == ".." ||
            room_id.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
                std::string::npos)
            return (error = "Invalid Room ID.", nullptr);
        const auto path = project_root / "records" / "rooms" / (room_id + ".yaml");
        auto source = admitted_bytes(path);
        const auto opened = admitted_yaml(path, source);
        if (!opened.accepted)
            return (error = "Invalid Room YAML: " + opened.error, nullptr);
        const auto value = Json::parse(opened.source_json);
        if (!value.is_object() || !value.contains("id") || !value.at("id").is_string() ||
            value.at("id").as<std::string>() != room_id)
            return (error = "Room source ID must match its filename.", nullptr);
        error.clear();
        return std::unique_ptr<RoomSession>(
            new RoomSession(path, std::move(room_id), std::move(source), opened.source_json));
    } catch (const std::exception& e) {
        error = e.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession> RoomSession::open_map(const std::filesystem::path& project_root,
                                                   std::string map_id, std::string& error)
{
    try {
        if (!is_id(map_id))
            throw std::runtime_error("Invalid Map ID.");
        const auto path = project_root / "records" / "maps" / (map_id + ".yaml");
        auto source = admitted_bytes(path);
        const auto opened = admitted_yaml(path, source);
        if (!opened.accepted)
            throw std::runtime_error("Invalid Map YAML: " + opened.error);
        const auto value = Json::parse(opened.source_json);
        if (!value.is_object() || !value.contains("id") || !value.at("id").is_string() ||
            value.at("id").as<std::string>() != map_id)
            throw std::runtime_error("Map source ID must match its filename.");
        auto result = std::unique_ptr<RoomSession>(
            new RoomSession(path, std::move(map_id), std::move(source), opened.source_json));
        result->is_map_ = true;
        result->record_family_ = "maps";
        error.clear();
        return result;
    } catch (const std::exception& e) {
        error = e.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession> RoomSession::open_record(const std::filesystem::path& project_root,
                                                      std::string family, std::string id,
                                                      std::string& error)
{
    if (family == "rooms")
        return open(project_root, std::move(id), error);
    if (family == "maps")
        return open_map(project_root, std::move(id), error);
    try {
        if (!is_id(id) || !record_contracts().contains(family))
            throw std::runtime_error("Invalid native record owner.");
        const auto path = family == "layouts"
                              ? project_root / "records" / family / id / "layout.yaml"
                              : project_root / "records" / family / (id + ".yaml");
        auto source = admitted_bytes(path);
        const auto opened = admitted_yaml(path, source);
        if (!opened.accepted)
            throw std::runtime_error("Invalid record YAML: " + opened.error);
        const auto value = Json::parse(opened.source_json);
        if (!value.is_object() || !value.contains("id") || value.at("id") != id)
            throw std::runtime_error("Record ID must match its source filename.");
        auto record = std::unique_ptr<RoomSession>(
            new RoomSession(path, std::move(id), std::move(source), opened.source_json));
        record->record_family_ = family;
        record->validation_contract_ = record_contracts().at(family);
        error.clear();
        return record;
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession>
RoomSession::stage_new_record(const std::filesystem::path& project_root, std::string family,
                              std::string id, std::string source_json, std::string& error,
                              std::map<std::string, std::string> layout_companions)
{
    try {
        if (!is_id(id) || !record_contracts().contains(family))
            throw std::runtime_error("Invalid new record owner.");
        const auto path = family == "layouts"
                              ? project_root / "records" / family / id / "layout.yaml"
                              : project_root / "records" / family / (id + ".yaml");
        if (std::filesystem::exists(path) || std::filesystem::is_symlink(path))
            throw std::runtime_error("Record source already exists: " + family + "/" + id);
        auto value = Json::parse(source_json);
        if (!value.is_object() || !value.contains("id") || value.at("id") != id)
            throw std::runtime_error("New record ID must match its source filename.");
        const auto logical_value = value;
        bool converted_effective_record = false;
        // Generic Project patches carry the editor's effective record. Physical
        // workspace YAML omits inferred kinds and stores inline Layout text in
        // companion files. Convert only at this new-owner boundary; the writer
        // must never persist the editor-only representation as source YAML.
        if (value.contains("data") && value.at("data").is_object()) {
            auto& data = value.at("data");
            if (family == "layouts") {
                for (const char* channel : {"rml", "rcss", "lua"}) {
                    if (!data.contains(channel) || !data.at(channel).is_object())
                        continue;
                    const auto selector = data.at(channel);
                    if (!selector.contains("sourceMode") || selector.at("sourceMode") != "inline")
                        continue;
                    const auto content = selector.at("sourceText").as<std::string>();
                    const bool none = std::string_view(channel) == "lua" && content.empty();
                    if (auto existing = layout_companions.find(channel);
                        existing != layout_companions.end()) {
                        if (none || existing->second != content)
                            throw std::runtime_error(
                                "New Layout has conflicting inline and file source.");
                    } else if (!none) {
                        layout_companions.emplace(channel, content);
                    }
                    converted_effective_record = true;
                    Json physical = Json::object();
                    physical["sourceMode"] = none ? "none" : "file";
                    data.insert_or_assign(channel, std::move(physical));
                }
            } else if (data.contains("kind") && family != "assets") {
                data.erase("kind");
                if (family == "rooms") {
                    // The equality proof below rejects any non-default
                    // compatibility data removed from an effective record.
                    for (const auto* field :
                         {"background", "presentationSpace", "anchors", "overlays", "cast",
                          "interactables", "fallbackInteractablePlacementId", "props",
                          "environments", "placements", "hotspots"})
                        data.erase(field);
                }
                converted_effective_record = true;
            }
        }
        value = Json::parse(
            compact_yaml_references(record_contracts().at(family), value.to_string(), family));
        const bool narrative = family == "dialogues" || family == "scenes";
        if (converted_effective_record && narrative)
            value = Json::parse(compact_new_yaml_defaults(record_contracts().at(family), family,
                                                          value.to_string(), "{}"));
        auto result = std::unique_ptr<RoomSession>(new RoomSession(path, id, "", "{}"));
        result->disk_revision_ = "absent";
        result->working_json_ = value.to_string();
        result->record_family_ = family;
        result->layout_companion_sources_ = std::move(layout_companions);
        result->is_map_ = family == "maps";
        if (family != "rooms" && family != "maps")
            result->validation_contract_ = record_contracts().at(family);
        const auto staged_snapshot = result->snapshot();
        if (converted_effective_record && staged_snapshot.valid &&
            jsoncons::json::parse(staged_snapshot.normalized_json) !=
                jsoncons::json::parse(narrative ? normalize_effective_source_defaults(
                                                      record_contracts().at(family), family,
                                                      logical_value.to_string())
                                                : logical_value.to_string()))
            throw std::runtime_error("New record source projection changes the requested value.");
        // Asset imports stage metadata before their source bytes are
        // published. This one attributable missing-file diagnostic is an
        // admissible dirty intermediate state; save_owners independently
        // requires a matching hash-verified native publication to commit it.
        const bool pending_asset_source =
            family == "assets" && !staged_snapshot.valid &&
            std::any_of(staged_snapshot.diagnostics.begin(), staged_snapshot.diagnostics.end(),
                        [](const auto& diagnostic) {
                            return diagnostic.severity == "error" &&
                                   diagnostic.code == "asset.source.missing";
                        }) &&
            std::all_of(staged_snapshot.diagnostics.begin(), staged_snapshot.diagnostics.end(),
                        [](const auto& diagnostic) {
                            return diagnostic.severity != "error" ||
                                   diagnostic.code == "asset.source.missing";
                        });
        if (!staged_snapshot.valid && !pending_asset_source) {
            std::string detail;
            for (const auto& diagnostic : staged_snapshot.diagnostics) {
                if (diagnostic.severity != "error")
                    continue;
                if (!detail.empty())
                    detail += "; ";
                detail += diagnostic.path + ": " + diagnostic.message;
                if (detail.size() > 800)
                    break;
            }
            throw std::runtime_error("Invalid new record source: " + family + "/" + id +
                                     (detail.empty() ? "" : " (" + detail + ")"));
        }
        error.clear();
        return result;
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession>
RoomSession::open_project_source(const std::filesystem::path& project_root, std::string& error,
                                 bool validation_only, bool repairable_records)
{
    try {
        auto path = project_root / "project.yaml";
        auto source = admitted_bytes(path);
        const auto opened = admitted_yaml(path, source);
        // A malformed source is an expected admission rejection, not an
        // exceptional runtime condition. In particular, macOS CLI builds
        // must not unwind a C++ exception across the native ScriptC boundary.
        if (!opened.accepted) {
            error = "Invalid Project manifest YAML: " + opened.error;
            return nullptr;
        }
        const auto validation =
            validate_yaml_source("WorkspaceManifest", opened.source_json, "project.yaml");
        if (!validation.accepted) {
            error = "Project manifest invalid: " +
                    (validation.diagnostics.empty() ? std::string("unknown error")
                                                    : validation.diagnostics.front().path + " " +
                                                          validation.diagnostics.front().message);
            return nullptr;
        }
        auto inventory = inventory_project(project_root, Json::parse(validation.effective_json),
                                           error, validation_only, repairable_records);
        if (!inventory)
            return nullptr;
        auto result = std::unique_ptr<RoomSession>(
            new RoomSession(path, "", std::move(source), opened.source_json));
        result->is_project_ = true;
        result->file_inventory_ = std::move(*inventory);
        error.clear();
        return result;
    } catch (const std::exception& e) {
        error = e.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession>
RoomSession::open_editor_source(const std::filesystem::path& project_root, std::string& error)
{
    try {
        const auto path = project_root / "editor.yaml";
        auto source = admitted_bytes(path);
        const auto opened = admitted_yaml(path, source);
        if (!opened.accepted)
            throw std::runtime_error("Invalid tracked editor YAML: " + opened.error);
        if (!validate_record("WorkspaceTrackedEditor", opened.source_json).accepted)
            throw std::runtime_error("Invalid tracked editor metadata.");
        auto result = std::unique_ptr<RoomSession>(
            new RoomSession(path, "", std::move(source), opened.source_json));
        result->is_editor_ = true;
        error.clear();
        return result;
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession>
RoomSession::open_traits_source(const std::filesystem::path& project_root, std::string& error)
{
    try {
        const auto path = project_root / "traits.yaml";
        auto source = admitted_bytes(path);
        const auto opened = admitted_yaml(path, source);
        if (!opened.accepted)
            throw std::runtime_error("Invalid Traits YAML: " + opened.error);
        const auto validation = validate_record("WorkspaceTraitDeclarations", opened.source_json);
        if (!validation.accepted)
            throw std::runtime_error("Invalid Traits declarations: " +
                                     (validation.diagnostics.empty()
                                          ? std::string("unknown error")
                                          : validation.diagnostics.front().path + " " +
                                                validation.diagnostics.front().message));
        auto result = std::unique_ptr<RoomSession>(
            new RoomSession(path, "", std::move(source), opened.source_json));
        result->is_traits_ = true;
        result->validation_contract_ = "WorkspaceTraitDeclarations";
        error.clear();
        return result;
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession>
RoomSession::open_typography_source(const std::filesystem::path& project_root, std::string& error)
{
    try {
        const auto path = project_root / "typography.yaml";
        auto bytes = admitted_bytes(path);
        const auto opened = admitted_yaml(path, bytes);
        if (!opened.accepted)
            throw std::runtime_error("Invalid Typography YAML: " + opened.error);
        auto result = std::unique_ptr<RoomSession>(
            new RoomSession(path, "", std::move(bytes), opened.source_json));
        result->is_typography_ = true;
        result->validation_contract_ = "WorkspaceTypography";
        error.clear();
        return result;
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession>
RoomSession::stage_new_typography_source(const std::filesystem::path& project_root)
{
    auto result = std::unique_ptr<RoomSession>(
        new RoomSession(project_root / "typography.yaml", "", "", "{}"));
    result->disk_revision_ = "absent";
    result->is_typography_ = true;
    result->validation_contract_ = "WorkspaceTypography";
    return result;
}

std::unique_ptr<RoomSession>
RoomSession::open_localization_source(const std::filesystem::path& project_root,
                                      std::string_view relative_path, std::string& error)
{
    try {
        if (!relative_path.starts_with("i18n/") || !tracked_fragment(relative_path))
            throw std::runtime_error("Invalid localization source owner.");
        const auto name = std::string(relative_path);
        const auto dynamic = name.starts_with("i18n/locales/") || name.starts_with("i18n/assets/");
        if (dynamic && !is_canonical_localization_locale(std::string_view(name).substr(
                           name.find_last_of('/') + 1, name.size() - name.find_last_of('/') - 6)))
            throw std::runtime_error("Invalid localization chunk locale.");
        const auto contract = name == "i18n/project.yaml"       ? "WorkspaceLocalizationPolicy"
                              : name == "i18n/messages.yaml"    ? "WorkspaceLocalizationMessages"
                              : name == "i18n/usage-notes.yaml" ? "WorkspaceLocalizationUsageNotes"
                              : name == "i18n/tracking.yaml"    ? "WorkspaceLocalizationTracking"
                              : name == "i18n/orphans.yaml"     ? "WorkspaceLocalizationOrphans"
                              : name.starts_with("i18n/locales/") ? "WorkspaceLocalizationLocale"
                                                                  : "WorkspaceLocalizationAssets";
        const auto path = project_root / name;
        auto bytes = admitted_bytes(path);
        const auto opened = admitted_yaml(path, bytes);
        if (!opened.accepted)
            throw std::runtime_error("Invalid localization YAML: " + opened.error);
        auto result = std::unique_ptr<RoomSession>(
            new RoomSession(path, "", std::move(bytes), opened.source_json));
        result->is_localization_ = true;
        result->validation_contract_ = contract;
        if (!result->snapshot().valid)
            throw std::runtime_error("Invalid localization source: " + name);
        error.clear();
        return result;
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession>
RoomSession::stage_new_localization_source(const std::filesystem::path& project_root,
                                           std::string_view relative_path)
{
    if ((!relative_path.starts_with("i18n/locales/") &&
         !relative_path.starts_with("i18n/assets/")) ||
        !tracked_fragment(relative_path))
        throw std::runtime_error("Invalid new localization source owner.");
    const auto name = std::string(relative_path);
    const auto leaf = std::string_view(name).substr(name.find_last_of('/') + 1);
    if (!is_canonical_localization_locale(leaf.substr(0, leaf.size() - 5)))
        throw std::runtime_error("Invalid new localization chunk locale.");
    auto result = std::unique_ptr<RoomSession>(new RoomSession(project_root / name, "", "", "{}"));
    result->disk_revision_ = "absent";
    result->is_localization_ = true;
    result->validation_contract_ = name.starts_with("i18n/locales/")
                                       ? "WorkspaceLocalizationLocale"
                                       : "WorkspaceLocalizationAssets";
    return result;
}

std::unique_ptr<ProjectSession> ProjectSession::open(const std::filesystem::path& root,
                                                     std::string& error)
{
    return open_impl(root, error, false);
}

std::unique_ptr<ProjectSession> ProjectSession::open_editor(const std::filesystem::path& root,
                                                            std::string& error)
{
    return open_impl(root, error, false, true);
}

// Read-only validation of an inadmissible manifest. Mutable Project sessions
// still require an entirely valid manifest and must never use this fallback.
static std::vector<Diagnostic> invalid_manifest_diagnostics(const std::filesystem::path& root)
{
    const auto bytes = read_bytes(root / "project.yaml");
    const auto source = open_yaml_source(bytes);
    if (!source.accepted) {
        Diagnostic issue{"/", "source.project", "Invalid Project manifest YAML: " + source.error};
        issue.source_path = "project.yaml";
        if (source.error_offset) {
            const auto offset = std::min(*source.error_offset, bytes.size());
            issue.line = 1;
            issue.column = 1;
            for (std::size_t i = 0; i < offset; ++i) {
                if (bytes[i] == '\n') {
                    ++*issue.line;
                    issue.column = 1;
                } else
                    ++*issue.column;
            }
        } else {
            // libfyaml does not expose a mark for some unterminated streams.
            // Point to the last non-blank source line rather than leaving an
            // unactionable project-root diagnostic with no source coordinates.
            std::size_t line = 1;
            std::size_t last_nonblank = 1;
            bool content = false;
            for (const char c : bytes) {
                if (c == '\n') {
                    if (content)
                        last_nonblank = line;
                    ++line;
                    content = false;
                } else if (c != '\r' && c != ' ' && c != '\t') {
                    content = true;
                }
            }
            issue.line = content ? line : last_nonblank;
            issue.column = 1;
        }
        return {std::move(issue)};
    }
    const auto semantic =
        validate_yaml_source("WorkspaceManifest", source.source_json, "project.yaml");
    if (semantic.accepted)
        return {};
    auto issues = semantic.diagnostics;
    if (issues.empty())
        issues.push_back({"/", "source.project", "Invalid Project manifest schema."});
    for (auto& issue : issues)
        issue.source_path = "project.yaml";
    return issues;
}

std::optional<RoomSessionSnapshot>
ProjectSession::validate_cold_project(const std::filesystem::path& root, std::string& error)
{
    auto project = open_impl(root, error, true);
    if (!project) {
        try {
            RoomSessionSnapshot invalid;
            invalid.diagnostics = invalid_manifest_diagnostics(root);
            if (!invalid.diagnostics.empty()) {
                invalid.valid = false;
                error.clear();
                return invalid;
            }
        } catch (const std::exception&) {
            // Missing/unreadable manifest or source authority is still a
            // transport/admission failure, not a fabricated parsed result.
        }
        return std::nullopt;
    }
    return project->validate_project();
}

std::unique_ptr<ProjectSession> ProjectSession::open_impl(const std::filesystem::path& root,
                                                          std::string& error, bool validation_only,
                                                          bool repairable_records)
{
    auto decoded = std::make_shared<YamlDecodeCache>();
    ScopedYamlDecodeCache decoding(*decoded);
    auto source =
        RoomSession::open_project_source(root, error, validation_only, repairable_records);
    if (!source)
        return nullptr;
    try {
        auto authority = std::make_unique<SourceAuthority>(root);
        if (!authority->initialize(error, validation_only || repairable_records))
            return nullptr;
        ScopedVerifiedProjectSources observed(*authority);
        auto traits = RoomSession::open_traits_source(root, error);
        if (!traits && !validation_only)
            return nullptr;
        if (!RoomSession::open_editor_source(root, error) && !validation_only)
            return nullptr;
        // Check tracked source validity at Project admission, but keep their
        // working sessions lazy: opening a Project must not publish untouched
        // owners or change the worker's initial record-snapshot contract.
        auto project = std::unique_ptr<ProjectSession>(
            new ProjectSession(std::move(source), std::move(authority), root,
                               traits ? traits->snapshot().normalized_json : std::string{}));
        project->yaml_decode_cache_ = std::move(decoded);
        for (const auto& file : project->file_inventory()) {
            if (!(analyzable_text_path(file.path) ||
                  (file.path.starts_with("shaders/") && file.path.ends_with(".sc"))) ||
                (file.kind != ProjectFileKind::ProjectSource &&
                 !(file.kind == ProjectFileKind::TrackedSource &&
                   file.path.starts_with("records/layouts/"))))
                continue;
            project->text_source_paths_.insert(file.path);
            if (const auto* source = project->source_authority_->verified_source(file.path))
                project->text_disk_revisions_.emplace(file.path, source->revision);
            else
                project->text_disk_revisions_.emplace(
                    file.path, exact_source_revision(read_bytes(root / file.path)));
        }
        for (const auto& file : project->file_inventory()) {
            if (file.kind != ProjectFileKind::TrackedSource || !file.path.ends_with(".yaml") ||
                (!file.path.starts_with("records/scripts/") &&
                 !file.path.starts_with("records/layouts/") &&
                 !file.path.starts_with("records/rooms/") &&
                 !file.path.starts_with("records/scenes/") &&
                 !file.path.starts_with("records/dialogues/") &&
                 !file.path.starts_with("records/verbs/") &&
                 !file.path.starts_with("records/interactions/") &&
                 !file.path.starts_with("records/maps/")))
                continue;
            const auto* observed_source = project->source_authority_->verified_source(file.path);
            const auto parsed = observed_source && observed_source->yaml
                                    ? *observed_source->yaml
                                    : open_yaml_source(read_bytes(root / file.path));
            if (!parsed.accepted)
                continue;
            const auto source = Json::parse(parsed.source_json);
            if (source.is_object() && source.contains("id") && source.at("id").is_string()) {
                const auto suffix = file.path.substr(sizeof("records/") - 1);
                const auto slash = suffix.find('/');
                if (slash == std::string::npos)
                    continue;
                project->index_text_owner(suffix.substr(0, slash + 1) +
                                              source.at("id").as<std::string>(),
                                          parsed.source_json);
            }
        }
        project->localization_cache_ = validate_project_localization(root);
        if (project->localization_cache_->accepted) {
            const auto effective = Json::parse(project->localization_cache_->effective_json);
            if (!effective.at("sourceLocaleLock").is_null())
                project->localization_source_lock_ =
                    effective.at("sourceLocaleLock").as<std::string>();
        }
        error.clear();
        // The editor (including focused render preparation) imports saved
        // evidence read-only. Only the saved CLI owners elect a ledger writer.
        project->clean_cache_write_allowed_ = !repairable_records;
        if (project->clean_cache_write_allowed_)
            project->initialize_cache_lease();
        return project;
    } catch (const std::exception& e) {
        error = e.what();
        return nullptr;
    }
}

std::unique_ptr<ProjectSession> ProjectSession::fork_working_validation()
{
    auto authority = source_authority_->fork_for_validation();
    if (!authority)
        return nullptr;
    // Do not copy deferred hydration closures: they capture the live owner.
    // A fork can rebuild their optional evidence without acquiring a lease.
    auto fork = std::unique_ptr<ProjectSession>(
        new ProjectSession(source_->clone(), std::move(authority), root_, traits_baseline_json_));
    fork->clean_cache_write_allowed_ = false;
    fork->yaml_decode_cache_ = std::make_shared<YamlDecodeCache>();
    for (const auto& [owner, record] : records_)
        fork->records_.emplace(owner, record->clone());
    for (const auto& [owner, record] : deleted_records_)
        fork->deleted_records_.emplace(owner, record->clone());
    for (const auto& [owner, record] : validation_records_)
        fork->validation_records_.emplace(owner, record->clone());
    fork->editor_source_observation_ = editor_source_observation_;
    fork->traits_baseline_json_ = traits_baseline_json_;
    fork->validation_source_revisions_ = validation_source_revisions_;
    fork->validation_pending_source_revisions_ = validation_pending_source_revisions_;
    fork->validation_pending_asset_owners_ = validation_pending_asset_owners_;
    fork->validation_pending_uncertain_ = validation_pending_uncertain_;
    fork->validation_shader_overlays_ = validation_shader_overlays_;
    fork->validation_text_source_overlays_ = validation_text_source_overlays_;
    fork->validation_source_errors_ = validation_source_errors_;
    fork->validation_source_paths_ = validation_source_paths_;
    fork->validation_snapshot_ = validation_snapshot_;
    fork->validation_generation_ = validation_generation_;
    fork->validation_work_ = validation_work_;
    fork->validation_contributions_ = validation_contributions_;
    fork->validation_global_contribution_ = validation_global_contribution_;
    fork->validation_source_locations_ = validation_source_locations_;
    fork->validation_normalized_records_ = validation_normalized_records_;
    fork->validation_reference_consumers_ = validation_reference_consumers_;
    fork->validation_invalidated_owners_ = validation_invalidated_owners_;
    fork->complete_project_pending_owners_ = complete_project_pending_owners_;
    fork->validation_spatial_contributions_ = validation_spatial_contributions_;
    fork->validation_spatial_cursor_settings_ = validation_spatial_cursor_settings_;
    fork->shader_overlays_ = shader_overlays_;
    fork->text_source_overlays_ = text_source_overlays_;
    fork->text_overlay_disk_revisions_ = text_overlay_disk_revisions_;
    fork->inline_text_sources_ = inline_text_sources_;
    fork->inline_source_diagnostic_paths_ = inline_source_diagnostic_paths_;
    fork->text_source_paths_ = text_source_paths_;
    fork->text_disk_revisions_ = text_disk_revisions_;
    fork->text_source_owners_ = text_source_owners_;
    fork->asset_text_consumers_ = asset_text_consumers_;
    fork->indexed_text_sources_ = indexed_text_sources_;
    fork->graph_text_owner_inputs_ = graph_text_owner_inputs_;
    fork->graph_pending_text_paths_ = graph_pending_text_paths_;
    fork->graph_pending_source_revisions_ = graph_pending_source_revisions_;
    fork->graph_pending_asset_owners_ = graph_pending_asset_owners_;
    fork->indexed_asset_sources_ = indexed_asset_sources_;
    fork->layout_declared_scripts_ = layout_declared_scripts_;
    fork->text_analysis_cache_ = text_analysis_cache_;
    fork->localization_inline_analysis_cache_ = localization_inline_analysis_cache_;
    fork->localization_record_cache_ = localization_record_cache_;
    fork->localization_record_cache_hits_ = localization_record_cache_hits_;
    fork->localization_source_paths_cache_ = localization_source_paths_cache_;
    fork->localization_source_path_cache_hits_ = localization_source_path_cache_hits_;
    fork->material_compiler_results_ = material_compiler_results_;
    fork->working_revision_ = working_revision_;
    fork->interaction_resolver_cache_ = interaction_resolver_cache_;
    fork->interaction_resolver_revision_ = interaction_resolver_revision_;
    fork->interaction_resolver_owner_count_ = interaction_resolver_owner_count_;
    fork->interaction_sources_ = interaction_sources_;
    fork->test_sources_ = test_sources_;
    fork->interaction_resolver_sources_ = interaction_resolver_sources_;
    fork->localization_cache_ = localization_cache_;
    fork->localization_content_generation_ = localization_content_generation_;
    fork->localization_structured_sources_ = localization_structured_sources_;
    fork->localization_source_lock_ = localization_source_lock_;
    fork->exact_asset_proofs_ = exact_asset_proofs_;
    if (pending_clean_hydration_) {
        fork->validation_snapshot_.reset();
        fork->validation_source_revisions_.clear();
        fork->validation_records_.clear();
        fork->validation_contributions_.clear();
        fork->validation_normalized_records_.clear();
        fork->validation_reference_consumers_.clear();
        fork->validation_global_contribution_.reset();
        fork->validation_spatial_contributions_.clear();
    }
    if (!source_authority_->fence(false))
        return nullptr;
    return fork;
}

bool ProjectSession::adopt_working_validation(ProjectSession& fork)
{
    // The detached result is never publication authority. Both observers
    // must still prove the original generation and the working revision.
    if (fork.root_ != root_ || fork.working_revision_ != working_revision_ ||
        !fork.source_authority_->fence(false) || !source_authority_->fence(false) ||
        source_authority_->watch_epoch() != fork.source_authority_->watch_epoch() ||
        source_authority_->revision_generation() != fork.source_authority_->revision_generation() ||
        source_authority_->scoped_revisions() != fork.source_authority_->scoped_revisions())
        return false;
    pending_clean_hydration_ = {};
    pending_clean_resident_json_.clear();
    validation_records_ = std::move(fork.validation_records_);
    validation_source_revisions_ = std::move(fork.validation_source_revisions_);
    validation_pending_source_revisions_ = std::move(fork.validation_pending_source_revisions_);
    validation_pending_asset_owners_ = std::move(fork.validation_pending_asset_owners_);
    validation_pending_uncertain_ = std::move(fork.validation_pending_uncertain_);
    validation_shader_overlays_ = std::move(fork.validation_shader_overlays_);
    validation_text_source_overlays_ = std::move(fork.validation_text_source_overlays_);
    validation_source_errors_ = std::move(fork.validation_source_errors_);
    validation_source_paths_ = std::move(fork.validation_source_paths_);
    validation_snapshot_ = std::move(fork.validation_snapshot_);
    validation_generation_ = std::move(fork.validation_generation_);
    validation_work_ = std::move(fork.validation_work_);
    validation_contributions_ = std::move(fork.validation_contributions_);
    validation_global_contribution_ = std::move(fork.validation_global_contribution_);
    validation_source_locations_ = std::move(fork.validation_source_locations_);
    validation_normalized_records_ = std::move(fork.validation_normalized_records_);
    validation_reference_consumers_ = std::move(fork.validation_reference_consumers_);
    validation_invalidated_owners_ = std::move(fork.validation_invalidated_owners_);
    complete_project_pending_owners_ = std::move(fork.complete_project_pending_owners_);
    validation_spatial_contributions_ = std::move(fork.validation_spatial_contributions_);
    validation_spatial_cursor_settings_ = std::move(fork.validation_spatial_cursor_settings_);
    localization_cache_ = std::move(fork.localization_cache_);
    localization_content_generation_ = fork.localization_content_generation_;
    localization_structured_sources_ = std::move(fork.localization_structured_sources_);
    text_analysis_cache_ = std::move(fork.text_analysis_cache_);
    localization_inline_analysis_cache_ = std::move(fork.localization_inline_analysis_cache_);
    localization_record_cache_ = std::move(fork.localization_record_cache_);
    localization_record_cache_hits_ = std::move(fork.localization_record_cache_hits_);
    localization_source_paths_cache_ = std::move(fork.localization_source_paths_cache_);
    localization_source_path_cache_hits_ = std::move(fork.localization_source_path_cache_hits_);
    interaction_resolver_cache_ = std::move(fork.interaction_resolver_cache_);
    interaction_resolver_revision_ = std::move(fork.interaction_resolver_revision_);
    interaction_resolver_owner_count_ = std::move(fork.interaction_resolver_owner_count_);
    interaction_sources_ = std::move(fork.interaction_sources_);
    test_sources_ = std::move(fork.test_sources_);
    interaction_resolver_sources_ = std::move(fork.interaction_resolver_sources_);
    inline_text_sources_ = std::move(fork.inline_text_sources_);
    inline_source_diagnostic_paths_ = std::move(fork.inline_source_diagnostic_paths_);
    text_source_paths_ = std::move(fork.text_source_paths_);
    text_disk_revisions_ = std::move(fork.text_disk_revisions_);
    text_source_owners_ = std::move(fork.text_source_owners_);
    asset_text_consumers_ = std::move(fork.asset_text_consumers_);
    indexed_text_sources_ = std::move(fork.indexed_text_sources_);
    graph_text_owner_inputs_ = std::move(fork.graph_text_owner_inputs_);
    graph_pending_text_paths_.merge(fork.graph_pending_text_paths_);
    graph_pending_source_revisions_.merge(fork.graph_pending_source_revisions_);
    graph_pending_asset_owners_.merge(fork.graph_pending_asset_owners_);
    traits_baseline_json_ = std::move(fork.traits_baseline_json_);
    localization_source_lock_ = std::move(fork.localization_source_lock_);
    indexed_asset_sources_ = std::move(fork.indexed_asset_sources_);
    layout_declared_scripts_ = std::move(fork.layout_declared_scripts_);
    exact_asset_proofs_ = std::move(fork.exact_asset_proofs_);
    // Assembly and graph caches are independently owned by the live session.
    // Their next read consumes the same pending validation owner changes.
    return true;
}

RoomSessionSnapshot ProjectSession::validate_working_project()
{
    if (!validation_snapshot_ && !validation_pending_uncertain_ &&
        validation_pending_source_revisions_.empty()) {
        if (auto hydrated = try_hydrate_working_from_clean_cache())
            return *hydrated;
    }
#ifdef __linux__
    // Fence without revoking coverage on pending hints (such as our own Save
    // acknowledgment): a pending path takes the scoped observe_sources() path
    // inside validate_project() instead of blowing away the watcher epoch.
    const bool fenced =
        source_authority_->verified_revisions_view() && source_authority_->fence(false);
    return validate_project(fenced, true);
#else
    return validate_project();
#endif
}

std::unique_ptr<RoomSession>
RoomSession::open_speech_source(const std::filesystem::path& project_root, std::string audio_asset,
                                std::string& error)
{
    try {
        if (!is_id(audio_asset))
            throw std::runtime_error("Invalid Speech Sidecar owner.");
        const auto path = project_root / speech_sidecar_path(audio_asset);
        auto bytes = admitted_bytes(path);
        std::string source_json;
        try {
            source_json = Json::parse(bytes).to_string();
        } catch (const std::exception& exception) {
            throw std::runtime_error("Invalid Speech Sidecar JSON: " +
                                     std::string(exception.what()));
        }
        if (!source_json.starts_with('{'))
            throw std::runtime_error("A Speech Sidecar must be a JSON object.");
        auto result = std::unique_ptr<RoomSession>(new RoomSession(
            path, std::move(audio_asset), std::move(bytes), std::move(source_json)));
        result->is_speech_ = true;
        result->record_family_ = "speech";
        error.clear();
        return result;
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
}

std::unique_ptr<RoomSession>
RoomSession::stage_new_speech_source(const std::filesystem::path& project_root,
                                     std::string audio_asset)
{
    if (!is_id(audio_asset))
        throw std::runtime_error("Invalid Speech Sidecar owner.");
    const auto path = project_root / speech_sidecar_path(audio_asset);
    auto result =
        std::unique_ptr<RoomSession>(new RoomSession(path, std::move(audio_asset), "", "{}"));
    result->disk_revision_ = "absent";
    result->is_speech_ = true;
    result->record_family_ = "speech";
    return result;
}

bool RoomSession::has_working_source_changes() const
{
    return disk_revision_ == "absent" ||
           (disk_json_ != working_json_ && Json::parse(disk_json_) != Json::parse(working_json_));
}

const YamlSourceResult& RoomSession::working_yaml_source() const
{
    if (working_yaml_cache_ && working_yaml_cache_->disk_revision == disk_revision_ &&
        working_yaml_cache_->working_json == working_json_ &&
        working_yaml_cache_->patches == unsaved_patches_)
        return working_yaml_cache_->result;
    YamlSourceResult edited;
    if (is_speech_) {
        bool valid = false;
        edited = open_yaml_source(
            working_json_ == disk_json_ ? disk_source_ : speech_working_text(working_json_, valid));
    } else if (disk_revision_ == "absent")
        edited = open_yaml_source(working_json_);
    else if (working_json_ == disk_json_)
        edited = open_yaml_source(disk_source_);
    else {
        const auto disk = Json::parse(disk_json_);
        const auto working = Json::parse(working_json_);
        std::vector<YamlValueEdit> edits;
        source_diff(&disk, &working, "", unsaved_patches_, edits);
        edited = edit_yaml_source(disk_source_, edits);
        if (edited.accepted) {
            const auto projected = Json::parse(edited.source_json);
            std::vector<RoomPatch> differences;
            json_delta(&projected, &working, "", differences);
            // YAML mappings are unordered. Flow-mapping insertion can change
            // member order without changing the authored record's meaning.
            if (!differences.empty()) {
                edited.accepted = false;
                edited.error = "Projected YAML differs from the working record JSON at " +
                               differences.front().path + ".";
            }
        }
    }
    working_yaml_cache_ = std::make_shared<const WorkingYamlCache>(
        WorkingYamlCache{disk_revision_, working_json_, unsaved_patches_, std::move(edited), {}});
    return working_yaml_cache_->result;
}

ProjectSession::WorkingValidationSources ProjectSession::capture_working_validation_sources()
{
    const auto exact = working_validation_exact_revisions();
    if (!exact)
        throw WorkingValidationSourceConflict("Working validation source proof unavailable.");
    WorkingValidationSources sources;
    sources.watch_epoch = source_watcher_proof_available() ? source_watch_epoch() : 0;
    sources.saved_revisions = *exact;
    sources.revisions = *exact;
    const auto add_yaml = [&](const RoomSession& record) {
        const auto* cached = record.snapshot_cache_ ? &*record.snapshot_cache_ : nullptr;
        const bool dirty = cached && cached->working_revision == record.working_revision_ &&
                                   cached->disk_source_revision == record.disk_revision_ &&
                                   cached->source_json == record.working_json_
                               ? cached->dirty
                               : record.has_working_source_changes();
        if (!dirty) {
            record.working_yaml_cache_.reset();
            return;
        }
        const auto relative = record.path_.lexically_relative(root_).generic_string();
        const auto& edited = record.working_yaml_source();
        if (!edited.accepted)
            throw std::runtime_error("Cannot project working YAML source: " + relative +
                                     (edited.error.empty() ? "" : ": " + edited.error));
        if (record.working_yaml_cache_->source_revision.empty())
            record.working_yaml_cache_->source_revision = exact_source_revision(edited.source);
        sources.overlays.insert_or_assign(relative, edited.source);
        sources.revisions.insert_or_assign(relative, record.working_yaml_cache_->source_revision);
    };
    add_yaml(*source_);
    for (const auto& [owner, record] : records_)
        if (!deleted_records_.contains(owner))
            add_yaml(*record);
    for (const auto& [owner, record] : deleted_records_) {
        sources.deletions.insert(record->path_.lexically_relative(root_).generic_string());
        if (owner.starts_with("layouts/"))
            for (const auto* extension : {"rml", "rcss", "lua"})
                sources.deletions.insert("records/" + owner + "/layout." + extension);
    }
    for (const auto& path : sources.deletions)
        sources.revisions.insert_or_assign(path, "absent");
    const auto overlay = [&](const std::string& path, const std::string& bytes) {
        sources.overlays.insert_or_assign(path, bytes);
        sources.revisions.insert_or_assign(path, exact_source_revision(bytes));
    };
    for (const auto& [owner, session] : records_) {
        if (!owner.starts_with("layouts/") || session->disk_revision_ != "absent")
            continue;
        for (const auto& [extension, content] : session->layout_companion_sources_)
            if (extension == "rml" || extension == "rcss" || extension == "lua")
                overlay("records/" + owner + "/layout." + extension, content);
    }
    for (const auto& [path, bytes] : text_source_overlays_)
        overlay(path, bytes);
    for (const auto& [path, bytes] : shader_overlays_)
        overlay(path, bytes);
    return sources;
}

void ProjectSession::prove_working_validation_sources(std::uint64_t expected_revision,
                                                      const WorkingValidationSources& sources)
{
    const bool fenced = fence_observed_sources();
    if (sources.watch_epoch != 0 && (!fenced || !source_watcher_proof_available() ||
                                     source_watch_epoch() != sources.watch_epoch))
        throw WorkingValidationSourceConflict(
            "Working validation source watch changed during projection.");
    if (!fenced) {
        const auto observed = observe_sources();
        if (!observed.authoritative ||
            working_validation_exact_revisions() != sources.saved_revisions)
            throw WorkingValidationSourceConflict(
                "Working validation sources changed during projection.");
    }
    if (expected_revision != working_revision_)
        throw WorkingValidationSourceConflict(
            "Working validation sources changed during projection.");
}

std::vector<Diagnostic>
ProjectSession::locate_working_diagnostics(std::uint64_t expected_revision,
                                           std::string_view projection_id,
                                           std::vector<Diagnostic> diagnostics)
{
    if (expected_revision != working_revision_)
        throw std::runtime_error("Stale working diagnostic revision.");
    if (!working_validation_admission_ ||
        working_validation_admission_->revision != expected_revision ||
        working_validation_admission_->projection_id != projection_id)
        throw std::runtime_error("Working diagnostics require an admitted validation projection.");
    const auto check_admission = [&] {
        const auto epoch = working_validation_admission_->watch_epoch;
        const bool fenced = fence_observed_sources();
        // A watcher that saw an intervening relevant write cannot prove that
        // the detached worker read the original bytes, even if the write was
        // subsequently undone (ABA). Let the caller readmit and retry.
        if (epoch != 0 &&
            (!fenced || !source_watcher_proof_available() || source_watch_epoch() != epoch))
            throw WorkingValidationSourceConflict(
                "Working validation sources changed before publication.");
        if (!fenced) {
            const auto observed = observe_sources();
            if (!observed.authoritative)
                throw WorkingValidationSourceConflict(
                    "Working diagnostic source proof unavailable.");
        }
        const auto current = working_validation_exact_revisions();
        if (!current || *current != working_validation_admission_->saved_revisions)
            throw WorkingValidationSourceConflict(
                "Working validation sources changed before publication.");
    };
    check_admission();
    const auto before = verified_source_revisions();
    if (!before)
        throw WorkingValidationSourceConflict("Working diagnostic source proof unavailable.");
    resolve_working_diagnostic_locations(diagnostics, *before, false);
    check_admission();
    if (expected_revision != working_revision_)
        throw std::runtime_error("Working diagnostic revision advanced.");
    return diagnostics;
}

void locate_working_diagnostic_sources(std::vector<Diagnostic>& diagnostics,
                                       const WorkingDiagnosticSources& sources,
                                       bool only_unlocated_working)
{
    std::map<std::string, DiagnosticLocationIndex, std::less<>> yaml;
    for (auto& issue : diagnostics) {
        if (only_unlocated_working && (issue.line || issue.column))
            continue;
        std::string relative = issue.source_path;
        if (relative.starts_with("project:/"))
            relative.erase(0, 9);
        const auto physical = issue.path.starts_with("project:/") ? issue.path.substr(9)
                              : issue.path.starts_with('/')       ? issue.path.substr(1)
                                                                  : issue.path;
        if (relative.empty() && sources.known(physical))
            relative = physical;
        std::string owner, local = issue.path;
        if (issue.path.starts_with('/')) {
            const auto split = issue.path.find('/', 1);
            const auto family = issue.path.substr(1, split - 1);
            if (record_contracts().contains(family) && split != std::string::npos) {
                const auto end = issue.path.find('/', split + 1);
                const auto id = issue.path.substr(split + 1, end - split - 1);
                if (is_id(id)) {
                    owner = family + "/" + id;
                    local = end == std::string::npos ? "" : issue.path.substr(end);
                    if (relative.empty())
                        relative = family == "layouts" ? "records/" + owner + "/layout.yaml"
                                                       : "records/" + owner + ".yaml";
                }
            } else if (family == "speech" && split != std::string::npos) {
                const auto end = issue.path.find('/', split + 1);
                owner = issue.path.substr(1, end == std::string::npos ? end : end - 1);
                local = end == std::string::npos ? "" : issue.path.substr(end);
                if (relative.empty() && speech_owner(owner))
                    relative = speech_owner_path(owner);
            } else if (family == "editor" || family == "traits" || family == "typography") {
                owner = family;
                local = split == std::string::npos ? "" : issue.path.substr(split);
                if (relative.empty())
                    relative = family + ".yaml";
            } else if (family == "localization") {
                local = split == std::string::npos ? "" : issue.path.substr(split);
                std::string fragment = "i18n/project.yaml";
                for (const auto& [prefix, directory] :
                     {std::pair{"/translations/", "i18n/locales/"},
                      std::pair{"/assets/", "i18n/assets/"}}) {
                    if (!local.starts_with(prefix))
                        continue;
                    const auto begin = std::string_view(prefix).size();
                    const auto end = local.find('/', begin);
                    const auto locale = local.substr(begin, end - begin);
                    if (std::all_of(locale.begin(), locale.end(),
                                    [](unsigned char c) { return std::isalnum(c) || c == '-'; }) &&
                        !locale.empty()) {
                        fragment = std::string(directory) + locale + ".yaml";
                        local = end == std::string::npos ? "" : local.substr(end);
                    }
                    break;
                }
                if (local.starts_with("/messages/") || local.starts_with("/structuredMessageIds/"))
                    fragment = "i18n/messages.yaml";
                for (const auto& [prefix, file] :
                     {std::pair{"/usageNotes", "i18n/usage-notes.yaml"},
                      std::pair{"/sourceMessageTracking", "i18n/tracking.yaml"},
                      std::pair{"/orphanedMessages", "i18n/orphans.yaml"}})
                    if (local.starts_with(prefix)) {
                        fragment = file;
                        local.erase(0, std::string_view(prefix).size());
                        break;
                    }
                owner = fragment;
                if (relative.empty() || (only_unlocated_working && relative == "i18n/project.yaml"))
                    relative = fragment;
            } else if (relative.empty() && family != "compiler" && family != "shaders" &&
                       family != "") {
                owner = "project";
                relative = "project.yaml";
            }
        }
        if (only_unlocated_working && !sources.dirty(owner, relative))
            continue;
        // Inline source diagnostics already carry semantic owner pointers;
        // their virtual path is never a navigable physical file.
        if (relative.starts_with("inline/")) {
            issue.source_path.clear();
            issue.line.reset();
            issue.column.reset();
            if (owner.empty())
                continue;
            relative = owner.starts_with("layouts/") ? "records/" + owner + "/layout.yaml"
                                                     : "records/" + owner + ".yaml";
        }
        const std::filesystem::path path(relative);
        if (relative.empty() || path.is_absolute() || path != path.lexically_normal() ||
            *path.begin() == ".." || relative.starts_with(".noveltea/") ||
            relative.find_first_of(":\\") != std::string::npos) {
            issue.source_path.clear();
            issue.line.reset();
            issue.column.reset();
            continue;
        }
        issue.source_path = only_unlocated_working ? relative : "project:/" + relative;
        if (owner.empty() && relative.starts_with("records/layouts/")) {
            const auto end = relative.find('/', sizeof("records/layouts/") - 1);
            if (end != std::string::npos)
                owner = relative.substr(sizeof("records/") - 1, end - sizeof("records/") + 1);
        }
        if (sources.deleted(owner, relative)) {
            issue.line.reset();
            issue.column.reset();
            continue;
        }
        if (!relative.ends_with(".yaml")) {
            if (!sources.present(relative)) {
                issue.line.reset();
                issue.column.reset();
            }
            continue;
        }
        // Never reuse coordinates from a previous working or saved revision.
        issue.line.reset();
        issue.column.reset();
        auto found = yaml.find(relative);
        if (found == yaml.end())
            found = yaml.try_emplace(relative, sources.yaml(owner, relative),
                                     DiagnosticLocationPolicy::Working)
                        .first;
        if (const auto coordinates = found->second.resolve(local)) {
            issue.line = coordinates->line;
            issue.column = coordinates->column;
        }
    }
}

void ProjectSession::resolve_working_diagnostic_locations(
    std::vector<Diagnostic>& diagnostics, const std::map<std::string, std::string>& before,
    bool only_unlocated_working)
{
    const auto staged_layouts = only_unlocated_working ? std::map<std::string, std::string>{}
                                                       : staged_layout_text_sources();
    const auto overlay = [&](const std::string& relative) {
        return text_source_overlays_.contains(relative) || shader_overlays_.contains(relative) ||
               staged_layouts.contains(relative);
    };
    const WorkingDiagnosticSources sources{
        [&](const std::string& relative) { return before.contains(relative) || overlay(relative); },
        [&](const std::string& owner, const std::string& relative) {
            const auto record = records_.find(owner);
            return relative == "project.yaml" ? source_->snapshot().dirty
                   : record != records_.end() ? record->second->snapshot().dirty
                                              : text_source_overlays_.contains(relative);
        },
        [&](const std::string& owner, const std::string& relative) {
            return !overlay(relative) && deleted_records_.contains(owner);
        },
        [&](const std::string& relative) {
            return overlay(relative) ||
                   (before.contains(relative) && before.at(relative) != "absent");
        },
        [&](const std::string& owner, const std::string& relative) -> YamlSourceResult {
            if (const auto text = text_source_overlays_.find(relative);
                text != text_source_overlays_.end())
                return open_yaml_source(text->second);
            if (relative == "project.yaml")
                return source_->working_yaml_source();
            if (const auto record = records_.find(owner); record != records_.end())
                return record->second->working_yaml_source();
            if (const auto* verified = verified_observed_source(relative);
                verified && verified->yaml)
                return *verified->yaml;
            return {};
        }};
    locate_working_diagnostic_sources(diagnostics, sources, only_unlocated_working);
}

RoomSessionSnapshot ProjectSession::validate_project(bool observed_at_entry,
                                                     bool defer_publication_proof,
                                                     bool retry_recovered_authority)
{
    ScopedYamlDecodeCache decoding(*yaml_decode_cache_);
    ScopedVerifiedProjectSources observed(*source_authority_);
    // A malformed on-disk manifest can revoke SourceAuthority before the
    // watcher can emit a usable project.yaml revision. Inspect this one
    // immutable owner first so cold and resident diagnostic readers report
    // the same concrete parse/schema error, not a generic watcher failure.
    if (!source_->snapshot().dirty &&
        (!observed_at_entry || validation_pending_source_revisions_.contains("project.yaml"))) {
        try {
            auto issues = invalid_manifest_diagnostics(root_);
            if (!issues.empty()) {
                auto result = source_->snapshot();
                result.valid = false;
                result.diagnostics = std::move(issues);
                validation_snapshot_.reset();
                validation_pending_uncertain_ = true;
                return result;
            }
        } catch (const std::exception&) {
            // Preserve normal authority diagnostics for inaccessible files.
        }
    }
    // Physical observation is a proof, not merely an event hint. In particular,
    // a failed observation must never authorize an old semantic contribution.
    const auto observation =
        observed_at_entry ? SourceObservation{.authoritative = true, .scoped_authority = true}
                          : observe_sources();
    validation_work_ = {};
    validation_invalidated_owners_.clear();
    if (validation_snapshot_ &&
        source_->snapshot().source_json != validation_snapshot_->source_json)
        validation_invalidated_owners_.insert("project");
    std::set<std::string> presentation_only_updates;
    std::set<std::string> equivalent_saved_updates;
    std::set<std::string> equivalent_saved_paths;
    std::string invalid_manifest;
    if (const auto pending = validation_pending_source_revisions_.find("project.yaml");
        pending != validation_pending_source_revisions_.end() &&
        pending->second != source_->snapshot().disk_source_revision) {
        if (editor_source_observation_) {
            auto result = source_->snapshot();
            result.valid = false;
            result.diagnostics = {
                {"/", "source.conflict",
                 "Project manifest changed on disk; reconcile before validation."}};
            result.diagnostics.back().source_path = "project.yaml";
            validation_snapshot_.reset();
            return result;
        }
        if (source_->snapshot().dirty) {
            invalid_manifest = "Project manifest changed on disk while local edits are pending.";
        } else {
            const auto reconciled = source_->reconcile_disk();
            if (reconciled.accepted) {
                if (!reconciled.affected_records.empty())
                    ++working_revision_;
                validation_invalidated_owners_.insert("project");
            } else {
                invalid_manifest = reconciled.error;
            }
        }
    }
    // A malformed Manifest cannot supply a valid dependency graph. Do not
    // report hundreds of spurious Scene/Verb/Dialogue dependency errors
    // against the last admitted Manifest; the cold diagnostic reader cannot
    // (and must not) construct a mutable Project from that invalid source.
    if (!invalid_manifest.empty() || !source_->snapshot().valid) {
        auto result = source_->snapshot();
        result.valid = false;
        try {
            auto issues = invalid_manifest_diagnostics(root_);
            if (!issues.empty())
                result.diagnostics = std::move(issues);
        } catch (const std::exception&) {
            if (!invalid_manifest.empty()) {
                Diagnostic issue{"/", "source.project", std::move(invalid_manifest)};
                issue.source_path = "project.yaml";
                result.diagnostics = {std::move(issue)};
            }
        }
        validation_snapshot_.reset();
        return result;
    }
    if (pending_clean_hydration_) {
        if (validation_snapshot_ && observation.authoritative && !validation_pending_uncertain_ &&
            validation_pending_source_revisions_.empty() &&
            validation_snapshot_->working_revision == working_revision_ &&
            shader_overlays_.empty() && text_source_overlays_.empty())
            return *validation_snapshot_;
        hydrate_clean_validation();
    }
    if (validation_source_paths_.empty()) {
        for (const auto& file : file_inventory())
            if (file.kind == ProjectFileKind::TrackedSource && file.path.ends_with(".yaml") &&
                file.path != "project.yaml")
                validation_source_paths_.insert(file.path);
        for (const auto* required :
             {"traits.yaml", "editor.yaml", "i18n/project.yaml", "i18n/messages.yaml",
              "i18n/usage-notes.yaml", "i18n/tracking.yaml", "i18n/orphans.yaml"})
            validation_source_paths_.insert(required);
    }
    for (const auto& path : observation.delta.added)
        if (path.ends_with(".yaml") && (tracked_fragment(path) || path.starts_with("records/")))
            validation_source_paths_.insert(path);
    // Optional locale chunks and collection records are directory members:
    // their removal deletes a contributor. Required fixed sources, by
    // contrast, must remain present and produce an attributable error.
    for (const auto& [path, revision] : validation_pending_source_revisions_) {
        if (revision != "absent" || !path.ends_with(".yaml"))
            continue;
        if (path == "typography.yaml" || path.starts_with("i18n/locales/") ||
            path.starts_with("i18n/assets/")) {
            const auto owner = path == "typography.yaml" ? "typography" : path;
            validation_source_paths_.erase(path);
            validation_records_.erase(owner);
            validation_source_revisions_.erase(path);
            validation_source_errors_.erase(path);
            validation_contributions_.erase(owner);
            validation_source_locations_.erase(owner);
            validation_invalidated_owners_.insert(owner);
        } else if (path.starts_with("records/")) {
            const auto name = path.substr(sizeof("records/") - 1);
            const auto slash = name.find('/');
            if (slash == std::string::npos)
                continue;
            const auto family = name.substr(0, slash);
            const auto file = name.substr(slash + 1);
            if (!record_contracts().contains(family))
                continue;
            std::string owner;
            if (family == "layouts" && file.ends_with("/layout.yaml"))
                owner = family + "/" + file.substr(0, file.size() - 12);
            else if (family != "layouts" && file.ends_with(".yaml"))
                owner = family + "/" + file.substr(0, file.size() - 5);
            if (owner.empty())
                continue;
            validation_source_paths_.erase(path);
            validation_records_.erase(owner);
            validation_source_revisions_.erase(path);
            validation_source_errors_.erase(path);
            validation_contributions_.erase(owner);
            validation_source_locations_.erase(owner);
            validation_invalidated_owners_.insert(owner);
            index_text_owner(owner, "{}");
        }
    }
    for (const auto& [path, revision] : validation_pending_source_revisions_)
        if (revision != "absent" && path.ends_with(".yaml") &&
            (tracked_fragment(path) || path.starts_with("records/")))
            validation_source_paths_.insert(path);

    bool changed =
        !validation_snapshot_ || (!observation.authoritative && !observation.scoped_authority) ||
        validation_pending_uncertain_ ||
        (validation_snapshot_ && validation_snapshot_->working_revision != working_revision_) ||
        !validation_pending_source_revisions_.empty() ||
        validation_shader_overlays_ != shader_overlays_ ||
        validation_text_source_overlays_ != text_source_overlays_;
    for (const auto& path : validation_source_paths_) {
        std::string owner;
        if (path == "editor.yaml")
            owner = "editor";
        else if (path == "traits.yaml")
            owner = "traits";
        else if (path == "typography.yaml")
            owner = "typography";
        else if (path.starts_with("i18n/"))
            owner = path;
        else if (path.starts_with("records/")) {
            const auto rest = path.substr(sizeof("records/") - 1);
            const auto separator = rest.find('/');
            if (separator == std::string::npos)
                continue;
            const auto family = rest.substr(0, separator);
            const auto filename = rest.substr(separator + 1);
            if (!record_contracts().contains(family))
                continue;
            if (family == "layouts") {
                if (!filename.ends_with("/layout.yaml"))
                    continue;
                owner = family + "/" + filename.substr(0, filename.size() - 12);
            } else {
                if (!filename.ends_with(".yaml") || filename.find('/') != std::string::npos)
                    continue;
                owner = family + "/" + filename.substr(0, filename.size() - 5);
            }
        } else
            continue;

        const auto working = records_.find(owner);
        const auto saved = validation_source_revisions_.find(path);
        const auto revision = validation_pending_source_revisions_.find(path);
        // An inspected editor owner may be clean yet older than disk. Absence
        // of a *new* watcher delta does not make its old revision current: a
        // prior validation may already have consumed that delta. In that case
        // validate the physical record, not the stale editor snapshot.
        const auto* verified = source_authority_->verified_source(path);
        const bool inspected_matches_disk =
            working != records_.end() && verified &&
            verified->revision == working->second->snapshot().disk_source_revision;
        const bool asset_source_missing =
            validation_pending_asset_owners_.contains(owner) &&
            (std::any_of(validation_pending_source_revisions_.begin(),
                         validation_pending_source_revisions_.end(),
                         [](const auto& entry) { return entry.second == "absent"; }) ||
             (validation_records_.contains(owner) &&
              !validation_records_.at(owner)->snapshot().valid));
        const bool physically_changed =
            saved == validation_source_revisions_.end() ||
            (verified && saved->second != verified->revision) ||
            revision != validation_pending_source_revisions_.end() || asset_source_missing ||
            (!observation.authoritative && !observation.scoped_authority);
        // Changing a referenced physical Asset invalidates its consumers and
        // external stage proofs, not the unchanged Asset YAML. The recorded
        // Asset contribution has already been parsed and normalized; its
        // dependency impact is handled below using pending_asset_owners_.
        // A missing source or previously invalid Asset still reopens its YAML
        // so disappearance/repair diagnostics cannot survive on stale evidence.
        // A clean editor owner whose physical baseline was superseded must
        // not keep invalidating an already validated disk contributor. Dirty
        // owners still participate, so disk/working conflicts remain visible.
        const bool working_changed =
            working != records_.end() &&
            (inspected_matches_disk || working->second->snapshot().dirty) &&
            (!validation_records_.contains(owner) ||
             working->second->snapshot().source_json !=
                 validation_records_.at(owner)->snapshot().source_json);
        if (!physically_changed && !working_changed) {
            ++validation_work_.retained_records;
            continue;
        }
        const auto previous_record = validation_records_.find(owner);
        // Saving an already-validated dirty owner without changing its
        // semantic contents only transitions dirty->clean on disk. Preserve
        // its verified contribution and normalized graph edges instead of
        // revalidating the owner, reverse dependents, and global stage.
        if (working != records_.end() && inspected_matches_disk &&
            (observation.authoritative || observation.scoped_authority) &&
            (revision == validation_pending_source_revisions_.end() ||
             revision->second == working->second->snapshot().disk_source_revision) &&
            previous_record != validation_records_.end() &&
            !validation_pending_asset_owners_.contains(owner) &&
            validation_contributions_.contains(owner) &&
            validation_normalized_records_.contains(owner)) {
            const auto prev_snap = previous_record->second->snapshot();
            const auto curr_snap = working->second->snapshot();
            if (prev_snap.source_json == curr_snap.source_json &&
                prev_snap.normalized_json == curr_snap.normalized_json &&
                prev_snap.valid == curr_snap.valid &&
                prev_snap.diagnostics == curr_snap.diagnostics &&
                (owner != "traits" || traits_baseline_json_ == curr_snap.normalized_json)) {
                validation_source_errors_.erase(path);
                validation_records_.insert_or_assign(owner, working->second->clone());
                validation_source_revisions_.insert_or_assign(path, curr_snap.disk_source_revision);
                validation_contributions_.at(owner).dirty = curr_snap.dirty;
                if (prev_snap.dirty != curr_snap.dirty)
                    changed = true;
                equivalent_saved_updates.insert(owner);
                equivalent_saved_paths.insert(path);
                ++validation_work_.retained_records;
                continue;
            }
        }
        changed = true;
        ++validation_work_.rechecked_records;
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
        validation_work_.rechecked_record_owners.insert(owner);
#endif
        validation_invalidated_owners_.insert(owner);
        // An offline ledger restores the previous normalized identity without
        // materializing a stale RoomSession for a changed owner. Use that
        // before-state here too: a label-only offline edit should preserve
        // independent localization/spatial/global stage results exactly as a
        // label-only edit observed by a warm session would.
        const auto previous_normalized =
            previous_record != validation_records_.end()
                ? previous_record->second->snapshot().normalized_json
            : validation_normalized_records_.contains(owner)
                ? validation_normalized_records_.at(owner).normalized_json
                : std::string{};
        validation_records_.erase(owner);
        validation_source_errors_.erase(path);
        validation_source_revisions_.erase(path);

        // A dirty editor owner is the semantic input, but its saved bytes must
        // still be attributable to the current physical source.
        if (working != records_.end() && inspected_matches_disk &&
            (observation.authoritative || observation.scoped_authority) &&
            (revision == validation_pending_source_revisions_.end() ||
             revision->second == working->second->snapshot().disk_source_revision)) {
            if ((owner.starts_with("rooms/") || owner.starts_with("maps/")) &&
                !previous_normalized.empty()) {
                const auto& current = working->second->snapshot().normalized_json;
                if (!current.empty()) {
                    auto before = Json::parse(previous_normalized);
                    auto after = Json::parse(current);
                    for (const auto* field : {"label", "description"}) {
                        before.erase(field);
                        after.erase(field);
                    }
                    if (before == after)
                        presentation_only_updates.insert(owner);
                }
            }
            validation_records_.emplace(owner, working->second->clone());
            validation_source_revisions_.emplace(path,
                                                 working->second->snapshot().disk_source_revision);
            continue;
        }
        if (working != records_.end() && working->second->snapshot().dirty) {
            Diagnostic issue{
                "/" + pointer_token(owner), "source.conflict",
                "Dirty Project owner has changed on disk; reconcile before validation."};
            issue.source_path = path;
            validation_source_errors_.emplace(path, std::move(issue));
            index_text_owner(owner, "{}");
            continue;
        }
        std::string error;
        std::unique_ptr<RoomSession> record;
        if (!std::filesystem::is_regular_file(root_ / path))
            error = "Tracked Project source is missing.";
        else if (owner == "editor")
            record = RoomSession::open_editor_source(root_, error);
        else if (owner == "traits")
            record = RoomSession::open_traits_source(root_, error);
        else if (owner == "typography")
            record = RoomSession::open_typography_source(root_, error);
        else if (owner.starts_with("i18n/"))
            record = RoomSession::open_localization_source(root_, owner, error);
        else {
            const auto slash = owner.find('/');
            record = RoomSession::open_record(root_, owner.substr(0, slash),
                                              owner.substr(slash + 1), error);
        }
        if (record) {
            const auto admitted = record->snapshot();
            if (owner == "traits" && !admitted.dirty)
                traits_baseline_json_ = admitted.normalized_json;
            validation_source_revisions_.emplace(path, admitted.disk_source_revision);
            validation_records_.emplace(owner, std::move(record));
            if (owner != "traits" && !owner.starts_with("i18n/") && !previous_normalized.empty() &&
                !admitted.normalized_json.empty()) {
                auto before = Json::parse(previous_normalized);
                auto after = Json::parse(admitted.normalized_json);
                if (before.is_object() && after.is_object()) {
                    before.erase("label");
                    before.erase("description");
                    after.erase("label");
                    after.erase("description");
                    if (before == after)
                        presentation_only_updates.insert(owner);
                }
            }
            // The disk edit changed only presentation metadata, not an inline
            // source or a structured localization Message. Preserve its
            // existing analyzed source index and localization generation.
            if (indexed_text_owner(owner) &&
                !(presentation_only_updates.contains(owner) &&
                  (owner.starts_with("rooms/") || owner.starts_with("maps/"))))
                index_text_owner(owner, admitted.source_json);
            if (owner.starts_with("assets/"))
                reindex_asset_consumers(owner.substr(sizeof("assets/") - 1));
        } else {
            if (owner == "traits")
                traits_baseline_json_.clear();
            index_text_owner(owner, "{}");
            Diagnostic issue{"/" + pointer_token(owner), "source.yaml",
                             error.empty() ? "Invalid tracked Project source." : error};
            issue.source_path = path;
            if (const auto* verified = source_authority_->verified_source(path);
                verified && verified->yaml && !verified->yaml->accepted) {
                // The parser's byte offset refers to the original physical
                // source, not a guessed normalized substitute.
                const auto& source = *verified->yaml;
                const auto offset =
                    std::min(source.error_offset.value_or(0), verified->bytes.size());
                issue.line = 1;
                issue.column = 1;
                for (std::size_t index = 0; index < offset; ++index) {
                    if (verified->bytes[index] == '\n') {
                        ++*issue.line;
                        issue.column = 1;
                    } else
                        ++*issue.column;
                }
            }
            validation_source_errors_.emplace(path, std::move(issue));
            // An invalid source still has a certified physical identity. Retain
            // that identity with its diagnostic proof, never with normalized
            // contents, so the next unchanged validation can reuse the error.
            if (observation.authoritative || observation.scoped_authority) {
                if (revision != validation_pending_source_revisions_.end())
                    validation_source_revisions_.emplace(path, revision->second);
                else if (std::filesystem::is_regular_file(root_ / path))
                    validation_source_revisions_.emplace(
                        path, exact_source_revision(read_bytes(root_ / path)));
                else
                    validation_source_revisions_.emplace(path, "absent");
            }
        }
    }
    if (!changed && (observation.authoritative || observation.scoped_authority))
        return *validation_snapshot_;

    const auto changed_physical = [&](const std::string& path) {
        if (const auto consumers = text_source_owners_.find(path);
            consumers != text_source_owners_.end())
            validation_invalidated_owners_.insert(consumers->second.begin(),
                                                  consumers->second.end());
        if (!path.ends_with(".yaml")) {
            const std::set<std::string> path_value{path};
            for (const auto& [owner, record] : validation_records_) {
                if ((owner.starts_with("assets/") || owner.starts_with("materials/")) &&
                    references_any(Json::parse(record->snapshot().source_json), path_value))
                    validation_invalidated_owners_.insert(owner);
            }
        }
    };
    for (const auto& [path, revision] : validation_pending_source_revisions_)
        changed_physical(path);
    for (const auto& [path, content] : shader_overlays_) {
        const auto previous = validation_shader_overlays_.find(path);
        if (previous == validation_shader_overlays_.end() || previous->second != content)
            changed_physical(path);
    }
    for (const auto& [path, content] : validation_shader_overlays_)
        if (!shader_overlays_.contains(path))
            changed_physical(path);
    for (const auto& [path, content] : text_source_overlays_) {
        const auto previous = validation_text_source_overlays_.find(path);
        if (previous == validation_text_source_overlays_.end() || previous->second != content)
            changed_physical(path);
    }
    for (const auto& [path, content] : validation_text_source_overlays_)
        if (!text_source_overlays_.contains(path))
            changed_physical(path);

    // Preserve the old half of the graph until impact has been calculated.
    // This includes consumers of targets removed in this generation and edges
    // that are no longer reachable after a reference is rewired.
    std::map<std::string, std::string> old_normalized;
    std::map<std::string, std::map<std::string, std::vector<std::string>>> old_consumers;
    for (const auto& owner : validation_invalidated_owners_) {
        if (const auto indexed = validation_normalized_records_.find(owner);
            indexed != validation_normalized_records_.end())
            old_normalized.emplace(owner, indexed->second.normalized_json);
        if (const auto consumers = validation_reference_consumers_.find(owner);
            consumers != validation_reference_consumers_.end())
            old_consumers.emplace(owner, consumers->second);
    }
    const auto remove_edges = [&](const std::string& owner,
                                  const IndexedNormalizedRecord& indexed) {
        for (const auto& dependency : indexed.dependencies) {
            auto consumers = validation_reference_consumers_.find(dependency.target_owner);
            if (consumers == validation_reference_consumers_.end())
                continue;
            consumers->second.erase(owner);
            if (consumers->second.empty())
                validation_reference_consumers_.erase(consumers);
        }
    };
    // Each owner contributes typed graph edges once per normalized-content
    // change. There is no independent string/ID-token validation authority.
    for (auto it = validation_normalized_records_.begin();
         it != validation_normalized_records_.end();) {
        if (validation_records_.contains(it->first)) {
            ++it;
            continue;
        }
        remove_edges(it->first, it->second);
        it = validation_normalized_records_.erase(it);
    }
    for (const auto& [owner, record] : validation_records_) {
        // Retained owners already have an exact normalized reference index.
        // Resolving their snapshots again can reread unrelated Layout companions
        // and copy every normalized record on each single-source validation.
        if (!validation_invalidated_owners_.contains(owner) &&
            validation_normalized_records_.contains(owner))
            continue;
        ++validation_work_.reference_indexed_records;
        const auto normalized = record->snapshot().normalized_json;
        if (const auto existing = validation_normalized_records_.find(owner);
            existing != validation_normalized_records_.end() &&
            existing->second.normalized_json == normalized)
            continue;
        if (const auto previous = validation_normalized_records_.find(owner);
            previous != validation_normalized_records_.end())
            remove_edges(owner, previous->second);
        IndexedNormalizedRecord indexed;
        indexed.normalized_json = normalized;
        if (!normalized.empty())
            indexed.dependencies = semantic_graph_record_dependencies(owner, normalized);
        for (const auto& dependency : indexed.dependencies) {
            auto& paths = validation_reference_consumers_[dependency.target_owner][owner];
            paths.insert(paths.end(), dependency.target_impact_paths.begin(),
                         dependency.target_impact_paths.end());
        }
        validation_normalized_records_.insert_or_assign(owner, std::move(indexed));
    }

    // A verified Lua/RML/RCSS content or membership delta does not change the
    // inventory of YAML record identities. Avoid turning a missing physical
    // resource into an apparent missing Layout/Room identity below.
    const bool saved_text_only =
        validation_snapshot_ && validation_snapshot_->working_revision == working_revision_ &&
        !validation_pending_source_revisions_.empty() &&
        std::all_of(validation_pending_source_revisions_.begin(),
                    validation_pending_source_revisions_.end(),
                    [](const auto& entry) { return analyzable_text_path(entry.first); }) &&
        (validation_pending_asset_owners_.empty() ||
         std::all_of(validation_pending_source_revisions_.begin(),
                     validation_pending_source_revisions_.end(),
                     [](const auto& entry) { return analyzable_text_path(entry.first); })) &&
        validation_shader_overlays_ == shader_overlays_ &&
        validation_text_source_overlays_ == text_source_overlays_;

    // Test expectations also inspect Project/registry identities, and future
    // Test contracts can add new discriminated scalar reference positions.
    // On inventory membership changes (not ordinary field/label edits),
    // conservatively recheck the Test subsystem until every such position is
    // graph-admitted. This protects against an omitted typed edge without
    // reinstating the old broad string-token reverse index.
    if (validation_snapshot_ && !saved_text_only) {
        static const std::set<std::string_view> test_targets = {
            "scenes",  "dialogues", "rooms", "characters",
            "layouts", "variables", "verbs", "interactables"};
        bool test_inventory_changed = false;
        const auto changed_owners = validation_invalidated_owners_;
        for (const auto& owner : changed_owners) {
            const auto slash = owner.find('/');
            if (slash == std::string::npos || !test_targets.contains(owner.substr(0, slash)))
                continue;
            const auto previous = old_normalized.find(owner);
            const bool before_absent = previous == old_normalized.end() || previous->second.empty();
            const auto current = validation_normalized_records_.find(owner);
            const bool now_absent = current == validation_normalized_records_.end() ||
                                    current->second.normalized_json.empty();
            if (before_absent != now_absent) {
                test_inventory_changed = true;
                break;
            }
        }
        if (test_inventory_changed) {
            validation_work_.semantic_fallback_reasons.insert("test-identity-inventory");
            for (const auto& [owner, record] : validation_records_)
                if (owner.starts_with("tests/"))
                    validation_invalidated_owners_.insert(owner);
        }
    }

    const auto directly_invalidated_owners = validation_invalidated_owners_;
    // A Project name/author/description edit changes the admitted manifest
    // snapshot, but cannot change the identity, references or effective
    // configuration of any authored record. Previously *every* Project edit
    // revalidated all 294 Feature Lab records, even a title keystroke. Match
    // only normalized effective paths and retain the existing conservative
    // behavior for settings, entrypoint, structural edits and uncertain input.
    const bool manifest_metadata_only = [&] {
        if (!validation_invalidated_owners_.contains("project") || !validation_snapshot_ ||
            !validation_snapshot_->valid)
            return false;
        const auto current = source_->snapshot();
        if (!current.valid || current.normalized_json.empty() ||
            validation_snapshot_->normalized_json.empty())
            return false;
        const auto changes = semantic_changed_paths(
            "project", validation_snapshot_->normalized_json, current.normalized_json);
        static const std::set<std::string> presentation_paths = {
            "/project/project/name", "/project/project/author", "/project/project/description"};
        // A saved formatting/comment-only rewrite has no changed effective
        // paths, but still needs its own disk/source-location observation.
        return std::all_of(changes.begin(), changes.end(), [&](const std::string& path) {
            return presentation_paths.contains(path);
        });
    }();
    if ((validation_invalidated_owners_.contains("project") && !manifest_metadata_only) ||
        validation_invalidated_owners_.contains("traits")) {
        if (validation_invalidated_owners_.contains("project") && !manifest_metadata_only)
            validation_work_.semantic_fallback_reasons.insert("manifest-global-input");
        if (validation_invalidated_owners_.contains("traits"))
            validation_work_.semantic_fallback_reasons.insert("trait-schema-global-input");
        for (const auto& [owner, record] : validation_records_)
            validation_invalidated_owners_.insert(owner);
    } else {
        const auto changed_owners = validation_invalidated_owners_;
        // Physical edits to analyzed Lua/RML/RCSS do not change the semantic
        // identity of the owning record. Their managed Message projection and
        // resource references are independently checked below; reverse YAML
        // dependency edges must not turn a script or template body edit into
        // a Project-wide semantic invalidation.
        std::vector<std::pair<std::string, std::set<std::string>>> pending;
        for (const auto& owner : changed_owners) {
            if (saved_text_only && validation_pending_asset_owners_.contains(owner))
                continue; // Asset-backed text is validated by its text stage.
            if (saved_text_only &&
                std::any_of(validation_pending_source_revisions_.begin(),
                            validation_pending_source_revisions_.end(), [&](const auto& entry) {
                                const auto found = text_source_owners_.find(entry.first);
                                return found != text_source_owners_.end() &&
                                       found->second.contains(owner);
                            }))
                continue;
            const auto previous = old_normalized.contains(owner) ? old_normalized.at(owner) : "";
            const auto current = validation_normalized_records_.contains(owner)
                                     ? validation_normalized_records_.at(owner).normalized_json
                                     : "";
            auto changes = semantic_changed_paths(owner, previous, current);
            // A physical Asset can change independently of the Asset YAML.
            // Keep its content/source consumers invalidated even when the
            // normalized record is byte-for-byte identical.
            if (validation_pending_asset_owners_.contains(owner)) {
                changes.insert("/" + owner + "/data/contentHash");
                changes.insert("/" + owner + "/data/source");
            }
            validation_work_.typed_change_paths += changes.size();
            count_validation_work<WorkCounter::TypedChangePaths>(changes.size());
            if (!changes.empty() && !record_presentation_only_change(owner, changes))
                pending.emplace_back(owner, std::move(changes));
        }
        std::set<std::string> processed;
        std::set<std::string> processed_derived;
        while (!pending.empty()) {
            auto [owner, changes] = std::move(pending.back());
            pending.pop_back();
            const bool derived = changes == std::set<std::string>{"/" + owner};
            if (derived) {
                if (!processed_derived.insert(owner).second)
                    continue;
            } else if (!processed.insert(owner).second || processed_derived.contains(owner))
                continue;
            const auto check = [&](const auto& reverse) {
                const auto found = reverse.find(owner);
                if (found == reverse.end())
                    return;
                for (const auto& [consumer, paths] : found->second) {
                    ++validation_work_.typed_edges_considered;
                    count_validation_work<WorkCounter::TypedEdgesConsidered>();
                    if (std::any_of(paths.begin(), paths.end(), [&](const std::string& path) {
                            return std::any_of(changes.begin(), changes.end(),
                                               [&](const std::string& changed) {
                                                   return overlapping_semantic_paths(changed, path);
                                               });
                        })) {
                        if (validation_invalidated_owners_.insert(consumer).second) {
                            ++validation_work_.typed_consumer_invalidations;
                            count_validation_work<WorkCounter::TypedConsumerInvalidations>();
                        }
                        if (!processed_derived.contains(consumer))
                            pending.emplace_back(consumer, std::set<std::string>{"/" + consumer});
                    }
                }
            };
            check(old_consumers);
            check(validation_reference_consumers_);
        }
    }
    if (!observation.authoritative && !observation.scoped_authority) {
        validation_work_.semantic_fallback_reasons.insert("source-authority-uncertain");
        validation_contributions_.clear();
        validation_global_contribution_.reset();
        validation_spatial_contributions_.clear();
    }
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
    validation_work_.invalidated_owners = validation_invalidated_owners_;
#endif
    // Accumulate before the publication fence: a failed validation can have
    // replaced contributors too, even though no result is published.
    if (complete_project_cache_)
        complete_project_pending_owners_.insert(validation_invalidated_owners_.begin(),
                                                validation_invalidated_owners_.end());
    for (auto it = validation_contributions_.begin(); it != validation_contributions_.end();) {
        if (!validation_records_.contains(it->first))
            it = validation_contributions_.erase(it);
        else
            ++it;
    }

    // No mutation or graph result is published to the editor's lazy owner map.
    // The full working view is only active during this synchronous validation.
    struct ScopedView {
        bool& active;
        explicit ScopedView(bool& flag) : active(flag) { active = true; }
        ~ScopedView() { active = false; }
    } view(validation_view_active_);
    bool text_only_updates = !validation_pending_source_revisions_.empty() ||
                             validation_text_source_overlays_ != text_source_overlays_;
    std::set<std::string> text_owners;
    for (const auto& [path, revision] : validation_pending_source_revisions_) {
        // A saved shader/include edit is an external compiler-stage input,
        // not a new global authored YAML or Message input. Its affected
        // Material compiler programs are checked separately downstream.
        if (!analyzable_text_path(path) && !path.starts_with("shaders/")) {
            text_only_updates = false;
            break;
        }
        if (const auto owners = text_source_owners_.find(path); owners != text_source_owners_.end())
            text_owners.insert(owners->second.begin(), owners->second.end());
    }
    for (const auto& [path, owners] : text_source_owners_)
        if (text_source_overlays_.contains(path) || validation_text_source_overlays_.contains(path))
            text_owners.insert(owners.begin(), owners.end());
    // A saved text delta can alter resource presentation without modifying the
    // authored YAML. With working edits, even a text owner must retain its
    // original normalized semantic content before the global stage can be reused.
    const bool unchanged_working_semantics =
        validation_snapshot_ && validation_snapshot_->working_revision == working_revision_;
    // Physical resources may also be mentioned by Asset/Material records.
    // Rechecking those records does not make their unchanged normalized YAML
    // a new global semantic input, nor does it create an import cascade.
    text_only_updates &=
        std::all_of(validation_invalidated_owners_.begin(), validation_invalidated_owners_.end(),
                    [&](const auto& owner) {
                        if (text_owners.contains(owner) && unchanged_working_semantics)
                            return true;
                        const auto previous = old_normalized.find(owner);
                        const auto current = validation_normalized_records_.find(owner);
                        return previous != old_normalized.end() &&
                               current != validation_normalized_records_.end() &&
                               previous->second == current->second.normalized_json;
                    });
    // The global Interaction/Inventory/Project policy stages do not consume
    // the admitted Project's display name, author or description. Retain
    // their diagnostic generation for a metadata-only mutation, but never
    // across another changed physical source or an invalidated dependent.
    const bool manifest_presentation_global =
        manifest_metadata_only &&
        validation_invalidated_owners_ == std::set<std::string>{"project"} &&
        std::all_of(validation_pending_source_revisions_.begin(),
                    validation_pending_source_revisions_.end(),
                    [](const auto& entry) { return entry.first == "project.yaml"; });
    const bool manifest_equivalent_saved =
        validation_snapshot_ && validation_snapshot_->dirty != source_->snapshot().dirty &&
        source_->snapshot().source_json == validation_snapshot_->source_json &&
        source_->snapshot().normalized_json == validation_snapshot_->normalized_json;
    if (manifest_equivalent_saved) {
        if (const auto pending = validation_pending_source_revisions_.find("project.yaml");
            pending == validation_pending_source_revisions_.end() ||
            pending->second == source_->snapshot().disk_source_revision)
            equivalent_saved_paths.insert("project.yaml");
    }
    const bool all_pending_sources_equivalent = std::all_of(
        validation_pending_source_revisions_.begin(), validation_pending_source_revisions_.end(),
        [&](const auto& entry) { return equivalent_saved_paths.contains(entry.first); });
    const bool equivalent_saved_only =
        validation_snapshot_ && !validation_pending_uncertain_ &&
        (observation.authoritative || observation.scoped_authority) &&
        validation_invalidated_owners_.empty() && all_pending_sources_equivalent &&
        validation_pending_asset_owners_.empty() &&
        validation_shader_overlays_ == shader_overlays_ &&
        validation_text_source_overlays_ == text_source_overlays_ && localization_cache_ &&
        (!equivalent_saved_updates.empty() || manifest_equivalent_saved);
    reuse_validation_global_contribution_ =
        equivalent_saved_only ||
        (validation_snapshot_ &&
         (text_only_updates || manifest_presentation_global ||
          !presentation_only_updates.empty()) &&
         !validation_pending_uncertain_ &&
         (observation.authoritative || observation.scoped_authority) &&
         (text_only_updates || manifest_presentation_global ||
          validation_invalidated_owners_ == presentation_only_updates) &&
         (validation_pending_asset_owners_.empty() ||
          (!validation_pending_source_revisions_.empty() &&
           std::all_of(validation_pending_source_revisions_.begin(),
                       validation_pending_source_revisions_.end(),
                       [](const auto& entry) { return analyzable_text_path(entry.first); }))) &&
         validation_shader_overlays_ == shader_overlays_ && localization_cache_ &&
         (text_only_updates || manifest_presentation_global ||
          std::all_of(presentation_only_updates.begin(), presentation_only_updates.end(),
                      [](const std::string& owner) {
                          // Other families can feed generated localization and
                          // message diagnostics even on a label-only edit.
                          return owner.starts_with("rooms/") || owner.starts_with("maps/");
                      })) &&
         (text_only_updates || manifest_presentation_global ||
          std::all_of(validation_pending_source_revisions_.begin(),
                      validation_pending_source_revisions_.end(), [&](const auto& entry) {
                          const auto& path = entry.first;
                          if (!path.starts_with("records/") || !path.ends_with(".yaml"))
                              return false;
                          return std::any_of(
                              presentation_only_updates.begin(), presentation_only_updates.end(),
                              [&](const std::string& owner) {
                                  const auto record = validation_records_.find(owner);
                                  return record != validation_records_.end() &&
                                         record->second->source_path()
                                                 .lexically_relative(root_)
                                                 .generic_string() == path;
                              });
                      })));
    ++validation_work_.diagnostic_assemblies;
    auto result = snapshot();
    reuse_validation_global_contribution_ = false;
    if (!invalid_manifest.empty()) {
        try {
            auto issues = invalid_manifest_diagnostics(root_);
            if (!issues.empty())
                result.diagnostics.insert(result.diagnostics.end(), issues.begin(), issues.end());
            else {
                Diagnostic issue{"/", "source.project", std::move(invalid_manifest)};
                issue.source_path = "project.yaml";
                result.diagnostics.push_back(std::move(issue));
            }
        } catch (const std::exception&) {
            Diagnostic issue{"/", "source.project", std::move(invalid_manifest)};
            issue.source_path = "project.yaml";
            result.diagnostics.push_back(std::move(issue));
        }
        result.valid = false;
    }
    if (!observation.authoritative && !observation.scoped_authority) {
        Diagnostic issue{"/", "source.authority",
                         observation.error.empty() ? "Project source evidence is not authoritative."
                                                   : observation.error};
        result.diagnostics.push_back(std::move(issue));
        result.valid = false;
    }
    for (const auto& [path, issue] : validation_source_errors_) {
        result.valid = false;
        result.diagnostics.push_back(issue);
    }
    // Staged new Layouts own their companion text until the atomic Save
    // publishes its physical files. Do not report these owned sources as
    // missing merely because they have not been written to disk yet.
    const auto staged_layout_sources = staged_layout_text_sources();
    for (const auto& [path, owners] : text_source_owners_) {
        if (path.starts_with("inline/") || text_source_paths_.contains(path) ||
            staged_layout_sources.contains(path))
            continue;
        for (const auto& owner : owners) {
            Diagnostic issue{source_diagnostic_owner(path, owner),
                             "authoring.lua.external_source_unresolved",
                             "Declared Project text source is missing."};
            issue.source_path = path;
            result.diagnostics.push_back(std::move(issue));
            result.valid = false;
        }
    }
    // Every spatial check is an owner/edge check. Referenced identities and
    // data are resolved lazily from the already indexed normalized graph;
    // changed owners and typed reverse dependents are the only rechecks.
    if (!result.normalized_json.empty()) {
        const Json manifest = Json::parse(result.normalized_json);
        const auto* settings = manifest.contains("settings") ? &manifest.at("settings") : nullptr;
        const auto* cursors = settings && settings->is_object() && settings->contains("cursors")
                                  ? &settings->at("cursors")
                                  : nullptr;
        const auto cursor_settings = cursors && cursors->is_object() && cursors->contains("named")
                                         ? cursors->at("named").to_string()
                                         : std::string("null");
        const bool cursor_changed = cursor_settings != validation_spatial_cursor_settings_;
        // Manifest changes widen non-spatial stages to every owner. That does
        // not make an unrelated entrypoint or title change a spatial input.
        // If records and the manifest change together, conservatively recheck
        // spatial owners until that combined transaction has separate closure.
        const bool manifest_widened = directly_invalidated_owners.contains("project");
        const bool simultaneous_manifest_edit =
            manifest_widened && directly_invalidated_owners.size() > 1;
        if (cursor_changed && !validation_spatial_contributions_.empty())
            validation_work_.semantic_fallback_reasons.insert("spatial-project-cursor-settings");
        if (simultaneous_manifest_edit)
            validation_work_.semantic_fallback_reasons.insert("spatial-concurrent-manifest-edit");
        validation_spatial_cursor_settings_ = cursor_settings;
        const SpatialRecordLookup lookup = [&](std::string_view owner) -> std::string_view {
            const auto found = validation_normalized_records_.find(std::string(owner));
            return found == validation_normalized_records_.end()
                       ? std::string_view{}
                       : std::string_view(found->second.normalized_json);
        };
        for (auto it = validation_spatial_contributions_.begin();
             it != validation_spatial_contributions_.end();) {
            if (!validation_normalized_records_.contains(it->first))
                it = validation_spatial_contributions_.erase(it);
            else
                ++it;
        }
        // Preserve first-writer diagnostic order without quadratic duplicate
        // scans when many unchanged Rooms retain a warning contribution.
        std::set<std::tuple<std::string, std::string, std::string>> diagnostic_keys;
        for (const auto& diagnostic : result.diagnostics)
            diagnostic_keys.emplace(diagnostic.code, diagnostic.path, diagnostic.severity);
        for (const auto& family :
             {"rooms/", "maps/", "interactables/", "stages/", "compositions/"}) {
            // Ordered prefix ranges avoid scanning unrelated normalized
            // records; diagnostic publication still visits cached owners.
            for (auto it = validation_normalized_records_.lower_bound(family);
                 it != validation_normalized_records_.end() && it->first.starts_with(family);
                 ++it) {
                const auto& [owner, indexed] = *it;
                if (indexed.normalized_json.empty())
                    continue;
                const bool cached = validation_spatial_contributions_.contains(owner);
                if (!cached || cursor_changed || simultaneous_manifest_edit ||
                    ((!manifest_widened || directly_invalidated_owners.contains(owner)) &&
                     validation_invalidated_owners_.contains(owner) &&
                     !presentation_only_updates.contains(owner))) {
                    validation_spatial_contributions_.insert_or_assign(
                        owner, validate_normalized_room_map_owner(owner, indexed.normalized_json,
                                                                  manifest, lookup));
                    ++validation_work_.spatial_owner_evaluations;
                } else
                    ++validation_work_.spatial_owner_reuses;
                for (const auto& issue : validation_spatial_contributions_.at(owner).diagnostics) {
                    if (diagnostic_keys.emplace(issue.code, issue.path, issue.severity).second)
                        result.diagnostics.push_back(issue);
                    if (issue.severity == "error")
                        result.valid = false;
                }
            }
        }
    }
    // Attach navigation to the actual YAML owner, not to the last edited
    // source or an arbitrary dependency. For normalized paths, use the nearest
    // existing source ancestor (for instance /$ref/id maps to a bare YAML ID).
    for (auto& issue : result.diagnostics) {
        std::string owner;
        if (issue.path.starts_with("/")) {
            const auto slash = issue.path.find('/', 1);
            const auto family = issue.path.substr(1, slash - 1);
            if (record_contracts().contains(family) && slash != std::string::npos) {
                const auto end = issue.path.find('/', slash + 1);
                owner =
                    issue.path.substr(1, end == std::string::npos ? std::string::npos : end - 1);
            } else if (family == "traits" || family == "editor" || family == "typography")
                owner = family;
        }
        const auto record = validation_records_.find(owner);
        if (record == validation_records_.end()) {
            if (issue.source_path.empty()) {
                if (issue.path.starts_with("/localization/"))
                    issue.source_path = "i18n/project.yaml";
                else
                    issue.source_path = "project.yaml";
            }
            continue;
        }
        const auto source_path =
            record->second->source_path().lexically_relative(root_).generic_string();
        if (issue.source_path.empty())
            issue.source_path = source_path;
        if (issue.source_path != source_path || issue.line || issue.column ||
            record->second->snapshot().dirty)
            continue;
        auto location = validation_source_locations_.find(owner);
        if (location == validation_source_locations_.end() ||
            location->second.revision != record->second->disk_revision_) {
            ++validation_work_.source_location_rebuilds;
            // The source authority already parsed this exact physical YAML
            // generation, including locations. Do not parse the Room again
            // merely to attach a retained diagnostic's line and column.
            auto locations = [&] {
                const auto* verified = source_authority_->verified_source(source_path);
                if (verified && verified->revision == record->second->disk_revision_ &&
                    verified->yaml)
                    return verified->yaml->locations;
                return open_yaml_source(record->second->disk_source_).locations;
            }();
            location = validation_source_locations_
                           .insert_or_assign(
                               owner, SourceLocationContribution{record->second->disk_revision_,
                                                                 std::move(locations)})
                           .first;
        }
        std::string pointer = issue.path.substr(owner.size() + 1);
        for (;;) {
            const auto found = std::find_if(
                location->second.locations.begin(), location->second.locations.end(),
                [&](const YamlSourceLocation& location) { return location.path == pointer; });
            if (found != location->second.locations.end()) {
                if (found->line) {
                    issue.line = found->line;
                    issue.column = found->column;
                }
                break;
            }
            if (pointer.empty())
                break;
            const auto split = pointer.rfind('/');
            pointer = split == std::string::npos ? "" : pointer.substr(0, split);
        }
    }
    // Stage 1 diagnostics must be navigable even when semantic errors make a
    // detached downstream projection inadmissible. The ordinary validation
    // publication fence below also covers this working YAML location pass.
    if (editor_source_observation_ && !result.diagnostics.empty()) {
        if (const auto* before = source_authority_->scoped_revisions_view())
            resolve_working_diagnostic_locations(result.diagnostics, *before, true);
    }
    // Validation can be expensive for a cold Project. Confirm that its input
    // authority did not advance while we were building the diagnostic set.
    SourceObservation final_observation;
#ifdef __linux__
    if (defer_publication_proof && (observation.authoritative || observation.scoped_authority) &&
        source_authority_->watcher_proof_available()) {
        // Entry either fenced or observed a live watcher generation; fencing
        // the healthy watcher epoch here proves no intervening mutation without
        // repeating a full source capture.
        if (fence_observed_sources()) {
            final_observation.authoritative = true;
            final_observation.scoped_authority = true;
            final_observation.unchanged = true;
        } else {
            final_observation.full_rescan = true;
        }
    } else
#endif
        final_observation = observe_sources();
    // A synchronous Windows USN journal can lose proof during a cold scan
    // because unrelated processes mutate the same volume. A successful
    // physical recovery with no byte/member delta is not itself a Project
    // diagnostic. However, the just-built contributors may have relied on
    // the revoked watcher epoch; rebuild once from the recovered authority.
    // A real changed source or a second failed recovery must still be
    // reported as a source conflict, never silently accepted.
    if (retry_recovered_authority && final_observation.full_rescan &&
        final_observation.authoritative && final_observation.delta_revisions.empty() &&
        !source_->snapshot().dirty && deleted_records_.empty() && shader_overlays_.empty() &&
        text_source_overlays_.empty())
        return validate_project(false, defer_publication_proof, false);
    if (final_observation.full_rescan ||
        (!final_observation.authoritative && !final_observation.scoped_authority)) {
        result.valid = false;
        result.diagnostics.push_back(
            {"/", "source.authority", "Project source authority was lost during validation."});
    } else if (!final_observation.delta_revisions.empty()) {
        result.valid = false;
        result.diagnostics.push_back(
            {"/", "source.revision", "Project sources changed during validation; retry."});
    }
    if (final_observation.full_rescan ||
        (!final_observation.authoritative && !final_observation.scoped_authority) ||
        !final_observation.delta_revisions.empty()) {
        if (final_observation.full_rescan ||
            (!final_observation.authoritative && !final_observation.scoped_authority))
            result.diagnostics.back().source_path = "project.yaml";
        else if (!final_observation.delta_revisions.empty())
            result.diagnostics.back().source_path = "project.yaml";
        validation_snapshot_.reset();
        return result;
    }
    validation_snapshot_ = result;
    ++validation_generation_;
    validation_shader_overlays_ = shader_overlays_;
    validation_text_source_overlays_ = text_source_overlays_;
    validation_pending_source_revisions_.clear();
    validation_pending_asset_owners_.clear();
    validation_pending_uncertain_ = false;
    return result;
}

RoomSessionSnapshot ProjectSession::snapshot() const { return snapshot_with_dirty_count(nullptr); }

RoomSessionSnapshot ProjectSession::snapshot_with_dirty_count(std::size_t* dirty_count) const
{
    count_validation_work<WorkCounter::ProjectSnapshotAssemblies>();
    ScopedValidationStageTime<WorkCounter::ProjectSnapshotMicros> snapshot_time;
    // Validation must see every admitted record; ordinary editor snapshots
    // intentionally expose only records opened or changed by the editor.
    const auto& records_ = validation_view_active_ ? validation_records_ : this->records_;
    auto state = source_->snapshot();
    const bool manifest_dirty = state.dirty;
    state.working_revision = working_revision_;
    state.dirty |= !deleted_records_.empty();
    state.dirty |= !shader_overlays_.empty();
    state.dirty |= !text_source_overlays_.empty();
    if (dirty_count)
        *dirty_count = static_cast<std::size_t>(manifest_dirty) + deleted_records_.size() +
                       shader_overlays_.size() + text_source_overlays_.size();
    const auto trait_owner = records_.find("traits");
    const auto traits_json = trait_owner == records_.end()
                                 ? traits_baseline_json_
                                 : trait_owner->second->snapshot().normalized_json;
    // Load only a referenced Variable, never reconstruct the complete Project.
    // Inspected working owners take precedence over their disk sources.
    std::map<std::string, std::optional<std::string>> referenced_variables;
    const VariableResolver resolve_variable =
        [&](std::string_view id) -> std::optional<std::string> {
        const auto key = std::string(id);
        if (const auto cached = referenced_variables.find(key);
            cached != referenced_variables.end())
            return cached->second;
        std::optional<std::string> value;
        if (deleted_records_.contains("variables/" + key)) {
            // A working deletion must not resolve the still-present disk source.
        } else if (validation_view_active_ &&
                   validation_normalized_records_.contains("variables/" + key) &&
                   !validation_normalized_records_.at("variables/" + key).normalized_json.empty()) {
            value = validation_normalized_records_.at("variables/" + key).normalized_json;
        } else if (const auto edited = records_.find("variables/" + key);
                   edited != records_.end()) {
            const auto record = edited->second->snapshot();
            if (record.valid)
                value = record.normalized_json;
        } else if (is_id(key)) {
            std::string error;
            auto record = RoomSession::open_record(root_, "variables", key, error);
            if (record) {
                const auto snapshot = record->snapshot();
                if (snapshot.valid)
                    value = snapshot.normalized_json;
            }
        }
        referenced_variables.emplace(key, value);
        return value;
    };
    std::map<std::string, std::optional<std::string>> referenced_records;
    const AuthoringRecordResolver resolve_record =
        [&](std::string_view family, std::string_view id) -> std::optional<std::string> {
        const auto owner = std::string(family) + "/" + std::string(id);
        if (const auto found = referenced_records.find(owner); found != referenced_records.end())
            return found->second;
        std::optional<std::string> value;
        if (deleted_records_.contains(owner)) {
            // Only the saved baseline still contains this record.
        } else if (validation_view_active_ && validation_normalized_records_.contains(owner) &&
                   !validation_normalized_records_.at(owner).normalized_json.empty()) {
            value = validation_normalized_records_.at(owner).normalized_json;
        } else if (const auto edited = records_.find(owner); edited != records_.end()) {
            const auto record = edited->second->snapshot();
            if (record.valid)
                value = record.normalized_json;
            else if (family == "assets") {
                const auto structural = validate_asset_source(record.source_json);
                if (structural.accepted)
                    value = structural.effective_json;
            } else
                value = character_reference_resource_source(family, record.source_json,
                                                            record.diagnostics);
        } else if (record_contracts().contains(std::string(family)) && is_id(id)) {
            std::string error;
            auto record =
                RoomSession::open_record(root_, std::string(family), std::string(id), error);
            if (record) {
                const auto snapshot = record->snapshot();
                if (snapshot.valid)
                    value = snapshot.normalized_json;
                else if (family == "assets") {
                    const auto structural = validate_asset_source(snapshot.source_json);
                    if (structural.accepted)
                        value = structural.effective_json;
                } else
                    value = character_reference_resource_source(family, snapshot.source_json,
                                                                snapshot.diagnostics);
            }
        }
        referenced_records.emplace(owner, value);
        return value;
    };
    for (const auto& [owner, session] : records_) {
        if (!validation_view_active_)
            count_validation_work<WorkCounter::EditorRecordContributionChecks>();
        if (validation_view_active_ && !validation_invalidated_owners_.contains(owner)) {
            if (const auto prior = validation_contributions_.find(owner);
                prior != validation_contributions_.end()) {
                ++validation_work_.retained_contributions;
                state.dirty |= prior->second.dirty;
                state.valid &= prior->second.valid;
                state.diagnostics.insert(state.diagnostics.end(), prior->second.diagnostics.begin(),
                                         prior->second.diagnostics.end());
                continue;
            }
        }
        if (validation_view_active_) {
            ++validation_work_.rechecked_contributions;
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
            validation_work_.rechecked_contribution_owners.insert(owner);
#endif
        }
        if (speech_owner(owner)) {
            // append_speech_diagnostics() reports sidecars together with their references.
            const bool dirty = session->snapshot().dirty;
            if (dirty_count && dirty)
                ++*dirty_count;
            state.dirty |= dirty;
            continue;
        }
        const auto owner_diagnostic_start = state.diagnostics.size();
        const bool preceding_valid = state.valid;
        state.valid = true;
        const auto record = session->snapshot();
        if (dirty_count && record.dirty)
            ++*dirty_count;
        state.dirty |= record.dirty;
        state.valid &= record.valid;
        for (auto diagnostic : record.diagnostics) {
            diagnostic.path = "/" + owner + diagnostic.path;
            state.diagnostics.push_back(std::move(diagnostic));
        }
        const auto slash = owner.find('/');
        const auto family = owner.substr(0, slash);
        if (record.valid && family == "animations") {
            const auto dependencies =
                validate_animation_dependencies(record.normalized_json, resolve_record);
            state.valid &= dependencies.accepted;
            for (auto diagnostic : dependencies.diagnostics) {
                diagnostic.path = "/" + owner + diagnostic.path;
                state.diagnostics.push_back(std::move(diagnostic));
            }
        }
        if (record.valid && family == "materials") {
            const auto material = resolve_material(owner.substr(slash + 1), record.normalized_json,
                                                   resolve_record, root_, shader_overlays_);
            state.valid &= material.accepted;
            for (auto diagnostic : material.diagnostics) {
                diagnostic.path = "/" + owner + diagnostic.path;
                state.diagnostics.push_back(std::move(diagnostic));
            }
            if (const auto compiled = material_compiler_results_.find(owner.substr(slash + 1));
                compiled != material_compiler_results_.end()) {
                state.valid &= compiled->second.accepted;
                state.diagnostics.insert(state.diagnostics.end(),
                                         compiled->second.diagnostics.begin(),
                                         compiled->second.diagnostics.end());
            }
        }
        if (record.valid && (family == "dialogues" || family == "scenes")) {
            if (family == "dialogues") {
                const auto metadata = validate_dialogue_window_metadata(record.normalized_json,
                                                                        state.normalized_json);
                state.valid &= metadata.accepted;
                for (auto diagnostic : metadata.diagnostics) {
                    diagnostic.path = "/" + owner + diagnostic.path;
                    state.diagnostics.push_back(std::move(diagnostic));
                }
            }
            const auto entrypoint = validate_dialogue_scene_entrypoint(
                family, record.normalized_json, state.normalized_json);
            state.valid &= entrypoint.accepted;
            for (auto diagnostic : entrypoint.diagnostics) {
                diagnostic.path = "/" + owner + diagnostic.path;
                state.diagnostics.push_back(std::move(diagnostic));
            }
            const auto exists = [&](std::string_view collection, std::string_view id) {
                if (!is_id(id))
                    return false;
                if (collection == "interactableInstances") {
                    const auto project = Json::parse(state.normalized_json);
                    return project.contains("interactableInstances") &&
                           project.at("interactableInstances").contains(id);
                }
                if (!record_contracts().contains(std::string(collection)))
                    return false;
                const auto owner = std::string(collection) + "/" + std::string(id);
                if (deleted_records_.contains(owner))
                    return false;
                if (records_.contains(owner))
                    return true;
                const auto file =
                    collection == "layouts"
                        ? root_ / "records" / "layouts" / std::string(id) / "layout.yaml"
                        : root_ / "records" / std::string(collection) / (std::string(id) + ".yaml");
                return std::filesystem::is_regular_file(file);
            };
            const auto dependent = validate_dialogue_scene_dependencies(
                family, record.normalized_json, resolve_record, exists);
            state.valid &= dependent.accepted;
            for (auto diagnostic : dependent.diagnostics) {
                diagnostic.path = "/" + owner + diagnostic.path;
                state.diagnostics.push_back(std::move(diagnostic));
            }
        }
        if (record.valid && (family == "verbs" || family == "interactions")) {
            const auto exists = [&](std::string_view collection, std::string_view id) {
                if (!is_id(id))
                    return false;
                if (collection == "interactableInstances") {
                    const auto project = Json::parse(state.normalized_json);
                    return project.contains("interactableInstances") &&
                           project.at("interactableInstances").contains(id);
                }
                if (!record_contracts().contains(std::string(collection)))
                    return false;
                const auto key = std::string(collection) + "/" + std::string(id);
                if (deleted_records_.contains(key))
                    return false;
                if (records_.contains(key))
                    return true;
                return std::filesystem::is_regular_file(
                    root_ / "records" / std::string(collection) / (std::string(id) + ".yaml"));
            };
            const auto dependent = validate_verb_interaction_dependencies(
                family, record.normalized_json, state.normalized_json, traits_json, resolve_record,
                exists);
            state.valid &= dependent.accepted;
            for (auto diagnostic : dependent.diagnostics) {
                diagnostic.path = "/" + owner + diagnostic.path;
                state.diagnostics.push_back(std::move(diagnostic));
            }
        }
        if (!record.normalized_json.empty() && family == "tests" &&
            !state.normalized_json.empty() && !traits_json.empty()) {
            const auto exists = [&](std::string_view collection, std::string_view id) {
                if (!is_id(id))
                    return false;
                const auto owner = std::string(collection) + "/" + std::string(id);
                if (deleted_records_.contains(owner))
                    return false;
                if (collection == "layouts")
                    return records_.contains(owner) ||
                           std::filesystem::is_regular_file(root_ / "records" / "layouts" /
                                                            std::string(id) / "layout.yaml");
                return record_contracts().contains(std::string(collection)) &&
                       (records_.contains(owner) ||
                        std::filesystem::is_regular_file(root_ / "records" /
                                                         std::string(collection) /
                                                         (std::string(id) + ".yaml")));
            };
            const auto dependent = validate_test_dependencies(
                record.normalized_json, state.normalized_json, traits_json, resolve_record, exists);
            state.valid &= dependent.accepted;
            for (auto diagnostic : dependent.diagnostics) {
                diagnostic.path = "/" + owner + diagnostic.path;
                state.diagnostics.push_back(std::move(diagnostic));
            }
        }
        std::string effective_for_traits = record.normalized_json;
        if (record.valid && slash != std::string::npos &&
            (family == "rooms" || family == "characters" || family == "interactables" ||
             family == "archetypes")) {
            const auto record_value = Json::parse(record.normalized_json);
            if (family == "archetypes") {
                const auto semantic = validate_archetype_dependencies(
                    owner.substr(slash + 1), record.normalized_json, resolve_record);
                state.valid &= semantic.accepted;
                for (auto diagnostic : semantic.diagnostics) {
                    diagnostic.path = "/" + owner + diagnostic.path;
                    state.diagnostics.push_back(std::move(diagnostic));
                }
                if (!semantic.effective_json.empty() && !traits_json.empty()) {
                    const auto traits =
                        validate_reusable_trait_configuration(Json::parse(record.normalized_json)
                                                                  .at("data")
                                                                  .at("instanceKind")
                                                                  .as<std::string>(),
                                                              semantic.effective_json, traits_json);
                    state.valid &= traits.accepted;
                    for (auto diagnostic : traits.diagnostics) {
                        diagnostic.path =
                            "/" + owner + "/data/effectiveConfiguration" + diagnostic.path;
                        state.diagnostics.push_back(std::move(diagnostic));
                    }
                }
            } else {
                const auto semantic =
                    validate_archetype_owner(family, record.normalized_json, resolve_record);
                if (!semantic.effective_json.empty())
                    effective_for_traits = semantic.effective_json;
                state.valid &= semantic.accepted;
                for (auto diagnostic : semantic.diagnostics) {
                    diagnostic.path = "/" + owner + diagnostic.path;
                    state.diagnostics.push_back(std::move(diagnostic));
                }
                if (family == "characters") {
                    const auto effective = semantic.effective_json.empty()
                                               ? record.normalized_json
                                               : semantic.effective_json;
                    if (record_value.contains("archetype") &&
                        !record_value.at("archetype").is_null() && semantic.accepted) {
                        const auto local = validate_character_local(effective);
                        state.valid &= local.accepted;
                        for (auto diagnostic : local.diagnostics) {
                            diagnostic.path = "/" + owner + diagnostic.path;
                            state.diagnostics.push_back(std::move(diagnostic));
                        }
                    }
                    const auto references =
                        validate_character_dependencies(effective, resolve_record);
                    state.valid &= references.accepted;
                    for (auto diagnostic : references.diagnostics) {
                        diagnostic.path = "/" + owner + diagnostic.path;
                        state.diagnostics.push_back(std::move(diagnostic));
                    }
                } else if (family == "interactables") {
                    const auto local = validate_interactable_definition_local(effective_for_traits);
                    state.valid &= local.accepted;
                    for (auto diagnostic : local.diagnostics) {
                        diagnostic.path = "/" + owner + diagnostic.path;
                        state.diagnostics.push_back(std::move(diagnostic));
                    }
                }
            }
        }
        if (record.valid && slash != std::string::npos && !traits_json.empty()) {
            const auto semantic = validate_property_dependencies(family, effective_for_traits,
                                                                 traits_json, resolve_variable);
            state.valid &= semantic.accepted;
            for (auto diagnostic : semantic.diagnostics) {
                diagnostic.path = "/" + owner + diagnostic.path;
                state.diagnostics.push_back(std::move(diagnostic));
            }
        }
        if (validation_view_active_) {
            validation_contributions_.insert_or_assign(
                owner,
                ValidationContribution{state.valid,
                                       record.dirty,
                                       {state.diagnostics.begin() +
                                            static_cast<std::ptrdiff_t>(owner_diagnostic_start),
                                        state.diagnostics.end()}});
        }
        state.valid &= preceding_valid;
    }
    const auto global_diagnostic_start = state.diagnostics.size();
    const bool global_input_valid = state.valid;
    if (validation_view_active_) {
        if (reuse_validation_global_contribution_ && validation_global_contribution_ &&
            validation_global_contribution_->input_valid == global_input_valid) {
            ++validation_work_.global_stage_reuses;
            state.diagnostics.insert(state.diagnostics.end(),
                                     validation_global_contribution_->diagnostics.begin(),
                                     validation_global_contribution_->diagnostics.end());
            state.valid = validation_global_contribution_->output_valid;
            append_text_source_diagnostics(state);
            return state;
        }
        ++validation_work_.global_stage_executions;
    }
    const bool traits_changed =
        trait_owner != records_.end() && trait_owner->second->snapshot().dirty;
    const bool variables_changed =
        std::any_of(records_.begin(), records_.end(), [](const auto& entry) {
            return entry.first.starts_with("variables/") && entry.second->snapshot().dirty;
        });
    std::set<std::string> changed_traits;
    std::set<std::string> changed_variables;
    if (traits_changed && !traits_json.empty()) {
        const auto before = Json::parse(traits_baseline_json_);
        const auto after = Json::parse(traits_json);
        for (const auto& entry : before.object_range())
            if (!after.contains(entry.key()) || after.at(entry.key()) != entry.value())
                changed_traits.insert(std::string(entry.key()));
        for (const auto& entry : after.object_range())
            if (!before.contains(entry.key()))
                changed_traits.insert(std::string(entry.key()));
    }
    if (variables_changed)
        for (const auto& [owner, record] : records_)
            if (owner.starts_with("variables/") && record->snapshot().dirty)
                changed_variables.insert(owner.substr(sizeof("variables/") - 1));
    std::set<std::string> affected_archetypes;
    if (!changed_traits.empty() || !changed_variables.empty()) {
        std::map<std::string, Json> archetype_sources;
        const auto directory = root_ / "records/archetypes";
        if (std::filesystem::is_directory(directory))
            for (const auto& file : std::filesystem::directory_iterator(directory))
                if (file.is_regular_file() && file.path().extension() == ".yaml") {
                    const auto id = file.path().stem().string();
                    const auto owner = "archetypes/" + id;
                    if (records_.contains(owner))
                        archetype_sources.emplace(
                            id, Json::parse(records_.at(owner)->snapshot().source_json));
                    else if (auto decoded = decoded_record(file.path()))
                        archetype_sources.emplace(id, std::move(*decoded));
                }
        // Follow inherited Archetype dependencies transitively so only the
        // consumers of edited Trait/Variable declarations need normalization.
        bool discovered = true;
        while (discovered) {
            discovered = false;
            for (const auto& [id, contents] : archetype_sources) {
                if (affected_archetypes.contains(id))
                    continue;
                const bool depends = references_any(contents, changed_traits) ||
                                     references_any(contents, changed_variables) ||
                                     references_any(contents, affected_archetypes);
                if (depends)
                    discovered |= affected_archetypes.insert(id).second;
            }
        }
    }
    // A dependency's working value can change even when none of its consumers
    // has been inspected. Resolve unopened owners lazily from their files,
    // without inserting them into the editor's working-owner inventory.
    if ((!changed_traits.empty() || !changed_variables.empty()) && !traits_json.empty()) {
        for (const auto* family : {"rooms", "characters", "interactables", "archetypes",
                                   "dialogues", "scenes", "verbs", "interactions"}) {
            const auto folder = root_ / "records" / family;
            if (!std::filesystem::is_directory(folder))
                continue;
            for (const auto& item : std::filesystem::directory_iterator(folder)) {
                if (!item.is_regular_file() || item.path().extension() != ".yaml")
                    continue;
                const auto id = item.path().stem().string();
                const auto owner = std::string(family) + "/" + id;
                if (!is_id(id) || records_.contains(owner))
                    continue;
                const auto decoded = decoded_record(item.path());
                if (!decoded || !(references_any(*decoded, changed_traits) ||
                                  references_any(*decoded, changed_variables) ||
                                  references_any(*decoded, affected_archetypes)))
                    continue;
                const auto saved = resolve_record(family, id);
                if (!saved)
                    continue;
                std::string effective = *saved;
                if (std::string_view(family) == "archetypes") {
                    const auto archetype =
                        validate_archetype_dependencies(id, *saved, resolve_record);
                    if (archetype.accepted && !archetype.effective_json.empty()) {
                        const auto kind =
                            Json::parse(*saved).at("data").at("instanceKind").as<std::string>();
                        const auto semantic = validate_reusable_trait_configuration(
                            kind, archetype.effective_json, traits_json);
                        state.valid &= semantic.accepted;
                        for (auto issue : semantic.diagnostics) {
                            issue.path = "/" + owner + "/data/effectiveConfiguration" + issue.path;
                            state.diagnostics.push_back(std::move(issue));
                        }
                    }
                    continue;
                }
                if (std::string_view(family) == "rooms" ||
                    std::string_view(family) == "characters" ||
                    std::string_view(family) == "interactables") {
                    const auto inherited = validate_archetype_owner(family, *saved, resolve_record);
                    if (inherited.accepted && !inherited.effective_json.empty())
                        effective = inherited.effective_json;
                }
                const auto semantic = validate_property_dependencies(family, effective, traits_json,
                                                                     resolve_variable);
                state.valid &= semantic.accepted;
                for (auto issue : semantic.diagnostics) {
                    issue.path = "/" + owner + issue.path;
                    state.diagnostics.push_back(std::move(issue));
                }
            }
        }
    }
    // The Manifest-owned fallback uses the same program rules as Verb and
    // Interaction records, with Manifest-relative diagnostics.
    if (!state.normalized_json.empty() && !traits_json.empty()) {
        const auto exists = [&](std::string_view family, std::string_view id) {
            if (!is_id(id) || !record_contracts().contains(std::string(family)))
                return false;
            const auto owner = std::string(family) + "/" + std::string(id);
            return records_.contains(owner) ||
                   std::filesystem::is_regular_file(root_ / "records" / std::string(family) /
                                                    (std::string(id) + ".yaml"));
        };
        const auto fallback = validate_project_interaction_program(
            state.normalized_json, traits_json, resolve_record, exists);
        state.valid &= fallback.accepted;
        state.diagnostics.insert(state.diagnostics.end(), fallback.diagnostics.begin(),
                                 fallback.diagnostics.end());
    }
    // An edited Verb can invalidate a Rule in a different (uninspected) source.
    // Inspect the dependency closure without adding those sources to the editor's
    // working-session owner list or publishing unrelated record snapshots.
    const bool inspecting_resolver =
        std::any_of(records_.begin(), records_.end(), [](const auto& entry) {
            return entry.first.starts_with("verbs/") || entry.first.starts_with("interactions/");
        });
    // A quantity, location, or presentation change does not alter the
    // static subject/Feature lookup closure. Do not traverse every authored
    // Interaction for those high-frequency Inventory edits.
    bool changed_subjects = false;
    bool changed_profile_declarations = false;
    if (manifest_dirty && !state.normalized_json.empty() &&
        !state.normalized_baseline_json.empty()) {
        const auto current_manifest = Json::parse(state.normalized_json);
        const auto baseline_manifest = Json::parse(state.normalized_baseline_json);
        for (const auto* key : {"unlocks", "profileProperties"})
            changed_profile_declarations |=
                current_manifest.contains(key) != baseline_manifest.contains(key) ||
                (current_manifest.contains(key) &&
                 current_manifest.at(key) != baseline_manifest.at(key));
        const auto current = current_manifest.contains("interactableInstances")
                                 ? current_manifest.at("interactableInstances")
                                 : Json::object();
        const auto baseline = baseline_manifest.contains("interactableInstances")
                                  ? baseline_manifest.at("interactableInstances")
                                  : Json::object();
        changed_subjects = current.size() != baseline.size();
        if (!changed_subjects)
            for (const auto& entry : current.object_range()) {
                if (!baseline.contains(entry.key()) ||
                    entry.value().at("definition") != baseline.at(entry.key()).at("definition")) {
                    changed_subjects = true;
                    break;
                }
            }
    }
    const bool changed_features =
        std::any_of(records_.begin(), records_.end(), [](const auto& entry) {
            if (entry.first != "traits" && !entry.first.starts_with("rooms/") &&
                !entry.first.starts_with("interactables/"))
                return false;
            const auto record = entry.second->snapshot();
            if (!record.dirty)
                return false;
            // A newly staged Variable has the absent-source baseline `{}`;
            // it has no prior data contract to compare against.
            if (record.disk_source_revision == "absent" || record.normalized_json.empty() ||
                record.normalized_baseline_json.empty())
                return true;
            // Compare effective values on both sides. Sparse saved YAML omits
            // defaulted features, so source-vs-effective makes every Room
            // display-name edit look like a Feature membership mutation.
            const auto before = Json::parse(record.normalized_baseline_json);
            const auto after = Json::parse(record.normalized_json);
            if (entry.first == "traits") {
                if (before.size() != after.size())
                    return true;
                for (const auto& trait : after.object_range())
                    if (!before.contains(trait.key()))
                        return true;
                return false;
            }
            const auto* old_features =
                before.contains("data") && before.at("data").contains("features")
                    ? &before.at("data").at("features")
                    : nullptr;
            const auto* new_features =
                after.contains("data") && after.at("data").contains("features")
                    ? &after.at("data").at("features")
                    : nullptr;
            if ((old_features == nullptr) != (new_features == nullptr))
                return true;
            if (!old_features)
                return false;
            const auto collect_ids = [](const Json& features) {
                std::set<std::string> ids;
                for (const auto& feature : features.array_range())
                    ids.insert(feature.at("id").as<std::string>());
                return ids;
            };
            return collect_ids(*old_features) != collect_ids(*new_features);
        });
    const bool changed_variable_types =
        std::any_of(records_.begin(), records_.end(), [](const auto& entry) {
            if (!entry.first.starts_with("variables/"))
                return false;
            const auto record = entry.second->snapshot();
            if (!record.dirty)
                return false;
            if (record.normalized_json.empty() || record.normalized_baseline_json.empty())
                return true;
            const auto prior_record = Json::parse(record.normalized_baseline_json);
            const auto next_record = Json::parse(record.normalized_json);
            if (!prior_record.contains("data") || !next_record.contains("data"))
                return true;
            const auto& before = prior_record.at("data");
            const auto& after = next_record.at("data");
            for (const auto* key : {"type", "nullable", "enumValues"})
                if (before.contains(key) != after.contains(key) ||
                    (before.contains(key) && before.at(key) != after.at(key)))
                    return true;
            return false;
        });
    const bool inspect_interactions =
        changed_subjects || changed_features || changed_variable_types || inspecting_resolver;
    if (inspect_interactions && !state.normalized_json.empty() && !traits_json.empty()) {
        const auto exists = [&](std::string_view collection, std::string_view id) {
            if (!is_id(id))
                return false;
            if (collection == "interactableInstances") {
                const auto manifest = Json::parse(state.normalized_json);
                return manifest.contains("interactableInstances") &&
                       manifest.at("interactableInstances").contains(id);
            }
            if (!record_contracts().contains(std::string(collection)))
                return false;
            const auto owner = std::string(collection) + "/" + std::string(id);
            if (deleted_records_.contains(owner))
                return false;
            return records_.contains(owner) ||
                   std::filesystem::is_regular_file(root_ / "records" / std::string(collection) /
                                                    (std::string(id) + ".yaml"));
        };
        if (!interaction_sources_) {
            interaction_sources_.emplace();
            const auto dir = root_ / "records" / "interactions";
            if (std::filesystem::is_directory(dir))
                for (const auto& entry : std::filesystem::directory_iterator(dir)) {
                    if (!entry.is_regular_file() || entry.path().extension() != ".yaml")
                        continue;
                    const auto id = entry.path().stem().string();
                    if (!is_id(id))
                        continue;
                    if (const auto source = resolve_record("interactions", id))
                        interaction_sources_->emplace_back(id, *source);
                }
            std::sort(interaction_sources_->begin(), interaction_sources_->end());
        }
        auto interactions = *interaction_sources_;
        for (auto& [id, source] : interactions)
            if (const auto edited = records_.find("interactions/" + id); edited != records_.end()) {
                const auto snapshot = edited->second->snapshot();
                if (snapshot.valid)
                    source = snapshot.normalized_json;
            }
        const bool inspect_dependents =
            changed_subjects || changed_features || changed_variable_types ||
            std::any_of(records_.begin(), records_.end(), [](const auto& entry) {
                return entry.first.starts_with("verbs/") && entry.second->snapshot().dirty;
            });
        // In the full validation view every authored Interaction is already
        // a resident validated contributor, and the typed invalidation ledger
        // has selected which ones require reevaluation. Scanning the physical
        // collection here would duplicate that work (and apply the older
        // dirty-flag heuristic instead of the normalized dependency closure).
        if (inspect_dependents && !validation_view_active_)
            for (const auto& [id, source] : interactions) {
                if (records_.contains("interactions/" + id))
                    continue;
                count_validation_work<WorkCounter::EditorUnopenedInteractionChecks>();
                const auto dependent = validate_verb_interaction_dependencies(
                    "interactions", source, state.normalized_json, traits_json, resolve_record,
                    exists);
                state.valid &= dependent.accepted;
                for (auto diagnostic : dependent.diagnostics) {
                    diagnostic.path = "/interactions/" + id + diagnostic.path;
                    state.diagnostics.push_back(std::move(diagnostic));
                }
            }
        std::sort(interactions.begin(), interactions.end());
        if (inspecting_resolver && state.valid) {
            if (!interaction_resolver_cache_ || interaction_resolver_sources_ != interactions) {
                interaction_resolver_cache_ = validate_interaction_resolver(interactions);
                interaction_resolver_sources_ = interactions;
                interaction_resolver_revision_ = working_revision_;
                interaction_resolver_owner_count_ = records_.size();
            }
            state.valid &= interaction_resolver_cache_->accepted;
            state.diagnostics.insert(state.diagnostics.end(),
                                     interaction_resolver_cache_->diagnostics.begin(),
                                     interaction_resolver_cache_->diagnostics.end());
        }
    }
    // A dirty referenced record can invalidate an unopened Test. Preserve the
    // full dependency answer without admitting those Tests as editable owners.
    const bool inspect_test_dependents =
        changed_subjects || changed_features || changed_profile_declarations ||
        std::any_of(records_.begin(), records_.end(), [](const auto& entry) {
            if (!entry.second->snapshot().dirty)
                return false;
            const auto slash = entry.first.find('/');
            const auto family = entry.first.substr(0, slash);
            if (family == "rooms") {
                const auto record = entry.second->snapshot();
                if (record.disk_source_revision != "absent" &&
                    !record.normalized_baseline_json.empty() && !record.normalized_json.empty()) {
                    auto before = Json::parse(record.normalized_baseline_json);
                    auto after = Json::parse(record.normalized_json);
                    // Authored Test dependencies inspect effective Room
                    // references, Features, and instance/Trait state. A
                    // sparse saved Room and an explicitly defaulted working
                    // Room can have identical semantics despite differing
                    // physical YAML shapes. Compare normalized values.
                    const auto remove_presentation = [](Json& value) {
                        if (!value.is_object())
                            return;
                        value.erase("label");
                        value.erase("description");
                        if (value.contains("data") && value.at("data").is_object()) {
                            value["data"].erase("displayName");
                            value["data"].erase("description");
                        }
                    };
                    remove_presentation(before);
                    remove_presentation(after);
                    if (before == after)
                        return false;
                }
            }
            return family == "traits" || family == "verbs" || family == "rooms" ||
                   family == "characters" || family == "interactables" || family == "variables" ||
                   family == "dialogues" || family == "scenes" || family == "layouts";
        });
    // The full working-validation view includes all admitted Test contributors.
    // Its typed reverse edges, including missing/removed targets, are already
    // invalidated by validate_project(). Only the editor's lazy snapshot
    // needs this unopened-owner safety fallback.
    if (inspect_test_dependents && !validation_view_active_ && !state.normalized_json.empty() &&
        !traits_json.empty()) {
        if (!test_sources_) {
            test_sources_.emplace();
            const auto dir = root_ / "records" / "tests";
            if (std::filesystem::is_directory(dir))
                for (const auto& entry : std::filesystem::directory_iterator(dir)) {
                    if (!entry.is_regular_file() || entry.path().extension() != ".yaml")
                        continue;
                    const auto id = entry.path().stem().string();
                    if (!is_id(id))
                        continue;
                    if (const auto record = resolve_record("tests", id))
                        test_sources_->emplace_back(id, *record);
                }
        }
        const auto exists = [&](std::string_view collection, std::string_view id) {
            if (!is_id(id))
                return false;
            const auto owner = std::string(collection) + "/" + std::string(id);
            if (deleted_records_.contains(owner))
                return false;
            if (collection == "layouts")
                return records_.contains(owner) ||
                       std::filesystem::is_regular_file(root_ / "records" / "layouts" /
                                                        std::string(id) / "layout.yaml");
            return record_contracts().contains(std::string(collection)) &&
                   (records_.contains(owner) ||
                    std::filesystem::is_regular_file(root_ / "records" / std::string(collection) /
                                                     (std::string(id) + ".yaml")));
        };
        for (const auto& [id, source] : *test_sources_) {
            if (records_.contains("tests/" + id))
                continue;
            count_validation_work<WorkCounter::EditorUnopenedTestChecks>();
            const auto dependent = validate_test_dependencies(source, state.normalized_json,
                                                              traits_json, resolve_record, exists);
            state.valid &= dependent.accepted;
            for (auto diagnostic : dependent.diagnostics) {
                diagnostic.path = "/tests/" + id + diagnostic.path;
                state.diagnostics.push_back(std::move(diagnostic));
            }
        }
    }
    // The localization cache incorporates dirty tracked source fragments, so
    // Asset referential checks must consume this effective model, not disk YAML.
    if (!localization_cache_) {
        if (validation_view_active_)
            ++validation_work_.localization_rebuilds;
        localization_cache_ = validate_working_localization();
        ++localization_content_generation_;
    }
    // Asset-alias dependency checking is scoped to interested owners.
    if (manifest_dirty || std::any_of(records_.begin(), records_.end(), [](const auto& entry) {
            return entry.first.starts_with("assets/");
        })) {
        const auto aliases = validate_project_asset_aliases(root_, resolve_record);
        state.valid &= aliases.accepted;
        state.diagnostics.insert(state.diagnostics.end(), aliases.diagnostics.begin(),
                                 aliases.diagnostics.end());
    }
    // Always validate the *working* localized Asset mappings: an external
    // observed i18n edit also changes semantics, even if no editor owner is
    // currently dirty or inspected. Project-localization generations are
    // already cached and the locale mapping pass never hashes binary bytes.
    if (localization_cache_->accepted) {
        const auto locales = validate_asset_localizations(root_, resolve_record,
                                                          localization_cache_->effective_json);
        state.valid &= locales.accepted;
        state.diagnostics.insert(state.diagnostics.end(), locales.diagnostics.begin(),
                                 locales.diagnostics.end());
    }
    if (localization_cache_->accepted)
        append_speech_diagnostics(state, resolve_record);
    // Optional Typography is a Project root, not a record collection. Check
    // its cross-owner references in the same global semantic generation as
    // localization and Material dependencies, including an unsaved deletion.
    if (localization_cache_->accepted) {
        Json typography = Json::object();
        typography["fontFamilies"] = Json::object();
        typography["styles"] = Json::object();
        typography["fallbackFontStack"] = Json::array();
        if (!deleted_records_.contains("typography")) {
            std::optional<RoomSessionSnapshot> source;
            if (const auto working = records_.find("typography"); working != records_.end())
                source = working->second->snapshot();
            else if (!validation_view_active_ &&
                     std::filesystem::is_regular_file(root_ / "typography.yaml")) {
                std::string error;
                if (auto disk = RoomSession::open_typography_source(root_, error))
                    source = disk->snapshot();
            }
            if (source && source->valid)
                typography = Json::parse(source->normalized_json);
            else if (source && !source->valid) {
                state.valid = false;
                for (auto diagnostic : source->diagnostics) {
                    diagnostic.path = "/typography" + diagnostic.path;
                    state.diagnostics.push_back(std::move(diagnostic));
                }
            }
        }
        const auto localization = Json::parse(localization_cache_->effective_json);
        const auto& locales = localization.at("locales");
        const auto& families = typography.at("fontFamilies");
        const auto& styles = typography.at("styles");
        const auto issue = [&](std::string path, std::string code, std::string message,
                               std::string source = "typography.yaml") {
            state.valid = false;
            state.diagnostics.push_back({std::move(path),
                                         std::move(code),
                                         std::move(message),
                                         "error",
                                         std::move(source),
                                         {},
                                         {}});
        };
        const auto family_ref = [&](const Json& value, const std::string& path,
                                    const std::string& source = "typography.yaml") {
            const auto id = value.as<std::string>();
            if (id != "sys" && !families.contains(id))
                issue(path, "typography.unknown_family", "Unknown Font Family: " + id, source);
        };
        if (families.contains("sys"))
            issue("/typography/fontFamilies/sys", "typography.reserved_family",
                  "The sys Font Family is reserved by the engine.");
        for (const auto& family : families.object_range()) {
            const auto path = "/typography/fontFamilies/" + pointer_token(family.key());
            for (const auto* field : {"regular", "bold", "italic", "boldItalic"}) {
                if (!family.value().contains(field))
                    continue;
                const auto id = family.value().at(field).at("$ref").at("id").as<std::string>();
                const auto asset = resolve_record("assets", id);
                if (!asset || Json::parse(*asset).at("data").at("kind") != "font")
                    issue(path + "/" + field, "typography.invalid_face",
                          "Font Family face must reference a font Asset: " + id);
            }
        }
        if (typography.contains("defaultFontFamily"))
            family_ref(typography.at("defaultFontFamily"), "/typography/defaultFontFamily");
        if (typography.contains("defaultStyle") &&
            !styles.contains(typography.at("defaultStyle").as<std::string>()))
            issue("/typography/defaultStyle", "typography.unknown_style",
                  "Unknown default Text Style.");
        std::size_t index = 0;
        for (const auto& font : typography.at("fallbackFontStack").array_range())
            family_ref(font, "/typography/fallbackFontStack/" + std::to_string(index++));
        for (const auto& locale : locales.object_range()) {
            if (!locale.value().contains("fontStack") || !locale.value().at("fontStack").is_array())
                continue;
            index = 0;
            for (const auto& font : locale.value().at("fontStack").array_range())
                family_ref(font,
                           "/localization/locales/" + pointer_token(locale.key()) + "/fontStack/" +
                               std::to_string(index++),
                           "i18n/project.yaml");
        }
        for (const auto& style : styles.object_range()) {
            const auto path = "/typography/styles/" + pointer_token(style.key());
            const auto& fields = style.value();
            if (fields.contains("fontFamily"))
                family_ref(fields.at("fontFamily"), path + "/fontFamily");
            if (fields.contains("localeOverrides"))
                for (const auto& locale : fields.at("localeOverrides").object_range()) {
                    const auto locale_path =
                        path + "/localeOverrides/" + pointer_token(locale.key());
                    if (!locales.contains(locale.key()))
                        issue(locale_path, "typography.unknown_locale", "Unknown Project locale.");
                    if (locale.value().contains("fontFamily"))
                        family_ref(locale.value().at("fontFamily"), locale_path + "/fontFamily");
                }
            if (fields.contains("material")) {
                const auto id =
                    fields.at("material").at("material").at("$ref").at("id").as<std::string>();
                const auto material = resolve_record("materials", id);
                if (!material) {
                    issue(path + "/material/material", "typography.unknown_material",
                          "Unknown Text Style Material: " + id);
                } else {
                    const auto effective =
                        resolve_material(id, *material, resolve_record, root_, shader_overlays_);
                    if (!effective.accepted ||
                        Json::parse(effective.effective_json).at("role") != "active-text")
                        issue(path + "/material/material", "typography.invalid_material",
                              "Text Style requires an active-text Material: " + id);
                }
            }
            std::set<std::string> visited;
            std::string current(style.key());
            while (styles.contains(current)) {
                if (!visited.insert(current).second) {
                    issue(path + "/extends", "typography.extends_cycle",
                          "Text Style inheritance cycle.");
                    break;
                }
                const auto& ancestor = styles.at(current);
                if (!ancestor.contains("extends"))
                    break;
                const auto parent = ancestor.at("extends").as<std::string>();
                if (!styles.contains(parent)) {
                    issue("/typography/styles/" + pointer_token(current) + "/extends",
                          "typography.unknown_style", "Unknown parent Text Style: " + parent);
                    break;
                }
                current = parent;
            }
        }
    }
    // Exact Instance membership is manifest-owned; its Definition and Inventory
    // owners are independent records. A dirty manifest or inspected Definition
    // invalidates the dependent inventory/quantity/containment closure.
    const bool inspected_definition =
        std::any_of(records_.begin(), records_.end(),
                    [](const auto& record) { return record.first.starts_with("interactables/"); });
    const bool inspected_inventory_owner =
        std::any_of(records_.begin(), records_.end(), [](const auto& record) {
            return record.first.starts_with("characters/") || record.first.starts_with("rooms/");
        });
    if ((manifest_dirty || inspected_definition || inspected_inventory_owner || traits_changed) &&
        !state.normalized_json.empty() && !traits_json.empty()) {
        const auto working = Json::parse(state.normalized_json);
        const auto baseline = Json::parse(state.baseline_json);
        const auto& instances = working.at("interactableInstances");
        const auto& old_instances = baseline.at("interactableInstances");
        const bool inventory_changed = working.at("inventories") != baseline.at("inventories");
        std::set<std::string> affected_instances;
        for (const auto& entry : instances.object_range()) {
            const auto id = std::string(entry.key());
            const auto definition =
                entry.value().at("definition").at("$ref").at("id").as<std::string>();
            const auto& location = entry.value().at("location");
            bool owner_inspected = false;
            if (location.at("kind") == "inventory") {
                const auto& inventory_owner = location.at("inventory").at("owner");
                const auto kind = inventory_owner.at("kind").as<std::string>();
                if (kind == "character")
                    owner_inspected = records_.contains(
                        "characters/" +
                        inventory_owner.at("character").at("$ref").at("id").as<std::string>());
                else if (kind == "room-feature")
                    owner_inspected = records_.contains(
                        "rooms/" +
                        inventory_owner.at("room").at("$ref").at("id").as<std::string>());
                else if (kind == "interactable" || kind == "interactable-feature") {
                    const auto owner_id =
                        inventory_owner.at("interactable").at("$ref").at("id").as<std::string>();
                    if (instances.contains(owner_id))
                        owner_inspected =
                            records_.contains("interactables/" + instances.at(owner_id)
                                                                     .at("definition")
                                                                     .at("$ref")
                                                                     .at("id")
                                                                     .as<std::string>());
                }
            }
            if (traits_changed || !old_instances.contains(id) ||
                old_instances.at(id) != entry.value() ||
                records_.contains("interactables/" + definition) || owner_inspected ||
                (inventory_changed && location.at("kind") == "inventory"))
                affected_instances.insert(id);
        }
        const auto exists = [&](std::string_view family, std::string_view id) {
            if (!is_id(id))
                return false;
            const auto owner = std::string(family) + "/" + std::string(id);
            if (deleted_records_.contains(owner))
                return false;
            if (records_.contains(owner))
                return true;
            if (!record_contracts().contains(std::string(family)))
                return false;
            const auto path = root_ / "records" / std::string(family) / (std::string(id) + ".yaml");
            return std::filesystem::is_regular_file(path);
        };
        const auto semantic = validate_interactable_inventory_project(
            state.normalized_json, resolve_record, traits_json, exists, affected_instances);
        state.valid &= semantic.accepted;
        state.diagnostics.insert(state.diagnostics.end(), semantic.diagnostics.begin(),
                                 semantic.diagnostics.end());
    }
    if (!localization_cache_) {
        localization_cache_ = validate_working_localization();
        ++localization_content_generation_;
    }
    state.valid &= localization_cache_->accepted;
    state.diagnostics.insert(state.diagnostics.end(), localization_cache_->diagnostics.begin(),
                             localization_cache_->diagnostics.end());
    if (localization_source_lock_ && localization_cache_->accepted &&
        Json::parse(localization_cache_->effective_json).at("sourceLocale") !=
            *localization_source_lock_) {
        Diagnostic issue{"/localization/sourceLocale", "semantic.localization.lock-source",
                         "Source locale cannot change after substantive localization work exists."};
        issue.source_path = "i18n/project.yaml";
        state.valid = false;
        state.diagnostics.push_back(std::move(issue));
    }
    if (validation_view_active_) {
        validation_global_contribution_ = GlobalValidationContribution{
            global_input_valid,
            state.valid,
            {state.diagnostics.begin() + static_cast<std::ptrdiff_t>(global_diagnostic_start),
             state.diagnostics.end()}};
    }
    append_text_source_diagnostics(state);
    return state;
}

void ProjectSession::append_text_source_diagnostics(RoomSessionSnapshot& state) const
{
    std::set<std::string> named_messages;
    std::map<std::string, std::vector<std::string>> named_message_arguments;
    if (localization_cache_ && localization_cache_->accepted) {
        const auto localization = Json::parse(localization_cache_->effective_json);
        if (localization.contains("messages"))
            for (const auto& entry : localization.at("messages").object_range()) {
                const auto& message = entry.value();
                if (message.contains("kind") && message.at("kind") == "named" &&
                    message.contains("key") && message.at("key").is_string()) {
                    const auto key = message.at("key").as<std::string>();
                    named_messages.insert(key);
                    std::vector<std::string> arguments;
                    if (message.contains("arguments"))
                        for (const auto& argument : message.at("arguments").object_range())
                            arguments.emplace_back(argument.key());
                    std::sort(arguments.begin(), arguments.end());
                    named_message_arguments.insert_or_assign(key, std::move(arguments));
                }
            }
    }
    for (const auto& [path, analysis] : source_analyses()) {
        const auto owners = text_source_owners_.find(path);
        if (owners == text_source_owners_.end())
            continue;
        // Analyze only actual Lua/RML execution surfaces owned by the Project.
        // The native source cache retains lexical evidence across edits.
        if (!state.normalized_json.empty()) {
            auto profile_issues = validate_profile_lua_references(state.normalized_json, analysis);
            for (const auto& owner : owners->second)
                for (auto issue : profile_issues) {
                    issue.path = inline_source_diagnostic_paths_.contains(path)
                                     ? inline_source_diagnostic_paths_.at(path)
                                     : source_diagnostic_owner(path, owner);
                    state.valid = false;
                    state.diagnostics.push_back(std::move(issue));
                }
        }
        for (const auto& owner : owners->second)
            for (auto issue : analysis.diagnostics) {
                issue.path = inline_source_diagnostic_paths_.contains(path)
                                 ? inline_source_diagnostic_paths_.at(path)
                                 : source_diagnostic_owner(analysis.source_path, owner);
                state.valid &= issue.severity != "error";
                state.diagnostics.push_back(std::move(issue));
            }
        for (const auto& owner : owners->second)
            for (const auto& occurrence : analysis.messages) {
                if (occurrence.kind != "named" || !localization_cache_ ||
                    !localization_cache_->accepted || named_messages.contains(occurrence.source) ||
                    is_localization_system_message_key(occurrence.source))
                    continue;
                Diagnostic issue{inline_source_diagnostic_paths_.contains(path)
                                     ? inline_source_diagnostic_paths_.at(path)
                                     : source_diagnostic_owner(path, owner),
                                 "authoring.localization.lua_named_message_missing",
                                 "Text.msg references unknown named Message '" + occurrence.source +
                                     "'."};
                issue.source_path = path;
                issue.line = occurrence.line;
                issue.column = occurrence.column;
                state.diagnostics.push_back(std::move(issue));
                state.valid = false;
            }
        for (const auto& owner : owners->second)
            for (const auto& occurrence : analysis.messages) {
                if (occurrence.kind != "named" || !occurrence.lua_call)
                    continue;
                const auto expected = named_message_arguments.find(occurrence.source);
                if (expected == named_message_arguments.end())
                    continue;
                std::string code, message;
                if (!expected->second.empty() && !occurrence.has_runtime_arguments) {
                    code = "authoring.localization.lua_message_arguments_missing";
                    message =
                        "Text.msg('" + occurrence.source + "') requires runtime Message arguments.";
                } else if (occurrence.runtime_argument_names &&
                           *occurrence.runtime_argument_names != expected->second) {
                    code = "authoring.localization.lua_message_arguments_mismatch";
                    message =
                        "Text.msg('" + occurrence.source +
                        "') literal argument table must match its declared Message arguments.";
                }
                if (!code.empty()) {
                    Diagnostic issue{inline_source_diagnostic_paths_.contains(path)
                                         ? inline_source_diagnostic_paths_.at(path)
                                         : source_diagnostic_owner(path, owner),
                                     code, message};
                    issue.source_path = path;
                    issue.line = occurrence.line;
                    issue.column = occurrence.column;
                    state.valid = false;
                    state.diagnostics.push_back(std::move(issue));
                }
            }
        for (const auto& owner : owners->second) {
            if (!owner.starts_with("layouts/") || !path.ends_with(".rml"))
                continue;
            const auto declared = layout_declared_scripts_.find(owner);
            for (const auto& reference : analysis.references) {
                if (reference.kind == "stylesheet") {
                    const auto href = trim_ecmascript(reference.target);
                    std::string resolved;
                    if (href.starts_with("project:/"))
                        resolved = href.substr(sizeof("project:/") - 1);
                    else if (!href.empty() && href.front() != '/' && href.find(':') == href.npos)
                        resolved = (std::filesystem::path(path).parent_path() / href)
                                       .lexically_normal()
                                       .generic_string();
                    const auto declared_source = text_source_owners_.find(resolved);
                    if (!resolved.empty() && !resolved.starts_with("../") &&
                        !std::filesystem::path(resolved).is_absolute() &&
                        resolved.ends_with(".rcss") &&
                        declared_source != text_source_owners_.end() &&
                        declared_source->second.contains(owner) &&
                        text_source_paths_.contains(resolved))
                        continue;
                    Diagnostic issue{inline_source_diagnostic_paths_.contains(path)
                                         ? inline_source_diagnostic_paths_.at(path)
                                         : source_diagnostic_owner(path, owner),
                                     "authoring.rml.external_stylesheet_unresolved",
                                     "RML stylesheet '" + reference.target +
                                         "' does not resolve to a declared Project source.",
                                     "warning"};
                    issue.source_path = path;
                    issue.line = reference.line;
                    issue.column = reference.column;
                    state.diagnostics.push_back(std::move(issue));
                    continue;
                }
                if (reference.kind != "script")
                    continue;
                std::string resolved = trim_ecmascript(reference.target);
                if (resolved.starts_with("project:/"))
                    resolved.erase(0, sizeof("project:/") - 1);
                // Layout file-mode RML has no referenced Asset containing path,
                // so only Project-absolute script dependencies are admissible.
                if (declared != layout_declared_scripts_.end() &&
                    declared->second.contains(resolved) && text_source_paths_.contains(resolved))
                    continue;
                Diagnostic issue{inline_source_diagnostic_paths_.contains(path)
                                     ? inline_source_diagnostic_paths_.at(path)
                                     : source_diagnostic_owner(path, owner),
                                 "authoring.lua.external_source_unresolved",
                                 "RML script '" + reference.target +
                                     "' does not resolve to exactly one declared dependency.",
                                 "warning"};
                issue.source_path = path;
                issue.line = reference.line;
                issue.column = reference.column;
                state.diagnostics.push_back(std::move(issue));
            }
        }
    }
}

std::vector<SpeechSidecarSource> ProjectSession::speech_sidecar_sources() const
{
    std::vector<SpeechSidecarSource> result;
    std::error_code error;
    if (std::filesystem::is_directory(root_ / speech_directory, error))
        for (const auto& entry : std::filesystem::directory_iterator(root_ / speech_directory)) {
            const auto path = entry.path().lexically_relative(root_).generic_string();
            const auto asset = speech_sidecar_asset(path);
            const auto owner = std::string(speech_owner_prefix) + asset;
            if (asset.empty() || records_.contains(owner) || deleted_records_.contains(owner))
                continue;
            if (const auto* verified = source_authority_->verified_source(path))
                result.push_back({asset, verified->bytes});
            else if (std::filesystem::is_regular_file(root_ / path, error))
                result.push_back({asset, read_bytes(root_ / path)});
        }
    for (auto record = records_.lower_bound(std::string(speech_owner_prefix));
         record != records_.end() && speech_owner(record->first); ++record)
        result.push_back({record->second->room_id_, record->second->working_json_});
    std::ranges::sort(result, {}, &SpeechSidecarSource::asset);
    return result;
}

std::string ProjectSession::speech_recording_fingerprint(const std::string& path) const
{
    const auto* revisions = source_authority_->scoped_revisions_view();
    const auto physical = revisions ? revisions->find(path) : decltype(revisions->end()){};
    const bool known = revisions && physical != revisions->end();
    if (const auto cached = speech_recordings_.find(path);
        known && cached != speech_recordings_.end() && cached->second.first == physical->second)
        return cached->second.second;
    std::error_code missing;
    if (!std::filesystem::is_regular_file(root_ / path, missing))
        return {}; // The Asset check reports a missing file.
    auto fingerprint = exact_source_revision(read_bytes(root_ / path));
    if (known)
        speech_recordings_.insert_or_assign(path, std::pair{physical->second, fingerprint});
    return fingerprint;
}

std::string ProjectSession::speech_text(std::uint64_t expected_revision,
                                        const std::string& audio_asset, const std::string& dialogue,
                                        const std::string& line, const std::string& voice_cue,
                                        const std::string& text_locale)
{
    Json result = Json::object();
    result["workingRevision"] = working_revision_;
    result["speechText"] = Json::null();
    result["error"] = Json::null();
    const auto fail = [&](std::string message) {
        result["error"] = std::move(message);
        return result.to_string();
    };
    if (expected_revision != working_revision_)
        return fail("The Project changed during this request.");
    if (!localization_cache_)
        localization_cache_ = validate_working_localization();
    if (!localization_cache_->accepted)
        return fail("The Project localization is not valid.");
    const auto resolve = [&](std::string_view family,
                             std::string_view id) -> std::optional<std::string> {
        const auto owner = std::string(family) + "/" + std::string(id);
        if (deleted_records_.contains(owner) || !is_id(id))
            return std::nullopt;
        RoomSessionSnapshot record;
        if (const auto edited = records_.find(owner); edited != records_.end()) {
            record = edited->second->snapshot();
        } else {
            std::string error;
            const auto saved =
                RoomSession::open_record(root_, std::string(family), std::string(id), error);
            if (!saved)
                return std::nullopt;
            record = saved->snapshot();
        }
        return record.valid ? std::optional(record.normalized_json) : std::nullopt;
    };
    const auto asset = resolve("assets", audio_asset);
    if (!asset)
        return fail("The Audio Asset does not exist or is not valid.");
    const auto data = Json::parse(*asset).at("data");
    if (data.at("kind") != "audio")
        return fail("The Asset is not an Audio Asset.");
    const auto recording =
        speech_recording_fingerprint(data.at("source").at("path").as<std::string>());
    if (recording.empty())
        return fail("The recording file does not exist.");
    SpeechProject project(localization_cache_->effective_json, resolve);
    const auto& cues = project.voice_cues(dialogue);
    const auto cue = std::ranges::find_if(
        cues, [&](const auto& item) { return item.line == line && item.cue == voice_cue; });
    if (cue == cues.end())
        return fail("The Dialogue, Line or Voice Cue does not exist.");
    std::string error;
    const auto text = project.realize(*cue, text_locale, error);
    if (!text)
        return fail(std::move(error));
    Json value = Json::object();
    value["units"] = Json::array();
    for (const auto& unit : text->units)
        value["units"].push_back(unit);
    value["spanStart"] = text->start;
    value["lineLength"] = text->line_length;
    value["displayFingerprint"] = text->display_fingerprint;
    value["spokenFingerprint"] = text->spoken_fingerprint;
    value["recordingFingerprint"] = recording;
    result["speechText"] = std::move(value);
    return result.to_string();
}

void ProjectSession::append_speech_diagnostics(
    RoomSessionSnapshot& state,
    const std::function<std::optional<std::string>(std::string_view, std::string_view)>& resolve)
    const
{
    const auto read = [&](const std::string& path) -> std::optional<std::string> {
        if (const auto* verified = source_authority_->verified_source(path))
            return verified->bytes;
        std::error_code error;
        if (!std::filesystem::is_regular_file(root_ / path, error))
            return std::nullopt;
        return read_bytes(root_ / path);
    };
    SpeechValidationInput input;
    std::error_code error;
    input.sidecars = speech_sidecar_sources();

    // Look at the source text first, so that a Project without timing normalizes no extra record.
    const auto mentioning = [&](const std::string& family, std::string_view field) {
        std::set<std::string> result;
        const auto directory = root_ / "records" / family;
        const auto prefix = family + "/";
        if (std::filesystem::is_directory(directory, error))
            for (const auto& entry : std::filesystem::directory_iterator(directory)) {
                const auto id = entry.path().stem().string();
                if (entry.path().extension() != ".yaml" || records_.contains(prefix + id) ||
                    deleted_records_.contains(prefix + id))
                    continue;
                const auto bytes = read("records/" + prefix + id + ".yaml");
                if (bytes && bytes->find(field) != std::string::npos)
                    result.insert(id);
            }
        for (auto record = records_.lower_bound(prefix);
             record != records_.end() && record->first.starts_with(prefix); ++record)
            if (!deleted_records_.contains(record->first) &&
                record->second->snapshot().source_json.find(field) != std::string::npos)
                result.insert(record->first.substr(prefix.size()));
        return result;
    };
    std::map<std::string, std::string> recordings;
    for (const auto& id : mentioning("assets", "speechSidecar"))
        if (const auto record = resolve("assets", id)) {
            const auto data = Json::parse(*record).at("data");
            if (!data.contains("speechSidecar"))
                continue;
            input.declared_assets.insert(id);
            recordings.emplace(id, data.at("source").at("path").as<std::string>());
        }
    input.dialogues = mentioning("dialogues", "revealSync");
    if (input.sidecars.empty() && input.declared_assets.empty() && input.dialogues.empty())
        return;
    input.recording_fingerprint = [&](const std::string& asset) {
        return speech_recording_fingerprint(recordings.at(asset));
    };
    SpeechProject project(localization_cache_->effective_json, resolve);
    const auto speech = validate_project_speech(project, input);
    state.valid &= speech.accepted;
    state.diagnostics.insert(state.diagnostics.end(), speech.diagnostics.begin(),
                             speech.diagnostics.end());
}

std::map<std::string, std::string> ProjectSession::staged_layout_text_sources() const
{
    std::map<std::string, std::string> staged;
    for (const auto& [owner, session] : records_) {
        if (!owner.starts_with("layouts/") || session->disk_revision_ != "absent")
            continue;
        const auto directory = "records/" + owner + "/";
        for (const auto& [extension, content] : session->layout_companion_sources_)
            if (extension == "rml" || extension == "rcss" || extension == "lua")
                staged.emplace(directory + "layout." + extension, content);
    }
    return staged;
}

const std::map<std::string, SourceAnalysis>& ProjectSession::source_analyses() const
{
    const auto staged_sources = staged_layout_text_sources();
    for (const auto& path : text_source_paths_) {
        if (path.starts_with("records/") && path.ends_with(".yaml"))
            continue; // Raw recovery YAML is not a Lua/RML/RCSS text-analysis input.
        const auto overlay = text_source_overlays_.find(path);
        const auto inlined = inline_text_sources_.find(path);
        const auto cached = text_analysis_cache_.find(path);
        // These are resident strings, not filesystem observations. An exact
        // byte comparison against the already analyzed text establishes
        // whether its cached revision/diagnostics remain usable without
        // hashing every unchanged inline Layout source on each validation.
        const auto* effective_text = inlined != inline_text_sources_.end()    ? &inlined->second
                                     : overlay != text_source_overlays_.end() ? &overlay->second
                                                                              : nullptr;
        if (effective_text && cached != text_analysis_cache_.end() &&
            cached->second.source_text == *effective_text)
            continue;
        const auto expected =
            inlined != inline_text_sources_.end()    ? exact_source_revision(inlined->second)
            : overlay == text_source_overlays_.end() ? text_disk_revisions_.at(path)
                                                     : exact_source_revision(overlay->second);
        if (cached != text_analysis_cache_.end() && cached->second.source_revision == expected)
            continue;
        const auto source = inlined != inline_text_sources_.end()    ? inlined->second
                            : overlay == text_source_overlays_.end() ? read_bytes(root_ / path)
                                                                     : overlay->second;
        // Retain native lexical/recognized references with the validation
        // analysis; graph publication must not tokenize these bytes again.
        text_analysis_cache_.insert_or_assign(path, analyze_project_text(path, source, true));
    }
    for (const auto& [path, content] : staged_sources) {
        if (const auto cached = text_analysis_cache_.find(path);
            cached != text_analysis_cache_.end() && cached->second.source_text == content)
            continue;
        const auto revision = exact_source_revision(content);
        if (const auto cached = text_analysis_cache_.find(path);
            cached != text_analysis_cache_.end() && cached->second.source_revision == revision)
            continue;
        text_analysis_cache_.insert_or_assign(path, analyze_project_text(path, content, true));
    }
    for (auto it = text_analysis_cache_.begin(); it != text_analysis_cache_.end();) {
        if (!text_source_paths_.contains(it->first) && !staged_sources.contains(it->first))
            it = text_analysis_cache_.erase(it);
        else
            ++it;
    }
    return text_analysis_cache_;
}

const SourceAnalysis& ProjectSession::localization_inline_analysis(std::string_view path,
                                                                   std::string_view source) const
{
    const auto key = std::string(path);
    if (const auto analyzed = text_analysis_cache_.find(key);
        analyzed != text_analysis_cache_.end() && analyzed->second.source_text == source)
        return analyzed->second;
    const auto found = localization_inline_analysis_cache_.find(key);
    if (found != localization_inline_analysis_cache_.end() && found->second.source_text == source)
        return found->second;
    return localization_inline_analysis_cache_
        .insert_or_assign(key, analyze_project_text(key, source))
        .first->second;
}

const std::string* ProjectSession::cached_localization_record(std::string_view owner,
                                                              std::string_view normalized,
                                                              std::string_view dependencies) const
{
    const auto found = localization_record_cache_.find(std::string(owner));
    if (found == localization_record_cache_.end() || found->second.normalized != normalized ||
        found->second.dependencies != dependencies)
        return nullptr;
    ++localization_record_cache_hits_;
    return &found->second.output;
}

void ProjectSession::store_localization_record(std::string owner, std::string normalized,
                                               std::string dependencies, std::string output) const
{
    localization_record_cache_.insert_or_assign(
        std::move(owner),
        LocalizationRecordCache{std::move(normalized), std::move(dependencies), std::move(output)});
}

const std::set<std::string>*
ProjectSession::cached_localization_source_paths(std::string_view owner,
                                                 std::string_view normalized) const
{
    const auto found = localization_source_paths_cache_.find(std::string(owner));
    if (found == localization_source_paths_cache_.end() || found->second.normalized != normalized)
        return nullptr;
    ++localization_source_path_cache_hits_;
    return &found->second.paths;
}

void ProjectSession::store_localization_source_paths(std::string owner, std::string normalized,
                                                     std::set<std::string> paths) const
{
    localization_source_paths_cache_.insert_or_assign(
        std::move(owner), LocalizationSourcePathsCache{std::move(normalized), std::move(paths)});
}

void ProjectSession::index_text_owner(std::string_view owner, std::string_view raw_json)
{
    const auto key = std::string(owner);
    // Disk validation can materialize a saved record while a working
    // deletion is pending. Its source ownership must not resurrect.
    if (deleted_records_.contains(key))
        raw_json = "{}";
    auto& graph_inputs = graph_text_owner_inputs_[key];
    auto previous_inputs = std::move(graph_inputs);
    graph_inputs.clear();
    const auto mark_graph_changes = [&] {
        for (const auto& [path, content] : previous_inputs)
            if (!graph_inputs.contains(path) || graph_inputs.at(path) != content)
                graph_pending_text_paths_.insert(path);
        for (const auto& [path, content] : graph_inputs)
            if (!previous_inputs.contains(path) || previous_inputs.at(path) != content)
                graph_pending_text_paths_.insert(path);
    };
    const auto previous = indexed_text_sources_.find(key);
    if (previous == indexed_text_sources_.end() || previous->second != raw_json) {
        indexed_text_sources_.insert_or_assign(key, std::string(raw_json));
        localization_cache_.reset();
    }
    layout_declared_scripts_.erase(key);
    for (auto it = asset_text_consumers_.begin(); it != asset_text_consumers_.end();) {
        it->second.erase(key);
        if (it->second.empty())
            it = asset_text_consumers_.erase(it);
        else
            ++it;
    }
    const auto inline_prefix = "inline/" + key + "/";
    for (auto it = inline_text_sources_.begin(); it != inline_text_sources_.end();) {
        if (it->first.starts_with(inline_prefix)) {
            text_source_paths_.erase(it->first);
            inline_source_diagnostic_paths_.erase(it->first);
            it = inline_text_sources_.erase(it);
        } else
            ++it;
    }
    for (auto it = text_source_owners_.begin(); it != text_source_owners_.end();) {
        it->second.erase(key);
        if (it->second.empty())
            it = text_source_owners_.erase(it);
        else
            ++it;
    }
    auto record = Json::parse(raw_json);
    if (!record.is_object() || !record.contains("data") || !record.at("data").is_object()) {
        mark_graph_changes();
        return;
    }
    expand_yaml_text_fields(record, owner.substr(0, owner.find('/')));
    const auto& data = record.at("data");
    std::map<std::string, std::string> inlined;
    collect_inline_lua(data, "/" + key + "/data", inlined);
    const auto index_inline = [&](const std::string& pointer, const std::string& text,
                                  std::string_view extension) {
        const auto virtual_path =
            "inline/" + key + pointer.substr(key.size() + 1) + std::string(extension);
        inline_text_sources_.insert_or_assign(virtual_path, text);
        graph_inputs.emplace(virtual_path, text);
        inline_source_diagnostic_paths_.insert_or_assign(virtual_path, pointer);
        text_source_paths_.insert(virtual_path);
        text_source_owners_[virtual_path].insert(key);
    };
    for (const auto& [pointer, text] : inlined)
        index_inline(pointer, text, ".lua");
    if (owner.starts_with("layouts/")) {
        for (const auto* channel : {"lua", "rml"}) {
            if (!data.contains(channel) || !data.at(channel).is_object())
                continue;
            const auto& source = data.at(channel);
            if (source.contains("sourceMode") && source.at("sourceMode") == "inline" &&
                source.contains("sourceText") && source.at("sourceText").is_string())
                index_inline("/" + key + "/data/" + channel + "/sourceText",
                             source.at("sourceText").as<std::string>(), std::string(".") + channel);
        }
    }
    const auto track = [&](std::string_view path) {
        if (analyzable_text_path(path) && !path.starts_with("/") &&
            path.find("..") == std::string_view::npos) {
            text_source_owners_[std::string(path)].insert(key);
            graph_inputs.try_emplace(std::string(path));
        }
    };
    const auto track_asset = [&](std::string_view asset_id) {
        if (!is_id(asset_id))
            return;
        const auto id = std::string(asset_id);
        asset_text_consumers_[id].insert(key);
        const auto asset = [&]() -> std::optional<std::string> {
            if (deleted_records_.contains("assets/" + id))
                return std::nullopt;
            if (const auto edited = records_.find("assets/" + id); edited != records_.end()) {
                const auto state = edited->second->snapshot();
                if (state.valid)
                    return state.normalized_json;
            }
            const auto path = root_ / "records/assets" / (id + ".yaml");
            // Filesystem reads are cheap but cannot be skipped here: unlike an
            // already observed Project generation, this resolver may run on an
            // independent editor action before the next source observation.
            std::optional<std::string> revision;
            try {
                revision = source_revision_or_absent(path);
            } catch (const std::exception&) {
                // Preserve the ordinary scoped RoomSession read diagnostic.
            }
            if (revision) {
                if (const auto hit = indexed_asset_sources_.find(id);
                    hit != indexed_asset_sources_.end() && hit->second.revision == *revision &&
                    hit->second.normalized &&
                    validate_asset_local(*hit->second.normalized, root_).accepted)
                    return hit->second.normalized;
            }
            std::string error;
            auto saved = RoomSession::open_record(root_, "assets", id, error);
            const auto value = saved && saved->snapshot().valid
                                   ? std::optional<std::string>(saved->snapshot().normalized_json)
                                   : std::nullopt;
            // The pre-read revision must actually be the one admitted by the
            // session. Never publish a stale key after a concurrent rewrite.
            if (revision && value && saved->snapshot().disk_source_revision == *revision)
                indexed_asset_sources_.insert_or_assign(id, IndexedAsset{*revision, value});
            else
                indexed_asset_sources_.erase(id);
            return value;
        }();
        if (!asset)
            return;
        const auto parsed = Json::parse(*asset);
        const auto& source = parsed.at("data").at("source");
        if (source.is_object() && source.contains("type") && source.at("type") == "project-file" &&
            source.contains("path") && source.at("path").is_string())
            track(source.at("path").as<std::string>());
    };
    if (owner.starts_with("scripts/")) {
        if (data.contains("source") && data.at("source").is_object()) {
            const auto& source = data.at("source");
            if (source.contains("kind") && source.at("kind") == "project-file" &&
                source.contains("path") && source.at("path").is_string())
                track(source.at("path").as<std::string>());
        }
    } else if (owner.starts_with("layouts/")) {
        const auto id = owner.substr(sizeof("layouts/") - 1);
        for (const auto* channel : {"rml", "rcss", "lua"}) {
            if (data.contains(channel) && data.at(channel).is_object() &&
                data.at(channel).contains("sourceMode") &&
                data.at(channel).at("sourceMode") == "file")
                track("records/layouts/" + std::string(id) + "/layout." + channel);
            if (data.contains(channel) && data.at(channel).is_object() &&
                data.at(channel).contains("sourceMode") &&
                data.at(channel).at("sourceMode") == "asset" &&
                data.at(channel).contains("sourceAsset")) {
                const auto& source = data.at(channel).at("sourceAsset");
                if (source.is_string())
                    track_asset(source.as<std::string>());
                else if (source.is_object() && source.contains("$ref"))
                    track_asset(source.at("$ref").at("id").as<std::string>());
            }
        }
        if (data.contains("dependencies") && data.at("dependencies").is_object()) {
            const auto& dependencies = data.at("dependencies");
            if (dependencies.contains("scripts") && dependencies.at("scripts").is_array())
                for (const auto& entry : dependencies.at("scripts").array_range())
                    if (entry.is_string()) {
                        layout_declared_scripts_[key].insert(entry.as<std::string>());
                        track(entry.as<std::string>());
                    }
            for (const char* kind : {"templates", "stylesheets"})
                if (dependencies.contains(kind) && dependencies.at(kind).is_array())
                    for (const auto& ref : dependencies.at(kind).array_range())
                        if (ref.is_string())
                            track_asset(ref.as<std::string>());
                        else if (ref.is_object() && ref.contains("$ref"))
                            track_asset(ref.at("$ref").at("id").as<std::string>());
        }
    }
    mark_graph_changes();
}

void ProjectSession::reindex_asset_consumers(std::string_view asset_id)
{
    const auto found = asset_text_consumers_.find(std::string(asset_id));
    if (found == asset_text_consumers_.end())
        return;
    const auto consumers = found->second;
    for (const auto& owner : consumers) {
        if (const auto opened = records_.find(owner); opened != records_.end()) {
            index_text_owner(owner, opened->second->snapshot().source_json);
            continue;
        }
        const auto split = owner.find('/');
        if (split == std::string::npos)
            continue;
        const auto path =
            root_ / "records" / owner.substr(0, split) / owner.substr(split + 1) / "layout.yaml";
        if (const auto decoded = decoded_record(path))
            index_text_owner(owner, decoded->to_string());
    }
}

SourceObservation ProjectSession::observe_sources()
{
    auto observed = source_authority_->observe();
    if (editor_source_observation_)
        for (const auto& [path, revision] : observed.delta_revisions)
            pending_editor_source_revisions_.insert_or_assign(path, revision);
    // A clean-ledger hit intentionally defers materializing its contributor
    // graph while the sources are unchanged. On the first physical mutation,
    // however, the old YAML owners must be available *before* we decide
    // whether a Room/Map edit is presentation-only for localization. Hydrating
    // later in validate_project() would classify a harmless label edit as an
    // unknown semantic change and rebuild global, Lua and font stages.
    if (pending_clean_hydration_ &&
        (observed.full_rescan || !observed.authoritative || !observed.delta.added.empty() ||
         !observed.delta.changed.empty() || !observed.delta.removed.empty()))
        hydrate_clean_validation();
    const bool physical_source_delta = !observed.delta.added.empty() ||
                                       !observed.delta.changed.empty() ||
                                       !observed.delta.removed.empty();
    if (!observed.authoritative || physical_source_delta) {
        note_disk_cache_change();
    } else if (observed.full_rescan) {
        // The old watcher epoch was lost, but a complete, stable physical
        // capture proved exactly the previous source generation. The deferred
        // stage builder still describes those bytes. Keep it until the
        // independent exact-Asset publication proof rather than silently
        // publishing a stage-less cache on the next quiet tick.
        cache_maintenance_pending_ = true;
        cache_next_maintenance_attempt_ = {};
    }
    for (const auto& path : source_authority_->affected_asset_records(observed.delta)) {
        constexpr std::string_view prefix = "records/";
        if (path.starts_with(prefix) && path.ends_with(".yaml")) {
            const auto owner = path.substr(prefix.size(), path.size() - prefix.size() - 5);
            validation_pending_asset_owners_.insert(owner);
            graph_pending_asset_owners_.insert(owner);
        }
    }
    for (const auto& [path, revision] : observed.delta_revisions)
        validation_pending_source_revisions_.insert_or_assign(path, revision);
    for (const auto& [path, revision] : observed.delta_revisions)
        graph_pending_source_revisions_.insert_or_assign(path, revision);
    // A separate watcher poll may consume the coverage-loss event before the
    // next clean-validation request. Keep that revocation pending even if the
    // full rescan re-established physical authority without a byte delta.
    if (observed.full_rescan) {
        // An uncertain watcher interval invalidates *all* retained physical
        // byte proofs, even if an Asset's size and mtime appear unchanged.
        exact_asset_proofs_.clear();
        // This is a Project-session-wide invalidation, not just a flag for the
        // cache-import path. Already-warm sessions must revoke their resident
        // contributors before they can claim to have revalidated this source.
        validation_snapshot_.reset();
        validation_source_revisions_.clear();
        validation_contributions_.clear();
        validation_spatial_contributions_.clear();
        validation_spatial_cursor_settings_.clear();
        validation_normalized_records_.clear();
        validation_reference_consumers_.clear();
    }
    if (observed.full_rescan || (!observed.authoritative && !observed.scoped_authority))
        validation_pending_uncertain_ = true;
    bool text_localization_changed = false;
    for (const auto& [path, revision] : observed.delta_revisions) {
        if (!analyzable_text_path(path))
            continue;
        const auto old = text_analysis_cache_.find(path);
        const bool had_old = old != text_analysis_cache_.end();
        const bool old_managed = had_old && text_affects_localization(old->second);
        bool new_managed = false;
        if (revision != "absent") {
            if (const auto* verified = source_authority_->verified_source(path)) {
                auto analyzed = analyze_project_text(path, verified->bytes, true);
                new_managed = text_affects_localization(analyzed);
                if (!text_source_overlays_.contains(path))
                    text_analysis_cache_.insert_or_assign(path, std::move(analyzed));
            } else
                new_managed = true; // An unproven source cannot retain its old projection.
        }
        // A cold or unindexed prior source cannot prove absence of managed
        // messages. Added sources have no prior localization contribution.
        const bool added = std::find(observed.delta.added.begin(), observed.delta.added.end(),
                                     path) != observed.delta.added.end();
        text_localization_changed |= old_managed || new_managed || (!had_old && !added) ||
                                     text_source_overlays_.contains(path);
    }
    if (observed.authoritative || observed.scoped_authority) {
        for (const auto& path : observed.delta.removed) {
            text_source_paths_.erase(path);
            text_disk_revisions_.erase(path);
            text_analysis_cache_.erase(path);
        }
        for (const auto& [path, revision] : observed.delta_revisions) {
            if (!analyzable_text_path(path) || revision == "absent")
                continue;
            text_source_paths_.insert(path);
            text_disk_revisions_.insert_or_assign(path, revision);
            if (const auto analyzed = text_analysis_cache_.find(path);
                analyzed != text_analysis_cache_.end() &&
                analyzed->second.source_revision != revision)
                text_analysis_cache_.erase(analyzed);
        }
    }
    const auto changed_localization = [](const std::vector<std::string>& paths) {
        return std::any_of(paths.begin(), paths.end(),
                           [](const auto& path) { return path.starts_with("i18n/"); });
    };
    const auto source_contributes = [](const std::vector<std::string>& paths) {
        return std::any_of(paths.begin(), paths.end(), [](const auto& path) {
            return path.starts_with("records/") && path.ends_with(".yaml");
        });
    };
    const auto presentation_only_source = [&](const std::string& path) {
        // Only Room and Map top-level label/description edits qualify. Other
        // record fields, companion text, malformed YAML and any missing
        // revision evidence always invalidate the working localization model.
        constexpr std::string_view rooms = "records/rooms/";
        constexpr std::string_view maps = "records/maps/";
        const bool room = path.starts_with(rooms);
        const bool map = path.starts_with(maps);
        if (!validation_snapshot_ || !validation_snapshot_->valid || (!room && !map) ||
            !path.ends_with(".yaml"))
            return false;
        const auto prefix = room ? rooms : maps;
        const auto id = path.substr(prefix.size(), path.size() - prefix.size() - 5);
        if (!is_id(id))
            return false;
        const auto owner = std::string(room ? "rooms/" : "maps/") + id;
        const auto previous = validation_records_.find(owner);
        const auto observed_revision = observed.delta_revisions.find(path);
        if (previous == validation_records_.end() ||
            observed_revision == observed.delta_revisions.end())
            return false;
        try {
            const auto* verified = source_authority_->verified_source(path);
            if (!verified || verified->revision != observed_revision->second)
                return false;
            if (!verified->yaml)
                return false;
            const auto& parsed = *verified->yaml;
            if (!parsed.accepted)
                return false;
            auto before = Json::parse(previous->second->snapshot().source_json);
            auto after = Json::parse(parsed.source_json);
            if (!before.is_object() || !after.is_object())
                return false;
            for (const auto* field : {"label", "description"}) {
                before.erase(field);
                after.erase(field);
            }
            return before == after;
        } catch (...) {
            return false;
        }
    };
    const auto localization_changed = [&]() {
        for (const auto& path : observed.delta.changed)
            if (source_contributes({path}) && !presentation_only_source(path))
                return true;
        return false;
    };
    if (observed.full_rescan || !observed.authoritative || text_localization_changed ||
        localization_changed() || source_contributes(observed.delta.added) ||
        source_contributes(observed.delta.removed) ||
        changed_localization(observed.delta.changed) ||
        changed_localization(observed.delta.added) || changed_localization(observed.delta.removed))
        localization_cache_.reset();
    const auto changed_interactions = [](const std::vector<std::string>& paths) {
        return std::any_of(paths.begin(), paths.end(), [](const auto& path) {
            return path.starts_with("records/interactions/");
        });
    };
    if (!observed.authoritative || changed_interactions(observed.delta.changed) ||
        changed_interactions(observed.delta.added) ||
        changed_interactions(observed.delta.removed)) {
        interaction_sources_.reset();
        interaction_resolver_cache_.reset();
    }
    const auto changed_tests = [](const std::vector<std::string>& paths) {
        return std::any_of(paths.begin(), paths.end(),
                           [](const auto& path) { return path.starts_with("records/tests/"); });
    };
    if (!observed.authoritative || changed_tests(observed.delta.changed) ||
        changed_tests(observed.delta.added) || changed_tests(observed.delta.removed))
        test_sources_.reset();
    if (!observed.authoritative)
        material_compiler_results_.clear();
    else {
        const auto changed_shader = [](const std::vector<std::string>& paths) {
            return std::any_of(paths.begin(), paths.end(),
                               [](const auto& path) { return path.starts_with("shaders/"); });
        };
        if (changed_shader(observed.delta.changed) || changed_shader(observed.delta.added) ||
            changed_shader(observed.delta.removed))
            material_compiler_results_.clear();
    }
    return observed;
}

SourceObservation ProjectSession::observe_editor_sources()
{
    auto observed = observe_sources();
    if (!observed.authoritative || !observed.scoped_authority)
        return observed;
    // Internal semantic/physical reads may have consumed these deltas.
    // Publish each latest verified identity exactly once to the editor.
    // Added/changed both trigger the same native owner reconciliation.
    const auto* current = source_authority_->scoped_revisions_view();
    if (!current)
        return observed;
    for (const auto& [path, revision] : pending_editor_source_revisions_) {
        (void)revision;
        if (observed.delta_revisions.contains(path))
            continue;
        const auto found = current->find(path);
        const auto latest = found == current->end() ? "absent" : found->second;
        observed.delta_revisions.emplace(path, latest);
        if (latest == "absent")
            observed.delta.removed.push_back(path);
        else
            observed.delta.changed.push_back(path);
    }
    pending_editor_source_revisions_.clear();
    observed.unchanged = observed.delta_revisions.empty();
    return observed;
}

bool ProjectSession::repairable_raw_record(std::string_view relative_path) const
{
    const std::string path(relative_path);
    const std::filesystem::path relative(path);
    if (!path.starts_with("records/") || !path.ends_with(".yaml") ||
        relative != relative.lexically_normal() || path.find_first_of(":\\") != std::string::npos ||
        path.find("//") != std::string::npos)
        return false;
    try {
        const auto separator = path.find('/', sizeof("records/") - 1);
        if (separator == std::string::npos)
            return false;
        const auto family =
            path.substr(sizeof("records/") - 1, separator - (sizeof("records/") - 1));
        const auto tail = path.substr(separator + 1);
        const bool layout = family == "layouts";
        const auto id = layout && tail.ends_with("/layout.yaml")
                            ? tail.substr(0, tail.size() - sizeof("/layout.yaml") + 1)
                        : !layout && tail.find('/') == std::string::npos
                            ? tail.substr(0, tail.size() - 5)
                            : std::string{};
        if (!record_contracts().contains(family) || !is_id(id) ||
            (layout ? path != "records/layouts/" + id + "/layout.yaml"
                    : path != "records/" + family + "/" + id + ".yaml"))
            return false;
        const auto* observed = source_authority_->verified_source(path);
        const auto owned_revision = text_disk_revisions_.find(path);
        const bool acknowledged_raw_save =
            text_source_paths_.contains(path) && owned_revision != text_disk_revisions_.end() &&
            source_revision_or_absent(root_ / relative) == owned_revision->second;
        if ((!observed && !acknowledged_raw_save) ||
            std::none_of(file_inventory().begin(), file_inventory().end(), [&](const auto& file) {
                return file.path == path && file.kind == ProjectFileKind::TrackedSource;
            }))
            return false;
        // No aliases, including contained symlinks, may acquire raw Save authority.
        std::error_code error;
        const auto canonical = std::filesystem::canonical(root_ / relative, error);
        if (error || canonical != std::filesystem::canonical(root_) / relative)
            return false;
        const auto owner = family + "/" + id;
        if (const auto working = records_.find(owner);
            working != records_.end() && working->second->snapshot().dirty)
            return false;
        std::string reason;
        const auto parsed = RoomSession::open_record(root_, family, id, reason);
        return !parsed || !parsed->snapshot().valid;
    } catch (const std::exception&) {
        // A removed, replaced, unreadable or cyclic physical source is not a
        // raw Save capability. Reject through the normal native result rather
        // than allowing a filesystem exception to escape the worker boundary.
        return false;
    }
}

RoomSessionResult ProjectSession::stage_text_source(std::uint64_t revision,
                                                    std::string_view relative_path,
                                                    std::string source_text,
                                                    std::string_view disk_precondition,
                                                    bool recovering_deleted_source)
{
    RoomSessionResult response;
    const auto before = snapshot();
    response.snapshot = before;
    if (revision != working_revision_) {
        response.error = "Stale working revision.";
        return response;
    }
    const std::string path(relative_path);
    const std::filesystem::path relative(path);
    const bool shader = path.starts_with("shaders/") && path.ends_with(".sc");
    const bool raw_record = repairable_raw_record(path);
    const bool recover_missing = recovering_deleted_source && disk_precondition == "absent" &&
                                 !text_source_paths_.contains(path) &&
                                 !text_source_overlays_.contains(path);
    if (!(analyzable_text_path(path) || shader || raw_record) ||
        (!raw_record && !text_source_paths_.contains(path) &&
         !text_source_overlays_.contains(path) && !recover_missing) ||
        relative != relative.lexically_normal() || path.find_first_of(":\\") != std::string::npos ||
        path.find("//") != std::string::npos || source_text.size() > 4 * 1024 * 1024) {
        response.error = "Text overlay requires an admitted source or an invalid canonical record.";
        return response;
    }
    try {
        if (raw_record) {
            const auto* verified = source_authority_->verified_source(path);
            const auto retained = text_disk_revisions_.find(path);
            if (!verified && retained == text_disk_revisions_.end())
                throw std::runtime_error("Raw record lost its verified source revision: " + path);
            text_source_paths_.insert(path);
            text_disk_revisions_.try_emplace(path,
                                             verified ? verified->revision : retained->second);
        }
        // An explicit Use Disk may accept deletion of a previously staged
        // source. Never fabricate replacement bytes or leave its old overlay
        // live in the native preview after the renderer closes the buffer.
        if (!recovering_deleted_source && disk_precondition == "absent" && source_text.empty() &&
            text_source_overlays_.contains(path)) {
            if (source_revision_or_absent(root_ / relative) != "absent")
                throw std::runtime_error("Deleted text source was recreated before Use Disk.");
            text_source_overlays_.erase(path);
            text_overlay_disk_revisions_.erase(path);
            text_disk_revisions_.insert_or_assign(path, "absent");
            shader_overlays_.erase(path);
            text_analysis_cache_.erase(path);
            localization_cache_.reset();
            material_compiler_results_.clear();
            ++working_revision_;
            response.accepted = true;
            response.affected_records.push_back("source:" + path);
            response.snapshot = snapshot();
            diagnostic_delta(response, before);
            return response;
        }
        // A dirty source may have been deleted while the editor was closed.
        // Keep its admitted owner and stage a local overlay against `absent`;
        // physical recreation still requires an explicit revision-checked Save.
        const auto canonical = std::filesystem::weakly_canonical(root_ / relative);
        const auto within = canonical.lexically_relative(std::filesystem::canonical(root_));
        if (within.empty() || within == "." || *within.begin() == "..")
            throw std::runtime_error("Text overlay source escapes Project root.");
        const auto actual_revision = source_revision_or_absent(canonical);
        const auto disk = actual_revision == "absent" ? std::string{} : read_bytes(canonical);
        if (recover_missing) {
            if (actual_revision != "absent")
                throw std::runtime_error("Deleted text source was recreated before recovery.");
            text_source_paths_.insert(path);
            text_disk_revisions_.insert_or_assign(path, "absent");
        }
        // An explicitly supplied latest exact revision permits either Use
        // Disk or Keep Mine against that current physical baseline. Ordinary
        // edits retain their previous admission revision, so stale saves
        // cannot silently overwrite another writer's changes.
        const bool latest_revision_authorized =
            !disk_precondition.empty() && disk_precondition == actual_revision;
        // Observation removes a deleted source from the physical text index,
        // but must not remove an acknowledged dirty overlay. Reconciliation
        // can retain that overlay against the newly verified absent baseline.
        if (latest_revision_authorized && text_source_overlays_.contains(path) &&
            !text_disk_revisions_.contains(path)) {
            text_source_paths_.insert(path);
            text_disk_revisions_.emplace(path, actual_revision);
        }
        const bool adopting_disk = latest_revision_authorized && source_text == disk;
        const auto overlay_baseline = text_overlay_disk_revisions_.find(path);
        const bool rebasing_source = latest_revision_authorized &&
                                     (actual_revision != text_disk_revisions_.at(path) ||
                                      (overlay_baseline != text_overlay_disk_revisions_.end() &&
                                       overlay_baseline->second != actual_revision));
        if (!disk_precondition.empty() && disk_precondition != text_disk_revisions_.at(path) &&
            !latest_revision_authorized)
            throw std::runtime_error("Native Project text-source recovery conflict for " + path);
        if (actual_revision != text_disk_revisions_.at(path) && !latest_revision_authorized)
            throw std::runtime_error("External source conflict for " + path);
        if (const auto baseline = text_overlay_disk_revisions_.find(path);
            baseline != text_overlay_disk_revisions_.end() && actual_revision != baseline->second &&
            !latest_revision_authorized)
            throw std::runtime_error("External changes conflict with unsaved text: " + path);
        if (rebasing_source) {
            text_disk_revisions_.insert_or_assign(path, actual_revision);
            if (text_overlay_disk_revisions_.contains(path))
                text_overlay_disk_revisions_.insert_or_assign(path, actual_revision);
        }
        const auto current = text_source_overlays_.find(path);
        const auto prior = current == text_source_overlays_.end() ? disk : current->second;
        if (prior == source_text && !(adopting_disk && current != text_source_overlays_.end()) &&
            !(recovering_deleted_source && actual_revision == "absent" &&
              current == text_source_overlays_.end())) {
            response.accepted = true;
            if (rebasing_source) {
                ++working_revision_;
                response.snapshot = snapshot();
                response.affected_records.push_back("source:" + path);
                diagnostic_delta(response, before);
            }
            return response;
        }
        bool managed_changed = false;
        if (!shader && !raw_record) {
            const auto previous_analysis = text_analysis_cache_.find(path);
            const auto previous_managed =
                previous_analysis == text_analysis_cache_.end()
                    ? text_affects_localization(analyze_project_text(path, prior, true))
                    : text_affects_localization(previous_analysis->second);
            auto next_analysis = analyze_project_text(path, source_text, true);
            managed_changed = previous_managed || text_affects_localization(next_analysis);
            text_analysis_cache_.insert_or_assign(path, std::move(next_analysis));
        }
        if (actual_revision != "absent" && source_text == disk) {
            text_source_overlays_.erase(path);
            text_overlay_disk_revisions_.erase(path);
        } else {
            text_overlay_disk_revisions_.try_emplace(path, actual_revision);
            text_source_overlays_.insert_or_assign(path, std::move(source_text));
        }
        if (shader) {
            if (const auto overlay = text_source_overlays_.find(path);
                overlay != text_source_overlays_.end())
                shader_overlays_.insert_or_assign(path, overlay->second);
            else
                shader_overlays_.erase(path);
            material_compiler_results_.clear();
        }
        if (managed_changed)
            localization_cache_.reset();
        ++working_revision_;
        response.accepted = true;
        if (const auto owners = text_source_owners_.find(path); owners != text_source_owners_.end())
            response.affected_records.assign(owners->second.begin(), owners->second.end());
        else
            response.affected_records.push_back("source:" + path);
        response.snapshot = snapshot();
        diagnostic_delta(response, before);
        if (!shader && !raw_record && !rebasing_source && !recover_missing)
            advance_semantic_graph_after_text(path);
    } catch (const std::exception& error) {
        if (recover_missing) {
            text_source_paths_.erase(path);
            text_disk_revisions_.erase(path);
        }
        response.error = error.what();
    }
    return response;
}

RoomSessionResult
ProjectSession::save_text_sources(std::uint64_t revision, const std::vector<std::string>& paths,
                                  const std::map<std::string, std::string>& disk_preconditions)
{
    RoomSessionResult response;
    const auto before = snapshot();
    response.snapshot = before;
    if (revision != working_revision_) {
        response.error = "Stale working revision.";
        return response;
    }
    if (source_authority_->uncertain()) {
        response.error = "Cannot save text with uncertain Project source authority.";
        return response;
    }
    if (paths.empty() || paths.size() > 128) {
        response.error = "Native text Save requires a bounded nonempty source selection.";
        return response;
    }
    try {
        std::set<std::string> used;
        std::vector<YamlTransactionTarget> targets;
        for (const auto& path : paths) {
            const bool raw_record = repairable_raw_record(path);
            if (!used.insert(path).second ||
                !(raw_record || analyzable_text_path(path) ||
                  (path.starts_with("shaders/") && path.ends_with(".sc"))) ||
                !text_source_paths_.contains(path) || path.starts_with("inline/") ||
                !text_disk_revisions_.contains(path))
                throw std::runtime_error("Unknown or duplicate admitted text source: " + path);
            const auto overlay = text_source_overlays_.find(path);
            if (overlay == text_source_overlays_.end())
                continue;
            const auto original = disk_preconditions.find(path);
            if (original == disk_preconditions.end() ||
                text_disk_revisions_.at(path) != text_overlay_disk_revisions_.at(path))
                throw std::runtime_error("WORKSPACE_REVISION_CONFLICT: staged text baseline " +
                                         path);
            const auto root = std::filesystem::canonical(root_);
            const auto canonical = std::filesystem::weakly_canonical(root_ / path);
            const auto relative = canonical.lexically_relative(root);
            if (relative.empty() || relative == "." || *relative.begin() == "..")
                throw std::runtime_error("Text source escapes the Project root.");
            const auto expected = text_disk_revisions_.at(path);
            const auto baseline = expected == "absent" ? std::string{} : read_bytes(canonical);
            if (source_revision_or_absent(canonical) != expected || original->second != expected ||
                (expected != "absent" && !source_revision_matches(baseline, expected)))
                throw std::runtime_error("WORKSPACE_REVISION_CONFLICT: " + path);
            YamlTransactionTarget target;
            target.path = path;
            target.expected_revision = expected;
            target.baseline_source = baseline;
            target.raw_text_source = overlay->second;
            target.repairable_raw_record = raw_record;
            targets.push_back(std::move(target));
        }
        if (targets.empty()) {
            response.accepted = true;
            return response;
        }
        YamlTransactionService writer(root_);
        const auto prepared = writer.prepare(targets, TransactionDecision::KeepComments);
        if (!prepared.accepted)
            throw std::runtime_error(prepared.error);
        const auto saved = writer.commit(prepared, TransactionDecision::KeepComments);
        if (!saved.accepted)
            throw std::runtime_error(saved.error);
        for (const auto& target : prepared.targets) {
            const bool raw_record =
                target.path.starts_with("records/") && target.path.ends_with(".yaml");
            text_disk_revisions_[target.path] = target.after_revision;
            text_source_overlays_.erase(target.path);
            text_overlay_disk_revisions_.erase(target.path);
            if (target.path.starts_with("shaders/") && target.path.ends_with(".sc")) {
                shader_overlays_.erase(target.path);
                material_compiler_results_.clear();
            }
            response.affected_records.push_back("source:" + target.path);
            if (!source_authority_->acknowledge_own_write(target.path, target.after_revision))
                source_authority_->coverage_lost();
            if (raw_record) {
                validation_pending_source_revisions_.insert_or_assign(target.path,
                                                                      target.after_revision);
                validation_snapshot_.reset();
                const auto name = target.path.substr(sizeof("records/") - 1);
                const auto split = name.find('/');
                if (split != std::string::npos) {
                    const auto family = name.substr(0, split);
                    const auto leaf = name.substr(split + 1);
                    const auto id = family == "layouts" ? leaf.substr(0, leaf.find('/'))
                                                        : leaf.substr(0, leaf.size() - 5);
                    records_.erase(family + "/" + id);
                }
            }
        }
        ++working_revision_;
        response.accepted = true;
        response.snapshot = snapshot();
        diagnostic_delta(response, before);
    } catch (const std::exception& error) {
        response.error = error.what();
    }
    return response;
}

std::optional<std::string> ProjectSession::resolved_material(std::string_view material_id) const
{
    const auto found = records_.find("materials/" + std::string(material_id));
    if (found == records_.end() || !found->second->snapshot().valid)
        return std::nullopt;
    const AuthoringRecordResolver resolve = [&](std::string_view family,
                                                std::string_view id) -> std::optional<std::string> {
        const auto owner = std::string(family) + "/" + std::string(id);
        if (const auto tracked = records_.find(owner); tracked != records_.end()) {
            const auto snapshot = tracked->second->snapshot();
            return snapshot.valid ? std::optional<std::string>{snapshot.normalized_json}
                                  : std::nullopt;
        }
        std::string error;
        auto record = RoomSession::open_record(root_, std::string(family), std::string(id), error);
        if (!record)
            return std::nullopt;
        const auto snapshot = record->snapshot();
        return snapshot.valid ? std::optional<std::string>{snapshot.normalized_json} : std::nullopt;
    };
    const auto result = resolve_material(material_id, found->second->snapshot().normalized_json,
                                         resolve, root_, shader_overlays_);
    return result.accepted ? std::optional<std::string>{result.effective_json} : std::nullopt;
}

std::optional<std::string>
ProjectSession::validated_material_compiler_effective(std::string_view material_id) const
{
    if (!validation_snapshot_ || !validation_snapshot_->valid)
        return std::nullopt;
    const auto found = validation_records_.find("materials/" + std::string(material_id));
    if (found == validation_records_.end())
        return std::nullopt;
    const auto source = found->second->snapshot();
    if (!source.valid)
        return std::nullopt;
    const AuthoringRecordResolver resolve = [&](std::string_view family,
                                                std::string_view id) -> std::optional<std::string> {
        const auto entry = validation_records_.find(std::string(family) + "/" + std::string(id));
        if (entry == validation_records_.end())
            return std::nullopt;
        const auto snapshot = entry->second->snapshot();
        return snapshot.valid ? std::optional<std::string>{snapshot.normalized_json} : std::nullopt;
    };
    const auto effective =
        resolve_material(material_id, source.normalized_json, resolve, root_, shader_overlays_);
    return effective.accepted ? std::optional<std::string>{effective.effective_json} : std::nullopt;
}

std::optional<std::string> ProjectSession::material_compiler_request(std::string_view id) const
{
    const auto effective = resolved_material(id);
    return effective ? std::optional<std::string>{material_shader_program_request(id, *effective)}
                     : std::nullopt;
}

RoomSessionResult ProjectSession::stage_shader_source(std::uint64_t revision,
                                                      std::string_view relative_path,
                                                      std::string source_text)
{
    RoomSessionResult response;
    const auto prior = snapshot();
    response.snapshot = prior;
    if (revision != working_revision_) {
        response.error = "Stale working revision.";
        return response;
    }
    const std::string path(relative_path);
    const auto relative = std::filesystem::path(path);
    if (!path.starts_with("shaders/") || relative != relative.lexically_normal() ||
        path.find_first_of(":\\") != std::string::npos || path.find("//") != std::string::npos ||
        !path.ends_with(".sc")) {
        response.error = "Shader source overlay must have a canonical shaders/*.sc path.";
        return response;
    }
    try {
        const auto file = std::filesystem::weakly_canonical(root_ / relative);
        const auto contained = file.lexically_relative(std::filesystem::canonical(root_));
        if (contained.empty() || contained == "." || *contained.begin() == "..")
            throw std::runtime_error("Shader overlay source escapes Project root.");
        const bool exists = std::filesystem::exists(file);
        if (exists && !std::filesystem::is_regular_file(file))
            throw std::runtime_error("Shader overlay target is not a regular source file.");
        const auto disk_source = exists ? read_bytes(file) : std::string{};
        const auto current = shader_overlays_.find(path);
        const auto was = current == shader_overlays_.end() ? disk_source : current->second;
        if (was == source_text) {
            response.accepted = true;
            return response;
        }
        if (source_text == disk_source)
            shader_overlays_.erase(path);
        else
            shader_overlays_.insert_or_assign(path, std::move(source_text));
        material_compiler_results_.clear();
        ++working_revision_;
        response.accepted = true;
        response.affected_records.push_back("shader-source:" + path);
        response.snapshot = snapshot();
        diagnostic_delta(response, prior);
    } catch (const std::exception& error) {
        response.error = error.what();
    }
    return response;
}

RoomSessionResult ProjectSession::publish_material_compiler_result(
    std::uint64_t revision, std::string_view material_id, std::string_view native_tool_result_json)
{
    RoomSessionResult response;
    const auto prior = snapshot();
    response.snapshot = prior;
    if (revision != working_revision_) {
        response.error = "Stale shader compiler result.";
        return response;
    }
    if (!is_id(material_id) || !records_.contains("materials/" + std::string(material_id))) {
        response.error = "Shader compiler result requires an inspected Material owner.";
        return response;
    }
    try {
        const auto effective = resolved_material(material_id);
        if (!effective)
            throw std::runtime_error("Cannot accept compiler result for invalid Material source.");
        auto validated = validate_material_shader_compiler_result(native_tool_result_json,
                                                                  material_id, *effective);
        material_compiler_results_.insert_or_assign(std::string(material_id), std::move(validated));
        patch_published_snapshot_.reset();
        validation_snapshot_.reset();
        validation_contributions_.erase("materials/" + std::string(material_id));
        response.accepted = true;
        response.affected_records.push_back("materials/" + std::string(material_id));
        response.snapshot = snapshot();
        diagnostic_delta(response, prior);
    } catch (const std::exception& error) {
        response.error = error.what();
    }
    return response;
}

std::map<std::string, RoomSessionSnapshot> ProjectSession::record_snapshots() const
{
    std::map<std::string, RoomSessionSnapshot> result;
    for (const auto& [owner, session] : records_) {
        count_validation_work<WorkCounter::RecordSnapshotAssemblies>();
        result.emplace(owner, session->snapshot());
    }
    return result;
}

std::optional<RoomSessionSnapshot> ProjectSession::record_snapshot(std::string_view owner) const
{
    const auto found = records_.find(std::string(owner));
    if (found == records_.end())
        return std::nullopt;
    count_validation_work<WorkCounter::RecordSnapshotAssemblies>();
    return found->second->snapshot();
}

std::optional<std::string> ProjectSession::deleted_record_revision(std::string_view owner) const
{
    const auto found = deleted_records_.find(std::string(owner));
    if (found == deleted_records_.end())
        return std::nullopt;
    return found->second->snapshot().disk_source_revision;
}

std::map<std::string, std::vector<std::string>>
ProjectSession::resolve_save_units(const std::vector<std::string>& save_unit_ids) const
{
    std::map<std::string, std::vector<std::string>> result;
    const auto add = [&](const std::string& owner, std::string path) {
        result[owner].push_back(std::move(path));
    };
    // Exact Interactable Instances live in project.yaml, even when edited by
    // their Room or Definition. Include only dirty Instance subtrees belonging
    // to the selected logical owner; never save the whole Manifest as a side
    // effect of an otherwise independent Room or Definition Save.
    const auto manifest = source_->snapshot();
    std::set<std::string> dirty_instance_ids;
    bool all_instances_dirty = false;
    constexpr std::string_view prefix = "/interactableInstances/";
    for (const auto& patch : manifest.dirty_patches) {
        if (patch.path == "/interactableInstances")
            all_instances_dirty = true;
        else if (patch.path.starts_with(prefix)) {
            const auto member = std::string_view(patch.path).substr(prefix.size());
            dirty_instance_ids.insert(parse_pointer_token(member.substr(0, member.find('/'))));
        }
    }
    std::optional<Json> working_manifest;
    std::optional<Json> baseline_manifest;
    if (all_instances_dirty || !dirty_instance_ids.empty()) {
        working_manifest = Json::parse(manifest.source_json);
        baseline_manifest = Json::parse(manifest.baseline_json);
        if (all_instances_dirty) {
            for (const auto* source : {&*working_manifest, &*baseline_manifest}) {
                if (source->contains("interactableInstances"))
                    for (const auto& entry : source->at("interactableInstances").object_range())
                        dirty_instance_ids.insert(std::string(entry.key()));
            }
        }
    }
    const auto instance_matches_owner = [&](const Json& source, std::string_view instance_id,
                                            std::string_view family, std::string_view owner_id) {
        if (!source.is_object() || !source.contains("interactableInstances"))
            return false;
        const auto& instances = source.at("interactableInstances");
        if (!instances.is_object() || !instances.contains(std::string(instance_id)))
            return false;
        const auto& instance = instances.at(std::string(instance_id));
        if (!instance.is_object())
            return false;
        if (family == "interactables")
            return instance.contains("definition") && instance.at("definition") == owner_id;
        if (family == "project-inventory" && instance.contains("location")) {
            const auto& location = instance.at("location");
            if (!location.is_object() || !location.contains("kind") ||
                location.at("kind") != "inventory" || !location.contains("inventory"))
                return false;
            const auto& inventory = location.at("inventory");
            return inventory.is_object() && inventory.contains("owner") &&
                   inventory.at("owner").at("kind") == "project" &&
                   inventory.at("inventoryId") == "inventory";
        }
        if (family == "rooms" && instance.contains("location")) {
            const auto& location = instance.at("location");
            return location.is_object() && location.at("kind") == "room" &&
                   location.at("room") == owner_id;
        }
        return false;
    };
    for (const auto& unit : save_unit_ids) {
        if (unit.starts_with("record:")) {
            const auto separator = unit.find(':', sizeof("record:") - 1);
            if (separator == std::string::npos)
                throw std::runtime_error("Invalid native record Save unit.");
            const auto family =
                unit.substr(sizeof("record:") - 1, separator - (sizeof("record:") - 1));
            const auto id = unit.substr(separator + 1);
            if (!record_contracts().contains(family) || !is_id(id))
                throw std::runtime_error("Invalid native record Save unit.");
            add(family + "/" + id, "/");
            add("editor", "/recordMetadata/" + family + "/" + id);
            if (!dirty_instance_ids.empty() && (family == "rooms" || family == "interactables")) {
                // The Room editor owns exact Instances by Stage slot claim, not only
                // by their runtime world location. Those may intentionally
                // differ (e.g. a staged lever placed in Scene Director while
                // its gameplay location is another Room). Include current and
                // saved placements so a pending structural move cannot make
                // an acknowledged Instance edit unsaveable.
                std::set<std::string> room_placements;
                if (family == "rooms") {
                    const auto collect = [&](std::string_view source) {
                        if (source.empty())
                            return;
                        const auto room = Json::parse(source);
                        if (!room.is_object() || !room.contains("data") ||
                            !room.at("data").is_object() || !room.at("data").contains("stages") ||
                            !room.at("data").at("stages").is_array())
                            return;
                        for (const auto& mount : room.at("data").at("stages").array_range()) {
                            if (!mount.is_object() || !mount.contains("slotClaims") ||
                                !mount.at("slotClaims").is_array())
                                continue;
                            for (const auto& claim : mount.at("slotClaims").array_range()) {
                                if (!claim.is_object() || !claim.contains("occupants") ||
                                    !claim.at("occupants").is_array())
                                    continue;
                                for (const auto& occupant : claim.at("occupants").array_range()) {
                                    if (!occupant.is_object() || !occupant.contains("interactable"))
                                        continue;
                                    const auto& target = occupant.at("interactable");
                                    if (target.is_string())
                                        room_placements.insert(target.as<std::string>());
                                    else if (target.is_object() && target.contains("$ref") &&
                                             target.at("$ref").is_object() &&
                                             target.at("$ref").contains("id") &&
                                             target.at("$ref").at("id").is_string())
                                        room_placements.insert(
                                            target.at("$ref").at("id").as<std::string>());
                                }
                            }
                        }
                    };
                    const auto room_owner = "rooms/" + id;
                    if (const auto found = records_.find(room_owner); found != records_.end()) {
                        const auto room = found->second->snapshot();
                        collect(room.source_json);
                        collect(room.baseline_json);
                        collect(room.normalized_json);
                        collect(room.normalized_baseline_json);
                    } else {
                        // In a cold Project session the Room might not have
                        // been inspected yet. Resolve its native record once
                        // only when there are dirty exact Instances to Save.
                        std::string error;
                        const auto room = RoomSession::open_record(root_, "rooms", id, error);
                        if (room)
                            collect(room->snapshot().source_json);
                    }
                }
                for (const auto& instance_id : dirty_instance_ids) {
                    const auto pointer = "/interactableInstances/" + pointer_token(instance_id);
                    if (room_placements.contains(instance_id) ||
                        instance_matches_owner(*working_manifest, instance_id, family, id) ||
                        instance_matches_owner(*baseline_manifest, instance_id, family, id))
                        add("project", pointer);
                }
            }
        } else if (unit.starts_with("collection:")) {
            const auto family = unit.substr(sizeof("collection:") - 1);
            if (family != "assets" && family != "materials" && family != "tests" &&
                family != "variables" && family != "traits")
                throw std::runtime_error("Unsupported native collection Save unit.");
            for (const auto& [owner, record] : records_)
                if (owner.starts_with(family + "/") && record->snapshot().dirty)
                    add(owner, "/");
            if (family == "traits")
                add("traits", "/");
            add("editor", "/recordMetadata/" + family);
        } else if (unit.starts_with("speech:")) {
            const auto owner =
                std::string(speech_owner_prefix) + unit.substr(sizeof("speech:") - 1);
            if (!speech_owner(owner))
                throw std::runtime_error("Invalid native speech Save unit.");
            add(owner, "/");
        } else if (unit == "project:typography") {
            add("typography", "/");
        } else if (unit == "project:localization") {
            for (const auto& [owner, record] : records_)
                if (owner.starts_with("i18n/") && record->snapshot().dirty)
                    add(owner, "/");
            for (const auto& [owner, _] : deleted_records_)
                if (owner.starts_with("i18n/"))
                    add(owner, "/");
        } else if (unit == "project:platform-export-profiles") {
            add("project", "/export/runtime");
            add("project", "/export/profiles");
        } else if (unit == "project:explorer-options")
            add("editor", "/explorer");
        else if (unit == "project:chapters")
            add("editor", "/chapters");
        else if (unit == "project:tags")
            add("editor", "/tags");
        else if (unit == "editor:organization") {
            add("editor", "/chapters");
            add("editor", "/tags");
            add("editor", "/recordMetadata");
        } else if (unit == "project:settings") {
            for (const auto* path :
                 {"/project", "/settings", "/bootstrapModule", "/entrypoint",
                  "/undefinedInteractionProgram", "/prefetchHints", "/sessionStages", "/profiles",
                  "/unlocks", "/profileProperties", "/inputActions", "/export/assetMemoryPolicies"})
                add("project", path);
            // Project Settings also owns the initial Project Inventory. A
            // location edit may move an Instance out of it, so include the
            // pre-edit membership as well as the current membership.
            for (const auto& instance_id : dirty_instance_ids)
                if (instance_matches_owner(*working_manifest, instance_id, "project-inventory",
                                           "") ||
                    instance_matches_owner(*baseline_manifest, instance_id, "project-inventory",
                                           ""))
                    add("project", "/interactableInstances/" + pointer_token(instance_id));
        } else
            throw std::runtime_error("Unsupported native logical Save unit: " + unit);
    }
    for (auto& [_, paths] : result) {
        std::sort(paths.begin(), paths.end());
        paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    }
    return result;
}

ValidationResult ProjectSession::validate_working_localization() const
{
    std::map<std::string, std::string> localization, records;
    for (const auto& [owner, session] : records_) {
        if (owner.starts_with("i18n/"))
            localization.emplace(owner, session->snapshot().source_json);
        else if (localization_record_owner(owner) || owner.starts_with("assets/"))
            records.emplace("records/" + owner +
                                (owner.starts_with("layouts/") ? "/layout.yaml" : ".yaml"),
                            session->snapshot().source_json);
    }
    for (const auto& [owner, _] : deleted_records_)
        if (localization_record_owner(owner))
            records.insert_or_assign("records/" + owner +
                                         (owner.starts_with("layouts/") ? "/layout.yaml" : ".yaml"),
                                     "null");
    return validate_project_localization(root_, localization, records, source_analyses(),
                                         &localization_structured_sources_);
}

std::map<std::string, RoomSessionSnapshot> ProjectSession::validated_disk_record_snapshots() const
{
    std::map<std::string, RoomSessionSnapshot> snapshots;
    if (!validation_snapshot_ || !validation_snapshot_->valid)
        return snapshots;
    for (const auto& [owner, session] : validation_records_)
        snapshots.emplace(owner, session->snapshot());
    return snapshots;
}

std::map<std::string, RoomSessionSnapshot>
ProjectSession::reconciliation_disk_record_snapshots() const
{
    std::map<std::string, RoomSessionSnapshot> snapshots;
    if (!validation_snapshot_)
        return snapshots;
    for (const auto& [owner, session] : validation_records_)
        snapshots.emplace(owner, session->snapshot());
    return snapshots;
}

const ValidationResult* ProjectSession::validated_disk_localization() const
{
    if (!validation_snapshot_ || validation_snapshot_->working_revision != working_revision_ ||
        validation_pending_uncertain_ || !validation_pending_source_revisions_.empty() ||
        !localization_cache_ || !source_authority_->verified_revisions_view() ||
        source_->has_working_source_changes() || !deleted_records_.empty() ||
        !shader_overlays_.empty() || !text_source_overlays_.empty())
        return nullptr;
    for (const auto& [owner, record] : records_) {
        (void)owner;
        if (record->has_working_source_changes())
            return nullptr;
    }
    return &*localization_cache_;
}

RoomSessionResult ProjectSession::inspect_record(std::string_view owner)
{
    patch_published_snapshot_.reset();
    RoomSessionResult result;
    try {
        const auto name = std::string(owner);
        const auto slash = name.find('/');
        const auto family = name.substr(0, slash);
        const auto id = slash == std::string::npos ? std::string() : name.substr(slash + 1);
        if (name != "editor" && name != "traits" && name != "typography" &&
            !name.starts_with("i18n/") && !speech_owner(name) &&
            (!record_contracts().contains(family) || !is_id(id))) {
            result.error = "Unsupported native record owner.";
        } else if (deleted_records_.contains(name)) {
            result.error = "Record has a pending native structural deletion: " + name;
        } else if (const auto found = records_.find(name); found != records_.end()) {
            if (source_revision_or_absent(found->second->source_path()) !=
                found->second->snapshot().disk_source_revision)
                result.error = "External source conflict for " + name;
            else
                result.accepted = true;
        } else if (name != "editor" && name != "traits" && name != "typography" &&
                   !name.starts_with("i18n/") &&
                   !std::filesystem::exists(
                       speech_owner(name)
                           ? root_ / speech_owner_path(name)
                           : root_ / "records" / family /
                                 (family == "layouts" ? id + "/layout.yaml" : id + ".yaml"))) {
            // A missing record is an ordinary read result, not a failure that
            // requires opening a stream and throwing through the native CLI.
            // In particular, the macOS installed ScriptC host terminates when
            // an absent Room source throws across this native boundary.
            result.error = "Record does not exist.";
        } else {
            std::string error;
            auto record = name == "editor"       ? RoomSession::open_editor_source(root_, error)
                          : name == "traits"     ? RoomSession::open_traits_source(root_, error)
                          : name == "typography" ? RoomSession::open_typography_source(root_, error)
                          : name.starts_with("i18n/")
                              ? RoomSession::open_localization_source(root_, name, error)
                          : speech_owner(name) ? RoomSession::open_speech_source(root_, id, error)
                                               : RoomSession::open_record(root_, family, id, error);
            if (!record)
                result.error = error;
            else {
                records_.emplace(name, std::move(record));
                if (indexed_text_owner(name))
                    index_text_owner(name, records_.at(name)->snapshot().source_json);
                if (localization_record_owner(name))
                    localization_cache_.reset();
                if (name.starts_with("i18n/"))
                    localization_cache_.reset();
                try {
                    advance_semantic_graph_after_inspect(name);
                } catch (const std::exception&) {
                    invalidate_semantic_graph();
                }
                result.accepted = true;
            }
        }
        if (result.accepted)
            result.affected_records.push_back(name);
    } catch (const std::exception& error) {
        result.error = error.what();
    }
    result.snapshot = snapshot();
    return result;
}

RoomSessionResult ProjectSession::reconcile_owner(std::string_view owner)
{
    RoomSessionResult response;
    const auto advance_graph = [&] {
        if (!response.accepted || response.affected_records.empty())
            return;
        try {
            advance_semantic_graph_external(
                {response.affected_records.begin(), response.affected_records.end()});
        } catch (const std::exception&) {
            // A different inspected owner may still need reconciliation.
            // The graph query will withhold publication until it is safe.
        }
    };
    if (deleted_records_.contains(std::string(owner))) {
        response.error = "A pending record deletion must be undone before reconciling its source.";
        response.snapshot = snapshot();
        return response;
    }
    const auto before = snapshot();
    if (owner == "project") {
        response = source_->reconcile_disk();
    } else {
        const auto name = std::string(owner);
        const auto slash = name.find('/');
        const auto family = name.substr(0, slash);
        const auto id = slash == std::string::npos ? std::string() : name.substr(slash + 1);
        const bool optional_record = record_contracts().contains(family) && is_id(id);
        const bool optional_locale =
            (name.starts_with("i18n/locales/") || name.starts_with("i18n/assets/")) &&
            name.ends_with(".yaml") &&
            name.find("/", sizeof("i18n/locales/") - 1) == std::string::npos;
        if (optional_record || optional_locale || name == "typography" || speech_owner(name)) {
            const auto path =
                speech_owner(name) ? root_ / speech_owner_path(name)
                : optional_record
                    ? (family == "layouts" ? root_ / "records" / family / id / "layout.yaml"
                                           : root_ / "records" / family / (id + ".yaml"))
                    : root_ / (name == "typography" ? "typography.yaml" : name);
            try {
                if (source_revision_or_absent(path) == "absent") {
                    if (auto found = records_.find(name); found != records_.end()) {
                        if (found->second->snapshot().disk_source_revision == "absent") {
                            response.accepted = true;
                        } else if (found->second->snapshot().dirty) {
                            response = found->second->reconcile_deleted_disk();
                        } else {
                            records_.erase(found);
                            response.accepted = true;
                            response.affected_records = {name};
                        }
                    } else {
                        // Even an uninspected file may still exist in the
                        // renderer's admitted snapshot. Publish its removal.
                        response.accepted = true;
                        response.affected_records = {name};
                    }
                    if (response.accepted && !response.affected_records.empty()) {
                        if (indexed_text_owner(name))
                            index_text_owner(name, "{}");
                        if (localization_record_owner(name) || name.starts_with("i18n/") ||
                            name.starts_with("assets/"))
                            localization_cache_.reset();
                        if (name.starts_with("assets/"))
                            reindex_asset_consumers(name.substr(sizeof("assets/") - 1));
                        if (name.starts_with("materials/"))
                            material_compiler_results_.clear();
                        if (name.starts_with("interactions/")) {
                            interaction_sources_.reset();
                            interaction_resolver_cache_.reset();
                        }
                        ++working_revision_;
                    }
                    response.snapshot = snapshot();
                    diagnostic_delta(response, before);
                    advance_graph();
                    return response;
                }
            } catch (const std::exception& error) {
                response.error = error.what();
                response.snapshot = snapshot();
                return response;
            }
        }
        if (!records_.contains(name)) {
            response = inspect_record(owner);
            if (response.accepted && !response.affected_records.empty())
                ++working_revision_;
            response.snapshot = snapshot();
            diagnostic_delta(response, before);
            advance_graph();
            return response;
        }
        response = records_.at(name)->reconcile_disk();
    }
    if (response.accepted && !response.affected_records.empty()) {
        if (indexed_text_owner(owner) && records_.contains(std::string(owner)))
            index_text_owner(owner, records_.at(std::string(owner))->snapshot().source_json);
        if (localization_record_owner(owner))
            localization_cache_.reset();
        if (owner.starts_with("assets/"))
            reindex_asset_consumers(owner.substr(sizeof("assets/") - 1));
        if (owner.starts_with("assets/"))
            localization_cache_.reset();
        if (owner.starts_with("i18n/"))
            localization_cache_.reset();
        if (owner.starts_with("materials/"))
            material_compiler_results_.clear();
        if (owner.starts_with("interactions/")) {
            interaction_sources_.reset();
            interaction_resolver_cache_.reset();
        }
        ++working_revision_;
        response.affected_records = {std::string(owner)};
    }
    response.snapshot = snapshot();
    diagnostic_delta(response, before);
    advance_graph();
    return response;
}

RoomSessionResult ProjectSession::recover_owner(std::uint64_t revision, std::string_view owner,
                                                std::string_view old_disk_revision,
                                                std::string_view baseline_json,
                                                std::string_view working_json)
{
    RoomSessionResult response;
    response.snapshot = snapshot();
    if (revision != working_revision_) {
        response.error = "Stale working revision during dirty recovery.";
        return response;
    }
    const auto before = response.snapshot;
    try {
        if (source_revision_algorithm(old_disk_revision) == SourceRevisionAlgorithm::Invalid)
            throw std::runtime_error("Invalid dirty recovery source revision.");
        const auto base = Json::parse(baseline_json);
        const auto local = Json::parse(working_json);
        if (!base.is_object() || !local.is_object())
            throw std::runtime_error("Dirty recovery requires complete source objects.");
        const auto name = std::string(owner);
        std::unique_ptr<RoomSession> staged;
        if (name == "project") {
            staged = source_->clone();
        } else if (const auto found = records_.find(name); found != records_.end()) {
            staged = found->second->clone();
        } else {
            const auto slash = name.find('/');
            const auto family = name.substr(0, slash);
            const auto id = slash == std::string::npos ? std::string() : name.substr(slash + 1);
            std::string error;
            if (name == "editor")
                staged = RoomSession::open_editor_source(root_, error);
            else if (name == "traits")
                staged = RoomSession::open_traits_source(root_, error);
            else if (name == "typography")
                staged = source_revision_or_absent(root_ / "typography.yaml") == "absent"
                             ? RoomSession::stage_new_typography_source(root_)
                             : RoomSession::open_typography_source(root_, error);
            else if (name.starts_with("i18n/") && tracked_fragment(name))
                staged = source_revision_or_absent(root_ / name) == "absent"
                             ? RoomSession::stage_new_localization_source(root_, name)
                             : RoomSession::open_localization_source(root_, name, error);
            else if (speech_owner(name))
                staged = source_revision_or_absent(root_ / speech_owner_path(name)) == "absent"
                             ? RoomSession::stage_new_speech_source(root_, id)
                             : RoomSession::open_speech_source(root_, id, error);
            else if (record_contracts().contains(family) && is_id(id)) {
                if (source_revision_or_absent(family == "layouts"
                                                  ? root_ / "records" / family / id / "layout.yaml"
                                                  : root_ / "records" / family / (id + ".yaml")) ==
                    "absent") {
                    staged = RoomSession::stage_new_record(root_, family, id,
                                                           std::string(working_json), error);
                } else {
                    staged = RoomSession::open_record(root_, family, id, error);
                }
            }
            if (!staged)
                throw std::runtime_error("Cannot admit dirty recovery owner " + name + ": " +
                                         error);
        }
        if (!staged->is_project_ && !staged->is_editor_ && !staged->is_traits_ &&
            !staged->is_typography_ && !staged->is_localization_ && !staged->is_speech_ &&
            ((old_disk_revision != "absent" &&
              (!base.contains("id") || base.at("id") != staged->room_id_)) ||
             !local.contains("id") || local.at("id") != staged->room_id_))
            throw std::runtime_error("Dirty recovery source identity changed.");
        const auto current_revision = source_revision_or_absent(staged->source_path());
        staged->working_json_ = local.to_string();
        staged->unsaved_patches_.clear();
        staged->conflicting_paths_.clear();
        staged->snapshot_cache_.reset();
        RoomSessionResult merged;
        if (old_disk_revision == "absent" && !base.empty())
            throw std::runtime_error("New-record recovery requires an absent baseline.");
        if (old_disk_revision == "absent" && current_revision != "absent") {
            // The same ID was created on disk while NovelTea was closed.
            // No common record existed; both versions require a whole-owner
            // decision rather than a fabricated field-level merge.
            staged->conflicting_paths_ = {"/"};
            const auto external = Json::parse(staged->disk_json_);
            json_delta(&external, &local, "", staged->unsaved_patches_);
            merged.accepted = true;
        } else if (current_revision == old_disk_revision) {
            staged->disk_json_ = base.to_string();
            staged->disk_revision_ = std::string(old_disk_revision);
            json_delta(&base, &local, "", staged->unsaved_patches_);
            merged.accepted = true;
        } else {
            staged->disk_json_ = base.to_string();
            staged->disk_revision_ = std::string(old_disk_revision);
            merged = current_revision == "absent" ? staged->reconcile_deleted_disk()
                                                  : staged->reconcile_disk();
        }
        if (!merged.accepted)
            throw std::runtime_error("Cannot reconcile dirty recovery owner " + name + ": " +
                                     merged.error);
        if (name == "project")
            source_ = std::move(staged);
        else
            records_.insert_or_assign(name, std::move(staged));
        if (indexed_text_owner(name))
            index_text_owner(name, records_.at(name)->snapshot().source_json);
        if (localization_record_owner(name) || name.starts_with("i18n/") ||
            name.starts_with("assets/"))
            localization_cache_.reset();
        if (name.starts_with("assets/"))
            reindex_asset_consumers(name.substr(sizeof("assets/") - 1));
        if (name.starts_with("materials/"))
            material_compiler_results_.clear();
        if (name.starts_with("interactions/")) {
            interaction_sources_.reset();
            interaction_resolver_cache_.reset();
        }
        ++working_revision_;
        response.accepted = true;
        response.affected_records = {name};
        response.snapshot = snapshot();
        diagnostic_delta(response, before);
    } catch (const std::exception& error) {
        response.error = error.what();
    }
    return response;
}

RoomSessionResult ProjectSession::use_disk(std::uint64_t revision, std::string_view owner,
                                           const std::vector<std::string>& paths)
{
    if (deleted_records_.contains(std::string(owner)))
        return use_disk_owners(revision, {{std::string(owner), {"/"}}});
    RoomSessionResult response;
    const auto before = snapshot();
    if (revision != working_revision_) {
        response.error = "Stale working revision.";
    } else if (owner == "project") {
        response = paths.empty() ? source_->use_disk() : source_->use_disk_paths(paths);
    } else if (const auto found = records_.find(std::string(owner)); found != records_.end()) {
        response = paths.empty() ? found->second->use_disk() : found->second->use_disk_paths(paths);
    } else {
        response.error = "Unknown native Project owner.";
    }
    if (response.accepted && !response.affected_records.empty()) {
        if (indexed_text_owner(owner) && records_.contains(std::string(owner)))
            index_text_owner(owner, records_.at(std::string(owner))->snapshot().source_json);
        if (localization_record_owner(owner))
            localization_cache_.reset();
        if (owner.starts_with("assets/"))
            reindex_asset_consumers(owner.substr(sizeof("assets/") - 1));
        if (owner.starts_with("assets/"))
            localization_cache_.reset();
        if (owner.starts_with("i18n/"))
            localization_cache_.reset();
        ++working_revision_;
        response.affected_records = {std::string(owner)};
    }
    response.snapshot = snapshot();
    diagnostic_delta(response, before);
    return response;
}

RoomSessionResult
ProjectSession::restore_conflicts(std::uint64_t revision,
                                  const std::map<std::string, std::vector<std::string>>& conflicts)
{
    RoomSessionResult response;
    response.snapshot = snapshot();
    if (revision != working_revision_) {
        response.error = "Stale working revision during conflict recovery.";
        return response;
    }
    try {
        for (const auto& [owner, paths] : conflicts) {
            RoomSession* record = nullptr;
            if (owner == "project")
                record = source_.get();
            else if (const auto found = records_.find(owner); found != records_.end())
                record = found->second.get();
            if (!record || !record->snapshot().dirty)
                throw std::runtime_error("Cannot restore conflict for a non-dirty owner.");
            for (const auto& path : paths) {
                check_pointer(path);
                if (at_pointer(Json::parse(record->working_json_), path) ==
                    at_pointer(Json::parse(record->disk_json_), path))
                    throw std::runtime_error("Recovered conflict is no longer unresolved.");
            }
        }
        for (const auto& [owner, paths] : conflicts) {
            auto* record = owner == "project" ? source_.get() : records_.at(owner).get();
            record->conflicting_paths_ = paths;
            response.affected_records.push_back(owner);
        }
        response.accepted = true;
        response.snapshot = snapshot();
    } catch (const std::exception& error) {
        response.error = error.what();
    }
    return response;
}

RoomSessionResult
ProjectSession::use_disk_owners(std::uint64_t revision,
                                const std::map<std::string, std::vector<std::string>>& paths)
{
    RoomSessionResult response;
    response.snapshot = snapshot();
    if (revision != working_revision_) {
        response.error = "Stale working revision.";
        return response;
    }
    try {
        auto manifest = source_->clone();
        std::map<std::string, std::unique_ptr<RoomSession>> staged;
        for (const auto& [owner, record] : records_)
            staged.emplace(owner, record->clone());
        std::map<std::string, std::unique_ptr<RoomSession>> staged_deletions;
        for (const auto& [owner, record] : deleted_records_)
            staged_deletions.emplace(owner, record->clone());
        for (const auto& [owner, fields] : paths) {
            if (fields.empty())
                throw std::runtime_error("Logical Use Disk selection cannot be empty.");
            if (auto deleted = staged_deletions.find(owner); deleted != staged_deletions.end()) {
                if (fields.size() != 1 || fields.front() != "/")
                    throw std::runtime_error("Pending deletion requires whole-owner Use Disk.");
                if (source_revision_or_absent(deleted->second->source_path()) !=
                    deleted->second->snapshot().disk_source_revision)
                    throw std::runtime_error("External source changed during deletion recovery.");
                staged.emplace(owner, std::move(deleted->second));
                staged_deletions.erase(deleted);
                response.affected_records.push_back(owner);
                continue;
            }
            auto* record = owner == "project"       ? manifest.get()
                           : staged.contains(owner) ? staged.at(owner).get()
                                                    : nullptr;
            if (!record)
                throw std::runtime_error("Unknown logical Use Disk owner.");
            if (owner != "project" && record->snapshot().disk_source_revision == "absent") {
                if (fields.size() != 1 || fields.front() != "/")
                    throw std::runtime_error("Uncommitted record requires whole-owner Use Disk.");
                if (source_revision_or_absent(record->source_path()) != "absent")
                    throw std::runtime_error(
                        "External source changed since conflict was reviewed.");
                staged.erase(owner);
                response.affected_records.push_back(owner);
                continue;
            }
            const auto result = fields.size() == 1 && fields.front() == "/"
                                    ? record->use_disk()
                                    : record->use_disk_paths(fields);
            if (!result.accepted)
                throw std::runtime_error(result.error);
            if (!result.affected_records.empty())
                response.affected_records.push_back(owner);
        }
        if (!response.affected_records.empty()) {
            const auto before = response.snapshot;
            source_ = std::move(manifest);
            records_ = std::move(staged);
            deleted_records_ = std::move(staged_deletions);
            for (const auto& owner : response.affected_records)
                if (indexed_text_owner(owner))
                    index_text_owner(owner, records_.contains(owner)
                                                ? records_.at(owner)->snapshot().source_json
                                                : "{}");
            if (std::any_of(response.affected_records.begin(), response.affected_records.end(),
                            localization_record_owner))
                localization_cache_.reset();
            for (const auto& owner : response.affected_records)
                if (owner.starts_with("assets/"))
                    reindex_asset_consumers(owner.substr(sizeof("assets/") - 1));
            if (std::any_of(response.affected_records.begin(), response.affected_records.end(),
                            [](const auto& owner) { return owner.starts_with("assets/"); }))
                localization_cache_.reset();
            if (std::any_of(response.affected_records.begin(), response.affected_records.end(),
                            [](const auto& owner) { return owner.starts_with("i18n/"); }))
                localization_cache_.reset();
            ++working_revision_;
            response.snapshot = snapshot();
            diagnostic_delta(response, before);
        }
        response.accepted = true;
    } catch (const std::exception& error) {
        response.affected_records.clear();
        response.error = error.what();
    }
    return response;
}

RoomSessionResult ProjectSession::mutate_source_directory(std::uint64_t revision,
                                                          std::string_view kind,
                                                          std::string_view source,
                                                          std::string_view target)
{
    RoomSessionResult result;
    result.snapshot = snapshot();
    if (revision != working_revision_ || source_authority_->uncertain()) {
        result.error = "Stale or uncertain native Project source authority.";
        return result;
    }
    try {
        auto verified = [&](std::string_view input) -> std::filesystem::path {
            const std::string name(input);
            if (!std::regex_match(
                    name,
                    std::regex(R"(^(?:scripts|shaders)/(?:[A-Za-z0-9_.-]+/)*[A-Za-z0-9_.-]+$)")) ||
                std::filesystem::path(name) != std::filesystem::path(name).lexically_normal() ||
                name.find("/../") != std::string::npos || name.ends_with("/..") ||
                name.find("/./") != std::string::npos || name.ends_with("/."))
                throw std::runtime_error("Invalid native source directory path.");
            const auto absolute = root_ / name;
            const auto contained = std::filesystem::weakly_canonical(absolute).lexically_relative(
                std::filesystem::canonical(root_));
            if (contained.empty() || *contained.begin() == "..")
                throw std::runtime_error("Source folder escapes the admitted Project.");
            for (auto cursor = absolute; cursor != root_; cursor = cursor.parent_path()) {
                std::error_code error;
                const auto status = std::filesystem::symlink_status(cursor, error);
                if (!error && std::filesystem::is_symlink(status))
                    throw std::runtime_error("Native source folder traverses a symbolic link.");
                if (error && error != std::errc::no_such_file_or_directory)
                    throw std::runtime_error("Native source folder cannot be inspected.");
            }
            return absolute;
        };
        const auto from = verified(source);
        if (kind == "create") {
            if (!std::filesystem::create_directory(from))
                throw std::runtime_error("WORKSPACE_REVISION_CONFLICT: source folder exists.");
        } else if (kind == "delete") {
            if (!std::filesystem::is_directory(from) || !std::filesystem::is_empty(from))
                throw std::runtime_error("Only an empty source folder may be removed.");
            if (!std::filesystem::remove(from))
                throw std::runtime_error("Source folder removal failed.");
        } else if (kind == "move") {
            const auto to = verified(target);
            if (source.substr(0, source.find('/')) != target.substr(0, target.find('/')) ||
                std::filesystem::exists(to) || !std::filesystem::is_directory(from) ||
                !std::filesystem::is_empty(from))
                throw std::runtime_error("Invalid native empty source folder relocation.");
            std::filesystem::rename(from, to);
        } else {
            throw std::runtime_error("Unknown native source directory operation.");
        }
        ++working_revision_;
        source_authority_->hint(source);
        if (!target.empty())
            source_authority_->hint(target);
        result.accepted = true;
        result.snapshot = snapshot();
    } catch (const std::exception& error) {
        result.error = error.what();
    }
    return result;
}

RoomSessionResult
ProjectSession::save_owners(std::uint64_t revision, const std::vector<std::string>& owners,
                            bool keep_mine, TransactionDecision comments,
                            const std::map<std::string, std::vector<std::string>>& paths,
                            const std::vector<std::string>& text_paths,
                            const std::optional<ProjectAssetTransition>& assets, SaveIntent intent)
{
    ScopedValidationStageTime<WorkCounter::NativeScopedSaveMicros> total_save;
    RoomSessionResult response;
    response.snapshot = snapshot();
    if (revision != working_revision_) {
        response.error = "Stale working revision.";
        return response;
    }
    if (source_authority_->uncertain()) {
        response.error = "Cannot save with uncertain Project source authority.";
        return response;
    }
    if (comments == TransactionDecision::Cancel) {
        response.error = "Comment or deletion approval canceled.";
        return response;
    }
    try {
        std::map<std::string, RoomSession*> selected;
        std::map<std::string, RoomSession*> deletions;
        for (const auto& owner : owners) {
            RoomSession* session = nullptr;
            if (owner == "project")
                session = source_.get();
            else if (const auto found = records_.find(owner); found != records_.end())
                session = found->second.get();
            else if (const auto found = deleted_records_.find(owner);
                     found != deleted_records_.end()) {
                if (!deletions.emplace(owner, found->second.get()).second)
                    throw std::runtime_error("Duplicate native deletion owner: " + owner);
                continue;
            }
            if (!session || !selected.emplace(owner, session).second)
                throw std::runtime_error("Unknown or duplicate native Save owner: " + owner);
        }
        // A source referenced by a record may be created or moved by the
        // same atomic native Save. Waive ONLY the corresponding missing-file
        // diagnostic, and ONLY for the exact destination in that journal.
        const auto creates_source = [&](std::string_view path) {
            if (!assets)
                return false;
            if (assets->kind == ProjectAssetTransition::Kind::Publish)
                return std::any_of(
                    assets->publications.begin(), assets->publications.end(),
                    [&](const auto& file) { return file.project_relative_path == path; });
            // Restore moves are stored as (original destination, trash source),
            // unlike ordinary moves. The journal below still checks the exact
            // trash identity, containment and destination absence.
            if (assets->kind == ProjectAssetTransition::Kind::Restore)
                return std::any_of(assets->moves.begin(), assets->moves.end(),
                                   [&](const auto& move) { return move.first == path; });
            if (assets->kind == ProjectAssetTransition::Kind::Move)
                return std::any_of(assets->moves.begin(), assets->moves.end(),
                                   [&](const auto& move) { return move.second == path; });
            if (assets->kind == ProjectAssetTransition::Kind::SourceFiles)
                return std::any_of(assets->source_files.begin(), assets->source_files.end(),
                                   [&](const auto& file) {
                                       return file.path == path && file.contents.has_value();
                                   });
            return false;
        };
        const auto staged_missing_source = [&](const std::string& owner,
                                               const RoomSessionSnapshot& state,
                                               const Diagnostic& diagnostic) {
            if (diagnostic.severity != "error")
                return false;
            try {
                const auto record = Json::parse(state.source_json);
                if (owner.starts_with("assets/") && diagnostic.code == "asset.source.missing")
                    return creates_source(
                        record.at("data").at("source").at("path").as<std::string>());
                if (owner.starts_with("assets/") && diagnostic.code == "asset.attachment.missing") {
                    const std::regex attachment_path("^(/" + owner +
                                                     R"()?/data/attachments/([0-9]+)/path$)");
                    std::smatch match;
                    if (!std::regex_match(diagnostic.path, match, attachment_path))
                        return false;
                    const auto& data = record.at("data");
                    if (!data.contains("attachments") || !data.at("attachments").is_array())
                        return false;
                    const auto index = std::stoull(match[2].str());
                    if (index >= data.at("attachments").size())
                        return false;
                    return creates_source(
                        data.at("attachments").at(index).at("path").as<std::string>());
                }
                if (owner.starts_with("materials/") &&
                    diagnostic.code == "material.shader.source-missing") {
                    const std::regex stage_path(
                        "^(/" + owner + R"()?/data/shader/(vertex|fragment|varying)/path$)");
                    std::smatch match;
                    if (!std::regex_match(diagnostic.path, match, stage_path))
                        return false;
                    const auto& shader = record.at("data").at("shader");
                    if (!shader.contains(match[2].str()))
                        return false;
                    const auto& source = shader.at(match[2].str());
                    return source.at("kind") == "project" &&
                           creates_source(source.at("path").as<std::string>());
                }
            } catch (...) {
            }
            return false;
        };
        const auto valid_with_staged_source = [&](const std::string& owner,
                                                  const RoomSessionSnapshot& state) {
            if (state.valid)
                return true;
            return std::any_of(state.diagnostics.begin(), state.diagnostics.end(),
                               [&](const auto& diagnostic) {
                                   return staged_missing_source(owner, state, diagnostic);
                               }) &&
                   std::all_of(state.diagnostics.begin(), state.diagnostics.end(),
                               [&](const auto& diagnostic) {
                                   return diagnostic.severity != "error" ||
                                          staged_missing_source(owner, state, diagnostic);
                               });
        };
        // Save validates the selected dirty owner and its already-inspected
        // dependents. Unrelated invalid owners must not block a scoped Save.
        // No working mutation occurs between the entry snapshot and this
        // scoped dependency check. Revalidating the full Project here repeats
        // expensive Test and Interaction scans without changing the answer.
        const auto& current = response.snapshot;
        for (const auto& [owner, session] : selected) {
            if (!session->snapshot().dirty)
                continue;
            const auto variable_id = owner.starts_with("variables/")
                                         ? owner.substr(std::string("variables/").size())
                                         : std::string{};
            const auto filter = paths.find(owner);
            const bool all_paths =
                filter == paths.end() || (filter->second.size() == 1 && filter->second[0] == "/");
            for (const auto& diagnostic : current.diagnostics) {
                // Informational and uncertain resolver findings remain visible,
                // but only errors can invalidate a scoped Save.
                if (diagnostic.severity != "error")
                    continue;
                const bool invalid_selected_record =
                    diagnostic.path.starts_with("/" + owner + "/") &&
                    (all_paths || std::any_of(filter->second.begin(), filter->second.end(),
                                              [&](const std::string& path) {
                                                  return paths_overlap("/" + owner + path,
                                                                       diagnostic.path);
                                              }));
                if (invalid_selected_record &&
                    staged_missing_source(owner, session->snapshot(), diagnostic))
                    continue;
                const bool invalid_localization =
                    owner.starts_with("i18n/") && diagnostic.source_path == owner;
                const bool trait_dependency =
                    owner == "traits" && (diagnostic.code.starts_with("authoring.trait.") ||
                                          diagnostic.code == "authoring.trait.missing_reference");
                const bool variable_dependency =
                    !variable_id.empty() &&
                    diagnostic.code == "authoring.condition.variable-type-mismatch" &&
                    diagnostic.message.find("'" + variable_id + "'") != std::string::npos;
                const bool verb_dependency =
                    owner.starts_with("verbs/") && diagnostic.path.starts_with("/interactions/") &&
                    (diagnostic.code == "authoring.interaction.slots" ||
                     diagnostic.code == "authoring.interaction.offer-slot" ||
                     diagnostic.code == "authoring.interaction.verb-missing" ||
                     diagnostic.code == "authoring.interaction.selector-disjoint") &&
                    diagnostic.message.find("'" + owner.substr(std::string("verbs/").size()) +
                                            "'") != std::string::npos;
                const bool scene_input_dependency =
                    owner.starts_with("scenes/") && diagnostic.code.starts_with("scene.input.") &&
                    diagnostic.message.find("Scene '" +
                                            owner.substr(std::string("scenes/").size()) + "'") !=
                        std::string::npos;
                const bool entrypoint_dependency =
                    owner == "project" &&
                    (diagnostic.code.starts_with("scene.entrypoint.") ||
                     diagnostic.code.starts_with("dialogue.entrypoint.")) &&
                    (all_paths || std::any_of(filter->second.begin(), filter->second.end(),
                                              [&](const std::string& path) {
                                                  return paths_overlap(path, "/entrypoint");
                                              }));
                const bool interaction_fallback_dependency =
                    owner == "project" &&
                    diagnostic.path.starts_with("/undefinedInteractionProgram") &&
                    (all_paths ||
                     std::any_of(filter->second.begin(), filter->second.end(),
                                 [&](const std::string& path) {
                                     return paths_overlap(path, "/undefinedInteractionProgram");
                                 }));
                const bool instance_dependency =
                    owner == "project" && diagnostic.path.starts_with("/interactableInstances/") &&
                    (diagnostic.code.starts_with("authoring.trait.") ||
                     diagnostic.code.starts_with("authoring.interactable.") ||
                     diagnostic.code.starts_with("authoring.inventory.")) &&
                    (all_paths || std::any_of(filter->second.begin(), filter->second.end(),
                                              [&](const std::string& path) {
                                                  return paths_overlap(path, diagnostic.path);
                                              }));
                bool owner_dependency = false;
                if (!current.normalized_json.empty() &&
                    diagnostic.path.starts_with("/interactableInstances/")) {
                    const auto start = std::string_view("/interactableInstances/").size();
                    const auto end = diagnostic.path.find('/', start);
                    const auto instance_id = diagnostic.path.substr(start, end - start);
                    const auto manifest = Json::parse(current.normalized_json);
                    const auto& instances = manifest.at("interactableInstances");
                    if (instances.contains(instance_id)) {
                        const auto& instance = instances.at(instance_id);
                        if (owner.starts_with("interactables/") &&
                            diagnostic.code.starts_with("authoring.interactable."))
                            owner_dependency = instance.at("definition").at("$ref").at("id") ==
                                               owner.substr(std::string("interactables/").size());
                        if (diagnostic.code.starts_with("authoring.inventory.") &&
                            instance.at("location").at("kind") == "inventory") {
                            const auto& inventory_owner =
                                instance.at("location").at("inventory").at("owner");
                            const auto kind = inventory_owner.at("kind").as<std::string>();
                            if (kind == "character")
                                owner_dependency =
                                    owner == "characters/" + inventory_owner.at("character")
                                                                 .at("$ref")
                                                                 .at("id")
                                                                 .as<std::string>();
                            else if (kind == "room-feature")
                                owner_dependency = owner == "rooms/" + inventory_owner.at("room")
                                                                           .at("$ref")
                                                                           .at("id")
                                                                           .as<std::string>();
                            else if ((kind == "interactable" || kind == "interactable-feature") &&
                                     owner.starts_with("interactables/")) {
                                const auto owner_id = inventory_owner.at("interactable")
                                                          .at("$ref")
                                                          .at("id")
                                                          .as<std::string>();
                                if (instances.contains(owner_id))
                                    owner_dependency =
                                        instances.at(owner_id)
                                            .at("definition")
                                            .at("$ref")
                                            .at("id") ==
                                        owner.substr(std::string("interactables/").size());
                            }
                        }
                    }
                }
                if (invalid_selected_record || invalid_localization || trait_dependency ||
                    variable_dependency || verb_dependency || scene_input_dependency ||
                    entrypoint_dependency || interaction_fallback_dependency ||
                    instance_dependency || owner_dependency)
                    throw std::runtime_error("Cannot save invalid dependent Project record: " +
                                             diagnostic.path);
            }
        }
        std::vector<YamlTransactionTarget> targets;
        std::map<std::string, Json> projected;
        // The approval covers one atomic Save, not one record. Collect every
        // deletion impact before returning the confirmation request; approval
        // for the first record must never silently authorize the others.
        if (comments == TransactionDecision::KeepComments) {
            for (const auto& [owner, session] : deletions) {
                const auto comment = review_comment(session->disk_source_, "/");
                if (!comment.empty())
                    response.comment_impacts.push_back(
                        {session->source_path().lexically_relative(root_).generic_string(), "/",
                         comment, "deleted"});
            }
            if (!response.comment_impacts.empty())
                throw std::runtime_error(
                    "Deleting commented records requires explicit Remove Comments approval.");
        }
        for (const auto& [owner, session] : deletions) {
            const auto state = session->snapshot();
            const auto filter = paths.find(owner);
            if (filter != paths.end() &&
                (filter->second.size() != 1 || filter->second.front() != "/"))
                throw std::runtime_error("A record deletion requires whole-owner Save: " + owner);
            if (state.disk_source_revision == "absent")
                throw std::runtime_error("Cannot delete a record without a saved baseline.");
            YamlTransactionTarget removal;
            removal.path = session->source_path().lexically_relative(root_).generic_string();
            removal.expected_revision = state.disk_source_revision;
            removal.baseline_source = session->disk_source_;
            removal.erase = true;
            targets.push_back(std::move(removal));
            // A Layout's local source companions belong to its physical
            // record directory. Journal their deletion with layout.yaml so a
            // failed Save cannot strand only one half of the record.
            if (owner.starts_with("layouts/")) {
                for (const char* extension : {"rml", "rcss", "lua"}) {
                    const auto file =
                        session->source_path().parent_path() / (std::string("layout.") + extension);
                    if (!std::filesystem::exists(file) && !std::filesystem::is_symlink(file)) {
                        if (session->layout_companion_sources_.contains(extension))
                            throw std::runtime_error(
                                "WORKSPACE_REVISION_CONFLICT: removed Layout companion.");
                        continue;
                    }
                    if (!std::filesystem::is_regular_file(file) ||
                        std::filesystem::is_symlink(file))
                        throw std::runtime_error("Unsafe Layout source companion: " +
                                                 file.string());
                    const auto pinned = session->layout_companion_sources_.find(extension);
                    if (pinned == session->layout_companion_sources_.end())
                        throw std::runtime_error(
                            "WORKSPACE_REVISION_CONFLICT: added Layout companion.");
                    YamlTransactionTarget sidecar;
                    sidecar.path = file.lexically_relative(root_).generic_string();
                    if (text_source_overlays_.contains(sidecar.path))
                        throw std::runtime_error(
                            "Cannot remove a Layout with an unsaved source companion: " +
                            sidecar.path);
                    // Stage-time bytes are the CAS baseline, never current
                    // bytes re-read opportunistically during Save.
                    sidecar.baseline_source = pinned->second;
                    sidecar.expected_revision = exact_source_revision(sidecar.baseline_source);
                    sidecar.erase = true;
                    // Retain the physical Layout companion in a transactionally
                    // owned, deterministic tombstone. Undo may occur after a
                    // worker restart; an in-memory byte cache is insufficient.
                    // The archive must be absent, so an unrelated historical
                    // tombstone can never be silently overwritten.
                    YamlTransactionTarget archive;
                    archive.path = ".noveltea/trash/layouts/" +
                                   owner.substr(sizeof("layouts/") - 1) + "/layout." + extension;
                    archive.expected_revision = "absent";
                    archive.create_source = sidecar.baseline_source;
                    targets.push_back(std::move(sidecar));
                    targets.push_back(std::move(archive));
                }
            }
        }
        for (const auto& [owner, session] : selected) {
            const auto state = session->snapshot();
            if (!state.dirty)
                continue;
            if (!keep_mine && state.disk_source_revision == "absent" &&
                !state.conflicting_paths.empty())
                throw std::runtime_error("Unresolved external deletion conflict: " + owner);
            if (state.disk_source_revision == "absent") {
                if (!valid_with_staged_source(owner, state))
                    throw std::runtime_error("Cannot create invalid Project record: " + owner);
                const auto source_path =
                    session->source_path().lexically_relative(root_).generic_string();
                if (std::filesystem::exists(session->source_path()) ||
                    std::filesystem::is_symlink(session->source_path()))
                    throw std::runtime_error("WORKSPACE_REVISION_CONFLICT: " + source_path);
                YamlTransactionTarget creation;
                creation.path = source_path;
                creation.expected_revision = "absent";
                bool valid_speech = false;
                creation.create_source = session->is_speech_
                                             ? speech_working_text(state.source_json, valid_speech)
                                             : state.source_json;
                projected.emplace(owner, Json::parse(*creation.create_source));
                targets.push_back(std::move(creation));
                if (owner.starts_with("scripts/")) {
                    const auto path = owner + ".lua";
                    // A module may intentionally reference an existing, independently owned file.
                    if (projected.at(owner).at("data").at("source").at("path") == path &&
                        !creates_source(path) && !std::filesystem::exists(root_ / path)) {
                        YamlTransactionTarget script;
                        script.path = path;
                        script.expected_revision = "absent";
                        script.create_source = "return {}\n";
                        script.raw_asset_file = true;
                        targets.push_back(std::move(script));
                    }
                }
                if (owner.starts_with("layouts/")) {
                    if (!session->layout_companion_origin_.empty()) {
                        const bool archived = session->layout_companion_origin_.starts_with(
                            ".noveltea/trash/layouts/");
                        const auto previous =
                            archived ? root_ / session->layout_companion_origin_
                                     : root_ / "records" / session->layout_companion_origin_;
                        for (const char* extension : {"rml", "rcss", "lua"}) {
                            const auto original = previous / (std::string("layout.") + extension);
                            const auto staged = session->layout_companion_sources_.find(extension);
                            if (std::filesystem::is_symlink(original) ||
                                (staged == session->layout_companion_sources_.end()
                                     ? std::filesystem::exists(original)
                                     : !std::filesystem::is_regular_file(original) ||
                                           read_bytes(original) != staged->second))
                                throw std::runtime_error(
                                    "WORKSPACE_REVISION_CONFLICT: Layout companion changed since "
                                    "staging: " +
                                    original.string());
                            if (archived && staged != session->layout_companion_sources_.end()) {
                                YamlTransactionTarget removal;
                                removal.path = original.lexically_relative(root_).generic_string();
                                removal.expected_revision = exact_source_revision(staged->second);
                                removal.baseline_source = staged->second;
                                removal.erase = true;
                                targets.push_back(std::move(removal));
                            }
                        }
                    }
                    for (const auto& [extension, bytes] : session->layout_companion_sources_) {
                        YamlTransactionTarget sidecar;
                        sidecar.path =
                            (session->source_path().parent_path() / ("layout." + extension))
                                .lexically_relative(root_)
                                .generic_string();
                        if (std::filesystem::exists(root_ / sidecar.path) ||
                            std::filesystem::is_symlink(root_ / sidecar.path))
                            throw std::runtime_error("WORKSPACE_REVISION_CONFLICT: " +
                                                     sidecar.path);
                        sidecar.expected_revision = "absent";
                        sidecar.create_source = bytes;
                        targets.push_back(std::move(sidecar));
                    }
                }
                continue;
            }
            auto filter = paths.find(owner);
            if (filter != paths.end() && filter->second.size() == 1 &&
                filter->second.front() == "/")
                filter = paths.end();
            if (filter != paths.end() && filter->second.empty())
                throw std::runtime_error("Empty logical Save path selection.");
            if (!keep_mine &&
                std::any_of(session->conflicting_paths_.begin(), session->conflicting_paths_.end(),
                            [&](const std::string& conflict) {
                                return filter == paths.end() ||
                                       std::any_of(filter->second.begin(), filter->second.end(),
                                                   [&](const std::string& path) {
                                                       return paths_overlap(path, conflict);
                                                   });
                            }))
                throw std::runtime_error("External changes conflict with unsaved edits in '" +
                                         owner + "'. Choose Use Disk or Keep Mine.");
            // Keep Mine is still tied to the newly reconciled exact baseline.
            // Even a second external edit between Prepare and Commit is refused.
            std::vector<YamlValueEdit> edits;
            const auto base = Json::parse(session->disk_json_);
            const auto working = Json::parse(session->working_json_);
            Json target = working;
            if (filter != paths.end()) {
                target = base;
                for (const auto& path : filter->second)
                    select_path(target, working, path);
            }
            if (target == base)
                continue;
            auto validation = session->clone();
            validation->working_json_ = target.to_string();
            if (!valid_with_staged_source(owner, validation->snapshot()))
                throw std::runtime_error("Cannot save invalid working source: " + owner);
            if (session->is_speech_) {
                bool valid_speech = false;
                YamlTransactionTarget sidecar;
                sidecar.path = session->source_path().lexically_relative(root_).generic_string();
                sidecar.expected_revision = session->disk_revision_;
                sidecar.baseline_source = session->disk_source_;
                sidecar.raw_text_source = speech_working_text(target.to_string(), valid_speech);
                projected.emplace(owner, Json::parse(*sidecar.raw_text_source));
                targets.push_back(std::move(sidecar));
                continue;
            }
            source_diff(&base, &target, "", session->unsaved_patches_, edits);
            projected.emplace(owner, std::move(target));
            targets.push_back({session->source_path().lexically_relative(root_).generic_string(),
                               session->disk_revision_, session->disk_source_, std::move(edits)});
        }
        std::set<std::string> selected_text;
        for (const auto& path : text_paths) {
            if (!selected_text.insert(path).second ||
                !(analyzable_text_path(path) ||
                  (path.starts_with("shaders/") && path.ends_with(".sc"))) ||
                !text_source_paths_.contains(path) || !text_disk_revisions_.contains(path) ||
                path.starts_with("inline/"))
                throw std::runtime_error("Unknown or duplicate native text Save source: " + path);
            const auto overlay = text_source_overlays_.find(path);
            if (overlay == text_source_overlays_.end())
                throw std::runtime_error("Native mixed Save requires staged text: " + path);
            const auto root = std::filesystem::canonical(root_);
            const auto canonical = std::filesystem::weakly_canonical(root_ / path);
            const auto relative = canonical.lexically_relative(root);
            if (relative.empty() || relative == "." || *relative.begin() == ".." ||
                relative.generic_string() != path)
                throw std::runtime_error("Native text Save escapes Project root: " + path);
            const auto original_revision = source_revision_or_absent(canonical);
            const auto original =
                original_revision == "absent" ? std::string{} : read_bytes(canonical);
            if (original_revision != text_disk_revisions_.at(path) ||
                original_revision != text_overlay_disk_revisions_.at(path))
                throw std::runtime_error("WORKSPACE_REVISION_CONFLICT: " + path);
            YamlTransactionTarget text_target;
            text_target.path = path;
            text_target.expected_revision = text_disk_revisions_.at(path);
            text_target.baseline_source = original;
            text_target.raw_text_source = overlay->second;
            targets.push_back(std::move(text_target));
        }
        std::vector<std::pair<std::string, std::string>> asset_moves;
        if (assets) {
            if (assets->paths.size() > 2000 || assets->moves.size() > 2000 ||
                assets->publications.size() > 2000 || assets->source_files.size() > 256 ||
                (static_cast<int>(!assets->paths.empty()) +
                     static_cast<int>(!assets->moves.empty()) +
                     static_cast<int>(!assets->publications.empty()) +
                     static_cast<int>(!assets->source_files.empty()) >
                 1))
                throw std::runtime_error("Invalid native Asset transition selection.");
            const auto safe_path = [&](const std::string& relative, bool trash,
                                       bool source_file = false) {
                const auto prefix = trash ? ".noveltea/trash/assets/" : "assets/";
                if (!(relative.starts_with(prefix) ||
                      (!trash && relative.starts_with("support/")) ||
                      (source_file &&
                       (relative.starts_with("scripts/") || relative.starts_with("shaders/")))) ||
                    (relative.size() <= std::strlen(prefix) && !source_file) ||
                    relative.find('\\') != std::string::npos ||
                    relative.find(':') != std::string::npos ||
                    relative.find('\0') != std::string::npos ||
                    std::filesystem::path(relative).is_absolute() ||
                    std::filesystem::path(relative) !=
                        std::filesystem::path(relative).lexically_normal())
                    throw std::runtime_error("Unsafe native Asset transition path: " + relative);
                const auto candidate = root_ / relative;
                const auto contained =
                    std::filesystem::weakly_canonical(candidate).lexically_relative(
                        std::filesystem::canonical(root_));
                if (contained.empty() || *contained.begin() == "..")
                    throw std::runtime_error("Native Asset transition escapes Project root.");
                for (auto parent = candidate; parent != root_; parent = parent.parent_path()) {
                    std::error_code error;
                    const auto status = std::filesystem::symlink_status(parent, error);
                    if (!error && std::filesystem::is_symlink(status))
                        throw std::runtime_error("Native Asset transition follows a symlink.");
                    if (error && error != std::errc::no_such_file_or_directory)
                        throw std::runtime_error("Cannot inspect Asset transition path.");
                }
                return candidate;
            };
            const auto append_move = [&](const std::string& from, const std::string& to) {
                const auto source = safe_path(from, from.starts_with(".noveltea/"));
                safe_path(to, to.starts_with(".noveltea/"));
                if (!std::filesystem::is_regular_file(source))
                    throw std::runtime_error("Asset transition source is missing: " + from);
                const auto bytes = read_bytes(source);
                YamlTransactionTarget remove;
                remove.path = from;
                remove.expected_revision = exact_source_revision(bytes);
                remove.baseline_source = bytes;
                remove.erase = true;
                remove.raw_asset_file = true;
                targets.push_back(std::move(remove));
                YamlTransactionTarget create;
                create.path = to;
                create.expected_revision = "absent";
                create.create_source = bytes;
                create.raw_asset_file = true;
                targets.push_back(std::move(create));
            };
            if (assets->kind == ProjectAssetTransition::Kind::SourceFiles) {
                if (assets->source_files.empty())
                    throw std::runtime_error("Empty native source file transaction.");
                for (const auto& file : assets->source_files) {
                    const bool source =
                        (file.path.starts_with("scripts/") && file.path.ends_with(".lua")) ||
                        (file.path.starts_with("shaders/") && file.path.ends_with(".sc"));
                    const bool attachment =
                        file.path.starts_with("assets/") || file.path.starts_with("support/");
                    if (!source && !attachment)
                        throw std::runtime_error("Invalid native source transaction path: " +
                                                 file.path);
                    if (file.contents && file.contents->size() > 4 * 1024 * 1024)
                        throw std::runtime_error("Native source file exceeds the size limit.");
                    const auto absolute = safe_path(file.path, false, true);
                    const auto on_disk = std::filesystem::is_regular_file(absolute)
                                             ? read_bytes(absolute)
                                             : std::string{};
                    const auto observed = std::filesystem::exists(absolute)
                                              ? exact_source_revision(on_disk)
                                              : std::string("absent");
                    if ((observed == "absent"
                             ? file.expected_revision != "absent"
                             : !source_revision_matches(on_disk, file.expected_revision)) ||
                        (!file.contents && observed == "absent"))
                        throw std::runtime_error("WORKSPACE_REVISION_CONFLICT: " + file.path);
                    YamlTransactionTarget target;
                    target.path = file.path;
                    target.expected_revision = file.expected_revision;
                    target.baseline_source = on_disk;
                    target.raw_asset_file = true;
                    if (!file.contents)
                        target.erase = true;
                    else if (observed == "absent")
                        target.create_source = *file.contents;
                    else
                        target.raw_text_source = *file.contents;
                    targets.push_back(std::move(target));
                }
            } else if (assets->kind == ProjectAssetTransition::Kind::Trash) {
                static std::atomic<std::uint64_t> serial{0};
                const auto transaction_id =
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                    "-" + std::to_string(std::random_device{}()) + "-" + std::to_string(++serial);
                for (const auto& source : assets->paths) {
                    const auto trash = ".noveltea/trash/assets/" + transaction_id + "/" + source;
                    append_move(source, trash);
                    asset_moves.emplace_back(source, trash);
                }
            } else if (assets->kind == ProjectAssetTransition::Kind::Restore) {
                for (const auto& [source, trash] : assets->moves) {
                    const auto suffix = "/" + source;
                    const auto token_start = std::string_view(".noveltea/trash/assets/").size();
                    if (!trash.starts_with(".noveltea/trash/assets/") || !trash.ends_with(suffix) ||
                        trash.find('/', token_start) != trash.size() - suffix.size())
                        throw std::runtime_error("Restore source does not match Asset trash move.");
                    append_move(trash, source);
                }
            } else if (assets->kind == ProjectAssetTransition::Kind::Move) {
                if (assets->moves.empty())
                    throw std::runtime_error("Native Asset move needs a source and destination.");
                for (const auto& [source, target] : assets->moves) {
                    if (!source.starts_with("assets/") && !source.starts_with("support/"))
                        throw std::runtime_error(
                            "Native organization requires an Asset or support source.");
                    append_move(source, target);
                }
            } else {
                std::set<std::string> destinations;
                std::set<std::string> staging_sources;
                for (const auto& file : assets->publications) {
                    const auto destination = safe_path(file.project_relative_path, false);
                    const auto& staging = file.staged_relative_path;
                    if (!staging.starts_with(".noveltea/native-asset-import/") ||
                        staging.find('/', std::strlen(".noveltea/native-asset-import/")) !=
                            std::string::npos ||
                        staging.find('\\') != std::string::npos ||
                        std::filesystem::path(staging) !=
                            std::filesystem::path(staging).lexically_normal() ||
                        !destinations.insert(file.project_relative_path).second ||
                        !staging_sources.insert(staging).second)
                        throw std::runtime_error("Invalid native Asset staging identity.");
                    // Reuse the same symlink and containment checks as ordinary
                    // transition files, but restrict staging to its private root.
                    const auto source = root_ / staging;
                    const auto canonical_root = std::filesystem::canonical(root_);
                    if (!std::filesystem::is_regular_file(source) ||
                        std::filesystem::is_symlink(source) ||
                        std::filesystem::weakly_canonical(source)
                                .lexically_relative(canonical_root)
                                .generic_string() != staging)
                        throw std::runtime_error("Unsafe native Asset staged source.");
                    const auto bytes = read_bytes(source);
                    if (!source_revision_matches(bytes, file.source_revision))
                        throw std::runtime_error("WORKSPACE_REVISION_CONFLICT: " + staging);
                    YamlTransactionTarget remove;
                    remove.path = staging;
                    remove.expected_revision = file.source_revision;
                    remove.baseline_source = bytes;
                    remove.erase = true;
                    remove.raw_asset_file = true;
                    targets.push_back(std::move(remove));
                    YamlTransactionTarget create;
                    create.path = file.project_relative_path;
                    create.expected_revision = "absent";
                    create.create_source = bytes;
                    create.raw_asset_file = true;
                    targets.push_back(std::move(create));
                }
            }
        }
        if (targets.empty()) {
            response.accepted = true;
            return response;
        }
        YamlTransactionService writer(root_);
        writer.set_invalid_sources(source_authority_->invalid_source_paths(), false);
        const auto prepared = writer.prepare(targets, comments);
        if (!prepared.accepted)
            throw std::runtime_error(prepared.error);
        if (prepared.targets.size() != targets.size())
            throw std::runtime_error(
                "Native Save cannot treat an unapplied dirty owner as successfully persisted.");
        if (comments == TransactionDecision::KeepComments) {
            for (const auto& proposed : prepared.targets)
                if (proposed.erase)
                    for (const auto& path : proposed.affected_comments)
                        response.comment_impacts.push_back(
                            {proposed.path, path, review_comment(proposed.before_source, path),
                             "deleted"});
            if (!response.comment_impacts.empty())
                throw std::runtime_error(
                    "Deleting commented records requires explicit Remove Comments approval.");
        }
        for (const auto& proposed : prepared.targets) {
            if (const auto asset = std::find_if(targets.begin(), targets.end(),
                                                [&](const auto& target) {
                                                    return target.raw_asset_file &&
                                                           target.path == proposed.path;
                                                });
                asset != targets.end()) {
                if (proposed.after_revision !=
                    (asset->erase
                         ? "absent"
                         : exact_source_revision(asset->create_source ? *asset->create_source
                                                                      : *asset->raw_text_source)))
                    throw std::runtime_error("Native Asset journal changed staged file bytes.");
                continue;
            }
            if (proposed.erase) {
                const auto restored_archive =
                    std::find_if(selected.begin(), selected.end(), [&](const auto& item) {
                        if (!item.second->layout_companion_origin_.starts_with(
                                ".noveltea/trash/layouts/"))
                            return false;
                        for (const char* extension : {"rml", "rcss", "lua"})
                            if ((root_ / item.second->layout_companion_origin_ /
                                 (std::string("layout.") + extension))
                                    .lexically_relative(root_)
                                    .generic_string() == proposed.path)
                                return true;
                        return false;
                    });
                if (restored_archive != selected.end() && proposed.after_revision == "absent")
                    continue;
                const auto deleted =
                    std::find_if(deletions.begin(), deletions.end(), [&](const auto& item) {
                        const auto source = item.second->source_path();
                        if (source.lexically_relative(root_).generic_string() == proposed.path)
                            return true;
                        if (!item.first.starts_with("layouts/"))
                            return false;
                        for (const char* extension : {"lua", "rml", "rcss"})
                            if ((source.parent_path() / (std::string("layout.") + extension))
                                    .lexically_relative(root_)
                                    .generic_string() == proposed.path)
                                return true;
                        return false;
                    });
                if (deleted == deletions.end() || proposed.after_revision != "absent")
                    throw std::runtime_error(
                        "Native structural deletion projected an unknown source.");
                continue;
            }
            if (proposed.path.starts_with(".noveltea/trash/layouts/")) {
                const auto archived =
                    std::find_if(deletions.begin(), deletions.end(), [&](const auto& item) {
                        if (!item.first.starts_with("layouts/"))
                            return false;
                        const auto base = ".noveltea/trash/layouts/" +
                                          item.first.substr(sizeof("layouts/") - 1) + "/";
                        for (const char* extension : {"rml", "rcss", "lua"})
                            if (proposed.path == base + "layout." + extension)
                                return proposed.after_source ==
                                       read_bytes(item.second->source_path().parent_path() /
                                                  (std::string("layout.") + extension));
                        return false;
                    });
                if (archived == deletions.end())
                    throw std::runtime_error("Unrecognized Layout archive creation.");
                continue;
            }
            if (selected_text.contains(proposed.path)) {
                if (proposed.after_source != text_source_overlays_.at(proposed.path))
                    throw std::runtime_error(
                        "Native text Save projection differs from staged bytes.");
                continue;
            }
            if (const auto created_sidecar = std::find_if(
                    selected.begin(), selected.end(),
                    [&](const auto& item) {
                        if (!item.first.starts_with("layouts/"))
                            return false;
                        const auto& sources = item.second->layout_companion_sources_;
                        for (const auto& [extension, bytes] : sources)
                            if ((item.second->source_path().parent_path() / ("layout." + extension))
                                    .lexically_relative(root_)
                                    .generic_string() == proposed.path)
                                return bytes == proposed.after_source;
                        return false;
                    });
                created_sidecar != selected.end())
                continue;
            const auto reopened = open_yaml_source(proposed.after_source);
            if (!reopened.accepted)
                throw std::runtime_error("Proposed Save source cannot be reopened.");
            auto found = std::find_if(selected.begin(), selected.end(), [&](const auto& item) {
                return item.second->source_path().lexically_relative(root_).generic_string() ==
                       proposed.path;
            });
            if (found == selected.end())
                throw std::runtime_error("Save projection contains an unexpected source.");
            const auto actual = Json::parse(reopened.source_json);
            std::vector<RoomPatch> differences;
            json_delta(&actual, &projected.at(found->first), "", differences);
            // YAML is a mapping, so its key order is nonsemantic. libfyaml
            // may reorder fields when inserting a newly authored source key;
            // ordered-json equality would incorrectly reject that Save.
            if (!differences.empty())
                throw std::runtime_error("Save projection differs from the working Project at " +
                                         differences.front().path + ".");
        }
        // Save All is always journaled, including a single dirty record.
        // Only an explicitly requested ordinary record Save with no linked
        // physical operations may bypass the multi-file recovery journal.
        const bool solitary_existing_record =
            intent == SaveIntent::ExplicitSingleFile && selected.size() == 1 && deletions.empty() &&
            text_paths.empty() && !assets && targets.size() == 1 &&
            YamlTransactionService::single_file_eligible(prepared);
        const auto committed = solitary_existing_record
                                   ? writer.commit_single_file(prepared, comments)
                                   : writer.commit(prepared, comments);
        if (!committed.accepted) {
            source_authority_->coverage_lost();
            throw std::runtime_error(committed.error);
        }
        response.asset_trash_moves = std::move(asset_moves);
        // Own-write acknowledgments advance physical proof without an external
        // delta. Validation still needs to retire source-dependent diagnostics
        // (for example, a Material whose shader is created by this journal).
        for (const auto& target : prepared.targets)
            if (target.path != "project.yaml" &&
                (target.path.starts_with("assets/") || target.path.starts_with("support/") ||
                 target.path.starts_with("scripts/") || target.path.starts_with("shaders/") ||
                 target.path.starts_with("records/") || target.path.starts_with("i18n/") ||
                 target.path.starts_with("speech/") || target.path == "traits.yaml" ||
                 target.path == "editor.yaml" || target.path == "typography.yaml"))
                validation_pending_source_revisions_.insert_or_assign(target.path,
                                                                      target.after_revision);
        for (const auto& target : prepared.targets)
            if (const auto asset = std::find_if(targets.begin(), targets.end(),
                                                [&](const auto& candidate) {
                                                    return candidate.raw_asset_file &&
                                                           candidate.path == target.path;
                                                });
                asset != targets.end() &&
                (target.path.starts_with("assets/") || target.path.starts_with("support/") ||
                 target.path.starts_with("scripts/") || target.path.starts_with("shaders/")) &&
                !source_authority_->acknowledge_own_write(target.path, target.after_revision))
                source_authority_->coverage_lost();
        for (const auto& [owner, session] : selected) {
            const auto it = std::find_if(
                prepared.targets.begin(), prepared.targets.end(),
                [&](const PreparedYamlTarget& target) {
                    return target.path ==
                           session->source_path().lexically_relative(root_).generic_string();
                });
            if (it == prepared.targets.end())
                continue;
            session->disk_source_ = it->after_source;
            session->disk_revision_ = it->after_revision;
            session->disk_json_ = open_yaml_source(it->after_source).source_json;
            session->layout_companion_sources_.clear();
            session->layout_companion_origin_.clear();
            session->snapshot_cache_.reset();
            auto filter = paths.find(owner);
            if (filter != paths.end() && filter->second.size() == 1 &&
                filter->second.front() == "/")
                filter = paths.end();
            if (filter == paths.end())
                session->working_json_ = session->disk_json_;
            if (filter == paths.end())
                session->conflicting_paths_.clear();
            else {
                auto& conflicts = session->conflicting_paths_;
                conflicts.erase(std::remove_if(conflicts.begin(), conflicts.end(),
                                               [&](const std::string& conflict) {
                                                   return std::any_of(
                                                       filter->second.begin(), filter->second.end(),
                                                       [&](const std::string& path) {
                                                           return paths_overlap(conflict, path);
                                                       });
                                               }),
                                conflicts.end());
            }
            session->unsaved_patches_.clear();
            const auto remaining_base = Json::parse(session->disk_json_);
            const auto remaining_working = Json::parse(session->working_json_);
            json_delta(&remaining_base, &remaining_working, "", session->unsaved_patches_);
            ++session->working_revision_;
            response.affected_records.push_back(owner);
            if (!source_authority_->acknowledge_own_write(it->path, it->after_revision))
                source_authority_->coverage_lost();
        }
        for (const auto& [owner, session] : deletions) {
            const auto relative = session->source_path().lexically_relative(root_).generic_string();
            if (const auto it = std::find_if(prepared.targets.begin(), prepared.targets.end(),
                                             [&](const PreparedYamlTarget& target) {
                                                 return target.path == relative && target.erase;
                                             });
                it != prepared.targets.end()) {
                deleted_records_.erase(owner);
                // The physical record is gone. Do not retain its previously
                // invalid editor RoomSession as a live semantic graph owner.
                // A later Undo can recreate it from the command's inverse.
                records_.erase(owner);
                // Our own committed write is consumed by SourceAuthority and
                // will not appear in its next external-change delta. Feed the
                // physical deletion into incremental validation explicitly so
                // its prior invalid disk contribution is evicted as well.
                validation_pending_source_revisions_.insert_or_assign(relative, "absent");
                response.affected_records.push_back(owner);
                if (!source_authority_->acknowledge_own_write(relative, "absent"))
                    source_authority_->coverage_lost();
            }
        }
        for (const auto& target : prepared.targets) {
            // Removed scripts must leave the inventory with the commit too. Waiting for the
            // observer lets the next preparation reject the moved-from path as externally changed.
            const bool script =
                target.path.starts_with("scripts/") && target.path.ends_with(".lua") &&
                (target.before_revision == "absent" || target.after_revision == "absent");
            if (!script &&
                !(target.path.starts_with("records/layouts/") && analyzable_text_path(target.path)))
                continue;
            // Own-write acknowledgment consumes the filesystem addition from
            // the next observer delta. Admit these newly created sources into
            // the live analysis inventory now, rather than waiting for a delta
            // which will never be emitted for our own transaction.
            if (target.after_revision == "absent") {
                text_source_paths_.erase(target.path);
                text_disk_revisions_.erase(target.path);
            } else {
                text_source_paths_.insert(target.path);
                text_disk_revisions_.insert_or_assign(target.path, target.after_revision);
            }
            text_analysis_cache_.erase(target.path);
            if (!script &&
                !source_authority_->acknowledge_own_write(target.path, target.after_revision))
                source_authority_->coverage_lost();
        }
        for (const auto& target : prepared.targets) {
            if (!selected_text.contains(target.path))
                continue;
            text_disk_revisions_.insert_or_assign(target.path, target.after_revision);
            text_source_overlays_.erase(target.path);
            text_overlay_disk_revisions_.erase(target.path);
            text_analysis_cache_.erase(target.path);
            if (target.path.starts_with("shaders/") && target.path.ends_with(".sc")) {
                shader_overlays_.erase(target.path);
                material_compiler_results_.clear();
            }
            response.affected_records.push_back("source:" + target.path);
            if (!source_authority_->acknowledge_own_write(target.path, target.after_revision))
                source_authority_->coverage_lost();
        }
        std::sort(response.affected_records.begin(), response.affected_records.end());
        response.affected_records.erase(
            std::unique(response.affected_records.begin(), response.affected_records.end()),
            response.affected_records.end());
        ++working_revision_;
        response.accepted = true;
        const auto prior = response.snapshot;
        if (std::any_of(response.affected_records.begin(), response.affected_records.end(),
                        [](const auto& owner) { return owner.starts_with("i18n/"); }))
            localization_cache_.reset();
        std::size_t dirty_count = 0;
        response.snapshot = snapshot_with_dirty_count(&dirty_count);
        try {
            if (solitary_existing_record && !source_authority_->uncertain()) {
                // An explicit one-file Save already published this diagnostic
                // baseline. Consume and verify its own-write watcher hints now,
                // rather than forcing the next Patch to rebuild a second baseline.
                // A physical delta, lost watcher coverage, or concurrent writer
                // must never authorize reuse of the pre-observation snapshot.
                const auto observation = observe_sources();
                if (observation.authoritative && observation.unchanged &&
                    !observation.full_rescan) {
                    if (const auto* revisions = source_authority_->verified_revisions_view();
                        revisions && source_authority_->fence()) {
                        const auto& saved_owner = selected.begin()->second;
                        rebase_localization_after_verified_room_save(
                            localization_structured_sources_, prepared.targets.front().path,
                            saved_owner->snapshot().source_json, *revisions);
                        patch_published_source_generation_ =
                            source_authority_->revision_generation();
                        patch_published_watch_epoch_ = source_authority_->watch_epoch();
                        patch_published_snapshot_ = response.snapshot;
                        patch_published_dirty_count_ = dirty_count;
                    }
                }
            }
        } catch (...) {
            // This optional cache prime runs after durable acknowledgement.
            // Failure must not make a committed source look unsaved.
            patch_published_snapshot_.reset();
        }
        diagnostic_delta(response, prior);
    } catch (const std::exception& exception) {
        response.error = exception.what();
    }
    return response;
}

RoomSessionResult
ProjectSession::patch(std::uint64_t revision, const std::vector<RoomPatch>& patches,
                      const std::map<std::string, std::string>& disk_preconditions,
                      const std::map<std::string, std::string>& layout_copy_sources)
{
    RoomSessionResult response;
    // A previous Patch already produced the complete diagnostic baseline.
    // Reuse it only if the synchronous native watcher proves that no physical
    // source (including Asset membership) changed since that publication.
    // Revision checks alone would miss inspections and external edits.
    const auto* revisions = source_authority_->verified_revisions_view();
    const bool same_generation =
        patch_published_snapshot_ &&
        patch_published_snapshot_->working_revision == working_revision_ &&
        patch_published_watch_epoch_ == source_authority_->watch_epoch() && revisions &&
        patch_published_source_generation_ == source_authority_->revision_generation() &&
        source_authority_->fence() &&
        patch_published_watch_epoch_ == source_authority_->watch_epoch();
    if (same_generation)
        count_validation_work<WorkCounter::ProjectPatchBaselineReuses>();
    std::size_t dirty_count = 0;
    if (same_generation) {
        response.snapshot = *patch_published_snapshot_;
        dirty_count = patch_published_dirty_count_;
    } else {
        response.snapshot = snapshot_with_dirty_count(&dirty_count);
    }
    patch_published_snapshot_.reset();
    const auto retain_proven_noop = [&] {
        if (same_generation && source_authority_->verified_revisions_view() &&
            patch_published_source_generation_ == source_authority_->revision_generation() &&
            patch_published_watch_epoch_ == source_authority_->watch_epoch()) {
            // The next use still fences, so a queued physical event cannot
            // silently certify the retained no-op/rejected revision.
            patch_published_snapshot_ = response.snapshot;
            patch_published_dirty_count_ = dirty_count;
        }
    };
    if (revision != working_revision_) {
        response.error = "Stale working revision.";
        retain_proven_noop();
        return response;
    }
    if (patches.empty()) {
        response.accepted = true;
        retain_proven_noop();
        return response;
    }
    try {
        for (const auto& [owner, expected] : disk_preconditions) {
            std::filesystem::path path;
            if (owner == "project")
                path = root_ / "project.yaml";
            else if (owner == "editor")
                path = root_ / "editor.yaml";
            else if (owner == "traits")
                path = root_ / "traits.yaml";
            else if (owner == "typography")
                path = root_ / "typography.yaml";
            else if (owner.starts_with("i18n/") && tracked_fragment(owner))
                path = root_ / owner;
            else if (speech_owner(owner))
                path = root_ / speech_owner_path(owner);
            else {
                const auto slash = owner.find('/');
                if (slash == std::string::npos)
                    throw std::runtime_error("Invalid disk precondition owner.");
                const auto family = owner.substr(0, slash);
                const auto id = owner.substr(slash + 1);
                if (!record_contracts().contains(family) || !is_id(id))
                    throw std::runtime_error("Invalid disk precondition owner.");
                path = family == "layouts" ? root_ / "records" / family / id / "layout.yaml"
                                           : root_ / "records" / family / (id + ".yaml");
            }
            if (source_revision_algorithm(expected) == SourceRevisionAlgorithm::Invalid ||
                source_revision_or_absent(path) != expected)
                throw std::runtime_error("Recovery source conflict for " + owner);
        }
    } catch (const std::exception& error) {
        response.error = error.what();
        return response;
    }
    // Copy-on-write for the complete batch. A failure in any owner leaves every
    // source, diagnostic, and revision exactly as it was before the command.
    using Sessions = std::map<std::string, std::unique_ptr<RoomSession>>;
    struct StagedSessions {
        Sessions& original;
        Sessions changes;

        const RoomSession* peek(const std::string& owner) const
        {
            if (const auto it = changes.find(owner); it != changes.end())
                return it->second.get();
            if (const auto it = original.find(owner); it != original.end())
                return it->second.get();
            return nullptr;
        }

        bool contains(const std::string& owner) const { return peek(owner) != nullptr; }
        Sessions::iterator end() { return changes.end(); }
        Sessions::iterator find(const std::string& owner)
        {
            if (const auto it = changes.find(owner); it != changes.end())
                return it->second ? it : end();
            if (const auto it = original.find(owner); it != original.end()) {
                count_validation_work<WorkCounter::ProjectPatchOwnerClones>();
                return changes.emplace(owner, it->second->clone()).first;
            }
            return end();
        }

        std::pair<Sessions::iterator, bool> emplace(const std::string& owner,
                                                    std::unique_ptr<RoomSession> record)
        {
            if (contains(owner))
                return {find(owner), false};
            return {changes.insert_or_assign(owner, std::move(record)).first, true};
        }

        void erase(Sessions::iterator it) { it->second.reset(); }
        void erase(const std::string& owner) { changes.insert_or_assign(owner, nullptr); }

        void commit(const std::set<std::string>& affected)
        {
            for (auto it = changes.begin(); it != changes.end();) {
                auto node = changes.extract(it++);
                // Intermediate edits that net to the original source must
                // not advance the unacknowledged owner's local revision.
                if (!affected.contains(node.key()))
                    continue;
                original.erase(node.key());
                if (node.mapped())
                    original.insert(std::move(node));
            }
        }
    };
    std::unique_ptr<RoomSession> manifest;
    StagedSessions staged{records_, {}};
    StagedSessions staged_deletions{deleted_records_, {}};
    std::set<std::string> affected;
    try {
        for (const auto& operation : patches) {
            const bool typography_edit =
                operation.path == "/typography" || operation.path.starts_with("/typography/");
            if (typography_edit || operation.path.starts_with("/localization/")) {
                const auto destination =
                    typography_edit
                        ? std::optional<LocalizationPatchTarget>(LocalizationPatchTarget{
                              "typography", operation.path == "/typography"
                                                ? "/"
                                                : operation.path.substr(sizeof("/typography") - 1)})
                        : localization_patch_target(operation.path);
                if (!destination)
                    throw std::runtime_error("Unsupported localization edit path.");
                const auto path =
                    root_ / (typography_edit ? "typography.yaml" : destination->owner);
                const auto open_fragment = [&](std::string& error) {
                    return typography_edit ? RoomSession::open_typography_source(root_, error)
                                           : RoomSession::open_localization_source(
                                                 root_, destination->owner, error);
                };
                const bool whole_fragment = destination->relative_path == "/";
                if (whole_fragment && operation.operation == RoomPatch::Operation::Remove) {
                    auto it = staged.find(destination->owner);
                    if (it == staged.end()) {
                        std::string error;
                        auto fragment = open_fragment(error);
                        if (!fragment)
                            throw std::runtime_error("Cannot remove localization fragment: " +
                                                     error);
                        it = staged.emplace(destination->owner, std::move(fragment)).first;
                    }
                    if (source_revision_or_absent(it->second->source_path()) !=
                        it->second->snapshot().disk_source_revision)
                        throw std::runtime_error("External localization source conflict.");
                    if (it->second->disk_revision_ != "absent") {
                        count_validation_work<WorkCounter::ProjectPatchOwnerClones>();
                        staged_deletions.emplace(destination->owner, it->second->clone());
                    }
                    staged.erase(it);
                    affected.insert(destination->owner);
                    continue;
                }
                auto it = staged.find(destination->owner);
                if (it == staged.end()) {
                    std::string error;
                    std::unique_ptr<RoomSession> fragment;
                    if (whole_fragment && operation.operation == RoomPatch::Operation::Add &&
                        !std::filesystem::exists(path) && !std::filesystem::is_symlink(path)) {
                        fragment = typography_edit ? RoomSession::stage_new_typography_source(root_)
                                                   : RoomSession::stage_new_localization_source(
                                                         root_, destination->owner);
                    } else {
                        fragment = open_fragment(error);
                    }
                    if (!fragment)
                        throw std::runtime_error("Cannot admit localization source: " + error);
                    it = staged.emplace(destination->owner, std::move(fragment)).first;
                }
                if (source_revision_or_absent(it->second->source_path()) !=
                    it->second->snapshot().disk_source_revision)
                    throw std::runtime_error("External localization source conflict.");
                if (whole_fragment) {
                    if (operation.operation == RoomPatch::Operation::Add &&
                        it->second->disk_revision_ != "absent" &&
                        !staged_deletions.contains(destination->owner))
                        throw std::runtime_error("Localization source already exists.");
                    auto replacement = Json::parse(compact_yaml_references(
                        it->second->validation_contract_, operation.value_json));
                    if (!replacement.is_object())
                        throw std::runtime_error("Localization fragment must be an object.");
                    if (typography_edit)
                        replacement = Json::parse(compact_new_yaml_defaults(
                            it->second->validation_contract_, "typography.yaml",
                            replacement.to_string(), it->second->working_json_));
                    if (staged_deletions.contains(destination->owner))
                        staged_deletions.erase(destination->owner);
                    if (Json::parse(it->second->working_json_) != replacement) {
                        it->second->working_json_ = replacement.to_string();
                        it->second->unsaved_patches_.clear();
                        const auto baseline = Json::parse(it->second->disk_json_);
                        json_delta(&baseline, &replacement, "", it->second->unsaved_patches_);
                        ++it->second->working_revision_;
                        it->second->snapshot_cache_.reset();
                    }
                    affected.insert(destination->owner);
                    continue;
                }
                auto relative = operation;
                relative.path = destination->relative_path;
                const auto updated =
                    it->second->patch(it->second->snapshot().working_revision, {relative});
                if (!updated.accepted)
                    throw std::runtime_error(updated.error);
                if (!updated.affected_records.empty())
                    affected.insert(destination->owner);
                continue;
            }
            const auto first = operation.path.find('/', 1);
            const auto family =
                operation.path.substr(1, first == std::string::npos ? first : first - 1);
            if (family == "speech" && first != std::string::npos) {
                const auto field = operation.path.find('/', first + 1);
                const bool whole = field == std::string::npos;
                const auto owner = operation.path.substr(1, whole ? field : field - 1);
                const auto asset = owner.substr(speech_owner_prefix.size());
                auto it = staged.find(owner);
                if (it == staged.end()) {
                    std::string error;
                    auto sidecar = whole && operation.operation == RoomPatch::Operation::Add &&
                                           source_revision_or_absent(
                                               root_ / speech_sidecar_path(asset)) == "absent"
                                       ? RoomSession::stage_new_speech_source(root_, asset)
                                       : RoomSession::open_speech_source(root_, asset, error);
                    if (!sidecar)
                        throw std::runtime_error("Cannot admit " + owner + ": " + error);
                    it = staged.emplace(owner, std::move(sidecar)).first;
                }
                auto& sidecar = *it->second;
                if (source_revision_or_absent(sidecar.source_path()) != sidecar.disk_revision_)
                    throw std::runtime_error("External source conflict for " + owner);
                if (whole && operation.operation == RoomPatch::Operation::Remove) {
                    if (sidecar.disk_revision_ != "absent")
                        staged_deletions.emplace(owner, sidecar.clone());
                    staged.erase(it);
                    continue;
                }
                auto next = Json::parse(sidecar.working_json_);
                if (whole) {
                    next = Json::parse(operation.value_json);
                    if (operation.operation == RoomPatch::Operation::Add &&
                        sidecar.disk_revision_ != "absent" && !staged_deletions.contains(owner))
                        throw std::runtime_error("Speech Sidecar already exists: " + owner);
                } else {
                    auto relative = operation;
                    relative.path = operation.path.substr(field);
                    apply_patch(next, relative);
                }
                if (!next.is_object())
                    throw std::runtime_error("A Speech Sidecar must be a JSON object.");
                if (staged_deletions.contains(owner))
                    staged_deletions.erase(owner);
                sidecar.working_json_ = next.to_string();
                sidecar.unsaved_patches_.clear();
                const auto baseline = Json::parse(sidecar.disk_json_);
                json_delta(&baseline, &next, "", sidecar.unsaved_patches_);
                ++sidecar.working_revision_;
                sidecar.snapshot_cache_.reset();
                continue;
            }
            if (!record_contracts().contains(family) && family != "editor" && family != "traits") {
                // The remaining top-level paths must belong to the admitted
                // manifest; a record-family edit must never become an unknown
                // manifest field by accident.
                if (!manifest) {
                    count_validation_work<WorkCounter::ProjectPatchOwnerClones>();
                    manifest = source_->clone();
                }
                const auto manifest_snapshot = manifest->snapshot();
                // Optional fields without defaults (e.g. sessionStages) can
                // be absent from both source and normalized JSON. Consult
                // the generated physical manifest schema, not field presence.
                if (!workspace_manifest_has_field(family) &&
                    !Json::parse(manifest_snapshot.source_json).contains(family))
                    throw std::runtime_error("Unsupported native working Project owner.");
                if (exact_source_revision(read_bytes(manifest->source_path())) !=
                    manifest->snapshot().disk_source_revision)
                    throw std::runtime_error("External source conflict for project");
                const auto updated =
                    manifest->patch(manifest->snapshot().working_revision, {operation});
                if (!updated.accepted)
                    throw std::runtime_error(updated.error);
                for (const auto& owner : updated.affected_records)
                    affected.insert(owner);
                continue;
            }
            if (family != "editor" && first == std::string::npos)
                throw std::runtime_error("Record patch requires an ID and field path.");
            const auto field = family == "editor" || family == "traits"
                                   ? first
                                   : operation.path.find('/', first + 1);
            if (record_contracts().contains(family) && field == std::string::npos &&
                operation.operation == RoomPatch::Operation::Remove) {
                const auto id = operation.path.substr(first + 1);
                const auto owner = family + "/" + id;
                if (!is_id(id) || staged_deletions.contains(owner))
                    throw std::runtime_error("Invalid or already deleted record owner.");
                auto found = staged.find(owner);
                if (found == staged.end()) {
                    std::string error;
                    auto record = RoomSession::open_record(root_, family, id, error);
                    if (!record)
                        throw std::runtime_error("Cannot remove " + owner + ": " + error);
                    found = staged.emplace(owner, std::move(record)).first;
                }
                if (source_revision_or_absent(found->second->source_path()) !=
                    found->second->snapshot().disk_source_revision)
                    throw std::runtime_error("External source conflict for " + owner);
                if (found->second->snapshot().disk_source_revision != "absent") {
                    count_validation_work<WorkCounter::ProjectPatchOwnerClones>();
                    auto deleted = found->second->clone();
                    if (family == "layouts") {
                        // Pin all owned physical companions at mutation time,
                        // not when a later Save happens to read the directory.
                        // A concurrent edit/add/remove must reject the entire
                        // YAML + companion transaction.
                        for (const char* extension : {"rml", "rcss", "lua"}) {
                            const auto file = deleted->source_path().parent_path() /
                                              (std::string("layout.") + extension);
                            if (!std::filesystem::exists(file) &&
                                !std::filesystem::is_symlink(file))
                                continue;
                            if (std::filesystem::is_symlink(file) ||
                                !std::filesystem::is_regular_file(file))
                                throw std::runtime_error("Unsafe Layout source companion.");
                            deleted->layout_companion_sources_.emplace(extension, read_bytes(file));
                        }
                    }
                    staged_deletions.emplace(owner, std::move(deleted));
                }
                staged.erase(found);
                affected.insert(owner);
                continue;
            }
            if (record_contracts().contains(family) && field == std::string::npos &&
                operation.operation == RoomPatch::Operation::Add) {
                const auto id = operation.path.substr(first + 1);
                if (!is_id(id) || staged.contains(family + "/" + id))
                    throw std::runtime_error("New record ID is invalid or already admitted.");
                const auto owner = family + "/" + id;
                if (auto removed = staged_deletions.find(owner);
                    removed != staged_deletions.end()) {
                    if (Json::parse(removed->second->snapshot().source_json) !=
                        Json::parse(operation.value_json))
                        throw std::runtime_error(
                            "Restoring a pending deletion requires its exact value.");
                    staged.emplace(owner, std::move(removed->second));
                    staged_deletions.erase(removed);
                    affected.insert(owner);
                    continue;
                }
                std::string error;
                std::map<std::string, std::string> companions;
                std::string companion_origin;
                if (family == "layouts") {
                    // Layout copies/renames carry their local source bytes as
                    // a staged overlay; the generic journal will publish them.
                    const auto hint = layout_copy_sources.find(owner);
                    if (hint != layout_copy_sources.end()) {
                        if (!hint->second.starts_with("layouts/") ||
                            !is_id(hint->second.substr(sizeof("layouts/") - 1)))
                            throw std::runtime_error("Invalid Layout copy source owner.");
                    }
                    if (hint != layout_copy_sources.end() &&
                        (hint->second == owner || staged_deletions.contains(hint->second))) {
                        // Undoing deletion uses this owner's archive; reversing
                        // a rename also consumes the destination owner's
                        // archive before its source becomes a new tombstone.
                        // Otherwise a rename->undo->redo cycle would collide
                        // with a left-behind archive from the first rename.
                        const auto archive = ".noveltea/trash/layouts/" + id;
                        for (auto parent = root_ / archive; parent != root_;
                             parent = parent.parent_path())
                            if (std::filesystem::is_symlink(parent))
                                throw std::runtime_error("Unsafe archived Layout directory.");
                        for (const char* extension : {"rml", "rcss", "lua"}) {
                            const auto path =
                                root_ / archive / (std::string("layout.") + extension);
                            if (!std::filesystem::exists(path) &&
                                !std::filesystem::is_symlink(path))
                                continue;
                            if (std::filesystem::is_symlink(path) ||
                                !std::filesystem::is_regular_file(path))
                                throw std::runtime_error("Unsafe archived Layout companion.");
                            companions.emplace(extension, read_bytes(path));
                        }
                        // Inline and Asset-backed Layouts have no owned sidecar.
                        // Their generic YAML undo must still work without a
                        // companion archive; file-backed Layout validation
                        // will reject a missing required local source.
                        if (!companions.empty())
                            companion_origin = archive;
                    }
                    const auto collect = [&](const std::string& source_owner,
                                             const RoomSession* source) {
                        if (!source)
                            return false;
                        std::map<std::string, std::string> source_companions;
                        for (const char* extension : {"rml", "rcss", "lua"}) {
                            const auto old_path = source->source_path().parent_path() /
                                                  (std::string("layout.") + extension);
                            if (!std::filesystem::exists(old_path) &&
                                !std::filesystem::is_symlink(old_path))
                                continue;
                            if (std::filesystem::is_symlink(old_path) ||
                                !std::filesystem::is_regular_file(old_path))
                                throw std::runtime_error("Unsafe Layout companion: " +
                                                         old_path.string());
                            if (text_source_overlays_.contains(
                                    old_path.lexically_relative(root_).generic_string()))
                                throw std::runtime_error(
                                    "Cannot clone a Layout with an unsaved source companion.");
                            source_companions.emplace(extension, read_bytes(old_path));
                        }
                        if (source_companions.empty())
                            return false;
                        companions = std::move(source_companions);
                        companion_origin = source_owner;
                        return true;
                    };
                    if (companions.empty() && hint != layout_copy_sources.end() &&
                        hint->second != owner &&
                        !collect(hint->second, staged_deletions.peek(hint->second)) &&
                        !collect(hint->second, staged.peek(hint->second))) {
                        std::string source_error;
                        auto original = RoomSession::open_record(
                            root_, "layouts", hint->second.substr(sizeof("layouts/") - 1),
                            source_error);
                        if (!original)
                            throw std::runtime_error("Cannot inspect Layout copy source: " +
                                                     source_error);
                        collect(hint->second, original.get());
                    }
                }
                auto created = RoomSession::stage_new_record(
                    root_, family, id, operation.value_json, error, std::move(companions));
                if (!created)
                    throw std::runtime_error("Cannot create " + family + "/" + id + ": " + error);
                created->layout_companion_origin_ = std::move(companion_origin);
                staged.emplace(family + "/" + id, std::move(created));
                affected.insert(family + "/" + id);
                continue;
            }
            if (field == std::string::npos ||
                (family != "editor" && family != "traits" && field == first + 1))
                throw std::runtime_error("Record patch requires a non-root field path.");
            const auto id = family == "editor" || family == "traits"
                                ? std::string{}
                                : operation.path.substr(first + 1, field - first - 1);
            const auto owner =
                family == "editor" || family == "traits" ? family : family + "/" + id;
            if (family == "editor") {
                const auto end = operation.path.find('/', first + 1);
                const auto section = operation.path.substr(first + 1, end - first - 1);
                if (section != "chapters" && section != "tags" && section != "recordMetadata")
                    throw std::runtime_error("Transient editor state is not tracked Project data.");
            }
            // An expanded editor projection can redundantly add the kind that
            // workspace-v1 already infers from a record's physical family.
            if (operation.path == "/" + owner + "/data/kind" && family != "assets" &&
                family != "layouts" && family != "editor" && family != "traits") {
                if (const auto expected = inferred_record_kind(family)) {
                    if (operation.operation != RoomPatch::Operation::Add ||
                        Json::parse(operation.value_json) != *expected)
                        throw std::runtime_error("Cannot change an inferred record kind.");
                    continue;
                }
            }
            auto it = staged.find(owner);
            if (it == staged.end()) {
                std::string error;
                auto record = family == "editor" ? RoomSession::open_editor_source(root_, error)
                              : family == "traits"
                                  ? RoomSession::open_traits_source(root_, error)
                                  : RoomSession::open_record(root_, family, id, error);
                if (!record)
                    throw std::runtime_error("Cannot admit " + owner + ": " + error);
                it = staged.emplace(owner, std::move(record)).first;
            }
            // A source that changed on disk cannot silently receive a dirty edit
            // based on the old record. Recovery must explicitly rebase it instead.
            if (source_revision_or_absent(it->second->source_path()) !=
                it->second->snapshot().disk_source_revision)
                throw std::runtime_error("External source conflict for " + owner);
            auto relative = operation;
            relative.path = operation.path.substr(field);
            const auto updated =
                it->second->patch(it->second->snapshot().working_revision, {relative});
            if (!updated.accepted)
                throw std::runtime_error(updated.error);
            if (!updated.affected_records.empty())
                affected.insert(owner);
        }
    } catch (const std::exception& error) {
        response.error = error.what();
        return response;
    }
    // A multi-step editor action can modify and restore a field in one batch.
    // Only the final working values, not transient intermediate steps, count.
    affected.clear();
    if (manifest && manifest->snapshot().source_json != source_->snapshot().source_json)
        affected.insert("project");
    for (const auto& [owner, record] : staged.changes) {
        const auto previous = records_.find(owner);
        if (!record) {
            if (previous != records_.end())
                affected.insert(owner);
        } else if (previous == records_.end()) {
            if (record->snapshot().dirty || deleted_records_.contains(owner))
                affected.insert(owner);
        } else if (record->snapshot().source_json != previous->second->snapshot().source_json) {
            affected.insert(owner);
        }
    }
    for (const auto& [owner, record] : staged_deletions.changes)
        if (static_cast<bool>(record) != deleted_records_.contains(owner))
            affected.insert(owner);
    if (affected.empty()) {
        response.accepted = true;
        retain_proven_noop();
        return response;
    }
    std::set<std::string> presentation_only;
    for (const auto& owner : affected) {
        if (!owner.starts_with("rooms/") && !owner.starts_with("maps/"))
            continue;
        const auto previous = records_.find(owner);
        const auto* current = staged.peek(owner);
        if (previous == records_.end() || !current)
            continue;
        auto before = Json::parse(previous->second->working_json_);
        auto after = Json::parse(current->working_json_);
        for (const auto* key : {"label", "description"}) {
            before.erase(key);
            after.erase(key);
        }
        if (before == after)
            presentation_only.insert(owner);
    }
    // The lazy editor diagnostic view has no cross-owner validator which
    // consumes Stage transform components. A validated numeric transform
    // cannot introduce Variable/Trait references, text sources, record
    // membership, localization inputs, or change the other global stages.
    // Compare *normalized* values, not requested JSON pointers: a root
    // replacement, default projection, or an invalid intermediate value
    // must not smuggle another semantic change into this proof.
    const auto erase_direct_transforms = [](Json& stage) {
        if (!stage.is_object() || !stage.contains("data") || !stage.at("data").is_object() ||
            !stage.at("data").contains("nodes") || !stage.at("data").at("nodes").is_array())
            return false;
        for (auto& node : stage["data"]["nodes"].array_range()) {
            if (!node.is_object())
                return false;
            if (!node.contains("transform"))
                continue;
            auto& transform = node.at("transform");
            if (!transform.is_object())
                return false;
            // Preserve pivot, billboard and every future non-pose field
            // verbatim in the comparison.
            for (const auto* key : {"position", "rotationDeg", "scale"}) {
                if (!transform.contains(key))
                    continue;
                const auto& field = transform.at(key);
                if (!field.is_array() || field.size() != 3)
                    return false;
                for (const auto& number : field.array_range())
                    if (!number.is_number())
                        return false;
                transform.erase(key);
            }
            if (transform.empty())
                node.erase("transform");
        }
        return true;
    };
    // Room/Map top-level presentation metadata is already excluded from
    // localization/text reindexing and the unopened Test dependency check.
    // Unlike data/displayName or structured description text, these scalar
    // strings have no diagnostic inputs outside the owner's local contract.
    const auto erase_presentation_metadata = [](Json& value) {
        for (const auto* key : {"label", "description"}) {
            if (value.contains(key) && !value.at(key).is_string())
                return false;
            value.erase(key);
        }
        return true;
    };
    bool reuse_patch_diagnostics = same_generation && response.snapshot.valid;
    auto next_dirty_count = dirty_count;
    if (reuse_patch_diagnostics) {
        for (const auto& owner : affected) {
            const auto previous = records_.find(owner);
            const auto* next = staged.peek(owner);
            const bool stage = owner.starts_with("stages/");
            if ((!stage && !presentation_only.contains(owner)) || previous == records_.end() ||
                !next || deleted_records_.contains(owner)) {
                reuse_patch_diagnostics = false;
                break;
            }
            const auto old_snapshot = previous->second->snapshot();
            const auto new_snapshot = next->snapshot();
            if (!old_snapshot.valid || !new_snapshot.valid || !old_snapshot.diagnostics.empty() ||
                !new_snapshot.diagnostics.empty() ||
                old_snapshot.disk_source_revision != new_snapshot.disk_source_revision ||
                old_snapshot.conflicting_paths != new_snapshot.conflicting_paths) {
                reuse_patch_diagnostics = false;
                break;
            }
            auto old_value = Json::parse(old_snapshot.normalized_json);
            auto new_value = Json::parse(new_snapshot.normalized_json);
            const bool equivalent_inputs =
                stage ? erase_direct_transforms(old_value) && erase_direct_transforms(new_value)
                      : erase_presentation_metadata(old_value) &&
                            erase_presentation_metadata(new_value);
            if (!equivalent_inputs || old_value != new_value) {
                reuse_patch_diagnostics = false;
                break;
            }
            if (old_snapshot.dirty)
                --next_dirty_count;
            if (new_snapshot.dirty)
                ++next_dirty_count;
        }
        // A source change during staging must revoke this shortcut, not
        // silently promote stale aggregate diagnostics.
        reuse_patch_diagnostics =
            reuse_patch_diagnostics && source_authority_->fence() &&
            patch_published_watch_epoch_ == source_authority_->watch_epoch() &&
            patch_published_source_generation_ == source_authority_->revision_generation();
    }
    const bool localization_mutation =
        std::any_of(affected.begin(), affected.end(), [&](const auto& owner) {
            return (localization_record_owner(owner) && !presentation_only.contains(owner)) ||
                   owner.starts_with("assets/") || owner.starts_with("i18n/");
        });
    std::optional<ScopedVerifiedProjectSources> verified_localization;
    if (localization_mutation) {
        // The patch's existing per-owner CAS checks admit the edit, but they
        // cannot prove unrelated physical localization contributors. Use the
        // resident SourceAuthority's normal observation (never a watcher-only
        // fast path) before reprojecting the working localization model.
        const auto physical = observe_sources();
        for (const auto& owner : affected) {
            const auto edited = staged.find(owner);
            const auto previous = records_.find(owner);
            const RoomSession* record = edited != staged.end()       ? edited->second.get()
                                        : previous != records_.end() ? previous->second.get()
                                                                     : nullptr;
            if (!record)
                continue;
            const auto path = record->source_path().lexically_relative(root_).generic_string();
            if (physical.delta_revisions.contains(path) &&
                source_revision_or_absent(record->source_path()) !=
                    record->snapshot().disk_source_revision) {
                response.error = "External source conflict for " + owner;
                response.snapshot = snapshot();
                return response;
            }
        }
        if (physical.authoritative || physical.scoped_authority)
            verified_localization.emplace(*source_authority_);
        // Failed observation deliberately retains the exact-read fallback in
        // localization_semantics. No stale observed revision is made visible.
    }
    const auto before = response.snapshot;
    if (manifest && affected.contains("project"))
        source_ = std::move(manifest);
    staged.commit(affected);
    staged_deletions.commit(affected);
    for (const auto& owner : affected)
        if (indexed_text_owner(owner) && !presentation_only.contains(owner))
            index_text_owner(owner, records_.contains(owner)
                                        ? records_.at(owner)->snapshot().source_json
                                        : "{}");
    if (localization_mutation)
        localization_cache_.reset();
    for (const auto& owner : affected)
        if (owner.starts_with("assets/"))
            reindex_asset_consumers(owner.substr(sizeof("assets/") - 1));
    if (std::any_of(affected.begin(), affected.end(),
                    [](const auto& owner) { return owner.starts_with("assets/"); }))
        localization_cache_.reset();
    if (std::any_of(affected.begin(), affected.end(),
                    [](const auto& owner) { return owner.starts_with("i18n/"); }))
        localization_cache_.reset();
    if (std::any_of(affected.begin(), affected.end(),
                    [](const auto& owner) { return owner.starts_with("materials/"); }))
        material_compiler_results_.clear();
    ++working_revision_;
    response.accepted = true;
    response.affected_records.assign(affected.begin(), affected.end());
    if (reuse_patch_diagnostics) {
        count_validation_work<WorkCounter::ProjectPatchDiagnosticReuses>();
        dirty_count = next_dirty_count;
        response.snapshot.working_revision = working_revision_;
        response.snapshot.dirty = dirty_count != 0;
    } else {
        response.snapshot = snapshot_with_dirty_count(&dirty_count);
    }
    if (source_authority_->verified_revisions_view()) {
        // Do not run an extra physical fence solely to retain a cache entry:
        // it may revoke source authority needed by a subsequent Save. The
        // next Patch fences before accepting this purely optional reuse.
        patch_published_source_generation_ = source_authority_->revision_generation();
        patch_published_watch_epoch_ = source_authority_->watch_epoch();
        patch_published_snapshot_ = response.snapshot;
        patch_published_dirty_count_ = dirty_count;
    }
    if (!localization_source_lock_ && localization_cache_ && localization_cache_->accepted) {
        const auto model = Json::parse(localization_cache_->effective_json);
        if (!model.at("sourceLocaleLock").is_null()) {
            localization_source_lock_ = model.at("sourceLocaleLock").as<std::string>();
            // Lock admission is another same-revision session input. Never
            // reuse a snapshot that preceded its first publication.
            patch_published_snapshot_.reset();
        }
    }
    if (!reuse_patch_diagnostics)
        diagnostic_delta(response, before);
    try {
        advance_semantic_graph_after_patch(affected);
    } catch (const std::exception&) {
        // This is an optional derived index, not a reason to reject an
        // already committed working-state mutation.
        invalidate_semantic_graph();
    }
    return response;
}

RoomSessionSnapshot RoomSession::snapshot() const
{
    std::map<std::string, std::string> companions;
    if (record_family_ == "layouts") {
        companions = layout_companion_sources_;
        for (const auto* channel : {"rml", "rcss", "lua"}) {
            const auto path = path_.parent_path() / (std::string("layout.") + channel);
            if (!companions.contains(channel) && std::filesystem::exists(path) &&
                std::filesystem::is_regular_file(path))
                companions.emplace(channel, admitted_bytes(path));
        }
    }
    // Asset-local diagnostics inspect physical membership, not media bytes.
    // Reobserve those exact file/directory and containment identities before
    // reusing the structural and local result of a prior snapshot.
    std::map<std::string, bool> asset_membership;
    if (record_family_ == "assets") {
        if (!asset_structural_cache_ || asset_structural_cache_->first != working_json_)
            asset_structural_cache_ = {working_json_, validate_asset_source(working_json_)};
        const auto& structural = asset_structural_cache_->second;
        if (structural.accepted) {
            const auto data = Json::parse(structural.effective_json).at("data");
            const auto root = path_.parent_path().parent_path().parent_path();
            const auto canonical_root = std::filesystem::canonical(root);
            const auto observe = [&](const std::string& relative) {
                std::error_code error;
                const auto path = std::filesystem::weakly_canonical(root / relative, error);
                if (error) {
                    asset_membership.emplace(relative, false);
                    return;
                }
                const auto part = path.lexically_relative(canonical_root);
                const bool inside =
                    !part.empty() && part != "." && part != ".." && *part.begin() != "..";
                asset_membership.emplace(relative,
                                         inside && std::filesystem::is_regular_file(path, error));
            };
            observe(data.at("source").at("path").as<std::string>());
            if (data.contains("attachments"))
                for (const auto& attachment : data.at("attachments").array_range())
                    observe(attachment.at("path").as<std::string>());
        }
    }
    if (snapshot_cache_ && snapshot_cache_->working_revision == working_revision_ &&
        snapshot_cache_->disk_source_revision == disk_revision_ &&
        snapshot_cache_->source_json == working_json_ &&
        snapshot_cache_->baseline_json == disk_json_ &&
        snapshot_cache_->conflicting_paths == conflicting_paths_ &&
        (record_family_ != "layouts" || snapshot_layout_companions_ == companions) &&
        (record_family_ != "assets" || snapshot_asset_membership_ == asset_membership))
        return *snapshot_cache_;
    RoomSessionSnapshot state;
    state.working_revision = working_revision_;
    state.disk_source_revision = disk_revision_;
    state.source_json = working_json_;
    state.baseline_json = disk_json_;
    // An unsaved new source must be committed even when its valid body is
    // an empty mapping (e.g. a newly authored locale fragment).
    // An exact source match is necessarily a semantic match. Most cold
    // Project validations open hundreds of untouched records; do not parse
    // their source and baseline JSON a second time merely to establish that
    // identical bytes are not dirty. Text-different sources still compare
    // decoded values so formatting-only edits retain their current behavior.
    state.dirty = has_working_source_changes();
    if (state.dirty) {
        if (disk_revision_ == "absent")
            state.dirty_patches.push_back({RoomPatch::Operation::Add, "/", working_json_});
        else {
            const auto baseline = Json::parse(disk_json_);
            const auto working = Json::parse(working_json_);
            json_delta(&baseline, &working, "", state.dirty_patches);
        }
    }
    state.conflicting_paths = conflicting_paths_;
    const auto result =
        record_family_ == "assets"
            ? asset_structural_cache_->second
            : validate_source(working_json_, record_family_ == "layouts" ? &companions : nullptr);
    state.valid = result.accepted;
    state.normalized_json = result.effective_json;
    state.diagnostics = result.diagnostics;
    if (result.accepted && record_family_ == "variables") {
        const auto semantic = validate_variable_semantics(result.effective_json);
        state.valid = semantic.accepted;
        state.diagnostics.insert(state.diagnostics.end(), semantic.diagnostics.begin(),
                                 semantic.diagnostics.end());
        if (!state.valid)
            state.normalized_json.clear();
    }
    if (result.accepted && (record_family_ == "assets" || record_family_ == "animations")) {
        const auto semantic =
            record_family_ == "assets"
                ? validate_asset_local(result.effective_json,
                                       path_.parent_path().parent_path().parent_path())
                : validate_animation_local(result.effective_json);
        state.valid &= semantic.accepted;
        state.diagnostics.insert(state.diagnostics.end(), semantic.diagnostics.begin(),
                                 semantic.diagnostics.end());
        if (!state.valid)
            state.normalized_json.clear();
    }
    if (result.accepted && (record_family_ == "characters" || record_family_ == "archetypes")) {
        const auto normalized = Json::parse(result.effective_json);
        const bool inherits = record_family_ == "characters" && normalized.contains("archetype") &&
                              !normalized.at("archetype").is_null();
        const auto semantic = record_family_ == "archetypes"
                                  ? validate_archetype_local(result.effective_json)
                              : inherits ? ValidationResult{true, {}, {}}
                                         : validate_character_local(result.effective_json);
        state.valid &= semantic.accepted;
        state.diagnostics.insert(state.diagnostics.end(), semantic.diagnostics.begin(),
                                 semantic.diagnostics.end());
        if (!state.valid)
            state.normalized_json.clear();
    }
    if (result.accepted && (record_family_ == "dialogues" || record_family_ == "scenes")) {
        const auto local = validate_dialogue_scene_local(record_family_, result.effective_json);
        state.valid &= local.accepted;
        state.diagnostics.insert(state.diagnostics.end(), local.diagnostics.begin(),
                                 local.diagnostics.end());
        if (!state.valid)
            state.normalized_json.clear();
    }
    if (result.accepted && (record_family_ == "verbs" || record_family_ == "interactions")) {
        const auto local = validate_verb_interaction_local(record_family_, result.effective_json);
        state.valid &= local.accepted;
        state.diagnostics.insert(state.diagnostics.end(), local.diagnostics.begin(),
                                 local.diagnostics.end());
        if (!state.valid)
            state.normalized_json.clear();
    }
    if (result.accepted && record_family_ == "tests") {
        const auto local = validate_test_local(result.effective_json);
        state.valid &= local.accepted;
        state.diagnostics.insert(state.diagnostics.end(), local.diagnostics.begin(),
                                 local.diagnostics.end());
        // Preserve structurally normalized Test data for additional reference
        // diagnostics; a local semantic error still blocks native Save.
    }
    if (result.accepted && !is_project_ && !is_editor_ && !is_traits_ && !is_typography_ &&
        !is_speech_ && validation_contract_.empty()) {
        const auto local =
            validate_room_map_local(is_map_ ? "maps" : "rooms", result.effective_json);
        state.valid = local.accepted;
        state.diagnostics.insert(state.diagnostics.end(), local.diagnostics.begin(),
                                 local.diagnostics.end());
        if (!state.valid)
            state.normalized_json.clear();
    }
    const auto value = Json::parse(working_json_);
    if (!is_project_ && !is_editor_ && !is_traits_ && !is_typography_ && !is_localization_ &&
        !is_speech_ &&
        (!value.is_object() || !value.contains("id") || !value.at("id").is_string() ||
         value.at("id").as<std::string>() != room_id_)) {
        state.valid = false;
        state.normalized_json.clear();
        state.diagnostics.push_back({"/id", is_map_ ? "map.id_mismatch" : "room.id_mismatch",
                                     is_map_ ? "Map ID must match its source filename."
                                             : "Room ID must match its source filename."});
    }
    // A dirty working record's normalized value is not its saved baseline.
    // Expose the effective disk-side value from the native schema, never ask
    // the renderer to interpret sparse YAML or invent default fields.
    if (disk_revision_ != "absent") {
        if (!state.dirty && state.valid)
            state.normalized_baseline_json = state.normalized_json;
        else if (snapshot_cache_ && !snapshot_cache_->normalized_baseline_json.empty() &&
                 snapshot_cache_->disk_source_revision == disk_revision_ &&
                 snapshot_cache_->baseline_json == disk_json_ &&
                 (record_family_ != "layouts" || snapshot_layout_companions_ == companions)) {
            // Mutating the working JSON does not mutate its admitted baseline.
            // Keep a previously validated effective baseline until its
            // physical inputs change. An empty baseline may instead mean a
            // clean record failed local semantics; prove its schema afresh.
            state.normalized_baseline_json = snapshot_cache_->normalized_baseline_json;
        } else {
            const auto baseline =
                validate_source(disk_json_, record_family_ == "layouts" ? &companions : nullptr);
            if (baseline.accepted)
                state.normalized_baseline_json = baseline.effective_json;
        }
    }
    snapshot_cache_ = state;
    if (record_family_ == "layouts")
        snapshot_layout_companions_ = std::move(companions);
    if (record_family_ == "assets")
        snapshot_asset_membership_ = std::move(asset_membership);
    return state;
}

ValidationResult
RoomSession::validate_source(std::string_view source_json,
                             const std::map<std::string, std::string>* layout_companions) const
{
    if (is_project_)
        return validate_yaml_source("WorkspaceManifest", source_json, "project.yaml");
    if (is_editor_)
        return validate_record("WorkspaceTrackedEditor", source_json);
    if (is_speech_) {
        auto parsed = parse_speech_sidecar(source_json);
        return {parsed.sidecar.has_value(), parsed.sidecar ? std::string(source_json) : "",
                std::move(parsed.diagnostics)};
    }
    if (record_family_ == "interactables")
        return validate_interactable_source(source_json);
    if (record_family_ == "dialogues")
        return validate_dialogue_source(source_json);
    if (record_family_ == "scenes")
        return validate_scene_source(source_json);
    if (record_family_ == "verbs")
        return validate_verb_source(source_json);
    if (record_family_ == "interactions")
        return validate_interaction_source(source_json);
    if (record_family_ == "tests")
        return validate_test_source(source_json);
    if (record_family_ == "characters")
        return validate_character_source(source_json);
    if (record_family_ == "archetypes")
        return validate_archetype_source(source_json);
    if (record_family_ == "animations")
        return validate_animation_source(source_json);
    if (record_family_ == "assets")
        return validate_asset_source(source_json);
    if (record_family_ == "materials")
        return validate_material_source(source_json);
    if (record_family_ == "stages" || record_family_ == "compositions" ||
        record_family_ == "motion-tracks")
        return validate_spatial_source(record_family_, source_json);
    if (record_family_ == "scripts") {
        // Workspace script YAML deliberately omits the runtime schema's
        // discriminant. Project it only into the effective, read-only record.
        auto projected = Json::parse(source_json);
        if (projected.is_object() && projected.contains("data") &&
            projected.at("data").is_object() && !projected.at("data").contains("kind"))
            projected["data"].insert_or_assign("kind", "script-module");
        return validate_yaml_source(validation_contract_, projected.to_string(), record_family_);
    }
    if (record_family_ == "layouts") {
        if (layout_companions)
            return validate_layout_source(source_json, *layout_companions);
        auto companions = layout_companion_sources_;
        for (const auto* channel : {"rml", "rcss", "lua"}) {
            const auto path = path_.parent_path() / (std::string("layout.") + channel);
            if (!companions.contains(channel) && std::filesystem::exists(path) &&
                std::filesystem::is_regular_file(path))
                companions.emplace(channel, admitted_bytes(path));
        }
        return validate_layout_source(source_json, companions);
    }
    if (record_family_ == "variables")
        return normalize_compaction_source("variables", source_json);
    if (!validation_contract_.empty())
        return validate_yaml_source(validation_contract_, source_json, record_family_);
    return is_map_ ? validate_map_source(source_json) : validate_room_source(source_json);
}

RoomSessionResult RoomSession::result(bool accepted, std::string error, bool changed) const
{
    RoomSessionResult response;
    response.accepted = accepted;
    response.error = std::move(error);
    response.snapshot = snapshot();
    if (changed)
        response.affected_records.push_back(is_project_      ? "project"
                                            : is_editor_     ? "editor"
                                            : is_traits_     ? "traits"
                                            : is_typography_ ? "typography"
                                                             : record_family_ + "/" + room_id_);
    return response;
}

RoomSessionResult RoomSession::patch(std::uint64_t expected_working_revision,
                                     const std::vector<RoomPatch>& operations)
{
    if (expected_working_revision != working_revision_)
        return result(false, "Stale working revision.");
    try {
        const auto previous = snapshot();
        Json next = Json::parse(working_json_);
        std::vector<RoomPatch> resolved;
        auto baseline = Json::parse(disk_json_);
        const auto contract = is_project_ ? std::string("WorkspaceManifest")
                              : record_contracts().contains(record_family_)
                                  ? record_contracts().at(record_family_)
                                  : validation_contract_;
        // Apply normalized leaf edits and composite replacements in the same
        // coordinate space. Keep unrelated sparse fields absent throughout.
        const bool edit_text =
            !is_editor_ && !is_traits_ && !is_typography_ && !is_localization_ &&
            std::any_of(operations.begin(), operations.end(), [](const RoomPatch& patch) {
                return patch.path.find("/source") != std::string::npos ||
                       patch.path.ends_with("/markup") ||
                       patch.value_json.find("\"source\"") != std::string::npos;
            });
        if (edit_text) {
            const auto family = is_project_ ? "project.yaml" : record_family_;
            expand_yaml_text_fields(next, family);
            expand_yaml_text_fields(baseline, family);
        }
        const auto physical_json = [&] {
            return edit_text ? compact_yaml_references(contract, next.to_string(), record_family_)
                             : next.to_string();
        };
        // snapshot() already validated the unchanged disk baseline. Do not
        // revalidate it for every keystroke merely to project sparse defaults.
        // Absent sources have no saved baseline and retain the explicit path.
        const auto baseline_json =
            disk_revision_ != "absent" ? previous.normalized_baseline_json : std::string{};
        const auto baseline_validation =
            baseline_json.empty() ? validate_source(disk_json_) : ValidationResult{};
        const auto baseline_effective =
            !baseline_json.empty() ? std::optional<Json>{Json::parse(baseline_json)}
            : baseline_validation.accepted
                ? std::optional<Json>{Json::parse(baseline_validation.effective_json)}
                : std::nullopt;
        // A RoomEditor whole-data replacement is an effective-model edit:
        // its value contains schema defaults and the inferred data.kind.
        // Diff effective-to-effective values and apply only changed fields to
        // the sparse source, rather than persisting all inferred defaults.
        // Keep generic/sparse data replacement behavior for other callers.
        std::vector<RoomPatch> effective_changes;
        bool projected_effective_data = false;
        if (operations.size() == 1 &&
            operations.front().operation == RoomPatch::Operation::Replace &&
            operations.front().path == "/data") {
            if (const auto expected = inferred_record_kind(record_family_)) {
                const auto replacement = Json::parse(operations.front().value_json);
                if (replacement.is_object() && replacement.contains("kind")) {
                    if (replacement.at("kind") != *expected)
                        throw std::runtime_error("Cannot change an inferred record kind.");
                    const auto current = validate_source(physical_json());
                    if (current.accepted) {
                        const auto effective = Json::parse(current.effective_json);
                        if (auto previous = at_pointer(effective, "/data");
                            previous && previous->is_object()) {
                            // The incoming /data is a normalized editor
                            // value. Preserve authored source presence (and
                            // explicit defaults), not the expanded defaults
                            // of unchanged nested arrays and objects.
                            const auto authored = at_pointer(next, "/data");
                            if (authored && authored->is_object()) {
                                const auto source_baseline = at_pointer(baseline, "/data");
                                const auto normalized_baseline =
                                    baseline_effective ? at_pointer(*baseline_effective, "/data")
                                                       : std::nullopt;
                                const auto projected = preserve_authored_effective_fields(
                                    &*authored, &*previous, replacement,
                                    source_baseline ? &*source_baseline : nullptr,
                                    normalized_baseline ? &*normalized_baseline : nullptr);
                                if (projected) {
                                    projected_authored_delta(&*authored, &*projected, "/data",
                                                             effective_changes);
                                    for (auto& change : effective_changes)
                                        change.comments = operations.front().comments;
                                    projected_effective_data = true;
                                }
                            }
                        }
                    }
                }
            }
        }
        // A nested Replace is also an effective-model edit when it replaces an
        // existing object/array. A previous source field that was omitted and
        // supplied only by normalization must stay omitted. Field-level
        // Replace/Add/Remove operations remain explicit source intent.
        if (!projected_effective_data && operations.size() == 1 &&
            operations.front().operation == RoomPatch::Operation::Replace &&
            operations.front().path != "/data" && !is_project_ && !is_editor_ && !is_traits_ &&
            !is_typography_ && !is_localization_ && !previous.normalized_json.empty()) {
            const auto replacement = Json::parse(operations.front().value_json);
            // Do not parse the full normalized Record for an ordinary scalar
            // keystroke. Only broad composite replacements need projection.
            if (replacement.is_object() || replacement.is_array()) {
                const auto path = resolve_id_pointer(next, operations.front().path);
                const auto authored = at_pointer(next, path);
                // A normalized TextSource is a discriminated union. Replacing
                // it must be atomic: emitting separate kind/key/text patches
                // temporarily creates an invalid value, and the default
                // omission logic must compare the complete restored value.
                const auto text_owner = path.ends_with("/source") && edit_text
                                            ? at_pointer(next, path.substr(0, path.size() - 7))
                                            : std::nullopt;
                const bool atomic_text = (authored && normalized_text_value(*authored)) ||
                                         (text_owner && normalized_text_value(*text_owner));
                if (!atomic_text && authored &&
                    ((authored->is_object() && replacement.is_object()) ||
                     (authored->is_array() && replacement.is_array())) &&
                    *authored != replacement) {
                    const auto effective = at_pointer(Json::parse(previous.normalized_json), path);
                    if (effective && ((effective->is_object() && replacement.is_object()) ||
                                      (effective->is_array() && replacement.is_array()))) {
                        const auto source_baseline = at_pointer(baseline, path);
                        const auto normalized_baseline = baseline_effective
                                                             ? at_pointer(*baseline_effective, path)
                                                             : std::nullopt;
                        const auto projected = preserve_authored_effective_fields(
                            &*authored, &*effective, replacement,
                            source_baseline ? &*source_baseline : nullptr,
                            normalized_baseline ? &*normalized_baseline : nullptr);
                        if (projected) {
                            projected_authored_delta(&*authored, &*projected, path,
                                                     effective_changes);
                            for (auto& change : effective_changes)
                                change.comments = operations.front().comments;
                            projected_effective_data = true;
                        }
                    }
                }
            }
        }
        const auto& concrete_operations = projected_effective_data ? effective_changes : operations;
        for (const auto& operation : concrete_operations) {
            auto concrete = operation;
            concrete.path = resolve_id_pointer(next, operation.path);
            // Normalized reference ID paths target the scalar source owner.
            if (concrete.operation != RoomPatch::Operation::Remove &&
                concrete.path.ends_with("/$ref/id") && !previous.normalized_json.empty()) {
                const auto parent = concrete.path.substr(0, concrete.path.size() - 8);
                if (const auto raw = at_pointer(next, parent);
                    raw && raw->is_string() &&
                    at_pointer(Json::parse(previous.normalized_json), concrete.path)) {
                    concrete.path = parent;
                    concrete.operation = RoomPatch::Operation::Replace;
                }
            }
            if (concrete.operation == RoomPatch::Operation::Add) {
                if (is_editor_)
                    materialize_editor_metadata_parents(next, concrete, resolved);
                const auto current_validation = validate_source(physical_json());
                if (current_validation.accepted)
                    materialize_implicit_parents(next,
                                                 Json::parse(current_validation.effective_json),
                                                 concrete, resolved, is_project_);
            }
            // Whole-data editor commands carry the normalized discriminator,
            // but physical record YAML must omit this inferred field. Project
            // it to sparse source before applying or journaling the mutation.
            // Keep nested kind fields (description, background, etc.) intact.
            if (concrete.path == "/data" && concrete.operation != RoomPatch::Operation::Remove) {
                if (const auto expected = inferred_record_kind(record_family_)) {
                    auto replacement = Json::parse(concrete.value_json);
                    if (replacement.is_object() && replacement.contains("kind")) {
                        if (replacement.at("kind") != *expected)
                            throw std::runtime_error("Cannot change an inferred record kind.");
                        replacement.erase("kind");
                        concrete.value_json = replacement.to_string();
                    }
                }
            }
            // Editor commands refer to normalized effective records. If an
            // optional source field is supplied by normalization, project a
            // replace onto its sparse source owner as add; when the inverse
            // restores the implicit baseline value, omit the field again.
            if (concrete.operation == RoomPatch::Operation::Replace) {
                const auto current = at_pointer(next, concrete.path);
                const auto original = at_pointer(baseline, concrete.path);
                if (!current) {
                    if (previous.normalized_json.empty() ||
                        !at_pointer(Json::parse(previous.normalized_json), concrete.path))
                        throw std::runtime_error(
                            "Normalized patch path cannot be projected to sparse source.");
                    const auto parent_path = concrete.path.substr(0, concrete.path.rfind('/'));
                    // A normalized Replace can target a child of an omitted
                    // schema-default container. Materialize only its proven
                    // parent shells, as for an Add, before projecting the
                    // authored child into sparse YAML.
                    if (!at_pointer(next, parent_path))
                        materialize_implicit_parents(next, Json::parse(previous.normalized_json),
                                                     concrete, resolved, is_project_);
                    if (!at_pointer(next, parent_path))
                        throw std::runtime_error(
                            "Normalized patch requires unsupported source parent projection.");
                    if (!at_pointer(next, concrete.path))
                        concrete.operation = RoomPatch::Operation::Add;
                } else if (!original && !is_project_) {
                    const auto required_text_member = [&] {
                        if (!edit_text || !baseline_effective)
                            return false;
                        for (auto end = concrete.path.find('/', 1); end != std::string::npos;
                             end = concrete.path.find('/', end + 1)) {
                            const auto suffix = std::string_view(concrete.path).substr(end);
                            if (suffix != "/markup" && suffix != "/source" &&
                                suffix != "/source/kind" && suffix != "/source/text" &&
                                suffix != "/source/key" && suffix != "/source/source")
                                continue;
                            const auto owner =
                                at_pointer(*baseline_effective, concrete.path.substr(0, end));
                            if (owner && normalized_text_value(*owner))
                                return true;
                        }
                        return false;
                    }();
                    if (!required_text_member && baseline_effective &&
                        at_pointer(*baseline_effective, concrete.path) ==
                            std::optional<Json>{Json::parse(concrete.value_json)}) {
                        concrete.operation = RoomPatch::Operation::Remove;
                        concrete.value_json.clear();
                    }
                }
            }
            apply_patch(next, concrete);
            if (!edit_text && !contract.empty() &&
                concrete.operation != RoomPatch::Operation::Remove &&
                concrete.value_json.find("\"$ref\"") != std::string::npos) {
                const auto projected = Json::parse(
                    compact_yaml_references(contract, next.to_string(), record_family_));
                auto path = concrete.path;
                if (path.ends_with("/-")) {
                    const auto parent = path.substr(0, path.size() - 2);
                    path = parent + "/" + std::to_string(at_pointer(next, parent)->size() - 1);
                }
                if (const auto replacement = at_pointer(projected, path)) {
                    concrete.value_json = replacement->to_string();
                    jsoncons::jsonpointer::replace(next, jsoncons::jsonpointer::json_pointer(path),
                                                   *replacement);
                }
            }
            if (baseline_effective && !is_project_)
                omit_restored_default_parents(next, baseline, *baseline_effective, concrete.path);
            if (is_editor_ && concrete.operation == RoomPatch::Operation::Remove)
                omit_empty_editor_metadata_parents(next, baseline, concrete.path);
            resolved.push_back(std::move(concrete));
        }
        if (edit_text) {
            next = Json::parse(physical_json());
            for (auto& patch : resolved)
                patch.path = physical_text_pointer(next, patch.path);
        }
        const bool composite_write =
            projected_effective_data ||
            std::any_of(operations.begin(), operations.end(), [](const RoomPatch& patch) {
                return patch.operation != RoomPatch::Operation::Remove &&
                       (patch.value_json.starts_with("{") || patch.value_json.starts_with("["));
            });
        if (composite_write && (record_family_ == "dialogues" || record_family_ == "scenes"))
            next = Json::parse(compact_new_yaml_defaults(contract, record_family_, next.to_string(),
                                                         working_json_));
        else if (is_project_ && (composite_write || resolved.size() > operations.size()))
            next = Json::parse(compact_new_yaml_defaults(contract, "project.yaml", next.to_string(),
                                                         working_json_));
        else if (is_typography_ && composite_write)
            next = Json::parse(compact_new_yaml_defaults(contract, "typography.yaml",
                                                         next.to_string(), working_json_));
        if (next.to_string() == working_json_)
            return result(true);
        // No structural/semantic validity gate here: representable invalid working
        // records must be diagnosable without obligating a Save.
        working_json_ = next.to_string();
        unsaved_patches_.insert(unsaved_patches_.end(), resolved.begin(), resolved.end());
        if (next == (edit_text ? Json::parse(disk_json_) : baseline))
            unsaved_patches_.clear();
        // A user may resolve a conflicting field by editing back to the
        // verified disk value, without explicitly invoking Use Disk.
        conflicting_paths_.erase(
            std::remove_if(conflicting_paths_.begin(), conflicting_paths_.end(),
                           [&](const std::string& path) {
                               return at_pointer(next, path) == at_pointer(baseline, path);
                           }),
            conflicting_paths_.end());
        ++working_revision_;
        auto response = result(true, {}, true);
        diagnostic_delta(response, previous);
        return response;
    } catch (const std::exception& e) {
        return result(false, e.what());
    }
}

RoomSessionResult RoomSession::reconcile_disk()
{
    try {
        const auto latest_source = read_bytes(path_);
        const auto latest_revision = exact_source_revision(latest_source);
        if (latest_revision == disk_revision_)
            return result(true);
        const auto opened = open_yaml_source(latest_source);
        if (!opened.accepted)
            return result(false, "Invalid external YAML source: " + opened.error);
        const auto base = Json::parse(disk_json_);
        const auto local = Json::parse(working_json_);
        const auto external = Json::parse(opened.source_json);
        if (is_speech_)
            (void)Json::parse(latest_source); // YAML is not a Speech Sidecar.
        if (!external.is_object() ||
            (!is_project_ && !is_editor_ && !is_traits_ && !is_typography_ && !is_speech_ &&
             (!external.contains("id") || external.at("id") != room_id_)))
            return result(false, "External source ID or structure is invalid.");
        std::vector<RoomPatch> local_diff;
        std::vector<RoomPatch> external_diff;
        json_delta(&base, &local, "", local_diff);
        // A clean owner adopts the exact disk object, including mapping order.
        // Replaying external additions onto an ordered JSON object appends keys
        // and can falsely mark a clean source dirty after an external YAML edit.
        if (!local_diff.empty())
            json_delta(&base, &external, "", external_diff);
        Json merged = local_diff.empty() ? external : local;
        std::vector<std::string> collisions;
        // Markers and fingerprints describe one recording together. Never join two versions.
        if (is_speech_ && !external_diff.empty()) {
            collisions.push_back("/");
            external_diff.clear();
        }
        for (const auto& change : external_diff) {
            if (std::any_of(local_diff.begin(), local_diff.end(), [&](const RoomPatch& mine) {
                    return paths_overlap(change.path, mine.path);
                })) {
                for (const auto& mine : local_diff)
                    if (paths_overlap(change.path, mine.path))
                        collisions.push_back(mine.path);
                continue;
            }
            apply_patch(merged, change);
        }
        // Preserve earlier unresolved conflict state across further disjoint
        // external modifications. A resolution is explicit and owner-scoped.
        collisions.insert(collisions.end(), conflicting_paths_.begin(), conflicting_paths_.end());
        std::sort(collisions.begin(), collisions.end());
        collisions.erase(std::unique(collisions.begin(), collisions.end()), collisions.end());
        const auto before = snapshot();
        disk_source_ = latest_source;
        disk_revision_ = latest_revision;
        disk_json_ = opened.source_json;
        conflicting_paths_ = std::move(collisions);
        unsaved_patches_.clear();
        std::vector<RoomPatch> remaining;
        json_delta(&external, &merged, "", remaining);
        // A merge with no remaining local changes must retain the authored
        // disk representation, not a semantically equivalent reordered map.
        working_json_ = remaining.empty() ? disk_json_ : merged.to_string();
        unsaved_patches_ = std::move(remaining);
        ++working_revision_;
        auto response = result(true, {}, true);
        diagnostic_delta(response, before);
        return response;
    } catch (const std::exception& exception) {
        return result(false, exception.what());
    }
}

RoomSessionResult RoomSession::reconcile_deleted_disk()
{
    try {
        if (source_revision_or_absent(path_) != "absent")
            return result(false, "Deleted source was recreated during reconciliation.");
        if (disk_revision_ == "absent")
            return result(true);
        const auto before = snapshot();
        disk_source_.clear();
        disk_revision_ = "absent";
        disk_json_ = "{}";
        // Deletion overlaps the entire dirty record, even if each local edit
        // touched a disjoint field. Explicit Use Disk or Keep Mine decides.
        conflicting_paths_ = {"/"};
        unsaved_patches_.clear();
        const auto absent = Json::parse(disk_json_);
        const auto local = Json::parse(working_json_);
        json_delta(&absent, &local, "", unsaved_patches_);
        ++working_revision_;
        auto response = result(true, {}, true);
        diagnostic_delta(response, before);
        return response;
    } catch (const std::exception& exception) {
        return result(false, exception.what());
    }
}

RoomSessionResult RoomSession::use_disk()
{
    try {
        if (source_revision_or_absent(path_) != disk_revision_)
            return result(false, "External source changed since conflict was reviewed.");
        const auto before = snapshot();
        const bool changed = before.dirty || !conflicting_paths_.empty();
        working_json_ = disk_json_;
        unsaved_patches_.clear();
        conflicting_paths_.clear();
        if (changed)
            ++working_revision_;
        auto response = result(true, {}, changed);
        diagnostic_delta(response, before);
        return response;
    } catch (const std::exception& exception) {
        return result(false, exception.what());
    }
}

RoomSessionResult RoomSession::use_disk_paths(const std::vector<std::string>& paths)
{
    try {
        if (source_revision_or_absent(path_) != disk_revision_)
            return result(false, "External source changed since conflict was reviewed.");
        const auto before = snapshot();
        Json next = Json::parse(working_json_);
        const auto disk = Json::parse(disk_json_);
        for (const auto& path : paths)
            select_path(next, disk, path);
        std::vector<std::string> conflicts;
        for (const auto& path : conflicting_paths_)
            if (std::none_of(paths.begin(), paths.end(),
                             [&](const std::string& root) { return paths_overlap(path, root); }))
                conflicts.push_back(path);
        const bool changed =
            next.to_string() != working_json_ || conflicts.size() != conflicting_paths_.size();
        if (changed) {
            working_json_ = next.to_string();
            conflicting_paths_ = std::move(conflicts);
            unsaved_patches_.clear();
            json_delta(&disk, &next, "", unsaved_patches_);
            ++working_revision_;
        }
        auto response = result(true, {}, changed);
        diagnostic_delta(response, before);
        return response;
    } catch (const std::exception& exception) {
        return result(false, exception.what());
    }
}

RoomSessionResult RoomSession::save(std::string_view expected_disk_revision,
                                    const std::vector<std::string>& invalid_source_paths)
{
    if (source_revision_algorithm(expected_disk_revision) == SourceRevisionAlgorithm::Invalid ||
        (disk_revision_ == "absent"
             ? expected_disk_revision != "absent"
             : !source_revision_matches(disk_source_, expected_disk_revision)))
        return result(false, "Stale disk source revision.");
    if (unsaved_patches_.empty())
        return result(true);
    try {
        const auto working = Json::parse(working_json_);
        if (!is_project_ && !is_editor_ && !is_traits_ && !is_typography_ &&
            (!working.is_object() || !working.contains("id") || !working.at("id").is_string() ||
             working.at("id").as<std::string>() != room_id_))
            return result(false, "Cannot save a Room whose ID does not match its filename.");
        if (is_project_ && !snapshot().valid)
            return result(false, "Cannot save a structurally invalid Project manifest.");
        if (!is_project_ && !snapshot().valid)
            return result(false, "Cannot save an invalid Room or Map source.");
        // Persist the final source-space delta, never temporary invalid intermediate
        // edits from the dirty session. This also preserves undo and generic batching.
        std::vector<YamlValueEdit> edits;
        const auto disk = Json::parse(disk_json_);
        source_diff(&disk, &working, "", unsaved_patches_, edits);
        const auto edited = edit_yaml_source(disk_source_, edits);
        if (!edited.accepted)
            return result(false, "Room source edit rejected: " + edited.error);
        if (Json::parse(edited.source_json) != Json::parse(working_json_))
            return result(false, "Room source projection does not match the working Project.");

        // The same journaling writer handles both a standalone Room and Project manifest;
        // it never reopens or hashes unrelated workspace source/Asset files.
        const auto project_root = is_project_ || is_editor_ || is_traits_ || is_typography_
                                      ? path_.parent_path()
                                      : path_.parent_path().parent_path().parent_path();
        YamlTransactionService writer(project_root);
        writer.set_invalid_sources(invalid_source_paths, false);
        YamlTransactionTarget target{path_.lexically_relative(project_root).generic_string(),
                                     disk_revision_, disk_source_, std::move(edits)};
        const auto preflight = writer.prepare({target}, TransactionDecision::UseEditDecisions);
        if (!preflight.accepted)
            return result(false, preflight.error);
        if (preflight.targets.size() != 1)
            return result(false, "Dirty source produced no physical transaction target.");
        const auto& proposed = preflight.targets.front();
        if (proposed.before_revision == disk_revision_ && proposed.after_source != edited.source)
            return result(false,
                          "Native YAML transaction projection disagrees with working source.");
        const auto merged = open_yaml_source(proposed.after_source);
        if (!merged.accepted)
            return result(false, "Native merged YAML source cannot be reopened.");
        const auto merged_json = Json::parse(merged.source_json);
        for (const auto& edit : target.edits)
            if (at_pointer(merged_json, edit.path) != at_pointer(working, edit.path))
                return result(false, "Rebased YAML source does not preserve the local mutation.");
        if (is_project_ &&
            !validate_yaml_source("WorkspaceManifest", merged.source_json, "project.yaml").accepted)
            return result(false, "Rebased Project manifest failed validation.");
        if (!is_project_ && !is_editor_ && !is_traits_ && !is_typography_ &&
            (!merged_json.is_object() || !merged_json.contains("id") ||
             !merged_json.at("id").is_string() || merged_json.at("id") != room_id_))
            return result(false, "Rebased Room source ID does not match filename.");
        if (!is_project_ && !is_editor_ && !is_traits_) {
            const auto normalized = validate_source(merged.source_json);
            const auto* attached =
                merged_json.contains("archetype") ? &merged_json.at("archetype") : nullptr;
            if (!normalized.accepted ||
                ((record_family_ == "rooms" || record_family_ == "maps") &&
                 !validate_room_map_local(record_family_, normalized.effective_json).accepted) ||
                (record_family_ == "characters" && (!attached || attached->is_null()) &&
                 !validate_character_local(normalized.effective_json).accepted) ||
                (record_family_ == "archetypes" &&
                 !validate_archetype_local(normalized.effective_json).accepted) ||
                (record_family_ == "assets" &&
                 !validate_asset_local(normalized.effective_json, project_root).accepted) ||
                (record_family_ == "animations" &&
                 !validate_animation_local(normalized.effective_json).accepted))
                return result(false, "Rebased Project record failed native validation.");
        }
        const auto committed = writer.commit(preflight, TransactionDecision::UseEditDecisions);
        if (!committed.accepted)
            return result(false, committed.error);
        disk_source_ = proposed.after_source;
        disk_revision_ = exact_source_revision(disk_source_);
        disk_json_ = merged.source_json;
        if (Json::parse(working_json_) != merged_json) {
            working_json_ = merged.source_json;
            ++working_revision_;
        }
        unsaved_patches_.clear();
        return result(true, {}, true);
    } catch (const std::exception& e) {
        return result(false, e.what());
    }
}

} // namespace noveltea::authoring
