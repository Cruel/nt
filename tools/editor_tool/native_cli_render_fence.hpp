#pragma once

// Shared output-path safety checks and Project source reproof fences for `render`, `capture` and
// `review`. Separated from native_cli_render_protocol.hpp to keep that header free of
// Project-authoring dependencies.
#include "native_cli_paths.hpp"
#include "native_cli_render_protocol.hpp"
#include "native_focused_preview_preparation.hpp"

#include <noveltea/core/json_access.hpp>
#include <noveltea/core/player_bootstrap.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <cerrno>
#include <sys/stat.h>
#endif

namespace noveltea::cli::render_fence {
namespace fs = std::filesystem;
using Json = jsoncons::json;
namespace json_access = core::json_access;
using namespace render_transport;

inline std::string fence_sha256(std::string_view bytes)
{
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

// Replacing a folder deletes everything in it, so it must not contain a local input.
template <typename Target>
inline void reject_destination_local_files(const Target& destination,
                                           const std::vector<std::string>& local_args)
{
    for (const auto& argument : local_args) {
        if (argument.empty())
            continue;
        const auto path = native_path_from_utf8(argument);
        std::vector<fs::path> starts{fs::absolute(path).lexically_normal()};
        std::error_code error;
        const auto canonical = fs::canonical(path, error);
        if (!error)
            starts.push_back(canonical);
        for (const auto& start : starts) {
            for (auto parent = start;; parent = parent.parent_path()) {
                if (destination.aliases(parent))
                    fail(5, "render.destination",
                         "Output folder contains a local input: " + argument);
                if (parent == parent.parent_path())
                    break;
            }
        }
    }
}

template <typename Target>
inline void reject_destination_sources(const Target& destination, const fs::path& root,
                                       const Json& revisions)
{
    if (root.empty())
        return;
    // Filesystems may fold case or expose an alternate spelling of a directory.
    // Prove containment by identity as well as by lexical path.
    auto relative = destination.path.lexically_relative(root);
    if (relative.empty() || *relative.begin() == "..") {
        fs::path suffix = destination.path.filename();
        for (auto parent = destination.path.parent_path(); !parent.empty();) {
            std::error_code error;
            if (fs::equivalent(parent, root, error) && !error) {
                relative = suffix;
                break;
            }
            if (parent == parent.root_path())
                break;
            suffix = parent.filename() / suffix;
            parent = parent.parent_path();
        }
    }
    if (!relative.empty() && *relative.begin() != "..") {
        auto first = path_text(*relative.begin());
#if defined(_WIN32) || defined(__APPLE__)
        for (auto& c : first)
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
#endif
        const auto generic = relative.generic_u8string();
        if (first == "project.yaml" || first == "traits.yaml" || first == "editor.yaml" ||
            first == "typography.yaml" || first == "records" || first == "assets" ||
            first == "i18n" || first == "shaders" || first == "support" || first == ".noveltea" ||
            first == ".git" || revisions.contains(std::string(generic.begin(), generic.end())))
            fail(5, "render.destination", "Output aliases an authored source or Project cache.");
    }
    // Replacing a folder deletes everything in it, so it must not contain the Project or a source.
    for (auto parent = root;; parent = parent.parent_path()) {
        if (destination.aliases(parent))
            fail(5, "render.destination", "Output folder contains the Project.");
        if (parent == parent.parent_path())
            break;
    }
    for (const auto& [source, revision] : revisions.object_range()) {
        (void)revision;
        for (auto path = native_path_from_utf8(source); !path.empty(); path = path.parent_path())
            if (destination.aliases(root / path))
                fail(5, "render.destination", "Output aliases or contains an admitted source.");
    }
}

inline Json source_proof(const authoring::ProjectSession::FocusedWorkingPreparation& snapshot)
{
    return Json::object({{"projectDigest", fence_sha256(snapshot.project_json)},
                         {"owners", snapshot.owners},
                         {"sourceRevisions", snapshot.source_revisions}});
}

inline bool ignored_project_root_entry(std::string_view name)
{
    return name == ".git" || name == "node_modules" || name == "build" || name == ".cache" ||
           name == ".noveltea";
}

#if defined(__linux__) || defined(__APPLE__)
inline std::pair<std::int64_t, std::int64_t> stat_mtime(const struct stat& info) noexcept
{
#if defined(__APPLE__)
    return {static_cast<std::int64_t>(info.st_mtimespec.tv_sec),
            static_cast<std::int64_t>(info.st_mtimespec.tv_nsec)};
#else
    return {static_cast<std::int64_t>(info.st_mtim.tv_sec),
            static_cast<std::int64_t>(info.st_mtim.tv_nsec)};
#endif
}

inline std::pair<std::int64_t, std::int64_t> stat_ctime(const struct stat& info) noexcept
{
#if defined(__APPLE__)
    return {static_cast<std::int64_t>(info.st_ctimespec.tv_sec),
            static_cast<std::int64_t>(info.st_ctimespec.tv_nsec)};
#else
    return {static_cast<std::int64_t>(info.st_ctim.tv_sec),
            static_cast<std::int64_t>(info.st_ctim.tv_nsec)};
#endif
}

inline std::int64_t wall_clock_ns() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

inline std::int64_t timespec_ns(std::pair<std::int64_t, std::int64_t> ts) noexcept
{
    return ts.first * 1'000'000'000LL + ts.second;
}

inline Json file_stat_fingerprint(const struct stat& info)
{
    const auto [mtime_sec, mtime_nsec] = stat_mtime(info);
    const auto [ctime_sec, ctime_nsec] = stat_ctime(info);
    return Json::array(
        {static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino),
         static_cast<std::int64_t>(info.st_size), mtime_sec, mtime_nsec, ctime_sec, ctime_nsec});
}

// Verify .noveltea/ contains no symlinks or special files (matching
// inventory_project()'s containment check without pinning cache churn).
inline bool noveltea_dir_has_only_regular_entries(const fs::path& root, const Deadline* deadline)
{
    const auto base = root / ".noveltea";
    struct stat root_info {};
    if (lstat(base.c_str(), &root_info) != 0)
        return errno == ENOENT;
    if (S_ISLNK(root_info.st_mode) || !S_ISDIR(root_info.st_mode))
        return false;
    std::vector<fs::path> pending{base};
    while (!pending.empty()) {
        if (deadline)
            deadline->check();
        const auto dir = std::move(pending.back());
        pending.pop_back();
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            struct stat info {};
            if (lstat(it->path().c_str(), &info) != 0 || S_ISLNK(info.st_mode))
                return false;
            if (S_ISDIR(info.st_mode))
                pending.push_back(it->path());
            else if (!S_ISREG(info.st_mode))
                return false;
        }
        if (ec)
            return false;
    }
    return true;
}

