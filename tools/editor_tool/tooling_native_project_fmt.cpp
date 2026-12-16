#include "tooling_native_project_fmt.hpp"
#include <noveltea/core/json_access.hpp>
#include <jsoncons_ext/jsonpointer/jsonpointer.hpp>

#include "../project_authoring/contracts.hpp"
#include "../project_authoring/room_session.hpp"
#include "../project_authoring/source_authority.hpp"
#include "../project_authoring/yaml_codec.hpp"
#include "../project_authoring/yaml_transaction.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
using namespace noveltea::authoring;
namespace jp = jsoncons::jsonpointer;

Json failure(std::string message)
{
    return Json::object({{"ok", false}, {"error", std::move(message)}});
}

std::string bytes_at(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot read native format source.");
    const std::string bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    if (input.bad())
        throw std::runtime_error("Cannot finish reading native format source.");
    return bytes;
}

std::vector<std::string> tokens(std::string_view path)
{
    std::vector<std::string> parts;
    if (path.empty() || path.front() != '/')
        return parts;
    for (std::size_t start = 1; start <= path.size();) {
        const auto end = path.find('/', start);
        const auto size = (end == std::string_view::npos ? path.size() : end) - start;
        std::string part(path.substr(start, size));
        for (std::size_t pos = 0; (pos = part.find('~', pos)) != std::string::npos;) {
            if (pos + 1 >= part.size() || (part[pos + 1] != '0' && part[pos + 1] != '1'))
                return {};
            part.replace(pos, 2, part[pos + 1] == '1' ? "/" : "~");
            ++pos;
        }
        parts.push_back(std::move(part));
        if (end == std::string_view::npos)
            break;
        start = end + 1;
    }
    return parts;
}

std::optional<Json> omission_default(const Json& metadata, const Json& source,
                                     const std::vector<std::string>& parts)
{
    if (parts.empty() || parts.back() == "id" || parts.back() == "kind" || parts.back() == "type")
        return std::nullopt;
    for (std::size_t prefix = parts.size(); prefix > 0; --prefix) {
        std::string key;
        for (std::size_t index = 0; index < prefix; ++index) {
            if (index)
                key += '.';
            const auto& part = parts[index];
            const bool index_segment =
                !part.empty() && std::all_of(part.begin(), part.end(), [](char character) {
                    return character >= '0' && character <= '9';
                });
            key += index_segment ? "*" : part;
        }
        if (!metadata.contains(key)) {
            // Record maps (e.g. fontFamilies and recordMetadata) declare
            // wildcard slots just like arrays. Match only registered paths.
            for (auto it = metadata.object_range().begin(); it != metadata.object_range().end();
                 ++it) {
                const auto& pattern = it->key();
                std::size_t start = 0;
                std::size_t index = 0;
                for (; index < prefix && start <= pattern.size(); ++index) {
                    const auto end = pattern.find('.', start);
                    const auto segment = pattern.substr(start, end - start);
                    if (segment != "*" && segment != parts[index])
                        break;
                    start = end == std::string::npos ? pattern.size() + 1 : end + 1;
                }
                if (index == prefix && start > pattern.size()) {
                    key = pattern;
                    break;
                }
            }
        }
        if (!metadata.contains(key))
            continue;
        Json value = metadata.at(key);
        bool complete = true;
        for (std::size_t index = prefix; index < parts.size(); ++index) {
            if (!value.is_object() || !value.contains(parts[index])) {
                complete = false;
                break;
            }
            value = Json(value.at(parts[index]));
        }
        if (complete && value.is_object() &&
            (value.contains("$sibling") || value.contains("$variant"))) {
            const Json* owner = &source;
            for (std::size_t index = 0; index + 1 < parts.size(); ++index) {
                if (owner->is_array())
                    owner = &owner->at(std::stoul(parts[index]));
                else
                    owner = &owner->at(parts[index]);
            }
            if (!owner->is_object())
                return std::nullopt;
            if (value.contains("$sibling")) {
                const auto sibling = value.at("$sibling").as<std::string>();
                if (owner->contains(sibling))
                    return std::optional<Json>{std::in_place, owner->at(sibling)};
                return std::nullopt;
            }
            const auto tag = value.at("$variant").as<std::string>();
            if (!owner->contains(tag) || !owner->at(tag).is_string())
                return std::nullopt;
            const auto selected = owner->at(tag).as<std::string>();
            const auto& cases = value.at("values");
            return cases.contains(selected) ? std::optional<Json>{cases.at(selected)}
                                            : std::nullopt;
        }
        if (complete)
            return value;
    }
    return std::nullopt;
}

