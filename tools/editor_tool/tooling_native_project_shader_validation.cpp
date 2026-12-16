#include "tooling_native_project_shader_validation.hpp"
#include <noveltea/core/json_access.hpp>

#include "tooling_native.hpp"
#include "native_compiled_project.hpp"

#include "../project_authoring/material_semantics.hpp"
#include "../project_authoring/platform_source_monitor.hpp"
#include "../project_authoring/source_authority.hpp"
#include "../project_authoring/validation_work_instrumentation.hpp"

#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/render/shader_compiler.hpp>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <poll.h>
#include <signal.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/wait.h>
#endif

#if defined(_WIN32)
#include <Windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace noveltea::tooling {
namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
namespace fs = std::filesystem;

// Embedded shaderc prints raw diagnostics to stdout. The daemon, like the
// standalone CLI, must never mix those bytes with its JSON transport.
struct SuppressCompilerStdout {
    int saved = -1;
    SuppressCompilerStdout()
    {
        std::fflush(stdout);
#if defined(_WIN32)
        // A detached Windows daemon may have no CRT stdout FILE descriptor
        // (_fileno(stdout) == -2), although the native dispatch capture has
        // installed a valid fd 1. Silence that captured descriptor directly.
        constexpr int output_fd = 1;
        saved = _dup(output_fd);
        const auto sink = _open("NUL", _O_WRONLY);
        const auto redirected = saved >= 0 && sink >= 0 ? _dup2(sink, output_fd) : -1;
        if (sink >= 0)
            _close(sink);
#else
        saved = dup(fileno(stdout));
        const auto sink = open("/dev/null", O_WRONLY);
        const auto redirected = saved >= 0 && sink >= 0 ? dup2(sink, fileno(stdout)) : -1;
        if (sink >= 0)
            close(sink);
#endif
        if (redirected < 0) {
#if defined(_WIN32)
            if (saved >= 0)
                _close(saved);
#else
            if (saved >= 0)
                close(saved);
#endif
            throw std::runtime_error("Could not isolate resident shader compiler output.");
        }
    }
    ~SuppressCompilerStdout()
    {
        std::fflush(stdout);
#if defined(_WIN32)
        _dup2(saved, 1);
        _close(saved);
#else
        dup2(saved, fileno(stdout));
        close(saved);
#endif
    }
};

[[nodiscard]] bool is_project_shader(std::string_view identity)
{
    return identity.starts_with("project:/shaders/");
}

[[nodiscard]] std::string project_shader_path(std::string_view identity)
{
    return std::string(identity.substr(std::string_view("project:/").size()));
}

[[nodiscard]] std::map<std::string, std::string>
shader_inventory(const std::map<std::string, std::string>& revisions)
{
    std::map<std::string, std::string> result;
    for (const auto& [path, revision] : revisions)
        if (path.starts_with("shaders/"))
            result.emplace(path, revision);
    return result;
}

[[nodiscard]] bool deterministic_failure(const Json& response)
{
    if (!json_access::value_or(response, "ok", false) ||
        json_access::value_or(response, "success", true) ||
        !(response.contains("outputs") ? response.at("outputs") : Json(Json::array())).empty())
        return false;
    const std::set<std::string> deterministic = {
        "invalid_variant",   "invalid_source_path",        "unsafe_include_path",
        "missing_source",    "missing_varying_definition", "compiler_failed",
        "contract_violation"};
    const auto& diagnostics =
        (response.contains("diagnostics") ? response.at("diagnostics") : Json(Json::array()));
    return !diagnostics.empty() &&
           std::all_of(diagnostics.array_range().begin(), diagnostics.array_range().end(),
                       [&](const Json& diagnostic) {
                           return diagnostic.is_object() &&
                                  json_access::value_or(diagnostic, "severity", std::string("")) ==
                                      "error" &&
                                  deterministic.contains(
                                      json_access::value_or(diagnostic, "code", std::string("")));
                       });
}

[[nodiscard]] fs::path working_shader_root(const fs::path& root)
{
    return root / ".noveltea/cache/editor-working-shaders";
}

[[nodiscard]] bool below(const fs::path& base, const fs::path& path)
{
    const auto relative = path.lexically_relative(base);
    return !relative.empty() && relative != "." && !relative.is_absolute() &&
           *relative.begin() != ".." && relative == relative.lexically_normal();
}

[[nodiscard]] bool safe_working_shader_root(const fs::path& root)
{
    auto cursor = root;
    for (const auto& part : fs::path(".noveltea/cache/editor-working-shaders")) {
        cursor /= part;
        std::error_code error;
        const auto status = fs::symlink_status(cursor, error);
        if (error && error != std::errc::no_such_file_or_directory)
            return false;
        if (fs::exists(status) && !fs::is_directory(status))
            return false;
    }
    // Scratch toolchain and compiler manifests also need containment, not just binaries.
    std::error_code error;
    const auto scratch = working_shader_root(root);
    if (!fs::exists(scratch, error))
        return !error;
    for (fs::recursive_directory_iterator it(scratch, error), end; !error && it != end;
         it.increment(error))
        if (fs::is_symlink(it->symlink_status(error)) || error)
            return false;
    return !error;
}

// Serializes only working shader cache writers, never the saved validator.
// The lock is persistent so a crashed worker cannot leave a stale ownership
// marker, and a second worker cannot reclaim an active staging directory.
class WorkingCacheLock {
public:
    explicit WorkingCacheLock(const fs::path& root)
    {
        if (!safe_working_shader_root(root))
            throw std::runtime_error("Unsafe working shader cache root.");
        const auto scratch = working_shader_root(root);
        fs::create_directories(scratch);
        const auto path = scratch / "working-cache.lock";
#if defined(_WIN32)
        handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle_ != INVALID_HANDLE_VALUE) {
            BY_HANDLE_FILE_INFORMATION info{};
            if (GetFileInformationByHandle(handle_, &info) &&
                !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                GetFileType(handle_) == FILE_TYPE_DISK &&
                LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &overlapped_))
                return;
            CloseHandle(handle_);
        }
#else
        fd_ = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd_ >= 0) {
            struct stat status {};
            if (fstat(fd_, &status) == 0 && S_ISREG(status.st_mode)) {
                int result;
                do {
                    result = flock(fd_, LOCK_EX);
                } while (result != 0 && errno == EINTR);
                if (result == 0)
                    return;
            }
            close(fd_);
        }
#endif
        throw std::runtime_error("Cannot acquire isolated working shader cache lock.");
    }
    ~WorkingCacheLock()
    {
#if defined(_WIN32)
        UnlockFileEx(handle_, 0, 1, 0, &overlapped_);
        CloseHandle(handle_);
#else
        close(fd_);
#endif
    }
    WorkingCacheLock(const WorkingCacheLock&) = delete;
    WorkingCacheLock& operator=(const WorkingCacheLock&) = delete;

private:
#if defined(_WIN32)
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    OVERLAPPED overlapped_{};
#else
    int fd_ = -1;