struct ScannedEntry {
    std::string name;
    char kind = 'o';
    struct stat info {};
};

inline bool scan_directory_entries(const fs::path& dir, bool is_project_root,
                                   std::vector<ScannedEntry>& out)
{
    out.clear();
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = path_text(it->path().filename());
        if (is_project_root && ignored_project_root_entry(name))
            continue;
        struct stat info {};
        if (lstat(it->path().c_str(), &info) != 0 || S_ISLNK(info.st_mode))
            return false;
        const char kind = S_ISDIR(info.st_mode) ? 'd' : S_ISREG(info.st_mode) ? 'f' : 'o';
        out.push_back({name, kind, info});
    }
    if (ec)
        return false;
    std::sort(out.begin(), out.end(),
              [](const ScannedEntry& a, const ScannedEntry& b) { return a.name < b.name; });
    return true;
}
#endif

// Capture the exact directory membership and ambient file metadata alongside
// pinned closure revisions so post-render reproof can prove unchanged disk
// state without re-opening the Project or rebuilding the full semantic graph.
inline Json capture_reproof_fence(const fs::path& root,
                                  const std::map<std::string, std::string>& source_revisions)
{
    Json fence = Json::object({{"fastReproofEligible", false},
                               {"capturedAtNs", 0},
                               {"extraRevisions", Json::object()},
                               {"directories", Json::object()},
                               {"ambientFiles", Json::object()}});
#if defined(__linux__) || defined(__APPLE__)
    static constexpr const char* required_paths[] = {
        "project.yaml",          "traits.yaml",        "editor.yaml",
        "typography.yaml",       "i18n/project.yaml",  "i18n/messages.yaml",
        "i18n/usage-notes.yaml", "i18n/tracking.yaml", "i18n/orphans.yaml"};
    constexpr std::int64_t racy_window_ns = 50'000'000LL;
    const auto captured_at_ns = wall_clock_ns();
    fence["capturedAtNs"] = captured_at_ns;
    if (!noveltea_dir_has_only_regular_entries(root, nullptr))
        return fence;
    std::set<std::string> pinned_paths;
    for (const auto& [path, _] : source_revisions)
        pinned_paths.insert(path);
    for (const auto* path : required_paths) {
        if (pinned_paths.contains(path))
            continue;
        const auto revision = read_pinned_source_revision_if_present(root, path);
        if (!revision)
            return fence;
        fence["extraRevisions"][path] = *revision;
        pinned_paths.insert(path);
    }
    std::vector<std::string> pending_dirs{""};
    std::vector<ScannedEntry> entries;
    while (!pending_dirs.empty()) {
        const auto rel_dir = std::move(pending_dirs.back());
        pending_dirs.pop_back();
        const auto dir = rel_dir.empty() ? root : (root / native_path_from_utf8(rel_dir));
        if (!scan_directory_entries(dir, rel_dir.empty(), entries))
            return fence;
        Json serialized = Json::array();
        for (const auto& entry : entries) {
            const auto rel_path = rel_dir.empty() ? entry.name : (rel_dir + "/" + entry.name);
            serialized.push_back(Json::array({entry.name, std::string(1, entry.kind)}));
            if (entry.kind == 'd') {
                pending_dirs.push_back(rel_path);
            } else if (entry.kind == 'f' && !pinned_paths.contains(rel_path)) {
                const auto file_ctime_ns = timespec_ns(stat_ctime(entry.info));
                if (captured_at_ns - file_ctime_ns < racy_window_ns) {
                    const auto revision = read_pinned_source_revision_if_present(root, rel_path);
                    if (!revision)
                        return fence;
                    fence["extraRevisions"][rel_path] = *revision;
                    pinned_paths.insert(rel_path);
                } else {
                    fence["ambientFiles"][rel_path] = file_stat_fingerprint(entry.info);
                }
            }
        }
        fence["directories"][rel_dir] = std::move(serialized);
    }
    fence["fastReproofEligible"] = true;
#else
    (void)root;
    (void)source_revisions;
#endif
    return fence;
}