ValidationResult normalize(std::string_view family, std::string_view json)
{
    return normalize_compaction_source(family, json);
}

// A partially authored default object (including {}) may already expand to
// the whole default. The per-edit normalized proof below is authoritative.
bool matches_omission(const Json& authored, const Json& expected)
{
    if (authored == expected)
        return true;
    if (!authored.is_object() || !expected.is_object())
        return false;
    for (auto member = authored.object_range().begin(); member != authored.object_range().end();
         ++member)
        if (!expected.contains(member->key()) ||
            !matches_omission(member->value(), expected.at(member->key())))
            return false;
    return true;
}

struct SparseCompaction {
    bool accepted = false;
    std::string candidate;
    std::vector<YamlValueEdit> edits;
    std::size_t removed_defaults = 0;
    std::string error;
};

SparseCompaction compact_record(std::string_view family, std::string_view baseline)
{
    SparseCompaction result;
    result.candidate = std::string(baseline);
    const auto defaults_json = source_omission_defaults_json(family);
    if (!defaults_json) {
        result.accepted = true;
        return result;
    }
    const auto opened = open_yaml_source(baseline);
    if (!opened.accepted) {
        result.error = opened.error;
        return result;
    }
    const auto defaults = json_access::parse(*defaults_json).value();
    if (defaults.empty()) {
        result.accepted = true;
        return result;
    }
    const auto explicit_data = json_access::parse(opened.source_json).value();
    std::set<std::string> annotated;
    for (const auto& location : opened.locations) {
        if (!location.has_comment)
            continue;
        auto path = location.path;
        while (!path.empty()) {
            annotated.insert(path);
            path.resize(path.rfind('/'));
        }
    }
    struct Candidate {
        std::string path;
        Json value;
        std::size_t depth;
    };
    std::vector<Candidate> candidates;
    for (const auto& location : opened.locations) {
        if (location.path.empty() || annotated.contains(location.path))
            continue;
        const auto parts = tokens(location.path);
        const auto value = omission_default(defaults, explicit_data, parts);
        const auto pointer = jp::json_pointer(location.path);
        if (value && jp::contains(explicit_data, pointer) &&
            matches_omission(jp::get(explicit_data, pointer), *value))
            candidates.push_back({location.path, *value, parts.size()});
    }
    if (candidates.empty()) {
        // The caller has already validated the Project, and no semantic edit
        // is possible. Avoid per-record schema proofs on an idempotent check.
        result.accepted = true;
        return result;
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const auto& left, const auto& right) { return left.depth < right.depth; });
    const auto first = normalize(family, opened.source_json);
    if (!first.accepted) {
        result.error = "Native default stripping requires a valid semantic record.";
        return result;
    }
    const auto expected = json_access::parse(first.effective_json).value();
    const auto equivalent = [&](const std::string& source_json) {
        const auto normalized = normalize(family, source_json);
        return normalized.accepted &&
               json_access::parse(normalized.effective_json).value() == expected;
    };
    // Prove a complete set of omissions once on the common path. If any
    // combination is not equivalent, replay conservatively with individual proofs.
    const auto compact = [&](bool prove_each) {
        auto current_data = explicit_data;
        for (const auto& candidate : candidates) {
            const auto pointer = jp::json_pointer(candidate.path);
            if (!jp::contains(current_data, pointer) ||
                !matches_omission(jp::get(current_data, pointer), candidate.value))
                continue;
            YamlValueEdit edit;
            edit.path = candidate.path;
            edit.value_json = json_access::dump(jp::get(current_data, pointer));
            edit.omission_default_json = edit.value_json;
            auto compacted = edit_yaml_source(result.candidate, {edit});
            if (!compacted.accepted && jp::get(current_data, pointer).is_object()) {
                // Block mappings may not be removed through scalar omission.
                // The comment and normalized equivalence checks also govern this
                // explicit whole-field removal.
                edit.operation = YamlEditOperation::Remove;
                edit.value_json.clear();
                edit.omission_default_json.reset();
                compacted = edit_yaml_source(result.candidate, {edit});
            }
            if (!compacted.accepted || compacted.source == result.candidate)
                continue;
            if (prove_each && !equivalent(compacted.source_json))
                continue;
            result.candidate = compacted.source;
            current_data = json_access::parse(compacted.source_json).value();
            result.edits.push_back(std::move(edit));
        }
    };
    compact(false);
    auto after = open_yaml_source(result.candidate);
    if (!after.accepted || !equivalent(after.source_json)) {
        result.candidate = std::string(baseline);
        result.edits.clear();
        compact(true);
        after = open_yaml_source(result.candidate);
    }
    if (!after.accepted || !equivalent(after.source_json)) {
        result.error = "Native sparse formatting changed effective Project semantics.";
        return result;
    }
    // A single omission edit may prune several now-empty YAML map nodes.
    // Report the actual number of eligible default fields removed rather
    // than the number of edit calls used to express the compaction.
    const auto final_source = json_access::parse(after.source_json).value();
    for (const auto& candidate : candidates) {
        if (!jp::contains(final_source, jp::json_pointer(candidate.path)))
            ++result.removed_defaults;
    }
    result.accepted = true;
    return result;
}

} // namespace