#endif
};

void reclaim_locked(const fs::path& root)
{
    const auto scratch = working_shader_root(root);
    if (!safe_working_shader_root(root))
        throw std::runtime_error("Unsafe working shader cache root.");
    fs::remove_all(scratch / "staging");
    constexpr std::uintmax_t budget = 256u * 1024 * 1024;
    std::uintmax_t size = 0;
    for (const auto& entry : fs::recursive_directory_iterator(scratch)) {
        if (!entry.is_regular_file())
            continue;
        const auto bytes = entry.file_size();
        if (bytes > budget - size) {
            // This is disposable evidence. Clearing whole cache families
            // avoids retaining a manifest that points to pruned outputs.
            for (const auto& child : fs::directory_iterator(scratch))
                if (child.path().filename() != "working-cache.lock")
                    fs::remove_all(child.path());
            return;
        }
        size += bytes;
    }
}

// A cache hit never trusts file metadata alone. This is the same SHA-256
// output-integrity gate used by the native shaderc manifest on disk hits.
[[nodiscard]] bool binary_current(const fs::path& root, const Json& output, bool working)
{
    if (!output.is_object() || !output.contains("outputPath") ||
        !output.at("outputPath").is_string() || !output.contains("byteHash") ||
        !output.at("byteHash").is_string() || !output.contains("byteSize") ||
        !output.at("byteSize").is_uint64())
        return false;
    const fs::path path(output.at("outputPath").as<std::string>());
    if (!below(root / ".noveltea/build", path) &&
        !(working && below(working_shader_root(root) / "output", path)))
        return false;
    auto current = root;
    for (const auto& part : path.lexically_relative(root)) {
        current /= part;
        std::error_code ec;
        if (fs::is_symlink(fs::symlink_status(current, ec)) || ec)
            return false;
    }
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec ||
        fs::file_size(path, ec) != output.at("byteSize").as<std::uint64_t>() || ec)
        return false;
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return false;
    const std::string bytes{std::istreambuf_iterator<char>{input},
                            std::istreambuf_iterator<char>{}};
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::ShaderProofReads>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FileByteReads>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FileBytesRead>(
        bytes.size());
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::ShaderBytesRead>(
        bytes.size());
    if (input.bad() || bytes.size() != output.at("byteSize").as<std::uint64_t>())
        return false;
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::ShaderProofHashes>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::ContentHashes>();
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::ContentBytesHashed>(bytes.size());
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::ShaderBytesHashed>(
        bytes.size());
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size()))) ==
           output.at("byteHash").as<std::string>();
}

[[nodiscard]] bool source_matches(const std::map<std::string, std::string>& dependencies,
                                  const std::map<std::string, std::string>& current)
{
    for (const auto& [path, revision] : dependencies) {
        const auto found = current.find(path);
        if (found == current.end() ? revision != "absent" : found->second != revision)
            return false;
    }
    return true;
}

[[nodiscard]] bool file_hash_matches(const fs::path& path, const std::string& expected,
                                     std::string_view source_revision = {})
{
    std::error_code ec;
    auto cursor = path.root_path();
    for (const auto& component : path.relative_path()) {
        cursor /= component;
        if (fs::is_symlink(fs::symlink_status(cursor, ec)) || ec)
            return false;
    }
    if (!fs::is_regular_file(path, ec) || ec)
        return false;
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return false;
    const std::string contents{std::istreambuf_iterator<char>{input},
                               std::istreambuf_iterator<char>{}};
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::ShaderProofReads>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FileByteReads>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::FileBytesRead>(
        contents.size());
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::ShaderBytesRead>(
        contents.size());
    if (input.bad() || (!source_revision.empty() &&
                        !authoring::source_revision_matches(contents, source_revision)))
        return false;
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::ShaderProofHashes>();
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::ContentHashes>();
    noveltea::authoring::count_validation_work<
        noveltea::authoring::WorkCounter::ContentBytesHashed>(contents.size());
    noveltea::authoring::count_validation_work<noveltea::authoring::WorkCounter::ShaderBytesHashed>(
        contents.size());
    return "sha256:" +
               core::sha256_hex(std::as_bytes(std::span(contents.data(), contents.size()))) ==
           expected;
}

// The compiler materializes immutable engine source blobs into a project-local
// toolchain directory. Do not assume these physical copies are immutable:
// establish their exact location once on a miss, then reprove only the
// individual files on hits (never walk the engine/include tree again).
[[nodiscard]] std::optional<fs::path> locate_engine_dependency(const fs::path& cache_root,
                                                               std::string_view identity,
                                                               const std::string& expected)
{
    constexpr std::string_view prefix = "engine:/";
    if (!identity.starts_with(prefix))
        return std::nullopt;
    const fs::path relative{std::string(identity.substr(prefix.size()))};
    if (relative.empty() || relative.is_absolute() || relative != relative.lexically_normal() ||
        *relative.begin() == "..")
        return std::nullopt;
    const auto toolchains = cache_root / "toolchain" / "noveltea-shaders";
    std::error_code ec;
    if (!fs::is_directory(toolchains, ec) || ec)
        return std::nullopt;
    for (const auto& directory : fs::directory_iterator(toolchains, ec)) {
        if (ec)
            break;
        std::error_code entry_error;
        if (directory.is_symlink(entry_error) || entry_error ||
            !directory.is_directory(entry_error) || entry_error)
            continue;
        const auto candidate = directory.path() / relative;
        if (file_hash_matches(candidate, expected))
            return candidate;
    }
    return std::nullopt;
}

} // namespace

void reclaim_working_shader_cache(const fs::path& root)
{
    if (!fs::exists(working_shader_root(root)))
        return;
    const WorkingCacheLock lock(root);
    reclaim_locked(root);
}

// .noveltea/build and the materialized engine toolchain are not part of the
// Project source observer. Proof reuse requires a separate physical fence;
// checking the saved size/mtime of a binary would miss restored-timestamp edits.
struct MaterialShaderValidationCache::ArtifactProof {
    explicit ArtifactProof(fs::path project_root) : root(std::move(project_root))
    {
#if defined(__linux__)
        fd = ::inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
#elif defined(_WIN32)
        monitor = std::make_unique<authoring::PlatformSourceMonitor>(root / ".noveltea");
#endif
    }
    ~ArtifactProof()
    {
#if defined(__linux__)
        if (fd >= 0)
            ::close(fd);
#endif
    }
    fs::path root;
    bool lost = false;
    // An output or materialized include is trusted only after a successful
    // exact SHA-256 proof under its own live filesystem watch. These proofs
    // outlive a changed shader program, unlike the whole-stage result.
    std::map<fs::path, std::string> verified;
#if defined(__linux__)
    int fd = -1;
    std::set<fs::path> watched;
    std::map<int, std::set<fs::path>> watch_paths;
#elif defined(_WIN32)
    std::unique_ptr<authoring::PlatformSourceMonitor> monitor;
#endif

