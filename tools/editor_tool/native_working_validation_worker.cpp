#include "native_working_validation_worker.hpp"
#include "native_cli_test_catalog.hpp"
#include "native_working_runtime_artifacts.hpp"
#include "native_runtime_artifact.hpp"
#include "native_runtime_asset_references.hpp"
#include "native_runtime_paths.hpp"
#include "native_runtime_preparation_profile.hpp"
#include <noveltea/core/compiled_project.hpp>
#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/json_access.hpp>
#include "tooling_native_project_downstream_validation.hpp"
#include "tooling_native_project_bundle.hpp"
#include "tooling_native_project_localization.hpp"
#include "../project_authoring/material_semantics.hpp"
#include "../project_authoring/pseudo_localization.hpp"
#include "../project_authoring/source_authority.hpp"
#include "../project_authoring/working_validation_error.hpp"
#include "../project_authoring/working_diagnostic_locations.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace noveltea::tooling {
namespace {
namespace fs = std::filesystem;
namespace ja = core::json_access;
constexpr std::size_t max_request = 32u * 1024 * 1024;
constexpr std::size_t max_response = 16u * 1024 * 1024;
constexpr std::uint32_t request_continuation = 0x80000000u;

// Protocol frames are untrusted. Check access before calling jsoncons so a
// malformed request cannot depend on the library's exception configuration.
const Json& required_member(const Json& object, std::string_view key)
{
    if (const auto* value = ja::member(object, key))
        return *value;
    throw std::runtime_error("Missing working validation member: " + std::string(key));
}

template<class T> T required_value(const Json& value)
{
    if (auto parsed = ja::get<T>(value))
        return std::move(*parsed);
    throw std::runtime_error("Invalid working validation value.");
}

template<class T> T optional_value(const Json& object, std::string_view key, T fallback)
{
    if (const auto* value = ja::member(object, key))
        return required_value<T>(*value);
    return fallback;
}

// The protocol owns a duplicate of stdout. All compiler/library stdout,
// including the nested shader compiler suppression scope, goes to null.
class ProtocolOutput {
public:
    enum class WriteResult {
        Written,
        IoFailure
    };

    ProtocolOutput()
    {
        std::fflush(stdout);
#if defined(_WIN32)
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
        const auto saved = _dup(_fileno(stdout));
        const auto null = _open("NUL", _O_WRONLY | _O_BINARY);
        if (saved < 0 || null < 0 || _dup2(null, _fileno(stdout)) != 0)
            throw std::runtime_error("Cannot isolate worker stdout.");
        _close(null);
        stream_ = _fdopen(saved, "wb");
#else
        const auto saved = dup(fileno(stdout));
        const auto null = open("/dev/null", O_WRONLY);
        if (saved < 0 || null < 0 || fcntl(saved, F_SETFD, FD_CLOEXEC) < 0 ||
            dup2(null, fileno(stdout)) < 0)
            throw std::runtime_error("Cannot isolate worker stdout.");
        close(null);
        stream_ = fdopen(saved, "wb");
#endif
        if (!stream_)
            throw std::runtime_error("Cannot open worker protocol output.");
    }
    ~ProtocolOutput() { std::fclose(stream_); }
    ProtocolOutput(const ProtocolOutput&) = delete;
    ProtocolOutput& operator=(const ProtocolOutput&) = delete;