Json native_project_strip_defaults(const Json& request, ProjectSession& session,
                                   const std::filesystem::path& root)
{
    if (!request.contains("path") || !request.at("path").is_string() ||
        (request.contains("check") && !request.at("check").is_bool()) ||
        (request.contains("sourceRevision") && !request.at("sourceRevision").is_string()))
        return failure("Native sparse format requires a tracked source path.");
    const std::string path = request.at("path").as<std::string>();
    // This command intentionally accepts only an existing record-owned source.
    // Do not generalize an arbitrary user path to the filesystem writer.
    const auto prefix = std::string("records/");
    if (!path.starts_with(prefix) || !path.ends_with(".yaml"))
        return failure("Native sparse formatting currently requires a record YAML path.");
    const auto rest = path.substr(prefix.size());
    const auto slash = rest.find('/');
    const bool layout =
        slash != std::string::npos && rest.substr(0, slash) == "layouts" &&
        rest.ends_with("/layout.yaml") &&
        rest.find('/', slash + 1) == rest.size() - std::string("/layout.yaml").size();
    if (slash == std::string::npos || (!layout && rest.find('/', slash + 1) != std::string::npos))
        return failure("Native sparse formatting does not support this source layout.");
    const auto family = rest.substr(0, slash);
    const auto id = layout ? rest.substr(slash + 1, rest.size() - slash - 1 - 12)
                           : rest.substr(slash + 1, rest.size() - slash - 6);
    const auto defaults_json = source_omission_defaults_json(family);
    if (!defaults_json || id.empty())
        return failure("Native sparse defaults are not registered for this record family.");
    if (std::none_of(session.file_inventory().begin(), session.file_inventory().end(),
                     [&](const ProjectFile& file) {
                         return file.path == path && file.kind == ProjectFileKind::TrackedSource;
                     }))
        return failure("Native format source is not a tracked Project file.");
    const auto verified = session.validate_project();
    if (!verified.valid)
        return failure("Cannot compact an invalid Project.");

    const std::string baseline = bytes_at(root / path);
    const auto revision = exact_source_revision(baseline);
    const bool check = json_access::value_or(request, "check", true);
    if (!check && (!request.contains("sourceRevision") ||
                   request.at("sourceRevision").as<std::string>() != revision))
        return failure("Native format commit requires the current exact source revision.");
    const auto compaction = compact_record(family, baseline);
    if (!compaction.accepted)
        return failure(compaction.error);
    const bool changed = compaction.candidate != baseline;
    Json response = Json::object({{"ok", true},
                                  {"check", check},
                                  {"changed", changed},
                                  {"path", path},
                                  {"sourceRevision", revision},
                                  {"removedDefaults", compaction.removed_defaults}});
    if (!check && changed) {
        YamlTransactionService writer(root);
        const auto prepared = writer.prepare({YamlTransactionTarget{.path = path,
                                                                    .expected_revision = revision,
                                                                    .baseline_source = baseline,
                                                                    .edits = compaction.edits,
                                                                    .create_source = std::nullopt,
                                                                    .erase = false}},
                                             TransactionDecision::KeepComments);
        if (!prepared.accepted || prepared.targets.size() != 1 ||
            prepared.targets.front().after_source != compaction.candidate)
            return failure(prepared.error.empty() ? "Format transaction projection mismatch."
                                                  : prepared.error);
        const auto committed = writer.commit(prepared, TransactionDecision::KeepComments);
        if (!committed.accepted)
            return failure(committed.error);
        response["writes"] = Json::array({path});
    } else {
        response["writes"] = Json::array();
    }
    return response;
}