    bool watch(const fs::path& file)
    {
        if (lost)
            return false;
        const auto relative = file.lexically_relative(root);
        if (relative.empty() || relative.is_absolute() || *relative.begin() != ".noveltea" ||
            relative != relative.lexically_normal())
            return false;
#if defined(__linux__)
        if (fd < 0)
            return false;
        auto cursor = root;
        const auto arm = [&](const fs::path& path) {
            if (watched.contains(path))
                return true;
            constexpr auto mask = IN_ATTRIB | IN_MODIFY | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE |
                                  IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF |
                                  IN_UNMOUNT;
            const auto wd = ::inotify_add_watch(fd, path.c_str(), mask);
            if (wd < 0)
                return false;
            watched.insert(path);
            watch_paths[wd].insert(path);
            return true;
        };
        if (!arm(cursor))
            return false;
        for (const auto& part : relative) {
            cursor /= part;
            if (!arm(cursor))
                return false;
        }
        return true;
#elif defined(_WIN32)
        monitor->protect_source(relative.lexically_relative(".noveltea").generic_string());
        return true;
#else
        (void)file;
        return false; // No verified inode/hard-link fence for external macOS writes.
#endif
    }

    bool drain(bool& changed)
    {
        if (lost)
            return false;
#if defined(__linux__)
        if (fd < 0)
            return false;
        alignas(inotify_event) char buffer[32768];
        for (;;) {
            const auto count = ::read(fd, buffer, sizeof(buffer));
            if (count < 0) {
                if (errno == EINTR)
                    continue;
                if (errno == EAGAIN)
                    return true;
                verified.clear();
                lost = true;
                return false;
            }
            if (count == 0) {
                verified.clear();
                lost = true;
                return false;
            }
            for (std::size_t pos = 0; pos < static_cast<std::size_t>(count);) {
                const auto* event = reinterpret_cast<const inotify_event*>(buffer + pos);
                if (event->mask &
                    (IN_Q_OVERFLOW | IN_IGNORED | IN_UNMOUNT | IN_DELETE_SELF | IN_MOVE_SELF)) {
                    verified.clear();
                    lost = true;
                    return false;
                }
                const auto paths = watch_paths.find(event->wd);
                if (paths == watch_paths.end()) {
                    verified.clear();
                    lost = true;
                    return false;
                }
                for (const auto& watched_path : paths->second) {
                    const auto affected =
                        event->len == 0 ? watched_path : watched_path / event->name;
                    for (auto it = verified.begin(); it != verified.end();) {
                        const auto relative = it->first.lexically_relative(affected);
                        if (it->first == affected ||
                            (!relative.empty() && !relative.is_absolute() &&
                             *relative.begin() != "..")) {
                            changed = true;
                            it = verified.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    // A formerly certified whole-stage proof must also be
                    // invalidated if one of its watched files was changed.
                    if (watched.contains(affected))
                        changed = true;
                }
                pos += sizeof(inotify_event) + event->len;
            }
        }
#elif defined(_WIN32)
        const auto changes = monitor->fence();
        if (!changes.reliable) {
            verified.clear();
            lost = true;
            return false;
        }
        for (const auto& path : changes.paths) {
            const auto absolute = root / ".noveltea" / path;
            changed = true;
            verified.erase(absolute);
        }
        if (!changes.directories.empty()) {
            changed = true;
            verified.clear();
        }
        return true;
#else
        verified.clear();
        return false;
#endif
    }

    bool quiet()
    {
        bool changed = false;
        return drain(changed) && !changed;
    }

    template<class Check>
    bool prove(const fs::path& path, const std::string& digest, Check&& check,
               bool& physically_checked)
    {
        physically_checked = false;
        bool changed = false;
        // The watch precedes any hash. A changed sibling invalidates only its
        // own proof; an overflow or lost watcher invalidates all proofs.
        if (!watch(path) || !drain(changed)) {
            physically_checked = true;
            verified.erase(path);
            return check(); // Unwatched fallback is an independent exact check.
        }
        if (const auto found = verified.find(path);
            found != verified.end() && found->second == digest)
            return true;
        physically_checked = true;
        if (!check()) {
            verified.erase(path);
            return false;
        }
        changed = false;
        if (!drain(changed))
            return false;
        // A concurrent mutation during the read is never eligible for reuse.
        if (changed)
            return false;
        verified.insert_or_assign(path, digest);
        return true;
    }
};

MaterialShaderValidationCache::MaterialShaderValidationCache() = default;
MaterialShaderValidationCache::~MaterialShaderValidationCache() = default;
MaterialShaderValidationCache::MaterialShaderValidationCache(
    MaterialShaderValidationCache&&) noexcept = default;
MaterialShaderValidationCache&
MaterialShaderValidationCache::operator=(MaterialShaderValidationCache&&) noexcept = default;

void MaterialShaderValidationCache::clear()
{
    entries_.clear();
    reflection_entries_.clear();
    discard_certified_stage();
    artifact_proof_.reset();
}

void MaterialShaderValidationCache::discard_certified_stage() { certified_stage_.reset(); }

std::optional<MaterialShaderValidationCache::Stage>
MaterialShaderValidationCache::reuse_certified_stage(
    const fs::path& root, const Json& material_programs, const Json& effective_materials,
    const std::map<std::string, std::string>& source_revisions, bool working)
{
    if (!certified_stage_ || !artifact_proof_ || artifact_proof_->root != root ||
        certified_stage_->working != working || certified_stage_->programs != material_programs ||
        certified_stage_->effective != effective_materials ||
        !source_matches(certified_stage_->dependencies, source_revisions) ||
        !artifact_proof_->quiet()) {
        certified_stage_.reset();
        return std::nullopt;
    }
    Stage stage = certified_stage_->result;
    for (auto& output : stage.compiled["outputs"].array_range())
        output["cacheHit"] = true;
    if (!artifact_proof_->quiet()) {
        certified_stage_.reset();
        return std::nullopt;
    }
    return stage;
}

void MaterialShaderValidationCache::certify_stage(
    const fs::path& root, const Json& material_programs, const Json& effective_materials,
    const std::map<std::string, std::string>& source_revisions, const Stage& stage, Work& work,
    bool working)
{
    certified_stage_.reset();
    if (!json_access::value_or(stage.compiled, "ok", false) ||
        !json_access::value_or(stage.compiled, "success", false))
        return;

    if (!artifact_proof_ || artifact_proof_->root != root || artifact_proof_->lost)
        artifact_proof_ = std::make_unique<ArtifactProof>(root);
    else {
        // Atomic renames over watched outputs or materialized engine includes
        // emit IN_DELETE_SELF/IN_IGNORED on the superseded inode. Drain now
        // and re-arm a fresh watcher before establishing the new stage proof.
        bool stale_events = false;
        if (!artifact_proof_->drain(stale_events))
            artifact_proof_ = std::make_unique<ArtifactProof>(root);
    }
    auto& proof = *artifact_proof_;
    std::map<std::string, std::string> dependencies;
    std::map<fs::path, std::string> engine;
    std::set<std::string> canonical_programs;
    for (const auto& [material, collection] : material_programs.object_range()) {
        (void)material;
        for (const auto& [id, program] : collection.object_range()) {
            // Alias programs share the same canonical compiler request. Only
            // the first program ID is used by the shaderc cache authority.
            if (!canonical_programs.insert(json_access::dump(program)).second)
                continue;
            const auto entry = entries_.find(id + "\n" + json_access::dump(program));
            // A compiler response not admitted to the normal dependency cache
            // (e.g. partial outputs or uncertain dependency revisions) cannot
            // become a broader whole-stage authority either.
            if (entry == entries_.end() || entry->second.failed)
                return;
            for (const auto& [path, revision] : entry->second.source_revisions) {
                const auto [existing, added] = dependencies.emplace(path, revision);
                if (!added && existing->second != revision)
                    return;
            }
            for (const auto& [path, revision] : entry->second.engine_revisions) {
                const auto [existing, added] = engine.emplace(path, revision);
                if (!added && existing->second != revision)
                    return;
            }
        }
    }
    if (!source_matches(dependencies, source_revisions))
        return;
    // Establish notification coverage before hashing; a concurrent write
    // cannot turn a digest checked before watch registration into authority.
    std::map<fs::path, Json> binaries;
    for (const auto& output : stage.compiled.at("outputs").array_range()) {
        if (!output.is_object() || !output.contains("outputPath") ||
            !output.at("outputPath").is_string())
            return;
        const auto [existing, added] =
            binaries.emplace(fs::path(output.at("outputPath").as<std::string>()), output);
        if (!added && ((existing->second.contains("byteHash") ? existing->second.at("byteHash")
                                                              : Json::null()) !=
                           (output.contains("byteHash") ? output.at("byteHash") : Json::null()) ||
                       (existing->second.contains("byteSize") ? existing->second.at("byteSize")
                                                              : Json::null()) !=
                           (output.contains("byteSize") ? output.at("byteSize") : Json::null())))
            return;
    }
    if (binaries.empty())
        return;
    for (const auto& [path, _] : binaries)
        if (!proof.watch(path))
            return;
    for (const auto& [path, _] : engine)
        if (!proof.watch(path))
            return;
    bool changed_before_proof = false;
    // The compiler may have replaced one of the previously watched outputs.
    // Drain those notifications to revoke its old proof; only mutations
    // during or after the new exact proof are publication conflicts.
    if (!proof.drain(changed_before_proof))
        return;
    for (const auto& [path, output] : binaries) {
        bool checked = false;
        if (!proof.prove(
                path, output.at("byteHash").as<std::string>(),
                [&] { return binary_current(root, output, working); }, checked))
            return;
        work.output_proofs += checked;
    }
    for (const auto& [path, digest] : engine) {
        bool checked = false;
        if (!proof.prove(path, digest, [&] { return file_hash_matches(path, digest); }, checked))
            return;
    }
    if (!proof.quiet())
        return;
    // The primary compiler cache remains the source of truth for a miss.
    // This resident shortcut is never serialized into the offline ledger.
    certified_stage_ = CertifiedStage{material_programs, effective_materials,
                                      std::move(dependencies), stage, working};
}

Json MaterialShaderValidationCache::validate(
    const fs::path& root, const Json& material_programs,
    const std::map<std::string, std::string>& source_revisions, Work& work,
    const WorkingShaderSources* working, const std::function<void()>& checkpoint,
    const std::vector<std::string>* variants)
{
    const auto cache_root = working ? working_shader_root(root) : root / ".noveltea/cache";
    const auto output_root = working ? cache_root / "output" : root / ".noveltea/build";
    if (working) {
        for (const auto& [path, bytes] : working->overlays) {
            const auto revision = source_revisions.find(path);
            if (!path.starts_with("shaders/") || revision == source_revisions.end() ||
                !authoring::source_revision_matches(bytes, revision->second))
                throw std::runtime_error("Working shader overlay has no matching source proof.");
        }
        for (const auto& path : working->deletions) {
            if (working->overlays.contains(path))
                continue;
            const auto revision = source_revisions.find(path);
            if (!path.starts_with("shaders/") ||
                (revision != source_revisions.end() && revision->second != "absent"))
                throw std::runtime_error("Working shader deletion has no matching source proof.");
        }
    }
    // Preserve the standalone CLI's canonical-program deduplication and
    // output alias ordering. Compilation itself is owned by the same native
    // shaderc service, not another validator.
    std::map<std::string, std::string> canonical;
    std::map<std::string, std::string> aliases;
    std::map<std::string, Json> programs;
    for (const auto& [material, collection] : material_programs.object_range())
        for (const auto& [id, program] : collection.object_range()) {
            const auto serialized = json_access::dump(program);
            // Public validate historically passes no custom-Material ID
            // overrides to native_material_compile(). Preserve those exact
            // output identities; explicit shader commands keep their naming.
            const auto [found, unique] = canonical.emplace(serialized, id);
            if (unique)
                programs[id] = program;
            aliases[material] = found->second;
        }

    const auto all_shader_revisions = shader_inventory(source_revisions);
    if (!artifact_proof_ || artifact_proof_->root != root || artifact_proof_->lost)
        artifact_proof_ = std::make_unique<ArtifactProof>(root);
    Json result = Json::object({{"ok", true},
                                {"success", true},
                                {"outputs", Json::array()},
                                {"diagnostics", Json::array()}});
    std::unique_ptr<WorkingCacheLock> working_lock;
    struct ShaderMiss {
        std::string id;
        std::string key;
        const Json* program = nullptr;
    };

#if defined(__linux__)
    const auto parallel_cli_executable = [&]() -> std::optional<fs::path> {
        if (const char* disabled = std::getenv("NOVELTEA_DISABLE_PARALLEL_SHADER_COMPILE");
            disabled && *disabled != '\0')
            return std::nullopt;
        std::error_code ec;
        const auto exe = fs::read_symlink("/proc/self/exe", ec);
        if (ec || !fs::is_regular_file(exe, ec) || ec || exe.filename() != "noveltea")
            return std::nullopt;
        return exe;
    };

    const auto compile_misses_parallel =
        [&](const fs::path& cli_exe,
            const std::vector<ShaderMiss>& misses) -> std::map<std::string, Json> {
        std::map<std::string, Json> compiled_by_id;
        const std::size_t hw = std::max<std::size_t>(1, std::thread::hardware_concurrency());
        const std::size_t worker_count =
            std::min<std::size_t>({4, misses.size(), std::max<std::size_t>(1, hw / 2)});
        if (worker_count < 2)
            return compiled_by_id;
        if (!ShaderCompilerService::materialize_embedded_resources(cache_root))
            return compiled_by_id;

        static std::atomic<std::uint64_t> batch_sequence{0};
        const auto batch_id =
            std::to_string(getpid()) + "." + std::to_string(batch_sequence.fetch_add(1));

        std::vector<std::vector<const ShaderMiss*>> shards(worker_count);
        for (std::size_t i = 0; i < misses.size(); ++i)
            shards[i % worker_count].push_back(&misses[i]);

        std::vector<fs::path> shard_manifests;
        shard_manifests.reserve(worker_count);
        struct ShardFileCleanup {
            std::vector<fs::path>* files = nullptr;
            ~ShardFileCleanup()
            {
                if (!files)
                    return;
                for (const auto& file : *files) {
                    std::error_code ignored;
                    fs::remove(file, ignored);
                }
            }
        } shard_cleanup{&shard_manifests};

        struct WorkerProc {
            pid_t pid = -1;
            int stdin_fd = -1;
            int stdout_fd = -1;
            std::string request;
            std::size_t written = 0;
            std::string response;
            bool reaped = false;
            int status = 0;
            bool failed = false;
        };
        std::vector<WorkerProc> workers(worker_count);
        struct WorkerPoolCleanup {
            std::vector<WorkerProc>* pool = nullptr;
            ~WorkerPoolCleanup()
            {
                if (!pool)
                    return;
                for (auto& w : *pool) {
                    if (w.stdin_fd >= 0) {
                        close(w.stdin_fd);
                        w.stdin_fd = -1;
                    }
                    if (w.stdout_fd >= 0) {
                        close(w.stdout_fd);
                        w.stdout_fd = -1;
                    }
                    if (w.pid > 0 && !w.reaped) {
                        (void)kill(w.pid, SIGKILL);
                        int status = 0;
                        while (waitpid(w.pid, &status, 0) < 0 && errno == EINTR) {}
                        w.reaped = true;
                    }
                }
            }
        } pool_cleanup{&workers};

        const Json variant_list =
            variants ? Json(*variants) : Json::array({"glsl-330", "essl-300", "metal"});
        const Json overlay_map = working ? Json(working->overlays) : Json::object();
        const Json deletion_list = working ? Json(working->deletions) : Json::array();

        for (std::size_t i = 0; i < worker_count; ++i) {
            if (checkpoint)
                checkpoint();
            const auto shard_manifest =
                cache_root / "shader-cache" /
                ("manifest.shard." + batch_id + "." + std::to_string(i) + ".json");
            shard_manifests.push_back(shard_manifest);
            Json shard_programs = Json::object();
            for (const auto* miss : shards[i])
                shard_programs[miss->id] = *miss->program;
            const Json request = Json::object(
                {{"perProgramResults", true},
                 {"shaderProject", Json::object({{"schema", "noveltea.shader-source-programs"},
                                                 {"programs", std::move(shard_programs)}})},
                 {"options", Json::object({{"projectRoot", root.string()},
                                           {"outputRoot", output_root.string()},
                                           {"cacheRoot", cache_root.string()},
                                           {"manifestShardPath", shard_manifest.string()},
                                           {"shaderVariants", variant_list},
                                           {"forceRebuild", false},
                                           {"sourceOverlays", overlay_map},
                                           {"deletedSources", deletion_list}})}});
            workers[i].request = json_access::dump(request);

            // Prepare argv before fork so the child runs only async-signal-safe syscalls.
            std::string exe_str = cli_exe.string();
            char arg1[] = "__editor-native";
            char arg2[] = "compile-shaders";
            char* child_argv[] = {exe_str.data(), arg1, arg2, nullptr};

            int in_sock[2]{-1, -1};
            int out_pipe[2]{-1, -1};
            if (socketpair(AF_UNIX, SOCK_STREAM, 0, in_sock) != 0)
                return compiled_by_id;
            if (pipe(out_pipe) != 0) {
                close(in_sock[0]);
                close(in_sock[1]);
                return compiled_by_id;
            }
            for (int fd : {in_sock[0], in_sock[1], out_pipe[0], out_pipe[1]})
                (void)fcntl(fd, F_SETFD, FD_CLOEXEC);

            const pid_t pid = fork();
            if (pid < 0) {
                close(in_sock[0]);
                close(in_sock[1]);
                close(out_pipe[0]);
                close(out_pipe[1]);
                return compiled_by_id;
            }
            if (pid == 0) {
                (void)dup2(in_sock[0], STDIN_FILENO);
                (void)dup2(out_pipe[1], STDOUT_FILENO);
                const int null_fd = open("/dev/null", O_WRONLY);
                if (null_fd >= 0) {
                    (void)dup2(null_fd, STDERR_FILENO);
                    close(null_fd);
                }
                close(in_sock[0]);
                close(in_sock[1]);
                close(out_pipe[0]);
                close(out_pipe[1]);
                execv(exe_str.c_str(), child_argv);
                _exit(127);
            }
            close(in_sock[0]);
            close(out_pipe[1]);
            (void)fcntl(in_sock[1], F_SETFL, O_NONBLOCK);
            (void)fcntl(out_pipe[0], F_SETFL, O_NONBLOCK);
            workers[i].pid = pid;
            workers[i].stdin_fd = in_sock[1];
            workers[i].stdout_fd = out_pipe[0];
        }

        constexpr std::size_t kMaxWorkerResponse = 16u * 1024 * 1024;
        for (;;) {
            if (checkpoint)
                checkpoint();
            std::vector<struct pollfd> fds;
            std::vector<std::pair<std::size_t, bool>> owners;
            for (std::size_t i = 0; i < worker_count; ++i) {
                if (workers[i].stdin_fd >= 0) {
                    fds.push_back({workers[i].stdin_fd, POLLOUT, 0});
                    owners.emplace_back(i, true);
                }
                if (workers[i].stdout_fd >= 0) {
                    fds.push_back({workers[i].stdout_fd, POLLIN, 0});
                    owners.emplace_back(i, false);
                }
            }
            if (fds.empty())
                break;
            const int ready = poll(fds.data(), fds.size(), 20);
            if (ready < 0) {
                if (errno == EINTR)
                    continue;
                return compiled_by_id;
            }
            if (ready == 0)
                continue;
            for (std::size_t k = 0; k < fds.size(); ++k) {
                if (fds[k].revents == 0)
                    continue;
                auto& w = workers[owners[k].first];
                if (owners[k].second) {
                    if (fds[k].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                        close(w.stdin_fd);
                        w.stdin_fd = -1;
                        w.failed = true;
                        continue;
                    }
                    const auto remaining = w.request.size() - w.written;
                    if (remaining > 0) {
                        const ssize_t n =
                            send(w.stdin_fd, w.request.data() + w.written, remaining, MSG_NOSIGNAL);
                        if (n > 0) {
                            w.written += static_cast<std::size_t>(n);
                        } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK &&
                                   errno != EINTR) {
                            close(w.stdin_fd);
                            w.stdin_fd = -1;
                            w.failed = true;
                            continue;
                        }
                    }
                    if (w.written >= w.request.size()) {
                        close(w.stdin_fd);
                        w.stdin_fd = -1;
                    }
                } else {
                    char buffer[16384];
                    const ssize_t n = read(w.stdout_fd, buffer, sizeof(buffer));
                    if (n > 0) {
                        if (w.response.size() + static_cast<std::size_t>(n) > kMaxWorkerResponse) {
                            close(w.stdout_fd);
                            w.stdout_fd = -1;
                            w.failed = true;
                            continue;
                        }
                        w.response.append(buffer, static_cast<std::size_t>(n));
                    } else if (n == 0) {
                        close(w.stdout_fd);
                        w.stdout_fd = -1;
                    } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                        close(w.stdout_fd);
                        w.stdout_fd = -1;
                        w.failed = true;
                    }
                }
            }
        }

        for (;;) {
            if (checkpoint)
                checkpoint();
            bool any_pending = false;
            for (auto& w : workers) {
                if (w.pid <= 0 || w.reaped)
                    continue;
                int status = 0;
                const pid_t done = waitpid(w.pid, &status, WNOHANG);
                if (done == w.pid) {
                    w.reaped = true;
                    w.status = status;
                } else if (done == 0) {
                    any_pending = true;
                } else if (errno != EINTR) {
                    w.reaped = true;
                    w.failed = true;
                } else {
                    any_pending = true;
                }
            }
            if (!any_pending)
                break;
            struct pollfd none {};
            (void)poll(&none, 0, 10);
        }

        std::vector<fs::path> successful_shards;
        for (std::size_t i = 0; i < worker_count; ++i) {
            const auto& w = workers[i];
            if (w.failed || !w.reaped || !WIFEXITED(w.status) || WEXITSTATUS(w.status) != 0)
                continue;
            const auto parsed = json_access::parse(w.response).value_or(Json::null());
            if (!parsed.is_object() || !json_access::value_or(parsed, "ok", false) ||
                !parsed.contains("results") || !parsed.at("results").is_object())
                continue;
            const auto& results = parsed.at("results");
            bool shard_complete = true;
            for (const auto* miss : shards[i])
                if (!results.contains(miss->id) || !results.at(miss->id).is_object()) {
                    shard_complete = false;
                    break;
                }
            if (!shard_complete)
                continue;
            for (const auto* miss : shards[i])
                compiled_by_id.emplace(miss->id, results.at(miss->id));
            successful_shards.push_back(shard_manifests[i]);
        }
        if (!successful_shards.empty())
            (void)ShaderCompilerService::merge_manifest_shards(cache_root, successful_shards);
        return compiled_by_id;
    };
#endif