inline bool verify_fast_reproof_fence(const fs::path& root, const Json& fence,
                                      const Deadline* deadline)
{
#if defined(__linux__) || defined(__APPLE__)
    const auto check_deadline = [&] {
        if (deadline)
            deadline->check();
    };
    if (!fence.is_object() || !json_access::value_or(fence, "fastReproofEligible", false) ||
        !fence.contains("capturedAtNs") || !fence.at("capturedAtNs").is_int64() ||
        !fence.contains("extraRevisions") || !fence.at("extraRevisions").is_object() ||
        !fence.contains("directories") || !fence.at("directories").is_object() ||
        !fence.contains("ambientFiles") || !fence.at("ambientFiles").is_object())
        return false;
    if (wall_clock_ns() < fence.at("capturedAtNs").as<std::int64_t>())
        return false;
    if (!noveltea_dir_has_only_regular_entries(root, deadline))
        return false;
    std::map<std::string, std::string> extra_revisions;
    for (const auto& [path, rev] : fence.at("extraRevisions").object_range()) {
        if (!rev.is_string())
            return false;
        extra_revisions.emplace(path, rev.as<std::string>());
    }
    const auto cancelled = [&] { return deadline && deadline->cancelled(); };
    if (!verify_focused_source_revision_map(extra_revisions, root, cancelled)) {
        check_deadline();
        return false;
    }
    std::vector<ScannedEntry> actual;
    for (const auto& [rel_dir, expected] : fence.at("directories").object_range()) {
        check_deadline();
        if (!expected.is_array())
            return false;
        const auto dir = rel_dir.empty() ? root : (root / native_path_from_utf8(rel_dir));
        if (!scan_directory_entries(dir, rel_dir.empty(), actual) ||
            actual.size() != expected.size())
            return false;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            if (!expected[i].is_array() || expected[i].size() != 2 ||
                expected[i][0] != actual[i].name ||
                expected[i][1] != std::string(1, actual[i].kind))
                return false;
        }
    }
    for (const auto& [rel_path, expected_meta] : fence.at("ambientFiles").object_range()) {
        check_deadline();
        struct stat info {};
        const auto file = root / native_path_from_utf8(rel_path);
        if (lstat(file.c_str(), &info) != 0 || !S_ISREG(info.st_mode) ||
            file_stat_fingerprint(info) != expected_meta)
            return false;
    }
    check_deadline();
    return true;
#else
    (void)root;
    (void)fence;
    if (deadline)
        deadline->check();
    return false;
#endif
}

inline void reprove_project_sources(const fs::path& root, const Json& proof, const Json& fence,
                                    const Deadline& deadline,
                                    const std::function<bool()>& fallback_reprove)
{
    deadline.check();
    std::map<std::string, std::string> source_revisions;
    for (const auto& [path, revision] : proof.at("sourceRevisions").object_range())
        source_revisions.emplace(path, revision.as<std::string>());
    const auto cancelled = [&] { return deadline.cancelled(); };
    // Every pinned closure source must still match byte-for-byte; any drift
    // here is guaranteed to fail full reproof, so fail closed immediately.
    if (!verify_focused_source_revision_map(source_revisions, root, cancelled)) {
        deadline.check();
        fail(5, "render.source_drift", "Focused Project source or dependency closure changed.");
    }
    // If all non-closure directories and ambient files are also unchanged,
    // a fresh ProjectSession admission is mathematically guaranteed to yield
    // the identical proof. Otherwise fall back to the full supervised reproof.
    if (verify_fast_reproof_fence(root, fence, &deadline))
        return;
    const bool ok = fallback_reprove();
    deadline.check();
    if (!ok)
        fail(5, "render.source_drift", "Focused Project source or dependency closure changed.");
}

} // namespace noveltea::cli::render_fence
