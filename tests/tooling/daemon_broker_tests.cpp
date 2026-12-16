#include "tooling_daemon_broker.hpp"
#include "tooling_native_c.h"
#include "tooling_project_authority.hpp"
#include "../../tools/project_authoring/platform_source_monitor.hpp"
#include "../../tools/project_authoring/validation_work_instrumentation.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <future>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
namespace noveltea::tooling::daemon {
[[nodiscard]] bool test_close_cancels_blocked_named_pipe_write();
}
#endif

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

using Json = jsoncons::json;

Json invoke_daemon(const Json& request)
{
    const auto text = noveltea::core::json_access::dump(request);
    std::vector<std::uint8_t> response(128 * 1024);
    const auto required =
        noveltea_tooling_daemon_json(reinterpret_cast<const std::uint8_t*>(text.data()),
                                     text.size(), response.data(), response.size());
    REQUIRE(required <= response.size());
    return noveltea::core::json_access::parse(
               std::string(reinterpret_cast<const char*>(response.data()),
                           static_cast<std::size_t>(required)))
        .value();
}

std::string unique_build(std::string_view suffix)
{
    return "daemon-test-" + std::string(suffix) + "-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

Json context(std::string build)
{
    return jsoncons::json::object({{"build", std::move(build)},
                                   {"protocol", noveltea::tooling::daemon::protocol_version},
                                   {"daemonIdleMs", 5000},
                                   {"projectSessionIdleMs", 2500},
                                   {"disableDisposableWorkerProcessesForTests", true}});
}

Json scheduler_context(std::string build)
{
    auto result = context(std::move(build));
    result["disableDisposableWorkerProcessesForTests"] = false;
    result["simulateWorkerProcessesForTests"] = true;
    result["disposableExtraIdleMs"] = 80;
    result["projectSessionIdleMs"] = 10'000;
    return result;
}

Json daemon_status(Json request)
{
    request["action"] = "status";
    return invoke_daemon(request);
}

bool wait_until(std::function<bool()> predicate,
                std::chrono::milliseconds timeout = std::chrono::seconds(2))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return predicate();
}

std::optional<std::uint64_t> owner_worker_for_root(const Json& status,
                                                   const std::filesystem::path& root)
{
    std::error_code error;
    const auto canonical = std::filesystem::canonical(root, error);
    if (error || !status.contains("engineeringOwners"))
        return std::nullopt;
    for (const auto& owner : (status["engineeringOwners"]).array_range()) {
        const auto owner_root =
            noveltea::core::json_access::value_or(owner, "canonicalRoot", std::string{});
        if (owner_root.empty())
            continue;
        if (std::filesystem::path(owner_root) == canonical)
            return noveltea::core::json_access::value_or(owner, "workerId", std::uint64_t{0});
        std::error_code equivalent_error;
        if (std::filesystem::equivalent(owner_root, canonical, equivalent_error) &&
            !equivalent_error)
            return noveltea::core::json_access::value_or(owner, "workerId", std::uint64_t{0});
    }
    return std::nullopt;
}

std::vector<std::uint64_t> disposable_worker_ids(const Json& status)
{
    std::vector<std::uint64_t> result;
    // Keep the owning JSON alive for the duration of array_range(). A view
    // over the temporary returned by value_or() is a dangling range.
    const auto workers = noveltea::core::json_access::value_or(
        status, "engineeringDisposableWorkers", Json(Json::array()));
    for (const auto& worker : workers.array_range()) {
        if (noveltea::core::json_access::value_or(worker, "state", std::string{}) == "retiring")
            continue;
        result.push_back(worker.at("workerId").as<std::uint64_t>());
    }
    return result;
}

Json owner_request(Json base, std::string request_id, const std::filesystem::path& root,
                   std::string execution_class = "owner-short")
{
    base["action"] = "request";
    base["requestId"] = std::move(request_id);
    base["method"] = "invoke";
    base["payload"] = Json(Json::object({{"argv", Json::array({"validate"})},
                                         {"executionClass", std::move(execution_class)},
                                         {"ownerProjectRoot", root.string()},
                                         {"ownerProjectRootExplicit", true},
                                         {"environment", Json::object()}}));
    return base;
}

Json disposable_request(Json base, std::string request_id)
{
    base["action"] = "request";
    base["requestId"] = std::move(request_id);
    base["method"] = "invoke";
    base["payload"] = Json(Json::object({{"argv", Json::array({"project", "create", "unused"})},
                                         {"executionClass", "disposable-heavy"},
                                         {"ownerProjectRoot", nullptr},
                                         {"environment", Json::object()}}));
    return base;
}

struct TempRuntimeRoot {
    explicit TempRuntimeRoot(std::filesystem::path root_path) : path(std::move(root_path)) {}
    TempRuntimeRoot(const TempRuntimeRoot&) = delete;
    TempRuntimeRoot& operator=(const TempRuntimeRoot&) = delete;
    TempRuntimeRoot(TempRuntimeRoot&& other) noexcept : path(std::move(other.path))
    {
        other.path.clear();
    }
    TempRuntimeRoot& operator=(TempRuntimeRoot&&) = delete;

    ~TempRuntimeRoot()
    {
        if (path.empty())
            return;
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }

    std::filesystem::path path;
};

TempRuntimeRoot temp_runtime_root(std::string_view suffix)
{
    return TempRuntimeRoot{
        std::filesystem::temp_directory_path() /
        ("noveltea-daemon-test-" + std::string(suffix) + "-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))};
}

struct TempProjectRoot {
    explicit TempProjectRoot(std::filesystem::path root_path) : path(std::move(root_path)) {}
    TempProjectRoot(const TempProjectRoot&) = delete;
    TempProjectRoot& operator=(const TempProjectRoot&) = delete;
    TempProjectRoot(TempProjectRoot&& other) noexcept : path(std::move(other.path))
    {
        other.path.clear();
    }
    TempProjectRoot& operator=(TempProjectRoot&&) = delete;

    ~TempProjectRoot()
    {
        if (path.empty())
            return;
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }

    std::filesystem::path path;
};

void write_project_file(const std::filesystem::path& path, std::string_view contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    REQUIRE(output.good());
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    REQUIRE(output.good());
}

TempProjectRoot temp_project_root(std::string_view suffix)
{
    const auto path = std::filesystem::temp_directory_path() /
                      ("noveltea-project-authority-" + std::string(suffix) + "-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(path);
    write_project_file(path / "project.yaml",
                       "schema: noveltea.project.workspace\nschemaVersion: 1\n");
    write_project_file(path / "editor.yaml", "{}\n");
    write_project_file(path / "traits.yaml", "{}\n");
    write_project_file(path / "records/room.yaml", "id: room\n");
    write_project_file(path / "scripts/main.lua", "return true\n");
    write_project_file(path / "i18n/locales/en.yaml", "{}\n");
    write_project_file(path / "records/ignored.txt", "ignored\n");
    return TempProjectRoot{path};
}

noveltea::tooling::daemon::ProjectAuthorityRequest
project_authority_request(const std::filesystem::path& root)
{
    using noveltea::tooling::daemon::ProjectSourceDiscoveryScope;
    return {
        .project_root = root,
        .authoritative_paths = {"project.yaml", "editor.yaml", "traits.yaml"},
        .discovery_scopes =
            {
                ProjectSourceDiscoveryScope{
                    .root = "records",
                    .extensions = {".yaml", ".lua", ".rcss", ".rml"},
                },
                ProjectSourceDiscoveryScope{.root = "scripts", .extensions = {".lua"}},
                ProjectSourceDiscoveryScope{.root = "i18n", .extensions = {".yaml"}},
            },
    };
}

std::vector<std::string>
manifest_paths(const noveltea::tooling::daemon::ProjectSourceManifest& manifest)
{
    std::vector<std::string> paths;
    paths.reserve(manifest.entries.size());
    for (const auto& entry : manifest.entries)
        paths.push_back(entry.path);
    return paths;
}

noveltea::tooling::daemon::ProjectAuthorityCheckpoint
snapshot_authority_checkpoint(std::string_view canonical_root)
{
    using noveltea::tooling::daemon::ProjectAuthorityCheckpoint;
    return ProjectAuthorityCheckpoint{
        .canonical_root = std::filesystem::path(canonical_root),
        .manifest = {.canonical_root = std::string(canonical_root)},
    };
}

} // namespace

TEST_CASE("Project authority batches unchanged and add-change-remove observation")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("delta");
    ProjectAuthorityManager authority({.enable_native_watcher = false});

    const auto first = authority.observe(project_authority_request(root.path));
    CHECK(first.previous_state == ProjectAuthorityState::untracked);
    CHECK_FALSE(first.unchanged);
    CHECK(first.full_rescan);
    CHECK(first.delta.added == manifest_paths(first.manifest));
    CHECK(first.delta.changed.empty());
    CHECK(first.delta.removed.empty());
    CHECK(manifest_paths(first.manifest) ==
          std::vector<std::string>{"editor.yaml", "i18n/locales/en.yaml", "project.yaml",
                                   "records/room.yaml", "scripts/main.lua", "traits.yaml"});
    for (const auto& entry : first.manifest.entries) {
        CHECK_FALSE(entry.source_identity.empty());
        CHECK(entry.byte_size > 0);
        CHECK(entry.mtime_nanoseconds.has_value());
        CHECK_FALSE(entry.content_hash.has_value());
    }

    const auto unchanged = authority.observe(project_authority_request(root.path));
    CHECK(unchanged.previous_state == ProjectAuthorityState::proven);
    CHECK(unchanged.unchanged);
    CHECK_FALSE(unchanged.full_rescan);
    CHECK(unchanged.delta.added.empty());
    CHECK(unchanged.delta.changed.empty());
    CHECK(unchanged.delta.removed.empty());

    write_project_file(root.path / "records/room.yaml", "id: room-2\n");
    write_project_file(root.path / "records/new.yaml", "{}\n");
    std::filesystem::remove(root.path / "scripts/main.lua");
    write_project_file(root.path / "records/ignored.txt", "unrelated change\n");

    const auto changed = authority.observe(project_authority_request(root.path));
    CHECK_FALSE(changed.unchanged);
    CHECK(changed.delta.added == std::vector<std::string>{"records/new.yaml"});
    CHECK(changed.delta.changed == std::vector<std::string>{"records/room.yaml"});
    CHECK(changed.delta.removed == std::vector<std::string>{"scripts/main.lua"});
    const auto changed_paths = manifest_paths(changed.manifest);
    CHECK(std::find(changed_paths.begin(), changed_paths.end(), "records/ignored.txt") ==
          changed_paths.end());

    const auto alias = root.path / "records/..";
    const auto aliased = authority.observe(project_authority_request(alias));
    CHECK(aliased.unchanged);
    CHECK(aliased.manifest.canonical_root == first.manifest.canonical_root);
    CHECK(authority.tracked_project_count() == 1);
}

TEST_CASE("Project authority wildcard discovery tracks arbitrary Asset files and additions")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("asset-wildcard");
    write_project_file(root.path / "assets/portrait.custom", "first\n");
    auto request = project_authority_request(root.path);
    request.discovery_scopes.push_back(
        ProjectSourceDiscoveryScope{.root = "assets", .extensions = {"*"}});
    ProjectAuthorityManager authority({.enable_native_watcher = false});

    const auto first = authority.observe(request);
    const auto first_paths = manifest_paths(first.manifest);
    CHECK(std::find(first_paths.begin(), first_paths.end(), "assets/portrait.custom") !=
          first_paths.end());

    write_project_file(root.path / "assets/new.extension-without-registry", "second\n");
    const auto changed = authority.observe(request);
    CHECK(changed.delta.added == std::vector<std::string>{"assets/new.extension-without-registry"});
}

TEST_CASE("Project authority detects same-path same-metadata physical source replacement")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("source-identity");
    ProjectAuthorityManager authority({.enable_native_watcher = false});
    const auto first = authority.observe(project_authority_request(root.path));
    const auto before =
        std::find_if(first.manifest.entries.begin(), first.manifest.entries.end(),
                     [](const auto& entry) { return entry.path == "records/room.yaml"; });
    REQUIRE(before != first.manifest.entries.end());
    REQUIRE(before->mtime_nanoseconds.has_value());

    const auto source_path = root.path / "records/room.yaml";
    const auto replacement_path = root.path / "records/room-replacement.tmp";
    const auto original_write_time = std::filesystem::last_write_time(source_path);
    write_project_file(replacement_path, "id: ROOM\n");
    REQUIRE(std::filesystem::file_size(replacement_path) == before->byte_size);
    std::filesystem::last_write_time(replacement_path, original_write_time);
    std::filesystem::remove(source_path);
    std::filesystem::rename(replacement_path, source_path);

    const auto replaced = authority.observe(project_authority_request(root.path));
    const auto after =
        std::find_if(replaced.manifest.entries.begin(), replaced.manifest.entries.end(),
                     [](const auto& entry) { return entry.path == "records/room.yaml"; });
    REQUIRE(after != replaced.manifest.entries.end());
    CHECK(after->byte_size == before->byte_size);
    CHECK(after->mtime_nanoseconds == before->mtime_nanoseconds);
    CHECK(after->source_identity != before->source_identity);
    CHECK(replaced.delta.changed == std::vector<std::string>{"records/room.yaml"});
}

TEST_CASE("Project authority reports exact authoritative source deletion and restoration")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("authoritative-deletion");
    ProjectAuthorityManager authority({.enable_native_watcher = false});
    REQUIRE(authority.observe(project_authority_request(root.path)).manifest.entries.size() == 6);

    std::filesystem::remove(root.path / "traits.yaml");
    const auto removed = authority.observe(project_authority_request(root.path));
    CHECK(removed.delta.added.empty());
    CHECK(removed.delta.changed.empty());
    CHECK(removed.delta.removed == std::vector<std::string>{"traits.yaml"});
    CHECK(manifest_paths(removed.manifest) ==
          std::vector<std::string>{"editor.yaml", "i18n/locales/en.yaml", "project.yaml",
                                   "records/room.yaml", "scripts/main.lua"});

    write_project_file(root.path / "traits.yaml", "{}\n");
    const auto restored = authority.observe(project_authority_request(root.path));
    CHECK(restored.delta.added == std::vector<std::string>{"traits.yaml"});
    CHECK(restored.delta.changed.empty());
    CHECK(restored.delta.removed.empty());
}