    // Phase 1: check resident proofs and collect uncached misses in canonical order.
    std::map<std::string, Json> reusable_results;
    std::vector<ShaderMiss> misses;
    for (const auto& [id, program] : programs) {
        if (checkpoint)
            checkpoint();
        std::string key = id;
        key.push_back('\n');
        key += json_access::dump(program);
        if (variants) {
            key.push_back('\n');
            key += json_access::dump(Json(*variants));
        }
        auto cached = entries_.find(key);
        bool reusable = cached != entries_.end() &&
                        source_matches(cached->second.source_revisions, source_revisions);
        if (reusable && cached->second.failed)
            reusable = cached->second.source_revisions == all_shader_revisions;
        if (reusable)
            for (const auto& [path, revision] : cached->second.engine_revisions) {
                bool checked = false;
                if (!artifact_proof_->prove(
                        path, revision, [&] { return file_hash_matches(path, revision); },
                        checked)) {
                    reusable = false;
                    break;
                }
            }
        if (reusable && !cached->second.failed)
            for (const auto& output : cached->second.response.at("outputs").array_range()) {
                bool checked = false;
                const auto path = fs::path(output.at("outputPath").as<std::string>());
                if (!artifact_proof_->prove(
                        path, output.at("byteHash").as<std::string>(),
                        [&] { return binary_current(root, output, working != nullptr); },
                        checked)) {
                    reusable = false;
                    break;
                }
                work.output_proofs += checked;
            }
        if (reusable) {
            Json compiled = cached->second.response;
            for (auto& output : compiled["outputs"].array_range())
                output["cacheHit"] = true;
            reusable_results.emplace(id, std::move(compiled));
            ++work.reused_programs;
        } else {
            // A failed proof must force compiler staging and manifest checks;
            // never return a cached result for tampered or missing binaries.
            entries_.erase(key);
            misses.push_back({id, std::move(key), &program});
        }
    }

