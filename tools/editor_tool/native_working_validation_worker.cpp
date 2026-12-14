#include "native_working_validation_worker.hpp"
#include "tooling_native_project_downstream_validation.hpp"
#include "tooling_native_project_bundle.hpp"
#include "tooling_native_project_localization.hpp"
#include "../project_authoring/material_semantics.hpp"
#include "../project_authoring/source_authority.hpp"
#include "../project_authoring/working_validation_error.hpp"
#include "../project_authoring/working_diagnostic_locations.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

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
constexpr std::size_t max_request = 32u * 1024 * 1024;
constexpr std::size_t max_response = 16u * 1024 * 1024;
constexpr std::uint32_t request_continuation = 0x80000000u;

// The protocol owns a duplicate of stdout. All compiler/library stdout,
// including the nested shader compiler suppression scope, goes to null.
class ProtocolOutput {
public:
    enum class WriteResult {
        Written,
        Oversized,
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
        const auto bytes = response.dump();
        if (bytes.empty() || bytes.size() > max_response)
            return WriteResult::Oversized;
        const auto size = static_cast<std::uint32_t>(bytes.size());
        const std::array<unsigned char, 4> header{
            static_cast<unsigned char>(size >> 24), static_cast<unsigned char>(size >> 16),
            static_cast<unsigned char>(size >> 8), static_cast<unsigned char>(size)};
        return std::fwrite(header.data(), 1, header.size(), stream_) == header.size() &&
                       std::fwrite(bytes.data(), 1, bytes.size(), stream_) == bytes.size() &&
                       std::fflush(stream_) == 0
                   ? WriteResult::Written
                   : WriteResult::IoFailure;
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
    return {{"protocolVersion", 1},
            {"requestId", id},
            {"status", status},
            {"acknowledgedProjectionId", projection ? Json(*projection) : Json(nullptr)},
            {"diagnostics", std::move(diagnostics)}};
}

struct Projection {
    Json project;
    SourceRevisions revisions;
    std::map<std::string, std::string> overlays;
    std::set<std::string> deletions;
    std::map<std::string, std::string> digests;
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
        const auto records = project.value(family, Json::object());
        if (!records.contains(id))
            return std::nullopt;
        auto record = records.at(id);
        record.erase("label");
        return record;
    }
    return std::nullopt;
}

Json without_room_map_labels(Json project)
{
    for (const auto* family : {"rooms", "maps"})
        if (project.contains(family))
            for (auto& record : project.at(family))
                record.erase("label");
    return project;
}

// These are the only normalized fields discarded by this proof. Every
// other field (including Text bindings, inherited configuration, node
// order, IDs, markup, and font Asset paths) must remain exactly equal.
bool font_inputs_unchanged(const Json& before, const Json& after)
{
    if (!before.is_object() || !after.is_object() || before.size() != after.size())
        return false;
    for (const auto& [family, previous] : before.items()) {
        const auto current = after.find(family);
        if (current == after.end())
            return false;
        if (previous == *current)
            continue;
        if (family != "assets" && family != "stages" && family != "compositions")
            return false;
        if (!previous.is_object() || !current->is_object() || previous.size() != current->size())
            return false;
        for (const auto& [id, record] : previous.items()) {
            const auto next = current->find(id);
            if (next == current->end())
                return false;
            if (record == *next)
                continue;
            auto left = record;
            auto right = *next;
            if (family == "assets") {
                left.erase("label");
                right.erase("label");
            } else {
                // Validated Stage Node transforms consist exclusively of
                // numeric geometry. They cannot contain Message usages.
                for (auto* value : {&left, &right}) {
                    auto& nodes = value->at("data").at("nodes");
                    for (auto& node : nodes)
                        node.erase("transform");
                }
            }
            if (left != right)
                return false;
        }
    }
    return true;
}