TEST_CASE("Project authority watcher dirtiness coalesces and unknown state forces a full rescan")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("watcher-state");
    ProjectAuthorityManager authority({.enable_native_watcher = false});
    const auto initial = authority.observe(project_authority_request(root.path));
    REQUIRE(initial.manifest.entries.size() == 6);

    authority.notify_path_changed(root.path, "records/room.yaml", false);
    authority.notify_path_changed(root.path, "records/room.yaml", false);
    authority.notify_path_changed(root.path, "scripts/main.lua", false);
    authority.notify_path_changed(root.path, "records/ignored.txt", false);
    const auto dirty = authority.status(root.path);
    REQUIRE(dirty);
    CHECK(dirty->state == ProjectAuthorityState::dirty);
    CHECK(dirty->has_manifest);
    CHECK(dirty->pending_paths ==
          std::vector<std::string>{"records/room.yaml", "scripts/main.lua"});

    const auto coalesced = authority.observe(project_authority_request(root.path));
    CHECK(coalesced.previous_state == ProjectAuthorityState::dirty);
    CHECK(coalesced.unchanged);
    CHECK(coalesced.watcher_paths ==
          std::vector<std::string>{"records/room.yaml", "scripts/main.lua"});
    CHECK_FALSE(coalesced.full_rescan);

    authority.notify_watcher_unknown(root.path);
    const auto unknown = authority.status(root.path);
    REQUIRE(unknown);
    CHECK(unknown->state == ProjectAuthorityState::unknown);
    CHECK(unknown->has_manifest);

    const auto recovered = authority.observe(project_authority_request(root.path));
    CHECK(recovered.previous_state == ProjectAuthorityState::unknown);
    CHECK(recovered.full_rescan);
    CHECK(recovered.unchanged);
    REQUIRE(authority.status(root.path));
    CHECK(authority.status(root.path)->state == ProjectAuthorityState::proven);
}

#if defined(__linux__) || defined(_WIN32)
#if defined(__linux__)
TEST_CASE("Linux Project authority fences file deltas without rediscovering the tree")
{
    using namespace noveltea::tooling::daemon;
    using noveltea::authoring::ScopedValidationWork;
    using noveltea::authoring::ValidationWorkCounters;
    using noveltea::authoring::WorkCounter;
    auto root = temp_project_root("linux-fenced-delta");
    ProjectAuthorityManager authority;
    const auto request = project_authority_request(root.path);
    const auto first = authority.observe(request);

    ValidationWorkCounters unchanged_work;
    {
        ScopedValidationWork measured(unchanged_work);
        const auto unchanged = authority.observe(request);
        CHECK(unchanged.unchanged);
        CHECK(unchanged.watcher_epoch == first.watcher_epoch);
    }
    CHECK(unchanged_work.get<WorkCounter::DirectoryEnumerations>() == 0);
    CHECK(unchanged_work.get<WorkCounter::StatReadlinkCalls>() == 0);

    // The observation must synchronously flush the watcher; no sleep or pre-poll is needed.
    write_project_file(root.path / "records/room.yaml", "id: changed\n");
    ValidationWorkCounters changed_work;
    ProjectObservation changed;
    {
        ScopedValidationWork measured(changed_work);
        changed = authority.observe(request);
    }
    CHECK(changed.delta.changed == std::vector<std::string>{"records/room.yaml"});
    CHECK(changed.watcher_epoch != first.watcher_epoch);
    CHECK(changed_work.get<WorkCounter::DirectoryEnumerations>() == 0);
    CHECK(changed_work.get<WorkCounter::StatReadlinkCalls>() <= 4);

    const auto room = root.path / "records/room.yaml";
    const auto write_time = std::filesystem::last_write_time(room);
    write_project_file(room, "id: changed\n");
    std::filesystem::last_write_time(room, write_time);
    const auto restored_metadata = authority.observe(request);
    CHECK(restored_metadata.unchanged);
    CHECK(restored_metadata.watcher_epoch != changed.watcher_epoch);

    // A nested directory move cannot use the file-only fast path; discover its new members.
    write_project_file(root.path / "records/moved/entry.yaml", "id: new\n");
    ValidationWorkCounters moved_work;
    ProjectObservation moved;
    {
        ScopedValidationWork measured(moved_work);
        moved = authority.observe(request);
    }
    CHECK(moved.delta.added == std::vector<std::string>{"records/moved/entry.yaml"});
    CHECK(moved_work.get<WorkCounter::DirectoryEnumerations>() > 0);

    // An untracked, extensionless directory symlink must not escape the discovery proof
    // just because inotify reports symlink creation without IN_ISDIR.
    const auto link = root.path / "records/linked-directory";
    std::filesystem::create_directory_symlink(root.path / "scripts", link);
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (const auto status = authority.status(root.path);
            status && status->state != ProjectAuthorityState::proven)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(authority.status(root.path));
    CHECK(authority.status(root.path)->state != ProjectAuthorityState::proven);
    std::filesystem::remove(link);
    CHECK(authority.observe(request).unchanged);

    authority.notify_watcher_unknown(root.path);
    const auto recovered = authority.observe(request);
    CHECK(recovered.full_rescan);
    CHECK(recovered.unchanged);
}
#endif

#if defined(_WIN32) || defined(__APPLE__)
TEST_CASE("Native platform authority reuses unchanged inventory and reconciles one changed file")
{
    using namespace noveltea::tooling::daemon;
    using noveltea::authoring::ScopedValidationWork;
    using noveltea::authoring::ValidationWorkCounters;
    using noveltea::authoring::WorkCounter;
    auto root = temp_project_root("platform-fenced-delta");
    noveltea::authoring::PlatformSourceMonitor capability(root.path);
    if (!capability.fence().reliable)
        SKIP("Native journal/event stream unavailable on this volume; full scans remain required");

    ProjectAuthorityManager authority;
    const auto request = project_authority_request(root.path);
    const auto first = authority.observe(request);
    ValidationWorkCounters quiet_work;
    {
        ScopedValidationWork measured(quiet_work);
        CHECK(authority.observe(request).unchanged);
    }
    CHECK(quiet_work.get<WorkCounter::DirectoryEnumerations>() == 0);
    CHECK(quiet_work.get<WorkCounter::StatReadlinkCalls>() == 0);

    write_project_file(root.path / "records/room.yaml", "id: changed\n");
    ValidationWorkCounters changed_work;
    ProjectObservation changed;
    {
        ScopedValidationWork measured(changed_work);
        changed = authority.observe(request);
    }
    CHECK(changed.delta.changed == std::vector<std::string>{"records/room.yaml"});
    CHECK(changed.watcher_epoch != first.watcher_epoch);
    CHECK(changed_work.get<WorkCounter::DirectoryEnumerations>() == 0);
    CHECK(changed_work.get<WorkCounter::StatReadlinkCalls>() <= 4);

    const auto room = root.path / "records/room.yaml";
    const auto modified = std::filesystem::last_write_time(room);
    write_project_file(room, "id: changed\n");
    std::filesystem::last_write_time(room, modified);
    const auto restored = authority.observe(request);
    CHECK(restored.watcher_epoch != changed.watcher_epoch);
    CHECK(restored.unchanged);

    write_project_file(root.path / "records/new-folder/new.yaml", "id: new\n");
    ValidationWorkCounters directory_work;
    {
        ScopedValidationWork measured(directory_work);
        CHECK(authority.observe(request).delta.added ==
              std::vector<std::string>{"records/new-folder/new.yaml"});
    }
    CHECK(directory_work.get<WorkCounter::DirectoryEnumerations>() > 0);
}
#endif

#if defined(_WIN32)
TEST_CASE("NTFS external hard links force exact source bytes even with restored metadata")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("external-link-owner");
    auto external = temp_project_root("external-link-alias");
    const auto source = root.path / "records/room.yaml";
    const auto alias = external.path / "linked-room.yaml";
    std::error_code error;
    std::filesystem::create_hard_link(source, alias, error);
    if (error)
        SKIP("Filesystem does not support unprivileged hard-link creation");

    ProjectAuthorityManager authority;
    const auto request = project_authority_request(root.path);
    const auto first = authority.observe(request);
    const auto modified = std::filesystem::last_write_time(source);
    write_project_file(alias, "id: linked-room\n");
    std::filesystem::last_write_time(source, modified);
    const auto next = authority.observe(request);
    CHECK(next.delta.changed == std::vector<std::string>{"records/room.yaml"});
    CHECK(next.manifest != first.manifest);
}
#endif

TEST_CASE("Project authority native watcher revokes relevant proofs and ignores unrelated files")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("native-watcher");
    ProjectAuthorityManager authority;
    REQUIRE(authority.observe(project_authority_request(root.path)).manifest.entries.size() == 6);

    write_project_file(root.path / "records/room.yaml", "id: room-a\n");
    write_project_file(root.path / "records/room.yaml", "id: room-b\n");
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto status = authority.status(root.path);
        if (status && status->state == ProjectAuthorityState::dirty)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto dirty = authority.status(root.path);
    REQUIRE(dirty);
    CHECK(dirty->state == ProjectAuthorityState::dirty);
    CHECK(dirty->has_manifest);
    CHECK(dirty->pending_paths == std::vector<std::string>{"records/room.yaml"});

    const auto reconciled = authority.observe(project_authority_request(root.path));
    CHECK(reconciled.previous_state == ProjectAuthorityState::dirty);
    CHECK(reconciled.delta.changed == std::vector<std::string>{"records/room.yaml"});

    write_project_file(root.path / "records/ignored.txt", "watcher should ignore this\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    const auto ignored = authority.status(root.path);
    REQUIRE(ignored);
    CHECK(ignored->state == ProjectAuthorityState::proven);
    CHECK(ignored->pending_paths.empty());
}

TEST_CASE("Project authority unknown recovery rebuilds recursive native watcher coverage")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("watcher-recovery");
    ProjectAuthorityManager authority;
    REQUIRE(authority.observe(project_authority_request(root.path)).manifest.entries.size() == 6);

    // The deterministic unknown seam drops the native watcher, emulating coverage lost after an
    // overflow or watcher restart. Create a source subtree while no watcher can observe it.
    authority.notify_watcher_unknown(root.path);
    const auto unknown = authority.status(root.path);
    REQUIRE(unknown);
    CHECK(unknown->state == ProjectAuthorityState::unknown);
    write_project_file(root.path / "records/recovered/new.yaml", "{}\n");

    const auto recovered = authority.observe(project_authority_request(root.path));
    CHECK(recovered.previous_state == ProjectAuthorityState::unknown);
    CHECK(recovered.full_rescan);
    CHECK(recovered.delta.added == std::vector<std::string>{"records/recovered/new.yaml"});
    REQUIRE(authority.status(root.path));
    CHECK(authority.status(root.path)->state == ProjectAuthorityState::proven);

    // Recovery is only complete if the newly discovered directory is watched afterward.
    write_project_file(root.path / "records/recovered/new.yaml", "changed: true\n");
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto status = authority.status(root.path);
        if (status && status->state == ProjectAuthorityState::dirty)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto dirty = authority.status(root.path);
    REQUIRE(dirty);
    CHECK(dirty->state == ProjectAuthorityState::dirty);
    CHECK(dirty->pending_paths == std::vector<std::string>{"records/recovered/new.yaml"});
}

TEST_CASE("Project authority release stops native watcher before dropping Project ownership")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("watcher-release");
    ProjectAuthorityManager authority;
    REQUIRE(authority.observe(project_authority_request(root.path)).manifest.entries.size() == 6);

    // Queue a burst so release overlaps native callback activity. Release must synchronously
    // stop/join the watcher while it still owns the Entry, rather than allowing callback-held
    // ownership to destroy the watcher on its own thread.
    for (int index = 0; index < 64; ++index)
        write_project_file(root.path / "records/room.yaml", "id: " + std::to_string(index) + "\n");

    CHECK(authority.release(root.path));
    CHECK(authority.tracked_project_count() == 0);
    CHECK_FALSE(authority.status(root.path).has_value());
}

TEST_CASE("Project authority suspension retains its manifest but forces proof on resume")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("watcher-suspend");
    ProjectAuthorityManager authority;
    REQUIRE(authority.observe(project_authority_request(root.path)).manifest.entries.size() == 6);

    REQUIRE(authority.suspend(root.path));
    const auto dormant = authority.status(root.path);
    REQUIRE(dormant);
    CHECK(dormant->state == ProjectAuthorityState::unknown);
    CHECK(dormant->has_manifest);

    write_project_file(root.path / "records/room.yaml", "id: dormant-change\n");
    const auto resumed = authority.observe(project_authority_request(root.path));
    CHECK(resumed.previous_state == ProjectAuthorityState::unknown);
    CHECK(resumed.full_rescan);
    CHECK(resumed.delta.changed == std::vector<std::string>{"records/room.yaml"});
    REQUIRE(authority.status(root.path));
    CHECK(authority.status(root.path)->state == ProjectAuthorityState::proven);
}