    // Phase 2: compile misses (bounded parallel subprocesses when >= 2 misses
    // on Linux noveltea CLI, with clean serial in-process fallback).
    std::map<std::string, Json> compiled_misses;
    if (!misses.empty()) {
        if (working && !working_lock) {
            working_lock = std::make_unique<WorkingCacheLock>(root);
            reclaim_locked(root);
        }
#if defined(__linux__)
        if (misses.size() >= 2) {
            if (const auto cli_exe = parallel_cli_executable()) {
                compiled_misses = compile_misses_parallel(*cli_exe, misses);
                work.compiler_runs += compiled_misses.size();
            }
        }
#endif
        for (const auto& miss : misses) {
            if (compiled_misses.contains(miss.id))
                continue;
            if (checkpoint)
                checkpoint();
            const Json request = Json::object(
                {{"shaderProject",
                  Json::object({{"schema", "noveltea.shader-source-programs"},
                                {"programs", Json::object({{miss.id, *miss.program}})}})},
                 {"options",
                  Json::object(
                      {{"projectRoot", root.string()},
                       {"outputRoot", output_root.string()},
                       {"cacheRoot", cache_root.string()},
                       {"shaderVariants", variants
                                              ? Json(*variants)
                                              : Json::array({"glsl-330", "essl-300", "metal"})},
                       {"forceRebuild", false},
                       {"sourceOverlays", working ? Json(working->overlays) : Json::object()},
                       {"deletedSources", working ? Json(working->deletions) : Json::array()}})}});
            ++work.compiler_runs;
            Json compiled;
            {
                SuppressCompilerStdout silence;
                compiled =
                    json_access::parse(compile_shaders(json_access::dump(request)).response_json)
                        .value();
            }
            compiled_misses.emplace(miss.id, std::move(compiled));
        }
    }