class Worker {
public:
    Json handle(const Json& request)
    {
        if (!request.is_object() || request.at("protocolVersion") != 1)
            throw std::runtime_error("Unsupported working validation protocol.");
        const auto type = request.at("type").get<std::string>();
        if (type == "init") {
            if (request.size() != 4 || !root_.empty() ||
                request.at("sessionId").get<std::string>().empty())
                throw std::runtime_error("Invalid worker initialization.");
            const auto path = request.at("projectRoot").get<std::string>();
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
        if (type != "validate" || root_.empty())
            throw std::runtime_error("Worker requires initialization and a validation request.");
        const bool retain_diagnostics = request.contains("knownDiagnosticsId");
        if (request.size() != 10 + request.contains("includeWorkCounters") + retain_diagnostics ||
            (request.contains("includeWorkCounters") &&
             !request.at("includeWorkCounters").is_boolean()) ||
            (retain_diagnostics && !request.at("knownDiagnosticsId").is_null() &&
             !request.at("knownDiagnosticsId").is_string()))
            throw std::runtime_error("Malformed working validation request.");
        const auto id = request.at("requestId").get<std::string>();
        const auto& base = request.at("baseProjectionId");
        if (!base.is_null() && (!projection_id_ || base != Json(*projection_id_)))
            return ack(id, "resync-required", projection_id_);
        const auto target = request.at("targetProjectionId").get<std::string>();
        if (id.empty() || target.empty() || (!base.is_null() && !base.is_string()) ||
            !request.at("workingRevision").is_number_unsigned() ||
            !request.at("sourceWatchEpoch").is_number_unsigned())
            throw std::runtime_error("Invalid working validation identity.");
        const auto semantic = request.at("semanticValid").get<bool>();
        const auto entrypoint = request.at("entrypointConfigured").get<bool>();
        const auto epoch = request.at("sourceWatchEpoch").get<std::uint64_t>();
        const auto& domains = request.at("domains");
        if (!domains.is_object() || domains.size() != 4)
            throw std::runtime_error("Malformed working validation domains.");
        Projection next = base.is_null() ? Projection{} : projection_;
        const auto replace = [&](const char* name, auto& field) {
            const auto& value = domains.at(name);
            if (value == "unchanged") {
                if (base.is_null())
                    throw std::runtime_error("Full resync requires every domain.");
                return;
            }
            if (!value.is_object() || value.size() != 2 ||
                authoring::source_revision_algorithm(value.at("digest").get<std::string>()) !=
                    authoring::SourceRevisionAlgorithm::Xxh3_128)
                throw std::runtime_error("Malformed working validation domain.");
            using T = std::decay_t<decltype(field)>;
            auto replacement = value.at("data").get<T>();
            const auto digest = value.at("digest").get<std::string>();
            if (const auto prior = next.digests.find(name);
                prior != next.digests.end() && prior->second == digest && replacement != field)
                throw std::runtime_error("Conflicting working validation domain identity.");
            field = std::move(replacement);
            next.digests.insert_or_assign(name, digest);
        };
        if (base.is_null())
            for (const auto& domain : domains)
                if (domain == "unchanged")
                    return ack(id, "resync-required", projection_id_);
        replace("completeProject", next.project);
        replace("sourceRevisions", next.revisions);
        replace("overlays", next.overlays);
        replace("deletions", next.deletions);
        for (const auto& [path, revision] : next.revisions)
            if (!safe_relative(path) || authoring::source_revision_algorithm(revision) ==
                                            authoring::SourceRevisionAlgorithm::Invalid)
                throw std::runtime_error("Invalid working source identity.");
        for (const auto& [path, bytes] : next.overlays) {
            const auto revision = next.revisions.find(path);
            if (!safe_relative(path) || revision == next.revisions.end() ||
                !authoring::source_revision_matches(bytes, revision->second))
                throw std::runtime_error("Unproved working overlay.");
        }
        for (const auto& path : next.deletions) {
            const auto revision = next.revisions.find(path);
            if (!safe_relative(path) ||
                (!next.overlays.contains(path) && revision != next.revisions.end() &&
                 revision->second != "absent"))
                throw std::runtime_error("Unproved working deletion.");
        }
        if (projection_id_ && target == *projection_id_ &&
            (next.digests != projection_.digests || next.project != projection_.project ||
             next.revisions != projection_.revisions || next.overlays != projection_.overlays ||
             next.deletions != projection_.deletions))
            throw std::runtime_error("Conflicting working validation projection identity.");
        Json result{{"valid", true}, {"work", Json::object()}};
        if (semantic) {
            if (!next.project.is_object())
                throw std::runtime_error("Missing complete working Project.");
            validate(next, entrypoint, epoch, result);
        } else {
            // A skipped generation never supplies reuse authority.
            cache_.clear_preparations(false);
        }
        auto diagnostics = result.contains("downstreamDiagnostics")
                               ? std::move(result.at("downstreamDiagnostics"))
                               : Json::array();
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
        auto raw_diagnostics = semantic && retain_diagnostics ? diagnostics.dump() : std::string{};
        const bool unchanged =
            semantic && retain_diagnostics && !base.is_null() && locations_current &&
            retained_diagnostics_id_ &&
            request.at("knownDiagnosticsId") == Json(*retained_diagnostics_id_) &&
            raw_diagnostics == retained_raw_diagnostics_;
        projection_ = std::move(next);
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
        if (request.value("includeWorkCounters", false))
            response["work"] = result.at("work");
#endif
        return response;
    }

    Json failed(const Json& request, const std::string& message)
    {
        cache_.clear_preparations();
        projection_id_.reset();
        retained_diagnostics_id_.reset();
        retained_raw_diagnostics_.clear();
        retained_location_evidence_.clear();
        projection_ = {};
        const auto id = request.is_object() && request.contains("requestId") &&
                                request.at("requestId").is_string()
                            ? request.at("requestId").get<std::string>()
                            : std::string{};
        auto response = ack(id, "error", {});
        response["error"] = message;
        return response;
    }

private:
    void locate_diagnostics(const Projection& projection, Json& findings,
                            LocationEvidence* evidence)
    {
        if (findings.empty())
            return;
        std::vector<authoring::Diagnostic> diagnostics;
        diagnostics.reserve(findings.size());
        for (const auto& item : findings) {
            authoring::Diagnostic diagnostic{
                item.at("path").get<std::string>(), item.at("code").get<std::string>(),
                item.at("message").get<std::string>(), item.at("severity").get<std::string>()};
            diagnostic.source_path = item.value("sourcePath", std::string{});
            if (item.contains("line"))
                diagnostic.line = item.at("line").get<std::size_t>();
            if (item.contains("column"))
                diagnostic.column = item.at("column").get<std::size_t>();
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

    void validate(const Projection& next, bool entrypoint, std::uint64_t epoch, Json& result)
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
            [&](const Json& project) { return native_working_localization_view(project); },
            portable,
            [&](const std::vector<std::string>&) { return portable(next.project); },
            [&](const std::string& id) -> std::optional<std::string> {
                const auto resolver = [&](std::string_view family,
                                          std::string_view record) -> std::optional<std::string> {
                    const auto collection = next.project.find(std::string(family));
                    if (collection == next.project.end() ||
                        !collection->contains(std::string(record)))
                        return std::nullopt;
                    return collection->at(std::string(record)).dump();
                };
                const auto resolved =
                    authoring::resolve_material(id, next.project.at("materials").at(id).dump(),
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
        options.compiled_eligible = entrypoint;
        options.readmitted = epoch != watch_epoch_ || !projection_id_;
        options.working_font_inputs_unchanged =
            !options.readmitted && epoch != 0 && cache_.font_inputs &&
            font_inputs_unchanged(projection_.project, next.project);
        if (!options.readmitted && projection_.project == next.project) {
            options.semantic_work = {0, 0, 0, 0, 0, 1};
        } else if (!options.readmitted && without_room_map_labels(projection_.project) ==
                                              without_room_map_labels(next.project)) {
            options.semantic_work = {1, 1, 0, 0, 0, 1};
        }
        authoring::ValidationWorkCounters counts;
        authoring::ScopedValidationWork measure(counts);
        Json physical = Json::object();
        if (!validate_native_downstream(cache_, source, options, result, counts, physical))
            throw authoring::WorkingValidationSourceGenerationUnproved(
                "Working source generation could not be validated.");
    }

    fs::path root_;
    NativeDownstreamValidationCache cache_;
    Projection projection_;
    std::optional<std::string> projection_id_;
    std::uint64_t watch_epoch_ = 0;
    std::uint64_t diagnostics_sequence_ = 0;
    std::optional<std::string> retained_diagnostics_id_;
    std::string retained_raw_diagnostics_;
    LocationEvidence retained_location_evidence_;
};
} // namespace

int run_working_validation_worker()
{
    ProtocolOutput output;
    Worker worker;
    for (;;) {
        std::string bytes;
        bool more = false;
        do {
            std::array<unsigned char, 4> header{};
            std::cin.read(reinterpret_cast<char*>(header.data()), header.size());
            if (std::cin.gcount() == 0 && std::cin.eof() && !more)
                return 0;
            if (std::cin.gcount() != static_cast<std::streamsize>(header.size()))
                return 2;
            const std::uint32_t word = (std::uint32_t(header[0]) << 24) |
                                       (std::uint32_t(header[1]) << 16) |
                                       (std::uint32_t(header[2]) << 8) | header[3];
            more = (word & request_continuation) != 0;
            const auto size = word & ~request_continuation;
            if (size == 0 || size > max_request || size > bytes.max_size() - bytes.size()) {
                auto error = ack("", "error", {});
                error["error"] = "editor.native-validation.payload-too-large";
                (void)output.write(error);
                return 2;
            }
            const auto offset = bytes.size();
            bytes.resize(offset + size);
            if (!std::cin.read(bytes.data() + offset, static_cast<std::streamsize>(size)))
                return 2;
        } while (more);
        const auto request = Json::parse(bytes, nullptr, false);
        if (request.is_discarded())
            return 2;
        if (request.is_object() && request.size() == 2 && request.contains("protocolVersion") &&
            request.at("protocolVersion") == 1 && request.contains("type") &&
            request.at("type") == "shutdown")
            return 0;
        Json response;
        try {
            response = worker.handle(request);
        } catch (const authoring::WorkingValidationSourceGenerationUnproved& error) {
            response = worker.failed(request, error.code);
        } catch (const std::exception& error) {
            response = worker.failed(request, error.what());
        }
        const auto written = output.write(response);
        if (written != ProtocolOutput::WriteResult::Written) {
            if (written == ProtocolOutput::WriteResult::Oversized) {
                auto error = worker.failed(request, "editor.native-validation.payload-too-large");
                (void)output.write(error);
            }
            return 2;
        }
    }
}
} // namespace noveltea::tooling