    WriteResult write(const Json& response) const
    {
        const auto bytes = ja::dump(response);
        for (std::size_t offset = 0; offset < bytes.size();) {
            const auto size = std::min(max_response, bytes.size() - offset);
            const auto word = static_cast<std::uint32_t>(size) |
                              (offset + size < bytes.size() ? request_continuation : 0u);
            const std::array<unsigned char, 4> header{
                static_cast<unsigned char>(word >> 24), static_cast<unsigned char>(word >> 16),
                static_cast<unsigned char>(word >> 8), static_cast<unsigned char>(word)};
            if (std::fwrite(header.data(), 1, header.size(), stream_) != header.size() ||
                std::fwrite(bytes.data() + offset, 1, size, stream_) != size)
                return WriteResult::IoFailure;
            offset += size;
        }
        return std::fflush(stream_) == 0 ? WriteResult::Written : WriteResult::IoFailure;
    }

private:
    std::FILE* stream_ = nullptr;
};

bool safe_relative(const std::string& path)
{
    if (path.empty() || path.find_first_of("\\:") != std::string::npos ||
        path.find('\0') != std::string::npos || path.starts_with('/') || path.ends_with('/') ||
        path.find("//") != std::string::npos)
        return false;
    const fs::path relative(path);
    return !relative.is_absolute() && relative == relative.lexically_normal() &&
           std::ranges::none_of(relative, [](const auto& part) {
               return part == "." || part == ".." || part == ".noveltea";
           });
}

Json ack(const std::string& id, const char* status, const std::optional<std::string>& projection,
         Json diagnostics = Json::array())
{
    return Json::object(
        {{"protocolVersion", 1},
         {"requestId", id},
         {"status", status},
         {"acknowledgedProjectionId", projection ? Json(*projection) : Json::null()},
         {"diagnostics", std::move(diagnostics)}});
}

struct Projection {
    Json project = Json::object();
    SourceRevisions fragment_identities;
    SourceRevisions gameplay_fragment_identities;
    SourceRevisions revisions;
    std::map<std::string, std::string> overlays;
    std::set<std::string> deletions;
};

// Record every membership/routing query as well as the exact byte revision.
// Negative queries matter: adding a source can change diagnostic navigation.
struct LocationSourceIdentity {
    std::optional<std::string> revision;
    bool overlay = false;
    bool deleted = false;
    bool operator==(const LocationSourceIdentity&) const = default;
};
using LocationEvidence = std::map<std::string, LocationSourceIdentity>;

LocationSourceIdentity location_identity(const Projection& projection, const std::string& path)
{
    const auto revision = projection.revisions.find(path);
    return {revision == projection.revisions.end() ? std::nullopt
                                                   : std::optional<std::string>(revision->second),
            projection.overlays.contains(path), projection.deletions.contains(path)};
}

std::optional<Json> label_independent_record(const Json& project, const std::string& path)
{
    for (const auto* family : {"rooms", "maps"}) {
        const auto prefix = "records/" + std::string(family) + "/";
        if (!path.starts_with(prefix) || !path.ends_with(".yaml"))
            continue;
        const auto id = path.substr(prefix.size(), path.size() - prefix.size() - 5);
        const auto* collection = ja::member(project, family);
        if (!collection || !collection->is_object())
            return std::nullopt;
        const auto* found = ja::member(*collection, id);
        if (!found)
            return std::nullopt;
        auto record = *found;
        record.erase("label");
        return record;
    }
    return std::nullopt;
}

struct SemanticChanges {
    bool unchanged = true;
    bool labels_only = true;
    bool font_inputs_unchanged = true;
};

// Only native fragment paths are admitted. JSON pointer tokens must be
// canonical; array traversal is never a synchronization operation.
std::vector<std::string> fragment_path(std::string_view path)
{
    std::vector<std::string> parts;
    while (!path.empty()) {
        if (path.front() != '/')
            throw std::runtime_error("Invalid working fragment path.");
        path.remove_prefix(1);
        const auto end = path.find('/');
        const auto token = path.substr(0, end);
        std::string decoded;
        for (std::size_t i = 0; i < token.size(); ++i) {
            if (token[i] != '~') {
                decoded += token[i];
                continue;
            }
            if (++i == token.size() || (token[i] != '0' && token[i] != '1'))
                throw std::runtime_error("Invalid working fragment escape.");
            decoded += token[i] == '0' ? '~' : '/';
        }
        if (decoded.empty() || decoded.find('\0') != std::string::npos)
            throw std::runtime_error("Invalid working fragment token.");
        parts.push_back(std::move(decoded));
        if (end == std::string_view::npos)
            break;
        path.remove_prefix(end);
    }
    if (parts.size() < 2)
        throw std::runtime_error("Invalid working fragment depth.");
    return parts;
}

void note_project_change(SemanticChanges& semantic, const std::vector<std::string>& path,
                         const Json* previous, const Json* current)
{
    if (previous && current && *previous == *current)
        return;
    semantic.unchanged = false;
    const auto& family = path[1];
    const bool record =
        path.size() == 3 && previous && current && previous->is_object() && current->is_object();
    if (record && (family == "rooms" || family == "maps")) {
        auto left = *previous;
        auto right = *current;
        left.erase("label");
        right.erase("label");
        semantic.labels_only &= left == right;
    } else
        semantic.labels_only = false;
    if (record && (family == "assets" || family == "stages" || family == "compositions")) {
        auto left = *previous;
        auto right = *current;
        if (family == "assets") {
            left.erase("label");
            right.erase("label");
        } else {
            for (auto* value : {&left, &right}) {
                auto* data = ja::member(*value, "data");
                auto* nodes = data ? ja::member(*data, "nodes") : nullptr;
                if (!nodes || !nodes->is_array())
                    throw std::runtime_error("Invalid working Stage or Composition nodes.");
                for (auto& node : nodes->array_range()) {
                    if (!node.is_object())
                        throw std::runtime_error("Invalid working Stage or Composition node.");
                    node.erase("transform");
                }
            }
        }
        semantic.font_inputs_unchanged &= left == right;
    } else
        semantic.font_inputs_unchanged = false;
}

void apply_fragment(Projection& next, SemanticChanges& semantic, std::set<std::string>& sources,
                    const std::string& encoded, const Json* replacement)
{
    const auto parts = fragment_path(encoded);
    if (parts.front() == "project") {
        if (parts.size() > 5 || (parts.size() > 3 && parts[1] != "localization"))
            throw std::runtime_error("Invalid working Project fragment depth.");
        auto* parent = &next.project;
        for (std::size_t i = 1; i + 1 < parts.size(); ++i) {
            if (!parent->is_object() || !parent->contains(parts[i]))
                throw std::runtime_error("Missing working Project fragment parent.");
            parent = &parent->at(parts[i]);
        }
        if (!parent->is_object())
            throw std::runtime_error("Invalid working Project fragment parent.");
        const auto* previous = ja::member(*parent, parts.back());
        if (!replacement && !previous)
            throw std::runtime_error("Missing working Project fragment removal.");
        // The native owner offers collections as empty container fragments
        // followed by children. Do not accept a child operation under an
        // independently hashed nonempty leaf: its old identity would survive
        // the edit and could alias a different semantic generation.
        static const auto empty_identity = authoring::exact_source_revision("{}");
        for (auto end = encoded.find('/', 1); end != std::string::npos;
             end = encoded.find('/', end + 1)) {
            const auto ancestor = next.fragment_identities.find(encoded.substr(0, end));
            if (ancestor != next.fragment_identities.end() && ancestor->second != empty_identity)
                throw std::runtime_error("Noncanonical working Project fragment parent.");
        }
        note_project_change(semantic, parts, previous, replacement);
        // Invalidate descendant identities when a container is replaced or
        // removed. New child fragments are installed in canonical order.
        const auto prefix = encoded + "/";
        for (auto it = next.fragment_identities.lower_bound(prefix);
             it != next.fragment_identities.end() && it->first.starts_with(prefix);)
            it = next.fragment_identities.erase(it);
        if (replacement)
            next.fragment_identities.insert_or_assign(
                encoded, authoring::exact_source_revision(ja::dump(*replacement)));
        else
            next.fragment_identities.erase(encoded);
        // Test and editor metadata have independent authoring authority but
        // are not inputs to compiled gameplay. Room/Map authoring record
        // labels are likewise not their runtime displayName/label fields.
        for (auto it = next.gameplay_fragment_identities.lower_bound(prefix);
             it != next.gameplay_fragment_identities.end() && it->first.starts_with(prefix);)
            it = next.gameplay_fragment_identities.erase(it);
        if (!replacement || parts[1] == "editor" || parts[1] == "tests")
            next.gameplay_fragment_identities.erase(encoded);
        else if (parts.size() == 3 && (parts[1] == "rooms" || parts[1] == "maps")) {
            auto gameplay = *replacement;
            gameplay.erase("label");
            next.gameplay_fragment_identities.insert_or_assign(
                encoded, authoring::exact_source_revision(ja::dump(gameplay)));
        } else
            next.gameplay_fragment_identities.insert_or_assign(
                encoded, next.fragment_identities.at(encoded));
        if (replacement)
            (*parent)[parts.back()] = *replacement;
        else
            parent->erase(parts.back());
        return;
    }
    if (parts.size() != 2 || !safe_relative(parts[1]))
        throw std::runtime_error("Invalid working source fragment.");
    const auto& path = parts[1];
    sources.insert(path);
    const auto update = [&](auto& entries) {
        if (replacement)
            entries.insert_or_assign(path, required_value<std::string>(*replacement));
        else if (!entries.erase(path))
            throw std::runtime_error("Missing working source fragment removal.");
    };
    if (parts[0] == "sourceRevisions")
        update(next.revisions);
    else if (parts[0] == "overlays")
        update(next.overlays);
    else if (parts[0] == "deletions") {
        if (replacement) {
            if (*replacement != true)
                throw std::runtime_error("Invalid working deletion fragment.");
            next.deletions.insert(path);
        } else if (!next.deletions.erase(path))
            throw std::runtime_error("Missing working deletion fragment removal.");
    } else
        throw std::runtime_error("Unknown working fragment domain.");
}

class Worker {
public:
    Json handle(const Json& request, const std::atomic_bool& cancelled,
                const ProtocolOutput& output)
    {
        if (!request.is_object() ||
            required_value<std::uint64_t>(required_member(request, "protocolVersion")) != 1)
            throw std::runtime_error("Unsupported working validation protocol.");
        const auto type = required_value<std::string>(required_member(request, "type"));
        if (type == "init") {
            if (request.size() != 4 || !root_.empty() ||
                required_value<std::string>(required_member(request, "sessionId")).empty())
                throw std::runtime_error("Invalid worker initialization.");
            const auto path = required_value<std::string>(required_member(request, "projectRoot"));
            const fs::path supplied(std::u8string(path.begin(), path.end()));
            if (!supplied.is_absolute())
                throw std::runtime_error("Working Project root must be absolute.");
            root_ = fs::canonical(supplied);
            if (!fs::is_directory(root_))
                throw std::runtime_error("Working Project root must be a directory.");
            reclaim_working_shader_cache(root_);
            hydrate_working_stage_evidence(cache_, root_);
            return ack("", "ok", {});
        }
        if (type == "releaseRuntimeArtifact" && !root_.empty()) {
            if (request.size() != 4 ||
                required_value<std::string>(required_member(request, "requestId")).empty() ||
                required_value<std::string>(required_member(request, "leaseId")).empty())
                throw std::runtime_error("Malformed runtime artifact release.");
            auto response = ack(required_value<std::string>(required_member(request, "requestId")),
                                "ok", projection_id_);
            response["releasedRuntimeArtifact"] = artifacts_.release(
                required_value<std::string>(required_member(request, "leaseId")));
            return response;
        }
        if (type != "validate" || root_.empty())
            throw std::runtime_error("Worker requires initialization and a validation request.");
        const bool retain_diagnostics = request.contains("knownDiagnosticsId");
        const bool prediction_requested = optional_value(request, "includePrediction", false);
        const bool catalog_requested = optional_value(request, "includeTestCatalog", false);
        const bool test_requested = request.contains("testOperation");
        const bool artifact_requested = request.contains("runtimePreparation");
        const bool assessment_requested = request.contains("exportAssessment");
        if (request.size() != 10 + request.contains("includeWorkCounters") + retain_diagnostics +
                                  request.contains("includePrediction") +
                                  request.contains("includeTestCatalog") + artifact_requested +
                                  test_requested + assessment_requested ||
            (assessment_requested && (artifact_requested || test_requested)) ||
            !request.contains("changes") ||
            (request.contains("includeWorkCounters") &&
             !required_member(request, "includeWorkCounters").is_bool()) ||
            (retain_diagnostics && !required_member(request, "knownDiagnosticsId").is_null() &&
             !required_member(request, "knownDiagnosticsId").is_string()))
            throw std::runtime_error("Malformed working validation request.");
        if (test_requested) {
            const auto& options = required_member(request, "testOperation");
            if (artifact_requested || catalog_requested || prediction_requested ||
                !options.is_object() || options.size() != 2 || !options.contains("testId") ||
                (!options.at("testId").is_null() &&
                 (!options.at("testId").is_string() ||
                  options.at("testId").as_string_view().empty())) ||
                !options.contains("execute") || !options.at("execute").is_bool() ||
                (options.at("testId").is_null() && !options.at("execute").as<bool>()))
                throw std::runtime_error("Malformed working Test operation.");
        }
        if (artifact_requested) {
            const auto& options = required_member(request, "runtimePreparation");
            const bool has_defer = options.contains("deferUnreadyVideos");
            if (!options.is_object() || options.size() < 2 || options.size() > 5 ||
                !options.contains("shaderVariant") || !options.at("shaderVariant").is_string() ||
                !options.contains("previewLocale") ||
                (!options.at("previewLocale").is_string() &&
                 !options.at("previewLocale").is_null()) ||
                (has_defer && !options.at("deferUnreadyVideos").is_bool()))
                throw std::runtime_error("Malformed working runtime preparation request.");
            for (const auto& member : options.object_range()) {
                const auto& key = member.key();
                if (key != "shaderVariant" && key != "previewLocale" && key != "videoQuality" &&
                    key != "profileId" && key != "deferUnreadyVideos")
                    throw std::runtime_error("Malformed working runtime preparation request.");
            }
            if (options.contains("videoQuality")) {
                if (!options.at("videoQuality").is_string())
                    throw std::runtime_error("Malformed working runtime videoQuality.");
                const auto mode = options.at("videoQuality").as<std::string>();
                if (mode != "editor" && mode != "export")
                    throw std::runtime_error("Unknown working runtime videoQuality.");
            }
            if (options.contains("profileId") && !options.at("profileId").is_null() &&
                !options.at("profileId").is_string())
                throw std::runtime_error("Malformed working runtime profileId.");
            const auto variant = options.at("shaderVariant").as<std::string>();
            if (variant != "glsl-330" && variant != "essl-300" && variant != "metal")
                throw std::runtime_error("Unknown working runtime shader variant.");
        }
        if (assessment_requested) {
            const auto& options = required_member(request, "exportAssessment");
            if (!options.is_object() || options.size() != 1 || !options.contains("profileId") ||
                (!options.at("profileId").is_null() && !options.at("profileId").is_string()))
                throw std::runtime_error("Malformed working export assessment request.");
        }
        const auto id = required_value<std::string>(required_member(request, "requestId"));
        const auto& base = required_member(request, "baseProjectionId");
        if (!base.is_null() && (!projection_id_ || base != Json(*projection_id_)))
            return ack(id, "resync-required", projection_id_);
        const auto target =
            required_value<std::string>(required_member(request, "targetProjectionId"));
        if (id.empty() || target.empty() || (!base.is_null() && !base.is_string()) ||
            !required_member(request, "workingRevision").is_uint64() ||
            !required_member(request, "sourceWatchEpoch").is_uint64())
            throw std::runtime_error("Invalid working validation identity.");
        const auto semantic = required_value<bool>(required_member(request, "semanticValid"));
        const auto entrypoint =
            required_value<bool>(required_member(request, "entrypointConfigured"));
        const auto epoch =
            required_value<std::uint64_t>(required_member(request, "sourceWatchEpoch"));
        const auto& changes = required_member(request, "changes");
        if (!changes.is_object() || changes.size() != 2 || !changes.contains("replacements") ||
            !changes.contains("removals"))
            throw std::runtime_error("Malformed working validation fragments.");
        const auto& replacements = changes.at("replacements");
        const auto& removals = changes.at("removals");
        if (!replacements.is_object() || !removals.is_array() || !semantic ||
            (base.is_null() && !removals.empty()))
            throw std::runtime_error("Malformed working validation fragments.");
        if (projection_id_ && target == *projection_id_ &&
            (base.is_null() || !replacements.empty() || !removals.empty()))
            throw std::runtime_error("Conflicting working validation projection identity.");
        // Failure at any point revokes the generation in failed(). No
        // observer can see partially applied state in this serialized worker.
        // Keep the compiler-oriented Project in place on ordinary updates.
        if (base.is_null())
            projection_ = {};
        auto& next = projection_;
        SemanticChanges semantic_changes;
        std::set<std::string> touched_sources;
        std::set<std::string> removed;
        for (const auto& value : removals.array_range()) {
            const auto path = required_value<std::string>(value);
            if (!removed.insert(path).second || replacements.contains(path))
                throw std::runtime_error("Conflicting working fragment operations.");
        }
        for (auto it = removed.rbegin(); it != removed.rend(); ++it)
            apply_fragment(next, semantic_changes, touched_sources, *it, nullptr);
        for (const auto& member : replacements.object_range())
            apply_fragment(next, semantic_changes, touched_sources, std::string(member.key()),
                           &member.value());
        for (const auto& path : touched_sources) {
            const auto revision = next.revisions.find(path);
            const auto overlay = next.overlays.find(path);
            if (revision != next.revisions.end() &&
                authoring::source_revision_algorithm(revision->second) ==
                    authoring::SourceRevisionAlgorithm::Invalid)
                throw std::runtime_error("Invalid working source identity.");
            if (overlay != next.overlays.end() &&
                (revision == next.revisions.end() ||
                 !authoring::source_revision_matches(overlay->second, revision->second)))
                throw std::runtime_error("Unproved working overlay.");
            if (next.deletions.contains(path) && overlay == next.overlays.end() &&
                revision != next.revisions.end() && revision->second != "absent")
                throw std::runtime_error("Unproved working deletion.");
        }
        if (!next.project.is_object() || !next.project.contains("schema") ||
            next.project.at("schema") != "noveltea.authoring.project" ||
            !next.project.contains("localization"))
            throw std::runtime_error("Missing complete working Project.");
        if (entrypoint !=
            (next.project.contains("entrypoint") && !next.project.at("entrypoint").is_null()))
            throw std::runtime_error("Conflicting working entrypoint eligibility.");
        Json result = Json::object({{"valid", true}, {"work", Json::object()}});
        const auto checkpoint = [&] {
            if (cancelled.load(std::memory_order_relaxed))
                throw authoring::WorkingValidationSuperseded{};
        };
        try {
            checkpoint();
            validate(next, entrypoint, epoch, base.is_null(), semantic_changes, result, checkpoint);
            checkpoint();
        } catch (const authoring::WorkingValidationSuperseded&) {
            // A complete admitted delta remains acknowledged. A partially
            // executed pipeline cannot supply current validation evidence.
            auto retained = std::move(cache_.semantic_compilation);
            cache_.clear_preparations(false);
            cache_.semantic_compilation = std::move(retained);
            retained_diagnostics_id_.reset();
            retained_raw_diagnostics_.clear();
            retained_location_evidence_.clear();
            projection_id_ = target;
            watch_epoch_ = epoch;
            readmit_after_cancel_ = true;
            return ack(id, "superseded", projection_id_);
        }
        readmit_after_cancel_ = false;
        auto diagnostics = result.contains("downstreamDiagnostics")
                               ? std::move(result.at("downstreamDiagnostics"))
                               : Json::array();
        const Json* test_catalog = nullptr;
        if (catalog_requested || test_requested) {
            noveltea::cli::RetainedTestCatalog::Identity identity;
            for (auto it = next.fragment_identities.lower_bound("/project/tests/");
                 it != next.fragment_identities.end() && it->first.starts_with("/project/tests/");
                 ++it)
                identity.insert(*it);
            // Include the collection fragment for a full-leaf offer as well.
            if (const auto it = next.fragment_identities.find("/project/tests");
                it != next.fragment_identities.end())
                identity.insert(*it);
            bool reused = false;
            test_catalog = &test_catalog_.get(next.project, identity, diagnostics, reused);
            result["work"]["testCatalogCompilations"] = reused ? 0 : 1;
            result["work"]["testCatalogReuses"] = reused ? 1 : 0;
        }
        Json runtime_artifact = Json::null();
        Json test_result = Json::null();
        if (test_requested) {
            const auto& test_id = required_member(request, "testOperation").at("testId");
            if (!test_id.is_null()) {
                const auto& entries = test_catalog->at("entries");
                const auto found = std::ranges::find_if(
                    entries.array_range().begin(), entries.array_range().end(),
                    [&](const auto& entry) { return entry.at("id") == test_id; });
                if (found == entries.array_range().end()) {
                    test_result = Json::object(
                        {{"status", "blocked"},
                         {"diagnostics", Json::array({Json::object(
                                             {{"code", "native.test.spec"},
                                              {"severity", "error"},
                                              {"path", "/tests/" + test_id.as<std::string>()},
                                              {"message", "Test record does not exist."}})})}});
                } else if (found->at("status") == "blocked") {
                    test_result = Json::object(
                        {{"status", "blocked"}, {"diagnostics", found->at("diagnostics")}});
                }
            }
        }
        if (artifact_requested || (test_requested && test_result.is_null())) {
            cli::RuntimePreparationProfile profile;
            const bool profile_requested = optional_value(request, "includeWorkCounters", false);
            cli::RuntimePreparationProfileScope profile_scope(profile_requested ? &profile
                                                                                : nullptr);
            cli::RuntimePreparationTimer artifact_timer(
                cli::RuntimePreparationMetric::runtimeArtifactTotalMicros);
            bool reused = false;
            if (!entrypoint) {
                runtime_artifact = WorkingRuntimeArtifacts::blocked(
                    "runtime-package.entrypoint.required",
                    "Choose a gameplay entrypoint before running or packaging the project.",
                    "/entrypoint");
            } else if (!ja::value_or(result, "valid", false) ||
                       !cache_.semantic_compilation_current || !cache_.semantic_compilation) {
                runtime_artifact =
                    Json::object({{"status", "blocked"}, {"diagnostics", diagnostics}});
            } else {
                runtime_artifact = prepare_artifact(
                    next,
                    artifact_requested ? required_member(request, "runtimePreparation")
                                       : Json::null(),
                    epoch, cancelled, reused);
            }
            if (cancelled.load(std::memory_order_relaxed) ||
                ja::value_or(runtime_artifact, "status", std::string{}) == "cancelled") {
                if (ja::value_or(runtime_artifact, "status", std::string{}) == "prepared")
                    (void)artifacts_.release(runtime_artifact.at("leaseId").as<std::string>());
                projection_id_ = target;
                watch_epoch_ = epoch;
                retained_diagnostics_id_.reset();
                retained_raw_diagnostics_.clear();
                retained_location_evidence_.clear();
                return ack(id, "superseded", projection_id_);
            }
            result["work"]["runtimeArtifactPreparations"] = reused ? 0 : 1;
            result["work"]["runtimeArtifactReuses"] = reused ? 1 : 0;
            artifact_timer.finish();
            if (profile_requested)
                profile.append(result["work"]);
            if (test_requested) {
                if (runtime_artifact.at("status") == "blocked") {
                    test_result =
                        Json::object({{"status", "blocked"},
                                      {"diagnostics", runtime_artifact.at("diagnostics")}});
                } else {
                    const auto lease = runtime_artifact.at("leaseId").as<std::string>();
                    try {
                        if (required_member(request, "testOperation").at("execute").as<bool>()) {
                            test_result = artifacts_.run_test(
                                lease, *test_catalog,
                                required_member(request, "testOperation").at("testId"),
                                [&] { return cancelled.load(std::memory_order_relaxed); },
                                [&](std::size_t completed, std::size_t total,
                                    std::string_view test) {
                                    if (cancelled.load(std::memory_order_relaxed))
                                        return;
                                    const Json event = Json::object(
                                        {{"protocolVersion", 1},
                                         {"type", "testProgress"},
                                         {"requestId", id},
                                         {"completed", completed},
                                         {"total", total},
                                         {"testId", test.empty() ? Json::null() : Json(test)}});
                                    if (output.write(event) != ProtocolOutput::WriteResult::Written)
                                        throw std::runtime_error("Cannot write Test progress.");
                                });
                            result["work"]["testExecutions"] = 1;
                        } else {
                            test_result = Json::object({{"status", "ready"}});
                            result["work"]["testExecutions"] = 0;
                        }
                    } catch (...) {
                        (void)artifacts_.release(lease);
                        throw;
                    }
                    (void)artifacts_.release(lease);
                }
            }
        }
        if (test_requested && cancelled.load(std::memory_order_relaxed)) {
            artifacts_.discard_test_response();
            projection_id_ = target;
            watch_epoch_ = epoch;
            retained_diagnostics_id_.reset();
            retained_raw_diagnostics_.clear();
            retained_location_evidence_.clear();
            return ack(id, "superseded", projection_id_);
        }
        Json export_assessment = Json::null();
        if (assessment_requested) {
            if (!entrypoint) {
                export_assessment = WorkingRuntimeArtifacts::blocked(
                    "runtime-package.entrypoint.required",
                    "Choose a gameplay entrypoint before packaging the project.", "/entrypoint");
            } else if (!ja::value_or(result, "valid", false) ||
                       !cache_.semantic_compilation_current || !cache_.semantic_compilation) {
                export_assessment =
                    Json::object({{"status", "blocked"}, {"diagnostics", diagnostics}});
            } else {
                export_assessment =
                    assess_export(next, required_member(request, "exportAssessment"));
            }
            if (cancelled.load(std::memory_order_relaxed)) {
                projection_id_ = target;
                watch_epoch_ = epoch;
                retained_diagnostics_id_.reset();
                retained_raw_diagnostics_.clear();
                retained_location_evidence_.clear();
                return ack(id, "superseded", projection_id_);
            }
        }
        // Validate downstream evidence first, including external font and
        // compiler proofs. Only elide location work/transport if the caller
        // actually holds the previous batch and exact source identity agrees.
        // Across edits, prove every source consulted by location routing,
        // including absent paths, under the same admitted watcher epoch.
        const bool locations_current =
            epoch == watch_epoch_ && projection_id_ &&
            (target == *projection_id_ ||
             (epoch != 0 &&
              std::ranges::all_of(retained_location_evidence_, [&](const auto& entry) {
                  return location_identity(next, entry.first) == entry.second;
              })));
        auto raw_diagnostics =
            semantic && retain_diagnostics ? ja::dump(diagnostics) : std::string{};
        const bool unchanged =
            semantic && retain_diagnostics && !base.is_null() && locations_current &&
            retained_diagnostics_id_ &&
            required_member(request, "knownDiagnosticsId") == Json(*retained_diagnostics_id_) &&
            raw_diagnostics == retained_raw_diagnostics_;
        projection_id_ = target;
        watch_epoch_ = epoch;
        Json response;
        if (unchanged) {
            response = ack(id, "ok", projection_id_);
            response["diagnosticsId"] = *retained_diagnostics_id_;
            response["diagnosticsUnchanged"] = true;
        } else {
            retained_diagnostics_id_.reset();
            retained_raw_diagnostics_.clear();
            retained_location_evidence_.clear();
            if (semantic && retain_diagnostics) {
                retained_raw_diagnostics_ = std::move(raw_diagnostics);
                retained_diagnostics_id_ = std::to_string(++diagnostics_sequence_);
            }
            if (semantic)
                locate_diagnostics(projection_, diagnostics,
                                   retain_diagnostics ? &retained_location_evidence_ : nullptr);
            response = ack(id, "ok", projection_id_, std::move(diagnostics));
            if (retained_diagnostics_id_)
                response["diagnosticsId"] = *retained_diagnostics_id_;
        }
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
        if (optional_value(request, "includeWorkCounters", false))
            response["work"] = result.at("work");
#endif
        if (prediction_requested) {
            response["prediction"] = nullptr;
            if (cache_.semantic_compilation_current && cache_.semantic_compilation &&
                ja::value_or(result, "valid", false))
                response["prediction"] =
                    ja::value_or(cache_.semantic_compilation->wire, "flowPrediction", Json::null());
        }
        if (catalog_requested)
            response["testCatalog"] = *test_catalog;
        if (artifact_requested)
            response["runtimeArtifact"] = std::move(runtime_artifact);
        if (assessment_requested)
            response["exportAssessment"] = std::move(export_assessment);
        if (test_requested)
            response["testResult"] = std::move(test_result);
        return response;
    }