    // Phase 3: prove dependencies, admit cache entries, and assemble outputs
    // in exact canonical program order.
    std::map<std::string, std::string> miss_keys;
    for (auto& miss : misses)
        miss_keys.emplace(miss.id, std::move(miss.key));

    for (const auto& [id, program] : programs) {
        (void)program;
        if (checkpoint)
            checkpoint();
        Json compiled;
        if (const auto hit = reusable_results.find(id); hit != reusable_results.end()) {
            compiled = std::move(hit->second);
        } else {
            compiled = std::move(compiled_misses.at(id));
            const auto& key = miss_keys.at(id);
            Entry entry;
            entry.response = compiled;
            entry.failed = deterministic_failure(compiled);
            bool admissible = entry.failed;
            if (entry.failed) {
                // A missing include can become available without changing the
                // program request. Any shader source addition/removal/edit
                // revokes negative findings; unknown I/O failures are not cached.
                entry.source_revisions = all_shader_revisions;
            } else if (json_access::value_or(compiled, "ok", false) &&
                       json_access::value_or(compiled, "success", false) &&
                       (compiled.contains("diagnostics") ? compiled.at("diagnostics")
                                                         : Json(Json::array()))
                           .empty() &&
                       !(compiled.contains("outputs") ? compiled.at("outputs")
                                                      : Json(Json::array()))
                            .empty()) {
                admissible = true;
                // A source dependency is repeated for every target variant.
                // Prove each exact identity/hash once per compiler response.
                std::map<std::string, std::string> proven_dependencies;
                for (const auto& output : compiled.at("outputs").array_range()) {
                    if (!output.contains("dependencyRevisions") ||
                        !output.at("dependencyRevisions").is_array()) {
                        admissible = false;
                        break;
                    }
                    for (const auto& dependency : output.at("dependencyRevisions").array_range()) {
                        const auto identity =
                            json_access::value_or(dependency, "identity", std::string{});
                        const auto digest =
                            json_access::value_or(dependency, "contentHash", std::string{});
                        const auto [prior, inserted] =
                            proven_dependencies.emplace(identity, digest);
                        if (!inserted) {
                            if (prior->second != digest) {
                                admissible = false;
                                break;
                            }
                            continue;
                        }
                        if (identity.starts_with("engine:/")) {
                            const auto hash =
                                json_access::value_or(dependency, "contentHash", std::string{});
                            const auto path = locate_engine_dependency(cache_root, identity, hash);
                            if (!path) {
                                admissible = false;
                                break;
                            }
                            entry.engine_revisions.emplace(*path, hash);
                        }
                        if (!is_project_shader(identity))
                            continue;
                        const auto path = project_shader_path(identity);
                        const auto revision = source_revisions.find(path);
                        const auto hash =
                            json_access::value_or(dependency, "contentHash", std::string{});
                        if (hash == "absent") {
                            if (revision != source_revisions.end() &&
                                revision->second != "absent") {
                                admissible = false;
                                break;
                            }
                            entry.source_revisions.emplace(path, "absent");
                            continue;
                        }
                        bool bytes_match = false;
                        if (working && working->overlays.contains(path)) {
                            const auto& bytes = working->overlays.at(path);
                            bytes_match = "sha256:" + core::sha256_hex(std::as_bytes(
                                                          std::span(bytes.data(), bytes.size()))) ==
                                          hash;
                        } else {
                            bytes_match =
                                file_hash_matches(root / path, hash,
                                                  working && revision != source_revisions.end()
                                                      ? std::string_view(revision->second)
                                                      : std::string_view{});
                        }
                        if (revision == source_revisions.end() || revision->second == "absent" ||
                            !bytes_match) {
                            admissible = false;
                            break;
                        }
                        entry.source_revisions.emplace(path, revision->second);
                    }
                    if (!admissible)
                        break;
                }
            }
            if (admissible) {
                if (entries_.size() >= 256)
                    entries_.erase(entries_.begin());
                entries_.emplace(key, std::move(entry));
            }
        }
        if (!json_access::value_or(compiled, "ok", false))
            return compiled;
        result["success"] =
            result.at("success").as<bool>() && json_access::value_or(compiled, "success", false);
        const auto outputs = json_access::value_or(compiled, "outputs", Json(Json::array()));
        for (const auto& output : outputs.array_range())
            result["outputs"].push_back(output);
        const auto diagnostics =
            json_access::value_or(compiled, "diagnostics", Json(Json::array()));
        for (const auto& diagnostic : diagnostics.array_range())
            result["diagnostics"].push_back(diagnostic);
        if (checkpoint)
            checkpoint();
    }
    Json additional = Json::array();
    for (const auto& output : result.at("outputs").array_range())
        for (const auto& [material, id] : aliases) {
            if (json_access::value_or(output, "program", std::string("")) != id || material == id)
                continue;
            auto alias = output;
            alias["program"] = material;
            additional.push_back(std::move(alias));
        }
    for (auto& alias : additional.array_range())
        result["outputs"].push_back(std::move(alias));
    return result;
}