TEST_CASE("Project authority checkpoint restores deltas consumed after a retained snapshot")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("checkpoint-restore");
    ProjectAuthorityManager authority({.enable_native_watcher = false});
    REQUIRE(authority.observe(project_authority_request(root.path)).manifest.entries.size() == 6);

    const auto retained = authority.checkpoint(root.path);
    REQUIRE(retained);

    write_project_file(root.path / "records/room.yaml", "id: after-snapshot\n");
    const auto consumed = authority.observe(project_authority_request(root.path));
    CHECK(consumed.delta.changed == std::vector<std::string>{"records/room.yaml"});
    CHECK(authority.observe(project_authority_request(root.path)).unchanged);

    REQUIRE(authority.restore_checkpoint_for_rehydration(*retained));
    const auto recovered = authority.observe(project_authority_request(root.path));
    CHECK(recovered.previous_state == ProjectAuthorityState::unknown);
    CHECK(recovered.full_rescan);
    CHECK(recovered.delta.changed == std::vector<std::string>{"records/room.yaml"});
}

#endif

TEST_CASE(
    "Project authority falls back to content identity when nanosecond metadata is unavailable")
{
    using namespace noveltea::tooling::daemon;
    auto root = temp_project_root("metadata-fallback");
    ProjectAuthorityManager authority({
        .enable_native_watcher = false,
        .mtime_reader = [](const std::filesystem::path&) -> std::optional<std::uint64_t> {
            return std::nullopt;
        },
    });

    const auto first = authority.observe(project_authority_request(root.path));
    REQUIRE_FALSE(first.manifest.entries.empty());
    for (const auto& entry : first.manifest.entries) {
        CHECK_FALSE(entry.source_identity.empty());
        CHECK_FALSE(entry.mtime_nanoseconds.has_value());
        CHECK(entry.content_hash.has_value());
    }
    CHECK(authority.observe(project_authority_request(root.path)).unchanged);

    write_project_file(root.path / "records/room.yaml", "id: ROom\n");
    const auto changed = authority.observe(project_authority_request(root.path));
    CHECK(changed.delta.changed == std::vector<std::string>{"records/room.yaml"});
}