    Json failed(const Json& request, const std::string& message)
    {
        cache_.clear_preparations();
        test_catalog_ = {};
        projection_id_.reset();
        retained_diagnostics_id_.reset();
        retained_raw_diagnostics_.clear();
        retained_location_evidence_.clear();
        projection_ = {};
        readmit_after_cancel_ = false;
        const auto id = request.is_object() && request.contains("requestId") &&
                                required_member(request, "requestId").is_string()
                            ? required_value<std::string>(required_member(request, "requestId"))
                            : std::string{};
        auto response = ack(id, "error", {});
        response["error"] = message;
        return response;
    }

private:
    Json assess_export(const Projection& next, const Json& options)
    {
        const auto& compilation = *cache_.semantic_compilation;
        const auto& project = next.project;
        auto profile = project.at("export").at("runtime");
        if (!options.at("profileId").is_null()) {
            const auto& profiles = project.at("export").at("profiles");
            const auto selected =
                std::ranges::find_if(profiles.array_range().begin(), profiles.array_range().end(),
                                     [&](const auto& candidate) {
                                         return candidate.at("id") == options.at("profileId");
                                     });
            if (selected == profiles.array_range().end())
                return WorkingRuntimeArtifacts::blocked(
                    "platform.profile_missing",
                    "Native platform export profile is no longer available.", "/export/profiles");
            profile = cli::platform_runtime_profile(profile, *selected);
        }
        const auto prepared = cli::prepare_native_runtime_artifact(
            project, compilation.wire, cli::native_runtime_asset_references(project), profile,
            compilation.material_inputs, cli::runtime_path_to_utf8(root_), nullptr, {}, {},
            &compilation.message_workflow);
        if (ja::value_or(prepared, "status", std::string{}) != "prepared")
            return prepared;
        const auto& artifact = prepared.at("artifact");
        const auto& manifest = artifact.at("manifestPreview");
        const auto& localization = artifact.at("localization");
        const auto compiled =
            core::decode_compiled_project(artifact.at("compiledProject"), "export-assessment");
        if (!compiled)
            return WorkingRuntimeArtifacts::blocked("runtime-artifact.compiled.invalid",
                                                    "The compiled export wire is invalid.",
                                                    "/compiledProject");
        return Json::object(
            {{"status", "prepared"},
             {"diagnostics", artifact.at("diagnostics")},
             {"summary",
              Json::object(
                  {{"sourceFingerprint", artifact.at("sourceFingerprint")},
                   {"manifestPreview",
                    Json::object({{"projectName", manifest.at("projectName")},
                                  {"projectVersion", manifest.at("projectVersion")},
                                  {"entryCount", manifest.at("entryCount")}})},
                   {"fileCount", artifact.at("fileEntries").size()},
                   {"requiredFeatures", Json(compiled.value_if()->required_features())},
                   {"excludedUnusedAssetCount", prepared.at("excludedUnusedAssetCount")},
                   {"localization",
                    Json::object({{"includedLocales", localization.at("includedLocales")},
                                  {"sourceFallback", localization.at("sourceFallback")}})}})}});
    }