Json MaterialShaderValidationCache::ledger() const
{
    Json entries = Json::object(), reflections = Json::object();
    for (const auto& [key, entry] : entries_) {
        Json engine = Json::object();
        for (const auto& [path, revision] : entry.engine_revisions)
            engine[path.generic_string()] = revision;
        entries[key] = Json::object({{"response", entry.response},
                                     {"sources", entry.source_revisions},
                                     {"engine", engine},
                                     {"failed", entry.failed}});
    }
    for (const auto& [key, entry] : reflection_entries_)
        reflections[key] =
            Json::object({{"identity", entry.identity}, {"diagnostics", entry.diagnostics}});
    return Json::object(
        {{"includeShadowProof", 1}, {"programs", entries}, {"reflections", reflections}});
}

bool MaterialShaderValidationCache::restore_ledger(const fs::path& root, const Json& snapshot)
{
    try {
        if (!snapshot.is_object() || snapshot.size() != 3 ||
            json_access::value_or(snapshot, "includeShadowProof", 0) != 1 ||
            !snapshot.at("programs").is_object() || !snapshot.at("reflections").is_object() ||
            snapshot.at("programs").size() > 256 || snapshot.at("reflections").size() > 256)
            return false;
        std::map<std::string, Entry> entries;
        std::map<std::string, ReflectionEntry> reflections;
        for (const auto& [key, item] : snapshot.at("programs").object_range()) {
            if (!item.is_object() || item.size() != 4 || !item.at("response").is_object() ||
                !item.at("sources").is_object() || !item.at("engine").is_object() ||
                !item.at("failed").is_bool())
                return false;
            Entry entry;
            entry.response = item.at("response");
            entry.failed = item.at("failed").as<bool>();
            if (!entry.response.at("outputs").is_array() ||
                !entry.response.at("diagnostics").is_array() ||
                (entry.failed && !deterministic_failure(entry.response)))
                return false;
            entry.source_revisions = item.at("sources").as<std::map<std::string, std::string>>();
            for (const auto& [path, revision] : item.at("engine").object_range()) {
                const auto relative = fs::path(path).lexically_relative(
                    root / ".noveltea/cache/toolchain/noveltea-shaders");
                if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." ||
                    relative != relative.lexically_normal() || !revision.is_string())
                    return false;
                entry.engine_revisions.emplace(path, revision.as<std::string>());
            }
            entries.emplace(key, std::move(entry));
        }
        for (const auto& [key, item] : snapshot.at("reflections").object_range()) {
            if (!item.is_object() || item.size() != 2 || !item.at("identity").is_string() ||
                !item.at("diagnostics").is_array())
                return false;
            for (const auto& diagnostic : item.at("diagnostics").array_range())
                if (!diagnostic.is_object() || diagnostic.size() != 4 ||
                    !diagnostic.at("code").is_string() || !diagnostic.at("severity").is_string() ||
                    !diagnostic.at("path").is_string() || !diagnostic.at("message").is_string())
                    return false;
            reflections.emplace(key, ReflectionEntry{item.at("identity").as<std::string>(),
                                                     item.at("diagnostics")});
        }
        entries_ = std::move(entries);
        reflection_entries_ = std::move(reflections);
        discard_certified_stage();
        artifact_proof_.reset(); // Persisted ledger does not carry watched authority.
        return true;
    } catch (...) {
        return false;
    }
}

