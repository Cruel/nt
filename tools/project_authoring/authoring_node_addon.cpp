#include "room_session.hpp"
#include "yaml_text_projection.hpp"
#include "working_validation_error.hpp"
#include "validation_work_instrumentation.hpp"

#include <node_api.h>
#include <jsoncons/json.hpp>

#include <cstdint>
#include <cstring>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <Windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <cerrno>
#include <cstdio>
#endif

namespace {
using Json = jsoncons::ojson;
using noveltea::authoring::ProjectSession;
using noveltea::authoring::RoomPatch;
using noveltea::authoring::RoomSessionResult;
using noveltea::authoring::RoomSessionSnapshot;
using noveltea::authoring::SourceObservation;

Json validation_work_json(const noveltea::authoring::ValidationWorkCounters& counts,
                          bool include_profiler_fields = false)
{
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
    Json result = Json::object();
    std::size_t index = 0;
    for (const auto& [field, value] : counts.fields()) {
        if (!include_profiler_fields &&
            index >= noveltea::authoring::validation_protocol_work_counter_count)
            break;
        result[std::string(field)] = value;
        ++index;
    }
    return result;
#else
    (void)counts;
    (void)include_profiler_fields;
    return Json::object();
#endif
}

struct Session {
    std::unique_ptr<ProjectSession> project;
    std::filesystem::path root;
    std::map<std::string, std::vector<noveltea::authoring::Diagnostic>> record_diagnostics;
    std::optional<std::vector<noveltea::authoring::Diagnostic>> patch_diagnostics;
    std::uint64_t patch_diagnostics_generation = 0;
    std::uint64_t command_generation = 0;
};

std::string string_arg(napi_env env, napi_value value)
{
    napi_valuetype type;
    if (napi_typeof(env, value, &type) != napi_ok || type != napi_string)
        throw std::runtime_error("Expected string argument.");
    std::size_t length = 0;
    if (napi_get_value_string_utf8(env, value, nullptr, 0, &length) != napi_ok ||
        length > 16 * 1024 * 1024)
        throw std::runtime_error("Invalid or oversized string argument.");
    std::string result(length + 1, '\0');
    if (napi_get_value_string_utf8(env, value, result.data(), result.size(), &length) != napi_ok)
        throw std::runtime_error("Cannot read argument.");
    result.resize(length);
    return result;
}

// Replace an existing publisher-owned file without losing a concurrent edit.
// The old file is atomically moved to an inspectable path so the caller can
// compare its exact bytes *after* the exchange and restore on mismatch.
// This is deliberately not an arbitrary path mutation exposed to the renderer.
std::string exchange_working_source(std::string stage_raw, std::string target_raw,
                                    std::string backup_raw)
{
    namespace fs = std::filesystem;
    const auto utf8_path = [](const std::string& raw) {
        return fs::path(std::u8string(raw.begin(), raw.end()));
    };
    const auto stage = utf8_path(stage_raw);
    const auto target = utf8_path(target_raw);
    const auto backup = utf8_path(backup_raw);
    if (!stage.is_absolute() || !target.is_absolute() || !backup.is_absolute() || stage == target ||
        stage.parent_path() != target.parent_path() ||
        backup.parent_path() != target.parent_path() ||
        !stage.filename().string().starts_with(".working-") ||
        !backup.filename().string().starts_with(".working-"))
        throw std::runtime_error("Invalid working-source atomic exchange paths.");
    for (auto parent = stage.parent_path(); !parent.empty();) {
        std::error_code ec;
        const auto state = fs::symlink_status(parent, ec);
        if (ec || !fs::is_directory(state) || fs::is_symlink(state))
            throw std::runtime_error("Unsafe working-source exchange parent.");
        const auto next = parent.parent_path();
        if (next == parent)
            break;
        parent = next;
    }
    {
        std::error_code ec;
        const auto state = fs::symlink_status(backup, ec);
        if ((!ec && state.type() != fs::file_type::not_found) ||
            (ec && ec != std::errc::no_such_file_or_directory))
            throw std::runtime_error("Working-source exchange backup already exists or is unsafe.");
    }
    for (const auto& file : {stage, target}) {
        std::error_code ec;
        const auto state = fs::symlink_status(file, ec);
        if (ec || !fs::is_regular_file(state) || fs::is_symlink(state))
            throw std::runtime_error("Unsafe or missing working-source exchange file.");
    }
#if defined(_WIN32)
    if (!ReplaceFileW(target.c_str(), stage.c_str(), backup.c_str(),
                      REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr))
        throw std::runtime_error("Atomic working-source replacement failed (Windows error " +
                                 std::to_string(GetLastError()) + ").");
    return backup_raw;
#elif defined(__linux__)
    if (::syscall(SYS_renameat2, AT_FDCWD, stage.c_str(), AT_FDCWD, target.c_str(),
                  RENAME_EXCHANGE) != 0)
        throw std::runtime_error("Atomic working-source exchange failed (errno " +
                                 std::to_string(errno) + ").");
    return stage_raw;
#elif defined(__APPLE__)
    if (::renamex_np(stage.c_str(), target.c_str(), RENAME_SWAP) != 0)
        throw std::runtime_error("Atomic working-source exchange failed (errno " +
                                 std::to_string(errno) + ").");
    return stage_raw;
#else
    throw std::runtime_error("Working-source atomic exchange is unavailable on this platform.");
#endif
}

napi_value js_string(napi_env env, const std::string& value)
{
    napi_value result = nullptr;
    if (napi_create_string_utf8(env, value.data(), value.size(), &result) != napi_ok)
        throw std::runtime_error("Cannot allocate JS string.");
    return result;
}

Json json_array(const std::vector<std::string>& values)
{
    Json array = Json::array();
    for (const auto& value : values)
        array.push_back(value);
    return array;
}

Json snapshot_json(const RoomSessionSnapshot& state, std::string_view owner = {})
{
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::AddonSnapshotJsonConversions>();
    Json result = Json::object();
    result["workingRevision"] = state.working_revision;
    result["diskSourceRevision"] = state.disk_source_revision;
    result["source"] = Json::parse(state.source_json);
    // Absence is not an empty record; a deleted or newly staged physical
    // owner has no saved semantic value.
    result["baseline"] =
        state.disk_source_revision == "absent" ? Json::null() : Json::parse(state.baseline_json);
    result["dirty"] = state.dirty;
    result["valid"] = state.valid;
    result["normalized"] =
        state.normalized_json.empty() ? Json::null() : Json::parse(state.normalized_json);
    result["normalizedBaseline"] = state.normalized_baseline_json.empty()
                                       ? Json::null()
                                       : Json::parse(state.normalized_baseline_json);
    // A structurally invalid draft cannot be admitted as normalized content,
    // but the Editor still needs the native-expanded coordinate space to
    // display and repair it. Keep the sparse source and validation result
    // unchanged; this projection is editing evidence only.
    if (state.dirty && !state.valid && state.normalized_json.empty() &&
        !state.normalized_baseline_json.empty()) {
        const auto family = std::string(owner.substr(0, owner.find('/')));
        const auto& contracts = noveltea::authoring::record_contracts();
        if (const auto contract = contracts.find(family); contract != contracts.end()) {
            try {
                auto draft = Json::parse(noveltea::authoring::normalize_effective_source_defaults(
                    contract->second, family, state.source_json));
                const auto& baseline = result.at("normalizedBaseline");
                if (draft.is_object() && draft.contains("data") && draft.at("data").is_object() &&
                    !draft.at("data").contains("kind") && baseline.is_object() &&
                    baseline.contains("data") && baseline.at("data").is_object() &&
                    baseline.at("data").contains("kind"))
                    draft["data"]["kind"] = baseline.at("data").at("kind");
                result["editableDraft"] = std::move(draft);
            } catch (const std::exception&) {
                // Unprojectable source remains available in the native journal.
            }
        }
    }
    result["dirtyPatches"] = Json::array();
    for (const auto& patch : state.dirty_patches) {
        Json entry = Json::object();
        entry["operation"] = patch.operation == RoomPatch::Operation::Add       ? "add"
                             : patch.operation == RoomPatch::Operation::Replace ? "replace"
                                                                                : "remove";
        entry["path"] = patch.path;
        if (patch.operation != RoomPatch::Operation::Remove)
            entry["value"] = Json::parse(patch.value_json);
        result["dirtyPatches"].push_back(std::move(entry));
    }
    result["diagnostics"] = Json::array();
    result["conflictingPaths"] = json_array(state.conflicting_paths);
    for (const auto& error : state.diagnostics) {
        Json entry = Json::object();
        entry["path"] = error.path;
        entry["code"] = error.code;
        entry["message"] = error.message;
        entry["severity"] = error.severity;
        if (!error.source_path.empty())
            entry["sourcePath"] = error.source_path;
        if (error.line)
            entry["line"] = *error.line;
        if (error.column)
            entry["column"] = *error.column;
        result["diagnostics"].push_back(std::move(entry));
    }
    return result;
}

Json project_snapshot_json(const ProjectSession& project)
{
    auto value = snapshot_json(project.snapshot());
    value["recordSnapshots"] = Json::object();
    for (const auto& [owner, snapshot] : project.record_snapshots())
        value["recordSnapshots"][owner] = snapshot_json(snapshot, owner);
    return value;
}

Json result_json(ProjectSession& project, const RoomSessionResult& result,
                 std::optional<std::uint64_t> patch_base = std::nullopt,
                 Session* patch_session = nullptr,
                 std::optional<std::uint64_t> known_diagnostics_generation = std::nullopt)
{
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::AddonResultJsonConversions>();
    Json value = Json::object();
    value["accepted"] = result.accepted;
    value["error"] = result.error;
    // The serialized native operation already produced its revision-consistent
    // after-state (or failure-state) snapshot. Recomputing it here repeats
    // Project-wide dependency and localization analysis on every command.
    if (patch_base) {
        value["baseWorkingRevision"] = *patch_base;
        value["workingRevision"] = result.snapshot.working_revision;
        value["projectDirty"] = result.snapshot.dirty;
        value["projectValid"] = result.snapshot.valid;
        value["affectedSnapshots"] = Json::object();
        value["dirtyOwnerUpdates"] = Json::object();
        for (const auto& owner : result.affected_records) {
            const auto record = owner == "project"
                                    ? std::optional<RoomSessionSnapshot>(result.snapshot)
                                    : project.record_snapshot(owner);
            Json status = Json::object();
            if (record) {
                value["affectedSnapshots"][owner] = snapshot_json(*record, owner);
                status["dirty"] =
                    owner == "project" ? !record->dirty_patches.empty() : record->dirty;
                status["diskSourceRevision"] = record->disk_source_revision;
                status["conflictingPaths"] = json_array(record->conflicting_paths);
                status["deleted"] = false;
            } else {
                const auto deleted = project.deleted_record_revision(owner);
                value["affectedSnapshots"][owner] = Json::null();
                status["dirty"] = deleted.has_value();
                status["diskSourceRevision"] = deleted.value_or("absent");
                status["conflictingPaths"] = Json::array();
                status["deleted"] = true;
            }
            value["dirtyOwnerUpdates"][owner] = std::move(status);
        }
        Json proof = Json::object();
        const auto graph = project.semantic_graph_proof(result.snapshot.working_revision);
        proof["graphGeneration"] = graph.generation ? Json(*graph.generation) : Json::null();
        proof["graphComplete"] = graph.complete;
        proof["incompleteOwners"] = json_array(graph.incomplete_owners);
        value["graphProof"] = std::move(proof);
    } else {
        auto current = snapshot_json(result.snapshot);
        current["recordSnapshots"] = Json::object();
        for (const auto& owner : result.affected_records) {
            if (const auto record = project.record_snapshot(owner))
                current["recordSnapshots"][owner] = snapshot_json(*record, owner);
        }
        value["snapshot"] = std::move(current);
    }
    value["affectedRecords"] = json_array(result.affected_records);
    auto diagnostics = [](const std::vector<noveltea::authoring::Diagnostic>& entries) {
        Json list = Json::array();
        for (const auto& entry : entries) {
            Json value = Json::object();
            value["path"] = entry.path;
            value["code"] = entry.code;
            value["message"] = entry.message;
            value["severity"] = entry.severity;
            if (!entry.source_path.empty())
                value["sourcePath"] = entry.source_path;
            if (entry.line)
                value["line"] = *entry.line;
            if (entry.column)
                value["column"] = *entry.column;
            list.push_back(std::move(value));
        }
        return list;
    };
    value["diagnosticsAdded"] = diagnostics(result.diagnostics_added);
    value["diagnosticsRemoved"] = diagnostics(result.diagnostics_removed);
    if (patch_base) {
        // The caller may reuse only an exact, previously emitted diagnostic
        // publication from this native handle. Never infer equality from the
        // (order-independent) added/removed lists or the working revision.
        auto& cached = patch_session->patch_diagnostics;
        auto& generation = patch_session->patch_diagnostics_generation;
        if (!cached || *cached != result.snapshot.diagnostics) {
            cached = result.snapshot.diagnostics;
            ++generation;
        }
        value["diagnosticsGeneration"] = generation;
        value["projectDiagnostics"] =
            known_diagnostics_generation == generation ? Json::null() : diagnostics(*cached);
    }
    if (!result.comment_impacts.empty()) {
        value["commentImpacts"] = Json::array();
        for (const auto& impact : result.comment_impacts) {
            Json entry = Json::object();
            entry["file"] = impact.file;
            entry["path"] = impact.path;
            entry["comment"] = impact.comment;
            entry["kind"] = impact.kind;
            value["commentImpacts"].push_back(std::move(entry));
        }
    }
    if (!result.asset_trash_moves.empty()) {
        value["assetTrashMoves"] = Json::array();
        for (const auto& [source, trash] : result.asset_trash_moves) {
            Json entry = Json::object();
            entry["projectRelativePath"] = source;
            entry["trashRelativePath"] = trash;
            value["assetTrashMoves"].push_back(std::move(entry));
        }
    }
    return value;
}

std::string serialize_result_json(Json value)
{
    noveltea::authoring::ScopedValidationStageTime<
        noveltea::authoring::WorkCounter::AddonResultSerializationMicros>
        elapsed;
    auto output = value.to_string();
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::AddonResultBytesSerialized>(output.size());
    return output;
}

std::string result_string(ProjectSession& project, const RoomSessionResult& result)
{
    return serialize_result_json(result_json(project, result));
}

Json observation_json(Session& session, const SourceObservation& observed)
{
    Json result = Json::object();
    result["authoritative"] = observed.authoritative;
    result["scopedAuthority"] = observed.scoped_authority;
    result["unchanged"] = observed.unchanged;
    result["fullRescan"] = observed.full_rescan;
    result["error"] = observed.error;
    result["added"] = json_array(observed.delta.added);
    result["changed"] = json_array(observed.delta.changed);
    result["removed"] = json_array(observed.delta.removed);
    result["revisions"] = Json::object();
    for (const auto& [path, revision] : observed.delta_revisions) {
        result["revisions"][path] = revision;
        if (!revision.starts_with("physical:"))
            continue;
        // Scans identify opaque Assets by metadata. The editor accepts only exact content.
        std::ifstream input(session.root / path, std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(input), {}};
        if (input.is_open() && !input.bad())
            result["revisions"][path] = noveltea::authoring::exact_source_revision(bytes);
    }
    result["watchPaths"] = json_array(observed.watch_paths);
    result["invalidSources"] = Json::array();
    for (const auto& invalid : observed.invalid_sources) {
        Json item = Json::object();
        item["path"] = invalid.path;
        item["error"] = invalid.error;
        result["invalidSources"].push_back(std::move(item));
    }
    // Only read changed Room/Map owners. The byte digest from SourceAuthority
    // must match this exact read, otherwise never publish unverified diagnostics.
    for (const auto& relative : observed.delta.removed)
        session.record_diagnostics.erase(relative);
    for (const auto& [relative, revision] : observed.delta_revisions) {
        const auto slash = relative.find('/', 8);
        if (!relative.starts_with("records/") || slash == std::string::npos ||
            !relative.ends_with(".yaml"))
            continue;
        const auto family = relative.substr(8, slash - 8);
        if (family != "rooms" && family != "maps")
            continue;
        const auto id = relative.substr(slash + 1, relative.size() - slash - 6);
        if (revision == "absent")
            continue;
        // SourceAuthority already pinned exact bytes, digest, and YAML in one
        // secure capture. Reopening the path here races legitimate external
        // edits and can kill the worker even though the capture was verified.
        const auto* captured = session.project->verified_observed_source(relative);
        if (!captured || captured->revision != revision || !captured->yaml)
            throw std::runtime_error("Missing verified native Project record capture.");
        const auto& decoded = *captured->yaml;
        const auto base = "/" + family + "/" + id;
        auto& diagnostics = session.record_diagnostics[relative];
        diagnostics.clear();
        if (!decoded.accepted)
            diagnostics.push_back({base, "source.yaml", decoded.error});
        else {
            const auto validated =
                family == "rooms" ? noveltea::authoring::validate_room_source(decoded.source_json)
                                  : noveltea::authoring::validate_map_source(decoded.source_json);
            for (const auto& error : validated.diagnostics)
                diagnostics.push_back(
                    {base + error.path, error.code, error.message, error.severity});
            if (validated.accepted) {
                const auto local =
                    noveltea::authoring::validate_room_map_local(family, validated.effective_json);
                for (const auto& error : local.diagnostics)
                    diagnostics.push_back(
                        {base + error.path, error.code, error.message, error.severity});
            }
        }
    }
    result["recordDiagnostics"] = Json::array();
    for (const auto& [relative, errors] : session.record_diagnostics) {
        (void)relative;
        for (const auto& error : errors) {
            Json entry = Json::object();
            entry["path"] = error.path;
            entry["code"] = error.code;
            entry["message"] = error.message;
            entry["severity"] = error.severity;
            result["recordDiagnostics"].push_back(std::move(entry));
        }
    }
    return result;
}

Session& session_arg(napi_env env, napi_value value)
{
    napi_valuetype type;
    if (napi_typeof(env, value, &type) != napi_ok || type != napi_external)
        throw std::runtime_error("Expected native session handle.");
    Session* session = nullptr;
    if (napi_get_value_external(env, value, reinterpret_cast<void**>(&session)) != napi_ok ||
        !session || !session->project)
        throw std::runtime_error("Native Project session has been closed.");
    return *session;
}

std::string working_validation_json(ProjectSession& project, std::uint64_t revision)
{
    noveltea::authoring::ValidationWorkCounters counts;
    noveltea::authoring::ScopedValidationWork measure(counts);
    const auto validated = project.validate_working_project();
    if (static_cast<std::uint64_t>(revision) != project.working_revision())
        throw std::runtime_error("Working Project changed during native validation.");
    bool valid = validated.valid;
    bool entrypoint_configured = false;
    auto diagnostics = validated.diagnostics;
    // Compiler readiness belongs to validation, not mutable Project admission.
    // A Project without an entrypoint must remain editable in the editor.
    if (!validated.normalized_json.empty()) {
        const auto manifest = Json::parse(validated.normalized_json);
        entrypoint_configured =
            manifest.contains("entrypoint") && !manifest.at("entrypoint").is_null();
        if (valid && !entrypoint_configured) {
            noveltea::authoring::Diagnostic issue{
                "/entrypoint", "COMPILER_ENTRYPOINT_REQUIRED",
                "A Room, Scene, or Dialogue entrypoint is required for compiled gameplay."};
            issue.source_path = "project.yaml";
            diagnostics.push_back(std::move(issue));
            valid = false;
        }
    }
    Json result = Json::object();
    result["workingRevision"] = static_cast<std::uint64_t>(revision);
    counts.setSemanticWork(project.validation_work().rechecked_contributions,
                           project.validation_work().reference_indexed_records,
                           project.validation_work().localization_rebuilds);
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
    result["work"] = validation_work_json(counts);
#endif
    result["valid"] = valid;
    result["semanticValid"] = validated.valid;
    result["entrypointConfigured"] = entrypoint_configured;
    result["diagnostics"] =
        Json::parse(noveltea::authoring::validation_result_json(
                        noveltea::authoring::ValidationResult{valid, "", diagnostics}))
            .at("diagnostics");
    return result.to_string();
}

struct DetachedValidation {
    Session* live = nullptr;
    std::unique_ptr<ProjectSession> fork;
    std::uint64_t revision = 0;
    std::uint64_t command_generation = 0;
    napi_deferred deferred = nullptr;
    napi_async_work work = nullptr;
    napi_ref session_ref = nullptr;
    std::string result;
    std::string error;
    const char* error_code = nullptr;
};

napi_value detached_working_validation(napi_env env, napi_value handle, Session& session,
                                       std::uint64_t revision)
{
    auto fork = session.project->fork_working_validation();
    if (!fork)
        return js_string(env, working_validation_json(*session.project, revision));
    auto job = std::make_unique<DetachedValidation>();
    job->live = &session;
    job->fork = std::move(fork);
    job->revision = revision;
    job->command_generation = session.command_generation;
    napi_value promise = nullptr;
    auto cleanup = [&] {
        if (job->work)
            napi_delete_async_work(env, job->work);
        if (job->session_ref)
            napi_delete_reference(env, job->session_ref);
    };
    if (napi_create_promise(env, &job->deferred, &promise) != napi_ok ||
        napi_create_reference(env, handle, 1, &job->session_ref) != napi_ok ||
        napi_create_async_work(
            env, nullptr, js_string(env, "NovelTea semantic validation"),
            [](napi_env, void* opaque) {
                auto& task = *static_cast<DetachedValidation*>(opaque);
                try {
                    task.result = working_validation_json(*task.fork, task.revision);
                } catch (const noveltea::authoring::WorkingValidationSourceConflict& error) {
                    task.error_code = error.code;
                    task.error = error.what();
                } catch (const std::exception& error) {
                    task.error = error.what();
                } catch (...) {
                    task.error = "Unknown detached semantic validation failure.";
                }
            },
            [](napi_env env, napi_status status, void* opaque) {
                std::unique_ptr<DetachedValidation> task(static_cast<DetachedValidation*>(opaque));
                if (!env)
                    return;
                try {
                    if (status != napi_ok && task->error.empty())
                        task->error = "Detached semantic validation was cancelled.";
                    if (task->error.empty()) {
                        if (!task->live->project ||
                            task->live->command_generation != task->command_generation ||
                            !task->live->project->adopt_working_validation(*task->fork))
                            throw noveltea::authoring::WorkingValidationSourceConflict(
                                "Working Project changed during detached semantic validation.");
                        napi_resolve_deferred(env, task->deferred, js_string(env, task->result));
                    }
                } catch (const noveltea::authoring::WorkingValidationSourceConflict& error) {
                    task->error_code = error.code;
                    task->error = error.what();
                } catch (const std::exception& error) {
                    task->error = error.what();
                }
                if (!task->error.empty()) {
                    napi_value error = nullptr;
                    napi_create_error(env,
                                      task->error_code ? js_string(env, task->error_code) : nullptr,
                                      js_string(env, task->error), &error);
                    napi_reject_deferred(env, task->deferred, error);
                }
                napi_delete_reference(env, task->session_ref);
                napi_delete_async_work(env, task->work);
            },
            job.get(), &job->work) != napi_ok ||
        napi_queue_async_work(env, job->work) != napi_ok) {
        cleanup();
        throw std::runtime_error("Cannot schedule detached semantic validation.");
    }
    job.release();
    return promise;
}

napi_value call(napi_env env, napi_callback_info info)
{
    void* callback_data = nullptr;
    napi_value argv[9]{};
    std::size_t argc = 9;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, &callback_data) != napi_ok)
        return nullptr;
    const std::string name(static_cast<const char*>(callback_data));
    // Opt-in per-call counters remain outside the strict editor IPC DTO.
    // The worker is serialized, so this thread-local measurement covers the
    // native mutation, snapshot assembly and addon JSON publication together.
    noveltea::authoring::ValidationWorkCounters work;
    const bool profile = std::getenv("NOVELTEA_AUTHORING_PROFILE") != nullptr;
    std::optional<noveltea::authoring::ScopedValidationWork> measure;
    if (profile)
        measure.emplace(work);
    struct ProfileReport {
        bool enabled;
        const std::string& operation;
        const noveltea::authoring::ValidationWorkCounters& counters;
        ~ProfileReport() noexcept
        {
            if (!enabled)
                return;
            try {
                std::fprintf(stderr, "[native-authoring-work] %s %s\n", operation.c_str(),
                             validation_work_json(counters, true).to_string().c_str());
            } catch (...) {
                // Instrumentation must not change a successful native command.
            }
        }
    } report{profile, name, work};
    try {
        if (name == "sourceRevision") {
            if (argc != 1)
                throw std::runtime_error("sourceRevision requires a byte Buffer.");
            bool is_buffer = false;
            void* data = nullptr;
            std::size_t size = 0;
            if (napi_is_buffer(env, argv[0], &is_buffer) != napi_ok || !is_buffer ||
                napi_get_buffer_info(env, argv[0], &data, &size) != napi_ok)
                throw std::runtime_error("Expected a source byte Buffer.");
            return js_string(env, noveltea::authoring::exact_source_revision(
                                      std::string_view(static_cast<const char*>(data), size)));
        }
        if (name == "exchangeWorkingSource") {
            if (argc != 3)
                throw std::runtime_error("Working-source exchange requires three paths.");
            return js_string(env, exchange_working_source(string_arg(env, argv[0]),
                                                          string_arg(env, argv[1]),
                                                          string_arg(env, argv[2])));
        }
        if (name == "open") {
            if (argc != 1)
                throw std::runtime_error("open requires one canonical Project root.");
            std::string error;
            auto project = ProjectSession::open_editor(string_arg(env, argv[0]), error);
            if (!project)
                throw std::runtime_error("Native Project open failed: " + error);
            project->enable_editor_source_observation();
            auto handle = std::make_unique<Session>();
            handle->project = std::move(project);
            handle->root = std::filesystem::canonical(string_arg(env, argv[0]));
            napi_value value = nullptr;
            const auto status = napi_create_external(
                env, handle.get(),
                [](napi_env, void* data, void*) { delete static_cast<Session*>(data); }, nullptr,
                &value);
            if (status != napi_ok)
                throw std::runtime_error("Cannot allocate native session handle.");
            handle.release();
            return value;
        }
        if (argc < 1)
            throw std::runtime_error("Native session handle required.");
        auto& session = session_arg(env, argv[0]);
        // Read-only polling and inspection of physical evidence do not
        // advance the command lane. A same-revision mutable operation must
        // not be overwritten by a detached cache publication.
        if (name != "validateWorkingDetached" && name != "snapshot" && name != "observe" &&
            name != "hint" && name != "coverageLost")
            ++session.command_generation;
        if (name == "close") {
            session.project.reset();
            napi_value value = nullptr;
            napi_get_undefined(env, &value);
            return value;
        }
        if (name == "snapshot") {
            if (argc != 1)
                throw std::runtime_error("snapshot takes only the session handle.");
            Json result = project_snapshot_json(*session.project);
            result["inventory"] = Json::array();
            for (const auto& file : session.project->file_inventory())
                if (file.kind == noveltea::authoring::ProjectFileKind::TrackedSource)
                    result["inventory"].push_back(file.path);
            return js_string(env, result.to_string());
        }
        if (name == "validateWorking" || name == "validateWorkingDetached") {
            if (argc != 2)
                throw std::runtime_error("Working validation requires a working revision.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0 ||
                static_cast<std::uint64_t>(revision) != session.project->working_revision())
                throw std::runtime_error("Stale native working validation revision.");
            if (name == "validateWorkingDetached")
                return detached_working_validation(env, argv[0], session,
                                                   static_cast<std::uint64_t>(revision));
            return js_string(env, working_validation_json(*session.project,
                                                          static_cast<std::uint64_t>(revision)));
        }
        if (name == "workingValidationGeneration" || name == "locateWorkingDiagnostics") {
            if (argc != (name == "workingValidationGeneration" ? 3 : 4))
                throw std::runtime_error("Invalid working validation operation arguments.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid working validation revision.");
            if (name == "workingValidationGeneration") {
                napi_valuetype type;
                if (napi_typeof(env, argv[2], &type) != napi_ok ||
                    (type != napi_null && type != napi_string))
                    throw std::runtime_error("Invalid acknowledged working generation.");
                const auto base = type == napi_string
                                      ? std::optional<std::string>(string_arg(env, argv[2]))
                                      : std::nullopt;
                if (base && base->empty())
                    throw std::runtime_error("Invalid acknowledged working generation.");
                const auto offer = session.project->working_validation_generation(
                    static_cast<std::uint64_t>(revision),
                    base ? std::optional<std::string_view>(*base) : std::nullopt);
                napi_value reply, array_buffer, payload;
                void* storage = nullptr;
                if (napi_create_object(env, &reply) != napi_ok ||
                    napi_create_arraybuffer(env, offer.payload.size(), &storage, &array_buffer) !=
                        napi_ok ||
                    napi_create_typedarray(env, napi_uint8_array, offer.payload.size(),
                                           array_buffer, 0, &payload) != napi_ok)
                    throw std::runtime_error("Cannot allocate native generation payload.");
                std::memcpy(storage, offer.payload.data(), offer.payload.size());
                if (napi_set_named_property(env, reply, "metadata",
                                            js_string(env, offer.metadata)) != napi_ok ||
                    napi_set_named_property(env, reply, "payload", payload) != napi_ok)
                    throw std::runtime_error("Cannot return native generation payload.");
                return reply;
            }
            const auto projection_id = string_arg(env, argv[2]);
            const auto input = Json::parse(string_arg(env, argv[3]));
            if (!input.is_array())
                throw std::runtime_error("Working diagnostic locations require an array.");
            std::vector<noveltea::authoring::Diagnostic> diagnostics;
            for (const auto& item : input.array_range()) {
                noveltea::authoring::Diagnostic diagnostic{
                    item.at("path").as<std::string>(), item.at("code").as<std::string>(),
                    item.at("message").as<std::string>(), item.at("severity").as<std::string>()};
                if (item.contains("sourcePath"))
                    diagnostic.source_path = item.at("sourcePath").as<std::string>();
                if (item.contains("line"))
                    diagnostic.line = item.at("line").as<std::size_t>();
                if (item.contains("column"))
                    diagnostic.column = item.at("column").as<std::size_t>();
                diagnostics.push_back(std::move(diagnostic));
            }
            const auto located = session.project->locate_working_diagnostics(
                static_cast<std::uint64_t>(revision), projection_id, std::move(diagnostics));
            return js_string(
                env, Json::parse(noveltea::authoring::validation_result_json({true, "", located}))
                         .at("diagnostics")
                         .to_string());
        }
        if (name == "validateClean") {
            if (argc != 1)
                throw std::runtime_error("Clean validation takes only the session handle.");
            noveltea::authoring::ValidationWorkCounters counts;
            noveltea::authoring::ScopedValidationWork measure(counts);
            const auto validated = session.project->validate_clean_project();
            Json result = Json::object();
            result["valid"] = validated.snapshot.valid;
            result["cacheHit"] = validated.cache_hit;
            result["diagnostics"] =
                Json::parse(noveltea::authoring::validation_result_json(
                                noveltea::authoring::ValidationResult{
                                    validated.snapshot.valid, "", validated.snapshot.diagnostics}))
                    .at("diagnostics");
            const auto work = session.project->validation_work();
            counts.setSemanticWork(work.rechecked_contributions, work.reference_indexed_records,
                                   work.localization_rebuilds);
            result["work"] = Json::object();
#if NOVELTEA_ENABLE_VALIDATION_COUNTERS
            result["work"]["endToEnd"] = validation_work_json(counts);
#endif
            result["work"]["recheckedRecords"] = work.rechecked_records;
            result["work"]["retainedRecords"] = work.retained_records;
            result["work"]["recheckedContributions"] = work.rechecked_contributions;
            result["work"]["retainedContributions"] = work.retained_contributions;
            return js_string(env, result.to_string());
        }
        if (name == "inspect") {
            if (argc != 2)
                throw std::runtime_error("inspect requires a Project record owner.");
            const auto inspected = session.project->inspect_record(string_arg(env, argv[1]));
            return js_string(env, result_string(*session.project, inspected));
        }
        if (name == "reconcile") {
            if (argc != 2)
                throw std::runtime_error("reconcile requires a Project owner.");
            const auto reconciled = session.project->reconcile_owner(string_arg(env, argv[1]));
            return js_string(env, result_string(*session.project, reconciled));
        }
        if (name == "recoverOwner") {
            if (argc != 6)
                throw std::runtime_error("Dirty owner recovery requires revision, owner, source "
                                         "revision, base and local "
                                         "values.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid dirty owner recovery revision.");
            const auto recovered = session.project->recover_owner(
                static_cast<std::uint64_t>(revision), string_arg(env, argv[2]),
                string_arg(env, argv[3]), string_arg(env, argv[4]), string_arg(env, argv[5]));
            return js_string(env, result_string(*session.project, recovered));
        }
        if (name == "useDisk") {
            if (argc < 3 || argc > 5)
                throw std::runtime_error("useDisk requires working revision and owner.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid working revision.");
            std::vector<std::string> paths;
            if (argc >= 4) {
                const auto selection = Json::parse(string_arg(env, argv[3]));
                if (!selection.is_array() || selection.size() > 256)
                    throw std::runtime_error("Invalid logical Use Disk paths.");
                for (const auto& path : selection.array_range())
                    paths.push_back(path.as<std::string>());
            }
            const auto resolved = session.project->use_disk(static_cast<std::uint64_t>(revision),
                                                            string_arg(env, argv[2]), paths);
            return js_string(env, result_string(*session.project, resolved));
        }
        if (name == "restoreConflicts") {
            if (argc != 3)
                throw std::runtime_error("Conflict restoration requires revision and paths.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid conflict restoration revision.");
            const auto source = Json::parse(string_arg(env, argv[2]));
            if (!source.is_object() || source.size() > 256)
                throw std::runtime_error("Invalid conflict restoration owners.");
            std::map<std::string, std::vector<std::string>> conflicts;
            for (const auto& owner : source.object_range()) {
                if (!owner.value().is_array() || owner.value().size() > 256)
                    throw std::runtime_error("Invalid conflict restoration paths.");
                for (const auto& path : owner.value().array_range())
                    conflicts[owner.key()].push_back(path.as<std::string>());
            }
            const auto restored =
                session.project->restore_conflicts(static_cast<std::uint64_t>(revision), conflicts);
            return js_string(env, result_string(*session.project, restored));
        }
        if (name == "useDiskOwners") {
            if (argc != 3)
                throw std::runtime_error("Use Disk owners requires revision and paths.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid Use Disk owners revision.");
            const auto source = Json::parse(string_arg(env, argv[2]));
            if (!source.is_object() || source.empty() || source.size() > 256)
                throw std::runtime_error("Invalid Use Disk owner selection.");
            std::map<std::string, std::vector<std::string>> paths;
            for (const auto& owner : source.object_range()) {
                if (!owner.value().is_array() || owner.value().size() > 256)
                    throw std::runtime_error("Invalid Use Disk owner paths.");
                for (const auto& path : owner.value().array_range())
                    paths[owner.key()].push_back(path.as<std::string>());
            }
            const auto result =
                session.project->use_disk_owners(static_cast<std::uint64_t>(revision), paths);
            return js_string(env, result_string(*session.project, result));
        }
        if (name == "mutateSourceDirectory") {
            if (argc != 5)
                throw std::runtime_error(
                    "Native source folder operation requires revision, kind and paths.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid native source folder revision.");
            const auto result = session.project->mutate_source_directory(
                revision, string_arg(env, argv[2]), string_arg(env, argv[3]),
                string_arg(env, argv[4]));
            return js_string(env, result_string(*session.project, result));
        }
        if (name == "saveOwners") {
            if (argc < 5 || argc > 9)
                throw std::runtime_error("saveOwners needs revision, owners, keepMine, comments.");
            std::int64_t revision = -1;
            bool keep_mine = false;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0 ||
                napi_get_value_bool(env, argv[3], &keep_mine) != napi_ok)
                throw std::runtime_error("Invalid scoped Save revision or conflict decision.");
            const auto owners = Json::parse(string_arg(env, argv[2]));
            if (!owners.is_array() || owners.size() > 2100)
                throw std::runtime_error("Invalid native Save owner list.");
            std::vector<std::string> selected;
            for (const auto& owner : owners.array_range())
                selected.push_back(owner.as<std::string>());
            const auto choice = string_arg(env, argv[4]);
            const auto decision =
                choice == "keep"      ? noveltea::authoring::TransactionDecision::KeepComments
                : choice == "remove"  ? noveltea::authoring::TransactionDecision::RemoveComments
                : choice == "cancel"  ? noveltea::authoring::TransactionDecision::Cancel
                : choice == "perEdit" ? noveltea::authoring::TransactionDecision::UseEditDecisions
                                      : throw std::runtime_error("Invalid comment decision.");
            std::map<std::string, std::vector<std::string>> paths;
            if (argc >= 6) {
                const auto logical = Json::parse(string_arg(env, argv[5]));
                if (!logical.is_object() || logical.size() > 2100)
                    throw std::runtime_error("Invalid logical Save selections.");
                for (const auto& item : logical.object_range()) {
                    if (!item.value().is_array() || item.value().size() > 256)
                        throw std::runtime_error("Invalid logical Save paths.");
                    for (const auto& value : item.value().array_range())
                        paths[item.key()].push_back(value.as<std::string>());
                }
            }
            std::vector<std::string> text_paths;
            if (argc >= 7) {
                const auto text = Json::parse(string_arg(env, argv[6]));
                if (!text.is_array() || text.size() > 128)
                    throw std::runtime_error("Invalid native mixed Save text source list.");
                for (const auto& path : text.array_range())
                    text_paths.push_back(path.as<std::string>());
            }
            std::optional<noveltea::authoring::ProjectAssetTransition> assets;
            if (argc >= 8 && !string_arg(env, argv[7]).empty()) {
                const auto value = Json::parse(string_arg(env, argv[7]));
                if (!value.is_object() || !value.contains("kind") || !value.at("kind").is_string())
                    throw std::runtime_error("Invalid native Asset transition.");
                noveltea::authoring::ProjectAssetTransition selected_assets;
                const auto kind = value.at("kind").as<std::string>();
                if (kind == "trash" && value.size() == 2 &&
                    value.contains("projectRelativePaths") &&
                    value.at("projectRelativePaths").is_array()) {
                    selected_assets.kind = noveltea::authoring::ProjectAssetTransition::Kind::Trash;
                    for (const auto& path : value.at("projectRelativePaths").array_range())
                        selected_assets.paths.push_back(path.as<std::string>());
                } else if (kind == "restore" && value.size() == 2 && value.contains("moves") &&
                           value.at("moves").is_array()) {
                    selected_assets.kind =
                        noveltea::authoring::ProjectAssetTransition::Kind::Restore;
                    for (const auto& move : value.at("moves").array_range()) {
                        if (!move.is_object() || move.size() != 2 ||
                            !move.contains("projectRelativePath") ||
                            !move.contains("trashRelativePath"))
                            throw std::runtime_error("Invalid native Asset restoration entry.");
                        selected_assets.moves.emplace_back(
                            move.at("projectRelativePath").as<std::string>(),
                            move.at("trashRelativePath").as<std::string>());
                    }
                } else if (kind == "move" && value.size() == 2 && value.contains("moves") &&
                           value.at("moves").is_array()) {
                    selected_assets.kind = noveltea::authoring::ProjectAssetTransition::Kind::Move;
                    for (const auto& move : value.at("moves").array_range()) {
                        if (!move.is_object() || move.size() != 2 || !move.contains("fromPath") ||
                            !move.contains("toPath"))
                            throw std::runtime_error("Invalid native Asset move entry.");
                        selected_assets.moves.emplace_back(move.at("fromPath").as<std::string>(),
                                                           move.at("toPath").as<std::string>());
                    }
                } else if (kind == "publish" && value.size() == 2 && value.contains("files") &&
                           value.at("files").is_array()) {
                    selected_assets.kind =
                        noveltea::authoring::ProjectAssetTransition::Kind::Publish;
                    for (const auto& file : value.at("files").array_range()) {
                        if (!file.is_object() || file.size() != 3 ||
                            !file.contains("projectRelativePath") ||
                            !file.contains("stagedRelativePath") ||
                            !file.contains("sourceRevision"))
                            throw std::runtime_error("Invalid native Asset publication entry.");
                        selected_assets.publications.push_back(
                            {file.at("projectRelativePath").as<std::string>(),
                             file.at("stagedRelativePath").as<std::string>(),
                             file.at("sourceRevision").as<std::string>()});
                    }
                } else if (kind == "source-files" && value.size() == 2 && value.contains("files") &&
                           value.at("files").is_array() && value.at("files").size() <= 256) {
                    selected_assets.kind =
                        noveltea::authoring::ProjectAssetTransition::Kind::SourceFiles;
                    for (const auto& file : value.at("files").array_range()) {
                        if (!file.is_object() || file.size() != 3 || !file.contains("path") ||
                            !file.contains("expectedRevision") || !file.contains("contents") ||
                            !file.at("path").is_string() ||
                            !file.at("expectedRevision").is_string() ||
                            (!file.at("contents").is_null() && !file.at("contents").is_string()))
                            throw std::runtime_error(
                                "Invalid native source file transaction entry.");
                        std::optional<std::string> contents;
                        if (!file.at("contents").is_null())
                            contents = file.at("contents").as<std::string>();
                        selected_assets.source_files.push_back(
                            {file.at("path").as<std::string>(),
                             file.at("expectedRevision").as<std::string>(), std::move(contents)});
                    }
                } else
                    throw std::runtime_error("Unsupported native Asset transition.");
                assets = std::move(selected_assets);
            }
            const auto intent =
                argc == 9 && string_arg(env, argv[8]) == "explicit-single-file"
                    ? noveltea::authoring::ProjectSession::SaveIntent::ExplicitSingleFile
                    : noveltea::authoring::ProjectSession::SaveIntent::Journaled;
            if (argc == 9 && string_arg(env, argv[8]) != "explicit-single-file" &&
                string_arg(env, argv[8]) != "journaled")
                throw std::runtime_error("Invalid native Save intent.");
            const auto saved = session.project->save_owners(static_cast<std::uint64_t>(revision),
                                                            selected, keep_mine, decision, paths,
                                                            text_paths, assets, intent);
            auto response = result_json(*session.project, saved);
            if (saved.accepted && !text_paths.empty()) {
                response["textSourceDiskRevisions"] = Json::object();
                for (const auto& path : text_paths)
                    response["textSourceDiskRevisions"][path] =
                        session.project->text_source_disk_revisions().at(path);
            }
            return js_string(env, serialize_result_json(std::move(response)));
        }
        if (name == "resolveSaveUnits") {
            if (argc != 3)
                throw std::runtime_error("Save unit resolution requires revision and unit ids.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0 ||
                static_cast<std::uint64_t>(revision) != session.project->working_revision())
                throw std::runtime_error("Stale native Save unit resolution revision.");
            const auto units = Json::parse(string_arg(env, argv[2]));
            if (!units.is_array() || units.size() > 2100)
                throw std::runtime_error("Invalid native Save unit list.");
            std::vector<std::string> ids;
            for (const auto& unit : units.array_range())
                ids.push_back(unit.as<std::string>());
            const auto paths = session.project->resolve_save_units(ids);
            Json result = Json::object();
            result["kind"] = "save-unit-paths";
            result["pathsByOwner"] = Json::object();
            for (const auto& [owner, fields] : paths) {
                result["pathsByOwner"][owner] = Json::array();
                for (const auto& field : fields)
                    result["pathsByOwner"][owner].push_back(field);
            }
            return js_string(env, serialize_result_json(std::move(result)));
        }
        if (name == "observe") {
            if (argc != 1)
                throw std::runtime_error("observe takes only the session handle.");
            return js_string(
                env,
                observation_json(session, session.project->observe_editor_sources()).to_string());
        }
        if (name == "coverageLost") {
            session.project->source_watch_coverage_lost();
            napi_value value = nullptr;
            napi_get_undefined(env, &value);
            return value;
        }
        if (name == "hint") {
            if (argc != 2)
                throw std::runtime_error("hint requires a Project-relative source path.");
            session.project->source_watch_hint(string_arg(env, argv[1]));
            napi_value value = nullptr;
            napi_get_undefined(env, &value);
            return value;
        }
        if (name == "materialCompilerRequest") {
            if (argc != 2)
                throw std::runtime_error("Material compiler request requires a Material ID.");
            const auto request =
                session.project->material_compiler_request(string_arg(env, argv[1]));
            return js_string(env, request ? *request : "null");
        }
        if (name == "shaderSourceOverlays") {
            if (argc != 1)
                throw std::runtime_error("Shader overlays require only the session handle.");
            Json overlays = Json::object();
            for (const auto& [path, content] : session.project->shader_source_overlays())
                overlays[path] = content;
            return js_string(env, overlays.to_string());
        }
        if (name == "textSourceOverlays") {
            if (argc != 1)
                throw std::runtime_error("Text overlays require only the session handle.");
            Json overlays = Json::object();
            for (const auto& [path, content] : session.project->text_source_overlays())
                overlays[path] = content;
            return js_string(env, overlays.to_string());
        }
        if (name == "sourceAnalyses") {
            if (argc != 1)
                throw std::runtime_error("Source analyses require only the session handle.");
            Json sources = Json::object();
            for (const auto& [path, analysis] : session.project->source_analyses()) {
                Json entry = Json::object();
                entry["sourceRevision"] = analysis.source_revision;
                entry["complete"] = analysis.complete;
                entry["messages"] = Json::array();
                for (const auto& message : analysis.messages) {
                    Json item = Json::object();
                    item["kind"] = message.kind;
                    item["source"] = message.source;
                    item["sourcePath"] = message.source_path;
                    item["sourceRevision"] = message.source_revision;
                    item["line"] = message.line;
                    item["column"] = message.column;
                    item["cases"] = Json::object();
                    for (const auto& [branch, value] : message.cases)
                        item["cases"][branch] = value;
                    if (message.context)
                        item["context"] = *message.context;
                    if (message.translator_note)
                        item["translatorNote"] = *message.translator_note;
                    item["hasRuntimeArguments"] = message.has_runtime_arguments;
                    item["luaCall"] = message.lua_call;
                    item["callStartUtf16"] = message.call_start_utf16;
                    item["callEndUtf16"] = message.call_end_utf16;
                    item["memberStartUtf16"] = message.member_start_utf16;
                    item["memberEndUtf16"] = message.member_end_utf16;
                    const auto optional_offset = [&](std::string_view key,
                                                     const std::optional<std::size_t>& value) {
                        if (value)
                            item[std::string(key)] = *value;
                    };
                    optional_offset("sourceStartUtf16", message.source_start_utf16);
                    optional_offset("sourceEndUtf16", message.source_end_utf16);
                    optional_offset("selectorStartUtf16", message.selector_start_utf16);
                    optional_offset("selectorEndUtf16", message.selector_end_utf16);
                    optional_offset("casesStartUtf16", message.cases_start_utf16);
                    optional_offset("casesEndUtf16", message.cases_end_utf16);
                    optional_offset("runtimeArgsStartUtf16", message.runtime_args_start_utf16);
                    optional_offset("runtimeArgsEndUtf16", message.runtime_args_end_utf16);
                    optional_offset("metadataStartUtf16", message.metadata_start_utf16);
                    optional_offset("metadataEndUtf16", message.metadata_end_utf16);
                    if (message.runtime_argument_names) {
                        item["runtimeArgumentNames"] = Json::array();
                        for (const auto& name : *message.runtime_argument_names)
                            item["runtimeArgumentNames"].push_back(name);
                    }
                    entry["messages"].push_back(std::move(item));
                }
                entry["references"] = Json::array();
                for (const auto& reference : analysis.references) {
                    Json item = Json::object();
                    item["kind"] = reference.kind;
                    item["target"] = reference.target;
                    item["line"] = reference.line;
                    item["column"] = reference.column;
                    entry["references"].push_back(std::move(item));
                }
                entry["cursors"] = Json::array();
                for (const auto& cursor : analysis.cursors) {
                    Json item = Json::object();
                    item["name"] = cursor.name;
                    item["line"] = cursor.line;
                    item["column"] = cursor.column;
                    entry["cursors"].push_back(std::move(item));
                }
                entry["diagnostics"] =
                    Json::parse(
                        noveltea::authoring::validation_result_json(
                            noveltea::authoring::ValidationResult{false, "", analysis.diagnostics}))
                        .at("diagnostics");
                sources[path] = std::move(entry);
            }
            return js_string(env, sources.to_string());
        }
        if (name == "speechText") {
            std::int64_t revision = -1;
            if (argc != 7 || napi_get_value_int64(env, argv[1], &revision) != napi_ok ||
                revision < 0)
                throw std::runtime_error("Invalid speech text operation arguments.");
            return js_string(env,
                             session.project->speech_text(
                                 static_cast<std::uint64_t>(revision), string_arg(env, argv[2]),
                                 string_arg(env, argv[3]), string_arg(env, argv[4]),
                                 string_arg(env, argv[5]), string_arg(env, argv[6])));
        }
        if (name == "semanticGraph") {
            if (argc != 2 && argc != 3)
                throw std::runtime_error("Native semantic graph requires a working revision.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid native semantic graph revision.");
            std::optional<std::uint64_t> known_generation;
            if (argc == 3) {
                std::int64_t generation = -1;
                if (napi_get_value_int64(env, argv[2], &generation) != napi_ok || generation < 0)
                    throw std::runtime_error("Invalid native semantic graph generation.");
                known_generation = static_cast<std::uint64_t>(generation);
            }
            const auto started = std::chrono::steady_clock::now();
            const auto graph = session.project->semantic_graph(static_cast<std::uint64_t>(revision),
                                                               known_generation);
            const auto query_finished = std::chrono::steady_clock::now();
            const auto result = js_string(env, graph);
            if (profile) {
                const auto finished = std::chrono::steady_clock::now();
                const auto micros = [](auto duration) {
                    return std::chrono::duration<double, std::micro>(duration).count();
                };
                std::fprintf(stderr,
                             "[native-authoring-graph-query] {\"revision\":%lld,"
                             "\"knownGeneration\":%s,\"bytes\":%zu,"
                             "\"nativeMicros\":%.3f,\"addonStringMicros\":%.3f}\n",
                             static_cast<long long>(revision), known_generation ? "true" : "false",
                             graph.size(), micros(query_finished - started),
                             micros(finished - query_finished));
            }
            return result;
        }
        if (name == "prepareFocusedWorking") {
            if (argc != 3)
                throw std::runtime_error("Focused preparation requires revision and request.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid focused working revision.");
            const auto request = Json::parse(string_arg(env, argv[2]));
            const auto subject = request.at("subject").as<std::string>();
            const auto id = request.at("recordId").as<std::string>();
            const auto locale = request.at("locale").as<std::string>();
            if ((subject != "stage" && subject != "composition" && subject != "room" &&
                 subject != "layout" && subject != "text-style" && subject != "model" &&
                 subject != "material" && subject != "character" && subject != "dialogue-speech") ||
                id.empty() || id.size() > 256 || locale.size() > 256)
                throw std::runtime_error("Invalid focused working subject, ID or locale.");
            std::set<std::string> input_owners;
            if (subject == "composition") {
                const auto& inputs = request.at("previewInputs").at("testInputs");
                for (const auto& input : inputs.object_range()) {
                    const auto& value = input.value();
                    if (!value.is_object())
                        continue;
                    // Text Style choices are closed by the Composition's own
                    // declared domain. They are typed values, not extra asset
                    // roots, and the entire allowed domain is already pinned.
                    if (value.contains("kind") && value.at("kind") == "text-style")
                        continue;
                    const auto& ref = value.at("$ref");
                    input_owners.insert(ref.at("collection").as<std::string>() + "/" +
                                        ref.at("id").as<std::string>());
                }
            }
            const auto& preview_inputs = request.at("previewInputs");
            if ((subject == "model" || subject == "character") &&
                preview_inputs.contains("externalVrma"))
                input_owners.insert(
                    "assets/" + preview_inputs.at("externalVrma").at("assetId").as<std::string>());
            if (subject == "stage" && preview_inputs.contains("roomContext"))
                input_owners.insert("rooms/" +
                                    preview_inputs.at("roomContext").at("room").as<std::string>());
            if (subject == "stage" && preview_inputs.contains("hotspotFocus")) {
                // Draft-only mask and Material dependencies must be admitted
                // through the same graph closure as saved Stage dependencies.
                const auto collect = [&](auto&& self, const Json& value) -> void {
                    if (value.is_object()) {
                        if (value.contains("$ref")) {
                            const auto& ref = value.at("$ref");
                            const auto family = ref.at("collection").as<std::string>();
                            if (family != "assets" && family != "materials")
                                throw std::runtime_error("Invalid Stage Focus resource reference.");
                            input_owners.insert(family + "/" + ref.at("id").as<std::string>());
                        } else {
                            for (const auto& entry : value.object_range())
                                self(self, entry.value());
                        }
                    } else if (value.is_array()) {
                        for (const auto& entry : value.array_range())
                            self(self, entry);
                    }
                };
                for (const auto& region :
                     preview_inputs.at("hotspotFocus").at("regions").array_range()) {
                    if (region.contains("alphaMask"))
                        collect(collect, region.at("alphaMask"));
                    if (region.contains("highlight"))
                        collect(collect, region.at("highlight"));
                }
            }
            const auto sample_text =
                subject == "text-style" && preview_inputs.contains("sampleText")
                    ? preview_inputs.at("sampleText").as<std::string>()
                    : std::string{};
            const auto prepared = session.project->prepare_focused_working(
                static_cast<std::uint64_t>(revision), subject, id, locale, input_owners, true,
                sample_text,
                subject == "dialogue-speech" ? preview_inputs.at("lineId").as<std::string>()
                                             : std::string{});
            Json result = Json::object();
            result["accepted"] = prepared.accepted;
            result["error"] = prepared.error;
            result["workingRevision"] = prepared.working_revision;
            result["graphGeneration"] =
                prepared.graph_generation ? Json(*prepared.graph_generation) : Json::null();
            result["owners"] = Json::array();
            for (const auto& owner : prepared.owners)
                result["owners"].push_back(owner);
            result["project"] =
                prepared.accepted ? Json::parse(prepared.project_json) : Json::null();
            result["locale"] = prepared.locale;
            const auto as_object = [](const auto& entries) {
                Json object = Json::object();
                for (const auto& [path, value] : entries)
                    object[path] = value;
                return object;
            };
            result["sourceRevisions"] = as_object(prepared.source_revisions);
            result["textOverlays"] = as_object(prepared.text_overlays);
            result["shaderOverlays"] = as_object(prepared.shader_overlays);
            result["localizedAssets"] = as_object(prepared.localized_assets);
            if (prepared.inline_stage_origin) {
                Json origin = Json::object();
                origin["room"] = prepared.inline_stage_origin->room;
                origin["local"] = prepared.inline_stage_origin->local;
                result["inlineStageOrigin"] = std::move(origin);
            }
            result["diagnostics"] =
                Json::parse(
                    noveltea::authoring::validation_result_json(
                        noveltea::authoring::ValidationResult{false, "", prepared.diagnostics}))
                    .at("diagnostics");
            // Physical revisions alone do not identify unsaved normalized records or overlays.
            result["sourceRevision"] =
                prepared.accepted
                    ? Json(noveltea::authoring::exact_source_revision(result.to_string()))
                    : Json::null();
            return js_string(env, result.to_string());
        }
        if (name == "prepareWorking" || name == "prepareCompleteWorking") {
            if (argc != 3 && argc != 4)
                throw std::runtime_error("Working preparation requires revision and Test ID.");
            bool editor_projection = false;
            if (argc == 4 && napi_get_value_bool(env, argv[3], &editor_projection) != napi_ok)
                throw std::runtime_error("Invalid editor projection selection.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid working preparation revision.");
            const auto test_id = string_arg(env, argv[2]);
            if (test_id.size() > 256)
                throw std::runtime_error("Invalid authored Test ID.");
            const auto prepared = name == "prepareCompleteWorking"
                                      ? session.project->prepare_complete_working(
                                            static_cast<std::uint64_t>(revision), test_id, false,
                                            false, editor_projection)
                                      : session.project->prepare_working(
                                            static_cast<std::uint64_t>(revision), test_id);
            Json result = Json::object();
            result["accepted"] = prepared.accepted;
            result["error"] = prepared.error;
            result["workingRevision"] = prepared.working_revision;
            result["project"] =
                prepared.accepted ? Json::parse(prepared.project_json) : Json::null();
            result["recordOverrides"] =
                prepared.accepted ? Json::parse(prepared.record_overrides_json) : Json::object();
            if (name == "prepareCompleteWorking")
                result["completeProject"] =
                    prepared.accepted ? Json::parse(prepared.complete_project_json) : Json::null();
            if (name == "prepareCompleteWorking" && prepared.accepted) {
                result["referencedAssetIds"] = Json::array();
                if (!prepared.referenced_asset_ids)
                    throw std::runtime_error("Complete Project omitted native runtime references.");
                for (const auto& asset : *prepared.referenced_asset_ids)
                    result["referencedAssetIds"].push_back(asset);
            }
            result["sourceRevisions"] = Json::object();
            for (const auto& [path, value] : prepared.source_revisions)
                result["sourceRevisions"][path] = value;
            result["textOverlays"] = Json::object();
            for (const auto& [path, content] : prepared.text_overlays)
                result["textOverlays"][path] = content;
            result["shaderOverlays"] = Json::object();
            for (const auto& [path, content] : prepared.shader_overlays)
                result["shaderOverlays"][path] = content;
            result["diagnostics"] =
                Json::parse(
                    noveltea::authoring::validation_result_json(
                        noveltea::authoring::ValidationResult{false, "", prepared.diagnostics}))
                    .at("diagnostics");
            return js_string(env, result.to_string());
        }
        if (name == "stageTextSource" || name == "recoverDeletedTextSource") {
            if (argc != 4 && argc != 5)
                throw std::runtime_error("Text source operation requires revision, path and body.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid text source revision.");
            const auto path = string_arg(env, argv[2]);
            const auto content = string_arg(env, argv[3]);
            if (content.size() > 4 * 1024 * 1024)
                throw std::runtime_error("Text source overlay exceeds 4 MiB.");
            auto result = result_json(*session.project,
                                      session.project->stage_text_source(
                                          static_cast<std::uint64_t>(revision), path, content,
                                          argc == 5 ? string_arg(env, argv[4]) : "",
                                          name == "recoverDeletedTextSource"));
            if (result.at("accepted") == true) {
                result["textSourceStaged"] = session.project->text_source_overlays().contains(path);
                result["textSourceDiskRevision"] =
                    session.project->text_source_disk_revisions().at(path);
            }
            return js_string(env, serialize_result_json(std::move(result)));
        }
        if (name == "saveTextSources") {
            if (argc != 4)
                throw std::runtime_error(
                    "Native text Save needs revision, source paths and exact disk preconditions.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid native text Save revision.");
            const auto paths = Json::parse(string_arg(env, argv[2]));
            if (!paths.is_array() || paths.empty() || paths.size() > 128)
                throw std::runtime_error("Invalid native text Save source selection.");
            std::vector<std::string> selected;
            for (const auto& path : paths.array_range())
                selected.push_back(path.as<std::string>());
            const auto preconditions = Json::parse(string_arg(env, argv[3]));
            if (!preconditions.is_object() || preconditions.size() > 128)
                throw std::runtime_error("Invalid native text Save disk preconditions.");
            std::map<std::string, std::string> revisions;
            for (const auto& item : preconditions.object_range())
                revisions[item.key()] = item.value().as<std::string>();
            auto response = session.project->save_text_sources(static_cast<std::uint64_t>(revision),
                                                               selected, revisions);
            auto result = result_json(*session.project, response);
            if (response.accepted) {
                Json revisions = Json::object();
                for (const auto& path : selected)
                    revisions[path] = session.project->text_source_disk_revisions().at(path);
                result["textSourceDiskRevisions"] = std::move(revisions);
            }
            return js_string(env, serialize_result_json(std::move(result)));
        }
        if (name == "stageShaderSource" || name == "publishMaterialCompilerResult") {
            if (argc != 4)
                throw std::runtime_error(
                    "Shader source operation requires revision, owner and body.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid shader authoring revision.");
            const auto owner = string_arg(env, argv[2]);
            const auto content = string_arg(env, argv[3]);
            if (content.size() > 16 * 1024 * 1024)
                throw std::runtime_error("Shader authoring payload exceeds 16 MiB.");
            const auto updated = name == "stageShaderSource"
                                     ? session.project->stage_shader_source(
                                           static_cast<std::uint64_t>(revision), owner, content)
                                     : session.project->publish_material_compiler_result(
                                           static_cast<std::uint64_t>(revision), owner, content);
            return js_string(env, result_string(*session.project, updated));
        }
        if (name == "save") {
            if (argc != 2)
                throw std::runtime_error("save requires a disk source revision.");
            return js_string(env, result_string(*session.project,
                                                session.project->save(string_arg(env, argv[1]))));
        }
        if (name == "patch") {
            if (argc < 3 || argc > 6)
                throw std::runtime_error("patch requires working revision and operations JSON.");
            std::int64_t revision = -1;
            if (napi_get_value_int64(env, argv[1], &revision) != napi_ok || revision < 0)
                throw std::runtime_error("Invalid working revision.");
            const auto operations = Json::parse(string_arg(env, argv[2]));
            if (!operations.is_array() || operations.size() > 2100)
                throw std::runtime_error("Patch needs a bounded operation array.");
            std::vector<RoomPatch> patches;
            for (const auto& entry : operations.array_range()) {
                const auto op = entry.at("operation").as<std::string>();
                const auto kind = op == "add"       ? RoomPatch::Operation::Add
                                  : op == "replace" ? RoomPatch::Operation::Replace
                                  : op == "remove"
                                      ? RoomPatch::Operation::Remove
                                      : throw std::runtime_error("Unknown patch operation.");
                patches.push_back({kind, entry.at("path").as<std::string>(),
                                   entry.contains("value") ? entry.at("value").to_string() : ""});
            }
            std::map<std::string, std::string> disk_preconditions;
            if (argc >= 4) {
                const auto preconditions = Json::parse(string_arg(env, argv[3]));
                if (!preconditions.is_object() || preconditions.size() > 2100)
                    throw std::runtime_error("Invalid recovery source preconditions.");
                for (const auto& entry : preconditions.object_range()) {
                    if (!entry.value().is_string())
                        throw std::runtime_error("Invalid recovery source revision.");
                    disk_preconditions.emplace(entry.key(), entry.value().as<std::string>());
                }
            }
            std::map<std::string, std::string> layout_sources;
            if (argc >= 5) {
                const auto source = Json::parse(string_arg(env, argv[4]));
                if (!source.is_object() || source.size() > 128)
                    throw std::runtime_error("Invalid Layout copy source selection.");
                for (const auto& entry : source.object_range()) {
                    if (!entry.value().is_string())
                        throw std::runtime_error("Invalid Layout copy source owner.");
                    layout_sources.emplace(entry.key(), entry.value().as<std::string>());
                }
            }
            std::optional<std::uint64_t> known_diagnostics_generation;
            if (argc == 6) {
                std::int64_t known = -1;
                if (napi_get_value_int64(env, argv[5], &known) != napi_ok || known < 0)
                    throw std::runtime_error("Invalid known patch diagnostics generation.");
                known_diagnostics_generation = static_cast<std::uint64_t>(known);
            }
            const auto updated = session.project->patch(
                static_cast<std::uint64_t>(revision), patches, disk_preconditions, layout_sources);
            return js_string(
                env, serialize_result_json(result_json(*session.project, updated,
                                                       static_cast<std::uint64_t>(revision),
                                                       &session, known_diagnostics_generation)));
        }
        throw std::runtime_error("Unknown native Project operation.");
    } catch (const noveltea::authoring::WorkingValidationSourceConflict& error) {
        napi_throw_error(env, error.code, error.what());
        return nullptr;
    } catch (const std::exception& error) {
        napi_throw_error(env, nullptr, error.what());
        return nullptr;
    } catch (...) {
        napi_throw_error(env, nullptr, "Unknown native Project failure.");
        return nullptr;
    }
}