    Json prepare_artifact(const Projection& next, const Json& options, std::uint64_t epoch,
                          const std::atomic_bool& cancelled, bool& reused)
    {
        const auto& compilation = *cache_.semantic_compilation;
        const auto& project = next.project;
        auto profile = project.at("export").at("runtime");
        const auto& localization = project.at("localization");
        const bool play = !options.is_null();
        const auto requested = play ? options.at("previewLocale") : Json::null();
        std::string locale = play
                                 ? localization.at("defaultLocale").as<std::string>()
                                 : profile.at("localization").at("defaultLocale").as<std::string>();
        bool pseudo = false;
        bool export_quality_video = false;
        if (play) {
            profile["shaderVariants"] = Json::array({options.at("shaderVariant")});
            if (options.contains("videoQuality") && options.at("videoQuality").is_string() &&
                options.at("videoQuality").as<std::string>() == "export") {
                export_quality_video = true;
                if (options.contains("profileId") && options.at("profileId").is_string()) {
                    const auto& profiles = project.at("export").at("profiles");
                    const auto selected = std::ranges::find_if(
                        profiles.array_range().begin(), profiles.array_range().end(),
                        [&](const auto& candidate) {
                            return candidate.at("id") == options.at("profileId");
                        });
                    if (selected != profiles.array_range().end() && selected->contains("video") &&
                        selected->at("video").is_object())
                        profile["video"] = selected->at("video");
                }
            }
        }
        if (requested.is_string()) {
            const auto value = requested.as<std::string>();
            if (value == authoring::pseudo_preview_locale) {
                pseudo = true;
                locale = authoring::pseudo_runtime_locale(
                    localization.at("sourceLocale").as<std::string>());
            } else if (localization.at("locales").contains(value))
                locale = value;
        }
        auto& selection = profile.at("localization");
        auto& locales = selection.at("locales");
        if (std::ranges::find(locales.array_range().begin(), locales.array_range().end(),
                              Json(locale)) == locales.array_range().end())
            locales.push_back(locale);
        selection["defaultLocale"] = locale;

        // The semantic generation already carries admitted record identities.
        // Raw YAML serialization (including an equivalent Save) is not a
        // dependency of runtime bytes. Loose physical inputs still are.
        SourceRevisions physical;
        for (const auto& [path, revision] : next.revisions) {
            const bool authored = path == "project.yaml" || path == "editor.yaml" ||
                                  path == "typography.yaml" ||
                                  (path.starts_with("records/") &&
                                   (path.ends_with(".yaml") || path.ends_with(".yml"))) ||
                                  path.starts_with("i18n/");
            if (!authored)
                physical.emplace(path, revision);
        }
        const Json identity = Json::object({{"semantic", Json(compilation.identity)},
                                            {"semanticSources", Json(compilation.physical_sources)},
                                            {"shaders", Json(compilation.shader_sources)},
                                            {"reflection", compilation.shader_evidence},
                                            {"materials", compilation.material_inputs},
                                            {"physical", Json(physical)}});
        const bool defer_unready_videos =
            options.is_object() && ja::value_or(options, "deferUnreadyVideos", false);
        const WorkingRuntimeArtifacts::Inputs inputs{
            root_,
            project,
            compilation.wire,
            compilation.message_workflow,
            compilation.material_inputs,
            next.revisions,
            next.overlays,
            next.deletions,
            identity,
            profile,
            pseudo ? std::string(authoring::pseudo_preview_locale) : locale,
            epoch,
            export_quality_video,
            defer_unready_videos};
        return artifacts_.prepare(
            inputs, [&] { return cancelled.load(std::memory_order_relaxed); }, reused);
    }