Json material_reflection_diagnostics(const Json& compiled, const Json& effective_materials)
{
    Json diagnostics = Json::array();
    for (const auto& [material_id, effective] : effective_materials.object_range()) {
        if (!json_access::value_or(effective, "custom", false))
            continue;
        Json outputs = Json::array();
        for (const auto& output : compiled.at("outputs").array_range())
            if (json_access::value_or(output, "program", std::string{}) == material_id)
                outputs.push_back(output);
        const auto reflected = noveltea::authoring::validate_material_shader_compiler_result(
            json_access::dump(Json::object({{"ok", true},
                                            {"success", true},
                                            {"diagnostics", Json::array()},
                                            {"outputs", std::move(outputs)}})),
            material_id, json_access::dump(effective));
        for (const auto& finding : reflected.diagnostics) {
            auto message = finding.message;
            if (finding.code == "material.shader.orphan") {
                const auto name = finding.path.substr(finding.path.find_last_of('/') + 1);
                std::string unescaped;
                for (std::size_t i = 0; i < name.size(); ++i) {
                    if (name[i] == '~' && i + 1 < name.size() &&
                        (name[i + 1] == '0' || name[i + 1] == '1'))
                        unescaped += name[++i] == '0' ? '~' : '/';
                    else
                        unescaped += name[i];
                }
                const bool texture = finding.path.find("/textures/") != std::string::npos;
                message = "Material " + std::string(texture ? "texture" : "parameter") + " '" +
                          unescaped +
                          "' is not present in the reflected shader interface and remains "
                          "orphaned.";
            }
            diagnostics.push_back(Json::object({{"code", "shader.material_project"},
                                                {"severity", finding.severity},
                                                {"path", finding.path},
                                                {"message", message}}));
        }
    }
    return diagnostics;
}

Json MaterialShaderValidationCache::reflected_materials(const Json& compiled,
                                                        const Json& effective_materials, Work& work,
                                                        const std::function<void()>& checkpoint)
{
    Json diagnostics = Json::array();
    for (const auto& [material, effective] : effective_materials.object_range()) {
        if (checkpoint)
            checkpoint();
        if (!json_access::value_or(effective, "custom", false))
            continue;
        Json interface_inputs = Json::array();
        for (const auto& output : compiled.at("outputs").array_range())
            if (json_access::value_or(output, "program", std::string("")) == material)
                interface_inputs.push_back(Json::object(
                    {{"programIdentity",
                      json_access::value_or(output, "programIdentity", std::string{})},
                     {"stage", json_access::value_or(output, "stage", std::string{})},
                     {"variant", json_access::value_or(output, "variant", std::string{})},
                     {"byteHash", json_access::value_or(output, "byteHash", std::string{})},
                     {"reflectedInputs",
                      (output.contains("reflectedInputs") ? output.at("reflectedInputs")
                                                          : Json(Json::array()))}}));
        const auto identity = json_access::dump(
            Json::object({{"effective", effective}, {"outputs", interface_inputs}}));
        auto cached = reflection_entries_.find(material);
        if (cached == reflection_entries_.end() || cached->second.identity != identity) {
            ++work.interface_validations;
            auto findings =
                material_reflection_diagnostics(compiled, Json::object({{material, effective}}));
            if (reflection_entries_.size() >= 256 && cached == reflection_entries_.end())
                reflection_entries_.erase(reflection_entries_.begin());
            reflection_entries_.insert_or_assign(material,
                                                 ReflectionEntry{identity, std::move(findings)});
            cached = reflection_entries_.find(material);
        } else {
            ++work.interface_reuses;
        }
        for (const auto& finding : cached->second.diagnostics.array_range())
            diagnostics.push_back(finding);
    }
    return diagnostics;
}

Json RuntimeSemanticShaderFailure::diagnostics() const
{
    return Json::array(
        {Json::object({{"code", "runtime-artifact.shader-compiler.failed"},
                       {"severity", "error"},
                       {"path", "/shaders"},
                       {"message", what()},
                       {"category", "Runtime package readiness"},
                       {"boundaries", Json::array({"runtime-package", "platform-export"})},
                       {"ownerPaths", Json::array({"/shaders"})}})});
}

Json compile_pinned_runtime_semantics(const Json& project, const Json& revisions,
                                      const Json& effective_materials, const Json& profile,
                                      const fs::path& root, const std::function<void()>& checkpoint)
{
    Json reflected = Json::null();
    const auto variants = profile.at("shaderVariants").as<std::vector<std::string>>();
    if (json_access::value_or(profile, "compileShadersBeforeExport", true) && !variants.empty()) {
        MaterialShaderValidationCache cache;
        MaterialShaderValidationCache::Work work;
        const auto exact_revisions = revisions.as<std::map<std::string, std::string>>();
        for (const auto& [id, effective] : effective_materials.object_range()) {
            if (json_access::value_or(effective, "role", std::string("")) != "engine-3d" ||
                !json_access::value_or(effective, "custom", false))
                continue;
            const auto request =
                authoring::material_shader_program_request(id, json_access::dump(effective));
            const auto compiled = cache.validate(
                root, Json::object({{id, json_access::parse(request).value().at("programs")}}),
                exact_revisions, work, nullptr, checkpoint, &variants);
            if (!json_access::value_or(compiled, "ok", false) ||
                !json_access::value_or(compiled, "success", false)) {
                const auto findings = (compiled.contains("diagnostics") ? compiled.at("diagnostics")
                                                                        : Json(Json::array()));
                throw RuntimeSemanticShaderFailure(
                    "Material '" + id + "': " +
                    (findings.empty()
                         ? "Shader compilation failed."
                         : json_access::value_or(findings.at(0), "message",
                                                 std::string("Shader compilation failed."))));
            }
            if (reflected.is_null())
                reflected =
                    Json::object({{"ok", true}, {"success", true}, {"outputs", Json::array()}});
            for (const auto& output : compiled.at("outputs").array_range())
                reflected["outputs"].push_back(output);
        }
    }
    return cli::compile_native_compiled_project(
        project, &revisions, cli::pinned_controller_source_reader(root, revisions),
        cli::pinned_model_attachment_lowerer(project, root, revisions), &effective_materials,
        nullptr, reflected.is_null() ? nullptr : &reflected, checkpoint);
}

} // namespace noveltea::tooling