napi_value initialize(napi_env env, napi_value exports)
{
    static const char* operations[]{"open",
                                    "sourceRevision",
                                    "exchangeWorkingSource",
                                    "close",
                                    "snapshot",
                                    "validateClean",
                                    "validateWorking",
                                    "validateWorkingDetached",
                                    "workingValidationGeneration",
                                    "locateWorkingDiagnostics",
                                    "observe",
                                    "inspect",
                                    "reconcile",
                                    "recoverOwner",
                                    "useDisk",
                                    "saveOwners",
                                    "resolveSaveUnits",
                                    "mutateSourceDirectory",
                                    "restoreConflicts",
                                    "useDiskOwners",
                                    "coverageLost",
                                    "hint",
                                    "save",
                                    "patch",
                                    "materialCompilerRequest",
                                    "shaderSourceOverlays",
                                    "stageShaderSource",
                                    "textSourceOverlays",
                                    "stageTextSource",
                                    "recoverDeletedTextSource",
                                    "saveTextSources",
                                    "sourceAnalyses",
                                    "semanticGraph",
                                    "speechText",
                                    "prepareWorking",
                                    "prepareCompleteWorking",
                                    "prepareFocusedWorking",
                                    "publishMaterialCompilerResult"};
    for (const auto* name : operations) {
        napi_value callback = nullptr;
        if (napi_create_function(env, name, NAPI_AUTO_LENGTH, call, const_cast<char*>(name),
                                 &callback) != napi_ok ||
            napi_set_named_property(env, exports, name, callback) != napi_ok) {
            napi_throw_error(env, nullptr, "Failed to initialize Project addon.");
            return nullptr;
        }
    }
    return exports;
}
} // namespace

NAPI_MODULE(NODE_GYP_MODULE_NAME, initialize)