    void locate_diagnostics(const Projection& projection, Json& findings,
                            LocationEvidence* evidence)
    {
        if (findings.empty())
            return;
        std::vector<authoring::Diagnostic> diagnostics;
        diagnostics.reserve(findings.size());
        for (const auto& item : findings.array_range()) {
            authoring::Diagnostic diagnostic{
                item.at("path").as<std::string>(), item.at("code").as<std::string>(),
                item.at("message").as<std::string>(), item.at("severity").as<std::string>()};
            diagnostic.source_path = ja::value_or(item, "sourcePath", std::string{});
            if (item.contains("line"))
                diagnostic.line = item.at("line").as<std::size_t>();
            if (item.contains("column"))
                diagnostic.column = item.at("column").as<std::size_t>();
            diagnostics.push_back(std::move(diagnostic));
        }
        const auto remember = [&](const std::string& relative) {
            if (evidence && !evidence->contains(relative))
                evidence->emplace(relative, location_identity(projection, relative));
        };
        const auto present = [&](const std::string& relative) {
            remember(relative);
            const auto revision = projection.revisions.find(relative);
            return projection.overlays.contains(relative) ||
                   (revision != projection.revisions.end() && revision->second != "absent" &&
                    !projection.deletions.contains(relative));
        };
        const authoring::WorkingDiagnosticSources sources{
            [&](const std::string& relative) {
                remember(relative);
                return projection.revisions.contains(relative) ||
                       projection.overlays.contains(relative);
            },
            [](const std::string&, const std::string&) { return false; },
            [&](const std::string&, const std::string& relative) {
                remember(relative);
                return projection.deletions.contains(relative) &&
                       !projection.overlays.contains(relative);
            },
            present,
            [&](const std::string&, const std::string& relative) -> authoring::YamlSourceResult {
                remember(relative);
                if (const auto overlay = projection.overlays.find(relative);
                    overlay != projection.overlays.end())
                    return authoring::open_yaml_source(overlay->second);
                if (!present(relative))
                    return {};
                const auto bytes = native_read_pinned_working_source(
                    root_, relative, projection.revisions.at(relative));
                if (!bytes)
                    throw authoring::WorkingValidationSourceGenerationUnproved(
                        "Working diagnostic source changed during validation.");
                return authoring::open_yaml_source(*bytes);
            }};
        authoring::locate_working_diagnostic_sources(diagnostics, sources);
        // Keep downstream finding identity and order; only replace provenance.
        for (std::size_t i = 0; i < diagnostics.size(); ++i) {
            auto& item = findings.at(i);
            const auto& diagnostic = diagnostics[i];
            item.erase("sourcePath");
            item.erase("line");
            item.erase("column");
            if (!diagnostic.source_path.empty())
                item["sourcePath"] = diagnostic.source_path;
            if (diagnostic.line)
                item["line"] = *diagnostic.line;
            if (diagnostic.column)
                item["column"] = *diagnostic.column;
        }
    }