TEST_CASE("daemon broker exposes one batched Project authority observation action")
{
    auto root = temp_project_root("broker-observe");
    auto request = context(unique_build("project-observe"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    request["action"] = "serve-project-observe";
    request["projectRoot"] = root.path.generic_string();
    request["authoritativePaths"] = Json::array({"project.yaml", "editor.yaml", "traits.yaml"});
    request["discoveryScopes"] = Json::array(
        {jsoncons::json::object({{"root", "records"},
                                 {"extensions", Json::array({".yaml", ".lua", ".rcss", ".rml"})},
                                 {"excludedPrefixes", Json::array()}}),
         jsoncons::json::object({{"root", "scripts"},
                                 {"extensions", Json::array({".lua"})},
                                 {"excludedPrefixes", Json::array()}}),
         jsoncons::json::object({{"root", "i18n"},
                                 {"extensions", Json::array({".yaml"})},
                                 {"excludedPrefixes", Json::array()}})});
    const auto first = invoke_daemon(request);
    REQUIRE(first["ok"] == true);
    CHECK(first["authority"] == "proven");
    CHECK(first["previousAuthority"] == "untracked");
    CHECK(first["fullRescan"] == true);
    REQUIRE(first["manifest"]["entries"].is_array());
    CHECK(first["manifest"]["entries"].size() == 6);
    for (const auto& entry : first["manifest"]["entries"].array_range()) {
        REQUIRE(entry["sourceIdentity"].is_string());
        CHECK_FALSE(entry["sourceIdentity"].as<std::string>().empty());
    }

    const auto unchanged = invoke_daemon(request);
    REQUIRE(unchanged["ok"] == true);
    CHECK(unchanged["unchanged"] == true);
    CHECK(unchanged["previousAuthority"] == "proven");
    CHECK(unchanged["delta"] ==
          Json(Json::object(
              {{"added", Json::array()}, {"changed", Json::array()}, {"removed", Json::array()}})));

#if !defined(_WIN32)
    // ENAMETOOLONG is a deterministic metadata-inspection failure even when tests run as root.
    // It must not be treated as an absent discovery root or replace the retained manifest.
    const auto valid_discovery_scopes = jsoncons::json(request["discoveryScopes"]);
    request["discoveryScopes"].push_back(jsoncons::json::object(
        {{"root", std::string(300, 'x')}, {"extensions", Json::array({".yaml"})}}));
    const auto discovery_error = invoke_daemon(request);
    CHECK(discovery_error["ok"] == false);
    CHECK(discovery_error["error"].as<std::string>().find(
              "Cannot inspect Project discovery directory") != std::string::npos);

    request["discoveryScopes"] = valid_discovery_scopes;
    const auto recovered_after_discovery_error = invoke_daemon(request);
    REQUIRE(recovered_after_discovery_error["ok"] == true);
    CHECK(recovered_after_discovery_error["fullRescan"] == true);
    CHECK(recovered_after_discovery_error["unchanged"] == true);
#endif

    std::filesystem::remove(root.path / "records/room.yaml");
    std::filesystem::create_directory(root.path / "records/room.yaml");
    const auto reclassified = invoke_daemon(request);
    CHECK(reclassified["ok"] == false);
    CHECK(reclassified["error"].as<std::string>().find("not a regular file") != std::string::npos);

    request["action"] = "serve-project-release";
    request.erase("authoritativePaths");
    request.erase("discoveryScopes");
    const auto released = invoke_daemon(request);
    REQUIRE(released["ok"] == true);
    CHECK(released["released"] == true);

    request.erase("projectRoot");
    request["action"] = "stop";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("daemon frames are length-prefixed, fragment-safe, and bounded")
{
    using namespace noveltea::tooling::daemon;
    const auto frame = encode_frame(R"({"type":"request","requestId":"abc"})");
    REQUIRE(frame.size() > 8);

    FrameDecoder decoder;
    CHECK(decoder.feed(std::span(frame).first(2)));
    CHECK(decoder.frames().empty());
    CHECK(decoder.feed(std::span(frame).subspan(2, 3)));
    CHECK(decoder.frames().empty());
    CHECK(decoder.feed(std::span(frame).subspan(5)));
    REQUIRE(decoder.frames().size() == 1);
    CHECK(decoder.frames().front() == R"({"type":"request","requestId":"abc"})");

    const auto oversized_length = static_cast<std::uint32_t>(max_frame_bytes + 1);
    std::vector<std::uint8_t> oversized = {static_cast<std::uint8_t>(oversized_length >> 24U),
                                           static_cast<std::uint8_t>(oversized_length >> 16U),
                                           static_cast<std::uint8_t>(oversized_length >> 8U),
                                           static_cast<std::uint8_t>(oversized_length)};
    FrameDecoder rejected;
    CHECK_FALSE(rejected.feed(oversized));
    CHECK(rejected.error() == "daemon frame exceeds maximum size");
}

TEST_CASE("daemon frames carry complete authored suite results larger than one MiB")
{
    using namespace noveltea::tooling::daemon;
    const std::string report(1100 * 1024, 'x');
    const auto completed = result_event_json("suite", true, "[0,\"" + report + "\",\"\"]");
    const auto frame = encode_frame(completed);
    REQUIRE_FALSE(frame.empty());

    FrameDecoder decoder;
    for (std::size_t offset = 0; offset < frame.size(); offset += 8192) {
        const auto count = std::min<std::size_t>(8192, frame.size() - offset);
        REQUIRE(decoder.feed(std::span(frame).subspan(offset, count)));
    }
    REQUIRE(decoder.frames().size() == 1);
    CHECK(decoder.frames().front() == completed);
    CHECK(encode_frame(std::string(max_frame_bytes + 1, 'x')).empty());
}

TEST_CASE("daemon oversized disposable completion returns an explicit failure to the caller")
{
    using namespace noveltea::tooling::daemon;
    auto request = scheduler_context(unique_build("oversized-completion"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableStandbyWorkers"] == 1; }));
    const auto ids = disposable_worker_ids(daemon_status(request));
    REQUIRE_FALSE(ids.empty());
    auto ready = request;
    ready["action"] = "disposable-ready";
    ready["disposableWorkerId"] = ids.front();
    REQUIRE(invoke_daemon(ready)["ok"] == true);
    const auto job = disposable_request(request, "oversized-result");
    auto pending = std::async(std::launch::async, [job] { return invoke_daemon(job); });
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableBusyWorkers"] == 1; }));
    auto next = ready;
    next["action"] = "disposable-next";
    const auto work = invoke_daemon(next);
    auto complete = ready;
    complete["action"] = "disposable-complete";
    complete["token"] = work["token"];
    complete["requestOk"] = true;
    complete["result"] = std::string(max_frame_bytes + 1, 'x');
    const auto completion = invoke_daemon(complete);
    const auto status = pending.wait_for(std::chrono::seconds(2));
    request["action"] = "serve-abort";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    const auto result = pending.get();
    CHECK(completion["ok"] == true);
    CHECK(status == std::future_status::ready);
    CHECK(result["ok"] == false);
    CHECK(result["error"] == "daemon completion exceeds the transport frame limit");
}

TEST_CASE("daemon endpoint identity separates build and protocol")
{
    using noveltea::tooling::daemon::endpoint_identity;
    const auto first = endpoint_identity("build-a", 1);
    CHECK(first == endpoint_identity("build-a", 1));
    CHECK(first != endpoint_identity("build-b", 1));
    CHECK(first != endpoint_identity("build-a", 2));
}

TEST_CASE("daemon runtime roots isolate status and stop for the same build", "[daemon-duplex]")
{
    auto first_root = temp_runtime_root("namespace-first");
    auto second_root = temp_runtime_root("namespace-second");
    auto request = context(unique_build("runtime-root-isolation"));
    request["runtimeRoot"] = first_root.path.generic_string();
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto other = request;
    other["runtimeRoot"] = second_root.path.generic_string();
    CHECK(daemon_status(request)["running"] == true);
    CHECK(daemon_status(other)["running"] == false);
    // The unoverridden production endpoint must also be independent.
    auto production = request;
    production.erase("runtimeRoot");
    CHECK(daemon_status(production)["running"] == false);
    other["action"] = "stop";
    CHECK(invoke_daemon(other)["ok"] == true);
    CHECK(daemon_status(request)["running"] == true);

    request["action"] = "stop";
    CHECK(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("portable Project snapshots retain current and pinned historical generations")
{
    using namespace noveltea::tooling::daemon;
    ProjectSnapshotStore snapshots;
    const ProjectGenerationIdentity first{.session_epoch = 7, .generation = 1};
    const ProjectGenerationIdentity second{.session_epoch = 7, .generation = 2};

    REQUIRE(snapshots.declare_current("/project", first, 9));
    REQUIRE(snapshots.publish("/project", first, {"{\"first\":", "true}"}, "owner-1",
                              snapshot_authority_checkpoint("/project"), 10));
    REQUIRE(snapshots.pin_current("/project", first, 11));
    REQUIRE(snapshots.declare_current("/project", second, 12));
    REQUIRE(snapshots.publish("/project", second, {"{\"second\":true}"}, "owner-2",
                              snapshot_authority_checkpoint("/project"), 12));
    CHECK_FALSE(snapshots.publish("/project", first, {"stale"}, "owner-stale",
                                  snapshot_authority_checkpoint("/project"), 12));

    REQUIRE(snapshots.latest("/project", 13));
    CHECK(snapshots.latest("/project", 13)->identity == second);
    CHECK_FALSE(snapshots.pin_current("/project", first, 14));
    REQUIRE(snapshots.find("/project", first, 15));
    CHECK(snapshots.find("/project", first, 15)->pin_count == 1);
    CHECK(snapshots.chunk("/project", first, 0, 15) == "{\"first\":");
    CHECK(snapshots.chunk("/project", first, 1, 15) == "true}");
    CHECK_FALSE(snapshots.chunk("/project", first, 2, 15));
    CHECK(snapshots.chunk("/project", second, 0, 15) == "{\"second\":true}");
    REQUIRE(snapshots.authority_checkpoint("/project", first, 15));
    CHECK(snapshots.authority_checkpoint("/project", first, 15)->manifest.canonical_root ==
          "/project");
    CHECK(snapshots.snapshot_count() == 2);

    REQUIRE(snapshots.unpin("/project", first, 16));
    CHECK_FALSE(snapshots.find("/project", first, 17));
    CHECK_FALSE(snapshots.chunk("/project", first, 0, 17));
    CHECK(snapshots.snapshot_count() == 1);
}

TEST_CASE("portable Project snapshots retain the latest serialized fallback while preparation lags")
{
    using namespace noveltea::tooling::daemon;
    ProjectSnapshotStore snapshots;
    const ProjectGenerationIdentity first{.session_epoch = 11, .generation = 1};
    const ProjectGenerationIdentity second{.session_epoch = 11, .generation = 2};

    REQUIRE(snapshots.declare_current("/project", first, 1));
    REQUIRE(snapshots.publish("/project", first, {"first"}, "owner-1",
                              snapshot_authority_checkpoint("/project"), 2));
    REQUIRE(snapshots.declare_current("/project", second, 3));
    REQUIRE(snapshots.latest("/project", 4));
    CHECK(snapshots.latest("/project", 4)->identity == first);
    CHECK(snapshots.snapshot_count() == 1);

    REQUIRE(snapshots.publish("/project", second, {"second"}, "owner-2",
                              snapshot_authority_checkpoint("/project"), 5));
    REQUIRE(snapshots.latest("/project", 6));
    CHECK(snapshots.latest("/project", 6)->identity == second);
    CHECK_FALSE(snapshots.find("/project", first, 6));
    CHECK(snapshots.snapshot_count() == 1);
}

TEST_CASE("portable Project snapshot pressure discards dormant unpinned state only")
{
    using namespace noveltea::tooling::daemon;
    ProjectSnapshotStore snapshots;
    const ProjectGenerationIdentity identity{.session_epoch = 1, .generation = 1};
    REQUIRE(snapshots.declare_current("/active", identity, 9));
    REQUIRE(snapshots.publish("/active", identity, {"active"}, "owner",
                              snapshot_authority_checkpoint("/active"), 10));
    REQUIRE(snapshots.declare_current("/dormant", identity, 4));
    REQUIRE(snapshots.publish("/dormant", identity, {"dormant"}, "owner",
                              snapshot_authority_checkpoint("/dormant"), 5));
    const auto active_bytes = snapshots.latest("/active", 11)->byte_size;
    CHECK(active_bytes > std::string_view("active").size() + std::string_view("owner").size());

    snapshots.trim_dormant_to_budget({"/active"}, active_bytes);
    CHECK(snapshots.latest("/active", 12));
    CHECK_FALSE(snapshots.latest("/dormant", 12));
    CHECK(snapshots.retained_bytes() == active_bytes);

    REQUIRE(snapshots.declare_current("/pinned", identity, 1));
    REQUIRE(snapshots.publish("/pinned", identity, {"pinned"}, "owner",
                              snapshot_authority_checkpoint("/pinned"), 1));
    REQUIRE(snapshots.pin_current("/pinned", identity, 2));
    snapshots.trim_dormant_to_budget({}, 0);
    CHECK(snapshots.find("/pinned", identity, 3));
    REQUIRE(snapshots.unpin("/pinned", identity, 4));
    snapshots.trim_dormant_to_budget({}, 0);
    CHECK_FALSE(snapshots.find("/pinned", identity, 5));
}

TEST_CASE("exact validation pressure evicts dormant least-recently-used Projects only")
{
    using noveltea::tooling::daemon::ExactValidationStore;
    using noveltea::tooling::daemon::RetainedExactValidationResult;

    ExactValidationStore results;
    results.retain(
        RetainedExactValidationResult{
            .canonical_root = "/active",
            .semantic_key = "semantic",
            .authority = snapshot_authority_checkpoint("/active"),
            .semantic_result_json = std::string(256, 'a'),
            .revision = 1,
        },
        10);
    results.retain(
        RetainedExactValidationResult{
            .canonical_root = "/older",
            .semantic_key = "semantic",
            .authority = snapshot_authority_checkpoint("/older"),
            .semantic_result_json = std::string(256, 'b'),
            .revision = 2,
        },
        20);
    results.retain(
        RetainedExactValidationResult{
            .canonical_root = "/newer",
            .semantic_key = "semantic",
            .authority = snapshot_authority_checkpoint("/newer"),
            .semantic_result_json = std::string(256, 'c'),
            .revision = 3,
        },
        30);

    const auto active = results.find("/active", "semantic", 40);
    REQUIRE(active);
    const auto one_result_budget = active->byte_size;
    const auto evicted = results.trim_dormant_to_budget({"/active"}, one_result_budget);

    CHECK(evicted == std::vector<std::string>{"/older", "/newer"});
    CHECK(results.find("/active", "semantic", 50));
    CHECK_FALSE(results.find("/older", "semantic", 50));
    CHECK_FALSE(results.find("/newer", "semantic", 50));
    CHECK(results.result_count() == 1);
    CHECK(results.retained_bytes() == one_result_budget);
}

TEST_CASE("exact validation proof detects disk changes without watcher delivery")
{
    using noveltea::tooling::daemon::ExactValidationStore;
    using noveltea::tooling::daemon::ProjectAuthorityManager;
    using noveltea::tooling::daemon::ProjectAuthorityOptions;
    using noveltea::tooling::daemon::prove_exact_validation_result;
    using noveltea::tooling::daemon::RetainedExactValidationResult;

    auto root = temp_project_root("exact-validation-no-watcher");
    ProjectAuthorityOptions options;
    options.enable_native_watcher = false;
    ProjectAuthorityManager authority(std::move(options));
    const auto request = project_authority_request(root.path);
    const auto initial = authority.observe(request);
    REQUIRE_FALSE(initial.manifest.entries.empty());
    const auto checkpoint = authority.checkpoint(root.path);
    REQUIRE(checkpoint.has_value());

    ExactValidationStore store;
    store.retain(
        RetainedExactValidationResult{
            .canonical_root = initial.manifest.canonical_root,
            .semantic_key = "validation-v1",
            .authority = *checkpoint,
            .semantic_result_json =
                R"({"success":true,"exitCode":0,"diagnostics":[],"editorDiagnostics":[]})",
            .revision = 1,
        },
        10);

    const auto unchanged = prove_exact_validation_result(
        authority, store, initial.manifest.canonical_root, "validation-v1", 20);
    REQUIRE(unchanged.observation.has_value());
#if defined(_WIN32)
    // The Windows broker observes/invalidates the manifest but cannot
    // certify the precise bytes from NTFS metadata or journal silence.
    // Only the native owner may supply the public result on this platform.
    CHECK_FALSE(unchanged.result.has_value());
#else
    REQUIRE(unchanged.result.has_value());
#endif

    write_project_file(root.path / "records/room.yaml", "id: room-changed\n");
    const auto stale = prove_exact_validation_result(
        authority, store, initial.manifest.canonical_root, "validation-v1", 30);
    REQUIRE(stale.observation.has_value());
    CHECK_FALSE(stale.result.has_value());
    CHECK_FALSE(store.find(initial.manifest.canonical_root, "validation-v1", 40).has_value());

    const auto owner_observation = authority.observe(request);
    CHECK(owner_observation.full_rescan);
    CHECK(owner_observation.delta.changed == std::vector<std::string>{"records/room.yaml"});
}

TEST_CASE("authoring cache directory is created safely for a fresh Project")
{
    using noveltea::tooling::daemon::ensure_authoring_cache_directory;

    auto root = temp_project_root("authoring-cache-directory");
    const auto cache_root = root.path / ".noveltea";
    std::error_code error;
    std::filesystem::remove_all(cache_root, error);
    REQUIRE_FALSE(error);

    const auto directory = ensure_authoring_cache_directory(root.path);
    REQUIRE(directory.has_value());
    CHECK(*directory == root.path / ".noveltea" / "cache" / "authoring");
    CHECK(std::filesystem::is_directory(*directory));

#if !defined(_WIN32)
    std::filesystem::remove_all(cache_root, error);
    REQUIRE_FALSE(error);
    const auto outside = temp_runtime_root("authoring-cache-directory-outside");
    std::filesystem::create_directory(cache_root);
    std::filesystem::create_directory_symlink(outside.path, cache_root / "cache");
    CHECK_FALSE(ensure_authoring_cache_directory(root.path).has_value());
#endif
}

TEST_CASE("portable Project snapshot invalidation removes crash-stale current bytes but keeps pins")
{
    using namespace noveltea::tooling::daemon;
    ProjectSnapshotStore snapshots;
    const ProjectGenerationIdentity first{.session_epoch = 3, .generation = 1};
    const ProjectGenerationIdentity second{.session_epoch = 3, .generation = 2};
    REQUIRE(snapshots.declare_current("/project", first, 1));
    REQUIRE(snapshots.publish("/project", first, {"first"}, "owner",
                              snapshot_authority_checkpoint("/project"), 2));
    REQUIRE(snapshots.pin_current("/project", first, 3));
    REQUIRE(snapshots.declare_current("/project", second, 4));
    REQUIRE(snapshots.publish("/project", second, {"second"}, "owner",
                              snapshot_authority_checkpoint("/project"), 5));

    snapshots.invalidate_current("/project");
    CHECK_FALSE(snapshots.latest("/project", 6));
    CHECK_FALSE(snapshots.find("/project", second, 6));
    CHECK(snapshots.find("/project", first, 6));
    REQUIRE(snapshots.unpin("/project", first, 7));
    CHECK(snapshots.snapshot_count() == 0);
}

TEST_CASE("daemon Project-owner nomination preserves explicit roots and discovers implicit roots")
{
    using noveltea::tooling::daemon::canonical_project_owner_root;
    auto root = temp_project_root("owner-root");
    const auto nested = root.path / "nested" / "deeper";
    std::filesystem::create_directories(nested);

    const auto canonical_root = std::filesystem::canonical(root.path).lexically_normal();
    CHECK(std::filesystem::path(canonical_project_owner_root(nested.string(), true)) ==
          canonical_root);
    CHECK(canonical_project_owner_root(nested.string(), false).empty());
    CHECK(std::filesystem::path(canonical_project_owner_root(root.path.string(), false)) ==
          canonical_root);

    auto non_project = temp_runtime_root("owner-root-none");
    std::filesystem::create_directories(non_project.path / "nested");
    CHECK(canonical_project_owner_root((non_project.path / "nested").string(), true).empty());

    // Retired JSON manifests cannot nominate a resident Project owner.
    write_project_file(non_project.path / "project.json", "{}\n");
    CHECK(canonical_project_owner_root(non_project.path.string(), false).empty());
    CHECK(canonical_project_owner_root((non_project.path / "nested").string(), true).empty());

#if !defined(_WIN32)
    const auto alias = root.path / "owner-alias";
    std::filesystem::create_directory_symlink(root.path, alias);
    CHECK(std::filesystem::path(canonical_project_owner_root(alias.string(), false)) ==
          canonical_root);
#endif
}

#if defined(_WIN32)
TEST_CASE("daemon Project owner accepts equivalent Windows path spellings",
          "[owner-path][windows-native]")
{
    // A Windows fast-fail terminates Catch2 before it can print an assertion.
    // Stage markers make it possible to attribute an intermittent native
    // crash to nomination, observation, completion or teardown in hosted CI.
    const auto stage = [](std::string_view name) {
        std::cerr << "[owner-path] " << name << std::endl;
    };
    auto project = temp_project_root("owner-equivalent-path");
    auto request = scheduler_context(unique_build("owner-equivalent-path"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    stage("broker ready");

    auto work = owner_request(request, "owner-equivalent-path", project.path);
    auto foreground = std::async(std::launch::async, [work] { return invoke_daemon(work); });
    std::optional<Json> early_result;
    REQUIRE(wait_until(
        [&] {
            if (foreground.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
                early_result = foreground.get();
                return true;
            }
            return noveltea::core::json_access::value_or(daemon_status(request),
                                                         "projectOwnerWorkers", 0) == 1;
        },
        std::chrono::seconds(5)));
    if (early_result) {
        INFO(noveltea::core::json_access::dump(*(early_result)));
        FAIL("Project owner request completed before an owner worker was admitted");
    }
    const auto status = daemon_status(request);
    REQUIRE(status["engineeringOwners"].size() == 1);
    const auto owner = status["engineeringOwners"][0]["workerId"].as<std::uint64_t>();
    stage("owner nominated");

    auto next = request;
    next["action"] = "owner-next";
    next["ownerWorkerId"] = owner;
    const auto owner_work = invoke_daemon(next);
    REQUIRE(owner_work["ok"] == true);
    stage("owner accepted");

    auto alternate_root = project.path.string();
    bool changed_case = false;
    for (auto& character : alternate_root) {
        if (character >= 'a' && character <= 'z') {
            character = static_cast<char>(character - 'a' + 'A');
            changed_case = true;
        } else if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
            changed_case = true;
        }
    }
    REQUIRE(changed_case);
    REQUIRE(alternate_root != project.path.string());
    REQUIRE(std::filesystem::exists(alternate_root));
    stage("case-variant root exists");

    auto observe = request;
    observe["action"] = "owner-project-observe";
    observe["ownerWorkerId"] = owner;
    observe["projectRoot"] = alternate_root;
    observe["authoritativePaths"] = Json::array({"project.yaml", "editor.yaml", "traits.yaml"});
    observe["discoveryScopes"] = Json::array(
        {Json(Json::object({{"root", "records"}, {"extensions", Json::array({".yaml"})}})),
         Json(Json::object({{"root", "scripts"}, {"extensions", Json::array({".lua"})}})),
         Json(Json::object({{"root", "i18n"}, {"extensions", Json::array({".yaml"})}}))});
    const auto observed = invoke_daemon(observe);
    REQUIRE(observed["ok"] == true);
    REQUIRE(observed.contains("manifest"));
    stage("case-variant observation accepted");
    CHECK(std::filesystem::path(observed["manifest"]["canonicalRoot"].as<std::string>()) ==
          std::filesystem::canonical(project.path));

    auto complete = request;
    complete["action"] = "owner-complete";
    complete["ownerWorkerId"] = owner;
    complete["token"] = owner_work["token"];
    complete["requestOk"] = true;
    complete["result"] = Json(Json::object({{"done", true}}));
    REQUIRE(invoke_daemon(complete)["ok"] == true);
    REQUIRE(foreground.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    REQUIRE(foreground.get()["ok"] == true);
    stage("foreground completed");

    auto stop = request;
    stop["action"] = "stop";
    REQUIRE(invoke_daemon(stop)["ok"] == true);
    auto wait = request;
    wait["action"] = "serve-wait";
    REQUIRE(invoke_daemon(wait)["state"] == "stopped");
    stage("broker stopped");
}
#endif

TEST_CASE("daemon protocol event shapes preserve request identity")
{
    using namespace noveltea::tooling::daemon;
#ifdef _WIN32
    // A crash before Catch2 can report its assertion needs an observable
    // stage boundary in Windows CI; narrow protocol-framing regressions.
    std::cerr << "[protocol-events] simple result\n";
#endif
    const auto result =
        noveltea::core::json_access::parse(result_event_json("req-1", true, R"({"value":4})"))
            .value();
    CHECK(result == Json(Json::object({{"type", "result"},
                                       {"requestId", "req-1"},
                                       {"ok", true},
                                       {"final", true},
                                       {"result", Json(Json::object({{"value", 4}}))}})));

    // The broker embeds an already-serialized result without constructing
    // another diagnostic tree. Its framing must still escape externally
    // supplied IDs and reject malformed worker JSON.
#ifdef _WIN32
    std::cerr << "[protocol-events] large result\n";
#endif
    const std::string id = "request-\"quoted\"\\suffix";
    Json large = Json::object({{"diagnostics", Json::array()}});
    for (int index = 0; index < 512; ++index)
        large["diagnostics"].push_back(
            jsoncons::json::object({{"code", "room.description.empty"},
                                    {"path", "/rooms/room-" + std::to_string(index)}}));
    const auto escaped =
        noveltea::core::json_access::parse(
            result_event_json(id, false, noveltea::core::json_access::dump(large), "bad \"input\""))
            .value();
    CHECK(escaped.at("requestId") == id);
    CHECK(escaped.at("result") == large);
    CHECK(escaped.at("error") == "bad \"input\"");
#ifdef _WIN32
    std::cerr << "[protocol-events] malformed result\n";
#endif
    const auto malformed = noveltea::core::json_access::parse(
                               result_event_json(id, false, "{broken", "invalid result"))
                               .value();
    CHECK(malformed.at("result").is_null());
    CHECK(malformed.at("requestId") == id);

#ifdef _WIN32
    std::cerr << "[protocol-events] text events\n";
#endif
    const auto stdout_event =
        noveltea::core::json_access::parse(text_event_json("stdout", "req-2", "hello")).value();
    CHECK(stdout_event ==
          Json(Json::object({{"type", "stdout"}, {"requestId", "req-2"}, {"text", "hello"}})));
    const auto stderr_event =
        noveltea::core::json_access::parse(text_event_json("stderr", "req-2", "warning")).value();
    CHECK(stderr_event["type"] == "stderr");

#ifdef _WIN32
    std::cerr << "[protocol-events] progress events\n";
#endif
    const auto progress =
        noveltea::core::json_access::parse(progress_event_json("req-3", "loading", 2, 5)).value();
    CHECK(progress == Json(Json::object({{"type", "progress"},
                                         {"requestId", "req-3"},
                                         {"message", "loading"},
                                         {"completed", 2},
                                         {"total", 5}})));

#ifdef _WIN32
    std::cerr << "[protocol-events] cancellation\n";
#endif
    const auto cancellation =
        noveltea::core::json_access::parse(cancellation_event_json("req-4")).value();
    CHECK(cancellation == Json(Json::object({{"type", "cancel"}, {"requestId", "req-4"}})));
}

#if defined(__linux__)
TEST_CASE("Linux brokers concurrently initialize a fresh private runtime directory",
          "[daemon-duplex][linux-native]")
{
    // Concurrent startup must tolerate a sibling process creating the same
    // private runtime directory between lstat(ENOENT) and mkdir(EEXIST).
    for (int round = 0; round < 6; ++round) {
        auto runtime = temp_runtime_root("concurrent-runtime");
        constexpr int workers = 12;
        int gate[2]{-1, -1};
        REQUIRE(::pipe(gate) == 0);
        std::vector<pid_t> children;
        for (int index = 0; index < workers; ++index) {
            const auto pid = ::fork();
            REQUIRE(pid >= 0);
            if (pid == 0) {
                ::close(gate[1]);
                char signal = 0;
                const auto released = ::read(gate[0], &signal, 1);
                ::close(gate[0]);
                if (released != 1)
                    ::_exit(10);
                auto request =
                    context(unique_build("parallel-directory") + "-" + std::to_string(index));
                request["runtimeRoot"] = runtime.path.string();
                request["action"] = "serve-start";
                const auto started = invoke_daemon(request);
                if (!noveltea::core::json_access::value_or(started, "ok", false)) {
                    std::cerr << "parallel daemon start " << index << ": "
                              << noveltea::core::json_access::dump(started) << std::endl;
                    ::_exit(11);
                }
                request["action"] = "serve-abort";
                if (!noveltea::core::json_access::value_or(invoke_daemon(request), "ok", false))
                    ::_exit(12);
                ::_exit(0);
            }
            children.push_back(pid);
        }
        ::close(gate[0]);
        for (int index = 0; index < workers; ++index) {
            const char signal = 'S';
            REQUIRE(::write(gate[1], &signal, 1) == 1);
        }
        ::close(gate[1]);
        for (const auto pid : children) {
            int status = 0;
            REQUIRE(::waitpid(pid, &status, 0) == pid);
            CHECK(WIFEXITED(status));
            if (WIFEXITED(status))
                CHECK(WEXITSTATUS(status) == 0);
        }
    }
}
#endif

TEST_CASE("daemon broker exposes starting, queues work until ready, and drains on stop",
          "[daemon-duplex][windows-native]")
{
    auto request = context(unique_build("lifecycle"));
    request["action"] = "serve-start";
    const auto started = invoke_daemon(request);
    INFO("daemon startup response: " << noveltea::core::json_access::dump(started));
    REQUIRE(started["ok"] == true);
    REQUIRE(started["running"] == true);
    CHECK(started["state"] == "starting");

    auto status_request = request;
    status_request["action"] = "status";
    const auto starting = invoke_daemon(status_request);
    REQUIRE(starting["running"] == true);
    CHECK(starting["state"] == "starting");
    CHECK(starting["build"] == request["build"]);
    CHECK(starting["protocol"] == noveltea::tooling::daemon::protocol_version);
    CHECK(starting["pid"].is_int64());

    auto work_request = request;
    work_request["action"] = "request";
    work_request["requestId"] = "queued-1";
    work_request["method"] = "future-worker-command";
    auto pending =
        std::async(std::launch::async, [work_request]() { return invoke_daemon(work_request); });
    CHECK(pending.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout);

    auto ready_request = request;
    ready_request["action"] = "serve-ready";
    const auto ready = invoke_daemon(ready_request);
    REQUIRE(ready["ok"] == true);
    CHECK(ready["state"] == "ready");

    auto next_request = request;
    next_request["action"] = "serve-next";
    const auto next = invoke_daemon(next_request);
    REQUIRE(next["ok"] == true);
    REQUIRE(next["stopped"] == false);
    CHECK(next["requestId"] == "queued-1");
    CHECK(next["method"] == "future-worker-command");
    REQUIRE(next["token"].is_uint64());

    auto complete_request = request;
    complete_request["action"] = "serve-complete";
    complete_request["token"] = next["token"];
    complete_request["requestOk"] = true;
    complete_request["result"] = Json(Json::object({{"value", 7}}));
    REQUIRE(invoke_daemon(complete_request)["ok"] == true);

    REQUIRE(pending.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto completed = pending.get();
    CHECK(completed["ok"] == true);
    CHECK(completed["requestId"] == "queued-1");
    CHECK(completed["result"] == Json(Json::object({{"value", 7}})));

    const auto ready_status = invoke_daemon(status_request);
    CHECK(ready_status["state"] == "ready");
    CHECK(ready_status["projectSessionIdleMs"] == 2500);
    CHECK(ready_status["daemonIdleMs"] == 5000);

    auto stop_request = request;
    stop_request["action"] = "stop";
    const auto stopped = invoke_daemon(stop_request);
    REQUIRE(stopped["ok"] == true);
    CHECK(stopped["running"] == false);
    CHECK(stopped["state"] == "stopped");
    CHECK(stopped["stopped"] == true);

    auto wait_request = request;
    wait_request["action"] = "serve-wait";
    const auto waited = invoke_daemon(wait_request);
    CHECK(waited["ok"] == true);
    CHECK(waited["state"] == "stopped");

    const auto final_status = invoke_daemon(status_request);
    CHECK(final_status["running"] == false);
    CHECK(final_status["state"] == "stopped");
}

TEST_CASE("daemon shutdown does not wait for optional exact-validation persistence")
{
    auto project = temp_project_root("validation-publication-shutdown");
    auto gate_root = temp_runtime_root("validation-publication-gate");
    std::filesystem::create_directories(gate_root.path);
    const auto gate = gate_root.path / "publication";
    auto started_path = gate;
    started_path += ".started";
    auto release_path = gate;
    release_path += ".release";
    auto finished_path = gate;
    finished_path += ".finished";

    auto request = scheduler_context(unique_build("validation-publication-shutdown"));
    request["validationPublicationTestGate"] = gate.string();
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto work = owner_request(request, "validation-publication", project.path);
    work["payload"]["authoringValidationSemanticKey"] = "test-semantic-key";
    auto foreground = std::async(std::launch::async, [work] { return invoke_daemon(work); });
    REQUIRE(wait_until([&] {
        return noveltea::core::json_access::value_or(daemon_status(request), "projectOwnerWorkers",
                                                     0) == 1;
    }));
    const auto owner_status = daemon_status(request);
    REQUIRE(owner_status["engineeringOwners"].size() == 1);
    const auto owner = owner_status["engineeringOwners"][0]["workerId"].as<std::uint64_t>();

    auto next = request;
    next["action"] = "owner-next";
    next["ownerWorkerId"] = owner;
    const auto owner_work = invoke_daemon(next);
    REQUIRE(owner_work["ok"] == true);

    auto observe = request;
    observe["action"] = "owner-project-observe";
    observe["ownerWorkerId"] = owner;
    observe["projectRoot"] = project.path.string();
    observe["authoritativePaths"] = Json::array({"project.yaml", "editor.yaml", "traits.yaml"});
    observe["discoveryScopes"] = Json::array(
        {Json(Json::object({{"root", "records"}, {"extensions", Json::array({".yaml"})}})),
         Json(Json::object({{"root", "scripts"}, {"extensions", Json::array({".lua"})}})),
         Json(Json::object({{"root", "i18n"}, {"extensions", Json::array({".yaml"})}}))});
    REQUIRE(invoke_daemon(observe)["ok"] == true);

    auto retain = request;
    retain["action"] = "owner-validation-result";
    retain["ownerWorkerId"] = owner;
    retain["token"] = owner_work["token"];
    retain["semanticKey"] = "test-semantic-key";
    retain["validationResult"] = Json(Json::object({{"success", true},
                                                    {"exitCode", 0},
                                                    {"diagnostics", Json::array()},
                                                    {"editorDiagnostics", Json::array()}}));
    REQUIRE(invoke_daemon(retain)["ok"] == true);

    auto complete = request;
    complete["action"] = "owner-complete";
    complete["ownerWorkerId"] = owner;
    complete["token"] = owner_work["token"];
    complete["requestOk"] = true;
    complete["result"] = Json(Json::object({{"done", true}}));
    REQUIRE(invoke_daemon(complete)["ok"] == true);
    REQUIRE(foreground.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    REQUIRE(foreground.get()["ok"] == true);
    REQUIRE(wait_until([&] { return std::filesystem::exists(started_path); }));
    CHECK_FALSE(std::filesystem::exists(finished_path));

    auto stop = request;
    stop["action"] = "stop";
    REQUIRE(invoke_daemon(stop)["ok"] == true);
    auto wait = request;
    wait["action"] = "serve-wait";
    auto shutdown = std::async(std::launch::async, [wait] { return invoke_daemon(wait); });
    REQUIRE(shutdown.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    CHECK(shutdown.get()["state"] == "stopped");
    CHECK_FALSE(std::filesystem::exists(finished_path));

    write_project_file(release_path, "release\n");
    REQUIRE(wait_until([&] { return std::filesystem::exists(finished_path); }));
}

TEST_CASE("queued daemon request can be cancelled before worker readiness")
{
    auto request = context(unique_build("cancel"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto work_request = request;
    work_request["action"] = "request";
    work_request["requestId"] = "cancel-me";
    work_request["method"] = "future-worker-command";
    work_request["cancelAfterMs"] = 20;
    const auto cancelled = invoke_daemon(work_request);
    CHECK(cancelled["ok"] == false);
    CHECK(cancelled["requestId"] == "cancel-me");
    CHECK(cancelled["cancelled"] == true);

    auto stop_request = request;
    stop_request["action"] = "stop";
    REQUIRE(invoke_daemon(stop_request)["ok"] == true);
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("daemon rejects the superseded direct execution class")
{
    auto request = context(unique_build("direct-cutover"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto work_request = request;
    work_request["action"] = "request";
    work_request["requestId"] = "direct-cutover";
    work_request["method"] = "invoke";
    work_request["payload"] =
        Json(Json::object({{"argv", Json::array({"project", "create", "new"})},
                           {"executionClass", "direct"},
                           {"ownerProjectRoot", nullptr}}));
    const auto rejected = invoke_daemon(work_request);
    CHECK(rejected["ok"] == false);
    CHECK(rejected["error"] == "daemon execution class is unsupported");

    work_request["requestId"] = "direct-owner-cutover";
    work_request["payload"]["ownerProjectRoot"] = "/tmp/retired-direct-owner";
    const auto owner_rejected = invoke_daemon(work_request);
    CHECK(owner_rejected["ok"] == false);
    CHECK(owner_rejected["error"] == "daemon execution class is unsupported");

    work_request["requestId"] = "missing-class-cutover";
    work_request["payload"].erase("executionClass");
    const auto missing_class = invoke_daemon(work_request);
    CHECK(missing_class["ok"] == false);
    CHECK(missing_class["error"] == "daemon execution class is malformed");

    request["action"] = "stop";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("daemon scheduler bounds owners and prioritizes queued Project admission over heavy work")
{
    auto request = scheduler_context(unique_build("global-worker-cap"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableStandbyWorkers"] == 1; }));

    auto projects = temp_runtime_root("scheduler-cap-projects");
    std::vector<std::filesystem::path> roots;
    std::vector<std::future<Json>> owner_results;
    for (int index = 0; index < 8; ++index) {
        const auto root = projects.path / ("project-" + std::to_string(index));
        write_project_file(root / "project.yaml",
                           "schema: noveltea.project.workspace\nschemaVersion: 1\n");
        roots.push_back(root);
        const auto work = owner_request(request, "owner-" + std::to_string(index), root);
        owner_results.push_back(
            std::async(std::launch::async, [work] { return invoke_daemon(work); }));
        REQUIRE(wait_until(
            [&] { return owner_worker_for_root(daemon_status(request), root).has_value(); }));
    }

    const auto saturated = daemon_status(request);
    CHECK(saturated["projectOwnerWorkers"] == 8);
    CHECK(saturated["disposableWorkers"] == 0);
    CHECK(saturated["engineeringWorkerProcesses"] == 8);

    auto heavy_request = disposable_request(request, "queued-heavy");
    auto heavy =
        std::async(std::launch::async, [heavy_request] { return invoke_daemon(heavy_request); });
    CHECK(heavy.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout);

    const auto ninth_root = projects.path / "project-8";
    write_project_file(ninth_root / "project.yaml",
                       "schema: noveltea.project.workspace\nschemaVersion: 1\n");
    const auto ninth_request = owner_request(request, "owner-8", ninth_root);
    auto ninth =
        std::async(std::launch::async, [ninth_request] { return invoke_daemon(ninth_request); });
    REQUIRE(wait_until([&] {
        return noveltea::core::json_access::value_or(daemon_status(request),
                                                     "engineeringQueuedProjectAdmissions", 0) == 1;
    }));
    CHECK_FALSE(owner_worker_for_root(daemon_status(request), ninth_root).has_value());

    const auto first_owner = owner_worker_for_root(daemon_status(request), roots.front());
    REQUIRE(first_owner);
    auto next = request;
    next["action"] = "owner-next";
    next["ownerWorkerId"] = *first_owner;
    const auto first_work = invoke_daemon(next);
    REQUIRE(first_work["ok"] == true);
    REQUIRE(first_work["requestId"] == "owner-0");
    auto complete = request;
    complete["action"] = "owner-complete";
    complete["ownerWorkerId"] = *first_owner;
    complete["token"] = first_work["token"];
    complete["requestOk"] = true;
    complete["result"] = Json(Json::object({{"done", true}}));
    REQUIRE(invoke_daemon(complete)["ok"] == true);
    REQUIRE(owner_results.front().wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    CHECK(owner_results.front().get()["ok"] == true);

    // A saturated Windows host must finish retiring the released process
    // handle before it can admit the queued ninth owner. The priority and
    // worker-count assertions below still prohibit admitting heavy work first.
    REQUIRE(wait_until(
        [&] { return owner_worker_for_root(daemon_status(request), ninth_root).has_value(); },
        std::chrono::seconds(8)));
    const auto admitted = daemon_status(request);
    CHECK(admitted["engineeringWorkerProcesses"] == 8);
    CHECK(admitted["disposableWorkers"] == 0);
    CHECK(admitted["disposableQueuedJobs"] == 1);
    CHECK(heavy.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout);

    for (std::size_t index = 1; index < roots.size(); ++index) {
        const auto owner = owner_worker_for_root(daemon_status(request), roots[index]);
        REQUIRE(owner);
        next = request;
        next["action"] = "owner-next";
        next["ownerWorkerId"] = *owner;
        const auto owner_work = invoke_daemon(next);
        REQUIRE(owner_work["ok"] == true);
        complete = request;
        complete["action"] = "owner-complete";
        complete["ownerWorkerId"] = *owner;
        complete["token"] = owner_work["token"];
        complete["requestOk"] = true;
        complete["result"] = Json(Json::object({{"done", true}}));
        REQUIRE(invoke_daemon(complete)["ok"] == true);
        REQUIRE(owner_results[index].wait_for(std::chrono::seconds(2)) ==
                std::future_status::ready);
        CHECK(owner_results[index].get()["ok"] == true);
    }

    const auto ninth_owner = owner_worker_for_root(daemon_status(request), ninth_root);
    REQUIRE(ninth_owner);
    next = request;
    next["action"] = "owner-next";
    next["ownerWorkerId"] = *ninth_owner;
    const auto ninth_work = invoke_daemon(next);
    REQUIRE(ninth_work["ok"] == true);
    complete = request;
    complete["action"] = "owner-complete";
    complete["ownerWorkerId"] = *ninth_owner;
    complete["token"] = ninth_work["token"];
    complete["requestOk"] = true;
    complete["result"] = Json(Json::object({{"done", true}}));
    REQUIRE(invoke_daemon(complete)["ok"] == true);
    REQUIRE(ninth.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    CHECK(ninth.get()["ok"] == true);

    REQUIRE(wait_until([&] { return daemon_status(request)["disposableWorkers"] >= 1; }));
    auto status = daemon_status(request);
    auto disposable_ids = disposable_worker_ids(status);
    REQUIRE_FALSE(disposable_ids.empty());
    auto ready = request;
    ready["action"] = "disposable-ready";
    ready["disposableWorkerId"] = disposable_ids.front();
    REQUIRE(invoke_daemon(ready)["ok"] == true);
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableBusyWorkers"] == 1; }));

    auto disposable_next = request;
    disposable_next["action"] = "disposable-next";
    disposable_next["disposableWorkerId"] = disposable_ids.front();
    const auto heavy_work = invoke_daemon(disposable_next);
    REQUIRE(heavy_work["ok"] == true);
    REQUIRE(heavy_work["requestId"] == "queued-heavy");
    auto disposable_complete = request;
    disposable_complete["action"] = "disposable-complete";
    disposable_complete["disposableWorkerId"] = disposable_ids.front();
    disposable_complete["token"] = heavy_work["token"];
    disposable_complete["requestOk"] = true;
    disposable_complete["result"] = Json(Json::object({{"done", true}}));
    REQUIRE(invoke_daemon(disposable_complete)["ok"] == true);
    REQUIRE(heavy.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    CHECK(heavy.get()["ok"] == true);

    REQUIRE(wait_until([&] {
        const auto current = daemon_status(request);
        return current["disposableStandbyWorkers"] == 1 &&
               current["engineeringWorkerProcesses"].as<std::size_t>() <= 8;
    }));

    request["action"] = "serve-abort";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE(
    "daemon scheduler replenishes standbys and cleans up cancelled or crashed disposable workers")
{
    auto request = scheduler_context(unique_build("disposable-lifecycle"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableStandbyWorkers"] == 1; }));

    auto status = daemon_status(request);
    auto ids = disposable_worker_ids(status);
    REQUIRE(ids.size() == 1);
    auto ready = request;
    ready["action"] = "disposable-ready";
    ready["disposableWorkerId"] = ids.front();
    REQUIRE(invoke_daemon(ready)["ok"] == true);

    auto extra = request;
    extra["action"] = "serve-start-extra-disposable-for-tests";
    const auto extra_started = invoke_daemon(extra);
    REQUIRE(extra_started["ok"] == true);
    ready["disposableWorkerId"] = extra_started["workerId"];
    REQUIRE(invoke_daemon(ready)["ok"] == true);
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableStandbyWorkers"] == 2; }));
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableWorkers"] == 1; },
                       std::chrono::seconds(2)));

    status = daemon_status(request);
    ids = disposable_worker_ids(status);
    REQUIRE(ids.size() == 1);
    const auto cancelled_worker = ids.front();
    auto cancelled_request = disposable_request(request, "cancelled-heavy");
    auto cancelled = std::async(std::launch::async,
                                [cancelled_request] { return invoke_daemon(cancelled_request); });
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableBusyWorkers"] == 1; }));
    auto next = request;
    next["action"] = "disposable-next";
    next["disposableWorkerId"] = cancelled_worker;
    const auto cancelled_work = invoke_daemon(next);
    REQUIRE(cancelled_work["ok"] == true);
    REQUIRE(cancelled_work["requestId"] == "cancelled-heavy");

    auto cancellation_files = temp_runtime_root("disposable-cancellation-output");
    const auto staged_output = cancellation_files.path / "cancelled.stage";
    auto register_output = request;
    register_output["action"] = "disposable-register-staged-output";
    register_output["disposableWorkerId"] = cancelled_worker;
    register_output["token"] = cancelled_work["token"];
    register_output["stagedOutputPath"] = staged_output.string();
    REQUIRE(invoke_daemon(register_output)["ok"] == true);
    write_project_file(staged_output, "staged");

    auto cancel = request;
    cancel["action"] = "serve-cancel-active-disposable-for-tests";
    cancel["workerId"] = cancelled_worker;
    cancel["token"] = cancelled_work["token"];
    REQUIRE(invoke_daemon(cancel)["ok"] == true);

    REQUIRE(cancelled.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto cancelled_result = cancelled.get();
    CHECK(cancelled_result["ok"] == false);
    CHECK(cancelled_result["cancelled"] == true);
    CHECK(cancelled_result["error"] == "request cancelled");
    REQUIRE(wait_until([&] { return !std::filesystem::exists(staged_output); }));
    REQUIRE(wait_until([&] {
        const auto current = daemon_status(request);
        const auto current_ids = disposable_worker_ids(current);
        return std::find(current_ids.begin(), current_ids.end(), cancelled_worker) ==
                   current_ids.end() &&
               current["disposableStandbyWorkers"] >= 1;
    }));

    status = daemon_status(request);
    for (const auto& worker : status["engineeringDisposableWorkers"].array_range()) {
        if (worker["state"] == "starting") {
            ready = request;
            ready["action"] = "disposable-ready";
            ready["disposableWorkerId"] = worker["workerId"];
            REQUIRE(invoke_daemon(ready)["ok"] == true);
        }
    }

    auto crashed_request = disposable_request(request, "crashed-heavy");
    auto crashed = std::async(std::launch::async,
                              [crashed_request] { return invoke_daemon(crashed_request); });
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableBusyWorkers"] == 1; }));
    status = daemon_status(request);
    std::uint64_t crashed_worker = 0;
    for (const auto& worker : status["engineeringDisposableWorkers"].array_range()) {
        if (worker["state"] == "busy") {
            crashed_worker = worker["workerId"].as<std::uint64_t>();
            break;
        }
    }
    REQUIRE(crashed_worker != 0);
    next = request;
    next["action"] = "disposable-next";
    next["disposableWorkerId"] = crashed_worker;
    const auto crashed_work = invoke_daemon(next);
    REQUIRE(crashed_work["ok"] == true);
    REQUIRE(crashed_work["requestId"] == "crashed-heavy");

    auto crash = request;
    crash["action"] = "serve-simulate-worker-exit-for-tests";
    crash["workerKind"] = "disposable";
    crash["workerId"] = crashed_worker;
    REQUIRE(invoke_daemon(crash)["ok"] == true);
    REQUIRE(crashed.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto crashed_result = crashed.get();
    CHECK(crashed_result["ok"] == false);
    CHECK(crashed_result["error"] == "daemon disposable worker exited unexpectedly");
    REQUIRE(wait_until([&] {
        const auto current = daemon_status(request);
        const auto current_ids = disposable_worker_ids(current);
        return std::find(current_ids.begin(), current_ids.end(), crashed_worker) ==
                   current_ids.end() &&
               current["disposableStandbyWorkers"] >= 1;
    }));

    auto projects = temp_runtime_root("owner-handoff-project");
    const auto root = projects.path / "project";
    write_project_file(root / "project.yaml",
                       "schema: noveltea.project.workspace\nschemaVersion: 1\n");
    auto owner_work_request = owner_request(request, "owner-before-crash", root);
    auto owner_result = std::async(
        std::launch::async, [owner_work_request] { return invoke_daemon(owner_work_request); });
    REQUIRE(wait_until([&] {
        return noveltea::core::json_access::value_or(daemon_status(request), "projectOwnerWorkers",
                                                     0) == 1;
    }));
    status = daemon_status(request);
    REQUIRE(status["engineeringOwners"].size() == 1);
    const auto first_owner = status["engineeringOwners"][0]["workerId"].as<std::uint64_t>();
    auto owner_next = request;
    owner_next["action"] = "owner-next";
    owner_next["ownerWorkerId"] = first_owner;
    const auto first_owner_work = invoke_daemon(owner_next);
    REQUIRE(first_owner_work["ok"] == true);
    auto owner_complete = request;
    owner_complete["action"] = "owner-complete";
    owner_complete["ownerWorkerId"] = first_owner;
    owner_complete["token"] = first_owner_work["token"];
    owner_complete["requestOk"] = true;
    owner_complete["result"] = Json(Json::object({{"done", true}}));
    REQUIRE(invoke_daemon(owner_complete)["ok"] == true);
    REQUIRE(owner_result.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    CHECK(owner_result.get()["ok"] == true);

    crash = request;
    crash["action"] = "serve-simulate-worker-exit-for-tests";
    crash["workerKind"] = "owner";
    crash["workerId"] = first_owner;
    REQUIRE(invoke_daemon(crash)["ok"] == true);
    owner_work_request = owner_request(request, "owner-after-crash", root);
    auto replacement_result = std::async(
        std::launch::async, [owner_work_request] { return invoke_daemon(owner_work_request); });
    REQUIRE(wait_until([&] {
        const auto replacement = owner_worker_for_root(daemon_status(request), root);
        return replacement.has_value() && *replacement != first_owner;
    }));
    status = daemon_status(request);
    std::size_t same_root_owners = 0;
    const auto canonical_root = std::filesystem::canonical(root).string();
    for (const auto& owner : status["engineeringOwners"].array_range())
        if (owner["canonicalRoot"] == canonical_root)
            ++same_root_owners;
    CHECK(same_root_owners == 1);

    const auto replacement_owner = owner_worker_for_root(status, root);
    REQUIRE(replacement_owner);
    owner_next = request;
    owner_next["action"] = "owner-next";
    owner_next["ownerWorkerId"] = *replacement_owner;
    const auto replacement_work = invoke_daemon(owner_next);
    REQUIRE(replacement_work["ok"] == true);
    owner_complete = request;
    owner_complete["action"] = "owner-complete";
    owner_complete["ownerWorkerId"] = *replacement_owner;
    owner_complete["token"] = replacement_work["token"];
    owner_complete["requestOk"] = true;
    owner_complete["result"] = Json(Json::object({{"done", true}}));
    REQUIRE(invoke_daemon(owner_complete)["ok"] == true);
    REQUIRE(replacement_result.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    CHECK(replacement_result.get()["ok"] == true);

    request["action"] = "serve-abort";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("daemon disposable crash recovers registered output publication transactions")
{
    auto request = scheduler_context(unique_build("publication-recovery"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    REQUIRE(wait_until([&] { return daemon_status(request)["disposableStandbyWorkers"] == 1; }));

    auto root = temp_runtime_root("publication-recovery-files");
    const auto output = root.path / "artifact.bin";
    const auto staged = root.path / "artifact.stage";
    const auto backup = root.path / "artifact.backup";
    const auto unrelated_staged = root.path / "artifact.ntpkg";
    const auto transaction = root.path / "artifact.noveltea-publication-transaction.json";
    const auto read_text = [](const std::filesystem::path& value) {
        std::ifstream input(value, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };

    const auto run_phase = [&](std::string_view phase, bool accepted) {
        write_project_file(output, "previous");
        write_project_file(staged, "replacement");
        std::error_code error;
        std::filesystem::remove(backup, error);
        std::filesystem::remove(transaction, error);

        auto status = daemon_status(request);
        auto ids = disposable_worker_ids(status);
        REQUIRE(!ids.empty());
        auto ready = request;
        ready["action"] = "disposable-ready";
        ready["disposableWorkerId"] = ids.front();
        REQUIRE(invoke_daemon(ready)["ok"] == true);

        auto work_request =
            disposable_request(request, std::string("publication-") + std::string(phase));
        auto result =
            std::async(std::launch::async, [work_request] { return invoke_daemon(work_request); });
        REQUIRE(wait_until([&] { return daemon_status(request)["disposableBusyWorkers"] == 1; }));
        status = daemon_status(request);
        std::uint64_t worker_id = 0;
        for (const auto& worker : status["engineeringDisposableWorkers"].array_range())
            if (worker["state"] == "busy") {
                worker_id = worker["workerId"].as<std::uint64_t>();
                break;
            }
        REQUIRE(worker_id != 0);
        auto next = request;
        next["action"] = "disposable-next";
        next["disposableWorkerId"] = worker_id;
        const auto work = invoke_daemon(next);
        REQUIRE(work["ok"] == true);

        auto register_output = request;
        register_output["action"] = "disposable-register-staged-output";
        register_output["disposableWorkerId"] = worker_id;
        register_output["token"] = work["token"];
        register_output["stagedOutputPath"] = unrelated_staged.string();
        REQUIRE(invoke_daemon(register_output)["ok"] == true);
        write_project_file(unrelated_staged, "not-json-package-bytes");
        register_output["stagedOutputPath"] = transaction.string();
        REQUIRE(invoke_daemon(register_output)["ok"] == true);

        Json journal = jsoncons::json::object({
            {"format", "noveltea.output-publication-transaction"},
            {"version", 1},
            {"state", accepted ? "accepted" : "prepared"},
            {"entries", Json::array({jsoncons::json::object({{"finalPath", output.string()},
                                                             {"stagedPath", staged.string()},
                                                             {"backupPath", backup.string()},
                                                             {"hadPrevious", true}})})},
        });
        write_project_file(transaction, noveltea::core::json_access::dump(journal));
        std::filesystem::rename(output, backup);
        if (phase == "activated" || accepted)
            std::filesystem::rename(staged, output);

        auto crash = request;
        crash["action"] = "serve-simulate-worker-exit-for-tests";
        crash["workerKind"] = "disposable";
        crash["workerId"] = worker_id;
        REQUIRE(invoke_daemon(crash)["ok"] == true);
        REQUIRE(result.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        CHECK(result.get()["ok"] == false);
        REQUIRE(wait_until([&] { return !std::filesystem::exists(transaction); }));
        CHECK(std::filesystem::exists(output));
        CHECK(read_text(output) == (accepted ? "replacement" : "previous"));
        CHECK_FALSE(std::filesystem::exists(backup));
        CHECK_FALSE(std::filesystem::exists(staged));
        CHECK_FALSE(std::filesystem::exists(unrelated_staged));
        REQUIRE(
            wait_until([&] { return daemon_status(request)["disposableStandbyWorkers"] >= 1; }));
    };

    run_phase("backed-up", false);
    run_phase("activated", false);
    run_phase("accepted", true);

    request["action"] = "serve-abort";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("daemon Project owner crash rolls back an activated mixed publication")
{
    auto request = scheduler_context(unique_build("mixed-owner-crash"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto files = temp_runtime_root("mixed-owner-crash-files");
    const auto root = files.path / "project";
    write_project_file(root / "project.yaml",
                       "schema: noveltea.project.workspace\nschemaVersion: 1\n");
    const auto output = files.path / "mixed.png";
    const auto staged = files.path / "mixed.stage";
    const auto backup = files.path / "mixed.backup";
    const auto transaction = files.path / "mixed.noveltea-publication-transaction.json";
    write_project_file(output, "previous");
    write_project_file(staged, "replacement");
    write_project_file(
        transaction,
        noveltea::core::json_access::dump(Json(Json::object(
            {{"format", "noveltea.output-publication-transaction"},
             {"version", 1},
             {"state", "prepared"},
             {"entries", Json::array({jsoncons::json::object({{"finalPath", output.string()},
                                                              {"stagedPath", staged.string()},
                                                              {"backupPath", backup.string()},
                                                              {"hadPrevious", true}})})}}))));
    std::filesystem::rename(output, backup);
    std::filesystem::rename(staged, output);

    auto mutation_request = owner_request(request, "mixed-owner-mutation", root, "owner-mutation");
    mutation_request["payload"]["argv"] = Json::array({"comfyui", "__owner-asset-publication"});
    mutation_request["payload"]["internalOperation"] = "comfyui-asset-publication";
    mutation_request["payload"]["internalRequestText"] = "{}";
    mutation_request["payload"]["publicationTransactionPath"] = transaction.string();
    auto mutation = std::async(std::launch::async,
                               [mutation_request] { return invoke_daemon(mutation_request); });
    REQUIRE(wait_until([&] {
        return noveltea::core::json_access::value_or(daemon_status(request), "projectOwnerWorkers",
                                                     0) == 1;
    }));
    const auto owner_status = daemon_status(request);
    REQUIRE(owner_status["engineeringOwners"].size() == 1);
    const auto owner_id = owner_status["engineeringOwners"][0]["workerId"].as<std::uint64_t>();
    auto next = request;
    next["action"] = "owner-next";
    next["ownerWorkerId"] = owner_id;
    const auto work = invoke_daemon(next);
    REQUIRE(work["ok"] == true);
    REQUIRE(work["payload"]["internalOperation"] == "comfyui-asset-publication");

    auto crash = request;
    crash["action"] = "serve-simulate-worker-exit-for-tests";
    crash["workerKind"] = "owner";
    crash["workerId"] = owner_id;
    REQUIRE(invoke_daemon(crash)["ok"] == true);
    REQUIRE(mutation.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    CHECK(mutation.get()["ok"] == false);
    REQUIRE(wait_until([&] { return !std::filesystem::exists(transaction); }));
    REQUIRE(std::filesystem::exists(output));
    std::ifstream input(output, std::ios::binary);
    const std::string contents((std::istreambuf_iterator<char>(input)),
                               std::istreambuf_iterator<char>());
    CHECK(contents == "previous");
    CHECK_FALSE(std::filesystem::exists(backup));
    CHECK_FALSE(std::filesystem::exists(staged));

    request["action"] = "serve-abort";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("queued daemon request IDs are scoped to each client connection")
{
    auto request = context(unique_build("request-id-scope"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto work_request = request;
    work_request["action"] = "request";
    work_request["requestId"] = "shared-id";
    work_request["method"] = "future-worker-command";
    auto first =
        std::async(std::launch::async, [work_request]() { return invoke_daemon(work_request); });
    auto second =
        std::async(std::launch::async, [work_request]() { return invoke_daemon(work_request); });
    CHECK(first.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout);
    CHECK(second.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout);

    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    for (int index = 0; index < 2; ++index) {
        request["action"] = "serve-next";
        const auto next = invoke_daemon(request);
        REQUIRE(next["ok"] == true);
        CHECK(next["requestId"] == "shared-id");
        request["action"] = "serve-complete";
        request["token"] = next["token"];
        request["requestOk"] = true;
        request["result"] = Json(Json::object({{"index", index}}));
        REQUIRE(invoke_daemon(request)["ok"] == true);
    }
    REQUIRE(first.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    REQUIRE(second.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    for (const auto result : {first.get(), second.get()}) {
        CHECK(result["ok"] == true);
        CHECK(result["requestId"] == "shared-id");
    }

    request.erase("token");
    request.erase("requestOk");
    request.erase("result");
    request["action"] = "stop";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("active daemon request observes client cancellation")
{
    auto request = context(unique_build("active-cancel"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto work_request = request;
    work_request["action"] = "request";
    work_request["requestId"] = "active-cancel";
    work_request["method"] = "work";
    work_request["payload"] = Json(Json::object({{"argv", Json::array({"validate"})}}));
    work_request["cancelAfterMs"] = 20;
    auto pending =
        std::async(std::launch::async, [work_request]() { return invoke_daemon(work_request); });

    request["action"] = "serve-next";
    const auto next = invoke_daemon(request);
    REQUIRE(next["ok"] == true);
    REQUIRE(next["stopped"] == false);
    CHECK(next["payload"] == work_request["payload"]);

    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    request["action"] = "serve-cancelled";
    request["token"] = next["token"];
    const auto cancelled = invoke_daemon(request);
    REQUIRE(cancelled["ok"] == true);
    CHECK(cancelled["active"] == true);
    CHECK(cancelled["cancelled"] == true);

    request["action"] = "serve-complete";
    request["requestOk"] = false;
    request["result"] = nullptr;
    request["error"] = "request cancelled";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    REQUIRE(pending.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto result = pending.get();
    CHECK(result["ok"] == false);
    CHECK(result["error"] == "request cancelled");

    request.erase("token");
    request.erase("requestOk");
    request.erase("result");
    request.erase("error");
    request["action"] = "stop";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("local ScriptC fallback observes process cancellation")
{
    auto request = context(unique_build("local-cancel"));
    request["action"] = "local-cancel-start";
    const auto started = invoke_daemon(request);
    REQUIRE(started["ok"] == true);
    CHECK(started["cancelled"] == false);

    std::raise(SIGINT);
    request["action"] = "local-cancelled";
    const auto cancelled = invoke_daemon(request);
    REQUIRE(cancelled["ok"] == true);
    CHECK(cancelled["active"] == true);
    CHECK(cancelled["cancelled"] == true);

    request["action"] = "local-cancel-stop";
    const auto stopped = invoke_daemon(request);
    REQUIRE(stopped["ok"] == true);
    CHECK(stopped["cancelled"] == true);

    request["action"] = "local-cancelled";
    const auto inactive = invoke_daemon(request);
    REQUIRE(inactive["ok"] == true);
    CHECK(inactive["active"] == false);
    CHECK(inactive["cancelled"] == false);
}

TEST_CASE("daemon client accepts streamed events before the final result")
{
    auto request = context(unique_build("stream-events"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto work_request = request;
    work_request["action"] = "request";
    work_request["requestId"] = "stream-events";
    work_request["method"] = "work";
    auto pending =
        std::async(std::launch::async, [work_request]() { return invoke_daemon(work_request); });

    request["action"] = "serve-next";
    const auto next = invoke_daemon(request);
    REQUIRE(next["ok"] == true);
    REQUIRE(next["stopped"] == false);

    request["action"] = "serve-event";
    request["token"] = next["token"];
    request["event"] = Json(Json::object({{"type", "stdout"}, {"text", "streamed-event\n"}}));
    const auto streamed = invoke_daemon(request);
    REQUIRE(streamed["ok"] == true);
    CHECK(streamed["delivered"] == true);
    CHECK(pending.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout);

    request.erase("event");
    request["action"] = "serve-complete";
    request["requestOk"] = true;
    request["result"] = Json(Json::object({{"value", 9}}));
    REQUIRE(invoke_daemon(request)["ok"] == true);
    REQUIRE(pending.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto result = pending.get();
    CHECK(result["ok"] == true);
    CHECK(result["result"] == Json(Json::object({{"value", 9}})));

    request.erase("token");
    request.erase("requestOk");
    request.erase("result");
    request["action"] = "stop";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("daemon graceful stop waits for active requests to settle")
{
    auto request = context(unique_build("active-drain"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto work_request = request;
    work_request["action"] = "request";
    work_request["requestId"] = "active-drain";
    work_request["method"] = "work";
    work_request["payload"] = Json(Json::object({{"argv", Json::array({"validate"})}}));
    auto pending =
        std::async(std::launch::async, [work_request]() { return invoke_daemon(work_request); });

    request["action"] = "serve-next";
    const auto next = invoke_daemon(request);
    REQUIRE(next["ok"] == true);
    REQUIRE(next["stopped"] == false);

    auto stop_request = request;
    stop_request.erase("token");
    stop_request["action"] = "stop";
    auto stopping =
        std::async(std::launch::async, [stop_request]() { return invoke_daemon(stop_request); });
    CHECK(stopping.wait_for(std::chrono::milliseconds(80)) == std::future_status::timeout);

    request["action"] = "serve-complete";
    request["token"] = next["token"];
    request["requestOk"] = false;
    request["result"] = nullptr;
    request["error"] = "request cancelled";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    REQUIRE(stopping.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto stopped = stopping.get();
    REQUIRE(stopped["ok"] == true);
    CHECK(stopped["running"] == false);
    REQUIRE(pending.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    (void)pending.get();

    request.erase("token");
    request.erase("requestOk");
    request.erase("result");
    request.erase("error");
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

#if defined(_WIN32)
TEST_CASE("Windows broker close cancels simultaneous pending named-pipe reads and writes",
          "[daemon-duplex][windows-native]")
{
    CHECK(noveltea::tooling::daemon::test_close_cancels_blocked_named_pipe_write());
}

TEST_CASE("daemon Windows stop drains and joins simultaneous waiting clients",
          "[daemon-duplex][windows-native]")
{
    // Each round opens multiple independent named pipes whose pending requests
    // are cancelled by stop. If close waits on a writer's mutex before it cancels
    // that writer's overlapped I/O, these clients can strand serve-wait.
    for (int round = 0; round < 4; ++round) {
        auto request = context(unique_build("pending-client-stop"));
        request["action"] = "serve-start";
        REQUIRE(invoke_daemon(request)["ok"] == true);
        request["action"] = "serve-ready";
        REQUIRE(invoke_daemon(request)["ok"] == true);

        std::vector<std::future<Json>> pending;
        for (int client = 0; client < 8; ++client) {
            auto pending_request = request;
            pending_request["action"] = "request";
            pending_request["requestId"] = "pending-during-stop-" + std::to_string(client);
            pending_request["method"] = "work";
            pending.push_back(std::async(
                std::launch::async, [pending_request] { return invoke_daemon(pending_request); }));
        }
        REQUIRE(wait_until(
            [&] {
                return noveltea::core::json_access::value_or(daemon_status(request),
                                                             "queuedRequests", 0) == pending.size();
            },
            std::chrono::seconds(5)));

        request["action"] = "stop";
        const auto stopped = invoke_daemon(request);
        REQUIRE(stopped["ok"] == true);
        CHECK(stopped["state"] == "stopped");
        for (auto& waiting : pending) {
            REQUIRE(waiting.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
            CHECK(waiting.get()["ok"] == false);
        }

        request["action"] = "serve-wait";
        REQUIRE(invoke_daemon(request)["ok"] == true);
    }
}
#endif

TEST_CASE("daemon idle timeout ignores active and queued work")
{
    auto request = context(unique_build("active-idle"));
    request["daemonIdleMs"] = 60;
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto work_request = request;
    work_request["action"] = "request";
    work_request["requestId"] = "active-idle";
    work_request["method"] = "work";
    auto pending =
        std::async(std::launch::async, [work_request]() { return invoke_daemon(work_request); });

    request["action"] = "serve-next";
    const auto next = invoke_daemon(request);
    REQUIRE(next["ok"] == true);
    REQUIRE(next["stopped"] == false);
    std::this_thread::sleep_for(std::chrono::milliseconds(140));

    auto status_request = request;
    status_request.erase("token");
    status_request["action"] = "status";
    const auto active_status = invoke_daemon(status_request);
    CHECK(active_status["running"] == true);
    CHECK(active_status["state"] == "ready");

    request["action"] = "serve-complete";
    request["token"] = next["token"];
    request["requestOk"] = true;
    request["result"] = Json(Json::object({{"done", true}}));
    REQUIRE(invoke_daemon(request)["ok"] == true);
    REQUIRE(pending.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    (void)pending.get();

    request.erase("token");
    request.erase("requestOk");
    request.erase("result");
    request["action"] = "serve-wait";
    auto waiting = std::async(std::launch::async, [request]() { return invoke_daemon(request); });
    REQUIRE(waiting.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    CHECK(waiting.get()["state"] == "stopped");
}

TEST_CASE("daemon graceful stop waits for transaction critical sections")
{
    auto request = context(unique_build("critical"));
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-enter-critical";
    const auto entered = invoke_daemon(request);
    REQUIRE(entered["ok"] == true);
    CHECK(entered["criticalSections"] == 1);

    auto stop_request = request;
    stop_request["action"] = "stop";
    auto stopping =
        std::async(std::launch::async, [stop_request]() { return invoke_daemon(stop_request); });
    CHECK(stopping.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout);

    request["action"] = "serve-leave-critical";
    const auto left = invoke_daemon(request);
    REQUIRE(left["ok"] == true);
    CHECK(left["criticalSections"] == 0);

    REQUIRE(stopping.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto stopped = stopping.get();
    REQUIRE(stopped["ok"] == true);
    CHECK(stopped["running"] == false);

    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

TEST_CASE("daemon broker expires after internal idle timeout")
{
    auto request = context(unique_build("idle"));
    request["daemonIdleMs"] = 60;
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    const auto started_at = std::chrono::steady_clock::now();
    request["action"] = "serve-wait";
    const auto waited = invoke_daemon(request);
    const auto elapsed = std::chrono::steady_clock::now() - started_at;
    REQUIRE(waited["ok"] == true);
    CHECK(waited["state"] == "stopped");
    CHECK(elapsed < std::chrono::seconds(2));
}

TEST_CASE("daemon idle drain preserves transaction critical sections")
{
    auto request = context(unique_build("idle-critical"));
    request["daemonIdleMs"] = 60;
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-enter-critical";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    request["action"] = "serve-wait";
    auto waiting = std::async(std::launch::async, [request]() { return invoke_daemon(request); });
    CHECK(waiting.wait_for(std::chrono::milliseconds(120)) == std::future_status::timeout);

    request["action"] = "serve-leave-critical";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    REQUIRE(waiting.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto stopped = waiting.get();
    CHECK(stopped["state"] == "stopped");
}

TEST_CASE("daemon idle elapsed time saturates instead of underflowing on concurrent updates")
{
    using noveltea::tooling::daemon::saturating_elapsed_millis;
    CHECK(saturating_elapsed_millis(1000, 1001) == 0);
    CHECK(saturating_elapsed_millis(0, 1) == 0);
    CHECK(saturating_elapsed_millis(1000, 1000) == 0);
    CHECK(saturating_elapsed_millis(1250, 1000) == 250);
}

TEST_CASE("daemon owner survives tight idle-loop ticks during repeated owner completions")
{
    auto request = scheduler_context(unique_build("owner-idle-tick-race"));
    request["daemonIdleMs"] = 120;
    request["projectSessionIdleMs"] = 60'000;
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-ready";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    auto project = temp_runtime_root("owner-idle-tick-project");
    write_project_file(project.path / "project.yaml",
                       "schema: noveltea.project.workspace\nschemaVersion: 1\n");

    std::optional<std::uint64_t> owner_id;
    for (int iteration = 0; iteration < 32; ++iteration) {
        const auto work =
            owner_request(request, "owner-tick-" + std::to_string(iteration), project.path);
        auto pending = std::async(std::launch::async, [work] { return invoke_daemon(work); });
        if (!owner_id) {
            REQUIRE(wait_until([&] {
                owner_id = owner_worker_for_root(daemon_status(request), project.path);
                return owner_id.has_value();
            }));
        }

        auto next = request;
        next["action"] = "owner-next";
        next["ownerWorkerId"] = *owner_id;
        Json taken;
        REQUIRE(wait_until([&] {
            taken = invoke_daemon(next);
            return noveltea::core::json_access::value_or(taken, "ok", false) &&
                   !noveltea::core::json_access::value_or(taken, "idle", false) &&
                   !noveltea::core::json_access::value_or(taken, "stopped", false);
        }));

        auto complete = request;
        complete["action"] = "owner-complete";
        complete["ownerWorkerId"] = *owner_id;
        complete["token"] = taken["token"];
        complete["requestOk"] = true;
        complete["result"] = Json::array({0, "{}", ""});
        REQUIRE(invoke_daemon(complete)["ok"] == true);

        REQUIRE(pending.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        REQUIRE(pending.get()["ok"] == true);
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

    const auto status = daemon_status(request);
    CHECK(status["running"] == true);
    CHECK(status["state"] == "ready");
    CHECK(status["projectOwnerWorkers"] == 1);
    CHECK(owner_worker_for_root(status, project.path) == owner_id);
    CHECK(status["engineeringCounters"]["ownerRetirements"] == 0);

    auto stop = request;
    stop["action"] = "stop";
    REQUIRE(invoke_daemon(stop)["ok"] == true);
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}

#if defined(_WIN32)
TEST_CASE("daemon ensure does not spend the startup budget probing an absent endpoint")
{
    auto runtime = temp_runtime_root("ensure-fast");
    std::filesystem::create_directories(runtime.path);
    auto request = context(unique_build("ensure-fast"));
    request["runtimeRoot"] = runtime.path.generic_string();
    request["action"] = "ensure";
    request["executablePath"] = (runtime.path / "missing-daemon.exe").string();
    request["startupTimeoutMs"] = 10000;

    const auto started = std::chrono::steady_clock::now();
    const auto rejected = invoke_daemon(request);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    REQUIRE(rejected["ok"] == false);
    CHECK(rejected["error"] == "failed to spawn daemon process");
    CHECK(elapsed < std::chrono::seconds(5));
}
#endif

#if !defined(_WIN32)
TEST_CASE("daemon ensure bounds hung status I/O by the startup deadline")
{
    auto runtime = temp_runtime_root("hung-status");
    std::filesystem::create_directories(runtime.path);
    auto request = context(unique_build("hung-status"));
    request["runtimeRoot"] = runtime.path.generic_string();
    request["action"] = "ensure";
    request["executablePath"] = "/bin/false";
    request["startupTimeoutMs"] = 80;

    const auto identity = noveltea::tooling::daemon::endpoint_identity(
        request["build"].as<std::string>(), request["protocol"].as<std::uint32_t>());
    const auto socket_path = runtime.path / ("daemon-" + identity + ".sock");
    const auto lifetime_path = runtime.path / ("daemon-" + identity + ".live.lock");
    const auto listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
    REQUIRE(listener >= 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const auto socket_text = socket_path.string();
    REQUIRE(socket_text.size() < sizeof(address.sun_path));
    std::memcpy(address.sun_path, socket_text.c_str(), socket_text.size() + 1);
    REQUIRE(::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0);
    REQUIRE(::listen(listener, 1) == 0);

    const auto lifetime = ::open(lifetime_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    REQUIRE(lifetime >= 0);
    REQUIRE(::flock(lifetime, LOCK_EX | LOCK_NB) == 0);

    std::thread hung([listener] {
        const auto connection = ::accept(listener, nullptr, nullptr);
        if (connection >= 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(350));
            ::close(connection);
        }
    });
    const auto started = std::chrono::steady_clock::now();
    const auto rejected = invoke_daemon(request);
    const auto elapsed = std::chrono::steady_clock::now() - started;
    CHECK(rejected["ok"] == false);
    CHECK(elapsed < std::chrono::milliseconds(250));

    ::shutdown(listener, SHUT_RDWR);
    ::close(listener);
    hung.join();
    ::flock(lifetime, LOCK_UN);
    ::close(lifetime);
}

TEST_CASE("daemon startup refuses to unlink an endpoint with live ownership")
{
    auto runtime = temp_runtime_root("live-endpoint");
    std::filesystem::create_directories(runtime.path);
    auto request = context(unique_build("live-endpoint"));
    request["runtimeRoot"] = runtime.path.generic_string();
    const auto identity = noveltea::tooling::daemon::endpoint_identity(
        request["build"].as<std::string>(), request["protocol"].as<std::uint32_t>());
    const auto socket_path = runtime.path / ("daemon-" + identity + ".sock");
    const auto lifetime_path = runtime.path / ("daemon-" + identity + ".live.lock");

    const auto socket_handle = ::socket(AF_UNIX, SOCK_STREAM, 0);
    REQUIRE(socket_handle >= 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const auto socket_text = socket_path.string();
    REQUIRE(socket_text.size() < sizeof(address.sun_path));
    std::memcpy(address.sun_path, socket_text.c_str(), socket_text.size() + 1);
    REQUIRE(::bind(socket_handle, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) ==
            0);
    ::close(socket_handle);

    const auto lifetime_handle = ::open(lifetime_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    REQUIRE(lifetime_handle >= 0);
    REQUIRE(::flock(lifetime_handle, LOCK_EX | LOCK_NB) == 0);

    request["action"] = "ensure";
    request["executablePath"] = "/bin/false";
    request["startupTimeoutMs"] = 50;
    const auto rejected = invoke_daemon(request);
    CHECK(rejected["ok"] == false);
    CHECK(rejected["error"] == "refusing unsafe daemon endpoint takeover");
    CHECK(std::filesystem::is_socket(socket_path));

    ::flock(lifetime_handle, LOCK_UN);
    ::close(lifetime_handle);
}

TEST_CASE("daemon Unix runtime root rejects symlink takeover")
{
    auto runtime = temp_runtime_root("symlink");
    std::filesystem::create_directories(runtime.path);
    const auto target = runtime.path / "target";
    const auto link = runtime.path / "runtime-link";
    std::filesystem::create_directory(target);
    std::filesystem::create_directory_symlink(target, link);

    auto request = context(unique_build("symlink"));
    request["runtimeRoot"] = link.generic_string();
    request["action"] = "serve-start";
    const auto rejected = invoke_daemon(request);
    CHECK(rejected["ok"] == false);
    CHECK(rejected["error"] == "daemon runtime directory is not owned by the current user");
}

TEST_CASE("daemon Unix endpoint is private to the current user")
{
    auto runtime = temp_runtime_root("permissions");
    auto request = context(unique_build("permissions"));
    request["runtimeRoot"] = runtime.path.generic_string();
    request["action"] = "serve-start";
    REQUIRE(invoke_daemon(request)["ok"] == true);

    struct stat directory_info {};
    REQUIRE(::lstat(runtime.path.c_str(), &directory_info) == 0);
    CHECK(directory_info.st_uid == geteuid());
    CHECK((directory_info.st_mode & 0077) == 0);

    const auto identity = noveltea::tooling::daemon::endpoint_identity(
        request["build"].as<std::string>(), request["protocol"].as<std::uint32_t>());
    const auto socket_path = runtime.path / ("daemon-" + identity + ".sock");
    struct stat socket_info {};
    REQUIRE(::lstat(socket_path.c_str(), &socket_info) == 0);
    CHECK(S_ISSOCK(socket_info.st_mode));
    CHECK(socket_info.st_uid == geteuid());
    CHECK((socket_info.st_mode & 0077) == 0);

    request["action"] = "stop";
    REQUIRE(invoke_daemon(request)["ok"] == true);
    request["action"] = "serve-wait";
    REQUIRE(invoke_daemon(request)["ok"] == true);
}
#endif