Json native_project_format(const Json& request, ProjectSession& session,
                           const std::filesystem::path& root)
{
    if ((request.contains("path") && !request.at("path").is_string()) ||
        (request.contains("check") && !request.at("check").is_bool()) ||
        (request.contains("diskPreconditions") && !request.at("diskPreconditions").is_object()) ||
        (request.contains("stripDefaults") && !request.at("stripDefaults").is_bool()))
        return failure("Native fmt requires a tracked source path and valid options.");
    const bool check = json_access::value_or(request, "check", true);
    const bool strip_defaults = json_access::value_or(request, "stripDefaults", false);
    if (strip_defaults && !session.validate_project().valid)
        return failure("Cannot compact sparse YAML defaults from an invalid Project.");
    const auto path = json_access::value_or(request, "path", std::string{});
    std::vector<std::string> selected;
    for (const auto& file : session.file_inventory()) {
        if (file.kind != ProjectFileKind::TrackedSource || !file.path.ends_with(".yaml"))
            continue;
        if (!path.empty() && path != file.path)
            continue;
        selected.push_back(file.path);
    }
    if (!path.empty() && selected.empty())
        return failure("Requested format path is not an existing tracked YAML source.");
    std::vector<YamlTransactionTarget> targets;
    Json files = Json::array();
    Json disk_preconditions = Json::object();
    std::size_t removed_defaults = 0;
    for (const auto& file : selected) {
        const auto source = bytes_at(root / file);
        std::string candidate = source;
        std::optional<std::string> semantic_family;
        if (strip_defaults) {
            if (file.starts_with("records/")) {
                const auto rest = file.substr(std::string("records/").size());
                const auto family_end = rest.find('/');
                if (family_end != std::string::npos &&
                    (rest.find('/', family_end + 1) == std::string::npos ||
                     (rest.substr(0, family_end) == "layouts" && rest.ends_with("/layout.yaml"))))
                    semantic_family = rest.substr(0, family_end);
            } else if (source_omission_defaults_json(file)) {
                semantic_family = file;
            }
            if (semantic_family) {
                const auto sparse = compact_record(*semantic_family, source);
                if (!sparse.accepted)
                    return failure("Sparse default stripping rejected " + file + ": " +
                                   sparse.error);
                candidate = sparse.candidate;
                removed_defaults += sparse.removed_defaults;
            }
        }
        const auto formatted = format_yaml_source(candidate);
        if (!formatted.accepted)
            return failure("Native formatter rejected " + file + ": " + formatted.error);
        if (formatted.source == source)
            continue;
        const auto revision = exact_source_revision(source);
        files.push_back(file);
        disk_preconditions[file] = revision;
        if (check)
            continue;
        if (!request.contains("diskPreconditions") ||
            !request.at("diskPreconditions").contains(file) ||
            !request.at("diskPreconditions").at(file).is_string() ||
            request.at("diskPreconditions").at(file) != revision)
            return failure("Native fmt requires an exact source revision for " + file);
        targets.push_back(YamlTransactionTarget{.path = file,
                                                .expected_revision = revision,
                                                .baseline_source = source,
                                                .edits = {},
                                                .create_source = std::nullopt,
                                                .erase = false,
                                                .replacement_source = formatted.source,
                                                .semantic_compaction_family = semantic_family});
    }
    Json response = Json::object({{"ok", true},
                                  {"check", check},
                                  {"changed", !files.empty()},
                                  {"checked", selected.size()},
                                  {"stripDefaults", strip_defaults},
                                  {"removedDefaults", removed_defaults},
                                  {"files", files},
                                  {"diskPreconditions", std::move(disk_preconditions)},
                                  {"writes", Json::array()}});
    if (!check && !targets.empty()) {
        YamlTransactionService transaction(root);
        const auto prepared = transaction.prepare(targets, TransactionDecision::KeepComments);
        if (!prepared.accepted)
            return failure(prepared.error);
        const auto committed = transaction.commit(prepared, TransactionDecision::KeepComments);
        if (!committed.accepted)
            return failure(committed.error);
        response["writes"] = committed.changed_paths;
    }
    return response;
}