    void validate(const Projection& next, bool entrypoint, std::uint64_t epoch, bool full,
                  const SemanticChanges& changes, Json& result,
                  const std::function<void()>& checkpoint)
    {
        if (cache_.portable_check) {
            // New loose scripts and Layout companions were not members of an
            // earlier portable proof, even if normalized YAML is unchanged.
            for (const auto& [path, revision] : next.revisions)
                if (revision != "absent" &&
                    (path.starts_with("scripts/") ||
                     (path.starts_with("records/layouts/") &&
                      (path.ends_with(".lua") || path.ends_with(".rml") ||
                       path.ends_with(".rcss")))) &&
                    !cache_.portable_check->source_revisions.contains(path)) {
                    cache_.portable_check.reset();
                    break;
                }
        }
        WorkingShaderSources shaders;
        for (const auto& [path, bytes] : next.overlays)
            if (path.starts_with("shaders/"))
                shaders.overlays.emplace(path, bytes);
        for (const auto& path : next.deletions)
            if (path.starts_with("shaders/"))
                shaders.deletions.insert(path);
        const auto portable = [&](const Json& project) {
            return native_working_portable_sources(project, root_, next.revisions, next.overlays,
                                                   next.deletions);
        };
        const NativeDownstreamValidationSource source{
            root_,
            next.revisions,
            [&] { return &next.revisions; },
            [&] { return epoch != 0; },
            [&] { return epoch; },
            [&](Json&) { return next.project; },
            [&](const Json& project) {
                return native_working_font_localization_view(
                    project, &next.fragment_identities, &cache_.working_font_localization_cache);
            },
            portable,
            [&](const std::vector<std::string>&) { return portable(next.project); },
            [&](const std::string& id) -> std::optional<std::string> {
                const auto resolver = [&](std::string_view family,
                                          std::string_view record) -> std::optional<std::string> {
                    const auto* collection = ja::member(next.project, family);
                    if (!collection || !collection->contains(std::string(record)))
                        return std::nullopt;
                    return ja::dump(collection->at(std::string(record)));
                };
                const auto resolved =
                    authoring::resolve_material(id, ja::dump(next.project.at("materials").at(id)),
                                                resolver, root_, shaders.overlays);
                if (resolved.effective_json.empty())
                    return std::nullopt;
                return resolved.effective_json;
            },
            [&](const std::string& path, const std::string&) {
                return label_independent_record(next.project, path);
            },
            [](const std::string&, const std::string&) -> std::optional<std::string> {
                return std::nullopt;
            },
            &shaders,
            &next.overlays,
            &next.deletions};
        NativeDownstreamValidationOptions options;
        options.working_semantic_identity = &next.gameplay_fragment_identities;
        options.checkpoint = checkpoint;
        options.compiled_eligible = entrypoint;
        options.readmitted =
            full || epoch != watch_epoch_ || !projection_id_ || readmit_after_cancel_;
        options.working_font_inputs_unchanged =
            !full && projection_id_ && !readmit_after_cancel_ && cache_.font_inputs &&
            (changes.unchanged ||
             (!options.readmitted && epoch != 0 && changes.font_inputs_unchanged));
        if (!options.readmitted && changes.unchanged) {
            options.semantic_work = {0, 0, 0, 0, 0, 1};
        } else if (!options.readmitted && changes.labels_only) {
            options.semantic_work = {1, 1, 0, 0, 0, 1};
        }
        authoring::ValidationWorkCounters counts;
        authoring::ScopedValidationWork measure(counts);
        Json physical = Json::object();
        if (!validate_native_downstream(cache_, source, options, result, counts, physical))
            throw authoring::WorkingValidationSourceGenerationUnproved(
                "Working source generation could not be validated.");
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
        // Keep the existing numeric work-counter response contract; expose
        // stage timing separately from work counts for opt-in benchmarks.
        for (const auto& member : physical.object_range())
            result["work"][std::string(member.key()) + "Micros"] =
                member.value().at("elapsedMicros");
#endif
    }

    fs::path root_;
    NativeDownstreamValidationCache cache_;
    noveltea::cli::RetainedTestCatalog test_catalog_;
    WorkingRuntimeArtifacts artifacts_;
    Projection projection_;
    std::optional<std::string> projection_id_;
    std::uint64_t watch_epoch_ = 0;
    bool readmit_after_cancel_ = false;
    std::uint64_t diagnostics_sequence_ = 0;
    std::optional<std::string> retained_diagnostics_id_;
    std::string retained_raw_diagnostics_;
    LocationEvidence retained_location_evidence_;
};

// Only the transport reader runs concurrently. It never touches Project or
// cache state. One queued request bounds read-ahead while allowing a small
// cancellation frame to interrupt the active request at compiler checkpoints.
class RequestInbox {
public:
    struct Request {
        Json value;
        std::string id;
        std::shared_ptr<std::atomic_bool> cancelled;
    };

    void read() noexcept
    {
        try {
            read_frames();
        } catch (...) {
            finish(2);
        }
    }

    std::optional<Request> take()
    {
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [&] { return pending_ || finished_; });
        if (!pending_)
            return std::nullopt;
        auto request = std::move(*pending_);
        pending_.reset();
        active_id_ = request.id;
        active_cancelled_ = request.cancelled;
        ready_.notify_all();
        return request;
    }

    int exit_code() const { return exit_code_; }
    bool oversized() const { return oversized_; }

private:
    void finish(int code, bool oversized = false)
    {
        std::lock_guard lock(mutex_);
        exit_code_ = code;
        oversized_ = oversized;
        finished_ = true;
        ready_.notify_all();
    }

    void read_frames()
    {
        for (;;) {
            std::string bytes;
            bool more = false;
            do {
                std::array<unsigned char, 4> header{};
                std::cin.read(reinterpret_cast<char*>(header.data()), header.size());
                if (std::cin.gcount() == 0 && std::cin.eof() && !more) {
                    finish(0);
                    return;
                }
                if (std::cin.gcount() != static_cast<std::streamsize>(header.size())) {
                    finish(2);
                    return;
                }
                const std::uint32_t word = (std::uint32_t(header[0]) << 24) |
                                           (std::uint32_t(header[1]) << 16) |
                                           (std::uint32_t(header[2]) << 8) | header[3];
                more = (word & request_continuation) != 0;
                const auto size = word & ~request_continuation;
                if (size == 0 || size > max_request || size > bytes.max_size() - bytes.size()) {
                    finish(2, true);
                    return;
                }
                const auto offset = bytes.size();
                bytes.resize(offset + size);
                if (!std::cin.read(bytes.data() + offset, static_cast<std::streamsize>(size))) {
                    finish(2);
                    return;
                }
            } while (more);
            auto parsed = ja::parse(bytes);
            if (!parsed) {
                finish(2);
                return;
            }
            auto request = std::move(*parsed);
            if (request.is_object() && request.size() == 2 && request.contains("protocolVersion") &&
                required_member(request, "protocolVersion") == 1 && request.contains("type") &&
                required_member(request, "type") == "shutdown") {
                finish(0);
                return;
            }
            const auto id = request.is_object() && request.contains("requestId") &&
                                    required_member(request, "requestId").is_string()
                                ? required_value<std::string>(required_member(request, "requestId"))
                                : std::string{};
            if (request.is_object() && request.contains("type") &&
                required_member(request, "type") == "cancel") {
                if (request.size() != 3 || optional_value(request, "protocolVersion", 0) != 1 ||
                    id.empty()) {
                    finish(2);
                    return;
                }
                std::lock_guard lock(mutex_);
                if (active_cancelled_ && active_id_ == id)
                    active_cancelled_->store(true, std::memory_order_relaxed);
                if (pending_ && pending_->id == id)
                    pending_->cancelled->store(true, std::memory_order_relaxed);
                continue; // The original validate request owns the acknowledgment.
            }
            std::unique_lock lock(mutex_);
            ready_.wait(lock, [&] { return !pending_; });
            pending_.emplace(
                Request{std::move(request), id, std::make_shared<std::atomic_bool>(false)});
            ready_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    std::optional<Request> pending_;
    std::string active_id_;
    std::shared_ptr<std::atomic_bool> active_cancelled_;
    bool finished_ = false;
    int exit_code_ = 0;
    bool oversized_ = false;
};
} // namespace

int run_working_validation_worker()
{
    ProtocolOutput output;
    Worker worker;
    RequestInbox inbox;
    std::thread reader([&] { inbox.read(); });
    while (auto queued = inbox.take()) {
        const auto& request = queued->value;
        Json response;
        try {
            response = worker.handle(request, *queued->cancelled, output);
        } catch (const authoring::WorkingValidationSourceGenerationUnproved& error) {
            response = worker.failed(request, error.code);
        } catch (const std::exception& error) {
            response = worker.failed(request, error.what());
        }
        const auto written = output.write(response);
        if (written != ProtocolOutput::WriteResult::Written) {
            // A fatal transport failure cannot wait for a blocked stdin
            // reader.
            std::_Exit(2);
        }
    }
    reader.join();
    if (inbox.oversized()) {
        auto error = ack("", "error", {});
        error["error"] = "editor.native-validation.payload-too-large";
        (void)output.write(error);
    }
    return inbox.exit_code();
}
} // namespace noveltea::tooling
